// Tests for src/d3d11_submit.h (the d3d11 submission thread, [D3D] SubmitThread).
//   D3d11SubmitTests            correctness on WARP (and on the hardware device when there is one): ctest
//   D3d11SubmitTests --bench    render-thread cost, direct vs submit, DCS-shaped stream on the hardware device
//                               (a CPU timing bench: needs a quiet machine, not part of ctest)
// The test process detours d3d11's shared IUnknown::Release itself (the payload uses dlss_views.h's detour), the
// same way: the shared entry FindRelease names, its first whole instructions copied to a trampoline.
// Correctness cases:
//   slots     every recorded method lands in its own slot's recorder; Map / Unmap / Flush / GetData and the rare
//             methods drain in their slot; a getter is answered from the shadow (no wait once the shadow knows it)
//   vptr      d3d11 keeps our vptr across Flush, ExecuteCommandList, ClearState, SetMultithreadProtected,
//             SwapDeviceContextState, Map READ and GetData, and never calls itself through it
//   getters   a random state scene (every setter, hazards in both directions, invalid ranges, ClearState,
//             ExecuteCommandList with and without restore, SwapDeviceContextState, predication, stream-out, OM UAVs,
//             objects released while their binds are queued): at random points every getter's answer from the shadow
//             is compared with d3d11's own (after a drain), field by field. Waits per getter counted.
//   release   deferred final release: an object released while its bind is queued stays alive until the worker
//             passed that bind, then is destroyed (private-data sentinel); a getter handing such an object out
//             revives it exactly as d3d11's own getter would
//   scene     a 2400-iteration random scene (state, binds, CB uploads, draws of every kind, compute, copies, clears,
//             dynamic-VB Map, Get*, Flush, GetData, ClearState, ExecuteCommandList, predication, transient SRVs /
//             CBs / VBs / blend states released right after their bind) gives byte-identical render targets and UAV
//             (and every 40th iteration's snapshot), direct vs replayed by the worker
//   kill      the kill switch in the middle of the scene: same bytes, every later call direct
//   foreign   a second thread works on the same (protected) context during the scene and creates / releases its own
//             objects: same bytes, its own result right
//   wake      r10: the worker is woken (SetEvent) only when it sleeps: busy back-to-back drains take almost no wake, a
//             drain on a sleeping worker wakes it
//   mutation  the checks catch what they guard: a submit run whose Draw entry drops one call in 300 must differ, a
//             shadow entry corrupted on purpose must be reported by the getter comparison
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#define D3DSUB_TEST_TRACE 1
#include "../src/d3d11_submit.h"
#include "gpu_lock.h"
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace {
int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

template <class T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

// ---------------------------------------------------------------------------------------------------------------
// the test's Release detour (same rule as dlss_views.h: whole position-independent prologue instructions, >= 14
// bytes, copied to a trampoline that jumps back; a leading jmp rel32 is followed instead)
size_t ModrmLen(const uint8_t* p) {
  const uint8_t m = p[0], mod = m >> 6, rm = m & 7;
  if (mod == 3) return 1;
  size_t n = 1;
  if (rm == 4) { n = 2; if (mod == 0 && (p[1] & 7) == 5) return 0; }
  else if (mod == 0 && rm == 5) return 0;
  if (mod == 1) n += 1; else if (mod == 2) n += 4;
  return n;
}
size_t InsnLen(const uint8_t* p) {
  size_t i = 0;
  if ((p[0] & 0xF0) == 0x40) i = 1;
  const uint8_t op = p[i];
  if (op >= 0x50 && op <= 0x57) return i + 1;
  switch (op) {
    case 0x89: case 0x8B: case 0x8D: case 0x01: case 0x03: case 0x29: case 0x2B: case 0x31: case 0x33: case 0x85:
    case 0x39: case 0x3B: { const size_t m = ModrmLen(p + i + 1); return m ? i + 1 + m : 0; }
    case 0x83: { const size_t m = ModrmLen(p + i + 1); return m ? i + 1 + m + 1 : 0; }
    case 0x81: { const size_t m = ModrmLen(p + i + 1); return m ? i + 1 + m + 4 : 0; }
    case 0x0F: { const uint8_t o2 = p[i + 1]; if (o2 != 0x10 && o2 != 0x11 && o2 != 0x28 && o2 != 0x29) return 0;
                 const size_t m = ModrmLen(p + i + 2); return m ? i + 2 + m : 0; }
    default: return 0;
  }
}
bool InstallReleaseDetour(ID3D11Device* dev) {
  if (d3dsub::g_relOrig) return true;
  const char* why = nullptr;
  if (!d3dsub::FindRelease(dev, &why)) { std::printf("release: %s\n", why ? why : "?"); return false; }
  auto* target = static_cast<uint8_t*>(d3dsub::g_relTarget);
  auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
  if (!page) return false;
  if (target[0] == 0xE9) {   // a jump already there: the trampoline is its destination
    int32_t rel; memcpy(&rel, target + 1, 4);
    d3dsub::g_relOrig = reinterpret_cast<d3dsub::RefFn>(target + 5 + rel);
  } else {
    size_t n = 0;
    while (n < 14) { const size_t l = InsnLen(target + n); if (!l) break; n += l; }
    if (n < 14 || n > 32) {
      std::printf("release: prologue not accepted:");
      for (int i = 0; i < 24; ++i) std::printf(" %02x", target[i]);
      std::printf("\n");
      return false;
    }
    memcpy(page, target, n);
    page[n] = 0xFF; page[n + 1] = 0x25; memset(page + n + 2, 0, 4);
    uint8_t* back = target + n; memcpy(page + n + 6, &back, 8);
    d3dsub::g_relOrig = reinterpret_cast<d3dsub::RefFn>(page);
  }
  uint8_t patch[14] = {0xFF, 0x25, 0, 0, 0, 0};
  void* hook = reinterpret_cast<void*>(&d3dsub::RelHook);
  memcpy(patch + 6, &hook, 8);
  DWORD old = 0;
  if (!VirtualProtect(target, 14, PAGE_EXECUTE_READWRITE, &old)) return false;
  memcpy(target, patch, 14);
  VirtualProtect(target, 14, old, &old);
  FlushInstructionCache(GetCurrentProcess(), target, 14);
  return true;
}

ID3DBlob* Compile(const char* src, const char* entry, const char* target) {
  ID3DBlob* code = nullptr; ID3DBlob* err = nullptr;
  if (FAILED(D3DCompile(src, strlen(src), nullptr, nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err))) {
    std::printf("shader %s: %s\n", entry, err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
    SafeRelease(err); return nullptr;
  }
  SafeRelease(err);
  return code;
}

const char* kHlsl = R"(
cbuffer P : register(b0) { float4 xf; float4 col; };
cbuffer Q : register(b1) { float4 tint; };
Texture2D t0 : register(t0); Texture2D t1 : register(t1); SamplerState s0 : register(s0);
struct VI { float2 p : POSITION; float2 uv : TEXCOORD; uint iid : SV_InstanceID; };
struct VO { float4 p : SV_Position; float2 uv : TEXCOORD; float4 c : COLOR; };
VO vs(VI i) { VO o; float2 q = i.p * xf.zw + xf.xy + float2(0.03 * i.iid, -0.02 * i.iid);
  o.p = float4(q, col.w, 1); o.uv = i.uv; o.c = col; return o; }
float4 ps(VO i) : SV_Target { return t0.Sample(s0, i.uv) * i.c + t1.Sample(s0, i.uv.yx) * 0.5 + tint * 0.25; }
RWTexture2D<float4> u0 : register(u0);
[numthreads(8, 8, 1)] void cs(uint3 id : SV_DispatchThreadID) {
  u0[id.xy] = float4(id.x / 64.0, id.y / 64.0, col.x, 1) * 0.5 + u0[id.xy] * 0.5; }
)";

struct Rng { uint32_t s; uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; } uint32_t operator()(uint32_t n) { return next() % n; } };

// A private-data interface whose last Release says the object that held it was destroyed.
struct Sentinel : IUnknown {
  std::atomic<long> refs{1}; std::atomic<int>* dead;
  explicit Sentinel(std::atomic<int>* d) : dead(d) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** p) override { *p = nullptr; return E_NOINTERFACE; }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
  ULONG STDMETHODCALLTYPE Release() override { const long r = --refs; if (!r) { dead->fetch_add(1); delete this; } return r; }
};
const GUID kSentinelGuid = {0x6c1f3f6a, 0x2b7d, 0x4d6e, {0x9a, 0x51, 0x0d, 0x3e, 0x7a, 0x11, 0x42, 0x90}};
void Watch(ID3D11DeviceChild* o, std::atomic<int>* dead) { Sentinel* s = new Sentinel(dead); o->SetPrivateDataInterface(kSentinelGuid, s); s->Release(); }

struct Scene {
  ID3D11Device* dev = nullptr; ID3D11DeviceContext* ctx = nullptr; ID3D11DeviceContext1* c1 = nullptr;
  ID3D11VertexShader* vs = nullptr; ID3D11PixelShader* ps = nullptr; ID3D11ComputeShader* cs = nullptr;
  ID3D11InputLayout* layout = nullptr;
  ID3D11Texture2D* rt[2] = {}; ID3D11RenderTargetView* rtv[2] = {}; ID3D11ShaderResourceView* rtSrv[2] = {};
  ID3D11Texture2D* depth = nullptr; ID3D11DepthStencilView* dsv = nullptr;
  ID3D11Texture2D* uavTex = nullptr; ID3D11UnorderedAccessView* uav = nullptr; ID3D11ShaderResourceView* uavSrv = nullptr;
  ID3D11ShaderResourceView* tex[16] = {};
  ID3D11SamplerState* samp[2] = {};
  ID3D11Buffer *cb = nullptr, *cb2 = nullptr, *vb = nullptr, *dynVb = nullptr, *ib = nullptr, *argBuf = nullptr;
  ID3D11BlendState* blend[2] = {}; ID3D11DepthStencilState* ds[2] = {}; ID3D11RasterizerState* rs[2] = {};
  ID3D11Predicate* pred = nullptr;
  ID3D11CommandList* clKeep = nullptr;   // clears rt[1] to a colour (deferred context)

  bool Make(D3D_DRIVER_TYPE type, bool protect) {
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_1;
    if (FAILED(D3D11CreateDevice(nullptr, type, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) return false;
    ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1));
    if (protect) { ID3D11Multithread* m = nullptr; ctx->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&m)); if (m) { m->SetMultithreadProtected(TRUE); m->Release(); } }
    ID3DBlob* vsb = Compile(kHlsl, "vs", "vs_5_0"); ID3DBlob* psb = Compile(kHlsl, "ps", "ps_5_0"); ID3DBlob* csb = Compile(kHlsl, "cs", "cs_5_0");
    if (!vsb || !psb || !csb) return false;
    dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
    dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
    dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
    D3D11_INPUT_ELEMENT_DESC ie[2] = {{"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                      {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    dev->CreateInputLayout(ie, 2, vsb->GetBufferPointer(), vsb->GetBufferSize(), &layout);
    vsb->Release(); psb->Release(); csb->Release();
    D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = 128; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    for (int i = 0; i < 2; ++i) { dev->CreateTexture2D(&td, nullptr, &rt[i]); dev->CreateRenderTargetView(rt[i], nullptr, &rtv[i]); dev->CreateShaderResourceView(rt[i], nullptr, &rtSrv[i]); }
    td.Format = DXGI_FORMAT_D32_FLOAT; td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    dev->CreateTexture2D(&td, nullptr, &depth); dev->CreateDepthStencilView(depth, nullptr, &dsv);
    td.Width = td.Height = 64; td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT; td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    dev->CreateTexture2D(&td, nullptr, &uavTex); dev->CreateUnorderedAccessView(uavTex, nullptr, &uav); dev->CreateShaderResourceView(uavTex, nullptr, &uavSrv);
    td.Width = td.Height = 8; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    for (int i = 0; i < 16; ++i) {
      uint32_t px[64]; for (int k = 0; k < 64; ++k) px[k] = 0xff000000u | ((i * 37 + k * 11) & 255) | (((i * 91 + k * 5) & 255) << 8) | (((k * 29) & 255) << 16);
      D3D11_SUBRESOURCE_DATA sd{px, 32, 0}; ID3D11Texture2D* t = nullptr;
      dev->CreateTexture2D(&td, &sd, &t); dev->CreateShaderResourceView(t, nullptr, &tex[i]); t->Release();
    }
    D3D11_SAMPLER_DESC sdsc{}; sdsc.AddressU = sdsc.AddressV = sdsc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; sdsc.MaxLOD = D3D11_FLOAT32_MAX;
    sdsc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT; dev->CreateSamplerState(&sdsc, &samp[0]);
    sdsc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; dev->CreateSamplerState(&sdsc, &samp[1]);
    D3D11_BUFFER_DESC bd{}; bd.ByteWidth = 32; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; dev->CreateBuffer(&bd, nullptr, &cb);
    bd.ByteWidth = 16; dev->CreateBuffer(&bd, nullptr, &cb2);
    const float quad[] = {-0.5f, -0.5f, 0, 1, -0.5f, 0.5f, 0, 0, 0.5f, 0.5f, 1, 0, 0.5f, -0.5f, 1, 1};
    D3D11_SUBRESOURCE_DATA vd{quad, 0, 0}; bd.ByteWidth = sizeof(quad); bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; dev->CreateBuffer(&bd, &vd, &vb);
    bd.Usage = D3D11_USAGE_DYNAMIC; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; dev->CreateBuffer(&bd, &vd, &dynVb);
    const uint16_t idx[] = {0, 1, 2, 0, 2, 3}; D3D11_SUBRESOURCE_DATA id{idx, 0, 0};
    bd.Usage = D3D11_USAGE_DEFAULT; bd.CPUAccessFlags = 0; bd.ByteWidth = sizeof(idx); bd.BindFlags = D3D11_BIND_INDEX_BUFFER; dev->CreateBuffer(&bd, &id, &ib);
    const uint32_t args[5] = {6, 2, 0, 0, 0}; D3D11_SUBRESOURCE_DATA ad{args, 0, 0};
    bd.ByteWidth = sizeof(args); bd.BindFlags = 0; bd.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS; dev->CreateBuffer(&bd, &ad, &argBuf);
    D3D11_BLEND_DESC bl{}; bl.RenderTarget[0].RenderTargetWriteMask = 15; dev->CreateBlendState(&bl, &blend[0]);
    bl.RenderTarget[0].BlendEnable = TRUE; bl.RenderTarget[0].SrcBlend = D3D11_BLEND_BLEND_FACTOR; bl.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD; bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE; bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD; dev->CreateBlendState(&bl, &blend[1]);
    D3D11_DEPTH_STENCIL_DESC dd{}; dd.DepthEnable = TRUE; dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL; dev->CreateDepthStencilState(&dd, &ds[0]);
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO; dd.DepthFunc = D3D11_COMPARISON_ALWAYS; dev->CreateDepthStencilState(&dd, &ds[1]);
    D3D11_RASTERIZER_DESC rd{}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE; dev->CreateRasterizerState(&rd, &rs[0]);
    rd.ScissorEnable = TRUE; dev->CreateRasterizerState(&rd, &rs[1]);
    D3D11_QUERY_DESC pq{D3D11_QUERY_OCCLUSION_PREDICATE, 0}; dev->CreatePredicate(&pq, &pred);
    ID3D11DeviceContext* def = nullptr;
    if (SUCCEEDED(dev->CreateDeferredContext(0, &def)) && def) {
      const float c[4] = {0.25f, 0.5f, 0.75f, 1}; def->ClearRenderTargetView(rtv[1], c);
      def->PSSetShaderResources(0, 1, &tex[3]);
      def->FinishCommandList(FALSE, &clKeep); def->Release();
    }
    return vs && ps && cs && layout && pred && clKeep;
  }
  void Free() {
    SafeRelease(vs); SafeRelease(ps); SafeRelease(cs); SafeRelease(layout);
    for (int i = 0; i < 2; ++i) { SafeRelease(rt[i]); SafeRelease(rtv[i]); SafeRelease(rtSrv[i]); SafeRelease(samp[i]); SafeRelease(blend[i]); SafeRelease(ds[i]); SafeRelease(rs[i]); }
    SafeRelease(depth); SafeRelease(dsv); SafeRelease(uavTex); SafeRelease(uav); SafeRelease(uavSrv);
    for (auto*& t : tex) SafeRelease(t);
    SafeRelease(cb); SafeRelease(cb2); SafeRelease(vb); SafeRelease(dynVb); SafeRelease(ib); SafeRelease(argBuf);
    SafeRelease(pred); SafeRelease(clKeep);
    if (ctx) ctx->ClearState();
    SafeRelease(c1); SafeRelease(ctx); SafeRelease(dev);
  }

  // The random scene. killAt >= 0: d3dsub::Kill() before that iteration. Every 40 iterations both targets and the UAV
  // are read back and hashed (a Map READ: a drain point), so a lost or reordered call anywhere shows, not only in the
  // last frames before the end.
  std::vector<uint64_t> hashes;
  bool toggle = false; int switches = 0;   // mode 5: the window is closed and opened at random iterations (SetPause + TrySwitch)
  static uint64_t Fnv(const std::vector<uint8_t>& v) { uint64_t h = 1469598103934665603ull; for (uint8_t b : v) { h ^= b; h *= 1099511628211ull; } return h; }
  void Base() { ctx->IASetInputLayout(layout); ctx->VSSetShader(vs, nullptr, 0); ctx->PSSetShader(ps, nullptr, 0); }
  void Run(int iters, uint32_t seed, int killAt) {
    hashes.clear();
    Rng r{seed}; Rng rtg{seed ^ 0x51adu};
    const float black[4] = {0, 0, 0, 0};
    ctx->ClearRenderTargetView(rtv[0], black); ctx->ClearRenderTargetView(rtv[1], black);
    ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
    const UINT z4[4] = {0, 0, 0, 0}; ctx->ClearUnorderedAccessViewUint(uav, z4);
    Base();
    int target = 0;
    for (int i = 0; i < iters; ++i) {
      if (i == killAt) d3dsub::Kill("test");
      if (toggle) { if (rtg(17) == 0) d3dsub::SetPause(!d3dsub::PauseRequested()); if (d3dsub::TrySwitch(true, static_cast<uint64_t>(i))) ++switches; }
      if (i % 40 == 39) { ID3D11RenderTargetView* none = nullptr; ctx->OMSetRenderTargets(1, &none, nullptr); hashes.push_back(Fnv(ReadAll())); }
      if (r(7) == 0) { target = static_cast<int>(r(2)); ID3D11RenderTargetView* v = rtv[target]; ctx->OMSetRenderTargets(1, &v, r(3) ? dsv : nullptr); }
      if (i % 4 == 0) ctx->OMSetRenderTargets(1, &rtv[target], dsv);
      if (r(41) == 0) { const float c[4] = {r(255) / 255.f, r(255) / 255.f, 0.2f, 1}; ctx->ClearRenderTargetView(rtv[target], c); }
      if (r(59) == 0) ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, r(100) / 100.f, 0);
      if (i % 233 == 117) { ctx->ClearState(); Base(); ctx->OMSetRenderTargets(1, &rtv[target], dsv); }
      if (i % 277 == 140) {   // a deferred list (clears rt[1]); without restore the state is cleared afterwards
        const BOOL keep = r(2) ? TRUE : FALSE;
        ctx->ExecuteCommandList(clKeep, keep);
        if (!keep) { Base(); ctx->OMSetRenderTargets(1, &rtv[target], dsv); }
      }
      float p[8] = {(r(200) - 100) / 100.f, (r(200) - 100) / 100.f, 0.1f + r(80) / 100.f, 0.1f + r(80) / 100.f,
                    r(256) / 255.f, r(256) / 255.f, r(256) / 255.f, r(100) / 100.f};
      ctx->UpdateSubresource(cb, 0, nullptr, p, 0, 0);
      if (r(5) == 0) { float t[4] = {r(256) / 255.f, 0, r(256) / 255.f, 0}; c1->UpdateSubresource1(cb2, 0, nullptr, t, 0, 0, D3D11_COPY_DISCARD); }
      ID3D11Buffer* cbs[2] = {cb, cb2};
      if (r(3) == 0) { const UINT first[2] = {0, 0}, num[2] = {16, 16}; c1->VSSetConstantBuffers1(0, 2, cbs, first, num); }
      else ctx->VSSetConstantBuffers(0, 2, cbs);
      ctx->PSSetConstantBuffers(0, 2, cbs);
      ID3D11ShaderResourceView* sv[2] = {tex[r(16)], r(4) == 0 ? uavSrv : (r(5) == 0 ? rtSrv[1 - target] : tex[r(16)])};
      ctx->PSSetShaderResources(0, 2, sv);
      ctx->PSSetSamplers(0, 1, &samp[r(2)]);
      const float bf[4] = {r(256) / 255.f, r(256) / 255.f, r(256) / 255.f, 1};
      ctx->OMSetBlendState(blend[r(2)], r(4) ? bf : nullptr, 0xffffffff);
      ctx->OMSetDepthStencilState(ds[r(2)], 0);
      ctx->RSSetState(rs[r(2)]);
      D3D11_VIEWPORT vp{static_cast<float>(r(32)), static_cast<float>(r(32)), 64.f + r(64), 64.f + r(64), 0, 1}; ctx->RSSetViewports(1, &vp);
      D3D11_RECT sc{static_cast<LONG>(r(64)), static_cast<LONG>(r(64)), static_cast<LONG>(64 + r(64)), static_cast<LONG>(64 + r(64))}; ctx->RSSetScissorRects(1, &sc);
      UINT stride = 16, off = 0;
      if (i % 50 == 25) {   // dynamic vertex buffer: Map(WRITE_DISCARD) is a drain point
        D3D11_MAPPED_SUBRESOURCE m{};
        if (SUCCEEDED(ctx->Map(dynVb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
          float* v = static_cast<float*>(m.pData); const float s = 0.3f + r(70) / 100.f;
          const float q[] = {-s, -s, 0, 1, -s, s, 0, 0, s, s, 1, 0, s, -s, 1, 1}; memcpy(v, q, sizeof(q));
          ctx->Unmap(dynVb, 0);
        }
      }
      ID3D11Buffer* vbs = (i % 50 >= 25) ? dynVb : vb;
      ctx->IASetVertexBuffers(0, 1, &vbs, &stride, &off);
      ctx->IASetIndexBuffer(ib, DXGI_FORMAT_R16_UINT, 0);
      ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      const bool predicated = i % 199 == 99;
      if (predicated) {   // an occlusion predicate over one draw, then a draw predicated on it
        ctx->Begin(pred); ctx->Draw(3, 0); ctx->End(pred);
        ctx->SetPredication(pred, r(2) ? TRUE : FALSE);
      }
      switch (r(6)) {
        case 0: ctx->Draw(3, 0); break;
        case 1: ctx->DrawIndexed(6, 0, 0); break;
        case 2: ctx->DrawInstanced(3, 1 + r(3), 0, 0); break;
        case 3: ctx->DrawIndexedInstanced(6, 1 + r(3), 0, 0, 0); break;
        case 4: ctx->DrawIndexedInstancedIndirect(argBuf, 0); break;
        default: ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP); ctx->Draw(4, 0); break;
      }
      if (predicated) ctx->SetPredication(nullptr, FALSE);
      if (i % 97 == 50) {   // compute into the UAV (unbind it from the PS first, as an app must)
        ID3D11ShaderResourceView* none[2] = {}; ctx->PSSetShaderResources(0, 2, none);
        ctx->CSSetShader(cs, nullptr, 0); ctx->CSSetConstantBuffers(0, 1, &cb);
        ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
        ctx->Dispatch(8, 8, 1);
        ID3D11UnorderedAccessView* nu = nullptr; ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
      }
      if (i % 131 == 70) { D3D11_BOX b{static_cast<UINT>(r(32)), static_cast<UINT>(r(32)), 0, 96, 96, 1};
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        ctx->CopySubresourceRegion(rt[1 - target], 0, r(16), r(16), 0, rt[target], 0, &b); }
      if (i % 389 == 200) { ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->CopyResource(rt[1], rt[0]); }
      if (i % 173 == 90) {   // a getter: answered from the shadow, must see the state of the calls before it
        ID3D11RenderTargetView* got = nullptr; ID3D11DepthStencilView* gd = nullptr;
        ctx->OMGetRenderTargets(1, &got, &gd);
        CHECK(got == nullptr || got == rtv[0] || got == rtv[1], "OMGetRenderTargets saw a foreign view");
        SafeRelease(got); SafeRelease(gd);
      }
      if (i % 211 == 100) ctx->Flush();
      if (i % 301 == 150) {   // transient SRV: created, bound, drawn, released while its bind may still be queued
        D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = 8; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        uint32_t px[64]; for (int k = 0; k < 64; ++k) px[k] = 0xff00ff00u ^ (k * 0x01010101u * (i & 7));
        D3D11_SUBRESOURCE_DATA sd{px, 32, 0}; ID3D11Texture2D* t = nullptr; ID3D11ShaderResourceView* v = nullptr;
        dev->CreateTexture2D(&td, &sd, &t); dev->CreateShaderResourceView(t, nullptr, &v); t->Release();
        ctx->PSSetShaderResources(0, 1, &v); v->Release();   // our last reference: only the queued bind keeps it
        ctx->OMSetRenderTargets(1, &rtv[target], dsv);
        ctx->DrawIndexed(6, 0, 0);
        ID3D11ShaderResourceView* none = nullptr; ctx->PSSetShaderResources(0, 1, &none);
      }
      if (i % 283 == 141) {   // transient CB, VB and blend state, each released right after its bind
        const float t[4] = {r(256) / 255.f, r(256) / 255.f, 0, 0}; D3D11_SUBRESOURCE_DATA cd{t, 0, 0};
        D3D11_BUFFER_DESC bd{}; bd.ByteWidth = 16; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; ID3D11Buffer* tc = nullptr; dev->CreateBuffer(&bd, &cd, &tc);
        const float s = 0.2f + r(50) / 100.f; const float q[] = {-s, -s, 0, 1, -s, s, 0, 0, s, s, 1, 0, s, -s, 1, 1}; D3D11_SUBRESOURCE_DATA qd{q, 0, 0};
        bd.ByteWidth = sizeof(q); bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; ID3D11Buffer* tv = nullptr; dev->CreateBuffer(&bd, &qd, &tv);
        D3D11_BLEND_DESC bl{}; bl.RenderTarget[0].RenderTargetWriteMask = static_cast<UINT8>(1 + r(15)); ID3D11BlendState* tb = nullptr; dev->CreateBlendState(&bl, &tb);
        ctx->PSSetConstantBuffers(1, 1, &tc); tc->Release();
        ctx->IASetVertexBuffers(0, 1, &tv, &stride, &off); tv->Release();
        ctx->OMSetBlendState(tb, nullptr, ~0u); tb->Release();
        ctx->OMSetRenderTargets(1, &rtv[target], dsv);
        ctx->DrawIndexed(6, 0, 0);
        ctx->PSSetConstantBuffers(1, 1, &cb2); ctx->IASetVertexBuffers(0, 1, &vb, &stride, &off); ctx->OMSetBlendState(blend[0], nullptr, ~0u);
      }
      if (i % 257 == 128) {   // event query + GetData spin: drain point
        D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0}; ID3D11Query* q = nullptr; dev->CreateQuery(&qd, &q);
        ctx->End(q); BOOL done = FALSE; int spin = 0; while (ctx->GetData(q, &done, sizeof(done), 0) != S_OK && ++spin < 10000000) {}
        q->Release();
      }
    }
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
  }

  std::vector<uint8_t> Read(ID3D11Texture2D* t) {
    D3D11_TEXTURE2D_DESC td{}; t->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; td.MiscFlags = 0;
    ID3D11Texture2D* st = nullptr; dev->CreateTexture2D(&td, nullptr, &st);
    ctx->CopyResource(st, t);
    D3D11_MAPPED_SUBRESOURCE m{}; std::vector<uint8_t> out;
    if (SUCCEEDED(ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
      const UINT bpp = td.Format == DXGI_FORMAT_R32G32B32A32_FLOAT ? 16 : 4;
      for (UINT y = 0; y < td.Height; ++y) { const uint8_t* row = static_cast<const uint8_t*>(m.pData) + y * m.RowPitch; out.insert(out.end(), row, row + td.Width * bpp); }
      ctx->Unmap(st, 0);
    }
    st->Release();
    return out;
  }
  std::vector<uint8_t> ReadAll() { auto a = Read(rt[0]); auto b = Read(rt[1]); auto c = Read(uavTex); a.insert(a.end(), b.begin(), b.end()); a.insert(a.end(), c.begin(), c.end()); return a; }
};

size_t Diff(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
  if (a.size() != b.size()) return std::max(a.size(), b.size());
  size_t n = 0; for (size_t i = 0; i < a.size(); ++i) n += a[i] != b[i]; return n;
}

bool Install(ID3D11DeviceContext* ctx, const char* label) {
  ID3D11Device* d = nullptr; ctx->GetDevice(&d);
  const bool rel = d && InstallReleaseDetour(d);
  if (d) d->Release();
  if (!rel) { CHECK(false, "%s: d3d11's Release not detoured", label); return false; }
  const char* why = nullptr;
  if (!d3dsub::Install(ctx, &why)) { CHECK(false, "%s: install refused: %s", label, why ? why : "?"); return false; }
  d3dsub::Begin();
  return true;
}

struct Probe {   // TestSlots: what the drain thunk handed on
  static void STDMETHODCALLTYPE Fn(void* self, void* a, float f, void* b, void* c, double d) { s_self = self; s_a = a; s_f = f; s_b = b; s_c = c; s_d = d; }
  static inline void *s_self = nullptr, *s_a = nullptr, *s_b = nullptr, *s_c = nullptr;
  static inline float s_f = 0; static inline double s_d = 0;
};

uint64_t Rec(int s) { return d3dsub::g_stats.perSlotRecorded[s].load(); }
uint64_t Drn(int s) { return d3dsub::g_stats.perSlotDrained[s].load(); }
uint64_t AllWaits() { uint64_t n = 0; for (int i = 0; i < d3dsub::kWaitReasons; ++i) n += d3dsub::g_stats.waits[i].load(); return n; }

void TestSlots() {
  Scene s; if (!s.Make(D3D_DRIVER_TYPE_WARP, false)) { CHECK(false, "slots: no WARP device"); return; }
  if (!Install(s.ctx, "slots")) { s.Free(); return; }
  auto rec = [&](int slot, auto&& call, const char* name) { uint64_t a = Rec(slot); uint64_t t = d3dsub::g_stats.recorded.load(); call();
    CHECK(Rec(slot) == a + 1 && d3dsub::g_stats.recorded.load() == t + 1, "slots: %s not recorded in slot %d", name, slot); };
  auto drn = [&](int slot, auto&& call, const char* name) { uint64_t a = Drn(slot); uint64_t t = d3dsub::g_stats.recorded.load(); call();
    CHECK(Drn(slot) == a + 1 && d3dsub::g_stats.recorded.load() == t, "slots: %s did not drain in slot %d", name, slot); };
  // a getter the shadow knows: answered, no wait of any kind
  auto get = [&](auto&& call, const char* name) { call(); const uint64_t w = AllWaits(), h = d3dsub::g_stats.getterHits.load(); call();
    CHECK(AllWaits() == w && d3dsub::g_stats.getterHits.load() == h + 1, "slots: %s waited (or was not answered from the shadow) once known", name); };
  auto* c = s.ctx; auto* c1 = s.c1;
  ID3D11ShaderResourceView* sv = s.tex[0]; ID3D11Buffer* b = s.cb; ID3D11SamplerState* sm = s.samp[0]; UINT st = 16, of = 0;
  const UINT f1 = 0, n1 = 16; const float col[4] = {0, 0, 0, 0}; const UINT u4[4] = {};
  D3D11_VIEWPORT vp{0, 0, 8, 8, 0, 1}; D3D11_RECT rc{0, 0, 8, 8};
  rec(d3dsub::sVSSetSRV, [&] { c->VSSetShaderResources(0, 1, &sv); }, "VSSetShaderResources");
  rec(d3dsub::sPSSetSRV, [&] { c->PSSetShaderResources(0, 1, &sv); }, "PSSetShaderResources");
  rec(d3dsub::sGSSetSRV, [&] { c->GSSetShaderResources(0, 1, &sv); }, "GSSetShaderResources");
  rec(d3dsub::sHSSetSRV, [&] { c->HSSetShaderResources(0, 1, &sv); }, "HSSetShaderResources");
  rec(d3dsub::sDSSetSRV, [&] { c->DSSetShaderResources(0, 1, &sv); }, "DSSetShaderResources");
  rec(d3dsub::sCSSetSRV, [&] { c->CSSetShaderResources(0, 1, &sv); }, "CSSetShaderResources");
  rec(d3dsub::sVSSetCB, [&] { c->VSSetConstantBuffers(0, 1, &b); }, "VSSetConstantBuffers");
  rec(d3dsub::sPSSetCB, [&] { c->PSSetConstantBuffers(0, 1, &b); }, "PSSetConstantBuffers");
  rec(d3dsub::sGSSetCB, [&] { c->GSSetConstantBuffers(0, 1, &b); }, "GSSetConstantBuffers");
  rec(d3dsub::sHSSetCB, [&] { c->HSSetConstantBuffers(0, 1, &b); }, "HSSetConstantBuffers");
  rec(d3dsub::sDSSetCB, [&] { c->DSSetConstantBuffers(0, 1, &b); }, "DSSetConstantBuffers");
  rec(d3dsub::sCSSetCB, [&] { c->CSSetConstantBuffers(0, 1, &b); }, "CSSetConstantBuffers");
  rec(d3dsub::sVSSetSamp, [&] { c->VSSetSamplers(0, 1, &sm); }, "VSSetSamplers");
  rec(d3dsub::sPSSetSamp, [&] { c->PSSetSamplers(0, 1, &sm); }, "PSSetSamplers");
  rec(d3dsub::sGSSetSamp, [&] { c->GSSetSamplers(0, 1, &sm); }, "GSSetSamplers");
  rec(d3dsub::sHSSetSamp, [&] { c->HSSetSamplers(0, 1, &sm); }, "HSSetSamplers");
  rec(d3dsub::sDSSetSamp, [&] { c->DSSetSamplers(0, 1, &sm); }, "DSSetSamplers");
  rec(d3dsub::sCSSetSamp, [&] { c->CSSetSamplers(0, 1, &sm); }, "CSSetSamplers");
  rec(d3dsub::sVSSetShader, [&] { c->VSSetShader(s.vs, nullptr, 0); }, "VSSetShader");
  rec(d3dsub::sPSSetShader, [&] { c->PSSetShader(s.ps, nullptr, 0); }, "PSSetShader");
  rec(d3dsub::sGSSetShader, [&] { c->GSSetShader(nullptr, nullptr, 0); }, "GSSetShader");
  rec(d3dsub::sHSSetShader, [&] { c->HSSetShader(nullptr, nullptr, 0); }, "HSSetShader");
  rec(d3dsub::sDSSetShader, [&] { c->DSSetShader(nullptr, nullptr, 0); }, "DSSetShader");
  rec(d3dsub::sCSSetShader, [&] { c->CSSetShader(s.cs, nullptr, 0); }, "CSSetShader");
  rec(d3dsub::sVSSetCB1, [&] { c1->VSSetConstantBuffers1(0, 1, &b, &f1, &n1); }, "VSSetConstantBuffers1");
  rec(d3dsub::sPSSetCB1, [&] { c1->PSSetConstantBuffers1(0, 1, &b, &f1, &n1); }, "PSSetConstantBuffers1");
  rec(d3dsub::sGSSetCB1, [&] { c1->GSSetConstantBuffers1(0, 1, &b, &f1, &n1); }, "GSSetConstantBuffers1");
  rec(d3dsub::sHSSetCB1, [&] { c1->HSSetConstantBuffers1(0, 1, &b, &f1, &n1); }, "HSSetConstantBuffers1");
  rec(d3dsub::sDSSetCB1, [&] { c1->DSSetConstantBuffers1(0, 1, &b, &f1, &n1); }, "DSSetConstantBuffers1");
  rec(d3dsub::sCSSetCB1, [&] { c1->CSSetConstantBuffers1(0, 1, &b, &f1, &n1); }, "CSSetConstantBuffers1");
  rec(d3dsub::sIASetLayout, [&] { c->IASetInputLayout(s.layout); }, "IASetInputLayout");
  rec(d3dsub::sIASetTopo, [&] { c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); }, "IASetPrimitiveTopology");
  rec(d3dsub::sIASetIB, [&] { c->IASetIndexBuffer(s.ib, DXGI_FORMAT_R16_UINT, 0); }, "IASetIndexBuffer");
  rec(d3dsub::sIASetVB, [&] { c->IASetVertexBuffers(0, 1, &s.vb, &st, &of); }, "IASetVertexBuffers");
  rec(d3dsub::sRSSetState, [&] { c->RSSetState(s.rs[0]); }, "RSSetState");
  rec(d3dsub::sRSSetVP, [&] { c->RSSetViewports(1, &vp); }, "RSSetViewports");
  rec(d3dsub::sRSSetScissor, [&] { c->RSSetScissorRects(1, &rc); }, "RSSetScissorRects");
  rec(d3dsub::sOMSetDepth, [&] { c->OMSetDepthStencilState(s.ds[0], 0); }, "OMSetDepthStencilState");
  rec(d3dsub::sOMSetBlend, [&] { c->OMSetBlendState(s.blend[0], nullptr, ~0u); }, "OMSetBlendState");
  rec(d3dsub::sOMSetRT, [&] { c->OMSetRenderTargets(1, &s.rtv[0], s.dsv); }, "OMSetRenderTargets");
  rec(d3dsub::sOMSetRTUAV, [&] { c->OMSetRenderTargetsAndUnorderedAccessViews(1, &s.rtv[0], nullptr, 1, 1, &s.uav, nullptr); }, "OMSetRenderTargetsAndUAVs");
  rec(d3dsub::sOMSetRT, [&] { c->OMSetRenderTargets(1, &s.rtv[0], s.dsv); }, "OMSetRenderTargets (unbind UAV)");
  rec(d3dsub::sCSSetUAV, [&] { c->CSSetUnorderedAccessViews(0, 1, &s.uav, nullptr); }, "CSSetUnorderedAccessViews");
  rec(d3dsub::sSOSetTargets, [&] { ID3D11Buffer* none = nullptr; UINT o = 0; c->SOSetTargets(1, &none, &o); }, "SOSetTargets");
  rec(d3dsub::sSetPredication, [&] { c->SetPredication(nullptr, FALSE); }, "SetPredication");
  rec(d3dsub::sBegin, [&] { c->Begin(s.pred); }, "Begin");
  rec(d3dsub::sEnd, [&] { c->End(s.pred); }, "End");
  rec(d3dsub::sDraw, [&] { c->Draw(3, 0); }, "Draw");
  rec(d3dsub::sDrawIndexed, [&] { c->DrawIndexed(3, 0, 0); }, "DrawIndexed");
  rec(d3dsub::sDrawIdxInst, [&] { c->DrawIndexedInstanced(3, 1, 0, 0, 0); }, "DrawIndexedInstanced");
  rec(d3dsub::sDrawInst, [&] { c->DrawInstanced(3, 1, 0, 0); }, "DrawInstanced");
  rec(d3dsub::sDrawIdxInstIndirect, [&] { c->DrawIndexedInstancedIndirect(s.argBuf, 0); }, "DrawIndexedInstancedIndirect");
  rec(d3dsub::sDrawInstIndirect, [&] { c->DrawInstancedIndirect(s.argBuf, 0); }, "DrawInstancedIndirect");
  rec(d3dsub::sDispatch, [&] { c->Dispatch(1, 1, 1); }, "Dispatch");
  rec(d3dsub::sDispatchIndirect, [&] { c->DispatchIndirect(s.argBuf, 0); }, "DispatchIndirect");
  rec(d3dsub::sCopyResource, [&] { c->CopyResource(s.rt[1], s.rt[0]); }, "CopyResource");
  rec(d3dsub::sCopyRegion, [&] { c->CopySubresourceRegion(s.rt[1], 0, 0, 0, 0, s.rt[0], 0, nullptr); }, "CopySubresourceRegion");
  float cbd[8] = {};
  rec(d3dsub::sUpdateSub, [&] { c->UpdateSubresource(s.cb, 0, nullptr, cbd, 0, 0); }, "UpdateSubresource");
  rec(d3dsub::sUpdateSub1, [&] { c1->UpdateSubresource1(s.cb, 0, nullptr, cbd, 0, 0, D3D11_COPY_DISCARD); }, "UpdateSubresource1");
  rec(d3dsub::sClearRTV, [&] { c->ClearRenderTargetView(s.rtv[0], col); }, "ClearRenderTargetView");
  rec(d3dsub::sClearUAVUint, [&] { c->ClearUnorderedAccessViewUint(s.uav, u4); }, "ClearUnorderedAccessViewUint");
  rec(d3dsub::sClearUAVFloat, [&] { c->ClearUnorderedAccessViewFloat(s.uav, col); }, "ClearUnorderedAccessViewFloat");
  rec(d3dsub::sClearDSV, [&] { c->ClearDepthStencilView(s.dsv, D3D11_CLEAR_DEPTH, 1.f, 0); }, "ClearDepthStencilView");
  rec(d3dsub::sClearState, [&] { c->ClearState(); }, "ClearState");
  rec(d3dsub::sECL, [&] { c->ExecuteCommandList(s.clKeep, TRUE); }, "ExecuteCommandList");
  // getters
  get([&] { ID3D11RenderTargetView* v = nullptr; ID3D11DepthStencilView* d = nullptr; c->OMGetRenderTargets(1, &v, &d); SafeRelease(v); SafeRelease(d); }, "OMGetRenderTargets");
  get([&] { ID3D11ShaderResourceView* v[4] = {}; c->PSGetShaderResources(0, 4, v); for (auto*& x : v) SafeRelease(x); }, "PSGetShaderResources");
  get([&] { ID3D11Buffer* v = nullptr; UINT a = 0, n = 0; c1->VSGetConstantBuffers1(0, 1, &v, &a, &n); SafeRelease(v); }, "VSGetConstantBuffers1");
  get([&] { ID3D11VertexShader* v = nullptr; c->VSGetShader(&v, nullptr, nullptr); SafeRelease(v); }, "VSGetShader");
  // r10: an instance array with its capacity (the payload's state savers) no longer drains when no instances are bound
  c->PSSetShader(s.ps, nullptr, 0); c->CSSetShader(s.cs, nullptr, 0);
  get([&] { ID3D11PixelShader* v = nullptr; ID3D11ClassInstance* ci[8] = {}; UINT n = 8; c->PSGetShader(&v, ci, &n);
            CHECK(n == 0 && v == s.ps, "slots: PSGetShader with an instance array: %u instances, shader %p", n, static_cast<void*>(v)); SafeRelease(v); },
      "PSGetShader (instance array)");
  get([&] { ID3D11ComputeShader* v = nullptr; ID3D11ClassInstance* ci[8] = {}; UINT n = 8; c->CSGetShader(&v, ci, &n); SafeRelease(v); },
      "CSGetShader (instance array)");
  get([&] { ID3D11BlendState* v = nullptr; float f[4]; UINT m = 0; c->OMGetBlendState(&v, f, &m); SafeRelease(v); }, "OMGetBlendState");
  get([&] { UINT n = 16; D3D11_VIEWPORT v[16]; c->RSGetViewports(&n, v); }, "RSGetViewports");
  get([&] { ID3D11Predicate* p = nullptr; BOOL v = FALSE; c->GetPredication(&p, &v); SafeRelease(p); }, "GetPredication");
  get([&] { ID3D11UnorderedAccessView* u[2] = {}; c->CSGetUnorderedAccessViews(0, 2, u); SafeRelease(u[0]); SafeRelease(u[1]); }, "CSGetUnorderedAccessViews");
  // drains
  uint32_t texel = 0; D3D11_BOX tb{0, 0, 0, 1, 1, 1};
  ID3D11Texture2D* t0 = nullptr; s.tex[1]->GetResource(reinterpret_cast<ID3D11Resource**>(&t0));
  drn(d3dsub::sUpdateSub, [&] { c->UpdateSubresource(t0, 0, &tb, &texel, 4, 4); }, "UpdateSubresource (texture: drains)");
  t0->Release();
  drn(d3dsub::sFlush, [&] { c->Flush(); }, "Flush");
  { const uint64_t k = d3dsub::g_stats.mapKind[d3dsub::mkDiscardBufSmall].load();
    drn(d3dsub::sMap, [&] { D3D11_MAPPED_SUBRESOURCE m{}; c->Map(s.dynVb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m); }, "Map");
    CHECK(d3dsub::g_stats.mapKind[d3dsub::mkDiscardBufSmall].load() == k + 1, "slots: Map WRITE_DISCARD of a small buffer not counted as such"); }
  drn(d3dsub::sUnmap, [&] { c->Unmap(s.dynVb, 0); }, "Unmap");
  drn(d3dsub::sGetData, [&] { BOOL v = FALSE; c->GetData(s.pred, &v, sizeof(v), D3D11_ASYNC_GETDATA_DONOTFLUSH); }, "GetData");
  drn(55, [&] { c->SetResourceMinLOD(s.rt[0], 0.0f); }, "SetResourceMinLOD (float argument through the drain thunk)");
  {   // every argument register (rdx, r8, r9, xmm0-3) and the stack arguments must survive the drain thunk: point the
      // slot of SetResourceMinLOD (55) at a probe for one call (ring drained, worker idle)
    static void* fake[d3dsub::kSlots];
    void** real = d3dsub::g_obj;
    memcpy(fake, real, sizeof(fake)); fake[55] = reinterpret_cast<void*>(&Probe::Fn);
    using Fn = void(STDMETHODCALLTYPE*)(void*, void*, float, void*, void*, double);
    const uint64_t before = Drn(55);
    d3dsub::g_obj = fake;
    reinterpret_cast<Fn>(d3dsub::g_own[55])(c, &st, 2.5f, &of, &rc, 7.25);
    d3dsub::g_obj = real;
    CHECK(Probe::s_self == c && Probe::s_a == &st && Probe::s_f == 2.5f && Probe::s_b == &of && Probe::s_c == &rc && Probe::s_d == 7.25 &&
          Drn(55) == before + 1, "slots: the drain thunk lost an argument (f %f, d %f)", Probe::s_f, Probe::s_d);
  }
  { uint64_t a = AllWaits(); c->GetType(); CHECK(AllWaits() == a, "slots: GetType waited"); }
  d3dsub::End();
  d3dsub::Uninstall();
  CHECK(*reinterpret_cast<void***>(s.ctx) == d3dsub::g_obj, "slots: vptr not restored");
  s.Free();
}

void TestVptr() {
  Scene s; if (!s.Make(D3D_DRIVER_TYPE_WARP, false)) { CHECK(false, "vptr: no WARP device"); return; }
  if (!Install(s.ctx, "vptr")) { s.Free(); return; }
  void** own = d3dsub::g_own;
  auto keep = [&](const char* what) {
    CHECK(*reinterpret_cast<void***>(s.ctx) == own, "vptr: rewritten by %s", what);
    CHECK(*reinterpret_cast<void***>(d3dsub::g_mtObj) == d3dsub::g_mtOwn, "vptr: ID3D11Multithread's rewritten by %s", what);
  };
  const float col[4] = {1, 0, 0, 1};
  s.ctx->ClearRenderTargetView(s.rtv[0], col); s.ctx->Flush(); keep("Flush");
  s.ctx->ClearRenderTargetView(s.rtv[0], col); keep("Clear after Flush");
  ID3D11DeviceContext* def = nullptr; s.dev->CreateDeferredContext(0, &def);
  def->ClearRenderTargetView(s.rtv[1], col); ID3D11CommandList* cl = nullptr; def->FinishCommandList(FALSE, &cl);
  s.ctx->ExecuteCommandList(cl, FALSE); keep("ExecuteCommandList");
  s.ctx->ClearState(); keep("ClearState");
  ID3D11Multithread* mt = nullptr; s.ctx->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&mt));
  if (mt) { mt->SetMultithreadProtected(TRUE); keep("SetMultithreadProtected(TRUE)"); s.ctx->ClearState(); keep("ClearState protected");
            s.ctx->ClearRenderTargetView(s.rtv[0], col); mt->SetMultithreadProtected(FALSE); keep("SetMultithreadProtected(FALSE)");
            CHECK(!mt->GetMultithreadProtected(), "vptr: GetMultithreadProtected does not return the app's value");
            mt->Enter(); s.ctx->ClearRenderTargetView(s.rtv[0], col); mt->Leave(); keep("ID3D11Multithread Enter / Leave");
            mt->Release(); }
  ID3D11Device1* d1 = nullptr; s.dev->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&d1));
  if (d1) { D3D_FEATURE_LEVEL f = D3D_FEATURE_LEVEL_11_1, got; ID3DDeviceContextState* st = nullptr, *prev = nullptr;
    if (SUCCEEDED(d1->CreateDeviceContextState(0, &f, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), &got, &st))) {
      s.c1->SwapDeviceContextState(st, &prev); keep("SwapDeviceContextState"); s.ctx->ClearState(); keep("ClearState after swap");
      s.c1->SwapDeviceContextState(prev, nullptr); keep("SwapDeviceContextState back"); SafeRelease(prev); SafeRelease(st); }
    d1->Release(); }
  auto px = s.Read(s.rt[0]); keep("Map READ");
  CHECK(px.size() == 128 * 128 * 4 && px[0] == 255 && px[1] == 0, "vptr: cleared colour not read back (%u %u)", px.empty() ? 0u : px[0], px.size() > 1 ? px[1] : 0u);
  SafeRelease(cl); SafeRelease(def);
  d3dsub::End(); d3dsub::Uninstall();
  s.Free();
}

// The live pause and the lock probe (d3d11_submit.h): the switch rules, the log records, the probe's gates.
void TestPauseProbe() {
  Scene s; if (!s.Make(D3D_DRIVER_TYPE_WARP, false)) { CHECK(false, "pause: no WARP device"); return; }
  if (!Install(s.ctx, "pause")) { s.Free(); return; }
  d3dsub::SetPause(false);
  d3dsub::SwitchRec rec{};
  while (d3dsub::PopSwitch(&rec)) {}
  const uint32_t n0 = d3dsub::g_probeN.load(), seq0 = d3dsub::g_swSeq;
  d3dsub::MtProbe();
  CHECK(d3dsub::g_probeN.load() == n0, "pause: the lock probe ran with the window open");
  CHECK(!d3dsub::TrySwitch(true, 1), "pause: a switch without a request");
  d3dsub::SetPause(true);
  { d3dsub::Section sec(d3dsub::wXr);
    CHECK(!d3dsub::TrySwitch(true, 2) && d3dsub::Active(), "pause: the window closed inside a Section"); }
  s.ctx->Draw(3, 0);
  CHECK(d3dsub::TrySwitch(true, 3) && !d3dsub::Active(), "pause: the window did not close at a safe point");
  CHECK(d3dsub::PopSwitch(&rec) && rec.open == 0 && rec.frame == 3 && rec.seq == seq0 + 1 && rec.qpc > 0, "pause: no close record");
  CHECK(!d3dsub::TrySwitch(true, 4), "pause: a second close");
  CHECK(!d3dsub::Killed() && !d3dsub::KillRequested(), "pause: counted as a kill");
  d3dsub::MtProbe(); d3dsub::MtProbe();
  CHECK(d3dsub::g_probeN.load() == n0 + 2, "pause: the lock probe did not run with the window closed");
  CHECK(d3dsub::g_probeHot[n0 % d3dsub::kProbeRing].load() > 0 && d3dsub::g_probeMedian[n0 % d3dsub::kProbeRing].load() > 0, "pause: empty probe samples");
  s.ctx->Draw(3, 0); s.ctx->Flush();   // closed: straight to d3d11
  d3dsub::SetPause(false);
  CHECK(!d3dsub::TrySwitch(false, 5) && !d3dsub::Active(), "pause: the window opened while not ready");
  CHECK(d3dsub::TrySwitch(true, 6) && d3dsub::Active(), "pause: the window did not reopen");
  CHECK(d3dsub::PopSwitch(&rec) && rec.open == 1 && rec.seq == seq0 + 2, "pause: no open record");
  auto px = s.Read(s.rt[0]); CHECK(px.size() == 128 * 128 * 4, "pause: read-back after reopening");
  d3dsub::SetPause(true); d3dsub::TrySwitch(true, 7);
  d3dsub::SetPause(false);
  // The kill path lets go of the swapped-out context states it holds (as End does): after a kill the window never
  // opens again, so nothing else would release them before the process ends.
  CHECK(d3dsub::TrySwitch(true, 9) && d3dsub::Active(), "kill: the window is open before the kill");
  int savedBefore = 0, savedAfter = 0;
  bool swapped = false;
  ULONG stRefs = 0;
  ID3DDeviceContextState* st = nullptr;
  ID3D11Device1* d1 = nullptr; s.dev->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&d1));
  if (d1 && s.c1) {
    D3D_FEATURE_LEVEL f = D3D_FEATURE_LEVEL_11_1, got; ID3DDeviceContextState* prev = nullptr;
    if (SUCCEEDED(d1->CreateDeviceContextState(0, &f, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), &got, &st))) {
      s.c1->SwapDeviceContextState(st, &prev);
      s.c1->SwapDeviceContextState(prev, nullptr);   // st is swapped out: its shadow saved, st held
      SafeRelease(prev);
      swapped = true;
    }
  }
  SafeRelease(d1);
  for (const d3dsub::SavedShadow& x : d3dsub::g_saved) savedBefore += x.state != nullptr;
  d3dsub::Kill("test");
  s.ctx->Flush();   // the producer's next call closes the window
  for (const d3dsub::SavedShadow& x : d3dsub::g_saved) savedAfter += x.state != nullptr;
  if (st) { st->AddRef(); stRefs = st->Release(); }   // ours only
  CHECK(!d3dsub::Active() && savedAfter == 0 && (!swapped || (savedBefore > 0 && stRefs == 1)),
        "kill: swapped-out context states still held after the window closed (%d before, %d after, refs %lu)",
        savedBefore, savedAfter, stRefs);
  SafeRelease(st);
  CHECK(!d3dsub::TrySwitch(true, 8), "pause: a switch after a kill request");
  d3dsub::End(); d3dsub::Uninstall();
  s.Free();
}

// r10: the worker is woken (SetEvent, a kernel call) only when it sleeps. Drains back to back on a busy worker take
// (almost) no wake; a drain after the worker fell asleep wakes it (it completes, and the wake is counted).
void TestWake() {
  Scene s; if (!s.Make(D3D_DRIVER_TYPE_WARP, false)) { CHECK(false, "wake: no WARP device"); return; }
  if (!Install(s.ctx, "wake")) { s.Free(); return; }
  const float col[4] = {0, 0, 0, 0};
  const uint64_t w0 = d3dsub::g_stats.wakes.load();
  for (int i = 0; i < 2000; ++i) { s.ctx->ClearRenderTargetView(s.rtv[i & 1], col); d3dsub::Drain(d3dsub::wGetter); }
  const uint64_t hot = d3dsub::g_stats.wakes.load() - w0;
  CHECK(hot < 200, "wake: %llu wakes for 2000 drains on a busy worker (a SetEvent per drain is back)", static_cast<unsigned long long>(hot));
  bool woke = false, slept = false;
  for (int t = 0; t < 20 && !woke; ++t) {   // the worker wakes every 1 ms on its own: retried until a drain caught it asleep
    for (int i = 0; i < 200 && !(slept = d3dsub::g_sleeping.load()); ++i) Sleep(1);
    const uint64_t w1 = d3dsub::g_stats.wakes.load();
    s.ctx->ClearRenderTargetView(s.rtv[0], col);
    d3dsub::Drain(d3dsub::wGetter);   // returns only once the worker replayed the clear
    woke = d3dsub::g_stats.wakes.load() > w1;
  }
  CHECK(slept, "wake: the idle worker never went to sleep");
  CHECK(woke, "wake: no drain on a sleeping worker counted a wake in 20 tries");
  auto px = s.Read(s.rt[0]); CHECK(px.size() == 128 * 128 * 4 && px[0] == 0, "wake: read-back after the drains");
  d3dsub::End(); d3dsub::Uninstall();
  s.Free();
}

// ---------------------------------------------------------------------------------------------------------------
// getters: the shadow's answer (through the private table) vs d3d11's own (its in-object entry, after a drain)
ID3D11DeviceContext* g_gc = nullptr;
template <class... A> void Sh(int slot, A... a) { reinterpret_cast<void(STDMETHODCALLTYPE*)(void*, A...)>((*reinterpret_cast<void***>(g_gc))[slot])(g_gc, a...); }
template <class... A> void Re(int slot, A... a) { reinterpret_cast<void(STDMETHODCALLTYPE*)(void*, A...)>(d3dsub::g_obj[slot])(g_gc, a...); }
void Rel(IUnknown** p, int n) { for (int i = 0; i < n; ++i) if (p[i]) { p[i]->Release(); p[i] = nullptr; } }

// names of the getter scene's objects (mismatch reports)
std::vector<std::pair<const void*, std::string>> g_names;
const char* NameOf(const void* p) {
  if (!p) return "null";
  for (auto& n : g_names) if (n.first == p) return n.second.c_str();
  return "?";
}
int g_opKind = -1, g_opIndex = -1;
char g_opDesc[200] = {};
bool g_noClear = false;
uint32_t g_onlySeed = 0;  // --getters: that run only   // getter scene: no ClearState / ExecuteCommandList(FALSE) (the taint list must not fill up)
struct Cmp {
  const char* label; int bad = 0, compares = 0;
  void Fail(const char* what, int i, const void* a, const void* b) {
    if (++bad <= 12)
      std::printf("%s: getter mismatch after op %d (kind %d, stage %d: %s): %s [%d]: shadow %p (%s), d3d11 %p (%s)\n", label, g_opIndex,
                  g_opKind / 10, g_opKind % 10, g_opDesc, what, i, a, NameOf(a), b, NameOf(b));
  }
  void Ptrs(const char* what, IUnknown** a, IUnknown** b, int n) { for (int i = 0; i < n; ++i) if (a[i] != b[i]) Fail(what, i, a[i], b[i]); Rel(a, n); Rel(b, n); }
  void U32(const char* what, const UINT* a, const UINT* b, int n) {
    for (int i = 0; i < n; ++i) if (a[i] != b[i]) Fail(what, i, reinterpret_cast<const void*>(static_cast<uintptr_t>(a[i])), reinterpret_cast<const void*>(static_cast<uintptr_t>(b[i])));
  }
  void Bytes(const char* what, const void* a, const void* b, size_t n) { if (memcmp(a, b, n)) Fail(what, 0, a, b); }
};

void CompareAll(Cmp& m) {
  using namespace d3dsub;
  ++m.compares;
  static const int kSrv[kStages] = {sVSGetSRV, sHSGetSRV, sDSGetSRV, sGSGetSRV, sPSGetSRV, sCSGetSRV};
  static const int kSamp[kStages] = {sVSGetSamp, sHSGetSamp, sDSGetSamp, sGSGetSamp, sPSGetSamp, sCSGetSamp};
  static const int kCb[kStages] = {sVSGetCB, sHSGetCB, sDSGetCB, sGSGetCB, sPSGetCB, sCSGetCB};
  static const int kCb1[kStages] = {sVSGetCB1, sHSGetCB1, sDSGetCB1, sGSGetCB1, sPSGetCB1, sCSGetCB1};
  static const int kSh[kStages] = {sVSGetShader, sHSGetShader, sDSGetShader, sGSGetShader, sPSGetShader, sCSGetShader};
  static const char* kStageName[kStages] = {"VS", "HS", "DS", "GS", "PS", "CS"};
  char what[64];
  // every shadow answer first (each may resync its group), then one drain, then d3d11's answers
  static IUnknown *aSrv[kStages][kSrvN], *aSamp[kStages][kSampN], *aCb[kStages][kCbN], *aCb1[kStages][kCbN], *aSh[kStages];
  static UINT aFirst[kStages][kCbN], aNum[kStages][kCbN], aNci[kStages];
  constexpr UINT kInstCap = 4;
  ID3D11ClassInstance* const kInstSentinel = reinterpret_cast<ID3D11ClassInstance*>(static_cast<uintptr_t>(0x5e5e5e50));
  static ID3D11ClassInstance *aInst[kStages][kInstCap], *bInst[kStages][kInstCap];
  static IUnknown *aShI[kStages], *bShI[kStages];
  static UINT aInstN[kStages], bInstN[kStages];
  for (int st = 0; st < kStages; ++st) {
    Sh(kSrv[st], 0u, static_cast<UINT>(kSrvN), aSrv[st]);
    Sh(kSamp[st], 0u, static_cast<UINT>(kSampN), aSamp[st]);
    Sh(kCb[st], 0u, static_cast<UINT>(kCbN), aCb[st]);
    Sh(kCb1[st], 0u, static_cast<UINT>(kCbN), aCb1[st], aFirst[st], aNum[st]);
    aNci[st] = 77; Sh(kSh[st], &aSh[st], static_cast<ID3D11ClassInstance**>(nullptr), &aNci[st]);
    // r10: with an instance array and its capacity (the payload's state savers): answered from the shadow when the
    // shader has no instances; the array is compared too (what d3d11 leaves in it)
    for (auto& e : aInst[st]) e = kInstSentinel;
    aInstN[st] = kInstCap; Sh(kSh[st], &aShI[st], aInst[st], &aInstN[st]);
  }
  IUnknown* aLay = nullptr; Sh(sIAGetLayout, &aLay);
  IUnknown* aVb[kVbN] = {}; UINT aStr[kVbN], aOff[kVbN]; Sh(sIAGetVB, 0u, static_cast<UINT>(kVbN), aVb, aStr, aOff);
  IUnknown* aIb = nullptr; DXGI_FORMAT aIbF = DXGI_FORMAT_FORCE_UINT; UINT aIbO = 77; Sh(sIAGetIB, &aIb, &aIbF, &aIbO);
  D3D11_PRIMITIVE_TOPOLOGY aTopo{}; Sh(sIAGetTopo, &aTopo);
  IUnknown* aRt[8] = {}; IUnknown* aDs = nullptr; Sh(sOMGetRT, 8u, aRt, &aDs);
  IUnknown* aRt2[8] = {}; IUnknown* aDs2 = nullptr; IUnknown* aU[kUavN] = {};
  Sh(sOMGetRTUAV, 8u, aRt2, &aDs2, 0u, static_cast<UINT>(g_uavSlots), aU);
  IUnknown* aU3[3] = {}; Sh(sOMGetRTUAV, 0u, static_cast<IUnknown**>(nullptr), static_cast<IUnknown**>(nullptr), 1u, 3u, aU3);
  IUnknown* aBl = nullptr; float aBf[4] = {9, 9, 9, 9}; UINT aMask = 7; Sh(sOMGetBlend, &aBl, aBf, &aMask);
  IUnknown* aDss = nullptr; UINT aRef = 77; Sh(sOMGetDepth, &aDss, &aRef);
  IUnknown* aRs = nullptr; Sh(sRSGetState, &aRs);
  UINT aNv0 = 0; Sh(sRSGetVP, &aNv0, static_cast<D3D11_VIEWPORT*>(nullptr));
  D3D11_VIEWPORT aVp[16]; memset(aVp, 0xAB, sizeof(aVp)); UINT aNv = 16; Sh(sRSGetVP, &aNv, aVp);
  D3D11_VIEWPORT aVp1[16]; memset(aVp1, 0xAB, sizeof(aVp1)); UINT aNv1 = 1; Sh(sRSGetVP, &aNv1, aVp1);
  UINT aNs0 = 0; Sh(sRSGetScissor, &aNs0, static_cast<D3D11_RECT*>(nullptr));
  D3D11_RECT aSc[16]; memset(aSc, 0xAB, sizeof(aSc)); UINT aNs = 16; Sh(sRSGetScissor, &aNs, aSc);
  D3D11_RECT aSc2[16]; memset(aSc2, 0xAB, sizeof(aSc2)); UINT aNs2 = 2; Sh(sRSGetScissor, &aNs2, aSc2);
  IUnknown* aCu[kUavN] = {}; Sh(sCSGetUAV, 0u, static_cast<UINT>(g_uavSlots), aCu);
  IUnknown* aSo[4] = {}; Sh(sSOGetTargets, 4u, aSo);
  IUnknown* aPr = nullptr; BOOL aPv = 7; Sh(sGetPredication, &aPr, &aPv);

  Drain(wEnd);   // the ring empty: d3d11's state is the producer's
  static IUnknown *bSrv[kStages][kSrvN], *bSamp[kStages][kSampN], *bCb[kStages][kCbN], *bCb1[kStages][kCbN], *bSh[kStages];
  static UINT bFirst[kStages][kCbN], bNum[kStages][kCbN], bNci[kStages];
  for (int st = 0; st < kStages; ++st) {
    Re(kSrv[st], 0u, static_cast<UINT>(kSrvN), bSrv[st]);
    Re(kSamp[st], 0u, static_cast<UINT>(kSampN), bSamp[st]);
    Re(kCb[st], 0u, static_cast<UINT>(kCbN), bCb[st]);
    Re(kCb1[st], 0u, static_cast<UINT>(kCbN), bCb1[st], bFirst[st], bNum[st]);
    bNci[st] = 77; Re(kSh[st], &bSh[st], static_cast<ID3D11ClassInstance**>(nullptr), &bNci[st]);
    snprintf(what, sizeof what, "%sGetShaderResources", kStageName[st]); m.Ptrs(what, aSrv[st], bSrv[st], kSrvN);
    snprintf(what, sizeof what, "%sGetSamplers", kStageName[st]); m.Ptrs(what, aSamp[st], bSamp[st], kSampN);
    snprintf(what, sizeof what, "%sGetConstantBuffers", kStageName[st]); m.Ptrs(what, aCb[st], bCb[st], kCbN);
    snprintf(what, sizeof what, "%sGetConstantBuffers1", kStageName[st]); m.Ptrs(what, aCb1[st], bCb1[st], kCbN);
    snprintf(what, sizeof what, "%sGetConstantBuffers1 first", kStageName[st]); m.U32(what, aFirst[st], bFirst[st], kCbN);
    snprintf(what, sizeof what, "%sGetConstantBuffers1 num", kStageName[st]); m.U32(what, aNum[st], bNum[st], kCbN);
    snprintf(what, sizeof what, "%sGetShader", kStageName[st]); m.Ptrs(what, &aSh[st], &bSh[st], 1);
    snprintf(what, sizeof what, "%sGetShader instances", kStageName[st]); m.U32(what, &aNci[st], &bNci[st], 1);
    for (auto& e : bInst[st]) e = kInstSentinel;
    bInstN[st] = kInstCap; Re(kSh[st], &bShI[st], bInst[st], &bInstN[st]);
    snprintf(what, sizeof what, "%sGetShader (instance array)", kStageName[st]); m.Ptrs(what, &aShI[st], &bShI[st], 1);
    snprintf(what, sizeof what, "%sGetShader (instance array) count", kStageName[st]); m.U32(what, &aInstN[st], &bInstN[st], 1);
    for (UINT k = 0; k < kInstCap; ++k)
      if (aInst[st][k] != bInst[st][k]) { snprintf(what, sizeof what, "%sGetShader instance array", kStageName[st]); m.Fail(what, static_cast<int>(k), aInst[st][k], bInst[st][k]); }
    for (UINT k = 0; k < kInstCap; ++k) {   // what either call handed out (none expected: no class linkage in the scene)
      if (aInst[st][k] && aInst[st][k] != kInstSentinel) aInst[st][k]->Release();
      if (bInst[st][k] && bInst[st][k] != kInstSentinel) bInst[st][k]->Release();
    }
  }
  IUnknown* bLay = nullptr; Re(sIAGetLayout, &bLay); m.Ptrs("IAGetInputLayout", &aLay, &bLay, 1);
  IUnknown* bVb[kVbN] = {}; UINT bStr[kVbN], bOff[kVbN]; Re(sIAGetVB, 0u, static_cast<UINT>(kVbN), bVb, bStr, bOff);
  m.Ptrs("IAGetVertexBuffers", aVb, bVb, kVbN); m.U32("IAGetVertexBuffers strides", aStr, bStr, kVbN); m.U32("IAGetVertexBuffers offsets", aOff, bOff, kVbN);
  IUnknown* bIb = nullptr; DXGI_FORMAT bIbF = DXGI_FORMAT_FORCE_UINT; UINT bIbO = 77; Re(sIAGetIB, &bIb, &bIbF, &bIbO);
  m.Ptrs("IAGetIndexBuffer", &aIb, &bIb, 1); { const UINT x[2] = {static_cast<UINT>(aIbF), aIbO}, y[2] = {static_cast<UINT>(bIbF), bIbO}; m.U32("IAGetIndexBuffer format / offset", x, y, 2); }
  D3D11_PRIMITIVE_TOPOLOGY bTopo{}; Re(sIAGetTopo, &bTopo); { const UINT x = aTopo, y = bTopo; m.U32("IAGetPrimitiveTopology", &x, &y, 1); }
  IUnknown* bRt[8] = {}; IUnknown* bDs = nullptr; Re(sOMGetRT, 8u, bRt, &bDs); m.Ptrs("OMGetRenderTargets", aRt, bRt, 8); m.Ptrs("OMGetRenderTargets dsv", &aDs, &bDs, 1);
  IUnknown* bRt2[8] = {}; IUnknown* bDs2 = nullptr; IUnknown* bU[kUavN] = {};
  Re(sOMGetRTUAV, 8u, bRt2, &bDs2, 0u, static_cast<UINT>(g_uavSlots), bU);
  m.Ptrs("OMGetRenderTargetsAndUAVs rtv", aRt2, bRt2, 8); m.Ptrs("OMGetRenderTargetsAndUAVs dsv", &aDs2, &bDs2, 1); m.Ptrs("OMGetRenderTargetsAndUAVs uav", aU, bU, kUavN);
  IUnknown* bU3[3] = {}; Re(sOMGetRTUAV, 0u, static_cast<IUnknown**>(nullptr), static_cast<IUnknown**>(nullptr), 1u, 3u, bU3); m.Ptrs("OMGetRenderTargetsAndUAVs uav 1..3", aU3, bU3, 3);
  IUnknown* bBl = nullptr; float bBf[4] = {9, 9, 9, 9}; UINT bMask = 7; Re(sOMGetBlend, &bBl, bBf, &bMask);
  m.Ptrs("OMGetBlendState", &aBl, &bBl, 1); m.Bytes("OMGetBlendState factor", aBf, bBf, sizeof(aBf)); m.U32("OMGetBlendState mask", &aMask, &bMask, 1);
  IUnknown* bDss = nullptr; UINT bRef = 77; Re(sOMGetDepth, &bDss, &bRef); m.Ptrs("OMGetDepthStencilState", &aDss, &bDss, 1); m.U32("OMGetDepthStencilState ref", &aRef, &bRef, 1);
  IUnknown* bRs = nullptr; Re(sRSGetState, &bRs); m.Ptrs("RSGetState", &aRs, &bRs, 1);
  UINT bNv0 = 0; Re(sRSGetVP, &bNv0, static_cast<D3D11_VIEWPORT*>(nullptr)); m.U32("RSGetViewports count", &aNv0, &bNv0, 1);
  D3D11_VIEWPORT bVp[16]; memset(bVp, 0xAB, sizeof(bVp)); UINT bNv = 16; Re(sRSGetVP, &bNv, bVp); m.U32("RSGetViewports(16) n", &aNv, &bNv, 1); m.Bytes("RSGetViewports(16)", aVp, bVp, sizeof(aVp));
  D3D11_VIEWPORT bVp1[16]; memset(bVp1, 0xAB, sizeof(bVp1)); UINT bNv1 = 1; Re(sRSGetVP, &bNv1, bVp1); m.U32("RSGetViewports(1) n", &aNv1, &bNv1, 1); m.Bytes("RSGetViewports(1)", aVp1, bVp1, sizeof(aVp1));
  UINT bNs0 = 0; Re(sRSGetScissor, &bNs0, static_cast<D3D11_RECT*>(nullptr)); m.U32("RSGetScissorRects count", &aNs0, &bNs0, 1);
  D3D11_RECT bSc[16]; memset(bSc, 0xAB, sizeof(bSc)); UINT bNs = 16; Re(sRSGetScissor, &bNs, bSc); m.U32("RSGetScissorRects(16) n", &aNs, &bNs, 1); m.Bytes("RSGetScissorRects(16)", aSc, bSc, sizeof(aSc));
  D3D11_RECT bSc2[16]; memset(bSc2, 0xAB, sizeof(bSc2)); UINT bNs2 = 2; Re(sRSGetScissor, &bNs2, bSc2); m.U32("RSGetScissorRects(2) n", &aNs2, &bNs2, 1); m.Bytes("RSGetScissorRects(2)", aSc2, bSc2, sizeof(aSc2));
  IUnknown* bCu[kUavN] = {}; Re(sCSGetUAV, 0u, static_cast<UINT>(g_uavSlots), bCu); m.Ptrs("CSGetUnorderedAccessViews", aCu, bCu, kUavN);
  IUnknown* bSo[4] = {}; Re(sSOGetTargets, 4u, bSo); m.Ptrs("SOGetTargets", aSo, bSo, 4);
  IUnknown* bPr = nullptr; BOOL bPv = 7; Re(sGetPredication, &bPr, &bPv); m.Ptrs("GetPredication", &aPr, &bPr, 1); { const UINT x = aPv, y = bPv; m.U32("GetPredication value", &x, &y, 1); }
}

// Objects of the getter scene beyond Scene's: hazard-prone views (plain and not), stream-out buffer, a second state.
struct Extra {
  ID3D11Texture2D* mip = nullptr; ID3D11RenderTargetView* mipRtv = nullptr; ID3D11ShaderResourceView *mipSrvAll = nullptr, *mipSrv1 = nullptr;
  ID3D11UnorderedAccessView* mipUav = nullptr;
  ID3D11Texture2D* dtex = nullptr; ID3D11DepthStencilView *dDsv = nullptr, *dRoDsv = nullptr; ID3D11ShaderResourceView* dSrv = nullptr;
  ID3D11Buffer* so = nullptr; ID3D11ShaderResourceView* soSrv = nullptr; ID3D11Buffer* bigCb = nullptr;
  ID3DDeviceContextState* state2 = nullptr;
  bool Make(ID3D11Device* dev) {
    D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = 16; td.MipLevels = 2; td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    dev->CreateTexture2D(&td, nullptr, &mip);
    if (!mip) return false;
    dev->CreateRenderTargetView(mip, nullptr, &mipRtv); dev->CreateShaderResourceView(mip, nullptr, &mipSrvAll);
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{}; sd.Format = td.Format; sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; sd.Texture2D.MostDetailedMip = 1; sd.Texture2D.MipLevels = 1;
    dev->CreateShaderResourceView(mip, &sd, &mipSrv1);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{}; ud.Format = td.Format; ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D; ud.Texture2D.MipSlice = 1;
    dev->CreateUnorderedAccessView(mip, &ud, &mipUav);
    td.MipLevels = 1; td.Format = DXGI_FORMAT_R32_TYPELESS; td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    dev->CreateTexture2D(&td, nullptr, &dtex);
    D3D11_DEPTH_STENCIL_VIEW_DESC dd{}; dd.Format = DXGI_FORMAT_D32_FLOAT; dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    dev->CreateDepthStencilView(dtex, &dd, &dDsv); dd.Flags = D3D11_DSV_READ_ONLY_DEPTH; dev->CreateDepthStencilView(dtex, &dd, &dRoDsv);
    sd.Format = DXGI_FORMAT_R32_FLOAT; sd.Texture2D.MostDetailedMip = 0; dev->CreateShaderResourceView(dtex, &sd, &dSrv);
    D3D11_BUFFER_DESC bd{}; bd.ByteWidth = 256; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_SHADER_RESOURCE;
    dev->CreateBuffer(&bd, nullptr, &so);
    D3D11_SHADER_RESOURCE_VIEW_DESC bs{}; bs.Format = DXGI_FORMAT_R32_FLOAT; bs.ViewDimension = D3D11_SRV_DIMENSION_BUFFER; bs.Buffer.FirstElement = 0; bs.Buffer.NumElements = 64;
    if (so) dev->CreateShaderResourceView(so, &bs, &soSrv);
    bd.ByteWidth = 4096 * 16; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; dev->CreateBuffer(&bd, nullptr, &bigCb);
    ID3D11Device1* d1 = nullptr; dev->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&d1));
    if (d1) { D3D_FEATURE_LEVEL f = D3D_FEATURE_LEVEL_11_1, got; d1->CreateDeviceContextState(0, &f, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), &got, &state2); d1->Release(); }
    return mipRtv && mipSrvAll && mipSrv1 && mipUav && dDsv && dRoDsv && dSrv && soSrv && bigCb && state2;
  }
  void Free() {
    SafeRelease(mip); SafeRelease(mipRtv); SafeRelease(mipSrvAll); SafeRelease(mipSrv1); SafeRelease(mipUav);
    SafeRelease(dtex); SafeRelease(dDsv); SafeRelease(dRoDsv); SafeRelease(dSrv); SafeRelease(so); SafeRelease(soSrv); SafeRelease(bigCb); SafeRelease(state2);
  }
};

void CompareAllOnce(Scene& s, Extra& x);
// One random state call: valid ranges; some calls d3d11 refuses (render targets and depth of different sizes, overlaps).
void StateOp(Scene& s, Extra& x, Rng& r, int i) {
  ID3D11DeviceContext* c = s.ctx; ID3D11DeviceContext1* c1 = s.c1;
  ID3D11ShaderResourceView* srvs[] = {nullptr, s.tex[0], s.tex[1], s.tex[2], s.rtSrv[0], s.rtSrv[1], s.uavSrv, x.mipSrvAll, x.mipSrv1, x.dSrv, x.soSrv};
  ID3D11RenderTargetView* rtvs[] = {nullptr, s.rtv[0], s.rtv[1], x.mipRtv};
  ID3D11DepthStencilView* dsvs[] = {nullptr, x.dDsv, x.dRoDsv};
  ID3D11UnorderedAccessView* uavs[] = {nullptr, s.uav, x.mipUav};
  ID3D11Buffer* cbs[] = {nullptr, s.cb, s.cb2, x.bigCb};
  ID3D11Buffer* vbs[] = {nullptr, s.vb, s.dynVb, x.so};
  auto nn = [&](auto& arr) { return arr[r(static_cast<uint32_t>(sizeof(arr) / sizeof(arr[0])))]; };
  // a valid first slot for n slots (start + n <= lim): low slots mostly, the top of the range now and then.
  // Out-of-range calls are left out: d3d11 does not check them without the debug layer (undefined behaviour).
  auto start = [&](UINT lim, UINT n) { const UINT top = lim - n, k = r(9); return k == 0 ? r(top + 1) : k < 3 ? top - (top ? r(2) : 0) : r(top < 3 ? top + 1 : 4); };
  using SrvSet = void(STDMETHODCALLTYPE ID3D11DeviceContext::*)(UINT, UINT, ID3D11ShaderResourceView* const*);
  static const SrvSet kSrvSet[6] = {&ID3D11DeviceContext::VSSetShaderResources, &ID3D11DeviceContext::HSSetShaderResources, &ID3D11DeviceContext::DSSetShaderResources,
                                    &ID3D11DeviceContext::GSSetShaderResources, &ID3D11DeviceContext::PSSetShaderResources, &ID3D11DeviceContext::CSSetShaderResources};
  using SampSet = void(STDMETHODCALLTYPE ID3D11DeviceContext::*)(UINT, UINT, ID3D11SamplerState* const*);
  static const SampSet kSampSet[6] = {&ID3D11DeviceContext::VSSetSamplers, &ID3D11DeviceContext::HSSetSamplers, &ID3D11DeviceContext::DSSetSamplers,
                                      &ID3D11DeviceContext::GSSetSamplers, &ID3D11DeviceContext::PSSetSamplers, &ID3D11DeviceContext::CSSetSamplers};
  using CbSet = void(STDMETHODCALLTYPE ID3D11DeviceContext::*)(UINT, UINT, ID3D11Buffer* const*);
  static const CbSet kCbSet[6] = {&ID3D11DeviceContext::VSSetConstantBuffers, &ID3D11DeviceContext::HSSetConstantBuffers, &ID3D11DeviceContext::DSSetConstantBuffers,
                                  &ID3D11DeviceContext::GSSetConstantBuffers, &ID3D11DeviceContext::PSSetConstantBuffers, &ID3D11DeviceContext::CSSetConstantBuffers};
  using Cb1Set = void(STDMETHODCALLTYPE ID3D11DeviceContext1::*)(UINT, UINT, ID3D11Buffer* const*, const UINT*, const UINT*);
  static const Cb1Set kCb1Set[6] = {&ID3D11DeviceContext1::VSSetConstantBuffers1, &ID3D11DeviceContext1::HSSetConstantBuffers1, &ID3D11DeviceContext1::DSSetConstantBuffers1,
                                    &ID3D11DeviceContext1::GSSetConstantBuffers1, &ID3D11DeviceContext1::PSSetConstantBuffers1, &ID3D11DeviceContext1::CSSetConstantBuffers1};
  const int stg = static_cast<int>(r(6));
  const int kind = static_cast<int>(r(26));
  g_opKind = kind * 10 + stg; g_opIndex = i; g_opDesc[0] = 0;
  switch (kind) {
    case 0: case 1: case 2: { ID3D11ShaderResourceView* v[4] = {nn(srvs), nn(srvs), nn(srvs), nn(srvs)}; const UINT n = 1 + r(4); const UINT st = start(128, n);
              snprintf(g_opDesc, sizeof g_opDesc, "SRV set %u+%u: %s %s %s %s", st, n, NameOf(v[0]), NameOf(v[1]), NameOf(v[2]), NameOf(v[3]));
              (c->*kSrvSet[stg])(st, n, v); break; }
    case 3: { ID3D11SamplerState* v[2] = {r(3) ? s.samp[r(2)] : nullptr, s.samp[r(2)]}; const UINT n = 1 + r(2); (c->*kSampSet[stg])(start(16, n), n, v); break; }
    case 4: { ID3D11Buffer* v[3] = {nn(cbs), nn(cbs), nn(cbs)}; const UINT n = 1 + r(3); (c->*kCbSet[stg])(start(14, n), n, v); break; }
    case 5: { ID3D11Buffer* v[2] = {x.bigCb, r(2) ? x.bigCb : s.cb}; const UINT first[2] = {16 * r(8), 0}, num[2] = {16 * (1 + r(4)), 16};
              const UINT n = 1 + r(2); if (r(4)) (c1->*kCb1Set[stg])(start(14, n), n, v, first, num); else (c1->*kCb1Set[stg])(start(14, n), n, v, nullptr, nullptr); break; }
    case 6: { switch (r(4)) { case 0: c->VSSetShader(r(4) ? s.vs : nullptr, nullptr, 0); break; case 1: c->PSSetShader(r(4) ? s.ps : nullptr, nullptr, 0); break;
                              case 2: c->CSSetShader(r(4) ? s.cs : nullptr, nullptr, 0); break; default: c->GSSetShader(nullptr, nullptr, 0); break; } break; }
    case 7: { ID3D11Buffer* v[2] = {nn(vbs), nn(vbs)}; const UINT str[2] = {16, 4 * r(8)}, off[2] = {16 * r(3), 0}; const UINT n = 1 + r(2); c->IASetVertexBuffers(start(32, n), n, v, str, off); break; }
    case 8: c->IASetIndexBuffer(r(4) ? s.ib : nullptr, r(2) ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 4 * r(3)); break;
    case 9: if (r(2)) c->IASetInputLayout(r(3) ? s.layout : nullptr); else c->IASetPrimitiveTopology(static_cast<D3D11_PRIMITIVE_TOPOLOGY>(r(6))); break;
    case 10: case 11: { ID3D11RenderTargetView* v[3] = {nn(rtvs), nn(rtvs), nn(rtvs)}; const UINT n = r(4); ID3D11DepthStencilView* d = nn(dsvs);
              snprintf(g_opDesc, sizeof g_opDesc, "OMSetRenderTargets %u: %s %s %s, dsv %s", n, NameOf(v[0]), NameOf(v[1]), NameOf(v[2]), NameOf(d));
              c->OMSetRenderTargets(n, v, d); break; }
    case 12: { ID3D11RenderTargetView* v[2] = {nn(rtvs), nn(rtvs)}; ID3D11UnorderedAccessView* u[2] = {nn(uavs), nn(uavs)}; const UINT nrt = r(3);
               snprintf(g_opDesc, sizeof g_opDesc, "OMSetRTUAV nrt %u: %s %s; uav %s %s", nrt, NameOf(v[0]), NameOf(v[1]), NameOf(u[0]), NameOf(u[1]));
               const uint32_t var = r(4);
               { const size_t l = strlen(g_opDesc); snprintf(g_opDesc + l, sizeof g_opDesc - l, " (variant %u)", var); }
               switch (var) {
                 case 0: c->OMSetRenderTargetsAndUnorderedAccessViews(nrt, v, nn(dsvs), nrt + r(2), 1 + r(2), u, nullptr); break;
                 case 1: c->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, nullptr, nullptr, 2 + r(2), 1, u, nullptr); break;
                 case 2: c->OMSetRenderTargetsAndUnorderedAccessViews(nrt, v, nn(dsvs), 0, D3D11_KEEP_UNORDERED_ACCESS_VIEWS, nullptr, nullptr); break;
                 default: c->OMSetRenderTargetsAndUnorderedAccessViews(nrt, v, nn(dsvs), nrt, 1, u, nullptr); break;
               } break; }
    case 13: { ID3D11UnorderedAccessView* u[2] = {nn(uavs), nn(uavs)}; const UINT n = 1 + r(2); const UINT st = start(8, n);
               snprintf(g_opDesc, sizeof g_opDesc, "CSSetUAV %u+%u: %s %s", st, n, NameOf(u[0]), NameOf(u[1]));
               c->CSSetUnorderedAccessViews(st, n, u, nullptr); break; }
    case 14: { const float f[4] = {r(4) / 4.f, 0.5f, 1, 0}; c->OMSetBlendState(r(3) ? s.blend[r(2)] : nullptr, r(3) ? f : nullptr, r(2) ? ~0u : 0x5u); break; }
    case 15: c->OMSetDepthStencilState(r(3) ? s.ds[r(2)] : nullptr, r(256)); break;
    case 16: c->RSSetState(r(3) ? s.rs[r(2)] : nullptr); break;
    case 17: { D3D11_VIEWPORT v[4]; for (int k = 0; k < 4; ++k) v[k] = {static_cast<float>(r(32)), static_cast<float>(k), 8.f + r(8), 8.f, 0, 1}; c->RSSetViewports(r(5), v); break; }
    case 18: { D3D11_RECT v[4]; for (int k = 0; k < 4; ++k) v[k] = {static_cast<LONG>(r(8)), k, static_cast<LONG>(8 + r(8)), 9}; c->RSSetScissorRects(r(5), v); break; }
    case 19: { ID3D11Buffer* v[2] = {r(2) ? x.so : nullptr, nullptr}; const UINT off[2] = {r(2) ? 0u : ~0u, 0}; const UINT n = r(3);
               snprintf(g_opDesc, sizeof g_opDesc, "SOSetTargets %u: %s", n, NameOf(v[0])); c->SOSetTargets(n, v, off); break; }
    case 20: c->SetPredication(r(2) ? s.pred : nullptr, r(2) ? TRUE : FALSE); break;
    case 21: if (r(6) == 0 && !g_noClear) { snprintf(g_opDesc, sizeof g_opDesc, "ClearState"); c->ClearState(); } else { snprintf(g_opDesc, sizeof g_opDesc, "Draw");
               // The state is random: a draw without shaders is not valid (also with no vertices), and the views may not fit
               // the shaders. So the shaders, layout and topology are bound first, and no vertex is drawn.
               c->VSSetShader(s.vs, nullptr, 0); c->PSSetShader(s.ps, nullptr, 0); c->IASetInputLayout(s.layout);
               c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); c->Draw(0, 0); } break;
    case 22: if (r(3) == 0) { const BOOL keep = r(2) || g_noClear ? TRUE : FALSE; snprintf(g_opDesc, sizeof g_opDesc, "ExecuteCommandList(%d)", keep); c->ExecuteCommandList(s.clKeep, keep); } break;
    case 23: if (r(5) == 0) {
               snprintf(g_opDesc, sizeof g_opDesc, "SwapDeviceContextState there and back");
               ID3DDeviceContextState* prev = nullptr; c1->SwapDeviceContextState(x.state2, &prev);
               ID3D11ShaderResourceView* v = nn(srvs); c->PSSetShaderResources(r(3), 1, &v); c->RSSetState(s.rs[1]);
               if (r(2)) CompareAllOnce(s, x);   // the second state's own shadow
               c1->SwapDeviceContextState(prev, nullptr); SafeRelease(prev);
             } break;
    case 24: {   // transient: bound and released right away (its bind queued)
      D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = 4; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
      td.BindFlags = D3D11_BIND_SHADER_RESOURCE; ID3D11Texture2D* t = nullptr; ID3D11ShaderResourceView* v = nullptr;
      s.dev->CreateTexture2D(&td, nullptr, &t); if (t) { s.dev->CreateShaderResourceView(t, nullptr, &v); t->Release(); }
      if (v) { (c->*kSrvSet[stg])(r(8), 1, &v); v->Release(); }
      break; }
    default: { D3D11_MAPPED_SUBRESOURCE m{}; if (SUCCEEDED(c->Map(s.dynVb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) c->Unmap(s.dynVb, 0); (void)i; break; }
  }
}
Cmp* g_cmp = nullptr;
void CompareAllOnce(Scene&, Extra&) { if (g_cmp) CompareAll(*g_cmp); }   // inside a swapped-in state: its own shadow

// Diagnostic (D3DSUB_DIAG_DIRECT=<seed>): the getter scene's calls on d3d11 alone; after each call, every UAV d3d11's
// getters list (CS or OM) is checked live: an SRV of it bound to VS slot 127 must come back NULL. The first call after
// which d3d11 lists a UAV it no longer enforces is printed with the calls before it.
void DiagDirect(D3D_DRIVER_TYPE type, const char* dev, uint32_t seed) {
  Scene s; Extra x;
  if (!s.Make(type, false) || !x.Make(s.dev)) { s.Free(); x.Free(); return; }
  g_names.clear();
  auto nm = [&](const void* o, const char* n) { g_names.push_back({o, n}); };
  nm(s.uav, "uav"); nm(s.uavSrv, "uavSrv"); nm(x.mipUav, "mipUav"); nm(x.mipSrv1, "mipSrv1"); nm(x.mipRtv, "mipRtv"); nm(x.mipSrvAll, "mipSrvAll");
  nm(s.rtv[0], "rtv0"); nm(s.rtv[1], "rtv1"); nm(s.rtSrv[0], "rtSrv0"); nm(s.rtSrv[1], "rtSrv1"); nm(x.dDsv, "dDsv"); nm(x.dRoDsv, "dRoDsv");
  nm(x.dSrv, "dSrv"); nm(x.so, "so"); nm(x.soSrv, "soSrv");
  for (int k = 0; k < 3; ++k) nm(s.tex[k], k == 0 ? "tex0" : k == 1 ? "tex1" : "tex2");
  g_cmp = nullptr;
  Rng r{seed};
  ID3D11DeviceContext* c = s.ctx;
  static char hist[40][220];
  bool wasDead = false; int reports = 0;
  for (int i = 0; i < 3000; ++i) {
    StateOp(s, x, r, i);
    snprintf(hist[i % 40], sizeof hist[0], "op %d kind %d stage %d: %s", i, g_opKind / 10, g_opKind % 10, g_opDesc);
    (void)r(7);
    const struct { ID3D11UnorderedAccessView* u; ID3D11ShaderResourceView* v; } pairs[] = {{s.uav, s.uavSrv}, {x.mipUav, x.mipSrv1}};
    ID3D11UnorderedAccessView* cs[64] = {}; c->CSGetUnorderedAccessViews(0, static_cast<UINT>(d3dsub::g_uavSlots), cs);
    ID3D11UnorderedAccessView* om[8] = {}; c->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, 8, om);
    const char* dead = nullptr; int where = -1, slot = -1;
    for (auto& p : pairs) {
      for (int k = 0; k < 64 && !dead; ++k)
        if (cs[k] == p.u || (k < 8 && om[k] == p.u)) {
          ID3D11ShaderResourceView* saved = nullptr; c->VSGetShaderResources(127, 1, &saved);
          c->VSSetShaderResources(127, 1, &p.v);
          ID3D11ShaderResourceView* got = nullptr; c->VSGetShaderResources(127, 1, &got);
          if (got) { dead = NameOf(p.u); where = cs[k] == p.u ? 0 : 1; slot = k; }
          SafeRelease(got);
          c->VSSetShaderResources(127, 1, &saved); SafeRelease(saved);
        }
    }
    for (auto& u : cs) SafeRelease(u);
    for (auto& u : om) SafeRelease(u);
    // every onset (dead now, not after the call before) with the 16 calls before it; at most 12 reports
    if (dead && !wasDead && reports < 12) {
      ++reports;
      std::printf("%s diag seed %u: after op %d d3d11 lists %s (%s slot %d) but binds its SRV:\n", dev, seed, i, dead, where ? "OM" : "CS", slot);
      for (int k = i >= 15 ? i - 15 : 0; k <= i; ++k) std::printf("  %s\n", hist[k % 40]);
    }
    wasDead = dead != nullptr;
  }
  s.Free(); x.Free();
}

// A lost device (a GPU error) otherwise shows nowhere: the getters and even equal empty read-backs still compare.
void NoteLost(ID3D11Device* dev, const char* label, uint32_t seed) {
  if (const HRESULT lost = dev->GetDeviceRemovedReason(); lost != S_OK) std::printf("%s seed %u: the device was lost, 0x%08lx\n", label, seed, lost);
}

void TestGetters(D3D_DRIVER_TYPE type, const char* dev) {
  if (const char* d = getenv("D3DSUB_DIAG_DIRECT")) { DiagDirect(type, dev, static_cast<uint32_t>(strtoul(d, nullptr, 10))); return; }
  // three seeds of 3000 calls, then a long one with no ClearState / ExecuteCommandList(FALSE) (taints must not pile
  // up). In every run, now and then a few calls (and their comparisons) run inside a Section (OpenXR or Present kind):
  // the payload's direct calls, answered from the shadow in bypass mode.
  struct Run { uint32_t seed; int ops; bool noClear; bool toggle = false; };
  // The last two also close and open the window at random points ([D3D] SubmitThreadPause: SetPause + TrySwitch, as
  // the payload does at an xrEndFrame return; inside a Section TrySwitch refuses, as it must).
  for (const Run run : {Run{4242u, 3000, false}, Run{99u, 3000, false}, Run{31337u, 3000, false}, Run{20261208u, 9000, true},
                        Run{2468u, 6000, false, true}, Run{1357u, 9000, true, true}}) {
    const uint32_t seed = run.seed;
    if (g_onlySeed && seed != g_onlySeed) continue;
    g_noClear = run.noClear;
    Scene s; Extra x;
    if (!s.Make(type, false) || !x.Make(s.dev)) { std::printf("%s: no device, getter scene skipped\n", dev); s.Free(); x.Free(); return; }
    char label[64]; snprintf(label, sizeof label, "%s getters seed %u", dev, seed);
    s.ctx->Begin(s.pred); s.ctx->End(s.pred);   // SetPredication on a query never issued is not valid
    if (!Install(s.ctx, label)) { x.Free(); s.Free(); return; }
    g_gc = s.ctx;
    Cmp m{label}; g_cmp = &m;
    Rng r{seed};
    const uint64_t res0 = d3dsub::g_stats.resyncs.load(), hit0 = d3dsub::g_stats.getterHits.load(), ex0 = d3dsub::g_stats.hazardExact.load(),
                   un0 = d3dsub::g_stats.hazardUnknown.load(), def0 = d3dsub::g_stats.deferred.load();
    g_names.clear();
    auto nm = [&](const void* o, const char* n, int k = -1) {
      char b[48];
      if (k >= 0) snprintf(b, sizeof b, "%s%d", n, k); else snprintf(b, sizeof b, "%s", n);
      g_names.push_back({o, b});
    };
    for (int k = 0; k < 16; ++k) nm(s.tex[k], "tex", k);
    for (int k = 0; k < 2; ++k) { nm(s.rtv[k], "rtv", k); nm(s.rtSrv[k], "rtSrv", k); nm(s.samp[k], "samp", k); }
    nm(s.uav, "uav"); nm(s.uavSrv, "uavSrv"); nm(s.dsv, "dsv"); nm(s.cb, "cb"); nm(s.cb2, "cb2"); nm(s.vb, "vb"); nm(s.dynVb, "dynVb"); nm(s.ib, "ib");
    nm(x.mipRtv, "mipRtv"); nm(x.mipSrvAll, "mipSrvAll"); nm(x.mipSrv1, "mipSrv1"); nm(x.mipUav, "mipUav"); nm(x.dDsv, "dDsv"); nm(x.dRoDsv, "dRoDsv");
    nm(x.dSrv, "dSrv"); nm(x.so, "so"); nm(x.soSrv, "soSrv"); nm(x.bigCb, "bigCb");
    const bool every = getenv("D3DSUB_GETTER_EVERY") != nullptr;   // compare after every call (finds the first wrong one)
    Rng rs{seed ^ 0x5ec7u};   // sections: their own stream, so the calls are the same as without them
    int secLeft = 0, sections = 0;
    Rng rt{seed ^ 0x7091eu};   // toggles: their own stream, so the calls are the same as without them
    int switches = 0, openOps = 0, closedOps = 0, refusedInSection = 0;
    for (int i = 0; i < run.ops; ++i) {
      if (!secLeft && rs(25) == 0) {
        d3dsub::SectionEnter(rs(2) ? d3dsub::wPresent : d3dsub::wXr);
        secLeft = 1 + static_cast<int>(rs(8)); ++sections;
      }
      if (run.toggle) {
        // a request now and then, applied at the next try (every few calls); tries inside a Section included
        if (rt(23) == 0) d3dsub::SetPause(!d3dsub::PauseRequested());
        if (rt(3) == 0) {
          const bool before = d3dsub::Active();
          const bool inSection = d3dsub::g_bypass > 0;
          if (d3dsub::TrySwitch(true, static_cast<uint64_t>(i))) {
            ++switches;
            CHECK(before != d3dsub::Active(), "%s: a switch left the window as it was", label);
            CHECK(!inSection, "%s: a switch inside a Section", label);
          } else if (inSection && d3dsub::PauseRequested() == before) ++refusedInSection;
        }
        if (d3dsub::Active()) ++openOps; else ++closedOps;
      }
      StateOp(s, x, r, i);
      static char hist[24][220];
      snprintf(hist[i % 24], sizeof hist[0], "op %d kind %d stage %d%s: %s", i, g_opKind / 10, g_opKind % 10, secLeft ? " (section)" : "", g_opDesc);
      if (r(7) == 0 || every) CompareAll(m);
      if (secLeft && --secLeft == 0) d3dsub::SectionLeave();
      if (every && m.bad) {   // the shadow's outputs list at the first difference
        for (int k = i >= 23 ? i - 23 : 0; k <= i; ++k) std::printf("  %s\n", hist[k % 24]);
        nm(s.uavTex, "T:uavTex"); nm(s.rt[0], "T:rt0"); nm(s.rt[1], "T:rt1"); nm(s.depth, "T:depth"); nm(x.mip, "T:mip"); nm(x.dtex, "T:dtex");
        const d3dsub::Shadow& h = *d3dsub::g_sh;
        std::printf("%s: unknown groups %llx; shadow outputs:", label, static_cast<unsigned long long>(d3dsub::g_unknown));
        for (uint32_t k = 0; k < h.nOuts; ++k) std::printf(" [%s where %d slot %d plain %d]", NameOf(h.outs[k].res), h.outs[k].where, h.outs[k].slot, h.outs[k].plain);
        std::printf("\n");
        break;
      }
    }
    if (secLeft) d3dsub::SectionLeave();
    if (run.toggle) {   // the run ends with the window open (the mutation check below needs the shadow)
      CompareAll(m);
      d3dsub::SetPause(false);
      d3dsub::TrySwitch(true, static_cast<uint64_t>(run.ops));
      CHECK(d3dsub::Active(), "%s: the window did not reopen at the end", label);
      std::printf("%s: %d window switches (%d refused inside a Section), %d calls with the window open, %d closed\n", label, switches,
                  refusedInSection, openOps, closedOps);
      CHECK(switches >= 40 && openOps > 500 && closedOps > 500, "%s: the toggle run did not switch enough (%d switches, %d open, %d closed)", label, switches, openOps, closedOps);
      uint32_t n = 0; d3dsub::SwitchRec rec;
      while (d3dsub::PopSwitch(&rec)) ++n;
      CHECK(n + d3dsub::g_swDropped.load() >= static_cast<uint32_t>(switches), "%s: %u switch records logged for %d switches", label, n, switches);
    }
    CompareAll(m);
    std::printf("%s: %d calls, %d sections, taint list %u%s\n", label, run.ops, sections, d3dsub::g_nTaint, d3dsub::g_taintAll ? " (full: every resource)" : "");
    CHECK(sections > 0, "%s: no Section reached", label);
    if (run.noClear) CHECK(!d3dsub::g_taintAll, "%s: the taint list filled up in a run without ClearState", label);
    // mutation: one shadow entry corrupted on purpose must be reported (then marked unknown: read back next time)
    {
      const int before = m.bad;
      d3dsub::Drain(d3dsub::wEnd);
      Sh(d3dsub::sPSGetSRV, 0u, 0u, static_cast<IUnknown**>(nullptr));   // groups known (resync if needed)
      ID3D11ShaderResourceView* tmp[1] = {}; s.ctx->PSGetShaderResources(5, 1, tmp); SafeRelease(tmp[0]);
      void* saved = d3dsub::g_sh->st[d3dsub::kPS].srv[5];
      d3dsub::g_sh->st[d3dsub::kPS].srv[5] = saved == s.tex[7] ? static_cast<void*>(s.tex[8]) : static_cast<void*>(s.tex[7]);
      const int quietBad = m.bad; m.bad = 1000;   // keep the expected report out of the log
      CompareAll(m);
      const bool caught = m.bad > 1000;
      m.bad = quietBad;
      d3dsub::g_sh->st[d3dsub::kPS].srv[5] = saved;
      d3dsub::Unknown(d3dsub::GSrv(d3dsub::kPS));
      CHECK(caught && m.bad == before, "%s: a corrupted shadow entry was not reported by the comparison", label);
    }
    g_cmp = nullptr;
    std::printf("%s: %d comparisons, %d mismatching fields; getters from the shadow %llu, read-backs %llu, hazards exact %llu / unknown %llu, releases deferred %llu\n",
                label, m.compares, m.bad, static_cast<unsigned long long>(d3dsub::g_stats.getterHits.load() - hit0),
                static_cast<unsigned long long>(d3dsub::g_stats.resyncs.load() - res0), static_cast<unsigned long long>(d3dsub::g_stats.hazardExact.load() - ex0),
                static_cast<unsigned long long>(d3dsub::g_stats.hazardUnknown.load() - un0), static_cast<unsigned long long>(d3dsub::g_stats.deferred.load() - def0));
    CHECK(m.bad == 0, "%s: %d getter fields differ from d3d11's", label, m.bad);
    CHECK(d3dsub::g_stats.hazardExact.load() > ex0, "%s: no exact hazard emulated (the scene does not reach the rule)", label);
    d3dsub::End(); d3dsub::Uninstall();
    s.ctx->Flush(); NoteLost(s.dev, label, seed);
    x.Free(); s.Free();
  }
  g_noClear = false;
}

// ---------------------------------------------------------------------------------------------------------------
// deferred final release
void TestRelease() {
  Scene s; if (!s.Make(D3D_DRIVER_TYPE_WARP, false)) { CHECK(false, "release: no WARP device"); return; }
  std::atomic<int> dead{0};
  D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = 4; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  ID3D11Texture2D* t = nullptr; ID3D11ShaderResourceView* v = nullptr;
  ID3D11ShaderResourceView* none = nullptr;
  // 0. d3d11's own behaviour (no submit): bound, released, unbound; destroyed by the next Flush at the latest
  s.dev->CreateTexture2D(&td, nullptr, &t); s.dev->CreateShaderResourceView(t, nullptr, &v); t->Release();
  Watch(v, &dead);
  s.ctx->PSSetShaderResources(0, 1, &v); v->Release();
  const int directBound = dead.load();
  s.ctx->PSSetShaderResources(0, 1, &none); s.ctx->Flush();
  const int directDone = dead.load();
  std::printf("release: d3d11 alone: destroyed while bound %d, after unbind + Flush %d\n", directBound, directDone);
  CHECK(directBound == 0 && directDone == 1, "release: d3d11's own lifetime is not the one this test assumes");
  dead.store(0);
  if (!Install(s.ctx, "release")) { s.Free(); return; }
  // 1. released while its bind is queued: alive until the worker passed the bind, destroyed after the drain
  s.dev->CreateTexture2D(&td, nullptr, &t); s.dev->CreateShaderResourceView(t, nullptr, &v); t->Release();
  Watch(v, &dead);
  const uint64_t d0 = d3dsub::g_stats.deferred.load();
  // keep the worker busy so the bind stays queued
  for (int k = 0; k < 2000; ++k) s.ctx->PSSetShaderResources(1, 1, &s.tex[k & 15]);
  s.ctx->PSSetShaderResources(0, 1, &v);
  const ULONG rc = v->Release();
  const bool deferredNow = d3dsub::g_stats.deferred.load() == d0 + 1;
  CHECK(rc == 0, "release: the final release returned %lu", rc);
  s.ctx->PSSetShaderResources(0, 1, &none);
  if (deferredNow) CHECK(dead.load() == 0, "release: destroyed while its bind was still queued");
  s.ctx->Flush();   // drains (runs the queued release), then d3d11's Flush as in case 0
  CHECK(dead.load() == 1, "release: not destroyed after unbind + Flush (sentinel %d, deferred %d)", dead.load(), deferredNow);
  // 2. a getter handing out an object whose last reference the queue holds revives it (d3d11's own getter would)
  s.dev->CreateTexture2D(&td, nullptr, &t); s.dev->CreateShaderResourceView(t, nullptr, &v); t->Release();
  Watch(v, &dead);
  for (int k = 0; k < 2000; ++k) s.ctx->PSSetShaderResources(1, 1, &s.tex[k & 15]);
  s.ctx->PSSetShaderResources(0, 1, &v); v->Release();
  ID3D11ShaderResourceView* got = nullptr; s.ctx->PSGetShaderResources(0, 1, &got);
  CHECK(got == v && dead.load() == 1, "release: the getter did not hand the bound object back alive");
  if (got) { s.ctx->PSSetShaderResources(0, 1, &none); got->Release(); }
  s.ctx->Flush();
  CHECK(dead.load() == 2, "release: the revived object was not destroyed at its last release (sentinel %d)", dead.load());
  // 3. a release from another thread while the ring is busy: queued (foreign), destroyed after the producer's drain
  s.dev->CreateTexture2D(&td, nullptr, &t); s.dev->CreateShaderResourceView(t, nullptr, &v); t->Release();
  Watch(v, &dead);
  for (int k = 0; k < 2000; ++k) s.ctx->PSSetShaderResources(1, 1, &s.tex[k & 15]);
  d3dsub::Publish();
  std::thread([&] { v->Release(); }).join();
  s.ctx->Flush();
  CHECK(dead.load() == 3, "release: a foreign thread's release was lost (sentinel %d)", dead.load());
  std::printf("release: deferred %llu (other threads %llu), done %llu\n", static_cast<unsigned long long>(d3dsub::g_stats.deferred.load()),
              static_cast<unsigned long long>(d3dsub::g_stats.foreignDeferred.load()), static_cast<unsigned long long>(d3dsub::g_stats.deferredDone.load()));
  d3dsub::End(); d3dsub::Uninstall();
  s.Free();
}

// ---------------------------------------------------------------------------------------------------------------
// byte identity
void* g_drawThunk = nullptr; int g_drawN = 0;
void STDMETHODCALLTYPE DropDraw(ID3D11DeviceContext* c, UINT n, UINT first) {   // mutation: one Draw in 50 lost
  if (++g_drawN % 50 == 0) return;
  reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT)>(g_drawThunk)(c, n, first);
}

int g_lastSwitches = 0;
std::vector<uint8_t> SceneBytes(D3D_DRIVER_TYPE type, int mode, uint32_t seed, const char* label, bool* ok, std::vector<uint64_t>* hashes) {
  // mode 0 direct, 1 submit, 2 submit + kill at the middle, 3 submit + protected + a foreign thread on the context,
  // 4 submit with one Draw in 50 dropped (mutation: must differ), 5 submit with the window closed and opened at random
  // iterations (the live pause)
  Scene s; *ok = false;
  if (!s.Make(type, mode == 3)) return {};
  const int iters = 2400;
  bool foreignOk = true;
  if (mode >= 1 && !Install(s.ctx, label)) { s.Free(); return {}; }
  if (mode == 4) { g_drawThunk = d3dsub::g_own[d3dsub::sDraw]; g_drawN = 0; d3dsub::g_own[d3dsub::sDraw] = reinterpret_cast<void*>(&DropDraw); }
  std::thread other;
  std::atomic<bool> stop{false};
  ID3D11Texture2D* mine = nullptr; ID3D11RenderTargetView* mineRtv = nullptr;
  if (mode == 3) {
    D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = 4; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_RENDER_TARGET; s.dev->CreateTexture2D(&td, nullptr, &mine); s.dev->CreateRenderTargetView(mine, nullptr, &mineRtv);
    other = std::thread([&, td]() mutable {
      for (int k = 0; k < 200 && !stop.load(); ++k) {
        const float c[4] = {(k % 255) / 255.f, 0.5f, 0.25f, 1};
        s.ctx->ClearRenderTargetView(mineRtv, c);
        auto px = s.Read(mine);
        // 0.5 converts to 127 or 128 depending on the device's rounding: compare with the value read when idle
        if (px.size() != 64 || px[0] != static_cast<uint8_t>(k % 255) || px[2] != 64) {
          if (foreignOk) std::printf("%s: foreign k=%d read %zu bytes: %u %u %u %u\n", label, k, px.size(), px.empty() ? 0u : px[0], px.size() > 1 ? px[1] : 0u, px.size() > 2 ? px[2] : 0u, px.size() > 3 ? px[3] : 0u);
          foreignOk = false;
        }
        // its own objects, created and released (the foreign release path)
        ID3D11Texture2D* t = nullptr; ID3D11ShaderResourceView* v = nullptr;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE; s.dev->CreateTexture2D(&td, nullptr, &t);
        if (t) { s.dev->CreateShaderResourceView(t, nullptr, &v); t->Release(); }
        if (v) v->Release();
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
      }
    });
  }
  s.toggle = mode == 5; d3dsub::SetPause(false);
  s.Run(iters, seed, mode == 2 ? iters / 2 : -1);
  g_lastSwitches = s.switches; d3dsub::SetPause(false);
  if (other.joinable()) { other.join(); }
  if (mode == 4) { d3dsub::g_own[d3dsub::sDraw] = g_drawThunk; std::printf("%s: mutation: %d Draw calls, %d dropped\n", label, g_drawN, g_drawN / 50); }
  if (mode >= 1) d3dsub::End();
  auto bytes = s.ReadAll();
  *hashes = s.hashes;
  if (mode >= 1) d3dsub::Uninstall();
  NoteLost(s.dev, label, seed);
  SafeRelease(mineRtv); SafeRelease(mine);
  s.Free();
  if (mode == 3) CHECK(foreignOk, "%s: the foreign thread read a wrong value from its own texture", label);
  *ok = !bytes.empty();
  return bytes;
}

void TestScene(D3D_DRIVER_TYPE type, const char* dev) {
  if (getenv("D3DSUB_DIAG_DIRECT")) return;   // diagnostic run: getters only
  bool ok = false;
  for (uint32_t seed : {12345u, 777u}) {
    std::vector<uint64_t> ha, hb, hc, hf, hm, ha3, hz;
    auto a = SceneBytes(type, 0, seed, dev, &ok, &ha); if (!ok) { std::printf("%s: no device, scene skipped\n", dev); return; }
    const uint64_t b0 = d3dsub::g_stats.recorded.load(), r0 = d3dsub::g_stats.replayed.load(), w0 = AllWaits(), g0 = d3dsub::g_stats.getterHits.load();
    auto b = SceneBytes(type, 1, seed, dev, &ok, &hb);
    const uint64_t b1 = d3dsub::g_stats.recorded.load(), r1 = d3dsub::g_stats.replayed.load(), w1 = AllWaits(), g1 = d3dsub::g_stats.getterHits.load();
    auto c = SceneBytes(type, 2, seed, dev, &ok, &hc);
    auto f = SceneBytes(type, 3, seed, dev, &ok, &hf);
    auto mu = SceneBytes(type, 4, seed, dev, &ok, &hm);
    auto a3 = SceneBytes(type, 0, seed, dev, &ok, &ha3);   // direct again: the device itself is deterministic
    auto pz = SceneBytes(type, 5, seed, dev, &ok, &hz); const int pauseSwitches = g_lastSwitches;
    auto hd = [&](const std::vector<uint64_t>& x) { size_t n = 0; for (size_t k = 0; k < std::min(x.size(), ha.size()); ++k) n += x[k] != ha[k]; return n + (x.size() != ha.size() ? 1000 : 0); };
    const size_t dRep = Diff(a, a3) + hd(ha3), dSub = Diff(a, b) + hd(hb), dKill = Diff(a, c) + hd(hc), dFor = Diff(a, f) + hd(hf), dMut = Diff(a, mu) + hd(hm);
    std::printf("%s seed %u: %zu bytes + %zu snapshots; differing bytes/snapshots: direct vs direct %zu, vs submit %zu (%llu recorded, %llu replayed, "
                "%llu waits, %llu getters from the shadow), vs kill %zu, vs foreign %zu, vs mutation %zu (must differ)\n",
                dev, seed, a.size(), ha.size(), dRep, dSub, static_cast<unsigned long long>(b1 - b0), static_cast<unsigned long long>(r1 - r0),
                static_cast<unsigned long long>(w1 - w0), static_cast<unsigned long long>(g1 - g0), dKill, dFor, dMut);
    if (dRep != 0) { std::printf("%s: the device is not deterministic for this scene; byte checks skipped\n", dev); continue; }
    CHECK(dSub == 0, "%s seed %u: submit differs in %zu bytes", dev, seed, dSub);
    CHECK(dKill == 0, "%s seed %u: kill switch differs in %zu bytes", dev, seed, dKill);
    CHECK(dFor == 0, "%s seed %u: foreign thread run differs in %zu bytes", dev, seed, dFor);
    CHECK(dMut != 0, "%s seed %u: the mutation run (Draws dropped) was not detected", dev, seed);
    const size_t dPause = Diff(a, pz) + hd(hz);
    std::printf("%s seed %u: live pause: %d switches, differing bytes/snapshots vs direct %zu\n", dev, seed, pauseSwitches, dPause);
    CHECK(dPause == 0, "%s seed %u: the live-pause run differs in %zu bytes", dev, seed, dPause);
    CHECK(pauseSwitches >= 30, "%s seed %u: the live-pause run switched only %d times", dev, seed, pauseSwitches);
    CHECK(b1 - b0 > 30000 && r1 - r0 == b1 - b0, "%s seed %u: recorded %llu, replayed %llu", dev, seed,
          static_cast<unsigned long long>(b1 - b0), static_cast<unsigned long long>(r1 - r0));
  }
}

// ---------------------------------------------------------------------------------------------------------------
// bench: DCS-shaped stream (per draw 4 SRV sets, CB, VB, IB, shader, draw) with ~640 ns of other work per draw
// (d3d11 ~19 % of the render thread, U_MISSED_WINS 1.2), 16384 SRVs, multithread protection on (OFXR's setting).
double Now() { static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }(); LARGE_INTEGER c; QueryPerformanceCounter(&c); return c.QuadPart * 1e9 / f.QuadPart; }
uint64_t g_iters = 0; volatile uint64_t g_sink = 0;
void Work() { uint64_t x = g_sink + 1; for (uint64_t i = 0; i < g_iters; ++i) x = x * 6364136223846793005ull + 1442695040888963407ull; g_sink = x; }
uint32_t Mix(uint32_t x) { x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16; return x; }

int Bench(int workNs, int objs, int rounds) {
  g_iters = 1000000; double t0 = Now(); Work(); g_iters = static_cast<uint64_t>(1000000.0 * workNs / (Now() - t0));
  ID3D11Device* d = nullptr; ID3D11DeviceContext* c = nullptr; D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_1;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &d, nullptr, &c))) { std::printf("bench: no hardware device\n"); return 3; }
  { ID3D11Multithread* m = nullptr; c->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&m)); if (m) { m->SetMultithreadProtected(TRUE); m->Release(); } }
  if (!InstallReleaseDetour(d)) { std::printf("bench: Release not detoured\n"); return 3; }
  std::vector<ID3D11ShaderResourceView*> srv;
  D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = 4; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  for (int i = 0; i < objs; ++i) { ID3D11Texture2D* t = nullptr; ID3D11ShaderResourceView* v = nullptr; d->CreateTexture2D(&td, nullptr, &t); d->CreateShaderResourceView(t, nullptr, &v); t->Release(); srv.push_back(v); }
  D3D11_BUFFER_DESC bd{}; bd.ByteWidth = 4096; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; ID3D11Buffer *vb = nullptr, *ib = nullptr, *cb = nullptr;
  d->CreateBuffer(&bd, nullptr, &vb); bd.BindFlags = D3D11_BIND_INDEX_BUFFER; d->CreateBuffer(&bd, nullptr, &ib);
  bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.ByteWidth = 304 + 16 - (304 % 16 ? 304 % 16 : 16); d->CreateBuffer(&bd, nullptr, &cb);
  td.BindFlags = D3D11_BIND_RENDER_TARGET; td.Width = td.Height = 1; ID3D11Texture2D* rt = nullptr; ID3D11RenderTargetView* rtv = nullptr;
  d->CreateTexture2D(&td, nullptr, &rt); d->CreateRenderTargetView(rt, nullptr, &rtv); rt->Release();
  c->OMSetRenderTargets(1, &rtv, nullptr); D3D11_VIEWPORT vp{0, 0, 1, 1, 0, 1}; c->RSSetViewports(1, &vp); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  const int draws = 44000;   // ~400k calls: one DCS frame's worth reaching d3d11 (census: 34k draws, 390k state calls)
  uint8_t cbData[304] = {};
  auto frame = [&](uint32_t seed) {
    const uint32_t n = static_cast<uint32_t>(srv.size()); UINT stride = 16, off = 0;
    double a = Now();
    for (int i = 0; i < draws; ++i) {
      uint32_t h = Mix(static_cast<uint32_t>(i) ^ seed);
      ID3D11ShaderResourceView* x[2] = {srv[h % n], srv[(h >> 8) % n]}; ID3D11ShaderResourceView* y[2] = {srv[(h >> 16) % n], srv[(h * 31) % n]};
      c->PSSetShaderResources(0, 2, x); c->PSSetShaderResources(4, 2, y); c->VSSetShaderResources(0, 2, y); c->VSSetShaderResources(2, 2, x);
      cbData[0] = static_cast<uint8_t>(i); c->UpdateSubresource(cb, 0, nullptr, cbData, 0, 0);
      c->VSSetConstantBuffers(1, 1, &cb); c->IASetVertexBuffers(0, 1, &vb, &stride, &off); c->IASetIndexBuffer(ib, DXGI_FORMAT_R16_UINT, 0);
      c->PSSetShader(nullptr, nullptr, 0); c->DrawIndexed(3, 0, 0);
      Work();
      if (i % 200 == 199) { ID3D11RenderTargetView* g = nullptr; c->OMGetRenderTargets(1, &g, nullptr); if (g) g->Release(); }   // ~220 getters (shadow)
    }
    return (Now() - a) / 1e6;   // ms
  };
  SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(1) << 2);
  frame(1);
  std::vector<double> A, B;
  for (int r = 0; r < rounds; ++r) {
    double a = frame(0x9e3779b9u * (r + 1)); c->Flush();
    const uint64_t w0 = AllWaits();
    d3dsub::Install(c); d3dsub::Begin();
    double b = frame(0x9e3779b9u * (r + 1));
    d3dsub::End(); d3dsub::Uninstall(); c->Flush();
    std::printf("round %d: direct %.2f ms, submit %.2f ms (%d draws, %d calls, work %d ns/draw, %llu waits)\n", r + 1, a, b, draws, draws * 11, workNs,
                static_cast<unsigned long long>(AllWaits() - w0));
    A.push_back(a); B.push_back(b);
  }
  std::sort(A.begin(), A.end()); std::sort(B.begin(), B.end());
  const double ma = A[A.size() / 2], mb = B[B.size() / 2];
  std::printf("bench median: direct %.2f ms, submit %.2f ms, saved %.2f ms per %d calls (%.2f ns/call)\n", ma, mb, ma - mb, draws * 11, (ma - mb) * 1e6 / (draws * 11.0));
  for (auto* v : srv) v->Release(); vb->Release(); ib->Release(); cb->Release(); rtv->Release(); c->ClearState(); c->Release(); d->Release();
  return 0;
}
}  // namespace

// A crash names where it happened (address, module + offset, symbol: dbghelp with the test's pdb).
LONG WINAPI CrashReport(EXCEPTION_POINTERS* e) {
  std::printf("CRASH code %08lx at %p\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
  HMODULE dbg = LoadLibraryW(L"dbghelp.dll");
  using InitFn = BOOL(WINAPI*)(HANDLE, PCSTR, BOOL);
  using FromFn = BOOL(WINAPI*)(HANDLE, DWORD64, PDWORD64, void*);
  auto init = dbg ? reinterpret_cast<InitFn>(GetProcAddress(dbg, "SymInitialize")) : nullptr;
  auto from = dbg ? reinterpret_cast<FromFn>(GetProcAddress(dbg, "SymFromAddr")) : nullptr;
  char exeDir[MAX_PATH] = {}; GetModuleFileNameA(nullptr, exeDir, MAX_PATH); if (char* sl = strrchr(exeDir, '\\')) *sl = 0;
  static bool inited = false;
  if (init && !inited) { inited = true; init(GetCurrentProcess(), exeDir, TRUE); }
  const CONTEXT* r = e->ContextRecord;
  std::printf("  rcx %llx rdx %llx r8 %llx r9 %llx rsp %llx; thunks %p, ctx %p\n", r->Rcx, r->Rdx, r->R8, r->R9, r->Rsp, d3dsub::g_thunks,
              static_cast<void*>(d3dsub::g_ctx));
  if (GetCurrentThreadId() == d3dsub::g_workerTid && d3dsub::g_ring) {   // the record the worker was replaying
    const uint64_t t = static_cast<uint64_t>(d3dsub::g_curRec - d3dsub::g_ring);
    const auto* h = reinterpret_cast<const d3dsub::Hdr*>(d3dsub::g_ring + t);
    std::printf("  worker record at %llu: slot %u flags %u bytes %u:", static_cast<unsigned long long>(t), h->slot, h->flags, h->bytes);
    for (uint32_t i = 0; i < h->bytes && i < 160; i += 4) std::printf(" %08x", *reinterpret_cast<const uint32_t*>(d3dsub::g_ring + t + i));
    std::printf("\n");
  }
  for (int k = 0; k < 60; ++k) {   // code addresses on the stack: module + offset (+ symbol), or which thunk
    const uintptr_t v = reinterpret_cast<const uintptr_t*>(r->Rsp)[k];
    HMODULE m = nullptr; char mod[MAX_PATH] = {};
    if (d3dsub::IsBase(reinterpret_cast<void*>(v))) std::printf("  [rsp+%x] thunk of slot %llu (+%llu)\n", k * 8, (v - reinterpret_cast<uintptr_t>(d3dsub::g_thunks)) / d3dsub::kThunkStride, (v - reinterpret_cast<uintptr_t>(d3dsub::g_thunks)) % d3dsub::kThunkStride);
    else if (v > 0x10000 && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(v), &m) && m) {
      GetModuleFileNameA(m, mod, MAX_PATH);
      alignas(8) char sb[sizeof(ULONG) * 22 + 256] = {}; auto* si = reinterpret_cast<ULONG*>(sb); si[0] = 88; si[20] = 200;
      DWORD64 disp = 0; const char* name = (from && from(GetCurrentProcess(), v, &disp, sb)) ? sb + 84 : "";
      std::printf("  [rsp+%x] %s+0x%llx %s+0x%llx\n", k * 8, strrchr(mod, '\\') ? strrchr(mod, '\\') + 1 : mod, static_cast<unsigned long long>(v - reinterpret_cast<uintptr_t>(m)),
                  name, static_cast<unsigned long long>(disp));
    }
  }
  void* frames[32]; const USHORT n = CaptureStackBackTrace(0, 32, frames, nullptr);
  std::printf("CRASH code %08lx at %p (access %p)\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress,
              e->ExceptionRecord->NumberParameters > 1 ? reinterpret_cast<void*>(e->ExceptionRecord->ExceptionInformation[1]) : nullptr);
  void* pcs[33]; pcs[0] = e->ExceptionRecord->ExceptionAddress; for (USHORT i = 0; i < n; ++i) pcs[i + 1] = frames[i];
  for (int i = 0; i <= n; ++i) {
    HMODULE m = nullptr; char mod[MAX_PATH] = "?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(pcs[i]), &m)) GetModuleFileNameA(m, mod, MAX_PATH);
    alignas(8) char buf[sizeof(ULONG) * 22 + 256] = {}; auto* si = reinterpret_cast<ULONG*>(buf); si[0] = 88; si[20] = 200;   // SYMBOL_INFO: SizeOfStruct, MaxNameLen
    DWORD64 disp = 0; const char* name = (from && from(GetCurrentProcess(), reinterpret_cast<DWORD64>(pcs[i]), &disp, buf)) ? buf + 84 : "";
    std::printf("  %2d %p %s+0x%llx %s+0x%llx\n", i, pcs[i], strrchr(mod, '\\') ? strrchr(mod, '\\') + 1 : mod,
                m ? static_cast<unsigned long long>(static_cast<char*>(pcs[i]) - reinterpret_cast<char*>(m)) : 0ull, name, static_cast<unsigned long long>(disp));
  }
  return EXCEPTION_EXECUTE_HANDLER;
}

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);   // the lines before a crash stay
  SetUnhandledExceptionFilter(&CrashReport);
  if (getenv("D3DSUB_FIRST_CHANCE"))   // every access violation, first chance (also those a handler would take)
    AddVectoredExceptionHandler(1, [](EXCEPTION_POINTERS* e) -> LONG {
      if (e->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) { CrashReport(e); }
      return EXCEPTION_CONTINUE_SEARCH;
    });
  if (argc > 1 && std::string(argv[1]) == "--bench") {
    int work = argc > 2 ? atoi(argv[2]) : 640, objs = argc > 3 ? atoi(argv[3]) : 16384, rounds = argc > 4 ? atoi(argv[4]) : 7;
    return Bench(work, objs, rounds);
  }
  if (argc > 3 && std::string(argv[1]) == "--getters") {   // one getter run: --getters warp|hw <seed> (parallel runs)
    g_onlySeed = static_cast<uint32_t>(strtoul(argv[3], nullptr, 10));
    const bool hw = std::string(argv[2]) == "hw";
    if (hw && !gpulock::Take()) { std::printf("FAIL d3d11 submit getters: another test process kept the GPU\n"); return 1; }
    TestGetters(hw ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP, hw ? "hardware" : "WARP");
    if (g_fail) { std::printf("FAIL d3d11 submit getters: %d failure(s)\n", g_fail); return 1; }
    std::printf("PASS d3d11 submit getters\n");
    return 0;
  }
  std::printf("slots\n"); TestSlots();
  std::printf("vptr\n"); TestVptr();
  std::printf("pause / probe\n"); TestPauseProbe();
  std::printf("wake\n"); TestWake();
  std::printf("release / getters / scenes\n");
  TestRelease();
  TestGetters(D3D_DRIVER_TYPE_WARP, "WARP");
  if (!gpulock::Take()) { std::printf("FAIL d3d11 submit: another test process kept the GPU\n"); return 1; }
  TestGetters(D3D_DRIVER_TYPE_HARDWARE, "hardware");
  TestScene(D3D_DRIVER_TYPE_WARP, "WARP");
  TestScene(D3D_DRIVER_TYPE_HARDWARE, "hardware");
  if (g_fail) { std::printf("FAIL d3d11 submit: %d failure(s)\n", g_fail); return 1; }
  std::printf("PASS d3d11 submit\n");
  return 0;
}
