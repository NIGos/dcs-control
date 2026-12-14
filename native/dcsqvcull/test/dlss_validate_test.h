// The DLSS improvements validated offline through their real entry points (no DCS, no headset):
//   1. Mask replay harness on WARP: DCS's transparent passes opened through fixation_depth.h's MaskBoundary (the
//      real arm: OMSetRenderTargets / viewport / draw entries of the context's table), DCS's draws issued through the
//      table (DhDraw / DhDrawIndexed / DhDrawInstanced / DhDrawIndexedInstanced, FD_DRAW_BODY: MaskDraw, the
//      replays, MaskReplayEnd), in the shapes DCS binds them: additive emitters (SRC_ALPHA / ONE; a glass-material lens ONE / SRC1_COLOR; a ship wake's SRC1_COLOR with alpha ONE / ZERO, not an emitter;
//      one partly behind DCS's depth), a missile flame (ONE / INV_SRC_ALPHA, 1-point patches, HS + GS), overwing vapour
//      (premultiplied, GS, point list, structured VS t0 of stride 64), a world cluster (the same shape, stride 136: not
//      replayed), a LERX vortex (plain alpha, 36-byte vertices, HS on 2-point patches, DS, GS), a model material
//      (structured VS t0, indexed), an effect of an unknown kind and a compose, then the cockpit glass (dual source) in
//      TransparentCockpitPass. Checked: every mask's texels per kind, the class and replay counters, DCS's image and
//      depth bit-identical to the same draws without the masks, DCS's OM / PS / blend / depth-stencil / sample mask /
//      blend factor / RTVs / DSV / UAVs / viewports / scissors identical after each draw (class instances: WARP refuses them) and every
//      reference count balanced, the context table d3d11's again after the pass; a blend state that cannot be created
//      latches the masks off with its log line (emitter, alpha-effect and glass paths); a part turned off drops its masks.
//   2. Lifecycle with the R130 fake NGX core: dlssv::Tick installs the CreateFeature / EvaluateFeature hooks for the
//      repair, DCS's four Quad Views features (2 periphery + 2 focus, real sizes and formats) evaluated through the
//      patched EvaluateFeature (EvalHook: Before, NGX, After) over frames; a mission change (new handles, the old idle)
//      frees the old slots on the render thread after 2 s of a test clock (drep::g_testQpc), the menu (no evaluation)
//      frees the rest on the worker; each part toggled live (EdgeRepair, LightMotion, Particles, Glass,
//      ForceAutoExposure) changes exactly its flags and resources and never reinstalls a hook nor flips g_masksCfg (no
//      fixation depth reinstall); the kill input (toggle_dlss.flag) passes evaluations through and frees the state, g_masksCfg unchanged;
//      Cheeky's DLSS 5 block present / absent / stale / 0 evaluations / NR off / quad focus turns the tone pass on / off.
//   3. The off path equals 0.7.3: DCS Control's every-Engine-option-off ini (app_ini/engine_all_off.ini, unchanged since
//      v0.7.3-preview) through LoadConfig and the worker's TickDlssParts: no NGX hook (the fake core's code untouched),
//      no repair / injection / mask resource, no 'dlss' log line (as 0.7.3's code), fixation depth not configured for
//      the masks; 0.7.3's all-on [DLSS] section (presets only) installs the CreateFeature hook as 0.7.3 did and nothing of
//      the repair.
// QV_DLSS_VALIDATE_ONLY=1: only these.
#pragma once

namespace dlssval {

using namespace dlssrig;
namespace drep = dlssv::life::drep;
namespace fd = fixdepth;

ULONG Refs(IUnknown* p) {
  if (!p) return 0;
  p->AddRef();
  return p->Release();
}
float HalfValue(uint16_t h) {
  const uint32_t e = (h >> 10) & 31u, m = h & 1023u;
  const float v = e == 0 ? std::ldexp(static_cast<float>(m), -24) : std::ldexp(1.f + static_cast<float>(m) / 1024.f, static_cast<int>(e) - 15);
  return (h & 0x8000u) ? -v : v;
}
bool Has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }
size_t Count(const std::string& s, const char* what) {
  size_t n = 0;
  for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + 1)) ++n;
  return n;
}

// ==== 1. the mask replay harness ======================================================================================
constexpr int kRw = 64, kRh = 64;

// DCS's pipeline state as the hooks may touch it, with the references the snapshot holds.
struct Snap {
  ID3D11RenderTargetView* rtv[8] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11UnorderedAccessView* uav[7] = {};
  ID3D11BlendState* bs = nullptr;
  float bf[4] = {};
  UINT sm = 0;
  ID3D11DepthStencilState* dss = nullptr;
  UINT sref = 0;
  ID3D11RasterizerState* rs = nullptr;
  D3D11_VIEWPORT vp[16] = {};
  UINT nvp = 16;
  D3D11_RECT sc[16] = {};
  UINT nsc = 16;
  ID3D11PixelShader* ps = nullptr;
  ID3D11ClassInstance* inst[8] = {};
  UINT ninst = 8;
  ID3D11VertexShader* vs = nullptr;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11HullShader* hs = nullptr;
  ID3D11DomainShader* ds = nullptr;
  ID3D11InputLayout* il = nullptr;
  D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  ID3D11Buffer* vb = nullptr;
  UINT stride = 0, off = 0;
  ID3D11Buffer* ib = nullptr;
  DXGI_FORMAT ibf = DXGI_FORMAT_UNKNOWN;
  UINT ibo = 0;
  ID3D11ShaderResourceView *vsT0 = nullptr, *psT0 = nullptr;
  ID3D11Buffer* vsCb0 = nullptr;
  void Take(ID3D11DeviceContext* c) {
    c->OMGetRenderTargets(8, rtv, &dsv);
    c->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 1, 7, uav);
    c->OMGetBlendState(&bs, bf, &sm);
    c->OMGetDepthStencilState(&dss, &sref);
    c->RSGetState(&rs);
    c->RSGetViewports(&nvp, vp);
    c->RSGetScissorRects(&nsc, sc);
    c->PSGetShader(&ps, inst, &ninst);
    c->VSGetShader(&vs, nullptr, nullptr);
    c->GSGetShader(&gs, nullptr, nullptr);
    c->HSGetShader(&hs, nullptr, nullptr);
    c->DSGetShader(&ds, nullptr, nullptr);
    c->IAGetInputLayout(&il);
    c->IAGetPrimitiveTopology(&topo);
    c->IAGetVertexBuffers(0, 1, &vb, &stride, &off);
    c->IAGetIndexBuffer(&ib, &ibf, &ibo);
    c->VSGetShaderResources(0, 1, &vsT0);
    c->PSGetShaderResources(0, 1, &psT0);
    c->VSGetConstantBuffers(0, 1, &vsCb0);
  }
  std::vector<IUnknown*> Objects() const {
    std::vector<IUnknown*> o;
    for (auto* r : rtv) o.push_back(r);
    o.push_back(dsv);
    for (auto* u : uav) o.push_back(u);
    o.push_back(bs), o.push_back(dss), o.push_back(rs), o.push_back(ps);
    for (UINT i = 0; i < 8; ++i) o.push_back(inst[i]);
    o.push_back(vs), o.push_back(gs), o.push_back(hs), o.push_back(ds), o.push_back(il), o.push_back(vb), o.push_back(ib);
    o.push_back(vsT0), o.push_back(psT0), o.push_back(vsCb0);
    return o;
  }
  void Free() {
    for (IUnknown* p : Objects())
      if (p) p->Release();
    *this = Snap{};
  }
  bool SameAs(const Snap& b) const {
    return !memcmp(rtv, b.rtv, sizeof rtv) && dsv == b.dsv && !memcmp(uav, b.uav, sizeof uav) && bs == b.bs && !memcmp(bf, b.bf, sizeof bf) &&
           sm == b.sm && dss == b.dss && sref == b.sref && rs == b.rs && nvp == b.nvp && !memcmp(vp, b.vp, sizeof vp) &&
           nsc == b.nsc && !memcmp(sc, b.sc, sizeof sc) && ps == b.ps && ninst == b.ninst && !memcmp(inst, b.inst, sizeof inst) &&
           vs == b.vs && gs == b.gs && hs == b.hs && ds == b.ds && il == b.il && topo == b.topo && vb == b.vb &&
           stride == b.stride && off == b.off && ib == b.ib && ibf == b.ibf && ibo == b.ibo && vsT0 == b.vsT0 &&
           psT0 == b.psT0 && vsCb0 == b.vsCb0;
  }
};

// A transparent pass object as PassName reads it (the name's length at +8, its characters at +0x10).
struct FakePass {
  uint64_t vt = 0;
  uint64_t n = 0;
  char name[40] = {};
  explicit FakePass(const char* s) {
    n = strlen(s);
    memcpy(name, s, n);
  }
};

// The scene's shaders.
const char kQuadVs[] =
    "cbuffer R : register(b0) { float4 rect; float4 zz; };\n"
    "float4 main(uint id : SV_VertexID) : SV_Position {\n"
    "  const float2 c[6] = {float2(0,0), float2(1,0), float2(0,1), float2(1,0), float2(1,1), float2(0,1)};\n"
    "  float2 p = lerp(rect.xy, rect.zw, c[id % 6]) / 64.0;\n"
    "  return float4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, zz.x, 1.0); }\n";
// A model's VS: its vertices from sbPositions at t0 (xy in render px, z).
const char kModelVs[] =
    "StructuredBuffer<float4> sbPositions : register(t0);\n"
    "float4 main(uint id : SV_VertexID) : SV_Position { float4 q = sbPositions[id];\n"
    "  return float4(q.x / 32.0 - 1.0, 1.0 - q.y / 32.0, q.z, 1.0); }\n";
// ParticleSystem2's cluster VS: SV_VertexID only, its particle from sbParticles at t0 (64 or 136 bytes).
const char kCluster64Vs[] =
    "struct P { float4 rect; float4 zz; float4 a; float4 b; };\n"
    "StructuredBuffer<P> sbParticles : register(t0);\n"
    "struct V { float4 rect : RECT; float z : DEPTH; };\n"
    "V main(uint id : SV_VertexID) { V o; o.rect = sbParticles[id].rect; o.z = sbParticles[id].zz.x; return o; }\n";
const char kCluster136Vs[] =
    "struct P { float4 rect; float4 zz; float4 pad[6]; float2 pad2; };\n"
    "StructuredBuffer<P> sbParticles : register(t0);\n"
    "struct V { float4 rect : RECT; float z : DEPTH; };\n"
    "V main(uint id : SV_VertexID) { V o; o.rect = sbParticles[id].rect; o.z = sbParticles[id].zz.x; return o; }\n";
// LERXVortex.fx's vertex: POSITION0 float4 + TEXCOORD0 float4 + TEXCOORD1 float (36 bytes).
const char kLerxVs[] =
    "struct V { float4 rect : RECT; float z : DEPTH; };\n"
    "V main(float4 p : POSITION0, float4 t : TEXCOORD0, float t1 : TEXCOORD1) { V o; o.rect = p; o.z = t.x + t1 * 0.0; return o; }\n";
// missileFlame.fx's VS: SV_VertexID only (its data from a constant buffer).
const char kFlameVs[] =
    "cbuffer R : register(b0) { float4 rect; float4 zz; };\n"
    "struct V { float4 rect : RECT; float z : DEPTH; };\n"
    "V main(uint id : SV_VertexID) { V o; o.rect = rect; o.z = zz.x; return o; }\n";
const char kHs2[] =
    "struct V { float4 rect : RECT; float z : DEPTH; };\n"
    "struct HC { float e[2] : SV_TessFactor; };\n"
    "HC Const(InputPatch<V, 2> ip) { HC o; o.e[0] = 1.0; o.e[1] = 1.0; return o; }\n"
    "[domain(\"isoline\")] [partitioning(\"integer\")] [outputtopology(\"line\")] [outputcontrolpoints(2)]\n"
    "[patchconstantfunc(\"Const\")] V main(InputPatch<V, 2> ip, uint i : SV_OutputControlPointID) { return ip[i]; }\n";
const char kDs2[] =
    "struct V { float4 rect : RECT; float z : DEPTH; };\n"
    "struct HC { float e[2] : SV_TessFactor; };\n"
    "[domain(\"isoline\")] V main(HC c, float2 uv : SV_DomainLocation, const OutputPatch<V, 2> op) { return op[0]; }\n";
const char kHs1[] =
    "struct V { float4 rect : RECT; float z : DEPTH; };\n"
    "struct HC { float e[2] : SV_TessFactor; };\n"
    "HC Const(InputPatch<V, 1> ip) { HC o; o.e[0] = 1.0; o.e[1] = 1.0; return o; }\n"
    "[domain(\"isoline\")] [partitioning(\"integer\")] [outputtopology(\"line\")] [outputcontrolpoints(1)]\n"
    "[patchconstantfunc(\"Const\")] V main(InputPatch<V, 1> ip, uint i : SV_OutputControlPointID) { return ip[i]; }\n";
const char kDs1[] =
    "struct V { float4 rect : RECT; float z : DEPTH; };\n"
    "struct HC { float e[2] : SV_TessFactor; };\n"
    "[domain(\"isoline\")] V main(HC c, float2 uv : SV_DomainLocation, const OutputPatch<V, 1> op) { return op[0]; }\n";
#define DLSSVAL_GS_BODY                                                                                         \
  "struct G { float4 pos : SV_Position; };\n"                                                                   \
  "float4 P(float x, float y, float z) { return float4(x / 32.0 - 1.0, 1.0 - y / 32.0, z, 1.0); }\n"
const char kGsPoint[] =
    "struct V { float4 rect : RECT; float z : DEPTH; };\n" DLSSVAL_GS_BODY
    "[maxvertexcount(4)] void main(point V v[1], inout TriangleStream<G> s) { G g; float4 r = v[0].rect; float z = v[0].z;\n"
    "  g.pos = P(r.x, r.y, z); s.Append(g); g.pos = P(r.z, r.y, z); s.Append(g);\n"
    "  g.pos = P(r.x, r.w, z); s.Append(g); g.pos = P(r.z, r.w, z); s.Append(g); }\n";
const char kGsLine[] =
    "struct V { float4 rect : RECT; float z : DEPTH; };\n" DLSSVAL_GS_BODY
    "[maxvertexcount(4)] void main(line V v[2], inout TriangleStream<G> s) { G g; float4 r = v[0].rect; float z = v[0].z;\n"
    "  g.pos = P(r.x, r.y, z); s.Append(g); g.pos = P(r.z, r.y, z); s.Append(g);\n"
    "  g.pos = P(r.x, r.w, z); s.Append(g); g.pos = P(r.z, r.w, z); s.Append(g); }\n";
#undef DLSSVAL_GS_BODY
// An emitter's PS. (WARP refuses PSSetShader with a class instance: the shader is not bound, checked on WARP; so the
// replay's restore of DCS's class instances cannot be driven here. The snapshot still compares the instance arrays.)
const char kGlowPs[] = "float4 main(float4 p : SV_Position) : SV_Target { return float4(1.0, 0.8, 0.5, 1.0); }\n";
const char kFlamePs[] = "float4 main(float4 p : SV_Position) : SV_Target { return float4(1.0, 0.5, 0.2, 0.8); }\n";
const char kVapourPs[] = "float4 main(float4 p : SV_Position) : SV_Target { return float4(0.5, 0.5, 0.5, 0.3); }\n";
const char kAlphaPs[] = "float4 main(float4 p : SV_Position) : SV_Target { return float4(0.4, 0.4, 0.4, 0.6); }\n";
const char kOpaquePs[] = "float4 main(float4 p : SV_Position) : SV_Target { return float4(0.2, 0.3, 0.4, 1.0); }\n";
// glass_material.fx's dual-source output: the colour and the transmittance (0.5).
const char kDualPs[] =
    "struct O { float4 c : SV_Target0; float4 t : SV_Target1; };\n"
    "O main(float4 p : SV_Position) { O o; o.c = float4(0.1, 0.1, 0.1, 0.5); o.t = float4(0.5, 0.5, 0.5, 0.5); return o; }\n";

struct Draw {
  const char* name = "";
  ID3D11VertexShader* vs = nullptr;
  ID3D11HullShader* hs = nullptr;
  ID3D11DomainShader* ds = nullptr;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11ClassInstance* inst = nullptr;
  ID3D11InputLayout* il = nullptr;
  ID3D11Buffer* vb = nullptr;
  UINT stride = 0;
  ID3D11Buffer* ib = nullptr;
  D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
  ID3D11ShaderResourceView* t0 = nullptr;
  ID3D11Buffer* cb = nullptr;
  ID3D11BlendState* bs = nullptr;
  int call = 0;  // 0 Draw, 1 DrawIndexed, 2 DrawInstanced, 3 DrawIndexedInstanced
  UINT count = 6;
  bool uav = false;  // DCS binds a UAV beside its targets for this draw
};

struct Scene {
  std::vector<IUnknown*> own;  // every object made here (released at the end)
  ID3D11Texture2D *rt = nullptr, *dsTex = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11UnorderedAccessView* uav = nullptr;
  ID3D11DepthStencilState *dssT = nullptr, *dssOpaque = nullptr;
  ID3D11RasterizerState* rs = nullptr;
  ID3D11BlendState *bsAdd = nullptr, *bsLens = nullptr, *bsWake = nullptr, *bsPremult = nullptr, *bsAlpha = nullptr, *bsOver = nullptr;
  ID3D11VertexShader *quadVs = nullptr, *modelVs = nullptr, *c64Vs = nullptr, *c136Vs = nullptr, *lerxVs = nullptr, *flameVs = nullptr;
  ID3D11HullShader *hs1 = nullptr, *hs2 = nullptr;
  ID3D11DomainShader *ds1 = nullptr, *ds2 = nullptr;
  ID3D11GeometryShader *gsPoint = nullptr, *gsLine = nullptr;
  ID3D11PixelShader *glowPs = nullptr, *flamePs = nullptr, *vapourPs = nullptr, *alphaPs = nullptr, *opaquePs = nullptr, *dualPs = nullptr;
  ID3D11InputLayout* lerxIl = nullptr;
  ID3D11Buffer *lerxVb = nullptr, *ib = nullptr;
  ID3D11ShaderResourceView *sb64 = nullptr, *sb136 = nullptr, *sbModel = nullptr;
  std::vector<Draw> transparent, cockpit;
  Draw opaque;
  bool ok = true;
  template <class T>
  T* Keep(T* p) {
    if (!p) ok = false;
    else own.push_back(p);
    return p;
  }
  ID3DBlob* Blob(const char* src, const char* target) {
    ID3DBlob* b = nullptr;
    if (!Compile(src, strlen(src), target, &b)) {
      printf("    (shader %s did not compile)\n", target);
      ok = false;
    }
    return b;
  }
  template <class T, class F>
  T* Shader(const char* src, const char* target, F make) {
    ID3DBlob* b = Blob(src, target);
    T* s = nullptr;
    if (b && FAILED(make(b, &s))) s = nullptr;
    Rel(b);
    return Keep(s);
  }
  ID3D11Buffer* Cb(float x0, float y0, float x1, float y1, float z) {
    const float d[8] = {x0, y0, x1, y1, z, 0.f, 0.f, 0.f};
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 32, bd.Usage = D3D11_USAGE_IMMUTABLE, bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA sd{d, 0, 0};
    ID3D11Buffer* b = nullptr;
    g_rig.dev->CreateBuffer(&bd, &sd, &b);
    return Keep(b);
  }
  ID3D11ShaderResourceView* Structured(const void* data, UINT stride, UINT n) {
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = stride * n, bd.Usage = D3D11_USAGE_IMMUTABLE, bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, bd.StructureByteStride = stride;
    D3D11_SUBRESOURCE_DATA sd{data, 0, 0};
    ID3D11Buffer* b = nullptr;
    ID3D11ShaderResourceView* v = nullptr;
    if (SUCCEEDED(g_rig.dev->CreateBuffer(&bd, &sd, &b))) g_rig.dev->CreateShaderResourceView(b, nullptr, &v);
    Rel(b);
    return Keep(v);
  }
  ID3D11BlendState* Blend(D3D11_BLEND src, D3D11_BLEND dst, D3D11_BLEND srcA, D3D11_BLEND dstA) {
    D3D11_BLEND_DESC d{};
    D3D11_RENDER_TARGET_BLEND_DESC& t = d.RenderTarget[0];
    t.BlendEnable = TRUE, t.SrcBlend = src, t.DestBlend = dst, t.BlendOp = D3D11_BLEND_OP_ADD;
    t.SrcBlendAlpha = srcA, t.DestBlendAlpha = dstA, t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ID3D11BlendState* b = nullptr;
    g_rig.dev->CreateBlendState(&d, &b);
    return Keep(b);
  }
  bool Make() {
    ID3D11Device* dev = g_rig.dev;
    rt = Keep(MakeTex(DXGI_FORMAT_R16G16B16A16_FLOAT, kRw, kRh, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, nullptr, 0));
    dsTex = Keep(MakeTex(DXGI_FORMAT_R32G8X24_TYPELESS, kRw, kRh, D3D11_BIND_DEPTH_STENCIL, nullptr, 0));
    if (!ok) return false;
    dev->CreateRenderTargetView(rt, nullptr, &rtv), Keep(rtv);
    D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
    dd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT, dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    dev->CreateDepthStencilView(dsTex, &dd, &dsv), Keep(dsv);
    {
      D3D11_BUFFER_DESC bd{};
      bd.ByteWidth = 64, bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
      ID3D11Buffer* b = nullptr;
      D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
      ud.Format = DXGI_FORMAT_R32_UINT, ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, ud.Buffer.NumElements = 16;
      if (SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &b))) dev->CreateUnorderedAccessView(b, &ud, &uav);
      Rel(b);
      Keep(uav);
    }
    // DCS's transparent passes: depth tested (reversed Z: GREATER_EQUAL), never written; a stencil test with a ref.
    D3D11_DEPTH_STENCIL_DESC dsd{};
    dsd.DepthEnable = TRUE, dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO, dsd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    dsd.StencilEnable = TRUE, dsd.StencilReadMask = dsd.StencilWriteMask = 0xFF;
    dsd.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_COMPARISON_ALWAYS};
    dsd.BackFace = dsd.FrontFace;
    dev->CreateDepthStencilState(&dsd, &dssT), Keep(dssT);
    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL, dsd.StencilEnable = FALSE;
    dev->CreateDepthStencilState(&dsd, &dssOpaque), Keep(dssOpaque);
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID, rd.CullMode = D3D11_CULL_NONE, rd.DepthClipEnable = TRUE, rd.ScissorEnable = TRUE;
    dev->CreateRasterizerState(&rd, &rs), Keep(rs);
    bsAdd = Blend(D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_ONE);
    bsLens = Blend(D3D11_BLEND_ONE, D3D11_BLEND_SRC1_COLOR, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA);  // glass_material.fx
    bsWake = Blend(D3D11_BLEND_ONE, D3D11_BLEND_SRC1_COLOR, D3D11_BLEND_ONE, D3D11_BLEND_ZERO);          // shipTrail.fx
    bsPremult = Blend(D3D11_BLEND_ONE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_ZERO, D3D11_BLEND_SRC_ALPHA);  // ParticleSystem2
    bsAlpha = Blend(D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA);
    bsOver = Blend(D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA);  // missileFlame.fx
    auto vsMake = [&](const char* s) {
      return Shader<ID3D11VertexShader>(s, "vs_5_0", [&](ID3DBlob* b, ID3D11VertexShader** o) {
        return dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, o);
      });
    };
    auto psMake = [&](const char* s, ID3D11ClassLinkage* l) {
      return Shader<ID3D11PixelShader>(s, "ps_5_0", [&](ID3DBlob* b, ID3D11PixelShader** o) {
        return dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), l, o);
      });
    };
    quadVs = vsMake(kQuadVs), modelVs = vsMake(kModelVs), c64Vs = vsMake(kCluster64Vs), c136Vs = vsMake(kCluster136Vs);
    flameVs = vsMake(kFlameVs);
    {
      ID3DBlob* b = Blob(kLerxVs, "vs_5_0");
      if (b) {
        dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &lerxVs);
        const D3D11_INPUT_ELEMENT_DESC el[3] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                                {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                                {"TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0}};
        dev->CreateInputLayout(el, 3, b->GetBufferPointer(), b->GetBufferSize(), &lerxIl);
      }
      Rel(b);
      Keep(lerxVs), Keep(lerxIl);
    }
    hs1 = Shader<ID3D11HullShader>(kHs1, "hs_5_0", [&](ID3DBlob* b, ID3D11HullShader** o) {
      return dev->CreateHullShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, o);
    });
    hs2 = Shader<ID3D11HullShader>(kHs2, "hs_5_0", [&](ID3DBlob* b, ID3D11HullShader** o) {
      return dev->CreateHullShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, o);
    });
    ds1 = Shader<ID3D11DomainShader>(kDs1, "ds_5_0", [&](ID3DBlob* b, ID3D11DomainShader** o) {
      return dev->CreateDomainShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, o);
    });
    ds2 = Shader<ID3D11DomainShader>(kDs2, "ds_5_0", [&](ID3DBlob* b, ID3D11DomainShader** o) {
      return dev->CreateDomainShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, o);
    });
    gsPoint = Shader<ID3D11GeometryShader>(kGsPoint, "gs_5_0", [&](ID3DBlob* b, ID3D11GeometryShader** o) {
      return dev->CreateGeometryShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, o);
    });
    gsLine = Shader<ID3D11GeometryShader>(kGsLine, "gs_5_0", [&](ID3DBlob* b, ID3D11GeometryShader** o) {
      return dev->CreateGeometryShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, o);
    });
    glowPs = psMake(kGlowPs, nullptr);
    flamePs = psMake(kFlamePs, nullptr), vapourPs = psMake(kVapourPs, nullptr), alphaPs = psMake(kAlphaPs, nullptr);
    opaquePs = psMake(kOpaquePs, nullptr), dualPs = psMake(kDualPs, nullptr);
    {  // the LERX's two control points (both carry the vortex's rect and depth), 36 bytes each
      const float v[18] = {24.f, 16.f, 32.f, 24.f, 0.22f, 0.f, 0.f, 0.f, 0.f, 24.f, 16.f, 32.f, 24.f, 0.22f, 0.f, 0.f, 0.f, 0.f};
      D3D11_BUFFER_DESC bd{};
      bd.ByteWidth = sizeof v, bd.Usage = D3D11_USAGE_IMMUTABLE, bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
      D3D11_SUBRESOURCE_DATA sd{v, 0, 0};
      dev->CreateBuffer(&bd, &sd, &lerxVb), Keep(lerxVb);
      const uint16_t idx[6] = {0, 1, 2, 3, 4, 5};
      bd.ByteWidth = sizeof idx, bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
      sd.pSysMem = idx;
      dev->CreateBuffer(&bd, &sd, &ib), Keep(ib);
    }
    {  // overwing vapour's ClusterStruct (64 bytes) and a world cluster's ClusterParticleStruct (136 bytes)
      float p64[16] = {4.f, 16.f, 12.f, 24.f, 0.2f};
      sb64 = Structured(p64, 64, 1);
      float p136[34] = {14.f, 16.f, 22.f, 24.f, 0.2f};
      sb136 = Structured(p136, 136, 1);
      // a model's six vertices (two triangles), sbPositions: x, y in render px, z
      const float m[24] = {4.f, 28.f, 0.15f, 1.f, 12.f, 28.f, 0.15f, 1.f, 4.f, 36.f, 0.15f, 1.f,
                           12.f, 28.f, 0.15f, 1.f, 12.f, 36.f, 0.15f, 1.f, 4.f, 36.f, 0.15f, 1.f};
      sbModel = Structured(m, 16, 6);
    }
    if (!ok) return false;
    auto quad = [&](const char* n, ID3D11PixelShader* ps, ID3D11BlendState* bs, float x0, float y0, float x1, float y1, float z,
                    int call, UINT count) {
      Draw d;
      d.name = n, d.vs = quadVs, d.ps = ps, d.bs = bs, d.cb = Cb(x0, y0, x1, y1, z), d.call = call, d.count = count;
      d.ib = call == 1 || call == 3 ? ib : nullptr;
      return d;
    };
    opaque = quad("opaque block", opaquePs, nullptr, 40.f, 0.f, 56.f, 64.f, 0.5f, 0, 6);
    // TransparentPass, in DCS's shapes. Emitters first: additive (DrawInstanced), the same
    // partly behind the opaque block (DrawIndexedInstanced), a lens (DrawIndexed, a UAV bound beside DCS's targets), a
    // ship wake (Draw: not an emitter).
    Draw e1 = quad("additive emitter", glowPs, bsAdd, 4.f, 4.f, 12.f, 12.f, 0.3f, 2, 6);
    Draw e2 = quad("additive emitter behind DCS's depth", glowPs, bsAdd, 36.f, 4.f, 48.f, 12.f, 0.3f, 3, 6);
    Draw lens = quad("glass-material lens (SRC1)", dualPs, bsLens, 14.f, 4.f, 22.f, 12.f, 0.35f, 1, 6);
    lens.uav = true;
    Draw wake = quad("ship wake (SRC1, alpha ONE / ZERO)", dualPs, bsWake, 24.f, 4.f, 32.f, 12.f, 0.3f, 0, 6);
    Draw overwing;
    overwing.name = "overwing vapour (GS, points, t0 stride 64)", overwing.vs = c64Vs, overwing.gs = gsPoint, overwing.ps = vapourPs;
    overwing.bs = bsPremult, overwing.topo = D3D11_PRIMITIVE_TOPOLOGY_POINTLIST, overwing.t0 = sb64, overwing.call = 0, overwing.count = 1;
    Draw cluster = overwing;
    cluster.name = "world cluster (GS, points, t0 stride 136)", cluster.vs = c136Vs, cluster.t0 = sb136, cluster.call = 2;
    Draw lerx;
    lerx.name = "LERX vortex (HS 2-point patches, DS, GS, 36-byte vertices)", lerx.vs = lerxVs, lerx.hs = hs2, lerx.ds = ds2;
    lerx.gs = gsLine, lerx.ps = alphaPs, lerx.il = lerxIl, lerx.vb = lerxVb, lerx.stride = 36, lerx.bs = bsAlpha;
    lerx.topo = D3D11_PRIMITIVE_TOPOLOGY_2_CONTROL_POINT_PATCHLIST, lerx.call = 0, lerx.count = 2;
    Draw flame;
    flame.name = "missile flame (ONE / INV_SRC_ALPHA, HS 1-point patches, GS)", flame.vs = flameVs, flame.hs = hs1, flame.ds = ds1;
    flame.gs = gsLine, flame.ps = flamePs, flame.bs = bsOver, flame.cb = Cb(34.f, 16.f, 40.f, 24.f, 0.25f);
    flame.topo = D3D11_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST, flame.call = 0, flame.count = 1;
    Draw model;
    model.name = "model material (structured t0, indexed)", model.vs = modelVs, model.ps = alphaPs, model.bs = bsAlpha;
    model.t0 = sbModel, model.ib = ib, model.call = 1, model.count = 6;
    Draw unknown = quad("effect of an unknown kind (premultiplied, no GS)", vapourPs, bsPremult, 14.f, 28.f, 22.f, 36.f, 0.12f, 0, 6);
    Draw compose = quad("compose (3 vertices, no GS / HS)", vapourPs, bsPremult, 24.f, 28.f, 32.f, 36.f, 0.12f, 0, 3);
    transparent = {e1, e2, lens, wake, overwing, cluster, lerx, flame, model, unknown, compose};
    cockpit = {quad("cockpit glass (dual source)", dualPs, bsLens, 4.f, 44.f, 20.f, 60.f, 0.9f, 0, 6)};
    return ok;
  }
  void Free() {
    for (IUnknown* p : own) p->Release();
    own.clear();
  }
};

constexpr float kBf[4] = {0.1f, 0.2f, 0.3f, 0.4f};
constexpr UINT kSm = 0xFFFFFFF1u;  // a sample mask that is not the default (bit 0 set: the single sample draws)
constexpr UINT kStencilRef = 0x5A;

// DCS binds its targets only when they change (the flights: none between the replays of a pass); else with every draw.
bool g_quietOm = false;
bool g_psAtSite = false;  // DCS's pixel shader bound at a call site of the split filter (while it is live)
bool OmIs(ID3D11DeviceContext* c, const Scene& s, const Draw& d) {
  ID3D11RenderTargetView* r = nullptr;
  ID3D11DepthStencilView* z = nullptr;
  ID3D11UnorderedAccessView* u = nullptr;
  c->OMGetRenderTargetsAndUnorderedAccessViews(1, &r, &z, 1, 1, &u);
  const bool same = r == s.rtv && z == s.dsv && u == (d.uav ? s.uav : nullptr);
  if (r) r->Release();
  if (z) z->Release();
  if (u) u->Release();
  return same;
}
void Bind(ID3D11DeviceContext* c, const Scene& s, const Draw& d) {
  c->VSSetShader(d.vs, nullptr, 0);
  c->HSSetShader(d.hs, nullptr, 0);
  c->DSSetShader(d.ds, nullptr, 0);
  c->GSSetShader(d.gs, nullptr, 0);
  if (g_psAtSite && !d.inst) sfilt::F_PSSetShader(reinterpret_cast<sfilt::Ctx*>(c), d.ps, nullptr, 0);
  else c->PSSetShader(d.ps, d.inst ? &d.inst : nullptr, d.inst ? 1 : 0);
  c->IASetInputLayout(d.il);
  const UINT off = 0;
  c->IASetVertexBuffers(0, 1, &d.vb, &d.stride, &off);
  c->IASetIndexBuffer(d.ib, DXGI_FORMAT_R16_UINT, 0);
  c->IASetPrimitiveTopology(d.topo);
  c->VSSetShaderResources(0, 1, &d.t0);
  c->VSSetConstantBuffers(0, 1, &d.cb);
  c->OMSetBlendState(d.bs, kBf, kSm);
  c->OMSetDepthStencilState(s.dssT, kStencilRef);
  if (g_quietOm && OmIs(c, s, d)) return;
  if (d.uav) c->OMSetRenderTargetsAndUnorderedAccessViews(1, &s.rtv, s.dsv, 1, 1, &s.uav, nullptr);
  else c->OMSetRenderTargets(1, &s.rtv, s.dsv);
}
// DCS's draw, through the context's table (our draw hooks while the pass is armed).
void Issue(ID3D11DeviceContext* c, const Draw& d) {
  switch (d.call) {
    case 1: c->DrawIndexed(d.count, 0, 0); break;
    case 2: c->DrawInstanced(d.count, 1, 0, 0); break;
    case 3: c->DrawIndexedInstanced(d.count, 1, 0, 0, 0); break;
    default: c->Draw(d.count, 0); break;
  }
}

struct DrawCheck {
  bool stateSame = true, refsBalanced = true, rtvHoldOk = true;
  std::string bad;
};
// One draw as DCS issues it, its state and references compared before and after.
void DrawChecked(ID3D11DeviceContext* c, const Scene& s, const Draw& d, DrawCheck* ck, int* rtvHold) {
  Bind(c, s, d);
  Snap a;
  a.Take(c);
  const std::vector<IUnknown*> objs = a.Objects();
  std::vector<ULONG> ra;
  for (IUnknown* p : objs) ra.push_back(Refs(p));
  // [DLSS] ReplayLean 1: one reference more while the pass keeps the targets for its next replay.
  auto keptRef = [](IUnknown* p) {
    long n = fd::g_mkKeep.dsv && p == static_cast<IUnknown*>(fd::g_mkKeep.dsv) ? 1 : 0;
    for (auto* r : fd::g_mkKeep.rtv) n += r && p == static_cast<IUnknown*>(r) ? 1 : 0;
    return n;
  };
  std::vector<long> ka;
  for (IUnknown* p : objs) ka.push_back(keptRef(p));
  // R2: MaskDraw's classification cache takes one reference of a blend state / VS t0 view it caches (given back with
  // the masks, MaskRelease): +1 once for an object cached by this draw, 0 otherwise.
  ::dmask::RtBlend rbProbe;
  fd::T0Shape t0Probe;
  const bool bsWas = a.bs && fd::g_clsBlend.Find(a.bs, &rbProbe), t0Was = a.vsT0 && fd::g_clsT0.Find(a.vsT0, &t0Probe);
  bool psProbe = false;  // [DLSS] ReplayPsReuse: the same for a pixel shader a replay's getter returned
  const bool psWas = a.ps && fd::g_clsPs.Find(a.ps, &psProbe);
  Issue(c, d);
  const bool psNew = a.ps && !psWas && fd::g_clsPs.Find(a.ps, &psProbe);
  const bool bsNew = a.bs && !bsWas && fd::g_clsBlend.Find(a.bs, &rbProbe);
  const bool t0New = a.vsT0 && !t0Was && fd::g_clsT0.Find(a.vsT0, &t0Probe);
  std::vector<ULONG> rb;  // while only snapshot a holds its references, as for ra
  for (IUnknown* p : objs) rb.push_back(Refs(p));
  Snap b;
  b.Take(c);
  if (!a.SameAs(b)) {
    ck->stateSame = false, ck->bad += std::string(" [state: ") + d.name + "]";
    printf("    state after %s: rtv %p/%p dsv %p/%p uav %p/%p bs %p/%p sm %x/%x dss %p/%p ref %u/%u ps %p/%p vp %u/%u\n", d.name, (void*)a.rtv[0], (void*)b.rtv[0], (void*)a.dsv, (void*)b.dsv, (void*)a.uav[0], (void*)b.uav[0], (void*)a.bs, (void*)b.bs, a.sm, b.sm, (void*)a.dss, (void*)b.dss, a.sref, b.sref, (void*)a.ps, (void*)b.ps, a.nvp, b.nvp);
  }
  for (size_t i = 0; i < objs.size(); ++i) {
    if (!objs[i]) continue;
    const long dr = static_cast<long>(rb[i]) - static_cast<long>(ra[i]) - (keptRef(objs[i]) - ka[i]);
    if (objs[i] == static_cast<IUnknown*>(s.rtv) && i == 0) {
      // The pass holds DCS's RTV 0 from its first replay to its end (MaskTarget): +1 once, never more.
      *rtvHold += dr;
      if (dr < 0 || *rtvHold > 1) ck->rtvHoldOk = false, ck->bad += std::string(" [rtv hold: ") + d.name + "]";
      continue;
    }
    const long want = (bsNew && objs[i] == static_cast<IUnknown*>(a.bs)) || (t0New && objs[i] == static_cast<IUnknown*>(a.vsT0)) ||
                              (psNew && objs[i] == static_cast<IUnknown*>(a.ps)) ? 1 : 0;
    if (dr != want) ck->refsBalanced = false, ck->bad += std::string(" [refs: ") + d.name + "]";
  }
  a.Free(), b.Free();
}

// Fixation depth's render-thread state, as a transparent pass of HMD view 0 sees it, kept and put back.
struct FdSaved {
  ID3D11Device* dev = fd::g_s.dev;
  ID3D11DeviceContext* ctx = fd::g_s.ctx;
  uint64_t frame = fd::g_s.frame;
  int hmdOrd = fd::g_s.hmdOrd;
  bool lmOn = dmask::g_masksOn.load(), emOn = dmask::g_emOn.load(), fxOn = dmask::g_fxOn.load(), instr = dmask::g_instr.load();
  int pm = dmask::g_pmThr.load(), gl = dmask::g_glThr.load();
  bool broken = fd::g_mkBroken;
  int failLogs = fd::g_mkFailLogs;
  ~FdSaved() {
    fd::MaskRelease();
    fd::MaskTargetDrop();
    fd::MaskKeepDisarm();
    fd::g_mkCockpit = false, fd::g_mkDecal = false, fd::g_mkView = -1, fd::g_mkPass = false;
    fd::g_s.dev = dev, fd::g_s.ctx = ctx, fd::g_s.frame = frame, fd::g_s.hmdOrd = hmdOrd;
    dmask::g_masksOn = lmOn, dmask::g_emOn = emOn, dmask::g_fxOn = fxOn, dmask::g_instr = instr;
    dmask::g_pmThr = pm, dmask::g_glThr = gl;
    fd::g_mkBroken = broken, fd::g_mkFailLogs = failLogs;
    for (dmask::ViewMasks& lm : dmask::g_viewMasks) lm = dmask::ViewMasks{};
  }
};

// The pass boundaries as OnBoundaryInner calls them for an "other" pass.
void Boundary(FakePass& p, bool begin) { fd::MaskBoundary(&p, begin, plod::kOther); }

// A blend state that cannot be created: ID3D11Device::CreateBlendState (vtable slot 20) answers E_OUTOFMEMORY.
int g_bsFails = 0;
HRESULT STDMETHODCALLTYPE FailBlendState(ID3D11Device*, const D3D11_BLEND_DESC*, ID3D11BlendState** o) {
  if (o) *o = nullptr;
  ++g_bsFails;
  return E_OUTOFMEMORY;
}
struct BlendFailPatch {
  void** slot = nullptr;
  void* orig = nullptr;
  static void Write(void** at, void* v) {
    DWORD old = 0;
    VirtualProtect(at, sizeof(void*), PAGE_EXECUTE_READWRITE, &old);
    *at = v;
    VirtualProtect(at, sizeof(void*), old, &old);
  }
  void On(ID3D11Device* d) {
    slot = &(*reinterpret_cast<void***>(d))[20];
    orig = *slot;
    Write(slot, reinterpret_cast<void*>(&FailBlendState));
  }
  void Off() {
    if (slot) Write(slot, orig);
    slot = nullptr;
  }
};

void ReplayHarness() {
  printf("-- DLSS masks: replay harness through the real draw hooks (fixation_depth.h, WARP) --\n");
  if (!OpenWarp()) {
    QvSkip("DLSS replay harness: no WARP device\n");
    return;
  }
  if (!drep::Compile()) {
    Check(false, "DLSS replay harness: the repair's shaders (and the masks' pixel shaders) compile");
    CloseWarp();
    return;
  }
  if (fd::g_armTable || fd::g_mkPass || fd::g_drawArmed || fd::ForeignTableHooks()) {
    Check(false, "DLSS replay harness: no in-pass arm held when it starts (another test left one)");
    CloseWarp();
    return;
  }
  ID3D11Device* dev = g_rig.dev;
  ID3D11DeviceContext* c = g_rig.c;
  Scene sc;
  if (!sc.Make()) {
    Check(false, "DLSS replay harness: the scene's shaders, states and buffers (WARP)");
    sc.Free();
    CloseWarp();
    return;
  }
  {
    FdSaved saved;
    void** vt = *reinterpret_cast<void***>(c);
    const int drawSlots[4] = {DcsQv_ContextSlot("Draw"), DcsQv_ContextSlot("DrawIndexed"), DcsQv_ContextSlot("DrawInstanced"),
                              DcsQv_ContextSlot("DrawIndexedInstanced")};
    const int omSlot = DcsQv_ContextSlot("OMSetRenderTargets");
    fd::g_s.dev = dev, fd::g_s.ctx = c, fd::g_s.hmdOrd = 0;
    fd::g_mkBroken = false, fd::g_mkFailLogs = 0;
    fd::MaskRelease();
    dmask::g_emOn = true, dmask::g_fxOn = true, dmask::g_pmThr = 25, dmask::g_glThr = 10, dmask::g_instr = true;
    FakePass tp("TransparentPass"), cp("TransparentCockpitPass");
    const D3D11_VIEWPORT vp{0.f, 0.f, static_cast<float>(kRw), static_cast<float>(kRh), 0.f, 1.f};
    const D3D11_RECT scis{0, 0, kRw, kRh};
    // One frame of DCS's: the opaque block (depth 0.5, written), then the transparent pass and the cockpit pass.
    auto frame = [&](uint64_t f, bool masks, DrawCheck* ck, bool* armed) {
      fd::g_s.frame = f;
      dmask::g_masksOn = masks;
      const float clear[4] = {0.05f, 0.1f, 0.15f, 1.f};
      c->ClearRenderTargetView(sc.rtv, clear);
      c->ClearDepthStencilView(sc.dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.f, 0);
      c->RSSetViewports(1, &vp);
      c->RSSetScissorRects(1, &scis);
      c->RSSetState(sc.rs);
      Bind(c, sc, sc.opaque);
      c->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
      c->OMSetDepthStencilState(sc.dssOpaque, 0);
      c->Draw(6, 0);
      int hold = 0;
      Boundary(tp, true);
      *armed = fd::g_mkPass && fd::g_drawArmed && vt[drawSlots[0]] == fd::DrawHookOf(0);
      for (const Draw& d : sc.transparent) DrawChecked(c, sc, d, ck, &hold);
      Boundary(tp, false);
      hold = 0;
      Boundary(cp, true);
      for (const Draw& d : sc.cockpit) DrawChecked(c, sc, d, ck, &hold);
      Boundary(cp, false);
      c->OMSetRenderTargets(0, nullptr, nullptr);
    };
    // 1. The reference: the same frame with the masks off (no arm, DCS's draws straight to d3d11).
    std::vector<IUnknown*> objs = sc.own;
    DrawCheck ref;
    bool armedOff = true;
    frame(1001, false, &ref, &armedOff);
    std::vector<uint16_t> imgOff = ReadTex<uint16_t>(sc.rt, kRw, kRh, 4);
    std::vector<uint32_t> depthOff = ReadTex<uint32_t>(sc.dsTex, kRw, kRh, 2);
    std::vector<ULONG> refsOff;
    for (IUnknown* p : objs) refsOff.push_back(Refs(p));
    // 2. The masks on.
    const uint64_t lm0 = dmask::g_lmDraws.load(), pm0 = dmask::g_pmDraws.load(), pmd0 = dmask::g_pmDepthDraws.load(),
                   gm0 = dmask::g_gmDraws.load();
    const uint64_t cls0[3] = {dmask::g_pmClass[0].load(), dmask::g_pmClass[1].load(), dmask::g_pmClass[2].load()};
    uint64_t rc0[3][3];
    for (int k = 0; k < 3; ++k) rc0[k][0] = dmask::g_rc[k].passes.load(), rc0[k][1] = dmask::g_rc[k].seen.load(), rc0[k][2] = dmask::g_rc[k].replays.load();
    DrawCheck on;
    bool armedOn = false;
    StartReportCapture();
    frame(1002, true, &on, &armedOn);
    const std::string onLog = StopReportCapture();
    std::vector<uint16_t> imgOn = ReadTex<uint16_t>(sc.rt, kRw, kRh, 4);
    std::vector<uint32_t> depthOn = ReadTex<uint32_t>(sc.dsTex, kRw, kRh, 2);
    std::vector<ULONG> refsOn;
    fd::MaskClsCacheRelease();  // R2: the classification cache's references given back (as MaskRelease does)
    for (IUnknown* p : objs) refsOn.push_back(Refs(p));
    // (d3d11 itself may switch its draw entries to another variant after a flush: not ours is what counts.)
    const bool tableBack = vt[drawSlots[0]] != fd::DrawHookOf(0) && vt[drawSlots[1]] != fd::DrawHookOf(1) &&
                           vt[drawSlots[2]] != fd::DrawHookOf(2) && vt[drawSlots[3]] != fd::DrawHookOf(3) &&
                           vt[omSlot] != reinterpret_cast<void*>(&fd::OmHook) && !fd::g_armTable && !fd::g_drawArmed;
    printf("  replay harness: masks off armed %d, on armed %d; per draw: state same %d, refs balanced %d, RTV hold %d%s\n",
           armedOff, armedOn, on.stateSame, on.refsBalanced, on.rtvHoldOk, on.bad.c_str());
    Check(!armedOff && armedOn && tableBack,
          "DLSS replay harness: MaskBoundary arms the draw entries only with the masks on, and the pass end gives the "
          "context table without our hooks (Draw, DrawIndexed, DrawInstanced, DrawIndexedInstanced, OMSetRenderTargets)");
    Check(ref.stateSame && ref.refsBalanced && on.stateSame,
          "DLSS replay harness: after every replayed draw DCS's RTVs, DSV, UAV, blend state, blend factor, sample mask, "
          "depth-stencil state and stencil ref, rasterizer state, viewports, scissors, shaders, class instance arrays, input "
          "layout, buffers and VS t0 are those DCS bound");
    Check(on.refsBalanced && on.rtvHoldOk,
          "DLSS replay harness: every object DCS bound keeps its reference count across each draw (DCS's RTV 0 held once "
          "per pass for the replays' target, given back at the pass end)");
    bool refsSame = refsOn.size() == refsOff.size();
    for (size_t i = 0; refsSame && i < refsOn.size(); ++i) refsSame = refsOn[i] == refsOff[i];
    Check(refsSame, "DLSS replay harness: after the frame every object of DCS's has the reference count it has after the "
                    "same frame without the masks (nothing leaked, nothing released)");
    Check(!imgOff.empty() && imgOff == imgOn && depthOff == depthOn,
          "DLSS replay harness: DCS's image and depth-stencil are bit-identical with and without the masks");
    // The masks' texels.
    std::vector<uint16_t> em;
    std::vector<uint32_t> pmv;
    std::vector<uint8_t> gm;
    if (fd::g_lmMask.tex[0]) em = ReadTex<uint16_t>(fd::g_lmMask.tex[0], kRw, kRh, 2);
    if (fd::g_pmMask.tex[0]) pmv = ReadTex<uint32_t>(fd::g_pmMask.tex[0], kRw, kRh, 1);
    if (fd::g_gmMask.tex[0]) gm = ReadTex<uint8_t>(fd::g_gmMask.tex[0], kRw, kRh, 1);
    auto emAt = [&](int x, int y, float* cov, float* z) {
      *cov = HalfValue(em[(static_cast<size_t>(y) * kRw + x) * 2]), *z = HalfValue(em[(static_cast<size_t>(y) * kRw + x) * 2 + 1]);
    };
    auto pmAt = [&](int x, int y, float* r, float* g, float* z) {
      const uint32_t b = pmv[static_cast<size_t>(y) * kRw + x];
      *r = SmallFloatValue(b & 2047u, 6), *g = SmallFloatValue((b >> 11) & 2047u, 6), *z = SmallFloatValue(b >> 22, 5) / dmask::kDepthScale;
    };
    auto within = [](float a, float b, float tol) { return std::fabs(a - b) <= tol; };
    bool emOk = !em.empty();
    if (emOk) {
      struct E {
        int x, y;
        float cov, z;
        const char* what;
      };
      const E want[] = {{8, 8, 1.f, 0.3f, "additive"},   {37, 8, 1.f, 0.3f, "emitter left of the block"},
                        {44, 8, 0.f, 0.f, "emitter behind DCS's depth"}, {18, 8, 1.f, 0.35f, "lens"},
                        {28, 8, 0.f, 0.f, "ship wake"}, {37, 20, 1.f, 0.25f, "missile flame"},
                        {8, 20, 0.f, 0.f, "vapour"},   {10, 50, 0.f, 0.f, "cockpit glass"},
                        {60, 60, 0.f, 0.f, "nothing"}};
      for (const E& w : want) {
        float cov, z;
        emAt(w.x, w.y, &cov, &z);
        const bool ok = cov == w.cov && within(z, w.z, 0.002f);
        if (!ok) printf("    emitter mask at %d,%d (%s): %.3f / %.4f, want %.3f / %.4f\n", w.x, w.y, w.what, cov, z, w.cov, w.z);
        emOk = emOk && ok;
      }
    }
    bool pmOk = !pmv.empty();
    if (pmOk) {
      struct P {
        int x, y;
        float r, g, z;
        const char* what;
      };
      const P want[] = {{8, 20, 0.3f, 1.f, 0.2f, "overwing vapour (attached, red)"},
                        {18, 20, 1.f, 1.f, 0.f, "world cluster (not replayed)"},
                        {28, 20, 0.4f, 1.f, 0.22f, "LERX (attached)"},
                        {8, 32, 0.4f, 1.f, 0.15f, "model material (attached)"},
                        {18, 32, 1.f, 0.3f, 0.12f, "unknown kind (green)"},
                        {25, 29, 1.f, 1.f, 0.f, "compose (not replayed)"},
                        {8, 8, 1.f, 1.f, 0.f, "emitter"},
                        {37, 20, 1.f, 1.f, 0.f, "missile flame"},
                        {10, 50, 1.f, 1.f, 0.f, "cockpit glass"}};
      for (const P& w : want) {
        float r, g, z;
        pmAt(w.x, w.y, &r, &g, &z);
        const bool ok = within(r, w.r, 0.01f) && within(g, w.g, 0.01f) && (w.z == 0.f ? z == 0.f : std::fabs(z / w.z - 1.f) < 0.03f);
        if (!ok) printf("    alpha-effect mask at %d,%d (%s): %.3f %.3f %.4f, want %.3f %.3f %.4f\n", w.x, w.y, w.what, r, g, z, w.r, w.g, w.z);
        pmOk = pmOk && ok;
      }
    }
    const bool gmOk = !gm.empty() && std::abs(static_cast<int>(gm[50 * kRw + 10]) - 128) <= 1 && gm[50 * kRw + 40] == 255 &&
                      gm[8 * kRw + 8] == 255 && gm[20 * kRw + 8] == 255;
    Check(emOk, "DLSS replay harness: the emitter mask holds coverage 1 and the emitter's own depth for the additive "
                "emitter, the SRC1 lens and the missile flame, nothing for the ship wake, the effects, the glass, nor "
                "where DCS's depth hides the emitter");
    Check(pmOk, "DLSS replay harness: the alpha-effect mask: overwing vapour (stride 64), the LERX (2-point patches) and "
                "the model material (structured t0) in red with their transmittance and depth, the unknown kind in green, "
                "the world cluster (stride 136), the compose, the emitters and the glass not in it");
    Check(gmOk, "DLSS replay harness: the glass mask holds the canopy's dual-source transmittance (0.5) only under the glass");
    const uint64_t dLm = dmask::g_lmDraws.load() - lm0, dPm = dmask::g_pmDraws.load() - pm0, dPmd = dmask::g_pmDepthDraws.load() - pmd0,
                   dGm = dmask::g_gmDraws.load() - gm0;
    const uint64_t dCls[3] = {dmask::g_pmClass[0].load() - cls0[0], dmask::g_pmClass[1].load() - cls0[1], dmask::g_pmClass[2].load() - cls0[2]};
    uint64_t drc[3][3];
    for (int k = 0; k < 3; ++k)
      drc[k][0] = dmask::g_rc[k].passes.load() - rc0[k][0], drc[k][1] = dmask::g_rc[k].seen.load() - rc0[k][1],
      drc[k][2] = dmask::g_rc[k].replays.load() - rc0[k][2];
    printf("  replay harness counters: emitter %llu, alpha-effect %llu (+%llu depth), glass %llu; classes world %llu attached %llu "
           "unknown %llu; TransparentPass %llu passes %llu classified %llu replayed; TransparentCockpitPass %llu / %llu / %llu\n",
           (unsigned long long)dLm, (unsigned long long)dPm, (unsigned long long)dPmd, (unsigned long long)dGm,
           (unsigned long long)dCls[0], (unsigned long long)dCls[1], (unsigned long long)dCls[2], (unsigned long long)drc[1][0],
           (unsigned long long)drc[1][1], (unsigned long long)drc[1][2], (unsigned long long)drc[2][0], (unsigned long long)drc[2][1],
           (unsigned long long)drc[2][2]);
    Check(dLm == 4 && dPm == 4 && dPmd == 4 && dGm == 1 && dCls[dmask::kFxWorld] == 1 && dCls[dmask::kFxAttached] == 3 &&
              dCls[dmask::kFxUnknown] == 1,
          "DLSS replay harness: the counters: 4 emitter replays, 4 alpha-effect replays with 4 depth replays, 1 glass "
          "replay; classes 3 attached, 1 unknown, 1 world (the compose is not classified)");
    Check(drc[1][0] == 1 && drc[1][1] == sc.transparent.size() && drc[1][2] == 8 && drc[2][0] == 1 && drc[2][1] == 1 && drc[2][2] == 1,
          "DLSS replay harness: [DLSS] Instrument's per-pass costs count the passes armed, every draw classified and the "
          "draws replayed");
    Check(!Has(onLog, "dlss masks:") && !fd::g_mkBroken, "DLSS replay harness: no fault, nothing logged by the masks");
    // A part turned off: its masks go at a pass boundary (MaskPartsDrop), the others stay.
    dmask::g_pmThr = 0;
    StartReportCapture();
    fd::MaskPartsDrop();
    const std::string pmLog = StopReportCapture();
    const bool pmGone = !fd::g_pmMask.tex[0] && !dmask::g_viewMasks[0].psrv && fd::g_gmMask.tex[0] && fd::g_lmMask.tex[0];
    dmask::g_glThr = 0;
    StartReportCapture();
    fd::MaskPartsDrop();
    const std::string gmLog = StopReportCapture();
    Check(pmGone && !fd::g_gmMask.tex[0] && !dmask::g_viewMasks[0].gsrv && fd::g_lmMask.tex[0] &&
              Has(pmLog, "dlss repair: wing vapour mask textures released (the part is off)") &&
              Has(gmLog, "dlss repair: cockpit glass mask textures released (the part is off)"),
          "DLSS replay harness: Particles / Glass turned 0 -> that part's mask textures released at a boundary (logged), "
          "the emitter mask kept");
    dmask::g_pmThr = 25, dmask::g_glThr = 10;

    // 2b. perf-ground 2026-12-03 R1 + R2, old against new: the same three frames with [DLSS] ReplayLegacy=1 (the
    // effect-depth replay with its own restore + save, no classification cache) and with 0 (one swap for both
    // replays, RT0 blend and VS t0 shape from the cache: cold in the first frame, warm after), each from fresh masks.
    // Byte-identical: DCS's image and depth, the emitter (R16G16F), alpha-effect (R11G11B10F) and glass (R8) masks;
    // DCS's whole state after every draw (DrawChecked: 7 UAV slots, blend with factor and sample mask, PS, ...) and
    // its references; the replay counters.
    {
      struct Out {
        std::vector<uint16_t> img, em;
        std::vector<uint32_t> depth, pm;
        std::vector<uint8_t> gm;
        uint64_t lm = 0, pmD = 0, pmd = 0, gmD = 0, hits = 0, misses = 0;
        DrawCheck ck;
        bool armed = false;
      };
      auto run = [&](bool legacy, uint64_t f0) {
        Out o;
        dmask::g_replayLegacy = legacy;
        fd::MaskRelease();
        fd::g_mkBroken = false;
        const uint64_t a = dmask::g_lmDraws.load(), b = dmask::g_pmDraws.load(), d = dmask::g_pmDepthDraws.load(),
                       g = dmask::g_gmDraws.load(), h = dmask::g_clsHits.load(), m = dmask::g_clsMisses.load();
        for (uint64_t k = 0; k < 3; ++k) frame(f0 + k, true, &o.ck, &o.armed);
        o.lm = dmask::g_lmDraws.load() - a, o.pmD = dmask::g_pmDraws.load() - b, o.pmd = dmask::g_pmDepthDraws.load() - d;
        o.gmD = dmask::g_gmDraws.load() - g, o.hits = dmask::g_clsHits.load() - h, o.misses = dmask::g_clsMisses.load() - m;
        o.img = ReadTex<uint16_t>(sc.rt, kRw, kRh, 4);
        o.depth = ReadTex<uint32_t>(sc.dsTex, kRw, kRh, 2);
        if (fd::g_lmMask.tex[0]) o.em = ReadTex<uint16_t>(fd::g_lmMask.tex[0], kRw, kRh, 2);
        if (fd::g_pmMask.tex[0]) o.pm = ReadTex<uint32_t>(fd::g_pmMask.tex[0], kRw, kRh, 1);
        if (fd::g_gmMask.tex[0]) o.gm = ReadTex<uint8_t>(fd::g_gmMask.tex[0], kRw, kRh, 1);
        return o;
      };
      StartReportCapture();
      const Out oldP = run(true, 3300), newP = run(false, 3400);
      const std::string cmpLog = StopReportCapture();
      dmask::g_replayLegacy = false;
      const bool masksThere = !oldP.em.empty() && !oldP.pm.empty() && !oldP.gm.empty();
      printf("  R1+R2 old/new: image %d depth %d emitter %d alpha-effect %d glass %d; replays emitter %llu/%llu alpha %llu/%llu "
             "depth %llu/%llu glass %llu/%llu; state %d/%d refs %d/%d; cache hits %llu/%llu misses %llu/%llu\n",
             oldP.img == newP.img, oldP.depth == newP.depth, oldP.em == newP.em, oldP.pm == newP.pm, oldP.gm == newP.gm,
             (unsigned long long)oldP.lm, (unsigned long long)newP.lm, (unsigned long long)oldP.pmD, (unsigned long long)newP.pmD,
             (unsigned long long)oldP.pmd, (unsigned long long)newP.pmd, (unsigned long long)oldP.gmD, (unsigned long long)newP.gmD,
             oldP.ck.stateSame, newP.ck.stateSame, oldP.ck.refsBalanced && oldP.ck.rtvHoldOk, newP.ck.refsBalanced && newP.ck.rtvHoldOk,
             (unsigned long long)oldP.hits, (unsigned long long)newP.hits, (unsigned long long)oldP.misses, (unsigned long long)newP.misses);
      Check(masksThere && oldP.img == newP.img && oldP.depth == newP.depth && oldP.em == newP.em && oldP.pm == newP.pm &&
                oldP.gm == newP.gm && oldP.img == imgOff && oldP.depth == depthOff,
            "DLSS replay R1+R2: DCS's image and depth and the emitter, alpha-effect and glass masks byte-identical with "
            "ReplayLegacy 1 and 0 over three frames (cache cold, then warm), and DCS's image as without the masks");
      Check(oldP.ck.stateSame && newP.ck.stateSame && oldP.ck.refsBalanced && newP.ck.refsBalanced && oldP.ck.rtvHoldOk &&
                newP.ck.rtvHoldOk && oldP.armed && newP.armed,
            "DLSS replay R1+R2: after every draw DCS's state (targets, UAV slots, blend, factor, sample mask, PS, ...) is "
            "the one it bound and every reference is balanced, on both paths");
      Check(oldP.lm == newP.lm && oldP.pmD == newP.pmD && oldP.pmd == newP.pmd && oldP.gmD == newP.gmD && newP.pmd == 12 &&
                oldP.hits == 0 && oldP.misses == 0 && newP.hits > 0 && newP.misses > 0 && newP.misses < newP.hits &&
                !Has(cmpLog, "dlss masks:") && !fd::g_mkBroken,
            "DLSS replay R1+R2: the same replays on both paths (4 alpha effects x 3 frames with their depth replay); the "
            "cache is used only with ReplayLegacy=0 (misses in the cold frame, hits after); nothing logged");
      // R2: a blend state DCS releases stays referenced by the cache (its address cannot come back as another state);
      // a new state with another desc is read anew; a prune drops what only the cache holds.
      fd::MaskRelease();
      fd::g_mkBroken = false;
      fd::g_s.frame = 3501;
      dmask::g_masksOn = true;
      c->RSSetViewports(1, &vp), c->RSSetScissorRects(1, &scis), c->RSSetState(sc.rs);
      auto mkBlend = [&](D3D11_BLEND src, D3D11_BLEND dst) {
        D3D11_BLEND_DESC bd{};
        D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
        t.BlendEnable = TRUE, t.SrcBlend = src, t.DestBlend = dst, t.BlendOp = D3D11_BLEND_OP_ADD;
        t.SrcBlendAlpha = D3D11_BLEND_ONE, t.DestBlendAlpha = D3D11_BLEND_ONE, t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        t.RenderTargetWriteMask = 0xF;
        bd.IndependentBlendEnable = TRUE;  // RT1 differs from every scene state: new objects (d3d11 shares equal descs)
        bd.RenderTarget[1].RenderTargetWriteMask = 0x1;
        ID3D11BlendState* s = nullptr;
        dev->CreateBlendState(&bd, &s);
        return s;
      };
      Draw md = sc.transparent[8];  // the model material (attached alpha effect when plain alpha)
      DrawCheck rc;
      int hold = 0;
      ID3D11BlendState* x = mkBlend(D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA);
      Boundary(tp, true);
      md.bs = x;
      uint64_t pm1 = dmask::g_pmDraws.load(), lm1 = dmask::g_lmDraws.load();
      DrawChecked(c, sc, md, &rc, &hold);
      const bool xAlpha = dmask::g_pmDraws.load() == pm1 + 1 && dmask::g_lmDraws.load() == lm1;
      ::dmask::RtBlend got;
      c->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
      const bool xCached = fd::g_clsBlend.Find(x, &got) && Refs(x) == 2;  // ours + the cache's
      x->Release();  // DCS releases it: the cache's reference keeps it
      ID3D11BlendState* y = mkBlend(D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_ONE);  // additive: an emitter
      md.bs = y;
      pm1 = dmask::g_pmDraws.load(), lm1 = dmask::g_lmDraws.load();
      DrawChecked(c, sc, md, &rc, &hold);
      const bool yEmitter = y != x && dmask::g_lmDraws.load() == lm1 + 1 && dmask::g_pmDraws.load() == pm1;
      c->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
      Boundary(tp, false);
      fd::MaskClsCachePrune();  // x: only the cache held it -> released; y: still ours -> kept
      const bool pruned = !fd::g_clsBlend.Find(x, &got) && fd::g_clsBlend.Find(y, &got) && Refs(y) == 2;
      // A state made after the prune (it may take x's address): read anew, the right kind.
      ID3D11BlendState* z = mkBlend(D3D11_BLEND_ONE, D3D11_BLEND_SRC_ALPHA);  // premultiplied: alpha effect
      fd::g_s.frame = 3502;
      hold = 0;
      Boundary(tp, true);
      md.bs = z;
      pm1 = dmask::g_pmDraws.load(), lm1 = dmask::g_lmDraws.load();
      DrawChecked(c, sc, md, &rc, &hold);
      const bool zAlpha = dmask::g_pmDraws.load() == pm1 + 1 && dmask::g_lmDraws.load() == lm1;
      c->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
      Boundary(tp, false);
      fd::MaskRelease();  // the cache's references go with the masks
      const bool released = fd::g_clsBlend.n == 0 && fd::g_clsT0.n == 0 && Refs(y) == 1 && Refs(z) == 1;
      printf("  R2 blend recreate: x alpha %d cached %d, y emitter %d, prune %d, z (x's address %d) alpha %d, released %d\n",
             xAlpha, xCached, yEmitter, pruned, static_cast<void*>(z) == static_cast<void*>(x), zAlpha, released);
      y->Release(), z->Release();
      Check(xAlpha && xCached && yEmitter && pruned && zAlpha && released && rc.stateSame && rc.refsBalanced,
            "DLSS replay R2: a cached blend state DCS released stays referenced (no other state at its address); a new "
            "state with another blend is classified anew (emitter); a prune drops what only the cache holds; a state "
            "made afterwards is read anew; MaskRelease gives every reference back");
    }

    // 2c. Mask replay round ([D3D] RtLeanOff 8192, MASK_REPLAY.md): E2 MaskReplayBegin takes the blend state, factor and
    // sample mask MaskDraw read; E3 the cockpit glass replay neither reads nor sets DCS's pixel shader. Old (bit set)
    // against new (bit clear) against new with [DLSS] ReplayVerify=1, each from fresh masks over three frames, in two
    // sequences: DCS's scene frame (11 transparent draws, the lens with a UAV bound beside DCS's target, the cockpit
    // glass) and a mid-pass frame (DCS binds a second target in the middle of TransparentPass and draws into it, binds a
    // compute UAV of that target, which d3d11's hazard tracking may unbind from the output merger without an OM call,
    // draws with whatever is bound, then binds its first target again with a UAV beside it). Byte-identical: DCS's two
    // targets and depth (also against the same frames without the masks), the emitter, alpha-effect and glass masks;
    // DCS's whole state after every draw and its references; the replay counters; ReplayVerify: every reused blend and
    // every glass shader checked, no difference.
    {
      const uint32_t small0 = g_smallRtOff.load();
      ID3D11Texture2D* rt2 = sc.Keep(MakeTex(DXGI_FORMAT_R16G16B16A16_FLOAT, kRw, kRh,
                                             D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, nullptr, 0));
      ID3D11RenderTargetView* rtv2 = nullptr;
      ID3D11UnorderedAccessView* uav2 = nullptr;
      if (rt2) {
        dev->CreateRenderTargetView(rt2, nullptr, &rtv2), sc.Keep(rtv2);
        if (SUCCEEDED(dev->CreateUnorderedAccessView(rt2, nullptr, &uav2))) sc.Keep(uav2);
      }
      Scene s2 = sc;  // DCS's second target (same objects otherwise; never freed through this copy)
      s2.rtv = rtv2;
      int hazards = 0, hazardRuns = 0;
      auto midFrame = [&](uint64_t f, bool masks, DrawCheck* ck) {
        fd::g_s.frame = f;
        dmask::g_masksOn = masks;
        const float clear[4] = {0.05f, 0.1f, 0.15f, 1.f}, clear2[4] = {0.2f, 0.1f, 0.05f, 1.f};
        c->ClearRenderTargetView(sc.rtv, clear);
        c->ClearRenderTargetView(rtv2, clear2);
        c->ClearDepthStencilView(sc.dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.f, 0);
        c->RSSetViewports(1, &vp);
        c->RSSetScissorRects(1, &scis);
        c->RSSetState(sc.rs);
        Bind(c, sc, sc.opaque);
        c->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
        c->OMSetDepthStencilState(sc.dssOpaque, 0);
        c->Draw(6, 0);
        // (the pass holds the replays' colour target, MaskTarget: one hold per stretch of draws into one target)
        int hold1 = 0, hold2 = 0, hold3 = 0;
        Boundary(tp, true);
        DrawChecked(c, sc, sc.transparent[0], ck, &hold1);   // an emitter into DCS's target
        DrawChecked(c, s2, sc.transparent[1], ck, &hold2);   // DCS binds its second target mid-pass: an emitter
        DrawChecked(c, s2, sc.transparent[4], ck, &hold2);   // and overwing vapour into it
        if (uav2) {
          // A compute UAV of the bound target: d3d11 may unbind the RTV (no OM call reaches any hook); DCS's next draw
          // runs with whatever is bound.
          const Draw& d = sc.transparent[0];
          Bind(c, s2, d);
          c->CSSetUnorderedAccessViews(0, 1, &uav2, nullptr);
          ID3D11RenderTargetView* now = nullptr;
          c->OMGetRenderTargets(1, &now, nullptr);
          ++hazardRuns;
          if (!now) ++hazards;
          if (now) now->Release();
          Snap a;
          a.Take(c);
          Issue(c, d);
          Snap b;
          b.Take(c);
          if (!a.SameAs(b)) ck->stateSame = false, ck->bad += " [state: after a CS UAV bind]";
          a.Free(), b.Free();
          ID3D11UnorderedAccessView* none = nullptr;
          c->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
        }
        DrawChecked(c, sc, sc.transparent[2], ck, &hold3);  // back to DCS's first target, a UAV beside it (the lens)
        DrawChecked(c, sc, sc.transparent[8], ck, &hold3);  // and an attached alpha effect
        Boundary(tp, false);
        int holdC = 0;
        Boundary(cp, true);
        for (const Draw& d : sc.cockpit) DrawChecked(c, sc, d, ck, &holdC);
        Boundary(cp, false);
        c->OMSetRenderTargets(0, nullptr, nullptr);
      };
      struct Out3 {
        std::vector<uint16_t> img, img2, em;
        std::vector<uint32_t> depth, pm;
        std::vector<uint8_t> gm;
        uint64_t lm = 0, pmD = 0, pmd = 0, gmD = 0, rvB = 0, rvBD = 0, rvP = 0, rvPD = 0;
        uint64_t cen[dmask::kRcCount][dmask::kCfCount] = {};  // [Log] MaskReplayCensus counts of the run
        DrawCheck ck;
        bool armed = true, clean = true;
      };
      auto run3 = [&](bool mid, bool masks, uint32_t leanOff, bool verify, uint64_t f0, bool census = false) {
        Out3 o;
        SetSmallRtOff(leanOff);
        dmask::g_replayVerify = verify;
        dmask::g_census = census;
        uint64_t cen0[dmask::kRcCount][dmask::kCfCount];
        for (int a = 0; a < dmask::kRcCount; ++a)
          for (int b = 0; b < dmask::kCfCount; ++b) cen0[a][b] = dmask::g_cen[a][b].load();
        fd::MaskRelease();
        fd::g_mkBroken = false;
        const uint64_t a = dmask::g_lmDraws.load(), b = dmask::g_pmDraws.load(), d = dmask::g_pmDepthDraws.load(),
                       g = dmask::g_gmDraws.load(), vb = dmask::g_rvBlend.load(), vbd = dmask::g_rvBlendDiff.load(),
                       vp0 = dmask::g_rvPs.load(), vpd = dmask::g_rvPsDiff.load();
        for (uint64_t k = 0; k < 3; ++k) {
          if (mid) {
            midFrame(f0 + k, masks, &o.ck);
          } else {
            bool armed = false;
            frame(f0 + k, masks, &o.ck, &armed);
            o.armed = o.armed && armed == masks;
          }
          o.clean = o.clean && !fd::g_mkCarry.bs && !fd::g_mkPsCheck.held && !fd::g_mkBound;
        }
        o.lm = dmask::g_lmDraws.load() - a, o.pmD = dmask::g_pmDraws.load() - b, o.pmd = dmask::g_pmDepthDraws.load() - d;
        o.gmD = dmask::g_gmDraws.load() - g;
        o.rvB = dmask::g_rvBlend.load() - vb, o.rvBD = dmask::g_rvBlendDiff.load() - vbd;
        o.rvP = dmask::g_rvPs.load() - vp0, o.rvPD = dmask::g_rvPsDiff.load() - vpd;
        o.img = ReadTex<uint16_t>(sc.rt, kRw, kRh, 4);
        if (rt2) o.img2 = ReadTex<uint16_t>(rt2, kRw, kRh, 4);
        o.depth = ReadTex<uint32_t>(sc.dsTex, kRw, kRh, 2);
        if (masks && fd::g_lmMask.tex[0]) o.em = ReadTex<uint16_t>(fd::g_lmMask.tex[0], kRw, kRh, 2);
        if (masks && fd::g_pmMask.tex[0]) o.pm = ReadTex<uint32_t>(fd::g_pmMask.tex[0], kRw, kRh, 1);
        if (masks && fd::g_gmMask.tex[0]) o.gm = ReadTex<uint8_t>(fd::g_gmMask.tex[0], kRw, kRh, 1);
        dmask::g_replayVerify = false;
        for (int a = 0; a < dmask::kRcCount; ++a)
          for (int b = 0; b < dmask::kCfCount; ++b) o.cen[a][b] = dmask::g_cen[a][b].load() - cen0[a][b];
        dmask::g_census = false;
        o.clean = o.clean && !fd::g_cenPrev.have;  // the census forgets the previous replay at the pass ends
        return o;
      };
      const uint32_t kOld = kRtLeanOffDefault | kSr3MaskReplay, kNew = kRtLeanOffDefault;
      StartReportCapture();
      bool allOk = true;
      for (int seq = 0; seq < 2; ++seq) {
        const bool mid = seq == 1;
        if (mid && !rtv2) {
          Check(false, "DLSS replay RtLeanOff 8192: the mid-pass sequence's second target (WARP)");
          continue;
        }
        const Out3 ref = run3(mid, false, kNew, false, 3600 + seq * 100);  // no masks: DCS's own image
        const Out3 oldP = run3(mid, true, kOld, false, 3610 + seq * 100);
        const Out3 newP = run3(mid, true, kNew, false, 3620 + seq * 100);
        const Out3 verP = run3(mid, true, kNew, true, 3630 + seq * 100);
        // [Log] MaskReplayCensus (audit 2026-12-14 O1, measure only): the same run with the census on gives the same
        // bytes, state and replays, and counts every replay once under its class (emitter, vapour, glass), every
        // begin's OMGetRenderTargets, nothing without the key.
        const Out3 cenP = run3(mid, true, kNew, false, 3640 + seq * 100, true);
        {
          uint64_t rep = 0, beg = 0, abo = 0, first = 0, none = 0;
          for (int a = 0; a < dmask::kRcCount; ++a) {
            rep += cenP.cen[a][dmask::kCfReplays], beg += cenP.cen[a][dmask::kCfBegins];
            abo += cenP.cen[a][dmask::kCfAborted], first += cenP.cen[a][dmask::kCfFirst];
            for (int b = 0; b < dmask::kCfCount; ++b) none += newP.cen[a][b];
          }
          const bool same = cenP.img == newP.img && cenP.img2 == newP.img2 && cenP.depth == newP.depth && cenP.em == newP.em &&
                            cenP.pm == newP.pm && cenP.gm == newP.gm && cenP.ck.stateSame && cenP.ck.refsBalanced &&
                            cenP.ck.rtvHoldOk && cenP.clean && cenP.lm == newP.lm && cenP.pmD == newP.pmD &&
                            cenP.pmd == newP.pmd && cenP.gmD == newP.gmD;
          const bool counted = rep == cenP.lm + cenP.pmD + cenP.gmD && beg == rep + abo &&
                               cenP.cen[dmask::kRcEmitter][dmask::kCfReplays] == cenP.lm &&
                               cenP.cen[dmask::kRcVapour][dmask::kCfReplays] == cenP.pmD &&
                               cenP.cen[dmask::kRcGlass][dmask::kCfReplays] == cenP.gmD && first > 0 && first <= rep && none == 0;
          char line[dmask::kCensusLineMax];
          uint64_t d[dmask::kRcCount][dmask::kCfCount];
          memcpy(d, cenP.cen, sizeof d);
          dmask::CensusLine(line, sizeof(line), 10.0, 3, d);
          printf("  %s\n", line);
          if (!(same && counted))
            printf("  census parts: img %d img2 %d depth %d em %d pm %d gm %d state %d refs %d rtv %d clean %d | lm %llu/%llu pmD "
                   "%llu/%llu pmd %llu/%llu gmD %llu/%llu | rep %llu beg %llu abo %llu first %llu none %llu\n",
                   cenP.img == newP.img, cenP.img2 == newP.img2, cenP.depth == newP.depth, cenP.em == newP.em,
                   cenP.pm == newP.pm, cenP.gm == newP.gm, cenP.ck.stateSame, cenP.ck.refsBalanced, cenP.ck.rtvHoldOk,
                   cenP.clean, (unsigned long long)cenP.lm, (unsigned long long)newP.lm, (unsigned long long)cenP.pmD,
                   (unsigned long long)newP.pmD, (unsigned long long)cenP.pmd, (unsigned long long)newP.pmd,
                   (unsigned long long)cenP.gmD, (unsigned long long)newP.gmD, (unsigned long long)rep,
                   (unsigned long long)beg, (unsigned long long)abo, (unsigned long long)first, (unsigned long long)none);
          Check(same && counted, mid ? "DLSS replay census, mid-pass binds: byte-identical targets, depth, masks, DCS's state "
                                       "and references with the census on; every replay counted once under its class"
                                     : "DLSS replay census, scene frame: byte-identical targets, depth, masks, DCS's state and "
                                       "references with the census on; every replay counted once under its class, each "
                                       "begin's target read counted, nothing counted without the key");
        }
        const bool masksThere = !oldP.em.empty() && !oldP.pm.empty() && !oldP.gm.empty();
        const bool images = oldP.img == newP.img && newP.img == verP.img && oldP.img == ref.img && oldP.img2 == newP.img2 &&
                            newP.img2 == verP.img2 && oldP.img2 == ref.img2 && oldP.depth == newP.depth &&
                            newP.depth == verP.depth && oldP.depth == ref.depth;
        const bool maskBytes = masksThere && oldP.em == newP.em && newP.em == verP.em && oldP.pm == newP.pm &&
                               newP.pm == verP.pm && oldP.gm == newP.gm && newP.gm == verP.gm;
        const bool state = ref.ck.stateSame && oldP.ck.stateSame && newP.ck.stateSame && verP.ck.stateSame &&
                           oldP.ck.refsBalanced && newP.ck.refsBalanced && verP.ck.refsBalanced && oldP.ck.rtvHoldOk &&
                           newP.ck.rtvHoldOk && verP.ck.rtvHoldOk && oldP.armed && newP.armed && verP.armed &&
                           oldP.clean && newP.clean && verP.clean;
        const bool counts = oldP.lm == newP.lm && newP.lm == verP.lm && oldP.pmD == newP.pmD && newP.pmD == verP.pmD &&
                            oldP.pmd == newP.pmd && newP.pmd == verP.pmd && oldP.gmD == newP.gmD && newP.gmD == verP.gmD &&
                            oldP.lm > 0 && oldP.pmD > 0 && oldP.gmD == 3;
        // ReplayVerify: one blend check per replay that reused MaskDraw's blend (every first replay: emitter, alpha
        // effect, glass), one shader check per glass replay; none on the old path or without the key.
        const bool verified = verP.rvB == verP.lm + verP.pmD + verP.gmD && verP.rvP == verP.gmD && verP.rvBD == 0 &&
                              verP.rvPD == 0 && oldP.rvB == 0 && oldP.rvP == 0 && newP.rvB == 0 && newP.rvP == 0;
        printf("  RtLeanOff 8192 %s: images %d masks %d state/refs %d counters %d (emitter %llu alpha %llu depth %llu glass "
               "%llu); verify: %llu blends %llu differ, %llu glass shaders %llu differ%s\n",
               mid ? "mid-pass binds" : "scene frame", images, maskBytes, state, counts, (unsigned long long)newP.lm,
               (unsigned long long)newP.pmD, (unsigned long long)newP.pmd, (unsigned long long)newP.gmD,
               (unsigned long long)verP.rvB, (unsigned long long)verP.rvBD, (unsigned long long)verP.rvP,
               (unsigned long long)verP.rvPD, (oldP.ck.bad + newP.ck.bad + verP.ck.bad).c_str());
        allOk = allOk && images && maskBytes && state && counts && verified;
        Check(images && maskBytes && state && counts && verified,
              mid ? "DLSS replay RtLeanOff 8192, mid-pass binds (a second target bound and drawn into mid-pass, a compute "
                    "UAV of it bound, the first target bound again with a UAV beside it): old, new and new + ReplayVerify "
                    "give byte-identical targets, depth and masks (targets also as without the masks), DCS's state and "
                    "references after every draw, the same replays, and ReplayVerify finds no difference"
                  : "DLSS replay RtLeanOff 8192, DCS's scene frame (emitters, the lens with a UAV bound, alpha effects, "
                    "the cockpit glass): old, new and new + ReplayVerify give byte-identical image, depth and masks (image "
                    "as without the masks), DCS's state and references after every draw, the same replays, and "
                    "ReplayVerify checks every reused blend and glass shader with no difference");
      }
      printf("  d3d11 (WARP) on a compute UAV bind of the bound render target's texture: the OM target unbound in %d of %d "
             "(no OM call: the reason RtLeanOff 8192 keeps reading DCS's targets, E1 not done)\n",
             hazards, hazardRuns);
      // ReplayVerify catches what changes: a blend bound between MaskDraw's read and the replay, a pixel shader bound
      // inside the glass replay. Each is counted once and the fresh value is the one DCS gets back.
      {
        SetSmallRtOff(kNew);
        dmask::g_replayVerify = true;
        fd::MaskRelease();
        fd::g_mkBroken = false;
        fd::g_s.frame = 3900;
        dmask::g_masksOn = true;
        c->RSSetViewports(1, &vp), c->RSSetScissorRects(1, &scis), c->RSSetState(sc.rs);
        c->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
        c->PSSetShader(nullptr, nullptr, 0);
        const ULONG r0[4] = {Refs(sc.bsAdd), Refs(sc.bsOver), Refs(sc.dualPs), Refs(sc.glowPs)};
        const float bf2[4] = {0.5f, 0.6f, 0.7f, 0.8f};
        const uint64_t bd0 = dmask::g_rvBlendDiff.load(), pd0 = dmask::g_rvPsDiff.load();
        Boundary(tp, true);
        Bind(c, sc, sc.transparent[0]);  // an additive emitter
        fd::MaskDraw(fd::fdexport::kDkInstanced, sc.transparent[0].count);
        const bool carried = fd::g_mkReplay && fd::g_mkCarry.bs == sc.bsAdd;
        c->OMSetBlendState(sc.bsOver, bf2, 0xFFu);  // another blend bound before the replay (should never happen)
        const bool began = fd::MaskReplayBeginSeh();
        if (began) fd::MaskReplayEndSeh();
        fd::g_mkReplay = false;
        fd::MaskCarryDrop();
        ID3D11BlendState* ab = nullptr;
        float af[4] = {};
        UINT am = 0;
        c->OMGetBlendState(&ab, af, &am);
        const bool blendBack = ab == sc.bsOver && am == 0xFFu && !memcmp(af, bf2, sizeof af);
        if (ab) ab->Release();
        Boundary(tp, false);
        Boundary(cp, true);
        Bind(c, sc, sc.cockpit[0]);  // the glass (DCS's dual-source shader)
        fd::MaskDraw(fd::fdexport::kDkDraw, sc.cockpit[0].count);
        const bool glassBegan = fd::g_mkReplay && fd::MaskReplayBeginSeh();
        const bool noPsSaved = glassBegan && !fd::g_mkSaved.psRead && fd::g_mkPsCheck.held && fd::g_mkPsCheck.ps == sc.dualPs;
        if (glassBegan) {
          c->PSSetShader(sc.glowPs, nullptr, 0);  // another shader bound inside the replay (should never happen)
          fd::MaskReplayEndSeh();
        }
        fd::g_mkReplay = false;
        fd::MaskCarryDrop();
        ID3D11PixelShader* ap = nullptr;
        c->PSGetShader(&ap, nullptr, nullptr);
        const bool psBack = ap == sc.dualPs;
        if (ap) ap->Release();
        Boundary(cp, false);
        const uint64_t bd = dmask::g_rvBlendDiff.load() - bd0, pd = dmask::g_rvPsDiff.load() - pd0;
        dmask::g_replayVerify = false;
        c->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
        c->PSSetShader(nullptr, nullptr, 0);
        c->OMSetRenderTargets(0, nullptr, nullptr);
        fd::MaskClsCacheRelease();  // the classification cache's references (R2)
        const ULONG r1[4] = {Refs(sc.bsAdd), Refs(sc.bsOver), Refs(sc.dualPs), Refs(sc.glowPs)};
        const bool refs = !memcmp(r0, r1, sizeof r0);
        const bool clean = !fd::g_mkCarry.bs && !fd::g_mkPsCheck.held && !fd::g_mkBound;
        printf("  ReplayVerify difference: carried %d began %d blend counted %llu put back %d; glass began %d no save %d "
               "shader counted %llu put back %d; refs %d clean %d\n",
               carried, began, (unsigned long long)bd, blendBack, glassBegan, noPsSaved, (unsigned long long)pd, psBack, refs, clean);
        Check(carried && began && bd == 1 && blendBack && glassBegan && noPsSaved && pd == 1 && psBack && refs && clean,
              "DLSS replay RtLeanOff 8192 + ReplayVerify: a blend bound between MaskDraw's read and the replay, and a "
              "pixel shader bound inside the glass replay, are each counted as a difference and the fresh value is put "
              "back (as the full save / restore would); every reference given back");
      }
      // E1a (RtLeanOff 8192, audit-2026-12-14 F3): the new path reads DCS's targets, DSV and output-merger UAVs in one
      // getter, so a Begin that stops before the swap (here: no render target 0, only DCS's DSV and a UAV in the output
      // merger) also holds UAV references and must give them back. Old and new: Begin refuses, DCS's OM state is as it
      // was, every reference is back, the save block is clean (no slot left filled) and the next replay's save takes the
      // short reset.
      if (uav2) {
        auto stopBefore = [&](uint32_t leanOff, bool* stateSame, bool* refs, bool* clean) {
          SetSmallRtOff(leanOff);
          fd::MaskRelease();
          fd::g_mkBroken = false;
          fd::g_s.frame = 3950;
          dmask::g_masksOn = true;
          c->RSSetViewports(1, &vp), c->RSSetScissorRects(1, &scis), c->RSSetState(sc.rs);
          Boundary(tp, true);
          Bind(c, sc, sc.transparent[0]);  // an additive emitter: replayed when a target is bound
          c->OMSetRenderTargetsAndUnorderedAccessViews(0, nullptr, sc.dsv, 0, 1, &uav2, nullptr);
          const ULONG u0 = Refs(uav2), d0 = Refs(sc.dsv);
          Snap a;
          a.Take(c);
          fd::MaskDraw(fd::fdexport::kDkInstanced, sc.transparent[0].count);
          const bool wanted = fd::g_mkReplay;
          const bool began = wanted && fd::MaskReplayBeginSeh();
          if (began) fd::MaskReplayEndSeh();
          fd::g_mkReplay = false;
          fd::MaskCarryDrop();
          Snap b;
          b.Take(c);
          *stateSame = wanted && !began && a.SameAs(b);
          a.Free(), b.Free();
          bool slotsNull = !fd::g_mkSaved.dsv;
          for (auto* r : fd::g_mkSaved.rtv) slotsNull = slotsNull && !r;
          for (auto* u : fd::g_mkSaved.uav) slotsNull = slotsNull && !u;
          *refs = Refs(uav2) == u0 && Refs(sc.dsv) == d0;
          *clean = slotsNull && fd::g_mkSavedClean && !fd::g_mkBound && !fd::g_mkCarry.bs;
          Boundary(tp, false);
          c->OMSetRenderTargets(0, nullptr, nullptr);
          fd::MaskClsCacheRelease();
        };
        bool sO = false, rO = false, cO = false, sN = false, rN = false, cN = false;
        stopBefore(kOld, &sO, &rO, &cO);
        stopBefore(kNew, &sN, &rN, &cN);
        printf("  E1a Begin stopped before the swap (no RTV 0, DSV + UAV bound): old state %d refs %d clean %d; new state "
               "%d refs %d clean %d\n", sO, rO, cO, sN, rN, cN);
        Check(sO && rO && cO && sN && rN && cN,
              "DLSS replay RtLeanOff 8192 E1a: a replay Begin that stops before the swap (no render target 0, DCS's DSV "
              "and a UAV bound) leaves DCS's state as it was and gives back every reference it read, the UAVs the one "
              "getter took included; the save block is left clean (old and new path)");
      }
      // The verify line (pure).
      {
        char line[640];
        dmask::ReplayVerifyLine(line, sizeof(line), 10.0, true, {9000, 0, 1000, 0, 7000, 0, 6000, 0, 400, 0});
        const std::string a = line;
        dmask::ReplayVerifyLine(line, sizeof(line), 10.0, false, {});
        const std::string b = line;
        dmask::ReplayVerifyLine(line, sizeof(line), 10.0, true, {50, 2, 5, 1, 9, 3, 8, 4, 7, 5});
        const std::string d = line;
        Check(a == "dlss masks: replay verify (10 s, reuse on): 9000 blends checked, 0 differ; 1000 glass pixel shaders "
                   "checked, 0 differ; 7000 kept targets checked, 0 differ; differences 0; in that total: 6000 reused pixel "
                   "shaders checked, 0 differ; 400 lazy classes checked, 0 differ" &&
                  Has(b, "reuse OFF: RtLeanOff 8192 set, nothing reused") && 
                  Has(d, "differences 15; in that total: 8 reused pixel shaders checked, 4 differ; 7 lazy classes checked, 5 differ"),
              "DLSS replay ReplayVerify line: the window, reuse on / off, blends, glass shaders, kept targets, "
              "reused pixel shaders and lazy classes checked and differing, the total of differences");
      }
      const std::string rvLog = StopReportCapture();
      Check(!Has(rvLog, "dlss masks:") && !fd::g_mkBroken, "DLSS replay RtLeanOff 8192: no fault, nothing logged by the masks");
      g_smallRtOff = small0;
      (void)allOk;
    }

    // 3. A blend state that cannot be created: the masks latch off for the session, with their log line, DCS's draws
    // and state untouched. Emitter (the first replay), alpha effects (after an emitter made the emitter's), glass.
    struct Fail {
      const char* what;
      const char* line;
      int draw;     // the failing draw: index into transparent (or -1: the cockpit glass)
      bool preEmitter;
    };
    const Fail fails[] = {{"emitter", "dlss masks: off for the session: the emitter mask's pixel shader or blend state could not be created", 0, false},
                          {"alpha-effect", "dlss masks: off for the session: the alpha-effect mask's blend states could not be created", 4, true},
                          {"glass", "dlss masks: off for the session: the glass mask's blend state could not be created", -1, true}};
    uint64_t f = 2000;
    for (const Fail& fl : fails) {
      fd::MaskRelease();
      fd::g_mkBroken = false, fd::g_mkFailLogs = 0;
      dmask::g_masksOn = true;
      c->RSSetViewports(1, &vp), c->RSSetScissorRects(1, &scis), c->RSSetState(sc.rs);
      int hold = 0;
      DrawCheck fc;
      fd::g_s.frame = ++f;
      if (fl.preEmitter) {  // an emitter replayed first (unpatched): the emitter mask, its shader and blend exist
        Boundary(tp, true);
        DrawChecked(c, sc, sc.transparent[0], &fc, &hold);
        Boundary(tp, false);
        hold = 0;
      }
      const uint64_t lmB = dmask::g_lmDraws.load(), pmB = dmask::g_pmDraws.load(), gmB = dmask::g_gmDraws.load();
      FakePass& pass = fl.draw >= 0 ? tp : cp;
      const Draw& d = fl.draw >= 0 ? sc.transparent[static_cast<size_t>(fl.draw)] : sc.cockpit[0];
      BlendFailPatch patch;
      g_bsFails = 0;
      StartReportCapture();
      Boundary(pass, true);
      patch.On(dev);
      ID3D11BlendState* probe = nullptr;
      D3D11_BLEND_DESC pd{};
      pd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
      const bool patched = dev->CreateBlendState(&pd, &probe) == E_OUTOFMEMORY && g_bsFails == 1;
      DrawChecked(c, sc, d, &fc, &hold);
      patch.Off();
      const bool latched = fd::g_mkBroken;
      DrawChecked(c, sc, d, &fc, &hold);  // the same draw again: not replayed, nothing logged again
      Boundary(pass, false);
      fd::g_s.frame = ++f;
      Boundary(pass, true);  // the next frame: no arm at all
      const bool noArm = !fd::g_mkPass && !fd::g_drawArmed && !fd::g_armTable;
      Boundary(pass, false);
      const std::string log = StopReportCapture();
      const bool nothingDrawn = dmask::g_lmDraws.load() == lmB && dmask::g_pmDraws.load() == pmB && dmask::g_gmDraws.load() == gmB;
      printf("  blend state failure (%s): patched %d, latched %d, log lines %zu, replays none %d, no arm next frame %d, state %d refs %d\n",
             fl.what, patched, latched, Count(log, "dlss masks: off for the session"), nothingDrawn, noArm, fc.stateSame, fc.refsBalanced);
      Check(patched && latched && Count(log, fl.line) == 1 && Count(log, "dlss masks:") == 1 && nothingDrawn && noArm &&
                fc.stateSame && fc.refsBalanced && fc.rtvHoldOk,
            (std::string("DLSS replay harness: the ") + fl.what +
             " mask's blend state not created -> the masks latch off for the session (g_mkBroken) with one log line, no "
             "replay, no arm in the next frame, DCS's state and references untouched")
                .c_str());
    }
  }
  c->ClearState();
  sc.Free();
  CloseWarp();
}

// ==== 1b. [DLSS] ReplayLean: DCS's targets kept across the replays of a pass ====================================
// The context table guard as in DCS (split_filter.h: wanted by fixation depth, ClearState / ExecuteCommandList /
// SwapDeviceContextState hooked; AfterEclEntry its listener) on the rig's context.
struct LeanGuard {
  uint32_t users = sfilt::g_guardUsers.load();
  decltype(sfilt::g_afterEcl.load()) ecl = sfilt::g_afterEcl.load();
  bool on = false;
  LeanGuard() {
    ctxguardtest::ResetGuard();
    sfilt::g_afterEcl = &fd::AfterEclEntry;
    sfilt::GuardWant(sfilt::kGuardFixDepth);
    sfilt::GuardTick(false, g_rig.c);
    on = sfilt::GuardActive();
  }
  ~LeanGuard() {
    ctxguardtest::ResetGuard();
    sfilt::g_afterEcl = ecl;
    sfilt::g_guardUsers = users;
  }
};
uint64_t CenSum(int field) {
  uint64_t n = 0;
  for (auto& c : dmask::g_cen) n += c[field].load();
  return n;
}
bool SavedSlotsNull() {
  bool ok = !fd::g_mkSaved.dsv && !fd::g_mkSaved.omKept && !fd::g_mkKeep.have && !fd::g_mkKeep.dsv && !fd::g_mkKeepVt && !fd::g_mkCsUavIn;
  for (auto* r : fd::g_mkSaved.rtv) ok = ok && !r;
  for (auto* r : fd::g_mkKeep.rtv) ok = ok && !r;
  for (auto* u : fd::g_mkSaved.uav) ok = ok && !u;
  return ok;
}

void ReplayLeanHarness() {
  printf("-- DLSS masks: [DLSS] ReplayLean (kept targets) through the real draw hooks (WARP) --\n");
  subvar::NoWrap noWrap;  // d3d11's own table: the submit variant's private one is not d3d11's code, nothing would be kept
  if (!OpenWarp()) {
    QvSkip("DLSS replay lean: no WARP device\n");
    return;
  }
  ID3D11Device* dev = g_rig.dev;
  ID3D11DeviceContext* c = g_rig.c;
  Scene sc;
  if (!drep::Compile() || fd::g_armTable || fd::g_mkPass || fd::g_drawArmed || fd::ForeignTableHooks() || !sc.Make()) {
    Check(false, "DLSS replay lean: the shaders and the scene, no in-pass arm held when it starts");
    sc.Free();
    CloseWarp();
    return;
  }
  // DCS's second target: also a shader resource and a compute UAV; its own depth, also a shader resource.
  ID3D11Texture2D* rt2 = sc.Keep(MakeTex(DXGI_FORMAT_R16G16B16A16_FLOAT, kRw, kRh,
                                         D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, nullptr, 0));
  ID3D11Texture2D* ds2 = sc.Keep(MakeTex(DXGI_FORMAT_R32_TYPELESS, kRw, kRh, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, nullptr, 0));
  ID3D11RenderTargetView* rtv2 = nullptr;
  ID3D11ShaderResourceView *srv2 = nullptr, *dsrv2 = nullptr;
  ID3D11UnorderedAccessView* uav2 = nullptr;
  ID3D11DepthStencilView* dsv2 = nullptr;
  ID3DDeviceContextState* cst = nullptr;
  ID3D11DeviceContext* def = nullptr;
  ID3D11CommandList* cl = nullptr;
  ID3D11DeviceContext1* c1 = nullptr;
  ID3D11Multithread* mt = nullptr;
  if (rt2 && ds2) {
    dev->CreateRenderTargetView(rt2, nullptr, &rtv2), sc.Keep(rtv2);
    dev->CreateShaderResourceView(rt2, nullptr, &srv2), sc.Keep(srv2);
    dev->CreateUnorderedAccessView(rt2, nullptr, &uav2), sc.Keep(uav2);
    D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
    dd.Format = DXGI_FORMAT_D32_FLOAT, dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    dev->CreateDepthStencilView(ds2, &dd, &dsv2), sc.Keep(dsv2);
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = DXGI_FORMAT_R32_FLOAT, sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D, sd.Texture2D.MipLevels = 1;
    dev->CreateShaderResourceView(ds2, &sd, &dsrv2), sc.Keep(dsrv2);
    ID3D11Device1* d1 = nullptr;
    if (SUCCEEDED(dev->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&d1)))) {
      D3D_FEATURE_LEVEL f = dev->GetFeatureLevel();
      d1->CreateDeviceContextState(0, &f, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device1), nullptr, &cst), sc.Keep(cst);
      d1->Release();
    }
    dev->CreateDeferredContext(0, &def), sc.Keep(def);
    if (def) def->FinishCommandList(FALSE, &cl), sc.Keep(cl);
    c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1)), sc.Keep(c1);
    c->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&mt)), sc.Keep(mt);
  }
  if (!sc.ok) {
    Check(false, "DLSS replay lean: the second target, depth, command list and context state (WARP)");
    sc.Free();
    CloseWarp();
    return;
  }
  const uint32_t small0 = g_smallRtOff.load();
  {
    FdSaved saved;
    fd::g_s.dev = dev, fd::g_s.ctx = c, fd::g_s.hmdOrd = 0;
    fd::g_mkBroken = false, fd::g_mkFailLogs = 0;
    fd::MaskRelease();
    dmask::g_emOn = true, dmask::g_fxOn = true, dmask::g_pmThr = 25, dmask::g_glThr = 10, dmask::g_instr = false;
    SetSmallRtOff(kRtLeanOffDefault);
    FakePass tp("TransparentPass"), cp("TransparentCockpitPass"), gp("GBufferPass");
    const D3D11_VIEWPORT vp{0.f, 0.f, static_cast<float>(kRw), static_cast<float>(kRh), 0.f, 1.f};
    const D3D11_RECT scis{0, 0, kRw, kRh};
    const int csUav = DcsQv_ContextSlot("CSSetUnorderedAccessViews");
    void** const vt = *reinterpret_cast<void***>(c);

    // A. Whole frames, DCS binding its targets only when they change (as in the flights' census): every replay class,
    // a UAV bound beside the targets in the middle (the lens: not kept). Key 0 against 1, 1 with ReplayVerify,
    // 1 with RtLeanOff 8192 and 1 without the guard.
    struct Out {
      std::vector<uint16_t> img, em;
      std::vector<uint32_t> depth, pm;
      std::vector<uint8_t> gm;
      uint64_t lm = 0, pmD = 0, pmd = 0, gmD = 0, begins = 0, kept = 0, moved = 0, unwatched = 0;
      dmask::ReplayVerifyCounts rv;
      DrawCheck ck;
      bool clean = true, hookOut = true;
      std::vector<ULONG> refs;
    };
    auto run = [&](bool lean, bool verify, uint32_t rtOff, uint64_t f0) {
      Out o;
      SetSmallRtOff(rtOff);
      dmask::g_replayLean = lean, dmask::g_replayVerify = verify, dmask::g_census = true;
      fd::MaskRelease();
      fd::g_mkBroken = false;
      const uint64_t a = dmask::g_lmDraws.load(), b = dmask::g_pmDraws.load(), d = dmask::g_pmDepthDraws.load(),
                     g = dmask::g_gmDraws.load(), be = CenSum(dmask::kCfBegins), ke = CenSum(dmask::kCfKept),
                     mo = CenSum(dmask::kCfKeptMoved), un = CenSum(dmask::kCfKeptUnwatched);
      const dmask::ReplayVerifyCounts r0 = dmask::ReplayVerifyNow();
      for (uint64_t k = 0; k < 3; ++k) {
        fd::g_s.frame = f0 + k;
        dmask::g_masksOn = true;
        const float clear[4] = {0.05f, 0.1f, 0.15f, 1.f};
        c->ClearRenderTargetView(sc.rtv, clear);
        c->ClearDepthStencilView(sc.dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.f, 0);
        c->RSSetViewports(1, &vp), c->RSSetScissorRects(1, &scis), c->RSSetState(sc.rs);
        Bind(c, sc, sc.opaque);
        c->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
        c->OMSetDepthStencilState(sc.dssOpaque, 0);
        c->Draw(6, 0);
        g_quietOm = true;
        for (FakePass* p : {&tp, &cp}) {
          int hold = 0;
          Boundary(*p, true);
          for (int twice = 0; twice < 2; ++twice)
            for (const Draw& dr : p == &tp ? sc.transparent : sc.cockpit) DrawChecked(c, sc, dr, &o.ck, &hold);
          Boundary(*p, false);
          o.clean = o.clean && SavedSlotsNull();
          o.hookOut = o.hookOut && vt[csUav] != reinterpret_cast<void*>(&fd::MkCsUavHook);
        }
        g_quietOm = false;
        c->OMSetRenderTargets(0, nullptr, nullptr);
      }
      o.lm = dmask::g_lmDraws.load() - a, o.pmD = dmask::g_pmDraws.load() - b, o.pmd = dmask::g_pmDepthDraws.load() - d;
      o.gmD = dmask::g_gmDraws.load() - g, o.begins = CenSum(dmask::kCfBegins) - be, o.kept = CenSum(dmask::kCfKept) - ke;
      o.moved = CenSum(dmask::kCfKeptMoved) - mo, o.unwatched = CenSum(dmask::kCfKeptUnwatched) - un;
      o.rv = dmask::ReplayVerifyNow() - r0;
      dmask::g_replayLean = false, dmask::g_replayVerify = false, dmask::g_census = false;
      o.img = ReadTex<uint16_t>(sc.rt, kRw, kRh, 4);
      o.depth = ReadTex<uint32_t>(sc.dsTex, kRw, kRh, 2);
      if (fd::g_lmMask.tex[0]) o.em = ReadTex<uint16_t>(fd::g_lmMask.tex[0], kRw, kRh, 2);
      if (fd::g_pmMask.tex[0]) o.pm = ReadTex<uint32_t>(fd::g_pmMask.tex[0], kRw, kRh, 1);
      if (fd::g_gmMask.tex[0]) o.gm = ReadTex<uint8_t>(fd::g_gmMask.tex[0], kRw, kRh, 1);
      fd::MaskClsCacheRelease();
      for (IUnknown* p : sc.own) o.refs.push_back(Refs(p));
      return o;
    };
    auto same = [](const Out& x, const Out& y) {
      return !x.em.empty() && !x.pm.empty() && !x.gm.empty() && x.img == y.img && x.depth == y.depth && x.em == y.em &&
             x.pm == y.pm && x.gm == y.gm && x.lm == y.lm && x.pmD == y.pmD && x.pmd == y.pmd && x.gmD == y.gmD && x.lm && x.pmD && x.gmD &&
             x.begins == y.begins && x.refs == y.refs;
    };
    auto good = [](const Out& x) { return x.ck.stateSame && x.ck.refsBalanced && x.ck.rtvHoldOk && x.clean && x.hookOut; };
    const uint32_t kOn = kRtLeanOffDefault, kOff = kRtLeanOffDefault | kSr3MaskReplay;
    const Out none = run(true, true, kOn, 9100);  // no guard in
    {
      LeanGuard guard;
      Check(guard.on, "DLSS replay lean: the context table guard in (as fixation depth asks for it in DCS)");
      const Out o0 = run(false, false, kOn, 9200), o1 = run(true, false, kOn, 9210), ov = run(true, true, kOn, 9240),
                legacy = run(true, true, kOff, 9250);
      printf("  replay lean frames: begins %llu; targets kept key 1 %llu (moved %llu, unwatched %llu), key 0 %llu, RtLeanOff 8192 "
             "%llu, no guard %llu (unwatched %llu); same as key 0: 1 %d verify %d 8192 %d no guard %d; verify %llu targets %llu "
             "differ%s\n",
             (unsigned long long)o0.begins, (unsigned long long)o1.kept, (unsigned long long)o1.moved,
             (unsigned long long)o1.unwatched, (unsigned long long)o0.kept, (unsigned long long)legacy.kept,
             (unsigned long long)none.kept, (unsigned long long)none.unwatched, same(o0, o1), same(o0, ov), same(o0, legacy),
             same(o0, none), (unsigned long long)ov.rv.om, (unsigned long long)ov.rv.omDiff,
             (o0.ck.bad + o1.ck.bad + ov.ck.bad + legacy.ck.bad + none.ck.bad).c_str());
      Check(same(o0, o1) && same(o0, ov) && same(o0, legacy) && same(o0, none),
            "DLSS replay lean: key 0, 1, 1 + ReplayVerify, 1 with RtLeanOff 8192 and 1 without the guard give "
            "byte-identical image, depth and masks, the same replays, and every object's reference count after the frames "
            "is the same (nothing held past the pass)");
      Check(good(o0) && good(o1) && good(ov) && good(legacy) && good(none),
            "DLSS replay lean: DCS's whole state after every draw is what it bound, every reference balanced (one more on "
            "the targets only while they are kept), nothing kept and no hook of ours left after each pass");
      Check(o1.kept > o1.begins / 2 && ov.kept == o1.kept && o1.moved > 0 && o1.unwatched == 0 && o0.kept == 0 &&
                legacy.kept == 0 && none.kept == 0 && none.unwatched == none.begins,
            "DLSS replay lean: with DCS's targets unchanged most replays reuse them, a bind in between reads them again; "
            "nothing is reused with the key off, with RtLeanOff 8192, or without the guard (counted unwatched)");
      Check(ov.rv.om == ov.kept && ov.rv.omDiff == 0 && o1.rv.om == 0 && legacy.rv.om == 0,
            "DLSS replay lean + ReplayVerify: every reuse read again, 0 differ");

      // B. Everything that can change the output merger, between two replays of one pass.
      SetSmallRtOff(kOn);
      struct Ev {
        const char* what;
        int expect;  // 0: the targets read again, 1: still reused (and right), 2: unwatched from here on, 3: the bypass, 4: 0 or 2 (d3d11 rewrites
                     // the table at some swaps)
        std::function<void()> fn;
      };
      using OmFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*);
      ID3D11ShaderResourceView* const srvs[2] = {srv2, dsrv2};
      ID3D11ShaderResourceView* const noSrv[2] = {};
      const std::vector<Ev> evs = {
          {"OMSetRenderTargets, another target", 0, [&] { c->OMSetRenderTargets(1, &sc.rtv, sc.dsv); }},
          {"OMSetRenderTargets, none", 0, [&] { c->OMSetRenderTargets(0, nullptr, nullptr); }},
          {"OMSetRenderTargetsAndUnorderedAccessViews, a UAV added", 0,
           [&] { c->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, nullptr, nullptr, 1, 1, &sc.uav, nullptr); }},
          {"ClearState", 0, [&] { c->ClearState(); }},
          {"ExecuteCommandList(FALSE)", 0, [&] { c->ExecuteCommandList(cl, FALSE); }},
          {"ExecuteCommandList(TRUE)", 0, [&] { c->ExecuteCommandList(cl, TRUE); }},
          {"SwapDeviceContextState", 4, [&] { c1->SwapDeviceContextState(cst, nullptr); }},
          {"SwapDeviceContextState there and back", 4,
           [&] {
             ID3DDeviceContextState* prev = nullptr;
             c1->SwapDeviceContextState(cst, &prev);
             c1->SwapDeviceContextState(prev, nullptr);
             if (prev) prev->Release();
           }},
          {"CSSetUnorderedAccessViews, the target's texture", 0, [&] { c->CSSetUnorderedAccessViews(0, 1, &uav2, nullptr); }},
          {"SetMultithreadProtected (d3d11 rewrites the table)", 2, [&] { mt->SetMultithreadProtected(TRUE), mt->SetMultithreadProtected(FALSE); }},
          {"the target and depth as VS resources", 1, [&] { c->VSSetShaderResources(4, 2, srvs); }},
          {"the target and depth as HS resources", 1, [&] { c->HSSetShaderResources(4, 2, srvs); }},
          {"the target and depth as DS resources", 1, [&] { c->DSSetShaderResources(4, 2, srvs); }},
          {"the target and depth as GS resources", 1, [&] { c->GSSetShaderResources(4, 2, srvs); }},
          {"the target and depth as PS resources", 1, [&] { c->PSSetShaderResources(4, 2, srvs); }},
          {"the target and depth as CS resources", 1, [&] { c->CSSetShaderResources(4, 2, srvs); }},
          {"a copy out of the target, a clear, Flush", 1,
           [&] {
             const float z[4] = {};
             c->ClearRenderTargetView(rtv2, z);
             c->CopyResource(sc.rt, rt2);
             c->Flush();
           }},
          {"d3d11's own OMSetRenderTargets past the table (the assumed case)", 3,
           [&] { reinterpret_cast<OmFn>(fd::g_omOrig)(c, 1, &sc.rtv, sc.dsv); }},
      };
      dmask::g_masksOn = true;
      Scene s2 = sc;
      s2.rtv = rtv2, s2.dsv = dsv2;
      std::string badEv;
      int evOk = 0;
      for (int verify = 0; verify < 2; ++verify)
        for (size_t i = 0; i < evs.size(); ++i) {
          const Ev& e = evs[i];
          if (e.expect == 3 && !verify) continue;  // assumed: only ReplayVerify sees it
          fd::g_s.frame = 9300 + i;
          fd::MaskRelease();
          dmask::g_replayLean = true, dmask::g_replayVerify = verify != 0, dmask::g_census = true;
          c->ClearState();
          c->RSSetViewports(1, &vp), c->RSSetScissorRects(1, &scis), c->RSSetState(sc.rs);
          const ULONG r0[4] = {Refs(rtv2), Refs(dsv2), Refs(sc.rtv), Refs(sc.dsv)};
          const dmask::ReplayVerifyCounts v0 = dmask::ReplayVerifyNow();
          Boundary(tp, true);
          const uint64_t un0 = CenSum(dmask::kCfKeptUnwatched);
          Bind(c, s2, sc.transparent[0]);
          const ULONG bound[2] = {Refs(rtv2), Refs(dsv2)};
          bool kept = false;
          auto replay = [&] {
            fd::g_mkKind = dmask::kRkEmitter, fd::g_mkDepthNext = false;
            const bool began = fd::MaskReplayBeginSeh();
            kept = began && fd::g_mkSaved.omKept;
            if (began) fd::MaskReplayEndSeh();
            return began;
          };
          const bool first = replay() && !kept, second = replay() && kept;
          const bool held = Refs(rtv2) == bound[0] + 2 && Refs(dsv2) == bound[1] + 1 && fd::g_mkKeep.have;  // kept, MaskTarget
          e.fn();
          Snap a, b;
          a.Take(c);
          const dmask::ReplayVerifyCounts vb = dmask::ReplayVerifyNow();
          replay();
          const bool k1 = kept;
          const uint64_t diffs = (dmask::ReplayVerifyNow() - vb).omDiff;
          b.Take(c);
          const bool state = a.SameAs(b);
          const bool stillBound = a.rtv[0] == rtv2 && a.dsv == dsv2;
          a.Free(), b.Free();
          const bool unwatched = CenSum(dmask::kCfKeptUnwatched) > un0;
          // and the pass goes on: a fresh read is kept again while the entries are watched
          c->OMSetRenderTargets(1, &rtv2, dsv2);
          const bool again = replay() && !kept && replay() && kept;
          Boundary(tp, false);
          const bool clean = SavedSlotsNull() && vt[csUav] != reinterpret_cast<void*>(&fd::MkCsUavHook);
          ID3D11UnorderedAccessView* noUav = nullptr;
          c->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
          c->PSSetShaderResources(4, 2, noSrv);
          c->ClearState();
          fd::MaskRelease();
          sfilt::GuardTick(false, c);  // the worker's second (SetMultithreadProtected took the guard's entries too)
          const bool refs = Refs(rtv2) == r0[0] && Refs(dsv2) == r0[1] && Refs(sc.rtv) == r0[2] && Refs(sc.dsv) == r0[3];
          const dmask::ReplayVerifyCounts v = dmask::ReplayVerifyNow() - v0;
          bool ok = first && second && held && state && clean && refs;
          if (e.expect == 0) ok = ok && !k1 && !unwatched && again && v.omDiff == 0;
          if (e.expect == 1) ok = ok && k1 && stillBound && again && v.omDiff == 0;
          if (e.expect == 2) ok = ok && !k1 && unwatched && !again && v.omDiff == 0;
          if (e.expect == 4) ok = ok && !k1 && again != unwatched && v.omDiff == 0;
          if (e.expect == 3) ok = ok && !k1 && diffs == 1 && v.omDiff == 1 && again;
          if (ok) ++evOk;
          else
            badEv += std::string("\n    ") + e.what + (verify ? " (verify)" : "") + ": first " + std::to_string(first) + " second " +
                     std::to_string(second) + " held " + std::to_string(held) + " kept after " + std::to_string(k1) + " state " +
                     std::to_string(state) + " bound " + std::to_string(stillBound) + " unwatched " + std::to_string(unwatched) +
                     " again " + std::to_string(again) + " clean " + std::to_string(clean) + " refs " + std::to_string(refs) +
                     " differ " + std::to_string(v.omDiff);
        }
      const int evAll = static_cast<int>(evs.size()) * 2 - 1;
      printf("  replay lean events between two replays: %d of %d as expected%s\n", evOk, evAll, badEv.c_str());
      Check(evOk == evAll,
            "DLSS replay lean, between two replays of a pass: OMSetRenderTargets, OMSetRenderTargetsAndUnorderedAccessViews, "
            "ClearState, ExecuteCommandList (both flags), SwapDeviceContextState and a compute UAV of the target make the next "
            "replay read the targets; a table rewrite ends the reuse for the pass; the target and depth bound as resources of "
            "any stage, copies, clears and Flush leave them bound and reused; a bind past the table is counted by "
            "ReplayVerify and put right; DCS's state and every reference as before each time");

      // C. The pass's edges: a nested pass of another kind, the key turned off inside the pass, another program's entry
      // in CSSetUnorderedAccessViews, asub_grid.h's own hook there.
      dmask::g_replayLean = true, dmask::g_replayVerify = false, dmask::g_census = false;
      c->RSSetViewports(1, &vp), c->RSSetScissorRects(1, &scis), c->RSSetState(sc.rs);
      bool kept = false;
      auto replay = [&] {
        fd::g_mkKind = dmask::kRkEmitter, fd::g_mkDepthNext = false;
        const bool began = fd::MaskReplayBeginSeh();
        kept = began && fd::g_mkSaved.omKept;
        if (began) fd::MaskReplayEndSeh();
        return began;
      };
      const ULONG rr = Refs(rtv2);
      Boundary(tp, true);
      Bind(c, s2, sc.transparent[0]);
      bool ok = replay() && !kept && replay() && kept;
      fd::MaskBoundary(&gp, true, plod::kGBuffer);
      const bool nested = ok && !fd::g_mkKeep.have && replay() && !kept && replay() && kept;
      dmask::g_replayLean = false;
      const bool off = replay() && !kept && !fd::g_mkKeep.have;
      dmask::g_replayLean = true;
      const bool on = replay() && !kept && replay() && kept;
      Boundary(tp, false);
      void* const csOrig = vt[csUav];
      void* const asub = d3ds::g_csUavHook;
      d3ds::WriteTablePointer(&vt[csUav], reinterpret_cast<void*>(&fd::OmHook));  // (never called: an entry not d3d11's)
      Boundary(tp, true);
      ok = replay() && !kept && replay() && !kept && vt[csUav] == reinterpret_cast<void*>(&fd::OmHook);
      Boundary(tp, false);
      const bool foreign = ok && vt[csUav] == reinterpret_cast<void*>(&fd::OmHook);
      d3ds::WriteTablePointer(&vt[csUav], asub);  // (never called either)
      Boundary(tp, true);
      ok = asub && replay() && !kept && replay() && kept && vt[csUav] == asub && !fd::g_mkCsUavIn;
      d3ds::OmTouched();  // what that hook does after its call
      ok = ok && replay() && !kept;
      Boundary(tp, false);
      const bool co = ok && vt[csUav] == asub;
      d3ds::WriteTablePointer(&vt[csUav], csOrig);
      dmask::g_replayLean = false;
      c->ClearState();
      fd::MaskRelease();
      const bool refs = Refs(rtv2) == rr && SavedSlotsNull();
      printf("  replay lean edges: nested pass %d, key off %d on %d, foreign entry %d, asub's hook %d, refs %d\n", nested, off, on, foreign,
             co, refs);
      Check(nested && off && on && foreign && co && refs,
            "DLSS replay lean: any pass boundary and the key turned off drop the kept targets; a CSSetUnorderedAccessViews entry "
            "that is neither d3d11's nor asub_grid.h's is left alone and nothing is reused; asub_grid.h's hook is used as it is");
    }
  }
  g_quietOm = false;
  dmask::g_replayLean = false, dmask::g_replayVerify = false, dmask::g_census = false;
  g_smallRtOff = small0;
  sc.Free();
  CloseWarp();
}

// ==== 1c. [DLSS] ClassifyLazy and ReplayPsReuse =====================================================================
// The lazy classification against the whole signature's, over every combination of the fields the predicates see (pure).
struct FakeSigReader {
  dmask::AlphaDrawSig s;  // what is bound (t0 too with GS + HS, which the full signature then leaves out)
  int n[7] = {};
  bool Gs() { return ++n[0], s.gs; }
  bool Hs() { return ++n[1], s.hs; }
  bool Layout() { return ++n[2], s.inputLayout; }
  int Topology() { return ++n[3], s.topology; }
  uint32_t Stride0() { return ++n[4], s.stride0; }
  bool T0Structured() { return ++n[5], s.vsT0Structured; }
  uint32_t T0Stride() { return ++n[6], s.vsT0Stride; }
  int Reads() const { return n[0] + n[1] + n[2] + n[3] + n[4] + n[5] + n[6]; }
  bool Once() const {
    for (int k : n)
      if (k > 1) return false;
    return n[5] + n[6] <= 1;  // one t0 read
  }
};
void ClassifyLazyPure() {
  printf("-- DLSS masks: [DLSS] ClassifyLazy against the whole signature (pure) --\n");
  const int topos[] = {0, 1, 2, 3, 4, 5, 10, 11, 12, 13, 33, 34, 35, 64};
  const uint32_t strides[] = {0, 1, 12, 32, 35, 36, 37, 60, 64, 76};
  const uint32_t counts[] = {0, 1, 2, 3, 4, 5, 6, 100000};
  const fd::T0Shape t0s[] = {{false, 0}, {true, 4}, {true, 16}, {true, 63}, {true, 64}, {true, 65}, {true, 84}, {true, 136}};
  uint64_t cases = 0, classDiff = 0, flameDiff = 0, twice = 0, reads = 0, seen[4] = {}, flames = 0;
  for (int bits = 0; bits < 8; ++bits)
    for (int topo : topos)
      for (uint32_t stride : strides)
        for (const fd::T0Shape& t : t0s) {
          dmask::AlphaDrawSig bound;
          bound.gs = (bits & 1) != 0, bound.hs = (bits & 2) != 0, bound.inputLayout = (bits & 4) != 0;
          bound.topology = topo, bound.stride0 = stride, bound.vsT0Structured = t.structured, bound.vsT0Stride = t.stride;
          dmask::AlphaDrawSig full = bound;  // as AlphaDrawSigNow: no t0 read with GS + HS
          if (full.gs && full.hs) full.vsT0Structured = false, full.vsT0Stride = 0;
          for (int kind : {dmask::kBkPremult, dmask::kBkAlpha})
            for (bool plain : {false, true})
              for (uint32_t count : counts) {
                full.kind = kind;
                FakeSigReader r{bound};
                const int want = dmask::FullAlphaClass(plain, count, full), got = dmask::LazyAlphaClass(kind, plain, count, r);
                ++cases, classDiff += want != got, twice += !r.Once(), reads += static_cast<uint64_t>(r.Reads());
                ++seen[want + 1];
              }
          full.kind = dmask::kBkOver;
          FakeSigReader r{bound};
          const bool want = dmask::IsMissileFlame(full);
          flameDiff += want != dmask::LazyMissileFlame(r), twice += !r.Once(), flames += want;
        }
  printf("  %llu shapes: compose %llu, world %llu, attached %llu, unknown %llu, flames %llu; class differs %llu, flame differs "
         "%llu, a field read twice %llu; %.2f reads per shape (whole signature 5 or 6)\n",
         (unsigned long long)cases, (unsigned long long)seen[0], (unsigned long long)seen[1], (unsigned long long)seen[2],
         (unsigned long long)seen[3], (unsigned long long)flames, (unsigned long long)classDiff, (unsigned long long)flameDiff,
         (unsigned long long)twice, static_cast<double>(reads) / static_cast<double>(cases));
  Check(classDiff == 0 && flameDiff == 0 && twice == 0 && seen[0] && seen[1] && seen[2] && seen[3] && flames,
        "DLSS lazy classes: every combination of GS, HS, layout, topology, stride, t0, blend kind, draw kind and count gives "
        "the whole signature's compose / world / attached / unknown / missile flame, each field read at most once");
}

// The split filter live on the rig's context as in DCS (its setter hooks in the table, its shadow in use), without
// dx11backend's call sites. After LeanGuard (the hook slots).
struct FilterLive {
  sfilt::Ctx* ctx0 = sfilt::g_ctx.load();
  sfilt::Ctx* live0 = sfilt::g_live.load();
  uint32_t active0 = sfilt::g_active;
  bool on = false;
  FilterLive() {
    sfilt::g_active = sfilt::kDefaultOps;
    sfilt::g_ctx = reinterpret_cast<sfilt::Ctx*>(g_rig.c);
    on = sfilt::HookTable();
    sfilt::g_sh.ForgetAll();
    if (on) sfilt::g_live = sfilt::g_ctx.load();
  }
  ~FilterLive() {
    sfilt::g_live = live0;
    sfilt::UnhookTable();
    sfilt::g_active = active0;
    sfilt::g_ctx = ctx0;
    sfilt::g_sh.ForgetAll();
  }
};
// DCS's pixel shader through a patched call site (the filter: an equal bind is left out), not through the table.
void SitePs(ID3D11DeviceContext* c, ID3D11PixelShader* ps) {
  sfilt::F_PSSetShader(reinterpret_cast<sfilt::Ctx*>(c), ps, nullptr, 0);
}
using PsFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11PixelShader*, ID3D11ClassInstance* const*, UINT);
PsFn g_psUnder = nullptr;
void STDMETHODCALLTYPE ForeignPs(ID3D11DeviceContext* c, ID3D11PixelShader* ps, ID3D11ClassInstance* const* ci, UINT n) {
  g_psUnder(c, ps, ci, n);
}

void MaskLean2Harness() {
  printf("-- DLSS masks: [DLSS] ClassifyLazy + ReplayPsReuse through the real draw hooks (WARP) --\n");
  subvar::NoWrap noWrap;
  if (!OpenWarp()) {
    QvSkip("DLSS mask lean 2: no WARP device\n");
    return;
  }
  ID3D11Device* dev = g_rig.dev;
  ID3D11DeviceContext* c = g_rig.c;
  Scene sc;
  if (!drep::Compile() || fd::g_armTable || fd::g_mkPass || fd::g_drawArmed || fd::ForeignTableHooks() || !sc.Make()) {
    Check(false, "DLSS mask lean 2: the shaders and the scene, no in-pass arm held when it starts");
    sc.Free();
    CloseWarp();
    return;
  }
  const uint32_t small0 = g_smallRtOff.load();
  {
    FdSaved saved;
    fd::g_s.dev = dev, fd::g_s.ctx = c, fd::g_s.hmdOrd = 0;
    fd::g_mkBroken = false, fd::g_mkFailLogs = 0;
    fd::MaskRelease();
    dmask::g_emOn = true, dmask::g_fxOn = true, dmask::g_pmThr = 25, dmask::g_glThr = 10, dmask::g_instr = false;
    FakePass tp("TransparentPass"), cp("TransparentCockpitPass");
    const D3D11_VIEWPORT vp{0.f, 0.f, static_cast<float>(kRw), static_cast<float>(kRh), 0.f, 1.f};
    const D3D11_RECT scis{0, 0, kRw, kRh};
    void** const vt = *reinterpret_cast<void***>(c);

    // A. Whole frames: every shape (compose, LERX, flame, vapour, world cluster, model, unknown, glass), ReplayLean on.
    struct Out {
      std::vector<uint16_t> img, em;
      std::vector<uint32_t> depth, pm;
      std::vector<uint8_t> gm;
      uint64_t n[4] = {}, cls[3] = {}, reused = 0, unproven = 0, lazy = 0, lazyReads = 0;
      dmask::ReplayVerifyCounts rv;
      DrawCheck ck;
      bool clean = true;
      std::vector<ULONG> refs;
    };
    auto run = [&](bool lazy, bool ps, bool verify, bool legacy, uint32_t rtOff, uint64_t f0) {
      Out o;
      SetSmallRtOff(rtOff);
      dmask::g_replayLean = true, dmask::g_census = true, dmask::g_instr = true, dmask::g_replayLegacy = legacy;
      dmask::g_classifyLazy = lazy, dmask::g_replayPsReuse = ps, dmask::g_replayVerify = verify;
      fd::MaskRelease();
      fd::g_mkBroken = false;
      std::atomic<uint64_t>* const ctr[4] = {&dmask::g_lmDraws, &dmask::g_pmDraws, &dmask::g_pmDepthDraws, &dmask::g_gmDraws};
      for (int i = 0; i < 4; ++i) o.n[i] = 0 - ctr[i]->load();
      for (int i = 0; i < 3; ++i) o.cls[i] = 0 - dmask::g_pmClass[i].load();
      const uint64_t re = CenSum(dmask::kCfPsReused), un = CenSum(dmask::kCfPsUnproven), l0 = dmask::g_lazyDraws.load(),
                     lr = dmask::g_lazyReads.load();
      const dmask::ReplayVerifyCounts r0 = dmask::ReplayVerifyNow();
      for (uint64_t k = 0; k < 3; ++k) {
        fd::g_s.frame = f0 + k;
        dmask::g_masksOn = true;
        const float clear[4] = {0.05f, 0.1f, 0.15f, 1.f};
        c->ClearRenderTargetView(sc.rtv, clear);
        c->ClearDepthStencilView(sc.dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.f, 0);
        c->RSSetViewports(1, &vp), c->RSSetScissorRects(1, &scis), c->RSSetState(sc.rs);
        Bind(c, sc, sc.opaque);
        c->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
        c->OMSetDepthStencilState(sc.dssOpaque, 0);
        c->Draw(6, 0);
        g_quietOm = true;
        for (FakePass* p : {&tp, &cp}) {
          int hold = 0;
          Boundary(*p, true);
          for (int twice = 0; twice < 2; ++twice)
            for (const Draw& dr : p == &tp ? sc.transparent : sc.cockpit) {
              g_psAtSite = twice != 0 && sfilt::Live();
              DrawChecked(c, sc, dr, &o.ck, &hold);
            }
          g_psAtSite = false;
          Boundary(*p, false);
          o.clean = o.clean && SavedSlotsNull() && !fd::g_mkSaved.ps && !fd::g_mkSaved.psKept;
        }
        g_quietOm = false;
        c->OMSetRenderTargets(0, nullptr, nullptr);
      }
      for (int i = 0; i < 4; ++i) o.n[i] += ctr[i]->load();
      for (int i = 0; i < 3; ++i) o.cls[i] += dmask::g_pmClass[i].load();
      o.reused = CenSum(dmask::kCfPsReused) - re, o.unproven = CenSum(dmask::kCfPsUnproven) - un;
      o.lazy = dmask::g_lazyDraws.load() - l0, o.lazyReads = dmask::g_lazyReads.load() - lr;
      o.rv = dmask::ReplayVerifyNow() - r0;
      dmask::g_replayLean = false, dmask::g_replayVerify = false, dmask::g_census = false, dmask::g_instr = false;
      dmask::g_classifyLazy = false, dmask::g_replayPsReuse = false, dmask::g_replayLegacy = false;
      o.img = ReadTex<uint16_t>(sc.rt, kRw, kRh, 4);
      o.depth = ReadTex<uint32_t>(sc.dsTex, kRw, kRh, 2);
      if (fd::g_lmMask.tex[0]) o.em = ReadTex<uint16_t>(fd::g_lmMask.tex[0], kRw, kRh, 2);
      if (fd::g_pmMask.tex[0]) o.pm = ReadTex<uint32_t>(fd::g_pmMask.tex[0], kRw, kRh, 1);
      if (fd::g_gmMask.tex[0]) o.gm = ReadTex<uint8_t>(fd::g_gmMask.tex[0], kRw, kRh, 1);
      fd::MaskClsCacheRelease();
      for (IUnknown* p : sc.own) o.refs.push_back(Refs(p));
      return o;
    };
    auto same = [](const Out& x, const Out& y) {
      return !x.em.empty() && !x.pm.empty() && !x.gm.empty() && x.img == y.img && x.depth == y.depth && x.em == y.em &&
             x.pm == y.pm && x.gm == y.gm && !memcmp(x.n, y.n, sizeof x.n) && !memcmp(x.cls, y.cls, sizeof x.cls) &&
             x.n[0] && x.n[1] && x.n[3] && x.cls[0] && x.cls[1] && x.cls[2] && x.refs == y.refs;
    };
    auto good = [](const Out& x) { return x.ck.stateSame && x.ck.refsBalanced && x.ck.rtvHoldOk && x.clean; };
    const uint32_t kOn = kRtLeanOffDefault, kOff = kRtLeanOffDefault | kSr3MaskReplay;
    LeanGuard guard;
    const Out noFilter = run(true, true, true, false, kOn, 9500);  // the split filter off (its key, the kill switch)
    {
      FilterLive live;
      Check(guard.on && live.on && sfilt::Live(), "DLSS mask lean 2: the split filter live on the context, as in DCS");
      const Out o0 = run(false, false, false, false, kOn, 9510), lz = run(true, false, false, false, kOn, 9520),
                ps = run(false, true, false, false, kOn, 9530), both = run(true, true, false, false, kOn, 9540),
                ver = run(true, true, true, false, kOn, 9550), leg = run(true, true, true, true, kOn, 9560),
                off = run(false, true, true, false, kOff, 9570);
      const Out* const all[] = {&lz, &ps, &both, &ver, &leg, &off, &noFilter};
      bool eq = true, ok = good(o0);
      std::string bad = o0.ck.bad;
      for (const Out* o : all) eq = eq && same(o0, *o), ok = ok && good(*o), bad += o->ck.bad;
      printf("  mask lean 2 frames: same as both keys 0: lazy %d ps %d both %d verify %d legacy %d 8192 %d no filter %d; lazy draws "
             "%llu (%.2f reads each); ps reused %llu unproven %llu (key 0: %llu; no filter: %llu / %llu); verify %llu classes "
             "%llu differ, %llu shaders %llu differ%s\n",
             same(o0, lz), same(o0, ps), same(o0, both), same(o0, ver), same(o0, leg), same(o0, off), same(o0, noFilter),
             (unsigned long long)lz.lazy, lz.lazy ? double(lz.lazyReads) / double(lz.lazy) : 0.0, (unsigned long long)ps.reused,
             (unsigned long long)ps.unproven, (unsigned long long)o0.reused, (unsigned long long)noFilter.reused,
             (unsigned long long)noFilter.unproven, (unsigned long long)ver.rv.cls, (unsigned long long)ver.rv.clsDiff,
             (unsigned long long)ver.rv.psTake, (unsigned long long)ver.rv.psTakeDiff, bad.c_str());
      Check(eq, "DLSS mask lean 2: ClassifyLazy, ReplayPsReuse, both, both + ReplayVerify, with ReplayLegacy, with RtLeanOff 8192 "
                "and without the split filter give the old path's image, depth, masks, classes, replays and reference counts");
      Check(ok, "DLSS mask lean 2: DCS's whole state after every draw is what it bound and every reference is balanced, "
                "nothing kept in the save block after each pass");
      Check(o0.lazy == 0 && lz.lazy > 0 && both.lazy == lz.lazy && leg.lazy == 0 && ver.rv.cls == ver.lazy && ver.rv.clsDiff == 0 &&
                lz.lazyReads < 4 * lz.lazy,
            "DLSS lazy classes: used with the key only, never with ReplayLegacy, fewer state reads than the whole signature, "
            "every decision compared under ReplayVerify, 0 differ");
      Check(o0.reused == 0 && ps.reused > 0 && ps.unproven == 0 && both.reused == ps.reused && ver.rv.psTake == ver.reused &&
                ver.reused == ps.reused && ver.rv.psTakeDiff == 0 && leg.reused == 0 && off.reused == 0 && noFilter.reused == 0 &&
                noFilter.unproven > 0,
            "DLSS pixel shader reuse: engaged with the key while the filter is live, never with ReplayLegacy, RtLeanOff 8192 "
            "or the filter off (counted unproven), every reuse compared under ReplayVerify, 0 differ");

      // B. Everything that can change the pixel shader, between two replays of one pass.
      SetSmallRtOff(kOn);
      ID3D11DeviceContext1* c1 = nullptr;
      ID3D11Multithread* mt = nullptr;
      ID3DDeviceContextState* cst = nullptr;
      ID3D11DeviceContext* def = nullptr;
      ID3D11CommandList* cl = nullptr;
      c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1)), sc.Keep(c1);
      c->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&mt)), sc.Keep(mt);
      ID3D11Device1* d1 = nullptr;
      if (SUCCEEDED(dev->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&d1)))) {
        D3D_FEATURE_LEVEL f = dev->GetFeatureLevel();
        d1->CreateDeviceContextState(0, &f, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device1), nullptr, &cst), sc.Keep(cst);
        d1->Release();
      }
      dev->CreateDeferredContext(0, &def), sc.Keep(def);
      if (def) def->PSSetShader(sc.opaquePs, nullptr, 0), def->FinishCommandList(FALSE, &cl), sc.Keep(cl);
      ID3DBlob* blob = sc.Blob(kGlowPs, "ps_5_0");
      auto mkPs = [&] {
        ID3D11PixelShader* p = nullptr;
        if (blob) dev->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &p);
        return p;
      };
      const int psSlot = DcsQv_ContextSlot("PSSetShader");
      enum Want { kReuse, kRead, kBypass };
      struct Ev {
        const char* what;
        Want want;  // kReuse: the shadow again (and right); kRead: the getter; kBypass: only ReplayVerify sees it
        std::function<void()> fn;
        std::function<void()> undo;
      };
      ID3D11PixelShader* gone = nullptr;
      const std::vector<Ev> evs = {
          {"nothing", kReuse, [] {}, {}},
          {"PSSetShader, another shader a getter returned before", kReuse, [&] { c->PSSetShader(sc.flamePs, nullptr, 0); }, {}},
          {"PSSetShader at a filter site, the same", kReuse, [&] { SitePs(c, sc.flamePs); }, {}},
          {"PSSetShader, a shader no getter returned yet", kRead, [&] { c->PSSetShader(sc.vapourPs, nullptr, 0); }, {}},
          {"PSSetShader at a filter site, a shader no getter returned yet", kRead, [&] { SitePs(c, sc.alphaPs); }, {}},
          {"PSSetShader, none", kReuse, [&] { c->PSSetShader(nullptr, nullptr, 0); }, {}},
          {"the shadow unknown (what the hook notes for class instances: WARP refuses them)", kRead,
           [&] { c->PSSetShader(sc.flamePs, nullptr, 0), sfilt::g_sh.ps = sfilt::kUnknown; }, {}},
          {"ClearState", kRead, [&] { c->ClearState(); }, {}},
          {"ExecuteCommandList(FALSE)", kRead, [&] { c->ExecuteCommandList(cl, FALSE); }, {}},
          {"ExecuteCommandList(TRUE)", kRead, [&] { c->ExecuteCommandList(cl, TRUE); }, {}},
          {"SwapDeviceContextState there and back", kRead,
           [&] {
             ID3DDeviceContextState* prev = nullptr;
             c1->SwapDeviceContextState(cst, &prev);
             c1->SwapDeviceContextState(prev, nullptr);
             if (prev) prev->Release();
           },
           {}},
          {"SetMultithreadProtected (d3d11 rewrites the table), then a bind no hook sees", kRead,
           [&] { mt->SetMultithreadProtected(TRUE), mt->SetMultithreadProtected(FALSE), c->PSSetShader(sc.flamePs, nullptr, 0); }, {}},
          {"another program's hook over PSSetShader", kRead,
           [&] {
             g_psUnder = reinterpret_cast<PsFn>(vt[psSlot]);
             d3ds::WriteTablePointer(&vt[psSlot], reinterpret_cast<void*>(&ForeignPs));
             c->PSSetShader(sc.flamePs, nullptr, 0);
           },
           [&] { d3ds::WriteTablePointer(&vt[psSlot], reinterpret_cast<void*>(g_psUnder)); }},
          {"a shader bound past the table, the recorded one destroyed", kRead,
           [&] {
             gone = mkPs();
             c->PSSetShader(gone, nullptr, 0);
             reinterpret_cast<PsFn>(sfilt::g_orig[sfilt::kPS])(c, sc.flamePs, nullptr, 0);
             if (gone) gone->Release();  // the shadow names freed memory now: never touched
           },
           {}},
          {"a shader bound past the table (the assumed case)", kBypass,
           [&] { reinterpret_cast<PsFn>(sfilt::g_orig[sfilt::kPS])(c, sc.flamePs, nullptr, 0); }, {}},
      };
      dmask::g_masksOn = true;
      std::string badEv;
      int evOk = 0, evAll = 0;
      for (int verify = 0; verify < 2; ++verify)
        for (size_t i = 0; i < evs.size(); ++i) {
          const Ev& e = evs[i];
          if (e.want == kBypass && !verify) continue;
          ++evAll;
          fd::g_s.frame = 9600 + i;
          c->ClearState();
          fd::MaskRelease();
          auto psRefs = [&] {
            return std::vector<ULONG>{Refs(sc.glowPs), Refs(sc.flamePs), Refs(sc.vapourPs), Refs(sc.alphaPs), Refs(sc.opaquePs)};
          };
          const std::vector<ULONG> r0 = psRefs();
          dmask::g_replayLean = true, dmask::g_replayPsReuse = true, dmask::g_replayVerify = verify != 0;
          c->RSSetViewports(1, &vp), c->RSSetScissorRects(1, &scis), c->RSSetState(sc.rs);
          const dmask::ReplayVerifyCounts v0 = dmask::ReplayVerifyNow();
          Boundary(tp, true);
          bool kept = false;
          auto replay = [&] {
            fd::g_mkKind = dmask::kRkEmitter, fd::g_mkDepthNext = false;
            const bool began = fd::MaskReplayBeginSeh();
            kept = began && fd::g_mkSaved.psKept;
            if (began) fd::MaskReplayEndSeh();
            return began;
          };
          Bind(c, sc, sc.transparent[7]);  // the flame's shader returned by a getter once
          SitePs(c, sc.flamePs);           // (a site: the filter's hooks back in after an earlier event's rewrite)
          bool pre = replay();
          SitePs(c, sc.glowPs);
          pre = pre && replay() && !kept && replay() && kept;
          e.fn();
          if (!OmIs(c, sc, sc.transparent[0])) {  // a target for the replay (ClearState took DCS's); the shader left as it is
            c->OMSetRenderTargets(1, &sc.rtv, sc.dsv);
            c->RSSetViewports(1, &vp);
          }
          Snap a, b;
          a.Take(c);
          const dmask::ReplayVerifyCounts vb = dmask::ReplayVerifyNow();
          const bool ran = replay(), k1 = kept;
          const uint64_t diffs = (dmask::ReplayVerifyNow() - vb).psTakeDiff;
          b.Take(c);
          const bool state = a.SameAs(b);
          a.Free(), b.Free();
          if (e.undo) e.undo();
          // and the pass goes on: DCS's next bind at a site puts the filter's hooks back and is known again
          SitePs(c, sc.opaquePs), SitePs(c, sc.glowPs);
          const bool again = replay() && replay() && kept;
          Boundary(tp, false);
          const bool clean = SavedSlotsNull() && !fd::g_mkSaved.ps && !fd::g_mkSaved.psKept;
          c->ClearState();
          fd::MaskRelease();
          const bool refs = psRefs() == r0;
          const dmask::ReplayVerifyCounts v = dmask::ReplayVerifyNow() - v0;
          bool good1 = pre && ran && state && again && clean && refs;
          if (e.want == kReuse) good1 = good1 && k1 && v.psTakeDiff == 0;
          if (e.want == kRead) good1 = good1 && !k1 && v.psTakeDiff == 0;
          if (e.want == kBypass) good1 = good1 && !k1 && diffs == 1 && v.psTakeDiff == 1;
          if (verify) good1 = good1 && v.psTake > 0;
          if (good1) ++evOk;
          else
            badEv += std::string("\n    ") + e.what + (verify ? " (verify)" : "") + ": pre " + std::to_string(pre) + " ran " +
                     std::to_string(ran) + " reused " + std::to_string(k1) + " state " + std::to_string(state) + " again " +
                     std::to_string(again) + " clean " + std::to_string(clean) + " refs " + std::to_string(refs) + " differ " +
                     std::to_string(v.psTakeDiff);
        }
      printf("  mask lean 2 events between two replays: %d of %d as expected%s\n", evOk, evAll, badEv.c_str());
      Check(evOk == evAll,
            "DLSS pixel shader reuse, between two replays of a pass: binds at a filter site or through the table, no shader and "
            "our own binds are followed by the shadow; a shader no getter returned yet, a shadow left unknown (class instances), ClearState, "
            "ExecuteCommandList (both flags), SwapDeviceContextState, a table rewrite and a foreign hook read the getter; a "
            "recorded shader that was destroyed is never touched; a bind past the table is counted by ReplayVerify and put "
            "right; DCS's state and every reference as before each time");

      // C. A cached shader DCS released stays alive until a prune, then goes; the next one is read before it is reused.
      dmask::g_replayVerify = false;
      ID3D11PixelShader* p1 = mkPs();
      c->RSSetViewports(1, &vp), c->RSSetScissorRects(1, &scis), c->RSSetState(sc.rs);
      fd::g_s.frame = 9701;
      Boundary(tp, true);
      Bind(c, sc, sc.transparent[0]);
      auto replay = [&](bool* kept) {
        fd::g_mkKind = dmask::kRkEmitter, fd::g_mkDepthNext = false;
        const bool began = fd::MaskReplayBeginSeh();
        *kept = began && fd::g_mkSaved.psKept;
        if (began) fd::MaskReplayEndSeh();
        return began;
      };
      bool k1 = false, k2 = false, k3 = false;
      SitePs(c, p1);
      const bool first = p1 && replay(&k1) && !k1 && replay(&k2) && k2 && Refs(p1) == 2;
      SitePs(c, sc.glowPs);
      if (p1) p1->Release();
      const int held = fd::g_clsPs.n;
      fd::MaskClsCachePrune();
      const bool pruned = fd::g_clsPs.n == held - 1;
      ID3D11PixelShader* p2 = mkPs();  // often at p1's address
      SitePs(c, p2);
      const bool anew = p2 && replay(&k3) && !k3;
      dmask::g_replayPsReuse = false;  // the key turned off inside a pass
      const bool off1 = replay(&k1) && !k1;
      Boundary(tp, false);
      c->ClearState();
      fd::MaskRelease();
      const bool gone2 = fd::g_clsPs.n == 0 && p2 && Refs(p2) == 1;
      printf("  mask lean 2 shader lifetime: read then reused %d, pruned %d (%d held), p2 at p1's address %d read anew %d, key off %d, "
             "released %d\n", first, pruned, held, static_cast<void*>(p2) == static_cast<void*>(p1), anew, off1, gone2);
      Rel(p2), Rel(blob);
      Check(first && pruned && anew && off1 && gone2,
            "DLSS pixel shader reuse: a shader a getter returned is held by the masks' cache, dropped by a prune once DCS "
            "released it, a new shader is read before it is reused, the key off reads again at once, nothing held after "
            "MaskRelease");
    }
  }
  g_quietOm = false, g_psAtSite = false;
  dmask::g_replayLean = false, dmask::g_replayVerify = false, dmask::g_census = false;
  dmask::g_classifyLazy = false, dmask::g_replayPsReuse = false;
  g_smallRtOff = small0;
  sc.Free();
  CloseWarp();
}

// ==== 2. lifecycle with the fake NGX core ============================================================================
int64_t g_now = 0;
int64_t FakeQpc() { return g_now; }
int64_t Qpf() {
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  return f.QuadPart;
}
void Advance(double s) { g_now += static_cast<int64_t>(s * static_cast<double>(Qpf())); }

// One of DCS's DLSS features: its handle, its textures in DCS's formats and the parameter block of its evaluations.
struct QvFeat {
  r130test::FakeHandle h{};
  ID3D11Texture2D *color = nullptr, *depth = nullptr, *mv = nullptr, *out = nullptr;
  BenchParam p;
  uint32_t rw = 0, rh = 0, ow = 0, oh = 0;
  bool Make(uint32_t id, bool focus) {
    h.id = id;
    rw = focus ? 1176 : 604, rh = focus ? 1164 : 596, ow = focus ? 2028 : 1040, oh = focus ? 2004 : 1028;
    color = MakeTex(DXGI_FORMAT_R16G16B16A16_FLOAT, rw, rh, D3D11_BIND_SHADER_RESOURCE, nullptr, 0);
    mv = MakeTex(DXGI_FORMAT_R16G16_FLOAT, rw, rh, D3D11_BIND_SHADER_RESOURCE, nullptr, 0);
    depth = MakeTex(DXGI_FORMAT_R32G8X24_TYPELESS, rw, rh, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, nullptr, 0);
    out = MakeTex(DXGI_FORMAT_R16G16B16A16_FLOAT, ow, oh, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, nullptr, 0);
    if (!color || !mv || !depth || !out) return false;
    p.u["DLSS.Render.Subrect.Dimensions.Width"] = rw;
    p.u["DLSS.Render.Subrect.Dimensions.Height"] = rh;
    for (const char* k : {"DLSS.Input.Color.Subrect.Base.X", "DLSS.Input.Color.Subrect.Base.Y", "DLSS.Input.MV.Subrect.Base.X",
                          "DLSS.Input.MV.Subrect.Base.Y", "DLSS.Input.Depth.Subrect.Base.X", "DLSS.Input.Depth.Subrect.Base.Y",
                          "DLSS.Output.Subrect.Base.X", "DLSS.Output.Subrect.Base.Y"})
      p.u[k] = 0u;
    p.r["Color"] = AsRes(color), p.r["MotionVectors"] = AsRes(mv), p.r["Depth"] = AsRes(depth), p.r["Output"] = AsRes(out);
    p.i["Reset"] = 0;
    p.f["MV.Scale.X"] = 1.f, p.f["MV.Scale.Y"] = 1.f, p.f["Jitter.Offset.X"] = 0.f, p.f["Jitter.Offset.Y"] = 0.f;
    return true;
  }
  // DCS's NVSDK_NGX_D3D11_CreateFeature through the patched fake core (our CreateHook); the creation flags it passed on.
  uint32_t Create(const r130test::Rig& rig, uint32_t flags = 9u) {
    r122test::FakeParam fp;
    r122test::DcsFeature(fp, rw, rh, ow, oh);
    fp.v["DLSS.Feature.Create.Flags"] = flags;  // HDR, depth inverted (as DCS)
    void* outH = nullptr;
    reinterpret_cast<dlssv::CreateFn>(rig.create)(&h, dlssv::kFeatureSuperSampling, &fp, &outH);
    return static_cast<uint32_t>(fp.v["DLSS.Feature.Create.Flags"]);
  }
  // DCS's NVSDK_NGX_D3D11_EvaluateFeature through the patched fake core (EvalHook: Before, NGX, After).
  int Eval(const r130test::Rig& rig) { return reinterpret_cast<dlssv::EvalFn>(rig.eval)(g_rig.c, &h, &p, nullptr); }
  drep::ViewState* Slot() const {
    for (drep::ViewState& v : drep::g_v)
      if (v.handle == &h) return &v;
    return nullptr;
  }
  ULONG TexRefs() const { return Refs(color) + Refs(mv) + Refs(depth) + Refs(out); }
  void Free() {
    Rel(color), Rel(mv), Rel(depth), Rel(out);
    for (drep::Sizes& s : drep::g_sizes)
      if (s.h == &h) s = drep::Sizes{};
  }
};

void Frames(const r130test::Rig& rig, std::vector<QvFeat*> fs, int n, double step = 1.0 / 90) {
  for (int k = 0; k < n; ++k) {
    for (QvFeat* f : fs) f->Eval(rig);
    Advance(step);
  }
}
void TickRc(const dlssv::RepairConfig& rc, bool killed = false, bool autoExposure = false) {
  dlssv::Tick(0, 0, false, killed, false, false, static_cast<int>(dlssv::life::kRuleMinEvals), autoExposure, rc);
}
int SlotsHeld() {
  int n = 0;
  for (const drep::ViewState& v : drep::g_v) n += v.handle != nullptr;
  return n;
}
struct Counts {
  uint64_t applied = drep::g_applied.load(), injected = drep::g_injected.load(), skipped = drep::g_skipped.load(),
           toned = drep::g_toned.load(), missed = drep::g_toneMissed.load(), freed = drep::g_idleFreed.load(),
           evalCalls = static_cast<uint64_t>(r130test::g_evalCalls);
};

void Lifecycle() {
  printf("-- DLSS lifecycle with the fake NGX core: four Quad Views features, mission change, live parts, kill switch, DLSS 5 --\n");
  const r130test::Rig rig = r130test::MakeRig();
  if (!rig.ok()) {
    QvSkip("DLSS lifecycle: no executable memory\n");
    return;
  }
  if (!OpenWarp()) {
    QvSkip("DLSS lifecycle: no WARP device\n");
    return;
  }
  dlssbench::SavedGlobals saved;  // the repair's switches and tuning, put back (and its state released) at the end
  drep::ReleaseAll();
  drep::g_dead = false, drep::g_injDead = false, drep::g_releasePending = false;
  drep::g_testHistoryGap = 0, drep::g_testForceCopy = false, drep::g_testCheeky = nullptr;
  r130test::Fresh(rig);  // the fake core's CreateFeature / EvaluateFeature / ReleaseFeature, QVFR's log with Quad Views sizes
  dlssv::RefreshSizes();
  LARGE_INTEGER q0;
  QueryPerformanceCounter(&q0);
  g_now = q0.QuadPart;
  drep::g_testQpc = &FakeQpc;
  drep::g_lastEvalQpc = 0;
  using dlssv::RepairConfig;
  RepairConfig rc;
  rc.Set(::dkeys::kEdgeRepair, 1).Set(::dkeys::kEdgeRepairLightMotion, 1);  // as the app writes them; Inject 300, LightMask 1, Particles 0, Glass 0

  // ---- the keys on: the hooks installed once, the parts' flags ----
  StartReportCapture();
  TickRc(rc);
  const std::string onLog = StopReportCapture();
  const void* evalTramp = dlssv::life::g_eval.tramp;
  const bool hooks = dlssv::g_createState.load() == 1 && dlssv::life::g_evalState.load() == 1 && rig.eval[0] == 0xFF && rig.create[0] == 0xFF;
  Check(hooks && drep::g_on.load() && drep::g_injOn.load() && dmask::g_emOn.load() && dmask::g_fxOn.load() && dmask::g_masksCfg.load() &&
            !dmask::g_masksOn.load() && dlssv::g_partsNow.load() == 3 &&
            Has(onLog, "dlss repair: parts running: edge trails on, light motion on, wing vapour off, cockpit glass off") &&
            Has(onLog, "NVSDK_NGX_D3D11_CreateFeature hooked") && Has(onLog, "NVSDK_NGX_D3D11_EvaluateFeature hooked"),
        "DLSS lifecycle: EdgeRepair=1 -> dlssv::Tick hooks CreateFeature and EvaluateFeature of the (fake) NGX core, the "
        "repair and the lights' injection on, the masks configured but not drawn before DLSS evaluates");

  // ---- mission A: P, P, F, F created and evaluated each frame ----
  QvFeat a[4];
  bool made = true;
  for (int i = 0; i < 4; ++i) made = made && a[i].Make(101 + i, i >= 2);
  if (!made) {
    Check(false, "DLSS lifecycle: the features' textures at Quad Views sizes (WARP)");
    for (QvFeat& f : a) f.Free();
    drep::g_testQpc = nullptr;
    CloseWarp();
    return;
  }
  for (QvFeat& f : a) f.Create(rig);
  const bool classes = drep::FindSizes(&a[0].h) && drep::FindSizes(&a[0].h)->cls == dlssv::kPeriph &&
                       drep::FindSizes(&a[3].h) && drep::FindSizes(&a[3].h)->cls == dlssv::kFocus;
  Counts c0;
  StartReportCapture();
  Frames(rig, {&a[0], &a[1], &a[2], &a[3]}, 1);
  TickRc(rc);  // the worker: DLSS evaluates now, the masks are drawn
  const bool lmOnAfterEval = dmask::g_masksOn.load();
  Frames(rig, {&a[0], &a[1], &a[2], &a[3]}, 3);
  const std::string aLog = StopReportCapture();
  bool slotsA = true;
  for (QvFeat& f : a) {
    const drep::ViewState* v = f.Slot();
    slotsA = slotsA && v && v->w == f.rw && v->h == f.rh && v->age[0] && v->age[1] && v->inj && v->dz[0];
  }
  Counts c1;
  printf("  mission A: slots %d, applied %llu, injected %llu, skipped %llu, first-view lines %zu (periphery %zu, focus %zu)\n",
         SlotsHeld(), (unsigned long long)(c1.applied - c0.applied), (unsigned long long)(c1.injected - c0.injected),
         (unsigned long long)(c1.skipped - c0.skipped), Count(aLog, "dlss repair: first view"), Count(aLog, ", periphery): render"),
         Count(aLog, ", focus): render"));
  Check(classes && slotsA && SlotsHeld() == 4 && lmOnAfterEval,
        "DLSS lifecycle: four Quad Views features (604x596 / 1176x1164, RGBA16F, RG16F, R32G8X24) each get their own "
        "slot at their render size with the repair's and the injection's textures; the masks drawn once DLSS evaluates");
  Check(c1.applied - c0.applied == 12 && c1.injected - c0.injected == 16 && c1.skipped == c0.skipped &&
            c1.evalCalls - c0.evalCalls == 16,
        "DLSS lifecycle: 4 frames x 4 views through EvaluateFeature: every evaluation passed to NGX and injected, every "
        "one with history repaired (12), none skipped");
  Check(Count(aLog, "dlss repair: first view") == 4 && Count(aLog, ", periphery): render") == 2 && Count(aLog, ", focus): render") == 2,
        "DLSS lifecycle: one 'first view' line per feature, two periphery and two focus");

  // ---- mission change: new handles, the old idle; their slots freed on the render thread after 2 s ----
  dlssv::life::NoteMissionEvent();
  StartReportCapture();
  TickRc(rc);  // the worker: the summary of the mission that ended
  const std::string sumLog = StopReportCapture();
  Check(Has(sumLog, "dlss repair: summary (mission change): edge trails on, light motion on, wing vapour off, cockpit glass off;"),
        "DLSS lifecycle: a mission change logs the parts' summary (always on)");
  QvFeat b[4];
  for (int i = 0; i < 4; ++i) made = made && b[i].Make(201 + i, i >= 2);
  if (!made) {
    Check(false, "DLSS lifecycle: mission B's textures at Quad Views sizes (WARP)");
    for (QvFeat& f : a) f.Free();
    for (QvFeat& f : b) f.Free();
    drep::g_testQpc = nullptr;
    CloseWarp();
    return;
  }
  for (QvFeat& f : b) f.Create(rig);
  Counts c2;
  StartReportCapture();
  Frames(rig, {&b[0], &b[1], &b[2], &b[3]}, 6, 0.5);  // 3 s with the old features idle (a slow frame each: no history)
  bool aFreed = true;
  for (int i = 0; i < 4; ++i) aFreed = aFreed && !a[i].Slot();
  Frames(rig, {&b[0], &b[1], &b[2], &b[3]}, 2);
  const std::string bLog = StopReportCapture();
  bool slotsB = true;
  for (QvFeat& f : b) slotsB = slotsB && f.Slot() && f.Slot()->age[0];
  Counts c3;
  // The old features' textures: only DCS's own references left once their slots let go of their views.
  ULONG aNow = 0, aBase = 0;
  for (int i = 0; i < 4; ++i) aNow += a[i].TexRefs(), aBase += 4;  // MakeTex: one reference per texture (ours)
  printf("  mission B: old slots freed %d (texture refs %lu, bare %lu), new slots %d, applied %llu, freed by the worker %llu\n", aFreed,
         aNow, aBase, slotsB, (unsigned long long)(c3.applied - c2.applied), (unsigned long long)(c3.freed - c2.freed));
  Check(aFreed && slotsB && SlotsHeld() == 4 && aNow == aBase && c3.freed == c2.freed,
        "DLSS lifecycle: a mission change (new handles, the old never evaluated again) -> the old slots and their views of "
        "DCS's textures are freed by the render thread after 2 s; the new ones keep theirs (the worker freed nothing)");
  Check(c3.applied - c2.applied == 4 && Count(bLog, "dlss repair: first view") == 4,
        "DLSS lifecycle: the new mission's features repair from their second frame of history, each with a 'first view' line again");

  // ---- the menu: no evaluation; the worker frees the rest after 2 s ----
  Advance(3.0);
  StartReportCapture();
  TickRc(rc);
  const std::string menuLog = StopReportCapture();
  ULONG bNow = 0;
  for (QvFeat& f : b) bNow += f.TexRefs();
  Counts c4;
  Check(SlotsHeld() == 0 && c4.freed - c3.freed == 4 && bNow == 16 && !dmask::g_masksOn.load() &&
            Has(menuLog, "dlss repair: masks idle (no DLSS evaluation)"),
        "DLSS lifecycle: the main menu (no evaluation for 3 s) -> the worker frees the four idle slots and stops "
        "drawing the masks (logged)");
  dlssv::life::NoteMissionEvent();
  StartReportCapture();
  TickRc(rc);
  const std::string sum2 = StopReportCapture();
  Check(Has(sum2, "applied=4 skipped=0 injected=32 masks=0/32") && Has(sum2, " freed=4 ") && Has(sum2, " faults=0"),
        "DLSS lifecycle: the next summary counts the mission's work since the last one (applied, injected, masks matched "
        "/ not, the worker's freed slots)");
  for (QvFeat& f : a) f.Free();
  for (QvFeat& f : b) f.Free();

  // ---- the parts toggled live (mission C: one periphery, one focus) ----
  QvFeat cP, cF;
  if (!cP.Make(301, false) || !cF.Make(302, true)) {
    Check(false, "DLSS lifecycle: mission C's textures");
  } else {
    cP.Create(rig), cF.Create(rig);
    RepairConfig all = rc;
    all.Set(::dkeys::kEdgeRepairLightMotion, 1).Set(::dkeys::kEdgeRepairParticles, 25).Set(::dkeys::kEdgeRepairGlass, 10);
    struct Step {
      const char* what;
      RepairConfig rc;
      int parts;
      bool repair, inj, lights;
      int pm, gl;
      int applied, injected;  // over the step's 2 frames x 2 views
      bool ageTex, injTex;
    };
    RepairConfig noEdge = all, noLights = all, noPart = all, noGlass = all;
    noEdge.Set(::dkeys::kEdgeRepair, 0), noLights.Set(::dkeys::kEdgeRepairLightMotion, 0), noPart.Set(::dkeys::kEdgeRepairParticles, 0);
    noGlass.Set(::dkeys::kEdgeRepairGlass, 0);
    const Step steps[] = {
        {"every part on", all, 15, true, true, true, 25, 10, 2, 4, true, true},
        {"EdgeRepair 0", noEdge, 14, false, true, true, 25, 10, 0, 4, false, true},
        {"EdgeRepair 1", all, 15, true, true, true, 25, 10, 2, 4, true, true},
        {"LightMotion 0", noLights, 13, true, true, false, 25, 10, 4, 0, true, true},
        {"LightMotion 1", all, 15, true, true, true, 25, 10, 4, 4, true, true},
        {"Particles 0", noPart, 11, true, true, true, 0, 10, 4, 4, true, true},
        {"Particles 25", all, 15, true, true, true, 25, 10, 4, 4, true, true},
        {"Glass 0", noGlass, 7, true, true, true, 25, 0, 4, 4, true, true},
        {"Glass 10", all, 15, true, true, true, 25, 10, 4, 4, true, true},
    };
    bool allOk = true;
    for (const Step& st : steps) {
      Counts s0;
      StartReportCapture();
      TickRc(st.rc);
      const std::string log = StopReportCapture();
      const bool flags = drep::g_on.load() == st.repair && drep::g_injOn.load() == st.inj && dmask::g_lightOn.load() == st.lights &&
                         dmask::g_pmThr.load() == st.pm && dmask::g_glThr.load() == st.gl && dlssv::g_partsNow.load() == st.parts &&
                         dmask::g_emOn.load() && dmask::g_fxOn.load() && dmask::g_masksCfg.load();
      Frames(rig, {&cP, &cF}, 2);
      Counts s1;
      const drep::ViewState* v = cF.Slot();
      const bool res = v && (v->age[0] != nullptr) == st.ageTex && (v->inj != nullptr) == st.injTex;
      const bool same = dlssv::g_createState.load() == 1 && dlssv::life::g_evalState.load() == 1 && dlssv::life::g_eval.tramp == evalTramp &&
                        !Has(log, "hooked");
      const bool counts = static_cast<int>(s1.applied - s0.applied) == st.applied && static_cast<int>(s1.injected - s0.injected) == st.injected;
      const bool line = Count(log, "dlss repair: parts running:") == 1;
      printf("  live %-14s parts %2d: flags %d, textures %d (age %d inj %d), hooks unchanged %d, applied %llu injected %llu, parts line %d\n",
             st.what, dlssv::g_partsNow.load(), flags, res, v && v->age[0], v && v->inj, same,
             (unsigned long long)(s1.applied - s0.applied), (unsigned long long)(s1.injected - s0.injected), line);
      allOk = allOk && flags && res && same && counts && line;
    }
    Check(allOk,
          "DLSS lifecycle: EdgeRepair, LightMotion, Particles and Glass each toggled live in flight -> only that part's "
          "flags, its textures (the repair's ages released with it, recreated after) and its work change, one 'parts "
          "running' line each, no hook reinstalled, g_masksCfg stays on (no fixation depth reinstall)");
    // ForceAutoExposure: the CreateFeature hook alone; applies to the next creation.
    QvFeat x;
    bool aeOk = x.Make(303, false);
    if (aeOk) {
      StartReportCapture();
      TickRc(all, false, true);
      const uint32_t forced = x.Create(rig);
      TickRc(all, false, false);
      const uint32_t plain = x.Create(rig);
      const std::string aeLog = StopReportCapture();
      aeOk = forced == (9u | dlssv::kNgxCreateAutoExposure) && plain == 9u && !dlssv::g_autoExposure.load() &&
             Has(aeLog, "dlss views: ForceAutoExposure on") && Has(aeLog, "dlss views: ForceAutoExposure off") &&
             Has(aeLog, "(auto exposure forced)") && dlssv::life::g_eval.tramp == evalTramp && dmask::g_masksCfg.load() &&
             dlssv::g_partsNow.load() == 15;
    }
    x.Free();
    Check(aeOk, "DLSS lifecycle: ForceAutoExposure on / off live -> the next creation gets / keeps DCS's flags "
                "(DepthInverted | IsHDR, + AutoExposure while on); the repair's parts and hooks untouched");
    // The kill input (toggle_dlss.flag; the engine kill switch before 0.7.4): evaluations pass through, the state goes,
    // g_masksCfg unchanged; off again: back.
    Counts k0;
    StartReportCapture();
    TickRc(all, true);
    const bool killFlags = !drep::g_on.load() && !drep::g_injOn.load() && !dmask::g_emOn.load() && !dmask::g_fxOn.load() &&
                           !dmask::g_masksOn.load() && dmask::g_masksCfg.load() && dlssv::g_partsNow.load() == 0;
    Frames(rig, {&cP, &cF}, 2);
    Counts k1;
    const bool killPass = k1.applied == k0.applied && k1.injected == k0.injected && k1.evalCalls - k0.evalCalls == 4 &&
                          SlotsHeld() == 0 && cP.TexRefs() == 4 && cF.TexRefs() == 4;
    TickRc(all, false);
    Frames(rig, {&cP, &cF}, 2);
    const std::string killLog = StopReportCapture();
    Counts k2;
    const bool back = drep::g_on.load() && drep::g_injOn.load() && dmask::g_masksCfg.load() && dlssv::g_partsNow.load() == 15 &&
                      k2.applied - k1.applied == 2 && k2.injected - k1.injected == 4 && SlotsHeld() == 2 && !Has(killLog, "hooked");
    printf("  kill switch: flags %d, pass-through and freed %d (texture refs %lu / %lu), back %d\n", killFlags, killPass,
           cP.TexRefs(), cF.TexRefs(), back);
    Check(killFlags && killPass && back,
          "DLSS lifecycle: the DLSS kill input -> evaluations pass through untouched, the repair's state and its views "
          "of DCS's textures freed, g_masksCfg unchanged (no fixation depth reinstall); off again -> the parts run again on "
          "the same hooks");

    // ---- DLSS 5: Cheeky's status block -> the tone pass ----
    RepairConfig rep = rc;
    rep.Set(::dkeys::kEdgeRepairLightMotion, 0);  // the repair alone
    TickRc(rep);
    Frames(rig, {&cP, &cF}, 1);  // history for both
    const uint64_t tick = GetTickCount64();
    const DWORD pid = GetCurrentProcessId();
    const drep::CheekyStatusHead on{drep::kCheekyStatusMagic, 1u, 128u, 2u, tick, pid, 1u | 8u, 0u, 180u};
    drep::CheekyStatusHead stale = on, zero = on, quad = on, nrOff = on;
    stale.publishMs = tick - 2500, zero.nrEvalsPerSec = 0, quad.flags = 1u | 2u | 8u, nrOff.flags = 8u;
    struct Case {
      const char* what;
      const drep::CheekyStatusHead* blk;
      int toned;  // over 2 frames x 2 views (each with history)
    };
    const Case cases[] = {{"no block", nullptr, 0}, {"NR on, fresh, evaluating", &on, 4}, {"stale (2.5 s)", &stale, 0},
                          {"0 evaluations per second", &zero, 0}, {"quad focus", &quad, 2}, {"NR off", &nrOff, 0}};
    bool toneOk = true;
    StartReportCapture();
    for (const Case& cs : cases) {
      if (cs.blk == &stale) stale.publishMs = GetTickCount64() - 2500;
      drep::g_testCheeky = cs.blk;
      Counts t0;
      Frames(rig, {&cP, &cF}, 2);
      Counts t1;
      const int toned = static_cast<int>(t1.toned - t0.toned);
      printf("  DLSS 5 %-26s applied %llu, toned %d, left alone %llu\n", cs.what, (unsigned long long)(t1.applied - t0.applied), toned,
             (unsigned long long)(t1.missed - t0.missed));
      toneOk = toneOk && toned == cs.toned && t1.applied - t0.applied == 4 && t1.missed == t0.missed;
    }
    drep::g_testCheeky = nullptr;
    const std::string toneLog = StopReportCapture();
    Check(toneOk && Has(toneLog, "dlss repair: focus views: DLSS 5 in the output (Cheeky NR on)") &&
              Has(toneLog, "dlss repair: periphery views: DLSS 5 in the output (Cheeky NR on)") &&
              Has(toneLog, "dlss repair: periphery views: DLSS 5 off: the plain repair"),
          "DLSS lifecycle: Cheeky's status block: NR on, fresh and evaluating -> the tone pass on every view; no block, a "
          "stale block, 0 evaluations per second or NR off -> the plain repair; quad focus -> the focus view only "
          "(through EvaluateFeature, the state logged per view class)");
    cP.Free(), cF.Free();
  }

  // ---- everything off: the repair's state released, the masks no longer configured ----
  StartReportCapture();
  TickRc(RepairConfig{});
  const std::string offLog = StopReportCapture();
  Check(!drep::g_on.load() && !drep::g_injOn.load() && !dmask::g_masksCfg.load() && dlssv::g_partsNow.load() == 0 &&
            Has(offLog, "dlss repair: parts running: edge trails off, light motion off, wing vapour off, cockpit glass off"),
        "DLSS lifecycle: every [DLSS] part 0 -> the repair and the injection off, the masks unconfigured (fixation depth "
        "may uninstall), one 'parts running ... off' line");
  drep::g_testQpc = nullptr;
  drep::g_testCheeky = nullptr;
  drep::g_releasePending = false;
  drep::CloseCheekyStatus();
  dlssv::life::ResetForTest();
  r122test::NewGeneration();
  CloseWarp();
}

// ==== 3. the off path equals 0.7.3 ====================================================================================
void OffPath() {
  printf("-- DLSS off path: DCS Control's all-off ini through LoadConfig and TickDlssParts (as 0.7.3) --\n");
  const std::string off = invtest::ReadText(invtest::IniDir() + L"engine_all_off.ini");
  if (off.size() < 200) {
    Check(false, "DLSS off path: app_ini/engine_all_off.ini found");
    return;
  }
  if (g_benchRunningFlag.load()) {
    Check(false, "DLSS off path: no benchmark runs");
    return;
  }
  const r130test::Rig rig = r130test::MakeRig();
  if (!rig.ok()) {
    QvSkip("DLSS off path: no executable memory\n");
    return;
  }
  r130test::Fresh(rig);  // NGX's entries are the fake core's (never the driver's)
  uint8_t create0[16], eval0[15], rel0[15];
  memcpy(create0, rig.create, 16), memcpy(eval0, rig.eval, 15), memcpy(rel0, rig.rel, 15);
  invtest::Saved saved;
  wchar_t tmp[MAX_PATH] = {};
  GetTempPathW(MAX_PATH, tmp);
  g_dir = std::wstring(tmp) + L"qv_dlss_off_" + std::to_wstring(GetCurrentProcessId()) + L"\\";
  CreateDirectoryW(g_dir.c_str(), nullptr);
  const bool blobs0 = drep::g_blobs.load(), partsEver0 = dlssv::g_partsEver.load();
  const int64_t lastEval0 = drep::g_lastEvalQpc.load();
  const uint64_t applied0 = drep::g_applied.load(), injected0 = drep::g_injected.load();
  invtest::WriteIni(off);
  invtest::Load(false);
  const Config def;
  const bool keysDefault = g_cfg.dlss == def.dlss && !g_cfg.dlss.On(dkeys::kEdgeRepair) &&
                           !g_cfg.dlss.On(dkeys::kEdgeRepairLightMotion) && !g_cfg.dlss.On(dkeys::kEdgeRepairParticles) &&
                           !g_cfg.dlss.On(dkeys::kEdgeRepairGlass) && !g_cfg.dlssForceAutoExposure && !g_cfg.dlssInstrument &&
                           !g_cfg.dlssReleaseIdleSets && dlssv::ParsePreset(g_cfg.dlssPeripheryPreset.c_str()) == 0;
  StartReportCapture();
  for (int i = 0; i < 3; ++i) TickDlssParts();  // three worker ticks
  const std::string log = StopReportCapture();
  // DCS evaluates (its call reaches the fake core's own code: nothing of ours in between).
  r122test::FakeParam fp;
  const int evals0 = r130test::g_evalCalls;
  reinterpret_cast<dlssv::EvalFn>(rig.eval)(nullptr, &r130test::g_h[0], &fp, nullptr);
  const bool untouched = !memcmp(create0, rig.create, 16) && !memcmp(eval0, rig.eval, 15) && !memcmp(rel0, rig.rel, 15) &&
                         r130test::g_evalCalls == evals0 + 1 && drep::g_lastEvalQpc.load() == lastEval0;
  const bool noHooks = dlssv::g_createState.load() == 0 && dlssv::g_getSettingState.load() == 0 && dlssv::life::g_evalState.load() == 0 &&
                       dlssv::life::g_releaseState.load() == 0;
  bool noRes = !drep::g_dev && !drep::g_ageCs && !drep::g_injCs && !drep::g_cb && SlotsHeld() == 0 && (blobs0 || !drep::g_blobs.load());
  for (int v = 0; v < 4; ++v)
    noRes = noRes && !fd::g_lmMask.tex[v] && !fd::g_pmMask.tex[v] && !fd::g_gmMask.tex[v] && !dmask::g_viewMasks[v].srv;
  noRes = noRes && !fd::g_lmPs && !fd::g_lmBlend;
  const bool flags = !drep::g_on.load() && !drep::g_injOn.load() && !dmask::g_masksCfg.load() && !dmask::g_masksOn.load() &&
                     !dmask::g_emOn.load() && !dmask::g_fxOn.load() && dlssv::g_partsNow.load() == 0 && !dlssv::g_autoExposure.load() &&
                     drep::g_applied.load() == applied0 && drep::g_injected.load() == injected0 && dlssv::g_partsEver.load() == partsEver0;
  const bool quiet = !Has(log, "dlss");
  printf("  all off: keys default %d, NGX untouched %d, no hooks %d, no resources %d (shaders compiled before: %d), flags %d, "
         "no 'dlss' line %d\n", keysDefault, untouched, noHooks, noRes, blobs0, flags, quiet);
  if (!quiet) printf("    log: %s\n", log.c_str());
  Check(keysDefault && untouched && noHooks,
        "DLSS off path: every [DLSS] key at its default (the app's all-off ini, unchanged since v0.7.3-preview) -> no NGX "
        "hook (CreateFeature, EvaluateFeature, ReleaseFeature, the NvAPI GetSetting: the fake core's code untouched, an "
        "evaluation goes straight to it)");
  Check(noRes && flags,
        "DLSS off path: no repair / injection / mask resource, no shader compiled for them, the masks not configured "
        "(fixation depth not installed for them), nothing counted");
  Check(quiet, "DLSS off path: no 'dlss' log line in three worker ticks (as 0.7.3: no 'dlss repair' / 'dlss masks' line)");
  // 0.7.3's all-on [DLSS] section (presets only, git v0.7.3-preview app_ini/engine_all_on.ini): the CreateFeature hook as
  // 0.7.3 installed it, nothing of the repair.
  r130test::Fresh(rig);
  memcpy(eval0, rig.eval, 15);
  invtest::WriteIni(off + "\n[DLSS]\nPeripheryPreset=K\nFocusPreset=K\nIgnoreDriverPreset=1\n");
  invtest::Load(false);
  StartReportCapture();
  for (int i = 0; i < 3; ++i) TickDlssParts();
  const std::string log073 = StopReportCapture();
  bool onlyViews = true;
  for (size_t at = log073.find("dlss"); at != std::string::npos; at = log073.find("dlss", at + 1))
    onlyViews = onlyViews && log073.compare(at, 11, "dlss views:") == 0;
  const bool repairOff = !drep::g_on.load() && !drep::g_injOn.load() && !dmask::g_masksCfg.load() && dlssv::g_partsNow.load() == 0 &&
                         dlssv::life::g_evalState.load() == 0 && !memcmp(eval0, rig.eval, 15);
  printf("  0.7.3 profile (presets K / K): create hook %d, repair off %d, only 'dlss views' lines %d\n", dlssv::g_createState.load(), repairOff,
         onlyViews);
  Check(dlssv::g_createState.load() == 1 && repairOff && onlyViews && Has(log073, "dlss views: on: periphery preset K, focus K"),
        "DLSS off path: a 0.7.3 profile (PeripheryPreset / FocusPreset K, IgnoreDriverPreset 1, no repair key) -> the "
        "CreateFeature hook and 'dlss views' lines as 0.7.3, no EvaluateFeature hook, no repair, no masks");
  DeleteFileW(invtest::IniPath().c_str());
  RemoveDirectoryW(g_dir.c_str());
  dlssv::life::ResetForTest();
  r122test::NewGeneration();
}

// ==== 4. not engine parts (0.7.4) ====================================================================================
// The worker's own TickDlssParts (worker.inc) with the fake NGX core: the DLSS parts run in PerceptionOnly, keep running
// while the engine is latched off (the collect hook missing, e.g. after a DCS update) or switched off by its key, stop
// and come back with their own kill input (toggle_dlss.flag), and FocusPreset alone installs the CreateFeature hook.
void NotEngine() {
  printf("-- DLSS parts outside the engine: Perception only, the engine latch and key, toggle_dlss.flag, FocusPreset alone --\n");
  const std::string off = invtest::ReadText(invtest::IniDir() + L"engine_all_off.ini");
  const size_t poAt = off.find("PerceptionOnly=0");
  if (off.size() < 200 || poAt == std::string::npos) {
    Check(false, "DLSS not engine: app_ini/engine_all_off.ini found (with PerceptionOnly=0)");
    return;
  }
  if (g_benchRunningFlag.load()) {
    Check(false, "DLSS not engine: no benchmark runs");
    return;
  }
  const r130test::Rig rig = r130test::MakeRig();
  if (!rig.ok()) {
    QvSkip("DLSS not engine: no executable memory\n");
    return;
  }
  dlssbench::SavedGlobals savedRepair;
  invtest::Saved saved;
  const bool collect0 = g_collectMissing.load(), dlssOff0 = g_dlssOff.load();
  wchar_t tmp[MAX_PATH] = {};
  GetTempPathW(MAX_PATH, tmp);
  g_dir = std::wstring(tmp) + L"qv_dlss_noteng_" + std::to_wstring(GetCurrentProcessId()) + L"\\";
  CreateDirectoryW(g_dir.c_str(), nullptr);
  drep::g_dead = false, drep::g_injDead = false;
  g_dlssOff = false;
  r130test::Fresh(rig);
  // The app's DLSS improvements as it writes them (the recommended parts) and DLSS auto exposure.
  const std::string dlssKeys = "\n[DLSS]\nEdgeRepair=1\nEdgeRepairLightMotion=1\nForceAutoExposure=1\n";
  auto running = [] {
    return dlssv::g_createState.load() == 1 && dlssv::life::g_evalState.load() == 1 && drep::g_on.load() && drep::g_injOn.load() &&
           dmask::g_emOn.load() && dmask::g_masksCfg.load() && dlssv::g_partsNow.load() == 3 && dlssv::g_autoExposure.load();
  };

  // ---- 1. Perception only (Engine Optimizations off) ----
  std::string po = off;
  po.replace(poAt, 16, "PerceptionOnly=1");
  invtest::WriteIni(po + dlssKeys);
  invtest::Load(false);
  const bool poCfg = g_perceptionOnly.load() && g_cfg.dlss.On(dkeys::kEdgeRepair) && g_cfg.dlss.On(dkeys::kEdgeRepairLightMotion) &&
                     g_cfg.dlssForceAutoExposure;
  StartReportCapture();
  TickDlssParts();
  const std::string poLog = StopReportCapture();
  const bool poRun = running();
  printf("  perception only: keys kept %d, parts running %d (parts %d, create %d, eval %d)\n", poCfg, poRun,
         dlssv::g_partsNow.load(), dlssv::g_createState.load(), dlssv::life::g_evalState.load());
  Check(poCfg && poRun && Has(poLog, "dlss repair: parts running: edge trails on, light motion on") &&
            Has(poLog, "NVSDK_NGX_D3D11_EvaluateFeature hooked"),
        "DLSS not engine: [General] PerceptionOnly=1 keeps the [DLSS] keys, and the worker's TickDlssParts hooks NGX's "
        "CreateFeature / EvaluateFeature and runs the repair, the lights' injection, the masks' configuration and auto "
        "exposure (DLSS improvements without Engine Optimizations)");

  // ---- 2. the engine latched off for the session (the collect hook missing), and its key ----
  g_perceptionOnly = false;
  invtest::WriteIni(off + dlssKeys);
  invtest::Load(false);
  g_collectMissing = true;
  SetEngineOff(true);  // what the worker does when the collect hook is not installed (worker.inc)
  const bool refused = !ToggleEngine() && g_engineOff.load();
  StartReportCapture();
  TickDlssParts();
  TickDlssParts();
  const std::string latchLog = StopReportCapture();
  const bool latchRun = running() && !Has(latchLog, "parts running");
  g_collectMissing = false;
  SetEngineOff(false);
  const bool keyOff = ToggleEngine() && g_engineOff.load();  // Alt+Shift+F11 / toggle_engine.flag
  TickDlssParts();
  const bool keyRun = keyOff && running();
  const bool keyBack = ToggleEngine() && !g_engineOff.load();
  printf("  engine latched off: refused %d, parts running %d; engine key off: parts running %d, back %d\n", refused, latchRun,
         keyRun, keyBack);
  Check(refused && latchRun,
        "DLSS not engine: the engine latched OFF for the session (collect hook missing: SetEngineOff(true), "
        "g_collectMissing) -> the DLSS parts keep running, nothing switched (before 0.7.4 they went off with the engine)");
  Check(keyRun && keyBack, "DLSS not engine: the engine kill key (ToggleEngine) off -> the DLSS parts keep running");

  // ---- 3. their own kill input: toggle_dlss.flag ----
  const std::wstring flag = g_dir + L"toggle_dlss.flag";
  auto drop = [&flag] {
    if (HANDLE h = CreateFileW(flag.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr); h != INVALID_HANDLE_VALUE)
      CloseHandle(h);
    Sleep(1050);  // the flag is looked at once a second
  };
  StartReportCapture();
  drop();
  TickDlssParts();
  const bool killed = g_dlssOff.load() && GetFileAttributesW(flag.c_str()) == INVALID_FILE_ATTRIBUTES && !drep::g_on.load() &&
                      !drep::g_injOn.load() && !dmask::g_emOn.load() && dmask::g_masksCfg.load() && dlssv::g_partsNow.load() == 0 &&
                      !dlssv::g_autoExposure.load() && dlssv::g_killed.load();
  drop();
  TickDlssParts();
  const std::string flagLog = StopReportCapture();
  const bool back = !g_dlssOff.load() && running() && !dlssv::g_killed.load();
  printf("  toggle_dlss.flag: off %d, back %d\n", killed, back);
  Check(killed && back && Has(flagLog, "toggle_dlss.flag: DLSS parts OFF") && Has(flagLog, "toggle_dlss.flag: DLSS parts ON"),
        "DLSS not engine: toggle_dlss.flag -> every DLSS part off (the hooks pass through, auto exposure off, the masks stay "
        "configured: no fixation depth reinstall), the flag consumed; again -> back on");

  // ---- 4. FocusPreset on its own installs the CreateFeature hook and sets the focus only ----
  invtest::WriteIni(off);
  invtest::Load(false);
  TickDlssParts();  // every part off
  r130test::Fresh(rig);
  invtest::WriteIni(off + "\n[DLSS]\nFocusPreset=K\n");
  invtest::Load(false);
  StartReportCapture();
  TickDlssParts();
  const std::string focusLog = StopReportCapture();
  r122test::FakeParam fp, pp;
  r122test::DcsFeature(fp, 1176, 1164, 2028, 2004);
  r122test::DcsFeature(pp, 604, 596, 1040, 1028);
  r130test::FakeHandle fh{901}, ph{902};
  void* outH = nullptr;
  reinterpret_cast<dlssv::CreateFn>(rig.create)(&ph, dlssv::kFeatureSuperSampling, &pp, &outH);
  reinterpret_cast<dlssv::CreateFn>(rig.create)(&fh, dlssv::kFeatureSuperSampling, &fp, &outH);
  const bool focusOk = dlssv::g_createState.load() == 1 && dlssv::life::g_evalState.load() == 0 && r122test::AllHints(fp, 11) &&
                       r122test::AllHints(pp, 3) && Has(focusLog, "dlss views: on: periphery preset unchanged, focus K");
  printf("  FocusPreset alone: create hook %d, focus K %d, periphery DCS's %d\n", dlssv::g_createState.load(),
         r122test::AllHints(fp, 11), r122test::AllHints(pp, 3));
  Check(focusOk, "DLSS not engine: [DLSS] FocusPreset=K alone (no PeripheryPreset) -> the CreateFeature hook installed, the "
                 "focus features get K, the periphery keeps DCS's hint, no EvaluateFeature hook");

  DeleteFileW(invtest::IniPath().c_str());
  DeleteFileW(flag.c_str());
  RemoveDirectoryW(g_dir.c_str());
  g_collectMissing = collect0;
  g_dlssOff = dlssOff0;
  dlssv::life::ResetForTest();
  r122test::NewGeneration();
}

void Run() {
  printf("-- DLSS improvements validated offline: off path, replay harness, lifecycle, not engine parts --\n");
  OffPath();  // first: the module's DLSS log state as a fresh process has it
  ReplayHarness();
  ReplayLeanHarness();
  ClassifyLazyPure();
  MaskLean2Harness();
  Lifecycle();
  NotEngine();
}

}  // namespace dlssval
