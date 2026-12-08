// d3d11 submission thread, stage-1 prototype (artifacts/fable-audit-2026-12-07/D3D11-SUBMIT-DESIGN.md).
//
// What it does: DCS's render thread stops executing immediate-context calls itself. The calls it makes inside an
// active window are written into a ring; one worker thread replays them, same calls, same arguments, same order, on
// the same context. Everything the render thread needs a result from (Map, Get*, GetData, Flush, Present-side work,
// any call not in the recorded set) first waits until the worker has replayed everything before it ("drain"), then
// runs directly. So each call still sees exactly the context state it would have seen without the ring.
//
// How it hooks: d3d11 keeps an immediate context's method table inside the context object (vptr -> object + 8) and
// rewrites entries of that in-object table on Flush, ExecuteCommandList, GetData, a waiting Map, ClearState,
// SetMultithreadProtected and SwapDeviceContextState (split_filter.h, early_shaders.h). A hook written into that table
// would be wiped by the worker's own replayed calls while the render thread runs through it. So the context's vptr is
// pointed at a private table instead (Install). d3d11 never rewrites the vptr itself and never calls itself through it
// (checked on this PC's d3d11.dll, hardware and WARP: test/d3d11_submit_test.cpp "vptr"); it keeps toggling its own
// in-object table, which is what the worker and every pass-through call go through, read fresh on each call.
//
// Lifetime: every object a recorded call names is AddRef'd when recorded and Released by the worker after the replay,
// so an object DCS releases while its bind is still queued stays alive until the bind ran. (Stage 2 replaces this with
// deferred final releases: AddRef costs ~5-13 ns per object on the render thread, see the design doc.)
//
// Threads: the producer is the thread that opened the window (Begin). Another thread calling the context while the
// window is open first waits until everything the producer had queued before its call ran, then calls d3d11 directly
// (d3d11's own multithread protection, which OFXR turns on, orders it against the worker).
//
// Safety: no ini key reads it yet (stage 2 wires it: [D3D] SubmitThread, default 0). Kill() latches it off: the
// producer's next call drains and closes the window; every later call goes straight to d3d11. An unknown slot is never
// recorded: it drains and runs directly. Uninstall puts d3d11's vptr back; the private table and thunks stay mapped
// (a call already inside them returns normally).
// Not covered yet (stage 2): payload hooks on top of the private table, OpenXR / NGX drains, deferred releases,
// texture UpdateSubresource (buffers only are recorded; textures drain).
#pragma once
#include <windows.h>
#include <d3d11_4.h>
#include <intrin.h>
#include <atomic>
#include <cstdint>
#include <cstring>

namespace d3dsub {

constexpr int kSlots = 149;   // ID3D11DeviceContext4: 0..148 (Signal 147, Wait 148)

// Slot numbers of the methods this file records or treats specially (d3d11.h declaration order).
enum Slot : int {
  sQI = 0, sAddRef = 1, sRelease = 2, sGetDevice = 3, sGetPD = 4, sSetPD = 5, sSetPDI = 6,
  sVSSetCB = 7, sPSSetSRV = 8, sPSSetShader = 9, sPSSetSamp = 10, sVSSetShader = 11, sDrawIndexed = 12, sDraw = 13,
  sMap = 14, sUnmap = 15, sPSSetCB = 16, sIASetLayout = 17, sIASetVB = 18, sIASetIB = 19, sDrawIdxInst = 20,
  sDrawInst = 21, sGSSetCB = 22, sGSSetShader = 23, sIASetTopo = 24, sVSSetSRV = 25, sVSSetSamp = 26,
  sGSSetSRV = 31, sGSSetSamp = 32, sOMSetRT = 33, sOMSetRTUAV = 34, sOMSetBlend = 35, sOMSetDepth = 36,
  sDrawIdxInstIndirect = 39, sDrawInstIndirect = 40, sDispatch = 41, sDispatchIndirect = 42,
  sRSSetState = 43, sRSSetVP = 44, sRSSetScissor = 45, sCopyRegion = 46, sCopyResource = 47, sUpdateSub = 48,
  sClearRTV = 50, sClearUAVUint = 51, sClearUAVFloat = 52, sClearDSV = 53,
  sHSSetSRV = 59, sHSSetShader = 60, sHSSetSamp = 61, sHSSetCB = 62,
  sDSSetSRV = 63, sDSSetShader = 64, sDSSetSamp = 65, sDSSetCB = 66,
  sCSSetSRV = 67, sCSSetUAV = 68, sCSSetShader = 69, sCSSetSamp = 70, sCSSetCB = 71,
  sGetType = 112, sGetContextFlags = 113,
  sUpdateSub1 = 116, sVSSetCB1 = 119, sHSSetCB1 = 120, sDSSetCB1 = 121, sGSSetCB1 = 122, sPSSetCB1 = 123,
  sCSSetCB1 = 124, sIsAnnotationEnabled = 140,
  sWrap = 0xffff,
};

// ---------------------------------------------------------------------------------------------------------------
// state
// Counters: each has one writer (producer: recorded, drains, ringFullSpins, per-slot; worker: replayed) and is
// bumped with a plain load + store, never a locked add (a locked add per call would cost more than the ring write).
// foreignWaits / unprotectedForeign have many writers and are rare: locked add.
struct Stats {
  std::atomic<uint64_t> recorded{0}, drains{0}, foreignWaits{0}, unprotectedForeign{0}, replayed{0}, ringFullSpins{0};
  std::atomic<uint64_t> perSlotRecorded[kSlots]{};
  std::atomic<uint64_t> perSlotDrained[kSlots]{};
};

inline Stats g_stats;
inline ID3D11DeviceContext1* g_ctx = nullptr;
inline void** volatile g_obj = nullptr;        // d3d11's in-object table (toggled by d3d11; read on every call)
inline void* g_own[kSlots] = {};               // the private table the vptr points at while installed
inline uint8_t* g_thunks = nullptr;            // generic drain / pass thunks (never freed)
inline std::atomic<bool> g_installed{false};
inline std::atomic<bool> g_active{false};      // window open
inline std::atomic<bool> g_killReq{false}, g_killed{false};
inline std::atomic<DWORD> g_producer{0};
inline HANDLE g_worker = nullptr, g_wake = nullptr;
inline std::atomic<bool> g_quit{false};
inline std::atomic<bool> g_sleeping{false};   // the worker is (about to be) blocked on g_wake

constexpr uint64_t kRingBytes = 8ull << 20;
inline uint8_t* g_ring = nullptr;
alignas(64) inline std::atomic<uint64_t> g_head{0};   // published by the producer (byte position, monotonic)
alignas(64) inline std::atomic<uint64_t> g_tail{0};   // published by the worker
alignas(64) inline uint64_t g_wpos = 0;               // producer's private write position
alignas(64) inline std::atomic<uint64_t> g_wposPub{0};  // g_wpos after every record (read only by other threads)
inline uint64_t g_tailSeen = 0;                       // producer's cached tail

inline void Bump(std::atomic<uint64_t>& a) { a.store(a.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }
inline bool g_protected = false;   // d3d11 multithread protection was on at Install (OFXR turns it on)

inline DWORD Tid() { return static_cast<DWORD>(__readgsdword(0x48)); }

template <class F>
inline F Orig(int slot) { return reinterpret_cast<F>(g_obj[slot]); }

struct Hdr { uint16_t slot; uint16_t flags; uint32_t bytes; };   // bytes = whole record, multiple of 16

// ---------------------------------------------------------------------------------------------------------------
// ring (single producer, single consumer)
inline void Publish() {
  g_head.store(g_wpos, std::memory_order_release);
  if (g_sleeping.load(std::memory_order_relaxed)) SetEvent(g_wake);
}

inline void Drain() {   // producer: wait until the worker replayed everything written so far
  Publish();
  if (g_tail.load(std::memory_order_acquire) == g_wpos) return;
  SetEvent(g_wake);
  while (g_tail.load(std::memory_order_acquire) != g_wpos) _mm_pause();
  g_tailSeen = g_wpos;
}

inline void ForeignWait() {   // another thread: wait until everything the producer had written ran
  uint64_t snap = g_wposPub.load(std::memory_order_acquire);
  // make those records visible to the worker (the producer publishes the head every 8th record only); monotonic max,
  // so a producer store of its own, always larger, position never goes backwards
  uint64_t h = g_head.load(std::memory_order_relaxed);
  while (h < snap && !g_head.compare_exchange_weak(h, snap, std::memory_order_release, std::memory_order_relaxed)) {}
  if (g_tail.load(std::memory_order_acquire) < snap) SetEvent(g_wake);
  g_stats.foreignWaits.fetch_add(1, std::memory_order_relaxed);
  // Without d3d11's protection this call may overlap the worker's replay of later records: counted, as racy as two
  // threads on an unprotected context are today (DCS never does it; OFXR, the one known second thread, protects).
  if (!g_protected) g_stats.unprotectedForeign.fetch_add(1, std::memory_order_relaxed);
  while (g_tail.load(std::memory_order_acquire) < snap) _mm_pause();
}

inline uint8_t* Reserve(uint32_t bytes) {   // bytes: multiple of 16, < kRingBytes / 4
  uint64_t phys = g_wpos % kRingBytes;
  uint64_t need = bytes;
  if (phys + bytes > kRingBytes) need += kRingBytes - phys;   // a wrap record fills the end
  if (g_wpos + need - g_tailSeen > kRingBytes) {
    Publish();
    SetEvent(g_wake);
    g_tailSeen = g_tail.load(std::memory_order_acquire);
    while (g_wpos + need - g_tailSeen > kRingBytes) {
      Bump(g_stats.ringFullSpins);
      _mm_pause();
      g_tailSeen = g_tail.load(std::memory_order_acquire);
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

inline void Commit(uint8_t* rec, int slot, uint32_t bytes, uint16_t flags = 0) {
  Hdr* h = reinterpret_cast<Hdr*>(rec);
  h->slot = static_cast<uint16_t>(slot); h->flags = flags; h->bytes = bytes;
  g_wpos += bytes;
  g_wposPub.store(g_wpos, std::memory_order_release);
  // publish every 8th record: a store per record would bounce the head line to the worker's core on every call.
  // Drain publishes the rest; a record left unpublished only waits for the next one or the next drain.
  if ((g_stats.recorded.load(std::memory_order_relaxed) & 7) == 7) Publish();
  Bump(g_stats.recorded);
  Bump(g_stats.perSlotRecorded[slot]);
}

constexpr uint32_t Round16(size_t n) { return static_cast<uint32_t>((n + 15) & ~size_t(15)); }

#ifndef D3DSUB_BENCH_NOREF
inline void Ref(IUnknown* p) { if (p) p->AddRef(); }
inline void Unref(IUnknown* p) { if (p) p->Release(); }
#else   // bench only (what deferred final releases would cost: nothing per call); unsafe for real use
inline void Ref(IUnknown*) {}
inline void Unref(IUnknown*) {}
#endif

// ---------------------------------------------------------------------------------------------------------------
// gate: true = record this call on the producer; false = the caller runs it directly (after any needed wait)
inline bool Gate(int slot) {
  if (!g_active.load(std::memory_order_relaxed)) return false;
  if (Tid() != g_producer.load(std::memory_order_relaxed)) { ForeignWait(); return false; }
  if (g_killReq.load(std::memory_order_relaxed)) {   // latch off: drain, close the window for good
    Drain();
    g_active.store(false, std::memory_order_release);
    g_killed.store(true);
    return false;
  }
  (void)slot;
  return true;
}

// generic slots (thunks): called before forwarding to d3d11's current entry
inline void __stdcall PreCall(int slot) {
  if (!g_active.load(std::memory_order_relaxed)) return;
  if (Tid() != g_producer.load(std::memory_order_relaxed)) { ForeignWait(); return; }
  Bump(g_stats.drains);
  Bump(g_stats.perSlotDrained[slot]);
  Drain();
  if (g_killReq.load(std::memory_order_relaxed)) { g_active.store(false, std::memory_order_release); g_killed.store(true); }
}

// recorded call that must drain instead (arguments the ring does not carry): drain on the producer, then direct
inline void DrainNow(int slot) {
  Bump(g_stats.drains);
  Bump(g_stats.perSlotDrained[slot]);
  Drain();
}

// ---------------------------------------------------------------------------------------------------------------
// recorders. Layout of every record: Hdr (8 bytes), then the fields below, padded to 16.
using C = ID3D11DeviceContext1;

// --- stage arrays (SRV / CB / sampler): start, n, pointers
struct RArr { Hdr h; uint32_t start, n; void* p[1]; };
template <int S, class T>
void STDMETHODCALLTYPE RecArr(C* self, UINT start, UINT n, T* const* pp) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, UINT, T* const*);
  if (!Gate(S) || n > D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT) {
    if (g_active.load(std::memory_order_relaxed) && Tid() == g_producer.load(std::memory_order_relaxed)) DrainNow(S);
    return Orig<F>(S)(self, start, n, pp);
  }
  const uint32_t bytes = Round16(offsetof(RArr, p) + sizeof(void*) * (n ? n : 1));
  RArr* r = reinterpret_cast<RArr*>(Reserve(bytes));
  r->start = start; r->n = n;
  for (UINT i = 0; i < n; ++i) { T* o = pp ? pp[i] : nullptr; r->p[i] = o; Ref(o); }
  Commit(reinterpret_cast<uint8_t*>(r), S, bytes, pp ? 0 : 1);
}

// --- shaders (no class instances: with them the call drains and runs directly)
struct RShader { Hdr h; void* s; };
template <int S, class T>
void STDMETHODCALLTYPE RecShader(C* self, T* s, ID3D11ClassInstance* const* ci, UINT nci) {
  using F = void(STDMETHODCALLTYPE*)(C*, T*, ID3D11ClassInstance* const*, UINT);
  if (!Gate(S) || nci != 0) {
    if (nci != 0 && g_active.load(std::memory_order_relaxed) && Tid() == g_producer.load(std::memory_order_relaxed)) DrainNow(S);
    return Orig<F>(S)(self, s, ci, nci);
  }
  RShader* r = reinterpret_cast<RShader*>(Reserve(Round16(sizeof(RShader))));
  r->s = s; Ref(s);
  Commit(reinterpret_cast<uint8_t*>(r), S, Round16(sizeof(RShader)));
}

// --- constant buffers with offsets (Context1)
struct RCB1 { Hdr h; uint32_t start, n; uint8_t hasFirst, hasNum, hasArr, pad; uint32_t pad2; uint8_t data[8]; };
template <int S>
void STDMETHODCALLTYPE RecCB1(C* self, UINT start, UINT n, ID3D11Buffer* const* pp, const UINT* first, const UINT* num) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11Buffer* const*, const UINT*, const UINT*);
  if (!Gate(S) || n > D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT) {
    if (g_active.load(std::memory_order_relaxed) && Tid() == g_producer.load(std::memory_order_relaxed)) DrainNow(S);
    return Orig<F>(S)(self, start, n, pp, first, num);
  }
  const uint32_t bytes = Round16(offsetof(RCB1, data) + n * (sizeof(void*) + 2 * sizeof(UINT)));
  RCB1* r = reinterpret_cast<RCB1*>(Reserve(bytes));
  r->start = start; r->n = n; r->hasArr = pp != nullptr; r->hasFirst = first != nullptr; r->hasNum = num != nullptr;
  void** P = reinterpret_cast<void**>(r->data);
  UINT* Fi = reinterpret_cast<UINT*>(P + n);
  UINT* Nu = Fi + n;
  for (UINT i = 0; i < n; ++i) {
    ID3D11Buffer* b = pp ? pp[i] : nullptr; P[i] = b; Ref(b);
    Fi[i] = first ? first[i] : 0; Nu[i] = num ? num[i] : 0;
  }
  Commit(reinterpret_cast<uint8_t*>(r), S, bytes);
}

// --- one pointer + up to two scalars (layout, topology, RS state, depth state, index buffer, copies of whole resources)
struct RP { Hdr h; void* a; void* b; uint64_t u0, u1; };
inline RP* NewP(int) { return reinterpret_cast<RP*>(Reserve(Round16(sizeof(RP)))); }

inline void STDMETHODCALLTYPE R_IASetInputLayout(C* self, ID3D11InputLayout* l) {
  if (!Gate(sIASetLayout)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11InputLayout*)>(sIASetLayout)(self, l);
  RP* r = NewP(sIASetLayout); r->a = l; Ref(l); Commit(reinterpret_cast<uint8_t*>(r), sIASetLayout, Round16(sizeof(RP)));
}
inline void STDMETHODCALLTYPE R_IASetTopology(C* self, D3D11_PRIMITIVE_TOPOLOGY t) {
  if (!Gate(sIASetTopo)) return Orig<void(STDMETHODCALLTYPE*)(C*, D3D11_PRIMITIVE_TOPOLOGY)>(sIASetTopo)(self, t);
  RP* r = NewP(sIASetTopo); r->u0 = t; Commit(reinterpret_cast<uint8_t*>(r), sIASetTopo, Round16(sizeof(RP)));
}
inline void STDMETHODCALLTYPE R_IASetIndexBuffer(C* self, ID3D11Buffer* b, DXGI_FORMAT f, UINT off) {
  if (!Gate(sIASetIB)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Buffer*, DXGI_FORMAT, UINT)>(sIASetIB)(self, b, f, off);
  RP* r = NewP(sIASetIB); r->a = b; Ref(b); r->u0 = f; r->u1 = off; Commit(reinterpret_cast<uint8_t*>(r), sIASetIB, Round16(sizeof(RP)));
}
inline void STDMETHODCALLTYPE R_RSSetState(C* self, ID3D11RasterizerState* s) {
  if (!Gate(sRSSetState)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11RasterizerState*)>(sRSSetState)(self, s);
  RP* r = NewP(sRSSetState); r->a = s; Ref(s); Commit(reinterpret_cast<uint8_t*>(r), sRSSetState, Round16(sizeof(RP)));
}
inline void STDMETHODCALLTYPE R_OMSetDepth(C* self, ID3D11DepthStencilState* s, UINT ref) {
  if (!Gate(sOMSetDepth)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11DepthStencilState*, UINT)>(sOMSetDepth)(self, s, ref);
  RP* r = NewP(sOMSetDepth); r->a = s; Ref(s); r->u0 = ref; Commit(reinterpret_cast<uint8_t*>(r), sOMSetDepth, Round16(sizeof(RP)));
}
inline void STDMETHODCALLTYPE R_CopyResource(C* self, ID3D11Resource* d, ID3D11Resource* s) {
  if (!Gate(sCopyResource)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Resource*, ID3D11Resource*)>(sCopyResource)(self, d, s);
  RP* r = NewP(sCopyResource); r->a = d; r->b = s; Ref(d); Ref(s); Commit(reinterpret_cast<uint8_t*>(r), sCopyResource, Round16(sizeof(RP)));
}
inline void STDMETHODCALLTYPE R_DrawIdxIndirect(C* self, ID3D11Buffer* b, UINT off) {
  if (!Gate(sDrawIdxInstIndirect)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Buffer*, UINT)>(sDrawIdxInstIndirect)(self, b, off);
  RP* r = NewP(sDrawIdxInstIndirect); r->a = b; Ref(b); r->u0 = off; Commit(reinterpret_cast<uint8_t*>(r), sDrawIdxInstIndirect, Round16(sizeof(RP)));
}
inline void STDMETHODCALLTYPE R_DrawInstIndirect(C* self, ID3D11Buffer* b, UINT off) {
  if (!Gate(sDrawInstIndirect)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Buffer*, UINT)>(sDrawInstIndirect)(self, b, off);
  RP* r = NewP(sDrawInstIndirect); r->a = b; Ref(b); r->u0 = off; Commit(reinterpret_cast<uint8_t*>(r), sDrawInstIndirect, Round16(sizeof(RP)));
}
inline void STDMETHODCALLTYPE R_DispatchIndirect(C* self, ID3D11Buffer* b, UINT off) {
  if (!Gate(sDispatchIndirect)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Buffer*, UINT)>(sDispatchIndirect)(self, b, off);
  RP* r = NewP(sDispatchIndirect); r->a = b; Ref(b); r->u0 = off; Commit(reinterpret_cast<uint8_t*>(r), sDispatchIndirect, Round16(sizeof(RP)));
}

// --- draws and dispatch: up to five scalars
struct RD { Hdr h; uint32_t v[5]; int32_t base; };
template <int S> inline RD* NewD() { return reinterpret_cast<RD*>(Reserve(Round16(sizeof(RD)))); }
inline void STDMETHODCALLTYPE R_Draw(C* self, UINT n, UINT start) {
  if (!Gate(sDraw)) return Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT)>(sDraw)(self, n, start);
  RD* r = NewD<sDraw>(); r->v[0] = n; r->v[1] = start; Commit(reinterpret_cast<uint8_t*>(r), sDraw, Round16(sizeof(RD)));
}
inline void STDMETHODCALLTYPE R_DrawIndexed(C* self, UINT n, UINT start, INT base) {
  if (!Gate(sDrawIndexed)) return Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, INT)>(sDrawIndexed)(self, n, start, base);
  RD* r = NewD<sDrawIndexed>(); r->v[0] = n; r->v[1] = start; r->base = base; Commit(reinterpret_cast<uint8_t*>(r), sDrawIndexed, Round16(sizeof(RD)));
}
inline void STDMETHODCALLTYPE R_DrawIdxInst(C* self, UINT n, UINT inst, UINT start, INT base, UINT startInst) {
  if (!Gate(sDrawIdxInst)) return Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, UINT, INT, UINT)>(sDrawIdxInst)(self, n, inst, start, base, startInst);
  RD* r = NewD<sDrawIdxInst>(); r->v[0] = n; r->v[1] = inst; r->v[2] = start; r->base = base; r->v[3] = startInst;
  Commit(reinterpret_cast<uint8_t*>(r), sDrawIdxInst, Round16(sizeof(RD)));
}
inline void STDMETHODCALLTYPE R_DrawInst(C* self, UINT n, UINT inst, UINT start, UINT startInst) {
  if (!Gate(sDrawInst)) return Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, UINT, UINT)>(sDrawInst)(self, n, inst, start, startInst);
  RD* r = NewD<sDrawInst>(); r->v[0] = n; r->v[1] = inst; r->v[2] = start; r->v[3] = startInst;
  Commit(reinterpret_cast<uint8_t*>(r), sDrawInst, Round16(sizeof(RD)));
}
inline void STDMETHODCALLTYPE R_Dispatch(C* self, UINT x, UINT y, UINT z) {
  if (!Gate(sDispatch)) return Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, UINT)>(sDispatch)(self, x, y, z);
  RD* r = NewD<sDispatch>(); r->v[0] = x; r->v[1] = y; r->v[2] = z; Commit(reinterpret_cast<uint8_t*>(r), sDispatch, Round16(sizeof(RD)));
}

// --- vertex buffers
struct RVB { Hdr h; uint32_t start, n; uint8_t hasB, hasS, hasO, pad; uint32_t pad2; uint8_t data[8]; };
inline void STDMETHODCALLTYPE R_IASetVB(C* self, UINT start, UINT n, ID3D11Buffer* const* b, const UINT* s, const UINT* o) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11Buffer* const*, const UINT*, const UINT*);
  if (!Gate(sIASetVB) || n > D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT) {
    if (g_active.load(std::memory_order_relaxed) && Tid() == g_producer.load(std::memory_order_relaxed)) DrainNow(sIASetVB);
    return Orig<F>(sIASetVB)(self, start, n, b, s, o);
  }
  const uint32_t bytes = Round16(offsetof(RVB, data) + n * (sizeof(void*) + 2 * sizeof(UINT)));
  RVB* r = reinterpret_cast<RVB*>(Reserve(bytes));
  r->start = start; r->n = n; r->hasB = b != nullptr; r->hasS = s != nullptr; r->hasO = o != nullptr;
  void** P = reinterpret_cast<void**>(r->data); UINT* S = reinterpret_cast<UINT*>(P + n); UINT* O = S + n;
  for (UINT i = 0; i < n; ++i) { ID3D11Buffer* x = b ? b[i] : nullptr; P[i] = x; Ref(x); S[i] = s ? s[i] : 0; O[i] = o ? o[i] : 0; }
  Commit(reinterpret_cast<uint8_t*>(r), sIASetVB, bytes);
}

// --- render targets
struct ROM { Hdr h; uint32_t n; uint32_t hasArr; void* dsv; void* rtv[1]; };
inline void STDMETHODCALLTYPE R_OMSetRT(C* self, UINT n, ID3D11RenderTargetView* const* rt, ID3D11DepthStencilView* ds) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*);
  if (!Gate(sOMSetRT) || n > D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT) {
    if (g_active.load(std::memory_order_relaxed) && Tid() == g_producer.load(std::memory_order_relaxed)) DrainNow(sOMSetRT);
    return Orig<F>(sOMSetRT)(self, n, rt, ds);
  }
  const uint32_t bytes = Round16(offsetof(ROM, rtv) + sizeof(void*) * (n ? n : 1));
  ROM* r = reinterpret_cast<ROM*>(Reserve(bytes));
  r->n = n; r->hasArr = rt != nullptr; r->dsv = ds; Ref(ds);
  for (UINT i = 0; i < n; ++i) { ID3D11RenderTargetView* v = rt ? rt[i] : nullptr; r->rtv[i] = v; Ref(v); }
  Commit(reinterpret_cast<uint8_t*>(r), sOMSetRT, bytes);
}

// --- render targets and UAVs (KEEP sentinels pass through untouched)
struct ROMU { Hdr h; uint32_t nRT, uavStart, nUAV; uint8_t hasRT, hasUAV, hasCounts, pad; void* dsv; uint8_t data[8]; };
inline void STDMETHODCALLTYPE R_OMSetRTUAV(C* self, UINT nRT, ID3D11RenderTargetView* const* rt, ID3D11DepthStencilView* ds,
                                           UINT uavStart, UINT nUAV, ID3D11UnorderedAccessView* const* uav, const UINT* counts) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*, UINT, UINT,
                                      ID3D11UnorderedAccessView* const*, const UINT*);
  const bool keepRT = nRT == D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, keepU = nUAV == D3D11_KEEP_UNORDERED_ACCESS_VIEWS;
  const UINT cRT = keepRT ? 0 : nRT, cU = keepU ? 0 : nUAV;
  if (!Gate(sOMSetRTUAV) || cRT > D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT || cU > D3D11_1_UAV_SLOT_COUNT) {
    if (g_active.load(std::memory_order_relaxed) && Tid() == g_producer.load(std::memory_order_relaxed)) DrainNow(sOMSetRTUAV);
    return Orig<F>(sOMSetRTUAV)(self, nRT, rt, ds, uavStart, nUAV, uav, counts);
  }
  const uint32_t bytes = Round16(offsetof(ROMU, data) + sizeof(void*) * (cRT + cU) + sizeof(UINT) * cU);
  ROMU* r = reinterpret_cast<ROMU*>(Reserve(bytes));
  r->nRT = nRT; r->uavStart = uavStart; r->nUAV = nUAV; r->hasRT = rt != nullptr; r->hasUAV = uav != nullptr; r->hasCounts = counts != nullptr;
  r->dsv = keepRT ? nullptr : ds; if (!keepRT) Ref(ds);
  void** P = reinterpret_cast<void**>(r->data); UINT* Cn = reinterpret_cast<UINT*>(P + cRT + cU);
  for (UINT i = 0; i < cRT; ++i) { ID3D11RenderTargetView* v = rt ? rt[i] : nullptr; P[i] = v; Ref(v); }
  for (UINT i = 0; i < cU; ++i) { ID3D11UnorderedAccessView* v = uav ? uav[i] : nullptr; P[cRT + i] = v; Ref(v); Cn[i] = counts ? counts[i] : 0; }
  Commit(reinterpret_cast<uint8_t*>(r), sOMSetRTUAV, bytes);
}

// --- CS UAVs
struct RCSU { Hdr h; uint32_t start, n; uint8_t hasArr, hasCounts, pad[6]; uint8_t data[8]; };
inline void STDMETHODCALLTYPE R_CSSetUAV(C* self, UINT start, UINT n, ID3D11UnorderedAccessView* const* u, const UINT* counts) {
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11UnorderedAccessView* const*, const UINT*);
  if (!Gate(sCSSetUAV) || n > D3D11_1_UAV_SLOT_COUNT) {
    if (g_active.load(std::memory_order_relaxed) && Tid() == g_producer.load(std::memory_order_relaxed)) DrainNow(sCSSetUAV);
    return Orig<F>(sCSSetUAV)(self, start, n, u, counts);
  }
  const uint32_t bytes = Round16(offsetof(RCSU, data) + n * (sizeof(void*) + sizeof(UINT)));
  RCSU* r = reinterpret_cast<RCSU*>(Reserve(bytes));
  r->start = start; r->n = n; r->hasArr = u != nullptr; r->hasCounts = counts != nullptr;
  void** P = reinterpret_cast<void**>(r->data); UINT* Cn = reinterpret_cast<UINT*>(P + n);
  for (UINT i = 0; i < n; ++i) { ID3D11UnorderedAccessView* v = u ? u[i] : nullptr; P[i] = v; Ref(v); Cn[i] = counts ? counts[i] : 0; }
  Commit(reinterpret_cast<uint8_t*>(r), sCSSetUAV, bytes);
}

// --- blend
struct RBlend { Hdr h; void* s; float f[4]; uint32_t mask; uint32_t hasF; };
inline void STDMETHODCALLTYPE R_OMSetBlend(C* self, ID3D11BlendState* s, const FLOAT f[4], UINT mask) {
  if (!Gate(sOMSetBlend)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11BlendState*, const FLOAT*, UINT)>(sOMSetBlend)(self, s, f, mask);
  RBlend* r = reinterpret_cast<RBlend*>(Reserve(Round16(sizeof(RBlend))));
  r->s = s; Ref(s); r->hasF = f != nullptr; if (f) memcpy(r->f, f, sizeof(r->f)); r->mask = mask;
  Commit(reinterpret_cast<uint8_t*>(r), sOMSetBlend, Round16(sizeof(RBlend)));
}

// --- viewports / scissors
struct RVP { Hdr h; uint32_t n, hasArr; uint8_t data[8]; };
inline void STDMETHODCALLTYPE R_RSSetVP(C* self, UINT n, const D3D11_VIEWPORT* v) {
  if (!Gate(sRSSetVP) || n > D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE) {
    if (g_active.load(std::memory_order_relaxed) && Tid() == g_producer.load(std::memory_order_relaxed)) DrainNow(sRSSetVP);
    return Orig<void(STDMETHODCALLTYPE*)(C*, UINT, const D3D11_VIEWPORT*)>(sRSSetVP)(self, n, v);
  }
  const uint32_t bytes = Round16(offsetof(RVP, data) + sizeof(D3D11_VIEWPORT) * n);
  RVP* r = reinterpret_cast<RVP*>(Reserve(bytes));
  r->n = n; r->hasArr = v != nullptr; if (v && n) memcpy(r->data, v, sizeof(D3D11_VIEWPORT) * n);
  Commit(reinterpret_cast<uint8_t*>(r), sRSSetVP, bytes);
}
inline void STDMETHODCALLTYPE R_RSSetScissor(C* self, UINT n, const D3D11_RECT* v) {
  if (!Gate(sRSSetScissor) || n > D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE) {
    if (g_active.load(std::memory_order_relaxed) && Tid() == g_producer.load(std::memory_order_relaxed)) DrainNow(sRSSetScissor);
    return Orig<void(STDMETHODCALLTYPE*)(C*, UINT, const D3D11_RECT*)>(sRSSetScissor)(self, n, v);
  }
  const uint32_t bytes = Round16(offsetof(RVP, data) + sizeof(D3D11_RECT) * n);
  RVP* r = reinterpret_cast<RVP*>(Reserve(bytes));
  r->n = n; r->hasArr = v != nullptr; if (v && n) memcpy(r->data, v, sizeof(D3D11_RECT) * n);
  Commit(reinterpret_cast<uint8_t*>(r), sRSSetScissor, bytes);
}

// --- clears
struct RClear { Hdr h; void* v; float f[4]; uint32_t u[4]; };
inline void STDMETHODCALLTYPE R_ClearRTV(C* self, ID3D11RenderTargetView* v, const FLOAT c[4]) {
  if (!Gate(sClearRTV)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11RenderTargetView*, const FLOAT*)>(sClearRTV)(self, v, c);
  RClear* r = reinterpret_cast<RClear*>(Reserve(Round16(sizeof(RClear))));
  r->v = v; Ref(v); memcpy(r->f, c, sizeof(r->f));
  Commit(reinterpret_cast<uint8_t*>(r), sClearRTV, Round16(sizeof(RClear)));
}
inline void STDMETHODCALLTYPE R_ClearUAVUint(C* self, ID3D11UnorderedAccessView* v, const UINT c[4]) {
  if (!Gate(sClearUAVUint)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11UnorderedAccessView*, const UINT*)>(sClearUAVUint)(self, v, c);
  RClear* r = reinterpret_cast<RClear*>(Reserve(Round16(sizeof(RClear))));
  r->v = v; Ref(v); memcpy(r->u, c, sizeof(r->u));
  Commit(reinterpret_cast<uint8_t*>(r), sClearUAVUint, Round16(sizeof(RClear)));
}
inline void STDMETHODCALLTYPE R_ClearUAVFloat(C* self, ID3D11UnorderedAccessView* v, const FLOAT c[4]) {
  if (!Gate(sClearUAVFloat)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11UnorderedAccessView*, const FLOAT*)>(sClearUAVFloat)(self, v, c);
  RClear* r = reinterpret_cast<RClear*>(Reserve(Round16(sizeof(RClear))));
  r->v = v; Ref(v); memcpy(r->f, c, sizeof(r->f));
  Commit(reinterpret_cast<uint8_t*>(r), sClearUAVFloat, Round16(sizeof(RClear)));
}
inline void STDMETHODCALLTYPE R_ClearDSV(C* self, ID3D11DepthStencilView* v, UINT flags, FLOAT d, UINT8 s) {
  if (!Gate(sClearDSV)) return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11DepthStencilView*, UINT, FLOAT, UINT8)>(sClearDSV)(self, v, flags, d, s);
  RClear* r = reinterpret_cast<RClear*>(Reserve(Round16(sizeof(RClear))));
  r->v = v; Ref(v); r->u[0] = flags; r->f[0] = d; r->u[1] = s;
  Commit(reinterpret_cast<uint8_t*>(r), sClearDSV, Round16(sizeof(RClear)));
}

// --- copy region
struct RCopyR { Hdr h; void* d; void* s; uint32_t dsub, x, y, z, ssub, hasBox; D3D11_BOX box; };
inline void STDMETHODCALLTYPE R_CopyRegion(C* self, ID3D11Resource* d, UINT dsub, UINT x, UINT y, UINT z, ID3D11Resource* s, UINT ssub, const D3D11_BOX* box) {
  if (!Gate(sCopyRegion))
    return Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Resource*, UINT, UINT, UINT, UINT, ID3D11Resource*, UINT, const D3D11_BOX*)>(sCopyRegion)(self, d, dsub, x, y, z, s, ssub, box);
  RCopyR* r = reinterpret_cast<RCopyR*>(Reserve(Round16(sizeof(RCopyR))));
  r->d = d; r->s = s; Ref(d); Ref(s); r->dsub = dsub; r->x = x; r->y = y; r->z = z; r->ssub = ssub;
  r->hasBox = box != nullptr; if (box) r->box = *box;
  Commit(reinterpret_cast<uint8_t*>(r), sCopyRegion, Round16(sizeof(RCopyR)));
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
  r->d = d; Ref(d); r->sub = sub; r->hasBox = box != nullptr; if (box) r->box = *box; r->rowPitch = rp; r->depthPitch = dp;
  r->flags = flags; r->size = size;
  if (size && src) memcpy(r->data, src, size);
  Commit(reinterpret_cast<uint8_t*>(r), slot, bytes);
}
inline void STDMETHODCALLTYPE R_UpdateSub(C* self, ID3D11Resource* d, UINT sub, const D3D11_BOX* box, const void* src, UINT rp, UINT dp) {
  using F = void(STDMETHODCALLTYPE*)(C*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT);
  uint32_t size = 0;
  if (!Gate(sUpdateSub)) return Orig<F>(sUpdateSub)(self, d, sub, box, src, rp, dp);
  if (!d || !src || !BufferBytes(d, box, &size)) { DrainNow(sUpdateSub); return Orig<F>(sUpdateSub)(self, d, sub, box, src, rp, dp); }
  RecUpdate(sUpdateSub, d, sub, box, src, rp, dp, 0, size);
}
inline void STDMETHODCALLTYPE R_UpdateSub1(C* self, ID3D11Resource* d, UINT sub, const D3D11_BOX* box, const void* src, UINT rp, UINT dp, UINT flags) {
  using F = void(STDMETHODCALLTYPE*)(C*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT, UINT);
  uint32_t size = 0;
  if (!Gate(sUpdateSub1)) return Orig<F>(sUpdateSub1)(self, d, sub, box, src, rp, dp, flags);
  if (!d || !src || !BufferBytes(d, box, &size)) { DrainNow(sUpdateSub1); return Orig<F>(sUpdateSub1)(self, d, sub, box, src, rp, dp, flags); }
  RecUpdate(sUpdateSub1, d, sub, box, src, rp, dp, flags, size);
}

// ---------------------------------------------------------------------------------------------------------------
// replay (worker thread): call d3d11's current in-object entry, then drop the references taken at record time
template <class T, int S>
inline void PlayArr(const uint8_t* rec) {
  const RArr* r = reinterpret_cast<const RArr*>(rec);
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, UINT, T* const*);
  Orig<F>(S)(g_ctx, r->start, r->n, r->h.flags & 1 ? nullptr : reinterpret_cast<T* const*>(r->p));
  for (uint32_t i = 0; i < r->n; ++i) Unref(static_cast<IUnknown*>(r->p[i]));
}
template <class T, int S>
inline void PlayShader(const uint8_t* rec) {
  const RShader* r = reinterpret_cast<const RShader*>(rec);
  using F = void(STDMETHODCALLTYPE*)(C*, T*, ID3D11ClassInstance* const*, UINT);
  Orig<F>(S)(g_ctx, static_cast<T*>(r->s), nullptr, 0);
  Unref(static_cast<IUnknown*>(r->s));
}
template <int S>
inline void PlayCB1(const uint8_t* rec) {
  const RCB1* r = reinterpret_cast<const RCB1*>(rec);
  using F = void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11Buffer* const*, const UINT*, const UINT*);
  ID3D11Buffer* const* P = reinterpret_cast<ID3D11Buffer* const*>(r->data);
  const UINT* Fi = reinterpret_cast<const UINT*>(P + r->n); const UINT* Nu = Fi + r->n;
  Orig<F>(S)(g_ctx, r->start, r->n, r->hasArr ? P : nullptr, r->hasFirst ? Fi : nullptr, r->hasNum ? Nu : nullptr);
  for (uint32_t i = 0; i < r->n; ++i) Unref(P[i]);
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
      Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11InputLayout*)>(sIASetLayout)(c, static_cast<ID3D11InputLayout*>(r->a)); Unref(static_cast<IUnknown*>(r->a)); break; }
    case sIASetTopo: { const RP* r = reinterpret_cast<const RP*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, D3D11_PRIMITIVE_TOPOLOGY)>(sIASetTopo)(c, static_cast<D3D11_PRIMITIVE_TOPOLOGY>(r->u0)); break; }
    case sIASetIB: { const RP* r = reinterpret_cast<const RP*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Buffer*, DXGI_FORMAT, UINT)>(sIASetIB)(c, static_cast<ID3D11Buffer*>(r->a), static_cast<DXGI_FORMAT>(r->u0), static_cast<UINT>(r->u1));
      Unref(static_cast<IUnknown*>(r->a)); break; }
    case sRSSetState: { const RP* r = reinterpret_cast<const RP*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11RasterizerState*)>(sRSSetState)(c, static_cast<ID3D11RasterizerState*>(r->a)); Unref(static_cast<IUnknown*>(r->a)); break; }
    case sOMSetDepth: { const RP* r = reinterpret_cast<const RP*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11DepthStencilState*, UINT)>(sOMSetDepth)(c, static_cast<ID3D11DepthStencilState*>(r->a), static_cast<UINT>(r->u0));
      Unref(static_cast<IUnknown*>(r->a)); break; }
    case sCopyResource: { const RP* r = reinterpret_cast<const RP*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Resource*, ID3D11Resource*)>(sCopyResource)(c, static_cast<ID3D11Resource*>(r->a), static_cast<ID3D11Resource*>(r->b));
      Unref(static_cast<IUnknown*>(r->a)); Unref(static_cast<IUnknown*>(r->b)); break; }
    case sDrawIdxInstIndirect: case sDrawInstIndirect: case sDispatchIndirect: { const RP* r = reinterpret_cast<const RP*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Buffer*, UINT)>(h->slot)(c, static_cast<ID3D11Buffer*>(r->a), static_cast<UINT>(r->u0));
      Unref(static_cast<IUnknown*>(r->a)); break; }
    case sDraw: { const RD* r = reinterpret_cast<const RD*>(rec); Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT)>(sDraw)(c, r->v[0], r->v[1]); break; }
    case sDrawIndexed: { const RD* r = reinterpret_cast<const RD*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, INT)>(sDrawIndexed)(c, r->v[0], r->v[1], r->base); break; }
    case sDrawIdxInst: { const RD* r = reinterpret_cast<const RD*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, UINT, INT, UINT)>(sDrawIdxInst)(c, r->v[0], r->v[1], r->v[2], r->base, r->v[3]); break; }
    case sDrawInst: { const RD* r = reinterpret_cast<const RD*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, UINT, UINT)>(sDrawInst)(c, r->v[0], r->v[1], r->v[2], r->v[3]); break; }
    case sDispatch: { const RD* r = reinterpret_cast<const RD*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, UINT)>(sDispatch)(c, r->v[0], r->v[1], r->v[2]); break; }
    case sIASetVB: { const RVB* r = reinterpret_cast<const RVB*>(rec);
      ID3D11Buffer* const* P = reinterpret_cast<ID3D11Buffer* const*>(r->data); const UINT* S = reinterpret_cast<const UINT*>(P + r->n); const UINT* O = S + r->n;
      Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11Buffer* const*, const UINT*, const UINT*)>(sIASetVB)(c, r->start, r->n, r->hasB ? P : nullptr, r->hasS ? S : nullptr, r->hasO ? O : nullptr);
      for (uint32_t i = 0; i < r->n; ++i) Unref(P[i]);
      break; }
    case sOMSetRT: { const ROM* r = reinterpret_cast<const ROM*>(rec);
      ID3D11RenderTargetView* const* P = reinterpret_cast<ID3D11RenderTargetView* const*>(r->rtv);
      Orig<void(STDMETHODCALLTYPE*)(C*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*)>(sOMSetRT)(c, r->n, r->hasArr ? P : nullptr, static_cast<ID3D11DepthStencilView*>(r->dsv));
      for (uint32_t i = 0; i < r->n; ++i) Unref(P[i]);
      Unref(static_cast<IUnknown*>(r->dsv)); break; }
    case sOMSetRTUAV: { const ROMU* r = reinterpret_cast<const ROMU*>(rec);
      const bool keepRT = r->nRT == D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, keepU = r->nUAV == D3D11_KEEP_UNORDERED_ACCESS_VIEWS;
      const UINT cRT = keepRT ? 0 : r->nRT, cU = keepU ? 0 : r->nUAV;
      void* const* P = reinterpret_cast<void* const*>(r->data); const UINT* Cn = reinterpret_cast<const UINT*>(P + cRT + cU);
      Orig<void(STDMETHODCALLTYPE*)(C*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*, UINT, UINT, ID3D11UnorderedAccessView* const*, const UINT*)>(sOMSetRTUAV)(
          c, r->nRT, r->hasRT ? reinterpret_cast<ID3D11RenderTargetView* const*>(P) : nullptr, static_cast<ID3D11DepthStencilView*>(r->dsv), r->uavStart, r->nUAV,
          r->hasUAV ? reinterpret_cast<ID3D11UnorderedAccessView* const*>(P + cRT) : nullptr, r->hasCounts ? Cn : nullptr);
      for (UINT i = 0; i < cRT + cU; ++i) Unref(static_cast<IUnknown*>(P[i]));
      Unref(static_cast<IUnknown*>(r->dsv)); break; }
    case sCSSetUAV: { const RCSU* r = reinterpret_cast<const RCSU*>(rec);
      ID3D11UnorderedAccessView* const* P = reinterpret_cast<ID3D11UnorderedAccessView* const*>(r->data); const UINT* Cn = reinterpret_cast<const UINT*>(P + r->n);
      Orig<void(STDMETHODCALLTYPE*)(C*, UINT, UINT, ID3D11UnorderedAccessView* const*, const UINT*)>(sCSSetUAV)(c, r->start, r->n, r->hasArr ? P : nullptr, r->hasCounts ? Cn : nullptr);
      for (uint32_t i = 0; i < r->n; ++i) Unref(P[i]);
      break; }
    case sOMSetBlend: { const RBlend* r = reinterpret_cast<const RBlend*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11BlendState*, const FLOAT*, UINT)>(sOMSetBlend)(c, static_cast<ID3D11BlendState*>(r->s), r->hasF ? r->f : nullptr, r->mask);
      Unref(static_cast<IUnknown*>(r->s)); break; }
    case sRSSetVP: { const RVP* r = reinterpret_cast<const RVP*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, UINT, const D3D11_VIEWPORT*)>(sRSSetVP)(c, r->n, r->hasArr ? reinterpret_cast<const D3D11_VIEWPORT*>(r->data) : nullptr); break; }
    case sRSSetScissor: { const RVP* r = reinterpret_cast<const RVP*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, UINT, const D3D11_RECT*)>(sRSSetScissor)(c, r->n, r->hasArr ? reinterpret_cast<const D3D11_RECT*>(r->data) : nullptr); break; }
    case sClearRTV: { const RClear* r = reinterpret_cast<const RClear*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11RenderTargetView*, const FLOAT*)>(sClearRTV)(c, static_cast<ID3D11RenderTargetView*>(r->v), r->f); Unref(static_cast<IUnknown*>(r->v)); break; }
    case sClearUAVUint: { const RClear* r = reinterpret_cast<const RClear*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11UnorderedAccessView*, const UINT*)>(sClearUAVUint)(c, static_cast<ID3D11UnorderedAccessView*>(r->v), r->u); Unref(static_cast<IUnknown*>(r->v)); break; }
    case sClearUAVFloat: { const RClear* r = reinterpret_cast<const RClear*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11UnorderedAccessView*, const FLOAT*)>(sClearUAVFloat)(c, static_cast<ID3D11UnorderedAccessView*>(r->v), r->f); Unref(static_cast<IUnknown*>(r->v)); break; }
    case sClearDSV: { const RClear* r = reinterpret_cast<const RClear*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11DepthStencilView*, UINT, FLOAT, UINT8)>(sClearDSV)(c, static_cast<ID3D11DepthStencilView*>(r->v), r->u[0], r->f[0], static_cast<UINT8>(r->u[1]));
      Unref(static_cast<IUnknown*>(r->v)); break; }
    case sCopyRegion: { const RCopyR* r = reinterpret_cast<const RCopyR*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Resource*, UINT, UINT, UINT, UINT, ID3D11Resource*, UINT, const D3D11_BOX*)>(sCopyRegion)(
          c, static_cast<ID3D11Resource*>(r->d), r->dsub, r->x, r->y, r->z, static_cast<ID3D11Resource*>(r->s), r->ssub, r->hasBox ? &r->box : nullptr);
      Unref(static_cast<IUnknown*>(r->d)); Unref(static_cast<IUnknown*>(r->s)); break; }
    case sUpdateSub: { const RUpd* r = reinterpret_cast<const RUpd*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT)>(sUpdateSub)(
          c, static_cast<ID3D11Resource*>(r->d), r->sub, r->hasBox ? &r->box : nullptr, r->data, r->rowPitch, r->depthPitch);
      Unref(static_cast<IUnknown*>(r->d)); break; }
    case sUpdateSub1: { const RUpd* r = reinterpret_cast<const RUpd*>(rec);
      Orig<void(STDMETHODCALLTYPE*)(C*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT, UINT)>(sUpdateSub1)(
          c, static_cast<ID3D11Resource*>(r->d), r->sub, r->hasBox ? &r->box : nullptr, r->data, r->rowPitch, r->depthPitch, r->flags);
      Unref(static_cast<IUnknown*>(r->d)); break; }
    default: break;   // never recorded
  }
}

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
      if (h->slot != sWrap) { Replay(rec); Bump(g_stats.replayed); }
      tail += h->bytes;
      if ((++n & 31) == 0) g_tail.store(tail, std::memory_order_release);   // the producer reads it only when full
    }
    g_tail.store(tail, std::memory_order_release);
  }
}

// ---------------------------------------------------------------------------------------------------------------
// thunks for the slots that are not recorded
// drain thunk: save the argument registers (and xmm0-3: SetResourceMinLOD, float arguments), PreCall(slot), restore,
// jump to d3d11's CURRENT in-object entry. Stack arguments are untouched (rsp is back at entry when it jumps).
// pass thunk: jump straight to d3d11's current entry (IUnknown, private data, GetType: no ordering with the ring).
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
  // fallthrough into the pass thunk body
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

inline bool IsPassSlot(int s) {
  return s <= sSetPDI || s == sGetType || s == sGetContextFlags || s == sIsAnnotationEnabled;
}

inline void* Recorder(int s) {
  switch (s) {
    case sVSSetSRV: return reinterpret_cast<void*>(&RecArr<sVSSetSRV, ID3D11ShaderResourceView>);
    case sPSSetSRV: return reinterpret_cast<void*>(&RecArr<sPSSetSRV, ID3D11ShaderResourceView>);
    case sGSSetSRV: return reinterpret_cast<void*>(&RecArr<sGSSetSRV, ID3D11ShaderResourceView>);
    case sHSSetSRV: return reinterpret_cast<void*>(&RecArr<sHSSetSRV, ID3D11ShaderResourceView>);
    case sDSSetSRV: return reinterpret_cast<void*>(&RecArr<sDSSetSRV, ID3D11ShaderResourceView>);
    case sCSSetSRV: return reinterpret_cast<void*>(&RecArr<sCSSetSRV, ID3D11ShaderResourceView>);
    case sVSSetCB: return reinterpret_cast<void*>(&RecArr<sVSSetCB, ID3D11Buffer>);
    case sPSSetCB: return reinterpret_cast<void*>(&RecArr<sPSSetCB, ID3D11Buffer>);
    case sGSSetCB: return reinterpret_cast<void*>(&RecArr<sGSSetCB, ID3D11Buffer>);
    case sHSSetCB: return reinterpret_cast<void*>(&RecArr<sHSSetCB, ID3D11Buffer>);
    case sDSSetCB: return reinterpret_cast<void*>(&RecArr<sDSSetCB, ID3D11Buffer>);
    case sCSSetCB: return reinterpret_cast<void*>(&RecArr<sCSSetCB, ID3D11Buffer>);
    case sVSSetSamp: return reinterpret_cast<void*>(&RecArr<sVSSetSamp, ID3D11SamplerState>);
    case sPSSetSamp: return reinterpret_cast<void*>(&RecArr<sPSSetSamp, ID3D11SamplerState>);
    case sGSSetSamp: return reinterpret_cast<void*>(&RecArr<sGSSetSamp, ID3D11SamplerState>);
    case sHSSetSamp: return reinterpret_cast<void*>(&RecArr<sHSSetSamp, ID3D11SamplerState>);
    case sDSSetSamp: return reinterpret_cast<void*>(&RecArr<sDSSetSamp, ID3D11SamplerState>);
    case sCSSetSamp: return reinterpret_cast<void*>(&RecArr<sCSSetSamp, ID3D11SamplerState>);
    case sVSSetShader: return reinterpret_cast<void*>(&RecShader<sVSSetShader, ID3D11VertexShader>);
    case sPSSetShader: return reinterpret_cast<void*>(&RecShader<sPSSetShader, ID3D11PixelShader>);
    case sGSSetShader: return reinterpret_cast<void*>(&RecShader<sGSSetShader, ID3D11GeometryShader>);
    case sHSSetShader: return reinterpret_cast<void*>(&RecShader<sHSSetShader, ID3D11HullShader>);
    case sDSSetShader: return reinterpret_cast<void*>(&RecShader<sDSSetShader, ID3D11DomainShader>);
    case sCSSetShader: return reinterpret_cast<void*>(&RecShader<sCSSetShader, ID3D11ComputeShader>);
    case sVSSetCB1: return reinterpret_cast<void*>(&RecCB1<sVSSetCB1>);
    case sPSSetCB1: return reinterpret_cast<void*>(&RecCB1<sPSSetCB1>);
    case sGSSetCB1: return reinterpret_cast<void*>(&RecCB1<sGSSetCB1>);
    case sHSSetCB1: return reinterpret_cast<void*>(&RecCB1<sHSSetCB1>);
    case sDSSetCB1: return reinterpret_cast<void*>(&RecCB1<sDSSetCB1>);
    case sCSSetCB1: return reinterpret_cast<void*>(&RecCB1<sCSSetCB1>);
    case sIASetLayout: return reinterpret_cast<void*>(&R_IASetInputLayout);
    case sIASetTopo: return reinterpret_cast<void*>(&R_IASetTopology);
    case sIASetIB: return reinterpret_cast<void*>(&R_IASetIndexBuffer);
    case sIASetVB: return reinterpret_cast<void*>(&R_IASetVB);
    case sRSSetState: return reinterpret_cast<void*>(&R_RSSetState);
    case sRSSetVP: return reinterpret_cast<void*>(&R_RSSetVP);
    case sRSSetScissor: return reinterpret_cast<void*>(&R_RSSetScissor);
    case sOMSetDepth: return reinterpret_cast<void*>(&R_OMSetDepth);
    case sOMSetBlend: return reinterpret_cast<void*>(&R_OMSetBlend);
    case sOMSetRT: return reinterpret_cast<void*>(&R_OMSetRT);
    case sOMSetRTUAV: return reinterpret_cast<void*>(&R_OMSetRTUAV);
    case sCSSetUAV: return reinterpret_cast<void*>(&R_CSSetUAV);
    case sDraw: return reinterpret_cast<void*>(&R_Draw);
    case sDrawIndexed: return reinterpret_cast<void*>(&R_DrawIndexed);
    case sDrawIdxInst: return reinterpret_cast<void*>(&R_DrawIdxInst);
    case sDrawInst: return reinterpret_cast<void*>(&R_DrawInst);
    case sDrawIdxInstIndirect: return reinterpret_cast<void*>(&R_DrawIdxIndirect);
    case sDrawInstIndirect: return reinterpret_cast<void*>(&R_DrawInstIndirect);
    case sDispatch: return reinterpret_cast<void*>(&R_Dispatch);
    case sDispatchIndirect: return reinterpret_cast<void*>(&R_DispatchIndirect);
    case sCopyResource: return reinterpret_cast<void*>(&R_CopyResource);
    case sCopyRegion: return reinterpret_cast<void*>(&R_CopyRegion);
    case sUpdateSub: return reinterpret_cast<void*>(&R_UpdateSub);
    case sUpdateSub1: return reinterpret_cast<void*>(&R_UpdateSub1);
    case sClearRTV: return reinterpret_cast<void*>(&R_ClearRTV);
    case sClearUAVUint: return reinterpret_cast<void*>(&R_ClearUAVUint);
    case sClearUAVFloat: return reinterpret_cast<void*>(&R_ClearUAVFloat);
    case sClearDSV: return reinterpret_cast<void*>(&R_ClearDSV);
    default: return nullptr;
  }
}

// ---------------------------------------------------------------------------------------------------------------
// public API

// Point ctx's vptr at the private table and start the worker. Refuses (false + reason) when the context is not an
// immediate ID3D11DeviceContext4 or its table is not where d3d11 keeps it (object + 8).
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
  void** inObj = *reinterpret_cast<void***>(ctx);
  if (reinterpret_cast<uint8_t*>(inObj) != reinterpret_cast<uint8_t*>(ctx) + 8) return fail("table not in the context object (+8)");
  g_ctx = c1;
  g_obj = inObj;
  {
    ID3D11Multithread* mt = nullptr;
    g_protected = SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&mt))) && mt && mt->GetMultithreadProtected();
    if (mt) mt->Release();
  }
  if (!g_ring) g_ring = static_cast<uint8_t*>(VirtualAlloc(nullptr, kRingBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!g_thunks) g_thunks = static_cast<uint8_t*>(VirtualAlloc(nullptr, kSlots * 128, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!g_ring || !g_thunks) return fail("out of memory");
  DWORD old = 0;
  VirtualProtect(g_thunks, kSlots * 128, PAGE_READWRITE, &old);
  for (int s = 0; s < kSlots; ++s) {
    uint8_t* t = g_thunks + s * 128;
    if (void* r = Recorder(s)) { g_own[s] = r; continue; }
    if (IsPassSlot(s)) EmitPassThunk(t, s); else EmitDrainThunk(t, s);
    g_own[s] = t;
  }
  VirtualProtect(g_thunks, kSlots * 128, PAGE_EXECUTE_READ, &old);
  FlushInstructionCache(GetCurrentProcess(), g_thunks, kSlots * 128);
  if (!g_wake) g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  g_head.store(0); g_tail.store(0); g_wpos = 0; g_wposPub.store(0); g_tailSeen = 0;
  g_quit.store(false); g_killReq.store(false); g_killed.store(false); g_active.store(false);
  g_worker = CreateThread(nullptr, 0, &WorkerMain, nullptr, 0, nullptr);
  if (!g_worker) return fail("no worker thread");
  *reinterpret_cast<void***>(ctx) = g_own;   // from here on every caller goes through the private table
  g_installed.store(true);
  return true;
}

// Open the window on the calling thread (the producer). Recorded calls are queued from here on.
inline void Begin() {
  if (!g_installed.load() || g_killed.load()) return;
  g_producer.store(Tid(), std::memory_order_relaxed);
  g_active.store(true, std::memory_order_release);
  SetEvent(g_wake);
}

// Close the window: everything queued runs before this returns.
inline void End() {
  if (!g_active.load(std::memory_order_acquire)) return;
  if (Tid() == g_producer.load()) Drain(); else ForeignWait();
  g_active.store(false, std::memory_order_release);
}

// Kill switch: the producer's next call drains and closes the window for the rest of the session.
inline void Kill() { g_killReq.store(true); }

// Put d3d11's vptr back (producer thread, window closed) and stop the worker. Thunks and table stay mapped.
inline void Uninstall() {
  if (!g_installed.load()) return;
  End();
  *reinterpret_cast<void***>(g_ctx) = g_obj;
  g_quit.store(true); SetEvent(g_wake);
  if (g_worker) { WaitForSingleObject(g_worker, INFINITE); CloseHandle(g_worker); g_worker = nullptr; }
  g_installed.store(false);
}

inline bool Installed() { return g_installed.load(); }
inline bool Active() { return g_active.load(); }

}  // namespace d3dsub
