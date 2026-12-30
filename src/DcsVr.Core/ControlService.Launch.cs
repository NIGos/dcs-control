using System.Diagnostics;
using System.Text;

namespace DcsVr.Core;

// Launch DCS: brings what is installed in line with the draft, checks it, starts DCS and the CPU Boost helper.
public sealed partial class ControlService
{
    /// <summary>
    /// The launch's bookkeeping, for the app's Launch DCS and the CLI's <c>launch</c> alike: app.log's "DCS launch:" line
    /// (Configured vs ran reads it) and, in VR, the headset software of this flight (the next report flags a new Pimax Play
    /// or runtime). Launch in 2D writes its marked line only: a flight on the monitor says nothing about the headset.
    /// </summary>
    /// <param name="log">Writes one app.log line (the app's AppLog, or <see cref="Diagnostics.AppendAppLog"/>).</param>
    public void RecordLaunch(bool in2D, InventorySnapshot inventory, VrProfile profile, Action<string> log)
    {
        if (in2D) { log("DCS launch: " + Diagnostics.LaunchIn2DNote); return; }
        var now = HeadsetRuntime.Read(inventory.PimaxVersion, inventory.ActiveRuntime, HeadsetRefresh.PimaxRuntimeFolder, StateRoot, profile.Runtime, profile.OnSteamVrHeadset);
        log("DCS launch: " + now.Line);
        HeadsetRuntime.RememberFlight(now, StateRoot);
    }

    private Process Start(ProcessStartInfo start, bool in2D, out string? boostNote)
    {
        // Each DCS start writes a new OFXR flight log (up to twice its size cap); only the latest ones are kept.
        var profiles = ProfilesFolder();
        LastFlight.PruneOfxrLogs(profiles);
        // With the flight log on, the smooth cursor also leaves diagnostic captures next to it at each start.
        LastFlight.PruneCursorCaptures(profiles);
        CheekyTempLogs.Prune();  // Cheeky's per-process startup logs in %TEMP%: the newest 10 stay
        // The NVIDIA driver's profiles (MFAA, the forced DLSS preset) are read now, not while DCS starts: the checks in
        // flight answer from this read.
        // A failed read never stops the launch (closing audit V m3): the checks then read the driver as before.
        try { NvidiaSettings.Prefetch(); }
        catch (Exception e) when (e is not OutOfMemoryException) { Originals.AppendLog("NVIDIA settings not read before the launch: " + e.Message); }
        // A boost helper of the flight before that still waits for its DCS (or for DCS to restart itself, 30 s) stands down
        // before this DCS starts: it would otherwise take it for its own restart and boost it with the last profile.
        BoostRuntime.RequestStandDown();
        Bindings.BindingsRuntime.RequestStandDown(); // the reader of the combinations, for the same reason
        // At normal priority even when the app is still lowered from a flight that has just ended (FlightPriority): DCS
        // would otherwise inherit below normal.
        var process = FlightPriority.App.Start(start) ?? throw new IOException("DCS could not be launched.");
        if (start.ArgumentList.Count > 0) Originals.AppendLog("DCS started with " + string.Join(' ', start.ArgumentList) + (in2D ? " (on the monitor)." : " (its Saved Games folder)."));
        boostNote = TryStartCpuBoost(process.Id, in2D);
        TryStartBindings(process.Id);
        return process;
    }

    /// <summary>
    /// Brings the installed configuration in line with <paramref name="draft"/> (the applied profile itself when null),
    /// for Launch DCS and "Apply without launching". Nothing is written when the draft is the applied profile and its
    /// files are intact. When only Pimax Play's Quad View values changed, the bundled Quad Views settings and
    /// pimax-fovea.json are updated in place. When DCS changed only the profile's own settings in options.lua, those
    /// keys are set back in place. Otherwise the draft is written over whatever is installed: no restore first, no
    /// conflicts (originals are backed up the first time a path is written; another program's files are reported).
    /// </summary>
    public LaunchSync SyncApplied(VrProfile? draft, InventorySnapshot inventory)
    {
        var sync = SyncFiles(draft, inventory);
        // The combinations go with the draft: a launch of the applied profile (the command line) keeps the applied ones.
        if (draft is not null)
            try { Bindings.BindingsFile.Apply(StateRoot); }
            catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException) { Originals.AppendLog("The in-flight combinations were not applied: " + e.Message); }
        return sync;
    }
    private LaunchSync SyncFiles(VrProfile? draft, InventorySnapshot inventory)
    {
        using var hashes = Hashing.Scope();
        var originals = Originals;
        var baseline = originals.Read();
        var applied = baseline.State == "applied" ? ReadAppliedProfile() : null;
        draft ??= applied?.Profile ?? throw new InvalidOperationException("No profile is applied yet. Open DCS Control and launch from there once.");
        // Every file involved: everything DCS Control wrote, the selected DCS install and options, the managed folder.
        var leftovers = LeftoverFiles(inventory.DcsExecutable, inventory.OptionsPath);
        // A DCS_server.exe of this install never blocks Launch DCS here: only removing leftovers from its bin folder waits
        // for it, and Apply below checks the files it really writes.
        EnsureDcsClosed(baseline.Files.Select(f => f.Path).Concat(leftovers.Select(f => f.Path)).Concat(new[] { inventory.DcsExecutable, inventory.OptionsPath, ManagedRoot }.OfType<string>()), ManagedRoot,
            writes: () => leftovers.Select(f => f.Path));
        // Launch in 2D set the pilot's own window and frame settings for its start (SyncAndLaunch): whatever this sync does,
        // the profile's values are what is installed afterwards. What the pilot changed in that flight is recorded first.
        var afterMonitor = KeepMonitorChanges();
        KeepFlightOnlyChanges(draft.UsesColorGradingOff);
        // A lost record of originals: DCS Control's own unrecorded files go first (the pilot's dxgi.dll back from
        // dxgi2.dll), so this apply backs up what is really the pilot's instead of taking leftovers for originals.
        if (leftovers.Count > 0)
        {
            var problems = Leftovers.Remove(leftovers, originals.AppendLog);
            if (problems.Count > 0) throw new IOException("DCS Control's files from before could not be removed first: " + string.Join("; ", problems));
            originals.AppendLog($"Before applying: removed {leftovers.Count} DCS Control files the record did not list.");
        }
        string? reason = null;
        ApplyPlan? planned = null;
        if (applied is not null && SameDraft(draft, applied.Profile) && SamePaths(inventory, applied))
        {
            if (!TryUpdatePimaxFovea(applied, out var fovea)) reason = fovea?.TrimEnd('.') ?? "Pimax Play's focus values could not be updated in place";
            else if (SavedRuntimeReplaced(draft, applied.Journal)) reason = "the saved DLSS 5 runtime copy was replaced";
            // The layer applies DCS's custom IPD itself and the profile turns DCS's option off; DCS turns it on again when the
            // pilot sets another IPD in DCS, so the profile is written again with the new value (not just switched off).
            // Before the writers' check: the new IPD also changes PupilShift.ini.
            else if (draft.ForLaunch() is { Desktop: false, EyeDistance: EyeDistanceSource.DcsCustom, UsesLayerEyeDistance: true }
                     && inventory.DcsSettings.GetValueOrDefault("VR.custom_IPD_enable")?.Trim() == "true") reason = "DCS's custom IPD was changed in DCS";
            // Before the frame limit: a new default (Frame generation only when needed) also changes the Match refresh
            // limit, and that is not the headset's doing. The component settings never depend on the refresh rate.
            // Settings written live and then set back in the draft also differ from the recorded files: said as such, not
            // as an app update.
            else if (WritersChanged(draft, inventory, fovea is null ? applied.Journal : originals.ReadCurrent() ?? applied.Journal, out planned, out var writers, out var preview))
                // A cockpit space listening test left on ([AudioTest] in DcsQvCull.ini) is not a profile setting: the
                // re-apply ends it.
                reason = ReadAudioTest() is not null ? "the listening test left on is ended"
                    : LiveRecords.ChangesInEffect(applied) ? "settings changed live are set back" : writers;
            // An OpenXR layer registered in Windows (Ultraleap hand tracking, the eye-tracker bridge) was turned on or off
            // since the last launch: the layers DCS loads, and their order, follow it only when the profile is applied
            // again (GitHub #35: turned on afterwards, Ultraleap loaded above Quad Views as in #20).
            else if (preview is not null && InstalledComparison.LayerChange(InstalledComparison.InstalledEnvironment(applied.Journal), preview.LaunchEnvironment, [.. InstalledComparison.OwnQuadViewsVariables(inventory), .. OtherLayers.AllDisableVariables(inventory)]) is { } layers) { planned = preview; reason = layers; }
            // Who gives DCS its quad views changed outside the app (VectorXR's Quadviews module turned on or off, GitHub
            // #82): the layers can stay the same, and only DCS's own option differs.
            else if (preview is not null && InstalledComparison.OptionDiffers("VR.openxr_quadView", preview, applied.Journal))
            { planned = preview; reason = "DCS's quad views option follows your Quad Views layers"; }
            // DLSS turned off or on in DCS, or DLAA chosen there, since the last launch: DLSS 5 and Foveated SR need one of them.
            else if (preview is not null && InstalledComparison.OptionDiffers("graphics.Upscaling", preview, applied.Journal))
            { planned = preview; reason = "DCS's upscaling was changed in DCS"; }
            // DCS wrote its Color Grading option only after the profile was applied.
            else if (preview is not null && InstalledComparison.OptionDiffers(ColorGradingSetting, preview, applied.Journal))
            { planned = preview; reason = "DCS's Color Grading was changed in DCS"; }
            else if (InstalledComparison.FrameCapOutOfDate(draft, applied.Journal, inventory) is { } cap) reason = cap;
            else
            {
                var journal = originals.ReadCurrent() ?? applied.Journal;
                try
                {
                    InstalledComparison.VerifyInstalled(journal);
                    return new(fovea is null ? LaunchSyncKind.Unchanged : LaunchSyncKind.FoveaUpdated, fovea ?? "The applied profile is up to date.", journal);
                }
                catch (Exception e) when (e is IOException or InvalidDataException) // InvalidDataException: options.lua no longer parses
                {
                    reason = e.Message.TrimEnd('.');
                    // Only the profile's own DCS settings changed (DCS rewrote Max FPS, for example): they are set back in
                    // options.lua in place, keeping everything else DCS changed.
                    if (e is IOException && InstalledComparison.LuaDriftOnly(journal) && originals.RealignLuaValues() is { Count: > 0 } realigned)
                    {
                        try
                        {
                            journal = originals.ReadCurrent() ?? journal;
                            InstalledComparison.VerifyInstalled(journal);
                            var keys = realigned.Select(r => r[(r.IndexOf(": ", StringComparison.Ordinal) + 2)..]).ToArray();
                            var changed = keys.Where(k => !FlightOnlySettings.Contains(k)).ToArray();
                            var settings = changed.Length == 0 ? "DCS's Color Grading is off for VR flights."
                                : afterMonitor && changed.All(MonitorSettings.Contains)
                                ? "The profile's window and frame settings are back in options.lua (Launch in 2D had set yours for the monitor)."
                                : $"DCS had changed the profile's settings in options.lua ({string.Join(", ", changed)}); they were set back.";
                            return new(LaunchSyncKind.SettingsRealigned, fovea is null ? settings : fovea + " " + settings, journal);
                        }
                        catch (IOException again) { reason = again.Message.TrimEnd('.'); }
                    }
                }
            }
        }
        var plan = planned ?? Preview(draft, inventory);
        var result = Apply(plan);
        var replacedProfile = applied?.Journal.ProfileId ?? baseline.Current?.ProfileId;
        // Pilots read the profile's name; the id stays in LaunchSync for the report's "Written over" line and tests.
        var replacedName = applied?.Profile?.Name ?? replacedProfile;
        var message = reason is not null ? $"Applied {plan.Description} again ({reason})."
            : replacedName is not null ? $"Applied {plan.Description} over {replacedName}." : $"Applied {plan.Description}; the original files are backed up.";
        var notes = result.ReplacedForeign.Select(path => $"Replaced another {Path.GetFileName(path)} ({path}); it is backed up and Back to stock DCS brings it back.").ToArray();
        if (notes.Length > 0) message += " " + string.Join(" ", notes);
        return new(LaunchSyncKind.Applied, message, result.Current, replacedProfile, notes);
    }

    /// <summary><see cref="SyncApplied"/>, then the launch contract check. Starts nothing. <paramref name="in2D"/>: Launch in
    /// 2D, the same checks and files, DCS told to start on the monitor (<see cref="LaunchArguments.ForceDisableVr"/>).</summary>
    public (LaunchSync Sync, ProcessStartInfo Start) SyncAndPrepareLaunch(VrProfile? draft, InventorySnapshot inventory, bool in2D = false)
    {
        // Refused before anything is written: with the launcher kept, the game could not start (see LaunchSafety.CurrentJob).
        if ((draft ?? ReadAppliedProfile()?.Profile)?.KeepDcsLauncher == true && LaunchSafety.LauncherRestartBlocked) throw new InvalidOperationException(LaunchSafety.LauncherBlockedMessage);
        // One launch reads each installed file once: the sync's checks and the launch check share the hashes of files that
        // did not change in between (Hashing.Scope).
        using var hashes = Hashing.Scope();
        var sync = SyncApplied(draft, inventory);
        return (sync, PrepareLaunchApplied(in2D));
    }

    /// <summary>The options.lua settings a VR profile writes for the headset that would spoil a flight on the monitor:
    /// the small DCS window (<see cref="VrProfile.UsesSmallDcsWindow"/>: 1280×720, windowed, its aspect), the frame cap
    /// matched to the headset's refresh rate and vertical sync off. Launch in 2D starts DCS with the pilot's own values
    /// of these (<see cref="OriginalsStore.SetPilotsValues"/>).</summary>
    public static readonly IReadOnlySet<string> MonitorSettings = new HashSet<string>(StringComparer.Ordinal)
        { "graphics.width", "graphics.height", "graphics.fullScreen", "graphics.aspect", "graphics.maxFPS", "graphics.sync" };
    /// <summary>Written by every Launch in 2D whose profile owns one of <see cref="MonitorSettings"/>, with the ones that hold
    /// the pilot's own value for that start.</summary>
    private string MonitorFlagPath => Path.Combine(Originals.Directory, "monitor-start.flag");
    /// <summary>The first write after a Launch in 2D (DCS is closed): window and frame settings the pilot changed in that
    /// flight become the recorded originals (<see cref="OriginalsStore.KeepPilotsChanges"/>), then the flag goes. It stays
    /// when options.lua cannot be parsed, and when it cannot be deleted nothing else is written: a flag left behind would
    /// take the profile's values for the pilot's. Returns whether there was a flag.</summary>
    private bool KeepMonitorChanges()
    {
        if (!File.Exists(MonitorFlagPath)) return false;
        string[] own = [];
        AtomicFile.Retry(() => own = File.ReadAllLines(MonitorFlagPath));
        if (Originals.KeepPilotsChanges(MonitorSettings, own, "during a Launch in 2D")) AtomicFile.Retry(() => File.Delete(MonitorFlagPath));
        return true;
    }

    /// <summary>Launch DCS: <see cref="SyncApplied"/>, the launch contract check, then DCS and the CPU Boost helper.
    /// <paramref name="in2D"/>: Launch in 2D. The profile is applied exactly as for a VR flight and stays applied (VR.enable
    /// included), so the next Launch DCS needs no rewrite; only DCS's command line differs. The environment (the OpenXR
    /// layer variables) is kept: DCS opens no OpenXR session on the monitor, so the layers are not loaded.</summary>
    public (LaunchSync Sync, Process Process) SyncAndLaunch(VrProfile? draft, InventorySnapshot inventory, bool in2D = false)
    {
        var (sync, start) = SyncAndPrepareLaunch(draft, inventory, in2D);
        if (in2D) PrepareMonitorStart();
        var process = Start(start, in2D, out var boostNote);
        // A CPU Boost helper that did not start (its administrator prompt declined) is said with the launch, as the sync's
        // own notes are.
        if (boostNote is not null) sync = sync with { Message = sync.Message + " " + boostNote, Notes = [.. sync.Notes ?? [], boostNote] };
        return (sync, process);
    }

    /// <summary>Launch in 2D, after the launch contract check and right before DCS starts: options.lua gets the pilot's
    /// own <see cref="MonitorSettings"/> for this start, so DCS opens a normal monitor window with the pilot's frame cap
    /// and vertical sync. The applied profile is not rewritten: the record keeps the profile's values, and the next Launch
    /// DCS sets them back in place (SyncApplied's options.lua realign) before anything else. Back to stock DCS is
    /// unaffected (the originals are already there). DCS started from Steam or a shortcut in between gets the pilot's
    /// values for these settings, like any other change DCS makes to them. Returns the "file: key" pairs written.</summary>
    internal IReadOnlyList<string> PrepareMonitorStart()
    {
        var written = Originals.SetPilotsValues(MonitorSettings, "Launch in 2D", out var own);
        // Also when nothing had to be written (the pilot's values are the profile's): a change made in this flight counts.
        if (own.Count > 0)
            try { AtomicFile.WriteText(MonitorFlagPath, string.Join("\n", own)); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { Originals.AppendLog("Launch in 2D: settings changed in this flight will not be kept (" + e.Message + ")."); }
        return [.. written, .. SetFlightOnlyBack("Launch in 2D")];
    }

    private (string Key, bool Pending) _updatePending = ("", false);
    /// <summary>The applied profile's files were installed by an earlier DCS Control and this version would install other
    /// ones (<see cref="WritersChanged"/>): until the next Launch DCS or Apply, a DCS started any other way runs the
    /// earlier version's engine and layers (GitHub #72: updated, then DCS started from its own shortcut a minute later).
    /// Checked only when the record names another version, once per record and version (the plan hashes the bundled
    /// components). False while DCS runs, when nothing is applied, or when the paths changed (that is a re-apply anyway).</summary>
    public bool UpdateNotInstalled(AppliedProfile? applied, InventorySnapshot inventory)
    {
        if (applied is null || inventory.DcsRunning || string.Equals(applied.Journal.AppVersion, ProductInfo.Version, StringComparison.Ordinal)
            || !SamePaths(inventory, applied)) return false;
        var key = applied.Journal.Id + "|" + applied.Journal.AppVersion + "|" + ProductInfo.Version;
        lock (this)
        {
            if (_updatePending.Key == key) return _updatePending.Pending;
        }
        bool pending;
        try
        {
            using var hashes = Hashing.Scope();
            pending = WritersChanged(applied.Profile, inventory, applied.Journal, out _, out _, out _);
        }
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException or InvalidOperationException) { return false; }
        lock (this) _updatePending = (key, pending);
        return pending;
    }

    /// <summary>This version would install other files for the applied draft than the applied record holds
    /// (<see cref="InstalledComparison.WritersReason"/>). <paramref name="plan"/> is the plan when it differs, for the
    /// re-apply, and <paramref name="reason"/> says why.</summary>
    /// <param name="preview">The plan built for the check, also when nothing differs; null when it could not be built.</param>
    private bool WritersChanged(VrProfile draft, InventorySnapshot inventory, TransactionJournal journal, out ApplyPlan? plan, out string? reason, out ApplyPlan? preview)
    {
        plan = null; reason = null; preview = null;
        ApplyPlan next;
        try { next = preview = Preview(draft, inventory); }
        // A plan that cannot be built now (a component missing) is not this check's to report: the intact applied profile
        // still launches, as before.
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException) { return false; }
        if (InstalledComparison.WritersReason(draft, next, journal) is not { } why) return false;
        plan = next; reason = why;
        return true;
    }

    /// <summary>
    /// For the Checks and Live mode: a registered OpenXR layer the applied profile moves (Ultraleap hand tracking below Quad
    /// Views, the eye-tracker bridge below the add-ons) was turned on or off in Windows after the last launch, so the
    /// applied launch no longer matches it. Cheap (no plan is built): only the registered layers count; Launch DCS compares
    /// the whole layer environment (<see cref="InstalledComparison.LayerChange"/>). Null when nothing changed or no profile is applied.
    /// </summary>
    public string? RegisteredLayerChange(InventorySnapshot inventory)
    {
        if (ReadAppliedProfile() is not { } applied || InstalledComparison.InstalledEnvironment(applied.Journal) is not { } installed) return null;
        var launchProfile = applied.Profile.ForLaunch();
        // A profile on the bundled Quad Views records that copy under the same layer name as the pilot's own: not theirs.
        // An earlier version recorded the launch without the pilot's own Quad Views in the chain (moved there in 0.7.7,
        // #65): until Launch DCS applies again, wanting it is the update's doing, not a change in Windows.
        var bundledQuad = launchProfile.QuadViews == QuadProvider.QuadViewsFoveated
            || !string.Equals(applied.Journal.AppVersion, ProductInfo.Version, StringComparison.Ordinal);
        var recorded = InstalledComparison.LayerList(installed).Where(n => DeploymentPlanner.RegisteredLayerTitle(n) is not null
            && !(bundledQuad && n.Equals(DeploymentPlanner.QuadViewsLayerName, StringComparison.OrdinalIgnoreCase))).ToArray();
        var wanted = DeploymentPlanner.RegisteredLayersLoaded(launchProfile, inventory, PerceptionLayerPresent)
            .Where(n => !(bundledQuad && n.Equals(DeploymentPlanner.QuadViewsLayerName, StringComparison.OrdinalIgnoreCase))).ToArray();
        var change = InstalledComparison.DescribeRegisteredChange(wanted.Except(recorded, StringComparer.OrdinalIgnoreCase), recorded.Except(wanted, StringComparer.OrdinalIgnoreCase));
        if (change is null) return null;
        change = char.ToUpperInvariant(change[0]) + change[1..];
        return inventory.DcsRunning
            ? change + " after DCS was started. DCS reads its OpenXR layers only when it starts: this takes effect at the next Launch DCS."
            : change + " after the last launch. Launch DCS applies the profile again with it.";
    }

    /// <summary>The draft uses the app's saved DLSS 5 runtime copy (or has it loaded, off) and that copy is no longer the installed one.</summary>
    private bool SavedRuntimeReplaced(VrProfile draft, TransactionJournal journal)
    {
        if (!NamesNoRuntime(draft) || SavedRuntime.Current() is not { } saved) return false;
        var installed = journal.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals(NeuralRuntimeStore.FileName, StringComparison.OrdinalIgnoreCase));
        return installed is not null && installed.InstalledSha256 != saved.Sha256;
    }

    /// <summary>
    /// Pimax Play's Quad View values changed since Apply: rewrites only the bundled Quad Views settings.cfg and
    /// pimax-fovea.json of the applied profile, through <see cref="OriginalsStore.UpdateInstalled"/>. Returns false when a full apply is needed instead: the profile was applied without pimax-fovea.json, other
    /// installed files depend on the values (Cheeky's INI, OFXR's), the installed settings are not exactly what Apply wrote, or
    /// a file changed. <paramref name="message"/> says what changed, also for the full apply that then writes it; null when nothing did.
    /// </summary>
    private bool TryUpdatePimaxFovea(AppliedProfile applied, out string? message)
    {
        message = null;
        var profile = applied.Profile;
        // On the monitor nothing of Pimax Play's is written: there is nothing to update.
        if (profile.Desktop || !PimaxFovea.UsesPimaxPlay(profile)) return true;
        var resolved = PimaxFovea.ResolveSettled(profile);
        // Pimax Play's settings cannot be read now: the applied values stay.
        if (resolved.Pimax is not { } pimax) return true;
        if (applied.Fovea is not { } written) return PimaxFovea.ChangedSinceApply(profile) is null;
        var now = resolved.Profile;
        if (PimaxFovea.SameFovea(now, written)) return true;
        message = PimaxFovea.Updated(pimax, profile.Gaze, written);
        var before = profile with { FoveaWidth = written.FoveaWidth, FoveaHeight = written.FoveaHeight, QuadFocusScale = written.QuadFocusScale, PeripheralScale = written.PeripheralScale, QuadEdgeBlend = written.QuadEdgeBlend, QuadVerticalOffset = written.QuadVerticalOffset, QuadHorizontalOffset = written.QuadHorizontalOffset,
            QuadGazeSideOffset = written.QuadGazeSideOffset, QuadRightSideOffset = written.QuadRightSideOffset };
        if (profile.UsesCheeky && ConfigurationWriters.Cheeky(before) != ConfigurationWriters.Cheeky(now)) return false;
        if (ConfigurationWriters.Ofxr(before) != ConfigurationWriters.Ofxr(now)) return false;
        if (ProfileValidation.Validate(ResolveNeuralRuntime(now)).Any(i => i.Severity == IssueSeverity.Error)) return false;
        var source = Path.Combine(DistributionRoot, "components/quadviews/settings.cfg");
        if (!File.Exists(source) || !File.Exists(source + ".sha256") || Hashing.FileSha256(source) != File.ReadAllText(source + ".sha256").Trim()) return false;
        var folder = Path.GetDirectoryName(applied.ProfilePath)!;
        var settings = Path.Combine(folder, "quadviews", "settings.cfg"); var foveaFile = Path.Combine(folder, AppliedFovea.FileName);
        var utf8 = new UTF8Encoding(false); var provider = File.ReadAllText(source);
        // Exactly what Apply wrote for the old values, so the update changes nothing but the focus values.
        if (!File.Exists(settings) || !File.ReadAllBytes(settings).AsSpan().SequenceEqual(utf8.GetBytes(provider + "\n" + ConfigurationWriters.QuadViews(before)))) return false;
        EnsureDcsClosed([settings, foveaFile], ManagedRoot);
        try
        {
            Originals.UpdateInstalled([(settings, utf8.GetBytes(provider + "\n" + ConfigurationWriters.QuadViews(now))),
                (foveaFile, utf8.GetBytes(JsonData.Serialize(AppliedFovea.From(now, pimax.Stamp))))]);
        }
        catch (Exception e) when (e is IOException or InvalidOperationException or InvalidDataException or UnauthorizedAccessException) { return false; }
        return true;
    }

    /// <summary>Starts the reader of the joystick and keyboard combinations when the applied profile uses one. Failure
    /// never fails the launch; it goes to app.log.</summary>
    private void TryStartBindings(int dcsPid)
    {
        try
        {
            if (ReadAppliedProfile() is not { } applied || Bindings.BindingsRuntime.BuildStart(StateRoot, applied.Profile, dcsPid, applied.Executable) is not { } start) return;
            FlightPriority.App.Start(start)?.Dispose();
            AppendAppLog("Reader of the in-flight combinations started.");
        }
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException or System.ComponentModel.Win32Exception) { AppendAppLog("Reader of the in-flight combinations not started: " + e.Message); }
    }

    /// <summary>Starts the CPU Boost helper as its own process (so it survives the app closing) when the applied
    /// profile asks for it. Failure to start it never fails the launch. Returns a line for the launch's status when the
    /// pilot should know (the administrator prompt was declined), else null; every failure goes to app.log.</summary>
    private string? TryStartCpuBoost(int dcsPid, bool in2D = false)
    {
        try
        {
            var start = BuildCpuBoostStart(dcsPid, in2D: in2D);
            if (start is not null) FlightPriority.App.Start(start)?.Dispose();
            // No helper for this launch: one from the flight before must not take over this DCS with its settings.
            else BoostRuntime.RequestStandDown();
            return null;
        }
        catch (System.ComponentModel.Win32Exception e) when (e.NativeErrorCode == 1223) // ERROR_CANCELLED: the UAC prompt was declined
        {
            BoostRuntime.RequestStandDown();
            const string declined = "CPU Boost did not start: the administrator prompt was declined. This flight runs without it.";
            AppendAppLog("CPU Boost helper not started: the administrator (UAC) prompt was declined.");
            return declined;
        }
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException or System.Text.Json.JsonException or System.ComponentModel.Win32Exception)
        {
            AppendAppLog("CPU Boost helper not started: " + e.Message);
            return null;
        }
    }

    /// <summary>One app.log line from the launch; a log that cannot be written never fails it.</summary>
    private void AppendAppLog(string line)
    {
        try { Diagnostics.AppendAppLog(Path.Combine(StateRoot, "app.log"), line); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }

    /// <summary>The boost helper command for the applied profile, or null when the profile uses neither CPU Boost, Free VRAM before flight nor the flight monitor mode, or the
    /// helper is missing. Passes the launched DCS PID (a hint: the Steam edition restarts itself), the launched
    /// executable (to find DCS again after such a restart) and the dcs.log next to the applied options.lua. Starts
    /// nothing.</summary>
    /// <param name="in2D">Launch in 2D: the helper runs as for a monitor profile (<see cref="VrProfile.Desktop"/>, its
    /// <c>--monitor</c> option). CPU Boost and Free VRAM before flight are the pilot's choice for any flight and stay; the
    /// flight monitor mode (it would shrink the game's own screen), the desktop Tobii pause (the monitor flight may use
    /// that tracker) and confining the VR runtime are VR-only and are left out. The helper never waits for a headset.</param>
    internal ProcessStartInfo? BuildCpuBoostStart(int dcsPid, string? cliDirectory = null, bool in2D = false)
    {
        var journal = Originals.ReadCurrent();
        JournalEntry? Entry(string file) => journal?.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals(file, StringComparison.OrdinalIgnoreCase));
        var profileEntry = Entry("profile.json");
        if (profileEntry is null || !File.Exists(profileEntry.Path)) return null;
        var profile = JsonData.Deserialize<VrProfile>(File.ReadAllText(profileEntry.Path));
        if (in2D) profile = profile with { Desktop = true };
        if (!profile.UsesBoostHelper) return null;
        var directory = cliDirectory ?? AppContext.BaseDirectory;
        var cli = new[] { "DcsVr.Cli.exe", "DcsVr.Cli" }.Select(name => Path.Combine(directory, name)).FirstOrDefault(File.Exists);
        if (cli is null) return null;
        var start = new ProcessStartInfo(cli) { WorkingDirectory = Path.GetDirectoryName(cli)! };
        var arguments = new List<string> { "boost", "--state", StateRoot, "--profile", profileEntry.Path, "--dcs-pid", dcsPid.ToString(System.Globalization.CultureInfo.InvariantCulture) };
        if (Entry("launch.json") is { } launchEntry && File.Exists(launchEntry.Path))
            arguments.AddRange(["--dcs-exe", JsonData.Deserialize<LaunchConfiguration>(File.ReadAllText(launchEntry.Path)).Executable]);
        if (BoostRuntime.DcsLogFromOptions(Entry("options.lua")?.Path) is { } log) arguments.AddRange(["--dcs-log", log]);
        if (in2D) arguments.Add(BoostArguments.MonitorOption);
        foreach (var argument in arguments) start.ArgumentList.Add(argument);
        // Elevation is requested only when the profile opts in, so services under other accounts can be moved. The
        // elevated helper is started hidden: closing a visible console would end it before it restores.
        if (profile.BoostHelperElevated) { start.UseShellExecute = true; start.Verb = "runas"; start.WindowStyle = ProcessWindowStyle.Hidden; }
        else { start.UseShellExecute = false; start.CreateNoWindow = true; }
        return start;
    }

    /// <summary>Verifies the complete installed launch contract without executing the game. <paramref name="in2D"/>: the
    /// start info of Launch in 2D (the same checks; <see cref="LaunchArguments.ForceDisableVr"/> added).</summary>
    public ProcessStartInfo PrepareLaunchApplied(bool in2D = false)
    {
        using var hashes = Hashing.Scope();
        var current = Originals.Read() is { State: "applied", Current: { } applied } ? applied : null;
        // Launching writes nothing: a DCS_server.exe of this install may run next to the DCS it starts.
        EnsureDcsClosed(current?.Entries.Select(e => e.Path), ManagedRoot, binHelpers: false);
        if (current is null) throw new InvalidOperationException("No profile is applied. Launch DCS from DCS Control to apply one.");
        // DCS is closed: a 3D audio kill-switch flag the module never took would start this session switched off.
        foreach (var module in current.Entries.Where(e => Path.GetFileName(e.Path).Equals("DcsQvCull.dll", StringComparison.OrdinalIgnoreCase)))
            if (Path.GetDirectoryName(module.Path) is { } folder && Binaural.RemoveStaleKillFlag(folder)) Originals.AppendLog("Removed a 3D audio switch flag left from the last DCS session.");
        var launch = InstalledComparison.VerifyInstalled(current);
        if (!File.Exists(launch.Executable)) throw new IOException("DCS executable is missing: " + launch.Executable);
        if (LaunchSafety.LauncherRestartBlocked && KeepsLauncher(current)) throw new InvalidOperationException(LaunchSafety.LauncherBlockedMessage);
        LaunchSafety.EnsureNotElevated(launch.Executable);
        // Steam's launch identifiers stop the Steam edition from restarting itself, so Steam itself must already run.
        if (launch.Environment.ContainsKey("SteamAppId"))
        {
            if (!LaunchSafety.SteamRunning()) throw new InvalidOperationException("Start Steam before launching the Steam edition of DCS.");
        }
        // The applied files tell which Saved Games folder this profile was written to (options.lua first).
        var start = BuildStartInfo(launch, current.Entries.OrderBy(e => Path.GetFileName(e.Path).Equals("options.lua", StringComparison.OrdinalIgnoreCase) ? 0 : 1).Select(e => e.Path), in2D);
        // Read at each launch, not saved with the profile: the pilot may have switched the headset to another rate since.
        if (!in2D && SavedDraft(current) is { } draft && HeadsetRefresh.ForModule(draft) is { } hz) start.Environment[HeadsetRefresh.LaunchVariable] = hz;
        else start.Environment.Remove(HeadsetRefresh.LaunchVariable);
        // Launch in 2D: the engine hook leaves the VR menu's hangar alone (there is no VR menu).
        if (in2D) start.Environment[LaunchArguments.MonitorVariable] = "1"; else start.Environment.Remove(LaunchArguments.MonitorVariable);
        return start;
    }

    /// <summary>The applied profile shows the DCS launcher (its saved draft has <see cref="VrProfile.KeepDcsLauncher"/>).</summary>
    private static bool KeepsLauncher(TransactionJournal journal) => SavedDraft(journal)?.KeepDcsLauncher == true;

    /// <summary>The applied profile's saved draft, or null when it cannot be read.</summary>
    private static VrProfile? SavedDraft(TransactionJournal journal)
    {
        var saved = journal.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals("profile.json", StringComparison.OrdinalIgnoreCase));
        try { return saved is not null && File.Exists(saved.Path) ? JsonData.Deserialize<VrProfile>(File.ReadAllText(saved.Path)) : null; }
        catch (Exception e) when (e is IOException or InvalidDataException or System.Text.Json.JsonException or UnauthorizedAccessException) { return null; }
    }

    /// <param name="savedGamesPaths">The applied files; when they are in a Saved Games folder other than the one DCS uses
    /// by default, DCS is told that folder with -w (<see cref="LaunchArguments"/>).</param>
    /// <param name="in2D">Launch in 2D: DCS starts on the monitor (<see cref="LaunchArguments.ForceDisableVr"/>).</param>
    public static ProcessStartInfo BuildStartInfo(LaunchConfiguration launch, IEnumerable<string?>? savedGamesPaths = null, bool in2D = false)
    {
        var start = new ProcessStartInfo(launch.Executable) { UseShellExecute = false, WorkingDirectory = Path.GetDirectoryName(launch.Executable)! };
        foreach (var value in launch.Environment) start.Environment[value.Key] = value.Value;
        foreach (var argument in LaunchArguments.For(launch.Executable, savedGamesPaths ?? [], in2D)) start.ArgumentList.Add(argument);
        return start;
    }
}
