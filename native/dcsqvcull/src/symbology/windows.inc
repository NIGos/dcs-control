// Maths, tested offline: directions, the learned field, a view's window, its statistics
// Part of symbology.h, included there in its place (inside its namespace); not a header of its own.

// A box in view pixels, exclusive ends.
struct Box {
  bool ok = false;
  int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};
inline Box Union(const Box& a, const Box& b) {
  if (!a.ok) return b;
  if (!b.ok) return a;
  return {true, std::min(a.x0, b.x0), std::min(a.y0, b.y0), std::max(a.x1, b.x1), std::max(a.y1, b.y1)};
}
inline Box Clip(const Box& a, int w, int h) {
  if (!a.ok) return a;
  Box c{true, std::max(a.x0, 0), std::max(a.y0, 0), std::min(a.x1, w), std::min(a.y1, h)};
  if (c.x1 <= c.x0 || c.y1 <= c.y0) return Box{};
  return c;
}
// The statistics' encoding: words[0] = max(~x0), [1] = max(~y0), [2] = max(x1), [3] = max(y1); 0 = empty.
inline Box DecodeBox(const uint32_t* w) {
  if (!w[2] || !w[3]) return Box{};
  return {true, static_cast<int>(0xffffffffu - w[0]), static_cast<int>(0xffffffffu - w[1]), static_cast<int>(w[2]),
          static_cast<int>(w[3])};
}
// R97: an angle (radians, |a| < 4) as the statistics store it: (a + 4) * 2^29 (never 0), the minimum as ~x.
constexpr double kAngScale = 536870912.0;
inline uint32_t EncAng(double a) { return static_cast<uint32_t>((a + 4.0) * kAngScale); }
inline double DecAng(uint32_t u) { return u / kAngScale - 4.0; }
// A tracking-space azimuth / elevation box (radians, as AzEl): words max(~az0), max(~el0), max(az1), max(el1).
struct AngBox {
  bool ok = false;
  double az0 = 0, el0 = 0, az1 = 0, el1 = 0;
};
inline AngBox DecodeAng(const uint32_t* w) {
  if (!w[2] || !w[3]) return AngBox{};
  AngBox b;
  b.az0 = DecAng(0xffffffffu - w[0]), b.el0 = DecAng(0xffffffffu - w[1]), b.az1 = DecAng(w[2]), b.el1 = DecAng(w[3]);
  b.ok = b.az1 >= b.az0 && b.el1 >= b.el0 && b.az0 > -3.2 && b.az1 < 3.2 && b.el0 > -1.6 && b.el1 < 1.6;
  return b;
}

// A view's pose: XR orientation (x, y, z, w: view -> tracking space) and its FOV tangents (left, right, up, down).
struct Pose {
  bool ok = false;
  float q[4] = {0, 0, 0, 1};
  float tan[4] = {};
};
inline Pose PoseOf(const float q[4], const float fovAngles[4]) {
  Pose p;
  memcpy(p.q, q, sizeof(p.q));
  for (int k = 0; k < 4; ++k) p.tan[k] = static_cast<float>(std::tan(static_cast<double>(fovAngles[k])));
  p.ok = p.tan[1] > p.tan[0] && p.tan[2] > p.tan[3] && std::isfinite(p.tan[0]) && std::isfinite(p.tan[1]) &&
         std::isfinite(p.tan[2]) && std::isfinite(p.tan[3]);
  const double n = std::sqrt(double(q[0]) * q[0] + double(q[1]) * q[1] + double(q[2]) * q[2] + double(q[3]) * q[3]);
  if (!(n > 0.5 && n < 1.5)) p.ok = false;
  return p;
}
// v rotated by q (inverse: by its conjugate).
inline void QRot(const float qf[4], const double v[3], double o[3], bool inverse) {
  double q[4] = {qf[0], qf[1], qf[2], qf[3]};
  const double n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
  for (double& c : q) c /= n > 0 ? n : 1;
  if (inverse) q[0] = -q[0], q[1] = -q[1], q[2] = -q[2];
  const double t[3] = {2 * (q[1] * v[2] - q[2] * v[1]), 2 * (q[2] * v[0] - q[0] * v[2]), 2 * (q[0] * v[1] - q[1] * v[0])};
  o[0] = v[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]);
  o[1] = v[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]);
  o[2] = v[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0]);
}
// The tracking-space direction of view pixel (px, py) (pixel units: 0..outW, 0..outH; v down).
inline bool PixelDir(const Pose& p, double outW, double outH, double px, double py, double d[3]) {
  if (!p.ok || !(outW > 0) || !(outH > 0)) return false;
  const double tx = p.tan[0] + px / outW * (double(p.tan[1]) - p.tan[0]);
  const double ty = p.tan[2] - py / outH * (double(p.tan[2]) - p.tan[3]);
  const double n = std::sqrt(tx * tx + ty * ty + 1);
  const double c[3] = {tx / n, ty / n, -1 / n};
  QRot(p.q, c, d, false);
  return true;
}
// The view pixel of a tracking-space direction; false behind the view plane.
inline bool DirPixel(const Pose& p, double outW, double outH, const double d[3], double& px, double& py) {
  if (!p.ok) return false;
  double c[3];
  QRot(p.q, d, c, true);
  if (!(c[2] < -1e-4)) return false;
  const double tx = c[0] / -c[2], ty = c[1] / -c[2];
  px = (tx - p.tan[0]) / (double(p.tan[1]) - p.tan[0]) * outW;
  py = (p.tan[2] - ty) / (double(p.tan[2]) - p.tan[3]) * outH;
  return std::isfinite(px) && std::isfinite(py);
}
inline void AzEl(const double d[3], double& az, double& el) {
  az = std::atan2(d[0], -d[2]);
  el = std::atan2(d[1], std::sqrt(d[0] * d[0] + d[2] * d[2]));
}
inline void DirOf(double az, double el, double d[3]) {
  d[0] = std::cos(el) * std::sin(az);
  d[1] = std::sin(el);
  d[2] = -std::cos(el) * std::cos(az);
}

// The collimated symbology's field: an azimuth / elevation rectangle in the tracking space (radians), the union of
// the observed boxes (each converted with its own frame's pose).
struct Cone {
  bool ok = false;
  double az0 = 0, az1 = 0, el0 = 0, el1 = 0;
  uint64_t seen = 0;
};
constexpr int kEdgeSamples = 6;  // points per box edge (the gnomonic edges are curves in azimuth / elevation)
// Azimuths are kept without a seam: a field straight behind the tracking space's forward (a headset centred the other
// way round) is 170..190 deg, not -170..170. Az brought within half a turn of `about`; a box as a whole, by its middle.
constexpr double kTurn = 6.283185307179586;
constexpr double kWidest = 5.94;  // rad: a wider "field" is a seam or a pole, not one
inline double NearAz(double az, double about) { return az - kTurn * std::round((az - about) / kTurn); }
inline void NearBox(AngBox& b, double about) {
  const double mid = (b.az0 + b.az1) / 2, by = NearAz(mid, about) - mid;
  b.az0 += by, b.az1 += by;
}
// Adds box b (view pixels) seen with pose p; false when it cannot be converted (behind).
inline bool LearnCone(Cone& c, const Pose& p, double outW, double outH, const Box& b) {
  if (!b.ok || !p.ok) return false;
  double a0 = 1e9, a1 = -1e9, e0 = 1e9, e1 = -1e9, first = 0;
  for (int side = 0; side < 4; ++side)
    for (int i = 0; i <= kEdgeSamples; ++i) {
      const double t = double(i) / kEdgeSamples;
      const double x = side == 0 ? b.x0 + t * (b.x1 - b.x0) : side == 1 ? b.x1 : side == 2 ? b.x1 - t * (b.x1 - b.x0) : b.x0;
      const double y = side == 0 ? b.y0 : side == 1 ? b.y0 + t * (b.y1 - b.y0) : side == 2 ? b.y1 : b.y1 - t * (b.y1 - b.y0);
      double d[3], az, el;
      if (!PixelDir(p, outW, outH, x, y, d)) return false;
      AzEl(d, az, el);
      if (!side && !i) first = c.ok ? NearAz(az, (c.az0 + c.az1) / 2) : az;
      az = NearAz(az, first);
      a0 = std::min(a0, az), a1 = std::max(a1, az), e0 = std::min(e0, el), e1 = std::max(e1, el);
    }
  if (a1 - a0 > kWidest) return false;
  if (!c.ok) {
    c.ok = true;
    c.az0 = a0, c.az1 = a1, c.el0 = e0, c.el1 = e1;
  } else {
    c.az0 = std::min(c.az0, a0), c.az1 = std::max(c.az1, a1), c.el0 = std::min(c.el0, e0), c.el1 = std::max(c.el1, e1);
  }
  return true;
}
// R97: adds a tracking-space azimuth / elevation box (the GPU's statistics of the type 1 texels: each 8 x 8 group's
// changed-texel box, its corners as directions through the frame's view rotation). The pixel box of R95 (LearnCone)
// loses the field's shape: near a wide view's edge the projected HUD is a curved quadrilateral, its pixel box converted
// back covers ~50 % more elevation, and the union grew with every head turn (R96 §2.3: periphery windows 154 -> 217
// after the yaw). The groups' angles are exact to a group's curvature (< 0.1 px), at any head orientation.
inline bool LearnConeAng(Cone& c, const AngBox& b) {
  if (!b.ok || std::fabs(b.az0) > 2.97 || std::fabs(b.az1) > 2.97) return false;  // the HUD is ahead (as LearnCone)
  if (!c.ok) {
    c.ok = true;
    c.az0 = b.az0, c.az1 = b.az1, c.el0 = b.el0, c.el1 = b.el1;
  } else {
    c.az0 = std::min(c.az0, b.az0), c.az1 = std::max(c.az1, b.az1), c.el0 = std::min(c.el0, b.el0), c.el1 = std::max(c.el1, b.el1);
  }
  return true;
}
// R101: a box in view pixels seen with pose p, as a tracking-space angle box (R95's pixel-box path, LearnCone's
// conversion); not ok when it cannot be converted.
inline AngBox BoxAng(const Pose& p, double outW, double outH, const Box& b) {
  AngBox o;
  Cone c;
  if (!LearnCone(c, p, outW, outH, b)) return o;
  o.ok = true, o.az0 = c.az0, o.az1 = c.az1, o.el0 = c.el0, o.el1 = c.el1;
  return o;
}
// R101: an aging field. Side s (0 az0, 1 az1, 2 el0, 3 el1) keeps one value per bucket in a ring; bit s of `obs` says
// the observing frame could see side s (see kColBucket). An observation in a later bucket that can see the side starts
// the next slot (the oldest is dropped); any other one is merged into the current slot (min / max). So a side shrinks
// only after n buckets of frames that saw it, and grows at once.
constexpr int kAgeMax = kColBuckets > kRecBuckets ? kColBuckets : kRecBuckets;
struct AgedCone {
  double v[4][kAgeMax] = {};
  uint64_t k[4][kAgeMax] = {};  // the bucket key (frame / bucket + 1) of each slot, 0 empty
  int head[4] = {};
};
inline bool AgeObserve(AgedCone& a, const AngBox& b, uint64_t frame, uint64_t bucket, int n, uint32_t obs) {
  if (!b.ok || b.az1 - b.az0 > kWidest) return false;
  const uint64_t key = frame / bucket + 1;
  const double val[4] = {b.az0, b.az1, b.el0, b.el1};
  for (int s = 0; s < 4; ++s) {
    int& h = a.head[s];
    if (!a.k[s][h] || (((obs >> s) & 1u) && key > a.k[s][h])) {
      if (a.k[s][h]) h = (h + 1) % n;
      a.k[s][h] = key, a.v[s][h] = val[s];
    } else {
      a.v[s][h] = (s & 1) ? std::max(a.v[s][h], val[s]) : std::min(a.v[s][h], val[s]);
    }
  }
  return true;
}
inline Cone AgedField(const AgedCone& a, int n) {
  Cone c;
  double e[4] = {1e9, -1e9, 1e9, -1e9};
  bool any[4] = {};
  for (int s = 0; s < 4; ++s)
    for (int i = 0; i < n; ++i)
      if (a.k[s][i]) any[s] = true, e[s] = (s & 1) ? std::max(e[s], a.v[s][i]) : std::min(e[s], a.v[s][i]);
  if (!any[0] || !any[1] || !any[2] || !any[3] || e[1] < e[0] || e[3] < e[2]) return c;
  c.ok = true, c.az0 = e[0], c.az1 = e[1], c.el0 = e[2], c.el1 = e[3];
  return c;
}
// The tracking-space azimuth / elevation of a view pixel position (the GPU's formula, in double).
inline bool PixelTrackAng(const Pose& p, double outW, double outH, double px, double py, double& az, double& el) {
  double d[3];
  if (!PixelDir(p, outW, outH, px, py, d)) return false;
  AzEl(d, az, el);
  return true;
}
// The azimuth of the view's own forward direction.
inline double ViewYaw(const float qf[4]) {
  const double fwd[3] = {0, 0, -1};
  double d[3], az, el;
  QRot(qf, fwd, d, false);
  AzEl(d, az, el);
  return az;
}
// The view's rotation (view -> tracking) as three rows, for the GPU; its azimuths then count from `yaw` (ViewYaw: the
// seam behind the head, never in a view), which LearnStats adds again.
inline void RotRows(const float qf[4], float r[12], double yaw = 0) {
  for (int k = 0; k < 3; ++k) {
    const double e[3] = {k == 0 ? 1.0 : 0.0, k == 1 ? 1.0 : 0.0, k == 2 ? 1.0 : 0.0};
    double c[3];
    QRot(qf, e, c, false);  // column k
    const double x = c[0] * std::cos(yaw) + c[2] * std::sin(yaw), z = c[2] * std::cos(yaw) - c[0] * std::sin(yaw);
    c[0] = x, c[2] = z;
    for (int i = 0; i < 3; ++i) r[i * 4 + k] = static_cast<float>(c[i]);
  }
  r[3] = r[7] = r[11] = 0;
}
// The rectangle's pixel box in a view with pose p, clipped to the view, or not ok: no part of it inside the view.
// R97: the rectangle's outline (as directions in the view's space) is clipped against the view frustum (the near plane
// and the four FOV planes) before it is projected, so the box is that of the visible part. R95 took the box of the
// whole outline and clipped the box: a HUD leaving the view through its side kept the vertical extent of its far
// (stretched) part (R96: periphery windows 211 -> 347 px tall at the edge), and a HUD partly behind the view plane
// gave the whole view, an overflow while nothing of it was visible (R96: 3 runs of 12-28 frames per turn and view).
constexpr int kOutline = 4 * (kEdgeSamples + 1);
// The rectangle's outline as tracking-space directions (R97: cached per cone by DecideWindow: the trigonometry once).
inline void ConeOutline(const Cone& c, double d[kOutline][3]) {
  int n = 0;
  for (int side = 0; side < 4; ++side)
    for (int i = 0; i <= kEdgeSamples; ++i) {
      const double t = double(i) / kEdgeSamples;
      const double az = side == 0 ? c.az0 + t * (c.az1 - c.az0) : side == 1 ? c.az1 : side == 2 ? c.az1 - t * (c.az1 - c.az0) : c.az0;
      const double el = side == 0 ? c.el0 : side == 1 ? c.el0 + t * (c.el1 - c.el0) : side == 2 ? c.el1 : c.el1 - t * (c.el1 - c.el0);
      DirOf(az, el, d[n++]);
    }
}
// R101: the view-pixel extent of each side's visible outline samples (in front, inside the view): side s as AgedCone's
// (0 az0, 1 az1, 2 el0, 3 el1); any[s] false: none of its samples visible.
struct SideVis {
  bool any[4] = {};
  double x0[4] = {}, y0[4] = {}, x1[4] = {}, y1[4] = {};
};
// The sides the rectangle (view pixels) shows: bit s set when side s has a visible sample and all of them are inside it.
inline uint32_t SideMask(const SideVis& v, double rx0, double ry0, double rx1, double ry1) {
  uint32_t m = 0;
  for (int s = 0; s < 4; ++s)
    if (v.any[s] && v.x0[s] >= rx0 - 1 && v.y0[s] >= ry0 - 1 && v.x1[s] <= rx1 + 1 && v.y1[s] <= ry1 + 1) m |= 1u << s;
  return m;
}
// The outline's pixel box in a view with pose p, clipped to the view (see ProjectCone); R101: vis (optional) gets the
// sides' visible extents (ConeOutline's sides 0..3 are el0, az1, el1, az0).
inline Box ProjectDirs(const double dirs[kOutline][3], const Pose& p, uint32_t outW, uint32_t outH,
                       SideVis* vis = nullptr) {
  if (vis) *vis = SideVis{};
  if (!p.ok || !outW || !outH) return Box{};
  constexpr int kCap = kOutline + 8;  // each plane adds at most one vertex to a convex polygon (+ slack)
  double a[kCap][3], b[kCap][3];
  int n = 0;
  for (int i = 0; i < kOutline; ++i) QRot(p.q, dirs[i], a[n++], true);
  if (vis) {
    static constexpr int kSideOf[4] = {2, 1, 3, 0};
    const double sx = outW / (double(p.tan[1]) - p.tan[0]), sy = outH / (double(p.tan[2]) - p.tan[3]);
    for (int i = 0; i < kOutline; ++i) {
      const double z = -a[i][2];
      if (!(z > 1e-4)) continue;
      const double px = (a[i][0] / z - p.tan[0]) * sx, py = (p.tan[2] - a[i][1] / z) * sy;
      if (!(px >= -0.5 && py >= -0.5 && px <= outW + 0.5 && py <= outH + 0.5)) continue;
      const int s = kSideOf[i / (kEdgeSamples + 1)];
      if (!vis->any[s]) {
        vis->any[s] = true, vis->x0[s] = vis->x1[s] = px, vis->y0[s] = vis->y1[s] = py;
      } else {
        vis->x0[s] = std::min(vis->x0[s], px), vis->x1[s] = std::max(vis->x1[s], px);
        vis->y0[s] = std::min(vis->y0[s], py), vis->y1[s] = std::max(vis->y1[s], py);
      }
    }
  }
  // Planes n . v >= k: near (-z >= 1e-4), left (x >= tanL * -z), right, up (y <= tanU * -z), down.
  const double L = p.tan[0], R = p.tan[1], U = p.tan[2], D = p.tan[3];
  const double pl[5][4] = {{0, 0, -1, 1e-4}, {1, 0, L, 0}, {-1, 0, -R, 0}, {0, -1, -U, 0}, {0, 1, D, 0}};
  double (*src)[3] = a;
  double (*dst)[3] = b;
  for (const auto& P : pl) {
    int m = 0;
    for (int i = 0; i < n && m < kCap - 1; ++i) {
      const double* s = src[i];
      const double* e = src[(i + 1) % n];
      const double ds = P[0] * s[0] + P[1] * s[1] + P[2] * s[2] - P[3];
      const double de = P[0] * e[0] + P[1] * e[1] + P[2] * e[2] - P[3];
      if (ds >= 0) memcpy(dst[m++], s, sizeof(double) * 3);
      if ((ds >= 0) != (de >= 0) && m < kCap) {
        const double t = ds / (ds - de);
        for (int k = 0; k < 3; ++k) dst[m][k] = s[k] + t * (e[k] - s[k]);
        ++m;
      }
    }
    n = m;
    std::swap(src, dst);
    if (!n) return Box{};
  }
  double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
  const double sx = outW / (R - L), sy = outH / (U - D);
  for (int i = 0; i < n; ++i) {
    const double z = -src[i][2];
    if (!(z > 0)) continue;
    const double px = (src[i][0] / z - L) * sx, py = (U - src[i][1] / z) * sy;
    x0 = std::min(x0, px), y0 = std::min(y0, py), x1 = std::max(x1, px), y1 = std::max(y1, py);
  }
  if (!(x1 >= x0) || !(y1 >= y0)) return Box{};
  const Box o{true, static_cast<int>(std::floor(std::max(x0, -1e7))), static_cast<int>(std::floor(std::max(y0, -1e7))),
              static_cast<int>(std::ceil(std::min(x1, 1e7))), static_cast<int>(std::ceil(std::min(y1, 1e7)))};
  return Clip(o, static_cast<int>(outW), static_cast<int>(outH));
}
inline Box ProjectCone(const Cone& c, const Pose& p, uint32_t outW, uint32_t outH) {
  if (!c.ok || !p.ok || !outW || !outH) return Box{};
  double d[kOutline][3];
  ConeOutline(c, d);
  return ProjectDirs(d, p, outW, outH);
}

// The frame's window: the union of the collimated box and the helmet extent (each clipped to the view), a margin of
// 10 % + 4 px (+ extra) around it, clipped to the view; larger than the capacity -> overflow.
struct WinOut {
  bool any = false, overflow = false;
  uint32_t x = 0, y = 0, w = 0, h = 0;
};
inline WinOut ChooseWindow(const Box& col, const Box& hel, uint32_t outW, uint32_t outH, uint32_t capW, uint32_t capH,
                           int extra) {
  WinOut o;
  const int W = static_cast<int>(outW), H = static_cast<int>(outH);
  const Box u = Union(Clip(col, W, H), Clip(hel, W, H));
  if (!u.ok) return o;
  const int mx = static_cast<int>(std::ceil(0.05 * (u.x1 - u.x0))) + 4 + extra;
  const int my = static_cast<int>(std::ceil(0.05 * (u.y1 - u.y0))) + 4 + extra;
  const Box g = Clip(Box{true, u.x0 - mx, u.y0 - my, u.x1 + mx, u.y1 + my}, W, H);
  if (!g.ok) return o;
  o.any = true;
  o.x = static_cast<uint32_t>(g.x0), o.y = static_cast<uint32_t>(g.y0);
  o.w = static_cast<uint32_t>(g.x1 - g.x0), o.h = static_cast<uint32_t>(g.y1 - g.y0);
  if (o.w > capW || o.h > capH) o.overflow = true;
  return o;
}

// GitHub #64: the helmet's symbology alone wider or taller than the capacity (the AH-64D's IHADSS in a high-density
// focus view: 1965 overflows in 1994 commits live, so that view had no E and its symbols were moved by frame
// generation as before). Instead of an overflow (present 0) the window is cut to the capacity on that axis, around the
// view's centre (the head's boresight in a periphery view, the gaze in a focus view: where the pilot looks; the head with the larger window), moved
// inside the helmet's extent (with ChooseWindow's margin) and the view. The symbols inside it are head-locked in the
// generated frames; the rest stays in the image (the contract's "a symbol pixel outside the window is not in E":
// today's behaviour there, never worse). An axis that fits keeps ChooseWindow's window. Not any: no helmet in view.
// R2 #3: (cx, cy) the centre in view pixels: the head's direction in the view (HeadPixel), so an asymmetric (canted)
// periphery, a fixed focus moved by its offsets (#58) or a focus clamped at the periphery's edge still centre the
// window on the helmet's boresight; < 0: the view's pixel centre.
inline WinOut HelmetClipWindow(const Box& hel, uint32_t outW, uint32_t outH, uint32_t cap, int extra, int cx = -1,
                               int cy = -1) {
  WinOut o;
  const Box u = Clip(hel, static_cast<int>(outW), static_cast<int>(outH));
  if (!u.ok || !cap) return o;
  auto axis = [&](int a0, int a1, int lim, int c, int& g0, int& g1) {
    const int m = static_cast<int>(std::ceil(0.05 * (a1 - a0))) + 4 + extra;
    g0 = std::max(a0 - m, 0), g1 = std::min(a1 + m, lim);
    const int C = static_cast<int>(std::min<uint32_t>(cap, static_cast<uint32_t>(lim)));
    if (g1 - g0 <= C) return;
    const int lo = std::clamp((c < 0 ? lim / 2 : std::min(c, lim)) - C / 2, g0, g1 - C);
    g0 = lo, g1 = lo + C;
  };
  int x0, x1, y0, y1;
  axis(u.x0, u.x1, static_cast<int>(outW), cx, x0, x1);
  axis(u.y0, u.y1, static_cast<int>(outH), cy, y0, y1);
  if (x1 <= x0 || y1 <= y0) return o;
  o.any = true;
  o.x = static_cast<uint32_t>(x0), o.y = static_cast<uint32_t>(y0);
  o.w = static_cast<uint32_t>(x1 - x0), o.h = static_cast<uint32_t>(y1 - y0);
  return o;
}

// The window grown evenly to `side` px on each axis, moved to stay inside the view: the larger cut window (kWideCut) is
// always used whole, so that a glance quicker than the learning finds the symbols inside.
inline WinOut SpreadWindow(WinOut w, uint32_t outW, uint32_t outH, uint32_t side) {
  if (!w.any || w.overflow) return w;
  auto axis = [side](uint32_t& at, uint32_t& len, uint32_t lim) {
    const uint32_t full = std::min(side, lim);
    if (len >= full) return;
    const uint32_t low = (full - len) / 2;
    at = std::min(at > low ? at - low : 0u, lim - full);
    len = full;
  };
  axis(w.x, w.w, outW);
  axis(w.y, w.h, outH);
  return w;
}

// R2 #3: the head's forward direction in the tracking space from the two eyes' (periphery) poses: the mean of their
// forward axes (a canted headset's eyes look outward by the cant; the head between them). False: no usable pose.
inline bool HeadDir(const Pose& a, const Pose& b, double d[3]) {
  if (!a.ok || !b.ok) return false;
  const double f[3] = {0, 0, -1};
  double fa[3], fb[3];
  QRot(a.q, f, fa, false);
  QRot(b.q, f, fb, false);
  for (int k = 0; k < 3; ++k) d[k] = fa[k] + fb[k];
  const double n = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  if (!(n > 1e-6)) return false;
  for (int k = 0; k < 3; ++k) d[k] /= n;
  return true;
}
// The head direction's pixel in a view (clamped to the view), else the view's own axis (tangent 0), else -1 (the
// view's pixel centre). onAxis (optional): set when the axis was used (no head direction, or it is outside the view).
inline void HeadPixel(const Pose& p, uint32_t W, uint32_t H, const double* head, int& cx, int& cy,
                      bool* onAxis = nullptr) {
  cx = cy = -1;
  if (onAxis) *onAxis = false;
  if (!p.ok || !W || !H) return;
  double px = 0, py = 0;
  const double axis[3] = {0, 0, -1};
  double ax[3];
  QRot(p.q, axis, ax, false);  // (the view's axis: tangent 0)
  if (!(head && DirPixel(p, W, H, head, px, py))) {
    if (!DirPixel(p, W, H, ax, px, py)) return;
    if (onAxis) *onAxis = true;
  }
  cx = static_cast<int>(std::lround(std::clamp(px, 0.0, double(W))));
  cy = static_cast<int>(std::lround(std::clamp(py, 0.0, double(H))));
}
// REVIEW_R3 #1: the gaze's tracking-space direction from its tangents in view p's own frame (GazeOut gazeTan: x right,
// y up). A focus view (2 / 3) with eye tracking is centred on the gaze, not on the head: the cut window centred on the
// head moved toward the boresight and left the point looked at at its edge or outside it. False: no usable pose or gaze.
inline bool GazeDir(const Pose& p, float gx, float gy, double d[3]) {
  if (!p.ok || !std::isfinite(gx) || !std::isfinite(gy) || std::fabs(gx) > 20.0f || std::fabs(gy) > 20.0f) return false;
  const double n = std::sqrt(double(gx) * gx + double(gy) * gy + 1);
  const double c[3] = {gx / n, gy / n, -1 / n};
  QRot(p.q, c, d, false);
  return true;
}
// The cut window's centre direction for view v: in a focus view (2 / 3) the gaze when eye tracking gives one
// (gaze: its tangents in that view, nullptr none), else the head's direction (head, nullptr none: the view's axis).
// wide: the larger cut window (kWideCut), which holds the helmet display's whole field around the head's direction. In a
// head turn the gaze stays on the scene while the symbols go with the head: the window around the gaze cut them off.
// Returns the direction to pass to DecideWindow (out or head), or nullptr.
inline const double* WindowCentreDir(int v, const Pose& p, const float* gaze, const double* head, double out[3],
                                     bool wide = false) {
  if (wide && head) return head;
  if ((v == 2 || v == 3) && gaze && GazeDir(p, gaze[0], gaze[1], out)) return out;
  return head;
}

// Stability (Dev's 0049: a pair of real frames is used only when both carry symbology for the same views): the window's
// size grows at once and shrinks only after kShrinkFrames frames in a row below it (centred on the frame's own window,
// inside the view); an overflow starts at once and ends only after kOverflowExit frames in a row that fit.
constexpr int kShrinkFrames = 30, kOverflowExit = 10;
struct Hold {
  uint32_t w = 0, h = 0;
  int shrinkW = 0, shrinkH = 0;
  bool over = false;
  int fit = 0;
};
inline WinOut Stabilize(Hold& s, const WinOut& c, uint32_t outW, uint32_t outH, uint32_t cap) {
  if (!c.any && !c.overflow) {  // nothing in view (or nothing learnt): the hold goes
    s = Hold{};
    return c;
  }
  if (c.overflow) {
    s.over = true;
    s.fit = 0;
    return c;
  }
  if (s.over) {
    if (++s.fit < kOverflowExit) {
      WinOut o;
      o.overflow = true;
      return o;
    }
    s.over = false;
    s.fit = 0;
  }
  auto dim = [](uint32_t cand, uint32_t& held, int& run) {
    if (cand >= held) {
      held = cand;
      run = 0;
    } else if (++run >= kShrinkFrames) {
      held = cand;
      run = 0;
    }
    return held;
  };
  WinOut o = c;
  o.w = std::max(c.w, std::min(dim(c.w, s.w, s.shrinkW), std::min(cap, outW)));
  o.h = std::max(c.h, std::min(dim(c.h, s.h, s.shrinkH), std::min(cap, outH)));
  const uint32_t gx = (o.w - c.w) / 2, gy = (o.h - c.h) / 2;
  o.x = c.x >= gx ? c.x - gx : 0;
  o.y = c.y >= gy ? c.y - gy : 0;
  if (o.x + o.w > outW) o.x = outW - o.w;
  if (o.y + o.h > outH) o.y = outH - o.h;
  return o;
}
// The coverage alpha's validity for the header (emission_flags::alpha_valid, which Dev's 0049 reads). R97 (R96 §3.2:
// DCS's HDR alpha before the overlay is not 0 by day anywhere under the HUD and on 45-49 % of the F/A-18's at night; the
// added alpha scales with the symbols' brightness, 0.17-0.39 at the night cores, up to 5.7 by day; the R95 vote
// flickered under yaw on views that saw part of the HUD): a vote counts only from a read-back of a complete view set
// (every view of the frame carried a window with >= 16 symbol texels) whose windows did not move since the last
// read-back (no yaw). verdict: 1 such a read-back with every view valid (failing texels <= 1 %, opaque cores >= 1 %);
// -1 such a read-back with a view invalid; 0 anything else (incomplete, moving, no symbols). The bit comes on after
// g_alphaOnRun valid votes in a row (default 256 read-backs, ~6 s of a still head with the HUD in all four views); any
// non-vote restarts that run; an invalid vote clears it and LATCHES it off for the rest of the generation (the set's;
// AlphaReset at a new generation). So it flips at most twice per generation, never on a moving head.
std::atomic<int> g_alphaOnRun{256};  // tests shorten it
struct AlphaHold {
  bool on = false, latched = false;
  int run = 0;
  uint32_t flips = 0;  // statistics: changes of `on`
};
// latch false (GitHub #79): a helmet overlay may be what is invalid; off, but not for good.
inline void AlphaVote(AlphaHold& a, int verdict, bool latch = true) {
  if (verdict < 0) {
    if (a.on) ++a.flips;
    a.on = false;
    a.latched = a.latched || latch;
    a.run = 0;
    return;
  }
  if (verdict == 0 || a.latched || a.on) {
    a.run = 0;
    return;
  }
  if (++a.run >= std::max(1, g_alphaOnRun.load(std::memory_order_relaxed))) {
    a.on = true;
    a.run = 0;
    ++a.flips;
  }
}
inline void AlphaReset(AlphaHold& a) {
  const uint32_t f = a.flips;
  a = AlphaHold{};
  a.flips = f;
}
// The per-view verdict of a read-back's statistics (changed, failing, core texel counts): 1 valid, -1 invalid, 0 too
// few symbol texels to tell.
inline int AlphaViewVerdict(uint32_t changed, uint32_t bad, uint32_t core) {
  if (changed < 16) return 0;
  const bool ok = uint64_t(bad) * 100 <= changed && uint64_t(core) * 100 >= changed && core >= 4;
  return ok ? 1 : -1;
}

// A box as the tangents of its edges in the view it was seen in (x right, y up), and back to pixels of a view with
// another FOV of the same eye. Not ok once a box came without a pose.
struct TanBox {
  bool ok = false, bad = false;
  double x0 = 0, x1 = 0, y0 = 0, y1 = 0;  // left, right, lower, upper
  void Add(const Box& b, const Pose& p, uint32_t W, uint32_t H) {
    if (!p.ok || !W || !H) {
      bad = true;
      return;
    }
    const double sx = (double(p.tan[1]) - p.tan[0]) / W, sy = (double(p.tan[2]) - p.tan[3]) / H;
    const double l = p.tan[0] + b.x0 * sx, r = p.tan[0] + b.x1 * sx, u = p.tan[2] - b.y0 * sy, d = p.tan[2] - b.y1 * sy;
    x0 = ok ? std::min(x0, l) : l, x1 = ok ? std::max(x1, r) : r;
    y0 = ok ? std::min(y0, d) : d, y1 = ok ? std::max(y1, u) : u;
    ok = true;
  }
  Box In(const Pose& p, uint32_t W, uint32_t H) const {
    if (!ok || bad || !p.ok || !W || !H) return Box{};
    const double sx = W / (double(p.tan[1]) - p.tan[0]), sy = H / (double(p.tan[2]) - p.tan[3]);
    auto px = [](double v) { return static_cast<int>(std::lround(std::clamp(v, -1e7, 1e7))); };
    return {true, px((x0 - p.tan[0]) * sx), px((p.tan[2] - y1) * sy), px((x1 - p.tan[0]) * sx), px((p.tan[2] - y0) * sy)};
  }
};
// What a view learnt (kept across frames; pure, offline tested and replayed): the collimated field, the helmet's decaying
// view-pixel extent, the margin's extra, the scans, the window's stability and the HUD-only fallback.
// R101: a cone's projection with the frame's pose, cached (a still head repeats it): the outline (rebuilt when the cone
// changes), the box and the sides' visible extents.
struct ProjCache {
  Cone of;
  double dirs[kOutline][3] = {};
  Pose pose;
  Box box;
  SideVis vis;
  uint32_t W = 0, H = 0;
  bool ok = false;
};
// A learnt field put aside (LearnStats): where a second collimated display is, or the HUD before DCS was centred anew.
struct Place {
  Cone col, rec;
  AgedCone colAge, recAge;
};
struct Field {
  Cone col;              // the collimated field (R101: the long aging field's current extent)
  Cone rec;              // R101: the recent aging field's current extent (the fallback's)
  AgedCone colAge, recAge;
  int moved = 0;         // observations in a row that do not touch the long field (kMoved: the HUD is elsewhere now)
  Place other;           // the field before the last move
  ProjCache pcO;         // its projection
  bool recent = false;   // R101: the window comes from the recent field (the long one overflowed, even the HUD alone)
  int recFit = 0;        // frames in a row the long field's HUD fitted while recent
  // R101: the sides the frame's window / view showed (SideMask), long and recent, for the read-back's aging
  uint8_t obsWinL = 0, obsViewL = 0, obsWinR = 0, obsViewR = 0;
  ProjCache pcR;         // R101: the recent field's projection cache
  // R101: per axis (azimuth, elevation), the long field's side the fallback's spare capacity goes to first: -1 the low
  // side, 1 the high one, 0 both evenly; set when the recent field stops covering one side (the content just left it:
  // in a weave or a turn reversal the other side comes next). cov*: the recent field covered the side last frame.
  int lean[2] = {};
  bool covLo[2] = {}, covHi[2] = {};
  SideVis visL;          // R101: the long field's sides this frame
  Box helB[kHelBuckets];
  uint64_t helK[kHelBuckets] = {};  // the bucket index (frame / kHelBucket) + 1 of each box (0: empty)
  TanBox helT[kHelBuckets];         // the same boxes in the eye's own directions (HelmetPlaced)
  int extra = 0;
  uint64_t lastEdge = 0, lastScan = 0;
  int emptyScans = 0;   // #64 R2 #1: scans in a row that found nothing (ScanRetryEvery)
  bool scanReq = true;
  int alpha = 0;        // 1 the coverage alpha checked valid in the last read-back, -1 invalid, 0 not known yet
  Hold hold;            // the window's stability
  bool hudOnly = false; // R97: the helmet left out (its union with the HUD overflowed)
  int helFit = 0;       // frames in a row the union fitted while hudOnly
  bool helClip = false; // #64: the window is the helmet's alone, cut to the capacity (HelmetClipWindow)
  bool helFirst = false; // #64 R2 #4: HUD + helmet over the capacity: the helmet kept, the HUD left in the image
  int helFirstFit = 0;   // frames in a row the union fitted while helFirst
  // R97 render-thread caches (a still head repeats the frame's inputs): the cone's outline, the last projection, the
  // last angle observation per kind (accumulation / scan).
  Cone dirsOf;
  double dirs[kOutline][3] = {};
  Pose lastPose;
  Box lastCol;
  uint32_t lastW = 0, lastH = 0;
  bool lastOk = false;
  uint32_t lastAng[2][4] = {};
};
inline bool SameCone(const Cone& a, const Cone& b) {
  return a.ok == b.ok && a.az0 == b.az0 && a.az1 == b.az1 && a.el0 == b.el0 && a.el1 == b.el1;
}
inline bool SamePose(const Pose& a, const Pose& b) {
  return a.ok == b.ok && !memcmp(a.q, b.q, sizeof(a.q)) && !memcmp(a.tan, b.tan, sizeof(a.tan));
}
// R97: the helmet's extent: the union of its boxes seen in the last kHelBuckets buckets.
inline Box HelmetExtent(const Field& L, uint64_t frame) {
  const uint64_t cur = frame / kHelBucket + 1;
  Box u;
  for (int i = 0; i < kHelBuckets; ++i)
    if (L.helK[i] && L.helK[i] + kHelBuckets > cur) u = Union(u, L.helB[i]);
  return u;
}
// p, W, H (optional): the pose with its FOV and the size of the view the box was seen in.
inline void NoteHelmet(Field& L, const Box& b, uint64_t frame, const Pose& p = {}, uint32_t W = 0, uint32_t H = 0) {
  if (!b.ok) return;
  const uint64_t k = frame / kHelBucket + 1;
  const int i = static_cast<int>(k % kHelBuckets);
  if (L.helK[i] != k) L.helK[i] = k, L.helB[i] = Box{}, L.helT[i] = TanBox{};
  L.helB[i] = Union(L.helB[i], b);
  L.helT[i].Add(b, p, W, H);
}
// The helmet's extent where the frame's own FOV puts it. The symbols keep their place before the eye while a focus view
// follows the gaze over them, so in view pixels they move with every glance: HelmetExtent joins all those places (too
// large for a window soon) and learns a new one frames later. As directions they are one place. HelmetExtent's box when
// a pose is missing.
inline Box HelmetPlaced(const Field& L, uint64_t frame, const Pose& p, uint32_t W, uint32_t H) {
  const uint64_t cur = frame / kHelBucket + 1;
  Box u;
  for (int i = 0; i < kHelBuckets; ++i) {
    if (!L.helK[i] || L.helK[i] + kHelBuckets <= cur) continue;
    const Box b = L.helT[i].In(p, W, H);
    if (!b.ok) return HelmetExtent(L, frame);
    u = Union(u, b);
  }
  return Clip(u, static_cast<int>(W), static_cast<int>(H));
}
inline void ForgetHelmet(Field& L) {
  for (int i = 0; i < kHelBuckets; ++i) L.helK[i] = 0, L.helB[i] = Box{}, L.helT[i] = TanBox{};
}
// R97: the frame's window of a view from what it learnt: the collimated field projected with the frame's pose (clipped
// to the view), united with the helmet's extent unless the union overflows and the HUD alone fits (then hudOnly: the
// helmet is not accumulated this frame; it comes back after kHelmetBack frames of a fitting union). Overflow (present
// 0) only when even the HUD alone does not fit (or the helmet alone, without a HUD in view). Then the stability.
// R101: the recent fallback's window: the recent field's box with a margin of 10 % + 4 px (without the edge hits' extra:
// it would take the capacity the lean aims) shrunk to fit the capacity (down to kMinMargin px a side), then widened
// toward the long field's box (with its full margin, extra included) as far as the
// capacity allows: first toward the side `lean` names (per pixel axis: -1 low, 1 high), else evenly; clipped to the
// view. Overflow when even kMinMargin does not fit.
inline WinOut FitWindow(const Box& rec, const Box& lng, uint32_t outW, uint32_t outH, uint32_t cap, int extra,
                        int leanX = 0, int leanY = 0) {
  WinOut o;
  const int W = static_cast<int>(outW), H = static_cast<int>(outH), C = static_cast<int>(cap);
  const Box u = Clip(rec, W, H), l = Clip(lng, W, H);
  if (!u.ok) return o;
  auto axis = [&](int a0, int a1, int l0, int l1, bool lok, int lim, int lean, int& g0, int& g1) {
    const int len = a1 - a0;
    int m = static_cast<int>(std::ceil(0.05 * len)) + 4;  // (the edge hits' extra: on the long field's side below)
    if (len + 2 * m > C) m = (C - len) / 2;
    if (m < kMinMargin) return false;
    g0 = a0 - m, g1 = a1 + m;
    if (lok) {
      const int lm = static_cast<int>(std::ceil(0.05 * (l1 - l0))) + 4 + extra;
      const int want0 = std::max(0, g0 - (l0 - lm)), want1 = std::max(0, (l1 + lm) - g1);
      int slack = C - (g1 - g0);
      int e0 = 0, e1 = 0;
      if (lean < 0) {
        e0 = std::min(want0, slack), e1 = std::min(want1, slack - e0);
      } else if (lean > 0) {
        e1 = std::min(want1, slack), e0 = std::min(want0, slack - e1);
      } else {
        e0 = std::min(want0, slack / 2), e1 = std::min(want1, slack / 2);
        slack -= e0 + e1;
        const int f0 = std::min(want0 - e0, slack);
        e0 += f0, slack -= f0;
        e1 += std::min(want1 - e1, slack);
      }
      g0 -= e0, g1 += e1;
    }
    g0 = std::max(g0, 0), g1 = std::min(g1, lim);
    return g1 > g0;
  };
  int x0, x1, y0, y1;
  if (!axis(u.x0, u.x1, l.x0, l.x1, l.ok, W, leanX, x0, x1) || !axis(u.y0, u.y1, l.y0, l.y1, l.ok, H, leanY, y0, y1)) {
    o.overflow = true;
    return o;
  }
  o.any = true;
  o.x = static_cast<uint32_t>(x0), o.y = static_cast<uint32_t>(y0);
  o.w = static_cast<uint32_t>(x1 - x0), o.h = static_cast<uint32_t>(y1 - y0);
  if (o.w > cap || o.h > cap) o.overflow = true;
  return o;
}
// R101: the fallback's lean (Field::lean) from the recent field against the long one (0.5 deg: a side covered).
inline void UpdateLean(Field& L) {
  if (!L.col.ok || !L.rec.ok) return;
  constexpr double kCov = 0.5 * 3.14159265358979 / 180;
  const double g[2][2] = {{L.rec.az0 - L.col.az0, L.col.az1 - L.rec.az1}, {L.rec.el0 - L.col.el0, L.col.el1 - L.rec.el1}};
  for (int a = 0; a < 2; ++a) {
    const bool lo = g[a][0] < kCov, hi = g[a][1] < kCov;
    if (L.covHi[a] && !hi) L.lean[a] = -1;  // the content just left the high side: the low side next
    if (L.covLo[a] && !lo) L.lean[a] = 1;
    L.covLo[a] = lo, L.covHi[a] = hi;
  }
}
// R101: a cone's projection through its cache.
inline Box ProjectCached(ProjCache& c, const Cone& cone, const Pose& pose, uint32_t W, uint32_t H, SideVis& vis) {
  if (!cone.ok || !pose.ok) {
    vis = SideVis{};
    return Box{};
  }
  if (!SameCone(c.of, cone)) {
    ConeOutline(cone, c.dirs);
    c.of = cone;
    c.ok = false;
  }
  if (!(c.ok && c.W == W && c.H == H && SamePose(c.pose, pose))) {
    c.box = ProjectDirs(c.dirs, pose, W, H, &c.vis);
    c.pose = pose, c.W = W, c.H = H, c.ok = true;
  }
  vis = c.vis;
  return c.box;
}
// R101: the scan schedule (PassBegin; the replays use it too): a requested scan (symbols at the window's edge), every
// kScanRetry frames while nothing is learnt, every kScanEvery frames (staggered by view) once learnt, and every
// kScanFallback frames in the recent fallback, in overflow or in a cut helmet window (#64: its extent is learnt from
// the scans, the window does not hold all of it).
inline bool ScanDue(const Field& L, uint64_t frame, int v, bool learnt) {
  return L.scanReq || (!learnt && frame - L.lastScan >= ScanRetryEvery(L.emptyScans)) ||
         (learnt && (frame + static_cast<uint64_t>(v) * 16) % kScanEvery == 0) ||
         (learnt && (L.recent || L.hold.over || L.helClip || L.helFirst) && (frame + static_cast<uint64_t>(v) * 2) % kScanFallback == 0);
}
// head (optional): the cut window's centre direction in the tracking space (WindowCentreDir: the head's forward
// direction, HeadDir (R2 #3), or in a focus view with eye tracking the gaze (the head with the larger window), REVIEW_R3 #1). placed: HelmetPlaced
// instead of HelmetExtent (the larger cut window, kWideCut).
std::atomic<bool> g_helmetFirst{true};  // #64 R2 #4 (tests of R97 / R101's HUD-only logic switch it off)
inline WinOut DecideWindow(Field& L, const Pose& pose, uint32_t W, uint32_t H, uint32_t cap, uint64_t frame,
                           const double* head = nullptr, bool noHelmet = false, bool placed = false) {
  L.obsWinL = L.obsViewL = L.obsWinR = L.obsViewR = 0;
  L.helClip = false;
  Box col;
  if (L.col.ok && pose.ok) {  // (R97's cache; R101: with the sides' visible extents)
    if (!SameCone(L.dirsOf, L.col)) {
      ConeOutline(L.col, L.dirs);
      L.dirsOf = L.col;
      L.lastOk = false;
    }
    if (L.lastOk && L.lastW == W && L.lastH == H && SamePose(L.lastPose, pose)) {
      col = L.lastCol;
    } else {
      col = ProjectDirs(L.dirs, pose, W, H, &L.visL);
      L.lastPose = pose, L.lastCol = col, L.lastW = W, L.lastH = H, L.lastOk = true;
    }
  } else {
    L.visL = SideVis{};
  }
  if (!col.ok && L.other.col.ok && pose.ok) {  // looking at the other place: its window at once, symbols there or not
    SideVis vis;
    col = ProjectCached(L.pcO, L.other.col, pose, W, H, vis);
    if (col.ok) L.visL = vis, L.lastOk = false;
  }
  const Box hel = noHelmet ? Box{} : placed ? HelmetPlaced(L, frame, pose, W, H) : HelmetExtent(L, frame);
  if (!col.ok && !hel.ok) {
    L.hold = Hold{};
    L.hudOnly = false, L.helFit = 0;
    L.recent = false, L.recFit = 0;
    if (pose.ok) L.obsViewL = L.obsViewR = static_cast<uint8_t>(SideMask(L.visL, 0, 0, W, H));
    return WinOut{};
  }
  const WinOut hudL = ChooseWindow(col, Box{}, W, H, cap, cap, L.extra);
  UpdateLean(L);
  // (pixel axes: azimuth grows with x, elevation against y)
  const int leanX = L.lean[0], leanY = -L.lean[1];
  if (L.recent && !hudL.overflow && ++L.recFit >= kRecentBack) {  // R101: the long field fits again: back to it
    L.recent = false, L.recFit = 0;
    L.hudOnly = true, L.helFit = 0;  // (the helmet comes back after kHelmetBack fitting frames, as R97's)
  } else if (L.recent && hudL.overflow) {
    L.recFit = 0;
  }
  // REVIEW_R3 #2: with the helmet kept first (Sharp HUD on never worse than off), the HUD-only states never keep a
  // helmet in view out of the layer. (a) The recent fallback (R101: the helmet left out for the HUD's sake) ends at once
  // with a helmet in view; the HUD-only state it leaves becomes helmet-first below (the helmet kept, the HUD in the image
  // until the union fits for kHelmetBack frames). (b) Without a HUD in view nothing is kept in the helmet's place: the
  // HUD-only state ends at once, so a helmet that fits gets its window this frame (before: up to kRecentBack frames in
  // the fallback, then kHelmetBack frames without a window). With g_helmetFirst off (R97 / R101's replays) as before.
  if (hel.ok && g_helmetFirst.load(std::memory_order_relaxed)) {
    if (L.recent) L.recent = false, L.recFit = 0;
    if (!col.ok) L.hudOnly = false, L.helFit = 0;
  }
  WinOut c;
  SideVis visR;
  bool recProj = false;
  if (!L.recent) {
    const WinOut both = ChooseWindow(col, hel, W, H, cap, cap, L.extra);
    c = both;
    if (L.hudOnly) {
      if (!both.overflow && ++L.helFit >= kHelmetBack) {
        L.hudOnly = false, L.helFit = 0;
      } else {
        if (both.overflow) L.helFit = 0;
        c = hudL;
      }
    } else if (both.overflow && col.ok && hel.ok) {
      if (!hudL.overflow) {
        L.hudOnly = true, L.helFit = 0;
        c = hudL;
      }
    }
    if (L.hudOnly && !col.ok) c = WinOut{};  // the HUD out of view while the helmet is left out: no window
    // #64: the helmet alone (no HUD in view, or SymbologyHelmetOnly) larger than the capacity: its window cut to the
    // capacity around the view's centre instead of an overflow (HelmetClipWindow; the HUD-only fallback has nothing to
    // keep without a HUD in view).
    int hx = -1, hy = -1;
    if (hel.ok) HeadPixel(pose, W, H, head, hx, hy);
    if (!col.ok && hel.ok && both.overflow) {
      const WinOut k = HelmetClipWindow(hel, W, H, cap, L.extra, hx, hy);
      if (k.any) {
        c = k;
        L.helClip = true;
        L.hudOnly = false, L.helFit = 0;
      }
    }
    // #64 R2 #4: the HUD in view and HUD + helmet over the capacity (Sharp HUD on: the F/A-18 / F-16 JHMCS beside the
    // HUD). R97 kept the HUD and left the helmet out, so the helmet ghosted while it is fixed with Sharp HUD off. Now
    // the helmet is kept (its own window, cut if it is alone too large) and the HUD's runs stay in the image, as with
    // Sharp HUD off: Sharp HUD on is never worse than off for either kind. The union comes back after kHelmetBack
    // fitting frames. (A helmet's ghost was measured at 25-50 % of its pixels missing; the HUD's smear without Sharp
    // HUD is small, R98 / R100.)
    if (!hel.ok || !col.ok || !g_helmetFirst.load(std::memory_order_relaxed)) {
      L.helFirst = false, L.helFirstFit = 0;
    } else {
      if (both.overflow || L.hudOnly) {  // (REVIEW_R3 #2: also a HUD-only state the recent fallback left)
        L.helFirst = true, L.helFirstFit = 0;
      } else if (L.helFirst && ++L.helFirstFit >= kHelmetBack) {
        L.helFirst = false, L.helFirstFit = 0;
      }
      if (L.helFirst) {
        L.hudOnly = false, L.helFit = 0;
        const WinOut hw = ChooseWindow(Box{}, hel, W, H, cap, cap, L.extra);
        c = hw.overflow ? HelmetClipWindow(hel, W, H, cap, L.extra, hx, hy) : hw;
        L.helClip = hw.overflow && c.any;
      }
    }
    if (c.overflow && col.ok && L.rec.ok) {  // R101: even the HUD alone overflows: the recent field, if it fits
      const Box rcol = ProjectCached(L.pcR, L.rec, pose, W, H, visR);
      recProj = true;
      const WinOut r = FitWindow(rcol, col, W, H, cap, L.extra, leanX, leanY);
      if (r.any && !r.overflow) {
        L.recent = true, L.recFit = 0;
        L.hudOnly = true, L.helFit = 0;
        c = r;
      }
    }
  } else {
    const Box rcol = ProjectCached(L.pcR, L.rec, pose, W, H, visR);
    recProj = true;
    const WinOut r = FitWindow(rcol, col, W, H, cap, L.extra, leanX, leanY);
    c = r.any || r.overflow ? r : hudL;
    if (!col.ok && !rcol.ok) c = WinOut{};
  }
  const WinOut o = Stabilize(L.hold, c, W, H, cap);
  if (pose.ok) {  // R101: the sides this frame shows (the read-back ages them)
    const uint32_t vl = SideMask(L.visL, 0, 0, W, H);
    const uint32_t wl = o.any && !o.overflow ? SideMask(L.visL, o.x, o.y, o.x + o.w, o.y + o.h) : 0u;
    L.obsViewL = static_cast<uint8_t>(vl), L.obsWinL = static_cast<uint8_t>(wl);
    if (recProj) {
      L.obsViewR = static_cast<uint8_t>(SideMask(visR, 0, 0, W, H));
      L.obsWinR = static_cast<uint8_t>(o.any && !o.overflow ? SideMask(visR, o.x, o.y, o.x + o.w, o.y + o.h) : 0u);
    } else {  // (the recent field lies inside the long one: what shows the long one's sides shows its own)
      L.obsViewR = L.obsViewL, L.obsWinR = L.obsWinL;
    }
  }
  return o;
}
// What a read-back frame's view was (the render thread's ring entry).
struct StatMeta {
  unsigned diag = 0, strip = 0;
  bool win = false, scan = false, hudOnly = false;
  bool clip = false;             // #64: the window was a cut helmet window (its edges cut symbols by design)
  bool angOk = false;            // the GPU had the view's FOV (the angles in the statistics are meaningful)
  float q[4] = {0, 0, 0, 1};     // the orientation the frame was rendered with (the submitted pose; else the located)
  Pose pose;                     // the same pose with its FOV (the pixel-box fallback)
  double yaw = 0;                // what the statistics' azimuths count from (RotRows)
  uint32_t W = 0, H = 0;
  uint64_t frame = 0;
  uint32_t wx = 0, wy = 0, ww = 0, wh = 0;  // the window
  // R101: the sides the frame's window / view showed (Field::obs*, set by DecideWindow), long and recent
  uint8_t obsWinL = 0, obsViewL = 0, obsWinR = 0, obsViewR = 0;
};
inline void NoteObs(StatMeta& m, const Field& L) {
  m.obsWinL = L.obsWinL, m.obsViewL = L.obsViewL, m.obsWinR = L.obsWinR, m.obsViewR = L.obsViewR;
}
struct LearnCount {
  uint64_t col = 0, hel = 0, edges = 0;
};
// DCS centred anew (or the headset) puts the HUD elsewhere in the tracking space. Joined with the old place the field
// grew past the window's capacity, for the mission. This many observations in a row beside the field, each asking for the
// next scan, and it starts again from where the HUD is. The old field is kept beside it (Field::other): the aircraft may
// have a second collimated display (C-130J: the copilot's HUD, M-2000C: the VTB), and symbols seen there take it up again.
constexpr int kMoved = 4;
inline bool Touches(AngBox b, const Cone& c) {
  if (!c.ok) return false;
  NearBox(b, (c.az0 + c.az1) / 2);
  return b.az0 <= c.az1 && b.az1 >= c.az0 && b.el0 <= c.el1 && b.el1 >= c.el0;
}
// The learnt field and the other one change places.
inline void SwapPlaces(Field& L) {
  std::swap(L.col, L.other.col), std::swap(L.rec, L.other.rec);
  std::swap(L.colAge, L.other.colAge), std::swap(L.recAge, L.other.recAge);
  L.recent = false, L.recFit = 0;
  for (int a = 0; a < 2; ++a) L.lean[a] = 0, L.covLo[a] = L.covHi[a] = false;
}
// Learning from a read-back view (pure). Returns the view's alpha verdict (AlphaViewVerdict, 0 without a window).
inline int LearnStats(Field& L, const StatMeta& m, const uint32_t* s, LearnCount& n) {
  // R101: every observation goes into both aging fields (the accumulation's with the window's sides, the scan's with the
  // view's); a still head's repeated observation is no longer skipped: it is what ages a side that stopped growing.
  // n.col counts the observations that changed the long field.
  bool obs = false;
  double about = (L.col.az0 + L.col.az1) / 2;
  AngBox boxes[2];
  bool touches = !L.col.ok, there = false;
  for (int i = 0; i < 2; ++i) {
    AngBox& b = boxes[i];
    b = m.angOk ? DecodeAng(s + (i ? kStScanAng1 : kStAng1))
                : BoxAng(m.pose, m.W, m.H, DecodeBox(s + (i ? kStScan1 : kStBox1)));  // R95's pixel box
    if (!b.ok) continue;
    if (m.angOk) b.az0 += m.yaw, b.az1 += m.yaw;
    if (L.col.ok || obs) NearBox(b, about);
    about = (b.az0 + b.az1) / 2;
    obs = true;
    touches = touches || Touches(b, L.col);
    there = there || Touches(b, L.other.col);
  }
  if (obs && touches) {
    L.moved = 0;
  } else if (obs && there) {
    L.moved = 0;
    SwapPlaces(L);
    for (AngBox& b : boxes)
      if (b.ok) NearBox(b, (L.col.az0 + L.col.az1) / 2);
  } else if (obs && ++L.moved < kMoved) {
    obs = false;
    L.scanReq = true;
  } else if (obs) {
    L.moved = 0;
    L.other = Place{};
    SwapPlaces(L);
  }
  for (int i = 0; obs && i < 2; ++i) {
    const AngBox& b = boxes[i];
    if (!b.ok) continue;
    AgeObserve(L.colAge, b, m.frame, kColBucket, kColBuckets, i ? m.obsViewL : m.obsWinL);
    AgeObserve(L.recAge, b, m.frame, kRecBucket, kRecBuckets, i ? m.obsViewR : m.obsWinR);
  }
  if (obs) {
    const Cone c = AgedField(L.colAge, kColBuckets), r = AgedField(L.recAge, kRecBuckets);
    if (c.ok) {
      if (!SameCone(c, L.col)) ++n.col;
      const uint64_t seen = L.col.seen;
      L.col = c;
      L.col.seen = m.frame > seen ? m.frame : seen;
    }
    if (r.ok) L.rec = r;
  }
  for (int k : {kStBox2, kStScan2}) {
    const Box b = DecodeBox(s + k);
    if (b.ok) NoteHelmet(L, b, m.frame, m.pose, m.W, m.H), ++n.hel;
  }
  if (m.scan) {  // #64 R2 #1: the retry's back-off
    const bool found = DecodeBox(s + kStScan1).ok || DecodeBox(s + kStScan2).ok || DecodeBox(s + kStBox1).ok ||
                       DecodeBox(s + kStBox2).ok;
    L.emptyScans = found ? 0 : std::min(L.emptyScans + 1, kScanBackoffMax);
  }
  if (m.win && !m.clip && s[kStEdge]) {  // (#64: a cut window's edges cut the helmet by design: no wider margin)
    L.scanReq = true;
    L.extra = std::min(L.extra + 8, kMaxExtra);
    L.lastEdge = m.frame;
    ++n.edges;
  } else if (L.extra > 0 && m.frame - L.lastEdge > 600) {
    --L.extra;
  }
  if (!m.win) return 0;
  const int a = AlphaViewVerdict(s[kStChanged], s[kStAlphaBad], s[kStAlphaCore]);
  if (a) L.alpha = a;
  return a;
}
// R97: the read-back's vote for alpha_valid (see AlphaVote) from its views' verdicts: seen[v] the view rendered that
// frame; same[v] its window equals the previous read-back's.
inline int AlphaFrameVote(const bool seen[4], const bool win[4], const int verdict[4], const bool same[4]) {
  bool complete = true, still = true, bad = false, any = false;
  for (int v = 0; v < 4; ++v) {
    if (!seen[v]) continue;
    any = true;
    if (!win[v] || verdict[v] == 0) complete = false;
    if (!same[v]) still = false;
    if (verdict[v] < 0) bad = true;
  }
  if (!any || !complete || !still) return 0;
  return bad ? -1 : 1;
}

// The located pose of the frame being rendered: among DCS's xrLocateViews calls made before now, the smallest
// displayTime after the last committed frame's (DCS locates each frame once, before rendering it; R74 §4), the latest
// call of it; -1 none (the caller falls back to the last committed pose).
inline int PickPredict(const ctime::Rec* r, int n, int64_t lastDt, int64_t nowQpc) {
  int best = -1;
  for (int i = 0; i < n; ++i) {
    if (!r[i].q0 || r[i].q0 > nowQpc || !r[i].vn || r[i].dt <= lastDt) continue;
    if (best < 0 || r[i].dt < r[best].dt || (r[i].dt == r[best].dt && r[i].q0 > r[best].q0)) best = i;
  }
  return best;
}

// Quad Views' settings from its configuration text (layer.cpp ParseConfigurationStatement): "//" or "#" comments,
// [app:x] / [exe:x] sections active when x is in the application / executable name, any other [section] (a runtime or
// system name, unknown here) inactive; name=value, a value that does not parse is skipped. The values carry over
// between files (QV parses its files in order into the same settings).
struct QvVals {
  float sharpen = 0.7f, periSharpen = 0.0f, smooth = 0.2f, shape = 0.0f;
  int farDepth = 0, temporal = 0, taper = 0, debugKeys = 0;
};
inline bool ParseF(const std::string& v, float& out) {
  const char* s = v.c_str();
  char* e = nullptr;
  const float f = strtof(s, &e);
  if (e == s || !std::isfinite(f)) return false;
  out = f;
  return true;
}
inline bool ParseI(const std::string& v, int& out) {
  const char* s = v.c_str();
  char* e = nullptr;
  const long i = strtol(s, &e, 10);
  if (e == s) return false;
  out = static_cast<int>(i);
  return true;
}
inline void QvParseText(const std::string& text, const std::string& appName, const std::string& exeName, QvVals& io) {
  bool active = true;
  size_t at = 0;
  while (at <= text.size()) {
    size_t end = text.find('\n', at);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(at, end - at);
    at = end + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();  // (std::getline in text mode drops the CR)
    if (line.empty()) continue;
    if ((line[0] == '/' && line.size() > 1 && line[1] == '/') || line[0] == '#') continue;
    if (line[0] == '[' && line.back() == ']') {
      if (line.size() >= 6 && line.compare(1, 4, "app:") == 0)
        active = appName.find(line.substr(5, line.size() - 6)) != std::string::npos;
      else if (line.size() >= 6 && line.compare(1, 4, "exe:") == 0)
        active = exeName.find(line.substr(5, line.size() - 6)) != std::string::npos;
      else
        active = false;  // a runtime / system section: not knowable in DCS's process (R95 doc §5.3)
      continue;
    }
    if (!active) continue;
    const size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string name = line.substr(0, eq), value = line.substr(eq + 1);
    float f = 0;
    int i = 0;
    if (name == "sharpen_focus_view" && ParseF(value, f)) io.sharpen = std::clamp(f, 0.0f, 1.0f);
    else if (name == "dcsvr_periphery_sharpen" && ParseF(value, f)) io.periSharpen = std::clamp(f, 0.0f, 1.0f);
    else if (name == "smoothen_focus_view_edges" && ParseF(value, f)) io.smooth = std::clamp(f, 0.0f, 0.5f);
    else if (name == "focus_view_shape" && ParseF(value, f)) io.shape = std::clamp(f, 0.0f, 16.0f);
    else if (name == "dcsvr_far_depth" && ParseI(value, i)) io.farDepth = i;
    else if (name == "dcsvr_temporal" && ParseI(value, i)) io.temporal = i;
    else if (name == "dcsvr_sharpen_taper" && ParseI(value, i)) io.taper = i;
    else if (name == "debug_keys" && ParseI(value, i)) io.debugKeys = i;
  }
}
inline csy::QvSettings QvSettingsOf(const QvVals& v, bool profileFile) {
  csy::QvSettings s{};
  s.sharpenFocusView = v.sharpen, s.peripherySharpen = v.periSharpen, s.smoothenFocusViewEdges = v.smooth;
  s.focusViewShape = v.shape;
  s.flags = (v.farDepth ? csy::qv_flags::far_depth_warp : 0u) | (v.temporal ? csy::qv_flags::periphery_temporal : 0u) |
            (v.taper ? csy::qv_flags::sharpen_taper : 0u) | (v.debugKeys ? csy::qv_flags::debug_keys : 0u) |
            (profileFile ? csy::qv_flags::profile_file : 0u);
  return s;
}

// The pupil shift layer's original FOVs (angles) of this frame: the entry with displayTime whose shiftedFov equals
// DCS's submitted FOV for every submitted view (within 1e-5 rad). False: none (dcs_submitted).
inline bool PupilOriginal(const dcsvr_pupil_fov::Block& b, int64_t displayTime, const float sub[4][4], uint32_t nViews,
                          float orig[4][4]) {
  const dcsvr_pupil_fov::Entry* e = dcsvr_pupil_fov::find(b, displayTime);
  if (!e || nViews == 0 || nViews > 4 || e->viewCount < nViews) return false;
  for (uint32_t v = 0; v < nViews; ++v)
    for (int k = 0; k < 4; ++k)
      if (!(std::fabs(e->views[v].shiftedFov[k] - sub[v][k]) <= 1e-5f) || !std::isfinite(e->views[v].originalFov[k]))
        return false;
  for (uint32_t v = 0; v < nViews; ++v) memcpy(orig[v], e->views[v].originalFov, sizeof(orig[v]));
  return true;
}
// Two views (no Quad Views): no focus view. The reader asks for a layout all the same, so each eye's focus rect lies
// outside its image (2..3 of its size), as OFXR's own kHudLayerNoFocusRect.
inline bool MakeLayout2(const float tan[4][4], csy::FocusLayout& L) {
  L = csy::FocusLayout{};
  bool ok = true;
  for (int e = 0; e < 2; ++e) {
    const float l = tan[e][0], r = tan[e][1], u = tan[e][2], d = tan[e][3];
    const float f[4] = {l + 2 * (r - l), l + 3 * (r - l), u - 2 * (u - d), u - 3 * (u - d)};
    memcpy(L.eye[e].eyeFovTan, tan[e], sizeof(L.eye[e].eyeFovTan));
    memcpy(L.eye[e].focusFovTan, f, sizeof(L.eye[e].focusFovTan));
    ok = csy::focus_rect(tan[e], f, L.eye[e].rectNorm) && ok;
  }
  if (ok) L.flags = csy::layout_flags::layout_valid | csy::layout_flags::from_submit;
  return ok;
}
// The focus layout from four views' FOV tangents (contract: focus_rect per eye).
inline bool MakeLayout(const float tan[4][4], csy::FocusLayout& L) {
  L = csy::FocusLayout{};
  bool ok = true;
  for (int e = 0; e < 2; ++e) {
    memcpy(L.eye[e].eyeFovTan, tan[e], sizeof(L.eye[e].eyeFovTan));
    memcpy(L.eye[e].focusFovTan, tan[2 + e], sizeof(L.eye[e].focusFovTan));
    ok = csy::focus_rect(tan[e], tan[2 + e], L.eye[e].rectNorm) && ok;
  }
  if (ok) L.flags = csy::layout_flags::layout_valid | csy::layout_flags::from_submit;
  return ok;
}
