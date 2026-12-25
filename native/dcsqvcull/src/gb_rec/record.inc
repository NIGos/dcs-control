// Recording on a worker
// Part of gb_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Recording (worker)
// ---------------------------------------------------------------------------
// The CB bytes DCS's draw uploads for candidate c (R18 3.2): the material
// snapshot, +0xfc = [item+0xd4], the animated properties by DCS's own vt[9]
// into the window, +0x20 = item+0x60..0x9c, +0x80 = the learned 12 bytes.
void BuildWindow(const Job& j, const Cand& c, uint8_t* w) {
  const Item& it = j.items[c.item];
  const MatRec& m = j.mats[it.mat];
  auto* r = static_cast<uint8_t*>(j.snap[c.item]);
  auto* item = *reinterpret_cast<uint8_t**>(r + 0x10);
  memcpy(w, m.cb, kCbLen);
  memcpy(w + kPsoCb, item + 0xd4, 4);
  if (m.animN) {
    const uint8_t* b = *reinterpret_cast<uint8_t* const*>(m.mat + 8);
    for (uint32_t k = 0; k < m.animN; ++k) {
      const uint8_t* p = b + 16 * k;
      uint8_t* dst = *reinterpret_cast<uint8_t* const*>(p);
      void* prop = *reinterpret_cast<void* const*>(p + 8);
      alignas(16) uint8_t span[16];
      memcpy(span, item, 16);
      (*reinterpret_cast<PropFn**>(prop))[9](prop, span, w + (dst - m.mat - kCbOff));
    }
  }
  memcpy(w + kMatrixCb, item + 0x60, kMatrixLen);
  memcpy(w + kRatioCb, j.ratio, kRatioLen);
}

// One piece on the worker's deferred context: the frame buffer's state and
// DCS's sampler pool (s5-s15, checked at every exec entry), then every draw in
// vector order with exactly the bindings DCS's draw leaves for its shaders
// (bindings equal to the previous draw's are not repeated). A key binds only
// its FX sampler dependencies below the pool (all slots below it when those
// were not read); its probe proved the pool slots equal the pool.
bool RecordRange(defrec::Worker& w, Job& j, const Piece& s, int role) {
  shrec::LoadScope load(g_load);
  ID3D11DeviceContext* dc = w.dc;
  alignas(16) uint8_t win[kCbLen];
  for (uint32_t c = s.candFirst; c < s.candEnd; ++c) {
    const Cand& cd = j.cands[c];
    if (!cd.alive) continue;
    if (HeapRecycled(j)) {  // BuildWindow reads the renderable and its item: not after the heap reset
      j.recycled.store(1, std::memory_order_relaxed);
      return false;
    }
    if (s.redo && j.redoStop.load(std::memory_order_acquire)) return false;  // its pass is over (issue #3)
    defrec::CbSlice sl = w.ring.Alloc(kCbLen);
    if (!sl) return false;
    BuildWindow(j, cd, win);
    memcpy(sl.ptr, win, kCbLen);
    j.slices[c] = sl;
    j.cbBytesT[role] += static_cast<uint64_t>(sl.num) * 16;
  }
  w.ring.Close();
  dc->OMSetRenderTargets(kRtv, j.rtv, j.dsv);
  dc->RSSetViewports(j.nvp, j.vp);
  dc->RSSetScissorRects(j.nsc, j.nsc ? j.sc : nullptr);
  for (UINT k = 0; k < 3; ++k) {
    if (j.ctxBuf[0][k]) dc->VSSetConstantBuffers(kCtx0 + k, 1, &j.ctxBuf[0][k]);
    if (j.ctxBuf[1][k]) dc->PSSetConstantBuffers(kCtx0 + k, 1, &j.ctxBuf[1][k]);
  }
  const GbKey* ck = nullptr;
  const shrec::MeshEntry* cm = nullptr;
  auto* const kNone = reinterpret_cast<void*>(1);  // never equal to a binding
  void *vs = kNone, *ps = kNone, *dss = kNone, *bs = kNone, *rs = kNone, *il = kNone, *vb = kNone, *ib = kNone;
  void* vsSamp[kSampSlots];
  void* psSamp[kSampSlots];
  for (auto*& p : vsSamp) p = kNone;
  for (auto*& p : psSamp) p = kNone;
  dc->VSSetSamplers(kPoolFirst, kSampSlots - kPoolFirst, &j.pool[0][kPoolFirst]);
  dc->PSSetSamplers(kPoolFirst, kSampSlots - kPoolFirst, &j.pool[1][kPoolFirst]);
  for (UINT q = kPoolFirst; q < kSampSlots; ++q) vsSamp[q] = j.pool[0][q], psSamp[q] = j.pool[1][q];
  void* vsv[kSrvSlots];
  void* psv[kSrvSlots];
  for (auto*& v : vsv) v = kNone;
  for (auto*& v : psv) v = kNone;
  UINT ref = 0, mask = 0, stride = 0;
  float factor[4] = {};
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
  bool topo = false;
  for (uint32_t c = s.candFirst; c < s.candEnd; ++c) {
    const Cand& cd = j.cands[c];
    if (!cd.alive) continue;
    const GbKey& k = *cd.key;
    const shrec::MeshEntry& m = *cd.mesh;
    if (&k != ck) {
      ck = &k;
      if (k.vs != vs) dc->VSSetShader(k.vs, nullptr, 0), vs = k.vs;
      if (k.ps != ps) dc->PSSetShader(k.ps, nullptr, 0), ps = k.ps;
      const uint32_t vm = KeyOwnSamplers(k.vsSampDeps), pm = KeyOwnSamplers(k.psSampDeps);
      for (UINT q = 0; q < kPoolFirst; ++q) {
        if (((vm >> q) & 1) && k.vsSamp[q] != vsSamp[q]) dc->VSSetSamplers(q, 1, &k.vsSamp[q]), vsSamp[q] = k.vsSamp[q];
        if (((pm >> q) & 1) && k.psSamp[q] != psSamp[q]) dc->PSSetSamplers(q, 1, &k.psSamp[q]), psSamp[q] = k.psSamp[q];
      }
      if (k.dss != dss || k.stencilRef != ref) dc->OMSetDepthStencilState(k.dss, k.stencilRef), dss = k.dss, ref = k.stencilRef;
      if (k.bs != bs || k.sampleMask != mask || memcmp(k.blendFactor, factor, sizeof(factor)) != 0) {
        dc->OMSetBlendState(k.bs, k.blendFactor, k.sampleMask);
        bs = k.bs;
        mask = k.sampleMask;
        memcpy(factor, k.blendFactor, sizeof(factor));
      }
      if (k.rs != rs) dc->RSSetState(k.rs), rs = k.rs;
    }
    if (&m != cm) {
      cm = &m;
      if (m.il != il) dc->IASetInputLayout(m.il), il = m.il;
      if (m.vb != vb || m.stride != stride) {
        const UINT zero = 0;
        dc->IASetVertexBuffers(0, 1, &m.vb, &m.stride, &zero);
        vb = m.vb;
        stride = m.stride;
      }
      if (m.ib != ib || m.ibFormat != fmt) dc->IASetIndexBuffer(m.ib, m.ibFormat, 0), ib = m.ib, fmt = m.ibFormat;
      if (!topo) dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST), topo = true;
    }
    ID3D11ShaderResourceView* page = cd.page;
    if (vsv[k.st.sbSlot] != page) dc->VSSetShaderResources(k.st.sbSlot, 1, &page), vsv[k.st.sbSlot] = page;
    for (int w2 = 0; w2 < 2; ++w2)
      for (uint64_t bits = k.psSbMask[w2]; bits; bits &= bits - 1) {
        unsigned long b;
        _BitScanForward64(&b, bits);
        const UINT slot = static_cast<UINT>(w2 * 64 + b);
        if (psv[slot] != page) dc->PSSetShaderResources(slot, 1, &page), psv[slot] = page;
      }
    for (int q = 0; q < k.psTexCount; ++q) {
      const UINT slot = k.psTexSlot[q];
      ID3D11ShaderResourceView* v = ViewsOf(j, cd)[q];
      if (psv[slot] != v) dc->PSSetShaderResources(slot, 1, &v), psv[slot] = v;
    }
    const defrec::CbSlice& sl = j.slices[c];
    w.ring.BindVS(k.st.cbSlot, sl);
    for (uint32_t bits = k.psCbMask; bits; bits &= bits - 1) {
      unsigned long slot;
      _BitScanForward(&slot, bits);
      w.ring.BindPS(slot, sl);
    }
    gap::RecDraw(gap::kKindGBuffer, dc, k.vs, k.ps, k.dss, k.stencilRef, m.indexCount, 0);  // the draw (gap_ablate.h: development only)
  }
  return true;
}

// The pieces: the recorded draws, in vector order, cut into `workers` runs of
// about equal draw counts (worker r records run r); a run that spans segments
// is one piece per segment. Each segment's pieces stay in order, so its exec
// entry executes them one after the other (one Execute more per cut).
void PlanPieces(Job& j, uint32_t workers) {
  j.pieceCount = 0;
  if (workers < 1) workers = 1;
  const uint32_t quota = (j.draws + workers - 1) / workers;
  uint32_t role = 0, acc = 0;
  for (uint32_t k = 0; k < j.segCount; ++k) {
    Seg& s = j.segs[k];
    s.pieceFirst = j.pieceCount;
    uint32_t c = s.candFirst;
    while (c < s.candEnd) {
      Piece& p = j.pieces[j.pieceCount++];
      p = Piece();
      p.seg = static_cast<uint8_t>(k);
      p.role = static_cast<uint8_t>(role);
      p.candFirst = c;
      while (c < s.candEnd && (acc < quota || role + 1 == workers)) {
        if (j.cands[c].alive) ++acc, ++p.draws;
        ++c;
      }
      p.candEnd = c;
      if (acc >= quota && role + 1 < workers) {
        ++role;
        acc = 0;
      }
    }
    s.pieceEnd = j.pieceCount;
  }
  j.recWorkers = role + 1;
}

// Worker `role`'s pieces, each finished into its own list. False: a piece
// could not be recorded (the job is not used).
bool RecordRole(defrec::Worker& w, Job& j, int role) {
  if (!w.dc1 || !defrec::Batched(w.ring.Mode())) return false;
  for (uint32_t k = 0; k < j.pieceCount; ++k) {
    Piece& p = j.pieces[k];
    if (p.role != role) continue;
    if (j.recFail.load(std::memory_order_relaxed)) return false;
    w.ring.Reset();
    if (!RecordRange(w, j, p, role)) return false;
    w.ring.Close();
    if (FAILED(w.dc->FinishCommandList(FALSE, &p.cl)) || !p.cl) return false;
  }
  return true;
}

// A segment re-recorded during its pass with the job's rebuilt texture
// entries (RedoArg; one list, finished here). The texture table's lock is
// held shared, as for any recording (the unchanged entries' views stay alive).
bool RedoRecord(defrec::Worker& w, Job& j, uint32_t k, int role) {
  if (!w.dc1 || !defrec::Batched(w.ring.Mode())) return false;
  const Seg& sg = j.segs[k];
  Piece p = Piece();
  p.candFirst = sg.candFirst;
  p.candEnd = sg.candEnd;
  p.draws = sg.draws;
  p.seg = static_cast<uint8_t>(k);
  p.role = static_cast<uint8_t>(role);
  p.redo = 1;
  if (HeapRecycled(j) || j.redoStop.load(std::memory_order_acquire)) return false;  // queued past its pass
  w.ring.Reset();
  const bool ok = RecordRange(w, j, p, role);
  w.ring.Close();
  ID3D11CommandList* cl = nullptr;
  if (FAILED(w.dc->FinishCommandList(FALSE, &cl)) || !cl) return false;
  if (!ok) {
    cl->Release();  // a partial list is never executed
    return false;
  }
  j.redoCl[k] = cl;
  return true;
}

// Issue #3 (0.5.8, "gbuffer recorder: disabled for this session (exception
// 0xc0000005 at +0x10bec8 in worker 7, data address 0xffffffffffffffff)",
// stack RecordRange <- RedoMain <- Pool::RunGuarded): a re-record reads the
// job's renderables like JobMain and the helpers do, and can lose the same
// race against DCS's frame-heap reset between RecordRange's generation check
// and BuildWindow's read of [renderable+0x10]+0xd4 (a recycled renderable:
// the item pointer is another allocation's bytes, here non-canonical). JobMain
// and HelperMain contain that fault per job (RecycledFilter); RedoMain did
// not, so the pool latched the whole recorder off. Now contained the same way:
// the segment is drawn stock (or already was), the recorder stays on.
bool RedoMain(defrec::Worker& w, void* u) {
  RedoArg& a = *static_cast<RedoArg*>(u);
  Job& j = *a.j;
  bool ok = false;
  if (j.texLock) AcquireSRWLockShared(j.texLock);
  __try {
   __try {
    ok = RedoRecord(w, j, a.seg, a.worker);
   } __except (RecycledFilter(GetExceptionCode(), j)) {
    ok = false;
    g_redoFaultsContained.fetch_add(1, std::memory_order_relaxed);
   }
  } __finally {
    if (j.texLock) ReleaseSRWLockShared(j.texLock);
    j.redoState[a.seg].store(ok ? kRedoOk : kRedoFail, std::memory_order_release);
  }
  return false;  // the list is the job's (redoCl), the pool's stays empty
}

// Starts an armed job on vector `vec` (the sort hook on a pool thread, or the
// render thread at RenderGraph::render entry; the first one wins).
bool StartJob(Job& j, void** vec, bool early) {
  int st = kStartArmed;
  if (!j.startState.compare_exchange_strong(st, kStartRun, std::memory_order_acq_rel)) return false;
  j.heapGen = g_frameHeapGen.load(std::memory_order_acquire);
  j.recycled.store(0, std::memory_order_relaxed);
  j.vec = vec;
  j.ownGroup = ownattach::ForRoot(g_ownKey.load(std::memory_order_acquire));
  j.ownRec = g_ownRecSegs.load(std::memory_order_relaxed);
  j.startedEarly = early;
  j.tStart = defrec::Qpc();
  defrec::Signal(j.start, j.startMark);
  return true;
}

// preGo and recGo have only the helpers as waiters. [D3D] PayloadLean kPlEvents: not set when the job has none queued
// (j.helpers is final before the primary is queued; the primary and Arm ask).
inline bool HelperEvents(const Job& j) { return j.helpers || !PayloadLean(kPlEvents); }

// Ends the helpers' waits (nothing (more) to do). all: Shutdown, another thread (it does not read j.helpers).
void ReleaseHelpers(Job& j, bool all = false) {
  const bool set = all || HelperEvents(j);
  int st = kGoWait;
  if (j.preState.compare_exchange_strong(st, kGoAbort, std::memory_order_acq_rel) && set)
    defrec::Signal(j.preGo, j.preGoMark);
  st = kGoWait;
  if (j.recState.compare_exchange_strong(st, kGoAbort, std::memory_order_acq_rel) && set)
    defrec::Signal(j.recGo, j.recGoMark);
}

// Stage A on the primary after BeginBuild (JobMain; R73's offline test): the
// helpers let go, its own chunks, the wait for theirs, then the commit unless
// a chunk was not read (recycled heap, an implausible item pointer). The
// job's result (kBuildOk when committed).
int PreAndCommit(Job& j, int64_t t0) {
  j.preState.store(kGoRun, std::memory_order_release);
  if (HelperEvents(j)) defrec::Signal(j.preGo, j.preGoMark);
  PreChunks(j, 0);
  j.tPreDone = defrec::Qpc();
  j.preUs = (j.tPreDone - t0) * defrec::QpcToUs();
  if (!WaitPre(j))
    j.result = kBuildPreLate;
  else if (j.recycled.load(std::memory_order_relaxed) || HeapRecycled(j))
    j.result = kBuildRecycled;  // some chunks were not read: never committed
  else
    CommitBuild(j);
  return j.result;
}

// The primary worker: the start (sort hook or render entry), stage A with
// the helpers (reads in chunks, then the serial commit), the pieces, its own
// recording. The helpers record theirs on their own contexts. Every list is
// finished by the worker that recorded it (the pool's own list stays empty).
bool JobMain(defrec::Worker& w, void* u) {
  Job& j = *static_cast<Job*>(u);
  const DWORD started = defrec::WaitMarked(j.start, j.startMark, kStartWaitMs);
  int st = kStartArmed;
  // StartJob may win the start between our timeout and this exchange: it
  // stores j.vec after its own exchange and only then sets the event, so
  // wait for that event (bounded) before reading j.vec. Before, the worker
  // went on with j.vec still null (Arm clears it), BeginBuild faulted on
  // j.vec[0] and the recorder latched off for the session (most likely at
  // low fps, where starts land near the 250 ms timeout).
  if (j.startState.compare_exchange_strong(st, kStartAbort, std::memory_order_acq_rel) || st != kStartRun ||
      (started != WAIT_OBJECT_0 && defrec::WaitMarked(j.start, j.startMark, kStartLateWaitMs) != WAIT_OBJECT_0)) {
    ReleaseHelpers(j);
    j.phase.store(kJobEmpty, std::memory_order_release);
    return false;
  }
  const int64_t t0 = defrec::Qpc();
  if (j.texLock) AcquireSRWLockShared(j.texLock);
  // The lock is released and the helpers let go even when a DCS read faults
  // (the pool latches off then).
  __try {
   __try {
    if (BeginBuild(j) == kBuildOk) PreAndCommit(j, t0);
    j.tBuilt = defrec::Qpc();
    j.commitUs = (j.tBuilt - (j.tPreDone ? j.tPreDone : t0)) * defrec::QpcToUs();
    j.buildUs = (j.tBuilt - t0) * defrec::QpcToUs();
    if (j.result == kBuildOk && j.segCount) {
      // Helpers that read chunks are at (or about to reach) the recording barrier.
      const int64_t b0 = defrec::Qpc();
      while (j.ready.load(std::memory_order_acquire) < j.started.load(std::memory_order_acquire) &&
             (defrec::Qpc() - b0) * defrec::QpcToUs() < 100.0)
        _mm_pause();
      uint32_t workers = 1 + j.ready.load(std::memory_order_acquire);
      if (workers > static_cast<uint32_t>(kThreads)) workers = kThreads;
      if (j.draws < j.splitMin) workers = 1;
      PlanPieces(j, workers);
      j.recState.store(kGoRun, std::memory_order_release);  // publishes the pieces and recWorkers
      if (HelperEvents(j)) defrec::Signal(j.recGo, j.recGoMark);
      const int64_t r0 = defrec::Qpc();
      if (!RecordRole(w, j, 0)) j.recFail.store(1, std::memory_order_release);
      j.tRecDone[0] = defrec::Qpc();
      j.recUs[0] = (j.tRecDone[0] - r0) * defrec::QpcToUs();
    }
   } __except (RecycledFilter(GetExceptionCode(), j)) {
    j.recycled.store(1, std::memory_order_relaxed);
    j.recFail.store(1, std::memory_order_release);
    if (j.result == kBuildOk || j.result == kBuildNone) j.result = kBuildRecycled;
   }
    if (j.recycled.load(std::memory_order_relaxed)) {
      g_recycledJobs.fetch_add(1, std::memory_order_relaxed);
      j.recFail.store(1, std::memory_order_release);
    }
  } __finally {
    ReleaseHelpers(j);
    if (j.texLock) ReleaseSRWLockShared(j.texLock);
    j.tDone = defrec::Qpc();
    j.phase.store(kJobBuilt, std::memory_order_release);
  }
  return false;
}

// Helper t (1..kThreads-1): stage-A chunks, then its recording role (by
// arrival at the barrier) when the primary planned pieces for it.
template <int T>
bool HelperMain(defrec::Worker& w, void* u) {
  Job& j = *static_cast<Job*>(u);
  WaitForSingleObject(j.preGo, kStartWaitMs + 50);
  if (j.preState.load(std::memory_order_acquire) != kGoRun) return false;
  j.started.fetch_add(1, std::memory_order_acq_rel);
  if (j.texLock) AcquireSRWLockShared(j.texLock);
  __try {
   __try {
    PreChunks(j, T);
    const uint32_t role = j.ready.fetch_add(1, std::memory_order_acq_rel) + 1;
    WaitForSingleObject(j.recGo, 200);
    if (j.recState.load(std::memory_order_acquire) == kGoRun && role < j.recWorkers) {
      const int64_t r0 = defrec::Qpc();
      if (!RecordRole(w, j, static_cast<int>(role))) j.recFail.store(1, std::memory_order_release);
      j.tRecDone[role] = defrec::Qpc();
      j.recUs[role] = (j.tRecDone[role] - r0) * defrec::QpcToUs();
    }
   } __except (RecycledFilter(GetExceptionCode(), j)) {
    // A fault in stage A: its chunk is never counted; the primary's WaitPre
    // stops waiting on recycled (the job fails).
    j.recycled.store(1, std::memory_order_relaxed);
    j.recFail.store(1, std::memory_order_release);
   }
  } __finally {
    if (j.texLock) ReleaseSRWLockShared(j.texLock);
  }
  return false;
}
