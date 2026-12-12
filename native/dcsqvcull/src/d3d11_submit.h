// d3d11 submission thread ([D3D] SubmitThread, default 0; design: artifacts/fable-audit-2026-12-07/D3D11-SUBMIT-DESIGN.md).
//
// What it does: DCS's render thread (the producer) stops executing immediate-context calls itself. Its calls are
// written into a ring; one worker thread replays them, same calls, same arguments, same order, on the same context.
// Everything the render thread needs a result from waits until the worker replayed everything before it ("drain"),
// then runs directly. Any doubt is a drain, never a guess.
//
// How it hooks: d3d11 keeps an immediate context's method table inside the context object (vptr -> object + 8) and
// rewrites entries of that in-object table on Flush, ExecuteCommandList, GetData, a waiting Map, ClearState,
// SetMultithreadProtected and SwapDeviceContextState. The context's vptr is pointed at a private table instead
// (Install). d3d11 never rewrites the vptr and never calls itself through it (test "vptr"); the worker and every
// pass-through read d3d11's in-object entry fresh on each call. Every entry of the private table is a small stub in
// one executable block (IsBase): the payload's own table hooks sit on top of the private table and take these stubs as
// "d3d11's entry" (fixation_depth.h / focus_twin.h InD3d11 and d3d_proxy.h Classify count them as d3d11's; they are
// not in the payload image, so d3dstate.h InPayload never takes them for another hook of ours).
//
// Getters: answered from a shadow of the context state the producer keeps as it records (no wait). The shadow follows
// d3d11's hazard rules where they are exact (a single-subresource resource bound as an input and an output: the input
// is unbound / not bound); any other overlap, an invalid call, a foreign thread's call or a state swap makes that part
// of the shadow unknown, and the next getter of it drains and reads d3d11's real state back. Rules learnt from d3d11
// itself (WARP and the RTX driver, test "getters" compares every getter after every call): an OM set whose views differ
// in shape is refused (applied only when every view has one shape); ClearState leaves empty vertex-buffer slots' strides;
// a vertex buffer that becomes a stream-out target is unbound with stride and offset zeroed, an index buffer is kept;
// conflicting output bindings are resolved in d3d11's hazard tracking without its getters always showing it (such
// resources are "tainted": every decision on them is unknown, and so is any input against a UAV, which d3d11 may
// list while no longer enforcing its hazard); ExecuteCommandList(TRUE) and SwapDeviceContextState
// re-apply a state and resolve its conflicts on the way.
//
// Lifetime: nothing is AddRef'd per bind. d3d11's shared IUnknown::Release is detoured (InstallRelease): a release that
// would drop an object's last reference while the ring still holds calls the producer made before it is queued, and
// runs (on the producer) once the worker replayed past that point. The release returns 0 at once, as it would have.
//
// Sync points (Section: drain, then direct calls until it ends): every OpenXR frame/swapchain call, NGX's evaluate,
// DXGI Present / ResizeBuffers, ID3D11Multithread::Enter. Map, GetData, Flush and every unknown slot drain (thunks).
//
// Threads: another thread calling the context first waits until everything the producer had queued ran, then calls
// d3d11 directly. d3d11's multithread protection is turned on at Install (OFXR turns it on anyway), so such a call is
// serialized with the worker by d3d11's own lock; ID3D11Multithread::Enter / Leave are hooked so a thread holding that
// lock never waits for the worker.
//
// Kill: Kill() (the key going 0, the payload's kill switch, any runtime doubt) latches it off: the producer's next call
// drains, runs the queued releases and closes the window for the session; every later call goes straight to d3d11
// through the same private table, so the payload's hooks on it keep working.
#pragma once
#include <windows.h>
#include <d3d11_4.h>
#include <intrin.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace d3dsub {

constexpr int kSlots = 149;   // ID3D11DeviceContext4: 0..148 (Signal 147, Wait 148)

// Slot numbers (d3d11.h declaration order; test "slots" checks them against d3d_vtbl.c).
enum Slot : int {
  sQI = 0, sAddRef = 1, sRelease = 2, sGetDevice = 3, sGetPD = 4, sSetPD = 5, sSetPDI = 6,
  sVSSetCB = 7, sPSSetSRV = 8, sPSSetShader = 9, sPSSetSamp = 10, sVSSetShader = 11, sDrawIndexed = 12, sDraw = 13,
  sMap = 14, sUnmap = 15, sPSSetCB = 16, sIASetLayout = 17, sIASetVB = 18, sIASetIB = 19, sDrawIdxInst = 20,
  sDrawInst = 21, sGSSetCB = 22, sGSSetShader = 23, sIASetTopo = 24, sVSSetSRV = 25, sVSSetSamp = 26,
  sBegin = 27, sEnd = 28, sGetData = 29, sSetPredication = 30,
  sGSSetSRV = 31, sGSSetSamp = 32, sOMSetRT = 33, sOMSetRTUAV = 34, sOMSetBlend = 35, sOMSetDepth = 36, sSOSetTargets = 37,
  sDrawIdxInstIndirect = 39, sDrawInstIndirect = 40, sDispatch = 41, sDispatchIndirect = 42,
  sRSSetState = 43, sRSSetVP = 44, sRSSetScissor = 45, sCopyRegion = 46, sCopyResource = 47, sUpdateSub = 48,
  sClearRTV = 50, sClearUAVUint = 51, sClearUAVFloat = 52, sClearDSV = 53, sECL = 58,
  sHSSetSRV = 59, sHSSetShader = 60, sHSSetSamp = 61, sHSSetCB = 62,
  sDSSetSRV = 63, sDSSetShader = 64, sDSSetSamp = 65, sDSSetCB = 66,
  sCSSetSRV = 67, sCSSetUAV = 68, sCSSetShader = 69, sCSSetSamp = 70, sCSSetCB = 71,
  sVSGetCB = 72, sPSGetSRV = 73, sPSGetShader = 74, sPSGetSamp = 75, sVSGetShader = 76, sPSGetCB = 77,
  sIAGetLayout = 78, sIAGetVB = 79, sIAGetIB = 80, sGSGetCB = 81, sGSGetShader = 82, sIAGetTopo = 83,
  sVSGetSRV = 84, sVSGetSamp = 85, sGetPredication = 86, sGSGetSRV = 87, sGSGetSamp = 88, sOMGetRT = 89,
  sOMGetRTUAV = 90, sOMGetBlend = 91, sOMGetDepth = 92, sSOGetTargets = 93, sRSGetState = 94, sRSGetVP = 95,
  sRSGetScissor = 96, sHSGetSRV = 97, sHSGetShader = 98, sHSGetSamp = 99, sHSGetCB = 100, sDSGetSRV = 101,
  sDSGetShader = 102, sDSGetSamp = 103, sDSGetCB = 104, sCSGetSRV = 105, sCSGetUAV = 106, sCSGetShader = 107,
  sCSGetSamp = 108, sCSGetCB = 109, sClearState = 110, sFlush = 111, sGetType = 112, sGetContextFlags = 113,
  sUpdateSub1 = 116, sVSSetCB1 = 119, sHSSetCB1 = 120, sDSSetCB1 = 121, sGSSetCB1 = 122, sPSSetCB1 = 123,
  sCSSetCB1 = 124, sVSGetCB1 = 125, sHSGetCB1 = 126, sDSGetCB1 = 127, sGSGetCB1 = 128, sPSGetCB1 = 129,
  sCSGetCB1 = 130, sSwapState = 131, sIsAnnotationEnabled = 140,
  sWrap = 0xffff,
};

enum Stage : int { kVS = 0, kHS, kDS, kGS, kPS, kCS, kStages };

// Why the render thread (or another thread) waited for the worker. Every drain counts once; its time in ticks.
enum Wait : int {
  wGetter, wGetterPending, wSlot, wArgs, wXr, wNgx, wPresent, wMtEnter, wSwapState, wRingFull, wPendingFull,
  wEnd, wKill, wForeign, kWaitReasons
};
inline const char* const kWaitName[kWaitReasons] = {
    "getter", "getter-pending", "drain-slot", "args", "openxr", "ngx", "present", "mt-enter", "swap-state",
    "ring-full", "release-queue-full", "end", "kill", "foreign"};

// r10: what the render thread's Map calls were (the next step records WRITE_DISCARD of small buffers instead of
// draining: these counters size it). Counted on the producer while recording only (the calls that drain).
enum MapKind : int { mkDiscardBufSmall, mkDiscardBufBig, mkNoOverwriteBuf, mkDiscardTex, mkRead, mkOther, kMapKinds };
inline const char* const kMapKindName[kMapKinds] = {
    "discard buffer <= 64 KiB", "discard buffer > 64 KiB", "no-overwrite buffer", "discard texture", "read", "other"};
constexpr unsigned kSmallMapBytes = 64 * 1024;
constexpr int kGroupN = 38;   // shadow groups (GAll below; checked there)

// ---------------------------------------------------------------------------------------------------------------
// state
// Counters: single writer (bumped with a plain load + store) unless noted.
struct Stats {
  std::atomic<uint64_t> recorded{0}, replayed{0};
  std::atomic<uint64_t> waits[kWaitReasons]{}, waitTicks[kWaitReasons]{};   // wForeign: locked add (many writers)
  std::atomic<uint64_t> perSlotRecorded[kSlots]{};
  std::atomic<uint64_t> perSlotDrained[kSlots]{};
  std::atomic<uint64_t> getterHits{0}, resyncs{0}, hazardExact{0}, hazardUnknown{0}, unknownMarks{0};
  std::atomic<uint64_t> deferred{0}, deferredDone{0}, foreignDeferred{0};   // foreignDeferred: locked add
  std::atomic<uint64_t> workerFallback{0};   // the worker found a non-d3d11 entry in d3d11's table (kill)
  std::atomic<uint64_t> frames{0};           // xrEndFrame calls seen by the section wrapper
  std::atomic<uint64_t> kills{0};
  // r10 handoff counters (log line "d3d submit: handoffs"): worker wakes (SetEvent: a kernel call; locked add, the
  // producer and other threads), read-backs per shadow group (a group read back in one resync counts once), why an
  // input bind (SRV / VB / IB) made its group unknown, and the kinds of the Map calls that drained.
  std::atomic<uint64_t> wakes{0};
  std::atomic<uint64_t> resyncGroup[kGroupN]{};
  std::atomic<uint64_t> inBlind{0}, inTainted{0}, inOverlap{0};
  std::atomic<uint64_t> mapKind[kMapKinds]{};
};

inline Stats g_stats;
inline ID3D11DeviceContext1* g_ctx = nullptr;
inline ID3D11Device* g_dev = nullptr;
inline void** volatile g_obj = nullptr;        // d3d11's in-object table (toggled by d3d11; read on every call)
inline void** g_own = nullptr;                 // the private table (VirtualAlloc: a writable private page)
inline uint8_t* g_thunks = nullptr;            // stubs / drain thunks (never freed)
constexpr size_t kThunkStride = 128;            // a drain thunk is 104 bytes
constexpr size_t kThunkBytes = kSlots * kThunkStride + 4096;
inline uintptr_t g_d3dLo = 0, g_d3dHi = 0;     // d3d11.dll image (the module of the context's entries)
inline void* g_lastGood[kSlots] = {};          // worker: the last d3d11 entry seen per slot
inline std::atomic<bool> g_installed{false};
inline std::atomic<bool> g_active{false};      // window open
inline std::atomic<bool> g_killReq{false}, g_killed{false};
inline std::atomic<const char*> g_killWhy{nullptr};
inline std::atomic<DWORD> g_producer{0};
inline DWORD g_workerTid = 0;
inline HANDLE g_worker = nullptr, g_wake = nullptr;
inline std::atomic<bool> g_quit{false};
inline std::atomic<bool> g_sleeping{false};
inline int g_bypass = 0;                       // producer only: > 0 inside a Section (calls run directly)
inline uint64_t g_leaveUnknown = 0;            // producer only: groups marked unknown when the outermost Section ends
inline bool g_protected = false;               // d3d11's multithread protection was on before Install
inline thread_local int t_mtDepth = 0;         // foreign thread inside ID3D11Multithread::Enter

constexpr uint64_t kRingBytes = 8ull << 20;
inline uint8_t* g_ring = nullptr;
alignas(64) inline std::atomic<uint64_t> g_head{0};
alignas(64) inline std::atomic<uint64_t> g_tail{0};
alignas(64) inline uint64_t g_wpos = 0;
alignas(64) inline std::atomic<uint64_t> g_wposPub{0};
inline uint64_t g_tailSeen = 0;

inline void Bump(std::atomic<uint64_t>& a, uint64_t n = 1) { a.store(a.load(std::memory_order_relaxed) + n, std::memory_order_relaxed); }
inline DWORD Tid() { return static_cast<DWORD>(__readgsdword(0x48)); }
inline int64_t Qpc() { LARGE_INTEGER q; QueryPerformanceCounter(&q); return q.QuadPart; }
inline bool InD3d11(const void* p) { const uintptr_t a = reinterpret_cast<uintptr_t>(p); return a >= g_d3dLo && a < g_d3dHi; }

// The private table's entries (and thunks): "d3d11's own entry" for the payload's table hooks above it.
inline bool IsBase(const void* p) {
  const uintptr_t a = reinterpret_cast<uintptr_t>(p), b = reinterpret_cast<uintptr_t>(g_thunks);
  return b && a >= b && a < b + kThunkBytes;
}

template <class F>
inline F Orig(int slot) { return reinterpret_cast<F>(g_obj[slot]); }

inline void Kill(const char* why);

// Worker only: d3d11's entry, or (another module's code found in d3d11's own table: someone patched it after Install)
// the last d3d11 entry of that slot, and the window is killed (doubt). Without a d3d11 entry ever seen: the entry.
template <class F>
inline F OrigW(int slot) {
  void* p = g_obj[slot];
  if (InD3d11(p)) { g_lastGood[slot] = p; return reinterpret_cast<F>(p); }
  Bump(g_stats.workerFallback);
  Kill("an entry of d3d11's context table is not d3d11's (patched after the install)");
  return reinterpret_cast<F>(g_lastGood[slot] ? g_lastGood[slot] : p);
}

struct Hdr { uint16_t slot; uint16_t flags; uint32_t bytes; };   // bytes = whole record, multiple of 16

// ---------------------------------------------------------------------------------------------------------------
// ring (single producer, single consumer)
inline void Publish() {
  g_head.store(g_wpos, std::memory_order_release);
  if (g_sleeping.load(std::memory_order_relaxed)) SetEvent(g_wake);
}

inline void ProcessPending(uint64_t upTo);

// r10: SetEvent only when the worker sleeps (WPR 20261209-1038: an unconditional SetEvent per drain was NtSetEvent,
// 41.9 % of the render thread's kernel time, 1.0 -> 21.7 ms/s with the window open). The worker stores g_sleeping
// (seq_cst) and reads g_head again (seq_cst) before it waits; a waiter stores g_head (seq_cst: Drain's store, a foreign
// waiter's locked CAS) and then reads g_sleeping (seq_cst). One of the two sees the other's store, so the worker never
// sleeps on work a waiter spins for. The spin loops call it again now and then: a head published by a plain release
// store (Commit's Publish) has no such pairing, and the worker's 1 ms wait timeout is then the only other way out.
inline void WakeIfSleeping() {
  if (g_sleeping.load(std::memory_order_seq_cst)) {
    g_stats.wakes.fetch_add(1, std::memory_order_relaxed);
    SetEvent(g_wake);
  }
}
constexpr uint32_t kRewakeSpins = 4096;   // pauses between two checks of a spinning waiter (tens of us)

// Producer: wait until the worker replayed everything written so far, then run the queued releases.
inline void Drain(int why, int slot = -1) {
  Bump(g_stats.waits[why]);
  if (slot >= 0) Bump(g_stats.perSlotDrained[slot]);
  g_head.store(g_wpos, std::memory_order_seq_cst);   // Publish(), paired with the worker's sleep check (above)
  if (g_tail.load(std::memory_order_acquire) != g_wpos) {
    const int64_t t0 = Qpc();
    WakeIfSleeping();
    for (uint32_t spin = 1; g_tail.load(std::memory_order_acquire) != g_wpos; ++spin) {
      _mm_pause();
      if (spin % kRewakeSpins == 0) WakeIfSleeping();
    }
    Bump(g_stats.waitTicks[why], static_cast<uint64_t>(Qpc() - t0));
  }
  g_tailSeen = g_wpos;
  ProcessPending(g_wpos);
}

// Another thread: wait until everything the producer had written ran. Inside ID3D11Multithread::Enter the thread
// already waited at Enter and holds d3d11's lock (the worker cannot run past that point meanwhile): no wait.
inline void ForeignWait() {
  if (t_mtDepth > 0) return;
  const uint64_t snap = g_wposPub.load(std::memory_order_acquire);
  uint64_t h = g_head.load(std::memory_order_relaxed);
  while (h < snap && !g_head.compare_exchange_weak(h, snap, std::memory_order_seq_cst, std::memory_order_relaxed)) {}
  g_stats.waits[wForeign].fetch_add(1, std::memory_order_relaxed);
  if (g_tail.load(std::memory_order_acquire) >= snap) return;
  const int64_t t0 = Qpc();
  WakeIfSleeping();
  for (uint32_t spin = 1; g_tail.load(std::memory_order_acquire) < snap; ++spin) {
    _mm_pause();
    if (spin % kRewakeSpins == 0) WakeIfSleeping();
  }
  g_stats.waitTicks[wForeign].fetch_add(static_cast<uint64_t>(Qpc() - t0), std::memory_order_relaxed);
}

inline uint8_t* Reserve(uint32_t bytes) {   // bytes: multiple of 16, < kRingBytes / 4
  uint64_t phys = g_wpos % kRingBytes;
  uint64_t need = bytes;
  if (phys + bytes > kRingBytes) need += kRingBytes - phys;
  if (g_wpos + need - g_tailSeen > kRingBytes) {
    g_tailSeen = g_tail.load(std::memory_order_acquire);
    if (g_wpos + need - g_tailSeen > kRingBytes) {
      Bump(g_stats.waits[wRingFull]);
      const int64_t t0 = Qpc();
      g_head.store(g_wpos, std::memory_order_seq_cst);   // Publish(), paired with the worker's sleep check
      WakeIfSleeping();
      for (uint32_t spin = 1; g_wpos + need - g_tailSeen > kRingBytes; ++spin) {
        _mm_pause();
        g_tailSeen = g_tail.load(std::memory_order_acquire);
        if (spin % kRewakeSpins == 0) WakeIfSleeping();
      }
      Bump(g_stats.waitTicks[wRingFull], static_cast<uint64_t>(Qpc() - t0));
    }
  }
  if (phys + bytes > kRingBytes) {
    Hdr* w = reinterpret_cast<Hdr*>(g_ring + phys);
    w->slot = sWrap; w->flags = 0; w->bytes = static_cast<uint32_t>(kRingBytes - phys);
    g_wpos += kRingBytes - phys;
    phys = 0;
  }
  return g_ring + phys;
}

inline uint32_t g_pendCount = 0;   // producer view of the release queue (see below)
inline void Commit(uint8_t* rec, int slot, uint32_t bytes, uint16_t flags = 0) {
  Hdr* h = reinterpret_cast<Hdr*>(rec);
  h->slot = static_cast<uint16_t>(slot); h->flags = flags; h->bytes = bytes;
  g_wpos += bytes;
  g_wposPub.store(g_wpos, std::memory_order_release);
  const uint64_t n = g_stats.recorded.load(std::memory_order_relaxed);
  if ((n & 7) == 7) Publish();   // every 8th record (a store per record bounces the line to the worker's core)
  if ((n & 63) == 63 && g_pendCount) ProcessPending(g_tail.load(std::memory_order_acquire));
  Bump(g_stats.recorded);
  Bump(g_stats.perSlotRecorded[slot]);
}

constexpr uint32_t Round16(size_t n) { return static_cast<uint32_t>((n + 15) & ~size_t(15)); }

// ---------------------------------------------------------------------------------------------------------------
// deferred final releases
// d3d11's objects share one IUnknown::Release implementation (InstallRelease finds it and checks every class the
// recorder names uses it). The hook: a release that would drop the last reference while the ring holds calls written
// before it is queued with that ring position and returns 0; the producer runs it once the worker passed the position.
// "Last reference" is read by an AddRef / Release pair (exact: no other thread can legally take a reference to an
// object whose only reference is being released).
using RefFn = ULONG(STDMETHODCALLTYPE*)(void*);
inline RefFn g_relOrig = nullptr, g_addOrig = nullptr;
inline void* g_relTarget = nullptr;
struct PendRel { void* p; uint64_t pos; };
constexpr uint32_t kPendCap = 1u << 16;
inline PendRel* g_pend = nullptr;
inline uint32_t g_pendHead = 0, g_pendTail = 0;   // under g_pendLock
inline SRWLOCK g_pendLock = SRWLOCK_INIT;
inline uint64_t g_pendBloom[64] = {};              // producer: pointers that may be queued (cleared when empty)
inline std::atomic<uint32_t> g_pendAll{0};          // queue length, any thread

inline uint32_t BloomBit(const void* p) { return static_cast<uint32_t>((reinterpret_cast<uintptr_t>(p) >> 4) * 0x9E3779B1u) >> 20; }
inline bool MaybePending(const void* p) {
  if (!g_pendAll.load(std::memory_order_relaxed)) return false;
  const uint32_t b = BloomBit(p);
  return (g_pendBloom[b >> 6] >> (b & 63)) & 1;
}

inline void Evict(void* p);   // view cache (below)

// Producer: run the queued releases whose ring position the worker passed (all of them when upTo = g_wpos after a drain).
inline void ProcessPending(uint64_t upTo) {
  if (!g_pendAll.load(std::memory_order_relaxed)) return;
  for (;;) {
    void* p = nullptr;
    AcquireSRWLockExclusive(&g_pendLock);
    if (g_pendTail != g_pendHead && g_pend[g_pendTail & (kPendCap - 1)].pos <= upTo) {
      p = g_pend[g_pendTail & (kPendCap - 1)].p;
      ++g_pendTail;
      g_pendAll.store(g_pendHead - g_pendTail, std::memory_order_relaxed);
    }
    if (g_pendTail == g_pendHead) memset(g_pendBloom, 0, sizeof(g_pendBloom));
    ReleaseSRWLockExclusive(&g_pendLock);
    g_pendCount = g_pendAll.load(std::memory_order_relaxed);
    if (!p) return;
    if (g_relOrig(p) == 0) Evict(p);
    Bump(g_stats.deferredDone);
  }
}

inline void DrainAll(int why);

inline bool Push(void* p, uint64_t pos, bool producer) {
  AcquireSRWLockExclusive(&g_pendLock);
  const bool ok = g_pendHead - g_pendTail < kPendCap;
  if (ok) {
    g_pend[g_pendHead & (kPendCap - 1)] = PendRel{p, pos};
    ++g_pendHead;
    g_pendAll.store(g_pendHead - g_pendTail, std::memory_order_relaxed);
    const uint32_t b = BloomBit(p);
    g_pendBloom[b >> 6] |= 1ull << (b & 63);   // a foreign writer races the producer's clear only into a false "maybe"
  }
  ReleaseSRWLockExclusive(&g_pendLock);
  if (producer) g_pendCount = g_pendAll.load(std::memory_order_relaxed);
  return ok;
}

inline void Tombstone(void* p);

inline ULONG STDMETHODCALLTYPE RelHook(void* p) {
  if (!g_active.load(std::memory_order_acquire)) return g_relOrig(p);
  const DWORD me = Tid();
  if (me == g_workerTid) return g_relOrig(p);
  const bool producer = me == g_producer.load(std::memory_order_relaxed);
  if (p == static_cast<void*>(g_ctx) || p == static_cast<void*>(g_dev)) {   // never queued: the device / context itself
    if (producer) Drain(wEnd); else ForeignWait();
    return g_relOrig(p);
  }
  const uint64_t pos = producer ? g_wpos : g_wposPub.load(std::memory_order_acquire);
  if (g_tail.load(std::memory_order_acquire) >= pos && !g_pendAll.load(std::memory_order_relaxed)) {
    if (!producer) Tombstone(p);   // before the object can be freed and its address reused (the cache is the producer's)
    const ULONG r = g_relOrig(p);
    if (producer && r == 0) Evict(p);
    return r;
  }
  const ULONG c = g_addOrig(p);   // the count before this release, + 1
  if (c > 2) { g_relOrig(p); return g_relOrig(p); }
  g_relOrig(p);                    // back to 1: the queue holds it
  if (!producer) {
    Tombstone(p);
    if (Push(p, pos, false)) { g_stats.foreignDeferred.fetch_add(1, std::memory_order_relaxed); return 0; }
    ForeignWait();
    return g_relOrig(p);
  }
  if (!Push(p, pos, true)) {
    Drain(wPendingFull);
    const ULONG r = g_relOrig(p);
    if (!r) Evict(p);
    return r;
  }
  Bump(g_stats.deferred);
  return 0;
}

// ---------------------------------------------------------------------------------------------------------------
// view / buffer info cache (producer; other threads only tombstone)
// For the hazard rules: the resource a view (or buffer) names, whether that resource can be bound both as an input
// (SRV / VB / IB) and an output (RTV / DSV / UAV / SO), and whether it is "plain" (one subresource; a DSV not read-only).
enum : uint32_t { kInCap = 1, kOutCap = 2, kPlain = 4 };
// shape (render target / depth views only): view dimension, width and height at the view's mip, array size, sample
// count and quality. d3d11 refuses an OM set whose views differ in shape; the shadow applies a set only when every
// view's shape is the same (stricter than d3d11: anything else is unknown).
struct CacheEnt { std::atomic<void*> key; void* res; uint32_t flags; uint32_t pad; uint32_t shape[6]; };
constexpr uint32_t kCacheBits = 16;
constexpr uint32_t kCacheSize = 1u << kCacheBits;
inline CacheEnt* g_cache = nullptr;
inline uint32_t g_cacheUsed = 0;   // producer: slots ever written (keys or tombstones) since the last clear
inline SRWLOCK g_cacheLock = SRWLOCK_INIT;   // a clear (producer) against a tombstone (other threads)
inline void* const kTomb = reinterpret_cast<void*>(1);

inline uint32_t CacheHash(const void* p) { return static_cast<uint32_t>(((reinterpret_cast<uintptr_t>(p) >> 4) * 0x9E3779B97F4A7C15ull) >> (64 - kCacheBits)); }

inline CacheEnt* CacheFind(const void* p) {
  if (!g_cache) return nullptr;
  for (uint32_t i = CacheHash(p), n = 0; n < 64; ++n, i = (i + 1) & (kCacheSize - 1)) {
    void* k = g_cache[i].key.load(std::memory_order_acquire);
    if (k == p) return &g_cache[i];
    if (!k) return nullptr;
  }
  return nullptr;
}
inline void Tombstone(void* p) {
  if (!g_cache) return;
  AcquireSRWLockShared(&g_cacheLock);
  for (uint32_t i = CacheHash(p), n = 0; n < 64; ++n, i = (i + 1) & (kCacheSize - 1)) {
    void* k = g_cache[i].key.load(std::memory_order_acquire);
    if (k == p) { g_cache[i].key.compare_exchange_strong(k, kTomb); break; }
    if (!k) break;
  }
  ReleaseSRWLockShared(&g_cacheLock);
}
inline void Evict(void* p) { if (CacheFind(p)) Tombstone(p); }
inline void CacheClear() {   // producer
  if (!g_cache) return;
  AcquireSRWLockExclusive(&g_cacheLock);
  for (uint32_t i = 0; i < kCacheSize; ++i) g_cache[i].key.store(nullptr, std::memory_order_relaxed);
  g_cacheUsed = 0;
  ReleaseSRWLockExclusive(&g_cacheLock);
}

inline uint32_t ResFlags(ID3D11Resource* r) {
  D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
  r->GetType(&dim);
  UINT bind = 0, subs = 1;
  switch (dim) {
    case D3D11_RESOURCE_DIMENSION_BUFFER: { D3D11_BUFFER_DESC d{}; static_cast<ID3D11Buffer*>(r)->GetDesc(&d); bind = d.BindFlags; break; }
    case D3D11_RESOURCE_DIMENSION_TEXTURE1D: { D3D11_TEXTURE1D_DESC d{}; static_cast<ID3D11Texture1D*>(r)->GetDesc(&d); bind = d.BindFlags; subs = d.MipLevels * d.ArraySize; break; }
    case D3D11_RESOURCE_DIMENSION_TEXTURE2D: { D3D11_TEXTURE2D_DESC d{}; static_cast<ID3D11Texture2D*>(r)->GetDesc(&d); bind = d.BindFlags; subs = d.MipLevels * d.ArraySize; break; }
    case D3D11_RESOURCE_DIMENSION_TEXTURE3D: { D3D11_TEXTURE3D_DESC d{}; static_cast<ID3D11Texture3D*>(r)->GetDesc(&d); bind = d.BindFlags; subs = d.MipLevels; break; }
    default: return 0;
  }
  uint32_t f = 0;
  if (bind & (D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER)) f |= kInCap;
  if (bind & (D3D11_BIND_RENDER_TARGET | D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_STREAM_OUTPUT)) f |= kOutCap;
  if (subs == 1) f |= kPlain;
  return f;
}

enum Kind : int { kSRV, kRTV, kDSV, kUAV, kBuf };

// Shape of a render target or depth view (CacheEnt::shape). shape[0] = 0: not known (never equal to another's).
inline void ViewShape(void* view, ID3D11Resource* r, int kind, uint32_t out[6]) {
  memset(out, 0, 6 * sizeof(uint32_t));
  D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
  r->GetType(&dim);
  uint32_t code = 0, mip = 0, arr = 1, w = 0, h = 1, cnt = 1, q = 0;
  if (kind == kRTV) {
    D3D11_RENDER_TARGET_VIEW_DESC d{};
    static_cast<ID3D11RenderTargetView*>(view)->GetDesc(&d);
    switch (d.ViewDimension) {
      case D3D11_RTV_DIMENSION_BUFFER: code = 1; w = d.Buffer.NumElements; break;
      case D3D11_RTV_DIMENSION_TEXTURE1D: code = 2; mip = d.Texture1D.MipSlice; break;
      case D3D11_RTV_DIMENSION_TEXTURE1DARRAY: code = 3; mip = d.Texture1DArray.MipSlice; arr = d.Texture1DArray.ArraySize; break;
      case D3D11_RTV_DIMENSION_TEXTURE2D: code = 4; mip = d.Texture2D.MipSlice; break;
      case D3D11_RTV_DIMENSION_TEXTURE2DARRAY: code = 5; mip = d.Texture2DArray.MipSlice; arr = d.Texture2DArray.ArraySize; break;
      case D3D11_RTV_DIMENSION_TEXTURE2DMS: code = 6; break;
      case D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY: code = 7; arr = d.Texture2DMSArray.ArraySize; break;
      case D3D11_RTV_DIMENSION_TEXTURE3D: code = 8; mip = d.Texture3D.MipSlice; arr = d.Texture3D.WSize; break;
      default: return;
    }
  } else {
    D3D11_DEPTH_STENCIL_VIEW_DESC d{};
    static_cast<ID3D11DepthStencilView*>(view)->GetDesc(&d);
    switch (d.ViewDimension) {
      case D3D11_DSV_DIMENSION_TEXTURE1D: code = 2; mip = d.Texture1D.MipSlice; break;
      case D3D11_DSV_DIMENSION_TEXTURE1DARRAY: code = 3; mip = d.Texture1DArray.MipSlice; arr = d.Texture1DArray.ArraySize; break;
      case D3D11_DSV_DIMENSION_TEXTURE2D: code = 4; mip = d.Texture2D.MipSlice; break;
      case D3D11_DSV_DIMENSION_TEXTURE2DARRAY: code = 5; mip = d.Texture2DArray.MipSlice; arr = d.Texture2DArray.ArraySize; break;
      case D3D11_DSV_DIMENSION_TEXTURE2DMS: code = 6; break;
      case D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY: code = 7; arr = d.Texture2DMSArray.ArraySize; break;
      default: return;
    }
  }
  switch (dim) {
    case D3D11_RESOURCE_DIMENSION_BUFFER: if (code != 1) return; break;
    case D3D11_RESOURCE_DIMENSION_TEXTURE1D: { D3D11_TEXTURE1D_DESC d{}; static_cast<ID3D11Texture1D*>(r)->GetDesc(&d); w = d.Width; break; }
    case D3D11_RESOURCE_DIMENSION_TEXTURE2D: { D3D11_TEXTURE2D_DESC d{}; static_cast<ID3D11Texture2D*>(r)->GetDesc(&d); w = d.Width; h = d.Height; cnt = d.SampleDesc.Count; q = d.SampleDesc.Quality; break; }
    case D3D11_RESOURCE_DIMENSION_TEXTURE3D: { D3D11_TEXTURE3D_DESC d{}; static_cast<ID3D11Texture3D*>(r)->GetDesc(&d); w = d.Width; h = d.Height; break; }
    default: return;
  }
  if (code != 1) { if (mip >= 32) return; w = (w >> mip) ? (w >> mip) : 1; h = (h >> mip) ? (h >> mip) : 1; }
  out[0] = code; out[1] = w; out[2] = h; out[3] = arr; out[4] = cnt; out[5] = q;
}
// Info of a non-null view / buffer: res + flags. One GetResource / GetDesc per object for its lifetime.
inline const CacheEnt* Info(void* p, int kind) {
  if (CacheEnt* e = CacheFind(p)) return e;
  if (g_cacheUsed >= kCacheSize / 2) CacheClear();   // too many keys / tombstones: start over (tombstones wait on the lock)
  // An object nobody holds any more (still bound in d3d11, destroyed by d3d11 later without a Release we see) is not
  // cached: its address may come back as another object. Its info is computed into a scratch entry instead.
  bool zombie = false;
  {
    const ULONG c = static_cast<IUnknown*>(p)->AddRef();
    if (g_relOrig) g_relOrig(p); else static_cast<IUnknown*>(p)->Release();
    zombie = c == 1;
  }
  void* res = p;
  uint32_t f = 0, shape[6] = {};
  if (kind == kBuf) {
    f = ResFlags(static_cast<ID3D11Resource*>(p));
  } else {
    ID3D11Resource* r = nullptr;
    static_cast<ID3D11View*>(p)->GetResource(&r);
    if (r) {
      res = r;
      f = ResFlags(r);
      if (kind == kDSV) {
        D3D11_DEPTH_STENCIL_VIEW_DESC d{};
        static_cast<ID3D11DepthStencilView*>(p)->GetDesc(&d);
        if (d.Flags) f &= ~kPlain;
      }
      if (kind == kRTV || kind == kDSV) ViewShape(p, r, kind, shape);
      r->Release();   // the view keeps its resource alive
    }
  }
  if (zombie) {
    static CacheEnt scratch[2];   // two alive at once at most (a caller compares two entries' shapes by copy)
    static int next = 0;
    CacheEnt& e = scratch[next ^= 1];
    e.key.store(p, std::memory_order_relaxed); e.res = res; e.flags = f; memcpy(e.shape, shape, sizeof(shape));
    return &e;
  }
  for (;;) {
    for (uint32_t i = CacheHash(p), n = 0; n < 64; ++n, i = (i + 1) & (kCacheSize - 1)) {
      void* k = g_cache[i].key.load(std::memory_order_relaxed);
      if (k == nullptr || k == kTomb) {
        g_cache[i].res = res; g_cache[i].flags = f; memcpy(g_cache[i].shape, shape, sizeof(shape));
        if (!k) ++g_cacheUsed;
        g_cache[i].key.store(p, std::memory_order_release);
        return &g_cache[i];
      }
    }
    CacheClear();   // 64 probes full (Find / Tombstone look no further): start over
  }
}

// ---------------------------------------------------------------------------------------------------------------
// shadow of the context state (producer)
constexpr int kSrvN = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;     // 128
constexpr int kSampN = D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT;           // 16
constexpr int kCbN = D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT; // 14
constexpr int kVbN = D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT;         // 32
constexpr int kUavN = D3D11_1_UAV_SLOT_COUNT;                           // 64 (array size)
inline int g_uavSlots = kUavN;   // the device's: 64 at feature level 11_1, else 8 (Install)
constexpr int kVpN = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;  // 16

struct StageSh {
  void* srv[kSrvN];
  void* srvRes[kSrvN];       // resource of an SRV whose resource can also be an output (else null)
  uint8_t srvPlain[kSrvN];
  void* samp[kSampN];
  void* cb[kCbN];
  uint32_t cbFirst[kCbN], cbNum[kCbN];
  uint32_t cb1Known;         // bit i: cbFirst / cbNum of slot i are d3d11's answer
  void* shader;
  uint32_t classInst;        // set with class instances (getters with instance arrays drain)
  uint64_t srvHaz[2];        // bit i: srvRes[i] != null
};
struct Out { void* res; uint8_t plain; uint8_t where; uint16_t slot; };   // a bound output
enum : uint8_t { oRTV, oDSV, oOMUAV, oCSUAV, oSO };
struct Shadow {
  StageSh st[kStages];
  void* layout;
  void* vb[kVbN]; uint32_t vbStride[kVbN], vbOff[kVbN]; uint8_t vbHaz[kVbN];   // vbHaz: the buffer can also be an output
  void* ib; uint32_t ibFmt, ibOff; uint8_t ibHaz;
  uint32_t topo;
  void* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]; void* dsv;
  void* omUav[kUavN];
  void* csUav[kUavN];
  void* blend; float bf[4]; uint32_t mask;
  void* dss; uint32_t sref;
  void* rs;
  uint32_t nVP; D3D11_VIEWPORT vp[kVpN];
  uint32_t nSC; D3D11_RECT sc[kVpN];
  void* so[D3D11_SO_BUFFER_SLOT_COUNT];
  void* pred; BOOL predValue;
  Out outs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT + 1 + 2 * kUavN + D3D11_SO_BUFFER_SLOT_COUNT];
  uint32_t nOuts;
};

// Groups of the shadow that can be unknown (bit set: the next getter of that group drains and reads d3d11 back).
constexpr uint64_t GSrv(int s) { return 1ull << s; }
constexpr uint64_t GSamp(int s) { return 1ull << (6 + s); }
constexpr uint64_t GCb(int s) { return 1ull << (12 + s); }
constexpr uint64_t GShader(int s) { return 1ull << (18 + s); }
constexpr uint64_t GLayout = 1ull << 24, GVb = 1ull << 25, GIb = 1ull << 26, GTopo = 1ull << 27, GOmRt = 1ull << 28,
                   GOmUav = 1ull << 29, GBlend = 1ull << 30, GDepth = 1ull << 31, GRs = 1ull << 32, GVp = 1ull << 33,
                   GSc = 1ull << 34, GCsUav = 1ull << 35, GSo = 1ull << 36, GPred = 1ull << 37;
constexpr uint64_t GAll = (1ull << 38) - 1;
static_assert(GAll == (1ull << kGroupN) - 1, "Stats::resyncGroup has one counter per shadow group");
// r10 log: a group's name (bit index)
inline const char* GroupName(int bit, char* buf, size_t n) {
  static const char* const kSt[kStages] = {"VS", "HS", "DS", "GS", "PS", "CS"};
  static const char* const kMisc[] = {"input layout", "vertex buffers", "index buffer", "topology", "OM render targets",
                                      "OM UAVs", "blend", "depth-stencil", "rasterizer", "viewports", "scissors",
                                      "CS UAVs", "stream-out", "predication"};
  if (bit < 24) {
    static const char* const kKind[4] = {"SRVs", "samplers", "constant buffers", "shader"};
    snprintf(buf, n, "%s %s", kSt[bit % 6], kKind[bit / 6]);
    return buf;
  }
  return bit - 24 < static_cast<int>(sizeof(kMisc) / sizeof(kMisc[0])) ? kMisc[bit - 24] : "?";
}
constexpr uint64_t GAllSrv = 0x3f, GInputs = GAllSrv | GVb | GIb, GOutputs = GOmRt | GOmUav | GCsUav | GSo;

inline Shadow* g_sh = nullptr;
inline uint64_t g_unknown = GAll;
inline std::atomic<uint64_t> g_foreignDirty{0};

inline void Unknown(uint64_t g) { g_unknown |= g; Bump(g_stats.unknownMarks); }

inline void TaintClear();
inline void ShadowDefaults() {   // ClearState / ExecuteCommandList(FALSE): d3d11's documented defaults
  Shadow& s = *g_sh;
  memset(&s, 0, sizeof(s));
  s.topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  s.bf[0] = s.bf[1] = s.bf[2] = s.bf[3] = 1.f;
  s.mask = 0xffffffffu;
  s.ibFmt = DXGI_FORMAT_UNKNOWN;
  // Getters of constant buffer offsets after a clear: not assumed (cb1Known = 0, a getter reads d3d11 back once).
  // Vertex buffers: d3d11 zeroes the stride / offset only of slots that held a buffer; an empty slot keeps the values
  // last set (probed on WARP and the RTX driver): read back.
  g_unknown = GVb;
  TaintClear();   // d3d11 unbound everything: no binding of the old state is left to conflict with
  // g_foreignDirty is kept: a foreign thread marks it before its call runs, so its call may land after this clear
}

// outputs list (rebuilt on every output set)
inline void AddOut(void* res, bool plain, uint8_t where, int slot) {
  Shadow& s = *g_sh;
  s.outs[s.nOuts++] = Out{res, static_cast<uint8_t>(plain), where, static_cast<uint16_t>(slot)};
}
inline void RebuildOuts() {
  Shadow& s = *g_sh;
  s.nOuts = 0;
  for (int i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
    if (s.rtv[i]) { const CacheEnt* e = Info(s.rtv[i], kRTV); AddOut(e->res, e->flags & kPlain, oRTV, i); }
  if (s.dsv) { const CacheEnt* e = Info(s.dsv, kDSV); AddOut(e->res, e->flags & kPlain, oDSV, 0); }
  for (int i = 0; i < kUavN; ++i)
    if (s.omUav[i]) { const CacheEnt* e = Info(s.omUav[i], kUAV); AddOut(e->res, e->flags & kPlain, oOMUAV, i); }
  for (int i = 0; i < kUavN; ++i)
    if (s.csUav[i]) { const CacheEnt* e = Info(s.csUav[i], kUAV); AddOut(e->res, e->flags & kPlain, oCSUAV, i); }
  for (int i = 0; i < D3D11_SO_BUFFER_SLOT_COUNT; ++i)
    if (s.so[i]) AddOut(s.so[i], true, oSO, i);
}

// The outputs list describes d3d11's outputs only while no output group is unknown; otherwise no input can be decided.
inline bool OutsKnown() { return !(g_unknown & GOutputs); }

// Tainted resources: named by an output set that conflicted with another output binding (the same UAV in two CS slots,
// a UAV on the OM and on CS, a render target that is a CS UAV, ...) or whose conflicts could not be checked (outputs
// unknown). d3d11 resolves such a conflict in its hazard tracking without always changing what its getters report
// (seen on WARP and the RTX driver: an SRV of a UAV that the CS getter still lists is bound). Every hazard decision on a
// tainted resource is unknown, until ClearState / ExecuteCommandList(FALSE) / a new window. A read-back of every
// output group keeps only the taints of resources d3d11 then lists as outputs (TaintPrune: the state seen so far is a
// listed binding d3d11 may not enforce; a resource bound nowhere has none left). The list is kept per state object
// across SwapDeviceContextState with the shadow.
constexpr uint32_t kTaintN = 32;
inline void* g_taint[kTaintN] = {};
inline uint32_t g_nTaint = 0;
inline bool g_taintAll = false;   // the list overflowed: every resource counts as tainted
inline void TaintClear() { g_nTaint = 0; g_taintAll = false; }
struct TaintSet { void* r[kTaintN]; uint32_t n; bool all; };
inline void TaintSave(TaintSet& t) { memcpy(t.r, g_taint, sizeof(g_taint)); t.n = g_nTaint; t.all = g_taintAll; }
inline void TaintLoad(const TaintSet& t) { memcpy(g_taint, t.r, sizeof(g_taint)); g_nTaint = t.n; g_taintAll = t.all; }
inline bool Tainted(const void* res) {
  if (g_taintAll) return true;
  for (uint32_t i = 0; i < g_nTaint; ++i) if (g_taint[i] == res) return true;
  return false;
}
inline void Taint(void* res) {
  if (!res || Tainted(res)) return;
  if (g_nTaint < kTaintN) g_taint[g_nTaint++] = res; else g_taintAll = true;
  Bump(g_stats.hazardUnknown);
}
// Every output group was just read back (outputs list rebuilt from d3d11's answers): keep the taints of listed outputs.
inline void TaintPrune() {
  const Shadow& s = *g_sh;
  void* keep[kTaintN]; uint32_t n = 0; bool all = false;
  for (uint32_t o = 0; o < s.nOuts; ++o) {
    void* r = s.outs[o].res;
    if (!Tainted(r)) continue;
    bool dup = false;
    for (uint32_t k = 0; k < n; ++k) if (keep[k] == r) dup = true;
    if (dup) continue;
    if (n < kTaintN) keep[n++] = r; else all = true;
  }
  memcpy(g_taint, keep, sizeof(void*) * n); g_nTaint = n; g_taintAll = all;
}
// The views of an output set about to be applied (before the shadow's arrays change): a resource named twice, or bound
// at another output point than the ones this call replaces (replacedWhere bits; for CS UAVs only slots csLo..csHi-1),
// or any of them while the outputs this call does not replace are unknown (blindGroups): tainted. UAV points (OM or
// CS) count as replaced only in slots csLo..csHi-1.
struct VArg { void* v; int kind; };
inline void TaintConflicts(const VArg* a, UINT n, uint8_t replacedWhere, UINT csLo, UINT csHi, uint64_t blindGroups);

// An input (SRV / VB / IB) and an output of one resource bound at the same time (a state d3d11 re-applies on
// ExecuteCommandList(TRUE) and SwapDeviceContextState, resolving conflicts on the way).
inline bool InOutOverlap();
// An input (SRV / VB / IB) about to be bound whose resource can also be an output: bound as an output now?
// 0 no overlap (bind it), 1 exact (d3d11 binds NULL instead: both plain), 2 unknown.
inline int InputHazard(void* res, bool plain) {
  const Shadow& s = *g_sh;
  if (Tainted(res)) return 2;
  // against a UAV (CS or OM): unknown. d3d11 can list a UAV whose hazard it no longer enforces after sequences the
  // shadow does not model (seen in random call walks on WARP and the RTX driver, never in isolated probes), so an SRV
  // of a listed UAV may bind; only render targets, depth and stream-out decide exactly.
  for (uint32_t i = 0; i < s.nOuts; ++i)
    if (s.outs[i].res == res)
      return plain && s.outs[i].plain && s.outs[i].where != oCSUAV && s.outs[i].where != oOMUAV ? 1 : 2;
  return 0;
}
// r10 counters: why an input bind just made its group unknown (the outputs were unknown, the resource is tainted, or
// it is bound as an output in a way the shadow does not decide exactly). Statistics only.
inline void NoteInputUnknown(const void* res) {
  if (!OutsKnown()) Bump(g_stats.inBlind);
  else if (Tainted(res)) Bump(g_stats.inTainted);
  else Bump(g_stats.inOverlap);
}
// The same for a vertex / index buffer: exact only against a stream-out target (probed: d3d11 binds NULL and keeps the
// stride / offset / format given); a buffer bound as a UAV or render target is not probed: unknown.
inline int InputHazardBuf(void* res) {
  const Shadow& s = *g_sh;
  if (Tainted(res)) return 2;
  for (uint32_t i = 0; i < s.nOuts; ++i)
    if (s.outs[i].res == res) return s.outs[i].where == oSO ? 1 : 2;
  return 0;
}

// Outputs about to be bound (the new RTVs / DSV / UAVs / SO targets): inputs of the same resource are unbound by d3d11
// (both plain: exact) or unknown. Called after the output arrays were updated and RebuildOuts ran, with the groups of
// outputs just set (so an overlap with the other pipeline's outputs is unknown: which one d3d11 keeps is not modelled).
// CS UAVs: only the slots this call set (csLo..csHi-1) unbind inputs; d3d11 does not re-check the other slots.
inline void OutputHazards(uint8_t setMaskWhere, UINT csLo = 0, UINT csHi = 0) {
  Shadow& s = *g_sh;
  for (uint32_t o = 0; o < s.nOuts; ++o) {
    const Out& out = s.outs[o];
    if (!((setMaskWhere >> out.where) & 1)) continue;
    if (out.where == oCSUAV && (out.slot < csLo || out.slot >= csHi)) continue;
    // the same resource twice among the outputs: unknown (d3d11 may refuse the call or unbind one of them)
    for (uint32_t k = 0; k < s.nOuts; ++k)
      if (k != o && s.outs[k].res == out.res) { Unknown(GOutputs | GInputs); Taint(out.res); }
    const bool tainted = Tainted(out.res);
    for (int st = 0; st < kStages; ++st) {
      StageSh& t = s.st[st];
      for (int w = 0; w < 2; ++w)
        for (uint64_t bits = t.srvHaz[w]; bits; bits &= bits - 1) {
          const int i = w * 64 + static_cast<int>(_tzcnt_u64(bits));
          if (t.srvRes[i] != out.res) continue;
          if (out.plain && t.srvPlain[i] && !tainted) {
            t.srv[i] = nullptr; t.srvRes[i] = nullptr; t.srvHaz[w] &= ~(1ull << (i & 63));
            Bump(g_stats.hazardExact);
          } else {
            Unknown(GSrv(st)); Bump(g_stats.hazardUnknown);
          }
        }
    }
    // a vertex buffer that becomes a stream-out target: d3d11 unbinds it and zeroes its stride and offset (probed on
    // WARP and the RTX driver); against any other output kind: not probed, unknown
    for (int i = 0; i < kVbN; ++i)
      if (s.vbHaz[i] && s.vb[i] == out.res) {
        if (out.where == oSO && !tainted) { s.vb[i] = nullptr; s.vbHaz[i] = 0; s.vbStride[i] = 0; s.vbOff[i] = 0; Bump(g_stats.hazardExact); }
        else { Unknown(GVb); Bump(g_stats.hazardUnknown); }
      }
    // the index buffer: d3d11 keeps it when the buffer becomes a stream-out target (probed); not modelled: unknown
    if (s.ibHaz && s.ib == out.res) { Unknown(GIb); Bump(g_stats.hazardUnknown); }
  }
}

inline void TaintConflicts(const VArg* a, UINT n, uint8_t replacedWhere, UINT csLo, UINT csHi, uint64_t blindGroups) {
  void* res[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT + 1 + kUavN];
  UINT m = 0;
  for (UINT i = 0; i < n && m < sizeof(res) / sizeof(res[0]); ++i)
    if (a[i].v) res[m++] = a[i].kind == kBuf ? a[i].v : Info(a[i].v, a[i].kind)->res;
  const Shadow& s = *g_sh;
  const bool blind = (g_unknown & blindGroups) != 0;
  bool any = false;
  for (UINT i = 0; i < m; ++i) {
    bool c = blind;
    for (UINT k = 0; k < m && !c; ++k) if (k != i && res[k] == res[i]) c = true;
    for (uint32_t o = 0; o < s.nOuts && !c; ++o) {
      const Out& out = s.outs[o];
      if (out.res != res[i]) continue;
      const bool uavPoint = out.where == oCSUAV || out.where == oOMUAV;
      const bool replaced = ((replacedWhere >> out.where) & 1) && (!uavPoint || (out.slot >= csLo && out.slot < csHi));
      if (!replaced) c = true;
    }
    if (c) { Taint(res[i]); any = true; }
  }
  // A conflicting set can leave d3d11's getters listing the previous occupant of a slot it replaced while that
  // occupant's hazard is no longer enforced (probed: CSSetUnorderedAccessViews naming one UAV twice lists the old UAV
  // of the second slot, and an SRV of it binds). Every output bound before the call is tainted too; when those
  // outputs are not known, every resource is.
  if (any) {
    if (!OutsKnown()) { if (!g_taintAll) Bump(g_stats.hazardUnknown); g_taintAll = true; }
    else for (uint32_t o = 0; o < s.nOuts; ++o) Taint(s.outs[o].res);
  }
}
inline bool InOutOverlap() {
  const Shadow& s = *g_sh;
  for (uint32_t o = 0; o < s.nOuts; ++o) {
    const void* r = s.outs[o].res;
    for (int st = 0; st < kStages; ++st)
      for (int i = 0; i < kSrvN; ++i) if (s.st[st].srvRes[i] == r) return true;
    for (int i = 0; i < kVbN; ++i) if (s.vbHaz[i] && s.vb[i] == r) return true;
    if (s.ibHaz && s.ib == r) return true;
  }
  return false;
}

// --- setters' shadow updates (return false: the call is not one the shadow models; the group was made unknown)
template <int ST>
inline void ShSrv(UINT start, UINT n, ID3D11ShaderResourceView* const* pp) {
  StageSh& t = g_sh->st[ST];
  if (start > kSrvN || n > kSrvN - start || (n && !pp)) { Unknown(GSrv(ST)); return; }
  for (UINT i = 0; i < n; ++i) {
    void* v = pp[i];
    const UINT k = start + i;
    t.srvRes[k] = nullptr; t.srvPlain[k] = 0; t.srvHaz[k >> 6] &= ~(1ull << (k & 63));
    if (v) {
      const CacheEnt* e = Info(v, kSRV);
      if ((e->flags & (kInCap | kOutCap)) == (kInCap | kOutCap)) {
        const int h = OutsKnown() ? InputHazard(e->res, e->flags & kPlain) : 2;
        if (h == 1) { v = nullptr; Bump(g_stats.hazardExact); }
        else if (h == 2) { Unknown(GSrv(ST)); Bump(g_stats.hazardUnknown); NoteInputUnknown(e->res); }
        else { t.srvRes[k] = e->res; t.srvPlain[k] = static_cast<uint8_t>((e->flags & kPlain) != 0); t.srvHaz[k >> 6] |= 1ull << (k & 63); }
      }
    }
    t.srv[k] = v;
  }
}
template <int ST>
inline void ShSamp(UINT start, UINT n, ID3D11SamplerState* const* pp) {
  StageSh& t = g_sh->st[ST];
  if (start > kSampN || n > kSampN - start || (n && !pp)) { Unknown(GSamp(ST)); return; }
  for (UINT i = 0; i < n; ++i) t.samp[start + i] = pp[i];
}
template <int ST>
inline void ShCb(UINT start, UINT n, ID3D11Buffer* const* pp) {
  StageSh& t = g_sh->st[ST];
  if (start > kCbN || n > kCbN - start || (n && !pp)) { Unknown(GCb(ST)); return; }
  for (UINT i = 0; i < n; ++i) { t.cb[start + i] = pp[i]; t.cb1Known &= ~(1u << (start + i)); }
}
template <int ST>
inline void ShCb1(UINT start, UINT n, ID3D11Buffer* const* pp, const UINT* first, const UINT* num) {
  StageSh& t = g_sh->st[ST];
  if (start > kCbN || n > kCbN - start || (n && !pp)) { Unknown(GCb(ST)); return; }
  for (UINT i = 0; i < n; ++i) {
    const UINT k = start + i;
    t.cb[k] = pp[i];
    if (first && num && pp[i]) { t.cbFirst[k] = first[i]; t.cbNum[k] = num[i]; t.cb1Known |= 1u << k; }
    else t.cb1Known &= ~(1u << k);
  }
}
template <int ST>
inline void ShShader(void* s, UINT nci) { g_sh->st[ST].shader = s; g_sh->st[ST].classInst = nci; }

inline void ShVb(UINT start, UINT n, ID3D11Buffer* const* b, const UINT* str, const UINT* off) {
  Shadow& s = *g_sh;
  if (start > kVbN || n > kVbN - start || (n && (!b || !str || !off))) { Unknown(GVb); return; }
  for (UINT i = 0; i < n; ++i) {
    const UINT k = start + i;
    void* v = b[i];
    s.vbHaz[k] = 0;
    if (v) {
      const CacheEnt* e = Info(v, kBuf);
      if ((e->flags & (kInCap | kOutCap)) == (kInCap | kOutCap)) {
        const int h = OutsKnown() ? InputHazardBuf(v) : 2;
        if (h == 1) { v = nullptr; Bump(g_stats.hazardExact); }
        else if (h == 2) { Unknown(GVb); Bump(g_stats.hazardUnknown); NoteInputUnknown(v); }
        else s.vbHaz[k] = 1;
      }
    }
    s.vb[k] = v; s.vbStride[k] = str[i]; s.vbOff[k] = off[i];
  }
}
inline void ShIb(ID3D11Buffer* b, DXGI_FORMAT f, UINT off) {
  Shadow& s = *g_sh;
  void* v = b;
  s.ibHaz = 0;
  if (v) {
    const CacheEnt* e = Info(v, kBuf);
    if ((e->flags & (kInCap | kOutCap)) == (kInCap | kOutCap)) {
      const int h = OutsKnown() ? InputHazardBuf(v) : 2;
      if (h == 1) { v = nullptr; Bump(g_stats.hazardExact); }
      else if (h == 2) { Unknown(GIb); Bump(g_stats.hazardUnknown); NoteInputUnknown(v); }
      else s.ibHaz = 1;
    }
  }
  s.ib = v; s.ibFmt = f; s.ibOff = off;
}
inline void ShOmRt(UINT n, ID3D11RenderTargetView* const* rt, ID3D11DepthStencilView* ds) {
  Shadow& s = *g_sh;
  if (n > D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT || (n && !rt)) { Unknown(GOmRt | GOmUav | GInputs); return; }
  {
    VArg a[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT + 1];
    for (UINT i = 0; i < n; ++i) a[i] = VArg{rt[i], kRTV};
    a[n] = VArg{ds, kDSV};
    TaintConflicts(a, n + 1, (1 << oRTV) | (1 << oDSV), 0, 0, GOmUav | GCsUav | GSo);
  }
  // OM UAVs share the slot space with render targets: any bound UAV makes the outcome unmodelled
  // the other outputs unknown: neither the slot sharing with OM UAVs nor the overlaps can be decided
  if (g_unknown & (GOmUav | GCsUav | GSo)) { Unknown(GOmRt | GOmUav | GInputs | GCsUav); return; }
  for (int i = 0; i < kUavN; ++i) if (s.omUav[i]) { Unknown(GOmRt | GOmUav | GInputs); return; }
  // d3d11 refuses a set whose views differ in shape or name the same resource twice (the state it keeps then is not
  // modelled): applied only when every view has one known shape and its own resource
  {
    uint32_t first[6] = {}; bool have = false;   // a copy: a later Info may start the cache over
    void* seen[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT + 1]; UINT nSeen = 0;
    bool ok = true;
    for (UINT i = 0; i <= n && ok; ++i) {
      void* v = i < n ? static_cast<void*>(rt[i]) : static_cast<void*>(ds);
      if (!v) continue;
      const CacheEnt* e = Info(v, i < n ? kRTV : kDSV);
      if (!e->shape[0] || (have && memcmp(first, e->shape, sizeof(first)) != 0)) ok = false;
      for (UINT k = 0; k < nSeen && ok; ++k) if (seen[k] == e->res) ok = false;
      if (!have) { memcpy(first, e->shape, sizeof(first)); have = true; }
      seen[nSeen++] = e->res;
    }
    if (!ok) { Unknown(GOmRt | GOmUav | GInputs | GCsUav); Bump(g_stats.hazardUnknown); return; }
  }
  for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) s.rtv[i] = i < n ? rt[i] : nullptr;
  s.dsv = ds;
  g_unknown &= ~GOmRt;   // the whole set is the shadow's again (an overlap found below marks it unknown again)
  RebuildOuts();
  OutputHazards((1 << oRTV) | (1 << oDSV));
}
inline void ShOmRtUav(UINT nRT, ID3D11RenderTargetView* const* rt, ID3D11DepthStencilView* ds, UINT uavStart, UINT nUAV,
                      ID3D11UnorderedAccessView* const* uav) {
  const bool keepRT = nRT == D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, keepU = nUAV == D3D11_KEEP_UNORDERED_ACCESS_VIEWS;
  if (keepU) {
    if (!keepRT) ShOmRt(nRT, rt, ds);
    return;
  }
  // UAVs: d3d11's slot rules between render targets and UAVs are not modelled; reads back on the next getter. The
  // views' conflicts with other outputs still taint (the read-back may list a binding d3d11 no longer enforces).
  {
    VArg a[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT + 1 + kUavN];
    UINT m = 0;
    if (!keepRT && nRT <= D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT && (rt || !nRT)) {
      for (UINT i = 0; i < nRT; ++i) a[m++] = VArg{rt[i], kRTV};
      a[m++] = VArg{ds, kDSV};
    }
    const bool uavOk = uav && uavStart < static_cast<UINT>(kUavN) && nUAV <= kUavN - uavStart;
    if (uavOk) for (UINT i = 0; i < nUAV; ++i) a[m++] = VArg{uav[i], kUAV};
    const uint8_t repl = static_cast<uint8_t>((keepRT ? 0 : (1 << oRTV) | (1 << oDSV)) | (uavOk ? 1 << oOMUAV : 0));
    TaintConflicts(a, m, repl, uavOk ? uavStart : 0, uavOk ? uavStart + nUAV : 0, GCsUav | GSo | (keepRT ? GOmRt : 0) | (uavOk ? 0 : GOmUav));
  }
  Unknown(GOmRt | GOmUav | GInputs | GCsUav);
}
inline void ShCsUav(UINT start, UINT n, ID3D11UnorderedAccessView* const* u) {
  Shadow& s = *g_sh;
  if (start > static_cast<UINT>(g_uavSlots) || n > g_uavSlots - start || (n && !u)) { Unknown(GCsUav | GInputs | GOmRt | GOmUav); return; }
  {
    VArg a[kUavN];
    for (UINT i = 0; i < n; ++i) a[i] = VArg{u[i], kUAV};
    TaintConflicts(a, n, 1 << oCSUAV, start, start + n, GOmRt | GOmUav | GSo | GCsUav);
  }
  for (UINT i = 0; i < n; ++i) s.csUav[start + i] = u[i];
  if (g_unknown & (GCsUav | GOmRt | GOmUav | GSo)) { Unknown(GCsUav | GInputs | GOmRt | GOmUav); return; }
  RebuildOuts();
  // a CS UAV of a resource bound on the OM (or the reverse): which binding d3d11 keeps is not modelled
  for (uint32_t i = 0; i < s.nOuts; ++i)
    if (s.outs[i].where == oCSUAV)
      for (uint32_t k = 0; k < s.nOuts; ++k)
        if (s.outs[k].where != oCSUAV && s.outs[k].res == s.outs[i].res) { Unknown(GOmRt | GOmUav | GCsUav | GSo); Bump(g_stats.hazardUnknown); }
  OutputHazards(1 << oCSUAV, start, start + n);
}
inline void ShSo(UINT n, ID3D11Buffer* const* b, const UINT* off) {
  Shadow& s = *g_sh;
  (void)off;
  if (n > D3D11_SO_BUFFER_SLOT_COUNT || (n && !b)) { Unknown(GSo | GInputs); return; }
  {
    VArg a[D3D11_SO_BUFFER_SLOT_COUNT];
    for (UINT i = 0; i < n; ++i) a[i] = VArg{b[i], kBuf};
    TaintConflicts(a, n, 1 << oSO, 0, 0, GOmRt | GOmUav | GCsUav);
  }
  for (UINT i = 0; i < D3D11_SO_BUFFER_SLOT_COUNT; ++i) s.so[i] = i < n ? b[i] : nullptr;
  if (g_unknown & (GOmRt | GOmUav | GCsUav)) { Unknown(GSo | GInputs | GOutputs); return; }
  g_unknown &= ~GSo;   // the whole set is the shadow's again (an overlap found below marks it unknown again)
  RebuildOuts();
  OutputHazards(1 << oSO);
}

// ---------------------------------------------------------------------------------------------------------------
// modes
enum Mode : int { kDirect, kRecord, kBypass, kForeign };
inline void CloseForKill();
inline int GetMode() {
  if (!g_active.load(std::memory_order_relaxed)) return kDirect;
  const DWORD t = Tid();
  if (t != g_producer.load(std::memory_order_relaxed)) return t == g_workerTid ? kDirect : kForeign;
  if (g_killReq.load(std::memory_order_relaxed)) { CloseForKill(); return kDirect; }
  // another thread's setter changed d3d11 behind the shadow: unknown before any shadow update or hazard decision
  if (g_foreignDirty.load(std::memory_order_relaxed)) g_unknown |= g_foreignDirty.exchange(0, std::memory_order_relaxed);
  return g_bypass ? kBypass : kRecord;
}
// A setter from another thread changed d3d11's state behind the shadow: all of it is read back when next asked.
inline void ForeignSet() { ForeignWait(); g_foreignDirty.fetch_or(GAll, std::memory_order_relaxed); }
// ... and again once the foreign call returned: the producer may have merged the first mark and read d3d11 back
// before that call landed.
struct ForeignGuard {
  bool on = false;
  ~ForeignGuard() { if (on) g_foreignDirty.fetch_or(GAll, std::memory_order_relaxed); }
};

// ---------------------------------------------------------------------------------------------------------------
// recorders. Layout of every record: Hdr (8 bytes), then the fields below, padded to 16.
using C = ID3D11DeviceContext1;

// --- stage arrays (SRV / CB / sampler): start, n, pointers
struct RArr { Hdr h; uint32_t start, n; void* p[1]; };
template <int S, int ST, int K, class T>   // K: 0 SRV, 1 sampler, 2 CB
void STDMETHODCALLTYPE RecArr(C* self, UINT start, UINT n, T* const* pp) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, UINT, T* const*);
  const int m = GetMode(); ForeignGuard fg_;
  if (m == kRecord || m == kBypass) {
    if (K == 0) ShSrv<ST>(start, n, reinterpret_cast<ID3D11ShaderResourceView* const*>(pp));
    else if (K == 1) ShSamp<ST>(start, n, reinterpret_cast<ID3D11SamplerState* const*>(pp));
    else ShCb<ST>(start, n, reinterpret_cast<ID3D11Buffer* const*>(pp));
    if (m == kRecord && n <= D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT) {
      const uint32_t bytes = Round16(offsetof(RArr, p) + sizeof(void*) * (n ? n : 1));
      RArr* r = reinterpret_cast<RArr*>(Reserve(bytes));
      r->start = start; r->n = n;
      for (UINT i = 0; i < n; ++i) r->p[i] = pp ? pp[i] : nullptr;
      Commit(reinterpret_cast<uint8_t*>(r), S, bytes, pp ? 0 : 1);
      return;
    }
    if (m == kRecord) Drain(wArgs, S);
  } else if (m == kForeign) {
    ForeignSet(); fg_.on = true;
  }
  Orig<F>(S)(self, start, n, pp);
}

// --- shaders (with class instances: drain and run directly)
struct RShader { Hdr h; void* s; };
template <int S, int ST, class T>
void STDMETHODCALLTYPE RecShader(C* self, T* s, ID3D11ClassInstance* const* ci, UINT nci) {
  using F = void(STDMETHODCALLTYPE*)(C*, T*, ID3D11ClassInstance* const*, UINT);
  const int m = GetMode(); ForeignGuard fg_;
  if (m == kRecord || m == kBypass) {
    ShShader<ST>(s, nci);
    if (m == kRecord && nci == 0) {
      RShader* r = reinterpret_cast<RShader*>(Reserve(Round16(sizeof(RShader))));
      r->s = s;
      Commit(reinterpret_cast<uint8_t*>(r), S, Round16(sizeof(RShader)));
      return;
    }
    if (m == kRecord) Drain(wArgs, S);
  } else if (m == kForeign) {
    ForeignSet(); fg_.on = true;
  }
  Orig<F>(S)(self, s, ci, nci);
}

// --- constant buffers with offsets (Context1)
struct RCB1 { Hdr h; uint32_t start, n; uint8_t hasFirst, hasNum, hasArr, pad; uint32_t pad2; uint8_t data[8]; };
template <int S, int ST>
void STDMETHODCALLTYPE RecCB1(C* self, UINT start, UINT n, ID3D11Buffer* const* pp, const UINT* first, const UINT* num) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11Buffer* const*, const UINT*, const UINT*);
  const int m = GetMode(); ForeignGuard fg_;
  if (m == kRecord || m == kBypass) {
    ShCb1<ST>(start, n, pp, first, num);
    if (m == kRecord && n <= kCbN) {
      const uint32_t bytes = Round16(offsetof(RCB1, data) + n * (sizeof(void*) + 2 * sizeof(UINT)));
      RCB1* r = reinterpret_cast<RCB1*>(Reserve(bytes));
      r->start = start; r->n = n; r->hasArr = pp != nullptr; r->hasFirst = first != nullptr; r->hasNum = num != nullptr;
      void** P = reinterpret_cast<void**>(r->data);
      UINT* Fi = reinterpret_cast<UINT*>(P + n);
      UINT* Nu = Fi + n;
      for (UINT i = 0; i < n; ++i) { P[i] = pp ? pp[i] : nullptr; Fi[i] = first ? first[i] : 0; Nu[i] = num ? num[i] : 0; }
      Commit(reinterpret_cast<uint8_t*>(r), S, bytes);
      return;
    }
    if (m == kRecord) Drain(wArgs, S);
  } else if (m == kForeign) {
    ForeignSet(); fg_.on = true;
  }
  Orig<F>(S)(self, start, n, pp, first, num);
}

// --- one or two pointers + up to two scalars
struct RP { Hdr h; void* a; void* b; uint64_t u0, u1; };
inline RP* NewP() { return reinterpret_cast<RP*>(Reserve(Round16(sizeof(RP)))); }
inline void CommitP(RP* r, int slot) { Commit(reinterpret_cast<uint8_t*>(r), slot, Round16(sizeof(RP))); }

// Generic body for the small setters / non-state calls: shadow update (sh), record (rec) or run (direct).
#define D3DSUB_BODY(SLOT, SHADOW, RECORD, DIRECT)                       \
  const int m_ = GetMode(); ForeignGuard fg_;                           \
  if (m_ == kRecord || m_ == kBypass) {                                 \
    SHADOW;                                                             \
    if (m_ == kRecord) { RECORD; return; }                              \
  } else if (m_ == kForeign) {                                          \
    ForeignSet(); fg_.on = true;                                        \
  }                                                                     \
  DIRECT;

inline void STDMETHODCALLTYPE R_IASetInputLayout(C* self, ID3D11InputLayout* l) {
  D3DSUB_BODY(sIASetLayout, g_sh->layout = l, { RP* r = NewP(); r->a = l; CommitP(r, sIASetLayout); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11InputLayout*)>(sIASetLayout)(self, l))
}
inline void STDMETHODCALLTYPE R_IASetTopology(C* self, D3D11_PRIMITIVE_TOPOLOGY t) {
  D3DSUB_BODY(sIASetTopo, g_sh->topo = t, { RP* r = NewP(); r->u0 = t; CommitP(r, sIASetTopo); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, D3D11_PRIMITIVE_TOPOLOGY)>(sIASetTopo)(self, t))
}
inline void STDMETHODCALLTYPE R_IASetIndexBuffer(C* self, ID3D11Buffer* b, DXGI_FORMAT f, UINT off) {
  D3DSUB_BODY(sIASetIB, ShIb(b, f, off), { RP* r = NewP(); r->a = b; r->u0 = f; r->u1 = off; CommitP(r, sIASetIB); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Buffer*, DXGI_FORMAT, UINT)>(sIASetIB)(self, b, f, off))
}
inline void STDMETHODCALLTYPE R_RSSetState(C* self, ID3D11RasterizerState* s) {
  D3DSUB_BODY(sRSSetState, g_sh->rs = s, { RP* r = NewP(); r->a = s; CommitP(r, sRSSetState); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11RasterizerState*)>(sRSSetState)(self, s))
}
inline void STDMETHODCALLTYPE R_OMSetDepth(C* self, ID3D11DepthStencilState* s, UINT ref) {
  D3DSUB_BODY(sOMSetDepth, (g_sh->dss = s, g_sh->sref = ref), { RP* r = NewP(); r->a = s; r->u0 = ref; CommitP(r, sOMSetDepth); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11DepthStencilState*, UINT)>(sOMSetDepth)(self, s, ref))
}
inline void STDMETHODCALLTYPE R_SetPredication(C* self, ID3D11Predicate* p, BOOL v) {
  D3DSUB_BODY(sSetPredication, (g_sh->pred = p, g_sh->predValue = v), { RP* r = NewP(); r->a = p; r->u0 = static_cast<uint64_t>(v); CommitP(r, sSetPredication); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Predicate*, BOOL)>(sSetPredication)(self, p, v))
}
inline void STDMETHODCALLTYPE R_Begin(C* self, ID3D11Asynchronous* q) {
  D3DSUB_BODY(sBegin, (void)0, { RP* r = NewP(); r->a = q; CommitP(r, sBegin); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Asynchronous*)>(sBegin)(self, q))
}
inline void STDMETHODCALLTYPE R_End(C* self, ID3D11Asynchronous* q) {
  D3DSUB_BODY(sEnd, (void)0, { RP* r = NewP(); r->a = q; CommitP(r, sEnd); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Asynchronous*)>(sEnd)(self, q))
}
inline void STDMETHODCALLTYPE R_ClearState(C* self) {
  D3DSUB_BODY(sClearState, ShadowDefaults(), { RP* r = NewP(); CommitP(r, sClearState); },
              return Orig<void(STDMETHODCALLTYPE*)(C*)>(sClearState)(self))
}
// ExecuteCommandList(TRUE) re-applies the context state afterwards; d3d11 then drops output bindings that share a
// resource (render target and UAV of one texture, one view twice) although it took them when set (seen on WARP and the
// RTX driver): with such an overlap the outputs and inputs are read back.
inline bool OutsOverlap() {
  const Shadow& s = *g_sh;
  for (uint32_t i = 0; i < s.nOuts; ++i)
    for (uint32_t k = i + 1; k < s.nOuts; ++k)
      if (s.outs[i].res == s.outs[k].res) return true;
  return false;
}
inline void EclShadow(BOOL restore) {
  if (!restore) ShadowDefaults();
  else if (!OutsKnown() || OutsOverlap() || InOutOverlap()) Unknown(GOutputs | GInputs);
}
inline void STDMETHODCALLTYPE R_ECL(C* self, ID3D11CommandList* cl, BOOL restore) {
  D3DSUB_BODY(sECL, EclShadow(restore), { RP* r = NewP(); r->a = cl; r->u0 = static_cast<uint64_t>(restore); CommitP(r, sECL); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11CommandList*, BOOL)>(sECL)(self, cl, restore))
}
inline void STDMETHODCALLTYPE R_CopyResource(C* self, ID3D11Resource* d, ID3D11Resource* s) {
  D3DSUB_BODY(sCopyResource, (void)0, { RP* r = NewP(); r->a = d; r->b = s; CommitP(r, sCopyResource); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Resource*, ID3D11Resource*)>(sCopyResource)(self, d, s))
}
template <int S>
inline void STDMETHODCALLTYPE R_Indirect(C* self, ID3D11Buffer* b, UINT off) {
  D3DSUB_BODY(S, (void)0, { RP* r = NewP(); r->a = b; r->u0 = off; CommitP(r, S); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Buffer*, UINT)>(S)(self, b, off))
}

// --- draws and dispatch: up to five scalars
struct RD { Hdr h; uint32_t v[5]; int32_t base; };
inline RD* NewD() { return reinterpret_cast<RD*>(Reserve(Round16(sizeof(RD)))); }
inline void CommitD(RD* r, int slot) { Commit(reinterpret_cast<uint8_t*>(r), slot, Round16(sizeof(RD))); }
inline void STDMETHODCALLTYPE R_Draw(C* self, UINT n, UINT start) {
  D3DSUB_BODY(sDraw, (void)0, { RD* r = NewD(); r->v[0] = n; r->v[1] = start; CommitD(r, sDraw); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT)>(sDraw)(self, n, start))
}
inline void STDMETHODCALLTYPE R_DrawIndexed(C* self, UINT n, UINT start, INT base) {
  D3DSUB_BODY(sDrawIndexed, (void)0, { RD* r = NewD(); r->v[0] = n; r->v[1] = start; r->base = base; CommitD(r, sDrawIndexed); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, INT)>(sDrawIndexed)(self, n, start, base))
}
inline void STDMETHODCALLTYPE R_DrawIdxInst(C* self, UINT n, UINT inst, UINT start, INT base, UINT startInst) {
  D3DSUB_BODY(sDrawIdxInst, (void)0,
              { RD* r = NewD(); r->v[0] = n; r->v[1] = inst; r->v[2] = start; r->base = base; r->v[3] = startInst; CommitD(r, sDrawIdxInst); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, UINT, INT, UINT)>(sDrawIdxInst)(self, n, inst, start, base, startInst))
}
inline void STDMETHODCALLTYPE R_DrawInst(C* self, UINT n, UINT inst, UINT start, UINT startInst) {
  D3DSUB_BODY(sDrawInst, (void)0,
              { RD* r = NewD(); r->v[0] = n; r->v[1] = inst; r->v[2] = start; r->v[3] = startInst; CommitD(r, sDrawInst); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, UINT, UINT)>(sDrawInst)(self, n, inst, start, startInst))
}
inline void STDMETHODCALLTYPE R_Dispatch(C* self, UINT x, UINT y, UINT z) {
  D3DSUB_BODY(sDispatch, (void)0, { RD* r = NewD(); r->v[0] = x; r->v[1] = y; r->v[2] = z; CommitD(r, sDispatch); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, UINT)>(sDispatch)(self, x, y, z))
}

// --- vertex buffers
struct RVB { Hdr h; uint32_t start, n; uint8_t hasB, hasS, hasO, pad; uint32_t pad2; uint8_t data[8]; };
inline void STDMETHODCALLTYPE R_IASetVB(C* self, UINT start, UINT n, ID3D11Buffer* const* b, const UINT* s, const UINT* o) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11Buffer* const*, const UINT*, const UINT*);
  const int m = GetMode(); ForeignGuard fg_;
  if (m == kRecord || m == kBypass) {
    ShVb(start, n, b, s, o);
    if (m == kRecord && n <= kVbN) {
      const uint32_t bytes = Round16(offsetof(RVB, data) + n * (sizeof(void*) + 2 * sizeof(UINT)));
      RVB* r = reinterpret_cast<RVB*>(Reserve(bytes));
      r->start = start; r->n = n; r->hasB = b != nullptr; r->hasS = s != nullptr; r->hasO = o != nullptr;
      void** P = reinterpret_cast<void**>(r->data); UINT* S = reinterpret_cast<UINT*>(P + n); UINT* O = S + n;
      for (UINT i = 0; i < n; ++i) { P[i] = b ? b[i] : nullptr; S[i] = s ? s[i] : 0; O[i] = o ? o[i] : 0; }
      Commit(reinterpret_cast<uint8_t*>(r), sIASetVB, bytes);
      return;
    }
    if (m == kRecord) Drain(wArgs, sIASetVB);
  } else if (m == kForeign) {
    ForeignSet(); fg_.on = true;
  }
  Orig<F>(sIASetVB)(self, start, n, b, s, o);
}

// --- render targets
struct ROM { Hdr h; uint32_t n; uint32_t hasArr; void* dsv; void* rtv[1]; };
inline void STDMETHODCALLTYPE R_OMSetRT(C* self, UINT n, ID3D11RenderTargetView* const* rt, ID3D11DepthStencilView* ds) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*);
  const int m = GetMode(); ForeignGuard fg_;
  if (m == kRecord || m == kBypass) {
    ShOmRt(n, rt, ds);
    if (m == kRecord && n <= D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT) {
      const uint32_t bytes = Round16(offsetof(ROM, rtv) + sizeof(void*) * (n ? n : 1));
      ROM* r = reinterpret_cast<ROM*>(Reserve(bytes));
      r->n = n; r->hasArr = rt != nullptr; r->dsv = ds;
      for (UINT i = 0; i < n; ++i) r->rtv[i] = rt ? rt[i] : nullptr;
      Commit(reinterpret_cast<uint8_t*>(r), sOMSetRT, bytes);
      return;
    }
    if (m == kRecord) Drain(wArgs, sOMSetRT);
  } else if (m == kForeign) {
    ForeignSet(); fg_.on = true;
  }
  Orig<F>(sOMSetRT)(self, n, rt, ds);
}

// --- render targets and UAVs (KEEP sentinels pass through untouched)
struct ROMU { Hdr h; uint32_t nRT, uavStart, nUAV; uint8_t hasRT, hasUAV, hasCounts, pad; void* dsv; uint8_t data[8]; };
inline void STDMETHODCALLTYPE R_OMSetRTUAV(C* self, UINT nRT, ID3D11RenderTargetView* const* rt, ID3D11DepthStencilView* ds,
                                           UINT uavStart, UINT nUAV, ID3D11UnorderedAccessView* const* uav, const UINT* counts) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*, UINT, UINT,
                                      ID3D11UnorderedAccessView* const*, const UINT*);
  const bool keepRT = nRT == D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, keepU = nUAV == D3D11_KEEP_UNORDERED_ACCESS_VIEWS;
  const UINT cRT = keepRT ? 0 : nRT, cU = keepU ? 0 : nUAV;
  const int m = GetMode(); ForeignGuard fg_;
  if (m == kRecord || m == kBypass) {
    ShOmRtUav(nRT, rt, ds, uavStart, nUAV, uav);
    if (m == kRecord && cRT <= D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT && cU <= kUavN) {
      const uint32_t bytes = Round16(offsetof(ROMU, data) + sizeof(void*) * (cRT + cU) + sizeof(UINT) * cU);
      ROMU* r = reinterpret_cast<ROMU*>(Reserve(bytes));
      r->nRT = nRT; r->uavStart = uavStart; r->nUAV = nUAV; r->hasRT = rt != nullptr; r->hasUAV = uav != nullptr; r->hasCounts = counts != nullptr;
      r->dsv = keepRT ? nullptr : ds;
      void** P = reinterpret_cast<void**>(r->data); UINT* Cn = reinterpret_cast<UINT*>(P + cRT + cU);
      for (UINT i = 0; i < cRT; ++i) P[i] = rt ? rt[i] : nullptr;
      for (UINT i = 0; i < cU; ++i) { P[cRT + i] = uav ? uav[i] : nullptr; Cn[i] = counts ? counts[i] : 0; }
      Commit(reinterpret_cast<uint8_t*>(r), sOMSetRTUAV, bytes);
      return;
    }
    if (m == kRecord) Drain(wArgs, sOMSetRTUAV);
  } else if (m == kForeign) {
    ForeignSet(); fg_.on = true;
  }
  Orig<F>(sOMSetRTUAV)(self, nRT, rt, ds, uavStart, nUAV, uav, counts);
}

// --- CS UAVs
struct RCSU { Hdr h; uint32_t start, n; uint8_t hasArr, hasCounts, pad[6]; uint8_t data[8]; };
inline void STDMETHODCALLTYPE R_CSSetUAV(C* self, UINT start, UINT n, ID3D11UnorderedAccessView* const* u, const UINT* counts) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11UnorderedAccessView* const*, const UINT*);
  const int m = GetMode(); ForeignGuard fg_;
  if (m == kRecord || m == kBypass) {
    ShCsUav(start, n, u);
    if (m == kRecord && n <= kUavN) {
      const uint32_t bytes = Round16(offsetof(RCSU, data) + n * (sizeof(void*) + sizeof(UINT)));
      RCSU* r = reinterpret_cast<RCSU*>(Reserve(bytes));
      r->start = start; r->n = n; r->hasArr = u != nullptr; r->hasCounts = counts != nullptr;
      void** P = reinterpret_cast<void**>(r->data); UINT* Cn = reinterpret_cast<UINT*>(P + n);
      for (UINT i = 0; i < n; ++i) { P[i] = u ? u[i] : nullptr; Cn[i] = counts ? counts[i] : 0; }
      Commit(reinterpret_cast<uint8_t*>(r), sCSSetUAV, bytes);
      return;
    }
    if (m == kRecord) Drain(wArgs, sCSSetUAV);
  } else if (m == kForeign) {
    ForeignSet(); fg_.on = true;
  }
  Orig<F>(sCSSetUAV)(self, start, n, u, counts);
}

// --- stream-output targets
struct RSO { Hdr h; uint32_t n, hasB, hasO, pad; void* b[4]; uint32_t off[4]; };
inline void STDMETHODCALLTYPE R_SOSetTargets(C* self, UINT n, ID3D11Buffer* const* b, const UINT* off) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, ID3D11Buffer* const*, const UINT*);
  const int m = GetMode(); ForeignGuard fg_;
  if (m == kRecord || m == kBypass) {
    ShSo(n, b, off);
    if (m == kRecord && n <= D3D11_SO_BUFFER_SLOT_COUNT) {
      RSO* r = reinterpret_cast<RSO*>(Reserve(Round16(sizeof(RSO))));
      r->n = n; r->hasB = b != nullptr; r->hasO = off != nullptr;
      for (UINT i = 0; i < n; ++i) { r->b[i] = b ? b[i] : nullptr; r->off[i] = off ? off[i] : 0; }
      Commit(reinterpret_cast<uint8_t*>(r), sSOSetTargets, Round16(sizeof(RSO)));
      return;
    }
    if (m == kRecord) Drain(wArgs, sSOSetTargets);
  } else if (m == kForeign) {
    ForeignSet(); fg_.on = true;
  }
  Orig<F>(sSOSetTargets)(self, n, b, off);
}

// --- blend
struct RBlend { Hdr h; void* s; float f[4]; uint32_t mask; uint32_t hasF; };
inline void ShBlend(ID3D11BlendState* s, const FLOAT f[4], UINT mask) {
  Shadow& h = *g_sh;
  h.blend = s; h.mask = mask;
  if (f) memcpy(h.bf, f, sizeof(h.bf)); else h.bf[0] = h.bf[1] = h.bf[2] = h.bf[3] = 1.f;
}
inline void STDMETHODCALLTYPE R_OMSetBlend(C* self, ID3D11BlendState* s, const FLOAT f[4], UINT mask) {
  D3DSUB_BODY(sOMSetBlend, ShBlend(s, f, mask),
              { RBlend* r = reinterpret_cast<RBlend*>(Reserve(Round16(sizeof(RBlend))));
                r->s = s; r->hasF = f != nullptr; if (f) memcpy(r->f, f, sizeof(r->f)); r->mask = mask;
                Commit(reinterpret_cast<uint8_t*>(r), sOMSetBlend, Round16(sizeof(RBlend))); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11BlendState*, const FLOAT*, UINT)>(sOMSetBlend)(self, s, f, mask))
}

// --- viewports / scissors
struct RVP { Hdr h; uint32_t n, hasArr; uint8_t data[8]; };
inline void ShVp(UINT n, const D3D11_VIEWPORT* v) {
  if (n > kVpN || (n && !v)) { Unknown(GVp); return; }
  g_sh->nVP = n; if (n) memcpy(g_sh->vp, v, sizeof(*v) * n);
}
inline void ShSc(UINT n, const D3D11_RECT* v) {
  if (n > kVpN || (n && !v)) { Unknown(GSc); return; }
  g_sh->nSC = n; if (n) memcpy(g_sh->sc, v, sizeof(*v) * n);
}
template <int S, class T>
inline void STDMETHODCALLTYPE R_RSArr(C* self, UINT n, const T* v) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, const T*);
  const int m = GetMode(); ForeignGuard fg_;
  if (m == kRecord || m == kBypass) {
    if (S == sRSSetVP) ShVp(n, reinterpret_cast<const D3D11_VIEWPORT*>(v)); else ShSc(n, reinterpret_cast<const D3D11_RECT*>(v));
    if (m == kRecord && n <= kVpN) {
      const uint32_t bytes = Round16(offsetof(RVP, data) + sizeof(T) * n);
      RVP* r = reinterpret_cast<RVP*>(Reserve(bytes));
      r->n = n; r->hasArr = v != nullptr; if (v && n) memcpy(r->data, v, sizeof(T) * n);
      Commit(reinterpret_cast<uint8_t*>(r), S, bytes);
      return;
    }
    if (m == kRecord) Drain(wArgs, S);
  } else if (m == kForeign) {
    ForeignSet(); fg_.on = true;
  }
  Orig<F>(S)(self, n, v);
}

// --- clears
struct RClear { Hdr h; void* v; float f[4]; uint32_t u[4]; };
inline RClear* NewC() { return reinterpret_cast<RClear*>(Reserve(Round16(sizeof(RClear)))); }
inline void CommitC(RClear* r, int slot) { Commit(reinterpret_cast<uint8_t*>(r), slot, Round16(sizeof(RClear))); }
inline void STDMETHODCALLTYPE R_ClearRTV(C* self, ID3D11RenderTargetView* v, const FLOAT c[4]) {
  D3DSUB_BODY(sClearRTV, (void)0, { RClear* r = NewC(); r->v = v; memcpy(r->f, c, sizeof(r->f)); CommitC(r, sClearRTV); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11RenderTargetView*, const FLOAT*)>(sClearRTV)(self, v, c))
}
inline void STDMETHODCALLTYPE R_ClearUAVUint(C* self, ID3D11UnorderedAccessView* v, const UINT c[4]) {
  D3DSUB_BODY(sClearUAVUint, (void)0, { RClear* r = NewC(); r->v = v; memcpy(r->u, c, sizeof(r->u)); CommitC(r, sClearUAVUint); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11UnorderedAccessView*, const UINT*)>(sClearUAVUint)(self, v, c))
}
inline void STDMETHODCALLTYPE R_ClearUAVFloat(C* self, ID3D11UnorderedAccessView* v, const FLOAT c[4]) {
  D3DSUB_BODY(sClearUAVFloat, (void)0, { RClear* r = NewC(); r->v = v; memcpy(r->f, c, sizeof(r->f)); CommitC(r, sClearUAVFloat); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11UnorderedAccessView*, const FLOAT*)>(sClearUAVFloat)(self, v, c))
}
inline void STDMETHODCALLTYPE R_ClearDSV(C* self, ID3D11DepthStencilView* v, UINT flags, FLOAT d, UINT8 s) {
  D3DSUB_BODY(sClearDSV, (void)0, { RClear* r = NewC(); r->v = v; r->u[0] = flags; r->f[0] = d; r->u[1] = s; CommitC(r, sClearDSV); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11DepthStencilView*, UINT, FLOAT, UINT8)>(sClearDSV)(self, v, flags, d, s))
}

// --- copy region
struct RCopyR { Hdr h; void* d; void* s; uint32_t dsub, x, y, z, ssub, hasBox; D3D11_BOX box; };
inline void STDMETHODCALLTYPE R_CopyRegion(C* self, ID3D11Resource* d, UINT dsub, UINT x, UINT y, UINT z, ID3D11Resource* s, UINT ssub, const D3D11_BOX* box) {
  D3DSUB_BODY(sCopyRegion, (void)0,
              { RCopyR* r = reinterpret_cast<RCopyR*>(Reserve(Round16(sizeof(RCopyR))));
                r->d = d; r->s = s; r->dsub = dsub; r->x = x; r->y = y; r->z = z; r->ssub = ssub;
                r->hasBox = box != nullptr; if (box) r->box = *box;
                Commit(reinterpret_cast<uint8_t*>(r), sCopyRegion, Round16(sizeof(RCopyR))); },
              return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Resource*, UINT, UINT, UINT, UINT, ID3D11Resource*, UINT, const D3D11_BOX*)>(sCopyRegion)(self, d, dsub, x, y, z, s, ssub, box))
}

// --- UpdateSubresource(1) on buffers: the data is copied into the ring (textures and big uploads drain)
constexpr uint32_t kMaxUpload = 256 * 1024;
struct RUpd { Hdr h; void* d; uint32_t sub, hasBox, rowPitch, depthPitch, flags, size; D3D11_BOX box; uint8_t data[8]; };
inline bool BufferBytes(ID3D11Resource* d, const D3D11_BOX* box, uint32_t* size) {
  D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
  d->GetType(&dim);
  if (dim != D3D11_RESOURCE_DIMENSION_BUFFER) return false;
  if (box) { if (box->right <= box->left) { *size = 0; return true; } *size = box->right - box->left; return *size <= kMaxUpload; }
  D3D11_BUFFER_DESC bd{}; static_cast<ID3D11Buffer*>(d)->GetDesc(&bd);
  *size = bd.ByteWidth;
  return *size <= kMaxUpload;
}
inline void RecUpdate(int slot, ID3D11Resource* d, UINT sub, const D3D11_BOX* box, const void* src, UINT rp, UINT dp, UINT flags, uint32_t size) {
  const uint32_t bytes = Round16(offsetof(RUpd, data) + size);
  RUpd* r = reinterpret_cast<RUpd*>(Reserve(bytes));
  r->d = d; r->sub = sub; r->hasBox = box != nullptr; if (box) r->box = *box; r->rowPitch = rp; r->depthPitch = dp;
  r->flags = flags; r->size = size;
  if (size && src) memcpy(r->data, src, size);
  Commit(reinterpret_cast<uint8_t*>(r), slot, bytes);
}
inline void STDMETHODCALLTYPE R_UpdateSub(C* self, ID3D11Resource* d, UINT sub, const D3D11_BOX* box, const void* src, UINT rp, UINT dp) {
  using F = void(STDMETHODCALLTYPE*)(C*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT);
  const int m = GetMode();
  if (m == kRecord) {
    uint32_t size = 0;
    if (d && src && BufferBytes(d, box, &size)) { RecUpdate(sUpdateSub, d, sub, box, src, rp, dp, 0, size); return; }
    Drain(wArgs, sUpdateSub);
  } else if (m == kForeign) {
    ForeignWait();
  }
  Orig<F>(sUpdateSub)(self, d, sub, box, src, rp, dp);
}
inline void STDMETHODCALLTYPE R_UpdateSub1(C* self, ID3D11Resource* d, UINT sub, const D3D11_BOX* box, const void* src, UINT rp, UINT dp, UINT flags) {
  using F = void(STDMETHODCALLTYPE*)(C*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT, UINT);
  const int m = GetMode();
  if (m == kRecord) {
    uint32_t size = 0;
    if (d && src && BufferBytes(d, box, &size)) { RecUpdate(sUpdateSub1, d, sub, box, src, rp, dp, flags, size); return; }
    Drain(wArgs, sUpdateSub1);
  } else if (m == kForeign) {
    ForeignWait();
  }
  Orig<F>(sUpdateSub1)(self, d, sub, box, src, rp, dp, flags);
}

// --- SwapDeviceContextState (QVFR inside xrEndFrame): drain, run, and keep the shadow per state object, so the
// state swapped back in gets the shadow it left with (any other state object: all unknown).
struct SavedShadow { void* state; Shadow* sh; uint64_t unknown; TaintSet taint; };
inline SavedShadow g_saved[4] = {};
inline void STDMETHODCALLTYPE R_SwapState(C* self, ID3DDeviceContextState* st, ID3DDeviceContextState** prev) {
  using F = void(STDMETHODCALLTYPE*)(C*, ID3DDeviceContextState*, ID3DDeviceContextState**);
  const int m = GetMode();
  if (m == kForeign) { ForeignGuard fg_; ForeignSet(); fg_.on = true; return Orig<F>(sSwapState)(self, st, prev); }
  if (m == kDirect) return Orig<F>(sSwapState)(self, st, prev);
  Drain(wSwapState, sSwapState);
  ID3DDeviceContextState* old = nullptr;
  Orig<F>(sSwapState)(self, st, &old);
  if (old) {   // save the outgoing shadow under the state object that now holds that state
    SavedShadow* slot = &g_saved[0];
    for (SavedShadow& s : g_saved) if (s.state == old || !s.state) { slot = &s; break; }
    if (slot->state && slot->state != old) slot = &g_saved[(reinterpret_cast<uintptr_t>(old) >> 4) & 3];
    if (!slot->sh) slot->sh = static_cast<Shadow*>(VirtualAlloc(nullptr, sizeof(Shadow), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (slot->sh) {
      if (slot->state && slot->state != old) static_cast<IUnknown*>(slot->state)->Release();
      if (slot->state != old) old->AddRef();   // held while saved: its address cannot be reused meanwhile
      memcpy(slot->sh, g_sh, sizeof(Shadow)); slot->state = old; slot->unknown = g_unknown; TaintSave(slot->taint);
    }
  }
  bool found = false;
  for (SavedShadow& s : g_saved)
    if (st && s.state == st && s.sh) {
      memcpy(g_sh, s.sh, sizeof(Shadow)); g_unknown = s.unknown | GVb;   // empty-slot strides are not per state (probed)
      TaintLoad(s.taint);   // the conflicts this state left with
      // d3d11 re-applies the state: conflicts it held are resolved on the way (seen with an SRV and a CS UAV of one
      // mip): read back
      if (!OutsKnown() || OutsOverlap() || InOutOverlap()) Unknown(GOutputs | GInputs);
      static_cast<IUnknown*>(s.state)->Release(); s.state = nullptr; found = true; break;
    }
  if (!found) { Unknown(GAll); g_taintAll = true; }   // a state not seen: every resource conflicted until its outputs are read back
  if (prev) *prev = old; else if (old) old->Release();
}

// --- Map: drains in its slot exactly as the drain thunk did (PreCall), and counts what kind of Map it was (r10: the
// share a recorded WRITE_DISCARD of a small buffer would take off the drains). Unmap stays a drain thunk.
inline int ClassifyMap(ID3D11Resource* r, D3D11_MAP t) {
  if (!r) return mkOther;
  if (t == D3D11_MAP_READ || t == D3D11_MAP_READ_WRITE) return mkRead;
  D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
  r->GetType(&dim);
  if (dim != D3D11_RESOURCE_DIMENSION_BUFFER) return t == D3D11_MAP_WRITE_DISCARD ? mkDiscardTex : mkOther;
  if (t == D3D11_MAP_WRITE_NO_OVERWRITE) return mkNoOverwriteBuf;
  if (t != D3D11_MAP_WRITE_DISCARD) return mkOther;
  D3D11_BUFFER_DESC bd{};
  static_cast<ID3D11Buffer*>(r)->GetDesc(&bd);
  return bd.ByteWidth <= kSmallMapBytes ? mkDiscardBufSmall : mkDiscardBufBig;
}
inline HRESULT STDMETHODCALLTYPE R_Map(C* self, ID3D11Resource* r, UINT sub, D3D11_MAP t, UINT flags, D3D11_MAPPED_SUBRESOURCE* out) {
  using F = HRESULT(STDMETHODCALLTYPE*)(C*, ID3D11Resource*, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE*);
  const int m = GetMode();
  if (m == kRecord) { Bump(g_stats.mapKind[ClassifyMap(r, t)]); Drain(wSlot, sMap); }
  else if (m == kBypass) Bump(g_stats.perSlotDrained[sMap]);
  else if (m == kForeign) ForeignWait();
  return Orig<F>(sMap)(self, r, sub, t, flags, out);
}

// --- shaders with class instances on CS etc. handled in RecShader; the remaining state-free calls drain (thunks)

// ---------------------------------------------------------------------------------------------------------------
// getters (shadow; unknown groups drain and read d3d11 back)
inline void MergeForeign() {
  if (g_foreignDirty.load(std::memory_order_relaxed)) g_unknown |= g_foreignDirty.exchange(0, std::memory_order_relaxed);
}
inline void Resync(uint64_t groups);
// Producer getter entry: true = answer from the shadow (groups known now); false = run d3d11's getter directly
// (kDirect / foreign after its wait).
inline bool GetterPre(uint64_t groups) {
  const int m = GetMode();
  if (m == kDirect) return false;
  if (m == kForeign) { ForeignWait(); return false; }
  MergeForeign();
  if (g_unknown & groups) Resync(g_unknown & groups);
  Bump(g_stats.getterHits);
  return true;
}
// A pointer the shadow hands out may be one whose last reference the queue still holds: run the queue first (exact:
// the getter then revives it as d3d11's own getter would).
inline void Hand(void* p) {
  if (MaybePending(p)) Drain(wGetterPending);
  static_cast<IUnknown*>(p)->AddRef();
}
template <class T>
inline void Out1(T** out, void* p) { if (out) { *out = static_cast<T*>(p); if (p) Hand(p); } }

template <int S, int ST, int K, class T>   // K: 0 SRV, 1 sampler, 2 CB
void STDMETHODCALLTYPE GetArr(C* self, UINT start, UINT n, T** out) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, UINT, T**);
  const int lim = K == 0 ? kSrvN : K == 1 ? kSampN : kCbN;
  const uint64_t g = K == 0 ? GSrv(ST) : K == 1 ? GSamp(ST) : GCb(ST);
  if (start > static_cast<UINT>(lim) || n > lim - start) {   // invalid: d3d11 decides; read it directly
    const int m = GetMode();
    if (m == kRecord || m == kBypass) Drain(wArgs, S); else if (m == kForeign) ForeignWait();
    return Orig<F>(S)(self, start, n, out);
  }
  if (!GetterPre(g)) return Orig<F>(S)(self, start, n, out);
  if (!out) return;
  const StageSh& t = g_sh->st[ST];
  void* const* src = K == 0 ? t.srv : K == 1 ? t.samp : t.cb;
  for (UINT i = 0; i < n; ++i) Out1(&out[i], src[start + i]);
}
template <int S, int ST>
void STDMETHODCALLTYPE GetCB1(C* self, UINT start, UINT n, ID3D11Buffer** out, UINT* first, UINT* num) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11Buffer**, UINT*, UINT*);
  if (start > static_cast<UINT>(kCbN) || n > kCbN - start) {
    const int m = GetMode();
    if (m == kRecord || m == kBypass) Drain(wArgs, S); else if (m == kForeign) ForeignWait();
    return Orig<F>(S)(self, start, n, out, first, num);
  }
  const int gm = GetMode();
  if ((first || num) && (gm == kRecord || gm == kBypass)) {   // offsets asked: every slot of the range must have d3d11's answer
    const uint32_t want = n ? ((n >= 32 ? ~0u : ((1u << n) - 1)) << start) : 0;
    if ((g_sh->st[ST].cb1Known & want) != want) Unknown(GCb(ST));
  }
  if (!GetterPre(GCb(ST))) return Orig<F>(S)(self, start, n, out, first, num);
  const StageSh& t = g_sh->st[ST];
  for (UINT i = 0; i < n; ++i) {
    if (out) Out1(&out[i], t.cb[start + i]);
    if (first) first[i] = t.cbFirst[start + i];
    if (num) num[i] = t.cbNum[start + i];
  }
}
template <int S, int ST, class T>
void STDMETHODCALLTYPE GetShader(C* self, T** s, ID3D11ClassInstance** ci, UINT* nci) {
  using F = void(STDMETHODCALLTYPE*)(C*, T**, ID3D11ClassInstance**, UINT*);
  // r10: an instance array with its count is answered from the shadow too when the bound shader was set without class
  // instances (the payload's state savers pass one on every save: 1508 drains per frame on PSGetShader in 20261209-1038).
  // Only an array without a count (not a valid call) or a shader bound with instances still gets d3d11's answer.
  if (ci && !nci) {
    const int m = GetMode();
    if (m == kRecord || m == kBypass) Drain(wArgs, S); else if (m == kForeign) ForeignWait();
    return Orig<F>(S)(self, s, ci, nci);
  }
  if (!GetterPre(GShader(ST))) return Orig<F>(S)(self, s, ci, nci);
  if (g_sh->st[ST].classInst) {   // set with instances (or a resync found some): d3d11's answer
    Drain(wArgs, S);
    return Orig<F>(S)(self, s, ci, nci);
  }
  // d3d11 reports no instances: the count is 0 and none of the caller's array is an answer (left as it was; the
  // getter test compares the array with d3d11's own call)
  Out1(s, g_sh->st[ST].shader);
  if (nci) *nci = 0;
}
inline void STDMETHODCALLTYPE G_IAGetLayout(C* self, ID3D11InputLayout** l) {
  if (!GetterPre(GLayout)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11InputLayout**)>(sIAGetLayout)(self, l);
  Out1(l, g_sh->layout);
}
inline void STDMETHODCALLTYPE G_IAGetVB(C* self, UINT start, UINT n, ID3D11Buffer** b, UINT* str, UINT* off) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11Buffer**, UINT*, UINT*);
  if (start > static_cast<UINT>(kVbN) || n > kVbN - start) {
    const int m = GetMode();
    if (m == kRecord || m == kBypass) Drain(wArgs, sIAGetVB); else if (m == kForeign) ForeignWait();
    return Orig<F>(sIAGetVB)(self, start, n, b, str, off);
  }
  if (!GetterPre(GVb)) return Orig<F>(sIAGetVB)(self, start, n, b, str, off);
  const Shadow& s = *g_sh;
  for (UINT i = 0; i < n; ++i) {
    if (b) Out1(&b[i], s.vb[start + i]);
    if (str) str[i] = s.vbStride[start + i];
    if (off) off[i] = s.vbOff[start + i];
  }
}
inline void STDMETHODCALLTYPE G_IAGetIB(C* self, ID3D11Buffer** b, DXGI_FORMAT* f, UINT* off) {
  if (!GetterPre(GIb)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Buffer**, DXGI_FORMAT*, UINT*)>(sIAGetIB)(self, b, f, off);
  Out1(b, g_sh->ib);
  if (f) *f = static_cast<DXGI_FORMAT>(g_sh->ibFmt);
  if (off) *off = g_sh->ibOff;
}
inline void STDMETHODCALLTYPE G_IAGetTopo(C* self, D3D11_PRIMITIVE_TOPOLOGY* t) {
  if (!GetterPre(GTopo)) return Orig<void(STDMETHODCALLTYPE*)(C*, D3D11_PRIMITIVE_TOPOLOGY*)>(sIAGetTopo)(self, t);
  if (t) *t = static_cast<D3D11_PRIMITIVE_TOPOLOGY>(g_sh->topo);
}
inline void STDMETHODCALLTYPE G_GetPredication(C* self, ID3D11Predicate** p, BOOL* v) {
  if (!GetterPre(GPred)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Predicate**, BOOL*)>(sGetPredication)(self, p, v);
  Out1(p, g_sh->pred);
  if (v) *v = g_sh->predValue;
}
inline void STDMETHODCALLTYPE G_OMGetRT(C* self, UINT n, ID3D11RenderTargetView** rt, ID3D11DepthStencilView** ds) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, ID3D11RenderTargetView**, ID3D11DepthStencilView**);
  if (n > D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT) {
    const int m = GetMode();
    if (m == kRecord || m == kBypass) Drain(wArgs, sOMGetRT); else if (m == kForeign) ForeignWait();
    return Orig<F>(sOMGetRT)(self, n, rt, ds);
  }
  if (!GetterPre(GOmRt)) return Orig<F>(sOMGetRT)(self, n, rt, ds);
  if (rt) for (UINT i = 0; i < n; ++i) Out1(&rt[i], g_sh->rtv[i]);
  Out1(ds, g_sh->dsv);
}
inline void STDMETHODCALLTYPE G_OMGetRTUAV(C* self, UINT nRT, ID3D11RenderTargetView** rt, ID3D11DepthStencilView** ds,
                                           UINT uavStart, UINT nUAV, ID3D11UnorderedAccessView** u) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, ID3D11RenderTargetView**, ID3D11DepthStencilView**, UINT, UINT, ID3D11UnorderedAccessView**);
  if (nRT > D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT || uavStart > static_cast<UINT>(g_uavSlots) || nUAV > g_uavSlots - uavStart) {
    const int m = GetMode();
    if (m == kRecord || m == kBypass) Drain(wArgs, sOMGetRTUAV); else if (m == kForeign) ForeignWait();
    return Orig<F>(sOMGetRTUAV)(self, nRT, rt, ds, uavStart, nUAV, u);
  }
  if (!GetterPre(GOmRt | (u ? GOmUav : 0))) return Orig<F>(sOMGetRTUAV)(self, nRT, rt, ds, uavStart, nUAV, u);
  if (rt) for (UINT i = 0; i < nRT; ++i) Out1(&rt[i], g_sh->rtv[i]);
  Out1(ds, g_sh->dsv);
  if (u) for (UINT i = 0; i < nUAV; ++i) Out1(&u[i], g_sh->omUav[uavStart + i]);
}
inline void STDMETHODCALLTYPE G_OMGetBlend(C* self, ID3D11BlendState** s, FLOAT f[4], UINT* mask) {
  if (!GetterPre(GBlend)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11BlendState**, FLOAT*, UINT*)>(sOMGetBlend)(self, s, f, mask);
  Out1(s, g_sh->blend);
  if (f) memcpy(f, g_sh->bf, sizeof(g_sh->bf));
  if (mask) *mask = g_sh->mask;
}
inline void STDMETHODCALLTYPE G_OMGetDepth(C* self, ID3D11DepthStencilState** s, UINT* ref) {
  if (!GetterPre(GDepth)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11DepthStencilState**, UINT*)>(sOMGetDepth)(self, s, ref);
  Out1(s, g_sh->dss);
  if (ref) *ref = g_sh->sref;
}
inline void STDMETHODCALLTYPE G_SOGetTargets(C* self, UINT n, ID3D11Buffer** b) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, ID3D11Buffer**);
  if (n > D3D11_SO_BUFFER_SLOT_COUNT) {
    const int m = GetMode();
    if (m == kRecord || m == kBypass) Drain(wArgs, sSOGetTargets); else if (m == kForeign) ForeignWait();
    return Orig<F>(sSOGetTargets)(self, n, b);
  }
  if (!GetterPre(GSo)) return Orig<F>(sSOGetTargets)(self, n, b);
  if (b) for (UINT i = 0; i < n; ++i) Out1(&b[i], g_sh->so[i]);
}
inline void STDMETHODCALLTYPE G_RSGetState(C* self, ID3D11RasterizerState** s) {
  if (!GetterPre(GRs)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11RasterizerState**)>(sRSGetState)(self, s);
  Out1(s, g_sh->rs);
}
template <int S, class T>
void STDMETHODCALLTYPE G_RSArr(C* self, UINT* pn, T* v) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT*, T*);
  const uint64_t g = S == sRSGetVP ? GVp : GSc;
  if (!pn || (v && *pn > static_cast<UINT>(kVpN))) {
    const int m = GetMode();
    if (m == kRecord || m == kBypass) Drain(wArgs, S); else if (m == kForeign) ForeignWait();
    return Orig<F>(S)(self, pn, v);
  }
  if (!GetterPre(g)) return Orig<F>(S)(self, pn, v);
  const uint32_t have = S == sRSGetVP ? g_sh->nVP : g_sh->nSC;
  const T* src = S == sRSGetVP ? reinterpret_cast<const T*>(g_sh->vp) : reinterpret_cast<const T*>(g_sh->sc);
  if (!v) { *pn = have; return; }
  for (UINT i = 0; i < *pn; ++i) { if (i < have) v[i] = src[i]; else memset(&v[i], 0, sizeof(T)); }
  if (*pn > have) *pn = have;
}
inline void STDMETHODCALLTYPE G_CSGetUAV(C* self, UINT start, UINT n, ID3D11UnorderedAccessView** u) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11UnorderedAccessView**);
  if (start > static_cast<UINT>(g_uavSlots) || n > g_uavSlots - start) {
    const int m = GetMode();
    if (m == kRecord || m == kBypass) Drain(wArgs, sCSGetUAV); else if (m == kForeign) ForeignWait();
    return Orig<F>(sCSGetUAV)(self, start, n, u);
  }
  if (!GetterPre(GCsUav)) return Orig<F>(sCSGetUAV)(self, start, n, u);
  if (u) for (UINT i = 0; i < n; ++i) Out1(&u[i], g_sh->csUav[start + i]);
}

// Read groups back from d3d11 (producer, after a drain: the ring is empty, d3d11's state is the producer's).
template <class T>
inline void Take(void** dst, T** src, UINT n) { for (UINT i = 0; i < n; ++i) { dst[i] = src[i]; if (src[i]) src[i]->Release(); } }
inline void ResyncStage(int st, uint64_t groups) {
  StageSh& t = g_sh->st[st];
  static const int kGetSrv[kStages] = {sVSGetSRV, sHSGetSRV, sDSGetSRV, sGSGetSRV, sPSGetSRV, sCSGetSRV};
  static const int kGetSamp[kStages] = {sVSGetSamp, sHSGetSamp, sDSGetSamp, sGSGetSamp, sPSGetSamp, sCSGetSamp};
  static const int kGetCb1[kStages] = {sVSGetCB1, sHSGetCB1, sDSGetCB1, sGSGetCB1, sPSGetCB1, sCSGetCB1};
  static const int kGetSh[kStages] = {sVSGetShader, sHSGetShader, sDSGetShader, sGSGetShader, sPSGetShader, sCSGetShader};
  C* c = g_ctx;
  if (groups & GSrv(st)) {
    ID3D11ShaderResourceView* v[kSrvN] = {};
    Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11ShaderResourceView**)>(kGetSrv[st])(c, 0, kSrvN, v);
    Take(t.srv, v, kSrvN);
    t.srvHaz[0] = t.srvHaz[1] = 0;
    for (int i = 0; i < kSrvN; ++i) {
      t.srvRes[i] = nullptr; t.srvPlain[i] = 0;
      if (t.srv[i]) {
        const CacheEnt* e = Info(t.srv[i], kSRV);
        if ((e->flags & (kInCap | kOutCap)) == (kInCap | kOutCap)) {
          t.srvRes[i] = e->res; t.srvPlain[i] = (e->flags & kPlain) != 0; t.srvHaz[i >> 6] |= 1ull << (i & 63);
        }
      }
    }
  }
  if (groups & GSamp(st)) {
    ID3D11SamplerState* v[kSampN] = {};
    Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11SamplerState**)>(kGetSamp[st])(c, 0, kSampN, v);
    Take(t.samp, v, kSampN);
  }
  if (groups & GCb(st)) {
    ID3D11Buffer* v[kCbN] = {};
    Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11Buffer**, UINT*, UINT*)>(kGetCb1[st])(c, 0, kCbN, v, t.cbFirst, t.cbNum);
    Take(t.cb, v, kCbN);
    t.cb1Known = (1u << kCbN) - 1;
  }
  if (groups & GShader(st)) {
    IUnknown* s = nullptr;
    UINT nci = 0;
    Orig<void(STDMETHODCALLTYPE*)(C*, IUnknown**, ID3D11ClassInstance**, UINT*)>(kGetSh[st])(c, &s, nullptr, &nci);
    t.shader = s; if (s) s->Release();
    t.classInst = nci;
  }
}
inline void Resync(uint64_t groups) {
  Drain(wGetter);
  Bump(g_stats.resyncs);
  for (uint64_t g = groups; g; g &= g - 1) Bump(g_stats.resyncGroup[_tzcnt_u64(g)]);   // r10: which groups were read back
  Shadow& s = *g_sh;
  C* c = g_ctx;
  for (int st = 0; st < kStages; ++st)
    if (groups & (GSrv(st) | GSamp(st) | GCb(st) | GShader(st))) ResyncStage(st, groups);
  if (groups & GLayout) { ID3D11InputLayout* l = nullptr; Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11InputLayout**)>(sIAGetLayout)(c, &l); s.layout = l; if (l) l->Release(); }
  if (groups & GVb) {
    ID3D11Buffer* b[kVbN] = {};
    Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11Buffer**, UINT*, UINT*)>(sIAGetVB)(c, 0, kVbN, b, s.vbStride, s.vbOff);
    Take(s.vb, b, kVbN);
    for (int i = 0; i < kVbN; ++i) {
      s.vbHaz[i] = 0;
      if (s.vb[i]) { const CacheEnt* e = Info(s.vb[i], kBuf); if ((e->flags & (kInCap | kOutCap)) == (kInCap | kOutCap)) s.vbHaz[i] = 1; }
    }
  }
  if (groups & GIb) {
    ID3D11Buffer* b = nullptr; DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN; UINT off = 0;
    Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Buffer**, DXGI_FORMAT*, UINT*)>(sIAGetIB)(c, &b, &f, &off);
    s.ib = b; if (b) b->Release(); s.ibFmt = f; s.ibOff = off; s.ibHaz = 0;
    if (s.ib) { const CacheEnt* e = Info(s.ib, kBuf); if ((e->flags & (kInCap | kOutCap)) == (kInCap | kOutCap)) s.ibHaz = 1; }
  }
  if (groups & GTopo) { D3D11_PRIMITIVE_TOPOLOGY t{}; Orig<void(STDMETHODCALLTYPE*)(C*, D3D11_PRIMITIVE_TOPOLOGY*)>(sIAGetTopo)(c, &t); s.topo = t; }
  if (groups & (GOmRt | GOmUav)) {
    ID3D11RenderTargetView* rt[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* ds = nullptr;
    ID3D11UnorderedAccessView* u[kUavN] = {};
    Orig<void(STDMETHODCALLTYPE*)(C*, UINT, ID3D11RenderTargetView**, ID3D11DepthStencilView**, UINT, UINT, ID3D11UnorderedAccessView**)>(sOMGetRTUAV)(
        c, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rt, &ds, 0, static_cast<UINT>(g_uavSlots), u);
    Take(s.rtv, rt, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT);
    s.dsv = ds; if (ds) ds->Release();
    Take(s.omUav, u, kUavN);
  }
  if (groups & GBlend) { ID3D11BlendState* b = nullptr; Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11BlendState**, FLOAT*, UINT*)>(sOMGetBlend)(c, &b, s.bf, &s.mask); s.blend = b; if (b) b->Release(); }
  if (groups & GDepth) { ID3D11DepthStencilState* d = nullptr; UINT r = 0; Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11DepthStencilState**, UINT*)>(sOMGetDepth)(c, &d, &r); s.dss = d; if (d) d->Release(); s.sref = r; }
  if (groups & GRs) { ID3D11RasterizerState* r = nullptr; Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11RasterizerState**)>(sRSGetState)(c, &r); s.rs = r; if (r) r->Release(); }
  if (groups & GVp) { UINT n = kVpN; Orig<void(STDMETHODCALLTYPE*)(C*, UINT*, D3D11_VIEWPORT*)>(sRSGetVP)(c, &n, nullptr); s.nVP = n > kVpN ? kVpN : n; n = s.nVP; if (n) Orig<void(STDMETHODCALLTYPE*)(C*, UINT*, D3D11_VIEWPORT*)>(sRSGetVP)(c, &n, s.vp); }
  if (groups & GSc) { UINT n = kVpN; Orig<void(STDMETHODCALLTYPE*)(C*, UINT*, D3D11_RECT*)>(sRSGetScissor)(c, &n, nullptr); s.nSC = n > kVpN ? kVpN : n; n = s.nSC; if (n) Orig<void(STDMETHODCALLTYPE*)(C*, UINT*, D3D11_RECT*)>(sRSGetScissor)(c, &n, s.sc); }
  if (groups & GCsUav) { ID3D11UnorderedAccessView* u[kUavN] = {}; Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11UnorderedAccessView**)>(sCSGetUAV)(c, 0, static_cast<UINT>(g_uavSlots), u); Take(s.csUav, u, kUavN); }
  if (groups & GSo) { ID3D11Buffer* b[D3D11_SO_BUFFER_SLOT_COUNT] = {}; Orig<void(STDMETHODCALLTYPE*)(C*, UINT, ID3D11Buffer**)>(sSOGetTargets)(c, D3D11_SO_BUFFER_SLOT_COUNT, b); Take(s.so, b, D3D11_SO_BUFFER_SLOT_COUNT); }
  if (groups & GPred) { ID3D11Predicate* p = nullptr; BOOL v = FALSE; Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Predicate**, BOOL*)>(sGetPredication)(c, &p, &v); s.pred = p; if (p) p->Release(); s.predValue = v; }
  if (groups & (GOutputs | GInputs)) RebuildOuts();
  g_unknown &= ~groups;
  if ((groups & GOutputs) && OutsKnown()) TaintPrune();
}

// ---------------------------------------------------------------------------------------------------------------
// replay (worker thread): call d3d11's current in-object entry
template <class T, int S>
inline void PlayArr(const uint8_t* rec) {
  const RArr* r = reinterpret_cast<const RArr*>(rec);
  OrigW<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, T* const*)>(S)(g_ctx, r->start, r->n, r->h.flags & 1 ? nullptr : reinterpret_cast<T* const*>(r->p));
}
template <class T, int S>
inline void PlayShader(const uint8_t* rec) {
  const RShader* r = reinterpret_cast<const RShader*>(rec);
  OrigW<void(STDMETHODCALLTYPE*)(C*, T*, ID3D11ClassInstance* const*, UINT)>(S)(g_ctx, static_cast<T*>(r->s), nullptr, 0);
}
template <int S>
inline void PlayCB1(const uint8_t* rec) {
  const RCB1* r = reinterpret_cast<const RCB1*>(rec);
  ID3D11Buffer* const* P = reinterpret_cast<ID3D11Buffer* const*>(r->data);
  const UINT* Fi = reinterpret_cast<const UINT*>(P + r->n); const UINT* Nu = Fi + r->n;
  OrigW<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11Buffer* const*, const UINT*, const UINT*)>(S)(
      g_ctx, r->start, r->n, r->hasArr ? P : nullptr, r->hasFirst ? Fi : nullptr, r->hasNum ? Nu : nullptr);
}

inline void Replay(const uint8_t* rec) {
  const Hdr* h = reinterpret_cast<const Hdr*>(rec);
  C* c = g_ctx;
  switch (h->slot) {
    case sVSSetSRV: PlayArr<ID3D11ShaderResourceView, sVSSetSRV>(rec); break;
    case sPSSetSRV: PlayArr<ID3D11ShaderResourceView, sPSSetSRV>(rec); break;
    case sGSSetSRV: PlayArr<ID3D11ShaderResourceView, sGSSetSRV>(rec); break;
    case sHSSetSRV: PlayArr<ID3D11ShaderResourceView, sHSSetSRV>(rec); break;
    case sDSSetSRV: PlayArr<ID3D11ShaderResourceView, sDSSetSRV>(rec); break;
    case sCSSetSRV: PlayArr<ID3D11ShaderResourceView, sCSSetSRV>(rec); break;
    case sVSSetCB: PlayArr<ID3D11Buffer, sVSSetCB>(rec); break;
    case sPSSetCB: PlayArr<ID3D11Buffer, sPSSetCB>(rec); break;
    case sGSSetCB: PlayArr<ID3D11Buffer, sGSSetCB>(rec); break;
    case sHSSetCB: PlayArr<ID3D11Buffer, sHSSetCB>(rec); break;
    case sDSSetCB: PlayArr<ID3D11Buffer, sDSSetCB>(rec); break;
    case sCSSetCB: PlayArr<ID3D11Buffer, sCSSetCB>(rec); break;
    case sVSSetSamp: PlayArr<ID3D11SamplerState, sVSSetSamp>(rec); break;
    case sPSSetSamp: PlayArr<ID3D11SamplerState, sPSSetSamp>(rec); break;
    case sGSSetSamp: PlayArr<ID3D11SamplerState, sGSSetSamp>(rec); break;
    case sHSSetSamp: PlayArr<ID3D11SamplerState, sHSSetSamp>(rec); break;
    case sDSSetSamp: PlayArr<ID3D11SamplerState, sDSSetSamp>(rec); break;
    case sCSSetSamp: PlayArr<ID3D11SamplerState, sCSSetSamp>(rec); break;
    case sVSSetShader: PlayShader<ID3D11VertexShader, sVSSetShader>(rec); break;
    case sPSSetShader: PlayShader<ID3D11PixelShader, sPSSetShader>(rec); break;
    case sGSSetShader: PlayShader<ID3D11GeometryShader, sGSSetShader>(rec); break;
    case sHSSetShader: PlayShader<ID3D11HullShader, sHSSetShader>(rec); break;
    case sDSSetShader: PlayShader<ID3D11DomainShader, sDSSetShader>(rec); break;
    case sCSSetShader: PlayShader<ID3D11ComputeShader, sCSSetShader>(rec); break;
    case sVSSetCB1: PlayCB1<sVSSetCB1>(rec); break;
    case sPSSetCB1: PlayCB1<sPSSetCB1>(rec); break;
    case sGSSetCB1: PlayCB1<sGSSetCB1>(rec); break;
    case sHSSetCB1: PlayCB1<sHSSetCB1>(rec); break;
    case sDSSetCB1: PlayCB1<sDSSetCB1>(rec); break;
    case sCSSetCB1: PlayCB1<sCSSetCB1>(rec); break;
    case sIASetLayout: { const RP* r = reinterpret_cast<const RP*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, ID3D11InputLayout*)>(sIASetLayout)(c, static_cast<ID3D11InputLayout*>(r->a)); break; }
    case sIASetTopo: { const RP* r = reinterpret_cast<const RP*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, D3D11_PRIMITIVE_TOPOLOGY)>(sIASetTopo)(c, static_cast<D3D11_PRIMITIVE_TOPOLOGY>(r->u0)); break; }
    case sIASetIB: { const RP* r = reinterpret_cast<const RP*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, ID3D11Buffer*, DXGI_FORMAT, UINT)>(sIASetIB)(c, static_cast<ID3D11Buffer*>(r->a), static_cast<DXGI_FORMAT>(r->u0), static_cast<UINT>(r->u1)); break; }
    case sRSSetState: { const RP* r = reinterpret_cast<const RP*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, ID3D11RasterizerState*)>(sRSSetState)(c, static_cast<ID3D11RasterizerState*>(r->a)); break; }
    case sOMSetDepth: { const RP* r = reinterpret_cast<const RP*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, ID3D11DepthStencilState*, UINT)>(sOMSetDepth)(c, static_cast<ID3D11DepthStencilState*>(r->a), static_cast<UINT>(r->u0)); break; }
    case sSetPredication: { const RP* r = reinterpret_cast<const RP*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, ID3D11Predicate*, BOOL)>(sSetPredication)(c, static_cast<ID3D11Predicate*>(r->a), static_cast<BOOL>(r->u0)); break; }
    case sBegin: case sEnd: { const RP* r = reinterpret_cast<const RP*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, ID3D11Asynchronous*)>(h->slot)(c, static_cast<ID3D11Asynchronous*>(r->a)); break; }
    case sClearState: OrigW<void(STDMETHODCALLTYPE*)(C*)>(sClearState)(c); break;
    case sECL: { const RP* r = reinterpret_cast<const RP*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, ID3D11CommandList*, BOOL)>(sECL)(c, static_cast<ID3D11CommandList*>(r->a), static_cast<BOOL>(r->u0)); break; }
    case sCopyResource: { const RP* r = reinterpret_cast<const RP*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, ID3D11Resource*, ID3D11Resource*)>(sCopyResource)(c, static_cast<ID3D11Resource*>(r->a), static_cast<ID3D11Resource*>(r->b)); break; }
    case sDrawIdxInstIndirect: case sDrawInstIndirect: case sDispatchIndirect: { const RP* r = reinterpret_cast<const RP*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, ID3D11Buffer*, UINT)>(h->slot)(c, static_cast<ID3D11Buffer*>(r->a), static_cast<UINT>(r->u0)); break; }
    case sDraw: { const RD* r = reinterpret_cast<const RD*>(rec); OrigW<void(STDMETHODCALLTYPE*)(C*, UINT, UINT)>(sDraw)(c, r->v[0], r->v[1]); break; }
    case sDrawIndexed: { const RD* r = reinterpret_cast<const RD*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, INT)>(sDrawIndexed)(c, r->v[0], r->v[1], r->base); break; }
    case sDrawIdxInst: { const RD* r = reinterpret_cast<const RD*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, UINT, INT, UINT)>(sDrawIdxInst)(c, r->v[0], r->v[1], r->v[2], r->base, r->v[3]); break; }
    case sDrawInst: { const RD* r = reinterpret_cast<const RD*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, UINT, UINT)>(sDrawInst)(c, r->v[0], r->v[1], r->v[2], r->v[3]); break; }
    case sDispatch: { const RD* r = reinterpret_cast<const RD*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, UINT)>(sDispatch)(c, r->v[0], r->v[1], r->v[2]); break; }
    case sIASetVB: { const RVB* r = reinterpret_cast<const RVB*>(rec);
      ID3D11Buffer* const* P = reinterpret_cast<ID3D11Buffer* const*>(r->data); const UINT* S = reinterpret_cast<const UINT*>(P + r->n); const UINT* O = S + r->n;
      OrigW<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11Buffer* const*, const UINT*, const UINT*)>(sIASetVB)(c, r->start, r->n, r->hasB ? P : nullptr, r->hasS ? S : nullptr, r->hasO ? O : nullptr);
      break; }
    case sOMSetRT: { const ROM* r = reinterpret_cast<const ROM*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*)>(sOMSetRT)(
          c, r->n, r->hasArr ? reinterpret_cast<ID3D11RenderTargetView* const*>(r->rtv) : nullptr, static_cast<ID3D11DepthStencilView*>(r->dsv));
      break; }
    case sOMSetRTUAV: { const ROMU* r = reinterpret_cast<const ROMU*>(rec);
      const bool keepRT = r->nRT == D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, keepU = r->nUAV == D3D11_KEEP_UNORDERED_ACCESS_VIEWS;
      const UINT cRT = keepRT ? 0 : r->nRT, cU = keepU ? 0 : r->nUAV;
      void* const* P = reinterpret_cast<void* const*>(r->data); const UINT* Cn = reinterpret_cast<const UINT*>(P + cRT + cU);
      OrigW<void(STDMETHODCALLTYPE*)(C*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*, UINT, UINT, ID3D11UnorderedAccessView* const*, const UINT*)>(sOMSetRTUAV)(
          c, r->nRT, r->hasRT ? reinterpret_cast<ID3D11RenderTargetView* const*>(P) : nullptr, static_cast<ID3D11DepthStencilView*>(r->dsv), r->uavStart, r->nUAV,
          r->hasUAV ? reinterpret_cast<ID3D11UnorderedAccessView* const*>(P + cRT) : nullptr, r->hasCounts ? Cn : nullptr);
      break; }
    case sCSSetUAV: { const RCSU* r = reinterpret_cast<const RCSU*>(rec);
      ID3D11UnorderedAccessView* const* P = reinterpret_cast<ID3D11UnorderedAccessView* const*>(r->data); const UINT* Cn = reinterpret_cast<const UINT*>(P + r->n);
      OrigW<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11UnorderedAccessView* const*, const UINT*)>(sCSSetUAV)(c, r->start, r->n, r->hasArr ? P : nullptr, r->hasCounts ? Cn : nullptr);
      break; }
    case sSOSetTargets: { const RSO* r = reinterpret_cast<const RSO*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, UINT, ID3D11Buffer* const*, const UINT*)>(sSOSetTargets)(
          c, r->n, r->hasB ? reinterpret_cast<ID3D11Buffer* const*>(r->b) : nullptr, r->hasO ? r->off : nullptr);
      break; }
    case sOMSetBlend: { const RBlend* r = reinterpret_cast<const RBlend*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, ID3D11BlendState*, const FLOAT*, UINT)>(sOMSetBlend)(c, static_cast<ID3D11BlendState*>(r->s), r->hasF ? r->f : nullptr, r->mask);
      break; }
    case sRSSetVP: { const RVP* r = reinterpret_cast<const RVP*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, UINT, const D3D11_VIEWPORT*)>(sRSSetVP)(c, r->n, r->hasArr ? reinterpret_cast<const D3D11_VIEWPORT*>(r->data) : nullptr); break; }
    case sRSSetScissor: { const RVP* r = reinterpret_cast<const RVP*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, UINT, const D3D11_RECT*)>(sRSSetScissor)(c, r->n, r->hasArr ? reinterpret_cast<const D3D11_RECT*>(r->data) : nullptr); break; }
    case sClearRTV: { const RClear* r = reinterpret_cast<const RClear*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, ID3D11RenderTargetView*, const FLOAT*)>(sClearRTV)(c, static_cast<ID3D11RenderTargetView*>(r->v), r->f); break; }
    case sClearUAVUint: { const RClear* r = reinterpret_cast<const RClear*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, ID3D11UnorderedAccessView*, const UINT*)>(sClearUAVUint)(c, static_cast<ID3D11UnorderedAccessView*>(r->v), r->u); break; }
    case sClearUAVFloat: { const RClear* r = reinterpret_cast<const RClear*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, ID3D11UnorderedAccessView*, const FLOAT*)>(sClearUAVFloat)(c, static_cast<ID3D11UnorderedAccessView*>(r->v), r->f); break; }
    case sClearDSV: { const RClear* r = reinterpret_cast<const RClear*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, ID3D11DepthStencilView*, UINT, FLOAT, UINT8)>(sClearDSV)(c, static_cast<ID3D11DepthStencilView*>(r->v), r->u[0], r->f[0], static_cast<UINT8>(r->u[1]));
      break; }
    case sCopyRegion: { const RCopyR* r = reinterpret_cast<const RCopyR*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, ID3D11Resource*, UINT, UINT, UINT, UINT, ID3D11Resource*, UINT, const D3D11_BOX*)>(sCopyRegion)(
          c, static_cast<ID3D11Resource*>(r->d), r->dsub, r->x, r->y, r->z, static_cast<ID3D11Resource*>(r->s), r->ssub, r->hasBox ? &r->box : nullptr);
      break; }
    case sUpdateSub: { const RUpd* r = reinterpret_cast<const RUpd*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT)>(sUpdateSub)(
          c, static_cast<ID3D11Resource*>(r->d), r->sub, r->hasBox ? &r->box : nullptr, r->data, r->rowPitch, r->depthPitch);
      break; }
    case sUpdateSub1: { const RUpd* r = reinterpret_cast<const RUpd*>(rec);
      OrigW<void(STDMETHODCALLTYPE*)(C*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT, UINT)>(sUpdateSub1)(
          c, static_cast<ID3D11Resource*>(r->d), r->sub, r->hasBox ? &r->box : nullptr, r->data, r->rowPitch, r->depthPitch, r->flags);
      break; }
    default: break;   // never recorded
  }
}

#ifdef D3DSUB_TEST_TRACE
inline const uint8_t* volatile g_curRec = nullptr;   // tests: the record being replayed (crash reports)
#endif
inline DWORD WINAPI WorkerMain(void*) {
  uint64_t tail = g_tail.load(std::memory_order_relaxed);
  int idle = 0;
  for (;;) {
    uint64_t head = g_head.load(std::memory_order_acquire);
    if (head == tail) {
      if (g_quit.load(std::memory_order_acquire)) return 0;
      if (++idle < 20000) { _mm_pause(); continue; }   // ~ tens of us hot, then sleep until woken
      idle = 0;
      g_sleeping.store(true, std::memory_order_seq_cst);
      if (g_head.load(std::memory_order_seq_cst) == tail && !g_quit.load())
        WaitForSingleObject(g_wake, g_active.load(std::memory_order_relaxed) ? 1 : 20);
      g_sleeping.store(false, std::memory_order_relaxed);
      continue;
    }
    idle = 0;
    uint32_t n = 0;
    while (tail != head) {
      const uint8_t* rec = g_ring + (tail % kRingBytes);
      const Hdr* h = reinterpret_cast<const Hdr*>(rec);
#ifdef D3DSUB_TEST_TRACE
      g_curRec = rec;
#endif
      if (h->slot != sWrap) { Replay(rec); Bump(g_stats.replayed); }
      tail += h->bytes;
      if ((++n & 31) == 0) g_tail.store(tail, std::memory_order_release);
    }
    g_tail.store(tail, std::memory_order_release);
  }
}

// ---------------------------------------------------------------------------------------------------------------
// sections: drain, then run directly until the section ends (OpenXR, NGX, Present, a producer's Multithread::Enter)
inline void SectionEnter(int why) {
  if (!g_active.load(std::memory_order_acquire)) return;
  const DWORD t = Tid();
  if (t != g_producer.load(std::memory_order_relaxed)) { if (t != g_workerTid) ForeignWait(); return; }
  if (g_bypass++ == 0) Drain(why);
  // DXGI's Present / ResizeBuffers change the context's bindings inside DXGI (flip model unbinds the back buffer's
  // render targets), behind the table: outputs and inputs are read back when next asked, in the section and after it
  if (why == wPresent) { g_leaveUnknown |= GOutputs | GInputs; Unknown(GOutputs | GInputs); }
}
inline void SectionLeave() {
  if (Tid() != g_producer.load(std::memory_order_relaxed)) return;
  if (g_bypass > 0 && --g_bypass == 0 && g_leaveUnknown) { Unknown(g_leaveUnknown); g_leaveUnknown = 0; }
}
struct Section {
  explicit Section(int why) { SectionEnter(why); }
  ~Section() { SectionLeave(); }
};

// ---------------------------------------------------------------------------------------------------------------
// thunks for the slots that are not recorded, and the stubs every private-table entry points at
// drain thunk: save the argument registers (and xmm0-3), PreCall(slot), restore, jump to d3d11's CURRENT in-object
// entry. Stack arguments are untouched (rsp is back at entry when it jumps).
inline void __stdcall PreCall(int slot) {
  const int m = GetMode();
  if (m == kRecord || m == kBypass) {
    if (m == kRecord) Drain(wSlot, slot);
    else Bump(g_stats.perSlotDrained[slot]);
  } else if (m == kForeign) {
    ForeignWait();
  }
}
inline uint8_t* EmitDrainThunk(uint8_t* p, int slot) {
  auto b = [&](std::initializer_list<uint8_t> v) { for (uint8_t x : v) *p++ = x; };
  auto q = [&](uint64_t v) { memcpy(p, &v, 8); p += 8; };
  b({0x51, 0x52, 0x41, 0x50, 0x41, 0x51});          // push rcx, rdx, r8, r9
  b({0x48, 0x83, 0xEC, 0x68});                      // sub rsp, 0x68
  b({0xF3, 0x0F, 0x7F, 0x44, 0x24, 0x20});          // movdqu [rsp+0x20], xmm0
  b({0xF3, 0x0F, 0x7F, 0x4C, 0x24, 0x30});          // movdqu [rsp+0x30], xmm1
  b({0xF3, 0x0F, 0x7F, 0x54, 0x24, 0x40});          // movdqu [rsp+0x40], xmm2
  b({0xF3, 0x0F, 0x7F, 0x5C, 0x24, 0x50});          // movdqu [rsp+0x50], xmm3
  b({0xB9}); { int32_t s = slot; memcpy(p, &s, 4); p += 4; }   // mov ecx, slot
  b({0x48, 0xB8}); q(reinterpret_cast<uint64_t>(&PreCall));    // mov rax, PreCall
  b({0xFF, 0xD0});                                  // call rax
  b({0xF3, 0x0F, 0x6F, 0x44, 0x24, 0x20});          // movdqu xmm0, [rsp+0x20]
  b({0xF3, 0x0F, 0x6F, 0x4C, 0x24, 0x30});
  b({0xF3, 0x0F, 0x6F, 0x54, 0x24, 0x40});
  b({0xF3, 0x0F, 0x6F, 0x5C, 0x24, 0x50});
  b({0x48, 0x83, 0xC4, 0x68});                      // add rsp, 0x68
  b({0x41, 0x59, 0x41, 0x58, 0x5A, 0x59});          // pop r9, r8, rdx, rcx
  b({0x48, 0xB8}); q(reinterpret_cast<uint64_t>(&g_obj));      // mov rax, &g_obj
  b({0x48, 0x8B, 0x00});                            // mov rax, [rax]
  b({0xFF, 0xA0}); { int32_t off = slot * 8; memcpy(p, &off, 4); p += 4; }   // jmp [rax + slot*8]
  return p;
}
inline uint8_t* EmitPassThunk(uint8_t* p, int slot) {
  auto b = [&](std::initializer_list<uint8_t> v) { for (uint8_t x : v) *p++ = x; };
  b({0x48, 0xB8}); uint64_t a = reinterpret_cast<uint64_t>(&g_obj); memcpy(p, &a, 8); p += 8;
  b({0x48, 0x8B, 0x00});
  b({0xFF, 0xA0}); int32_t off = slot * 8; memcpy(p, &off, 4); p += 4;
  return p;
}
// stub in front of a recorder / getter: jmp [rip+0]; dq target (so every entry of the private table is IsBase)
inline uint8_t* EmitJump(uint8_t* p, void* target) {
  *p++ = 0xFF; *p++ = 0x25; memset(p, 0, 4); p += 4;
  const uint64_t a = reinterpret_cast<uint64_t>(target); memcpy(p, &a, 8); p += 8;
  return p;
}

inline bool IsPassSlot(int s) {
  return s <= sSetPDI || s == sGetType || s == sGetContextFlags || s == sIsAnnotationEnabled;
}

inline void* Recorder(int s) {
#define R_(x) return reinterpret_cast<void*>(&x)
  switch (s) {
    case sVSSetSRV: R_((RecArr<sVSSetSRV, kVS, 0, ID3D11ShaderResourceView>));
    case sHSSetSRV: R_((RecArr<sHSSetSRV, kHS, 0, ID3D11ShaderResourceView>));
    case sDSSetSRV: R_((RecArr<sDSSetSRV, kDS, 0, ID3D11ShaderResourceView>));
    case sGSSetSRV: R_((RecArr<sGSSetSRV, kGS, 0, ID3D11ShaderResourceView>));
    case sPSSetSRV: R_((RecArr<sPSSetSRV, kPS, 0, ID3D11ShaderResourceView>));
    case sCSSetSRV: R_((RecArr<sCSSetSRV, kCS, 0, ID3D11ShaderResourceView>));
    case sVSSetSamp: R_((RecArr<sVSSetSamp, kVS, 1, ID3D11SamplerState>));
    case sHSSetSamp: R_((RecArr<sHSSetSamp, kHS, 1, ID3D11SamplerState>));
    case sDSSetSamp: R_((RecArr<sDSSetSamp, kDS, 1, ID3D11SamplerState>));
    case sGSSetSamp: R_((RecArr<sGSSetSamp, kGS, 1, ID3D11SamplerState>));
    case sPSSetSamp: R_((RecArr<sPSSetSamp, kPS, 1, ID3D11SamplerState>));
    case sCSSetSamp: R_((RecArr<sCSSetSamp, kCS, 1, ID3D11SamplerState>));
    case sVSSetCB: R_((RecArr<sVSSetCB, kVS, 2, ID3D11Buffer>));
    case sHSSetCB: R_((RecArr<sHSSetCB, kHS, 2, ID3D11Buffer>));
    case sDSSetCB: R_((RecArr<sDSSetCB, kDS, 2, ID3D11Buffer>));
    case sGSSetCB: R_((RecArr<sGSSetCB, kGS, 2, ID3D11Buffer>));
    case sPSSetCB: R_((RecArr<sPSSetCB, kPS, 2, ID3D11Buffer>));
    case sCSSetCB: R_((RecArr<sCSSetCB, kCS, 2, ID3D11Buffer>));
    case sVSSetShader: R_((RecShader<sVSSetShader, kVS, ID3D11VertexShader>));
    case sHSSetShader: R_((RecShader<sHSSetShader, kHS, ID3D11HullShader>));
    case sDSSetShader: R_((RecShader<sDSSetShader, kDS, ID3D11DomainShader>));
    case sGSSetShader: R_((RecShader<sGSSetShader, kGS, ID3D11GeometryShader>));
    case sPSSetShader: R_((RecShader<sPSSetShader, kPS, ID3D11PixelShader>));
    case sCSSetShader: R_((RecShader<sCSSetShader, kCS, ID3D11ComputeShader>));
    case sVSSetCB1: R_((RecCB1<sVSSetCB1, kVS>));
    case sHSSetCB1: R_((RecCB1<sHSSetCB1, kHS>));
    case sDSSetCB1: R_((RecCB1<sDSSetCB1, kDS>));
    case sGSSetCB1: R_((RecCB1<sGSSetCB1, kGS>));
    case sPSSetCB1: R_((RecCB1<sPSSetCB1, kPS>));
    case sCSSetCB1: R_((RecCB1<sCSSetCB1, kCS>));
    case sIASetLayout: R_(R_IASetInputLayout);
    case sIASetTopo: R_(R_IASetTopology);
    case sIASetIB: R_(R_IASetIndexBuffer);
    case sIASetVB: R_(R_IASetVB);
    case sRSSetState: R_(R_RSSetState);
    case sRSSetVP: R_((R_RSArr<sRSSetVP, D3D11_VIEWPORT>));
    case sRSSetScissor: R_((R_RSArr<sRSSetScissor, D3D11_RECT>));
    case sOMSetDepth: R_(R_OMSetDepth);
    case sOMSetBlend: R_(R_OMSetBlend);
    case sOMSetRT: R_(R_OMSetRT);
    case sOMSetRTUAV: R_(R_OMSetRTUAV);
    case sCSSetUAV: R_(R_CSSetUAV);
    case sSOSetTargets: R_(R_SOSetTargets);
    case sSetPredication: R_(R_SetPredication);
    case sBegin: R_(R_Begin);
    case sEnd: R_(R_End);
    case sClearState: R_(R_ClearState);
    case sECL: R_(R_ECL);
    case sSwapState: R_(R_SwapState);
    case sDraw: R_(R_Draw);
    case sDrawIndexed: R_(R_DrawIndexed);
    case sDrawIdxInst: R_(R_DrawIdxInst);
    case sDrawInst: R_(R_DrawInst);
    case sDrawIdxInstIndirect: R_(R_Indirect<sDrawIdxInstIndirect>);
    case sDrawInstIndirect: R_(R_Indirect<sDrawInstIndirect>);
    case sDispatch: R_(R_Dispatch);
    case sDispatchIndirect: R_(R_Indirect<sDispatchIndirect>);
    case sCopyResource: R_(R_CopyResource);
    case sCopyRegion: R_(R_CopyRegion);
    case sUpdateSub: R_(R_UpdateSub);
    case sUpdateSub1: R_(R_UpdateSub1);
    case sMap: R_(R_Map);   // r10: drains like the thunk, counts the Map kinds
    case sClearRTV: R_(R_ClearRTV);
    case sClearUAVUint: R_(R_ClearUAVUint);
    case sClearUAVFloat: R_(R_ClearUAVFloat);
    case sClearDSV: R_(R_ClearDSV);
    // getters
    case sVSGetSRV: R_((GetArr<sVSGetSRV, kVS, 0, ID3D11ShaderResourceView>));
    case sHSGetSRV: R_((GetArr<sHSGetSRV, kHS, 0, ID3D11ShaderResourceView>));
    case sDSGetSRV: R_((GetArr<sDSGetSRV, kDS, 0, ID3D11ShaderResourceView>));
    case sGSGetSRV: R_((GetArr<sGSGetSRV, kGS, 0, ID3D11ShaderResourceView>));
    case sPSGetSRV: R_((GetArr<sPSGetSRV, kPS, 0, ID3D11ShaderResourceView>));
    case sCSGetSRV: R_((GetArr<sCSGetSRV, kCS, 0, ID3D11ShaderResourceView>));
    case sVSGetSamp: R_((GetArr<sVSGetSamp, kVS, 1, ID3D11SamplerState>));
    case sHSGetSamp: R_((GetArr<sHSGetSamp, kHS, 1, ID3D11SamplerState>));
    case sDSGetSamp: R_((GetArr<sDSGetSamp, kDS, 1, ID3D11SamplerState>));
    case sGSGetSamp: R_((GetArr<sGSGetSamp, kGS, 1, ID3D11SamplerState>));
    case sPSGetSamp: R_((GetArr<sPSGetSamp, kPS, 1, ID3D11SamplerState>));
    case sCSGetSamp: R_((GetArr<sCSGetSamp, kCS, 1, ID3D11SamplerState>));
    case sVSGetCB: R_((GetArr<sVSGetCB, kVS, 2, ID3D11Buffer>));
    case sHSGetCB: R_((GetArr<sHSGetCB, kHS, 2, ID3D11Buffer>));
    case sDSGetCB: R_((GetArr<sDSGetCB, kDS, 2, ID3D11Buffer>));
    case sGSGetCB: R_((GetArr<sGSGetCB, kGS, 2, ID3D11Buffer>));
    case sPSGetCB: R_((GetArr<sPSGetCB, kPS, 2, ID3D11Buffer>));
    case sCSGetCB: R_((GetArr<sCSGetCB, kCS, 2, ID3D11Buffer>));
    case sVSGetCB1: R_((GetCB1<sVSGetCB1, kVS>));
    case sHSGetCB1: R_((GetCB1<sHSGetCB1, kHS>));
    case sDSGetCB1: R_((GetCB1<sDSGetCB1, kDS>));
    case sGSGetCB1: R_((GetCB1<sGSGetCB1, kGS>));
    case sPSGetCB1: R_((GetCB1<sPSGetCB1, kPS>));
    case sCSGetCB1: R_((GetCB1<sCSGetCB1, kCS>));
    case sVSGetShader: R_((GetShader<sVSGetShader, kVS, ID3D11VertexShader>));
    case sHSGetShader: R_((GetShader<sHSGetShader, kHS, ID3D11HullShader>));
    case sDSGetShader: R_((GetShader<sDSGetShader, kDS, ID3D11DomainShader>));
    case sGSGetShader: R_((GetShader<sGSGetShader, kGS, ID3D11GeometryShader>));
    case sPSGetShader: R_((GetShader<sPSGetShader, kPS, ID3D11PixelShader>));
    case sCSGetShader: R_((GetShader<sCSGetShader, kCS, ID3D11ComputeShader>));
    case sIAGetLayout: R_(G_IAGetLayout);
    case sIAGetVB: R_(G_IAGetVB);
    case sIAGetIB: R_(G_IAGetIB);
    case sIAGetTopo: R_(G_IAGetTopo);
    case sGetPredication: R_(G_GetPredication);
    case sOMGetRT: R_(G_OMGetRT);
    case sOMGetRTUAV: R_(G_OMGetRTUAV);
    case sOMGetBlend: R_(G_OMGetBlend);
    case sOMGetDepth: R_(G_OMGetDepth);
    case sSOGetTargets: R_(G_SOGetTargets);
    case sRSGetState: R_(G_RSGetState);
    case sRSGetVP: R_((G_RSArr<sRSGetVP, D3D11_VIEWPORT>));
    case sRSGetScissor: R_((G_RSArr<sRSGetScissor, D3D11_RECT>));
    case sCSGetUAV: R_(G_CSGetUAV);
    default: return nullptr;
  }
#undef R_
}

// ---------------------------------------------------------------------------------------------------------------
// ID3D11Multithread on the context: Enter / Leave so a thread holding d3d11's lock never waits for the worker (which
// needs that lock), SetMultithreadProtected kept on while installed (the caller's value is remembered and answered).
inline void** g_mtObj = nullptr;          // the interface pointer (its vptr is redirected)
inline void** g_mtOrigVt = nullptr;
inline void* g_mtOwn[7] = {};
inline BOOL g_mtAppValue = FALSE;
using MtVoid = void(STDMETHODCALLTYPE*)(void*);
using MtSet = BOOL(STDMETHODCALLTYPE*)(void*, BOOL);
using MtGet = BOOL(STDMETHODCALLTYPE*)(void*);
inline thread_local int t_mtSection = 0;   // the producer's Enters that opened a section
inline void STDMETHODCALLTYPE MtEnter(void* self) {
  const DWORD t = Tid();
  if (g_active.load(std::memory_order_acquire) && t != g_workerTid) {
    if (t == g_producer.load(std::memory_order_relaxed)) { SectionEnter(wMtEnter); ++t_mtSection; }
    else if (t_mtDepth == 0) ForeignWait();   // before the lock: the worker can still finish what came before
  }
  ++t_mtDepth;   // this thread holds (or is about to hold) d3d11's lock: it never waits for the worker inside
  reinterpret_cast<MtVoid>(g_mtOrigVt[3])(self);
}
inline void STDMETHODCALLTYPE MtLeave(void* self) {
  reinterpret_cast<MtVoid>(g_mtOrigVt[4])(self);
  if (t_mtDepth > 0) --t_mtDepth;
  if (t_mtSection > 0) { --t_mtSection; SectionLeave(); }
}
inline BOOL STDMETHODCALLTYPE MtSetProt(void* self, BOOL v) {
  const BOOL prev = g_mtAppValue;
  g_mtAppValue = v;
  if (!g_installed.load()) return reinterpret_cast<MtSet>(g_mtOrigVt[5])(self, v);
  reinterpret_cast<MtSet>(g_mtOrigVt[5])(self, TRUE);
  return prev;
}
inline BOOL STDMETHODCALLTYPE MtGetProt(void* self) {
  if (!g_installed.load()) return reinterpret_cast<MtGet>(g_mtOrigVt[6])(self);
  return g_mtAppValue;
}

// ---------------------------------------------------------------------------------------------------------------
// public API
inline void ReleaseSavedStates();
inline void CloseForKill() {   // producer
  if (!g_active.load(std::memory_order_acquire)) return;
  Drain(wKill);
  g_active.store(false, std::memory_order_release);
  g_killed.store(true);
  Bump(g_stats.kills);
  // As End: a release another thread queued while the window was closing runs now (no later drain would run it:
  // the window never opens again), and the swapped-out context states' references go (Begin never runs again to
  // let them go).
  ProcessPending(~0ull);
  ReleaseSavedStates();
}
// Kill switch: the producer's next call drains, runs the queued releases and closes the window for the session.
inline void Kill(const char* why) {
  const char* expected = nullptr;
  g_killWhy.compare_exchange_strong(expected, why ? why : "kill switch");
  g_killReq.store(true);
}

// Point ctx's vptr at the private table and start the worker. Refuses (false + reason) when the context is not an
// immediate ID3D11DeviceContext4, its table is not at object + 8, or any entry of it is not d3d11.dll's (another hook
// is already in it: the payload's hooks must sit above the private table, never below it).
inline bool Install(ID3D11DeviceContext* ctx, const char** why = nullptr) {
  auto fail = [&](const char* w) { if (why) *why = w; return false; };
  if (g_installed.load()) return fail("already installed");
  if (!ctx || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return fail("not an immediate context");
  ID3D11DeviceContext4* c4 = nullptr;
  if (FAILED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext4), reinterpret_cast<void**>(&c4))) || !c4) return fail("no ID3D11DeviceContext4");
  c4->Release();
  ID3D11DeviceContext1* c1 = nullptr;
  ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1));
  if (!c1) return fail("no ID3D11DeviceContext1");
  c1->Release();   // the context outlives the install (DCS keeps it); no reference held here
  if (static_cast<void*>(c1) != static_cast<void*>(ctx) || static_cast<void*>(c4) != static_cast<void*>(ctx))
    return fail("the context's interfaces are not one pointer (calls through another one would bypass the table)");
  void** inObj = *reinterpret_cast<void***>(ctx);
  if (reinterpret_cast<uint8_t*>(inObj) != reinterpret_cast<uint8_t*>(ctx) + 8) return fail("table not in the context object (+8)");
  HMODULE d3d = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          static_cast<LPCWSTR>(inObj[sDraw]), &d3d) || !d3d)
    return fail("the context's Draw is in no module");
  {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(d3d);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const uint8_t*>(d3d) + dos->e_lfanew);
    g_d3dLo = reinterpret_cast<uintptr_t>(d3d);
    g_d3dHi = g_d3dLo + nt->OptionalHeader.SizeOfImage;
  }
  for (int s = 0; s < kSlots; ++s)
    if (!InD3d11(inObj[s])) return fail("an entry of the context table is not d3d11's own (another hook is already in it)");
  if (!g_relOrig) return fail("d3d11's Release is not hooked (InstallRelease first)");
  g_ctx = c1;
  g_dev = nullptr;
  ctx->GetDevice(&g_dev);
  if (g_dev) { g_uavSlots = g_dev->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_1 ? kUavN : 8; g_dev->Release(); }
  g_obj = inObj;
  for (int s = 0; s < kSlots; ++s) g_lastGood[s] = inObj[s];
  if (!g_ring) g_ring = static_cast<uint8_t*>(VirtualAlloc(nullptr, kRingBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!g_thunks) g_thunks = static_cast<uint8_t*>(VirtualAlloc(nullptr, kThunkBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!g_own) g_own = static_cast<void**>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!g_sh) g_sh = static_cast<Shadow*>(VirtualAlloc(nullptr, sizeof(Shadow), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!g_cache) g_cache = static_cast<CacheEnt*>(VirtualAlloc(nullptr, sizeof(CacheEnt) * kCacheSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!g_pend) g_pend = static_cast<PendRel*>(VirtualAlloc(nullptr, sizeof(PendRel) * kPendCap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!g_ring || !g_thunks || !g_own || !g_sh || !g_cache || !g_pend) return fail("out of memory");
  DWORD old = 0;
  VirtualProtect(g_thunks, kThunkBytes, PAGE_READWRITE, &old);
  for (int s = 0; s < kSlots; ++s) {
    uint8_t* t = g_thunks + s * kThunkStride;
    uint8_t* end = nullptr;
    if (void* r = Recorder(s)) end = EmitJump(t, r);
    else if (IsPassSlot(s)) end = EmitPassThunk(t, s);
    else end = EmitDrainThunk(t, s);
    if (static_cast<size_t>(end - t) > kThunkStride) {   // never: a stub longer than its stride would overwrite the next
      VirtualProtect(g_thunks, kThunkBytes, PAGE_EXECUTE_READ, &old);
      return fail("internal: a stub is longer than its stride");
    }
    g_own[s] = t;
  }
  // ID3D11Multithread: its table, redirected the same way when its vptr lives in the context object
  {
    ID3D11Multithread* mt = nullptr;
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&mt))) && mt) {
      g_protected = mt->GetMultithreadProtected();
      g_mtAppValue = g_protected;
      const uintptr_t a = reinterpret_cast<uintptr_t>(mt), c = reinterpret_cast<uintptr_t>(ctx);
      mt->Release();
      // d3d11 (2026-12): the interface sits 40 bytes before the context's in the same object, its vptr d3d11's class
      // table (never rewritten by d3d11); only this object's vptr is redirected
      if ((a > c ? a - c : c - a) > 0x10000 || !InD3d11(*reinterpret_cast<void**>(mt))) {
        VirtualProtect(g_thunks, kThunkBytes, PAGE_EXECUTE_READ, &old);
        return fail("ID3D11Multithread is not part of the context object (or its table is not d3d11's)");
      }
      g_mtObj = reinterpret_cast<void**>(mt);
      g_mtOrigVt = *reinterpret_cast<void***>(mt);
      uint8_t* base = g_thunks + kSlots * kThunkStride;
      for (int i = 0; i < 3; ++i) { g_mtOwn[i] = base + i * 16; EmitJump(base + i * 16, g_mtOrigVt[i]); }
      void* fns[4] = {reinterpret_cast<void*>(&MtEnter), reinterpret_cast<void*>(&MtLeave), reinterpret_cast<void*>(&MtSetProt), reinterpret_cast<void*>(&MtGetProt)};
      for (int i = 0; i < 4; ++i) { g_mtOwn[3 + i] = base + (3 + i) * 16; EmitJump(base + (3 + i) * 16, fns[i]); }
    } else {
      VirtualProtect(g_thunks, kThunkBytes, PAGE_EXECUTE_READ, &old);
      return fail("no ID3D11Multithread");
    }
  }
  VirtualProtect(g_thunks, kThunkBytes, PAGE_EXECUTE_READ, &old);
  FlushInstructionCache(GetCurrentProcess(), g_thunks, kThunkBytes);
  if (!g_wake) g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  g_head.store(0); g_tail.store(0); g_wpos = 0; g_wposPub.store(0); g_tailSeen = 0;
  g_quit.store(false); g_killReq.store(false); g_killed.store(false); g_active.store(false); g_killWhy.store(nullptr);
  g_worker = CreateThread(nullptr, 0, &WorkerMain, nullptr, 0, &g_workerTid);
  if (!g_worker) return fail("no worker thread");
  // d3d11's own lock on: a call from another thread is then serialized with the worker by d3d11
  reinterpret_cast<MtSet>(g_mtOrigVt[5])(g_mtObj, TRUE);
  *reinterpret_cast<void***>(g_mtObj) = g_mtOwn;
  *reinterpret_cast<void***>(ctx) = g_own;   // from here on every caller goes through the private table
  g_installed.store(true);
  return true;
}

// The context states swapped out by SwapDeviceContextState are held (AddRef) while their shadow is saved. They are let
// go whenever the window closes (the saved shadows are dead by then: Begin starts from nothing) and at Uninstall, so a
// closed or removed submission thread keeps no reference on DCS's state objects (nor, through them, on the device).
inline void ReleaseSavedStates() {
  for (SavedShadow& s : g_saved)
    if (s.state) { static_cast<IUnknown*>(s.state)->Release(); s.state = nullptr; }
}

// Open the window on the calling thread (the producer). The shadow starts unknown (read back on first use).
inline void Begin() {
  if (!g_installed.load() || g_killed.load() || g_killReq.load()) return;
  if (g_active.load()) return;
  memset(g_sh, 0, sizeof(Shadow));
  g_unknown = GAll;
  // objects may have died (and their addresses been reused) while the window was closed: no cached info survives,
  // nor a saved shadow of a swapped-out state
  CacheClear();
  TaintClear();
  ReleaseSavedStates();
  g_foreignDirty.store(0);
  g_bypass = 0; g_leaveUnknown = 0;
  g_producer.store(Tid(), std::memory_order_relaxed);
  g_active.store(true, std::memory_order_release);
  SetEvent(g_wake);
}

// Close the window (producer): everything queued runs before this returns.
inline void End() {
  if (!g_active.load(std::memory_order_acquire)) return;
  if (Tid() == g_producer.load()) Drain(wEnd); else ForeignWait();
  g_active.store(false, std::memory_order_release);
  if (Tid() == g_producer.load()) { ProcessPending(~0ull); ReleaseSavedStates(); }
}

// Put d3d11's vptr back (producer thread) and stop the worker. Thunks and table stay mapped.
inline void Uninstall() {
  if (!g_installed.load()) return;
  End();
  *reinterpret_cast<void***>(g_ctx) = g_obj;
  if (g_mtObj) {
    *reinterpret_cast<void***>(g_mtObj) = g_mtOrigVt;
    reinterpret_cast<MtSet>(g_mtOrigVt[5])(g_mtObj, g_mtAppValue);
  }
  g_quit.store(true); SetEvent(g_wake);
  if (g_worker) { WaitForSingleObject(g_worker, INFINITE); CloseHandle(g_worker); g_worker = nullptr; }
  g_installed.store(false);
  ReleaseSavedStates();
}

// Payload stop (window closed and killed): the worker thread ends; the private tables stay in place for good, so
// the table hooks other features put on them stay in the call path until each takes its own out (an Uninstall here
// would drop all of them from DCS's calls at once, mid-frame, before their own shutdowns run).
inline bool StopWorker() {
  if (!g_installed.load() || g_active.load()) return false;
  g_quit.store(true); SetEvent(g_wake);
  if (g_worker) { WaitForSingleObject(g_worker, INFINITE); CloseHandle(g_worker); g_worker = nullptr; }
  return true;
}

inline bool Installed() { return g_installed.load(); }
inline bool Active() { return g_active.load(); }
inline bool Killed() { return g_killed.load(); }
inline bool KillRequested() { return g_killReq.load(); }

// ---------------------------------------------------------------------------------------------------------------
// live pause ([D3D] SubmitThreadPause, default 0; measure / A-B only). The window can be closed and opened again by
// the producer thread at its safe point (the return of an xrEndFrame, outside every Section): closing is End() (the
// ring drained, the queued releases run, every later call goes straight to d3d11 through the same private table),
// opening is Begin() (the shadow starts unknown and is read back on first use). Both already existed for the install
// and the kill; the pause only makes the pair repeatable. The request is one atomic; a switch happens at the next safe
// point after it, never inside a call group. Not a kill: Killed() stays false, the worker thread keeps running (idle),
// d3d11's multithread protection stays on as at Install.
// Every switch is stamped (QPC, taken on the producer right after the window changed state) into a small ring the
// worker logs from, so a reader can align it with the frame-time lines.
struct SwitchRec { int64_t qpc; uint64_t frame; uint32_t seq; uint32_t open; };
constexpr uint32_t kSwitchRing = 64;
inline std::atomic<bool> g_pauseReq{false};
inline SwitchRec g_swRing[kSwitchRing] = {};
inline std::atomic<uint32_t> g_swHead{0}, g_swTail{0};   // head: producer; tail: the logging thread
inline std::atomic<uint32_t> g_swDropped{0};
inline uint32_t g_swSeq = 0;                              // producer only

inline void SetPause(bool on) { g_pauseReq.store(on, std::memory_order_relaxed); }
inline bool PauseRequested() { return g_pauseReq.load(std::memory_order_relaxed); }

// Producer thread only, at a safe point (not inside a Section: g_bypass == 0). Applies the request:
//   active and paused requested  -> End() (drain, close);
//   closed and not requested     -> Begin() when allowBegin (the caller's readiness: NGX hooked, ...).
// Returns true when the window changed state (a record is queued for the log).
inline bool TrySwitch(bool allowBegin, uint64_t frame) {
  if (!g_installed.load() || g_killed.load() || g_killReq.load()) return false;
  if (g_bypass > 0) return false;
  const bool want = g_pauseReq.load(std::memory_order_relaxed);
  const bool act = g_active.load(std::memory_order_acquire);
  bool open;
  if (act && want) { End(); open = false; }
  else if (!act && !want && allowBegin) { Begin(); if (!g_active.load()) return false; open = true; }
  else return false;
  const uint32_t h = g_swHead.load(std::memory_order_relaxed);
  if (h - g_swTail.load(std::memory_order_acquire) >= kSwitchRing) { g_swDropped.fetch_add(1, std::memory_order_relaxed); return true; }
  SwitchRec& r = g_swRing[h % kSwitchRing];
  r.qpc = Qpc(); r.frame = frame; r.seq = ++g_swSeq; r.open = open ? 1u : 0u;
  g_swHead.store(h + 1, std::memory_order_release);
  return true;
}
// The logging thread: the next queued record, if any.
inline bool PopSwitch(SwitchRec* out) {
  const uint32_t t = g_swTail.load(std::memory_order_relaxed);
  if (t == g_swHead.load(std::memory_order_acquire)) return false;
  *out = g_swRing[t % kSwitchRing];
  g_swTail.store(t + 1, std::memory_order_release);
  return true;
}

// ---------------------------------------------------------------------------------------------------------------
// lock probe ([D3D] MtLockBench, default 0; measure only). What it measures: the cost of one acquire + release of the
// context's own lock (ID3D11Multithread::Enter / Leave through d3d11's ORIGINAL table entries, i.e. what every
// protected call pays once), taken by the render thread at its frame boundary, with the window closed (no worker
// replaying, so the lock is free except for a foreign thread's use). Per probe: kProbeCold single pairs timed one by one
// (rdtscp, the render thread's caches as DCS left them: the median is the "cold" figure) and kProbeHot pairs back to
// back (one timed run: the "hot" mean). It does not switch d3d11's protection and makes no context call. Risk: the
// render thread holds the lock for a few ns kProbeCold + kProbeHot times per probed frame (a foreign thread inside the
// context makes that probe's samples slower, which the max shows); no state of the context is touched.
constexpr int kProbeCold = 16, kProbeHot = 1024, kProbeEvery = 8, kProbeRing = 256;
inline std::atomic<bool> g_mtBench{false};
inline std::atomic<uint32_t> g_probeMedian[kProbeRing] = {};   // cycles of one cold pair, median of a probe
inline std::atomic<uint32_t> g_probeMax[kProbeRing] = {};      // the slowest single pair of that probe
inline std::atomic<uint32_t> g_probeHot[kProbeRing] = {};      // cycles per pair over the hot run
inline std::atomic<uint32_t> g_probeN{0};
inline std::atomic<uint32_t> g_probeBase{0};                    // cycles of an empty rdtscp pair (the reader subtracts it)

// Producer thread, window closed, outside a Section.
inline void MtProbe() {
  if (!g_mtObj || !g_mtOrigVt || g_active.load(std::memory_order_acquire) || g_bypass > 0) return;
  const auto enter = reinterpret_cast<MtVoid>(g_mtOrigVt[3]);
  const auto leave = reinterpret_cast<MtVoid>(g_mtOrigVt[4]);
  unsigned aux;
  uint32_t s[kProbeCold];
  uint64_t base = ~0ull;
  for (int i = 0; i < 8; ++i) { const uint64_t a = __rdtscp(&aux); const uint64_t b = __rdtscp(&aux); if (b - a < base) base = b - a; }
  for (int i = 0; i < kProbeCold; ++i) {
    const uint64_t a = __rdtscp(&aux);
    enter(g_mtObj); leave(g_mtObj);
    const uint64_t b = __rdtscp(&aux);
    s[i] = static_cast<uint32_t>(b - a);
  }
  const uint64_t h0 = __rdtscp(&aux);
  for (int i = 0; i < kProbeHot; ++i) { enter(g_mtObj); leave(g_mtObj); }
  const uint64_t h1 = __rdtscp(&aux);
  for (int i = 1; i < kProbeCold; ++i) { const uint32_t v = s[i]; int j = i - 1; while (j >= 0 && s[j] > v) { s[j + 1] = s[j]; --j; } s[j + 1] = v; }
  const uint32_t n = g_probeN.load(std::memory_order_relaxed);
  g_probeBase.store(static_cast<uint32_t>(base), std::memory_order_relaxed);
  g_probeMedian[n % kProbeRing].store(s[kProbeCold / 2], std::memory_order_relaxed);
  g_probeMax[n % kProbeRing].store(s[kProbeCold - 1], std::memory_order_relaxed);
  g_probeHot[n % kProbeRing].store(static_cast<uint32_t>((h1 - h0) / kProbeHot), std::memory_order_relaxed);
  g_probeN.store(n + 1, std::memory_order_release);
}

// ---------------------------------------------------------------------------------------------------------------
// d3d11's shared Release: found from a private device's objects of every class the ring names; detoured by the
// caller's detour routine (the payload's dlssv::InstallDetour; the tests' own). Fills g_relTarget / g_addOrig and
// says whether every class shares the one Release (anything else: false, never installed).
inline bool FindRelease(ID3D11Device* dev, const char** why) {
  auto fail = [&](const char* w) { if (why) *why = w; return false; };
  if (!dev) return fail("no device");
  IUnknown* objs[16] = {};
  int n = 0;
  D3D11_BUFFER_DESC bd{256, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, 0, 0};
  ID3D11Buffer* b = nullptr; dev->CreateBuffer(&bd, nullptr, &b); objs[n++] = b;
  D3D11_TEXTURE2D_DESC td{16, 16, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT,
                          D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS, 0, 0};
  ID3D11Texture2D* t = nullptr; dev->CreateTexture2D(&td, nullptr, &t); objs[n++] = t;
  D3D11_TEXTURE2D_DESC dd{16, 16, 1, 1, DXGI_FORMAT_D24_UNORM_S8_UINT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0, 0};
  ID3D11Texture2D* dt = nullptr; dev->CreateTexture2D(&dd, nullptr, &dt); objs[n++] = dt;
  ID3D11ShaderResourceView* srv = nullptr; if (t) dev->CreateShaderResourceView(t, nullptr, &srv); objs[n++] = srv;
  ID3D11RenderTargetView* rtv = nullptr; if (t) dev->CreateRenderTargetView(t, nullptr, &rtv); objs[n++] = rtv;
  ID3D11UnorderedAccessView* uav = nullptr; if (t) dev->CreateUnorderedAccessView(t, nullptr, &uav); objs[n++] = uav;
  ID3D11DepthStencilView* dsv = nullptr; if (dt) dev->CreateDepthStencilView(dt, nullptr, &dsv); objs[n++] = dsv;
  D3D11_SAMPLER_DESC sd{}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxLOD = 1;
  ID3D11SamplerState* ss = nullptr; dev->CreateSamplerState(&sd, &ss); objs[n++] = ss;
  D3D11_RASTERIZER_DESC rd{}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE;
  ID3D11RasterizerState* rs = nullptr; dev->CreateRasterizerState(&rd, &rs); objs[n++] = rs;
  D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0}; ID3D11Query* q = nullptr; dev->CreateQuery(&qd, &q); objs[n++] = q;
  ID3D11DeviceContext* dc = nullptr; ID3D11CommandList* cl = nullptr;
  if (SUCCEEDED(dev->CreateDeferredContext(0, &dc)) && dc) { dc->FinishCommandList(FALSE, &cl); dc->Release(); }
  objs[n++] = cl;
  bool ok = true;
  void* rel = nullptr; void* add = nullptr;
  for (int i = 0; i < n; ++i) {
    if (!objs[i]) { ok = false; continue; }
    void** vt = *reinterpret_cast<void***>(objs[i]);
    if (!rel) { rel = vt[2]; add = vt[1]; }
    if (vt[2] != rel || vt[1] != add) ok = false;
  }
  for (int i = 0; i < n; ++i) if (objs[i]) objs[i]->Release();
  if (!ok || !rel) return fail("d3d11's objects do not share one AddRef / Release");
  g_relTarget = rel;
  g_addOrig = reinterpret_cast<RefFn>(add);
  return true;
}

// ---------------------------------------------------------------------------------------------------------------
// statistics snapshot (any thread)
struct Snap {
  uint64_t recorded, replayed, waits[kWaitReasons], waitTicks[kWaitReasons], getterHits, resyncs, hazardExact,
      hazardUnknown, deferred, deferredDone, foreignDeferred, workerFallback, frames, kills;
  uint64_t producerCycles, workerCycles;
  uint64_t wakes, resyncGroup[kGroupN], inBlind, inTainted, inOverlap, mapKind[kMapKinds];   // r10
};
inline DWORD g_producerTidForCycles = 0;
inline HANDLE g_producerHandle = nullptr;
inline Snap TakeSnap() {
  Snap s{};
  s.recorded = g_stats.recorded.load(); s.replayed = g_stats.replayed.load();
  for (int i = 0; i < kWaitReasons; ++i) { s.waits[i] = g_stats.waits[i].load(); s.waitTicks[i] = g_stats.waitTicks[i].load(); }
  s.getterHits = g_stats.getterHits.load(); s.resyncs = g_stats.resyncs.load();
  s.hazardExact = g_stats.hazardExact.load(); s.hazardUnknown = g_stats.hazardUnknown.load();
  s.deferred = g_stats.deferred.load(); s.deferredDone = g_stats.deferredDone.load(); s.foreignDeferred = g_stats.foreignDeferred.load();
  s.workerFallback = g_stats.workerFallback.load(); s.frames = g_stats.frames.load(); s.kills = g_stats.kills.load();
  s.wakes = g_stats.wakes.load();
  for (int i = 0; i < kGroupN; ++i) s.resyncGroup[i] = g_stats.resyncGroup[i].load();
  s.inBlind = g_stats.inBlind.load(); s.inTainted = g_stats.inTainted.load(); s.inOverlap = g_stats.inOverlap.load();
  for (int i = 0; i < kMapKinds; ++i) s.mapKind[i] = g_stats.mapKind[i].load();
  const DWORD pt = g_producer.load();
  if (pt && pt != g_producerTidForCycles) {
    if (g_producerHandle) CloseHandle(g_producerHandle);
    g_producerHandle = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, pt);
    g_producerTidForCycles = pt;
  }
  ULONG64 c = 0;
  if (g_producerHandle && QueryThreadCycleTime(g_producerHandle, &c)) s.producerCycles = c;
  c = 0;
  if (g_worker && QueryThreadCycleTime(g_worker, &c)) s.workerCycles = c;
  return s;
}

}  // namespace d3dsub
