// [D3D] CtxLockWait (default 0 = nothing installed; measure only, read at start, dev ini): how long DCS's render thread
// pays for d3d11's context lock inside the frame, and who held it when it waited. Step 1 of the biased context lock
// (b.1, docs/MEASUREMENTS.md#biased-context-lock-b-1; design: biased_lock.h). Read-out and its pre-registered verdict:
// tools/ctxlock_readout.py.
//
// Why a new probe: [D3D] MtLockBench (d3d11_submit.h MtProbe) times Enter+Leave pairs at the frame boundary only, needs
// the submit proxy (which refuses the split filter, ~0.3 ms of regime change) and cannot see a wait inside the frame.
//
// LIVE 2026-12-12 (rounds 20261212-1826 and -1941, FG on, OFXR generating: 67 k synthesis pairs): protection stayed
// OFF on DCS's context for the whole flight (ID3D11Multithread::GetMultithreadProtected at every retry) and no
// thread took the lock more than ~5 k/s, so no render thread was elected. Why: a D3D11 application runs through OFXR's
// D3D11 bridge (external/ofxr-djules75 src/layer/openxr_layer.cpp: "d3d11_device stays null: no interop, no
// runtime-entry gate"); SetMultithreadProtected(TRUE) is only in the D3D11-D3D12 interop, which DCS never uses. The
// trace below assumed the interop. With protection off d3d11 takes no context lock around DCS's calls: b.1 has no
// cost to remove in the shipped regime (closed, docs/PARKED.md). The probe still works where protection is on
// (Cheeky eye calibration, this payload's submit proxy).
// Where the render thread can wait on d3d11's lock (2026-12-11 trace; the lock exists only while multithread
// protection is on, which this trace took to be the case with OFXR's frame generation; see above: it is not):
//   - OFXR turns protection on for the life of DCS's device (external/ofxr-djules75 src/d3d11/d3d11_d3d12_interop.cpp,
//     D3D11 interop init: "Enable it for the life of the device"), because its presenter thread could submit through
//     the application's context. For DCS the presenter is forbidden (src/layer/openxr_layer.cpp presenter_forbidden:
//     a D3D11 session with a split frame loop; the NVIDIA driver faulted with it), so OFXR's xrEndFrame, its bridge
//     copies (src/d3d11/d3d11_bridge.cpp Flush1, d3d11_d3d12_interop.cpp Flush1 x2), its GPU timer Flushes
//     (src/d3d11/frame_gpu_timer.cpp) and the FPS overlay's Enter / UpdateSubresource / Signal / Flush / Leave
//     (src/layer/openxr_fps_overlay.cpp, "never from the asynchronous presenter") all run on DCS's render thread. The
//     RuntimeEntry gate around runtime calls is a std::mutex, not the d3d11 lock. OFXR threads that may touch the
//     device off the render thread: the lazy second synthetic slot (patch 0034: a runtime swapchain created on its own
//     thread; device-level work inside the runtime, at slot creation only) and the async arm worker (D3D12 only:
//     "no queue sees work from it").
//   - Cheeky: the transport worker (patches/cheeky/dcs_transport_worker.inc, off by default since 0dcbe0ee) runs NGX
//     and D3D12 work; "the render thread keeps the D3D11 fence signal, wait and composite", and the Flush it needs is
//     served on the render thread (dcs_worker_serve_flush). Eye calibration (external/cheeky src/eye_calibration.cpp
//     ContextLock / SetMultithreadProtected) takes the lock off the render thread only while calibrating.
//   - Quad Views: composition inside xrEndFrame on the render thread (SwapDeviceContextState pair, openxr-api-layer/
//     layer.cpp); no thread of its own touches the context.
//   - This payload: d3d11_submit.h Install turns protection on and wraps ID3D11Multithread Enter / Leave; the split
//     filter forwards to d3d11's own entries (split_filter.h header). Its hooks run on the threads DCS calls from.
//   - The OpenXR runtime (Pimax / SteamVR): inside xrEndFrame and the swapchain calls, on the render thread.
//   - DCS itself: stock DCS runs unprotected, so any other DCS thread that uses the device (resource creation and final
//     releases from loading threads) may take d3d11's lock only once protection is on. Not traced statically: this
//     probe attributes it.
//   So under FG the context lock's cost on the render thread has two parts: (1) every protected call takes and drops
//   the lock even when nobody else wants it (cpu.md a.1: 13.4 vs 4.3 ns per call in the bench), and (2) real waits
//   when another thread holds it. This probe measures both, in the frame, on DCS's own calls.
//
// How (read-only for DCS: no ED code, no context table): d3d11.dll's import slots of EnterCriticalSection,
// TryEnterCriticalSection, LeaveCriticalSection and AcquireSRWLockExclusive / Shared are pointed at the hooks below
// (the loader's slot API, HookSlot). d3d11's protection lock is found at install by calling ID3D11Multithread::Enter
// on the worker thread and taking the one critical section d3d11 enters there (checked: owned by the caller until
// Leave). For about a second the hooks count which thread takes that lock most: that is the render thread (logged with
// the count of the runner-up). Then, on the render thread only:
//   - EnterCriticalSection(the context lock) becomes TryEnterCriticalSection, and only when that fails the original
//     EnterCriticalSection (with d3d11's spin) timed by rdtscp; the owner at that moment (the section's OwningThread)
//     gets the wait. Same lock, same owner rules, same recursion: the call sequence and the mutual exclusion d3d11 gives
//     are unchanged. Other critical sections and SRW locks d3d11 takes on the render thread: the same, summed apart.
//   - Every acquisition is counted (one plain store); one in 1024 is timed (acquire + release, rdtscp), so the lock's
//     own uncontended cost per call is known in the frame, as DCS leaves the caches.
// On other threads: an acquisition of the context lock records the thread (64-entry table) and, every 4096th time,
// before it takes the lock, the first three non-system modules on its stack (who called d3d11); the time each thread
// holds the lock (outermost Enter to Leave) is summed per thread. One "ctx lock:" line per period (CtxLockWaitLogSec),
// one "ctx lock: owner" line per thread that held or caused a wait.
// Overhead with the key on: one compare per lock call d3d11 makes, the TryEnter in place of the Enter (one locked op
// either way), rdtscp pairs on 1/1024 acquisitions and on contended entries only. With the key at 0 nothing is
// installed. Kill: the engine kill switch or payload stop restores every slot (a thread inside a hook finishes there).
#pragma once
#include <windows.h>
#include <d3d11_4.h>
#include <intrin.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "sigscan.h"

namespace ctxlock {

using CsFn = void(WINAPI*)(LPCRITICAL_SECTION);
using TryCsFn = BOOL(WINAPI*)(LPCRITICAL_SECTION);
using SrwFn = void(WINAPI*)(PSRWLOCK);
using HookFn = bool (*)(void** slot, void* hook, void** original);   // the payload's HookSlot (chain-aware)
using UnhookFn = void (*)(void** slot, void* original);              // the payload's UnhookSlot
using EmitFn = void (*)(const char* line);

enum Phase : int { kOff = 0, kDiscover = 1, kBoot = 2, kMeasure = 3 };
enum Hk : int { hEnter, hTry, hLeave, hSrwX, hSrwS, kHooks };
inline const char* const kImportName[kHooks] = {"EnterCriticalSection", "TryEnterCriticalSection",
                                                "LeaveCriticalSection", "AcquireSRWLockExclusive",
                                                "AcquireSRWLockShared"};
inline const char* const kImportDll[] = {"api-ms-win-core-synch-l1-1-0.dll", "api-ms-win-core-synch-l1-2-0.dll",
                                         "api-ms-win-core-synch-l1-2-1.dll", "kernel32.dll"};
constexpr uint64_t kSampleMask = 1023;   // one acquisition in 1024 timed
constexpr uint32_t kStackEvery = 4096;   // a foreign thread's callers sampled every 4096th acquisition
constexpr int kTids = 64;                // threads tracked (a power of two)
constexpr int kPairRing = 1024;
constexpr uint64_t kBootMs = 1000;       // render-thread election window
constexpr uint64_t kBootMinPerSec = 20000;   // acquisitions per second the render thread must show (DCS: ~10^7 / s)
constexpr uint64_t kBootRetryMs = 10000;
constexpr int kLock = 0, kOther = 1;     // waits: the context lock / any other d3d11 critical section

// ---------------------------------------------------------------------------------------------------------------
// state
inline DWORD Tid() { return static_cast<DWORD>(__readgsdword(0x48)); }
template <class T> inline void Add1(std::atomic<T>& a, T n = 1) { a.store(a.load(std::memory_order_relaxed) + n, std::memory_order_relaxed); }

struct alignas(64) TidEnt {
  std::atomic<DWORD> tid{0};
  std::atomic<void*> mod[3]{};                 // callers' modules (innermost first), sampled by the thread itself
  std::atomic<uint64_t> boot{0};               // acquisitions during the election (locked add: many writers)
  std::atomic<uint64_t> holds{0}, holdCyc{0};  // outermost holds of the context lock (the thread itself)
  std::atomic<uint64_t> rtWaits[2]{}, rtWaitCyc[2]{};   // the render thread's waits while this thread owned (RT only)
};
inline TidEnt g_ent[kTids];
inline std::atomic<uint64_t> g_tableFull{0};

inline std::atomic<int> g_phase{kOff};
alignas(64) inline std::atomic<DWORD> g_rt{0};                 // the render thread (0 until elected)
alignas(64) inline std::atomic<LPCRITICAL_SECTION> g_lock{nullptr};   // d3d11's context lock
inline DWORD g_discTid = 0;
inline std::atomic<LPCRITICAL_SECTION> g_found{nullptr};
inline std::atomic<int> g_foundDistinct{0};

inline void** g_slot[kHooks] = {};
inline void* g_orig[kHooks] = {};
inline UnhookFn g_unhook = nullptr;
inline HMODULE g_sys[16] = {};
inline int g_sysN = 0;
inline uint64_t g_base = 0;                    // cycles of an empty rdtscp pair (subtracted by the line)

// render thread only (single writer; the line reads them)
alignas(64) inline std::atomic<uint64_t> g_rtAcq{0}, g_rtTryFail{0};
inline std::atomic<uint64_t> g_rtWaits[2]{}, g_rtWaitCyc[2]{}, g_rtWaitMax[2]{}, g_rtNoOwner[2]{};
inline std::atomic<uint64_t> g_srwWaits{0}, g_srwWaitCyc{0};
inline std::atomic<uint32_t> g_pair[kPairRing] = {};
inline std::atomic<uint64_t> g_pairN{0};
inline uint64_t g_sampAcq = 0;
inline bool g_sampPending = false;

inline thread_local TidEnt* t_ent = nullptr;
inline thread_local uint32_t t_acqN = 0;
inline thread_local uint64_t t_holdStart = 0;

inline CsFn Enter0() { return reinterpret_cast<CsFn>(g_orig[hEnter]); }
inline CsFn Leave0() { return reinterpret_cast<CsFn>(g_orig[hLeave]); }

// The entry of thread t (inserted when absent; nullptr when the table is full).
inline TidEnt* Ent(DWORD t) {
  const uint32_t h = (t * 0x9E3779B1u) >> 26;
  for (int i = 0; i < kTids; ++i) {
    TidEnt& e = g_ent[(h + i) & (kTids - 1)];
    DWORD cur = e.tid.load(std::memory_order_acquire);
    if (cur == t) return &e;
    if (cur == 0) {
      if (e.tid.compare_exchange_strong(cur, t, std::memory_order_acq_rel)) return &e;
      if (cur == t) return &e;
    }
  }
  g_tableFull.fetch_add(1, std::memory_order_relaxed);
  return nullptr;
}

inline bool IsSys(HMODULE m) {
  for (int i = 0; i < g_sysN; ++i)
    if (g_sys[i] == m) return true;
  return false;
}
// The first three distinct non-system modules on the calling thread's stack above d3d11 (who called into d3d11): the
// frames of this hook and of d3d11 itself come first and are passed over (g_sys[0] is d3d11.dll), so a caller in this
// payload counts as one and the hook never does.
inline void SampleCallers(TidEnt* e) {
  void* f[32] = {};
  const USHORT n = RtlCaptureStackBackTrace(0, 32, f, nullptr);
  void* got[3] = {};
  int k = 0;
  bool pastD3d = false;
  for (USHORT i = 0; i < n && k < 3; ++i) {
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(f[i]), &m) || !m)
      continue;
    if (g_sysN > 0 && m == g_sys[0]) { pastD3d = true; continue; }
    if (!pastD3d || IsSys(m)) continue;
    bool seen = false;
    for (int j = 0; j < k; ++j) seen |= got[j] == m;
    if (!seen) got[k++] = m;
  }
  for (int j = 0; j < 3; ++j) e->mod[j].store(got[j], std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------------------------------------------
// hooks (every thread that calls d3d11 passes here while installed)
inline void RtContended(LPCRITICAL_SECTION cs, int k) {
  unsigned aux;
  const uint64_t t0 = __rdtscp(&aux);
  const DWORD owner = static_cast<DWORD>(reinterpret_cast<uintptr_t>(*static_cast<HANDLE volatile*>(&cs->OwningThread)));
  Enter0()(cs);   // d3d11's own spin and wait
  const uint64_t w = __rdtscp(&aux) - t0;
  Add1(g_rtWaits[k]);
  Add1(g_rtWaitCyc[k], w);
  if (w > g_rtWaitMax[k].load(std::memory_order_relaxed)) g_rtWaitMax[k].store(w, std::memory_order_relaxed);
  TidEnt* e = owner && owner != Tid() ? Ent(owner) : nullptr;
  if (e) {
    Add1(e->rtWaits[k]);
    Add1(e->rtWaitCyc[k], w);
  } else {
    Add1(g_rtNoOwner[k]);   // released before it could be read (or the table is full)
  }
}

inline void RtEnter(LPCRITICAL_SECTION cs) {
  if (cs != g_lock.load(std::memory_order_relaxed)) {
    if (!TryEnterCriticalSection(cs)) RtContended(cs, kOther);
    return;
  }
  const uint64_t n = g_rtAcq.load(std::memory_order_relaxed) + 1;
  g_rtAcq.store(n, std::memory_order_relaxed);
  if ((n & kSampleMask) == 0 && !g_sampPending) {
    unsigned aux;
    const uint64_t t0 = __rdtscp(&aux);
    const BOOL ok = TryEnterCriticalSection(cs);
    const uint64_t t1 = __rdtscp(&aux);
    if (ok) {
      g_sampAcq = t1 - t0;
      g_sampPending = true;   // H_Leave times the matching release
      return;
    }
    RtContended(cs, kLock);
    return;
  }
  if (!TryEnterCriticalSection(cs)) RtContended(cs, kLock);
}

inline void WINAPI H_Enter(LPCRITICAL_SECTION cs) {
  const DWORD t = Tid();
  if (t == g_rt.load(std::memory_order_relaxed)) { RtEnter(cs); return; }
  const int ph = g_phase.load(std::memory_order_relaxed);
  if (ph == kMeasure && cs == g_lock.load(std::memory_order_relaxed)) {
    if (!t_ent) t_ent = Ent(t);
    // before the lock and only when this thread does not hold it already (nested): never lengthens a hold, and the
    // loader lock GetModuleHandleEx takes is never taken while holding d3d11's
    if (t_ent && (t_acqN++ % kStackEvery) == 0 &&
        static_cast<DWORD>(reinterpret_cast<uintptr_t>(*static_cast<HANDLE volatile*>(&cs->OwningThread))) != t)
      SampleCallers(t_ent);
    Enter0()(cs);
    if (cs->RecursionCount == 1) t_holdStart = __rdtsc();
    return;
  }
  if (ph == kDiscover && t == g_discTid) {
    LPCRITICAL_SECTION prev = g_found.exchange(cs, std::memory_order_relaxed);
    if (prev != cs) g_foundDistinct.fetch_add(1, std::memory_order_relaxed);
  } else if (ph == kBoot && cs == g_lock.load(std::memory_order_relaxed)) {
    if (TidEnt* e = Ent(t)) e->boot.fetch_add(1, std::memory_order_relaxed);
  }
  Enter0()(cs);
}

inline BOOL WINAPI H_Try(LPCRITICAL_SECTION cs) {
  const BOOL ok = reinterpret_cast<TryCsFn>(g_orig[hTry])(cs);
  if (cs == g_lock.load(std::memory_order_relaxed)) {
    const DWORD t = Tid();
    if (t == g_rt.load(std::memory_order_relaxed)) {
      if (ok) Add1(g_rtAcq); else Add1(g_rtTryFail);   // d3d11's own try: a failure is a spin we cannot time
    } else if (ok && g_phase.load(std::memory_order_relaxed) == kMeasure) {
      if (!t_ent) t_ent = Ent(t);
      if (cs->RecursionCount == 1) t_holdStart = __rdtsc();
    } else if (ok && g_phase.load(std::memory_order_relaxed) == kBoot) {
      if (TidEnt* e = Ent(t)) e->boot.fetch_add(1, std::memory_order_relaxed);
    }
  }
  return ok;
}

inline void WINAPI H_Leave(LPCRITICAL_SECTION cs) {
  if (cs == g_lock.load(std::memory_order_relaxed)) {
    const DWORD t = Tid();
    if (t == g_rt.load(std::memory_order_relaxed)) {
      if (g_sampPending) {
        g_sampPending = false;
        unsigned aux;
        const uint64_t t0 = __rdtscp(&aux);
        Leave0()(cs);
        const uint64_t c = g_sampAcq + (__rdtscp(&aux) - t0);
        const uint64_t n = g_pairN.load(std::memory_order_relaxed);
        g_pair[n % kPairRing].store(static_cast<uint32_t>(c > 0xffffffffull ? 0xffffffffull : c), std::memory_order_relaxed);
        g_pairN.store(n + 1, std::memory_order_release);
        return;
      }
    } else if (t_holdStart && cs->RecursionCount == 1) {
      const uint64_t h = __rdtsc() - t_holdStart;
      t_holdStart = 0;
      if (t_ent) { Add1(t_ent->holds); Add1(t_ent->holdCyc, h); }
    }
  }
  Leave0()(cs);
}

inline void WINAPI H_SrwX(PSRWLOCK l) {
  if (Tid() == g_rt.load(std::memory_order_relaxed)) {
    if (TryAcquireSRWLockExclusive(l)) return;
    unsigned aux;
    const uint64_t t0 = __rdtscp(&aux);
    reinterpret_cast<SrwFn>(g_orig[hSrwX])(l);
    Add1(g_srwWaits); Add1(g_srwWaitCyc, __rdtscp(&aux) - t0);
    return;
  }
  reinterpret_cast<SrwFn>(g_orig[hSrwX])(l);
}
inline void WINAPI H_SrwS(PSRWLOCK l) {
  if (Tid() == g_rt.load(std::memory_order_relaxed)) {
    if (TryAcquireSRWLockShared(l)) return;
    unsigned aux;
    const uint64_t t0 = __rdtscp(&aux);
    reinterpret_cast<SrwFn>(g_orig[hSrwS])(l);
    Add1(g_srwWaits); Add1(g_srwWaitCyc, __rdtscp(&aux) - t0);
    return;
  }
  reinterpret_cast<SrwFn>(g_orig[hSrwS])(l);
}

// ---------------------------------------------------------------------------------------------------------------
// test / standalone slot writer (the payload passes its own HookSlot / UnhookSlot)
inline bool RawHook(void** slot, void* hook, void** original) {
  DWORD old;
  if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
  void* prev = InterlockedExchangePointer(slot, hook);
  if (original) *original = prev;
  VirtualProtect(slot, sizeof(void*), old, &old);
  return true;
}
inline void RawUnhook(void** slot, void* original) {
  DWORD old;
  if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) {
    InterlockedExchangePointer(slot, original);
    VirtualProtect(slot, sizeof(void*), old, &old);
  }
}

inline void** FindSlot(HMODULE m, const char* name) {
  for (const char* dll : kImportDll)
    if (const uint32_t rva = sigscan::ImportSlotRva(reinterpret_cast<const uint8_t*>(m), dll, name))
      return reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(m) + rva);
  return nullptr;
}

inline void Uninstall() {
  g_rt.store(0, std::memory_order_relaxed);
  g_phase.store(kOff, std::memory_order_relaxed);
  for (int i = kHooks - 1; i >= 0; --i)
    if (g_slot[i]) { if (g_unhook) g_unhook(g_slot[i], g_orig[i]); g_slot[i] = nullptr; }
  // the originals stay valid: a thread still inside a hook finishes through them
}

inline uint64_t g_bootStartMs = 0, g_lastLogMs = 0, g_lastNoRtMs = 0, g_frames0 = 0;
inline bool g_protectedAtInstall = false;

// Install (any thread but the render thread; the payload's worker). ctx: DCS's immediate context. Refuses (false and
// *why) when d3d11's lock imports are not found or ID3D11Multithread::Enter does not enter exactly one critical section
// through d3d11's import slot (then the probe would be blind: nothing stays hooked).
inline bool Install(ID3D11DeviceContext* ctx, HookFn hook, UnhookFn unhook, uint64_t nowMs, const char** why) {
  auto fail = [&](const char* w) { if (why) *why = w; Uninstall(); return false; };
  if (g_phase.load() != kOff) return fail("already installed");
  if (!ctx || !hook || !unhook) return fail("no context");
  HMODULE d3d = GetModuleHandleW(L"d3d11.dll");
  if (!d3d) return fail("d3d11.dll not loaded");
  void* fns[kHooks] = {reinterpret_cast<void*>(&H_Enter), reinterpret_cast<void*>(&H_Try),
                       reinterpret_cast<void*>(&H_Leave), reinterpret_cast<void*>(&H_SrwX),
                       reinterpret_cast<void*>(&H_SrwS)};
  void** slots[kHooks] = {};
  for (int i = 0; i < kHooks; ++i) slots[i] = FindSlot(d3d, kImportName[i]);
  if (!slots[hEnter] || !slots[hLeave]) return fail("d3d11.dll does not import EnterCriticalSection / LeaveCriticalSection");
  g_sysN = 0;
  for (const wchar_t* n : {L"d3d11.dll", L"ntdll.dll", L"kernelbase.dll", L"kernel32.dll", L"d3d11on12.dll",
                           L"dxgi.dll", L"nvwgf2umx.dll", L"nvwgf2um.dll", L"ucrtbase.dll", L"vcruntime140.dll",
                           L"msvcp140.dll", L"amdxx64.dll", L"igd10iumd64.dll"})
    if (HMODULE m = GetModuleHandleW(n)) g_sys[g_sysN++] = m;
  {
    unsigned aux;
    uint64_t b = ~0ull;
    for (int i = 0; i < 64; ++i) { const uint64_t a = __rdtscp(&aux); const uint64_t c = __rdtscp(&aux); b = (std::min)(b, c - a); }
    g_base = b;
  }
  for (auto& e : g_ent) {
    e.tid.store(0); e.boot.store(0); e.holds.store(0); e.holdCyc.store(0);
    for (auto& m : e.mod) m.store(nullptr);
    for (int k = 0; k < 2; ++k) { e.rtWaits[k].store(0); e.rtWaitCyc[k].store(0); }
  }
  g_found.store(nullptr); g_foundDistinct.store(0); g_lock.store(nullptr); g_rt.store(0);
  g_unhook = unhook;
  g_discTid = Tid();
  g_phase.store(kDiscover);
  // the originals first, then the slots (a hook reached before its original is known would call nothing)
  for (int i = 0; i < kHooks; ++i) g_orig[i] = slots[i] ? *slots[i] : nullptr;
  for (int i = 0; i < kHooks; ++i) {
    if (!slots[i]) continue;
    void* prev = nullptr;
    if (!hook(slots[i], fns[i], &prev)) return fail("an import slot of d3d11.dll could not be written");
    if (prev && prev != g_orig[i]) g_orig[i] = prev;
    g_slot[i] = slots[i];
  }
  ID3D11Multithread* mt = nullptr;
  if (FAILED(ctx->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&mt))) || !mt)
    return fail("no ID3D11Multithread on the context");
  g_protectedAtInstall = mt->GetMultithreadProtected() != FALSE;
  g_found.store(nullptr); g_foundDistinct.store(0);   // only what Enter itself takes
  mt->Enter();
  LPCRITICAL_SECTION cs = g_found.load();
  const bool owned = cs && static_cast<DWORD>(reinterpret_cast<uintptr_t>(cs->OwningThread)) == Tid() && cs->RecursionCount >= 1;
  mt->Leave();
  const bool released = cs && static_cast<DWORD>(reinterpret_cast<uintptr_t>(cs->OwningThread)) != Tid();
  mt->Release();
  if (!cs) return fail("ID3D11Multithread::Enter entered no critical section through d3d11's import slot (the probe would be blind)");
  if (g_foundDistinct.load() != 1) return fail("ID3D11Multithread::Enter entered more than one critical section (the context lock is ambiguous)");
  if (!owned || !released) return fail("the critical section ID3D11Multithread::Enter took is not owned by the caller until Leave");
  g_lock.store(cs);
  g_bootStartMs = nowMs;
  g_lastLogMs = nowMs;
  g_phase.store(kBoot);
  if (why) *why = nullptr;
  return true;
}

// ---------------------------------------------------------------------------------------------------------------
// the worker's tick: the election, then one line per period. frames: the caller's frame counter (perfgov::g_frames).
struct Prev {
  uint64_t acq, tryFail, waits[2], waitCyc[2], noOwner[2], srwWaits, srwCyc, pairN, frames;
  uint64_t eHolds[kTids], eHoldCyc[kTids], eWaits[2][kTids], eWaitCyc[2][kTids];
  DWORD eTid[kTids];
};
inline Prev g_prev{};

inline void ModName(void* m, char* out, size_t n) {
  if (!m) { snprintf(out, n, "-"); return; }
  char full[MAX_PATH] = {};
  if (!GetModuleFileNameA(static_cast<HMODULE>(m), full, MAX_PATH)) { snprintf(out, n, "?"); return; }
  const char* b = strrchr(full, '\\');
  snprintf(out, n, "%s", b ? b + 1 : full);
}
// The module of a thread's start address (fallback when its callers were never sampled).
inline void StartModule(DWORD tid, char* out, size_t n) {
  snprintf(out, n, "-");
  using NtQit = LONG(NTAPI*)(HANDLE, int, PVOID, ULONG, PULONG);
  static NtQit q = reinterpret_cast<NtQit>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread"));
  if (!q) return;
  HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, tid);
  if (!h) return;
  void* start = nullptr;
  if (q(h, 9 /* ThreadQuerySetWin32StartAddress */, &start, static_cast<ULONG>(sizeof(start)), nullptr) >= 0 && start) {
    HMODULE m = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(start), &m))
      ModName(m, out, n);
  }
  CloseHandle(h);
}

inline void Snapshot(Prev& p, uint64_t frames) {
  p.acq = g_rtAcq.load(); p.tryFail = g_rtTryFail.load();
  for (int k = 0; k < 2; ++k) { p.waits[k] = g_rtWaits[k].load(); p.waitCyc[k] = g_rtWaitCyc[k].load(); p.noOwner[k] = g_rtNoOwner[k].load(); }
  p.srwWaits = g_srwWaits.load(); p.srwCyc = g_srwWaitCyc.load(); p.pairN = g_pairN.load(); p.frames = frames;
  for (int i = 0; i < kTids; ++i) {
    p.eTid[i] = g_ent[i].tid.load(); p.eHolds[i] = g_ent[i].holds.load(); p.eHoldCyc[i] = g_ent[i].holdCyc.load();
    for (int k = 0; k < 2; ++k) { p.eWaits[k][i] = g_ent[i].rtWaits[k].load(); p.eWaitCyc[k][i] = g_ent[i].rtWaitCyc[k].load(); }
  }
}

// Protection as d3d11 answers it now (the submit proxy, when installed, answers the application's value).
inline const char* Protection(ID3D11DeviceContext* ctx) {
  ID3D11Multithread* mt = nullptr;
  if (!ctx || FAILED(ctx->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&mt))) || !mt) return "?";
  const BOOL on = mt->GetMultithreadProtected();
  mt->Release();
  return on ? "on" : "off";
}

// Election (kBoot): after kBootMs, the thread with the most acquisitions of the context lock is the render thread if
// it took at least kBootMinPerSec per second; else (protection off: nobody takes it) the window restarts every
// kBootRetryMs. hintTid: a render thread the payload knows (0: none), only compared in the line.
inline void Elect(uint64_t nowMs, uint64_t frames, DWORD hintTid, ID3D11DeviceContext* ctx, EmitFn emit) {
  if (nowMs - g_bootStartMs < kBootMs) return;
  uint64_t best = 0, second = 0;
  DWORD bt = 0;
  for (auto& e : g_ent) {
    const uint64_t v = e.boot.load();
    if (v > best) { second = best; best = v; bt = e.tid.load(); } else if (v > second) second = v;
  }
  const double sec = (nowMs - g_bootStartMs) / 1000.0;
  char line[512];
  if (best < kBootMinPerSec * sec || !bt) {
    if (nowMs - g_lastNoRtMs >= 60000 || !g_lastNoRtMs) {
      g_lastNoRtMs = nowMs;
      snprintf(line, sizeof line,
               "ctx lock: no render thread yet: the busiest thread took d3d11's context lock %.0f times/s (needs %llu; "
               "protection %s: DCS's calls do not take it; OFXR's D3D11 bridge never turns it on); retried every %llu s",
               best / sec, static_cast<unsigned long long>(kBootMinPerSec), Protection(ctx),
               static_cast<unsigned long long>(kBootRetryMs / 1000));
      emit(line);
    }
    if (nowMs - g_bootStartMs >= kBootRetryMs) {
      for (auto& e : g_ent) e.boot.store(0);
      g_bootStartMs = nowMs;
    }
    return;
  }
  for (auto& e : g_ent) { e.holds.store(0); e.holdCyc.store(0); }
  g_rt.store(bt, std::memory_order_release);
  g_phase.store(kMeasure, std::memory_order_release);
  g_lastLogMs = nowMs;
  Snapshot(g_prev, frames);
  snprintf(line, sizeof line,
           "ctx lock: MEASURING: render thread tid %lu (%.0f acquisitions/s of the context lock %p; next thread %.0f/s; "
           "payload's render thread %lu%s); protection %s; lockid=mt; pair timer overhead %llu cycles removed",
           static_cast<unsigned long>(bt), best / sec, static_cast<void*>(g_lock.load()), second / sec,
           static_cast<unsigned long>(hintTid), hintTid == 0 ? " (unknown)" : hintTid == bt ? " (same)" : " (DIFFERENT)",
           Protection(ctx), static_cast<unsigned long long>(g_base));
  emit(line);
}

inline void Tick(uint64_t nowMs, uint64_t frames, int logSec, double tscHz, DWORD hintTid, ID3D11DeviceContext* ctx,
                 EmitFn emit) {
  const int ph = g_phase.load();
  if (ph == kBoot) { Elect(nowMs, frames, hintTid, ctx, emit); return; }
  if (ph != kMeasure || logSec <= 0 || tscHz <= 0) return;
  if (nowMs - g_lastLogMs < static_cast<uint64_t>(logSec) * 1000) return;
  const double span = (nowMs - g_lastLogMs) / 1000.0;
  g_lastLogMs = nowMs;
  static Prev s;   // the worker's only
  Snapshot(s, frames);
  const Prev& p = g_prev;
  const double fr = static_cast<double>(s.frames - p.frames);
  const double c2ms = 1000.0 / tscHz;
  char line[1400];
  if (fr < 1) {
    snprintf(line, sizeof line, "ctx lock: period %.1f s, 0 frames (no world frame: F10 map, loading or paused)", span);
    emit(line);
    g_prev = s;
    return;
  }
  // pair samples of this period (the newest kPairRing at most), minus the empty timer pair x2
  uint32_t v[kPairRing];
  const uint64_t fresh = s.pairN - p.pairN < static_cast<uint64_t>(kPairRing) ? s.pairN - p.pairN : static_cast<uint64_t>(kPairRing);
  for (uint64_t i = 0; i < fresh; ++i) v[i] = g_pair[(s.pairN - 1 - i) % kPairRing].load(std::memory_order_relaxed);
  std::sort(v, v + fresh);
  auto pairNs = [&](size_t idx) {
    const double c = fresh ? static_cast<double>(v[idx]) : 0.0;
    return (c > 2.0 * g_base ? c - 2.0 * g_base : 0.0) * 1e9 / tscHz;
  };
  const double p50 = fresh ? pairNs(fresh / 2) : 0, p90 = fresh ? pairNs((fresh - 1) * 9 / 10) : 0;
  const double maxUs = static_cast<double>(g_rtWaitMax[kLock].exchange(0)) * 1e6 / tscHz;
  g_rtWaitMax[kOther].store(0);
  double holdMs = 0, holdN = 0;
  for (int i = 0; i < kTids; ++i)
    if (s.eTid[i] && s.eTid[i] == p.eTid[i]) { holdMs += (s.eHoldCyc[i] - p.eHoldCyc[i]) * c2ms; holdN += static_cast<double>(s.eHolds[i] - p.eHolds[i]); }
  snprintf(line, sizeof line,
           "ctx lock: period %.1f s, %.0f frames, protection %s, rt tid %lu; context lock: rt acquisitions %.0f/frame, "
           "try fails %.2f/frame, pair %.1f ns (p90 %.1f, %llu samples), rt waits %.4f ms/frame (%.2f/frame, max %.1f us, "
           "owner gone %.2f/frame); other d3d11 critical sections: rt waits %.4f ms/frame (%.2f/frame); d3d11 srw locks: "
           "rt waits %.4f ms/frame (%.2f/frame); foreign holds %.4f ms/frame (%.2f/frame); table full %llu",
           span, fr, Protection(ctx), static_cast<unsigned long>(g_rt.load()), (s.acq - p.acq) / fr,
           (s.tryFail - p.tryFail) / fr, p50, p90, static_cast<unsigned long long>(fresh),
           (s.waitCyc[kLock] - p.waitCyc[kLock]) * c2ms / fr, (s.waits[kLock] - p.waits[kLock]) / fr, maxUs,
           (s.noOwner[kLock] - p.noOwner[kLock]) / fr, (s.waitCyc[kOther] - p.waitCyc[kOther]) * c2ms / fr,
           (s.waits[kOther] - p.waits[kOther]) / fr, (s.srwCyc - p.srwCyc) * c2ms / fr, (s.srwWaits - p.srwWaits) / fr,
           holdMs / fr, holdN / fr, static_cast<unsigned long long>(g_tableFull.load()));
  emit(line);
  int owners = 0;
  for (int i = 0; i < kTids && owners < 12; ++i) {
    if (!s.eTid[i]) continue;
    const bool same = s.eTid[i] == p.eTid[i];
    const uint64_t h = s.eHolds[i] - (same ? p.eHolds[i] : 0), hc = s.eHoldCyc[i] - (same ? p.eHoldCyc[i] : 0);
    uint64_t w[2], wc[2];
    for (int k = 0; k < 2; ++k) { w[k] = s.eWaits[k][i] - (same ? p.eWaits[k][i] : 0); wc[k] = s.eWaitCyc[k][i] - (same ? p.eWaitCyc[k][i] : 0); }
    if (!h && !w[0] && !w[1]) continue;
    ++owners;
    char m0[96], m1[96], m2[96], st[96];
    ModName(g_ent[i].mod[0].load(), m0, sizeof m0);
    ModName(g_ent[i].mod[1].load(), m1, sizeof m1);
    ModName(g_ent[i].mod[2].load(), m2, sizeof m2);
    StartModule(s.eTid[i], st, sizeof st);
    snprintf(line, sizeof line,
             "ctx lock: owner tid %lu mods %s,%s,%s start %s: context lock rt waits %.4f ms/frame %.2f/frame, other "
             "locks %.4f ms/frame %.2f/frame, holds %.4f ms/frame %.2f/frame",
             static_cast<unsigned long>(s.eTid[i]), m0, m1, m2, st, wc[0] * c2ms / fr, w[0] / fr, wc[1] * c2ms / fr,
             w[1] / fr, hc * c2ms / fr, h / fr);
    emit(line);
  }
  g_prev = s;
}

inline bool Installed() { return g_phase.load() != kOff; }
inline bool Measuring() { return g_phase.load() == kMeasure; }

}  // namespace ctxlock
