namespace {
// The payload's worker thread, joined by DcsQvPayload_Stop.
HANDLE g_workerThread = nullptr;

// Sets g_stop and waits (bounded) until the worker has left its loop and no
// suite runs. Before this, Stop tore the features down while the worker could
// still be inside LoadConfig -> Apply*() -> Install(): a hook patched after
// the feature's Shutdown, possibly after the loader had started the next
// generation (then RestoreStale never restores it), left a stopped payload's
// hook live with its workers already joined. Both threads poll g_stop /
// g_benchAbort (worker every 50 ms, Install's Scene.dll wait every 500 ms);
// the bounds only guard against a thread stuck in DCS. Returns true when both
// are idle.
bool StopWorkerThreads(DWORD timeoutMs) {
  // g_stop before g_benchAbort: a suite starting right now clears g_benchAbort
  // and then checks g_stop (SuiteThread), so one of the two sees the stop.
  g_stop = true;
  g_benchAbort = true;
  bool idle = true;
  if (g_workerThread) {
    if (WaitForSingleObject(g_workerThread, timeoutMs) == WAIT_OBJECT_0) {
      CloseHandle(g_workerThread);
      g_workerThread = nullptr;
    } else {
      idle = false;
      Log("payload: worker did not stop within %lu ms; continuing the stop", timeoutMs);
    }
  }
  const ULONGLONG until = GetTickCount64() + timeoutMs;
  while (g_benchRunningFlag.load() && GetTickCount64() < until) Sleep(20);
  if (g_benchRunningFlag.load()) {
    idle = false;
    Log("payload: suite still running after %lu ms; continuing the stop", timeoutMs);
  }
  return idle;
}

// A mission ends or another one starts loading (the Lua hook's
// onSimulationStop / onMissionLoadBegin, through the loader): DCS is about to
// free the mission's objects (renderables, items, meshes), possibly without a
// frame-heap reset in between (no frame renders while it unloads). A new
// generation makes every recorder job in flight stale: its workers stop
// before their next read phase, and a fault that still slips in is contained
// per job (RecycledFilter) instead of latching the recorder off for the
// session (field report 0.5.5: "gbuffer recorder: disabled for this session
// (exception 0xc0000005 ...)" after a mission restart).
void OnMissionEvent(uint32_t event) {
  g_sceneChangeQpc.store(defrec::Qpc(), std::memory_order_release);
  g_frameHeapGen.fetch_add(1, std::memory_order_acq_rel);
  dlssv::life::NoteMissionEvent();  // R132: a DLSS release waits for N new evaluations of the newest set
  // R32: the cockpit symbology's learned record classes name heap objects of this mission: cleared by the render
  // thread at its next frame end; that frame moves no symbology.
  fixdepth::ckipd::ocpu::OnMissionEvent();
  // Option 3's ownship (CockpitTrueIpdOwnship): the locked exterior instance belongs to this mission; unlocked at
  // the render thread's next lock step / frame end, the next one locked on its own kOwnLockFrames later.
  fixdepth::ckipd::OwnOnMissionEvent();
  // R59: the helmet switch's material verdicts and instance sides name this mission's heap objects too.
  fixdepth::ckipd::HelmetOnMissionEvent();
  cascache::OnMissionEvent();  // R33: every held cascade is re-rendered at the next frame
  town::NoteMission();      // own terrain census: what it remembers is this mission's
  vitem::NoteMission();     // [Diag] VertItems: the same
  scopec::NoteMission();    // [Diag] TerrainItemsScope: the same
  trec::NoteMissionEvent();  // terrain recorder: records, plans and caches name this mission's objects
  thold::NoteMission();      // terrain item census: the frame with the event in it does not count
  eiskip::NoteMission();     // EmptyItemsSkip: ended for the session, its list is of this mission
  vrfx::NoteMissionEvent();  // R58: VrFx's G / DoF state belongs to the previous mission or aircraft
  vrfx::NoteMissionPhase(event == 2 || event == 3);  // regress-07: GazeDof's flight signal without Quad Views
  perfmon::g_missionEvents.fetch_add(1, std::memory_order_release);  // the governor's unproven step goes back
  w1::g_rearms.fetch_add(1, std::memory_order_relaxed);  // W1: the start guard again (without [Perception] SceneCutReset)
  eshd::NoteMissionEvent();  // early shaders: the pass caches belong to the previous scene's pass objects
  cpass::NoteMissionEvent();  // R77: so does the colour mode's eye-like adaptation
  fixdepth::cmask::sym::NoteMissionEvent();  // R95: the symbology's learnt HUD field / helmet extent: another aircraft
  fct::NoteMissionEvent(event);  // frame contract: an event (scene generation) at the render thread's next frame
  // R77: the recorders' texture tables hold references on this scene's textures: released at their next entry.
  gbrec::NoteMissionEvent();
  shrec::NoteMissionEvent();
  // regress-07: the ChainFast / ShaderFast identification windows open again while kinds are missing.
  chainfast::NoteMissionEvent();
  sfast::NoteMissionEvent();
  asubg::NoteMissionEvent();  // addsubobjects grid: read-backs in flight dropped, identification open again
  eolive::NoteMissionEvent();  // EmptyOracle: its references on DCS's buffers and shader objects go (levers audit E11)
  vbpin::NoteMissionEvent(event);  // VB pin: a load before its hook is in = billboard VBs it did not see
  vramc::NoteMissionEvent(event);  // G4: a [Suite] VramCount phase marks the load (one store; nothing else when off)
  Log("payload: %s; recorder jobs in flight are dropped",
      event == 2 ? "mission load begins" : event == 3 ? "local player changed slot" : "simulation stopped");
}

// DCS is shutting down (the Lua hook's exit finalizer, through the loader's
// DcsQvCull_Shutdown, before DCS frees its objects and closes the Lua state
// that loaded us). Every payload thread that polls DCS on its own stops
// touching DCS: the worker leaves its loop (perf/governor/scene-cut ticks,
// prefetch slot checks, fixation-depth ticks, the 1-s Apply retries, status
// publishing), suites and profiles abort, the D3D meter's refresher stops,
// recorder jobs in flight are dropped. Hooks stay installed and the payload
// stays mapped: DCS may still call them while it tears down, and they only
// pass through or read our own memory. Not a Stop: nothing is released and
// no slot is restored (D3D and DCS objects may already be gone). The timer
// cache keeps refreshing (DCS's shutdown waits may read that clock).
// Idempotent; called on the Lua thread (never under the loader lock).
bool QuiesceForExit(DWORD timeoutMs) {
  if (!qvexit::Begin()) return g_workerThread == nullptr;
  town::Quiesce();  // own terrain census: its hooks only pass on from here (no-op unless [OwnCensus] On runs)
  tslots::Quiesce(), titem::g_on = false, vitem::g_on = false;  // the shared terrain hook and [Diag] TerrainItems: the same
  thold::Quiesce();  // terrain item census: its hooks only pass on from here (no-op unless [TerrainHold] On runs)
  tride::Quiesce();   // the census beside the empty items lever: the same (no-op unless [TerrainHold] WithSkip runs)
  eiskip::Quiesce();  // EmptyItemsSkip: the same (no-op unless [RtMeasure] EmptyItemsSkip runs)
  Log("payload: DCS is shutting down; stopping the payload's threads (hooks stay in place)");
  dlssv::life::NoteNoMore("at DCS's shutdown");  // R132: no DLSS release from here on (the close set is never touched)
  g_frameHeapGen.fetch_add(1, std::memory_order_acq_rel);
  d3ds::g_stopRefresher = true;
  const bool idle = StopWorkerThreads(timeoutMs);
  audio::Quiesce(timeoutMs);  // its thread stops; ed_sound's call sites stay on our wrappers (they only read our memory)
  g_statusSink.Detach();  // stores 0: "not running" for the app's panel
  g_dualStatusSink.Detach();
  g_offPartsSink.Detach();
  Log("payload: quiesced for exit (%s)", idle ? "worker stopped" : "worker still busy");
  StopAsyncLog();  // R90: every queued line out now; the rest of the exit is synchronous
  return idle;
}
}  // namespace

#ifndef DCSQV_NO_ENTRY
// Payload entry points, called by the loader (loader.cpp).
extern "C" __declspec(dllexport) int DcsQvPayload_Start(const DcsQvLoaderApi* api) {
  if (!api || api->version != kDcsQvLoaderApiVersion) return 1;
  g_api = api;
  g_dir = api->dir;
  StartAsyncLog();  // R90: DCS threads' lines through the ring from here
  Log("payload: started");  // no build date or time here: they made every build of the same sources a different DLL
  HANDLE t = CreateThread(nullptr, 0, qvexit::Thread<WorkerThread>, nullptr, 0, nullptr);
  if (!t) return 2;
  g_workerThread = t;  // joined by DcsQvPayload_Stop
  audio::Start();      // binaural audio: its own control thread, only with [Audio] Binaural=1 (independent of the engine)
  return 0;
}

// The prefetch fix's replacements (0 = PrefetchVirtualMemory, 1 =
// GetProcAddress): lets a later payload generation recognize and take over
// slots this one still holds (prefetch_fix.h).
extern "C" __declspec(dllexport) void* DcsQvPayload_PrefetchHooks(unsigned which) {
  return which == 0 ? reinterpret_cast<void*>(&pffix::Replacement) : reinterpret_cast<void*>(&pffix::FixedGetProc);
}

// Optional export, called by the loader before DcsQvPayload_Start.
extern "C" __declspec(dllexport) void DcsQvPayload_SetStatusWord(std::atomic<uint64_t>* word) {
  g_statusSink.Attach(word);
}
// Optional export, called by the loader before DcsQvPayload_Start: the dual
// camera status word (DcsQvCull_DualCameraStatus, loader_api.h).
extern "C" __declspec(dllexport) void DcsQvPayload_SetDualCameraStatusWord(std::atomic<uint64_t>* word) {
  g_dualStatusSink.Attach(word);
}
// Optional export, called by the loader before DcsQvPayload_Start: the parts-off word (DcsQvCull_OffParts,
// status_word.h; GitHub #73).
extern "C" __declspec(dllexport) void DcsQvPayload_SetOffPartsWord(std::atomic<uint64_t>* word) {
  g_offPartsSink.Attach(word);
}

// Optional exports for the loader's Lua callbacks (loader_api.h).
extern "C" __declspec(dllexport) int DcsQvPayload_Quiesce(uint32_t timeoutMs) {
  return QuiesceForExit(timeoutMs) ? 1 : 0;
}
extern "C" __declspec(dllexport) void DcsQvPayload_MissionEvent(uint32_t event) { OnMissionEvent(event); }
// R51 VrFx GVision: the ownship's acceleration in G (body axes; y = normal load), from the Lua hook's
// onSimulationFrame (Export LoGetAccelerationUnits) through the loader's DcsQvCull_GLoad.
extern "C" __declspec(dllexport) void DcsQvPayload_GLoad(float gx, float gy, float gz, double modelTime) {
  fct::NoteLuaSim(modelTime);  // frame contract's official cross-check ([Contract] LuaCrossCheck; no-op unless on)
  vrfx::NoteG(gx, gy, gz, modelTime);
}
// R90 F7: whether the G samples are used at all ([VrFx] GVision on). The Lua hook's onSimulationFrame asks
// first (loader export DcsQvCull_GLoadWanted) and returns before any Export call or allocation when not.
extern "C" __declspec(dllexport) int DcsQvPayload_GLoadWanted() {
  return vrfx::g_wantGv.load() || fct::g_luaWant.load(std::memory_order_relaxed) ? 1 : 0;
}
// Depth boost's low-altitude gate (altitude_export.h): the ownship's height above the ground from the Lua hook's
// onSimulationFrame (Export LoGetAltitudeAboveGroundLevel) through the loader's DcsQvCull_Agl, and whether the hook
// should ask DCS for it at all ([Perception] AltitudeExport; loader export DcsQvCull_AglWanted).
extern "C" __declspec(dllexport) void DcsQvPayload_Agl(double aglM) { qvagl::Note(aglM); }
extern "C" __declspec(dllexport) int DcsQvPayload_AglWanted() { return qvagl::g_wanted.load() ? 1 : 0; }

// Cockpit space (docs/COCKPIT_SPACE.md 8.3), through the loader's DcsQvCull_Audio* Lua callbacks: whether the hook
// should ask DCS at all (3D audio and the space on), the player's unit type, and the canopy / camera state.
extern "C" __declspec(dllexport) int DcsQvPayload_AudioWanted() { return audio::g_luaWanted.load() ? 1 : 0; }
extern "C" __declspec(dllexport) void DcsQvPayload_AudioAircraft(const char* typeName) { audio::LuaAircraft(typeName); }
extern "C" __declspec(dllexport) void DcsQvPayload_AudioState(double canopy, int canopySource, int inside) {
  audio::LuaState(canopy, canopySource, inside);
}

// After Stop the loader keeps this payload's IAT and vtable hooks patched
// until the next generation repoints each slot (one at a time, from its
// worker) or RestoreStale puts the original back. Hooks that keep per-thread
// state keyed on this payload's own counters must then pass straight through:
// the frame heap and model allocator slabs are keyed on generations that only
// this payload's reset hooks bump. Once the new payload has hooked a reset
// slot but not yet the matching get/alloc slot, a reset no longer bumps the
// old generation, and the old hook served a pre-reset slab that the original
// then handed out again (two objects at one address).
// The stock collect-thread limit back into DCSScene (a fault, e.g. the scene gone at DCS's exit, is contained).
void SehRestoreThreadsMax(void* scene, uint32_t v) {
  __try {
    *reinterpret_cast<volatile uint32_t*>(static_cast<uint8_t*>(scene) + kSceneCollectThreadsMax) = v;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}

void PassThroughAfterStop() {
  // Timer cache, task-queue clock, frame heap, alloc slabs, big pages, partition boost (worker.inc, shared with the
  // worker's fault handler).
  LeftoverHooksPassThrough();
  // DCS's stock collect-thread limit goes back now, so the next payload records the stock value as DCS's default
  // (not our boosted 8 or a CollectThreadsMax override).
  const uint32_t def = g_defaultThreadsMax.load();
  if (void* scene = g_scene.load(); scene && g_sceneLayout.load() == 1 && def >= 1 && def <= 32)
    SehRestoreThreadsMax(scene, def);
}

extern "C" __declspec(dllexport) void DcsQvPayload_Stop() {
  Log("payload: stopping");
  g_statusSink.Detach();  // stores 0; this payload never writes the word again
  g_dualStatusSink.Detach();
  g_offPartsSink.Detach();
  // Worker and suite out first: neither may install a hook after the
  // Shutdown calls below (bounded wait, see StopWorkerThreads).
  const bool workerIdle = StopWorkerThreads(15000);
  d3dsubw::Stop();  // f7 [D3D] SubmitThread: closed and out before any section's hook (NGX, OpenXR, Present) goes
  audio::Stop();  // binaural audio: owned voices faded back to DCS's panning, ed_sound's call sites restored
  if (workerIdle) perfmon::Shutdown();  // the render-thread handle and our adapter reference (worker-owned)
  if (workerIdle) tplace::Shutdown();   // R39: our threads' previous affinity masks back (worker-owned)
  ftl::Shutdown(workerIdle);            // R52 timeline: OpenXR dispatch and device create slots back (no-op unless used)
  // Prefetch fix: every slot still ours back to the real kernel function,
  // in-flight calls drained (the module is pinned: copies stay callable).
  pffix::Uninstall(2000);
  d3dproxy::ModNotifyStop();  // the module scan's load notification out (its callback is in this module), not again
  resolve::unload::Stop();    // the resolver's unload notification out (its callback is in this module), not again
  threadtune::Restore();
  allocslab::Invalidate();
  posesweep::Release();  // hold and sweep off, xrLocateViews back to pass-through
  dlssv::Stop();         // R122: CreateFeature (and GetSetting) hooks back to pass-through (no-op unless used)
  ftwin::Shutdown();     // R123: focus twin hooks out, its workers joined (no-op unless used)
  pepl::Shutdown();      // per-eye pass live captures: callbacks out (no-op unless a capture ran)
  vrsp::Shutdown();      // R139: VRS probe state cleared, callbacks and hooks out, surfaces released (no-op unless used)
  d3ds::Uninstall();
  pdev::Uninstall();    // [General] PerceptionOnly: DX11Renderer::draw back to DCS's if the first draw never came
  srvspan::Shutdown();  // restores the ApplyShaderBlock call sites if a count was running
  srvtrim::Shutdown();  // the same two call sites back to stock if the trim was on
  thold::Shutdown();    // terrain item census: slots back (no-op unless [TerrainHold] On ran)
  tride::Shutdown();    // [TerrainHold] WithSkip: the slot back to the lever's observer (no-op unless it ran)
  eilever::Shutdown();  // [D3D] EmptyItemSkip: its hooks out (no-op unless it ran)
  eiskip::Shutdown();   // EmptyItemsSkip: slots back (no-op unless it ran)
  trec::Shutdown();     // terrain rec observe: its vtable slots back (no-op unless [TerrainRec] Observe ran)
  tcen::Shutdown();     // terrain census: its vtable slots back (no-op unless [TerrainCensus] On ran)
  laterun::Shutdown();  // [D3D] LateDrawRuns: both slots back, a pass in it waited for (no-op unless it ran)
  fxskip::Shutdown();   // A3: SPassBlock Apply slot back to stock (no-op unless [D3D] FxApplySkip was on)
  plod::Shutdown();     // stock LOD tables back, view callback and vt[24] hook out (no-op unless used)
  rtm::Shutdown();      // rt-audit measurement round: the counters' hooks to pass-through
  cascache::Shutdown(); // R33 cascade cache: SceneRender slot and the innermost execute out, textures released (no-op unless used)
  tviews::Shutdown();   // 0.7 three views: disengaged, CSSetConstantBuffers entry and CS bind callback out (no-op unless used)
  fixdepth::Shutdown(); // depth callback out and drained, worker joined, D3D objects and file mappings released
  if (!fixdepth::g_keptInside.load()) cpass::Shutdown();  // R42: our shaders and buffers (the draw hooks are out with fixation depth)
  if (!fixdepth::g_keptInside.load()) starsz::Shutdown();  // [Color] StarSize: the same
  w1::Shutdown();       // W1: held-back water passes flushed by the render thread, the pass intercept out
  wmerge::Shutdown();   // F9: the sample add back to pass-through, the frustum tap out (no-op unless used)
  ShutdownContract();   // frame contract: taps out, render side drained, block closed (no-op unless [Contract] Enable ran)
  cbshare::Uninstall();  // [Suite] CbShareCount: FX Apply's slot back (no-op unless used)
  ShutdownDiag();       // [Diag] instruments: boundary callback, terrain hooks, queries, ETW provider out (no-op unless used)
  town::Shutdown();     // own terrain census: its slots back (no-op unless [OwnCensus] On ran)
  tslots::Uninstall();  // the terrain item slots back, after their observer (no-op unless used)
  gap::Stop();          // GPU map ([GapDev], development only): nothing ablated any more; its draw hooks leave with gpt's
  gpt::Shutdown();      // GPU pass timing's context-table hooks and xrEndFrame hook, if a phase was running
  cubeov::Shutdown();    // [D3D] CubeOverlap: its callbacks on ShaderFast's hook out, after the run under way (no-op unless used)
  asubg::Shutdown();     // addsubobjects grid: its callbacks on ShaderFast's hook and its setter hooks out (no-op unless used)
  sfast::Shutdown();     // R36: Dispatch hook out, identified kernels and variants released (no-op unless used)
  nighttone::Shutdown(); // R37: tone mapper fields and exposure bias back, addToneMappingPass import back (no-op unless used)
  chainderive::Shutdown(); // audit A2/B4 census: callbacks out, analysis thread stopped (no-op unless used)
  pcensus::Shutdown();     // audit B6 periphery census: boundary callback and table arms out (no-op unless used)
  shcat::Shutdown();       // f7 [Diag] ShaderCatalog: observers and HS / DS hooks out, writer joined (before the record goes)
  eshd::Shutdown(), vfix::Shutdown();  // 0.7 early shaders: boundary callback, draw arms, creation record out, objects released
  chainfast::Shutdown(); // R34: CSSetShader and CreateComputeShader hooks out, kernel pairs released (no-op unless used)
  pflush::Shutdown();   // pass flush callback and xrBeginFrame hook out, our context reference released
  clipwatch::Uninstall();  // terrain tiles watch: its CreateTexture2D entry out (no-op unless installed)
  vbpin::Shutdown();    // VB pin: its CreateBuffer entry out of the shared device table (no-op unless installed)
  vramc::Shutdown();    // the VRAM count's device create hooks, if a phase was running
  sfilt::Shutdown();    // call sites, FX call-table entries and context table back to stock
  jointail::Shutdown();
  shadowrec::Shutdown();  // chained pointers and class slots back before batching's own shutdown
  fwdsplit::Shutdown();  // A5 forward split: slot 19, override, render observer, TerrainObject slots out (no-op unless on)
  fwdreccount::Shutdown();  // forward S0: SimplePassData slot 19, chain, class slots, sort observer out
  gbreccount::Shutdown();  // G-buffer S0 chain, class slots, sort observer (and its own sort patch) out
  // Each Shutdown below reports whether it drained its passes; if one did
  // not, shadow_inst's VS objects and results (which they read) stay alive.
  bool drained = gbrec::Shutdown();  // G-buffer recorder chain out, its workers joined (before the shadow recorder's sort sites)
  drained &= shrec::Shutdown();      // recorder chain out, its worker joined, before batching's shutdown
  PassThroughAfterStop();  // timer cache, frame heap and alloc slabs: our leftover hooks pass through
  timercache::g_stopUpdater = true;
  const bool gbDrained = gbbatch::Shutdown(drained);  // G-buffer batching callbacks first (the recorder uses its context)
  if (gbDrained) gbverify::Shutdown();  // else a pass (maybe inside Verify) still uses its copies
  drained &= gbDrained;
  directupload::Shutdown();  // waits for mapped pages to be restored; before the update hook goes
  parupload::Shutdown();
  drained &= shadowbatch::Shutdown();  // unhooks the batching callbacks before the VS objects go
  shadowinst::Shutdown(drained);  // joins the compile workers, then releases our VS objects (if nothing still reads them)
  StopAsyncLog();  // R90: the queued lines out; the next payload starts its own writer
}
#endif
