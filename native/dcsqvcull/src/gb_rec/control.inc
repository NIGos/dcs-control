// Install, shutdown, statistics lines, the stock reasons of a view profile
// Part of gb_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Install / teardown
// ---------------------------------------------------------------------------
bool Compiled(void* shader, uint64_t tech) {
  const shadowinst::MapEntry* e = shadowinst::FindEntry(shader, tech, 0);
  return e && e->result && e->kind == shadowinst::kKindGb;
}
bool VsCurrent(void* shader, uint64_t tech, const void* vs) {
  const shadowinst::MapEntry* e = shadowinst::FindEntry(shader, tech, 0);
  return e && e->dcsVs && e->dcsVs == vs;
}
bool CbUsed(void* shader, uint64_t tech, uint64_t out[2]) { return shadowinst::CbUsedDwords(shader, tech, 0, out); }
int BlendOf(uint8_t* shader) { return gbreccount::ReadBlendRaw(shader); }

// Slot s's job and caster-list buffer, allocated on first use (the
// installing thread, or the render thread when the scope grows).
bool EnsureSlot(int s) {
  Slot& sl = g_slot[s];
  if (!sl.stockList) {
    sl.stockList = static_cast<void**>(
        VirtualAlloc(nullptr, (kMaxItems + 2) * sizeof(void*), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!sl.stockList) return false;
  }
  if (!sl.job) {
    if (!(sl.job = NewJob())) return false;
    g_jobPub[s].store(sl.job, std::memory_order_release);
  }
  return true;
}

bool EnsureSlots() {
  const uint32_t scope = g_scope.load();
  for (int s = 0; s < kSlots; ++s)
    if (OrdinalOfSlot(scope, s) >= 0 && !EnsureSlot(s)) return false;
  return true;
}

// Slots with workers and workers per slot: 4 x 3, or 8 x 2 with the cockpit
// slots (the pool has at most defrec::Pool::kMaxWorkers = 16; R24 crash).
void PoolShape(bool cockpitSlots, int* slots, int* threads) {
  *slots = cockpitSlots ? kSlots : kScopeSlots;
  *threads = kThreads;
  while (*slots * *threads > defrec::Pool::kMaxWorkers && *threads > 1) --*threads;
}

// GraphicsCore's collection descriptors as R24 2 reads them, found and verified by content (update-robust S7d:
// gbpass::Collections, resolve/manifest_gen.h kLeverGBufferCollections; this was a fixed 2.9.30 / 2.9.32 RVA + hash
// check): the layout learnt from the code must be the one this recorder reads. nullptr or why not (then executions
// are taken by plain ordinal).
const char* CollBuildWhy(uint8_t* gc) {
  gbpass::CollLayout c;
  if (const char* why = gbpass::Collections(gc, &c)) return why;
  const gbpass::CollLayout r24;
  if (c.descriptors != r24.descriptors || c.stride != r24.stride || c.tag != r24.tag || c.nodeIndex != r24.nodeIndex ||
      c.vectors != r24.vectors || c.contextBytes != r24.contextBytes)
    return "GraphicsCore's collection descriptors differ from R24's";
  return nullptr;
}

// Installed on first use; false = not now (retried every second by main.cpp)
// or unavailable (g_state -1, logged once).
bool Install() {
  if (g_state.load() != 0) return g_state.load() > 0;
  if (gbreccount::g_chained.load()) return false;  // the S0 counter phase owns the chain right now
  if (shrec::g_sortBorrowed.load()) return false;
  if (shadowinst::g_state.load() != 1 || !shadowinst::g_gbInstalled.load() || !shadowinst::g_device) return false;
  auto fail = [](const char* why) {
    Log("gbuffer recorder: %s; unavailable", why);
    g_state = -1;
    // Latched off and Shutdown frees nothing unless ready: free what this
    // attempt allocated (jobs ~20 MB each, stock lists, tables) and its
    // context/device references. No worker runs here (pool stopped or not
    // started), and nothing is chained yet.
    for (auto& p : g_jobPub) p.store(nullptr);
    for (Slot& sl : g_slot) {
      FreeJob(sl.job);
      if (sl.stockList) VirtualFree(sl.stockList, 0, MEM_RELEASE);
      sl.stockList = nullptr;
    }
    FreeTables(g_tab);
    FreeTables(g_tabOld);
    g_plan = shrec::CompactPlan();
    FreeTex(g_tex);
    SafeRel(g_ctx);
    SafeRel(g_dev);
    return false;
  };
  if (!gbpass::Install()) {
    if (gbpass::g_state < 0) return fail("G-buffer pass execute not hooked (GraphicsCore build)");
    return false;
  }
  if (!shadowbatch::InstallRenderer()) {
    if (shadowbatch::g_rendererState < 0) return fail("DX11Renderer not matched");
    return false;
  }
  auto* ng = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"NGModel.dll"));
  auto* dx = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"dx11backend.dll"));
  auto* md = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"ModelDesc.dll"));
  if (!ng || !dx || !md) return false;
  if (const char* why = gbbatch::VerifyBuild(ng, dx, md)) return fail(why);
  if (gbbatch::RendererGettersWhy(dx, shadowbatch::g_rendererVtbl))
    return fail("DX11Renderer frame-buffer/viewport getters do not match this build");
  ID3D11Device* dev = shadowinst::RecorderDevice();
  if (!dev) return fail("DCS's device is a wrapper with no d3d11 device known under it");
  if (dev != shadowinst::g_device && d3dproxy::LoadedAddons() != d3dproxy::kNoAddon)
    return fail("the VREM add-on of ReShade follows the cockpit's G-buffer draws");
  if (shadowinst::g_deviceSingleThreaded) return fail("the D3D11 device is single-threaded");
  const defrec::Caps caps = defrec::QueryCaps(dev);
  // Driver command lists: offset windows; else, with [Model] RecordersEmulatedLists=1, plain buffers by UpdateSubresource.
  const defrec::CbMode cbMode = defrec::RecorderMode(caps);
  if (cbMode == defrec::CbMode::kAuto || !caps.device1 || (cbMode == defrec::CbMode::kOffsets && !caps.cbOffsetting))
    return fail(defrec::DescribeCapsFailure(dev, caps));
  if (!gbverify::Install()) return fail("the G-buffer verifier could not start");
  if (!gbbatch::g_ctx) shadowinst::g_device->GetImmediateContext(&gbbatch::g_ctx);  // the verifier's context (released by gb_batch)
  if (!AllocTables(g_tab) || !AllocTex(g_tex, 1u << 14)) return fail("no memory for the tables");
  ResetProbeLean();  // the probe memo and back-offs start empty
  if (!EnsureSlots()) return fail("no memory for the jobs");
  g_env.srVt = ng + gbcount::SrVtblRva(ng);
  g_env.modelVt = gbcount::g_modelMatVtbl;
  g_env.shaderVt = dx + shadowtex::g_at.shader;
  g_env.globals = reinterpret_cast<uint8_t* const*>(ng + shadowtex::g_at.globals);
  for (int c = 0; c < gbbatch::kPropClasses; ++c) {
    g_env.propVt[c] = md + gbbatch::g_place.prop[c];
    g_env.propBytes[c] = gbbatch::kProps[c].bytes;
  }
  g_env.setResource = dx + gbbatch::g_place.setResource;
  g_env.evalAnim = reinterpret_cast<EvalAnimFn>(ng + gbbatch::g_place.evalAnim);
  g_env.compiled = &Compiled;
  g_env.vsCurrent = &VsCurrent;
  g_env.cbUsed = &CbUsed;
  g_env.blend = &BlendOf;
  g_env.tex.texVtbl = dx + shadowtex::g_at.tex;
  g_env.tex.inner[0] = dx + shadowtex::g_at.innerFile;
  g_env.tex.inner[1] = dx + shadowtex::g_at.innerArray;
  g_env.tex.inner[2] = dx + shadowtex::g_at.innerDummy;
  if (!shrec::InitInnerRt(dx)) Log("gbuffer recorder: render-target textures not supported (dx11backend's class not as analysed)");
  g_env.tex.getDesc = reinterpret_cast<gbbatch::GetDescFn>(dx + shadowtex::g_at.getDesc);
  g_env.tex.compat = reinterpret_cast<gbbatch::CompatFn>(dx + shadowtex::g_at.compat);
  for (auto*& p : g_frontVtbl) p = reinterpret_cast<void*>(&LoopNop);
  for (auto*& p : g_execVtbl) p = reinterpret_cast<void*>(&LoopNop);
  g_frontVtbl[1] = reinterpret_cast<void*>(&FrontVt1);
  g_execVtbl[1] = reinterpret_cast<void*>(&ExecVt1);
  for (int s = 0; s < kSlots; ++s) {
    g_slot[s].front = {g_frontVtbl, s, -1};
    for (int k = 0; k < kMaxSegments; ++k) g_slot[s].exec[k] = {g_execVtbl, s, k};
  }
  // Execution identity (R24 2): the collection descriptors as analysed, else plain ordinals.
  const char* collWhy = CollBuildWhy(reinterpret_cast<uint8_t*>(GetModuleHandleW(L"GraphicsCore.dll")));
  g_collOk = !collWhy;
  const char* idWhy = g_byOrdinal.load() ? "[Model] GBufferRecorderByOrdinal=1" : collWhy;
  g_idMode = !idWhy;
  // Cockpit slots: by identity, or by view volume under plain ordinals (CockpitSlotByVolume); both read the
  // collection descriptors.
  PoolShape(g_cockpit.load() && g_collOk, &g_poolSlots, &g_threads);
  if (g_cockpit.load() && !g_collOk) {
    Log("gbuffer recorder: cockpit executions need the collection descriptors (%s); cockpit items are recorded only "
        "in scoped executions", collWhy);
  }
  defrec::PoolConfig pc;
  pc.workers = g_poolSlots * g_threads;
  pc.cb.mode = cbMode;
  pc.priority = THREAD_PRIORITY_NORMAL;
  pc.name = "gbuffer recorder";
  if (!g_pool.Start(dev, pc)) return fail("its workers did not start");
  defrec::OpenRetire();  // small RT 2: hand-overs accepted again (a Shutdown closed the queue)
  if (g_pool.Workers() < g_poolSlots * g_threads) {
    g_pool.Stop();
    return fail("fewer workers than slots x threads");
  }
  if (g_pool.At(0).ring.Mode() != cbMode) {
    g_pool.Stop();
    return fail("constant-buffer offsets unavailable on the worker contexts");
  }
  if (!caps.commandLists)
    Log("gbuffer recorder: no driver command lists; RecordersEmulatedLists on (ini key or flag file): recording on the runtime's "
        "emulated lists (constant buffers by UpdateSubresource, no offsets; checked on WARP and a Radeon RX 7900 XTX)");
  dev->GetImmediateContext(&g_ctx);
  g_dev = dev;
  g_dev->AddRef();
  // RenderGraph::render entry: shadow batching's import hook, ours if absent.
  g_ownRenderHook = false;
  if (!shadowbatch::g_renderSlot && !shadowbatch::g_renderSlot2) g_ownRenderHook = shadowbatch::InstallRenderHook();
  if (!shadowbatch::g_renderSlot && !shadowbatch::g_renderSlot2) {
    g_pool.Stop();
    return fail("RenderGraph::render entry not hooked");
  }
  // Jobs start when their vector is final (Scene's sort), else at render entry.
  const bool wasPatched = shrec::g_sortPatched;
  const bool early = shrec::EnsureSortHook();
  g_ownSort = early && !wasPatched;
  shrec::g_sortObserver2 = &OnSorted;
  g_renderTid = shadowbatch::g_renderThread ? shadowbatch::g_renderThread : ptiming::g_topTid.load();
  g_prevWrap = gbpass::g_wrap.load();
  g_prevOverride = gbcount::g_override.load();
  g_prevObserver = shadowbatch::g_renderObserver.load();
  gbpass::g_wrap = &Wrap;
  gbcount::g_override = &Override;
  shadowbatch::g_renderObserver = &OnRender;
  g_chained = true;
  g_state = 1;
  Log("gbuffer recorder: ready (scope 0x%x: executions by ordinal bits 0-15, A2C bit 16; %d workers; DCS's G-buffer "
      "loop runs over [front, residual items, one exec entry per segment]; island %u, at most %d segments; wait "
      "budget %u us; jobs start %s)",
      g_scope.load(), g_poolSlots * g_threads, g_island.load(), static_cast<int>(g_maxSeg.load()), g_waitUs.load(),
      early ? "when Scene's sort finishes their vector" : "at RenderGraph::render entry");
  Log("gbuffer recorder: executions %s; cockpit %s",
      g_idMode ? "bound by identity (shading model, viewport tag, rank) from a base frame's ordinals"
               : "by plain ordinal",
      g_cockpit.load() ? (g_poolSlots > kScopeSlots ? "on (items and the scoped views' cockpit executions)"
                                                    : "on (items only)")
                       : "off");
  PollStateDump();
  return true;
}

bool Ready() { return g_state.load() == 1 && !g_disabled.load(); }

// True when its objects were released (false: left alive, still in use).
bool Shutdown() {
  g_shutdown = true;
  g_on = false;
  if (g_chained.exchange(false)) {
    gbpass::WrapFn w = &Wrap;
    gbpass::g_wrap.compare_exchange_strong(w, g_prevWrap);
    gbcount::OverrideFn o = &Override;
    gbcount::g_override.compare_exchange_strong(o, g_prevOverride);
    shadowbatch::RenderObserverFn ob = &OnRender;
    shadowbatch::g_renderObserver.compare_exchange_strong(ob, g_prevObserver);
    shrec::SortObserverFn so = &OnSorted;
    shrec::g_sortObserver2.compare_exchange_strong(so, nullptr);
  }
  if (g_state.load() != 1) return true;
  for (int i = 0; i < 400 && (g_inside.load() != 0 || shrec::g_sortInside.load() != 0); ++i) Sleep(5);
  for (Slot& sl : g_slot)
    if (sl.job) {
      int st = kStartArmed;
      sl.job->startState.compare_exchange_strong(st, kStartAbort);
      defrec::Signal(sl.job->start, sl.job->startMark);
      ReleaseHelpers(*sl.job, true);
    }
  // A pass still inside after the wait may be in TakeList/Wait on the pool:
  // stopping it then (Teardown releases lists and contexts) raced the render
  // thread (double Release). Leave everything alive instead.
  // The same for a sort call (DCS's pool thread) that may still hold a Job* (OnSortedBody).
  const bool busy = g_inside.load() != 0 || shrec::g_sortInside.load() != 0;
  const bool stopped = !busy && g_pool.Stop();
  defrec::CloseRetire();  // small RT 2: no more hand-overs (a pass still inside releases its own), the queue released
  if (g_ownSort && shrec::g_state.load() != 1) {
    if (!shrec::PatchSortSites(false)) Log("gbuffer recorder: WARNING could not restore Scene's sort call sites");
    if (shrec::g_sortStub)
      reinterpret_cast<std::atomic<void*>*>(shrec::g_sortStub + 16)->store(reinterpret_cast<void*>(shrec::g_sortOrig));
  }
  g_ownSort = false;
  if (g_ownRenderHook && shadowbatch::g_state.load() != 1) {
    if (shadowbatch::g_renderSlot)
      UnhookSlot(shadowbatch::g_renderSlot, reinterpret_cast<void*>(shadowbatch::g_origRender));
    if (shadowbatch::g_renderSlot2)
      UnhookSlot(shadowbatch::g_renderSlot2, reinterpret_cast<void*>(shadowbatch::g_origRender));
    shadowbatch::g_renderSlot = nullptr;
    shadowbatch::g_renderSlot2 = nullptr;
  }
  g_ownRenderHook = false;
  if (!stopped || g_inside.load() != 0 || shrec::g_sortInside.load() != 0) {
    Log("gbuffer recorder: a pass, a worker or a sort call was still running at unload; its objects are left alive");
    return false;
  }
  for (auto& p : g_jobPub) p.store(nullptr);
  for (Slot& sl : g_slot) {
    FreeJob(sl.job);
    for (auto*& p : sl.learn.rtv) SafeRel(p);
    SafeRel(sl.learn.dsv);
    for (auto& row : sl.learn.pool)
      for (auto*& p : row) SafeRel(p);
    sl.learn = Learned();
    for (auto& row : sl.ours)
      for (auto*& p : row) SafeRel(p);
    memset(sl.oursBytes, 0, sizeof(sl.oursBytes));
    if (sl.stockList) VirtualFree(sl.stockList, 0, MEM_RELEASE);
    sl.stockList = nullptr;
  }
  FreeTables(g_tab);
  FreeTables(g_tabOld);  // no job runs: nothing reads the replaced tables either
  ResetProbeLean();
  g_plan = shrec::CompactPlan();
  FreeTex(g_tex);
  PollStateDump();  // the queued lines
  free(g_dumpSeen);
  g_dumpSeen = nullptr;
  g_dumpSeenCount = 0;
  SafeRel(g_ctx);
  SafeRel(g_dev);
  g_state = -1;
  return true;
}

void ResetCounters() {
  for (Slot& sl : g_slot) {
    Stat& s = sl.st;
    s.passes = s.partial = s.segs = s.items = s.recorded = s.draws = s.jobs = s.jobsUsed = s.refused = 0;
    for (auto& a : s.passReason) a = 0;
    for (auto& a : s.segReason) a = 0;
    for (auto& a : s.itemReason) a = 0;
    s.cbBytes = s.vt23 = s.segPlanned = 0;
    s.buildNs = s.recordNs = s.waitNs = s.waitMaxNs = s.frontNs = s.execNs = s.executeNs = s.restoreNs = s.maintNs = 0;
    s.tlSamples = s.early = s.recWorkers = s.pieces = s.helpersQueued = s.helperItems = s.jobItems = 0;
    s.preNs = s.commitNs = s.recMaxNs = 0;
    s.tlPass = s.tlStart = s.tlDone = s.tlPre = s.tlBuilt = s.tlRec = 0;
    s.lateSamples = 0;
    s.latePass = s.lateStart = s.lateBuilt = s.lateDone = 0;
    s.staleStart = s.misses = s.refreshes = 0;
    s.aaClean = 0;
    s.redoPlanned = s.redoExecuted = s.redoLate = s.redoFail = s.swapsAhead = s.redoNs = s.slackJobs = 0;
    s.rtReplays = s.rtSeen = s.rtDrawn = s.rtBound = 0;
    s.idOtherVec = s.idSameVec = 0;
    s.verifyAa = s.verifyAb = s.verifyAaBad = s.verifyAbBad = s.verifyTexels = s.verifyBadTexels = 0;
    s.verifySkipped = s.verifyErrors = s.verifyStateBad = s.verifyExecs = 0;
    s.verifyCtl = s.verifyCtlBad = s.verifyCtlPixels = s.verifyAbRaw = s.verifyRawTexels = 0;
    s.verifyInStock = s.verifyNeither = s.verifyRun = s.verifyRunMax = 0;
    s.verifyBracket = s.verifyC2Failed = s.verifyLater = s.verifyOnset = s.verifyDumps = 0;
  }
  g_probes = g_probeOdd = g_probePool = g_probeWants = 0;
  g_vsReflects = g_vsMemoHits = g_backoffSkips = g_probeNoLearn = 0;
  for (auto& a : g_probeSkip) a = 0;
  g_entries = g_gbExecs = g_ordMax = g_nonQuad = 0;
  g_texBuilt = g_texRefreshed = g_texFull = g_texDeferred = 0;
  memset(g_texWhy, 0, sizeof(g_texWhy));
}

// R30 L7: the 10-s block as one line (the full block: [Log] RecorderDetail=1).
// Summed over the slots in scope: executions fully/partly drawn from command
// lists and why the others were stock, jobs refused, items drawn from lists,
// the render thread's wait and replay/execute time, CB ring bytes; and the
// execution layout (quad views known, highest ordinal).
double HeapResetsPerFrame(double f) {
  static uint64_t last = 0;
  const uint64_t g = g_frameHeapGen.load();
  const double r = last ? (g - last) / f : 0.0;
  last = g;
  return r;
}

// No quad frame in the interval (main menu, loading screens, the F10 map): the per-frame figures divided by 1 and
// printed totals as per-frame values (regress-07). One line instead.
bool LogNoFrames(const char* who, const char* label, double frames) {
  if (frames > 0) return false;
  Log("  %s %s: no Quad Views frame in this interval (menu, loading screen or F10 map): no per-frame figures", who,
      label);
  return true;
}

// Probe lean (A_RENDERTHREAD.md lever 1): probes, VS reflections and back-offs per frame of the block.
std::string ProbeLeanText(double f) {
  char b[320];
  const uint32_t off = g_probeLeanOff.load(std::memory_order_relaxed);
  snprintf(b, sizeof(b),
           "probe lean (memo %s, back-off %s): probes %.2f/frame (learnt nothing %.2f), VS reflections %.2f/frame "
           "(memo hits %.2f), probes skipped by a back-off %.2f/frame, keys backed off %u",
           (off & kLeanVsMemo) ? "off" : "on", (off & kLeanBackoff) ? "off" : "on", g_probes.load() / f,
           g_probeNoLearn.load() / f, g_vsReflects.load() / f, g_vsMemoHits.load() / f, g_backoffSkips.load() / f,
           g_backoffKeys.load(std::memory_order_relaxed));
  return b;
}

void LogSummary(const char* label, double frames) {
  if (LogNoFrames("gbuffer recorder", label, frames)) return;
  const double f = frames > 0 ? frames : 1.0;
  const uint32_t scope = g_scope.load();
  uint64_t passes = 0, exec = 0, partial = 0, late = 0, refused = 0, items = 0, draws = 0;
  uint64_t waitNs = 0, waitMax = 0, execNs = 0, cb = 0;
  int slots = 0;
  for (int s = 0; s < kSlots; ++s) {
    if (OrdinalOfSlot(scope, s % kScopeSlots) < 0) continue;
    const Stat& st = g_slot[s].st;
    if (!st.passes.load()) continue;
    ++slots;
    passes += st.passes.load();
    exec += st.passReason[kPExecuted].load();
    partial += st.partial.load();
    late += st.passReason[kPLate].load();
    refused += st.refused.load();
    items += st.items.load();
    draws += st.draws.load();
    waitNs += st.waitNs.load();
    waitMax = (std::max)(waitMax, st.waitMaxNs.load());
    execNs += st.execNs.load();
    cb += st.cbBytes.load();
  }
  if (const uint64_t ckSeen = g_ckOrdSeen.exchange(0)) {
    const uint64_t ckPaired = g_ckOrdPaired.exchange(0);
    Log("  gbuffer recorder %s cockpit executions by view volume (plain ordinals): %.2f/frame, %.2f/frame given to a "
        "cockpit slot%s",
        label, ckSeen / f, ckPaired / f,
        !g_cockpit.load() ? " ([Model] GBufferRecorderCockpit=0)"
                          : g_poolSlots <= kScopeSlots ? " (no cockpit slots: collection descriptors not as analysed)"
                                                       : "");
  }
  if (const uint64_t ckItems = g_ckItems.exchange(0)) {
    uint64_t w[kCkUncleanN];
    for (int k = 0; k < kCkUncleanN; ++k) w[k] = g_ckUnclean[k].exchange(0);
    const char* rwhy = g_ckReadsWhy.load(std::memory_order_relaxed);
    Log("  gbuffer recorder %s cockpit items: %.0f/frame, %.0f/frame residual for their shader; shaders made DCS's by "
        "(per frame) read set not built yet %.1f, read set rejected %.1f%s%s%s, a texture the pass reads inherited "
        "(not set on the item) %.1f (e.g. parameter record %d), sbPositions page missing %.1f, material in and out "
        "of the cockpit %.1f, other pass or transparent %.1f; cockpit shaders snapshotted again for normal_cockpit* %llu (since start)",
        label, ckItems / f, g_ckResidualUnclean.exchange(0) / f, w[kCkNoReads] / f, w[kCkReadsRejected] / f,
        rwhy ? " (" : "", rwhy ? rwhy : "", rwhy ? ")" : "", w[kCkInherit] / f, g_ckInheritRec.load(), w[kCkPage] / f,
        w[kCkMixed] / f, w[kCkPassOrTransp] / f,
        static_cast<unsigned long long>(shadowinst::g_ckResnaps.load(std::memory_order_relaxed)));
  }
  const uint64_t stock = passes > exec + partial + late ? passes - exec - partial - late : 0;
  Log("  gbuffer recorder %s: %.0f frames, %d executions recorded (helpers %u)%s; fully executed %llu of %llu "
      "(%.1f%%), partly %llu, late %llu, other stock %llu; jobs refused %llu; items from lists %.0f/frame of %.0f "
      "(%.1f%%); render thread wait %.3f ms/frame (max %.3f), replay+execute %.3f ms/frame; CB ring %.2f MB/frame; "
      "%.2f G-buffer executions/frame, highest ordinal %llu, quad views %d known; frame heap %.2f resets/frame, jobs "
      "stopped on a recycled heap %llu (faults contained %llu, %llu of them in re-records), used after a reset %llu; "
      "tables keys %u meshes %u, "
      "meshes relearnt %llu, compactions %llu; render-entry starts %llu (%llu of them on an empty "
      "unsorted vector), skipped (no G-buffer collection sorted since the last heap reset) %llu, implausible "
      "items %llu, "
      "G-buffer collection sorts %.1f/frame; %s",
      label, frames, slots, g_helpers.load(), g_disabled.load() ? ", DISABLED" : "",
      static_cast<unsigned long long>(exec), static_cast<unsigned long long>(passes),
      passes ? 100.0 * exec / passes : 0.0, static_cast<unsigned long long>(partial),
      static_cast<unsigned long long>(late), static_cast<unsigned long long>(stock),
      static_cast<unsigned long long>(refused), draws / f, items / f, items ? 100.0 * draws / items : 0.0,
      waitNs / 1e6 / f, waitMax / 1e6, execNs / 1e6 / f, cb / 1048576.0 / f, g_gbExecs.load() / f,
      static_cast<unsigned long long>(g_ordMax.load()), g_frameQuad.n, HeapResetsPerFrame(f),
      static_cast<unsigned long long>(g_recycledJobs.exchange(0)),
      static_cast<unsigned long long>(g_recycledFaults.exchange(0)),
      static_cast<unsigned long long>(g_redoFaultsContained.exchange(0)),
      static_cast<unsigned long long>(g_recycledAtPass.exchange(0)), g_tab.keysUsed, g_tab.mesh.meshesUsed,
      static_cast<unsigned long long>(g_meshRelearnt.load()), static_cast<unsigned long long>(g_compactions.load()),
      static_cast<unsigned long long>(g_entryStarts.exchange(0)),
      static_cast<unsigned long long>(g_unsortedEmpty.exchange(0)),
      static_cast<unsigned long long>(g_unsortedStarts.exchange(0)),
      static_cast<unsigned long long>(g_implausible.exchange(0)), g_sortsNoted.exchange(0) / f,
      ProbeLeanText(f).c_str());
}

void LogCounters(const char* label, double frames) {
  PollStateDump();
  if (LogNoFrames("gbuffer recorder", label, frames)) return;
  const double f = frames > 0 ? frames : 1.0;
  const uint32_t scope = g_scope.load();
  Log("  gbuffer recorder %s: scope 0x%x, %.0f frames%s; %.2f render entries and %.2f G-buffer executions/frame "
      "(highest ordinal %llu; other views' executions %.2f/frame, quad views %d known); probes %llu (unusable %llu, inconclusive %llu, sampler pool differs %llu); keys %u (recordable %llu, not %llu, "
      "retired for a state change %llu, relearnt %llu), meshes %u (recordable %llu, not %llu), read sets %u, table full %llu; faults %llu",
      label, scope, frames, g_disabled.load() ? ", DISABLED" : "", g_entries.load() / f, g_gbExecs.load() / f,
      static_cast<unsigned long long>(g_ordMax.load()), g_nonQuad.load() / f, g_frameQuad.n,
      static_cast<unsigned long long>(g_probes.load()),
      static_cast<unsigned long long>(g_probeOdd.load()), static_cast<unsigned long long>(g_probeInconclusive.load()),
      static_cast<unsigned long long>(g_probePool.load()), g_tab.keysUsed, static_cast<unsigned long long>(g_keysOk.load()),
      static_cast<unsigned long long>(g_keysRejected.load()), static_cast<unsigned long long>(g_keyDowngrades.load()),
      static_cast<unsigned long long>(g_keyRelearnt.load()),
      g_tab.mesh.meshesUsed, static_cast<unsigned long long>(g_meshesOk.load()),
      static_cast<unsigned long long>(g_meshesRejected.load()), g_tab.readsUsed,
      static_cast<unsigned long long>(g_tableFull.load()), static_cast<unsigned long long>(g_faults.load()));
  Log("  gbuffer recorder %s tables: keys %u of %zu, read sets %u of %zu, meshes %u of %zu; meshes relearnt at a "
      "reused address %llu; compactions %llu (replaced tables freed %llu%s)%s%s",
      label, g_tab.keysUsed, kKeyTable, g_tab.readsUsed, kReadsTable, g_tab.mesh.meshesUsed, shrec::kMeshTable,
      static_cast<unsigned long long>(g_meshRelearnt.load()), static_cast<unsigned long long>(g_compactions.load()),
      static_cast<unsigned long long>(g_oldFreed.load()), g_tabOld.keys ? ", one set still in use" : "",
      g_compactions.load() ? "; last: " : "", g_compactions.load() ? shrec::CompactText(g_lastCompact).c_str() : "");
  Log("  gbuffer recorder %s texture table: %u entries live, %.0f built/frame, %.0f rebuilt/frame, %llu evicted, %llu "
      "wipes, %llu table full, %llu maintenances deferred (lock busy); built as: usable %llu, class %llu, 0x678 %llu, "
      "mip-set %llu, swap due %llu, fault %llu",
      label, g_tex.live, g_texBuilt.load() / f, g_texRefreshed.load() / f,
      static_cast<unsigned long long>(g_tex.evicted), static_cast<unsigned long long>(g_tex.wipes),
      static_cast<unsigned long long>(g_texFull.load()), static_cast<unsigned long long>(g_texDeferred.load()),
      static_cast<unsigned long long>(g_texWhy[kTwOk]), static_cast<unsigned long long>(g_texWhy[kTwClass]),
      static_cast<unsigned long long>(g_texWhy[kTw678]), static_cast<unsigned long long>(g_texWhy[kTwMipSet]),
      static_cast<unsigned long long>(g_texWhy[kTwSwap]), static_cast<unsigned long long>(g_texWhy[kTwFault]));
  for (int s = 0; s < kSlots; ++s) {
    const int ord = OrdinalOfSlot(scope, s % kScopeSlots);
    if (ord < 0 || (s >= kScopeSlots && !g_slot[s].id.ok && !g_slot[s].st.passes.load())) continue;
    char name[48];
    SlotName(s, name, sizeof(name));
    if (g_idMode)
      Log("  gbuffer recorder %s %s: slot %d, bound to %s, viewport tag 0x%x, rank %u", label, name, s,
          g_slot[s].id.ok ? SmName(g_slot[s].id.sm) : "nothing", g_slot[s].id.tag, g_slot[s].id.rank);
    const Stat& st = g_slot[s].st;
    const uint64_t passes = st.passes.load(), exec = st.passReason[kPExecuted].load(), used = st.jobsUsed.load();
    auto ms = [&](const std::atomic<uint64_t>& ns) { return ns.load() / 1e6 / f; };
    Log("  gbuffer recorder %s %s: %.2f passes/frame, %llu of %llu fully executed, %llu partly; items in "
        "the jobs used %.0f/frame, drawn from command lists %.0f/frame (%.1f%%); segments %.2f per used job, %llu "
        "executed of %llu; %llu jobs, %llu used, %llu refused (worker busy)",
        label, name, passes / f, static_cast<unsigned long long>(exec), static_cast<unsigned long long>(passes),
        static_cast<unsigned long long>(st.partial.load()), st.items.load() / f, st.draws.load() / f,
        st.items.load() ? 100.0 * st.draws.load() / st.items.load() : 0.0,
        used ? static_cast<double>(st.segPlanned.load()) / used : 0.0,
        static_cast<unsigned long long>(st.segReason[kSExecuted].load()), static_cast<unsigned long long>(st.segs.load()),
        static_cast<unsigned long long>(st.jobs.load()), static_cast<unsigned long long>(used),
        static_cast<unsigned long long>(st.refused.load()));
    const double tl = st.tlSamples.load() ? 1e6 * st.tlSamples.load() : 1.0;
    const double u = used ? static_cast<double>(used) : 1.0;
    Log("  gbuffer recorder %s %s times (ms/frame): workers build %.3f + record %.3f (per job: stage A %.3f "
        "= reads %.3f + commit %.3f; record %.3f summed, %.3f on the slowest worker); render thread: wait %.3f (max "
        "%.3f ms), front %.3f, replay + checks + copies + execute %.3f (execute %.3f), restore %.3f, table upkeep %.3f; "
        "CB ring %.2f MB/frame; streaming replays %.0f/frame; texture misses %.0f/frame, unusable %.0f/frame",
        label, name, ms(st.buildNs), ms(st.recordNs), st.buildNs.load() / 1e6 / u, st.preNs.load() / 1e6 / u,
        st.commitNs.load() / 1e6 / u, st.recordNs.load() / 1e6 / u, st.recMaxNs.load() / 1e6 / u, ms(st.waitNs),
        st.waitMaxNs.load() / 1e6, ms(st.frontNs), ms(st.execNs), ms(st.executeNs), ms(st.restoreNs), ms(st.maintNs),
        st.cbBytes.load() / 1048576.0 / f, st.vt23.load() / f, st.misses.load() / f, st.refreshes.load() / f);
    Log("  gbuffer recorder %s %s timeline from RenderGraph::render entry (ms, mean per used job, negative = "
        "before): vector final / job start %.3f (%llu of %llu by Scene's sort, the rest at entry), stage-A reads done "
        "%.3f, commit done %.3f, recording done %.3f, job done %.3f, pass %.3f; %.0f items per job, %.1f%% read by "
        "helpers (%.2f helpers queued), %.2f recording workers and %.2f lists per job; stale early starts %llu",
        label, name, st.tlStart.load() / tl, static_cast<unsigned long long>(st.early.load()),
        static_cast<unsigned long long>(st.tlSamples.load()), st.tlPre.load() / tl, st.tlBuilt.load() / tl,
        st.tlRec.load() / tl, st.tlDone.load() / tl, st.tlPass.load() / tl, st.jobItems.load() / u,
        st.jobItems.load() ? 100.0 * st.helperItems.load() / st.jobItems.load() : 0.0, st.helpersQueued.load() / u,
        st.recWorkers.load() / u, st.pieces.load() / u, static_cast<unsigned long long>(st.staleStart.load()));
    std::string line;
    char buf[220];
    for (int r = 1; r < kPassReasons; ++r) {
      if (!st.passReason[r].load()) continue;
      snprintf(buf, sizeof(buf), "%s%s %llu", line.empty() ? "" : "; ", kPassReasonName[r],
               static_cast<unsigned long long>(st.passReason[r].load()));
      line += buf;
    }
    Log("  gbuffer recorder %s %s drawn stock: %s", label, name, line.empty() ? "none" : line.c_str());
    if (st.idOtherVec.load() || st.idSameVec.load())
      Log("  gbuffer recorder %s %s item vector changed: %llu times another collection's vector, %llu times the same "
          "vector with other items",
          label, name, static_cast<unsigned long long>(st.idOtherVec.load()),
          static_cast<unsigned long long>(st.idSameVec.load()));
    line.clear();
    for (int r = 1; r < kSegReasons; ++r) {
      if (!st.segReason[r].load()) continue;
      snprintf(buf, sizeof(buf), "%s%s %llu", line.empty() ? "" : "; ", kSegReasonName[r],
               static_cast<unsigned long long>(st.segReason[r].load()));
      line += buf;
    }
    Log("  gbuffer recorder %s %s segments drawn stock: %s", label, name, line.empty() ? "none" : line.c_str());
    line.clear();
    for (int r = 1; r < kReasons; ++r) {
      if (!st.itemReason[r].load()) continue;
      snprintf(buf, sizeof(buf), "%s%s %.1f", line.empty() ? "" : "; ", kReasonName[r], st.itemReason[r].load() / f);
      line += buf;
    }
    Log("  gbuffer recorder %s %s residual items/frame (DCS draws them): %s", label, name,
        line.empty() ? "none" : line.c_str());
    if (st.verifyAa.load() || st.verifyAb.load() || st.verifySkipped.load() || g_verify.load())
      Log("  gbuffer recorder %s %s verify: stock vs stock %llu (%llu differ), stock vs recorded %llu (%llu "
          "differ), %llu of %llu texels/samples differ; %llu not compared, %llu errors; state after Execute differs "
          "%llu of %llu",
          label, name, static_cast<unsigned long long>(st.verifyAa.load()),
          static_cast<unsigned long long>(st.verifyAaBad.load()), static_cast<unsigned long long>(st.verifyAb.load()),
          static_cast<unsigned long long>(st.verifyAbBad.load()),
          static_cast<unsigned long long>(st.verifyBadTexels.load()),
          static_cast<unsigned long long>(st.verifyTexels.load()),
          static_cast<unsigned long long>(st.verifySkipped.load()),
          static_cast<unsigned long long>(st.verifyErrors.load()),
          static_cast<unsigned long long>(st.verifyStateBad.load()),
          static_cast<unsigned long long>(st.verifyExecs.load()));
    // R129: "differ" and the texel count above are the differences that count (outside stock's own variation, or
    // the ownship's texels); this line has the control and the raw numbers.
    if (st.verifyAb.load() || st.verifyCtl.load())
      Log("  gbuffer recorder %s %s verify control: same-frame stock control %llu (%llu differ, %llu pixels); stock "
          "vs recorded before it %llu differ (%llu texels), inside stock's own variation %llu texels (matching "
          "neither stock run %llu); unexplained compares in a row max %llu (latch at %llu%s)",
          label, name, static_cast<unsigned long long>(st.verifyCtl.load()),
          static_cast<unsigned long long>(st.verifyCtlBad.load()),
          static_cast<unsigned long long>(st.verifyCtlPixels.load()),
          static_cast<unsigned long long>(st.verifyAbRaw.load()),
          static_cast<unsigned long long>(st.verifyRawTexels.load()),
          static_cast<unsigned long long>(st.verifyInStock.load()),
          static_cast<unsigned long long>(st.verifyNeither.load()),
          static_cast<unsigned long long>(st.verifyRunMax.load()), static_cast<unsigned long long>(kLatchRun),
          g_verifyNoLatch.load() ? ", off: GBufferRecVerifyNoLatch" : "");
    // R133: the second stock control after the recorded run.
    if (st.verifyBracket.load() || st.verifyC2Failed.load())
      Log("  gbuffer recorder %s %s verify bracket: second stock control after the recorded run %llu (%llu not "
          "usable); texels equal to it only (a later DCS state) %llu; compares that were all of that kind %llu; "
          "dumps %llu",
          label, name, static_cast<unsigned long long>(st.verifyBracket.load()),
          static_cast<unsigned long long>(st.verifyC2Failed.load()),
          static_cast<unsigned long long>(st.verifyLater.load()),
          static_cast<unsigned long long>(st.verifyOnset.load()),
          static_cast<unsigned long long>(st.verifyDumps.load()));
  }
  if (!gbverify::g_lastFormats.empty() && (g_verify.load() || g_slot[0].st.verifyAb.load()))
    Log("  gbuffer recorder %s verify: last captured targets: %s", label, gbverify::g_lastFormats.c_str());
  if (g_verifyWhy) Log("  gbuffer recorder %s verify: last capture failure: %s", label, g_verifyWhy);
  if (g_ownMaskRuns.load())
    Log("  gbuffer recorder %s verify, ownship stage 2: mask runs %llu (failed %llu), compares classified %llu; "
        "differing texels in the ownship's texels %llu, elsewhere %llu",
        label, static_cast<unsigned long long>(g_ownMaskRuns.load()),
        static_cast<unsigned long long>(g_ownMaskFailed.load()),
        static_cast<unsigned long long>(g_ownMaskCompares.load()), static_cast<unsigned long long>(g_ownMaskIn.load()),
        static_cast<unsigned long long>(g_ownMaskOut.load()));
  uint64_t rt = 0, rtSeen = 0, rtDrawn = 0, rtBound = 0;
  for (int k = 0; k < kSlots; ++k) {
    rt += g_slot[k].st.rtReplays.load();
    rtSeen += g_slot[k].st.rtSeen.load();
    rtDrawn += g_slot[k].st.rtDrawn.load();
    rtBound += g_slot[k].st.rtBound.load();
  }
  {
    std::string sk;
    char b[96];
    for (int r = 0; r < kSkips; ++r) {
      if (!g_probeSkip[r].load()) continue;
      snprintf(b, sizeof(b), "%s%s %.1f", sk.empty() ? "" : "; ", kSkipName[r], g_probeSkip[r].load() / f);
      sk += b;
    }
    Log("  gbuffer recorder %s probes: requests %.1f/frame in the jobs used, probed %.2f/frame%s; not probed/frame: "
        "%s; %s",
        label, g_probeWants.load() / f, g_probes.load() / f,
        g_probeWants.load() && !g_probes.load() && !g_backoffSkips.load() ? " (STALLED: requests but no probe)" : "",
        sk.empty() ? "none" : sk.c_str(), ProbeLeanText(f).c_str());
  }
  if (g_idMode)
    Log("  gbuffer recorder %s identity: %llu frames, %llu base, %llu with more executions (MFD frames); last base "
        "frame %u non-cockpit and %u cockpit executions; %llu bindings changed; %llu executions not identified; "
        "render graph changes %llu",
        label, static_cast<unsigned long long>(g_bind.frames), static_cast<unsigned long long>(g_bind.baseFrames),
        static_cast<unsigned long long>(g_bind.extraFrames), g_bind.base.n, g_bind.base.nck,
        static_cast<unsigned long long>(g_bindChanges.load()), static_cast<unsigned long long>(g_idFail.load()),
        static_cast<unsigned long long>(g_graphChanges.load()));
  if (g_cockpit.load())
    Log("  gbuffer recorder %s cockpit: render-target textures at exec entries %.2f/frame, drawn to since their last "
        "mip generation %.2f/frame, a target of the pass %.2f/frame",
        label, rtSeen / f, rtDrawn / f, rtBound / f);
  Log("  gbuffer recorder %s: render-target mip replays %.2f/frame (%s); texture classes the table refused (since "
      "start): %s",
      label, rt / f, shrec::g_innerRt ? "class supported" : "class not supported", shrec::CensusText(g_census).c_str());
}


// ---------------------------------------------------------------------------
// Drawn-stock reasons between two snapshots (view profile lines)
// ---------------------------------------------------------------------------
struct StockSnap {
  uint64_t passes = 0;
  uint64_t pass[kPassReasons] = {};
  uint64_t seg[kSegReasons] = {};
  uint64_t item[kReasons] = {};
  uint64_t late[kSlots] = {};
  uint64_t lateN[kSlots] = {};
  int64_t latePass[kSlots] = {}, lateStart[kSlots] = {}, lateBuilt[kSlots] = {}, lateDone[kSlots] = {};
  uint64_t tlN[kSlots] = {};
  int64_t tlPass[kSlots] = {}, tlDone[kSlots] = {};
  uint64_t redoPlanned = 0, redoExecuted = 0, redoLate = 0, redoFail = 0, swapsAhead = 0, redoNs = 0, slackJobs = 0;
  shrec::LoadSnap load;
};

StockSnap TakeStock() {
  StockSnap s;
  const auto rl = std::memory_order_relaxed;
  for (int k = 0; k < kSlots; ++k) {
    const Stat& st = g_slot[k].st;
    s.passes += st.passes.load(rl);
    for (int r = 0; r < kPassReasons; ++r) s.pass[r] += st.passReason[r].load(rl);
    for (int r = 0; r < kSegReasons; ++r) s.seg[r] += st.segReason[r].load(rl);
    for (int r = 0; r < kReasons; ++r) s.item[r] += st.itemReason[r].load(rl);
    s.late[k] = st.passReason[kPLate].load(rl);
    s.lateN[k] = st.lateSamples.load(rl);
    s.latePass[k] = st.latePass.load(rl);
    s.lateStart[k] = st.lateStart.load(rl);
    s.lateBuilt[k] = st.lateBuilt.load(rl);
    s.lateDone[k] = st.lateDone.load(rl);
    s.tlN[k] = st.tlSamples.load(rl);
    s.tlPass[k] = st.tlPass.load(rl);
    s.tlDone[k] = st.tlDone.load(rl);
    s.redoPlanned += st.redoPlanned.load(rl);
    s.redoExecuted += st.redoExecuted.load(rl);
    s.redoLate += st.redoLate.load(rl);
    s.redoFail += st.redoFail.load(rl);
    s.swapsAhead += st.swapsAhead.load(rl);
    s.redoNs += st.redoNs.load(rl);
    s.slackJobs += st.slackJobs.load(rl);
  }
  s.load = shrec::TakeLoad(g_load);
  return s;
}

// Per frame: scoped executions drawn stock by reason (late per slot), segments
// drawn stock in executed passes, and the residual items' top reasons.
std::string StockText(const StockSnap& a, const StockSnap& b, double frames) {
  const double f = frames > 0 ? frames : 1.0;
  char buf[256];
  snprintf(buf, sizeof(buf), "executions %.2f/frame, executed %.2f; late by slot %.2f %.2f %.2f %.2f; stock: ",
           (b.passes - a.passes) / f, (b.pass[kPExecuted] - a.pass[kPExecuted]) / f, (b.late[0] - a.late[0]) / f,
           (b.late[1] - a.late[1]) / f, (b.late[2] - a.late[2]) / f, (b.late[3] - a.late[3]) / f);
  std::string s = buf;
  s += shrec::ReasonList(kPassReasonName, a.pass, b.pass, kPassReasons, 1, frames, 6);
  s += "; segments stock: ";
  s += shrec::ReasonList(kSegReasonName, a.seg, b.seg, kSegReasons, 1, frames, 4);
  snprintf(buf, sizeof(buf),
           "; re-recorded segments %.2f planned, %.2f executed, %.2f not ready, %.2f failed; swaps ahead %.2f; "
           "planning %.3f ms; jobs with slack settings %.2f",
           (b.redoPlanned - a.redoPlanned) / f, (b.redoExecuted - a.redoExecuted) / f, (b.redoLate - a.redoLate) / f,
           (b.redoFail - a.redoFail) / f, (b.swapsAhead - a.swapsAhead) / f, (b.redoNs - a.redoNs) / (1e6 * f),
           (b.slackJobs - a.slackJobs) / f);
  s += buf;
  s += "; residual items: ";
  s += shrec::ReasonList(kReasonName, a.item, b.item, kReasons, 2, frames, 4);  // not a model item: never
  // Per slot from the render entry (ms): jobs in time (done, pass) and late jobs (pass, start, built, done).
  for (int k = 0; k < kSlots; ++k) {
    const uint64_t n = b.tlN[k] - a.tlN[k], m = b.lateN[k] - a.lateN[k];
    if (n) {
      snprintf(buf, sizeof(buf), "; slot %d in time (%llu): done %.2f, pass %.2f", k, static_cast<unsigned long long>(n),
               (b.tlDone[k] - a.tlDone[k]) / (1e6 * n), (b.tlPass[k] - a.tlPass[k]) / (1e6 * n));
      s += buf;
    }
    if (m) {
      const double d = 1e6 * m;
      snprintf(buf, sizeof(buf), "; slot %d late (%llu): pass %.2f, start %.2f, built %.2f, done %.2f", k,
               static_cast<unsigned long long>(m), (b.latePass[k] - a.latePass[k]) / d,
               (b.lateStart[k] - a.lateStart[k]) / d, (b.lateBuilt[k] - a.lateBuilt[k]) / d,
               (b.lateDone[k] - a.lateDone[k]) / d);
      s += buf;
    }
  }
  s += "; ";
  s += shrec::LoadText(a.load, b.load, frames, g_tscHz);
  return s;
}
