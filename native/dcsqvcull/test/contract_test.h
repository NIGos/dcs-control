// Frame contract ([Contract] Enable; contract_frame.h, main/contract_tick.inc, contract_shm.h): the pass ids, the HMD
// view types, a synthetic quad-view frame through dpass's boundary callback (shadow cascades, flat shadow, four HMD
// views with HUD ranges, a sensor view, an unknown pass), the depth identity (learnt, confirmed, a swapped pair wins
// over the ordinal and is counted), the content time paired from a synthetic xrLocateViews ring by the frame's display
// time, a frame without xrEndFrame (content = first pass), events (mission load, scene cut) and the scene generation,
// the view-count self-check, the consecutive-frame self-checks, the summary line, the shared block round trip (suffix,
// reader heartbeat, idle header), the taps' call sites and the keys. QV_CONTRACT_ONLY=1: only these.
// QV_CONTRACT_PERF=1: the contract's render-thread cost per frame on the synthetic frame (a timing run: quiet lock, no
// DCS, not while the pilot uses the PC).
#pragma once

namespace contracttest {

namespace dfc = dcsvr_frame_contract;
using diagtest::FakePass;
using diagtest::MakePass;

// A cascade pass: the index at +0x60 (CascadeShadowPassData).
struct FakeCascade {
  FakePass p;
  uint8_t pad[0x60 - sizeof(FakePass)];
  int32_t index;
  int32_t tail;
};
static_assert(offsetof(FakeCascade, index) == 0x60, "cascade index offset");
FakeCascade MakeCascade(int i) {
  FakeCascade c{};
  c.p = MakePass("CascadeShadowPass?");
  c.index = i;
  return c;
}

// XrFrameEndInfo: type 12 at 0, next at 8, displayTime at 16.
struct FakeEndInfo {
  int32_t type = 12;
  int32_t pad = 0;
  const void* next = nullptr;
  int64_t displayTime = 0;
};

int64_t Qpc() {
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  return q.QuadPart;
}

void PassIds() {
  struct Row {
    const char* rtti;
    const char* inl;
    uint8_t want;
  };
  namespace p = dfc::pass_id;
  const Row rows[] = {
      {"", "CopyToHMDPass", p::copy_to_hmd},
      {"", "LightsBuffersPass", p::lights_buffers},
      {"", "OverlayHDRPass", p::overlay_hdr},
      {"", "OverlayLDRPass", p::overlay_ldr},
      {"SimplePassData:GUIPass", "", p::overlay_ldr},
      {"ToneMappingModule", "", p::tonemap},
      {"", "GBufferPass", p::gbuffer},
      {"GBufferLightingPassData", "", p::forward},
      {"", "CascadeShadowPass?", p::shadow_cascade},
      {"SimplePassData:SimpleFlatShadowPass", "", p::shadow_flat},
      {"", "HeightMapPass", p::terrain},
      {"SSAOPassData", "", p::forward},
      {"SimplePassData:TransparentPass", "", p::transparent},
      {"ResolverPassData", "", p::post},
      {"PassData:DLSSPass", "", p::dlss},
      {"", "Thing", p::other},
      {"", "", p::other},
  };
  int bad = 0;
  for (const Row& r : rows)
    if (fct::PassIdOf(r.rtti, r.inl) != r.want) {
      ++bad;
      printf("  pass id: '%s' / '%s' -> %u, want %u\n", r.rtti, r.inl, fct::PassIdOf(r.rtti, r.inl), r.want);
    }
  Check(bad == 0, "contract: pass ids: exact view markers and the HUD / tone-map passes before dpass's buckets");
  namespace v = dfc::view_type;
  Check(fct::HmdType(0, 4) == v::periphery_left && fct::HmdType(1, 4) == v::periphery_right &&
            fct::HmdType(2, 4) == v::focus_left && fct::HmdType(3, 4) == v::focus_right &&
            fct::HmdType(4, 4) == v::hmd_extra && fct::HmdType(0, 2) == v::stereo_left &&
            fct::HmdType(1, 2) == v::stereo_right && fct::HmdType(2, 2) == v::hmd_extra &&
            fct::HmdType(2, 0) == v::focus_left && fct::HmdType(-1, 4) == v::unknown,
        "contract: HMD view types by the CopyToHMDPass ordinal (quad, stereo, past the count)");
}

// The synthetic frame's passes.
struct Scene {
  FakeCascade c0 = MakeCascade(0), c1 = MakeCascade(1);
  FakePass flat = MakePass("FlatShadowPass"), lights = MakePass("LightsBuffersPass"), gb = MakePass("GBufferPass"),
           fwd = MakePass("LightingPass"), hud = MakePass("OverlayHDRPass"), tone = MakePass("ToneMappingPass"),
           ldr = MakePass("OverlayLDRPass"), copy = MakePass("CopyToHMDPass"), thing = MakePass("Thing"),
           nested = MakePass("GBufferPass");
  int texObj[6] = {};  // depth targets (identity only)
};

void Top(void* p) {
  dpass::OnBoundary(p, true, 0);
  dpass::OnBoundary(p, false, 0);
}

// One DCS frame: shadows, `hmd` HMD views (depth target order `order`), a sensor view, an unknown pass.
uint32_t g_depthW[4] = {2000, 2000, 2400, 2400};  // the depth targets' widths: periphery L, R, focus L, R
void RunFrame(Scene& s, int hmd, const int* order, bool sensor = true) {
  perfgov::g_frames.fetch_add(1);
  Top(&s.c0);
  Top(&s.c0);
  Top(&s.c1);
  Top(&s.flat);
  for (int v = 0; v < hmd; ++v) {
    Top(&s.lights);
    dpass::OnBoundary(&s.gb, true, 0);
    dpass::OnBoundary(&s.nested, true, 1);
    dpass::OnBoundary(&s.nested, false, 1);
    fct::OnDepth(&s.texObj[order[v]], g_depthW[order[v]]);  // fixation_depth.h's capture at the G-buffer end
    dpass::OnBoundary(&s.gb, false, 0);
    Top(&s.fwd);
    Top(&s.hud);
    Top(&s.tone);
    Top(&s.ldr);
    Top(&s.copy);
  }
  if (sensor) {
    Top(&s.lights);
    Top(&s.gb);
    Top(&s.fwd);
  }
  Top(&s.thing);
}

// The collect of a quad-view frame: two periphery / focus pairs.
void Collect(int pairs) {
  const uint32_t count = 6;
  std::vector<uint8_t> infos(static_cast<size_t>(count) * kCollectionInfoStride, 0);
  for (uint32_t i = 0; i < count; ++i) {
    float* m = reinterpret_cast<float*>(infos.data() + i * kCollectionInfoStride + kCiViewProj);
    for (int k = 0; k < 16; ++k) m[k] = static_cast<float>(i * 100 + k);
  }
  std::vector<ViewInfo> views;
  for (int i = 0; i < pairs; ++i) {
    ViewInfo per{};
    per.index = i;
    per.fr.valid = true;
    per.fr.apex = Vec3{1.0 + i, 2.0, 3.0};
    per.fr.forward = Vec3{0, 0, 1};
    per.role = 1;
    per.partner = pairs + i;
    views.push_back(per);
  }
  for (int i = 0; i < pairs; ++i) {
    ViewInfo fo{};
    fo.index = pairs + i;
    fo.fr.valid = true;
    fo.fr.apex = Vec3{1.0 + i, 2.0, 3.0};
    fo.fr.forward = Vec3{0, 0, 1};
    fo.role = 2;
    fo.partner = -1;
    views.push_back(fo);
  }
  ViewInfo other{};
  other.index = 5;
  other.role = 0;
  other.partner = -1;
  views.push_back(other);
  fct::OnCollect(count, infos.data(), views);
}

// DCS's xrLocateViews call for displayTime (the cockpit mask's ring).
void Locate(int64_t displayTime, double sim, int64_t q0) {
  namespace ct = fixdepth::cmask::ctime;
  AcquireSRWLockExclusive(&ct::g_lock);
  ct::Rec r{};
  r.q0 = q0, r.q1 = q0 + 10, r.dt = displayTime, r.sim = sim, r.simOk = true;
  ct::g_ring[ct::g_ringN % ct::kRing] = r;
  ++ct::g_ringN;
  ReleaseSRWLockExclusive(&ct::g_lock);
}

void Reset() {
  fct::g_rt = fct::Rt{};
  fct::g_map = titem::ViewMap{};
  memset(&fct::g_win, 0, sizeof(fct::g_win));
  fct::g_check = {};
  fct::g_seq = 0;
  fct::g_eventCount = 0;
  fct::g_rt.cutsSeen[0] = scenecut::g_cutsByReason[scenecut::kGap].load();
  fct::g_rt.cutsSeen[1] = scenecut::g_cutsByReason[scenecut::kJump].load() + scenecut::g_cutsByReason[scenecut::kTurn].load();
  for (int k = 1; k <= 3; ++k) fct::g_rt.missionSeen[k] = fct::g_missionCount[k].load();
  QueryPerformanceFrequency(reinterpret_cast<LARGE_INTEGER*>(&fct::g_qpcFreq));
  namespace ct = fixdepth::cmask::ctime;
  for (ct::Rec& r : ct::g_ring) r = ct::Rec{};
  ct::g_ringN = 0;
}

void On(bool on) {
  dpass::g_rt = 0;
  dpass::g_sp = 0;
  fct::g_on = on;
  if (on) dpass::g_users.fetch_or(dpass::kUserContract);
  else dpass::g_users.fetch_and(~dpass::kUserContract);
}

// Eyes of different widths (GitHub #78, eye_layouts.h): the map is learnt from them too, so the second frame's views are
// confirmed by depth and a swapped focus pair is found.
void EyeWidths() {
  int bad = 0;
  const int straight[4] = {0, 1, 2, 3}, swapped[4] = {0, 1, 3, 2};
  for (const eyelay::Layout& y : eyelay::kLayouts) {
    eyelay::Widths(y, 0.5, 520, 1120, g_depthW);
    if (y.e[0].l == eyelay::kB.l && y.e[0].u == eyelay::kB.u) g_depthW[0] = 1826, g_depthW[1] = 1700, g_depthW[2] = 1960, g_depthW[3] = 1824;
    Reset();
    On(true);
    Scene s;
    dfc::Frame f[3]{};
    for (int k = 0; k < 3; ++k) {
      Collect(2);
      RunFrame(s, 4, k == 2 ? swapped : straight);
      FakeEndInfo e;
      e.displayTime = 1000000000 + k * 11111111;
      fct::OnXrEnd(&e);
      fct::Latest(f[k]);
    }
    On(false);
    const bool ok = (f[0].flags & dfc::frame_flags::depth_learnt) && fct::g_map.learnt &&
                    (f[1].view[5].source & dfc::view_source::depth) && f[1].view[5].type == dfc::view_type::focus_left &&
                    f[2].view[5].type == dfc::view_type::focus_right && f[2].view[6].type == dfc::view_type::focus_left;
    if (!ok) printf("     layout %s (%u %u %u %u): not learnt\n", y.name, g_depthW[0], g_depthW[1], g_depthW[2], g_depthW[3]), ++bad;
  }
  g_depthW[0] = g_depthW[1] = 2000, g_depthW[2] = g_depthW[3] = 2400;
  Check(!bad, "contract: depth identity with eyes of different widths: learnt, confirmed by depth, a swapped focus pair found");
}

void Sequence() {
  Reset();
  On(true);
  Scene s;
  const int straight[4] = {0, 1, 2, 3};
  // Frame 1: quad, collect of 2 pairs, paired content time.
  Collect(2);
  RunFrame(s, 4, straight);
  const int64_t q1 = Qpc();
  Locate(1000000000, 50.000, q1 - 1000);
  FakeEndInfo e1;
  e1.displayTime = 1000000000;
  fct::OnXrEnd(&e1);
  dfc::Frame f1{};
  const bool got1 = fct::Latest(f1);
  namespace v = dfc::view_type;
  namespace ff = dfc::frame_flags;
  // views: cascade 0 (two passes), cascade 1, flat, 4 HMD, sensor
  bool viewsOk = f1.viewCount == 8 && f1.view[0].type == v::shadow_cascade && f1.view[0].index == 0 &&
                 f1.view[0].passes == 2 && f1.view[1].type == v::shadow_cascade && f1.view[1].index == 1 &&
                 f1.view[2].type == v::shadow_flat && f1.view[3].type == v::periphery_left &&
                 f1.view[4].type == v::periphery_right && f1.view[5].type == v::focus_left &&
                 f1.view[6].type == v::focus_right && f1.view[7].type == v::sensor;
  for (int i = 3; i < 7; ++i)
    viewsOk = viewsOk && (f1.view[i].flags & dfc::view_flags::closed) && (f1.view[i].flags & dfc::view_flags::hud) &&
              (f1.view[i].flags & dfc::view_flags::gbuffer) && (f1.view[i].flags & dfc::view_flags::depth_seen) &&
              f1.view[i].camera == i - 3 && f1.view[i].index == i - 3 && f1.view[i].passes == 7 &&
              f1.view[i].beginUs <= f1.view[i].endUs;
  Check(got1 && viewsOk && f1.hmdViews == 4 && f1.collectHmd == 4 && f1.collectPairs == 2,
        "contract: a quad frame's views: cascades by index (a repeated cascade is one view), flat shadow, periphery L/R, "
        "focus L/R by the CopyToHMDPass ordinal with HUD / G-buffer / depth and their collect camera, a sensor view");
  const dfc::Pass& gbp = f1.pass[dfc::pass_id::gbuffer];
  Check(f1.pass[dfc::pass_id::copy_to_hmd].count == 4 && f1.pass[dfc::pass_id::overlay_hdr].count == 4 &&
            f1.pass[dfc::pass_id::shadow_cascade].count == 3 && gbp.count == 5 && gbp.nested == 4 &&
            f1.pass[dfc::pass_id::other].count == 1 && f1.unknownPasses == 1 && f1.passCount == 4 + 4 * 7 + 3 + 1 &&
            gbp.firstBeginUs != dfc::no_us && gbp.lastEndUs >= gbp.firstBeginUs,
        "contract: pass ids per frame: top-level counts, nested counts, first begin / last end, unknown passes");
  bool hudOk = true;
  for (int i = 0; i < 4; ++i)
    hudOk = hudOk && f1.hud[i].hdrBeginUs != dfc::no_us && f1.hud[i].hdrEndUs >= f1.hud[i].hdrBeginUs &&
            f1.hud[i].ldrBeginUs >= f1.hud[i].hdrEndUs && f1.hud[i].ldrEndUs >= f1.hud[i].ldrBeginUs;
  Check(hudOk, "contract: HUD range: each HMD view's OverlayHDRPass and OverlayLDRPass begin / end");
  Check((f1.flags & ff::complete) && (f1.flags & ff::xr_end) && (f1.flags & ff::display_time) && (f1.flags & ff::pose) &&
            (f1.flags & ff::sim) && !(f1.flags & ff::pose_ambiguous) && f1.displayTime == 1000000000 &&
            f1.poseQpc == q1 - 1000 && f1.contentQpc == q1 - 1000 &&
            f1.contentSource == dfc::content_source::pose && f1.simTime == 50.0 && f1.locateCalls == 1,
        "contract: content time: DCS's xrLocateViews call paired by the frame's display time (poseQpc, model time)");
  const dfc::Camera& c2 = f1.camera[2];
  Check(f1.camera[0].role == 1 && f1.camera[0].partner == 2 && f1.camera[1].apex[0] == 2.0 && c2.role == 2 &&
            c2.partner == -1 && c2.viewProj[0] == 200.0f && c2.forward[2] == 1.0f,
        "contract: cameras: the collect's HMD views in collect order (periphery L, R, focus L, R) with view-projection");
  Check((f1.flags & ff::depth_learnt) && fct::g_map.learnt && f1.view[3].source == (dfc::view_source::ordinal |
                                                                                               dfc::view_source::collect),
        "contract: depth identity: the first clean QV-shaped frame teaches the map (its views by the ordinal)");
  // Frame 2: the same targets: confirmed by depth. Frame 3: focus pair swapped: depth wins, counted.
  Collect(2);
  RunFrame(s, 4, straight);
  Locate(1011111111, 50.011, Qpc() - 500);
  FakeEndInfo e2;
  e2.displayTime = 1011111111;
  fct::OnXrEnd(&e2);
  dfc::Frame f2{};
  fct::Latest(f2);
  const int swapped[4] = {0, 1, 3, 2};
  Collect(2);
  RunFrame(s, 4, swapped);
  Locate(1022222222, 50.022, Qpc() - 500);
  FakeEndInfo e3;
  e3.displayTime = 1022222222;
  fct::OnXrEnd(&e3);
  dfc::Frame f3{};
  fct::Latest(f3);
  namespace vs = dfc::view_source;
  Check((f2.view[5].source & vs::depth) && (f2.view[5].source & vs::ordinal) && f2.view[5].type == v::focus_left &&
            (f3.view[5].source & vs::depth) && !(f3.view[5].source & vs::ordinal) && f3.view[5].type == v::focus_right &&
            f3.view[6].type == v::focus_left && fct::g_check.depthIdMismatch == 2 && fct::g_win.depthMismatch == 2,
        "contract: depth identity confirms the ordinal; where they differ the depth target wins and is counted");
  Check(f3.seq == 3 && fct::g_check.frames == 3 && fct::g_check.contentMissing == 0 && fct::g_check.framesNoXrEnd == 0 &&
            fct::g_win.jn == 2 && fct::g_win.sn == 2 && fct::g_check.contentBackwards == 0,
        "contract: self-checks between paired frames: judder and model-time samples, nothing flagged");
  // Frame 4: no xrEndFrame (Framegen off): ends at frame 5's start, content = first pass. A mission load before frame 5.
  Collect(2);
  RunFrame(s, 4, straight);
  const uint32_t gen0 = fct::SceneGeneration();
  fct::NoteMissionEvent(2);
  scenecut::g_cutsByReason[scenecut::kGap].fetch_add(1);
  Collect(2);
  RunFrame(s, 3, straight);  // frame 5: three HMD views only
  dfc::Frame f4{};
  fct::Latest(f4);
  Check(f4.seq == 4 && !(f4.flags & ff::xr_end) && f4.contentSource == dfc::content_source::begin &&
            f4.contentQpc == f4.beginQpc && fct::g_check.framesNoXrEnd == 1 && fct::g_check.contentMissing == 1,
        "contract: a frame without xrEndFrame ends at the next frame's start; content time = its first pass");
  FakeEndInfo e5;
  e5.displayTime = 1044444444;
  fct::OnXrEnd(&e5);  // no locate record: content = first pass
  dfc::Frame f5{};
  fct::Latest(f5);
  Check(fct::SceneGeneration() == gen0 + 2 && (f5.flags & ff::scene_event) && f5.sceneGeneration == gen0 + 2 &&
            fct::g_eventCount == 2 && fct::g_events[(fct::g_eventCount - 2) % dfc::event_count].kind ==
                                          dfc::event_kind::mission_load_begin &&
            fct::g_events[(fct::g_eventCount - 1) % dfc::event_count].kind == dfc::event_kind::scene_cut_gap &&
            !(f5.flags & ff::view_count_bad) && fct::g_check.viewCountBad == 0,
        "contract: a mission load and a scene cut raise the scene generation once each; the frame after carries "
        "scene_event and is not flagged for its view count");
  // Frame 6: three HMD views without an event: flagged.
  Collect(2);
  RunFrame(s, 3, straight);
  FakeEndInfo e6;
  e6.displayTime = 1055555555;
  fct::OnXrEnd(&e6);
  dfc::Frame f6{};
  fct::Latest(f6);
  Check((f6.flags & ff::view_count_bad) && fct::g_check.viewCountBad == 1,
        "contract: HMD views != the collect's (no event): view_count_bad");
  // Frame 7: stereo (collect of one pair), two HMD views.
  Collect(1);
  RunFrame(s, 2, straight, false);
  FakeEndInfo e7;
  e7.displayTime = 1066666666;
  fct::OnXrEnd(&e7);
  dfc::Frame f7{};
  fct::Latest(f7);
  Check(f7.viewCount == 5 && f7.view[3].type == v::stereo_left && f7.view[4].type == v::stereo_right &&
            !(f7.flags & ff::view_count_bad),
        "contract: a stereo frame's two HMD views");
  // Off: nothing recorded.
  On(false);
  const uint64_t seq = fct::g_seq;
  RunFrame(s, 4, straight);
  fct::OnXrEnd(&e7);
  Check(fct::g_seq == seq, "contract: off: the render side records nothing");
  dpass::g_rt = 0;
}

void Compare() {
  dfc::Frame a{}, b{};
  fct::Window w{};
  dfc::SelfCheck c{};
  const int64_t F = 10000000;  // 10 MHz QPC
  a.seq = 1, b.seq = 2;
  a.flags = b.flags = dfc::frame_flags::display_time | dfc::frame_flags::sim | dfc::frame_flags::pose;
  a.displayTime = 0, b.displayTime = 11000000;  // +11 ms
  a.contentQpc = a.poseQpc = 100000, b.contentQpc = b.poseQpc = 100000 + 105000;  // +10.5 ms
  a.simTime = 1.000, b.simTime = 1.012;                                            // +12 ms
  fct::CompareFrames(a, b, false, F, w, c);
  const bool one = w.jn == 1 && std::fabs(w.js - 0.5) < 1e-9 && w.sn == 1 && std::fabs(w.ss - 1.5) < 1e-6 &&
                   c.contentBackwards == 0 && c.simBackwards == 0;
  fct::CompareFrames(b, a, false, F, w, c);  // backwards in content and model time
  const bool back = c.contentBackwards == 1 && c.simBackwards == 1;
  fct::Window w2{};
  dfc::SelfCheck c2{};
  fct::CompareFrames(b, a, true, F, w2, c2);  // an event between: nothing compared
  dfc::Frame d = b;
  d.seq = 3, d.displayTime = b.displayTime + 80000000;  // +80 ms display, +1 ms content
  d.contentQpc = d.poseQpc = b.contentQpc + 10000;
  d.simTime = b.simTime;
  fct::CompareFrames(b, d, false, F, w, c);
  Check(one && back && w2.jn == 0 && c2.contentBackwards == 0 && c.latencyOutliers == 1 && w.simSame == 1,
        "contract: consecutive-frame checks: d(display) - d(content), d(sim) - d(pose), backwards content / model "
        "time, outliers > 50 ms, nothing across an event");
  // [Contract] LuaCrossCheck: the pairing's model time against the Lua hook's newest DCS.getModelTime.
  dfc::Frame g{};
  g.flags = dfc::frame_flags::sim, g.simTime = 10.020, g.endQpc = 50000000;
  fct::Window lw{};
  fct::LuaCompare(g, 10.010, 50000000 - 20000, F, lw);  // 2 ms before the end: +10 ms
  fct::LuaCompare(g, 10.020, 50000000 - 1000, F, lw);   // same value
  fct::LuaCompare(g, 10.020, 50000000 + 1, F, lw);      // after the frame ended: not used
  fct::LuaCompare(g, 10.020, 50000000 - 2000000, F, lw);  // 200 ms old: not used
  dfc::Frame nosim = g;
  nosim.flags = 0;
  fct::LuaCompare(nosim, 10.0, 50000000 - 1000, F, lw);
  const bool luaOk = lw.ln == 2 && lw.lsame == 1 && std::fabs(lw.ls - 10.0) < 1e-6;
  fct::g_luaWant = false;
  fct::NoteLuaSim(5.0);
  const uint32_t seqOff = fct::g_luaSeq.load();
  fct::g_luaWant = true;
  fct::NoteLuaSim(-1.0);  // external camera: no sample
  const uint32_t seqExt = fct::g_luaSeq.load();
  fct::NoteLuaSim(5.5);
  double ls = 0;
  int64_t lq = 0;
  const bool got = fct::LuaSample(ls, lq);
  fct::g_luaWant = false;
  Check(luaOk && seqOff == seqExt && got && ls == 5.5 && lq > 0,
        "contract: Lua cross-check: newest DCS.getModelTime before the frame end (<= 100 ms old) against the pairing's; "
        "nothing while off or from an external camera");
}

void Line() {
  static fct::Window w{};
  w.frames = 900, w.hmdViews = 3600, w.shadowViews = 3600, w.sensorViews = 900, w.passes = 900 * 40;
  w.unknownPasses = 900, w.depthLearnt = true, w.depthViews = 3600, w.ctPose = 899, w.ctBegin = 1, w.xrEnd = 900;
  w.hudViews = 3600, w.events = 1;
  const float js[4] = {0.5f, -0.5f, 1.5f, -1.5f};
  for (float x : js) w.jabs[w.jn++] = std::fabs(x), w.js += x, w.jss += x * x;
  w.selfTicks = 0;
  const std::string l = fct::FormatLine(w, 10.0, 7, true, 3e9);
  const std::string want =
      "frame contract: sec=10.0 frames=900 fps=90.0 | views hmd=4.00 shadow=4.00 sensor=1.00 unknown=0 count_bad=0 "
      "depth=learnt depth_views=3600 mismatch=0 | passes=40.0 unknown_passes=900 hud=4.00 | content pose=899 begin=1 "
      "back=0 sim_back=0 sim_same=0 | judder_sd=1.291 judder_p95=1.500 judder_n=4 outliers=0 sim_step_sd=0.000 "
      "sim_n=0 | xr_end=900 events=1 scene=7 reader=1 self_us=0.00 | lua_n=0 lua_dsim=0.000 lua_dsim_sd=0.000 "
      "lua_same=0 | raw_n=0 raw_back=0 raw_same=0 raw_step_mean=0.000 raw_step_sd=0.000";
  if (l != want) printf("  got:  %s\n  want: %s\n", l.c_str(), want.c_str());
  Check(l == want, "contract: the summary line (tools\\contract_report.py parses it)");
}

// Revision 2: DCS's raw model time (raw_model_time.h, Frame::rawModelTime, frame_flags::raw_model_time).
double g_fakeRaw = 0;
double __cdecl FakeRawCall() { return g_fakeRaw; }
double __cdecl BadRawCall() { return std::numeric_limits<double>::quiet_NaN(); }
void RawModelTime() {
  // The layout: the field is the old reserved eight bytes, the frame keeps its size and offsets; the revision is 2.
  Check(sizeof(dfc::Frame) == 1472 && offsetof(dfc::Frame, rawModelTime) == 120 && offsetof(dfc::Frame, view) == 128 &&
            dfc::contract_revision == 2 && dfc::frame_flags::raw_model_time == 1024u &&
            dfc::header_flags::raw_model_time == 64u,
        "contract rev 2: Frame::rawModelTime takes the reserved eight bytes (size and offsets unchanged), revision 2, "
        "frame flag 1024, header flag 64");
  // Readers accept old and new: a revision 1 header (an old writer: no raw flag anywhere, the field 0) is usable and
  // pairs frames as before; a revision 2 one too, and its raw time is read only under the frame flag.
  {
    static dfc::Header old;
    memset(&old, 0, sizeof(old));
    old.magic = dfc::block_magic, old.version = dfc::block_version, old.structSize = sizeof(dfc::Header);
    old.flags = dfc::header_flags::active, old.revision = 1, old.ownerPid = 4242, old.frameCount = dfc::frame_count;
    old.frame[1].seq = 5, old.frame[1].displayTime = 123456;
    old.frame[1].flags = dfc::frame_flags::complete | dfc::frame_flags::display_time;
    const bool oldOk = dfc::header_usable(old, 4242) && dfc::find_frame(old, 123456) == 1 &&
                       (old.frame[1].flags & dfc::frame_flags::raw_model_time) == 0 && old.frame[1].rawModelTime == 0;
    old.revision = 2;
    old.flags |= dfc::header_flags::raw_model_time;
    old.frame[1].rawModelTime = 61.25;
    old.frame[1].flags |= dfc::frame_flags::raw_model_time;
    const bool newOk = dfc::header_usable(old, 4242) && dfc::find_frame(old, 123456) == 1 &&
                       (old.frame[1].flags & dfc::frame_flags::raw_model_time) && old.frame[1].rawModelTime == 61.25;
    Check(oldOk && newOk, "contract rev 2: a revision 1 block and a revision 2 block are both usable (header_usable, "
                          "find_frame; the raw time only under its flag)");
  }
  // The source choice (pure): Visualizer's stored sample on an analysed build when it agrees with the export, else
  // the export, else none with a reason.
  {
    const char* why = nullptr;
    const double stored = 100.0;
    rawmt::Resolved r = rawmt::Choose(2, &stored, true, 100.0, &FakeRawCall, true, 100.5, &why);
    const bool vis = r.source == rawmt::Source::visualizer && r.stored == &stored;
    r = rawmt::Choose(2, &stored, true, 100.0, &FakeRawCall, true, 160.0, &why);  // a minute apart: not the same clock
    const bool disagree = r.source == rawmt::Source::exported && r.fn == &FakeRawCall;
    r = rawmt::Choose(2, &stored, true, 100.0, nullptr, false, 0, &why);  // no export: the stored sample alone
    const bool storedOnly = r.source == rawmt::Source::visualizer;
    r = rawmt::Choose(2, &stored, false, 0, &FakeRawCall, true, 100.0, &why);  // unreadable stored sample
    const bool unreadable = r.source == rawmt::Source::exported;
    r = rawmt::Choose(0, nullptr, false, 0, &FakeRawCall, true, 100.0, &why);  // 2.9.30: no RVA analysed
    const bool oldBuild = r.source == rawmt::Source::exported && std::string(why).find("no stored sample") != std::string::npos;
    r = rawmt::Choose(-1, nullptr, false, 0, &FakeRawCall, true, 100.0, &why);  // not an analysed Visualizer
    const bool unknownBuild = r.source == rawmt::Source::exported && std::string(why).find("not an analysed build") != std::string::npos;
    r = rawmt::Choose(-1, nullptr, false, 0, nullptr, false, 0, &why);  // nothing found
    const bool none = r.source == rawmt::Source::none && std::string(why).find("does not export") != std::string::npos;
    r = rawmt::Choose(-1, nullptr, false, 0, &BadRawCall, true, std::numeric_limits<double>::quiet_NaN(), &why);
    const bool bad = r.source == rawmt::Source::none && std::string(why).find("no usable time") != std::string::npos;
    // Stored sample for builds with an RVA only: 2.9.32 (column 2); the others have none.
    const bool rvas = rawmt::kStoredRva[0] == 0 && rawmt::kStoredRva[1] == 0 && rawmt::kStoredRva[2] == 0x2e1738 &&
                      rawmt::kVisBuildCount == 3;  // S7: no PE-stamp table; Resolve reads the export
    Check(rawmt::Usable(0.0) && rawmt::Usable(12345.678) && !rawmt::Usable(std::numeric_limits<double>::infinity()) &&
              !rawmt::Usable(std::numeric_limits<double>::quiet_NaN()) && !rawmt::Usable(-1e12) && !rawmt::Usable(1e13) &&
              rawmt::Agree(10.0, 11.9) && !rawmt::Agree(10.0, 12.5),
          "contract rev 2: a usable model time is finite and within range; two reads of one clock agree within 2 s");
    Check(vis && disagree && storedOnly && unreadable && oldBuild && unknownBuild && none && bad && rvas,
          "contract rev 2: raw model time source: Visualizer's stored sample (2.9.32) when it agrees with the export, "
          "else the export, else none with a reason");
  }
  // A frame through OnFrame / Finish: the field and flag follow the source; none: 0 and clear.
  {
    Reset();
    On(true);
    Scene s;
    const int straight[4] = {0, 1, 2, 3};
    FakeEndInfo e;
    double visSample = 321.5;
    fct::g_raw = rawmt::Resolved{rawmt::Source::visualizer, &visSample, nullptr};
    Collect(2);
    RunFrame(s, 4, straight);
    e.displayTime = 4000000000;
    Locate(e.displayTime, 1.0, Qpc() - 100);
    fct::OnXrEnd(&e);
    dfc::Frame f1{};
    const bool g1 = fct::Latest(f1);
    g_fakeRaw = 322.0;
    fct::g_raw = rawmt::Resolved{rawmt::Source::exported, nullptr, &FakeRawCall};
    Collect(2);
    RunFrame(s, 4, straight);
    e.displayTime = 4011111111;
    Locate(e.displayTime, 1.011, Qpc() - 100);
    fct::OnXrEnd(&e);
    dfc::Frame f2{};
    const bool g2 = fct::Latest(f2);
    fct::g_raw = rawmt::Resolved{rawmt::Source::exported, nullptr, &BadRawCall};  // a call that returns no time
    Collect(2);
    RunFrame(s, 4, straight);
    e.displayTime = 4022222222;
    Locate(e.displayTime, 1.022, Qpc() - 100);
    fct::OnXrEnd(&e);
    dfc::Frame f3{};
    const bool g3 = fct::Latest(f3);
    fct::g_raw = rawmt::Resolved{};
    Collect(2);
    RunFrame(s, 4, straight);
    e.displayTime = 4033333333;
    Locate(e.displayTime, 1.033, Qpc() - 100);
    fct::OnXrEnd(&e);
    dfc::Frame f4{};
    const bool g4 = fct::Latest(f4);
    On(false);
    printf("  raw frames: got %d%d%d%d flags %x %x %x %x raw %.3f %.3f %.3f %.3f\n", g1, g2, g3, g4, f1.flags, f2.flags, f3.flags, f4.flags, f1.rawModelTime, f2.rawModelTime, f3.rawModelTime, f4.rawModelTime);
    Check(g1 && g2 && g3 && g4 && (f1.flags & dfc::frame_flags::raw_model_time) && f1.rawModelTime == 321.5 &&
              (f2.flags & dfc::frame_flags::raw_model_time) && f2.rawModelTime == 322.0 &&
              !(f3.flags & dfc::frame_flags::raw_model_time) && f3.rawModelTime == 0 &&
              !(f4.flags & dfc::frame_flags::raw_model_time) && f4.rawModelTime == 0,
          "contract rev 2: a frame carries the raw model time of its source with the flag; a source that returns no "
          "time or none leaves the field 0 and the flag clear; the other fields are unchanged");
  }
  // The window: the raw clock against the pose clock, backwards and standing still.
  {
    dfc::Frame a{}, b{}, c{};
    fct::Window w{};
    dfc::SelfCheck ck{};
    const int64_t F = 10000000;
    const uint32_t flags = dfc::frame_flags::pose | dfc::frame_flags::raw_model_time;
    a.seq = 1, b.seq = 2, c.seq = 3;
    a.flags = b.flags = c.flags = flags;
    a.poseQpc = 1000000, b.poseQpc = 1000000 + 110000, c.poseQpc = b.poseQpc + 110000;  // +11 ms, +11 ms
    a.rawModelTime = 50.0000, b.rawModelTime = 50.0112, c.rawModelTime = 50.0112;       // +11.2 ms, then standing still
    fct::CompareFrames(a, b, false, F, w, ck);
    fct::CompareFrames(b, c, false, F, w, ck);
    fct::CompareFrames(c, a, false, F, w, ck);  // backwards
    dfc::Frame n = b;
    n.flags &= ~dfc::frame_flags::raw_model_time;  // a frame without the flag: not compared
    fct::CompareFrames(a, n, false, F, w, ck);
    fct::CompareFrames(a, b, true, F, w, ck);      // an event between: nothing compared
    // the pairs' x = d(raw) - d(pose): +11.2 - 11 = +0.2 ms; 0 - 11 = -11.0 ms (standing still); -11.2 - (-22) = +10.8 ms
    // (backwards, against the pose clock going back 22 ms in the test's arrangement): sum 0.
    const bool metrics = w.rn == 3 && w.rawBack == 1 && w.rawSame == 1 && std::fabs(w.rs) < 1e-6;
    Check(metrics && std::fabs(w.rss - (0.2 * 0.2 + 11.0 * 11.0 + 10.8 * 10.8)) < 1e-6,
          "contract rev 2: consecutive frames: d(raw model time) - d(pose) summed; raw time backwards and standing "
          "still counted; frames without the flag, and pairs across an event, not compared");
  }
  // The line: the raw fields, and a window with a tracking raw clock reads mean ~0, sd small.
  {
    static fct::Window w{};
    memset(&w, 0, sizeof(w));
    w.frames = 100;
    const double xs[4] = {0.1, -0.1, 0.2, -0.2};
    for (double x : xs) ++w.rn, w.rs += x, w.rss += x * x;
    w.rawSame = 1, w.rawBack = 2;
    const std::string l = fct::FormatLine(w, 10.0, 1, false, 3e9);
    const std::string tail = "| raw_n=4 raw_back=2 raw_same=1 raw_step_mean=0.000 raw_step_sd=0.183";
    if (l.find(tail) == std::string::npos) printf("  got:  %s\n  want tail: %s\n", l.c_str(), tail.c_str());
    Check(l.find(tail) != std::string::npos && l.size() < 1000,
          "contract rev 2: the summary line ends with raw_n / raw_back / raw_same / raw_step_mean / raw_step_sd");
  }
  // The keys and the tick: RawModelTime defaults to 1 (only inside Enable, itself off by default), the module is
  // resolved at the contract's start and the header flag follows it.
  {
    const std::string cl = invtest::ReadText(invtest::SrcDir() + L"main\\config_load.inc");
    const std::string ctk = invtest::ReadText(invtest::SrcDir() + L"main\\contract_tick.inc");
    const std::string fin = invtest::ReadText(invtest::SrcDir() + L"main\\features.inc");
    const std::string cfi = invtest::ReadText(invtest::SrcDir() + L"main\\config.inc");
    Config c;
    const size_t at = fin.find("raw_model_time.h"), cat = fin.find("contract_frame.h");
    Check(cl.find("clampKey(L\"RawModelTime\", 1, 0, 1)") != std::string::npos && c.contractRawModelTime == 1 &&
              kContractDefault == 0 && cfi.find("int contractRawModelTime = 1;") != std::string::npos &&
              ctk.find("rawmt::Resolve(GetModuleHandleW(L\"Visualizer.dll\"), GetModuleHandleW(L\"World.dll\"), &why)") !=
                  std::string::npos &&
              ctk.find("f |= hf::raw_model_time") != std::string::npos && at != std::string::npos && cat != std::string::npos &&
              at < cat,
          "contract rev 2: [Contract] RawModelTime (default 1, inside Enable which is off) resolves the source at the "
          "contract's start and sets the header flag; raw_model_time.h is included before contract_frame.h");
  }
}

void Block() {
  SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", (L"_contracttest" + std::to_wstring(GetCurrentProcessId())).c_str());  // per process: the suite runs split (qv_shard.h)
  const bool opened = fctw::OpenBlock();
  dfc::Header* v = fct::g_view.load();
  const std::wstring name = perc_sfx::Name(dfc::block_name);
  HANDLE m = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name.c_str());
  dfc::Header* r = m ? static_cast<dfc::Header*>(MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, dfc::block_size)) : nullptr;
  Reset();
  fct::g_hdr = dfc::Header{};
  fctw::FillHeader(fct::g_hdr, dfc::header_flags::active | dfc::header_flags::reader_heartbeat);
  fct::g_hdrFlags = dfc::header_flags::active | dfc::header_flags::reader_heartbeat;
  fct::g_idleWriteQpc = 0;
  On(true);
  Scene s;
  const int straight[4] = {0, 1, 2, 3};
  // No reader: the idle header once a second, no frames.
  fct::g_shmLive = false;
  Collect(2);
  RunFrame(s, 4, straight);
  FakeEndInfo e;
  e.displayTime = 2000000000;
  fct::OnXrEnd(&e);
  dfc::Header h{};
  const bool idleRead = r && dfc::seqlock_read(r, h);
  const bool idleOk = idleRead && dfc::header_usable(h, GetCurrentProcessId()) && h.newestSeq == 0 &&
                      dfc::find_frame(h, 2000000000) < 0;
  // A reader: frames.
  if (r) dfc::reader_heartbeat(r, Qpc());
  const bool alive = r && dfc::reader_alive(v, Qpc(), fct::g_qpcFreq);
  fct::g_shmLive = alive;
  Collect(2);
  RunFrame(s, 4, straight);
  Locate(2011111111, 7.5, Qpc() - 100);
  e.displayTime = 2011111111;
  fct::OnXrEnd(&e);
  dfc::Header h2{};
  const bool read2 = r && dfc::seqlock_read(r, h2);
  const int slot = read2 ? dfc::find_frame(h2, 2011111111) : -1;
  const bool frameOk = slot >= 0 && h2.frame[slot].seq == 2 && h2.frame[slot].simTime == 7.5 &&
                       h2.frame[slot].view[3].type == dfc::view_type::periphery_left && h2.newestSeq == 2 &&
                       dfc::content_ns(h2, h2.frame[slot]) > 0 && h2.check.frames == 2 &&
                       h2.readerHeartbeatQpc != 0 && h2.eventCount == fct::g_eventCount;
  On(false);
  if (r) UnmapViewOfFile(r);
  if (m) CloseHandle(m);
  fctw::CloseBlock();
  SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", nullptr);
  Check(opened && idleOk && alive && frameOk,
        "contract: shared block (suffix): idle header without a reader, frames once a reader's heartbeat is fresh, "
        "paired by display time");
}

// Audit 2026-12-08 M1: Stop against a Publish in flight. A render-thread frame end that passed fct::g_on before Stop
// keeps writing the block while the worker unmaps it. A thread publishes without pause (every call a full header write:
// g_qpcFreq 0) while the worker opens and stops the block again and again; a write into the unmapped view is an access
// violation, counted. Old code: Stop's 20 ms sleep, then the unmap under the writer.
std::atomic<bool> g_raceStop{false};
std::atomic<long> g_raceAv{0}, g_racePub{0};
int PublishGuarded() {
  __try {
    fct::Publish();
    return 0;
  } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
    return 1;
  }
}
void StopRace() {
  SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", (L"_contractrace" + std::to_wstring(GetCurrentProcessId())).c_str());  // per process: the suite runs split (qv_shard.h)
  const int64_t freq0 = fct::g_qpcFreq;
  fct::g_hdr = dfc::Header{};
  fct::g_qpcFreq = 0;  // every Publish writes the whole header (no idle once-a-second limit)
  fct::g_idleWriteQpc = 0;
  g_raceStop = false, g_raceAv = 0, g_racePub = 0;
  std::thread pub([] {
    while (!g_raceStop.load()) g_raceAv += PublishGuarded(), ++g_racePub;
  });
  int opened = 0;
  for (int i = 0; i < 40; ++i) {
    fctw::g_s.on = true;
    opened += fctw::OpenBlock() ? 1 : 0;
    Sleep(3);  // the writer writes into the open block
    fctw::Stop("contract race test");
    Sleep(1);
  }
  g_raceStop = true;
  pub.join();
  fct::g_qpcFreq = freq0;
  SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", nullptr);
  printf("  stop race: %d opens, %ld publishes, %ld access violations\n", opened, g_racePub.load(), g_raceAv.load());
  Check(opened == 40 && g_racePub.load() > 40 && g_raceAv.load() == 0 && !fct::g_view.load(),
        "contract: Stop against a Publish in flight: no write into the unmapped block (40 stops under a writer)");
}

void Sources() {
  const std::string vi = invtest::ReadText(invtest::SrcDir() + L"main\\views.inc");
  const std::string fd = invtest::ReadText(invtest::SrcDir() + L"fixation_depth.h");
  const std::string cm = invtest::ReadText(invtest::SrcDir() + L"cockpit_mask.h");
  const std::string ct = invtest::ReadText(invtest::SrcDir() + L"cockpit_time.h");
  const std::string dk = invtest::ReadText(invtest::SrcDir() + L"diag_kit.h");
  const std::string cl = invtest::ReadText(invtest::SrcDir() + L"main\\config_load.inc");
  const std::string ex = invtest::ReadText(invtest::SrcDir() + L"main\\exports.inc");
  Check(vi.find("fcttap::g_collect.load(") != std::string::npos && fd.find("fcttap::g_depth.load(") != std::string::npos &&
            cm.find("fcttap::g_xrEnd.load(") != std::string::npos &&
            ct.find("fcttap::g_wantLocate.load(") != std::string::npos &&
            dk.find("& kUserContract) fct::OnPass(") != std::string::npos &&
            dk.find("& kUserContract) fct::OnFrame(") != std::string::npos &&
            ex.find("fct::NoteMissionEvent(event);") != std::string::npos &&
            ex.find("ShutdownContract();") != std::string::npos,
        "contract: the taps at their call sites (collect, G-buffer depth, xrEndFrame, xrLocateViews, pass chain, "
        "mission events, stop)");
  Check(kContractDefault == 0 && cl.find("clampKey(L\"Enable\", kContractDefault, 0, 1)") != std::string::npos &&
            cl.find("clampKey(L\"LogSec\", 10, 2, 600)") != std::string::npos &&
            cl.find("clampKey(L\"LuaCrossCheck\", 0, 0, 1)") != std::string::npos &&
            ex.find("fct::NoteLuaSim(modelTime);") != std::string::npos &&
            ex.find("fct::g_luaWant.load(std::memory_order_relaxed) ? 1 : 0") != std::string::npos,
        "contract: [Contract] Enable off by default (audit 2026-12-08 I4: 20-30 us/frame in flight); LogSec 2-600; LuaCrossCheck off, fed "
        "by the G-load call");
  Config c;
  Check(c.contractEnable == kContractDefault && c.contractLogSec == 10 && c.contractLuaCrossCheck == 0, "contract: Config defaults equal the ini fallbacks");
  Check(inidiff::Classify(L"Contract", L"Enable") == inidiff::kNotEngine,
        "contract: [Contract] is not an engine section (a change keeps the kill switch)");
  Check(fcttap::g_collect.load() == nullptr && fcttap::g_depth.load() == nullptr && fcttap::g_xrEnd.load() == nullptr &&
            !fcttap::g_wantLocate.load(),
        "contract: off: every tap is empty");
}

// QV_CONTRACT_PERF=1: the contract's own render-thread cost per frame on the synthetic quad frame (49 top-level
// passes, 4 nested), against the same frames through dpass with the contract off. A timing run.
void Perf() {
  Reset();
  Scene s;
  const int straight[4] = {0, 1, 2, 3};
  FakeEndInfo e;
  auto run = [&](bool on, int frames) {
    On(on);
    const uint64_t t0 = __rdtsc();
    for (int f = 0; f < frames; ++f) {
      Collect(2);
      RunFrame(s, 4, straight);
      e.displayTime = 3000000000LL + f * 11111111LL;
      Locate(e.displayTime, f * 0.011, Qpc() - 100);
      fct::OnXrEnd(&e);
      if (on) fct::g_win.jn = fct::g_win.jn % fct::kJudderCap;
    }
    return static_cast<double>(__rdtsc() - t0) / frames;
  };
  run(true, 200);
  double on = 1e30, off = 1e30;
  for (int rep = 0; rep < 7; ++rep) {
    on = std::min(on, run(true, 2000));
    off = std::min(off, run(false, 2000));
  }
  On(false);
  const double us = g_tscHz > 0 ? (on - off) * 1e6 / g_tscHz : 0;
  printf("  frame contract cost: %.2f us per frame (on %.0f, off %.0f TSC ticks; synthetic quad frame incl. the "
         "test's collect / locate); threshold for default on: 2 us\n",
         us, on, off);
  Check(on > 0, "contract: cost measured (QV_CONTRACT_PERF)");
}

// CollectionInfo +0x198 no longer a matrix (a DCS update moved it: NaN in it, or zeros): that camera is not exported
// (left empty, as one without a frustum), the others are, and it is counted.
void BadViewProj() {
  Reset();
  On(true);
  const uint32_t count = 6;
  std::vector<uint8_t> infos(static_cast<size_t>(count) * kCollectionInfoStride, 0);
  // A quad-view periphery projection (106 x 96 deg, near 0.02 m, reversed depth) times a yawed camera.
  const float vp[16] = {0.5403f, 0.0f,    -0.6428f, -0.7660f, 0.0f,  0.9004f, 0.0f,  0.0f,
                        0.4534f, 0.0f,    0.0000f,  0.6428f,  0.0f,  0.0f,    0.02f, 0.0f};
  for (uint32_t i = 0; i < count; ++i) memcpy(infos.data() + i * kCollectionInfoStride + kCiViewProj, vp, sizeof(vp));
  const float nan = std::numeric_limits<float>::quiet_NaN();
  memcpy(infos.data() + 1 * kCollectionInfoStride + kCiViewProj + 5 * 4, &nan, 4);    // the right periphery
  memset(infos.data() + 2 * kCollectionInfoStride + kCiViewProj, 0, 64);                // the left focus: all zero
  std::vector<ViewInfo> views;
  for (int i = 0; i < 4; ++i) {
    ViewInfo v{};
    v.index = i;
    v.fr.valid = true;
    v.fr.apex = Vec3{-317842.5 + 0.032 * (i & 1), 5021.0, 635120.25};
    v.fr.forward = Vec3{0, 0, 1};
    v.role = i < 2 ? 1 : 2;
    v.partner = i < 2 ? 2 + i : -1;
    views.push_back(v);
  }
  const uint64_t bad0 = fct::g_colBadViewProj.load();
  fct::OnCollect(count, infos.data(), views);
  const dfc::Camera* c = fct::g_col.cam;
  Check(fct::ViewProjPlausible(reinterpret_cast<const uint8_t*>(vp)) && fct::g_col.cams == 4 && fct::g_col.pairs == 2 &&
            c[0].role == 1 && memcmp(c[0].viewProj, vp, sizeof(vp)) == 0 && c[0].apex[0] == -317842.5 &&
            c[1].role == 0 && c[1].partner == -1 && c[1].viewProj[0] == 0.0f && c[1].apex[0] == 0.0 &&
            c[2].role == 0 && c[3].role == 2 && memcmp(c[3].viewProj, vp, sizeof(vp)) == 0 &&
            fct::g_colBadViewProj.load() == bad0 + 2,
        "contract: a collection whose view-projection is not a finite matrix (NaN, all zero) gives an empty camera, "
        "counted; the other cameras are exported unchanged");
  On(false);
  Reset();
}

void Run() {
  if (!g_tscHz) {
    LARGE_INTEGER f, q0, q1;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&q0);
    const uint64_t t0 = __rdtsc();
    Sleep(50);
    QueryPerformanceCounter(&q1);
    g_tscHz = (__rdtsc() - t0) * static_cast<double>(f.QuadPart) / static_cast<double>(q1.QuadPart - q0.QuadPart);
  }
  PassIds();
  Sources();
  Sequence();
  Compare();
  Line();
  RawModelTime();
  Block();
  StopRace();
  BadViewProj();
  EyeWidths();
  if (getenv("QV_CONTRACT_PERF")) Perf();
}

}  // namespace contracttest
