// Billboard VB pinned at creation ([D3D] BillboardPinAtCreation; default 0 = nothing installed). Fable audit
// 2026-12-07 REVIEW-2 §1.2 / table row 5; bench GO 2026-12-08 (backlog-20261208-0157 row 9, vb_pin_bench k1ppin).
//
// Finding (vb_spread.h's header, K1P; k1ppin on the RTX 5090): DCS's SpeedTree billboard draws read one 720-byte
// IMMUTABLE VB (10 vertices x 72 bytes) 3.5 M times per view, and their GPU cost depends only on where that VB lies:
// inside one 1 KB block, every fetch goes to one L2 slice (0.849 ms per periphery view with DCS's speedtree5.1
// G-buffer VS / PS), across two blocks to two (0.477 ms). 64 VBs created back to back: 31 fast, the class of every VB
// the same over 5 rounds (30 s, allocator churn, 60 s, 30 s), a fetch-only probe classifies like the real shader in
// 64 of 64, 0 bytes differ. The spread (vb_spread.h, stride 256) reaches 0.44 ms but needs a per-draw hook on the
// render thread (0.45-0.5 ms per frame, fable audit I_LEVERS §3).
//
// What this does (second form, 2026-12-16): it prepares the driver's free places instead of asking about every buffer on
// DCS's loader threads. The driver puts immutable and default vertex / index buffers of 513-768 bytes in places of 768
// bytes, half of them fast, and gives a freed place to the next create of that class from any thread (measured on 617.42,
// tools/vb_pin_stress/slots.cpp: 300 of 300 creates on another thread in prepared places, 0 to 500 ms after their release
// and one Flush; 100 of 200 fast without preparation; dynamic and constant buffers take none).
//   1. Prepare (render thread): buffers like a billboard VB are created until kPlaces of them lie on fast addresses; the
//      slow ones stay alive (parked: their places stay taken, 768 B of VRAM each), the fast ones are released, one Flush.
//      DCS's own creates then land on the fast places. At DCS's first draw after the payload starts (long before the
//      first billboard VB, ~20 s into a load). Enough for a whole load, since DCS draws nothing on the immediate context
//      from its start to its end (2026-12-16: 48 s, 230 billboard VBs among 2,900 others of the class: 512 places ran out).
//      Again only between DCS's "simulation stopped" and the next load, when kTopUpAt were used (MayPrepare), three seconds after
//      the stop or, short of places, at once; a stop before the loaded mission's first frames does not count, and
//      world frames that move on for two seconds take one back: in flight, F10
//      map included, it would cost a visible frame, and in a load it would come too late. A place held back and released just before DCS's create does not
//      help: the driver gives it back only after a Flush (slots.cpp), and there is none during a load.
//   2. The hook on ID3D11Device::CreateBuffer (d3d11's shared device table) forwards every create unchanged: no second
//      create, no NVAPI, no DXGI. A billboard VB (IsCandidate) is noted with a reference; the others of the class are counted.
//   3. Check (render thread): the noted buffers' addresses, then the reference goes. Every one fast = covered.
// Exact by construction: every buffer DCS gets is d3d11's own answer to DCS's own call.
//
// Where the queries run. GetResourceHandle is IDXGIDevice::QueryResourceResidency, and Direct3D 11 forbids most DXGI calls
// while another thread uses the immediate context ("Introduction to Multithreading in Direct3D 11"). The first form asked on
// DCS's loader threads. Now every query runs inside DX11Renderer::draw on a renderer that holds the immediate context, so on
// the thread that is using that context; the hook on that entry is put in only while there is work, does it in the first
// draw and takes itself out (as perception_device.h). Refused: a single-threaded device (its buffers must not be touched
// from two threads) and [D3D] SubmitThread (another thread then replays the context's calls).
//
// The spread's per-draw hook goes out only when Covers(): mode 1, the hook in place before any mission began (no billboard
// VB can predate it), never taken out since, no fault, every checked VB fast, at least one, and at the first time none
// waiting for its check. VBs streamed in later do not end it until a check finds a slow one (a second or two; only speed
// depends on it, never the image). And only when nothing else needs that hook: BillboardPack rides on it (SpreadBypass).
// One slow VB (the places ran out, an address not given) and the spread is back, as without the pin.
//
// Cost: per start about 6-7 ms once, in that first draw; per checked VB about 0.5 us, at most kCheckPerDraw in one draw while
// the world is drawn; every other CreateBuffer one description test. Nothing per draw call.
// NVAPI is bound on the worker, not while a mission is known to load (MayBind; not known: DCS started with a mission, whose
// load begins before the payload, 0.5-1.4 s in two starts read 2026-12-16: the loader does not pass that on; R53: NVAPI object creation during a load hung
// DCS once): at payload start (AtStart, from LoadConfig(true) before its Apply chain), else once world frames move. The
// parked buffers are not released during a load either (g_releaseOwed). BSOD 2026-12-16: artifacts\bsod-2026-12-16\PIN-FIX.md;
// one log line per second with creates or checks says what was done and when (ActivityLine).
//
// [D3D] BillboardPinAtCreation: 0 off (nothing installed; the hook taken out when it goes back to 0, and then Covers()
// stays false for the session: a VB created meanwhile is unseen), 1 pin, 2 observe (nothing prepared, the stock addresses
// checked and counted; the spread is never bypassed). Live; under the kill switch (parts.inc "billboard VB pin") and its own
// fault latch.
//
// Included once from main.cpp (main/features.inc) after vb_spread.h, early_shaders.h and perception_device.h (uses vbsp,
// chainfast, shadowinst, sfilt, d3ds, pdev, defrec::Qpc, HookSlot, Log).
#pragma once

#include "nvapi_va_min.h"

namespace vbpin {

// ===========================================================================
// Pure parts (unit-tested)
// ===========================================================================
constexpr UINT kBytes = vbsp::kSrcBytes;  // 720
constexpr int kPlaces = 8192;             // fast places prepared: 2.6 x the most one load was seen to use (3,131, 2026-12-16)
constexpr int kMaxMade = 3 * kPlaces;     // creates per preparation at most (half the places are fast: ~2 x kPlaces)
constexpr int kTopUpAt = 1024;            // places used (at most) before the menus after a mission prepare again
constexpr int kStopWaitTicks = 4;         // seconds of Tick after the stop before the refill: three whole ones have passed
constexpr int kStopMovedTicks = 3;        // seconds in a row with world frames after it that take the stop back: two whole ones
constexpr int kShortAt = kPlaces / 2;     // ... before a load that starts without that is said to be short of places
constexpr int kParkCap = 4 * kPlaces;     // slow buffers kept alive per session (768 B each; about kPlaces = 6 MB)
constexpr int kPendingCap = 4096;         // billboard VBs waiting for their check
constexpr int kCheckPerDraw = 64;         // checked in one draw while world frames move (else all)

// A buffer DCS creates exactly like a SpeedTree billboard VB (vb_spread.h: 720 bytes, IMMUTABLE).
inline bool IsCandidate(const D3D11_BUFFER_DESC* d, const D3D11_SUBRESOURCE_DATA* init) {
  return d && init && init->pSysMem && d->ByteWidth == kBytes && d->Usage == D3D11_USAGE_IMMUTABLE &&
         d->BindFlags == D3D11_BIND_VERTEX_BUFFER && d->CPUAccessFlags == 0 && d->MiscFlags == 0;
}

// A buffer that takes a place of the billboard VBs' class (slots.cpp: 513-768 bytes, immutable or default, vertex or index).
inline bool TakesPlace(const D3D11_BUFFER_DESC* d) {
  return d && d->ByteWidth > 512 && d->ByteWidth <= 768 && (d->Usage == D3D11_USAGE_IMMUTABLE || d->Usage == D3D11_USAGE_DEFAULT) &&
         (d->BindFlags & (D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER));
}

enum Class : int { kFail = -1, kSlow = 0, kFast = 1 };
// The class of a buffer of `bytes` at GPU address va (K1P: one 1 KB block = slow). 0 = no address: kFail.
inline int ClassOfVa(uint64_t va, UINT bytes) {
  if (!va) return kFail;
  return vbsp::Blocks1K(va, bytes) >= 2 ? kFast : kSlow;
}

// Whether every billboard VB DCS can draw is a fast one (the spread's per-draw hook may go out). pending: not checked yet;
// was: covered at the last look.
inline bool Covers(int mode, bool installed, bool gap, bool disabled, uint64_t missed, uint64_t pinned, int pending, bool was) {
  return mode == 1 && installed && !gap && !disabled && missed == 0 && pinned > 0 && (pending == 0 || was);
}
// The same for TreesByLimit=3, which weighs milliseconds and not addresses: up to 1 in 100 checked VBs may be slow. One of
// 499 held the rule back for a whole flight (2026-12-22): its count never goes down again in a session.
// The image is the same either way; a slow VB costs GPU time while the trees are stock.
constexpr uint64_t kSlowOneIn = 100;
inline bool FewSlow(uint64_t missed, uint64_t pinned) { return missed * kSlowOneIn <= missed + pinned; }
inline bool CoversForLimit(int mode, bool installed, bool gap, bool disabled, uint64_t missed, uint64_t pinned, int pending, bool was) {
  return Covers(mode, installed, gap, disabled, FewSlow(missed, pinned) ? 0 : missed, pinned, pending, was);
}
// Whether the worker gives the spread stride 0 although its key is on: covered, and nothing else rides on its hook
// (BillboardPack needs the spread's arm: with packing configured nothing changes).
inline bool SpreadBypass(bool covers, int spreadKey, int packKey) {
  return covers && spreadKey > 0 && vbsp::PackKFromKey(packKey) <= 0;
}
// Whether NVAPI may be bound now: never while a mission loads (a load began and no world frame since the last second).
inline bool MayBind(bool loadSeen, bool frameMoved) { return !loadSeen || frameMoved; }
// [D3D] BillboardPinAtCreation: 0, 1, 2; anything else is refused (-1: logged, taken as 0).
inline int ModeFromKey(int key) { return key >= 0 && key <= 2 ? key : -1; }

// Per-load totals (the worker's line; pure so the tests read its words).
struct Totals {
  uint64_t seen = 0, fast = 0, slow = 0, failed = 0, foreign = 0;  // billboard VBs noted; of them checked
  uint64_t others = 0;                                             // other buffers of the class: they take places too
  int pending = 0, parked = 0;                                     // now
  uint64_t used = 0;  // places used since they were prepared, at most (what DCS released since is not known)
  double checkMs = 0;
};
inline std::string LoadLine(const Totals& t, int mode, bool covers, bool bypass) {
  char b[600];
  auto u = [](uint64_t v) { return static_cast<unsigned long long>(v); };
  if (mode == 2)
    snprintf(b, sizeof(b),
             "vb pin: load total (observe): %llu billboard-size VBs (720 B IMMUTABLE), stock address fast %llu, slow %llu, "
             "probe failed %llu; %d not checked yet, %llu other buffers of 513-768 B",
             u(t.seen), u(t.fast), u(t.slow), u(t.failed), t.pending, u(t.others));
  else
    snprintf(b, sizeof(b),
             "vb pin: load total: %llu billboard-size VBs (720 B IMMUTABLE), %llu pinned to a fast address, %llu fallback (no "
             "fast address %llu, probe failed %llu); %d not checked yet, %llu on another device; %llu other buffers of 513-768 B; "
             "%d slow places parked (%llu B VRAM); at most %llu of %d prepared places used; checks %.3f ms total; spread hook %s",
             u(t.seen), u(t.fast), u(t.slow + t.failed), u(t.slow), u(t.failed), t.pending, u(t.foreign), u(t.others), t.parked,
             u(static_cast<uint64_t>(t.parked) * 768), u(t.used), kPlaces, t.checkMs,
             bypass ? "out (every billboard VB pinned)"
                    : covers ? "needed by the packing (BillboardPack)" : "kept (not every billboard VB is pinned)");
  return b;
}

// What happened since the last line (the worker, every second with creates or checks): the BSOD evidence line.
struct Activity {
  uint64_t seen = 0, others = 0, checked = 0;  // in the window
  int pending = 0, threads = 0;                // now; creating threads so far
  int hh = 0, mm = 0, ss = 0, ms = 0;          // local time of the last query
};
inline std::string ActivityLine(const Activity& a) {
  char b[320];
  snprintf(b, sizeof(b),
           "vb pin: activity: %llu billboard VBs and %llu others of 513-768 B created by DCS (%d thread(s) so far), %llu checked on "
           "the render thread, %d waiting; last NVAPI query at %02d:%02d:%02d.%03d",
           static_cast<unsigned long long>(a.seen), static_cast<unsigned long long>(a.others), a.threads,
           static_cast<unsigned long long>(a.checked), a.pending, a.hh, a.mm, a.ss, a.ms);
  return b;
}

// ===========================================================================
// D3D part
// ===========================================================================
constexpr int kSlotCreateBuffer = 3;  // ID3D11Device: QueryInterface, AddRef, Release, CreateBuffer
using CreateBufferFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const D3D11_BUFFER_DESC*, const D3D11_SUBRESOURCE_DATA*,
                                                   ID3D11Buffer**);

std::atomic<int> g_mode{0};             // applied (the hook only forwards at 0)
std::atomic<bool> g_want{false};        // requested (parts.inc): key 1 or 2 and the kill switch off
std::atomic<bool> g_installed{false};   // our entry is in the shared device table
std::atomic<bool> g_gap{false};         // a billboard VB may have been created unseen (session)
std::atomic<bool> g_disabled{false};    // fault latch (session)
std::atomic<int> g_refusal{0};          // 1 a single-threaded device, 2 [D3D] SubmitThread (session; g_disabled is set too)
std::atomic<bool> g_loadSeen{false};    // a mission load began (any time this session)
std::atomic<bool> g_loadFresh{false};   // ... since the last Tick: that second's world frames were drawn before it
std::atomic<bool> g_stopped{false};     // DCS's "simulation stopped" came and no load since (menus, debriefing)
// Which stop that was, and what the worker's seconds made of it (Tick): both hold a stop's number, so that a verdict on an
// older stop never counts for a new one that comes at the same moment on the loader's thread.
std::atomic<uint32_t> g_stopNo{0};      // stops so far
std::atomic<bool> g_counted{false};     // world frames were counted this session (never without Quad Views: g_quadFrame)
std::atomic<bool> g_flown{false};       // world frames moved since the last load began (Tick)
std::atomic<uint32_t> g_stopWaited{0};  // kStopWaitTicks have passed since this one
std::atomic<uint32_t> g_stopOver{0};    // world frames moved on after this one: a mission flies, it is taken back
std::atomic<bool> g_framesMove{false};  // the last Tick saw world frames (the render thread's budget)
void** g_slot = nullptr;                // the table entry (worker)
void* volatile g_orig = nullptr;        // the entry before ours (d3d11's or another hook's; never unloaded)
// Audit 2026-12-08 M3: taken out under a foreign hook (its original is ours), our entry stays in the chain beneath it.
// g_chained remembers that and the head we left (worker); a re-install keeps g_orig instead of taking that head as its
// original (H -> foreign -> H: a loop).
bool g_chained = false;
void* g_chainedHead = nullptr;
int g_refused = 0;  // why the last InstallOn refused: 1 a hook of this payload holds the entry, 2 the chain we left changed

// NVAPI (bound on the worker; read by the render thread after g_bound)
nvva::GetHandleFn g_getHandle = nullptr;
nvva::GetVaFn g_getVa = nullptr;
std::atomic<int> g_bound{0};  // 0 not tried, 1 ok, -1 failed (not retried)
nvva::QueryFn g_queryOverride = nullptr;  // tests: a fake nvapi_QueryInterface
int64_t g_initTicks = 0;                  // NvAPI_Initialize alone (worker, Bind)

// counters (the creating threads and the render thread add; the worker reads)
std::atomic<uint64_t> c_seen{0}, c_others{0}, c_unseen{0}, c_faults{0};  // noted / of the class / unchecked / faults
std::atomic<uint64_t> c_fast{0}, c_slow{0}, c_failed{0}, c_foreign{0}, c_checkTicks{0};
std::atomic<uint64_t> g_usedAtPrepare{0};  // c_seen + c_others then
std::atomic<int64_t> g_lastQuery{0};       // when the last query ended (UTC, 100 ns)
std::atomic<int> g_threadCount{0};
std::atomic<DWORD> g_threads[64]{};

// Billboard VBs DCS created, each with our reference, waiting for their check; the parked slow ones.
SRWLOCK g_lock = SRWLOCK_INIT;
ID3D11Buffer* g_pending[kPendingCap] = {};
int g_pendingN = 0;
ID3D11Buffer* g_parked[kParkCap] = {};
int g_parkedN = 0;
// Under g_lock: the hook is in. Uninstall closes both lists before it empties them, so a loader thread or a preparation
// still on its way gives its buffer back instead of leaving it in a list nobody empties (review 2026-12-16).
bool g_listsOpen = false;
inline void OpenLists(bool open) {
  AcquireSRWLockExclusive(&g_lock);
  g_listsOpen = open;
  ReleaseSRWLockExclusive(&g_lock);
}
// Uninstall inside a load keeps the parked buffers until world frames move (Tick) or Shutdown.
std::atomic<bool> g_releaseOwed{false};
inline int CountLocked(const int& n) {
  AcquireSRWLockShared(&g_lock);
  const int r = n;
  ReleaseSRWLockShared(&g_lock);
  return r;
}
inline int ParkedNow() { return CountLocked(g_parkedN); }
std::atomic<int> g_checking{0};  // the render thread holds VBs it took off the list
// Not checked yet, the ones being checked right now included (the order matters: they leave the list after g_checking is set).
inline int PendingNow() {
  const int n = CountLocked(g_pendingN);
  return n + g_checking.load();
}
// Takes up to `max` buffers off a list (the caller releases them outside the lock).
inline int TakeLocked(ID3D11Buffer** list, int& n, ID3D11Buffer** out, int max) {
  AcquireSRWLockExclusive(&g_lock);
  const int k = n < max ? n : max;
  for (int i = 0; i < k; ++i) out[i] = list[n - 1 - i], list[n - 1 - i] = nullptr;
  n -= k;
  ReleaseSRWLockExclusive(&g_lock);
  return k;
}
inline bool PutLocked(ID3D11Buffer** list, int& n, int cap, ID3D11Buffer* b) {
  AcquireSRWLockExclusive(&g_lock);
  const bool ok = g_listsOpen && n < cap;
  if (ok) list[n++] = b;
  ReleaseSRWLockExclusive(&g_lock);
  return ok;
}
inline void ReleaseAll(ID3D11Buffer** list, int& n) {
  ID3D11Buffer* b[64];
  while (const int k = TakeLocked(list, n, b, 64))
    for (int i = 0; i < k; ++i) b[i]->Release();
}

inline int64_t Freq() {
  static const int64_t f = [] {
    LARGE_INTEGER q;
    QueryPerformanceFrequency(&q);
    return q.QuadPart;
  }();
  return f;
}

// Binds the two queries (and NvAPI_Initialize) from a nvapi_QueryInterface. 0 ok, else why holds the reason.
inline int Bind(nvva::QueryFn q, char* why, size_t cap) {
  g_getHandle = nullptr, g_getVa = nullptr;
  if (!q) return snprintf(why, cap, "nvapi64.dll or its nvapi_QueryInterface not found (not an NVIDIA driver)"), 1;
  const auto init = reinterpret_cast<nvva::InitFn>(q(nvva::kId_Initialize));
  const int64_t t0 = defrec::Qpc();
  const int is = init ? init() : nvva::kNoImplementation;
  g_initTicks = defrec::Qpc() - t0;
  if (is != nvva::kOk) return snprintf(why, cap, "NvAPI_Initialize failed (status %d)", is), 2;
  const auto h = reinterpret_cast<nvva::GetHandleFn>(q(nvva::kId_D3D11_GetResourceHandle));
  const auto v = reinterpret_cast<nvva::GetVaFn>(q(nvva::kId_D3D11_GetResourceGPUVirtualAddress));
  if (!h || !v)
    return snprintf(why, cap, "an NvAPI entry point is missing (GetResourceHandle %d, GetResourceGPUVirtualAddress %d)",
                    h != nullptr, v != nullptr),
           3;
  g_getHandle = h, g_getVa = v;
  snprintf(why, cap, "NvAPI GPU address queries bound");
  return 0;
}
// nvapi64.dll from System32 (the display driver's), pinned. Only an already loaded one: DCS on NVIDIA has it.
inline nvva::QueryFn SystemQuery() {
  HMODULE nv = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, L"nvapi64.dll", &nv) || !nv) {
    nv = LoadLibraryExW(L"nvapi64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!nv) return nullptr;
    HMODULE pinned = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, L"nvapi64.dll", &pinned);
  }
  return reinterpret_cast<nvva::QueryFn>(reinterpret_cast<void*>(GetProcAddress(nv, "nvapi_QueryInterface")));
}

// --- the hook (DCS's creating threads) ---
inline void NoteThread() {
  const DWORD id = GetCurrentThreadId();
  for (auto& t : g_threads) {
    DWORD cur = t.load(std::memory_order_relaxed);
    if (cur == id) return;
    if (!cur && t.compare_exchange_strong(cur, id)) {
      g_threadCount.fetch_add(1);
      return;
    }
  }
}
HRESULT STDMETHODCALLTYPE H_CreateBuffer(ID3D11Device* d, const D3D11_BUFFER_DESC* desc,
                                         const D3D11_SUBRESOURCE_DATA* init, ID3D11Buffer** out) {
  const HRESULT hr = reinterpret_cast<CreateBufferFn>(g_orig)(d, desc, init, out);
  if (!out || FAILED(hr) || !*out || !TakesPlace(desc)) return hr;
  if (!IsCandidate(desc, init)) {
    c_others.fetch_add(1, std::memory_order_relaxed);
    return hr;
  }
  if (g_mode.load(std::memory_order_relaxed) == 0 || g_disabled.load(std::memory_order_relaxed)) {
    c_unseen.fetch_add(1, std::memory_order_relaxed);
    g_gap.store(true, std::memory_order_relaxed);  // a billboard VB DCS may draw that is not checked
    return hr;
  }
  NoteThread();
  if (d->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) {  // its buffers belong to one thread
    c_foreign.fetch_add(1, std::memory_order_relaxed);               // (DCS's own device is refused in RenderWork)
    return hr;
  }
  (*out)->AddRef();
  c_seen.fetch_add(1, std::memory_order_relaxed);
  if (!PutLocked(g_pending, g_pendingN, kPendingCap, *out)) {
    (*out)->Release();
    c_unseen.fetch_add(1, std::memory_order_relaxed);
    g_gap.store(true, std::memory_order_relaxed);
  }
  return hr;
}

// --- the render thread's part (inside DX11Renderer::draw: this thread is the one using the immediate context) ---
std::atomic<bool> g_prepareWant{false};
std::atomic<uint32_t> g_prepares{0};  // done (the worker logs each)
struct Prepared {
  int made = 0, fast = 0, parked = 0;
  double ms = 0, firstMs = 0;  // the whole of it; the first address query alone (it sets up NVAPI's device object)
  bool inLoad = false, failed = false;
  DWORD tid = 0;
};
Prepared g_prepared;  // written before g_prepares

// Every billboard VB so far noted and at most a few slow: the pin can still be worth its places (both are for the session).
inline bool CanStillCover() { return !g_gap.load() && FewSlow(c_slow.load() + c_failed.load(), c_fast.load()); }
inline uint64_t UsedPlaces() {
  const uint64_t then = g_usedAtPrepare.load();  // first: a preparation meanwhile must not make it negative
  return c_seen.load() + c_others.load() - then;
}
// DCS's "simulation stopped" came, no load since, and it still holds. Should DCS ever send it after the next load's begin,
// world frames that move take it back: a refill then would cost the flight a visible frame.
inline bool StopHolds() { return g_stopped.load() && g_stopOver.load() != g_stopNo.load(); }
// ... and the refill need not wait any more. Three seconds, so that DCS has released the old mission's buffers; at once when
// the places run short: the next load can begin within a second (33 restarts logged 2026-12-13..16: 0.7-1.5 s).
inline bool StopReady() {
  return StopHolds() && (g_stopWaited.load() == g_stopNo.load() || UsedPlaces() >= static_cast<uint64_t>(kShortAt));
}
// Whether places may be prepared in this draw: between a mission's end and the next load; or the session's first time, before
// any billboard VB and any world frame. Asked in the draw itself: the worker's answer can be a second old.
inline bool MayPrepare() {
  return CanStillCover() && (StopReady() || (g_prepares.load() == 0 && c_seen.load() == 0 && !g_framesMove.load()));
}

inline int ClassOf(ID3D11Device* dev, ID3D11Buffer* b) {
  nvva::Handle h = nullptr;
  uint64_t va = 0;
  if (g_getHandle(dev, b, &h) != nvva::kOk || !h || g_getVa(dev, h, &va) != nvva::kOk) return kFail;
  return ClassOfVa(va, kBytes);
}
void CheckPending(ID3D11Device* dev, int max) {
  const int64_t t0 = defrec::Qpc();
  ID3D11Buffer* b[kCheckPerDraw];
  g_checking.store(1);
  while (max > 0) {
    const int k = TakeLocked(g_pending, g_pendingN, b, max < kCheckPerDraw ? max : kCheckPerDraw);
    if (!k) break;
    max -= k;
    for (int i = 0; i < k; ++i) {
      ID3D11Device* own = nullptr;
      b[i]->GetDevice(&own);
      if (own) own->Release();
      if (own != dev) {
        c_foreign.fetch_add(1, std::memory_order_relaxed);  // DCS's renderer does not draw it
      } else {
        const int c = ClassOf(dev, b[i]);
        (c == kFast ? c_fast : c == kSlow ? c_slow : c_failed).fetch_add(1, std::memory_order_relaxed);
      }
      b[i]->Release();
    }
  }
  g_checking.store(0);
  c_checkTicks.fetch_add(static_cast<uint64_t>(defrec::Qpc() - t0), std::memory_order_relaxed);
}
void Prepare(ID3D11Device* dev, ID3D11DeviceContext* ctx) {
  static ID3D11Buffer* fast[kPlaces];  // one thread at a time (the draw hook's claim)
  static const uint8_t zero[kBytes] = {};
  const D3D11_BUFFER_DESC d{kBytes, D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
  const D3D11_SUBRESOURCE_DATA init{zero, 0, 0};
  const CreateBufferFn create = reinterpret_cast<CreateBufferFn>(g_orig);
  Prepared p;
  p.tid = GetCurrentThreadId();
  p.inLoad = g_loadSeen.load() && !g_framesMove.load() && !StopHolds();
  const int64_t t0 = defrec::Qpc();
  while (p.made < kMaxMade && p.fast < kPlaces) {
    ID3D11Buffer* b = nullptr;
    if (FAILED(create(dev, &d, &init, &b)) || !b) {
      p.failed = true;
      break;
    }
    ++p.made;
    const int64_t q = defrec::Qpc();
    const int c = ClassOf(dev, b);
    if (p.made == 1) p.firstMs = double(defrec::Qpc() - q) * 1e3 / double(Freq());
    if (c == kFast) {
      fast[p.fast++] = b;
    } else if (c == kSlow && PutLocked(g_parked, g_parkedN, kParkCap, b)) {
      ++p.parked;
    } else {
      b->Release();
      p.failed = true;  // no address, or the park is full
      break;
    }
  }
  for (int i = 0; i < p.fast; ++i) fast[i]->Release(), fast[i] = nullptr;
  ctx->Flush();  // the driver gives the places back with the next submission
  p.ms = double(defrec::Qpc() - t0) * 1e3 / double(Freq());
  g_usedAtPrepare.store(c_seen.load() + c_others.load());
  g_prepared = p;
  g_prepares.fetch_add(1);
}
// Everything there is to do, with DCS's immediate context on the thread that is using it.
void RenderWork(ID3D11DeviceContext* ctx) {
  if (g_bound.load(std::memory_order_acquire) != 1 || g_mode.load() == 0 || g_disabled.load()) return;
  ID3D11Device* dev = nullptr;
  ctx->GetDevice(&dev);
  if (!dev) return;
  if (dev->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) {
    g_refusal = 1;
    g_disabled = true;
    g_gap = true;
  } else {
    CheckPending(dev, g_framesMove.load() ? kCheckPerDraw : kPendingCap);
    if (g_mode.load() == 1 && MayPrepare() && g_prepareWant.exchange(false)) Prepare(dev, ctx);
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    g_lastQuery.store(static_cast<int64_t>(ft.dwHighDateTime) << 32 | ft.dwLowDateTime);
  }
  dev->Release();
}
void RenderWorkSeh(ID3D11DeviceContext* ctx) {
  __try {
    RenderWork(ctx);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    c_faults.fetch_add(1);
    g_disabled.store(true);
    g_gap.store(true);
    g_checking.store(0);  // what it held is not given back (once per session)
  }
}

// DX11Renderer::draw, hooked while there is work (perception_device.h's way; the same exports).
void** g_drawSlot = nullptr;
pdev::DrawFn g_drawOrig = nullptr;
std::atomic<bool> g_drawTaken{true};  // no draw claims the work while true
std::atomic<int> g_drawBusy{0}, g_drawTries{0};
std::atomic<bool> g_drawWork{false};  // a draw does the work: one at a time, also when Arm reopens the claim meanwhile
// The thread that did the work last, and how often it was another one than before: evidence that DCS draws from one thread
// (the queries are legal only while no other thread uses the immediate context; the worker logs it, review 2026-12-16).
std::atomic<DWORD> g_workTid{0};
std::atomic<uint32_t> g_workMoved{0};
std::atomic<bool> g_drawRefused{false};  // kDrawTries draws without an immediate context
constexpr int kDrawTries = 4096;
void __fastcall DrawHook(void* self, int a, void* b, int c, int d, int e, int f, const char* g);
void Disarm() {
  if (g_drawSlot && *g_drawSlot == reinterpret_cast<void*>(&DrawHook)) UnhookSlot(g_drawSlot, reinterpret_cast<void*>(g_drawOrig));
}
void __fastcall DrawHook(void* self, int a, void* b, int c, int d, int e, int f, const char* g) {
  g_drawBusy.fetch_add(1, std::memory_order_acq_rel);
  if (!g_drawTaken.load(std::memory_order_relaxed) && !g_drawTaken.exchange(true)) {
    if (ID3D11DeviceContext* const ctx = pdev::CheckContextSeh(pdev::ReadPtrSeh(static_cast<uint8_t*>(self) + pdev::kRendererContext))) {
      if (!g_drawWork.exchange(true)) {
        const DWORD tid = GetCurrentThreadId(), was = g_workTid.exchange(tid);
        if (was && was != tid) g_workMoved.fetch_add(1);
        RenderWorkSeh(ctx);
        Disarm();
        g_drawWork = false;
      }
    } else if (g_drawTries.fetch_add(1) + 1 >= kDrawTries) {
      g_drawRefused = true;
      Disarm();
    } else {
      g_drawTaken = false;  // the next draw looks again
    }
  }
  g_drawBusy.fetch_sub(1, std::memory_order_acq_rel);
  g_drawOrig(self, a, b, c, d, e, f, g);
}
// Worker: the hook in for the next draw (nothing when it waits already, or another hook of this payload holds the entry).
void Arm() {
  if (!g_drawSlot) {
    HMODULE dx = GetModuleHandleW(L"dx11backend.dll");
    if (!dx) return;
    auto** vtbl = reinterpret_cast<void**>(GetProcAddress(dx, pdev::kRendererVtbl));
    void* const draw = reinterpret_cast<void*>(GetProcAddress(dx, pdev::kRendererDraw));
    if (!vtbl || !draw) return;
    for (int i = 0; i < 256 && !g_drawSlot; ++i)
      if (SlotOriginal(&vtbl[i]) == draw) g_drawOrig = reinterpret_cast<pdev::DrawFn>(draw), g_drawSlot = &vtbl[i];
    if (!g_drawSlot) return;
  }
  if (g_drawBusy.load()) return;
  if (*g_drawSlot == reinterpret_cast<void*>(&DrawHook)) {  // in already: a late draw may have claimed it before it went in
    g_drawTaken = false;
    return;
  }
  if (*g_drawSlot != reinterpret_cast<void*>(g_drawOrig)) return;
  g_drawTries = 0;
  g_drawRefused = false;
  g_drawTaken = false;
  if (!HookSlot(g_drawSlot, reinterpret_cast<void*>(&DrawHook), nullptr)) g_drawTaken = true;
}

// --- install (worker) ---
// The shared device table through a device that already exists: never a device created during a load.
ID3D11Device* TableDevice(bool mayCreate) {
  ID3D11Device* dev = nullptr;
  if (chainfast::g_privDev) {
    dev = chainfast::g_privDev;
    dev->AddRef();
  } else if (shadowinst::g_device) {
    dev = shadowinst::g_device;
    dev->AddRef();
  } else if (sfilt::Ctx* c = sfilt::g_ctx.load()) {
    c->GetDevice(&dev);
  } else if (mayCreate && chainfast::AcquirePrivate()) {
    dev = chainfast::g_privDev;
    if (dev) dev->AddRef();
  }
  return dev;
}
bool InstallEntry(ID3D11Device* dev) {
  void** vt = *reinterpret_cast<void***>(dev);
  void** slot = &vt[kSlotCreateBuffer];
  g_refused = 0;
  if (*slot == reinterpret_cast<void*>(&H_CreateBuffer)) {  // still ours (an earlier install never taken out)
    g_slot = slot;
    g_installed = true;
    g_chained = false;
    return true;
  }
  if (g_chained && slot == g_slot) {
    if (*slot == g_chainedHead) {  // the foreign hook we were left under still forwards to ours: back on, nothing written
      g_installed = true;
      g_chained = false;
      return true;
    }
    if (*slot != g_orig) {  // the chain changed under us: whether ours is still in it is unknown. Refused (retried)
      g_refused = 2;
      return false;
    }
    g_chained = false;  // the foreign hook went and put our original back: a plain install
  }
  // Another hook of this payload holds the entry (vram_count.h's census phase): taking it as our original could close a
  // cycle (its original may be ours from an earlier install). Refused; the worker retries every second.
  if (d3ds::InPayload(*slot)) {
    g_refused = 1;
    return false;
  }
  g_orig = *slot;
  g_slot = slot;
  d3ds::WriteTablePointer(slot, reinterpret_cast<void*>(&H_CreateBuffer));
  g_installed = true;
  return true;
}
bool InstallOn(ID3D11Device* dev) {
  if (g_installed.load()) return true;
  if (!dev) return false;
  OpenLists(true);
  if (!InstallEntry(dev)) {  // refused: the release stays owed
    OpenLists(false);
    return false;
  }
  g_releaseOwed = false;                         // what is parked stays parked: the pin goes on with it
  return true;
}
// Takes our entry out where it is still ours (a hook on top keeps calling ours, which forwards at mode 0). loading: a
// mission loads now, so the parked buffers are released later (g_releaseOwed), not in a row among DCS's own creates.
void Uninstall(bool loading = false) {
  g_mode = 0;
  g_drawTaken = true;
  Disarm();
  if (!g_installed.load()) return;
  if (g_slot && *g_slot == reinterpret_cast<void*>(&H_CreateBuffer)) {
    d3ds::WriteTablePointer(g_slot, g_orig);
    g_chained = false;
  } else if (g_slot) {  // M3: a hook on top: ours stays beneath it (forwarding at mode 0), g_orig kept for a re-install
    g_chained = true;
    g_chainedHead = *g_slot;
  }
  g_installed = false;
  g_gap = true;  // from now on a billboard VB can be created unseen
  g_prepareWant = false;
  OpenLists(false);
  ReleaseAll(g_pending, g_pendingN);
  if (!loading) ReleaseAll(g_parked, g_parkedN);
  g_releaseOwed = loading;
}

inline Totals ReadTotals() {
  Totals t;
  t.seen = c_seen.load(), t.fast = c_fast.load(), t.slow = c_slow.load(), t.failed = c_failed.load(), t.foreign = c_foreign.load();
  t.others = c_others.load(), t.pending = PendingNow(), t.parked = ParkedNow(), t.used = UsedPlaces();
  t.checkMs = double(c_checkTicks.load()) * 1e3 / double(Freq());
  return t;
}
inline Totals Diff(Totals a, const Totals& b) {  // a - b (pending and parked are levels: a's)
  a.seen -= b.seen, a.fast -= b.fast, a.slow -= b.slow, a.failed -= b.failed, a.foreign -= b.foreign, a.others -= b.others;
  a.checkMs -= b.checkMs;
  return a;
}

// --- worker ---
struct WorkerState {
  int lastKey = 0;
  bool heldLogged = false, gapLogged = false, offLogged = false, lastBypass = false, drawLogged = false;
  std::atomic<bool> covered{false}, coveredLimit{false};  // at the last Tick
  uint32_t preparesLogged = 0, movedLogged = 0;
  DWORD workTidLogged = 0;
  uint64_t actSeen = 0, actOthers = 0, actChecked = 0;  // at the last activity line
  uint64_t lastSeen = 0;
  int quietTicks = 0;
  uint64_t lastFrames = 0;
  uint32_t stopNo = 0;                // the stop the two counts below are for
  int stopTicks = 0, stopMoved = 0;  // seconds since it; of these the last ones in a row with world frames
  int loadHold = 0;  // ticks whose world frames may still be from before the load that just began
  Totals base;       // the totals at the last load line
};
WorkerState g_w;

inline uint64_t Missed() { return c_slow.load() + c_failed.load(); }
// Why CoversNow is false, for the rule that waits for it (trees_by_limit.h WaitingLine).
inline treelim::Missing MissingNow() {
  treelim::Missing m;
  m.unpinned = Missed();
  m.seen = c_seen.load();  // after the misses: never fewer than them
  m.unchecked = PendingNow();
  m.unseen = c_unseen.load(std::memory_order_relaxed);
  m.gap = g_gap.load(std::memory_order_relaxed);
  m.hook = g_installed.load() && g_mode.load() == 1 && !g_disabled.load();
  return m;
}
inline bool CoversNow() {
  const int waiting = PendingNow();  // before the counts: a VB leaves it only after it was counted
  return Covers(g_mode.load(), g_installed.load(), g_gap.load(), g_disabled.load(), Missed(), c_fast.load(), waiting, g_w.covered);
}
inline bool CoversLimitNow() {
  const int waiting = PendingNow();
  return CoversForLimit(g_mode.load(), g_installed.load(), g_gap.load(), g_disabled.load(), Missed(), c_fast.load(), waiting, g_w.coveredLimit);
}

// main/exports.inc OnMissionEvent (the loader's thread): 2 = a mission load begins.
inline void NoteMissionEvent(uint32_t event) {
  if (event == 1) {
    // Before the loaded mission's first frames it can only be the old mission's, come late: the places would be refilled
    // at the start of the flight. (A load given up before its first frame gets no refill either.)
    // Without Quad Views no frame is counted, so nothing can be told from that: every stop counts.
    if (g_loadSeen.load() && g_counted.load() && !g_flown.load()) return;
    g_stopNo.fetch_add(1);  // first: what was said of an older stop does not count for this one
    g_stopped.store(true);
  }
  if (event != 2) return;
  g_stopped.store(false);
  g_flown.store(false);
  g_loadSeen.store(true);
  g_loadFresh.store(true);
  g_framesMove.store(false);
  if (!g_installed.load()) g_gap.store(true);  // this load's VBs are created before the hook is in
}

// NVAPI bound and logged (worker). During a load never called (MayBind). The time of NvAPI_Initialize says who was first:
// the process's first one takes milliseconds and reaches the kernel, a later one microseconds and does not.
void BindNow(const char* when) {
  char why[192] = "";
  g_initTicks = 0;
  const int r = Bind(g_queryOverride ? g_queryOverride : SystemQuery(), why, sizeof(why));
  g_bound = r == 0 ? 1 : -1;
  Log("vb pin: %s (%s, NvAPI_Initialize %.3f ms)%s", why, when, double(g_initTicks) * 1e3 / double(Freq()),
      r == 0 ? "" : ": nothing pinned, the spread covers the billboards (as without the key)");
}
void RefuseSubmitThread() {
  g_refusal = 2;
  g_disabled = true;
}

// LoadConfig(true), before its Apply chain (worker.inc VbPinAtStart). key: [D3D] BillboardPinAtCreation as loaded (0
// under the kill switch); frames: world frames so far (a payload started mid-session: an earlier mission's VBs were not
// seen); submitThread: [D3D] SubmitThread. The hook first (a load that begins during the bind is still seen), then NVAPI
// unless a load already runs, then the work for DCS's first draw. Returns whether the hook stays in.
bool AtStart(int key, uint64_t frames, bool submitThread = false) {
  const int mode = ModeFromKey(key);
  if (mode > 0 && submitThread) RefuseSubmitThread();
  if (mode <= 0 || g_installed.load() || g_disabled.load()) return false;
  if (frames > 0) g_gap = true;  // DCS already drew a mission: its VBs were not seen
  ID3D11Device* dev = TableDevice(!g_loadSeen.load() && frames == 0);
  if (!dev) return false;  // the first Tick tries again
  g_mode = mode;           // before the entry: no create passes it unnoted
  const bool ok = InstallOn(dev);
  dev->Release();
  if (!ok) return g_mode = 0, false;
  g_want = true;
  g_prepareWant = mode == 1;
  if (g_bound.load() == 0 && frames == 0 && MayBind(g_loadSeen.load(), false)) BindNow("at payload start, no mission load yet");
  if (g_bound.load() == -1) {  // no pin this session (as without the key)
    Uninstall(g_loadSeen.load());
    return false;
  }
  if (g_bound.load() == 1) Arm();
  Log("vb pin: CreateBuffer hook in at payload start, mode %d (DCS's creates are only noted)%s%s", mode,
      g_bound.load() == 1 ? "" : "; a mission loads: NVAPI is bound once world frames move",
      g_gap.load() ? "; a mission began before it: the spread keeps its hook this session" : "");
  return true;
}

// Every second (worker.inc, before the spread's Configure). key: [D3D] BillboardPinAtCreation as applied (0 under the
// kill switch); frames: world frames so far (g_quadFrame); bypass: what the worker decided for the spread this tick
// (logged when it changes).
void Tick(int key, uint64_t frames, bool bypass, bool submitThread = false) {
  int mode = ModeFromKey(key);
  if (mode < 0) {
    if (key != g_w.lastKey) Log("vb pin: [D3D] BillboardPinAtCreation=%d refused (0 off, 1 pin, 2 observe): taken as 0", key);
    mode = 0;
  }
  g_w.lastKey = key;
  g_want = mode != 0;
  if (mode > 0 && submitThread && !g_disabled.load()) RefuseSubmitThread();
  if (g_disabled.load()) {
    if (!g_w.offLogged && mode != 0) {
      g_w.offLogged = true;
      Log("vb pin: OFF for this session (%s): the spread covers the billboards",
          g_refusal.load() == 1   ? "DCS's D3D11 device is single-threaded"
          : g_refusal.load() == 2 ? "[D3D] SubmitThread replays the context on another thread"
                                  : "a fault in the render thread's part");
    }
    mode = 0;
  }
  if (const uint32_t n = g_prepares.load(); n != g_w.preparesLogged) {  // before another one can be asked for (below)
    g_w.preparesLogged = n;
    const Prepared p = g_prepared;
    Log("vb pin: places prepared %s a mission load: %d fast ones free for DCS, %d slow ones parked (%d made, %.2f ms on the render "
        "thread, first query %.3f ms)%s%s",
        p.inLoad ? "INSIDE" : "outside", p.fast, p.parked, p.made, p.ms, p.firstMs,
        p.failed ? "; stopped early: a create or an address query failed, or the pin went out" : "",
        g_loadSeen.load() ? "" : "; a load begun before the payload (DCS started with a mission) is not known here");
  }
  if (const DWORD tid = g_workTid.load(), pass = perfmon::RenderTid(); tid && pass) {  // once DCS's pass thread is known
    const uint32_t moved = g_workMoved.load();
    if (tid != g_w.workTidLogged || moved != g_w.movedLogged)
      Log("vb pin: threads: places prepared on %lu, addresses last checked on %lu, DCS's render passes on %lu: same thread %s; %u "
          "change(s) so far",
          g_prepared.tid, tid, pass, tid == pass && (!g_prepared.tid || g_prepared.tid == pass) && !moved ? "yes" : "NO", moved);
    g_w.workTidLogged = tid, g_w.movedLogged = moved;
  }
  // A load that began since the last tick: neither this tick's frames nor the next one's prove that it is over (the caller
  // read `frames` before this line, and one more frame may have ended before the load began).
  if (g_loadFresh.exchange(false)) {
    g_w.loadHold = 2;
    if (g_prepares.load() && CanStillCover() && UsedPlaces() >= static_cast<uint64_t>(kShortAt))
      Log("vb pin: this load starts short of places: at most %llu of %d used and none prepared since (no draw in the menus before it): "
          "if they run out the spread keeps its hook",
          static_cast<unsigned long long>(UsedPlaces()), kPlaces);
  }
  const bool frameMoved = frames != g_w.lastFrames && g_w.loadHold == 0;
  if (g_w.loadHold > 0) --g_w.loadHold;
  g_w.lastFrames = frames;
  g_framesMove = frameMoved;
  if (frames > 0) g_counted = true;
  if (frameMoved && !g_loadFresh.load()) g_flown = true;
  if (const uint32_t no = g_stopNo.load(); g_stopped.load()) {
    if (no != g_w.stopNo) g_w.stopNo = no, g_w.stopTicks = 0, g_w.stopMoved = 0;
    g_w.stopMoved = frameMoved ? g_w.stopMoved + 1 : 0;
    if (g_w.stopMoved >= kStopMovedTicks && g_stopOver.exchange(no) != no)
      Log("vb pin: world frames move on after DCS's 'simulation stopped': a mission flies, no places prepared until the next stop");
    if (++g_w.stopTicks >= kStopWaitTicks) g_stopWaited = no;
  }
  // after a mission: fill up for the next load, which may draw nothing before its end (done while MayPrepare only)
  if (StopHolds() && UsedPlaces() >= static_cast<uint64_t>(kTopUpAt)) g_prepareWant = true;
  const bool loading = !MayBind(g_loadSeen.load(), frameMoved);
  if (g_releaseOwed.load() && !loading) {  // the park an Uninstall left inside a load
    g_releaseOwed = false;
    const int n = ParkedNow();
    ReleaseAll(g_parked, g_parkedN);
    Log("vb pin: %d parked buffers released (kept until the mission load was over)", n);
  }
  if (mode != 0) {
    if (g_bound.load() == 0 && !loading && !g_loadFresh.load()) BindNow(frameMoved ? "world frames moving" : "no mission load yet");
    if (g_bound.load() == -1) {
      if (g_installed.load()) {
        Uninstall(loading);
        Log("vb pin: CreateBuffer hook out (NVAPI not bound)");
      }
      return;
    }
    if (!g_installed.load()) {
      if (g_loadSeen.load() || frames > 0) g_gap = true;  // a mission already began: its VBs were not seen
      ID3D11Device* dev = TableDevice(!g_loadSeen.load() && frames == 0);
      if (!dev) return;  // retried next second
      g_mode = mode;
      const bool ok = InstallOn(dev);
      dev->Release();
      if (!ok) {
        g_mode = 0;
        if (!g_w.heldLogged)
          g_w.heldLogged = true,
          Log(g_refused == 2 ? "vb pin: the chain the CreateBuffer hook was left in changed: not put back (retried every second)"
                             : "vb pin: the CreateBuffer entry is held by another hook of this payload (VRAM count phase): retried every second");
        return;
      }
      g_prepareWant = mode == 1;
      Log("vb pin: CreateBuffer hook in (shared device table), mode %d (%s)%s", mode,
          mode == 1 ? "DCS's creates are only noted" : "observe: stock addresses checked only",
          g_gap.load() ? "; a mission began before it: the spread keeps its hook this session" : "");
    }
  } else if (g_installed.load()) {
    Uninstall(loading);
    Log("vb pin: CreateBuffer hook out (key 0 or kill switch); the spread keeps its hook for the rest of the session");
  }
  if (g_mode.load() == 2 && mode == 1) g_gap = true, g_prepareWant = true;  // observed VBs: stock addresses, not this mode's
  g_mode = mode;
  if (!CanStillCover()) g_prepareWant = false;  // it would gain nothing
  if (mode != 0 && g_bound.load() == 1 && (PendingNow() > 0 || (g_prepareWant.load() && mode == 1 && MayPrepare()))) Arm();
  if (g_drawRefused.load() && !g_w.drawLogged) {
    g_w.drawLogged = true;
    Log("vb pin: %d renderer draws without DCS's immediate context: tried again every second", kDrawTries);
  }
  if (g_gap.load() && g_installed.load() && !g_w.gapLogged && c_unseen.load()) {
    g_w.gapLogged = true;
    Log("vb pin: %llu billboard-size VB(s) created unchecked: the spread keeps its hook this session",
        static_cast<unsigned long long>(c_unseen.load()));
  }
  if (bypass != g_w.lastBypass) {
    g_w.lastBypass = bypass;
    Log("vb pin: spread per-draw hook %s", bypass ? "out: every billboard VB is pinned (DCS's binding, fast address)"
                                                  : "back in: not every billboard VB is pinned");
  }
  g_w.covered = CoversNow(), g_w.coveredLimit = CoversLimitNow();
  // the activity line: every second with creates or checks (a crash loses at most the last second)
  const uint64_t seen = c_seen.load(), others = c_others.load(), checked = c_fast.load() + Missed();
  if (seen != g_w.actSeen || checked != g_w.actChecked) {
    Activity a;
    a.seen = seen - g_w.actSeen, a.others = others - g_w.actOthers, a.checked = checked - g_w.actChecked;
    a.pending = PendingNow(), a.threads = g_threadCount.load();
    g_w.actSeen = seen, g_w.actOthers = others, g_w.actChecked = checked;
    const int64_t t = g_lastQuery.load();
    const FILETIME ft{static_cast<DWORD>(t), static_cast<DWORD>(t >> 32)};
    SYSTEMTIME u{}, l{};
    if (t && FileTimeToSystemTime(&ft, &u) && SystemTimeToTzSpecificLocalTime(nullptr, &u, &l))
      a.hh = l.wHour, a.mm = l.wMinute, a.ss = l.wSecond, a.ms = l.wMilliseconds;
    Log("%s", ActivityLine(a).c_str());
  }
  // the per-load line: after creates, once nothing was created for 3 seconds
  if (seen != g_w.lastSeen) {
    g_w.lastSeen = seen;
    g_w.quietTicks = 0;
  } else if (seen != g_w.base.seen && ++g_w.quietTicks >= 3) {
    const Totals now = ReadTotals();
    Log("%s", LoadLine(Diff(now, g_w.base), g_mode.load(), g_w.covered, bypass).c_str());
    g_w.base = now;
  }
}

// Shutdown (exports.inc): both entries out where they are still ours, no draw left inside, every reference released.
void Shutdown() {
  const Totals t = Diff(ReadTotals(), g_w.base);
  if (g_installed.load() && t.seen) Log("%s", LoadLine(t, g_mode.load(), g_w.covered, false).c_str());
  Uninstall();
  for (int i = 0; i < 200 && g_drawBusy.load(); ++i) Sleep(5);
  g_releaseOwed = false;
  ReleaseAll(g_pending, g_pendingN);
  ReleaseAll(g_parked, g_parkedN);
}

// tests: back to the state of a fresh session
void ResetForTests() {
  Shutdown();
  g_gap = false, g_disabled = false, g_refusal = 0, g_loadSeen = false, g_loadFresh = false, g_stopped = false, g_stopNo = 0, g_counted = false, g_flown = false, g_stopWaited = 0, g_stopOver = 0, g_framesMove = false, g_want = false, g_bound = 0;
  g_slot = nullptr;
  g_chained = false, g_chainedHead = nullptr, g_refused = 0;
  for (auto* c : {&c_seen, &c_others, &c_unseen, &c_faults, &c_fast, &c_slow, &c_failed, &c_foreign, &c_checkTicks, &g_usedAtPrepare}) c->store(0);
  g_prepareWant = false, g_prepares = 0, g_prepared = Prepared{}, g_lastQuery = 0, g_initTicks = 0, g_threadCount = 0;
  g_drawRefused = false, g_drawWork = false, g_workTid = 0, g_workMoved = 0;
  for (auto& t : g_threads) t.store(0);
  g_w.~WorkerState();
  new (&g_w) WorkerState{};
}

}  // namespace vbpin
