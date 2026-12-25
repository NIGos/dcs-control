// Stage B on workers: groups, recording, the job's body and its start
// Part of shadow_rec.h, included there in its place (inside its namespace); not a header of its own.

// Groups one phase's live records (vector order within a group), sorted by
// key and mesh (fewer state changes; order-free). Appends to groups[].
void BuildGroups(Job& j, bool textured, bool instancing) {
  const uint32_t g0 = j.groupCount;
  for (uint32_t r = 0; r < j.recCount; ++r) {
    const Rec& rc = j.recs[r];
    if (rc.tex != (textured ? 1 : 0) || !rc.alive) continue;
    uint64_t h = (static_cast<uint64_t>(rc.mat) + 1) * 0x9E3779B97F4A7C15ull ^
                 reinterpret_cast<uintptr_t>(rc.mesh) * 0xC2B2AE3D27D4EB4Full ^
                 reinterpret_cast<uintptr_t>(rc.srv) * 0x165667B19E3779F9ull;
    for (int p = 0; p < rc.key->psTexCount; ++p) h = (h ^ reinterpret_cast<uintptr_t>(rc.psView[p])) * 0x100000001b3ull;
    // Slots of the other phase's groups (sorted since) never match: other materials.
    size_t s = Mix(h) & (kGroupHash - 1);
    uint32_t gi = ~0u;
    for (uint32_t p = 0; p < kGroupHash; ++p, s = (s + 1) & (kGroupHash - 1)) {
      if (j.gHashGen[s] != j.gen) {
        j.gHashGen[s] = j.gen;
        j.gHashIdx[s] = j.groupCount + 1;
        gi = j.groupCount++;
        j.groups[gi] = {r, r, 0, rc.key, rc.mesh, rc.srv, nullptr, rc.mat};
        break;
      }
      const uint32_t idx = j.gHashIdx[s] - 1;
      if (idx < g0) continue;
      const Group& g = j.groups[idx];
      const Rec& f = j.recs[g.first];
      bool same = f.mat == rc.mat && f.mesh == rc.mesh && f.srv == rc.srv;
      for (int q = 0; same && q < rc.key->psTexCount; ++q) same = f.psView[q] == rc.psView[q];
      if (same) {
        gi = idx;
        break;
      }
    }
    if (gi == ~0u) {  // table full: its own group
      gi = j.groupCount++;
      j.groups[gi] = {r, r, 0, rc.key, rc.mesh, rc.srv, nullptr, rc.mat};
    }
    Group& g = j.groups[gi];
    if (g.count) j.recNext[g.last] = r;
    g.last = r;
    j.recNext[r] = ~0u;
    ++g.count;
  }
  for (uint32_t gi = g0; gi < j.groupCount; ++gi) {
    Group& g = j.groups[gi];
    g.instVs = instancing && g.count >= 2 && j.env->instVs ? j.env->instVs(*g.key) : nullptr;
  }
  std::sort(j.groups + g0, j.groups + j.groupCount, [](const Group& a, const Group& b) {
    if (a.key != b.key) return a.key < b.key;
    if (a.mesh != b.mesh) return a.mesh < b.mesh;
    return a.first < b.first;
  });
}

// After phase 2: the recorded count and the caster list for DCS's loop:
// [exec object, every caster not recorded, in vector order].
void FinishList(Job& j) {
  j.recorded = j.texRecorded = 0;
  for (uint32_t r = 0; r < j.recCount; ++r)
    if (j.recs[r].alive) {
      ++j.recorded;
      j.texRecorded += j.recs[r].tex;
    }
  j.swapCount = 0;
  j.swapList[j.swapCount++] = j.execObj;
  for (size_t i = 0; i < j.n; ++i)
    if (j.reason[i] != kRecorded) j.swapList[j.swapCount++] = j.snap[i];
}

// Both phases at once (offline tests; the workers interleave them with recording).
void FinishJob(Job& j, bool snapshot) {
  FinishPhase(j, false, false);
  BuildGroups(j, false, j.instancing);
  FinishPhase(j, true, snapshot);
  j.groupsTex = j.groupCount;
  BuildGroups(j, true, j.instancing);
  FinishList(j);
}

// Records groups [from, to) on a worker's deferred context: the pass-level
// state of DCS's frame buffer and binder (no render target, DCS's depth
// view, viewports, scissors; VS and PS b7 = our late-copied per-view buffer),
// then per draw exactly the bindings DCS's draw leaves for its shaders (VS,
// PS or none, samplers, depth/blend/raster states, input layout, vertex and
// index buffers, topology, def_uniforms at the VS slot and at the PS slots
// holding it, sbPositions, the read textures' views at the PS slots) and
// DrawIndexed(3 * count, 0, 0); a group of two or more with an instanced VS:
// that VS, our offsets at t127 and DrawIndexedInstanced(3 * count, n, 0, 0,
// 0), CB +0xfc = the group's base. GS/HS/DS stay NULL as in DCS's draws of
// these keys (probe). Bindings equal to the previous draw's are not
// repeated. CB windows and offsets first (one Map per ring chunk / buffer),
// then the draws (deferred_rec.h's batched pattern).
bool RecordGroups(defrec::Worker& w, Job& j, uint32_t from, uint32_t to, int list, uint32_t* draws, uint64_t* cbBytes) {
  LoadScope load(g_load);
  ID3D11DeviceContext* dc = w.dc;
  if (!w.dc1 || !defrec::Batched(w.ring.Mode()) || !j.dsv || !j.b7) return false;
  if (from >= to) return true;
  if (HeapRecycled(j)) {  // the groups' casters are read while recording: not after the heap reset
    j.recycled.store(1, std::memory_order_relaxed);
    return false;
  }
  uint32_t* off = j.offsets[list];
  uint32_t nOff = 0;
  for (uint32_t gi = from; gi < to; ++gi) {
    Group& g = j.groups[gi];
    const uint8_t* cb = j.mats[g.mat].cb;
    if (g.instVs && nOff + g.count > kMaxOffsets) g.instVs = nullptr;  // this list's t127 buffer is full
    if (g.instVs) {
      const uint32_t base = nOff;
      for (uint32_t r = g.first, k = 0; k < g.count; ++k, r = j.recNext[r]) off[nOff++] = j.recs[r].pso;
      defrec::CbSlice s = w.ring.Alloc(kCbLen);
      if (!s) return false;
      memcpy(s.ptr, cb, kCbLen);
      memcpy(s.ptr + kPsoCb, &base, 4);
      j.slices[g.first] = s;
      *cbBytes += static_cast<uint64_t>(s.num) * 16;
      continue;
    }
    for (uint32_t r = g.first, k = 0; k < g.count; ++k, r = j.recNext[r]) {
      defrec::CbSlice s = w.ring.Alloc(kCbLen);
      if (!s) return false;
      memcpy(s.ptr, cb, kCbLen);
      memcpy(s.ptr + kPsoCb, &j.recs[r].pso, 4);
      j.slices[r] = s;
      *cbBytes += static_cast<uint64_t>(s.num) * 16;
    }
  }
  w.ring.Close();
  ID3D11Buffer* ob = j.offBuf[list];
  if (nOff) {
    D3D11_MAPPED_SUBRESOURCE m;
    if (!ob || FAILED(dc->Map(ob, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
    memcpy(m.pData, off, nOff * sizeof(uint32_t));
    dc->Unmap(ob, 0);
    dc->VSSetShaderResources(127, 1, &j.offSrv[list]);
  }
  dc->OMSetRenderTargets(0, nullptr, j.dsv);
  dc->RSSetViewports(j.nvp, j.vp);
  dc->RSSetScissorRects(j.nsc, j.nsc ? j.sc : nullptr);
  dc->VSSetConstantBuffers(kB7, 1, &j.b7);
  dc->PSSetConstantBuffers(kB7, 1, &j.b7);
  const KeyEntry* ck = nullptr;
  const MeshEntry* cm = nullptr;
  auto* const kNone = reinterpret_cast<void*>(1);  // never equal to a binding
  void *vs = kNone, *ps = kNone, *dss = kNone, *bs = kNone, *rs = kNone, *il = kNone, *vb = kNone, *ib = kNone,
       *srv = kNone;
  void* samp[kSampSlots];
  for (auto*& s : samp) s = kNone;
  // DCS's sampler pool as the exec entry checks it; keys never rebind it.
  dc->PSSetSamplers(kPoolFirst, kSampSlots - kPoolFirst, &j.pool[kPoolFirst]);
  for (UINT q = kPoolFirst; q < kSampSlots; ++q) samp[q] = j.pool[q];
  void* psv[kSrvSlots];
  for (auto*& v : psv) v = kNone;
  UINT ref = 0, mask = 0, stride = 0, sbSlot = ~0u;
  float factor[4] = {};
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
  bool topo = false;
  uint32_t n = 0;
  for (uint32_t gi = from; gi < to; ++gi) {
    const Group& g = j.groups[gi];
    const KeyEntry& k = *g.key;
    const MeshEntry& m = *g.mesh;
    if (&k != ck) {
      ck = &k;
      if (k.ps != ps) dc->PSSetShader(k.ps, nullptr, 0), ps = k.ps;
      if (k.ps) {  // its FX sampler slots below the pool (every slot below it when not read)
        const uint32_t own = KeyOwnSamplers(k.psSampDeps);
        for (UINT s = 0; s < kPoolFirst; ++s)
          if (((own >> s) & 1) && k.psSamp[s] != samp[s]) dc->PSSetSamplers(s, 1, &k.psSamp[s]), samp[s] = k.psSamp[s];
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
    ID3D11VertexShader* gvs = g.instVs ? g.instVs : k.vs;
    if (gvs != vs) dc->VSSetShader(gvs, nullptr, 0), vs = gvs;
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
    if (g.srv != srv || k.st.sbSlot != sbSlot) {
      ID3D11ShaderResourceView* v = g.srv;
      dc->VSSetShaderResources(k.st.sbSlot, 1, &v);
      srv = g.srv;
      sbSlot = k.st.sbSlot;
    }
    const Rec& f = j.recs[g.first];
    for (int p = 0; p < k.psTexCount; ++p) {
      const UINT s = k.psTexSlot[p];
      if (psv[s] != f.psView[p]) {
        ID3D11ShaderResourceView* v = f.psView[p];
        dc->PSSetShaderResources(s, 1, &v);
        psv[s] = v;
      }
    }
    auto bind = [&](const defrec::CbSlice& s) {
      w.ring.BindVS(k.st.cbSlot, s);
      for (uint32_t bits = k.psCbMask; bits; bits &= bits - 1) {
        unsigned long slot;
        _BitScanForward(&slot, bits);
        w.ring.BindPS(slot, s);
      }
    };
    if (g.instVs) {
      bind(j.slices[g.first]);
      gap::RecDraw(gap::kKindCascade, dc, gvs, k.ps, k.dss, k.stencilRef, m.indexCount, g.count);  // the draw (gap_ablate.h: development only)
      ++n;
      continue;
    }
    for (uint32_t r = g.first, q = 0; q < g.count; ++q, r = j.recNext[r]) {
      bind(j.slices[r]);
      gap::RecDraw(gap::kKindCascade, dc, gvs, k.ps, k.dss, k.stencilRef, m.indexCount, 0);  // the draw (gap_ablate.h: development only)
      ++n;
    }
  }
  *draws += n;
  return true;
}

// The whole job on one context (offline tests).
bool RecordJob(defrec::Worker& w, Job& j) {
  return RecordGroups(w, j, 0, j.groupCount, 0, &j.draws, &j.cbBytes);
}

// The helpers (if queued) have nothing (more) to do: stage A is aborted if
// it did not open, and no phase follows. Idempotent.
// kPlEvents: only the events of queued helpers (1..j.helpers) are set. j.helpers is final before the primary is queued
// and read here by the primary and by Arm itself; Shutdown, another thread, sets them all.
void ReleaseHelpers(Job& j, bool all = false) {
  const int last = all || !PayloadLean(kPlEvents) ? kThreads - 1 : static_cast<int>((std::min)(j.helpers, kThreads - 1u));
  int ps = kGoWait;
  if (j.preState.compare_exchange_strong(ps, kGoAbort, std::memory_order_acq_rel) && last)
    defrec::Signal(j.preGo, j.preGoMark);
  j.recPhase.store(kRpEnd, std::memory_order_seq_cst);
  for (int t = 1; t <= last; ++t)
    if (j.helperGo[t]) defrec::Signal(j.helperGo[t], j.helperGoMark[t]);
}

bool RecordChunks(defrec::Worker& w, Job& j, int list, uint32_t* draws, uint64_t* cbBytes);

// RecordChunks with the texture table's lock held shared (a helper's
// textured chunks; the primary holds it for the whole job).
bool RecordChunksLocked(defrec::Worker& w, Job& j, int list, uint32_t* draws, uint64_t* cbBytes) {
  bool r = false;
  SRWLOCK* lock = j.texLock;
  if (lock) AcquireSRWLockShared(lock);
  __try {
    r = RecordChunks(w, j, list, draws, cbBytes);
  } __finally {
    if (lock) ReleaseSRWLockShared(lock);
  }
  return r;
}

// Takes chunks of the open phase's groups until none is left (primary: list
// 0, helper t: list t, which then joins the pass). False (and the job marked
// failed) when one cannot be recorded.
bool RecordChunks(defrec::Worker& w, Job& j, int list, uint32_t* draws, uint64_t* cbBytes) {
  for (;;) {
    if (j.chunkFail.load(std::memory_order_acquire)) return false;
    const uint32_t from = j.nextGroup.fetch_add(j.chunk, std::memory_order_acq_rel);
    if (from >= j.texTo) return true;
    const uint32_t to = from + j.chunk < j.texTo ? from + j.chunk : j.texTo;
    if (list) j.joined.fetch_or(1u << list, std::memory_order_relaxed);  // read after recActive drops (seq_cst)
    if (!RecordGroups(w, j, from, to, list, draws, cbBytes)) {
      j.chunkFail.store(true, std::memory_order_release);
      return false;
    }
  }
}

// Phases (primary). A phase's groups [from, to) are shared in chunks with the
// helpers (depth only, GREATER, no blend: the order does not matter; the
// helpers' lists run after the primary's). OpenPhase publishes them (the
// primary's first chunk is its own) and returns that chunk's end; ClosePhase
// returns once no helper is inside the phase (every chunk taken is recorded),
// so the next phase may reuse the chunk counters. A helper enters a phase
// only by raising recActive and then finding it not closed (both seq_cst:
// either the primary sees it inside, or it sees the phase closed).
uint32_t OpenPhase(Job& j, int ph, uint32_t from, uint32_t to) {
  j.texTo = to;
  j.chunk = ChunkFor(to - from, 1 + j.helpers);
  const uint32_t first = from + (j.chunk < to - from ? j.chunk : to - from);
  j.nextGroup.store(first, std::memory_order_relaxed);
  j.recPhase.store(ph, std::memory_order_seq_cst);  // publishes texTo, chunk, the groups
  for (uint32_t t = 1; t <= j.helpers && t < static_cast<uint32_t>(kThreads); ++t)
    defrec::Signal(j.helperGo[t], j.helperGoMark[t]);
  if (g_testP1Wait.load(std::memory_order_relaxed)) {  // offline tests: let every helper take a chunk first
    const uint32_t want = ((1u << (j.helpers + 1)) - 1) & ~1u;
    const int64_t t0 = defrec::Qpc();
    while ((j.joined.load(std::memory_order_acquire) & want) != want &&
           j.nextGroup.load(std::memory_order_acquire) < j.texTo && (defrec::Qpc() - t0) * defrec::QpcToUs() < 1e6)
      SwitchToThread();
  }
  return first;
}

bool ClosePhase(Job& j, int ph) {
  j.recClosed.store(ph, std::memory_order_seq_cst);
  const int64_t t0 = defrec::Qpc();
  const double k = defrec::QpcToUs();
  for (uint32_t spin = 0; j.recActive.load(std::memory_order_seq_cst) != 0; ++spin) {
    if ((defrec::Qpc() - t0) * k > kP1WaitUs) {
      j.chunkFail.store(true, std::memory_order_release);
      return false;
    }
    if (spin < 4096)
      _mm_pause();
    else
      SwitchToThread();
  }
  return !j.chunkFail.load(std::memory_order_acquire);
}

// One phase's groups [from, to) on the primary's list, shared with the
// helpers when there are enough of them (`shared`: OpenPhase already ran and
// returned `first`). Returns once every chunk is recorded. False on a failure.
bool RecordPhase(defrec::Worker& w, Job& j, int ph, uint32_t from, uint32_t to, bool shared, uint32_t first) {
  if (!shared) return RecordGroups(w, j, from, to, 0, &j.draws, &j.cbBytes);
  bool ok = RecordGroups(w, j, from, first, 0, &j.draws, &j.cbBytes);
  if (!ok) j.chunkFail.store(true, std::memory_order_release);
  ok = ok && RecordChunks(w, j, 0, &j.draws, &j.cbBytes);
  return ClosePhase(j, ph) && ok;
}

// A phase of `groups` groups is worth sharing.
inline bool SharePhase(const Job& j, uint32_t groups) {
  return j.helpers && groups >= j.minSplit && groups > kMinChunk;
}

// Starts an armed job on vector `vec` (the sort hook on a pool thread, or the
// render thread at RenderGraph::render entry; the first one wins). False when
// the job was not armed (already started, aborted, idle).
bool StartJob(Job& j, void** vec, bool early) {
  int st = kStartArmed;
  if (!j.startState.compare_exchange_strong(st, kStartRun, std::memory_order_acq_rel)) return false;
  j.heapGen = g_frameHeapGen.load(std::memory_order_acquire);
  j.recycled.store(0, std::memory_order_relaxed);
  j.vec = vec;
  j.startedEarly = early;
  j.tStart = defrec::Qpc();
  defrec::Signal(j.start, j.startMark);  // publishes vec to the worker
  return true;
}

bool JobBody(defrec::Worker& w, Job& j);

// From its start to its end the job holds the texture table's lock shared:
// the views it picks stay alive until its lists hold their own references.
// The helpers are let go even when a DCS read faults (the pool latches off).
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
    ReleaseHelpers(j);  // nobody started it: the helpers end too
    j.phase.store(kJobEmpty, std::memory_order_release);
    return false;
  }
  bool r = false;
  SRWLOCK* lock = j.texLock;
  if (lock) AcquireSRWLockShared(lock);
  __try {
    __try {
      r = JobBody(w, j);
    } __except (RecycledFilter(GetExceptionCode(), j)) {
      j.recycled.store(1, std::memory_order_relaxed);
      j.chunkFail.store(true, std::memory_order_release);
      j.phase.store(kJobBuilt, std::memory_order_release);  // the pass sees a failed job
      r = false;
    }
    if (j.recycled.load(std::memory_order_relaxed)) {
      g_recycledJobs.fetch_add(1, std::memory_order_relaxed);
      j.chunkFail.store(true, std::memory_order_release);
    }
  } __finally {
    ReleaseHelpers(j);
    if (lock) ReleaseSRWLockShared(lock);
  }
  return r;
}

// Primary worker: stage A (reads with the helpers, commit pipelined), phase 1
// (untextured groups, shared; the texture keys are resolved meanwhile), the
// wait for the texture snapshot (no table only), phase 2 (textured groups,
// shared).
bool JobBody(defrec::Worker& w, Job& j) {
  const int64_t t0 = defrec::Qpc();
  const double k = defrec::QpcToUs();
  if (BeginBuild(j) == kBuildOk) {
    if (j.helpers) {  // the helpers (queued with the job) read casters too
      j.preState.store(kGoRun, std::memory_order_release);
      defrec::Signal(j.preGo, j.preGoMark);
    }
    PreAndCommit(j);  // j.result stays kBuildNone when a helper stalled
  }
  j.tCommit = defrec::Qpc();
  const bool built = j.result == kBuildOk;
  bool share1 = false;
  uint32_t first1 = 0;
  if (built) {
    // Phase 1's groups need no texture key: the helpers start on them while
    // the primary resolves the keys.
    FinishPhase(j, false, false);
    BuildGroups(j, false, j.instancing);
    j.groupsTex = j.groupCount;
    share1 = SharePhase(j, j.groupsTex);
    if (share1) first1 = OpenPhase(j, kRpUntex, 0, j.groupsTex);
    if (j.tex && j.needGo) {
      const int64_t q0 = defrec::Qpc();
      ResolveTexKeys(j);
      j.needGo = false;  // no snapshot to wait for
      j.resolveUs = (defrec::Qpc() - q0) * k;
    }
  }
  j.tStageA = defrec::Qpc();
  j.buildUs = (j.tStageA - t0) * k;
  if (built && j.needGo && j.snapBell)
    j.snapBell->fetch_or(j.slotBit, std::memory_order_release);  // the render thread snapshots at its next pass boundary
  j.stageA.store(1, std::memory_order_release);
  if (!built) {
    ReleaseHelpers(j);
    j.phase.store(kJobBuilt, std::memory_order_release);
    return false;
  }
  const int64_t r0 = defrec::Qpc();
  bool ok = RecordPhase(w, j, kRpUntex, 0, j.groupsTex, share1, first1);
  j.tP1 = defrec::Qpc();
  j.recordUs = (j.tP1 - r0) * k;
  bool snapshot = j.resolved;
  if (ok && j.needGo) {
    defrec::WaitMarked(j.go, j.goMark, kGoWaitMs);
    const int g = j.goState.load(std::memory_order_acquire);
    if (g == kGoAbort) ok = false;
    snapshot = g == kGoRun;
  }
  if (ok) {
    const int64_t r1 = defrec::Qpc();
    FinishPhase(j, true, snapshot);
    BuildGroups(j, true, j.instancing);
    const uint32_t texGroups = j.groupCount - j.groupsTex;
    const bool share2 = SharePhase(j, texGroups);
    const uint32_t first2 = share2 ? OpenPhase(j, kRpTex, j.groupsTex, j.groupCount) : 0;
    ok = RecordPhase(w, j, kRpTex, j.groupsTex, j.groupCount, share2, first2);
    FinishList(j);
    j.recordUs += (defrec::Qpc() - r1) * k;
  }
  ReleaseHelpers(j);  // no further phase
  j.tDone = defrec::Qpc();
  j.phase.store(kJobBuilt, std::memory_order_release);
  return ok && j.recorded > 0 && j.draws > 0;
}

// Helper t: waits for recPhase to move past `seen` (spins kHelperSpinUs,
// then blocks on its own event; bounded from t0). The new phase, or kRpEnd.
// Payload hygiene (P_EFFICIENCY.md P11; recorder pool helpers only, never the render thread): the spin reads the clock
// once per kSpinClockEvery pauses instead of after every pause (QPC was 2.6 % of the pool's CPU). recPhase is still
// read before every pause, so a new phase is seen as soon as before; only the switch from spinning to the event wait
// can come up to kSpinClockEvery - 1 pauses (well under 1 us on current CPUs) after kHelperSpinUs.
constexpr uint32_t kSpinClockEvery = 32;
int WaitPhase(Job& j, int t, int seen, int64_t t0) {
  const double k = defrec::QpcToUs();
  const double limitMs = kStartWaitMs + kGoWaitMs + 50;
  const int64_t s0 = defrec::Qpc();
  bool spinning = true;
  for (uint32_t spin = 0;; ++spin) {
    const int ph = j.recPhase.load(std::memory_order_seq_cst);
    if (ph != seen) return ph;  // phases only move forward
    if (spinning && spin % kSpinClockEvery != 0) {
      _mm_pause();
      continue;
    }
    const int64_t now = defrec::Qpc();
    if (spinning && (now - s0) * k < kHelperSpinUs) {
      _mm_pause();
      continue;
    }
    spinning = false;  // past the spin: the bounded event waits, the clock read every time as before
    const double spentMs = (now - t0) * k / 1000.0;
    if (spentMs >= limitMs) return kRpEnd;
    defrec::WaitMarked(j.helperGo[t], j.helperGoMark[t], static_cast<DWORD>(limitMs - spentMs) + 1);
  }
}

// A helper's stage A and phases. A fault on a recycled heap (RecycledFilter)
// fails the job instead of the pool; recActive is dropped again so the
// primary's ClosePhase does not wait for it.
bool HelperPhases(defrec::Worker& w, Job& j, int T, ThreadOut& o, bool* inside) {
  PreChunks(j, T);
  const int64_t t0 = defrec::Qpc();
  bool ok = true;
  for (int seen = kRpWait; ok;) {
    const int ph = WaitPhase(j, T, seen, t0);
    if (ph == kRpEnd || ph == kRpWait) break;
    seen = ph;
    j.recActive.fetch_add(1, std::memory_order_seq_cst);
    *inside = true;
    if (j.recClosed.load(std::memory_order_seq_cst) < ph) {
      const int64_t r0 = defrec::Qpc();
      ok = ph == kRpTex ? RecordChunksLocked(w, j, T, &o.draws, &o.cbBytes) : RecordChunks(w, j, T, &o.draws, &o.cbBytes);
      o.recordUs += (defrec::Qpc() - r0) * defrec::QpcToUs();
    }
    *inside = false;
    j.recActive.fetch_sub(1, std::memory_order_seq_cst);
  }
  return ok;
}
bool HelperBody(defrec::Worker& w, Job& j, int T, ThreadOut& o) {
  bool inside = false;
  __try {
    return HelperPhases(w, j, T, o, &inside);
  } __except (RecycledFilter(GetExceptionCode(), j)) {
    if (inside) j.recActive.fetch_sub(1, std::memory_order_seq_cst);
    j.recycled.store(1, std::memory_order_relaxed);
    j.chunkFail.store(true, std::memory_order_release);
    return false;
  }
}

// Helper worker T (1..kThreads-1): its share of stage A, then chunks of each
// phase while it is open, on its own list. Every wait is bounded.
template <int T>
bool HelperMain(defrec::Worker& w, void* u) {
  static_assert(T >= 1 && T < kThreads, "helper index");
  Job& j = *static_cast<Job*>(u);
  WaitForSingleObject(j.preGo, kStartWaitMs + 50);
  if (j.preState.load(std::memory_order_acquire) != kGoRun) return false;
  ThreadOut& o = j.th[T];
  const bool ok = HelperBody(w, j, T, o);
  o.drew = ok && o.draws > 0;  // nothing taken: no list, the others drew every chunk
  o.tDone = defrec::Qpc();
  return o.drew;
}
constexpr defrec::JobFn kHelperMain[kThreads] = {nullptr, &HelperMain<1>, &HelperMain<2>, &HelperMain<3>};

// Render thread, at the pass: the job still describes this vector, its pages
// and the CB bytes its keys' shaders read (kPExecuted = 0 when so).
int CheckJobRaw(const Job& j) {
  auto** b = static_cast<void**>(j.vec[0]);
  auto** e = static_cast<void**>(j.vec[1]);
  if (b != j.begin || e < b || static_cast<size_t>(e - b) != j.n || memcmp(j.snap, b, j.n * sizeof(void*)) != 0)
    return kPIdentity;
  for (uint32_t p = 0; p < j.pageCount; ++p)
    if (PageSrv(*j.env, j.pages[p].page) != j.pages[p].srv) return kPPage;
  for (uint32_t m = 0; m < j.matCount; ++m) {
    const RecMat& rm = j.mats[m];
    if (!rm.alive) continue;
    for (int w = 0; w < 2; ++w) {
      uint64_t bits = rm.key->guard[w];
      while (bits) {
        unsigned long d;
        _BitScanForward64(&d, bits);
        bits &= bits - 1;
        const uint32_t off = (static_cast<uint32_t>(w) * 64 + d) * 4;
        if (off + 4 > kCbLen) continue;
        if (memcmp(rm.mat + kCbOff + off, rm.cb + off, 4) != 0) return kPGuard;
      }
    }
  }
  return kPExecuted;
}

int CheckJobGuarded(const Job& j) {
  __try {
    return CheckJobRaw(j);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return kPIdentity;
  }
}

// Render thread, in the pass before the list runs: one streaming request per
// recorded texture (vt[23] with slot 5's size, as slot 26 and SkipSet call
// it). Returns the calls made.
uint32_t ReplayStreamingRaw(const Job& j) {
  for (uint32_t v = 0; v < j.vt23Count; ++v) {
    uint8_t* tex = j.vt23[v];
    (*reinterpret_cast<Tex23Fn**>(tex))[23](tex, kTexSize);
  }
  return j.vt23Count;
}

// Render thread, in the pass after the replay: every recorded texture still
// gives the snapshot's view and has no swap due (kPExecuted = 0 when so).
int CheckTexturesRaw(const Job& j) {
  const gbbatch::TexEnv& env = j.env->tex;
  const bool pf = j.resolved && SmallRt(kSrTexPrefetch);  // the entries' path only (the others read no entry)
  for (uint32_t k = 0; k < j.texKeyCount; ++k) {
    if (pf) {
      if (k + kTexPfEnt < j.texKeyCount) {
        const TexKey& a = j.texKeys[k + kTexPfEnt];
        if (a.used && a.read && a.e) TexPfEntry(a.e);
      }
      if (k + kTexPfTex < j.texKeyCount) {
        const TexKey& a = j.texKeys[k + kTexPfTex];
        if (a.used && a.read && a.e) TexPfTex(a.e);
      }
    }
    const TexKey& t = j.texKeys[k];
    if (!t.used) continue;
    if (t.read && j.resolved) {
      // The table's entry is still the one the view came from and still describes the live texture.
      if (!t.e || t.e->version.load(std::memory_order_relaxed) != t.ver ||
          t.e->slot.load(std::memory_order_relaxed) != kTeLive || !TexCheckRaw(env, *t.e)) {
        if (t.e) const_cast<TexEntry*>(t.e)->dirty.store(1, std::memory_order_relaxed);  // rebuilt after the pass
        return kPTexture;
      }
    } else if (t.read) {
      void* v = nullptr;
      if (gbbatch::PredictView(env, t.tex, t.aux, t.type, kTexSize, &v) != gbbatch::kOk || v != t.view)
        return kPTexture;
    } else if (!TexClassOk(env, t.tex) || SwapDue(t.tex, t.aux)) {
      return kPTexture;
    }
  }
  return kPExecuted;
}

// Render thread, after the checks and before the list: slot 26's vt[18] of the
// recorded render-target textures (their one-time mip generation, as their
// first draw would do it). Returns the calls.
uint32_t ReplayRtRaw(const Job& j) {
  if (!g_innerRt) return 0;
  const gbbatch::TexEnv& env = j.env->tex;
  uint32_t n = 0;
  for (uint32_t k = 0; k < j.texKeyCount; ++k) {
    const TexKey& t = j.texKeys[k];
    if (!t.used || *reinterpret_cast<void* const*>(t.tex) != env.texVtbl) continue;
    const void* inner = *reinterpret_cast<void* const*>(t.tex + 0x10);
    if (!inner || *static_cast<void* const*>(inner) != g_innerRt) continue;
    ReplayVt18(t.tex);
    ++n;
  }
  return n;
}

bool ReplayRtGuarded(const Job& j, uint32_t* calls) {
  __try {
    *calls += ReplayRtRaw(j);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

int ReplayAndCheckGuarded(const Job& j, uint32_t* replays) {
  __try {
    *replays += ReplayStreamingRaw(j);
    return CheckTexturesRaw(j);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return kPTexture;
  }
}

// After an executed pass: mat+0x18c as the stock loop leaves it.
void RestoreMatsRaw(const Job& j) {
  for (uint32_t m = 0; m < j.matCount; ++m) {
    const RecMat& rm = j.mats[m];
    if (rm.last < 0 || !rm.alive) continue;
    auto* item = *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(j.snap[rm.last]) + 0x10);
    *reinterpret_cast<uint32_t*>(rm.mat + 0x18c) = *reinterpret_cast<uint32_t*>(item + 0xd4);
  }
}

bool RestoreMatsGuarded(const Job& j) {
  __try {
    RestoreMatsRaw(j);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
