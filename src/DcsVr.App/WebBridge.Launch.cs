using System.Diagnostics;
using System.IO;
using System.Text.Json;
using DcsVr.Core;

namespace DcsVr.App;

// The steps that write DCS's files: Launch, Apply and Live mode, with Windows' permission where it is needed.
internal sealed partial class WebBridge
{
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
