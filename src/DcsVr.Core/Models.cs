using System.Text.Json;
using System.Text.Json.Serialization;

namespace DcsVr.Core;

/// <summary>The headset route. Two more routes are a mark on one of these, so that the file of every other profile stays
/// as it was: <see cref="VrProfile.SteamVrHeadset"/> on SboysSteamVr and <see cref="VrProfile.MetaLink"/> on
/// VirtualDesktop. VirtualDesktop is a Quest (or other standalone headset) streamed by Virtual Desktop
/// through its own OpenXR runtime, VDXR; no eye tracking, so the Quad Views focus is fixed.</summary>
public enum RuntimeKind { Pimax, SboysSteamVr, VirtualDesktop }
public enum QuadProvider { None, PimaxNative, QuadViewsFoveated }
/// <summary>The corner of the view the in-headset panel is drawn in.</summary>
public enum PanelPosition { UpperRight, UpperLeft, LowerRight, LowerLeft }
public enum FrameGeneration { Off, Nvidia, FidelityFx }
/// <summary>Helmet correction during frame generation. Off keeps 0.7.7's head lock.</summary>
public enum HelmetSymbols { Best, Faster, Off }
public enum GazeMode { Fixed, EyeTracked }
public enum TrackingKind { Unknown, Slam, Lighthouse }
public enum NeuralDepthMode { Game, Normal, Reversed }
/// <summary>DLSS-NR model style (DLSSNR.Style 0..2), the same three modes RenoDX's DLSS 5 add-on offers.</summary>
public enum NeuralStyle { Standard, Natural, Cinematic }
/// <summary>The model inside the DLSS 5 file (<see cref="VrProfile.NeuralModel"/>). Version 310.9 holds two; Faster is the
/// one it starts with, Original is the only one of version 310.8.</summary>
public enum NeuralModel { Faster, Original }
public enum NvidiaFlowPreset { Fast, Medium, Slow }
/// <summary>How readily frame generation only when needed passes DCS's frames through ungenerated
/// (<see cref="VrProfile.FrameGenPassThrough"/>; OFXR <c>cadence_preference</c> 0, 1, 2, fork patch 0070).</summary>
public enum PassThroughPreference { Steady, Balanced, PreferRefresh }
/// <summary>The DLSS preset of the Quad Views periphery (<see cref="VrProfile.PeripheryDlssPreset"/>); Off keeps DCS's.
/// The app offers Off, E, F and M (M: fewer trails, heavier: R122, E 0.138 ms against M 0.261 ms per view); K (offered
/// until 0.7) stays so a saved one parses, and a profile that has it loads as E (JsonData).</summary>
public enum PeripheryDlssPreset { Off, E, F, K, M }
/// <summary>When DLSS improvements' edge repair runs (<see cref="VrProfile.DlssEdgeRepairLight"/>).</summary>
public enum DlssRepairLight { LowLight, Always }
public enum FpsLimitMode { Preserve, RuntimeHeadroom, MatchRefresh, Custom }
public enum IssueSeverity { Info, Warning, Error }
/// <summary>Depth boost's curve from the distance looked at to the eye-distance scale (docs/FIXATION_DEPTH.md, "Modes").
/// Realistic: normal depth up to <see cref="VrProfile.DepthBoostFarStartM"/> (150 m), where a headset's stereo is
/// already as good as real stereo, then more up to <see cref="VrProfile.DepthBoostFarFullM"/> (400 m), where real stereo
/// still works and the headset's pixels no longer resolve it. Enhanced: more depth from 3 m, the maximum from 50 m;
/// not realistic (distant objects look nearer and the world smaller).</summary>
public enum DepthBoostMode { Realistic, Enhanced }
/// <summary>Far depth's strength (docs/FAR_DEPTH.md): how much depth is added to distant scenery.</summary>
public enum FarDepthPreset { Subtle, Default, Strong }
/// <summary>The eye distance DCS renders with: the headset's own (measured or set in Pimax Play / SteamVR), DCS's custom
/// IPD from its VR options, or a value set here.</summary>
public enum EyeDistanceSource { Headset, DcsCustom, Manual }
/// <summary>Where the bundled Quad Views focus area comes from: Pimax Play's own Quad Views settings, read (never
/// written) at preview, apply and launch, or the values stored in the profile.</summary>
public enum FoveaSource { PimaxPlay, Profile }
public enum BoostPriority { Normal, AboveNormal, High }
/// <summary>The engine module's color modes ([Color] Mode in DcsQvCull.ini, docs/USER_GUIDE.md "Visual realism"): Off is
/// DCS's own image; Fix corrects DCS's VR color faults (lifted blacks, the left eye's exposure seam) and otherwise looks
/// like DCS; Enhanced adds a filmic tone curve, richer color, golden-hour warmth, eye-like adaptation, night vision and
/// glare.</summary>
public enum ColorMode { Off, Fix, Enhanced }
/// <summary>G vision's relation to DCS's own G-EFFECT ([VrFx] GVisionMode): Auto follows DCS's option; Complement leaves
/// the darkening to DCS and adds the eye-centred tunnel and color loss; Full does all of it (for G-EFFECT None).</summary>
public enum GVisionMode { Auto, Complement, Full }
/// <summary>DCS's repeated PrefetchVirtualMemory calls (edterrain/edCore workers): leave them, only count them, or
/// skip a range already prefetched within the window ([Prefetch] in DcsQvCull.ini, an engine optimization).</summary>
public enum PrefetchFix { Off, Observe, Skip }

public sealed record VrProfile
{
    public int SchemaVersion { get; init; } = 1;
    /// <summary>Developer options (0.7): shows the settings that are for working on DCS Control, not for flying:
    /// the Alternative Quad Views provider, DLSS 5's Depth convention and Motion scale X/Y, the Observe choice of the terrain
    /// prefetch fix, the Engine page's Developer options and the frame generation Fine-tune options. Not in the interface: set "developerOptions": true in the
    /// profile by hand. Without it those settings load at their safe values (<see cref="ForPilots"/>), whatever a draft or
    /// preset says. Written only when on, so a profile without it is what earlier versions read.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingDefault)] public bool DeveloperOptions { get; init; }
    /// <summary>The profile with the developer-only settings at their safe values (<see cref="DeveloperOptions"/> off):
    /// the bundled Quad Views, DLSS 5 depth and motion as the game gives them, the terrain prefetch fix Observe
    /// read as Off, the Engine page's Developer options at their defaults (Developer mode off, measurement hooks off,
    /// timer refresh 1000 us), and the frame generation Fine-tune options off (0.7.4: none showed a visible gain in flight
    /// and DLSS improvements removes the trails they were for, so the page shows them to developers only). The developer
    /// paths are kept: they do nothing without Developer mode.</summary>
    public VrProfile ForPilots() => DeveloperOptions ? this : this with
    {
        QuadViewsLayerDirectory = null, NeuralDepth = NeuralDepthMode.Game, NeuralMotionScaleX = 1, NeuralMotionScaleY = 1,
        BoostPrefetch = BoostPrefetch == PrefetchFix.Observe ? PrefetchFix.Off : BoostPrefetch,
        EngineDevMode = false, EngineDiagnosticHooks = false, EngineTimerRefreshUs = 1000,
        FrameGenSkyOcclusion = false, FrameGenCover = false, FrameGenHudGuard = false, FrameGenEdgeChoice = false, FrameGenMaskBand = false,
    };
    /// <summary>The frame generation Fine-tune options run (OFXR's keys written as chosen): always with Developer options,
    /// otherwise while DLSS improvements' Canopy frame and aircraft trails does not run (<see cref="UsesDlssEdgeRepair"/>).
    /// With it the real frames are clean and these showed no visible gain in flight (2026-11-30), so OFXR gets them as 0.
    /// Since 0.7.4 a pilot profile loads with them off anyway (<see cref="ForPilots"/>).</summary>
    [JsonIgnore] public bool UsesFrameGenFineTune => DeveloperOptions || !UsesDlssEdgeRepair;
    /// <summary>A profile or preset file opened in the interface: unless the pilot's current profile already has Developer
    /// options, it comes without them and without the developer paths (a shared file could otherwise make DCS load any
    /// library). The CLI's --profile keeps them: rigs and developers set the file by hand.</summary>
    public VrProfile ForImport(bool keepDeveloper) => keepDeveloper || !DeveloperOptions && EngineDevPayloadPath is null && EngineDevIniPath is null ? this
        : (this with { DeveloperOptions = false, EngineDevPayloadPath = null, EngineDevIniPath = null }).ForPilots();
    /// <summary>A profile file opened with Import in the interface, without the paths DCS loads code from that the file
    /// brought: the OpenXR runtime file (<see cref="RuntimeManifestPath"/>), the DLSS 5 runtime file
    /// (<see cref="NeuralRuntimePath"/>), the alternative Quad Views provider (<see cref="QuadViewsLayerDirectory"/>) and
    /// the engine's developer payload (<see cref="EngineDevPayloadPath"/>, which <see cref="ForImport"/> keeps for a
    /// developer). A shared file could otherwise point DCS at a library on a network share or at a file that came with
    /// it. A path stays only when the pilot's <paramref name="current"/> profile already has the same one; the others are
    /// chosen again on this PC, and <paramref name="left"/> gets their names as the pages show them. The CLI's --profile
    /// and the pilot's own presets keep every path.</summary>
    public VrProfile WithoutForeignPaths(VrProfile? current, ICollection<string>? left = null)
    {
        string? Own(string? fromFile, string? mine, string shown)
        {
            if (string.IsNullOrWhiteSpace(fromFile)) return fromFile;
            if (!string.IsNullOrWhiteSpace(mine) && string.Equals(fromFile.Trim(), mine.Trim(), StringComparison.OrdinalIgnoreCase)) return fromFile;
            left?.Add(shown);
            return null;
        }
        var manifest = Own(RuntimeManifestPath, current?.RuntimeManifestPath, "OpenXR runtime file");
        var runtime = Own(NeuralRuntimePath, current?.NeuralRuntimePath, "DLSS 5 runtime file");
        var layer = Own(QuadViewsLayerDirectory, current?.QuadViewsLayerDirectory, "alternative Quad Views provider");
        var payload = Own(EngineDevPayloadPath, current?.EngineDevPayloadPath, "engine developer payload");
        return this with
        {
            RuntimeManifestPath = manifest, NeuralRuntimePath = runtime, QuadViewsLayerDirectory = layer, EngineDevPayloadPath = payload,
            // Developer mode needs its payload: without the file's one it is off until the developer selects theirs.
            EngineDevMode = EngineDevMode && (payload is not null || EngineDevPayloadPath is null),
        };
    }
    public string Id { get; init; } = "pimax-baseline";
    public string Name { get; init; } = "Pimax · original configuration";
    public RuntimeKind Runtime { get; init; } = RuntimeKind.Pimax;
    /// <summary>Optimizations only, for another headset or a monitor: DCS runs exactly as the user set it up (VR or not,
    /// with the OpenXR runtime and layers of the PC), and the app adds only the features that are not VR (Engine
    /// Optimizations with the prefetch fix, CPU Boost, Free VRAM before flight): no runtime, layer or VR option of its
    /// own. The VR settings stay in the profile for the next Pimax or Sboys flight; <see cref="ForLaunch"/> is what
    /// runs.</summary>
    public bool Desktop { get; init; }
    public QuadProvider QuadViews { get; init; } = QuadProvider.PimaxNative;
    public FrameGeneration FrameGen { get; init; }
    /// <summary>Output frames per rendered frame: 2 (one generated frame), 3 (OFXR fork triple_frame_gen: two generated
    /// frames, renders at a third of the refresh rate, more latency and more artifacts in sideways motion) or
    /// <see cref="FrameGenAuto"/> (OFXR picks 2 while DCS can hold half the refresh rate, 3 otherwise).</summary>
    public int FrameGenFactor { get; init; } = FrameGenAuto;
    public const int FrameGenAuto = 0;
    /// <summary>Native (GitHub #68): frame generation set up but paused, DCS's frames go to the headset as they are (1×) at
    /// the full refresh rate, until the frame generation key or Live mode switches to Auto or 2× (OFXR native_frame_gen,
    /// fork patch 0228). OFXR starts it as Auto (adaptive_frame_gen=1, with Only when needed as chosen), so it can resume.</summary>
    public const int FrameGenNative = 1;
    /// <summary>Generated frames is Native in a VR flight with frame generation (<see cref="FrameGenNative"/>).</summary>
    [JsonIgnore] public bool StartsNative => FrameGen != FrameGeneration.Off && !Desktop && FrameGenFactor == FrameGenNative;
    /// <summary>OFXR runs adaptive control from the start: Auto, or Native (which resumes as Auto).</summary>
    [JsonIgnore] public bool StartsAdaptive => FrameGenFactor is FrameGenAuto or FrameGenNative;
    /// <summary>OFXR's adaptive cadence as it starts (adaptive_cadence, read at start): Only when needed with Auto, and with
    /// Native, so Auto after the key or a live switch is the one chosen.</summary>
    [JsonIgnore] public bool CadenceConfigured => UsesAdaptiveCadence || (StartsNative && FrameGenAdaptiveCadence);
    /// <summary>The in-flight frame generation key (GitHub #68): "Off" (default), a keyboard key as the other keys, or a
    /// joystick button (<see cref="JoystickButton"/>). OFXR cycles Native, Auto and 2× with it (DCSVR_FG_HOTKEY, read at launch).</summary>
    /// <remarks>Written only when set ([WrittenWhenChanged]): 0.7.6 refuses a key it does not know (review 2026-12-13).</remarks>
    [WrittenWhenChanged] public string FrameGenModeKey { get; init; } = NeuralHotkeys.FrameGenModeDefault;
    /// <summary>The frame generation key works in this flight: frame generation in the headset and a key or button bound.</summary>
    [JsonIgnore] public bool UsesFrameGenModeKey => FrameGen != FrameGeneration.Off && !Desktop && NeuralHotkeys.Bound(FrameGenModeKey, NeuralHotkeys.FrameGenModeDefault);
    /// <summary>OFXR deep_pipeline ("Prefer FPS over latency" in its tray): one more frame in flight ahead of the headset,
    /// which absorbs DCS frame-time spikes at the cost of about one refresh period of latency (11 ms at 90 Hz). Applies
    /// to 2×, 3× and Auto (fork patch 0007); in 3× the extra slot is taken only under sustained lateness.</summary>
    public bool FrameGenDeepPipeline { get; init; } = true;
    /// <summary>OFXR pipelined_deep_hold (fork patch 0050): with the smoothness buffer, DCS's split-thread presenter also
    /// gets the held slot, so a DCS frame up to about a refresh late is absorbed (R92 live: late first synthetics 32/min
    /// without it, about 2/min with it). On with the smoothness buffer, whose ~11 ms it costs; profile file only (no control: it follows the Smoothness buffer).</summary>
    public bool FrameGenPipelinedDeepHold { get; init; } = true;
    /// <summary>OFXR leader_lead_fixed (fork patches 0131, 0133): at a fixed 2X with Auto off and the smoothness buffer off
    /// (Pimax's own quad views), the late-first-frame lead also arms. Off by default, which is 0.7.2's behaviour: the one
    /// flight with it showed no gain (docs/OFXR_LIMITS.md section 2). Profile file only (no control).</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingDefault)] public bool FrameGenLeaderLeadFixed { get; init; }
    /// <summary>OFXR triple_depth_keep=1 (fork patch 0257): at a fixed 3X with the Smoothness buffer, a real image that came
    /// a refresh late no longer costs a refresh of the buffer for good. Flown 2026-12-22: works, no gain claimed. Off by
    /// default. Written whenever it is on with frame generation: OFXR itself acts only at a fixed 3X with the buffer and
    /// not on SteamVR, so changing 2X / 3X live never waits for this key. Read when DCS starts. Saved only when on.</summary>
    [WrittenWhenChanged] public bool FrameGenTripleDepthKeep { get; init; }
    /// <summary>OFXR async_arm (fork patch 0050): frame generation for a new swapchain (leaving the F10 map) is prepared on
    /// a worker thread; frames pass through meanwhile (R92: leaving the F10 map 40.5 instead of 52.3 ms). Off until a flight
    /// decides the default; "Prepare in the background" in the Framegen page's Advanced fold (moved there from Diagnostics
    /// by the options review 2026-12-02).</summary>
    public bool FrameGenAsyncArm { get; init; }
    /// <summary>OFXR adaptive_cadence (fork patches 0032, 0059, 0060): frame generation only when needed. DCS renders at
    /// the full refresh rate; frames pass through (1X, less latency) while it holds that, and 2X/3X Auto takes over while
    /// it falls behind. Every session and scene starts at 2X (DCS paced at half the refresh rate by OFXR, which the
    /// engine module logs as "capped at 45 fps (90 Hz / 2)"); 1X is entered once the p90 CPU and GPU time per frame have
    /// both stayed at most 80% of the refresh period for 5 s without a missed slot (CadenceConfig, issue #17), and left
    /// above 95% or on missed slots; that is Steady, and <see cref="FrameGenPassThrough"/> widens it. <see cref="RenderedFpsCap"/> plays no part unless the frame limit is Custom.
    /// Needs DCS's frame limit at the refresh rate. "Only when needed" on the Framegen page, on by
    /// default; it applies to Auto only (<see cref="UsesAdaptiveCadence"/>).</summary>
    public bool FrameGenAdaptiveCadence { get; init; } = true;
    /// <summary>When Only when needed stops generating (OFXR cadence_preference, fork patch 0070, issue #17). OFXR
    /// estimates DCS's frame time at the full rate while it runs at half of it, and that estimate reads a fifth to a
    /// quarter high. Steady is the rule of 0.6.0 to 0.6.3: pass through under 80% of a refresh, generate again over 95%
    /// (a PC that just holds the refresh rate never passes through). Balanced, the default (a profile saved before the option loads as Balanced too), tries passing through when
    /// the GPU estimate is within 110% of a refresh (the CPU time within 95%, fork patch 0075) and keeps it while frames arrive on time (generating again after 3 late
    /// episodes in a second or 5 in ten; misses within 250 ms are one episode, fork patch 0071). PreferRefresh tries up
    /// to 125% and generates again after 3 in a second or 10 in ten. A try that fails is not repeated for 30 s, doubling
    /// up to 4 minutes, and after 3 failed in a row (PreferRefresh: 6) not until the scene changes or 2X has run clean for three minutes (0075). "Stop generating" on the Framegen
    /// page; applies at the next DCS start.</summary>
    public PassThroughPreference FrameGenPassThrough { get; init; } = PassThroughPreference.Balanced;
    /// <summary>The share of one refresh period OFXR's frame-time estimate has to stay under before frames pass through
    /// (CadenceConfig::one_enter_fraction per preference).</summary>
    public static double PassThroughShare(PassThroughPreference preference) => preference switch { PassThroughPreference.Balanced => 1.10, PassThroughPreference.PreferRefresh => 1.25, _ => 0.80 };
    /// <summary>Frame generation only when needed is in use: frame generation on, a VR flight, Generated frames Auto. A
    /// pinned 2× or 3× always generates.</summary>
    public bool UsesAdaptiveCadence => FrameGen != FrameGeneration.Off && !Desktop && FrameGenAdaptiveCadence && FrameGenFactor == FrameGenAuto;
    /// <summary>HUD symbology for frame generation (engine module R95, OFXR fork patch 0049): the HUD and helmet symbols
    /// are taken out of the real frames, the generated frames are made from the world alone and the symbols put back, so
    /// they stop smearing. 0.7: no longer needs Depth boost; without its dual camera the engine module hooks the overlay
    /// render point on its own, passing DCS's records through. "Sharp HUD" on the Framegen page, off by default.</summary>
    public bool FrameGenHudSymbology { get; init; }
    /// <summary>Best covers the full sharp area. Faster keeps the smaller window. Independent of Sharp HUD.</summary>
    [WrittenWhenChanged] public HelmetSymbols FrameGenHelmetSymbols { get; init; } = HelmetSymbols.Best;
    public bool UsesHudSymbology => FrameGenHudSymbology && FrameGen != FrameGeneration.Off && !Desktop;
    /// <summary>GitHub #64: with frame generation in VR and Sharp HUD off, the helmet's symbols alone (IHADSS, JHMCS,
    /// HMCS: DCS's HELMET indicators) still go through the same layer ([Perception] SymbologyExport=1 with
    /// SymbologyHelmetOnly=1, OFXR hud_symbology=1): they are fixed to the head, and the generated frames moved them
    /// with the cockpit or the world (ghosting during head turns). The HUD stays in the image as without Sharp HUD.</summary>
    [JsonIgnore] public bool UsesHelmetSymbology => !FrameGenHudSymbology && !FrameGenHelmetSymbologyOff && FrameGen != FrameGeneration.Off && !Desktop;
    /// <summary>GitHub #64 (review R2 #1): the helmet's symbology layer off without Sharp HUD, as before #64. In the
    /// profile file only (no control): the live A/B that measures what the layer costs an aircraft without a helmet
    /// display, and a way back should it misbehave. Written only when set ([WrittenWhenChanged], REVIEW_R3 #9), like every
    /// setting new since 0.7.0: a profile that never set it stays one 0.7.0-0.7.4 open; one with it set does not (their
    /// reader refuses unknown keys), so it belongs in A/B profiles only.</summary>
    [WrittenWhenChanged] public bool FrameGenHelmetSymbologyOff { get; init; }
    /// <summary>The symbology layer runs (Sharp HUD, or the helmet alone): the engine module's export and OFXR's
    /// consumer.</summary>
    [JsonIgnore] public bool UsesSymbologyLayer => UsesHudSymbology || UsesHelmetSymbology;
    /// <summary>Foveated frame generation: the bundled Quad Views submits the focus area and the rest of the view as two
    /// projection layers (dcsvr_two_layers) and OFXR generates each on its own (foveated_layers), instead of generating
    /// the composed full image; OFXR then joins them into one image per eye for the runtime (foveated_single_layer,
    /// patches 0099/0101; a refused join sends that frame as two layers). Measured 2026-11-15, before the join: about half the GPU time per generated pair and 4-5 GB less video
    /// memory. Probed and flown on the Pimax runtime with NVIDIA Optical Flow only; also offered on Quest 3 VD and on the
    /// Sboys route (VDXR and SteamVR take projection layers like any OpenXR runtime, and nothing in the two halves depends
    /// on the runtime), not yet flown there. The Smoothness buffer keeps the pilot's choice (fork patch 0080 tests it with
    /// the buffer at fixed 2x, 3x and Auto between them). Off by default.</summary>
    public bool FrameGenFoveated { get; init; }
    /// <summary>The two halves (Quad Views and OFXR) are written together or not at all: two layers without OFXR's rule
    /// give a wrong image on generated frames. Every route (Pimax, Sboys, Quest 3 VD).</summary>
    public bool UsesFoveatedFrameGen => FrameGenFoveated && FrameGen == FrameGeneration.Nvidia && !Desktop && UsesBundledQuadViews;
    /// <summary>Low-memory frame generation (OFXR <c>composed_ring_textures</c>, fork patch 0277): one runtime swapchain per
    /// eye shows textures of the layer's own. Flown 2026-12-24 at 5424 × 5356: 2,670 to 668 MB in 2X and 3X, for one copy
    /// more per image shown (0.29 ms both eyes on an RTX 5090, tools/bench/copybench). Off by default: a choice for cards
    /// short of memory.</summary>
    [WrittenWhenChanged] public bool FrameGenLowMemory { get; init; }
    /// <summary>It runs: frame generation in VR without the foveated kind, which holds textures of its own already.</summary>
    [JsonIgnore] public bool UsesLowMemoryFrameGen => FrameGenLowMemory && FrameGen != FrameGeneration.Off && !Desktop && !UsesFoveatedFrameGen;
    /// <summary>OFXR smooth_cursor (fork patch 0010): generated frames find DCS's mouse cursor in the two real frames
    /// and draw it at its in-between position, so it moves at the headset's rate instead of fading between two places.
    /// Only the generated frames change; where a click lands does not. Off by default until flown.</summary>
    public bool SmoothCursor { get; init; }
    /// <summary>OFXR parallel_eye_synthesis=1 (fork patch 0038): each eye's generated frame on a GPU queue of its own, so
    /// one eye would not wait for the other, with the same pixels (the fork's byte-for-byte test on NVIDIA).
    /// Flown 2026-12: in DCS the eyes never overlap (one optical-flow engine) and a pair costs 0.09-0.29 ms more, so it is
    /// off and shown only with Developer options (<see cref="ProfileMigrations.ParallelEyesOff"/>).</summary>
    public bool FrameGenParallelEyes { get; init; }
    // Generated-frame quality options (OFXR patch 0104, NVIDIA Optical Flow only), one [ofxr] key each. All off by
    // default until a flight A/B (docs/FRAME_PACING.md, Generated-frame quality options, has what each one measured
    // offline). Written only when on, so a profile with them off is what 0.7.0 reads.
    /// <summary>OFXR dcs_motion_sky_occlusion: where an aircraft or another surface crossed the sky between two frames,
    /// DCS's motion vectors take one frame's sample instead of blending both (the faint copy trailing an aircraft at
    /// night). Never for what DCS draws after its G-buffer (HUD, labels, smoke, contrails).</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingDefault)] public bool FrameGenSkyOcclusion { get; init; }
    /// <summary>OFXR nvidia_edge_choice: at motion edges, the flow vector whose two ends agree best.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingDefault)] public bool FrameGenEdgeChoice { get; init; }
    /// <summary>OFXR dcs_motion_mask_band: DCS's motion vectors also for the world just beside the cockpit frame.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingDefault)] public bool FrameGenMaskBand { get; init; }
    /// <summary>OFXR dcs_motion_hud_guard: over the sky, DCS's motion vectors judge colours as you see them, so a HUD or a dark
    /// object over the night sky is not taken for sky and smeared with it.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingDefault)] public bool FrameGenHudGuard { get; init; }
    /// <summary>OFXR dcs_motion_focus (fork patch 0128): in the focus area, DCS's motion vectors of the focus view itself
    /// (finer, with its depth) instead of the periphery's, read where the engine module exports them (motion contract
    /// revision 4, docs/FOCUS_MOTION.md); without that export nothing changes. Off by default: not flown yet.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingDefault)] public bool FrameGenFocusMotion { get; init; }
    /// <summary>OFXR dcs_motion_cover (fork patch 0130): on DCS's motion vectors, a distant aircraft's vector and class are
    /// spread over its edge (it is smaller than DCS's motion texel), and a sky pixel next to it is composed along the
    /// aircraft's own vector before the sky's (else one frame alone), so a far aircraft is not shown as a cross-fade of its
    /// two places. Frame generation > Fine-tune, off by default; OFXR takes the key in live, the app writes it at the start (an older
    /// OFXR would not read it).</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingDefault)] public bool FrameGenCover { get; init; }
    /// <summary>OFXR sharp_composition (fork patch 0141): with foveated frame generation the generated frames read the two
    /// real frames with a clamped Catmull-Rom instead of bilinear, so they keep more of their fine detail (offline +7.5 to
    /// +11 points, about +0.06 ms a pair). Written 1 only with <see cref="UsesFoveatedFrameGen"/>: a composed swapchain
    /// stays bilinear. Off by default until flown; profile file only (no control). OFXR follows the key live.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingDefault)] public bool FrameGenSharpComposition { get; init; }
    public GazeMode Gaze { get; init; } = GazeMode.EyeTracked;
    /// <summary>The Virtual Desktop headset is a Meta Quest Pro, which has eye tracking (VDXR hands its gaze to
    /// OpenXR when Virtual Desktop forwards the tracking data). Off: a Quest 3, held to a fixed focus. Not tried in the
    /// headset yet. Only with <see cref="RuntimeKind.VirtualDesktop"/>; cleared on the other routes.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingDefault)] public bool QuestPro { get; init; }
    /// <summary>A headset with a SteamVR driver of its own (Bigscreen Beyond, Index, Vive, PlayStation VR2, a Reverb G2 with
    /// the Oasis driver), not a Pimax through the Sboys driver: no Sboys or Pimax software is asked for or read. Only with
    /// <see cref="RuntimeKind.SboysSteamVr"/>, whose OpenXR runtime it shares; cleared on the other routes. Not flown yet.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingDefault)] public bool SteamVrHeadset { get; init; }
    /// <summary>A Meta headset through Meta's own Link software (Link cable, Air Link, a Rift S) and its OpenXR runtime,
    /// without Virtual Desktop. Only with <see cref="RuntimeKind.VirtualDesktop"/>; cleared on the other routes. Not flown yet.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingDefault)] public bool MetaLink { get; init; }
    /// <summary>The SteamVR route of <see cref="SteamVrHeadset"/>.</summary>
    [JsonIgnore] public bool OnSteamVrHeadset => Runtime == RuntimeKind.SboysSteamVr && SteamVrHeadset;
    /// <summary>The Link route of <see cref="MetaLink"/>.</summary>
    [JsonIgnore] public bool OnMetaLink => Runtime == RuntimeKind.VirtualDesktop && MetaLink;
    /// <summary>A Pimax headset, whichever way: Pimax's software runs, and its settings and logs say something about the flight.</summary>
    [JsonIgnore] public bool OnPimaxHeadset => Runtime != RuntimeKind.VirtualDesktop && !OnSteamVrHeadset;
    /// <summary>The route's headset has no eye tracking at all: a Quest 3 through Virtual Desktop.</summary>
    [JsonIgnore] public bool HeadsetWithoutGaze => Runtime == RuntimeKind.VirtualDesktop && !QuestPro && !OnMetaLink;
    /// <summary>Foveated Super Resolution (Cheeky's own foveated DLSS SR), for stereo without Quad Views only. With Quad Views
    /// it would make Cheeky redo DCS's DLSS of the focus views privately instead of building DLSS 5 on it, so it is ignored
    /// there (<see cref="UsesFoveatedDlss"/>) and cleared by <see cref="ProfileValidation.ResolveFeatures"/>.</summary>
    public bool FoveatedDlss { get; init; }
    /// <summary>Foveated Super Resolution's periphery (Cheeky PeripheralDlaaScale): the DLAA outside the focus runs at this
    /// share of DCS's render resolution per axis, 0.2 to 1 (Cheeky's range). Its own value, not Quad Views'
    /// <see cref="PeripheralScale"/> (a share of the output, 0.19 by default, which Cheeky raised to its floor 0.2 here
    /// until 0.7.5: a twenty-fifth of the render pixels, already reduced by DCS's DLSS). 0.75 is Cheeky's own default
    /// (settings.hpp, USAGE.md): about half the render pixels with the lightest preset E, so the periphery keeps most of
    /// what DCS renders and the full-quality focus stays the larger cost. Written only when not 0.75 (0.7.0-0.7.5 refuse
    /// unknown keys); profiles saved before it load 0.75.</summary>
    [WrittenWhenChanged] public double FoveatedDlssPeripheralScale { get; init; } = 0.75;
    /// <summary>Foveated Super Resolution's focus preset (Cheeky CenterPreset in stereo): 0 keeps DCS's own preset; 5 = E,
    /// 11 = K, 12 = L, 13 = M (<see cref="FocusDlssPresets"/>). With Quad Views the focus preset is
    /// <see cref="FocusDlssPreset"/>.</summary>
    [WrittenWhenChanged] public int FoveatedDlssCenterPreset { get; init; }
    /// <summary>Foveated Super Resolution's periphery preset (Cheeky PeripheralDlaaPreset): 5 = E (Cheeky's default, the
    /// lightest), 11 = K, 12 = L, 13 = M (<see cref="FoveatedDlssPeripheryPresets"/>). Cheeky has no "game's preset" for
    /// the periphery.</summary>
    [WrittenWhenChanged] public int FoveatedDlssPeripheryPreset { get; init; } = 5;
    public static IReadOnlyList<int> FoveatedDlssPeripheryPresets { get; } = [5, 11, 12, 13];
    public bool NeuralRendering { get; init; }
    public bool QuadFocusAdapter { get; init; }
    // Used when the focus area source is this profile (or Pimax Play's settings cannot be read). The defaults are
    // Pimax Play's Fine values on a Crystal Super (0.66 / 0.20 per side shares left out, gaze scale 0.25, periphery
    // 0.1919) converted the same way PimaxFovea converts them: 0.57 x 0.34 focus at 1.125x, periphery 0.19.
    public double FoveaWidth { get; init; } = 0.57;
    public double FoveaHeight { get; init; } = 0.34;
    /// <summary>Quad Views' vertical_focus_offset (eye-tracked) and vertical_fixed_offset (fixed focus), in the layer's own
    /// units: added to the gaze point (or the resting point) in the eye view's normalised coordinates, where the whole
    /// view is 2 high and up is positive. So a negative value moves the focus area down, and -0.1 is 5% of the view's
    /// height. The layer takes -0.5 to 0.5 (a quarter of the view either way); Pimax Play shows the same value as its
    /// Vertical Offset, -100 to 100 (<see cref="PimaxPlayUnits.OffsetFromStored"/>). One of the profile's own focus
    /// values ("Set here"); 0, the default, writes nothing and is the layer as it was (GitHub #24).</summary>
    public double QuadVerticalOffset { get; init; }
    /// <summary>Quad Views' horizontal_fixed_offset: a fixed focus moved sideways, mirrored per eye (GitHub #58). The layer
    /// subtracts it from the left eye's resting point and adds it to the right eye's, in the same units as
    /// <see cref="QuadVerticalOffset"/> (the view is 2 wide), so a positive value moves both focus areas outward and a
    /// negative one toward the nose. -0.5 to 0.5, shown as -100 to 100. Written with a fixed focus only (an eye-tracked
    /// focus follows the gaze); one of the profile's own focus values; 0, the default, writes nothing (to the layer's
    /// settings and to the profile: 0.7.0-0.7.4 reject unknown keys).</summary>
    [WrittenWhenChanged] public double QuadHorizontalOffset { get; init; }
    /// <summary>Quad Views' horizontal_focus_offset, in the units of <see cref="QuadHorizontalOffset"/>: an eye-tracked focus
    /// beside the point looked at. Never one of the profile's own values and never saved: it comes from the unequal sides of
    /// Pimax Play's Fine mode (<see cref="PimaxFovea.Resolve"/>).</summary>
    [JsonIgnore] public double QuadGazeSideOffset { get; init; }
    /// <summary>The right eye's horizontal offset where it is not the left eye's mirrored one (dcsvr_right_horizontal_offset),
    /// from Pimax Play's Fine mode like <see cref="QuadGazeSideOffset"/>; null otherwise.</summary>
    [JsonIgnore] public double? QuadRightSideOffset { get; init; }

    /// <summary>Move the fixed focus with head rotation using DCS view centering for yaw. Dead zones are in degrees.</summary>
    [WrittenWhenChanged] public bool QuadHeadFocus { get; init; }
    [WrittenWhenChanged] public double QuadHeadYawGain { get; init; } = .15;
    [WrittenWhenChanged] public double QuadHeadPitchGain { get; init; } = .15;
    [WrittenWhenChanged] public double QuadHeadYawDeadzone { get; init; } = 5;
    [WrittenWhenChanged] public double QuadHeadPitchDeadzone { get; init; } = 5;
    [JsonIgnore] public bool SupportsHeadFocus => (HeadsetWithoutGaze || OnSteamVrHeadset || OnMetaLink) && !Desktop && UsesBundledQuadViews && Gaze == GazeMode.Fixed;
    [JsonIgnore] public bool UsesHeadFocus => SupportsHeadFocus && QuadHeadFocus;

    /// <summary>How far from the focus area's centre, left or right, the image is still fully the focus view's, in the units
    /// of <see cref="QuadHorizontalOffset"/> (<see cref="QuadSharpHalfHeight"/> across).</summary>
    public static double QuadSharpHalfWidth(VrProfile p) => Math.Min(p.FoveaWidth, .9) * (1 - Math.Clamp(2 * p.QuadEdgeBlend, .01, .95));
    /// <summary>How far from the focus area's centre, up or down, the image is still fully the focus view's, in the units
    /// of <see cref="QuadVerticalOffset"/>: the focus half-height (its share of the view, capped at 0.9 by the layer)
    /// less the edge band, which Quad Views' composition fades over 2 × edge blending of the half-height (0.01 to 0.95).</summary>
    public static double QuadSharpHalfHeight(VrProfile p) => Math.Min(p.FoveaHeight, .9) * (1 - Math.Clamp(2 * p.QuadEdgeBlend, .01, .95));
    public double PeripheralScale { get; init; } = 0.19;
    public double QuadFocusScale { get; init; } = 1.125;
    public double QuadSharpening { get; init; } = 0.7;
    /// <summary>Bundled Quad Views: CAS on the periphery at its own resolution before Quad Views enlarges it, restoring
    /// the local contrast the enlargement takes (dcsvr_periphery_sharpen; 0 = off).</summary>
    public double QuadPeripheryContrast { get; init; } = 0.3;
    public double QuadEdgeBlend { get; init; } = 0.2;
    /// <summary>Quad Views focus area as the circle inscribed in the focus view, fading out radially over QuadEdgeBlend down
    /// to nothing (focus_view_shape=2); off keeps a rectangle with slightly rounded corners (focus_view_shape=8) that fades
    /// out the same way, instead of upstream's rectangle whose fade stops at 50 % and leaves a visible step.</summary>
    public bool QuadRoundFocus { get; init; } = true;
    /// <summary>Bundled Quad Views: the focus sharpening fades out over the same edge band as the focus area, so detail
    /// steps down gradually into the periphery instead of ending at the edge (dcsvr_sharpen_taper).</summary>
    public bool QuadSharpenTaper { get; init; } = true;
    /// <summary>Bundled Quad Views: inside the focus area's edge band its detail first tapers to the periphery's own
    /// resolution, then fades out (dcsvr_edge_match; round and rounded-rectangle shapes). Without it the band crossfades
    /// two images of very different sharpness, which reads as a ring around where you look. Off by default (seen in the
    /// headset: the pilot uses it). With <see cref="UsesFoveatedFrameGen"/> the focus layer's output pass does the same taper, with the
    /// periphery's resolution computed from the two views' sizes and fields of view (patch 0021). Part of
    /// <see cref="QuadHideFocusEdge"/>: written only while it is on.</summary>
    public bool QuadEdgeMatch { get; init; }
    /// <summary>Bundled Quad Views: hide the focus edge when the eyes move (on by default). Turns on the five settings
    /// (<see cref="QuadEdgeMatch"/> above and the four below) with their own values; off writes what Quad Views did
    /// before them (no edge match, no glide, no fade-in, the history starts over at a saccade, no band match). Flown by the pilot 2026-11-24 with the defaults below, DLSS 5 Local tone 1.</summary>
    public bool QuadHideFocusEdge { get; init; } = true;
    /// <summary>Quad Views, whichever provider: DCS draws city lights, stars and the sun's glare larger or brighter in the
    /// periphery than in the focus area; the engine module makes them the same ([Views] LampLight and SunGlare, [Color]
    /// StarSize). It knows the four views DCS draws, not the provider. On by default, so a profile saved without these keys
    /// has them on. Three fixes, each with its own switch.</summary>
    /// <remarks>[Views] LampLight: the periphery's city lights get the focus area's brightness.</remarks>
    [WrittenWhenChanged] public bool EvenLightsCity { get; init; } = true;
    /// <summary>[Color] StarSize: a star is as large and as bright in both areas.</summary>
    [WrittenWhenChanged] public bool EvenLightsStars { get; init; } = true;
    /// <summary>[Views] SunGlare: the focus area's sun glare follows the periphery's, with no step at its edge.</summary>
    [WrittenWhenChanged] public bool EvenLightsSun { get; init; } = true;
    /// <summary>Even lights runs: a VR flight with Quad Views and one of the three on. The engine module carries it, in its
    /// Perception-only mode when Engine Optimizations are off (<see cref="UsesEngineModule"/>).</summary>
    [JsonIgnore] public bool UsesEvenLights => !Desktop && QuadViews != QuadProvider.None && (EvenLightsCity || EvenLightsStars || EvenLightsSun);
    /// <summary>Eye-tracked bundled Quad Views: small focus moves outside saccades (the deadzone's steps, drift, slow
    /// pursuit) approach the gaze with this time constant instead of in one frame (dcsvr_gaze_glide_ms, Quad Views 0035;
    /// 0 = off). Saccades and moves over 2 degrees still jump (native/quadviews/dcsvr_gaze.h, GlideMaxDeg). Rig
    /// 2026-11-23, 10-degree saccades with DLSS 5: 40 ms halved the border flash; no effect on 20-degree ones.</summary>
    public int QuadGazeGlideMs { get; init; } = 40;
    /// <summary>Bundled Quad Views: a strip the focus area newly covers fades in over this many frames instead of
    /// appearing at once (dcsvr_focus_fade_in, Quad Views 0036; 0 = off, up to 3). Rig: 2 frames halved the 10-degree
    /// saccade border flash with DLSS 5. Acts only in the Opaque focus composition (dcsvr_two_layers_alpha=3), so only
    /// with foveated frame generation (<see cref="UsesFoveatedFrameGen"/>); otherwise written but inert.</summary>
    public double QuadFocusFadeIn { get; init; } = 2;
    /// <summary>Bundled Quad Views: an eye jump does not start the focus area's temporal history over
    /// (dcsvr_temporal_saccade_reset=0, Quad Views 0035). Rig: halved the 10-degree saccade border flash with DLSS 5.</summary>
    public bool QuadKeepHistoryOnSaccade { get; init; } = true;
    /// <summary>Bundled Quad Views: the focus area's brightness is matched to the periphery where the two meet
    /// (dcsvr_band_match strength 0..1, Quad Views 0037; 0 = off). Rig: 1 cut the 10-degree border flash by a third.
    /// Two layers only (the focus pass of the Opaque focus composition), so only with foveated frame generation
    /// (<see cref="UsesFoveatedFrameGen"/>); otherwise written but inert. The same for <see cref="QuadBandMatchColor"/>.</summary>
    public double QuadBandMatch { get; init; } = 1;
    /// <summary>With <see cref="QuadBandMatch"/>: the colour is matched too, not only the brightness (dcsvr_band_match_color).</summary>
    public bool QuadBandMatchColor { get; init; }
    /// <summary>DLSS 5 over the whole focus area: its look (tone, colour, structure) fades out toward the focus edge with
    /// the focus area itself, so the focus area is not a disc of a different look. Cheeky's NR feather over the whole
    /// focus view (NrFoveated with NrWidth=1), as wide as the Quad Views edge band allows (Cheeky caps it at 0.3).</summary>
    public bool QuadNeuralEdgeFade { get; init; } = true;
    /// <summary>Eye-tracked bundled Quad Views: during a saccade the focus area reaches ahead along the eye's motion by the
    /// display latency (<see cref="QuadSaccadeLeadMs"/>), so the eye lands in the sharp area even with frame generation.
    /// No GPU cost: the focus view keeps its pixel count (native/quadviews/dcsvr_gaze.h).</summary>
    public bool QuadSaccadeLead { get; init; } = true;
    /// <summary>Eye-tracked bundled Quad Views: the focus stays put while the gaze moves less than 0.5 degrees, so tracker
    /// noise does not make its edge shimmer. Real eye movements are followed in the same frame.</summary>
    public bool QuadGazeStabilize { get; init; } = true;
    /// <summary>The focus area's reach during a saccade, as gaze-to-headset latency: about one rendered frame without
    /// frame generation, more with it (it waits for the next rendered frame), most in 3X. With the saccade tail (no frame
    /// generation only) 40 ms: flown in GitHub PR #26 on a Crystal Super at 72 FPS, 25 ms still showed the periphery at
    /// landings; tracker + one rendered frame + compositor is about 30-45 ms. With frame generation the values flown with
    /// it, with or without the tail: they are the latency, which the tail does not change.
    /// The same at every refresh rate on purpose: how the lead should depend on it is unmeasured (only part of the
    /// latency is frame periods, and 40 ms was flown at 72 FPS). Measure saccade landings at 72 and 120 Hz first.</summary>
    public int QuadSaccadeLeadMs => FrameGen == FrameGeneration.Off ? (UsesQuadSaccadeTail ? 40 : 25) : FrameGenFactor == 2 ? 55 : 85;
    /// <summary>Eye-tracked bundled Quad Views with <see cref="QuadSaccadeLead"/>: the focus area
    /// stays ahead of the eyes until they land (dcsvr_saccade_tail; native/quadviews/dcsvr_gaze.h). The lead's saccade
    /// ends below 50 deg/s instead of 120 (saccades decelerate sharply just before they land), its leading edge never
    /// retreats during one saccade, repeated tracker samples are not taken for the eye stopping, the lead is 40 ms instead
    /// of 25 with up to 0.5 instead of 0.35 (with frame generation the lead stays 55 / 85 ms), and nothing is held after
    /// the landing (<see cref="QuadSaccadeHoldMs"/>). Off: the filter exactly as without these keys (tests/quadviews-gaze
    /// checks it). With frame generation tests/quadviews-gaze places the focus once per rendered frame (2X, 3X) with
    /// the 55 / 85 ms leads: the tail never leaves the eye outside the sharp part more often than without it, and widens
    /// about a quarter fewer rendered frames (no hold). In the pilot's daily use with frame generation, no open issue (options review 2026-12-02).</summary>
    public bool QuadSaccadeTail { get; init; } = true;
    [JsonIgnore] public bool UsesQuadSaccadeTail => QuadSaccadeTail && QuadSaccadeLead && Gaze == GazeMode.EyeTracked;
    /// <summary>How long the focus area stays widened after a saccade, fading out (dcsvr_saccade_hold_ms). Without the tail
    /// 40 ms: the single threshold ends the saccade while the eye still decelerates. With it 0: the saccade already lasts
    /// until the gaze samples show the landing, and every frame located after that is centred on the landed gaze. In
    /// tests/quadviews-gaze (90 Hz, 40 ms lead and latency, 20-degree saccade) a hold adds widened frames after the landing
    /// (4 without, 8 with 55 ms) and never moves the landed eye inside the box: it was inside on every frame either way.</summary>
    [JsonIgnore] public int QuadSaccadeHoldMs => UsesQuadSaccadeTail ? 0 : 40;
    /// <summary>The farthest the focus area reaches during a saccade (NDC, per axis): 0.5 with the tail (its 40 ms lead
    /// covers more angle than 25 ms; with frame generation too: 0.35 and 0.6 landed the same in an offline sweep),
    /// otherwise 0.35.</summary>
    [JsonIgnore] public double QuadSaccadeMaxExtend => UsesQuadSaccadeTail ? 0.5 : 0.35;
    /// <summary>Eye-tracked bundled Quad Views: when the tracker loses the eyes (past Quad Views'
    /// 600 ms cache), the focus area slides to the fixed one over 150 ms instead of jumping (dcsvr_lost_ease_ms). A gaze
    /// found again is followed at once. With frame generation the focus moves once per rendered frame, so the slide is
    /// 4-5 steps in 3X (the generated frames in between blend them). Off: dcsvr_lost_ease_ms=0, the jump.</summary>
    public bool QuadLostGazeEase { get; init; } = true;
    [JsonIgnore] public bool UsesQuadLostGazeEase => QuadLostGazeEase && Gaze == GazeMode.EyeTracked;
    /// <summary>Quad Views turbo: DCS starts the next frame while the runtime still holds the previous one. Quad Views itself
    /// enables it on most runtimes and disables it on SteamVR. Off by default: measured, it shows old frames when the head turns
    /// (MEASUREMENTS #turbo-mode); a switch for every pilot since GitHub #66 (smoother without frame generation for some).</summary>
    public bool QuadTurbo { get; init; }
    /// <summary>Turbo runs only without frame generation: Turbo starts DCS's next frame without waiting for the headset,
    /// and frame generation paces those same waits. Together, on the Pimax runtime, frames stalled for up to seconds
    /// (forum report, 2026-11-13; Quad Views' own settings already turn Turbo off on SteamVR). The saved choice is kept.</summary>
    public bool UsesQuadTurbo => QuadTurbo && FrameGen == FrameGeneration.Off;
    public double NeuralWorkingScale { get; init; } = 0.75;
    public double NeuralIntensity { get; init; } = 1;
    public bool NeuralBeforeUpscaling { get; init; } = true;
    public double NeuralLocalTone { get; init; } = 1;
    public double NeuralLocalStructure { get; init; } = 1;
    public double NeuralSkinStructure { get; init; } = 1;
    public bool NeuralAutomaticMask { get; init; }
    public bool NeuralUiCorrection { get; init; }
    public double NeuralColorStrength { get; init; } = 1;
    public double NeuralTransferStrength { get; init; } = 1;
    public double NeuralPaperWhiteScale { get; init; } = 1;
    /// <summary>Cheeky NrBrightnessMatch=1: the DLSS 5 area keeps the brightness of the game's own image under it, so
    /// the focus does not show as a slightly darker disc. Off by default.</summary>
    public bool NeuralBrightnessMatch { get; init; }
    /// <summary>Cheeky DcsTransportWorker=1 (A1, native/cheeky/source/src/dcs_transport_worker.inc): the private D3D12 part of a DLSS 5
    /// focus-view frame (the DLSS 5 / DLSS SR evaluation and its submit) runs on a Cheeky worker thread instead of DCS's
    /// render thread; the same calls with the same values in the same order, ordered on the GPU by the same fences, so the
    /// same image. Live GO 2026-12-09 (2.9.32, run 20261209-1528 a1live, heavy Germany F-4E, FG off: frame -0.352 ms
    /// [-0.485, -0.218], render thread -0.67 ms, 9 pairs) and in the GO set of 2026-12-10 (2.9.33, run 20261210-1328
    /// cum_ramp, pilot FG regime: render thread -0.43 ms, DCS GPU busy -0.51 ms per frame, 12/12 pairs). Written only with
    /// DLSS 5 in Quad Views (<see cref="UsesTransportWorker"/>), where it was measured; without them the frame stays on
    /// DCS's render thread, as it always did there. Since 2026-12-11 the worker takes
    /// a view's frames only once the view is warm (120 inline frames over at least 5 s, DLSS 5 features created): from the
    /// first frame it stalled DCS's start in 4 of 13 r12 starts. On by default; profile file
    /// only (no control); off writes 0 (the module default). Written to the profile only when changed (0.7.4 rejects
    /// unknown keys).</summary>
    [WrittenWhenChanged] public bool NeuralTransportWorker { get; init; } = true;
    [JsonIgnore] public bool UsesTransportWorker => NeuralTransportWorker && NeuralRendering && UsesQuadFocus;
    public NeuralDepthMode NeuralDepth { get; init; }
    public NeuralStyle NeuralStyle { get; init; }
    /// <summary>Cheeky NrPreset (NVIDIA's DLSSNR.Hint.Render.Preset): Original writes 1, Faster writes no key, so the file
    /// is as before and NVIDIA's own default runs. On 310.9.16 the default gives the same bytes as 2, and 1 the same bytes
    /// as 310.8, which ignores the key (real GPU, 2026-12-25, MEASUREMENTS #dlss-5-model).</summary>
    [WrittenWhenChanged] public NeuralModel NeuralModel { get; init; }
    /// <summary>With the Quad Views focus adapter: DLSS 5 covers the central part of each focus view, in percent per axis
    /// (100 = whole focus view, 80, 70 or 50). The NR edge fades out over <see cref="NeuralAreaFeather"/>. One of
    /// <see cref="NeuralAreas"/>.</summary>
    public int NeuralFocusArea { get; init; } = 100;
    /// <summary>DLSS preset for the focus views only (Cheeky CenterPreset): 0 keeps DCS's own preset; 5 = E, 11 = K,
    /// 12 = L, 13 = M. The periphery keeps DCS's preset either way.</summary>
    public int FocusDlssPreset { get; init; }
    public static IReadOnlyList<int> FocusDlssPresets { get; } = [0, 5, 11, 12, 13];
    /// <summary>Another DLSS preset for the Quad Views periphery (E / F lighter, M fewer trails and heavier; the engine
    /// module's [DLSS] PeripheryPreset, R122):
    /// the focus keeps M, or <see cref="FocusDlssPreset"/> when one is set ([DLSS] FocusPreset). With it the pupil shift
    /// layer hides the NVIDIA driver profile's forced preset from DLSS inside DCS ([DlssPreset] IgnoreDriverPreset):
    /// read-only, nothing in the NVIDIA settings changes. Applies at the next mission load. Off by default.</summary>
    public PeripheryDlssPreset PeripheryDlssPreset { get; init; }
    /// <summary>It runs: a VR flight with the bundled Quad Views-Foveated (the module tells periphery from focus by its view
    /// sizes, from Quad Views' log), with or without Engine Optimizations (since 0.7.4 the module's DLSS parts run in its
    /// Perception-only mode too). It does something only while DCS upscales with DLSS (ProfileValidation says so
    /// otherwise).</summary>
    public bool UsesPeripheryDlssPreset => PeripheryDlssPreset != PeripheryDlssPreset.Off && Enum.IsDefined(PeripheryDlssPreset) && !Desktop && QuadViews == QuadProvider.QuadViewsFoveated;
    /// <summary>The Focus DLSS preset through the engine module ([DLSS] FocusPreset), on its own or with the periphery's:
    /// a VR flight with the bundled Quad Views-Foveated and a preset set, while Cheeky does not upscale the focus
    /// (<see cref="UsesQuadFocus"/>: its CenterPreset takes the preset then). Since 0.7.4 it no longer needs the Periphery
    /// DLSS preset; with it alone the periphery keeps DCS's preset.</summary>
    [JsonIgnore] public bool UsesFocusDlssPreset => FocusDlssPreset != 0 && FocusDlssPresets.Contains(FocusDlssPreset) && !Desktop && QuadViews == QuadProvider.QuadViewsFoveated && !UsesQuadFocus;
    /// <summary>The engine module's per-view DLSS presets run (Periphery, Focus or both): the [DLSS] presets are written, the
    /// module is installed and the pupil shift layer hides the driver profile's forced preset for them.</summary>
    [JsonIgnore] public bool UsesDlssViewPresets => UsesPeripheryDlssPreset || UsesFocusDlssPreset;
    /// <summary>DLSS improvements: the master switch of the DLSS card's fixes for DCS's own DLSS (its parts, one each in
    /// <see cref="DlssParts.All"/>: Canopy frame and aircraft trails, the light, effect and glass motion, DLSS auto
    /// exposure). Each part runs when this is on and its own switch is on: it needs no other part, and neither Engine
    /// Optimizations nor VR (since 0.7.4 the engine module runs them in its Perception-only mode too, also on a monitor). Off by default; turning it on gives every part (each part is on by default, DLSS auto
    /// exposure included, as in 0.7.4), and each stays switchable on its own. When this or any part differs
    /// from its default, the switch and every part are written (JsonData), so a profile from before the switch (none of
    /// it written) or from the earlier preview builds (a part written only when it differed from that build's default) is
    /// told apart and migrated (<see cref="JsonData.MigrateDlssImprovements"/>). Live.</summary>
    [WrittenWhenChanged] public bool DlssImprovements { get; init; }
    /// <summary>The DLSS improvements run: the switch on, in VR or on a monitor, with or without Engine Optimizations (the
    /// engine module is installed for them, <see cref="EngineModuleRequired"/>; its DLSS hooks run in its Perception-only
    /// mode too and are not under the engine kill switch).</summary>
    [JsonIgnore] public bool UsesDlssImprovements => DlssImprovements;
    /// <summary>A part of DLSS improvements: DLSS works out the exposure itself instead of taking DCS's (the engine
    /// module's [DLSS] ForceAutoExposure: the auto-exposure flag at DLSS creation). Meant for dark, low-contrast scenes
    /// where DLSS keeps old frames too long (trails behind canopy struts at dusk). Applies at the next mission load (a DLSS
    /// creation flag). On by default, as in 0.7.4 (pilot, 2026-12-06): the 0.7.5 trial had it off (26bdfbd, from thin-line
    /// flicker on periphery preset E), and in a night test on Kola the aircraft and canopy trail came back about 10x worse
    /// in the periphery, while with it on he saw no notable flicker. Written as 0.7.4 writes it ([WrittenWhenChanged] with
    /// the DLSS block's write-all, <see cref="JsonData"/>): with the switch or any part changed, the switch and every part
    /// are written, this one false included, and otherwise none of them, which 0.7.4 reads as its own defaults (the same as
    /// this version's). So a profile saved here opens in 0.7.4 with the same auto exposure, and one saved by 0.7.4 or by
    /// the 0.7.5 trial with the block written keeps the value it wrote (a trial profile without the block had every part
    /// at the trial's defaults, auto exposure off; it now loads on, as 0.7.4 reads it too). The trial's one-time update
    /// that turned a saved true off (<see cref="ProfileMigrations.DlssAutoExposureOff"/>) is retired.</summary>
    [WrittenWhenChanged] public bool DlssAutoExposure { get; init; } = true;
    /// <summary>It runs: DLSS improvements run (the flag is set in the module's DLSS creation hook) and the part is on.</summary>
    [JsonIgnore] public bool UsesDlssAutoExposure => DlssAutoExposure && UsesDlssImprovements;
    /// <summary>A part of DLSS improvements ("Canopy frame and aircraft trails"): after DCS's DLSS, what a nearer object (a
    /// canopy frame, the aircraft in the external view) has just uncovered is taken from the current frame (the engine
    /// module's [DLSS] EdgeRepair=1, depth source): reduces the trail such an edge leaves when the view turns. Live. On by
    /// default.</summary>
    [WrittenWhenChanged] public bool DlssEdgeRepair { get; init; } = true;
    /// <summary>It runs: DLSS improvements run (the module's DLSS evaluation hook) and the part is on.</summary>
    [JsonIgnore] public bool UsesDlssEdgeRepair => DlssEdgeRepair && UsesDlssImprovements;
    /// <summary>A part of DLSS improvements: lights and afterburner flames write no motion, so DLSS left their past
    /// positions on the background; the module gives them the motion of the aircraft they sit on before DLSS (the engine
    /// module's [DLSS] EdgeRepairLightMotion=1). Without the edge repair too. Live. On by default.</summary>
    [WrittenWhenChanged] public bool DlssLightMotion { get; init; } = true;
    /// <summary>It runs: DLSS improvements run and the part is on.</summary>
    [JsonIgnore] public bool UsesDlssLightMotion => DlssLightMotion && UsesDlssImprovements;
    /// <summary>A part of DLSS improvements: DCS's alpha effects write no motion, so DLSS moved them with the sky behind;
    /// the module gives the effects attached to an aircraft (wing vapour, LERX vortices, vapour on the model), where at
    /// least 25 % opaque, the motion of that aircraft (the engine module's [DLSS] EdgeRepairParticles=25). Smoke and
    /// contrails left in the air keep DCS's own motion. Without the edge repair too. Live. On by default.</summary>
    [WrittenWhenChanged] public bool DlssEdgeRepairEffects { get; init; } = true;
    /// <summary>It runs: DLSS improvements run and the part is on.</summary>
    [JsonIgnore] public bool UsesDlssEdgeRepairEffects => DlssEdgeRepairEffects && UsesDlssImprovements;
    /// <summary>A part of DLSS improvements: the cockpit's glass (canopy, windscreen, HUD combiner) writes no motion, so
    /// DLSS moved the edges of its tint with the world outside; the module gives those edges the cockpit's motion (the
    /// engine module's [DLSS] EdgeRepairGlass=10). Meant to reduce trails at the canopy and HUD glass edges. Without the
    /// edge repair too. Live. On by default.</summary>
    [WrittenWhenChanged] public bool DlssEdgeRepairGlass { get; init; } = true;
    /// <summary>It runs: DLSS improvements run and the part is on.</summary>
    [JsonIgnore] public bool UsesDlssEdgeRepairGlass => DlssEdgeRepairGlass && UsesDlssImprovements;
    /// <summary>When "Canopy frame and aircraft trails" runs (after 0.7.4, fix/day-gate 2026-12-04): LowLight (the default)
    /// only while the scene is dark (the engine module's [DLSS] EdgeRepairLowLight=1: its log-average luminance below
    /// 0.01, back off above 0.02, a 2 s fade; by day DLSS's output is left as DLSS made it), or Always (the module's
    /// default, as in 0.7.4). By day DLSS needs no help where an aircraft uncovers the world, and the repair's one-frame
    /// replacement left a slight trail behind an aircraft taking off (pilot, 2026-12-04); the trail it exists for comes at
    /// dusk and at night. Live. Written only when changed (not part of the DLSS block): a profile at LowLight opens in
    /// 0.7.0-0.7.4, one with Always does not.</summary>
    [WrittenWhenChanged] public DlssRepairLight DlssEdgeRepairLight { get; init; }
    /// <summary>The edge repair runs only in low light: it runs and the choice is LowLight.</summary>
    [JsonIgnore] public bool UsesDlssEdgeRepairLowLight => UsesDlssEdgeRepair && DlssEdgeRepairLight == DlssRepairLight.LowLight;
    /// <summary>A part of DLSS improvements runs (the [DLSS] section is written for it).</summary>
    [JsonIgnore] public bool UsesAnyDlssImprovement => UsesDlssImprovements && DlssParts.All.Any(part => part.Get(this));
    public static IReadOnlyList<int> NeuralAreas { get; } = [100, 90, 80, 70, 50];
    /// <summary>Cheeky NrTransitionWidth for a central DLSS 5 area: the fade from DLSS 5 to the plain DLSS image spans
    /// half of this fraction of the focus view on each side (6%), independent of the area size.</summary>
    public const double NeuralAreaFeather = 0.12;
    /// <summary>In-flight DLSS 5 toggle: "Off", "virtual-key:modifiers" (recorded by the key capture field) or a label of
    /// earlier versions (<see cref="NeuralHotkeys.All"/>).</summary>
    public string NeuralToggleKey { get; init; } = NeuralHotkeys.Default;
    /// <summary>The DLSS 5 key switches DLSS 5 in flight: it is DCS Control's addition to Cheeky, in the build every
    /// profile with DLSS 5 runs (<see cref="UsesOwnCheeky"/>).</summary>
    [JsonIgnore] public bool UsesNeuralToggleKey => NeuralRendering;
    /// <summary>Shows or hides the in-headset diagnostic panel (FPS, DLSS 5, framegen); drawn by OFXR, so framegen profiles only.</summary>
    public string DiagnosticOverlayKey { get; init; } = NeuralHotkeys.DiagnosticDefault;
    public bool DiagnosticOverlayAtStart { get; init; }
    /// <summary>Where the in-headset panel sits (OFXR fork patch 0076, [overlay] panel_position). Upper right, as before, by default.</summary>
    public PanelPosition HeadsetPanelPosition { get; init; }
    /// <summary>The in-headset panel without frame generation: OFXR is loaded only to draw it (no generation, no D3D11
    /// bridge, DCS's frames pass straight through). With frame generation the panel is always there.</summary>
    public bool HeadsetPanel { get; init; }
    /// <summary>The in-headset panel can be shown in this flight (its key works).</summary>
    /// Without frame generation OFXR is loaded for the panel only when it can be shown: its key is set, or it is visible at start.
    public bool UsesHeadsetPanel => !Desktop && (FrameGen != FrameGeneration.Off || (HeadsetPanel && (DiagnosticOverlayAtStart || NeuralHotkeys.Bound(DiagnosticOverlayKey, NeuralHotkeys.DiagnosticDefault))));
    /// <summary>OFXR's in-headset VRAM counter (diag_vram in its ini); off by default.</summary>
    public bool DiagnosticVram { get; init; }
    public double NeuralMotionScaleX { get; init; } = 1;
    public double NeuralMotionScaleY { get; init; } = 1;
    public int NvidiaFlowScale { get; init; } = 50;
    public NvidiaFlowPreset FlowPreset { get; init; } = NvidiaFlowPreset.Medium;
    /// <summary>OFXR bidirectional optical flow. Offline it made the flow 4-17 % worse on dusk and night frames (fg-lowlight
    /// 2026-11-29), so the page shows it with Developer options or while it is on (options review 2026-12-02); the profile
    /// keeps it either way. Off by default.</summary>
    public bool BidirectionalFlow { get; init; }
    public bool DiagnosticRecorder { get; init; } = true;
    /// <summary>OFXR's per-frame records (frame_records, fork patch 0048) for hitch analysis; "Per-frame records" in Frame generation diagnostics (Framegen page), off by
    /// default. On, the flight log holds 1 GB before it rotates.</summary>
    public bool DiagnosticFrameRecords { get; init; }
    /// <summary>The engine module's frame ring around each ini reload ([Log] ReloadFrameTimes, R142), for live-reload hitch checks. Profile only, off.</summary>
    public bool DiagnosticReloadFrameTimes { get; init; }
    /// <summary>Framegen research (motion study Q1, docs/FOCUS_MOTION.md): the engine module also exports the focus views'
    /// own motion vectors and class ([Perception] CockpitMotionFocus, with Framegen). Profile only, off until a live A/B.</summary>
    public bool FgFocusMotionVectors { get; init; }
    /// <summary>Framegen research (motion study Q2, docs/FOCUS_MOTION.md): the engine module also exports every view's
    /// per-pixel depth ([Perception] CockpitMotionDepth, with Framegen). Profile only, off until a live A/B.</summary>
    public bool FgPerPixelDepth { get; init; }
    /// <summary>OFXR's always-on FPS counter; the diagnostic panel (its own key) shows FPS on demand.</summary>
    public bool ShowOverlay { get; init; }
    public FpsLimitMode FpsLimit { get; init; }
    public double HeadsetRefreshHz { get; init; } = 90;
    /// <summary>The refresh rate is read from the headset software (<see cref="HeadsetRefresh"/>); while it cannot be read it
    /// is unknown, and Match refresh writes no limit. Off, and with Virtual Desktop: <see cref="HeadsetRefreshHz"/> as set.</summary>
    public bool RefreshFromHeadset { get; init; } = true;
    /// <summary>Set by <see cref="HeadsetRefresh.Resolve"/>, never saved: the profile follows the headset and its rate is not
    /// known now, so <see cref="HeadsetRefreshHz"/> says nothing about it.</summary>
    internal bool RefreshUnknown { get; init; }
    public double RenderedFpsCap { get; init; } = 45;
    public bool DisableDcsVSync { get; init; }
    /// <summary>Keep the DCS launcher window when launching from the app. Off: the profile sets
    /// miscellaneous.launcher = false (restored with the profile) and DCS goes straight into the game.</summary>
    public bool KeepDcsLauncher { get; init; }
    /// <summary>VectorXR's head rotation (its Pivot module) stays on in DCS started with this VR profile: its registration
    /// stays off (<see cref="VectorXr.DisableVariable"/>) and the launch loads it explicitly below Quad Views
    /// (<see cref="VectorXr.InsertAt"/>), since on top of the chain it takes DCS's quad views away. Its other modules (frame generation, Quadviews, Depth, Turbo) must
    /// be off for DCS in VectorXR's own app; Checks reads its settings and says so (<see cref="VectorXr.Checks"/>).
    /// Off by default: VectorXR is turned off for DCS, as since 0.5.11.</summary>
    [WrittenWhenChanged] public bool KeepVectorXrHeadRotation { get; init; }
    /// <summary>VectorXR is loaded for this launch (<see cref="KeepVectorXrHeadRotation"/> in a VR profile).</summary>
    [JsonIgnore] public bool KeepsVectorXr => KeepVectorXrHeadRotation && !Desktop;
    /// <summary>Other programs' OpenXR layers (registered in Windows) turned off for DCS started from the app, by layer
    /// name: each gets its own disable_environment variable at launch, so other games keep it (<see cref="OtherLayers"/>).
    /// Only a layer whose manifest names such a variable can be turned off this way. Written only when set.</summary>
    [WrittenWhenChanged] public IReadOnlyList<string> LayersOffForDcs { get => _layersOffForDcs; init => _layersOffForDcs = new(value); }
    private readonly NameList _layersOffForDcs = new([]);
    public string? NeuralRuntimePath { get; init; }
    public string? RuntimeManifestPath { get; init; }
    public string? QuadViewsLayerDirectory { get; init; }
    /// <summary>New profiles (presets, the checklist, Read settings from this PC) follow Pimax Play. A saved profile without this
    /// property predates it and always used its own values, so <see cref="JsonData"/> loads it as <see cref="FoveaSource.Profile"/>.</summary>
    public FoveaSource FoveaSource { get; init; } = FoveaSource.PimaxPlay;

    /// <summary>CPU Boost while DCS runs (started with the launch, undone when DCS exits).</summary>
    public bool CpuBoost { get; init; }
    public BoostPriority BoostDcsPriority { get; init; } = BoostPriority.AboveNormal;
    /// <summary>Keep VR runtime and headset services off the CPU cores DCS uses for its main and render threads.</summary>
    public bool BoostMoveVrRuntime { get; init; } = true;
    /// <summary>Move <see cref="BoostBackgroundApps"/> to the slowest cores at below-normal priority.</summary>
    public bool BoostMoveBackgroundApps { get; init; } = true;
    public IReadOnlyList<string> BoostBackgroundApps { get => _boostBackgroundApps; init => _boostBackgroundApps = new(value); }
    private readonly NameList _boostBackgroundApps = new(["msedge", "chrome", "firefox", "brave", "opera", "OneDrive", "Teams", "ms-teams", "Spotify", "steamwebhelper"]);
    /// <summary>Replaced by <see cref="FreeVramApps"/>: a profile saved with this list is loaded with Free VRAM before
    /// flight on (when CPU Boost was on), the same names, ending apps that do not close and no reopening, which is what
    /// the list did. Kept so those profiles still load; always empty after loading.</summary>
    public IReadOnlyList<string> BoostCloseApps { get => _boostCloseApps; init => _boostCloseApps = new(value); }
    private readonly NameList _boostCloseApps = new([]);
    /// <summary>The terrain prefetch fix, an Engine Optimizations option run by the DCS engine optimizations module
    /// ([Prefetch] in DcsQvCull.ini). Named for CPU Boost, where it was a sub-option deployed as bin\dxgi2.dll until
    /// 0.5.4; the JSON name stays so saved profiles keep loading.</summary>
    public PrefetchFix BoostPrefetch { get; init; } = PrefetchFix.Skip;
    /// <summary>Another program's dxgi.dll in DCS's bin (ReShade, an overlay) keeps working with DLSS 5: it is loaded after
    /// the DLSS 5 loader as bin\dxgi2.dll (the loader chains to that file). Off: it is only set aside while applied.</summary>
    public bool KeepOtherDxgi { get; init; } = true;
    /// <summary>Ask for administrator rights (UAC) so services running under other accounts can be moved too.</summary>
    public bool BoostElevated { get; init; }

    /// <summary>Free VRAM before flight: the boost helper closes <see cref="FreeVramApps"/> when DCS starts.</summary>
    public bool FreeVram { get; init; }
    /// <summary>Process names (without .exe, * and ? allowed) closed by <see cref="FreeVram"/>. The defaults are programs
    /// seen holding video memory on a Windows gaming PC; voice chat and recording programs are deliberately absent.</summary>
    public IReadOnlyList<string> FreeVramApps { get => _freeVramApps; init => _freeVramApps = new(value); }
    private readonly NameList _freeVramApps = new(DefaultFreeVramApps);
    public static IReadOnlyList<string> DefaultFreeVramApps { get; } =
        ["NVIDIA Overlay", "msedge", "ChatGPT", "HueSync", "RazerCortex", "RazerAppEngine", "wallpaper64", "wallpaper32"];
    /// <summary>Start the programs Free VRAM closed again, as the signed-in user, when DCS exits.</summary>
    public bool FreeVramReopen { get; init; } = true;
    /// <summary>End a program that is still running 5 s after the close request. Off: it is left running.</summary>
    public bool FreeVramForce { get; init; }
    /// <summary>The profile sets DCS's desktop window to 1280×720, windowed (options.lua, restored with the profile).</summary>
    public bool SmallDcsWindow { get; init; }
    /// <summary>Unload menu hangar: the engine module swaps the VR main menu's scene (a hangar and an aircraft, which DCS
    /// keeps loaded) for an empty one while a mission runs, and loads it again after it. No DCS file changes.</summary>
    [WrittenWhenChanged] public bool UnloadMenuHangar { get; init; }
    /// <summary>It runs: the switch on, in VR (a monitor's menu has no such scene).</summary>
    [JsonIgnore] public bool UsesMenuHangarUnload => UnloadMenuHangar && !Desktop;
    public const int SmallWindowWidth = 1280, SmallWindowHeight = 720;
    /// <summary>The boost helper switches the main monitor to <see cref="FlightDisplayWidth"/> ×
    /// <see cref="FlightDisplayHeight"/> at <see cref="FlightDisplayRefresh"/> Hz while DCS runs; never saved as a Windows setting.</summary>
    public bool LowerMonitor { get; init; }
    public int FlightDisplayWidth { get; init; } = 1920;
    public int FlightDisplayHeight { get; init; } = 1080;
    public int FlightDisplayRefresh { get; init; } = 60;

    /// <summary>DCS engine optimizations (DcsQvCull): a native module loaded by Saved Games\DCS\Scripts\Hooks\DcsQvCull.lua
    /// that removes CPU work from DCS's render thread without changing the image. Nothing in the DCS install is changed.</summary>
    public bool EngineOptimizations { get; init; }
    /// <summary>[Timing] ShaderTimeCache (the module's name; it is the streaming timer cache): the clock read DCS's DX11
    /// backend makes on every texture bind to timestamp texture-streaming use, answered from a value refreshed every
    /// <see cref="EngineTimerRefreshUs"/>. Measured +5 to +6 % FPS.</summary>
    public bool EngineShaderTimeCache { get; init; } = true;
    /// <summary>[Scene] PartitionBoost: culling's per-model work cut into 16 chunks instead of 12. Measured +2 % FPS
    /// on 2.9.30; the 2.9.32 re-read covered collect ms only (docs/MEASUREMENTS.md).</summary>
    public bool EnginePartitionBoost { get; init; } = true;
    /// <summary>[Scene] CostWeights: culling's work split by each object's measured culling cost instead of a fixed
    /// estimate, so the tasks finish together. Measured +2.75 % FPS, p95 −4 %.</summary>
    public bool EngineCostWeights { get; init; } = true;
    /// <summary>[General] Beeps: the module's sound feedback (in-flight switch, test suite start and end).</summary>
    public bool EngineBeeps { get; init; } = true;
    /// <summary>[Model] ShadowInstancing, ShadowBatching and BigModelPages together: identical shadow casters in a
    /// cascade are drawn with one instanced draw, using instanced variants of DCS's own shadow vertex shader compiled in
    /// the background after DCS starts (about 2.5 min, nothing written to the DCS install). Verified texel-identical;
    /// turns itself off on any fault. Measured +2.8 % FPS. Also writes ShadowPlanAsync: the grouping is planned off the
    /// render thread (+1.9 % FPS, texel-identical). Also writes ShadowTextureSkip: shadow draws skip the texture sets
    /// their compiled shaders never read (masks from the same compile; depth-identical).</summary>
    public bool EngineShadowInstancing { get; init; } = true;
    /// <summary>[Model] AllocSlabs: per-thread slabs for the model data allocator (NGModel StructBufferManager), so
    /// culling threads stop contending for it. Measured +6 % FPS, p95 −9 %.</summary>
    public bool EngineModelAllocator { get; init; } = true;
    /// <summary>[Model] FrameHeapSlabs: per-thread blocks for DCS's per-frame memory heap (edCore TFrameMemoryHeap),
    /// falling back to the original near the end of the heap. Measured +1.5 % FPS, culling −9 %.</summary>
    public bool EngineFrameHeap { get; init; } = true;
    /// <summary>[Timing] TaskQueueClock: the frame-start drain of DCS's task queue (unlimited budget only) reads the
    /// cached clock. Works with or without <see cref="EngineShaderTimeCache"/>: the module keeps the cached time for either. Helps while the camera moves (render-thread drain
    /// 2.9 → 1.6 ms per frame in a fast synthetic flight).</summary>
    public bool EngineTaskQueueClock { get; init; } = true;
    /// <summary>[Texture] StreamDedupe: a texture-streaming request repeated for the same texture and size within the
    /// same 1 ms tick is skipped. Measured +2 % FPS.</summary>
    public bool EngineTextureDedupe { get; init; } = true;
    /// <summary>[Effects] SkipSameConstantBuffer: the effect system's SetConstantBuffer is skipped when that buffer is
    /// already set. With <see cref="EnginePlainCounter"/>: measured +3.6 % FPS.</summary>
    public bool EngineEffectBufferSkip { get; init; } = true;
    /// <summary>[D3D] SplitFilter: DCS's renderer sets D3D11 state (shaders, buffers, textures, samplers) it already has
    /// set; the repeat is skipped at DCS's own call sites. Verified exact live (362 frames, 0 mismatches); measured
    /// about CPU −1.2 %, +0.5 to 1 % FPS. Turns itself off after a DCS update. Also writes [Model] SrvTailTrim=1 (W-18): a
    /// texture list whose tail DCS already has bound is set without that tail. Exact live (0 mismatches in 5256 frames) and
    /// GO 2026-12-12 (2.9.33, run 20261212-0713, frame −0.107 ms [−0.214, −0.001], 12/12 pairs). Re-read every second.</summary>
    public bool EngineStateFilter { get; init; } = true;
    /// <summary>[D3D] ChainFast and ShaderFast (module defaults 7 and 3: faster terrain compute chains and wider shader
    /// grids, the same image). On writes nothing, so the module's defaults apply; off writes ChainFast=0 and
    /// ShaderFast=0, so someone isolating a problem can turn them off too (GitHub #28). Re-read every second.</summary>
    public bool EngineFastShaderPaths { get; init; } = true;
    /// <summary>[D3D] BillboardVbSpread=256 (Faster distant trees): DCS's distant SpeedTree billboards are drawn from a
    /// copy of their 720-byte vertex buffer with the vertices 256 bytes apart, so their vertex reads spread over the
    /// GPU's memory instead of one slice; the same bytes, the same image (each copy read back and compared once). Live
    /// A/B on the F-4E ramp: −0.83 ms of G-buffer GPU time per frame in the cockpit, −0.35 ms outside. Also writes
    /// [D3D] BillboardPrefilterCache=1: the spread's draw hook keeps the buffer sizes it has read in a larger 4-way table,
    /// so fewer draws go through IAGet* + GetDesc (exact: a miss takes the old path). It acts only inside the spread's
    /// hook. Live: non-inferior 2026-12-09 (2.9.32, run 20261209-1644, frame −0.082 ms [−0.206, +0.042], 12 pairs) and in
    /// the GO set of 2026-12-10 (2.9.33, run 20261210-1328 cum_ramp). On by default;
    /// off writes 0 for both. Re-read every second. Written to the profile only when changed (0.7.4 rejects unknown keys).</summary>
    [WrittenWhenChanged] public bool EngineBillboardSpread { get; init; } = true;
    [JsonIgnore] public bool UsesBillboardSpread => EngineBillboardSpread && EngineOptimizations;
    /// <summary>[D3D] BillboardPack=272 (Packed distant trees): on top of Faster distant trees, DCS's distant SpeedTree
    /// billboards and their flat shadows are drawn 16 per instance (272 = K16 + 256, the flat shadow pass; the module packs
    /// the flat shadows on NVIDIA adapters only; to an installed payload without flat packing a live write sends 16,
    /// <see cref="LiveSettings.FlatPackInstalled"/>) (a copy of DCS's own tree vertex shader with the instance id rebuilt, found
    /// in DCS's shader cache and proven byte-identical on DCS's own draw by stream output before it is used; the
    /// argument and mesh copies are read back and checked, and any difference turns it off for the session). Live A/B on
    /// top of the spread: −0.39 ms of G-buffer GPU time per frame in the cockpit on the F-4E ramp, −0.23 ms outside,
    /// −0.09 to −0.30 ms in low flight; the flat shadows another −0.165 ms (F-4E Germany) / −0.156 ms (F-14B) of flat
    /// shadow pass GPU time in the cockpit (2026-12-06). On by default; needs Faster distant trees (the module applies it only with the
    /// spread on); off writes 0. Also writes [D3D] BillboardPinAtCreation=1 (DCS's tree vertex buffers get a fast GPU
    /// address when they are created) and TreesByLimit=3: while the render thread limits the frame and the GPU has room, the
    /// packing's draw hook steps aside (the same image), and comes back when the GPU limits. Live 2026-12-14 (2.9.33, heavy
    /// Germany F-4E, FG off): frame −0.90 ms [−1.10, −0.70] with DLSS 5 off, −0.70 ms [−0.85, −0.54] with it on, 10 pairs
    /// each; with frame generation it stays as before. Re-read every second. Written to the profile only when changed
    /// (0.7.4 rejects unknown keys).</summary>
    [WrittenWhenChanged] public bool EngineBillboardPack { get; init; } = true;
    [JsonIgnore] public bool UsesBillboardPack => EngineBillboardPack && UsesBillboardSpread;
    /// <summary>[D3D] TreeCull=2 (Cull hidden distant trees, Q66): on top of Packed distant trees, right before a large batch of
    /// packed distant trees in a periphery view a compute shader leaves out the trees that cover no sample or lie behind
    /// the depth already drawn; the same image, bit for bit (native/dcsqvcull/notes/tree-cull.md). 2 = only while the GPU
    /// limits the frame (the module's own gate). Only with a tree shader the packing has committed to and the cull knows,
    /// and each new pixel shader and input layout proves itself first. Ramp 2026-12-17 (2.9.33): −0.34 ms of GPU in F1,
    /// −0.20 in F2; judged usable by the pilot 2026-12-21 after the combined flights. On by default since 0.8.
    /// Needs Packed distant trees, so it goes with TreesByLimit=3 as that writes it (the trees' hook steps aside while
    /// the render thread limits: no cull then). Off writes nothing. Re-read every second. Written to the profile only
    /// when changed (0.7.8 rejects unknown keys).</summary>
    [WrittenWhenChanged] public bool EngineTreeCull { get; init; } = true;
    [JsonIgnore] public bool UsesTreeCull => EngineTreeCull && UsesBillboardPack;
    /// <summary>[D3D] EmptyItemSkip=1 (Leave out empty terrain items): the module records DCS's terrain culling a few seconds at
    /// a time, proves which terrain item calls draw nothing within 250 m of where it recorded, checks DCS's call made twice
    /// against the call with those items left out (equal to the bit), and from then on leaves them out; one frame in 8 it
    /// reads back that their draw counts were 0 and ends itself for the session on any difference
    /// (native/dcsqvcull/notes/empty-items.md, "The lever"). Measured 2026-12-21 (2.9.34, F-4E parked): 0.9-1.2 ms of render
    /// thread a frame. Needs Skip duplicate texture requests (the items' texture requests go through it) and Faster terrain
    /// and shader paths (the culling chains are seen through their hooks): written only with both. Also writes
    /// EmptyItemSkipView=1 (items out of the view too: GO 2026-12-22, frame −0.53 ms [−0.71, −0.36]) and
    /// EmptyItemSkipFlight (<see cref="ConfigurationWriters.EmptyItemSkipFlight"/>). On by default since 0.8; off writes
    /// nothing. Re-read every second. Written to the profile only when changed (0.7.8 rejects unknown keys).</summary>
    [WrittenWhenChanged] public bool EngineEmptyItemSkip { get; init; } = true;
    [JsonIgnore] public bool UsesEmptyItemSkip => EngineOptimizations && EngineEmptyItemSkip && EngineTextureDedupe && EngineFastShaderPaths;
    /// <summary>[D3D] ComputeCull=2 (Leave out tiny terrain triangles, since 0.8): with Quad Views, the terrain's large draws in the
    /// periphery views are made without the triangles that touch no pixel, the same image
    /// (native/dcsqvcull/notes/compute-cull.md). 2 = only while the GPU limits the frame and 2 GB of video memory are
    /// free (the module's own gates). GO 2026-12-22: −0.21 ms of GPU [−0.32, −0.10]. It takes 156 MB of video memory, so
    /// null (the default, not saved) is automatic by the card's memory and what else the profile puts there
    /// (<see cref="VramAdvice.HasRoomForComputeCull"/>); true or false is the pilot's choice. The module must have it when
    /// DCS starts: only turning it off is live.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingNull)] public bool? EngineComputeCull { get; init; }
    /// <summary>On: the pilot's choice, or automatic (<see cref="EngineComputeCull"/> null) on a card with room for it.</summary>
    [JsonIgnore] public bool ComputeCullOn => EngineComputeCull ?? VramAdvice.HasRoomForComputeCull(this, GpuInfo.DcsAdapter?.MemoryBytes);
    /// <summary>Written: in the headset with Quad Views (it acts on the periphery views only), and with State filter, whose
    /// notes it reads and with which it was flown.</summary>
    [JsonIgnore] public bool UsesComputeCull => EngineOptimizations && EngineStateFilter && !Desktop && QuadViews != QuadProvider.None && ComputeCullOn;
    /// <summary>[ChainFast] AsubGpuGrid=1 (Faster object culling): DCS's addsubobjects culling kernel (about 9 dispatches
    /// a frame, each launched over its whole 60,000-parent buffer) is launched with a grid the GPU sizes to the parents
    /// actually present (DispatchIndirect, DCS's own shader and bindings); the groups no longer launched are the ones
    /// that exit before any read or write, so the result is the same (only the order of atomic appends, as between two
    /// stock runs). Identified by output on DCS's device, checked against DCS's own grid every few minutes (a difference
    /// turns it off). Live A/B: −0.4 ms of GPU per frame in flight, −0.8 to −1.1 ms on the ramp. On by default; off
    /// writes 0. Re-read every second. Written to the profile only when changed (0.7.4 rejects unknown keys).</summary>
    [WrittenWhenChanged] public bool EngineAsubGpuGrid { get; init; } = true;
    [JsonIgnore] public bool UsesAsubGpuGrid => EngineAsubGpuGrid && EngineOptimizations;
    /// <summary>[Shadows] CascadeCache: the far shadow cascades (about 70 to 1500 m) are drawn every few frames and reused
    /// in between. Measured −0.72 ms of GPU with a still camera (paused, 69 % reuse), but in flight it reuses 1-7 % of frames
    /// and costs +0.077 ms (live 2026-12-06, F-14B cockpit, run 20261206-0118). 0.16 % of shadow texels differ; distant tree shadows update about 11 times a
    /// second, so their wind sway can look stepped. Off by default; forced off with the engine switched off or in the
    /// Perception-only mode.</summary>
    public bool EngineShadowCache { get; init; }
    /// <summary>Ignored since 0.7: Three views ([Views] ThreeViews, the right periphery reused from the left eye) was parked
    /// after the headset test on 2026-11-21 (too many artefacts). Kept only so profiles saved with it still load; the app
    /// never writes the key (a developer can still set it by hand in DcsQvCull.ini).</summary>
    public bool EngineThreeViews { get; init; }
    /// <summary>[Water] SkipHiddenWater=3 (since 0.7, no-submit; the UI's experimental tag was removed in r12): DCS's water passes are not submitted for a view
    /// that earlier frames found dry (probed one frame in four). Not exact for a few frames when water comes into view.
    /// Off by default: its gain is not shown with the engine as it is now (docs/MEASUREMENTS.md). Always written, so a pilot's own on stays.</summary>
    public bool EngineWaterSkip { get; init; }
    [JsonIgnore] public bool UsesWaterSkip => EngineWaterSkip && EngineOptimizations;
    /// <summary>[DcsCpuOpt] in cpu-opt\DcsCpuOpt.ini (native/dcs-cpu-opt, CPU optimizations): ZlibInflateOpt,
    /// TerrainLookupOpt, TransportRouteOpt, LowPowerPacer and SoundCull, each off by default. Written to the profile only
    /// when changed (0.7.1 rejects unknown keys).</summary>
    [WrittenWhenChanged] public bool EngineCpuOptInflate { get; init; }
    [WrittenWhenChanged] public bool EngineCpuOptTerrain { get; init; }
    [WrittenWhenChanged] public bool EngineCpuOptGroundRoutes { get; init; }
    [WrittenWhenChanged] public bool EngineCpuOptLowPowerPacer { get; init; }
    [WrittenWhenChanged] public bool EngineCpuOptSoundCull { get; init; }

    /// <summary>The CPU optimizations run with or without Engine Optimizations (since 0.7.4): the module's Lua hook loads
    /// DcsCpuOpt.dll in its Perception-only mode too, and the module is installed for them (<see cref="EngineModuleRequired"/>).</summary>
    [JsonIgnore] public bool UsesCpuOptSoundCull => EngineCpuOptSoundCull && !BinauralAudio;
    [JsonIgnore] public bool UsesCpuOpt => EngineCpuOptInflate || EngineCpuOptTerrain ||
        EngineCpuOptGroundRoutes || EngineCpuOptLowPowerPacer || UsesCpuOptSoundCull;

    /// <summary>[D3D] EarlyShaders=3: bit 0 SSAO water skip (SSAO not computed on water pixels, where it adds nothing:
    /// proven bit-identical) and bit 1 hot-air idle skip (the heat-haze copy and compose passes skipped when no heat was
    /// drawn that frame: the stock picture). Small gains (about 0.23 ms on open sea, 0.02-0.08 ms for hot air), so one
    /// switch for both. On by default since the small exact levers round (2026-12-03: exact gains ship even when small);
    /// 0.7.0-0.7.4 wrote the key always (off by default then); the one-time update of the saved profiles at the first
    /// start turns their false on (pilot, 2026-12-05: <see cref="ProfileMigrations.IdleEffectSkipOn"/>).</summary>
    public bool EngineIdleEffectSkip { get; init; } = true;
    [JsonIgnore] public bool UsesIdleEffectSkip => EngineIdleEffectSkip && EngineOptimizations;
    /// <summary>[Model] ShadowRecorder: the shadow cascades' draws are recorded on 8 worker threads (D3D11 deferred
    /// contexts) instead of DCS's render thread; cascade 1 stays as DCS draws it. Verified texel-identical live;
    /// measured +3 to +5 % FPS, p95 −4 to −7 %, at 4-7 % more total CPU and about 30 MB of memory.</summary>
    public bool EngineShadowRecorder { get; init; } = true;
    /// <summary>[Model] GBufferRecorder: DCS's G-buffer model draws are recorded on worker threads (D3D11 deferred
    /// contexts) in DCS's exact order and replayed by DCS; segments whose textures changed are recorded again. Verified
    /// pixel-identical live; measured +22 to +24 % FPS on its own, at about 12 more worker threads.</summary>
    public bool EngineGBufferRecorder { get; init; } = true;
    /// <summary>[Model] RecordersEmulatedLists: the shadow and G-buffer recorders also run when the graphics driver has no
    /// D3D11 command lists (typically AMD Radeon), on the lists the D3D11 runtime emulates, with copy-based constant
    /// uploads. Tested on a Radeon RX 7900 XTX (GitHub #27): a whole flight without errors, about 7 % more FPS than with
    /// the recorders off; a smaller gain than with driver lists. Read when a recorder installs (DCS start), so it waits
    /// for the next launch. Null (the default since 0.7.1, not written to the profile): automatic, on for AMD-only graphics
    /// (<see cref="DcsVr.Core.EngineOptimizations.EmulatedListsAutoOn"/>) and off elsewhere, as in 0.7.0: an NVIDIA PC
    /// without command lists (MFAA, the integrated GPU, a hooking program) is untested on them, so it keeps 0.7.0's off
    /// with the advice, and the pilot can still turn it on. True or false: the pilot's choice. Profiles saved by 0.7.0 and
    /// earlier store false, their default, and become automatic once (<see cref="ProfileMigrations"/>). Written to
    /// DcsQvCull.ini only where it can matter (<see cref="DcsVr.Core.EngineOptimizations.EmulatedListsMatter(string?)"/>):
    /// a PC with driver command lists keeps its file unchanged.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingNull)] public bool? EngineRecordersEmulatedLists { get; init; }
    /// <summary>On: the pilot's choice, or automatic (<see cref="EngineRecordersEmulatedLists"/> null) on AMD-only graphics.</summary>
    [JsonIgnore] public bool RecordersEmulatedListsOn => EngineRecordersEmulatedLists ?? DcsVr.Core.EngineOptimizations.EmulatedListsAutoOn();
    /// <summary>It matters: <see cref="RecordersEmulatedListsOn"/> with Engine Optimizations and a recorder on.</summary>
    public bool UsesRecordersEmulatedLists => RecordersEmulatedListsOn && EngineOptimizations && (EngineShadowRecorder || EngineGBufferRecorder);
    /// <summary>[Model] PlainTriangleCounter: a statistics-only triangle counter updated without a locked instruction.</summary>
    public bool EnginePlainCounter { get; init; } = true;
    /// <summary>[Timing] CacheUs: how often the cached time is refreshed, in microseconds.</summary>
    public int EngineTimerRefreshUs { get; init; } = 1000;
    public const int EngineTimerRefreshMin = 250, EngineTimerRefreshMax = 2000;
    /// <summary>[Model] ShaderCachePrewarm: shader variants a DCS or app update made stale are compiled again from DCS's
    /// start on (usually still in the main menu), not only when a mission first draws them. Read once at payload start.</summary>
    public bool EngineShaderCachePrewarm { get; init; } = true;
    /// <summary>[Model] ShaderCompileWorkers: threads compiling shader variants; 0 = automatic (a quarter of the logical
    /// processors, 2 to 6). The page offers Auto, 2, 4 and 6. Read once at payload start.</summary>
    public int EngineShaderCompileWorkers { get; init; }
    public static readonly int[] EngineShaderCompileWorkerChoices = [0, 2, 4, 6];
    /// <summary>[Hotkeys] Toggle: switches the enabled engine optimizations off and back on in flight, to compare
    /// (one beep off, two beeps on). "virtual-key:modifiers" like the other in-flight keys; "Off" disables it.</summary>
    public string EngineToggleKey { get; init; } = NeuralHotkeys.EngineDefault;
    /// <summary>Developer mode ([Dev] in DcsQvCull.ini): the installed loader hot-reloads the payload from
    /// <see cref="EngineDevPayloadPath"/> and the module takes its settings from <see cref="EngineDevIniPath"/>, which
    /// replaces this profile's engine settings entirely. For working on the module; off by default.</summary>
    public bool EngineDevMode { get; init; }
    public string? EngineDevPayloadPath { get; init; }
    public string? EngineDevIniPath { get; init; }
    /// <summary>[General] Diagnostics: measurement hooks always installed instead of only while the test suite runs.</summary>
    public bool EngineDiagnosticHooks { get; init; }

    /// <summary>While DCS runs, the boost helper stops a desktop Tobii eye tracker's services (Tobii Experience and the
    /// Eye Tracker 5/4C runtime), which otherwise hold the Pimax headset's Tobii tracker, and starts them again when DCS
    /// exits (<see cref="TobiiDesktop"/>). Needs administrator rights (UAC at launch).</summary>
    public bool PauseTobiiDesktop { get; init; }

    /// <summary>Pupil shift (native/pupil_shift, an OpenXR layer at the top of the chain): each eye is rendered from where
    /// its pupil is for the current gaze instead of from one fixed eye point, which removes the perspective error on the
    /// cockpit and the image shift against the lens when the eyes turn. The gaze comes from the eye-tracked Quad Views,
    /// or, without Quad Views or with a fixed Quad Views focus, from the runtime's OpenXR eye gaze, which the layer reads
    /// itself (<see cref="UsesLayerOwnGaze"/>).</summary>
    public bool PupilShift { get; init; }
    /// <summary>Distance from the pupil to the eye's rotation centre (anatomy: about 10 to 11 mm).</summary>
    public double PupilShiftEyeRadiusMm { get; init; } = 10.5;
    /// <summary>Distance of the lens's virtual image. Not published by Pimax; pancake designs for 1.3" micro-OLED
    /// panels sit at 1 to 2 m. Only affects distant objects, and by less than 0.1 degree across that range.</summary>
    public double PupilShiftVirtualImageM { get; init; } = 1.5;
    /// <summary>Turns the correction off and on in flight, to compare (PupilShift.ini Toggle; the panel names it).</summary>
    public string PupilShiftToggleKey { get; init; } = NeuralHotkeys.PupilDefault;
    public const double PupilShiftEyeRadiusMin = 5, PupilShiftEyeRadiusMax = 15, PupilShiftVirtualImageMin = 0.5, PupilShiftVirtualImageMax = 5;
    /// <summary>The pupil correction runs: a VR flight in which the layer has a gaze (<see cref="UsesLayerGaze"/>).</summary>
    public bool UsesPupilShift => PupilShift && UsesLayerGaze;

    /// <summary>Periphery stability (bundled Quad Views; native/quadviews/dcsvr_perception.h, docs/PERCEPTION.md): a
    /// temporal low-pass on the periphery outside the focus area, against the shimmer its enlargement makes visible.
    /// The history follows the head's rotation and is clipped to the current neighbourhood against trails; saccades
    /// and gaps start it over. Works with a fixed or an eye-tracked focus.</summary>
    public bool PeripheryStability { get; init; }
    /// <summary>0 to 1: the filter's time constant as a share of <see cref="PeripheryStabilityMaxTauMs"/> (0.5 = 40 ms).
    /// More steadies more; on content that moves on its own (outside world while the aircraft rolls) it can leave a
    /// faint trail.</summary>
    public double PeripheryStabilityStrength { get; init; } = 0.5;
    public const double PeripheryStabilityMaxTauMs = 80;
    /// <summary>The pass runs: a VR flight with the bundled Quad Views (dcsvr_temporal); Pimax's own quad views have no
    /// such pass.</summary>
    public bool UsesPeripheryStability => PeripheryStability && !Desktop && UsesBundledQuadViews;
    /// <summary>The bundled Quad Views provider (no alternative provider folder): only it has DCS Control's passes.</summary>
    public bool UsesBundledQuadViews => QuadViews == QuadProvider.QuadViewsFoveated && string.IsNullOrWhiteSpace(QuadViewsLayerDirectory);
    /// <summary>Far depth (docs/FAR_DEPTH.md): more depth on distant scenery (about 50 m to 2 km), the cockpit exact. The
    /// bundled Quad Views shifts each eye's image with the depth DCS drew, which the engine module hands it. Off by default.</summary>
    public bool FarDepth { get; init; }
    public FarDepthPreset FarDepthPreset { get; init; } = FarDepthPreset.Default;
    /// <summary>Turns Far depth off and on in flight, to compare (bundled Quad Views' dcsvr_far_depth_toggle).</summary>
    public string FarDepthToggleKey { get; init; } = NeuralHotkeys.FarDepthDefault;
    /// <summary>It runs: a VR flight with the bundled Quad Views. The depth comes from the engine module, installed for it
    /// in its Perception-only mode when Engine Optimizations are off (<see cref="UsesEngineModule"/>).</summary>
    public bool UsesFarDepth => FarDepth && !Desktop && UsesBundledQuadViews;
    /// <summary>Depth boost (docs/PERCEPTION.md, docs/FIXATION_DEPTH.md), the dual camera: the world outside is rendered
    /// at a larger eye distance (<see cref="DepthBoostMode"/>), following where the eyes look and changing slowly, while
    /// the engine module draws the cockpit at the true eye distance (DcsQvCull.ini [Perception] CockpitTrueIpd=1). The
    /// fixation depth comes from DCS's depth buffer at the gaze (the engine module; with Engine Optimizations off it runs
    /// in its Perception-only mode) and from the two eyes' vergence, in the pupil shift layer. Off by default.</summary>
    public bool DepthBoost { get; init; }
    /// <summary>With Depth boost, the own aircraft's exterior seen from the cockpit (a helicopter's other crew station,
    /// a two-seater's front seat) is drawn at the true eye distance too ([Perception] CockpitTrueIpdOwnship=2); without
    /// it, it sits closer than it is. On by default. With it the app also writes [Perception] CockpitTrueIpdOwnshipOneRead=1
    /// (a small exact lever: the module's scan for it reads each scene item once instead of twice, the same result).</summary>
    public bool OwnAircraftTrueDepth { get; init; } = true;
    /// <summary>Realistic (default) or Enhanced; each has its own strength.</summary>
    public DepthBoostMode DepthBoostMode { get; init; } = DepthBoostMode.Realistic;
    /// <summary>Enhanced's render IPD scale while fixating far (from 50 m): 1.4 renders a 64 mm IPD as 89.6 mm.</summary>
    public double DepthBoostMax { get; init; } = 1.4;
    /// <summary>Realistic's render IPD scale from <see cref="DepthBoostFarFullM"/> on: 1.25 renders 64 mm as 80 mm.</summary>
    public double DepthBoostRealisticMax { get; init; } = 1.25;
    /// <summary>Realistic: normal depth up to this distance looked at (metres).</summary>
    public double DepthBoostFarStartM { get; init; } = 150;
    /// <summary>Realistic: the full strength from this distance looked at (metres); a log ramp between.</summary>
    public double DepthBoostFarFullM { get; init; } = 400;
    /// <summary>A fixation nearer than this is the cockpit (normal IPD); beyond twice this it is far.</summary>
    public double DepthBoostNearM { get; init; } = 1.5;
    /// <summary>Turns Depth boost off and on in flight ([DepthBoost] Toggle; the panel names it).</summary>
    public string DepthBoostToggleKey { get; init; } = NeuralHotkeys.DepthBoostDefault;
    public const double DepthBoostMaxMin = 1, DepthBoostMaxMax = 2, DepthBoostNearMin = 0.5, DepthBoostNearMax = 5;
    /// <summary>[DepthBoost] MinAglM: below this height above the ground (metres) Depth boost goes back to ×1, at its usual
    /// slow rate (no jump), and comes back above it plus a margin (25 %, at least 10 m), so a flare or a hover near it does
    /// not breathe. 0 (the default): off. The height comes from DCS's Lua through the engine module ([Perception]
    /// AltitudeExport=1, written with it, <see cref="UsesAltitudeGate"/>); without it (an export a server forbids) the gate
    /// stays open. Written to the profile only when set (0.7.2 rejects unknown keys).</summary>
    [WrittenWhenChanged] public double DepthBoostMinAglM { get; init; }
    public const double DepthBoostMinAglMax = 3000;
    /// <summary>Depth boost runs with its low-altitude gate: the engine module exports the height above the ground.</summary>
    [JsonIgnore] public bool UsesAltitudeGate => UsesDepthBoost && DepthBoostMinAglM > 0;
    public const double DepthBoostRealisticMaxMax = 1.5, DepthBoostFarStartMin = 50, DepthBoostFarStartMax = 1000, DepthBoostFarFullMax = 3000;
    /// <summary>Enhanced's fixed curve: normal depth at 3 m, the full strength from 50 m.</summary>
    public const double DepthBoostEnhancedStartM = 3, DepthBoostEnhancedFullM = 50;
    /// <summary>The strength of the selected mode.</summary>
    public double DepthBoostActiveMax => DepthBoostMode == DepthBoostMode.Enhanced ? DepthBoostMax : DepthBoostRealisticMax;
    /// <summary>Depth boost runs: only for a VR flight with eye-tracked Quad Views (unlike Pupil shift, it never takes the
    /// layer's own gaze, <see cref="UsesLayerOwnGaze"/>).</summary>
    public bool UsesDepthBoost => DepthBoost && !Desktop && QuadViews != QuadProvider.None && Gaze == GazeMode.EyeTracked;
    /// <summary>The pupil shift layer (it carries Pupil shift and Depth boost, and publishes the gaze for Visual realism)
    /// is deployed when any of them runs, for the per-view DLSS presets (<see cref="UsesDlssViewPresets"/>: it hides the
    /// driver's forced preset from DLSS; it loads before DCS starts its renderer, the engine module only after), and for
    /// the head pose of 3D audio's
    /// late head tracking (<see cref="UsesHeadPosePublish"/>; without the component, 3D audio runs without it).</summary>
    public bool UsesPerceptionLayer => PerceptionLayerRequired || UsesHeadPosePublish;
    /// <summary>A feature that cannot run without the layer wants it. The head pose alone does not: a distribution without
    /// the layer flies 3D audio with DCS's own head direction.</summary>
    [JsonIgnore] public bool PerceptionLayerRequired => UsesPupilShift || UsesDepthBoost || UsesGazePublish || UsesDlssViewPresets;
    /// <summary>The layer moves the eyes (Pupil shift or Depth boost), so it takes over DCS's custom IPD. Publishing the
    /// gaze alone moves nothing and leaves DCS's IPD as it is.</summary>
    public bool UsesLayerEyeDistance => UsesPupilShift || UsesDepthBoost;
    /// <summary>The engine module measures the scene depth at the gaze (DcsQvCull.ini [Perception] FixationDepth=1)
    /// whenever Depth boost runs, with or without the engine optimizations.</summary>
    public bool UsesFixationDepth => UsesDepthBoost;
    /// <summary>The engine module is installed: for Engine Optimizations, or for Depth boost's dual camera and scene
    /// depth, a Visual realism feature, Far depth's depth, DLSS improvements, the per-view DLSS presets, the CPU
    /// optimizations or frame generation's cockpit exports (mask, depth, DCS's motion vectors, Sharp HUD) alone, in its
    /// Perception-only mode ([General] PerceptionOnly=1: none of the engine
    /// optimizations, no test suite or engine keys). 3D headphone audio and Even lights are part of the module too.</summary>
    public bool UsesEngineModule => EngineModuleRequired || UsesEvenLights || (FrameGen != FrameGeneration.Off && !Desktop);
    /// <summary>A feature the pilot turned on that cannot run without the module wants it. Frame generation's exports and
    /// Even lights (on by default) alone do not: without the component (a development distribution) the flight goes
    /// without them.</summary>
    [JsonIgnore] public bool EngineModuleRequired => EngineOptimizations || UsesHeadFocus || UsesDepthBoost || UsesVisualRealism || UsesFarDepth || UsesBinauralAudio ||
        UsesAnyDlssImprovement || UsesDlssViewPresets || UsesCpuOpt || UsesMenuHangarUnload;
    /// <summary>The eye distance DCS renders with. Headset (default): the IPD the headset measured or was set to, the
    /// realistic one; DCS's custom IPD is turned off while the profile is applied. DcsCustom: DCS's own custom IPD as it
    /// is (the pupil shift layer applies it itself when it runs). Manual: <see cref="EyeDistanceMm"/>. VR flights only;
    /// Back to stock DCS puts DCS's options back.</summary>
    public EyeDistanceSource EyeDistance { get; init; } = EyeDistanceSource.Headset;
    /// <summary>Manual's eye distance in millimetres.</summary>
    public double EyeDistanceMm { get; init; } = 64;
    public const double EyeDistanceMin = 50, EyeDistanceMax = 80;

    // Visual realism (the engine module's [Color], [ColorFix], [ColorEnhanced] and [VrFx], re-read by DCS about every
    // second). Every default is the module's own, and everything is off: a profile without these properties loads as off.
    /// <summary>[Color] Mode. Off by default.</summary>
    public ColorMode ColorMode { get; init; }
    /// <summary>[Color] PanelGamut (engine module R111): 0 off, 1 sRGB mapped to the Crystal Super's wider panel gamut
    /// (about DCI-P3), 2 half of that. Works with Fix and Enhanced; HUD and MFD symbology are not affected. Off by default.</summary>
    public int PanelGamut { get; init; }
    /// <summary>[Color] ModeKey: cycles Off, Fix and Enhanced in flight (1, 2 or 3 beeps). Off by default.</summary>
    public string ColorModeKey { get; init; } = NeuralHotkeys.ColorModeDefault;
    /// <summary>[ColorFix]: exposure offset (EV), extra exposure at night only (EV), scene-linear saturation, golden-hour
    /// warmth (0 to 1) and the eye-like adaptation's time constants towards bright and dark (s; 0 = DCS's own only).</summary>
    public double ColorFixExposureEv { get; init; }
    public double ColorFixNightEv { get; init; }
    public double ColorFixSaturation { get; init; } = 1;
    public double ColorFixWarmth { get; init; }
    public double ColorFixAdaptBright { get; init; }
    public double ColorFixAdaptDark { get; init; }
    /// <summary>[ColorEnhanced]: the same keys with Enhanced's own defaults.</summary>
    public double ColorEnhancedExposureEv { get; init; }
    public double ColorEnhancedNightEv { get; init; }
    public double ColorEnhancedSaturation { get; init; } = 1.15;
    public double ColorEnhancedWarmth { get; init; } = 0.35;
    public double ColorEnhancedAdaptBright { get; init; } = 0.4;
    public double ColorEnhancedAdaptDark { get; init; } = 1.5;
    /// <summary>[ColorEnhanced] NightVision (Enhanced only): at night dim areas lose color and turn blue-grey, as rod vision
    /// does; lights and lit symbology keep their color. On inside Enhanced by default.</summary>
    public bool NightVision { get; init; } = true;
    public double NightVisionStrength { get; init; } = 0.8;
    public double NightVisionBlue { get; init; } = 0.4;
    public double NightVisionBlur { get; init; } = 0.25;
    /// <summary>Light levels (cd/m²) of full night and full day vision; day at least 4 times night.</summary>
    public double NightVisionScotopic { get; init; } = 0.005;
    public double NightVisionPhotopic { get; init; } = 5;
    /// <summary>[ColorEnhanced] Glare (Enhanced only): a soft halo around very bright lights. On inside Enhanced by default.</summary>
    public bool Glare { get; init; } = true;
    public double GlareStrength { get; init; } = 0.35;
    public double GlareThresholdEv { get; init; } = 3.5;
    /// <summary>The wide halo's size in degrees of view.</summary>
    public double GlareRadius { get; init; } = 5;
    public double GlareStreak { get; init; } = 0.3;
    /// <summary>[VrFx] GazeDof: things nearer or farther than where you look go slightly soft. It needs the gaze the pupil
    /// shift layer publishes from the eye-tracked Quad Views focus (<see cref="UsesGazeDof"/>). Off by default.</summary>
    public bool GazeDof { get; init; }
    public double GazeDofStrength { get; init; } = 0.5;
    public double GazeDofMaxArcmin { get; init; } = 6;
    public bool GazeDofSaccadeRelease { get; init; } = true;
    public int GazeDofSettleMs { get; init; } = 120;
    public int GazeDofFadeInMs { get; init; } = 250;
    public double GazeDofToleranceD { get; init; } = 0.3;
    public double GazeDofFoveaGuardDeg { get; init; } = 2;
    /// <summary>0 = estimated from the scene's brightness, else 2 to 8 mm.</summary>
    public double GazeDofPupilMm { get; init; }
    /// <summary>[VrFx] GVision: grey-out, tunnel vision, blackout and red-out under G (the G comes from DCS's export
    /// through the module's Lua hook). Off by default.</summary>
    public bool GVision { get; init; }
    public double GVisionStrength { get; init; } = 1;
    public bool GVisionUseGaze { get; init; } = true;
    public bool GVisionRedout { get; init; } = true;
    /// <summary>The sustained G of a full blackout (7.5: g-suit and straining).</summary>
    public double GVisionTolerance { get; init; } = 7.5;
    public GVisionMode GVisionMode { get; init; }

    // 3D headphone audio (docs/BINAURAL_AUDIO.md): the engine module's [Audio] section, every key re-read in flight. Off
    // by default; a profile without these properties loads as off with the defaults below (binaural_config.h kKeys).
    // Each is written to the profile only when it differs from its default ([WrittenWhenChanged]), as the frame
    // generation Fine-tune keys: a profile that never changed them is one 0.7.0 opens (it refuses keys it does not know).
    /// <summary>[Audio] Binaural: DCS's left/right panning of the mono 3D sounds of the world and the cockpit is replaced
    /// by HRTF rendering (direction per ear: time, level and the ear's own colouring), so sounds come from front, back,
    /// above. Radio and intercom stay as DCS plays them. For headphones; on a monitor too (with head tracking). Off by
    /// default; Launch DCS installs the engine module for it, in its Perception-only mode when Engine Optimizations are off.</summary>
    [WrittenWhenChanged] public bool BinauralAudio { get; init; }
    /// <summary>[Audio] Hrtf: "default" (the generic SADIE II KU100 set embedded in the module) or the name of a set
    /// imported from the pilot's own SOFA file (<see cref="HrtfLibrary"/>). Any value, also a hand-edited one, is held as
    /// the module reads it (<see cref="Binaural.NormalizeHrtfName"/>): null or any case of "default" is the generic set, a
    /// name is trimmed.</summary>
    [WrittenWhenChanged] public string BinauralHrtf { get => _binauralHrtf; init => _binauralHrtf = Binaural.NormalizeHrtfName(value); }
    private readonly string _binauralHrtf = Binaural.DefaultHrtf;
    /// <summary>[Audio] HeadCircumferenceCm: the head size the time difference between the ears is scaled to (48 to 66;
    /// 54, 57 and 60 are Small, Medium and Large).</summary>
    [WrittenWhenChanged] public double HeadCircumferenceCm { get; init; } = Binaural.HeadCircumferenceDefault;
    /// <summary>[Audio] LateHeadTracking: the head followed at audio rate between DCS frames, from the head pose the pupil
    /// shift layer publishes (PupilShift.ini [HeadPose] Publish=1, VR only). On by default.</summary>
    [WrittenWhenChanged] public bool BinauralLateHeadTracking { get; init; } = true;
    /// <summary>[Audio] NearField: sources nearer than about 2 m (the cockpit) rendered per ear. On by default.</summary>
    [WrittenWhenChanged] public bool BinauralNearField { get; init; } = true;
    /// <summary>[Audio] MaxObjects: the most sounds rendered in 3D at once (the loudest); the rest keep DCS's panning.</summary>
    [WrittenWhenChanged] public int BinauralMaxObjects { get; init; } = Binaural.MaxObjectsDefault;
    /// <summary>[Audio] LevelTrimDb: level of the 3D sounds only, against DCS's own mix.</summary>
    [WrittenWhenChanged] public double BinauralLevelTrimDb { get; init; }
    /// <summary>[Audio] CpuBudgetPercent: the share of each audio block 3D audio may use before it renders fewer sounds.</summary>
    [WrittenWhenChanged] public int BinauralCpuBudgetPercent { get; init; } = Binaural.CpuBudgetDefault;
    /// <summary>[Audio] ExcludeContexts: DCS sound context ids (0 to 7, comma separated) left to DCS's panning. Profile file
    /// only (for diagnosis: which id is which is only known from a live log); written only when set.</summary>
    [WrittenWhenChanged] public string? BinauralExcludeContexts { get; init; }
    /// <summary>[Audio] LogVoices: a per-sound CSV next to the module's log, for diagnosis. Off by default.</summary>
    [WrittenWhenChanged] public bool BinauralLogVoices { get; init; }
    /// <summary>[Audio] CockpitSpace (docs/COCKPIT_SPACE.md): the cockpit's early reflections and a short shared tail around
    /// the 3D sounds, so they are heard outside the head. 0 Off (today's dry 3D sound, bit for bit), 1 Subtle (default),
    /// 2 Normal, 3 Strong. Only with 3D audio on.</summary>
    [WrittenWhenChanged] public int CockpitSpace { get; init; } = Binaural.CockpitSpaceDefault;
    /// <summary>[Audio] CockpitSpaceFamily: "auto" (the module picks it from the aircraft flown) or a family id (bubble,
    /// framed, helicopter, warbird, transport, generic). Held as written: trimmed, lower case, blank is "auto".</summary>
    [WrittenWhenChanged] public string CockpitSpaceFamily { get => _cockpitSpaceFamily; init => _cockpitSpaceFamily = Binaural.NormalizeCockpitFamily(value); }
    private readonly string _cockpitSpaceFamily = Binaural.CockpitFamilyAuto;
    /// <summary>[Audio] CockpitSpaceCanopy: an open canopy opens the space (less reflection and tail). On by default.</summary>
    [WrittenWhenChanged] public bool CockpitSpaceCanopy { get; init; } = true;
    /// <summary>[Hotkeys] AudioToggle: switches 3D audio off and back on in flight, to compare (DCS's own panning while
    /// off). "virtual-key:modifiers"; "Off" disables it.</summary>
    [WrittenWhenChanged] public string AudioToggleKey { get; init; } = NeuralHotkeys.AudioDefault;
    /// <summary>3D audio runs: on, in VR or on a monitor (it needs no headset).</summary>
    [JsonIgnore] public bool UsesBinauralAudio => BinauralAudio;
    /// <summary>The pupil shift layer publishes the head pose for 3D audio's late head tracking: a VR flight with both on.</summary>
    [JsonIgnore] public bool UsesHeadPosePublish => UsesBinauralAudio && BinauralLateHeadTracking && !Desktop;
    /// <summary>The audio in-flight key is in use.</summary>
    [JsonIgnore] public bool UsesAudioToggleKey => UsesBinauralAudio && NeuralHotkeys.TryParse(AudioToggleKey ?? NeuralHotkeys.AudioDefault, out var key) && !key.IsOff;

    /// <summary>The color mode hotkey is set (it can switch to any mode in flight).</summary>
    public bool UsesColorModeKey => !Desktop && NeuralHotkeys.TryParse(ColorModeKey ?? NeuralHotkeys.ColorModeDefault, out var key) && !key.IsOff;
    /// <summary>The module's color modes run, or can be switched on in flight: VR flights only (the module replaces the
    /// tone map of the headset's views).</summary>
    public bool UsesColorMode => !Desktop && (ColorMode != ColorMode.Off || UsesColorModeKey);
    /// <summary>A VR flight with an eye-tracked Quad Views focus: the pupil shift layer has a gaze to work with.</summary>
    public bool UsesEyeTrackedVr => !Desktop && QuadViews != QuadProvider.None && Gaze == GazeMode.EyeTracked;
    /// <summary>The pupil shift layer reads the gaze itself, with no eye-tracked Quad Views focus to take it from: without
    /// Quad Views, or with a fixed Quad Views focus ([PupilShift] QuadViewsFixedFocus=1), on the Pimax runtime or the
    /// Sboys route (SteamVR with the Sboys driver offers XR_EXT_eye_gaze_interaction too, DeploymentPlanner), whose
    /// standard OpenXR eye gaze it reads (docs/PUPIL_SHIFT.md, harness scenarios xr_gaze and qv_fixed_xr_gaze). Without
    /// a gaze from it the eyes stay at rest. Not flown yet. Depth boost keeps needing eye-tracked Quad Views.
    /// On another SteamVR headset only with an eye-tracked focus chosen: that is where its pilot says it tracks the eyes.</summary>
    [JsonIgnore] public bool UsesLayerOwnGaze => !Desktop && (Runtime is RuntimeKind.Pimax or RuntimeKind.SboysSteamVr) && (!OnSteamVrHeadset || Gaze == GazeMode.EyeTracked) && (QuadViews == QuadProvider.None || Gaze == GazeMode.Fixed);
    /// <summary>A VR flight in which the pupil shift layer has a gaze: eye-tracked Quad Views, or its own.</summary>
    [JsonIgnore] public bool UsesLayerGaze => UsesEyeTrackedVr || UsesLayerOwnGaze;
    /// <summary>Gaze DoF runs: it needs the gaze, which the pupil shift layer publishes for the module (with Depth boost,
    /// or its [PupilShift] PublishGaze for Visual realism alone).</summary>
    public bool UsesGazeDof => GazeDof && UsesLayerGaze;
    public bool UsesGVision => GVision && !Desktop;
    /// <summary>The pupil shift layer publishes the gaze for the engine module ([PupilShift] PublishGaze=1): for Gaze DoF,
    /// and for G vision's tunnel following the eyes.</summary>
    public bool UsesGazePublish => UsesGazeDof || (UsesGVision && GVisionUseGaze && UsesLayerGaze);
    /// <summary>Any Visual realism feature runs, so the engine module is installed for it (<see cref="UsesEngineModule"/>).</summary>
    public bool UsesVisualRealism => UsesColorMode || UsesGazeDof || UsesGVision;

    /// <summary>The engine optimizations module runs the prefetch fix ([Prefetch] Mode in DcsQvCull.ini), also in
    /// Optimizations only and when DCS starts from Steam or a shortcut.</summary>
    public bool UsesPrefetchFix => EngineOptimizations && BoostPrefetch != PrefetchFix.Off;
    /// <summary>The boost helper is started with DCS: for CPU Boost, Free VRAM before flight or the monitor mode.</summary>
    public bool UsesBoostHelper => CpuBoost || FreeVram || UsesLowerMonitor || UsesTobiiPause;
    /// <summary>The desktop Tobii pause is for a Pimax next to a desktop tracker, never with <see cref="Desktop"/>.</summary>
    public bool UsesTobiiPause => PauseTobiiDesktop && !Desktop && OnPimaxHeadset;
    /// <summary>The monitor mode and the small DCS window are for the desktop mirror of a VR flight, never with
    /// <see cref="Desktop"/>, where they would shrink the game itself.</summary>
    public bool UsesLowerMonitor => LowerMonitor && !Desktop;
    public bool UsesSmallDcsWindow => SmallDcsWindow && !Desktop;
    /// <summary>The boost helper starts elevated: CPU Boost's administrator option, or pausing the desktop Tobii services.</summary>
    public bool BoostHelperElevated => (CpuBoost && BoostElevated) || UsesTobiiPause;
    /// <summary>Foveated Super Resolution actually runs: only in stereo, without Quad Views.</summary>
    public bool UsesFoveatedDlss => FoveatedDlss && QuadViews == QuadProvider.None;
    public bool UsesCheeky => UsesFoveatedDlss || NeuralRendering;
    public bool UsesQuadFocus => UsesCheeky && QuadViews == QuadProvider.QuadViewsFoveated && QuadFocusAdapter;
    /// <summary>The profile runs DCS Control's build of Cheeky (components/cheeky-focus): DLSS 5, with Quad Views or without.
    /// Foveated Super Resolution alone keeps the release's host and runtime (components/cheeky).</summary>
    [JsonIgnore] public bool UsesOwnCheeky => UsesQuadFocus || NeuralRendering;
    /// <summary>Central DLSS 5 area actually written to Cheeky: only with the focus adapter and DLSS 5 on.</summary>
    public bool UsesCentralNeuralArea => UsesQuadFocus && NeuralRendering && NeuralFocusArea < 100;
    public bool UsesNeuralEdgeFade => UsesQuadFocus && NeuralRendering && NeuralFocusArea >= 100 && QuadNeuralEdgeFade && QuadEdgeBlend > 0;
    /// <summary>Cheeky NrTransitionWidth for <see cref="UsesNeuralEdgeFade"/>: the Quad Views fade band (2 x the edge
    /// blending, in focus radii), at most Cheeky's 0.45 (wide enough for Quad Views' own band).</summary>
    public double NeuralEdgeFeather => Math.Min(0.45, 2 * QuadEdgeBlend);
    /// <summary>What a launch runs: with <see cref="Desktop"/> (Optimizations only) the VR features are off, whatever the
    /// profile keeps for the next VR flight; otherwise the profile itself.</summary>
    /// <remarks>Engine Optimizations on with no part on (<see cref="EnginePartsOn"/>, GitHub #34): launched as with them off,
    /// so no hook, loader, payload or ini is installed for nothing (or the module runs Perception-only for another feature).
    /// Turning a part on changes the plan, so the next Apply or Launch installs the module again.</remarks>
    public VrProfile ForLaunch()
    {
        var launch = Desktop
            ? this with { QuadViews = QuadProvider.None, NeuralRendering = false, FoveatedDlss = false, FrameGen = FrameGeneration.Off, QuadFocusAdapter = false, PauseTobiiDesktop = false }
            : this;
        return launch.EngineOptimizations && !launch.EnginePartsOn ? launch with { EngineOptimizations = false } : launch;
    }
    /// <summary>Engine Optimizations on with nothing for the module to run: every part, GPU saving, the prefetch fix and the
    /// developer options off (GitHub #34's "0 of 0 on"). The page says "nothing to run"; the launch is as with them off.</summary>
    [JsonIgnore] public bool EngineNothingToRun => EngineOptimizations && !EnginePartsOn;
    /// <summary>A part of Engine Optimizations that only the module runs with PerceptionOnly=0 is on and does something: the CPU
    /// parts, the GPU savings, the terrain prefetch fix (Skip or Observe), Diagnostic hooks or Developer mode. Packed distant
    /// trees counts only with Faster distant trees (it is written 0 without). Beeps, the in-flight key, the timer refresh and the shader cache settings only tune
    /// those parts; the CPU optimizations, 3D audio, the DLSS options and the VR features run without Engine Optimizations
    /// (Perception-only).</summary>
    [JsonIgnore] public bool EnginePartsOn =>
        EngineShaderTimeCache || EngineTaskQueueClock || EnginePartitionBoost || EngineCostWeights || EngineShadowInstancing || EngineModelAllocator || EngineFrameHeap
        || EngineTextureDedupe || EngineEffectBufferSkip || EngineStateFilter || EngineFastShaderPaths || EngineBillboardSpread
        || EngineAsubGpuGrid || EngineShadowCache || EngineWaterSkip || EngineIdleEffectSkip || EngineShadowRecorder
        || EngineGBufferRecorder || EnginePlainCounter || BoostPrefetch != PrefetchFix.Off || EngineDiagnosticHooks || EngineDevMode;
    /// <summary>Engine Optimizations run in DCS with this profile (<see cref="ForLaunch"/>): what the Engine page, its
    /// test suite and the in-flight key follow.</summary>
    [JsonIgnore] public bool EngineRuns => ForLaunch().EngineOptimizations;
    public override string ToString() => Name;
}

/// <summary>A read-only list of names that compares by its items, so profiles holding equal lists stay equal records
/// (after a JSON round trip, a copy or a fresh default).</summary>
public sealed class NameList(IEnumerable<string>? names) : IReadOnlyList<string>, IEquatable<NameList>
{
    private readonly string[] _names = names?.ToArray() ?? [];
    public string this[int index] => _names[index];
    public int Count => _names.Length;
    public IEnumerator<string> GetEnumerator() => ((IEnumerable<string>)_names).GetEnumerator();
    System.Collections.IEnumerator System.Collections.IEnumerable.GetEnumerator() => GetEnumerator();
    public bool Equals(NameList? other) => other is not null && _names.SequenceEqual(other._names, StringComparer.Ordinal);
    public override bool Equals(object? obj) => obj is NameList other && Equals(other);
    public override int GetHashCode() { var hash = new HashCode(); foreach (var name in _names) hash.Add(name, StringComparer.Ordinal); return hash.ToHashCode(); }
}
public sealed record ValidationIssue(string Code, IssueSeverity Severity, string Message);
/// <param name="ExcludedEntries">Archive entries never extracted. Cheeky's version.dll fallback loader is excluded:
/// Microsoft Defender flags it (Trojan:Win32/Posilod.CA!cl, cloud heuristic) and dxgi.dll alone is sufficient.</param>
public sealed record ComponentPackage(string Id, string Version, string ArchiveName, string Url, string Sha256, string License, string SourceUrl, IReadOnlyList<string>? ExcludedEntries = null);
public sealed record FileFact(string Path, bool Exists, string? Version, string? Sha256);
public sealed record LayerFact(string Scope, string ManifestPath, bool Enabled, string? Name, string? LibraryPath, bool LibraryExists);
public sealed record DriverFact(string Name, string Directory, bool LibraryExists, bool Blocked, string? Version = null);
public sealed record InventorySnapshot
{
    public DateTimeOffset CapturedAt { get; init; } = DateTimeOffset.UtcNow;
    public string? DcsExecutable { get; init; }
    public string? OptionsPath { get; init; }
    public string? ActiveRuntime { get; init; }
    public string? PimaxRuntime { get; init; }
    public string? SteamVrRuntime { get; init; }
    /// <summary>Virtual Desktop's OpenXR runtime manifest (VDXR, virtualdesktop-openxr.json); null when not installed.</summary>
    public string? VirtualDesktopRuntime { get; init; }
    /// <summary>Meta's own OpenXR runtime manifest (the Link software, oculus_openxr_64.json); null when not installed.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingNull)] public string? MetaRuntime { get; init; }
    public string? PimaxVersion { get; init; }
    /// <summary>The active OpenXR runtime's name when it is neither Pimax's nor SteamVR's (Varjo, Meta, Virtual Desktop,
    /// Windows Mixed Reality…); null for those two or when none is registered.</summary>
    public string? OtherOpenXrRuntime => OpenXrRuntimeNames.Other(ActiveRuntime);
    public bool DcsRunning { get; init; }
    public TrackingKind Tracking { get; init; }
    public IReadOnlyList<FileFact> Files { get; init; } = [];
    public IReadOnlyList<LayerFact> Layers { get; init; } = [];
    public IReadOnlyList<DriverFact> Drivers { get; init; } = [];
    public IReadOnlyDictionary<string, string> DcsSettings { get; init; } = new Dictionary<string, string>();
    public IReadOnlyList<string> Observations { get; init; } = [];
    public IReadOnlyList<string> LimiterProcesses { get; init; } = [];
    public string? AutoexecPath { get; init; }
    public string? AutoexecMaxFps { get; init; }
    public bool AutoexecPacingUnknown { get; init; }
    /// <summary>autoexec.cfg sets HUD_MFD_after_DLSS = true (DCS draws the HUD and MFDs after DLSS, so DLSS 5 never
    /// smears them); null when there is no autoexec.cfg.</summary>
    public bool? AutoexecHudAfterDlss { get; init; }
}

/// <summary>A part of DLSS improvements (<see cref="VrProfile.DlssImprovements"/>): everything the app knows about it in
/// one place. <see cref="DlssParts.All"/> drives the engine module's [DLSS] lines (ConfigurationWriters), the live table
/// (LiveSettings), the profile's JSON rule and migration (JsonData), Last flight (LastFlight, DiagnosticsRan) and the
/// interface's Parts fold (sent to the page as window.dcsCatalog), so a new part is one entry here plus its profile
/// property.</summary>
/// <param name="Json">The profile property's JSON name (profile.json, the interface's field id).</param>
/// <param name="Get">The part's own switch.</param>
/// <param name="Set">The profile with the part's switch set.</param>
/// <param name="PreviewDefault">Its default in the 0.7.4 preview builds (30ed7cc) that wrote a part only when it differed
/// from that default: a profile with "dlssImprovements" and without this key had this value.</param>
/// <param name="IniKey">The engine module's [DLSS] key.</param>
/// <param name="IniOn">The value written while the part runs.</param>
/// <param name="IniOff">The value written while DLSS improvements run and the part is off; null: not written (the
/// module's default is off).</param>
/// <param name="IniComment">The comment above the key, without "(live)".</param>
/// <param name="Live">The module applies it in flight; false: DCS's next mission load (the DLSS creation flags).</param>
/// <param name="Label">The interface's label: it names the trouble it removes.</param>
/// <param name="Help">The interface's one-line help.</param>
/// <param name="SummaryName">Its name in the module's "dlss repair: summary" line; null: none (auto exposure).</param>
/// <param name="LogCounters">Its own work counters in that line (key=value tokens): the part worked when any of them is above 0.</param>
public sealed record DlssPart(string Json, Func<VrProfile, bool> Get, Func<VrProfile, bool, VrProfile> Set, bool PreviewDefault,
    string IniKey, string IniOn, string? IniOff, string IniComment, bool Live, string Label, string Help,
    string? SummaryName, IReadOnlyList<string> LogCounters)
{
    /// <summary>Its value in a new profile.</summary>
    public bool Default => Get(new VrProfile());
}

public static class DlssParts
{
    /// <summary>The parts in the order of the [DLSS] lines (the engine module's test fixtures pin it, native/dcsqvcull/test/app_ini).</summary>
    public static IReadOnlyList<DlssPart> All { get; } =
    [
        new("dlssAutoExposure", p => p.DlssAutoExposure, (p, v) => p with { DlssAutoExposure = v }, false,
            "ForceAutoExposure", "1", null, "DLSS works out the exposure itself", false,
            "DLSS auto exposure", "DLSS sets the exposure itself.",
            null, []),
        new("dlssEdgeRepair", p => p.DlssEdgeRepair, (p, v) => p with { DlssEdgeRepair = v }, true,
            "EdgeRepair", "1", null, "Trails behind canopy frames and aircraft: what a nearer object just uncovered, from the current frame", true,
            "Canopy frame and aircraft trails", "Cuts down the trail of copies that canopy frames and aircraft leave behind when you turn your head.",
            "edge trails", ["applied"]),
        // Always written (0 when off); the module's own default is 0 as well.
        new("dlssLightMotion", p => p.DlssLightMotion, (p, v) => p with { DlssLightMotion = v }, true,
            "EdgeRepairLightMotion", "1", "0", "Lights and afterburner flames take the motion of the aircraft they sit on", true,
            "Light and afterburner trails", "Lights and afterburner flames move with the aircraft instead of leaving dots behind.",
            "light motion", ["lightinj"]),
        new("dlssEdgeRepairEffects", p => p.DlssEdgeRepairEffects, (p, v) => p with { DlssEdgeRepairEffects = v }, true,
            "EdgeRepairParticles", "25", null, "Wing vapour and LERX vortices take the motion of their aircraft", true,
            "Wing vapour trails", "Wing vapour and LERX vortices move with the aircraft instead of smearing behind it.",
            "wing vapour", ["vapourdraws", "vapourdepth"]),
        new("dlssEdgeRepairGlass", p => p.DlssEdgeRepairGlass, (p, v) => p with { DlssEdgeRepairGlass = v }, true,
            "EdgeRepairGlass", "10", null, "The edges of the cockpit glass move with the cockpit, not with the world outside", true,
            "Cockpit glass trails", "The edges of the canopy and HUD glass move with the cockpit when you turn your head.",
            "cockpit glass", ["glassdraws"]),
    ];

    /// <summary>The parts as the interface builds its Parts fold from them (window.dcsCatalog.dlssParts): those that work in
    /// flight first, then the one applied at the next mission (auto exposure).</summary>
    public static IEnumerable<object> Catalog => All.OrderBy(p => !p.Live).Select(p => new { json = p.Json, label = p.Label, help = p.Help, live = p.Live, @default = p.Default });
}

/// <summary>The tables the interface builds controls from before its first state arrives, as the script the app runs in
/// the page before any of the page's own (WebHost): window.dcsCatalog = { dlssParts }.</summary>
public static class PageCatalog
{
    public static string Script => "window.dcsCatalog=" + JsonSerializer.Serialize(new { dlssParts = DlssParts.Catalog }) + ";";
}

/// <summary>A profile setting written to the JSON only when it differs from a new profile's value (JsonData), so a
/// profile that never changed a setting new since 0.7.0 is one 0.7.0 opens.</summary>
[AttributeUsage(AttributeTargets.Property)]
public sealed class WrittenWhenChangedAttribute : Attribute;

public static class JsonData
{
    /// <summary>The first whole number in <paramref name="json"/> the page cannot hold exactly (past 2^53 - 1, where a
    /// JavaScript number rounds), as "path = digits"; null when there is none. Such a value has to travel as a string
    /// (<see cref="DcsInstance.StartTicks"/>). Numbers written with a fraction or an exponent are approximate by intent.</summary>
    public static string? UnsafeInteger(string json)
    {
        using var document = JsonDocument.Parse(json);
        return UnsafeInteger(document.RootElement, "$");
    }

    private static string? UnsafeInteger(JsonElement element, string path)
    {
        switch (element.ValueKind)
        {
            case JsonValueKind.Object:
                foreach (var property in element.EnumerateObject())
                    if (UnsafeInteger(property.Value, path + "." + property.Name) is { } inside) return inside;
                return null;
            case JsonValueKind.Array:
                var index = 0;
                foreach (var item in element.EnumerateArray())
                    if (UnsafeInteger(item, path + "[" + (index++).ToString(System.Globalization.CultureInfo.InvariantCulture) + "]") is { } inside) return inside;
                return null;
            case JsonValueKind.Number:
                var text = element.GetRawText();
                if (text.AsSpan().IndexOfAny('.', 'e', 'E') >= 0) return null;
                // Past 64 bits it is no long: unsafe all the same.
                return System.Numerics.BigInteger.Abs(System.Numerics.BigInteger.Parse(text, System.Globalization.CultureInfo.InvariantCulture)) > DcsInstance.MaxPageInteger ? path + " = " + text : null;
            default: return null;
        }
    }

    public static JsonSerializerOptions Options { get; } = Create(withProfileConverter: true);

    private static JsonSerializerOptions Create(bool withProfileConverter)
    {
        var options = new JsonSerializerOptions
        {
            WriteIndented = true,
            PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
            UnmappedMemberHandling = JsonUnmappedMemberHandling.Disallow,
            Converters = { new JsonStringEnumConverter(allowIntegerValues: false) },
            TypeInfoResolver = new System.Text.Json.Serialization.Metadata.DefaultJsonTypeInfoResolver { Modifiers = { OmitAtDefault } }
        };
        if (withProfileConverter) options.Converters.Add(new VrProfileConverter(Create(withProfileConverter: false)));
        return options;
    }

    /// <summary>A <see cref="VrProfile"/> property marked <see cref="WrittenWhenChangedAttribute"/> is written only when it
    /// differs from the value a new profile has (also when that is not the type's default: 57 cm, true).</summary>
    private static void OmitAtDefault(System.Text.Json.Serialization.Metadata.JsonTypeInfo info)
    {
        if (info.Type != typeof(VrProfile)) return;
        var defaults = new VrProfile();
        var dlssBlock = DlssParts.All.Select(p => p.Json).Append(JsonNamingPolicy.CamelCase.ConvertName(nameof(VrProfile.DlssImprovements))).ToHashSet(StringComparer.Ordinal);
        foreach (var property in info.Properties)
            if (property.AttributeProvider is System.Reflection.PropertyInfo member && member.IsDefined(typeof(WrittenWhenChangedAttribute), false))
            {
                var initial = member.GetValue(defaults);
                property.ShouldSerialize = dlssBlock.Contains(JsonNamingPolicy.CamelCase.ConvertName(member.Name))
                    ? (owner, value) => !Equals(value, initial) || DlssBlockWritten((VrProfile)owner)
                    : (_, value) => !Equals(value, initial);
            }
    }

    /// <summary>The DLSS switches of the first 0.7.4 preview builds (JSON names): separate, off by default and written only
    /// when on; the edge repair also moved the lights.</summary>
    private static readonly string[] OldDlssKeys = ["dlssAutoExposure", "dlssEdgeRepair", "dlssEdgeRepairEffects", "dlssEdgeRepairGlass"];
    /// <summary>DLSS improvements' switch or a part differs from its default: the switch and every part are then written
    /// (false included). A profile without "dlssImprovements" is therefore at the defaults or from before the switch, and
    /// one with it names every part, so a later change of a part's default never changes what a saved profile had.</summary>
    private static bool DlssBlockWritten(VrProfile p)
    {
        var d = new VrProfile();
        return p.DlssImprovements != d.DlssImprovements || DlssParts.All.Any(part => part.Get(p) != part.Get(d));
    }

    /// <summary>DLSS improvements as the pilot had them, from three generations of profile files.
    /// <list type="bullet">
    /// <item>With "dlssImprovements" (the 0.7.4 preview builds from 30ed7cc, and this version): a part that is not written
    /// takes its <see cref="DlssPart.PreviewDefault"/>, the default of the builds that wrote a part only when it differed
    /// from it. So a profile saved there with the switch on and every part at that build's default keeps auto exposure
    /// off, although a new profile has it on. This version writes every part with the switch (and every profile JSON the
    /// app passes around has every part, <see cref="ProfileNode"/>), so nothing is missing then.</item>
    /// <item>Without it, and with one of the separate switches of the first 0.7.4 preview builds on (off by default,
    /// written only when on): the master switch is on, the light motion follows the edge repair (its part then), and every
    /// part keeps the value it had (a part not written was off; vapour and glass ran only with the edge repair).</item>
    /// <item>Without it and with none of those on: the new defaults. The switch was off (nothing of it ran), and turning it
    /// on gives every part (this also covers a preview profile at every default, whose parts had other defaults
    /// then).</item>
    /// </list>
    /// Remove after 0.8 (noted 2026-12-01), with <see cref="OldDlssKeys"/> and <see cref="DlssPart.PreviewDefault"/>: only
    /// the unreleased 0.7.4 trial builds wrote these profiles.</summary>
    public static VrProfile MigrateDlssImprovements(VrProfile profile, JsonElement root)
    {
        if (root.ValueKind != JsonValueKind.Object) return profile;
        if (root.TryGetProperty("dlssImprovements", out _))
        {
            foreach (var part in DlssParts.All)
                if (!root.TryGetProperty(part.Json, out _) && part.Get(profile) != part.PreviewDefault) profile = part.Set(profile, part.PreviewDefault);
            return profile;
        }
        bool On(string key) => root.TryGetProperty(key, out var v) && v.ValueKind == JsonValueKind.True;
        if (!OldDlssKeys.Any(On)) return profile;
        return profile with
        {
            DlssImprovements = true, DlssAutoExposure = On("dlssAutoExposure"), DlssEdgeRepair = On("dlssEdgeRepair"), DlssLightMotion = On("dlssEdgeRepair"),
            // Before, vapour and glass ran only with the edge repair: a part that ran nothing then stays off.
            DlssEdgeRepairEffects = On("dlssEdgeRepairEffects") && On("dlssEdgeRepair"), DlssEdgeRepairGlass = On("dlssEdgeRepairGlass") && On("dlssEdgeRepair"),
        };
    }

    /// <summary>Settings earlier versions saved and this one no longer has: the self-reported limiter, its FPS and the
    /// runtime motion smoothing (preflight lists them as checks you do yourself), the experimental consent and the Sboys
    /// driver folder (the registered driver is used), and Depth boost's transition choice and its key (the dual camera
    /// only moves the depth gradually), the headset tracking (detected, never a setting: it lives on the inventory), and
    /// the derived "usesThreeViews" an earlier 0.7 build saved before Three views was parked, and the derived values earlier 0.7
    /// builds saved and no longer write ([JsonIgnore]: 0.6.6, the release before 0.7, refuses a key it does not know, and these were new in 0.7).
    /// "frameGenFocusLayer", the Focus layer choice of earlier 0.7 builds: foveated frame generation now always sends the
    /// focus as Opaque focus (ConfigurationWriters.QuadViews), whatever an older draft or preset chose. "engineReleaseIdleDlss"
    /// (Free unused DLSS memory, removed in 0.7: on DCS 2.9.31 it released nothing) and its derived "usesReleaseIdleDlss".
    /// "frameGenOcclusionFill" (Fill around moving aircraft, OFXR dcs_motion_occlusion_fill: in the 0.7.1 development
    /// builds only, removed before release: in flight it never fired in the cockpit view and made the external view's
    /// halo worse by day; saved as Off / WithSharpHud / Always,
    /// earlier as a bool), "frameGenOcclusionFillOverHud" (its second bool in the first dev builds).
    /// Dropped when a profile loads, in any casing.</summary>
    private static readonly HashSet<string> ObsoleteProfileKeys = new(["evenLights", "externalLimiter", "externalLimiterFps", "runtimeReprojection",
        "experimentalAcknowledged", "sboysDriverDirectory", "depthBoostTransition", "depthBoostTransitionKey", "tracking",
        "usesThreeViews", "usesQuadSaccadeTail", "usesQuadLostGazeEase", "usesWaterSkip", "usesIdleEffectSkip", "engineModuleRequired",
        "usesLayerOwnGaze", "usesLayerGaze", "quadSaccadeHoldMs", "quadSaccadeMaxExtend", "frameGenFocusLayer",
        "engineReleaseIdleDlss", "usesReleaseIdleDlss", "frameGenOcclusionFill", "frameGenOcclusionFillOverHud"], StringComparer.OrdinalIgnoreCase);

    /// <summary>Reads a profile with the plain options, without the <see cref="ObsoleteProfileKeys"/> (unknown keys are
    /// refused), then marks a profile saved without "foveaSource" (written before the setting existed) as using its own
    /// focus values instead of silently switching it to Pimax Play.</summary>
    private sealed class VrProfileConverter(JsonSerializerOptions plain) : JsonConverter<VrProfile>
    {
        public override VrProfile Read(ref Utf8JsonReader reader, Type typeToConvert, JsonSerializerOptions options)
        {
            using var document = JsonDocument.ParseValue(ref reader);
            var profile = (document.RootElement.ValueKind == JsonValueKind.Object && document.RootElement.EnumerateObject().Any(p => ObsoleteProfileKeys.Contains(p.Name))
                ? JsonSerializer.Deserialize<VrProfile>(WithoutObsoleteKeys(document.RootElement), plain)
                : document.Deserialize<VrProfile>(plain)) ?? throw new JsonException("The profile is empty.");
            if (document.RootElement.ValueKind == JsonValueKind.Object && !document.RootElement.TryGetProperty("foveaSource", out _))
                profile = profile with { FoveaSource = FoveaSource.Profile };
            // Periphery DLSS preset K (offered until 0.7) loads as E. M is offered
            // again (fg-ghosting: the transformer model keeps less of old frames than E behind canopy frames).
            if (profile.PeripheryDlssPreset is PeripheryDlssPreset.K) profile = profile with { PeripheryDlssPreset = PeripheryDlssPreset.E };
            // The DLSS card's separate switches of the earlier 0.7.4 preview builds become DLSS improvements and its parts.
            profile = MigrateDlssImprovements(profile, document.RootElement);
            // Without Developer options the developer-only settings load at their safe values (VrProfile.ForPilots).
            return MigrateCloseApps(profile.ForPilots(), document.RootElement.ValueKind == JsonValueKind.Object && document.RootElement.TryGetProperty("freeVram", out _));
        }
        public override void Write(Utf8JsonWriter writer, VrProfile value, JsonSerializerOptions options) => JsonSerializer.Serialize(writer, value, plain);

        private static byte[] WithoutObsoleteKeys(JsonElement profile)
        {
            using var stream = new MemoryStream();
            using (var writer = new Utf8JsonWriter(stream))
            {
                writer.WriteStartObject();
                foreach (var property in profile.EnumerateObject())
                    if (!ObsoleteProfileKeys.Contains(property.Name)) property.WriteTo(writer);
                writer.WriteEndObject();
            }
            return stream.ToArray();
        }
    }

    /// <summary>The CPU Boost "Close when DCS starts" list became Free VRAM before flight. A profile saved before
    /// (<paramref name="hasFreeVram"/> false) keeps doing what it did: the same names are closed when CPU Boost was on,
    /// apps that do not close are ended, nothing is reopened. Names left in the old list of a newer profile join the
    /// Free VRAM list. The old list is always empty afterwards.</summary>
    public static VrProfile MigrateCloseApps(VrProfile profile, bool hasFreeVram)
    {
        var old = profile.BoostCloseApps.Where(n => !string.IsNullOrWhiteSpace(n)).Select(n => n.Trim()).ToArray();
        if (old.Length == 0) return profile.BoostCloseApps.Count == 0 ? profile : profile with { BoostCloseApps = [] };
        if (!hasFreeVram)
            return profile with { FreeVram = profile.CpuBoost, FreeVramApps = old.Distinct(StringComparer.OrdinalIgnoreCase).ToArray(), FreeVramForce = true, FreeVramReopen = false, BoostCloseApps = [] };
        return profile with { FreeVramApps = profile.FreeVramApps.Concat(old).Distinct(StringComparer.OrdinalIgnoreCase).ToArray(), BoostCloseApps = [] };
    }

    /// <summary>The profile settings written only when they differ from their default ([JsonIgnore(WhenWritingDefault)],
    /// [JsonIgnore(WhenWritingNull)] or [WrittenWhenChanged]: profile.json leaves them out at their default, so 0.7.0 still
    /// opens it), camelCase, each with its default as JSON.</summary>
    private static readonly (string Name, System.Text.Json.Nodes.JsonNode? Default)[] WrittenWhenSet = [.. typeof(VrProfile).GetProperties()
        .Where(p => p.IsDefined(typeof(WrittenWhenChangedAttribute), false) || p.GetCustomAttributes(typeof(JsonIgnoreAttribute), false).OfType<JsonIgnoreAttribute>()
            .Any(a => a.Condition is JsonIgnoreCondition.WhenWritingDefault or JsonIgnoreCondition.WhenWritingNull))
        .Select(p => (JsonNamingPolicy.CamelCase.ConvertName(p.Name), JsonSerializer.SerializeToNode(p.GetValue(new VrProfile()), p.PropertyType, Options)))];
    /// <summary>A profile as a JSON object with every setting, those written only when set included at their defaults, so
    /// two profiles compare and merge setting by setting (Live mode: a setting turned off is false, not missing).</summary>
    public static System.Text.Json.Nodes.JsonObject ProfileNode(VrProfile profile)
    {
        var node = System.Text.Json.Nodes.JsonNode.Parse(Serialize(profile))!.AsObject();
        foreach (var (name, value) in WrittenWhenSet)
            if (!node.ContainsKey(name)) node[name] = value?.DeepClone();
        return node;
    }

    public static string Serialize<T>(T value) => JsonSerializer.Serialize(value, Options);
    public static T Deserialize<T>(string text) => JsonSerializer.Deserialize<T>(text, Options)
        ?? throw new InvalidDataException("The JSON document is empty.");
}

public static class ProfilePresets
{
    public static IReadOnlyList<VrProfile> All { get; } = [
        new(),
        new() { Id = "pimax-framegen", Name = "Pimax · Quad Views + framegen", FrameGen = FrameGeneration.Nvidia },
        new() { Id = "sboys-framegen", Name = "Sboys · Quad Views + framegen", Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Nvidia },
        new() { Id = "pimax-neural", Name = "Pimax · DLSS 5 + framegen (no Quad Views)", QuadViews = QuadProvider.None, FrameGen = FrameGeneration.Nvidia, FoveatedDlss = true, NeuralRendering = true },
        new() { Id = "sboys-neural", Name = "Sboys · DLSS 5 + framegen (no Quad Views)", Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.None, FrameGen = FrameGeneration.Nvidia, FoveatedDlss = true, NeuralRendering = true },
        new() { Id = "pimax-combined", Name = "Pimax · DLSS 5 + framegen + Quad Views", QuadViews = QuadProvider.QuadViewsFoveated, QuadFocusAdapter = true, FrameGen = FrameGeneration.Nvidia, NeuralRendering = true },
        new() { Id = "sboys-combined", Name = "Sboys · DLSS 5 + framegen + Quad Views", Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated, QuadFocusAdapter = true, FrameGen = FrameGeneration.Nvidia, NeuralRendering = true },
        HeadsetRoute.WithQuest3Focus(new() { Id = "vd-quadviews", Name = "Quest 3 VD · Quad Views (fixed focus)", Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.QuadViewsFoveated })
    ];
}
