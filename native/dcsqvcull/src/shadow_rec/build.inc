// Stage A on workers: the reads, then the commit in vector order
// Part of shadow_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Stage A, part 1: the reads (any worker, chunks of casters)
// ---------------------------------------------------------------------------
PreMat* PreMatFor(Job& j, int t, uint8_t* mat) {
  const Env& env = *j.env;
  PreMat* tab = j.preMats[t];
  size_t i = Mix(reinterpret_cast<uintptr_t>(mat)) & (kPreMatTable - 1);
  for (uint32_t p = 0; p < kPreMatTable; ++p, i = (i + 1) & (kPreMatTable - 1)) {
    PreMat& s = tab[i];
    if (s.gen == j.gen && s.mat == mat) return &s;
    if (s.gen == j.gen) continue;
    s = PreMat();
    s.mat = mat;
    s.gen = j.gen;
    s.textured = instcount::IsTextured(mat) ? 1 : 0;
    s.mask = s.textured && env.maskFor ? env.maskFor(mat) : nullptr;
    s.shader = *reinterpret_cast<uint8_t**>(mat + 0x30);
    s.shaderOk = s.shader && *reinterpret_cast<void**>(s.shader) == env.shaderVt;
    if (s.shaderOk) {
      s.tech = shadowbatch::TechOf(mat);
      s.effect = *reinterpret_cast<void**>(s.shader + 0x50);
      s.techBegin = *reinterpret_cast<void**>(s.shader + 0xb0);
    }
    return &s;
  }
  return nullptr;
}

// The mesh entry still describes the live mesh (once per entry per thread):
// MeshSame (a rejected entry: the same identity).
bool PreMeshOk(Job& j, int t, uint8_t* mesh, const MeshEntry* me) {
  auto live = [&] {
    MeshLive l;
    const char* why = ReadMesh(mesh, l);
    return MeshSame(l, why, *me);
  };
  size_t s = Mix(reinterpret_cast<uintptr_t>(me)) & (kMeshCache - 1);
  for (uint32_t p = 0; p < kMeshCache; ++p, s = (s + 1) & (kMeshCache - 1)) {
    if (j.preMeshGen[t][s] != j.gen) {
      const bool ok = live();
      j.preMeshGen[t][s] = j.gen;
      j.preMeshKey[t][s] = me;
      j.preMeshOk[t][s] = ok ? 1 : 0;
      return ok;
    }
    if (j.preMeshKey[t][s] == me) return j.preMeshOk[t][s] != 0;
  }
  return live();  // cache full: check directly
}

// The texture sets of a textured caster (slot 5's loop [V NGModel
// 0x177f4..0x1785c]), appended to preSets[t]. kRecorded, or why not.
int PreTextures(Job& j, int t, Pre& p, const PreMat& pm) {
  const Env& env = *j.env;
  uint8_t* mat = p.mat;
  auto* props = *reinterpret_cast<uint8_t**>(mat + 0x28);
  auto* arr = *reinterpret_cast<uint8_t***>(p.item + 0x18);
  if (!props || !arr || !*arr) {
    g_classNoSets++;
    return kRTexClass;
  }
  const uint32_t n = ngb::TexN(mat);
  if (n > 32) return kRTooMany;
  const uint8_t* recs = *reinterpret_cast<uint8_t**>(pm.shader + 0xc8);
  const uint8_t* recEnd = *reinterpret_cast<uint8_t**>(pm.shader + 0xd0);
  const int64_t nrec = recs && recEnd > recs ? (recEnd - recs) / 0x50 : 0;
  const uint8_t* en = *arr + static_cast<size_t>(*reinterpret_cast<uint32_t*>(props + 0x26c)) * 0x18;
  p.setFirst = j.preSetCount[t];
  p.setCount = 0;
  for (uint32_t i = 0; i < n; ++i, en += 0x18) {
    const int64_t h = ngb::Tex(mat)[i];
    if (h == -1) continue;
    auto* tex = *reinterpret_cast<uint8_t* const*>(en + 8);
    const int64_t aux = *reinterpret_cast<const int64_t*>(en);
    const bool read = !shadowtex::Skippable(*pm.mask, h);
    if (!tex) {
      if (read) return kRTexNull;  // slot 26 leaves the variable as an earlier draw set it
      continue;                    // nothing at all
    }
    if (h < 0 || h >= nrec) {
      g_classRange++;
      return kRTexClass;
    }
    if (!TexClassOk(env.tex, tex)) {
      const void* vt = *reinterpret_cast<void* const*>(tex);
      const void* inner = vt == env.tex.texVtbl ? *reinterpret_cast<void* const*>(tex + 0x10) : nullptr;
      CensusAdd(g_census, vt, inner ? *static_cast<void* const*>(inner) : nullptr);  // as TexClassOk read them
      return kRTexClass;
    }
    if (j.preSetCount[t] == kPreSets) return kRTooMany;
    const int32_t type = *reinterpret_cast<const int32_t*>(recs + h * 0x50 + 0xc);
    j.preSets[t][j.preSetCount[t]++] = {tex, aux, type, static_cast<int32_t>(h), static_cast<uint8_t>(read)};
    ++p.setCount;
  }
  return kRecorded;
}

// R61: a pointer read from a caster that can be dereferenced as a DCS heap
// object: 8-aligned, above the first 64 KB, in the 47-bit user range. The
// renderable, its item and its material are such objects. The faults of R55
// and R59/R60 (F10 map after a mission restart) were [mat] with mat read from
// recycled memory: 0xc600000005 (unaligned) and a non-canonical one.
inline bool PlausiblePtr(const void* p) {
  const uintptr_t a = reinterpret_cast<uintptr_t>(p);
  return a >= 0x10000 && a < 0x800000000000ull && (a & 7) == 0;
}
std::atomic<uint64_t> g_implausible{0};  // casters whose pointers were not plausible (their jobs dropped)

// A caster pointer that is not plausible: the vector is not this frame's
// (recycled memory). The job is dropped like one on a recycled heap: the
// primary does not commit it (PreAndCommit, j.recycled).
inline void Implausible(Job& j, Pre& p) {
  g_implausible.fetch_add(1, std::memory_order_relaxed);
  j.recycled.store(1, std::memory_order_relaxed);
  p.code = kRNotModel;
}

void PreOne(Job& j, int t, size_t i) {
  const Env& env = *j.env;
  Pre& p = j.pre[i];
  p.thread = static_cast<uint8_t>(t);
  p.pm = nullptr;
  p.me = nullptr;
  p.srv = nullptr;
  p.group = 0;
  p.setCount = 0;
  p.texCode = kRecorded;
  p.meshOk = 0;
  void* r = j.snap[i];
  if (r && !PlausiblePtr(r)) return Implausible(j, p);
  if (!r || *static_cast<void**>(r) != env.smrVt) {
    p.code = kRNotSmr;
    return;
  }
  auto* item = *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(r) + 0x10);
  if (item && !PlausiblePtr(item)) return Implausible(j, p);
  auto* mat = item ? *reinterpret_cast<uint8_t**>(item + 0x10) : nullptr;
  if (mat && !PlausiblePtr(mat)) return Implausible(j, p);
  if (!mat || *reinterpret_cast<void**>(mat) != env.modelVt) {
    p.code = kRNotModel;
    return;
  }
  p.item = item;
  p.mat = mat;
  p.mesh = *reinterpret_cast<uint8_t**>(item + 0xc0);
  const PreMat* pm = PreMatFor(j, t, mat);
  if (!pm) {
    p.code = kRMatTable;
    return;
  }
  p.code = -1;
  p.pm = pm;
  const bool textured = pm->textured != 0;
  p.group = GroupOf(mat, item, textured, pm->mask);
  if (!(j.scope & (textured ? kScopeTextured : kScopeUntextured)) || (textured && !pm->mask) || !pm->shaderOk)
    return;  // the material's decision is the reason
  p.me = FindMesh(*j.tab, p.mesh, pm->shader, pm->tech, pm->effect, pm->techBegin);
  if (p.me) {
    Touch(p.me->lastUse, j.useGen);
    p.meshOk = PreMeshOk(j, t, p.mesh, p.me) ? 1 : 0;
  }
  p.page = *reinterpret_cast<uint32_t*>(item + 0xd0);
  p.srv = PageSrv(env, p.page);
  p.pso = *reinterpret_cast<uint32_t*>(item + 0xd4);
  if (textured) {
    const uint32_t s0 = j.preSetCount[t];
    p.texCode = static_cast<int8_t>(PreTextures(j, t, p, *pm));
    if (p.texCode != kRecorded) j.preSetCount[t] = s0;
  }
}

// Reads the chunk starting at caster `from` on thread t and publishes it
// (chunkGen, release: its Pre entries and thread t's tables it points into).
// R30 (as gb_rec.h, live crash 2026-10-11): the casters live in DCS's frame
// heap, reset for the next frame; a job whose pass did not come in its frame
// (late, stale) must not read them after that. Checked before each read
// phase; a fault that slips between check and read is contained per job when
// the heap was recycled (RecycledFilter), else the pool still latches off.
std::atomic<uint64_t> g_recycledJobs{0}, g_recycledFaults{0}, g_recycledAtPass{0};
inline bool HeapRecycled(const Job& j) {
  return j.heapGen && g_frameHeapGen.load(std::memory_order_acquire) != j.heapGen;
}
// Field report 0.5.5 (GitHub NIGos/dcs-control#1): a local player slot change
// (spawn as a Combined Arms commander) at 21:54:13.258, the G-buffer
// executions on a new render graph 166 ms later, a G-buffer worker's AV on
// [item+0xd4] 66 ms after that: the job had started on the new graph's
// frames (generation current) while DCS was still freeing the previous
// unit's objects. A fault in a job started from 1 s before to 2 s after a
// scene change (g_sceneChangeQpc) is that, not a recorder bug: contained per
// job, like a recycled heap. Elsewhere a fault still latches the recorder off.
constexpr double kSceneBeforeMs = 1000.0, kSceneAfterMs = 2000.0;
inline bool SceneChangingAt(int64_t tStart, int64_t change, double qpcToUs) {
  if (!change || !tStart) return false;
  const double ms = static_cast<double>(tStart - change) * qpcToUs / 1000.0;
  return ms > -kSceneBeforeMs && ms < kSceneAfterMs;
}
inline bool SceneChanging(int64_t tStart) {
  return SceneChangingAt(tStart, g_sceneChangeQpc.load(std::memory_order_acquire), defrec::QpcToUs());
}
inline int RecycledFilter(unsigned long code, const Job& j) {
  if (code == EXCEPTION_ACCESS_VIOLATION && (HeapRecycled(j) || SceneChanging(j.tStart))) {
    g_recycledFaults.fetch_add(1, std::memory_order_relaxed);
    return EXCEPTION_EXECUTE_HANDLER;
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

void PreChunk(Job& j, int t, uint32_t from) {
  const uint32_t n = static_cast<uint32_t>(j.n);
  const uint32_t to = from + kPreChunk < n ? from + kPreChunk : n;
  if (HeapRecycled(j))  // counted as read without touching a caster: the primary drops the job
    j.recycled.store(1, std::memory_order_relaxed);
  else
    for (uint32_t i = from; i < to; ++i) PreOne(j, t, i);
  j.th[t].pre += to - from;
  j.chunkGen[from / kPreChunk].store(j.gen, std::memory_order_release);
  j.preDone.fetch_add(to - from, std::memory_order_release);
}

// Reads chunks of casters until none is left (t: 0 primary, 1.. helpers).
void PreChunks(Job& j, int t) {
  LoadScope load(g_load);
  const uint32_t n = static_cast<uint32_t>(j.n);
  for (;;) {
    const uint32_t from = j.preNext.fetch_add(kPreChunk, std::memory_order_relaxed);
    if (from >= n) return;
    PreChunk(j, t, from);
  }
}

// Primary: every chunk read (the helpers' last ones included). False after
// kPreWaitUs (a helper stalled: the job is not built).
bool WaitPre(Job& j) {
  const int64_t t0 = defrec::Qpc();
  const double k = defrec::QpcToUs();
  for (uint32_t spin = 0; j.preDone.load(std::memory_order_acquire) < j.n; ++spin) {
    if ((defrec::Qpc() - t0) * k > kPreWaitUs) return false;
    // Yield after a short spin (as ClosePhase): on 2-4 core CPUs a pure spin
    // can hold the core the helper it waits for needs, so the job ran late.
    if (spin < 4096)
      _mm_pause();
    else
      SwitchToThread();
  }
  return true;
}

// ---------------------------------------------------------------------------
// Stage A, part 2: the commit (primary, in vector order; job tables only)
// ---------------------------------------------------------------------------
// The keys of a textured caster's sets, the read ones matched to the key's
// PS slots. kRecorded, or why not.
int CommitTextures(Job& j, const Pre& p, const KeyEntry& key, Rec& rc) {
  rc.setFirst = j.setCount;
  rc.setCount = 0;
  uint32_t found = 0;
  const PreSet* s = j.preSets[p.thread] + p.setFirst;
  for (uint32_t k = 0; k < p.setCount; ++k) {
    const int32_t tk = TexKeyFor(j, s[k].tex, s[k].aux, s[k].type, s[k].read != 0);
    if (tk < 0 || j.setCount == kMaxSetRefs) return kRTooMany;
    j.setKeys[j.setCount++] = static_cast<uint16_t>(tk);
    ++rc.setCount;
    if (!s[k].read) continue;
    int q = 0;
    while (q < key.psTexCount && key.psTexH[q] != s[k].h) ++q;
    if (q == key.psTexCount || (found & (1u << q))) return kRTexMissing;
    found |= 1u << q;
    rc.psKey[q] = static_cast<uint16_t>(tk);
  }
  if (found != (1u << key.psTexCount) - 1) return kRTexMissing;
  return kRecorded;
}

// Material-level decision (its first caster in the job), from that caster's reads.
void DecideMaterial(Job& j, MatSlot& ms, const PreMat& pm) {
  const Env& env = *j.env;
  ms.textured = pm.textured;
  ms.mask = pm.mask;
  ms.shader = pm.shader;
  if (!(j.scope & (ms.textured ? kScopeTextured : kScopeUntextured))) {
    ms.why = static_cast<int8_t>(ms.textured ? kRTextured : kRScope);
    return;
  }
  if (ms.textured && !ms.mask) {
    ms.why = kRTexMask;
    return;
  }
  if (!pm.shaderOk) {
    ms.why = kRNoShader;
    return;
  }
  ms.tech = pm.tech;
  ms.effect = pm.effect;
  ms.techBegin = pm.techBegin;
  ms.key = FindKey(*j.tab, ms.shader, ms.tech, j.flags, ms.effect, ms.techBegin);
  if (ms.key) Touch(ms.key->lastUse, j.useGen);
  if (!ms.key && KeyCooling(*j.tab, ms.shader, ms.tech, j.flags, ms.effect, ms.techBegin, 0, true)) {
    ms.why = kRKeyCooling;  // relearnt by a probe once its cooldown ends (Want below)
  } else if (!ms.key) {
    ms.why = static_cast<int8_t>(env.compiled && !env.compiled(ms.shader, ms.tech) ? kRNoCompile : kRKeyPending);
  } else if (ms.key->state.load(std::memory_order_acquire) <= 0) {
    ms.why = kRKeyRejected;
  } else if (env.vsCurrent && !env.vsCurrent(ms.shader, ms.tech, ms.key->vs)) {
    ms.why = kRNoCompile;  // A2: shadow_inst's entry no longer names the key's VS
  } else if (!ms.textured && ms.key->psTexCount) {
    ms.why = kRTexMissing;  // its PS would read a texture this caster never sets
  } else {
    ms.why = kRecorded;
  }
}

int Classify(Job& j, size_t i) {
  const Pre& p = j.pre[i];
  j.group[i] = 0;
  if (p.code >= 0) return p.code;
  MatSlot* ms = MatSlotFor(j, p.mat);
  if (!ms) return kRMatTable;
  ms->last = static_cast<int32_t>(i);
  const PreMat& pm = *p.pm;
  if (ms->why < 0) DecideMaterial(j, *ms, pm);
  const bool textured = ms->textured != 0;
  // Two threads read the material: a caster whose reads differ from the
  // decision's (a mask published in between) is residual, in the class the
  // decision's reads give it.
  if (pm.textured != ms->textured || pm.mask != ms->mask || pm.shader != ms->shader) {
    j.group[i] = GroupOf(p.mat, p.item, textured, ms->mask);
    return kRTexMask;
  }
  j.group[i] = p.group;
  if (ms->why != kRecorded) {
    if (ms->why == kRKeyPending || ms->why == kRKeyCooling) Want(j, i, ms->shader, ms->tech, p.mesh);
    return ms->why;
  }
  if (pm.tech != ms->tech || pm.effect != ms->effect || pm.techBegin != ms->techBegin) return kRNoShader;
  const KeyEntry* key = ms->key;
  const MeshEntry* me = p.me;
  if (!me) {
    Want(j, i, ms->shader, ms->tech, p.mesh);
    return kRMeshPending;
  }
  if (!p.meshOk) {
    // Another object at the mesh's address (or its fields changed): probed
    // again, unless an entry of it was superseded lately (MeshCooling).
    if (!MeshCooling(*j.tab, p.mesh, ms->shader, ms->tech, ms->effect, ms->techBegin, j.useGen))
      Want(j, i, ms->shader, ms->tech, p.mesh);
    return kRMeshChanged;
  }
  if (me->state.load(std::memory_order_acquire) <= 0) return kRMeshRejected;
  bool full = false;
  ID3D11ShaderResourceView* srv = PageFor(j, p.page, p.srv, &full);
  if (!srv) return full ? kRTooMany : kRPage;
  Rec rc = {};
  rc.key = key;
  rc.mesh = me;
  rc.srv = srv;
  rc.caster = static_cast<uint32_t>(i);
  rc.pso = p.pso;
  rc.tex = textured ? 1 : 0;
  rc.alive = 1;
  if (textured) {
    if (p.texCode != kRecorded) return p.texCode;
    const uint32_t sets0 = j.setCount;
    const int why = CommitTextures(j, p, *key, rc);
    if (why != kRecorded) {
      j.setCount = sets0;
      return why;
    }
  }
  if (ms->rec < 0) {
    if (j.matCount == kMaxRecMats) return kRTooMany;
    RecMat& rm = j.mats[j.matCount];
    rm.mat = p.mat;
    rm.key = key;
    rm.slot = static_cast<uint32_t>(ms - j.matSlots);
    rm.last = -1;
    rm.alive = false;
    memcpy(rm.cb, p.mat + kCbOff, kCbLen);
    ms->rec = static_cast<int32_t>(j.matCount++);
  }
  rc.mat = static_cast<uint32_t>(ms->rec);
  j.recs[j.recCount++] = rc;
  if (textured) {
    ++j.textured;
    j.needGo = true;
  }
  return kRecorded;
}

// Stage A (workers; the offline tests call BuildJob directly). CPU only: DCS
// memory is read, never written; no D3D call; no texture view is read.
// BeginBuild snapshots the vector; the reads (PreChunks) run on one or two
// workers; CommitBuild classifies in vector order from them. Every batching
// group class with a residual caster is marked (its recorded casters become
// residual in FinishPhase). Plain (the pool runs it under SEH).
int BeginBuild(Job& j) {
  j.recCount = j.matCount = j.pageCount = j.wantCount = j.recorded = 0;
  j.texKeyCount = j.setCount = j.vt23Count = j.swapCount = j.textured = j.texRecorded = 0;
  j.groupCount = j.groupsTex = j.draws = 0;
  j.needGo = j.resolved = false;
  j.missCount = j.refreshCount = 0;
  j.chunkFail.store(false, std::memory_order_relaxed);
  j.nextGroup.store(0, std::memory_order_relaxed);
  j.texTo = j.chunk = 0;
  j.cbBytes = 0;
  j.recordUs = j.commitUs = j.resolveUs = 0;
  memset(j.reasons, 0, sizeof(j.reasons));
  j.n = 0;
  j.begin = nullptr;
  j.result = kBuildNone;
  j.preNext.store(0, std::memory_order_relaxed);
  j.preDone.store(0, std::memory_order_relaxed);
  for (uint32_t& c : j.preSetCount) c = 0;
  for (ThreadOut& o : j.th) o = ThreadOut();  // the helpers touch theirs only after preGo
  j.joined.store(0, std::memory_order_relaxed);
  j.recPhase.store(kRpWait, std::memory_order_relaxed);  // published to the helpers by preGo
  j.recClosed.store(kRpWait, std::memory_order_relaxed);
  j.recActive.store(0, std::memory_order_relaxed);
  j.tCommit = j.tP1 = 0;
  auto** begin = static_cast<void**>(j.vec[0]);
  auto** end = static_cast<void**>(j.vec[1]);
  j.begin = begin;
  if (!begin || end < begin) return j.result = kBuildNoVector;
  const size_t n = static_cast<size_t>(end - begin);
  if (n > kMaxCasters) return j.result = kBuildOversize;
  memcpy(j.snap, begin, n * sizeof(void*));
  j.n = n;
  if (++j.gen == 0) {
    memset(j.matSlots, 0, sizeof(j.matSlots));
    memset(j.wantGen, 0, sizeof(j.wantGen));
    memset(j.texGen, 0, sizeof(j.texGen));
    memset(j.groupGen, 0, sizeof(j.groupGen));
    memset(j.meshGen, 0, sizeof(j.meshGen));
    memset(j.gHashGen, 0, sizeof(j.gHashGen));
    memset(j.preMats, 0, sizeof(j.preMats));
    memset(j.preMeshGen, 0, sizeof(j.preMeshGen));
    for (auto& g : j.chunkGen) g.store(0, std::memory_order_relaxed);
    j.gen = 1;
  }
  return kBuildOk;
}

// The commit of casters [from, to), in vector order (their reads are done).
void CommitRange(Job& j, size_t from, size_t to) {
  for (size_t i = from; i < to; ++i) {
    j.want[i] = 0;
    const int r = Classify(j, i);
    j.reason[i] = static_cast<uint8_t>(r);
    ++j.reasons[r];
  }
}

int CommitEnd(Job& j) {
  for (uint32_t m = 0; m < j.matCount; ++m) j.mats[m].last = j.matSlots[j.mats[m].slot].last;
  for (size_t i = 0; i < j.n; ++i)
    if (j.group[i] && j.reason[i] != kRecorded) GroupMarked(j, j.group[i], true);
  return j.result = kBuildOk;
}

int CommitBuild(Job& j) {
  CommitRange(j, 0, j.n);
  return CommitEnd(j);
}

// Primary: the reads and the commit pipelined. The next chunk in vector
// order is committed as soon as it is read (by any thread); while it is not
// ready the primary reads an untaken chunk itself, else waits (bounded). The
// classification equals CommitBuild's after all reads: the same Classify
// calls in the same order on the same reads. False when a helper stalled
// (kPreWaitUs): the job is not built.
bool PreAndCommit(Job& j) {
  const uint32_t n = static_cast<uint32_t>(j.n);
  const uint32_t chunks = (n + kPreChunk - 1) / kPreChunk;
  const double k = defrec::QpcToUs();
  double commitUs = 0;
  uint32_t next = 0;
  int64_t w0 = 0;  // start of a wait for a chunk a helper holds
  uint32_t spins = 0;
  {
    LoadScope load(g_load);
    while (next < chunks) {
      if (j.chunkGen[next].load(std::memory_order_acquire) == j.gen) {
        if (j.recycled.load(std::memory_order_relaxed) || HeapRecycled(j)) {
          j.recycled.store(1, std::memory_order_relaxed);
          j.commitUs = commitUs;
          return false;  // not committed: j.result stays kBuildNone
        }
        const int64_t c0 = defrec::Qpc();
        const size_t from = static_cast<size_t>(next) * kPreChunk;
        CommitRange(j, from, from + kPreChunk < n ? from + kPreChunk : n);
        commitUs += (defrec::Qpc() - c0) * k;
        ++next;
        w0 = 0;
        continue;
      }
      if (j.preNext.load(std::memory_order_relaxed) < n) {
        const uint32_t from = j.preNext.fetch_add(kPreChunk, std::memory_order_relaxed);
        if (from < n) {
          PreChunk(j, 0, from);
          continue;
        }
      }
      // A helper whose stage-A read faulted (contained, HelperBody) never
      // publishes its chunk: the job is dropped anyway, so do not wait out
      // kPreWaitUs for it (helpers still reading keep the slot busy).
      if (j.recycled.load(std::memory_order_relaxed)) {
        j.commitUs = commitUs;
        return false;  // not committed: j.result stays kBuildNone
      }
      if (!w0) {
        w0 = defrec::Qpc();
        spins = 0;
      }
      if ((defrec::Qpc() - w0) * k > kPreWaitUs) {
        j.commitUs = commitUs;
        return false;
      }
      if (++spins < 4096)  // then yield: see WaitPre
        _mm_pause();
      else
        SwitchToThread();
    }
  }
  const int64_t c0 = defrec::Qpc();
  CommitEnd(j);
  j.commitUs = commitUs + (defrec::Qpc() - c0) * k;
  return true;
}

// The texture keys from the table (worker, after the commit, the table's lock
// held shared): a read key takes its entry's view (getSRV's pick for slot 5's
// size) when the entry is usable, current and has no swap due; a missing or
// stale entry is built after the pass (its casters are residual this frame).
// An unread key needs only a replicated class and no swap due. Replaces the
// render thread's snapshot: phase 2 does not wait.
void ResolveTexKeys(Job& j) {
  const TexTable& t = *j.tex;
  const gbbatch::TexEnv& env = j.env->tex;
  for (uint32_t k = 0; k < j.texKeyCount; ++k) {
    TexKey& tk = j.texKeys[k];
    tk.ok = 0;
    tk.view = nullptr;
    tk.e = nullptr;
    if (!tk.read) {
      tk.ok = TexClassOk(env, tk.tex) && !SwapDue(tk.tex, tk.aux) ? 1 : 0;
      continue;
    }
    const TexEntry* e = TexFind(t, tk.tex, tk.aux, tk.type);
    if (!e) {
      if (j.missCount < kMaxTexKeys) j.misses[j.missCount++] = {tk.tex, tk.aux, tk.type};
      continue;
    }
    const_cast<TexEntry*>(e)->lastUse.store(j.useGen, std::memory_order_relaxed);
    ID3D11ShaderResourceView* v = nullptr;
    if (!e->usable || e->dirty.load(std::memory_order_relaxed) || TexSwapDueGuarded(*e) || !TexPick(*e, kTexSize, &v)) {
      if ((e->usable || e->why == kTwSwap || e->why == kTwFault || e->dirty.load(std::memory_order_relaxed)) &&
          j.refreshCount < kMaxTexKeys) {
        j.refreshId[j.refreshCount] = e->id;
        j.refresh[j.refreshCount++] = e;
      }
      continue;
    }
    tk.e = e;
    tk.ver = e->version.load(std::memory_order_relaxed);
    tk.id = e->id;
    tk.view = v;
    tk.ok = 1;
  }
  j.resolved = true;
}

int BuildJob(Job& j) {
  const int r = BeginBuild(j);
  if (r != kBuildOk) return r;
  PreChunks(j, 0);
  return CommitBuild(j);
}

// Render thread: the snapshot of a job's texture keys. Read keys: the view
// DCS's getSRV would return now (PredictView; no swap due), referenced until
// the pass is done; the other keys: replicated class, no swap due.
uint8_t PredictViewGuarded(const gbbatch::TexEnv& env, uint8_t* tex, int64_t aux, int32_t type, void** view) {
  __try {
    return gbbatch::PredictView(env, tex, aux, type, kTexSize, view);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return gbbatch::kTexClass;
  }
}

bool SkipStateOkGuarded(const gbbatch::TexEnv& env, const uint8_t* tex, int64_t aux) {
  __try {
    return TexClassOk(env, tex) && !SwapDue(tex, aux);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

bool AddRefGuarded(IUnknown* p) {
  __try {
    p->AddRef();
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

void TakeSnapshot(Job& j) {
  const gbbatch::TexEnv& env = j.env->tex;
  for (uint32_t k = 0; k < j.texKeyCount; ++k) {
    TexKey& t = j.texKeys[k];
    t.ok = 0;
    t.view = nullptr;
    if (t.read) {
      void* v = nullptr;
      if (PredictViewGuarded(env, t.tex, t.aux, t.type, &v) == gbbatch::kOk &&
          (!v || AddRefGuarded(static_cast<IUnknown*>(v)))) {
        t.view = static_cast<ID3D11ShaderResourceView*>(v);
        t.held = v != nullptr;
        t.ok = 1;
      }
    } else {
      t.ok = SkipStateOkGuarded(env, t.tex, t.aux) ? 1 : 0;
    }
  }
  j.snapped = true;
  j.tSnap = defrec::Qpc();
  j.goState.store(kGoRun, std::memory_order_release);
  defrec::Signal(j.go, j.goMark);
}

void Demote(Job& j, uint32_t r, int why) {
  Rec& rc = j.recs[r];
  rc.alive = 0;
  j.reason[rc.caster] = static_cast<uint8_t>(why);
  --j.reasons[kRecorded];
  ++j.reasons[why];
}

// One phase's records (untextured, or textured with the snapshot's views):
// textured records without a usable snapshot become residual and mark their
// class; records in a marked class become residual; the materials, texture
// keys and streaming requests still used are marked.
void FinishPhase(Job& j, bool textured, bool snapshot) {
  if (textured)
    for (uint32_t r = 0; r < j.recCount; ++r) {
      Rec& rc = j.recs[r];
      if (!rc.tex || !rc.alive) continue;
      bool ok = snapshot;
      for (uint32_t s = 0; ok && s < rc.setCount; ++s) ok = j.texKeys[j.setKeys[rc.setFirst + s]].ok != 0;
      if (ok) continue;
      Demote(j, r, kRTexView);
      GroupMarked(j, j.group[rc.caster], true);
    }
  for (uint32_t r = 0; r < j.recCount; ++r) {
    Rec& rc = j.recs[r];
    if (rc.tex != (textured ? 1 : 0) || !rc.alive) continue;
    if (GroupMarked(j, j.group[rc.caster], false)) {
      Demote(j, r, kRGroup);
      continue;
    }
    j.mats[rc.mat].alive = true;
    if (!textured) continue;
    for (int p = 0; p < rc.key->psTexCount; ++p) rc.psView[p] = j.texKeys[rc.psKey[p]].view;
    for (uint32_t s = 0; s < rc.setCount; ++s) {
      TexKey& t = j.texKeys[j.setKeys[rc.setFirst + s]];
      if (t.used) continue;
      t.used = 1;
      bool seen = false;  // one streaming request per texture (keys differ by aux/type)
      for (uint32_t v = 0; v < j.vt23Count && !seen; ++v) seen = j.vt23[v] == t.tex;
      if (!seen) j.vt23[j.vt23Count++] = t.tex;
    }
  }
}

// shadow_inst's instanced variant of the key's VS, built against that VS
// (lock-free map; shadow batching's leaders use the same).
ID3D11VertexShader* InstancedVs(const KeyEntry& k) {
  void* expect = nullptr;
  ID3D11VertexShader* vs = shadowinst::FindVsEx(k.shader.load(std::memory_order_relaxed), k.tech, 0, &expect);
  return vs && expect == static_cast<void*>(k.vs) ? vs : nullptr;
}
