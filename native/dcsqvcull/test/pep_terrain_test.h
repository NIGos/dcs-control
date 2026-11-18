// Per-eye single pass, terrain stage (src/pep_terrain.h, src/pep_terrain_d3d.h; docs/research/R152_per_eye_single_pass.md):
//   - the per-eye plan: no prediction (stock, learns), a hit (deferred, composited), a draw that differs mid-run, a
//     run that ends early, a run longer than its slice, wrong constants, an ambiguous id, a slice state change, the
//     prediction keeping the two largest runs in pass order;
//   - the composite rule on depth-stencil / blend descriptions (accepted and refused shapes, the slice's stencil);
//   - the focus constants: prediction (view-projection rows by pep::BuildVpRows, rows from the last focus, shared
//     rows) and the byte verify (a one-bit change in a read row is caught, a deferred row is not checked);
//   - the jitter table; ReadRows and FindMvShape on compiled shaders of DCS's shape;
//   - the pixel-shader patcher's new options (an input copied to a new output; the view index from a constant
//     buffer) and, on WARP, the composite itself: a run drawn into a cleared slice and composited over a target
//     equals the run drawn over the target (colours, motion vectors recomputed from the stored world position, depth,
//     stencil, with depth ties against the target and a stencil-masked region), and the periphery copy in / out is
//     bit-exact for depth and every stencil bit.
// QV_PEPT_ONLY=1 runs only these.
#pragma once

#include "../src/pep_terrain_d3d.h"

namespace pepttest {

pept::DrawRef D(uint64_t id, uint64_t key = 0, uint32_t prims = 10) {
  pept::DrawRef r;
  r.id = id, r.key = key ? key : id * 1000 + 7, r.prims = prims, r.state = 1;
  return r;
}

void Plan() {
  using namespace pept;
  EyePlan p;
  // frame 1: nothing predicted -> the periphery merges nothing, the focus defers nothing, the runs are learnt
  p.BeginPeriph();
  bool any = false;
  for (uint64_t i = 1; i <= 6; ++i) any = any || p.PeriphDraw(D(i), true) != 0;
  Check(!any, "plan: no prediction, nothing merged");
  p.BeginFocus(true);
  bool deferred = false;
  // focus: run A (1, 2), other (100), run B (4, 5, 6)
  for (uint64_t i : {1, 2}) deferred = deferred || p.FocusDraw(D(i), true).defer;
  p.FocusDraw(D(100), false);
  for (uint64_t i : {4, 5, 6}) deferred = deferred || p.FocusDraw(D(i), true).defer;
  p.EndFocus();
  Check(!deferred, "plan: no slice, nothing deferred");
  Check(p.Prediction().size() == 2 && p.Prediction()[0].size() == 2 && p.Prediction()[1].size() == 3, "plan: two runs predicted");
  // frame 2: hit
  p.BeginPeriph();
  int k1 = p.PeriphDraw(D(1), true), k2 = p.PeriphDraw(D(2), true), k3 = p.PeriphDraw(D(3), true), kx = p.PeriphDraw(D(100), false);
  int k4 = p.PeriphDraw(D(4), true), k5 = p.PeriphDraw(D(5), true), k6 = p.PeriphDraw(D(6), true);
  Check(k1 == 1 && k2 == 1 && k3 == 0 && kx == 0 && k4 == 2 && k5 == 2 && k6 == 2, "plan: periphery draws assigned to their run's slice");
  Check(p.SliceDraws(1) == 2 && p.SliceDraws(2) == 3, "plan: slice sizes");
  p.BeginFocus(true);
  FocusAct a1 = p.FocusDraw(D(1), true), a2 = p.FocusDraw(D(2), true), ao = p.FocusDraw(D(100), false);
  Check(a1.defer && a2.defer && !ao.defer && ao.composite == 1 && ao.replay == 0, "plan: run A deferred, composited before the next work");
  FocusAct b1 = p.FocusDraw(D(4), true), b2 = p.FocusDraw(D(5), true), b3 = p.FocusDraw(D(6), true);
  FocusAct be = p.FocusOther();
  Check(b1.defer && b2.defer && b3.defer && be.composite == 2, "plan: run B composited at the pass end");
  p.EndFocus();
  Check(p.Stats().focusRunsComposited == 2 && p.Stats().focusDrawsSkipped == 5 && p.Stats().replayed == 0, "plan: counters");
  // frame 3: run B's second draw differs (another key): replay the one deferred, the rest of the run stock
  p.BeginPeriph();
  for (uint64_t i : {1, 2, 3}) p.PeriphDraw(D(i), true);
  p.PeriphDraw(D(100), false);
  for (uint64_t i : {4, 5, 6}) p.PeriphDraw(D(i), true);
  p.BeginFocus(true);
  p.FocusDraw(D(1), true), p.FocusDraw(D(2), true);
  FocusAct o = p.FocusDraw(D(100), false);
  FocusAct c1 = p.FocusDraw(D(4), true), c2 = p.FocusDraw(D(5, 99), true), c3 = p.FocusDraw(D(6), true);
  FocusAct ce = p.FocusOther();
  Check(o.composite == 1 && c1.defer && !c2.defer && c2.replay == 1 && !c3.defer && ce.composite == 0 && ce.replay == 0,
        "plan: a different draw mid-run replays what was deferred, the rest stock");
  p.EndFocus();
  // frame 4: run B ends early (the focus has 4, 5 only)
  p.BeginPeriph();
  for (uint64_t i : {1, 2}) p.PeriphDraw(D(i), true);
  p.PeriphDraw(D(100), false);
  for (uint64_t i : {4, 5, 6}) p.PeriphDraw(D(i), true);
  p.BeginFocus(true);
  p.FocusDraw(D(1), true), p.FocusDraw(D(2), true), p.FocusDraw(D(100), false);
  FocusAct d1 = p.FocusDraw(D(4), true), d2 = p.FocusDraw(D(5), true);
  FocusAct de = p.FocusDraw(D(101), false);
  Check(d1.defer && d2.defer && de.replay == 2 && de.composite == 0, "plan: a run that ends before its slice replays");
  p.EndFocus();
  Check(p.Stats().why[kWhyShort] == 1 && p.Stats().why[kWhyMismatch] == 1, "plan: why counters");
  // frame 5: the prediction is now (1, 2) and (4, 5); the focus run is (4, 5, 6): slice complete -> composite, then 6
  p.BeginPeriph();
  for (uint64_t i : {1, 2}) p.PeriphDraw(D(i), true);
  for (uint64_t i : {4, 5, 6}) p.PeriphDraw(D(i), true);
  Check(p.SliceDraws(2) == 2, "plan: the prediction follows the last focus pass");
  p.BeginFocus(true);
  p.FocusDraw(D(1), true), p.FocusDraw(D(2), true), p.FocusDraw(D(100), false);
  FocusAct e1 = p.FocusDraw(D(4), true), e2 = p.FocusDraw(D(5), true), e3 = p.FocusDraw(D(6), true);
  Check(e1.defer && e2.defer && !e3.defer && e3.composite == 2, "plan: a run longer than its slice: composite, then the rest stock");
  p.EndFocus();
  // wrong constants: nothing deferred, the runs still learnt
  p.BeginPeriph();
  for (uint64_t i : {1, 2, 4, 5, 6}) p.PeriphDraw(D(i), true);
  p.BeginFocus(false);
  Check(!p.FocusDraw(D(1), true).defer && !p.FocusDraw(D(2), true).defer, "plan: constants differ, nothing deferred");
  p.EndFocus();
  Check(p.Prediction().size() == 1 && p.Prediction()[0].size() == 2, "plan: the run still learnt");

  // an id twice in the prediction is never merged; a slice keeps one composite state
  EyePlan q;
  q.BeginPeriph();
  q.BeginFocus(true);
  for (uint64_t i : {7, 8, 7}) q.FocusDraw(D(i), true);
  q.EndFocus();
  q.BeginPeriph();
  Check(q.PeriphDraw(D(7), true) == 0 && q.PeriphDraw(D(8), true) == 1, "plan: an ambiguous id is not merged");
  EyePlan r;
  r.BeginPeriph();
  r.BeginFocus(true);
  for (uint64_t i : {1, 2, 3}) r.FocusDraw(D(i), true);
  r.EndFocus();
  r.BeginPeriph();
  DrawRef s2 = D(2);
  s2.state = 9;
  Check(r.PeriphDraw(D(1), true) == 1 && r.PeriphDraw(s2, true) == 0 && r.PeriphDraw(D(3), true) == 1,
        "plan: a draw with another composite state stays out of the slice");
  r.BeginFocus(true);
  FocusAct f1 = r.FocusDraw(D(1), true), f2 = r.FocusDraw(s2, true);
  Check(f1.defer && f2.replay == 1, "plan: ... and the focus run replays");
  r.EndFocus();
  // the prediction keeps the two largest runs, in pass order
  EyePlan t;
  t.BeginPeriph();
  t.BeginFocus(true);
  t.FocusDraw(D(1, 0, 5), true), t.FocusDraw(D(90), false);
  t.FocusDraw(D(2, 0, 50), true), t.FocusDraw(D(91), false);
  t.FocusDraw(D(3, 0, 20), true);
  t.EndFocus();
  Check(t.Prediction().size() == 2 && t.Prediction()[0][0] == 2 && t.Prediction()[1][0] == 3, "plan: two largest runs, pass order");
}

void Composite() {
  using namespace pept;
  DepthStencil d;
  uint8_t clear = 0xaa;
  Check(CompositeOk(d, Blend(), 0, &clear) == kCoOk && clear == 0, "composite: depth >= with write, no stencil");
  Blend b;
  b.anyBlendOrLogic = true;
  Check(CompositeOk(d, b, 0, nullptr) == kCoBlend, "composite: blending refused");
  b = Blend();
  b.sampleMask = 0xfffffffe;
  Check(CompositeOk(d, b, 0, nullptr) == kCoBlend, "composite: partial sample mask refused");
  DepthStencil nw = d;
  nw.depthWrite = false;
  Check(CompositeOk(nw, Blend(), 0, nullptr) == kCoDepth, "composite: no depth write refused");
  DepthStencil eq = d;
  eq.depthFunc = kEqual;
  Check(CompositeOk(eq, Blend(), 0, nullptr) == kCoDepth, "composite: depth == refused");
  DepthStencil st = d;
  st.stencil = true, st.readMask = 0x80, st.writeMask = 0x0f;
  st.front = st.back = {kKeep, kKeep, kReplace, kNotEqual};
  Check(CompositeOk(st, Blend(), 0x83, &clear) == kCoOk && (clear & 0x80) == 0, "composite: cockpit-masked stencil accepted, clear passes");
  DepthStencil inc = st;
  inc.front.pass = kIncrSat;
  Check(CompositeOk(inc, Blend(), 0x83, nullptr) == kCoStencilOps, "composite: increment refused");
  DepthStencil df = st;
  df.back.depthFail = kReplace;
  Check(CompositeOk(df, Blend(), 0x83, nullptr) == kCoStencilOps, "composite: depth-fail write refused");
  DepthStencil once = d;  // the first fragment's write makes the next fail: "first fragment wins"
  once.stencil = true, once.readMask = 0x01, once.writeMask = 0x01;
  once.front = once.back = {kKeep, kKeep, kReplace, kNotEqual};
  Check(CompositeOk(once, Blend(), 0x01, nullptr) == kCoStencilTest, "composite: a test the run's own writes change refused");
  DepthStencil never = d;
  never.stencil = true, never.front = never.back = {kKeep, kKeep, kKeep, kNever};
  Check(CompositeOk(never, Blend(), 0, nullptr) == kCoNoClear, "composite: no passing stencil value refused");
}

void Constants() {
  using namespace pept;
  std::vector<uint8_t> per(2176), last(2176), cur(2176);
  uint32_t seed = 5;
  for (size_t i = 0; i < per.size(); i += 4) {
    seed = seed * 1664525u + 1013904223u;
    const float v = static_cast<float>(static_cast<int>(seed >> 9 & 0xfff) - 2048) / 512.0f;
    memcpy(&per[i], &v, 4);
  }
  last = per;
  const float fp[4] = {2.6024809f, 0, -0.1086803f, 0}, fq[4] = {0, 2.6354752f, -0.00031966f, 0};
  memcpy(&last[16 * 16], fp, 16);
  memcpy(&last[16 * 17], fq, 16);
  const float size[4] = {0, 0, 1132, 1120};
  memcpy(&last[16 * 44], size, 16);
  RowPlan plan;
  for (uint32_t r : {20u, 21u, 22u, 23u, 35u, 44u, 60u}) plan.read[11][r] = 1;
  plan.src[11][20] = plan.src[11][21] = kRowVp;
  plan.src[11][44] = kRowLast;
  plan.read[11][61] = 1, plan.src[11][61] = kRowDeferred;
  ViewBufs P, L, F;
  P.b[11] = per.data(), P.n[11] = 2176;
  L.b[11] = last.data(), L.n[11] = 2176;
  const float cx = -0.1090000f, cy = 0.0002535f;
  uint32_t ucx, ucy;
  memcpy(&ucx, &cx, 4), memcpy(&ucy, &cy, 4);
  std::vector<uint8_t> used[kSlots];
  Check(PredictFocus(plan, P, L, static_cast<uint64_t>(ucx) | static_cast<uint64_t>(ucy) << 32, used), "constants: predicted");
  pep::FocusP f;
  f.sx = fp[0], f.sy = fq[1], f.cx = cx, f.cy = cy;
  float x[4], y[4];
  pep::BuildVpRows(reinterpret_cast<const float*>(&per[0]), reinterpret_cast<const float*>(&per[16]),
                   reinterpret_cast<const float*>(&per[32]), f, x, y);
  Check(!memcmp(&used[11][16 * 20], x, 16) && !memcmp(&used[11][16 * 21], y, 16), "constants: VP rows by BuildVpRows");
  Check(!memcmp(&used[11][16 * 44], size, 16) && !memcmp(&used[11][16 * 22], &per[16 * 22], 16), "constants: last-focus and shared rows");
  cur = used[11];
  F.b[11] = cur.data(), F.n[11] = 2176;
  Check(VerifyFocus(plan, used, F) == 0, "constants: the upload equal to the prediction passes");
  cur[16 * 61] ^= 1;
  Check(VerifyFocus(plan, used, F) == 0, "constants: a deferred row is not checked");
  cur[16 * 35 + 3] ^= 0x80;
  Check(VerifyFocus(plan, used, F) == 1 + 11 * 1000 + 35, "constants: one bit of a shared row is caught");
  cur[16 * 35 + 3] ^= 0x80, cur[16 * 21 + 5] ^= 1;
  Check(VerifyFocus(plan, used, F) == 1 + 11 * 1000 + 21, "constants: one bit of a VP row is caught");

  JitterTable j;
  uint64_t out = 0;
  j.Learn(1, 10, 100), j.Learn(2, 20, 100);
  Check(j.Find(2, &out) && out == 20 && !j.Find(3, &out), "jitter: learnt phases found");
  j.Learn(3, 30, 101);
  Check(!j.Find(1, &out) && j.Find(3, &out) && j.Size() == 1, "jitter: a moved focus centre clears the table");
}

// A pixel shader of DCS's motion-vector shape (as fxc compiles DCS's, /Gis keeps the order) and a vertex shader.
const char kHlsl[] = R"(
cbuffer cPerView : register(b7) { float4 pv[151]; }
cbuffer cTc : register(b11) { float4 tc[136]; }
cbuffer cDraw : register(b0) { float4 colour; float4 offs; }
struct VO { float4 pos : SV_Position; float4 world : COLOR0; float2 uv : TEXCOORD0; };
VO vs(float3 p : POSITION, float2 uv : TEXCOORD0) {
  VO o;
  float4 w = float4(p + offs.xyz, 1);
  o.pos = float4(dot(w, tc[20]), dot(w, tc[21]), dot(w, tc[22]), dot(w, tc[23]));
  o.world = w;
  o.uv = uv;
  return o;
}
struct PO { float4 o0 : SV_Target0; float4 o1 : SV_Target1; float4 o2 : SV_Target2; };
PO ps(VO i) {
  PO o;
  float4 c;
  c.x = dot(i.world, tc[20]); c.y = dot(i.world, tc[21]); c.z = dot(i.world, tc[22]); c.w = dot(i.world, tc[23]);
  float2 prev = float2(dot(c, pv[32]), dot(c, pv[33])) / dot(c, pv[35]);
  float2 cur = c.xy / c.w;
  float2 m = (prev - cur) * float2(0.5, 0.5);
  m = m * float2(asuint(pv[106].xy));
  o.o0 = colour * float4(i.uv, 1, 1) * pv[107].w;
  o.o1 = float4(i.uv * 0.5, colour.z, 1);
  o.o2.xy = m * float2(1.0, -1.0);
  o.o2.zw = i.uv;
  return o;
}
)";

struct Rig {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  pD3DCompile compile = nullptr;
  bool ok = false;
} g;

std::vector<uint8_t> BuildEntry(const char* entry, const char* target) {
  std::vector<uint8_t> out;
  ID3DBlob *code = nullptr, *msg = nullptr;
  if (SUCCEEDED(g.compile(kHlsl, sizeof(kHlsl) - 1, "pept", nullptr, nullptr, entry, target, D3DCOMPILE_IEEE_STRICTNESS, 0, &code, &msg)) && code)
    out.assign(static_cast<const uint8_t*>(code->GetBufferPointer()), static_cast<const uint8_t*>(code->GetBufferPointer()) + code->GetBufferSize());
  else if (msg)
    printf("     compile %s: %s\n", entry, static_cast<const char*>(msg->GetBufferPointer()));
  if (code) code->Release();
  if (msg) msg->Release();
  return out;
}

// Readback of one subresource, tight rows.
std::vector<uint8_t> Read(ID3D11Resource* r, UINT sub, UINT w, UINT h, UINT bpp, DXGI_FORMAT f) {
  D3D11_TEXTURE2D_DESC td = {w, h, 1, 1, f, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
  ID3D11Texture2D* st = nullptr;
  std::vector<uint8_t> out(static_cast<size_t>(w) * h * bpp);
  if (FAILED(g.dev->CreateTexture2D(&td, nullptr, &st))) return {};
  g.ctx->CopySubresourceRegion(st, 0, 0, 0, 0, r, sub, nullptr);
  D3D11_MAPPED_SUBRESOURCE m;
  if (SUCCEEDED(g.ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
    for (UINT y = 0; y < h; ++y) memcpy(&out[static_cast<size_t>(y) * w * bpp], static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch, static_cast<size_t>(w) * bpp);
    g.ctx->Unmap(st, 0);
  }
  st->Release();
  return out;
}

void Shaders() {
  if (!g.ok) return;
  const std::vector<uint8_t> ps = BuildEntry("ps", "ps_5_0");
  if (ps.empty()) return Check(false, "shaders: compile");
  pept::MvShape mv;
  Check(pept::FindMvShape(ps.data(), ps.size(), &mv) && mv.input == 1 && mv.output == 2, "shaders: motion-vector shape found (v1 -> o2)");
  uint8_t r7[pept::kMaxRows] = {}, r11[pept::kMaxRows] = {};
  Check(pept::ReadRows(ps.data(), ps.size(), 7, r7) && pept::ReadRows(ps.data(), ps.size(), 11, r11), "shaders: rows read");
  Check(r7[32] && r7[33] && r7[35] && !r7[34] && r7[106] && r7[107] && r11[20] && r11[23] && !r11[24], "shaders: the rows are the ones read");
  // the patcher's new options: copy v1 to a new output; index from cb9
  static const pep::ViewRow rows7[] = {{107, 0x8}};
  static const pep::PsViewBuffer bufs[] = {{7, rows7, 1}};
  pep::PsPatchOpts o;
  o.bufs = bufs, o.nBufs = 1, o.copyInput = mv.input, o.indexSv = 5, o.indexName = "SV_ViewportArrayIndex";
  const pep::PsPatchResult a = pep::PatchPsViewSelect(ps.data(), ps.size(), o);
  Check(a.why == pep::kPwOk && a.copyOutput == 3, "shaders: input copied to o3");
  ID3D11PixelShader* p = nullptr;
  Check(a.why == pep::kPwOk && SUCCEEDED(g.dev->CreatePixelShader(a.blob.data(), a.blob.size(), nullptr, &p)), "shaders: the clone is a valid shader");
  if (p) p->Release();
  o.indexFromCb = 9;
  const pep::PsPatchResult b = pep::PatchPsViewSelect(ps.data(), ps.size(), o);
  p = nullptr;
  Check(b.why == pep::kPwOk && SUCCEEDED(g.dev->CreatePixelShader(b.blob.data(), b.blob.size(), nullptr, &p)), "shaders: index-from-constant clone valid");
  if (p) p->Release();
  o.indexFromCb = 7;
  Check(pep::PatchPsViewSelect(ps.data(), ps.size(), o).why == pep::kPwNoSlot, "shaders: index slot already declared refused");
}

// The composite on WARP: run R drawn over target T (stock) against R drawn into a cleared slice and composited; T has
// earlier content (a first draw) with depth ties against R and a stencil-marked region R must not cover.
void CompositeWarp() {
  if (!g.ok) return;
  using namespace pept;
  const std::vector<uint8_t> vsB = BuildEntry("vs", "vs_5_0"), psB = BuildEntry("ps", "ps_5_0");
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11PixelShader* psCopy = nullptr;
  MvShape mv;
  FindMvShape(psB.data(), psB.size(), &mv);
  static const pep::ViewRow rows7[] = {{107, 0x8}};
  static const pep::PsViewBuffer bufs[] = {{7, rows7, 1}};
  pep::PsPatchOpts o;
  o.bufs = bufs, o.nBufs = 1, o.copyInput = mv.input, o.indexFromCb = 9;
  const pep::PsPatchResult pc = pep::PatchPsViewSelect(psB.data(), psB.size(), o);
  if (FAILED(g.dev->CreateVertexShader(vsB.data(), vsB.size(), nullptr, &vs)) || FAILED(g.dev->CreatePixelShader(psB.data(), psB.size(), nullptr, &ps)) ||
      pc.why != pep::kPwOk || FAILED(g.dev->CreatePixelShader(pc.blob.data(), pc.blob.size(), nullptr, &psCopy)))
    return Check(false, "composite warp: shaders");
  const D3D11_INPUT_ELEMENT_DESC ie[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                         {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
  ID3D11InputLayout* il = nullptr;
  g.dev->CreateInputLayout(ie, 2, vsB.data(), vsB.size(), &il);
  constexpr UINT W = 96, H = 80;
  // a grid of triangles at varying depth; draw k reuses the same vertices with an offset (some equal: depth ties)
  std::vector<float> vb;
  std::vector<uint32_t> ib;
  constexpr int N = 12;
  for (int y = 0; y <= N; ++y)
    for (int x = 0; x <= N; ++x) {
      const float v[5] = {-6.0f + 12.0f * x / N, -5.0f + 10.0f * y / N, 8.0f + 3.0f * ((x * 5 + y * 3) % 7) / 7.0f,
                          static_cast<float>(x) / N, static_cast<float>(y) / N};
      vb.insert(vb.end(), v, v + 5);
    }
  for (int y = 0; y < N; ++y)
    for (int x = 0; x < N; ++x) {
      const uint32_t a = y * (N + 1) + x, b2 = a + 1, c = a + N + 1, d = c + 1;
      const uint32_t t[6] = {a, b2, c, b2, d, c};
      ib.insert(ib.end(), t, t + 6);
    }
  auto buf = [&](UINT bytes, UINT bind, const void* data) {
    D3D11_BUFFER_DESC bd = {(bind == D3D11_BIND_CONSTANT_BUFFER) ? (bytes + 15) / 16 * 16 : bytes, D3D11_USAGE_DEFAULT, bind, 0, 0, 0};
    std::vector<uint8_t> pad(bd.ByteWidth, 0);
    if (data) memcpy(pad.data(), data, bytes);
    D3D11_SUBRESOURCE_DATA sd = {pad.data(), 0, 0};
    ID3D11Buffer* b = nullptr;
    g.dev->CreateBuffer(&bd, &sd, &b);
    return b;
  };
  ID3D11Buffer* vbuf = buf(static_cast<UINT>(vb.size() * 4), D3D11_BIND_VERTEX_BUFFER, vb.data());
  ID3D11Buffer* ibuf = buf(static_cast<UINT>(ib.size() * 4), D3D11_BIND_INDEX_BUFFER, ib.data());
  // per-view constants: a projection (VP rows 20..23) and cPerView rows 32..35 (a reprojection), 106 dims, 107 bias
  std::vector<float> tc(136 * 4, 0.0f), pv(151 * 4, 0.0f);
  const float vp[16] = {1.2f, 0.01f, 0.05f, 0.1f, -0.02f, 1.3f, 0.02f, -0.05f, 0.0f, 0.0f, 0.0f, 1.0f, 0.001f, 0.002f, 1.0f, 0.0f};
  memcpy(&tc[4 * 20], vp, 64);
  const float rp[16] = {1.0001f, 0.0003f, 2.5f, 0.0001f, -0.0002f, 0.9998f, 1.25f, 0.0002f, 0, 0, 1, 0, 0.00001f, -0.00002f, 0.003f, 1.0f};
  memcpy(&pv[4 * 32], rp, 64);
  const uint32_t dims[4] = {W, H, 0, 0};
  memcpy(&pv[4 * 106], dims, 16);
  pv[4 * 107 + 3] = 1.0f;
  ID3D11Buffer* cbTc = buf(static_cast<UINT>(tc.size() * 4), D3D11_BIND_CONSTANT_BUFFER, tc.data());
  ID3D11Buffer* cbPv = buf(static_cast<UINT>(pv.size() * 4), D3D11_BIND_CONSTANT_BUFFER, pv.data());
  std::vector<float> inj(2 * 4, 0.0f);
  inj[3] = 1.0f, inj[7] = 1.0f;  // row 107 for both views
  ID3D11Buffer* cbInj = buf(32, D3D11_BIND_CONSTANT_BUFFER, inj.data());
  const uint32_t zero[4] = {};
  ID3D11Buffer* cbIdx = buf(16, D3D11_BIND_CONSTANT_BUFFER, zero);
  ID3D11Buffer* draws[4];
  const float dd[4][8] = {{0.5f, 0.25f, 0.75f, 1, 0, 0, 0, 0}, {0.9f, 0.1f, 0.3f, 1, 0, 0, 0, 0},   // first = model, second ties with it
                          {0.2f, 0.8f, 0.4f, 1, 0.3f, 0.2f, -0.5f, 0}, {0.6f, 0.6f, 0.1f, 1, -0.4f, 0.1f, 0.4f, 0}};
  for (int i = 0; i < 4; ++i) draws[i] = buf(32, D3D11_BIND_CONSTANT_BUFFER, dd[i]);
  // states
  D3D11_DEPTH_STENCIL_DESC ds = {};
  ds.DepthEnable = TRUE, ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL, ds.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
  ds.StencilEnable = TRUE, ds.StencilReadMask = 0x80, ds.StencilWriteMask = 0x0f;
  ds.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_NOT_EQUAL};
  ds.BackFace = ds.FrontFace;
  ID3D11DepthStencilState* dssRun = nullptr;
  g.dev->CreateDepthStencilState(&ds, &dssRun);
  uint8_t sliceStencil = 0;
  Check(CompositeOk(ToPlan(ds), Blend(), 0x83, &sliceStencil) == kCoOk, "composite warp: the run's state is composite-safe");
  D3D11_DEPTH_STENCIL_DESC dm = ds;
  dm.StencilReadMask = 0xff, dm.StencilWriteMask = 0x80;
  dm.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
  dm.BackFace = dm.FrontFace;
  ID3D11DepthStencilState* dssModel = nullptr;
  g.dev->CreateDepthStencilState(&dm, &dssModel);
  D3D11_RASTERIZER_DESC rd = {};
  rd.FillMode = D3D11_FILL_SOLID, rd.CullMode = D3D11_CULL_NONE, rd.DepthClipEnable = TRUE;
  ID3D11RasterizerState* rs = nullptr;
  g.dev->CreateRasterizerState(&rd, &rs);
  // targets: "DCS's" (3 RTs: two R8G8B8A8_UNORM, motion vectors R16G16B16A16_FLOAT) twice, and the eye arrays
  struct T {
    ID3D11Texture2D* tex[3] = {};
    ID3D11RenderTargetView* rtv[3] = {};
    ID3D11Texture2D* ds = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
    ID3D11ShaderResourceView *sd = nullptr, *ss = nullptr;
  } t[2];
  const DXGI_FORMAT fm[3] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT};
  for (auto& x : t) {
    for (int i = 0; i < 3; ++i) {
      D3D11_TEXTURE2D_DESC td = {W, H, 1, 1, fm[i], {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
      g.dev->CreateTexture2D(&td, nullptr, &x.tex[i]);
      g.dev->CreateRenderTargetView(x.tex[i], nullptr, &x.rtv[i]);
    }
    D3D11_TEXTURE2D_DESC td = {W, H, 1, 1, DXGI_FORMAT_R32G8X24_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    g.dev->CreateTexture2D(&td, nullptr, &x.ds);
    D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
    dv.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT, dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    g.dev->CreateDepthStencilView(x.ds, &dv, &x.dsv);
    D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
    sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D, sv.Texture2D.MipLevels = 1, sv.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    g.dev->CreateShaderResourceView(x.ds, &sv, &x.sd);
    sv.Format = DXGI_FORMAT_X32_TYPELESS_G8X24_UINT;
    g.dev->CreateShaderResourceView(x.ds, &sv, &x.ss);
  }
  TargetLayout tl;
  tl.nRt = 3, tl.rt[0] = fm[0], tl.rt[1] = fm[1], tl.rt[2] = fm[2], tl.wP = W, tl.hP = H, tl.wF = W, tl.hF = H, tl.mvRt = 2;
  EyeTargets eye;
  if (!eye.Create(g.dev, g.compile, tl)) return Check(false, ("composite warp: eye targets: " + eye.err).c_str());
  const D3D11_VIEWPORT vpt = {0, 0, W, H, 0, 1};
  const UINT stride = 20, off = 0;
  auto draw = [&](int i, ID3D11PixelShader* p, ID3D11DepthStencilState* d, UINT ref) {
    g.ctx->IASetInputLayout(il);
    g.ctx->IASetVertexBuffers(0, 1, &vbuf, &stride, &off);
    g.ctx->IASetIndexBuffer(ibuf, DXGI_FORMAT_R32_UINT, 0);
    g.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g.ctx->VSSetShader(vs, nullptr, 0);
    g.ctx->PSSetShader(p, nullptr, 0);
    ID3D11Buffer* cbs[14] = {draws[i], nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, cbPv, nullptr, cbIdx, nullptr, cbTc, nullptr, cbInj};
    g.ctx->VSSetConstantBuffers(0, 14, cbs);
    g.ctx->PSSetConstantBuffers(0, 14, cbs);
    g.ctx->OMSetDepthStencilState(d, ref);
    g.ctx->RSSetState(rs);
    g.ctx->RSSetViewports(1, &vpt);
    g.ctx->DrawIndexed(static_cast<UINT>(ib.size()), 0, 0);
  };
  const float z[4] = {};
  for (auto& x : t) {
    for (auto* r : x.rtv) g.ctx->ClearRenderTargetView(r, z);
    g.ctx->ClearDepthStencilView(x.dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.0f, 0);
    g.ctx->OMSetRenderTargets(3, x.rtv, x.dsv);
    draw(0, ps, dssModel, 0x80);  // the "model": marks stencil 0x80 and sets depth
  }
  // stock: draws 1..3 over target 0
  g.ctx->OMSetRenderTargets(3, t[0].rtv, t[0].dsv);
  for (int i = 1; i < 4; ++i) draw(i, ps, dssRun, 0x83);
  // merged: draws 1..3 into slice 1 (cleared), the pixel clone storing the world position; then the composite
  eye.ClearFocus(g.ctx, sliceStencil);
  ID3D11RenderTargetView* sl[4] = {eye.rtvSlice[1][0], eye.rtvSlice[1][1], eye.rtvSlice[1][2], nullptr};
  sl[pc.copyOutput] = eye.worldSlice[1];
  g.ctx->OMSetRenderTargets(4, sl, eye.dsvSlice[1]);
  for (int i = 1; i < 4; ++i) draw(i, psCopy, dssRun, 0x83);
  eye.Composite(g.ctx, 1, t[1].rtv, t[1].dsv, vpt, dssRun, 0x83, nullptr, nullptr, 0xffffffffu, cbPv, cbTc);
  g.ctx->ClearState();
  size_t diff[4] = {}, covered = 0;
  for (int i = 0; i < 3; ++i) {
    const UINT bpp = i < 2 ? 4 : 8;
    const auto a = Read(t[0].tex[i], 0, W, H, bpp, fm[i]), b = Read(t[1].tex[i], 0, W, H, bpp, fm[i]);
    for (size_t k = 0; k < a.size() / bpp; ++k) diff[i] += memcmp(&a[k * bpp], &b[k * bpp], bpp) != 0;
  }
  const auto da = Read(t[0].ds, 0, W, H, 8, DXGI_FORMAT_R32G8X24_TYPELESS), db = Read(t[1].ds, 0, W, H, 8, DXGI_FORMAT_R32G8X24_TYPELESS);
  size_t masked = 0;
  for (size_t k = 0; k < da.size() / 8; ++k) {
    diff[3] += memcmp(&da[k * 8], &db[k * 8], 5) != 0;
    covered += (da[k * 8 + 4] & 0x0f) != 0;
    masked += (da[k * 8 + 4] & 0x80) != 0;
  }
  char m[200];
  snprintf(m, sizeof(m), "composite warp: run over target = slice + composite (rt0 %zu, rt1 %zu, motion vectors %zu, depth/stencil %zu differ; %zu texels of the run, %zu masked)",
           diff[0], diff[1], diff[2], diff[3], covered, masked);
  Check(!diff[0] && !diff[1] && !diff[2] && !diff[3] && covered > 100 && masked > 100, m);

  // the periphery copy in / out: target 0 -> slice 0 -> target 1 (after clearing it): every texel, depth + stencil
  for (auto* r : t[1].rtv) g.ctx->ClearRenderTargetView(r, z);
  ID3D11Resource* tex0[3] = {t[0].tex[0], t[0].tex[1], t[0].tex[2]};
  ID3D11Resource* tex1[3] = {t[1].tex[0], t[1].tex[1], t[1].tex[2]};
  const UINT sub[3] = {0, 0, 0};
  eye.CopyIn(g.ctx, tex0, sub, t[0].sd, t[0].ss);
  eye.CopyOut(g.ctx, tex1, sub, t[1].dsv);
  g.ctx->ClearState();
  size_t cd = 0;
  for (int i = 0; i < 3; ++i) {
    const UINT bpp = i < 2 ? 4 : 8;
    const auto a = Read(t[0].tex[i], 0, W, H, bpp, fm[i]), b = Read(t[1].tex[i], 0, W, H, bpp, fm[i]);
    cd += a != b;
  }
  const auto ea = Read(t[0].ds, 0, W, H, 8, DXGI_FORMAT_R32G8X24_TYPELESS), eb = Read(t[1].ds, 0, W, H, 8, DXGI_FORMAT_R32G8X24_TYPELESS);
  size_t dsd = 0;
  for (size_t k = 0; k < ea.size() / 8; ++k) dsd += memcmp(&ea[k * 8], &eb[k * 8], 5) != 0;
  Check(cd == 0 && dsd == 0, "copy in / out: colours, depth and every stencil bit round-trip exactly");
  for (auto& x : t) {
    for (auto* r : x.rtv) r->Release();
    for (auto* r : x.tex) r->Release();
    x.dsv->Release(), x.ds->Release(), x.sd->Release(), x.ss->Release();
  }
  for (auto* d : draws) d->Release();
  vbuf->Release(), ibuf->Release(), cbTc->Release(), cbPv->Release(), cbInj->Release(), cbIdx->Release();
  dssRun->Release(), dssModel->Release(), rs->Release(), il->Release(), vs->Release(), ps->Release(), psCopy->Release();
}

void Run() {
  printf("-- per-eye pass, terrain stage (plan, composite rule, constants, WARP composite) --\n");
  Plan();
  Composite();
  Constants();
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
  g.compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
  g.ok = g.compile && SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g.dev, nullptr, &g.ctx));
  if (!g.ok) {
    QvSkip("per-eye terrain: no WARP device or d3dcompiler_47.dll\n");
    return;
  }
  Shaders();
  CompositeWarp();
  g.ctx->Release(), g.dev->Release();
  g.ok = false;
}

}  // namespace pepttest
