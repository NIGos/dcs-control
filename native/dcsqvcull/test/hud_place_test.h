// Sharp HUD's learnt field with the HUD anywhere around the tracking space's forward (a headset centred with the cockpit
// behind it). Replayed as r101_test.h does: its views, its HUD points and statistics, read back two frames later.
#pragma once

namespace hudplace {

using namespace r101test;
constexpr double kDeg = r101test::kDeg;

// The GPU's angles for a box, through the rows it gets (RotRows).
inline void EncodeRows(uint32_t* w, const float rot[12], const float tan[4], double W, double H, const Box& b) {
  double lo[2] = {9, 9}, hi[2] = {-9, -9};
  for (int k = 0; k < 4; ++k) {
    const double c[3] = {tan[0] + (k & 1 ? b.x1 : b.x0) / W * (tan[1] - tan[0]), tan[2] - (k & 2 ? b.y1 : b.y0) / H * (tan[2] - tan[3]), -1};
    double d[3];
    for (int i = 0; i < 3; ++i) d[i] = rot[i * 4] * c[0] + rot[i * 4 + 1] * c[1] + rot[i * 4 + 2] * c[2];
    double a[2];
    sy::AzEl(d, a[0], a[1]);
    for (int i = 0; i < 2; ++i) lo[i] = std::min(lo[i], a[i]), hi[i] = std::max(hi[i], a[i]);
  }
  for (int i = 0; i < 2; ++i) w[i] = std::max(w[i], 0xffffffffu - sy::EncAng(lo[i])), w[i + 2] = std::max(w[i + 2], sy::EncAng(hi[i]));
}

// One focus view on a still, level HUD.
struct Sim {
  static constexpr int v = 2;
  ViewGeo g = kGeo[v];
  double pitch = -3;
  bool horizon = true;  // with the long horizon line (wider than a small focus view's window)
  sy::Field L;
  uint64_t frame = 0;
  struct Shot { sy::StatMeta m; uint32_t w[sy::kStatU] = {}; };
  std::deque<Shot> ring;
  // A frame with the head at headAz and the HUD's middle at hudAz (degrees), hudEl higher than its usual place; with
  // `other`, a second display of the same size there. True: the window holds all of the HUD in view.
  bool Frame(double headAz, double hudAz, const std::array<double, 2>* other = nullptr) {
    ++frame;
    float q[4];
    r95test::QuatYawPitch(-headAz, pitch, 0, q);  // (its yaw turns to the left)
    const Pose pose = PoseQ(q, g.tan);
    const bool scan = sy::ScanDue(L, frame, v, L.col.ok);
    if (scan) L.scanReq = false, L.lastScan = frame;
    const sy::WinOut w = sy::DecideWindow(L, pose, g.W, g.H, 1024, frame);
    std::vector<std::array<double, 2>> dirs;
    HudDirs(0, dirs);
    if (!horizon) dirs.resize(31 * 31);
    const size_t hud = dirs.size();
    for (size_t i = 0; other && i < hud; ++i) dirs.push_back({dirs[i][0] + (*other)[0], dirs[i][1] + (*other)[1]});
    for (size_t i = 0; i < hud; ++i) dirs[i][0] += hudAz;
    std::vector<Pt> all, in;
    for (const auto& a : dirs) {
      double d[3], x, y;
      sy::DirOf(a[0] * kDeg, a[1] * kDeg, d);
      if (sy::DirPixel(pose, g.W, g.H, d, x, y) && x >= 0 && y >= 0 && x < g.W && y < g.H) all.push_back({x, y});
    }
    const bool present = w.any && !w.overflow;
    for (const Pt& p : all)
      if (present && p.x >= w.x && p.y >= w.y && p.x < w.x + w.w && p.y < w.y + w.h) in.push_back(p);
    Shot s;
    sy::NoteObs(s.m, L);
    s.m.win = present, s.m.scan = scan, s.m.angOk = true, s.m.pose = pose, s.m.yaw = sy::ViewYaw(q);
    memcpy(s.m.q, q, sizeof(q));
    s.m.W = g.W, s.m.H = g.H, s.m.frame = frame;
    float rot[12];
    sy::RotRows(q, rot, s.m.yaw);
    auto stats = [&](const std::vector<Pt>& pts, int box, int ang) {
      for (const Pt& p : pts) {
        const Box px{true, int(p.x) / 8 * 8, int(p.y) / 8 * 8, int(p.x) / 8 * 8 + 8, int(p.y) / 8 * 8 + 8};
        EncodeBox(s.w + box, px);
        EncodeRows(s.w + ang, rot, g.tan, g.W, g.H, px);
      }
    };
    stats(in, sy::kStBox1, sy::kStAng1);
    if (scan) stats(all, sy::kStScan1, sy::kStScanAng1);
    ring.push_back(s);
    if (ring.size() > 2) {
      sy::LearnCount n;
      sy::LearnStats(L, ring.front().m, ring.front().w, n);
      ring.pop_front();
    }
    return !all.empty() && present && in.size() == all.size();
  }
};

inline void Behind() {
  for (const double at : {0.0, 90.0, 165.0, 175.0, 180.0, -170.0}) {
    Sim s;
    int first = -1, bad = 0;
    for (int i = 0; i < 900; ++i) {
      const double head = at + (i < 300 ? 0 : 14 * std::sin(i * 0.02));  // looking about: the HUD leaves the view in part
      const bool ok = s.Frame(head, at);
      if (ok && first < 0) first = i;
      if (first >= 0) bad += !ok;
    }
    const double wide = (s.L.col.az1 - s.L.col.az0) / kDeg;
    char what[200];
    sprintf_s(what, "sharp HUD, cockpit at %.0f deg of the headset's forward: learnt (frame %d), %.1f deg wide, never cut (%d frames)", at, first, wide, bad);
    Check(first >= 0 && first < 60 && wide > 17 && wide < 20 && bad == 0, what);
  }
}

// Centred anew in DCS with the head turned: the HUD jumps to where the head looks.
inline void Recentred() {
  for (const double by : {30.0, 60.0, 90.0, -120.0, 180.0}) {
    Sim s;
    for (int i = 0; i < 600; ++i) s.Frame(0, 0);
    for (int i = 0; i < 90; ++i) s.Frame(by, 0);  // looking there, the HUD still at its old place
    int first = -1, bad = 0;
    for (int i = 0; i < 900; ++i) {
      const bool ok = s.Frame(by + (i < 200 ? 0 : 14 * std::sin(i * 0.02)), by);
      if (ok && first < 0) first = i;
      if (first >= 0) bad += !ok;
    }
    const double wide = (s.L.col.az1 - s.L.col.az0) / kDeg;
    char what[200];
    sprintf_s(what, "sharp HUD, DCS centred %.0f deg to the side: whole again (frame %d), %.1f deg wide, never cut after (%d frames)", by, first, wide, bad);
    Check(first >= 0 && first < 120 && wide > 17 && wide < 20 && bad == 0, what);
  }
  // Three stray observations beside the HUD (something else for a moment) do not move the field.
  Sim s;
  for (int i = 0; i < 600; ++i) s.Frame(0, 0);
  sy::StatMeta m;
  m.angOk = true, m.obsWinL = m.obsViewL = m.obsWinR = m.obsViewR = 15, m.frame = s.frame;
  uint32_t w[sy::kStatU] = {};
  const double at[4] = {40 * kDeg, 0, 45 * kDeg, 5 * kDeg};
  for (int i = 0; i < 2; ++i) w[sy::kStScanAng1 + i] = 0xffffffffu - sy::EncAng(at[i]), w[sy::kStScanAng1 + i + 2] = sy::EncAng(at[i + 2]);
  const Cone was = s.L.col;
  for (int i = 0; i < sy::kMoved - 1; ++i) {
    sy::LearnCount n;
    sy::LearnStats(s.L, m, w, n);
  }
  Check(was.ok && sy::SameCone(was, s.L.col), "sharp HUD: a few stray observations elsewhere leave the learnt field alone");
}

// A second collimated display (C-130J: the copilot's HUD; M-2000C: the VTB), looked at to and fro: once both are
// known, the window is there at once on either.
inline void ToAndFro() {
  struct Case {
    const char* name;
    uint32_t px;
    double fov, az, el;
  };
  for (const Case& k : {Case{"60 deg beside, 1000 px", 1000, 36, 60, 0}, Case{"28 deg below, 1200 px", 1200, 30, 0, -28}, Case{"60 deg beside, 2000 px", 2000, 48, 60, 0}}) {
    Sim s;
    const float t = static_cast<float>(std::tan(k.fov / 2 * kDeg));
    s.g = {k.px, k.px, {-t, t, t, -t}};
    const std::array<double, 2> other{k.az, k.el};
    const double mid = -13.8;  // the HUD's middle
    s.pitch = mid, s.horizon = false;
    for (int i = 0; i < 600; ++i) s.Frame(0, 0, &other);
    int worst = 0;
    for (int turn = 0; turn < 6; ++turn) {
      s.pitch = mid + k.el;
      int bad = 0;
      for (int i = 0; i < 90 + 45 * (turn & 1); ++i) bad += !s.Frame(k.az, 0, &other) && turn;  // (the first time it is learnt)
      s.pitch = mid;
      for (int i = 0; i < 90 + 45 * (turn & 1); ++i) bad += !s.Frame(0, 0, &other);
      printf("     there and back, a display %s: missing %d frames\n", k.name, bad);
      worst = std::max(worst, bad);
    }
    char what[200];
    sprintf_s(what, "sharp HUD, a second display %s, looked at to and fro: whole at once on both (%d frames missing)", k.name, worst);
    Check(worst == 0, what);
    // DCS centred anew in the same view (one HUD): whole again, looking about.
    Sim r;
    r.g = s.g, r.pitch = mid, r.horizon = false;
    for (int i = 0; i < 600; ++i) r.Frame(0, 0);
    for (int i = 0; i < 90; ++i) r.Frame(30, 0);
    int first = -1, bad = 0;
    for (int i = 0; i < 900; ++i) {
      const bool ok = r.Frame(30 + (i < 200 ? 0 : 5 * std::sin(i * 0.02)), 30);
      if (ok && first < 0) first = i;
      if (first >= 0) bad += !ok;
    }
    // A look at the old place, empty now: the HUD is whole again at once.
    for (int i = 0; i < 90; ++i) r.Frame(-15, 30);
    for (int i = 0; i < 60; ++i) bad += !r.Frame(30, 30);
    sprintf_s(what, "sharp HUD, DCS centred 30 deg to the side in a view of %u px: whole again (frame %d), never cut after (%d frames)", k.px, first, bad);
    Check(first >= 0 && first < 120 && bad == 0, what);
  }
}

inline void Run() {
  printf("-- Sharp HUD: where the HUD is --\n");
  Behind();
  Recentred();
  ToAndFro();
}

}  // namespace hudplace
