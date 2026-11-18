// Per-eye single pass, terrain stage: the D3D11 part (design docs/research/R152_per_eye_single_pass.md; the pure plan
// is pep_terrain.h). Used by the offline proof (tools/pep_exact) and the tests; the DCS hook will drive the same calls.
//
// One eye's targets (EyeTargets): for every render target DCS binds in its main G-buffer pass and for its depth-
// stencil, a texture array of 1 + kMaxSlices slices at the larger size per axis (slice 0 = the periphery, slices 1..
// = the focus runs), plus one R32G32B32A32_FLOAT array for the stored world position (deferred motion vectors).
// Arrays, not an atlas: R120a 3.5 found an atlas offset moves depth.
//
//  - CopyIn / CopyOut: DCS's periphery targets into slice 0 at the terrain item's start and back at its end. Colours
//    by CopySubresourceRegion; depth through SV_Depth (a float copy) and stencil one bit plane per pass (D3D11 has no
//    stencil export), because a depth-stencil copy must be a whole subresource of equal size.
//  - Merged draws: single-pass stereo (NvAPI, nvapi_sps_min.h) with the RT index offset of the focus run's slice and
//    independent viewport masks (view 0: viewport 0, view 1: viewport 1; the clone writes the mask). Not here: the
//    shader swap rides on DCS's own binds (the hook).
//  - ClearFocus: the focus slices before the periphery pass draws into them (depth far, stencil to a passing value,
//    the world position to a NaN sentinel, colours 0).
//  - Composite: one full-screen triangle over DCS's focus targets with the run's own depth-stencil and blend state
//    (pept::CompositeOk decides when that equals drawing the run); colours from the slice, depth by SV_Depth, motion
//    vectors recomputed from the stored world position with DCS's real focus buffers (cPerView b7, TerrainContext
//    b11) by the same arithmetic as DCS's pixel shaders (pept::FindMvShape; bit-equality proven offline per shader).
#pragma once

#include <d3d11.h>
#include <d3dcompiler.h>
#include <stdint.h>
#include <stdio.h>

#include <string>
#include <vector>

#include "nvapi_sps_min.h"
#include "pep_terrain.h"

namespace pept {

template <class T>
struct Ref {
  T* p = nullptr;
  Ref() = default;
  Ref(const Ref&) = delete;
  Ref& operator=(const Ref&) = delete;
  Ref(Ref&& o) noexcept : p(o.p) { o.p = nullptr; }
  Ref& operator=(Ref&& o) noexcept {
    if (this != &o) Reset(), p = o.p, o.p = nullptr;
    return *this;
  }
  ~Ref() { Reset(); }
  void Reset() {
    if (p) p->Release(), p = nullptr;
  }
  T** Put() { return Reset(), &p; }
  T* operator->() const { return p; }
  operator T*() const { return p; }
};

constexpr int kArraySlices = 1 + kMaxSlices;
constexpr int kMaxRts = 7;  // DCS binds 6 (five G-buffer slices + motion vectors); the world position takes one more

// What DCS binds in its main G-buffer pass of one eye.
struct TargetLayout {
  uint32_t nRt = 0;
  DXGI_FORMAT rt[kMaxRts] = {};  // the RTV formats
  DXGI_FORMAT dsTex = DXGI_FORMAT_R32G8X24_TYPELESS;
  uint32_t wP = 0, hP = 0, wF = 0, hF = 0;  // periphery / focus target sizes
  int mvRt = -1;                            // the motion-vector target (the shaders' MvShape output)
};

inline DXGI_FORMAT DsvFormat(DXGI_FORMAT tex) {
  switch (tex) {
    case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_D24_UNORM_S8_UINT;
    default: return DXGI_FORMAT_UNKNOWN;
  }
}
inline DXGI_FORMAT DepthSrvFormat(DXGI_FORMAT tex) {
  return tex == DXGI_FORMAT_R32G8X24_TYPELESS ? DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS : DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
}
inline DXGI_FORMAT StencilSrvFormat(DXGI_FORMAT tex) {
  return tex == DXGI_FORMAT_R32G8X24_TYPELESS ? DXGI_FORMAT_X32_TYPELESS_G8X24_UINT : DXGI_FORMAT_X24_TYPELESS_G8_UINT;
}
// 'u' integer (uint4 in HLSL), 'i' signed integer, 'f' everything a float4 round-trips exactly (UNORM, SNORM, FLOAT).
inline char FormatClass(DXGI_FORMAT f) {
  switch (f) {
    case DXGI_FORMAT_R32G32B32A32_UINT: case DXGI_FORMAT_R32G32B32_UINT: case DXGI_FORMAT_R16G16B16A16_UINT:
    case DXGI_FORMAT_R32G32_UINT: case DXGI_FORMAT_R10G10B10A2_UINT: case DXGI_FORMAT_R8G8B8A8_UINT:
    case DXGI_FORMAT_R16G16_UINT: case DXGI_FORMAT_R32_UINT: case DXGI_FORMAT_R8G8_UINT: case DXGI_FORMAT_R16_UINT:
    case DXGI_FORMAT_R8_UINT:
      return 'u';
    case DXGI_FORMAT_R32G32B32A32_SINT: case DXGI_FORMAT_R32G32B32_SINT: case DXGI_FORMAT_R16G16B16A16_SINT:
    case DXGI_FORMAT_R32G32_SINT: case DXGI_FORMAT_R8G8B8A8_SINT: case DXGI_FORMAT_R16G16_SINT: case DXGI_FORMAT_R32_SINT:
    case DXGI_FORMAT_R8G8_SINT: case DXGI_FORMAT_R16_SINT: case DXGI_FORMAT_R8_SINT:
      return 'i';
    default:
      return 'f';
  }
}

// ---------------------------------------------------------------------------
// Shaders (compiled once per device with d3dcompiler_47; /Gis keeps fxc from reordering the motion-vector arithmetic)
// ---------------------------------------------------------------------------
inline const char* FullScreenVs() {
  return "float4 main(uint id : SV_VertexID) : SV_Position {\n"
         "  float2 uv = float2((id << 1) & 2, id & 2);\n"
         "  return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);\n"
         "}\n";
}
// Depth (and, with STENCIL_BIT, one stencil bit plane) of a source texture or array slice. Every texel of the target.
inline const char* DepthCopyPs() {
  return "#if SRC_ARRAY\n"
         "Texture2DArray<float> d : register(t0); Texture2DArray<uint2> s : register(t1);\n"
         "#define LD(t, p) t.Load(int4(p, SLICE, 0))\n"
         "#else\n"
         "Texture2D<float> d : register(t0); Texture2D<uint2> s : register(t1);\n"
         "#define LD(t, p) t.Load(int3(p, 0))\n"
         "#endif\n"
         "cbuffer K : register(b0) { uint bitMask; uint3 pad; }\n"
         "float main(float4 p : SV_Position) : SV_Depth {\n"
         "  int2 q = int2(p.xy);\n"
         "#if STENCIL_BIT\n"
         "  if ((LD(s, q).y & bitMask) == 0) discard;\n"
         "#endif\n"
         "  return LD(d, q);\n"
         "}\n";
}
// The composite of a focus slice. RTn: 0 absent, 1 float4, 2 uint4, 3 int4. MV_RT: the motion-vector target (-1
// none). Every DCS shader of the census computes its motion vectors as below (pept::FindMvShape checks the shape;
// tools/pep_exact proves the bits per shader).
inline std::string CompositePs(const TargetLayout& l) {
  std::string s =
      "Texture2DArray<float> gDepth : register(t8);\n"
      "Texture2DArray<float4> gWorld : register(t9);\n"
      "cbuffer cPerView : register(b7) { float4 pv[151]; }\n"
      "cbuffer cTc : register(b11) { float4 tc[136]; }\n"
      "cbuffer K : register(b0) { uint slice; uint3 pad; }\n"
      "struct O {\n";
  char b[1024];
  for (uint32_t i = 0; i < l.nRt; ++i) {
    const char c = FormatClass(l.rt[i]);
    snprintf(b, sizeof(b), "  %s o%u : SV_Target%u;\n", c == 'u' ? "uint4" : c == 'i' ? "int4" : "float4", i, i);
    s += b;
  }
  s += "  float depth : SV_Depth;\n};\n";
  for (uint32_t i = 0; i < l.nRt; ++i) {
    const char c = FormatClass(l.rt[i]);
    snprintf(b, sizeof(b), "Texture2DArray<%s> g%u : register(t%u);\n", c == 'u' ? "uint4" : c == 'i' ? "int4" : "float4", i, i);
    s += b;
  }
  s +=
      "O main(float4 p : SV_Position) {\n"
      "  int4 q = int4(int2(p.xy), slice, 0);\n"
      "  O o;\n"
      "  float d = gDepth.Load(q);\n"
      "  float4 v = gWorld.Load(q);\n"
      "  if (asuint(d) == 0 && asuint(v.w) == 0xffffffffu) discard;  // nothing of the run covered the texel\n"
      "  o.depth = d;\n";
  for (uint32_t i = 0; i < l.nRt; ++i) {
    snprintf(b, sizeof(b), "  o.o%u = g%u.Load(q);\n", i, i);
    s += b;
  }
  if (l.mvRt >= 0 && static_cast<uint32_t>(l.mvRt) < l.nRt) {
    snprintf(b, sizeof(b),
             "  {\n"
             "    float4 c;\n"
             "    c.x = dot(v, tc[20]); c.y = dot(v, tc[21]); c.z = dot(v, tc[22]); c.w = dot(v, tc[23]);\n"
             "    float2 prev = float2(dot(c, pv[32]), dot(c, pv[33])) / dot(c, pv[35]);\n"
             "    float2 cur = c.xy / c.w;\n"
             "    float2 m = (prev - cur) * float2(0.5, 0.5);\n"
             "    m = m * float2(asuint(pv[106].xy));\n"
             "    o.o%d.xy = m * float2(1.0, -1.0);\n"
             "  }\n",
             l.mvRt);
    s += b;
  }
  s += "  return o;\n}\n";
  return s;
}

inline bool Compile(pD3DCompile compile, const std::string& src, const char* target, const D3D_SHADER_MACRO* defs,
                    std::vector<uint8_t>& out, std::string* err) {
  ID3DBlob *code = nullptr, *msg = nullptr;
  const HRESULT hr = compile(src.data(), src.size(), "pept", defs, nullptr, "main", target,
                             D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_IEEE_STRICTNESS, 0, &code, &msg);
  if (FAILED(hr) || !code) {
    if (err) *err = msg ? std::string(static_cast<const char*>(msg->GetBufferPointer()), msg->GetBufferSize()) : "compile failed";
    if (msg) msg->Release();
    return false;
  }
  out.assign(static_cast<const uint8_t*>(code->GetBufferPointer()),
             static_cast<const uint8_t*>(code->GetBufferPointer()) + code->GetBufferSize());
  code->Release();
  if (msg) msg->Release();
  return true;
}

// ---------------------------------------------------------------------------
// One eye's slice arrays and the passes over them
// ---------------------------------------------------------------------------
struct EyeTargets {
  TargetLayout l;
  uint32_t w = 0, h = 0;
  Ref<ID3D11Texture2D> rt[kMaxRts], world, ds;
  Ref<ID3D11RenderTargetView> rtvAll[kMaxRts], worldAll;  // every slice (the merged draws' RT array)
  Ref<ID3D11RenderTargetView> rtvSlice[kArraySlices][kMaxRts], worldSlice[kArraySlices];
  Ref<ID3D11ShaderResourceView> srvRt[kMaxRts], srvWorld, srvDepth, srvStencil;
  Ref<ID3D11DepthStencilView> dsvAll, dsvSlice[kArraySlices];
  // helpers
  Ref<ID3D11VertexShader> vsFull;
  Ref<ID3D11PixelShader> psDepthArr, psBitArr, psDepthTex, psBitTex, psComposite;
  Ref<ID3D11DepthStencilState> dssCopyDepth, dssBit[8];
  Ref<ID3D11RasterizerState> rsFull;
  Ref<ID3D11BlendState> bsNone;
  Ref<ID3D11Buffer> cbK[8], cbSlice[kArraySlices];
  std::string err;

  bool Create(ID3D11Device* dev, pD3DCompile compile, const TargetLayout& layout) {
    l = layout;
    w = l.wP > l.wF ? l.wP : l.wF;
    h = l.hP > l.hF ? l.hP : l.hF;
    if (!l.nRt || l.nRt > kMaxRts - 1 || !w || !h) return Fail("layout");
    for (uint32_t i = 0; i <= l.nRt; ++i) {
      const bool isWorld = i == l.nRt;
      const DXGI_FORMAT f = isWorld ? DXGI_FORMAT_R32G32B32A32_FLOAT : l.rt[i];
      D3D11_TEXTURE2D_DESC d = {w, h, 1, kArraySlices, f, {1, 0}, D3D11_USAGE_DEFAULT,
                                D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
      ID3D11Texture2D** tex = isWorld ? world.Put() : rt[i].Put();
      if (FAILED(dev->CreateTexture2D(&d, nullptr, tex))) return Fail("render-target array");
      D3D11_RENDER_TARGET_VIEW_DESC rv = {};
      rv.Format = f;
      rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
      rv.Texture2DArray.ArraySize = kArraySlices;
      if (FAILED(dev->CreateRenderTargetView(*tex, &rv, isWorld ? worldAll.Put() : rtvAll[i].Put()))) return Fail("rtv");
      for (UINT s = 0; s < kArraySlices; ++s) {
        rv.Texture2DArray.FirstArraySlice = s, rv.Texture2DArray.ArraySize = 1;
        if (FAILED(dev->CreateRenderTargetView(*tex, &rv, isWorld ? worldSlice[s].Put() : rtvSlice[s][i].Put()))) return Fail("rtv");
      }
      D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
      sv.Format = f;
      sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
      sv.Texture2DArray.MipLevels = 1, sv.Texture2DArray.ArraySize = kArraySlices;
      if (FAILED(dev->CreateShaderResourceView(*tex, &sv, isWorld ? srvWorld.Put() : srvRt[i].Put()))) return Fail("srv");
    }
    D3D11_TEXTURE2D_DESC d = {w, h, 1, kArraySlices, l.dsTex, {1, 0}, D3D11_USAGE_DEFAULT,
                              D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    if (DsvFormat(l.dsTex) == DXGI_FORMAT_UNKNOWN || FAILED(dev->CreateTexture2D(&d, nullptr, ds.Put()))) return Fail("depth array");
    D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
    dv.Format = DsvFormat(l.dsTex);
    dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
    dv.Texture2DArray.ArraySize = kArraySlices;
    if (FAILED(dev->CreateDepthStencilView(ds, &dv, dsvAll.Put()))) return Fail("dsv");
    for (UINT s = 0; s < kArraySlices; ++s) {
      dv.Texture2DArray.FirstArraySlice = s, dv.Texture2DArray.ArraySize = 1;
      if (FAILED(dev->CreateDepthStencilView(ds, &dv, dsvSlice[s].Put()))) return Fail("dsv");
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
    sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    sv.Texture2DArray.MipLevels = 1, sv.Texture2DArray.ArraySize = kArraySlices;
    sv.Format = DepthSrvFormat(l.dsTex);
    if (FAILED(dev->CreateShaderResourceView(ds, &sv, srvDepth.Put()))) return Fail("depth srv");
    sv.Format = StencilSrvFormat(l.dsTex);
    if (FAILED(dev->CreateShaderResourceView(ds, &sv, srvStencil.Put()))) return Fail("stencil srv");
    return MakeHelpers(dev, compile);
  }

  // DCS's periphery targets -> slice 0 (colours: the periphery's rectangle; depth and stencil: shader copies).
  // rtTex / rtSub: the texture and subresource each of DCS's RTVs names; dsSrvDepth / dsSrvStencil: SRVs of DCS's
  // depth texture (its depth and stencil planes).
  void CopyIn(ID3D11DeviceContext* c, ID3D11Resource* const* rtTex, const UINT* rtSub, ID3D11ShaderResourceView* dsSrvDepth,
              ID3D11ShaderResourceView* dsSrvStencil) {
    const D3D11_BOX box = {0, 0, 0, l.wP, l.hP, 1};
    for (uint32_t i = 0; i < l.nRt; ++i) c->CopySubresourceRegion(rt[i], D3D11CalcSubresource(0, 0, 1), 0, 0, 0, rtTex[i], rtSub[i], &box);
    c->ClearDepthStencilView(dsvSlice[0], D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.0f, 0);
    DepthPasses(c, dsvSlice[0], l.wP, l.hP, dsSrvDepth, dsSrvStencil, false);
  }
  // slice 0 -> DCS's periphery targets.
  void CopyOut(ID3D11DeviceContext* c, ID3D11Resource* const* rtTex, const UINT* rtSub, ID3D11DepthStencilView* dcsDsv) {
    const D3D11_BOX box = {0, 0, 0, l.wP, l.hP, 1};
    for (uint32_t i = 0; i < l.nRt; ++i) c->CopySubresourceRegion(rtTex[i], rtSub[i], 0, 0, 0, rt[i], D3D11CalcSubresource(0, 0, 1), &box);
    c->ClearDepthStencilView(dcsDsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.0f, 0);
    DepthPasses(c, dcsDsv, l.wP, l.hP, srvDepth, srvStencil, true);
  }
  // The focus slices before the periphery pass draws into them.
  void ClearFocus(ID3D11DeviceContext* c, uint8_t stencilClear) {
    const float zero[4] = {0, 0, 0, 0};
    uint32_t nanBits[4] = {0, 0, 0, 0xffffffffu};
    float sentinel[4];
    memcpy(sentinel, nanBits, 16);
    for (int s = 1; s < kArraySlices; ++s) {
      for (uint32_t i = 0; i < l.nRt; ++i) c->ClearRenderTargetView(rtvSlice[s][i], zero);
      c->ClearRenderTargetView(worldSlice[s], sentinel);
      c->ClearDepthStencilView(dsvSlice[s], D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.0f, stencilClear);
    }
  }
  // The merged draws' bindings: every array RTV + the world position, the array DSV, viewport 0 = the periphery,
  // viewport 1 = the focus (both at the origin; the focus scissor = its viewport).
  void BindMerged(ID3D11DeviceContext* c, const D3D11_VIEWPORT& vpP, const D3D11_VIEWPORT& vpF) {
    ID3D11RenderTargetView* v[kMaxRts] = {};
    for (uint32_t i = 0; i < l.nRt; ++i) v[i] = rtvAll[i];
    v[l.nRt] = worldAll;
    c->OMSetRenderTargets(l.nRt + 1, v, dsvAll);
    const D3D11_VIEWPORT vps[2] = {vpP, vpF};
    const D3D11_RECT sc[2] = {{0, 0, static_cast<LONG>(vpP.Width), static_cast<LONG>(vpP.Height)},
                              {0, 0, static_cast<LONG>(vpF.Width), static_cast<LONG>(vpF.Height)}};
    c->RSSetViewports(2, vps);
    c->RSSetScissorRects(2, sc);
  }
  // Slice k over DCS's focus targets: the run's depth-stencil state and ref and blend state (DCS's objects), DCS's
  // focus cPerView (b7) and TerrainContext (b11) for the motion vectors. The caller restores DCS's state after.
  void Composite(ID3D11DeviceContext* c, int k, ID3D11RenderTargetView* const* dcsRtv, ID3D11DepthStencilView* dcsDsv,
                 const D3D11_VIEWPORT& vpF, ID3D11DepthStencilState* dss, UINT ref, ID3D11BlendState* bs,
                 const float blendFactor[4], UINT sampleMask, ID3D11Buffer* cb7, ID3D11Buffer* cb11) {
    c->OMSetRenderTargets(l.nRt, dcsRtv, dcsDsv);
    c->OMSetDepthStencilState(dss, ref);
    c->OMSetBlendState(bs, blendFactor, sampleMask);
    c->RSSetViewports(1, &vpF);
    c->RSSetState(rsFull);
    c->IASetInputLayout(nullptr);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vsFull, nullptr, 0);
    c->GSSetShader(nullptr, nullptr, 0), c->HSSetShader(nullptr, nullptr, 0), c->DSSetShader(nullptr, nullptr, 0);
    c->PSSetShader(psComposite, nullptr, 0);
    ID3D11ShaderResourceView* srv[10] = {};
    for (uint32_t i = 0; i < l.nRt; ++i) srv[i] = srvRt[i];
    srv[8] = srvDepth, srv[9] = srvWorld;
    c->PSSetShaderResources(0, 10, srv);
    ID3D11Buffer* k0 = cbSlice[k];
    c->PSSetConstantBuffers(0, 1, &k0);
    c->PSSetConstantBuffers(7, 1, &cb7);
    c->PSSetConstantBuffers(11, 1, &cb11);
    c->Draw(3, 0);
    ID3D11ShaderResourceView* none[10] = {};
    c->PSSetShaderResources(0, 10, none);
  }

 private:
  bool Fail(const char* what) {
    if (err.empty()) err = what;
    return false;
  }
  bool MakeHelpers(ID3D11Device* dev, pD3DCompile compile) {
    std::vector<uint8_t> b;
    if (!Compile(compile, FullScreenVs(), "vs_5_0", nullptr, b, &err) || FAILED(dev->CreateVertexShader(b.data(), b.size(), nullptr, vsFull.Put())))
      return Fail("full-screen vs");
    const D3D_SHADER_MACRO arrDepth[] = {{"SRC_ARRAY", "1"}, {"SLICE", "0"}, {"STENCIL_BIT", "0"}, {nullptr, nullptr}};
    const D3D_SHADER_MACRO arrBit[] = {{"SRC_ARRAY", "1"}, {"SLICE", "0"}, {"STENCIL_BIT", "1"}, {nullptr, nullptr}};
    const D3D_SHADER_MACRO texDepth[] = {{"SRC_ARRAY", "0"}, {"STENCIL_BIT", "0"}, {nullptr, nullptr}};
    const D3D_SHADER_MACRO texBit[] = {{"SRC_ARRAY", "0"}, {"STENCIL_BIT", "1"}, {nullptr, nullptr}};
    struct {
      const D3D_SHADER_MACRO* d;
      Ref<ID3D11PixelShader>* ps;
    } ps[] = {{arrDepth, &psDepthArr}, {arrBit, &psBitArr}, {texDepth, &psDepthTex}, {texBit, &psBitTex}};
    for (auto& p : ps)
      if (!Compile(compile, DepthCopyPs(), "ps_5_0", p.d, b, &err) || FAILED(dev->CreatePixelShader(b.data(), b.size(), nullptr, p.ps->Put())))
        return Fail("depth copy ps");
    if (!Compile(compile, CompositePs(l), "ps_5_0", nullptr, b, &err) ||
        FAILED(dev->CreatePixelShader(b.data(), b.size(), nullptr, psComposite.Put())))
      return Fail("composite ps");
    D3D11_DEPTH_STENCIL_DESC dd = {};
    dd.DepthEnable = TRUE, dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL, dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    if (FAILED(dev->CreateDepthStencilState(&dd, dssCopyDepth.Put()))) return Fail("dss");
    for (int bit = 0; bit < 8; ++bit) {
      D3D11_DEPTH_STENCIL_DESC sd = {};
      sd.DepthEnable = FALSE, sd.StencilEnable = TRUE, sd.StencilReadMask = 0, sd.StencilWriteMask = static_cast<UINT8>(1u << bit);
      sd.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
      sd.BackFace = sd.FrontFace;
      if (FAILED(dev->CreateDepthStencilState(&sd, dssBit[bit].Put()))) return Fail("dss");
      const uint32_t k[4] = {1u << bit, 0, 0, 0};
      D3D11_BUFFER_DESC bd = {16, D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
      D3D11_SUBRESOURCE_DATA sdat = {k, 0, 0};
      if (FAILED(dev->CreateBuffer(&bd, &sdat, cbK[bit].Put()))) return Fail("cb");
    }
    for (int s = 0; s < kArraySlices; ++s) {
      const uint32_t k[4] = {static_cast<uint32_t>(s), 0, 0, 0};
      D3D11_BUFFER_DESC bd = {16, D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
      D3D11_SUBRESOURCE_DATA sdat = {k, 0, 0};
      if (FAILED(dev->CreateBuffer(&bd, &sdat, cbSlice[s].Put()))) return Fail("cb");
    }
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID, rd.CullMode = D3D11_CULL_NONE, rd.DepthClipEnable = FALSE;
    if (FAILED(dev->CreateRasterizerState(&rd, rsFull.Put()))) return Fail("rs");
    D3D11_BLEND_DESC bl = {};
    for (auto& t : bl.RenderTarget) t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(dev->CreateBlendState(&bl, bsNone.Put()))) return Fail("bs");
    return true;
  }
  // Depth through SV_Depth, then the 8 stencil bits, from a source (array slice 0 or a plain texture) into `dsv`.
  void DepthPasses(ID3D11DeviceContext* c, ID3D11DepthStencilView* dsv, UINT wv, UINT hv, ID3D11ShaderResourceView* d,
                   ID3D11ShaderResourceView* s, bool srcArray) {
    const D3D11_VIEWPORT vp = {0, 0, static_cast<float>(wv), static_cast<float>(hv), 0, 1};
    c->OMSetRenderTargets(0, nullptr, dsv);
    c->OMSetBlendState(bsNone, nullptr, 0xffffffffu);
    c->RSSetViewports(1, &vp);
    c->RSSetState(rsFull);
    c->IASetInputLayout(nullptr);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vsFull, nullptr, 0);
    c->GSSetShader(nullptr, nullptr, 0), c->HSSetShader(nullptr, nullptr, 0), c->DSSetShader(nullptr, nullptr, 0);
    ID3D11ShaderResourceView* srv[2] = {d, s};
    c->PSSetShaderResources(0, 2, srv);
    c->OMSetDepthStencilState(dssCopyDepth, 0);
    c->PSSetShader(srcArray ? psDepthArr : psDepthTex, nullptr, 0);
    c->Draw(3, 0);
    c->PSSetShader(srcArray ? psBitArr : psBitTex, nullptr, 0);
    for (int bit = 0; bit < 8; ++bit) {
      ID3D11Buffer* k = cbK[bit];
      c->PSSetConstantBuffers(0, 1, &k);
      c->OMSetDepthStencilState(dssBit[bit], 0xff);
      c->Draw(3, 0);
    }
    ID3D11ShaderResourceView* none[2] = {};
    c->PSSetShaderResources(0, 2, none);
  }
};

// Single-pass stereo: on for a focus run's slice k (the RT index offset of view 1), off at the block's end.
inline bool StereoOn(const nvsps::Api& api, ID3D11DeviceContext* c, int k) {
  return api.setMode && api.setMode(c, 2, static_cast<uint32_t>(k), 1) == nvsps::kOk;
}
inline void StereoOff(const nvsps::Api& api, ID3D11DeviceContext* c) {
  if (api.setMode) api.setMode(c, 1, 0, 0);
}

// The depth-stencil and blend descriptions in the plan's terms.
inline DepthStencil ToPlan(const D3D11_DEPTH_STENCIL_DESC& d) {
  DepthStencil p;
  p.depth = d.DepthEnable != FALSE, p.depthWrite = d.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ALL;
  p.depthFunc = static_cast<int>(d.DepthFunc);
  p.stencil = d.StencilEnable != FALSE, p.readMask = d.StencilReadMask, p.writeMask = d.StencilWriteMask;
  p.front = {static_cast<int>(d.FrontFace.StencilFailOp), static_cast<int>(d.FrontFace.StencilDepthFailOp),
             static_cast<int>(d.FrontFace.StencilPassOp), static_cast<int>(d.FrontFace.StencilFunc)};
  p.back = {static_cast<int>(d.BackFace.StencilFailOp), static_cast<int>(d.BackFace.StencilDepthFailOp),
            static_cast<int>(d.BackFace.StencilPassOp), static_cast<int>(d.BackFace.StencilFunc)};
  return p;
}
inline Blend ToPlan(const D3D11_BLEND_DESC& d, UINT sampleMask) {
  Blend b;
  b.alphaToCoverage = d.AlphaToCoverageEnable != FALSE;
  for (int i = 0; i < 8; ++i) b.anyBlendOrLogic = b.anyBlendOrLogic || d.RenderTarget[d.IndependentBlendEnable ? i : 0].BlendEnable;
  b.sampleMask = sampleMask;
  return b;
}

}  // namespace pept
