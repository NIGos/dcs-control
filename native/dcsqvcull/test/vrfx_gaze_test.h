// [VrFx] and the gaze over time, at 30, 45 and 90 rendered frames per second with an uneven render thread: the Eye-focus
// blur's saccade test and its fade-out, the G vision centre without a gaze and on canted displays.
#pragma once

namespace vfxgaze {

using namespace vrfx;

constexpr double kFps[3] = {30, 45, 90};
inline double TanDeg(double deg) { return std::tan(deg * kPi / 180); }

// Frames whose gaze is taken at even display times while the render thread steps at uneven ones.
struct Clock {
  double fps;
  int i = 0;
  double Gaze() const { return i / fps; }                       // s, the display time's
  double RenderDt() const {                                     // s since the last frame on the render thread
    constexpr double kUneven[5] = {1.0, 0.45, 1.55, 0.8, 1.2};  // the mean is 1
    return kUneven[i % 5] / fps;
  }
};
inline DofIn FarGaze(const Clock& c, double deg) {
  DofIn in;
  in.dt = c.RenderDt(), in.displayTime = 1'000'000'000 + static_cast<int64_t>(c.Gaze() * 1e9);
  in.gazeValid = in.depthValid = true, in.medianM = 20000, in.conf = 1, in.gazeX = TanDeg(deg);
  return in;
}
inline DofState Blurred() {
  DofState s;
  s.haveFocus = true, s.gain = 1;
  return s;
}

inline void PursuitKeepsTheBlur() {
  for (const double fps : kFps) {
    Params p;
    DofState s = Blurred();
    double lowest = 1;
    DofIn in;
    for (Clock c{fps}; c.Gaze() < 6; ++c.i) {
      const double phase = std::fmod(c.Gaze(), 1.0);  // 60 deg/s to and fro over 30 deg
      const DofIn now = FarGaze(c, 60 * (phase < 0.5 ? phase : 1 - phase) - 15);
      if (c.i % 7 != 3) in = now;  // now and then the layer has nothing new: the same sample again
      in.dt = now.dt;
      StepDof(s, in, p);
      lowest = std::min(lowest, s.gain);
    }
    char what[160];
    snprintf(what, sizeof(what), "vrfx focus, %.0f fps: a 60 deg/s pursuit is no saccade on an uneven render thread (%llu released, gain >= %.2f)",
             fps, static_cast<unsigned long long>(s.saccades), lowest);
    Check(s.saccades == 0 && lowest == 1, what);
  }
}

// The largest fall of the gain in one frame against the frame's length, and how long it took to 0.
struct Fall {
  bool byTime = true;
  double seconds = 0;
  void Note(double before, double after, double dt) {
    byTime = byTime && before - after <= dt / kFadeOutS + 1e-9;
    if (before > 0) seconds += dt;
  }
  bool Good(double fps) const { return byTime && seconds >= kFadeOutS - 1e-9 && seconds < kFadeOutS + 1.6 / fps; }
};

inline void ReleaseFades() {
  for (const double fps : kFps) {
    Params p;
    char what[160];
    {
      DofState s = Blurred();
      Fall fall;
      for (Clock c{fps}; c.Gaze() < 0.3; ++c.i) {
        const double x = std::clamp((c.Gaze() - 0.05) / 0.054, 0.0, 1.0);  // 15 deg in 54 ms
        const DofIn in = FarGaze(c, 15 * SmoothStep(0, 1, x));
        const double before = s.gain;
        StepDof(s, in, p);
        if (s.saccades && s.holdS > 0) fall.Note(before, s.gain, in.dt);
      }
      snprintf(what, sizeof(what), "vrfx focus, %.0f fps: one saccade found by its speed, the blur goes by time (%.0f ms)", fps, fall.seconds * 1000);
      Check(s.saccades == 1 && fall.Good(fps), what);
    }
    {
      DofState s = Blurred();
      Fall fall;
      bool oldPlane = true;
      for (Clock c{fps}; c.Gaze() < 0.3; ++c.i) {
        DofIn in = FarGaze(c, 0);
        in.medianM = 0.7;
        const double before = s.gain;
        StepDof(s, in, p);
        if (!s.newPlanes) oldPlane = oldPlane && s.focusD == 0;
        if (s.holdS > 0) fall.Note(before, s.gain, in.dt);
      }
      snprintf(what, sizeof(what), "vrfx focus, %.0f fps: a new plane is focused once the old one's blur is gone (%.0f ms)", fps, fall.seconds * 1000);
      Check(oldPlane && s.newPlanes == 1 && std::fabs(s.focusD - 1 / 0.7) < 1e-9 && fall.Good(fps), what);
    }
  }
}

inline double Apart(const float a[2], const float b[2]) { return GazeSpeedDps(a[0], a[1], b[0], b[1], 1); }  // degrees

inline void CentreHoldsAndGlides() {
  const float forward[2][2] = {};
  float gaze[4][2] = {};
  for (auto& g : gaze) g[0] = static_cast<float>(TanDeg(25));
  for (const double fps : kFps) {
    GazeCentre s;
    for (int i = 0; i < fps; ++i) StepGazeCentre(s, true, gaze, forward, 1 / fps);
    const bool onGaze = Apart(s.at[0], gaze[0]) < 0.01;
    double lost = 0, held = 0, there = 0, fastest = 0;
    const auto run = [&](bool valid, double seconds) {
      double t = 0;
      for (Clock c{fps}; t < seconds; ++c.i) {
        const double dt = c.RenderDt();
        float was[2] = {s.at[1][0], s.at[1][1]};
        StepGazeCentre(s, valid, gaze, forward, dt);
        t += dt;
        const double step = Apart(was, s.at[1]);
        fastest = std::max(fastest, step / dt);
        if (step > 0.01) there = t;
        else if (!there) held = t;
      }
    };
    run(false, 0.2);  // a blink
    run(true, 0.2);
    const bool blink = fastest < 0.05;
    held = there = 0;
    run(false, 1.5);
    lost = there;
    const bool ahead = Apart(s.at[0], forward[0]) < 0.01 && held > kGazeHoldS - 1.6 / fps;
    held = there = 0;
    run(true, 1.5);
    char what[200];
    snprintf(what, sizeof(what), "vrfx G centre, %.0f fps: a blink holds it, a lost gaze lets it glide ahead (there after %.2f s), a new one back (%.2f s), at most %.0f deg/s",
             fps, lost, there, fastest);
    Check(onGaze && blink && ahead && Apart(s.at[0], gaze[0]) < 0.01 && std::fabs(lost - 0.8) < 2.6 / fps && std::fabs(there - 0.5) < 2.6 / fps && fastest < 85, what);
  }
}

// DCS's gViewInv (column-major) of an eye canted `out` deg to the right on a head turned and pitched in the world.
inline void EyePose(double out, double yaw, double pitch, float m[16]) {
  const double a = yaw * kPi / 180, b = pitch * kPi / 180, o = out * kPi / 180;
  const double right[3] = {std::cos(a), 0, -std::sin(a)};
  const double ahead[3] = {std::sin(a) * std::cos(b), std::sin(b), std::cos(a) * std::cos(b)};
  const double up[3] = {-std::sin(a) * std::sin(b), std::cos(b), -std::cos(a) * std::sin(b)};
  memset(m, 0, 16 * sizeof(float));
  for (int c = 0; c < 3; ++c) {
    m[c * 4 + 0] = static_cast<float>(right[c] * std::cos(o) - ahead[c] * std::sin(o));
    m[c * 4 + 1] = static_cast<float>(up[c]);
    m[c * 4 + 2] = static_cast<float>(ahead[c] * std::cos(o) + right[c] * std::sin(o));
  }
  m[15] = 1;
}
// An eye's tangents as degrees to the right in the head's frame (directions in the horizontal plane).
inline double InHead(const float t[2], double out) { return std::atan(t[0]) * 180 / kPi + out; }

inline void CantedEyesAgree() {
  constexpr double kCant = 5;
  float eyes[2][16], forward[2][2] = {}, parallel[2][2] = {{9, 9}, {9, 9}};
  EyePose(-kCant, 130, -35, eyes[0]);
  EyePose(kCant, 130, -35, eyes[1]);
  const bool known = HeadForward(eyes, forward);
  Check(known && std::fabs(forward[0][0] - TanDeg(kCant)) < 1e-4 && std::fabs(forward[1][0] + TanDeg(kCant)) < 1e-4 &&
            std::fabs(forward[0][1]) < 1e-4 && std::fabs(forward[1][1]) < 1e-4,
        "vrfx G centre: straight ahead lies 5 deg inwards in eyes canted 5 deg outwards, however the head is turned");
  const float zero[2][16] = {};
  float kept[2][2] = {{0.1f, 0}, {-0.1f, 0}};
  EyePose(0, 10, 0, eyes[0]);
  EyePose(0, 10, 0, eyes[1]);
  Check(HeadForward(eyes, parallel) && std::fabs(parallel[0][0]) < 1e-5 && std::fabs(parallel[1][1]) < 1e-5 && !HeadForward(zero, kept) &&
            kept[0][0] == 0.1f,
        "vrfx G centre: parallel eyes look along their own axes; no poses, nothing learnt");
  float gaze[4][2] = {};
  for (int v = 0; v < 4; ++v) gaze[v][0] = static_cast<float>(TanDeg(25 - (v & 1 ? kCant : -kCant)));
  GazeCentre s;
  double apart = 0, last = 0;
  for (int i = 0; i < 45 * 4; ++i) {
    StepGazeCentre(s, i < 45 || i > 45 * 2.5, gaze, forward, 1 / 45.0);
    for (int v = 0; v < 4; v += 2) apart = std::max(apart, std::fabs(InHead(s.at[v], -kCant) - InHead(s.at[v + 1], kCant)));
    if (i == 45 * 2) last = InHead(s.at[2], -kCant);
  }
  Check(apart < 0.01 && std::fabs(last) < 0.01 && std::fabs(InHead(s.at[3], kCant) - 25) < 0.01,
        "vrfx G centre: both eyes see it in one direction, on the gaze, ahead and on the way between");
}

inline void BadGazeIsALostOne() {
  bool finite = true;
  for (const float bad : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
    const float forward[2][2] = {};
    float gaze[4][2] = {};
    GazeCentre s;
    for (int i = 0; i < 300; ++i) {
      for (auto& g : gaze) g[0] = i == 50 ? bad : 0.2f;
      StepGazeCentre(s, i <= 50 || i > 120, gaze, forward, 1 / 45.0);
      for (const auto& at : s.at) finite = finite && std::isfinite(at[0]) && std::isfinite(at[1]);
    }
    finite = finite && std::fabs(s.at[0][0] - 0.2f) < 1e-5;
  }
  Check(finite, "vrfx G centre: a gaze that is no number counts as lost, and the next good one is followed");
}

inline void Run() {
  BadGazeIsALostOne();
  PursuitKeepsTheBlur();
  ReleaseFades();
  CentreHoldsAndGlides();
  CantedEyesAgree();
}

}  // namespace vfxgaze
