// Runtime state, fault containment, the pass state at the front entry
// Part of gb_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Runtime state
// ---------------------------------------------------------------------------
std::atomic<bool> g_on{false};      // [Model] GBufferRecorder, the kill switch, bench mode 29
std::atomic<bool> g_verify{false};  // [Suite] GBufferRecVerify
std::atomic<uint32_t> g_scope{kDefaultScope};
std::atomic<uint32_t> g_waitUs{300};
std::atomic<uint32_t> g_island{kDefaultIsland};
std::atomic<uint32_t> g_stride{0};  // [Suite] GBufferRecVerifyStride (verify only)
std::atomic<uint32_t> g_maxSeg{kDefaultMaxSeg};  // [Model] GBufferRecorderMaxSegments
std::atomic<bool> g_redoOn{true};      // [Model] GBufferRecorderRedo: re-record segments whose textures changed
std::atomic<bool> g_swapAhead{true};   // [Model] GBufferRecorderSwapAhead: do a due mip-set swap at the entry
std::atomic<uint32_t> g_helpers{kThreads - 1};   // [Model] GBufferRecorderHelpers (0-2 per job)
std::atomic<bool> g_cockpit{false};    // [Model] GBufferRecorderCockpit (R24 4; read at install for the pool size)
std::atomic<bool> g_byOrdinal{false};  // [Model] GBufferRecorderByOrdinal: slots by plain ordinal (before R24)
bool g_idMode = false;                 // executions bound by identity (install: not by ordinal and the build matches)
int g_poolSlots = kScopeSlots;         // slots with workers: 4, 8 with the cockpit (install)
// Workers per slot (the primary and its helpers): 3; 2 with the cockpit slots, so that g_poolSlots * g_threads
// fits defrec::Pool::kMaxWorkers (16; a larger request is clamped by the pool and worker indexes past it are
// outside its array: the R24 F1 crash, PumpRedo reading and releasing worker 16 + s).
int g_threads = kThreads;
Binder g_bind;                         // render thread
std::atomic<uint64_t> g_bindChanges{0}, g_idFail{0};
std::atomic<int> g_state{0};        // 0 = not tried (retried), 1 = ready, -1 = unavailable
std::atomic<bool> g_disabled{false};
// Passes that drew at least one segment from a command list (monotonic;
// the status word reads it to tell a working recorder from an idle one).
std::atomic<uint64_t> g_workPasses{0};
std::atomic<bool> g_shutdown{false};
std::atomic<int> g_inside{0};
std::atomic<bool> g_chained{false};
gbpass::WrapFn g_prevWrap = nullptr;
gbcount::OverrideFn g_prevOverride = nullptr;
shadowbatch::RenderObserverFn g_prevObserver = nullptr;
bool g_ownRenderHook = false, g_ownSort = false;
DWORD g_renderTid = 0;
Env g_env;
Tables g_tab;
// Long sessions (render thread): the tables a compaction replaced, freed once
// no job snapshot uses them; when the next compaction is due; totals.
Tables g_tabOld;
shrec::CompactPlan g_plan;
shrec::CompactStats g_lastCompact;
std::atomic<uint64_t> g_compactions{0}, g_oldFreed{0};
TexTable g_tex;
SRWLOCK g_texLock = SRWLOCK_INIT;
shrec::TexIdle g_texIdle;  // R77: the table released at a mission event / while the recorder is inactive
inline void NoteMissionEvent() { g_texIdle.eventGen.fetch_add(1, std::memory_order_acq_rel); }
// REVIEW_R7 #5: the probe back-off table is emptied at a mission event (render entry, next to the R77 texture table's
// release). A new mission reuses DX11Shader addresses; a key of the new mission equal to an old one in shader,
// technique, flags, scope, effect and technique begin would otherwise inherit the old key's wait (up to kBackoffMax
// render entries before its first probe). Only costs probes again; the VS memo stays (keyed by shadow_inst's
// KeyResult, immutable until its unload). True when the table was emptied.
uint32_t g_backoffEventSeen = 0;  // render thread: g_texIdle.eventGen at the last check
inline bool BackoffMissionStep() {
  const uint32_t g = g_texIdle.eventGen.load(std::memory_order_acquire);
  if (g == g_backoffEventSeen) return false;
  g_backoffEventSeen = g;
  if (g_backoff)
    for (size_t i = 0; i < kBackoff; ++i) g_backoff[i] = BackoffEntry();
  g_backoffUsed = 0;
  g_backoffKeys.store(0, std::memory_order_relaxed);
  return true;
}
defrec::Pool g_pool;  // worker s + g_poolSlots * k: slot s's primary (k 0) and helpers (k 1, 2)
inline int Wk(int s, int k) { return s + g_poolSlots * k; }
// Worker k of slot s exists (a slot past the pool's slots has none).
inline bool WkOk(int s, int k) {
  return s >= 0 && s < g_poolSlots && k >= 0 && k < g_threads && Wk(s, k) < g_pool.Workers();
}
inline bool SlotBusy(int s) {
  for (int k = 0; k < g_threads; ++k)
    if (WkOk(s, k) && g_pool.Busy(Wk(s, k))) return true;
  return false;
}
// Drops whatever the slot's workers left (they finish their own lists; the pool's are empty).
inline void DropPoolLists(int s) {
  for (int k = 0; k < g_threads; ++k)
    if (WkOk(s, k))
      if (ID3D11CommandList* l = g_pool.TakeList(Wk(s, k))) l->Release();
}
ID3D11DeviceContext* g_ctx = nullptr;
ID3D11Device* g_dev = nullptr;
uint32_t g_entryGen = 0;
uint32_t g_activeEntryGen = 0;  // g_entryGen at the last render entry of the followed graph seen while Active()
// A pass may arm its slot's next job only in a frame whose render entry the active recorder saw (WrapSlot).
inline bool PassMayArm(bool armed) { return !armed && g_activeEntryGen == g_entryGen; }
int64_t g_entryQpc = 0;
int g_ordinal = 0;       // G-buffer executions since the last render entry (render thread)
void* g_gbRg = nullptr;  // the render graph of the G-buffer executions
bool g_collOk = false;   // the collection descriptors as analysed (install)
QuadSet g_frameQuad;     // the quad views' volumes for this frame (render thread, at its first execution)
uint32_t g_frameQuadGen = 0, g_frameExecs = 0, g_frameCounted = 0, g_quadMissFrames = 0;
bool g_quadFilterOn = true;
std::atomic<uint64_t> g_nonQuad{0};  // executions of other views (not counted, stock)
// Plain ordinals with the quad views known: cockpit executions seen, paired with a cockpit slot by volume, and the
// render entry each cockpit slot last served (one cockpit execution per slot and frame).
std::atomic<uint64_t> g_ckOrdSeen{0}, g_ckOrdPaired{0};
uint32_t g_ckSlotGen[kScopeSlots] = {};
int64_t g_gbRgEntryQpc = 0;  // its last render entry
std::atomic<uint64_t> g_graphChanges{0};
int64_t g_lastPassQpc = 0, g_gbEntryQpc = 0;
std::atomic<uint64_t> g_faults{0}, g_probes{0}, g_probeOdd{0}, g_entries{0}, g_gbExecs{0}, g_ordMax{0};
constexpr uint32_t kEvictAge = 1500;  // render entries an unused texture entry is kept

void Disable(const char* why) {
  if (!g_disabled.exchange(true)) Log("gbuffer recorder: disabled for this session (%s)", why);
}

// ---- Fault containment (R24 crash follow-up) ----
// Every entry point DCS calls (the pass wrap, the loop entries, the item
// override, the render and sort observers) runs our code under SEH: a fault
// in our code latches the recorder off and DCS's work is done stock. Calls
// into DCS from our code raise t_dcs; a fault while it is above the entry's
// level is DCS's own and is left to DCS's handlers (as without us).
thread_local int t_dcs = 0;
thread_local bool t_passRan = false;    // the wrap: DCS's pass function was called
thread_local bool t_itemDrawn = false;  // the override: DCS's draw of the item was called
thread_local bool t_segExecuted = false;  // an exec entry: its lists were executed
std::atomic<uint64_t> g_contained{0};
int GbFilter(unsigned long code, int lvl) {
  if (t_dcs != lvl) return EXCEPTION_CONTINUE_SEARCH;
  switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
    case EXCEPTION_DATATYPE_MISALIGNMENT:
    case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_IN_PAGE_ERROR:
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case EXCEPTION_PRIV_INSTRUCTION:
    // A C++ exception thrown by our own code at this level (std::bad_alloc
    // from a table, string or vector on the render thread) is contained the
    // same way; before, it unwound into DCS's frames and ended the process.
    // DCS's own throws happen above `lvl` and are still left to DCS.
    case 0xE06D7363:  // MSVC C++ exception
      return EXCEPTION_EXECUTE_HANDLER;
    default:
      return EXCEPTION_CONTINUE_SEARCH;
  }
}
void Contained(const char* where, unsigned long code, int lvl) {
  t_dcs = lvl;
  g_contained++;
  char why[96];
  snprintf(why, sizeof(why), "exception 0x%08lx in %s, contained", code, where);
  Disable(why);
}

bool Active() {
  return g_on.load(std::memory_order_relaxed) && !g_disabled.load(std::memory_order_relaxed) &&
         !g_shutdown.load(std::memory_order_relaxed) && g_state.load(std::memory_order_relaxed) == 1 &&
         !gbbatch::g_on.load(std::memory_order_relaxed) && !gbreccount::g_chained.load(std::memory_order_relaxed);
}

// The front and exec entries handed to DCS's loop: objects whose vtable's
// slot 1 runs our code. Only vt[1] is ever called on loop entries [V GC
// 0x89700-0x89713]; the other slots point at a no-op.
struct LoopObj {
  void** vtbl;
  int slot;
  int seg;
};
uint64_t __fastcall FrontVt1(void* self, void* ctx);
uint64_t __fastcall ExecVt1(void* self, void* ctx);
uint64_t __fastcall LoopNop(void*, void*) { return 0; }
void* g_frontVtbl[8];
void* g_execVtbl[8];

struct Learned {
  bool target = false;
  void* rg = nullptr;
  uint32_t idx = 0;
  bool haveVec = false;
  ID3D11RenderTargetView* rtv[kRtv] = {};  // references
  ID3D11DepthStencilView* dsv = nullptr;
  UINT nvp = 0, nsc = 0;
  D3D11_VIEWPORT vp[kVp] = {};
  D3D11_RECT sc[kVp] = {};
  uint32_t flags = 0;
  ID3D11SamplerState* pool[2][kSampSlots] = {};  // VS, PS s5-s15 (references)
  UINT ctxBytes[2][3] = {};  // DCS's b6-b8 sizes (0: none bound)
  // The 12 bytes DCS writes at mat+0x110 in this execution and their inputs.
  bool ratioOk = false;
  void* ratioFb = nullptr;
  int32_t ratioVp[2] = {};
  uint8_t ratio[kRatioLen] = {};
};

struct Stat {
  std::atomic<uint64_t> passes{0}, passReason[kPassReasons] = {}, partial{0}, segs{0}, segReason[kSegReasons] = {};
  std::atomic<uint64_t> items{0}, itemReason[kReasons] = {}, recorded{0}, draws{0}, jobs{0}, jobsUsed{0}, refused{0};
  std::atomic<uint64_t> cbBytes{0}, vt23{0}, segPlanned{0};
  std::atomic<uint64_t> buildNs{0}, recordNs{0}, waitNs{0}, waitMaxNs{0}, frontNs{0}, execNs{0}, executeNs{0},
      restoreNs{0}, maintNs{0};
  std::atomic<uint64_t> tlSamples{0}, early{0}, recWorkers{0}, pieces{0}, helpersQueued{0}, helperItems{0},
      jobItems{0}, preNs{0}, commitNs{0}, recMaxNs{0};
  std::atomic<int64_t> tlPass{0}, tlStart{0}, tlDone{0}, tlPre{0}, tlBuilt{0}, tlRec{0};
  // Late jobs (pass drawn stock, the job finished later): same timeline, read when the slot is re-armed.
  std::atomic<uint64_t> lateSamples{0};
  std::atomic<int64_t> latePass{0}, lateStart{0}, lateBuilt{0}, lateDone{0};
  std::atomic<uint64_t> staleStart{0}, misses{0}, refreshes{0};
  std::atomic<uint64_t> aaClean{0};  // consecutive equal stock vs stock compares
  // Re-recorded segments: planned, executed, not ready at their exec entry, failed; swaps done ahead; plan time.
  std::atomic<uint64_t> redoPlanned{0}, redoExecuted{0}, redoLate{0}, redoFail{0}, swapsAhead{0}, redoNs{0};
  std::atomic<uint64_t> slackJobs{0};  // jobs armed with the slack settings (smaller island, more segments)
  std::atomic<uint64_t> rtReplays{0};  // render-target textures' vt[18] replayed at exec entries
  // Cockpit jobs: render-target textures at exec entries: seen, drawn to since their last mip generation, bound
  // as a target of the pass (R24 3.4).
  std::atomic<uint64_t> rtSeen{0}, rtDrawn{0}, rtBound{0};
  // "Item vector changed": the job read another collection's vector, or the same one changed after its read.
  std::atomic<uint64_t> idOtherVec{0}, idSameVec{0};
  std::atomic<uint64_t> verifyAa{0}, verifyAb{0}, verifyAaBad{0}, verifyAbBad{0}, verifyTexels{0}, verifyBadTexels{0},
      verifySkipped{0}, verifyErrors{0}, verifyStateBad{0}, verifyExecs{0};
  // R129: the same-frame stock control (runs, runs that differed from the first stock run, their differing pixels),
  // stock vs recorded before the control's mask (compares and texels that differ), the texels inside stock's own
  // variation (and those where the recorded run matched neither stock run), unexplained compares in a row (now,
  // highest).
  std::atomic<uint64_t> verifyCtl{0}, verifyCtlBad{0}, verifyCtlPixels{0}, verifyAbRaw{0}, verifyRawTexels{0},
      verifyInStock{0}, verifyNeither{0}, verifyRun{0}, verifyRunMax{0};
  // R133: compares with the second stock control C2 after the recorded run (bracketed), C2 runs that could not be
  // used (other views, a copy failed), texels where B equalled only C2 (a later DCS state), compares with R131's
  // onset signature (C1 equal to A, B different, all of it equal to C2), dumps written.
  std::atomic<uint64_t> verifyBracket{0}, verifyC2Failed{0}, verifyLater{0}, verifyOnset{0}, verifyDumps{0};
};

struct Slot {
  Learned learn;
  CollKey id;  // the execution it is bound to (identity mode)
  Job* job = nullptr;
  bool armed = false;
  uint32_t passGen = 0;
  ID3D11Buffer* ours[2][3] = {};  // DEFAULT copies of DCS's b6-b8 (per stage)
  UINT oursBytes[2][3] = {};
  void** stockList = nullptr;     // [front, the vector's items] for passes without a job
  LoopObj front = {};
  LoopObj exec[kMaxSegments] = {};
  int64_t lateEntry = 0, latePassQpc = 0;  // the render entry and pass time of a late job (0: none)
  int64_t boundQpc = 0, lastPassQpc = 0;    // identity self-check: when bound, its last pass
  // Its execution's collection as last seen at the pass (model, volume, vrank): jobs start on this frame's
  // collection with them (R24 13). vol null: not known (raw index).
  const void* lvol = nullptr;
  uint16_t lsm = 0, lvrank = 0;
  double workUs = -1;  // the slot's jobs' worker time (stage A on every thread, commit, recording), smoothed
  double slackMs = -1;  // the slot's jobs in time: pass minus done, smoothed
  Stat st;
};
Slot g_slot[kSlots];

// Keys are learnt per execution: its identity, or its collection index.
// Keys are learnt per execution: its identity, else its view's collection
// (model, ClippingVolume, vrank) once seen, else the collection index. The
// index alone moves when other views add collections (F-4 scene): the jobs
// were armed with the previous frame's index and the probes ran under this
// frame's, so a key probed under one never served the other and probing
// stalled with thousands of items "key not probed yet" (R24 14).
inline uint32_t VolScope(uint16_t sm, const void* vol, uint16_t vrank) {
  const uint64_t v = reinterpret_cast<uintptr_t>(vol);
  return static_cast<uint32_t>(Mix(v * 0x9E3779B97F4A7C15ull ^ (static_cast<uint64_t>(sm) << 48) ^
                                   (static_cast<uint64_t>(vrank) << 32))) | 0x80000000u;
}
inline uint32_t KeyScopeFor(bool idMode, const CollKey& id, const void* lvol, uint16_t lsm, uint16_t lvrank,
                            uint32_t idx) {
  if (idMode) return CollHash(id);
  if (lvol) return VolScope(lsm, lvol, lvrank);
  return idx;
}
inline uint32_t KeyScopeOf(int s) {
  const Slot& sl = g_slot[s];
  return KeyScopeFor(g_idMode, sl.id, sl.lvol, sl.lsm, sl.lvrank, sl.learn.idx);
}
// The scope ordinal a slot serves (a cockpit slot: its view's slot's), and its log name.
inline int SlotOrdinal(int s) { return OrdinalOfSlot(g_scope.load(), s % kScopeSlots); }
inline void SlotName(int s, char* out, size_t n) {
  snprintf(out, n, "execution #%d%s", SlotOrdinal(s), s >= kScopeSlots ? " cockpit" : "");
}

// Helpers per job from the slot's measured work: a helper costs a wake-up and
// a share of the stage A chunks, worth it only for long jobs [I].
constexpr double kOneHelperUs = 1000.0, kTwoHelpersUs = 2500.0;
inline uint32_t HelpersFor(double workUs, uint32_t cap) {
  if (workUs < 0) return cap;  // not measured yet
  const uint32_t want = workUs < kOneHelperUs ? 0u : workUs < kTwoHelpersUs ? 1u : 2u;
  return want < cap ? want : cap;
}
inline double JobWorkUs(const Job& j) {
  double rec = 0;
  for (int r = 0; r < kThreads; ++r) rec += j.recUs[r];
  return j.preUs * (1 + j.helpers) + j.commitUs + rec;
}
inline void NoteWork(Slot& sl, double us) { sl.workUs = sl.workUs < 0 ? us : 0.5 * (sl.workUs + us); }
// A slot whose jobs finish this long before their pass records more of it:
// up to 16 segments and islands of 12 draws (one more exec entry costs about
// 16 us on the render thread; 12 stock draws more) [M live yaw profile].
constexpr double kSlackMs = 2.0;
constexpr uint32_t kSlackIsland = 12;
inline void NoteSlack(Slot& sl, double ms) { sl.slackMs = sl.slackMs < 0 ? ms : 0.5 * (sl.slackMs + ms); }
std::atomic<Job*> g_jobPub[kSlots];  // the slots' jobs for the sort observer (published once allocated)

// R73 (shadow_rec.h R61 for the cascades): the frame-heap generation when
// Scene's sort last finished one of the G-buffer graph's collections (any of
// them; 0: never). A render-entry start needs it current (EntryVectorFresh):
// the scene was parsed and sorted since the last heap reset.
//   Live R73 (qvbench_fg_sea_wind): 16-24 G-buffer collection sorts per frame
// in flight, 0 in the F10 map (the G-buffer passes still run there, 8 per
// frame, on vectors no sort rebuilt: the R61 structure). A per-collection
// record (R61's rule for the cascades) also refused non-empty collections
// that DCS refills without that sort in flight (F2 view changes: up to 40%
// of a 10-s block's passes), so the G-buffer rule is graph-wide.
std::atomic<uint64_t> g_graphSortGen{0};
std::atomic<void*> g_sortRg{nullptr};  // g_gbRg for the pool threads (LearnVector)
constexpr uint32_t kSortColls = 4096;  // collections of the graph's array the sort observer recognises
std::atomic<uint64_t> g_unsortedStarts{0};  // render-entry starts skipped: no sort since the last heap reset
std::atomic<uint64_t> g_entryStarts{0};     // render-entry starts made (the gate passed)
std::atomic<uint64_t> g_unsortedEmpty{0};   // of those, on an empty vector with no sort since the last reset
std::atomic<uint64_t> g_sortsNoted{0};      // Scene's sorts of the G-buffer graph's collections (NoteSorted)

// An empty collection vector (begin == end, or no storage): it names no renderable. A fault reading the header
// (the graph's own array) counts as not empty: the gate then skips the start.
bool VectorEmptyGuarded(void** vec) {
  __try {
    return vec[0] == vec[1];
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// Notes a finished sort of `out` when it is one of the G-buffer graph's collections (pool thread).
void NoteSorted(void** out) {
  void* rg = g_sortRg.load(std::memory_order_acquire);
  uint8_t* base = rg ? shrec::ArrayBaseGuarded(rg) : nullptr;
  if (!base) return;
  const intptr_t d = reinterpret_cast<uint8_t*>(out) - base;
  if (d < 0 || d % 24 || d / 24 >= static_cast<intptr_t>(kSortColls)) return;
  g_graphSortGen.store(g_frameHeapGen.load(std::memory_order_acquire), std::memory_order_release);
  g_sortsNoted.fetch_add(1, std::memory_order_relaxed);
}

void OnSorted(void** out);
// The sort observer is ours and the sort call sites are patched: Scene's sorts are recorded.
inline bool SortRecorded() {
  return shrec::g_sortPatched && shrec::g_sortObserver2.load(std::memory_order_relaxed) == &OnSorted;
}

// R73: a render-entry start may read the collections' vectors: Scene's sort
// finished one of the G-buffer graph's collections since the last frame-heap
// reset. Always true without the sort hook (no record: the old behaviour).
// In normal frames the sorts run after the frame's resets and before render
// entry; when DCS renders the G-buffer graph without parsing the scene again
// (the F10 map), the vectors are an earlier frame's and may name recycled
// memory (the R55 / R60 shadow faults in F10).
inline bool EntryVectorFreshAt(bool recorded, uint64_t sortGen, uint64_t heapGen) {
  return !recorded || sortGen == heapGen;
}
bool EntryVectorFresh() {
  return EntryVectorFreshAt(SortRecorded(), g_graphSortGen.load(std::memory_order_acquire),
                            g_frameHeapGen.load(std::memory_order_acquire));
}

void NoteMax(std::atomic<uint64_t>& a, uint64_t v) {
  uint64_t cur = a.load();
  while (v > cur && !a.compare_exchange_weak(cur, v)) {
  }
}
uint64_t NsSince(int64_t t0) { return static_cast<uint64_t>((defrec::Qpc() - t0) * defrec::QpcToUs() * 1000.0); }
int64_t QpcNs(int64_t a, int64_t b) { return a && b ? static_cast<int64_t>((b - a) * defrec::QpcToUs() * 1000.0) : 0; }

// ---------------------------------------------------------------------------
// Render thread: the pass state at the front entry
// ---------------------------------------------------------------------------
struct Target {
  ID3D11RenderTargetView* rtv[kRtv];  // references
  ID3D11DepthStencilView* dsv;
  UINT nvp, nsc;
  D3D11_VIEWPORT vp[kVp];
  D3D11_RECT sc[kVp];
  ID3D11Buffer* ctx[2][3];  // references
  UINT ctxBytes[2][3];
  ID3D11SamplerState* pool[2][kSampSlots];  // VS, PS s5-s15 (references)
  uint32_t flags, dbg;
  bool rendererOk;
  void* fb;
  int32_t vpd[2];
  bool ratioIn;
};

bool ReadRendererRaw(Target& t) {
  auto* r = reinterpret_cast<uint8_t*>(shadowbatch::g_rendererObj);
  if (!r) return false;
  __try {
    t.flags = *reinterpret_cast<uint32_t*>(r + 0xd4);
    t.dbg = *reinterpret_cast<uint32_t*>(r + 0x2120);
    t.rendererOk = true;
    t.fb = gbbatch::FbNow();
    gbbatch::VpNow(t.vpd);
    t.ratioIn = true;
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

void ReadTarget(ID3D11DeviceContext* c, Target& t) {
  memset(&t, 0, sizeof(t));
  c->OMGetRenderTargets(kRtv, t.rtv, &t.dsv);
  t.nvp = kVp;
  c->RSGetViewports(&t.nvp, t.vp);
  t.nsc = kVp;
  c->RSGetScissorRects(&t.nsc, t.sc);
  c->VSGetConstantBuffers(kCtx0, 3, t.ctx[0]);
  c->PSGetConstantBuffers(kCtx0, 3, t.ctx[1]);
  c->VSGetSamplers(kPoolFirst, kSampSlots - kPoolFirst, &t.pool[0][kPoolFirst]);
  c->PSGetSamplers(kPoolFirst, kSampSlots - kPoolFirst, &t.pool[1][kPoolFirst]);
  for (int s = 0; s < 2; ++s)
    for (int k = 0; k < 3; ++k)
      if (t.ctx[s][k]) {
        D3D11_BUFFER_DESC d;
        t.ctx[s][k]->GetDesc(&d);
        t.ctxBytes[s][k] = d.ByteWidth;
      }
  ReadRendererRaw(t);
}

void ReleaseTarget(Target& t) {
  for (auto*& p : t.rtv) SafeRel(p);
  SafeRel(t.dsv);
  for (auto& row : t.ctx)
    for (auto*& p : row) SafeRel(p);
  for (auto& row : t.pool)
    for (auto*& p : row) SafeRel(p);
}

// The pass state the next jobs of slot s record against (render thread).
void LearnTarget(int s, const Target& t) {
  Slot& sl = g_slot[s];
  Learned& l = sl.learn;
  bool anyRt = false;
  for (auto* p : t.rtv) anyRt |= p != nullptr;
  if (!t.dsv || !anyRt || !t.rendererOk || (t.dbg & kDbgBits)) {
    l.target = false;
    return;
  }
  for (int st = 0; st < 2; ++st)
    for (int k = 0; k < 3; ++k) {
      const UINT bytes = t.ctxBytes[st][k];
      l.ctxBytes[st][k] = bytes;
      if (!bytes || sl.oursBytes[st][k] == bytes) continue;
      SafeRel(sl.ours[st][k]);
      sl.oursBytes[st][k] = 0;
      D3D11_BUFFER_DESC d = {};
      d.ByteWidth = bytes;
      d.Usage = D3D11_USAGE_DEFAULT;
      d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      if (!g_dev || FAILED(g_dev->CreateBuffer(&d, nullptr, &sl.ours[st][k])) || !sl.ours[st][k]) {
        l.target = false;
        return;
      }
      sl.oursBytes[st][k] = bytes;
    }
  for (int k = 0; k < static_cast<int>(kRtv); ++k)
    if (l.rtv[k] != t.rtv[k]) {
      SafeRel(l.rtv[k]);
      if ((l.rtv[k] = t.rtv[k])) l.rtv[k]->AddRef();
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
  for (int st = 0; st < 2; ++st)
    for (UINT q = kPoolFirst; q < kSampSlots; ++q)
      if (l.pool[st][q] != t.pool[st][q]) {
        SafeRel(l.pool[st][q]);
        if ((l.pool[st][q] = t.pool[st][q])) l.pool[st][q]->AddRef();
      }
  l.target = true;
}

int CheckFront(const Slot& sl, const Job& j, const Target& t) {
  if (t.dsv != j.dsv || memcmp(t.rtv, j.rtv, sizeof(t.rtv)) != 0 || t.nvp != j.nvp ||
      memcmp(t.vp, j.vp, t.nvp * sizeof(D3D11_VIEWPORT)) != 0 || t.nsc != j.nsc ||
      memcmp(t.sc, j.sc, t.nsc * sizeof(D3D11_RECT)) != 0)
    return kPTarget;
  if (!t.rendererOk || t.flags != j.flags || (t.dbg & kDbgBits)) return kPFlags;
  for (int s = 0; s < 2; ++s)
    for (int k = 0; k < 3; ++k) {
      const bool have = t.ctx[s][k] != nullptr;
      if (have != (j.ctxBuf[s][k] != nullptr)) return kPCtx;
      if (have && (t.ctxBytes[s][k] != sl.oursBytes[s][k] || j.ctxBuf[s][k] != sl.ours[s][k])) return kPCtx;
    }
  if (!t.ratioIn || t.fb != j.ratioFb || t.vpd[0] != j.ratioVp[0] || t.vpd[1] != j.ratioVp[1]) return kPRatio;
  for (int st = 0; st < 2; ++st)
    if (!PoolSame(reinterpret_cast<void* const*>(t.pool[st]), reinterpret_cast<void* const*>(j.pool[st])))
      return kPPool;
  return kPExecuted;
}
