// rt-audit 2026-12-05 measurement round (rt_measure.h, cascade_cache.h's light-view diagnostic, terrain_count.h's live
// counters): every key 0 = nothing installed and DCS's path unchanged; on, the counts are right on the existing rigs:
// - empty indirect draws: vb_spread_test.h's WARP rig through early_shaders.h's per-pass arm (G-buffer and cascade
//   stand-ins, one draw with 2 instances, one with 0): counted per pass, the zero read back, the image and DCS's IA
//   state the same as without the counter, the spread's own counters untouched in a pass armed for the count alone;
// - cascade light diagnostic: the pure comparison, and cascade_cache_test.h's fake DCS parse (no GPU): a "light moved"
//   refusal classified (translation only, tracking the anchor; rotation), the plans the same with and without it;
// - terrain live counters: the hook per (shading model, pass), the inside-terrain flag, nothing counted when off;
#pragma once

namespace rtmtest {

// ---------------------------------------------------------------------------
// Keys off: nothing installed
// ---------------------------------------------------------------------------
void OffTests() {
  rtm::Keys k;  // all 0
  const int t0 = rtm::terrlive::g_state.load();
  rtm::Tick(k);
  Check(rtm::terrlive::g_state.load() == t0 &&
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
  // Quad Views frames counted: the frame id is g_execFrame (early_shaders.h VbFrame), whatever ran before this test.
  const uint64_t savedQuad = g_quadFrame.load();
  g_quadFrame = 1;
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
  g_quadFrame = savedQuad;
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

  // v2 histograms: ULP distance, buckets per refusal, the line's words
  {
    const float one = 1.0f, up = std::nextafter(1.0f, 2.0f), up3 = std::nextafter(std::nextafter(up, 2.0f), 2.0f);
    Check(UlpDist(one, one) == 0 && UlpDist(one, up) == 1 && UlpDist(up, one) == 1 && UlpDist(one, up3) == 3 &&
              UlpDist(0.0f, -0.0f) == 0 && UlpDist(-std::numeric_limits<float>::denorm_min(), std::numeric_limits<float>::denorm_min()) == 2,
          "light hist: ULP distance (1, 3, signed zero, across zero)");
    float W[16];
    memcpy(W, V0, sizeof(W));
    W[5] = up;  // 1 ULP on a rotation element (V0[5] = 1)
    LightDiagStats h;
    h.Add(CompareLight(V0, W, a0, a0));  // 1 ULP, ~1.19e-7
    W[5] = 1.0f + 3.4e-4f;
    h.Add(CompareLight(V0, W, a0, a0));  // a sun step
    W[5] = 1.0f;
    W[12] = 2.0f;
    h.Add(CompareLight(V0, W, a0, a0));  // translation only, 2 m
    Check(h.rotUlp[0] == 1 && h.rotUlp[1] == 1 && h.rotUlp[6] == 1 && h.rotAbs[0] == 1 && h.rotAbs[1] == 1 &&
              h.rotAbs[5] == 1 && h.trAbs[0] == 2 && h.trAbs[7] == 1 && h.trUlp[7] == 1,
          "light hist: buckets of a 1-ULP jitter, a 3.4e-4 step and a 2 m translation");
    const std::string hl = LightHistLine(3, h, 10.0, 5);
    Check(hl.rfind("cascade light hist 10.0 s block=5 CascadeShadowPass3: refusals=3 | rot_ulp 0:1 1:1 2:0", 0) == 0 &&
              hl.find("| rot_abs 0:1 <=2e-7:1 ") != std::string::npos && hl.find("| trans_abs_m 0:2 ") != std::string::npos,
          "light hist: the line's words (the parser reads them)");
    // steps: 1-ULP jitter every frame at 45 fps, a 3.4e-4 step every 6.9 s, 30 s
    LightSteps st;
    const int64_t hz = 1000000;
    float X[16];
    memcpy(X, V0, sizeof(X));
    int nSteps = 0;
    for (int fr = 0; fr <= 45 * 30; ++fr) {
      const int64_t q = int64_t(fr) * hz / 45;
      X[0] = (fr & 1) ? std::nextafter(X[0], 2.0f) : std::nextafter(X[0], -2.0f);
      if (fr && fr % int(6.9 * 45) == 0) X[5] += 3.4e-4f, ++nSteps;
      st.Add(X, q, hz);
    }
    const std::string sl = LightStepLine(2, st, 30.0, 6);
    Check(st.parses == 45 * 30 + 1 && st.changed == 45 * 30 && st.steps == static_cast<uint64_t>(nSteps) &&
              st.ivN == st.steps - 1 && st.iv[4] == st.ivN && st.f2fUlp[1] + st.f2fUlp[2] >= 45 * 30 - nSteps &&
              sl.rfind("cascade light steps 30.0 s block=6 CascadeShadowPass2: parses=1351 ", 0) == 0 &&
              sl.find("| interval_s n=") != std::string::npos,
          "light steps: jitter every frame, a step every 6.9 s: steps counted, intervals in 6-7 s, the line's words");
    st.ClearWindow();
    Check(st.parses == 0 && st.steps == 0 && st.havePrev && st.lastStepQpc != 0,
          "light steps: a new window keeps the previous view and the last step's time");
  }

  // through the fake parse (cascade_cache_test.h, no GPU): two frames; the second sees a capture with another V
  const auto parseSave = g_parseOrig;
  const auto expectSave = g_expectVtbl;
  const bool onSave = g_on.load();
  const uint32_t maskSave = g_mask.load();
  const int64_t gapSave = g_gapQpc;
  uint64_t stepParses = 0;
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
      for (auto& x : g_steps) x = LightSteps{};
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
    if (diag) stepParses = g_steps[2].parses + g_steps[3].parses;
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
  Check(stepParses == 4, "light steps: every parse of the two far cascades seen (2 frames x 2), not only refusals");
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
// [Profile] Payload: the full listing of our module's functions (pure part) and the module found by address
// ---------------------------------------------------------------------------
void ProfileListTests() {
  struct C {
    uint64_t excl = 0, incl = 0;
  };
  std::unordered_map<uint64_t, C> m;
  const uint64_t self = 3, other = 1;
  m[(self << 32) | 0x1000] = {2, 50};   // 0.2 % exclusive
  m[(self << 32) | 0x2000] = {30, 40};  // 3 %
  m[(self << 32) | 0x3000] = {0, 900};  // inclusive only (a hook above DCS's code)
  m[(self << 32) | 0x4000] = {1, 1};    // 0.1 %: below any top list, still printed
  m[(other << 32) | 0x5000] = {500, 500};
  m[~0ull] = {7, 7};
  auto sym = [](uint64_t k) {
    char b[32];
    snprintf(b, sizeof(b), "active_7.dll+0x%llx", (unsigned long long)(k & 0xffffffffu));
    return std::string(b);
  };
  const std::vector<std::string> l = prof::PayloadLines(m, 1000, static_cast<int>(self), 33, 920, sym);
  Check(l.size() == 5 &&
            l[0] == " payload functions (all 4; exclusive% inclusive%): module exclusive 3.30% inclusive 92.00%" &&
            l[1] == "    3.00%    4.00%  active_7.dll+0x2000" && l[2] == "    0.20%    5.00%  active_7.dll+0x1000" &&
            l[3] == "    0.10%    0.10%  active_7.dll+0x4000" && l[4] == "    0.00%   90.00%  active_7.dll+0x3000",
        "profile payload listing: every function of our module, by exclusive then inclusive, other modules left out");
  prof::SnapshotModules();
  const int sm = prof::SelfModule();
  HMODULE mine = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&prof::SelfModule), &mine);
  Check(sm >= 0 && prof::g_modules[sm].base == reinterpret_cast<uintptr_t>(mine),
        "profile payload listing: our module found by an address inside it (the payload runs as a renamed copy)");
}

void Run() {
  ProfileListTests();
  OffTests();
  EmptyTests();
  LightTests();
  TerrainTests();
}

}  // namespace rtmtest
