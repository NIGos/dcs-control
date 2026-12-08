// Tests for src/d3d11_submit.h (stage-1 prototype of the d3d11 submission thread).
//   D3d11SubmitTests            correctness on WARP (and on the hardware device when there is one): ctest
//   D3d11SubmitTests --bench    render-thread cost, direct vs submit, DCS-shaped stream on the hardware device
//                               (a CPU timing bench: needs a quiet machine, not part of ctest)
// Correctness cases:
//   slots     every recorded method lands in its own slot's recorder, every drain method in its slot's drain
//   vptr      d3d11 keeps our vptr across Flush, ExecuteCommandList, ClearState, SetMultithreadProtected,
//             SwapDeviceContextState, Map READ and GetData, and never calls itself through it
//   scene     a 2400-call-group random scene (state, binds, CB uploads, draws of every kind, compute, copies,
//             clears, dynamic-VB Map, Get*, Flush, GetData, transient objects released right after their bind) gives
//             byte-identical render targets and UAV, direct vs replayed by the worker
//   kill      the kill switch in the middle of the scene: same bytes, every later call direct
//   foreign   a second thread works on the same (protected) context during the scene: same bytes, its own result right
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
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include "../src/d3d11_submit.h"
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace {
int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

template <class T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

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
    return vs && ps && cs && layout;
  }
  void Free() {
    SafeRelease(vs); SafeRelease(ps); SafeRelease(cs); SafeRelease(layout);
    for (int i = 0; i < 2; ++i) { SafeRelease(rt[i]); SafeRelease(rtv[i]); SafeRelease(rtSrv[i]); SafeRelease(samp[i]); SafeRelease(blend[i]); SafeRelease(ds[i]); SafeRelease(rs[i]); }
    SafeRelease(depth); SafeRelease(dsv); SafeRelease(uavTex); SafeRelease(uav); SafeRelease(uavSrv);
    for (auto*& t : tex) SafeRelease(t);
    SafeRelease(cb); SafeRelease(cb2); SafeRelease(vb); SafeRelease(dynVb); SafeRelease(ib); SafeRelease(argBuf);
    if (ctx) ctx->ClearState();
    SafeRelease(c1); SafeRelease(ctx); SafeRelease(dev);
  }

  // The random scene. killAt >= 0: d3dsub::Kill() before that iteration. Every 40 iterations both targets and the UAV
  // are read back and hashed (a Map READ: a drain point), so a lost or reordered call anywhere shows, not only in the
  // last frames before the end.
  std::vector<uint64_t> hashes;
  static uint64_t Fnv(const std::vector<uint8_t>& v) { uint64_t h = 1469598103934665603ull; for (uint8_t b : v) { h ^= b; h *= 1099511628211ull; } return h; }
  void Run(int iters, uint32_t seed, int killAt) {
    hashes.clear();
    Rng r{seed};
    const float black[4] = {0, 0, 0, 0};
    ctx->ClearRenderTargetView(rtv[0], black); ctx->ClearRenderTargetView(rtv[1], black);
    ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
    const UINT z4[4] = {0, 0, 0, 0}; ctx->ClearUnorderedAccessViewUint(uav, z4);
    ctx->IASetInputLayout(layout); ctx->VSSetShader(vs, nullptr, 0); ctx->PSSetShader(ps, nullptr, 0);
    int target = 0;
    for (int i = 0; i < iters; ++i) {
      if (i == killAt) d3dsub::Kill();
      if (i % 40 == 39) { ID3D11RenderTargetView* none = nullptr; ctx->OMSetRenderTargets(1, &none, nullptr); hashes.push_back(Fnv(ReadAll())); }
      if (r(7) == 0) { target = static_cast<int>(r(2)); ID3D11RenderTargetView* v = rtv[target]; ctx->OMSetRenderTargets(1, &v, r(3) ? dsv : nullptr); }
      if (i % 4 == 0) ctx->OMSetRenderTargets(1, &rtv[target], dsv);
      if (r(41) == 0) { const float c[4] = {r(255) / 255.f, r(255) / 255.f, 0.2f, 1}; ctx->ClearRenderTargetView(rtv[target], c); }
      if (r(59) == 0) ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, r(100) / 100.f, 0);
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
      switch (r(6)) {
        case 0: ctx->Draw(3, 0); break;
        case 1: ctx->DrawIndexed(6, 0, 0); break;
        case 2: ctx->DrawInstanced(3, 1 + r(3), 0, 0); break;
        case 3: ctx->DrawIndexedInstanced(6, 1 + r(3), 0, 0, 0); break;
        case 4: ctx->DrawIndexedInstancedIndirect(argBuf, 0); break;
        default: ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP); ctx->Draw(4, 0); break;
      }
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
      if (i % 173 == 90) {   // a getter: drain point, must see the state of the calls before it
        ID3D11RenderTargetView* got = nullptr; ID3D11DepthStencilView* gd = nullptr;
        ctx->OMGetRenderTargets(1, &got, &gd);
        CHECK(got == nullptr || got == rtv[0] || got == rtv[1], "OMGetRenderTargets saw a foreign view");
        SafeRelease(got); SafeRelease(gd);
      }
      if (i % 211 == 100) ctx->Flush();
      if (i % 301 == 150) {   // transient: created, bound, drawn, released while its bind may still be queued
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

struct Probe {   // TestSlots: what the drain thunk handed on
  static void STDMETHODCALLTYPE Fn(void* self, void* a, float f, void* b, void* c, double d) { s_self = self; s_a = a; s_f = f; s_b = b; s_c = c; s_d = d; }
  static inline void *s_self = nullptr, *s_a = nullptr, *s_b = nullptr, *s_c = nullptr;
  static inline float s_f = 0; static inline double s_d = 0;
};

uint64_t Rec(int s) { return d3dsub::g_stats.perSlotRecorded[s].load(); }
uint64_t Drn(int s) { return d3dsub::g_stats.perSlotDrained[s].load(); }

void TestSlots() {
  Scene s; if (!s.Make(D3D_DRIVER_TYPE_WARP, false)) { CHECK(false, "slots: no WARP device"); return; }
  const char* why = nullptr;
  CHECK(d3dsub::Install(s.ctx, &why), "slots: install refused: %s", why ? why : "?");
  d3dsub::Begin();
  auto rec = [&](int slot, auto&& call, const char* name) { uint64_t a = Rec(slot); uint64_t t = d3dsub::g_stats.recorded.load(); call();
    CHECK(Rec(slot) == a + 1 && d3dsub::g_stats.recorded.load() == t + 1, "slots: %s not recorded in slot %d", name, slot); };
  auto drn = [&](int slot, auto&& call, const char* name) { uint64_t a = Drn(slot); uint64_t t = d3dsub::g_stats.recorded.load(); call();
    CHECK(Drn(slot) == a + 1 && d3dsub::g_stats.recorded.load() == t, "slots: %s did not drain in slot %d", name, slot); };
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
  // drains
  uint32_t texel = 0; D3D11_BOX tb{0, 0, 0, 1, 1, 1};
  ID3D11Texture2D* t0 = nullptr; s.tex[1]->GetResource(reinterpret_cast<ID3D11Resource**>(&t0));
  drn(d3dsub::sUpdateSub, [&] { c->UpdateSubresource(t0, 0, &tb, &texel, 4, 4); }, "UpdateSubresource (texture: drains)");
  t0->Release();
  drn(111, [&] { c->Flush(); }, "Flush");
  drn(110, [&] { c->ClearState(); }, "ClearState");
  drn(89, [&] { ID3D11RenderTargetView* v = nullptr; c->OMGetRenderTargets(1, &v, nullptr); SafeRelease(v); }, "OMGetRenderTargets");
  drn(73, [&] { ID3D11ShaderResourceView* v = nullptr; c->PSGetShaderResources(0, 1, &v); SafeRelease(v); }, "PSGetShaderResources");
  drn(d3dsub::sMap, [&] { D3D11_MAPPED_SUBRESOURCE m{}; c->Map(s.dynVb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m); }, "Map");
  drn(d3dsub::sUnmap, [&] { c->Unmap(s.dynVb, 0); }, "Unmap");
  drn(55, [&] { c->SetResourceMinLOD(s.rt[0], 0.0f); }, "SetResourceMinLOD (float argument through the drain thunk)");
  drn(30, [&] { c->SetPredication(nullptr, FALSE); }, "SetPredication");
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
  }  { uint64_t a = d3dsub::g_stats.drains.load(); c->GetType(); CHECK(d3dsub::g_stats.drains.load() == a, "slots: GetType drained"); }
  d3dsub::End();
  d3dsub::Uninstall();
  CHECK(*reinterpret_cast<void***>(s.ctx) == d3dsub::g_obj, "slots: vptr not restored");
  s.Free();
}

void TestVptr() {
  Scene s; if (!s.Make(D3D_DRIVER_TYPE_WARP, false)) { CHECK(false, "vptr: no WARP device"); return; }
  CHECK(d3dsub::Install(s.ctx), "vptr: install refused");
  d3dsub::Begin();
  void** own = d3dsub::g_own;
  auto keep = [&](const char* what) { CHECK(*reinterpret_cast<void***>(s.ctx) == own, "vptr: rewritten by %s", what); };
  const float col[4] = {1, 0, 0, 1};
  s.ctx->ClearRenderTargetView(s.rtv[0], col); s.ctx->Flush(); keep("Flush");
  s.ctx->ClearRenderTargetView(s.rtv[0], col); keep("Clear after Flush");
  ID3D11DeviceContext* def = nullptr; s.dev->CreateDeferredContext(0, &def);
  def->ClearRenderTargetView(s.rtv[1], col); ID3D11CommandList* cl = nullptr; def->FinishCommandList(FALSE, &cl);
  s.ctx->ExecuteCommandList(cl, FALSE); keep("ExecuteCommandList");
  s.ctx->ClearState(); keep("ClearState");
  ID3D11Multithread* mt = nullptr; s.ctx->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&mt));
  if (mt) { mt->SetMultithreadProtected(TRUE); keep("SetMultithreadProtected(TRUE)"); s.ctx->ClearState(); keep("ClearState protected");
            s.ctx->ClearRenderTargetView(s.rtv[0], col); mt->SetMultithreadProtected(FALSE); keep("SetMultithreadProtected(FALSE)"); mt->Release(); }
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

std::vector<uint8_t> SceneBytes(D3D_DRIVER_TYPE type, int mode, uint32_t seed, const char* label, bool* ok, std::vector<uint64_t>* hashes) {
  // mode 0 direct, 1 submit, 2 submit + kill at the middle, 3 submit + protected + a foreign thread on the context
  Scene s; *ok = false;
  if (!s.Make(type, mode == 3)) return {};
  const int iters = 2400;
  bool foreignOk = true;
  if (mode >= 1) { const char* why = nullptr; if (!d3dsub::Install(s.ctx, &why)) { std::printf("%s: install refused: %s\n", label, why); s.Free(); return {}; } d3dsub::Begin(); }
  std::thread other;
  std::atomic<bool> stop{false};
  ID3D11Texture2D* mine = nullptr; ID3D11RenderTargetView* mineRtv = nullptr;
  if (mode == 3) {
    D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = 4; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_RENDER_TARGET; s.dev->CreateTexture2D(&td, nullptr, &mine); s.dev->CreateRenderTargetView(mine, nullptr, &mineRtv);
    other = std::thread([&] {
      for (int k = 0; k < 200 && !stop.load(); ++k) {
        const float c[4] = {(k % 255) / 255.f, 0.5f, 0.25f, 1};
        s.ctx->ClearRenderTargetView(mineRtv, c);
        auto px = s.Read(mine);
        // 0.5 converts to 127 or 128 depending on the device's rounding: compare with the value read when idle
        if (px.size() != 64 || px[0] != static_cast<uint8_t>(k % 255) || px[2] != 64) {
          if (foreignOk) std::printf("%s: foreign k=%d read %zu bytes: %u %u %u %u\n", label, k, px.size(), px.empty() ? 0u : px[0], px.size() > 1 ? px[1] : 0u, px.size() > 2 ? px[2] : 0u, px.size() > 3 ? px[3] : 0u);
          foreignOk = false;
        }
      }
    });
  }
  s.Run(iters, seed, mode == 2 ? iters / 2 : -1);
  if (other.joinable()) { other.join(); }
  if (mode >= 1) d3dsub::End();
  auto bytes = s.ReadAll();
  *hashes = s.hashes;
  if (mode >= 1) d3dsub::Uninstall();
  SafeRelease(mineRtv); SafeRelease(mine);
  s.Free();
  if (mode == 3) CHECK(foreignOk, "%s: the foreign thread read a wrong value from its own texture", label);
  *ok = !bytes.empty();
  return bytes;
}

void TestScene(D3D_DRIVER_TYPE type, const char* dev) {
  bool ok = false;
  for (uint32_t seed : {12345u, 777u}) {
    std::vector<uint64_t> ha, hb, hc, hf, ha3;
    auto a = SceneBytes(type, 0, seed, dev, &ok, &ha); if (!ok) { std::printf("%s: no device, scene skipped\n", dev); return; }
    auto b0 = d3dsub::g_stats.recorded.load(), d0 = d3dsub::g_stats.drains.load(), r0 = d3dsub::g_stats.replayed.load();
    auto b = SceneBytes(type, 1, seed, dev, &ok, &hb);
    auto b1 = d3dsub::g_stats.recorded.load(), d1 = d3dsub::g_stats.drains.load(), r1 = d3dsub::g_stats.replayed.load();
    auto c = SceneBytes(type, 2, seed, dev, &ok, &hc);
    auto f = SceneBytes(type, 3, seed, dev, &ok, &hf);
    auto a3 = SceneBytes(type, 0, seed, dev, &ok, &ha3);   // direct again: the device itself is deterministic
    auto hd = [&](const std::vector<uint64_t>& x) { size_t n = 0; for (size_t k = 0; k < std::min(x.size(), ha.size()); ++k) n += x[k] != ha[k]; return n + (x.size() != ha.size() ? 1000 : 0); };
    const size_t dRep = Diff(a, a3) + hd(ha3), dSub = Diff(a, b) + hd(hb), dKill = Diff(a, c) + hd(hc), dFor = Diff(a, f) + hd(hf);
    std::printf("%s seed %u: %zu bytes + %zu snapshots; differing bytes/snapshots: direct vs direct %zu, vs submit %zu (%llu recorded, %llu replayed, %llu drains), vs kill %zu, vs foreign %zu\n",
                dev, seed, a.size(), ha.size(), dRep, dSub, static_cast<unsigned long long>(b1 - b0), static_cast<unsigned long long>(r1 - r0),
                static_cast<unsigned long long>(d1 - d0), dKill, dFor);
    if (dRep != 0) { std::printf("%s: the device is not deterministic for this scene; byte checks skipped\n", dev); continue; }
    CHECK(dSub == 0, "%s seed %u: submit differs in %zu bytes", dev, seed, dSub);
    CHECK(dKill == 0, "%s seed %u: kill switch differs in %zu bytes", dev, seed, dKill);
    CHECK(dFor == 0, "%s seed %u: foreign thread run differs in %zu bytes", dev, seed, dFor);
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
      if (i % 200 == 199) { D3D11_MAPPED_SUBRESOURCE m{}; (void)m; ID3D11RenderTargetView* g = nullptr; c->OMGetRenderTargets(1, &g, nullptr); if (g) g->Release(); }   // ~220 drain points
    }
    return (Now() - a) / 1e6;   // ms
  };
  SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(1) << 2);
  frame(1);
  std::vector<double> A, B;
  for (int r = 0; r < rounds; ++r) {
    double a = frame(0x9e3779b9u * (r + 1)); c->Flush();
    d3dsub::Install(c); d3dsub::Begin();
    double b = frame(0x9e3779b9u * (r + 1));
    d3dsub::End(); d3dsub::Uninstall(); c->Flush();
    std::printf("round %d: direct %.2f ms, submit %.2f ms (%d draws, %d calls, work %d ns/draw)\n", r + 1, a, b, draws, draws * 11, workNs);
    A.push_back(a); B.push_back(b);
  }
  std::sort(A.begin(), A.end()); std::sort(B.begin(), B.end());
  const double ma = A[A.size() / 2], mb = B[B.size() / 2];
  std::printf("bench median: direct %.2f ms, submit %.2f ms, saved %.2f ms per %d calls (%.2f ns/call)\n", ma, mb, ma - mb, draws * 11, (ma - mb) * 1e6 / (draws * 11.0));
  for (auto* v : srv) v->Release(); vb->Release(); ib->Release(); cb->Release(); rtv->Release(); c->ClearState(); c->Release(); d->Release();
  return 0;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && std::string(argv[1]) == "--bench") {
    int work = argc > 2 ? atoi(argv[2]) : 640, objs = argc > 3 ? atoi(argv[3]) : 16384, rounds = argc > 4 ? atoi(argv[4]) : 7;
    return Bench(work, objs, rounds);
  }
  TestSlots();
  TestVptr();
  TestScene(D3D_DRIVER_TYPE_WARP, "WARP");
  TestScene(D3D_DRIVER_TYPE_HARDWARE, "hardware");
  if (g_fail) { std::printf("FAIL d3d11 submit: %d failure(s)\n", g_fail); return 1; }
  std::printf("PASS d3d11 submit\n");
  return 0;
}
