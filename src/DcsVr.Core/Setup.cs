using System.Text.Json;

namespace DcsVr.Core;

public enum CheckState { Pass, Error, Warning, Manual }
public sealed record ReadinessCheck(string Id, CheckState State, string Title, string Detail, string? Guide = null);
public sealed record ReadinessReport(DateTimeOffset CapturedAt, string ProfileId, IReadOnlyList<ReadinessCheck> Checks)
{
    public bool CanPrepare => Checks.All(c => c.State != CheckState.Error);
}

public static class Readiness
{
    /// <summary>Running headset route; replaceable so tests never depend on what runs on the build machine.</summary>
    public static Func<ActiveRouteState> ActiveRouteProvider { get; set; } = () => SetupDetection.DetectActiveRoute();

    /// <remarks>An applied profile is never a blocker: Launch DCS writes the new profile over it.</remarks>
    public static ReadinessReport Check(VrProfile profile, InventorySnapshot inventory, ControlService service)
    {
        // A draft without its own DLSS 5 runtime file is checked with the app's saved copy, exactly as Preview deploys it.
        // What will run: the VR settings Optimizations only keeps for later are not checked.
        profile = HeadsetRefresh.Resolve(service.ResolveNeuralRuntime(profile).ForLaunch());
        var checks = new List<ReadinessCheck>();
        void Add(string id, CheckState state, string title, string detail, string? guide = null) => checks.Add(new(id, state, title, detail, guide));
        foreach (var issue in ProfileValidation.Validate(profile, inventory))
            Add(issue.Code, issue.Severity switch { IssueSeverity.Error => CheckState.Error, IssueSeverity.Info => CheckState.Manual, _ => CheckState.Warning }, "Settings", issue.Message);
        if (Enum.IsDefined(profile.FpsLimit) && !profile.Desktop) checks.AddRange(FramePacing.Checks(profile, service.PacingInventory(profile, inventory)));
        Add("game", File.Exists(inventory.DcsExecutable) && File.Exists(inventory.OptionsPath) ? CheckState.Pass : CheckState.Error,
            "DCS and Saved Games", "Select DCS.exe and the options.lua for the Saved Games profile you will use.", "paths");
        Add("closed", inventory.DcsRunning ? CheckState.Error : CheckState.Pass, "DCS is closed", "Close DCS before applying or restoring files.");
        // DCS's updater or dedicated server from this install (ControlService.EnsureDcsClosed): an update or repair must
        // finish first; a dedicated server stops only writes into DCS's bin folder, launching next to it works.
        foreach (var helper in DcsProcess.RunningHelpers().Where(h => SameInstall(h.ImagePath, inventory.DcsExecutable)))
            Add("dcs-helper-" + helper.Name.ToLowerInvariant(), helper.Name.Equals("DCS_updater", StringComparison.OrdinalIgnoreCase) ? CheckState.Error : CheckState.Warning,
                helper.Name == DcsProcess.ServerName ? "DCS.exe (dedicated server)" : helper.FileName, DcsProcess.HelperCheck(helper));
        try
        {
            if (inventory.DcsExecutable is { } exe && File.Exists(exe)) LaunchSafety.EnsureNotElevated(exe);
            else if (LaunchSafety.CurrentProcessElevated) throw new InvalidOperationException(LaunchSafety.AppElevatedMessage);
            Add("elevation", CheckState.Pass, "Runs without admin rights", "DCS starts without administrator rights, so it loads the headset software and add-ons this profile sets up.");
        }
        catch (InvalidOperationException e) { Add("elevation", CheckState.Error, "Runs without admin rights", e.Message); }
        // DCS's bin folder receives only the Cheeky loader and its files (DLSS 5, Foveated SR); everything else goes to Saved Games.
        LaunchSafety.ForgetWriteProbes();
        var writable = LaunchSafety.UnwritableFolders(profile, inventory);
        // Folders Launch DCS can get access to itself (one Windows prompt) are a warning, as in ProfileValidation.
        var grantable = writable.All(f => LaunchSafety.PermissionsDenyWrite(f) && LaunchSafety.CanGrant(f));
        Add("write-access", writable.Count == 0 ? CheckState.Pass : grantable ? CheckState.Warning : CheckState.Error, "Write access to game folders",
            writable.Count == 0 ? "DCS Control can write every file it needs." : "Not writable for your Windows user: " + string.Join(" ", writable.Select(f => f + ": " + LaunchSafety.WriteAdvice(f))));
        // DCS's OpenXR loader opens only plain ASCII paths (LayerLocation): said when no ASCII folder could be found.
        if (!profile.Desktop && service.LayerFolder.Kind == LayerFolderKind.Unavailable)
            Add("layer-folder", CheckState.Warning, "OpenXR layers", service.LayerFolder.Note!);
        checks.AddRange(DxgiChecks(profile, service.ForeignDxgi(profile, inventory), service.GraphicsAddon(inventory)));
        var running = profile.Desktop ? new ActiveRouteState(null, "", default) : ActiveRouteProvider();
        if (running.Contradicts(profile))
            Add("route-mismatch", running.SteamVrHeadset || profile.OnSteamVrHeadset || profile.OnMetaLink ? CheckState.Warning : CheckState.Error, "Headset route", running.Summary + " This profile uses " + HeadsetRoute.Describe(profile) + ". Change the headset in the top bar, or close the other headset software.");
        else if (running.Runs(profile)) Add("route-mismatch", CheckState.Pass, "Headset route", running.Summary);
        else if (profile.Runtime == RuntimeKind.VirtualDesktop && !profile.OnMetaLink && !profile.Desktop)
            Add("virtual-desktop", CheckState.Warning, "Virtual Desktop", running.PimaxBesideVirtualDesktop ? running.Summary : "Virtual Desktop is not streaming through VDXR. Connect the Quest, and set OpenXR Runtime to VDXR in the Streamer app.", "virtualdesktop");
        if (inventory.DcsExecutable is { } dcs && DeploymentPlanner.SteamEdition(dcs))
            Add("steam-relaunch", CheckState.Manual, "Steam edition launch", "Keep Steam running and start DCS with Launch DCS in this app. DCS then starts with this profile instead of restarting through Steam without it.");
        if (profile.KeepDcsLauncher && LaunchSafety.LauncherRestartBlocked)
            Add("dcs-launcher", CheckState.Error, "DCS launcher", LaunchSafety.LauncherBlockedMessage);
        else if (profile.KeepDcsLauncher && LaunchSafety.LauncherRestartUnknown)
            Add("dcs-launcher", CheckState.Warning, "DCS launcher", LaunchSafety.LauncherUnknownMessage);
        // DLSS 5 changes the image it runs on: with HUD_MFD_after_DLSS DCS draws the HUD and MFDs afterwards, sharp and
        // without ghosting. DCS Control does not edit autoexec.cfg.
        if (profile.NeuralRendering && inventory.OptionsPath is not null)
            Add("hud-after-dlss", inventory.AutoexecHudAfterDlss == true ? CheckState.Pass : CheckState.Warning, "HUD after DLSS",
                inventory.AutoexecHudAfterDlss == true ? "autoexec.cfg draws the HUD and MFDs after DLSS, so DLSS 5 leaves them sharp."
                    // The Config folder of the selected options.lua: Saved Games\DCS.openbeta for an open beta, not always DCS.
                    : $"DLSS 5 can blur or ghost the HUD and MFDs. To keep them sharp, add HUD_MFD_after_DLSS = true to {Path.Combine(Path.GetDirectoryName(Path.GetFullPath(inventory.OptionsPath)) ?? "", "autoexec.cfg")} (create the file if needed).");
        // Parts of the engine module made for known DCS builds stay off on another one. The Engine page says so, but a pilot
        // with frame generation and Engine Optimizations off has no reason to open it (open item 9).
        if (profile.UsesEngineModule && inventory.OptionsPath is { } engineOptions && File.Exists(engineOptions)
            && EngineOptimizations.Read(engineOptions, null, inventory.DcsRunning).VersionWarnings is { Count: > 0 } offOnThisBuild)
            Add("engine-dcs-version", CheckState.Warning, "DCS version", "At the last DCS start: " + string.Join(" ", offOnThisBuild));
        // 3D headphone audio: the set picked is still in the library, the head pose has its layer, and what the module said
        // at the last DCS start (it stays off, with DCS's own sound, on anything unexpected).
        if (profile.UsesBinauralAudio)
        {
            if (!profile.BinauralHrtf.Equals(Binaural.DefaultHrtf, StringComparison.OrdinalIgnoreCase) && Binaural.IsValidHrtfName(profile.BinauralHrtf) && !service.Hrtf.Contains(profile.BinauralHrtf))
                Add("audio-hrtf-missing", CheckState.Warning, "3D headphone audio", $"Your ear profile \"{profile.BinauralHrtf}\" is missing, so the generic one is used. Import the SOFA file again under Sound, or choose Generic.");
            if (profile.UsesHeadPosePublish && !service.PerceptionLayerPresent)
                Add("audio-head-pose", CheckState.Manual, "3D headphone audio", "Head tracking between frames is not available in this version of DCS Control. Sounds follow DCS's own head position.");
            // Only about a DCS start that had it on (the applied profile's), never one from before it was turned on.
            if (inventory.OptionsPath is { } audioOptions && File.Exists(audioOptions) && service.ReadAppliedProfile()?.Profile.ForLaunch().UsesBinauralAudio == true
                && Binaural.ReadStatus(audioOptions, inventory.DcsRunning) is { } audio)
            {
                if (audio.State == "off" && audio.Reason is { } reason)
                    Add("audio-status", CheckState.Warning, "3D headphone audio", $"At the last DCS start it stayed off: {reason}. DCS's own sound played.");
                if (audio.HrtfFallback is { } refused)
                    Add("audio-hrtf-refused", CheckState.Warning, "3D headphone audio", $"At the last DCS start your ear profile{(refused == Binaural.ModulePersonalSet ? "" : $" \"{refused}\"")} could not be used ({audio.HrtfFallbackReason}), so the generic one played. Import the SOFA file again under Sound.");
                else if (audio.Backoffs > 0)
                    Add("audio-backoff", CheckState.Manual, "3D headphone audio", $"At the last DCS start it rendered fewer sounds in 3D to stay within its CPU budget{(audio.MaxObjectsNow is { } n ? $" (down to {n})" : "")}. Raise CPU budget under Sound if your CPU has room, or lower Maximum 3D sounds.");
                // Cockpit space's first CPU step: its early reflections went off (the tail stayed).
                if (audio.CockpitSpace is { EarlyOffs: > 0 } space)
                    Add("audio-space-early", CheckState.Manual, "Cockpit space", $"At the last DCS start Cockpit space left out its close reflections {(space.EarlyOffs == 1 ? "once" : space.EarlyOffs + " times")} to stay within the CPU budget. Raise CPU budget under Sound if your CPU has room, or choose Subtle.");
            }
        }
        // VectorXR: off for DCS, or kept for its head rotation with its settings read (VectorXr.Checks).
        checks.AddRange(VectorXr.Checks(profile, inventory));
        if (ProcessLasso.Check(profile, inventory) is { } lasso) checks.Add(lasso);
        // Turbo mode of a Quad Views that is not the bundled one, with frame generation (OwnQuadTurbo).
        if (OwnQuadTurbo.Check(profile, inventory) is { } turbo) checks.Add(turbo);
        // Ultraleap with Quad Views in the chain is moved below it (GitHub #20, #35): not one of the add-ons that load first.
        var handsMoved = OtherLayers.HandsBelowQuadViews(profile, inventory, service.PerceptionLayerPresent);
        if (handsMoved)
            Add("hand-tracking", CheckState.Pass, "Ultraleap hand tracking", "Installed. Launch DCS loads it below Quad Views, so DCS keeps its quad views. Other games keep it as it is.");
        // Turned on or off in Windows after the last launch: the applied launch does not have it yet.
        if (service.RegisteredLayerChange(inventory) is { } layersChanged)
            Add("layers-changed", inventory.DcsRunning ? CheckState.Warning : CheckState.Manual, "OpenXR layers changed", layersChanged);
        // Other programs' layers by name (OtherLayers): known harmless ones get a short line, OpenXR Toolkit and motion
        // compensation their own, any other the general warning. None is turned off here.
        var foreign = inventory.Layers.Where(l => l.Enabled && !GazeBridge.IsManaged(l, profile) && !GazeBridge.IsGazeLayer(l) && !VectorXr.Is(l)
            && !(handsMoved && string.Equals(l.Name, HandTrackingLayer.LayerName, StringComparison.OrdinalIgnoreCase))).ToArray();
        checks.AddRange(OtherLayers.Checks(profile, foreign, OtherLayers.QuadViewsInDcs(profile, inventory, service.PerceptionLayerPresent)));
        var manifest = HeadsetRoute.Manifest(profile, inventory);
        if (!profile.Desktop) try
        {
            using var json = JsonDocument.Parse(File.ReadAllText(manifest ?? throw new InvalidDataException(HeadsetRoute.RuntimeMissing(profile))));
            var relative = json.RootElement.GetProperty("runtime").GetProperty("library_path").GetString();
            var dll = Path.GetFullPath(relative ?? throw new InvalidDataException("Runtime library path is empty."), Path.GetDirectoryName(manifest)!);
            if (!NativeBinary.IsX64(dll)) throw new InvalidDataException("The selected runtime library is missing or is not x64: " + dll);
            // DCS's OpenXR loader opens the runtime's file as it opens the layers' (LayerLocation): plain ASCII paths only.
            if (LayerLocation.IsAscii(manifest!) && LayerLocation.IsAscii(dll)) Add("runtime", CheckState.Pass, "Selected OpenXR runtime", manifest! + " → " + dll);
            else Add("runtime", CheckState.Warning, "Selected OpenXR runtime", manifest! + " → " + dll + ". DCS's OpenXR loader cannot open a path with accents or other letters outside plain English, so DCS does not find the headset. Install the headset's software (for SteamVR: in another Steam library) in a folder without them.", HeadsetRoute.RuntimeGuide(profile));
        }
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException or JsonException or KeyNotFoundException or ArgumentException or InvalidOperationException)
        { Add("runtime", CheckState.Error, "Selected OpenXR runtime", e.Message, HeadsetRoute.RuntimeGuide(profile)); }
        var missingVc = new[] { "vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll" }.Where(n => !NativeBinary.IsX64(Path.Combine(Environment.SystemDirectory, n))).ToArray();
        var vcFile = Path.Combine(Environment.SystemDirectory, "vcruntime140.dll");
        // The numeric parts: older runtimes report "14.29.30139.0 built by: vcwrkspc" as FileVersion.
        var vcInfo = File.Exists(vcFile) ? System.Diagnostics.FileVersionInfo.GetVersionInfo(vcFile) : null;
        var vcVersion = vcInfo is null ? null : $"{vcInfo.FileMajorPart}.{vcInfo.FileMinorPart}.{vcInfo.FileBuildPart}.{vcInfo.FilePrivatePart}";
        var currentVc = Version.TryParse(vcVersion, out var parsedVc) && parsedVc >= new Version(14, 50);
        Add("vc-runtime", missingVc.Length == 0 && currentVc ? CheckState.Pass : CheckState.Error, "Microsoft C++ x64 runtime",
            missingVc.Length == 0 && currentVc ? "Required x64 C++ runtime libraries are present. Version: " + vcVersion : VcRuntimeProblem(missingVc, vcVersion), "vcredist");
        if (profile.FrameGen == FrameGeneration.Nvidia)
            Add("optical-flow-driver", NativeBinary.IsX64(Path.Combine(Environment.SystemDirectory, "nvofapi64.dll")) ? CheckState.Pass : CheckState.Error,
                "NVIDIA optical-flow driver", "NVIDIA Optical Flow frame generation needs NVIDIA's optical-flow driver, part of the NVIDIA graphics driver for RTX cards. Update the NVIDIA driver, or choose FidelityFX under Frame generation: it runs on any graphics card.", "nvidia");
        // Frame generation and DLSS 5 on a card with 16 GB or less (VramAdvice): said plainly, with the lighter choice.
        if (VramAdvice.Check(profile, GpuInfo.DcsAdapter) is { } vram) checks.Add(vram);
        if (profile.Runtime == RuntimeKind.SboysSteamVr && !profile.SteamVrHeadset && !profile.Desktop)
        {
            var driver = inventory.Drivers.FirstOrDefault(d => d.Name.Contains("customheadset", StringComparison.OrdinalIgnoreCase));
            Add("sboys-registration", driver is { LibraryExists: true, Blocked: false } ? CheckState.Pass : CheckState.Error,
                "Sboys SteamVR driver", driver is null ? "The Sboys driver is not installed. Under Setup, DCS and headset, press Download and verify, then Open Sboys tool and choose About → Install driver. Then press Check this PC." : driver.Blocked ? "SteamVR has disabled or blocked this driver. Enable it in SteamVR Manage Add-ons." : driver.LibraryExists ? driver.Directory : "The registered driver DLL is missing or is not x64.", "sboys");
            if (driver is not null)
                Add("sboys-version", GazeBridge.RuntimeProvidesGaze(inventory) ? CheckState.Pass : driver.Version is null ? CheckState.Warning : CheckState.Error,
                    "Sboys driver version", "Found " + (driver.Version is { } found ? "driver " + found : "a driver without a version") + ". DCS Control works with 1.3.0 or newer. To install it, open the Sboys tool and choose About → Install driver.", "sboys");
            if (profile.Gaze == GazeMode.EyeTracked && (profile.QuadViews != QuadProvider.None || profile.UsesCheeky))
            {
                var gaze = GazeBridge.Find(inventory);
                string? orderable = null;
                try { orderable = gaze is null ? null : GazeBridge.DisableVariable(File.ReadAllText(gaze.ManifestPath)); }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
                if (gaze is null && GazeBridge.RuntimeProvidesGaze(inventory))
                    Add("gaze-bridge", CheckState.Manual, "SteamVR OpenXR eye gaze",
                        "Sboys " + driver?.Version + " gives Quad Views eye tracking through SteamVR. Calibrate eye tracking, then check in the headset that the focus area follows your eyes.", "gaze");
                else
                Add("gaze-bridge", gaze is not null && orderable is not null && NativeBinary.IsX64(gaze.LibraryPath!) ? CheckState.Pass : CheckState.Error, "SteamVR OpenXR gaze bridge",
                    gaze is not null && orderable is null ? "This version of OpenXR-Eye-Trackers is too old to work with Quad Views. Update it, or set Focus movement to Fixed." :
                    gaze is null ? "No eye-tracking bridge for SteamVR was found. Install OpenXR-Eye-Trackers and try its gaze test app, or set Focus movement to Fixed. It is not confirmed on the Crystal Super." : "Eye-tracking bridge found. In the headset, check that the focus area follows your eyes.", "gaze");
            }
        }
        if (profile.Desktop)
            Add("desktop", CheckState.Manual, "Optimizations only", "DCS runs as you set it up, on the monitor or with another headset, with your own VR settings and headset software. DCS Control adds only Engine Optimizations, CPU Boost and the flight helpers you turned on.");
        else if (profile.OnMetaLink)
            Add("headset", CheckState.Manual, "Headset and tracking", "Start Link in the headset (cable or Air Link), and set its refresh rate and resolution in Meta Horizon Link. Turn off Asynchronous Spacewarp in Meta's Oculus Debug Tool: it halves the frame rate.", HeadsetRoute.HeadsetGuide(profile));
        else if (profile.OnPicoConnect)
            Add("headset", CheckState.Manual, "Headset and tracking", "Connect the Pico in PICO Connect, and set its refresh rate and resolution there.", HeadsetRoute.HeadsetGuide(profile));
        else if (profile.OnSteamVrHeadset)
            Add("headset", CheckState.Manual, "Headset and tracking", "Start SteamVR and check that it shows your headset as ready. Set the refresh rate and resolution there, and turn off Motion Smoothing: it halves the frame rate.", HeadsetRoute.HeadsetGuide(profile));
        else if (profile.Runtime == RuntimeKind.VirtualDesktop)
        Add("headset", CheckState.Manual, "Headset and tracking", "Connect the Quest in Virtual Desktop and check its refresh rate and resolution there. Keep Synchronous Spacewarp off: it halves the frame rate.", HeadsetRoute.HeadsetGuide(profile.Runtime));
        else
        Add("headset", CheckState.Manual, "Headset and tracking", "Connect your headset. Before launching DCS, check the image, eye distance, tracking and resolution in Pimax Play (or SteamVR).", HeadsetRoute.HeadsetGuide(profile.Runtime));
        // Also for DLSS 5 and Foveated Super Resolution without Quad Views, whose focus area follows the eyes too. Cheeky reads
        // no XR_FB_eye_tracking_social, the only gaze Link gives (docs/HEADSETS.md).
        if (!profile.Desktop && profile.Gaze == GazeMode.EyeTracked && (profile.QuadViews != QuadProvider.None || profile.UsesCheeky))
            if (profile.OnMetaLink && profile.QuadViews == QuadProvider.None)
                Add("gaze-live", CheckState.Manual, "Eye tracking needs Quad Views", "Over Link, the focus area follows your eyes only with Quad Views on. Without Quad Views it stays in the center: turn on Quad Views, or set Focus movement to Fixed.", "eyetracking");
            else if (profile.OnMetaLink)
                Add("gaze-live", CheckState.Manual, "Eye tracking calibration", "Only a Quest Pro sends eye tracking over Link, with a developer account: in Meta Horizon Link, turn on Developer runtime features and Eye tracking over Link. Then check in the headset that the focus area follows your eyes. Without it, the focus area stays in the center.", "eyetracking");
            else if (profile.OnPicoConnect)
                Add("gaze-live", CheckState.Manual, "Eye tracking calibration", "Check in the headset that the focus area follows your eyes. If PICO Connect sends no eye tracking, it stays in the center: set Focus movement to Fixed.", "eyetracking");
            else if (profile.OnSteamVrHeadset)
                Add("gaze-live", CheckState.Manual, "Eye tracking calibration", "Turn on and calibrate eye tracking in your headset's software, and turn it on in SteamVR. Then check in the headset that the focus area follows your eyes. If the headset sends SteamVR no eye tracking, the focus area stays in the center.", "eyetracking");
            else if (profile.Runtime == RuntimeKind.VirtualDesktop)
            Add("gaze-live", CheckState.Manual, "Eye tracking calibration", "On the Quest Pro, turn on and calibrate eye tracking. In Virtual Desktop's Streaming tab, turn on Forward tracking data to PC. Then check in the headset that the focus area follows your eyes.", "virtualdesktop");
            else
            Add("gaze-live", CheckState.Manual, "Eye tracking calibration", "Turn on and calibrate eye tracking in " + (profile.Runtime == RuntimeKind.SboysSteamVr ? "the headset's software" : "Pimax Play") + ". Then check in the headset that the focus area follows your eyes.", "gaze");
        if (!profile.Desktop)
        Add("pipeline-live", CheckState.Manual, "Image quality in the headset", "In the first flight, check both eyes, cockpit text, the HUD, head motion, latency and the edge of the focus area. If something looks wrong, turn the features on one at a time to find which one causes it.");
        try
        {
            if (service.Originals.Read() is { State: "applied", Current: { } current })
                Add("active-backup", CheckState.Pass, "Applied settings", (service.ReadAppliedProfile()?.Profile?.Name ?? current.ProfileId) + " is applied. Launch DCS writes the new settings over it; the original files stay backed up.");
            var plan = service.Preview(profile, inventory);
            Add("deployment", CheckState.Pass, "Files and components", $"All components are verified and fit together; Launch DCS will write {plan.Files.Count} files. Nothing has been written yet.");
        }
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException or InvalidOperationException or ArgumentException or JsonException)
        { Add("deployment", CheckState.Error, "Files and components", e.Message); }
        return new(DateTimeOffset.UtcNow, profile.Id, checks);
    }

    /// <summary>Both programs run from the same DCS install (the folder above bin); an unknown path counts as the same.</summary>
    internal static bool SameInstall(string? image, string? dcsExecutable)
    {
        if (image is null || dcsExecutable is null) return true;
        try
        {
            string? Install(string exe) => Path.GetDirectoryName(Path.GetDirectoryName(SystemPaths.Canonical(exe)));
            return string.Equals(Install(image), Install(dcsExecutable), StringComparison.OrdinalIgnoreCase);
        }
        catch (Exception e) when (e is ArgumentException or IOException) { return true; }
    }

    /// <summary>What is wrong with the Microsoft C++ runtime: the missing files, or the older version that is installed.</summary>
    internal static string VcRuntimeProblem(IReadOnlyCollection<string> missing, string? version) =>
        missing.Count > 0 ? "Install Microsoft C++ x64 runtime 14.50 or newer. Missing libraries: " + string.Join(", ", missing)
        : $"Version {version ?? "unknown"} is installed. Install Microsoft C++ x64 runtime 14.50 or newer.";

    /// <summary>The dxgi.dll the profile's loader would set aside or chain (<paramref name="dxgi"/>) and ReShade or
    /// another graphics proxy in bin (<paramref name="addon"/>, GitHub #50: said whatever the profile). When the add-on
    /// is that same dxgi.dll, one check says both, not two warnings about one file.</summary>
    public static IEnumerable<ReadinessCheck> DxgiChecks(VrProfile profile, ForeignDxgi? dxgi, GraphicsAddon? addon)
    {
        var same = dxgi is not null && addon is not null && addon.Files.Contains(Path.GetFileName(dxgi.Path), StringComparer.OrdinalIgnoreCase);
        if (dxgi is not null)
        {
            var name = same && addon!.IsReShade ? GraphicsAddons.ReShade : dxgi.Name;
            var detail = profile.KeepOtherDxgi
                ? $"DCS's bin folder has a dxgi.dll from {name} ({dxgi.Path}). DLSS 5 needs that file name, so Launch DCS backs it up and loads it together with DLSS 5: {name} keeps working. If DCS misbehaves with both, turn off Keep existing dxgi.dll under DLSS 5."
                : $"DCS's bin folder has a dxgi.dll from {name} ({dxgi.Path}). DLSS 5 needs that file name, so Launch DCS backs it up and sets it aside while this profile is applied: {name} is off in DCS until Back to stock DCS puts it back.";
            // Kept working, its effects may still cover only part of the image: the add-on's note, said once here.
            if (same && profile.KeepOtherDxgi) detail += " " + GraphicsAddons.EffectsNote + (addon!.IsReShade ? " " + GraphicsAddons.ReShadeCost : "");
            yield return new("foreign-dxgi", CheckState.Warning, same && addon!.IsReShade ? "ReShade's dxgi.dll" : "Another program's dxgi.dll", detail);
        }
        if (addon is not null && !same)
            yield return new("graphics-addon", CheckState.Warning, addon.IsReShade ? "ReShade" : "Another graphics add-on", GraphicsAddons.Describe(addon));
    }
}
