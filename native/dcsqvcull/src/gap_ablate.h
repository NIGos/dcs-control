// Pass-level draw ablation that needs no shader bytes. DEVELOPMENT ONLY ([GapDev] Enable, default 0; never in a
// shipped ini): the picture is WRONG on purpose while a class is ablated. It sizes what each kind of draw of a
// render pass costs on the GPU, for work DCS issues with shaders the module never saw being created, for the model
// draws our recorders replay from command lists, and for tessellated draws.
//
// Classes. Every draw DCS issues on its immediate context inside a render pass, and every draw the shadow and
// G-buffer recorders record on their deferred contexts, belongs to one class:
//   (pass kind, draw call type, patch-list topology or not, vertex shader object, pixel shader object).
// The shader OBJECTS are read from the context at the draw (pointer identity; no bytes needed). The pass kind is the
// pass object's RTTI name (pass_timing.h), plus the inline pass name for the PassData / SimplePassData kinds that
// many unrelated passes share. Recorded draws use the two fixed kinds below and their own call types.
//
// Ablation modes of a class (or of a whole pass kind):
//   cull    the draw call is not issued (also for tessellated draws: no stage is zeroed)
//   nops    the draw runs with no pixel shader bound (depth only: vertex work, rasterisation and depth stay)
//   vsonly  no pixel shader and depth / stencil off: d3d11 then does not rasterise (vertex work only)
// DCS's bindings are put back after the draw. Recorded draws get the same treatment at record time.
//
// The draw entries of DCS's context table are ours only inside a gpu_pass_timing.h session in full mode (that
// module re-arms the table at every pass boundary and after each of its own calls; fixation_depth.h keeps its own
// draw hooks out while such a session runs). gap_run.h drives it: enumeration, block schedules, probes, reports.
//
// Included once from main.cpp inside its anonymous namespace, after split_filter.h and before shadow_rec.h.
#pragma once

#include <immintrin.h>

namespace gap {

using Ctx = ID3D11DeviceContext;

// kDegen (levers round 2026-11-18): vsonly, and an indexed draw reads an all-zero index buffer instead of DCS's (same
// index count and start, every index 0 -> one vertex): the triangle count stays, the vertex shader runs ~once per
// batch. vsonly minus degen = the cost that follows vertex-shader invocations.
enum Mode : uint8_t { kNone, kCull, kNoPs, kVsOnly, kDegen };
// Draw call types: the seven context entries, then the recorders' two, then executed command lists (counted only).
enum Kind : uint8_t {
  kDraw, kIndexed, kInstanced, kIndexedInstanced, kAuto, kIndexedIndirect, kInstancedIndirect,
  kRecIndexed, kRecInstanced, kList, kDrawKinds
};
const char* const kDrawKindName[kDrawKinds] = {"Draw", "DrawIndexed", "DrawInstanced", "DrawIndexedInstanced", "DrawAuto",
                                               "DrawIndexedInstancedIndirect", "DrawInstancedIndirect",
                                               "recorded DrawIndexed", "recorded DrawIndexedInstanced", "ExecuteCommandList"};
constexpr int kSlotCount = 7;
const char* const kSlotNames[kSlotCount] = {"Draw", "DrawIndexed", "DrawInstanced", "DrawIndexedInstanced", "DrawAuto",
                                            "DrawIndexedInstancedIndirect", "DrawInstancedIndirect"};

// Pass kinds: 0 = outside a pass, 1 and 2 fixed (the recorders' draws carry them), the rest in order of first sight.
constexpr int kMaxKinds = 160;
constexpr int kKindGBuffer = 1, kKindCascade = 2;
std::mutex g_kindMutex;
std::vector<std::string> g_kindNames = {"(outside passes)", "GBufferPassData", "CascadeShadowPassData (shadow)"};
inline int RegisterKind(const std::string& name) {
  std::lock_guard<std::mutex> lock(g_kindMutex);
  for (size_t i = 0; i < g_kindNames.size(); ++i)
    if (g_kindNames[i] == name) return static_cast<int>(i);
  if (g_kindNames.size() >= kMaxKinds) return 0;
  g_kindNames.push_back(name);
  return static_cast<int>(g_kindNames.size()) - 1;
}

constexpr uint32_t kClassSlots = 16384;  // open addressing
constexpr uint32_t kMaxClasses = 6000;
struct Class {
  std::atomic<uint8_t> state{0};  // 0 free, 1 being filled, 2 ready
  std::atomic<uint8_t> mode{0};
  std::atomic<uint8_t> probe{0};  // captures left (gap_run.h)
  void* vs = nullptr;
  void* ps = nullptr;
  uint32_t meta = 0;  // kind << 8 | draw kind << 1 | patch
  uint32_t id = 0;
  void* hs = nullptr;  // other stages at first sight (immediate context)
  void* ds = nullptr;
  void* gs = nullptr;
  UINT topo = 0;
  std::atomic<uint64_t> draws{0}, inst{0}, idx{0}, skipped{0};
};
Class g_classes[kClassSlots];
std::atomic<Class*> g_byId[kMaxClasses];
std::atomic<uint32_t> g_classCount{0};

inline Class* Find(uint32_t meta, void* vs, void* ps) {
  const uint64_t h = (reinterpret_cast<uintptr_t>(vs) >> 4) * 0x9e3779b97f4a7c15ull ^
                     (reinterpret_cast<uintptr_t>(ps) >> 4) * 0xc2b2ae3d27d4eb4full ^ (meta + 1ull) * 0x165667b19e3779f9ull;
  uint32_t i = static_cast<uint32_t>(h >> 40) & (kClassSlots - 1);
  for (uint32_t probe = 0; probe < kClassSlots; ++probe, i = (i + 1) & (kClassSlots - 1)) {
    Class& k = g_classes[i];
    uint8_t st = k.state.load(std::memory_order_acquire);
    if (st == 0) {
      if (g_classCount.load(std::memory_order_relaxed) >= kMaxClasses) return nullptr;
      uint8_t expect = 0;
      if (k.state.compare_exchange_strong(expect, 1, std::memory_order_acq_rel)) {
        const uint32_t id = g_classCount.fetch_add(1, std::memory_order_relaxed);
        if (id >= kMaxClasses) {  // lost the last places to another thread: the slot stays unusable, nothing matches it
          k.vs = k.ps = reinterpret_cast<void*>(~0ull);
          k.meta = ~0u;
          k.state.store(2, std::memory_order_release);
          return nullptr;
        }
        k.vs = vs, k.ps = ps, k.meta = meta, k.id = id;
        k.state.store(2, std::memory_order_release);
        g_byId[id].store(&k, std::memory_order_release);
        return &k;
      }
    }
    while (k.state.load(std::memory_order_acquire) == 1) _mm_pause();
    if (k.vs == vs && k.ps == ps && k.meta == meta) return &k;
  }
  return nullptr;
}

std::atomic<bool> g_enabled{false};  // [GapDev] Enable
std::atomic<bool> g_on{false};       // a run is classifying (gap_run.h)
std::atomic<bool> g_hookWanted{false};
std::atomic<bool> g_stampOps{false};  // plan line "ops 1": timestamps around copies / clears / dispatches (gpu_pass_timing.h OpStamp)
std::atomic<bool> g_useShadow{false};  // the split filter's shadow for VS / PS when it is known (plan line "shadow 1")
std::atomic<uint8_t> g_kindMode[kMaxKinds];
std::atomic<uint64_t> g_skips{0}, g_alts{0}, g_shadowMiss{0}, g_shadowHit{0}, g_untracked{0}, g_rehooks{0}, g_foreign{0};
ID3D11DepthStencilState* g_dssOff = nullptr;  // depth and stencil disabled (vsonly), one reference while a run lives
ID3D11Buffer* g_zeroIb = nullptr;              // kDegen: all-zero index buffer (created with g_dssOff)
UINT g_zeroIbBytes = 0;
std::atomic<uint64_t> g_degenMiss{0};          // kDegen draws whose index buffer did not fit the zero buffer
// Levers round: periph_lod.h's swap driven by plan blocks (term "l:1"). -1 = periph_lod's own state.
std::atomic<int> g_plodOverride{-1};
std::atomic<int> g_plodReq{0};  // plan line "plod <pct> <mask>": pct | mask << 8 (0 = none)
constexpr uint32_t kPlodTerm = 0xfffffffeu;
using PlodImageFn = void (*)(int frames, const wchar_t* dir);  // periph_lod.h: final per-view images OFF / ON / OFF
std::atomic<PlodImageFn> g_plodImage{nullptr};
// Levers round: one-frame capture of draw records, index buffers, indirect args and sample coverage (gap_run.h).
struct Class;
std::atomic<bool> g_capArm{false};  // render thread captures this frame
Class* g_lastK = nullptr;           // the class of the draw being forwarded (render thread)
void CapNote(ID3D11DeviceContext* c, int dk, UINT idx, UINT inst, UINT start, INT base, ID3D11Buffer* args, UINT argsOff);
bool CoverPre(ID3D11DeviceContext* c, int dk, UINT idx, UINT inst);
void CoverPost(ID3D11DeviceContext* c);
void CapFrame();

// Render thread: the pass running now.
int g_curKind = 0, g_curOcc = 0;
struct Open {
  uint16_t kind, occ;
};
Open g_stack[64];
int g_sp = 0;
uint16_t g_occ[kMaxKinds];
std::unordered_map<void*, int> g_vtKind;       // pass vtable -> kind, -1 = by inline name
std::unordered_map<uint64_t, int> g_nameKind;  // hash(vtable, inline name) -> kind

inline bool PassInlineSeh(void* pass, void** vt, char* name) {
  __try {
    *vt = *reinterpret_cast<void**>(pass);
    const uint8_t* b = static_cast<const uint8_t*>(pass);
    const uint64_t n = *reinterpret_cast<const uint64_t*>(b + 8);
    name[0] = 0;
    if (n > 0 && n <= 32 && b[0x10 + n] == 0) {
      bool ok = true;
      for (uint64_t i = 0; ok && i < n; ++i) ok = b[0x10 + i] >= 0x20 && b[0x10 + i] <= 0x7e && b[0x10 + i] != ',';
      if (ok) {
        memcpy(name, b + 0x10, n);
        name[n] = 0;
      }
    }
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
inline int KindOf(void* pass) {
  void* vt = nullptr;
  char nm[40];
  if (!PassInlineSeh(pass, &vt, nm)) return 0;
  auto it = g_vtKind.find(vt);
  if (it != g_vtKind.end() && it->second >= 0) return it->second;
  if (it == g_vtKind.end()) {
    const std::string r = ptiming::RttiName(pass);
    if (r != "PassData" && r != "SimplePassData") {
      const int k = RegisterKind(r.empty() ? std::string("(unnamed)") : r);
      g_vtKind[vt] = k;
      return k;
    }
    g_vtKind[vt] = -1;
  }
  uint64_t h = reinterpret_cast<uintptr_t>(vt) * 0x9e3779b97f4a7c15ull;
  for (const char* p = nm; *p; ++p) h = (h ^ static_cast<uint8_t>(*p)) * 0x100000001b3ull;
  auto jt = g_nameKind.find(h);
  if (jt != g_nameKind.end()) return jt->second;
  std::string r = ptiming::RttiName(pass);
  if (nm[0]) {
    r += ":";
    r += nm;
  } else {
    char buf[64];
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       static_cast<LPCWSTR>(vt), &m);
    snprintf(buf, sizeof(buf), "@vt+0x%llx",
             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(vt) - reinterpret_cast<uintptr_t>(m)));
    r += buf;
  }
  const int k = RegisterKind(r);
  g_nameKind[h] = k;
  return k;
}

// W1 identity check (gap_run.h "ihash"): the lighting pass's render target hashed per view (render thread).
std::atomic<bool> g_ihashOn{false};
void IhashBoundary(int kind, uint16_t occ);  // gap_run.h
void IhashDraw(ID3D11DeviceContext* c, int kind, int occ);

// gpu_pass_timing.h's boundary callback calls this first (render thread, full mode). Returns the pass's kind for its
// timestamp events.
inline uint16_t Boundary(void* pass, bool begin) {
  if (!g_on.load(std::memory_order_relaxed)) return 0;
  if (!begin && g_ihashOn.load(std::memory_order_relaxed) && g_sp > 0 && g_sp <= 64)
    IhashBoundary(g_stack[g_sp - 1].kind, g_stack[g_sp - 1].occ);
  if (begin) {
    const int k = KindOf(pass);
    const uint16_t occ = g_occ[k]++;
    if (g_sp < 64) g_stack[g_sp] = {static_cast<uint16_t>(k), occ};
    ++g_sp;
    g_curKind = k, g_curOcc = occ;
    return static_cast<uint16_t>(k);
  }
  uint16_t k = 0;
  if (g_sp > 0) {
    --g_sp;
    if (g_sp < 64) k = g_stack[g_sp].kind;
  }
  if (g_sp > 0 && g_sp <= 64)
    g_curKind = g_stack[g_sp - 1].kind, g_curOcc = g_stack[g_sp - 1].occ;
  else
    g_curKind = 0, g_curOcc = 0;
  return k;
}

// ---------------------------------------------------------------------------
// Block schedule (written by gap_run.h before g_schedLen is set; read by the render thread at frame starts)
// ---------------------------------------------------------------------------
struct Term {
  bool kind;  // a whole pass kind, else a class id
  uint32_t id;
  uint8_t mode;
};
struct Block {
  int frames = 0;
  std::vector<Term> terms;
};
std::vector<Block> g_sched;
std::atomic<int> g_schedLen{0};   // 0 = no schedule
std::atomic<int> g_blockIdx{-1};  // the block running (render thread writes)
int g_frameInBlock = 0;
constexpr uint32_t kTagRing = 1u << 16;
std::atomic<uint32_t> g_tag[kTagRing];      // per timing-frame serial: (block + 1) << 10 | min(frame in block, 1023)
std::atomic<uint32_t> g_tagSkips[kTagRing]; // draws not issued or altered during that frame
std::atomic<uint64_t> g_frames{0};          // timing frames opened while on
uint64_t g_skipsAtOpen = 0;
uint64_t g_prevSerial = ~0ull;

constexpr uint32_t kW1Term = 0xffffffffu;  // term "w:<mode>": W1's mode while the block runs (pass_timing.h)
inline void ApplyTerms(const Block& b, bool on) {
  for (const Term& t : b.terms) {
    if (t.id == kW1Term) {
      ptiming::g_w1Override.store(on ? t.mode : -1, std::memory_order_relaxed);
    } else if (t.id == kPlodTerm) {
      g_plodOverride.store(on ? t.mode : 0, std::memory_order_relaxed);
    } else if (t.kind) {
      if (t.id < kMaxKinds) g_kindMode[t.id].store(on ? t.mode : 0, std::memory_order_relaxed);
    } else if (t.id < kMaxClasses) {
      if (Class* k = g_byId[t.id].load(std::memory_order_acquire)) k->mode.store(on ? t.mode : 0, std::memory_order_relaxed);
    }
  }
}
inline void ClearAllModes() {
  ptiming::g_w1Override.store(-1, std::memory_order_relaxed);
  g_plodOverride.store(g_plodReq.load(std::memory_order_relaxed) > 0 ? 0 : -1, std::memory_order_relaxed);
  for (auto& m : g_kindMode) m.store(0, std::memory_order_relaxed);
  const uint32_t n = (std::min)(g_classCount.load(), kMaxClasses);
  for (uint32_t i = 0; i < n; ++i)
    if (Class* k = g_byId[i].load(std::memory_order_acquire)) k->mode.store(0, std::memory_order_relaxed);
}

// gpu_pass_timing.h's OpenFrame (render thread).
inline void FrameOpen(uint64_t serial) {
  if (!g_on.load(std::memory_order_relaxed)) return;
  CapFrame();
  memset(g_occ, 0, sizeof(g_occ));
  g_sp = 0, g_curKind = 0, g_curOcc = 0;
  const uint64_t skips = g_skips.load(std::memory_order_relaxed) + g_alts.load(std::memory_order_relaxed);
  if (g_prevSerial != ~0ull)
    g_tagSkips[g_prevSerial & (kTagRing - 1)].store(static_cast<uint32_t>(skips - g_skipsAtOpen), std::memory_order_relaxed);
  g_skipsAtOpen = skips;
  g_prevSerial = serial;
  g_frames.fetch_add(1, std::memory_order_relaxed);
  uint32_t tag = 0;
  const int len = g_schedLen.load(std::memory_order_acquire);
  int b = g_blockIdx.load(std::memory_order_relaxed);
  if (len > 0 && b < len) {
    if (b < 0) {
      b = 0, g_frameInBlock = 0;
      ApplyTerms(g_sched[0], true);
    } else if (++g_frameInBlock >= g_sched[b].frames) {
      ApplyTerms(g_sched[b], false);
      ++b, g_frameInBlock = 0;
      if (b < len) ApplyTerms(g_sched[b], true);
    }
    g_blockIdx.store(b, std::memory_order_release);
    if (b < len) tag = static_cast<uint32_t>(b + 1) << 10 | static_cast<uint32_t>((std::min)(g_frameInBlock, 1023));
  }
  g_tag[serial & (kTagRing - 1)].store(tag, std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------
// Draw entries of DCS's immediate context
// ---------------------------------------------------------------------------
Ctx* g_ctx = nullptr;  // set by Repatch's caller (gpu_pass_timing.h's context)
int g_slot[kSlotCount] = {-1, -1, -1, -1, -1, -1, -1};
void* volatile g_orig[kSlotCount] = {};
void** g_table = nullptr;
void* HookOf(int s);

// d3d11 swaps the draw entries whenever it flushes inside another call (first live run: with re-arming only at pass
// boundaries, after our own draws and after command lists, 7.5 of the G-buffer's 32.8 M triangles went past the
// hooks and the tessellated grass was seen once in ten frames). So six calls DCS makes before nearly every draw, whose
// entries d3d11 does not swap, are hooked too: each puts the draw hooks back, then forwards.
constexpr int kAuxCount = 6;
const char* const kAuxNames[kAuxCount] = {"IASetVertexBuffers", "IASetIndexBuffer", "VSSetShaderResources",
                                          "PSSetShaderResources", "Map", "Unmap"};
int g_auxSlot[kAuxCount] = {-1, -1, -1, -1, -1, -1};
void* volatile g_auxOrig[kAuxCount] = {};
void* AuxHookOf(int s);
inline void QuickDraws(Ctx* c) {
  void** vt = g_table;
  if (!vt || c != g_ctx || !g_hookWanted.load(std::memory_order_relaxed)) return;
  for (int i = 0; i < kSlotCount; ++i) {
    void* cur = vt[g_slot[i]];
    if (cur == HookOf(i) || d3ds::InPayload(cur)) continue;
    g_orig[i] = cur;
    d3ds::WriteTablePointer(&vt[g_slot[i]], HookOf(i));
    g_rehooks.fetch_add(1, std::memory_order_relaxed);
  }
}
template <class F>
inline F AO(int s) {
  return reinterpret_cast<F>(g_auxOrig[s]);
}
void STDMETHODCALLTYPE A_IASetVertexBuffers(Ctx* c, UINT s, UINT n, ID3D11Buffer* const* b, const UINT* st, const UINT* of) {
  QuickDraws(c);
  AO<decltype(&A_IASetVertexBuffers)>(0)(c, s, n, b, st, of);
}
void STDMETHODCALLTYPE A_IASetIndexBuffer(Ctx* c, ID3D11Buffer* b, DXGI_FORMAT f, UINT o) {
  QuickDraws(c);
  AO<decltype(&A_IASetIndexBuffer)>(1)(c, b, f, o);
}
void STDMETHODCALLTYPE A_VSSetShaderResources(Ctx* c, UINT s, UINT n, ID3D11ShaderResourceView* const* v) {
  QuickDraws(c);
  AO<decltype(&A_VSSetShaderResources)>(2)(c, s, n, v);
}
void STDMETHODCALLTYPE A_PSSetShaderResources(Ctx* c, UINT s, UINT n, ID3D11ShaderResourceView* const* v) {
  QuickDraws(c);
  AO<decltype(&A_PSSetShaderResources)>(3)(c, s, n, v);
}
HRESULT STDMETHODCALLTYPE A_Map(Ctx* c, ID3D11Resource* r, UINT sub, D3D11_MAP t, UINT fl, D3D11_MAPPED_SUBRESOURCE* m) {
  const HRESULT hr = AO<decltype(&A_Map)>(4)(c, r, sub, t, fl, m);
  QuickDraws(c);
  return hr;
}
void STDMETHODCALLTYPE A_Unmap(Ctx* c, ID3D11Resource* r, UINT sub) {
  AO<decltype(&A_Unmap)>(5)(c, r, sub);
  QuickDraws(c);
}
void* AuxHookOf(int s) {
  static void* const hooks[kAuxCount] = {
      reinterpret_cast<void*>(&A_IASetVertexBuffers),   reinterpret_cast<void*>(&A_IASetIndexBuffer),
      reinterpret_cast<void*>(&A_VSSetShaderResources), reinterpret_cast<void*>(&A_PSSetShaderResources),
      reinterpret_cast<void*>(&A_Map),                  reinterpret_cast<void*>(&A_Unmap)};
  return hooks[s];
}

// Puts our draw hooks (back) into the table, taking d3d11's current entry as the original; never over another hook
// of this payload (d3dstate.h InPayload: two such hooks would forward to each other).
inline void Repatch(void** vt, Ctx* ctx) {
  if (!g_hookWanted.load(std::memory_order_relaxed) || !vt) return;
  if (g_slot[0] < 0) {
    for (int i = 0; i < kSlotCount; ++i) g_slot[i] = DcsQv_ContextSlot(kSlotNames[i]);
    for (int i = 0; i < kAuxCount; ++i) g_auxSlot[i] = DcsQv_ContextSlot(kAuxNames[i]);
  }
  g_table = vt, g_ctx = ctx;
  for (int i = 0; i < kAuxCount; ++i) {
    if (g_auxSlot[i] < 0) continue;
    void* cur = vt[g_auxSlot[i]];
    if (cur == AuxHookOf(i) || d3ds::InPayload(cur)) continue;
    g_auxOrig[i] = cur;
    d3ds::WriteTablePointer(&vt[g_auxSlot[i]], AuxHookOf(i));
  }
  for (int i = 0; i < kSlotCount; ++i) {
    if (g_slot[i] < 0) continue;
    void* cur = vt[g_slot[i]];
    if (cur == HookOf(i)) continue;
    if (d3ds::InPayload(cur)) {
      g_foreign.fetch_add(1, std::memory_order_relaxed);
      continue;
    }
    g_orig[i] = cur;
    d3ds::WriteTablePointer(&vt[g_slot[i]], HookOf(i));
    g_rehooks.fetch_add(1, std::memory_order_relaxed);
  }
}
inline void Withdraw(void** vt) {
  if (!vt || g_slot[0] < 0) return;
  for (int i = 0; i < kSlotCount; ++i)
    if (g_slot[i] >= 0 && vt[g_slot[i]] == HookOf(i) && g_orig[i]) d3ds::WriteTablePointer(&vt[g_slot[i]], g_orig[i]);
  for (int i = 0; i < kAuxCount; ++i)
    if (g_auxSlot[i] >= 0 && vt[g_auxSlot[i]] == AuxHookOf(i) && g_auxOrig[i])
      d3ds::WriteTablePointer(&vt[g_auxSlot[i]], g_auxOrig[i]);
}
inline void Rearm(Ctx* c, int s) {
  void** vt = g_table;
  if (!vt || c != g_ctx || *reinterpret_cast<void***>(c) != vt || !g_hookWanted.load(std::memory_order_relaxed)) return;
  void* cur = vt[g_slot[s]];
  if (cur == HookOf(s) || d3ds::InPayload(cur)) return;
  g_orig[s] = cur;
  d3ds::WriteTablePointer(&vt[g_slot[s]], HookOf(s));
  g_rehooks.fetch_add(1, std::memory_order_relaxed);
}
// After an ExecuteCommandList on an immediate context (split_filter.h NotifyEcl): d3d11 toggled the draw entries.
inline void AfterEcl(void* ctx) {
  if (ctx != g_ctx || !g_on.load(std::memory_order_relaxed)) return;
  Repatch(g_table, g_ctx);
  if (g_curKind)
    if (Class* k = Find(static_cast<uint32_t>(g_curKind) << 8 | kList << 1, nullptr, nullptr))
      k->draws.fetch_add(1, std::memory_order_relaxed);
}

void ProbeCapture(Ctx* c, Class* k, int dk, UINT idx, UINT inst);  // gap_run.h
// gap_water.h (W1 instrumentation, development only): who reads the water passes' targets.
std::atomic<bool> g_rdOn{false};
void ReaderDraw(Ctx* c, int kind, Class* k);
void ReaderDispatch(Ctx* c);
void ReaderCopy(Ctx* c, ID3D11Resource* dst, ID3D11Resource* src);
void ReaderUpdate(Ctx* c, ID3D11Resource* dst);  // UpdateSubresource targets per pass kind

// The class of a draw on DCS's context and what to do with it.
inline int Classify(Ctx* c, int dk, UINT idx, UINT inst) {
  g_lastK = nullptr;
  if (c != g_ctx || !g_on.load(std::memory_order_relaxed)) return kNone;
  const int kind = g_curKind;
  if (!kind) {
    g_untracked.fetch_add(1, std::memory_order_relaxed);
    return kNone;
  }
  void* vs = nullptr;
  void* ps = nullptr;
  bool got = false;
  if (g_useShadow.load(std::memory_order_relaxed)) {
    vs = sfilt::g_sh.vs, ps = sfilt::g_sh.ps;
    got = vs != sfilt::kUnknown && ps != sfilt::kUnknown;
    (got ? g_shadowHit : g_shadowMiss).fetch_add(1, std::memory_order_relaxed);
  }
  if (!got) {
    ID3D11VertexShader* v = nullptr;
    ID3D11PixelShader* p = nullptr;
    c->VSGetShader(&v, nullptr, nullptr);
    c->PSGetShader(&p, nullptr, nullptr);
    vs = v, ps = p;
    if (v) v->Release();
    if (p) p->Release();
    if (!g_useShadow.load(std::memory_order_relaxed) && sfilt::g_sh.vs != sfilt::kUnknown && sfilt::g_sh.ps != sfilt::kUnknown)
      (sfilt::g_sh.vs == vs && sfilt::g_sh.ps == ps ? g_shadowHit : g_shadowMiss).fetch_add(1, std::memory_order_relaxed);
  }
  D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  c->IAGetPrimitiveTopology(&topo);
  const uint32_t patch = topo >= D3D11_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST ? 1u : 0u;
  Class* k = Find(static_cast<uint32_t>(kind) << 8 | static_cast<uint32_t>(dk) << 1 | patch, vs, ps);
  int m = g_kindMode[kind].load(std::memory_order_relaxed);
  g_lastK = k;
  if (k) {
    if (k->draws.fetch_add(1, std::memory_order_relaxed) == 0) {
      ID3D11HullShader* h = nullptr;
      ID3D11DomainShader* d = nullptr;
      ID3D11GeometryShader* g = nullptr;
      c->HSGetShader(&h, nullptr, nullptr);
      c->DSGetShader(&d, nullptr, nullptr);
      c->GSGetShader(&g, nullptr, nullptr);
      k->hs = h, k->ds = d, k->gs = g, k->topo = static_cast<UINT>(topo);
      if (h) h->Release();
      if (d) d->Release();
      if (g) g->Release();
    }
    k->inst.fetch_add(inst, std::memory_order_relaxed);
    k->idx.fetch_add(static_cast<uint64_t>(idx) * (inst ? inst : 1), std::memory_order_relaxed);
    if (k->probe.load(std::memory_order_relaxed)) ProbeCapture(c, k, dk, idx, inst);
    if (g_ihashOn.load(std::memory_order_relaxed)) IhashDraw(c, kind, g_curOcc);
    if (g_rdOn.load(std::memory_order_relaxed)) ReaderDraw(c, kind, k);
    if (!m) m = k->mode.load(std::memory_order_relaxed);  // a whole-kind mode comes first
    if (m) k->skipped.fetch_add(1, std::memory_order_relaxed);
  }
  return m;
}

// nops / vsonly around one forwarded draw.
struct Alt {
  Ctx* c;
  int m;
  ID3D11PixelShader* ps = nullptr;
  ID3D11DepthStencilState* dss = nullptr;
  UINT ref = 0;
  ID3D11Buffer* ib = nullptr;  // kDegen: DCS's index buffer, put back after the draw
  DXGI_FORMAT ibFmt = DXGI_FORMAT_UNKNOWN;
  UINT ibOff = 0;
  bool ibSwapped = false;
  Alt(Ctx* ctx, int mode, bool indexed = false) : c(ctx), m(mode) {
    if (m < kNoPs) return;
    g_alts.fetch_add(1, std::memory_order_relaxed);
    c->PSGetShader(&ps, nullptr, nullptr);
    c->PSSetShader(nullptr, nullptr, 0);
    if ((m == kVsOnly || m == kDegen) && g_dssOff) {
      c->OMGetDepthStencilState(&dss, &ref);
      c->OMSetDepthStencilState(g_dssOff, 0);
    }
    if (m == kDegen && indexed && g_zeroIb) {
      c->IAGetIndexBuffer(&ib, &ibFmt, &ibOff);
      D3D11_BUFFER_DESC d{};
      if (ib) ib->GetDesc(&d);
      if (ib && d.ByteWidth <= g_zeroIbBytes) {
        c->IASetIndexBuffer(g_zeroIb, ibFmt, ibOff);
        ibSwapped = true;
      } else {
        g_degenMiss.fetch_add(1, std::memory_order_relaxed);
      }
    }
  }
  ~Alt() {
    if (m < kNoPs) return;
    c->PSSetShader(ps, nullptr, 0);
    if (ps) ps->Release();
    if ((m == kVsOnly || m == kDegen) && g_dssOff) {
      c->OMSetDepthStencilState(dss, ref);
      if (dss) dss->Release();
    }
    if (ibSwapped) c->IASetIndexBuffer(ib, ibFmt, ibOff);
    if (ib) ib->Release();
  }
};

template <class F>
inline F O(int s) {
  return reinterpret_cast<F>(g_orig[s]);
}
// NOTE: the levers capture's record of the draw (index buffer, args), before it is forwarded; after it, under the
// capture, the same call once more with the coverage counter bound (CoverPre / CoverPost: nothing DCS sees changes).
#define GAP_DRAW(SLOT, IDX, INST, INDEXED, NOTE, ...)                                       \
  const int m_ = Classify(c, SLOT, IDX, INST);                                              \
  if (g_capArm.load(std::memory_order_relaxed) && g_lastK) NOTE;                            \
  if (m_ == kCull) {                                                                        \
    g_skips.fetch_add(1, std::memory_order_relaxed);                                        \
  } else {                                                                                  \
    {                                                                                       \
      Alt alt_(c, m_, INDEXED);                                                             \
      O<decltype(&H_##SLOT)>(SLOT)(__VA_ARGS__);                                            \
    }                                                                                       \
    if (g_capArm.load(std::memory_order_relaxed) && g_lastK && CoverPre(c, SLOT, IDX, INST)) { \
      O<decltype(&H_##SLOT)>(SLOT)(__VA_ARGS__);                                            \
      CoverPost(c);                                                                         \
    }                                                                                       \
  }                                                                                         \
  Rearm(c, SLOT);
void STDMETHODCALLTYPE H_kDraw(Ctx* c, UINT n, UINT s) { GAP_DRAW(kDraw, n, 0, false, CapNote(c, kDraw, n, 0, s, 0, nullptr, 0), c, n, s) }
void STDMETHODCALLTYPE H_kIndexed(Ctx* c, UINT n, UINT s, INT b) {
  GAP_DRAW(kIndexed, n, 0, true, CapNote(c, kIndexed, n, 0, s, b, nullptr, 0), c, n, s, b)
}
void STDMETHODCALLTYPE H_kInstanced(Ctx* c, UINT n, UINT i, UINT s, UINT si) {
  GAP_DRAW(kInstanced, n, i, false, CapNote(c, kInstanced, n, i, s, 0, nullptr, 0), c, n, i, s, si)
}
void STDMETHODCALLTYPE H_kIndexedInstanced(Ctx* c, UINT n, UINT i, UINT s, INT b, UINT si) {
  GAP_DRAW(kIndexedInstanced, n, i, true, CapNote(c, kIndexedInstanced, n, i, s, b, nullptr, 0), c, n, i, s, b, si)
}
void STDMETHODCALLTYPE H_kAuto(Ctx* c) { GAP_DRAW(kAuto, 0, 0, false, (void)0, c) }
void STDMETHODCALLTYPE H_kIndexedIndirect(Ctx* c, ID3D11Buffer* b, UINT o) {
  GAP_DRAW(kIndexedIndirect, 0, 0, true, CapNote(c, kIndexedIndirect, 0, 0, 0, 0, b, o), c, b, o)
}
void STDMETHODCALLTYPE H_kInstancedIndirect(Ctx* c, ID3D11Buffer* b, UINT o) {
  GAP_DRAW(kInstancedIndirect, 0, 0, false, CapNote(c, kInstancedIndirect, 0, 0, 0, 0, b, o), c, b, o)
}
#undef GAP_DRAW
void* HookOf(int s) {
  static void* const hooks[kSlotCount] = {
      reinterpret_cast<void*>(&H_kDraw),      reinterpret_cast<void*>(&H_kIndexed),
      reinterpret_cast<void*>(&H_kInstanced), reinterpret_cast<void*>(&H_kIndexedInstanced),
      reinterpret_cast<void*>(&H_kAuto),      reinterpret_cast<void*>(&H_kIndexedIndirect),
      reinterpret_cast<void*>(&H_kInstancedIndirect)};
  return hooks[s];
}

// ---------------------------------------------------------------------------
// The recorders' draws (worker threads, deferred contexts): gb_rec.h and shadow_rec.h call this instead of the draw.
// `ps`, `dss`, `ref`: what the recorder has bound for this draw (put back after an altered draw).
// ---------------------------------------------------------------------------
inline void RecDraw(int kind, ID3D11DeviceContext* dc, void* vs, ID3D11PixelShader* ps, ID3D11DepthStencilState* dss,
                    UINT ref, UINT indexCount, UINT inst) {
  int m = kNone;
  if (g_on.load(std::memory_order_relaxed)) {
    m = g_kindMode[kind].load(std::memory_order_relaxed);
    if (Class* k = Find(static_cast<uint32_t>(kind) << 8 | static_cast<uint32_t>(inst ? kRecInstanced : kRecIndexed) << 1, vs, ps)) {
      k->draws.fetch_add(1, std::memory_order_relaxed);
      k->inst.fetch_add(inst, std::memory_order_relaxed);
      k->idx.fetch_add(static_cast<uint64_t>(indexCount) * (inst ? inst : 1), std::memory_order_relaxed);
      const int cm = k->mode.load(std::memory_order_relaxed);
      if (!m) m = cm;
      if (m) k->skipped.fetch_add(1, std::memory_order_relaxed);
    }
  }
  if (m == kCull) {
    g_skips.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (m >= kNoPs) {
    g_alts.fetch_add(1, std::memory_order_relaxed);
    dc->PSSetShader(nullptr, nullptr, 0);
    if (m == kVsOnly && g_dssOff) dc->OMSetDepthStencilState(g_dssOff, 0);
  }
  if (inst)
    dc->DrawIndexedInstanced(indexCount, inst, 0, 0, 0);
  else
    dc->DrawIndexed(indexCount, 0, 0);
  if (m >= kNoPs) {
    dc->PSSetShader(ps, nullptr, 0);
    if (m == kVsOnly && g_dssOff) dc->OMSetDepthStencilState(dss, ref);
  }
}

// ---------------------------------------------------------------------------
// Shader ids: the DXBC checksum of every vertex / pixel shader created while shader_exact.h's device hooks are in
// (they go in with [GapDev] Enable=1), by object pointer. Shaders DCS created before the module loaded have none.
// ---------------------------------------------------------------------------
struct ShaderId {
  uint8_t id[16];
  uint32_t bytes;
};
std::mutex g_idMutex;
std::unordered_map<void*, ShaderId> g_ids;
std::wstring g_dumpDir;  // [GapDev] ShaderDir: the bytes of each created shader as <id>.dxbc (empty = not written)
inline bool CopySeh(const void* p, size_t n, uint8_t* out) {
  __try {
    memcpy(out, p, n);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
inline void NoteCreate(int stage, const void* code, SIZE_T n, void* obj) {
  (void)stage;
  if (!g_enabled.load(std::memory_order_relaxed) || !code || n < 32 || n > (4u << 20) || !obj) return;
  ShaderId s{};
  if (!CopySeh(static_cast<const uint8_t*>(code) + 4, 16, s.id)) return;
  s.bytes = static_cast<uint32_t>(n);
  std::wstring dir;
  {
    std::lock_guard<std::mutex> lock(g_idMutex);
    g_ids[obj] = s;
    dir = g_dumpDir;
  }
  if (dir.empty()) return;
  wchar_t name[40];
  for (int k = 0; k < 16; ++k) swprintf_s(name + 2 * k, 3, L"%02x", s.id[k]);
  const std::wstring path = dir + name + L".dxbc";
  if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return;
  std::vector<uint8_t> b(n);
  if (!CopySeh(code, n, b.data())) return;
  HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return;
  DWORD w = 0;
  WriteFile(f, b.data(), static_cast<DWORD>(n), &w, nullptr);
  CloseHandle(f);
}
inline std::string IdOf(void* obj) {
  if (!obj) return "null";
  std::lock_guard<std::mutex> lock(g_idMutex);
  auto it = g_ids.find(obj);
  if (it == g_ids.end()) return "";
  char t[40];
  for (int k = 0; k < 16; ++k) sprintf_s(t + 2 * k, 3, "%02x", it->second.id[k]);
  return t;
}

}  // namespace gap
