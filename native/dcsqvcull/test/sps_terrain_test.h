// Stereo terrain, timing only (sps_terrain.h, [D3D] StereoTerrain), on WARP: whole quad-view frames of the observer's rig through
// the pass observer, a geometry shader in the place of the driver's stereo mode. With a camera that stands still both eyes must be
// DCS's bit for bit, whatever stands in or behind the run; with a moving one the right eye is late; every binding and
// every table entry goes back; what it was not made for stays DCS's. QV_SPST_ONLY=1: only these.
#pragma once

namespace spsttest {
using namespace spst;
using cculltest::Rig;

constexpr char kVs[] = R"(struct S { float3 p; uint n; float3 q; float e, d; };
StructuredBuffer<S> a : register(t0); StructuredBuffer<S> b : register(t1);
cbuffer D : register(b0) { float4 d[11]; } cbuffer F : register(b11) { float4 f[71]; }
struct O { float4 c0 : COLOR0; float4 c1 : COLOR1; float4 p : SV_Position; float3 t : TEXCOORD0; };
O main(uint i : SV_VertexID) { S s = a[i]; O o; float4 w = float4(dot(float4(s.p, 1), d[7]), dot(float4(s.p, 1), d[8]), dot(float4(s.p, 1), d[9]), 1);
  o.c0 = w; o.c1 = float4(b[i].p, 1); o.t = s.q; o.p = float4(dot(w, f[20]), dot(w, f[21]), dot(w, f[22]), dot(w, f[23])); return o; })";
constexpr char kPs[] = R"(cbuffer F : register(b11) { float4 f[71]; } cbuffer V : register(b7) { float4 v[40]; }
float4 main(float4 c0 : COLOR0, float4 c1 : COLOR1, float4 p : SV_Position, float3 t : TEXCOORD0) : SV_Target { return frac(abs(c0 * f[69] + v[28])); })";
constexpr char kGs[] = R"(struct I { float4 a : COLOR0; float4 b : COLOR1; float4 p : SV_Position; float3 t : TEXCOORD0; float4 r : NV_XYZW_RIGHT; nointerpolation uint m : NV_VIEWPORT_MASK; };
struct G { float4 a : COLOR0; float4 b : COLOR1; float4 p : SV_Position; float3 t : TEXCOORD0; nointerpolation uint rt : SV_RenderTargetArrayIndex; nointerpolation uint vp : SV_ViewportArrayIndex; };
[maxvertexcount(6)] void main(triangle I i[3], inout TriangleStream<G> s) { for (uint v = 0; v < 2; ++v) { if (!(i[0].m >> (v * 17) & 1)) continue;
  for (uint k = 0; k < 3; ++k) { G o; o.a = i[k].a; o.b = i[k].b; o.t = i[k].t; o.p = v ? i[k].r : i[k].p; o.rt = v; o.vp = v; s.Append(o); } s.RestartStrip(); } })";

struct Bindings {  // what a run or the laying in may touch, as identities
  std::vector<uint64_t> v;
  void Take(Ctx* c) {
    v.clear();
    const auto put = [&](IUnknown* p) { v.push_back(reinterpret_cast<uintptr_t>(p)), p ? void(p->Release()) : void(); };
    ID3D11VertexShader* vs = nullptr; ID3D11PixelShader* ps = nullptr; ID3D11GeometryShader* gs = nullptr; ID3D11RasterizerState* rs = nullptr;
    ID3D11BlendState* bs = nullptr; ID3D11DepthStencilState* ds = nullptr; ID3D11DepthStencilView* z = nullptr;
    ID3D11RenderTargetView* t[8] = {}; ID3D11Buffer *a[14] = {}, *b[14] = {}; ID3D11ShaderResourceView* s[12] = {};
    float f[4]; UINT m = 0, ref = 0, nv = 16, ns = 16; D3D11_VIEWPORT vp[16] = {}; D3D11_RECT sc[16] = {};
    c->VSGetShader(&vs, nullptr, nullptr), c->PSGetShader(&ps, nullptr, nullptr), c->GSGetShader(&gs, nullptr, nullptr), c->RSGetState(&rs), c->OMGetBlendState(&bs, f, &m);
    c->OMGetDepthStencilState(&ds, &ref), c->OMGetRenderTargets(8, t, &z), c->VSGetConstantBuffers(0, 14, a), c->PSGetConstantBuffers(0, 14, b), c->PSGetShaderResources(0, 12, s);
    c->RSGetViewports(&nv, vp), c->RSGetScissorRects(&ns, sc);
    for (IUnknown* p : std::initializer_list<IUnknown*>{vs, ps, gs, rs, bs, ds, z}) put(p);
    for (auto* p : t) put(p);
    for (auto* p : a) put(p);
    for (auto* p : b) put(p);
    for (auto* p : s) put(p);
    v.push_back(nv), v.push_back(ns), v.push_back(ccull::HashBytes(vp, sizeof(D3D11_VIEWPORT) * nv)), v.push_back(m), v.push_back(ref);
  }
};

struct Scene {
  Rig r;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11Buffer* b7 = nullptr;
  ID3D11VertexShader *vsWas = nullptr, *vs2Was = nullptr;
  ID3D11PixelShader* psWas = nullptr;
  float t = 0;  // the camera's time
  Bindings after[4];
  bool Init() {
    if (!r.Init()) return false;
    const auto comp = [&](const char* s, const char* prof) {
      ID3DBlob *b = nullptr, *e = nullptr;
      chainfast::g_compile(s, strlen(s), "spst", nullptr, nullptr, "main", prof, 0, 0, &b, &e);
      if (e) printf("%s\n", static_cast<const char*>(e->GetBufferPointer())), e->Release();
      return b;
    };
    ID3DBlob *v = comp(kVs, "vs_5_0"), *p = comp(kPs, "ps_5_0"), *g = comp(kGs, "gs_5_0");
    if (!v || !p || !g) return false;
    r.vs->Release(), r.vs2->Release(), r.ps->Release(), r.vs = r.vs2 = nullptr, r.ps = nullptr;
    r.d->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &r.vs), r.d->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &r.vs2);
    r.d->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, &r.ps), r.d->CreateGeometryShader(g->GetBufferPointer(), g->GetBufferSize(), nullptr, &gs);
    Check(Wanted(static_cast<uint8_t*>(v->GetBufferPointer()), v->GetBufferSize()) && !Wanted(static_cast<uint8_t*>(p->GetBufferPointer()), p->GetBufferSize()) &&
              !Wanted(static_cast<uint8_t*>(g->GetBufferPointer()), g->GetBufferSize()),
          "stereo terrain: a shader fed with the vertex number alone is kept, a pixel shader without the six targets is not");
    NoteCode(r.vs, v->GetBufferPointer(), v->GetBufferSize()), NoteCode(r.vs2, v->GetBufferPointer(), v->GetBufferSize());
    g_code[r.ps].assign(static_cast<uint8_t*>(p->GetBufferPointer()), static_cast<uint8_t*>(p->GetBufferPointer()) + p->GetBufferSize());
    v->Release(), p->Release(), g->Release();
    const D3D11_BUFFER_DESC bd{640, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    r.d->CreateBuffer(&bd, nullptr, &b7);
    return r.vs && r.vs2 && r.ps && gs && b7;
  }
  ~Scene() {
    std::lock_guard<std::mutex> lock(g_codeMu);
    g_code.clear(), g_codeBytes = 0;
    Drop(gs), Drop(b7);
  }
  std::array<std::vector<uint8_t>, 2> Frame() {
    perfgov::g_frames.fetch_add(1);
    std::array<std::vector<uint8_t>, 2> out;
    for (int v = 0; v < 4; ++v) {
      float f[320] = {}, w[160] = {};
      const float x = (v & 1 ? 0.3f : -0.2f) + t;
      f[80] = 0.8f, f[83] = x, f[85] = 0.9f, f[87] = x * 0.5f, f[90] = 0.2f, f[91] = 0.5f, f[95] = 1;  // rows 20-23
      f[276] = 1.5f + x, f[277] = 2, f[278] = 3 - x, f[279] = 1;                                         // row 69
      for (int k = 112; k < 116; ++k) w[k] = x + k;                                                     // b7 row 28
      r.c->UpdateSubresource(r.frame[1], 0, nullptr, f, 0, 0), r.c->UpdateSubresource(b7, 0, nullptr, w, 0, 0);
      r.c->PSSetConstantBuffers(7, 1, &b7), r.c->PSSetConstantBuffers(11, 1, &r.frame[1]), r.c->PSSetConstantBuffers(0, 1, &r.cb);
      r.View(v);
      after[v].Take(r.c);
      if (v > 1) continue;
      r.c->CopyResource(r.st, r.rt[v]);
      D3D11_MAPPED_SUBRESOURCE m{};
      if (FAILED(r.c->Map(r.st, 0, D3D11_MAP_READ, 0, &m))) return {};
      for (int y = 0; y < 32; ++y) out[v].insert(out[v].end(), static_cast<uint8_t*>(m.pData) + y * m.RowPitch, static_cast<uint8_t*>(m.pData) + y * m.RowPitch + 128);
      r.c->Unmap(r.st, 0);
    }
    return out;
  }
};
uint64_t N(std::atomic<uint64_t>& a) { return a.exchange(0); }
void Zero() { Line(1); }
void Tell(const char* name) { printf("  %s: %s\n", name, Line(1).c_str()); }

void Warp() {
  Scene s;
  if (!s.Init()) {
    QvSkip("stereo terrain: WARP or the compiler not available\n");
    return;
  }
  Rig& r = s.r;
  const DWORD top = ptiming::g_topTid.load();
  ptiming::g_topTid = GetCurrentThreadId();
  Check(!g_armed.load() && !Start(r.d).empty() && !g_on.load(), "stereo terrain: not armed at the start: nothing goes in");
  g_armed = true;
  const std::string no = Start(r.d);
  Check(!no.empty() && !g_on.load() && !ccull::g_drawAsk.load() && !g_dev, "stereo terrain: a device without the vendor's feature: refused, nothing goes in");
  g_armed = false;
  if (!cculltest::Filter(r.c, true)) return Check(false, "stereo terrain: the split filter hooks the test context");

  struct Case { const char* name; void (*set)(Rig&, bool on); bool merges; };
  const Case cases[] = {
      {"plain", [](Rig&, bool) {}, true},
      {"DCS's order: models, two shaders, small patches behind", [](Rig& x, bool on) { x.dcs = on, x.lead = on ? 5 : 0; }, true},
      {"command lists before and behind the run", [](Rig& x, bool on) { x.leadLists = on ? 3 : 0, x.cl = on ? 1 : 0; }, true},
      {"a list inside the run", [](Rig& x, bool on) { x.mid = on ? 107 : -1; }, true},
      {"DCS's own list inside the run", [](Rig& x, bool on) { x.mid = on ? 106 : -1; }, true},
      {"the raster state changes inside the run", [](Rig& x, bool on) { x.mid = on ? 100 : -1; }, true},
      {"another camera buffer inside the run", [](Rig& x, bool on) { x.mid = on ? 102 : -1; }, true},
      {"a flush inside the run", [](Rig& x, bool on) { x.flushAt = on ? 3 : -1; }, true},
      {"wireframe", [](Rig& x, bool on) { x.fault = on ? ccull::kSFill : -1; }, false},
      {"a geometry shader of DCS's", [](Rig& x, bool on) { x.fault = on ? ccull::kSGeometry : -1; }, false},
      {"a viewport smaller than the target", [](Rig& x, bool on) { x.fault = on ? ccull::kSViewport : -1; }, false},
  };
  for (const Case& k : cases) {
    k.set(r, true);
    s.t = 0;
    const auto stock = s.Frame();
    Bindings stockAfter[4];
    for (int v = 0; v < 4; ++v) stockAfter[v] = s.after[v];
    s.t = 0.05f;
    const auto stockMoved = s.Frame();
    s.t = 0;
    r.tableClean = true;
    bool ok = ccull::Install(r.d, false).empty();
    for (int i = 0; i < 80; ++i) s.Frame();  // a deep frame: the main shader is known
    const std::string why = Start(r.d, s.gs);
    ok = ok && why.empty();
    Zero();
    for (int i = 0; i < 8; ++i) s.Frame();  // the constants come back some frames later
    Zero();
    bool left = true, right = true, bound = true;
    for (int i = 0; i < 70; ++i) {  // with a deep frame in it
      const auto a = s.Frame();
      left = left && a[0] == stock[0], right = right && a[1] == stock[1];
      for (int v = 0; v < 4; ++v) bound = bound && s.after[v].v == stockAfter[v].v;
    }
    const uint64_t merged = g_st.merged, laid = g_st.laid, skipped = g_st.skipped, drawn = g_st.drawn;
    const bool differ = stock[0] != stock[1] && stock[1] != stockMoved[1];
    char b[200];
    snprintf(b, sizeof(b), "stereo terrain: %s: both eyes bit for bit DCS's with a still camera", k.name);
    Check(ok && differ && left && right, b);
    snprintf(b, sizeof(b), "stereo terrain: %s: every binding and table entry as without it", k.name);
    Check(bound && r.tableClean && !g_dead.load(), b);
    snprintf(b, sizeof(b), "stereo terrain: %s: %s", k.name, k.merges ? "draws merged, laid in and left out on the right" : "left to DCS");
    const bool counted = k.merges ? merged >= 60 && laid == merged && skipped && skipped <= drawn : !merged && !laid && !skipped && !drawn;
    Check(counted, b);
    if (!(ok && differ && left && right && bound && r.tableClean && counted)) {
      printf("  %s ok %d differ %d left %d right %d bound %d table %d\n", why.c_str(), ok, differ, left, right, bound, r.tableClean);
      Tell(k.name);
    }
    // the camera moves: the constants come late, so the right eye must differ from DCS's
    s.t = 0.05f;
    const auto now = s.Frame();
    if (k.merges) Check(now[1] != stockMoved[1], "stereo terrain: with a moving camera the right eye is late (why the key says timing only)");
    else Check(now == stockMoved, "stereo terrain: left to DCS, a moving camera changes nothing");
    s.t = 0;
    Stop();
    ccull::Uninstall();
    Check(!ccull::g_drawAsk.load() && !ccull::g_endAsk.load() && !sfilt::g_beforeEcl.load() && !g_dev && !g_ar.d && !g_cl.v, "stereo terrain: off: nothing of it is left");
    ccull::Settle();
    Check(s.Frame() == stock, "stereo terrain: off: DCS's picture");
    k.set(r, false);
  }
  cculltest::Filter(r.c, false);
  {  // without the split filter's hook nobody tells of a list before it runs
    ccull::Install(r.d, false);
    for (int i = 0; i < 80; ++i) s.Frame();
    Start(r.d, s.gs);
    Zero();
    for (int i = 0; i < 12; ++i) s.Frame();
    Check(!g_st.merged && g_st.why[kList] > 0, "stereo terrain: without the split filter in the table it stands aside");
    Stop(), ccull::Uninstall();
  }
  ptiming::g_topTid = top;
}
void Sources() {
  Config c;
  const std::string cl = invtest::ReadText(invtest::SrcDir() + L"main\\config_load.inc");
  Check(!c.stereoTerrain && !c.stereoTerrainArm && cl.find("GetPrivateProfileIntW(L\"D3D\", L\"StereoTerrain\", 0,") != std::string::npos &&
            cl.find("GetPrivateProfileIntW(L\"D3D\", L\"StereoTerrainArm\", 0,") != std::string::npos,
        "stereo terrain: both keys off by default");
}
void Run() { Warp(), Sources(); }
}  // namespace spsttest
