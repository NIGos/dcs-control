// Billboard VB pinned at creation (vb_pin.h, [D3D] BillboardPinAtCreation). Offline:
//  - the pure parts: which creates are billboard VBs, which take their places, the class of an address (K1P's 1 KB rule),
//    the coverage and bypass rules, the key, the log lines' words;
//  - on WARP, the whole path through d3d11's device table and a stand-in DX11Renderer::draw, with a fake
//    nvapi_QueryInterface (WARP has no GPU address): DCS gets d3d11's own buffer from its own call; no query runs on a
//    creating thread; places are prepared and the VBs checked in a draw that holds the immediate context, and nowhere else;
//    the references are given back; coverage, its end, the loads, the key, the refusals, the device lost, the release order.
// That a freed place is given out again by the real driver: tools/vb_pin_stress/slots.cpp, and vb_pin_hw_test.h
// (QV_VBPIN_HW=1). QV_VBPIN_ONLY=1 runs only these tests.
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
  auto with = [&](auto f) {
    D3D11_BUFFER_DESC x = d;
    f(x);
    return x;
  };
  auto is = [&](auto f) {
    const D3D11_BUFFER_DESC x = with(f);
    return IsCandidate(&x, &init);
  };
  auto takes = [&](auto f) {
    const D3D11_BUFFER_DESC x = with(f);
    return TakesPlace(&x);
  };
  Check(IsCandidate(&d, &init), "vbpin: a 720-byte IMMUTABLE VB with initial data is a billboard VB");
  Check(!is([](D3D11_BUFFER_DESC& x) { x.ByteWidth = 576; }) && !is([](D3D11_BUFFER_DESC& x) { x.Usage = D3D11_USAGE_DEFAULT; }) &&
            !is([](D3D11_BUFFER_DESC& x) { x.BindFlags |= D3D11_BIND_SHADER_RESOURCE; }) &&
            !is([](D3D11_BUFFER_DESC& x) { x.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS; }) &&
            !IsCandidate(&d, nullptr) && !IsCandidate(nullptr, &init),
        "vbpin: another size, usage, bind, misc flag, no initial data or no description: not one");
  Check(TakesPlace(&d) && takes([](D3D11_BUFFER_DESC& x) { x.ByteWidth = 513; }) && takes([](D3D11_BUFFER_DESC& x) { x.ByteWidth = 768; }) &&
            takes([](D3D11_BUFFER_DESC& x) { x.Usage = D3D11_USAGE_DEFAULT; }) && takes([](D3D11_BUFFER_DESC& x) { x.BindFlags = D3D11_BIND_INDEX_BUFFER; }) &&
            !takes([](D3D11_BUFFER_DESC& x) { x.ByteWidth = 512; }) && !takes([](D3D11_BUFFER_DESC& x) { x.ByteWidth = 769; }) &&
            !takes([](D3D11_BUFFER_DESC& x) { x.Usage = D3D11_USAGE_DYNAMIC; }) && !takes([](D3D11_BUFFER_DESC& x) { x.BindFlags = D3D11_BIND_CONSTANT_BUFFER; }) &&
            !TakesPlace(nullptr),
        "vbpin: places are taken by immutable / default vertex or index buffers of 513-768 bytes only (slots.cpp)");
  Check(ClassOfVa(0x100000, 720) == kSlow && ClassOfVa(0x100100, 720) == kSlow && ClassOfVa(0x100200, 720) == kFast &&
            ClassOfVa(0x100300, 720) == kFast && ClassOfVa(0x100130, 720) == kSlow && ClassOfVa(0x100131, 720) == kFast &&
            ClassOfVa(0, 720) == kFail,
        "vbpin: inside one 1 KB block = slow (offsets 0, 256, up to 304), across two = fast, no address = probe failed");
  Check(Covers(1, true, false, false, 0, 64, 0, false) && !Covers(2, true, false, false, 0, 64, 0, false) &&
            !Covers(1, false, false, false, 0, 64, 0, true) && !Covers(1, true, true, false, 0, 64, 0, true) &&
            !Covers(1, true, false, true, 0, 64, 0, true) && !Covers(1, true, false, false, 1, 64, 0, true) &&
            !Covers(1, true, false, false, 0, 0, 0, false),
        "vbpin: covered only in mode 1, installed, no gap, no fault, none slow, something pinned");
  Check(!Covers(1, true, false, false, 0, 64, 1, false) && Covers(1, true, false, false, 0, 64, 1, true),
        "vbpin: VBs waiting for their check hold the coverage back the first time, and do not end it later");
  const auto lim = [](uint64_t slow, uint64_t fast) { return CoversForLimit(1, true, false, false, slow, fast, 0, false); };
  Check(lim(0, 64) && lim(1, 99) && !lim(1, 98) && lim(1, 498) && !lim(46, 733) && !lim(0, 0) && !lim(1, 0) &&
            !CoversForLimit(1, true, true, false, 1, 498, 0, true) && !CoversForLimit(2, true, false, false, 0, 64, 0, true) &&
            !CoversForLimit(1, true, false, false, 1, 498, 1, false),
        "vbpin: trees by limit takes up to 1 slow VB in 100, and nothing else that ends the coverage");
  Check(SpreadBypass(true, 256, 0) && !SpreadBypass(true, 256, 272) && !SpreadBypass(true, 256, 16) &&
            !SpreadBypass(false, 256, 0) && !SpreadBypass(true, 0, 0) && SpreadBypass(true, 256, 3),
        "vbpin: the spread's hook goes out only when covered, the spread is on and no valid packing key rides on it");
  Check(ModeFromKey(0) == 0 && ModeFromKey(1) == 1 && ModeFromKey(2) == 2 && ModeFromKey(3) == -1 && ModeFromKey(-1) == -1,
        "vbpin: key 0 / 1 / 2, anything else refused");
  Check(MayBind(false, false) && MayBind(true, true) && !MayBind(true, false),
        "vbpin: NVAPI may be bound before any load or while world frames move, never inside a load");
  Totals t;
  t.seen = 64, t.fast = 62, t.slow = 1, t.failed = 1, t.others = 7, t.parked = 512;
  const std::string line = LoadLine(t, 1, false, false);
  Check(line.find("load total: 64 billboard-size VBs (720 B IMMUTABLE), 62 pinned to a fast address, 2 fallback (no fast address 1, "
                  "probe failed 1); 0 not checked yet") != std::string::npos &&
            line.find("7 other buffers of 513-768 B; 512 slow places parked (393216 B VRAM)") != std::string::npos &&
            line.find("spread hook kept") != std::string::npos &&
            LoadLine(t, 1, true, true).find("spread hook out (every billboard VB pinned)") != std::string::npos &&
            LoadLine(t, 2, false, false).find("load total (observe): 64 billboard-size VBs (720 B IMMUTABLE), stock address fast 62, slow 1, "
                                              "probe failed 1") != std::string::npos,
        "vbpin: the load line's words");
  Activity a;
  a.seen = 41, a.others = 3, a.checked = 40, a.pending = 1, a.threads = 5, a.hh = 4, a.mm = 18, a.ss = 53, a.ms = 7;
  Check(ActivityLine(a) == "vb pin: activity: 41 billboard VBs and 3 others of 513-768 B created by DCS (5 thread(s) so far), 40 checked on "
                           "the render thread, 1 waiting; last NVAPI query at 04:18:53.007",
        "vbpin: the activity line's words");
}

// --- the fake driver ---
std::atomic<int> g_fakePolicy{0};            // 0 slow fast fast slow by call, 1 all slow, 2 the query fails, 3 all fast
std::atomic<uint64_t> g_fakeNext{0x200000};  // policy 0's next address (768-byte steps from a 1 KB boundary)
std::atomic<int> g_fakeQueries{0}, g_fakeOffThread{0};
std::atomic<DWORD> g_fakeTid{0};  // the only thread that may query (the one in the draw); others are counted
int g_fakeInits = 0;
bool g_fakeLoadInInit = false;  // a mission load and its first billboard VB come while NVAPI initialises
ID3D11Device* g_fakeLoadDev = nullptr;
ID3D11Buffer* MakeVb(ID3D11Device* d, const uint8_t* bytes, HRESULT* hr = nullptr, UINT size = 720, D3D11_USAGE usage = D3D11_USAGE_IMMUTABLE) {
  const D3D11_BUFFER_DESC desc{size, usage, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
  const D3D11_SUBRESOURCE_DATA init{bytes, 0, 0};
  ID3D11Buffer* b = nullptr;
  const HRESULT r = d->CreateBuffer(&desc, &init, &b);
  if (hr) *hr = r;
  return b;
}
int __cdecl FakeInit() {
  if (g_fakeLoadInInit) {
    const uint8_t zero[720] = {};
    NoteMissionEvent(2);
    if (ID3D11Buffer* b = MakeVb(g_fakeLoadDev, zero)) b->Release();
  }
  return ++g_fakeInits, 0;
}
int __cdecl FakeHandle(ID3D11Device*, ID3D11Resource* r, nvva::Handle* h) {
  ++g_fakeQueries;
  if (GetCurrentThreadId() != g_fakeTid.load()) ++g_fakeOffThread;
  *h = r;
  return 0;
}
int __cdecl FakeVa(ID3D11Device*, nvva::Handle, uint64_t* va) {
  switch (g_fakePolicy.load()) {
    case 1: return *va = 0x200000, 0;
    case 2: return -1;
    case 3: return *va = 0x200200, 0;
  }
  *va = g_fakeNext.fetch_add(768);
  return 0;
}
void* __cdecl FakeQuery(uint32_t id) {
  switch (id) {
    case nvva::kId_Initialize: return reinterpret_cast<void*>(&FakeInit);
    case nvva::kId_D3D11_GetResourceHandle: return reinterpret_cast<void*>(&FakeHandle);
    case nvva::kId_D3D11_GetResourceGPUVirtualAddress: return reinterpret_cast<void*>(&FakeVa);
  }
  return nullptr;
}
void* __cdecl FakeQueryNoVa(uint32_t id) { return id == nvva::kId_D3D11_GetResourceGPUVirtualAddress ? nullptr : FakeQuery(id); }

// --- the stand-in for DX11Renderer::draw ---
struct FakeRenderer {
  uint8_t pad[pdev::kRendererContext] = {};
  ID3D11DeviceContext* ctx = nullptr;
};
int g_draws = 0;
void __fastcall FakeDraw(void*, int, void*, int, int, int, int, const char*) { ++g_draws; }
void* g_fakeVtbl[1] = {reinterpret_cast<void*>(&FakeDraw)};
bool Armed() { return g_fakeVtbl[0] == reinterpret_cast<void*>(&DrawHook); }
void Draw(ID3D11DeviceContext* ctx) {
  FakeRenderer r;
  r.ctx = ctx;
  g_fakeTid = GetCurrentThreadId();
  reinterpret_cast<pdev::DrawFn>(g_fakeVtbl[0])(&r, 1, nullptr, 2, 3, 4, 5, "x");
  g_fakeTid = 0;
}

bool SameBytes(estest::Warp& w, ID3D11Buffer* b, const uint8_t* want) {
  const D3D11_BUFFER_DESC sd{720, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
  ID3D11Buffer* st = nullptr;
  if (!b || FAILED(w.d->CreateBuffer(&sd, nullptr, &st))) return false;
  w.c->CopyResource(st, b);
  D3D11_MAPPED_SUBRESOURCE m{};
  const bool ok = SUCCEEDED(w.c->Map(st, 0, D3D11_MAP_READ, 0, &m)) && memcmp(m.pData, want, 720) == 0;
  if (m.pData) w.c->Unmap(st, 0);
  Rel(st);
  return ok;
}
ULONG Refs(IUnknown* u) {
  u->AddRef();
  return u->Release();
}
int g_lostCalls = 0;
HRESULT STDMETHODCALLTYPE LostCreate(ID3D11Device*, const D3D11_BUFFER_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Buffer** out) {
  ++g_lostCalls;
  if (out) *out = nullptr;
  return DXGI_ERROR_DEVICE_REMOVED;
}

void WarpTests() {
  estest::Warp w;
  if (!w.Make()) {
    QvSkip("vbpin: WARP not available: the device-table path\n");
    return;
  }
  ID3D11Device* const savedPriv = chainfast::g_privDev;
  chainfast::g_privDev = w.d;  // the table device (restored below)
  void** const vt = *reinterpret_cast<void***>(w.d);
  void* const d3d11Entry = vt[kSlotCreateBuffer];
  void* const ours = reinterpret_cast<void*>(&H_CreateBuffer);
  uint8_t bytes[720];
  for (int i = 0; i < 720; ++i) bytes[i] = static_cast<uint8_t>(i * 37 + 11);
  auto fresh = [&](int policy = 0) {
    ResetForTests();
    g_drawSlot = &g_fakeVtbl[0], g_drawOrig = &FakeDraw;
    g_queryOverride = &FakeQuery;
    g_fakePolicy = policy, g_fakeNext = 0x200000, g_fakeQueries = 0, g_fakeOffThread = 0, g_fakeInits = 0, g_draws = 0;
  };
  ID3D11Buffer *b = nullptr, *b2 = nullptr;

  // key 0 or invalid: nothing installed, nothing seen
  fresh();
  Check(!AtStart(0, 0) && !AtStart(3, 0), "vbpin warp: key 0 or 3 at payload start: nothing installed");
  Tick(0, 0, false);
  b = MakeVb(w.d, bytes);
  Draw(w.c);
  Check(!g_installed.load() && !g_want.load() && vt[kSlotCreateBuffer] == d3d11Entry && c_seen.load() + c_unseen.load() == 0 &&
            g_bound.load() == 0 && !Armed() && g_draws == 1 && SameBytes(w, b, bytes),
        "vbpin warp: key 0: no hook, no NVAPI bind, the create is d3d11's own (exactly as today)");
  Rel(b);

  // the start: hook in, NVAPI bound, the work waits for a draw; a draw without the immediate context does nothing
  fresh();
  Check(AtStart(1, 0) && vt[kSlotCreateBuffer] == ours && g_bound.load() == 1 && Armed() && g_fakeInits == 1 && g_fakeQueries == 0,
        "vbpin warp: payload start: hook in, NVAPI bound, nothing queried, the next renderer draw armed");
  ID3D11DeviceContext* def = nullptr;
  w.d->CreateDeferredContext(0, &def);
  Draw(def), Draw(nullptr);
  Check(Armed() && g_draws == 2 && g_fakeQueries == 0 && g_prepares.load() == 0,
        "vbpin warp: a draw on a deferred context (a recorder thread) or without one: nothing done, DCS's draw forwarded, still armed");
  Draw(w.c);
  Check(!Armed() && g_draws == 3 && g_prepares.load() == 1 && g_prepared.fast == kPlaces && g_prepared.made >= 2 * kPlaces - 2 &&
            g_prepared.made <= 2 * kPlaces && ParkedNow() == g_prepared.parked && g_prepared.parked == g_prepared.made - kPlaces &&
            !g_prepared.failed && !g_prepared.inLoad && c_seen.load() == 0,
        "vbpin warp: DCS's first draw with the immediate context: 512 fast places freed, the slow ones parked, the hook out again");
  Draw(w.c);
  Check(g_prepares.load() == 1 && g_draws == 4, "vbpin warp: the next draws are DCS's own");

  // the load: DCS's creates on other threads are forwarded, noted, never queried there
  NoteMissionEvent(2);
  Tick(1, 0, false);
  Check(!Armed(), "vbpin warp: a load with the places unused: no second preparation");
  const int q0 = g_fakeQueries;
  std::vector<std::vector<ID3D11Buffer*>> got(6);
  {
    std::vector<std::thread> th;
    for (int t = 0; t < 6; ++t)
      th.emplace_back([&, t] {
        for (int i = 0; i < 40; ++i) {
          uint8_t mine[720];
          for (int k = 0; k < 720; ++k) mine[k] = static_cast<uint8_t>(k + t * 41 + i);
          got[t].push_back(MakeVb(w.d, mine));
        }
      });
    for (auto& t : th) t.join();
  }
  b = MakeVb(w.d, bytes, nullptr, 640);
  b2 = MakeVb(w.d, bytes, nullptr, 800);
  Rel(b), Rel(b2);
  Check(c_seen.load() == 240 && PendingNow() == 240 && c_others.load() == 1 && g_fakeQueries == q0 && g_fakeOffThread == 0 &&
            g_threadCount.load() == 6 && !CoversNow() && MissingNow().unchecked == 240,
        "vbpin warp: 240 VBs from 6 threads noted, the one other of the class counted, not one NVAPI call on those threads");
  {
    char line[400];
    treelim::WaitingLine(line, sizeof(line), MissingNow());
    Check(strstr(line, "240 billboard VBs wait for the check of their address") != nullptr, "vbpin warp: the trees' waiting line says so");
  }
  g_fakePolicy = 3;  // the driver gave them the prepared places
  Tick(1, 0, false);
  Check(Armed() && PendingNow() == 240, "vbpin warp: the worker only arms the next draw");
  Draw(w.c);
  int same = 0, refs = 0;
  for (int t = 0; t < 6; ++t)
    for (int i = 0; i < 40; ++i) {
      uint8_t mine[720];
      for (int k = 0; k < 720; ++k) mine[k] = static_cast<uint8_t>(k + t * 41 + i);
      same += SameBytes(w, got[t][i], mine);
      refs += got[t][i] && Refs(got[t][i]) == 1;
    }
  Check(c_fast.load() == 240 && PendingNow() == 0 && same == 240 && refs == 240 && g_fakeOffThread == 0 && CoversNow() && MissingNow().unpinned == 0,
        "vbpin warp: checked in one draw while the load runs: all fast, DCS's bytes, DCS's reference only, covered");
  Tick(1, 0, false);

  // while the render thread checks a VB it took off the list, the worker does not call it covered (review 2026-12-16)
  g_w.covered = false;
  g_checking = 1;
  const bool midway = CoversNow();
  g_checking = 0;
  Check(!midway && CoversNow(), "vbpin warp: a VB being checked right now counts as waiting");
  Tick(1, 0, false);

  // in flight: at most 64 checks in one draw; VBs waiting do not end the coverage, a slow one does
  Tick(1, 5, false), Tick(1, 6, false), Tick(1, 7, false);
  std::vector<ID3D11Buffer*> more;
  for (int i = 0; i < 100; ++i) more.push_back(MakeVb(w.d, bytes));
  Tick(1, 8, false);
  Check(CoversNow() && Armed(), "vbpin warp: VBs streamed in flight: still covered while they wait");
  Draw(w.c);
  const int left = PendingNow();
  Tick(1, 9, false), Draw(w.c);
  Check(left == 36 && PendingNow() == 0 && c_fast.load() == 340 && CoversNow(), "vbpin warp: in flight at most 64 checks in one draw");
  g_fakePolicy = 1;
  more.push_back(MakeVb(w.d, bytes));
  Tick(1, 10, true), Draw(w.c);
  {
    char line[400];
    treelim::WaitingLine(line, sizeof(line), MissingNow());
    Check(c_slow.load() == 1 && !CoversNow() && CoversLimitNow() && strstr(line, "1 of 341 billboard VBs have no fast address"),
          "vbpin warp: one slow VB ends the coverage (the spread back as today); the waiting line counts it; trees by limit goes on");
  }

  // refilled only after DCS's "simulation stopped": not in flight, not with the F10 map open (the world stands still and no
  // stop comes), not in a load or its first draws (review 2026-12-16)
  g_fakePolicy = 0;
  c_slow = 0;  // as if every VB had been fast: a slow one ends the refills too (below)
  c_others.fetch_add(kPlaces);
  auto drawAll = [&] { Arm(), Draw(w.c); };  // a draw that looks for work, whatever the worker thinks
  g_prepareWant = true;
  Tick(1, 11, false), drawAll();
  const bool flight = g_prepares.load() == 1;
  for (int i = 0; i < 6; ++i) Tick(1, 11, false), drawAll();
  Check(flight && g_prepares.load() == 1 && UsedPlaces() > kPlaces, "vbpin warp: in flight and with the F10 map open (the world stands still): no refill");
  NoteMissionEvent(2);
  Tick(1, 11, false), drawAll(), Tick(1, 11, false), drawAll();
  const bool load = g_prepares.load() == 1;
  drawAll(), Tick(1, 12, false), drawAll();  // its first draws, before and after the worker saw its first frame
  Check(load && g_prepares.load() == 1, "vbpin warp: a load, its first draws and its first frames: no refill, also with one wanted");
  g_prepareWant = false;
  NoteMissionEvent(1), NoteMissionEvent(2);  // a restart that does not pass the menus
  Tick(1, 12, false), drawAll();
  Check(g_prepares.load() == 1, "vbpin warp: stopped and loading again at once: no refill");
  Tick(1, 13, false), Tick(1, 14, false), Tick(1, 15, false);
  NoteMissionEvent(1);
  c_slow = 5;
  Tick(1, 15, false), drawAll();
  Check(g_prepares.load() == 1 && !g_prepareWant.load(), "vbpin warp: after the stop, but slow VBs have ended the coverage: no refill");
  c_slow = 0;
  Tick(1, 15, false);
  const bool armedNow = Armed();
  Draw(w.c);
  Check(armedNow && g_prepares.load() == 2 && !g_prepared.inLoad && g_prepared.fast == kPlaces && UsedPlaces() == 0 && g_bound.load() == 1 &&
            g_fakeInits == 1 && g_fakeOffThread == 0,
        "vbpin warp: after the stop: refilled in the next draw, NVAPI not bound again");
  for (int i = 0; i < 3; ++i) Tick(1, 15, false), drawAll();
  Check(g_prepares.load() == 2, "vbpin warp: ... once");
  // three whole seconds after the stop: DCS releases the old mission's buffers first; a new stop waits anew
  auto second = [&](uint64_t frames) { Tick(1, frames, false), drawAll(); };
  const auto done = [] { return static_cast<int>(g_prepares.load()); };
  uint64_t f = 15;
  auto fly = [&] {  // a load, then its mission flies
    NoteMissionEvent(2);
    for (int i = 0; i < 3; ++i) second(f);
    for (int i = 0; i < 3; ++i) second(++f);
  };
  fly();
  c_others.fetch_add(1100);
  NoteMissionEvent(1);
  second(f), second(f);
  NoteMissionEvent(1);
  for (int i = 0; i < 3; ++i) second(f);
  const bool waits = done() == 2;
  second(f);
  Check(waits && done() == 3, "vbpin warp: the refill waits three seconds after the last stop");
  fly();
  c_others.fetch_add(kShortAt);
  NoteMissionEvent(1);
  second(f);
  Check(done() == 4, "vbpin warp: ... but not when the places run short: the next load can begin within a second");
  // the old mission's stop comes after the next load's begin: that load uses places, then its mission flies
  for (const int used : {1100, kShortAt}) {
    NoteMissionEvent(2), NoteMissionEvent(1);
    c_others.fetch_add(used);
    for (int i = 0; i < 6; ++i) Tick(1, f, false);  // DCS draws nothing in a load
    drawAll();
    for (int i = 0; i < 6; ++i) second(++f);
    for (int i = 0; i < 6; ++i) second(f);  // F10, pause
    Check(done() == 4, "vbpin warp: a stop that comes during the next load does not count: no refill at the flight's first draw or later");
  }
  NoteMissionEvent(1);
  second(f);
  Check(done() == 5, "vbpin warp: ... and that mission's own stop does");
  // a stop after which world frames go on
  fly();
  NoteMissionEvent(1);
  for (int i = 0; i < 4; ++i) second(++f);
  c_others.fetch_add(kShortAt);
  for (int i = 0; i < 6; ++i) second(f);
  Check(done() == 5, "vbpin warp: world frames moving for two seconds take the stop back");
  NoteMissionEvent(1);
  second(f);
  Check(done() == 6, "vbpin warp: ... and the next stop counts again");
  fly();
  c_others.fetch_add(1100);
  NoteMissionEvent(1);
  second(++f), second(++f);  // the last frames of a mission may end after the stop
  for (int i = 0; i < 3; ++i) second(f);
  Check(done() == 7, "vbpin warp: a last frame or two after the stop do not take it back");
  NoteMissionEvent(2);
  Tick(1, f, false);
  // the load line after three quiet seconds
  for (int i = 0; i < 4; ++i) Tick(1, f, false);
  Check(g_w.base.seen == c_seen.load(), "vbpin warp: the per-load line is written after 3 quiet seconds");

  // key 0 inside the load: hook out at once, parked buffers kept until frames move; DCS's buffers stay DCS's
  b = MakeVb(w.d, bytes);
  Tick(0, f, false);
  const bool kept = !g_installed.load() && vt[kSlotCreateBuffer] == d3d11Entry && ParkedNow() > 0 && PendingNow() == 0 && Refs(b) == 1 && !Armed();
  Tick(0, f, false), Tick(0, f, false);
  const bool still = ParkedNow() > 0;
  Tick(0, f + 1, false);
  Check(kept && still && ParkedNow() == 0 && g_gap.load(),
        "vbpin warp: key 0 inside a load: hook out, the waiting reference given back, the park released when world frames move");
  Tick(1, f + 2, false);
  Check(g_installed.load() && !CoversNow(), "vbpin warp: back on: installed, but the spread keeps its hook (gap)");
  Rel(b);
  for (auto& g : got)
    for (auto*& x : g) Rel(x);
  for (auto*& x : more) Rel(x);

  // shut down inside a load with VBs waiting, armed: everything given back
  fresh();
  AtStart(1, 0), Draw(w.c);
  NoteMissionEvent(2);
  b = MakeVb(w.d, bytes);
  Tick(1, 0, false);
  const bool armed = Armed();
  Shutdown();
  Check(armed && !Armed() && ParkedNow() == 0 && PendingNow() == 0 && Refs(b) == 1 && vt[kSlotCreateBuffer] == d3d11Entry,
        "vbpin warp: shut down inside a load: both entries back, every reference given back");
  Rel(b);

  // a create or a preparation still on its way when the pin goes out: its buffer is given back, not left in a list
  fresh();
  AtStart(1, 0);
  Uninstall();
  g_mode = 1;  // the loader thread read the mode before
  {
    const D3D11_BUFFER_DESC ld{720, D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    const D3D11_SUBRESOURCE_DATA li{bytes, 0, 0};
    H_CreateBuffer(w.d, &ld, &li, &b);
  }
  g_fakePolicy = 1;
  Prepare(w.d, w.c);
  Check(b && Refs(b) == 1 && PendingNow() == 0 && ParkedNow() == 0 && g_prepared.failed && g_gap.load(),
        "vbpin warp: a create or a preparation that overtakes the hook's removal leaves no reference behind");
  Rel(b);
  // without Quad Views no world frame is ever counted: a mission's stop counts all the same
  fresh();
  AtStart(1, 0);
  Draw(w.c);
  for (uint32_t n = 1; n <= 2; ++n) {
    NoteMissionEvent(2);
    c_others.fetch_add(1100);
    for (int i = 0; i < 4; ++i) Tick(1, 0, false), Draw(w.c);
    const bool none = g_prepares.load() == n;
    NoteMissionEvent(1);
    for (int i = 0; i < 4; ++i) Tick(1, 0, false), Draw(w.c);
    Check(none && g_prepares.load() == n + 1, "vbpin warp: without Quad Views (no world frames counted): one refill after each mission");
  }
  // a late draw that claimed the work before the hook went in: the next second arms it again
  fresh();
  AtStart(1, 0);
  g_drawTaken = true;
  Tick(1, 0, false), Draw(w.c);
  Check(g_prepares.load() == 1 && !Armed(), "vbpin warp: an armed hook whose work was claimed by a late draw is armed again");

  // the claim reopened while another draw does the work: the second draw does nothing but DCS's own
  fresh();
  AtStart(1, 0);
  g_drawWork = true;
  Draw(w.c);
  const bool out = g_prepares.load() == 0 && g_fakeQueries == 0 && g_draws == 1;
  g_drawWork = false;
  Tick(1, 0, false), Draw(w.c);
  Check(out && g_prepares.load() == 1 && !g_drawWork.load() && g_workTid.load() == GetCurrentThreadId() && g_workMoved.load() == 0,
        "vbpin warp: one draw at a time does the work, also when the claim was reopened; the thread is kept for the log");
  std::thread([&] {
    Tick(1, 0, false);
    g_prepareWant = true;
    Arm();
    Draw(w.c);
  }).join();
  Check(g_workMoved.load() == 1, "vbpin warp: work on another thread than before is counted");

  // a load that runs already when the payload starts: no NVAPI bind until frames move (stale frames do not count)
  fresh();
  NoteMissionEvent(2);
  AtStart(1, 0);
  const bool held0 = g_installed.load() && g_bound.load() == 0 && !Armed();
  b = MakeVb(w.d, bytes);
  Tick(1, 7, false), Tick(1, 8, false), Tick(1, 8, false);
  const bool held = g_bound.load() == 0 && g_fakeInits == 0;
  Tick(1, 9, false), Draw(w.c);
  Check(held0 && held && g_bound.load() == 1 && c_seen.load() == 1 && PendingNow() == 0 && !CoversNow() && g_fakeOffThread == 0,
        "vbpin warp: a load already running: hook in, no bind inside it, its VB checked later, not covered");
  Rel(b);
  // the first draw comes just after the load began (DCS started with a mission): the first places are prepared all the same
  fresh();
  AtStart(1, 0);
  NoteMissionEvent(2);
  Tick(1, 0, false), Draw(w.c);
  Check(g_prepares.load() == 1 && g_prepared.inLoad && g_prepared.fast == kPlaces, "vbpin warp: the session's first places are prepared inside a load too, before any VB");
  // a load that begins while NVAPI initialises: its VB is noted and checked
  fresh(3);
  g_fakeLoadInInit = true, g_fakeLoadDev = w.d;
  AtStart(1, 0);
  g_fakeLoadInInit = false;
  Draw(w.c);
  Check(c_seen.load() == 1 && c_unseen.load() == 0 && c_fast.load() == 1 && CoversNow(), "vbpin warp: a load beginning inside the bind: its VB is noted and checked");
  // world frames or a load before the hook: not covered this session
  fresh(3);
  Tick(1, 5, false);
  b = MakeVb(w.d, bytes);
  Tick(1, 6, false), Draw(w.c);
  Check(c_fast.load() == 1 && !CoversNow(), "vbpin warp: world frames before the hook: checked, not covered");
  Rel(b);

  // the address query fails: the preparation stops, the VB is a miss, no buffer lost
  fresh(2);
  AtStart(1, 0);
  Draw(w.c);
  b = MakeVb(w.d, bytes);
  Tick(1, 0, false), Draw(w.c);
  Check(g_prepared.failed && g_prepared.made == 1 && ParkedNow() == 0 && c_failed.load() == 1 && Refs(b) == 1 && !CoversNow(),
        "vbpin warp: no GPU address: one try, the VB counts as a miss, the spread stays");
  Rel(b);
  // a driver that only gives slow places: bounded
  fresh(1);
  AtStart(1, 0), Draw(w.c);
  Check(g_prepared.made == kMaxMade && g_prepared.fast == 0 && ParkedNow() == kMaxMade, "vbpin warp: only slow places: a bounded number of tries, then stop");

  // device lost: DCS gets d3d11's own answer after one call, nothing noted; the preparation stops
  fresh();
  AtStart(1, 0);
  void* const orig = g_orig;
  g_orig = reinterpret_cast<void*>(&LostCreate);
  g_lostCalls = 0;
  HRESULT hr = S_OK;
  b = MakeVb(w.d, bytes, &hr);
  const bool one = g_lostCalls == 1 && hr == DXGI_ERROR_DEVICE_REMOVED && !b && PendingNow() == 0 && c_seen.load() == 0;
  Draw(w.c);
  g_orig = orig;
  Check(one && g_prepared.failed && g_prepared.made == 0 && g_lostCalls == 2 && g_fakeQueries == 0,
        "vbpin warp: device lost: DCS gets DEVICE_REMOVED after one call, no query, the preparation gives up");

  // refused: a single-threaded device, [D3D] SubmitThread
  fresh();
  ID3D11Device* sd = nullptr;
  ID3D11DeviceContext* sc = nullptr;
  D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_SINGLETHREADED, nullptr, 0, D3D11_SDK_VERSION, &sd, nullptr, &sc);
  AtStart(1, 0);
  // (its device table is another one; the hook is called as if it were shared)
  const D3D11_BUFFER_DESC bd{720, D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
  const D3D11_SUBRESOURCE_DATA in{bytes, 0, 0};
  if (sd) H_CreateBuffer(sd, &bd, &in, &b);
  const bool alone = b && Refs(b) == 1 && PendingNow() == 0;
  if (sc) Draw(sc);
  Tick(1, 0, false);
  Check(alone && g_refusal.load() == 1 && g_prepares.load() == 0 && g_fakeQueries == 0 && !g_installed.load(),
        "vbpin warp: a single-threaded device: its buffers untouched, the pin off for the session");
  Rel(b), Rel(sc), Rel(sd);
  fresh();
  Check(!AtStart(1, 0, true) && !g_installed.load() && g_refusal.load() == 2 && g_fakeInits == 0, "vbpin warp: [D3D] SubmitThread on: refused");
  Tick(1, 0, false, true);
  Check(!g_installed.load() && vt[kSlotCreateBuffer] == d3d11Entry, "vbpin warp: ... also later");
  // a VB of another device than the renderer's is let go unqueried
  {
    estest::Warp o;
    fresh(3);
    AtStart(1, 0);
    if (o.Make()) {
      H_CreateBuffer(o.d, &bd, &in, &b);
      Draw(w.c);
      Check(b && Refs(b) == 1 && c_foreign.load() == 1 && c_fast.load() == 0, "vbpin warp: a VB of another device: not queried, given back");
      Rel(b);
    }
  }

  // an entry missing in NVAPI: nothing stays installed
  fresh();
  g_queryOverride = &FakeQueryNoVa;
  Check(!AtStart(1, 0) && !g_installed.load() && g_bound.load() == -1 && vt[kSlotCreateBuffer] == d3d11Entry && !Armed(),
        "vbpin warp: an NVAPI entry missing: nothing installed (the spread as today)");
  // observe: nothing prepared, the stock address counted, never covered
  fresh();
  Tick(2, 0, false);
  b = MakeVb(w.d, bytes);
  Tick(2, 0, false), Draw(w.c);
  Check(c_slow.load() == 1 && g_prepares.load() == 0 && ParkedNow() == 0 && !CoversNow() && SameBytes(w, b, bytes),
        "vbpin warp: observe: the stock allocation checked (slow), nothing prepared, never covered");
  Rel(b);

  // Audit 2026-12-08 M3: off and on under a foreign hook whose original is ours: no loop, and a changed chain is refused
  fresh();
  AtStart(1, 0), Draw(w.c);
  if (void* const foreign = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE)) {
    d3ds::WriteTablePointer(&vt[kSlotCreateBuffer], foreign);
    NoteMissionEvent(2);
    Tick(0, 0, false);
    const bool beneath = !g_installed.load() && vt[kSlotCreateBuffer] == foreign && g_releaseOwed.load();
    Tick(1, 0, false);
    const bool back = g_installed.load() && vt[kSlotCreateBuffer] == foreign && g_orig == d3d11Entry;
    Tick(0, 0, false);
    d3ds::WriteTablePointer(&vt[kSlotCreateBuffer], static_cast<uint8_t*>(foreign) + 64);
    Tick(1, 0, false);
    const bool refused = !g_installed.load() && g_refused == 2 && g_releaseOwed.load() && ParkedNow() > 0;
    d3ds::WriteTablePointer(&vt[kSlotCreateBuffer], d3d11Entry);
    Shutdown();
    Check(beneath && back, "vbpin warp: off and on under a foreign hook: ours beneath it, its original still d3d11's (no loop)");
    Check(refused && ParkedNow() == 0, "vbpin warp: a changed chain is refused, the release stays owed and Shutdown does it");
    VirtualFree(foreign, 0, MEM_RELEASE);
  }

  // a fault in the render thread's part: the latch, the spread back, DCS's draw still forwarded
  fresh();
  AtStart(1, 0);
  g_getHandle = reinterpret_cast<nvva::GetHandleFn>(16);
  Draw(w.c);
  const bool latched = g_disabled.load() && c_faults.load() == 1 && g_draws == 1;
  Tick(1, 0, false);
  Check(latched && !g_installed.load() && !CoversNow(), "vbpin warp: a fault in the render thread's part: off for the session, DCS's draw forwarded");

  ResetForTests();
  g_drawSlot = nullptr, g_drawOrig = nullptr, g_queryOverride = nullptr;
  Rel(def);
  chainfast::g_privDev = savedPriv;
  Check(vt[kSlotCreateBuffer] == d3d11Entry, "vbpin warp: d3d11's entry back at the end");
}

void Run() {
  PureTests();
  WarpTests();
}

}  // namespace vbpintest
