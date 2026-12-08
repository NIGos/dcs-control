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
    fct::OnDepth(&s.texObj[order[v]], order[v] < 2 ? 2000u : 2400u);  // fixation_depth.h's capture at the G-buffer end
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
      "lua_same=0";
  if (l != want) printf("  got:  %s\n  want: %s\n", l.c_str(), want.c_str());
  Check(l == want, "contract: the summary line (tools\\contract_report.py parses it)");
}

void Block() {
  SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", L"_contracttest");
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
  SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", L"_contractrace");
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
  Block();
  StopRace();
  if (getenv("QV_CONTRACT_PERF")) Perf();
}

}  // namespace contracttest
