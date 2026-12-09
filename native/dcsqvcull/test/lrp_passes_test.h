// lrp S6 (src/lrp_passes.h): pass coverage of the left+right periphery one-pass pairing.
//
//  - pure: pass identity (every pass name of the census tables, GBufferPass by shading model), draw classes, the
//    recorder's coverage from its scope, the keys from an ini (defaults, hex / decimal, invalid values), the plan
//    (key off, recorder, terrain gate, never groups, the coupling of shading models, S5's models), the per-frame roles
//    (pair draw in view 0, deliver in view 1 by occurrence, orphans, nesting, a command list inside a pair, the guard
//    off after a paired collect, undelivered pairs) and the status lines;
//  - WARP replay of a recorded pass: a DCS-like G-buffer pass (2 targets + R32G8X24 depth / stencil, reverse-Z
//    GREATER_EQUAL, stencil REPLACE, refused draws among them) drawn the way DCS + the G-buffer recorder draw it (per
//    eye; one segment from a command list recorded on a deferred context with the eye's own targets), and replayed
//    paired on the immediate context into 2-slice arrays (a geometry shader stands in for single-pass stereo, as in
//    lrp_targets_test; refused draws drawn per eye into the slice views) and copied out: equal byte for byte. The same
//    segment's command list executed INSIDE the paired replay is lost by the copy-out (the decision "recorded
//    passes stay stock"); bracketed by a copy-out / copy-in it is exact again (the copies counted).
// QV_LRPP_ONLY=1: only these. QV_LRPP_HW=1: the replay on the PC's GPU as well (quiet lock; docs/DEVELOPING.md).
#pragma once

#include <string>
#include <vector>

#include "../src/lrp_passes.h"

namespace lrpptest {

using namespace lrpp;

// ---------------------------------------------------------------------------------------------------------------------
// Pure
// ---------------------------------------------------------------------------------------------------------------------
void Identity() {
  struct C {
    const char* n;
    int sm, g;
  };
  const C cases[] = {{"GBufferPass", 0, kGbWorld},          {"GBufferPass", 3, kGbDecal},
                     {"GBufferPass", 4, kGbCockpit},        {"TransparentPass", -1, kForward},
                     {"TransparentDecalPass", -1, kForward}, {"SeparateTransparentPass", -1, kForward},
                     {"TransparentCockpitPass", -1, kCkForward}, {"SimpleFlatShadowPass", -1, kFlatShadow},
                     {"RiversPass", -1, kWater},            {"WaterSeaPass", -1, kWater},
                     {"DepthPass", -1, kDepthX},            {"HotAirPass", -1, kDepthX},
                     {"LightMapPass", -1, kDepthX},         {"SSSPass", -1, kDepthX}};
  bool ok = true;
  for (const C& c : cases) {
    int why = -1;
    const int g = Classify(c.n, c.sm, &why);
    if (g != c.g || why != kWhyOk) {
      ok = false;
      printf("     classify %s sm %d -> %d (%d)\n", c.n, c.sm, g, why);
    }
  }
  Check(ok, "lrpp: every per-eye world pass of the census maps to its group (GBufferPass by shading model 0 / 3 / 4)");
  const char* never[] = {"CascadeShadowPass0", "CascadeShadowPass3", "TerrainShadowPass", "ComposedShadowBlurPass",
                         "WaterWaveMaskPass", "OverlayHDRPass", "OverlayLDRPass", "GUIPass", "GBufferLightingPass",
                         "DLSSPass", "ToneMappingPass", "CopyToHMDPass", "SSAOPass", "SSLRPass", "HistogramPass",
                         "DepthResolverPass", "HotAirCopySourcePass", "HotAirComposePass", "MFDOverlayPass",
                         "AuxColorPass5", "LightsBuffersPass", "gbufferpass", ""};
  ok = true;
  for (const char* n : never) {
    int why = -1;
    if (Classify(n, 0, &why) != -1 || why != kWhyNever) ok = false, printf("     never: %s -> paired?\n", n);
  }
  int why = -1;
  ok = ok && Classify(nullptr, 0, &why) == -1 && why == kWhyNever;
  Check(ok, "lrpp: shadows, the wave mask, overlays (R89), lighting, post and HMD passes are never paired");
  int w1 = -1, w2 = -1;
  Check(Classify("GBufferPass", -1, &w1) == -1 && w1 == kWhyIdentity && Classify("GBufferPass", 7, &w2) == -1 &&
            w2 == kWhyIdentity,
        "lrpp: a GBufferPass of unknown or other shading model is stock (identity)");
  Check(DrawClass(true, false, false) == kParticles && DrawClass(false, true, true) == kGrass &&
            DrawClass(true, true, true) == kGrass && DrawClass(false, false, false) == -1 && !Info(kParticles).pairable &&
            !Info(kGrass).pairable,
        "lrpp: GS draws are the particle class, HS / DS draws the grass class, both never paired");
  Check(RecordedGroups(true, 0x10055, true) == ((1u << kGbWorld) | (1u << kGbCockpit)) &&
            RecordedGroups(true, 0x10055, false) == (1u << kGbWorld) && RecordedGroups(false, 0x10055, true) == 0 &&
            RecordedGroups(true, 0x2, false) == (1u << kGbDecal) && RecordedGroups(true, 0x50, true) == 0,
        "lrpp: the shipped recorder scope 0x10055 covers the periphery's SM 0 and cockpit executions; 0x50 (focus) none");
}

std::wstring TempIni(const char* body) {
  wchar_t dir[MAX_PATH];
  GetTempPathW(MAX_PATH, dir);
  std::wstring p = std::wstring(dir) + L"lrpp_keys_" + std::to_wstring(GetCurrentProcessId()) + L".ini";
  FILE* f = nullptr;
  _wfopen_s(&f, p.c_str(), L"wb");
  if (f) {
    fwrite(body, 1, strlen(body), f);
    fclose(f);
  }
  return p;
}

void KeysTest() {
  wchar_t dir[MAX_PATH];
  GetTempPathW(MAX_PATH, dir);
  const std::wstring missing = std::wstring(dir) + L"lrpp_no_such_file.ini";
  const Keys d = ReadKeys(missing.c_str());
  Check(!d.on && d.passes == 0 && d.models == 1 && !d.terrain && d == Keys{},
        "lrpp keys: a missing ini gives the defaults (LrPair 0, passes 0, models 0x1, terrain 0) = a fresh Keys");
  std::wstring p = TempIni("[Views]\r\nLrPeriphery=2\r\nLrPair=1\r\nLrPairPasses=0x18\r\nLrPairModels=0x601\r\nLrPairTerrain=1\r\n");
  Keys k = ReadKeys(p.c_str());
  Check(k.on && k.passes == 0x18 && k.models == 0x601 && k.terrain,
        "lrpp keys: LrPair=1, LrPairPasses=0x18, LrPairModels=0x601, LrPairTerrain=1 read (the ceiling key beside them)");
  p = TempIni("[Views]\r\nLrPair=0\r\nLrPairPasses=24 \r\nLrPairModels=1537\r\n");
  k = ReadKeys(p.c_str());
  Check(!k.on && k.passes == 24 && k.models == 1537, "lrpp keys: decimal masks, trailing blanks");
  p = TempIni("[Views]\r\nLrPair=1\r\nLrPairPasses=zz\r\nLrPairModels=0x\r\nLrPairTerrain=0\r\n");
  k = ReadKeys(p.c_str());
  Check(k.on && k.passes == 0 && k.models == 1 && !k.terrain, "lrpp keys: invalid masks fall back to the defaults");
  p = TempIni("[Views]\r\nLrPairPasses=0xffffffff\r\n");
  k = ReadKeys(p.c_str());
  Check(k.passes == kAllGroups, "lrpp keys: LrPairPasses masked to the 10 groups");
  DeleteFileW(p.c_str());
}

void PlanTest() {
  const Plan off = MakePlan(Keys{}, Env{});
  bool allKey = true;
  for (int g = 0; g < kGroupCount; ++g) allKey = allKey && off.why[g] == kWhyKeyOff;
  Check(!off.any() && off.pairModels == 0 && !off.terrain && allKey, "lrpp plan: defaults pair nothing (key off)");

  // The shipped recorder, every group asked, the transparent models, terrain asked.
  Keys k;
  k.on = true, k.passes = kAllGroups, k.models = 0x601, k.terrain = true;
  Env e;
  e.recorderOn = true, e.recorderScope = 0x10055, e.recorderCockpit = true;
  Plan p = MakePlan(k, e);
  Check(p.why[kGbWorld] == kWhyRecorded && p.why[kGbCockpit] == kWhyRecorded && p.why[kGbDecal] == kWhyModels &&
            p.why[kFlatShadow] == kWhyTerrain && p.why[kWater] == kWhyTerrain && p.why[kParticles] == kWhyNever &&
            p.why[kGrass] == kWhyNever && p.why[kDepthX] == kWhyCoupling && p.why[kForward] == kWhyOk &&
            p.why[kCkForward] == kWhyOk && p.groups == ((1u << kForward) | (1u << kCkForward)) &&
            p.pairModels == 0x600 && !p.terrain,
        "lrpp plan: shipped recorder -> G-buffer SM 0 / cockpit recorded, terrain groups wait for the zone-check "
        "decision, depth extras uncoupled (SM 0 stock), the forward passes pair SM 9 / 10");
  char line[1200];  // every group refused with its reason: ~930 characters
  const int len = PlanLine(k, p, line, sizeof(line));
  printf("     %s\n", line);
  Check(strstr(line, "LrPairTerrain refused") && strstr(line, "gb recorded on deferred contexts") &&
            strstr(line, "fwd paired") && strstr(line, "S5 requires SM 0") && len < static_cast<int>(sizeof(line)),
        "lrpp plan: the key-change line names every refusal and S5's SM 0 rule");

  // Recorder off: the G-buffer models could pair, but SM 0 carries the terrain object.
  k.models = 0x619, k.passes = kPassGroups, k.terrain = false;
  e.recorderOn = false;
  p = MakePlan(k, e);
  Check(p.why[kGbWorld] == kWhyTerrain && p.why[kGbDecal] == kWhyOk && p.why[kGbCockpit] == kWhyOk &&
            p.why[kForward] == kWhyOk && p.why[kDepthX] == kWhyCoupling && (p.pairModels & 1) == 0 &&
            p.pairModels == (kSm3 | kSm4 | kSm9 | kSm10),
        "lrpp plan: recorder off -> decal / cockpit / forward pair; SM 0 (terrain object) stays stock");

  // Coupling: SM 9 / 10 drawn by both forward groups: one asked alone pairs neither.
  k.passes = 1u << kForward, k.models = kSm9 | kSm10;
  p = MakePlan(k, e);
  Check(p.groups == 0 && p.why[kForward] == kWhyCoupling && p.pairModels == 0,
        "lrpp plan: a collection is paired in every group that draws it or in none (forward without cockpit forward)");
  // A model no paired group draws is never handed to S5.
  k.passes = (1u << kForward) | (1u << kCkForward), k.models = kSm9 | kSm10 | (1u << 5);
  p = MakePlan(k, e);
  Check(p.groups == ((1u << kForward) | (1u << kCkForward)) && p.pairModels == (kSm9 | kSm10),
        "lrpp plan: LrPairModels bits no paired group draws stay DCS's (S5 nulls only paired collections)");
  // Key off with every group bit: nothing.
  k.on = false;
  p = MakePlan(k, e);
  Check(p.groups == 0 && p.pairModels == 0, "lrpp plan: LrPair=0 pairs nothing whatever the masks");
  const double all = PlanCeilingMs(kAllGroups);
  Check(all > 1.3 && all < 1.5 && PlanCeilingMs((1u << kForward) | (1u << kCkForward) | (1u << kGbDecal) | (1u << kDepthX)) < 0.5,
        "lrpp: the per-group ceiling estimates sum to the ceiling (1.3-1.5 ms); without terrain and recorded "
        "models under 0.5 ms");
}

Plan FwdPlan() {
  Keys k;
  k.on = true, k.passes = (1u << kForward) | (1u << kCkForward), k.models = kSm9 | kSm10;
  return MakePlan(k, Env{});
}

void TrackerTest() {
  const Plan p = FwdPlan();
  Tracker t;
  // A normal frame: L's two forward passes pair, R's two receive, the focus views stay stock.
  t.BeginFrame(p, true, true, 4);
  Decision d0 = t.OnPassBegin("GBufferPass", 0, 0);
  const bool gbStock = d0.role == kStock && d0.why == kWhyKeyOff;
  t.OnPassEnd();
  Decision a = t.OnPassBegin("TransparentPass", -1, 0);
  const int ea = t.OnPassEnd();
  Decision b = t.OnPassBegin("TransparentDecalPass", -1, 0);
  t.OnPassEnd();
  Decision c = t.OnPassBegin("TransparentPass", -1, 1);
  t.OnPassEnd();
  Decision dd = t.OnPassBegin("TransparentDecalPass", -1, 1);
  t.OnPassEnd();
  Decision f = t.OnPassBegin("TransparentPass", -1, 2);
  t.OnPassEnd();
  Check(gbStock && a.role == kPairDraw && a.occ == 0 && ea == kPairDraw && b.role == kPairDraw && b.occ == 1 &&
            c.role == kPairDeliver && c.occ == 0 && dd.role == kPairDeliver && dd.occ == 1 && f.role == kStock &&
            t.Undelivered() == 0,
        "lrpp tracker: view 0 draws the pair, view 1's k-th pass of the group receives the k-th pair, focus stock");
  // Next frame: nested paired pass, a command list in a pair, an orphan.
  Check(t.BeginFrame(p, true, true, 4) == 0, "lrpp tracker: nothing left undelivered by the first frame");
  Decision o = t.OnPassBegin("TransparentPass", -1, 0);
  Decision n = t.OnPassBegin("TransparentDecalPass", -1, 0);  // nested inside the open pair
  const int en = t.OnPassEnd();
  const bool listIn = t.OnCommandList();
  const int eo = t.OnPassEnd();
  const bool listOut = t.OnCommandList();
  Decision r0 = t.OnPassBegin("TransparentPass", -1, 1);
  t.OnPassEnd();
  Decision r1 = t.OnPassBegin("TransparentDecalPass", -1, 1);
  t.OnPassEnd();
  Check(o.role == kPairDraw && n.role == kStock && n.why == kWhyNested && en == kStock && listIn && eo == kPairDraw &&
            !listOut && r0.role == kOrphan && r0.why == kWhyOrder && r1.role == kOrphan,
        "lrpp tracker: a nested pass stays stock, a command list inside a pair fails it, the right partners are orphans");
  // Guard off after a paired collect: L stock, R orphan. Collect not paired: everything stock.
  t.BeginFrame(p, true, false, 4);
  Decision gl = t.OnPassBegin("TransparentPass", -1, 0);
  t.OnPassEnd();
  Decision gr = t.OnPassBegin("TransparentPass", -1, 1);
  t.OnPassEnd();
  t.BeginFrame(p, false, true, 4);
  Decision cl = t.OnPassBegin("TransparentPass", -1, 0);
  t.OnPassEnd();
  Decision cr = t.OnPassBegin("TransparentPass", -1, 1);
  t.OnPassEnd();
  t.BeginFrame(p, true, true, 3);  // 3 views: not engaged
  Decision v3 = t.OnPassBegin("TransparentPass", -1, 0);
  t.OnPassEnd();
  Check(gl.role == kStock && gl.why == kWhyGuard && gr.role == kOrphan && cl.role == kStock && cl.why == kWhyCollect &&
            cr.role == kStock && cr.why == kWhyCollect && v3.role == kStock && v3.why == kWhyGuard,
        "lrpp tracker: guard off after a paired collect = orphans (counted); an unpaired collect = stock everywhere");
  // A left pair never delivered (the right view's pass did not come): counted at the next frame.
  t.BeginFrame(p, true, true, 4);
  Decision u = t.OnPassBegin("TransparentPass", -1, 0);
  t.OnPassEnd();
  Decision unk = t.OnPassBegin("TransparentPass", -1, -1);
  t.OnPassEnd();
  t.FailOpenPair();  // nothing open: no effect
  const int lost = t.BeginFrame(p, true, true, 4);
  Decision fl = t.OnPassBegin("TransparentPass", -1, 0);
  t.FailOpenPair();
  t.OnPassEnd();
  Decision fr = t.OnPassBegin("TransparentPass", -1, 1);
  t.OnPassEnd();
  const Counters& cn = t.Count();
  Check(u.role == kPairDraw && unk.role == kStock && unk.why == kWhyIdentity && lost == 1 && fl.role == kPairDraw &&
            fr.role == kOrphan && cn.undelivered == 1 && cn.lists == 1 && cn.failed == 2 && cn.orphans == 4 &&
            cn.frames == 7,
        "lrpp tracker: an undelivered pair, an unknown view, S9's failure -> counted (orphans 4, failed 2, lists 1)");
  // Unbalanced ends never underflow.
  t.BeginFrame(p, true, true, 4);
  const int e1 = t.OnPassEnd();
  Decision again = t.OnPassBegin("TransparentPass", -1, 0);
  t.OnPassEnd();
  char line[700];
  t.StatusLine(line, sizeof(line));
  printf("     %s\n", line);
  Check(e1 == kStock && again.role == kPairDraw && strstr(line, "plan fwd,ckf") && strstr(line, "orphans 4") &&
            strstr(line, "stock passes:") && strstr(line, "guard") && strstr(line, "collect"),
        "lrpp tracker: unbalanced ends are ignored; the status line names plan, pairs, orphans and stock reasons");
  char tiny[8];
  t.StatusLine(tiny, sizeof(tiny));
  Check(strlen(tiny) < sizeof(tiny), "lrpp tracker: the status line never overruns its buffer");
}

// ---------------------------------------------------------------------------------------------------------------------
// WARP replay of a recorded pass
// ---------------------------------------------------------------------------------------------------------------------
template <class T>
void Rel(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

const char kHlsl[] = R"(
cbuffer View : register(b0) { float4 xf[2]; uint4 sel; };
cbuffer Draw : register(b1) { float4 draw; float4 col; };
struct VI { float3 p : POSITION; float4 c : COLOR; };
struct VO { float4 pos : SV_Position; float4 c : COLOR; float2 q : TEXCOORD0; };
float3 Obj(float3 p) { return float3(p.xy * draw.z + draw.xy, saturate(p.z * draw.w + 0.05 * draw.x + 0.3)); }
float4 Proj(float3 p, float4 x) {
  float w = 1.0 + 0.5 * p.z;
  return float4((p.xy * x.xy + x.zw) * w, (0.1 + 0.8 * p.z) * 0.5 * w, w);
}
VO vs_stock(VI i) {
  VO o;
  float3 p = Obj(i.p);
  o.pos = Proj(p, xf[sel.x]);
  o.c = i.c * col;
  o.q = p.xy;
  return o;
}
struct VG { float4 posL : TEXCOORD1; float4 posR : TEXCOORD2; float4 c : COLOR; float2 q : TEXCOORD0; };
VG vs_pair(VI i) {
  VG o;
  float3 p = Obj(i.p);
  o.posL = Proj(p, xf[0]);
  o.posR = Proj(p, xf[1]);
  o.c = i.c * col;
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
struct PO { float4 o0 : SV_Target0; float4 o1 : SV_Target1; };
PO ps(VO i) {
  PO o;
  float2 f = frac(i.pos.xy * 0.0371);
  o.o0 = float4(i.c.rg, f.x, i.c.a);
  o.o1 = float4(frac(i.q * 1.7), i.pos.z, i.c.b);
  return o;
}
)";

constexpr int kDraws = 10;
constexpr int kSegBegin = 3, kSegEnd = 7;   // draws [3, 7) are a recorder segment (one command list per eye)
constexpr bool kRefused[kDraws] = {false, true, false, false, false, true, false, false, true, false};
constexpr UINT kTargets = 2;
const DXGI_FORMAT kRtFmt[kTargets] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R16G16_FLOAT};

struct Rig {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  ID3D11VertexShader *vsStock = nullptr, *vsPair = nullptr;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11InputLayout* il = nullptr;
  ID3D11Buffer *vb = nullptr, *ib = nullptr, *cbView[2] = {}, *cbDraw[kDraws] = {};
  ID3D11DepthStencilState* ds = nullptr;
  ID3D11RasterizerState* rs = nullptr;
  UINT nIdx = 0, w = 0, h = 0;
  std::string name;
  void Free() {
    Rel(vsStock), Rel(vsPair), Rel(gs), Rel(ps), Rel(il), Rel(vb), Rel(ib), Rel(cbView[0]), Rel(cbView[1]), Rel(ds), Rel(rs);
    for (auto*& b : cbDraw) Rel(b);
    if (ctx) ctx->ClearState(), ctx->Flush();
    Rel(ctx), Rel(dev);
  }
};

// One eye's DCS targets, or the pair's arrays (2 slices) with all-slice and per-slice views.
struct Targets {
  ID3D11Texture2D* rt[kTargets] = {};
  ID3D11Texture2D* depth = nullptr;
  ID3D11RenderTargetView* rtv[kTargets] = {};        // eye: the texture; pair: both slices
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11RenderTargetView* rtvSlice[2][kTargets] = {};  // pair only
  ID3D11DepthStencilView* dsvSlice[2] = {};
  void Free() {
    for (UINT i = 0; i < kTargets; ++i) Rel(rt[i]), Rel(rtv[i]), Rel(rtvSlice[0][i]), Rel(rtvSlice[1][i]);
    Rel(depth), Rel(dsv), Rel(dsvSlice[0]), Rel(dsvSlice[1]);
  }
};

bool MakeTargets(Rig& g, Targets& t, bool pair) {
  const UINT n = pair ? 2 : 1;
  for (UINT i = 0; i < kTargets; ++i) {
    D3D11_TEXTURE2D_DESC d = {g.w, g.h, 1, n, kRtFmt[i], {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    if (FAILED(g.dev->CreateTexture2D(&d, nullptr, &t.rt[i]))) return false;
    D3D11_RENDER_TARGET_VIEW_DESC v = {};
    v.Format = kRtFmt[i];
    if (pair) {
      v.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
      v.Texture2DArray = {0, 0, 2};
      if (FAILED(g.dev->CreateRenderTargetView(t.rt[i], &v, &t.rtv[i]))) return false;
      for (UINT s = 0; s < 2; ++s) {
        v.Texture2DArray = {0, s, 1};
        if (FAILED(g.dev->CreateRenderTargetView(t.rt[i], &v, &t.rtvSlice[s][i]))) return false;
      }
    } else {
      v.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
      if (FAILED(g.dev->CreateRenderTargetView(t.rt[i], &v, &t.rtv[i]))) return false;
    }
  }
  D3D11_TEXTURE2D_DESC d = {g.w, g.h, 1, n, DXGI_FORMAT_R32G8X24_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0, 0};
  if (FAILED(g.dev->CreateTexture2D(&d, nullptr, &t.depth))) return false;
  D3D11_DEPTH_STENCIL_VIEW_DESC v = {};
  v.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
  if (pair) {
    v.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
    v.Texture2DArray = {0, 0, 2};
    if (FAILED(g.dev->CreateDepthStencilView(t.depth, &v, &t.dsv))) return false;
    for (UINT s = 0; s < 2; ++s) {
      v.Texture2DArray = {0, s, 1};
      if (FAILED(g.dev->CreateDepthStencilView(t.depth, &v, &t.dsvSlice[s]))) return false;
    }
  } else {
    v.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    if (FAILED(g.dev->CreateDepthStencilView(t.depth, &v, &t.dsv))) return false;
  }
  return true;
}

bool MakeRig(Rig& g, bool hw) {
  using FacFn = HRESULT(WINAPI*)(REFIID, void**);
  IDXGIAdapter1* ad = nullptr;
  if (hw) {
    HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
    const FacFn mk = dxgi ? reinterpret_cast<FacFn>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1"))) : nullptr;
    IDXGIFactory1* fac = nullptr;
    if (!mk || FAILED(mk(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&fac)))) return false;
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
    g.name = n;
  } else {
    g.name = "WARP";
  }
  const D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  const HRESULT hr = D3D11CreateDevice(ad, hw ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1,
                                       D3D11_SDK_VERSION, &g.dev, nullptr, &g.ctx);
  Rel(ad);
  if (FAILED(hr)) return false;
  HMODULE dc = LoadLibraryW(L"d3dcompiler_47.dll");
  const auto compile = dc ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(dc, "D3DCompile")) : nullptr;
  if (!compile) return false;
  auto cmp = [&](const char* entry, const char* target, std::vector<uint8_t>& out) {
    ID3DBlob *code = nullptr, *err = nullptr;
    if (SUCCEEDED(compile(kHlsl, sizeof(kHlsl) - 1, "lrpp", nullptr, nullptr, entry, target,
                          D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err)) && code)
      out.assign(static_cast<const uint8_t*>(code->GetBufferPointer()),
                 static_cast<const uint8_t*>(code->GetBufferPointer()) + code->GetBufferSize());
    else if (err)
      printf("     lrpp compile %s: %s\n", entry, static_cast<const char*>(err->GetBufferPointer()));
    Rel(code), Rel(err);
    return !out.empty();
  };
  std::vector<uint8_t> vS, vP, gS, pS;
  if (!cmp("vs_stock", "vs_5_0", vS) || !cmp("vs_pair", "vs_5_0", vP) || !cmp("gs", "gs_5_0", gS) || !cmp("ps", "ps_5_0", pS))
    return false;
  if (FAILED(g.dev->CreateVertexShader(vS.data(), vS.size(), nullptr, &g.vsStock)) ||
      FAILED(g.dev->CreateVertexShader(vP.data(), vP.size(), nullptr, &g.vsPair)) ||
      FAILED(g.dev->CreateGeometryShader(gS.data(), gS.size(), nullptr, &g.gs)) ||
      FAILED(g.dev->CreatePixelShader(pS.data(), pS.size(), nullptr, &g.ps)))
    return false;
  const D3D11_INPUT_ELEMENT_DESC il[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                         {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
  if (FAILED(g.dev->CreateInputLayout(il, 2, vS.data(), vS.size(), &g.il))) return false;
  constexpr int kN = 24;  // a wavy 24 x 24 grid
  std::vector<float> v;
  std::vector<uint16_t> idx;
  uint32_t seed = 11;
  for (int y = 0; y <= kN; ++y)
    for (int x = 0; x <= kN; ++x) {
      seed = seed * 1664525u + 1013904223u;
      const float r = (seed >> 8 & 0xffff) / 65535.0f;
      const float t[7] = {-1.0f + 2.0f * x / kN, -1.0f + 2.0f * y / kN, ((x * 5 + y * 3) % 7) / 7.0f, r,
                          static_cast<float>(x) / kN, static_cast<float>(y) / kN, 0.5f + 0.5f * r};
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
  // Views: the left and right periphery differ by the mirrored x offset (same size, same projection otherwise).
  for (uint32_t e = 0; e < 2; ++e) {
    struct {
      float xf[2][4];
      uint32_t sel[4];
    } cv = {{{0.92f, 0.95f, 0.06f, 0.01f}, {0.92f, 0.95f, -0.06f, 0.01f}}, {e, 0, 0, 0}};
    bd = {sizeof(cv), D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    sd.pSysMem = &cv;
    if (FAILED(g.dev->CreateBuffer(&bd, &sd, &g.cbView[e]))) return false;
  }
  for (int i = 0; i < kDraws; ++i) {  // overlapping objects at crossing depths
    const float cd[8] = {-0.6f + 0.13f * i, 0.5f - 0.11f * i, 0.35f + 0.03f * (i % 4), 0.4f + 0.05f * (i % 3),
                         0.3f + 0.07f * i, 1.0f - 0.08f * i, 0.5f + 0.04f * (i % 5), 1.0f};
    bd = {sizeof(cd), D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    sd.pSysMem = cd;
    if (FAILED(g.dev->CreateBuffer(&bd, &sd, &g.cbDraw[i]))) return false;
  }
  D3D11_DEPTH_STENCIL_DESC ds = {};
  ds.DepthEnable = TRUE;
  ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
  ds.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;  // DCS: reverse-Z
  ds.StencilEnable = TRUE;
  ds.StencilReadMask = ds.StencilWriteMask = 0xff;
  ds.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
  ds.BackFace = ds.FrontFace;
  if (FAILED(g.dev->CreateDepthStencilState(&ds, &g.ds))) return false;
  D3D11_RASTERIZER_DESC rd = {};
  rd.FillMode = D3D11_FILL_SOLID;
  rd.CullMode = D3D11_CULL_NONE;
  rd.DepthClipEnable = TRUE;
  return SUCCEEDED(g.dev->CreateRasterizerState(&rd, &g.rs));
}

// The state every draw of the pass shares (DCS sets it per draw; a command list starts from the default state).
void Common(Rig& g, ID3D11DeviceContext* c) {
  const UINT stride = 28, off = 0;
  c->IASetInputLayout(g.il);
  c->IASetVertexBuffers(0, 1, &g.vb, &stride, &off);
  c->IASetIndexBuffer(g.ib, DXGI_FORMAT_R16_UINT, 0);
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  c->PSSetShader(g.ps, nullptr, 0);
  c->RSSetState(g.rs);
  const D3D11_VIEWPORT vp = {0, 0, static_cast<float>(g.w), static_cast<float>(g.h), 0, 1};
  c->RSSetViewports(1, &vp);
}

// One stock draw of eye e into the bound targets (context c).
void StockDraw(Rig& g, ID3D11DeviceContext* c, int i, UINT e) {
  c->VSSetShader(g.vsStock, nullptr, 0);
  c->GSSetShader(nullptr, nullptr, 0);
  c->VSSetConstantBuffers(0, 1, &g.cbView[e]);
  c->VSSetConstantBuffers(1, 1, &g.cbDraw[i]);
  c->PSSetConstantBuffers(1, 1, &g.cbDraw[i]);
  c->OMSetDepthStencilState(g.ds, static_cast<UINT>(0x10 + i));
  c->DrawIndexed(g.nIdx, 0, 0);
}

void Clear(Rig& g, ID3D11RenderTargetView* const* rtv, ID3D11DepthStencilView* dsv) {
  const float z[4] = {0, 0, 0, 0};
  for (UINT k = 0; k < kTargets; ++k) g.ctx->ClearRenderTargetView(rtv[k], z);
  g.ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.0f, 0);  // reverse-Z: far = 0
}

// The segment [kSegBegin, kSegEnd) of eye e as gb_rec records it: a command list on a deferred context that binds the
// eye's own targets (its frame buffer is baked in) and draws in DCS's order.
ID3D11CommandList* RecordSegment(Rig& g, const Targets& eye, UINT e) {
  ID3D11DeviceContext* dc = nullptr;
  if (FAILED(g.dev->CreateDeferredContext(0, &dc))) return nullptr;
  Common(g, dc);
  dc->OMSetRenderTargets(kTargets, eye.rtv, eye.dsv);
  for (int i = kSegBegin; i < kSegEnd; ++i) StockDraw(g, dc, i, e);
  ID3D11CommandList* cl = nullptr;
  dc->FinishCommandList(FALSE, &cl);
  Rel(dc);
  return cl;
}

// DCS + the recorder, per eye: residual draws on the immediate context, the segment from its command list.
void StockPass(Rig& g, Targets (&eye)[2]) {
  for (UINT e = 0; e < 2; ++e) {
    Clear(g, eye[e].rtv, eye[e].dsv);
    ID3D11CommandList* cl = RecordSegment(g, eye[e], e);
    Common(g, g.ctx);
    g.ctx->OMSetRenderTargets(kTargets, eye[e].rtv, eye[e].dsv);
    for (int i = 0; i < kDraws; ++i) {
      if (i == kSegBegin && cl) {
        g.ctx->ExecuteCommandList(cl, TRUE);
        i = kSegEnd - 1;
        continue;
      }
      StockDraw(g, g.ctx, i, e);
    }
    Rel(cl);
  }
}

enum SegMode { kSegPaired = 0, kSegListInside, kSegBracketed };

// The paired replay on the immediate context: pairable draws once into both slices (GS standing in for SPS), refused
// draws once per eye into the slice views, then the copy-out. The segment: replayed paired (kSegPaired), its recorded
// lists executed inside the pair (kSegListInside), or bracketed by copy-out / copy-in (kSegBracketed). Returns the
// copies made.
int PairedPass(Rig& g, Targets& pr, Targets (&eye)[2], SegMode seg) {
  int copies = 0;
  ID3D11CommandList* cl[2] = {};
  if (seg != kSegPaired)
    for (UINT e = 0; e < 2; ++e) cl[e] = RecordSegment(g, eye[e], e);
  for (UINT e = 0; e < 2; ++e) Clear(g, eye[e].rtv, eye[e].dsv);  // DCS's own clears (the eyes' passes)
  Clear(g, pr.rtv, pr.dsv);                                         // mirrored onto the pair
  auto copyAll = [&](bool out) {
    for (UINT e = 0; e < 2; ++e) {
      for (UINT k = 0; k < kTargets; ++k) {
        if (out) g.ctx->CopySubresourceRegion(eye[e].rt[k], 0, 0, 0, 0, pr.rt[k], e, nullptr);
        else g.ctx->CopySubresourceRegion(pr.rt[k], e, 0, 0, 0, eye[e].rt[k], 0, nullptr);
        ++copies;
      }
      if (out) g.ctx->CopySubresourceRegion(eye[e].depth, 0, 0, 0, 0, pr.depth, e, nullptr);
      else g.ctx->CopySubresourceRegion(pr.depth, e, 0, 0, 0, eye[e].depth, 0, nullptr);
      ++copies;
    }
  };
  Common(g, g.ctx);
  for (int i = 0; i < kDraws; ++i) {
    if (i == kSegBegin && seg != kSegPaired) {
      if (seg == kSegBracketed) copyAll(true);  // stereo off; the pair's state out to DCS's targets
      for (UINT e = 0; e < 2; ++e)
        if (cl[e]) g.ctx->ExecuteCommandList(cl[e], TRUE);
      if (seg == kSegBracketed) copyAll(false);  // and back in
      Common(g, g.ctx);
      i = kSegEnd - 1;
      continue;
    }
    if (kRefused[i]) {  // a refused clone: one stock draw per eye into its slice (stock order kept)
      for (UINT e = 0; e < 2; ++e) {
        g.ctx->OMSetRenderTargets(kTargets, pr.rtvSlice[e], pr.dsvSlice[e]);
        StockDraw(g, g.ctx, i, e);
      }
      continue;
    }
    g.ctx->OMSetRenderTargets(kTargets, pr.rtv, pr.dsv);
    g.ctx->VSSetShader(g.vsPair, nullptr, 0);
    g.ctx->GSSetShader(g.gs, nullptr, 0);
    g.ctx->VSSetConstantBuffers(0, 1, &g.cbView[0]);
    g.ctx->VSSetConstantBuffers(1, 1, &g.cbDraw[i]);
    g.ctx->PSSetConstantBuffers(1, 1, &g.cbDraw[i]);
    g.ctx->OMSetDepthStencilState(g.ds, static_cast<UINT>(0x10 + i));
    g.ctx->DrawIndexed(g.nIdx, 0, 0);
  }
  g.ctx->GSSetShader(nullptr, nullptr, 0);
  g.ctx->OMSetRenderTargets(0, nullptr, nullptr);
  copyAll(true);  // the pass end: both eyes' slices out (the right one at view 1's deliver point in the module)
  Rel(cl[0]), Rel(cl[1]);
  return copies;
}

bool ReadBack(Rig& g, ID3D11Texture2D* tex, std::vector<uint8_t>& out, UINT texel) {
  D3D11_TEXTURE2D_DESC d;
  tex->GetDesc(&d);
  d.BindFlags = 0, d.Usage = D3D11_USAGE_STAGING, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ, d.MiscFlags = 0;
  ID3D11Texture2D* st = nullptr;
  if (FAILED(g.dev->CreateTexture2D(&d, nullptr, &st))) return false;
  g.ctx->CopyResource(st, tex);
  D3D11_MAPPED_SUBRESOURCE m;
  if (FAILED(g.ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
    Rel(st);
    return false;
  }
  out.resize(static_cast<size_t>(d.Width) * d.Height * texel);
  for (UINT y = 0; y < d.Height; ++y)
    memcpy(out.data() + static_cast<size_t>(y) * d.Width * texel, static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch,
           static_cast<size_t>(d.Width) * texel);
  g.ctx->Unmap(st, 0);
  Rel(st);
  return true;
}

// Differing texels of the two eyes' targets (depth + stencil: the 40 defined bits of R32G8X24).
int64_t Diff(Rig& g, Targets (&a)[2], Targets (&b)[2], int64_t* covered) {
  int64_t diff = 0, cov = 0;
  const UINT texel[kTargets] = {4, 4};
  for (UINT e = 0; e < 2; ++e) {
    std::vector<uint8_t> x, y;
    for (UINT k = 0; k < kTargets; ++k) {
      if (!ReadBack(g, a[e].rt[k], x, texel[k]) || !ReadBack(g, b[e].rt[k], y, texel[k])) return -1;
      for (size_t t = 0; t < x.size(); t += texel[k]) diff += memcmp(&x[t], &y[t], texel[k]) != 0;
    }
    if (!ReadBack(g, a[e].depth, x, 8) || !ReadBack(g, b[e].depth, y, 8)) return -1;
    for (size_t t = 0; t < x.size(); t += 8) {
      diff += memcmp(&x[t], &y[t], 5) != 0;
      cov += x[t + 4] != 0;  // stencil written
    }
  }
  if (covered) *covered = cov;
  return diff;
}

int g_replayPass = 0, g_replayRuns = 0;

void Replay(bool hw, UINT w, UINT h) {
  Rig g;
  if (!MakeRig(g, hw)) {
    if (hw) QvSkip("lrpp GPU replay: no NVIDIA adapter / device\n");
    else Check(false, "lrpp WARP replay: rig (device, shaders, states)");
    g.Free();
    return;
  }
  g.w = w, g.h = h;
  Targets stock[2], paired[2], pr;
  bool ok = MakeTargets(g, pr, true);
  for (UINT e = 0; e < 2; ++e) ok = ok && MakeTargets(g, stock[e], false) && MakeTargets(g, paired[e], false);
  char what[200];
  snprintf(what, sizeof(what), "lrpp %s replay %ux%u: targets", g.name.c_str(), w, h);
  if (!ok) {
    Check(false, what);
  } else {
    StockPass(g, stock);
    int64_t cov = 0;
    const int copies = PairedPass(g, pr, paired, kSegPaired);
    const int64_t d0 = Diff(g, stock, paired, &cov);
    ++g_replayRuns;
    g_replayPass += d0 == 0;
    snprintf(what, sizeof(what),
             "lrpp %s replay %ux%u: the recorded pass replayed paired on the immediate context (3 refused draws per "
             "eye) = DCS + recorder per eye, byte for byte (differing %lld, covered %lld, copies %d)",
             g.name.c_str(), w, h, static_cast<long long>(d0), static_cast<long long>(cov), copies);
    Check(d0 == 0 && cov > static_cast<int64_t>(w) * h / 4 && copies == 6, what);
    PairedPass(g, pr, paired, kSegListInside);
    const int64_t d1 = Diff(g, stock, paired, nullptr);
    snprintf(what, sizeof(what),
             "lrpp %s replay %ux%u: the recorded lists executed inside the paired pass are lost by the copy-out "
             "(%lld texels differ): recorded passes stay stock",
             g.name.c_str(), w, h, static_cast<long long>(d1));
    Check(d1 > 0, what);
    const int c2 = PairedPass(g, pr, paired, kSegBracketed);
    const int64_t d2 = Diff(g, stock, paired, nullptr);
    ++g_replayRuns;
    g_replayPass += d2 == 0;
    snprintf(what, sizeof(what),
             "lrpp %s replay %ux%u: bracketed by copy-out / copy-in the lists are exact (differing %lld) at %d copies "
             "for one segment (6 at the pass end + 2 x (targets + depth) x 2 eyes)",
             g.name.c_str(), w, h, static_cast<long long>(d2), c2);
    Check(d2 == 0 && c2 == 18, what);
  }
  for (UINT e = 0; e < 2; ++e) stock[e].Free(), paired[e].Free();
  pr.Free();
  g.Free();
}

void Run() {
  printf("-- lrp S6: pass coverage (identity, keys, plan, roles; WARP replay of a recorded pass) --\n");
  Identity();
  KeysTest();
  PlanTest();
  TrackerTest();
  g_replayPass = g_replayRuns = 0;
  Replay(false, 160, 120);
  Replay(false, 77, 53);  // odd size: no tile alignment hides a slice offset
  const char* hw = getenv("QV_LRPP_HW");
  if (hw && *hw == '1') Replay(true, 624, 616);
  else printf("     (QV_LRPP_HW=1: the replay on the GPU too)\n");
  printf("lrpp: %d of %d replay runs equal byte for byte\n", g_replayPass, g_replayRuns);
}

}  // namespace lrpptest
