// The front entry, segments recorded again when their textures changed, their execution
// Part of gb_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Render thread: the pass
// ---------------------------------------------------------------------------
enum : int { kPsNone = 0, kPsArmed, kPsLive, kPsStock, kPsStockRun };
struct PassCtx {
  int slot = 0;
  Job* job = nullptr;
  ID3D11CommandList* cl[kMaxPieces] = {};  // by piece
  int state = kPsNone;
  int reason = kPNoJob;
  bool front = false;
  int probesLeft = 0;
  size_t cursor = 0;
  uint32_t flags = 0;
  ID3D11Buffer* frontCtx[2][3] = {};  // identity only
  void* pool[2][kSampSlots] = {};      // VS, PS s5-s15 at the front entry (identity only)
  void* fb = nullptr;
  int32_t vpd[2] = {};
  bool ratioSeen = false;
  uint8_t segDone[kMaxSegments] = {};
  uint8_t segWhy[kMaxSegments] = {};
  int verify = 0;  // 1: capture the targets at the front (run 1), 2: check the views (run 2)
  bool captured = false, sameViews = false, stateBad = false;
  const char* captureWhy = nullptr;
  uint64_t frontNs = 0, execNs = 0, executeNs = 0;
  uint32_t replays = 0;
};
PassCtx* g_pass = nullptr;
void PlanRedo(PassCtx& pc, uint32_t from, uint32_t to);

void FrontBody(void* self, void* ctx) {
  (void)ctx;
  PassCtx* pc = g_pass;
  if (!pc || GetCurrentThreadId() != g_renderTid || static_cast<LoopObj*>(self)->slot != pc->slot) return;
  const int64_t t0 = defrec::Qpc();
  pc->front = true;
  Slot& sl = g_slot[pc->slot];
  Target t;
  ReadTarget(g_ctx, t);
  pc->flags = t.flags;
  for (int s = 0; s < 2; ++s)
    for (int k = 0; k < 3; ++k) pc->frontCtx[s][k] = t.ctx[s][k];
  for (int s = 0; s < 2; ++s)
    for (UINT q = 0; q < kSampSlots; ++q) pc->pool[s][q] = t.pool[s][q];
  pc->fb = t.fb;
  pc->vpd[0] = t.vpd[0];
  pc->vpd[1] = t.vpd[1];
  if (pc->state == kPsArmed) {  // checked before learning (learning may replace our context buffers)
    const int why = CheckFront(sl, *pc->job, t);
    if (why) {
      pc->state = kPsStock;
      pc->reason = why;
    } else {
      pc->state = kPsLive;
    }
  }
  if (pc->state == kPsLive) PlanRedo(*pc, 0, pc->job->segCount);  // textures changed since the job read them
  LearnTarget(pc->slot, t);
  if (!t.rendererOk || (t.dbg & kDbgBits)) pc->probesLeft = 0;
  if (pc->verify == 1) {
    const char* why = gbverify::Capture();
    pc->captureWhy = why;
    pc->captured = !why;
    if (pc->captured) gbverify::CopyAll(true, false);  // init
  } else if (pc->verify == 2) {
    ID3D11RenderTargetView* rtv[8] = {};
    ID3D11DepthStencilView* dsv = nullptr;
    g_ctx->OMGetRenderTargets(8, rtv, &dsv);
    bool same = static_cast<ID3D11View*>(dsv) == gbverify::g_t[8].view;
    for (int i = 0; i < 8; ++i) same &= static_cast<ID3D11View*>(rtv[i]) == gbverify::g_t[i].view;
    for (auto*& p : rtv) SafeRel(p);
    SafeRel(dsv);
    pc->sameViews = same;
  }
  ReleaseTarget(t);
  pc->frontNs = NsSince(t0);
  return;
}

uint64_t __fastcall FrontVt1(void* self, void* ctx) {
  const int lvl = t_dcs;
  __try {
    FrontBody(self, ctx);
  } __except (GbFilter(GetExceptionCode(), lvl)) {
    Contained("the front entry", GetExceptionCode(), lvl);
    if (PassCtx* pc = g_pass) pc->state = kPsStock;  // the exec entries draw their segments stock
  }
  return 0;
}

// DCS draws segment k's items itself, in order (their own vt[1]).
void DrawSegmentStock(const Job& j, int k, void* ctx) {
  const Seg& s = j.segs[k];
  ++t_dcs;
  for (uint32_t c = s.candFirst; c < s.candEnd; ++c) {
    const Cand& cd = j.cands[c];
    if (!cd.alive) continue;
    void* r = j.snap[cd.item];
    (*reinterpret_cast<Vt1Fn**>(r))[1](r, ctx);
  }
  --t_dcs;
}

// What a residual between segments could have changed in the state the lists
// assume: the renderer's flags (rasterizer index, debug bits) and DCS's sampler
// pool (R19 4.3). 0: unchanged.
int CheckExecEntry(const Job& j) {
  uint32_t flags = 0, dbg = 0;
  if (!shrec::ReadRenderer(&flags, &dbg) || flags != j.flags || (dbg & kDbgBits)) return kSFlags;
  ID3D11SamplerState* now[2][kSampSlots] = {};
  g_ctx->VSGetSamplers(kPoolFirst, kSampSlots - kPoolFirst, &now[0][kPoolFirst]);
  g_ctx->PSGetSamplers(kPoolFirst, kSampSlots - kPoolFirst, &now[1][kPoolFirst]);
  int why = 0;
  for (int st = 0; st < 2; ++st) {
    if (!PoolSame(reinterpret_cast<void* const*>(now[st]), reinterpret_cast<void* const*>(j.pool[st]))) why = kSPool;
    for (auto*& p : now[st]) SafeRel(p);
  }
  return why;
}


// ---- Re-recording segments whose textures changed (render thread) ----
// A texture of a segment that changed after the job read it (another pass
// swapped its mip sets, or a swap is due now) used to make the whole segment
// stock. Instead, at the front entry and at each exec entry, the job builds
// its own entry from the live texture (doing a due swap first: getSRV, as the
// segment's first draw of the texture would; no getSRV of it runs in between
// [I]), re-picks the views of the segment's draws and has an idle worker of
// the slot re-record the segment. The exec checks then compare with the new
// entries, as before.

// The latest entry of the job rebuilt for `e` (nullptr: none).
const TexEntry* RedoOf(const Job& j, const TexEntry* e) {
  for (uint32_t i = j.redoEntCount; i-- > 0;)
    if (j.redoFrom[i] == e) return &j.redoEnt[i];
  return nullptr;
}

bool EntryStaleRaw(const gbbatch::TexEnv& env, const TexEntry& e, uint32_t ver) {
  return e.version.load(std::memory_order_relaxed) != ver || e.slot.load(std::memory_order_relaxed) != kTeLive ||
         !TexCheckRaw(env, e);
}

// The job's own entry for e's texture, built now (nullptr: not usable).
// Plain (callers hold SEH).
const TexEntry* RedoEntryRaw(Job& j, const TexEntry& e, bool swapAhead, Stat& st) {
  const gbbatch::TexEnv& env = j.env->tex;
  if (const TexEntry* r = RedoOf(j, &e))
    if (r->usable && !EntryStaleRaw(env, *r, r->version.load(std::memory_order_relaxed))) return r;
  if (j.redoEntCount == kMaxRedoEnts) return nullptr;
  if (!IsRedoEnt(j, &e)) {  // the table's entry: rebuilt after the pass (the segments now use the job's)
    const_cast<TexEntry&>(e).dirty.store(1, std::memory_order_relaxed);
    if (j.refreshCount < kMaxRefresh) {
      j.refreshId[j.refreshCount] = e.id;
      j.refresh[j.refreshCount++] = &e;
    }
  }
  TexEntry& p = j.redoEnt[j.redoEntCount];
  p.tex = e.tex;
  p.aux = e.aux;
  p.type = e.type;
  p.dirty.store(0, std::memory_order_relaxed);
  uint8_t why = TexBuildRaw(env, p, &g_census);
  if (why == kTwSwap && swapAhead && shadowtex::g_getSrv) {
    const uint64_t zero = 0;  // the size picks a view only; the swap does not depend on it
    shadowtex::g_getSrv(p.tex, reinterpret_cast<void*>(static_cast<intptr_t>(p.aux)), &zero);
    st.swapsAhead++;
    why = TexBuildRaw(env, p, &g_census);
  }
  if (why != kTwOk) {
    TexReleaseViews(p);
    p.usable = 0;
    return nullptr;
  }
  p.slot.store(kTeLive, std::memory_order_release);
  j.redoFrom[j.redoEntCount++] = &e;
  return &p;
}

// Segment k's textures still give the job's views; if not, its draws get the
// rebuilt entries' views and the segment is queued for re-recording. Nothing
// changes for the segment unless every stale entry could be rebuilt and every
// draw's view picked. Plain (callers hold SEH).
void PlanSegRaw(Job& j, uint32_t k, bool swapAhead, Stat& st) {
  const int state = j.redoState[k].load(std::memory_order_acquire);
  if (state == kRedoWant || state == kRedoRun) return;
  const gbbatch::TexEnv& env = j.env->tex;
  const Seg& sg = j.segs[k];
  bool stale = false;
  const bool pf = SmallRt(kSrTexPrefetch);  // prefetches only (SegTexCheckRaw)
  if (pf) TexPfStart(j.segEnts, sg.entFirst, sg.entEnd);
  for (uint32_t q = sg.entFirst; q < sg.entEnd; ++q) {
    if (pf) TexPfAhead(j.segEnts, q, sg.entEnd);
    if (EntryStaleRaw(env, *j.segEnts[q], j.segEntVer[q])) {
      stale = true;
      // Another slot's upkeep wiped the table and a texture of its own took this entry: what the segment draws with is not
      // in it any more. Nothing to rebuild from, the segment is drawn stock.
      if (j.segEnts[q]->id != j.segEntId[q] && !GBREC_FAULT(1)) return;
      if (!RedoEntryRaw(j, *j.segEnts[q], swapAhead, st)) return;
    }
  }
  if (!stale) return;
  // Every draw's views from the newest entries (checked before anything changes).
  for (int pass = 0; pass < 2; ++pass) {
    for (uint32_t c = sg.candFirst; c < sg.candEnd; ++c) {
      const Cand& cd = j.cands[c];
      if (!cd.alive) continue;
      SetRef* sets = j.tsets[cd.thread] + cd.setFirst;
      ID3D11ShaderResourceView** views = j.tviews[cd.thread] + cd.viewFirst;
      const GbKey& key = *cd.key;
      for (uint32_t m = 0; m < cd.setCount; ++m) {
        const TexEntry* e = sets[m].e;
        for (const TexEntry* r = RedoOf(j, e); r; r = RedoOf(j, e)) e = r;
        ID3D11ShaderResourceView* v = nullptr;
        if (!TexPick(*e, sets[m].size, &v)) return;
        if (!pass) continue;
        sets[m].e = e;
        int qv = 0;
        while (qv < key.psTexCount && key.psTexH[qv] != sets[m].h) ++qv;
        if (qv < key.psTexCount) views[qv] = v;  // the last set wins, as stock
      }
    }
  }
  for (uint32_t q = sg.entFirst; q < sg.entEnd; ++q) {
    const TexEntry* e = j.segEnts[q];
    for (const TexEntry* r = RedoOf(j, e); r; r = RedoOf(j, e)) e = r;
    j.segEnts[q] = e;
    j.segEntVer[q] = e->version.load(std::memory_order_relaxed);
    j.segEntId[q] = e->id;
  }
  if (j.redoCl[k]) {
    j.redoCl[k]->Release();
    j.redoCl[k] = nullptr;
  }
  j.redoState[k].store(kRedoWant, std::memory_order_release);
  st.redoPlanned++;
}

bool PlanSegsGuarded(Job& j, uint32_t from, uint32_t to, bool swapAhead, Stat& st) {
  __try {
    for (uint32_t k = from; k < to && k < j.segCount; ++k) PlanSegRaw(j, k, swapAhead, st);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// Queued segments onto the slot's idle workers, in segment order.
void PumpRedoRaw(int s, Job& j) {
  for (uint32_t k = 0; k < j.segCount; ++k) {
    if (j.redoState[k].load(std::memory_order_acquire) != kRedoWant) continue;
    int wk = -1;
    for (int t = 0; t < g_threads && wk < 0; ++t)
      if (WkOk(s, t) && !g_pool.Busy(Wk(s, t))) wk = t;
    if (wk < 0) return;
    j.redoArg[k] = {&j, static_cast<uint8_t>(k), static_cast<uint8_t>(wk)};
    j.redoState[k].store(kRedoRun, std::memory_order_release);
    SafeRel(g_pool.At(Wk(s, wk)).list);  // nothing: our workers finish their own lists
    if (!g_pool.Submit(Wk(s, wk), &RedoMain, &j.redoArg[k], nullptr))
      j.redoState[k].store(kRedoFail, std::memory_order_release);
  }
}

// Nothing more is queued: a segment waiting for its list draws stock. Guarded (j may be what faulted).
void FailWantsRaw(Job& j) {
  for (auto& st : j.redoState) {
    int want = kRedoWant;
    st.compare_exchange_strong(want, kRedoFail);
  }
}
void FailWantsGuarded(Job& j) {
  __try {
    FailWantsRaw(j);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}

void PumpRedo(int s, Job& j) {
  const int lvl = t_dcs;
  __try {
    PumpRedoRaw(s, j);
  } __except (GbFilter(GetExceptionCode(), lvl)) {
    Contained("PumpRedo", GetExceptionCode(), lvl);
    FailWantsGuarded(j);
  }
}

// Render thread: plans segments [from, to) and starts the queued ones.
void PlanRedoRaw(PassCtx& pc, uint32_t from, uint32_t to) {
  if (!g_redoOn.load(std::memory_order_relaxed) || g_disabled.load(std::memory_order_relaxed)) return;
  Job& j = *pc.job;
  Stat& st = g_slot[pc.slot].st;
  const int64_t t0 = defrec::Qpc();
  if (!PlanSegsGuarded(j, from, to, g_swapAhead.load(std::memory_order_relaxed), st)) g_faults++;
  PumpRedo(pc.slot, j);
  st.redoNs += NsSince(t0);
}

void PlanRedo(PassCtx& pc, uint32_t from, uint32_t to) {
  const int lvl = t_dcs;
  __try {
    PlanRedoRaw(pc, from, to);
  } __except (GbFilter(GetExceptionCode(), lvl)) {
    Contained("PlanRedo", GetExceptionCode(), lvl);
  }
}

// Segment k's list(s) at its exec entry: its pieces, or its re-recorded list
// (waited for up to about 2 us per draw, what drawing it stock would cost
// at least). kSExecuted, or kSRedo when the re-recorded list is not there.
int RedoReady(PassCtx& pc, uint32_t k) {
  Job& j = *pc.job;
  int st = j.redoState[k].load(std::memory_order_acquire);
  if (st == kRedoNone) return kSExecuted;
  if (st == kRedoWant) {
    PumpRedo(pc.slot, j);
    st = j.redoState[k].load(std::memory_order_acquire);
  }
  if (st == kRedoRun) {
    const double limit = (std::min)(2000.0, 2.0 * j.segs[k].draws);
    const int64_t t0 = defrec::Qpc();
    const double q = defrec::QpcToUs();
    while ((st = j.redoState[k].load(std::memory_order_acquire)) == kRedoRun && (defrec::Qpc() - t0) * q < limit)
      _mm_pause();
  }
  Stat& s = g_slot[pc.slot].st;
  if (st == kRedoOk && j.redoCl[k]) return kSExecuted;
  (st == kRedoFail ? s.redoFail : s.redoLate)++;
  return kSRedo;
}

// The re-recording part of PlanRedo alone: queued segments go to workers that are free now.
void PumpQueued(PassCtx& pc) {
  if (!g_redoOn.load(std::memory_order_relaxed) || g_disabled.load(std::memory_order_relaxed)) return;
  PumpRedo(pc.slot, *pc.job);
}

// Segment k before its list: kSExecuted when its list (or its re-recorded one) may run now.
// A segment's textures are looked at at the front, as the segment after the one that runs, at its own entry, and after the
// streaming replay. Only the last look decides; the three before it ask the same question (EntryStaleRaw and SegTexCheckRaw
// are one condition on the same entries) so that a worker can re-record in time. [D3D] PayloadLean kPlOneCheck leaves out
// the second and the third: what they would have found, the last look finds, and DCS draws the segment itself, as it always
// did when the last look found something. Not re-recorded there: the plan would do a due swap after the segment's
// streaming requests, DCS asks and swaps texture by texture.
int SegmentEntry(PassCtx& pc, uint32_t k) {
  Job& j = *pc.job;
  if (PayloadLean(kPlOneCheck)) PumpQueued(pc);
  else PlanRedo(pc, k, k + 2);  // a texture swapped by a residual draw
  int why = CheckExecEntry(j);
  if (!why) why = RedoReady(pc, k);
  if (!why) why = ReplayAndCheckGuarded(j, j.segs[k], &pc.replays);
  return GBREC_FAULT(5) && why == kSTexture ? kSExecuted : why;
}

int ExecSegment(PassCtx& pc, int k) {
  Job& j = *pc.job;
  Slot& sl = g_slot[pc.slot];
  const int64_t t0 = defrec::Qpc();
  int why = SegmentEntry(pc, static_cast<uint32_t>(k));
  const bool redo = !why && j.redoState[k].load(std::memory_order_acquire) == kRedoOk;
  if (!why) {
    // DCS's b6-b8 as bound now, into ours (GPU timeline: right before the list).
    ID3D11Buffer* now[2][3] = {};
    g_ctx->VSGetConstantBuffers(kCtx0, 3, now[0]);
    g_ctx->PSGetConstantBuffers(kCtx0, 3, now[1]);
    for (int s = 0; s < 2 && !why; ++s)
      for (int q = 0; q < 3 && !why; ++q) {
        if (!j.ctxBuf[s][q]) continue;
        UINT bytes = 0;
        if (now[s][q]) {
          D3D11_BUFFER_DESC d;
          now[s][q]->GetDesc(&d);
          bytes = d.ByteWidth;
        }
        if (!now[s][q] || bytes != sl.oursBytes[s][q]) why = kSCtx;
      }
    if (!why)
      for (int s = 0; s < 2; ++s)
        for (int q = 0; q < 3; ++q)
          if (j.ctxBuf[s][q]) g_ctx->CopyResource(j.ctxBuf[s][q], now[s][q]);
    for (auto& row : now)
      for (auto*& p : row) SafeRel(p);
  }
  if (!why && j.cockpit) {
    uint32_t seen = 0, drawn = 0;
    why = RtCheckGuarded(j, j.segs[k], &seen, &drawn);
    sl.st.rtSeen += seen;
    sl.st.rtDrawn += drawn;
    if (why == kSRtBound) sl.st.rtBound++;
    if (why == kSFault) g_faults++;
  }
  if (!why) {
    uint32_t rt = 0;
    if (!ReplayRtGuarded(j, j.segs[k], &rt)) {
      g_faults++;
      why = kSFault;
    }
    sl.st.rtReplays += rt;
  }
  if (!why) {
    defrec::PassState before = {}, after = {};
    const bool t9 = pc.verify == 2;
    if (t9) defrec::Capture(g_ctx, &before);
    const int64_t e0 = defrec::Qpc();
    const defrec::OwnedWritesEcl owned;  // the lists write tagged buffers only (deferred_rec.h List writes)
    if (redo) {
      g_ctx->ExecuteCommandList(j.redoCl[k], TRUE);
      sl.st.redoExecuted++;
    } else {
      for (uint32_t q = j.segs[k].pieceFirst; q < j.segs[k].pieceEnd; ++q) g_ctx->ExecuteCommandList(pc.cl[q], TRUE);
    }
    sfilt::NotifyEcl(g_ctx);  // d3d11 toggled the context table's draw / update entries (in-pass hooks repair)
    t_segExecuted = true;
    pc.executeNs += NsSince(e0);
    if (t9) {
      defrec::Capture(g_ctx, &after);
      if (!defrec::Equal(before, after)) pc.stateBad = true;
      defrec::Release(before);
      defrec::Release(after);
    }
    if (sfilt::Live()) sfilt::g_sh.ForgetAll();  // restored exactly; the filter's shadow is cheap to rebuild
  }
  pc.execNs += NsSince(t0);
  return why;
}

void ExecBody(void* self, void* ctx) {
  PassCtx* pc = g_pass;
  const LoopObj* o = static_cast<LoopObj*>(self);
  if (!pc || GetCurrentThreadId() != g_renderTid || o->slot != pc->slot || !pc->job) return;
  const int k = o->seg;
  if (k < 0 || k >= static_cast<int>(pc->job->segCount)) return;
  if (pc->state == kPsLive && !g_disabled.load(std::memory_order_relaxed)) {
    const int why = ExecSegment(*pc, k);
    pc->segWhy[k] = static_cast<uint8_t>(why);
    if (!why) {
      pc->segDone[k] = 1;
      return;
    }
  }
  DrawSegmentStock(*pc->job, k, ctx);
}

uint64_t __fastcall ExecVt1(void* self, void* ctx) {
  const int lvl = t_dcs;
  t_segExecuted = false;
  __try {
    ExecBody(self, ctx);
  } __except (GbFilter(GetExceptionCode(), lvl)) {
    Contained("an exec entry", GetExceptionCode(), lvl);
    PassCtx* pc = g_pass;
    const LoopObj* o = static_cast<LoopObj*>(self);
    if (pc && pc->job && o->seg >= 0 && o->seg < static_cast<int>(pc->job->segCount)) {
      pc->state = kPsStock;
      if (!t_segExecuted) DrawSegmentStock(*pc->job, o->seg, ctx);  // DCS's own draws (a fault there is DCS's)
    }
  }
  return 0;
}

int64_t Locate(PassCtx& pc, void* self) {
  const Job& j = *pc.job;
  for (size_t k = pc.cursor; k < j.n; ++k)
    if (j.snap[k] == self) {
      pc.cursor = k + 1;
      return static_cast<int64_t>(k);
    }
  return -1;
}
