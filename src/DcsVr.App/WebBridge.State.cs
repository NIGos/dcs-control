using System.IO;
using DcsVr.Core;

namespace DcsVr.App;

// The whole state, as every command answers with it, and its parts.
internal sealed partial class WebBridge
{
    /// <summary>This PC's processor, read once: it does not change while the app runs.</summary>
    private static readonly Lazy<CpuTopology> Cpu = new(() => CpuTopology.Detect());

    /// <summary>"Pimax Play changed …" while the applied profile follows Pimax Play and its values changed since Apply;
    /// Launch DCS updates the focus area first.</summary>
    private static string? FoveaChanged(AppliedProfile? applied) =>
        applied is { Profile.Desktop: false } && PimaxFovea.KeepShown(applied.Profile, applied.Fovea) is null && PimaxFovea.UsesPimaxPlay(applied.Profile) && PimaxFovea.Resolve(applied.Profile) is { Pimax: { } pimax } resolved
            && !PimaxFovea.SameFovea(resolved.Profile, applied.Fovea ?? AppliedFovea.From(applied.Profile, null))
            ? PimaxFovea.WillUpdate(pimax, applied.Profile.Gaze, applied.Fovea) : null;
    private (DateTime At, ActiveRouteState Value)? _activeRoute;
    /// <summary>Which route currently drives the headset, refreshed at most every five seconds.</summary>
    private ActiveRouteState ActiveRoute()
    {
        // The offline verification host chooses what is "running" (Readiness.ActiveRouteProvider); it never probes this PC.
        if (offline) return Readiness.ActiveRouteProvider();
        if (_activeRoute is { } cached && DateTime.UtcNow - cached.At < TimeSpan.FromSeconds(5)) return cached.Value;
        var value = SetupDetection.DetectActiveRoute(); _activeRoute = (DateTime.UtcNow, value); return value;
    }
    /// <summary>The draft's checks as the page lists them: validation, the running headset route, the Pimax focus
    /// values and the DCS launcher.</summary>
    /// <summary>DCS Control's files in the DCS shown that the record of originals does not list (see
    /// ControlService.LeftoverFiles); empty when they cannot be read.</summary>
    private IReadOnlyList<LeftoverFile> Leftovers()
    {
        try { return service.LeftoverFiles(CurrentInventory.DcsExecutable, CurrentInventory.OptionsPath); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException) { return []; }
    }
    /// <param name="leftovers">Already read for the same refresh (<see cref="State"/>); read now when null.</param>
    private List<ValidationIssue> Issues(ActiveRouteState? route = null, IReadOnlyList<LeftoverFile>? leftovers = null)
    {
        var activeRoute = route ?? ActiveRoute();
        // DCS running is read now: the scan's flag would keep "Close DCS" listed after DCS exits.
        var issues = ProfileValidation.Validate(service.ResolveNeuralRuntime(_profile), CurrentInventory with { DcsRunning = DcsRunning() }).ToList();
        if (!_profile.Desktop && activeRoute.Contradicts(_profile))
            issues.Insert(0, new("route-mismatch", IssueSeverity.Warning, activeRoute.Summary + " This profile uses " + HeadsetRoute.Describe(_profile) + ". Change the headset in the top bar or use Read settings from this PC before applying."));
        if (FoveaFact(_profile) is { } fact) issues.Add(fact);
        // The record of originals cannot be read: Launch and Apply refuse until Back to stock DCS starts a new one.
        if (service.Originals.Status() is { State: "damaged", Problem: { } damaged })
            issues.Insert(0, new("originals-damaged", IssueSeverity.Error, damaged.StartsWith(OriginalsStore.NewerMessage, StringComparison.Ordinal) ? OriginalsStore.NewerMessage : OriginalsStore.DamagedMessage));
        if ((leftovers ?? Leftovers()) is { Count: > 0 } found)
            issues.Insert(0, new("leftovers", IssueSeverity.Warning, $"DCS Control's files are in DCS without a record of what was there before ({string.Join(", ", found.Take(3).Select(l => Path.GetFileName(l.Path)))}{(found.Count > 3 ? $" and {found.Count - 3} more" : "")}), for example after Windows was reinstalled. They stay active even when DCS starts from Steam. Back to stock DCS removes them."));
        // A helper ended mid-flight (Task Manager, a crash) left the desktop Tobii services stopped; starting them needs
        // administrator rights, so the pilot is asked.
        if (!offline && BoostRuntime.TobiiLeftPaused(service.StateRoot))
            issues.Insert(0, new("tobii-paused", IssueSeverity.Warning, "The desktop Tobii eye tracker is still stopped from an earlier flight. Press Start Tobii (one Windows prompt), or restart the \"Tobii Service\" service."));
        var launcherBlocked = LaunchSafety.LauncherRestartBlocked;
        if (_profile.KeepDcsLauncher && launcherBlocked) issues.Insert(0, new("dcs-launcher", IssueSeverity.Error, LaunchSafety.LauncherBlockedMessage));
        else if (_profile.KeepDcsLauncher && LaunchSafety.LauncherRestartUnknown) issues.Insert(0, new("dcs-launcher", IssueSeverity.Warning, LaunchSafety.LauncherUnknownMessage));
        return issues;
    }
    private object State(IReadOnlySet<string> dcsDefaultKeys, IReadOnlyDictionary<int, string> keyNames)
    {
        var originals = service.Originals.Status();
        // DCS Control's files the record does not list (the record was lost): listed and removed like the others.
        var leftovers = Leftovers();
        var applied = originals.State == "applied" ? service.ReadAppliedProfile() : null;
        var activeRoute = ActiveRoute();
        var issues = Issues(activeRoute, leftovers);
        var launcherBlocked = LaunchSafety.LauncherRestartBlocked;
        // DCS started or closed since the last scan or Check this PC: its row and the "DCS is closed" check follow now.
        var dcsNow = DcsRunning();
        var readiness = _readiness is { } r && r.Checks.Any(c => c.Id == "closed" && (c.State == CheckState.Error) != dcsNow)
            ? r with { Checks = [.. r.Checks.Where(c => c.Id != "closed")] } : _readiness;
        var paced = HeadsetRefresh.Resolve(_profile); var ownCap = service.WithOwnFrameCap(CurrentInventory);
        // Profiles go to the page with every setting (JsonData.ProfileNode): the file leaves out those at their default.
        return new { version = ProductInfo.Version, profile = JsonData.ProfileNode(_profile), presets = PresetsView(), dcs = _dcs, options = _options, inventory = CurrentInventory with { DcsRunning = dcsNow }, pimax = PimaxView(),
            activeRoute = new { route = activeRoute.Id, summary = activeRoute.Summary },
            issues, boostPriority = BoostPlanner.DcsPriority(_profile, Cpu.Value).ToString(), headsetPicture = HeadsetPicture.Estimate(_profile, _eyeResolution, GpuInfo.DcsAdapter?.MemoryBytes), cadence = Enum.IsDefined(_profile.FpsLimit) ? FramePacing.Describe(paced, service.PacingInventory(paced, CurrentInventory)) : null, ownFrameLimit = FramePacing.PositiveNumber(ownCap.DcsSettings.GetValueOrDefault("graphics.maxFPS")), headsetRefresh = HeadsetRefresh.Detect(_profile), foreignDxgi = service.ForeignDxgi(_profile, CurrentInventory), dcsCustomIpd = CurrentInventory.DcsSettings.GetValueOrDefault("VR.custom_IPD_enable") == "true" ? CurrentInventory.DcsSettings.GetValueOrDefault("VR.custom_IPD")?.Trim('"') : null, gpu = new { nvidiaRtx = GpuInfo.Unknown || GpuInfo.HasNvidiaRtx, names = GpuInfo.Names, runtimeSearch = GpuInfo.RuntimeSearchHint, vramGb = GpuInfo.DcsAdapter?.MemoryBytes is { } vramBytes ? VramAdvice.Gb(vramBytes) : (int?)null, lowVram = VramAdvice.IsLow(GpuInfo.DcsAdapter?.MemoryBytes), amdOnly = EngineOptimizations.AmdOnly(GpuInfo.Adapters()), autoEmulatedLists = EngineOptimizations.EmulatedListsAutoOn(), amdCpu = CpuInfo.IsAmd() }, status = _status, report = _report,
            plan = _plan is null ? null : new { foveaStamp = _previewFoveaStamp, files = _plan.Files.Select(f => new { f.Path, f.Purpose, bytes = f.Source.Length, replaces = f.ExpectedSha256 is not null, f.LuaChanges }), environment = _plan.LaunchEnvironment },
            // Recovery: one record of original files, restored with one action.
            originals = new { count = originals.Count + leftovers.Count, files = originals.Files.Concat(leftovers.Select(l => new OriginalItem(l.Path, l.RenameTo is null ? "remove" : "restore", false, l.Detail + "; not in the record of originals"))).ToArray(), state = originals.State, problem = originals.Problem, lastAction = originals.LastAction, lastActionAt = originals.LastActionAt, folder = originals.Folder },
            launchReady = applied is not null, appliedProfile = applied?.Journal.ProfileId, appliedName = applied?.Profile?.Name ?? applied?.Journal.ProfileId,
            // The applied profile.json content, so the page labels a draft "Applied" only when it matches it.
            appliedDraft = applied?.Profile is not null ? JsonData.ProfileNode(ProfileMigrations.Shown(applied)) : null, appliedDcs = applied?.Executable, appliedOptions = applied?.OptionsPath, foveaChanged = FoveaChanged(applied), updateNotInstalled = service.UpdateNotInstalled(applied, CurrentInventory with { DcsRunning = dcsNow }), dcsRunning = dcsNow, launchNotice = LaunchNoticeNow(dcsNow), dcsStuck = DcsStuckLast(dcsNow), dcsStuckIds = DcsStuckIds(DcsStuckLast(dcsNow)), vramLine = dcsNow ? null : _vramLine,
            // The combinations of the last apply: the page tells by them what was changed since.
            appliedCombinations = applied is null ? null : AppliedCombinations(),
            // The settings Live mode writes while DCS runs (LiveSettings): the page tags them.
            liveFields = LiveSettings.AvailableFields(applied?.Profile, applied?.Journal, CurrentInventory.DcsSettings), livePartly = LiveSettings.PartlyFields(applied?.Profile),
            savedRuntime = SavedRuntimeView(), retainedRuntime = RetainedRuntime(), sboysReady = _sboys is not null, launcherBlocked, launcherUnknown = LaunchSafety.LauncherRestartUnknown, dcsDefaultKeys, keyNames, readiness,
            // 3D headphone audio: the pilot's own HRTF sets (the generic one is always there), and whether this build has
            // the pupil shift layer that publishes the head pose.
            // The SOFA converter (DcsVr.Cli hrtf-convert, out of process) ships with every build: nothing is probed here.
            ownQuadViews = OwnQuadViewsView(_profile), addOnOffers = AddOnOffers.For(_profile, CurrentInventory, service.PerceptionLayerPresent, service.LoadedGraphicsAddon(_profile, CurrentInventory)), addOns = OtherLayers.AddOns(_profile, CurrentInventory, service.PerceptionLayerPresent), engine = EngineView(_profile), appliedEngine = applied?.Profile is { } appliedFacts ? EngineView(appliedFacts) : null, appliedEngineRuns = applied?.Profile.EngineRuns, hrtfSets = service.Hrtf.List(), headPoseLayer = service.PerceptionLayerPresent };
    }
    /// <summary>The Quad Views summary's facts (GitHub #65): off = Launch DCS turns off the pilot's own Quad Views for DCS
    /// (the planner's rule), installed = one is registered and on in Windows.</summary>
    private object OwnQuadViewsView(VrProfile draft) { var (off, installed) = service.OwnQuadViews(draft, CurrentInventory); return new { off, installed, turbo = OwnQuadTurbo.TurnsOwnQuadViewsOff(draft, CurrentInventory), vectorXr = VectorXr.RunsQuadViews(draft, CurrentInventory) }; }
    /// <summary>The Engine page's facts from the profile's own rule (GitHub #34), so the page keeps no second list of parts:
    /// runs = Engine Optimizations run in DCS (<see cref="VrProfile.EngineRuns"/>), nothingToRun = on with no part on,
    /// moduleUsed = Launch DCS installs the module (the planner's condition).</summary>
    private object EngineView(VrProfile draft) { var f = ControlService.EngineFacts(draft, service.DistributionRoot); return new { runs = f.Runs, nothingToRun = f.NothingToRun, moduleUsed = f.ModuleUsed }; }
    /// <summary>The app's saved DLSS 5 runtime copy, shown on the DLSS 5 page; null when there is none (or it was forgotten).</summary>
    private object? SavedRuntimeView() => service.SavedRuntime.Current() is { } s
        ? new { path = s.Path, version = s.Version, sha256 = s.Sha256, originalPath = s.OriginalPath, originalExists = File.Exists(s.OriginalPath), savedAt = s.SavedAt, modified = s.Modified, note = GpuInfo.RuntimeNote(s.Modified) } : null;
    /// <summary>A forgotten copy kept because the applied profile was installed from it.</summary>
    private string? RetainedRuntime() => service.SavedRuntime.Read() is { Forgotten: true } s ? s.Path : null;
    /// <summary>Pimax Play's Quad View page as Pimax Play shows it, with the bundled Quad Views values it converts to.</summary>
    private object PimaxView()
    {
        if (PimaxFovea.Read() is not { } s) return new { found = false, path = PimaxFovea.SettingsPath, explanation = PimaxFovea.Explanation };
        // The per-eye resolution the headset runtime recommended in DCS's last session, for the focus size in pixels.
        var eye = _eyeResolution;
        var c = s.Converted;
        return new { found = true, path = s.Path, modified = s.Modified, mode = s.Play.Mode, controls = s.Play.Controls, shownSize = s.ShownSize is { } was ? new { width = was.Width, height = was.Height } : null, @short = s.Short, mismatch = s.Mismatch,
            preset = s.Preset, presetName = s.PresetName, level = s.Level, quadViewsOff = s.QuadViewsOff, nativeOff = s.NativeOff, nativeOffWarning = s.NativeOff ? PimaxFovea.NativeOffText() : null, presetNote = s.Preset ? PimaxFovea.PresetNote(s) : null,
            capNote = PimaxFovea.CapNote(s), leftEye = s.LeftEye, rightEye = s.RightEye, fromQuickSliders = s.FromQuickSliders, gazeScale = s.GazeResolutionScale,
            peripheryScale = s.PeripheryResolutionScale, transitionMode = s.Play.TransitionMode, converted = c, stamp = s.Stamp, summary = PimaxFovea.Summary(s),
            notes = PimaxFovea.Notes(s).Skip(1), explanation = PimaxFovea.Explanation, sizeNote = PimaxFovea.SizeNote(s),
            eyeResolution = eye is { } e ? new { width = e.Width, height = e.Height,
                focusWidth = PimaxPlayUnits.FocusPixels(e.Width, c.Width, c.FocusScale), focusHeight = PimaxPlayUnits.FocusPixels(e.Height, c.Height, c.FocusScale),
                pimaxFocusWidth = PimaxPlayUnits.FocusPixels(e.Width, c.RequestedWidth, PimaxPlayUnits.FocusDensity(s.GazeResolutionScale)), pimaxFocusHeight = PimaxPlayUnits.FocusPixels(e.Height, c.RequestedHeight, PimaxPlayUnits.FocusDensity(s.GazeResolutionScale)) } : null };
    }
    /// <summary>The Pimax Play fact for checks and readiness, in Pimax Play's own units.</summary>
    private static ValidationIssue? FoveaFact(VrProfile profile)
    {
        if (PimaxFovea.UsesPimaxPlay(profile))
        {
            var resolved = PimaxFovea.Resolve(profile);
            // Quad View Off in Pimax: a plain note (bundled Quad Views renders the profile's own focus either way).
            if (resolved.Pimax is { Preset: true } preset) return new("pimax-fovea", preset.QuadViewsOff || preset.Measured is not null ? IssueSeverity.Info : IssueSeverity.Warning, PimaxFovea.PresetNote(preset));
            return resolved.Pimax is { } pimax ? new("pimax-fovea", pimax.Mismatch is null && PimaxFovea.PlaceWarning(resolved.Profile, pimax) is null ? IssueSeverity.Info : IssueSeverity.Warning, PimaxFovea.Summary(pimax) + (PimaxFovea.Place(pimax.Converted) is null ? " Bundled Quad Views renders the same focus size." : " Bundled Quad Views renders the same focus size in the same place.")
                    + (PimaxFovea.CapNote(pimax) is { } cap ? " " + cap : "") + (PimaxFovea.PlaceWarning(resolved.Profile, pimax) is { } far ? " " + far : "") + (pimax.Mismatch is { } m ? " " + m : ""))
                : new("pimax-fovea", IssueSeverity.Warning, resolved.Notes[0]);
        }
        if (profile.QuadViews == QuadProvider.PimaxNative && PimaxFovea.Read() is { } native)
            return native.NativeOff ? new("pimax-fovea", IssueSeverity.Warning, PimaxFovea.NativeOffText()) : new("pimax-fovea", native.Mismatch is null ? IssueSeverity.Info : IssueSeverity.Warning, "Pimax native Quad Views applies Pimax Play's settings itself. " + PimaxFovea.Summary(native) + (native.Mismatch is { } m2 ? " " + m2 : ""));
        return null;
    }
    /// <summary>The options.lua the engine optimizations belong to: the applied profile's when one is applied (its files
    /// are what DCS runs with), otherwise the selected or detected one.</summary>
    private string? EngineOptionsPath() => service.ReadAppliedProfile()?.OptionsPath ?? _options ?? _inventory.OptionsPath;
}
