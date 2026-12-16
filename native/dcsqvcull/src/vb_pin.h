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
// What this does: in ID3D11Device::CreateBuffer (d3d11's shared device table, so before DCS's device is known too),
// for a buffer DCS creates exactly like a billboard VB (IsCandidate: 720 bytes, IMMUTABLE, bind VERTEX_BUFFER only, no
// CPU access, no misc flags, initial data), up to kMaxCandidates buffers are created with DCS's own description and
// initial data, one after the other, each classified by its GPU virtual address (NVAPI, nvapi_va_min.h: a query on a
// buffer that exists, no object created, no GPU work, no context touched); the first one that spans two 1 KB blocks
// is handed to DCS. The candidates that were not handed: a slow one is parked (kept alive, up to kParkCap per session,
// 768 B of VRAM each, released at Uninstall / Shutdown), any other is released right there. Why parked and not freed:
// an allocator that hands a freed slot out again first (the model in test/vb_pin_test.h, LIFO reuse) gives the next
// billboard VB the same slow slots back, and the run of slow candidates grows with every VB until Pin falls back (the
// model: pinning fails within 64 VBs when losers are freed at once, never when they are parked). A parked slot stays
// taken, so the allocator moves on. Once kParkCap is reached losers are freed at once (logged). QV_VBPIN_HW=1 measures
// both on the real driver.
// Exact by construction: DCS gets a buffer made from its own description and its own bytes (IMMUTABLE: nobody can
// write it later); only which allocation it is changes.
//
// The time budget (2026-12-15): kBudgetMs runs again after a create that used it up, at most kMaxStalls times per VB. It
// is wall time, and one create that stalls on a loading thread (2.0-8.7 ms in the logs; a try takes about 4 us) ended the search
// after that one slow candidate: 15 of the 16 fallbacks in 109 recorded sessions, and one fallback of 155 VBs takes the coverage
// away for the whole session (13 of the 109), so TreesByLimit=3 cannot run in them. A stall says nothing about the next
// address. The cap went from 6 to 16 candidates for the one run of 6 slow slots seen.
//
// Fallback: no fast candidate within kMaxCandidates or kBudgetMs, a probe that fails (not NVIDIA, the driver refuses,
// NVAPI not bound) or the first create failing: DCS gets the first candidate (an allocation like the one it would have
// had; a failed create returns d3d11's own result), the VB is counted as a fallback and the spread keeps its per-draw
// hook (worker.inc: SpreadBypass is false), so that VB is spread exactly as today.
//
// The spread's per-draw hook goes out (rule N4's "hooks off" state at the GPU cost of the spread, 0.477 vs 0.44 ms per
// periphery view) only when Covers(): mode 1, the hook in place before any mission began (no billboard VB can predate
// it), never taken out since, no fault, every candidate-sized VB pinned (no fallback), at least one pinned. And only
// when nothing else needs that hook: BillboardPack rides on it (bb_pack.h), so with packing configured the spread
// stays as it is (SpreadBypass). Covers() is re-read every worker second: one fallback brings the spread back.
// Pinning also covers the cascades (the spread's default passes leave them out): the VB itself is fast everywhere.
//
// Cost: at creation only, never per frame. Per billboard-sized create: 1-kMaxCandidates creates and two NVAPI queries
// each (k1ppin: half the addresses are fast, so ~2 on average), bounded by kMaxStalls runs of kBudgetMs, each longer
// by what the create that ends it takes (three creates of 8.7 ms in a row: 26 ms; before, one run); per load one log line with the
// totals (VBs, pinned, fallbacks by reason, candidates created / freed / parked / handed, parked total and its bytes,
// extra live buffers (0 by construction), probe ms total and max per VB). Every other CreateBuffer: one description test, then d3d11's.
// Threads: CreateBuffer is free-threaded and so is this (DCS creates its meshes on its loader threads during a
// load); the probe uses no context and waits for nothing. NVAPI is bound on the worker only, never while a mission is
// loading (MayBind; R53: NVAPI object creation during a load hung DCS once), and the private device that reaches the
// shared table is chainfast's (created at payload start), never created during a load.
// Start-up (Q7, 2026-12-14; 2026-12-16): NVAPI is bound and the hook goes in, pinning, at payload start (AtStart, from
// LoadConfig(true) before its Apply chain: ~0.1 s after the payload starts), so before the start-up mission's load (its
// event came 0.32-0.51 s after the hook in the 8 recorded starts that logged it). From 12-14 to 12-16 the hook only
// counted there and NVAPI was bound by the worker's first Tick, 0.75-0.93 s INSIDE that load. A load that began first:
// nothing is bound until world frames move (MayBind); the hook goes in counting, and coverage ends (NoteMissionEvent),
// as before.
//
// What the pin's driver calls are (BSOD 2026-12-16, artifacts\bsod-2026-12-16\PIN-FIX.md; driver 617.42 read statically,
// tools/vb_pin_stress/calls.cpp counts the kernel calls): GetResourceHandle is IDXGIDevice::QueryResourceResidency with
// a marker the driver answers by copying two pointers; GetResourceGPUVirtualAddress is three loads from the driver's
// resource object. Neither reaches the kernel, but for the first address query of a device (3 calls). The creates are
// sub-allocated (0x300 apart): 0-3 kernel calls per 64. NvAPI_Initialize: 34 when it is the process's first.
// So that the next crash log can convict or acquit the pin, one line per second with creates says what it did: creates,
// queries, threads, how many ran at once, the devices, and the time of the last one (ActivityLine).
// The parked buffers are not released during a load either (the key to 0 or the kill switch inside one: ReleaseOwed).
//
// [D3D] BillboardPinAtCreation: 0 off (nothing installed; the hook taken out when it goes back to 0, and then Covers()
// stays false for the session: a VB created meanwhile is unseen), 1 pin, 2 observe (classify the stock allocation
// only, hand it to DCS, count lucky / unlucky; the spread is never bypassed). Live; under the kill switch (parts.inc
// "billboard VB pin") and its own fault latch.
//
// Included once from main.cpp (main/features.inc) after vb_spread.h and early_shaders.h (uses vbsp, chainfast,
// shadowinst, sfilt, d3ds, defrec::Qpc, Log).
#pragma once

#include "nvapi_va_min.h"

namespace vbpin {

// ===========================================================================
// Pure parts (unit-tested)
// ===========================================================================
constexpr UINT kBytes = vbsp::kSrcBytes;  // 720
constexpr int kMaxCandidates = 16;        // k1ppin: 31 of 64 fast; a run of 6 slow slots was seen once in 109 sessions
constexpr int kCandidateCap = 16;         // Pin's array bound (maxCand is clamped to it)
constexpr double kBudgetMs = 2.0;         // a load creates on the order of 10-100 billboard VBs
constexpr int kMaxStalls = 3;             // per VB: this many times the budget may run out (a stall is about 1 create in 1000)
constexpr int kParkCap = 1024;            // slow losers kept alive per session (768 KB at most)

// A buffer DCS creates exactly like a SpeedTree billboard VB (vb_spread.h: 720 bytes, IMMUTABLE).
inline bool IsCandidate(const D3D11_BUFFER_DESC* d, const D3D11_SUBRESOURCE_DATA* init) {
  return d && init && init->pSysMem && d->ByteWidth == kBytes && d->Usage == D3D11_USAGE_IMMUTABLE &&
         d->BindFlags == D3D11_BIND_VERTEX_BUFFER && d->CPUAccessFlags == 0 && d->MiscFlags == 0;
}

enum Class : int { kFail = -1, kSlow = 0, kFast = 1 };
// The class of a buffer of `bytes` at GPU address va (K1P: one 1 KB block = slow). 0 = no address: kFail.
inline int ClassOfVa(uint64_t va, UINT bytes) {
  if (!va) return kFail;
  return vbsp::Blocks1K(va, bytes) >= 2 ? kFast : kSlow;
}

enum Outcome : int { kPinned = 0, kNoFast, kBudget, kProbeFail, kCreateFail, kOutcomes };
inline const char* OutcomeName(int o) {
  static const char* const n[] = {"pinned", "no fast address", "budget", "probe failed", "create failed"};
  return o >= 0 && o < kOutcomes ? n[o] : "?";
}

// What Pin needs from the outside (d3d11 and NVAPI in the payload, a model allocator in the tests).
struct Ops {
  void* user = nullptr;
  HRESULT (*create)(void* user, ID3D11Buffer** out) = nullptr;           // DCS's description and initial data
  int (*classify)(void* user, ID3D11Buffer* b, uint64_t* va) = nullptr;  // kFast / kSlow / kFail
  ULONG (*release)(void* user, ID3D11Buffer* b) = nullptr;               // returns the remaining reference count
  int64_t (*now)(void* user) = nullptr;                                  // ticks (QPC in the payload)
  bool (*park)(void* user, ID3D11Buffer* b) = nullptr;  // keep a slow loser alive (false / null: release it)
};
struct Result {
  ID3D11Buffer* out = nullptr;  // handed to DCS (null only with kCreateFail)
  HRESULT hr = E_FAIL;          // what DCS's CreateBuffer returns
  int outcome = kCreateFail;
  int created = 0;       // candidates created (the handed one included)
  int released = 0;      // candidates released here
  int parked = 0;        // slow candidates parked (released + parked = created - 1 whenever out is set)
  int releasedLive = 0;  // releases that left a reference (someone else holds it: a leak to report)
  int slow = 0;          // candidates classified slow
  bool late = false;     // pinned although the budget ran out (fewer than kMaxStalls times)
  uint64_t va = 0;       // the handed buffer's address (0 unknown)
  int64_t ticks = 0;     // time spent, create to hand-off
};
// One billboard-sized create: candidates until a fast one (or maxCand, a failed probe, or the budget run out maxStalls
// times). Every candidate
// that is not handed is released before return; until then all are held, so the allocator gives a new slot each
// time. Plain data only (runs under the hook's SEH frame).
inline Result Pin(const Ops& o, int maxCand, int64_t budgetTicks, int maxStalls = kMaxStalls) {
  Result r;
  ID3D11Buffer* held[kCandidateCap] = {};
  uint64_t vas[kCandidateCap] = {};
  int cls[kCandidateCap] = {};
  if (maxCand < 1) maxCand = 1;
  if (maxCand > kCandidateCap) maxCand = kCandidateCap;
  const int64_t t0 = o.now(o.user);
  int keep = -1;
  int stalls = 0;
  int64_t from = t0;  // the budget's start
  r.outcome = kNoFast;
  for (int i = 0; i < maxCand; ++i) {
    ID3D11Buffer* b = nullptr;
    const HRESULT hr = o.create(o.user, &b);
    if (FAILED(hr) || !b) {
      if (r.created == 0) {  // nothing to hand: d3d11's own answer
        r.hr = FAILED(hr) ? hr : E_FAIL;
        r.outcome = kCreateFail;
        r.ticks = o.now(o.user) - t0;
        return r;
      }
      break;  // a later candidate failed: the first one is handed (kNoFast)
    }
    held[r.created] = b;
    uint64_t va = 0;
    const int c = o.classify(o.user, b, &va);
    vas[r.created] = va;
    cls[r.created] = c;
    ++r.created;
    if (c == kFast) {
      keep = r.created - 1;
      r.outcome = kPinned;
      break;
    }
    if (c != kSlow) {
      r.outcome = kProbeFail;
      break;
    }
    ++r.slow;
    const int64_t t = o.now(o.user);
    if (t - from > budgetTicks) {
      if (++stalls >= maxStalls) {
        r.outcome = kBudget;
        break;
      }
      from = t;  // a stalled create says nothing about the next address: the budget runs again
    }
  }
  r.late = stalls > 0 && r.outcome == kPinned;
  if (keep < 0) keep = 0;
  for (int i = 0; i < r.created; ++i)
    if (i != keep) {
      if (cls[i] == kSlow && o.park && o.park(o.user, held[i])) {
        ++r.parked;
        continue;
      }
      ++r.released;
      if (o.release(o.user, held[i]) != 0) ++r.releasedLive;
    }
  r.out = held[keep];
  r.va = vas[keep];
  r.hr = S_OK;
  r.ticks = o.now(o.user) - t0;
  return r;
}

// Whether every billboard VB DCS can draw is a pinned one (the spread's per-draw hook may go out).
inline bool Covers(int mode, bool installed, bool gap, bool disabled, uint64_t fallbacks, uint64_t pinned) {
  return mode == 1 && installed && !gap && !disabled && fallbacks == 0 && pinned > 0;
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
  uint64_t seen = 0, pinned = 0, fallback[kOutcomes] = {}, created = 0, released = 0, releasedLive = 0, handed = 0;
  uint64_t observedFast = 0, observedSlow = 0, observedFail = 0;
  uint64_t late = 0;         // pinned past the time budget (before 2026-12-15 a fallback)
  uint64_t parked = 0;       // parked in this window
  uint64_t parkedNow = 0;    // parked buffers alive (session; a level, not a difference)
  double probeMs = 0, maxUs = 0;
};
// Candidates alive besides the ones DCS got and the parked ones: 0 by construction (Pin releases every other one).
inline int64_t ExtraLive(const Totals& t) {
  return static_cast<int64_t>(t.created) - static_cast<int64_t>(t.released) - static_cast<int64_t>(t.handed) -
         static_cast<int64_t>(t.parked);
}
inline std::string LoadLine(const Totals& t, int mode, bool covers, bool bypass) {
  char b[768];
  uint64_t fb = 0;
  for (int i = 1; i < kOutcomes; ++i) fb += t.fallback[i];
  const int64_t extra = ExtraLive(t);
  if (mode == 2) {
    snprintf(b, sizeof(b),
             "vb pin: load total (observe): %llu billboard-size VBs (720 B IMMUTABLE), stock address fast %llu, slow "
             "%llu, probe failed %llu; probe %.3f ms total, max %.1f us per VB",
             static_cast<unsigned long long>(t.seen), static_cast<unsigned long long>(t.observedFast),
             static_cast<unsigned long long>(t.observedSlow), static_cast<unsigned long long>(t.observedFail), t.probeMs,
             t.maxUs);
    return b;
  }
  snprintf(b, sizeof(b),
           "vb pin: load total: %llu billboard-size VBs (720 B IMMUTABLE), %llu pinned to a fast address, %llu fallback "
           "(no fast address %llu, budget %llu, probe failed %llu, create failed %llu); candidates %llu created, %llu "
           "freed at once (%llu still referenced), %llu parked (slow; %llu parked alive, %llu B VRAM), %llu handed to "
           "DCS, extra live %lld (%lld B VRAM); probe %.3f ms total, max %.1f us per VB; spread hook %s; %llu pinned past "
           "the %.0f ms budget",
           static_cast<unsigned long long>(t.seen), static_cast<unsigned long long>(t.pinned),
           static_cast<unsigned long long>(fb), static_cast<unsigned long long>(t.fallback[kNoFast]),
           static_cast<unsigned long long>(t.fallback[kBudget]), static_cast<unsigned long long>(t.fallback[kProbeFail]),
           static_cast<unsigned long long>(t.fallback[kCreateFail]), static_cast<unsigned long long>(t.created),
           static_cast<unsigned long long>(t.released), static_cast<unsigned long long>(t.releasedLive),
           static_cast<unsigned long long>(t.parked), static_cast<unsigned long long>(t.parkedNow),
           static_cast<unsigned long long>(t.parkedNow * 768), static_cast<unsigned long long>(t.handed),
           static_cast<long long>(extra),
           static_cast<long long>(extra) * kBytes, t.probeMs, t.maxUs,
           bypass ? "out (every billboard VB pinned)"
                  : covers ? "needed by the packing (BillboardPack)" : "kept (not every billboard VB is pinned)",
           static_cast<unsigned long long>(t.late), kBudgetMs);
  return b;
}

// What the pin did since the last line (the worker, every second with creates): the BSOD evidence line.
struct Activity {
  uint64_t seen = 0, created = 0, queries = 0, overlapped = 0;  // in the window (overlapped: creates begun while another ran)
  uint64_t queriesAll = 0;                                      // session
  int running = 0;                                              // pins inside a create right now
  double firstMs = 0;                                           // the session's first address query (its device's set-up)
  int threads = 0, most = 0, devices = 0;                       // session: creating threads, most at once, D3D11 devices
  int hh = 0, mm = 0, ss = 0, ms = 0;                           // local time the last one ended
};
inline std::string ActivityLine(const Activity& a) {
  char b[480];
  snprintf(b, sizeof(b),
           "vb pin: activity: %llu VBs, %llu candidate creates, %llu NVAPI queries (%llu so far), %llu begun while another "
           "ran (at most %d at once, %d running now), %d thread(s) and %d device(s) so far, first query %.3f ms, last at "
           "%02d:%02d:%02d.%03d",
           static_cast<unsigned long long>(a.seen), static_cast<unsigned long long>(a.created),
           static_cast<unsigned long long>(a.queries), static_cast<unsigned long long>(a.queriesAll),
           static_cast<unsigned long long>(a.overlapped), a.most, a.running, a.threads, a.devices, a.firstMs, a.hh, a.mm, a.ss, a.ms);
  return b;
}

// ===========================================================================
// D3D part
// ===========================================================================
constexpr int kSlotCreateBuffer = 3;  // ID3D11Device: QueryInterface, AddRef, Release, CreateBuffer
using CreateBufferFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const D3D11_BUFFER_DESC*, const D3D11_SUBRESOURCE_DATA*,
                                                   ID3D11Buffer**);

std::atomic<int> g_mode{0};             // applied (the hook forwards at 0)
std::atomic<bool> g_want{false};        // requested (parts.inc): key 1 or 2 and the kill switch off
std::atomic<bool> g_installed{false};   // our entry is in the shared device table
std::atomic<bool> g_gap{false};         // a billboard VB may have been created unseen (session)
std::atomic<bool> g_disabled{false};    // fault latch (session)
std::atomic<bool> g_loadSeen{false};    // a mission load began (any time this session)
std::atomic<bool> g_loadFresh{false};   // ... since the last Tick: that second's world frames were drawn before it
void** g_slot = nullptr;                // the table entry (worker)
void* volatile g_orig = nullptr;        // the entry before ours (d3d11's or another hook's; never unloaded)
// Audit 2026-12-08 M3: taken out under a foreign hook (its original is ours), our entry stays in the chain beneath it.
// g_chained remembers that and the head we left (worker); a re-install keeps g_orig instead of taking that head as its
// original (H -> foreign -> H: a loop).
bool g_chained = false;
void* g_chainedHead = nullptr;
int g_refused = 0;  // why the last InstallOn refused: 1 a hook of this payload holds the entry, 2 the chain we left changed

// NVAPI (bound on the worker; read by any thread after g_bound)
nvva::GetHandleFn g_getHandle = nullptr;
nvva::GetVaFn g_getVa = nullptr;
std::atomic<int> g_bound{0};  // 0 not tried, 1 ok, -1 failed (not retried)
nvva::QueryFn g_queryOverride = nullptr;  // tests: a fake nvapi_QueryInterface
// tests: a classifier instead of NVAPI (the model allocator / WARP, which has no GPU address)
int (*g_classifyOverride)(ID3D11Device* d, ID3D11Buffer* b, uint64_t* va) = nullptr;

// counters (any creating thread adds; the worker reads)
std::atomic<uint64_t> c_seen{0}, c_pinned{0}, c_fallback[kOutcomes]{}, c_created{0}, c_released{0}, c_releasedLive{0},
    c_handed{0}, c_obsFast{0}, c_obsSlow{0}, c_obsFail{0}, c_ticks{0}, c_maxTicks{0}, c_unseen{0}, c_faults{0};
std::atomic<uint64_t> c_late{0};     // pinned past the time budget
std::atomic<int64_t> g_inFlight{0};  // candidates alive inside Pin right now (0 between creates)
std::atomic<uint64_t> c_parked{0};   // slow losers parked (session total)
std::atomic<uint64_t> c_queries{0};     // NVAPI calls (two per classified candidate)
std::atomic<int64_t> g_firstQueryTicks{0};  // how long the session's first address query took
int64_t g_initTicks = 0;                    // NvAPI_Initialize alone (worker, Bind)
std::atomic<uint64_t> c_overlapped{0};  // pins begun while another was running
std::atomic<int> g_running{0}, g_mostRunning{0};
std::atomic<int64_t> g_lastFileTime{0};  // when the last pin ended (UTC, 100 ns)
// Distinct creating threads and devices (a set of values; full: the count stays at the cap).
template <class T, int N>
struct Distinct {
  std::atomic<T> v[N]{};
  void Add(T x) {
    for (auto& s : v) {
      T cur = s.load(std::memory_order_relaxed);
      if (cur == x) return;
      if (!cur && s.compare_exchange_strong(cur, x, std::memory_order_relaxed)) return;
      if (cur == x) return;  // another thread just put it in
    }
  }
  int Count() const {
    int n = 0;
    for (auto& s : v) n += s.load(std::memory_order_relaxed) != T{};
    return n;
  }
  void Clear() {
    for (auto& s : v) s.store(T{});
  }
};
Distinct<DWORD, 64> g_threads;
Distinct<uintptr_t, 8> g_devices;
std::atomic<bool> g_parkOn{true};    // tests / the hardware test: false = every loser freed at once

// Parked slow losers (any creating thread adds under the lock; released by the worker / Shutdown).
SRWLOCK g_parkLock = SRWLOCK_INIT;
ID3D11Buffer* g_parked[kParkCap] = {};
int g_parkedN = 0;
std::atomic<bool> g_parkFullLogged{false};
// Under g_parkLock: Uninstall closed the park. A loader thread still inside Pin frees its slow losers at once from
// then on (parked after Uninstall's release, a buffer stayed until the process ended); InstallOn opens it again.
bool g_parkClosed = false;
inline void OpenPark() {
  AcquireSRWLockExclusive(&g_parkLock);
  g_parkClosed = false;
  ReleaseSRWLockExclusive(&g_parkLock);
}
inline int ParkedNow() {
  AcquireSRWLockShared(&g_parkLock);
  const int n = g_parkedN;
  ReleaseSRWLockShared(&g_parkLock);
  return n;
}
// Uninstall closed the park inside a load: its buffers are released once world frames move (Tick) or at Shutdown.
std::atomic<bool> g_releaseOwed{false};
inline void ClosePark() {
  AcquireSRWLockExclusive(&g_parkLock);
  g_parkClosed = true;
  ReleaseSRWLockExclusive(&g_parkLock);
}
// Releases every parked buffer (Uninstall, Shutdown, tests). Returns how many still had a reference elsewhere.
// close: nothing is parked any more until OpenPark.
inline int ReleaseParked(bool close = false) {
  AcquireSRWLockExclusive(&g_parkLock);
  if (close) g_parkClosed = true;
  int live = 0;
  for (int i = 0; i < g_parkedN; ++i) {
    if (g_parked[i] && g_parked[i]->Release() != 0) ++live;
    g_parked[i] = nullptr;
  }
  g_parkedN = 0;
  ReleaseSRWLockExclusive(&g_parkLock);
  return live;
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

// --- the Ops of the real path ---
struct CreateArgs {
  ID3D11Device* d;
  const D3D11_BUFFER_DESC* desc;
  const D3D11_SUBRESOURCE_DATA* init;
  CreateBufferFn orig;
};
HRESULT OpCreate(void* u, ID3D11Buffer** out) {
  const CreateArgs* a = static_cast<const CreateArgs*>(u);
  const HRESULT hr = a->orig(a->d, a->desc, a->init, out);
  if (SUCCEEDED(hr) && *out) c_created.fetch_add(1, std::memory_order_relaxed), g_inFlight.fetch_add(1);
  return hr;
}
int OpClassify(void* u, ID3D11Buffer* b, uint64_t* va) {
  ID3D11Device* d = static_cast<const CreateArgs*>(u)->d;
  if (g_classifyOverride) return g_classifyOverride(d, b, va);
  if (g_bound.load(std::memory_order_acquire) != 1) return kFail;
  nvva::Handle h = nullptr;
  c_queries.fetch_add(1, std::memory_order_relaxed);
  if (g_getHandle(d, b, &h) != nvva::kOk || !h) return kFail;
  uint64_t a = 0;
  const bool first = c_queries.fetch_add(1, std::memory_order_relaxed) < 2;
  const int64_t t0 = first ? defrec::Qpc() : 0;
  const int st = g_getVa(d, h, &a);
  if (first) g_firstQueryTicks.store(defrec::Qpc() - t0, std::memory_order_relaxed);
  if (st != nvva::kOk) return kFail;
  *va = a;
  return ClassOfVa(a, kBytes);
}
ULONG OpRelease(void*, ID3D11Buffer* b) {
  g_inFlight.fetch_sub(1);
  return b->Release();
}
int64_t OpNow(void*) { return defrec::Qpc(); }
bool OpPark(void*, ID3D11Buffer* b) {
  if (!g_parkOn.load(std::memory_order_relaxed)) return false;
  AcquireSRWLockExclusive(&g_parkLock);
  const bool closed = g_parkClosed;
  const bool ok = !closed && g_parkedN < kParkCap;
  if (ok) g_parked[g_parkedN++] = b;
  ReleaseSRWLockExclusive(&g_parkLock);
  if (ok) g_inFlight.fetch_sub(1);
  else if (!closed) g_parkFullLogged.store(true, std::memory_order_relaxed);  // (the worker logs it once)
  return ok;
}

// Pin under an SEH frame (a fault in the driver's NVAPI or in d3d11: false, the caller forwards and latches off).
bool PinSeh(CreateArgs* a, int maxCand, Result* r) {
  Ops o;
  o.user = a, o.create = &OpCreate, o.classify = &OpClassify, o.release = &OpRelease, o.now = &OpNow, o.park = &OpPark;
  __try {
    *r = Pin(o, maxCand, static_cast<int64_t>(kBudgetMs * 1e-3 * Freq()));
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

inline void Account(const Result& r, int mode) {
  c_seen.fetch_add(1, std::memory_order_relaxed);
  if (r.out) {
    c_handed.fetch_add(1, std::memory_order_relaxed);
    g_inFlight.fetch_sub(1);  // the handed one is DCS's now
  }
  c_released.fetch_add(r.released, std::memory_order_relaxed);
  c_parked.fetch_add(r.parked, std::memory_order_relaxed);
  c_releasedLive.fetch_add(r.releasedLive, std::memory_order_relaxed);
  const uint64_t t = static_cast<uint64_t>(r.ticks > 0 ? r.ticks : 0);
  c_ticks.fetch_add(t, std::memory_order_relaxed);
  uint64_t m = c_maxTicks.load(std::memory_order_relaxed);
  while (t > m && !c_maxTicks.compare_exchange_weak(m, t, std::memory_order_relaxed)) {
  }
  if (mode == 2) {
    (r.outcome == kPinned ? c_obsFast : r.outcome == kProbeFail || r.outcome == kCreateFail ? c_obsFail : c_obsSlow)
        .fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (r.late) c_late.fetch_add(1, std::memory_order_relaxed);
  (r.outcome == kPinned ? c_pinned : c_fallback[r.outcome]).fetch_add(1, std::memory_order_relaxed);
}

HRESULT STDMETHODCALLTYPE H_CreateBuffer(ID3D11Device* d, const D3D11_BUFFER_DESC* desc,
                                         const D3D11_SUBRESOURCE_DATA* init, ID3D11Buffer** out) {
  const CreateBufferFn orig = reinterpret_cast<CreateBufferFn>(g_orig);
  if (!out || !IsCandidate(desc, init)) return orig(d, desc, init, out);
  const int mode = g_mode.load(std::memory_order_relaxed);
  if (mode == 0 || g_disabled.load(std::memory_order_relaxed)) {
    c_unseen.fetch_add(1, std::memory_order_relaxed);
    g_gap.store(true, std::memory_order_relaxed);  // a billboard VB DCS may draw that is not pinned
    return orig(d, desc, init, out);
  }
  CreateArgs a{d, desc, init, orig};
  Result r;
  g_threads.Add(GetCurrentThreadId());
  g_devices.Add(reinterpret_cast<uintptr_t>(d));
  const int running = g_running.fetch_add(1) + 1;
  if (running > 1) c_overlapped.fetch_add(1, std::memory_order_relaxed);
  for (int m = g_mostRunning.load(); running > m && !g_mostRunning.compare_exchange_weak(m, running);) {
  }
  const bool ok = PinSeh(&a, mode == 2 ? 1 : kMaxCandidates, &r);
  g_running.fetch_sub(1);
  {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const int64_t now = static_cast<int64_t>(ft.dwHighDateTime) << 32 | ft.dwLowDateTime;
    for (int64_t t = g_lastFileTime.load(); now > t && !g_lastFileTime.compare_exchange_weak(t, now);) {
    }
  }
  if (!ok) {
    c_faults.fetch_add(1, std::memory_order_relaxed);
    g_disabled.store(true, std::memory_order_relaxed);
    g_gap.store(true, std::memory_order_relaxed);
    g_inFlight.store(0);  // what the fault left (a candidate may leak once; counted in the fault line)
    return orig(d, desc, init, out);
  }
  Account(r, mode);
  *out = r.out;
  return r.hr;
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
  if (!dev || !InstallEntry(dev)) return false;  // refused: the park stays closed and its release owed
  OpenPark();
  g_releaseOwed = false;  // what is parked stays parked: the pin goes on with it
  return true;
}
// Takes our entry out where it is still ours (a hook on top keeps calling ours, which forwards at mode 0). loading: a
// mission loads now, so the parked buffers are released later (g_releaseOwed), not in a row among DCS's own creates.
void Uninstall(bool loading = false) {
  g_mode = 0;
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
  // the parked slow losers: nothing to keep their slots taken for any more (and none parked from here on)
  if (loading) {
    ClosePark();
    g_releaseOwed = true;
  } else {
    ReleaseParked(true);
    g_releaseOwed = false;
  }
}

inline Totals ReadTotals() {
  Totals t;
  t.seen = c_seen.load(), t.pinned = c_pinned.load(), t.created = c_created.load(), t.released = c_released.load();
  for (int i = 0; i < kOutcomes; ++i) t.fallback[i] = c_fallback[i].load();
  t.releasedLive = c_releasedLive.load(), t.handed = c_handed.load();
  t.observedFast = c_obsFast.load(), t.observedSlow = c_obsSlow.load(), t.observedFail = c_obsFail.load();
  t.late = c_late.load();
  t.parked = c_parked.load(), t.parkedNow = static_cast<uint64_t>(ParkedNow());
  t.probeMs = double(c_ticks.load()) * 1e3 / double(Freq());
  t.maxUs = double(c_maxTicks.load()) * 1e6 / double(Freq());
  return t;
}
inline Totals Diff(const Totals& a, const Totals& b) {  // a - b (max is the window's: taken as a's)
  Totals d;
  d.seen = a.seen - b.seen, d.pinned = a.pinned - b.pinned, d.created = a.created - b.created;
  d.released = a.released - b.released, d.releasedLive = a.releasedLive - b.releasedLive, d.handed = a.handed - b.handed;
  for (int i = 0; i < kOutcomes; ++i) d.fallback[i] = a.fallback[i] - b.fallback[i];
  d.observedFast = a.observedFast - b.observedFast, d.observedSlow = a.observedSlow - b.observedSlow;
  d.observedFail = a.observedFail - b.observedFail;
  d.late = a.late - b.late;
  d.parked = a.parked - b.parked, d.parkedNow = a.parkedNow;
  d.probeMs = a.probeMs - b.probeMs, d.maxUs = a.maxUs;
  return d;
}

// Session totals so far (the worker's coverage test).
inline uint64_t Fallbacks() {
  uint64_t n = 0;
  for (int i = 1; i < kOutcomes; ++i) n += c_fallback[i].load(std::memory_order_relaxed);
  return n;
}
// Why CoversNow is false, for the rule that waits for it (trees_by_limit.h WaitingLine).
inline treelim::Missing MissingNow() {
  treelim::Missing m;
  for (int i = 1; i < kOutcomes; ++i) {
    const uint64_t n = c_fallback[i].load();
    m.unpinned += n;
    if (i == kBudget) m.budget = n;
  }
  m.seen = c_seen.load();  // after the fallbacks (Account counts a VB before its outcome): never fewer than them
  m.unseen = c_unseen.load(std::memory_order_relaxed);
  m.gap = g_gap.load(std::memory_order_relaxed);
  m.hook = g_installed.load() && g_mode.load() == 1 && !g_disabled.load();
  return m;
}
inline bool CoversNow() {
  return Covers(g_mode.load(), g_installed.load(), g_gap.load(), g_disabled.load(), Fallbacks(), c_pinned.load());
}

// --- worker ---
struct WorkerState {
  int lastKey = 0;
  bool bindLogged = false, heldLogged = false, parkFullLogged = false, gapLogged = false, faultLogged = false, bypassLogged = false, lastBypass = false;
  bool earlyBoundLogged = false;  // Q7: pinning since the hook put in at payload start (AtStart)
  uint64_t actSeen = 0, actCreated = 0, actQueries = 0, actOverlapped = 0;  // at the last activity line
  uint64_t lastSeen = 0;
  int quietTicks = 0;
  uint64_t lastFrames = 0;
  int loadHold = 0;  // ticks whose world frames may still be from before the load that just began
  Totals base;  // the totals at the last load line
};
WorkerState g_w;

// main/exports.inc OnMissionEvent (the loader's thread): 2 = a mission load begins.
inline void NoteMissionEvent(uint32_t event) {
  if (event != 2) return;
  g_loadSeen.store(true);
  g_loadFresh.store(true);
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

// LoadConfig(true), before its Apply chain (worker.inc VbPinAtStart). key: [D3D] BillboardPinAtCreation as loaded (0
// under the kill switch); frames: world frames so far (a payload started mid-session: an earlier mission's VBs were not
// seen). The hook goes in first, counting (g_mode 0: every create forwarded, a billboard-size one counted in c_unseen and
// g_gap set), so a load that begins during the bind is still seen. No load yet: then NVAPI is bound here and the hook
// pins at once. A load already running: no bind; a Tick binds once world frames move. Returns whether the hook stays in.
bool AtStart(int key, uint64_t frames) {
  const int mode = ModeFromKey(key);
  if (mode <= 0 || g_installed.load() || g_disabled.load()) return false;
  if (frames > 0) g_gap = true;  // DCS already drew a mission: its VBs were not seen
  ID3D11Device* dev = TableDevice(!g_loadSeen.load() && frames == 0);
  if (!dev) return false;  // the first Tick tries again (as before)
  const bool ok = InstallOn(dev);
  dev->Release();
  if (!ok) return false;
  g_mode = 0;
  g_want = true;
  if (g_bound.load() == 0 && frames == 0 && MayBind(g_loadSeen.load(), false)) BindNow("at payload start, no mission load yet");
  if (g_bound.load() == -1 && !g_classifyOverride) {  // no pin this session (as without the key)
    Uninstall(g_loadSeen.load());
    return false;
  }
  const bool pins = g_bound.load() == 1;
  g_mode = pins ? mode : 0;
  g_w.earlyBoundLogged = pins;
  Log("vb pin: CreateBuffer hook in at payload start, mode %d (%s)%s", pins ? mode : 0,
      pins ? "pinning from now on" : "counting: every create forwarded; a mission loads, NVAPI is bound once world frames move",
      g_gap.load() ? "; a mission began before it: the spread keeps its hook this session" : "");
  return true;
}

// Every second (worker.inc, before the spread's Configure). key: [D3D] BillboardPinAtCreation as applied (0 under the
// kill switch); frames: world frames so far (g_quadFrame); bypass: what the worker decided for the spread this tick
// (logged when it changes).
void Tick(int key, uint64_t frames, bool bypass) {
  int mode = ModeFromKey(key);
  if (mode < 0) {
    if (key != g_w.lastKey) Log("vb pin: [D3D] BillboardPinAtCreation=%d refused (0 off, 1 pin, 2 observe): taken as 0", key);
    mode = 0;
  }
  g_w.lastKey = key;
  g_want = mode != 0;
  if (g_disabled.load()) {
    if (!g_w.faultLogged) {
      g_w.faultLogged = true;
      Log("vb pin: OFF for this session (a fault inside the CreateBuffer hook, %llu): DCS's own allocations from now on; "
          "the spread covers the billboards",
          static_cast<unsigned long long>(c_faults.load()));
    }
    mode = 0;
  }
  // A load that began since the last tick: neither this tick's frames nor the next one's prove that it is over (the caller
  // read `frames` before this line, and one more frame may have ended before the load began).
  if (g_loadFresh.exchange(false)) g_w.loadHold = 2;
  const bool frameMoved = frames != g_w.lastFrames && g_w.loadHold == 0;
  if (g_w.loadHold > 0) --g_w.loadHold;
  g_w.lastFrames = frames;
  const bool loading = !MayBind(g_loadSeen.load(), frameMoved);
  if (g_releaseOwed.load() && !loading) {  // the park an Uninstall closed inside a load
    g_releaseOwed = false;
    const int n = ParkedNow();
    ReleaseParked(true);
    Log("vb pin: %d parked buffers released (kept until the mission load was over)", n);
  }
  if (mode != 0 && (!g_installed.load() || g_bound.load() != 1)) {
    // NVAPI bind: before any mission load or while world frames flow, never inside a load (AtStart does it at payload
    // start; this is for a key switched on later and for a payload that started inside a load)
    if (g_bound.load() == 0 && MayBind(g_loadSeen.load(), frameMoved)) BindNow(frameMoved ? "world frames moving" : "no mission load yet");
    if (g_bound.load() != 1 && !g_classifyOverride) {
      if (g_bound.load() == -1 && g_installed.load()) {
        Uninstall(loading);  // the counting hook from AtStart: no pin this session (as without the key)
        Log("vb pin: CreateBuffer hook out (NVAPI not bound)");
      }
      g_mode = 0;
      return;
    }
    if (g_installed.load()) {
      // AtStart's counting hook (Q7): pinning from now on (g_mode = mode below); the gap is what it counted
      if (!g_w.earlyBoundLogged) {
        g_w.earlyBoundLogged = true;
        Log("vb pin: pinning from now on, mode %d (hook in since payload start)%s", mode,
            !g_gap.load()         ? ": no billboard-size VB was created before it"
            : c_unseen.load() > 0 ? "; billboard-size VB(s) were created before the bind: the spread keeps its hook this session"
                                  : "; a mission began before the hook: the spread keeps its hook this session");
      }
    } else {
      if (g_loadSeen.load() || frames > 0) g_gap = true;  // a mission already began: its VBs were not seen
      ID3D11Device* dev = TableDevice(!g_loadSeen.load() && frames == 0);
      if (!dev) return;  // retried next second
      const bool ok = InstallOn(dev);
      dev->Release();
      if (!ok) {
        if (!g_w.heldLogged)
          g_w.heldLogged = true,
          Log(g_refused == 2 ? "vb pin: the chain the CreateBuffer hook was left in changed: not put back (retried every second)"
                             : "vb pin: the CreateBuffer entry is held by another hook of this payload (VRAM count phase): retried every second");
        return;
      }
      Log("vb pin: CreateBuffer hook in (shared device table), mode %d (%s)%s", mode,
          mode == 1 ? "720-byte IMMUTABLE VBs get a fast address" : "observe: stock addresses classified only",
          g_gap.load() ? "; a mission began before it: the spread keeps its hook this session" : "");
    }
  }
  if (mode == 0 && g_installed.load()) {
    Uninstall(loading);
    Log("vb pin: CreateBuffer hook out (key 0 or kill switch); the spread keeps its hook for the rest of the session");
  }
  g_mode = mode;
  if (g_gap.load() && g_installed.load() && !g_w.gapLogged && c_unseen.load()) {
    g_w.gapLogged = true;
    Log("vb pin: %llu billboard-size VB(s) created while the hook forwarded: the spread keeps its hook this session",
        static_cast<unsigned long long>(c_unseen.load()));
  }
  if (bypass != g_w.lastBypass) {
    g_w.lastBypass = bypass;
    Log("vb pin: spread per-draw hook %s", bypass ? "out: every billboard VB is pinned (DCS's binding, fast address)"
                                                  : "back in: not every billboard VB is pinned");
  }
  if (g_parkFullLogged.load() && !g_w.parkFullLogged) {
    g_w.parkFullLogged = true;
    Log("vb pin: %d slow candidates parked (the cap): further slow candidates are freed at once", kParkCap);
  }
  // the activity line: every second with creates (a crash loses at most the last second)
  // (also while a pin is stuck inside a create: it is not in `seen` yet)
  if (const uint64_t n = c_seen.load(), cr = c_created.load(); n != g_w.actSeen || cr != g_w.actCreated || g_running.load() > 0) {
    Activity a;
    const uint64_t q = c_queries.load(), ov = c_overlapped.load();
    a.seen = n - g_w.actSeen, a.created = cr - g_w.actCreated, a.queries = q - g_w.actQueries, a.overlapped = ov - g_w.actOverlapped;
    a.queriesAll = q, a.threads = g_threads.Count(), a.most = g_mostRunning.load(), a.devices = g_devices.Count();
    a.running = g_running.load(), a.firstMs = double(g_firstQueryTicks.load()) * 1e3 / double(Freq());
    g_w.actSeen = n, g_w.actCreated = cr, g_w.actQueries = q, g_w.actOverlapped = ov;
    const int64_t t = g_lastFileTime.load();
    const FILETIME ft{static_cast<DWORD>(t), static_cast<DWORD>(t >> 32)};
    SYSTEMTIME u{}, l{};
    if (FileTimeToSystemTime(&ft, &u) && SystemTimeToTzSpecificLocalTime(nullptr, &u, &l))
      a.hh = l.wHour, a.mm = l.wMinute, a.ss = l.wSecond, a.ms = l.wMilliseconds;
    Log("%s", ActivityLine(a).c_str());
  }
  // the per-load line: after creates, once nothing was created for 3 seconds
  const uint64_t seen = c_seen.load();
  if (seen != g_w.lastSeen) {
    g_w.lastSeen = seen;
    g_w.quietTicks = 0;
  } else if (seen != g_w.base.seen && ++g_w.quietTicks >= 3) {
    const Totals now = ReadTotals();
    const Totals d = Diff(now, g_w.base);
    Log("%s; in flight %lld", LoadLine(d, g_mode.load(), CoversNow(), bypass).c_str(),
        static_cast<long long>(g_inFlight.load()));
    if (d.releasedLive) Log("vb pin: WARNING %llu released candidate(s) still referenced elsewhere",
                            static_cast<unsigned long long>(d.releasedLive));
    g_w.base = now;
    c_maxTicks = 0;
  }
}

// Shutdown (exports.inc): the entry out where it is still ours.
void Shutdown() {
  if (g_releaseOwed.exchange(false)) ReleaseParked(true);  // closed inside a load, never reopened
  if (!g_installed.load()) return;
  const Totals t = Diff(ReadTotals(), g_w.base);
  if (t.seen) Log("%s", LoadLine(t, g_mode.load(), CoversNow(), false).c_str());
  Uninstall();
}

// tests: back to the state of a fresh session
void ResetForTests() {
  Uninstall();
  ReleaseParked();
  OpenPark();
  g_parkOn = true, g_parkFullLogged = false;
  g_gap = false, g_disabled = false, g_loadSeen = false, g_loadFresh = false, g_want = false, g_bound = 0;
  g_slot = nullptr;
  g_chained = false, g_chainedHead = nullptr, g_refused = 0;
  for (auto* c : {&c_seen, &c_pinned, &c_created, &c_released, &c_releasedLive, &c_handed, &c_obsFast, &c_obsSlow,
                  &c_obsFail, &c_ticks, &c_maxTicks, &c_unseen, &c_faults, &c_parked, &c_late, &c_queries, &c_overlapped})
    c->store(0);
  g_running = 0, g_mostRunning = 0, g_lastFileTime = 0, g_releaseOwed = false, g_firstQueryTicks = 0, g_initTicks = 0;
  g_threads.Clear(), g_devices.Clear();
  for (auto& c : c_fallback) c.store(0);
  g_inFlight = 0;
  g_w = WorkerState{};
}

}  // namespace vbpin
