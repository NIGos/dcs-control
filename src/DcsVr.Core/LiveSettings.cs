namespace DcsVr.Core;

/// <summary>
/// Live mode: the settings whose component re-reads its file while DCS runs, so the app can write that file at once
/// (ControlService.ApplyLive). Phase 1: the engine module's DcsQvCull.ini (re-read every second) and the pupil shift
/// layer's PupilShift.ini (about every 90 frames). Phase 2: Quad Views' settings.cfg (about every second), OFXR's
/// ofxr_bridge.ini (every 250 ms: NVIDIA flow keys; from 0.7 the headset panel's; with OFXR 0104/0123 the generated-frame
/// quality options; with OFXR 0140/0157 the generated-frame mode, Auto or a fixed 2X or 3X; Fast head-turn compensation) and Cheeky's CheekyFoveatedDLSS.ini
/// (about every second, DLSS 5 tuning). Phase 2 files are written only for a profile applied by an app whose bundled components reload them
/// (<see cref="Reloads"/>). Everything else (options.lua, layers, DLLs, other keys) waits for the next launch. One table
/// for the backend's whitelist and the interface's "Live" tags: the interface gets <see cref="AvailableFields"/>.
/// </summary>
public static class LiveSettings
{
    public const string EngineFile = "DcsQvCull.ini";
    public const string PupilFile = "PupilShift.ini";
    public const string QuadFile = "settings.cfg";
    public const string FlowFile = "ofxr_bridge.ini";
    public const string NeuralFile = "CheekyFoveatedDLSS.ini";
    public static IReadOnlyList<string> Files { get; } = [EngineFile, PupilFile, QuadFile, FlowFile, NeuralFile];

    /// <summary>The keys of a live file that differ from the installed one because the profile changed. [Model]
    /// RecordersEmulatedLists also follows the module's log (<see cref="EngineOptimizations.EmulatedListsMatter(string?)"/>),
    /// which DCS rewrites while it runs: with Multi-threading without driver support itself unchanged, the key is not a
    /// change (the module reads it only when DCS starts), so it never holds back the live settings of that file. Neither does
    /// Quad Views' dcsvr_shared_sharpening, always written as 1 and read at start: a flight started by 0.8.1 has no such key.
    /// Nor PupilShift.ini's OpenXrEyeGaze while the layer takes the gaze from Quad Views (<see cref="GazeFromQuadViews"/>),
    /// before and after the change: it looks at that key only without it. A change that takes that gaze away waits as a whole.</summary>
    internal static string[] ProfileChanges(string file, IEnumerable<string> changed, VrProfile draft, VrProfile applied) =>
        [.. changed.Where(k => !(file == EngineFile && k.Equals("Model.RecordersEmulatedLists", StringComparison.OrdinalIgnoreCase)
            && draft.EngineRecordersEmulatedLists == applied.EngineRecordersEmulatedLists)
            && !(file == QuadFile && k.EndsWith(".dcsvr_shared_sharpening", StringComparison.OrdinalIgnoreCase))
            && !(file == PupilFile && k.Equals("PupilShift.OpenXrEyeGaze", StringComparison.OrdinalIgnoreCase)
                && GazeFromQuadViews(applied.ForLaunch()) && GazeFromQuadViews(draft.ForLaunch())))];
    /// <summary>The pupil shift layer takes the gaze from the bundled Quad Views' export, whatever its own gaze keys say.</summary>
    private static bool GazeFromQuadViews(VrProfile launch) => launch.UsesBundledQuadViews && !launch.Desktop && launch.Gaze == GazeMode.EyeTracked;
    /// <summary>The first app version whose bundled Quad Views, OFXR, Cheeky and engine module (R144) reload their files.</summary>
    public const string ReloadVersion = "0.6.2-preview";
    /// <summary>The first app version whose bundled Quad Views (0026) and OFXR (0095) also reload the 0.7 live settings
    /// (<see cref="Live07"/>): the eye-tracking refinements, Far depth's strength and key, the headset panel.</summary>
    public const string Reload07Version = "0.7.0-preview";

    /// <summary>Engine: an engine part, live only when DCS started with Engine Optimizations on (PerceptionOnly=0).
    /// Visual: a VR image effect of the engine module. Pupil: the pupil shift layer (and, for some, the module too).
    /// Quad: Quad Views' post-processing, eye-tracking refinements and Far depth's strength and key. Flow: OFXR's NVIDIA
    /// optical flow (DCS started with NVIDIA frame generation). Panel: OFXR's headset panel (whenever OFXR runs, with frame
    /// generation or for the panel alone). Neural: Cheeky's DLSS 5 tuning. Audio: 3D headphone audio ([Audio] and its key in
    /// [Hotkeys]), live whenever the installed module has the audio part (<see cref="Binaural.PayloadHasAudio"/>), with or
    /// without Engine Optimizations, in VR or on a monitor. Dlss: the DLSS page's presets and DLSS improvements (the
    /// module's [DLSS] keys), live with Engine Optimizations, and without them once the installed payload ticks its DLSS
    /// parts in its Perception-only mode too (<see cref="DlssOutsideEngineInstalled"/>, 0.7.4), in VR or on a monitor.
    /// FgMode: OFXR's generated-frame mode (Auto, fixed 2X or 3X), with NVIDIA frame generation and an OFXR that takes it
    /// from its live watcher (<see cref="FgModeInstalled"/>), when the session can switch (<see cref="FgModeSwitchable"/>).
    /// Edges: Fast head-turn compensation, whenever an OFXR that has it runs (<see cref="EdgeLeadInstalled"/>); a part of it may wait for the
    /// next start (<see cref="PartlyFields"/>).</summary>
    public enum Kind { Engine, Visual, Pupil, Quad, Flow, Neural, Panel, Audio, Dlss, FgMode, Edges }

    /// <summary>A live setting: its profile property (camelCase, as in profile.json and the interface's field ids) and the
    /// component files it lives in. A setting in two files is live only while both components run.</summary>
    public sealed record Field(string Name, Kind Kind, params string[] In);

    private static Field E(string name) => new(name, Kind.Engine, EngineFile);
    private static Field V(string name) => new(name, Kind.Visual, EngineFile);
    private static Field P(string name) => new(name, Kind.Pupil, PupilFile);
    private static Field Q(string name) => new(name, Kind.Quad, QuadFile);
    private static Field F(string name) => new(name, Kind.Flow, FlowFile);
    private static Field H(string name) => new(name, Kind.Panel, FlowFile);
    private static Field N(string name) => new(name, Kind.Neural, NeuralFile);
    private static Field A(string name) => new(name, Kind.Audio, EngineFile);
    private static Field D(string name) => new(name, Kind.Dlss, EngineFile);

    /// <summary>Every live setting (docs: the live-reload map). Cost weights and Texture dedupe switch on and off live; the
    /// Model allocator too from R144 (before: off only); Diagnostic hooks only on (<see cref="IsLiveKey"/>). Quad Views'
    /// edge blend also sets Cheeky's DLSS 5 edge feather (live too); if it also turns the edge fade on or off, it waits.</summary>
    public static IReadOnlyList<Field> Fields { get; } =
    [
        E("engineShadowCache"), E("engineGBufferRecorder"), E("engineModelAllocator"), E("engineShaderTimeCache"),
        E("engineTaskQueueClock"), E("boostPrefetch"), E("engineShadowRecorder"), E("engineShadowInstancing"), E("engineCostWeights"),
        E("enginePartitionBoost"), E("engineTextureDedupe"), E("engineEffectBufferSkip"), E("enginePlainCounter"), E("engineFrameHeap"),
        E("engineStateFilter"), E("engineBeeps"), E("engineTimerRefreshUs"), E("engineDevPayloadPath"), E("engineDevIniPath"), E("engineToggleKey"),
        E("engineDiagnosticHooks"), E("engineFastShaderPaths"), E("engineBillboardSpread"), E("engineBillboardPack"), E("engineTreeCull"), E("engineEmptyItemSkip"), E("engineComputeCull"), E("engineAsubGpuGrid"), E("engineWaterSkip"), E("engineIdleEffectSkip"),
        // R122 per-view DLSS presets: the module takes another letter at its next tick, and DCS's next mission load creates
        // its DLSS with it (DCS never recreates DLSS in a mission). Turning the preset on or off also changes the pupil shift
        // layer's [DlssPreset] (read at instance creation), and the focus preset also Cheeky's CenterPreset: those wait.
        // Not engine parts since 0.7.4 (Kind.Dlss): live without Engine Optimizations too, with a payload that runs them so.
        D("peripheryDlssPreset"), D("focusDlssPreset"), D("dlssImprovements"), D("dlssEdgeRepairLight"), .. DlssParts.All.Select(part => D(part.Json)),
        V("colorMode"), V("panelGamut"), V("colorModeKey"),
        V("colorFixExposureEv"), V("colorFixNightEv"), V("colorFixSaturation"), V("colorFixWarmth"), V("colorFixAdaptBright"), V("colorFixAdaptDark"),
        V("colorEnhancedExposureEv"), V("colorEnhancedNightEv"), V("colorEnhancedSaturation"), V("colorEnhancedWarmth"), V("colorEnhancedAdaptBright"), V("colorEnhancedAdaptDark"),
        V("nightVision"), V("nightVisionStrength"), V("nightVisionBlue"), V("nightVisionBlur"), V("nightVisionScotopic"), V("nightVisionPhotopic"),
        V("glare"), V("glareStrength"), V("glareThresholdEv"), V("glareRadius"), V("glareStreak"),
        V("gVision"), V("gVisionStrength"), V("gVisionMode"), V("gVisionTolerance"), V("gVisionRedout"),
        new("gVisionUseGaze", Kind.Visual, EngineFile, PupilFile), new("gazeDof", Kind.Visual, EngineFile, PupilFile),
        V("gazeDofStrength"), V("gazeDofMaxArcmin"), V("gazeDofSaccadeRelease"), V("gazeDofSettleMs"), V("gazeDofFadeInMs"), V("gazeDofToleranceD"),
        V("gazeDofFoveaGuardDeg"), V("gazeDofPupilMm"), V("ownAircraftTrueDepth"),
        // Even lights ([Views] LampLight and SunGlare, [Color] StarSize): with a payload that reads them (EvenLightsInstalled).
        V("evenLightsCity"), V("evenLightsStars"), V("evenLightsSun"),
        P("pupilShift"), P("pupilShiftEyeRadiusMm"), P("pupilShiftVirtualImageM"), P("pupilShiftToggleKey"), P("eyeDistanceMm"),
        new("depthBoost", Kind.Pupil, PupilFile, EngineFile), P("depthBoostMode"), P("depthBoostRealisticMax"), P("depthBoostMax"),
        P("depthBoostFarStartM"), P("depthBoostFarFullM"), P("depthBoostNearM"), P("depthBoostToggleKey"),
        // Off near the ground: the layer's [DepthBoost] MinAglM and the engine's height export ([Perception] AltitudeExport,
        // altitude_export.h: configured by the worker every second), so both files go together.
        new("depthBoostMinAglM", Kind.Pupil, PupilFile, EngineFile),
        Q("quadSharpening"), Q("quadEdgeBlend"), Q("quadSharpenTaper"), Q("quadPeripheryContrast"), Q("peripheryStability"), Q("peripheryStabilityStrength"),
        Q("quadHeadFocus"), Q("quadHeadYawGain"), Q("quadHeadPitchGain"), Q("quadHeadYawDeadzone"), Q("quadHeadPitchDeadzone"),
        // 0.7 (Quad Views 0026): the eye-tracking refinements, Far depth's strength and its key. Far depth on/off waits. The
        // names of this and the other switches' keys on OFXR's panel (PanelKeyNames) stay the old ones until the next launch.
        Q("quadSaccadeLead"), Q("quadSaccadeTail"), Q("quadGazeStabilize"), Q("quadLostGazeEase"), Q("farDepthPreset"), Q("farDepthToggleKey"),
        // 0.7 (Quad Views 0035-0037): how the focus area follows a jump of the eyes and meets the periphery.
        Q("quadHideFocusEdge"), Q("quadGazeGlideMs"), Q("quadFocusFadeIn"), Q("quadKeepHistoryOnSaccade"), Q("quadBandMatch"), Q("quadBandMatchColor"),
        // 0.7: OFXR's headset panel. The FPS counter and the panel's corner are re-read with the panel (every 250 ms), the
        // VRAM counter by the live ini watcher (OFXR 0095). Not the panel's key (an environment variable read at launch)
        // or the smooth cursor (its pipelines and images are made before the first generated frame).
        H("showOverlay"), H("headsetPanelPosition"), H("diagnosticVram"),
        // R148: the flow quality preset is not here: OFXR re-initialises its NVIDIA flow for it (5.5 s), and DCS froze for
        // 6.8 s. Resolution and bidirectional flow cost a single frame of about 0.5 s.
        F("nvidiaFlowScale"), F("bidirectionalFlow"),
        // OFXR 0104 and 0123: the generated-frame quality options (set on each frame generator without a rebuild, no
        // hitch), taken by the same watcher; only where the installed OFXR has that live contract (FgQualityInstalled).
        F("frameGenSkyOcclusion"), F("frameGenHudGuard"), F("frameGenEdgeChoice"), F("frameGenMaskBand"),
        // HUD fix: the same watcher, with an OFXR that has it.
        F("frameGenHudFix"),
        // GitHub #68 (OFXR 0140, 0157): Generated frames between Auto, 2X and 3X. OFXR's quarter-second poll takes
        // triple_frame_gen and adaptive_frame_gen from the live watcher and switches (a manual switch, or adaptive control
        // turned on or off). Frame generation on or off, Only when needed and Stop generating are read at start.
        new("frameGenFactor", Kind.FgMode, FlowFile),
        // Fast head-turn compensation: OFXR reads its keys again while DCS runs, and Quad Views theirs. Without Quad Views' file the switch
        // is OFXR's alone, so it goes by that one.
        new("headTurnCompensation", Kind.Edges, FlowFile),
        N("neuralRendering"), N("neuralIntensity"), N("neuralLocalTone"), N("neuralLocalStructure"), N("neuralSkinStructure"), N("neuralStyle"), N("neuralModel"), N("neuralAutomaticMask"),
        N("neuralUiCorrection"), N("neuralColorStrength"), N("neuralTransferStrength"), N("neuralPaperWhiteScale"), N("neuralBrightnessMatch"), N("neuralDepth"),
        N("neuralMotionScaleX"), N("neuralMotionScaleY"),
        // 3D headphone audio: every [Audio] key and its in-flight key (binaural_config.h: all Live; a new HRTF set is loaded
        // on the module's control thread and crossfaded in). Turning it on or off live writes only [Audio] on a monitor; in
        // VR it also deploys or removes the pupil shift layer's head pose (PupilShift.ini [HeadPose], read when DCS starts
        // VR), which waits: the generic signature check in ControlService.ApplyLive finds that. A set imported since the
        // launch is a new file next to the module, so picking it waits too. binauralExcludeContexts (profile file only, no
        // interface field) is not in the table: an edit by hand waits for the next launch.
        A("binauralAudio"), A("binauralHrtf"), A("headCircumferenceCm"), A("binauralLateHeadTracking"), A("binauralNearField"), A("binauralMaxObjects"),
        A("binauralLevelTrimDb"), A("binauralCpuBudgetPercent"), A("binauralLogVoices"), A("audioToggleKey"),
        // Cockpit space (docs/COCKPIT_SPACE.md section 7): all three Live, crossfaded by the module; only with a payload
        // whose audio part has it (CockpitSpaceInstalled).
        A("cockpitSpace"), A("cockpitSpaceFamily"), A("cockpitSpaceCanopy"),
    ];
    /// <summary>The DLSS card's settings, live only with an engine payload that reads them (<see cref="DlssFixesInstalled"/>):
    /// an earlier one ignores [DLSS] EdgeRepair* or runs the effects and glass only with EdgeRepair, so the page must say
    /// they wait for the next launch.</summary>
    private static readonly HashSet<string> DlssFixFields = new(DlssParts.All.Select(part => part.Json).Append("dlssImprovements").Append("dlssEdgeRepairLight"), StringComparer.Ordinal);
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<string, (long Length, DateTime Written, bool Reads)> DlssFixCache = new(StringComparer.OrdinalIgnoreCase);
    private static readonly byte[] DlssFixMarker = System.Text.Encoding.Unicode.GetBytes("EdgeRepairLightMotion");
    /// <summary>The engine payload the applied profile installed reads the DLSS card's keys: [DLSS] EdgeRepairLightMotion, the
    /// newest of them (with it each part runs on its own), is in its key table (wide strings, as the module reads the ini).
    /// Cached by size and time.</summary>
    public static bool DlssFixesInstalled(TransactionJournal? journal)
    {
        if (journal?.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals("DcsQvCullPayload.dll", StringComparison.OrdinalIgnoreCase)) is not { } payload) return false;
        try
        {
            var info = new FileInfo(payload.Path);
            if (!info.Exists || info.Length > 256L * 1024 * 1024) return false;
            if (DlssFixCache.TryGetValue(info.FullName, out var c) && c.Length == info.Length && c.Written == info.LastWriteTimeUtc) return c.Reads;
            var reads = File.ReadAllBytes(info.FullName).AsSpan().IndexOf(DlssFixMarker) >= 0;
            DlssFixCache[info.FullName] = (info.Length, info.LastWriteTimeUtc, reads);
            return reads;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<string, (long Length, DateTime Written, bool Reads)> DlssOutsideCache = new(StringComparer.OrdinalIgnoreCase);
    /// <summary>The DLSS parts' own kill flag (worker.inc TickDlssParts, 0.7.4): a payload with it ticks the DLSS parts in
    /// its Perception-only mode too, outside the engine kill switch.</summary>
    private static readonly byte[] DlssOutsideMarker = System.Text.Encoding.Unicode.GetBytes("toggle_dlss.flag");
    /// <summary>The engine payload the applied profile installed runs the DLSS parts without Engine Optimizations (its
    /// Perception-only mode): the wide string of their kill flag, toggle_dlss.flag, is in it. Cached by size and time.</summary>
    public static bool DlssOutsideEngineInstalled(TransactionJournal? journal)
    {
        if (journal?.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals("DcsQvCullPayload.dll", StringComparison.OrdinalIgnoreCase)) is not { } payload) return false;
        try
        {
            var info = new FileInfo(payload.Path);
            if (!info.Exists || info.Length > 256L * 1024 * 1024) return false;
            if (DlssOutsideCache.TryGetValue(info.FullName, out var c) && c.Length == info.Length && c.Written == info.LastWriteTimeUtc) return c.Reads;
            var reads = File.ReadAllBytes(info.FullName).AsSpan().IndexOf(DlssOutsideMarker) >= 0;
            DlssOutsideCache[info.FullName] = (info.Length, info.LastWriteTimeUtc, reads);
            return reads;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }
    /// <summary>The Even lights settings, live only with a payload that reads them.</summary>
    private static readonly HashSet<string> EvenLightsFields = new(StringComparer.Ordinal) { "evenLightsCity", "evenLightsStars", "evenLightsSun" };
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<string, (long Length, DateTime Written, bool Reads)> EvenLightsCache = new(StringComparer.OrdinalIgnoreCase);
    private static readonly byte[] EvenLightsMarker = System.Text.Encoding.Unicode.GetBytes("LampLight");
    /// <summary>The engine payload the applied profile installed reads the Even lights keys: [Views] LampLight is in its key
    /// table (wide strings). An earlier one ignores them, so the settings wait for the next launch. Cached by size and time.</summary>
    public static bool EvenLightsInstalled(TransactionJournal? journal)
    {
        if (journal?.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals("DcsQvCullPayload.dll", StringComparison.OrdinalIgnoreCase)) is not { } payload) return false;
        try
        {
            var info = new FileInfo(payload.Path);
            if (!info.Exists || info.Length > 256L * 1024 * 1024) return false;
            if (EvenLightsCache.TryGetValue(info.FullName, out var c) && c.Length == info.Length && c.Written == info.LastWriteTimeUtc) return c.Reads;
            var reads = File.ReadAllBytes(info.FullName).AsSpan().IndexOf(EvenLightsMarker) >= 0;
            EvenLightsCache[info.FullName] = (info.Length, info.LastWriteTimeUtc, reads);
            return reads;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }
    /// <summary>The flat-packing contract an engine payload carries (vb_spread.h kFlatContract): this text, then its number
    /// in ASCII digits. A payload with it takes [D3D] BillboardPack=272 (K16 also in the flat shadow pass); one before it
    /// (0.7.4, the first 0.7.5 trials) refuses 272 whole and packs nothing, the G-buffer trees included.</summary>
    public const string FlatPackMarker = "DCSC-BBPK-FLAT/";
    private static readonly byte[] FlatPackBytes = System.Text.Encoding.ASCII.GetBytes(FlatPackMarker);
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<string, (long Length, DateTime Written, bool Reads)> FlatPackCache = new(StringComparer.OrdinalIgnoreCase);
    /// <summary>The engine payload the applied profile installed takes BillboardPack=272 (<see cref="FlatPackMarker"/> with
    /// a number from 1 up). Cached by size and time.</summary>
    public static bool FlatPackInstalled(TransactionJournal? journal)
    {
        if (journal?.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals("DcsQvCullPayload.dll", StringComparison.OrdinalIgnoreCase)) is not { } payload) return false;
        try
        {
            var info = new FileInfo(payload.Path);
            if (!info.Exists || info.Length > 256L * 1024 * 1024) return false;
            if (FlatPackCache.TryGetValue(info.FullName, out var c) && c.Length == info.Length && c.Written == info.LastWriteTimeUtc) return c.Reads;
            ReadOnlySpan<byte> bytes = File.ReadAllBytes(info.FullName);
            var reads = false;
            for (int at; !reads && (at = bytes.IndexOf(FlatPackBytes)) >= 0; bytes = bytes[(at + 1)..])
            {
                var rest = bytes[(at + FlatPackBytes.Length)..];
                reads = rest.Length > 0 && rest[0] is >= (byte)'1' and <= (byte)'9';
            }
            FlatPackCache[info.FullName] = (info.Length, info.LastWriteTimeUtc, reads);
            return reads;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }
    /// <summary>The engine ini text for the installed payload (REVIEW_R10 #7): to a payload without flat packing
    /// (<see cref="FlatPackInstalled"/>) a live write sends [D3D] BillboardPack=16 where the profile writes 272, so the
    /// trees stay packed in the G-buffer passes (272 there would turn all packing off until DCS restarts). Launch DCS
    /// installs the payload with it, so only a live write to a DCS started by an earlier app version needs this.</summary>
    public static string EngineIniForPayload(string text, bool flatPack) =>
        flatPack || !IniFile.Parse(text).TryGetValue("D3D.BillboardPack", out var pack) || pack != "272" ? text
            : IniFile.SetValues(text, new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) { ["D3D.BillboardPack"] = "16" });

    /// <summary>The cockpit space settings, live only with a payload that reads them.</summary>
    private static readonly HashSet<string> CockpitSpaceFields = new(StringComparer.Ordinal) { "cockpitSpace", "cockpitSpaceFamily", "cockpitSpaceCanopy" };
    /// <summary>The engine payload the applied profile installed reads [Audio] CockpitSpace* (<see cref="Binaural.PayloadHasCockpitSpace"/>).</summary>
    public static bool CockpitSpaceInstalled(TransactionJournal? journal) =>
        journal?.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals("DcsQvCullPayload.dll", StringComparison.OrdinalIgnoreCase)) is { } payload && Binaural.PayloadHasCockpitSpace(payload.Path);

    private static readonly Dictionary<string, Field> ByName = Fields.ToDictionary(f => f.Name, StringComparer.Ordinal);
    public static Field? Find(string name) => ByName.GetValueOrDefault(name);

    /// <summary>The settings live only with components installed by a 0.7 app (<see cref="Current07"/>).</summary>
    public static IReadOnlySet<string> Live07 { get; } = new HashSet<string>(StringComparer.Ordinal)
    {
        "quadSaccadeLead", "quadSaccadeTail", "quadGazeStabilize", "quadLostGazeEase", "farDepthPreset", "farDepthToggleKey",
        "quadHideFocusEdge", "quadGazeGlideMs", "quadFocusFadeIn", "quadKeepHistoryOnSaccade", "quadBandMatch", "quadBandMatchColor",
        "showOverlay", "headsetPanelPosition", "diagnosticVram",
    };

    /// <summary>The applied profile was installed by an app whose bundled components reload their files in flight (the
    /// journal records the app version since <see cref="ReloadVersion"/>; older journals have none).</summary>
    public static bool Current(TransactionJournal? journal) => InstalledSince(journal, ReloadVersion);
    /// <summary>The applied profile was installed by an app whose Quad Views and OFXR also reload <see cref="Live07"/>.</summary>
    public static bool Current07(TransactionJournal? journal) => InstalledSince(journal, Reload07Version);
    /// <summary>The engine payload the applied profile installed has the audio part (<see cref="Binaural.PayloadHasAudio"/>):
    /// only then does a live [Audio] write reach a module that reads it.</summary>
    public static bool AudioInstalled(TransactionJournal? journal) =>
        journal?.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals("DcsQvCullPayload.dll", StringComparison.OrdinalIgnoreCase)) is { } payload && Binaural.PayloadHasAudio(payload.Path);
    /// <summary>The names of the personal HRTF sets the applied profile installed (Scripts\DcsQvCull\hrtf\&lt;name&gt;.dcshrtf).</summary>
    public static IReadOnlySet<string> InstalledHrtfSets(TransactionJournal? journal) =>
        (journal?.Entries ?? []).Where(e => e.Path.EndsWith(Binaural.HrtfExtension, StringComparison.OrdinalIgnoreCase)
                && string.Equals(Path.GetFileName(Path.GetDirectoryName(e.Path)), Binaural.HrtfFolder, StringComparison.OrdinalIgnoreCase))
            .Select(e => Path.GetFileNameWithoutExtension(e.Path)).ToHashSet(StringComparer.OrdinalIgnoreCase);
    /// <summary>The settings OFXR 0104 and 0123 take in live (<see cref="FgQualityInstalled"/>).</summary>
    public static IReadOnlySet<string> FgQualityFields { get; } = new HashSet<string>(StringComparer.Ordinal)
    {
        "frameGenSkyOcclusion", "frameGenHudGuard", "frameGenEdgeChoice", "frameGenMaskBand",
    };
    /// <summary>The OFXR layer the applied profile installed takes the generated-frame quality keys
    /// in live with the contract this app writes them for (<see cref="OfxrReadsFgQuality"/>). Not a version check: this app
    /// version can be the one that installed an OFXR without them (0.7.0), whose live watcher would ignore them.</summary>
    public static bool FgQualityInstalled(TransactionJournal? journal) =>
        journal?.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals(OfxrLayerFile, StringComparison.OrdinalIgnoreCase)) is { } layer && OfxrReadsFgQuality(layer.Path);
    public const string OfxrLayerFile = "XR_APILAYER_XRFrameBridge_diagnostic.dll";
    /// <summary>The export OFXR 0157 adds (src/common/embedded_control.cpp, private, for its tests), present in every
    /// layer built with it: its name in the export table means the quarter-second frame-multiplier poll reads
    /// triple_frame_gen and adaptive_frame_gen from the live watcher, and with 0140 below it a read that finds no
    /// [ofxr] section is skipped instead of being taken as "2X, adaptive off".</summary>
    public const string FgModeMarker = "OFXR_FrameMultiplierPollV1";
    private static readonly byte[] FgModeBytes = System.Text.Encoding.ASCII.GetBytes(FgModeMarker);
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<string, (long Length, DateTime Written, bool Has)> FgModeCache = new(StringComparer.OrdinalIgnoreCase);
    /// <summary>The OFXR layer the applied profile installed switches between Auto, 2X and 3X from a live write
    /// (<see cref="FgModeMarker"/> in its bytes). Cached by size and time.</summary>
    public static bool FgModeInstalled(TransactionJournal? journal) => LayerHas(journal, OfxrLayerFile, FgModeBytes, FgModeCache);
    /// <summary>The export OFXR 0228 adds (src/common/embedded_control.cpp, GitHub #68): the layer takes `[ofxr]
    /// native_frame_gen` live (Native: generation paused) and reads the frame generation key.</summary>
    public const string FgNativeMarker = "OFXR_FgModeV1";
    private static readonly byte[] FgNativeBytes = System.Text.Encoding.ASCII.GetBytes(FgNativeMarker);
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<string, (long Length, DateTime Written, bool Has)> FgNativeCache = new(StringComparer.OrdinalIgnoreCase);
    /// <summary>The installed OFXR layer pauses and resumes for Native live (<see cref="FgNativeMarker"/>).</summary>
    public static bool FgNativeInstalled(TransactionJournal? journal) => LayerHas(journal, OfxrLayerFile, FgNativeBytes, FgNativeCache);
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<string, (long Length, DateTime Written, bool Has)> HeadFocusCache = new(StringComparer.OrdinalIgnoreCase);
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<string, (long Length, DateTime Written, bool Has)> NeuralModelCache = new(StringComparer.OrdinalIgnoreCase);
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<string, (long Length, DateTime Written, bool Has)> NeuralReloadCache = new(StringComparer.OrdinalIgnoreCase);
    /// <summary>The installed Cheeky runtime reads its INI again while DCS runs: DCS Control's own build, by the start of its
    /// log line. The release's, which profiles without Quad Views had up to 0.8.1, reads it only at start.</summary>
    public static bool NeuralReloads(TransactionJournal? journal) => LayerHas(journal, "CheekyFoveatedDLSSRuntime.dll", "DCS Control live reload"u8, NeuralReloadCache);
    /// <summary>The installed Cheeky runtime takes the DLSS 5 model (NrPreset) while DCS runs. An earlier one reads it only
    /// at start; NrGameExposure is the key that came with it.</summary>
    public static bool NeuralModelInstalled(TransactionJournal? journal) => LayerHas(journal, "CheekyFoveatedDLSSRuntime.dll", "NrGameExposure"u8, NeuralModelCache);
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<string, (long Length, DateTime Written, bool Has)> NeuralSwitchCache = new(StringComparer.OrdinalIgnoreCase);
    /// <summary>DLSS 5 can be turned on and off while DCS runs: it was loaded with DCS, on or off, by a Cheeky runtime that
    /// takes NrEnabled and CenterPreset live (by its log line).</summary>
    public static bool NeuralSwitches(VrProfile applied, TransactionJournal journal) => applied.ForLaunch().LoadsNeural && Reloads(NeuralFile, applied, journal)
        && LayerHas(journal, "CheekyFoveatedDLSSRuntime.dll", "DCS Control turned DLSS 5"u8, NeuralSwitchCache);
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<string, (long Length, DateTime Written, bool Has)> EdgeLeadCache = new(StringComparer.OrdinalIgnoreCase);
    /// <summary>The installed OFXR layer has Fast head-turn compensation: the name of its key is in it (docs/EDGE_LEAD.md).</summary>
    public static bool EdgeLeadInstalled(TransactionJournal? journal) => LayerHas(journal, OfxrLayerFile, System.Runtime.InteropServices.MemoryMarshal.AsBytes("edge_lead".AsSpan()), EdgeLeadCache);
    /// <summary>The export by which an OFXR layer says that it takes `[ofxr] hud_fix` live.</summary>
    public const string HudFixMarker = "DCSC-OFXR-HUD-FIX/1";
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<string, (long Length, DateTime Written, bool Has)> HudFixCache = new(StringComparer.OrdinalIgnoreCase);
    /// <summary>The installed OFXR layer turns HUD fix on and off live (<see cref="HudFixMarker"/>).</summary>
    public static bool HudFixInstalled(TransactionJournal? journal) => LayerHas(journal, OfxrLayerFile, "DCSC-OFXR-HUD-FIX/1"u8, HudFixCache);
    private static bool LayerHas(TransactionJournal? journal, string file, ReadOnlySpan<byte> marker, System.Collections.Concurrent.ConcurrentDictionary<string, (long Length, DateTime Written, bool Has)> cache)
    {
        if (journal?.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals(file, StringComparison.OrdinalIgnoreCase)) is not { } layer) return false;
        try
        {
            var info = new FileInfo(layer.Path);
            if (!info.Exists || info.Length > 256L * 1024 * 1024) return false;
            if (cache.TryGetValue(info.FullName, out var cached) && cached.Length == info.Length && cached.Written == info.LastWriteTimeUtc) return cached.Has;
            var has = File.ReadAllBytes(info.FullName).AsSpan().IndexOf(marker) >= 0;
            cache[info.FullName] = (info.Length, info.LastWriteTimeUtc, has);
            return has;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }
    /// <summary>A session OFXR started from <paramref name="launch"/> can change its generated-frame mode: NVIDIA frame
    /// generation in the headset, and a synthetic ring with the two slots 3X needs, which OFXR reserves at start with
    /// Auto, at 3X or with the Smoothness buffer (openxr_layer.cpp: two_slot_synthetic_ring, triple_switchable). A
    /// session started at a fixed 2X without the buffer holds its multiplier, and a change waits for the next start.</summary>
    public static bool FgModeSwitchable(VrProfile launch) =>
        launch.FrameGen == FrameGeneration.Nvidia && !launch.Desktop
        && (launch.FrameGenFactor != 2 || launch.FrameGenDeepPipeline);
    /// <summary>The named event a running OFXR session holds while it cannot change its multiplier
    /// (src/common/implicit_layer.cpp, FixedFrameMultiplierMarker): a session started without the two-slot ring, and one
    /// that gave the ring up while running (openxr_layer.cpp, fall_back_to_shallow_pipeline: the runtime refused the
    /// images of the buffer or of 3X). The tests name an event of their own.</summary>
    public static string FgMultiplierHeldEvent { get; set; } = @"Local\OFXRBridgeFixedFrameMultiplier";
    /// <summary>A running session holds its multiplier (<see cref="FgMultiplierHeldEvent"/> exists): it takes no mode
    /// written live, whatever it started with, so the mode waits for the next launch like any start-only setting. What
    /// <see cref="FgModeSwitchable"/> cannot know from the profile: the ring lost at run time. False when no session
    /// holds the event (DCS not running included) or it cannot be asked.</summary>
    public static bool FgMultiplierHeld()
    {
        try
        {
            if (!EventWaitHandle.TryOpenExisting(FgMultiplierHeldEvent, out var held)) return false;
            held.Dispose();
            return true;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException) { return false; }
    }
    /// <summary>The live contract marker an OFXR layer carries (fork patch 0123, src/common/embedded_control.cpp,
    /// <c>OFXR_LiveFgContract</c>): this text, then the contract's number in ASCII digits. 2 (0123): the quality keys are
    /// set on each frame generator without a rebuild and no unused swapchain is armed by the change. A layer without it
    /// (0104 only, of the 0.7.1 development builds, or 0.7.0 without the keys) does not count. A later contract raises the number and
    /// keeps the text; any number from <see cref="FgLiveContract"/> up counts.</summary>
    public const string FgLiveContractMarker = "DCSC-OFXR-LIVE-FG/";
    public const int FgLiveContract = 2;
    private static readonly byte[] FgLiveContractBytes = System.Text.Encoding.ASCII.GetBytes(FgLiveContractMarker);
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<string, (long Length, DateTime Written, bool Has)> OfxrCache = new(StringComparer.OrdinalIgnoreCase);
    /// <summary>The OFXR layer at <paramref name="layerPath"/> carries the live contract marker with a number from
    /// <see cref="FgLiveContract"/> up (<see cref="FgLiveContractMarker"/>). Cached by size and time: the interface asks on
    /// every state refresh.</summary>
    public static bool OfxrReadsFgQuality(string? layerPath)
    {
        if (layerPath is null) return false;
        try
        {
            var info = new FileInfo(layerPath);
            if (!info.Exists || info.Length > 256L * 1024 * 1024) return false;
            if (OfxrCache.TryGetValue(info.FullName, out var cached) && cached.Length == info.Length && cached.Written == info.LastWriteTimeUtc) return cached.Has;
            var bytes = File.ReadAllBytes(info.FullName);
            var has = HasLiveContract(bytes);
            OfxrCache[info.FullName] = (info.Length, info.LastWriteTimeUtc, has);
            return has;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }
    /// <summary>Whether <paramref name="bytes"/> hold <see cref="FgLiveContractMarker"/> followed by a number from
    /// <see cref="FgLiveContract"/> up (every occurrence is looked at).</summary>
    public static bool HasLiveContract(ReadOnlySpan<byte> bytes)
    {
        for (int at; (at = bytes.IndexOf(FgLiveContractBytes)) >= 0; bytes = bytes[(at + 1)..])
        {
            var rest = bytes[(at + FgLiveContractBytes.Length)..];
            int digits = 0, value = 0;
            while (digits < rest.Length && digits < 6 && rest[digits] is >= (byte)'0' and <= (byte)'9') value = value * 10 + (rest[digits++] - '0');
            if (digits > 0 && value >= FgLiveContract) return true;
        }
        return false;
    }
    private static bool InstalledSince(TransactionJournal? journal, string version) =>
        ReleaseVersion.Parse(journal?.AppVersion) is { } installed && installed.CompareTo(ReleaseVersion.Parse(version)) >= 0;

    /// <summary>The component behind <paramref name="file"/> re-reads it in a DCS started from <paramref name="applied"/>:
    /// always for phase 1; Quad Views, OFXR and Cheeky only when installed by a current app (<see cref="Current"/>); Cheeky
    /// only in the build that does it (<see cref="NeuralReloads"/>); OFXR
    /// when DCS started with NVIDIA frame generation (its flow keys), or, installed by a 0.7 app, whenever it runs (its
    /// headset panel keys and Fast head-turn compensation; <see cref="IsLiveKey"/> then takes the flow keys only with NVIDIA frame generation).</summary>
    public static bool Reloads(string file, VrProfile applied, TransactionJournal journal)
    {
        if (file.Equals(EngineFile, StringComparison.OrdinalIgnoreCase) || file.Equals(PupilFile, StringComparison.OrdinalIgnoreCase)) return true;
        if (!Current(journal)) return false;
        if (file.Equals(NeuralFile, StringComparison.OrdinalIgnoreCase)) return NeuralReloads(journal);
        if (!file.Equals(FlowFile, StringComparison.OrdinalIgnoreCase)) return true;
        var launch = applied.ForLaunch();
        return launch.FrameGen == FrameGeneration.Nvidia || Current07(journal) && (launch.UsesHeadsetPanel || launch.UsesHeadTurnCompensation);
    }

    /// <summary>The live settings for the applied profile: their components were installed with it (so they run in a DCS
    /// started from it) and reload their files, engine parts only with Engine Optimizations on, the image effects only in
    /// VR. Diagnostic hooks only while the applied profile has them off (turning them off waits for the next launch), Leave
    /// out tiny terrain triangles only while it has them on (turning it on waits). A switch that also adds or removes
    /// something DCS or a layer takes only at start waits with it (<see cref="AtStart"/>).
    /// <paramref name="dcsSettings"/>: DCS's own settings now (options.lua), for its eye distance and speaker layout.</summary>
    public static IReadOnlyList<string> AvailableFields(VrProfile? applied, TransactionJournal? journal, IReadOnlyDictionary<string, string>? dcsSettings = null)
    {
        if (applied is null || journal is null) return [];
        var launch = applied.ForLaunch();
        var installed = journal.Entries.Select(e => Path.GetFileName(e.Path)).ToHashSet(StringComparer.OrdinalIgnoreCase);
        var current07 = Current07(journal);
        var headFocus = current07 && launch.SupportsHeadFocus && installed.Contains("DcsQvCull.lua") &&
            LayerHas(journal, "XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "dcsvr_head_focus"u8, HeadFocusCache);
        var audio = AudioInstalled(journal);
        var cockpitSpace = audio && CockpitSpaceInstalled(journal);
        var fgQuality = FgQualityInstalled(journal);
        var dlssFixes = DlssFixesInstalled(journal);
        var fgMode = FgModeInstalled(journal) && FgModeSwitchable(launch) && !FgMultiplierHeld();
        var edges = !launch.Desktop && EdgeLeadInstalled(journal);
        var neuralSwitch = NeuralSwitches(applied, journal);
        // What the launch changed in options.lua, or would have to: a switch that needs the other value waits.
        bool Wrote(string setting) => journal.Entries.Any(e => e.LuaChanges?.Any(c => c.Path == setting) == true);
        var customIpd = Wrote("VR.custom_IPD_enable") || dcsSettings?.GetValueOrDefault("VR.custom_IPD_enable")?.Trim() == "true";
        var layout = Wrote("sound.main_layout") || dcsSettings is not null
            && !(dcsSettings.TryGetValue("sound.main_layout", out var speakers) && Binaural.LayoutValue(speakers).Equals(Binaural.StereoLayout, StringComparison.OrdinalIgnoreCase));
        var atStart = AtStart(launch, customIpd, layout);
        bool Waits(string name) => Switched(applied, name) is { } other && AtStart(other.ForLaunch(), customIpd, layout) != atStart;
        // What the headset and the focus allow at all: without a gaze for them these settings do nothing, live or not.
        var depthRuns = (launch with { DepthBoost = true }).UsesDepthBoost;
        return [.. Fields.Where(f => f.In.All(file => installed.Contains(file) && Reloads(file, applied, journal)) && (current07 || !Live07.Contains(f.Name))
            && (launch.UsesLayerGaze || !(f.Name.StartsWith("pupilShift", StringComparison.Ordinal) || f.Name.StartsWith("gazeDof", StringComparison.Ordinal) || f.Name == "gVisionUseGaze"))
            && (depthRuns || !(f.Name.StartsWith("depthBoost", StringComparison.Ordinal) || f.Name == "ownAircraftTrueDepth"))
            // Set here: the layer has it while it moves the eyes; otherwise it is DCS's own setting.
            && (f.Name != "eyeDistanceMm" || launch.UsesLayerEyeDistance)
            // With DLSS 5 on the focus area the focus preset is Cheeky's, which an earlier one reads only at start.
            && (f.Name != "focusDlssPreset" || !launch.UsesQuadFocus || neuralSwitch)
            && f.Kind switch
        {
            Kind.Audio => audio && (f.Name != "binauralAudio" || !launch.UsesCpuOptSoundCull)
                && (cockpitSpace || !CockpitSpaceFields.Contains(f.Name)),
            Kind.Engine => launch.EngineOptimizations && (f.Name != "engineDiagnosticHooks" || Current(journal) && !launch.EngineDiagnosticHooks)
                && (f.Name != "engineComputeCull" || launch.UsesComputeCull),
            // The DLSS page: with Engine Optimizations as before, without them only with a payload that ticks the DLSS parts
            // in its Perception-only mode (0.7.4); in VR or on a monitor.
            Kind.Dlss => (launch.EngineOptimizations || DlssOutsideEngineInstalled(journal)) && (dlssFixes || !DlssFixFields.Contains(f.Name)),
            Kind.Visual => !launch.Desktop && (!EvenLightsFields.Contains(f.Name) || EvenLightsInstalled(journal)),
            // With foveated frame generation, bidirectional flow also picks how the strip a fast eye move uncovers is
            // filled (foveated_uncovered_fill), which OFXR reads at start: the whole file waits.
            // The quality options only with an OFXR that reads them.
            Kind.Flow => launch.FrameGen == FrameGeneration.Nvidia && (f.Name != "bidirectionalFlow" || !launch.UsesFoveatedFrameGen) && (fgQuality || !FgQualityFields.Contains(f.Name))
                && (f.Name != "frameGenHudFix" || launch.HudFixCan && HudFixInstalled(journal)),
            Kind.Panel => launch.UsesHeadsetPanel,
            // Generated frames: only where OFXR switches live (FgModeSwitchable, FgModeInstalled). Whether a change goes
            // live also depends on DCS's frame limit, read at start (ControlService.ApplyLive): a tag, not a promise.
            Kind.FgMode => fgMode,
            Kind.Edges => edges,
            Kind.Quad when f.Name.StartsWith("quadHead", StringComparison.Ordinal) => headFocus,
            Kind.Neural => f.Name switch { "neuralModel" => NeuralModelInstalled(journal), "neuralRendering" => neuralSwitch, _ => true },
            // With Soft focus edge on, Hide the focus edge also switches dcsvr_edge_match, which Quad Views reads at start.
            Kind.Quad => f.Name != "quadHideFocusEdge" || !launch.QuadEdgeMatch,
            _ => true
        // A live change of the head focus plans with the module as DCS started with it (ControlService.ApplyLive): it never waits for that.
        }).Select(f => f.Name).Where(name => name == "quadHeadFocus" || !Waits(name))];
    }

    /// <summary>The settings of <see cref="AvailableFields"/> of which a part comes only with the next DCS start: the soft
    /// edge of Fast head-turn compensation, where DCS started without it.</summary>
    public static IReadOnlyList<string> PartlyFields(VrProfile? applied) =>
        applied?.ForLaunch() is { UsesHeadTurnCompensation: false } launch && (launch with { HeadTurnCompensation = true }).UsesEdgeRim ? ["headTurnCompensation"] : [];

    /// <summary>What DCS and the layers take from a profile only when DCS starts and a live switch can change: which parts are
    /// installed at all, the pupil shift layer's keys read once (<see cref="ConfigurationWriters.LayerInstanceKeys"/>, the
    /// presets, the head pose), the CPU module, and DCS's own eye distance and speaker layout.</summary>
    private readonly record struct StartState(bool Layer, bool Module, bool Presets, bool HeadPose, bool GazeOff, bool FixedFocus, bool LayerIpd, bool CpuModule, bool FewerSounds, bool Layout);
    private static StartState AtStart(VrProfile launch, bool customIpd, bool layout)
    {
        var (gazeOff, fixedFocus) = ConfigurationWriters.LayerInstanceKeys(launch);
        return new(launch.UsesPerceptionLayer, launch.UsesEngineModule, launch.UsesDlssViewPresets, launch.UsesHeadPosePublish, gazeOff && !GazeFromQuadViews(launch), fixedFocus,
            launch.UsesLayerEyeDistance && (launch.EyeDistance == EyeDistanceSource.Manual || launch.EyeDistance == EyeDistanceSource.DcsCustom && customIpd),
            launch.UsesCpuOpt, launch.UsesCpuOptSoundCull, launch.UsesBinauralAudio && layout);
    }
    private static readonly Dictionary<string, System.Reflection.PropertyInfo> Properties = Fields.ToDictionary(f => f.Name, f => typeof(VrProfile).GetProperty(char.ToUpperInvariant(f.Name[0]) + f.Name[1..])!, StringComparer.Ordinal);
    /// <summary>The profile with this setting switched the other way: a switch, a preset that is off, or a color mode that is
    /// off. Null for a value (and for a preset or color mode that is on, which takes another value live).</summary>
    private static VrProfile? Switched(VrProfile profile, string name)
    {
        object? other = Properties[name].GetValue(profile) switch
        {
            bool on => !on,
            PeripheryDlssPreset.Off => PeripheryDlssPreset.K,
            ColorMode.Off => ColorMode.Fix,
            int preset when preset == 0 && name == "focusDlssPreset" => 11,
            _ => null
        };
        if (other is null) return null;
        var copy = profile with { };
        Properties[name].SetValue(copy, other);
        return copy;
    }

    /// <summary>launch.json's names of the in-flight keys on OFXR's headset panel: labels only. The parts take a new key from
    /// their own files at once, and a part turned on or off changes its label with it, so these never hold a live setting
    /// back; the panel has the new names from the next launch.</summary>
    internal static readonly string[] PanelKeyNames = ["DCSVR_ENGINE_HOTKEY", "DCSVR_PUPIL_HOTKEY", "DCSVR_DEPTH_HOTKEY", "DCSVR_FARDEPTH_HOTKEY"];

    // DcsQvCull.ini keys the module applies within a second (main/config_load.inc); a section ending in ".*" takes every key.
    // DLSS improvements' parts ([DLSS] EdgeRepair* and ForceAutoExposure, DlssParts.All) are added below: the module takes
    // them within a second (ForceAutoExposure is a DLSS creation flag, so DCS uses it from the next mission load).
    private static readonly HashSet<string> EngineKeys = WithDlssParts(new(StringComparer.OrdinalIgnoreCase)
    {
        "General.Beeps", "Timing.ShaderTimeCache", "Timing.TaskQueueClock", "Timing.CacheUs", "Hotkeys.Toggle",
        "Scene.PartitionBoost", "Scene.CostWeights", "D3D.SplitFilter", "Shadows.CascadeCache",
        "Model.AllocSlabs", "Model.PlainTriangleCounter", "Model.FrameHeapSlabs", "Model.BigModelPages", "Model.ShadowInstancing", "Model.ShadowBatching",
        "Model.ShadowPlanAsync", "Model.ShadowTextureSkip", "Model.ShadowRecorder", "Model.GBufferRecorder", "Model.SrvTailTrim",
        "Texture.StreamDedupe", "Effects.SkipSameConstantBuffer", "Prefetch.Mode",
        "Color.StarSize", "Views.LampLight", "Views.SunGlare",  // Even lights
        "Color.Mode", "Color.PanelGamut", "Color.ModeKey", "ColorFix.*", "ColorEnhanced.*", "VrFx.*",
        "Perception.FixationDepth", "Perception.CockpitTrueIpd", "Perception.CockpitTrueIpdOwnship", "Perception.CockpitTrueIpdOwnshipOneRead", "Perception.AltitudeExport",
        "DLSS.ReleaseIdleSets", "DLSS.PeripheryPreset", "DLSS.FocusPreset", "DLSS.DcsPixelDensity", "Dev.PayloadPath", "Dev.IniPath",
        // 0.7: water no-submit (hot reload), early shaders (worker tick). [Views] ThreeViews is parked: the app no longer writes it.
        "Water.SkipHiddenWater", "D3D.EarlyShaders",
        // Small exact levers, second round: the worker applies them within a second (main/worker.inc Apply2, ApplyR90Config).
        "D3D.PassInfoCache", "Color.CheckBoundCache", "Log.Census",
        // [D3D] ChainFast / ShaderFast: re-applied by the worker every second (worker.inc). Off takes effect at once. On: kinds
        // DCS creates afterwards are taken at creation, the ones it made earlier by the bind-time identification, which counts
        // only flight time (180 s) and, once ended with kinds missing, opens again at the next mission load (regfix 82c5345).
        // So live, and the interface says the full gain can take a few minutes of flight.
        "D3D.ChainFast", "D3D.ShaderFast",
        // [D3D] BillboardVbSpread (Faster distant trees): applied by the worker within a second; off puts DCS's own vertex
        // buffers back at the next draw.
        "D3D.BillboardVbSpread",
        // [D3D] BillboardPrefilterCache (written with Faster distant trees): the worker swaps the size cache's table
        // within a second (vb_spread.h, R2).
        "D3D.BillboardPrefilterCache",
        // [D3D] BillboardPack (Packed distant trees): the same worker tick; off puts DCS's own tree draws back at the next
        // draw; on reads DCS's shader cache off the render thread first if it was not read yet (a few hundred ms).
        "D3D.BillboardPack",
        // [D3D] BillboardPinAtCreation and TreesByLimit (written with Packed distant trees): the rule follows the key within a
        // second; the pin acts on the buffers DCS creates from then on, and the rule waits until every one is pinned.
        "D3D.BillboardPinAtCreation", "D3D.TreesByLimit",
        // [D3D] TreeCull (Cull hidden distant trees, written with Packed distant trees): the module's diagnostics tick starts or stops
        // the cull within a second (diag.inc TreeTick); off puts DCS's lists back at the next draw.
        "D3D.TreeCull",
        // [D3D] EmptyItemSkip (Leave out empty terrain items): the module's worker starts it or takes its hooks out within a
        // second (empty_item_lever.h); on, it records for a few seconds before it leaves anything out. Its two modes with it.
        "D3D.EmptyItemSkip", "D3D.EmptyItemSkipView", "D3D.EmptyItemSkipFlight",
        // [D3D] PayloadLean (written with Multi-threaded G-buffer) and CubeOverlap (with Faster terrain and shader paths):
        // the worker takes both within a second.
        "D3D.PayloadLean", "D3D.CubeOverlap",
        // [D3D] ComputeCull (Leave out tiny terrain triangles): off within a second; on only when DCS started with it (IsLiveKey).
        "D3D.ComputeCull",
        // [ChainFast] AsubGpuGrid (Faster object culling): applied by the worker within a second; off puts DCS's own grid
        // back at the next dispatch; on identifies the kernel at its next dispatches if it was not yet.
        "ChainFast.AsubGpuGrid",
        // 3D headphone audio (binaural_config.h: every key Live) and its in-flight key; only with an audio payload (audio).
        // [AudioTest] (the listening test, DcsVr.Cli audio-test): a live write that ends a test left on is live too.
        "Audio.*", "Hotkeys.AudioToggle", "AudioTest.*",
    });
    private static HashSet<string> WithDlssParts(HashSet<string> keys) { keys.UnionWith(DlssParts.All.Select(part => "DLSS." + part.IniKey)); keys.Add("DLSS.EdgeRepairLowLight"); return keys; }
    private static bool IsAudioKey(string key) => key.StartsWith("Audio.", StringComparison.OrdinalIgnoreCase) || key.StartsWith("AudioTest.", StringComparison.OrdinalIgnoreCase)
        || key.Equals("Hotkeys.AudioToggle", StringComparison.OrdinalIgnoreCase);
    // PupilShift.ini keys the layer re-reads (pupil_shift_layer.cpp:241-320). Not OpenXrEyeGaze, QuadViewsFixedFocus or [DlssPreset] (instance creation).
    private static readonly HashSet<string> PupilKeys = new(StringComparer.OrdinalIgnoreCase)
    {
        "PupilShift.Enabled", "PupilShift.Toggle", "PupilShift.EyeRadiusMm", "PupilShift.VirtualImageM", "PupilShift.MaxGazeDeg", "PupilShift.Ipd",
        "PupilShift.SimulateGaze", "PupilShift.SimulateGazeXDeg", "PupilShift.SimulateGazeYDeg", "PupilShift.PublishGaze", "DepthBoost.*",
    };
    // Quad Views' settings.cfg keys applied between two frames (native/quadviews/dcsvr_live.h), in any section. Exactly
    // these: any other key written live would also put the engine module's mirror of the file out of step.
    private static readonly HashSet<string> QuadKeys = new(StringComparer.OrdinalIgnoreCase)
    {
        "sharpen_focus_view", "smoothen_focus_view_edges", "dcsvr_sharpen_taper", "dcsvr_periphery_sharpen",
        "dcsvr_temporal", "dcsvr_temporal_tau_ms", "dcsvr_temporal_ramp_deg", "dcsvr_temporal_clip",
    };
    // Quad Views 0026 (0.7): the eye-tracking filter, Far depth's curve and key. The engine module's mirror reads none of them.
    private static readonly HashSet<string> Quad07Keys = new(StringComparer.OrdinalIgnoreCase)
    {
        "dcsvr_head_focus", "dcsvr_head_yaw_gain", "dcsvr_head_pitch_gain", "dcsvr_head_yaw_deadzone", "dcsvr_head_pitch_deadzone",
        "dcsvr_saccade_widening", "dcsvr_saccade_speed", "dcsvr_saccade_lead_ms", "dcsvr_saccade_max_extend", "dcsvr_saccade_hold_ms",
        "dcsvr_saccade_end_speed", "dcsvr_saccade_tail", "dcsvr_gaze_deadzone", "dcsvr_lost_ease_ms",
        "dcsvr_temporal_saccade_reset", "dcsvr_gaze_glide_ms", "dcsvr_focus_fade_in", "dcsvr_band_match", "dcsvr_band_match_color",
        "dcsvr_far_depth_preset", "dcsvr_far_depth_world_ipd", "dcsvr_far_depth_z0_m", "dcsvr_far_depth_gamma", "dcsvr_far_depth_toggle",
        "dcsvr_edge_rim",
    };
    // ofxr_bridge.ini keys of the headset panel (0.7): [overlay] position and panel_position, read with the panel every
    // 250 ms (openxr_fps_overlay.cpp); [ofxr] diag_vram, taken by the live ini watcher (OFXR 0095). Whenever OFXR runs.
    private static readonly HashSet<string> PanelKeys = new(StringComparer.OrdinalIgnoreCase)
    {
        "overlay.position", "overlay.panel_position", "ofxr.diag_vram",
        // Fast head-turn compensation: the look ahead, and the soft edge while DCS started with it (EdgeLead.InFlight writes them so, and
        // Quad Views' dcsvr_edge_rim). Only where the installed OFXR has the option (AvailableFields).
        "ofxr.edge_lead", "ofxr.edge_rim",
    };
    // ofxr_bridge.ini keys OFXR polls (patch 0066): the NVIDIA flow, rebuilt with a short hitch. Not nvidia_preset, which
    // OFXR also polls: a preset change re-initialises the flow (R148: 5.5 s, a 6.8 s freeze of DCS), so it waits for the
    // next launch. The occlusion choice follows the preset and bidirectional flow: live with a bidirectional change, and
    // waiting with the preset that changes it (the whole file waits then).
    private static readonly HashSet<string> FlowKeys = new(StringComparer.OrdinalIgnoreCase)
    {
        "ofxr.nvidia_input_scale", "ofxr.nvidia_bidirectional", "ofxr.nvidia_occlusion_aware",
    };
    // ofxr_bridge.ini keys of OFXR 0104 (the generated-frame quality options: shader bits, set_fg_quality, no rebuild),
    // followed by the same watcher with NVIDIA frame generation; only where the installed OFXR reads them (fgQuality,
    // FgQualityInstalled).
    private static readonly HashSet<string> FgQualityKeys = new(StringComparer.OrdinalIgnoreCase)
    {
        "ofxr.dcs_motion_sky_occlusion", "ofxr.dcs_motion_hud_guard", "ofxr.nvidia_edge_choice", "ofxr.dcs_motion_mask_band",
    };
    // HUD fix, a quality key too, with a marker of its own (HudFixInstalled).
    private const string HudFixKey = "ofxr.hud_fix";
    // ofxr_bridge.ini keys of the generated-frame mode (OFXR 0140, 0157: apply_live_frame_multiplier's quarter-second
    // poll, fed by the live watcher). adaptive_frame_gen turns adaptive control on (its controller started at the current
    // multiplier; adaptive cadence again if the session started with it) or off (a manual switch to triple_frame_gen's
    // 2X or 3X, adaptive cadence stopped). Only with fgMode (FgModeInstalled and FgModeSwitchable). Not adaptive_cadence
    // or cadence_preference: OFXR reads them at start (cadence_configured, cadence_preference).
    private static readonly HashSet<string> FgModeKeys = new(StringComparer.OrdinalIgnoreCase)
    {
        "ofxr.triple_frame_gen", "ofxr.adaptive_frame_gen",
        // Native (0228): generation paused while 1. A change to or from Native goes live only with an OFXR that has it
        // (FgNativeInstalled, ControlService.ApplyLive).
        "ofxr.native_frame_gen",
    };
    /// <summary>The keys of Only when needed and Stop generating (section-qualified), which OFXR reads when the session
    /// starts. While a fixed 2X or 3X is chosen live they mean nothing to OFXR (adaptive cadence runs only with adaptive
    /// control), so a live write keeps their installed values (ControlService.ApplyLive).</summary>
    public static IReadOnlyList<string> CadenceStartKeys { get; } = ["ofxr.adaptive_cadence", "ofxr.cadence_preference"];
    // CheekyFoveatedDLSS.ini keys Cheeky applies while it runs (native/cheeky/source/uevr/dcs_live_reload.hpp, dcs_live_keys). The first
    // nine without a hitch; the rest create a DLSS or DLSS-NR feature (a short hitch).
    private static readonly HashSet<string> NeuralKeys = new(StringComparer.OrdinalIgnoreCase)
    {
        "CheekyFoveatedDLSS.NrPaperWhiteScale", "CheekyFoveatedDLSS.NrHdrTransferStrength", "CheekyFoveatedDLSS.NrColorStrength",
        "CheekyFoveatedDLSS.NrBrightnessMatch",
        "CheekyFoveatedDLSS.NrRoundness", "CheekyFoveatedDLSS.NrTransitionWidth", "CheekyFoveatedDLSS.NrMotionScaleXMultiplier",
        "CheekyFoveatedDLSS.NrMotionScaleYMultiplier", "CheekyFoveatedDLSS.NrDepthConvention",
        "CheekyFoveatedDLSS.NrIntensity", "CheekyFoveatedDLSS.NrLocalToneStrength", "CheekyFoveatedDLSS.NrLocalStructureStrength",
        "CheekyFoveatedDLSS.NrSkinStructureStrength", "CheekyFoveatedDLSS.NrStyle", "CheekyFoveatedDLSS.NrPreset", "CheekyFoveatedDLSS.NrAutomaticMask", "CheekyFoveatedDLSS.NrUiCorrection",
        NeuralSwitchKey, CenterPresetKey,
    };

    /// <summary>True when the component applies this key (section-qualified, as <see cref="IniFile.Parse"/> names it) while
    /// DCS runs. <paramref name="value"/> is the new value (null: removed); <paramref name="atStart"/> what DCS started with
    /// (engine file); <paramref name="current"/> whether the profile was installed by a current app (<see cref="Current"/>):
    /// without it Quad Views, OFXR and Cheeky never reload, the Model allocator only switches off and Diagnostics waits.
    /// <paramref name="current07"/>: installed by a 0.7 app (<see cref="Current07"/>), for the 0.7 keys of Quad Views and
    /// OFXR's headset panel; <paramref name="nvidiaFlow"/>: DCS started with NVIDIA frame generation, for OFXR's flow keys.</summary>
    /// <paramref name="audio"/>: the installed engine payload has the audio part (<see cref="AudioInstalled"/>), for [Audio].
    /// <paramref name="hrtfSets"/>: the personal HRTF sets installed next to the module (<see cref="InstalledHrtfSets"/>);
    /// [Audio] Hrtf naming another one waits, since its file comes only with the next launch. Null: not checked.
    /// <paramref name="fgQuality"/>: the installed OFXR reads the quality keys (<see cref="FgQualityInstalled"/>).
    /// <paramref name="hudFix"/>: the installed OFXR has HUD fix (<see cref="HudFixInstalled"/>).
    /// <paramref name="fgMode"/>: the installed OFXR switches the generated-frame mode live and the session can switch
    /// (<see cref="FgModeInstalled"/>, <see cref="FgModeSwitchable"/>).
    /// [Audio] CockpitSpace* are written live to any audio payload: one without cockpit space ignores them, and its
    /// settings are then not available live (<see cref="AvailableFields"/>), so the page says they wait for the next launch.
    public static bool IsLiveKey(string file, string key, string? value, string? atStart, bool current = true, bool current07 = true, bool nvidiaFlow = true, bool audio = true, IReadOnlySet<string>? hrtfSets = null, bool audioOnLive = true, bool fgQuality = true, bool fgMode = true, bool hudFix = true)
    {
        if (file.Equals(EngineFile, StringComparison.OrdinalIgnoreCase) && IsAudioKey(key))
            return audio && !(key.Equals("Audio.Hrtf", StringComparison.OrdinalIgnoreCase) && hrtfSets is not null && value is not null
                && !value.Equals(Binaural.DefaultHrtf, StringComparison.OrdinalIgnoreCase) && !hrtfSets.Contains(value))
                // Turned on when DCS started with it off: live only when nothing it needs waits for the launch (audioOnLive:
                // no head pose to start in VR, DCS's speaker layout already Stereo). Back on after a live off is live.
                && !(key.Equals("Audio.Binaural", StringComparison.OrdinalIgnoreCase) && value == "1" && atStart != "1" && !audioOnLive);
        if (file.Equals(QuadFile, StringComparison.OrdinalIgnoreCase))
        {
            var name = key.Contains('.') ? key[(key.LastIndexOf('.') + 1)..] : key;
            return current && (QuadKeys.Contains(name) || current07 && Quad07Keys.Contains(name));
        }
        if (file.Equals(FlowFile, StringComparison.OrdinalIgnoreCase)) return current && (nvidiaFlow && (FlowKeys.Contains(key) || fgQuality && FgQualityKeys.Contains(key) || hudFix && key.Equals(HudFixKey, StringComparison.OrdinalIgnoreCase) || fgMode && FgModeKeys.Contains(key)) || current07 && PanelKeys.Contains(key));
        if (file.Equals(NeuralFile, StringComparison.OrdinalIgnoreCase)) return current && NeuralKeys.Contains(key);
        var engine = file.Equals(EngineFile, StringComparison.OrdinalIgnoreCase);
        var keys = engine ? EngineKeys : file.Equals(PupilFile, StringComparison.OrdinalIgnoreCase) ? PupilKeys : null;
        if (keys is null) return false;
        // R144: the measurement hooks install live when turned on; once in, they stay until DCS restarts, so off waits.
        if (engine && key.Equals("General.Diagnostics", StringComparison.OrdinalIgnoreCase)) return current && value == "1";
        var section = key.Contains('.') ? key[..key.IndexOf('.')] : "";
        if (!keys.Contains(key) && !keys.Contains(section + ".*")) return false;
        // The module must see DCS make its terrain shaders (compute_cull_lever.h RecordShaders), so it needs the key when DCS starts.
        if (engine && key.Equals("D3D.ComputeCull", StringComparison.OrdinalIgnoreCase)) return value is null or "0" || atStart == value;
        // Before R144 the allocator was installed only when DCS started: off worked live, on only when DCS started with it on.
        if (engine && !current && key.Equals("Model.AllocSlabs", StringComparison.OrdinalIgnoreCase)) return value is null or "0" || atStart == "1";
        return true;
    }

    /// <summary>Whether the component writes this file itself while it runs (Cheeky saves its INI): then only the owned
    /// values decide whether the file is still the one DCS Control installed, and a live write changes only the keys that
    /// change, in the file as it is now.</summary>
    public static bool SelfWritten(string file) => file.Equals(NeuralFile, StringComparison.OrdinalIgnoreCase);

    /// <summary>DLSS 5 on or off, and the focus preset of the DLSS it runs with (<see cref="NeuralSwitches"/>).</summary>
    public const string NeuralSwitchKey = "CheekyFoveatedDLSS.NrEnabled", CenterPresetKey = "CheekyFoveatedDLSS.CenterPreset";
    /// <summary>The model key: the only one of Cheeky's INI the profile writes just for a value of its own.</summary>
    public const string NeuralModelKey = "CheekyFoveatedDLSS.NrPreset";
    /// <summary>Set back to Faster in flight, the model is written as Cheeky's default (0): Cheeky keeps the running value
    /// of a key its file lacks. <paramref name="owned"/>: the values DCS Control owns in the file now.</summary>
    public static void KeepNeuralModel(IDictionary<string, string> wanted, IReadOnlyDictionary<string, string> owned)
    {
        if (owned.ContainsKey(NeuralModelKey) && !wanted.ContainsKey(NeuralModelKey)) wanted[NeuralModelKey] = "0";
    }
    /// <summary>The planned and the installed values of Cheeky's INI are the same; no model key and the default count alike.</summary>
    public static bool SameNeuralValues(IReadOnlyDictionary<string, string> wanted, IReadOnlyDictionary<string, string> installed)
    {
        static Dictionary<string, string> WithoutDefault(IReadOnlyDictionary<string, string> values) =>
            values.Where(p => !(p.Key.Equals(NeuralModelKey, StringComparison.OrdinalIgnoreCase) && p.Value == "0")).ToDictionary(StringComparer.OrdinalIgnoreCase);
        return IniFile.SameValues(WithoutDefault(wanted), WithoutDefault(installed));
    }

    /// <summary>How long after a live write to a self-written file it is read again (<see cref="SelfWritten"/>): Cheeky
    /// takes a changed file within about a second; a save of its own that raced the write would have dropped a value.</summary>
    public static readonly TimeSpan RecheckDelay = TimeSpan.FromSeconds(1.5);
}

/// <summary>A live write to a file its component also writes (Cheeky): the values DCS Control wrote, read again after
/// <see cref="LiveSettings.RecheckDelay"/> (<see cref="ControlService.RecheckLive"/>).</summary>
public sealed record LiveRecheck(string JournalId, string Path, IReadOnlyDictionary<string, string> Values);
/// <summary>A live write of one file (<see cref="OriginalsStore.UpdateInstalledLive(string, IReadOnlyList{LiveFileUpdate})"/>).
/// <paramref name="OwnedValues"/>: the file's component also writes it (Cheeky); these are the values DCS Control owns in it now.</summary>
public sealed record LiveFileUpdate(string Path, byte[] Content, string ExpectedSha256, IReadOnlyDictionary<string, string>? OwnedValues = null);
/// <summary>What a recheck found. Kept: the values are there (the record follows the file). Rewritten: a value was lost and
/// was written once more. Lost: lost again, left to the next launch. Superseded: a newer write or apply since.</summary>
public enum LiveRecheckOutcome { Kept, Rewritten, Lost, Superseded }

/// <summary>What a live apply did. <paramref name="Applied"/>: profile properties (camelCase) whose draft value is in effect
/// in the running DCS and differs from the applied profile.json or from what was in effect before (a live setting set
/// back). <paramref name="Waiting"/>: those whose draft value is not in effect now (its file or key waits, a one-way key
/// held back, a setting read at launch), counted against what is installed, not against profile.json.
/// <paramref name="Written"/> the files written now; <paramref name="Rechecks"/> the writes to self-written files to read
/// again shortly (<see cref="ControlService.RecheckLive"/>).</summary>
/// <summary><paramref name="Held"/>: the live settings of <paramref name="Waiting"/> held back only while the engine module
/// runs Canopy frame and aircraft trails (the Fine-tune options): they apply live once it is off.</summary>
public sealed record LiveApplyResult(IReadOnlyList<string> Applied, IReadOnlyList<string> Waiting, IReadOnlyList<string> Written, string Message, IReadOnlyList<LiveRecheck>? Rechecks = null, IReadOnlyList<string>? Held = null);
