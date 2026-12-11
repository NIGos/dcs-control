// Biased context lock (b.1 step 2; design and bench only: NOT wired into the payload, no ini key, off everywhere).
// Plan: artifacts/audit-2026-12-09/fable-strategy/cpu.md b.1; reopen PLAN.md section 3.4. Gate: step 1's read-out
// (tools/ctxlock_readout.py) says STEP 2 and CtxLockTests --bench passes (see the end of this comment).
//
// Idea. Under FG d3d11's multithread protection is on (OFXR), so every one of DCS's 300-430k context calls per frame
// takes and drops d3d11's critical section on the render thread, although under DCS another thread almost never wants
// it (ctx_lock_wait.h: OFXR, Quad Views, the runtime and Cheeky's D3D11 work all run on the render thread). The lock
// below keeps the same mutual exclusion - one thread inside the context at a time, call by call - but makes the
// owner's (the render thread's) side two plain stores and one plain load, and moves the whole price of an exclusion
// onto the rare other thread.
//
// Protocol (asymmetric Dekker; the heavy fence is FlushProcessWriteBuffers, the same pairing as Windows' own
// asymmetric fences and Linux membarrier):
//   owner  enter: inside = 1; compiler barrier; if (request) { inside = 0; wait until !request; retry }
//          leave: inside = 0 (release store)
//   other  enter: take g_others (SRW: one other thread at a time); request = 1; FlushProcessWriteBuffers();
//                 wait until inside == 0
//          leave: request = 0 (release store); release g_others
// Exclusion proof (x86-64 TSO). Suppose both are inside. The other thread read inside == 0 after its
// FlushProcessWriteBuffers returned; the owner read request == 0 after its store inside = 1.
//   - FlushProcessWriteBuffers makes the caller's earlier store (request = 1) globally visible before it interrupts
//     every processor running a thread of the process, and the interrupt drains that processor's store buffer.
//   - If the owner's store inside = 1 precedes the interrupt in its program order, it is visible once the flush
//     returns, so the other thread reads inside == 1: contradiction.
//   - Otherwise the owner's load of request follows the interrupt in program order, hence follows the global
//     visibility of request = 1: it reads 1: contradiction.
//   The owner's call cannot start before its load of request (x86 keeps loads in order with older loads and stores
//   in order with older stores; the call is opaque to the compiler), and the other thread's leave is a release store
//   the owner's wait reads with acquire: everything the other thread did inside happens before the owner's next call.
// Recursion: the owner nests by depth (ID3D11Multithread::Enter on the render thread holding across several calls:
// OFXR's overlay, Cheeky's ContextLock); another thread nests by its own depth (thread_local).
// Fairness: an up request wins the owner's next call (the owner yields at a call boundary, as with d3d11's section);
// the owner never starves another thread. Another thread waits at most for the call the owner is inside.
//
// Exactness. The render thread issues the same calls, with the same arguments, in the same order, on the same thread;
// another thread's calls land between two of the owner's calls, exactly where d3d11's per-call critical section lets
// them land. No call is moved, merged, skipped or added; no state is cached. The set of possible interleavings is the
// same as with d3d11's protection, so every image DCS can produce with the lock it can produce with this one.
//
// Integration (when step 1 opens step 2; this is the build plan, nothing of it exists yet):
//   1. The private context table of d3d11_submit.h (Install, window closed, no worker) carries every call. Each
//      recorder's direct path and each pass / drain thunk gets "owner enter; call; owner leave" on the owner thread
//      and "other enter; call; other leave" on any other thread. Thunks that jump today must call instead (a
//      call-and-return thunk variant: the arguments stay where they are, the return address is ours).
//   2. ID3D11Multithread on the context (d3d11_submit.h MtEnter / MtLeave): Enter / Leave map to this lock (owner
//      depth, or the other side). SetMultithreadProtected keeps answering the application's value (MtSetProt /
//      MtGetProt already do); d3d11's own protection is set OFF through the original entry while installed.
//   3. Every path that reaches d3d11's entries without the table must hold the lock: the split filter forwards to
//      d3d11's own entries (split_filter.h), the payload features that take a private-table stub as "d3d11's entry"
//      already go through it; DXGI Present / ResizeBuffers (inside DXGI, on the render thread: owner enter around them,
//      d3d11_submit_wire.h H_Present already wraps them); D3D11On12 / OFXR's interop calls on the render thread go
//      through the table.
//   4. Debug check before any flight: keep d3d11's protection ON and the lock installed; ctx_lock_wait.h's import
//      hooks count the render thread's acquisitions of d3d11's section made while the owner depth is 0 (a path that
//      bypasses the lock). Must be 0 over a whole mission. Same for any other thread with its depth 0.
//   5. Kill (key 0, engine kill switch, a foreign entry in the table, any doubt): from the worker, take the other
//      side (the owner is then outside), switch d3d11's protection ON through the original entry, mark the lock
//      passive (enter / leave become no-ops), release. Order: protection on before ours goes away, at a point where
//      both hold. Never the other way round.
//   6. Not by default: a live A/B key, flown as in reopen PLAN 3.3 (16 x 40 s ABBA, FG 3X held, headroom endpoint).
//
// Bench gate (PLAN 3.4; CtxLockTests --bench, the third mode of the old ring2 bench): direct with protection on,
// direct with protection off, and this lock (protection off) with another thread entering at 90-270 Hz. PASS: the
// lock within 1.5 ns per call of "protection off", the scenes byte-identical, the debug counter at 0.
#pragma once
#include <windows.h>
#include <intrin.h>
#include <atomic>
#include <cstdint>

namespace blk {

alignas(64) inline std::atomic<uint32_t> g_inside{0};    // the owner's depth (written by the owner only)
alignas(64) inline std::atomic<uint32_t> g_request{0};   // an other thread is entering or inside
alignas(64) inline std::atomic<DWORD> g_owner{0};        // the owner thread (the render thread)
inline SRWLOCK g_others = SRWLOCK_INIT;                  // one other thread at a time
inline thread_local uint32_t t_otherDepth = 0;
// debug (tests, the bench, the flight's debug build): an exclusion seen broken, counted by either side
inline std::atomic<uint64_t> g_violations{0};
inline std::atomic<uint32_t> g_otherInside{0};   // an other thread is past its wait
inline std::atomic<uint64_t> g_otherSeq{0};      // other threads' entries past the wait
inline uint64_t g_ownerSeq0 = 0;                 // the owner's: g_otherSeq when it committed
inline bool g_debug = false;
// statistics: owner yields (it found a request up) and the other side's waits for the owner to leave
inline std::atomic<uint64_t> g_ownerYields{0}, g_otherEnters{0}, g_otherSpins{0};

inline DWORD Tid() { return static_cast<DWORD>(__readgsdword(0x48)); }
inline void SetOwner(DWORD t) { g_owner.store(t, std::memory_order_release); }
inline bool IsOwner() { return Tid() == g_owner.load(std::memory_order_relaxed); }

// Owner (the render thread), around each context call.
inline void OwnerEnter() {
  const uint32_t d = g_inside.load(std::memory_order_relaxed);
  if (d) { g_inside.store(d + 1, std::memory_order_relaxed); return; }   // nested: already inside
  for (;;) {
    g_inside.store(1, std::memory_order_relaxed);
    std::atomic_signal_fence(std::memory_order_seq_cst);   // compiler only: the CPU side is the other's flush
    if (!g_request.load(std::memory_order_relaxed)) break;
    g_inside.store(0, std::memory_order_release);
    g_ownerYields.store(g_ownerYields.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    for (uint32_t spin = 0; g_request.load(std::memory_order_acquire); ++spin) {
      if (spin < 4096) _mm_pause(); else SwitchToThread();
    }
  }
  if (g_debug) {   // an other thread still inside when the owner committed
    if (g_otherInside.load(std::memory_order_relaxed)) g_violations.fetch_add(1, std::memory_order_relaxed);
    g_ownerSeq0 = g_otherSeq.load(std::memory_order_relaxed);
  }
}
inline void OwnerLeave() {
  const uint32_t d = g_inside.load(std::memory_order_relaxed);
  // an other thread that got in while the owner was inside (read before inside = 0: x86 keeps a load before a later
  // store, and an other thread counts itself only after it read inside == 0)
  if (g_debug && d == 1 && g_otherSeq.load(std::memory_order_relaxed) != g_ownerSeq0)
    g_violations.fetch_add(1, std::memory_order_relaxed);
  g_inside.store(d ? d - 1 : 0, std::memory_order_release);
}

// Any other thread, around its context calls (or ID3D11Multithread::Enter / Leave).
inline void OtherEnter() {
  if (t_otherDepth++) return;
  AcquireSRWLockExclusive(&g_others);
  g_request.store(1, std::memory_order_relaxed);
  FlushProcessWriteBuffers();
  uint64_t spins = 0;
  for (uint32_t spin = 0; g_inside.load(std::memory_order_acquire); ++spin, ++spins) {
    if (spin < 4096) _mm_pause(); else SwitchToThread();
  }
  g_otherEnters.fetch_add(1, std::memory_order_relaxed);
  if (spins) g_otherSpins.fetch_add(spins, std::memory_order_relaxed);
  if (g_debug) {   // (the owner checks: its back-off stores inside = 1 for a moment, so this side cannot)
    g_otherInside.store(1, std::memory_order_relaxed);
    g_otherSeq.fetch_add(1, std::memory_order_relaxed);
  }
}
inline void OtherLeave() {
  if (!t_otherDepth || --t_otherDepth) return;
  if (g_debug) g_otherInside.store(0, std::memory_order_relaxed);
  g_request.store(0, std::memory_order_release);
  ReleaseSRWLockExclusive(&g_others);
}

// Either side, by thread.
inline void Enter() { if (IsOwner()) OwnerEnter(); else OtherEnter(); }
inline void Leave() { if (IsOwner()) OwnerLeave(); else OtherLeave(); }
struct Guard {
  Guard() { Enter(); }
  ~Guard() { Leave(); }
};

inline void ResetStats() {
  g_violations.store(0); g_otherSeq.store(0); g_ownerYields.store(0); g_otherEnters.store(0); g_otherSpins.store(0);
}

}  // namespace blk
