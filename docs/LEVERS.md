# Levers and features: the registry

One row per lever or feature of DCS Control and the components it ships: the engine module (DcsQvCull), dcs-cpu-opt,
3D headphone audio, the OFXR frame generation layer, Cheeky (DLSS 5 / Foveated SR), the bundled Quad Views, the pupil
shift layer and what the app does itself. State: integration branch `r12/integ` (6cc08d96), 2026-12-13.
Everything still owed (flights, reads, pilot checks) is in one list: [MEASUREMENTS.md, Retest queue](MEASUREMENTS.md#retest-queue).

## How to use this file

- **The rule: every new ini key or profile field needs a row here** (or its key added to an existing row) in the same
  change. `py -3 -I tools/check_levers_doc.py` fails when a key the app writes, or a key a component reads, is not here.
- Find a lever by its UI name, its ini key or what it does. Keys are written `[Section] Key1, Key2` so the check can
  match them; OFXR, Cheeky and Quad Views keys are matched by name.
- A lever that is removed moves to [Removed](#removed) (its keys stay listed while a reader still ignores them). A lever
  that lives only on a branch or archive tag outside the integration branch goes to
  [Not in the integration branch](#not-in-the-integration-branch).
- Numbers and the reasoning behind a verdict live in [MEASUREMENTS.md](MEASUREMENTS.md); parked work in
  [PARKED.md](PARKED.md); how each lever finds DCS code, and what is not robust yet, in [ROBUSTNESS.md](ROBUSTNESS.md).

Columns:

- **Default**: what a new profile ships with. "app N" = the value DCS Control writes; otherwise the component's own
  default applies (the app does not write the key).
- **Finds DCS**: how the lever reaches DCS code.
  `manifest` = content-resolved by the engine module's resolver (`native/dcsqvcull/src/resolve`, writes only through
  ledger grants); `d3d11` = no DCS code address: D3D11/DXGI interception, DCS work identified by pass name, shader
  output, draw shape or bound state; `own resolver` = the lever's own content lookup (export, import or RTTI name, the
  audio resolver, dcs-cpu-opt signatures, the scene code matcher); `independent` = no DCS code touched (OS, OpenXR,
  files, NVIDIA APIs, or an engine module export); `fixed` = fixed RVAs or an address table checked by code hash or RTTI
  at that address; `stamp` = a PE-stamp allowlist.
- **2.9.33**: `yes` = finds DCS by content, works on 2.9.33 and refuses cleanly when DCS changes; `conditional` = works
  on 2.9.33 only because 2.9.33 kept 2.9.32's code layout (a later build can turn it off); `no` = off on 2.9.33.
  **2.9.34.31370**: every `manifest` lever resolves there too (67 of 67, 2026-12-17; flown: [MEASUREMENTS.md](MEASUREMENTS.md#dcs-2934-levers)). 0.7.6 and cand-r12s lose six on
  it (OverlayCpu, CockpitMaskXr, ContentTimeXr, FrameStartXr, FrameTimelineXr, CascadeCache): an address the manifest
  had left inside the hash, not changed code ([ROBUSTNESS.md](ROBUSTNESS.md), "What 2.9.34 taught").
- **Verdict**: the latest one, with its date (DCS version in brackets). "-" = no measured verdict. A link opens the
  [MEASUREMENTS.md](MEASUREMENTS.md) section that holds the evidence; a verdict without a link has no row there yet.
- **Status**: `shipped` (in the app, on or as an option), `dev-only` (developer ini or a profile field without a
  control), `diagnostic` (measures, changes nothing shown), `dead` (no effect).

## Contents

1. [Engine module (DcsQvCull.ini)](#engine-module-dcsqvcullini)
2. [dcs-cpu-opt (DcsCpuOpt.ini)](#dcs-cpu-opt-dcscpuoptini)
3. [3D headphone audio (DcsQvCull.ini [Audio])](#3d-headphone-audio)
4. [OFXR frame generation (ofxr_bridge.ini)](#ofxr-frame-generation-ofxr_bridgeini)
5. [Cheeky: DLSS 5 and Foveated SR (CheekyFoveatedDLSS.ini)](#cheeky-dlss-5-and-foveated-sr)
6. [Quad Views (settings.cfg)](#quad-views-settingscfg)
7. [Pupil shift layer (PupilShift.ini)](#pupil-shift-layer-pupilshiftini)
8. [App-only features](#app-only-features)
9. [Removed](#removed)
10. [Not in the integration branch](#not-in-the-integration-branch)

---

## Engine module (DcsQvCull.ini)

The app writes `Saved Games\DCS\Scripts\Hooks\..\DcsQvCull.ini` next to the module; only keys that follow the profile
are written, every other key takes the module's default (`native/dcsqvcull/src/main/config.inc`,
`main/config_load.inc`). The module re-reads it every second (live reload); a change to an engine key resets the
in-flight kill switch.

### Core and culling

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Collect hook and view classification (core) | [Cull] FocusKeepFraction, SafetyNdc, NativeKeepFraction, SaccadeDeg, SaccadeHoldFrames, FocusRatio, ApexTolerance | always on | Hooks Scene.dll's collect call and tells periphery, focus and cockpit views apart; every other feature keys on it. The thresholds also run in Perception-only mode. | own resolver (export, IView vtable) + SceneLayout learnt from Scene.dll's collect code (`scene_layout_check.h`, r12 S6; the view-projection offset kCiViewProj only range-checked) | yes | - | shipped |
| Peripheral exclusion culling | [Cull] Enabled, DebugHole; [Suite] BenchCull | 0 | Adds the focus region as an exclusion volume to the periphery's culling. | as the core | yes | - | dev-only |
| Culling partition boost | [Scene] PartitionBoost; [Suite] BenchPartition | app 1 | Raises DCS's collect thread cap (DCSScene+0x40 and the call's cap argument). | own resolver (`scene_check.h` code matcher) | yes | [PASS 2026-12-12 (2.9.33): FI +0.007 ms [−0.100, +0.113], no gain, no cost; before, on 2.9.32, only collect ms was read (3.007 vs 2.974 ms/quad)](MEASUREMENTS.md#culling-threads-b7-partitionboost) | shipped |
| Collect threads max | [Scene] CollectThreadsMax; [Suite] BenchThreads | 0 | Overrides DCS's collect thread limit. | own resolver (as partition boost) | yes | [peer: no gain (2.9.30)](MEASUREMENTS.md#timer-resolution-rt-isolation-more-culling-threa) | dev-only |
| Balance culling by object cost | [Scene] CostWeights, CostWeightsSanity; [Suite] BenchCostWeights | app 1 | Partition weights from measured per-object costs, so collect chunks balance. | manifest | yes | [shipped (2.9.30): +2.75 % fps](MEASUREMENTS.md#partition-weight-getter-hook) | shipped |
| Tight shadow casters | [Shadow] TightCasters, DebugInvert, MarginFrac, MarginMin, FloorY; [Suite] BenchShadow | 0 | Culls cascade casters whose shadow cannot reach a visible receiver. | as the core (collect volumes through SceneLayout, r12 S6) | yes | [peer: rejected (2.9.30)](MEASUREMENTS.md#frame-start-drain-deferred-release-earlier-culli) | dev-only |
| Fine timer resolution | [Scene] FineTimerResolution; [Suite] BenchTimerRes | 0 | NtSetTimerResolution 0.5 ms for DCS. | independent | yes | [peer: no gain (2.9.30)](MEASUREMENTS.md#timer-resolution-rt-isolation-more-culling-threa) | dev-only |
| Three views | [Views] ThreeViews, ThreeViewsStripNdc, ThreeViewsIsolate, ThreeViewsKey; [Suite] ThreeViewsTiming | 0 | Right periphery drawn as an outer strip only; Quad Views fills the rest from the left view (Quad Views 0020/0029). | as the core + d3d11 (terrain constant buffer by size) | yes | [closed by the pilot 2026-12-03: GPU -0.7..-1.4 ms, artefacts](MEASUREMENTS.md#three-views) | dev-only |
| Scene-cut reset | [Perception] SceneCutReset | 1 | Resets Quad Views' temporal history on camera cuts. | independent (Quad Views export) | yes | - | shipped |

### G-buffer and model

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Multi-threaded G-buffer | [Model] GBufferRecorder, GBufferRecorderScope, GBufferRecorderWaitUs, GBufferRecorderIsland, GBufferRecorderMaxSegments, GBufferRecorderHelpers, GBufferRecorderCockpit, GBufferRecorderByOrdinal, GBufferRecorderRedo, GBufferRecorderSwapAhead; [Suite] BenchGBufferRecorder, BenchGBufferRecorderCockpit, GBufferRecVerify, GBufferRecVerifySec, GBufferRecVerifyStride, GBufferRecVerifyDump, GBufferRecVerifyDumpAll, GBufferRecVerifyLive, GBufferRecVerifyNoLatch, GBufferRecStateDump | app 1 | Records G-buffer pass draws into deferred command lists on worker threads, runs them on the render thread. | manifest | yes | [shipped 2026-10-10 (2.9.30): +21.7 / +23.7 % fps, exact; cockpit recorder 2026-12-03: RT -0.155 ms, kept exact; fixed addresses by content since S7d; on 2.9.33 the verify of 2026-12-12 is NOT RESOLVED: one start FAIL by 5 + 5 texels of 612 M, one PASS (Q14); its pixel verify runs only with [Suite] GBufferRecVerify, default 0](MEASUREMENTS.md#g-buffer-recorder) | shipped |
| G-buffer batching | [Model] GBufferBatching; [Suite] GBufferInstCompile, GBufferInstVerify, BenchGBufferInst | 0 | Instanced G-buffer draws through compiled model VS variants. | manifest | yes | [peer: exact, no gain (2.9.30)](MEASUREMENTS.md#g-buffer-instancing-r13) | dev-only |
| Multi-threading without driver support | [Model] RecordersEmulatedLists | auto: app 1 only on PCs without driver command lists | Runs both recorders on the D3D11 runtime's emulated command lists (AMD, Intel). | d3d11 | yes | - | shipped |
| Prepare shaders in the main menu; Shader compile threads | [Model] ShaderCacheDir, ShaderCachePrewarm, ShaderCompileWorkers | app: the app's state folder; 1; 0 (auto) | Disk cache and main-menu prewarm of the compiled instanced VS variants. | independent | yes | - | shipped |
| GPU-bound governor | [Governor] Enabled, GpuBusyPct, RenderIdlePct, CpuBusyPct, GpuFreePct, GpuFullPct, WindowSec, NeedSec, MinDwellSec, MinGainPct, TrialSec, RecheckSec, RevertBackoffSec, CadenceGpuPct, CadenceFreePct, CadenceRenderPct, CadenceReachPct | 1 | Steps the recorders' extra GPU work down while GPU-bound; keeps a step only when fps rises. A frame rate held at a fraction of the refresh rate is judged by GPU time; the app passes the rate it measured at launch (env `DCSVR_HEADSET_HZ`), and only its fractions count (unknown: the common rates). | independent | yes | [stage 2 under FG NOT RESOLVED 2026-12-06 (~2.9.32): pass rule met, frame-level gain not shown (Q35)](MEASUREMENTS.md#governor-stage-2-under-fg) | shipped |
| Pass flush | [Model] PassFlush; [Suite] BenchPassFlush, BenchPassFlushMask | 0 | Flush mask per pass at xrBeginFrame. | manifest | yes | [peer: rejected 2026-10-10: fps -10.2 %](MEASUREMENTS.md#flush-at-pass-boundaries-peer) | dev-only |
| SRV tail trim | [Model] SrvTailTrim; [Suite] SrvTailTrimVerify, SrvTailTrimVerifySec, BenchSrvTailTrim, SrvSpanCount | 1 with State filter (Engine page) | Drops identical setShaderResources tails. | manifest | yes | [GO 2026-12-12 (2.9.33): verify 0 mismatches, FI −0.107 ms [−0.214, −0.001], 12/12 pairs; merged into r12/integ 2026-12-12](MEASUREMENTS.md#w-18-srv-identical-tail-trim-r3-n5) | on (with State filter) |
| Parallel upload | [Model] ParallelUpload; [Suite] BenchParallelUpload | 0 | Structured-buffer uploads on helper threads. | manifest | yes | [peer: rejected 2026-10-09: fps -11.3 %](MEASUREMENTS.md#parallelupload-gbufferbatching-peer) | dev-only |
| Frame memory per thread | [Model] FrameHeapSlabs; [Suite] BenchFrameHeap | app 1 | Per-thread slabs for TFrameMemoryHeap; also the frame-heap generation the recorders check. | manifest | yes | [shipped (2.9.30): +1.53 % fps](MEASUREMENTS.md#edcore-frame-heap-slabs) | shipped |
| Model data allocator | [Model] AllocSlabs, SlabBytes; [Suite] BenchAllocSlabs | app 1 | Per-thread slabs for NGModel's instance-data allocator. | manifest | yes | - | shipped |
| Lock-free statistics counter | [Model] PlainTriangleCounter; [Suite] BenchTriPlain | app 1 | Removes the lock prefix of the triangle counter add (a 1-byte grant). | manifest | yes | [shipped (2.9.30): with the CB skip +3.6 % fps](MEASUREMENTS.md#triangle-counter-cb-skip) | shipped |
| Direct upload | [Model] DirectUpload; [Suite] DirectUploadCount, DirectUploadVerify, BenchDirectUpload | 0 | Per-frame model page upload straight into the mapped buffer. | manifest (S7: upload slot, Map / Unmap, page and buffer fields learnt) | yes | [peer: exact, no gain (2.9.30)](MEASUREMENTS.md#direct-upload-into-mapped-pages-r16) | dev-only |
| Small GPU bundle | [Model] SmallGpuBundle; [Suite] GpuBundleTiming, GpuBundlePairs | 0 | Every built small exact GPU item at once, for measuring. | d3d11 | yes | - | diagnostic |

### Shadows

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Multi-threaded shadows | [Model] ShadowRecorder, ShadowRecorderScope, ShadowRecorderWaitUs, ShadowRecorderPriority, ShadowRecorderSplit, ShadowRecorderHelpers, ShadowRecorderInstancing, ShadowRecorderNest; [Suite] ShadowRecVerify, ShadowRecVerifySec, BenchShadowRecorder | app 1; helpers app 3 (1 on 8 logical cores or fewer) | Records cascade shadow passes into command lists on worker threads. | manifest | yes | [shipped 2026-10-09 (2.9.30): +3..+5 % fps, exact](MEASUREMENTS.md#shadow-recorder-deferred-contexts) | shipped |
| Faster shadow drawing (instancing, batching, planner) | [Model] ShadowInstancing, ShadowBatching, ShadowPlanAsync, ShadowPlanWaitUs; [Suite] ShadowInstCompile, ShadowInstVerify, BenchShadowInst, BenchShadowPlanAsync | app 1 (one switch drives five keys) | Compiles instanced shadow VS variants and draws matching casters together; plans batches on planner threads. | manifest | yes | [shipped (2.9.30): exact, motion frame -3.7 %](MEASUREMENTS.md#shadow-caster-instancing-r12) | shipped |
| Faster shadow drawing (texture skip) | [Model] ShadowTextureSkip; [Suite] BenchShadowTex | app 1 | Skips texture binds the shadow shaders never read. | manifest | yes | [shipped (2.9.30): 97.5 % of shadow texture sets skipped](MEASUREMENTS.md#shadow-texture-skip-r10-c2) | shipped |
| Faster shadow drawing (big pages) | [Model] BigModelPages, BigPageBytes; [Suite] BenchBigPages | app 1; 4 MiB | Larger NGModel allocator pages. | manifest | yes | - | shipped |
| Cache distant shadows | [Shadows] CascadeCache, CascadeCacheMask, CascadeCacheMaxAge, CascadeCacheMarginPct, CascadeCacheVerify; [Suite] CascadeCacheTiming | 0 | Reuses far cascades' static depth for up to MaxAge frames. | manifest | yes | [NO-GO 2026-12-06 (2.9.32): +0.03..+0.08 ms GPU, reuse 5 %](MEASUREMENTS.md#cascade-cache-exact) | shipped (option, off; NO-GO: off is stock; 0.7.6: hidden behind Developer options unless a profile has it on, pilot decision 2026-12-12) |
| Empty bucket skip | [RtMeasure] EmptySkip, EmptySkip2; [Dev] EmptySkipResearch | 0 | Skips cascade instancer draws proven empty. | manifest (InstanceManager2 vt[30] / vt[33] exact leaves, Instancer2 slots; zone rules) | yes | [EmptySkip2 INVALID 2026-12-08: inert; D3D-call skip NO-GO 2026-12-06](MEASUREMENTS.md#emptyskip2) | dev-only |

### Trees and billboards

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Faster distant trees | [D3D] BillboardVbSpread, BillboardVbSpreadPasses, BillboardVbSpreadTimePasses, BillboardVbSpreadTiming, BillboardVbSpreadLogSec, BillboardVbSpreadBlock | app 256; passes 5 | Rebinds the SpeedTree billboard vertex buffer to a stride-256 copy (L2 spread), in the G-buffer and flat shadow passes. | d3d11 (draw shape, pass) | yes | [GO 2026-12-06 (2.9.32): flat shadows GPU -0.37 ms](MEASUREMENTS.md#flat-shadow-spread) | shipped |
| Packed distant trees | [D3D] BillboardPack, BillboardPackShippedOnly | app 272 (K16 + flat shadows, NVIDIA only); ShippedOnly 0 (dev) | Draws 16 billboards per instance with DCS's VS patched; a self-check turns it off on a mismatch. While more than one shader of the cache fits DCS's trees, DCS draws them itself ([since 0.7.7](MEASUREMENTS.md#q82); 0.7.5 and 0.7.6 took the first that fitted). Known gap: DCS's own shader missing from its cache while another fits on three draws. DCS's tree shaders are read from Saved Games and from the maps' shipped caches (before 2026-12-11 Saved Games only: inert on stock installs); ShippedOnly=1 skips Saved Games (a stock install's view). | d3d11 (VS identified by stream-output compare) | yes | [GO 2026-12-06 (2.9.32): flat pass -0.15 ms; 2.9.33: PASS non-inferior FG off 2026-12-10 (cum_heavy, pack + prefilter, FI -0.006 [-0.108, +0.095]); headroom under the FG cap RT -0.43 (cum_ramp, REPORT)](MEASUREMENTS.md#k16-packing-in-flat-shadows) | shipped |
| VB pin at creation | [D3D] BillboardPinAtCreation | app 1 with Packed distant trees | Billboard VBs land on fast GPU addresses; the spread hook steps aside. Since 2026-12-16 the fast places are prepared once on DCS's render thread at its first draw (8,192 of them, about 60-90 ms; enough for a whole load) and the addresses checked there; refilled in the menus three seconds after DCS's "simulation stopped", or at once when over half are used (restarts load again within 0.7-1.5 s); with Quad Views a stop before the loaded mission's first frames does not count, and world frames that move on for two seconds take one back; DCS's own creates pass unchanged, with no NVAPI on its loader threads (before: up to 16 tries per VB there). | d3d11 | yes | [GO 2026-12-09 (2.9.32): FI -0.50 ms, 12/12 pairs, packing off; GPU-bound factorial +0.13 ms n.s.](MEASUREMENTS.md#vb-pin-at-creation) | shipped (with Trees by limit) |
| Prefilter size cache (with Faster distant trees) | [D3D] BillboardPrefilterCache | app 1 with Faster distant trees (r12) | A 4-way prefilter cache inside the spread's draw hook (RtLeanOff bit 32768 holds the base cache off). Live. | d3d11 | yes | [PASS non-inferior 2026-12-09 (2.9.32): FI -0.08 ms; 2.9.33: PASS non-inferior FG off 2026-12-10 (cum_heavy, FI -0.006 [-0.108, +0.095]); headroom under the FG cap RT -0.43 (cum_ramp, REPORT)](MEASUREMENTS.md#prefilter-size-cache) | shipped |
| Fast reject (with Faster distant trees) | [D3D] BillboardFastReject | 1 | A draw the spread's prefilter rejects goes to d3d11 without the draw hook: DCS's IA setters and the hook's own Post park d3d11's entry in the indirect slot, and take the two SRV re-arm points out with it, while the noted state is rejected (the notes' form first, sizes only when both forms are a billboard's; keys latched per pass; every 128th frame left unparked to count what parking avoids). Spread-alone passes with all four re-arm points only. Exact (one-way, the prefilter's own verdict). Live. Line `vb spread fast reject:`. | d3d11 | yes | [GO 2026-12-14 (2.9.33) with ReplayLean: FI -0.409 ms [-0.613, -0.204]](MEASUREMENTS.md#q57) | on by default, no app key |
| Trees by limit | [D3D] TreesByLimit, TreesByLimitGpuMs, TreesByLimitRtMs, TreesByLimitMarginMs, TreesByLimitSec, TreesByLimitDwellSec, TreesByLimitRenderPct, TreesByLimitPinnedGpuMs, TreesByLimitPinnedRtMs, TreesByLimitPinnedMarginMs | app 3 with Packed distant trees (3 = only while every tree buffer is pinned); margin pinned 0.5 | Turns the tree levers to stock while the render thread limits and the GPU has room. Line `trees by limit:`; with 3 and a tree buffer not pinned it says `waiting`, how many are missing and why; `undecided` (at most once a minute) when seconds are dropped as stalls. | independent | yes | [GO 2026-12-14 (2.9.33): FI -0.90 ms DLSS 5 off, -0.70 ms on; stays off under FG](MEASUREMENTS.md#vbgate-trees-vb-hook-by-limiter-gate) | shipped (with Packed distant trees) |
| Distant trees' cull, observer | [D3D] TreeCull=1, TreeCullLogSec | 0, 10 | First step of the distant trees' compute cull: at each tree draw it checks the state the cull would need, counts trees per view and its own render-thread time, and draws nothing differently. Live. Sees only draws of the spread's hook: no data while TreesByLimit has it out. | d3d11, inside the spread's draw hook | yes | observer flown 2026-12-16 (2.9.33): PASS, checks 0.011 ms F1 / 0.009 F2 ([design](../native/dcsqvcull/notes/tree-cull.md)) | diagnostic |
| Cull hidden distant trees | [D3D] TreeCull=2 (3 = always, for measuring), TreeCullCheck | 0 (app 2 with Cull hidden distant trees, off), 0 | Before a big batch of packed distant trees in a periphery view, a compute shader drops the trees that cover no sample or lie behind the depth already drawn; same image. 2 culls only while the GPU limits. Live. Needs BillboardVbSpread and BillboardPack, and acts only on a tree shader the packing has committed to and the cull knows (speedtree5.1, five code hashes, the same in 2.9.34's shipped caches); each new pixel shader and input layout proves itself first. The log's `tree cull status` says why when it does not cull. App: Engine page, GPU savings, shown with Developer options. | d3d11, inside the spread's draw hook | yes | [bit-identical offline; GO on the ramp 2026-12-17 (2.9.33): GPU 0.34 ms F1, 0.20 F2; low-flight guard NOT RESOLVED](../native/dcsqvcull/notes/tree-cull.md) | dev-only: low-flight guard and the combined flight owed (Q66) |

### D3D11 call path and exact render-thread levers

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Redundant state filter | [D3D] SplitFilter, SplitFilterOps; [Suite] SplitFilterVerify, BenchSplitFilter | app 1 | Filters redundant state calls in DCS's FX apply and draw. Its three invalidator hooks double as the context table guard, which stays in with the filter off while ChainFast, ShaderFast, the heat-pass watch or fixation depth need it (`research/ctx-table-guard`). | manifest | yes | [net NOT RESOLVED 2026-12-11 (2.9.33): FI +0.076 ms [-0.046, +0.198]](MEASUREMENTS.md#split-filter-net-effect-w3) | shipped |
| Proxy guard | [D3D] ProxyGuard | 1 | Leaves the split filter stock under a device proxy (ReShade); the context table guard installs nothing on a wrapper either way. | independent | yes | - | shipped |
| Faster terrain and shader paths | [D3D] ChainFast, ShaderFast; [Suite] ChainFastTiming, ChainFastVerify, ShaderFastTiming, ShaderFastVerify, ChainCensusSec, ChainDeriveCensus, ChainDeriveCensusMB | 7 and 3 (app 0 and 0 when off) | Shorter culling compute chains; wider grids for single-SM kernels. Exact. Full with SplitFilter off (context table guard) and under a device proxy. | d3d11 (kernels identified by output) | yes | [2026-10-16 (2.9.30): ChainFast -0.42 ms, ShaderFast -0.23 ms](MEASUREMENTS.md#chainfast-r34) | shipped |
| Faster object culling | [ChainFast] AsubGpuGrid, AsubGpuGridTiming, AsubGpuGridVerifySec, AsubGpuGridLogSec, AsubGpuGridBlock | app 1 | addsubobjects dispatched indirect with a GPU-sized grid; a verify every 300 s turns it off on a mismatch. | d3d11 (by output) | yes | [GO 2026-12-03 (2.9.32): frame -0.4..-1.1 ms, exact](MEASUREMENTS.md#faster-object-culling-addsubobjects-gpu-grid-cha) | shipped |
| Skip unused effects | [D3D] EarlyShaders; [Suite] EarlyShaderCensus | app 3 | Skips SSAO water work (bit 0) and idle hot-air passes (bit 1) when nothing drew. | d3d11 (by output, pass names) | yes | [GO ~2026-11-18 (~2.9.31): SSAO water skip GPU -0.23 ms on open sea, bit-identical](MEASUREMENTS.md#skip-unused-effects-earlyshaders) | shipped |
| Pass info cache | [D3D] PassInfoCache; [Suite] PassInfoCacheVerify | app 1 | One per-pass record lookup. | d3d11 | yes | [kept exact 2026-12-07; gain not resolved](MEASUREMENTS.md#small-rt-2) | shipped |
| Payload lean (small savings, one set) | [D3D] PayloadLean | 0 | Dev key, live. Four exact savings in our own code: threads inside the upload, draw, map and state hooks are counted on per-thread lanes instead of two locked adds per call (the uninstall interrupts every processor before it reads them); the G-buffer recorder's material check prefetches the materials it reads next (hints only); the G-buffer observer leaves at once outside the G-buffer model passes; the recorders skip event resets and sets that cannot matter. No D3D11 call and no decision changes. The engine kill switch does not set it; no OffParts bit. | own code only / independent | yes | bench 12-15 per part (saves in all four); not flown ([queue](MEASUREMENTS.md#q-new-payload-lean)) | dev-only, default 0 |
| Render-thread lean levers | [D3D] RtLeanOff | 512 | 16 exact render-thread levers, one bit each (prefetch, caches, single-writer counters, mask replay reuse, log kick, prefilter size cache); a set bit holds that lever off, live. The default 512 ships 15 of them on and holds one off (command lists released off the render thread). The engine kill switch does not set these bits (a lever inside a part it turns off stops with that part); no OffParts bit. | d3d11 / independent | yes | [GO 2026-12-12 (2.9.33): these bits and the cockpit recorder read as one set (Q11), FI −1.933 ms, upper −1.792; mask replay 0 differences in 4.6 M blends](MEASUREMENTS.md#small-rt-2) | shipped |
| Small exact masters | [D3D] SmallExactOff, SmallExact2Off, SmallRt2Timing, SmallExactLogSec, SmallExactBlock | 0 | A/B switches that hold every small exact lever off, and their timers. | independent | yes | - | diagnostic |
| Skip duplicate effect data | [Effects] SkipSameConstantBuffer; [Suite] BenchCbSkip | app 1 | Skips re-setting the same FX constant buffer. | manifest | yes | [shipped (2.9.30): with the counter +3.6 % fps](MEASUREMENTS.md#triangle-counter-cb-skip) | shipped |
| Constant upload skip | [Effects] SkipSameConstantUpload; [Suite] BenchCbUpload | 0 | Skips identical constant buffer uploads. | manifest | yes | [peer: rejected (2.9.30): 2 % repeats](MEASUREMENTS.md#material-cb-upload-skip-peer) | dev-only |
| Skip duplicate texture requests | [Texture] StreamDedupe; [Suite] BenchTexDedupe, BenchTexTable | app 1 | Dedupes repeated texture streaming requests. | manifest | yes | - | shipped |
| Streaming timer cache | [Timing] ShaderTimeCache, CacheUs; [Suite] BenchTimer | app 1; 1000 us | Caches dx11backend's per-draw ED_get_time. | own resolver (import slot by name) | yes | - | shipped |
| Task queue clock cache | [Timing] TaskQueueClock | app 1 (with or without the timer cache) | SyncTaskQueue::proceed's clock reads use the cache. | manifest | yes | [shipped (2.9.30): frame-start drain 2.9 to 1.6 ms](MEASUREMENTS.md#task-queue-clock) | shipped |
| FX apply skip | [D3D] FxApplySkip, FxApplySkipVerify, FxApplySkipVerifyEvery, FxApplySkipLogSec; [Suite] BenchFxApplySkip, FxApplyCount | 0 | Lean FX Apply on identical repeats. | manifest (SPassBlock vt[13], ApplyPassBlock and callees, split-filter and SRV sites, drawIndirect) | yes | [NO-GO 2026-11-11 (2.9.31): check 1.1-1.3 ms](MEASUREMENTS.md#fx-apply-skip-a3-overnight) | dev-only |
| D3D filter and meter | [D3D] Filter, Meter; [Suite] BenchFilter | 0 | The old redundant-state filter and its counter. | d3d11 | yes | [peer: rejected (2.9.30): -3..-5 %](MEASUREMENTS.md#early-d3d11-redundant-state-filter-peer) | dev-only |
| Submit thread | [D3D] SubmitThread, SubmitThreadLogSec, SubmitThreadPause, MtLockBench | 0 | D3D11 submission on its own thread (prototype); MtLockBench times the context lock. | manifest (Visualizer OpenXR deps) + d3d11 | yes | [NO-GO at FG off 2026-12-09 (2.9.32): FI +0.44 ms; mtlock NO CHANGE 2026-12-10 (2.9.33)](MEASUREMENTS.md#submit-thread-l2-fg-off) | dev-only |

### Threads, timing and OS

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Worker placement | [Threads] WorkerPlacement, PlaceRecheckSec, PlaceRecheckMode | 2 | Moves the module's threads off DCS's render core. | independent | yes | - | shipped |
| Thread census | [Threads] Census, CensusSec; [Suite] RunnableThreads, RunnableThreadsSec, RunnableThreadsEvery | 0 | Per-thread CPU and affinity lines. | independent | yes | [cand-r12 census 2026-12-11 (2.9.33): the render thread is the CPU limit; Main's figure includes the pacer spin](MEASUREMENTS.md#thread-census-cand-r12-2026-12-11) | diagnostic |
| Patch mode | [General] PatchMode | 1 | Code-site writes without a system-wide thread snapshot. | independent | yes | - | shipped |
| Async log | [Log] Async | 1 | DCS threads' log lines go through an async ring. | independent | yes | - | shipped |
| Low-power pacer (engine module) | [General] LowPowerPacer, LowPowerPacerTimeoutUs; [Suite] BenchPacer | 0 | Replaces Visualizer's pacer spin with a wait. dcs-cpu-opt has its own pacer (below). | manifest | yes | [peer: parked (2.9.30): fps -0.74 +-1.61](MEASUREMENTS.md#main-thread-pacer-mwaitx-peer); [census 2026-12-11: Main is mostly pacer spin, not the limit](MEASUREMENTS.md#thread-census-cand-r12-2026-12-11) | dev-only |
| Terrain prefetch fix | [Prefetch] Mode, WindowMs, TableBits, SpinCap; [Suite] BenchPrefetch, BenchPrefetchTableBits | app skip; 5000; 20; 600 | Skips repeated PrefetchVirtualMemory ranges from terrain threads (Observe only counts). | independent | yes | [on since 0.5.5: 94.9 % calls skipped; SpinCap 2026-11-23: RT -7.5 %](MEASUREMENTS.md#terrain-prefetch-fix) | shipped |
| Render-thread isolation | [Suite] BenchIsolation | - | Reserves a core for the render thread (bench variant only). | independent | yes | [peer: no gain (2.9.30)](MEASUREMENTS.md#timer-resolution-rt-isolation-more-culling-threa) | diagnostic |

### Terrain and water

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Skip hidden water | [Water] SkipHiddenWater, NoSubmitProbe; [Suite] WaterSkipTiming, WaterSkipTimingFrames | 0 (app 3 when on) | Water mask, refraction and water passes skipped in views with no water (3 = no-submit). | d3d11 (pass names, GPU predicate) | yes | [correctness PASS 2026-12-06 (2.9.32); usefulness not measured with a real head](MEASUREMENTS.md#skip-hidden-water-mode-3-spatial-guard) | shipped (option, off) |
| Water sample merge | [Water] MergeWaterSample, MergeLogSec, FrustumLogEvery; [Log] LogicWait | 0 (no app option) | Merges each view's 50 km water sample into its main terrain sample through DCS's own merge path (1 merge if contained, 2 dry views, 3 observe); live key. FrustumLogEvery and LogicWait are measure only (r12, `robust/water-merge` dbd82a79). Upstream of the zone check: never touches the visitor. | manifest (content-resolved for 2.9.33) | yes | [NO-GO 2026-12-11 (2.9.33): mode 1 not exact, the water frustum is outside the main one in 2734 of 2852 lines](MEASUREMENTS.md#f9-water-sample-merge) | dev-only (stays off; NO-GO) |
| Peripheral LOD scale | [Model] PeripheralLodScale; [Suite] PeriphLodTiming, PeriphLodImage, BenchPeripheralLod | 0 | Lossy: periphery instancer LOD factors times a percent. | manifest | yes | [peer: no-go 2026-10-11 (2.9.30): PSNR 27-30](MEASUREMENTS.md#gpu-gap-starvation-gpu-dedup-content-id-uav-over) | dev-only |

### Colour and visual realism

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Color mode; Panel color correction; Color mode key | [Color] Mode, PanelGamut, ModeKey, ArmRepair, GlareHalfAlloc, Timing | Off; 0; 0:0 | Swaps DCS's tone-map pixel shader per view: Fix (black level, eye match) or Enhanced (filmic, adaptation). | d3d11 (tone-map pass, bound-state check) | yes | [R47 colour checks pass (2.9.30)](MEASUREMENTS.md#colour-modes-fix-enhanced); [glare half allocation FAIL on hardware 2026-12-08](MEASUREMENTS.md#glare-at-half-allocation) | shipped (option, off) |
| Fine-tune Fix | [ColorFix] ExposureEV, NightEV, Saturation, Warmth, AdaptBright, AdaptDark | 0, 0, 1, 0, 0, 0 | Brightness, night brightness, saturation, golden-hour warmth, eye adaptation for Fix. | d3d11 | yes | - | shipped |
| Fine-tune Enhanced, Night vision, Light glare | [ColorEnhanced] ExposureEV, NightEV, Saturation, Warmth, AdaptBright, AdaptDark, NightVision, NightVisionStrength, NightVisionBlue, NightVisionBlur, NightVisionScotopic, NightVisionPhotopic, Glare, GlareStrength, GlareThresholdEV, GlareRadius, GlareStreak | 0, 0, 1.15, 0.35, 0.4, 1.5; night vision on; glare on | Enhanced tuning; scotopic colour loss in the dark; halo on bright lights. | d3d11 | yes | - | shipped |
| Tone curve tuning (not written) | [ColorFix] and [ColorEnhanced] EqualizeEc, NightFloor, NightGate, Slope, Toe, Shoulder, WhiteClip, HueKeep, HueShadow, ChromaNorm, WhiteStart, GamutKeepSat, DarkDesat, DarkDesatDay, Dither, MeterFocus, GlareDebug, SrgbMatch | module defaults | The tone curve's own parameters; hand edits only. | d3d11 | yes | - | dev-only |
| Check-bound cache | [Color] CheckBoundCache; [Suite] CheckBoundCacheVerify | app 1 with Visual realism or the symbology layer | Caches the tone-map draw's bound-state verdict. | d3d11 | yes | [kept exact 2026-12-07](MEASUREMENTS.md#small-rt-2) | shipped |
| Colour probes | [Color] ToneProbe, ToneProbeHdr, ToneProbeViews, SwapProbe | 0 | Tone and swap diagnostics. | d3d11 | yes | - | diagnostic |
| Night tone | [Night] NightTone, NightExposureFloor, NightToe, NightExposureEV, NightGate | 0 | Darkens DCS's exposure at night (research R37). | own resolver (GraphicsCore exports, in-function scan) | yes | - | dev-only |
| Eye-focus blur | [VrFx] GazeDof, GazeDofStrength, GazeDofMaxArcmin, GazeDofSaccadeRelease, GazeDofSettleMs, GazeDofFadeInMs, GazeDofToleranceD, GazeDofFoveaGuardDeg, GazeDofPupilMm | off | Depth of field around the gaze distance (eye tracking). | d3d11 | yes | - | shipped (option, off) |
| G-force vision effects | [VrFx] GVision, GVisionStrength, GVisionMode, GVisionTolerance, GVisionRedout, GVisionUseGaze | off | Grey-out, tunnel vision, blackout and red-out under G (G from the Lua export). | d3d11 | yes | - | shipped (option, off) |

### DLSS (DCS's own)

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Periphery DLSS preset; Focus DLSS preset | [DLSS] PeripheryPreset, FocusPreset, IgnoreDriverPreset | off | DLSS preset of their own for the periphery and the focus; the driver's forced preset is hidden (pupil shift layer's DRS filter). Next mission. | own resolver (NGX, NVAPI exports) | yes | - | shipped (option, off) |
| Canopy frame and aircraft trails | [DLSS] EdgeRepair, EdgeRepairFrames, EdgeRepairStrength, EdgeRepairDepthRatio, EdgeRepairFlatFrames, EdgeRepairLights, EdgeRepairLightMask, EdgeRepairInject, EdgeRepairInjectReach, EdgeRepairLowLight, EdgeRepairLowLightLevel, EdgeRepairParkAfter | app 1 with DLSS improvements; low light only (EdgeRepairLowLight 1) | Fills what a nearer object just uncovered from the current frame after DLSS; parks its textures by day. | own resolver + d3d11 | yes | [parking GO 2026-12-10 (2.9.33): 80 MB per view freed](MEASUREMENTS.md#edgerepair-parking-by-day); [night RC SMOKE PASS 2026-12-11 (2.9.33)](MEASUREMENTS.md#r12-night-rc-kola) | shipped (option, off) |
| Light and afterburner trails | [DLSS] EdgeRepairLightMotion | app 1 with DLSS improvements | Lights and flames move with their aircraft. | d3d11 | yes | - | shipped (option, off) |
| Wing vapour trails | [DLSS] EdgeRepairParticles | app 25 with DLSS improvements | Vapour and LERX vortices move with their aircraft. | d3d11 | yes | - | shipped (option, off) |
| Cockpit glass trails | [DLSS] EdgeRepairGlass | app 10 with DLSS improvements | Canopy and HUD glass edges move with the cockpit. | d3d11 | yes | - | shipped (option, off) |
| DLSS auto exposure | [DLSS] ForceAutoExposure | app 1 with DLSS improvements | DLSS works out the exposure itself (next mission). | own resolver | yes | - | shipped (option, off) |
| Release idle DLSS sets | [DLSS] ReleaseIdleSets, ReleaseAfterEvals | 0 | Releases DLSS features DCS never evaluates again. Never written since 0.7. | own resolver | yes | [released nothing on 2.9.31](MEASUREMENTS.md#free-unused-dlss-memory) | dev-only |
| DLSS instrument and replay A/B | [DLSS] Instrument, ReplayLegacy, ReplayVerify | 0 | Feature-lifetime counters; mask replay A/B and verify. | own resolver / d3d11 | yes | [mask replay exact 2026-12-07: 0 differences](MEASUREMENTS.md#mask-replay-e2-e3) | diagnostic |
| DLSS mask replays, kept state | [DLSS] ReplayLean | 1 | Dev key, live: DCS's render targets are read once per pass and reused by the next replays while the output-merger binds, ClearState, command lists, context state swaps and compute UAV binds seen by the hooks prove them unchanged. The restore after every replay stays. ReplayVerify checks every reuse. | d3d11 | yes | [GO 2026-12-14 (2.9.33) with the fast reject: FI -0.409 ms [-0.613, -0.204], 0 differences](MEASUREMENTS.md#q57) | on by default, no app key |
| DLSS mask replay census | [Log] MaskReplayCensus; [DLSS] Instrument (per replay class) | 0 | Measure only: what each mask replay finds of DCS's state against the previous replay of its pass (targets, OM binds since, blend, PS, UAVs, raster, depth, viewports), per class (emitter, vapour, glass), one line per 10 s; with Instrument also a `dlss repair cost by replay class:` line (us per replay). | d3d11 | yes | - ([queue](MEASUREMENTS.md#q-new-dev-rt-savings)) | diagnostic |

### Perception and frame generation exports

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Perception-only mode | [General] PerceptionOnly | app 1 when Engine Optimizations are off | Installs only the perception features (depth, masks, symbology, DLSS fixes, colour). | own resolver (DX11Renderer exports) | yes | - | shipped |
| Fixation depth (Depth boost) | [Perception] FixationDepth, DepthGrid, FixationDepthVerify, FixationDepthDump, FixationDepthTestGaze | app 1 with Depth boost | Publishes the scene depth around the gaze (`Local\DcsVrFixationDepth_v1`). | d3d11 (pass names) + own resolver | yes | - | shipped (option, off) |
| Off near the ground | [Perception] AltitudeExport | app 1 with the altitude gate | Ownship height above ground from the Lua hook (`Local\DcsVrAltitude_v1`). | independent (Lua) | yes | - | shipped (option, off) |
| Far depth export | [Perception] FarDepthExport, FarDepthExportSlots, FarDepthLogProj, FarDepthPreOverlay, FarDepthPostOverlay, FarDepthCoverageMode, FarDepthOverlayMask, FarDepthMaskPostInPlace, FarDepthOverlayTrace | app 1 with Far depth; slots 1 | The focus views' depth and colour for Quad Views' Far depth. | d3d11 + own resolver | yes | [PILOT CHECK 2026-12-10 (2.9.33)](MEASUREMENTS.md#trim2-far-depth-a2slots-block-3-0700-1003); [overlay mask PASS 2026-12-05 (~2.9.32): about -105 MB](MEASUREMENTS.md#far-depth-overlay-mask-r8); mask as a GPU saving [NO-GO 2026-12-14: GPU +0.22 ms](MEASUREMENTS.md#far-depth-overlay-mask-gpu) | shipped (option, off; kept: the mask saves about 110 MB of VRAM) |
| Cockpit mask export | [Perception] CockpitMaskExport, CockpitMaskDivisor, CockpitMaskViews, CockpitMaskNearM, CockpitMaskDilate, CockpitMaskDump, CockpitMaskLog | app 1 with frame generation | Per-view cockpit coverage mask, only while OFXR reads it (heartbeat). | manifest (degrades to a late commit when not verified) | yes | [R65/R66 live PASS (2.9.30)](MEASUREMENTS.md#depth-and-motion-exports-to-ofxr) | shipped |
| Cockpit depth export | [Perception] CockpitDepthExport, CockpitDepthDump | app 1 with frame generation | The mask's depth companion. | manifest | yes | [R69 live-checked (2.9.30)](MEASUREMENTS.md#depth-and-motion-exports-to-ofxr) | shipped |
| Cockpit motion export | [Perception] CockpitMotionExport, CockpitMotionClass, CockpitMotionFocus, CockpitMotionDepth, CockpitMotionDump; [Dev] CockpitMotionFocusAssumeJitterFree | app 1 with frame generation; focus and depth only with their research fields | DCS's motion vectors, class, focus-view vectors and depth plane for OFXR. | manifest | yes | [R70 live-checked; R100 no smear (2.9.30)](MEASUREMENTS.md#depth-and-motion-exports-to-ofxr) | shipped |
| FG fixture dump | [Perception] CockpitFgDump | 0 | N frames of vectors, class, depth and colour for test fixtures. | d3d11 | yes | - | diagnostic |
| Sharp HUD; helmet symbology layer | [Perception] SymbologyExport, SymbologyAlpha, SymbologyHelmetOnly, SymbologyTrace, SymbologyTraceViews, SymbologyTraceSegments, SymbologyTraceTone, SymbologyTraceEffects; [Dev] SymbologyPublishAlways | app 1 with frame generation in VR; helmet only (app 1) unless Sharp HUD | HUD and helmet symbols as their own layer, taken out before synthesis and put back. | manifest (overlay camera sites by content: OverlayCpu, r12 S6) | yes | [SMOKE PASS 2026-12-11 (2.9.33): render point hooked by content, 0 faults](MEASUREMENTS.md#r12-sharp-hud-f16); [exactness: R96 (2.9.30), alpha unusable; 2.9.33 re-read queued (Q14)](MEASUREMENTS.md#sharp-hud-helmet-symbology-layer-r95-r96) | shipped |
| Dual camera (Depth boost) | [Perception] CockpitTrueIpd, CockpitTrueIpdLighting, CockpitTrueIpdForward, CockpitTrueIpdHelmet, CockpitTrueIpdOverlays, CockpitTrueIpdOverlayMvp, CockpitTrueIpdOverlayPath, CockpitTrueIpdOverlayRestore, CockpitTrueIpdToggle, CockpitTrueIpdLog, CockpitTrueIpdPrevLog, CockpitTrueIpdFrameDump, CockpitTrueIpdFrameDumpViews, CockpitTrueIpdMvpDump, CockpitTrueIpdTestShiftMm | app 1 with Depth boost; overlay path cpu | Cockpit, its lighting and displays at the true eye distance while the world renders boosted. | manifest + own resolver; overlay CPU path by content (OverlayCpu, r12 S6; the `ovl_cpu.h` tables are gone) | yes | [shipped 0.5.9 (2.9.30); overlay path by content since S6, image re-read queued (Q14)](MEASUREMENTS.md#dual-camera-depth-boost) | shipped (option, off) |
| Own aircraft at true depth | [Perception] CockpitTrueIpdOwnship, CockpitTrueIpdOwnshipOneRead | app 2 and 1 with Depth boost | The own aircraft's exterior model at the true eye. | own resolver (RTTI) + manifest | yes | - | shipped |
| IPD dormancy | [Perception] CockpitIpdDormant; [D3D] CockpitIpdLearnSparse | 1; 0 | Skips the dual camera's work at boost scale 1; a sparser overlay learner. | independent | yes | [merged 2026-10-22: ~9-11 us](MEASUREMENTS.md#cockpitipddormant) | shipped; sparse learner dev-only |
| Perception contract tick | none | always | Perception shared memory (boost out, pupil FOV) and edObjects reads. | own resolver (edObjects export) | yes | - | shipped |

### Diagnostics, suite and infrastructure

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Engine Optimizations key | [Hotkeys] Toggle | app 122:6 (Alt+Shift+F11) | All measured optimizations off and on in flight. | independent | yes | - | shipped |
| In-flight toggle beeps | [General] Beeps | app 1 | One beep off, two on. | independent | yes | - | shipped |
| Developer keys | [Hotkeys] DeveloperKeys | 0 | Ctrl+Alt F8-F12, PgUp, PgDn. | independent | yes | - | dev-only |
| Keep measurement hooks active | [General] Diagnostics; [Log] Census, CostTiming | 0 | Installs the timing and counter hooks outside the suite. | own resolver; model timing and task timing manifest | yes | - | dev-only |
| Log cadence | [Log] StatsIntervalSec, DumpViews, RecorderDetail, PerfIntervalSec, VramIntervalSec, ReloadFrameTimes | 10, 0, 0, 10, 60, 0 | The module's log lines. | independent | yes | [recorder probe repeats closed 2026-12-06](MEASUREMENTS.md#shadow-recorder-probe-repeats) | shipped |
| Live reload | none | always | The ini is re-read every second; an engine key change resets the kill switch. | independent | yes | [R143 joint test PASS](MEASUREMENTS.md#live-mode-live-reload) | shipped |
| Developer mode; payload; settings file | [Dev] PayloadPath, IniPath | empty | A hot-reloaded test payload and a replacement ini. | independent | yes | - | dev-only |
| Turned-off message test | [Dev] OffPartsTest | 0 | These `DcsQvCull_OffParts` bits read as turned off in the in-headset panel; nothing is switched off (GitHub #73 live check). | independent | yes | - | dev-only |
| DXGI trim | [Dev] TrimAfterFlySec | 0 | One IDXGIDevice3::Trim after N seconds of flight. | d3d11 | yes | [KILL 2026-12-09 (2.9.32): 0 MB freed](MEASUREMENTS.md#vram-trim-at-fly-180-s) | dev-only |
| Frame timeline | [Perf] FrameTimeline, TimelineSec, PoseProbe, EventLog | 0 | Per-frame timeline, pose probe and events. | manifest | yes | - | diagnostic |
| Black box | [Diag] BlackBox, BlackBoxSec, BlackBoxGpuEvery | 0 | Per-pass render-thread and GPU ms, cadence. | own resolver / d3d11 | yes | [ship-on KILL 2026-12-08 (2.9.32): 72.7 us/frame](MEASUREMENTS.md#black-box-shipped-on-g3) | diagnostic |
| Frame budget | [Log] FrameBudget, FrameBudgetMaxUs | 0, 20 | A `frame budget:` line after each `perf:` line: render-thread ms per frame in start / cull / topass / nine pass buckets / between / xr, the residual `unattr`, off-CPU, DCS's terrain update timer, DCS GPU busy, its own `self_us`. Top-level passes only; switches itself off above FrameBudgetMaxUs us/frame two lines in a row. Format v=1 in `diag_kit.h` (fbud), parser `diag_report.py budget`. | own resolver (xrEndFrame, terrain update) / Visualizer import | yes | cost 2026-12-14 (2.9.33): about 30 us/frame, above the 20 us rule: off for users, on in rig flights | diagnostic |
| Terrain items | [Diag] TerrainItems, TerrainItemsSec, TerrainItemsEmptyEvery | 0 | Terrain item cost per class and view (render-stage slots only, outside the zone check). | manifest (zone rules) | yes | - | diagnostic |
| Terrain phases | [Diag] TerrainPhases, TerrainPhasesSec | 0 | DCS's own terrain phase timers, read after the update; no timer of ours (S7: the update contains the zone check, phase B includes it). | manifest (zone rules) | yes | - | diagnostic |
| Frame marks | [Diag] FrameMarks | 0 | ETW frame events (2 adds a TSV). | independent | yes | - | diagnostic |
| Shader catalog | [Diag] ShaderCatalog, ShaderCatalogDir | 0 | Writes every shader DCS creates. | d3d11 | yes | - | diagnostic |
| Frame contract | [Contract] Enable, LogSec, LuaCrossCheck, RawModelTime | 0 (RawModelTime 1 inside Enable=1) | Frame contract taps and shared block (OFXR `frame_contract` reads it). RawModelTime adds DCS's raw model time per frame (contract revision 2, patch 0221). | own resolver (World.dll export) + Lua | yes | - | diagnostic |
| A/B benchmark and test suite | [Bench] Blocks, BlockSec, SettleSec, AutoStartSec, ThreadsB; [Suite] Quick, BenchEngine, BenchMicro, Label, SelfTest, Profile, MotionCounters, BenchCull, BenchTimer, BenchPartition, BenchIsolation, BenchThreads, BenchTimerRes, BenchFilter, BenchShadow, BenchAllocSlabs, BenchCostWeights, BenchCbUpload, BenchPacer, BenchFrameHeap, BenchShadowInst, BenchBigPages, BenchShadowTex, BenchTexTable, BenchGBufferInst, BenchParallelUpload, BenchShadowPlanAsync, BenchDirectUpload, BenchShadowRecorder, BenchGBufferRecorder, BenchPassFlush, BenchPassFlushMask, BenchSrvTailTrim, BenchSplitFilter, BenchTexDedupe, BenchCbSkip, BenchTriPlain, BenchPrefetch | 24 blocks of 5 s; quick 1, engine 1 | Ctrl+Alt+F11 or `run_suite.flag`: optimizations OFF against ON in blocks, `report_*.txt` and `bench_*.csv`. | per lever | yes | - | shipped (on demand) |
| Frame-block A/B | [Bench] FrameAb, FrameAbLever, FrameAbMask, FrameAbFrames, FrameAbGuard, FrameAbPassMs, FrameAbLogSec, PassMs | 0 | Alternates one lever every N frames. | independent | yes | [A/A PASS x2 2026-12-07](MEASUREMENTS.md#frame-a-b-tool) | diagnostic |
| Profiler | [Profile] Seconds, Threads, PeriodMs, Payload; [Suite] Profile | 20 s; Payload 0 | In-process sampling profiler. Payload=1 also lists every function of the engine module per profiled thread, exclusive and inclusive % (r12, from `diag/rt-measure`). | independent (.pdata) | yes | - | diagnostic |
| Render-thread probes | [RtMeasure] LightDiag, EmptyOracle, EmptyOracleEvery, EmptyOracleDump, EmptyIndirect, EmptyIndirectEvery, TerrainRt, LogSec, Block | 0 | Read-only render-thread measurements. LightDiag also prints per-refusal ULP / size buckets ("cascade light hist") and frame-to-frame light steps with the seconds between them ("cascade light steps") (r12, from `diag/rt-measure`). | EmptyOracle and TerrainRt manifest (zone rules); the rest d3d11 | yes | - | diagnostic |
| Constant upload count | [Suite] CbShareCount | 0 | Measure only, live: DCS's FX Apply constant uploads, how many repeat bytes sent earlier in the frame, ns per upload, own cost. Decides prefilled constant slices (Q62). Not together with FX apply skip. | manifest (SPassBlock vt[13]) | yes | [NOT RESOLVED, never flown](MEASUREMENTS.md#prefilled-constant-slices) | diagnostic |
| Suite counters moved to the manifest in S7 | [Suite] JoinTailCount, Terrain, ForwardRecCount, ForwardSplit, FxApplyCount, DirectUploadCount, DirectUploadVerify, MotionProfile | 0 | Measure-only counters (formerly at recorded RVAs). MotionProfile: frame-start drain, texture mip finalize, terrain build spatial; "terrain build objects" dropped (it reaches the zone decoder). | manifest (zone rules for Terrain, MotionProfile) | yes | [JoinTailCount NO CHANGE 2026-12-12 (2.9.33): counter start PASS, join tail 0 ms per frame, 249 of 251 joins complete](MEASUREMENTS.md#w-19-culling-join-tail-r15-f3); [ForwardSplit counter start PASS 2026-12-12 (2.9.33): 313 interval lines (on 2026-12-03 it did not start: 2.9.30 slot-19 thunk RVA, fixed in S7)](MEASUREMENTS.md#w-7-glass-forward-cockpit-recorder-a5) | diagnostic |
| Suite counters on the manifest or D3D11 | [Suite] ShadowRecCount, GBufferRecCount, SrvSpanCount, GpuPassTiming, GpuPassStats, GpuPassTimingMode, GapAttrib, GapAttribCalEvery, GapAttribDump, FrameStartGap, FrameStartGapSec, YawProfile, YawProfileStep, RotationProfile, RotationDegPerSec, RotationSeconds, VramCount, VramCountSec, VramCountCreates, GBufferTexCount, PeriphCensus, GeoOnlyProbe, PerEyePassCensus, PassTimelineSec | 0 | Measure-only counters and censuses. GpuPassTimingMode: `full` (default, as before) or `timestamps` (pass-boundary timestamps only, no context-table hooks, frames read 2 later; cockpit ipd, colour, far depth and masks run as untimed; the suite logs their counters over the window). | manifest or d3d11 | yes | - | diagnostic |
| Gap ablation | [GapDev] Enable | 0 | Draw-class ablation by `gap_plan.txt`. | d3d11 | yes | - | dev-only |
| Test pose rig | [Suite] HoldYawDeg, HoldPitchDeg, HoldPose, PoseWallClock, PoseRotateDps, YawScan, MotionSweep, MotionTaxi, MotionSeconds | off (HoldYawDeg -1) | Synthetic head pose through Quad Views' xrLocateViews. | independent (Quad Views layer) | yes | - | diagnostic |
| VRS probe | [Suite] VrsProbe, VrsProbeArms, VrsProbeImage, VrsProbeImageArms, VrsProbeImageWaitSec, VrsProbeInnerDeg, VrsProbePasses, VrsProbeRate, VrsProbeRepeats, VrsProbeRingDeg, VrsProbeSettleMs, VrsProbeStartDelay, VrsProbeViews | 0 | Variable-rate shading study, research builds only. | d3d11 | yes | [closed 2026-10-25 (2.9.30): lossy, PSNR ~28](MEASUREMENTS.md#vrs-r138-r141) | dev-only |
| Per-eye single pass | [Suite] PerEyeC2, PerEyeC4, PerEyeC5, PerEyeC7, PerEyeLogSec | 0 | Per-eye single-pass prototype parts. | d3d11 | yes | [parked 2026-11-19: frame +0.09 ms](MEASUREMENTS.md#per-eye-single-pass-prototype-all-families) | dev-only |
| Status word, part status, exit guard, module pin, disk prune | none | always | `DcsQvCull_Status`, `DcsQvCull_OffParts` (what turned itself off, named in the headset panel), the "status:" lines, shutdown fault guard, payload pin, output pruning. | independent | yes | - | shipped |
| Cockpit space listening test | [AudioTest] Active, Seed, Trials, Level | absent | Written by `DcsVr.Cli audio-test` while the pilot's listening test runs; removed after. | independent | yes | - | diagnostic |

---

## dcs-cpu-opt (DcsCpuOpt.ini)

`dcs_cpu_opt.dll` (`native/dcs-cpu-opt`), installed with or without Engine Optimizations. The app writes every key.

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Module switch | [DcsCpuOpt] Enabled | app 1 | Turns the module on; each part has its own key. | independent | yes | - | shipped |
| Faster asset decompression | [DcsCpuOpt] ZlibInflateOpt | 0 | libdeflate in place of DCS's zlib inflate for supported streams; same output, per-stream fallback. | own resolver (the three zlib imports) | yes | - | shipped (option, off) |
| Alternative terrain lookup | [DcsCpuOpt] TerrainLookupOpt | 0 (2 = measure only) | Replaces an edterrain4 lookup function with its own. | own resolver (unique signature, .pdata extent, masked hash, displacement targets; 2.9.32 also by PE identity) | yes | [KILL 2026-12-10 (2.9.33): +42 us per call slower](MEASUREMENTS.md#terrain-lookup-replacement-ours-vs-dcs-s-own) | shipped (option, off; KILL on 2.9.33 and still offered: off is stock, the option's text says "Slower than DCS's own in testing"; keep or remove is the pilot's decision in the options review, [Q39](MEASUREMENTS.md#q39)) |
| Faster ground vehicle routes | [DcsCpuOpt] TransportRouteOpt | 0 | Replaces Transport.dll's route search. | own resolver (as terrain) | yes | - | shipped (option, off) |
| Low-power frame pacing (AMD) | [DcsCpuOpt] LowPowerPacer | 0 | MONITORX/MWAITX in Visualizer's frame wait loop. | own resolver (full wait-loop pattern) | yes | - | dev-only (AMD; shown while on) |
| Reduce sound update frequency | [DcsCpuOpt] SoundCull | 0 (off while 3D audio is on) | Caps ed_sound updates at 60 Hz, checks distant silent sources less often. | own resolver (content gate: `SND_process` signature, whole-function masked hashes, call-site and frame-counter checks; the 2.9.32 / 2.9.33 identities only as a fallback; r12) | yes | - | shipped (option, off) |

---

## 3D headphone audio

The `[Audio]` section of DcsQvCull.ini (`native/binaural/include/binaural_config.h`), read by the engine module's audio
part; the DSP is `native/binaural`. Written only while 3D audio is on; every key applies in flight.

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Enable 3D headphone audio | [Audio] Binaural; [Hotkeys] AudioToggle | 0; Alt+Shift+F6 | HRTF rendering of DCS's mono 3D sounds; radio and intercom untouched. `toggle_audio.flag` switches it in flight. | own resolver (audio patterns, masked function hashes, call-target and mutex checks) | yes | [HRTF live PASS (0.7.1)](MEASUREMENTS.md#3d-headphone-audio-hrtf) | shipped (option, off) |
| HRTF profile; Head circumference | [Audio] Hrtf, HeadCircumferenceCm | default (SADIE II KU100); 57 cm | Generic or personal SOFA set; ITD from head size. | as above | yes | - | shipped |
| Update head tracking between frames | [Audio] LateHeadTracking | 1 | Head pose at audio rate from the pupil shift layer (`[HeadPose] Publish`). | as above | yes | - | shipped |
| Per-ear positioning for close sounds | [Audio] NearField | 1 | Near-field per-ear positioning. | as above | yes | - | shipped |
| Maximum 3D sounds; 3D sound level; CPU budget | [Audio] MaxObjects, LevelTrimDb, CpuBudgetPercent | 48; 0 dB; 25 % | Limits and level; backs off under the CPU budget. | as above | yes | - | shipped |
| Excluded contexts | [Audio] ExcludeContexts | none | Audio contexts kept on DCS's own panning (profile field only). | as above | yes | - | dev-only |
| Sound log | [Audio] LogVoices | 0 | Per-source diagnostics. | as above | yes | - | shipped |
| Cockpit space; Cockpit type; canopy | [Audio] CockpitSpace, CockpitSpaceFamily, CockpitSpaceCanopy; [Dev] AudioRoomNoMatch | 1 (Subtle); auto; 1 | Cockpit room acoustics, by aircraft family, less with the canopy open. | as above | yes | [cockpit space live PASS 2026-11-26; listening test pending](MEASUREMENTS.md#cockpit-space) | shipped |

---

## OFXR frame generation (ofxr_bridge.ini)

Fork `patches/ofxr-djules75` (0001-0246; 0237 to 0240 are on research branches) on upstream OFXR. Section `[ofxr]` unless shown. The layer finds no DCS code:
everything is OpenXR and D3D11/D3D12; DCS-specific data comes from the engine module's exports (cockpit mask, depth,
motion, symbology, frame contract). See [OFXR_LIMITS.md](OFXR_LIMITS.md) section 6 for keys never written.

### Pacing and cadence

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Method | [ofxr] enabled, backend, d3d11_bridge, motion_vectors | app: on with FG, nvidia, 1, off | Frame generation on, NVIDIA Optical Flow or FidelityFX; the D3D11 bridge copies only submitted swapchains (0002). | independent | yes | - | shipped |
| Generated frames (Auto 2X/3X) | [ofxr] adaptive_frame_gen, triple_frame_gen | app 1 (Auto), 0 | Switches between 2X and 3X by measured throughput; read live by the watcher (0140, 0157). Live mode writes Auto, 2X or 3X while DCS runs (GitHub #68) with NVIDIA, an OFXR with 0157, a session that can switch (started at Auto, 3X or with the Smoothness buffer) and a DCS frame limit at start that lets DCS render what the new mode asks; Method (on/off), Only when needed and Stop generating stay start-only ([OFXR_LIMITS.md](OFXR_LIMITS.md) section 7). | independent | yes | [R87 66-min soak PASS](MEASUREMENTS.md#generated-frames-auto-2x-3x); [live switch PASS 2026-12-12 (2.9.33): the mode takes within 1 ms, no stall](MEASUREMENTS.md#fg-mode-live-switch) | shipped |
| Native and the frame generation key (GitHub #68) | [ofxr] native_frame_gen; env `DCSVR_FG_HOTKEY`; profile frameGenModeKey, frameGenFactor 1 (Native) | 0, unbound | Native pauses generation (1X, the game's frames as they are) through the embedded-control pause path, synthesizers kept; read live by the watcher, a change of the three mode keys drops the key's choice (0228). The key cycles Native, Auto, 2X (3X goes to Native; a session that holds its multiplier only pauses and resumes); the panel shows the new mode 2.5 s. Native starts as Auto underneath (adaptive_frame_gen=1). With the key bound, Match refresh writes the full refresh rate (FramePacing.WrittenCapDivider); a lower custom limit holds Native (check `fg-key-cap`). Live mode switches to or from Native only with an OFXR that exports `OFXR_FgModeV1`. The key may be a joystick button ("joy:VVVV:PPPP:B", 0227) | independent | yes | merged, not flown, queue [Q50](MEASUREMENTS.md#q50) | merged into r12/integ (from `feat/fg-inflight-hotkeys`), not flown |
| Latency control: told display time | [ofxr] display_time_correction | 1 | Tells DCS the display time its frame is really shown at (0003, 0004). | independent | yes | [frame to photon 3X ~88 ms, 2X ~55 ms (an older build); lead told to DCS 2026-12-02: 2X 67 ms, 3X 89 ms](MEASUREMENTS.md#latency-control-told-display-time) | shipped (kill switch) |
| Probe of 2X from 3X | [ofxr] adaptive_probe | 1 | Probes whether 2X holds again from a stable 3X (0007). | independent | yes | - | shipped (kill switch) |
| Own binding queue | [ofxr] own_binding_queue | 1 | Bridge copies on a queue of their own (0007). | independent | yes | - | shipped (kill switch) |
| Smoothness buffer | [ofxr] deep_pipeline, pipelined_deep_hold | app 1, 1 (follows the buffer) | One more frame in flight; DCS's split-thread presenter also gets the held slot (0050). | independent | yes | [pipelined hold default 2026-10-20: late first synthetics 32 to ~2 per min](MEASUREMENTS.md#pipelined-deep-hold) | shipped |
| Only when needed | [ofxr] adaptive_cadence | app 1 | DCS at full refresh passes frames through (1X); 2X/3X takes over when it falls behind (0032, 0059-0062, 0067). | independent | yes | [R119 joint soak PASS](MEASUREMENTS.md#adaptive-cadence) | shipped |
| Stop generating | [ofxr] cadence_preference | app 1 (Balanced) | How readily 1X is tried: Steady, Balanced or Prefer refresh (0070-0075). | independent | yes | [flown, GitHub #17](MEASUREMENTS.md#adaptive-cadence) | shipped |
| Accountable rephase | [ofxr] cadence_accountable | 1 | Releases the application one presenter slot earlier after late first synthetics at cadence 2, and leaves 3 when it misses as much (0079); with the Smoothness buffer on only while another program's panel keeps its hold from working (0241, [flown 2026-12-17: GO](MEASUREMENTS.md#ofxr-0241-panels)). | independent | yes | [flown for GitHub #23](MEASUREMENTS.md#adaptive-cadence) | shipped (kill switch) |
| 3X exit learned | [ofxr] cadence_3x_exit | 1 | Leaves 3X on the work it would cost at 2X (0098, 0102). | independent | yes | [made for the 2026-11-23 flight (95 % at 3X)](MEASUREMENTS.md#3x-exit-learned) | shipped (kill switch) |
| Lazy synthetic slot | [ofxr] lazy_synthetic_slot | 1 | Makes the second synthetic slot only when 3X needs it (0034). | independent | yes | - | shipped (kill switch) |
| Prepare in the background | [ofxr] async_arm | app 0 | Prepares generation for a new swapchain (leaving F10) on a worker (0050). | independent | yes | [R92: leaving F10 40.5 vs 52.3 ms](MEASUREMENTS.md#prepare-in-the-background) | shipped (option, off) |
| Leader lead | [ofxr] leader_lead | 1 | Moves the release earlier when the runtime waits for an unwritten first synthetic (0078, 0082, 0083). | independent | yes | [default on 2026-11-15 (2.9.31): issue 23 fix](MEASUREMENTS.md#leader-lead) | shipped (kill switch) |
| Leader lead at fixed 2X | [ofxr] leader_lead_fixed | app 0 (profile field, no control) | Arms the lead at fixed 2X with Auto and the buffer off (0131, 0133). | independent | yes | [flown 2026-11-28: arms, no gain](MEASUREMENTS.md#leader-lead-at-fixed-2x) | dev-only |
| 2X release offset guard | [ofxr] release_offset_guard | 1 | Refuses release-offset raises that do not help (0081, 0084). | independent | yes | [flown: offset 2.3-3.6 ms steady](MEASUREMENTS.md#2x-release-offset-guard) | shipped (kill switch) |
| Steady 2X presenter deadline | [ofxr] steady_2x_deadline | 1 | A steady 2X slot with nothing queued re-presents the last real frame (0138). Flown: its 412 transition appears in every FG start, and in the start-up stall dumps as a victim, not the trigger. | independent | yes | [r12 start-up stall 2026-12-11 (2.9.33): OFXR a victim of the lock](MEASUREMENTS.md#r12-startup-stall) | shipped (kill switch) |
| Busy pair bounded wait | [ofxr] busy_wait_us | 0 | A pair refused as busy waits up to the bound (0-2000 us) instead of passing through (0145, 0217). | independent | yes | [rig A/B 2026-12-06: 0 busy events, no verdict](MEASUREMENTS.md#w-21-ofxr-busy-refusal-fixes) | dev-only |
| Busy frame primed on private swapchains | [ofxr] reset_prime_private | 0 | A busy-refused frame becomes a prime on the private swapchains (0146). | independent | yes | [as busy_wait_us](MEASUREMENTS.md#w-21-ofxr-busy-refusal-fixes) | dev-only |
| Free cadence | [ofxr] free_cadence, max_extra_latency_ms, free_cadence_synthesis_us | 0, 0, 1000 | The application is not held to its frame's cadence; each frame gets the refreshes until its successor is ready (0160, 0212). From 0219 (r12) the planner uses the game's own frame time net of the layer's hold, display_now stays on the presenter's timeline and the lead may trim 10 ms below the planner's own (fixed, no key); offline replay +7-9 % vs the flown C arm; flown 2026-12-11: still locked at 3X. Since 0220 (r12) `free_cadence` and `free_cadence_slots` switch while the game runs. | independent | yes | [KILL 2026-12-10 (2.9.33) as built: lead +24.8 ms over the +15 limit, real frames -33 %](MEASUREMENTS.md#free-cadence-slots-a2-as-built); [0219 LOCKED 2026-12-11 (2.9.33): 3X 0.99 at 30.2 fps, as before 0219; fix 0222 on `fix/ofxr-0219-lock`, merged into r12 2026-12-11, not flown (Q6)](MEASUREMENTS.md#r12-ofxr-0219-free-cadence) | dev-only |
| Free cadence slots | [ofxr] free_cadence_slots, free_cadence_slots_eps_us, free_cadence_slots_cap_us, free_cadence_slots_tail_us | 0, 1000, 10000, 3000 | Every slot of a pair on one smooth content line under free cadence (0210, 0215). | independent (frame contract when on) | yes | [KILL 2026-12-10 (2.9.33) as built: lead +24.8 ms over the +15 limit](MEASUREMENTS.md#free-cadence-slots-a2-as-built); [0219 LOCKED 2026-12-11 (2.9.33)](MEASUREMENTS.md#r12-ofxr-0219-free-cadence) | dev-only |
| Lazy runtime swapchains, history in place, reclaim | [ofxr] lazy_runtime_swapchains, history_in_place, lazy_runtime_reclaim_ms | 1, 1, app 5000 (60000 foveated) | Runtime swapchains made only when used, history read in place (~667 MiB less), unused ones given back (0008, 0142). | independent | yes | [reclaim 864 MB at p50 60 s](MEASUREMENTS.md#w-23-reclaim-window-20-s); [0142 reclaim while idle PASS 2026-12-04: ~117 MB during loads](MEASUREMENTS.md#ofxr-lazy-reclaim-while-idle-0142) | shipped |
| Lazy evict | [ofxr] lazy_runtime_evict_ms | 0 | Evicts unused lazy runtime swapchains instead of giving them back (0180, 0213). | independent | yes | [PASS "no gross hitch" only 2026-12-08 (2.9.32)](MEASUREMENTS.md#lazy-evict-c) | dev-only: no VRAM gain measured under pressure (Q34) |
| Residency priority | [ofxr] residency_priority | 0 | High residency priority on composed and ring images (0180). | independent | yes | - | dev-only |

### Synthesis quality and foveated frame generation

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Optical flow resolution, quality, bidirectional | [ofxr] nvidia_input_scale, nvidia_preset, nvidia_bidirectional | app 50, medium, 0 | NVIDIA flow settings; scale and direction live, preset at the next launch (0066). | independent | yes | [R148 flow settings](MEASUREMENTS.md#optical-flow-resolution-quality-bidirectional) | shipped |
| Moving edges | [ofxr] nvidia_occlusion_aware | app 1 with Medium and one-way flow | Flow endpoint solved per pixel at moving edges (0030, 0057). | independent | yes | [better with Medium and one-way](MEASUREMENTS.md#occlusion-aware-level-2) | shipped |
| Generate both eyes in parallel | [ofxr] parallel_eye_synthesis | app 0 | Each eye on its own queue (0038, 0068). | independent | yes | [flown 2026-12-05 (2.9.32): 0 overlapping pairs in 11,120; cost +0.09-0.29 ms per pair; across launches (weak, Q25)](MEASUREMENTS.md#w-22-parallel-eye-synthesis-x6) | dev-only |
| Foveated frame generation | [ofxr] foveated_layers, foveated_periphery_flow_scale, foveated_uncovered_fill, warm_private_images | app 0; 100; 2 (1 with bidirectional); follows foveated | One generator per Quad Views layer; needs `dcsvr_two_layers=2` (0080-0094). | independent | yes | [stages a-d GO 2026-11-15; pair 3.76 vs 9.75 ms, 3 GB less VRAM](MEASUREMENTS.md#foveated-frame-generation) | shipped (option, off) |
| Foveated single layer | [ofxr] foveated_single_layer, foveated_single_layer_scale | 1; 100 | Composes the two layers into one image per eye before the runtime (0099-0103). | independent | yes | [built for the 2026-11-22/23 flights](MEASUREMENTS.md#foveated-frame-generation) | shipped (kill switch) |
| Foveated uncovered alpha and exact | [ofxr] foveated_uncovered_alpha, foveated_uncovered_exact | 0, 0 | Other fills for the strip uncovered after a fast eye move (0080). | independent | yes | - | dev-only |
| Generated-frame Fine-tune | [ofxr] dcs_motion_sky_occlusion, nvidia_edge_choice, dcs_motion_mask_band, dcs_motion_hud_guard | app 0 (forced 0 while the edge repair runs) | Sky occlusion, best-agreeing edge vector, vectors in the mask band, HUD guard over sky (0104, 0105, 0123, 0125). | independent (engine module motion export) | yes | [round 08: no visible gain in the cockpit](MEASUREMENTS.md#fg-low-light-variants-ofxr-0140-nvidia-low-light) | dev-only |
| Keep distant aircraft whole | [ofxr] dcs_motion_cover | app 0 | Spreads a distant aircraft's motion over its edge (0130). | independent (engine module motion export) | yes | [NO-GO as default 2026-11-26](MEASUREMENTS.md#fg-aircraft-cover-focus-mv) | dev-only |
| Sharp composition | [ofxr] sharp_composition | app 0 (profile field `frameGenSharpComposition`, no control; 1 only with foveated frame generation) | Clamped Catmull-Rom read of the two real frames in the foveated compositions instead of bilinear (0141). OFXR follows the key live. Off until the pilot's blind test. | independent | yes | [rig PASS twice 2026-12-07 (2.9.32); waits for the pilot's blind test (Q17)](MEASUREMENTS.md#sharper-fg-composition-catmull-rom-two-band) | dev-only: off until the pilot's blind test |
| Focus-view motion vectors | [ofxr] dcs_motion_focus | app 0 (profile field `frameGenFocusMotion`) | Focus area resampled from the focus views' own vectors (0127, 0128). | independent (engine module export) | yes | - | dev-only |
| Smooth mouse cursor | [ofxr] smooth_cursor, cursor_follow_mouse, cursor_templates | app 0, 0, DCS.exe folder | Finds DCS's cursor in both real frames and redraws it in between (0010, 0011, 0087-0090). | independent (DCS's Visualizer.dll cursor images, read as files) | yes | [flown: redraw 0.53-0.77 of pairs](MEASUREMENTS.md#smooth-mouse-cursor) | shipped (option, off) |
| Cockpit parallax limit | [ofxr] cockpit_parallax_limit | built in | The cockpit same-pixel rule needs the cockpit still in both frames (0034). | independent | yes | - | shipped (tuning) |

### HUD and cockpit (engine module consumers)

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Cockpit mask | [ofxr] cockpit_mask | app 1 | Keeps the cockpit still in generated frames (0031-0044, 0097, 0143). | independent (engine module export) | yes | [R65/R66 live PASS](MEASUREMENTS.md#depth-and-motion-exports-to-ofxr) | shipped |
| Cockpit depth | [ofxr] cockpit_depth | app 1 | Cockpit reprojected exactly with head motion (0035). | independent (engine module export) | yes | [R69](MEASUREMENTS.md#depth-and-motion-exports-to-ofxr) | shipped |
| DCS motion vectors | [ofxr] dcs_motion | app 1 with NVIDIA | DCS's own vectors, checked against the colours (0036). | independent (engine module export) | yes | [R70; R100 no smear](MEASUREMENTS.md#depth-and-motion-exports-to-ofxr) | shipped |
| HUD and helmet symbology layer; Sharp HUD | [ofxr] hud_symbology | app 1 with FG in VR | Symbols out before synthesis and back on generated frames (0049-0064). | independent (engine module export) | yes | [R96 exact live](MEASUREMENTS.md#sharp-hud-helmet-symbology-layer-r95-r96) | shipped |
| Helmet symbols head-locked in generated frames (GitHub #64) | [ofxr] hud_helmet_head_lock | 1 (with hud_symbology=1) | A generated frame redraws the helmet symbols turned by the head motion up to its display time, so the compositor's correction leaves them in place (0230); bench +3-3.6 us per eye. | needs hud_symbology | yes | [Q53](MEASUREMENTS.md#q53) | active on 12-17, doubling reported ([Q83](MEASUREMENTS.md#q83)) |
| Helmet symbols · Best or Faster | [ofxr] hud_helmet_pair_relative | 1 in app, absent = 0 | 0242, one extra locate per eligible 2× pair. Off omits both keys and keeps 0230. | needs hud_helmet_head_lock and matching engine | yes | [IHADSS](IHADSS.md) | Frame generation |
| Helmet symbols · Best | [ofxr] hud_helmet_whole | 1 in app, absent = 0 | 0242, full focus extraction while the helmet is active. Faster writes 0. | needs hud_helmet_head_lock and matching engine | yes | [IHADSS](IHADSS.md) | Frame generation |
| Compare helmet corrections | DCSVR_HELMET_HOTKEY | unbound | Native keyboard or joystick binding at launch. Overrides both profile keys and cycles 1 Off, 2 Faster, 4 lock off, 5 omit generated helmet, 3 Best. The panel shows n/a for unconfirmed modes. | [flight setup](IHADSS.md#flight) | yes | [Q83](MEASUREMENTS.md#q83) | developer trial |
| Right-eye VIEW probe | DCSVR_HELMET_HOTKEY | unbound | 0243. Use `marker` for a continuous cross, or prefix the binding with `probe:` for Off, Best, Off with cross. Leaves the game symbols intact. | [rig](IHADSS.md#0243-registration-probe-rig-only) | yes | rig only | developer trial |
| Visibility mask | [ofxr] visibility_mask | app 1 with FG | Uses the runtime's visibility mask (0008). | independent | yes | - | shipped |
| Frame contract reader | [ofxr] frame_contract | 0 | Tags frames with DCS content time; measure only (0190, 0215). | independent (engine module `[Contract]`) | yes | [verdict called weak](MEASUREMENTS.md#frame-contract-reader) | diagnostic |

### Diagnostics, logs and panel

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Headset panel; FPS counter; position | [overlay] position, panel_position; env `DCSVR_DIAG_HOTKEY`, `DCSVR_DIAG_OVERLAY` | app off (upper_right with FPS counter), upper_right | Panel with DLSS 5, engine, perception, cadence and warm-up lines. Its key may be a joystick button, `joy:VVVV:PPPP:B` (0227, GitHub #71: winmm joyGetPosEx on a 20 ms thread, only for bound devices; buttons 1-32); it names an optimization that turned itself off, for 10 s (0229, #73). | independent (status exports) | yes | - | shipped |
| VRAM counter | [ofxr] diag_vram | app 0 | VRAM in the panel and log. | independent | yes | - | shipped (option, off) |
| Frame generation log; Log every frame | [diagnostics] logging_enabled, max_file_mb, flush_each_event, frame_records | app 1, 256 (1024 with frame records), 0, off | Async flight log with rotation; per-frame records. | independent | yes | - | shipped |
| HUD capture | [diagnostics] hud_capture | 0 | Developer HUD capture (0053). | independent | yes | - | diagnostic |
| Join probe | [diagnostics] join_probe | 0 | Records 913/914/916 (0150). | independent | yes | - | diagnostic |
| Copy GPU timers | [diagnostics] copy_timers | 0 | GPU timestamps around every OFXR copy (0156, 0214). | independent | yes | [0.221 ms normal, 0.077 foveated](MEASUREMENTS.md#copy-gpu-timers) | diagnostic |
| VRAM registry | [diagnostics] vram_registry, vram_registry_interval_s | 0, 10 | Every runtime swapchain's bytes by category (0180, 0213). | independent | yes | - | diagnostic |
| Pose drift (GitHub #64) | [diagnostics] pose_drift | 0 | Angle between each image's submitted pose and the runtime's predicted pose at its display time, by place in the pair (real, synthetic 1, 2, repeat), with head speed, per 10 s; parser `tools\rig\pose_drift.py` (0224); never flown ([Q42](MEASUREMENTS.md#q42)). | independent | yes | - | diagnostic |
| Submission trace | [ofxr] dev_submission_trace; file `ofxr_submission_trace.flag` | 0 | One line per runtime xrEndFrame in a ring file (0093, 0216). | independent | yes | - | diagnostic |
| FG diagnosis dump | env `XRFG_DEV_FG_DIAG`, `XRFG_DEV_FG_DIAG_DIR` | off | Dumps the composition's per-pixel decisions (0129). | independent | yes | - | diagnostic |
| Upstream keys | [ofxr] vulkan_bridge, control_event, frame_generation | upstream | Upstream's own. | independent | yes | - | shipped (upstream) |

---

## Cheeky: DLSS 5 and Foveated SR

`CheekyFoveatedDLSS.ini`, built from upstream Cheeky by `scripts/patch-cheeky.py` with `patches/cheeky`. The layer finds no
DCS code; the Quad Views focus adapter recognises DCS's DLSS features by their parameters through NGX.

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Use DLSS 5 | [CheekyFoveatedDLSS] NrEnabled, D3D11D3D12Transport, D3D12LowerHook; env `DCSVR_NR_HOTKEY` | app 0, 0, 1 | NVIDIA neural rendering on the focus area (with Quad Views) or the stereo view; in-game key toggles it without saving. | independent | yes | [DLSS 5 cost indication 2026-12-07](MEASUREMENTS.md#dlss-5-cost) | shipped (option, off) |
| DLSS 5 area; edge fade; round focus | [CheekyFoveatedDLSS] NrFoveated, NrUseSrFoveation, NrWidth, NrHeight, NrRoundness, NrTransitionWidth | app from the profile (100 % area, fade on) | Central NR region, its edge fade (up to 0.45) and shape. | independent | yes | - | shipped |
| Process at render resolution; working scale; intensity; style | [CheekyFoveatedDLSS] NrProcessingOrder, NrWorkingScale, NrIntensity, NrStyle | app 1, 0.75, 1, Standard | NR before upscaling (in place), its internal scale, blend and model style. | independent | yes | [stereo nr_in_place GO 2026-12-09](MEASUREMENTS.md#stereo-dlss-5-nr-in-place-m2) | shipped |
| Advanced image controls | [CheekyFoveatedDLSS] NrLocalToneStrength, NrLocalStructureStrength, NrSkinStructureStrength, NrAutomaticMask, NrUiCorrection, NrColorStrength, NrHdrTransferStrength, NrPaperWhiteScale | app 1, 1, 1, 0, 0, 1, 1, 1 | DLSS 5 model tuning. | independent | yes | - | shipped |
| Match brightness | [CheekyFoveatedDLSS] NrBrightnessMatch | app 0 | Per-frame gain evens the focus DLSS 5 area with the periphery. | independent | yes | [offline PASS; live disc fainter, not gone 2026-11-23](MEASUREMENTS.md#dlss-5-match-brightness) | shipped (option, off) |
| Depth convention; motion scale | [CheekyFoveatedDLSS] NrDepthConvention, NrMotionScaleXMultiplier, NrMotionScaleYMultiplier | app Game, 1, 1 | Overrides the depth and motion inputs. | independent | yes | - | dev-only |
| Use Foveated Super Resolution | [CheekyFoveatedDLSS] Enabled, PeripheralDlaa, PeripheralDlaaScale, PeripheralDlaaPreset, CenterPreset, Width, Height, CenterMode, AutoStereoAlignment, EyeCalibrationContinuous, GazeSmoothingMs, GazeHoldMs, TransitionWidth | app 0; periphery 0.75, preset E; focus 0.57 x 0.34 | Full DLSS in the focus, lighter outside (stereo, Quad Views off). | independent | yes | [periphery 0.75 KEEP 2026-12-10 (2.9.33)](MEASUREMENTS.md#foveated-sr-periphery-0-75) | shipped (option, off) |
| Quad Views focus adapter | env `DCSVR_QUAD_FOCUS`; profile field `quadFocusAdapter` | on whenever DLSS 5 runs with the bundled Quad Views | Classifies DCS's focus-view DLSS features by the four-view layout and runs DLSS 5 on them; no calibration, deferred DX11 feature, bilinear hold. | independent (DCS's DLSS feature pattern through NGX) | yes | [flown since 0.6.x](MEASUREMENTS.md#quad-views-focus-adapter) | shipped |
| Transport worker | [CheekyFoveatedDLSS] DcsTransportWorker | app 1 with DLSS 5 (profile field `neuralTransportWorker`, no control; r12; warm-start gate since 2026-12-11 after the start-up stall) | Private D3D12 work (NGX SR/NR) on a Cheeky worker thread, not DCS's render thread. | independent | yes | [GO + PILOT CHECK 2026-12-09 (2.9.32): FI -0.35 ms, RT -0.67 ms; 2.9.33: headroom only (cum_ramp, REPORT); warm-start gate PASS 2026-12-11, 4 of 4 starts waited 0; 2.9.33 gain queued (Q13)](MEASUREMENTS.md#a1-cheeky-transport-worker) | shipped |
| Feature reuse across mission loads | [CheekyFoveatedDLSS] DcsReuseFeatures; env `DCSVR_REUSE_UNCLAIMED_MS` | 0 | Parks idle views' private SR/NR features and reuses them at the next load. | independent | yes | [NOT RESOLVED 2026-12-07 (2.9.32): first-frame exactness unproven](MEASUREMENTS.md#cheeky-feature-reuse) | dev-only: exactness unproven (Q33) |
| NR warm-up | env `DCSVR_NR_WARMUP_MS` | 2 s | DLSS 5 starts 2 s after the private device proves itself at mission load. | independent | yes | - | shipped |
| Plumbing kept on (no key) | none | always | NR failure latch, single codec load, live INI reload, CEF children skipped, log rotation, game exposure on the transport, hook scan on module load only, one NR fence per queue, status block, feature ledger, NGX Shutdown1 fix, trace ring. | independent | yes | - | shipped |

---

## Quad Views (settings.cfg)

Bundled Quad Views (`patches/quadviews`, section `[exe:DCS]`), used only with Quad Views provider "Bundled" and no custom
layer folder. The layer finds no DCS code; Far depth reads the engine module's depth export.

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Center and peripheral resolution; focus size and offsets | [exe:DCS] focus_multiplier, peripheral_multiplier, horizontal_fixed_section, vertical_fixed_section, horizontal_focus_section, vertical_focus_section, vertical_fixed_offset, vertical_focus_offset, horizontal_fixed_offset | app from Pimax Play or Custom (1.125, 0.19, 0.57 x 0.34, offsets 0) | Focus and periphery resolution and size; offsets written only when not 0. | independent | yes | - | shipped |
| Focus movement | [exe:DCS] force_no_eye_tracking | app 0 (eye tracked) | Eye tracked or fixed centre. | independent | yes | - | shipped |
| Stereo output multiplier | [exe:DCS] stereo_output_multiplier | app 1 | Composited stereo image at runtime size (0002). | independent | yes | - | shipped |
| Round focus area; edge blending; sharpening | [exe:DCS] focus_view_shape, smoothen_focus_view_edges, sharpen_focus_view, dcsvr_sharpen_taper | app 2 (round), 0.2, 0.7, 1 | Focus shape, edge width, CAS focus sharpening and its taper (0004, 0007, 0010). | independent | yes | - | shipped |
| Periphery contrast | [exe:DCS] dcsvr_periphery_sharpen | app 0.3 | CAS on the periphery before enlargement (0011). | independent | yes | - | shipped |
| Periphery stability | [exe:DCS] dcsvr_temporal, dcsvr_temporal_tau_ms, dcsvr_temporal_ramp_deg, dcsvr_temporal_clip, dcsvr_temporal_debug, dcsvr_temporal_saccade_reset | app 0; strength 0.5 | Temporal low-pass on the periphery against shimmer (0012, 0035). | independent | yes | - | shipped (option, off) |
| Anticipate fast eye movements; end of a glance | [exe:DCS] dcsvr_saccade_widening, dcsvr_saccade_speed, dcsvr_saccade_lead_ms, dcsvr_saccade_max_extend, dcsvr_saccade_hold_ms, dcsvr_saccade_tail, dcsvr_saccade_end_speed | app 1 with eye tracking | Focus reaches ahead during saccades and until the eye settles (0009, 0018, 0026). | independent | yes | - | shipped |
| Stabilize focus at rest; smooth return; smooth small moves | [exe:DCS] dcsvr_gaze_deadzone, dcsvr_lost_ease_ms, dcsvr_gaze_glide_ms | app 0.5, 150, 40 | Gaze jitter filter, ease to centre when tracking is lost, glide of small moves (0018, 0035). | independent | yes | - | shipped |
| Soft focus edge | [exe:DCS] dcsvr_edge_match | app 0 (0.6 when on) | Focus detail tapers to periphery resolution in the band (0019, 0021, 0028). | independent | yes | - | shipped (option, off) |
| Focus fade-in; match brightness and colour at the edge | [exe:DCS] dcsvr_focus_fade_in, dcsvr_band_match, dcsvr_band_match_color, dcsvr_band_stats | app 2, 1, 0; stats not written | Newly covered focus ramps in; per-eye gain evens the band (two layers) (0036, 0037). | independent | yes | - | shipped |
| Two layers for foveated frame generation | [exe:DCS] dcsvr_two_layers, dcsvr_two_layers_alpha, dcsvr_two_layers_opaque_ramp | app 2 and 3 with foveated FG, else 0; ramp not written | Periphery and focus as two projection layers, opaque focus with a composed edge (0017-0034). | independent | yes | [flicker flights 2026-11-22/23 led to OFXR 0099](MEASUREMENTS.md#foveated-frame-generation) | shipped |
| Far depth | [exe:DCS] dcsvr_far_depth, dcsvr_far_depth_preset, dcsvr_far_depth_toggle | app 0; default; Alt+Shift+F8 | Depth-selective disparity warp of distant scenery from the engine's depth (0015-0041). | independent (engine module export) | yes | [GitHub #53 MSAA notice](MEASUREMENTS.md#trim2-far-depth-a2slots-block-3-0700-1003) | shipped (option, off) |
| Far depth tuning (not written) | [exe:DCS] dcsvr_far_depth_allow_unmasked, dcsvr_far_depth_coverage, dcsvr_far_depth_coverage_dump, dcsvr_far_depth_coverage_sample, dcsvr_far_depth_debug, dcsvr_far_depth_debug_scale, dcsvr_far_depth_drift_per_s, dcsvr_far_depth_fade_end_m, dcsvr_far_depth_fade_start_m, dcsvr_far_depth_gamma, dcsvr_far_depth_gating, dcsvr_far_depth_hold_frames, dcsvr_far_depth_inner_deg, dcsvr_far_depth_max_arcmin, dcsvr_far_depth_mode, dcsvr_far_depth_outer_deg, dcsvr_far_depth_saccade_step, dcsvr_far_depth_world_ipd, dcsvr_far_depth_z0_m | layer defaults (preset) | The warp curve, gating and debug views. | independent | yes | - | dev-only |
| Turbo mode | [exe:DCS] turbo_mode | app 0 (always 0 with FG) | Upstream turbo. | independent | yes | [pose mismatch, old frames](MEASUREMENTS.md#turbo-mode) | shipped (option, off; kept: user-reported smoother without FG, #66; pose mismatch measured, see verdict) |
| Plumbing kept on (no key) | none | always | Per-process settings, direct source views, composition early out, cached views, sharpening only where shown, non-finite gaze guard, gaze export, live settings, submission log, session-end release, wide paths, eye tracker robustness. | independent | yes | [early-out + CAS tile skip: 0.01-0.03 ms GPU](MEASUREMENTS.md#quad-views-composition-early-out-cas-tile-skip) | shipped |

---

## Pupil shift layer (PupilShift.ini)

The pupil shift OpenXR layer (`native/pupil_shift`) carries Pupil shift, Depth boost, the head pose publisher and the
NVIDIA DRS preset filter. It finds no DCS code: OpenXR, Quad Views' gaze export, Pimax PVR, nvapi64's export table.

| Lever (UI name) | Keys | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Pupil shift; key | [PupilShift] Enabled, Toggle | app 0; Ctrl+Shift+F10 | Shifts the eye point with the gaze to steady the cockpit. | independent | yes | - | shipped (option, off) |
| Eye rotation radius; lens image distance | [PupilShift] EyeRadiusMm, VirtualImageM, MaxGazeDeg | app 10.5 mm, 1.5 m, 35 | Eye geometry. | independent | yes | - | shipped |
| Eye distance (manual or DCS custom IPD) | [PupilShift] Ipd | app 0 (the headset's) | The layer applies the eye distance itself. | independent | yes | - | shipped |
| Simulated gaze | [PupilShift] SimulateGaze, SimulateGazeXDeg, SimulateGazeYDeg | app 0 | A fixed gaze instead of the eye tracker (tests). | independent | yes | - | diagnostic |
| Gaze routing | [PupilShift] PublishGaze, QuadViewsFixedFocus, OpenXrEyeGaze | written only when needed | Gaze for eye-focus blur and G vision; own gaze under a fixed Quad Views focus; no gaze when only presets or head pose run. | independent | yes | - | shipped |
| Depth boost; key; mode; strength; distances | [DepthBoost] Enabled, Toggle, Mode, MaxScale, FarStartM, FarFullM, NearM, MinAglM | app 0; Alt+Shift+F10; realistic; 1.25; 150 m, 400 m; 1.5 m; 0 | Raises the render eye distance while the eyes fixate far. | independent (engine module depth export) | yes | - | shipped (option, off) |
| Depth boost rates and transition | [DepthBoost] UpMmPerS, DownMmPerS, SaccadeStepMm, RecoverMs, HoldMs, Transition, TransitionToggle, PredictMinDeg, PredictMaxStepMm, PredictDisparityDeg, PredictLeadFrames, PredictPollHz | app 5, 40, 4, 800, 500, gradual, 0:0, 8, 12, 0.4, 0.5, 500 | How fast the scale moves; predictive landing during saccades. | independent | yes | - | shipped |
| NVIDIA DRS preset filter | [DlssPreset] IgnoreDriverPreset | app 1 with per-view DLSS presets or DLSS improvements | Hides the driver profile's forced DLSS preset from DLSS inside DCS (read-only, one nvapi64 export redirected). | independent | yes | - | shipped |
| Head pose publisher | [HeadPose] Publish | app 1 with late head tracking | Publishes the head pose (`Local\DcsVrHeadPose_v1`) for 3D audio. | independent | yes | - | shipped |

---

## App-only features

Done by DCS Control itself, or written to DCS's `options.lua` / `autoexec.cfg`; no component ini key. Profile fields are
in `src/DcsVr.Core/Models.cs`.

| Feature (UI name) | Profile field | Default | What it does | Finds DCS | 2.9.33 | Verdict | Status |
|---|---|---|---|---|---|---|---|
| Headset route | runtime, desktop | Pimax, false | Pimax, Sboys, Quest 3 VD or Optimizations only. | independent | yes | - | shipped |
| Engine Optimizations | engineOptimizations | off | Installs the engine module for every DCS launch (Perception-only when off and a perception feature needs it). | independent | yes | - | shipped |
| Individual engine optimizations | engineGBufferRecorder, engineModelAllocator, engineShaderTimeCache, engineTaskQueueClock, boostPrefetch, engineShadowRecorder, engineShadowInstancing, engineCostWeights, enginePartitionBoost, engineTextureDedupe, engineEffectBufferSkip, enginePlainCounter, engineFrameHeap, engineStateFilter, engineBeeps | on (prefetch Skip) | Each drives the engine keys in its row above. | - | - | - | shipped |
| GPU savings | engineShadowCache, engineWaterSkip, engineFastShaderPaths, engineBillboardSpread, engineBillboardPack, engineTreeCull, engineAsubGpuGrid, engineIdleEffectSkip | off, off, on, on, on, off, on, on | Each drives the engine keys in its row above. | - | - | - | shipped |
| Engine developer options | engineDevMode, engineDevPayloadPath, engineDevIniPath, engineDiagnosticHooks, engineTimerRefreshUs, engineRecordersEmulatedLists, engineShaderCachePrewarm, engineShaderCompileWorkers, engineThreeViews | off, null, null, off, 1000, auto, on, 0, off | Developer mode writes every module constant (`DcsQvCullConstantTable`); three views is parked and no longer written. | - | - | - | dev-only |
| CPU optimizations | engineCpuOptInflate, engineCpuOptTerrain, engineCpuOptGroundRoutes, engineCpuOptLowPowerPacer, engineCpuOptSoundCull | off | Drive the dcs-cpu-opt keys above. | - | - | - | shipped |
| Project notices on Home; DCS build line | app settings (not the profile): notices, dismissedNotices | on, none | Reads the signed feed `docs/notices/notices.json` (+ `.sig`, release key) from `main` at start and every 6 hours with a plain GET; shows matching notices as Home cards (closable unless important; closed ids kept in dismissedNotices) and a line naming the DCS build from the logs and whether it was checked (`verifiedDcsBuilds`). Off stops the fetch. Feed signed with `scripts/sign-notices.ps1` (r12, `feat/notices-banner`). | independent (DCS build read from dcs.log and the module logs) | yes | - | shipped |
| CPU Boost | cpuBoost, boostDcsPriority, boostMoveVrRuntime, boostMoveBackgroundApps, boostBackgroundApps, boostElevated | off, AboveNormal, on, on, browser/chat list, off | DCS priority and affinity at launch, services and background apps moved off DCS's cores; undone at exit. | independent | yes | - | shipped |
| Free VRAM before flight | freeVram, freeVramApps, freeVramReopen, freeVramForce | off, list, on, off | Closes listed programs at launch and reopens them after DCS exits. | independent | yes | [rig flights run with it off](MEASUREMENTS.md#free-vram-before-flight-freevram) | shipped |
| Pause the desktop Tobii eye tracker | pauseTobiiDesktop | off | Pauses Tobii services during a Pimax Crystal flight (admin). | independent | yes | - | shipped |
| Smaller VR mirror window | smallDcsWindow | off | 1280x720 desktop mirror window (options.lua). | independent | yes | - | shipped |
| Switch monitor mode during flight | lowerMonitor, flightDisplayWidth, flightDisplayHeight, flightDisplayRefresh | off, 1920x1080 @ 60 | Changes the monitor mode while DCS runs. | independent | yes | - | shipped |
| Frame limit; custom limit | fpsLimit, renderedFpsCap | Keep, 45 | DCS frame cap (options.lua / autoexec.cfg). | independent | yes | - | shipped |
| Headset refresh | refreshFromHeadset, headsetRefreshHz | on, 90 Hz | Refresh source for pacing. | independent | yes | - | shipped |
| Disable desktop VSync | disableDcsVSync | off | `graphics.sync=false` in options.lua. | independent | yes | - | shipped |
| Eye distance | eyeDistance, eyeDistanceMm | Headset, 64 mm | The headset's own, DCS custom IPD (options.lua) or manual (pupil shift layer). | independent | yes | - | shipped |
| Quad Views provider; alternative layer | quadViews, quadViewsLayerDirectory, foveaSource | PimaxNative, null, PimaxPlay | Off, bundled or Pimax native; focus values from Pimax Play or Custom. | independent | yes | - | shipped |
| DLSS 5 runtime file; keep dxgi.dll | neuralRuntimePath, keepOtherDxgi | saved verified copy, on | The DLSS 5 runtime; keeps ReShade or another dxgi.dll working. | independent | yes | - | shipped |
| Keys | diagnosticOverlayKey, frameGenModeKey, engineToggleKey, neuralToggleKey, pupilShiftToggleKey, depthBoostToggleKey, farDepthToggleKey, colorModeKey, audioToggleKey, headsetPanel, diagnosticOverlayAtStart, diagnosticVram, headsetPanelPosition | see each component | In-flight keys and the headset panel. | independent | yes | - | shipped |
| DCS and headset paths | dcs, options, keepDcsLauncher, keepVectorXrHeadRotation, layersOffForDcs, runtimeManifestPath | detected, off, off, empty, null | DCS.exe, options.lua, launcher, VectorXR Pivot, other programs' OpenXR layers turned off for DCS, OpenXR runtime override. | independent | yes | [VectorXR Pivot PASS 2026-12-05 (rig)](MEASUREMENTS.md#vectorxr-pivot-compatibility) | shipped |
| Hidden profile fields | developerOptions, frameGenPipelinedDeepHold, frameGenLeaderLeadFixed, frameGenHelmetSymbologyOff, frameGenFocusMotion, quadFocusAdapter, diagnosticReloadFrameTimes, fgFocusMotionVectors, fgPerPixelDepth, binauralExcludeContexts | false (quadFocusAdapter set by profile validation when DLSS 5 runs with the bundled Quad Views) | No control; set by presets or by hand. `ForPilots()` resets developer items unless developerOptions. | - | - | - | dev-only |
| Presets, import, export | preset store | "Pimax original configuration" | Named copies of the settings; import strips developer options and paths, and the paths DCS loads code from (OpenXR runtime file, DLSS 5 runtime file, alternative Quad Views provider, developer payload) unless the current profile has the same one. | independent | yes | - | shipped |
| Updates, rollback, Back to stock DCS | AppSettings.CheckForUpdates | on | Signed updates (ECDSA P-256), previous-version rollback, restore of every original file. | independent | yes | - | shipped |
| Checks, diagnostic package, Configured vs ran | none | - | PC checks, anonymised log package, profile against the last start's logs. | independent | yes | - | shipped |
| Live mode | none | on while DCS runs a launch-ready profile | Writes live settings to each component's file within a second. OFXR: the flow keys, the panel keys, the generated-frame quality options and, from GitHub #68, the generated-frame mode (Auto, 2X, 3X: `triple_frame_gen`, `adaptive_frame_gen`); a fixed mode written live keeps `adaptive_cadence` and `cadence_preference` as OFXR started with them. | independent | yes | [R143 PASS](MEASUREMENTS.md#live-mode-live-reload); [FG mode PASS 2026-12-12 (2.9.33)](MEASUREMENTS.md#fg-mode-live-switch) | shipped |

---

## Removed

Removed features whose keys a reader still recognises and ignores. Nothing here does anything.

| Lever | Keys | Removed | What it was | Status |
|---|---|---|---|---|
| Focus broadcast (R53, R38 rank 2) | [D3D] FocusBroadcast, FocusBroadcastArchive, FocusBroadcastKinds, FocusBroadcastRelearnFrames, FocusBroadcastStartDelay, FocusBroadcastTestsPerFrame; [Suite] FocusGeomProbe, FocusBcastProbe, FocusBcastTiming, FocusBcastVerify, FocusVsCensus, FocusVsArchive | [R107 (NO-GO 2026-10-17: early-Z lost)](MEASUREMENTS.md#fastgs-tree-broadcast-r53) | Tree draws broadcast to both views. Logged when non-zero. | dead |
| Peripheral instance filter (R38 rank 1) | [D3D] PeriphInstFilter, PeriphInstCoreMargin, PeriphInstCoreEdge, PeriphInstCoreShape; [Suite] PeriphInstTiming, PeriphInstVerify | R107 | Periphery instances filtered by the focus core. | dead |
| Colour grading R40 | [Color] SrgbMatch, BlackFloor, Contrast, Saturation, OutputGamma | R107 (replaced by `[Color] Mode`) | The first colour grading keys. | dead |
| Closed GPU probes R26-R29 | [Suite] GpuSplit, GpuSplitFrames, LodProbe, GpuDedup, GpuDedupWarm, GpuDedupHashCap, GpuDedupSnap, UavOverlap | R107 | GPU gap and dedup probes. | dead |
| Cockpit mask overlay (R74b) | [Perception] CockpitMaskOverlay | R107 (value 128 stays reserved) | An overlay bit in the mask. | dead |
| Signature scan switch | [General] SigScan | removed in r12 (S6): `reloc.h`, `hook_sigs.h` and the scan are deleted | A retired key (the module's kRetiredKeys); the app no longer writes it, developer mode included. | dead |
| Focus twin (R123, R125) | [Model] FocusTwin, FocusTwinInstancer; [Suite] FocusTwinAuditEvery, FocusTwinChunk, FocusTwinEarlyStop, FocusTwinIsland, FocusTwinPatches, FocusTwinPredTol, FocusTwinShadow, FocusTwinTapBaseline, FocusTwinTrust, FocusTwinVerify | retired in r12 (S7): never installs, in any build; [shelved 2026-11-11 (2.9.31): never engages, tee 0.85 ms/frame](MEASUREMENTS.md#focustwin) | Focus views reused the periphery's terrain and instancer items. Compiled only in the research build; its edterrainGraphics41 / Visualizer places were fixed RVAs of 2.9.30-2.9.32 and were not ported (shelved, no gain even if fixed). The keys are still read; TryInstall logs "retired" and refuses. | dead |
| Late-frame skip | [ofxr] late_frame_skip | off since 0009 | Skipped a late first synthetic in 3X; kept alive by its tests. | dead |
| Fast composition | [ofxr] fast_composition | [0057 (OFF 2026-10-19: +0.7 ms RT for -0.04 GPU)](MEASUREMENTS.md#fast-composition) | Still-tile composition path. Old key ignored. | dead |
| Content time fraction; slot content time | [ofxr] content_time_fraction, slot_content_time | [0057](MEASUREMENTS.md#content-time-fraction-slot-content-time) | Synthetics placed by content time. | dead |
| Occlusion-aware levels 2 and 3 | [ofxr] nvidia_occlusion_aware values 2, 3 | [0057](MEASUREMENTS.md#occlusion-aware-level-2) | Worse on a still canopy over a moving world. | dead |
| Occlusion fill | [ofxr] dcs_motion_occlusion_fill | before 0.7.1 | Fill around moving aircraft; worse by day. | dead |
| Defer until submitted | [ofxr] defer_until_submitted (`patches/ofxr`) | replaced by the fork | For the retired upstream 0.2.1 build. | dead |
| Free unused DLSS memory (UI) | [DLSS] ReleaseIdleSets (no longer written) | [0.7](MEASUREMENTS.md#free-unused-dlss-memory) | The UI option; the key stays as a developer lever above. | dead (UI) |

---

## Not in the integration branch

Levers that exist only on branches or archive tags (`archive/<date>/...`, closed work) not merged into `r12/integ`.
Details and what to do with each: [PARKED.md](PARKED.md).

| Lever | Keys | Branch | State |
|---|---|---|---|
| Prefilter from notes (W-11 N1) | [D3D] BillboardPrefilterNotes | tag `archive/2026-12-13/perf-w11-prefilter-notes` | [Closed 2026-12-12 (Q21): built and flown, nothing to remove (no-note draws 0.0 per frame on heavy); archived 2026-12-13.](MEASUREMENTS.md#w-11-prefilter-from-notes-one-way-n1) |
| Context-lock wait probe (b.1 step 1) | [D3D] CtxLockWait | tag `archive/2026-12-13/perf-ctx-lock-measure` | [Closed 2026-12-12 (Q20): built and flown with FG on; d3d11's multithread protection stays off on DCS's context (OFXR's D3D11 bridge has no interop), so there is no lock wait to remove; archived 2026-12-13.](MEASUREMENTS.md#w-2-biased-d3d11-context-lock-b-1-l1-lock-cost-u) |
| VRAM census and texture GC | [Dev] VramCensus, VramCensusEverySec, VramCensusAtFlySec, VramCensusNow, TexturesGcAtFlySec, TexturesGcNow | `perf/f9-vram-keys` | [Measure only; locked to 2.9.32; needs a 2.9.33 port (Q34).](MEASUREMENTS.md#w-24-no-exact-vram-lever) |
| Terrain shadow recorder | [TerrainRec] Observe, Replay, Verify, VerifySec, Alternate, Block, LogSec; [TerrainCensus] On, Every, Block, Sec | tag `archive/2026-12-13/claude-perf-terrain-recorder-696cbf` | [Reopened (weak NO-GO); needs a 2.9.33 port.](MEASUREMENTS.md#w-3-terrain-shadow-recorder-trec) |
| Left/right periphery pairing | [Views] LrPeriphery, LrPair, LrPairPasses, LrPairModels, LrPairTerrain | tag `archive/2026-12-13/lrp-integ` | [Pairing NO-GO after S9; objects-only ceiling never flown.](MEASUREMENTS.md#left-right-periphery-in-one-pass-real-pairing) LrPairTerrain is closed by the zone-check rule. |
| Render-thread measure v2: quadtree walk | [RtMeasure] QuadtreeWalk v2 | `diag/rt-measure` | Never merged (zone-check rule: it times the terrain visitor). r11 removed v1 too. Profile Payload and the LightDiag buckets of the same commit are in r12/integ (rows above). |
| Edge repair flat mode | [DLSS] EdgeRepairFlatMode | tag `archive/2026-12-05/dlss-day-artifact` | Discarded: no live gain, two textures per view. |
| DLSS history fix | [DLSS] HistoryFix | tag `archive/2026-12-05/exp-dlss-exposure` | Offline verdict: not worth shipping. |
| DLSS parts cost instrument | [DLSS] PartsCost, PartsCostBlock, PartsCostLogSec | tags `archive/2026-12-05/exp-edgerepair-lists`, `archive/2026-12-05/archive-wip-dlss-parts` | [Instrument only; its readings are a REPORT.](MEASUREMENTS.md#dlss-parts-cost) |
| Instanced draw census | [D3D] InstancedCensusSec, InstancedCensusRun | tag `archive/2026-12-05/archive-wip-vbspread` | Instrument only (saved worktree state); the spread and Pack it measured are in r12. |
| Thread busy log | [Log] ThreadBusy | tag `archive/2026-12-05/archive-wip-ground` | Instrument only (saved worktree state of the ground-levers research). |
| Three views retest instruments | [Views] ThreeViewsBlock, ThreeViewsForce, ThreeViewsKeyBlind, ThreeViewsMonitorSec, ThreeViewsVoteOnKey, ThreeViewsVoteOffKey; [Log] ArchiveSessions | tag `archive/2026-12-05/archive-wip-threeviews` | [Three views is closed by the pilot (2026-12-03); archive only.](MEASUREMENTS.md#three-views) |
