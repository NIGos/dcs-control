// Install, shutdown, statistics lines, the stock reasons of a view profile
// Part of shadow_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Install / teardown
// ---------------------------------------------------------------------------
bool Compiled(void* shader, uint64_t tech) {
  const shadowinst::MapEntry* e = shadowinst::FindEntry(shader, tech, 0);
  return e && e->result;
}
bool VsCurrent(void* shader, uint64_t tech, const void* vs) {
  const shadowinst::MapEntry* e = shadowinst::FindEntry(shader, tech, 0);
  return e && e->dcsVs && e->dcsVs == vs;
}

// The mask slot 5's copy uses for this material now (shadow_tex.h Hook): only
// while the skip runs and the slot reaches it; lock-free (any thread).
const shadowtex::MaskEntry* MaskForMat(uint8_t* mat) {
  if (!shadowtex::g_on.load(std::memory_order_relaxed) || !shadowtex::g_attached.load(std::memory_order_relaxed) ||
      shadowtex::Slot5Mode() != shadowtex::kPsoHook || !shadowtex::g_cache)
    return nullptr;
  uint8_t* sh = *reinterpret_cast<uint8_t**>(mat + 0x30);
  if (!sh || *reinterpret_cast<void**>(sh) != shadowtex::g_shaderVtblPtr) return nullptr;
  const shadowtex::MaskEntry* e = shadowtex::g_cache->Find(
      sh, *reinterpret_cast<uint64_t*>(mat + 0x210), *reinterpret_cast<uint64_t*>(mat + 0x218),
      *reinterpret_cast<void**>(sh + 0x50), *reinterpret_cast<void**>(sh + 0xc8), *reinterpret_cast<void**>(sh + 0xd0),
      *reinterpret_cast<void**>(sh + 0xb0));
  return e && e->state > 0 ? e : nullptr;
}

// Installed on first use; false = not now (retried every second by main.cpp)
// or unavailable (g_state -1, logged once).
bool Install() {
  if (g_state.load() != 0) return g_state.load() > 0;
  if (!shadowbatch::Install()) return false;  // shadow_inst, hooks: not yet
  if (shadowrec::g_chained.load()) return false;  // the S0 counter phase owns the chain right now
  if (g_sortBorrowed.load()) return false;       // the G-buffer S0 phase has the sort call sites right now
  auto fail = [](const char* why) {
    Log("shadow recorder: %s; unavailable", why);
    g_state = -1;
    // Latched off for the session and Shutdown frees nothing unless ready:
    // free what this attempt allocated (jobs ~30 MB each, tables, offset
    // buffers) instead of leaking it into every later payload generation.
    // No worker runs here (the pool is not started or was stopped).
    for (Casc& cs : g_casc) FreeJob(cs.job);
    FreeTables(g_tab);
    FreeTables(g_tabOld);
    g_plan = CompactPlan();
    FreeTex(g_tex);
    for (auto*& p : g_offSrv) SafeRel(p);
    for (auto*& p : g_offBuf) SafeRel(p);
    return false;
  };
  if (!shadowbatch::g_psoDirect)
    return fail("shadow batching's leaders still swap [item+0xd4] (slot-5 copy or ShadowMapRenderable code not as "
                "analysed)");
  if (!shadowbatch::g_renderSlot && !shadowbatch::g_renderSlot2) return fail("RenderGraph::render entry not hooked");
  if (!instcount::g_getTex || !instcount::g_valid) return fail("ModelDesc texture getters not found");
  if (!shadowbatch::g_rendererObj || !shadowbatch::g_myVtbl || !shadowbatch::g_ctx)
    return fail("DX11Renderer or the immediate context not matched");
  if (shadowtex::g_state.load() != 1 || !shadowtex::g_shaderVtblPtr) return fail("shadow texture skip not installed");
  if (!shadowinst::g_compiler.reflect) return fail("D3DReflect not loaded");
  if (!shadowinst::g_device) return false;
  ID3D11Device* dev = shadowinst::RecorderDevice();
  if (!dev) return fail("DCS's device is a wrapper with no d3d11 device known under it");
  if (shadowinst::g_deviceSingleThreaded) return fail("the D3D11 device is single-threaded");
  const defrec::Caps caps = defrec::QueryCaps(dev);
  // Driver command lists: offset windows; else, with [Model] RecordersEmulatedLists=1, plain buffers by UpdateSubresource.
  const defrec::CbMode cbMode = defrec::RecorderMode(caps);
  if (cbMode == defrec::CbMode::kAuto || !caps.device1 || (cbMode == defrec::CbMode::kOffsets && !caps.cbOffsetting))
    return fail(defrec::DescribeCapsFailure(dev, caps));
  if (!AllocTables(g_tab)) return fail("no memory for the tables");
  if (!g_tex.e && !AllocTex(g_tex, 1u << 13)) return fail("no memory for the texture table");
  for (int s = 0; s < kSlots; ++s)
    if (!g_casc[s].job && !(g_casc[s].job = NewJob())) return fail("no memory for the jobs");
  if (!InitInnerRt(shadowtex::g_dx)) Log("shadow recorder: render-target textures not supported (dx11backend's class not as analysed)");
  g_env.smrVt = shadowbatch::g_smrVtbl;
  g_env.modelVt = shadowbatch::g_modelMatVtbl;
  g_env.shaderVt = shadowtex::g_shaderVtblPtr;
  g_env.globals = reinterpret_cast<uint8_t* const*>(shadowtex::g_ng + shadowtex::g_at.globals);
  g_env.compiled = &Compiled;
  g_env.vsCurrent = &VsCurrent;
  g_env.maskFor = &MaskForMat;
  g_env.instVs = &InstancedVs;
  g_env.tex.texVtbl = shadowtex::g_texVtblPtr;
  g_env.tex.inner[0] = shadowtex::g_innerFile;
  g_env.tex.inner[1] = shadowtex::g_innerArray;
  g_env.tex.inner[2] = shadowtex::g_innerDummy;
  g_env.tex.getDesc = shadowtex::g_getDesc;
  g_env.tex.compat = shadowtex::g_compat;
  for (auto*& p : g_execVtbl) p = reinterpret_cast<void*>(&ExecNop);
  g_execVtbl[1] = reinterpret_cast<void*>(&ExecVt1);
  for (int s = 0; s < kSlots; ++s) g_execObj[s] = {g_execVtbl, s};
  static_assert(kThreads * kSlots <= defrec::Pool::kMaxWorkers, "a worker per cascade thread");
  for (int w = 0; w < kThreads * kSlots; ++w)
    if (!g_offBuf[w] && !CreateOffsets(dev, &g_offBuf[w], &g_offSrv[w])) return fail("no t127 offset buffers");
    else defrec::TagListOwned(g_offBuf[w]);  // Mapped inside the lists (deferred_rec.h List writes)
  defrec::PoolConfig pc;
  pc.workers = kThreads * kSlots;
  pc.cb.mode = cbMode;
  pc.priority = g_priority.load();
  pc.name = "shadow recorder";
  if (!g_pool.Start(dev, pc)) return fail("its workers did not start");
  defrec::OpenRetire();  // small RT 2: hand-overs accepted again (a Shutdown closed the queue)
  g_priorityApplied = pc.priority;
  if (g_pool.At(0).ring.Mode() != cbMode) {
    g_pool.Stop();
    return fail("constant-buffer offsets unavailable on the worker contexts");
  }
  if (!caps.commandLists)
    Log("shadow recorder: no driver command lists; RecordersEmulatedLists on (ini key or flag file): recording on the runtime's "
        "emulated lists (constant buffers by UpdateSubresource, no offsets; checked on WARP and a Radeon RX 7900 XTX)");
  dev->GetImmediateContext(&g_ctx);
  // Jobs start when their vector is final (Scene's sort), else at render entry.
  const bool early = EnsureSortHook();
  // Texture snapshots after the top-level passes (falls back to the cascade pass without it).
  ptiming::Install();
  if (ptiming::g_orig) {
    ptiming::g_afterTop = &AfterTopPass;
    ptiming::g_eachPass = &EachPass;
  }
  g_prevWrap = shadowpass::g_wrap.load();
  g_prevOverride = instcount::g_override.load();
  shadowpass::g_wrap = &Wrap;
  instcount::g_override = &Override;
  shadowbatch::g_recObserver = &OnRender;
  g_chained = true;
  g_state = 1;
  Log("shadow recorder: ready (scope 0x%x: cascades 0-3 by bit, untextured bit 8, textured bit 9; %d workers; the "
      "cascade loop runs over [exec entry, residual casters]; texture snapshots %s)",
      g_scope.load(), kThreads * kSlots, ptiming::g_orig ? "after the top-level passes" : "at the cascade pass");
  Log("shadow recorder: worker priority %d, wait budget %u us, split mask 0x%x (up to %u helpers per job), "
      "instancing %d; jobs start %s",
      g_priority.load(), g_waitUs.load(), g_split.load(), g_helpers.load(), g_instancing.load() ? 1 : 0,
      early ? "when Scene's sort finishes their vector (3 call sites patched)" : "at RenderGraph::render entry");
  return true;
}

bool Ready() { return g_state.load() == 1 && !g_disabled.load(); }

// True when its objects were released (false: left alive, still in use or
// never installed by this payload with nothing to free).
bool Shutdown() {
  g_shutdown = true;
  g_on = false;
  if (g_chained) {
    shadowpass::WrapFn w = &Wrap;
    shadowpass::g_wrap.compare_exchange_strong(w, g_prevWrap);
    instcount::OverrideFn o = &Override;
    instcount::g_override.compare_exchange_strong(o, g_prevOverride);
    shadowbatch::RenderObserverFn ob = &OnRender;
    shadowbatch::g_recObserver.compare_exchange_strong(ob, nullptr);
    ptiming::AfterTopFn af = &AfterTopPass;
    ptiming::g_afterTop.compare_exchange_strong(af, nullptr);
    ptiming::EachFn ef = &EachPass;
    ptiming::g_eachPass.compare_exchange_strong(ef, nullptr);
    g_chained = false;  // g_prevWrap/g_prevOverride stay for calls in flight
  }
  if (g_state.load() != 1) return true;
  const bool unpatched = PatchSortSites(false);
  // The stub (never freed) goes straight to the original from now on: a call
  // already past a site, or sites that could not be restored, never reach
  // this module once it is unloaded.
  if (g_sortStub)
    reinterpret_cast<std::atomic<void*>*>(g_sortStub + 16)->store(reinterpret_cast<void*>(g_sortOrig));
  if (!unpatched) Log("shadow recorder: WARNING could not restore Scene's sort call sites (they call the original)");
  for (int i = 0; i < 400 && (g_inside.load() != 0 || g_sortInside.load() != 0); ++i) Sleep(5);
  for (Casc& cs : g_casc)
    if (cs.job) {
      int st = kStartArmed;
      cs.job->startState.compare_exchange_strong(st, kStartAbort);
      defrec::Signal(cs.job->start, cs.job->startMark);
      cs.job->goState.store(kGoAbort);
      defrec::Signal(cs.job->go, cs.job->goMark);
      ReleaseHelpers(*cs.job, true);
    }
  // A pass still inside after the wait may be in TakeList/Wait/ExecuteAll on
  // the pool: stopping it then (Teardown releases the lists and contexts)
  // raced the render thread (double Release). Leave everything alive instead.
  const bool busy = g_inside.load() != 0 || g_sortInside.load() != 0;
  const bool stopped = !busy && g_pool.Stop();
  defrec::CloseRetire();  // small RT 2: no more hand-overs (a pass still inside releases its own), the queue released
  if (!stopped || g_inside.load() != 0 || g_sortInside.load() != 0) {
    Log("shadow recorder: a pass, a worker or a sort call was still running at unload; its objects are left alive");
    return false;
  }
  for (Casc& cs : g_casc) {
    FreeJob(cs.job);
    SafeRel(cs.learn.dsv);
    ReleasePool(cs.learn.pool);
    cs.learn = Learned();
    SafeRel(cs.b7);
  }
  FreeTables(g_tab);
  FreeTables(g_tabOld);  // no job runs: nothing reads the replaced tables either
  g_plan = CompactPlan();
  FreeTex(g_tex);
  g_pendMissCount = g_pendStaleCount = 0;
  g_pendEvict = false;
  for (auto*& p : g_offSrv) SafeRel(p);
  for (auto*& p : g_offBuf) SafeRel(p);
  SafeRel(g_nestCtx);
  SafeRel(g_ctx);
  g_state = -1;
  return true;
}

void ResetCounters() {
  for (Casc& cs : g_casc) {
    Stat& s = cs.st;
    s.passes = s.casters = s.recorded = s.textured = s.jobs = s.jobsUsed = s.refused = s.cbBytes = s.vt23 = 0;
    for (auto& a : s.passReason) a = 0;
    for (auto& a : s.casterReason) a = 0;
    s.buildNs = s.recordNs = s.waitNs = s.waitMaxNs = s.checkNs = s.execNs = s.restoreNs = 0;
    s.draws = s.drawsHelper = s.groups = s.splitJobs = s.helperLate = s.replayNs = s.executeNs = 0;
    s.preHelper = s.casterReads = 0;
    s.tlSamples = s.tlSnapSamples = s.tlHelperSamples = s.tlTop = s.early = 0;
    s.tlPass = s.tlStart = s.tlStageA = s.tlSnap = s.tlDone = s.tlHelper = 0;
    s.lateSamples = 0;
    s.latePass = s.lateStart = s.lateStageA = s.lateDone = s.lateP1 = s.lateSnap = s.tlP1 = 0;
    s.tlCommit = s.lateCommit = 0;
    s.helpersQueued = s.commitNs = s.resolveNs = 0;
    s.lateSnapSamples = 0;
    s.snapEarly = s.snapLate = s.snapKeys = s.snapPre = s.rearmLate = s.staleStart = 0;
    s.verifyPasses = s.verifyMismatch = s.verifyTexels = s.verifyBadTexels = s.verifyErrors = s.verifySkipped = 0;
  }
  g_probes = g_probeOdd = g_probeLeaders = g_probePool = 0;
  g_texBuilt = g_texRefreshed = g_texDeferred = g_texFull = g_rtReplays = 0;
  g_nestPasses = g_nestLists = g_nestNs = 0;
  memset(g_texWhy, 0, sizeof(g_texWhy));
  g_sortCalls = g_sortStarts = 0;
}

// R30 L7: the 10-s block as one line (the full block: [Log] RecorderDetail=1).
// Summed over the cascades in scope: passes executed from command lists and
// why the others were drawn stock (late = the job missed the wait budget),
// jobs refused (worker still busy), casters drawn from lists (on helper
// lists), the render thread's wait and replay/execute time, CB ring bytes.
// No quad frame in the interval (main menu, loading screens, the F10 map): the per-frame figures divided by 1 and
// printed totals as per-frame values (regress-07). One line instead.
bool LogNoFrames(const char* who, const char* label, double frames) {
  if (frames > 0) return false;
  Log("  %s %s: no Quad Views frame in this interval (menu, loading screen or F10 map): no per-frame figures", who,
      label);
  return true;
}

void LogSummary(const char* label, double frames) {
  if (LogNoFrames("shadow recorder", label, frames)) return;
  const double f = frames > 0 ? frames : 1.0;
  const uint32_t scope = g_scope.load();
  uint64_t passes = 0, exec = 0, late = 0, refused = 0, casters = 0, recorded = 0, helperDraws = 0, draws = 0;
  uint64_t waitNs = 0, waitMax = 0, execNs = 0, cb = 0;
  int cascades = 0;
  for (int c = 0; c < kSlots; ++c) {
    if (!InScope(scope, c)) continue;
    ++cascades;
    const Stat& s = g_casc[c].st;
    passes += s.passes.load();
    exec += s.passReason[kPExecuted].load();
    late += s.passReason[kPLate].load();
    refused += s.refused.load();
    casters += s.casters.load();
    recorded += s.recorded.load();
    draws += s.draws.load() + s.drawsHelper.load();
    helperDraws += s.drawsHelper.load();
    waitNs += s.waitNs.load();
    waitMax = (std::max)(waitMax, s.waitMaxNs.load());
    execNs += s.execNs.load();
    cb += s.cbBytes.load();
  }
  // Read together (one may be counted between two exchanges: the stale share is then off by one, never negative).
  const unsigned long long unsorted = g_unsortedStarts.exchange(0), unsortedEmpty = g_unsortedEmpty.exchange(0);
  Log("  shadow recorder %s: %.0f frames, %d cascades (split 0x%x, helpers %u)%s; executed %llu of %llu passes "
      "(%.1f%%), late %llu, other stock %llu; jobs refused %llu; casters from lists %.0f/frame of %.0f (%.1f%%, "
      "helper lists %.1f%% of draws); render thread wait %.3f ms/frame (max %.3f), replay+execute %.3f ms/frame; CB "
      "ring %.2f MB/frame; jobs stopped on a recycled frame heap %llu (faults contained %llu), used after a reset %llu; "
      "tables keys %u meshes %u, meshes relearnt %llu, compactions %llu; render-entry starts skipped (vector not "
      "sorted since the last heap reset) %llu (empty %llu, stale %llu), implausible casters %llu",
      label, frames, cascades, g_split.load(), g_helpers.load(), g_disabled.load() ? ", DISABLED" : "",
      static_cast<unsigned long long>(exec), static_cast<unsigned long long>(passes),
      passes ? 100.0 * exec / passes : 0.0, static_cast<unsigned long long>(late),
      static_cast<unsigned long long>(passes > exec + late ? passes - exec - late : 0),
      static_cast<unsigned long long>(refused), recorded / f,
      casters / f, casters ? 100.0 * recorded / casters : 0.0, draws ? 100.0 * helperDraws / draws : 0.0,
      waitNs / 1e6 / f, waitMax / 1e6, execNs / 1e6 / f, cb / 1048576.0 / f,
      static_cast<unsigned long long>(g_recycledJobs.exchange(0)),
      static_cast<unsigned long long>(g_recycledFaults.exchange(0)),
      static_cast<unsigned long long>(g_recycledAtPass.exchange(0)), g_tab.keysUsed, g_tab.meshesUsed,
      static_cast<unsigned long long>(g_meshRelearnt.load()), static_cast<unsigned long long>(g_compactions.load()),
      unsorted, unsortedEmpty, unsorted > unsortedEmpty ? unsorted - unsortedEmpty : 0,
      static_cast<unsigned long long>(g_implausible.exchange(0)));
}

// [Model] ShadowRecorderNest counters since the last reset.
void LogNest(const char* label, double frames) {
  const bool wanted = NestWanted(g_nest.load(), g_nestForce.load());
  if (!wanted && !g_nestPasses.load() && !g_nestFails.load()) return;
  const double f = frames > 0 ? frames : 1.0;
  const uint64_t p = g_nestPasses.load();
  Log("  shadow recorder %s nested lists (ShadowRecorderNest %s): %llu passes ran one nested list (%.2f/frame, %.2f "
      "lists each), nesting %.4f ms/frame render thread; failures %llu (session)%s",
      label, wanted ? "on" : "off", static_cast<unsigned long long>(p), p / f,
      p ? static_cast<double>(g_nestLists.load()) / static_cast<double>(p) : 0.0, g_nestNs.load() / 1e6 / f,
      static_cast<unsigned long long>(g_nestFails.load()), g_nestBroken ? ", OFF for this session" : "");
}

void LogCounters(const char* label, double frames) {
  if (LogNoFrames("shadow recorder", label, frames)) return;
  const double f = frames > 0 ? frames : 1.0;
  const uint32_t scope = g_scope.load();
  Log("  shadow recorder %s: scope 0x%x, %.0f frames%s; probes %llu (batching leaders drawn alone %llu, unusable "
      "%llu, inconclusive %llu, PS sampler pool differs %llu); keys %u (recordable %llu, not %llu, retired for a state change %llu, relearnt %llu), "
      "meshes %u (recordable %llu, not %llu), table full %llu; faults %llu",
      label, scope, frames, g_disabled.load() ? ", DISABLED" : "", static_cast<unsigned long long>(g_probes.load()),
      static_cast<unsigned long long>(g_probeLeaders.load()), static_cast<unsigned long long>(g_probeOdd.load()),
      static_cast<unsigned long long>(g_probeInconclusive.load()), static_cast<unsigned long long>(g_probePool.load()),
      g_tab.keysUsed,
      static_cast<unsigned long long>(g_keysOk.load()), static_cast<unsigned long long>(g_keysRejected.load()),
      static_cast<unsigned long long>(g_keyDowngrades.load()), static_cast<unsigned long long>(g_keyRelearnt.load()),
      g_tab.meshesUsed, static_cast<unsigned long long>(g_meshesOk.load()),
      static_cast<unsigned long long>(g_meshesRejected.load()), static_cast<unsigned long long>(g_tableFull.load()),
      static_cast<unsigned long long>(g_faults.load()));
  Log("  shadow recorder %s tables: keys %u of %zu, meshes %u of %zu; meshes relearnt at a reused address %llu; "
      "compactions %llu (replaced tables freed %llu%s)%s%s",
      label, g_tab.keysUsed, kKeyTable, g_tab.meshesUsed, kMeshTable,
      static_cast<unsigned long long>(g_meshRelearnt.load()), static_cast<unsigned long long>(g_compactions.load()),
      static_cast<unsigned long long>(g_oldFreed.load()), g_tabOld.keys ? ", one set still in use" : "",
      g_compactions.load() ? "; last: " : "", g_compactions.load() ? CompactText(g_lastCompact).c_str() : "");
  Log("  shadow recorder %s sort hook: %s; %.0f collection sorts/frame, %.2f job starts/frame from it", label,
      g_sortPatched ? "on" : "off (jobs start at render entry)", g_sortCalls.load() / f, g_sortStarts.load() / f);
  for (int c = 0; c < kSlots; ++c) {
    if (!InScope(scope, c)) continue;
    const Stat& s = g_casc[c].st;
    const uint64_t passes = s.passes.load(), exec = s.passReason[kPExecuted].load(), casters = s.casters.load();
    const uint64_t used = s.jobsUsed.load();
    auto ms = [&](const std::atomic<uint64_t>& ns) { return ns.load() / 1e6 / f; };
    Log("  shadow recorder %s cascade %d: %.2f passes/frame, %llu of %llu executed (%.1f%%); casters in the jobs used "
        "%.0f/frame, drawn by the command list %.0f/frame (%.1f%%, textured %.0f/frame); %llu jobs, %llu used, %llu "
        "refused (worker busy)",
        label, c, passes / f, static_cast<unsigned long long>(exec), static_cast<unsigned long long>(passes),
        passes ? 100.0 * exec / passes : 0.0, casters / f, s.recorded.load() / f,
        casters ? 100.0 * s.recorded.load() / casters : 0.0, s.textured.load() / f,
        static_cast<unsigned long long>(s.jobs.load()), static_cast<unsigned long long>(used),
        static_cast<unsigned long long>(s.refused.load()));
    Log("  shadow recorder %s cascade %d times (ms/frame): worker build %.3f + record %.3f (per job %.3f + %.3f; "
        "the primary's commit %.3f and key resolve %.3f per job); "
        "render thread: wait %.3f (max %.3f ms), checks %.3f, replay + b7 copy + execute %.3f, restore %.3f; CB ring "
        "%.2f MB/frame; streaming replays %.0f/frame; texture snapshots %llu early (%llu before render entry), %llu at "
        "the pass (%.0f keys/frame); jobs re-armed after a top-level pass (late, or a helper still ending) %llu, stale "
        "early starts dropped %llu",
        label, c, ms(s.buildNs), ms(s.recordNs), used ? s.buildNs.load() / 1e6 / used : 0.0,
        used ? s.recordNs.load() / 1e6 / used : 0.0, used ? s.commitNs.load() / 1e6 / used : 0.0,
        used ? s.resolveNs.load() / 1e6 / used : 0.0, ms(s.waitNs), s.waitMaxNs.load() / 1e6, ms(s.checkNs),
        ms(s.execNs), ms(s.restoreNs), s.cbBytes.load() / 1048576.0 / f, s.vt23.load() / f,
        static_cast<unsigned long long>(s.snapEarly.load()), static_cast<unsigned long long>(s.snapPre.load()),
        static_cast<unsigned long long>(s.snapLate.load()), s.snapKeys.load() / f,
        static_cast<unsigned long long>(s.rearmLate.load()), static_cast<unsigned long long>(s.staleStart.load()));
    const double tl = s.tlSamples.load() ? 1e6 * s.tlSamples.load() : 1.0;  // ns sums -> ms per job (signed)
    Log("  shadow recorder %s cascade %d draws: %.0f/frame for %.0f recorded casters (%.0f on helper lists, %llu split "
        "jobs, %.2f helpers queued per job, %llu helper late), %.0f groups/frame; render thread: replay+checks %.3f, "
        "ExecuteCommandList %.3f ms/frame; timeline from RenderGraph::render entry (ms, mean per used job, negative = "
        "before): start %.3f (%llu of %llu started by the sort hook), committed %.3f, stage A %.3f, snapshot %.3f "
        "(%llu jobs), primary done %.3f, helpers done %.3f (%llu), pass %.3f after %.1f top-level passes; stage A "
        "reads %.1f%% on the helpers",
        label, c, (s.draws.load() + s.drawsHelper.load()) / f, s.recorded.load() / f, s.drawsHelper.load() / f,
        static_cast<unsigned long long>(s.splitJobs.load()), used ? static_cast<double>(s.helpersQueued.load()) / used : 0.0,
        static_cast<unsigned long long>(s.helperLate.load()),
        s.groups.load() / f, ms(s.replayNs), ms(s.executeNs), s.tlStart.load() / tl,
        static_cast<unsigned long long>(s.early.load()), static_cast<unsigned long long>(s.tlSamples.load()),
        s.tlCommit.load() / tl, s.tlStageA.load() / tl,
        s.tlSnapSamples.load() ? s.tlSnap.load() / (1e6 * s.tlSnapSamples.load()) : 0.0,
        static_cast<unsigned long long>(s.tlSnapSamples.load()), s.tlDone.load() / tl,
        s.tlHelperSamples.load() ? s.tlHelper.load() / (1e6 * s.tlHelperSamples.load()) : 0.0,
        static_cast<unsigned long long>(s.tlHelperSamples.load()), s.tlPass.load() / tl,
        s.tlSamples.load() ? static_cast<double>(s.tlTop.load()) / s.tlSamples.load() : 0.0,
        s.casterReads.load() ? 100.0 * s.preHelper.load() / s.casterReads.load() : 0.0);
    std::string line;
    char buf[200];
    for (int r = 1; r < kPassReasons; ++r) {
      if (!s.passReason[r].load()) continue;
      snprintf(buf, sizeof(buf), "%s%s %llu", line.empty() ? "" : "; ", kPassReasonName[r],
               static_cast<unsigned long long>(s.passReason[r].load()));
      line += buf;
    }
    Log("  shadow recorder %s cascade %d passes drawn stock: %s", label, c, line.empty() ? "none" : line.c_str());
    line.clear();
    for (int r = 1; r < kCasterReasons; ++r) {
      if (!s.casterReason[r].load()) continue;
      snprintf(buf, sizeof(buf), "%s%s %.1f", line.empty() ? "" : "; ", kCasterReasonName[r],
               s.casterReason[r].load() / f);
      line += buf;
    }
    Log("  shadow recorder %s cascade %d residual casters/frame (DCS draws them): %s", label, c,
        line.empty() ? "none" : line.c_str());
    if (s.verifyPasses.load() || s.verifySkipped.load() || g_verify.load())
      Log("  shadow recorder %s cascade %d verify: %llu passes compared (%llu not compared: no command list "
          "executed), %llu with differences, %llu of %llu texels differ, %llu compare errors (format %d)",
          label, c, static_cast<unsigned long long>(s.verifyPasses.load()),
          static_cast<unsigned long long>(s.verifySkipped.load()),
          static_cast<unsigned long long>(s.verifyMismatch.load()),
          static_cast<unsigned long long>(s.verifyBadTexels.load()),
          static_cast<unsigned long long>(s.verifyTexels.load()), static_cast<unsigned long long>(s.verifyErrors.load()),
          static_cast<int>(shadowbatch::g_lastFormat));
  }
  Log("  shadow recorder %s texture table: %u entries live, %.1f built/frame, %.1f rebuilt/frame, %llu maintenances "
      "deferred (lock busy), %llu table full; render-target mip replays %.2f/frame; built as: usable %llu, class %llu, "
      "0x678 %llu, mip-set %llu, swap due %llu, fault %llu",
      label, g_tex.live, g_texBuilt.load() / f, g_texRefreshed.load() / f,
      static_cast<unsigned long long>(g_texDeferred.load()), static_cast<unsigned long long>(g_texFull.load()),
      g_rtReplays.load() / f, static_cast<unsigned long long>(g_texWhy[kTwOk]),
      static_cast<unsigned long long>(g_texWhy[kTwClass]), static_cast<unsigned long long>(g_texWhy[kTw678]),
      static_cast<unsigned long long>(g_texWhy[kTwMipSet]), static_cast<unsigned long long>(g_texWhy[kTwSwap]),
      static_cast<unsigned long long>(g_texWhy[kTwFault]));
  LogNest(label, f);
  Log("  shadow recorder %s: texture class residuals (since start): no set array %llu, record out of range %llu; "
      "classes not replicated: %s",
      label, static_cast<unsigned long long>(g_classNoSets.load()), static_cast<unsigned long long>(g_classRange.load()),
      CensusText(g_census).c_str());
}


// ---------------------------------------------------------------------------
// Drawn-stock reasons between two snapshots (view profile lines)
// ---------------------------------------------------------------------------
// "name a.aa/frame" for the nonzero reasons from index first, most frequent
// first, at most top of them. Pure.
std::string ReasonList(const char* const* names, const uint64_t* a, const uint64_t* b, int n, int first,
                       double frames, int top) {
  std::vector<std::pair<uint64_t, int>> v;
  for (int r = first; r < n; ++r)
    if (b[r] > a[r]) v.push_back({b[r] - a[r], r});
  std::sort(v.begin(), v.end(), [](const std::pair<uint64_t, int>& x, const std::pair<uint64_t, int>& y) {
    return x.first != y.first ? x.first > y.first : x.second < y.second;
  });
  const double f = frames > 0 ? frames : 1.0;
  std::string s;
  char buf[256];
  for (size_t i = 0; i < v.size() && static_cast<int>(i) < top; ++i) {
    snprintf(buf, sizeof(buf), "%s%s %.2f", s.empty() ? "" : ", ", names[v[i].second], v[i].first / f);
    s += buf;
  }
  if (v.size() > static_cast<size_t>(top)) s += ", ...";
  return s.empty() ? "none" : s;
}

struct StockSnap {
  uint64_t passes = 0, executed = 0;
  uint64_t pass[kPassReasons] = {};
  uint64_t caster[kCasterReasons] = {};
  uint64_t late[kSlots] = {};
  uint64_t lateN[kSlots] = {};
  int64_t latePass[kSlots] = {}, lateStart[kSlots] = {}, lateStageA[kSlots] = {}, lateDone[kSlots] = {};
  uint64_t tlN[kSlots] = {}, tlSnapN[kSlots] = {}, lateSnapN[kSlots] = {};
  int64_t tlStageA[kSlots] = {}, tlDone[kSlots] = {}, tlPass[kSlots] = {}, tlP1[kSlots] = {}, tlSnap[kSlots] = {};
  int64_t lateP1[kSlots] = {}, lateSnap[kSlots] = {};
  int64_t tlCommit[kSlots] = {}, lateCommit[kSlots] = {};
  uint64_t used[kSlots] = {}, helpers[kSlots] = {};
  LoadSnap load;
};

StockSnap TakeStock() {
  StockSnap s;
  const auto rl = std::memory_order_relaxed;
  for (int c = 0; c < kSlots; ++c) {
    const Stat& st = g_casc[c].st;
    s.passes += st.passes.load(rl);
    for (int r = 0; r < kPassReasons; ++r) s.pass[r] += st.passReason[r].load(rl);
    for (int r = 0; r < kCasterReasons; ++r) s.caster[r] += st.casterReason[r].load(rl);
    s.late[c] = st.passReason[kPLate].load(rl);
    s.lateN[c] = st.lateSamples.load(rl);
    s.latePass[c] = st.latePass.load(rl);
    s.lateStart[c] = st.lateStart.load(rl);
    s.lateStageA[c] = st.lateStageA.load(rl);
    s.lateDone[c] = st.lateDone.load(rl);
    s.tlN[c] = st.tlSamples.load(rl);
    s.tlStageA[c] = st.tlStageA.load(rl);
    s.tlDone[c] = st.tlDone.load(rl);
    s.tlPass[c] = st.tlPass.load(rl);
    s.tlP1[c] = st.tlP1.load(rl);
    s.tlSnapN[c] = st.tlSnapSamples.load(rl);
    s.tlSnap[c] = st.tlSnap.load(rl);
    s.lateP1[c] = st.lateP1.load(rl);
    s.lateSnapN[c] = st.lateSnapSamples.load(rl);
    s.lateSnap[c] = st.lateSnap.load(rl);
    s.tlCommit[c] = st.tlCommit.load(rl);
    s.lateCommit[c] = st.lateCommit.load(rl);
    s.used[c] = st.jobsUsed.load(rl);
    s.helpers[c] = st.helpersQueued.load(rl);
  }
  s.executed = s.pass[kPExecuted];
  s.load = TakeLoad(g_load);
  return s;
}

// Per frame: the recorded cascades' passes drawn stock by reason (late per
// cascade), and the residual casters' top reasons.
std::string StockText(const StockSnap& a, const StockSnap& b, double frames) {
  const double f = frames > 0 ? frames : 1.0;
  char buf[256];
  snprintf(buf, sizeof(buf), "passes %.2f/frame, executed %.2f; late by cascade %.2f %.2f %.2f %.2f; stock: ",
           (b.passes - a.passes) / f, (b.executed - a.executed) / f, (b.late[0] - a.late[0]) / f,
           (b.late[1] - a.late[1]) / f, (b.late[2] - a.late[2]) / f, (b.late[3] - a.late[3]) / f);
  std::string s = buf;
  s += ReasonList(kPassReasonName, a.pass, b.pass, kPassReasons, 1, frames, 6);
  s += "; residual casters: ";
  s += ReasonList(kCasterReasonName, a.caster, b.caster, kCasterReasons, 2, frames, 4);  // not SMR/model: never
  // Per cascade from the render entry (ms): jobs in time (committed, stage A, untextured, done, pass; helpers per
  // used job), late jobs (pass, start, committed, stage A, untextured, done).
  for (int c = 0; c < kSlots; ++c) {
    const uint64_t m = b.tlN[c] - a.tlN[c];
    if (m) {
      const double d = 1e6 * m;
      const uint64_t sn = b.tlSnapN[c] - a.tlSnapN[c];
      const uint64_t u = b.used[c] - a.used[c];
      snprintf(buf, sizeof(buf), "; c%d in time (%llu, %.1f helpers): committed %.2f, stage A %.2f, untextured "
               "recorded %.2f, snapshot %.2f (%llu), done %.2f, pass %.2f",
               c, static_cast<unsigned long long>(m), u ? static_cast<double>(b.helpers[c] - a.helpers[c]) / u : 0.0,
               (b.tlCommit[c] - a.tlCommit[c]) / d, (b.tlStageA[c] - a.tlStageA[c]) / d, (b.tlP1[c] - a.tlP1[c]) / d,
               sn ? (b.tlSnap[c] - a.tlSnap[c]) / (1e6 * sn) : 0.0, static_cast<unsigned long long>(sn),
               (b.tlDone[c] - a.tlDone[c]) / d, (b.tlPass[c] - a.tlPass[c]) / d);
      s += buf;
    }
    const uint64_t n = b.lateN[c] - a.lateN[c];
    if (!n) continue;
    const double d = 1e6 * n;
    const uint64_t sn = b.lateSnapN[c] - a.lateSnapN[c];
    snprintf(buf, sizeof(buf),
             "; late c%d (%llu): pass %.2f, start %.2f, committed %.2f, stage A %.2f, untextured recorded %.2f, "
             "snapshot %.2f (%llu), done %.2f",
             c, static_cast<unsigned long long>(n), (b.latePass[c] - a.latePass[c]) / d,
             (b.lateStart[c] - a.lateStart[c]) / d, (b.lateCommit[c] - a.lateCommit[c]) / d,
             (b.lateStageA[c] - a.lateStageA[c]) / d, (b.lateP1[c] - a.lateP1[c]) / d,
             sn ? (b.lateSnap[c] - a.lateSnap[c]) / (1e6 * sn) : 0.0, static_cast<unsigned long long>(sn),
             (b.lateDone[c] - a.lateDone[c]) / d);
    s += buf;
  }
  s += "; ";
  s += LoadText(a.load, b.load, frames, g_tscHz);
  return s;
}
