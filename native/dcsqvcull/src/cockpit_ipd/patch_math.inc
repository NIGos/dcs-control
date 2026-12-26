// cPerView's layout and patch, the eye axis: maths, and the log line for a view left alone
// Part of cockpit_ipd.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// cPerView layout and the patch (pure)
// ---------------------------------------------------------------------------

constexpr uint32_t kCbBytes = 0x970;
constexpr uint32_t kOffView = 0x080, kOffViewInv = 0x0C0, kOffProj = 0x100, kOffProjInv = 0x140,
                   kOffViewProj = 0x180, kOffViewProjInv = 0x1C0, kOffPrevXf = 0x200, kOffPrevVP = 0x240,
                   kOffOrigin = 0x610, kOffCamPos = 0x620;
constexpr uint32_t kMaxSrc = 0x4000;  // largest upload we copy (DCS's buffer is 0x970)

struct M4 {
  double a[4][4];
};
inline M4 LoadM(const uint8_t* s, uint32_t off) {
  float f[16];
  memcpy(f, s + off, sizeof(f));
  M4 m;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) m.a[r][c] = f[c * 4 + r];
  return m;
}
inline void StoreM(uint8_t* s, uint32_t off, const M4& m) {
  float f[16];
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) f[c * 4 + r] = static_cast<float>(m.a[r][c]);
  memcpy(s + off, f, sizeof(f));
}
inline M4 MulM(const M4& x, const M4& y) {
  M4 m;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) {
      double v = 0;
      for (int k = 0; k < 4; ++k) v += x.a[r][k] * y.a[k][c];
      m.a[r][c] = v;
    }
  return m;
}
inline bool NonZero(const double v[3]) { return v[0] != 0 || v[1] != 0 || v[2] != 0; }
inline double Norm3(const double v[3]) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
// Gauss-Jordan with partial pivoting; false when singular or not finite.
inline bool Inv4(const M4& in, M4* out) {
  double a[4][8];
  double sc = 0;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 8; ++c) {
      a[r][c] = c < 4 ? in.a[r][c] : (c - 4 == r ? 1.0 : 0.0);
      if (c < 4) sc = std::max(sc, std::fabs(in.a[r][c]));
    }
  if (!(sc > 0) || !std::isfinite(sc)) return false;
  for (int c = 0; c < 4; ++c) {
    int p = c;
    for (int r = c + 1; r < 4; ++r)
      if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
    if (!(std::fabs(a[p][c]) > 1e-12 * sc)) return false;
    if (p != c)
      for (int k = 0; k < 8; ++k) std::swap(a[c][k], a[p][k]);
    const double d = a[c][c];
    for (int k = 0; k < 8; ++k) a[c][k] /= d;
    for (int r = 0; r < 4; ++r)
      if (r != c) {
        const double f = a[r][c];
        if (f != 0)
          for (int k = 0; k < 8; ++k) a[r][k] -= f * a[c][k];
      }
  }
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) {
      out->a[r][c] = a[r][c + 4];
      if (!std::isfinite(out->a[r][c])) return false;
    }
  return true;
}
// The centre of a projective camera matrix (row vectors): the point c with
// (c, 1) * M having x = y = w = 0. Independent of a clip-space jitter (x +=
// jx * w), of the depth mapping (near / far) and of the projection's shape; a
// world translation T(-d) * M moves it by +d. False when degenerate.
inline bool Centre(const M4& m, double c[3]) {
  const int cols[3] = {0, 1, 3};
  double A[3][3], b[3], sc = 0;
  for (int j = 0; j < 3; ++j) {
    for (int i = 0; i < 3; ++i) {
      A[j][i] = m.a[i][cols[j]];
      sc = std::max(sc, std::fabs(A[j][i]));
    }
    b[j] = -m.a[3][cols[j]];
  }
  auto det3 = [](const double M[3][3]) {
    return M[0][0] * (M[1][1] * M[2][2] - M[1][2] * M[2][1]) - M[0][1] * (M[1][0] * M[2][2] - M[1][2] * M[2][0]) +
           M[0][2] * (M[1][0] * M[2][1] - M[1][1] * M[2][0]);
  };
  const double d = det3(A);
  if (!(sc > 0) || !(std::fabs(d) > 1e-12 * sc * sc * sc) || !std::isfinite(d)) return false;
  for (int k = 0; k < 3; ++k) {
    double B[3][3];
    for (int j = 0; j < 3; ++j)
      for (int i = 0; i < 3; ++i) B[j][i] = i == k ? b[j] : A[j][i];
    c[k] = det3(B) / d;
    if (!std::isfinite(c[k])) return false;
  }
  return true;
}
// a += t, leaving a's exact bits (and the sign of a zero) when t is 0.
inline void AddTo(double& a, double t) {
  if (t != 0) a += t;
}

// Moves the camera of one cPerView struct (s: its first byte) by dw and the
// previous frame's camera by dp, world units (R31 3.4). Pure.
enum : uint32_t {
  kFView = 1, kFViewInv = 2, kFViewProj = 4, kFViewProjInv = 8, kFPrevXf = 16, kFPrevVP = 32, kFCamPos = 64,
  kFXfAlt = 128  // gPrevFrameTransform was not gViewProjInv * PVP: its own clip -> world map was used
};
// DCS's clip -> world map A of gPrevFrameTransform (X = A * PVP), column 3:
// gViewProjInv's, unless X * PVP^-1 says otherwise (an unjittered or other
// inverse; jitter itself leaves column 3 alone). alt: the latter was used.
inline void XfColumn(const M4& vpi, const M4& x, const M4& pvp, double m[4], bool* alt) {
  *alt = false;
  double sc = 1;
  for (int r = 0; r < 4; ++r) {
    m[r] = vpi.a[r][3];
    sc = std::max(sc, std::fabs(m[r]));
  }
  M4 pinv;
  if (!Inv4(pvp, &pinv)) return;
  const M4 a = MulM(x, pinv);
  double d = 0, sa = 1;
  for (int r = 0; r < 4; ++r) {
    if (!std::isfinite(a.a[r][3])) return;
    d = std::max(d, std::fabs(a.a[r][3] - m[r]));
    sa = std::max(sa, std::fabs(a.a[r][3]));
  }
  if (d <= 1e-3 * std::max(sc, sa)) return;
  for (int r = 0; r < 4; ++r) m[r] = a.a[r][3];
  *alt = true;
}
uint32_t PatchStruct(uint8_t* s, const double dw[3], const double dp[3]) {
  uint32_t changed = 0;
  const double e[3] = {dw[0] - dp[0], dw[1] - dp[1], dw[2] - dp[2]};
  const M4 vpi = LoadM(s, kOffViewProjInv);  // DCS's
  const M4 pvp = LoadM(s, kOffPrevVP);       // DCS's
  if (NonZero(dw)) {
    auto rowSub = [&](uint32_t off) {  // T(-dw) * M: row 3 -= sum_j dw_j * row j
      M4 m = LoadM(s, off);
      for (int c = 0; c < 4; ++c) AddTo(m.a[3][c], -(dw[0] * m.a[0][c] + dw[1] * m.a[1][c] + dw[2] * m.a[2][c]));
      StoreM(s, off, m);
    };
    auto colAdd = [&](uint32_t off) {  // M * T(dw): [r][c < 3] += M[r][3] * dw_c
      M4 m = LoadM(s, off);
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 3; ++c) AddTo(m.a[r][c], m.a[r][3] * dw[c]);
      StoreM(s, off, m);
    };
    rowSub(kOffView);
    colAdd(kOffViewInv);
    rowSub(kOffViewProj);
    colAdd(kOffViewProjInv);
    float cp[3];
    memcpy(cp, s + kOffCamPos, sizeof(cp));
    for (int i = 0; i < 3; ++i)
      if (dw[i] != 0) cp[i] = static_cast<float>(static_cast<double>(cp[i]) + dw[i]);
    memcpy(s + kOffCamPos, cp, sizeof(cp));
    changed |= kFView | kFViewInv | kFViewProj | kFViewProjInv | kFCamPos;
  }
  if (NonZero(e)) {  // A' * PVP' = A * T(dw - dp) * PVP = A * PVP + A[:, 3] (x) (e, 0) * PVP (A = VPI normally)
    double row[4], col[4];
    for (int c = 0; c < 4; ++c) row[c] = e[0] * pvp.a[0][c] + e[1] * pvp.a[1][c] + e[2] * pvp.a[2][c];
    M4 x = LoadM(s, kOffPrevXf);
    bool alt = false;
    XfColumn(vpi, x, pvp, col, &alt);
    for (int r = 0; r < 4; ++r)
      for (int c = 0; c < 4; ++c) AddTo(x.a[r][c], col[r] * row[c]);
    StoreM(s, kOffPrevXf, x);
    changed |= kFPrevXf | (alt ? kFXfAlt : 0u);
  }
  if (NonZero(dp)) {
    M4 q = pvp;
    for (int c = 0; c < 4; ++c) AddTo(q.a[3][c], -(dp[0] * pvp.a[0][c] + dp[1] * pvp.a[1][c] + dp[2] * pvp.a[2][c]));
    StoreM(s, kOffPrevVP, q);
    changed |= kFPrevVP;
  }
  return changed;
}

// Self-checks of DCS's struct (bits: failure reasons). kChkCam alone is not a failure.
// kChkOrigin: gOrigin (+0x610, read for the previous-frame relation and the world trace) is three finite floats
// within DCS's world. The layout is the shader's, so no DLL hash sees it move: a field that is no longer a position
// leaves the struct as DCS's.
enum : uint32_t { kChkAxis = 1, kChkVp = 2, kChkFinite = 4, kChkCam = 8, kChkOrigin = 16 };
constexpr float kOriginMax = 1.0e8f;  // metres; DCS's maps lie within a few 1e6
// The failing checks by name (the log's reason).
inline std::string SelfCheckWhy(uint32_t bad) {
  std::string w;
  const auto add = [&](uint32_t bit, const char* name) {
    if (bad & bit) w += std::string(w.empty() ? "" : ", ") + name;
  };
  add(kChkFinite, "a matrix is not finite");
  add(kChkAxis, "gViewInv's axis is not a unit vector");
  add(kChkVp, "gViewProj is not gView x gProj");
  add(kChkOrigin, "gOrigin is not a position");
  return w;
}
int g_selfFailLogs = 0;
// A struct that failed the self-check is left as DCS's; the first three say why (render thread, rare).
void NoteSelfFail(uint32_t chk, int view) {
  if (g_selfFailLogs >= 3) return;
  ++g_selfFailLogs;
  Log("cockpit ipd: view %d left as DCS draws it: DCS's per-view constants are not laid out as expected (%s; check "
      "0x%x, buffer 0x%x bytes)",
      view, SelfCheckWhy(chk & ~kChkCam).c_str(), chk, kCbBytes);
}
uint32_t SelfCheck(const uint8_t* s) {
  uint32_t bad = 0;
  const uint32_t offs[] = {kOffView, kOffViewInv, kOffProj, kOffViewProj, kOffViewProjInv, kOffPrevXf, kOffPrevVP};
  for (uint32_t o : offs) {
    const M4 m = LoadM(s, o);
    for (int r = 0; r < 4; ++r)
      for (int c = 0; c < 4; ++c)
        if (!std::isfinite(m.a[r][c])) bad |= kChkFinite;
  }
  if (bad) return bad;
  const M4 vi = LoadM(s, kOffViewInv);
  const double ax = std::sqrt(vi.a[0][0] * vi.a[0][0] + vi.a[0][1] * vi.a[0][1] + vi.a[0][2] * vi.a[0][2]);
  if (!(ax >= 0.99 && ax <= 1.01)) bad |= kChkAxis;
  const M4 vp = LoadM(s, kOffViewProj);
  const M4 ref = MulM(LoadM(s, kOffView), LoadM(s, kOffProj));
  double err = 0, scale = 1;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) {
      err = std::max(err, std::fabs(vp.a[r][c] - ref.a[r][c]));
      scale = std::max(scale, std::fabs(vp.a[r][c]));
    }
  if (!(err <= 1e-4 * scale)) bad |= kChkVp;
  float og[3];
  memcpy(og, s + kOffOrigin, sizeof(og));
  for (float v : og)
    if (!std::isfinite(v) || std::fabs(v) > kOriginMax) bad |= kChkOrigin;
  float cp[3];
  memcpy(cp, s + kOffCamPos, sizeof(cp));
  const double dx = cp[0] - vi.a[3][0], dy = cp[1] - vi.a[3][1], dz = cp[2] - vi.a[3][2];
  if (!(dx * dx + dy * dy + dz * dz < 1.0)) bad |= kChkCam;
  return bad;
}

// The camera of a struct: position (gViewInv row 3) and axes (rows 0..2).
void Camera(const uint8_t* s, double C[3], double R[3][3]) {
  const M4 vi = LoadM(s, kOffViewInv);
  for (int i = 0; i < 3; ++i) {
    C[i] = vi.a[3][i];
    for (int j = 0; j < 3; ++j) R[i][j] = vi.a[i][j];
  }
}

// DCS's FOV tangents (left, right, up, down) from the struct's gProj; false
// when it is not a perspective projection.
bool StructFov(const uint8_t* s, double fov[4]) {
  const M4 p = LoadM(s, kOffProj);
  float m[16];
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) m[r * 4 + c] = static_cast<float>(p.a[r][c]);
  const Proj pr = ParseProj(m);
  if (!pr.ok) return false;
  DcsFov(pr, fov);
  return true;
}

// ---------------------------------------------------------------------------
// Eye axis (pure): unit(C1 - C0) as a constant in view 0's camera frame
// ---------------------------------------------------------------------------

struct Axis {
  static constexpr int kLearn = 120;
  double uh[3] = {};
  int n = 0;
  bool Learned() const { return n >= kLearn; }
  void Add(const double R0[3][3], const double d[3]) {
    const double len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!(len > 1e-4)) return;
    const double a = 1.0 / std::min(n + 1, kLearn);
    for (int i = 0; i < 3; ++i) {
      const double x = (d[0] * R0[i][0] + d[1] * R0[i][1] + d[2] * R0[i][2]) / len;
      uh[i] = uh[i] * (1 - a) + x * a;
    }
    ++n;
  }
  // The axis in world space for a frame whose view 0 has axes R0.
  bool World(const double R0[3][3], double out[3]) const {
    double l = 0;
    for (int j = 0; j < 3; ++j) {
      out[j] = uh[0] * R0[0][j] + uh[1] * R0[1][j] + uh[2] * R0[2][j];
      l += out[j] * out[j];
    }
    l = std::sqrt(l);
    if (!(l > 1e-6)) return false;
    for (int j = 0; j < 3; ++j) out[j] /= l;
    return true;
  }
  // Degrees between the learned axis and the camera's right axis.
  double AngleToRightDeg() const {
    const double l = std::sqrt(uh[0] * uh[0] + uh[1] * uh[1] + uh[2] * uh[2]);
    return l > 0 ? std::acos(std::clamp(uh[0] / l, -1.0, 1.0)) * 57.29577951308232 : 0.0;
  }
};
