namespace DcsVr.Core;

public static class ProfileValidation
{
    /// <summary>The refresh rates of the Virtual Desktop route (Quest 3), the only ones it accepts; ui/features.js QUEST3_REFRESH.</summary>
    public static IReadOnlyList<double> Quest3RefreshHz { get; } = [72, 80, 90, 120];
    /// <summary>The same for a Quest Pro, whose panel ends at 90 Hz; ui/features.js QUESTPRO_REFRESH.</summary>
    public static IReadOnlyList<double> QuestProRefreshHz { get; } = [72, 80, 90];
    /// <summary>The rates the profile's Virtual Desktop headset accepts.</summary>
    public static IReadOnlyList<double> QuestRefreshHz(VrProfile profile) => profile.QuestPro ? QuestProRefreshHz : Quest3RefreshHz;
    /// <summary>Processes that start DCS (Steam, Explorer, Epic, the DCS launcher and updater, this app and its CPU Boost
    /// helper), DCS itself, and core Windows processes: CPU Boost never moves or closes them, whatever pattern matches.</summary>
    public static IReadOnlySet<string> BoostProtectedProcesses { get; } = new HashSet<string>(
    [
        "steam", "steamservice", "explorer", "EpicGamesLauncher", "DCS", "DCS_updater", "DcsControl", "DcsVrControl", "DcsVr.Cli",
        "cmd", "powershell", "pwsh", "conhost", "dllhost", "devenv",
        "csrss", "winlogon", "dwm", "svchost", "lsass", "services", "wininit", "smss", "System", "Idle",
        "System Idle Process", "Registry", "Memory Compression", "fontdrvhost", "audiodg"
    ], StringComparer.OrdinalIgnoreCase);

    /// <summary>The route's own streaming processes, protected like <see cref="BoostProtectedProcesses"/> on that route:
    /// on Quest 3 VD, Virtual Desktop's streamer (it encodes the image) and its service; over Link, Meta's; SteamVR's
    /// wherever SteamVR shows the image: on another SteamVR headset and on the Pimax through SteamVR.</summary>
    public static IReadOnlyList<string> RouteProtectedProcesses(VrProfile profile) =>
        profile.Desktop ? []
        : profile.OnMetaLink ? ["OVRServer_x64", "OVRServiceLauncher", "OVRRedir"]
        : profile.OnPicoConnect ? []
        : profile.Runtime == RuntimeKind.SboysSteamVr ? ["vrserver", "vrcompositor", "vrmonitor"]
        : profile.Runtime == RuntimeKind.VirtualDesktop ? ["VirtualDesktop.Streamer", "VirtualDesktop.Service"] : [];

    /// <summary>Settles feature combinations that cannot run, exactly like the interface's checklist (resolveFeatures in
    /// ui/features.js): Foveated Super Resolution is for stereo only, so Quad Views turns it off (with Quad Views it would redo
    /// DCS's DLSS of the focus views instead of DLSS 5 building on it); Pimax native Quad Views exists only on the Pimax
    /// route and cannot host the focus adapter DLSS 5 needs, so it becomes bundled Quad Views there; with bundled Quad
    /// Views, Cheeky always runs through the focus adapter.</summary>
    public static VrProfile ResolveFeatures(VrProfile profile)
    {
        // Optimizations only keeps the VR settings for the next VR flight; VrProfile.ForLaunch is what runs.
        if (profile.FoveatedDlss && profile.QuadViews != QuadProvider.None) profile = profile with { FoveatedDlss = false };
        if (profile.QuadViews == QuadProvider.PimaxNative && (profile.Runtime != RuntimeKind.Pimax || profile.UsesCheeky))
            profile = profile with { QuadViews = QuadProvider.QuadViewsFoveated };
        // Virtual Desktop has no Pimax Play: its route always uses the profile's own focus values, and on a Quest 3 (no eye
        // tracking) a fixed focus. A Quest Pro keeps the focus movement chosen.
        if (profile.SteamVrHeadset && !profile.OnSteamVrHeadset) profile = profile with { SteamVrHeadset = false };
        if (profile.PicoConnect && !profile.OnPicoConnect) profile = profile with { PicoConnect = false };
        if (profile.MetaLink && !profile.OnMetaLink) profile = profile with { MetaLink = false };
        if (profile.QuestPro && (profile.Runtime != RuntimeKind.VirtualDesktop || profile.MetaLink)) profile = profile with { QuestPro = false };
        if (profile.HeadsetWithoutGaze && profile.Gaze != GazeMode.Fixed) profile = profile with { Gaze = GazeMode.Fixed };
        if (!profile.OnPimaxHeadset && profile.FoveaSource != FoveaSource.Profile) profile = profile with { FoveaSource = FoveaSource.Profile };
        return profile with { QuadFocusAdapter = profile.UsesCheeky && profile.QuadViews == QuadProvider.QuadViewsFoveated };
    }

    /// <summary>options.lua inside Saved Games\DCS*\Config, the only place DCS reads it from.</summary>
    public static bool IsSavedGamesOptions(string path)
    {
        var config = Path.GetDirectoryName(Path.GetFullPath(path));
        var profileRoot = config is null ? null : Path.GetDirectoryName(config);
        return Path.GetFileName(path).Equals("options.lua", StringComparison.OrdinalIgnoreCase) && config is not null && profileRoot is not null
            && Path.GetFileName(config).Equals("Config", StringComparison.OrdinalIgnoreCase) && Path.GetFileName(profileRoot).StartsWith("DCS", StringComparison.OrdinalIgnoreCase);
    }
    /// <summary>A UNC or device path (\\server\share, \\?\UNC\..., \\.\...) or a drive letter mapped to a network share.</summary>
    internal static bool IsRemotePath(string path)
    {
        if (path.StartsWith(@"\\", StringComparison.Ordinal) || path.StartsWith("//", StringComparison.Ordinal)) return true;
        try { return Path.GetPathRoot(path) is { Length: > 0 } root && new DriveInfo(root).DriveType == DriveType.Network; }
        catch (Exception e) when (e is ArgumentException or IOException or UnauthorizedAccessException) { return false; }
    }
    public static IReadOnlyList<ValidationIssue> Validate(VrProfile profile, InventorySnapshot? inventory = null, bool checkRuntimeIdentity = true)
    {
        // The messages are English with numbers like the fields show them ("0.1", not an Italian Windows' "0,1").
        var culture = System.Globalization.CultureInfo.CurrentCulture;
        System.Globalization.CultureInfo.CurrentCulture = System.Globalization.CultureInfo.InvariantCulture;
        try { return ValidateInvariant(profile, inventory, checkRuntimeIdentity); }
        finally { System.Globalization.CultureInfo.CurrentCulture = culture; }
    }

    private static IReadOnlyList<ValidationIssue> ValidateInvariant(VrProfile profile, InventorySnapshot? inventory, bool checkRuntimeIdentity)
    {
        // What will run: Optimizations only is never held back by the VR settings it keeps for later.
        profile = profile.ForLaunch();
        var issues = new List<ValidationIssue>();
        void Error(string code, string text) => issues.Add(new(code, IssueSeverity.Error, text));
        void Range(string code, double value, double min, double max)
        {
            if (!double.IsFinite(value) || value < min || value > max) Error(code, $"Allowed range: {min} to {max}.");
        }
        if (profile.SchemaVersion != 1) Error("schema", "Unsupported profile version.");
        if (string.IsNullOrWhiteSpace(profile.Id) || profile.Id.Length > 80 || profile.Id.Any(c => !char.IsAsciiLetterOrDigit(c) && c != '-'))
            Error("profile-id", "Profile ID must contain letters, numbers, or hyphens.");
        if (string.IsNullOrWhiteSpace(profile.Name) || profile.Name.Length > 120) Error("profile-name", "Enter a name of at most 120 characters.");
        if (!Enum.IsDefined(profile.Runtime) || !Enum.IsDefined(profile.QuadViews) || !Enum.IsDefined(profile.FrameGen) || !Enum.IsDefined(profile.Gaze))
            Error("enum", "The profile contains an unrecognized choice.");
        Range("fovea-width", profile.FoveaWidth, .1, 1);
        Range("fovea-height", profile.FoveaHeight, .1, 1);
        if (!double.IsFinite(profile.QuadVerticalOffset) || profile.QuadVerticalOffset is < -.5 or > .5)
            Error("quad-vertical-offset", "Vertical position: allowed range -100 to 100.");
        if (!double.IsFinite(profile.QuadHorizontalOffset) || profile.QuadHorizontalOffset is < -.5 or > .5)
            Error("quad-horizontal-offset", "Horizontal position: allowed range -100 to 100.");
        Range("peripheral-scale", profile.PeripheralScale, .15, 1);
        // Foveated Super Resolution's own periphery and presets (Cheeky's ranges and presets: settings.cpp).
        Range("foveated-sr-periphery", profile.FoveatedDlssPeripheralScale, .2, 1);
        if (!VrProfile.FocusDlssPresets.Contains(profile.FoveatedDlssCenterPreset)) Error("foveated-sr-center-preset", "Select DCS's own preset or E, K, L or M for the focus preset.");
        if (!VrProfile.FoveatedDlssPeripheryPresets.Contains(profile.FoveatedDlssPeripheryPreset)) Error("foveated-sr-periphery-preset", "Select E, K, L or M for the periphery preset.");
        Range("quad-focus-scale", profile.QuadFocusScale, .5, 2);
        Range("headset-picture-scale", profile.HeadsetPictureScale, HeadsetPicture.Least, HeadsetPicture.Most);
        if (!Enum.IsDefined(profile.HeadsetPicture)) Error("headset-picture", "Select Recommended, Same as focus or Custom for Picture for the headset.");
        Range("quad-sharpening", profile.QuadSharpening, 0, 1);
        Range("quad-periphery-contrast", profile.QuadPeripheryContrast, 0, 1);
        Range("quad-edge-blend", profile.QuadEdgeBlend, 0, .5);
        Range("quad-head-yaw-gain", profile.QuadHeadYawGain, -1, 1);
        Range("quad-head-pitch-gain", profile.QuadHeadPitchGain, -1, 1);
        Range("quad-head-yaw-deadzone", profile.QuadHeadYawDeadzone, 0, 10);
        Range("quad-head-pitch-deadzone", profile.QuadHeadPitchDeadzone, 0, 10);
        Range("quad-gaze-glide", profile.QuadGazeGlideMs, 0, 100);
        Range("quad-focus-fade-in", profile.QuadFocusFadeIn, 0, 3);
        Range("quad-band-match", profile.QuadBandMatch, 0, 1);
        Range("periphery-stability-strength", profile.PeripheryStabilityStrength, 0, 1);
        Range("neural-scale", profile.NeuralWorkingScale, .1, 1);
        Range("neural-intensity", profile.NeuralIntensity, 0, 1);
        Range("neural-local-tone", profile.NeuralLocalTone, 0, 2);
        Range("neural-local-structure", profile.NeuralLocalStructure, 0, 2);
        Range("neural-skin-structure", profile.NeuralSkinStructure, 0, 2);
        Range("neural-color", profile.NeuralColorStrength, 0, 2);
        Range("neural-transfer", profile.NeuralTransferStrength, 0, 2);
        Range("neural-paper-white", profile.NeuralPaperWhiteScale, .01, 8);
        Range("neural-motion-x", profile.NeuralMotionScaleX, -4, 4);
        Range("neural-motion-y", profile.NeuralMotionScaleY, -4, 4);
        if (!Enum.IsDefined(profile.NeuralDepth)) Error("neural-depth", "Select game, normal, or reversed depth.");
        if (!VrProfile.FocusDlssPresets.Contains(profile.FocusDlssPreset)) Error("focus-preset", "Select DCS's own preset or E, K, L or M for the focus DLSS preset.");
        if (!VrProfile.NeuralAreas.Contains(profile.NeuralFocusArea)) Error("neural-area", "DLSS 5 area must be the whole focus area or its central 90%, 80%, 70% or 50%.");
        // Optical flow's settings are NVIDIA frame generation's only: with FidelityFX or Off their fold is hidden and the
        // written scale is the default (ConfigurationWriters.Ofxr).
        if (profile.FrameGen == FrameGeneration.Nvidia)
        {
            if (profile.NvidiaFlowScale is not (50 or 75 or 100)) Error("flow-scale", "Motion resolution must be 50%, 75%, or 100%.");
            if (!Enum.IsDefined(profile.FlowPreset)) Error("flow-preset", "Select a Motion quality from the list.");
        }
        if (!Enum.IsDefined(profile.FrameGenPassThrough)) Error("framegen-pass-through", "Select a choice from the list for Stop generating.");
        if (!Enum.IsDefined(profile.FrameGenHelmetSymbols)) Error("framegen-helmet-symbols", "Select Best, Faster or Off for Helmet symbols.");
        if (!Enum.IsDefined(profile.FpsLimit)) Error("fps-mode", "Select a recognized DCS frame limit.");
        Range("refresh-rate", profile.HeadsetRefreshHz, 50, 240);
        Range("rendered-fps-cap", profile.RenderedFpsCap, 30, 300);
        if (profile.Runtime != RuntimeKind.Pimax && profile.QuadViews == QuadProvider.PimaxNative)
            Error("quad-runtime", "Pimax native Quad Views works only with Pimax headset. Choose Bundled under Quad Views, or Pimax headset under Headset.");
        if (profile.HeadsetWithoutGaze && profile.Gaze == GazeMode.EyeTracked)
            Error("vd-gaze", "The Meta Quest 3 has no eye tracking. Choose Fixed under Focus movement, or Meta Quest Pro under Headset.");
        // Quest 3 in Virtual Desktop runs at 72, 80, 90 or 120 Hz; a higher value (e.g. 144 from another headset) would
        // set DCS's frame limit above what the headset can show.
        if (profile.Runtime == RuntimeKind.VirtualDesktop && !profile.Desktop && !QuestRefreshHz(profile).Contains(profile.HeadsetRefreshHz))
            Error("vd-refresh", profile.OnMetaLink ? "Link runs at 72, 80, 90 or 120 Hz. Pick the rate set in Meta Horizon Link."
                : (profile.QuestPro ? "Quest Pro runs at 72, 80 or 90 Hz." : "Quest 3 runs at 72, 80, 90 or 120 Hz.") + " Pick the rate set in Virtual Desktop.");
        if (profile.UsesCheeky && profile.QuadViews != QuadProvider.None && !profile.UsesQuadFocus)
            Error("quad-cheeky", "DLSS 5 with Quad Views needs the bundled Quad Views. Choose Bundled under Quad Views.");
        if (profile.UsesQuadFocus && !string.IsNullOrWhiteSpace(profile.QuadViewsLayerDirectory))
            Error("quad-adapter-provider", "DLSS 5 with Quad Views needs the bundled Quad Views. Clear the Alternative Quad Views folder.");
        if (profile.UsesQuadFocus)
            issues.Add(new("quad-focus", IssueSeverity.Info, "DLSS 5 runs only on the focus area of Quad Views, on top of DCS's own DLSS. The periphery keeps DCS's normal image."));
        if (profile.Runtime == RuntimeKind.Pimax && profile.QuadViews == QuadProvider.QuadViewsFoveated)
            issues.Add(new("pimax-native-replaced", IssueSeverity.Info, "Bundled Quad Views takes over from Pimax's own Quad Views for DCS. Keep Quad Views turned on in Pimax Play." + (PimaxFovea.UsesPimaxPlay(profile)
                ? "" : " The focus area comes from this profile, not from Pimax Play's Quad View settings.")));
        if (!Enum.IsDefined(profile.FoveaSource)) Error("fovea-source", "Select Pimax Play or Set here under Focus area settings.");
        if (profile.CpuBoost || profile.FreeVram)
        {
            // Names are process names without ".exe". Moving or closing a process that starts DCS (or DCS itself) would
            // slow down or end the game it is meant to help.
            static string Normalize(string name) => name.Trim() is var n && n.EndsWith(".exe", StringComparison.OrdinalIgnoreCase) ? n[..^4] : n.Trim();
            var lists = new List<(string Feature, string Verb, string List, IReadOnlyList<string>? Names)>();
            if (profile.FreeVram) lists.Add(("Free video memory", "close", "Programs to close", profile.FreeVramApps));
            if (profile.CpuBoost && profile.BoostMoveBackgroundApps) lists.Add(("CPU Boost", "move", "Background apps", profile.BoostBackgroundApps));
            foreach (var (feature, label, list, names) in lists)
            {
                if (names is null) continue;
                if (names.Any(string.IsNullOrWhiteSpace)) Error("boost-app-name", $"{list} has an empty line. Remove it.");
                foreach (var name in names.Where(n => !string.IsNullOrWhiteSpace(n)).Select(Normalize).Distinct(StringComparer.OrdinalIgnoreCase))
                {
                    // A pattern of wildcards only ("*", "?*", "*.exe") would match every process.
                    if (name.All(c => c is '*' or '?'))
                    { Error("boost-app-wildcard", $"{feature} cannot {label} '{name}': it would match every program. Enter a program name; * and ? work only as part of a name."); continue; }
                    // Wildcards are matched exactly as at run time, so "D*" or "s*" is refused like "DCS" or "steam".
                    var hit = BoostProtectedProcesses.FirstOrDefault(p => BoostPlanner.MatchesProcessName(name, p));
                    if (hit is null && RouteProtectedProcesses(profile).FirstOrDefault(p => BoostPlanner.MatchesProcessName(name, p)) is { } stream)
                        Error("boost-vd-stream", $"{feature} cannot {label} '{name}': {stream} {(profile.Runtime == RuntimeKind.SboysSteamVr ? "shows the image in the headset" : "streams the image to the Quest")}. Remove it from {list}.");
                    else if (hit is not null)
                        Error("boost-launcher", (string.Equals(hit, name, StringComparison.OrdinalIgnoreCase)
                            ? $"{feature} cannot {label} {name}: it "
                            : $"{feature} cannot {label} '{name}': it matches {hit}, which ") + $"starts DCS, is DCS itself or is a protected Windows process. Remove it from {list}.");
                }
            }
        }
        if (profile.CpuBoost)
        {
            if (!Enum.IsDefined(profile.BoostDcsPriority)) Error("boost-choice", "Select a recognized DCS priority.");
            if (profile.BoostDcsPriority == BoostPriority.High)
                issues.Add(new("boost-high-priority", IssueSeverity.Warning, "High priority can starve the headset, audio and input when DCS uses every core. Above normal is recommended."));
        }
        if (profile.PupilShift && profile.PupilShiftEyeRadiusMm is < VrProfile.PupilShiftEyeRadiusMin or > VrProfile.PupilShiftEyeRadiusMax)
            Error("pupil-radius", $"Eye rotation radius must be {VrProfile.PupilShiftEyeRadiusMin}–{VrProfile.PupilShiftEyeRadiusMax} mm.");
        if (profile.PupilShift && profile.PupilShiftVirtualImageM is < VrProfile.PupilShiftVirtualImageMin or > VrProfile.PupilShiftVirtualImageMax)
            Error("pupil-image", $"Lens image distance must be {VrProfile.PupilShiftVirtualImageMin}–{VrProfile.PupilShiftVirtualImageMax} m.");
        if (profile.PupilShift && !profile.Desktop && !profile.UsesPupilShift)
            issues.Add(new("pupil-gaze", IssueSeverity.Warning, "Pupil shift needs your gaze: Quad Views with an eye-tracked focus area, or the eye tracking of a Pimax headset. With these settings it does not run."));
        if (profile.PeripheryStability && !profile.Desktop && !profile.UsesPeripheryStability)
            issues.Add(new("periphery-stability-provider", IssueSeverity.Warning, "Periphery stability needs Bundled Quad Views. With these settings it does not run."));
        if (profile.FarDepth && !profile.Desktop && !profile.UsesFarDepth)
            issues.Add(new("far-depth-needs", IssueSeverity.Warning, "Far depth needs Bundled Quad Views. With these settings it does not run."));
        if (profile.FarDepth && !Enum.IsDefined(profile.FarDepthPreset)) Error("far-depth-preset", "Select Subtle, Default or Strong for Far depth.");
        if (!Enum.IsDefined(profile.PeripheryDlssPreset)) Error("periphery-preset", "Select a Periphery DLSS preset from the list.");
        else if (profile.PeripheryDlssPreset != PeripheryDlssPreset.Off && !profile.Desktop && !profile.UsesPeripheryDlssPreset)
            issues.Add(new("periphery-preset-needs", IssueSeverity.Warning, "Periphery DLSS preset needs Bundled Quad Views. With these settings it does not run."));
        // DLSS improvements need nothing but DCS's DLSS upscaling (the inventory check below, "dlss-improvements-dlss"): no
        // Engine Optimizations, no VR (since 0.7.4).
        if (profile.DepthBoost && !Enum.IsDefined(profile.DepthBoostMode)) Error("depth-mode", "Select Realistic or Enhanced for Depth boost.");
        if (profile.DepthBoost && profile.DepthBoostMode == DepthBoostMode.Enhanced && profile.DepthBoostMax is < VrProfile.DepthBoostMaxMin or > VrProfile.DepthBoostMaxMax)
            Error("depth-max", $"Depth boost's Enhanced strength must be ×{VrProfile.DepthBoostMaxMin}–×{VrProfile.DepthBoostMaxMax}.");
        if (profile.DepthBoost && profile.DepthBoostMode == DepthBoostMode.Realistic && profile.DepthBoostRealisticMax is < VrProfile.DepthBoostMaxMin or > VrProfile.DepthBoostRealisticMaxMax)
            Error("depth-realistic-max", $"Depth boost's Realistic strength must be ×{VrProfile.DepthBoostMaxMin}–×{VrProfile.DepthBoostRealisticMaxMax}.");
        if (profile.DepthBoost && profile.DepthBoostMode == DepthBoostMode.Realistic &&
            (profile.DepthBoostFarStartM is < VrProfile.DepthBoostFarStartMin or > VrProfile.DepthBoostFarStartMax || !double.IsFinite(profile.DepthBoostFarFullM) ||
             profile.DepthBoostFarFullM < profile.DepthBoostFarStartM * 1.2 || profile.DepthBoostFarFullM > VrProfile.DepthBoostFarFullMax))
            Error("depth-far", $"Depth boost's Realistic distances: normal depth up to {VrProfile.DepthBoostFarStartMin}–{VrProfile.DepthBoostFarStartMax} m, the full strength from at least 1.2 times that and at most {VrProfile.DepthBoostFarFullMax} m.");
        if (profile.DepthBoost && (!double.IsFinite(profile.DepthBoostMinAglM) || profile.DepthBoostMinAglM is < 0 or > VrProfile.DepthBoostMinAglMax))
            Error("depth-agl", $"Depth boost's low-altitude limit must be 0 (off) to {VrProfile.DepthBoostMinAglMax} m.");
        if (profile.DepthBoost && profile.DepthBoostNearM is < VrProfile.DepthBoostNearMin or > VrProfile.DepthBoostNearMax)
            Error("depth-near", $"Depth boost's cockpit distance must be {VrProfile.DepthBoostNearMin}–{VrProfile.DepthBoostNearMax} m.");
        if (profile.DepthBoost && !profile.Desktop && !profile.UsesDepthBoost)
            issues.Add(new("depth-gaze", IssueSeverity.Warning, "Depth boost needs Quad Views with an eye-tracked focus area. With these settings it does not run."));
        if (profile.FrameGenFoveated && profile.FrameGen != FrameGeneration.Off && !profile.Desktop && !profile.UsesFoveatedFrameGen)
            issues.Add(new("foveated-fg-needs", IssueSeverity.Warning, "Foveated frame generation needs NVIDIA frame generation and Bundled Quad Views. With these settings it does not run."));
        // Visual realism: the module clamps out-of-range values itself; the profile refuses them, like the other settings.
        // Codes are "visual-" + the profile property (camelCase), so the Checks page can open the field.
        void Visual(string property, double value, double min, double max, string unit = "")
        {
            if (!double.IsFinite(value) || value < min || value > max) Error("visual-" + char.ToLowerInvariant(property[0]) + property[1..], $"Allowed range: {min}{unit} to {max}{unit}.");
        }
        if (!Enum.IsDefined(profile.ColorMode)) Error("visual-colorMode", "Select Off, Fix or Enhanced for the color mode.");
        if (!Enum.IsDefined(profile.GVisionMode)) Error("visual-gVisionMode", "Select Auto, Complement DCS or Full for G vision.");
        Visual(nameof(VrProfile.ColorFixExposureEv), profile.ColorFixExposureEv, -2, 2, " EV");
        Visual(nameof(VrProfile.ColorFixNightEv), profile.ColorFixNightEv, -2, 2, " EV");
        Visual(nameof(VrProfile.ColorFixSaturation), profile.ColorFixSaturation, .5, 1.5);
        Visual(nameof(VrProfile.ColorFixWarmth), profile.ColorFixWarmth, 0, 1);
        Visual(nameof(VrProfile.ColorFixAdaptBright), profile.ColorFixAdaptBright, 0, 10, " s");
        Visual(nameof(VrProfile.ColorFixAdaptDark), profile.ColorFixAdaptDark, 0, 30, " s");
        Visual(nameof(VrProfile.ColorEnhancedExposureEv), profile.ColorEnhancedExposureEv, -2, 2, " EV");
        Visual(nameof(VrProfile.ColorEnhancedNightEv), profile.ColorEnhancedNightEv, -2, 2, " EV");
        Visual(nameof(VrProfile.ColorEnhancedSaturation), profile.ColorEnhancedSaturation, .5, 1.5);
        Visual(nameof(VrProfile.PanelGamut), profile.PanelGamut, 0, 2);
        Visual(nameof(VrProfile.ColorEnhancedWarmth), profile.ColorEnhancedWarmth, 0, 1);
        Visual(nameof(VrProfile.ColorEnhancedAdaptBright), profile.ColorEnhancedAdaptBright, 0, 10, " s");
        Visual(nameof(VrProfile.ColorEnhancedAdaptDark), profile.ColorEnhancedAdaptDark, 0, 30, " s");
        Visual(nameof(VrProfile.NightVisionStrength), profile.NightVisionStrength, 0, 1);
        Visual(nameof(VrProfile.NightVisionBlue), profile.NightVisionBlue, 0, 1);
        Visual(nameof(VrProfile.NightVisionBlur), profile.NightVisionBlur, 0, 1);
        Visual(nameof(VrProfile.NightVisionScotopic), profile.NightVisionScotopic, .0005, .5, " cd/m²");
        Visual(nameof(VrProfile.NightVisionPhotopic), profile.NightVisionPhotopic, .05, 100, " cd/m²");
        if (double.IsFinite(profile.NightVisionScotopic) && double.IsFinite(profile.NightVisionPhotopic) && profile.NightVisionPhotopic < 4 * profile.NightVisionScotopic)
            Error("visual-nightVisionPhotopic", "The daylight level must be at least 4 times the full-night level.");
        Visual(nameof(VrProfile.GlareStrength), profile.GlareStrength, 0, 1);
        Visual(nameof(VrProfile.GlareThresholdEv), profile.GlareThresholdEv, 0, 8, " EV");
        Visual(nameof(VrProfile.GlareRadius), profile.GlareRadius, 1, 20, "°");
        Visual(nameof(VrProfile.GlareStreak), profile.GlareStreak, 0, 1);
        Visual(nameof(VrProfile.GazeDofStrength), profile.GazeDofStrength, 0, 1);
        Visual(nameof(VrProfile.GazeDofMaxArcmin), profile.GazeDofMaxArcmin, 1, 20, " arcmin");
        Visual(nameof(VrProfile.GazeDofSettleMs), profile.GazeDofSettleMs, 0, 500, " ms");
        Visual(nameof(VrProfile.GazeDofFadeInMs), profile.GazeDofFadeInMs, 50, 1000, " ms");
        Visual(nameof(VrProfile.GazeDofToleranceD), profile.GazeDofToleranceD, .1, 1, " D");
        Visual(nameof(VrProfile.GazeDofFoveaGuardDeg), profile.GazeDofFoveaGuardDeg, 0, 5, "°");
        if (!double.IsFinite(profile.GazeDofPupilMm) || (profile.GazeDofPupilMm != 0 && profile.GazeDofPupilMm is < 2 or > 8))
            Error("visual-gazeDofPupilMm", "Pupil size must be 0 (automatic) or 2 to 8 mm.");
        Visual(nameof(VrProfile.GVisionStrength), profile.GVisionStrength, 0, 1);
        Visual(nameof(VrProfile.GVisionTolerance), profile.GVisionTolerance, 4, 10, " G");
        if (profile.GazeDof && !profile.Desktop && !profile.UsesGazeDof)
            issues.Add(new("visual-gaze", IssueSeverity.Warning, "Eye-focus blur needs your gaze: Quad Views with an eye-tracked focus area, or the eye tracking of a Pimax headset. With these settings it does not run."));
        if (profile.EngineOptimizations && !Enum.IsDefined(profile.BoostPrefetch)) Error("engine-prefetch", "Select a recognized terrain prefetch fix mode.");
        if (profile.EngineOptimizations && profile.EngineTimerRefreshUs is < VrProfile.EngineTimerRefreshMin or > VrProfile.EngineTimerRefreshMax)
            Error("engine-timer", $"Streaming timer refresh must be {VrProfile.EngineTimerRefreshMin}–{VrProfile.EngineTimerRefreshMax} µs.");
        if (profile.EngineOptimizations && !VrProfile.EngineShaderCompileWorkerChoices.Contains(profile.EngineShaderCompileWorkers))
            Error("engine-compile-threads", "Compile threads must be Auto, 2, 4 or 6.");
        if (profile.EngineOptimizations && profile.EngineDevMode)
        {
            void DevPath(string? path, string extension, string what)
            {
                if (string.IsNullOrWhiteSpace(path)) { Error("engine-dev", $"Developer mode needs the {what}."); return; }
                if (!Path.IsPathFullyQualified(path.Trim()) || !path.Trim().EndsWith(extension, StringComparison.OrdinalIgnoreCase) || path.Any(char.IsControl) || path.Contains(';'))
                    Error("engine-dev", $"The {what} must be a full path to a {extension} file.");
                // DCS would load the payload from anywhere the path points: only a folder on this PC.
                else if (IsRemotePath(path.Trim()))
                    Error("engine-dev", $"The {what} must be on this PC, not on a network share.");
                // DCS is not long-path aware: the module cannot open a path of 260 characters or more.
                else if (path.Trim().Length >= 260)
                    Error("engine-dev", $"The {what} path is too long for DCS (260 characters or more); use a shorter folder.");
                else if (!File.Exists(path.Trim()))
                    issues.Add(new("engine-dev-missing", IssueSeverity.Warning, $"The {what} does not exist yet ({path.Trim()}); until it does, the module uses its installed copy."));
            }
            DevPath(profile.EngineDevPayloadPath, ".dll", "test module");
            DevPath(profile.EngineDevIniPath, ".ini", "test settings file");
        }
        if (profile.UsesLowerMonitor && (profile.FlightDisplayWidth is < 640 or > 15360 || profile.FlightDisplayHeight is < 480 or > 8640 || profile.FlightDisplayRefresh is < 24 or > 1000))
            Error("monitor-mode", "Select a monitor mode from the list for Change the monitor mode.");
        if (profile.QuadViews == QuadProvider.QuadViewsFoveated && string.IsNullOrWhiteSpace(profile.QuadViewsLayerDirectory) && (profile.FoveaWidth > .9 || profile.FoveaHeight > .9))
            issues.Add(new("quad-coverage-cap", IssueSeverity.Warning, "Bundled Quad Views renders a focus area of at most 90% of the view. Focus width and Focus height below 10 are rendered as 10."));
        // The focus area is fully sharp up to 1 - 2 x edge blending of its half-height (Quad Views' composition), and the
        // offset is in the same units as that half-height: beyond it the point looked at is in the fading edge or outside.
        if (profile.UsesBundledQuadViews && !PimaxFovea.UsesPimaxPlay(profile) && double.IsFinite(profile.QuadVerticalOffset)
            && Math.Abs(profile.QuadVerticalOffset) is > 0 and <= .5 && Math.Abs(profile.QuadVerticalOffset) >= VrProfile.QuadSharpHalfHeight(profile) - 1e-9)
            issues.Add(new("quad-offset-gaze", IssueSeverity.Warning, FormattableString.Invariant($"Vertical position {PimaxPlayUnits.JsRound(PimaxPlayUnits.OffsetFromStored(profile.QuadVerticalOffset))} moves the focus area so far that {(profile.Gaze == GazeMode.EyeTracked ? "the point you look at" : "the middle of the view")} is no longer in full detail. With this Focus height and Focus edge blending, stay within ±{Math.Max(0, Math.Ceiling(PimaxPlayUnits.OffsetFromStored(VrProfile.QuadSharpHalfHeight(profile)) - 1e-6) - 1)}.")));
        // The same across, for a fixed focus moved sideways: beyond the sharp half-width the middle of the view is not sharp.
        if (profile.UsesBundledQuadViews && !PimaxFovea.UsesPimaxPlay(profile) && profile.Gaze == GazeMode.Fixed && double.IsFinite(profile.QuadHorizontalOffset)
            && Math.Abs(profile.QuadHorizontalOffset) is > 0 and <= .5 && Math.Abs(profile.QuadHorizontalOffset) >= VrProfile.QuadSharpHalfWidth(profile) - 1e-9)
            issues.Add(new("quad-offset-side", IssueSeverity.Warning, FormattableString.Invariant($"Horizontal position {PimaxPlayUnits.JsRound(PimaxPlayUnits.OffsetFromStored(profile.QuadHorizontalOffset))} moves the focus area so far that the middle of the view is no longer in full detail. With this Focus width and Focus edge blending, stay within ±{Math.Max(0, Math.Ceiling(PimaxPlayUnits.OffsetFromStored(VrProfile.QuadSharpHalfWidth(profile)) - 1e-6) - 1)}.")));
        if (profile.FrameGenFactor is not (VrProfile.FrameGenAuto or VrProfile.FrameGenNative or 2 or 3))
            Error("framegen-factor", "Select Native, Auto, 2× or 3× for Generated frames.");
        // In-flight keys: any key with Ctrl/Alt/Shift (or an F-key, Pause, Scroll Lock … alone). A key DCS binds by
        // default still works, so it is a warning; the two keys must differ when both are in use.
        void Key(string? value, string fallback, bool used, string code, string what)
        {
            if (NeuralHotkeys.TryParseJoystick(value, out _)) return; // checked above
            if (!NeuralHotkeys.TryParse(value ?? fallback, out var key)) { Error(code, $"The {what} key is not a recognized key. Record it again."); return; }
            if (NeuralHotkeys.Problem(key) is { } problem) { Error(code, $"{char.ToUpperInvariant(what[0])}{what[1..]} key: {problem}"); return; }
            if (used && NeuralHotkeys.IsDcsDefault(key))
                issues.Add(new(code + "-dcs", IssueSeverity.Warning, $"{NeuralHotkeys.Label(key)} ({what}) is a DCS default key binding: DCS reacts to it too. Choose another combination unless you have unbound it in DCS."));
        }
        // A joystick button (GitHub #71) only where OFXR reads it: the headset panel and frame generation keys. The
        // other keys are read by modules that take keyboard keys only.
        foreach (var (value, code, what) in new[] { (profile.NeuralToggleKey, "neural-hotkey", "DLSS 5 toggle"), (profile.EngineToggleKey, "engine-hotkey", "Engine Optimizations switch"),
            (profile.PupilShiftToggleKey, "pupil-hotkey", "Pupil shift switch"), (profile.DepthBoostToggleKey, "depth-hotkey", "Depth boost switch"),
            (profile.FarDepthToggleKey, "far-depth-hotkey", "Far depth switch"), (profile.ColorModeKey, "color-hotkey", "color mode"), (profile.AudioToggleKey, "audio-hotkey", "3D audio switch") })
            if (NeuralHotkeys.TryParseJoystick(value, out _)) Error(code, $"The {what} takes a keyboard key only. Joystick buttons work for the headset panel and frame generation keys.");
        bool Joystick(string? value) => NeuralHotkeys.TryParseJoystick(value, out _);
        Key(profile.NeuralToggleKey, NeuralHotkeys.Default, profile.UsesNeuralToggleKey, "neural-hotkey", "DLSS 5 toggle");
        if (!Joystick(profile.DiagnosticOverlayKey))
            Key(profile.DiagnosticOverlayKey, NeuralHotkeys.DiagnosticDefault, profile.UsesHeadsetPanel, "diagnostic-hotkey", "headset panel");
        // The frame generation key (GitHub #68): a key or button of its own, off by default.
        if (!Joystick(profile.FrameGenModeKey))
            Key(profile.FrameGenModeKey, NeuralHotkeys.FrameGenModeDefault, profile.UsesFrameGenModeKey, "fg-mode-hotkey", "frame generation");
        if (profile.UsesFrameGenModeKey)
        {
            var fgKey = profile.FrameGenModeKey;
            if (profile.EngineOptimizations && NeuralHotkeys.TryParse(fgKey, out var fgSuite) && NeuralHotkeys.EngineModuleKey(fgSuite))
                Error("fg-mode-hotkey", $"{NeuralHotkeys.Label(fgSuite)} is reserved by Engine Optimizations (Ctrl+Alt+F8 to F12, Page Up and Page Down). Choose another key.");
            if ((profile.UsesNeuralToggleKey && NeuralHotkeys.Same(fgKey, profile.NeuralToggleKey ?? NeuralHotkeys.Default))
                || (profile.UsesHeadsetPanel && NeuralHotkeys.Same(fgKey, profile.DiagnosticOverlayKey ?? NeuralHotkeys.DiagnosticDefault))
                || (profile.EngineOptimizations && NeuralHotkeys.Same(fgKey, profile.EngineToggleKey ?? NeuralHotkeys.EngineDefault))
                || (profile.UsesPupilShift && NeuralHotkeys.Same(fgKey, profile.PupilShiftToggleKey ?? NeuralHotkeys.PupilDefault))
                || (profile.UsesDepthBoost && NeuralHotkeys.Same(fgKey, profile.DepthBoostToggleKey ?? NeuralHotkeys.DepthBoostDefault))
                || (profile.UsesFarDepth && NeuralHotkeys.Same(fgKey, profile.FarDepthToggleKey ?? NeuralHotkeys.FarDepthDefault))
                || (profile.UsesColorModeKey && NeuralHotkeys.Same(fgKey, profile.ColorModeKey))
                || (profile.UsesAudioToggleKey && NeuralHotkeys.Same(fgKey, profile.AudioToggleKey ?? NeuralHotkeys.AudioDefault)))
                Error("hotkey-conflict", "The frame generation key needs a key of its own: another in-flight switch uses it.");
        }
        if (profile.UsesNeuralToggleKey && profile.UsesHeadsetPanel && NeuralHotkeys.TryParse(profile.NeuralToggleKey ?? NeuralHotkeys.Default, out var nrKey) && !nrKey.IsOff
            && NeuralHotkeys.Same(profile.NeuralToggleKey ?? NeuralHotkeys.Default, profile.DiagnosticOverlayKey ?? NeuralHotkeys.DiagnosticDefault))
            Error("hotkey-conflict", "The DLSS 5 toggle and the headset panel need different keys.");
        // The module starts its 3-minute test suite on Ctrl+Alt+F11 with any other modifier too: no in-flight key may use
        // its keys while it runs.
        if (profile.EngineOptimizations && profile.UsesNeuralToggleKey && NeuralHotkeys.TryParse(profile.NeuralToggleKey ?? NeuralHotkeys.Default, out var nrSuite) && !nrSuite.IsOff && NeuralHotkeys.EngineModuleKey(nrSuite))
            Error("neural-hotkey", $"{NeuralHotkeys.Label(nrSuite)} is reserved by Engine Optimizations (Ctrl+Alt+F8 to F12, Page Up and Page Down). Choose another key.");
        if (profile.EngineOptimizations && profile.UsesHeadsetPanel && NeuralHotkeys.TryParse(profile.DiagnosticOverlayKey ?? NeuralHotkeys.DiagnosticDefault, out var panelSuite) && !panelSuite.IsOff && NeuralHotkeys.EngineModuleKey(panelSuite))
            Error("diagnostic-hotkey", $"{NeuralHotkeys.Label(panelSuite)} is reserved by Engine Optimizations (Ctrl+Alt+F8 to F12, Page Up and Page Down). Choose another key.");
        Key(profile.EngineToggleKey, NeuralHotkeys.EngineDefault, profile.EngineOptimizations, "engine-hotkey", "Engine Optimizations switch");
        // The module's own keys (Ctrl+Alt+F8 to F12, Ctrl+Alt+Page Up/Down) stay reserved for it.
        if (profile.EngineOptimizations && NeuralHotkeys.TryParse(profile.EngineToggleKey ?? NeuralHotkeys.EngineDefault, out var engineKey) && !engineKey.IsOff)
        {
            if (NeuralHotkeys.EngineModuleKey(engineKey))
                Error("engine-hotkey", $"{NeuralHotkeys.Label(engineKey)} is reserved by Engine Optimizations (Ctrl+Alt+F8 to F12, Page Up and Page Down). Choose another key.");
            if ((profile.UsesNeuralToggleKey && NeuralHotkeys.Same(profile.EngineToggleKey ?? NeuralHotkeys.EngineDefault, profile.NeuralToggleKey ?? NeuralHotkeys.Default))
                || (profile.UsesHeadsetPanel && NeuralHotkeys.Same(profile.EngineToggleKey ?? NeuralHotkeys.EngineDefault, profile.DiagnosticOverlayKey ?? NeuralHotkeys.DiagnosticDefault)))
                Error("hotkey-conflict", "The Engine Optimizations switch needs a key of its own: the DLSS 5 toggle or the headset panel uses it.");
        }
        // Pupil shift's switch must differ from every other in-flight key in use.
        Key(profile.PupilShiftToggleKey, NeuralHotkeys.PupilDefault, profile.UsesPupilShift, "pupil-hotkey", "Pupil shift switch");
        if (profile.UsesPupilShift && NeuralHotkeys.TryParse(profile.PupilShiftToggleKey ?? NeuralHotkeys.PupilDefault, out var pupilKey) && !pupilKey.IsOff)
        {
            var pupil = profile.PupilShiftToggleKey ?? NeuralHotkeys.PupilDefault;
            if (profile.EngineOptimizations && NeuralHotkeys.EngineModuleKey(pupilKey))
                Error("pupil-hotkey", $"{NeuralHotkeys.Label(pupilKey)} is reserved by Engine Optimizations (Ctrl+Alt+F8 to F12, Page Up and Page Down). Choose another key.");
            if ((profile.UsesNeuralToggleKey && NeuralHotkeys.Same(pupil, profile.NeuralToggleKey ?? NeuralHotkeys.Default))
                || (profile.UsesHeadsetPanel && NeuralHotkeys.Same(pupil, profile.DiagnosticOverlayKey ?? NeuralHotkeys.DiagnosticDefault))
                || (profile.EngineOptimizations && NeuralHotkeys.Same(pupil, profile.EngineToggleKey ?? NeuralHotkeys.EngineDefault)))
                Error("hotkey-conflict", "The Pupil shift switch needs a key of its own: DLSS 5, the headset panel or Engine Optimizations use it.");
        }
        // Depth boost's switch likewise, Pupil shift's included.
        Key(profile.DepthBoostToggleKey, NeuralHotkeys.DepthBoostDefault, profile.UsesDepthBoost, "depth-hotkey", "Depth boost switch");
        if (profile.UsesDepthBoost && NeuralHotkeys.TryParse(profile.DepthBoostToggleKey ?? NeuralHotkeys.DepthBoostDefault, out var depthKey) && !depthKey.IsOff)
        {
            var depth = profile.DepthBoostToggleKey ?? NeuralHotkeys.DepthBoostDefault;
            if (profile.EngineOptimizations && NeuralHotkeys.EngineModuleKey(depthKey))
                Error("depth-hotkey", $"{NeuralHotkeys.Label(depthKey)} is reserved by Engine Optimizations (Ctrl+Alt+F8 to F12, Page Up and Page Down). Choose another key.");
            if ((profile.UsesNeuralToggleKey && NeuralHotkeys.Same(depth, profile.NeuralToggleKey ?? NeuralHotkeys.Default))
                || (profile.UsesHeadsetPanel && NeuralHotkeys.Same(depth, profile.DiagnosticOverlayKey ?? NeuralHotkeys.DiagnosticDefault))
                || (profile.EngineOptimizations && NeuralHotkeys.Same(depth, profile.EngineToggleKey ?? NeuralHotkeys.EngineDefault))
                || (profile.UsesPupilShift && NeuralHotkeys.Same(depth, profile.PupilShiftToggleKey ?? NeuralHotkeys.PupilDefault)))
                Error("hotkey-conflict", "The Depth boost switch needs a key of its own: DLSS 5, the headset panel, Engine Optimizations or Pupil shift use it.");
        }
        // Far depth's switch, read by the bundled Quad Views: a key of its own as well.
        Key(profile.FarDepthToggleKey, NeuralHotkeys.FarDepthDefault, profile.UsesFarDepth, "far-depth-hotkey", "Far depth switch");
        if (profile.UsesFarDepth && NeuralHotkeys.TryParse(profile.FarDepthToggleKey ?? NeuralHotkeys.FarDepthDefault, out var farKey) && !farKey.IsOff)
        {
            var far = profile.FarDepthToggleKey ?? NeuralHotkeys.FarDepthDefault;
            if (profile.EngineOptimizations && NeuralHotkeys.EngineModuleKey(farKey))
                Error("far-depth-hotkey", $"{NeuralHotkeys.Label(farKey)} is reserved by Engine Optimizations (Ctrl+Alt+F8 to F12, Page Up and Page Down). Choose another key.");
            if ((profile.UsesNeuralToggleKey && NeuralHotkeys.Same(far, profile.NeuralToggleKey ?? NeuralHotkeys.Default))
                || (profile.UsesHeadsetPanel && NeuralHotkeys.Same(far, profile.DiagnosticOverlayKey ?? NeuralHotkeys.DiagnosticDefault))
                || (profile.EngineOptimizations && NeuralHotkeys.Same(far, profile.EngineToggleKey ?? NeuralHotkeys.EngineDefault))
                || (profile.UsesPupilShift && NeuralHotkeys.Same(far, profile.PupilShiftToggleKey ?? NeuralHotkeys.PupilDefault))
                || (profile.UsesDepthBoost && NeuralHotkeys.Same(far, profile.DepthBoostToggleKey ?? NeuralHotkeys.DepthBoostDefault)))
                Error("hotkey-conflict", "The Far depth switch needs a key of its own: another in-flight switch uses it.");
        }
        // The color mode key (Visual realism, off by default) likewise.
        Key(profile.ColorModeKey, NeuralHotkeys.ColorModeDefault, profile.UsesColorModeKey, "color-hotkey", "color mode");
        if (profile.UsesColorModeKey && NeuralHotkeys.TryParse(profile.ColorModeKey, out var colorKey))
        {
            var color = profile.ColorModeKey;
            if (profile.EngineOptimizations && NeuralHotkeys.EngineModuleKey(colorKey))
                Error("color-hotkey", $"{NeuralHotkeys.Label(colorKey)} is reserved by Engine Optimizations (Ctrl+Alt+F8 to F12, Page Up and Page Down). Choose another key.");
            if ((profile.UsesNeuralToggleKey && NeuralHotkeys.Same(color, profile.NeuralToggleKey ?? NeuralHotkeys.Default))
                || (profile.UsesHeadsetPanel && NeuralHotkeys.Same(color, profile.DiagnosticOverlayKey ?? NeuralHotkeys.DiagnosticDefault))
                || (profile.EngineOptimizations && NeuralHotkeys.Same(color, profile.EngineToggleKey ?? NeuralHotkeys.EngineDefault))
                || (profile.UsesPupilShift && NeuralHotkeys.Same(color, profile.PupilShiftToggleKey ?? NeuralHotkeys.PupilDefault))
                || (profile.UsesDepthBoost && NeuralHotkeys.Same(color, profile.DepthBoostToggleKey ?? NeuralHotkeys.DepthBoostDefault))
                || (profile.UsesFarDepth && NeuralHotkeys.Same(color, profile.FarDepthToggleKey ?? NeuralHotkeys.FarDepthDefault)))
                Error("hotkey-conflict", "The color mode key needs a key of its own: another in-flight switch uses it.");
        }
        // The same key saved once with Alt and once with Ctrl and Alt: AltGr works both (dcsvr_keys.h). Each message starts with
        // the key Checks opens (conflictInfo, live.js).
        var keysInUse = new (bool Used, string? Value, string Fallback, string What)[]
        {
            (profile.UsesNeuralToggleKey, profile.NeuralToggleKey, NeuralHotkeys.Default, "DLSS 5 toggle"), (profile.EngineOptimizations, profile.EngineToggleKey, NeuralHotkeys.EngineDefault, "Engine Optimizations switch"),
            (profile.UsesPupilShift, profile.PupilShiftToggleKey, NeuralHotkeys.PupilDefault, "Pupil shift switch"), (profile.UsesDepthBoost, profile.DepthBoostToggleKey, NeuralHotkeys.DepthBoostDefault, "Depth boost switch"),
            (profile.UsesFarDepth, profile.FarDepthToggleKey, NeuralHotkeys.FarDepthDefault, "Far depth switch"), (profile.UsesColorModeKey, profile.ColorModeKey, NeuralHotkeys.ColorModeDefault, "color mode key"),
            (profile.UsesAudioToggleKey, profile.AudioToggleKey, NeuralHotkeys.AudioDefault, "3D audio switch"), (profile.UsesFrameGenModeKey, profile.FrameGenModeKey, NeuralHotkeys.FrameGenModeDefault, "frame generation key"),
            (profile.UsesHeadsetPanel, profile.DiagnosticOverlayKey, NeuralHotkeys.DiagnosticDefault, "headset panel"),
        }.Where(k => k.Used).Select(k => (Key: NeuralHotkeys.TryParse(k.Value ?? k.Fallback, out var key) ? key : default, k.What)).ToArray();
        for (var i = 0; i < keysInUse.Length; i++)
            foreach (var other in keysInUse.Skip(i + 1).Where(k => NeuralHotkeys.AltGrWorksBoth(keysInUse[i].Key, k.Key)))
                issues.Add(new("hotkey-conflict", IssueSeverity.Warning, $"The {keysInUse[i].What} ({NeuralHotkeys.Label(keysInUse[i].Key)}) and the {other.What} ({NeuralHotkeys.Label(other.Key)}) both react to AltGr+{NeuralHotkeys.Label(other.Key with { Modifiers = other.Key.Modifiers & 4 })}. Choose another key for one of them."));
        // 3D headphone audio: the values the module takes (binaural_config.h), its key, and DCS's sound output.
        if (profile.UsesBinauralAudio)
        {
            var inv = System.Globalization.CultureInfo.InvariantCulture;
            if (!Binaural.IsValidHrtfName(profile.BinauralHrtf))
                Error("audio-hrtf", "Choose an ear profile for 3D headphone audio under Sound.");
            if (!(profile.HeadCircumferenceCm is >= Binaural.HeadCircumferenceMin and <= Binaural.HeadCircumferenceMax))
                Error("audio-head-size", string.Format(inv, "Head size must be between {0} and {1} cm.", Binaural.HeadCircumferenceMin, Binaural.HeadCircumferenceMax));
            if (profile.BinauralMaxObjects is < Binaural.MaxObjectsMin or > Binaural.MaxObjectsMax)
                Error("audio-max-sounds", string.Format(inv, "Maximum 3D sounds must be between {0} and {1}.", Binaural.MaxObjectsMin, Binaural.MaxObjectsMax));
            if (!(profile.BinauralLevelTrimDb is >= Binaural.LevelTrimMin and <= Binaural.LevelTrimMax))
                Error("audio-level", string.Format(inv, "3D sound level must be between {0} and +{1} dB.", Binaural.LevelTrimMin, Binaural.LevelTrimMax));
            if (profile.BinauralCpuBudgetPercent is < Binaural.CpuBudgetMin or > Binaural.CpuBudgetMax)
                Error("audio-cpu", string.Format(inv, "CPU budget must be between {0} and {1}%.", Binaural.CpuBudgetMin, Binaural.CpuBudgetMax));
            if (profile.CockpitSpace is < Binaural.CockpitSpaceMin or > Binaural.CockpitSpaceMax)
                Error("audio-cockpit-space", "Cockpit space must be Off, Subtle, Normal or Strong (0 to 3).");
            // An unknown cockpit type (a newer or a hand-edited profile) does not block Launch: Automatic is written.
            if (!Binaural.IsCockpitFamily(profile.CockpitSpaceFamily))
                issues.Add(new("audio-cockpit-type", IssueSeverity.Warning, $"Cockpit type \"{profile.CockpitSpaceFamily}\" is unknown, so Auto is used. Choose one under Sound."));
            if (!Binaural.TryParseExcludeContexts(profile.BinauralExcludeContexts, out _))
                Error("audio-contexts", "Excluded sounds: enter numbers from 0 to 7, separated by commas.");
            Key(profile.AudioToggleKey, NeuralHotkeys.AudioDefault, profile.UsesAudioToggleKey, "audio-hotkey", "3D audio switch");
            if (profile.UsesAudioToggleKey && NeuralHotkeys.TryParse(profile.AudioToggleKey ?? NeuralHotkeys.AudioDefault, out var audioKey))
            {
                var audio = profile.AudioToggleKey ?? NeuralHotkeys.AudioDefault;
                if (profile.EngineOptimizations && NeuralHotkeys.EngineModuleKey(audioKey))
                    Error("audio-hotkey", $"{NeuralHotkeys.Label(audioKey)} is reserved by Engine Optimizations (Ctrl+Alt+F8 to F12, Page Up and Page Down). Choose another key.");
                if ((profile.UsesNeuralToggleKey && NeuralHotkeys.Same(audio, profile.NeuralToggleKey ?? NeuralHotkeys.Default))
                    || (profile.UsesHeadsetPanel && NeuralHotkeys.Same(audio, profile.DiagnosticOverlayKey ?? NeuralHotkeys.DiagnosticDefault))
                    || (profile.EngineOptimizations && NeuralHotkeys.Same(audio, profile.EngineToggleKey ?? NeuralHotkeys.EngineDefault))
                    || (profile.UsesPupilShift && NeuralHotkeys.Same(audio, profile.PupilShiftToggleKey ?? NeuralHotkeys.PupilDefault))
                    || (profile.UsesDepthBoost && NeuralHotkeys.Same(audio, profile.DepthBoostToggleKey ?? NeuralHotkeys.DepthBoostDefault))
                    || (profile.UsesFarDepth && NeuralHotkeys.Same(audio, profile.FarDepthToggleKey ?? NeuralHotkeys.FarDepthDefault))
                    || (profile.UsesColorModeKey && NeuralHotkeys.Same(audio, profile.ColorModeKey)))
                    Error("hotkey-conflict", "The 3D audio switch needs a key of its own: another in-flight switch uses it.");
            }
            if (inventory is not null)
            {
                // The module renders two channels: Launch DCS sets DCS's speaker layout to Stereo while 3D audio is on.
                if (inventory.DcsSettings.TryGetValue("sound.main_layout", out var layout) && !Binaural.LayoutValue(layout).Equals(Binaural.StereoLayout, StringComparison.OrdinalIgnoreCase))
                    issues.Add(new("audio-layout", IssueSeverity.Info, $"DCS's speaker layout is {Binaural.LayoutName(layout)}. Launch DCS sets it to Stereo while 3D headphone audio is on; Back to stock DCS puts {Binaural.LayoutName(layout)} back."));
                if (inventory.DcsSettings.TryGetValue("sound.driver_name", out var driver) && Binaural.SpatialDriver(driver))
                    issues.Add(new("audio-spatial", IssueSeverity.Warning, "DCS is set to Windows spatial sound, so 3D headphone audio stays off. Use one or the other."));
            }
        }
        // NVIDIA-only processing on a PC without an NVIDIA RTX card would install files that cannot run.
        if (!profile.Desktop && !GpuInfo.Unknown && !GpuInfo.HasNvidiaRtx)
        {
            if (profile.UsesCheeky)
                Error("dlss-gpu", $"DLSS 5 and Foveated Super Resolution need an NVIDIA RTX graphics card; this PC has {GpuInfo.Names}. Turn them off under Picture.");
            if (profile.FrameGen == FrameGeneration.Nvidia)
                Error("framegen-gpu", $"NVIDIA optical-flow frame generation needs an NVIDIA RTX graphics card; this PC has {GpuInfo.Names}. Choose FidelityFX under Frame generation: it runs on any graphics card.");
        }
        // NVIDIA's Threaded optimization is not checked here: Off did not remove the driver's command lists in a live test
        // (RTX 5090, driver 32.0.16.2114: the module logged DriverCommandLists=1). The diagnostic package still records it.
        // MFAA On makes the driver give DCS no D3D11 command lists (found by a pilot, GitHub issue #1).
        if (profile.EngineOptimizations && (profile.EngineShadowRecorder || profile.EngineGBufferRecorder)
            && NvidiaSettings.MfaaForDcs() is { On: true } mfaa)
            issues.Add(new("nvidia-mfaa", IssueSeverity.Warning, $"NVIDIA's Antialiasing - MFAA is On in {mfaa.Where}. With it, Multi-threaded G-buffer and Multi-threaded shadows, the two largest gains, "
                + (profile.RecordersEmulatedListsOn ? "run without driver support, with a smaller gain" : "are off") + $". {mfaa.Fix}, then launch DCS again."));
        if (!profile.Desktop && profile.EyeDistance == EyeDistanceSource.Manual && !(profile.EyeDistanceMm is >= VrProfile.EyeDistanceMin and <= VrProfile.EyeDistanceMax))
            Error("eye-distance", $"Eye distance must be between {VrProfile.EyeDistanceMin:0} and {VrProfile.EyeDistanceMax:0} mm.");
        if (!Enum.IsDefined(profile.NeuralModel)) Error("neural-model", "Select Faster or Original for the DLSS 5 model.");
        if (profile.NeuralRendering && string.IsNullOrWhiteSpace(profile.NeuralRuntimePath))
            Error("neural-runtime", "DLSS 5 needs NVIDIA's runtime file, nvngx_dlssnr.dll. Select it under DLSS 5: DCS Control keeps a verified copy, so you select it only once.");
        // A selected or saved copy that is another NVIDIA DLL renamed (GitHub #56; one saved before this check too): reported
        // here instead of NVIDIA's runtime rejecting every frame in flight. Only a file that exists is read.
        // Only a local path is read (a remote one is never opened from here); loading a preset or an import skips the
        // check (checkRuntimeIdentity false), since it may stream the whole file.
        else if (profile.NeuralRendering && checkRuntimeIdentity && !IsRemotePath(profile.NeuralRuntimePath!.Trim()) && NativeBinary.NeuralIdentityProblem(profile.NeuralRuntimePath!) is { } identity)
            Error("neural-runtime-identity", identity + " Select it under DLSS 5.");
        if (inventory is not null)
        {
            if (inventory.DcsRunning) Error("dcs-running", "Close DCS before applying or restoring a profile.");
            // Checked before anything is written, so Launch never stops half way on a protected folder.
            foreach (var folder in LaunchSafety.UnwritableFolders(profile, inventory))
                // Not blocking: Launch DCS asks Windows for the permission itself (one prompt) before writing anything.
                issues.Add(LaunchSafety.PermissionsDenyWrite(folder) && LaunchSafety.CanGrant(folder)
                    ? new("write-access", IssueSeverity.Warning, $"DCS Control cannot write to {folder} yet (usual for DCS under Program Files). Launch DCS asks Windows for permission with one prompt, or press Grant access now.")
                    : new("write-blocked", IssueSeverity.Error, $"DCS Control cannot write to {folder}. {LaunchSafety.BlockedAdvice}"));
            // Not blocking: without a bridge Quad Views reports no eye tracking and keeps a fixed focus region.
            if (GazeBridge.Required(profile) && GazeBridge.Find(inventory) is null && !GazeBridge.RuntimeProvidesGaze(inventory))
                issues.Add(new("gaze-bridge-missing", IssueSeverity.Warning, "No eye-tracking bridge for SteamVR was found, so the focus area stays fixed in the center. Install OpenXR-Eye-Trackers for an eye-tracked focus area."));
            if (inventory.DcsExecutable is null) Error("dcs-not-found", "DCS was not found. Select DCS.exe in the bin folder of your DCS installation.");
            else if (profile.SmoothCursor && profile.FrameGen != FrameGeneration.Off &&
                     !File.Exists(Path.Combine(Path.GetDirectoryName(inventory.DcsExecutable) ?? "", "Visualizer.dll")))
                issues.Add(new("smooth-cursor-images", IssueSeverity.Info, "Smooth mouse cursor: DCS's cursor images (Visualizer.dll) were not found next to DCS.exe. Frame generation then takes them from the running game, or draws a plain arrow."));
            if (inventory.OptionsPath is null) Error("options-not-found", @"DCS's settings file (Saved Games\DCS\Config\options.lua) was not found." + " If DCS was never started on this PC, start it once to the main menu and close it, then press Check this PC; otherwise select the options.lua DCS uses.");
            // The Saved Games folder (Scripts, Logs, the engine optimizations) is found from options.lua's place: one
            // picked elsewhere would put them in a folder DCS never reads.
            else if (!IsSavedGamesOptions(inventory.OptionsPath))
                issues.Add(new("options-location", IssueSeverity.Warning, @"The selected options.lua is not the one DCS reads. Select options.lua in Saved Games\DCS\Config."));
            if (profile.OnPicoConnect && !profile.Desktop && inventory.PicoRuntime is null && profile.RuntimeManifestPath is null)
                Error("pico-not-found", "PICO Connect's OpenXR runtime was not found. Install PICO Connect and connect the headset once.");
            else if (profile.Runtime == RuntimeKind.SboysSteamVr && !profile.OnPicoConnect && !profile.Desktop && inventory.SteamVrRuntime is null && profile.RuntimeManifestPath is null)
                Error("steamvr-not-found", "SteamVR was not found on this PC, and " + (profile.OnSteamVrHeadset ? "this headset" : "Pimax through SteamVR") + " needs it. Install SteamVR and start it once.");
            if (profile.OnMetaLink && !profile.Desktop && inventory.MetaRuntime is null && profile.RuntimeManifestPath is null)
                Error("meta-link-not-found", "Meta's OpenXR runtime was not found. Install Meta Horizon Link and connect the headset once.");
            else if (profile.Runtime == RuntimeKind.VirtualDesktop && !profile.OnMetaLink && !profile.Desktop && inventory.VirtualDesktopRuntime is null && profile.RuntimeManifestPath is null)
                Error("vd-not-found", "Virtual Desktop's OpenXR runtime (VDXR) was not found. Install the Virtual Desktop Streamer.");
            // The DLSS presets and improvements change DCS's own DLSS (DLAA included): without it they do nothing (DCS Control
            // does not change DCS's Upscaling or Anti-aliasing for them).
            var dlss = DcsUsesDlss(profile, inventory);
            var dlssOff = !GpuInfo.Unknown && !GpuInfo.HasNvidiaRtx ? $"DLSS needs an NVIDIA RTX graphics card; this PC has {GpuInfo.Names}."
                : "DLSS is off in DCS. In DCS, set Anti-aliasing to DLAA or Upscaling to DLSS.";
            if (profile.UsesDlssViewPresets && dlss == false)
                issues.Add(new("periphery-preset-dlss", IssueSeverity.Warning, (profile.UsesPeripheryDlssPreset ? "Periphery" : "Focus") + " DLSS preset does nothing now: " + dlssOff));
            if (profile.UsesAnyDlssImprovement && dlss == false)
                issues.Add(new("dlss-improvements-dlss", IssueSeverity.Warning, "DLSS improvements do nothing now: " + dlssOff));
            // Both leave the pilot's DLAA on (DeploymentPlanner): DCS then draws every pixel, where DLSS draws about half of them.
            if ((profile.NeuralRendering || profile.UsesFoveatedDlss) && inventory.DcsSettings.TryGetValue("graphics.Upscaling", out var dcsUpscaling)
                && !RunsDlss(dcsUpscaling, null) && RunsDlss(dcsUpscaling, inventory.DcsSettings.GetValueOrDefault("graphics.AA")))
                issues.Add(new("dlaa-cost", IssueSeverity.Info, (profile.NeuralRendering ? "DLSS 5" : "Foveated Super Resolution") + " runs on DCS's DLAA, which draws the full resolution. For more fps, set Upscaling to DLSS in DCS."));
            // Frame generation builds its in-between frames from DCS's DLSS image: without DLSS improvements the trails DLSS
            // leaves behind canopy frames and aircraft are stretched into smearing (GitHub #79).
            if (Diagnostics.FrameGenSmearRisk(profile, dlss))
                issues.Add(new("fg-dlss-improvements-off", IssueSeverity.Warning, "DLSS improvements are off. With frame generation, the trails DLSS leaves behind canopy frames and aircraft can turn into smearing when you turn. Turn on DLSS improvements under DLSS."));
            // DCS's MSAA (GitHub #53): one warning for every part of this profile it stops or changes (MsaaWarning).
            if (DcsUsesMsaa(inventory) == true && MsaaWarning(profile) is { } msaa)
                issues.Add(new("dcs-msaa", IssueSeverity.Warning, msaa));
            if (DcsUsesColorGrading(inventory) && ColorGradingWarning(profile) is { } grading)
                issues.Add(new("dcs-color-grading", IssueSeverity.Warning, grading));
            // DCS's mirrors every other frame (GitHub #55): generated frames repeat them, so they step.
            if (!profile.Desktop && profile.FrameGen != FrameGeneration.Off && DcsMirrorsEveryOtherFrame(inventory))
                issues.Add(new("dcs-mirrors-fg", IssueSeverity.Info, "DCS updates the mirrors every other frame, so with frame generation they look choppy. In DCS, turn on Mirrors every frame."));
            // Read only: the preset the NVIDIA App forces on DCS, worth knowing at Quad Views sizes. Shown only while DCS
            // uses DLSS in VR and the driver forces a preset; the app never changes NVIDIA settings.
            if (!profile.Desktop && dlss == true && NvidiaSettings.DlssPresetForDcs() is { Forced: true } forced)
                issues.Add(new("nvidia-dlss-preset", IssueSeverity.Info, DlssPresetNote(profile, forced)));
        }
        return issues;
    }

    /// <summary>DCS runs DLSS with these two options: graphics.Upscaling = "DLSS", or graphics.AA = "DLAA" with no upscaling,
    /// the same DLSS at full size. DCS writes DLAA into graphics.AA with Upscaling DLSS as well, and TAA with FSR and NIS.
    /// The page's dcsRunsDlss (ui/panels.js) follows the same rule.</summary>
    public static bool RunsDlss(string? upscaling, string? antiAliasing)
    {
        static bool Is(string? raw, string value) => raw?.Trim().Trim('"', '\'').Trim().Equals(value, StringComparison.OrdinalIgnoreCase) == true;
        return Is(upscaling, "DLSS") || (upscaling is null || Is(upscaling, "OFF")) && Is(antiAliasing, "DLAA");
    }

    /// <summary>DCS runs DLSS (<see cref="RunsDlss"/>), or will for DLSS 5 / Foveated SR, which Launch DCS turns it on for;
    /// null when options.lua does not say.</summary>
    public static bool? DcsUsesDlss(VrProfile profile, InventorySnapshot inventory)
    {
        var upscaling = inventory.DcsSettings.GetValueOrDefault("graphics.Upscaling");
        if (profile.UsesCheeky || RunsDlss(upscaling, inventory.DcsSettings.GetValueOrDefault("graphics.AA"))) return true;
        return upscaling is null ? null : false;
    }

    /// <summary>DCS renders with MSAA: options.lua's graphics.AA = "MSAA" with graphics.MSAA above 0, or, in the older
    /// layout without graphics.AA, graphics.MSAA above 0. null when options.lua does not say.</summary>
    public static bool? DcsUsesMsaa(InventorySnapshot inventory)
    {
        static string? Value(InventorySnapshot i, string key) => i.DcsSettings.TryGetValue(key, out var raw) ? raw.Trim().Trim('"', '\'').Trim() : null;
        var samples = Value(inventory, "graphics.MSAA") is { } count && double.TryParse(count, System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out var n) ? n : (double?)null;
        if (Value(inventory, "graphics.AA") is { } aa) return aa.Equals("MSAA", StringComparison.OrdinalIgnoreCase) && samples > 0;
        return samples is null ? null : samples > 0;
    }

    /// <summary>What DCS's MSAA does to this profile, in one warning; null when nothing it uses is affected. With MSAA the
    /// engine module gets multisampled depth and HDR targets: Far depth copies no depth (far_depth.h), the tone-map swap
    /// that carries the color modes, Eye-focus blur and G vision is refused (color_pass.h CheckBound), and with it the symbols
    /// frame generation keeps apart (engine/symbology/frame.inc CheckTarget), and Depth boost's lighting pass is drawn once
    /// from the true eye instead of split at the cockpit (cockpit_ipd.h phase 2).</summary>
    public static string? MsaaWarning(VrProfile profile)
    {
        var off = new List<string>();
        if (profile.UsesFarDepth) off.Add("Far depth");
        AddToneMapFeatures(profile, off);
        var text = off.Count > 0 ? DontWorkWith(off, "MSAA") + " " : "";
        if (profile.UsesDepthBoost)
            text += "With MSAA, Depth boost lights the world outside from your real eye position, so its shading can be slightly off. ";
        return text.Length == 0 ? null : text + "In DCS, set Anti-aliasing to DLAA, DLSS or off.";
    }

    /// <summary>A Color Grading preset is chosen in DCS: options.lua's graphics.ColorGradingLUT above 0.</summary>
    public static bool DcsUsesColorGrading(InventorySnapshot inventory) =>
        double.TryParse(inventory.DcsSettings.GetValueOrDefault(ControlService.ColorGradingSetting)?.Trim(), System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out var preset) && preset > 0;

    /// <summary>The Checks warning when DCS's Color Grading is on: which parts of this profile it stops; null when none, or
    /// when the profile turns it off for the flight (<see cref="VrProfile.ColorGradingOff"/>). The engine module refuses
    /// DCS's tone-map draw with a preset in it (color_pass/tone_draw.inc).</summary>
    public static string? ColorGradingWarning(VrProfile profile)
    {
        var off = new List<string>();
        AddToneMapFeatures(profile, off);
        return off.Count == 0 || profile.UsesColorGradingOff ? null
            : DontWorkWith(off, "DCS's Color Grading") + " Use \"Turn off Color Grading\" under Color, or turn it off in DCS.";
    }

    /// <summary>What works in DCS's tone-map draw.</summary>
    private static void AddToneMapFeatures(VrProfile profile, List<string> off)
    {
        if (profile.UsesColorMode) off.Add(off.Count == 0 ? "Color modes" : "color modes");
        if (profile.UsesGazeDof) off.Add("Eye-focus blur");
        if (profile.UsesGVision) off.Add("G vision");
        if (profile.UsesSymbologyLayer && profile.FrameGenHelmetSymbols != HelmetSymbols.Off) off.Add("Helmet symbols");
        if (profile.UsesHudSymbology) off.Add("Sharp HUD");
    }

    private static string DontWorkWith(List<string> features, string what)
    {
        var names = features.Count == 1 ? features[0] : string.Join(", ", features.Take(features.Count - 1)) + " and " + features[^1];
        return names + (features.Count == 1 && features[0] is not ("Color modes" or "Helmet symbols") ? " doesn't" : " don't") + " work with " + what + ".";
    }

    /// <summary>DCS draws the cockpit mirrors every other frame: options.lua's views.cockpit.mirrors true with
    /// views.cockpit.mirrorsEveryFrame false. False when either is missing.</summary>
    public static bool DcsMirrorsEveryOtherFrame(InventorySnapshot inventory) =>
        inventory.DcsSettings.GetValueOrDefault("views.cockpit.mirrors")?.Trim() == "true"
        && inventory.DcsSettings.GetValueOrDefault("views.cockpit.mirrorsEveryFrame")?.Trim() == "false";

    /// <summary>The Checks note for a DLSS preset the NVIDIA App forces on DCS.</summary>
    public static string DlssPresetNote(VrProfile profile, DlssPresetSetting forced)
    {
        var name = forced.Name == "latest" ? "the latest DLSS preset" : "DLSS preset " + forced.Name;
        var option = !profile.UsesPeripheryDlssPreset
            ? "the Periphery DLSS preset can lighten the periphery without changing NVIDIA settings."
            : profile.PeripheryDlssPreset == PeripheryDlssPreset.M
                ? "the Periphery DLSS preset you turned on sets M in the periphery without changing NVIDIA settings."
                : "the Periphery DLSS preset you turned on lightens the periphery without changing NVIDIA settings.";
        return forced.Name == "M"
            ? $"The NVIDIA App forces {name} for DCS. At Quad Views sizes, K costs about 0.6 ms less; {option}"
            : $"The NVIDIA App forces {name} for DCS; {option}";
    }
}
