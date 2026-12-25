// D3D11 state-call redundancy meter. Hooks the ID3D11DeviceContext vtables in
// d3d11.dll (found by creating private devices: immediate, single-threaded and
// deferred contexts) and keeps a shadow copy of the bindings of every context
// it sees. Each state call is passed to the driver unchanged; the meter only
// counts how many set exactly what is already bound.
//
// Implicit state changes are handled so the shadow stays exact:
//  - OMSetRenderTargets*, CSSetUnorderedAccessViews: the runtime silently
//    unbinds conflicting shader resource views -> SRV shadow becomes unknown.
//  - SOSetTargets: may unbind vertex/index buffers -> unknown.
//  - ClearState, SwapDeviceContextState, ExecuteCommandList, FinishCommandList,
//    *SetConstantBuffers1: affected shadow becomes unknown.
// Included once from main.cpp after the globals it uses (Log).
#pragma once

#include <d3d11_1.h>
#include <d3d11_4.h>  // ID3D11Multithread

#include "d3d11_submit.h"  // f7 [D3D] SubmitThread: IsBase (its private table's entries count as d3d11's)

#pragma comment(lib, "d3d11.lib")

extern "C" int DcsQv_ContextSlot(const char* name);

namespace d3ds {

enum Op {
  kPSSRV, kVSSRV, kPSCB, kVSCB, kPSSamp, kVSSamp, kVB, kIB, kVS, kPS, kIL, kTopo, kBlend, kDepth, kRS,
  kOpCount
};
const char* const kOpNames[kOpCount] = {"PS SRV",  "VS SRV", "PS CB", "VS CB",   "PS samp",
                                        "VS samp", "VB",     "IB",    "VS",      "PS",
                                        "layout",  "topo",   "blend", "depth",   "raster"};

// Sentinel meaning "binding unknown": never equal to a real pointer.
void* const kUnknown = reinterpret_cast<void*>(1);

struct Shadow {
  void* psSrv[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT];
  void* vsSrv[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT];
  void* psCb[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT];
  void* vsCb[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT];
  void* psSamp[D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT];
  void* vsSamp[D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT];
  void* vb[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT];
  UINT vbStride[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT];
  UINT vbOffset[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT];
  void* ib;
  UINT ibFormat, ibOffset;
  void* vs;
  void* ps;
  void* il;
  UINT topo;
  void* blend;
  float blendFactor[4];
  UINT sampleMask;
  void* depth;
  UINT stencilRef;
  void* rs;

  template <size_t N>
  static void Forget(void* (&a)[N]) {
    for (auto& p : a) p = kUnknown;
  }
  void ForgetSrv() {
    Forget(psSrv);
    Forget(vsSrv);
  }
  void ForgetIa() {
    Forget(vb);
    ib = kUnknown;
  }
  void ForgetInputs() {
    ForgetSrv();
    Forget(psCb);
    Forget(vsCb);
    ForgetIa();
  }
  void ForgetAll() {
    ForgetSrv();
    Forget(psCb);
    Forget(vsCb);
    Forget(psSamp);
    Forget(vsSamp);
    ForgetIa();
    vs = ps = il = blend = depth = rs = kUnknown;
    topo = ~0u;
  }
};

// Per-thread counters, registered once so the stats thread can sum them
// without atomics on the hot path.
struct Counters {
  uint64_t calls[kOpCount];
  uint64_t redundant[kOpCount];
  uint64_t mismatch[kOpCount];
  uint64_t draws;
  uint64_t resets;  // ClearState, SwapDeviceContextState, ExecuteCommandList
};
std::mutex g_regMutex;
std::vector<Counters*> g_counters;

Counters* MyCounters() {
  thread_local Counters* c = nullptr;
  if (!c) {
    c = new Counters{};
    std::lock_guard<std::mutex> lock(g_regMutex);
    g_counters.push_back(c);
  }
  return c;
}

// Shadow lookup: few contexts exist, a thread-local cache hits almost always.
struct CtxEntry {
  void* ctx;
  Shadow* shadow;
};
constexpr int kMaxCtx = 64;
CtxEntry g_ctx[kMaxCtx];
std::atomic<int> g_ctxCount{0};
std::mutex g_ctxMutex;

// The first context seen (DCS's immediate context) is checked without TLS.
void* volatile g_fastCtx = nullptr;
Shadow* volatile g_fastShadow = nullptr;

Shadow* ShadowOfSlow(void* ctx);
inline Shadow* ShadowOf(void* ctx) {
  if (ctx == g_fastCtx) return g_fastShadow;
  return ShadowOfSlow(ctx);
}

Shadow* ShadowOfSlow(void* ctx) {
  thread_local void* lastCtx = nullptr;
  thread_local Shadow* lastShadow = nullptr;
  if (ctx == lastCtx) return lastShadow;
  int n = g_ctxCount.load(std::memory_order_acquire);
  for (int i = 0; i < n; ++i)
    if (g_ctx[i].ctx == ctx) {
      lastCtx = ctx;
      lastShadow = g_ctx[i].shadow;
      return lastShadow;
    }
  std::lock_guard<std::mutex> lock(g_ctxMutex);
  n = g_ctxCount.load();
  for (int i = 0; i < n; ++i)
    if (g_ctx[i].ctx == ctx) return g_ctx[i].shadow;
  if (n >= kMaxCtx) return nullptr;
  auto* s = new Shadow;
  s->ForgetAll();
  g_ctx[n] = {ctx, s};
  g_ctxCount.store(n + 1, std::memory_order_release);
  if (n == 0) {
    g_fastShadow = s;
    g_fastCtx = ctx;
  }
  lastCtx = ctx;
  lastShadow = s;
  return s;
}

// Compares and stores a range of pointer bindings. Returns true if redundant.
template <size_t N>
bool Range(void* (&shadow)[N], UINT start, UINT count, void* const* values) {
  if (start >= N || count > N - start) return false;
  bool same = values != nullptr;
  for (UINT i = 0; i < count; ++i) {
    void* v = values ? values[i] : nullptr;
    if (shadow[start + i] != v) same = false;
    shadow[start + i] = v;
  }
  return same;
}

void Count(Op op, bool redundant) {
  Counters* c = MyCounters();
  c->calls[op]++;
  if (redundant) c->redundant[op]++;
}

// ---- hooks ----------------------------------------------------------------

// Each patched vtable keeps its own originals (context classes in d3d11.dll
// need not share implementations); the hook picks them by the object's vtable.
#define ORIG(name) reinterpret_cast<decltype(&H_##name)>(OrigFor(c, k##name))
enum Slot {
  kVSSetConstantBuffers, kPSSetShaderResources, kPSSetShader, kPSSetSamplers, kVSSetShader, kDrawIndexed,
  kDraw, kPSSetConstantBuffers, kIASetInputLayout, kIASetVertexBuffers, kIASetIndexBuffer,
  kDrawIndexedInstanced, kDrawInstanced, kIASetPrimitiveTopology, kVSSetShaderResources, kVSSetSamplers,
  kOMSetRenderTargets, kOMSetRenderTargetsAndUnorderedAccessViews, kOMSetBlendState,
  kOMSetDepthStencilState, kRSSetState, kCSSetUnorderedAccessViews, kExecuteCommandList, kClearState,
  kVSSetConstantBuffers1, kPSSetConstantBuffers1, kSwapDeviceContextState, kSOSetTargets,
  kFinishCommandList, kSlotCount
};
const char* const kSlotNames[kSlotCount] = {
    "VSSetConstantBuffers", "PSSetShaderResources", "PSSetShader", "PSSetSamplers", "VSSetShader",
    "DrawIndexed", "Draw", "PSSetConstantBuffers", "IASetInputLayout", "IASetVertexBuffers",
    "IASetIndexBuffer", "DrawIndexedInstanced", "DrawInstanced", "IASetPrimitiveTopology",
    "VSSetShaderResources", "VSSetSamplers", "OMSetRenderTargets",
    "OMSetRenderTargetsAndUnorderedAccessViews", "OMSetBlendState", "OMSetDepthStencilState",
    "RSSetState", "CSSetUnorderedAccessViews", "ExecuteCommandList", "ClearState",
    "VSSetConstantBuffers1", "PSSetConstantBuffers1", "SwapDeviceContextState", "SOSetTargets",
    "FinishCommandList"};
constexpr int kMaxVtables = 8;
void** g_vtbl[kMaxVtables];
void* volatile g_origs[kMaxVtables][kSlotCount];
std::atomic<int> g_vtblCount{0};

void* OrigForSlow(void** vt, int slot);
inline void* OrigFor(void* obj, int slot) {
  void** vt = *reinterpret_cast<void***>(obj);
  if (vt == g_vtbl[0]) return g_origs[0][slot];
  return OrigForSlow(vt, slot);
}

void* OrigForSlow(void** vt, int slot) {
  int n = g_vtblCount.load(std::memory_order_acquire);
  for (int i = 0; i < n; ++i)
    if (g_vtbl[i] == vt) return g_origs[i][slot];
  return g_origs[0][slot];  // unreachable: only patched vtables reach the hooks
}

using Ctx = ID3D11DeviceContext1;

// 0 = count only, 1 = skip redundant calls, 2 = verify: redundant calls are
// still forwarded, but first the real binding is read back from d3d11 and
// compared with the shadow, so a skip that would have been wrong is counted.
std::atomic<int>& g_mode = g_d3dMode;
std::atomic<int> g_depthSamples{0};
std::mutex g_sampleMutex;
std::vector<std::string> g_samples;
extern std::atomic<uint64_t> g_rewrites;
inline int Mode() { return g_mode.load(std::memory_order_relaxed); }

void Mismatch(Op op) { MyCounters()->mismatch[op]++; }

template <class T>
void ReleaseAll(T** a, UINT n) {
  for (UINT i = 0; i < n; ++i)
    if (a[i]) a[i]->Release();
}

// Compares a range read back from d3d11 with the values being set.
template <class T>
bool SameRange(T** got, UINT n, T* const* want) {
  bool same = true;
  for (UINT i = 0; i < n; ++i)
    if (got[i] != (want ? want[i] : nullptr)) same = false;
  ReleaseAll(got, n);
  return same;
}

// Shared tail of every state hook: count, then skip / verify / forward.
#define DISPATCH(OP, SAME, VERIFY, CALL)        \
  do {                                          \
    bool same_ = (SAME);                        \
    int m_ = Mode();                            \
    if (m_ == 1) {                              \
      if (same_) return;                        \
    } else {                                    \
      Count(OP, same_);                         \
      if (same_ && m_ == 2 && !(VERIFY)) Mismatch(OP); \
    }                                           \
    CALL;                                       \
  } while (0)

#define RANGE_HOOK(NAME, TYPE, FIELD, OP, GET)                                    \
  void STDMETHODCALLTYPE H_##NAME(Ctx* c, UINT s, UINT n, TYPE* const* v) {      \
    Shadow* sh = ShadowOf(c);                                                     \
    DISPATCH(OP, sh && Range(sh->FIELD, s, n, reinterpret_cast<void* const*>(v)), \
             ([&] {                                                               \
               TYPE* got[128] = {};                                               \
               if (n > 128) return true;                                          \
               c->GET(s, n, got);                                                 \
               return SameRange(got, n, v);                                       \
             }()),                                                                \
             ORIG(NAME)(c, s, n, v));                                             \
  }
RANGE_HOOK(PSSetShaderResources, ID3D11ShaderResourceView, psSrv, kPSSRV, PSGetShaderResources)
RANGE_HOOK(VSSetShaderResources, ID3D11ShaderResourceView, vsSrv, kVSSRV, VSGetShaderResources)
RANGE_HOOK(PSSetConstantBuffers, ID3D11Buffer, psCb, kPSCB, PSGetConstantBuffers)
RANGE_HOOK(VSSetConstantBuffers, ID3D11Buffer, vsCb, kVSCB, VSGetConstantBuffers)
RANGE_HOOK(PSSetSamplers, ID3D11SamplerState, psSamp, kPSSamp, PSGetSamplers)
RANGE_HOOK(VSSetSamplers, ID3D11SamplerState, vsSamp, kVSSamp, VSGetSamplers)

void STDMETHODCALLTYPE H_IASetVertexBuffers(Ctx* c, UINT s, UINT n, ID3D11Buffer* const* b,
                                            const UINT* strides, const UINT* offsets) {
  Shadow* sh = ShadowOf(c);
  bool same = false;
  if (sh && b && strides && offsets && s < D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT &&
      n <= D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT - s) {
    same = true;
    for (UINT i = 0; i < n; ++i) {
      if (sh->vb[s + i] != b[i] || sh->vbStride[s + i] != strides[i] || sh->vbOffset[s + i] != offsets[i])
        same = false;
      sh->vb[s + i] = b[i];
      sh->vbStride[s + i] = strides[i];
      sh->vbOffset[s + i] = offsets[i];
    }
  } else if (sh) {
    Shadow::Forget(sh->vb);
  }
  DISPATCH(kVB, same, ([&] {
             ID3D11Buffer* got[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT] = {};
             UINT st[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT] = {};
             UINT of[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT] = {};
             c->IAGetVertexBuffers(s, n, got, st, of);
             bool ok = true;
             for (UINT i = 0; i < n; ++i)
               if (st[i] != strides[i] || of[i] != offsets[i]) ok = false;
             return SameRange(got, n, b) && ok;
           }()),
           ORIG(IASetVertexBuffers)(c, s, n, b, strides, offsets));
}

void STDMETHODCALLTYPE H_IASetIndexBuffer(Ctx* c, ID3D11Buffer* b, DXGI_FORMAT f, UINT o) {
  Shadow* sh = ShadowOf(c);
  bool same = sh && sh->ib == b && sh->ibFormat == static_cast<UINT>(f) && sh->ibOffset == o;
  if (sh) {
    sh->ib = b;
    sh->ibFormat = f;
    sh->ibOffset = o;
  }
  DISPATCH(kIB, same, ([&] {
             ID3D11Buffer* got = nullptr;
             DXGI_FORMAT gf = DXGI_FORMAT_UNKNOWN;
             UINT go = 0;
             c->IAGetIndexBuffer(&got, &gf, &go);
             bool ok = got == b && gf == f && go == o;
             if (got) got->Release();
             return ok;
           }()),
           ORIG(IASetIndexBuffer)(c, b, f, o));
}

#define SHADER_HOOK(NAME, TYPE, FIELD, OP, GET)                                                    \
  void STDMETHODCALLTYPE H_##NAME(Ctx* c, TYPE* sh_, ID3D11ClassInstance* const* ci, UINT nci) { \
    Shadow* sh = ShadowOf(c);                                                                      \
    bool same = sh && nci == 0 && sh->FIELD == sh_;                                                \
    if (sh) sh->FIELD = nci == 0 ? static_cast<void*>(sh_) : kUnknown;                            \
    DISPATCH(OP, same, ([&] {                                                                      \
               TYPE* got = nullptr;                                                                \
               UINT gn = 0;                                                                        \
               c->GET(&got, nullptr, &gn);                                                         \
               bool ok = got == sh_ && gn == 0;                                                    \
               if (got) got->Release();                                                            \
               return ok;                                                                          \
             }()),                                                                                 \
             ORIG(NAME)(c, sh_, ci, nci));                                                         \
  }
SHADER_HOOK(VSSetShader, ID3D11VertexShader, vs, kVS, VSGetShader)
SHADER_HOOK(PSSetShader, ID3D11PixelShader, ps, kPS, PSGetShader)

void STDMETHODCALLTYPE H_IASetInputLayout(Ctx* c, ID3D11InputLayout* l) {
  Shadow* sh = ShadowOf(c);
  bool same = sh && sh->il == l;
  if (sh) sh->il = l;
  DISPATCH(kIL, same, ([&] {
             ID3D11InputLayout* got = nullptr;
             c->IAGetInputLayout(&got);
             bool ok = got == l;
             if (got) got->Release();
             return ok;
           }()),
           ORIG(IASetInputLayout)(c, l));
}

void STDMETHODCALLTYPE H_IASetPrimitiveTopology(Ctx* c, D3D11_PRIMITIVE_TOPOLOGY t) {
  Shadow* sh = ShadowOf(c);
  bool same = sh && sh->topo == static_cast<UINT>(t);
  if (sh) sh->topo = t;
  DISPATCH(kTopo, same, ([&] {
             D3D11_PRIMITIVE_TOPOLOGY got = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
             c->IAGetPrimitiveTopology(&got);
             return got == t;
           }()),
           ORIG(IASetPrimitiveTopology)(c, t));
}

void STDMETHODCALLTYPE H_OMSetBlendState(Ctx* c, ID3D11BlendState* b, const FLOAT f[4], UINT mask) {
  Shadow* sh = ShadowOf(c);
  float ff[4] = {1, 1, 1, 1};
  if (f) memcpy(ff, f, sizeof(ff));
  bool same = sh && sh->blend == b && memcmp(sh->blendFactor, ff, sizeof(ff)) == 0 && sh->sampleMask == mask;
  if (sh) {
    sh->blend = b;
    memcpy(sh->blendFactor, ff, sizeof(ff));
    sh->sampleMask = mask;
  }
  DISPATCH(kBlend, same, ([&] {
             ID3D11BlendState* got = nullptr;
             float gf[4] = {};
             UINT gm = 0;
             c->OMGetBlendState(&got, gf, &gm);
             bool ok = got == b && memcmp(gf, ff, sizeof(ff)) == 0 && gm == mask;
             if (got) got->Release();
             return ok;
           }()),
           ORIG(OMSetBlendState)(c, b, f, mask));
}

void STDMETHODCALLTYPE H_OMSetDepthStencilState(Ctx* c, ID3D11DepthStencilState* d, UINT ref) {
  // d3d11 keeps only the low 8 bits of the stencil reference (stencil
  // buffers are 8 bit): 0xFFFFFFFF and 0xFF are the same setting.
  const UINT ref8 = ref & 0xFF;
  Shadow* sh = ShadowOf(c);
  bool same = sh && sh->depth == d && sh->stencilRef == ref8;
  if (sh) {
    sh->depth = d;
    sh->stencilRef = ref8;
  }
  DISPATCH(kDepth, same, ([&] {
             ID3D11DepthStencilState* got = nullptr;
             UINT gr = 0;
             c->OMGetDepthStencilState(&got, &gr);
             bool ok = got == d && (gr & 0xFF) == ref8;
             if (!ok && g_depthSamples.fetch_add(1) < 8) {
               char line[200];
               snprintf(line, sizeof(line), "depth mismatch: set %p ref %u, d3d11 has %p ref %u, thread %lu, rewrites %llu",
                        static_cast<void*>(d), ref, static_cast<void*>(got), gr, GetCurrentThreadId(),
                        static_cast<unsigned long long>(g_rewrites.load()));
               std::lock_guard<std::mutex> lock(g_sampleMutex);
               g_samples.push_back(line);
             }
             if (got) got->Release();
             return ok;
           }()),
           ORIG(OMSetDepthStencilState)(c, d, ref));
}

void STDMETHODCALLTYPE H_RSSetState(Ctx* c, ID3D11RasterizerState* r) {
  Shadow* sh = ShadowOf(c);
  bool same = sh && sh->rs == r;
  if (sh) sh->rs = r;
  DISPATCH(kRS, same, ([&] {
             ID3D11RasterizerState* got = nullptr;
             c->RSGetState(&got);
             bool ok = got == r;
             if (got) got->Release();
             return ok;
           }()),
           ORIG(RSSetState)(c, r));
}

// Draws are only counted.
void STDMETHODCALLTYPE H_DrawIndexed(Ctx* c, UINT a, UINT b, INT d) {
  MyCounters()->draws++;
  ORIG(DrawIndexed)(c, a, b, d);
}
void STDMETHODCALLTYPE H_Draw(Ctx* c, UINT a, UINT b) {
  MyCounters()->draws++;
  ORIG(Draw)(c, a, b);
}
void STDMETHODCALLTYPE H_DrawIndexedInstanced(Ctx* c, UINT a, UINT b, UINT d, INT e, UINT f) {
  MyCounters()->draws++;
  ORIG(DrawIndexedInstanced)(c, a, b, d, e, f);
}
void STDMETHODCALLTYPE H_DrawInstanced(Ctx* c, UINT a, UINT b, UINT d, UINT e) {
  MyCounters()->draws++;
  ORIG(DrawInstanced)(c, a, b, d, e);
}

// Invalidations. Binding a resource for writing (render target, UAV, stream
// output) makes d3d11 silently unbind it from every input slot: shader
// resources, constant, vertex and index buffers. All input shadows go.
void STDMETHODCALLTYPE H_OMSetRenderTargets(Ctx* c, UINT n, ID3D11RenderTargetView* const* r,
                                            ID3D11DepthStencilView* d) {
  if (Shadow* sh = ShadowOf(c)) sh->ForgetInputs();
  ORIG(OMSetRenderTargets)(c, n, r, d);
}
void STDMETHODCALLTYPE H_OMSetRenderTargetsAndUnorderedAccessViews(
    Ctx* c, UINT n, ID3D11RenderTargetView* const* r, ID3D11DepthStencilView* d, UINT us, UINT un,
    ID3D11UnorderedAccessView* const* u, const UINT* ic) {
  if (Shadow* sh = ShadowOf(c)) sh->ForgetInputs();
  ORIG(OMSetRenderTargetsAndUnorderedAccessViews)(c, n, r, d, us, un, u, ic);
}
void STDMETHODCALLTYPE H_CSSetUnorderedAccessViews(Ctx* c, UINT s, UINT n, ID3D11UnorderedAccessView* const* u,
                                                   const UINT* ic) {
  if (Shadow* sh = ShadowOf(c)) sh->ForgetInputs();
  ORIG(CSSetUnorderedAccessViews)(c, s, n, u, ic);
}
void STDMETHODCALLTYPE H_SOSetTargets(Ctx* c, UINT n, ID3D11Buffer* const* b, const UINT* o) {
  if (Shadow* sh = ShadowOf(c)) sh->ForgetInputs();
  ORIG(SOSetTargets)(c, n, b, o);
}
void STDMETHODCALLTYPE H_ClearState(Ctx* c) {
  MyCounters()->resets++;
  if (Shadow* sh = ShadowOf(c)) sh->ForgetAll();
  ORIG(ClearState)(c);
}
void STDMETHODCALLTYPE H_ExecuteCommandList(Ctx* c, ID3D11CommandList* l, BOOL restore) {
  MyCounters()->resets++;
  if (Shadow* sh = ShadowOf(c)) sh->ForgetAll();
  ORIG(ExecuteCommandList)(c, l, restore);
}
HRESULT STDMETHODCALLTYPE H_FinishCommandList(Ctx* c, BOOL restore, ID3D11CommandList** l) {
  if (Shadow* sh = ShadowOf(c)) sh->ForgetAll();
  return ORIG(FinishCommandList)(c, restore, l);
}
void STDMETHODCALLTYPE H_SwapDeviceContextState(Ctx* c, ID3DDeviceContextState* s, ID3DDeviceContextState** p) {
  MyCounters()->resets++;
  if (Shadow* sh = ShadowOf(c)) sh->ForgetAll();
  ORIG(SwapDeviceContextState)(c, s, p);
  if (Shadow* sh = ShadowOf(c)) sh->ForgetAll();
}
void STDMETHODCALLTYPE H_VSSetConstantBuffers1(Ctx* c, UINT s, UINT n, ID3D11Buffer* const* b,
                                               const UINT* f, const UINT* k) {
  if (Shadow* sh = ShadowOf(c)) Shadow::Forget(sh->vsCb);
  ORIG(VSSetConstantBuffers1)(c, s, n, b, f, k);
}
void STDMETHODCALLTYPE H_PSSetConstantBuffers1(Ctx* c, UINT s, UINT n, ID3D11Buffer* const* b,
                                               const UINT* f, const UINT* k) {
  if (Shadow* sh = ShadowOf(c)) Shadow::Forget(sh->psCb);
  ORIG(PSSetConstantBuffers1)(c, s, n, b, f, k);
}

void* const kHooks[kSlotCount] = {
    &H_VSSetConstantBuffers, &H_PSSetShaderResources, &H_PSSetShader, &H_PSSetSamplers, &H_VSSetShader,
    &H_DrawIndexed, &H_Draw, &H_PSSetConstantBuffers, &H_IASetInputLayout, &H_IASetVertexBuffers,
    &H_IASetIndexBuffer, &H_DrawIndexedInstanced, &H_DrawInstanced, &H_IASetPrimitiveTopology,
    &H_VSSetShaderResources, &H_VSSetSamplers, &H_OMSetRenderTargets,
    &H_OMSetRenderTargetsAndUnorderedAccessViews, &H_OMSetBlendState, &H_OMSetDepthStencilState,
    &H_RSSetState, &H_CSSetUnorderedAccessViews, &H_ExecuteCommandList, &H_ClearState,
    &H_VSSetConstantBuffers1, &H_PSSetConstantBuffers1, &H_SwapDeviceContextState, &H_SOSetTargets,
    &H_FinishCommandList};

// ---- installation -----------------------------------------------------------

// The immediate context's vtable lives inside the context object (heap) and
// d3d11.dll rewrites it at runtime (e.g. to switch between its locked and
// unlocked implementations), dropping our pointers. A refresher thread puts
// the hooks back every millisecond, each time taking whatever d3d11 wrote as
// the new original, so calls always end in the implementation d3d11 chose.
void RestoreDrawSlot();
extern void** g_rendererDrawSlot;
extern std::atomic<bool> g_captured;
int g_slot[kSlotCount];
HANDLE g_refresher = nullptr;
std::atomic<bool> g_stopRefresher{false};
std::atomic<uint64_t> g_reverts{0};

std::atomic<uint64_t> g_rewrites{0}, g_variantSwitches{0};

// false: the refresher keeps d3d11's own pointers in the table (no hook
// overhead at all); true: hooks are (re)applied.
std::atomic<bool> g_hooksWanted{true};

// [DLSS] ReplayLean (fixation_depth.h MaskKeep): context calls other than OMSetRenderTargets* that can change what is bound
// to the output merger, counted after the call by the payload's standing hooks in those slots (split_filter.h:
// ClearState, ExecuteCommandList, SwapDeviceContextState; asub_grid.h: CSSetUnorderedAccessViews). g_csUavHook: that last
// hook (asub_grid.h is included later), so a pass can tell a slot whose hook counts here from any other entry.
inline std::atomic<uint64_t> g_omTouch{0};
inline void OmTouched() { g_omTouch.fetch_add(1, std::memory_order_relaxed); }
// The same mark by the one thread that also reads it (`reader`: the caller is the render thread), without a lock ([D3D] HookLean, kHlLocks).
inline std::atomic<uint64_t> g_omTouchOwn{0};
inline void OmTouched(bool reader) {
  if (reader) g_omTouchOwn.store(g_omTouchOwn.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
  else OmTouched();
}
inline uint64_t OmTouches() { return g_omTouch.load(std::memory_order_relaxed) + g_omTouchOwn.load(std::memory_order_relaxed); }  // both only grow
inline void* g_csUavHook = nullptr;
// The upload capture of the empty terrain items (asub_grid.h H_TpUpdate): in the UpdateSubresource entry at every pass
// while [D3D] EmptyItemSkip is on, unless another hook of ours is on top. It never forwards to a hook of ours (ArmUpload
// takes d3d11's entries only), so another part may put its hook over it for a pass and forward to it.
inline void* g_upCaptureHook = nullptr;
// d3d11 changed its table under a hook that lies over the capture: what the capture forwards to is the new entry (asub_grid.h).
// False: another program's.
inline bool (*g_upCaptureOver)(void* cur) = nullptr;

// R48: p is code of this payload image (any hook of ours). A module that puts
// its hook back into a context-table slot "taking whatever is there as
// d3d11's entry" must not take another hook of ours: if that hook already
// forwards to ours, the two then forward to each other until the stack runs
// out (R47's split filter crash; DCS gone without a crash report). The image
// range is read once from the PE header (no loader call per check).
inline bool InPayload(const void* p) {
  static uintptr_t lo = 0, hi = 0;
  if (!hi) {
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&InPayload), &self) ||
        !self)
      return false;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(self);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const uint8_t*>(self) + dos->e_lfanew);
    lo = reinterpret_cast<uintptr_t>(self);
    hi = lo + nt->OptionalHeader.SizeOfImage;
  }
  const uintptr_t a = reinterpret_cast<uintptr_t>(p);
  return a >= lo && a < hi;
}

// r2-nodlss5: the SYSTEM d3d11.dll, by its full path. GetModuleHandleW(L"d3d11.dll") returns the first module of that
// base name, and a game folder can hold another one: the user's flight PC has DCS\bin\d3d11.dll ("SCSKiller D3D12
// proxy", a third-party file). Loaded before the system's (the route without Cheeky), every d3d11 entry of DCS's
// context was "not d3d11's own": every early-shaders arm and every R47 tone-map toggle point was left out (the colour
// pass's tone map then went past its hook after a d3d11 toggle). Null until the system d3d11.dll is loaded.
inline HMODULE SystemD3d11() {
  static HMODULE cached = nullptr;
  if (cached) return cached;
  wchar_t sys[MAX_PATH + 16] = {};
  const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
  if (!n || n >= MAX_PATH) return nullptr;
  wcscat_s(sys, L"\\d3d11.dll");
  cached = GetModuleHandleW(sys);
  return cached;
}
// The module GetModuleHandleW(L"d3d11.dll") names when it is not the system's (diagnostics), else null.
inline HMODULE ShadowingD3d11() {
  const HMODULE byName = GetModuleHandleW(L"d3d11.dll");
  return byName && byName != SystemD3d11() ? byName : nullptr;
}
// F1: d3d11's own entry: fixation_depth.h's InD3d11 once registered (it also counts the submit thread's private-table
// stubs), else the system d3d11.dll's image.
inline bool (*g_inD3d11)(const void* p) = nullptr;
inline bool InSystemD3d11Image(const void* p) {
  static uintptr_t lo = 0, hi = 0;
  if (!lo) {
    const HMODULE d3d = SystemD3d11();
    if (!d3d) return false;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(d3d);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const uint8_t*>(d3d) + dos->e_lfanew);
    hi = reinterpret_cast<uintptr_t>(d3d) + nt->OptionalHeader.SizeOfImage;
    lo = reinterpret_cast<uintptr_t>(d3d);
  }
  const uintptr_t a = reinterpret_cast<uintptr_t>(p);
  return a >= lo && a < hi;
}
// #62: whether an entry lies in the module that holds the table itself: a device proxy's class vtable and its own functions (d3d_proxy.h). d3d11's
// table of DCS's context is heap memory: never. The last table's module is remembered (one per thread; asked for foreign entries only).
inline bool OfTableModule(void* const* slot, const void* entry) {
  thread_local uintptr_t page = 0, lo = 0, hi = 0;
  const uintptr_t at = reinterpret_cast<uintptr_t>(slot) & ~uintptr_t{4095};
  if (at != page) {
    MEMORY_BASIC_INFORMATION m{};
    lo = hi = 0;
    if (VirtualQuery(slot, &m, sizeof(m)) && m.Type == MEM_IMAGE) {
      const auto* const base = static_cast<const uint8_t*>(m.AllocationBase);
      lo = reinterpret_cast<uintptr_t>(base);
      hi = lo + reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew)->OptionalHeader.SizeOfImage;
    }
    page = at;
  }
  const uintptr_t a = reinterpret_cast<uintptr_t>(entry);
  return a >= lo && a < hi;
}
// F1: an entry a re-arm may take as d3d11's original: d3d11's own, or the very entry seen when the hook first went in
// (a device proxy's, e.g. ReShade's wrapper). Any other (a hook another program put in after ours, which may hold ours
// as its original) is refused: adopting it and writing ours on top makes the two forward to each other until the
// stack runs out.
inline bool AdoptableOrig(const void* cur, const void* seenAtInstall) {
  if (!cur) return false;
  if (seenAtInstall && cur == seenAtInstall) return true;
  const auto in = g_inD3d11;
  return in ? in(cur) : InSystemD3d11Image(cur);
}
// Our entries outside this image: empty_skip_watch.h's thunks (MakeThunks). No other program's.
inline uintptr_t g_ownPage = 0;  // 4 KB
inline bool OursOutside(const void* p) { return g_ownPage && reinterpret_cast<uintptr_t>(p) - g_ownPage < 4096; }
// Two entries we hook are none of those d3d11 writes again (below): Flush, and SwapDeviceContextState itself. Those are one function in the table of every
// immediate context, WARP or hardware, with d3d11's lock or without, so a device of our own has them. Asked there first: an entry that changes with the
// lock is one of the others. Null: another slot, or not to be had; under the submit thread too, whose stubs stand for d3d11's entries (d3d11_submit.h).
inline void* FixedEntry(int slot) {
  struct Fixed {
    int slot[2] = {DcsQv_ContextSlot("Flush"), DcsQv_ContextSlot("SwapDeviceContextState")};
    void* entry[2] = {};
    void Read() {
      const HMODULE d3d = SystemD3d11();
      const auto create = d3d ? reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(GetProcAddress(d3d, "D3D11CreateDevice")) : nullptr;
      ID3D11Device* dev = nullptr;
      ID3D11DeviceContext* c = nullptr;
      ID3D11Multithread* lock = nullptr;
      if (create && SUCCEEDED(create(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &c)) &&
          SUCCEEDED(c->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&lock)))) {
        void** const vt = *reinterpret_cast<void***>(c);
        void* const was[2] = {vt[slot[0]], vt[slot[1]]};
        lock->SetMultithreadProtected(!lock->GetMultithreadProtected());
        D3D11_PRIMITIVE_TOPOLOGY t;
        c->IAGetPrimitiveTopology(&t);
        for (int i = 0; i < 2; ++i)
          if (vt[slot[i]] == was[i] && InSystemD3d11Image(was[i])) entry[i] = was[i];
      }
      if (lock) lock->Release();
      if (c) c->Release();
      if (dev) dev->Release();
    }
  };
  static Fixed f;
  if (slot < 0 || (slot != f.slot[0] && slot != f.slot[1]) || d3dsub::Installed()) return nullptr;
  static const bool read = (f.Read(), true);
  return read && slot == f.slot[0] ? f.entry[0] : f.entry[1];
}
// d3d11 writes its table of the immediate context again when another context state goes in and back (what is bound stays); the first call after
// that, a getter too, puts the final entries in (split_filter.h). On the thread that uses the context. past: not through the table's own swap entry, so
// that no hook of it runs, ours neither. False: not done.
inline bool HaveTableWritten(ID3D11DeviceContext* c, bool past) {
  using SwapFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*, ID3DDeviceContextState*, ID3DDeviceContextState**);
  const auto direct = past ? reinterpret_cast<SwapFn>(FixedEntry(DcsQv_ContextSlot("SwapDeviceContextState"))) : nullptr;
  if (past && !direct) return false;
  ID3D11DeviceContext1* c1 = nullptr;
  ID3D11Device* dev = nullptr;
  ID3D11Device1* d1 = nullptr;
  ID3DDeviceContextState *other = nullptr, *was = nullptr;
  c->GetDevice(&dev);
  if (dev && c->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE && SUCCEEDED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1))) &&
      SUCCEEDED(dev->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&d1)))) {
    const D3D_FEATURE_LEVEL level = dev->GetFeatureLevel();
    const UINT flags = dev->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
    if (SUCCEEDED(d1->CreateDeviceContextState(flags, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device1), nullptr, &other)) && other) {
      const auto swap = [&](ID3DDeviceContextState* in, ID3DDeviceContextState** out) {
        if (direct) direct(c1, in, out);
        else c1->SwapDeviceContextState(in, out);
      };
      swap(other, &was);
      if (was) swap(was, nullptr);  // null: a hook of the swap did not let it through
      D3D11_PRIMITIVE_TOPOLOGY t;
      c->IAGetPrimitiveTopology(&t);
    }
  }
  const bool done = was != nullptr;
  if (was) was->Release();
  if (other) other->Release();
  if (d1) d1->Release();
  if (c1) c1->Release();
  if (dev) dev->Release();
  return done;
}
// d3d11's own entry of a slot, when nobody has it any more. Read right after a rewrite that no hook saw: a program that hooks the swap may put its other
// hooks back within it. Then once through the table, for the hooks of the swap: ours go back in and the split filter's record of DCS's states begins anew.
// Null: not to be had. Not tried for ever, a rewrite costs.
inline std::atomic<int> g_entryMissed{0};
constexpr int kEntryTries = 8;
inline void* EntryFromD3d11(ID3D11DeviceContext* c, int slot) {
  if (slot < 0 || g_entryMissed.load(std::memory_order_relaxed) >= kEntryTries) return nullptr;
  void* e = FixedEntry(slot);
  if (!e) {
    void** const vt = *reinterpret_cast<void***>(c);
    if (HaveTableWritten(c, true)) e = vt[slot];
    HaveTableWritten(c, false);
    if (!e) e = vt[slot];
    if (!AdoptableOrig(e, nullptr)) e = nullptr;
  }
  if (!e) g_entryMissed.fetch_add(1, std::memory_order_relaxed);
  return e;
}
// #62: where a hook of ours forwards to. Ours went in over another program's hook, and that program, its hook gone, put it back over ours: it holds ours
// as its original now, and ours still holds it. The sign: ours runs while its slot shows the very entry it forwards to. Nobody knows d3d11's own entry
// any more, so d3d11 is asked for it and the call goes there; our hooks go back in as after any rewrite of d3d11's, the program's when it looks
// again. Null: no entry of d3d11's to be had (the call ends here; forwarding it would run the stack out).
inline std::atomic<uint64_t> g_loopsOpened{0};
__declspec(noinline) inline void* OpenLoop(ID3D11DeviceContext* c, void** slot, void* volatile* orig) {
  thread_local bool busy = false;
  void* const theirs = *orig;
  if (InPayload(theirs) || OursOutside(theirs) || AdoptableOrig(theirs, nullptr) || OfTableModule(slot, theirs)) return theirs;  // a late call: ours is out already
  const ptrdiff_t k = slot - *reinterpret_cast<void***>(c);
  if (k < 0 || k > 1024) return nullptr;  // another context's table: ours is not in it
  void* own = nullptr;
  if (!busy) {
    busy = true;
    own = EntryFromD3d11(c, static_cast<int>(k));
    busy = false;
  } else {
    own = FixedEntry(static_cast<int>(k));  // the swap of that very rewrite, itself in such a loop
  }
  if (AdoptableOrig(*orig, nullptr)) own = *orig;  // ours went back in meanwhile
  if (!own) return nullptr;
  g_loopsOpened.fetch_add(1, std::memory_order_relaxed);
  return *orig = own;
}
inline void* Onward(ID3D11DeviceContext* c, void** slot, void* volatile* orig) {
  void* const to = *orig;
  return *slot != to ? to : OpenLoop(c, slot, orig);
}
// #62: "seen" is the last entry adopted. A program that hooked the slot before us is seen at install; once d3d11 rewrote
// the table and its own entry was adopted, that program may hook again and now hold our hook as its original, so its
// entry is refused from then on. (A device proxy's table is never rewritten: its entry stays the one seen.)
// While ours is in the slot, no other program's entry counts as seen (SeenWhileIn): one found there went in over ours and
// holds it as its original, the very entry ours had gone over included (a program that finds its hook gone and puts it back
// at once). When ours gives the slot back itself, the entry it puts there is the one seen again.
inline void* const kOverOurs = reinterpret_cast<void*>(uintptr_t{1});  // equals no entry
inline std::atomic<uint64_t> g_foreignRearmRefused{0};  // F1: re-arms refused over a foreign entry (all modules)
// F1 for hooks armed again and again (no separate install): the first arm's entry is the one seen at install (kept
// in `seen`); true when cur may be taken as the original, else counted.
inline void* SeenWhileIn(void* const* slot, void* cur) {
  return AdoptableOrig(cur, nullptr) || OursOutside(cur) || OfTableModule(slot, cur) ? cur : kOverOurs;
}
inline bool AdoptOnArm(void* cur, void*& seen, void* const* slot) {
  if (!seen) seen = cur;
  if (AdoptableOrig(cur, seen)) {
    seen = SeenWhileIn(slot, cur);  // #62: the last entry adopted, not the first
    return true;
  }
  g_foreignRearmRefused.fetch_add(1, std::memory_order_relaxed);
  return false;
}
// #62, for the hooks that go in for a part of the frame over whatever is in the slot, and out again. Another program's hook is chained over, so that
// both work. But when that program hooks once more while ours is in, it takes ours as its original, and stays in the table when ours goes out; the next
// time ours goes over it, and each call goes from one to the other until the stack runs out. Its entry alone does not tell which of the two it is, and
// refusing it would switch a lever off beside a harmless program. So a call that comes back into our hook out of the very entry it was forwarded to
// goes to d3d11's: the other program had its turn.
struct Under {
  static constexpr int kDeep = 16;  // as often as this in a row it is no call of the other program's own
  void* own = nullptr;              // d3d11's entry seen last in the slot
  bool foreign = false;             // what ours forwards to is another program's
  void Take(void* cur) {            // cur becomes the original
    foreign = false;
    if (AdoptableOrig(cur, nullptr)) own = cur;
    else foreign = !InPayload(cur) && !OursOutside(cur);
  }
  // inside: how many calls of this hook wait on this thread for the entry they were forwarded to. Null: on as usual.
  void* CameBack(ID3D11DeviceContext* c, int slot, int inside) {
    if (!foreign || !inside) return nullptr;
    if (!own && inside >= kDeep) own = EntryFromD3d11(c, slot);
    return own;
  }
  // Ours goes out: who still comes to it does so through the other program's hook, which had its turn.
  void* Rest(void* orig) const { return foreign && own ? own : orig; }
};
struct Below {  // around the forward
  uint8_t* n = nullptr;
  Below(const Under& u, uint8_t& count) {
    if (u.foreign && count < 255) n = &count, ++count;
  }
  ~Below() { if (n) --*n; }
  Below(const Below&) = delete;
  Below& operator=(const Below&) = delete;
};

// One pointer write; false when the page refused it (made read-only again by another writer meanwhile).
bool WritePointerSeh(void** slot, void* value) {
  __try {
    InterlockedExchangePointer(slot, value);
    return true;
  } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
    return false;
  }
}

// R146: the protect / write / restore path, one writer of this payload at a time. Under a device proxy
// (ReShade: d3d_proxy.h) DCS's context table is the wrapper's class vtable in the proxy's read-only image data,
// and two writers on one page (the split filter's re-hook on the render thread, chain fast's 1 s re-arm on the
// worker) could restore the protection between the other's protect and its write: an access violation.
SRWLOCK g_protectLock = SRWLOCK_INIT;
std::atomic<uint64_t> g_protectWrites{0}, g_protectRetries{0};

// rt-audit 2026-12-05 A_RENDERTHREAD.md lever 2 ([D3D] RtLeanOff bit 16 holds it off, live): the in-pass arms of
// early_shaders, w1_water, chain_fast, asub_grid, shader_fast and split_filter write table slots hundreds of times
// per frame, and every write asked VirtualQuery first (a system call, ~1.5 us: ZwQueryVirtualMemory 1.4 % of the
// F-14B cockpit's render thread). Each thread now remembers the last two regions VirtualQuery found plainly
// writable (PAGE_READWRITE / PAGE_EXECUTE_READWRITE, committed, no guard; fixation_depth.h FdWriteSlot has done the
// same since 2026-10) and writes a slot inside one directly. Protection can change under a remembered region (a proxy's
// page made writable for a moment by this payload's protect path, another module's VirtualProtect, a freed context):
// the only stale answer that matters is "writable" for a page that no longer is, and that write faults inside
// WritePointerSeh, which forgets the region and takes the checked path below, as before. A page that became writable
// is simply found by the checked path. A guard or write-copy region is never remembered (asked every time, as before).
// REVIEW_R7 #3: only MEM_PRIVATE regions are remembered (the heap of DCS's immediate context, the case that matters).
// An image page (a proxy's vtable in its module's data, made writable for a moment by another thread's protect path)
// is asked every time: a remembered one would let the next write fault first-chance, and that access violation would
// pass every vectored handler of the process (crash reporters, overlays) before WritePointerSeh caught it.
// Per thread: no lock, no shared state (the render thread and chain fast's 1 s re-arm on a worker both write).
constexpr uint32_t kLeanTableWrite = 16;
std::atomic<bool> g_tableWriteCache{true};
qvbusy::LaneCount g_tableWrites;          // all writes (render thread and worker)
std::atomic<uint64_t> g_tableQueries{0};  // writes that asked VirtualQuery
struct RwRegion {
  uintptr_t base = 0, end = 0;
};
thread_local RwRegion t_rw[2];
thread_local uint32_t t_rwNext = 0;
thread_local uint64_t t_tableQueries = 0;  // this thread's (the offline test reads it; other threads may write tables meanwhile)

// Writes one vtable entry. DCS's immediate context keeps its table on the
// heap (writable), other contexts may point into d3d11.dll's read-only data
// (or a device proxy's: d3d_proxy.h).
void WriteTablePointer(void** slot, void* value) {
  g_tableWrites.Add(HookLean(kHlLocks));
  const uintptr_t a = reinterpret_cast<uintptr_t>(slot);
  const bool cache = g_tableWriteCache.load(std::memory_order_relaxed);
  if (cache)
    for (RwRegion& r : t_rw)
      if (a >= r.base && a + sizeof(void*) <= r.end) {
        if (WritePointerSeh(slot, value)) return;
        r = RwRegion();  // no longer writable: the checked path
        break;
      }
  MEMORY_BASIC_INFORMATION mbi{};
  g_tableQueries.fetch_add(1, std::memory_order_relaxed);
  ++t_tableQueries;
  if (VirtualQuery(slot, &mbi, sizeof(mbi)) &&
      (mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY)) &&
      WritePointerSeh(slot, value)) {
    if (cache && mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE &&
        (mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) && !(mbi.Protect & PAGE_GUARD)) {
      const uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
      t_rw[t_rwNext++ & 1] = RwRegion{base, base + mbi.RegionSize};
    }
    return;
  }
  AcquireSRWLockExclusive(&g_protectLock);
  for (int attempt = 0; attempt < 4; ++attempt) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) break;
    const bool ok = WritePointerSeh(slot, value);
    VirtualProtect(slot, sizeof(void*), old, &old);
    g_protectWrites.fetch_add(1, std::memory_order_relaxed);
    if (ok) break;
    g_protectRetries.fetch_add(1, std::memory_order_relaxed);  // another module restored it under us: again
  }
  ReleaseSRWLockExclusive(&g_protectLock);
}

void Repatch(int v);

void Withdraw(int v) {
  void** vt = g_vtbl[v];
  for (int i = 0; i < kSlotCount; ++i)
    if (vt[g_slot[i]] == kHooks[i]) WriteTablePointer(&vt[g_slot[i]], g_origs[v][i]);
}

// A context can be destroyed while the refresher runs (tests, device loss):
// a fault stops the refresher instead of the process.
bool SafeRefresh(bool want) {
  __try {
    int n = g_vtblCount.load(std::memory_order_acquire);
    for (int v = 0; v < n; ++v) want ? Repatch(v) : Withdraw(v);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

void Repatch(int v) {
  void** vt = g_vtbl[v];
  bool reverted = false;
  for (int i = 0; i < kSlotCount; ++i)
    if (vt[g_slot[i]] != kHooks[i]) reverted = true;
  if (!reverted) return;
  // Calls made while our pointers were gone were not seen: every shadow of
  // this context is stale. Forget them before the hooks are back, so no
  // hooked call can compare against an outdated binding.
  g_rewrites.fetch_add(1, std::memory_order_relaxed);
  int nctx = g_ctxCount.load(std::memory_order_acquire);
  for (int k = 0; k < nctx; ++k)
    if (*static_cast<void***>(g_ctx[k].ctx) == vt) g_ctx[k].shadow->ForgetAll();
  MemoryBarrier();
  for (int i = 0; i < kSlotCount; ++i) {
    void* cur = vt[g_slot[i]];
    if (cur == kHooks[i]) continue;
    if (cur != g_origs[v][i]) g_variantSwitches.fetch_add(1, std::memory_order_relaxed);
    g_origs[v][i] = cur;
    WriteTablePointer(&vt[g_slot[i]], kHooks[i]);
    g_reverts.fetch_add(1, std::memory_order_relaxed);
  }
}

DWORD WINAPI Refresher(void*) {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
  HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  while (!g_stopRefresher.load()) {
    if (!SafeRefresh(g_hooksWanted.load())) {
      Log("d3d meter: context table no longer accessible; refresher stopped");
      break;
    }
    if (timer) {
      LARGE_INTEGER due;
      due.QuadPart = -10000;  // 1 ms
      SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
      WaitForSingleObject(timer, 100);
    } else {
      Sleep(1);
    }
  }
  if (timer) CloseHandle(timer);
  return 0;
}

// Puts d3d11's own pointers back (payload stop / hot reload).
void Uninstall() {
  g_stopRefresher = true;
  if (g_refresher) {
    WaitForSingleObject(g_refresher, 1000);
    CloseHandle(g_refresher);
    g_refresher = nullptr;
  }
  // Under SEH, as the refresher does: it stops exactly when the context
  // table became inaccessible, and a plain Withdraw then faulted here.
  if (!SafeRefresh(false)) Log("d3d meter: context table not accessible at unload; left as is");
  g_vtblCount = 0;
  if (g_rendererDrawSlot && !g_captured.load()) RestoreDrawSlot();
}

bool PatchVtable(void** vtbl) {
  int n = g_vtblCount.load();
  for (int i = 0; i < n; ++i)
    if (g_vtbl[i] == vtbl) return true;
  if (n >= kMaxVtables) return false;
  int slots[kSlotCount];
  for (int i = 0; i < kSlotCount; ++i) {
    slots[i] = DcsQv_ContextSlot(kSlotNames[i]);
    if (slots[i] < 0) {
      Log("d3d meter: unknown vtable slot %s", kSlotNames[i]);
      return false;
    }
  }
  for (int i = 0; i < kSlotCount; ++i) {
    // Drop registry entries an older payload made for this vtable, so the
    // loader never writes its stale originals over d3d11's live table.
    if (g_api) g_api->restore(&vtbl[slots[i]]);
    g_slot[i] = slots[i];
    g_origs[n][i] = vtbl[slots[i]];
  }
  g_vtbl[n] = vtbl;
  g_vtblCount.store(n + 1, std::memory_order_release);  // originals visible before any hook runs
  Repatch(n);
  if (!g_refresher) {
    g_stopRefresher = false;
    g_refresher = CreateThread(nullptr, 0, qvexit::Thread<Refresher>, nullptr, 0, nullptr);
  }
  Log("d3d meter: patched context vtable %p", vtbl);
  return true;
}

// Address of d3d11.dll's PSSetShaderResources implementation, read from a
// private device: every context vtable of any device points to it.
void* ReferenceImpl() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION,
                               &dev, nullptr, &ctx)))
    return nullptr;
  const int slot = DcsQv_ContextSlot("PSSetShaderResources");
  void* impl = (*reinterpret_cast<void***>(ctx))[slot];
  // f7 [D3D] SubmitThread: a context under the private table lists a stub; d3d11's own entry is in its in-object table
  if (d3dsub::IsBase(impl) && d3dsub::g_obj) impl = d3dsub::g_obj[slot];
  ctx->Release();
  dev->Release();
  return impl;
}

bool LooksLikeContext(void* p, void* impl) {
  __try {
    if (!p || reinterpret_cast<uintptr_t>(p) & 7) return false;
    void** vt = *reinterpret_cast<void***>(p);
    if (!vt || reinterpret_cast<uintptr_t>(vt) & 7) return false;
    const int slot = DcsQv_ContextSlot("PSSetShaderResources");
    if (vt[slot] == impl) return true;
    // f7 [D3D] SubmitThread: the private table's stub stands for d3d11's entry (d3d11_submit.h IsBase)
    // (Install forces d3d11's multithread protection on, which swaps in the protected entry set: compared by module, not by address)
    return d3dsub::IsBase(vt[slot]) && d3dsub::Installed() && d3dsub::g_obj && (d3dsub::g_obj[slot] == impl || d3dsub::InD3d11(d3dsub::g_obj[slot]));
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

void* ReadPtr(const void* at) {
  __try {
    return *reinterpret_cast<void* const*>(at);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return nullptr;
  }
}

// DCS's immediate context is DX11Renderer+0x30 (dx11backend). The renderer
// is heap allocated with no global pointer, so its virtual draw() is hooked
// once through the exported DX11Renderer vtable: the first draw call hands us
// `this`, the meter is installed on its context and the slot is restored.
constexpr size_t kRendererContext = 0x30;
using RendererDrawFn = void(__fastcall*)(void* self, int, void*, int, int, int, int, const char*);
RendererDrawFn g_rendererDraw = nullptr;
void** g_rendererDrawSlot = nullptr;
void* g_impl = nullptr;
std::atomic<bool> g_captured{false};

void RestoreDrawSlot() { UnhookSlot(g_rendererDrawSlot, reinterpret_cast<void*>(g_rendererDraw)); }

// Names the module an address belongs to ("heap" otherwise), for diagnostics.
void DescribeAddress(void* p, char* out, size_t n) {
  HMODULE m = nullptr;
  if (p && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              static_cast<LPCWSTR>(p), &m)) {
    char name[MAX_PATH] = {};
    GetModuleFileNameA(m, name, MAX_PATH);
    const char* base = strrchr(name, '\\');
    snprintf(out, n, "%s+0x%llx", base ? base + 1 : name,
             static_cast<unsigned long long>(static_cast<uint8_t*>(p) - reinterpret_cast<uint8_t*>(m)));
  } else {
    snprintf(out, n, "%p (no module)", p);
  }
}

void LogCodeBytes(const char* what, void* p) {
  uint8_t bytes[16] = {};
  __try {
    memcpy(bytes, p, sizeof(bytes));
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return;
  }
  char hex[64] = {};
  for (int i = 0; i < 16; ++i) snprintf(hex + i * 3, 4, "%02x ", bytes[i]);
  Log("d3d diag:   %s code %s", what, hex);
}

// Logs where DCS's context object and its methods live, to see which layer
// (if any) sits between DCS and d3d11.dll.
void DiagnoseContext(void* ctx) {
  char buf[MAX_PATH + 32];
  void** vt = static_cast<void**>(ReadPtr(ctx));
  DescribeAddress(vt, buf, sizeof(buf));
  Log("d3d diag: context %p vtable %p = %s", ctx, vt, buf);
  DescribeAddress(g_impl, buf, sizeof(buf));
  Log("d3d diag: reference d3d11 PSSetShaderResources = %s", buf);
  const char* names[] = {"PSSetShaderResources", "PSSetShader", "DrawIndexed", "DrawIndexedInstanced",
                         "OMSetBlendState", "IASetVertexBuffers"};
  for (const char* nm : names) {
    void* fn = vt ? ReadPtr(&vt[DcsQv_ContextSlot(nm)]) : nullptr;
    DescribeAddress(fn, buf, sizeof(buf));
    Log("d3d diag:   %-22s -> %s", nm, buf);
    LogCodeBytes(nm, fn);
  }
  // Interfaces reachable via QueryInterface: a wrapper usually returns
  // itself, the real object would differ.
  auto* unk = static_cast<IUnknown*>(ctx);
  ID3D11DeviceContext* base = nullptr;
  if (SUCCEEDED(unk->QueryInterface(__uuidof(ID3D11DeviceContext), reinterpret_cast<void**>(&base)))) {
    void** bvt = static_cast<void**>(ReadPtr(base));
    DescribeAddress(bvt ? ReadPtr(&bvt[DcsQv_ContextSlot("PSSetShaderResources")]) : nullptr, buf, sizeof(buf));
    Log("d3d diag: QI(ID3D11DeviceContext) %p, PSSetShaderResources -> %s", base, buf);
    ID3D11Device* dev = nullptr;
    base->GetDevice(&dev);
    if (dev) {
      ID3D11DeviceContext* imm = nullptr;
      dev->GetImmediateContext(&imm);
      if (imm) {
        void** ivt = static_cast<void**>(ReadPtr(imm));
        DescribeAddress(ivt ? ReadPtr(&ivt[DcsQv_ContextSlot("PSSetShaderResources")]) : nullptr, buf,
                        sizeof(buf));
        Log("d3d diag: device %p immediate context %p, PSSetShaderResources -> %s", dev, imm, buf);
        imm->Release();
      }
      dev->Release();
    }
    base->Release();
  }
}

void __fastcall CaptureDraw(void* self, int a, void* b, int c, int d, int e, int f, const char* g) {
  if (!g_captured.exchange(true)) {
    void* ctx = ReadPtr(static_cast<uint8_t*>(self) + kRendererContext);
    if (ctx) DiagnoseContext(ctx);
    if (LooksLikeContext(ctx, g_impl)) {
      Log("d3d meter: DCS context %p (DX11Renderer %p)", ctx, self);
      PatchVtable(*reinterpret_cast<void***>(ctx));
    } else {
      Log("d3d meter: DX11Renderer+0x30 is not a D3D11 context; meter disabled");
    }
    RestoreDrawSlot();
  }
  g_rendererDraw(self, a, b, c, d, e, f, g);
}

bool Install() {
  g_impl = ReferenceImpl();
  if (!g_impl) {
    Log("d3d meter: could not create a reference device");
    return false;
  }
  HMODULE dx = GetModuleHandleW(L"dx11backend.dll");
  if (!dx) return false;
  auto vtbl = reinterpret_cast<void**>(GetProcAddress(dx, "??_7DX11Renderer@RenderAPI@@6B@"));
  void* draw = reinterpret_cast<void*>(GetProcAddress(
      dx, "?draw@DX11Renderer@RenderAPI@@UEAAXHPEAUIShader@2@W4PRIMTYPE_ENUM@render@@HHHPEBD@Z"));
  if (!vtbl || !draw) {
    Log("d3d meter: DX11Renderer exports not found");
    return false;
  }
  for (int i = 0; i < 256 && !g_rendererDrawSlot; ++i)
    if (SlotOriginal(&vtbl[i]) == draw) g_rendererDrawSlot = &vtbl[i];
  if (!g_rendererDrawSlot) {
    Log("d3d meter: draw not found in DX11Renderer vtable");
    return false;
  }
  g_rendererDraw = reinterpret_cast<RendererDrawFn>(draw);
  if (!HookSlot(g_rendererDrawSlot, reinterpret_cast<void*>(&CaptureDraw), nullptr)) return false;
  Log("d3d meter: waiting for the first DX11Renderer::draw to find DCS's context");
  return true;
}

// Test helper: hooks the vtable of an arbitrary context.
bool InstallFor(void* ctx) { return PatchVtable(*reinterpret_cast<void***>(ctx)); }

struct Totals {
  uint64_t calls[kOpCount] = {};
  uint64_t redundant[kOpCount] = {};
  uint64_t mismatch[kOpCount] = {};
  uint64_t draws = 0;
  uint64_t resets = 0;
  uint64_t rewrites = 0;
  uint64_t switches = 0;
};

Totals Snapshot() {
  Totals t;
  t.rewrites = g_rewrites.load();
  t.switches = g_variantSwitches.load();
  std::lock_guard<std::mutex> lock(g_regMutex);
  for (Counters* c : g_counters) {
    for (int i = 0; i < kOpCount; ++i) {
      t.calls[i] += c->calls[i];
      t.redundant[i] += c->redundant[i];
      t.mismatch[i] += c->mismatch[i];
    }
    t.draws += c->draws;
    t.resets += c->resets;
  }
  return t;
}

// Logs per-frame call counts and redundancy between two snapshots.
uint64_t Mismatches(const Totals& a, const Totals& b) {
  uint64_t m = 0;
  for (int i = 0; i < kOpCount; ++i) m += b.mismatch[i] - a.mismatch[i];
  return m;
}

void Report(const Totals& a, const Totals& b, uint64_t frames) {
  if (!frames) return;
  double f = static_cast<double>(frames);
  uint64_t calls = 0, red = 0;
  for (int i = 0; i < kOpCount; ++i) {
    calls += b.calls[i] - a.calls[i];
    red += b.redundant[i] - a.redundant[i];
  }
  Log("  d3d11 table rewrites/frame %.2f (implementation switches %llu), state resets/frame %.2f",
      (b.rewrites - a.rewrites) / f, static_cast<unsigned long long>(b.switches - a.switches),
      (b.resets - a.resets) / f);
  {
    std::lock_guard<std::mutex> lock(g_sampleMutex);
    for (auto& l : g_samples) Log("  %s", l.c_str());
    g_samples.clear();
  }
  Log("  draws/frame %.0f, state calls/frame %.0f, redundant %.1f%% (%.0f/frame)", (b.draws - a.draws) / f,
      calls / f, calls ? 100.0 * red / calls : 0.0, red / f);
  for (int i = 0; i < kOpCount; ++i) {
    uint64_t c = b.calls[i] - a.calls[i], r = b.redundant[i] - a.redundant[i];
    if (!c) continue;
    uint64_t m = b.mismatch[i] - a.mismatch[i];
    Log("    %-8s calls/frame %7.0f  redundant %5.1f%%  verify mismatches %llu", kOpNames[i], c / f,
        100.0 * r / c, static_cast<unsigned long long>(m));
  }
}

}  // namespace d3ds
