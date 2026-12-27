// W1 ([Water] SkipHiddenWater, w1_water.h): the decision logic, a replay of recorded live frames through it, and the
// whole path on a D3D11 device (hardware, WARP fallback) with fake DCS passes: the predicated block, the upload
// replay, the start guard, the water-seen switch, the fallbacks, verify mode, the key going off.
#pragma once

namespace w1test {

// ---------------------------------------------------------------------------
// Recorded frames (live verify runs of 2026-11-18, ATMOSX, DCS 2.9.31; artifacts\gpu-review\w1\runs): one byte per
// frame, bits 0-3 = view 0-3's test saw a water sample, bits 4-7 = view 0-3's real water passes had one; run-length
// encoded. Recorded in verify mode (M ran every view), so the sea test's inputs were fresher than mode 1 leaves them.
// ---------------------------------------------------------------------------
struct FxRun {
  uint8_t bits;
  uint32_t n;
};
// s3_coast: F-16 over the Marianas coast, yaw sweeps at pitch -25/-8/-15, F1/F2/F10 switches: 48066 frames.
const FxRun kFxCoast[] = {
    {0xfe, 1}, {0xff, 317}, {0xee, 1}, {0xcc, 1}, {0xff, 48}, {0xee, 1}, {0xff, 2}, {0xcc, 1}, {0xff, 7104},
    {0x33, 13}, {0x00, 28}, {0x44, 1}, {0x00, 85}, {0x44, 1}, {0x00, 89}, {0x11, 1}, {0x00, 11}, {0x11, 2},
    {0x00, 3}, {0x88, 1}, {0x00, 4}, {0x11, 2}, {0x00, 7}, {0x11, 2}, {0x00, 16}, {0x11, 2}, {0x00, 7}, {0x11, 2},
    {0x00, 4}, {0x11, 1}, {0x00, 10}, {0x88, 1}, {0x11, 2}, {0x00, 8}, {0x11, 2}, {0xff, 40285}};
// s2_low part 1: F-16 at 500 m over Germany, rivers in view, sweeps: 5615 frames.
const FxRun kFxLowA[] = {
    {0xff, 525}, {0xbb, 1}, {0xff, 1}, {0xbb, 1}, {0x33, 1}, {0xff, 2}, {0xbb, 3}, {0xff, 1}, {0xbb, 5}, {0xff, 1},
    {0xbb, 3}, {0x33, 1}, {0xbb, 1}, {0x33, 2}, {0xbb, 1}, {0x33, 2}, {0xbb, 1}, {0x33, 2}, {0xbb, 2}, {0x33, 1},
    {0xbb, 8}, {0x33, 1}, {0xbb, 5}, {0x33, 1}, {0xbb, 1}, {0x33, 3}, {0xbb, 1}, {0x33, 191}, {0xbb, 1}, {0x33, 3},
    {0xbb, 2}, {0x33, 2}, {0xbb, 1}, {0x33, 3}, {0xbb, 1}, {0x33, 2}, {0xbb, 1}, {0x33, 1}, {0xbb, 1}, {0xff, 1},
    {0x33, 1}, {0xbb, 1}, {0x33, 1}, {0xbb, 2}, {0x33, 1}, {0xbb, 2}, {0x33, 2}, {0xbb, 3}, {0x33, 2}, {0xbb, 1},
    {0x33, 2}, {0xbb, 2}, {0x33, 1}, {0xbb, 6}, {0xff, 1}, {0xbb, 5}, {0x77, 1}, {0xbb, 2}, {0x33, 1}, {0xff, 1},
    {0xbb, 1}, {0xff, 1}, {0xbb, 1}, {0xff, 2}, {0x33, 1}, {0x77, 1}, {0xff, 3}, {0x33, 1}, {0xbb, 1}, {0xff, 1},
    {0xbb, 1}, {0xff, 1}, {0xbb, 1}, {0xff, 2}, {0xbb, 1}, {0xff, 1}, {0xbb, 1}, {0xff, 1}, {0xbb, 1}, {0xff, 4767}};
// s2_low part 2: the same flight later, 594 dry frames among the sweeps: 19924 frames.
const FxRun kFxLowB[] = {{0xff, 3736}, {0x33, 8}, {0x00, 594}, {0xff, 15586}};
// s1a_ramp: F-4E on the Germany ramp, F2, paused (no water): 6090 frames.
const FxRun kFxRamp[] = {{0x00, 6090}};
// g7_water coast, verify run 20261205-1957 (mode 4, DCS 2.9.32, frames 1-4977 of engine-rc2\DcsQvCull_water.csv): the rig's
// simulated head, pitch sky <-> water at 45 fps. Views left out there (state 7) ran no test: their test bit is the real one.
const FxRun kFx1957[] = {{0xff, 745}, {0x00, 205}, {0x33, 7}, {0xff, 8}, {0x33, 214}, {0x77, 1}, {0xff, 6}, {0x33, 9}, {0x00, 213}, {0x33, 8}, {0xff, 8}, {0x33, 213}, {0xff, 7}, {0x33, 9}, {0x00, 213}, {0x33, 8}, {0xff, 8}, {0x33, 215}, {0xff, 6}, {0x33, 9}, {0x00, 260}, {0x33, 9}, {0xff, 217}, {0x33, 11}, {0x00, 213}, {0x33, 9}, {0xff, 208}, {0x33, 12}, {0x00, 212}, {0x22, 1}, {0x33, 9}, {0xff, 215}, {0x33, 12}, {0x00, 281}, {0x33, 11}, {0xff, 229}, {0x33, 13}, {0x00, 215}, {0x33, 11}, {0xff, 228}, {0x33, 7}, {0x00, 211}, {0x33, 11}, {0xff, 228}, {0x33, 13}, {0x00, 18}, {0xff, 1}};

struct ReplayOut {
  uint64_t frames = 0, tested = 0, skipped = 0, stock = 0, forced = 0, wrong = 0, wrongWithoutGuard = 0;
};
// Mode 1 over the recorded frames: each frame's result reaches the gate `lat` frames later (live: 1-3).
template <size_t N>
ReplayOut Replay(const FxRun (&runs)[N], int lat) {
  std::vector<uint8_t> seq;
  for (const FxRun& r : runs) seq.insert(seq.end(), r.n, r.bits);
  std::vector<bool> water(seq.size(), false);
  w1::Gate g;
  g.Start();
  ReplayOut o;
  for (size_t i = 0; i < seq.size(); ++i) {
    if (i >= static_cast<size_t>(lat)) g.OnFrameRead(water[i - lat]);
    g.BeginFrame();
    bool w = false;
    for (int v = 0; v < 4; ++v) {
      const bool test = (seq[i] >> v) & 1, real = (seq[i] >> (4 + v)) & 1;
      const w1::ViewPlan p = w1::PlanView(g);
      if (p == w1::kPlanStock) {
        ++o.stock;
        w = w || real;
        continue;
      }
      ++o.tested;
      if (p == w1::kPlanForced) ++o.forced;
      if (w1::Skips(p, test)) {
        ++o.skipped;
        if (real) ++o.wrong;
      }
      if (!test && real) ++o.wrongWithoutGuard;
      w = w || test;
    }
    water[i] = w;
    ++o.frames;
  }
  return o;
}

// Mode 3 with a still camera proven dry, water appearing in one view: the most frames in a row drawn without it, over
// every view and every phase of the probes.
int StillWorst(int every, int lat) {
  int worst = 0;
  for (int view = 0; view < 4; ++view)
    for (int phase = 0; phase < 16; ++phase) {
      w1::Gate g;
      std::vector<bool> seen;
      int missing = 0;
      for (int i = 0; i < 64; ++i) {
        if (i >= lat) g.OnFrameRead(seen[i - lat]);
        const w1::ViewPlan p = w1::PlanFor(g, 3, phase + i, view, every);
        seen.push_back(p != w1::kPlanSkip);
        missing += w1::NoSubmitWrong(p, 1);
      }
      worst = (std::max)(worst, missing);
    }
  return worst;
}
void Times() {
  bool ok = w1::ProbeInterval(4, 0) == 4 && w1::ProbeInterval(1, 5) == 1 && w1::ProofAge(4) == 8;
  const struct { double fps; int every, age; } want[] = {{120, 4, 8}, {90, 4, 8}, {72, 3, 7}, {45, 2, 4}, {30, 1, 3}, {15, 1, 3}};
  for (const auto& x : want) {
    const double ms = 1000 / x.fps;
    const int every = w1::ProbeInterval(4, ms), age = w1::ProofAge(every, ms);
    printf("     still camera, water appears, %3.0f fps, read back 2 frames later: %.0f ms without it (a fixed interval: %.0f ms); probe every %d, proofs %d frames\n",
           x.fps, StillWorst(every, 2) * ms, StillWorst(4, 2) * ms, every, age);
    ok = ok && every == x.every && age == x.age && StillWorst(every, 2) == every + 1 && age >= every + 2;
    if (x.fps >= 30) ok = ok && StillWorst(every, 2) * ms < 70;
  }
  Check(ok, "W1 no-submit: the probe interval and the proofs' age follow the frame time: from 90 to 30 fps water before a still camera is missing for less than 70 ms");
  Check(w1::ViewsKnown(4, 0) && !w1::ViewsKnown(5, 0) && !w1::ViewsKnown(4, 1), "W1 no-submit: a frame with a fifth view, or soon after another number of mask passes, is not told apart by order");
}

void Pure() {
  w1::Gate g;
  g.Start();
  int forced = 0;
  for (int i = 0; i < 6; ++i) {
    g.BeginFrame();
    forced += g.forced ? 1 : 0;
    if (i < 3 && !g.forced) forced = -100;
  }
  g.Arm();
  int again = 0;
  for (int i = 0; i < 5; ++i) g.BeginFrame(), again += g.forced ? 1 : 0;
  Check(forced == 3 && again == 3 && w1::PlanView(g) == w1::kPlanTest,
        "W1 gate: the start guard runs exactly the first 3 frames after the key goes on, and 3 after a cut or pause");
  g.OnFrameRead(true);
  const bool stock = g.stock && w1::PlanView(g) == w1::kPlanStock && g.toStock == 1;
  for (int i = 0; i < 89; ++i) g.OnFrameRead(false);
  const bool still = g.stock;
  g.OnFrameRead(true);  // water again resets the dry count
  for (int i = 0; i < 89; ++i) g.OnFrameRead(false);
  const bool still2 = g.stock;
  g.OnFrameRead(false);
  Check(stock && still && still2 && !g.stock && g.toTest == 1 && g.toStock == 1,
        "W1 gate: water seen -> every view stock; tested again only after 90 frames in a row without water");
  Check(w1::Skips(w1::kPlanTest, 0) && !w1::Skips(w1::kPlanTest, 1) && !w1::Skips(w1::kPlanForced, 0) &&
            !w1::Skips(w1::kPlanStock, 0) && w1::SanitizeMode(1) == 1 && w1::SanitizeMode(2) == 2 &&
            w1::SanitizeMode(3) == 3 && w1::SanitizeMode(4) == 4 && w1::SanitizeMode(5) == 0 &&
            w1::SanitizeMode(-1) == 0 && w1::SanitizeMode(0) == 0,
        "W1 decisions: only a tested view whose test saw nothing is skipped; key values other than 1-4 are off");
  // Modes 3 / 4: a view the gate would test is probed one frame in N, staggered by view; stock and forced unchanged.
  w1::Gate t;
  t.Start();
  t.warm = 0, t.forced = false;
  int probes[4] = {}, perFrame = 0;
  bool oneEach = true;
  for (uint64_t fr = 0; fr < 40; ++fr) {
    perFrame = 0;
    for (int v = 0; v < 4; ++v)
      if (w1::PlanFor(t, 3, fr, v, 4) == w1::kPlanTest) ++probes[v], ++perFrame;
    oneEach = oneEach && perFrame == 1;
  }
  w1::Gate s = t;
  s.stock = true;
  w1::Gate fo = t;
  fo.forced = true;
  Check(oneEach && probes[0] == 10 && probes[3] == 10 && w1::PlanFor(t, 3, 1, 0, 4) == w1::kPlanSkip &&
            w1::PlanFor(t, 1, 1, 0, 4) == w1::kPlanTest && w1::PlanFor(t, 3, 5, 0, 1) == w1::kPlanTest &&
            w1::PlanFor(s, 3, 1, 0, 4) == w1::kPlanStock && w1::PlanFor(fo, 4, 1, 0, 4) == w1::kPlanForced &&
            w1::SanitizeProbe(0) == 1 && w1::SanitizeProbe(99) == 16 &&
            w1::NoSubmitWrong(w1::kPlanSkip, 1) && w1::NoSubmitWrong(w1::kPlanTest, 1) &&
            !w1::NoSubmitWrong(w1::kPlanStock, 1) && !w1::NoSubmitWrong(w1::kPlanForced, 1) &&
            !w1::NoSubmitWrong(w1::kPlanSkip, 0),
        "W1 no-submit plan: probe every 4 frames staggered (one view per frame), every frame at 1; stock and forced "
        "views drawn; a probed or skipped view with real water counts as drawn wrong");
  w1::BadRuns b;
  for (bool x : {false, true, true, false, true, true, true, false}) b.Frame(x);
  Check(b.frames == 5 && b.episodes == 2 && b.longest == 3, "W1 no-submit verify: bad frames, episodes, longest run");
}

// Mode 3 over the recorded frames: probes every `every` frames, results read `lat` frames later.
struct Replay3Out {
  uint64_t frames = 0, skipped = 0, probes = 0, wrong = 0;
  w1::BadRuns bad;
};
template <size_t N>
Replay3Out Replay3(const FxRun (&runs)[N], int lat, int every, uint64_t firstFrame = 0) {
  std::vector<uint8_t> seq;
  for (const FxRun& r : runs) seq.insert(seq.end(), r.n, r.bits);
  std::vector<bool> water(seq.size(), false);
  w1::Gate g;
  g.Start();
  Replay3Out o;
  for (size_t i = 0; i < seq.size(); ++i) {
    if (i >= static_cast<size_t>(lat)) g.OnFrameRead(water[i - lat]);
    g.BeginFrame();
    bool w = false, frameBad = false;
    for (int v = 0; v < 4; ++v) {
      const bool test = (seq[i] >> v) & 1, real = (seq[i] >> (4 + v)) & 1;
      const w1::ViewPlan p = w1::PlanFor(g, 3, firstFrame + i, v, every);
      if (p == w1::kPlanStock) w = w || real;
      else if (p == w1::kPlanForced || p == w1::kPlanTest) w = w || test;
      if (p == w1::kPlanSkip) ++o.skipped;
      if (p == w1::kPlanTest) ++o.probes;
      if (w1::NoSubmitWrong(p, real)) ++o.wrong, frameBad = true;
    }
    o.bad.Frame(frameBad);
    water[i] = w;
    ++o.frames;
  }
  return o;
}

void Fixtures3() {
  bool ok = true;
  for (int every : {1, 2, 4, 8}) {
    for (int lat = 1; lat <= 3; ++lat) {
      const Replay3Out c = Replay3(kFxCoast, lat, every), a = Replay3(kFxLowA, lat, every),
                       b = Replay3(kFxLowB, lat, every), r = Replay3(kFxRamp, lat, every);
      const uint64_t bound = static_cast<uint64_t>(every - 1 + lat);
      // The ramp never sees water: after the start guard every view-frame is a probe or skipped, none wrong.
      const bool l = r.bad.frames == 0 && r.skipped + r.probes == (r.frames - w1::kStartFrames) * 4 &&
                     b.bad.longest >= 1 && b.bad.longest <= bound && a.bad.longest <= bound && c.bad.longest <= bound;
      if (!l || lat == 2)
        printf("     no-submit replay probe %d latency %d: coast %llu wrong frames (%llu episodes, longest %llu); low A "
               "%llu (%llu, %llu); low B %llu (%llu, %llu); ramp %llu skipped + %llu probes of %llu view-frames\n",
               every, lat, (unsigned long long)c.bad.frames, (unsigned long long)c.bad.episodes,
               (unsigned long long)c.bad.longest, (unsigned long long)a.bad.frames, (unsigned long long)a.bad.episodes,
               (unsigned long long)a.bad.longest, (unsigned long long)b.bad.frames, (unsigned long long)b.bad.episodes,
               (unsigned long long)b.bad.longest, (unsigned long long)r.skipped, (unsigned long long)r.probes,
               (unsigned long long)r.frames * 4);
      ok = ok && l;
    }
  }
  Check(ok, "W1 no-submit replay of the recorded frames (probe 1-8, read-back latency 1-3): the ramp never draws "
            "wrong; after water enters the longest run of frames drawn without it is at most probe - 1 + latency; "
            "the dry-to-water turn over towns (low B) is one such run");
}

void Fixtures() {
  bool ok = true;
  for (int lat = 1; lat <= 4; ++lat) {
    const ReplayOut c = Replay(kFxCoast, lat), a = Replay(kFxLowA, lat), b = Replay(kFxLowB, lat), r = Replay(kFxRamp, lat);
    const bool l = c.wrong == 0 && a.wrong == 0 && b.wrong == 0 && r.wrong == 0 && c.wrongWithoutGuard >= 1 &&
                   r.skipped == (r.frames - w1::kStartFrames) * 4 && b.skipped >= (594 - 90 - 4) * 4 &&
                   b.skipped <= 594 * 4;
    if (!l || lat == 2)
      printf("     replay latency %d: coast %llu frames, %llu skipped, %llu wrong (%llu without the start guard); low A %llu "
             "skipped, %llu wrong; low B %llu skipped, %llu wrong; ramp %llu skipped of %llu view-frames, %llu wrong\n",
             lat, (unsigned long long)c.frames, (unsigned long long)c.skipped, (unsigned long long)c.wrong,
             (unsigned long long)c.wrongWithoutGuard, (unsigned long long)a.skipped, (unsigned long long)a.wrong,
             (unsigned long long)b.skipped, (unsigned long long)b.wrong, (unsigned long long)r.skipped,
             (unsigned long long)r.frames * 4, (unsigned long long)r.wrong);
    ok = ok && l;
  }
  Check(ok, "W1 replay of recorded live frames (coast, rivers, towns, ramp; read-back latency 1-4 frames): no view "
            "skipped while its real water passes had a sample; the coast's first frame needs the start guard; the "
            "ramp skips every view after the guard; 594 dry frames over towns skip after 90");
}

// ---------------------------------------------------------------------------
// Modes 3 / 4, the spatial guard (fix/water-mode3-margin): the geometry, then a replay of verify run 20261205-1957
// (w1p_coast, F-16 in F1 on the coast, the rig's simulated head: pitch sky <-> water at 45 fps)
// ---------------------------------------------------------------------------
// A camera from a head direction (yaw, pitch in degrees; x east, y up, z north) and the view's tangents (left, right,
// down, up): the image-plane corners at distance 1 along forward, in winding order, as views.inc publishes them.
struct ViewSpec {
  double l, r, d, u;  // half-angles, degrees
};
// The Pimax periphery views as Quad Views gives them (horizontal -56.8..+45.9 for the left eye, mirrored for the right;
// vertical assumed 54 down / 50 up) and a +-20 deg focus view at the centre (the run's gaze was fixed at 0,0).
const ViewSpec kSpec1957[4] = {{56.8, 45.9, 54, 50}, {45.9, 56.8, 54, 50}, {20, 20, 20, 20}, {20, 20, 20, 20}};
struct Basis {
  w1::D3 f, r, u;
};
inline Basis HeadBasis(double yawDeg, double pitchDeg) {
  const double y = yawDeg * 0.017453292519943295, p = pitchDeg * 0.017453292519943295;
  const w1::D3 f{std::cos(p) * std::sin(y), std::sin(p), std::cos(p) * std::cos(y)};
  w1::D3 r = w1::Cross3({0, 1, 0}, f);  // east when looking north
  r = w1::Scale3(r, 1.0 / std::sqrt(w1::Dot3(r, r)));
  return {f, r, w1::Cross3(f, r)};
}
inline w1::D3 Dir(const Basis& b, double x, double y) {
  return {b.f.x + x * b.r.x + y * b.u.x, b.f.y + x * b.r.y + y * b.u.y, b.f.z + x * b.r.z + y * b.u.z};
}
inline w1cam::Cam MakeCam(double yawDeg, double pitchDeg, const ViewSpec& s) {
  const Basis b = HeadBasis(yawDeg, pitchDeg);
  const double t = 0.017453292519943295;
  const double xs[4] = {-std::tan(s.l * t), std::tan(s.r * t), std::tan(s.r * t), -std::tan(s.l * t)};
  const double ys[4] = {-std::tan(s.d * t), -std::tan(s.d * t), std::tan(s.u * t), std::tan(s.u * t)};
  w1cam::Cam c;
  c.ok = true;
  for (int i = 0; i < 4; ++i) {
    const w1::D3 d = Dir(b, xs[i], ys[i]);
    c.c[i][0] = d.x, c.c[i][1] = d.y, c.c[i][2] = d.z;
  }
  return c;
}
// The coast's water as the view sees it: sea below the horizon (dip 0.5 deg at the run's 248 m) and above the cockpit
// sill (-30 deg; the sill is fixed in the world here: the aircraft stands still). A view has a water sample when some
// direction of it has an elevation in (-30, -0.5): its elevation range from its edges (2048 points each) and from
// the zenith / nadir when inside.
inline bool WaterIn(double yawDeg, double pitchDeg, const ViewSpec& s) {
  const Basis b = HeadBasis(yawDeg, pitchDeg);
  const double t = 0.017453292519943295;
  const double xs[4] = {-std::tan(s.l * t), std::tan(s.r * t), std::tan(s.r * t), -std::tan(s.l * t)};
  const double ys[4] = {-std::tan(s.d * t), -std::tan(s.d * t), std::tan(s.u * t), std::tan(s.u * t)};
  double lo = 1e9, hi = -1e9;
  for (int e = 0; e < 4; ++e)
    for (int k = 0; k <= 2048; ++k) {
      const double a = k / 2048.0;
      const w1::D3 d = Dir(b, xs[e] + (xs[(e + 1) & 3] - xs[e]) * a, ys[e] + (ys[(e + 1) & 3] - ys[e]) * a);
      const double el = std::asin(d.y / std::sqrt(w1::Dot3(d, d))) / t;
      lo = (std::min)(lo, el), hi = (std::max)(hi, el);
    }
  // Zenith / nadir inside the view: its image-plane coordinates inside the rectangle.
  for (double sy : {1.0, -1.0}) {
    const double fz = sy * b.f.y;
    if (fz <= 0) continue;
    const double x = sy * b.r.y / fz, y = sy * b.u.y / fz;
    if (x >= xs[0] && x <= xs[1] && y >= ys[0] && y <= ys[2]) (sy > 0 ? hi : lo) = sy * 90.0;
  }
  return lo < -0.5 && hi > -30.0;
}

void Geometry() {
  const ViewSpec p = kSpec1957[0];
  const w1cam::Cam a = MakeCam(0, 10, p);
  bool ok = w1::Covered(a, &a, 1, w1::kSlackDeg);                          // the same camera
  ok = ok && !w1::Covered(a, nullptr, 0, w1::kSlackDeg);                    // nothing proven
  const w1cam::Cam up02 = MakeCam(0, 10.2, p), dn02 = MakeCam(0, 9.8, p), l02 = MakeCam(-0.2, 10, p),
                   r02 = MakeCam(0.2, 10, p), tiny = MakeCam(0.001, 10.001, p), off = MakeCam(0.05, 10, p);
  ok = ok && !w1::Covered(a, &up02, 1, w1::kSlackDeg) && !w1::Covered(a, &off, 1, w1::kSlackDeg);  // an edge outside
  ok = ok && w1::Covered(a, &tiny, 1, w1::kSlackDeg);  // inside the slack (0.0014 deg; at the edges the slack is in tangent units, so stricter)
  const w1cam::Cam four[4] = {up02, dn02, l02, r02}, two[2] = {up02, l02};
  ok = ok && w1::Covered(a, four, 4, w1::kSlackDeg);  // jitter around the camera: the union covers it
  ok = ok && !w1::Covered(a, two, 2, w1::kSlackDeg);  // only up and left: the bottom and right edges are not covered
  // A focus view inside its periphery view's proof; a big turn; a camera that is not ok.
  ok = ok && w1::Covered(MakeCam(5, 12, kSpec1957[2]), &a, 1, w1::kSlackDeg) &&
       !w1::Covered(MakeCam(60, 10, p), &a, 1, w1::kSlackDeg) && !w1::Covered(w1cam::Cam{}, &a, 1, w1::kSlackDeg);
  // Roll: the same direction turned about the forward axis is not inside (corners leave).
  w1cam::Cam roll = a;
  {
    const Basis b = HeadBasis(0, 10);
    const double ang = 0.5 * 0.017453292519943295, cs = std::cos(ang), sn = std::sin(ang);
    for (int i = 0; i < 4; ++i) {
      const w1::D3 d{a.c[i][0], a.c[i][1], a.c[i][2]};
      const double x = w1::Dot3(d, b.r), y = w1::Dot3(d, b.u);
      const w1::D3 n = Dir(b, x * cs - y * sn, x * sn + y * cs);
      roll.c[i][0] = n.x, roll.c[i][1] = n.y, roll.c[i][2] = n.z;
    }
  }
  ok = ok && !w1::Covered(a, &roll, 1, w1::kSlackDeg);
  // Proofs: kept up to ProofAge frames, newest first; a cut clears them.
  w1::Proofs pr;
  for (uint64_t fr = 1; fr <= 10; ++fr) pr.Add(fr, MakeCam(0, 10 + fr * 0.5, p));
  const bool full = pr.n == w1::kMaxProofs && pr.e[pr.n - 1].frame == 10;
  pr.Prune(12, w1::ProofAge(4));  // keeps frames >= 4
  const bool pruned = pr.n == 7 && pr.e[0].frame == 4 && pr.Covers(MakeCam(0, 15, p), w1::kSlackDeg) &&
                      !pr.Covers(MakeCam(0, 16, p), w1::kSlackDeg);
  if (!(ok && full && pruned))
    printf("     geometry: self %d none %d up %d off %d tiny %d four %d two %d focus %d turn %d bad %d roll %d full %d "
           "pruned %d (n %d first %llu)\n",
           w1::Covered(a, &a, 1, w1::kSlackDeg), w1::Covered(a, nullptr, 0, w1::kSlackDeg),
           w1::Covered(a, &up02, 1, w1::kSlackDeg), w1::Covered(a, &off, 1, w1::kSlackDeg),
           w1::Covered(a, &tiny, 1, w1::kSlackDeg), w1::Covered(a, four, 4, w1::kSlackDeg),
           w1::Covered(a, two, 2, w1::kSlackDeg), w1::Covered(MakeCam(5, 12, kSpec1957[2]), &a, 1, w1::kSlackDeg),
           w1::Covered(MakeCam(60, 10, p), &a, 1, w1::kSlackDeg), w1::Covered(w1cam::Cam{}, &a, 1, w1::kSlackDeg),
           w1::Covered(a, &roll, 1, w1::kSlackDeg), full, pruned, pr.n, (unsigned long long)pr.e[0].frame);
  Check(ok && full && pruned && w1::GuardPlan(w1::kPlanSkip, false) == w1::kPlanUncovered &&
            w1::GuardPlan(w1::kPlanTest, false) == w1::kPlanUncovered && w1::GuardPlan(w1::kPlanSkip, true) == w1::kPlanSkip &&
            w1::GuardPlan(w1::kPlanStock, false) == w1::kPlanStock && !w1::NoSubmitWrong(w1::kPlanUncovered, 1),
        "W1 spatial guard geometry: a camera is covered by itself and by a union of cameras around it, not by one "
        "turned 0.05 deg or rolled 0.5 deg; turns under the 0.01 deg slack are covered; a focus view inside its "
        "periphery's proof is; no proof covers nothing; proofs age out; an uncovered view is drawn (never wrong)");
}

// The run's head program (marks of steps.log, tap\head.taken-1..3.txt): each phase loops its targets with a move of
// move_ms (the capture layer's easing: smootherstep, peak 1.875 x the mean speed; trace: 55 -> -20 deg in 27 frames,
// 5.2 deg in the fastest frame) and a dwell of 4500 ms, at the run's 45 fps (22.2 ms frames). Phase 1: pitch 55 <-> -20,
// 600 ms; phase 2: 55 <-> 5, 500 ms; phase 3: (0,55) -> (-60,-10) -> (0,55) -> (60,-10), 700 ms; 31 s each.
struct HeadPose {
  double yaw, pitch;
};
std::vector<HeadPose> Program1957(int jitterMdeg = 0) {
  struct Phase {
    std::vector<HeadPose> targets;
    double moveMs;
  };
  const Phase phases[3] = {{{{0, 55}, {0, -20}}, 600}, {{{0, 55}, {0, 5}}, 500},
                           {{{0, 55}, {-60, -10}, {0, 55}, {60, -10}}, 700}};
  const double frameMs = 1000.0 / 45.0;
  std::vector<HeadPose> out;
  uint32_t rng = 12345;
  auto jit = [&]() {  // uniform in +-jitterMdeg millidegrees
    rng = rng * 1664525u + 1013904223u;
    return jitterMdeg * ((rng >> 8) / 8388608.0 - 1.0) / 1000.0;
  };
  HeadPose cur{0, 0};
  for (const Phase& ph : phases) {
    const double phaseEnd = (out.size() * frameMs) + 31000.0;
    size_t ti = 0;
    while (out.size() * frameMs < phaseEnd) {
      const HeadPose from = cur, to = ph.targets[ti % ph.targets.size()];
      const int moveFrames = static_cast<int>(ph.moveMs / frameMs + 0.5);
      for (int k = 1; k <= moveFrames; ++k) {
        const double s = static_cast<double>(k) / moveFrames, e = s * s * s * (s * (s * 6 - 15) + 10);
        out.push_back({from.yaw + (to.yaw - from.yaw) * e + jit(), from.pitch + (to.pitch - from.pitch) * e + jit()});
      }
      cur = to;
      for (int k = 0; k < static_cast<int>(4500.0 / frameMs); ++k) out.push_back({cur.yaw + jit(), cur.pitch + jit()});
      ++ti;
    }
  }
  return out;
}

struct GuardOut {
  uint64_t frames = 0, skipped = 0, probes = 0, uncovered = 0, viewWater = 0, wrongViews[4] = {};
  w1::BadRuns bad;
};
// Mode 3 over the head program: probes every `every`, each frame's counts read back `lat` frames later (the gate and,
// with `guard`, the proofs). The probe's test is taken as exact here (live it can undercount by the stale shore wave).
GuardOut ReplayHead(const std::vector<HeadPose>& head, int lat, int every, bool guard) {
  struct FR {
    uint8_t state[4];
    bool water[4];
    w1cam::Cam cam[4];
  };
  std::vector<FR> rec(head.size());
  w1::Gate g;
  g.Start();
  w1::Proofs pr[4];
  GuardOut o;
  for (size_t i = 0; i < head.size(); ++i) {
    if (i >= static_cast<size_t>(lat)) {
      const FR& r = rec[i - lat];
      bool any = false;
      for (int v = 0; v < 4; ++v) {
        const uint8_t s = r.state[v];
        const bool known = s == w1::kStStock || s == w1::kStUncovered || s == w1::kStProbe || s == w1::kStForced;
        if (known && r.water[v]) any = true;
        if (guard && known && !r.water[v]) pr[v].Add(i - lat, r.cam[v]);
      }
      g.OnFrameRead(any);
    }
    for (w1::Proofs& p : pr) p.Prune(i, w1::ProofAge(every));
    g.BeginFrame();
    bool bad = false;
    FR& r = rec[i];
    for (int v = 0; v < 4; ++v) {
      r.cam[v] = MakeCam(head[i].yaw, head[i].pitch, kSpec1957[v]);
      r.water[v] = WaterIn(head[i].yaw, head[i].pitch, kSpec1957[v]);
      o.viewWater += r.water[v] ? 1 : 0;
      w1::ViewPlan p = w1::PlanFor(g, 3, i, v, every);
      if (guard && (p == w1::kPlanTest || p == w1::kPlanSkip)) p = w1::GuardPlan(p, pr[v].Covers(r.cam[v], w1::kSlackDeg));
      r.state[v] = p == w1::kPlanStock ? w1::kStStock : p == w1::kPlanForced ? w1::kStForced : p == w1::kPlanTest
                 ? w1::kStProbe : p == w1::kPlanSkip ? w1::kStSkipped : w1::kStUncovered;
      o.skipped += p == w1::kPlanSkip, o.probes += p == w1::kPlanTest, o.uncovered += p == w1::kPlanUncovered;
      if (w1::NoSubmitWrong(p, r.water[v])) ++o.wrongViews[v], bad = true;
    }
    o.bad.Frame(bad);
    ++o.frames;
  }
  return o;
}

void Head1957() {
  // The recorded frames of the run through the time-only rule (its frame ids, read-back latency 1 as live): the run's
  // misses frame for frame (951, 1409-1411, 1867, 2373-2375, 2823, 3264-3267, 4250-4251, 4707), plus one more turn at
  // 3782-3783 that live drew by chance: a pause re-armed the start guard at frame 3780 (reason 4 in the CSV), which a
  // replay without the pause does not have. So every one of the nine sky -> water turns is a miss.
  {
    const Replay3Out r = Replay3(kFx1957, 1, 4, 1);
    printf("     1957 recorded frames, time-only rule, probe 4, latency 1: %llu wrong frames in %llu episodes, longest "
           "%llu (live: 16 in 8, longest 4, the 9th turn drawn under a re-armed start guard)\n",
           (unsigned long long)r.bad.frames, (unsigned long long)r.bad.episodes, (unsigned long long)r.bad.longest);
    Check(r.bad.frames == 18 && r.bad.episodes == 9 && r.bad.longest == 4,
          "W1 no-submit replay of verify run 20261205-1957's recorded frames: the time-only rule misses at every "
          "sky -> water turn (live 16 frames in 8 episodes, longest 4, + 2 frames the run's pause guard hid)");
  }
  const std::vector<HeadPose> head = Program1957();
  bool ok = true;
  for (int lat = 1; lat <= 3; ++lat) {
    const GuardOut old = ReplayHead(head, lat, 4, false), now = ReplayHead(head, lat, 4, true);
    const uint64_t periphOld = old.wrongViews[0] + old.wrongViews[1];
    // Mode 3 without the guard reproduces the run: misses at every sky -> water turn, periphery views, 1-4 frames
    // (run: 16 frames in 8 episodes, longest 4, v0 15 / v1 16 view-frames). With it: none, and the skipping during
    // the dwells is kept.
    const bool l = old.bad.episodes >= 6 && old.bad.longest >= 1 && old.bad.longest <= 3 + lat && periphOld > 0 &&
                   now.bad.frames == 0 && now.skipped + now.probes >= (old.skipped + old.probes) * 9 / 10;
    printf("     1957 head program, probe 4, latency %d: time-only %llu wrong frames in %llu episodes (longest %llu; "
           "view-frames %llu/%llu/%llu/%llu), %llu skipped + %llu probes; with the spatial guard %llu wrong frames, "
           "%llu skipped + %llu probes, %llu drawn uncovered, of %llu frames\n",
           lat, (unsigned long long)old.bad.frames, (unsigned long long)old.bad.episodes,
           (unsigned long long)old.bad.longest, (unsigned long long)old.wrongViews[0],
           (unsigned long long)old.wrongViews[1], (unsigned long long)old.wrongViews[2],
           (unsigned long long)old.wrongViews[3], (unsigned long long)old.skipped, (unsigned long long)old.probes,
           (unsigned long long)now.bad.frames, (unsigned long long)now.skipped, (unsigned long long)now.probes,
           (unsigned long long)now.uncovered, (unsigned long long)now.frames);
    ok = ok && l;
  }
  // Tracking noise: +-4 mdeg (under the slack) and +-30 mdeg (over it) on every frame: never wrong; the first keeps
  // at least 85 % of the skipping (two jitters of 4 mdeg can add to more than the slack), the second is printed (the union of the last proofs covers part of it).
  const GuardOut ref = ReplayHead(head, 2, 4, true);
  const GuardOut j4 = ReplayHead(Program1957(4), 2, 4, true), j30 = ReplayHead(Program1957(30), 2, 4, true);
  printf("     1957 head program with tracking noise (latency 2): +-4 mdeg %llu skipped + %llu probes (%llu wrong), "
         "+-30 mdeg %llu + %llu (%llu wrong); still head %llu + %llu\n",
         (unsigned long long)j4.skipped, (unsigned long long)j4.probes, (unsigned long long)j4.bad.frames,
         (unsigned long long)j30.skipped, (unsigned long long)j30.probes, (unsigned long long)j30.bad.frames,
         (unsigned long long)ref.skipped, (unsigned long long)ref.probes);
  ok = ok && j4.bad.frames == 0 && j30.bad.frames == 0 && j4.skipped + j4.probes >= (ref.skipped + ref.probes) * 85 / 100;
  Check(ok, "W1 spatial guard, replay of verify run 20261205-1957's head program (coast, pitch / diagonal sweeps up to "
            "5 deg per frame, read-back latency 1-3): the time-only rule misses water entering the periphery at every "
            "turn (1-4 frames, as live); with the guard no view-frame is left out with water in it, at least 90 % of "
            "the skipping stays, and tracking noise never makes it wrong");
}

// ---------------------------------------------------------------------------
// The whole path on a device, with fake DCS passes
// ---------------------------------------------------------------------------
struct FakePass {
  void* vt;
  uint64_t len;
  char name[32];
};
char g_vtTag[5];  // distinct fake vtable addresses
FakePass g_pTerrain{&g_vtTag[0], 0, {}}, g_pM{&g_vtTag[1], 17, "WaterWaveMaskPass"}, g_pR{&g_vtTag[2], 0, {}},
    g_pRiv{&g_vtTag[3], 0, {}}, g_pSea{&g_vtTag[4], 0, {}}, g_pOther{&g_vtTag[0], 0, {}};

struct Rig {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  ID3D11Texture2D *ds = nullptr, *gb = nullptr, *mask = nullptr, *refr = nullptr;
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11RenderTargetView *gbRtv = nullptr, *maskRtv = nullptr, *refrRtv = nullptr;
  ID3D11Buffer *cbM = nullptr, *cbW = nullptr;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11DepthStencilState *dssMark = nullptr, *dssOff = nullptr, *dssPlain = nullptr;
  float waterDepth = 0.3f;  // reversed Z, GREATER_EQUAL: visible above the terrain's 0.5
  bool unknownDraw = false;
  bool flushInM = false;  // bugfix-07: M uploads, Flushes (d3d11 toggles its table), uploads twice more
  bool flushBeforeM = false;  // the table is in its "after flush" state as M's block begins
  bool viaClass = false;  // the uploads come from DCS's constant buffer class, with the guard's hooks on it
  uint32_t tag = 0;  // this frame's value: M's colour, R's clear, the uploads
};
Rig g_rig;

void Upload(ID3D11Buffer* b, float d, uint32_t tag) {
  const float v[4] = {d, (tag & 0xff) / 255.0f, ((tag >> 8) & 0xff) / 255.0f, 0.5f};
  if (g_rig.viaClass) {
    alignas(16) uint8_t cb[0x60] = {};
    memcpy(cb + eiguard::kCbBuf, &b, sizeof(b));
    eiguard::CbUpdate(cb, v, sizeof(v));
    return;
  }
  g_rig.ctx->UpdateSubresource(b, 0, nullptr, v, 0, 0);
}
bool __fastcall ClassUpdate(void* self, const void* data, int32_t) {  // what DCS's does with a buffer the GPU keeps
  g_rig.ctx->UpdateSubresource(eiguard::At(self, eiguard::kCbBuf), 0, nullptr, data, 0, 0);
  return true;
}
void Draw(ID3D11Buffer* cb) {
  ID3D11DeviceContext* c = g_rig.ctx;
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  c->IASetInputLayout(nullptr);
  c->VSSetShader(g_rig.vs, nullptr, 0);
  c->PSSetShader(g_rig.ps, nullptr, 0);
  c->VSSetConstantBuffers(0, 1, &cb);
  c->PSSetConstantBuffers(0, 1, &cb);
  D3D11_VIEWPORT vp{0, 0, 64, 64, 0, 1};
  c->RSSetViewports(1, &vp);
  c->Draw(3, 0);
}
void __fastcall FakeExec(void* pass, uint64_t) {
  ID3D11DeviceContext* c = g_rig.ctx;
  if (pass == &g_pTerrain) {
    c->ClearDepthStencilView(g_rig.dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.5f, 0);
    const float black[4] = {0, 0, 0, 0};
    c->ClearRenderTargetView(g_rig.gbRtv, black);
  } else if (pass == &g_pM) {
    if (g_rig.flushInM) {
      Upload(g_rig.cbM, 0.5f, g_rig.tag ^ 0x5a);
      c->Flush();
      Upload(g_rig.cbM, 0.5f, g_rig.tag ^ 0xa5);  // the first call after the Flush: d3d11 rewrites its table here
    }
    Upload(g_rig.cbM, 0.5f, g_rig.tag);
    c->OMSetRenderTargets(1, &g_rig.maskRtv, nullptr);
    c->OMSetDepthStencilState(g_rig.dssOff, 0);
    c->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    Draw(g_rig.cbM);
  } else if (pass == &g_pR) {
    const float col[4] = {(g_rig.tag & 0xff) / 255.0f, 0, 0, 1};
    c->ClearRenderTargetView(g_rig.refrRtv, col);
  } else if (pass == &g_pRiv || pass == &g_pSea) {
    Upload(g_rig.cbW, 0.95f, 0xffff);  // a first upload to the same buffer: only the last one may count
    Upload(g_rig.cbW, g_rig.waterDepth, g_rig.tag);
    c->OMSetRenderTargets(1, &g_rig.gbRtv, g_rig.dsv);
    c->OMSetDepthStencilState(g_rig.unknownDraw && pass == &g_pRiv ? g_rig.dssPlain : g_rig.dssMark, 0x10);
    c->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    Draw(g_rig.cbW);
  }
}

uint32_t ReadTexel(ID3D11Texture2D* t) {
  D3D11_TEXTURE2D_DESC d{};
  t->GetDesc(&d);
  d.BindFlags = 0, d.Usage = D3D11_USAGE_STAGING, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ, d.MiscFlags = 0;
  ID3D11Texture2D* s = nullptr;
  if (FAILED(g_rig.dev->CreateTexture2D(&d, nullptr, &s))) return 0xdeadbeef;
  g_rig.ctx->CopyResource(s, t);
  D3D11_MAPPED_SUBRESOURCE m{};
  uint32_t v = 0xdeadbeef;
  if (SUCCEEDED(g_rig.ctx->Map(s, 0, D3D11_MAP_READ, 0, &m))) {
    v = static_cast<const uint32_t*>(m.pData)[32 * (m.RowPitch / 4) + 32];  // the centre texel
    g_rig.ctx->Unmap(s, 0);
  }
  s->Release();
  return v;
}
bool ReadBuffer(ID3D11Buffer* b, float out[4]) {
  D3D11_BUFFER_DESC d{};
  b->GetDesc(&d);
  d.BindFlags = 0, d.Usage = D3D11_USAGE_STAGING, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ, d.MiscFlags = 0;
  ID3D11Buffer* s = nullptr;
  if (FAILED(g_rig.dev->CreateBuffer(&d, nullptr, &s))) return false;
  g_rig.ctx->CopyResource(s, b);
  D3D11_MAPPED_SUBRESOURCE m{};
  const bool ok = SUCCEEDED(g_rig.ctx->Map(s, 0, D3D11_MAP_READ, 0, &m));
  if (ok) memcpy(out, m.pData, 16), g_rig.ctx->Unmap(s, 0);
  s->Release();
  return ok;
}
inline uint32_t MaskTag(uint32_t texel) { return texel & 0xffff; }  // M draws (tag low byte, next byte) into R, G

bool Setup() {
  Rig& r = g_rig;
  w1::g_probeFrameMs = 1e9;  // frames of any length here: the interval counts frames, as at 90 fps
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (!r.dev && (getenv("QV_W1_WARP") ||  // no hardware device: beside a user of the GPU
       FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &r.dev, nullptr,
                                &r.ctx))) &&
      FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &r.dev, nullptr,
                               &r.ctx)))
    return false;
  D3D11_TEXTURE2D_DESC td{};
  td.Width = td.Height = 64;
  td.MipLevels = td.ArraySize = 1;
  td.SampleDesc.Count = 1;
  td.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
  td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
  if (FAILED(r.dev->CreateTexture2D(&td, nullptr, &r.ds)) || FAILED(r.dev->CreateDepthStencilView(r.ds, nullptr, &r.dsv)))
    return false;
  td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  td.BindFlags = D3D11_BIND_RENDER_TARGET;
  for (auto p : {std::make_pair(&r.gb, &r.gbRtv), std::make_pair(&r.mask, &r.maskRtv), std::make_pair(&r.refr, &r.refrRtv)})
    if (FAILED(r.dev->CreateTexture2D(&td, nullptr, p.first)) || FAILED(r.dev->CreateRenderTargetView(*p.first, nullptr, p.second)))
      return false;
  D3D11_BUFFER_DESC bd{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
  if (FAILED(r.dev->CreateBuffer(&bd, nullptr, &r.cbM)) || FAILED(r.dev->CreateBuffer(&bd, nullptr, &r.cbW))) return false;
  HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
  auto compile = dll ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(dll, "D3DCompile")) : nullptr;
  if (!compile) return false;
  static const char kSrc[] =
      "cbuffer C : register(b0) { float4 v; };\n"
      "float4 vs(uint id : SV_VertexID) : SV_Position {\n"
      "  float2 p = float2((id << 1) & 2, id & 2);\n"
      "  return float4(p * float2(2, -2) + float2(-1, 1), v.x, 1);\n"
      "}\n"
      "float4 ps() : SV_Target { return float4(v.y, v.z, v.w, 1); }\n";
  ID3DBlob *vb = nullptr, *pb = nullptr, *err = nullptr;
  compile(kSrc, sizeof(kSrc) - 1, "w1", nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vb, &err);
  if (err) err->Release(), err = nullptr;
  compile(kSrc, sizeof(kSrc) - 1, "w1", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &pb, &err);
  if (err) err->Release();
  if (!vb || !pb) return false;
  const bool sh = SUCCEEDED(r.dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &r.vs)) &&
                  SUCCEEDED(r.dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &r.ps));
  vb->Release(), pb->Release();
  if (!sh) return false;
  D3D11_DEPTH_STENCIL_DESC d{};
  d.DepthEnable = TRUE, d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL, d.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
  d.StencilEnable = TRUE, d.StencilReadMask = 0xff, d.StencilWriteMask = 0x38;
  d.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
  d.BackFace = d.FrontFace;
  if (FAILED(r.dev->CreateDepthStencilState(&d, &r.dssMark))) return false;
  d.StencilEnable = FALSE;
  if (FAILED(r.dev->CreateDepthStencilState(&d, &r.dssPlain))) return false;
  d.DepthEnable = FALSE;
  return SUCCEEDED(r.dev->CreateDepthStencilState(&d, &r.dssOff));
}

// The cameras the collect hook would publish (modes 3 / 4): a still head unless a check turns it.
double g_camPitch = 0;
UploadCapture* g_capture = nullptr;  // armed at every pass begin
int g_hmdViews = 4;
bool g_sensor = false, g_sensorOwnCall = false;  // a view with water in it before the headset's; culled in a call of its own
uint32_t g_sensorMask = 0;  // the mask right behind that view
void Frame(bool otherBetween = false) {
  ++g_rig.tag;
  ++g_quadFrame;
  {
    w1cam::Cam cams[4];
    for (int v = 0; v < 4; ++v) cams[v] = MakeCam(0, g_camPitch, kSpec1957[v]);
    w1cam::Publish(g_quadFrame.load(), cams);
  }
  const auto pass = [](void* p) {
    if (g_capture) g_capture->Arm();
    ptiming::Hook(p, 0);
  };
  perfgov::g_views = g_hmdViews + (g_sensor && !g_sensorOwnCall ? 1 : 0);
  pass(&g_pTerrain);
  if (g_sensor) {
    const float depth = g_rig.waterDepth;
    g_rig.waterDepth = 0.7f;
    pass(&g_pM), pass(&g_pR), pass(&g_pRiv), pass(&g_pSea);
    g_sensorMask = MaskTag(ReadTexel(g_rig.mask));
    g_rig.waterDepth = depth;
    pass(&g_pTerrain);
  }
  for (int v = 0; v < g_hmdViews; ++v) {
    if (g_rig.flushBeforeM) g_rig.ctx->Flush();
    pass(&g_pM);
    pass(&g_pR);
    if (otherBetween) pass(&g_pOther);
    pass(&g_pRiv);
    pass(&g_pSea);
  }
  gpttest::WaitGpuIdle(g_rig.dev, g_rig.ctx);  // the next frame reads this one's queries (latency 1)
}

uint64_t Sum(std::atomic<uint64_t>* a, int n = 4) {
  uint64_t s = 0;
  for (int i = 0; i < n; ++i) s += a[i].load();
  return s;
}

void Device() {
  if (!Setup()) {
    Check(false, "W1 device: create a D3D11 device, targets and shaders");
    return;
  }
  Rig& r = g_rig;
  void** vt = *reinterpret_cast<void***>(r.ctx);
  const int sDss = DcsQv_ContextSlot("OMSetDepthStencilState"), sBs = DcsQv_ContextSlot("OMSetBlendState"),
            sUpd = DcsQv_ContextSlot("UpdateSubresource");
  void* before[3] = {vt[sDss], vt[sBs], vt[sUpd]};
  auto tableStock = [&] { return vt[sDss] == before[0] && vt[sBs] == before[1] && vt[sUpd] == before[2]; };
  // The module's state, saved and replaced for this test.
  const ptiming::ExecFn origSave = ptiming::g_orig;
  ID3D11Device* devSave = shadowinst::g_device;
  const uint32_t opSave = sfilt::g_opMask.load();
  ptiming::g_orig = &FakeExec;
  bool (*const standsSave)() = ptiming::g_classStands;
  ptiming::g_classStands = [] { return true; };  // checked with the real slots in empty_item_skip_test.h Slots
  shadowinst::g_device = r.dev;
  sfilt::g_opMask = sfilt::kDefaultOps;
  w1::g_vtKind[g_pTerrain.vt] = w1::kOther;
  w1::g_vtKind[g_pM.vt] = w1::kNone;  // PassData: the inline name decides
  w1::g_vtKind[g_pR.vt] = w1::kRefr;
  w1::g_vtKind[g_pRiv.vt] = w1::kRivers;
  w1::g_vtKind[g_pSea.vt] = w1::kSea;
  w1::g_gapMs = 600000;  // a slow test machine is not a pause
  ptiming::g_intercept.store(&w1::Intercept);
  w1::g_mode = 1;

  // 1. Water hidden behind the terrain: 3 start-guard frames drawn, then every view skipped.
  r.waterDepth = 0.3f;
  for (int i = 0; i < 3; ++i) Frame();
  const uint32_t guardTag = r.tag;
  const uint32_t maskGuard = MaskTag(ReadTexel(r.mask)), refrGuard = ReadTexel(r.refr) & 0xff;
  for (int i = 0; i < 5; ++i) Frame();
  float cbM[4] = {}, cbW[4] = {};
  const bool bufs = ReadBuffer(r.cbM, cbM) && ReadBuffer(r.cbW, cbW);
  const uint32_t want = r.tag;
  const bool upOk = bufs && fabsf(cbM[1] - (want & 0xff) / 255.0f) < 1e-6f && fabsf(cbW[0] - 0.3f) < 1e-6f &&
                    fabsf(cbW[1] - (want & 0xff) / 255.0f) < 1e-6f;
  const uint32_t mask1 = MaskTag(ReadTexel(r.mask)), refr1 = ReadTexel(r.refr) & 0xff, ds1 = ReadTexel(r.ds);
  const uint64_t skipped1 = Sum(w1::g_cSkipped), forced1 = Sum(w1::g_cForced);
  Check(maskGuard == (guardTag & 0xffff) && refrGuard == (guardTag & 0xff) && mask1 == maskGuard && refr1 == refrGuard &&
            (ds1 >> 24) == 0 && skipped1 >= 12 && forced1 == 12 && w1::g_cReasons[w1::kRsStart].load() == 12,
        "W1 device: water hidden by the terrain: the 3 start-guard frames draw the mask and refraction, then every "
        "view's mask, refraction and water passes are skipped by the GPU (no stencil WATER)");
  Check(upOk, "W1 device: in skipped views every constant buffer still ends with the last bytes DCS uploaded (the "
              "replay after the predicated block; a second upload to the same buffer wins)");
  Check(tableStock(), "W1 device: DCS's context table holds d3d11's entries again after every block");

  // 2. Water in view: the test sees it, the same frame draws everything, then every view runs stock.
  r.waterDepth = 0.7f;
  Frame();
  const uint32_t mask2 = MaskTag(ReadTexel(r.mask)), ds2 = ReadTexel(r.ds), tag2 = r.tag;
  Frame();
  const bool stockNow = w1::g_gate.stock && w1::g_cSwitchStock.load() >= 1;
  Frame();
  Check(mask2 == (tag2 & 0xffff) && ((ds2 >> 24) & 0x38) == 0x10 && stockNow &&
            MaskTag(ReadTexel(r.mask)) == (r.tag & 0xffff) && Sum(w1::g_cStock) >= 4,
        "W1 device: water in view: the frame it appears draws mask and water (stencil WATER); then every view runs "
        "stock");

  // 3. Hidden again: stock for 90 dry frames, then tested and skipped again.
  r.waterDepth = 0.3f;
  for (int i = 0; i < 88; ++i) Frame();
  const bool stillStock = w1::g_gate.stock;
  for (int i = 0; i < 8; ++i) Frame();
  const uint32_t mask3 = MaskTag(ReadTexel(r.mask));
  Check(stillStock && !w1::g_gate.stock && w1::g_cSwitchTest.load() >= 1 && mask3 != (r.tag & 0xffff) &&
            Sum(w1::g_cSkipped) > skipped1,
        "W1 device: after 90 frames without water the views are tested again and skipped");

  // 4. A depth-stencil state during the test that does not mark water: the view runs stock ("unknown draw").
  r.unknownDraw = true;
  const uint64_t unk0 = w1::g_cReasons[w1::kRsUnknownDraw].load();
  Frame();
  Frame();
  const bool unk = w1::g_cReasons[w1::kRsUnknownDraw].load() >= unk0 + 4 && MaskTag(ReadTexel(r.mask)) == (r.tag & 0xffff);
  r.unknownDraw = false;
  // 5. Another pass between a view's water passes: what is held runs at once ("pass order").
  const uint64_t ord0 = w1::g_cReasons[w1::kRsPassOrder].load();
  Frame(true);
  Frame(true);
  const bool ord = w1::g_cReasons[w1::kRsPassOrder].load() >= ord0 + 4 && MaskTag(ReadTexel(r.mask)) == (r.tag & 0xffff);
  Frame();
  Check(unk && ord && tableStock(),
        "W1 device: a non-water depth-stencil state in the test and a foreign pass between the water passes both run "
        "the view stock (mask drawn), counted by reason");

  // 5b. bugfix-07: a Flush inside a tested view's mask pass. d3d11 switches its table at once, so the block's later
  //     uploads bypass the hook (dropped under the FALSE predicate, not replayed): the block is counted and the gate
  //     turns stock, so the next frames draw every view for real and the buffer ends with DCS's last upload again.
  {
    const bool testing = !w1::g_gate.stock;
    const uint64_t lost0 = w1::g_cUpdLost.load();
    r.flushInM = true;
    Frame();
    r.flushInM = false;
    const bool lost = w1::g_cUpdLost.load() > lost0 && w1::g_gate.warm > 0 && !w1::g_gate.stock;
    Frame();
    float m2[4] = {};
    const bool rb = ReadBuffer(r.cbM, m2);
    const float want2 = (r.tag & 0xff) / 255.0f;
    printf("     W1 flush in M: %llu blocks lost their upload hook; cbM after a guarded frame %.4f (want %.4f)\n",
           static_cast<unsigned long long>(w1::g_cUpdLost.load() - lost0), m2[1], want2);
    printf("     W1 flush in M: testing %d, read-back %d, mask tag %04x want %04x\n", testing, rb,
           MaskTag(ReadTexel(r.mask)), r.tag & 0xffff);
    Check(testing && lost && rb && fabsf(m2[1] - want2) < 1e-6f && MaskTag(ReadTexel(r.mask)) == (r.tag & 0xffff) &&
              tableStock(),
          "W1 device: a Flush inside a tested view's mask pass: the lost upload hook is counted, the start guard runs "
          "(mask drawn, the buffer holds DCS's last upload), the table is stock after the block");
    for (int i = 0; i < 4; ++i) Frame();  // the guard ends: tested again for the verify part
  }

  // 6. Verify: nothing skipped, the test and the real passes counted; M's target found for the mode-1 view.
  w1::g_mode = 2;
  const uint64_t kept0 = Sum(w1::g_cKept), sk0 = Sum(w1::g_cSkipped);
  for (int i = 0; i < 6; ++i) Frame();
  // (the last mode-1 frame, read back in the first verify frame, may add its 4 skipped views)
  const bool ver = Sum(w1::g_cKept) >= kept0 + 16 && Sum(w1::g_cSkipped) <= sk0 + 4 && MaskTag(ReadTexel(r.mask)) == (r.tag & 0xffff) &&
                   w1::g_nMt == 1 && Sum(w1::g_cViolR) == 0 && Sum(w1::g_cViolS) == 0;
  r.waterDepth = 0.7f;
  for (int i = 0; i < 3; ++i) Frame();
  Check(ver && Sum(w1::g_cViolR) == 0 && Sum(w1::g_cViolS) == 0 && ((ReadTexel(r.ds) >> 24) & 0x38) == 0x10,
        "W1 device: verify mode draws everything (stock picture), counts the test next to the real passes (no "
        "'test 0, real > 0'), and finds the mask pass's target for its mode-1 view of the test");

  // 8. No-submit (mode 3, probe every 4): hidden water: after the guard the views are probed or not submitted, M is
  // never drawn; water in view: the frame it appears is drawn without it, the next (read back) draws every view.
  // (The water of the last verify frames, read back after the switch, keeps the views stock for 90 dry frames.)
  auto untilTested = [&] {
    for (int i = 0; i < 120 && (w1::g_gate.stock || w1::g_gate.warm > 0 || w1::g_gate.forced); ++i) Frame();
  };
  // A runtime table switch inside a block (w1::g_cUpdLost: the start guard runs, about once in ten runs on this rig
  // without any Flush) changes what a window draws: such a window is measured again (at most 3 attempts).
  bool m3dry = false, m3wet = false;
  for (int attempt = 0; attempt < 3; ++attempt) {
    r.waterDepth = 0.3f;
    w1::g_probeEvery = 4;
    w1::g_mode = 3;
    Frame();
    untilTested();
    const uint64_t lost8 = w1::g_cUpdLost.load();
    const uint32_t mask8 = MaskTag(ReadTexel(r.mask));
    const uint64_t sk8 = Sum(w1::g_cSkipped), te8 = Sum(w1::g_cTested), kept8 = Sum(w1::g_cKept);
    for (int i = 0; i < 8; ++i) Frame();
    const uint64_t skipped8 = Sum(w1::g_cSkipped) - sk8, probes8 = Sum(w1::g_cTested) - te8;
    m3dry = MaskTag(ReadTexel(r.mask)) == mask8 && mask8 != (r.tag & 0xffff) && skipped8 >= 21 && skipped8 <= 24 &&
            probes8 >= 7 && probes8 <= 12 && Sum(w1::g_cKept) == kept8 && !w1::g_gate.stock && tableStock();
    if (!m3dry)
      printf("     no-submit dry: mask %x (was %x, tag %x), skipped %llu, probes %llu, kept +%llu, stock %d, upload hook "
             "lost +%llu\n",
             MaskTag(ReadTexel(r.mask)), mask8, r.tag, (unsigned long long)skipped8, (unsigned long long)probes8,
             (unsigned long long)(Sum(w1::g_cKept) - kept8), w1::g_gate.stock ? 1 : 0,
             (unsigned long long)(w1::g_cUpdLost.load() - lost8));
    r.waterDepth = 0.7f;
    Frame();
    const uint32_t ds8a = ReadTexel(r.ds), mask8a = MaskTag(ReadTexel(r.mask));
    Frame();
    const uint32_t ds8b = ReadTexel(r.ds);
    m3wet = ((ds8a >> 24) & 0x38) == 0 && mask8a == mask8 && w1::g_gate.stock && ((ds8b >> 24) & 0x38) == 0x10 &&
            MaskTag(ReadTexel(r.mask)) == (r.tag & 0xffff);
    if (w1::g_cUpdLost.load() == lost8) break;
    printf("     no-submit: a runtime table switch inside a block during the window: measured again\n");
  }
  Check(m3dry, "W1 device no-submit: hidden water: after the 3 guard frames each frame probes one view and does not "
               "submit the other three; the mask pass is never drawn");
  Check(m3wet, "W1 device no-submit: water appears: that frame is drawn without it (the guard is temporal), the next "
               "frame (read back) draws mask and water in every view");

  // 8b. A cut, or another mode: a frame recorded before it and read back after it proves nothing; one recorded after it does.
  {
    const auto proofs = [] {
      int n = 0;
      for (const w1::Proofs& p : w1::g_proofs) n += p.n;
      return n;
    };
    r.waterDepth = 0.3f;
    w1::g_mode = 3;
    Frame();
    untilTested();
    for (int i = 0; i < 4; ++i) Frame();
    const int had = proofs();
    scenecut::g_cuts.fetch_add(1);
    Frame();
    const int cut = proofs();
    Frame();
    const int after = proofs();
    w1::g_mode = 4;
    Frame();
    const int mode = proofs();
    printf("     no-submit: proofs %d, after a cut %d, a frame later %d, after a mode change %d\n", had, cut, after, mode);
    Check(had > 0 && !cut && after == 4 && !mode, "W1 device no-submit: a dry frame from before a cut or a mode change is no proof after it, a dry frame behind it is");
  }

  // 8c. The upload capture of the empty terrain items holds the upload entry at every pass begin (the default ini): the
  //     mask pass still runs its CPU side alone (mode 3), the predicated blocks still run (mode 1), the capture sees every
  //     upload and the buffers end with the last ones.
  bool cap3 = false, cap1 = false;
  for (int attempt = 0; attempt < 3 && !(cap3 && cap1); ++attempt) {
    UploadCapture cap(r.ctx);
    uint64_t seen = 0;
    UploadCapture::see = [&](ID3D11Resource* b, const void*) { seen += b == r.cbM || b == r.cbW; };
    g_capture = &cap;
    r.waterDepth = 0.3f;
    const auto last = [&] {
      float m[4] = {};
      return ReadBuffer(r.cbM, m) && fabsf(m[1] - (r.tag & 0xff) / 255.0f) < 1e-6f;
    };
    const uint64_t lost = w1::g_cUpdLost.load();
    w1::g_mode = 3;
    Frame();
    untilTested();
    const uint32_t mask = MaskTag(ReadTexel(r.mask));
    const uint64_t taken = w1::g_cReasons[w1::kRsHookTaken].load(), sk = Sum(w1::g_cSkipped), real = w1::g_cMaskReal.load();
    uint64_t s0 = seen;
    for (int i = 0; i < 8; ++i) Frame();
    cap3 = MaskTag(ReadTexel(r.mask)) == mask && mask != (r.tag & 0xffff) && Sum(w1::g_cSkipped) >= sk + 21 && seen > s0 && w1::g_cMaskReal.load() == real;
    w1::g_mode = 1;
    Frame();
    untilTested();
    const uint32_t mask1c = MaskTag(ReadTexel(r.mask));
    const uint64_t sk1 = Sum(w1::g_cSkipped);
    s0 = seen;
    for (int i = 0; i < 8; ++i) Frame();
    cap1 = MaskTag(ReadTexel(r.mask)) == mask1c && mask1c != (r.tag & 0xffff) && Sum(w1::g_cSkipped) >= sk1 + 28 && last() &&
           seen >= s0 + 8 * 4 * 5 && w1::g_cReasons[w1::kRsHookTaken].load() == taken &&
           vt[sUpd] != reinterpret_cast<void*>(&w1::H_Upd);
    g_capture = nullptr;
    if (!(cap3 && cap1))
      printf("     upload capture: mode 3 ok %d, mode 1 ok %d, hook taken +%llu, uploads seen %llu, upload hook lost +%llu\n", cap3, cap1,
             (unsigned long long)(w1::g_cReasons[w1::kRsHookTaken].load() - taken), (unsigned long long)(seen - s0),
             (unsigned long long)(w1::g_cUpdLost.load() - lost));
  }
  Check(cap3, "W1 device: with the empty items' upload capture in the table the mask pass is not drawn in tested views (mode 3)");
  Check(cap1, "W1 device: with the capture in the table the hidden views are skipped (mode 1), it sees every upload, the buffers hold the last ones");

  // 8d. A hook that is not known in the upload entry: the mask pass is drawn for real, and counted.
  {
    w1::g_mode = 3;
    Frame();
    untilTested();
    const uint64_t real = w1::g_cMaskReal.load();
    void* const cap = d3ds::g_upCaptureHook;
    {
      UploadCapture held(r.ctx);
      g_capture = &held;
      d3ds::g_upCaptureHook = nullptr;  // as if it were any other hook of ours
      Frame();
      d3ds::g_upCaptureHook = cap;
      g_capture = nullptr;
    }
    const uint64_t n = w1::g_cMaskReal.load() - real;
    Check(n >= 1 && n <= 4 && MaskTag(ReadTexel(r.mask)) == (r.tag & 0xffff),
          "W1 device: another hook in the upload entry: a tested view's mask pass is drawn for real and counted");
  }

  // 8e. DCS's uploads come from its buffer class, and d3d11 switches its table inside the mask pass or just before it:
  //     nothing is lost, the buffer holds DCS's last upload right after the frame, and no start guard is needed. With and
  //     without the empty items' capture; with it, the real guard watches the buffer and stands. A frame at a time from a
  //     tested state, so that each view is the frame's last probe at some time (a view drawn after it uploads again).
  {
    const auto cbSave = eiguard::g_cbUpdate;
    eiguard::g_cbUpdate = &ClassUpdate;
    r.viaClass = true;
    const bool hookedSave = eiguard::g_hooked.exchange(true);
    for (const bool capture : {false, true})
      for (const bool inside : {true, false}) {
        r.waterDepth = 0.3f;
        w1::g_mode = 3;
        w1::g_sawOther = false;
        std::unique_ptr<UploadCapture> cap;
        if (capture) {
          cap = std::make_unique<UploadCapture>(r.ctx);
          asubg::g_obsUpload = [](ID3D11DeviceContext*, ID3D11Resource* b, const D3D11_BOX* box, const void* p) { eiguard::Direct(b, box, p); };
          g_capture = cap.get();
          eiguard::Begin(77);
          eiguard::Lock lock;
          eiguard::Learn(eiguard::g_cb10, r.cbM);
        }
        Frame();
        untilTested();
        const auto sum = [](std::atomic<uint64_t>* a) { return Sum(a, ptiming::kBrs); };
        const uint64_t saved = sum(w1::g_cUpSaved), missed = sum(w1::g_cUpMissed), old = sum(w1::g_cUpOld), lost = w1::g_cUpdLost.load(), again = eiguard::c_again.load(),
                       probes = Sum(w1::g_cTested), real = w1::g_cMaskReal.load();
        int right = 0;
        for (int i = 0; i < 8; ++i) {
          untilTested();
          (inside ? r.flushInM : r.flushBeforeM) = true;
          Frame();
          r.flushInM = r.flushBeforeM = false;
          float m[4] = {};
          right += ReadBuffer(r.cbM, m) && fabsf(m[1] - (r.tag & 0xff) / 255.0f) < 1e-6f;
        }
        const uint64_t s = sum(w1::g_cUpSaved) - saved;
        const std::string guard = capture ? eiguard::Broken() : "";
        const bool ok = right == 8 && sum(w1::g_cUpMissed) == missed && sum(w1::g_cUpOld) == old && w1::g_cUpdLost.load() == lost && Sum(w1::g_cTested) > probes &&
                        w1::g_cMaskReal.load() == real && (!inside || s >= 8) && guard.empty() && (!capture || eiguard::c_again.load() > again);
        char what[256];
        snprintf(what, sizeof(what), "W1 device: d3d11 switches its table %s the mask pass%s: DCS's last upload is in the buffer, no block is lost%s", inside ? "inside" : "just before",
                 capture ? " (beside the empty items' capture)" : "", capture ? ", and the empty items' guard stands" : "");
        Check(ok, what);
        if (!ok)
          printf("     right %d of 8, saved %llu missed %llu old %llu lost %llu, again %llu, guard: %s\n", right, (unsigned long long)s, (unsigned long long)(sum(w1::g_cUpMissed) - missed),
                 (unsigned long long)(sum(w1::g_cUpOld) - old), (unsigned long long)(w1::g_cUpdLost.load() - lost), (unsigned long long)(eiguard::c_again.load() - again), guard.c_str());
        g_capture = nullptr;
        if (capture) eiguard::Begin(0);
      }
    // Without the buffer classes there is no predicated block: the mask pass is drawn for real.
    ptiming::g_classStands = [] { return false; };
    untilTested();
    const uint64_t real = w1::g_cMaskReal.load();
    Frame();
    const bool drawn = w1::g_cMaskReal.load() > real && MaskTag(ReadTexel(r.mask)) == (r.tag & 0xffff);
    ptiming::g_classStands = [] { return true; };
    Check(drawn, "W1 device: without the hooks of DCS's buffer classes a tested view's mask pass is drawn for real and counted");
    r.viaClass = false;
    eiguard::g_cbUpdate = cbSave, eiguard::g_hooked = hookedSave;
  }

  // 9. Verify of no-submit (mode 4): the stock picture; the frame water appears in is counted as mode 3's error.
  bool v9 = false;
  for (int attempt = 0; attempt < 3; ++attempt) {
    r.waterDepth = 0.3f;
    w1::g_mode = 4;
    Frame();
    untilTested();
    const uint64_t lost9 = w1::g_cUpdLost.load();
    const bool tested9 = !w1::g_gate.stock;
    const uint64_t wSb = Sum(w1::g_cWrongSkip), wPb = Sum(w1::g_cWrongProbe), bfb = w1::g_cBadFrames.load();
    for (int i = 0; i < 8; ++i) Frame();
    const uint64_t wS0 = Sum(w1::g_cWrongSkip), wP0 = Sum(w1::g_cWrongProbe), bf0 = w1::g_cBadFrames.load(),
                   ep0 = w1::g_cBadEpisodes.load();
    const bool v9dry = wS0 == wSb && wP0 == wPb && bf0 == bfb && MaskTag(ReadTexel(r.mask)) == (r.tag & 0xffff) &&
                       !w1::g_gate.stock && Sum(w1::g_cSkipped) > 0;
    r.waterDepth = 0.7f;
    Frame();
    const bool drawn9 = ((ReadTexel(r.ds) >> 24) & 0x38) == 0x10;
    for (int i = 0; i < 3; ++i) Frame();
    const uint64_t wS = Sum(w1::g_cWrongSkip) - wS0, wP = Sum(w1::g_cWrongProbe) - wP0;
    v9 = v9dry && drawn9 && wS == 3 && wP == 1 && w1::g_cBadFrames.load() == bf0 + 1 &&
         w1::g_cBadEpisodes.load() == ep0 + 1 && w1::g_cBadLongest.load() == 1 && w1::g_gate.stock;
    if (!v9)
      printf("     no-submit verify: dry ok %d, drawn %d, wrong skipped %llu probed %llu, bad frames %llu longest %llu, "
             "stock %d (tested after the wait %d, upload hook lost +%llu)\n", v9dry ? 1 : 0, drawn9 ? 1 : 0,
             (unsigned long long)wS, (unsigned long long)wP, (unsigned long long)w1::g_cBadFrames.load(),
             (unsigned long long)w1::g_cBadLongest.load(), w1::g_gate.stock ? 1 : 0, tested9 ? 1 : 0,
             (unsigned long long)(w1::g_cUpdLost.load() - lost9));
    if (w1::g_cUpdLost.load() == lost9) break;
    printf("     no-submit verify: a runtime table switch inside a block during the window: measured again\n");
  }
  Check(v9,
        "W1 device no-submit verify: everything drawn; dry frames count nothing; the frame water appears in counts "
        "3 skipped and 1 probed view as mode 3's error (1 frame, 1 episode), then every view is stock");

  // 10. The spatial guard: water appears in the same frame the camera turns (3 deg). Mode 3 draws it in that frame
  //     (every view uncovered); mode 4 counts no error and 4 view-frames the time-only rule would have left out.
  bool g10 = false, g10v = false;
  for (int attempt = 0; attempt < 3 && !(g10 && g10v); ++attempt) {
    g_camPitch = 0;
    r.waterDepth = 0.3f;
    w1::g_mode = 3;
    Frame();
    untilTested();
    const uint64_t lost10 = w1::g_cUpdLost.load();
    for (int i = 0; i < 8; ++i) Frame();
    const uint64_t sk10 = Sum(w1::g_cSkipped), un10 = Sum(w1::g_cUncov);
    for (int i = 0; i < 4; ++i) Frame();
    const bool skipping = Sum(w1::g_cSkipped) >= sk10 + 10 && Sum(w1::g_cUncov) == un10;
    g_camPitch = 3;
    r.waterDepth = 0.7f;
    Frame();
    const uint32_t ds10 = ReadTexel(r.ds);
    Frame();
    g10 = skipping && ((ds10 >> 24) & 0x38) == 0x10 && Sum(w1::g_cUncov) >= un10 + 4 && w1::g_gate.stock;
    // Mode 4, the same turn from a covered, tested state.
    r.waterDepth = 0.3f;
    w1::g_mode = 4;
    Frame();
    untilTested();
    for (int i = 0; i < 8; ++i) Frame();
    const uint64_t wS = Sum(w1::g_cWrongSkip), wP = Sum(w1::g_cWrongProbe), bf = w1::g_cBadFrames.load(),
                   rs = Sum(w1::g_cRescued);
    g_camPitch = 6;
    r.waterDepth = 0.7f;
    for (int i = 0; i < 3; ++i) Frame();
    g10v = Sum(w1::g_cWrongSkip) == wS && Sum(w1::g_cWrongProbe) == wP && w1::g_cBadFrames.load() == bf &&
           Sum(w1::g_cRescued) == rs + 4 && w1::g_gate.stock;
    if (!(g10 && g10v))
      printf("     spatial guard device: mode 3 skipping %d drawn %d (uncovered +%llu, stock %d); mode 4 wrong +%llu/+%llu "
             "bad +%llu rescued +%llu (upload hook lost +%llu)\n", skipping ? 1 : 0, ((ds10 >> 24) & 0x38) == 0x10 ? 1 : 0,
             (unsigned long long)(Sum(w1::g_cUncov) - un10), w1::g_gate.stock ? 1 : 0,
             (unsigned long long)(Sum(w1::g_cWrongSkip) - wS), (unsigned long long)(Sum(w1::g_cWrongProbe) - wP),
             (unsigned long long)(w1::g_cBadFrames.load() - bf), (unsigned long long)(Sum(w1::g_cRescued) - rs),
             (unsigned long long)(w1::g_cUpdLost.load() - lost10));
  }
  g_camPitch = 0;
  // 11. Another view (a sensor picture, water in it) before the headset's. Head still, the headset's views dry. The uploads
  //     come from DCS's buffer class, as live (WARP switches its table inside every block).
  {
    const auto cbSave = eiguard::g_cbUpdate;
    const bool hookedSave = eiguard::g_hooked.exchange(true);
    eiguard::g_cbUpdate = &ClassUpdate;
    r.viaClass = true;
    w1::g_sawOther = false;
    w1::g_mode = 3;
    r.waterDepth = 0.3f;
    Frame();
    untilTested();
    for (int i = 0; i < 8; ++i) Frame();
    const auto sensor = [&] {
      g_sensor = true, Frame(), g_sensor = false;
      return g_sensorMask == (r.tag & 0xffff);  // its own mask pass ran
    };
    int wrong = 0, drawnOften = 0;
    uint64_t sk = Sum(w1::g_cSkipped);
    const uint64_t toStock = w1::g_gate.toStock, other = w1::g_cOtherView.load();
    for (int i = 0; i < 40; ++i) {  // on every other frame
      wrong += !sensor();
      Frame();
      drawnOften += w1::g_gate.stock;
    }
    const uint64_t skipped = Sum(w1::g_cSkipped) - sk;
    printf("     sensor view on every other frame: %d of 40 without its water, %llu views of the 40 frames between left out\n", wrong, (unsigned long long)skipped);
    Check(!wrong && !drawnOften && w1::g_gate.toStock == toStock && w1::g_cOtherView.load() == other + 40 && skipped >= 80,
          "W1 device: a sensor view first on every other frame: always drawn, its water is no news for the headset's views, which are still left out between");
    sk = Sum(w1::g_cSkipped);
    for (int i = 0; i < 20; ++i) wrong += !sensor();
    Frame();
    Check(!wrong && Sum(w1::g_cSkipped) - sk <= 4, "W1 device: five views in every frame: all of them are DCS's own");
    // Culled in a call of its own: seen by the number of mask passes, one frame late.
    untilTested();
    for (int i = 0; i < 8; ++i) Frame();
    g_sensorOwnCall = true;
    int late = 0;
    for (int i = 0; i < 20; ++i) late += !sensor(), Frame();
    sk = Sum(w1::g_cSkipped);
    for (int i = 0; i < 40; ++i) Frame();
    const bool held = Sum(w1::g_cSkipped) == sk;
    g_sensorOwnCall = false;
    for (int i = 0; i < 70; ++i) Frame();
    Check(late <= 1 && held && Sum(w1::g_cSkipped) > sk, "W1 device: a view the culling hook did not count: at most its first frame is judged as another view, then 90 frames are DCS's own");
    // A monitor: one view, no Quad Views, no cameras.
    g_hmdViews = 1;
    sk = Sum(w1::g_cSkipped);
    int gone = 0;
    for (int i = 0; i < 12; ++i) {
      Frame();
      if (i > 1) gone += MaskTag(ReadTexel(r.mask)) != (r.tag & 0xffff);
    }
    Check(!gone, "W1 device: one view (a monitor): drawn as DCS has it");
    g_hmdViews = 4;
    r.viaClass = false;
    eiguard::g_cbUpdate = cbSave, eiguard::g_hooked = hookedSave;
  }
  Check(g10 && g10v, "W1 device spatial guard: a still camera keeps skipping; water appearing as the camera turns is "
                     "drawn in that very frame (mode 3), and mode 4 counts it as prevented, not as an error");

  // 7. Key off: stock at the next pass, then Shutdown releases everything.
  w1::g_mode = 0;
  r.waterDepth = 0.3f;
  Frame();
  // No W1 hook left in DCS's context table. (Not "every slot equals what it held at the start": d3d11 itself swaps
  // these entries for a moment around its own submits, seen here as a stock table one read later.)
  const bool noHook = vt[sDss] != reinterpret_cast<void*>(&w1::H_Dss) && vt[sBs] != reinterpret_cast<void*>(&w1::H_Bs) &&
                      vt[sUpd] != reinterpret_cast<void*>(&w1::H_Upd);
  const bool off = w1::g_rMode == 0 && MaskTag(ReadTexel(r.mask)) == (r.tag & 0xffff) && noHook;
  if (!off)
    printf("     key 0: mode %d mask %x tag %x, a W1 hook left in the table %d (stock now %d)\n", w1::g_rMode,
           MaskTag(ReadTexel(r.mask)), r.tag & 0xffff, noHook ? 0 : 1, tableStock() ? 1 : 0);
  w1::Shutdown();
  Check(off && !ptiming::g_intercept.load() && !w1::g_ctx && w1::g_dssMap.empty() && w1::g_nMt == -1,
        "W1 device: key 0 runs DCS's passes untouched; Shutdown takes the intercept out and releases its objects");

  // Restore the module's state.
  ptiming::g_orig = origSave;
  ptiming::g_classStands = standsSave;
  shadowinst::g_device = devSave;
  sfilt::g_opMask = opSave;
  w1::g_vtKind.clear();
  w1::g_gapMs = 500;
  w1::g_probeFrameMs = 12.5;
  perfgov::g_views = -1;
  for (auto* p : {&r.ds, &r.gb, &r.mask, &r.refr}) if (*p) (*p)->Release(), *p = nullptr;
  if (r.dsv) r.dsv->Release();
  for (auto* p : {r.gbRtv, r.maskRtv, r.refrRtv}) if (p) p->Release();
  for (auto* p : {r.cbM, r.cbW}) if (p) p->Release();
  for (auto* p : {r.dssMark, r.dssOff, r.dssPlain}) if (p) p->Release();
  if (r.vs) r.vs->Release();
  if (r.ps) r.ps->Release();
  r.ctx->ClearState();
  r.ctx->Release();
  r.dev->Release();
  g_rig = Rig{};
}

// DCS's device refuses one object after another (no memory, the card lost): no pass of a view is touched until all are there.
int g_madeLeft = 0;  // creations until the refusal
template <int kSlot, class... A>
struct RefuseNext {
  using Fn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, A...);
  static inline Fn orig = nullptr;
  static HRESULT STDMETHODCALLTYPE Hook(ID3D11Device* d, A... a) { return g_madeLeft-- > 0 ? orig(d, a...) : E_OUTOFMEMORY; }
  static void Put(ID3D11Device* d, bool in) {
    void** const at = *reinterpret_cast<void***>(d) + kSlot;
    if (in) orig = reinterpret_cast<Fn>(*at);
    d3ds::WriteTablePointer(at, in ? reinterpret_cast<void*>(&Hook) : reinterpret_cast<void*>(orig));
  }
};
void Refusals() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (w1::g_ctx || FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) return Check(false, "W1 refusals: a WARP device");
  auto put = [&](bool in) {
    RefuseNext<20, const D3D11_BLEND_DESC*, ID3D11BlendState**>::Put(dev, in);
    RefuseNext<21, const D3D11_DEPTH_STENCIL_DESC*, ID3D11DepthStencilState**>::Put(dev, in);
    RefuseNext<24, const D3D11_QUERY_DESC*, ID3D11Query**>::Put(dev, in);
    RefuseNext<25, const D3D11_QUERY_DESC*, ID3D11Predicate**>::Put(dev, in);
  };
  ID3D11Device* const devWas = shadowinst::g_device;
  const auto interceptWas = ptiming::g_intercept.load();
  const uint32_t opsWas = sfilt::g_opMask.load();
  const uint64_t frameWas = ptiming::g_execFrame.load();
  shadowinst::g_device = dev, ptiming::g_intercept = &w1::Intercept, sfilt::g_opMask = 0;
  w1::g_mode = 3;
  w1::g_vtKind[&g_vtTag[0]] = w1::kOther;
  put(true);
  constexpr int kAll = 2 + w1::kRing * w1::kViews * 5;
  int stock = 0, frames = 0;
  for (; frames < 1000 && !w1::g_ready; ++frames) {
    g_madeLeft = frames < 4 ? 0 : 7;  // a few more each frame, then the refusal
    ptiming::g_execFrame = 1000 + frames;
    w1::Intercept(&g_pTerrain, 0);
    if (w1::g_ready) continue;
    g_madeLeft = 1 << 20;
    w1::Intercept(&g_pTerrain, 0);  // the same frame's next pass: it does not begin in the middle of a frame
    stock += !w1::g_ready && w1::g_cur < 0;
  }
  bool all = w1::g_ready && w1::g_dssNever && w1::g_false;
  for (const w1::FrameRec& f : w1::g_ring)
    for (const w1::Rec& r : f.r) all = all && r.pred && r.occR && r.occS && r.gtR && r.gtS;
  Check(all && stock == frames - 1 && frames == 4 + (kAll + 6) / 7, "W1 refusals: while DCS's device refuses an object the views run stock; it is asked again at the next frame, until all are there");
  if (stock != frames - 1 || frames != 4 + (kAll + 6) / 7) printf("     frames %d stock %d ready %d\n", frames, stock, w1::g_ready ? 1 : 0);
  // a blend state refused inside a test: nothing is written, and the view is drawn
  g_madeLeft = 0, w1::g_unknown = false;
  UINT mask0 = 1;
  const bool in = w1::BeginTest();
  ctx->OMGetBlendState(nullptr, nullptr, &mask0);
  const bool unknown = w1::g_unknown;
  w1::EndTest();
  UINT after = 0;
  ctx->OMGetBlendState(nullptr, nullptr, &after);
  Check(in && unknown && mask0 == 0 && after == 0xffffffff, "W1 refusals: a refused blend state writes no colour, and the view counts as not tested");
  put(false);
  w1::g_mode = 0;
  w1::Intercept(&g_pTerrain, 0);
  w1::Shutdown();
  Check(!w1::g_ctx && !w1::g_ready && !w1::g_ring[0].r[0].pred, "W1 refusals: Shutdown releases what was made");
  shadowinst::g_device = devWas, ptiming::g_intercept = interceptWas, sfilt::g_opMask = opsWas, ptiming::g_execFrame = frameWas;
  w1::g_vtKind.clear();
  ctx->Release();
  dev->Release();
}

void Run() {
  Refusals();
  Times();
  Pure();
  Fixtures();
  Fixtures3();
  Geometry();
  Head1957();
  Device();
}

}  // namespace w1test
