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
  sy::Field L;
  uint64_t frame = 0;
  struct Shot { sy::StatMeta m; uint32_t w[sy::kStatU] = {}; };
  std::deque<Shot> ring;
  // A frame with the head at headAz and the HUD's middle at hudAz (degrees). True: the window holds all of the HUD in view.
  bool Frame(double headAz, double hudAz) {
    ++frame;
    const ViewGeo& g = kGeo[v];
    float q[4];
    r95test::QuatYawPitch(-headAz, -3, 0, q);  // (its yaw turns to the left)
    const Pose pose = PoseQ(q, g.tan);
    const bool scan = sy::ScanDue(L, frame, v, L.col.ok);
    if (scan) L.scanReq = false, L.lastScan = frame;
    const sy::WinOut w = sy::DecideWindow(L, pose, g.W, g.H, 1024, frame);
    std::vector<std::array<double, 2>> dirs;
    HudDirs(0, dirs);
    for (auto& d : dirs) d[0] += hudAz;
    std::vector<Pt> all, in;
    ViewPoints(dirs, q, v, all);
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

inline void Run() {
  printf("-- Sharp HUD: where the HUD is --\n");
  Behind();
  Recentred();
}

}  // namespace hudplace
