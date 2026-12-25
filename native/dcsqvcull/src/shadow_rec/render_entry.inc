// RenderGraph::render entry; the early start at Scene's sort
// Part of shadow_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Render thread: RenderGraph::render entry (the vectors are final)
// ---------------------------------------------------------------------------
size_t VectorCountGuarded(void* rg, void* renderables) {
  __try {
    return shadowbatch::VectorCountRaw(static_cast<uint8_t*>(rg), renderables);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}

// The timeline of the cascade's last late job, from the render entry it
// served (workers idle).
void NoteLate(Casc& cs, const Job& j) {
  if (!cs.lateEntry) return;
  const int64_t e = cs.lateEntry;
  cs.lateEntry = 0;
  if (!j.tStart) return;
  int64_t done = j.tDone;
  if (HelpersDone(j) > done) done = HelpersDone(j);
  if (done < j.tStart) return;  // aborted before it finished
  Stat& st = cs.st;
  st.lateSamples++;
  st.latePass += QpcNs(e, cs.latePassQpc);
  st.lateStart += QpcNs(e, j.tStart);
  st.lateCommit += QpcNs(e, j.tCommit >= j.tStart ? j.tCommit : done);
  st.lateStageA += QpcNs(e, j.tStageA >= j.tStart ? j.tStageA : done);
  st.lateDone += QpcNs(e, done);
  st.lateP1 += QpcNs(e, j.tP1 >= j.tStart ? j.tP1 : done);
  if (j.snapped && j.needGo && j.tSnap >= j.tStart) {
    st.lateSnapSamples++;
    st.lateSnap += QpcNs(e, j.tSnap);
  }
}

// Arms slot s's job for its next render entry (render thread, workers idle):
// every input but the vector, which the starter gives (StartJob). The
// primary and its helpers (HelpersFor: the last job's caster count, one more
// after a late or tight job) are queued now and wait for the start.
bool Arm(int s) {
  Casc& cs = g_casc[s];
  Job& j = *cs.job;
  const Learned& l = cs.learn;
  if (cs.armed || !l.cascade || !l.target || !l.dsv || !cs.b7) return cs.armed;
  if (SlotBusy(s)) {
    cs.st.refused++;  // a late job of an earlier frame still runs
    return false;
  }
  NoteLate(cs, j);
  if (cs.lateMaint && j.resolved) QueueMaint(j);  // a late job's misses (its workers are idle now)
  cs.lateMaint = false;
  SafeRel(g_pool.At(s).list);  // a result nobody took (Submit drops it too)
  ReleaseSnapshot(j);
  SafeRel(j.dsv);
  ReleasePool(j.pool);
  for (UINT q = kPoolFirst; q < kSampSlots; ++q)
    if ((j.pool[q] = l.pool[q])) j.pool[q]->AddRef();
  j.vec = nullptr;
  j.flags = l.flags;
  j.scope = g_scope.load();
  j.dsv = l.dsv;
  j.dsv->AddRef();
  j.nvp = l.nvp;
  j.nsc = l.nsc;
  memcpy(j.vp, l.vp, sizeof(j.vp));
  memcpy(j.sc, l.sc, sizeof(j.sc));
  j.b7 = cs.b7;
  j.execObj = &g_execObj[s];
  j.env = &g_env;
  j.tabSnap = g_tab;  // the arrays this job reads, whatever a compaction does meanwhile
  j.tab = &j.tabSnap;
  j.tex = g_tex.e ? &g_tex : nullptr;
  j.texLock = &g_texLock;
  j.useGen = g_entryGen;
  for (int t = 0; t < kThreads; ++t) {
    j.offBuf[t] = g_offBuf[Wk(s, t)];
    j.offSrv[t] = g_offSrv[Wk(s, t)];
  }
  j.instancing = g_instancing.load();
  j.splitAllowed = (g_split.load() >> s) & 1;
  j.minSplit = 2;  // split cascades always share their groups
  const uint32_t helpers = j.splitAllowed ? HelpersFor(j.n, cs.boost > 0, g_helpers.load()) : 0;
  if (cs.boost) --cs.boost;
  j.result = kBuildNone;
  j.snapped = false;
  j.needGo = false;
  j.startedEarly = false;
  j.entryGen = 0;
  j.tStart = j.tCommit = j.tStageA = j.tSnap = j.tDone = j.tP1 = 0;
  j.armRg = l.rg;
  j.armIdx = l.idx;
  j.stageA.store(0, std::memory_order_relaxed);
  j.goState.store(kGoWait, std::memory_order_relaxed);
  j.recPhase.store(kRpWait, std::memory_order_relaxed);
  j.joined.store(0, std::memory_order_relaxed);
  ResetEvents(j);
  j.preState.store(kGoWait, std::memory_order_relaxed);
  j.snapBell = &g_snapBell;
  j.slotBit = 1u << s;
  ClearRequests(j);
  j.phase.store(kJobEmpty, std::memory_order_relaxed);
  j.startState.store(kStartArmed, std::memory_order_release);  // the sort hook may start it from here on
  // Helpers first (they wait for stage A to open); one that cannot be queued ends the count.
  j.helpers = 0;
  for (uint32_t t = 1; t <= helpers; ++t) {
    if (!g_pool.Submit(Wk(s, static_cast<int>(t)), kHelperMain[t], &j, nullptr)) break;
    j.helpers = t;
  }
  if (!g_pool.Submit(s, &JobMain, &j, nullptr)) {
    int st = kStartArmed;
    if (!j.startState.compare_exchange_strong(st, kStartIdle)) j.startState.store(kStartIdle);
    ReleaseHelpers(j);  // queued helpers end at once
    cs.st.refused++;
    return false;
  }
  cs.armed = true;
  cs.st.jobs++;
  return true;
}

// An armed job whose render entry passed without its pass (render thread):
// released once its workers are idle. False while they still run.
bool DropStale(int s) {
  Casc& cs = g_casc[s];
  Job& j = *cs.job;
  if (SlotBusy(s)) {
    if (j.startState.load() == kStartRun && !j.snapped && j.stageA.load()) {  // waiting for a snapshot: release it
      j.goState.store(kGoAbort, std::memory_order_release);
      defrec::Signal(j.go, j.goMark);
    }
    const int64_t t0 = defrec::Qpc();
    while (SlotBusy(s) && (defrec::Qpc() - t0) * defrec::QpcToUs() < 200.0) _mm_pause();
    if (SlotBusy(s)) return false;
  }
  DropLists(s);
  ReleaseSnapshot(j);
  cs.armed = false;
  return true;
}

// Worker priority ([Model] ShadowRecorderPriority), applied when it changes.
void ApplyPriority() {
  const int p = g_priority.load();
  if (p == g_priorityApplied || g_state.load() != 1) return;
  for (int w = 0; w < g_pool.Workers(); ++w)
    if (HANDLE t = g_pool.At(w).thread) SetThreadPriority(t, p);
  g_priorityApplied = p;
}

// The replaced tables are in use while a job armed with them is armed or
// its workers run (render thread).
bool OldTablesInUse() {
  for (int s = 0; s < kSlots; ++s) {
    const Casc& cs = g_casc[s];
    if (cs.job && SharesArrays(cs.job->tabSnap, g_tabOld) && (cs.armed || SlotBusy(s))) return true;
  }
  return false;
}

// Long sessions (render thread, render entry, before this entry's jobs are
// armed): frees the replaced tables once unused, then compacts when due
// (CompactDue): the entries worth keeping are copied into new tables, which
// every job armed from now on reads. Never two old sets: a compaction waits
// until the last one's tables are freed.
void MaintainTables() {
  if (g_tabOld.keys || g_tabOld.meshes) {
    if (OldTablesInUse()) return;
    FreeTables(g_tabOld);
    g_oldFreed++;
  }
  if (!g_tab.keys || !g_tab.meshes ||
      !CompactDue(g_plan, g_tab.keysUsed, g_tab.meshesUsed, 0, g_tableFull.load(), g_entryGen))
    return;
  const int64_t t0 = defrec::Qpc();
  Tables nt;
  if (!AllocTables(nt)) {
    FreeTables(nt);
    CompactDone(g_plan, g_tab.keysUsed, kKeyTable, g_tab.meshesUsed, g_tableFull.load(), g_entryGen);
    return;
  }
  CompactStats cs;
  CompactInto(g_tab, nt, g_entryGen, kEvictAge, cs);
  g_tabOld = g_tab;
  g_tab = nt;
  cs.ms = (defrec::Qpc() - t0) * defrec::QpcToUs() / 1000.0;
  g_lastCompact = cs;
  CompactDone(g_plan, g_tab.keysUsed, kKeyTable, g_tab.meshesUsed, g_tableFull.load(), g_entryGen);
  Log("shadow recorder: tables compacted (#%llu, render entry %u): %s",
      static_cast<unsigned long long>(++g_compactions), g_entryGen, CompactText(cs).c_str());
}

bool EntryVectorFresh(const Casc& cs);

void OnRender(void* rg, void* renderables) {
  if (!g_renderTid || GetCurrentThreadId() != g_renderTid) return;
  g_inside.fetch_add(1);
  g_entryQpc = defrec::Qpc();
  g_topCount = 0;
  ++g_entryGen;
  ApplyPriority();
  const bool active = Active();
  if (TexIdleStep(g_tex, g_texLock, g_texIdle, active)) DropRequests();  // R77: they named the old table
  if (active) TryMaintain();  // the texture table, before this entry's jobs take its lock
  if (active) MaintainTables();  // the key and mesh tables (long sessions)
  const uint32_t scope = g_scope.load();
  // A job started before the last cascade pass of the previous entry (or
  // before that entry) was started for an earlier frame (e.g. while the
  // recorder was off): its classification is not this frame's.
  const int64_t prevEntry = g_lastPassQpc > g_cascEntryQpc ? g_lastPassQpc : g_cascEntryQpc;
  for (const Casc& cs : g_casc)
    if (cs.learn.cascade && rg == cs.learn.rg) g_cascEntryQpc = g_entryQpc;
  size_t count = SIZE_MAX;
  for (int s = 0; s < kSlots; ++s) {
    Casc& cs = g_casc[s];
    if (!active || !InScope(scope, s) || !cs.job || !cs.learn.cascade || rg != cs.learn.rg) continue;
    Job& j = *cs.job;
    const int st = j.startState.load();
    const bool oldStart = st == kStartRun && !j.entryGen && (!prevEntry || j.tStart < prevEntry);
    if (oldStart) cs.st.staleStart++;
    // Armed for an earlier entry whose pass did not run, started for an
    // earlier frame, or never started (start wait expired): dropped.
    if (cs.armed && (j.entryGen || oldStart || st == kStartAbort) && !DropStale(s)) {
      cs.st.refused++;
      continue;
    }
    if (!cs.armed && !Arm(s)) continue;
    if (count == SIZE_MAX) count = VectorCountGuarded(rg, renderables);
    if (cs.learn.idx >= count) continue;
    // R61: not started by the sort hook and its vector not sorted since the
    // last frame-heap reset (the F10 map: the cascades' collections are not
    // rebuilt while the heap is recycled under their old pointers): the
    // vector names recycled memory. Not started; the pass is drawn stock.
    if (j.startState.load(std::memory_order_acquire) == kStartArmed && !EntryVectorFresh(cs)) {
      CountUnsortedSkip(reinterpret_cast<void**>(static_cast<uint8_t*>(renderables) + cs.learn.idx * 24));
      continue;
    }
    // The latest start: the vector is final now (the sort hook may have started it already).
    StartJob(j, reinterpret_cast<void**>(static_cast<uint8_t*>(renderables) + cs.learn.idx * 24), false);
    j.entryGen = g_entryGen;
    SnapshotIfReady(s, false);  // classified already when started early: the snapshot before any pass
  }
  g_inside.fetch_sub(1);
}

// ---------------------------------------------------------------------------
// Early start: Scene's per-collection sort (vectors final before render entry)
// ---------------------------------------------------------------------------
// Scene sortAndBatchRenderables pushes chunks to the frame's task queue that
// run 0x25bf0(scene, CollectionInfo*, &outVector, x) per collection, which
// rewrites that collection's caster vector in place [V Scene 0xfd40..0xff98,
// 0x171e0..0x1723d, sync path 0x259fa; shadow_batch.h "Planner threads"]. The
// chunks run on the pool during EndParse and BeginFrame and are joined at
// Visualizer 0x1707b6, before RenderGraph::render. When 0x25bf0 returns for a
// cascade's collection, its vector is final: nothing writes it again before
// the pass [V shadow_batch.h notes; the pass's identity check (memcmp of
// every pointer) guards it anyway]. The parse has written the items and
// materials before the sort [V R6 order]; page GPU buffers and views are
// created at EndParse once per page and kept (a page read before its creation
// is residual; the page check at the pass compares every view) [I]. The
// three call sites (`call rel32`, return value unused) are pointed at a stub
// that jumps to SortHook, which calls 0x25bf0 and then starts the armed job
// whose vector this is. Written with every other thread suspended, restored
// at unload. Update-robust (wave 1, S4): found by content on any build
// (resolve/manifest_gen.h kLeverShadowRecSort): the sort function has an
// identical twin, so it is the call target inside its unique caller, verified
// by its whole masked hash; the three sites by their 21-byte patterns (call
// target = that function) inside their callers, each caller verified by its
// masked hash, at the offset the analysis found. Written only through their
// grants. kSortRva / kSortSites are the analysed build's (the offline
// fixture's shape and the tests' oracles), never patched by RVA.
constexpr uint32_t kSortRva = 0x25bf0;
constexpr uint8_t kSortFnBytes[21] = {0x48, 0x89, 0x6c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48,
                                      0x89, 0x7c, 0x24, 0x20, 0x41, 0x56, 0x48, 0x83, 0xec, 0x30};
struct SortSite {
  uint32_t rva;
  uint8_t before[8], after[8];
};
const SortSite kSortSites[3] = {
    {0xff87, {0x4c, 0x8b, 0x4e, 0x10, 0x48, 0x8b, 0x4f, 0x18}, {0xff, 0xc3, 0x8b, 0x46, 0x08, 0x03, 0x46, 0x04}},
    {0x1722c, {0x48, 0x03, 0x51, 0x20, 0x48, 0x8b, 0x49, 0x18}, {0x48, 0x8b, 0x47, 0x08, 0xff, 0xc3, 0x8b, 0x48}},
    {0x259fa, {0xc3, 0x49, 0x8d, 0x4f, 0xf8, 0x49, 0x8b, 0xd6}, {0x48, 0x83, 0xc3, 0x18, 0x49, 0x81, 0xc6, 0xd8}}};
using SortFn = uint64_t(__fastcall*)(void* scene, void* ci, void** out, void* x);
SortFn g_sortOrig = nullptr;
uint8_t* g_sortBase = nullptr;
uint8_t* g_sortStub = nullptr;
bool g_sortPatched = false;
std::atomic<int> g_sortInside{0};
std::atomic<uint64_t> g_sortCalls{0}, g_sortStarts{0};
// Optional observer after each sort call returned (gb_rec_count.h, measurement
// only: when a G-buffer collection's vector is final); nullptr when unused.
using SortObserverFn = void (*)(void** out);
std::atomic<SortObserverFn> g_sortObserver{nullptr};
// The G-buffer recorder's job starts (gb_rec.h), same call point; nullptr when unused.
std::atomic<SortObserverFn> g_sortObserver2{nullptr};
// Set while gb_rec_count.h's phase owns the sort call sites (it patched them
// itself): Install waits (retried every second) so the two never patch at once.
std::atomic<bool> g_sortBorrowed{false};

uint8_t* ArrayBaseGuarded(void* rg) {
  __try {
    return *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(rg) + 0xa18);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return nullptr;
  }
}

// A collection's vector is final (pool thread): start the armed job watching it.
void OnSorted(void** out) {
  if (!g_on.load(std::memory_order_relaxed) || g_disabled.load(std::memory_order_relaxed)) return;  // off: no starts
  for (int s = 0; s < kSlots; ++s) {
    Job* j = g_casc[s].job;
    // R61: every sort of the cascade's vector is noted (armed or not), for the render-entry start's check.
    if (!j || !j->armRg) continue;
    uint8_t* base = ArrayBaseGuarded(j->armRg);
    if (!base || reinterpret_cast<uint8_t*>(out) != base + static_cast<size_t>(j->armIdx) * 24) continue;
    g_casc[s].sortGen.store(g_frameHeapGen.load(std::memory_order_acquire), std::memory_order_release);
    if (j->startState.load(std::memory_order_acquire) == kStartArmed && StartJob(*j, out, true)) g_sortStarts++;
  }
}

// R61: a render-entry start may read the cascade's vector: Scene's sort
// finished it since the last frame-heap reset (always true without the sort
// hook: no record, the old behaviour). In normal frames the sort runs after
// the frame's resets and before render entry; in the F10 map the heap is
// reset many times per frame while the cascades' vectors keep the pointers
// of the last world frame (the R55 / R60 faults in PreOne).
bool EntryVectorFresh(const Casc& cs) {
  return !g_sortPatched ||
         cs.sortGen.load(std::memory_order_acquire) == g_frameHeapGen.load(std::memory_order_acquire);
}

uint64_t __fastcall SortHook(void* scene, void* ci, void** out, void* x) {
  g_sortInside.fetch_add(1);  // counted across the original too: it returns here
  const uint64_t r = g_sortOrig(scene, ci, out, x);
  g_sortCalls++;
  if (!g_shutdown.load(std::memory_order_relaxed)) OnSorted(out);
  if (SortObserverFn ob = g_sortObserver.load(std::memory_order_relaxed)) ob(out);
  if (SortObserverFn ob = g_sortObserver2.load(std::memory_order_relaxed)) ob(out);
  g_sortInside.fetch_sub(1);
  return r;
}

// The analysed shape at the analysed RVAs (the offline fixture of
// shadow_rec_test.h); production resolves by content (ResolveSortIn).
const char* CheckSortSites(uint8_t* base) {
  uint8_t fn[sizeof(kSortFnBytes)];
  if (!allocslab::ReadBytes(base + kSortRva, fn, sizeof(fn)) || memcmp(fn, kSortFnBytes, sizeof(fn)) != 0)
    return "Scene sortAndBatchSingleCollection differs from the analysed build";
  for (const SortSite& s : kSortSites) {
    uint8_t b[21];
    if (!allocslab::ReadBytes(base + s.rva - 8, b, sizeof(b)) || memcmp(b, s.before, 8) != 0 ||
        memcmp(b + 13, s.after, 8) != 0 || b[8] != 0xE8)
      return "a Scene sort call site differs from the analysed build";
    int32_t rel;
    memcpy(&rel, b + 9, 4);
    if (base + s.rva + 5 + rel != base + kSortRva) return "a Scene sort call site calls something else";
  }
  return nullptr;
}

// Rewrites `n` 5-byte `call rel32` sites at once with every other thread
// suspended, retrying while one stands inside a site (split_filter.h's way).
// R90: qvpatch::WriteSuspended (patch_threads.h; [General] PatchMode).
bool WriteCallSitesSuspended(uint8_t* const* sites, const uint8_t (*want)[5], int n) {
  qvpatch::Site s[8];
  if (n > 8) return false;
  for (int i = 0; i < n; ++i) s[i] = {sites[i], want[i], 5};
  return qvpatch::WriteSuspended(s, n, 50);
}

// The `call rel32` bytes of a site to `target`.
void CallBytes(const uint8_t* site, const void* target, uint8_t out[5]) {
  const int32_t rel = static_cast<int32_t>(static_cast<const uint8_t*>(target) - (site + 5));
  out[0] = 0xE8;
  memcpy(out + 1, &rel, 4);
}

// The sort function and its three call sites in Scene image `scene`, each
// site with the grant it is written through.
struct SortResolved {
  uint32_t fn = 0;
  uint32_t sites[3] = {};
  resolve::Grant grant[3];
};
SortResolved g_sortRes;
std::string g_sortWhy;

// Through Engine `e` (production: the payload's; tests: a private one).
// nullptr: `out` filled; else why not.
const char* ResolveSortIn(resolve::Engine& e, const uint8_t* scene, SortResolved* out) {
  namespace rg = resolve::gen;
  e.ResolveModule(rg::kScene, scene);
  const resolve::Engine::Decision d = e.Lever(rg::kLeverShadowRecSort);
  if (!d.ready) {
    g_sortWhy = d.line;
    return g_sortWhy.c_str();
  }
  SortResolved r;
  r.fn = e.Dep(rg::SC_sort).rva;
  const resolve::Outcome& s1 = e.Dep(rg::SC_sortSite1);
  if (s1.count != 1) return "Scene's second sort call site is not unique";
  // Its caller has a twin by its bytes (found module-wide, call target = the sort): the function holding it must
  // have the caller's signature.
  const resolve::pe::Fn* c1 = e.Run(rg::kScene).idx.Containing(s1.rva);
  const char* why = nullptr;
  if (!c1 || !resolve::pe::VerifyFunction(scene, e.Run(rg::kScene).idx, c1->begin, rg::kSig_SC_sortCaller1, &why))
    return "Scene's second sort caller differs from the analysed build";
  const uint32_t callers[3] = {e.Dep(rg::SC_sortCaller0).rva, c1->begin, e.Dep(rg::SC_sortCaller2).rva};
  const uint16_t siteDep[3] = {rg::SC_sortSite0, rg::SC_sortSite1, rg::SC_sortSite2};
  for (int i = 0; i < 3; ++i) {
    r.sites[i] = e.Dep(siteDep[i]).rva;
    if (r.sites[i] - callers[i] != rg::kSortSiteInCaller[i]) return "a Scene sort call site is not where its caller has it";
  }
  r.grant[0] = e.GrantFor(rg::SC_sortCaller0, r.sites[0] - callers[0], 5);
  r.grant[1] = e.GrantFor(rg::SC_sortSite1, 0, 5);
  r.grant[2] = e.GrantFor(rg::SC_sortCaller2, r.sites[2] - callers[2], 5);
  for (const resolve::Grant& g : r.grant)
    if (!g.ok()) return "no grant for a Scene sort call site";
  *out = r;
  return nullptr;
}

bool PatchSortSites(bool on) {
  if (g_sortPatched == on || !g_sortBase || !g_sortStub) return g_sortPatched == on;
  uint8_t* sites[3];
  uint8_t want[3][5];
  for (int i = 0; i < 3; ++i) {
    sites[i] = g_sortBase + g_sortRes.sites[i];
    // Update-robust: only through the site's grant (inside its verified caller).
    if (!g_sortRes.grant[i].Covers(sites[i], 5) || !resolve::ledger::Check(sites[i], 5)) return false;
    CallBytes(sites[i], on ? static_cast<void*>(g_sortStub) : static_cast<void*>(g_sortBase + g_sortRes.fn), want[i]);
  }
  if (!WriteCallSitesSuspended(sites, want, 3)) return false;
  g_sortPatched = on;
  return true;
}

bool InstallSortHook() {
  auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"Scene.dll"));
  if (!base) return false;
  const char* why = nullptr;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    why = ResolveSortIn(resolve::payload::Get(), base, &g_sortRes);
  }
  if (why) {
    Log("shadow recorder: %s; jobs start at RenderGraph::render entry", why);
    return false;
  }
  for (const resolve::Grant& g : g_sortRes.grant) resolve::ledger::Register(g);
  uint8_t* page = pacer::AllocNear(base);
  if (!page) {
    Log("shadow recorder: no memory within reach of Scene.dll; jobs start at RenderGraph::render entry");
    return false;
  }
  memset(page, 0xCC, 4096);
  const uint8_t stub[9] = {0x48, 0x8B, 0x05, 0x09, 0x00, 0x00, 0x00,  // mov rax, [rip+9] (the qword at +16)
                           0xFF, 0xE0};                               // jmp rax
  memcpy(page, stub, sizeof(stub));
  *reinterpret_cast<void**>(page + 16) = reinterpret_cast<void*>(&SortHook);  // aligned: retargeted atomically
  DWORD old;
  VirtualProtect(page, 4096, PAGE_EXECUTE_READWRITE, &old);
  FlushInstructionCache(GetCurrentProcess(), page, 4096);
  g_sortBase = base;
  g_sortStub = page;
  g_sortOrig = reinterpret_cast<SortFn>(base + g_sortRes.fn);
  if (!PatchSortSites(true)) {
    Log("shadow recorder: could not patch Scene's sort call sites; jobs start at RenderGraph::render entry");
    return false;
  }
  return true;
}

// The sort call sites patched, by whichever recorder installs first (the
// shadow recorder or gb_rec.h); the stub stays shared. False: unavailable.
bool EnsureSortHook() {
  if (g_sortPatched) return true;
  if (g_sortStub) return PatchSortSites(true);
  return InstallSortHook();
}
