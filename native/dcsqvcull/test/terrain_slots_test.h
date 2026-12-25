// [D3D] TerrainPrefetch (terrain_slots.h, terrain_ahead.h): what the read-ahead reads, and the one hook with several readers.
// Every record, item and material lies on pages of its own, so a read DCS's loop would not make faults and is counted.
// QV_TSLOTS_ONLY=1: only these.
#pragma once

namespace tslotstest {

// DCS's loop as TerrainRenderable::render walks it, over groups of records; `log` gets the items it draws.
struct Rig {
  static constexpr size_t kPage = 4096;
  struct Grp { uint8_t head[0x20]; uint8_t *b, *e; uint64_t tail; };
  static_assert(sizeof(Grp) == tahead::kGroupSize);
  std::vector<uint8_t*> pages;
  std::vector<Grp> groups;
  uint8_t self[0x40] = {}, ctx[0x400] = {}, skip[0x40] = {};
  static Rig* cur;
  std::vector<void*> log;
  std::vector<int> cls;
  bool nested = false;
  void (*during)(Rig&) = nullptr;

  Rig() { cur = this; }
  ~Rig() {
    for (uint8_t* p : pages) VirtualFree(p, 0, MEM_RELEASE);
  }
  // n bytes that end at a page nobody may touch
  uint8_t* End(size_t n) {
    const size_t full = (n + kPage - 1) / kPage * kPage;
    auto* p = static_cast<uint8_t*>(VirtualAlloc(nullptr, full + kPage, MEM_RESERVE, PAGE_NOACCESS));
    if (full) VirtualAlloc(p, full, MEM_COMMIT, PAGE_READWRITE);
    pages.push_back(p);
    return p + full - n;
  }
  uint8_t* Item() {  // the item's last readable byte is the end of its material pointer; the material is not readable at all
    uint8_t* it = End(0x10);
    uint8_t* mat = End(0);
    memcpy(it + 8, &mat, 8);
    return it;
  }
  void Group(const std::vector<uint8_t*>& items) {
    uint8_t* r = End(items.size() * tahead::kRecSize);
    for (size_t i = 0; i < items.size(); ++i) memcpy(r + i * tahead::kRecSize + tahead::kRecItem, &items[i], 8);
    groups.push_back(Grp{{}, r, r + items.size() * tahead::kRecSize, 0});
  }
  void Seal() {
    uint8_t* g = End(groups.size() * sizeof(Grp));
    if (!groups.empty()) memcpy(g, groups.data(), groups.size() * sizeof(Grp));
    uint8_t* e = g + groups.size() * sizeof(Grp);
    memcpy(self + 0x10, &g, 8), memcpy(self + 0x18, &e, 8);
  }
  void Skips(std::initializer_list<int> gs) {
    for (int g : gs) skip[g] = 1;
    uint8_t* p = skip;
    memcpy(ctx + tahead::kCtxSkip, &p, 8);
  }
  static void __fastcall Render(void* self, int, void* ctx, uint32_t flags) {
    Rig& r = *cur;
    if (r.during) r.during(r);
    for (size_t g = 0; g < r.groups.size(); ++g) {
      if (r.skip[g]) continue;
      const Grp& q = r.groups[g];
      for (uint8_t* p = q.b; p < q.e; p += tahead::kRecSize) {
        auto* it = tahead::Rd<uint8_t*>(p, tahead::kRecItem);
        if (!it) continue;
        void* mat = tahead::Rd<void*>(it, 8);
        const int c = it[0] & 1;  // bit 0: class, bit 1: rejected by DCS's tests
        if (it[0] & 2) continue;
        if (r.nested && r.log.empty()) {  // a render call inside an item
          r.nested = false;
          tslots::TerrHook(self, 0, ctx, flags);
        }
        (c ? tslots::ItemHook<1> : tslots::ItemHook<0>)(mat, it, ctx, self);
      }
    }
  }
  template <int C>
  static void __fastcall Draw(void*, void* item, void*, void*) { cur->log.push_back(item), cur->cls.push_back(C); }
};
Rig* Rig::cur = nullptr;

int g_renders = 0, g_items = 0;
void ObsRender(tslots::TerrFn next, void* self, int s, void* ctx, uint32_t f) { ++g_renders, next(self, s, ctx, f); }
void ObsItem(tslots::MatFn next, int cls, void* m, void* i, void* c, void* r) { g_items += 1 + cls * 100, next(m, i, c, r); }

// The fault found on 2026-12-15, planted: the price taken on the live state, and the live state cleared by the worker.
void ArmOld(const slotres::Slot s[3]) {
  using namespace tslots;
  MatFn volatile hook = ItemHook<0>;
  const MatFn keep = g_matOrig[0];
  g_matOrig[0] = &EmptyItem, g_cur.self = nullptr, g_callTid = GetCurrentThreadId();
  for (int i = 0; i < 20000; ++i) hook(nullptr, nullptr, nullptr, nullptr);
  g_matOrig[0] = keep, g_callTid = 0, g_acc[0] = g_acc[1] = Acc{};
  g_terrOrig = reinterpret_cast<TerrFn>(s[0].fn);
  g_matOrig[0] = reinterpret_cast<MatFn>(s[1].fn), g_matOrig[1] = reinterpret_cast<MatFn>(s[2].fn);
  g_frame = ~0ull, g_depth = 0, g_cur = tahead::Cursor{};
}
std::atomic<int> g_stage{0};  // 1: the call is inside the hook, 2: the reinstall is done
std::atomic<uint64_t> g_asked{0};
uint64_t g_made = 0;
void __fastcall CountDraw(void*, void*, void*, void*) { ++g_made; }
struct Held { bool draws, counts, place; };
// A render call of another thread is held inside the hook while `arm` reinstalls: once drawing items all the time, once waiting.
Held HoldDuring(void (*arm)(const slotres::Slot*)) {
  using namespace tslots;
  Held h{};
  slotres::Slot s[3];
  s[0].fn = reinterpret_cast<void*>(&Rig::Render);
  auto hold = [&](Rig& r) {
    g_stage = 0;
    std::thread t([&] {
      ptiming::g_topTid = GetCurrentThreadId();
      TerrHook(r.self, 0, r.ctx, 0);
    });
    while (g_stage.load() != 1) YieldProcessor();
    for (int i = 0; i < 20;) {  // in the drawing call only a reinstall with a draw inside counts: on a busy PC it may not run for long
      const uint64_t asked = g_asked;
      arm(s);
      i += s[1].fn != reinterpret_cast<void*>(&CountDraw) || g_asked != asked;
    }
    g_stage = 2;
    t.join();
    ptiming::g_topTid = GetCurrentThreadId();
  };
  auto clear = [&](uint32_t want) {
    g_want = want, g_fault = false, g_acc[0] = g_acc[1] = Acc{}, g_frame = ~0ull, g_cur = tahead::Cursor{}, g_depth = 0;
  };
  {
    s[1].fn = s[2].fn = reinterpret_cast<void*>(&CountDraw);
    g_matOrig[0] = g_matOrig[1] = &CountDraw, g_asked = g_made = 0;
    Rig r;
    r.Seal(), clear(WantOf(false, 16, true));
    r.during = [](Rig& q) {
      do {
        ++g_asked, ItemHook<0>(nullptr, nullptr, q.ctx, q.self);
        if (g_asked == 1000) g_stage = 1;
      } while (g_stage.load(std::memory_order_relaxed) != 2);
    };
    hold(r);
    h.draws = g_asked > 1000 && g_made == g_asked;
    h.counts = g_acc[0].items == g_asked && g_acc[0].calls == 1;
    printf("     held call: %llu items, %llu drawn\n", static_cast<unsigned long long>(g_asked), static_cast<unsigned long long>(g_made));
  }
  {
    g_matOrig[0] = &Rig::Draw<0>, g_matOrig[1] = &Rig::Draw<1>;
    s[1].fn = reinterpret_cast<void*>(&Rig::Draw<0>), s[2].fn = reinterpret_cast<void*>(&Rig::Draw<1>);
    Rig r;
    r.Group({r.Item(), r.Item(), r.Item()}), r.Seal(), clear(WantOf(true, 16, true));
    r.during = [](Rig&) {
      g_stage = 1;
      while (g_stage.load() != 2) YieldProcessor();
    };
    hold(r);
    h.place = g_acc[1].st.steps == 3 && !g_acc[1].st.lost && r.log.size() == 3 && g_depth == 0 && !g_callTid.load() && !g_inHook.load();
  }
  clear(0);
  return h;
}

// The uninstall before 2026-12-15, planted: it read the slots unguarded. True: it faulted.
bool UnhookOldFaults() {
  using namespace tslots;
  __try {
    for (int i = 0; i < 3; ++i)
      if (tslots::g_slots[i].slot && *tslots::g_slots[i].slot == kHooks[i]) UnhookSlot(tslots::g_slots[i].slot, tslots::g_slots[i].fn);
    return false;
  } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
    return true;
  }
}
// The payload stops with a call held inside the hook and the slots' module really unloaded: a private copy of a system DLL.
void ModuleGone() {
  using namespace tslots;
  wchar_t sys[MAX_PATH] = {}, tmp[MAX_PATH] = {};
  GetSystemDirectoryW(sys, MAX_PATH), GetTempPathW(MAX_PATH, tmp);
  const std::wstring copy = std::wstring(tmp) + L"dcsqv_tslots_" + std::to_wstring(GetCurrentProcessId()) + L".dll";
  HMODULE m = CopyFileW((std::wstring(sys) + L"\\version.dll").c_str(), copy.c_str(), FALSE)
                  ? LoadLibraryExW(copy.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES) : nullptr;
  Check(m != nullptr, "terrain slots: a private module to unload");
  if (!m) return;
  auto** q = reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(m) + 0x1000);
  auto put = [&](void** at) {
    for (int i = 0; i < 3; ++i) tslots::g_slots[i] = slotres::Slot{}, tslots::g_slots[i].slot = at + i, HookSlot(at + i, kHooks[i], &tslots::g_slots[i].fn);
  };
  void* const was[3] = {q[0], q[1], q[2]};
  g_want = 0, g_obs = nullptr, put(q);
  const bool in = Installed() && tslots::Held();
  Uninstall();
  Check(in && !Installed() && q[0] == was[0] && q[1] == was[1] && q[2] == was[2], "terrain slots: module loaded: every slot gets its function back");
  {
    const Pin pin(q);
    FreeLibrary(m);  // DCS lets go during an install
    Check(pin.m[0] == m && *q == was[0] && tslots::Free(0, q) && LoadLibraryExW(copy.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES) == m,
          "terrain slots: a module DCS lets go during an install stays until the install is done");
  }
  put(q);
  DWORD old;
  VirtualProtect(q, 24, PAGE_READWRITE, &old), q[1] = &g_stage;  // another part's, or another image's word
  Uninstall();
  Check(q[0] == was[0] && q[1] == &g_stage && q[2] == was[2], "terrain slots: a slot that does not hold this hook is left alone");
  put(q);
  Rig r;
  r.Group({r.Item()}), r.Seal();
  r.during = [](Rig&) {
    g_stage = 1;
    while (g_stage.load() != 2) YieldProcessor();
  };
  g_stage = 0, g_terrOrig = &Rig::Render, g_matOrig[0] = &Rig::Draw<0>;
  std::thread t([&] { TerrHook(r.self, 0, r.ctx, 0); });
  while (g_stage.load() != 1) YieldProcessor();
  FreeLibrary(m), DeleteFileW(copy.c_str());
  MEMORY_BASIC_INFORMATION mb{};
  const bool gone = VirtualQuery(q, &mb, sizeof(mb)) && mb.State == MEM_FREE;
  const bool planted = UnhookOldFaults();
  const bool unread = !tslots::Free(0, q) && !Pin(q).m[0];
  const bool stillIn = Installed() && !tslots::Held();
  Uninstall();
  const bool out = !Installed() && g_inHook.load() == 1;
  g_stage = 2, t.join();
  Check(gone && planted, "terrain slots: module unloaded: the planted old uninstall faults");
  Check(unread, "terrain slots: module unloaded: its slot is neither read nor called free");
  Check(stillIn && out && r.log.size() == 1 && !g_inHook.load(), "terrain slots: module unloaded with a call held inside: the slots are given up, the call ends as it should");
}

// [Diag] TerrainItems taken out while a call is held inside its observer: what the call can still use stays until it has left.
struct FakeDev {
  void** vt;
  int released = 0;
  static HRESULT __stdcall Qi(void*, const IID&, void**) { return E_NOINTERFACE; }
  static ULONG __stdcall Add(void*) { return 2; }
  static ULONG __stdcall Rel(void* o) { return ++static_cast<FakeDev*>(o)->released, 1; }
};
void ItemsOldUninstall() {  // before 2026-12-15, planted: the answer of RemoveObserver not looked at
  titem::g_on = false;
  tslots::RemoveObserver(&titem::kObserver, 50);
  for (int i = 0; i < 50 && titem::g_inHook.load() != 0; ++i) Sleep(1);
  titem::ReleaseBuffers();
  if (titem::g_dev) titem::g_dev->Release(), titem::g_dev = nullptr;
}
void ItemsLeave() {
  using namespace tslots;
  void* vt[3] = {reinterpret_cast<void*>(&FakeDev::Qi), reinterpret_cast<void*>(&FakeDev::Add), reinterpret_cast<void*>(&FakeDev::Rel)};
  void* page[3] = {};
  const DWORD rt = dpass::g_rt.load();
  auto held = [&](auto&& out) {  // the observer and the three slots in, a call held, `out` run, the call let go
    FakeDev d{vt};
    for (int i = 0; i < 3; ++i) page[i] = kHooks[i], tslots::g_slots[i] = slotres::Slot{}, tslots::g_slots[i].slot = page + i, tslots::g_slots[i].fn = &g_stage;
    g_want = 0, g_obs = &titem::kObserver, titem::g_dev = reinterpret_cast<ID3D11Device*>(&d), titem::g_on = true;
    Rig r;
    r.Group({r.Item()}), r.Seal();
    r.during = [](Rig&) {
      g_stage = 1;
      while (g_stage.load() != 2) YieldProcessor();
    };
    g_stage = 0, g_terrOrig = &Rig::Render, g_matOrig[0] = &Rig::Draw<0>;
    std::thread t([&] {
      dpass::g_rt = GetCurrentThreadId();
      TerrHook(r.self, 0, r.ctx, 0);
    });
    while (g_stage.load() != 1) YieldProcessor();
    const bool ok = out(d, [&] { g_stage = 2, t.join(); }) && r.log.size() == 1;
    titem::g_dev = nullptr, titem::g_on = false;
    return ok;
  };
  const bool old = held([](FakeDev& d, auto&& go) {
    ItemsOldUninstall();
    const bool early = d.released == 1 && titem::g_inHook.load() == 1;
    return go(), early;
  });
  g_obs = nullptr;
  const bool now = held([&](FakeDev& d, auto&& go) {
    bool ok = !titem::Uninstall(50) && titem::g_leaving && !d.released && titem::g_dev && !g_obs.load() && titem::Install(1e9) != "";
    ok = ok && !d.released;
    go();
    return titem::Uninstall(500) && ok && !titem::g_leaving && d.released == 1 && !titem::g_dev && !Installed() && page[0] == &g_stage;
  });
  dpass::g_rt = rt;
  Check(old, "terrain items: the planted old uninstall releases the device under a call that is still in");
  Check(now, "terrain items: with a call still in nothing is released or installed; it goes once the call has left");
}

void Run() {
  using namespace tslots;
  printf("terrain item slots (read-ahead, one hook):\n");
  const DWORD topTid = ptiming::g_topTid.load();
  const uint64_t frames = perfgov::g_frames.load();
  ptiming::g_topTid = GetCurrentThreadId();
  g_terrOrig = &Rig::Render, g_matOrig[0] = &Rig::Draw<0>, g_matOrig[1] = &Rig::Draw<1>;
  auto start = [&](uint32_t want) {
    g_want = want, g_fault = false, g_acc[0] = g_acc[1] = Acc{}, g_frame = ~0ull, g_cur = tahead::Cursor{};
  };
  auto call = [&](Rig& r, DWORD = 0) { TerrHook(r.self, 0, r.ctx, 0); };

  Check(!Config{}.terrainPrefetch && Config{}.terrainPrefetchSpanSec == 0 && Config{}.terrainPrefetchAhead == 16 && !Installed() && !g_want.load(),
        "terrain slots: both keys 0 by default, nothing hooked");
  Tick(false, 16, 0, 1e9);
  Check(!Installed() && !g_want.load(), "terrain slots: keys 0: the worker's tick installs nothing");

  bool clean = true, drew = true;
  for (int ahead : {1, 2, 3, 8, 16, 32}) {
    for (int n : {0, 1, 2, 5, 40}) {
      Rig r;
      std::vector<uint8_t*> v;
      for (int i = 0; i < n; ++i) v.push_back(r.Item()), v.back()[0] = static_cast<uint8_t>(i & 1);
      r.Group(v), r.Group({}), r.Group(v);
      r.Seal();
      start(WantOf(true, ahead, true));
      call(r);
      clean = clean && !g_fault.load() && g_acc[1].st.lost == 0 && g_acc[1].st.steps == static_cast<uint64_t>(2 * n) &&
              g_acc[1].st.hinted == static_cast<uint64_t>(n ? 2 * (n - 1) : 0);
      drew = drew && r.log.size() == static_cast<size_t>(2 * n) && g_acc[1].items == static_cast<uint64_t>(2 * n) && g_acc[1].calls == 1;
      for (int i = 0; i < n; ++i) drew = drew && r.log[i] == v[i] && r.cls[i] == (i & 1);
    }
  }
  Check(clean, "terrain slots: empty list, one item, many: each later item asked for once, no read past a list's end or behind an item's material");
  Check(drew, "terrain slots: DCS's draws unchanged: same items, order and class");
  {
    Rig r;  // no group at all
    r.Seal(), start(WantOf(true, 16, true)), call(r);
    Check(!g_fault.load() && g_acc[1].calls == 1 && g_acc[1].items == 0, "terrain slots: a call without groups");
  }
  {
    Rig r;
    uint8_t *a = r.Item(), *b = r.Item(), *c = r.Item(), *d = r.Item(), *dead = r.End(0);
    c[0] = 2;  // rejected by DCS after reading its material pointer
    r.Group({nullptr, a, nullptr, nullptr, c, b}), r.Group({dead, dead}), r.Group({d, nullptr});
    r.Seal(), r.Skips({1});
    start(WantOf(true, 16, true)), call(r);
    Check(!g_fault.load() && g_acc[1].st.lost == 0 && r.log == std::vector<void*>({a, b, d}) && g_acc[1].st.hinted == 2,
          "terrain slots: null items passed over, a group DCS skips never read, a rejected item kept in step");
  }
  {
    Rig r;
    uint8_t *a = r.Item(), *b = r.Item();
    r.Group({a, b}), r.Seal();
    start(WantOf(true, 16, true)), r.nested = true, call(r);
    Check(!g_fault.load() && g_acc[1].st.lost == 0 && r.log.size() == 4 && g_acc[1].calls == 1 && !g_cur.self && !g_callTid.load(),
          "terrain slots: a render call inside another keeps both places; timed once");
  }
  {
    Rig r;
    uint8_t* a = r.Item();
    r.Group({a, r.End(0), a}), r.Seal();  // DCS itself would fault on the second: only here to see the guard
    start(WantOf(true, 4, true));
    r.ctx[0] = 0, tahead::Begin(g_cur, r.self);
    const bool ok = StepGuarded(g_cur, a, r.ctx, 4, g_acc[1].st);
    tahead::Begin(g_cur, r.self), g_use = WantOf(true, 4, true), g_callTid = GetCurrentThreadId();
    const bool ok2 = StepGuarded(g_cur, a, r.ctx, 1, g_acc[1].st);
    ItemHook<0>(nullptr, reinterpret_cast<void*>(8), r.ctx, r.self);
    g_callTid = 0;
    Check(ok && ok2 && g_acc[1].st.lost + g_fault.load() >= 1, "terrain slots: an item not in the list ends the read-ahead of that call");
    Rig q;
    q.Group({q.Item()}), q.Seal();
    uint8_t* bad = reinterpret_cast<uint8_t*>(64);
    memcpy(q.self + 0x10, &bad, 8);
    g_fault = false, tahead::Begin(g_cur, q.self), g_callTid = GetCurrentThreadId();
    ItemHook<0>(nullptr, nullptr, q.ctx, q.self);
    g_callTid = 0;
    Check(g_fault.load() && !g_cur.self && q.log.size() == 1, "terrain slots: a failed read turns it off, DCS's draw is still made");
  }
  {  // both keys off, another thread, and the OFF side of an A/B
    Rig r;
    uint8_t *a = r.Item(), *b = r.Item();
    r.Group({a, b}), r.Seal();
    start(0), call(r);
    const bool none = r.log.size() == 2 && !g_acc[0].frames && !g_acc[1].frames && !g_acc[0].items;
    start(WantOf(true, 16, true));
    ptiming::g_topTid = 1, call(r), ptiming::g_topTid = GetCurrentThreadId();
    Check(none && r.log.size() == 4 && !g_acc[1].frames, "terrain slots: wanted by nobody, or on another thread: DCS's call and nothing else");
    start(WantOf(false, 16, true)), call(r);
    const bool off = g_acc[0].items == 2 && g_acc[0].calls == 1 && g_acc[0].ticks && !g_acc[0].st.steps && !g_acc[1].frames;
    perfgov::g_frames.fetch_add(1);
    g_want = WantOf(true, 16, true), call(r), call(r);
    Check(off && g_acc[1].frames == 1 && g_acc[1].calls == 2 && g_acc[1].items == 4 && g_acc[1].st.steps == 4 && g_acc[0].items == 2,
          "terrain slots: off side timed and counted the same way without a step; the sides never mix");
    r.during = [](Rig&) { g_want = WantOf(false, 16, true); };  // the key changes inside a call
    perfgov::g_frames.fetch_add(1), call(r);
    Check(g_acc[1].items == 6 && g_acc[1].st.steps == 6, "terrain slots: a changed key waits for the next frame");
  }
  {
    Rig r;
    uint8_t *a = r.Item(), *b = r.Item();
    b[0] = 1, r.Group({a, b}), r.Seal();
    static const Observer o = {"test", &ObsRender, &ObsItem}, o2 = {"second", &ObsRender, &ObsItem};
    start(WantOf(true, 16, true)), g_obs = &o, call(r);
    const std::string second = SetObserver(&o2);
    Check(g_renders == 1 && g_items == 102 && r.log.size() == 2 && g_acc[1].st.steps == 2, "terrain slots: an observer and the read-ahead on one hook, each item drawn once");
    Check(second == "the terrain item slots are watched by test" && g_obs.load() == &o, "terrain slots: a second observer is refused by name");
    Check(RemoveObserver(&o2) && g_obs.load() == &o && RemoveObserver(&o) && !g_obs.load(), "terrain slots: only its owner takes an observer out");
  }
  {
    const Held old = HoldDuring(&ArmOld), now = HoldDuring(&Arm);
    Check(!old.draws && !old.counts && !old.place, "terrain slots: the planted fault is caught: draws lost, counts and place in the list gone");
    Check(now.draws, "terrain slots: a call held inside the hook during a reinstall makes every draw");
    Check(now.counts && now.place, "terrain slots: and keeps its counts, its place in the list and the call depth");
    Rig r;
    r.Group({r.Item()}), r.Seal(), start(WantOf(true, 16, true)), call(r);
    g_swapDone = true, g_reset = true, call(r);
    const bool waits = g_reset.load() && g_acc[1].calls == 2;
    perfgov::g_frames.fetch_add(1), call(r);
    Check(waits && !g_reset.load() && !g_swapDone.load() && g_acc[1].frames == 1 && g_acc[1].calls == 1,
          "terrain slots: keys on again: the render thread drops the old counts itself, at a frame's start");
  }
  ModuleGone();
  ItemsLeave();
  g_want = WantOf(true, 16, true);
  qvexit::g_exiting = true;
  tslots::Quiesce(), tslots::Tick(true, 16, 5, 1e9);
  const std::string closing = tslots::Install(), items = titem::Install(1e9);
  tslots::Publish(5), titem::Publish();
  const bool late = !g_want.load() && !titem::g_on.load();
  qvexit::g_exiting = false;
  Check(late, "terrain slots: a key taken up just as DCS closes is put back at once");
  Check(!g_want.load() && !Installed() && closing == "DCS is closing" && !items.empty(), "terrain slots: once DCS closes nothing is wanted, read ahead or hooked any more");
  Acc a[2];
  a[0].frames = 10, a[0].calls = 100, a[0].items = 82700, a[0].ticks = 40000000;
  a[1] = a[0], a[1].ticks = 35000000, a[1].st.steps = 82700, a[1].st.hinted = 80000;
  const auto l = FormatLines(a, 5, 16, 1e9, 2.5, nullptr, false);
  Check(l.size() == 2 && l[0] == "terrain span: on=0 ahead=0 sec=5.0 frames=10 calls=10.00 items=8270.0 span_ms=4.0000 steps=0.0 asked=0.0 lost=0 hook_ns=2.50 observer=- fault=0" &&
            l[1].find("on=1 ahead=16") != std::string::npos && l[1].find(" span_ms=3.5000 steps=8270.0 asked=8000.0 ") != std::string::npos,
        "terrain slots: lines, per frame");
  const double h = HookTicks() * 1e9 / (g_tscHz > 0 ? g_tscHz : 4.7e9);
  printf("     the item hook: %.2f ns a call\n", h);
  Check(h >= 0 && h < 1000 && g_matOrig[0] == &Rig::Draw<0>, "terrain slots: the hook's own price is measured and leaves nothing behind");
  g_want = 0, g_fault = false, g_terrOrig = nullptr, g_matOrig[0] = g_matOrig[1] = nullptr, g_acc[0] = g_acc[1] = Acc{}, g_frame = ~0ull, g_use = 0;
  ptiming::g_topTid = topTid, perfgov::g_frames = frames;
}

}  // namespace tslotstest
