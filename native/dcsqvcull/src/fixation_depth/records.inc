// The shared records, their names and seq guard, DCS's projection, the depth window and its summary; where the eye distance is read
// Part of fixation_depth.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Shared structs (exactly as FIXATION_DEPTH.md)
// ---------------------------------------------------------------------------

#pragma pack(push, 8)
struct GazeOut {
  uint64_t seq;           // even = stable
  int64_t displayTime;    // XrTime of the located views
  uint32_t flags;         // bit0 valid gaze, bit1 saccade, bit2 per-eye gaze
  uint32_t viewCount;     // 2 or 4
  float gazeTan[4][2];    // per view: x right, y up, in that view's frame
  float fovTan[4][4];     // per view: left, right, up, down tangents (signed, XrFovf)
  float vergenceM;        // <= 0 unknown
};
struct DepthIn {
  uint64_t seq;           // even = stable
  int64_t displayTime;    // the GazeOut.displayTime the samples were taken for
  uint32_t flags;         // bit0 valid, bit1 reverse-Z detected, bit2 focus view
  uint32_t view;          // which view was sampled (GazeOut index)
  float coneDeg;          // radius actually used
  float nearShare, farShare, edgeNearShare, edgeFarShare;
  float medianM, nearestM, farMedianM;
  uint16_t histogram[16]; // log-distance bins, 0.2 m .. 20 km
  float latencyFrames;
};
#pragma pack(pop)
static_assert(sizeof(GazeOut) == 128, "GazeOut layout");
static_assert(offsetof(GazeOut, displayTime) == 8 && offsetof(GazeOut, flags) == 16 &&
                  offsetof(GazeOut, viewCount) == 20 && offsetof(GazeOut, gazeTan) == 24 &&
                  offsetof(GazeOut, fovTan) == 56 && offsetof(GazeOut, vergenceM) == 120,
              "GazeOut offsets");
static_assert(sizeof(DepthIn) == 96, "DepthIn layout");
static_assert(offsetof(DepthIn, flags) == 16 && offsetof(DepthIn, view) == 20 && offsetof(DepthIn, coneDeg) == 24 &&
                  offsetof(DepthIn, nearShare) == 28 && offsetof(DepthIn, edgeFarShare) == 40 &&
                  offsetof(DepthIn, medianM) == 44 && offsetof(DepthIn, farMedianM) == 52 &&
                  offsetof(DepthIn, histogram) == 56 && offsetof(DepthIn, latencyFrames) == 88,
              "DepthIn offsets");

// Local\DcsVrDepthGrid_v1 (2026-10-12, the Depth boost layer's saccade
// landing prediction): a coarse 32 x 32 grid over a whole view.
constexpr int kGridN = 32;
#pragma pack(push, 8)
struct DepthGrid {
  uint64_t seq;            // even = stable
  int64_t displayTime;     // newest GazeOut displayTime used (as DepthIn)
  uint32_t flags;          // bit0 valid, bit1 reverse-Z, bit3 water present, bit4 after the water passes
  uint32_t view;           // view sampled (GazeOut index)
  uint32_t w, h;           // 32 x 32
  float fovTan[4];         // left, right, up, down of that view, from DCS's projection (signed, XrFovf)
  float nearestM[kGridN * kGridN];     // min distance in the cell (m; 20 km = sky; 0 = no sample)
  float typicalM[kGridN * kGridN];     // geometric mean (log-mean) of the cell's distances (m)
  uint8_t nearShare[kGridN * kGridN];  // share of the cell under 1.5 m, 0..255
};
#pragma pack(pop)
static_assert(sizeof(DepthGrid) == 9264, "DepthGrid layout");
static_assert(offsetof(DepthGrid, displayTime) == 8 && offsetof(DepthGrid, flags) == 16 &&
                  offsetof(DepthGrid, view) == 20 && offsetof(DepthGrid, w) == 24 && offsetof(DepthGrid, h) == 28 &&
                  offsetof(DepthGrid, fovTan) == 32 && offsetof(DepthGrid, nearestM) == 48 &&
                  offsetof(DepthGrid, typicalM) == 4144 && offsetof(DepthGrid, nearShare) == 8240,
              "DepthGrid offsets");

constexpr uint32_t kGazeValid = 1, kGazeSaccade = 2, kGazePerEye = 4;
// Perception audit 2026-11-28 (4): a single combined gaze (no per-eye flag) is one direction from the eyes' midpoint.
// Taken from a view's own eye it samples beside the target by half the eye distance; the point the cyclopean ray
// meets at distance d lies at x + halfEye / d in the left eye's view (- in the right eye's). d: the last median depth.
inline double CyclopeanTanX(double tanX, bool leftEye, double halfEyeM, double distM) {
  if (!(halfEyeM > 0 && halfEyeM < 0.1) || !(distM > 0.3) || !std::isfinite(distM)) return tanX;
  return tanX + (leftEye ? 1.0 : -1.0) * halfEyeM / std::min(distM, 1e4);
}
std::atomic<float> g_lastMedianM{0};  // the last valid cone median (m)
std::atomic<uint64_t> g_cyclopeanSamples{0};
// Review 2026-11-29 (6): the eye distance for that correction. GazeOut carries none. The pupil shift layer's BoostOut
// (Local\DcsVrDepthBoost_v1 with the shared suffix; read-only here, opened by the worker tick) carries renderedIpdM,
// the distance of the eyes DCS renders with, written at the same xrLocateViews as GazeOut while Depth boost is on: it
// is used when its display time is within 1 s of the gaze's. Else the dual camera's eye pair (DCS's eye cameras,
// CockpitTrueIpd) while it runs and is at most two frames old. Neither (Depth boost and the dual camera off): no
// correction, each view samples along its own ray as in 0.7.2, counted and logged once. Before, the dual camera's
// last pair was read whether or not it ran (its values stay after a stop).
HANDLE g_eyeBoostMap = nullptr;
std::atomic<void*> g_eyeBoostView{nullptr};
ULONGLONG g_lastEyeBoostOpen = 0;
std::atomic<uint64_t> g_cyclopeanNoEye{0}, g_cyclopeanFromBoost{0}, g_cyclopeanFromPair{0};
bool g_cyclopeanNoEyeLogged = false;
constexpr uint32_t kDepthValid = 1, kDepthReverseZ = 2, kDepthFocus = 4;
// Added 2026-10-12 (existing bits unchanged, struct unchanged):
// bit3: water in the cone (stencil composition WATER/UNDERWATER, written by
//       DCS's water passes); its distances are the water surface's.
// bit4: the depth was read after DCS's water passes (WaterSeaPass), so water
//       surfaces are in it; 0 = read right after the G-buffer (no water pass
//       seen in that view: water would be missing).
// bit5: periphery fallback: the gaze cone was not inside the eye's focus
//       view, so that eye's periphery view was sampled (bit2 clear, `view` =
//       0 left / 1 right) with the cone widened to its texel density.
constexpr uint32_t kDepthWater = 8, kDepthWaterPass = 16, kDepthPeriphery = 32;
// DCS's stencil composition type (Bazar/shaders/common/stencil.hlsl): bits
// 3-5 of the stencil; 2 = water, 6 = underwater.
constexpr uint32_t kStencilWater = 2, kStencilUnderwater = 6;
inline bool IsWaterStencil(uint32_t st) {
  const uint32_t t = (st >> 3) & 7;
  return t == kStencilWater || t == kStencilUnderwater;
}

// Mapping names. R79 (R77c N1): the base names (= dcsvr_perception_shm.h's)
// plus DCSVR_PERCEPTION_SHM_SUFFIX, read at each open attempt like BoostOut,
// StereoAck and the periphery filter's GazeOut (perception_suffix.h). Tests
// may set an override (non-empty: used as it is); empty = the suffixed name.
constexpr const wchar_t* kGazeBase = L"Local\\DcsVrPerceptionGaze_v1";
constexpr const wchar_t* kDepthBase = L"Local\\DcsVrFixationDepth_v1";
constexpr const wchar_t* kGridBase = L"Local\\DcsVrDepthGrid_v1";
std::wstring g_gazeName, g_depthName, g_gridName;  // test overrides ("" = none)
std::wstring GazeName() { return g_gazeName.empty() ? perc_sfx::Name(kGazeBase) : g_gazeName; }
std::wstring DepthName() { return g_depthName.empty() ? perc_sfx::Name(kDepthBase) : g_depthName; }
std::wstring GridName() { return g_gridName.empty() ? perc_sfx::Name(kGridBase) : g_gridName; }

// ---------------------------------------------------------------------------
// Seq guard
// ---------------------------------------------------------------------------

// Seq-guarded copy of a shared record: true with a consistent copy, false
// when the writer stayed busy (odd) or kept changing it for `tries` attempts.
template <class T>
bool SeqRead(const void* shared, T& out, int tries = 64) {
  const volatile uint64_t* seq = static_cast<const volatile uint64_t*>(shared);
  for (int i = 0; i < tries; ++i) {
    const uint64_t s1 = *seq;
    if (s1 & 1) {
      YieldProcessor();
      continue;
    }
    MemoryBarrier();
    const volatile uint8_t* src = static_cast<const volatile uint8_t*>(shared);
    uint8_t* dst = reinterpret_cast<uint8_t*>(&out);
    for (size_t k = 0; k < sizeof(T); ++k) dst[k] = src[k];
    MemoryBarrier();
    const uint64_t s2 = *seq;
    if (s1 == s2) {
      memcpy(&out, &s1, sizeof(s1));
      return true;
    }
  }
  return false;
}

// Seq-guarded write (single writer): seq odd, payload, seq even.
template <class T>
void SeqWrite(void* shared, const T& v) {
  volatile uint64_t* seq = static_cast<volatile uint64_t*>(shared);
  uint64_t s = *seq;
  if (s & 1) ++s;  // a writer that died mid-write
  *seq = s + 1;
  MemoryBarrier();
  volatile uint8_t* dst = static_cast<volatile uint8_t*>(shared);
  const uint8_t* src = reinterpret_cast<const uint8_t*>(&v);
  for (size_t k = sizeof(uint64_t); k < sizeof(T); ++k) dst[k] = src[k];
  MemoryBarrier();
  *seq = s + 2;
}

// ---------------------------------------------------------------------------
// Projection (gProj, row-vector convention: clip = [x y z 1] * P)
// ---------------------------------------------------------------------------

struct Proj {
  double P[4][4] = {};
  bool ok = false, reverse = false, infinite = false;
  double farLimit = 0;  // depth at infinite distance
  double ox = 0, oy = 0;  // P20/P23, P21/P23: the NDC of the view axis
};

bool Finite(double v) { return std::isfinite(v); }

double DepthAtW(const Proj& p, double w) {
  const double z = (w - p.P[3][3]) / p.P[2][3];
  return (z * p.P[2][2] + p.P[3][2]) / w;
}

// m: logical P[r][c] at m[r * 4 + c].
Proj ParseProj(const float* m) {
  Proj p;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) {
      p.P[r][c] = m[r * 4 + c];
      if (!Finite(p.P[r][c])) return p;
    }
  const double p23 = p.P[2][3];
  if (std::fabs(p23) < 1e-6 || std::fabs(p.P[3][3]) > 1e-4 * std::fabs(p23)) return p;  // not perspective
  if (std::fabs(p.P[0][0]) < 1e-6 || std::fabs(p.P[1][1]) < 1e-6) return p;
  if (std::fabs(p.P[0][3]) > 1e-4 || std::fabs(p.P[1][3]) > 1e-4) return p;
  p.ox = p.P[2][0] / p23;
  p.oy = p.P[2][1] / p23;
  const double d1 = DepthAtW(p, 1.0), d2 = DepthAtW(p, 1000.0);
  if (!Finite(d1) || !Finite(d2) || d1 == d2) return p;
  p.reverse = d1 > d2;
  p.farLimit = p.P[2][2] / p23;
  p.infinite = p.reverse ? std::fabs(p.farLimit) < 1e-6 : std::fabs(p.farLimit - 1.0) < 1e-6;
  p.ok = true;
  return p;
}

// Forward distance (clip w, metres) of an NDC depth; +inf for the sky / far plane.
double ForwardDist(const Proj& p, double d) {
  if (p.reverse ? d <= p.farLimit + 1e-9 : d >= p.farLimit - 1e-9) return INFINITY;
  const double den = d * p.P[2][3] - p.P[2][2];
  if (std::fabs(den) < 1e-30) return INFINITY;
  const double z = (p.P[3][2] - d * p.P[3][3]) / den;
  const double w = z * p.P[2][3] + p.P[3][3];
  if (!Finite(w) || w <= 0) return INFINITY;
  return w;
}

// View tangents (x right, y up per unit forward distance) <-> NDC.
void TanToNdc(const Proj& p, double tx, double ty, double& nx, double& ny) {
  nx = tx * p.P[0][0] + ty * p.P[1][0] + p.ox;
  ny = tx * p.P[0][1] + ty * p.P[1][1] + p.oy;
}
void NdcToTan(const Proj& p, double nx, double ny, double& tx, double& ty) {
  const double a = p.P[0][0], b = p.P[1][0], c = p.P[0][1], d = p.P[1][1];
  const double det = a * d - b * c;
  const double x = nx - p.ox, y = ny - p.oy;
  tx = (d * x - b * y) / det;
  ty = (a * y - c * x) / det;
}
// The view's FOV tangents (left, right, up, down; signed like XrFovf).
void DcsFov(const Proj& p, double fov[4]) {
  fov[0] = (-1.0 - p.ox) / p.P[0][0];
  fov[1] = (1.0 - p.ox) / p.P[0][0];
  fov[2] = (1.0 - p.oy) / p.P[1][1];
  fov[3] = (-1.0 - p.oy) / p.P[1][1];
}

struct Viewport {
  double x = 0, y = 0, w = 0, h = 0, minD = 0, maxD = 1;
};
// Pixel position (not rounded) of a view tangent.
void TanToPixel(const Proj& p, const Viewport& vp, double tx, double ty, double& px, double& py) {
  double nx, ny;
  TanToNdc(p, tx, ty, nx, ny);
  px = vp.x + (nx * 0.5 + 0.5) * vp.w;
  py = vp.y + (0.5 - 0.5 * ny) * vp.h;
}
// View tangent of a texel centre.
void TexelToTan(const Proj& p, const Viewport& vp, int ix, int iy, double& tx, double& ty) {
  const double nx = ((ix + 0.5 - vp.x) / vp.w) * 2.0 - 1.0;
  const double ny = 1.0 - ((iy + 0.5 - vp.y) / vp.h) * 2.0;
  NdcToTan(p, nx, ny, tx, ty);
}

// ---------------------------------------------------------------------------
// Window plan, histogram, summary
// ---------------------------------------------------------------------------

constexpr double kConeDeg = 1.0;
constexpr double kRingDeg = 1.5;
constexpr double kNearM = 1.5, kFarM = 3.0;
constexpr double kHistMinM = 0.2, kHistMaxM = 20000.0;
constexpr int kMaxHalf = 63;  // G <= 127
constexpr int kMaxG = 2 * kMaxHalf + 1;
constexpr int kHeader = 32;   // floats before the samples in the readback
constexpr int kMinCone = 4;
constexpr double kDeg = 0.017453292519943295;

struct Plan {
  int half = 0, stride = 1, G = 1;
  double radiusPx = 0;
};

// Grid covering `radiusDeg` (+ margin) around a gaze of tangents (gx, gy)
// at pxPerTan pixels per unit tangent on each axis.
Plan PlanWindow(double pxPerTanX, double pxPerTanY, double gx, double gy, double radiusDeg = kRingDeg + 0.1,
                int maxHalf = kMaxHalf) {
  Plan pl;
  const double g = std::sqrt(gx * gx + gy * gy);
  const double a = std::atan(g);
  // tan(a + r) - tan(a) bounds the tangent extent of the circle along the
  // radial direction (the steepest); the tangential extent is smaller.
  const double dt = std::tan(std::min(a + radiusDeg * kDeg, 89.0 * kDeg)) - g;
  pl.radiusPx = std::max(pxPerTanX, pxPerTanY) * dt + 1.0;
  pl.stride = std::max(1, static_cast<int>(std::ceil(pl.radiusPx / maxHalf)));
  pl.half = std::min(maxHalf, static_cast<int>(std::ceil(pl.radiusPx / pl.stride)));
  pl.G = 2 * pl.half + 1;
  return pl;
}

// The cone radius for a view: 1° unless that holds fewer than kMinConeTexels
// texels at the view's density (periphery: about 3 px per degree), then the
// radius that holds them. The ring is 1.5 times the cone.
constexpr double kMinConeTexels = 40;
double ConeDegFor(double pxPerTan) {
  if (!(pxPerTan > 0)) return kConeDeg;
  const double rPx = std::sqrt(kMinConeTexels / 3.14159265358979);
  return std::max(kConeDeg, std::atan(rPx / pxPerTan) / kDeg);
}

// True when the whole cone (radius coneDeg) around the gaze lies inside the
// view's FOV tangents (left, right, up, down; signed).
bool ConeInside(const float fov[4], double gx, double gy, double coneDeg) {
  if (!(fov[1] > fov[0]) || !(fov[2] > fov[3])) return false;
  const double ax = std::atan(gx), ay = std::atan(gy), r = coneDeg * kDeg;
  return std::tan(ax - r) >= fov[0] && std::tan(ax + r) <= fov[1] && std::tan(ay + r) <= fov[2] &&
         std::tan(ay - r) >= fov[3];
}

int HistBin(double m) {
  if (!(m > kHistMinM)) return 0;
  if (m >= kHistMaxM) return 15;
  const int b = static_cast<int>(std::floor(16.0 * std::log(m / kHistMinM) / std::log(kHistMaxM / kHistMinM)));
  return b < 0 ? 0 : b > 15 ? 15 : b;
}

struct Window {
  float P[16] = {};      // gProj as the shader read it
  int cx = 0, cy = 0;    // centre texel
  int G = 0, half = 0, stride = 1;
  Viewport vp;
  double gx = 0, gy = 0; // gaze tangents
  const float* samples = nullptr;  // G * G raw depth, < 0 = outside
  const float* stencil = nullptr;  // G * G stencil values (optional)
};

struct Summary {
  bool valid = false, reverse = false, infinite = false;
  int cone = 0, ring = 0;
  float nearShare = 0, farShare = 0, edgeNearShare = 0, edgeFarShare = 0;
  float medianM = 0, nearestM = 0, farMedianM = 0;
  uint16_t hist[16] = {};
  double dcsFov[4] = {};
  int water = 0;  // cone samples on water
};

float Median(std::vector<float>& v) {
  if (v.empty()) return 0;
  const size_t m = v.size() / 2;
  std::nth_element(v.begin(), v.begin() + m, v.end());
  float hi = v[m];
  if (v.size() % 2) return hi;
  const float lo = *std::max_element(v.begin(), v.begin() + m);
  return 0.5f * (lo + hi);
}

Summary Summarize(const Window& w, double coneDeg = kConeDeg, double ringDeg = kRingDeg) {
  Summary s;
  const Proj p = ParseProj(w.P);
  if (!p.ok || !w.samples || w.G <= 0 || w.vp.w <= 0 || w.vp.h <= 0) return s;
  s.reverse = p.reverse;
  s.infinite = p.infinite;
  DcsFov(p, s.dcsFov);
  const double gl = std::sqrt(w.gx * w.gx + w.gy * w.gy + 1.0);
  const double cosCone = std::cos(coneDeg * kDeg), cosRing = std::cos(ringDeg * kDeg);
  const double dscale = w.vp.maxD - w.vp.minD;
  std::vector<float> cone, farv;
  cone.reserve(static_cast<size_t>(w.G) * w.G);
  int cn = 0, cf = 0, rn = 0, rf = 0;
  float nearest = static_cast<float>(kHistMaxM);
  uint32_t hist[16] = {};
  for (int j = 0; j < w.G; ++j) {
    const int iy = w.cy + (j - w.half) * w.stride;
    for (int i = 0; i < w.G; ++i) {
      const float raw = w.samples[j * w.G + i];
      if (!(raw >= 0.0f)) continue;  // outside the viewport (or NaN)
      const int ix = w.cx + (i - w.half) * w.stride;
      double tx, ty;
      TexelToTan(p, w.vp, ix, iy, tx, ty);
      const double dl = std::sqrt(tx * tx + ty * ty + 1.0);
      const double c = (tx * w.gx + ty * w.gy + 1.0) / (dl * gl);
      if (c < cosRing) continue;
      const double d = dscale != 0 ? (raw - w.vp.minD) / dscale : raw;
      const double fwd = ForwardDist(p, d);
      double r = fwd * dl;
      if (!(r < kHistMaxM)) r = kHistMaxM;
      const float rf32 = static_cast<float>(r);
      const bool isNear = r < kNearM, isFar = r > kFarM;
      if (c >= cosCone) {
        ++s.cone;
        if (w.stencil && IsWaterStencil(static_cast<uint32_t>(w.stencil[j * w.G + i]))) ++s.water;
        cn += isNear;
        cf += isFar;
        cone.push_back(rf32);
        if (isFar) farv.push_back(rf32);
        nearest = std::min(nearest, rf32);
        ++hist[HistBin(r)];
      } else {
        ++s.ring;
        rn += isNear;
        rf += isFar;
      }
    }
  }
  if (s.cone < kMinCone) return s;
  s.nearShare = static_cast<float>(cn) / s.cone;
  s.farShare = static_cast<float>(cf) / s.cone;
  if (s.ring > 0) {
    s.edgeNearShare = static_cast<float>(rn) / s.ring;
    s.edgeFarShare = static_cast<float>(rf) / s.ring;
  }
  s.nearestM = nearest;
  s.medianM = Median(cone);
  s.farMedianM = dcsvr_far_object::Distance(farv, s.cone);
  for (int b = 0; b < 16; ++b) s.hist[b] = static_cast<uint16_t>(std::min<uint32_t>(hist[b], 65535));
  s.valid = true;
  return s;
}

// Which GazeOut view has the FOV DCS rendered with. Tangents compared as
// signed (XrFovf) and, as a second convention, with left/down given as
// magnitudes. best = -1 when nothing is within `tol`.
struct Match {
  int best = -1, convention = 0;
  double err = 1e9, second = 1e9;
  bool decisive = false;
};
Match MatchFov(const GazeOut& g, const double dcs[4], double tol = 0.03, double margin = 0.004) {
  Match m;
  const uint32_t n = std::min<uint32_t>(g.viewCount, 4);
  for (int conv = 0; conv < 2; ++conv) {
    double errs[4];
    for (uint32_t v = 0; v < 4; ++v) {
      errs[v] = 1e9;
      if (v >= n) continue;
      double f[4] = {g.fovTan[v][0], g.fovTan[v][1], g.fovTan[v][2], g.fovTan[v][3]};
      if (conv == 1) {
        f[0] = -f[0];
        f[3] = -f[3];
      }
      double e = 0;
      for (int k = 0; k < 4; ++k) e = std::max(e, std::fabs(f[k] - dcs[k]));
      errs[v] = Finite(e) ? e : 1e9;
    }
    int b = -1;
    double be = 1e9, se = 1e9;
    for (int v = 0; v < 4; ++v) {
      if (errs[v] < be) {
        se = be;
        be = errs[v];
        b = v;
      } else if (errs[v] < se) {
        se = errs[v];
      }
    }
    if (be < m.err) {
      m.err = be;
      m.second = se;
      m.best = b;
      m.convention = conv;
    }
  }
  if (m.err > tol) m.best = -1;
  m.decisive = m.best >= 0 && m.second - m.err > margin;
  return m;
}

// #64 round 5: the FOV the run was rendered with (tangents, MatchFov's convention) against one view of one of DCS's
// own xrLocateViews calls (XrFovf angles). Exact up to float rounding: DCS builds its projection from that FOV.
constexpr double kFovTol = 2e-3;
inline bool FovEqualsLocated(const double dcs[4], const float ang[4], int convention, double tol = kFovTol) {
  for (int k = 0; k < 4; ++k) {
    if (!(ang[k] > -1.5f && ang[k] < 1.5f)) return false;
    double t = std::tan(static_cast<double>(ang[k]));
    if (convention == 1 && (k == 0 || k == 3)) t = -t;
    if (!(std::fabs(t - dcs[k]) <= tol)) return false;
  }
  return true;
}
// Defined after cockpit_mask.h (its xrLocateViews ring): 1 = one of DCS's last located views sets has view `view`
// with the run's FOV (the identity holds: the GazeOut it was checked against belongs to another frame), 0 = none has,
// -1 = no record to tell (the hook not recording: it records only with the cockpit mask export and a reader, i.e.
// frame generation; REVIEW_R3 #3).
int LocatedViewHasFov(uint32_t view, const double dcs[4], int convention);
// Whether DCS submitted view `view` with this FOV in one of its last frames. With Pimax's own Quad Views DCS moves the
// focus views' FOV itself, so no located one is the run's; the run's frame was submitted before its read-back is judged.
bool SubmittedViewHasFov(uint32_t view, const double dcs[4], int convention);
