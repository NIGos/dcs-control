// RenderGraph::render entry: arming, stale jobs
// Part of gb_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Render thread: RenderGraph::render entry; arming; stale jobs
// ---------------------------------------------------------------------------
size_t VectorCountGuarded(void* rg, void* renderables) {
  __try {
    return shadowbatch::VectorCountRaw(static_cast<uint8_t*>(rg), renderables);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}

// Arms slot s's job for its next render entry (render thread, worker idle).
// The timeline of the slot's last late job, from the render entry it served
// (workers idle).
void NoteLate(Slot& sl, const Job& j) {
  if (!sl.lateEntry) return;
  const int64_t e = sl.lateEntry;
  sl.lateEntry = 0;
  if (!j.tStart) return;
  int64_t done = j.tDone;
  for (int r = 0; r < kThreads; ++r) done = (std::max)(done, j.tRecDone[r]);
  if (done < j.tStart) return;  // aborted before it finished
  Stat& st = sl.st;
  st.lateSamples++;
  st.latePass += QpcNs(e, sl.latePassQpc);
  st.lateStart += QpcNs(e, j.tStart);
  st.lateBuilt += QpcNs(e, j.tBuilt >= j.tStart ? j.tBuilt : done);
  st.lateDone += QpcNs(e, done);
  NoteWork(sl, JobWorkUs(j));
}

bool Arm(int s) {
  Slot& sl = g_slot[s];
  if (!sl.job || sl.armed) return sl.armed;
  const Learned& l = sl.learn;
  if (!l.haveVec || !l.target || !l.ratioOk) return false;
  if (SlotBusy(s)) {  // a late job's primary or helper still reads it
    sl.st.refused++;
    return false;
  }
  Job& j = *sl.job;
  NoteLate(sl, j);
  DropPoolLists(s);
  ReleaseSegLists(j);
  ReleaseTargetRefs(j);
  j.vec = nullptr;
  j.flags = l.flags;
  j.scope = g_scope.load();
  j.island = g_island.load();
  const bool slack = sl.slackMs > kSlackMs;
  j.keyScope = KeyScopeOf(s);
  j.cockpit = g_cockpit.load();
  j.armById = g_idMode;
  j.armKey = sl.id;
  j.armVol = sl.lvol;
  j.armSm = sl.lsm;
  j.armVrank = sl.lvrank;
  j.maxSeg = g_maxSeg.load();
  if (slack) {
    j.island = (std::min)(j.island, kSlackIsland);
    j.maxSeg = kMaxSegments;
    sl.st.slackJobs++;
  }
  ReleaseRedo(j);
  j.stride = g_verify.load() ? g_stride.load() : 0;
  for (UINT k = 0; k < kRtv; ++k)
    if ((j.rtv[k] = l.rtv[k])) j.rtv[k]->AddRef();
  if ((j.dsv = l.dsv)) j.dsv->AddRef();
  j.nvp = l.nvp;
  j.nsc = l.nsc;
  memcpy(j.vp, l.vp, sizeof(j.vp));
  memcpy(j.sc, l.sc, sizeof(j.sc));
  for (int st = 0; st < 2; ++st)
    for (int k = 0; k < 3; ++k)
      // Referenced: LearnTarget may replace sl.ours (a size change) while
      // this job still records on a worker, which then bound a released
      // buffer. Released with the job's other target references.
      if ((j.ctxRef[st][k] = j.ctxBuf[st][k] = l.ctxBytes[st][k] ? sl.ours[st][k] : nullptr)) j.ctxRef[st][k]->AddRef();
  for (int st = 0; st < 2; ++st)
    for (UINT q = kPoolFirst; q < kSampSlots; ++q)
      if ((j.pool[st][q] = l.pool[st][q])) j.pool[st][q]->AddRef();
  memcpy(j.ratio, l.ratio, kRatioLen);
  j.ratioFb = l.ratioFb;
  j.ratioVp[0] = l.ratioVp[0];
  j.ratioVp[1] = l.ratioVp[1];
  j.front = &sl.front;
  for (int k = 0; k < kMaxSegments; ++k) j.execObj[k] = &sl.exec[k];
  j.env = &g_env;
  j.tabSnap = g_tab;  // the arrays this job reads, whatever a compaction does meanwhile
  j.tab = &j.tabSnap;
  j.tex = &g_tex;
  j.texLock = &g_texLock;
  j.useGen = g_entryGen + 1;
  j.result = kBuildNone;
  j.startedEarly = false;
  j.entryGen = 0;
  j.tStart = j.tDone = 0;
  j.armRg = l.rg;
  j.armIdx = l.idx;
  defrec::ResetAtArm(j.start, j.startMark);
  defrec::ResetAtArm(j.preGo, j.preGoMark);
  defrec::ResetAtArm(j.recGo, j.recGoMark);
  j.preState.store(kGoWait, std::memory_order_relaxed);
  j.recState.store(kGoWait, std::memory_order_relaxed);
  j.started.store(0, std::memory_order_relaxed);
  j.ready.store(0, std::memory_order_relaxed);
  j.recFail.store(0, std::memory_order_relaxed);
  j.recWorkers = 1;
  j.pieceCount = 0;
  ClearRequests(j);
  j.phase.store(kJobEmpty, std::memory_order_relaxed);
  j.startState.store(kStartArmed, std::memory_order_release);  // the sort hook may start it from here on
  // Helpers first (they wait for stage A to open); a busy one (a late job) is left out.
  j.helpers = 0;
  const uint32_t helpers = HelpersFor(sl.workUs, (std::min)(g_helpers.load(), static_cast<uint32_t>(g_threads - 1)));
  static const defrec::JobFn kHelper[kThreads - 1] = {&HelperMain<1>, &HelperMain<2>};
  for (uint32_t h = 0; h < helpers; ++h)
    if (WkOk(s, static_cast<int>(h) + 1) && g_pool.Submit(Wk(s, static_cast<int>(h) + 1), kHelper[h], &j, nullptr))
      ++j.helpers;
  if (!g_pool.Submit(s, &JobMain, &j, nullptr)) {
    int st = kStartArmed;
    if (!j.startState.compare_exchange_strong(st, kStartIdle)) j.startState.store(kStartIdle);
    ReleaseHelpers(j);
    sl.st.refused++;
    return false;
  }
  sl.armed = true;
  sl.st.jobs++;
  return true;
}

// An armed job whose render entry passed without its pass: released once its
// worker is idle. False while it still runs.
bool DropStale(int s) {
  Slot& sl = g_slot[s];
  if (SlotBusy(s)) {
    const int64_t t0 = defrec::Qpc();
    while (SlotBusy(s) && (defrec::Qpc() - t0) * defrec::QpcToUs() < 200.0) _mm_pause();
    if (SlotBusy(s)) return false;
  }
  DropPoolLists(s);
  ReleaseSegLists(*sl.job);
  sl.armed = false;
  return true;
}

// A job started (by Scene's sort) for an earlier frame than this entry's:
// started, not yet given to an entry, and started before the previous entry
// or pass of its graph. Pure (offline tests).
inline bool StaleStart(int startState, uint32_t entryGen, int64_t tStart, int64_t prevEntry) {
  return startState == kStartRun && !entryGen && (!prevEntry || tStart < prevEntry);
}

// The replaced tables are in use while a job armed with them is armed or its
// workers run (render thread).
bool OldTablesInUse() {
  for (int s = 0; s < kSlots; ++s) {
    const Slot& sl = g_slot[s];
    if (sl.job && SharesArrays(sl.job->tabSnap, g_tabOld) && (sl.armed || SlotBusy(s))) return true;
  }
  return false;
}

// Long sessions (render thread, the G-buffer graph's render entry, before its
// jobs are armed): shadow_rec.h's MaintainTables for the G-buffer tables.
void MaintainTables() {
  if (g_tabOld.keys || g_tabOld.reads || g_tabOld.mesh.meshes) {
    if (OldTablesInUse()) return;
    FreeTables(g_tabOld);
    g_oldFreed++;
  }
  if (!g_tab.keys || !g_tab.reads || !g_tab.mesh.meshes ||
      !shrec::CompactDue(g_plan, g_tab.keysUsed, g_tab.mesh.meshesUsed, g_tab.readsUsed, g_tableFull.load(),
                         g_entryGen))
    return;
  const int64_t t0 = defrec::Qpc();
  Tables nt;
  auto done = [&] {
    shrec::CompactDone(g_plan, g_tab.keysUsed, kKeyTable, g_tab.mesh.meshesUsed, g_tableFull.load(), g_entryGen);
    g_plan.nextReads = shrec::NextAt(g_tab.readsUsed, kReadsTable);
  };
  if (!AllocTables(nt)) {
    FreeTables(nt);
    done();
    return;
  }
  shrec::CompactStats cs;
  CompactInto(g_tab, nt, g_entryGen, shrec::kEvictAge, cs);
  g_tabOld = g_tab;
  g_tab = nt;
  cs.ms = (defrec::Qpc() - t0) * defrec::QpcToUs() / 1000.0;
  g_lastCompact = cs;
  done();
  Log("gbuffer recorder: tables compacted (#%llu, render entry %u): %s",
      static_cast<unsigned long long>(++g_compactions), g_entryGen, shrec::CompactText(cs).c_str());
}

void OnRenderBody(void* rg, void* renderables) {
  if (!g_renderTid || GetCurrentThreadId() != g_renderTid) return;
  g_inside.fetch_add(1);
  g_entries++;
  if (!g_gbRg || rg == g_gbRg) {
    g_ordinal = 0;
    ++g_entryGen;
    g_entryQpc = defrec::Qpc();
    g_gbRgEntryQpc = g_entryQpc;
    // The quad filter matched nothing in a whole frame of executions (volumes not the executions' own): off.
    if (g_frameQuad.n && g_frameExecs && !g_frameCounted && ++g_quadMissFrames >= 30 && g_quadFilterOn) {
      g_quadFilterOn = false;
      Log("%s", kQuadFilterDroppedLine);
    } else if (g_frameCounted) {
      g_quadMissFrames = 0;
    }
    g_frameExecs = g_frameCounted = 0;
    if (g_idMode && EndFrame(g_bind) && Active()) {
      if (SeqAmbiguous(g_bind.base)) {
        char why[160];
        snprintf(why, sizeof(why), "executions share a viewport tag: %u non-cockpit, first tag 0x%x", g_bind.base.n,
                 g_bind.base.id[0].tag);
        FallbackToOrdinal(why);
      } else {
        Rebind();
      }
    }
  }
  // Self-check: a bound slot that has not run for a while although G-buffer executions did.
  static uint64_t s_execsAt = 0;
  static int64_t s_checkQpc = 0;
  const int64_t nowQpc = defrec::Qpc();
  if (g_idMode && Active() && nowQpc - s_checkQpc > MsTicks(1000.0)) {
    const uint64_t execs = g_gbExecs.load();
    const bool ran = execs != s_execsAt;
    const int64_t now = nowQpc;
    s_execsAt = execs;
    s_checkQpc = now;
    for (int s = 0; s < g_poolSlots && g_idMode; ++s) {
      const Slot& sl = g_slot[s];
      if (SlotStarved(sl.id.ok, sl.lastPassQpc, sl.boundQpc, now, MsTicks(kStarvedMs), ran)) {
        char why[160];
        snprintf(why, sizeof(why), "slot %d (viewport tag 0x%x, rank %u) saw no execution for %.0f s", s, sl.id.tag,
                 sl.id.rank, kStarvedMs / 1000.0);
        FallbackToOrdinal(why);
      }
    }
  }
  const bool active = Active();
  shrec::TexIdleStep(g_tex, g_texLock, g_texIdle, active);  // R77
  BackoffMissionStep();  // REVIEW_R7 #5: the probe back-offs start empty in a new mission
  if (active && (!g_gbRg || rg == g_gbRg)) g_activeEntryGen = g_entryGen;
  // Paused (kill switch, bench mode 29, the R30 governor's stage 3): the
  // entry mark still advances, so a job a sort started just before the pause
  // counts as stale at the first entry after the resume (DropStale) instead
  // of reaching its pass, where only the vector check would stop it. The
  // shadow recorder's mark (g_cascEntryQpc) always advanced.
  if (!active && rg == g_gbRg) g_gbEntryQpc = g_entryQpc;
  if (active && rg == g_gbRg) {
    MaintainTables();  // the key, read-set and mesh tables (long sessions)
    const int64_t prevEntry = g_lastPassQpc > g_gbEntryQpc ? g_lastPassQpc : g_gbEntryQpc;
    g_gbEntryQpc = g_entryQpc;
    size_t count = SIZE_MAX;
    for (int s = 0; s < kSlots; ++s) {
      Slot& sl = g_slot[s];
      if (!sl.job || !sl.learn.haveVec || sl.learn.rg != rg) continue;
      Job& j = *sl.job;
      const int st = j.startState.load();
      const bool oldStart = StaleStart(st, j.entryGen, j.tStart, prevEntry);
      if (oldStart) sl.st.staleStart++;
      if (sl.armed && (j.entryGen || oldStart || st == kStartAbort) && !DropStale(s)) {
        sl.st.refused++;
        continue;
      }
      if (!sl.armed && !Arm(s)) continue;
      if (g_ownAsideHint.load(std::memory_order_relaxed)) {  // the ownship's passes are drawn stock: no job
        g_ownAsideJobsSkipped++;
        continue;
      }
      if (count == SIZE_MAX) count = VectorCountGuarded(rg, renderables);
      if (sl.lvol || g_idMode) {  // this frame's index of the slot's execution (other views shift them)
        const int idx = sl.lvol ? CollFindVolGuarded(rg, sl.lsm, sl.lvol, sl.lvrank) : CollFindGuarded(rg, sl.id);
        if (idx < 0) continue;
        sl.learn.idx = static_cast<uint32_t>(idx);
      }
      if (sl.learn.idx >= count) continue;
      // R73: not started by the sort hook and no G-buffer collection sorted
      // since the last frame-heap reset: the vector may name recycled memory.
      // Not started; it stays armed (a later sort may start it, else its start
      // wait expires and it is dropped as stale) and the pass is drawn stock.
      void** const vec = reinterpret_cast<void**>(static_cast<uint8_t*>(renderables) + sl.learn.idx * 24);
      if (j.startState.load(std::memory_order_acquire) == kStartArmed) {
        if (!EntryVectorFresh()) {
          // An empty vector names nothing (the job builds no segment, the
          // pass is stock as before): started as before, counted apart.
          if (!VectorEmptyGuarded(vec)) {
            g_unsortedStarts.fetch_add(1, std::memory_order_relaxed);
            continue;
          }
          g_unsortedEmpty.fetch_add(1, std::memory_order_relaxed);
        }
        g_entryStarts.fetch_add(1, std::memory_order_relaxed);
      }
      StartJob(j, vec, false);
      j.entryGen = g_entryGen;
    }
  }
  g_inside.fetch_sub(1);
}

void OnRender(void* rg, void* renderables) {
  if (shadowbatch::RenderObserverFn p = g_prevObserver) p(rg, renderables);
  const int lvl = t_dcs;
  __try {
    OnRenderBody(rg, renderables);
  } __except (GbFilter(GetExceptionCode(), lvl)) {
    Contained("the render entry", GetExceptionCode(), lvl);
    g_inside.fetch_sub(1);  // the body's own decrement did not run
  }
}

// A collection's vector is final (Scene's sort, pool thread): start the armed
// job watching it.
void OnSortedBody(void** out) {
  if (g_shutdown.load(std::memory_order_relaxed)) return;
  NoteSorted(out);  // R73: every sort (armed or not, on or off), for the render-entry start's check
  if (!g_on.load(std::memory_order_relaxed) || g_disabled.load(std::memory_order_relaxed)) return;
  for (int s = 0; s < kSlots; ++s) {
    Job* j = g_jobPub[s].load(std::memory_order_acquire);
    if (!j || j->startState.load(std::memory_order_acquire) != kStartArmed) continue;
    uint8_t* base = shrec::ArrayBaseGuarded(j->armRg);
    if (!base) continue;
    if (j->armVol) {
      const intptr_t d = reinterpret_cast<uint8_t*>(out) - base;
      if (d >= 0 && d % 24 == 0 && d / 24 <= 0xffff &&
          CollIsVolGuarded(j->armRg, static_cast<uint32_t>(d / 24), j->armSm, j->armVol, j->armVrank))
        StartJob(*j, out, true);
    } else if (j->armById) {
      const intptr_t d = reinterpret_cast<uint8_t*>(out) - base;
      if (d >= 0 && d % 24 == 0 && d / 24 <= 0xffff &&
          CollIsGuarded(j->armRg, static_cast<uint32_t>(d / 24), j->armKey))
        StartJob(*j, out, true);
    } else if (reinterpret_cast<uint8_t*>(out) == base + static_cast<size_t>(j->armIdx) * 24) {
      StartJob(*j, out, true);
    }
  }
}

void OnSorted(void** out) {
  const int lvl = t_dcs;
  __try {
    OnSortedBody(out);
  } __except (GbFilter(GetExceptionCode(), lvl)) {
    Contained("the sort observer", GetExceptionCode(), lvl);
  }
}
