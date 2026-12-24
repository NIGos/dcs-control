#include "dlss_keys.h"  // the [DLSS] edge repair / injection keys: defaults and ranges (one table)
// [Diag] BlackBox's default (G3): 0 until its cost is measured at <= 0.02 ms per frame offline (then 1; the key turns it
// off). main/diag.inc.
constexpr int kBlackBoxDefault = 0;
// [Log] FrameBudget's default (audit 2026-12-14 T2 + T3: diag_kit.h fbud, main/diag.inc): 0 until its self cost (the
// line's self_us) is measured in flight at <= 20 us per frame (the ship-on limit); then 1, the key turns it off.
constexpr int kFrameBudgetDefault = 0;
// [Contract] Enable's default (contract_frame.h, main/contract_tick.inc): 0 since the native audit 2026-12-08 (I4). Its taps
// cost 1.44 us per frame offline (QV_CONTRACT_PERF), but the whole contract (every tap, the worker's tick and the shared
// block) costs 20-30 us per frame in flight, and nothing reads it by default: Enable=1 turns it on (diagnostics).
constexpr int kContractDefault = 0;
struct Config {
  // Defaults below equal LoadConfig's ini fallbacks (an empty or missing ini
  // gives the same configuration as a fresh Config).
  bool enabled = false;          // [Cull] Enabled (peripheral exclusion: opt-in)
  bool debugHole = false;
  bool perceptionOnly = false;   // [General] PerceptionOnly (see g_perceptionOnly)
  // Fraction of the focus image (per axis, about its centre) that may be
  // excluded from the periphery. <0 = derive from Quad-Views-Foveated edge
  // smoothing: only the area where the focus layer is fully opaque.
  double keepFraction = -1.0;
  double safetyNdc = 0.05;       // extra NDC border kept when deriving it
  double nativeKeepFraction = 0.35;  // used when QVFR is not loaded (runtime-native quad views)
  double saccadeDeg = 1.0;       // gaze-in-head motion per frame treated as a saccade
  int saccadeHoldFrames = 6;     // frames without exclusion after a saccade
  double focusRatio = 0.80;      // focus half-angle must be below ratio * peripheral
  double apexTolerance = 0.02;   // metres between focus and peripheral eye position
  int collectThreadsMax = 0;     // 0 = leave DCS default
  int statsIntervalSec = 10;     // [Log] StatsIntervalSec: the "stats:" line (10 since the overhead audit 2026-12-08, was 2)
  int dumpViews = 0;             // [Log] DumpViews: view dumps to the log, formatted on the render thread at the first 3D frame (~700 lines, 1-2 ms once; 0 since the overhead audit 2026-12-08, 1 before)
  int benchBlocks = 24;          // A/B benchmark: number of blocks (even)
  int benchBlockSec = 5;
  double benchSettleSec = 1.0;   // ignored time at the start of each block
  int benchAutoStartSec = 0;     // >0: start automatically this long after quad views appear
  int benchThreadsB = 12;
  int profileSeconds = 20;
  int profileThreads = 24;
  int profilePeriodMs = 2;
  bool profilePayload = false;   // [Profile] Payload: also list every function of our payload per thread (rt-audit v2)
  bool suiteProfile = false;
  bool suiteSelfTest = false;
  bool suiteBenchPartition = false;
  bool suiteBenchIsolation = false;
  bool suiteBenchTimerRes = false;
  bool diagnostics = false;      // measurement hooks always on
  int toggleVk = 122;            // [Hotkeys] Toggle, default Alt+Shift+F11
  int toggleMods = 6;
  bool developerKeys = false;    // Ctrl+Alt+F8/F9/F10/F12/PgUp/PgDn
  bool shadowTight = false;      // tighter cascade caster culling (shadow_tight.h)
  bool shadowDebugInvert = false;
  double shadowMarginFrac = 0.03;
  double shadowMarginMin = 2.0;
  double shadowFloorY = -1000.0;  // lowest visible receiver height (m)
  bool suiteBenchShadow = false;
  bool allocSlabs = false;       // [Model] AllocSlabs, per-thread slabs for NGModel's instance-data allocator
  int slabBytes = 4096;
  bool suiteBenchAllocSlabs = false;
  bool texDedupe = false;        // [Texture] StreamDedupe
  bool suiteBenchTexDedupe = false;
  bool suiteBenchEngine = true;   // all measured optimizations vs parts off, module loaded (R107: default 1, as shipped)
  int motionSeconds = 60;         // run_motion.flag recording length
  bool suiteQuick = true;  // R107: default 1, as shipped
  bool triPlain = false;          // [Model] PlainTriangleCounter
  bool suiteBenchTriPlain = false;
  bool cbSkip = false;            // [Effects] SkipSameConstantBuffer
  bool suiteBenchCbSkip = false;
  bool suiteBenchMicro = false;
  bool costWeights = false;       // [Scene] CostWeights
  bool suiteBenchCostWeights = false;
  bool suiteTerrain = false;
  bool cbUploadSkip = false;      // [Effects] SkipSameConstantUpload
  bool suiteBenchCbUpload = false;
  bool pacerLowPower = false;     // [General] LowPowerPacer
  int pacerTimeoutUs = 10;
  bool suiteBenchPacer = false;
  bool motionSweep = false;       // [Suite] MotionSweep: synthetic head yaw during run_motion.flag
  bool motionProfile = false;
  bool motionTaxi = false;        // [Suite] MotionTaxi
  bool taskClock = false;         // [Timing] TaskQueueClock
  bool frameHeapSlabs = false;    // [Model] FrameHeapSlabs
  bool shadowTexSkip = true;      // [Model] ShadowTextureSkip (shadow_tex.h; masks from shadow_inst compiles)
  bool suiteBenchShadowTex = false;  // [Suite] BenchShadowTex
  bool suiteBenchTexTable = false;   // [Suite] BenchTexTable (texture dedupe table layout)
  bool suiteBenchBigPages = false;   // [Suite] BenchBigPages
  bool bigPages = true;              // [Model] BigModelPages (big_pages.h)
  bool parUpload = false;            // [Model] ParallelUpload (par_upload.h)
  bool suiteBenchParUpload = false;  // [Suite] BenchParallelUpload
  bool directUpload = false;            // [Model] DirectUpload (direct_upload.h, R16)
  bool suiteDirectUploadVerify = false;  // [Suite] DirectUploadVerify
  bool suiteBenchDirectUpload = false;   // [Suite] BenchDirectUpload
  bool motionCounters = true;        // [Suite] MotionCounters
  bool shadowInst = true;            // [Model] ShadowInstancing (shadow_inst.h: compiles the instanced shadow VS variants)
  bool suiteShadowInstCompile = false;  // [Suite] ShadowInstCompile
  bool suiteGBufferInstCompile = false;  // [Suite] GBufferInstCompile (R13 stage 1: main-pass model_vs variants)
  bool suiteGBufferTexCount = false;     // [Suite] GBufferTexCount (R14 lead 3: unread G-buffer texture sets)
  bool terrainPrefetch = false;          // [D3D] TerrainPrefetch (terrain_slots.h, live): the terrain item list read ahead with prefetch instructions, exact; no app key
  int terrainPrefetchAhead = 16;         // [D3D] TerrainPrefetchAhead: items ahead (1..32)
  int terrainPrefetchSpanSec = 0;        // [D3D] TerrainPrefetchSpanSec (measure only, live): seconds per "terrain span:" line, 0 = no clock, no line
  bool suiteCbShareCount = false;        // [Suite] CbShareCount (cb_share_count.h, live, measure only): constant uploads repeated in a frame, ns per upload
  bool suiteFxApplyCount = false;        // [Suite] FxApplyCount (R14 lead 4: same-pass FX Apply counter)
  bool suitePerEyePassCensus = false;    // [Suite] PerEyePassCensus (per_eye_pass.h: shader-cache census, file reads only)
  bool suiteDirectUploadCount = false;   // [Suite] DirectUploadCount (R16 gates G1-G3 for direct page upload)
  bool suiteSrvSpanCount = false;        // [Suite] SrvSpanCount (R15 F2: setShaderResources identical-tail counter)
  bool suiteJoinTailCount = false;       // [Suite] JoinTailCount (R15 F3: render-thread chunk tail at the culling join)
  bool suiteShadowRecCount = false;      // [Suite] ShadowRecCount (R17 S0: shadow recorder counters)
  bool suiteGBufferRecCount = false;     // [Suite] GBufferRecCount (R18 S0: G-buffer recorder counters and gates)
  bool suiteForwardRecCount = false;     // [Suite] ForwardRecCount (R21 S0: SimplePassData recorder counters and gates)
  int suiteForwardSplit = 0;             // [Suite] ForwardSplit: seconds between "fwd split:" lines while flying (fwd_split.h; 0 = off)
  bool suiteGpuPassTiming = false;       // [Suite] GpuPassTiming (gpu_pass_timing.h: GPU ms and context ops per pass)
  bool suiteGpuPassStats = false;        // [Suite] GpuPassStats (with GpuPassTiming: pipeline statistics and samples passed per pass)
  // [Suite] GpuPassTimingMode (audit 2026-12-14 Codex 1.6 B): kGptModeFull (0, default: GpuPassTiming as before, with
  // its context-op hooks) or kGptModeTimestamps (1, or the word "timestamps": timestamps at the pass boundaries only;
  // no context-table hook, so cockpit ipd, colour, far depth and the masks run as in an untimed flight).
  int suiteGpuPassTimingMode = 0;
  int suiteGapAttrib = 0;                // [Suite] GapAttrib (gap_attrib.h: between-pass GPU gap attribution, seconds; 0 = off)
  int suiteGapAttribCalEvery = 40;       // [Suite] GapAttribCalEvery (frames between GPU clock calibrations; 0 = none)
  bool suiteGapAttribDump = false;       // [Suite] GapAttribDump (1 = gap_passes.csv in the dev folder: pass intervals on the QPC clock)
  bool gapDev = false;                   // [GapDev] Enable: DEVELOPMENT ONLY (gap_ablate.h / gap_run.h: draw classes and ablation by gap_plan.txt), default 0
  int peripheralLodScale = 0;            // [Model] PeripheralLodScale (periph_lod.h: LOSSY prototype, periphery instancer LOD factors x percent/100; 0 = off)
  int suitePeriphLodTiming = 0;          // [Suite] PeriphLodTiming (periph_lod.h: GPU timing OFF/ON x percent; 0 = off)
  int suitePeriphLodImage = 0;           // [Suite] PeriphLodImage (periph_lod.h: frames of final per-view images per configuration; 0 = off)
  bool suiteBenchPeripheralLod = false;  // [Suite] BenchPeripheralLod (bench mode 32, scale = PeriphLodTiming or 50)
  std::wstring dlssPeripheryPreset;      // [DLSS] PeripheryPreset (dlss_views.h, R122: LOSSY opt-in; "" / 0 = off, nothing installed; A-F, J-M or the NGX number)
  std::wstring dlssFocusPreset;          // [DLSS] FocusPreset (R122: 0 = the focus keeps DCS's / the driver's preset; with or without PeripheryPreset)
  bool dlssIgnoreDriverPreset = false;   // [DLSS] IgnoreDriverPreset (R122: hide the driver profile's forced preset from DLSS; only before NGX starts)
  bool dlssReplayLegacy = false;         // [DLSS] ReplayLegacy (perf-ground 2026-12-03, dev: the DLSS mask replays as before R1-R2, for A/Bs)
  bool dlssReplayVerify = false;         // [DLSS] ReplayVerify (dev, live: the mask replays' reused state, RtLeanOff 8192, checked against fresh reads; differences counted, one line per 10 s)
  bool dlssReplayLean = true;            // [DLSS] ReplayLean (dev, live, default 1, flown GO 2026-12-14: the replays reuse DCS's targets while proven unchanged; dlss_masks.h g_replayLean)
  bool dlssInstrument = false;           // [DLSS] Instrument (R130, dev: read-only DLSS feature lifetime counters and summaries; 0 = nothing installed)
  bool dlssReleaseIdleSets = false;      // [DLSS] ReleaseIdleSets (R132, opt-in: release DCS's never-again-evaluated DLSS sets; 0 = nothing installed)
  bool dlssForceAutoExposure = false;    // [DLSS] ForceAutoExposure (DLSS computes the exposure itself; applies at the next feature creation)
  // [DLSS] EdgeRepair* (dlss_keys.h: one value per dkeys::Id, each clamped by the loader as it reads it): EdgeRepair
  // (dlss_repair.h: the world just uncovered by the cockpit, after DLSS; 1 replace from the current frame, 3 clip into
  // its colour box, 2 painted, diagnosis), its tunings Frames, Strength, DepthRatio, FlatFrames, Lights, and the
  // injection before DLSS: Inject (0 off), InjectReach, LightMask (every mask of DCS's draws), LightMotion (lights and
  // afterburner flames), Particles (attached alpha effects), Glass (cockpit glass edges).
  dkeys::Values dlss;
  int dlssReleaseAfterEvals = 300;       // [DLSS] ReleaseAfterEvals (R132: N evaluations of each newest-set handle before a release; 100..1000000)
  bool cascadeCache = false;             // [Shadows] CascadeCache (cascade_cache.h, R33: PROTOTYPE far-cascade static depth cache; 0 = off, nothing installed)
  uint32_t cascadeCacheMask = 0xc;       // [Shadows] CascadeCacheMask: cascades by CascadeShadowPass number (bit 2 = about 70-370 m, bit 3 = about 370-1500 m; bit 0 always refreshes: its unsnapped box is never seen)
  int cascadeCacheMaxAge = 4;            // [Shadows] CascadeCacheMaxAge: frames one capture may serve (1 = refresh every frame)
  int cascadeCacheMarginPct = 3;         // [Shadows] CascadeCacheMarginPct: window margin per side, percent of DCS's cascade extent
  int cascadeCacheVerify = 0;            // [Shadows] CascadeCacheVerify: compare every Nth reuse with a full redraw (test only; 0 = off)
  bool cascadeCacheNear = false;         // [Shadows] CascadeCacheNear (live; acts only with CascadeCache=1): reuse while the sun moved less than 1/256 shadow texel since the capture. NOT exact: tree sway and turning / swinging scenery parts in far shadows can be up to MaxAge frames old
  bool suiteCascadeCacheTiming = false;  // [Suite] CascadeCacheTiming (cascade_cache.h: GPU timing OFF/ON/OFF/ON/OFF, 5 s each)
  uint32_t chainFast = 7;                // [D3D] ChainFast (chain_fast.h, R34: shorter culling chains; bit 0 calcoffsets, bit 1 calccounters, bit 2 airflow offsets; default 7; 0 = off, nothing installed)
  bool suiteChainFastTiming = false;     // [Suite] ChainFastTiming (chain_fast.h: GPU timing OFF/ON/OFF/ON/OFF, 5 s each)
  int suiteChainFastVerify = 0;          // [Suite] ChainFastVerify: seconds of same-frame checks against the stock kernels (0 = off)
  int suiteChainDeriveCensus = 0;        // [Suite] ChainDeriveCensus (chain_derive.h, audit A2/B4: focus chain = filtered periphery chain? measure only; seconds per log line, 0 = off)
  int suiteChainDeriveCensusMB = 24;     // [Suite] ChainDeriveCensusMB: mainBuffer bytes read back per view (1-256 MB)
  uint32_t earlyShaders = 0;             // [D3D] EarlyShaders (early_shaders.h, 0.7: bit 0 SSAO water skip on DCS's SSAO shaders identified at bind time; bit 1 hot-air idle skip (copy / compose passes not run when every HotAirPass of the frame drew nothing); bits 2-4 reserved, refused; default 0 = nothing installed)
  bool threeViews = false;               // [Views] ThreeViews (three_views.h, 0.7: right periphery = strip + cockpit, the bundled Quad Views fills the rest; default 0)
  double threeViewsStripNdc = 0.55;      // [Views] ThreeViewsStripNdc (0.2-0.9): the right periphery's world is drawn for NDC x >= it
  int threeViewsIsolate = 0;             // [Views] ThreeViewsIsolate (dev bitmask, default 0): 1 no post-transparent depth, 2 no engine fill, 4 no terrain chain narrowing, 8 no motion target record, 16 terrain planes in our own constant buffer instead of DCS's
  int threeViewsKeyVk = 0, threeViewsKeyMods = 0;  // [Views] ThreeViewsKey (vk:mods, default 0:0 = none): toggles it in flight
  bool farGroundShade = false;           // [Views] FarGroundShade (view_fix.h, live): flat far ground no longer shadows itself in the periphery
  bool sunGlare = false;                 // [Views] SunGlare (view_fix.h, live): the focus's sun glare is covered as in the periphery, no edge at its border
  bool lampLight = false;                // [Views] LampLight (view_fix.h, live): the periphery's lamps get the focus's brightness
  int suiteThreeViewsTiming = 0;         // [Suite] ThreeViewsTiming: OFF / ON pairs (0 = off), [Suite] WaterSkipTimingFrames frames per block
  int billboardVbSpread = 0;             // [D3D] BillboardVbSpread (vb_spread.h, "Faster distant trees": the SpeedTree billboard draws' 720-byte VB rebound to a copy with this stride, 72..4096 multiple of 4; the app writes 256 on, 0 off; default 0 = nothing installed)
  uint32_t billboardVbSpreadPasses = 5;  // [D3D] BillboardVbSpreadPasses: bit 0 G-buffer passes, bit 1 cascade passes, bit 2 the flat shadow pass (default 5 = G-buffer + flat shadows, live GO 2026-12-05/06: F-14B -0.27 ms, F-4E Germany -0.37 ms GPU; the cascades are unmeasured; live)
  uint32_t billboardVbSpreadTimePasses = 0;  // [D3D] BillboardVbSpreadTimePasses (measure only): passes timed / counted with a timing bit, the spread off in them
  uint32_t billboardVbSpreadTiming = 0;  // [D3D] BillboardVbSpreadTiming (measure only): bit 0 GPU ms of the selected passes, bit 1 of each billboard draw (the draw hook is in at BillboardVbSpread=0 too)
  int billboardVbSpreadLogSec = 60;      // [D3D] BillboardVbSpreadLogSec: seconds per "vb spread:" summary line (2..3600, default 60)
  int billboardVbSpreadBlock = 0;        // [D3D] BillboardVbSpreadBlock: the A/B runner's block tag (a change starts a new summary window; measure only)
  int billboardPack = 0;                 // [D3D] BillboardPack (bb_pack.h, "Packed distant trees": K SpeedTree billboards per instance with DCS's VS patched, G-buffer passes, only with BillboardVbSpread on; 0 = nothing installed; 1, 2, 4, 8, 16, 32; + 256: also the flat shadow pass, k16flat, NVIDIA adapters only; the app writes 272 = K16 + flat shadows on (default since 2026-12-06: flat_ms F-4E -0.165 ms, F-14B -0.156 ms), 16 to a payload without flat packing, 0 off; live)
  int billboardPackShippedOnly = 0;      // [D3D] BillboardPackShippedOnly (bb_pack.h, dev, default 0): 1 = the tree shader scan skips Saved Games\DCS\metashaders2 and reads only the maps' shipped caches (a stock install's view on a PC whose Saved Games cache is full); read when a scan starts
  int billboardSmallMeshes = 0;          // [D3D] BillboardSmallMeshes (vb_spread.h kSmallShapes, default 0, live): 1 = the spread, the packing and the trees' cull also take DCS's other far tree meshes (8, 6 and 4 vertices: Caucasus, Persian Gulf, most of Sinai) in the G-buffer passes
  int suiteEarlyShaderCensus = 0;        // [Suite] EarlyShaderCensus (early_shaders.h: each new non-zero value runs one census of one frame, early_census_<N>.csv; measure only; non-zero at payload start also installs the shader creation record)
  int suitePeriphCensus = 0;             // [Suite] PeriphCensus (periph_census.h, audit B6: zero-coverage periphery instances, instance and triangle share; measure only; seconds per log line, 0 = off)
  int asubGpuGrid = 0;                   // [ChainFast] AsubGpuGrid (asub_grid.h, "Faster object culling": DCS's addsubobjects chain kernel dispatched with a GPU-sized grid, DispatchIndirect, DCS's own shader; the app writes 1 on, 0 off; module default 0 = nothing installed; live)
  int asubGpuGridTiming = 0;             // [ChainFast] AsubGpuGridTiming (measure only): bit 0 GPU ms of every addsubobjects dispatch, of the frame and of the G-buffer passes (the hook takes the dispatches at AsubGpuGrid=0 too)
  int asubGpuGridVerifySec = 300;        // [ChainFast] AsubGpuGridVerifySec: every N s (and ~20 s after each mission event) one dispatch also run stock on copies, outputs compared as sets; a FAIL latches the grid off (default 300; 0 = off; dev key)
  int asubGpuGridLogSec = 60;            // [ChainFast] AsubGpuGridLogSec: seconds per "asub grid:" window line (2..3600, default 60)
  int asubGpuGridBlock = 0;              // [ChainFast] AsubGpuGridBlock: the A/B runner's block tag (a change starts a new window; measure only)
  // Small exact levers (2026-12-03, artifacts\perf-audit-2026-12-03\small-exact): [D3D] EarlyShaders bits 0 / 1 and
  // [Perception] CockpitTrueIpdOwnshipOneRead, each behind its own key; the three keys below are the cumulative A/B's.
  bool smallExactOff = false;            // [D3D] SmallExactOff (measure only, live): 1 holds every small exact lever off (EarlyShaders as 0, the ownship one-read off) whatever their own keys say
  // Render-thread efficiency round (2026-12-05, cockpit_ipd.h kLean*): 16 exact levers, one bit each; a set bit holds one
  // off. The default 512 ships 15 on and holds one off (command lists released off the render thread).
  uint32_t rtLeanOff = 512;               // [D3D] RtLeanOff (live; 16 exact levers, 15 on by default): bit 1 ownship scan prefetch, 2 DrawPre masks-only path, 4 G-buffer probe VS memo, 8 G-buffer probe back-off, 16 table-write region cache, 32 mask replay save, 64 recorder texture-check prefetch, 128 pass record cache, 256 pass name compare in place, 512 recorder command lists released off the render thread, 1024 G-buffer observer per-thread counters, 2048 billboard DrawPre single-writer counters, 4096 texture-bind hook one flag load, 8192 mask replay reuse (blend from the classification, no glass shader save), 16384 idle log writer woken by queued lines, 32768 prefilter size cache; 65535 = all off
  int submitThread = 0;                  // [D3D] SubmitThread (f7 d3d11 submission thread, d3d11_submit.h; prototype, default 0 = nothing installed; read at start, 0 live = killed for the session)
  int submitThreadLogSec = 10;           // [D3D] SubmitThreadLogSec: seconds per "d3d submit:" line (0 = none; 2..3600)
  int submitThreadPause = 0;             // [D3D] SubmitThreadPause (live, measure only; needs SubmitThread=1): 1 closes the submit window at the next xrEndFrame return (calls go straight to d3d11 through the private table), 0 opens it again; each switch logs "d3d submit: SWITCH ... qpc="
  int mtLockBench = 0;                   // [D3D] MtLockBench (live, measure only; needs SubmitThread=1 and the window closed): the render thread times d3d11 context Enter+Leave pairs at its frame boundary and the "d3d submit: mtlock probe:" line reports them
  bool smallRt2Timing = false;           // [D3D] SmallRt2Timing (measure only, live, default 0): the small RT 2 levers' rdtsc scope timers, one "small rt2:" line per SmallExactLogSec window
  int smallExactLogSec = 0;              // [D3D] SmallExactLogSec: seconds per "small exact:" window line (0 = no line, the default; else 2..3600)
  int smallExactBlock = 0;               // [D3D] SmallExactBlock: the A/B runner's block tag (a change starts a new window; measure only)
  // Own terrain renderer, the census (terrain_own.h; measure only, developer ini, live; default 0)
  bool ownCensusOn = false;              // [OwnCensus] On: terrain items our own code could draw, what a record of them relies on, their price
  int ownCensusLogSec = 10;              // [OwnCensus] LogSec: seconds per report (2..3600)
  int ownCensusBlock = 0;                // [OwnCensus] Block: the runner's block tag (a change closes the window)
  // Terrain binder census (terrain_census.h; measure only, developer ini, all live; default 0 = nothing installed)
  bool tcenOn = false;                   // [TerrainCensus] On: one window per Block value: binders, FX writes, sampled terrain draws
  int tcenSec = 30;                      // [TerrainCensus] Sec: window length (5..300)
  int tcenEvery = 30;                    // [TerrainCensus] Every: frames between sampled frame pairs (2..1000)
  int tcenBlock = 0;                     // [TerrainCensus] Block: the runner's block tag (a change starts a new window)
  // Terrain shadow recorder, observe mode (terrain_rec.h; measure only, developer ini, live; default 0 = nothing installed)
  bool trecObserve = false;              // [TerrainRec] Observe: guards and predicted state of every terrain shadow draw against DCS's own
  bool trecReplay = false;               // [TerrainRec] Replay (developer, bench-only stage): guarded shadow items drawn from command lists
  bool trecVerify = false;               // [TerrainRec] Verify (developer): same-frame stock / replay / stock compare of one shadow call
  int trecVerifySec = 2;                 // [TerrainRec] VerifySec: seconds between verified calls (0 = every call)
  bool trecAlternate = false;            // [TerrainRec] Alternate (developer, measure): replay on / off every 32 frames, paired times
  int trecLogSec = 10;                   // [TerrainRec] LogSec: seconds per line (2..3600)
  int trecBlock = 0;                     // [TerrainRec] Block: the runner's block tag (a change starts a new window)
  // Terrain items across the views of a frame, the census (terrain_hold.h; measure only, developer ini, live; default 0)
  bool tholdOn = false;                  // [TerrainHold] On: what share of the later views' commands repeats an earlier view's, in runs
  bool tholdWithSkip = false;            // [TerrainHold] WithSkip: what repeats across the views of the items [D3D] EmptyItemSkip leaves to DCS (terrain_hold_ride.h)
  int tholdSample = 64;                  // [TerrainHold] Sample: one frame in N is captured whole (16..4096)
  int tholdLogSec = 10;                  // [TerrainHold] LogSec: seconds per report (2..3600)
  int tholdBlock = 0;                    // [TerrainHold] Block: the runner's block tag (a change closes the window)
  // rt-audit 2026-12-05 measurement round (rt_measure.h; measure only, developer ini, all live; default 0 = nothing installed)
  bool rtmLightDiag = false;             // [RtMeasure] LightDiag: cascade cache "light moved" refusals, which parts of the light view changed
  bool rtmEmptyOracle = false;           // [RtMeasure] EmptyOracle: read-only check of the empty-bucket proof (empty_live.h)
  int rtmEmptyOracleEvery = 30;          // [RtMeasure] EmptyOracleEvery: frames between captured chains
  int rtmEmptyItemsCount = 0;            // [RtMeasure] EmptyItemsCount: N recordings of each chain of a frame, whole items (empty_count.h)
  std::wstring rtmEmptyItemsCountDir;    // [RtMeasure] EmptyItemsCountDir (absolute folder; empty: <module dir>\empty_items_count\)
  bool rtmEmptyItemsSkip = false;        // [RtMeasure] EmptyItemsSkip: terrain items a proof calls empty left out in blocks, net time (empty_item_skip.h)
  bool rtmEmptyItemSkipSplit = false;    // [RtMeasure] EmptyItemSkipSplit: the lever [D3D] EmptyItemSkip on for 32 frames, off for 32, the time of the same calls of both
  std::wstring rtmEmptyItemsSkipList;    // [RtMeasure] EmptyItemsSkipList: the proof's list (EmptyItemsCount.exe --list), made in this start
  int rtmEmptyOracleDump = 0;            // [RtMeasure] EmptyOracleDump: N complete chains per pass written for the offline tests
  bool rtmEmptySkip2 = false;            // [RtMeasure] EmptySkip2: v2 of EmptySkip, exact by construction + every skip read back (empty_skip_live.h); default 0
  bool rtmEmptySkip = false;             // [RtMeasure] EmptySkip: skip the cascade c0-c2 draws a region proof shows empty (empty_skip_live.h)
  bool rtmEmptyIndirect = false;         // [RtMeasure] EmptyIndirect: DCS's indexed indirect draws per pass, how many had zero instances
  int rtmEmptyEvery = 8;                 // [RtMeasure] EmptyIndirectEvery: frames between the read-back of the instance counts
  bool rtmTerrainRt = false;             // [RtMeasure] TerrainRt: TerrainRenderable::render calls and ms per shading model and pass
  int rtmLogSec = 10;                    // [RtMeasure] LogSec: seconds per line (2..3600)
  int rtmBlock = 0;                      // [RtMeasure] Block: the runner's block tag (a change starts a new window)
  // Small exact levers, second round (2026-12-03, small-exact\SMALL_EXACT2.md): each behind its own key (module default
  // 0, the app writes 1), with a verify key; their master below. The "small exact2:" line shares SmallExactLogSec / Block.
  bool passInfoCache = false;            // [D3D] PassInfoCache (live): early_shaders.h's per-pass label, SSAO flag and hot-air kind in one record, one lookup per top-level pass (the intercept's record reused at the boundary)
  int suitePassInfoCacheVerify = 0;      // [Suite] PassInfoCacheVerify=N: every Nth record use also takes the stock path's answer and counts differences (must stay 0; 0 = off)
  bool colorCheckBoundCache = false;     // [Color] CheckBoundCache (live): the tone-map draw's bound-state verdict kept per bound views, references held (color_pass.h)
  int suiteCheckBoundCacheVerify = 0;    // [Suite] CheckBoundCacheVerify=N: every Nth hit also runs the full check and counts differences (must stay 0; 0 = off)
  bool smallExact2Off = false;           // [D3D] SmallExact2Off (measure only, live): 1 holds PassInfoCache and CheckBoundCache off and the collect census on whatever their keys say
  uint32_t shaderFast = 3;               // [D3D] ShaderFast (shader_fast.h, R36: wider grids for single-SM kernels; bit 0 grass cull, bit 1 IM2 counts clear; default 3; 0 = off)
  bool suiteShaderFastTiming = false;    // [Suite] ShaderFastTiming (shader_fast.h: GPU timing OFF/ON/OFF/ON/OFF, 5 s each)
  int suiteShaderFastVerify = 0;         // [Suite] ShaderFastVerify: seconds of same-frame checks against the stock kernels (0 = off)
  int nightTone = 0;                     // [Night] NightTone (night_tone.h, R37: opt-in night darkening; 0 = off, nothing installed; 1 apply; 2 observe)
  double nightFloor = 0, nightToe = 0, nightEv = 0;  // [Night] NightExposureFloor, NightToe, NightExposureEV (0 = DCS's value)
  bool nightGate = true;                 // [Night] NightGate: scale by the night weight from the sun elevation
  bool suiteVramCount = false;           // [Suite] VramCount (vram_count.h: DXGI budget/usage, our memory, texture tables)
  int suiteVramCountSec = 20;            // [Suite] VramCountSec
  bool suiteVramCountCreates = true;     // [Suite] VramCountCreates: count DCS's buffer/texture creates during the phase
  // R49: default 1 = the shipped setting (DCS Control writes SplitFilter=1; ChainFast and ShaderFast rely on the split
  // filter's hooks). Before R49 the code default was 0, so an ini without the key ran without them.
  bool splitFilter = true;               // [D3D] SplitFilter (split_filter.h, R15 F5)
  uint32_t splitFilterOps = 0x4ff;       // [D3D] SplitFilterOps (sfilt::kDefaultOps: no blend, no depth)
  // R146: a device proxy (ReShade, ...) wraps DCS's D3D11 context: the split filter is left stock (d3d_proxy.h).
  bool proxyGuard = true;                // [D3D] ProxyGuard (1 default; 0 = hook the wrapper's table as before R146)
  bool suiteSplitFilterVerify = false;   // [Suite] SplitFilterVerify
  bool suiteBenchSplitFilter = false;    // [Suite] BenchSplitFilter (bench mode 27)
  bool shadowBatch = true;           // [Model] ShadowBatching (shadow_batch.h; needs ShadowInstancing)
  bool suiteShadowInstVerify = false;   // [Suite] ShadowInstVerify
  bool suiteBenchShadowInst = false;    // [Suite] BenchShadowInst
  bool shadowPlanAsync = true;          // [Model] ShadowPlanAsync (shadow batching plans on planner threads)
  bool suiteBenchShadowPlanAsync = false;  // [Suite] BenchShadowPlanAsync
  bool shadowRecorder = false;          // [Model] ShadowRecorder (shadow_rec.h, R17 S3)
  uint32_t shadowRecorderScope = 0x30f; // R107: default as shipped; [Model] ShadowRecorderScope: bits 0-3 cascades, 8 untextured, 9 textured (0x30f: all)
  int shadowRecorderWaitUs = 200;       // [Model] ShadowRecorderWaitUs: render-thread wait for a job at the pass
  int shadowRecorderPriority = 0;       // [Model] ShadowRecorderPriority: worker THREAD_PRIORITY_* (-2..2)
  uint32_t shadowRecorderSplit = 0xf;   // [Model] ShadowRecorderSplit: cascades with helper workers (bits 0-3)
  int shadowRecorderHelpers = 3;        // [Model] ShadowRecorderHelpers: at most this many helpers per job (0-3)
  bool shadowRecorderInstancing = true;  // [Model] ShadowRecorderInstancing
  bool shadowRecorderNest = false;      // [Model] ShadowRecorderNest: one nested command list per cascade (perf audit A6 b)
  bool smallGpuBundle = false;          // [Model] SmallGpuBundle: every built small exact GPU item of A6 (measure_kit.h kBundle)
  bool recordersEmulatedLists = false;  // [Model] RecordersEmulatedLists: shadow / G-buffer recorders without driver command lists
  bool suiteShadowRecVerify = false;    // [Suite] ShadowRecVerify
  int suiteShadowRecVerifySec = 5;      // [Suite] ShadowRecVerifySec
  bool suiteBenchShadowRecorder = false;  // [Suite] BenchShadowRecorder (bench mode 28)
  bool gbufferBatch = false;            // [Model] GBufferBatching (gb_batch.h; needs ShadowInstancing)
  bool suiteGBufferInstVerify = false;  // [Suite] GBufferInstVerify
  bool suiteBenchGBufferInst = false;   // [Suite] BenchGBufferInst
  bool gbufferRecorder = false;            // [Model] GBufferRecorder (gb_rec.h, R18 S1-S3)
  // R123 focus twin (focus_twin.h; opt-in, default 0: nothing installed). The [Suite] keys tune / measure it.
  int focusTwin = 0;                       // [Model] FocusTwin (0 / 1)
  bool suiteFocusTwinTapBaseline = false;  // [Suite] FocusTwinTapBaseline: every other periphery pass untapped (R151)
  bool suiteFocusTwinEarlyStop = true;     // [Suite] FocusTwinEarlyStop: stop the tee once the periphery is unusable
  bool suiteFocusTwinShadow = false;       // [Suite] FocusTwinShadow: audits only, never skips (measure)
  int suiteFocusTwinAuditEvery = 64;       // [Suite] FocusTwinAuditEvery: focus passes per eye between audits (0 = trust audits only)
  int suiteFocusTwinTrust = 4;             // [Suite] FocusTwinTrust: passed audits per eye before the twin draws
  int suiteFocusTwinIsland = 16;           // [Suite] FocusTwinIsland: shortest run of replaced items (last frame)
  int suiteFocusTwinChunk = 64;            // [Suite] FocusTwinChunk: records per command list
  double suiteFocusTwinPredTol = 5e-5;     // [Suite] FocusTwinPredTol: prediction tolerance (relative)
  int focusTwinInstancer = 0;              // R125 [Model] FocusTwinInstancer (0 / 1; needs FocusTwin = 1): instanced trees and buildings too
  bool suiteFocusTwinPatches = true;       // R125 [Suite] FocusTwinPatches: 0 = terrain patch items stay DCS's (instancer items only)
  int suiteFocusTwinVerify = 0;            // [Suite] FocusTwinVerify: one same-frame stock-vs-twin compare per N focus passes per eye (0 = off)
  uint32_t gbufferRecorderScope = 0x10055; // R107: default as shipped; [Model] GBufferRecorderScope: bits 0-15 executions by ordinal, 16 A2C
  int gbufferRecorderWaitUs = 300;         // [Model] GBufferRecorderWaitUs: render-thread wait for a job at the pass
  int gbufferRecorderIsland = 30;          // [Model] GBufferRecorderIsland: shortest recorded run
  int gbufferRecorderMaxSegments = 12;     // [Model] GBufferRecorderMaxSegments: lists per execution (1-16)
  int gbufferRecorderHelpers = 2;          // [Model] GBufferRecorderHelpers: helper workers per job (0-2)
  bool gbufferRecorderCockpit = true;      // [Model] GBufferRecorderCockpit: cockpit draws and executions (R24; default on 2026-12-03)
  bool gbufferRecorderByOrdinal = true;    // [Model] GBufferRecorderByOrdinal: slots by plain ordinal (R107: default 1, shipped)
  bool suiteGBufferRecVerify = false;      // [Suite] GBufferRecVerify
  int suiteGBufferRecVerifySec = 6;        // [Suite] GBufferRecVerifySec
  bool suiteGBufferRecVerifyLive = false;  // [Suite] GBufferRecVerifyLive: test only, the recorder's verify while flying
  bool suiteGBufferRecVerifyNoLatch = false;  // [Suite] GBufferRecVerifyNoLatch: test only, differences logged only
  int suiteGBufferRecVerifyDump = 0;       // [Suite] GBufferRecVerifyDump: test only, R133 raw dumps of N compares
  bool suiteGBufferRecVerifyDumpAll = false;  // [Suite] GBufferRecVerifyDumpAll: test only, dump any difference
  int suiteGBufferRecVerifyStride = 0;     // [Suite] GBufferRecVerifyStride: every N-th draw residual (R18 T10)
  bool suiteBenchGBufferRecorder = false;  // [Suite] BenchGBufferRecorder (bench mode 29)
  uint32_t passFlush = 0;                  // [Model] PassFlush: pass_flush.h mask (0 = off)
  bool suiteBenchPassFlush = false;        // [Suite] BenchPassFlush (bench mode 30)
  uint32_t suiteBenchPassFlushMask = 0;    // [Suite] BenchPassFlushMask: the ON mask (0 = [Model] PassFlush)
  bool srvTailTrim = false;                // [Model] SrvTailTrim (srv_tail_trim.h, R15 F2)
  bool suiteSrvTailTrimVerify = false;     // [Suite] SrvTailTrimVerify
  int suiteSrvTailTrimVerifySec = 10;      // [Suite] SrvTailTrimVerifySec
  bool suiteBenchSrvTailTrim = false;      // [Suite] BenchSrvTailTrim (bench mode 31)
  int fxApplySkip = 0;                     // [D3D] FxApplySkip (fx_skip.h, A3): 0 off, 1 count, 2 lean on identical repeats, 3 lean on all eligible
  bool fxApplySkipVerify = false;          // [D3D] FxApplySkipVerify: stock Apply on every N-th lean decision, compared
  int fxApplySkipVerifyEvery = 64;         // [D3D] FxApplySkipVerifyEvery (1-100000)
  int fxApplySkipLogSec = 10;              // [D3D] FxApplySkipLogSec: the "fx repeat:" line period (1-600)
  bool suiteBenchFxApplySkip = false;      // [Suite] BenchFxApplySkip (bench mode 36)
  int waterSkip = 0;                       // [Water] SkipHiddenWater (w1_water.h, W1): 0 off, 1 on (a view's water mask, refraction and water passes drawn only when its same-frame water test sees water), 2 verify (nothing skipped; test and real water logged per view and frame to DcsQvCull_water.csv), 3 no-submit (a view found dry in earlier frames is not submitted while its camera stays inside the directions proven dry, probed one frame in NoSubmitProbe; a camera that moved out of them is drawn), 4 verify of 3; other values off
  int waterProbe = 4;                      // [Water] NoSubmitProbe (modes 3 / 4): a dry view is probed one frame in N (1-16)
  int suiteWaterSkipTiming = 0;            // [Suite] WaterSkipTiming: OFF/ON pairs (1-60, 0 = off) of GPU frame period and render-thread time, ON = SkipHiddenWater (1 when 0)
  int suiteWaterSkipTimingFrames = 90;     // [Suite] WaterSkipTimingFrames: frames per block (20-1000)
  int waterMerge = 0;                      // [Water] MergeWaterSample (water_merge.h, F9; live): 0 off, 1 a view's water sample merged into its main sample when the water frustum is inside the main one, 2 merged only while W1 mode 3 leaves the view out, 3 observe (decisions counted, DCS untouched); other values off
  int waterMergeLogSec = 10;               // [Water] MergeLogSec: the "water merge:" window line every N s (1-600)
  int waterFrustumLog = 0;                 // [Water] FrustumLogEvery (measure only): every N frames the water vs main frustum lines per HMD view (0 off)
  bool logicWait = false;                  // [Log] LogicWait (measure only): DCS's render-waits-for-logic timer, a "logic wait:" line after every perf line
  int prefetchMode = 0;                    // [Prefetch] Mode: off (0) | observe (1) | skip (2), prefetch_fix.h
  uint32_t prefetchWindowMs = 5000;        // [Prefetch] WindowMs: repeat window (1-60000; R107: default as shipped)
  bool suiteBenchPrefetch = false;         // [Suite] BenchPrefetch (bench mode 33: observe vs skip)
  int prefetchTableBits = 20;              // [Prefetch] TableBits: repeat table 2^n entries (16-22, default 20; R39)
  int prefetchSpinCap = 600;               // [Prefetch] SpinCap: skips per thread before a 1 ms sleep (0 off, 64-100000)
  // Measurement kit (measure_kit.h, LIVE_MEASUREMENT_PLAN.md; all measure-only, default off):
  bool benchPassMs = false;                // [Bench] PassMs: render-thread pass ms and G-buffer pass ms per A/B block
  // Frame-block A/B (frame_ab.h, main/frame_ab.inc; measure only, live): [Bench] FrameAb 0 off / 1 A/B / 2 A/A (both
  // arms the configured value), FrameAbLever (RtLeanOff), FrameAbMask (the RtLeanOff bits held off in the OFF arm and
  // on in the ON arm), FrameAbFrames / FrameAbGuard (32 / 4), FrameAbPassMs (the top-level pass column, 1),
  // FrameAbLogSec (the summary line, 10 s).
  int frameAb = 0;
  int frameAbLever = 1;
  uint32_t frameAbMask = 0;
  int frameAbFrames = 32;
  int frameAbGuard = 4;
  bool frameAbPassMs = true;
  int frameAbLogSec = 10;
  // Field instruments of the Fable audit (diag_kit.h, terrain_items.h, terrain_phases.h, main/diag.inc; measure only):
  // [Diag] BlackBox (G3: per-pass render-thread and GPU ms, cadence, one line per BlackBoxSec; default kBlackBoxDefault),
  // BlackBoxSec (2-600, 10), BlackBoxGpuEvery (GPU stamps every Nth frame, 0 none, 0-1000, 16); TerrainItems (B1: terrain
  // item cost per class and view, 0/1), TerrainItemsSec (2-600, 10), TerrainItemsEmptyEvery (empty-item count every Nth
  // frame, 0 off, 0-1000, 8); TerrainPhases (G6: DCS's own terrain update phase timers, 0/1), TerrainPhasesSec (2-600,
  // 10); FrameMarks (G8b: 0 off, 1 ETW events, 2 also frame_marks_<time>.tsv).
  int diagBlackBox = 0;
  int diagBlackBoxSec = 10;
  int diagBlackBoxGpuEvery = 16;
  int diagTerrainItems = 0;
  int diagTerrainItemsSec = 10;
  int diagTerrainItemsEmptyEvery = 8;
  bool diagTerrainItemsScope = false;    // [Diag] TerrainItemsScope: with TerrainItems, what an own renderer could leave out or reorder
  bool diagVertItems = false;            // [Diag] VertItems (vert_items.h): the third class of terrain items: how many, how many empty, their price
  int diagVertItemsSec = 10;             // ... a summary every N s
  int diagTerrainPhases = 0;
  // [D3D] TreeCull (live), compute cull of the distant trees: 0 = nothing, 1 = the observer (tree_cull_observe.h, measure only),
  // 2 = the cull while the GPU limits (tree_cull.h; same image), 3 = the cull always (for measuring). TreeCullCheck: 0 = off, N = every
  // N-th frame one batch drawn both ways and compared bit for bit (for measuring: costs time). TreeCullLogSec (2-600, 10).
  int treeCull = 0;
  int treeCullCheck = 0;
  int treeCullLogSec = 10;
  // [D3D] EmptyItemSkip (live), the terrain items a proof shows empty left out (empty_item_lever.h; same image): 0 = nothing, 1 = on.
  // EmptyItemSkipMove: metres around each recorded camera the proof holds for (25-2000, 250). EmptyItemSkipLogSec (2-600, 10).
  bool emptyItemSkip = false;
  int emptyItemSkipMove = 250;
  int emptyItemSkipLogSec = 10;
  // EmptyItemSkipFlight (live, default 0): lists made again along the way ahead from the recordings in memory, each place with its own radius
  // (notes/empty-items-flight.md). EmptyItemSkipAhead: seconds of the way ahead a list is proven for (3-60, 15).
  bool emptyItemSkipFlight = false;
  int emptyItemSkipAhead = 15;
  // EmptyItemSkipView (live, default 0): also the items that are empty only because all they could draw is out of the view (notes/empty-items-view.md).
  bool emptyItemSkipView = false;
  bool emptyItemSkipVert = false, rtmEmptyItemSkipVertSplit = false, emptyItemSkipLean = false, rtmEmptyItemSkipLeanSplit = false;
  // EmptyItemSkipCascade (live, default 0): also the cascades' items whose objects all lie outside the cascade's own box (notes/empty-items-cascade.md).
  bool emptyItemSkipCascade = false, rtmEmptyItemSkipCascadeSplit = false;
  // [D3D] CubeOverlap (cube_overlap.h, live): the cockpit reflection cube's seven filter passes without the waits between
  // them (NVIDIA: NvAPI's overlap; other GPUs: one dispatch, checked on that GPU first): 0 = nothing installed, 1 = on, 2 = measure
  // (every second run DCS's way, both timed), 3 / 4 = 1 / 2 with the one dispatch on NVIDIA too. CubeOverlapLogSec (2-600, 10).
  int cubeOverlap = 0;
  int cubeOverlapLogSec = 10;
  // [D3D] LateDrawRuns (late_run.h, live): model and glass draws of the transparent passes without the state calls that
  // repeat the last draw's (same image): 0 = nothing installed, 1 = on, 2 = count only. LateDrawRunsVerify: one short Apply
  // in N compared with DCS's (0 = never, else 1-100000, 1024). LateDrawRunsLogSec (2-600, 10).
  int lateDrawRuns = 0;
  int lateDrawRunsVerify = 1024;
  int lateDrawRunsLogSec = 10;
  // [D3D] ComputeCull (compute_cull_observe.h, live): 1 = the observer (measure only: nothing drawn differently), 0 = nothing
  // installed; ComputeCullLogSec (2-600, 10).
  int computeCull = 0;
  int computeCullLogSec = 10;
  // [D3D] StereoTerrain (sps_terrain.h, live): 1 = both periphery views' terrain surface in one pass, TIMING ONLY: the right eye's
  // picture is wrong while it runs. Never for flying. StereoTerrainArm (read at the start of DCS): 1 = keep the bytes of the
  // terrain's shaders as DCS creates them; without it StereoTerrain does nothing.
  int stereoTerrain = 0;
  bool stereoTerrainArm = false;
  int computeCullFloor = 3000;  // [D3D] ComputeCullFloor: thousand triangles in one view's list; under it the lever steps aside (compute_cull_lever.h)
  // [D3D] ComputeCullFocus: 1 = the lever also culls the two focus views' terrain (default 0; live; only with ComputeCull=2 or 3, under their gate).
  // ComputeCullFocusFloor: their own floor, thousand triangles in one view's list. Bench RTX 5090, 2026-12-15, both views: +0.123 ms at 3.4 M a view,
  // +0.056 at 2.7, +0.029 at 2.3, -0.044 at 0.8: no gain under about 1.7.
  int computeCullFocus = 0;
  int computeCullFocusFloor = 2000;
  int computeCullMB = 156;      // [D3D] ComputeCullMB: the lever's video memory, read when it starts (kLeverBytes)
  int computeCullCheck = 0;     // [D3D] ComputeCullCheck=N: every Nth frame some culled draws are compared with DCS's own
  int diagTerrainPhasesSec = 10;
  int diagFrameMarks = 0;
  // [Log] FrameBudget (0/1, default kFrameBudgetDefault; measure only): the "frame budget:" line after every perf line
  // (diag_kit.h fbud, main/diag.inc); FrameBudgetMaxUs (0-1000 us, default 20 = the ship-on limit, 0 = no guard): its
  // self cost per frame above this in two lines in a row switches it off for the session (FrameBudget 0 then 1: on).
  int frameBudget = kFrameBudgetDefault;
  int frameBudgetMaxUs = 20;
  // Frame contract (contract_frame.h, main/contract_tick.inc; passive, measure only): [Contract] Enable (0/1, default
  // kContractDefault), LogSec (the "frame contract:" line, 2-600, 10).
  int contractEnable = kContractDefault;
  int contractLogSec = 10;
  // [Contract] LuaCrossCheck (0/1, default 0): DCS's model time from the Lua hook's onSimulationFrame (DCS.getModelTime,
  // the G-load call's official Export path) against the content pairing's model time, in the line's lua_* fields.
  int contractLuaCrossCheck = 0;
  // [Contract] RawModelTime (0/1, default 1, only inside Enable=1): DCS's raw model time per frame (frame contract
  // revision 2, Frame::rawModelTime; raw_model_time.h): one load (or one call into World.dll) per frame. 0: the field
  // stays 0.
  int contractRawModelTime = 1;
  int diagShaderCatalog = 0;          // [Diag] ShaderCatalog (shcat_capture.h, f7: every shader DCS creates written once; payload start only)
  std::wstring diagShaderCatalogDir;  // [Diag] ShaderCatalogDir (absolute folder; empty: <module dir>\shaders\)
  int suitePassTimelineSec = 0;            // [Suite] PassTimelineSec: per-frame per-pass CPU timeline + collect timeline
  int suiteChainCensusSec = 0;             // [Suite] ChainCensusSec: culling-chain counts census (R38 rank 3)
  uint32_t suiteGpuBundleTiming = 0;       // [Suite] GpuBundleTiming: mask of the small exact GPU items, ABBA GPU timing
  int suiteGpuBundlePairs = 4;             // [Suite] GpuBundlePairs: ABBA pairs of 5 s blocks (1-16)
  bool suiteBenchPrefetchTableBits = false;  // [Suite] BenchPrefetchTableBits (bench mode 34: 2^16 vs TableBits)
  bool suiteBenchGBufferRecorderCockpit = false;  // [Suite] BenchGBufferRecorderCockpit (bench mode 35)
  std::string suiteLabel;                  // [Suite] Label: logged as "suite label: <text>" under the suite header
  bool threadCensus = false;               // [Threads] Census: per-thread CPU/affinity lines (thread_place.h, R39)
  int threadCensusSec = 60;                // [Threads] CensusSec (10-3600)
  int placeRecheckSec = 60;                // [Threads] PlaceRecheckSec: placement re-check once nothing moved (R52; R44 used 10 s)
  int placeRecheckMode = 1;                // [Threads] PlaceRecheckMode: 1 tracked handles, no system-wide snapshot (R90 default); 0 the snapshot pass
  int patchMode = 1;                       // [General] PatchMode: 1 code-site writes without the system-wide snapshot (R90 default); 0 the Toolhelp path
  bool asyncLog = true;                    // [Log] Async: DCS threads' log lines through the async ring (R90 default); 0 synchronous
  int shadowPlanWaitUs = 300;              // [Model] ShadowPlanWaitUs: render-thread wait for a planner's plan before the inline one (R90 H1; 20000 = pre-R90)
  int frameTimeline = 0;                   // [Perf] FrameTimeline: 0 off, 1 summaries, 2 + per-frame CSV (frame_timeline.h, R52)
  int timelineSec = 10;                    // [Perf] TimelineSec: summary window (2-600 s)
  bool poseProbe = false;                  // [Perf] PoseProbe: head pose re-located at xrBeginFrame / xrEndFrame (R52)
  bool eventLog = false;                   // [Perf] EventLog: worker tasks, device creates, page faults per frame (R52)
  int workerPlacement = 2;                 // [Threads] WorkerPlacement: 0 off, 1 all our threads off DCS's render core (R39; R41 §9 measured it slower), 2 selective (R44 default): threads off the render path moved, recorder workers / planners / upload helpers on the whole process mask
  int holdYawDeg = -1;               // [Suite] HoldYawDeg: constant view yaw for unattended runs (-1 = off)
  double holdPitchDeg = 0;           // [Suite] HoldPitchDeg: test only, constant view pitch with the held yaw (down +)
  bool holdPose = false;             // [Suite] HoldPose: test only, the head pose frozen (pose_sweep.h)
  bool poseWallClock = false;        // [Suite] PoseWallClock: test only, the synthetic yaw from the wall clock at each locate (pre-R99) instead of its displayTime
  double poseRotateDps = 0;          // [Suite] PoseRotateDps: test only, constant-rate synthetic yaw turn (0 = off)
  bool suiteYawScan = false;         // [Suite] YawScan: fps per held yaw, 0..345 in 15 deg steps
  bool suiteYawProfile = false;      // [Suite] YawProfile: cost split and bound per held yaw (view_profile.h)
  int suiteYawProfileStep = 30;      // [Suite] YawProfileStep: degrees between profiled yaws
  bool suiteRotationProfile = false;  // [Suite] RotationProfile: cost split, transients and spikes while turning
  int suiteRotationDegPerSec = 60;    // [Suite] RotationDegPerSec
  int suiteRotationSeconds = 20;      // [Suite] RotationSeconds
  bool suiteFrameStartGap = false;    // [Suite] FrameStartGap: frame-start GPU bubble attribution (frame_start.h, R22 E1)
  int suiteFrameStartGapSec = 10;     // [Suite] FrameStartGapSec: standalone phase (0 = only inside Yaw/RotationProfile)
  bool suiteRunnableThreads = false;  // [Suite] RunnableThreads: runnable-waiting DCS threads (run_threads.h, R22 E3)
  int suiteRunnableThreadsSec = 10;   // [Suite] RunnableThreadsSec: standalone phase (0 = only inside the profiles)
  int suiteRunnableThreadsEvery = 16; // [Suite] RunnableThreadsEvery: frames between snapshots
  uint32_t bigPageBytes = 4u << 20;  // [Model] BigPageBytes
  bool suiteBenchFrameHeap = false;     // [Suite] MotionProfile: CPU profile of the sweep's translation phase        // [Suite] Quick: configuration check + A/B only
  int suiteBenchFilter = 0;  // 1 = end-to-end A/B, 2 = also filter vs hooks
  bool d3dFilter = false;        // skip redundant D3D11 state calls
  bool fineTimer = false;
  bool partitionBoost = false;
  bool suiteBenchCull = false;
  bool suiteBenchThreads = false;
  bool suiteBenchTimer = false;
  bool d3dMeter = false;         // [D3D] Meter: count redundant D3D11 state calls (diagnostic)
  bool shaderTimeCache = true;   // cache dx11backend's per-draw ED_get_time
  int shaderTimeCacheUs = 1000;
  // R30 field diagnostics (perf_mon.h) and the GPU-bound governor (gov.h).
  bool recorderDetail = false;   // [Log] RecorderDetail: the recorders' full 10-s blocks (else one line each)
  bool logCensus = false;        // [Log] Census: the collect census and its 10-s lines (0 = not recorded per frame; default 0 since the overhead audit 2026-12-08, was 1)
  bool maskReplayCensus = false;  // [Log] MaskReplayCensus (audit 2026-12-14 O1, measure only, live: the DLSS mask replays' state census, dlss_masks.h; one line per 10 s)
  bool costTiming = false;       // [Log] CostTiming: the render thread's measure-only cost timers and counters (cost_timing.h; default 0; Diagnostics=1 turns it on)
  int perfIntervalSec = 10;      // [Log] PerfIntervalSec: perf/features lines (0 = off)
  bool reloadFrameTimes = false;  // R142 [Log] ReloadFrameTimes: frame times around each ini reload (log line + CSV)
  int vramIntervalSec = 60;      // [Log] VramIntervalSec: vram line (0 = off)
  bool govEnabled = true;        // [Governor] Enabled
  int govGpuBusyPct = 92;        // [Governor] GpuBusyPct: GPU busy at or above = the GPU is full
  int govRenderIdlePct = 85;     // [Governor] RenderIdlePct: render thread busy at or below = it waits
  int govCpuBusyPct = 92;        // [Governor] CpuBusyPct: render thread busy at or above = CPU-bound
  int govGpuFreePct = 80;        // [Governor] GpuFreePct: GPU busy below = the GPU has headroom
  int govGpuFullPct = 98;        // [Governor] GpuFullPct: GPU busy at or above = GPU-bound (render thread may spin-wait)
  int govWindowSec = 8;          // [Governor] WindowSec: verdicts considered
  int govNeedSec = 6;            // [Governor] NeedSec: of them needed for a step
  int govDwellSec = 10;          // [Governor] MinDwellSec: minimum time per stage
  double govMinGainPct = 2.0;    // [Governor] MinGainPct: fps gain a step down must show (and a step up may lose at most)
  int govTrialSec = 20;          // [Governor] TrialSec: fps window before and after a step (after a 2 s settle)
  int govRecheckSec = 10;        // [Governor] RecheckSec: the old stage again for this long (A-B-A; 0 = before/after only)
  int govRevertBackoffSec = 300; // [Governor] RevertBackoffSec: a reverted stage is blocked this long (doubling)
  int govCadenceGpuPct = 90;     // [Governor] CadenceGpuPct: under a refresh/N cadence (N >= 2), DCS's GPU ms per frame at or above this % of the refresh/(N-1) frame time = GPU-bound (0 = hold the stage while capped, as before 2026-12-03)
  int govCadenceFreePct = 80;    // [Governor] CadenceFreePct: below this % of it = headroom (step back up)
  int govCadenceRenderPct = 85;  // [Governor] CadenceRenderPct: the render thread's ms per DCS frame at or above this % of it = no headroom for a step down (step back up; 0 = not judged). Before 2026-12-05: RenderIdlePct of the busy share
  int govCadenceReachPct = 105;  // [Governor] CadenceReachPct: DCS's GPU ms per frame above this % of it = out of reach (the exact stages give ~0.3 ms): no step down, stage 0 held; reachable again at <= this - 5 % (0 = off, as before 2026-12-06; feature-health item 3)
  // N4 (fable audit 2026-12-07 A5, trees_by_limit.h): the distant-tree levers stock while the render thread limits and
  // the GPU has room for them. [D3D] TreesByLimit 0 off (default), 1 on, 2 observe (log only), 3 on only
  // while every billboard VB is pinned (the app, with Packed distant trees); tuning below.
  int treesByLimit = 0;
  double treesByLimitGpuMs = 2.0;   // [D3D] TreesByLimitGpuMs: GPU ms per frame the trees add when stock
  double treesByLimitRtMs = 1.0;    // [D3D] TreesByLimitRtMs: render-thread ms per frame the trees cost when on
  double treesByLimitMarginMs = 1.0;  // [D3D] TreesByLimitMarginMs
  int treesByLimitSec = 10;          // [D3D] TreesByLimitSec: the window (s) whose means decide a switch (8 in 10 judged)
  int treesByLimitDwellSec = 60;     // [D3D] TreesByLimitDwellSec: least seconds between switches (doubles on a bounce)
  int treesByLimitRenderPct = 85;    // [D3D] TreesByLimitRenderPct: render thread ms per frame, % of the deciding frame
  // r10 vbpin gate: the costs while every billboard VB is pinned at creation (vb_pin.h CoversNow; stock = the pinned VB
  // without the spread's hook, only the packing's GPU saving lost). Measured 20261209-1605 vbpin_p: GPU +1.0, RT -0.48.
  double treesByLimitPinnedGpuMs = 1.0;  // [D3D] TreesByLimitPinnedGpuMs
  double treesByLimitPinnedRtMs = 0.5;   // [D3D] TreesByLimitPinnedRtMs
  double treesByLimitPinnedMarginMs = 0.5;  // [D3D] TreesByLimitPinnedMarginMs (flown GO 2026-12-14)
  // R2 (fable audit 2026-12-07, vb_spread.h): [D3D] BillboardPrefilterCache 1 = the prefilter's size cache 4-way,
  // 4096 slots (default 0: 512 direct-mapped slots). Exact (one-way); live.
  int billboardPrefilterCache = 0;
  // audit 2026-12-14 O2 (vb_spread.h g_fastReject): [D3D] BillboardFastReject 1 = a draw the prefilter rejects goes to
  // d3d11 without the spread's draw hook (the entry parked between DCS's IA setters and its draw). Exact (one-way, the
  // prefilter's own verdict); live; default 1 (flown GO 2026-12-14 with ReplayLean: -0.41 ms); no app key, 0 in the dev ini.
  int billboardFastReject = 1;
  // Small payload savings as one set (2026-12-14, kPl* below): [D3D] PayloadLean 1 = all on, 2 = with kPlOneCheck too. Exact; live; default 0.
  int payloadLean = 0;
  // The hooks' remaining locked adds and one double check, as one set (kHl* below): [D3D] HookLean 1 = all on. Exact; live; default 0.
  int hookLean = 0;
  int terrainTilesWatch = 0;  // [D3D] TerrainTilesWatch: 1 counts the writes into DCS's ground texture arrays since their creation (clip_watch.h)
  // VB pinned at creation (fable audit 2026-12-07 REVIEW-2 §1.2, vb_pin.h): [D3D] BillboardPinAtCreation 0 off (default:
  // nothing installed), 1 = DCS's 720-byte IMMUTABLE VBs get a fast GPU address at CreateBuffer (exact: DCS's bytes,
  // another allocation; the spread's per-draw hook goes out once every billboard VB is pinned and BillboardPack is
  // off), 2 = observe (stock addresses classified and logged only). Live.
  int billboardPinAtCreation = 0;
  // Extended IPD dormancy (fable audit 2026-12-07 A5, cockpit_ipd.h LearnFrameH0): [D3D] CockpitIpdLearnSparse 1 = the
  // overlay learner's h-0 arm one frame in 16 instead of 4 while its table is complete and unchanged (default 0).
  bool cockpitIpdLearnSparse = false;
  // Depth boost's fixation depth (fixation_depth.h). Not an optimization:
  // outside the kill switch and the status word's features.
  bool fixationDepth = false;     // [Perception] FixationDepth: publish Local\DcsVrFixationDepth_v1
  bool altitudeExport = false;    // [Perception] AltitudeExport: the ownship's height above the ground from the Lua hook to Local\DcsVrAltitude_v1 (Depth boost's MinAglM)
  bool sceneCutReset = true;      // [Perception] SceneCutReset: reset Quad Views' temporal history on camera cuts
  bool depthGrid = false;         // [Perception] DepthGrid: publish Local\DcsVrDepthGrid_v1 (32 x 32 grid of the left periphery)
  int fixationDepthVerify = 0;    // [Perception] FixationDepthVerify: sample every view run in turn, log the view map
  bool fixationDepthDump = false; // [Perception] FixationDepthDump: one window as a PGM in the dev folder
  std::wstring fixationTestGaze;  // [Perception] FixationDepthTestGaze: "x,y" tangents written as GazeOut if absent
  bool farDepthExport = false;    // [Perception] FarDepthExport: focus views' depth to Quad Views (when it wants them)
  int farDepthSlots = 1;          // [Perception] FarDepthExportSlots: copies per focus view (1 or 2)
  int farDepthLogProj = 0;        // [Perception] FarDepthLogProj: log the focus views' P20/P21 for N frames
  bool farDepthPreOverlay = true; // [Perception] FarDepthPreOverlay: each focus view's colour before the overlays
  int farDepthCoverageMode = 1;   // [Perception] FarDepthCoverageMode: hdr (1, the default; per-view fallback to overlay) or overlay (0)
  bool farDepthPostOverlay = true; // [Perception] FarDepthPostOverlay: also each focus view's colour after the overlays (at (w, 0))
  bool farDepthOverlayMask = false; // [Perception] FarDepthOverlayMask: push an R8 overlay mask instead of the HDR pair (far_depth.h 5f)
  int devTrimAfterFlySec = 0;       // [Dev] TrimAfterFlySec: one IDXGIDevice3::Trim after N s of steady flight (dxgi_trim.h; 0 off)
  uint32_t devOffPartsTest = 0;     // [Dev] OffPartsTest: bits reported as turned off to the panel only (status_word.h; 0 off)
  bool farDepthMaskPostInPlace = true; // [Perception] FarDepthMaskPostInPlace: with the mask, read the post colour in place (far_depth.h 5g)
  int farDepthOverlayTrace = 0;   // [Perception] FarDepthOverlayTrace: log the focus views' tone-map..overlay draws for N frames
  // R65 cockpit mask export (cockpit_mask.h, contract dcsvr_cockpit_mask.h): per HMD view, where DCS drew cockpit
  // geometry, for a frame-generation layer. Off by default.
  bool cockpitMaskExport = false;  // [Perception] CockpitMaskExport
  int cockpitMaskDivisor = 0;      // [Perception] CockpitMaskDivisor: source texels per mask texel (1-8; 0 auto: <= 512 wide)
  int cockpitMaskViews = 3;        // [Perception] CockpitMaskViews: HMD view bit mask (3 periphery, 15 + focus)
  double cockpitMaskNearM = 1.0;   // [Perception] CockpitMaskNearM: also nearer than this (m; 0 = stencil only)
  int cockpitMaskDilate = 0;       // [Perception] CockpitMaskDilate: extra mask texels of max filter (0-4)
  int cockpitMaskDump = 0;         // [Perception] CockpitMaskDump: write N committed masks as PGM (debug)
  int cockpitMaskLog = 0;          // [Perception] CockpitMaskLog: log N commits (displayTime pairing check)
  bool cockpitDepthExport = false; // [Perception] CockpitDepthExport (R69): the mask's depth companion (needs the mask)
  int cockpitDepthDump = 0;        // [Perception] CockpitDepthDump: write N committed depth atlases (debug)
  bool cockpitMotionExport = false; // [Perception] CockpitMotionExport (R70): DCS's MVs of views 0/1 (needs the mask)
  bool cockpitMotionClass = true;   // [Perception] CockpitMotionClass: the class byte atlas with the MVs
  int cockpitMotionDump = 0;        // [Perception] CockpitMotionDump: write N committed motion slots (debug)
  // Motion contract revision 4 (docs/FOCUS_MOTION.md; both need CockpitMotionExport, default off until a live A/B).
  bool cockpitMotionFocus = false;  // [Perception] CockpitMotionFocus: also the focus views' (2 / 3) MVs and class
  bool cockpitMotionDepth = false;  // [Perception] CockpitMotionDepth: every view's per-pixel linear depth plane
  bool cockpitMotionFocusAssumeJitterFree = false;  // [Dev] CockpitMotionFocusAssumeJitterFree: jitter_proven on 2 / 3
                                                    // before the live check (OFXR bring-up only)
  int cockpitFgDump = 0;            // [Perception] CockpitFgDump (R71): N consecutive frames of MV / class / depth /
                                    // colour + JSON for frame-generation fixtures (dev; needs mask, depth, motion)
  bool symbologyExport = false;     // [Perception] SymbologyExport (R95): HUD / helmet emission companion (needs the mask)
  bool symbologyAlpha = true;       // [Perception] SymbologyAlpha (R95): its coverage alpha (default 1)
  bool symbologyPublishAlways = false;  // [Dev] SymbologyPublishAlways (R97): without the symbology reader's heartbeat
  bool symbologyHelmetOnly = false;  // [Perception] SymbologyHelmetOnly (#64): only the helmet's symbols (FG, no Sharp HUD)
  // [Perception] CockpitTrueIpd* (cockpit_ipd.h, R31 option 3): cockpit passes at the true eye distance while
  // Depth boost renders the world at the boosted one. CockpitTrueIpd defaults off (the app's ini turns it on);
  // Forward, Helmet, Overlays and OverlayMvp default on (they act only with CockpitTrueIpd), the rest off / neutral.
  int cockpitTrueIpd = 0;          // CockpitTrueIpd: 0 off, 1 on, 2 observe (armed, nothing modified, logs only)
  bool cockpitTrueIpdLighting = true;   // CockpitTrueIpdLighting (R107: default 1, shipped): phase 2, cockpit-stencil pixels lit from the true eye
  bool cockpitTrueIpdForward = true;    // CockpitTrueIpdForward: also TransparentCockpitPass / ...DecalPass
  bool cockpitTrueIpdHelmet = true;     // CockpitTrueIpdHelmet: helmet models drawn with their eye's camera
  int cockpitTrueIpdOwnship = 0;        // CockpitTrueIpdOwnship: the own aircraft's exterior model at the true eye
  bool cockpitTrueIpdOwnshipOneRead = false;  // CockpitTrueIpdOwnshipOneRead (small exact lever R3): the ownship scan reads each item once, same result; the app writes 1
  bool cockpitIpdDormant = true;        // CockpitIpdDormant (R128): frames at boost scale 1 skip the work unused at h 0
  bool cockpitTrueIpdOverlays = true;   // CockpitTrueIpdOverlays: also the per-view overlay passes (HUD / MFD symbology)
  bool cockpitTrueIpdOverlayMvp = true; // CockpitTrueIpdOverlayMvp: in them, the effect buffers' CPU-built MVPs too
  int cockpitTrueIpdLog = 0;       // CockpitTrueIpdLog: per-upload trace for the next N frames
  int cockpitTrueIpdPrevLog = 0;   // CockpitTrueIpdPrevLog: gPrevFrameViewProj trace for the next N frames
  int cockpitTrueIpdFrameDump = 0;  // CockpitTrueIpdFrameDump: dev only, N frames of HMD views 2 / 3 as BMP + CSV
  int cockpitTrueIpdMvpDump = 0;    // CockpitTrueIpdMvpDump: dev only, the first N overlay matrices, one line each
  int cockpitTrueIpdFrameDumpViews = 0x0C;  // CockpitTrueIpdFrameDumpViews: digits 0-3 and m (mirror), default 23
  bool cockpitTrueIpdOverlayRestore = false;  // CockpitTrueIpdOverlayRestore: effect buffers back to DCS's bytes per pass
  int cockpitTrueIpdOverlayPath = 0;  // CockpitTrueIpdOverlayPath: cpu (0, default, R32) or d3d11 (1, A/B only)
  double cockpitTrueIpdTestShiftMm = 0;  // CockpitTrueIpdTestShiftMm: dev only, shift per eye without the layer
  // CockpitTrueIpdToggle: in-flight A/B key. R107: default 0:0 (off, as shipped); 118:6 = Alt+Shift+F7 (dev only).
  int cockpitTrueIpdToggleVk = 0;
  int cockpitTrueIpdToggleMods = 0;
};

// [Suite] GpuPassTimingMode values (gpu_pass_timing.h "Modes").
constexpr int kGptModeFull = 0, kGptModeTimestamps = 1;
// The key's text: "timestamps" / "1" -> timestamps, "full" / "0" / empty / anything else -> full (the default
// behaviour of GpuPassTiming is unchanged). Pure.
inline int ParseGpuPassTimingMode(const wchar_t* v) {
  if (!v) return kGptModeFull;
  while (*v == L' ' || *v == L'\t') ++v;
  if (_wcsnicmp(v, L"timestamps", 10) == 0 || (v[0] == L'1' && (v[1] == 0 || v[1] == L' ' || v[1] == L'\t')))
    return kGptModeTimestamps;
  return kGptModeFull;
}
// Configuration-time incompatibility (cockpit ipd refuses to arm next to it): GPU pass timing configured in the mode
// that hooks DCS's context table. Its mere presence (timestamps mode) is no reason: that mode installs no context-table
// hook. Pure.
inline bool GpuTimingHooksContext(bool gpuPassTiming, int mode) { return gpuPassTiming && mode != kGptModeTimestamps; }

Config g_cfg;
bool g_mute = false;  // set by the offline tests

// Small render-thread round (2026-12-06, artifacts\rt-audit-2026-12-05\SMALL_RT.md): more exact levers, further bits of
// [D3D] RtLeanOff (a set bit holds that lever off, live: the old code). Each keeps DCS's image, its D3D state and every
// reference count as before (test/rt_lean_test.h compares the old and new paths).
//   32 kSrMaskSave    the DLSS mask replays' save / restore (fixation_depth.h MaskReplayBegin / End): no 2.7 KB clear
//                     of a save block that the last restore left empty, the UAV range found in one scan, only the
//                     saved slots released
//   64 kSrTexPrefetch the recorders' texture checks (gb_rec.h CheckSegmentRaw / PlanSegRaw, shadow_rec.h
//                     CheckTexturesRaw) prefetch the entries and texture lines they read a few entries ahead
//  128 kSrPassRec     early_shaders.h RecOf: a small direct-mapped cache of the pass records in front of the map
//  256 kSrPassIs      fixation_depth.h PassIs: the pass name compared in place (no copy, no strcmp call)
enum : uint32_t { kSrMaskSave = 32, kSrTexPrefetch = 64, kSrPassRec = 128, kSrPassIs = 256, kSrAll = 480 };
// Small RT 2 (2026-12-06, artifacts\final-audit-2026-12-06\SMALL_RT2.md; I_LEVERS.md rows 2, 4, 5): further bits of
// [D3D] RtLeanOff, same rule (a set bit = the old code, live; 0 ships). None changes a D3D11 call that sets state,
// draws or uploads, nor a value any decision reads (test/small_rt2_test.h runs each against its old code).
//  512 kSr2ClRelease  the recorders' executed command lists (gb_rec.h WrapSlot, shadow_rec.h WrapTarget) handed to
//                     deferred_rec.h's retire queue and released by a recorder pool worker after its next job (the
//                     payload worker's 50 ms tick and every recorder shutdown drain what is left) instead of one
//                     Release each on the render thread
// 1024 kSr2ObsLane    shadow_inst.h GbObserver: its in-flight count and selection counters on a per-thread lane
//                     (one writer: a plain load and store) instead of two or three locked adds per item; Shutdown's
//                     drain reads the lanes after FlushProcessWriteBuffers
// 2048 kSr2VbCount    vb_spread.h DrawPre / DrawPreBody: the per-draw counters (render thread only) as one load and
//                     one store instead of a locked add; the worker reads them as differences
// 4096 kSr2TexFlags   tex_bind.h: the hook variant that reads its three flags (measure, timer cache, dedupe) in one
//                     4-byte load (they share a word: g_hookFlags below) instead of three
// [D3D] SmallRt2Timing (measure only, live, default 0): an rdtsc scope per lever (texture binds: one call in 32), one
// "small rt2:" line per [D3D] SmallExactLogSec window (small_rt2.h).
enum : uint32_t { kSr2ClRelease = 512, kSr2ObsLane = 1024, kSr2VbCount = 2048, kSr2TexFlags = 4096, kSr2All = 7680 };
// Mask replay round (2026-12-07, artifacts\final-audit-2026-12-06\MASK_REPLAY.md; O_DLSS_MASKS.md plan P2, E2 + E3): a
// further bit of [D3D] RtLeanOff, same rule (a set bit = the old code, live; 0 ships). The replays bind and put back
// exactly what they did; only reads of state that cannot have changed are left out (test/dlss_validate_test.h runs
// both paths). [DLSS] ReplayVerify=1 (dev) makes the left-out reads anyway and counts every difference.
// 8192 kSr3MaskReplay  fixation_depth.h: MaskDraw hands the blend state, factor and sample mask it read to
//                      MaskReplayBegin (no second OMGetBlendState for the same draw, E2); the cockpit glass replay,
//                      which runs DCS's own pixel shader, neither reads it nor sets it again (E3); MaskReplayBegin
//                      reads DCS's targets, DSV and output-merger UAVs in one getter instead of two (E1a, 2026-12-14;
//                      DCS's targets are still read at every replay: a compute UAV bind can unbind them without an OM
//                      call, test/dlss_validate_test.h)
enum : uint32_t { kSr3MaskReplay = 8192, kSr3All = 8192 };
// Payload hygiene (2026-12-07, artifacts\final-audit-2026-12-06\PAYLOAD_HYGIENE.md; P_EFFICIENCY.md P16): a further
// bit of [D3D] RtLeanOff for the one hygiene lever that also runs on the render thread, same rule (a set bit = the old
// code, live; 0 ships). It changes no D3D11 call and no value any decision reads (test/payload_hygiene_test.h runs both
// paths). The other hygiene levers run off the render thread only (recorder pool, config and audio threads): no bit.
// 16384 kSr4LogKick   main/log.inc, log_writer.inc: after a poll that wrote nothing the log writer waits idle (up to
//                     250 ms) and the next queued line wakes it (KickIdleWriter: a fence and a flag read per queued line,
//                     one SetEvent per idle period), instead of polling every 10 ms for ~8 lines/s; the same lines in the
//                     same order with the same stamps, none later than with the poll
enum : uint32_t { kSr4LogKick = 16384, kSr4All = 16384 };
// Prefilter size cache (2026-12-07, audit U R2; vb_spread.h): a further bit, same rule (a set bit = the old code, live;
// 0 ships), so the frame-block A/B ([Bench] FrameAb) can alternate it. [D3D] BillboardVbSpreadTiming bit 4 also turns
// it off (either one). One-way: it only rejects draws the IAGet* path would refuse, or leaves a billboard stock.
// 32768 kSr5PrefilterSize  vb_spread.h PrefilterRejects: a noted buffer whose last read size is not the billboard's
enum : uint32_t { kSr5PrefilterSize = 32768, kSr5All = 32768 };
// every RtLeanOff bit (1..16 first round, 32..256 second, 512..4096 small RT 2, 8192 mask replay, 16384 payload hygiene,
// 32768 prefilter size cache)
constexpr uint32_t kRtLeanOffMask = 65535;
// Default 512: the off-thread command-list release (bit 512) stays off until a profile shows a render-thread gain
// (live A/B 2026-12-07: ~0 alone, more total CPU; review N_SMALL_RT2 F1-F10). Every other lever ships on.
constexpr uint32_t kRtLeanOffDefault = 512;
std::atomic<uint32_t> g_smallRtOff{kRtLeanOffDefault & kSr2All};  // until the first configure: the shipped default
inline bool SmallRt(uint32_t bit) { return (g_smallRtOff.load(std::memory_order_relaxed) & bit) == 0; }
inline void SetSmallRtOff(uint32_t bits) { g_smallRtOff.store(bits & (kSrAll | kSr2All | kSr3All | kSr4All), std::memory_order_relaxed); }
// Small payload savings (2026-12-14, artifacts\fable-audit-2026-12-07\audit-2026-12-14\PAYLOAD-BY-PASS.md): one key for
// the set, [D3D] PayloadLean (0 = the old code, the default; 1 = every part in kPlAll, 2 = those and kPlOneCheck, 3 = every
// part below; 256 + bits = just these parts, to find one that misbehaves; live). No part changes a D3D11
// call or a value a decision reads, and each may be switched while its code runs (test/payload_lean_test.h runs each
// against the old code). The tests and benches set the bits one by one, and a part whose bench costs
// more than it saves leaves kPlAll.
//   1 kPlBusy      fixation_depth.h HookBusy: the threads inside the upload / draw / map / state hooks counted on
//                  per-thread lanes (busy_lanes.h) instead of two locked adds per call
//   2 kPlPrefetch  gb_rec.h CheckSegmentRaw: the materials the check reads next are prefetched
//   4 kPlObserver  shadow_inst.h GbObserver: only items of the G-buffer model passes are read; technique selections are
//                  counted only while [Suite] GBufferInstCompile measures them
//   8 kPlEvents    deferred_rec.h, shadow_rec.h, gb_rec.h: no ResetEvent on an event known to be unset, no SetEvent on
//                  an event nobody can wait on
//  16 kPlOneCheck  gb_rec.h SegmentEntry: a recorded segment's textures are checked once before its list instead of three
//                  times (the last check, the one that decides, stays; what it finds DCS draws). Not in kPlAll: PayloadLean=2 is kPlAll with it,
//                  so a flight of 1 measures what it always did
//  32 kPlGuard     empty_item_guard.h InHook: the threads inside the hooks of DCS's buffer classes counted on per-thread lanes, as kPlBusy
enum : uint32_t { kPlBusy = 1, kPlPrefetch = 2, kPlObserver = 4, kPlEvents = 8, kPlAll = 15, kPlOneCheck = 16, kPlGuard = 32, kPlSet3 = 63 };
std::atomic<uint32_t> g_payloadLean{0};
inline bool PayloadLean(uint32_t bit) { return (g_payloadLean.load(std::memory_order_relaxed) & bit) != 0; }
inline void SetPayloadLean(uint32_t bits) { g_payloadLean.store(bits & kPlSet3, std::memory_order_relaxed); }
// The key's value -> the parts.
constexpr uint32_t PayloadLeanBits(int key) {
  return key >= 256 ? static_cast<uint32_t>(key) & kPlSet3 : key >= 3 ? kPlSet3 : key == 2 ? kPlAll | kPlOneCheck : key == 1 ? kPlAll : 0u;
}
// The hooks' locked instructions and one repeated check as one set, [D3D] HookLean (0 = the old code, the default; 1 = every part; 256 + bits = only
// those parts, for measuring; live, applied by perception_tick.inc). No D3D call, table entry or decision differs. The parts:
//   1 kHlCounts  asub_grid.h, cockpit_ipd.h: the upload and setter hooks' statistics without a lock (Bump, two that nobody reads left out); the
//                eye distance's upload callers on a lane (only with PayloadLean's kPlBusy, which is that kind of count's own switch)
//   2 kHlLocks   the mask replay's and the table writes' statistics, the compute UAV setter's mark, the two pass boundaries' in-flight marks, the
//                in-pass table writes of the render thread
//   4 kHlChain   asub_grid.h H_TpUpdate under fixation depth's upload hook: it does not ask for the table entry that hook holds
enum : uint32_t { kHlCounts = 1, kHlLocks = 2, kHlChain = 4, kHlAll = 7 };
std::atomic<uint32_t> g_hookLean{0};
inline bool HookLean(uint32_t bit) { return (g_hookLean.load(std::memory_order_relaxed) & bit) != 0; }
inline void SetHookLean(uint32_t bits) { g_hookLean.store(bits & kHlAll, std::memory_order_relaxed); }
constexpr uint32_t HookLeanBits(int key) { return key >= 256 ? static_cast<uint32_t>(key) & kHlAll : key >= 1 ? kHlAll : 0u; }
// A statistic with one writer at a time (the render thread): read from anywhere, never written by a reader.
inline void LeanAdd(std::atomic<uint64_t>& c, uint32_t bit) {
  if (HookLean(bit)) c.store(c.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
  else c.fetch_add(1, std::memory_order_relaxed);
}
// Small RT 2's scope timers ([D3D] SmallRt2Timing). Render-thread scopes: one writer, a plain load and store (Bump).
namespace srt2 {
std::atomic<bool> g_timing{false};
inline bool Timing() { return g_timing.load(std::memory_order_relaxed); }
inline void Bump(std::atomic<uint64_t>& c, uint64_t n = 1) {
  c.store(c.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
}
// 512: the release (or hand-off) loop at the end of a recorder pass (render thread): TSC ticks, passes, lists.
std::atomic<uint64_t> g_clTicks{0}, g_clPasses{0}, g_clLists{0};
// 2048: vb_spread.h DrawPre (render thread): TSC ticks, calls.
std::atomic<uint64_t> g_vbTicks{0}, g_vbCalls{0};
// 4096: texture binds (render thread): calls, and every 32nd call timed (ticks, timed calls).
std::atomic<uint64_t> g_tbCalls{0}, g_tbTicks{0}, g_tbTimed{0};
// 1024: shadow_inst.h GbObserver calls on no lane (bit set, or more threads than lanes; any thread: locked adds).
std::atomic<uint64_t> g_obsSharedTicks{0}, g_obsSharedCalls{0};
}  // namespace srt2

// Audible cue for the user in the headset (Beep is synchronous).
std::atomic<bool> g_beeps{true};  // [General] Beeps
void Chime(DWORD freq, DWORD ms) {
  if (!g_mute && g_beeps.load(std::memory_order_relaxed)) Beep(freq, ms);
}
double g_tscHz = 0;
void ApplyTimerConfig(bool startup = false);
void BenchUseCompactTexTable(bool on);
void ApplyBigPages(bool on);
void ApplyParUpload(bool on);
void ApplyDirectUpload(bool on);
void ApplySplitFilter(bool on);
void ApplyTextureHook();
void ApplyCostWeights();  // R142: a live enable of [Scene] CostWeights installs its hooks (wiring.inc)
// R142: set by the worker after its start-time installs (worker.inc); before that a live-enable install waits for them.
std::atomic<bool> g_startInstallsDone{false};
void ApplyAllocSlabs();  // R144: a live enable of [Model] AllocSlabs prepares the allocator detour (wiring.inc)
void ApplyDiagnostics(bool want);  // R144: a live [General] Diagnostics 0 -> 1 installs the measurement hooks (suite.inc)
std::atomic<bool> g_diagInstalled{false};  // R144: InstallDiagnostics ran (start key, live key, suite or motion flag)
// R144: what an ini reload does with [General] Diagnostics (pure). 1 = install the measurement hooks now (the same
// InstallDiagnostics the suite and run_motion.flag run mid-session); 2 = the key went 1 -> 0 while they are installed:
// they stay until the next DCS start (pass-through outside a measurement; no uninstall: ptiming, shadowpass, the
// allocator detour and the texture hook are shared with engine and perception features, R144 section 2); 0 = nothing.
// Before the worker's start installs (it installs them itself) and in PerceptionOnly: nothing.
constexpr int kDiagNothing = 0, kDiagInstall = 1, kDiagStaysUntilRestart = 2;
inline int DiagnosticsLiveAction(bool want, bool prevWant, bool installed, bool startInstallsDone, bool perceptionOnly) {
  if (perceptionOnly || !startInstallsDone) return kDiagNothing;
  if (want && !installed) return kDiagInstall;
  if (!want && prevWant && installed) return kDiagStaysUntilRestart;
  return kDiagNothing;
}
void ApplyTriCounter();
void ApplyCbSkip();
void ApplyCbUpload();
void ApplyPacer();
void ApplyTaskClock();
void ApplyFrameHeap();
void ApplyShadowTexSkip();
void ApplyShadowInst();
void ApplyShadowBatch();
void ApplyGBufferBatch();
void ApplyShadowRecorder();
void ApplyGBufferRecorder();
void ApplyPassFlush();
void ApplySrvTailTrim(bool on);
void ApplyFxApplySkip(int mode, bool verify, int verifyEvery);
void ApplyWaterSkip(bool engineOff);  // W1 (wiring.inc)
void ApplyWaterMerge(bool engineOff);  // F9 (wiring.inc)
void FxApplySkipBenchEnd();
void ApplyPrefetch();
void ApplyHoldYaw(int deg);
void ApplyPoseTest(double pitchDeg, double rateDps, bool holdPose, bool wallClock);
void ApplyR90Config();  // R90: PatchMode, [Log] Async (main.cpp, after patch_threads.h)
std::atomic<bool> g_enabled{true};
std::atomic<bool> g_debugHole{false};
std::atomic<bool> g_faulted{false};
// The collect hook could not be installed outside PerceptionOnly (Scene.dll missing after 5 min, exports renamed,
// vtable slot moved, VirtualProtect failure), or the worker thread died on a contained fault: the engine is latched
// off for the session (the kill switch, an ini engine key and the worker's ticks never turn it back on); the rest of
// the payload keeps running (worker.inc).
std::atomic<bool> g_collectMissing{false};
FILETIME g_iniTime{};
std::atomic<bool> g_benchRunningFlag{false};
std::atomic<bool> g_partitionBoost{false};  // see HookCollect
// In-flight kill switch ([Hotkeys] Toggle): true turns off, together, the
// measured optimizations the ini enabled. R142: reset by an ini reload only
// when an engine key changed value (inidiff::IsEngineKey, ini_diff.h); a Live
// write of a visual key ([Color], [VrFx], ...) or a new mtime alone keeps it.
std::atomic<bool> g_engineOff{false};
void OnEngineSwitch();  // engine.inc: recorder jobs of the other state go stale
// [General] PerceptionOnly=1 (default 0): the app installs DcsQvCull for Depth
// boost alone (Engine Optimizations off). Latched by the initial config read
// (a later ini change takes effect at the next DCS start). While set, only the
// perception features are installed: fixation depth / DepthGrid, the far
// depth export, CockpitTrueIpd (option 3, its R32 CPU path, StereoAck,
// BoostOut) and CockpitTrueIpdOwnship (stage 1: the G-buffer recorder is off).
// No engine optimization, recorder, benchmark, suite, diagnostics hook,
// governor action, engine toggle or Ctrl+Alt key; DcsQvCull_Status reports
// running + PerceptionOnly only (R62, status_word.h bit 38).
// The hooks it keeps, all pass-through or observing:
//   - Scene.dll collectSceneObjectsRenderables (HookCollect): view
//     classification only, for the eye separation (NoteCullSeparation,
//     option 3's measured-separation record pick) and the camera cut
//     (SceneCutReset); no volume patched, no thread limit touched.
//   - GraphicsCore BaseRenderingPass::execute (pass_timing.h): fixation
//     depth's pass-boundary callback; no timing recorded.
//   - G-buffer pass execute (gb_batch.h gbpass): option 3's observer, no
//     batching wrapper.
//   - DX11Renderer::draw (perception_device.h): one call, to learn DCS's
//     D3D11 context (shadow instancing / the split filter found it before);
//     the slot is restored at once.
//   - The perception modules' own hooks (fixation_depth.h, cockpit_ipd.h,
//     ovl_cpu.h, far_depth.h), as with PerceptionOnly=0.
std::atomic<bool> g_perceptionOnly{false};
// R30 governor (gov.h, perf_mon.h): the recorders' stage (0 = as configured,
// 1 = shadow split & 0x8, 2 = no helper lists, 3 = recorders paused), read by
// ApplyShadowRecorder/ApplyGBufferRecorder; the last verdict and the
// shader-variant warm-up for the status word.
std::atomic<int> g_govStage{0};
std::atomic<int> g_verdictNow{0};
std::atomic<bool> g_warming{false};
std::atomic<int> g_warmPercent{-1};     // status word bits 44-51: warm-up or prewarm percent, -1 none (perf_mon.h)
std::atomic<bool> g_prewarmNow{false};  // status word bit 52: the cache prewarm runs
qvstatus::Feature g_featLast[18] = {};  // ComputeStatus's last states (the features line)
void PerfOnToggle(bool off);

// Parses "virtual-key:modifiers" (decimal; modifiers Ctrl 1, Alt 2, Shift 4).
// "0:0" disables the key. Returns false for anything else malformed or out of
// range (key 1-254, modifiers 0-7), leaving vk = mods = 0.
bool ParseHotkey(const wchar_t* text, int& vk, int& mods) {
  vk = mods = 0;
  if (!text) return false;
  wchar_t* end = nullptr;
  long k = wcstol(text, &end, 10);
  if (end == text || *end != L':') return false;
  const wchar_t* m0 = end + 1;
  long m = wcstol(m0, &end, 10);
  if (end == m0) return false;
  while (*end == L' ' || *end == L'\t') ++end;
  if (*end != 0) return false;
  if (k == 0 && m == 0) return true;  // explicitly off
  if (k < 1 || k > 254 || m < 0 || m > 7) return false;
  vk = static_cast<int>(k);
  mods = static_cast<int>(m);
  return true;
}
// R42 colour modes (color_pass.h): the ini's [Color] values (config thread) and the ModeKey's choice
// (-1 = none; it cycles 0 -> 1 -> 2 -> 0 until the ini's Mode changes).
cpass::Cfg g_colorCfg;
bool g_starSize = false;  // [Color] StarSize (star_size.h), config thread
int g_colorKeyVk = 0, g_colorKeyMods = 0;  // [Color] ModeKey, off unless set
std::atomic<int> g_colorKeyMode{-1};
std::atomic<int> g_d3dMode{0};  // D3D11 filter mode, see d3dstate.h
std::atomic<bool> g_shadowTight{false};        // shadow_tight.h
std::atomic<bool> g_shadowDebugInvert{false};  // draw only the casters that would be removed
std::atomic<uint64_t> g_frameShadowRend{0};    // cascade renderables of the last quad frame (benchmark)
std::atomic<bool> g_allocSlabsOn{false};       // alloc_slab.h
std::atomic<uint32_t> g_allocSlabBytes{4096};
// Small RT 2, kSr2TexFlags: the three flags tex_bind.h's hook reads share one 4-byte word, so its lean variant reads
// them in one load (each is still its own atomic for every writer and every other reader).
struct alignas(4) HookFlags {
  std::atomic<bool> texDedupe{false};    // byte 0: g_texDedupeOn
  std::atomic<bool> hookMeasure{false};  // byte 1: g_hookMeasure
  std::atomic<bool> timerCache{false};   // byte 2: timercache::g_on (timer_cache.h)
  std::atomic<bool> tap{false};          // byte 3: a terrain call is being captured (terrain_hold.h, measure only)
};
static_assert(sizeof(HookFlags) == 4 && sizeof(std::atomic<bool>) == 1, "HookFlags: one byte per flag in one word");
enum : uint32_t { kHfDedupe = 0xffu, kHfMeasure = 0xff00u, kHfTimerCache = 0xff0000u, kHfTap = 0xff000000u };
HookFlags g_hookFlags;
// The three flags at one instant: one aligned 4-byte load (single-copy atomic on x64; each byte is its flag's value).
inline uint32_t HookFlagsWord() { return *reinterpret_cast<const volatile uint32_t*>(&g_hookFlags); }
std::atomic<bool>& g_texDedupeOn = g_hookFlags.texDedupe;  // tex_bind.h
std::atomic<bool>& g_hookMeasure = g_hookFlags.hookMeasure;
std::atomic<bool> g_triPlainOn{false};         // tricount (alloc_slab.h)
std::atomic<bool> g_cbSkipOn{false};           // cbskip (tex_bind.h)
std::atomic<bool> g_costWeightsOn{false};      // part_weights.h
std::atomic<bool> g_costWeightsSanity{false};
std::atomic<bool> g_cbUploadSkipOn{false};     // cbupload (tex_bind.h)
std::atomic<bool> g_pacerLowPowerOn{false};    // pacer.h
std::atomic<bool> g_taskClockOn{false};        // edtime.h
std::atomic<bool> g_frameHeapOn{false};        // frame_heap.h
// Frame-heap generation: +1 at every TFrameMemoryHeap<1>::reset_memory (frame_heap.h's
// hook). The renderables the recorders' workers read live in that heap: a job whose
// generation changed reads recycled memory (gb_rec.h HeapRecycled).
std::atomic<uint64_t> g_frameHeapGen{1};
// QPC of the last scene change: the G-buffer executions moved to another
// render graph (gb_rec.h), or the Lua hook reported a simulation stop, a
// mission load or a local player slot change. DCS frees the previous scene's
// objects around it while frames still render (no heap reset in between), so
// a recorder fault in a job started near it is contained per job
// (shrec::SceneChanging) instead of latching the recorder off.
std::atomic<int64_t> g_sceneChangeQpc{0};
std::atomic<bool> g_shadowTexSkipOn{false};    // shadow_tex.h        // time the allocator/texture hooks (suite counters only)

// System timer resolution for the DCS process (NtSetTimerResolution, 100 ns
// units). DCS reports 15.5 ms; Sleep(1) then lasts up to a full tick.
// D4: the request is made only when it changes, and released (FALSE) only if this payload made it (TRUE): every
// config reload called it, and a FALSE without a TRUE first could drop a request it never made.
ULONG g_timerResCurrent = 0;
bool g_timerResSet = false;  // this payload holds a 0.5 ms request
uint64_t g_timerResCalls = 0;  // NtSetTimerResolution calls made (tests)
bool SetTimerResolution(bool fine) {
  using Fn = LONG(NTAPI*)(ULONG, BOOLEAN, PULONG);
  static Fn fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtSetTimerResolution"));
  if (!fn) return false;
  if (fine == g_timerResSet) return true;  // nothing to change
  ULONG actual = 0;
  const LONG st = fn(5000, fine ? TRUE : FALSE, &actual);
  ++g_timerResCalls;
  g_timerResCurrent = actual;
  if (st == 0) g_timerResSet = fine;
  return st == 0;
}
// OpenXR session state tracked from dcs.log by the worker thread.
std::atomic<bool> g_xrFocused{true};
std::atomic<uint64_t> g_focusLosses{0};

// R107: qvini::Double (ini_read.h): missing, empty or unparsable -> the default (was _wtof: "abc" or an empty value
// read as 0, unlike color_grade.h's IniD); an unparsable value is logged.
double ReadDouble(const wchar_t* sec, const wchar_t* key, double def, const std::wstring& ini) {
  bool bad = false;
  const double v = qvini::Double(sec, key, def, ini.c_str(), &bad);
  if (bad) Log("config: [%ls] %ls is not a number; using its default %g", sec, key, def);
  return v;
}

// Dev mode: [Dev] IniPath in the deployed ini names a developer ini that
// replaces it entirely (both are watched); run_suite.flag is also accepted
// next to that file.
std::wstring g_devDir;
FILETIME g_devIniTime{};

// [Perception] FarDepthCoverageMode: "overlay" -> 0; absent, "hdr" or anything
// else -> 1 (hdr, far_depth.h 5d/5e); "anything else" sets *invalid.
int ParseFarCoverageMode(const wchar_t* m, bool* invalid) {
  *invalid = false;
  if (_wcsicmp(m, L"overlay") == 0) return 0;
  if (m[0] && _wcsicmp(m, L"hdr") != 0) *invalid = true;
  return 1;
}
bool g_farCovInvalidLogged = false;  // the invalid value is logged once per process
int g_farCovInvalidLogs = 0;

// [General] PerceptionOnly=1: the configuration that is applied. A fresh
// Config (every suite, benchmark and diagnostics key off) with the engine
// optimizations whose defaults are on switched off, the engine keys off, and
// the [Perception] keys, [Views] LampLight and SunGlare, the view classification thresholds and the log
// cadence taken from the ini. A new engine feature whose Config default is
// on must be added to the list below.
Config PerceptionOnlyConfig(const Config& c) {
  Config p;
  p.perceptionOnly = true;
  // Engine optimizations on by default.
  p.shadowTexSkip = p.bigPages = p.shadowInst = p.shadowBatch = p.shadowPlanAsync = false;
  p.shaderTimeCache = false;
  p.govEnabled = false;
  p.motionCounters = false;
  // R48: the R34 / R36 / R44 defaults that are on (ChainFast=7, ShaderFast=3, WorkerPlacement=2) were missing from
  // this list. ChainFast / ShaderFast were held off by the worker's PerceptionOnly guard only, and WorkerPlacement
  // (tplace::Tick, not guarded) only by the render thread staying unknown without the engine recorders.
  p.chainFast = p.shaderFast = 0;
  p.waterSkip = 0;  // W1
  p.waterMerge = 0;  // F9 (an engine part)
  p.workerPlacement = 0;
  p.splitFilter = false;  // R49: its Config default is now on (the shipped setting)
  p.suiteBenchEngine = p.suiteQuick = false;  // R107: their Config defaults are now on (shipped); no suite here
  // The engine toggle and the Ctrl+Alt keys (inert in the worker regardless).
  p.toggleVk = p.toggleMods = 0;
  p.developerKeys = false;
  // View classification (HookCollect: eye separation, camera cuts); [Cull] Enabled stays off.
  p.keepFraction = c.keepFraction;
  p.safetyNdc = c.safetyNdc;
  p.nativeKeepFraction = c.nativeKeepFraction;
  p.saccadeDeg = c.saccadeDeg;
  p.saccadeHoldFrames = c.saccadeHoldFrames;
  p.focusRatio = c.focusRatio;
  p.apexTolerance = c.apexTolerance;
  // Log lines.
  p.statsIntervalSec = c.statsIntervalSec;
  p.dumpViews = c.dumpViews;
  p.perfIntervalSec = c.perfIntervalSec;
  p.reloadFrameTimes = c.reloadFrameTimes;
  p.costTiming = c.costTiming;
  p.vramIntervalSec = c.vramIntervalSec;
  // [Perception]
  p.fixationDepth = c.fixationDepth;
  p.altitudeExport = c.altitudeExport;
  p.sceneCutReset = c.sceneCutReset;
  p.depthGrid = c.depthGrid;
  p.fixationDepthVerify = c.fixationDepthVerify;
  p.fixationDepthDump = c.fixationDepthDump;
  p.fixationTestGaze = c.fixationTestGaze;
  p.farDepthExport = c.farDepthExport;
  p.farDepthSlots = c.farDepthSlots;
  p.farDepthLogProj = c.farDepthLogProj;
  p.farDepthPreOverlay = c.farDepthPreOverlay;
  p.farDepthCoverageMode = c.farDepthCoverageMode;
  p.farDepthPostOverlay = c.farDepthPostOverlay;
  p.farDepthOverlayMask = c.farDepthOverlayMask;
  p.farDepthMaskPostInPlace = c.farDepthMaskPostInPlace;
  p.devTrimAfterFlySec = c.devTrimAfterFlySec;
  p.devOffPartsTest = c.devOffPartsTest;  // GitHub #73 live check: the panel test bits in PerceptionOnly too
  p.farDepthOverlayTrace = c.farDepthOverlayTrace;
  p.cockpitMaskExport = c.cockpitMaskExport;  // R65
  p.cockpitMaskDivisor = c.cockpitMaskDivisor;
  p.cockpitMaskViews = c.cockpitMaskViews;
  p.cockpitMaskNearM = c.cockpitMaskNearM;
  p.cockpitMaskDilate = c.cockpitMaskDilate;
  p.cockpitMaskDump = c.cockpitMaskDump;
  p.cockpitMaskLog = c.cockpitMaskLog;
  p.cockpitDepthExport = c.cockpitDepthExport;  // R69
  p.cockpitDepthDump = c.cockpitDepthDump;
  p.cockpitMotionExport = c.cockpitMotionExport;  // R70
  p.cockpitMotionClass = c.cockpitMotionClass;
  p.cockpitMotionDump = c.cockpitMotionDump;
  p.cockpitMotionFocus = c.cockpitMotionFocus;  // motion contract revision 4
  p.cockpitMotionDepth = c.cockpitMotionDepth;
  p.cockpitMotionFocusAssumeJitterFree = c.cockpitMotionFocusAssumeJitterFree;
  p.cockpitFgDump = c.cockpitFgDump;  // R71
  // R95 / R97: Sharp HUD (was missing here: the app writes it with the engine off and nothing was exported).
  p.symbologyExport = c.symbologyExport;
  p.symbologyAlpha = c.symbologyAlpha;
  p.symbologyPublishAlways = c.symbologyPublishAlways;
  p.symbologyHelmetOnly = c.symbologyHelmetOnly;  // #64
  p.lampLight = c.lampLight;  // [Views], worker.inc TickViewFixes
  p.sunGlare = c.sunGlare;
  p.cockpitTrueIpd = c.cockpitTrueIpd;
  p.cockpitTrueIpdLighting = c.cockpitTrueIpdLighting;
  p.cockpitTrueIpdForward = c.cockpitTrueIpdForward;
  p.cockpitTrueIpdHelmet = c.cockpitTrueIpdHelmet;
  p.cockpitTrueIpdOwnship = c.cockpitTrueIpdOwnship;  // stage 2 runs as stage 1 (no G-buffer recorder)
  p.cockpitTrueIpdOwnshipOneRead = c.cockpitTrueIpdOwnshipOneRead;  // small exact lever R3
  p.colorCheckBoundCache = c.colorCheckBoundCache;  // small exact 2: the colour pass runs in Perception-only too
  p.suiteCheckBoundCacheVerify = c.suiteCheckBoundCacheVerify;
  p.smallExact2Off = c.smallExact2Off;
  p.cockpitIpdDormant = c.cockpitIpdDormant;  // R128
  p.cockpitTrueIpdOverlays = c.cockpitTrueIpdOverlays;
  p.cockpitTrueIpdOverlayMvp = c.cockpitTrueIpdOverlayMvp;
  p.cockpitTrueIpdLog = c.cockpitTrueIpdLog;
  p.cockpitTrueIpdPrevLog = c.cockpitTrueIpdPrevLog;
  p.cockpitTrueIpdFrameDump = c.cockpitTrueIpdFrameDump;
  p.cockpitTrueIpdMvpDump = c.cockpitTrueIpdMvpDump;
  p.cockpitTrueIpdFrameDumpViews = c.cockpitTrueIpdFrameDumpViews;
  p.cockpitTrueIpdOverlayRestore = c.cockpitTrueIpdOverlayRestore;
  p.cockpitTrueIpdOverlayPath = c.cockpitTrueIpdOverlayPath;
  p.cockpitTrueIpdTestShiftMm = c.cockpitTrueIpdTestShiftMm;
  p.cockpitTrueIpdToggleVk = c.cockpitTrueIpdToggleVk;
  p.cockpitTrueIpdToggleMods = c.cockpitTrueIpdToggleMods;
  // [DLSS]: fixes for DCS's own DLSS, not engine optimizations (worker.inc TickDlssParts ticks them in this mode too):
  // the per-view presets, the edge repair and the injection's keys, auto exposure, the idle-set release, Instrument.
  p.dlssPeripheryPreset = c.dlssPeripheryPreset;
  p.dlssFocusPreset = c.dlssFocusPreset;
  p.dlssIgnoreDriverPreset = c.dlssIgnoreDriverPreset;
  p.dlssInstrument = c.dlssInstrument;
  p.dlssReplayLegacy = c.dlssReplayLegacy;
  p.dlssReplayVerify = c.dlssReplayVerify;
  p.dlssReplayLean = c.dlssReplayLean;
  p.maskReplayCensus = c.maskReplayCensus;  // the mask replays run in this mode too
  p.dlssReleaseIdleSets = c.dlssReleaseIdleSets;
  p.dlssReleaseAfterEvals = c.dlssReleaseAfterEvals;
  p.dlssForceAutoExposure = c.dlssForceAutoExposure;
  p.dlss = c.dlss;
  return p;
}

// [General] PerceptionOnly: every engine-side runtime flag off (LoadConfig
// applies nothing else in this mode).
void PerceptionOnlyFlags() {
  g_enabled = false;
  g_debugHole = false;
  g_partitionBoost = false;
  g_engineOff = false;
  g_allocSlabsOn = false;
  g_texDedupeOn = false;
  g_triPlainOn = false;
  g_cbSkipOn = false;
  g_costWeightsOn = false;
  g_cbUploadSkipOn = false;
  g_pacerLowPowerOn = false;
  g_taskClockOn = false;
  g_frameHeapOn = false;
  g_shadowTexSkipOn = false;
  g_shadowTight = false;
  g_shadowDebugInvert = false;
  g_d3dMode = 0;
}

// R107: keys of research features removed from src (archived in DcsQvCull/research_archive, one folder each, with a
// README on how to restore it). An ini may still carry them: DCS Control's template wrote several as constants (0),
// and a dev ini may hold others. They do nothing now. A switch key (kSwitch: non-zero turned the feature or probe on)
// with a non-zero value is logged once per key and value in the session (a changed value logs again), so a stale dev
// ini that still expects the feature is visible in the log; 0 / empty / non-numeric stays silent. A tuning key
// (kTuning: a parameter of the feature, often with a non-zero old default such as GpuDedupWarm=30, or a path) is never
// logged: it did nothing without its switch, and the dev ini still carries the old defaults (R115 I3). Nothing else
// reads these keys.
constexpr bool kSwitch = true, kTuning = false;
struct RetiredKey {
  const wchar_t* sec;
  const wchar_t* key;
  const char* what;  // the removed feature and its archive folder
  bool sw;           // kSwitch: logged when non-zero; kTuning: never logged
};
constexpr const char* kRetFbc = "R53 / R38 rank 2 focus broadcast, research_archive\\R53_R38_focus_broadcast";
constexpr const char* kRetPif = "R38 rank 1 periph inst filter, research_archive\\R38_periph_inst_filter";
constexpr const char* kRetR40 = "R40 [Color] grading (superseded by R42 Mode), research_archive\\R40_color_grading";
constexpr const char* kRetGpu = "R26-R29 closed GPU probes, research_archive\\R26_R29_closed_gpu_probes";
constexpr const char* kRetOvl = "R74b cockpit mask overlay (value 128, producer retired in R107; 128 stays reserved)";
constexpr const char* kRetSig = "S6 hook_sigs.h signature scan (DCS code is always found by content: src/resolve)";
const RetiredKey kRetiredKeys[] = {
    {L"D3D", L"FocusBroadcast", kRetFbc, kSwitch},
    {L"D3D", L"FocusBroadcastArchive", kRetFbc, kTuning},
    {L"D3D", L"FocusBroadcastKinds", kRetFbc, kTuning},
    {L"D3D", L"FocusBroadcastRelearnFrames", kRetFbc, kTuning},
    {L"D3D", L"FocusBroadcastStartDelay", kRetFbc, kTuning},
    {L"D3D", L"FocusBroadcastTestsPerFrame", kRetFbc, kTuning},
    {L"Suite", L"FocusGeomProbe", kRetFbc, kSwitch},
    {L"Suite", L"FocusBcastProbe", kRetFbc, kSwitch},
    {L"Suite", L"FocusBcastTiming", kRetFbc, kSwitch},
    {L"Suite", L"FocusBcastVerify", kRetFbc, kSwitch},
    {L"Suite", L"FocusVsCensus", kRetFbc, kSwitch},
    {L"Suite", L"FocusVsArchive", kRetFbc, kTuning},
    {L"D3D", L"PeriphInstFilter", kRetPif, kSwitch},
    {L"D3D", L"PeriphInstCoreMargin", kRetPif, kTuning},
    {L"D3D", L"PeriphInstCoreEdge", kRetPif, kTuning},
    {L"D3D", L"PeriphInstCoreShape", kRetPif, kTuning},
    {L"Suite", L"PeriphInstTiming", kRetPif, kSwitch},
    {L"Suite", L"PeriphInstVerify", kRetPif, kSwitch},
    {L"Color", L"SrgbMatch", kRetR40, kSwitch},
    {L"Color", L"BlackFloor", kRetR40, kSwitch},
    {L"Color", L"Contrast", kRetR40, kSwitch},
    {L"Color", L"Saturation", kRetR40, kSwitch},
    {L"Color", L"OutputGamma", kRetR40, kSwitch},
    {L"Suite", L"GpuSplit", kRetGpu, kSwitch},
    {L"Suite", L"GpuSplitFrames", kRetGpu, kTuning},
    {L"Suite", L"LodProbe", kRetGpu, kSwitch},
    {L"Suite", L"GpuDedup", kRetGpu, kSwitch},
    {L"Suite", L"GpuDedupWarm", kRetGpu, kTuning},
    {L"Suite", L"GpuDedupHashCap", kRetGpu, kTuning},
    {L"Suite", L"GpuDedupSnap", kRetGpu, kSwitch},
    {L"Suite", L"UavOverlap", kRetGpu, kSwitch},
    {L"Perception", L"CockpitMaskOverlay", kRetOvl, kSwitch},
    {L"General", L"SigScan", kRetSig, kTuning},  // the dev ini wrote 1 (the old default): never logged
};
// The retired switch keys of `ini` with a non-zero value not logged before (same key and value) in this session:
// logged now. Returns how many.
int NoteRetiredKeys(const std::wstring& ini) {
  static std::set<std::wstring> logged;
  int n = 0;
  for (const RetiredKey& r : kRetiredKeys) {
    if (!r.sw) continue;  // R115 I3: tuning keys are never logged
    wchar_t v[64] = {};
    GetPrivateProfileStringW(r.sec, r.key, L"", v, 64, ini.c_str());
    if (!v[0] || (wcstol(v, nullptr, 0) == 0 && wcstod(v, nullptr) == 0.0)) continue;
    if (!logged.insert(std::wstring(r.sec) + L"]" + r.key + L"=" + v).second) continue;
    Log("config: [%ls] %ls=%ls is a retired key (%s); ignored", r.sec, r.key, v, r.what);
    ++n;
  }
  return n;
}

namespace vrsp { void ReadConfig(const wchar_t* ini); }  // R139: [Suite] VrsProbe* (vrs_probe.h, measure only)
namespace pepl { void ReadConfig(const wchar_t* ini); }  // [Suite] PerEyeC2 / C4 / C5 / C7 (per_eye_live.h, measure only)

