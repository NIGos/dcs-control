// Runtime state, the pass target
// Part of shadow_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Runtime state
// ---------------------------------------------------------------------------
std::atomic<bool> g_on{false};      // [Model] ShadowRecorder, the kill switch, bench mode 28
std::atomic<bool> g_verify{false};  // [Suite] ShadowRecVerify
std::atomic<uint32_t> g_scope{kDefaultScope};
std::atomic<int> g_state{0};        // 0 = not tried (retried), 1 = ready, -1 = unavailable
std::atomic<bool> g_disabled{false};
// Passes drawn from a command list (monotonic; the status word reads it to
// tell a working recorder from an idle one).
std::atomic<uint64_t> g_workPasses{0};
std::atomic<bool> g_shutdown{false};
std::atomic<int> g_inside{0};
bool g_chained = false;
shadowpass::WrapFn g_prevWrap = nullptr;
instcount::OverrideFn g_prevOverride = nullptr;
DWORD g_renderTid = 0;
Env g_env;
Tables g_tab;
// Long sessions (render thread): the tables a compaction replaced, freed once
// no job snapshot uses them; when the next compaction is due; totals.
Tables g_tabOld;
CompactPlan g_plan;
CompactStats g_lastCompact;
std::atomic<uint64_t> g_compactions{0}, g_oldFreed{0};
defrec::Pool g_pool;  // worker Wk(s, t): cascade s's primary (t 0) and helpers (t 1..kThreads-1)
inline int Wk(int s, int t) { return s + kSlots * t; }
inline bool SlotBusy(int s) {
  for (int t = 0; t < kThreads; ++t)
    if (g_pool.Busy(Wk(s, t))) return true;
  return false;
}
ID3D11DeviceContext* g_ctx = nullptr;
ID3D11Buffer* g_offBuf[kThreads * kSlots] = {};               // t127 per worker
ID3D11ShaderResourceView* g_offSrv[kThreads * kSlots] = {};
// [Model] ShadowRecorderWaitUs: the render thread's wait for a job at the pass
// (longer: the pass is drawn stock and counted late); ShadowRecorderPriority:
// worker thread priority (-2..2, THREAD_PRIORITY_*); ShadowRecorderSplit:
// cascades whose jobs are shared with helper workers (bits 0-3);
// ShadowRecorderHelpers: at most this many helpers per job (0-3; the count
// follows the cascade's casters and lateness, HelpersFor);
// ShadowRecorderInstancing: groups as one instanced draw.
std::atomic<uint32_t> g_waitUs{200};
std::atomic<int> g_priority{THREAD_PRIORITY_NORMAL};
std::atomic<uint32_t> g_split{0xf};
std::atomic<uint32_t> g_helpers{kThreads - 1};
std::atomic<bool> g_instancing{true};
int g_priorityApplied = 0x7fff;
// Nested lists (perf audit A6 b, R26 9.2b; [Model] ShadowRecorderNest, default 0, or [Model] SmallGpuBundle): a
// pass with two or more lists (the primary's and its helpers') first executes them, in the same order, into one
// render-thread deferred context and hands the immediate context that single list, so DCS's context runs one
// ExecuteCommandList(TRUE) per cascade instead of one per list (R26 9.2: about 12-15 us of GPU front end per extra
// list [I]). Exact: every list starts from the default state and sets all of its own state (each was recorded on its
// own deferred context, finished with FALSE), and a cascade's casters are depth GREATER with writes and no blending,
// so the order of lists is free anyway (R17 4). [Suite] ShadowRecVerify compares the depth texel for texel in the
// same frame, stock against the nested list. A failed CreateDeferredContext or FinishCommandList executes the lists
// one by one, as without the key, and stops nesting for the session. g_nestForce: the measurement kit's ABBA arm
// (measure_kit.h, [Suite] GpuBundleTiming; -1 = the configured value).
std::atomic<bool> g_nest{false};
std::atomic<int> g_nestForce{-1};
ID3D11DeviceContext* g_nestCtx = nullptr;  // render thread
bool g_nestBroken = false;                 // render thread
std::atomic<uint64_t> g_nestPasses{0}, g_nestLists{0}, g_nestNs{0}, g_nestFails{0};
// Pure: the arm in force, the lists a pass holds, and whether it nests them.
inline bool NestWanted(bool configured, int force) { return force < 0 ? configured : force != 0; }
inline int ListCount(ID3D11CommandList* const* cl, int n) {
  int c = 0;
  for (int i = 0; i < n; ++i) c += cl[i] != nullptr;
  return c;
}
inline bool ShouldNest(bool wanted, int lists, bool broken) { return wanted && !broken && lists >= 2; }
// Timeline (render thread): this render entry, and top-level passes since.
int64_t g_entryQpc = 0;
uint32_t g_topCount = 0;
uint32_t g_entryGen = 0;  // RenderGraph::render entries (render thread)
std::atomic<uint32_t> g_snapBell{0};  // slots whose stage A finished with textured casters (workers set)
int64_t g_cascEntryQpc = 0;  // the last entry of the cascades' RenderGraph (render thread)
int64_t g_lastPassQpc = 0;   // the end of the last cascade pass (render thread)

void Disable(const char* why) {
  if (!g_disabled.exchange(true)) Log("shadow recorder: disabled for this session (%s)", why);
}

// The exec entry handed to DCS's loop first (S6): an object whose vtable's
// slot 1 runs the cascade's list. Only vt[1] is ever called on loop entries
// [V GC 0xa5640]; the other slots point at a no-op.
struct ExecObj {
  void** vtbl;
  int slot;
};
using Vt1Fn = uint64_t(__fastcall*)(void* self, void* ctx);
uint64_t __fastcall ExecVt1(void* self, void* ctx);
uint64_t __fastcall ExecNop(void*, void*) { return 0; }
void* g_execVtbl[8];
ExecObj g_execObj[kSlots];

// Per recorded cascade (render thread unless noted).
struct Learned {
  bool cascade = false;  // render graph and collection index
  void* rg = nullptr;
  uint32_t idx = 0;
  bool target = false;   // the pass state below
  ID3D11DepthStencilView* dsv = nullptr;  // reference
  UINT nvp = 0, nsc = 0;
  D3D11_VIEWPORT vp[kVp] = {};
  D3D11_RECT sc[kVp] = {};
  uint32_t flags = 0;
  ID3D11SamplerState* pool[kSampSlots] = {};  // PS s5-s15 (references)
};
struct Stat {
  std::atomic<uint64_t> passes{0}, passReason[kPassReasons] = {}, casters{0}, casterReason[kCasterReasons] = {};
  std::atomic<uint64_t> recorded{0}, textured{0}, jobs{0}, jobsUsed{0}, refused{0}, cbBytes{0}, vt23{0};
  std::atomic<uint64_t> draws{0}, drawsHelper{0}, groups{0}, splitJobs{0}, helperLate{0}, preHelper{0}, casterReads{0};
  std::atomic<uint64_t> buildNs{0}, recordNs{0}, waitNs{0}, waitMaxNs{0}, checkNs{0}, execNs{0}, restoreNs{0};
  std::atomic<uint64_t> replayNs{0}, executeNs{0};
  // Timeline from RenderGraph::render entry (jobs used at a pass): signed sums in ns (negative: before entry).
  std::atomic<uint64_t> tlSamples{0}, tlSnapSamples{0}, tlHelperSamples{0}, tlTop{0}, early{0};
  std::atomic<int64_t> tlPass{0}, tlStart{0}, tlStageA{0}, tlSnap{0}, tlDone{0}, tlHelper{0};
  // Late jobs (pass drawn stock, the job finished later): same timeline, read when the cascade is re-armed.
  std::atomic<uint64_t> lateSamples{0};
  std::atomic<int64_t> latePass{0}, lateStart{0}, lateStageA{0}, lateDone{0}, lateP1{0}, lateSnap{0};
  std::atomic<uint64_t> lateSnapSamples{0};
  std::atomic<int64_t> tlP1{0};  // untextured groups recorded (jobs in time)
  std::atomic<int64_t> tlCommit{0}, lateCommit{0};  // stage A committed (before the keys' resolve)
  std::atomic<uint64_t> helpersQueued{0}, commitNs{0}, resolveNs{0};  // jobs used: helpers, primary commit/resolve time
  std::atomic<uint64_t> snapEarly{0}, snapLate{0}, snapKeys{0}, snapPre{0}, rearmLate{0}, staleStart{0};
  std::atomic<uint64_t> verifyPasses{0}, verifyMismatch{0}, verifyTexels{0}, verifyBadTexels{0}, verifyErrors{0},
      verifySkipped{0};
};
struct Casc {
  Learned learn;
  Job* job = nullptr;
  bool armed = false;       // the job was submitted and not consumed yet (render thread)
  uint32_t passGen = 0;     // the render entry whose cascade pass ran last
  ID3D11Buffer* b7 = nullptr;  // our per-view buffer (DEFAULT), copied from DCS's before each execute
  UINT b7Bytes = 0;
  int64_t lateEntry = 0, latePassQpc = 0;  // the render entry and pass time of a late job (0: none)
  bool lateMaint = false;  // the late job's table maintenance is still due
  uint32_t boost = 0;      // jobs left with one more helper (a recent job was late or tight)
  // R61: the frame-heap generation when Scene's sort last finished this
  // cascade's vector (the sort hook, pool thread; 0: never). A render-entry
  // start needs it current (EntryVectorFresh).
  std::atomic<uint64_t> sortGen{0};
  Stat st;
};
Casc g_casc[kSlots];
std::atomic<uint64_t> g_unsortedStarts{0};  // render-entry starts skipped: vector not sorted since the last heap reset
// feature-health item 7: of those, on an empty caster vector (begin == end: DCS sorts nothing, the cascade has no
// casters; harmless) - the rest are stale (a cascade with casters not re-sorted: the R61 guard's real refusals). Log
// only: both are skipped as before (gb_rec.h g_unsortedEmpty counts the same, there an empty vector is started).
std::atomic<uint64_t> g_unsortedEmpty{0};
// An empty caster vector (begin == end). A fault reading the header (the graph's own array) counts as not empty.
bool CasterVectorEmptyGuarded(void** vec) {
  __try {
    return vec[0] == vec[1];
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
// A render-entry start the R61 gate skips: counted, and split into empty / stale.
void CountUnsortedSkip(void** vec) {
  g_unsortedStarts.fetch_add(1, std::memory_order_relaxed);
  if (CasterVectorEmptyGuarded(vec)) g_unsortedEmpty.fetch_add(1, std::memory_order_relaxed);
}
std::atomic<uint64_t> g_probes{0}, g_probeOdd{0}, g_probeLeaders{0}, g_faults{0}, g_probePool{0};
// Texture table (the render thread maintains it; workers read it under the lock, shared).
TexTable g_tex;
SRWLOCK g_texLock = SRWLOCK_INIT;
constexpr uint32_t kTexEvictAge = 600;  // render entries without use
std::atomic<uint64_t> g_texBuilt{0}, g_texRefreshed{0}, g_texDeferred{0}, g_texFull{0}, g_rtReplays{0};
uint64_t g_texWhy[kTwCount] = {};
// Pending maintenance (render thread): the finished jobs' misses and stale entries.
TexMiss g_pendMiss[kMaxTexKeys];
const TexEntry* g_pendStale[kMaxTexKeys];
uint32_t g_pendStaleId[kMaxTexKeys];  // the entry's id when its job read it (TexSame)
uint32_t g_pendMissCount = 0, g_pendStaleCount = 0, g_pendGen = 0;
bool g_pendEvict = false;
TexIdle g_texIdle;  // R77
inline void NoteMissionEvent() { g_texIdle.eventGen.fetch_add(1, std::memory_order_acq_rel); }

// A job armed again: a start that comes too late for its worker leaves it unbuilt, and the upkeep would take the last
// frame's requests for this one's (their textures may be gone).
inline void ClearRequests(Job& j) {
  if (GBREC_FAULT(4)) return;
  j.resolved = false;
  j.missCount = j.refreshCount = j.texKeyCount = 0;
}

// A finished job's misses and stale entries, queued (render thread, its workers idle).
void QueueMaint(const Job& j) {
  for (uint32_t k = 0; k < j.missCount && g_pendMissCount < kMaxTexKeys; ++k) g_pendMiss[g_pendMissCount++] = j.misses[k];
  for (uint32_t k = 0; k < j.refreshCount && g_pendStaleCount < kMaxTexKeys; ++k) {
    g_pendStaleId[g_pendStaleCount] = j.refreshId[k];
    g_pendStale[g_pendStaleCount++] = j.refresh[k];
  }
  for (uint32_t k = 0; k < j.texKeyCount && g_pendStaleCount < kMaxTexKeys; ++k)
    if (j.texKeys[k].e && j.texKeys[k].e->dirty.load(std::memory_order_relaxed)) {
      g_pendStaleId[g_pendStaleCount] = j.texKeys[k].id;
      g_pendStale[g_pendStaleCount++] = j.texKeys[k].e;
    }
  g_pendGen = j.useGen;
  g_pendEvict = true;
}

// With the table wiped: no request made before it counts any more, a late job's neither (its textures may be gone).
void DropRequests() {
  g_pendMissCount = g_pendStaleCount = 0;
  g_pendEvict = false;
  for (Casc& cs : g_casc) cs.lateMaint = false;
}

// Builds the queued misses and rebuilds the queued entries when no job holds
// the lock (render thread: after the cascade passes, after every top-level
// pass, at the render entry).
void TryMaintain() {
  if ((!g_pendMissCount && !g_pendStaleCount && !g_pendEvict) || !g_tex.e) return;
  if (!TryAcquireSRWLockExclusive(&g_texLock)) {
    g_texDeferred++;
    return;
  }
  const gbbatch::TexEnv& env = g_env.tex;
  if (g_tex.live + g_tex.tomb >= g_tex.size * 3 / 4) TexWipe(g_tex);  // rare: rebuilt on demand
  for (uint32_t k = 0; k < g_pendMissCount; ++k) {
    const TexMiss& m = g_pendMiss[k];
    bool fresh = false;
    TexEntry* e = TexInsert(g_tex, m.tex, m.aux, m.type, &fresh);
    if (!e) {
      g_texFull++;
      break;
    }
    if (!fresh && !e->dirty.load(std::memory_order_relaxed)) continue;
    const uint8_t why = TexBuildGuarded(env, *e, &g_census);
    g_texWhy[why < kTwCount ? why : kTwFault]++;
    e->dirty.store(why == kTwOk ? 0 : 1, std::memory_order_relaxed);
    e->lastUse.store(g_pendGen, std::memory_order_relaxed);
    g_texBuilt++;
  }
  for (uint32_t k = 0; k < g_pendStaleCount; ++k) {
    TexEntry& e = *const_cast<TexEntry*>(g_pendStale[k]);
    if (e.slot.load(std::memory_order_relaxed) != kTeLive || !TexSame(e, g_pendStaleId[k])) continue;
    if (!e.dirty.load(std::memory_order_relaxed) && TexFitsGuarded(env, e)) continue;  // rebuilt since (a late job's request)
    const uint8_t why = TexBuildGuarded(env, e, &g_census);
    g_texWhy[why < kTwCount ? why : kTwFault]++;
    e.dirty.store(why == kTwOk ? 0 : 1, std::memory_order_relaxed);
    g_texRefreshed++;
  }
  if (g_pendEvict) TexEvict(g_tex, g_pendGen, kTexEvictAge, 256);
  g_pendMissCount = g_pendStaleCount = 0;
  g_pendEvict = false;
  ReleaseSRWLockExclusive(&g_texLock);
}

void NoteMax(std::atomic<uint64_t>& a, uint64_t v) {
  uint64_t cur = a.load();
  while (v > cur && !a.compare_exchange_weak(cur, v)) {
  }
}
uint64_t NsSince(int64_t t0) { return static_cast<uint64_t>((defrec::Qpc() - t0) * defrec::QpcToUs() * 1000.0); }

bool Active() {
  return g_on.load(std::memory_order_relaxed) && !g_disabled.load(std::memory_order_relaxed) &&
         !g_shutdown.load(std::memory_order_relaxed) && g_state.load(std::memory_order_relaxed) == 1 &&
         !gbbatch::g_on.load(std::memory_order_relaxed) && !shadowbatch::g_verify.load(std::memory_order_relaxed) &&
         !shadowrec::g_chained.load(std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------
// Render thread: pass target
// ---------------------------------------------------------------------------
struct Target {
  ID3D11DepthStencilView* dsv;  // reference
  UINT rtvs, nvp, nsc;
  D3D11_VIEWPORT vp[kVp];
  D3D11_RECT sc[kVp];
  ID3D11Buffer* b7;  // reference
  UINT b7Bytes;
  ID3D11SamplerState* pool[kSampSlots];  // PS s5-s15 (references)
  uint32_t flags, dbg;
  bool rendererOk;
};

bool ReadRenderer(uint32_t* flags, uint32_t* dbg) {
  auto* r = reinterpret_cast<uint8_t*>(shadowbatch::g_rendererObj);
  if (!r) return false;
  __try {
    *flags = *reinterpret_cast<uint32_t*>(r + 0xd4);
    *dbg = *reinterpret_cast<uint32_t*>(r + 0x2120);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

void ReadTarget(ID3D11DeviceContext* c, Target& t) {
  memset(&t, 0, sizeof(t));
  ID3D11RenderTargetView* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
  c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, &t.dsv);
  for (auto*& p : rtv)
    if (p) {
      ++t.rtvs;
      p->Release();
    }
  t.nvp = kVp;
  c->RSGetViewports(&t.nvp, t.vp);
  t.nsc = kVp;
  c->RSGetScissorRects(&t.nsc, t.sc);
  c->VSGetConstantBuffers(kB7, 1, &t.b7);
  if (t.b7) {
    D3D11_BUFFER_DESC d;
    t.b7->GetDesc(&d);
    t.b7Bytes = d.ByteWidth;
  }
  c->PSGetSamplers(kPoolFirst, kSampSlots - kPoolFirst, &t.pool[kPoolFirst]);
  t.rendererOk = ReadRenderer(&t.flags, &t.dbg);
}

void ReleaseTarget(Target& t) {
  SafeRel(t.dsv);
  SafeRel(t.b7);
  ReleasePool(t.pool);
}

// The pass state the next jobs of cascade slot s record against (and our b7,
// once its size is known).
void LearnTarget(int s, const Target& t) {
  Casc& cs = g_casc[s];
  Learned& l = cs.learn;
  if (!t.dsv || t.rtvs || !t.b7 || !t.rendererOk || (t.dbg & kDbgBits)) {
    l.target = false;
    return;
  }
  if (!cs.b7) {
    D3D11_BUFFER_DESC d = {};
    d.ByteWidth = t.b7Bytes;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ID3D11Device* dev = nullptr;
    g_ctx->GetDevice(&dev);
    if (!dev || FAILED(dev->CreateBuffer(&d, nullptr, &cs.b7)) || !cs.b7) {
      SafeRel(dev);
      l.target = false;
      return;
    }
    dev->Release();
    cs.b7Bytes = t.b7Bytes;
  }
  if (l.dsv != t.dsv) {
    SafeRel(l.dsv);
    l.dsv = t.dsv;
    l.dsv->AddRef();
  }
  l.nvp = t.nvp;
  l.nsc = t.nsc;
  memcpy(l.vp, t.vp, sizeof(t.vp));
  memcpy(l.sc, t.sc, sizeof(t.sc));
  l.flags = t.flags;
  for (UINT q = kPoolFirst; q < kSampSlots; ++q)
    if (l.pool[q] != t.pool[q]) {
      SafeRel(l.pool[q]);
      if ((l.pool[q] = t.pool[q])) l.pool[q]->AddRef();
    }
  l.target = true;
}

int CheckTarget(const Casc& cs, const Job& j, const Target& t) {
  if (!t.dsv || t.dsv != j.dsv || t.rtvs || t.nvp != j.nvp || memcmp(t.vp, j.vp, t.nvp * sizeof(D3D11_VIEWPORT)) != 0 ||
      t.nsc != j.nsc || memcmp(t.sc, j.sc, t.nsc * sizeof(D3D11_RECT)) != 0)
    return kPTarget;
  if (!t.rendererOk || t.flags != j.flags || (t.dbg & kDbgBits)) return kPFlags;
  if (!t.b7 || t.b7Bytes != cs.b7Bytes || !cs.b7) return kPB7;
  if (!PoolSame(reinterpret_cast<void* const*>(t.pool), reinterpret_cast<void* const*>(j.pool))) return kPPool;
  return kPExecuted;
}
