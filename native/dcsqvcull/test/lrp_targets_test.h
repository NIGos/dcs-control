// lrp S2 (src/lrp_targets.h): the render-target slice plumbing of the left+right periphery one-pass pairing.
//
// For every target set DCS binds in a per-view pass (gdd census 2026-11-17; see lrp_targets.h) the same draws are
// rendered twice into two copies of "DCS's targets":
//   - stock: one pass per eye into that eye's own targets (DCS today);
//   - paired: one array pass into the pair's private arrays (a geometry shader writes each triangle to slice 0 with
//     the left eye's position and to slice 1 with the right eye's, SV_RenderTargetArrayIndex: the RT index offset
//     SPS applies), then CopyOut to each eye's targets;
// and every subresource of every target is compared byte for byte (R32G8X24 depth + stencil: the 40 defined bits;
// the 24 pad bits are counted apart). Two ways per set: clears mirrored onto the pair, and copy-in of what DCS drew
// before the paired part with a refused draw drawn per eye through the slice views in the middle (stock order).
// Then the refusals, the binding cache, reference counts and the VRAM accounting.
//
// QV_LRPT_HW=1: the same on the PC's GPU (NVIDIA adapter), plus the real single-pass stereo path (NVAPI: a
// NV_XYZW_RIGHT vertex shader, SetSinglePassStereoMode(2, offset 1)) compared with the stock passes on the GPU, the
// GPU time of the copy-out (timestamp queries) and the arrays' VRAM by QueryVideoMemoryInfo at DCS's sizes.
// Take the quiet lock for the timing (docs/DEVELOPING.md). QV_LRPT_ONLY=1: only these tests.
#pragma once
#include <dxgi1_4.h>

#include <algorithm>
#include <string>
#include <vector>

#include "../src/lrp_targets.h"
#include "../src/nvapi_sps_min.h"

namespace lrpttest {

using lrpt::Binding;
using lrpt::Bound;
using lrpt::Pair;

template <class T>
void Rel(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

const char kHlsl[] = R"(
cbuffer C : register(b0) { float4 xf[2]; float4 draw; uint4 misc; };
struct VI { float3 p : POSITION; float4 c : COLOR; };
struct VO { float4 pos : SV_Position; float4 c : COLOR; float2 q : TEXCOORD0; };
float3 Obj(float3 p) { return float3(p.xy * draw.z + draw.xy, saturate(p.z * draw.w + 0.1 * draw.x)); }
float4 Proj(float3 p, float4 x) {
  float w = 1.0 + 0.5 * p.z;
  return float4((p.xy * x.xy + x.zw) * w, (0.1 + 0.8 * p.z) * 0.5 * w, w);
}
VO vs_stock(VI i) {
  VO o;
  float3 p = Obj(i.p);
  o.pos = Proj(p, xf[misc.x]);
  o.c = i.c;
  o.q = p.xy;
  return o;
}
struct VG { float4 posL : TEXCOORD1; float4 posR : TEXCOORD2; float4 c : COLOR; float2 q : TEXCOORD0; };
VG vs_pair(VI i) {
  VG o;
  float3 p = Obj(i.p);
  o.posL = Proj(p, xf[0]);
  o.posR = Proj(p, xf[1]);
  o.c = i.c;
  o.q = p.xy;
  return o;
}
struct GO { float4 pos : SV_Position; float4 c : COLOR; float2 q : TEXCOORD0; uint rt : SV_RenderTargetArrayIndex; };
[maxvertexcount(6)] void gs(triangle VG v[3], inout TriangleStream<GO> s) {
  [unroll] for (uint e = 0; e < 2; ++e) {
    [unroll] for (uint k = 0; k < 3; ++k) {
      GO o;
      o.pos = e ? v[k].posR : v[k].posL;
      o.c = v[k].c;
      o.q = v[k].q;
      o.rt = e;
      s.Append(o);
    }
    s.RestartStrip();
  }
}
struct VS2 { float4 pos : SV_Position; float4 c : COLOR; float2 q : TEXCOORD0; float4 posR : NV_XYZW_RIGHT; nointerpolation uint m : NV_VIEWPORT_MASK; };
VS2 vs_sps(VI i) {
  VS2 o;
  float3 p = Obj(i.p);
  o.pos = Proj(p, xf[0]);
  o.posR = Proj(p, xf[1]);
  o.c = i.c;
  o.q = p.xy;
  o.m = misc.y;
  return o;
}
struct PO { float4 o0 : SV_Target0; float4 o1 : SV_Target1; float4 o2 : SV_Target2; float4 o3 : SV_Target3;
            float4 o4 : SV_Target4; float4 o5 : SV_Target5; };
PO ps(VO i) {
  PO o;
  float2 f = frac(i.pos.xy * 0.0371);
  o.o0 = float4(i.c.rg, f.x, i.c.a);
  o.o1 = float4(f, i.c.b, i.c.a);
  o.o2 = float4(i.c.ba, frac(i.q.x * 3.1), i.c.a);
  o.o3 = float4(frac(i.q * 1.7), i.pos.z, i.c.a);
  o.o4 = float4(i.pos.z * 2.0, frac(i.pos.w), f.y, i.c.a);
  o.o5 = float4(ddx(i.q.x) * 100.0, ddy(i.q.y) * 100.0, i.q.x - 0.5, i.c.a);
  return o;
}
)";

struct Cb {
  float xf[2][4];
  float draw[4];
  uint32_t misc[4];
};

struct Rig {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  IDXGIAdapter3* ad3 = nullptr;
  bool hw = false;
  ID3D11VertexShader *vsStock = nullptr, *vsPair = nullptr, *vsSps = nullptr;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11InputLayout* il = nullptr;
  ID3D11Buffer *vb = nullptr, *ib = nullptr, *cb = nullptr;
  UINT nIdx = 0;
  ID3D11DepthStencilState *dsWrite = nullptr, *dsBlend = nullptr;
  ID3D11BlendState *bOpaque = nullptr, *bAlpha = nullptr;
  ID3D11RasterizerState* rs = nullptr;
  nvsps::Api sps;
  bool spsOk = false;
  std::string gpu;
  void Free() {
    Rel(vsStock), Rel(vsPair), Rel(vsSps), Rel(gs), Rel(ps), Rel(il), Rel(vb), Rel(ib), Rel(cb);
    Rel(dsWrite), Rel(dsBlend), Rel(bOpaque), Rel(bAlpha), Rel(rs), Rel(ad3);
    if (ctx) ctx->ClearState(), ctx->Flush();
    Rel(ctx), Rel(dev);
  }
};

std::vector<uint8_t> Compile(decltype(&D3DCompile) fn, const char* entry, const char* target) {
  std::vector<uint8_t> out;
  ID3DBlob *code = nullptr, *err = nullptr;
  if (SUCCEEDED(fn(kHlsl, sizeof(kHlsl) - 1, "lrpt", nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err)) && code)
    out.assign(static_cast<const uint8_t*>(code->GetBufferPointer()), static_cast<const uint8_t*>(code->GetBufferPointer()) + code->GetBufferSize());
  else if (err)
    printf("     lrpt compile %s: %s\n", entry, static_cast<const char*>(err->GetBufferPointer()));
  Rel(code), Rel(err);
  return out;
}

bool MakeRig(Rig& g, bool hw) {
  g.hw = hw;
  using FacFn = HRESULT(WINAPI*)(REFIID, void**);
  HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
  const FacFn mkFac = dxgi ? reinterpret_cast<FacFn>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1"))) : nullptr;
  IDXGIFactory1* fac = nullptr;
  IDXGIAdapter1* ad = nullptr;
  if (hw) {
    if (!mkFac || FAILED(mkFac(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&fac)))) return false;
    DXGI_ADAPTER_DESC1 d = {};
    for (UINT i = 0; fac->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; ++i) {
      ad->GetDesc1(&d);
      if (d.VendorId == 0x10de) break;
      Rel(ad);
    }
    Rel(fac);
    if (!ad) return false;
    char n[128];
    snprintf(n, sizeof(n), "%ls", d.Description);
    g.gpu = n;
  }
  const D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;  // DCS's level
  const HRESULT hr = D3D11CreateDevice(ad, hw ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1,
                                       D3D11_SDK_VERSION, &g.dev, nullptr, &g.ctx);
  if (ad) {
    ad->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&g.ad3));
    Rel(ad);
  }
  if (FAILED(hr)) return false;
  if (!hw) g.gpu = "WARP";
  HMODULE dc = LoadLibraryW(L"d3dcompiler_47.dll");
  const auto compile = dc ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(dc, "D3DCompile")) : nullptr;
  if (!compile) return false;
  const std::vector<uint8_t> vS = Compile(compile, "vs_stock", "vs_5_0"), vP = Compile(compile, "vs_pair", "vs_5_0"),
                             gS = Compile(compile, "gs", "gs_5_0"), pS = Compile(compile, "ps", "ps_5_0"),
                             vX = Compile(compile, "vs_sps", "vs_5_0");
  if (vS.empty() || vP.empty() || gS.empty() || pS.empty() || vX.empty()) return false;
  if (FAILED(g.dev->CreateVertexShader(vS.data(), vS.size(), nullptr, &g.vsStock)) ||
      FAILED(g.dev->CreateVertexShader(vP.data(), vP.size(), nullptr, &g.vsPair)) ||
      FAILED(g.dev->CreateGeometryShader(gS.data(), gS.size(), nullptr, &g.gs)) ||
      FAILED(g.dev->CreatePixelShader(pS.data(), pS.size(), nullptr, &g.ps)))
    return false;
  const D3D11_INPUT_ELEMENT_DESC il[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                         {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
  if (FAILED(g.dev->CreateInputLayout(il, 2, vS.data(), vS.size(), &g.il))) return false;
  // A 32 x 32 grid with a wavy depth and colours (alpha 0.25..0.95).
  constexpr int kN = 32;
  std::vector<float> v;
  std::vector<uint16_t> idx;
  uint32_t seed = 7;
  for (int y = 0; y <= kN; ++y)
    for (int x = 0; x <= kN; ++x) {
      seed = seed * 1664525u + 1013904223u;
      const float r = (seed >> 8 & 0xffff) / 65535.0f;
      const float t[7] = {-1.0f + 2.0f * x / kN, -1.0f + 2.0f * y / kN, ((x * 7 + y * 13) % 11) / 11.0f, r,
                          static_cast<float>(x) / kN, static_cast<float>(y) / kN, 0.25f + 0.7f * (1.0f - r)};
      v.insert(v.end(), t, t + 7);
    }
  for (int y = 0; y < kN; ++y)
    for (int x = 0; x < kN; ++x) {
      const uint16_t a = static_cast<uint16_t>(y * (kN + 1) + x), b = a + 1, c = static_cast<uint16_t>(a + kN + 1), d = c + 1;
      const uint16_t t[6] = {a, b, c, b, d, c};
      idx.insert(idx.end(), t, t + 6);
    }
  g.nIdx = static_cast<UINT>(idx.size());
  D3D11_BUFFER_DESC bd = {static_cast<UINT>(v.size() * 4), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
  D3D11_SUBRESOURCE_DATA sd = {v.data(), 0, 0};
  if (FAILED(g.dev->CreateBuffer(&bd, &sd, &g.vb))) return false;
  bd = {static_cast<UINT>(idx.size() * 2), D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
  sd.pSysMem = idx.data();
  if (FAILED(g.dev->CreateBuffer(&bd, &sd, &g.ib))) return false;
  bd = {sizeof(Cb), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
  if (FAILED(g.dev->CreateBuffer(&bd, nullptr, &g.cb))) return false;
  // DCS's G-buffer state: reverse-Z GREATER_EQUAL, stencil REPLACE; the decal-like draws blend and test only.
  D3D11_DEPTH_STENCIL_DESC ds = {};
  ds.DepthEnable = TRUE;
  ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
  ds.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
  ds.StencilEnable = TRUE;
  ds.StencilReadMask = ds.StencilWriteMask = 0xff;
  ds.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
  ds.BackFace = ds.FrontFace;
  if (FAILED(g.dev->CreateDepthStencilState(&ds, &g.dsWrite))) return false;
  ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
  ds.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_INCR_SAT, D3D11_COMPARISON_ALWAYS};
  ds.BackFace = ds.FrontFace;
  if (FAILED(g.dev->CreateDepthStencilState(&ds, &g.dsBlend))) return false;
  D3D11_BLEND_DESC bl = {};
  bl.IndependentBlendEnable = FALSE;
  bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
  bl.RenderTarget[0].SrcBlend = bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
  bl.RenderTarget[0].DestBlend = bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
  bl.RenderTarget[0].BlendOp = bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
  if (FAILED(g.dev->CreateBlendState(&bl, &g.bOpaque))) return false;
  bl.RenderTarget[0].BlendEnable = TRUE;
  bl.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
  bl.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
  if (FAILED(g.dev->CreateBlendState(&bl, &g.bAlpha))) return false;
  D3D11_RASTERIZER_DESC rd = {};
  rd.FillMode = D3D11_FILL_SOLID;
  rd.CullMode = D3D11_CULL_NONE;
  rd.DepthClipEnable = TRUE;
  if (FAILED(g.dev->CreateRasterizerState(&rd, &g.rs))) return false;
  if (hw) {
    HMODULE nv = LoadLibraryW(L"nvapi64.dll");
    if (nvsps::Bind(nv, g.sps) == 0) {
      nvsps::QuerySps q = {nvsps::kQuerySpsVer, 0};
      if (g.sps.query(g.dev, &q) == 0 && (q.bits & 3) == 3) {
        nvsps::CustomSemantic sem[2] = {nvsps::MakeSemantic(nvsps::kSemXyzwRight, "NV_XYZW_RIGHT"),
                                        nvsps::MakeSemantic(nvsps::kSemViewportMask, "NV_VIEWPORT_MASK")};
        nvsps::CreateVsEx args = {nvsps::kCreateVsExVer, 2u, sem, FALSE, FALSE};
        g.spsOk = g.sps.createVsEx(g.dev, vX.data(), vX.size(), nullptr, &args, &g.vsSps) == 0 && g.vsSps;
      }
    }
  }
  return true;
}

// ---- DCS-like target sets ----------------------------------------------------------------------------------------

struct ResSpec {
  DXGI_FORMAT res, view;  // resource format, RTV / DSV format
  UINT slices;
  bool depth;
  bool arrayViews;  // DCS's views are Texture2DArray (its 5-slice G-buffer) or Texture2D
};
struct SlotSpec {
  int res;  // index into the config's resources
  UINT slice;
};
struct Config {
  const char* name;
  std::vector<ResSpec> res;
  std::vector<SlotSpec> rt;  // render-target slots 0..n-1
  int ds = -1;               // the depth resource
  UINT ref[3];               // stencil references of the three draws
};

// One eye's DCS targets for a config: resources and the views DCS would bind.
struct EyeSet {
  std::vector<ID3D11Texture2D*> tex;
  Bound bound;
  void Free() {
    bound.Drop();
    for (auto*& t : tex) Rel(t);
    tex.clear();
  }
};

bool HasStencil(DXGI_FORMAT view) { return view == DXGI_FORMAT_D32_FLOAT_S8X24_UINT || view == DXGI_FORMAT_D24_UNORM_S8_UINT; }

bool MakeEyeSet(ID3D11Device* dev, const Config& c, UINT w, UINT h, EyeSet& e) {
  for (const ResSpec& r : c.res) {
    D3D11_TEXTURE2D_DESC d = {w, h, 1, r.slices, r.res, {1, 0}, D3D11_USAGE_DEFAULT,
                              static_cast<UINT>((r.depth ? D3D11_BIND_DEPTH_STENCIL : D3D11_BIND_RENDER_TARGET) | D3D11_BIND_SHADER_RESOURCE), 0, 0};
    ID3D11Texture2D* t = nullptr;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &t))) return false;
    e.tex.push_back(t);
    // Every slice defined (a fresh resource's content is not), also the slices no view of the config binds.
    ID3D11DeviceContext* ctx = nullptr;
    dev->GetImmediateContext(&ctx);
    if (r.depth) {
      D3D11_DEPTH_STENCIL_VIEW_DESC v = {};
      v.Format = r.view;
      v.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
      v.Texture2DArray.ArraySize = r.slices;
      ID3D11DepthStencilView* dv = nullptr;
      if (SUCCEEDED(dev->CreateDepthStencilView(t, &v, &dv)))
        ctx->ClearDepthStencilView(dv, D3D11_CLEAR_DEPTH | (HasStencil(r.view) ? D3D11_CLEAR_STENCIL : 0), 0.5f, 0x77);
      Rel(dv);
    } else {
      D3D11_RENDER_TARGET_VIEW_DESC v = {};
      v.Format = r.view;
      v.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
      v.Texture2DArray.ArraySize = r.slices;
      ID3D11RenderTargetView* rv = nullptr;
      const float k[4] = {0.6f, 0.4f, 0.2f, 0.8f};
      if (SUCCEEDED(dev->CreateRenderTargetView(t, &v, &rv))) ctx->ClearRenderTargetView(rv, k);
      Rel(rv);
    }
    Rel(ctx);
  }
  for (size_t s = 0; s < c.rt.size(); ++s) {
    const ResSpec& r = c.res[c.rt[s].res];
    D3D11_RENDER_TARGET_VIEW_DESC v = {};
    v.Format = r.view;
    if (r.arrayViews) {
      v.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
      v.Texture2DArray.FirstArraySlice = c.rt[s].slice, v.Texture2DArray.ArraySize = 1;
    } else {
      v.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    }
    if (FAILED(dev->CreateRenderTargetView(e.tex[c.rt[s].res], &v, &e.bound.rtv[s]))) return false;
  }
  if (c.ds >= 0) {
    const ResSpec& r = c.res[c.ds];
    D3D11_DEPTH_STENCIL_VIEW_DESC v = {};
    v.Format = r.view;
    v.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    if (FAILED(dev->CreateDepthStencilView(e.tex[c.ds], &v, &e.bound.dsv))) return false;
  }
  return true;
}

// The per-eye transforms: the same projection, the x offset mirrored (the L / R periphery pair).
void SetCb(Rig& g, int draw, UINT view, UINT mask = 0) {
  Cb c = {};
  const float l[4] = {0.82f, 0.79f, 0.137f, -0.021f}, r[4] = {0.82f, 0.79f, -0.137f, -0.021f};
  memcpy(c.xf[0], l, 16);
  memcpy(c.xf[1], r, 16);
  const float d[4][4] = {{0.0f, 0.0f, 1.05f, 0.9f}, {0.21f, -0.13f, 0.72f, 1.1f}, {-0.17f, 0.09f, 0.6f, 0.7f}, {0.05f, 0.31f, 0.45f, 1.0f}};
  memcpy(c.draw, d[draw & 3], 16);
  c.misc[0] = view;
  c.misc[1] = mask;
  g.ctx->UpdateSubresource(g.cb, 0, nullptr, &c, 0, 0);
}

enum Path { kStock = 0, kGs = 1, kSps = 2 };
constexpr UINT kSpsMask = 1u | (2u << 16);  // view 0 -> viewport 0, view 1 -> viewport 1 (pep::PackViewportMasks(1, 2))

// Draw `draw` (0..3) with the path's shaders; the caller has bound the targets and the viewport(s).
void Draw(Rig& g, const Config& c, int draw, Path p, UINT stockView) {
  const UINT stride = 28, off = 0;
  g.ctx->IASetInputLayout(g.il);
  g.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  g.ctx->IASetVertexBuffers(0, 1, &g.vb, &stride, &off);
  g.ctx->IASetIndexBuffer(g.ib, DXGI_FORMAT_R16_UINT, 0);
  g.ctx->VSSetConstantBuffers(0, 1, &g.cb);
  g.ctx->GSSetConstantBuffers(0, 1, &g.cb);
  g.ctx->RSSetState(g.rs);
  const bool blend = draw == 2;
  const float bf[4] = {0, 0, 0, 0};
  g.ctx->OMSetBlendState(blend ? g.bAlpha : g.bOpaque, bf, 0xffffffff);
  g.ctx->OMSetDepthStencilState(blend ? g.dsBlend : g.dsWrite, c.ref[draw % 3]);
  SetCb(g, draw, stockView, kSpsMask);
  g.ctx->VSSetShader(p == kStock ? g.vsStock : p == kGs ? g.vsPair : g.vsSps, nullptr, 0);
  g.ctx->GSSetShader(p == kGs ? g.gs : nullptr, nullptr, 0);
  g.ctx->PSSetShader(g.ps, nullptr, 0);
  g.ctx->DrawIndexed(g.nIdx, 0, 0);
  g.ctx->GSSetShader(nullptr, nullptr, 0);
  if (p == kSps) g.ctx->VSSetShader(nullptr, nullptr, 0);  // the stereo shader is never left bound
}

const float kClear[lrpt::kMaxRt][4] = {{0.1f, 0.2f, 0.3f, 0.4f}, {0.5f, 0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.25f, 0.75f, 0.5f, 0.5f},
                                       {1.0f, 1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.3f, 0.3f, 0.3f, 0.3f}, {0.9f, 0.1f, 0.9f, 0.1f}};

void Viewports(Rig& g, UINT w, UINT h, UINT n) {
  const D3D11_VIEWPORT v[2] = {{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1}, {0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1}};
  g.ctx->RSSetViewports(n, v);
}

void ClearStock(Rig& g, const Config& c, const Bound& b) {
  for (size_t s = 0; s < c.rt.size(); ++s) g.ctx->ClearRenderTargetView(b.rtv[s], kClear[s]);
  if (b.dsv)
    g.ctx->ClearDepthStencilView(b.dsv, D3D11_CLEAR_DEPTH | (HasStencil(c.res[c.ds].view) ? D3D11_CLEAR_STENCIL : 0), 0.0f, 3);
}
void ClearPair(Rig& g, const Config& c, Pair& p, const Binding* b) {
  for (size_t s = 0; s < c.rt.size(); ++s) p.ClearRtv(g.ctx, b, static_cast<int>(s), lrpt::kPair, kClear[s]);
  if (c.ds >= 0) p.ClearDsv(g.ctx, b, lrpt::kPair, D3D11_CLEAR_DEPTH | (HasStencil(c.res[c.ds].view) ? D3D11_CLEAR_STENCIL : 0), 0.0f, 3);
}
void BindStock(Rig& g, const Bound& b) { g.ctx->OMSetRenderTargets(b.NumRtv(), b.NumRtv() ? b.rtv : nullptr, b.dsv); }

void WaitIdle(Rig& g) {
  D3D11_QUERY_DESC qd = {D3D11_QUERY_EVENT, 0};
  ID3D11Query* q = nullptr;
  if (FAILED(g.dev->CreateQuery(&qd, &q))) return;
  g.ctx->End(q);
  BOOL done = FALSE;
  while (g.ctx->GetData(q, &done, sizeof(done), 0) == S_FALSE) Sleep(0);
  Rel(q);
}

// One subresource as tightly packed rows.
bool ReadSub(Rig& g, ID3D11Texture2D* tex, UINT slice, std::vector<uint8_t>& out) {
  D3D11_TEXTURE2D_DESC d;
  tex->GetDesc(&d);
  const UINT bpt = lrpt::TexelBytes(d.Format);
  d.ArraySize = 1, d.MipLevels = 1;
  d.Usage = D3D11_USAGE_STAGING;
  d.BindFlags = 0, d.MiscFlags = 0;
  d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ID3D11Texture2D* st = nullptr;
  if (!bpt || FAILED(g.dev->CreateTexture2D(&d, nullptr, &st))) return false;
  g.ctx->CopySubresourceRegion(st, 0, 0, 0, 0, tex, D3D11CalcSubresource(0, slice, 1), nullptr);
  D3D11_MAPPED_SUBRESOURCE m;
  if (FAILED(g.ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
    Rel(st);
    return false;
  }
  const size_t row = static_cast<size_t>(d.Width) * bpt;
  out.resize(row * d.Height);
  for (UINT y = 0; y < d.Height; ++y) memcpy(&out[y * row], static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch, row);
  g.ctx->Unmap(st, 0);
  Rel(st);
  return true;
}

// Differences between two subresources of format f: defined bits only (R32G8X24: depth 32 + stencil 8; the pad
// counted apart).
struct Diff {
  size_t texels = 0, differ = 0, pad = 0;
};
Diff Compare(DXGI_FORMAT f, const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
  Diff d;
  const UINT bpt = lrpt::TexelBytes(f);
  const bool x24 = f == DXGI_FORMAT_R32G8X24_TYPELESS;
  if (a.size() != b.size() || !bpt) return d.differ = ~size_t(0), d;
  d.texels = a.size() / bpt;
  for (size_t i = 0; i < d.texels; ++i) {
    const uint8_t* p = &a[i * bpt];
    const uint8_t* q = &b[i * bpt];
    if (x24) {
      d.differ += memcmp(p, q, 5) != 0;
      d.pad += memcmp(p + 5, q + 5, 3) != 0;
    } else {
      d.differ += memcmp(p, q, bpt) != 0;
    }
  }
  return d;
}

struct Outcome {
  int why = lrpt::kWhyOk;
  size_t differ = 0, pad = 0, texels = 0, subresources = 0, eyesDiffer = 0, depthWritten = 0;
  bool read = true;
};

// Compares every subresource of every resource: paired DCS targets vs stock ones, both eyes.
void CompareSets(Rig& g, const Config& c, EyeSet (&stock)[2], EyeSet (&dcs)[2], Outcome& o) {
  for (size_t r = 0; r < c.res.size(); ++r)
    for (UINT s = 0; s < c.res[r].slices; ++s)
      for (int e = 0; e < 2; ++e) {
        std::vector<uint8_t> a, b;
        if (!ReadSub(g, stock[e].tex[r], s, a) || !ReadSub(g, dcs[e].tex[r], s, b)) {
          o.read = false;
          continue;
        }
        const Diff d = Compare(c.res[r].res, a, b);
        o.differ += d.differ, o.pad += d.pad, o.texels += d.texels, ++o.subresources;
      }
  // Not vacuous: the eyes' images differ (a slice swap would show), and the draws wrote depth.
  std::vector<uint8_t> l, r;
  const int r0 = c.rt.empty() ? c.ds : c.rt[0].res;
  const UINT s0 = c.rt.empty() ? 0 : c.rt[0].slice;
  if (ReadSub(g, stock[0].tex[r0], s0, l) && ReadSub(g, stock[1].tex[r0], s0, r)) o.eyesDiffer = Compare(c.res[r0].res, l, r).differ;
  if (c.ds >= 0 && ReadSub(g, stock[0].tex[c.ds], 0, l)) {
    const UINT bpt = lrpt::TexelBytes(c.res[c.ds].res);
    for (size_t i = 0; i + bpt <= l.size(); i += bpt) {
      uint32_t z = 0;
      memcpy(&z, &l[i], bpt < 4 ? bpt : 4);
      if (c.res[c.ds].res == DXGI_FORMAT_R24G8_TYPELESS) z &= 0xffffff;
      o.depthWritten += z != 0;
    }
  }
}

// variant 0: clears mirrored onto the pair, three paired draws, CopyOut per eye.
// variant 1: DCS cleared and drew one draw before the paired part (CopyIn), the middle draw is a refused one drawn per
//            eye through the slice views, CopyOutTouched per eye.
Outcome RunScenario(Rig& g, const Config& c, UINT w, UINT h, int variant, Path path) {
  Outcome o;
  EyeSet stock[2], dcs[2];
  bool made = true;
  for (int e = 0; e < 2; ++e) made = made && MakeEyeSet(g.dev, c, w, h, stock[e]) && MakeEyeSet(g.dev, c, w, h, dcs[e]);
  if (!made) {
    o.why = lrpt::kWhyCreate;
    for (int e = 0; e < 2; ++e) stock[e].Free(), dcs[e].Free();
    return o;
  }
  // Stock: one pass per eye.
  for (UINT e = 0; e < 2; ++e) {
    ClearStock(g, c, stock[e].bound);
    BindStock(g, stock[e].bound);
    Viewports(g, w, h, 1);
    if (variant == 1) Draw(g, c, 3, kStock, e);
    for (int d = 0; d < 3; ++d) Draw(g, c, d, kStock, e);
  }
  // Paired.
  if (variant == 1)
    for (UINT e = 0; e < 2; ++e) {
      ClearStock(g, c, dcs[e].bound);
      BindStock(g, dcs[e].bound);
      Viewports(g, w, h, 1);
      Draw(g, c, 3, kStock, e);
    }
  g.ctx->OMSetRenderTargets(0, nullptr, nullptr);
  Pair p;
  const Binding* b = p.Prepare(g.dev, dcs[0].bound, dcs[1].bound, &o.why);
  if (b) {
    if (variant == 0) ClearPair(g, c, p, b);
    else p.CopyIn(g.ctx, b, 0), p.CopyIn(g.ctx, b, 1);
    auto stereo = [&](bool on) {
      if (path == kSps) g.sps.setMode(g.ctx, on ? 2 : 1, on ? lrpt::kRtIndexOffset : 0, on ? 1 : 0);
    };
    p.Bind(g.ctx, b, lrpt::kPair);
    Viewports(g, w, h, path == kSps ? 2 : 1);
    stereo(true);
    Draw(g, c, 0, path, 0);
    if (variant == 1) {
      stereo(false);
      for (UINT e = 0; e < 2; ++e) {
        p.Bind(g.ctx, b, static_cast<int>(e));
        Viewports(g, w, h, 1);
        Draw(g, c, 1, kStock, e);
      }
      p.Bind(g.ctx, b, lrpt::kPair);
      Viewports(g, w, h, path == kSps ? 2 : 1);
      stereo(true);
    } else {
      Draw(g, c, 1, path, 0);
    }
    Draw(g, c, 2, path, 0);
    stereo(false);
    g.ctx->OMSetRenderTargets(0, nullptr, nullptr);
    if (variant == 0) p.CopyOut(g.ctx, b, 0), p.CopyOut(g.ctx, b, 1);
    else p.CopyOutTouched(g.ctx, 0), p.CopyOutTouched(g.ctx, 1);
    CompareSets(g, c, stock, dcs, o);
  }
  p.Release();
  for (int e = 0; e < 2; ++e) stock[e].Free(), dcs[e].Free();
  return o;
}

std::vector<Config> Configs() {
  const DXGI_FORMAT X24 = DXGI_FORMAT_R32G8X24_TYPELESS, D32S8 = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
  std::vector<Config> v;
  v.push_back({"gbuffer (RT0-4 = R8G8_UNORM 5-slice array, RT5 R16G16_FLOAT, R32G8X24 depth+stencil)",
               {{DXGI_FORMAT_R8G8_UNORM, DXGI_FORMAT_R8G8_UNORM, 5, false, true},
                {DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R16G16_FLOAT, 1, false, false},
                {X24, D32S8, 1, true, false}},
               {{0, 0}, {0, 1}, {0, 2}, {0, 3}, {0, 4}, {1, 0}}, 2, {0x11, 0x5a, 0}});
  v.push_back({"rivers / water sea (RT0-2 = array slices 0..2, RT3 R16G16_FLOAT, R32G8X24)",
               {{DXGI_FORMAT_R8G8_UNORM, DXGI_FORMAT_R8G8_UNORM, 5, false, true},
                {DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R16G16_FLOAT, 1, false, false},
                {X24, D32S8, 1, true, false}},
               {{0, 0}, {0, 1}, {0, 2}, {1, 0}}, 2, {0x22, 0x23, 0}});
  v.push_back({"lighting / transparent (R16G16B16A16_FLOAT, R32G8X24)",
               {{DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, false, false}, {X24, D32S8, 1, true, false}},
               {{0, 0}}, 1, {0x80, 0x81, 0}});
  v.push_back({"terrain / flat shadow (R8_UNORM, R32G8X24)",
               {{DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8_UNORM, 1, false, false}, {X24, D32S8, 1, true, false}},
               {{0, 0}}, 1, {0x01, 0xff, 0}});
  v.push_back({"water wave mask shape (R16G16_UNORM, R32_TYPELESS / D32_FLOAT)",
               {{DXGI_FORMAT_R16G16_UNORM, DXGI_FORMAT_R16G16_UNORM, 1, false, false},
                {DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_D32_FLOAT, 1, true, false}},
               {{0, 0}}, 1, {0, 0, 0}});
  v.push_back({"misc (R8G8B8A8_UNORM, R16_FLOAT, R11G11B10_FLOAT, R32_FLOAT, R24G8 / D24S8)",
               {{DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, 1, false, false},
                {DXGI_FORMAT_R16_FLOAT, DXGI_FORMAT_R16_FLOAT, 1, false, false},
                {DXGI_FORMAT_R11G11B10_FLOAT, DXGI_FORMAT_R11G11B10_FLOAT, 1, false, false},
                {DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32_FLOAT, 1, false, false},
                {DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, 1, true, false}},
               {{0, 0}, {1, 0}, {2, 0}, {3, 0}}, 4, {0x40, 0x41, 0}});
  v.push_back({"depth only (R16_TYPELESS / D16_UNORM)", {{DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_D16_UNORM, 1, true, false}}, {}, 0, {0, 0, 0}});
  return v;
}

int g_exactPass = 0, g_exactRuns = 0;

void RunExactness(Rig& g, Path path, UINT w, UINT h, const char* tag) {
  for (const Config& c : Configs())
    for (int variant = 0; variant < 2; ++variant) {
      const Outcome o = RunScenario(g, c, w, h, variant, path);
      char b[640];
      snprintf(b, sizeof(b), "lrpt %s %s %ux%u %s: %s -> paired = stock, %zu of %zu texels differ in %zu subresources (pad bits %zu); eyes differ in %zu, depth written %zu",
               tag, path == kSps ? "SPS" : path == kGs ? "array pass" : "stock", w, h, variant ? "copy-in + refused draw per eye" : "clears mirrored",
               c.name, o.differ, o.texels, o.subresources, o.pad, o.eyesDiffer, o.depthWritten);
      const size_t need = (w * h) / 20;  // the draws cover far more than 5 % of the view
      const bool ok = o.why == lrpt::kWhyOk && o.read && o.subresources > 0 && o.differ == 0 && o.eyesDiffer > need && o.depthWritten > need;
      Check(ok, b);
      ++g_exactRuns, g_exactPass += ok;
      if (o.why != lrpt::kWhyOk) printf("     refused: %s\n", lrpt::WhyText(o.why));
    }
}

// Several bindings sharing DCS's resources in one paired run (G-buffer, rivers on the same array + RT5 + depth,
// transparent on its own target + the same depth), copied back once by CopyOutTouched.
void RunMultiBinding(Rig& g, UINT w, UINT h, const char* tag) {
  const std::vector<Config> all = Configs();
  Config c = all[0];
  c.res.push_back({DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, false, false});  // res 3
  EyeSet stock[2], dcs[2];
  bool made = true;
  for (int e = 0; e < 2; ++e) made = made && MakeEyeSet(g.dev, c, w, h, stock[e]) && MakeEyeSet(g.dev, c, w, h, dcs[e]);
  // The rivers and transparent view sets of each eye, on the same resources.
  Bound riv[2][2], tr[2][2];  // [set: 0 stock, 1 dcs][eye]
  EyeSet* sets[2] = {stock, dcs};
  for (int k = 0; k < 2 && made; ++k)
    for (int e = 0; e < 2 && made; ++e) {
      EyeSet& s = sets[k][e];
      for (int i = 0; i < 3; ++i) (riv[k][e].rtv[i] = s.bound.rtv[i])->AddRef();
      (riv[k][e].rtv[3] = s.bound.rtv[5])->AddRef();
      (riv[k][e].dsv = s.bound.dsv)->AddRef();
      made = SUCCEEDED(g.dev->CreateRenderTargetView(s.tex[3], nullptr, &tr[k][e].rtv[0]));
      (tr[k][e].dsv = s.bound.dsv)->AddRef();
    }
  char b[400];
  snprintf(b, sizeof(b), "lrpt %s multi-binding: target sets made", tag);
  Check(made, b);
  if (made) {
    const Config cr = all[1], ct = all[2];
    for (UINT e = 0; e < 2; ++e) {
      ClearStock(g, c, stock[e].bound);
      g.ctx->ClearRenderTargetView(tr[0][e].rtv[0], kClear[7]);
      BindStock(g, stock[e].bound);
      Viewports(g, w, h, 1);
      Draw(g, c, 0, kStock, e);
      Draw(g, c, 1, kStock, e);
      BindStock(g, riv[0][e]);
      Draw(g, cr, 2, kStock, e);
      BindStock(g, tr[0][e]);
      Draw(g, ct, 3, kStock, e);
    }
    g.ctx->OMSetRenderTargets(0, nullptr, nullptr);
    Pair p;
    int w0 = -1, w1 = -1, w2 = -1;
    const Binding* bg = p.Prepare(g.dev, dcs[0].bound, dcs[1].bound, &w0);
    const Binding* br = p.Prepare(g.dev, riv[1][0], riv[1][1], &w1);
    const Binding* bt = p.Prepare(g.dev, tr[1][0], tr[1][1], &w2);
    snprintf(b, sizeof(b), "lrpt %s multi-binding: three bindings (%s / %s / %s) share four arrays (got %d arrays, %d bindings)", tag,
             lrpt::WhyText(w0), lrpt::WhyText(w1), lrpt::WhyText(w2), p.Arrays(), p.Bindings());
    Check(bg && br && bt && p.Arrays() == 4 && p.Bindings() == 3, b);
    if (bg && br && bt) {
      ClearPair(g, c, p, bg);
      p.ClearRtv(g.ctx, bt, 0, lrpt::kPair, kClear[7]);
      p.Bind(g.ctx, bg, lrpt::kPair);
      Viewports(g, w, h, 1);
      Draw(g, c, 0, kGs, 0);
      Draw(g, c, 1, kGs, 0);
      p.Bind(g.ctx, br, lrpt::kPair);
      Draw(g, cr, 2, kGs, 0);
      p.Bind(g.ctx, bt, lrpt::kPair);
      Draw(g, ct, 3, kGs, 0);
      g.ctx->OMSetRenderTargets(0, nullptr, nullptr);
      const uint32_t n0 = p.CopyOutTouched(g.ctx, 0), n1 = p.CopyOutTouched(g.ctx, 1);
      const uint32_t again = p.CopyOutTouched(g.ctx, 0);
      snprintf(b, sizeof(b), "lrpt %s multi-binding: CopyOutTouched copies each written slice once per eye (%u + %u, want 8 + 8; a second call %u)", tag, n0, n1, again);
      Check(n0 == 8 && n1 == 8 && again == 0, b);
      Outcome o;
      CompareSets(g, c, stock, dcs, o);
      snprintf(b, sizeof(b), "lrpt %s multi-binding: paired = stock over G-buffer + rivers + transparent: %zu of %zu texels differ in %zu subresources (pad %zu)", tag,
               o.differ, o.texels, o.subresources, o.pad);
      Check(o.read && o.subresources == 16 && o.differ == 0 && o.eyesDiffer > (w * h) / 20, b);
    }
    p.Release();
  }
  for (int k = 0; k < 2; ++k)
    for (int e = 0; e < 2; ++e) riv[k][e].Drop(), tr[k][e].Drop();
  for (int e = 0; e < 2; ++e) stock[e].Free(), dcs[e].Free();
}

ULONG Refs(IUnknown* u) {
  u->AddRef();
  return u->Release();
}

// Refusals, the cache, lifetimes, counters, the Calls hooks and the VRAM accounting (no image compared).
void RunPlumbing(Rig& g) {
  const std::vector<Config> all = Configs();
  const Config& G = all[0];
  char b[600];
  auto refuse = [&](const char* what, const Bound& l, const Bound& r, int want) {
    Pair p;
    int why = -1;
    const Binding* x = p.Prepare(g.dev, l, r, &why);
    snprintf(b, sizeof(b), "lrpt refusal: %s -> null, '%s' (got '%s'), nothing left behind (%d arrays, %d bindings)", what,
             lrpt::WhyText(want), lrpt::WhyText(why), p.Arrays(), p.Bindings());
    Check(!x && why == want && p.Arrays() == 0 && p.Bindings() == 0 && p.stats().refusals == 1 && p.stats().arraysCreated == p.stats().arraysReleased, b);
  };
  EyeSet l, r, r2;
  if (!MakeEyeSet(g.dev, G, 624, 616, l) || !MakeEyeSet(g.dev, G, 624, 616, r) || !MakeEyeSet(g.dev, G, 620, 616, r2)) {
    Check(false, "lrpt plumbing: target sets made");
    l.Free(), r.Free(), r2.Free();
    return;
  }
  {
    Pair p;
    int why = -1;
    Check(!p.Prepare(nullptr, l.bound, r.bound, &why) && why == lrpt::kWhyNoDevice, "lrpt refusal: no device");
  }
  refuse("nothing bound", Bound(), Bound(), lrpt::kWhyNoTargets);
  refuse("the same resource in both eyes (WaterWaveMaskPass)", l.bound, l.bound, lrpt::kWhySameResource);
  refuse("the right eye's targets 4 texels narrower", l.bound, r2.bound, lrpt::kWhyResourceDesc);
  {
    Bound nd = r.bound;  // the right eye without its depth (borrowed pointers: never dropped)
    nd.dsv = nullptr;
    refuse("depth bound in one eye only", l.bound, nd, lrpt::kWhyLayout);
  }
  {
    // A view of two slices (the SPS offset needs one slice per bound view).
    D3D11_RENDER_TARGET_VIEW_DESC v = {};
    v.Format = DXGI_FORMAT_R8G8_UNORM;
    v.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
    v.Texture2DArray.ArraySize = 2;
    Bound a, c;
    g.dev->CreateRenderTargetView(l.tex[0], &v, &a.rtv[0]);
    g.dev->CreateRenderTargetView(r.tex[0], &v, &c.rtv[0]);
    refuse("a view of two slices", a, c, lrpt::kWhyViewSlices);
    a.Drop(), c.Drop();
    // The eyes' views on different slices.
    v.Texture2DArray.ArraySize = 1;
    g.dev->CreateRenderTargetView(l.tex[0], &v, &a.rtv[0]);
    v.Texture2DArray.FirstArraySlice = 1;
    g.dev->CreateRenderTargetView(r.tex[0], &v, &c.rtv[0]);
    refuse("the eyes' views on different slices", a, c, lrpt::kWhyViewDesc);
    a.Drop(), c.Drop();
  }
  {
    // Multisampled (DCS's MSAA pipeline), two mips, a different view format, a view of mip 1.
    D3D11_TEXTURE2D_DESC d = {624, 616, 1, 1, DXGI_FORMAT_R8G8B8A8_TYPELESS, {4, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *m0 = nullptr, *m1 = nullptr, *p0 = nullptr, *p1 = nullptr;
    g.dev->CreateTexture2D(&d, nullptr, &m0);
    g.dev->CreateTexture2D(&d, nullptr, &m1);
    d.SampleDesc.Count = 1, d.MipLevels = 2;
    g.dev->CreateTexture2D(&d, nullptr, &p0);
    g.dev->CreateTexture2D(&d, nullptr, &p1);
    Bound a, c;
    D3D11_RENDER_TARGET_VIEW_DESC v = {};
    v.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    v.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS;
    Check(m0 && m1 && p0 && p1, "lrpt refusal: test resources made");
    if (m0 && m1 && p0 && p1) {
      g.dev->CreateRenderTargetView(m0, &v, &a.rtv[0]);
      g.dev->CreateRenderTargetView(m1, &v, &c.rtv[0]);
      refuse("multisampled targets", a, c, lrpt::kWhyViewDimension);
      a.Drop(), c.Drop();
      v.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
      g.dev->CreateRenderTargetView(p0, &v, &a.rtv[0]);
      g.dev->CreateRenderTargetView(p1, &v, &c.rtv[0]);
      refuse("a resource with two mips", a, c, lrpt::kWhyMips);
      c.Drop();
      v.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
      g.dev->CreateRenderTargetView(p1, &v, &c.rtv[0]);
      refuse("the eyes' views in different formats", a, c, lrpt::kWhyViewDesc);
      a.Drop(), c.Drop();
      v.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      v.Texture2D.MipSlice = 1;
      g.dev->CreateRenderTargetView(p0, &v, &a.rtv[0]);
      g.dev->CreateRenderTargetView(p1, &v, &c.rtv[0]);
      refuse("a view of mip 1", a, c, lrpt::kWhyViewSlices);
      a.Drop(), c.Drop();
    }
    Rel(m0), Rel(m1), Rel(p0), Rel(p1);
  }

  // The cache, references and release.
  const ULONG refL = Refs(l.tex[0]), refR = Refs(r.tex[2]), refV = Refs(l.bound.rtv[0]);
  {
    Pair p;
    const Binding* a = p.Prepare(g.dev, l.bound, r.bound);
    const Binding* a2 = p.Prepare(g.dev, l.bound, r.bound);
    snprintf(b, sizeof(b), "lrpt cache: the same views give the same binding (%d arrays, %d bindings; created %llu arrays, %llu bindings)",
             p.Arrays(), p.Bindings(), static_cast<unsigned long long>(p.stats().arraysCreated), static_cast<unsigned long long>(p.stats().bindingsCreated));
    Check(a && a == a2 && p.Arrays() == 3 && p.Bindings() == 1 && p.stats().arraysCreated == 3 && p.stats().bindingsCreated == 1, b);
    if (!a) {
      l.Free(), r.Free(), r2.Free();
      return;
    }
    // The layout: slot s of the G-buffer maps to array slices 2 s, 2 s + 1 of one 10-slice array; RT5 and depth to
    // their own 2-slice arrays.
    UINT s0 = 99, s4 = 99, s5 = 99, sd = 99;
    ID3D11Texture2D* t0 = p.ArrayOf(a, 0, &s0);
    ID3D11Texture2D* t4 = p.ArrayOf(a, 4, &s4);
    ID3D11Texture2D* t5 = p.ArrayOf(a, 5, &s5);
    ID3D11Texture2D* td = p.ArrayOf(a, lrpt::kDsSlot, &sd);
    D3D11_TEXTURE2D_DESC d0 = {}, d5 = {}, dd = {};
    if (t0) t0->GetDesc(&d0);
    if (t5) t5->GetDesc(&d5);
    if (td) td->GetDesc(&dd);
    D3D11_RENDER_TARGET_VIEW_DESC pv = {}, ev = {};
    D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
    a->pairRtv[3]->GetDesc(&pv), a->eyeRtv[1][3]->GetDesc(&ev), a->pairDsv->GetDesc(&dv);
    snprintf(b, sizeof(b), "lrpt layout: RT0-4 -> one 10-slice R8G8 array (slices %u / %u, %u slices), RT5 -> 2-slice R16G16_FLOAT, depth -> 2-slice R32G8X24; "
             "pair view of RT3 = slices %u+%u, eye-1 view = slice %u; DSV %u+%u, format %d",
             s0, s4, d0.ArraySize, pv.Texture2DArray.FirstArraySlice, pv.Texture2DArray.ArraySize, ev.Texture2DArray.FirstArraySlice,
             dv.Texture2DArray.FirstArraySlice, dv.Texture2DArray.ArraySize, static_cast<int>(dv.Format));
    Check(t0 && t0 == t4 && s0 == 0 && s4 == 8 && d0.ArraySize == 10 && d0.Format == DXGI_FORMAT_R8G8_UNORM && t5 != t0 && s5 == 0 &&
              d5.ArraySize == 2 && d5.Format == DXGI_FORMAT_R16G16_FLOAT && sd == 0 && dd.ArraySize == 2 && dd.Format == DXGI_FORMAT_R32G8X24_TYPELESS &&
              pv.Texture2DArray.FirstArraySlice == 6 && pv.Texture2DArray.ArraySize == 2 && ev.Texture2DArray.FirstArraySlice == 7 &&
              ev.Texture2DArray.ArraySize == 1 && dv.Format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT && dv.Texture2DArray.ArraySize == 2 && a->numRtv == 6,
          b);
    // VRAM accounting at DCS's periphery size: 624 x 616 x (2 x 5 x 2 + 4 x 2 + 8 x 2) bytes.
    const uint64_t want = 624ull * 616 * (2 * 5 * 2 + 4 * 2 + 8 * 2), copy = 624ull * 616 * (2 * 5 + 4 + 8);
    snprintf(b, sizeof(b), "lrpt VRAM: the G-buffer pair's arrays %.2f MiB (want %.2f), one eye's copy-out moves %.2f MiB in 7 copies",
             p.ArrayBytes() / 1048576.0, want / 1048576.0, p.CopyBytes(a) / 1048576.0);
    Check(p.ArrayBytes() == want && p.CopyBytes(a) == copy, b);
    snprintf(b, sizeof(b), "lrpt references: held while prepared (texture %lu -> %lu, view %lu -> %lu)", refL, Refs(l.tex[0]), refV, Refs(l.bound.rtv[0]));
    Check(Refs(l.tex[0]) > refL && Refs(l.bound.rtv[0]) > refV, b);
    // Frames go by: a binding used every frame stays, an unused one goes with its arrays.
    for (int f = 0; f < 3; ++f) p.Tick(), p.ReleaseUnused(2), p.Prepare(g.dev, l.bound, r.bound);
    Check(p.Bindings() == 1 && p.Arrays() == 3, "lrpt lifetime: a binding prepared every frame is kept");
    // DCS reallocates its targets (resize, mission change): a new binding; the old one goes after 2 unused frames.
    EyeSet l2, r3;
    MakeEyeSet(g.dev, G, 624, 616, l2);
    MakeEyeSet(g.dev, G, 624, 616, r3);
    const Binding* n = p.Prepare(g.dev, l2.bound, r3.bound);
    const int arraysBoth = p.Arrays();
    for (int f = 0; f < 4; ++f) p.Tick(), p.Prepare(g.dev, l2.bound, r3.bound), p.ReleaseUnused(2);
    snprintf(b, sizeof(b), "lrpt lifetime: reallocated targets get their own binding (%d arrays with both), the old ones are dropped after 2 unused frames (%d arrays, %d bindings; references %lu, want %lu)",
             arraysBoth, p.Arrays(), p.Bindings(), Refs(l.tex[0]), refL);
    Check(n && n != a && arraysBoth == 6 && p.Arrays() == 3 && p.Bindings() == 1 && Refs(l.tex[0]) == refL && Refs(r.tex[2]) == refR, b);
    p.Release();
    Check(p.Arrays() == 0 && p.Bindings() == 0 && p.stats().arraysCreated == p.stats().arraysReleased && p.stats().bindingsCreated == p.stats().bindingsReleased &&
              Refs(l2.tex[0]) == refL,
          "lrpt lifetime: Release frees every array and binding and drops every reference to DCS's objects");
    l2.Free(), r3.Free();
  }
  snprintf(b, sizeof(b), "lrpt references: back to DCS's own after the pair is gone (texture %lu, view %lu)", Refs(l.tex[0]), Refs(l.bound.rtv[0]));
  Check(Refs(l.tex[0]) == refL && Refs(l.bound.rtv[0]) == refV, b);

  // Calls: every bind, clear and copy goes through the entries S9 passes (the originals behind its hooks).
  {
    static int nOm, nCopy, nClrR, nClrD;
    nOm = nCopy = nClrR = nClrD = 0;
    lrpt::Calls cl;
    cl.omSetRenderTargets = [](ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* v, ID3D11DepthStencilView* d) {
      ++nOm;
      c->OMSetRenderTargets(n, v, d);
    };
    cl.copySubresourceRegion = [](ID3D11DeviceContext* c, ID3D11Resource* d, UINT ds, UINT x, UINT y, UINT z, ID3D11Resource* s, UINT ss, const D3D11_BOX* bx) {
      ++nCopy;
      c->CopySubresourceRegion(d, ds, x, y, z, s, ss, bx);
    };
    cl.clearRenderTargetView = [](ID3D11DeviceContext* c, ID3D11RenderTargetView* v, const FLOAT col[4]) {
      ++nClrR;
      c->ClearRenderTargetView(v, col);
    };
    cl.clearDepthStencilView = [](ID3D11DeviceContext* c, ID3D11DepthStencilView* v, UINT f, FLOAT d, UINT8 s) {
      ++nClrD;
      c->ClearDepthStencilView(v, f, d, s);
    };
    Pair p;
    const Binding* a = p.Prepare(g.dev, l.bound, r.bound);
    if (a) {
      for (int s = 0; s < 6; ++s) p.ClearRtv(g.ctx, a, s, lrpt::kPair, kClear[s], cl);
      p.ClearDsv(g.ctx, a, lrpt::kEye1, D3D11_CLEAR_DEPTH, 0.0f, 0, cl);
      p.Bind(g.ctx, a, lrpt::kPair, cl);
      p.Bind(g.ctx, a, lrpt::kEye0, cl);
      p.CopyIn(g.ctx, a, 1, cl);
      p.CopyOut(g.ctx, a, 0, cl);
      const uint32_t t = p.CopyOutTouched(g.ctx, 1, cl);
      g.ctx->OMSetRenderTargets(0, nullptr, nullptr);
      int eye = -1;
      const int slot = p.SlotOf(a, r.bound.rtv[5], &eye), slotD = p.SlotOf(a, l.bound.dsv), none = p.SlotOf(a, r2.bound.rtv[0]);
      snprintf(b, sizeof(b), "lrpt calls: binds %d, copies %d (in 7 + out 7 + touched %u), clears %d + %d go through Calls; SlotOf finds DCS's views (RT5 right -> %d eye %d, depth -> %d, foreign -> %d)",
               nOm, nCopy, t, nClrR, nClrD, slot, eye, slotD, none);
      Check(nOm == 2 && nCopy == 21 && t == 7 && nClrR == 6 && nClrD == 1 && slot == 5 && eye == 1 && slotD == lrpt::kDsSlot && none == -1 &&
                p.stats().copiesIn == 7 && p.stats().copiesOut == 14 && p.stats().binds == 2 && p.stats().clears == 7,
            b);
    } else {
      Check(false, "lrpt calls: binding prepared");
    }
  }
  // Texel sizes of every format DCS binds as a target or depth (and the refused ones).
  Check(lrpt::TexelBytes(DXGI_FORMAT_R8G8_UNORM) == 2 && lrpt::TexelBytes(DXGI_FORMAT_R16G16_FLOAT) == 4 &&
            lrpt::TexelBytes(DXGI_FORMAT_R32G8X24_TYPELESS) == 8 && lrpt::TexelBytes(DXGI_FORMAT_R16G16B16A16_FLOAT) == 8 &&
            lrpt::TexelBytes(DXGI_FORMAT_R8_UNORM) == 1 && lrpt::TexelBytes(DXGI_FORMAT_R16G16_UNORM) == 4 &&
            lrpt::TexelBytes(DXGI_FORMAT_R32_TYPELESS) == 4 && lrpt::TexelBytes(DXGI_FORMAT_R8G8B8A8_UNORM) == 4 &&
            lrpt::TexelBytes(DXGI_FORMAT_R16_FLOAT) == 2 && lrpt::TexelBytes(DXGI_FORMAT_R11G11B10_FLOAT) == 4 &&
            lrpt::TexelBytes(DXGI_FORMAT_R24G8_TYPELESS) == 4 && lrpt::TexelBytes(DXGI_FORMAT_R16_TYPELESS) == 2 &&
            lrpt::TexelBytes(DXGI_FORMAT_B8G8R8A8_UNORM) == 4 && lrpt::TexelBytes(DXGI_FORMAT_R32G32B32A32_FLOAT) == 16 &&
            lrpt::TexelBytes(DXGI_FORMAT_BC1_UNORM) == 0 && lrpt::TexelBytes(DXGI_FORMAT_R1_UNORM) == 0 && lrpt::TexelBytes(DXGI_FORMAT_NV12) == 0,
        "lrpt texel sizes: every DCS target format known, block-compressed / bit / video formats refused");
  l.Free(), r.Free(), r2.Free();
}

// ---- GPU only: copy-out cost and VRAM ---------------------------------------------------------------------------

double Pct(std::vector<double> v, int pct) {
  if (v.empty()) return -1;
  std::sort(v.begin(), v.end());
  return v[v.size() * pct / 100];
}

void RunGpuCost(Rig& g) {
  const Config G = Configs()[0];
  const UINT sizes[3][2] = {{476, 468}, {624, 616}, {1132, 1120}};
  const D3D11_QUERY_DESC dj = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, ts = {D3D11_QUERY_TIMESTAMP, 0};
  for (const auto& sz : sizes) {
    EyeSet l, r;
    if (!MakeEyeSet(g.dev, G, sz[0], sz[1], l) || !MakeEyeSet(g.dev, G, sz[0], sz[1], r)) {
      Check(false, "lrpt gpu cost: target sets made");
      l.Free(), r.Free();
      return;
    }
    WaitIdle(g);
    DXGI_QUERY_VIDEO_MEMORY_INFO m0 = {}, m1 = {};
    const bool vram0 = g.ad3 && SUCCEEDED(g.ad3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &m0));
    Pair p;
    const Binding* b = p.Prepare(g.dev, l.bound, r.bound);
    if (!b) {
      Check(false, "lrpt gpu cost: binding prepared");
      l.Free(), r.Free();
      return;
    }
    ClearPair(g, G, p, b);
    WaitIdle(g);
    const bool vram1 = g.ad3 && SUCCEEDED(g.ad3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &m1));
    // Three timings: both eyes' copy-out (the pairing's cost), the right eye only, both eyes' copy-in.
    std::vector<double> both, right, in;
    for (int it = 0; it < 330; ++it) {
      ClearPair(g, G, p, b);
      p.Bind(g.ctx, b, lrpt::kPair);
      Viewports(g, sz[0], sz[1], 1);
      Draw(g, G, 0, kGs, 0);  // the arrays rendered (compressed) as after DCS's pass
      Draw(g, G, 1, kGs, 0);
      g.ctx->OMSetRenderTargets(0, nullptr, nullptr);
      ID3D11Query *qd = nullptr, *t[2] = {};
      g.dev->CreateQuery(&dj, &qd);
      for (auto*& q : t) g.dev->CreateQuery(&ts, &q);
      if (!qd || !t[0] || !t[1]) break;
      g.ctx->Begin(qd);
      const int kind = it % 3;
      g.ctx->End(t[0]);
      if (kind == 0) p.CopyOut(g.ctx, b, 0), p.CopyOut(g.ctx, b, 1);
      else if (kind == 1) p.CopyOut(g.ctx, b, 1);
      else p.CopyIn(g.ctx, b, 0), p.CopyIn(g.ctx, b, 1);
      g.ctx->End(t[1]);
      g.ctx->End(qd);
      D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d = {};
      while (g.ctx->GetData(qd, &d, sizeof(d), 0) == S_FALSE) Sleep(0);
      UINT64 a = 0, e = 0;
      while (g.ctx->GetData(t[0], &a, sizeof(a), 0) == S_FALSE) Sleep(0);
      while (g.ctx->GetData(t[1], &e, sizeof(e), 0) == S_FALSE) Sleep(0);
      if (it >= 30 && !d.Disjoint && d.Frequency && e >= a) {
        const double us = static_cast<double>(e - a) * 1e6 / static_cast<double>(d.Frequency);
        (kind == 0 ? both : kind == 1 ? right : in).push_back(us);
      }
      Rel(qd);
      for (auto*& q : t) Rel(q);
    }
    char line[500];
    snprintf(line, sizeof(line), "lrpt gpu %s %ux%u: copy-out both eyes median %.1f us (p10 %.1f, p90 %.1f, n %zu), right eye only %.1f us, copy-in both %.1f us; "
             "%.2f MiB per eye in 7 copies",
             g.gpu.c_str(), sz[0], sz[1], Pct(both, 50), Pct(both, 10), Pct(both, 90), both.size(), Pct(right, 50), Pct(in, 50), p.CopyBytes(b) / 1048576.0);
    Check(both.size() > 50 && right.size() > 50 && in.size() > 50, line);
    const double dv = vram0 && vram1 ? (static_cast<double>(m1.CurrentUsage) - static_cast<double>(m0.CurrentUsage)) / 1048576.0 : -1;
    snprintf(line, sizeof(line), "lrpt vram %s %ux%u: arrays %.2f MiB by texel bytes, process local usage %+.2f MiB after creating them (%s)",
             g.gpu.c_str(), sz[0], sz[1], p.ArrayBytes() / 1048576.0, dv, vram0 && vram1 ? "QueryVideoMemoryInfo" : "not available");
    Check(vram0 && vram1, line);
    p.Release();
    l.Free(), r.Free();
  }
}

void Run() {
  printf("-- lrp S2: render-target slice plumbing (one array pass + copy-out = two stock passes, byte for byte) --\n");
  g_exactPass = g_exactRuns = 0;
  Rig warp;
  if (!MakeRig(warp, false)) {
    Check(false, "lrpt: WARP rig (device, shaders, states)");
    warp.Free();
    return;
  }
  RunPlumbing(warp);
  RunExactness(warp, kGs, 624, 616, "WARP");
  RunExactness(warp, kGs, 77, 53, "WARP");  // an odd size: no tile alignment hides a slice offset
  RunMultiBinding(warp, 624, 616, "WARP");
  warp.Free();
  const char* hw = getenv("QV_LRPT_HW");
  if (hw && *hw == '1') {
    Rig gpu;
    if (!MakeRig(gpu, true)) {
      QvSkip("lrpt GPU: no NVIDIA adapter / device\n");
    } else {
      printf("     GPU: %s, single-pass stereo with XYZW: %s\n", gpu.gpu.c_str(), gpu.spsOk ? "yes" : "no");
      RunExactness(gpu, kGs, 624, 616, "GPU");
      if (gpu.spsOk) {
        RunExactness(gpu, kSps, 624, 616, "GPU");
        RunExactness(gpu, kSps, 1132, 1120, "GPU");
      } else {
        QvSkip("lrpt GPU: single-pass stereo with XYZW not available (NVAPI)\n");
      }
      RunMultiBinding(gpu, 624, 616, "GPU");
      RunGpuCost(gpu);
    }
    gpu.Free();
  } else {
    printf("     (QV_LRPT_HW=1: the same on the GPU, the SPS path, the copy-out's GPU time and VRAM)\n");
  }
  printf("lrpt: %d of %d exactness runs equal byte for byte\n", g_exactPass, g_exactRuns);
}

}  // namespace lrpttest

