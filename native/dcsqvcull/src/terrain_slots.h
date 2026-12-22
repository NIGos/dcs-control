// One owner for the three terrain item slots of DCS's render thread: TerrainRenderable vt[6] (render: one view's item
// loop), MetaMaterial vt[8] and MetaMaterial_Instancer2 vt[8] (one item's draw). A slot takes one hook; everything here that
// wants one goes through this hook. Found by RTTI name and masked hash (resolve/manifest_gen.h kLeverTerrainItems).
//
//   [D3D] TerrainPrefetch=1        (default 0, live) the next items of the list are asked for ahead of DCS (terrain_ahead.h):
//                                  prefetch instructions only, no write, no call or argument changed, so the same image
//   [D3D] TerrainPrefetchAhead=N   (1..32, default 16) items ahead: bench, cold lists, 61-69 ns an item at every N when all items are
//                                  drawn, but only 8 and 16 gain when most are rejected (result-2026-12-15-prefetch-loop.txt)
//   [D3D] TerrainPrefetchSpanSec=N (default 0, live, measure only) the item loops' time a frame, a line every N s, with the hooks in
//                                  for TerrainPrefetch 0 as well: both sides of an A/B then pay the hook and the clock. What the
//                                  hook costs is measured at install (hook_ns) and charged by the reader.
//   observer                       one at a time, wrapped around the same two calls: terrain_items.h, and the terrain census
//                                  (terrain_hold.h on dev/terrain-workers). SetObserver refuses a second one. A read-only census may stand in for
//                                  the one that is in and call it (Observer::over, Swap): still one pointer, and the same path once it is back.
// With both keys 0 and no observer nothing is installed. A fault while reading ahead turns it off for the session.
//
// Order: the observer is outside, the read-ahead just before DCS's own call; an item's read-ahead is made before the observer
// sees the item, so an observer's clock around one item never holds it (its clock around the whole loop does).
// Worker thread: SetObserver, Tick, Uninstall. Included once from main.cpp (main/features.inc) before terrain_items.h, inside
// its anonymous namespace.
#pragma once

#include "terrain_ahead.h"

namespace tslots {

using TerrFn = void(__fastcall*)(void* self, int shading, void* ctx, uint32_t flags);
using MatFn = void(__fastcall*)(void* mat, void* item, void* ctx, void* renderable);

// Each must call `next` exactly once with the arguments it was given; only empty_item_skip.h may leave it out (measure only). cls: 0 MetaMaterial, 1 Instancer2.
struct Observer {
  const char* name;
  void (*render)(TerrFn next, void* self, int shading, void* ctx, uint32_t flags);
  void (*item)(MatFn next, int cls, void* mat, void* item, void* ctx, void* renderable);
  const Observer* over = nullptr;  // the observer this one calls and stands in for (terrain_hold_ride.h): what takes that one out takes this one out
};

TerrFn g_terrOrig = nullptr;
MatFn g_matOrig[2] = {};
slotres::Slot g_slots[3];  // terr, mat, inst; set while installed
std::atomic<const Observer*> g_obs{nullptr};
std::atomic<int> g_inHook{0};

// Wanted by the worker: bit 0 read ahead, bit 1 time the loops, bits 8.. items ahead. 0: both off.
std::atomic<uint32_t> g_want{0};
std::atomic<bool> g_fault{false};
constexpr uint32_t kOn = 1, kTime = 2;
inline uint32_t WantOf(bool on, int ahead, bool time) {
  const int a = ahead < 1 ? 1 : ahead > tahead::kMaxAhead ? tahead::kMaxAhead : ahead;
  return (on ? kOn : 0) | (time ? kTime : 0) | static_cast<uint32_t>(a) << 8;
}

struct Acc {  // of the frames in one state
  uint64_t frames = 0, calls = 0, items = 0, ticks = 0;
  tahead::Stats st;
};
// render thread
Acc g_acc[2];  // read-ahead off, on
uint32_t g_use = 0;
uint64_t g_frame = ~0ull;
int g_depth = 0;
tahead::Cursor g_cur;
std::atomic<DWORD> g_callTid{0};  // the thread inside a watched loop, 0 outside
// worker handshake (as terrain_items.h)
std::atomic<bool> g_swapReq{false}, g_swapDone{false};
Acc g_taken[2];
double g_hookTicks = 0;
// Set by the worker when the keys turn on: the render thread drops what it counted before. A call of DCS can still be inside the
// hook at any install (ReleaseIfIdle waits only so long), so the worker never writes the render thread's own state.
std::atomic<bool> g_reset{false};

void NewFrame(uint64_t fc, uint32_t want) {
  if (g_reset.load(std::memory_order_relaxed)) {
    g_acc[0] = g_acc[1] = Acc{};
    g_swapDone.store(false, std::memory_order_relaxed);
    g_reset.store(false, std::memory_order_release);
  }
  if (g_swapReq.load(std::memory_order_acquire) && !g_swapDone.load(std::memory_order_relaxed)) {
    for (int i = 0; i < 2; ++i) g_taken[i] = g_acc[i], g_acc[i] = Acc{};
    g_swapDone.store(true, std::memory_order_release);
  }
  g_frame = fc, g_use = want;  // one state from here to the next boundary
  ++g_acc[g_use & kOn].frames;
}

// False: a read failed; the caller turns the read-ahead off.
__declspec(noinline) bool StepGuarded(tahead::Cursor& cur, const void* item, const void* ctx, size_t ahead, tahead::Stats& st) {
  __try {
    tahead::Step(cur, item, ctx, ahead, st);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

void __fastcall TerrBase(void* self, int shading, void* ctx, uint32_t flags) {
  const DWORD tid = GetCurrentThreadId();
  const uint32_t want = g_want.load(std::memory_order_relaxed);
  if (!(want & (kOn | kTime)) || tid != ptiming::g_topTid.load(std::memory_order_relaxed)) return g_terrOrig(self, shading, ctx, flags);
  const uint64_t fc = perfgov::g_frames.load(std::memory_order_relaxed);
  if (fc != g_frame && g_depth == 0) NewFrame(fc, want);
  const tahead::Cursor outer = g_cur;
  if ((g_use & kOn) && !g_fault.load(std::memory_order_relaxed))
    tahead::Begin(g_cur, self);
  else
    g_cur.self = nullptr;
  if (g_depth++ == 0) {
    g_callTid.store(tid, std::memory_order_relaxed);
    const uint64_t t0 = (g_use & kTime) ? __rdtsc() : 0;
    g_terrOrig(self, shading, ctx, flags);
    Acc& a = g_acc[g_use & kOn];
    if (g_use & kTime) a.ticks += __rdtsc() - t0;
    ++a.calls;
    g_callTid.store(0, std::memory_order_relaxed);
  } else {
    g_terrOrig(self, shading, ctx, flags);
  }
  --g_depth;
  g_cur = outer;
}
void __fastcall TerrHook(void* self, int shading, void* ctx, uint32_t flags) {
  g_inHook.fetch_add(1);  // before g_obs is read: Drain waits for this
  if (const Observer* o = g_obs.load())
    o->render(&TerrBase, self, shading, ctx, flags);
  else
    TerrBase(self, shading, ctx, flags);
  g_inHook.fetch_sub(1);
}

// The item hook over the state it is given: the live one for DCS, a separate one to price it (HookTicks). Static addresses both
// times, so the same code is priced.
template <int kCls, MatFn (&Orig)[2], std::atomic<DWORD>& Tid, Acc (&A)[2], uint32_t& Use, tahead::Cursor& Cur, std::atomic<const Observer*>& Obs>
void __fastcall ItemBody(void* mat, void* item, void* ctx, void* r) {
  const DWORD in = Tid.load(std::memory_order_relaxed);
  if (in && in == GetCurrentThreadId()) {
    Acc& a = A[Use & kOn];
    ++a.items;
    if (Cur.self && !StepGuarded(Cur, item, ctx, Use >> 8, a.st)) Cur.self = nullptr, g_fault = true;
  }
  if (const Observer* o = Obs.load(std::memory_order_acquire)) return o->item(Orig[kCls], kCls, mat, item, ctx, r);
  Orig[kCls](mat, item, ctx, r);
}
template <int kCls>
constexpr MatFn ItemHook = &ItemBody<kCls, g_matOrig, g_callTid, g_acc, g_use, g_cur, g_obs>;

void* const kHooks[3] = {reinterpret_cast<void*>(&TerrHook), reinterpret_cast<void*>(ItemHook<0>), reinterpret_cast<void*>(ItemHook<1>)};

// Keeps the modules of some addresses loaded while an install reads and writes their slots; one that is gone already stays gone.
struct Pin {
  HMODULE m[3] = {};
  explicit Pin(const void* a, const void* b = nullptr, const void* c = nullptr) {
    const void* at[3] = {a, b, c};
    for (int i = 0; i < 3; ++i)
      if (at[i] && !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, static_cast<LPCWSTR>(at[i]), &m[i])) m[i] = nullptr;
  }
  ~Pin() {
    for (HMODULE h : m)
      if (h) FreeLibrary(h);
  }
  Pin(const Pin&) = delete;
  Pin& operator=(const Pin&) = delete;
};
// The slot still holds `what`; false too when its module is gone. Guarded: a tick long after the install must not fault on it.
bool Holds(void** slot, void* what) {
  void* now = nullptr;
  return slot && allocslab::ReadBytes(slot, &now, sizeof(now)) && now == what;
}
// The slot's module is no longer loaded, or loaded anew at the same place with DCS's function in the slot: DCS dropped the terrain on
// leaving the mission. Nobody took the slot.
bool Unloaded(const slotres::Slot& s) {
  void* now = nullptr;
  return s.slot && (!allocslab::ReadBytes(s.slot, &now, sizeof(now)) || now == s.fn);
}
// Free for this hook: as far as the registry knows nobody else is in it.
inline bool Free(int i, void** slot) {
  void* now = nullptr;
  return slot && allocslab::ReadBytes(slot, &now, sizeof(now)) && (now == kHooks[i] || now == SlotOriginal(slot));
}
// Before a write, in the running DCS: DCS's verified function is in it, or this hook already. SlotOriginal alone does not say that: for
// a slot nobody registered it is whatever the slot holds, also a hook of somebody else, which would then be passed by.
inline bool Clean(const slotres::Slot (&s)[3]) {
  for (int i = 0; i < 3; ++i)
    if (!Holds(s[i].slot, s[i].fn) && !Holds(s[i].slot, kHooks[i])) return false;
  return true;
}

// The three slots in engine `e` for image etg. nullptr, else why not.
const char* ResolveIn(resolve::Engine& e, const uint8_t* etg, slotres::Slot out[3], std::string* keep) {
  namespace rg = resolve::gen;
  const uint8_t* bases[rg::kModuleCount] = {};
  bases[rg::kedterrainGraphics41] = etg;
  if (const char* why = slotres::Lever(e, rg::kLeverTerrainItems, bases, keep)) return why;
  const uint16_t deps[3] = {rg::ETG_terrRender, rg::ETG_metaMaterialRender, rg::ETG_instancerRender};
  for (int i = 0; i < 3; ++i) {
    out[i] = slotres::At(e, etg, deps[i]);
    if (!out[i].ok()) return "a terrain item slot has no write grant";
    if (!Free(i, out[i].slot)) return "a terrain item slot is hooked already";
  }
  return nullptr;
}

// What the item hook adds to one call, read-ahead off: around an empty function, against the empty function (best of 5 runs of
// 2000). On a state of its own: nothing a live call uses is read or written, so a call still inside the hook makes its draw.
MatFn g_priceOrig[2] = {};
std::atomic<DWORD> g_priceTid{0};
Acc g_priceAcc[2];
uint32_t g_priceUse = 0;
tahead::Cursor g_priceCur;
std::atomic<const Observer*> g_priceObs{nullptr};
volatile int g_emptySink = 0;
__declspec(noinline) void __fastcall EmptyItem(void*, void*, void*, void*) { g_emptySink = 0; }
double HookTicks() {
  MatFn volatile fn = &EmptyItem, hook = &ItemBody<0, g_priceOrig, g_priceTid, g_priceAcc, g_priceUse, g_priceCur, g_priceObs>;
  g_priceOrig[0] = fn, g_priceTid = GetCurrentThreadId();
  double best = 1e30;
  for (int rep = 0; rep < 5; ++rep) {
    const uint64_t a = __rdtsc();
    for (int i = 0; i < 2000; ++i) hook(nullptr, nullptr, nullptr, nullptr);
    const uint64_t b = __rdtsc();
    for (int i = 0; i < 2000; ++i) fn(nullptr, nullptr, nullptr, nullptr);
    const uint64_t c = __rdtsc();
    best = (std::min)(best, (static_cast<double>(b - a) - static_cast<double>(c - b)) / 2000.0);
  }
  return best > 0 ? best : 0.0;
}

bool Installed() { return g_slots[0].slot != nullptr; }
bool Held() {  // every slot still has this hook
  for (int i = 0; i < 3; ++i)
    if (!Holds(g_slots[i].slot, kHooks[i])) return false;
  return true;
}
bool Gone() {
  for (int i = 0; i < 3; ++i)
    if (Unloaded(g_slots[i])) return true;
  return false;
}
// Every render call through the hook has left. False: one is still in after waitMs.
bool Drain(int waitMs) {
  for (int i = 0; g_inHook.load(); ++i) {
    if (i >= waitMs) return false;
    Sleep(1);
  }
  Sleep(20);  // an item call outside a render call, or a thread between the slot read and the count
  return true;
}
// DCS can have unloaded the module since (no reference of ours keeps it: ours could be the last, and DCS's unload code would run on
// our thread). A slot is written only while it reads as this hook: no other image at that address can hold that value. The write is
// guarded too (the loader's registry, UnhookSlot), for an unload between the two.
void Unhook() {
  int gone = 0;
  for (int i = 0; i < 3; ++i) {
    void* now = nullptr;
    if (Holds(g_slots[i].slot, kHooks[i])) UnhookSlot(g_slots[i].slot, g_slots[i].fn);  // else another part's now
    else if (g_slots[i].slot && !allocslab::ReadBytes(g_slots[i].slot, &now, sizeof(now))) ++gone;
    g_slots[i] = slotres::Slot{};
  }
  if (gone) Log("terrain slots: the terrain module is no longer loaded: %d of 3 slots given up, not written", gone);
}
// False: not written, or another hook came in since the check. Unhook puts back what was taken out.
bool Take(int i, const slotres::Slot& s) {
  void* was = nullptr;
  if (qvexit::g_exiting.load()) return false;  // DCS is closing
  if (!slotres::Hook(s, kHooks[i], &was)) return false;
  g_slots[i] = s, g_slots[i].fn = was;
  return was == s.fn;
}
// All of an install but the slot writes. Safe with a call still inside from before, also one between the slot read and its original:
// DCS's functions are where they were, so nothing is written. Another address means the module was unloaded and no call is left in it.
void Arm(const slotres::Slot s[3]) {
  g_hookTicks = HookTicks();
  auto put = [](auto& at, void* fn) {
    if (reinterpret_cast<void*>(at) != fn) at = reinterpret_cast<std::decay_t<decltype(at)>>(fn);
  };
  put(g_terrOrig, s[0].fn), put(g_matOrig[0], s[1].fn), put(g_matOrig[1], s[2].fn);
}
std::string Install() {
  if (Installed()) return "";
  if (qvexit::g_exiting.load()) return "DCS is closing";
  auto* etg = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"));
  if (!etg) return "edterrainGraphics41.dll not loaded";
  const Pin pin(etg);
  if (!pin.m[0]) return "the terrain module is being unloaded";
  slotres::Slot s[3];
  std::string keep;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    if (const char* why = ResolveIn(resolve::payload::Get(), etg, s, &keep)) return why;
  }
  if (!Clean(s)) return "a terrain item slot does not hold DCS's verified function";
  Arm(s);
  for (int i = 0; i < 3; ++i) {
    if (!Take(i, s[i])) {
      Unhook();
      return "a vtable slot could not be written, or changed meanwhile";
    }
  }
  return "";
}
// Hooks out when neither the keys nor an observer need them.
void ReleaseIfIdle() {
  if (!Installed() || g_obs.load() || g_want.load()) return;
  Unhook();
  Drain(500);
  g_swapReq = g_swapDone = false;
}

// "" or why not. After RemoveObserver returns true no call of the observer is running.
std::string SetObserver(const Observer* o) {
  const Observer* now = g_obs.load();
  if (now && now != o) return std::string("the terrain item slots are watched by ") + now->name;
  const std::string why = Install();
  if (why.empty()) g_obs = o;
  return why;
}
bool Swap(const Observer* from, const Observer* to) { return g_obs.compare_exchange_strong(from, to); }  // a call already inside goes on with either
bool RemoveObserver(const Observer* o, int waitMs = 500) {
  if (const Observer* now = g_obs.load(); now && (now == o || now->over == o)) g_obs = nullptr;
  if (!Installed()) return !g_inHook.load() || Drain(waitMs);  // a Tick may have taken the hooks out while a call was still in
  const bool out = Drain(waitMs);
  if (out) ReleaseIfIdle();
  return out;
}

// Lines for readout_tprefetch.py, one per state that had frames.
std::vector<std::string> FormatLines(const Acc a[2], double sec, int ahead, double tscHz, double hookTicks, const char* obs, bool fault) {
  std::vector<std::string> out;
  char b[400];
  for (int i = 0; i < 2; ++i) {
    if (!a[i].frames) continue;
    const double f = static_cast<double>(a[i].frames), n = tscHz > 0 ? 1e9 / tscHz : 0;
    snprintf(b, sizeof(b),
             "terrain span: on=%d ahead=%d sec=%.1f frames=%llu calls=%.2f items=%.1f span_ms=%.4f steps=%.1f asked=%.1f lost=%llu "
             "hook_ns=%.2f observer=%s fault=%d",
             i, i ? ahead : 0, sec, static_cast<unsigned long long>(a[i].frames), a[i].calls / f, a[i].items / f, a[i].ticks * n / 1e6 / f,
             a[i].st.steps / f, a[i].st.hinted / f, static_cast<unsigned long long>(a[i].st.lost), hookTicks * n, obs ? obs : "-", fault ? 1 : 0);
    out.push_back(b);
  }
  return out;
}

// Worker. DCS can begin to close (Quiesce) between an install's check and this.
void Publish(uint32_t want) {
  g_want = want;
  if (qvexit::g_exiting.load()) g_want = 0;
}
void Quiesce() { g_want = 0; }  // DCS is closing (exports.inc): the hooks only pass on from here
// Worker, once a second.
void Tick(bool on, int ahead, int spanSec, double tscHz) {
  if (qvexit::g_exiting.load()) return;
  static ULONGLONG last = 0, retry = 0;
  static std::string said;
  static uint32_t had = 0;
  static bool faultSaid = false;
  const uint32_t want = on || spanSec > 0 ? WantOf(on, ahead, spanSec > 0) : 0;
  const ULONGLONG now = GetTickCount64();
  if (!want) {
    if (!had) return;
    g_want = 0, had = 0, retry = 0, said.clear();
    ReleaseIfIdle();
    Log("terrain prefetch: off");
    return;
  }
  if (Installed() && !g_obs.load() && !Held()) {
    Log("terrain prefetch: a slot was taken by another part: out, tried again");
    g_want = 0, had = 0;
    ReleaseIfIdle();
  }
  if (want != had) {
    if (!had && now < retry) return;
    const std::string why = Install();
    if (!why.empty()) {
      if (why != said) Log("terrain prefetch: not installed: %s (retried every 10 s)", why.c_str());
      said = why, retry = now + 10000;
      return;
    }
    if (!had) last = now, said.clear(), g_reset = true;
    had = want, Publish(want);
    Log("terrain prefetch: on=%d ahead=%d timed=%d (hook %.2f ns an item)", on ? 1 : 0, static_cast<int>(want >> 8), spanSec > 0 ? 1 : 0,
        tscHz > 0 ? g_hookTicks * 1e9 / tscHz : 0.0);
    return;
  }
  if (g_fault.load() && !faultSaid) faultSaid = true, Log("terrain prefetch: a read failed; off for this session");
  if (!g_reset.load(std::memory_order_acquire) && g_swapDone.load(std::memory_order_acquire)) {
    const Observer* o = g_obs.load();
    if (spanSec > 0)
      for (const std::string& l : FormatLines(g_taken, (now - last) / 1000.0, static_cast<int>(want >> 8), tscHz, g_hookTicks, o ? o->name : nullptr, g_fault.load()))
        Log("%s", l.c_str());
    last = now;
    g_swapReq.store(false, std::memory_order_release);
    g_swapDone.store(false, std::memory_order_release);
  } else if (spanSec > 0 && !g_swapReq.load() && now - last >= static_cast<ULONGLONG>(spanSec) * 1000) {
    g_swapReq.store(true, std::memory_order_release);
  }
}
void Uninstall() {  // payload stop
  g_want = 0, g_obs = nullptr;
  ReleaseIfIdle();
}

}  // namespace tslots
