using System.Globalization;
using System.Text.Json;

namespace DcsVr.Core;

/// <summary>One value the detector proposes, with where it came from so the user can judge it before accepting.</summary>
public sealed record DetectedSetting(string Field, string Label, string Value, string Source);
/// <param name="SteamVrHeadset">The route is the one of <see cref="VrProfile.SteamVrHeadset"/>.</param>
/// <param name="MetaLink">The route is the one of <see cref="VrProfile.MetaLink"/>.</param>
/// <param name="PicoConnect">The route is the one of <see cref="VrProfile.PicoConnect"/>, a mark on the SteamVR headset's.</param>
/// <param name="PimaxBesideVirtualDesktop">No route, because Pimax Play runs beside Virtual Desktop streaming through VDXR.</param>
public sealed record ActiveRouteState(RuntimeKind? Route, string Summary, TrackingKind Tracking, bool SteamVrHeadset = false, bool MetaLink = false, bool PicoConnect = false, bool PimaxBesideVirtualDesktop = false)
{
    /// <summary>The route as the page's headset menu knows it (ui/features.js HEADSETS).</summary>
    public string? Id => PicoConnect ? "Pico" : SteamVrHeadset ? "SteamVr" : MetaLink ? "MetaLink" : Route?.ToString();
    /// <summary>What runs is the headset software of <paramref name="profile"/>'s route.</summary>
    public bool Runs(VrProfile profile) => Route == profile.Runtime && SteamVrHeadset == profile.OnSteamVrHeadset && MetaLink == profile.OnMetaLink && PicoConnect == profile.OnPicoConnect;
    /// <summary>Another route's headset software runs. Meta's service always runs once it is installed: it contradicts nothing.
    /// Nor do SteamVR and PICO Connect each other: a Pico flies through SteamVR with PICO Connect as well.</summary>
    public bool Contradicts(VrProfile profile) => Route is not null && !MetaLink && !(SteamVrHeadset && profile.OnSteamVrHeadset) && !Runs(profile);
}
public sealed record SetupDetectionResult(VrProfile Profile, IReadOnlyList<DetectedSetting> Detected, IReadOnlyList<string> Notes, ActiveRouteState Active);

/// <summary>Where detection reads from. Tests point these at fixtures; nothing here is ever written.</summary>
public sealed record DetectionSources
{
    public string SteamVrServerLog { get; init; } = Path.Combine(OpenVrPath("log"), "vrserver.txt");
    public string SteamVrSettings { get; init; } = OpenVrSettings();
    internal static string OpenVrSettings() => Path.Combine(OpenVrPath("config"), "steamvr.vrsettings");
    /// <summary>Where openvrpaths.vrpath is; replaceable for tests.</summary>
    internal static string OpenVrFolder { get; set; } = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "openvr");

    /// <summary>SteamVR's log, config or runtime folder as registered in openvrpaths.vrpath; %LOCALAPPDATA%\openvr otherwise.</summary>
    internal static string OpenVrPath(string kind)
    {
        var fallback = OpenVrFolder;
        try
        {
            using var document = JsonDocument.Parse(File.ReadAllText(Path.Combine(fallback, "openvrpaths.vrpath")));
            return document.RootElement.TryGetProperty(kind, out var list) && list.ValueKind == JsonValueKind.Array && list.GetArrayLength() > 0
                && list[0].GetString() is { Length: > 0 } path && Directory.Exists(path) ? path : fallback;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException or InvalidOperationException) { return fallback; }
    }
    public string PimaxPlaySettings { get; init; } = PimaxFovea.SettingsPath;
    public IReadOnlyList<string> NeuralRuntimeFolders { get; init; } = [
        SystemPaths.Downloads(),
        Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments),
        Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory)];
    /// <summary>The app's saved DLSS 5 runtime copy: used when present, and a signed runtime found on this PC is saved
    /// there. Null leaves detection read-only (the runtime path is proposed instead).</summary>
    public NeuralRuntimeStore? SavedRuntimes { get; init; }
    /// <summary>True when a process matches the name, or the pattern (<c>*</c>, <c>?</c>, as
    /// <see cref="BoostPlanner.MatchesProcessName"/>): Pimax's eye-tracking services carry the headset's model in their
    /// name (platform_runtime_VR4PIMAXP3B_service), so they are asked for by prefix.</summary>
    public Func<string, bool> ProcessRunning { get; init; } = AnyProcess;
    /// <summary>The active OpenXR runtime manifest (registry ActiveRuntime); tests set a fixed value.</summary>
    public Func<string?> ActiveOpenXrRuntime { get; init; } = WindowsInventory.ActiveOpenXrRuntime;

    /// <summary>One toolhelp snapshot, matched with the CPU Boost matcher.</summary>
    public static bool AnyProcess(string pattern) => AnyMatches(pattern, BoostPlanner.CaptureProcesses(testAccess: false).Processes.Select(p => p.Name));
    internal static bool AnyMatches(string pattern, IEnumerable<string> names) => names.Any(name => BoostPlanner.MatchesProcessName(pattern, name));
}

/// <summary>
/// Proposes a profile from what is running and configured on this PC: the headset route (Sboys/SteamVR or Pimax),
/// tracking, eye tracking, refresh rate, Pimax Play Quad View values and a valid DLSS-NR runtime.
/// </summary>
public static class SetupDetection
{
    public static ActiveRouteState DetectActiveRoute(DetectionSources? sources = null)
    {
        sources ??= new();
        // Virtual Desktop: its streamer running with VDXR as the active OpenXR runtime. With VD set to stream through
        // SteamVR instead, the active runtime is SteamVR's and the checks below apply.
        if (sources.ProcessRunning("VirtualDesktop.Streamer") && WindowsInventory.IsVirtualDesktopRuntime(sources.ActiveOpenXrRuntime()))
        {
            // Pimax Play running too: either headset may be the one in use (Pimax Play can switch the active runtime back
            // when its headset starts), so nothing is picked.
            if (sources.ProcessRunning("pi_server"))
                return new(null, "Virtual Desktop (VDXR active) and Pimax Play are both running. Close the one you are not flying with, then press Read settings from this PC again.", TrackingKind.Unknown, PimaxBesideVirtualDesktop: true);
            return new(RuntimeKind.VirtualDesktop, "Virtual Desktop is running and VDXR is the active OpenXR runtime.", TrackingKind.Unknown);
        }
        // Only SteamVR's own log is positive evidence. Pimax Play (pi_server) also runs underneath Sboys, so it
        // never proves the Pimax route on its own.
        if (sources.ProcessRunning("vrserver"))
        {
            if (LastActiveHmd(sources.SteamVrServerLog) is not { } hmd)
                return new(null, "SteamVR is running, but its log does not name the active headset driver.", TrackingKind.Unknown);
            var tracking = hmd.Contains("Slam", StringComparison.OrdinalIgnoreCase) ? TrackingKind.Slam : TrackingKind.Unknown;
            if (hmd.StartsWith("CustomHeadsetOpenVR.", StringComparison.OrdinalIgnoreCase))
                return new(RuntimeKind.SboysSteamVr, "SteamVR is running the headset through Sboys (" + hmd + ").", tracking);
            if (hmd.StartsWith("aapvr.", StringComparison.OrdinalIgnoreCase) || hmd.StartsWith("pimax", StringComparison.OrdinalIgnoreCase))
                return new(null, "SteamVR is running the headset through Pimax's SteamVR driver (" + hmd + ").", tracking);
            if (hmd.StartsWith("null.", StringComparison.OrdinalIgnoreCase)) return new(null, "SteamVR is running without a headset.", TrackingKind.Unknown);
            // Another headset's own SteamVR driver (lighthouse: Index, Vive, Beyond; PlayStation VR2, Oasis, Steam Link...).
            return new(RuntimeKind.SboysSteamVr, "SteamVR is running a headset through " + hmd.Split('.')[0] + ".", tracking, SteamVrHeadset: true);
        }
        if (sources.ProcessRunning("pi_server"))
            return new(null, "Pimax Play is running and SteamVR is not. Choose Pimax headset, or start SteamVR for Pimax through SteamVR.", TrackingKind.Unknown);
        var activeRuntime = sources.ActiveOpenXrRuntime();
        // PICO Connect without SteamVR. DCS is pointed at PICO's runtime by the profile, so it need not be the active one. A
        // Pico can stream through Virtual Desktop too: with both running, either may be meant.
        if (sources.ProcessRunning("PICO Connect"))
            return sources.ProcessRunning("VirtualDesktop.Streamer")
                ? new(null, "Virtual Desktop and PICO Connect are both running. Under Headset, choose the one you fly with.", TrackingKind.Unknown)
                : new(RuntimeKind.SboysSteamVr, "PICO Connect is running.", TrackingKind.Unknown, SteamVrHeadset: true, PicoConnect: true);
        // Meta's Link software: its service always runs once installed, so only with its runtime as the active one. With
        // Virtual Desktop's streamer running as well, either may be meant.
        if (WindowsInventory.IsMetaRuntime(activeRuntime) && sources.ProcessRunning("OVRServer_x64"))
            return sources.ProcessRunning("VirtualDesktop.Streamer")
                ? new(null, "Virtual Desktop and Meta Horizon Link are both running. Under Headset, choose the one you fly with.", TrackingKind.Unknown)
                : new(RuntimeKind.VirtualDesktop, "Meta Horizon Link is running and its OpenXR runtime is active.", TrackingKind.Unknown, MetaLink: true);
        // Nothing of the routes runs. Another headset's runtime being the active one (Varjo, Meta, Windows Mixed
        // Reality) may be that headset's or a leftover beside a Pimax whose Pimax Play is closed: both are said.
        const string none = "No running headset software was detected. Start Pimax Play, SteamVR, Virtual Desktop (VDXR), Meta Horizon Link or PICO Connect, then press Read settings from this PC again.";
        if (WindowsInventory.IsMetaRuntime(activeRuntime))
            return new(null, none + " Your OpenXR runtime is Meta's: if you fly with a Quest over Link, choose " + HeadsetRoute.MetaLinkName + " under Headset.", TrackingKind.Unknown);
        if (WindowsInventory.IsPicoRuntime(activeRuntime))
            return new(null, none + " Your OpenXR runtime is PICO Connect's: if you fly with a Pico, choose " + HeadsetRoute.PicoConnectName + " under Headset.", TrackingKind.Unknown);
        if (OpenXrRuntimeNames.Other(activeRuntime) is { } other && !WindowsInventory.IsVirtualDesktopRuntime(activeRuntime))
            return new(null, none + " Your OpenXR runtime is " + other + ". " + OtherHeadsetAdvice, TrackingKind.Unknown);
        return new(null, none, TrackingKind.Unknown);
    }

    /// <summary>What a headset on a runtime without a route (Varjo's own, Windows Mixed Reality...) should pick.</summary>
    public const string OtherHeadsetAdvice = "If that is your headset, choose Optimizations only under Headset: Engine Optimizations and CPU Boost work with it. The VR pages need Pimax Play, SteamVR, Virtual Desktop, Meta Horizon Link or PICO Connect.";

    /// <summary>The route as the interface names it.</summary>
    public static string RouteName(VrProfile profile) => profile.OnPicoConnect ? HeadsetRoute.PicoConnectName : profile.OnSteamVrHeadset ? HeadsetRoute.SteamVrHeadsetName : profile.OnMetaLink ? HeadsetRoute.MetaLinkName
        : profile.QuestPro ? "Meta Quest Pro" : RouteName(profile.Runtime);
    public static string RouteName(RuntimeKind route) => route switch
    {
        RuntimeKind.SboysSteamVr => "Pimax through SteamVR",
        RuntimeKind.VirtualDesktop => "Meta Quest 3",
        _ => "Pimax headset"
    };

    public static SetupDetectionResult Detect(VrProfile current, InventorySnapshot inventory, DetectionSources? sources = null)
    {
        sources ??= new();
        var detected = new List<DetectedSetting>();
        var notes = new List<string>();
        var profile = current;
        void Set(string field, string label, string value, string source) => detected.Add(new(field, label, value, source));

        var active = DetectActiveRoute(sources);
        // The headsets of the two newest routes flew with Optimizations only until now: that choice is not taken from their
        // pilots, only named as one they can change.
        if (current.Desktop && (active.SteamVrHeadset || active.MetaLink))
            notes.Add(active.Summary + " Optimizations only stays selected. For Quad Views, frame generation and DLSS 5, choose " + (active.MetaLink ? HeadsetRoute.MetaLinkName : active.PicoConnect ? HeadsetRoute.PicoConnectName : HeadsetRoute.SteamVrHeadsetName) + " under Headset.");
        else if (active.Route is { } route)
        {
            // A running Pimax or SteamVR route is what this PC flies with: it replaces Optimizations only, whose VR settings
            // were kept in the profile and come back with it.
            // SteamVR runs beside PICO Connect too: it does not take a PICO profile off it.
            var pico = active.PicoConnect || current.OnPicoConnect && active.SteamVrHeadset;
            var same = route == profile.Runtime && active.MetaLink == profile.OnMetaLink && pico == profile.OnPicoConnect;
            profile = profile with { Desktop = false, Runtime = route, SteamVrHeadset = active.SteamVrHeadset, PicoConnect = pico, MetaLink = active.MetaLink,
                QuestPro = profile.QuestPro && route == RuntimeKind.VirtualDesktop && !active.MetaLink, RuntimeManifestPath = same ? profile.RuntimeManifestPath : null };
            // PICO's own file, say, set by hand for its streaming software: kept (that may still be the one in use), but named.
            if (route == RuntimeKind.VirtualDesktop && !active.MetaLink && OpenXrRuntimeNames.Name(profile.RuntimeManifestPath) is { } file && !WindowsInventory.IsVirtualDesktopRuntime(profile.RuntimeManifestPath))
                notes.Add("DCS starts with the OpenXR runtime file set in this profile (" + file + "), not with Virtual Desktop's. To fly through Virtual Desktop, clear OpenXR runtime file under Setup.");
            Set("runtime", "Headset", RouteName(profile) +(current.Desktop ? " (instead of Optimizations only)" : ""), active.Summary);
        }
        else
        {
            notes.Add(active.Summary);
            if (current.Desktop) notes.Add("Optimizations only stays selected: no Pimax, SteamVR or Virtual Desktop runtime is running.");
        }

        var tracking = active.Tracking != TrackingKind.Unknown ? active.Tracking : inventory.Tracking;
        if (tracking != TrackingKind.Unknown)
        {
            Set("tracking", "Headset tracking", tracking == TrackingKind.Slam ? "SLAM (Pimax EVO)" : "Lighthouse",
                active.Tracking != TrackingKind.Unknown ? "Sboys headset serial in the SteamVR log" : "Detected installation");
        }

        // A headset without Pimax Play gets its own focus also with Quad Views off, as in the headset menu: DLSS 5 uses it, and
        // Quad Views does once it is turned on. Said only where the focus area runs now.
        var usesFocus = profile.QuadViews != QuadProvider.None || profile.UsesCheeky;
        void SetFocus(string field, string label, string value, string source) { if (usesFocus) Set(field, label, value, source); }
        if (profile.QuadViews != QuadProvider.None || !profile.OnPimaxHeadset)
        {
            // Another SteamVR headset or Link: a fixed focus to start with, on a profile that comes from another headset.
            // Whether the headset's gaze reaches SteamVR or Meta's runtime is not known here: the pilot chooses it.
            if (profile.OnSteamVrHeadset || profile.OnMetaLink)
            {
                var here = profile.OnSteamVrHeadset ? current.OnSteamVrHeadset : current.OnMetaLink;
                if (!here)
                {
                    profile = profile.OnSteamVrHeadset ? HeadsetRoute.WithSteamVrHeadsetFocus(profile) : HeadsetRoute.WithMetaLinkFocus(profile);
                    SetFocus("foveaSource", "Focus area source", "Set here (starting values: focus " + Format(profile.FoveaWidth) + " × " + Format(profile.FoveaHeight)
                        + ", periphery " + Format(profile.PeripheralScale) + ")", RouteName(profile));
                    SetFocus("gaze", "Focus movement", "Fixed", RouteName(profile));
                    if (usesFocus) notes.Add(profile.OnMetaLink ? "Quest Pro only: with eye tracking over Link turned on, choose Eye tracked under Focus movement."
                        : "If your headset has eye tracking that reaches SteamVR, choose Eye tracked under Focus movement.");
                }
                else profile = profile with { FoveaSource = FoveaSource.Profile };
            }
            else if (profile.Runtime == RuntimeKind.VirtualDesktop)
            {
                // The Quest 3 starting values only when the route changes to VD: a VD profile keeps the focus tuned in the
                // headset (detecting again must not reset it); it is only held to a fixed focus.
                if (current.Runtime != RuntimeKind.VirtualDesktop)
                {
                    profile = HeadsetRoute.WithQuest3Focus(profile);
                    SetFocus("foveaSource", "Focus area source", "Set here (Quest 3 starting values: focus " + Format(profile.FoveaWidth) + " × " + Format(profile.FoveaHeight)
                        + ", periphery " + Format(profile.PeripheralScale) + ")", "Quest 3 VD route (no Pimax Play to read)");
                }
                else profile = profile with { Gaze = profile.QuestPro ? profile.Gaze : GazeMode.Fixed, FoveaSource = FoveaSource.Profile };
                // Virtual Desktop does not say which Quest is connected: a new profile starts as a Quest 3, a Quest Pro is chosen.
                if (!profile.QuestPro) SetFocus("gaze", "Focus movement", "Fixed", "Quest 3 VD route (Quest 3 has no eye tracking)");
                if (usesFocus && !profile.QuestPro) notes.Add("With a Quest Pro, choose Meta Quest Pro under Headset: the focus area then follows your eyes.");
            }
            // The driver's version says nothing about the headset (Crystal Light and MeganeX have no eye tracking): a fixed
            // focus chosen on this route stays.
            else if (profile.Runtime == RuntimeKind.SboysSteamVr && GazeBridge.RuntimeProvidesGaze(inventory)
                && current is { Runtime: RuntimeKind.SboysSteamVr, SteamVrHeadset: false, Gaze: GazeMode.Fixed })
                notes.Add("Focus movement stays Fixed. If your headset has eye tracking, you can choose Eye tracked.");
            else if (profile.Runtime == RuntimeKind.SboysSteamVr && GazeBridge.RuntimeProvidesGaze(inventory))
            {
                profile = profile with { Gaze = GazeMode.EyeTracked };
                Set("gaze", "Focus movement", "Eye tracked", "Sboys 1.3 or newer exposes eye gaze through SteamVR OpenXR");
            }
            // Pimax's own eye-tracking services (Crystal family). Tobii.EyeX.Engine is the desktop Tobii Eye Tracker's
            // and platform_runtime_IS5LEYET is the Tobii Eye Tracker 5: neither says anything about the headset.
            else if (profile.Runtime == RuntimeKind.Pimax && (sources.ProcessRunning("platform_runtime_XR5EYECH*") || sources.ProcessRunning("platform_runtime_VR4PIMAX*")))
            {
                profile = profile with { Gaze = GazeMode.EyeTracked };
                Set("gaze", "Focus movement", "Eye tracked", "Pimax eye-tracking service is running");
            }
            // Pimax Play's service runs but no Pimax eye-tracking service does: a headset without eye tracking (Crystal Light, 8KX…).
            else if (profile.Runtime == RuntimeKind.Pimax && (sources.ProcessRunning("PiService") || sources.ProcessRunning("PiServiceLauncher")))
            {
                profile = profile with { Gaze = GazeMode.Fixed };
                Set("gaze", "Focus movement", "Fixed", "Pimax Play runs without an eye-tracking service (a headset without eye tracking)");
            }
            else if (profile.Runtime == RuntimeKind.SboysSteamVr && GazeBridge.Find(inventory) is null)
            {
                profile = profile with { Gaze = GazeMode.Fixed };
                Set("gaze", "Focus movement", "Fixed", "No eye-gaze source for this Sboys version");
            }
        }

        // Quest 3 runs at 72, 80, 90 or 120 Hz (ProfileValidation's vd-refresh): a rate from another headset (144) is
        // moved to the nearest of them, so the detected profile validates. VD's own rate is not readable here.
        if (profile.Runtime == RuntimeKind.VirtualDesktop && !profile.Desktop && !ProfileValidation.QuestRefreshHz(profile).Contains(profile.HeadsetRefreshHz))
        {
            var snapped = profile.QuestPro ? HeadsetRoute.NearestQuestProRefreshHz(profile.HeadsetRefreshHz) : HeadsetRoute.NearestQuest3RefreshHz(profile.HeadsetRefreshHz);
            profile = profile with { HeadsetRefreshHz = snapped };
            Set("headsetRefreshHz", "Headset refresh rate", snapped.ToString("0.#", CultureInfo.InvariantCulture) + " Hz", profile.OnMetaLink ? "The nearest rate Link offers (confirm it matches the rate set in Meta Horizon Link)" : profile.QuestPro ? "The nearest Quest Pro rate (confirm it matches the rate set in Virtual Desktop)" : "Quest 3 VD route: the nearest Quest 3 rate (confirm it matches the rate set in Virtual Desktop)");
        }

        if (profile.Runtime == RuntimeKind.SboysSteamVr && !profile.OnPicoConnect && ReadSteamVrRefresh(sources.SteamVrSettings) is { } refresh)
        {
            profile = profile with { HeadsetRefreshHz = refresh };
            Set("headsetRefreshHz", "Headset refresh rate", refresh.ToString("0.#", CultureInfo.InvariantCulture) + " Hz", "SteamVR preferred refresh rate (confirm it matches the headset)");
        }

        if (profile.OnPimaxHeadset && profile.QuadViews == QuadProvider.QuadViewsFoveated && string.IsNullOrWhiteSpace(profile.QuadViewsLayerDirectory) && PimaxFovea.Read(sources.PimaxPlaySettings) is { Unreadable: true } preset)
        {
            // Quad View Off or an unknown level: no Pimax values to read, the profile keeps its own focus values.
            Set("foveaSource", "Focus area source", "Pimax Quad View " + preset.PresetName + ": this profile's own values", sources.PimaxPlaySettings);
            notes.Add(PimaxFovea.PresetNote(preset));
        }
        // A profile whose focus area is set here keeps it on the same route: Pimax Play's values are named, not copied over
        // the pilot's own (audit 2026-12-13); accepting the detected profile would otherwise replace them unseen.
        else if (current.FoveaSource == FoveaSource.Profile && current.Runtime == profile.Runtime && profile.OnPimaxHeadset && !current.OnSteamVrHeadset
            && profile.QuadViews == QuadProvider.QuadViewsFoveated && string.IsNullOrWhiteSpace(profile.QuadViewsLayerDirectory) && PimaxFovea.Read(sources.PimaxPlaySettings) is { } kept)
        {
            profile = profile with { FoveaSource = FoveaSource.Profile, FoveaWidth = current.FoveaWidth, FoveaHeight = current.FoveaHeight,
                QuadFocusScale = current.QuadFocusScale, PeripheralScale = current.PeripheralScale, QuadEdgeBlend = current.QuadEdgeBlend };
            Set("foveaSource", "Focus area source", "Set here (kept: focus " + Format(profile.FoveaWidth) + " × " + Format(profile.FoveaHeight) + ")", sources.PimaxPlaySettings);
            notes.Add("Pimax Play is set to Quad View " + kept.PresetName + ". This profile keeps the focus area set here; to follow Pimax Play, choose it as the focus area source under Quad Views.");
        }
        else if (profile.OnPimaxHeadset && profile.QuadViews == QuadProvider.QuadViewsFoveated && string.IsNullOrWhiteSpace(profile.QuadViewsLayerDirectory) && PimaxFovea.Read(sources.PimaxPlaySettings) is { } quad)
        {
            // The focus area follows Pimax Play (read again at every launch); the converted values are also stored so
            // the profile keeps them if the source is later switched to "This profile".
            var c = quad.Converted;
            profile = profile with
            {
                FoveaSource = FoveaSource.PimaxPlay, QuadFocusScale = c.FocusScale, PeripheralScale = c.PeripheralScale,
                FoveaWidth = c.For(profile.Gaze).Width, FoveaHeight = c.For(profile.Gaze).Height, QuadEdgeBlend = c.Transition ? profile.QuadEdgeBlend : 0
            };
            // Shown in Pimax Play's own units and labels; the converted values are in the Quad Views page's details.
            var source = "Pimax Play " + quad.Play.Mode + " mode (" + sources.PimaxPlaySettings + ")";
            Set("foveaSource", "Focus area source", "Pimax Play (read again at every launch)", sources.PimaxPlaySettings);
            // A preset: its name and what it renders (the Custom page's saved sliders are not in use).
            if (quad.Measured is { } known) Set("pimax:preset", "Pimax Quad View preset", known.Name + " · focus " + PimaxFovea.FocusShort(c, profile.Gaze), sources.PimaxPlaySettings);
            else foreach (var control in quad.Play.Controls)
                Set("pimax:" + control.Label, control.Label, control.Value, source);
            Set("quadEdgeBlend", "Edge blending", Format(profile.QuadEdgeBlend), c.Transition ? "Pimax Transition Mode is " + quad.Play.TransitionMode + "; this profile's blending is kept" : "Pimax Transition Mode is Off");
            notes.AddRange(PimaxFovea.Notes(quad));
            if (profile.Gaze == GazeMode.Fixed && (profile.FoveaWidth < .45 || profile.FoveaHeight < .55))
                notes.Add("Pimax's focus region assumes eye tracking. With a fixed focus, a Focus width of about 45% and a Focus height of about 55% keep instruments sharp.");
        }

        if (ControlService.UsesSavedRuntime(profile))
        {
            // The app's saved copy is used by a profile without a runtime file of its own; a found file is saved as that copy.
            var saved = sources.SavedRuntimes?.Current();
            if (saved is null && FindNeuralRuntime(sources.NeuralRuntimeFolders) is { } neural)
            {
                if (sources.SavedRuntimes is { } store)
                {
                    try { saved = store.Save(neural); }
                    catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException) { notes.Add("The DLSS 5 runtime found at " + neural + " could not be saved: " + e.Message); }
                }
                if (saved is null)
                {
                    profile = profile with { NeuralRuntimePath = neural };
                    Set("neuralRuntimePath", "DLSS 5 runtime", neural, "Signed NVIDIA nvngx_dlssnr.dll " + (NativeBinary.Inspect(neural).Version?.Replace(',', '.') ?? "") + " found on this PC");
                }
                else
                {
                    profile = profile with { NeuralRuntimePath = null };
                    Set("neuralRuntimePath", "DLSS 5 runtime", "Saved copy · version " + saved.Version, "Signed NVIDIA nvngx_dlssnr.dll found at " + neural + "; a verified copy is kept at " + saved.Path);
                }
            }
            else if (saved is not null)
            {
                if (!string.IsNullOrWhiteSpace(profile.NeuralRuntimePath))
                {
                    profile = profile with { NeuralRuntimePath = null };
                    Set("neuralRuntimePath", "DLSS 5 runtime", "Saved copy · version " + saved.Version, "The profile's runtime file no longer exists; the saved copy from " + saved.OriginalPath + " is used");
                }
                else notes.Add("DLSS 5 uses the saved copy of nvngx_dlssnr.dll (version " + saved.Version + ", from " + saved.OriginalPath + ").");
                // A copy saved before the identity check (GitHub #56) is reported, not used silently.
                if (NativeBinary.NeuralIdentityProblem(saved.Path) is { } identity) notes.Add("The saved DLSS 5 runtime cannot work. " + identity + " Select it under DLSS 5.");
            }
            else notes.Add("No signed NVIDIA nvngx_dlssnr.dll 310.8 or 310.9 was found in Downloads, Documents or Desktop. Select it under DLSS 5; the app keeps a verified copy.");
        }

        return new(profile, detected, notes, active);
    }

    private static string Format(double value) => value.ToString("0.##", CultureInfo.InvariantCulture);

    private sealed record HmdCache(string Log, long Length, long WriteTicks, string? Hmd);
    // The interface asks from State() on its own thread: the log is scanned again only when it changed.
    private static HmdCache? _hmdCache;

    /// <summary>Reads the newest "Active HMD set to driver.serial" line from the end of the SteamVR server log; the
    /// answer is kept for as long as the log's length and time are unchanged.</summary>
    public static string? LastActiveHmd(string log)
    {
        try
        {
            var info = new FileInfo(log);
            if (!info.Exists) return null;
            if (Volatile.Read(ref _hmdCache) is { } cached && cached.Log == log && cached.Length == info.Length && cached.WriteTicks == info.LastWriteTimeUtc.Ticks) return cached.Hmd;
            var hmd = ScanActiveHmd(log);
            Volatile.Write(ref _hmdCache, new HmdCache(log, info.Length, info.LastWriteTimeUtc.Ticks, hmd));
            return hmd;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    private static string? ScanActiveHmd(string log)
    {
        try
        {
            using var stream = SharedFile.Open(log);
            // The line is written once per SteamVR start, so a long session can push it out of a tail window:
            // read the tail first, then the whole log.
            const string marker = "Active HMD set to ";
            foreach (var window in new long[] { 512 * 1024, long.MaxValue })
            {
                stream.Seek(Math.Max(0, stream.Length - Math.Min(window, stream.Length)), SeekOrigin.Begin);
                using var reader = new StreamReader(stream, leaveOpen: true);
                string? last = null;
                for (var line = reader.ReadLine(); line is not null; line = reader.ReadLine())
                    if (line.IndexOf(marker, StringComparison.Ordinal) is var at and >= 0) last = line[(at + marker.Length)..].Trim();
                if (last is not null || window >= stream.Length) return last;
            }
            return null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    internal static double? ReadSteamVrRefresh(string settings)
    {
        try
        {
            using var document = JsonDocument.Parse(File.ReadAllText(settings));
            return document.RootElement.TryGetProperty("steamvr", out var steamvr) && steamvr.TryGetProperty("preferredRefreshRate", out var rate)
                && rate.TryGetDouble(out var hz) && hz is >= 50 and <= 240 ? hz : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException or InvalidOperationException) { return null; }
    }

    private static string? FindNeuralRuntime(IReadOnlyList<string> folders)
    {
        foreach (var folder in folders.Where(Directory.Exists))
        {
            IEnumerable<string> candidates;
            try
            {
                candidates = Directory.EnumerateFiles(folder, "nvngx_dlssnr.dll", new EnumerationOptions { RecurseSubdirectories = true, MaxRecursionDepth = 3, IgnoreInaccessible = true })
                    .Take(200).OrderByDescending(File.GetLastWriteTimeUtc).Take(5).ToArray();
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { continue; }
            foreach (var candidate in candidates)
            {
                try
                {
                    // Version and architecture first (cheap); the signature check only for a plausible candidate.
                    if (!NativeBinary.SupportsNeuralContract(System.Diagnostics.FileVersionInfo.GetVersionInfo(candidate).FileVersion) || !NativeBinary.IsX64(candidate)) continue;
                    // Another NVIDIA DLL renamed nvngx_dlssnr.dll (GitHub #56) is not picked up.
                    if (NativeBinary.NeuralIdentityProblem(candidate) is not null) continue;
                    var inspection = NativeBinary.Inspect(candidate);
                    if (inspection.IsX64 && inspection.TrustedSignature && NativeBinary.IsNvidiaSigner(inspection.Signer) && NativeBinary.SupportsNeuralContract(inspection.Version))
                        return candidate;
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
            }
        }
        return null;
    }
}
