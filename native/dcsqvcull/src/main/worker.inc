// Q7 (2026-12-14, 2026-12-16): LoadConfig(true) calls this before its Apply chain (~0.1 s after payload start; the chain
// and ChainFastAtStart end ~1.4 s after it, after a start-up mission's load has begun): [D3D] BillboardPinAtCreation's
// NVAPI bind and CreateBuffer hook (vb_pin.h AtStart), as early as it can be (a mission given at DCS's start loads already). Not in PerceptionOnly or
// under the kill switch (as its Tick).
// World frames as vb_pin.h counts them: Quad Views' own, else (stereo, a monitor: g_quadFrame never moves there, so a bind
// after a load began was never made) every world frame of the governor.
uint64_t WorldFrames() {
  const uint64_t q = g_quadFrame.load();
  return q ? q : perfgov::g_frames.load();
}
void VbPinAtStart() {
  if (g_perceptionOnly.load() || g_engineOff.load()) return;
  if (g_cfg.terrainTilesWatch) clipwatch::Tick(true, g_cfg.submitThread != 0, WorldFrames() == 0);
  vbpin::AtStart(g_cfg.billboardPinAtCreation, WorldFrames(), g_cfg.submitThread != 0);
}

// Worker start, after LoadConfig(true): [D3D] ChainFast's creation hook and the self tests' private device.
// R115 P6b: both only with the engine kill switch off (the device was created and held for the session
// even with the engine off). Not released if the kill switch turns on later: TestPending / PrepareClear
// re-acquire it lazily on the worker, so a release there would need their gating too.
void ChainFastAtStart() {
  if (g_perceptionOnly.load() || g_engineOff.load()) return;
  // R34 [D3D] ChainFast: the creation hook goes in first, before DCS loads the mission's terrain kernels.
  if (g_cfg.chainFast) chainfast::Apply(g_cfg.chainFast);
  // R90 F4: the self tests' private device now, not when the first kernel turns up mid-flight.
  if (g_cfg.chainFast || g_cfg.shaderFast) chainfast::AcquirePrivate();
  // 0.7 early shaders: the census's shader creation record, only when its key is set at payload start (dev ini).
  eshd::AtStart(g_cfg.suiteEarlyShaderCensus);
  // f7 [Diag] ShaderCatalog (measure only, default 0): every shader DCS creates from now on, written once.
  shcat::AtStart(g_cfg.diagShaderCatalog, g_cfg.diagShaderCatalogDir, g_dir);
  // Stereo terrain, timing only ([D3D] StereoTerrainArm, dev ini only, default 0): the terrain shaders' bytes as DCS creates them.
  if (g_cfg.stereoTerrainArm) Log("stereo terrain: armed at payload start: shader creation record %s", spst::Arm() ? "in" : "NOT installed (it cannot run)");
  // GPU map ([GapDev] Enable, dev ini only, default 0): the same creation record, for classes.csv's shader ids.
  if (g_cfg.gapDev && !eshd::g_createHooked.load())
    Log("gap: [GapDev] Enable=1 at payload start: shader creation record %s",
        eshd::InstallCreateRecord() ? "in (classes.csv gets shader ids)" : "NOT installed (classes.csv without shader ids)");
  // [D3D] ComputeCull=2 / 3 (compute_cull_lever.h): the terrain's shaders are known only when DCS makes them after this.
  if (g_cfg.computeCull >= 2) Log("compute cull: shader record %s", ccull::RecordShaders() ? "in since payload start" : "NOT installed (the lever will stand aside)");
}

// [D3D] EarlyShaders as applied: the kill switch over the configured (or, while a bench runs, the held) mask.
// engineOff: the kill switch, or [D3D] SmallExactOff (the small exact levers' A/B holds both of its bits off).
inline uint32_t EarlyShadersMask(bool engineOff, uint32_t configured) { return engineOff ? 0u : configured; }

// DCS's D3D11 device with the engine on. Shadow instancing or the split filter finds it on the way; with both off, or
// neither having it after kDeviceWaitTicks seconds of flight (a part that did not install on this DCS), it is learnt from
// DCS's own draw as in PerceptionOnly, so that fixation depth, the colours, the symbols and the other levers do not
// depend on those two. Worker, once a second; nothing once the device is known.
constexpr int kDeviceWaitTicks = 10;
void TickDcsDevice() {
  if (shadowinst::g_device || sfilt::g_ctx.load()) return;
  static int waited = 0;
  static uint64_t lastFrames = 0;
  const uint64_t frames = perfgov::g_frames.load();
  if (frames != lastFrames) ++waited;
  lastFrames = frames;
  if ((g_cfg.shadowInst || g_cfg.splitFilter) && !g_engineOff.load() && waited < kDeviceWaitTicks) return;
  if (pdev::Install() && shadowinst::AdoptDevice(pdev::Device()))
    Log("device: DCS's D3D11 device taken from its own draw (shadow instancing and the split filter are off or have not "
        "found it)");
}

// [Views] LampLight and SunGlare (view_fix.h): what the picture looks like, not an optimization, so as [Color] in both modes and not under
// the engine kill switch. FarGroundShade needs the engine's SSAO build: an engine part. Held while a benchmark runs. Before
// TickEngineParts, whose early shaders tick puts the pass callback in; with PerceptionOnly that tick is here, all its own parts off.
void TickViewFixes() {
  static uint32_t cfg = 0;
  const bool po = g_perceptionOnly.load();
  if (!g_benchRunningFlag.load()) cfg = (g_cfg.lampLight ? vfix::kLamps : 0) | (g_cfg.farGroundShade ? vfix::kShade : 0) | (g_cfg.sunGlare ? vfix::kGlare : 0);
  vfix::Tick(cfg & ~(po || g_engineOff.load() ? static_cast<uint32_t>(vfix::kShade) : 0u));
  if (po && (eshd::g_installed.load() || vfix::Wanted())) eshd::Tick(0, 0, g_dir);
}

// The worker's once-a-second engine applies (kill switch, retries until DCS's modules are there; not in PerceptionOnly).
// A function of its own so the offline invariant tests (test/invariants_test.h) can run it with the kill switch on.
void TickEngineParts() {
  // Frame heap and pacer: an install that found a module not loaded yet left the state at 0 ("not yet"): retried.
  if (g_frameHeapOn.load() && frameheap::g_state.load() == 0 && !g_benchRunningFlag.load()) ApplyFrameHeap();
  if (g_pacerLowPowerOn.load() && pacer::g_state.load() == 0 && !g_benchRunningFlag.load()) ApplyPacer();
  if (g_shadowTexSkipOn.load() && (shadowtex::g_state.load() == 0 || shadowinst::g_state.load() == 0) &&
      !g_benchRunningFlag.load())
    ApplyShadowTexSkip();
  if (g_cfg.bigPages && !g_engineOff.load() && bigpages::g_state.load() == 0 && allocslab::g_state.load() >= 0 &&
      !g_benchRunningFlag.load())
    ApplyBigPages(true);
  else if ((!g_cfg.bigPages || g_engineOff.load()) && bigpages::g_state.load() == 0 &&
           !bigpages::g_undoDone.load() && !g_benchRunningFlag.load())
    bigpages::UndoLeftover();  // R63: retried until NGModel / the reset hook is there
  if (g_cfg.shadowInst && !g_engineOff.load() && shadowinst::g_state.load() == 0) ApplyShadowInst();
  if (g_cfg.shadowBatch && g_cfg.shadowInst && !g_engineOff.load() && shadowbatch::g_state.load() == 0 &&
      !g_benchRunningFlag.load())
    ApplyShadowBatch();
  if (g_cfg.gbufferBatch && g_cfg.shadowInst && !g_engineOff.load() && gbbatch::g_state.load() == 0 &&
      !g_benchRunningFlag.load())
    ApplyGBufferBatch();
  if (g_cfg.shadowRecorder && !g_engineOff.load() && shrec::g_state.load() == 0 && !g_benchRunningFlag.load())
    ApplyShadowRecorder();
  if (g_cfg.gbufferRecorder && !g_engineOff.load() && gbrec::g_state.load() == 0 && !g_benchRunningFlag.load())
    ApplyGBufferRecorder();
  if (g_cfg.passFlush && !g_engineOff.load() && !pflush::Ready() && !g_benchRunningFlag.load()) ApplyPassFlush();
  if (!g_benchRunningFlag.load()) plod::Apply(g_engineOff.load() ? 0 : g_cfg.peripheralLodScale);
  if (!g_benchRunningFlag.load() && (g_cfg.cascadeCache || cascache::g_on.load())) ApplyCascadeCache();
  if (!g_benchRunningFlag.load() && (g_cfg.chainFast || chainfast::g_mask.load()))
    chainfast::Apply(g_engineOff.load() ? 0 : g_cfg.chainFast);  // R34 (default 7; off at 0)
  // Addsubobjects grid (asub_grid.h, "Faster object culling"; module default 0: nothing installed; the app writes 1):
  // rides on ShaderFast's Dispatch hook, so it is configured first (sfast::g_extLive keeps that hook path with
  // [D3D] ShaderFast at 0). The configured value is held while a benchmark runs (like vb spread below); the kill switch
  // applies on top in every tick (the engine A/B's OFF blocks run stock, its ON blocks with the grid again).
  {
    static int asCfg = 0;
    if (!g_benchRunningFlag.load()) asCfg = g_cfg.asubGpuGrid;
    const bool off = g_engineOff.load();
    asubg::Configure(off ? 0 : asCfg, off ? 0 : g_cfg.asubGpuGridTiming, g_cfg.asubGpuGridVerifySec,
                     g_cfg.asubGpuGridLogSec, g_cfg.asubGpuGridBlock);
  }
  asubg::WorkerLog();
  cubeov::Tick(g_engineOff.load() || g_benchRunningFlag.load() ? 0 : g_cfg.cubeOverlap, g_cfg.cubeOverlapLogSec, GetTickCount64());  // [D3D] CubeOverlap (default 0)
  if (!g_benchRunningFlag.load() &&
      (g_cfg.shaderFast || sfast::g_mask.load() || sfast::g_extLive.load() || sfast::g_cubeLive.load() || sfast::g_live.load()))
    sfast::Apply(g_engineOff.load() ? 0 : g_cfg.shaderFast);  // R36 (default 3; off at 0)
  if (!g_benchRunningFlag.load()) ApplyWaterSkip(g_engineOff.load());  // W1 (default 0: nothing installed)
  // F9 water merge / frustum instrument / logic wait (default 0: nothing installed): installs once Visualizer.dll is in,
  // the "water merge:" window line every [Water] MergeLogSec.
  if (!g_benchRunningFlag.load() && (g_cfg.waterMerge || g_cfg.waterFrustumLog || g_cfg.logicWait || wmerge::g_mode.load()))
    ApplyWaterMerge(g_engineOff.load());
  wmerge::WorkerTick();
  {  // W1: the "water skip:" line every 10 s while its intercept is in (only when counters moved)
    static ULONGLONG lastW1 = 0;
    if (ptiming::g_intercept.load() && GetTickCount64() - lastW1 >= 10000) {
      lastW1 = GetTickCount64();
      w1::LogCounters();
    }
  }
  // Audit A2/B4 census (measure only, default 0: nothing installed); needs chain fast's CSSetShader hook.
  if (g_cfg.suiteChainDeriveCensus || chainderive::g_state.load())
    chainderive::Tick(g_cfg.suiteChainDeriveCensus, g_cfg.suiteChainDeriveCensusMB);
  // Audit B6 periphery instance census (measure only, default 0: nothing installed).
  if (g_cfg.suitePeriphCensus || pcensus::g_installed.load() || pcensus::g_releasePending.load())
    pcensus::Tick(g_cfg.suitePeriphCensus, g_benchRunningFlag.load());
  // 0.7 early shaders (default 0: nothing installed): SSAO water skip, hot-air idle skip (kill switch: off), census.
  // While a benchmark / suite runs the mask is held as it was (like every other feature's Apply above), so a
  // suite measures with the configured features instead of silently without them.
  // The held value is the configured mask; the kill switch applies on top in every tick (the engine A/B, mode 11,
  // switches it per block: before, an OFF block's tick zeroed the held mask and every later ON block ran without).
  // Billboard VB spread (vb_spread.h, "Faster distant trees"; key 0: nothing installed): rides on early shaders' per-pass
  // draw arm. The configured stride is held while a benchmark runs, like the mask below, and the kill switch applies on
  // top in every tick (the engine A/B's OFF blocks run stock, its ON blocks with the spread again).
  // Billboard packing (bb_pack.h, "Packed distant trees") is configured with it: held and killed the same way, and
  // applied only while the spread is on.
  static int vbCfg = 0, pkCfg = 0;
  if (!g_benchRunningFlag.load()) vbCfg = g_cfg.billboardVbSpread, pkCfg = g_cfg.billboardPack;
  // N4 ([D3D] TreesByLimit=1, perf_mon.h TreesByLimitTick): the spread (and with it the packing) stock while the
  // render thread limits and the GPU has room; the copies stay cached, so going back on rebuilds nothing.
  // VB pinned at creation (vb_pin.h; key 0: nothing installed): the CreateBuffer hook, and the spread's per-draw hook
  // out (stride 0) while every billboard VB is pinned and the packing (which rides on that hook) is not configured.
  // One fallback (a VB without a fast address) and the spread is back at the next tick, exactly as today.
  const bool pinBypass = vbpin::SpreadBypass(vbpin::CoversNow(), vbCfg, pkCfg);
  clipwatch::Tick(g_cfg.terrainTilesWatch && !g_engineOff.load(), g_cfg.submitThread != 0, false);  // counts only; nothing installed at 0
  vbpin::Tick(g_engineOff.load() ? 0 : g_cfg.billboardPinAtCreation, WorldFrames(), pinBypass,
              g_cfg.submitThread != 0);
  // r10 vbpin gate: N4 judges with the pinned cost set while the billboard VBs are pinned, all but 1 in 100 (perf_mon.h TreesByLimitTick).
  perfmon::g_treesPinned.store(vbpin::CoversLimitNow(), std::memory_order_relaxed);
  perfmon::g_treesMissing = vbpin::MissingNow();  // for the waiting line (this thread reads it too: perfmon::Tick)
  const int vbNow = perfmon::g_treesStock.load(std::memory_order_relaxed) || pinBypass ? 0 : vbCfg;
  bbpk::g_shippedOnly.store(g_cfg.billboardPackShippedOnly != 0, std::memory_order_relaxed);  // dev: read when a scan starts
  if (const bool on = g_cfg.billboardSmallMeshes != 0; vbsp::g_small.exchange(on, std::memory_order_relaxed) != on)
    Log("vb spread: the smaller far meshes of DCS's trees (8, 6 and 4 vertices): %s", on ? "taken too" : "left to DCS");
  vbsp::g_sizeAssocWant.store(g_cfg.billboardPrefilterCache != 0 && !g_engineOff.load(), std::memory_order_relaxed);  // R2
  vbsp::Configure(g_engineOff.load() ? 0 : vbNow, g_cfg.billboardVbSpreadPasses,
                  g_engineOff.load() ? 0 : static_cast<int>(g_cfg.billboardVbSpreadTiming), g_cfg.billboardVbSpreadLogSec,
                  g_cfg.billboardVbSpreadBlock, g_engineOff.load() ? 0 : pkCfg, g_cfg.billboardVbSpreadTimePasses,
                  g_cfg.billboardFastReject != 0 && !g_engineOff.load());  // audit 2026-12-14 O2
  if (g_cfg.earlyShaders || g_cfg.suiteEarlyShaderCensus || eshd::g_installed.load() || vbsp::Wanted() || vfix::Wanted()) {
    static uint32_t esCfg = 0;
    if (!g_benchRunningFlag.load()) esCfg = g_cfg.earlyShaders;
    const uint32_t esMask = EarlyShadersMask(g_engineOff.load() || g_cfg.smallExactOff, esCfg);
    eshd::Tick(esMask, g_benchRunningFlag.load() ? 0 : g_cfg.suiteEarlyShaderCensus, g_dir);
  }
  // Context table guard (split_filter.h): the ClearState / ExecuteCommandList / SwapDeviceContextState hooks that
  // re-arm ChainFast / ShaderFast at once and carry the hot-air watch and fixation depth's command-list listener,
  // whatever [D3D] SplitFilter says; in only while one of them wants it, out with the kill switch.
  {
    // DCS's immediate context from a lever that holds a reference on it (chain fast, early shaders), else from shadow
    // instancing's device (fixation depth alone) or the context the split filter captured.
    ID3D11DeviceContext* gctx = chainfast::g_ctx ? chainfast::g_ctx : eshd::g_ctx;
    ID3D11DeviceContext* tmp = nullptr;
    if (!gctx && sfilt::g_guardUsers.load() && shadowinst::g_device) {
      shadowinst::g_device->GetImmediateContext(&tmp);
      gctx = tmp;
    }
    sfilt::GuardTick(g_engineOff.load(), gctx ? static_cast<void*>(gctx) : static_cast<void*>(sfilt::g_ctx.load()));
    if (tmp) tmp->Release();
  }
  // (The DLSS parts are not engine parts: TickDlssParts below, outside this tick and the engine kill switch.)
  // R123 focus twin (opt-in, default 0: nothing installed). The kill switch / a benchmark / key 0 take it out.
  if (g_cfg.focusTwin || ftwin::g_state.load() == 1) {
    ftwin::g_shadowKey = g_cfg.suiteFocusTwinShadow;
    ftwin::g_tapBaseline = g_cfg.suiteFocusTwinTapBaseline;
    ftwin::g_earlyStop = g_cfg.suiteFocusTwinEarlyStop;
    ftwin::g_auditEvery = g_cfg.suiteFocusTwinAuditEvery;
    ftwin::g_trustNeeded = g_cfg.suiteFocusTwinTrust;
    ftwin::g_island = g_cfg.suiteFocusTwinIsland;
    ftwin::g_chunk = g_cfg.suiteFocusTwinChunk;
    ftwin::g_predTol = g_cfg.suiteFocusTwinPredTol;
    ftwin::g_verifyEvery = g_cfg.suiteFocusTwinVerify;
    ftwin::g_instKey = g_cfg.focusTwinInstancer;    // R125
    ftwin::g_patchesKey = g_cfg.suiteFocusTwinPatches;
    ftwin::Tick(g_cfg.focusTwin, g_engineOff.load(), g_benchRunningFlag.load(), g_quadFrame.load());
  }
}

// The DLSS parts (dlss_views.h): the per-view presets (PeripheryPreset, FocusPreset, IgnoreDriverPreset), the edge
// repair, the light / effect / glass motion and their masks, ForceAutoExposure, the idle-set release and Instrument.
// They fix DCS's own DLSS through NGX's CreateFeature / EvaluateFeature and DLSS's inputs only (the masks come from
// fixation_depth.h, which runs in PerceptionOnly too), so they are not engine optimizations: ticked in both modes and
// outside the engine kill switch. Neither the Alt+Shift+F11 toggle / toggle_engine.flag, a suite's engine A/B, nor the
// engine's session latch (the collect hook missing, e.g. after a DCS update: SetEngineOff(true) below) turns them off.
// Their own kill input is g_dlssOff, toggled by toggle_dlss.flag next to the payload or the dev ini: the hooks pass
// through and the repair's state is freed at once; the presets and auto exposure go back to DCS's from the next mission
// load. Called by the worker before TickFixationDepth, which installs fixation depth for the masks this tick configures
// (dmask::g_masksCfg).
std::atomic<bool> g_dlssOff{false};
void TickDlssParts() {
  static ULONGLONG lastFlag = 0;
  const ULONGLONG now = GetTickCount64();
  if (now - lastFlag >= 1000) {
    lastFlag = now;
    for (const std::wstring& tf : {g_dir + L"toggle_dlss.flag",
                                   g_devDir.empty() ? std::wstring() : g_devDir + L"toggle_dlss.flag"}) {
      if (!tf.empty() && GetFileAttributesW(tf.c_str()) != INVALID_FILE_ATTRIBUTES) {
        DeleteFileW(tf.c_str());
        const bool off = !g_dlssOff.load();
        g_dlssOff = off;
        Log("toggle_dlss.flag: DLSS parts %s", off ? "OFF (DCS's own DLSS)" : "ON");
      }
    }
  }
  ::dmask::g_replayLegacy.store(g_cfg.dlssReplayLegacy, std::memory_order_relaxed);  // R1-R2 off (dev A/B)
  ::dmask::g_replayLean.store(g_cfg.dlssReplayLean, std::memory_order_relaxed);  // dev, live
  {  // [DLSS] ReplayVerify (dev): RtLeanOff 8192's reuse checked by the replays; one line per 10 s while on, one at the end
    static bool was = false;
    static ULONGLONG since = 0;
    static ::dmask::ReplayVerifyCounts c0;
    const bool on = g_cfg.dlssReplayVerify;
    const bool due = was && (!on || now - since >= 10000);
    if (due) {
      char line[480];
      ::dmask::ReplayVerifyLine(line, sizeof(line), static_cast<double>(now - since) / 1000.0, SmallRt(kSr3MaskReplay),
                                ::dmask::ReplayVerifyNow() - c0);
      Log("%s", line);
    }
    if (on && (!was || due)) {
      since = now;
      c0 = ::dmask::ReplayVerifyNow();
    }
    if (on && !was) Log("dlss masks: replay verify on ([DLSS] ReplayVerify=1, dev): the replays' reused state is read again and compared");
    ::dmask::g_replayVerify.store(on, std::memory_order_relaxed);
    was = on;
  }
  {  // [Log] MaskReplayCensus (audit 2026-12-14 O1, measure only): one line per 10 s while on, one at the end
    static bool was = false;
    static ULONGLONG since = 0;
    static uint64_t base[::dmask::kRcCount][::dmask::kCfCount] = {};
    static uint64_t frame0 = 0;
    const bool on = g_cfg.maskReplayCensus;
    const bool due = was && (!on || now - since >= 10000);
    auto snap = [](uint64_t (&out)[::dmask::kRcCount][::dmask::kCfCount]) {
      for (int c = 0; c < ::dmask::kRcCount; ++c)
        for (int f = 0; f < ::dmask::kCfCount; ++f) out[c][f] = ::dmask::g_cen[c][f].load(std::memory_order_relaxed);
    };
    if (due) {
      uint64_t cur[::dmask::kRcCount][::dmask::kCfCount], d[::dmask::kRcCount][::dmask::kCfCount];
      snap(cur);
      for (int c = 0; c < ::dmask::kRcCount; ++c)
        for (int f = 0; f < ::dmask::kCfCount; ++f) d[c][f] = cur[c][f] - base[c][f];
      const uint64_t fr = ptiming::g_execFrame.load(std::memory_order_relaxed);
      char line[::dmask::kCensusLineMax];
      ::dmask::CensusLine(line, sizeof(line), static_cast<double>(now - since) / 1000.0, fr - frame0, d);
      Log("%s", line);
    }
    if (on && (!was || due)) {
      since = now;
      snap(base);
      frame0 = ptiming::g_execFrame.load(std::memory_order_relaxed);
    }
    if (on && !was)
      Log("dlss masks: replay census on ([Log] MaskReplayCensus=1, measure only): each mask replay's DCS state compared with the previous replay's");
    ::dmask::g_census.store(on, std::memory_order_relaxed);
    was = on;
  }
  dlssv::Tick(dlssv::ParsePreset(g_cfg.dlssPeripheryPreset.c_str()), dlssv::ParsePreset(g_cfg.dlssFocusPreset.c_str()),
              g_cfg.dlssIgnoreDriverPreset, g_dlssOff.load(), g_cfg.dlssInstrument,  // R130: + Instrument
              g_cfg.dlssReleaseIdleSets, g_cfg.dlssReleaseAfterEvals,  // R132: + ReleaseIdleSets
              g_cfg.dlssForceAutoExposure,
              g_cfg.dlss);  // fg-ghosting: + ForceAutoExposure and the [DLSS] repair / injection values
}

DWORD WINAPI WorkerThread(void*);

// The lock-free part of DcsQvPayload_Stop's pass-through (exports.inc PassThroughAfterStop): flag stores and the
// task-queue clock's flag byte only, so a contained fault's handler can run it too.
void LeftoverHooksPassThrough() {
  timercache::g_on = false;  // until the new payload re-patches, pass through
  // The task-queue clock's stub stays patched in edCore: its flag off, so it falls through to the real ED_get_time
  // (this payload's cached time stops with its updater). A next payload with TaskQueueClock=1 finds the stub and
  // sets the flag again (edtime.h Install, reuse path).
  edtime::SetOn(false);
  g_frameHeapOn = false;
  g_allocSlabsOn = false;
  // R63: our reset hook may still run until the next payload repoints the slot: from its next reset it puts the
  // stock page size back and returns the retired pages (shared list) instead of retiring more.
  bigpages::g_wanted = false;
  // Partition boost: our collect hook stays patched until the next payload repoints the slot, and takes its
  // "boost off" branch from now on.
  g_partitionBoost = false;
}

// A contained fault ended a payload thread mid-session (exit_guard.h qvexit::g_onFault). The worker's death leaves
// nothing to publish the status word, poll the kill switch or detach a feature after a verify mismatch: the words
// are detached (0 = "not running" for the app) and the engine latched off. Flags only: SetEngineOff's code-site
// writes are not run from here, since the unwind may have left a lock held (exit_guard.h); the flag-gated hooks pass
// through (as after DcsQvPayload_Stop), with the same flag stores the kill switch's off path makes (engine.inc).
void OnPayloadThreadFault(const void* body) {
  if (body != reinterpret_cast<const void*>(&WorkerThread)) return;
  g_statusSink.Detach();
  g_dualStatusSink.Detach();
  g_offPartsSink.Detach();
  g_collectMissing = true;
  g_engineOff = true;
  OnEngineSwitch();  // recorder jobs in flight go stale (atomic stores only)
  LeftoverHooksPassThrough();
  g_texDedupeOn = false;
  g_costWeightsOn = false;
  // Recorders, batching and shadow instancing: their off path is this flag store (wiring.inc Apply*).
  shrec::g_on = false;
  gbrec::g_on = false;
  shadowbatch::g_on = false;
  gbbatch::g_on = false;
  // Latched for the session like after a verify mismatch: the hot paths check these too, so a suite verify phase
  // that sets g_on again (suite.inc) still passes through.
  shadowbatch::g_disabled = true;
  gbbatch::g_disabled = true;
  directupload::g_disabled = true;
  shadowinst::g_on = false;
  eshd::g_mask = 0;  // 0.7 early shaders
  vfix::g_keys = 0;  // view fixes
  vbsp::g_disabled = true;  // billboard VB spread: DCS's own VB binding from the next draw on
  bbpk::LatchOff(bbpk::kOffFault);  // billboard packing: DCS's own tree draws from the next draw on
  cubeov::g_mode = 0;  // a run under way ends itself
  // The levers only the worker's tick turns off (all off by default), each by its own flag; their hooks stay and pass on.
  laterun::g_mode = 0;                     // late draw runs: stock at the next pass
  eskiplive::Tick(false, false, false);    // EmptySkip / EmptySkip2: flag stores when off, as in SetEngineOff
  ccull::g_want = false;                   // compute cull: the render thread lets go of it at its next frame
  spst::g_dead = true;                     // stereo terrain: a run under way ends itself
  tslots::g_want = 0;                      // terrain prefetch
  d3dsub::Kill("the worker thread died");  // submission thread: closed at the render thread's next check
  eilever::WorkerDied();  // empty terrain items: every item is DCS's from the next call on
  asubg::g_disabled = true;  // addsubobjects grid (Faster object culling): DCS's own grid from the next dispatch on
  // F5: the levers the worker's tick turns off with a flag store (all off by default): W1 water skip, water merge,
  // VB pin, three views, focus twin.
  w1::g_mode = 0;
  w1::g_benchMode = -1;
  wmerge::SetMode(0);
  vbpin::g_want = false, vbpin::g_mode = 0;  // as SetEngineOff: the CreateBuffer hook forwards
  tvc::g_engaged = false;  // three views (research builds): the right periphery drawn whole again (vstrip arms only while engaged)
  ftwin::g_active = false;  // focus twin: DCS draws everything
  g_pacerLowPowerOn = false;
  pacer::SetLowPower(false);  // the slot back to the PAUSE stub (one interlocked pointer store)
  // Split filter, srv tail trim, lean FX Apply: latched as after a verify mismatch (their hooks forward from now on;
  // the call sites stay patched until DcsQvPayload_Stop, which no longer needs the worker).
  if (!sfilt::g_disabled.exchange(true)) sfilt::g_live = nullptr;
  srvtrim::g_disabled = true;
  fxskip::g_disabled = true;
  // Chain fast, shader fast, uploads and the cascade cache: the worker's tick (chainfast/sfast Apply(0)) and
  // SetEngineOff turn them off with these stores; nothing runs that tick any more.
  chainfast::g_mask = 0;
  sfast::g_mask = 0;
  sfast::g_live = false;
  parupload::g_on = false;
  directupload::g_on = false;
  cascache::g_on = false;
  // A suite or A/B on its own thread would put the engine back on at its end (SetEngineOff(false)): stop it.
  g_benchAbort = true;
  Log("payload: the worker thread died; status words detached, engine optimizations latched OFF for this session "
      "(recorders, batching, split filter, srv trim, FX Apply skip, pacer, timer cache and task clock pass through)");
}

DWORD WINAPI WorkerThread(void*) {
  qvexit::g_onFault.store(&OnPayloadThreadFault, std::memory_order_release);
  resolve::g_log = [](const char* line) { Log("%s", line); };
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  g_qpcToUs = 1e6 / static_cast<double>(f.QuadPart);
  // R90 section 7: output caps, before the config read applies shadow instancing (its workers read cache\).
  {
    const qvdev::DevPath dp = qvdev::ReadDevPath(L"IniPath", g_dir + L"DcsQvCull.ini");
    std::wstring devDir;
    if (dp.state == qvdev::kDevOk) devDir = dp.path.substr(0, dp.path.find_last_of(L"\\/") + 1);
    // The shader cache's folder, compile workers and prewarm (shader_cache_dir.h): from the deployed ini, like
    // [Dev], once per payload start and before shadow instancing installs.
    const std::wstring deployedIni = g_dir + L"DcsQvCull.ini";
    shadowinst::g_cacheChoiceRaw = qvcachedir::ReadConfigured(deployedIni);
    // Dev mode: a [Model] ShaderCacheDir in the dev ini wins (live checks of a cache folder before an app build writes it).
    if (dp.state == qvdev::kDevOk) {
      const std::wstring devChoice = qvcachedir::ReadConfigured(dp.path);
      if (!devChoice.empty()) shadowinst::g_cacheChoiceRaw = devChoice;
    }
    shadowinst::g_cacheChoice = qvcachedir::Resolve(g_dir, shadowinst::g_cacheChoiceRaw);
    shadowinst::g_workersWanted = qvcachedir::ReadWorkers(deployedIni);
    shadowinst::g_prewarmOn = qvcachedir::ReadPrewarm(deployedIni);
    const ULONGLONG t0 = GetTickCount64();
    const prune::Stats ps = prune::RunAtStart(g_dir, devDir.empty() ? g_dir : devDir,
                                              shadowinst::g_cacheChoice.configured ? shadowinst::g_cacheChoice.dir : std::wstring());
    if (ps.files || ps.dirs)
      Log("disk: pruned %u files and %u folders (%.1f MB) in %llu ms (newest %u per output family, cache\\*.qvc "
          "least recently used past %u MB or %u files, orphaned cache temp files)",
          ps.files, ps.dirs, ps.bytes / 1048576.0, static_cast<unsigned long long>(GetTickCount64() - t0),
          prune::kKeepFiles, static_cast<unsigned>(prune::kQvcCapBytes >> 20), prune::kQvcCapFiles);
  }
  // The TSC calibration before the first config apply: LoadConfig(true) runs the Apply chain (the pacer installs
  // with g_tscHz), so a 0 there latched a too-early install.
  {
    LARGE_INTEGER a, b;
    QueryPerformanceCounter(&a);
    uint64_t t0 = __rdtsc();
    Sleep(100);
    QueryPerformanceCounter(&b);
    g_tscHz = (__rdtsc() - t0) / ((b.QuadPart - a.QuadPart) * g_qpcToUs / 1e6);
  }
  LoadConfig(true);
  ChainFastAtStart();
  perfmon::Start();  // R30 L3: the env line (DCS, CPU, OpenXR runtime and layers, streamers)
  g_dumpsLeft = g_cfg.dumpViews;
  const bool po = g_perceptionOnly.load();  // latched by LoadConfig(true)
  // f7 [D3D] SubmitThread: its capture of DCS's first draw goes in before anything of this payload can hook the
  // context's table (the private table must be under every table hook); retried each tick while dx11backend is absent.
  const bool submitAtStart = g_cfg.submitThread != 0;  // read at start only (a live 1 -> 0 kills it for the session)
  if (submitAtStart) d3dsubw::Arm(po, g_cfg.d3dMeter);
  if (!Install()) {  // the collect hook (observer only in PerceptionOnly: HookCollect)
    if (g_stop.load()) return 0;
    if (po) {
      Log("perception only: continuing without the collect hook (no measured eye separation, no camera cut "
          "detection)");
    } else {
      // Without the collect hook the engine is latched off for the session (the kill switch, an ini engine key and
      // the ticks keep it off); everything else the worker drives (depth boost, colour, 3D audio, the DLSS parts, the
      // status word, the hotkeys) keeps running: TickDlssParts does not read g_engineOff.
      g_collectMissing = true;
      SetEngineOff(true);
      Log("engine: the collect hook is not installed; engine optimizations OFF for this session (the other features "
          "keep running)");
    }
  }
  if (po || g_collectMissing.load()) {
    // Perception only, or the engine latched off (collect hook missing): nothing of the engine. DCS's device for the
    // depth features (shadow instancing and the split filter are not there to find it) and the NGModel globals for
    // the cockpit ipd, retried each second.
    pdev::Install();
    PerceptionGlobalsTick();
  } else if (!g_collectMissing.load()) {
    PerceptionGlobalsTick();  // before anything below patches NGModel
    if (g_cfg.diagnostics) InstallDiagnostics();
    if (g_cfg.allocSlabs) allocslab::Prepare();
    if (g_cfg.costWeights) partw::Install();
    if (g_cfg.texDedupe) texbind::Install(g_tscHz);
    ApplyShadowTexSkip();
    ApplyTimerConfig(true);
    ApplyTaskClock();
    if (g_cfg.d3dMeter && !d3ds::Install()) Log("d3d meter: not installed");
  }
  g_startInstallsDone = true;  // R142: from now on a live enable installs CostWeights / StreamDedupe (wiring.inc)

  bool f9 = false, f10 = false, f11 = false, f12 = false;
  ULONGLONG lastCensus = GetTickCount64();
  uint64_t censusFrames0 = 0;
  bool autoStarted = false;
  ULONGLONG lastStats = GetTickCount64();
  ULONGLONG lastCfg = lastStats;
  g_statusSink.Publish(StatusWordNow());  // hooks installed: running (PerceptionOnly: running + bit 38 only)
  while (!g_stop.load() && !qvexit::Exiting()) {
    Sleep(50);
    eilever::Fast(g_tscHz);  // [D3D] EmptyItemSkip: its recordings and the steps around its checks do not wait for the second
    fixdepth::cmask::sym::TickHelmet();  // native switch follows the key poll, not the one-second ini reload
    if (submitAtStart) {  // f7 [D3D] SubmitThread: capture retry, kill inputs, log
      if (d3dsubw::g_state.load() == 0 && g_cfg.submitThread) d3dsubw::Arm(po, g_cfg.d3dMeter);
      d3dsubw::Tick(g_cfg.submitThread != 0, g_engineOff.load(), g_cfg.submitThreadLogSec, g_tscHz, g_cfg.submitThreadPause != 0,
                    g_cfg.mtLockBench != 0);
    }
    // Small RT 2 (config.inc kSr2ClRelease): recorder lists still queued (a recorder turned off, its workers idle) are
    // released here at the latest; a pool worker's job end takes them first in flight. One relaxed load when empty.
    defrec::DrainRetired(defrec::kDrainTick);
    const HeldKeys keys = ReadKeys(g_cfg, po, &KeyDown);  // PerceptionOnly: the cockpit ipd toggle only
    bool k9 = keys.f9;
    bool k10 = keys.f10;
    bool k11 = keys.f11;
    bool k8 = keys.f8;
    bool kT = keys.toggle;
    static bool fT = false;
    if (kT && !fT && ToggleEngine()) {
      if (g_engineOff.load()) {
        Chime(500, 120);
      } else {
        Chime(1200, 90);
        Chime(1200, 90);
      }
    }
    fT = kT;
    bool kC = keys.cockpit;
    static bool fC = false;
    static ULONGLONG lastC = 0;
    // The same pause from toggle_cockpit_ipd.flag in the developer folder (the rig's live check, no key into DCS).
    bool flagC = false;
    static ULONGLONG lastFlagC = 0;
    if (!g_devDir.empty() && GetTickCount64() - lastFlagC >= 500) {
      lastFlagC = GetTickCount64();
      const std::wstring cf = g_devDir + L"toggle_cockpit_ipd.flag";
      if (GetFileAttributesW(cf.c_str()) != INVALID_FILE_ATTRIBUTES) {
        DeleteFileW(cf.c_str());
        flagC = true;
      }
    }
    if ((kC && !fC && GetTickCount64() - lastC >= 300) || flagC) {
      lastC = GetTickCount64();
      bool off = !fixdepth::ckipd::g_userOff.load();
      fixdepth::ckipd::g_userOff = off;
      Log("%s: cockpit true IPD %s", flagC ? "toggle_cockpit_ipd.flag" : "hotkey", off ? "OFF (cockpit at the boosted eye)" : "ON");
      if (off) {
        Chime(500, 120);
      } else {
        Chime(1200, 90);
        Chime(1200, 90);
      }
    }
    fC = kC;
    {  // R42: [Color] ModeKey (default off, e.g. 120:6 = Alt+Shift+F9) cycles the colour mode: off -> Fix -> Enhanced -> off
      static bool fK = false;
      const bool kK = g_colorKeyVk > 0 && KeyDown(g_colorKeyVk) && ModifiersMatch(g_colorKeyMods);
      if (kK && !fK) {
        const int cur = g_colorKeyMode.load() >= 0 ? g_colorKeyMode.load() : g_colorCfg.mode;
        const int next = (cur + 1) % 3;
        g_colorKeyMode = next;
        Log("hotkey: colour mode %d (%s)", next, cpass::ModeName(next));
        for (int i = 0; i <= next; ++i) Chime(next ? 900 : 400, 70);  // 1 low beep off, 2 beeps Fix, 3 Enhanced
        ColorTick();
      }
      fK = kK;
    }
    {  // 0.7 three views ([Views] ThreeViews, default 0): engage / disengage, its toggle key, a status line every 10 s
      if (static_cast<uint32_t>(g_cfg.threeViewsIsolate) != tvc::g_isolate.load()) {
        tvc::g_isolate = static_cast<uint32_t>(g_cfg.threeViewsIsolate);
        Log("three views: isolate 0x%x (1 no post-transparent depth, 2 no engine fill, 4 no terrain chain narrowing, 8 no "
            "motion target record, 16 terrain planes in our own constant buffer)", tvc::g_isolate.load());
      }
      const bool tvKey = g_cfg.threeViewsKeyVk > 0 && KeyDown(g_cfg.threeViewsKeyVk) && ModifiersMatch(g_cfg.threeViewsKeyMods);
      if (g_cfg.threeViews || tvc::g_cfgOn.load() || tviews::vstrip::CbOnTable())
        tviews::Tick(g_cfg.threeViews && !g_perceptionOnly.load(), g_cfg.threeViewsStripNdc, g_cfg.threeViewsKeyVk,
                     g_cfg.threeViewsKeyMods, g_engineOff.load() || g_faulted.load(), fixdepth::g_installed.load(), tvKey);
      static ULONGLONG lastTv = 0;
      if (tvc::g_cfgOn.load() && GetTickCount64() - lastTv >= 10000) {
        lastTv = GetTickCount64();
        tviews::LogStatus();
      }
    }
    static bool f8 = false;
    if (k8 && !f8) {
      bool on = !g_shadowDebugInvert.load();
      g_shadowDebugInvert = on;
      Log("hotkey: shadow debug invert %s (only the casters tightening removes are drawn)", on ? "ON" : "OFF");
      Chime(on ? 1600 : 300, 120);
    }
    f8 = k8;
    if (k11 && !f11) {
      if (g_benchRunningFlag.load()) {
        g_benchAbort = true;
      } else {
        StartBench();
      }
    }
    f11 = k11;
    bool kUp = keys.up;
    bool kDn = keys.down;
    static bool fUp = false, fDn = false;
    if ((kUp && !fUp) || (kDn && !fDn)) {
      double k = EffectiveKeep() + (kUp ? 0.05 : -0.05);
      k = Clamp(k, 0.0, 1.0);
      g_keepOverride = k;
      Log("hotkey: keep fraction %.2f", k);
      Chime(static_cast<DWORD>(400 + k * 1200), 80);
    }
    fUp = kUp;
    fDn = kDn;
    bool k12 = keys.f12;
    if (k12 && !f12 && !prof::g_running.load()) {
      HANDLE t = CreateThread(nullptr, 0, qvexit::Thread<ProfileThread>, nullptr, 0, nullptr);
      if (t) CloseHandle(t);
    }
    f12 = k12;
    if (!autoStarted && !po && g_cfg.benchAutoStartSec > 0 && g_firstQuadQpc.load()) {
      LARGE_INTEGER now;
      QueryPerformanceCounter(&now);
      if ((now.QuadPart - g_firstQuadQpc.load()) * g_qpcToUs / 1e6 > g_cfg.benchAutoStartSec) {
        autoStarted = true;
        Log("bench: auto start");
        StartBench();
      }
    }
    if (k9 && !f9 && !g_benchRunningFlag.load()) {
      bool on = !g_enabled.load();
      g_enabled = on;
      Log("hotkey: optimisation %s", on ? "ON" : "OFF");
      Chime(on ? 1200 : 500, 120);
    }
    if (k10 && !f10) {
      bool on = !g_debugHole.load();
      g_debugHole = on;
      Log("hotkey: debug hole %s", on ? "ON" : "OFF");
      Chime(on ? 1600 : 300, 120);
    }
    f9 = k9;
    f10 = k10;

    ULONGLONG now = GetTickCount64();
    {
      ftl::TaskScope ts(ftl::kTPerf);
      perfmon::Tick();  // once per second: samples, governor; perf/features/vram/env lines on their own cadence
    }
    fxskip::Tick(now, g_quadFrame.load(), g_tscHz, g_cfg.fxApplySkipLogSec);  // A3: the "fx repeat:" line while hooked
    TickReloadFrameTimes();  // R142 [Log] ReloadFrameTimes (default 0): frame times around each ini reload
    {
      ftl::TaskScope ts(ftl::kTPlace);
      tplace::Tick(g_cfg.threadCensus, g_cfg.threadCensusSec, g_engineOff.load() ? 0 : g_cfg.workerPlacement,
                   g_cfg.placeRecheckSec, g_cfg.placeRecheckMode);  // R39 / R44 mode 2; R52 re-check; R90 mode
    }
    {
      LARGE_INTEGER qf;
      QueryPerformanceFrequency(&qf);
      ftl::Tick({g_cfg.frameTimeline, g_cfg.timelineSec, g_cfg.poseProbe, g_cfg.eventLog}, g_dir, g_qpcToUs, g_tscHz,
                qf.QuadPart);  // R52 measure only ([Perf] keys, default 0)
    }
    if (now - lastCfg >= 1000) {
      lastCfg = now;
      ftl::TaskScope ts(ftl::kTConfig);
      LoadConfig(false);
      {
        // 3D audio turned on Live while its control thread is not running (it starts only with [Audio] Binaural=1):
        // looked at only when the ini was reloaded, the thread started once.
        static uint64_t s_audioSeenReloads = 0;
        const uint64_t reloads = g_iniReloads.load();
        if (reloads != s_audioSeenReloads) {
          s_audioSeenReloads = reloads;
          audio::StartIfWanted();
        }
      }
      if (!po) {  // SpinCap: never sleeps there. The pass hooks' render thread first (set once, never a loading
                  // thread); else the last quad-view collect's thread, else pass timing's top-level thread.
        const DWORD passTid = perfmon::RenderTid();
        pffix::UpdateNoSleepTid(passTid ? passTid : g_quadTid.load(std::memory_order_relaxed), BenchRenderTid());
      }
      if (!po) pffix::Tick();  // new modules (terrain DLLs per mission), slot verify, 10 s statistics line
      g_statusSink.Publish(StatusWordNow());  // last second's states (the retries below show next time)
      g_dualStatusSink.Publish(fixdepth::ckipd::DualCameraStatusNow());  // [Perception] CockpitTrueIpd
      g_offPartsSink.Publish(OffPartsNow());  // GitHub #73: the in-headset panel's "Turned off" message
      if (po || g_collectMissing.load()) {  // PerceptionOnly / engine latched off: the perception prerequisites retried
        pdev::Install();
        PerceptionGlobalsTick();
      } else {
        PerceptionGlobalsTick();  // before TickEngineParts patches a NGModel that just loaded
        TickDcsDevice();
      }
      // NGModel.dll may load after the payload: retry until the hook installs.
      TickViewFixes();  // PerceptionOnly too
      if (!po) TickEngineParts();
      // R139 VRS probe ([Suite] VrsProbe, default 0): only its start gate here (steady frames); the probe itself is
      // a suite phase.
      if (vrsp::g_keyBlock.load(std::memory_order_relaxed) > 0) vrsp::NoteFrames(g_quadFrame.load());
      // [Bench] FrameAb (measure only, default 0): before ConfigurePerception, which applies [D3D] RtLeanOff unless a
      // frame-block A/B run owns it.
      TickFrameAb(po);
      TickDiag(po);  // [Diag] field instruments (measure only; the black box per kBlackBoxDefault, the rest default 0)
      {  // [D3D] TerrainPrefetch (default 0: nothing installed): an engine part, stock under the kill switch
        const bool run = !po && perfgov::g_frames.load() > 0;
        tslots::Tick(run && g_cfg.terrainPrefetch && !g_engineOff.load(), g_cfg.terrainPrefetchAhead, run ? g_cfg.terrainPrefetchSpanSec : 0, g_tscHz);
      }
      cbshare::Tick(!po && g_cfg.suiteCbShareCount && !g_benchRunningFlag.load() && perfgov::g_frames.load() > 0, g_tscHz);  // [Suite] CbShareCount (default 0)
      TickContract(po);  // [Contract] frame contract (passive; default kContractDefault)
      // Fixation depth (Depth boost): not an optimization, so neither the kill
      // switch nor a benchmark turns it off.
      ConfigurePerception();  // scene cut, cockpit ipd, helmet, ownship (PerceptionOnly too)
      // Small exact 2: [D3D] PassInfoCache, [Color] CheckBoundCache and their verify keys, under [D3D] SmallExact2Off.
      smallx::Apply2(g_cfg.passInfoCache, g_cfg.suitePassInfoCacheVerify, g_cfg.colorCheckBoundCache,
                     g_cfg.suiteCheckBoundCacheVerify, g_cfg.smallExact2Off);
      if (!po)  // the A/B lines (measure only)
        smallx::Tick(g_cfg.smallExactLogSec, g_cfg.smallExactBlock, g_cfg.smallExactOff, g_cfg.smallExact2Off,
                     g_censusOn.load(std::memory_order_relaxed));
#if DCSQV_DEV_TERRAIN_REC
      if (!po) {  // terrain binder census ([TerrainCensus], measure only; On=0: nothing installed)
        tcen::Keys tk;
        tk.on = g_cfg.tcenOn, tk.sec = g_cfg.tcenSec, tk.every = g_cfg.tcenEvery, tk.block = g_cfg.tcenBlock;
        tcen::Tick(tk, g_tscHz);
        trec::Keys rk;
        rk.observe = g_cfg.trecObserve && !g_engineOff.load(), rk.replay = g_cfg.trecReplay && !g_engineOff.load(), rk.verify = g_cfg.trecVerify, rk.verifySec = g_cfg.trecVerifySec, rk.alternate = g_cfg.trecAlternate, rk.logSec = g_cfg.trecLogSec, rk.block = g_cfg.trecBlock;
        trec::Tick(rk);  // terrain shadow recorder observe mode ([TerrainRec] Observe=0: nothing installed)
      }
#else
      static bool terrRecSaid = false;
      if (!po && !terrRecSaid && (g_cfg.tcenOn || g_cfg.trecObserve || g_cfg.trecReplay))
        terrRecSaid = true, Log("[TerrainRec] / [TerrainCensus]: not in this build");
#endif
      if (!po)  // small RT 2's scopes ([D3D] SmallRt2Timing, measure only)
        srt2::Tick(g_cfg.smallExactLogSec, g_cfg.smallExactBlock, g_cfg.rtLeanOff, g_cfg.smallRt2Timing);
      {  // rt-audit 2026-12-05 measurement round ([RtMeasure]; all 0: nothing installed). Audit 2026-12-08 I3: always
         // called, so PerceptionOnly takes everything down (all keys off) and the kill switch or a benchmark holds
         // EmptySkip / EmptySkip2 off (an engine part, parts.inc) instead of leaving them as they were.
        rtm::Keys k;
        if (!po) {
          k.lightDiag = g_cfg.rtmLightDiag, k.emptyIndirect = g_cfg.rtmEmptyIndirect, k.terrainRt = g_cfg.rtmTerrainRt;
          k.emptyEvery = g_cfg.rtmEmptyEvery;
          k.logSec = g_cfg.rtmLogSec, k.block = g_cfg.rtmBlock;
          k.emptyOracle = g_cfg.rtmEmptyOracle, k.emptyOracleEvery = g_cfg.rtmEmptyOracleEvery;
          k.emptyOracleDump = g_cfg.rtmEmptyOracleDump;
          k.emptyItemsCount = g_cfg.rtmEmptyItemsCount, k.emptyItemsCountDir = g_cfg.rtmEmptyItemsCountDir;
          k.emptySkip = g_cfg.rtmEmptySkip, k.emptySkip2 = g_cfg.rtmEmptySkip2;
        }
        eiskip::Keys sk;  // EmptyItemsSkip: off with everything that turns the engine parts off; asked for before rtm::Tick, which then gives it the slot
        sk.on = !po && !g_engineOff.load() && !g_benchRunningFlag.load() && g_cfg.rtmEmptyItemsSkip;
        sk.oracle = k.emptyOracle, sk.levers = k.emptySkip || k.emptySkip2, sk.list = g_cfg.rtmEmptyItemsSkipList;
        eilever::Keys lk;  // [D3D] EmptyItemSkip, the lever: the same parts off as an engine part; it needs the oracle's hooks, so none of the measurement's keys
        lk.on = !po && !g_engineOff.load() && !g_benchRunningFlag.load() && g_cfg.emptyItemSkip;
        lk.move = static_cast<float>(g_cfg.emptyItemSkipMove), lk.logSec = g_cfg.emptyItemSkipLogSec;
        lk.flight = g_cfg.emptyItemSkipFlight, lk.ahead = static_cast<float>(g_cfg.emptyItemSkipAhead), lk.view = g_cfg.emptyItemSkipView, lk.split = g_cfg.rtmEmptyItemSkipSplit;
        lk.vert = g_cfg.emptyItemSkipVert, lk.vertSplit = g_cfg.rtmEmptyItemSkipVertSplit;
        lk.lean = g_cfg.emptyItemSkipLean, lk.leanSplit = g_cfg.rtmEmptyItemSkipLeanSplit;
        lk.casc = g_cfg.emptyItemSkipCascade, lk.cascSplit = g_cfg.rtmEmptyItemSkipCascadeSplit;
        if (!lk.on) {
        } else if (g_cfg.rtmEmptyOracle || g_cfg.rtmEmptyItemsSkip || g_cfg.rtmEmptyItemsCount || g_cfg.rtmEmptySkip || g_cfg.rtmEmptySkip2 || g_cfg.rtmEmptyOracleDump)
          lk.refuse = "a measurement key of the empty items is on ([RtMeasure] EmptyOracle, EmptyItemsSkip, EmptyItemsCount, EmptySkip, EmptySkip2, EmptyOracleDump)";
        else if (!g_cfg.texDedupe)
          lk.refuse = "[Texture] StreamDedupe is off (the texture requests of the items left out go through it)";
        else if (!g_cfg.shaderFast || !g_cfg.chainFast)
          lk.refuse = "ShaderFast or ChainFast is off (the culling chains are seen through their hooks)";
        else if (g_cfg.peripheralLodScale)
          lk.refuse = "[Model] PeripheralLodScale is on (it writes the level tables the proof reads)";
        const bool lever = lk.on && lk.refuse.empty();
        if (!lever || eilever::AtRest()) eilever::Tick(lk, g_tscHz);  // off: its hooks out before the oracle's go (its chains are seen through them); at rest in a turn: is it over?
        const bool up = lever && !eilever::AtRest();
        k.lever = up || eilever::g_ending;  // still going off: the item slot is not free yet
        eiskip::Ask(sk.on || k.lever, k.lever);
        k.engineOff = g_engineOff.load() || g_benchRunningFlag.load();
        rtm::Tick(k);
        eiskip::Tick(sk, g_tscHz);
        if (up) eilever::Tick(lk, g_tscHz);
        tride::Tick(up && !eilever::AtRest() && g_cfg.tholdWithSkip, g_cfg.tholdLogSec, g_tscHz);  // [TerrainHold] WithSkip: after the lever's tick, which can let the slot go
      }
      {  // [D3D] LateDrawRuns: off like an engine part, and beside every other user of its two slots
        laterun::Keys rk;
        rk.mode = po || g_engineOff.load() ? 0 : g_cfg.lateDrawRuns;
        rk.verifyEvery = g_cfg.lateDrawRunsVerify, rk.logSec = g_cfg.lateDrawRunsLogSec;
        if (g_benchRunningFlag.load()) rk.refuse = "a benchmark or suite runs";
        else if (g_cfg.fxApplySkip) rk.refuse = "[D3D] FxApplySkip is on";
        else if (g_cfg.suiteForwardSplit || g_cfg.suiteForwardRecCount || g_cfg.suiteFxApplyCount || g_cfg.suiteCbShareCount)
          rk.refuse = "a [Suite] counter of the same calls is on (ForwardSplit, ForwardRecCount, FxApplyCount, CbShareCount)";
        laterun::Tick(rk, now, g_quadFrame.load(), g_tscHz);
      }
      nighttone::Tick({g_cfg.nightTone, g_cfg.nightFloor, g_cfg.nightToe, g_cfg.nightEv, g_cfg.nightGate});  // R37, opt-in
      ColorTick();  // R42 colour modes, opt-in ([Color] Mode, default 0)
      starsz::Tick(g_starSize);  // stars by angle, opt-in ([Color] StarSize, default 0)
      if (!po) {  // [Suite] GBufferRecVerifyLive (test only): the recorder's same-frame verify while flying, logged when off
        gbrec::g_verifyNoLatch = g_cfg.suiteGBufferRecVerifyNoLatch;
        gbrec::ArmVerifyDump(g_cfg.suiteGBufferRecVerifyDump, g_cfg.suiteGBufferRecVerifyDumpAll, g_dir);  // R133
        static bool live = false;
        static uint64_t f0 = 0;
        if (g_cfg.suiteGBufferRecVerifyLive != live) {
          live = g_cfg.suiteGBufferRecVerifyLive;
          if (live) {
            gbrec::ResetCounters();
            f0 = g_quadFrame.load();
            gbrec::g_verify = true;
          } else {
            gbrec::g_verify = false;
            gbrec::LogCounters("verify (live)", static_cast<double>(g_quadFrame.load() - f0));
          }
        }
      }
      TickDlssParts();      // the DLSS parts (PerceptionOnly too; not under the engine kill switch): before the masks' install
      TickFixationDepth();  // installs / ticks the depth features (PerceptionOnly too)
      // Split filter: waits for dx11backend and the first draw; detaches after a verify mismatch.
      if (!po && !g_benchRunningFlag.load() &&
          ((g_cfg.splitFilter && !g_engineOff.load() && sfilt::g_state.load() >= 0 && !sfilt::Live()) ||
           (sfilt::g_disabled.load() && sfilt::g_attached.load())))
        ApplySplitFilter(g_cfg.splitFilter && !g_engineOff.load());
      // Srv tail trim: waits for dx11backend; detaches after a verify mismatch.
      if (!po && !g_benchRunningFlag.load() &&
          ((g_cfg.srvTailTrim && !g_engineOff.load() && srvtrim::g_state.load() == 0) ||
           (srvtrim::g_disabled.load() && srvtrim::g_patched.load())))
        ApplySrvTailTrim(g_cfg.srvTailTrim && !g_engineOff.load());
      // FX Apply repeat counter / lean Apply ([D3D] FxApplySkip): waits for dx11backend.
      if (!po && !g_benchRunningFlag.load() && g_cfg.fxApplySkip && !g_engineOff.load() && !fxskip::Hooked() &&
          fxskip::g_state.load() == 0)
        ApplyFxApplySkip(g_cfg.fxApplySkip, g_cfg.fxApplySkipVerify, g_cfg.fxApplySkipVerifyEvery);
    }
    // Re-read the Quad-Views-Foveated edge smoothing every 10 s once quad views run.
    static ULONGLONG lastQv = 0;
    if (g_firstQuadQpc.load() && now - lastQv >= 10000) {
      lastQv = now;
      bool loaded = GetModuleHandleW(L"XR_APILAYER_MBUCCHIA_quad_views_foveated.dll") != nullptr;
      static int lastLoaded = -1;
      if (static_cast<int>(loaded) != lastLoaded) {
        lastLoaded = loaded;
        g_qvfrLoaded = loaded;
        Log("compositor: %s, keep=%.2f",
            loaded ? "Quad-Views-Foveated layer" : "runtime native quad views (QVFR not loaded)",
            EffectiveKeep());
      }
      // The QVFR log is read whole: every 10 s only while [Cull] Enabled can use the value (EffectiveKeep); with the cull
      // off the smoothing is only shown in log lines, so one read per session of that log is enough (overhead audit
      // 2026-12-08, item 12). The read repeats while the first one found no value.
      static bool smoothingRead = false;
      const bool wantSmoothing = g_enabled.load() || g_cfg.enabled || !smoothingRead;
      double sm = loaded && wantSmoothing ? ReadQvfrSmoothing() : -1.0;
      if (loaded && wantSmoothing && sm >= 0) smoothingRead = true;
      if (sm >= 0 && sm != g_qvSmoothing.load()) {
        g_qvSmoothing = sm;
        Log("qvfr: edge smoothing %.2f -> excluded focus area %.0f%% x %.0f%% of each focus view", sm,
            EffectiveKeep() * 100, EffectiveKeep() * 100);
      }
    }
    // Motion profile: run_motion.flag (next to the DLL or the dev ini) records
    // MotionSeconds of per-frame cost by head speed. Two beeps = start (move
    // your head, look around, pan the camera), three beeps = done.
    static ULONGLONG motionEnd = 0;
    static ULONGLONG lastMotionFlag = 0;
    if (now - lastMotionFlag >= 1000) {
      lastMotionFlag = now;
      std::wstring mflag = g_dir + L"run_motion.flag";
      std::wstring mdev = g_devDir.empty() ? std::wstring() : g_devDir + L"run_motion.flag";
      if (!mdev.empty() && GetFileAttributesW(mdev.c_str()) != INVALID_FILE_ATTRIBUTES) mflag = mdev;
      if (!po && !motionEnd && !g_benchRunningFlag.load() &&
          GetFileAttributesW(mflag.c_str()) != INVALID_FILE_ATTRIBUTES) {
        DeleteFileW(mflag.c_str());
        InstallDiagnostics();
        motion::g_counters = g_cfg.motionCounters;
        motion::Start(g_tscHz);
        posesweep::g_taxi = g_cfg.motionTaxi;
        if (g_cfg.motionSweep) posesweep::Start();
        partw::g_censusRequest = true;
        motionEnd = now + static_cast<ULONGLONG>(std::max(5, g_cfg.motionSeconds)) * 1000;
        Log("motion: recording %d s", std::max(5, g_cfg.motionSeconds));
        Chime(800, 90);
        Chime(1200, 90);
      }
    }
    // Optional CPU profile during the synthetic sweep: from 8 s with MotionTaxi=1 (the
    // forward slide), else at 69 s (after the yaw phases; the sweep no longer slides).
    static ULONGLONG motionStart = 0;
    static bool motionProfiled = false;
    if (motionEnd && !motionStart) {
      motionStart = now;
      motionProfiled = false;
    }
    if (motionEnd && g_cfg.motionSweep && g_cfg.motionProfile && !motionProfiled &&
        now - motionStart >= (g_cfg.motionTaxi ? 8000u : 69000u) &&
        !prof::g_running.load()) {
      motionProfiled = true;
      HANDLE t = CreateThread(nullptr, 0, qvexit::Thread<ProfileThread>, nullptr, 0, nullptr);
      if (t) CloseHandle(t);
    }
    if (!motionEnd) motionStart = 0;
    if (motionEnd && now >= motionEnd) {
      motionEnd = 0;
      posesweep::Stop();
      motion::StopAndReport();
      for (int k = 0; k < 3; ++k) Chime(1500, 90);
    }
    // Remote trigger: creating run_suite.flag next to the DLL starts the suite.
    static ULONGLONG lastFlag = 0;
    if (!po && now - lastFlag >= 1000) {  // PerceptionOnly: no engine toggle, profile or suite trigger
      lastFlag = now;
      ftl::TaskScope ts(ftl::kTFlags);
      // Remote kill switch: toggle_engine.flag (next to the DLL or the dev ini)
      // toggles every measured optimization, like the [Hotkeys] Toggle key.
      for (const std::wstring& tf : {g_dir + L"toggle_engine.flag",
                                     g_devDir.empty() ? std::wstring() : g_devDir + L"toggle_engine.flag"}) {
        if (!tf.empty() && GetFileAttributesW(tf.c_str()) != INVALID_FILE_ATTRIBUTES) {
          DeleteFileW(tf.c_str());
          ToggleEngine();
        }
      }
      // Remote trigger: run_profile.flag starts a CPU profile alone (no suite
      // phases, so no diagnostic hooks: the production-mode profile, R15 F4).
      for (const std::wstring& pf : {g_dir + L"run_profile.flag",
                                     g_devDir.empty() ? std::wstring() : g_devDir + L"run_profile.flag"}) {
        if (!pf.empty() && GetFileAttributesW(pf.c_str()) != INVALID_FILE_ATTRIBUTES) {
          DeleteFileW(pf.c_str());
          if (!g_benchRunningFlag.load()) {
            Log("profile: started by run_profile.flag");
            if (HANDLE t = CreateThread(nullptr, 0, qvexit::Thread<ProfileThread>, nullptr, 0, nullptr)) CloseHandle(t);
          }
        }
      }
      // GPU map ([GapDev] Enable, development only, default 0): gap_plan.txt next to the dev ini starts one run of
      // gap_run.h (the picture is wrong on purpose while a class is ablated). Never while a suite or bench runs.
      if (g_cfg.gapDev != gap::g_enabled.load()) {
        gap::g_enabled = g_cfg.gapDev;
        Log("gap: [GapDev] Enable=%d (DEVELOPMENT ONLY: draw classes and ablation, driven by gap_plan.txt next to the dev ini)",
            g_cfg.gapDev ? 1 : 0);
      }
      if (g_cfg.gapDev && !g_devDir.empty() && !gap::g_running.load() && !g_benchRunningFlag.load() &&
          GetFileAttributesW((g_devDir + L"gap_plan.txt").c_str()) != INVALID_FILE_ATTRIBUTES) {
        gap::g_planPath = g_devDir + L"gap_plan.txt";
        gap::g_running = true;
        if (HANDLE t = CreateThread(nullptr, 0, qvexit::Thread<gap::RunThread>, nullptr, 0, nullptr))
          CloseHandle(t);
        else
          gap::g_running = false;
      }
      std::wstring flag = g_dir + L"run_suite.flag";
      std::wstring devFlag = g_devDir.empty() ? std::wstring() : g_devDir + L"run_suite.flag";
      if (!devFlag.empty() && GetFileAttributesW(devFlag.c_str()) != INVALID_FILE_ATTRIBUTES) flag = devFlag;
      if (GetFileAttributesW(flag.c_str()) != INVALID_FILE_ATTRIBUTES) {
        DeleteFileW(flag.c_str());
        // PerceptionOnly runs no suite (StartBench returns): say so instead of a start that never reports.
        if (g_perceptionOnly.load()) {
          Log("suite: run_suite.flag ignored: Perception-only mode runs no test suite");
        } else if (!g_benchRunningFlag.load()) {
          Log("suite: started by run_suite.flag");
          StartBench();
        }
      }
    }
    static ULONGLONG lastXr = 0;
    if (now - lastXr >= 2000) {
      lastXr = now;
      ftl::TaskScope ts(ftl::kTXrState);
      const std::string xrState = XrSessionState();
      const bool focused = XrStateMeasurable(xrState);
      // The first poll only learns the state (g_xrFocused starts true): a session not focused yet at the start did
      // not leave FOCUSED and is no focus loss.
      static bool polled = false;
      const bool first = !polled;
      polled = true;
      if (g_xrFocused.exchange(focused) != focused) {
        if (!focused && !first) g_focusLosses++;
        Log("xr: session %s", focused ? "FOCUSED" : first ? "not FOCUSED yet" : "left FOCUSED (headset asleep or not worn)");
      }
    }
    // A5: forward pass split, one "fwd split:" line every [Suite] ForwardSplit s (0 = never installed).
    if (!po && g_cfg.suiteForwardSplit > 0) fwdsplit::Tick(now, g_cfg.suiteForwardSplit, g_quadFrame.load(), g_tscHz);
    if (now - lastCensus >= 10000) {
      lastCensus = now;
      ftl::TaskScope ts(ftl::kTCensus);
      uint64_t fr = g_quadFrame.load();
      CensusDump(fr - censusFrames0);
      // Recorders outside suites: every 10 s while on, one summary line each
      // ([Log] RecorderDetail=1: the full blocks, about 55 lines).
      if (shrec::g_on.load() && shrec::Ready() && !g_benchRunningFlag.load()) {
        if (g_cfg.recorderDetail)
          shrec::LogCounters("10 s", static_cast<double>(fr - censusFrames0));
        else
          shrec::LogSummary("10 s", static_cast<double>(fr - censusFrames0));
        shrec::ResetCounters();
      }
      if (gbrec::g_on.load() && gbrec::Ready() && !g_benchRunningFlag.load()) {
        if (g_cfg.recorderDetail)
          gbrec::LogCounters("10 s", static_cast<double>(fr - censusFrames0));
        else
          gbrec::LogSummary("10 s", static_cast<double>(fr - censusFrames0));
        gbrec::ResetCounters();
      }
      censusFrames0 = fr;
    }
    if (now - lastStats >= static_cast<ULONGLONG>(g_cfg.statsIntervalSec) * 1000) {
      double secs = (now - lastStats) / 1000.0;
      lastStats = now;
      ftl::TaskScope ts(ftl::kTStats);
      uint64_t calls = g_stats.calls.exchange(0);
      uint64_t q = g_stats.quadCalls.exchange(0);
      uint64_t pv = g_stats.patchedViews.exchange(0);
      uint64_t usq = g_stats.usQuad.exchange(0);
      uint64_t usa = g_stats.usAll.exchange(0);
      uint64_t pr = g_stats.periphRenderables.exchange(0);
      uint64_t fr = g_stats.focusRenderables.exchange(0);
      uint64_t mv = g_stats.maxViews.exchange(0);
      uint64_t sac = g_saccades.exchange(0);
      static uint64_t refreshPrev = 0;
      uint64_t tRefresh = timercache::RefreshesSince(&refreshPrev);  // R63: g_refreshes stays monotonic
      uint64_t shRend = g_shadowStats.shadowRend.exchange(0);
      uint64_t shFrames = g_shadowStats.frames.exchange(0);
      uint64_t shPlanes = g_shadowStats.planes.exchange(0);
      uint64_t shNoLight = g_shadowStats.skipNoLight.exchange(0);
      uint64_t shNoRecv = g_shadowStats.skipReceiver.exchange(0);
      if (calls == 0) continue;
      char classifyFaults[64] = "";  // only once the view classification faulted (HookCollect)
      if (const uint64_t cf = g_classifyFaults.load(std::memory_order_relaxed))
        snprintf(classifyFaults, sizeof(classifyFaults), " classify_faults=%llu%s", static_cast<unsigned long long>(cf),
                 g_classifyFaulted.load() ? " (latched off)" : "");
      Log("stats: %s%s boost=%s cull=%s engine=%s slabs=%s texdedupe=%s timer=%s refresh/s=%.0f keep=%.2f saccades/s=%.1f calls/s=%.1f quad/s=%.1f maxViews=%llu "
          "patched/quad=%.2f collect_ms/quad=%.3f collect_ms/s(all)=%.1f periph_rend/quad=%.0f "
          "focus_rend/quad=%.0f shadow=%s%s shadow_rend/quad=%.0f planes/frame=%.2f skips(light/receiver)=%llu/%llu%s",
          g_enabled.load() ? "ON" : "OFF", g_faulted.load() ? " FAULTED" : "",
          // HookCollect's own condition for the boost (scene layout verified, a plausible stock thread limit)
          (g_partitionBoost.load() && g_sceneLayout.load() == 1 && g_defaultThreadsMax.load() - 1u < 32u) ? "on" : "off",
          g_enabled.load() ? "on" : "off", g_engineOff.load() ? "off" : "on", g_allocSlabsOn.load() ? "on" : "off", g_texDedupeOn.load() ? "on" : "off", timercache::g_on.load() ? "cache" : "real", tRefresh / secs, EffectiveKeep(),
          sac / secs, calls / secs,
          q / secs, static_cast<unsigned long long>(mv), q ? double(pv) / q : 0.0,
          q ? usq / 1000.0 / q : 0.0, usa / 1000.0 / secs, q ? double(pr) / q : 0.0,
          q ? double(fr) / q : 0.0, g_shadowTight.load() ? "tight" : "dcs",
          g_shadowDebugInvert.load() ? "+invert" : "", q ? double(shRend) / q : 0.0,
          shFrames ? double(shPlanes) / shFrames : 0.0, static_cast<unsigned long long>(shNoLight),
          static_cast<unsigned long long>(shNoRecv), classifyFaults);
    }
  }
  Log("payload: worker stopped");
  return 0;
}

