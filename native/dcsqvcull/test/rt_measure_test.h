// rt-audit 2026-12-05 measurement round (rt_measure.h, cascade_cache.h's light-view diagnostic, terrain_count.h's live
// counters): every key 0 = nothing installed and DCS's path unchanged; on, the counts are right on the existing rigs:
// - empty indirect draws: vb_spread_test.h's WARP rig through early_shaders.h's per-pass arm (G-buffer and cascade
//   stand-ins, one draw with 2 instances, one with 0): counted per pass, the zero read back, the image and DCS's IA
//   state the same as without the counter, the spread's own counters untouched in a pass armed for the count alone;
// - cascade light diagnostic: the pure comparison, and cascade_cache_test.h's fake DCS parse (no GPU): a "light moved"
//   refusal classified (translation only, tracking the anchor; rotation), the plans the same with and without it;
// - terrain live counters: the hook per (shading model, pass), the inside-terrain flag, nothing counted when off;
// - quadtree walk: on the installed edterrainGraphics41.dll (loaded without its imports) DCS's own walk runs on a
//   synthetic quadtree with our recursion and visitor call sites in it: visits and accepted items equal a replica built
//   on BoxPasses (so BoxPasses decides like DCS's plane loops, bit for bit, on random planes); the pair analysis;
//   DCS's call-site bytes back after the unpatch.
#pragma once

namespace rtmtest {

// ---------------------------------------------------------------------------
// Keys off: nothing installed
// ---------------------------------------------------------------------------
void OffTests() {
  rtm::Keys k;  // all 0
  const int q0 = rtm::qtwalk::g_state.load(), t0 = rtm::terrlive::g_state.load();
  rtm::Tick(k);
  Check(rtm::qtwalk::g_state.load() == q0 && !rtm::qtwalk::g_on.load() && rtm::terrlive::g_state.load() == t0 &&
            !rtm::indempty::On() && !terrcount::g_liveOn.load() && !cascache::g_lightDiag.load(),
        "rt measure: every [RtMeasure] key 0: nothing installed, nothing on");
  Check(!vbsp::Wanted() || vbsp::g_stride.load() > 0 || vbsp::g_timing.load() != 0,
        "rt measure: keys 0: the spread's arm is not wanted because of the counters");
  Check(rtm::PassOf("GBufferPassData:GBufferPass", true, false) == rtm::kPGBuffer &&
            rtm::PassOf("CascadeShadowPassData:CascadeShadowPass2", false, true) == rtm::kPC2 &&
            rtm::PassOf("CascadeShadowPassData:CascadeShadowPass0", false, true) == rtm::kPC0 &&
            rtm::PassOf("SimplePassData:SimpleFlatShadowPass", false, false) == rtm::kPFlat &&
            rtm::PassOf("TransparentPassData:TransparentPass", false, false) == -1 &&
            rtm::PassOf("CascadeShadowPassData", false, true) == -1 && rtm::PassOf(nullptr, false, false) == -1,
        "rt measure: pass index from the label (G-buffer, cascade N, flat shadows, others -1)");
}

// ---------------------------------------------------------------------------
// Empty indirect draws (WARP, through the arm)
// ---------------------------------------------------------------------------
using vbsptest::FakePass;

// One frame: optional passes, one indirect draw each (args chosen per pass), then the frame boundary of the next frame
// (the read-back). Returns the image of the last pass.
std::vector<uint8_t> DrawIn(vbsptest::Rig& r, void* pass, uint64_t frame, ID3D11Buffer* args, bool* back) {
  ptiming::g_execFrame = frame;
  r.Bind(r.vb);
  eshd::OnBoundaryBody(pass, true, 0);
  r.w.c->DrawIndexedInstancedIndirect(args, 0);
  ID3D11Buffer* now = nullptr;
  UINT s = 0, o = 0;
  r.w.c->IAGetVertexBuffers(0, 1, &now, &s, &o);
  if (back) *back = now == r.vb && s == 72 && o == 0;
  if (now) now->Release();
  eshd::OnBoundaryBody(pass, false, 0);
  return r.Read();
}

void EmptyTests() {
  using namespace rtm::indempty;
  // pure: the aggregate of one read-back frame
  {
    Agg a;
    std::vector<Rec> recs = {{rtm::kPGBuffer, 0, UINT32_MAX, &a, 8}, {rtm::kPGBuffer, 1, 100, &a, 30},
                             {rtm::kPC3, 1, 50, nullptr}};
    const uint32_t counts[3] = {5, 0, 0};
    AddFrame(a, recs, counts);
    Check(a.sampled == 1 && a.p[rtm::kPGBuffer].draws == 2 && a.p[rtm::kPGBuffer].empty == 1 &&
              a.p[rtm::kPGBuffer].terrDraws == 1 && a.p[rtm::kPGBuffer].terrEmpty == 1 && a.p[rtm::kPGBuffer].gapN == 1 &&
              a.p[rtm::kPGBuffer].gapEmptyTicks == 100 && a.p[rtm::kPC3].empty == 1 && a.vs[&a].draws == 2 &&
              a.vs[&a].empty == 1,
          "empty indirect: one read-back frame aggregated (per pass, terrain-issued, gaps without the first draw, per VS)");
    Check(a.p[rtm::kPGBuffer].callN == 2 && a.p[rtm::kPGBuffer].callTicks == 38 && a.p[rtm::kPGBuffer].callEmptyN == 1 &&
              a.p[rtm::kPGBuffer].callEmptyTicks == 30 && a.p[rtm::kPC3].callN == 0,
          "empty indirect: the D3D call's own ticks aggregated per pass, empty apart; untimed draws left out");
    uint64_t draws[rtm::kPassN] = {}, passes[rtm::kPassN] = {};
    draws[rtm::kPGBuffer] = 20, passes[rtm::kPGBuffer] = 10;
    const std::string l = Line(10.0, 7, 8, 10, draws, passes, 10, 0, 0, 0, a, 1e9);
    Check(l.rfind("empty indirect 10.0 s block=7 every=8: frames=10 sampled=1", 0) == 0 &&
              l.find("| gbuffer draws/f=2.0 passes/f=1.00 sampled=2 empty=1 (50.0 %)") != std::string::npos &&
              l.find("total draws/f=2.0 empty/f=1.0 empty_ms/f=0.000 emptyCall_ms/f=0.000") != std::string::npos &&
              l.find("gap_us all=0.100 empty=0.100 call_us all=0.019 empty=0.030") != std::string::npos,
          "empty indirect: the window line's words (the parser reads them)");
  }
  vbsptest::Rig r;
  if (!r.Make()) {
    QvSkip("empty indirect: WARP or the compiler not available: draw path tests\n");
    return;
  }
  ID3D11Buffer* argsEmpty = nullptr;
  {
    static const uint32_t a0[5] = {18, 0, 0, 0, 0};
    D3D11_BUFFER_DESC bd{20, D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, 0};
    D3D11_SUBRESOURCE_DATA sd{a0, 0, 0};
    r.w.d->CreateBuffer(&bd, &sd, &argsEmpty);
  }
  ID3D11DeviceContext* const savedCtx = eshd::g_ctx;
  ID3D11Device* const savedDev = eshd::g_dev;
  const DWORD savedTop = ptiming::g_topTid.load();
  const uint64_t savedFrame = ptiming::g_execFrame.load();
  eshd::g_ctx = r.w.c, eshd::g_dev = r.w.d;
  for (int k = 0; k < eshd::kDkCount; ++k) eshd::g_slot[k] = DcsQv_ContextSlot(eshd::kDkNames[k]);
  eshd::g_stopping = false, eshd::g_fault = false;
  ptiming::g_topTid = GetCurrentThreadId();
  FakePass gb{&vbsptest::g_vt[0], 11, "GBufferPass"};
  FakePass c2{&vbsptest::g_vt[0], 18, "CascadeShadowPass2"};
  FakePass tr{&vbsptest::g_vt[0], 15, "TransparentPass"};
  eshd::g_passLabel[&gb] = "GBufferPassData:GBufferPass";
  eshd::g_passLabel[&c2] = "CascadeShadowPassData:CascadeShadowPass2";
  eshd::g_passLabel[&tr] = "TransparentPassData:TransparentPass";
  for (void* p : {static_cast<void*>(&gb), static_cast<void*>(&c2), static_cast<void*>(&tr)}) eshd::g_passSsao[p] = false;
  vbsp::g_disabled = false;
  vbsp::g_resetReq = false;
  vbsp::ReleaseAll();
  vbsp::g_stride = 0, vbsp::g_timing = 0, vbsp::g_passes = 1, vbsp::g_timePasses = 0;
  g_on = false;
  ReleaseAll();

  // off: stock pictures, nothing armed, nothing counted
  bool back = false;
  const uint64_t d0 = c_draws[rtm::kPGBuffer].load() + c_draws[rtm::kPC2].load();
  const std::vector<uint8_t> stockFull = DrawIn(r, &gb, 9000, r.args, &back);
  const bool armedOff = eshd::AnyArmed();
  const std::vector<uint8_t> stockEmpty = DrawIn(r, &c2, 9001, argsEmpty, nullptr);
  Check(!stockFull.empty() && !armedOff && !eshd::AnyArmed() &&
            c_draws[rtm::kPGBuffer].load() + c_draws[rtm::kPC2].load() == d0,
        "empty indirect: off: nothing armed, nothing counted");

  // on (spread off): G-buffer draw with 2 instances, cascade 2 draw with 0, a transparent pass not counted
  g_on = true;
  g_every = 1;
  const uint64_t seen0 = vbsp::c_drawsSeen.load(), stock0 = vbsp::c_drawsStock.load(), ind0 = vbsp::c_indirect.load(),
                 arm0 = vbsp::c_passesArmed.load(), cArm0 = c_armed.load();
  {
    std::lock_guard<std::mutex> lock(g_aggMu);
    g_agg = Agg{};
  }
  bool backOn = false;
  const uint64_t gb0 = c_draws[rtm::kPGBuffer].load(), cc0 = c_draws[rtm::kPC2].load();
  vbsp::FrameStep(r.w.c, r.w.d, 9100);  // frame 9100 sampled (every 1)
  const std::vector<uint8_t> onFull = DrawIn(r, &gb, 9100, r.args, &backOn);
  const std::vector<uint8_t> onEmpty = DrawIn(r, &c2, 9100, argsEmpty, nullptr);
  ptiming::g_execFrame = 9100;
  r.Bind(r.vb);
  eshd::OnBoundaryBody(&tr, true, 0);
  const bool trArmed = eshd::AnyArmed();
  eshd::OnBoundaryBody(&tr, false, 0);
  for (uint64_t f = 9101; f < 9140; ++f) {  // the next frames' boundaries read the counts back (WARP: at once or soon)
    r.w.c->Flush();
    vbsp::FrameStep(r.w.c, r.w.d, f);
    std::lock_guard<std::mutex> lock(g_aggMu);
    if (g_agg.sampled) break;
  }
  Agg a;
  {
    std::lock_guard<std::mutex> lock(g_aggMu);
    a = g_agg;
  }
  Check(onFull == stockFull && onEmpty == stockEmpty && backOn,
        "empty indirect: on: the pictures equal the stock ones bit for bit, DCS's VB binding back");
  Check(c_draws[rtm::kPGBuffer].load() == gb0 + 1 && c_draws[rtm::kPC2].load() == cc0 + 1 && !trArmed &&
            c_armed.load() >= cArm0 + 2,
        "empty indirect: on: one draw counted in the G-buffer pass, one in cascade 2; the transparent pass not armed");
  Check(a.sampled == 1 && a.p[rtm::kPGBuffer].draws == 1 && a.p[rtm::kPGBuffer].empty == 0 &&
            a.p[rtm::kPC2].draws == 1 && a.p[rtm::kPC2].empty == 1,
        "empty indirect: the instance counts read back: G-buffer 2 instances (not empty), cascade 2 zero (empty)");
  Check(a.p[rtm::kPGBuffer].callN == 1 && a.p[rtm::kPC2].callN == 1 && a.p[rtm::kPC2].callEmptyN == 1 &&
            a.p[rtm::kPC2].callEmptyTicks > 0,
        "empty indirect: both draws' D3D calls timed through the real hook (the cascade one as empty)");
  Check(vbsp::c_drawsSeen.load() == seen0 && vbsp::c_drawsStock.load() == stock0 && vbsp::c_indirect.load() == ind0 &&
            vbsp::c_passesArmed.load() == arm0,
        "empty indirect: passes armed for the count alone leave the spread's counters untouched");
  Check(!eshd::AnyArmed() && eshd::g_vt[eshd::g_slot[eshd::kDIdxInd]] != eshd::kHooks[eshd::kDIdxInd],
        "empty indirect: the pass end takes the arm out of the table");

  // on with the spread on in the G-buffer pass: still spread (same picture), and counted
  {
    vbsp::g_stride = 256;
    vbsp::g_window.fetch_add(1);
    vbsp::g_resetReq = true;
    const uint64_t sp0 = vbsp::c_drawsSpread.load(), g1 = c_draws[rtm::kPGBuffer].load();
    bool b2 = false;
    const std::vector<uint8_t> both = DrawIn(r, &gb, 9200, r.args, &b2);
    Check(both == stockFull && b2 && vbsp::c_drawsSpread.load() == sp0 + 1 && c_draws[rtm::kPGBuffer].load() == g1 + 1,
          "empty indirect: with the spread on in the G-buffer pass the draw is spread (same picture) and counted");
    vbsp::g_stride = 0;
    vbsp::g_resetReq = true;
    vbsp::FrameStep(r.w.c, r.w.d, 9201);
  }
  // off again: nothing armed
  g_on = false;
  {
    const uint64_t g2 = c_draws[rtm::kPGBuffer].load();
    const std::vector<uint8_t> off2 = DrawIn(r, &gb, 9300, r.args, nullptr);
    Check(off2 == stockFull && c_draws[rtm::kPGBuffer].load() == g2 && !eshd::AnyArmed(),
          "empty indirect: off again: nothing armed, nothing counted");
  }
  vbsp::ReleaseAll();
  ReleaseAll();
  {
    std::lock_guard<std::mutex> lock(g_aggMu);
    g_agg = Agg{};
  }
  for (void* p : {static_cast<void*>(&gb), static_cast<void*>(&c2), static_cast<void*>(&tr)})
    eshd::g_passLabel.erase(p), eshd::g_passSsao.erase(p);
  if (argsEmpty) argsEmpty->Release();
  eshd::g_ctx = savedCtx, eshd::g_dev = savedDev;
  ptiming::g_topTid = savedTop;
  ptiming::g_execFrame = savedFrame;
  g_every = 8;
}

// ---------------------------------------------------------------------------
// Cascade light-view diagnostic
// ---------------------------------------------------------------------------
void LightTests() {
  using namespace cascache;
  float V0[16] = {0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1};  // a rotation (x -> z, z -> -x), no translation
  const float a0[3] = {100, 5, 200}, a1[3] = {103, 5, 196};
  float V1[16];
  memcpy(V1, V0, sizeof(V1));
  // translation that follows the anchor: dt = dA R
  for (int c = 0; c < 3; ++c)
    V1[12 + c] = V0[12 + c] + float((a1[0] - a0[0]) * V0[c] + (a1[1] - a0[1]) * V0[4 + c] + (a1[2] - a0[2]) * V0[8 + c]);
  LightDelta d = CompareLight(V0, V1, a0, a1);
  Check(!d.rot && d.trans && !d.col3 && TracksCamera(d) == 1 && std::fabs(d.transLen - 5.0) < 1e-6,
        "light diag: a translation that follows the camera anchor: translation only, tracks (+), |dt| 5 m");
  for (int c = 0; c < 3; ++c) V1[12 + c] = V0[12 + c] - (V1[12 + c] - V0[12 + c]);
  d = CompareLight(V0, V1, a0, a1);
  Check(TracksCamera(d) == -1, "light diag: the opposite sign tracks (-)");
  memcpy(V1, V0, sizeof(V1));
  V1[1] = 1e-4f;
  d = CompareLight(V0, V1, a0, a0);
  Check(d.rot && !d.trans && std::fabs(d.maxRot - 1e-4) < 1e-9, "light diag: one rotation element changed: rotation, its delta");
  d = CompareLight(V0, V0, a0, a1);
  Check(!d.rot && !d.trans && !d.col3, "light diag: the same view: nothing changed");
  LightDiagStats s;
  s.Add(CompareLight(V0, V1, a0, a0));
  const std::string line = LightDiagLine(2, s, 10.0, 4);
  Check(line.rfind("cascade light diag 10.0 s block=4 CascadeShadowPass2: light-moved refusals=1 | rotation changed=1", 0) == 0,
        "light diag: the line's words (the parser reads them)");

  // through the fake parse (cascade_cache_test.h, no GPU): two frames; the second sees a capture with another V
  const auto parseSave = g_parseOrig;
  const auto expectSave = g_expectVtbl;
  const bool onSave = g_on.load();
  const uint32_t maskSave = g_mask.load();
  const int64_t gapSave = g_gapQpc;
  auto run = [&](bool diag, bool rotate, Plan out[2], uint64_t* n, uint64_t* rot, uint64_t* tracks) {
    cctest::SetupFakes();
    cctest::ResetState();
    g_parseOrig = &cctest::FakeParse;
    g_expectVtbl = cctest::g_moduleVt;
    g_gapQpc = 0;
    g_mask = 0xc;
    g_on = true;
    g_disabled = false;
    {
      std::lock_guard<std::mutex> lock(g_diagLock);
      for (auto& x : g_diag) x = LightDiagStats{};
    }
    g_lightDiag = diag;
    cctest::g_anchor = 10.0f;
    cctest::g_camX = 0;
    cctest::ParseFrame();  // first frame: forced refresh
    // a capture of the light view as it is now, for cascades 2 and 3 (data indices 1 and 0)
    for (int di : {0, 1}) {
      Slot& sl = g_slot[di];
      std::lock_guard<std::mutex> lock(g_lock);
      const Plan& p = sl.plans[sl.newest];
      sl.tag.valid = true, sl.tag.gen = p.gen, sl.tag.frame = p.frame, sl.tag.size = p.size;
      memcpy(sl.tag.V, p.V, 64), memcpy(sl.tag.P, p.P, 64), sl.tag.win = p.win;
      memcpy(sl.tag.anchor, p.anchor, sizeof(sl.tag.anchor));
    }
    cctest::g_anchor = 12.5f;  // the camera moved 2.5 m in x; the light view's translation follows it
    if (rotate) cctest::g_V[1] = 1e-3f;
    else cctest::g_V[12] += 2.5f;
    cctest::ParseFrame();
    for (int di : {0, 1}) out[di] = g_slot[di].plans[g_slot[di].newest];
    std::lock_guard<std::mutex> lock(g_diagLock);
    *n = g_diag[2].n + g_diag[3].n;
    *rot = g_diag[2].rot + g_diag[3].rot;
    *tracks = g_diag[2].tracksPlus + g_diag[3].tracksPlus;
  };
  Plan off[2], on[2], rotP[2];
  uint64_t nOff = 0, rOff = 0, tOff = 0, nOn = 0, rOn = 0, tOn = 0, nR = 0, rR = 0, tR = 0;
  const uint64_t light0 = 0;
  run(false, false, off, &nOff, &rOff, &tOff);
  const uint64_t lightOff = g_st.reason[2][kRLight].load() + g_st.reason[3][kRLight].load();
  run(true, false, on, &nOn, &rOn, &tOn);
  const uint64_t lightOn = g_st.reason[2][kRLight].load() + g_st.reason[3][kRLight].load();
  run(true, true, rotP, &nR, &rR, &tR);
  bool samePlans = true;
  for (int di : {0, 1})
    samePlans = samePlans && off[di].mode == on[di].mode && memcmp(off[di].P, on[di].P, 64) == 0 &&
                memcmp(off[di].V, on[di].V, 64) == 0 && off[di].gen == on[di].gen;
  Check(lightOff == 2 && lightOn == 2 && lightOff > light0, "light diag: the fake parse refuses both far cascades for \"light moved\"");
  Check(nOff == 0 && samePlans, "light diag: off: nothing counted; on: the same plans (mode, proj, view, generation) as off");
  Check(nOn == 2 && rOn == 0 && tOn == 2, "light diag: on: 2 refusals, translation only, tracking the camera anchor");
  Check(nR == 2 && rR == 2, "light diag: a rotated light view: 2 refusals with the rotation changed");
  g_lightDiag = false;
  g_on = onSave;
  g_mask = maskSave;
  g_parseOrig = parseSave;
  g_expectVtbl = expectSave;
  g_gapQpc = gapSave;
  cctest::ResetState();
}

// ---------------------------------------------------------------------------
// Terrain live counters
// ---------------------------------------------------------------------------
int g_depthSeen = -1;
void __fastcall FakeTerrainRender(void*, int, void*, uint32_t) { g_depthSeen = terrcount::g_depth; }

void TerrainTests() {
  const auto origSave = terrcount::g_orig;
  const bool onSave = terrcount::g_on.load(), liveSave = terrcount::g_liveOn.load();
  terrcount::g_orig = &FakeTerrainRender;
  alignas(16) uint8_t self[0x820] = {};
  *reinterpret_cast<int64_t*>(self + 0x810) = -0x21;  // empty LOD list
  {
    std::lock_guard<std::mutex> lock(terrcount::g_mutex);
    terrcount::g_live.clear();
    terrcount::g_stats.clear();
  }
  terrcount::g_on = false, terrcount::g_liveOn = false;
  g_depthSeen = -1;
  terrcount::Hook(self, 3, nullptr, 0);
  bool none;
  {
    std::lock_guard<std::mutex> lock(terrcount::g_mutex);
    none = terrcount::g_live.empty() && terrcount::g_stats.empty();
  }
  Check(none && g_depthSeen == 0, "terrain rt: off: the call passes through, nothing counted, not marked inside");
  terrcount::g_on = true, terrcount::g_liveOn = true;
  terrcount::g_passTag = rtm::kPC1;
  terrcount::Hook(self, 3, nullptr, 0);
  terrcount::Hook(self, 3, nullptr, 0);
  terrcount::g_passTag = rtm::kPGBuffer;
  terrcount::Hook(self, 7, nullptr, 0);
  terrcount::g_passTag = -1;
  terrcount::Hook(self, 7, nullptr, 0);
  std::map<std::pair<int, int>, terrcount::LiveStat> m;
  {
    std::lock_guard<std::mutex> lock(terrcount::g_mutex);
    m = terrcount::g_live;
  }
  Check(g_depthSeen == 1 && terrcount::g_depth == 0, "terrain rt: on: inside the render call the thread is marked, after it not");
  Check(m.size() == 3 && m[{3, rtm::kPC1}].calls == 2 && m[{7, rtm::kPGBuffer}].calls == 1 && m[{7, -1}].calls == 1 &&
            m[{3, rtm::kPC1}].lodPasses == 2,
        "terrain rt: on: calls per (shading model, pass)");
  const std::string l = rtm::terrlive::Lines(m, 2.0, 1e9, 10.0, 5);
  Check(l.rfind("terrain rt 10.0 s block=5: frames=2 calls/f=2.0", 0) == 0 && l.find("| shading 3 c1: calls/f=1.00") != std::string::npos &&
            l.find("| shading 7 other: calls/f=0.50") != std::string::npos,
        "terrain rt: the line's words (the parser reads them)");
  {
    std::lock_guard<std::mutex> lock(terrcount::g_mutex);
    terrcount::g_live.clear();
    terrcount::g_stats.clear();
  }
  terrcount::g_orig = origSave;
  terrcount::g_on = onSave, terrcount::g_liveOn = liveSave;
  terrcount::g_passTag = -1;
}

// ---------------------------------------------------------------------------
// Quadtree walk on DCS's own code
// ---------------------------------------------------------------------------
struct Rng {
  uint64_t s;
  uint32_t U() {
    s ^= s << 13, s ^= s >> 7, s ^= s << 17;
    return static_cast<uint32_t>(s >> 11);
  }
  double F(double lo, double hi) { return lo + (hi - lo) * (U() / 4294967296.0); }
};
struct Tree {
  alignas(16) uint8_t obj[0xa0] = {};
  std::vector<uint8_t> nodes;
  std::vector<float> boxes;
  std::vector<int> ids;
  int nNodes = 0;
};
// A full quadtree of `levels` levels over [-1000, 1000]^2, z in [0, 200]; `per` items in each node.
void Build(Tree& t, int levels, int per, Rng& g) {
  int n = 0;
  for (int l = 0, w = 1; l < levels; ++l, w *= 4) n += w;
  t.nNodes = n;
  t.nodes.assign(static_cast<size_t>(n) * 0x30, 0);
  t.boxes.clear();
  t.ids.clear();
  struct Q {
    int idx;
    float x0, y0, x1, y1;
    int level;
  };
  std::vector<Q> q{{0, -1000, -1000, 1000, 1000, 0}};
  int next = 1;
  for (size_t h = 0; h < q.size(); ++h) {
    const Q c = q[h];
    uint8_t* nd = t.nodes.data() + c.idx * 0x30;
    const float nb[6] = {c.x0, c.y0, 0, c.x1, c.y1, 200};
    memcpy(nd, nb, 24);
    const int first = static_cast<int>(t.ids.size());
    memcpy(nd + 0x18, &first, 4);
    memcpy(nd + 0x1c, &per, 4);
    for (int i = 0; i < per; ++i) {
      const float sx = float(g.F(1, (c.x1 - c.x0) / 3)), sy = float(g.F(1, (c.y1 - c.y0) / 3));
      const float x = float(g.F(c.x0, c.x1 - sx)), y = float(g.F(c.y0, c.y1 - sy)), z = float(g.F(0, 150));
      const float b[6] = {x, y, z, x + sx, y + sy, z + float(g.F(1, 50))};
      t.boxes.insert(t.boxes.end(), b, b + 6);
      t.ids.push_back(static_cast<int>(1000 + t.ids.size() * 3));
    }
    int ch[4] = {-1, -1, -1, -1};
    if (c.level + 1 < levels) {
      const float mx = (c.x0 + c.x1) / 2, my = (c.y0 + c.y1) / 2;
      const float qs[4][4] = {{c.x0, c.y0, mx, my}, {mx, c.y0, c.x1, my}, {c.x0, my, mx, c.y1}, {mx, my, c.x1, c.y1}};
      for (int k = 0; k < 4; ++k) {
        ch[k] = next++;
        q.push_back({ch[k], qs[k][0], qs[k][1], qs[k][2], qs[k][3], c.level + 1});
      }
    }
    memcpy(nd + 0x20, ch, 16);
  }
  *reinterpret_cast<int**>(t.obj + 0x40) = t.ids.data();
  *reinterpret_cast<float**>(t.obj + 0x68) = t.boxes.data();
  *reinterpret_cast<uint8_t**>(t.obj + 0x90) = t.nodes.data();
}
struct Frustum {
  alignas(16) uint8_t b[0x1b0] = {};
  rtm::qtwalk::Plane* P() { return reinterpret_cast<rtm::qtwalk::Plane*>(b); }
  void Set(int n) { memcpy(b + rtm::qtwalk::kFrCount, &n, 4); }
};
// Random planes; with `nearItems` the planes pass close to item corners (rounding at the boundary exercised).
void RandFrustum(Frustum& f, int n, Rng& g, const Tree& t, bool nearItems) {
  for (int k = 0; k < n; ++k) {
    rtm::qtwalk::Plane& p = f.P()[k];
    double a = g.F(-1, 1), b = g.F(-1, 1), c = g.F(-0.3, 0.3);
    const double len = std::sqrt(a * a + b * b + c * c) + 1e-9;
    a /= len, b /= len, c /= len;
    p.a = a, p.b = b, p.c = c;
    if (nearItems && !t.boxes.empty()) {
      const size_t i = (g.U() % (t.boxes.size() / 6)) * 6;
      const int sel = static_cast<int>(g.U() % 8);
      const float* bx = &t.boxes[i];
      const double x = (sel & 1) ? bx[3] : bx[0], y = (sel & 2) ? bx[4] : bx[1], z = (sel & 4) ? bx[5] : bx[2];
      p.d = -(y * b + x * a + z * c) + g.F(-1e-4, 1e-4);
    } else {
      p.d = g.F(-600, 600);
    }
    // the corner selectors as a frustum builder sets them (first: the corner furthest along the normal), sometimes not
    const int pv = (a >= 0 ? 1 : 0) | (b >= 0 ? 2 : 0) | (c >= 0 ? 4 : 0);
    p.first = (g.U() % 5) ? pv : static_cast<int>(g.U() % 8);
    p.second = (g.U() % 5) ? (7 - pv) : static_cast<int>(g.U() % 8);
  }
  f.Set(n);
}
// The replica of DCS's walk on BoxPasses (the test's reference).
void Ref(const Tree& t, const rtm::qtwalk::Plane* pl, int n, int node, std::vector<int>* ids, uint32_t* visits) {
  ++*visits;
  const uint8_t* nd = t.nodes.data() + node * 0x30;
  if (!rtm::qtwalk::BoxPasses(pl, n, reinterpret_cast<const float*>(nd))) return;
  int first, cnt, ch[4];
  memcpy(&first, nd + 0x18, 4);
  memcpy(&cnt, nd + 0x1c, 4);
  memcpy(ch, nd + 0x20, 16);
  for (int i = 0; i < cnt; ++i)
    if (rtm::qtwalk::BoxPasses(pl, n, &t.boxes[static_cast<size_t>(first + i) * 6])) ids->push_back(t.ids[first + i]);
  if (ch[0] == -1) return;
  for (int k = 0; k < 4; ++k) Ref(t, pl, n, ch[k], ids, visits);
}
std::atomic<uint64_t> g_visitCalls{0};
bool __fastcall TestVisit(void*, const int*, const float*) {
  g_visitCalls.fetch_add(1);
  return true;
}
// A closure the signature reader can follow as DCS's visitor does (+0x30 -> a pointer to the camera object, position at
// +0x20; +0x38 / +0x40 -> the limits; +0x50 -> the level; +0x00 / +0x20 / +0x28 -> flags; +0x08 -> the clip box).
struct FakeClosure {
  void* p[13] = {};
  uint8_t flag0 = 0, flag20 = 1, flag28 = 0;
  alignas(8) uint8_t cam[0x40] = {};
  void* camPtr = nullptr;
  double dmin = 10, dmax = 5000;
  int level = 2;
  float clip[6] = {};
  void Wire() {
    camPtr = cam;
    p[0] = &flag0, p[1] = clip, p[4] = &flag20, p[5] = &flag28, p[6] = &camPtr, p[7] = &dmin, p[8] = &dmax, p[10] = &level;
  }
};

void QuadtreeTests() {
  namespace qw = rtm::qtwalk;
  // pure: the plane test's corner selection and sign rules
  {
    qw::Plane p{1, 0, 0, -5, 0, 1};  // x - 5; first corner x hi, second x lo
    const float inside[6] = {6, 0, 0, 8, 1, 1}, straddle[6] = {4, 0, 0, 6, 1, 1}, outside[6] = {1, 0, 0, 4, 1, 1};
    Check(qw::BoxPasses(&p, 1, inside) && qw::BoxPasses(&p, 1, straddle) && !qw::BoxPasses(&p, 1, outside),
          "quadtree: plane test: in front, straddling, behind");
  }
  HMODULE m = dcsinstall::LoadBinary(L"edterrainGraphics41.dll");
  if (!m) {
    dcsinstall::Skip("quadtree walk on DCS's code");
    return;
  }
  auto* base = reinterpret_cast<uint8_t*>(m);
  Check(qw::Recognize(base), "quadtree: the installed edterrainGraphics41.dll is the analysed build (walk bytes, call sites)");
  if (!qw::Recognize(base)) {
    FreeLibrary(m);
    return;
  }
  uint8_t before[3][5];
  const uint32_t sites[3] = {qw::kRootSite, qw::kRecSite, qw::kVisitSite};
  for (int i = 0; i < 3; ++i) memcpy(before[i], base + sites[i], 5);
  qw::g_testImage = true;
  const bool patched = qw::Patch(base);
  qw::g_state = patched ? 1 : -1;
  Check(patched && base[qw::kRecSite] == 0xE8 && memcmp(before[1], base + qw::kRecSite, 5) != 0,
        "quadtree: the three call sites rewritten (with every other thread suspended)");
  if (!patched) {
    qw::g_testImage = false;
    FreeLibrary(m);
    return;
  }
  qw::g_visit = &TestVisit;  // DCS's visitor needs DCS (imports): a counting stand-in at the same call site
  const uint64_t frameSave = g_quadFrame.load();
  g_quadFrame = 600;  // kept (every 30)
  qw::g_every = 30;
  Rng g{0x9e3779b97f4a7c15ull};
  Tree t;
  Build(t, 4, 6, g);
  FakeClosure cl;
  cl.Wire();
  // off: the wrapper passes the walk through, nothing counted
  qw::g_on = false;
  {
    Frustum f;
    RandFrustum(f, 6, g, t, false);
    const uint64_t w0 = qw::c_walks.load(), v0 = g_visitCalls.load();
    qw::RootWrap(t.obj, f.b, &cl, 0);
    std::vector<int> ids;
    uint32_t visits = 0;
    Ref(t, f.P(), 6, 0, &ids, &visits);
    Check(qw::c_walks.load() == w0 && g_visitCalls.load() - v0 == ids.size(),
          "quadtree: off: DCS's walk runs as is (its visitor calls = the replica's items), nothing counted");
  }
  // on: 300 random frusta (a third with planes through item corners): DCS's walk = the replica, call for call
  qw::g_on = true;
  {
    std::lock_guard<std::mutex> lock(qw::g_recMu);
    qw::g_recs.clear();
  }
  int same = 0, total = 0, nonEmpty = 0;
  uint64_t items = 0;
  for (int it = 0; it < 300; ++it) {
    Frustum f;
    const int n = 1 + static_cast<int>(g.U() % qw::kMaxPlanes);
    RandFrustum(f, n, g, t, it % 3 == 0);
    qw::RootWrap(t.obj, f.b, &cl, 0);
    std::vector<int> ids;
    uint32_t visits = 0;
    Ref(t, f.P(), n, 0, &ids, &visits);
    qw::WalkRec w;
    {
      std::lock_guard<std::mutex> lock(qw::g_recMu);
      if (!qw::g_recs.empty()) w = std::move(qw::g_recs.back()), qw::g_recs.clear();
    }
    ++total;
    if (w.ids == ids && w.visits == visits && w.accepted == ids.size() && w.nPlanes == n && w.sigOk && w.result) ++same;
    if (!ids.empty()) ++nonEmpty;
    items += ids.size();
  }
  printf("     quadtree: %d of %d walks equal the replica (%d with items, %llu items)\n", same, total, nonEmpty,
         (unsigned long long)items);
  Check(same == total && nonEmpty > 50, "quadtree: on: DCS's walk = the BoxPasses replica (visits, accepted items, order) on 300 frusta");
  {
    qw::Sig s;
    Check(qw::ReadSig(&cl, &s) && s.level == 2 && s.dmax == 5000 && s.f20 == 1, "quadtree: the closure values read (level, limits, flags)");
  }
  // pairs: a large frustum and a smaller one inside it (same closure), plus one with another level (not grouped)
  {
    std::lock_guard<std::mutex> lock(qw::g_recMu);
    qw::g_recs.clear();
  }
  Frustum big, inner, other;
  auto box4 = [](Frustum& f, double x0, double x1, double y0, double y1) {
    qw::Plane* p = f.P();
    p[0] = {1, 0, 0, -x0, 6, 1};   // x >= x0
    p[1] = {-1, 0, 0, x1, 7, 0};   // x <= x1
    p[2] = {0, 1, 0, -y0, 5, 2};   // y >= y0
    p[3] = {0, -1, 0, y1, 7, 0};   // y <= y1
    f.Set(4);
  };
  box4(big, -600, 600, -500, 500);
  box4(inner, -200, 250, -150, 180);
  box4(other, -200, 250, -150, 180);
  qw::RootWrap(t.obj, big.b, &cl, 0);
  qw::RootWrap(t.obj, inner.b, &cl, 0);
  FakeClosure cl2 = cl;
  cl2.Wire();
  cl2.level = 3;
  qw::RootWrap(t.obj, other.b, &cl2, 0);
  std::vector<qw::WalkRec> recs;
  {
    std::lock_guard<std::mutex> lock(qw::g_recMu);
    recs.swap(qw::g_recs);
  }
  std::vector<const qw::WalkRec*> v;
  for (const qw::WalkRec& w : recs) v.push_back(&w);
  qw::PairStats ps;
  if (v.size() == 3) qw::AnalyseFrame(v, &ps);
  std::vector<int> fs;
  if (v.size() == 3)
    for (size_t i = 0; i < v[0]->ids.size(); ++i)
      if (qw::BoxPasses(inner.P(), 4, v[0]->boxes[i].data())) fs.push_back(v[0]->ids[i]);
  const bool expectExact = v.size() == 3 && fs == v[1]->ids;
  Check(v.size() == 3 && ps.walks == 3 && ps.groups == 1 && ps.pairs == 1 && ps.subset == 1 &&
            ps.exact == (expectExact ? 1u : 0u) && ps.visitsPairs == v[1]->visits,
        "quadtree: pair analysis: same closure grouped, other level not; subset and exact as the filter says");
  printf("     quadtree pair: big %u items, inner %u, filtered big %zu -> exact %d (A only %llu, filter only %llu)\n",
         v.size() == 3 ? v[0]->accepted : 0, v.size() == 3 ? v[1]->accepted : 0, fs.size(), expectExact ? 1 : 0,
         (unsigned long long)ps.extraItems, (unsigned long long)ps.missingItems);
  // unpatch: DCS's bytes back
  qw::g_on = false;
  const bool un = qw::Unpatch();
  bool back = true;
  for (int i = 0; i < 3; ++i) back = back && memcmp(before[i], base + sites[i], 5) == 0;
  Check(un && back && qw::g_state.load() == 0, "quadtree: unpatch: DCS's call-site bytes back exactly");
  qw::g_testImage = false;
  g_quadFrame = frameSave;
  qw::g_visit = nullptr;
  qw::g_walk = nullptr;
  qw::g_page = nullptr;  // the thunks pointed near the test image; the next Patch makes its own
  qw::g_base = nullptr;
  FreeLibrary(m);
}

void Run() {
  OffTests();
  EmptyTests();
  LightTests();
  TerrainTests();
  QuadtreeTests();
}

}  // namespace rtmtest
