using System.Diagnostics;
using System.IO;
using System.Text.Json;
using DcsVr.Core;

namespace DcsVr.App;

// The steps that write DCS's files: Launch, Apply and Live mode, with Windows' permission where it is needed.
internal sealed partial class WebBridge
{
    /// <summary>Review files: read-only. Lists every file a fresh apply of this draft writes; Launch DCS rebuilds
    /// and checks the plan itself, so nothing here has to be approved first.</summary>
    private async Task Preview()
    {
        Invalidate(); await Capture();
        var fovea = PimaxFovea.Resolve(_profile);
        _plan = await Task.Run(() => service.Preview(_profile, CurrentInventory, fovea));
        _previewFoveaStamp = fovea.Pimax?.Stamp;
        var current = service.ReadAppliedProfile();
        _report = (fovea.Applies ? string.Join("\n", fovea.Notes.Prepend("Focus area from Pimax Play:")) + "\n\n" : "") + service.Describe(_plan);
        _status = $"Review · {_plan.Files.Count} files. " + (current is null ? "Launch DCS backs up the originals, then writes them."
            : ControlService.SameDraft(_profile, current.Profile) ? "This is the applied profile: Launch DCS writes nothing new" + (FoveaChanged(current) is null ? "." : " except Pimax Play's new focus values.")
            : $"Launch DCS writes them over {current.Profile?.Name ?? current.Journal.ProfileId}; the original files stay backed up.")
            + (fovea.Pimax is { } pimax ? " " + PimaxFovea.Summary(pimax) : fovea.Applies ? " " + fovea.Notes[0] : "");
    }
    /// <summary>One click: bring the installed profile in line with this draft (nothing, Pimax Play's focus values
    /// in place, or restore + apply), verify the launch contract, then start DCS and CPU Boost.
    /// Launch in 2D does the same and adds DCS's --force_disable_VR: the profile stays applied (VR.enable
    /// too), DCS starts on the monitor. No headset step runs for it (see ControlService.SyncAndLaunch).</summary>
    private async Task Launch(bool in2D)
    {
        Invalidate(); await Capture();
        // Logged when the census lands (the scan's own, or one younger than 30 s): the launch does not wait for it.
        _ = (offline || DcsRunning() ? Task.FromResult(_vram) : _vramCache.Refresh()).ContinueWith(t =>
        { if (t.IsCompletedSuccessfully && t.Result is { } vramBefore) AppLog.Info("Video memory before launch: " + VramCensusReader.Summary(vramBefore)); }, TaskScheduler.Default);
        if (offline)
        {
            // The offline verification host never starts the game: everything up to the process start runs.
            var (checkedSync, checkedStart) = await Task.Run(() => service.SyncAndPrepareLaunch(_profile, CurrentInventory, in2D));
            _status = LaunchStatus(checkedSync, in2D ? "Offline verification: launch contract verified, DCS was not started in 2D." : "Offline verification: launch contract verified, DCS was not started.");
            _report = SyncReport(checkedSync) + "\nLaunch contract verified: " + checkedStart.FileName + (checkedStart.ArgumentList.Count > 0 ? " " + string.Join(' ', checkedStart.ArgumentList) : ""); return;
        }
        var (launched, dcsProcess) = await WithWriteAccess(() => service.SyncAndLaunch(_profile, CurrentInventory, in2D), () => LaunchSafety.ProfileFolders(_profile, CurrentInventory));
        dcsProcess.Dispose();
        // The headset software is recorded for VR flights only: a flight on the monitor says nothing about it. A
        // 2D start still writes its "DCS launch:" line, marked, so Configured vs ran knows the VR layers had nothing to do.
        await Task.Run(() => RecordLaunch(in2D));
        _status = LaunchStatus(launched, in2D ? "DCS launched in 2D. Your VR profile stays applied." : "DCS launched."); _report = SyncReport(launched);
    }
    /// <summary>Back to stock DCS: every path DCS Control changed goes back to what was there before.</summary>
    private async Task Restore()
    {
        Invalidate();
        // The DCS shown is also searched for DCS Control's files the record does not list (a lost record).
        var (restoreDcs, restoreOptions) = (CurrentInventory.DcsExecutable, CurrentInventory.OptionsPath);
        var damagedRecord = await Task.Run(() => service.Originals.Status().State == "damaged");
        var restored = await Task.Run(() => service.RestoreOriginals(restoreDcs, restoreOptions));
        // A file left behind in a protected folder (DCS under Program Files): one Windows prompt, then the rest.
        if (!restored.Complete && !offline)
        {
            var restoreFolders = await Task.Run(() => service.Originals.Status().Files.Select(f => f.Path)
                .Concat(service.LeftoverFiles(restoreDcs, restoreOptions).Select(f => f.Path)).Select(Path.GetDirectoryName).OfType<string>().ToList());
            if (await Task.Run(() => { LaunchSafety.ForgetWriteProbes(); return LaunchSafety.UnwritableFolders(restoreFolders); }) is { Count: > 0 }
                && await EnsureWritable(restoreFolders, askedByPilot: false, throwWhenBlocked: false))
                restored = await Task.Run(() => service.RestoreOriginals(restoreDcs, restoreOptions));
        }
        // A damaged record: only DCS Control's own files went, and the page says what could not be put back.
        if (damagedRecord) { _status = restored.Complete ? "Back to stock DCS: DCS Control's own files are removed. Check DCS's settings: the damaged record could not say what they were before." : "Back to stock DCS could not finish with the damaged record."; _report = string.Join("\n", restored.Conflicts); return; }
        // Files left in place (changed since, or in a folder that is gone) are counted, not called restored (review 10).
        _status = !restored.Complete ? "Some original files could not be restored; they are still listed under Help."
            : restored.LeftInPlace is { } leftInPlace ? "Back to stock DCS: " + leftInPlace + "."
            : "Back to stock DCS: every file and setting DCS Control changed is back to its original. DCS runs as if the app had never been used.";
        // A complete result can still say something (an OpenXR layer folder that could not be removed).
        // Audit 2026-12-12 (restore F3): an unreadable options.lua was put back whole, so "your own changes
        // stay" would be wrong; the line under the headline says what happened instead.
        var keptEdits = !restored.Conflicts.Any(c => c.Contains(OriginalsStore.WholeFileMarker, StringComparison.Ordinal));
        var lua = keptEdits ? " In options.lua only DCS Control's settings were put back; your own changes stay." : "";
        _report = restored.Complete ? string.Join("\n", [(restored.LeftInPlace is null ? "Every file DCS Control changed is back to its original." : "The other files DCS Control changed are back to their originals.") + lua, .. restored.Conflicts]) : string.Join("\n", restored.Conflicts);
    }
    /// <summary>The pilot asked, twice, to end a DCS that has no window or does not answer: nothing else can be
    /// launched or put back while it stays.</summary>
    private async Task EndDcs(JsonElement data)
    {
        var endedMessage = "DCS ended.";
        // Only the DCS the page warned about (review 07): a DCS started since is never ended by this click.
        var judged = DcsInstance.FromPage(data);
        if (offline)
        {
            if (judged is not null && !DcsInstance.SameSet(judged, _offlineInstances)) { Invalidate(); _status = DcsProcess.RestartedMessage; throw new InvalidOperationException(DcsProcess.RestartedMessage); }
            _offlineDcs = false; _offlineStuck = null; _offlineInstances = OfflineDcs;
        }
        else
        {
            // Between the offer and the second click DCS may have come back (a long mission load): then it stays.
            // Off the window's thread: each DCS.exe gets up to 5 s to go.
            if (await Task.Run(() => DcsProcess.EndStuck(judged)) is not { } ended) throw new InvalidOperationException("DCS is responding again, so it was not ended.");
            if (ended.Restarted) { Invalidate(); _status = DcsProcess.RestartedMessage; throw new InvalidOperationException(DcsProcess.RestartedMessage); }
            int? elevatedExit = null; var declined = false;
            // A DCS with administrator rights (GitHub #21): ended by the CLI with them, after one Windows prompt.
            if (ended.Denied > 0 && DcsProcess.AnyRunningHere() && DcsProcess.ElevatedEndStart(judged: judged) is { } elevated)
            {
                _status = "Asking Windows for permission to end DCS…";
                (elevatedExit, declined) = await Task.Run(() =>
                {
                    try { using var process = FlightPriority.App.Start(elevated); if (process is null) return ((int?)null, false); process.WaitForExit(); return (process.ExitCode, false); }
                    catch (System.ComponentModel.Win32Exception e) when (e.NativeErrorCode == 1223) { return (null, true); } // the prompt was declined
                });
            }
            if (DcsProcess.EndFailure(ended, DcsProcess.AnyRunningHere(), elevatedExit, declined) is { } failure) { Invalidate(); _status = failure; throw new InvalidOperationException(failure); }
            // A DCS that had already exited (still listed while another program holds on to it, GitHub #49): said so.
            endedMessage = DcsProcess.EndedMessage(ended);
        }
        Invalidate(); _status = endedMessage;
    }
    /// <summary>The launch's "DCS launch:" line and, in VR, the headset software of this flight (<see cref="ControlService.RecordLaunch"/>).</summary>
    private void RecordLaunch(bool in2D)
    {
        try { service.RecordLaunch(in2D, CurrentInventory, _profile, AppLog.Info); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { AppLog.Error("Headset runtime record", e); }
    }
    // Unchanged: the profile's name, plus any launch note (CPU Boost declined at the administrator prompt, audit 2026-12-13).
    private string LaunchStatus(LaunchSync sync, string launched) => sync.Kind == LaunchSyncKind.Unchanged
        ? launched + " " + _profile.Name + "." + (sync.Notes is { Count: > 0 } notes ? " " + string.Join(" ", notes) : "") : sync.Message + " " + launched;
    private static string SyncReport(LaunchSync sync) => sync.Message + "\nProfile: " + sync.Journal.ProfileId
        + (sync.ReplacedProfileId is { } replaced && replaced != sync.Journal.ProfileId && !sync.Message.Contains(" over " + replaced, StringComparison.Ordinal) ? "\nWritten over: " + replaced : "");
    /// <summary>Runs a step that writes game files (Launch, Apply). Only when Windows actually refuses a write (a
    /// protected folder: DCS under Program Files) is it asked for the permission, once, and the step runs again; a
    /// launch that writes nothing never asks.</summary>
    private async Task<T> WithWriteAccess<T>(Func<T> step, Func<IReadOnlyList<string>> folders)
    {
        try { return await Task.Run(step); }
        catch (Exception e) when (!offline && (e is UnauthorizedAccessException || e.InnerException is UnauthorizedAccessException))
        {
            if (!await EnsureWritable(folders(), askedByPilot: false)) throw;
            return await Task.Run(step);
        }
    }

    /// <summary>
    /// Makes <paramref name="folders"/> writable: one Windows prompt for the folders whose permissions keep this account
    /// out (local NTFS only). A folder blocked by something else (antivirus, Controlled folder access, a read-only or
    /// network drive) is never "fixed" with a prompt that cannot help: the pilot reads what blocks it instead. Returns
    /// whether permissions were changed.
    /// </summary>
    private async Task<bool> EnsureWritable(IReadOnlyList<string> folders, bool askedByPilot, bool throwWhenBlocked = true)
    {
        var blocked = await Task.Run(() => { LaunchSafety.ForgetWriteProbes(); return LaunchSafety.UnwritableFolders(folders); });
        if (blocked.Count == 0) return false;
        var grantable = await Task.Run(() => blocked.Where(f => LaunchSafety.PermissionsDenyWrite(f) && LaunchSafety.CanGrant(f) && (askedByPilot || !_grantRefused.Contains(f))).ToList());
        string Advice(IReadOnlyList<string> list) => string.Join(" ", list.Select(f => f + ": " + LaunchSafety.WriteAdvice(f)).Distinct());
        if (grantable.Count == 0)
        {
            if (!throwWhenBlocked) return false;
            throw new InvalidOperationException("DCS Control cannot write to " + string.Join("; ", blocked) + ". " + Advice(blocked));
        }
        _status = "Asking Windows for permission to write to " + string.Join(" and ", grantable) + "…";
        if (!await Task.Run(() => LaunchSafety.GrantWriteAccess(grantable)))
        {
            _grantRefused.UnionWith(grantable);
            if (!throwWhenBlocked) return false;
            throw new InvalidOperationException("DCS Control cannot write to " + string.Join("; ", grantable) + " and the Windows prompt was declined. " + LaunchSafety.WriteAccessAdvice);
        }
        if (await Task.Run(() => LaunchSafety.UnwritableFolders(folders)) is { Count: > 0 } still)
        {
            _grantRefused.UnionWith(still);
            if (!throwWhenBlocked) return true;
            throw new InvalidOperationException("DCS Control still cannot write to " + string.Join("; ", still) + ". " + Advice(still));
        }
        return true;
    }
    /// <summary>
    /// Live mode: while DCS runs, an edit of a setting its components re-read in flight is written at once
    /// (<see cref="ControlService.ApplyLive"/>); the rest waits for the next launch. Refused while Launch, Apply or Back to
    /// stock DCS runs; otherwise it waits briefly for the command lock (the checks after each edit hold it for a moment).
    /// Replies with what was applied and what waits, not the whole state.
    /// </summary>
    private Task<string>? LiveApplyRequest(string json)
    {
        if (json.Length > 128 * 1024 || !json.Contains("\"liveApply\"", StringComparison.Ordinal)) return null;
        string? id = null; JsonElement data;
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.GetProperty("action").GetString() != "liveApply") return null;
            id = doc.RootElement.GetProperty("id").GetString();
            data = doc.RootElement.GetProperty("data").Clone();
        }
        catch (Exception e) when (e is JsonException or KeyNotFoundException or InvalidOperationException) { return Task.FromResult(JsonData.Serialize(new { id, ok = false, error = e.Message })); }
        return Answer();
        async Task<string> Answer()
        {
            if (_writing is not null || !await _commands.WaitAsync(TimeSpan.FromSeconds(3)))
                return JsonData.Serialize(new { id, ok = false, error = "Another operation is running. Try again when it is done." });
            try
            {
                if (_writing is not null) throw new InvalidOperationException("Another operation is running. Try again when it is done.");
                ReadDraft(data);
                var draftNow = _profile; var inventory = CurrentInventory;
                // DCS is flying: the Live work runs below normal priority (review 04). The managed priority, restored before
                // the pool thread goes back; Windows' background mode would also drop the thread to idle CPU and memory
                // priority while it holds the record's lock, which a command on the window's side may wait for.
                var (result, elapsedMs, hashedBytes) = await Task.Run(() =>
                {
                    var thread = Thread.CurrentThread; var priority = thread.Priority;
                    var started = Stopwatch.GetTimestamp(); var hashedBefore = Hashing.BytesHashed;
                    try
                    {
                        thread.Priority = ThreadPriority.BelowNormal;
                        var applied = service.ApplyLive(draftNow, inventory);
                        return (applied, Stopwatch.GetElapsedTime(started).TotalMilliseconds, Hashing.BytesHashed - hashedBefore);
                    }
                    finally { thread.Priority = priority; }
                });
                if (result.Written.Count > 0) AppLog.Info("Live: " + string.Join(", ", result.Written) + " (" + string.Join(", ", result.Applied) + ")"
                    + FormattableString.Invariant($" in {elapsedMs:0} ms, {hashedBytes} bytes hashed"));
                // Cheeky saves its INI itself: read again in a moment, written once more if its save dropped a value.
                if (result.Rechecks is { Count: > 0 } rechecks)
                    _ = Task.Run(async () =>
                    {
                        try
                        {
                            var outcomes = await service.RecheckLiveAsync(rechecks);
                            if (outcomes.Any(o => o != LiveRecheckOutcome.Kept)) AppLog.Info("Live recheck: " + string.Join(", ", outcomes));
                        }
                        catch (Exception e) { AppLog.Error("Live recheck", e); }
                    });
                return Reply(id, result);
            }
            catch (Exception e) { return JsonData.Serialize(new { id, ok = false, error = e.Message }); }
            finally { _commands.Release(); }
        }
    }
}
