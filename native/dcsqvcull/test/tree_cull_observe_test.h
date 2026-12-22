// The observer of the distant trees' compute cull (tree_cull_observe.h, [D3D] TreeCull). Pure: the state rules, one wrong
// field at a time, the mesh's cards, the lines' numbers. On WARP: quad-view frames given to it directly, with every wrong
// state, list and mesh planted in turn and counted where it belongs; then whole frames through vb_spread.h's real draw hook
// with the packing on: same image and same state as without it. QV_TCULL_ONLY=1: only these.
#pragma once

namespace tculltest {
using namespace tcull;

D3D11_DEPTH_STENCIL_DESC GoodDepth() {
  D3D11_DEPTH_STENCIL_DESC d{};
  d.DepthEnable = TRUE, d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL, d.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
  d.StencilEnable = TRUE, d.StencilReadMask = d.StencilWriteMask = 0xff;
  d.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
  d.BackFace = d.FrontFace;
  return d;
}
// What DCS had at its tree draws (flight log 2026-12-15 17:35:18).
D3D11_DEPTH_STENCIL_DESC FlownDepth() {
  D3D11_DEPTH_STENCIL_DESC d = GoodDepth();
  d.StencilReadMask = 0x03, d.StencilWriteMask = 0x3f;
  d.FrontFace = {D3D11_STENCIL_OP_REPLACE, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
  d.BackFace = d.FrontFace;
  return d;
}
D3D11_RASTERIZER_DESC2 GoodRaster() {
  D3D11_RASTERIZER_DESC2 d{};
  d.FillMode = D3D11_FILL_SOLID, d.CullMode = D3D11_CULL_NONE, d.DepthClipEnable = TRUE;
  return d;
}
void TreeMesh(uint8_t* v) {
  memset(v, 0, 720);
  for (int k = 0; k < 10; ++k) {
    float f[18] = {};
    f[0] = static_cast<float>(k), f[13] = k < 6 ? 4.0f : 5.0f;
    memcpy(v + k * 72, f, 72);
  }
}

void Pure() {
  // stencil written only where a tree passes is no trace of a hidden one; on a fail it is
  D3D11_DEPTH_STENCIL_DESC d = GoodDepth();
  Check(JudgeDepth(d) == 0, "tcull: depth on, GREATER_EQUAL, writes on, stencil replaced on pass: as assumed");
  for (int f = 0; f < 4; ++f) {
    D3D11_DEPTH_STENCIL_DESC x = d;
    D3D11_DEPTH_STENCILOP_DESC& face = f & 1 ? x.BackFace : x.FrontFace;
    (f & 2 ? face.StencilFailOp : face.StencilDepthFailOp) = D3D11_STENCIL_OP_INCR;
    if (f & 2) face.StencilFunc = D3D11_COMPARISON_EQUAL;
    char what[120];
    snprintf(what, sizeof(what), "tcull: stencil written on %s, %s face: refused", f & 2 ? "stencil fail" : "depth fail", f & 1 ? "back" : "front");
    Check(JudgeDepth(x) == kStencil, what);
    x.StencilWriteMask = 0;
    Check(JudgeDepth(x) == 0, "tcull: ... unless nothing can be written");
  }
  {  // as flown 2026-12-15 on the Germany ramp, DCS 2.9.33: REPLACE on stencil fail, but the test is ALWAYS
    const D3D11_DEPTH_STENCIL_DESC f = FlownDepth();
    Check(JudgeDepth(f) == 0, "tcull: DCS's own stencil state at a tree (ALWAYS, fail REPLACE, depth fail KEEP, pass REPLACE): as assumed");
    for (int k = 1; k < 8; ++k) {  // under any other test that operation can run
      D3D11_DEPTH_STENCIL_DESC a = f, z = f;
      a.FrontFace.StencilFunc = static_cast<D3D11_COMPARISON_FUNC>(k), z.BackFace.StencilFunc = static_cast<D3D11_COMPARISON_FUNC>(k);
      Check(JudgeDepth(a) == kStencil && JudgeDepth(z) == kStencil, "tcull: ... the same operations under a stencil test that can fail, either face: refused");
    }
    D3D11_DEPTH_STENCIL_DESC a = f, z = f;
    a.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_REPLACE, z.BackFace.StencilDepthFailOp = D3D11_STENCIL_OP_INVERT;
    Check(JudgeDepth(a) == kStencil && JudgeDepth(z) == kStencil, "tcull: ... with a write on depth fail, either face: refused");
  }
  D3D11_DEPTH_STENCIL_DESC x = d;
  x.DepthFunc = D3D11_COMPARISON_GREATER;
  D3D11_DEPTH_STENCIL_DESC y = d;
  y.DepthEnable = FALSE;
  D3D11_DEPTH_STENCIL_DESC z = d;
  z.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
  Check(JudgeDepth(x) == kDepthFn && JudgeDepth(y) == kDepthFn && JudgeDepth(z) == kDepthFn, "tcull: another depth function, test off, writes off: refused");
  const D3D11_RASTERIZER_DESC2 r = GoodRaster();
  Check(JudgeRaster(r) == 0, "tcull: solid, depth clip, no bias: as assumed");
  for (int k = 0; k < 6; ++k) {
    D3D11_RASTERIZER_DESC2 b = r;
    if (k == 0) b.DepthBias = 1;
    if (k == 1) b.SlopeScaledDepthBias = 0.5f;
    if (k == 2) b.DepthClipEnable = FALSE;
    if (k == 3) b.FillMode = D3D11_FILL_WIREFRAME;
    if (k == 4) b.ForcedSampleCount = 4;
    if (k == 5) b.ConservativeRaster = D3D11_CONSERVATIVE_RASTERIZATION_MODE_ON;
    char what[80];
    snprintf(what, sizeof(what), "tcull: raster state changed in field %d: refused", k);
    Check(JudgeRaster(b) == kRaster, what);
  }
  D3D11_TEXTURE2D_DESC t{64, 32, 1, 1, DXGI_FORMAT_R32G8X24_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE};
  D3D11_DEPTH_STENCIL_VIEW_DESC v{};
  v.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D, v.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
  const D3D11_VIEWPORT p{0, 0, 64, 32, 0, 1};
  Check(JudgeTarget(t, v, 1, p) == 0, "tcull: one plain depth texture, one viewport over all of it: as assumed");
  D3D11_TEXTURE2D_DESC ms = t, arr = t, blind = t;
  ms.SampleDesc.Count = 4, arr.ArraySize = 2, blind.BindFlags = D3D11_BIND_DEPTH_STENCIL;
  D3D11_DEPTH_STENCIL_VIEW_DESC mip = v;
  mip.Texture2D.MipSlice = 1;
  D3D11_DEPTH_STENCIL_VIEW_DESC ro = v, fix = v;
  ro.Flags = D3D11_DSV_READ_ONLY_DEPTH, fix.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
  Check(JudgeTarget(t, ro, 1, p) == kDepthTex && JudgeTarget(t, fix, 1, p) == kDepthTex, "tcull: a read-only view, fixed-point depth: refused");
  Check(JudgeTarget(ms, v, 1, p) == kDepthTex && JudgeTarget(arr, v, 1, p) == kDepthTex && JudgeTarget(blind, v, 1, p) == kDepthTex && JudgeTarget(t, mip, 1, p) == kDepthTex,
        "tcull: samples, slices, another mip, not readable: refused");
  for (int k = 0; k < 6; ++k) {
    D3D11_VIEWPORT q = p;
    (&q.TopLeftX)[k] += k < 4 ? -1.0f : k == 4 ? 0.1f : -0.1f;
    Check(JudgeTarget(t, v, 1, q) == kViewport, "tcull: the viewport differs in one field: refused");
  }
  Check(JudgeTarget(t, v, 2, p) == kViewport && JudgeTarget(t, v, 0, p) == kViewport, "tcull: two viewports or none: refused");

  uint8_t m[720];
  TreeMesh(m);
  Check(CardsKnown(m), "tcull: ten vertices of type 4 and 5: the mesh has bounds");
  const float three = 3.0f, nan = std::numeric_limits<float>::quiet_NaN();
  uint8_t other[720], bad[720];
  memcpy(other, m, 720), memcpy(bad, m, 720);
  memcpy(other + 9 * 72 + 52, &three, 4), memcpy(bad + 4 * 72 + 4, &nan, 4);
  Check(!CardsKnown(other) && !CardsKnown(bad), "tcull: one vertex of another type or not finite: no bounds");

  Acc a, b;
  Check(Recognised(a) == -1 && StateOff(a) == -1 && CostMs(a, 1e6) == -1 && TreesMin(a) == -1 && Served(a) == -1, "tcull: nothing measured reads -1, not 0");
  a.v[0].trees = 300, a.v[0].whyTrees[kOk] = 270, a.v[0].deepPasses = 3, a.v[0].passes = 4, a.v[0].why[kOk] = 8;
  b.v[1].trees = 100, b.v[1].whyTrees[kOk] = 50, b.v[1].deepPasses = 2, b.v[1].passes = 4, b.v[1].why[kOk] = 7, b.v[1].why[kBadState] = 1;
  a.deepFrames = b.deepFrames = 1, a.readTicks = b.readTicks = 12800, a.timedFrames = b.timedFrames = 1, a.ticks = 100, b.ticks = 300, b.maxTicks = 9, b.v[1].maxTrees = 77;
  Merge(a, b);
  Check(Recognised(a) == 50 && StateOff(a) == 12.5 && std::abs(CostMs(a, 1e6) - 0.3) < 1e-9 && ReadMs(a, 1e6) == 0.1 && TreesMin(a) == 50 && a.maxTicks == 9 && a.v[1].maxTrees == 77 && Served(a) == 2,
        "tcull: windows add up: the worse view's share, state and batches; cost by frame with the read-back's part");
  const auto l = Format(a, "total", 10, 500, 1e6);
  Check(l.size() == 3 && l[0].find("tree cull total: v=2 ") == 0 && l[0].find(" dcs_frames=500 ") != std::string::npos && l[0].find(" cost_ms=0.300000 ") != std::string::npos &&
            l[0].find(" recognised_pct=50.0000 ") != std::string::npos && l[0].find(" state_off_pct=12.50000 ") != std::string::npos &&
            l[2].find("tree cull total view: view=1 ") == 0 && l[2].find(" off_stages=0") != std::string::npos,
        "tcull: the lines the reader reads");
}

struct Keep {  // the globals of the two levers it rides on
  ID3D11DeviceContext* c = eshd::g_ctx;
  ID3D11Device* d = eshd::g_dev;
  DWORD top = ptiming::g_topTid.load();
  uint32_t floor = tcull::g_floorTrees, least = tcull::g_drawTrees;
  const decltype(vbsp::g_passes.load()) passes = vbsp::g_passes.load();
  uint64_t frame = ptiming::g_execFrame.load(), quad = g_quadFrame.load();
  ~Keep() {
    tcull::Stop();
    tcull::g_fault = false;
    tcull::g_floorTrees = floor, tcull::g_drawTrees = least, tcull::g_timeEvery = 16;
    tcull::g_mode = 1, tcull::g_gateOpen = false, tcull::g_checkEvery = 0, tcull::g_plant = tcull::g_tripAt = 0, tcull::g_testVs = 0, tcull::g_testSlots = {4, 7}, tcull::g_pairNeed = tcull::kPairChecks;
    bbpk::g_rt.cullVs = {};
    vbsp::g_stride = 0, vbsp::g_packK = 0, vbsp::g_disabled = false;
    vbsp::ReleaseAll();
    if (eshd::g_tiny) eshd::g_tiny->Release(), eshd::g_tiny = nullptr;  // on this test's device: the next test makes its own
    vbsp::g_passes = passes;
    eshd::g_ctx = c, eshd::g_dev = d, eshd::g_fault = false, eshd::g_stopping = false;
    ptiming::g_topTid = top, ptiming::g_execFrame = frame, g_quadFrame = quad;
    tcull::g_acc = Acc{}, tcull::g_frame = ~0ull, tcull::g_seq = 0;
  }
};

struct Rig {
  bbpktest::Rig r;
  ID3D11Texture2D* dt[6] = {};  // 4 and 5: no view of the headset
  ID3D11DepthStencilView* dsv[6] = {};
  ID3D11DepthStencilState *dss = nullptr, *dssBad = nullptr;
  ID3D11RasterizerState* rsBias = nullptr;
  ID3D11BlendState* a2c = nullptr;
  ID3D11Predicate* pred = nullptr;
  ID3D11Buffer *cbSmall = nullptr, *args2 = nullptr;  // a billboard that is no tree: b0 of 64 bytes
  ID3D11Buffer *cb0 = nullptr, *cb1 = nullptr, *cntB = nullptr, *uavB = nullptr, *vb5 = nullptr, *vbOther = nullptr;
  ID3D11ShaderResourceView* cnt = nullptr;
  ID3D11UnorderedAccessView* uav = nullptr;
  uint64_t f = 1;
  bool Make() {
    if (!r.Make()) return false;
    ID3D11Device* d = r.w.d;
    for (int v = 0; v < 6; ++v) {
      const UINT w = v < 2 ? 64 : v < 4 ? 128 : 32;
      D3D11_TEXTURE2D_DESC td{w, 64, 1, 1, DXGI_FORMAT_R32G8X24_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE};
      D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
      vd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT, vd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
      if (FAILED(d->CreateTexture2D(&td, nullptr, &dt[v])) || FAILED(d->CreateDepthStencilView(dt[v], &vd, &dsv[v]))) return false;
      r.w.c->ClearDepthStencilView(dsv[v], D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0, 0);
    }
    D3D11_DEPTH_STENCIL_DESC g = FlownDepth();
    d->CreateDepthStencilState(&g, &dss);
    g.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_INCR;
    d->CreateDepthStencilState(&g, &dssBad);
    D3D11_RASTERIZER_DESC rd{D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 7, 0, 0, TRUE};
    d->CreateRasterizerState(&rd, &rsBias);
    D3D11_BLEND_DESC bd{};
    bd.AlphaToCoverageEnable = TRUE, bd.RenderTarget[0].RenderTargetWriteMask = 15;
    bd.RenderTarget[0].SrcBlend = bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE, bd.RenderTarget[0].DestBlend = bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    bd.RenderTarget[0].BlendOp = bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    d->CreateBlendState(&bd, &a2c);
    const D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION_PREDICATE, 0};
    d->CreatePredicate(&qd, &pred);
    uint32_t c0[140] = {}, n[40] = {};
    c0[31 * 4 + 2] = 5, n[5] = 25000;
    D3D11_BUFFER_DESC b{560, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    D3D11_SUBRESOURCE_DATA sd{c0};
    d->CreateBuffer(&b, &sd, &cb0);
    d->CreateBuffer(&b, &sd, &cb1);
    b.ByteWidth = 64;
    d->CreateBuffer(&b, &sd, &cbSmall);
    const uint32_t x[5] = {18, 300, 0, 0, 0};
    D3D11_BUFFER_DESC ad{20, D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS};
    D3D11_SUBRESOURCE_DATA as{x};
    d->CreateBuffer(&ad, &as, &args2);
    b = {160, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
    sd.pSysMem = n;
    d->CreateBuffer(&b, &sd, &cntB);
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = DXGI_FORMAT_R32_UINT, sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, sv.Buffer.NumElements = 40;
    if (cntB) d->CreateShaderResourceView(cntB, &sv, &cnt);
    b = {64, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4};
    d->CreateBuffer(&b, nullptr, &uavB);
    if (uavB) d->CreateUnorderedAccessView(uavB, nullptr, &uav);
    uint8_t m[720];
    TreeMesh(m);
    const float pos[10][2] = {{-0.8f, -0.8f}, {-0.8f, 0.8f}, {0.f, 0.8f}, {0.f, -0.8f}, {0.8f, 0.8f}, {0.8f, -0.8f}, {-0.4f, -0.4f}, {-0.4f, 0.4f}, {0.4f, 0.4f}, {0.4f, -0.4f}};
    for (int k = 0; k < 10; ++k) memcpy(m + k * 72, pos[k], 8);
    b = {720, D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER};
    sd.pSysMem = m;
    d->CreateBuffer(&b, &sd, &vb5);
    const float three = 3;
    memcpy(m + 52, &three, 4);
    d->CreateBuffer(&b, &sd, &vbOther);
    Trees(25000);
    return cbSmall && args2 && dss && dssBad && rsBias && a2c && pred && cb0 && cb1 && cnt && uav && vb5 && vbOther;
  }
  void Trees(uint32_t n) {
    r.SetN(n);
    const D3D11_BOX b{20, 0, 0, 24, 1, 1};
    r.w.c->UpdateSubresource(cntB, 0, &b, &n, 0, 0);
  }
  void Bucket(uint32_t k) {
    uint32_t c0[140] = {};
    c0[31 * 4 + 2] = k;
    r.w.c->UpdateSubresource(cb0, 0, nullptr, c0, 0, 0);
  }
  ~Rig() {
    for (IUnknown* p : std::initializer_list<IUnknown*>{dt[0], dt[1], dt[2], dt[3], dt[4], dt[5], dsv[0], dsv[1], dsv[2], dsv[3], dsv[4], dsv[5], dss, dssBad, rsBias, a2c, pred, cbSmall, args2, cb0, cb1, cntB, uavB, vb5,
                                                         vbOther, cnt, uav})
      if (p) p->Release();
  }
  // DCS's state at a tree draw of view v.
  void State(int v) {
    ID3D11DeviceContext* c = r.w.c;
    ID3D11VertexShader* keep = r.right;
    ID3D11Buffer* was = r.vb;
    r.vb = vb5;
    r.Bind(keep);
    r.vb = was;
    c->OMSetRenderTargets(v < 2 ? 1 : 0, v < 2 ? &r.rtv : nullptr, dsv[v]);
    D3D11_VIEWPORT vp{0, 0, v < 2 ? 64.f : 128.f, 64, 0, 1};
    c->RSSetViewports(1, &vp);
    c->OMSetDepthStencilState(dss, 1);
    c->OMSetBlendState(nullptr, nullptr, ~0u);
    c->SetPredication(nullptr, FALSE);
    ID3D11ShaderResourceView* t[4] = {r.srv[1], r.srv[0], r.srv[2], cnt};
    c->VSSetShaderResources(4, 4, t);
    c->VSSetConstantBuffers(0, 1, &cb0);
    ID3D11Buffer* cam[2] = {cb1, cb1};
    c->VSSetConstantBuffers(10, 2, cam);
  }
};
using Plant = std::function<void(Rig&, int)>;

bool Waits() {
  for (const Stage& s : g_stage)
    if (s.busy) return true;
  return false;
}
// Counts asked for are read by the next FrameStep, never waited for. On a loaded PC WARP is slower than these empty frames and
// a sample would still be out when the numbers are taken: wait for the device, not for a fixed time.
void Settle(Rig& g) {
  if (!Waits()) return;
  D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0};
  ID3D11Query* q = nullptr;
  if (FAILED(g.r.w.d->CreateQuery(&qd, &q))) return Sleep(4);
  g.r.w.c->End(q);
  g.r.w.c->Flush();
  const ULONGLONG end = GetTickCount64() + 20000;
  while (g.r.w.c->GetData(q, nullptr, 0, 0) == S_FALSE && GetTickCount64() < end) Sleep(1);
  q->Release();
}
// Frames given to the observer directly: four passes, one tree draw each. n frames; plant: after the state of each view.
void Frames(Rig& g, int n, const Plant& plant = {}, bool packed = true, ID3D11Buffer* vb = nullptr) {
  ID3D11DeviceContext* c = g.r.w.c;
  for (int i = 0; i < n; ++i) {
    tcull::FrameStep(c, g.f++);
    for (int v = 0; v < 4; ++v) {
      g.State(v);
      if (plant) plant(g, v);
      tcull::PassBegin();
      tcull::OnTree(c, g.r.w.d, vb ? vb : g.vb5, g.r.args, 0, packed);
      c->SetPredication(nullptr, FALSE);
    }
    c->Flush();
    Settle(g);
  }
}
// Clean frames until every count asked for has come back and the next deep frame is far; the numbers then start at 0.
void Warm(Rig& g) {
  for (int i = 0; i < 2000 && (i < 40 || Waits() || g_seq % kDeepEvery != kDeepPhase + 8); ++i) Frames(g, 1);
  g_acc = Acc{};
}
// What a plant is counted as: a warm observer, then 128 frames with it.
Acc Planted(Rig& g, const Plant& plant, bool packed = true, ID3D11Buffer* vb = nullptr) {
  Warm(g);
  Frames(g, 128, plant, packed, vb);
  return g_acc;
}
void See(bool ok, const Acc& a, const char* what) {
  Check(ok, what);
  if (!ok)
    for (const std::string& l : Format(a, "test", 1, 0, 1e9)) printf("  %s\n", l.c_str());
}

std::string LostText(const Acc& a) {
  const std::string l = Format(a, "test", 1, 0, 1e9)[0];
  const size_t p = l.find(" lost_pct=") + 10;
  return l.substr(p, l.find(' ', p) - p);
}

void Direct() {
  Keep keep;
  Rig g;
  if (!g.Make()) return QvSkip("tcull: WARP or the compiler not available: observer tests\n");
  vbsp::ReleaseAll();
  ReleaseAll();
  g_acc = Acc{}, g_frame = ~0ull, g_seq = 0, g_floorTrees = g_drawTrees = 20000;
  for (ID3D11Buffer* b : {g.vb5, g.vbOther}) {  // what bb_pack.h has read back of the two meshes
    bbpk::Mesh m;
    b->AddRef();
    m.vb = b, m.usage = D3D11_USAGE_IMMUTABLE, m.state = 2, m.cards = b == g.vb5 ? 1 : 0;
    bbpk::g_meshes_.push_back(m);
  }
  bbpk::g_rt.cullVs = {4, 7};  // the packed draws' vertex shader is one it knows
  Start();
  Acc a = Planted(g, {});
  const uint64_t ok = a.v[0].why[kOk] + a.v[1].why[kOk];
  See(ok == 256 && a.v[0].passes == 128 && a.v[1].passes == 128 && a.otherPasses == 256 && Recognised(a) == 100 && StateOff(a) == 0 && TreesMin(a) == 25000 && Served(a) == 1 &&
          a.samples >= 4 && a.badCount == 0 && a.badArgs == 0 && a.bucketChanged == 0 && a.lost == 0 && a.v[0].underFloor == 0 && a.counted == a.samples && a.lost == 0 && a.deepFrames == 4 && ReadMs(a, 1e9) > 0 && a.timedFrames == 8 && CostMs(a, 1e9) > 0,
      a, "tcull: clean frames: both periphery views told from the focus ones, every tree recognised, trees and cost read");

  struct P {
    const char* what;
    uint32_t bit;
    Plant f;
  };
  const P plants[] = {
      {"stencil written on depth fail", kStencil, [](Rig& r, int) { r.r.w.c->OMSetDepthStencilState(r.dssBad, 1); }},
      {"the default depth state (LESS)", kDepthFn, [](Rig& r, int) { r.r.w.c->OMSetDepthStencilState(nullptr, 0); }},
      {"a depth bias", kRaster, [](Rig& r, int) { r.r.w.c->RSSetState(r.rsBias); }},
      {"alpha to coverage", kBlend, [](Rig& r, int) { r.r.w.c->OMSetBlendState(r.a2c, nullptr, ~0u); }},
      {"a viewport over half of the target", kViewport, [](Rig& r, int) { D3D11_VIEWPORT v{0, 0, 32, 64, 0, 1}; r.r.w.c->RSSetViewports(1, &v); }},
      {"an unordered view at the output", kUav,
       [](Rig& r, int v) { r.r.w.c->OMSetRenderTargetsAndUnorderedAccessViews(v < 2 ? 1 : 0, v < 2 ? &r.r.rtv : nullptr, r.dsv[v], 3, 1, &r.uav, nullptr); }},
      {"a predicate", kPredicate, [](Rig& r, int) { r.r.w.c->SetPredication(r.pred, FALSE); }},
      {"no count list", kInputs, [](Rig& r, int) { ID3D11ShaderResourceView* n = nullptr; r.r.w.c->VSSetShaderResources(7, 1, &n); }},
      {"no camera", kInputs, [](Rig& r, int) { ID3D11Buffer* n = nullptr; r.r.w.c->VSSetConstantBuffers(11, 1, &n); }}};
  for (const P& p : plants) {
    a = Planted(g, p.f);
    int bit = 0;
    while (!(p.bit >> bit & 1)) ++bit;
    uint64_t others = 0;
    for (int k = 0; k < kStates; ++k)
      if (k != bit) others += a.v[0].state[k] + a.v[1].state[k];
    char what[160];
    snprintf(what, sizeof(what), "tcull: planted: %s: every periphery draw counted as that and nothing else", p.what);
    See(a.v[0].state[bit] == 128 && a.v[1].state[bit] == 128 && others == 0 && StateOff(a) == 100 && Recognised(a) <= 0, a, what);
  }
  a = Planted(g, [](Rig& r, int v) { if (v == 1) r.r.w.c->OMSetDepthStencilState(r.dssBad, 1); });
  See(a.v[0].why[kOk] == 128 && a.v[1].why[kBadState] == 128 && StateOff(a) == 100 && Recognised(a) == 0, a, "tcull: planted: wrong in one eye only: that eye decides");
  g_floorTrees = 100000;
  a = Planted(g, {});
  See(a.v[0].why[kThin] == 128 && a.v[1].why[kThin] == 128 && Recognised(a) == 0 && a.v[0].underFloor == a.v[0].deepPasses && TreesMin(a) == 25000, a,
      "tcull: planted: a view under the floor: not served, not recognised");
  g_floorTrees = 20000;
  {  // the flight of 2026-12-15: in every view two billboard draws that are no trees, left by the packing, their b0 of 64 bytes and no
     // count list. Version 1 lost and asked for them again every frame: lost = 4.000 a frame, 81 % "lost".
    Warm(g);
    for (int i = 0; i < 256; ++i) {
      tcull::FrameStep(g.r.w.c, g.f++);
      for (int v = 0; v < 4; ++v) {
        g.State(v);
        tcull::PassBegin();
        tcull::OnTree(g.r.w.c, g.r.w.d, g.vb5, g.r.args, 0, true);
        ID3D11ShaderResourceView* none = nullptr;
        g.r.w.c->VSSetConstantBuffers(0, 1, &g.cbSmall);
        g.r.w.c->VSSetShaderResources(7, 1, &none);
        for (int k = 0; k < 2; ++k) tcull::OnTree(g.r.w.c, g.r.w.d, g.vbOther, k ? g.args2 : g.r.args3, k ? 0 : 20, false);
      }
      g.r.w.c->Flush();
      Settle(g);
    }
    a = g_acc;
    const std::string l = Format(a, "test", 1, 0, 1e9)[0];
    See(a.lost == 0 && a.askLost == 0 && a.full == 0 && a.samples == 48 && l.find(" lost_pct=0.0000000 ") != std::string::npos && a.badCount == 0 && a.bucketChanged == 0, a,
        "tcull: as flown: two draws a view that are no trees and have no bucket: nothing is lost");
    See(a.asks <= 12 && StateOff(a) == 0 && a.v[0].why[kOk] == 256 && a.v[0].why[kUnpacked] == 512 && a.v[1].why[kUnpacked] == 512, a,
        "tcull: as flown: each asked for once in 128 frames, the trees served under DCS's own stencil state");
    See(a.v[0].deepPasses == 8 && a.v[0].whyTrees[kUnpacked] == 8 * 337 && TreesMin(a) == 25000 + 337 && std::abs(Recognised(a) - 100.0 * 25000 / 25337) < 1e-9, a,
        "tcull: as flown: their instances are counted against the recognised share");
  }
  // the second tree draw of a pass with other targets than the first
  for (int k = 0; k < 2; ++k) {
    Warm(g);
    for (int i = 0; i < 64; ++i) {
      tcull::FrameStep(g.r.w.c, g.f++);
      for (int v = 0; v < 4; ++v) {
        g.State(v);
        tcull::PassBegin();
        tcull::OnTree(g.r.w.c, g.r.w.d, g.vb5, g.r.args, 0, true);
        if (k == 0) g.r.w.c->OMSetRenderTargets(0, nullptr, g.dsv[v ^ 1]);
        D3D11_VIEWPORT vp{0, 0, 32, 64, 0, 1};
        if (k == 1) g.r.w.c->RSSetViewports(1, &vp);
        tcull::OnTree(g.r.w.c, g.r.w.d, g.vb5, g.r.args, 0, true);
      }
      g.r.w.c->Flush();
    }
    a = g_acc;
    See(a.v[0].why[kOk] == 64 && a.v[0].state[k ? 5 : 4] == 64 && a.v[1].state[k ? 5 : 4] == 64, a,
        k ? "tcull: planted: the viewport changes within a pass: the second draw counted as that" : "tcull: planted: the depth texture changes within a pass: the second draw counted as that");
  }
  {  // a packed draw's bucket of all ones is a bucket like any other, and no list has it
    uint32_t c0[140] = {};
    c0[31 * 4 + 2] = ~0u;
    D3D11_BUFFER_DESC bd{560, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    D3D11_SUBRESOURCE_DATA sd{c0};
    ID3D11Buffer* ones = nullptr;
    g.r.w.d->CreateBuffer(&bd, &sd, &ones);
    a = Planted(g, [&](Rig& r, int) { r.r.w.c->VSSetConstantBuffers(0, 1, &ones); });
    See(ones && a.samples == 8 && a.bucketChanged == 2 && a.counted == 8 && a.badCount == 8 && a.uncompared == 0, a, "tcull: planted: a bucket of all ones: every sample compared and bad");
    if (ones) ones->Release();
  }
  {  // two draws share a record and have different buckets, every frame; the list has 0 for the first one: compared all the same
    uint32_t c0[140] = {};
    c0[31 * 4 + 2] = 6;
    D3D11_BUFFER_DESC bd{560, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    D3D11_SUBRESOURCE_DATA sd{c0};
    ID3D11Buffer* six = nullptr;
    g.r.w.d->CreateBuffer(&bd, &sd, &six);
    Warm(g);
    for (int i = 0; i < 128; ++i) {
      tcull::FrameStep(g.r.w.c, g.f++);
      for (int v = 0; v < 4; ++v) {
        g.State(v);
        tcull::PassBegin();
        ID3D11Buffer* five = nullptr;
        g.r.w.c->VSGetConstantBuffers(0, 1, &five);
        g.r.w.c->VSSetConstantBuffers(0, 1, &six);
        tcull::OnTree(g.r.w.c, g.r.w.d, g.vb5, g.r.args, 0, true);
        g.r.w.c->VSSetConstantBuffers(0, 1, &five);
        tcull::OnTree(g.r.w.c, g.r.w.d, g.vb5, g.r.args, 0, true);
        if (five) five->Release();
      }
      g.r.w.c->Flush();
      Settle(g);
    }
    a = g_acc;
    See(six && a.samples == 16 && a.counted == 16 && a.badCount == 8 && a.uncompared == 0, a, "tcull: planted: two buckets behind one record: both compared, the wrong one bad");
    // a record never seen before in every deep frame (and gone after it), its list count one short
    const uint32_t shortBy1 = 24999;
    const D3D11_BOX at{24, 0, 0, 28, 1, 1};
    g.r.w.c->UpdateSubresource(g.cntB, 0, &at, &shortBy1, 0, 0);
    uint32_t many[64][5];
    for (auto& m : many) m[0] = 18, m[1] = 25000, m[2] = m[3] = m[4] = 0;
    D3D11_BUFFER_DESC md{sizeof(many), D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS};
    D3D11_SUBRESOURCE_DATA ms{many};
    ID3D11Buffer* fresh = nullptr;
    g.r.w.d->CreateBuffer(&md, &ms, &fresh);
    Warm(g);
    UINT next = 0;
    for (int i = 0; i < 128; ++i) {
      tcull::FrameStep(g.r.w.c, g.f++);
      const bool before = (g_seq + 1) % kDeepEvery == kDeepPhase;
      for (int v = 0; v < 4; ++v) {
        g.State(v);
        tcull::PassBegin();
        tcull::OnTree(g.r.w.c, g.r.w.d, g.vb5, g.r.args, 0, true);
        g.r.w.c->VSSetConstantBuffers(0, 1, &six);
        if (g_deep || before) tcull::OnTree(g.r.w.c, g.r.w.d, g.vb5, fresh, next * 20, true);
      }
      if (g_deep) ++next;
      g.r.w.c->Flush();
      Settle(g);
    }
    a = g_acc;
    See(fresh && a.samples == 16 && a.counted == 16 && a.badCount == 8 && a.uncompared == 0 && a.lost == 0, a,
        "tcull: planted: a new record in every deep frame with a wrong list count: compared and bad");
    if (fresh) fresh->Release();
    const uint32_t zero = 0;
    g.r.w.c->UpdateSubresource(g.cntB, 0, &at, &zero, 0, 0);
    if (six) six->Release();
  }
  {  // a count list of another layout than one uint an element
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = DXGI_FORMAT_R16_UINT, sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, sv.Buffer.NumElements = 16;
    ID3D11ShaderResourceView* half = nullptr;
    g.r.w.d->CreateShaderResourceView(g.cntB, &sv, &half);
    a = Planted(g, [&](Rig& r, int) { r.r.w.c->VSSetShaderResources(7, 1, &half); });
    See(half && a.samples >= 4 && a.counted == 0 && a.uncompared == a.samples && LostText(a) == "100.0000000", a, "tcull: planted: a count list of 16-bit elements: 100 % lost");
    if (half) half->Release();
    ID3D11ShaderResourceView* none = nullptr;
    a = Planted(g, [&](Rig& r, int) { r.r.w.c->VSSetShaderResources(7, 1, &none); });
    See(a.samples >= 4 && a.counted == 0 && a.uncompared == a.samples && LostText(a) == "100.0000000", a, "tcull: planted: no count list: 100 % lost");
    Acc e;
    e.samples = 496, e.uncompared = 5;
    Check(LostText(e) == "1.0080645", "tcull: 5 of 496 samples not compared: 1.008 % lost, over the reader's limit");
    e.samples = 4998, e.uncompared = 50;
    Check(atof(LostText(e).c_str()) > 1, "tcull: 50 of 4998: just over 1 % reads as over 1 %");
    e = Acc{}, e.samples = 8, e.lost = 8, e.uncompared = 8;
    Check(LostText(e) == "100.0000000", "tcull: half not read, the other half not compared: 100 % lost");
  }
  {  // a list longer than what is copied with a draw, the bucket far down: known after the first read, then compared
    std::vector<uint32_t> n(600);
    n[550] = 25000;
    D3D11_BUFFER_DESC ld{2400, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
    D3D11_SUBRESOURCE_DATA ls{n.data()};
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = DXGI_FORMAT_R32_UINT, sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, sv.Buffer.NumElements = 600;
    ID3D11Buffer* lb = nullptr;
    ID3D11ShaderResourceView* lv = nullptr;
    g.r.w.d->CreateBuffer(&ld, &ls, &lb);
    if (lb) g.r.w.d->CreateShaderResourceView(lb, &sv, &lv);
    g.Bucket(550);
    a = Planted(g, [&](Rig& r, int) { r.r.w.c->VSSetShaderResources(7, 1, &lv); });
    See(lv && a.samples == 8 && a.counted == 8 && a.badCount == 0 && a.uncompared == 0, a, "tcull: a bucket far down a long list: compared, right");
    Warm(g);  // a record whose bucket was never read, met in a deep frame
    for (int i = 0; i < 64 && (g_seq + 1) % kDeepEvery != kDeepPhase; ++i) Frames(g, 1);
    g_acc = Acc{};
    tcull::FrameStep(g.r.w.c, g.f++);
    for (int v = 0; v < 4; ++v) {
      g.State(v);
      g.r.w.c->VSSetShaderResources(7, 1, &lv);
      tcull::PassBegin();
      tcull::OnTree(g.r.w.c, g.r.w.d, g.vb5, g.args2, 0, true);
    }
    g.r.w.c->Flush();
    for (int i = 0; i < 8; ++i) Frames(g, 1), Sleep(4);
    See(g_acc.samples == 2 && g_acc.uncompared == 2 && g_acc.unverified == 2 && g_acc.counted == 0, g_acc, "tcull: planted: ... before its bucket was ever read: counted as not compared");
    g.Bucket(5);
    if (lv) lv->Release();
    if (lb) lb->Release();
  }
  {  // a mission's reset with samples under way
    Warm(g);
    for (int i = 0; i < 64 && !g_deep; ++i) Frames(g, 1);
    const uint64_t had = g_acc.lost;
    Reset();
    See(had == 0 && g_acc.lost == 2 && g_acc.unverified == 2 && g_acc.samples == 0, g_acc, "tcull: planted: a mission's reset before the samples came back: lost, not gone");
  }
  {  // more draws in a deep frame than rows: the one wrong count (args2: 300 trees, its list says 25000) is always the last
    Warm(g);
    for (int i = 0; i < 128; ++i) {
      tcull::FrameStep(g.r.w.c, g.f++);
      for (int v = 0; v < 4; ++v) {
        g.State(v);
        tcull::PassBegin();
        for (int k = 0; k < (g_deep && v < 2 ? 64 + v : 1); ++k) tcull::OnTree(g.r.w.c, g.r.w.d, g.vb5, k == 64 ? g.args2 : g.r.args, 0, true);
      }
      g.r.w.c->Flush();
      Settle(g);
    }
    See(g_acc.samples == 512 && g_acc.badCount == 0 && g_acc.full == 4 && g_acc.unverified == 4 && atof(LostText(g_acc).c_str()) < 1, g_acc,
        "tcull: planted: one draw too many in every deep frame: under 1 % lost, but told as never compared");
  }
  a = Planted(g, [](Rig& r, int v) { if (v == 1 && g_seq % 64 == kDeepPhase) r.r.w.c->SetPredication(r.pred, FALSE); });
  See(a.unverified == 2 && a.lost == 2 && a.badCount == 0, a, "tcull: planted: a predicate in some deep frames: told as never compared");
  {  // a total asked for while a wrong count is on its way back: given out only with it
    const D3D11_BOX b{20, 0, 0, 24, 1, 1};
    const uint32_t n = 24999;
    Warm(g);
    g.r.w.c->UpdateSubresource(g.cntB, 0, &b, &n, 0, 0);
    for (int i = 0; i < 64 && !g_deep; ++i) Frames(g, 1);
    g_swapReq = true;
    Frames(g, 1);
    const bool early = g_swapDone;
    for (int i = 0; i < 2000 && !g_swapDone; ++i) Frames(g, 1);
    See(!early && g_swapDone && g_taken.deepFrames == 1 && g_taken.badCount == 2, g_taken, "tcull: planted: a total asked for before a wrong count came back: waits for it");
    g_swapReq = g_swapDone = false;
    g.Trees(25000);
  }
  {  // counts that take longer to come back than the next deep frame is away: the total still comes
    Warm(g);
    for (int i = 0; i < 64 && !g_deep; ++i) Frames(g, 1);
    for (Stage& s : g_stage)
      if (s.busy) s.frame += 40;  // as if the GPU were 40 frames behind
    g_swapReq = true;
    bool deep = false, early = false;
    for (int i = 0; i < 40; ++i) Frames(g, 1), deep |= g_deep, early |= g_swapDone;
    for (int i = 0; i < 200 && !g_swapDone; ++i) Frames(g, 1), deep |= g_deep;
    See(!early && !deep && g_swapDone && g_taken.samples == 2 && g_taken.unverified == 0, g_taken, "tcull: a total waits for slow counts: no new ones meanwhile, and it comes");
    g_swapReq = g_swapDone = false;
  }
  {  // switched on right before a deep frame would be due
    Warm(g);
    for (int i = 0; i < 64 && (g_seq + 1) % kDeepEvery != kDeepPhase; ++i) Frames(g, 1);
    Start();
    Frames(g, 1);
    const bool deep = g_deep;
    Frames(g, 60);
    See(!deep && g_acc.deepFrames == 1 && g_acc.samples == 2 && g_acc.unverified == 0, g_acc, "tcull: switched on right before a deep frame: none before the views are known");
  }
  a = Planted(g, [](Rig& r, int v) { if (v < 2 && g_deep) r.r.w.c->OMSetRenderTargets(0, nullptr, r.dsv[v + 4]); });
  See(a.samples == 0 && a.unverified == 8, a, "tcull: planted: views not known in deep frames: told as never compared");
  {  // the texture changes and stays changed: every later tree of the pass is refused; another view of the same texture is not
    ID3D11DepthStencilView* same[4] = {};
    for (int v = 0; v < 4; ++v) {
      ID3D11Resource* o = nullptr;
      D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
      g.dsv[v]->GetResource(&o), g.dsv[v]->GetDesc(&vd);
      g.r.w.d->CreateDepthStencilView(o, &vd, &same[v]);
      o->Release();
    }
    for (int k = 0; k < 2; ++k) {
      Warm(g);
      for (int i = 0; i < 64; ++i) {
        tcull::FrameStep(g.r.w.c, g.f++);
        for (int v = 0; v < 4; ++v) {
          g.State(v);
          tcull::PassBegin();
          tcull::OnTree(g.r.w.c, g.r.w.d, g.vb5, g.r.args, 0, true);
          g.r.w.c->OMSetRenderTargets(0, nullptr, k ? same[v] : g.dsv[v ^ 1]);
          for (int n = 0; n < 2; ++n) tcull::OnTree(g.r.w.c, g.r.w.d, g.vb5, g.r.args, 0, true);
        }
        g.r.w.c->Flush();
      }
      a = g_acc;
      See(same[0] && same[0] != g.dsv[0] && a.v[0].why[kOk] == (k ? 192u : 64u) && a.v[0].state[4] == (k ? 0u : 128u) && a.v[1].state[4] == (k ? 0u : 128u), a,
          k ? "tcull: another view of the same depth texture within a pass: as assumed" : "tcull: planted: the depth texture changes within a pass and stays: every later draw refused");
    }
    for (ID3D11DepthStencilView* x : same) x->Release();
  }
  {  // the list's view ends before the bucket; its buffer does not
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = DXGI_FORMAT_R32_UINT, sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, sv.Buffer.NumElements = 5;
    ID3D11ShaderResourceView* shortView = nullptr;
    g.r.w.d->CreateShaderResourceView(g.cntB, &sv, &shortView);
    a = Planted(g, [&](Rig& r, int) { r.r.w.c->VSSetShaderResources(7, 1, &shortView); });
    See(shortView && a.counted == a.samples && a.badCount == a.samples && a.samples >= 4, a, "tcull: planted: a bucket outside the list's view: every sample");
    if (shortView) shortView->Release();
  }
  a = Planted(g, [](Rig& r, int) { ID3D11Buffer* n = nullptr; r.r.w.c->VSSetConstantBuffers(0, 1, &n); });
  See(a.samples == 0 && a.lost == 8 && a.askLost <= 4 && Recognised(a) == -1, a, "tcull: planted: a tree without its constants: lost in every sample, never left out in silence, not asked again every frame");
  {  // switched off and on: nothing of the first time, and a frame step without a device's answer is a fault
    Frames(g, 20);
    Stop();
    Start();
    Frames(g, 1);
    See(g_acc.frames == 0 && g_acc.v[0].draws == 0, g_acc, "tcull: switched on again: starts from nothing");
  }
  a = Planted(g, {}, false);
  See(a.v[0].why[kUnpacked] == 128 && Recognised(a) == 0, a, "tcull: planted: draws the packing left: not recognised");
  bbpk::g_rt.cullVs = {};
  a = Planted(g, {});
  See(a.v[0].why[kShader] == 128 && Recognised(a) == 0, a, "tcull: planted: a vertex shader the bounds are not for: not recognised");
  bbpk::g_rt.cullVs = {4, 7};
  a = Planted(g, {}, true, g.vbOther);
  See(a.v[0].why[kCards] == 128 && Recognised(a) == 0, a, "tcull: planted: a mesh without bounds: not recognised");
  g.Trees(500);
  a = Planted(g, {});
  See(a.v[0].why[kFew] == 128 && Recognised(a) == 0 && TreesMin(a) == 500, a, "tcull: planted: few trees: left to the packing");
  g.Trees(25000);
  {  // the list's count differs from the draw's
    const uint32_t n = 24999;
    const D3D11_BOX b{20, 0, 0, 24, 1, 1};
    g.r.w.c->UpdateSubresource(g.cntB, 0, &b, &n, 0, 0);
    a = Planted(g, {});
    See(a.badCount >= 4 && a.badCount == a.samples, a, "tcull: planted: a list count that is not the draw's: every sample");
    g.Trees(25000);
  }
  {  // the record moves to another bucket
    Warm(g);
    g.Bucket(6);
    Frames(g, 128);
    a = g_acc;
    See(a.bucketChanged == 2, a, "tcull: planted: a record gets another bucket: seen once in each view");
    g.Bucket(5);
  }
  {  // arguments the packing would not expect
    const uint32_t x[5] = {18, 25000, 0, 0, 3};
    g.r.w.c->UpdateSubresource(g.r.args, 0, nullptr, x, 0, 0);
    a = Planted(g, {});
    See(a.badArgs == a.samples && a.samples >= 4, a, "tcull: planted: a first instance other than 0: every sample");
    g.Trees(25000);
  }
  a = Planted(g, [](Rig& r, int) { r.r.w.c->OMSetRenderTargets(1, &r.r.rtv, nullptr); });
  See(a.noTarget == 512 && a.unverified == 16 && a.v[0].draws == 0 && Recognised(a) == -1, a, "tcull: planted: no depth target: no view, no share");
  {  // six depth textures a frame, two small ones of something else first: not the Quad Views shape
    Reset();
    g_acc = Acc{};
    for (int i = 0; i < 8; ++i) {
      tcull::FrameStep(g.r.w.c, g.f++);
      for (int v : {4, 5, 0, 1, 2, 3}) {
        g.State(v);
        tcull::PassBegin();
        tcull::OnTree(g.r.w.c, g.r.w.d, g.vb5, g.r.args, 0, true);
      }
      g.r.w.c->Flush();
    }
    See(g_acc.v[0].draws == 0 && g_acc.v[1].draws == 0 && g_acc.otherPasses == 48, g_acc, "tcull: planted: six depth textures in a frame: no two of them taken for the periphery");
  }
  // a focus texture is never taken for a periphery view when DCS makes its targets anew
  std::swap(g.dsv[0], g.dsv[2]), std::swap(g.dsv[1], g.dsv[3]), std::swap(g.dt[0], g.dt[2]), std::swap(g.dt[1], g.dt[3]);
  Reset();
  g_acc = Acc{};
  Frames(g, 8);
  See(g_acc.v[0].draws == 0 && g_acc.v[1].draws == 0, g_acc, "tcull: planted: views in another shape than the Quad Views one: none is taken for the periphery");
  Check(!g_fault.load(), "tcull: no fault");
  vbsp::ReleaseAll();
  bool empty = g_recs.empty() && !g_dss.n && !g_rss.n && !g_bss.n && !g_pss.n && !g_p.dsv;
  for (const Stage& s : g_stage) empty = empty && !s.b && !s.busy;
  Check(empty, "tcull: the levers' release lets go of everything the observer held");
}

// Through vb_spread.h's hook with the packing on: the image and the state after the draw.
void Hooked() {
  Keep keep;
  Rig g;
  if (!g.Make()) return QvSkip("tcull: WARP or the compiler not available: hook tests\n");
  g_quadFrame = 1;
  eshd::g_ctx = g.r.w.c, eshd::g_dev = g.r.w.d;
  for (int k = 0; k < eshd::kDkCount; ++k) eshd::g_slot[k] = DcsQv_ContextSlot(eshd::kDkNames[k]);
  eshd::g_stopping = false, eshd::g_fault = false;
  ptiming::g_topTid = GetCurrentThreadId();
  vbsptest::FakePass gb{&vbsptest::g_vt[0], 11, "GBufferPass"};
  void* pass = &gb;
  eshd::g_passLabel[pass] = "GBufferPassData:GBufferPass";
  eshd::g_passSsao[pass] = false;
  vbsp::g_disabled = false, vbsp::g_resetReq = false;
  vbsp::ReleaseAll();
  vbsp::g_passes = 1, vbsp::g_timing = 0;
  g_testVs = VsCode(g.r.vsRight.data(), g.r.vsRight.size());
  if (!bbpk::InjectCandidates(g.r.w.d, {g.r.vsDecoy, g.r.vsRight}, {16})) return Check(false, "tcull: the packing's candidates");
  vbsp::g_stride = 256, vbsp::g_packK = 16;
  g_acc = Acc{}, g_frame = ~0ull, g_seq = 0, g_floorTrees = g_drawTrees = 20000;
  ID3D11DeviceContext* c = g.r.w.c;
  uint64_t frame = 5000;
  bool stateKept = true;
  const auto run = [&](int n) {
    std::vector<uint8_t> img;
    for (int i = 0; i < n; ++i) {
      ++frame;
      for (int v = 0; v < 4; ++v) {
        ptiming::g_execFrame = frame;
        g.State(v);
        eshd::OnBoundaryBody(pass, true, 0);
        c->DrawIndexedInstancedIndirect(g.r.args, 0);
        ID3D11DepthStencilState* ds = nullptr;
        UINT ref = 0;
        c->OMGetDepthStencilState(&ds, &ref);
        ID3D11VertexShader* vs = nullptr;
        c->VSGetShader(&vs, nullptr, nullptr);
        ID3D11Buffer* vb = nullptr;
        UINT st = 0, o = 0;
        c->IAGetVertexBuffers(0, 1, &vb, &st, &o);
        ID3D11ShaderResourceView* t[4] = {};
        c->VSGetShaderResources(4, 4, t);
        stateKept = stateKept && ds == g.dss && ref == 1 && vs == g.r.right && vb == g.vb5 && st == 72 && t[0] == g.r.srv[1] && t[3] == g.cnt;
        for (IUnknown* p : std::initializer_list<IUnknown*>{ds, vs, vb, t[0], t[1], t[2], t[3]})
          if (p) p->Release();
        eshd::OnBoundaryBody(pass, false, 0);
        if (v == 1) img = g.r.Read();
      }
      c->Flush();
      Sleep(1);
    }
    return img;
  };
  const uint64_t p0 = bbpk::c_packed.load();
  std::vector<uint8_t> off;
  for (int i = 0; i < 60 && bbpk::c_packed.load() < p0 + 8; ++i) off = run(1);
  off = run(2);
  Check(bbpk::c_packed.load() >= p0 + 8 && g_acc.frames == 0, "tcull: key off: the trees packed, the observer sees nothing");
  Start();
  const std::vector<uint8_t> on = run(80);
  size_t lit = 0;
  for (size_t i = 0; i < on.size(); i += 16) lit += on[i] != 0;
  Check(on == off && lit > 400, "tcull: through the hook: the image with the observer equals the one without");
  Check(stateKept, "tcull: through the hook: DCS's state after every draw is DCS's");
  See(Recognised(g_acc) > 90 && g_acc.v[0].why[kOk] > 60 && g_acc.v[1].why[kOk] > 60 && StateOff(g_acc) == 0 && g_acc.badCount == 0 && g_acc.samples >= 2 && g_acc.v[0].deepPasses >= 1,
      g_acc, "tcull: through the hook: both views, the packed draws recognised, mesh bounds from the packing's read-back");
  const uint64_t draws = g_acc.v[0].draws;
  vbsp::g_packK = 0;
  run(40);
  See(g_acc.v[0].why[kUnpacked] >= 39 && g_acc.v[0].draws == draws + 40, g_acc, "tcull: the packing off in flight: the draws are counted as unpacked");
  Stop();
  const uint64_t seen = g_acc.v[0].draws;
  run(2);
  Check(g_acc.v[0].draws == seen && !g_fault.load() && !eshd::g_fault.load(), "tcull: switched off: nothing more is noted, no fault");
  eshd::g_passLabel.erase(pass), eshd::g_passSsao.erase(pass);
}

// A piece shorter than the timer floor takes its share off the sum. (The refusal without a floor is the research titem's: on this line
// TimerFloorTicks has no way to fail but a reading of 0, which Start refuses with its own words.)
void Floor() {
  const double keep = g_floorTicks;
  const bool timed = g_timed;
  g_timed = true, g_floorTicks = 1e9, g_frameTicks = 0;
  Clock().Stop();
  Check(g_frameTicks < -1e8, "tcull: a piece under the floor is not rounded up to nothing");
  g_timed = timed, g_floorTicks = keep, g_frameTicks = 0;
}

void Run() {
  Pure();
  Floor();
  Direct();
  Hooked();
}
}  // namespace tculltest
