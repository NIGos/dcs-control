// Billboard VB pinned at creation (vb_pin.h, [D3D] BillboardPinAtCreation). Offline:
//  - the pure parts: which creates are candidates, the class of an address (K1P's 1 KB rule), the coverage and
//    bypass rules, the key, the load line's words;
//  - Pin on a synthetic allocator model (768-byte slots from a 1 KB boundary, LIFO reuse: stock gives the k1ppin
//    pattern slow fast fast slow): pinning picks the fast class for every VB, the stock lottery is ~50 %, every
//    candidate not handed is freed at once (the model's live set = the handed VBs only), the fallbacks (no fast slot,
//    budget, probe failure, create failure) hand the first candidate or d3d11's own failure;
//  - on WARP, the whole path through d3d11's device table with a fake nvapi_QueryInterface (WARP has no GPU address;
//    the fake answers an allocator-like address sequence): the buffer DCS gets has its description and its bytes
//    (read back), the candidates are freed (refcounts, in-flight 0, extra live 0), other creates pass untouched, the
//    key at 0 installs nothing (the table entry unchanged, no create seen), the hook out puts d3d11's entry back and
//    ends coverage for the session, a mission load before the hook ends it too, a failed probe falls back.
// The hardware criterion (the k1ppin bench inside the payload's code): vb_pin_hw_test.h, QV_VBPIN_HW=1.
// QV_VBPIN_ONLY=1 runs only these tests.
#pragma once

namespace vbpintest {
using namespace vbpin;

template <class T>
void Rel(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

void PureTests() {
  D3D11_BUFFER_DESC d{720, D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
  uint8_t bytes[720] = {};
  D3D11_SUBRESOURCE_DATA init{bytes, 0, 0};
  Check(IsCandidate(&d, &init), "vbpin: a 720-byte IMMUTABLE VB with initial data is a candidate");
  Check(MayBind(false, false) && MayBind(true, true) && !MayBind(true, false),
        "vbpin: NVAPI may be bound before any load or while world frames move, never inside a load");
  {
    Activity act;
    act.seen = 41, act.created = 70, act.queries = 140, act.queriesAll = 324, act.overlapped = 3, act.threads = 5;
    act.most = 2, act.running = 1, act.firstMs = 0.11, act.devices = 1, act.hh = 4, act.mm = 18, act.ss = 53, act.ms = 7;
    const std::string l = ActivityLine(act);
    Check(l == "vb pin: activity: 41 VBs, 70 candidate creates, 140 NVAPI queries (324 so far), 3 begun while another ran "
               "(at most 2 at once, 1 running now), 5 thread(s) and 1 device(s) so far, first query 0.110 ms, last at "
               "04:18:53.007",
          "vbpin: the activity line's words");
  }
  auto with = [&](auto f) {
    D3D11_BUFFER_DESC x = d;
    f(x);
    return IsCandidate(&x, &init);
  };
  Check(!with([](D3D11_BUFFER_DESC& x) { x.ByteWidth = 576; }) && !with([](D3D11_BUFFER_DESC& x) { x.Usage = D3D11_USAGE_DEFAULT; }) &&
            !with([](D3D11_BUFFER_DESC& x) { x.BindFlags |= D3D11_BIND_SHADER_RESOURCE; }) &&
            !with([](D3D11_BUFFER_DESC& x) { x.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS; }) &&
            !IsCandidate(&d, nullptr) && !IsCandidate(nullptr, &init),
        "vbpin: another size, usage, bind, misc flag, no initial data or no description: not a candidate");
  Check(ClassOfVa(0x100000, 720) == kSlow && ClassOfVa(0x100100, 720) == kSlow && ClassOfVa(0x100200, 720) == kFast &&
            ClassOfVa(0x100300, 720) == kFast && ClassOfVa(0x100130, 720) == kSlow && ClassOfVa(0x100131, 720) == kFast &&
            ClassOfVa(0, 720) == kFail,
        "vbpin: inside one 1 KB block = slow (offsets 0, 256, up to 304), across two = fast, no address = probe failed");
  Check(Covers(1, true, false, false, 0, 64) && !Covers(2, true, false, false, 0, 64) && !Covers(1, false, false, false, 0, 64) &&
            !Covers(1, true, true, false, 0, 64) && !Covers(1, true, false, true, 0, 64) &&
            !Covers(1, true, false, false, 1, 64) && !Covers(1, true, false, false, 0, 0),
        "vbpin: covered only in mode 1, installed, no gap, no fault, no fallback, something pinned");
  Check(SpreadBypass(true, 256, 0) && !SpreadBypass(true, 256, 272) && !SpreadBypass(true, 256, 16) &&
            !SpreadBypass(false, 256, 0) && !SpreadBypass(true, 0, 0) && SpreadBypass(true, 256, 3),
        "vbpin: the spread's hook goes out only when covered, the spread is on and no valid packing key rides on it");
  Check(ModeFromKey(0) == 0 && ModeFromKey(1) == 1 && ModeFromKey(2) == 2 && ModeFromKey(3) == -1 && ModeFromKey(-1) == -1,
        "vbpin: key 0 / 1 / 2, anything else refused");
  Totals t;
  t.seen = 64, t.pinned = 63, t.fallback[kNoFast] = 1, t.created = 120, t.released = 56, t.handed = 64, t.probeMs = 0.5,
  t.maxUs = 40;
  const std::string line = LoadLine(t, 1, false, false);
  Check(ExtraLive(t) == 0 && line.find("64 billboard-size VBs") != std::string::npos &&
            line.find("63 pinned to a fast address, 1 fallback (no fast address 1,") != std::string::npos &&
            line.find("extra live 0 (0 B VRAM)") != std::string::npos &&
            line.find("spread hook kept") != std::string::npos,
        "vbpin: the load line's words (totals, fallbacks by reason, extra live, the spread hook)");
  Check(LoadLine(t, 1, true, true).find("spread hook out (every billboard VB pinned)") != std::string::npos &&
            LoadLine(t, 2, false, false).find("load total (observe)") != std::string::npos,
        "vbpin: the load line with the hook out, and in observe mode");
}

// --- the synthetic allocator: 768-byte slots (720 rounded to 256) from a 1 KB boundary, freed slots reused first ---
struct Model {
  std::vector<uint64_t> freeList;
  std::map<ID3D11Buffer*, uint64_t> live;
  uint64_t next = 0x100000;
  uintptr_t nextPtr = 0x10000;
  int creates = 0, frees = 0, failAt = -1;  // failAt: the create index that fails (-1 none)
  int classifyMode = 0;                     // 0 by address, 1 always slow, 2 fails
  int64_t clock = 0, tick = 1;              // the fake QPC (tick per call)
  int stallAt = -1, stallEvery = 0;         // the create index (or every n-th) that takes stallTicks
  int64_t stallTicks = 0;
  int slowRun = 0;                          // the first n candidates classify slow, then by address from a fast slot
  ID3D11Buffer* Alloc() {
    uint64_t a;
    if (!freeList.empty()) a = freeList.back(), freeList.pop_back();
    else a = next, next += 768;
    ID3D11Buffer* p = reinterpret_cast<ID3D11Buffer*>(nextPtr += 16);  // compared, never dereferenced
    live[p] = a;
    ++creates;
    return p;
  }
  static HRESULT Create(void* u, ID3D11Buffer** o) {
    Model* m = static_cast<Model*>(u);
    if (m->creates == m->failAt) return ++m->failAt, E_OUTOFMEMORY;
    if (m->creates == m->stallAt || (m->stallEvery && m->creates % m->stallEvery == m->stallEvery - 1)) m->clock += m->stallTicks;
    *o = m->Alloc();
    return S_OK;
  }
  static int Classify(void* u, ID3D11Buffer* b, uint64_t* va) {
    Model* m = static_cast<Model*>(u);
    if (m->classifyMode == 2) return kFail;
    *va = m->live[b];
    if (m->slowRun) return m->creates <= m->slowRun ? kSlow : kFast;
    return m->classifyMode == 1 ? kSlow : ClassOfVa(*va, 720);
  }
  static ULONG Release(void* u, ID3D11Buffer* b) {
    Model* m = static_cast<Model*>(u);
    m->freeList.push_back(m->live[b]);
    m->live.erase(b);
    ++m->frees;
    return 0;
  }
  static int64_t Now(void* u) {
    Model* m = static_cast<Model*>(u);
    return m->clock += m->tick;
  }
  std::set<ID3D11Buffer*> parked;  // slow losers kept alive (still in live)
  static bool Park(void* u, ID3D11Buffer* b) {
    static_cast<Model*>(u)->parked.insert(b);
    return true;
  }
  Ops MakeOps(bool park = false) {
    Ops o;
    o.user = this, o.create = &Create, o.classify = &Classify, o.release = &Release, o.now = &Now;
    if (park) o.park = &Park;
    return o;
  }
};

void ModelTests() {
  {  // stock (one candidate, as DCS gets it): the lottery exists in the model
    Model m;
    const Ops o = m.MakeOps();
    int fast = 0;
    for (int i = 0; i < 64; ++i) fast += Pin(o, 1, 1000).outcome == kPinned;
    Check(fast == 32 && m.frees == 0 && m.live.size() == 64,
          "vbpin model: stock allocation, 64 VBs: 32 fast (pattern slow fast fast slow, as k1ppin's 31 of 64)");
  }
  {  // losers freed at once: with LIFO reuse the slow slots come back first, the run grows, pinning falls back
    Model m;
    const Ops o = m.MakeOps(false);
    int pinned = 0, firstFallback = -1;
    for (int i = 0; i < 64; ++i) {
      const Result r = Pin(o, kMaxCandidates, 1000);
      pinned += r.outcome == kPinned;
      if (r.outcome != kPinned && firstFallback < 0) firstFallback = i;
    }
    printf("     vbpin model: losers freed at once: %d of 64 pinned, first fallback at VB %d\n", pinned, firstFallback);
    Check(pinned < 64 && m.live.size() == 64,
          "vbpin model: losers freed at once + LIFO reuse: the slow run grows until a fallback (why slow losers are parked)");
  }
  {  // pinned with slow losers parked: every VB fast, nothing freed, live = the handed VBs + the parked ones
    Model m;
    const Ops o = m.MakeOps(true);
    int pinned = 0, created = 0, released = 0, releasedLive = 0, parked = 0, allFast = 1;
    std::set<ID3D11Buffer*> handed;
    for (int i = 0; i < 64; ++i) {
      const Result r = Pin(o, kMaxCandidates, 1000);
      pinned += r.outcome == kPinned, created += r.created, released += r.released, releasedLive += r.releasedLive;
      parked += r.parked;
      allFast &= ClassOfVa(m.live.count(r.out) ? m.live[r.out] : 0, 720) == kFast && r.va == m.live[r.out];
      handed.insert(r.out);
    }
    Check(pinned == 64 && allFast, "vbpin model: pinning, 64 VBs: every one handed a fast address");
    Check(created == m.creates && released == 0 && parked == created - 64 && m.frees == 0 && releasedLive == 0 &&
              m.live.size() == 64 + m.parked.size() && m.parked.size() == size_t(parked) && handed.size() == 64,
          "vbpin model: every candidate not handed is parked (all slow); live = the 64 handed VBs + the parked (no leak)");
    printf("     vbpin model: parked: %d candidates for 64 VBs, %d parked\n", created, parked);
    Check(created <= 64 * 3, "vbpin model: at most 3 candidates per VB on the slow fast fast slow pattern");
  }
  {  // no fast slot within the cap: the first candidate is handed, the others freed
    Model m;
    m.classifyMode = 1;
    const Result r = Pin(m.MakeOps(), kMaxCandidates, 1000);
    Check(r.outcome == kNoFast && r.created == kMaxCandidates && r.released == kMaxCandidates - 1 && r.slow == kMaxCandidates &&
              r.hr == S_OK && m.live.size() == 1 && m.live.count(r.out) && m.live[r.out] == 0x100000,
          "vbpin model: no fast address in kMaxCandidates: fallback, DCS gets the first candidate, the others freed");
  }
  {  // the budget: a slow clock stops after the first slow candidate
    Model m;
    m.tick = 1000;  // the first slot is slow; t0 = 1000, the check after it reads 2000 > 500
    const Result r = Pin(m.MakeOps(), kMaxCandidates, 500, 1);
    Check(r.outcome == kBudget && r.created == 1 && r.released == 0 && m.live.size() == 1,
          "vbpin model: maxStalls 1 (before 2026-12-15): over the budget after one slow candidate: fallback with that one");
  }
  {  // 2026-12-15 (run 20261215-1600 fgd: 3 of 155 VBs): ONE create stalls past the budget on a slow slot. Planted fault:
     // the same stall with the old rule (maxStalls 1) is a fallback; now the search goes on and the next slot is fast.
    Model was, m;
    was.stallAt = m.stallAt = 0, was.stallTicks = m.stallTicks = 8700;
    const Result old = Pin(was.MakeOps(true), kMaxCandidates, 2000, 1);
    const Result r = Pin(m.MakeOps(true), kMaxCandidates, 2000);
    Check(old.outcome == kBudget && !old.late && old.created == 1,
          "vbpin model: one stalled create, the old rule (planted fault): a fallback, the session's coverage is lost");
    Check(r.outcome == kPinned && r.late && r.created == 2 && r.parked == 1 && r.released == 0 && m.parked.size() == 1 &&
              !m.parked.count(r.out) && ClassOfVa(m.live[r.out], 720) == kFast && m.live.size() == 2,
          "vbpin model: one stalled create: the search goes on, the VB is pinned (counted late), the slow one parked");
  }
  {  // no stall, or a stall on the create that is fast: pinned, not late
    Model m;
    m.stallAt = 1, m.stallTicks = 8700;
    const Result r = Pin(m.MakeOps(true), kMaxCandidates, 2000);
    Check(r.outcome == kPinned && !r.late && r.created == 2, "vbpin model: the stall on the fast candidate itself: not late");
  }
  {  // a driver that is slow on every create: the budget still ends it, run out kMaxStalls times; the first is handed once
    Model m;
    m.classifyMode = 1, m.tick = 1000;
    const Result r = Pin(m.MakeOps(true), kMaxCandidates, 500);
    Check(r.outcome == kBudget && !r.late && r.created == kMaxStalls && r.parked == kMaxStalls - 1 && r.released == 0 &&
              m.live.size() == size_t(kMaxStalls) && !m.parked.count(r.out) && m.live[r.out] == 0x100000,
          "vbpin model: every create slow: the budget ends it after kMaxStalls, DCS gets the first candidate, the others parked");
  }
  {  // a run of slow slots: 7 slow, then fast (the old cap of 6 fell back; run 20261213-0543)
    Model was, m;
    was.slowRun = m.slowRun = 7;
    const Result old = Pin(was.MakeOps(true), 6, 2000, 1);
    const Result r = Pin(m.MakeOps(true), kMaxCandidates, 2000);
    Check(old.outcome == kNoFast && old.created == 6 && r.outcome == kPinned && r.created == 8 && r.parked == 7,
          "vbpin model: a run of 7 slow slots: past the old cap of 6, pinned now");
  }
  {  // fast only on the last candidate allowed, and one later
    Model m, n;
    m.slowRun = 15, n.slowRun = 16;  // the numbers, not the constant: a lower cap must fail here
    const Result r = Pin(m.MakeOps(true), kMaxCandidates, 2000), s = Pin(n.MakeOps(true), kMaxCandidates, 2000);
    Check(r.outcome == kPinned && r.created == 16 && r.parked == 15 && !m.parked.count(r.out) &&
              s.outcome == kNoFast && s.created == 16 && n.live[s.out] == 0x100000 && !n.parked.count(s.out),
          "vbpin model: fast on the last candidate: pinned; none fast: DCS gets the first, every other one parked");
  }
  {  // the sessions on disk: 155 VBs, every 40th create stalls: the old rule loses VBs, now none; nothing leaks
    for (const bool now : {false, true}) {
      Model m;
      m.stallEvery = 40, m.stallTicks = 8700;
      int fallbacks = 0, late = 0;
      std::set<ID3D11Buffer*> handed;
      for (int i = 0; i < 155; ++i) {
        const Result r = Pin(m.MakeOps(true), now ? kMaxCandidates : 6, 2000, now ? kMaxStalls : 1);
        fallbacks += r.outcome != kPinned, late += r.late;
        handed.insert(r.out);
      }
      printf("     vbpin model: 155 VBs with stalls, %s: %d fallback(s), %d pinned late\n", now ? "now" : "old rule", fallbacks, late);
      bool apart = true;
      for (ID3D11Buffer* b : handed) apart &= !m.parked.count(b) && m.live.count(b);
      Check((now ? fallbacks == 0 && late > 0 : fallbacks > 0 && late == 0) && handed.size() == 155 && apart &&
                m.live.size() == 155 + m.parked.size() && m.frees == 0,
            now ? "vbpin model: 155 VBs with stalled creates: every one pinned, each handed once, none parked or freed"
                : "vbpin model: 155 VBs with stalled creates, the old rule (planted fault): fallbacks");
    }
  }
  {  // the probe fails: fallback with the first candidate, nothing else created
    Model m;
    m.classifyMode = 2;
    const Result r = Pin(m.MakeOps(), kMaxCandidates, 1000);
    Check(r.outcome == kProbeFail && r.created == 1 && r.released == 0 && r.out && m.live.size() == 1,
          "vbpin model: a failed probe: fallback with the one candidate");
  }
  {  // the first create fails: d3d11's answer, no buffer
    Model m;
    m.failAt = 0;
    const Result r = Pin(m.MakeOps(), kMaxCandidates, 1000);
    Check(r.outcome == kCreateFail && r.hr == E_OUTOFMEMORY && !r.out && r.created == 0 && m.live.empty(),
          "vbpin model: the first create fails: DCS gets d3d11's own failure, nothing alive");
  }
  {  // a later create fails: the first candidate is handed
    Model m;
    m.failAt = 1;
    const Result r = Pin(m.MakeOps(), kMaxCandidates, 1000);
    Check(r.outcome == kNoFast && r.created == 1 && r.out && r.hr == S_OK && m.live.size() == 1,
          "vbpin model: a later create fails: the first (slow) candidate is handed");
  }
}

// --- WARP: through d3d11's device table, with a fake nvapi_QueryInterface ---
std::atomic<uint64_t> g_fakeNext{0x200000};  // the fake driver's next address (768-byte steps from a 1 KB boundary)
int g_fakeMode = 0;              // 0 allocator-like sequence, 1 always slow, 2 the address query fails
std::vector<ID3D11Buffer*> g_fakeSeen;
bool g_fakeRecord = true;           // g_fakeSeen is for one thread: off while several create
std::atomic<bool> g_fakeHold{false};  // the address query waits (at most 2 s) until two pins run at once
int g_fakeInits = 0;                // NvAPI_Initialize calls
bool g_fakeLoadInInit = false;      // a mission load and its first billboard VB come while NVAPI initialises
ID3D11Device* g_fakeLoadDev = nullptr;
ID3D11Buffer* MakeVb(ID3D11Device* d, const uint8_t* bytes, HRESULT* hr, D3D11_USAGE usage = D3D11_USAGE_IMMUTABLE);
int __cdecl FakeInit() {
  if (g_fakeLoadInInit) {
    const uint8_t zero[720] = {};
    HRESULT hr;
    NoteMissionEvent(2);
    if (ID3D11Buffer* b = MakeVb(g_fakeLoadDev, zero, &hr, D3D11_USAGE_IMMUTABLE)) b->Release();
  }
  return ++g_fakeInits, 0;
}
int __cdecl FakeHandle(ID3D11Device*, ID3D11Resource* r, nvva::Handle* h) {
  *h = r;
  if (g_fakeRecord) g_fakeSeen.push_back(static_cast<ID3D11Buffer*>(r));
  return 0;
}
int __cdecl FakeVa(ID3D11Device*, nvva::Handle, uint64_t* va) {
  if (g_fakeMode == 2) return -1;
  if (g_fakeMode == 1) return *va = 0x200000, 0;
  for (int i = 0; i < 2000 && g_fakeHold.load() && g_mostRunning.load() < 2; ++i) Sleep(1);
  *va = g_fakeNext.fetch_add(768);
  return 0;
}
int g_lostCalls = 0;
HRESULT STDMETHODCALLTYPE LostCreate(ID3D11Device*, const D3D11_BUFFER_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Buffer** out) {
  ++g_lostCalls;
  if (out) *out = nullptr;
  return DXGI_ERROR_DEVICE_REMOVED;
}
void* __cdecl FakeQuery(uint32_t id) {
  switch (id) {
    case nvva::kId_Initialize: return reinterpret_cast<void*>(&FakeInit);
    case nvva::kId_D3D11_GetResourceHandle: return reinterpret_cast<void*>(&FakeHandle);
    case nvva::kId_D3D11_GetResourceGPUVirtualAddress: return reinterpret_cast<void*>(&FakeVa);
  }
  return nullptr;
}
void* __cdecl FakeQueryNoVa(uint32_t id) {
  return id == nvva::kId_D3D11_GetResourceGPUVirtualAddress ? nullptr : FakeQuery(id);
}

ID3D11Buffer* MakeVb(ID3D11Device* d, const uint8_t* bytes, HRESULT* hr, D3D11_USAGE usage) {
  D3D11_BUFFER_DESC desc{720, usage, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
  D3D11_SUBRESOURCE_DATA init{bytes, 0, 0};
  ID3D11Buffer* b = nullptr;
  *hr = d->CreateBuffer(&desc, &init, &b);
  return b;
}
bool SameBytes(estest::Warp& w, ID3D11Buffer* b, const uint8_t* want) {
  D3D11_BUFFER_DESC sd{720, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
  ID3D11Buffer* st = nullptr;
  if (FAILED(w.d->CreateBuffer(&sd, nullptr, &st))) return false;
  w.c->CopyResource(st, b);
  D3D11_MAPPED_SUBRESOURCE m{};
  bool ok = SUCCEEDED(w.c->Map(st, 0, D3D11_MAP_READ, 0, &m)) && memcmp(m.pData, want, 720) == 0;
  if (m.pData) w.c->Unmap(st, 0);
  Rel(st);
  return ok;
}
// The buffer's own reference count (AddRef / Release, net zero).
ULONG Refs(IUnknown* u) {
  u->AddRef();
  return u->Release();
}

void WarpTests() {
  estest::Warp w;
  if (!w.Make()) {
    QvSkip("vbpin: WARP not available: the device-table path\n");
    return;
  }
  ID3D11Device* const savedPriv = chainfast::g_privDev;
  chainfast::g_privDev = w.d;  // the table device Tick uses (restored below)
  void** const vt = *reinterpret_cast<void***>(w.d);
  void* const d3d11Entry = vt[kSlotCreateBuffer];
  uint8_t bytes[720];
  for (int i = 0; i < 720; ++i) bytes[i] = static_cast<uint8_t>(i * 37 + 11);
  HRESULT hr = S_OK;

  ResetForTests();
  g_queryOverride = &FakeQuery;
  // key 0: nothing installed, nothing seen, the entry is d3d11's
  Tick(0, 0, false);
  ID3D11Buffer* b0 = MakeVb(w.d, bytes, &hr);
  Check(!g_installed.load() && !g_want.load() && vt[kSlotCreateBuffer] == d3d11Entry && c_seen.load() == 0 &&
            c_unseen.load() == 0 && g_bound.load() == 0 && b0 && SameBytes(w, b0, bytes),
        "vbpin warp: key 0: no hook, no NVAPI bind, the create is d3d11's own (exactly as today)");
  Rel(b0);

  // key 1: bound (fake NVAPI), installed, a billboard VB pinned
  Tick(1, 0, false);
  Check(g_installed.load() && g_bound.load() == 1 && g_mode.load() == 1 &&
            vt[kSlotCreateBuffer] == reinterpret_cast<void*>(&H_CreateBuffer),
        "vbpin warp: key 1: NVAPI bound, the CreateBuffer entry is ours");
  g_fakeNext = 0x200000;  // slow, fast, fast, slow, ...
  g_fakeSeen.clear();
  ID3D11Buffer* b1 = MakeVb(w.d, bytes, &hr);
  D3D11_BUFFER_DESC got{};
  if (b1) b1->GetDesc(&got);
  Check(SUCCEEDED(hr) && b1 && got.ByteWidth == 720 && got.Usage == D3D11_USAGE_IMMUTABLE &&
            got.BindFlags == D3D11_BIND_VERTEX_BUFFER && got.CPUAccessFlags == 0 && got.MiscFlags == 0,
        "vbpin warp: the pinned VB has DCS's description");
  Check(b1 && SameBytes(w, b1, bytes), "vbpin warp: the pinned VB holds DCS's bytes (read back, 720 of 720)");
  Check(c_seen.load() == 1 && c_pinned.load() == 1 && c_created.load() == 2 && c_released.load() == 0 && c_parked.load() == 1 && ParkedNow() == 1 &&
            g_fakeSeen.size() == 2 && g_fakeSeen[1] == b1 && b1 && Refs(b1) == 1,
        "vbpin warp: first candidate slow (parked), second fast (handed, DCS's reference only)");
  Check(g_inFlight.load() == 0 && c_releasedLive.load() == 0 && ExtraLive(ReadTotals()) == 0,
        "vbpin warp: no candidate left alive besides the handed and parked ones (in flight 0, extra live 0)");
  // 63 more: all pinned
  std::vector<ID3D11Buffer*> keep;
  int sameBytes = 0;
  for (int i = 0; i < 63; ++i) {
    bytes[0] = static_cast<uint8_t>(i);
    ID3D11Buffer* b = MakeVb(w.d, bytes, &hr);
    sameBytes += b && SameBytes(w, b, bytes);
    keep.push_back(b);
  }
  Check(c_pinned.load() == 64 && Fallbacks() == 0 && sameBytes == 63 && ExtraLive(ReadTotals()) == 0 &&
            c_releasedLive.load() == 0 && g_inFlight.load() == 0,
        "vbpin warp: 64 VBs pinned, every one byte-identical, no leak");
  Check(CoversNow() && SpreadBypass(CoversNow(), 256, 0) && !SpreadBypass(CoversNow(), 256, 272),
        "vbpin warp: every billboard VB pinned: the spread's hook may go out (not with the packing on)");
  // other creates pass untouched
  const uint64_t seen0 = c_seen.load(), created0 = c_created.load();
  ID3D11Buffer* bd = MakeVb(w.d, bytes, &hr, D3D11_USAGE_DEFAULT);
  Check(bd && c_seen.load() == seen0 && c_created.load() == created0 && SameBytes(w, bd, bytes),
        "vbpin warp: a DEFAULT 720-byte VB is not a candidate: d3d11's create, nothing counted");
  Rel(bd);

  {
    const treelim::Missing ok = MissingNow();
    Check(ok.seen == 64 && ok.unpinned == 0 && !ok.gap && ok.hook, "vbpin warp: 64 pinned: nothing missing");
  }
  // fallback: no fast address -> the first candidate, the spread stays
  g_fakeMode = 1;
  ID3D11Buffer* bf = MakeVb(w.d, bytes, &hr);
  Check(bf && SameBytes(w, bf, bytes) && c_fallback[kNoFast].load() == 1 && Refs(bf) == 1 && !CoversNow() &&
            !SpreadBypass(CoversNow(), 256, 0) && g_inFlight.load() == 0 && ExtraLive(ReadTotals()) == 0,
        "vbpin warp: no fast address: fallback (DCS's bytes, first candidate), the spread keeps its hook, no leak");
  {
    const treelim::Missing miss = MissingNow();
    char line[400];
    treelim::WaitingLine(line, sizeof(line), miss);
    Check(miss.unpinned == 1 && miss.seen == 65 && strstr(line, "1 of 65 billboard VBs have no fast address (time budget 0, other 1)"),
          "vbpin warp: a VB created late without a fast address ends the coverage; the waiting line counts it");
  }
  Rel(bf);
  // a failed address query -> fallback with one candidate
  g_fakeMode = 2;
  const uint64_t cr = c_created.load();
  ID3D11Buffer* bp = MakeVb(w.d, bytes, &hr);
  Check(bp && SameBytes(w, bp, bytes) && c_fallback[kProbeFail].load() == 1 && c_created.load() == cr + 1,
        "vbpin warp: the address query fails: fallback with the one candidate");
  Rel(bp);
  g_fakeMode = 0;
  // parking off: a slow loser is freed at once (released, held by nobody)
  g_parkOn = false;
  g_fakeNext = 0x200000;
  const uint64_t rel0 = c_released.load(), park0 = c_parked.load();
  ID3D11Buffer* bn = MakeVb(w.d, bytes, &hr);
  Check(bn && SameBytes(w, bn, bytes) && c_released.load() == rel0 + 1 && c_parked.load() == park0 &&
            c_releasedLive.load() == 0 && g_inFlight.load() == 0 && ExtraLive(ReadTotals()) == 0,
        "vbpin warp: parking off: the slow loser freed at once, held by nobody");
  Rel(bn);
  g_parkOn = true;
  const int parkedBefore = ParkedNow();
  Check(parkedBefore > 0 && parkedBefore == static_cast<int>(c_parked.load()),
        "vbpin warp: the parked count matches the parked total");

  // the load line after 3 quiet ticks (counters taken into the base)
  for (int i = 0; i < 4; ++i) Tick(1, 0, false);
  Check(vbpin::g_w.base.seen == c_seen.load(), "vbpin warp: the per-load line is written after 3 quiet seconds");

  // key back to 0: d3d11's entry back, the session's coverage ends
  Tick(0, 0, false);
  Check(!g_installed.load() && vt[kSlotCreateBuffer] == d3d11Entry && g_gap.load() && ParkedNow() == 0,
        "vbpin warp: key 0 again: d3d11's entry back, the parked buffers released; coverage ends for the session");
  Tick(1, 0, false);
  Check(g_installed.load() && !CoversNow(), "vbpin warp: back on: installed, but the spread keeps its hook (gap)");
  Tick(0, 0, false);
  for (ID3D11Buffer*& b : keep) Rel(b);
  Rel(b1);
  {
    // A loader thread still inside Pin when the worker uninstalls: its slow loser is not parked after the park was
    // emptied (nobody released it before the process ended); the caller frees it at once. Open again at the install.
    if (g_installed.load()) {
      Uninstall();
    } else {  // already taken out by the tick above: Uninstall's own path once more, with no table entry to write
      void** const slot0 = g_slot;
      g_slot = nullptr, g_installed = true;
      Uninstall();
      g_slot = slot0;
    }
    ID3D11Buffer* const loser = reinterpret_cast<ID3D11Buffer*>(uintptr_t{0x000001f4a2c60d80});  // never touched
    const int64_t fl0 = g_inFlight.load();
    const bool refused = !OpPark(nullptr, loser) && ParkedNow() == 0 && g_inFlight.load() == fl0 &&
                         !g_parkFullLogged.load();
    OpenPark();
    const bool taken = OpPark(nullptr, loser) && ParkedNow() == 1;
    AcquireSRWLockExclusive(&g_parkLock);  // (a fake pointer: taken out, not released)
    g_parked[0] = nullptr, g_parkedN = 0;
    ReleaseSRWLockExclusive(&g_parkLock);
    g_inFlight.store(fl0);
    Check(refused && taken,
          "vbpin: after the uninstall emptied the park no slow loser is parked any more (freed by its creator); the "
          "park opens again with the install");
  }

  // Audit 2026-12-08 M3: off and on again under a foreign hook (outside this payload) whose original is ours. Never
  // called here: the chain is read from the table and g_orig (old code: our entry over the foreign one, its original the
  // foreign one, whose original is ours: a loop at the next create).
  {
    ResetForTests();
    g_queryOverride = &FakeQuery;
    void* const ours = reinterpret_cast<void*>(&H_CreateBuffer);
    void* const foreign = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (foreign) memset(foreign, 0xCC, 4096);
    Tick(1, 0, false);
    const bool in = g_installed.load() && vt[kSlotCreateBuffer] == ours && g_orig == d3d11Entry;
    if (foreign) d3ds::WriteTablePointer(&vt[kSlotCreateBuffer], foreign);  // the foreign hook goes on top (its original: ours)
    Tick(0, 0, false);  // ours stays beneath it
    const bool under = !g_installed.load() && vt[kSlotCreateBuffer] == foreign;
    Tick(1, 0, false);  // back on
    const bool loop = vt[kSlotCreateBuffer] == ours && g_orig == foreign;
    const bool kept = g_installed.load() && vt[kSlotCreateBuffer] == foreign && g_orig == d3d11Entry;
    printf("  vbpin under a foreign hook: in %d, left beneath %d, back on: loop %d, chain kept %d\n", in ? 1 : 0,
           under ? 1 : 0, loop ? 1 : 0, kept ? 1 : 0);
    Check(foreign && in && under && !loop && kept,
          "vbpin warp: off and on again under a foreign hook: back on beneath it, nothing written, d3d11's original kept "
          "(no loop)");
    // the foreign hook replaced by a third one while ours is out: refused, nothing written
    Tick(0, 0, false);
    void* const third = static_cast<uint8_t*>(foreign) + 64;
    if (foreign) d3ds::WriteTablePointer(&vt[kSlotCreateBuffer], third);
    Tick(1, 0, false);
    const bool refused = !g_installed.load() && vt[kSlotCreateBuffer] == third && g_orig == d3d11Entry;
    // the foreign hooks go, d3d11's entry back: a plain install again
    d3ds::WriteTablePointer(&vt[kSlotCreateBuffer], d3d11Entry);
    Tick(1, 0, false);
    const bool plain = g_installed.load() && vt[kSlotCreateBuffer] == ours && g_orig == d3d11Entry;
    Check(foreign && refused && plain,
          "vbpin warp: the chain changed while out: not put back; the foreign hooks gone: a plain install again");
    Tick(0, 0, false);
    if (vt[kSlotCreateBuffer] != d3d11Entry) d3ds::WriteTablePointer(&vt[kSlotCreateBuffer], d3d11Entry);
    ResetForTests();
    if (foreign) VirtualFree(foreign, 0, MEM_RELEASE);
  }

  // a mission load before the hook: not covered
  ResetForTests();
  g_queryOverride = &FakeQuery;
  NoteMissionEvent(2);
  Tick(1, 1, false);  // the second the load began in
  Tick(1, 2, false);  // one frame more may still be from before it
  Tick(1, 3, false);  // frames moving: the bind is allowed after a load began
  g_fakeNext = 0x200200;
  ID3D11Buffer* bm = MakeVb(w.d, bytes, &hr);
  Check(g_installed.load() && c_pinned.load() == 1 && !CoversNow(),
        "vbpin warp: a mission load began before the hook: pinned, but not covered (the spread stays)");
  Rel(bm);
  Tick(0, 0, false);
  // world frames before the hook: not covered either
  ResetForTests();
  g_queryOverride = &FakeQuery;
  Tick(1, 500, false);
  g_fakeNext = 0x200200;
  bm = MakeVb(w.d, bytes, &hr);
  Check(g_installed.load() && c_pinned.load() == 1 && !CoversNow(),
        "vbpin warp: world frames before the hook: not covered");
  Rel(bm);
  Tick(0, 0, false);

  // Q7 (2026-12-14, run 20261214-0714; 2026-12-16): NVAPI bound and the hook in at payload start (AtStart, from
  // LoadConfig(true)), before DCS's start-up mission load begins and before the worker's first Tick: nothing is bound
  // inside the load, and the load is covered from its first billboard VB.
  ResetForTests();
  g_queryOverride = &FakeQuery;
  g_fakeInits = 0;
  const bool early = AtStart(1, 0);
  const bool atStart = g_installed.load() && g_mode.load() == 1 && g_bound.load() == 1 && g_fakeInits == 1 &&
                       vt[kSlotCreateBuffer] == reinterpret_cast<void*>(&H_CreateBuffer);
  NoteMissionEvent(2);
  g_fakeNext = 0x200200;
  bm = MakeVb(w.d, bytes, &hr);  // before the first Tick: was unseen (a gap) while the hook only counted
  Tick(1, 0, false);             // inside the load (no frame yet)
  Check(early && atStart && g_fakeInits == 1 && !g_gap.load() && c_unseen.load() == 0 && c_pinned.load() == 1 && bm &&
            SameBytes(w, bm, bytes) && CoversNow(),
        "vbpin warp: Q7 bound and pinning at payload start, before the load: its first billboard VB pinned before any "
        "tick, covered, nothing bound inside the load");
  Rel(bm);
  // ... the next mission's load: the hook and the bind stay, its VBs are pinned and covered, NVAPI is not initialised again
  Tick(1, 50, false);
  NoteMissionEvent(2);
  Tick(1, 50, false);
  bm = MakeVb(w.d, bytes, &hr);
  Check(c_pinned.load() == 2 && CoversNow() && g_fakeInits == 1 && g_bound.load() == 1,
        "vbpin warp: a mission change: the second load's VB pinned and covered, no second bind");
  Rel(bm);
  Tick(0, 51, false);
  // ... the load began before the payload's hook (2 of 42 starts): the bind is refused as long as it runs, also in the
  // second the load began in (its world frames were drawn before it: the planted fault), and done once frames move; the
  // VB created meanwhile is d3d11's own, counted, and the spread stays.
  ResetForTests();
  g_queryOverride = &FakeQuery;
  g_fakeInits = 0;
  NoteMissionEvent(2);
  const bool countingIn = AtStart(1, 0) && g_mode.load() == 0 && g_bound.load() == 0;
  ID3D11Buffer* bu = MakeVb(w.d, bytes, &hr);
  const bool counted = bu && SameBytes(w, bu, bytes) && c_unseen.load() == 1 && c_seen.load() == 0 &&
                       c_created.load() == 0 && c_queries.load() == 0 && g_gap.load() && !CoversNow();
  Tick(1, 7, false);  // frames differ from the last tick's, but the load began since: still inside it
  Tick(1, 8, false);  // one frame ended between the worker's reading and the load's beginning (review 2026-12-16)
  Tick(1, 8, false);
  const bool held = g_bound.load() == 0 && g_mode.load() == 0 && g_fakeInits == 0;
  Tick(1, 9, false);  // world frames move
  g_fakeNext = 0x200200;
  bm = MakeVb(w.d, bytes, &hr);
  Check(countingIn && counted && held && g_bound.load() == 1 && g_fakeInits == 1 && c_pinned.load() == 1 && !CoversNow(),
        "vbpin warp: Q7 a load already running at payload start: no bind while it runs (nor in the second it began), the "
        "create forwarded and counted, pinned once frames move, never covered (the spread stays)");
  Rel(bu);
  Rel(bm);
  // ... the key to 0 inside a load: the hook out, the parked buffers kept until world frames move
  g_fakeNext = 0x200000;  // slow, then fast: one parked
  bm = MakeVb(w.d, bytes, &hr);
  NoteMissionEvent(2);
  Tick(0, 9, false);
  const bool kept = !g_installed.load() && ParkedNow() == 1 && !OpPark(nullptr, bm);
  Tick(0, 10, false);
  Tick(0, 10, false);
  const bool still = ParkedNow() == 1;
  Tick(0, 11, false);
  Check(kept && still && ParkedNow() == 0 && bm && Refs(bm) == 1,
        "vbpin warp: key 0 inside a load: the hook out at once, nothing released among the load's creates, the park "
        "released when world frames move, DCS's buffer untouched");
  Rel(bm);
  // ... and at Shutdown when no frame ever came
  ResetForTests();
  g_queryOverride = &FakeQuery;
  AtStart(1, 0);
  NoteMissionEvent(2);
  g_fakeNext = 0x200000;
  bm = MakeVb(w.d, bytes, &hr);
  Tick(0, 0, false);
  const bool owed = ParkedNow() == 1 && g_releaseOwed.load();
  Shutdown();
  Check(owed && ParkedNow() == 0 && !g_releaseOwed.load() && vt[kSlotCreateBuffer] == d3d11Entry,
        "vbpin warp: the payload shut down inside that load: the park released by Shutdown, d3d11's entry back");
  Rel(bm);
  // ... creates from several threads at once (DCS's loader threads): every VB pinned and its own bytes, no leak, and the
  // counters of the activity line say that they overlapped
  {
    ResetForTests();
    g_queryOverride = &FakeQuery;
    g_fakeRecord = false;
    g_fakeNext = 0x200000;
    AtStart(1, 0);
    NoteMissionEvent(2);
    constexpr int kT = 6, kN = 40;
    std::vector<ID3D11Buffer*> got2(kT * kN, nullptr);
    std::vector<std::vector<uint8_t>> src(kT * kN, std::vector<uint8_t>(720));
    for (int i = 0; i < kT * kN; ++i)
      for (int k = 0; k < 720; ++k) src[i][k] = static_cast<uint8_t>(i * 13 + k);
    std::vector<std::thread> th;
    g_fakeHold = true;  // the first address query waits until a second thread is inside
    for (int t = 0; t < kT; ++t)
      th.emplace_back([&, t] {
        for (int i = 0; i < kN; ++i) {
          HRESULT h = S_OK;
          got2[t * kN + i] = MakeVb(w.d, src[t * kN + i].data(), &h);
        }
      });
    for (std::thread& t : th) t.join();
    g_fakeHold = false;
    int same = 0;
    for (int i = 0; i < kT * kN; ++i) same += got2[i] && SameBytes(w, got2[i], src[i].data()) && Refs(got2[i]) == 1;
    const Totals t = ReadTotals();
    Check(same == kT * kN && t.seen == uint64_t(kT * kN) && t.pinned + t.fallback[kNoFast] + t.fallback[kBudget] == t.seen &&
              ExtraLive(t) == 0 && g_inFlight.load() == 0 && g_running.load() == 0 && t.releasedLive == 0 &&
              t.parkedNow == t.parked,
          "vbpin warp: 6 threads creating at once: every VB its own bytes and DCS's reference only, no leak");
    Check(c_overlapped.load() > 0 && g_mostRunning.load() >= 2 && g_threads.Count() == kT && g_devices.Count() == 1 &&
              c_queries.load() == 2 * t.created && g_lastFileTime.load() != 0,
          "vbpin warp: the evidence counters: threads, overlap, devices, two queries per candidate, time of the last");
    Tick(1, 0, false);
    Check(g_w.actSeen == t.seen && g_w.actQueries == c_queries.load(), "vbpin warp: the activity line written in the same second");
    for (ID3D11Buffer*& b : got2) Rel(b);
    for (uint64_t f = 1; f < 5; ++f) Tick(0, f, false);
    g_fakeRecord = true;
  }
  // ... the device lost inside a load: d3d11's own answer, one try, no NVAPI query on a buffer that does not exist
  {
    ResetForTests();
    g_queryOverride = &FakeQuery;
    g_lostCalls = 0;
    AtStart(1, 0);
    g_orig = reinterpret_cast<void*>(&LostCreate);  // d3d11's create from now on (put back before the hook goes out)
    NoteMissionEvent(2);
    ID3D11Buffer* bl = MakeVb(w.d, bytes, &hr);
    Check(g_installed.load() && !bl && hr == DXGI_ERROR_DEVICE_REMOVED && g_lostCalls == 1 && c_queries.load() == 0 &&
              c_fallback[kCreateFail].load() == 1 && ParkedNow() == 0 && g_inFlight.load() == 0 && !CoversNow(),
          "vbpin warp: device lost: DCS gets d3d11's own DEVICE_REMOVED after one try, no query, nothing parked");
    g_orig = d3d11Entry;
    Shutdown();
  }
  // ... a load that begins while NVAPI initialises: the hook is in before the bind, so its billboard VB is counted (a gap,
  // honestly), not missed (review 2026-12-16: bound first, the hook was absent for those milliseconds)
  ResetForTests();
  g_queryOverride = &FakeQuery;
  g_fakeLoadInInit = true, g_fakeLoadDev = w.d;
  AtStart(1, 0);
  g_fakeLoadInInit = false;
  Check(g_installed.load() && g_bound.load() == 1 && g_mode.load() == 1 && c_unseen.load() == 1 && g_gap.load() && !CoversNow(),
        "vbpin warp: a load beginning inside the bind: the hook is already in, its VB counted, coverage honestly lost");
  Shutdown();
  // ... the key off inside a load, then on again under a changed chain (refused), then shutdown: the parked buffer is
  // still owed and released (review 2026-12-16: the refused install had cleared the debt)
  ResetForTests();
  g_queryOverride = &FakeQuery;
  AtStart(1, 0);
  g_fakeNext = 0x200000;
  bm = MakeVb(w.d, bytes, &hr);
  NoteMissionEvent(2);
  if (void* const foreign = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE)) {
    d3ds::WriteTablePointer(&vt[kSlotCreateBuffer], foreign);
    Tick(0, 0, false);  // ours stays beneath the foreign hook; the park owed
    d3ds::WriteTablePointer(&vt[kSlotCreateBuffer], static_cast<uint8_t*>(foreign) + 64);
    Tick(1, 0, false);  // the chain changed: refused
    const bool refusedOwed = !g_installed.load() && g_refused == 2 && g_releaseOwed.load() && ParkedNow() == 1;
    d3ds::WriteTablePointer(&vt[kSlotCreateBuffer], d3d11Entry);
    Shutdown();
    Check(refusedOwed && ParkedNow() == 0, "vbpin warp: a refused install keeps the release owed; Shutdown releases the park");
    VirtualFree(foreign, 0, MEM_RELEASE);
  }
  Rel(bm);
  // ... NVAPI without the address query: nothing installed at payload start, nor later
  ResetForTests();
  g_queryOverride = &FakeQueryNoVa;
  const bool inNoVa = AtStart(1, 0);
  Tick(1, 0, false);
  Check(!inNoVa && !g_installed.load() && g_bound.load() == -1 && vt[kSlotCreateBuffer] == d3d11Entry,
        "vbpin warp: Q7 NVAPI unusable at payload start: no hook, d3d11's entry untouched");
  // ... key 0 or invalid at start: nothing installed
  ResetForTests();
  Check(!AtStart(0, 0) && !AtStart(3, 0) && !g_installed.load() && vt[kSlotCreateBuffer] == d3d11Entry,
        "vbpin warp: Q7 key 0 (or refused) at start: no hook");

  // NVAPI without the address query: nothing installed
  ResetForTests();
  g_queryOverride = &FakeQueryNoVa;
  Tick(1, 0, false);
  Check(!g_installed.load() && g_bound.load() == -1 && vt[kSlotCreateBuffer] == d3d11Entry,
        "vbpin warp: an NVAPI entry missing: nothing installed (the spread as today)");
  // observe mode: one candidate, stock address classified
  ResetForTests();
  g_queryOverride = &FakeQuery;
  Tick(2, 0, false);
  g_fakeNext = 0x200000;
  const uint64_t c0 = c_created.load();
  ID3D11Buffer* bo = MakeVb(w.d, bytes, &hr);
  Check(bo && c_created.load() == c0 + 1 && c_obsSlow.load() == 1 && c_pinned.load() == 0 && !CoversNow() &&
            SameBytes(w, bo, bytes),
        "vbpin warp: observe: the stock allocation handed and classified (slow), never covered");
  Rel(bo);
  Tick(0, 0, false);
  Check(vt[kSlotCreateBuffer] == d3d11Entry, "vbpin warp: d3d11's entry back at the end");

  ResetForTests();
  g_queryOverride = nullptr;
  chainfast::g_privDev = savedPriv;
}

void Run() {
  PureTests();
  ModelTests();
  WarpTests();
}

}  // namespace vbpintest
