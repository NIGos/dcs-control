// DCS's constant uploads: world-view-projections found and patched, the overlay effect's, the hook's decision
// Part of cockpit_ipd.h, included there in its place (inside its namespace); not a header of its own.

// An overlay pass's cPerView describes the view's own camera: DCS's camera of
// the view's cockpit G-buffer upload (position and axes). Anything else (an MFD
// or 2D GUI camera) is forwarded as DCS's.
bool SameCamera(const uint8_t* s, const ViewFrame& vf) {
  if (!vf.haveOrig) return false;
  double C[3], R[3][3];
  Camera(s, C, R);
  const double tol = 1e-4 * (1 + Norm3(vf.C));
  for (int i = 0; i < 3; ++i) {
    if (!(std::fabs(C[i] - vf.C[i]) <= tol)) return false;
    for (int j = 0; j < 3; ++j)
      if (!(std::fabs(R[i][j] - vf.R[i][j]) <= 1e-4)) return false;
  }
  return true;
}

// Pure: does the constant data hold a 4x4 matrix M (either storage order)
// with X = M * vp^-1 affine (column 3 = (0, 0, 0, 1)), i.e. an MVP of the
// camera vp describes? 0 none, 1 an MVP (model != identity), 2 vp itself.
// DLSS jitter (a clip-space shear) and another near / far keep column 3.
// The matrix at `off` in one storage order (0: DCS's transposed float4x4, 1:
// row-major) when it is an MVP of the camera whose inverse VP is vpi: m the
// logical matrix, x = m * vpi (affine). Pure.
// res: the worst row's cancellation residual of column 3, |x[r][3] - (0, 0, 0, 1)[r]| over the sum of the
// absolute products that make it: float rounding for a real camera matrix (~1e-7, ~1e-4 with render
// coordinates of a few km), O(1) for a window that only happens to pass the gates (a misaligned one over a
// real matrix with large entries); refused above kMvpMaxRes, and the scan keeps the best of overlapping hits.
constexpr double kMvpMaxRes = 1e-2;
bool RecogniseMvp(const uint8_t* data, UINT off, int order, const M4& vpi, double vpiMax, M4* m, M4* x,
                  double* res = nullptr) {
  *m = LoadM(data, off);
  if (order) {
    M4 t;
    for (int r = 0; r < 4; ++r)
      for (int c = 0; c < 4; ++c) t.a[r][c] = m->a[c][r];
    *m = t;
  }
  double sc = 0;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) {
      if (!std::isfinite(m->a[r][c])) return false;
      sc = std::max(sc, std::fabs(m->a[r][c]));
    }
  if (!(sc > 1e-6)) return false;
  // Column 3 of x first (16 products): it must be (0, 0, 0, 1) within 1e-3 * max(1, xs), and xs is at most
  // 4 * sc * vpiMax; most constants fail here.
  double dev = 0, worst = 0, e[4], a[4], aMax = 0;
  for (int r = 0; r < 4; ++r) {
    double v = 0;
    a[r] = 0;
    for (int k = 0; k < 4; ++k) {
      v += m->a[r][k] * vpi.a[k][3];
      a[r] += std::fabs(m->a[r][k] * vpi.a[k][3]);
    }
    e[r] = std::fabs(r == 3 ? v - 1 : v);
    dev += e[r];
    aMax = std::max(aMax, a[r]);
  }
  // (A row whose terms are all at the inverse's noise floor is measured against the largest row.)
  for (int r = 0; r < 4; ++r)
    if (e[r] > 0) worst = std::max(worst, e[r] / std::max(a[r], 1e-6 * aMax + 1e-30));
  if (!(dev <= 1e-3 * std::max(1.0, 4 * sc * vpiMax)) || !(worst <= kMvpMaxRes)) return false;
  if (res) *res = worst;
  *x = MulM(*m, vpi);
  double xs = 0;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 3; ++c) xs = std::max(xs, std::fabs(x->a[r][c]));
  if (!(xs > 1e-3) || !std::isfinite(xs)) return false;
  dev = std::fabs(x->a[0][3]) + std::fabs(x->a[1][3]) + std::fabs(x->a[2][3]) + std::fabs(x->a[3][3] - 1);
  return dev <= 1e-3 * std::max(1.0, xs);
}
inline double MaxAbs3(const M4& m) {
  double s = 0;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 3; ++c) s = std::max(s, std::fabs(m.a[r][c]));
  return s;
}

// Pure: does the constant data hold a 4x4 matrix M (either storage order)
// with X = M * vp^-1 affine (column 3 = (0, 0, 0, 1)), i.e. an MVP of the
// camera vp describes? 0 none, 1 an MVP (model != identity), 2 vp itself.
// DLSS jitter (a clip-space shear) and another near / far keep column 3.
// The whole buffer is scanned (font.fx keeps its MVP at byte 2160).
int MvpOfCamera(const uint8_t* data, UINT len, const M4& vp) {
  M4 vpi;
  if (!Inv4(vp, &vpi)) return 0;
  const double vm = MaxAbs3(vpi);
  int found = 0;
  for (UINT off = 0; off + 64 <= len && off + 64 <= kMaxSrc; off += 16) {
    for (int order = 0; order < 2; ++order) {
      M4 m, x;
      if (!RecogniseMvp(data, off, order, vpi, vm, &m, &x)) continue;
      double xs = MaxAbs3(x), id = 0;
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) id = std::max(id, std::fabs(x.a[r][c] - (r == c ? 1.0 : 0.0)));
      found = std::max(found, id <= 1e-3 * std::max(1.0, xs) ? 2 : 1);
      if (found == 2) return 2;
    }
  }
  return found;
}

// The overlay MVP gate on the model X = MVP * VP^-1 (pure). The patch
// row 3 += (-Dw, 0) * VP is exact for every affine X (sheared, rotated after a
// non-uniform scale, flat, far away: MVP' = X * T(-Dw) * VP), so the gate only
// refuses what cannot be a transform at all: a non-finite matrix or axis
// lengths outside [kMvpMinScale, kMvpMaxScale] (DCS units per model unit).
// Until 2026-10-13 it also refused axes more than 75.5 degrees apart and
// origins more than 100 km from the camera: a symbol rotated in a non-square
// indicator (R(theta) * S(1, a)) flipped between patched and DCS's camera with
// its angle, and every effect upload carried one recognised camera matrix the
// distance test refused (world-space symbology: X ~ identity, origin at the
// world origin, hundreds of km away), left at the boosted eye next to the
// patched MVP. Far origins are now only counted (kMvpFarDist).
constexpr double kMvpMinScale = 1e-7, kMvpMaxScale = 1e7, kMvpFarDist = 1e5;
struct ModelInfo {
  double len[3] = {}, maxCos = 0, dist = 0;
  bool usable = false, isFar = false;
};
ModelInfo DescribeModel(const M4& x, const double C[3]) {
  ModelInfo mi;
  double lmax = 0;
  bool finite = true;
  for (int i = 0; i < 3; ++i) {
    mi.len[i] = std::sqrt(x.a[i][0] * x.a[i][0] + x.a[i][1] * x.a[i][1] + x.a[i][2] * x.a[i][2]);
    finite = finite && std::isfinite(mi.len[i]);
    lmax = std::max(lmax, mi.len[i]);
  }
  for (int i = 0; i < 3; ++i)
    for (int j = i + 1; j < 3; ++j)
      if (mi.len[i] > 1e-3 * lmax && mi.len[j] > 1e-3 * lmax) {
        const double dot = x.a[i][0] * x.a[j][0] + x.a[i][1] * x.a[j][1] + x.a[i][2] * x.a[j][2];
        mi.maxCos = std::max(mi.maxCos, std::fabs(dot) / (mi.len[i] * mi.len[j]));
      }
  double d2 = 0;
  for (int i = 0; i < 3; ++i) {
    const double d = x.a[3][i] - C[i];
    d2 += d * d;
    finite = finite && std::isfinite(x.a[3][i]);
  }
  mi.dist = std::sqrt(d2);
  mi.usable = finite && lmax >= kMvpMinScale && lmax <= kMvpMaxScale;
  mi.isFar = mi.usable && !(mi.dist <= kMvpFarDist);
  return mi;
}
bool PlausibleModel(const M4& x, const double C[3]) { return DescribeModel(x, C).usable; }

// Pure: every MVP of the camera (vpi = its VP^-1, vm = MaxAbs3(vpi)) in
// data[0, len) (either storage order, non-overlapping), with its verdict.
// Every 16-byte offset is a candidate; overlapping candidates keep the one
// with the smallest residual (a real matrix beats a misaligned window over it,
// which can pass the gates when its entries are large: before 2026-10-13 such
// a window could be taken first and hide the real matrix behind it).
constexpr int kMvpMaxHits = 32;
struct MvpHit {
  UINT off = 0;
  int order = 0;
  bool usable = false;
  double res = 0;
  ModelInfo mi;
};
struct MvpScan {
  int patched = 0, implausible = 0, nFar = 0;  // usable (patched by ApplyMvps), refused, usable but far
  int n = 0;
  MvpHit hit[kMvpMaxHits];
};
MvpScan ScanMvps(const uint8_t* data, UINT len, const M4& vpi, double vm, const double C[3]) {
  MvpScan out;
  constexpr int kCand = 64;
  MvpHit cand[kCand];
  int nc = 0;
  for (UINT off = 0; off + 64 <= len && off + 64 <= kMaxSrc; off += 16) {
    MvpHit best;
    bool have = false;
    for (int order = 0; order < 2; ++order) {
      M4 m, x;
      double res = 0;
      if (!RecogniseMvp(data, off, order, vpi, vm, &m, &x, &res)) continue;
      if (have && !(res < best.res)) continue;
      have = true;
      best.off = off;
      best.order = order;
      best.res = res;
      best.mi = DescribeModel(x, C);
      best.usable = best.mi.usable;
    }
    if (!have) continue;
    if (nc < kCand) {
      cand[nc++] = best;
    } else {  // full (not expected): replace the worst candidate if this one is better
      int w = 0;
      for (int i = 1; i < kCand; ++i)
        if (cand[i].res > cand[w].res) w = i;
      if (best.res < cand[w].res) cand[w] = best;
    }
  }
  // Best residual first; a candidate overlapping an accepted one is dropped.
  std::sort(cand, cand + nc, [](const MvpHit& a, const MvpHit& b) { return a.res < b.res; });
  for (int i = 0; i < nc && out.n < kMvpMaxHits; ++i) {
    bool overlaps = false;
    for (int j = 0; j < out.n && !overlaps; ++j)
      overlaps = cand[i].off < out.hit[j].off + 64 && out.hit[j].off < cand[i].off + 64;
    if (overlaps) continue;
    out.hit[out.n++] = cand[i];
    if (!cand[i].usable) {
      ++out.implausible;
    } else {
      ++out.patched;
      if (cand[i].mi.isFar) ++out.nFar;
    }
  }
  std::sort(out.hit, out.hit + out.n, [](const MvpHit& a, const MvpHit& b) { return a.off < b.off; });
  return out;
}// Pure: the usable hits of `sc` (found in these very bytes) get row 3 += d,
// d = (-dw, 0) * VP; rows 0..2 keep their bits, a zero delta keeps a cell's.
void ApplyMvps(uint8_t* data, const MvpScan& sc, const M4& vp, const double dw[3]) {
  double d[4];
  for (int c = 0; c < 4; ++c) d[c] = -(dw[0] * vp.a[0][c] + dw[1] * vp.a[1][c] + dw[2] * vp.a[2][c]);
  for (int i = 0; i < sc.n; ++i) {
    const MvpHit& h = sc.hit[i];
    if (!h.usable) continue;
    M4 m = LoadM(data, h.off);
    if (h.order) {
      M4 t;
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) t.a[r][c] = m.a[c][r];
      m = t;
    }
    for (int c = 0; c < 4; ++c) AddTo(m.a[3][c], d[c]);
    if (h.order) {
      M4 t;
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) t.a[r][c] = m.a[c][r];
      m = t;
    }
    StoreM(data, h.off, m);
  }
}
// Pure: every MVP of the camera vp in data[0, len) whose model is usable gets
// MVP' = MVP * VP^-1 * T(-dw) * VP, i.e. row 3 += (-dw, 0) * VP (exact for an
// affine model; rows 0..2 keep their bits, a zero delta keeps a cell's bits).
// C: the camera (gViewInv row 3), for the far count. Patched in place.
MvpScan PatchMvps(uint8_t* data, UINT len, const M4& vp, const double dw[3], const double C[3]) {
  M4 vpi;
  if (!Inv4(vp, &vpi)) return MvpScan{};
  const MvpScan sc = ScanMvps(data, len, vpi, MaxAbs3(vpi), C);
  ApplyMvps(data, sc, vp, dw);
  return sc;
}

// Per effect buffer (identity and size), the matrices its last full scan found: the next uploads test only
// those offsets (each one verified again: a wrong entry can only miss, never patch a non-matrix); a full scan
// every kMvpRescan uploads of the buffer, and whenever a learned offset no longer holds a camera matrix
// (live 2026-10-13: ~660 effect uploads per frame, the full scan of each cost ~2 ms of render thread).
constexpr int kMvpCache = 256, kMvpRescan = 32, kMvpCacheHits = 4;
struct MvpCacheEntry {
  ID3D11Resource* res = nullptr;
  UINT len = 0;
  int n = 0, uses = 0;
  UINT off[kMvpCacheHits] = {};
  int order[kMvpCacheHits] = {};
};
MvpCacheEntry g_mvpCache[kMvpCache];
std::atomic<uint64_t> g_mvpFull{0}, g_mvpFast{0};  // full scans / cached
// The scan through the cache (render thread). Same result as ScanMvps for a buffer whose layout did not change.
MvpScan ScanMvpsCached(ID3D11Resource* r, const uint8_t* data, UINT len, const M4& vpi, double vm, const double C[3]) {
  MvpCacheEntry& e = g_mvpCache[(reinterpret_cast<uintptr_t>(r) >> 4) % kMvpCache];
  if (e.res == r && e.len == len && e.n >= 0 && (++e.uses % kMvpRescan) != 0) {
    MvpScan out;
    bool ok = true;
    for (int i = 0; i < e.n && ok; ++i) {
      M4 m, x;
      double res = 0;
      if (!RecogniseMvp(data, e.off[i], e.order[i], vpi, vm, &m, &x, &res)) {
        ok = false;
        break;
      }
      MvpHit& h = out.hit[out.n++];
      h.off = e.off[i];
      h.order = e.order[i];
      h.res = res;
      h.mi = DescribeModel(x, C);
      h.usable = h.mi.usable;
      if (!h.usable) {
        ++out.implausible;
      } else {
        ++out.patched;
        if (h.mi.isFar) ++out.nFar;
      }
    }
    if (ok) {
      g_mvpFast++;
      return out;
    }
  }
  g_mvpFull++;
  const MvpScan sc = ScanMvps(data, len, vpi, vm, C);
  e.res = r;
  e.len = len;
  e.uses = 1;
  e.n = sc.n <= kMvpCacheHits ? sc.n : -1;  // more matrices than the cache holds: always the full scan
  for (int i = 0; i < sc.n && i < kMvpCacheHits; ++i) e.off[i] = sc.hit[i].off, e.order[i] = sc.hit[i].order;
  return sc;
}

// DCS's gViewProj of view t in this frame (the store entry CapturePrev wrote),
// its inverse and MaxAbs3, computed once per view and frame (render thread).
struct OvlCam {
  uint64_t tag = 0;
  bool ok = false;
  M4 vp{}, vpi{};
  double vm = 0;
};
OvlCam g_ovlCam[4];
const OvlCam* OvlCamOf(int t) {
  const PrevStore& c = g_cur[t];
  if (!c.valid || c.tag != g_frame + 1) return nullptr;
  OvlCam& o = g_ovlCam[t];
  if (o.tag != c.tag) {
    o.tag = c.tag;
    o.vp = c.vp;
    o.ok = Inv4(c.vp, &o.vpi);
    o.vm = o.ok ? MaxAbs3(o.vpi) : 0;
  }
  return o.ok ? &o : nullptr;
}

// [Perception] CockpitTrueIpdMvpDump=N: the first N recognised matrices of
// the overlay passes' effect uploads (per load), one trace line each.
std::atomic<int> g_cfgMvpDump{0};
std::atomic<int> g_mvpDumpLeft{0};  // Configure (a new value) and ResetMvpState set it; the render thread counts down
void ResetMvpState() {
  for (OvlCam& o : g_ovlCam) o = OvlCam{};
  for (MvpCacheEntry& e : g_mvpCache) e = MvpCacheEntry{};
  g_mvpDumpLeft = std::clamp(g_cfgMvpDump.load(), 0, 2000);
}
void DumpMvps(int t, ID3D11Resource* r, UINT len, const MvpScan& sc) {
  for (int i = 0; i < sc.n && g_mvpDumpLeft.load(std::memory_order_relaxed) > 0; ++i, g_mvpDumpLeft--) {
    const MvpHit& h = sc.hit[i];
    TraceLine("mvp frame %llu v%d buf %p bytes %u off %u %s (residual %.2g): axes %.4g %.4g %.4g, max |cos| %.3f, origin %.4g from "
              "the camera: %s%s",
              static_cast<unsigned long long>(g_frame), t, static_cast<void*>(r), len, h.off,
              h.order ? "row-major" : "column-major", h.res, h.mi.len[0], h.mi.len[1], h.mi.len[2], h.mi.maxCos, h.mi.dist,
              h.usable ? "patched" : "refused (scale / not finite)", h.mi.isFar ? " (far)" : "");
  }
}

#include "ovl_cpu.h"  // R32: the symbology's camera set per record on the CPU (CockpitTrueIpdOverlayPath=cpu)

// An overlay pass's upload of a buffer that is not a learned cPerView (render
// thread): the bounded probe (reported); on the cpu path the observer of the
// record classes (nothing written); on the d3d11 path the MVP patch of a moved
// view (CockpitTrueIpdOverlayMvp). The pointer to forward: g_scratch when patched.
// The source is scanned in place; it is copied only when a matrix is patched.
const void* OvlEffectUpload(ID3D11Resource* r, UINT sub, const D3D11_BOX* box, const void* src, bool us1) {
  if (!r || !src || t_view < 0 || t_view > 3) return src;
  const int t = t_view;
  const OvlCam* cam = OvlCamOf(t);  // DCS's gViewProj of this view in this frame
  if (!cam) return src;
  const bool patchOn = g_cfgOvlMvp.load(std::memory_order_relaxed);
  if (g_ovlProbeLeft <= 0 && !patchOn && !PathCpu()) return src;
  if (sub != 0) {
    if (patchOn) g_st.mvpSub++;
    return src;
  }
  // A buffer: its ID3D11Buffer interface is the resource pointer itself (no QueryInterface / reference).
  D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
  r->GetType(&dim);
  if (dim != D3D11_RESOURCE_DIMENSION_BUFFER) return src;
  D3D11_BUFFER_DESC bd{};
  static_cast<ID3D11Buffer*>(r)->GetDesc(&bd);
  if (!(bd.BindFlags & D3D11_BIND_CONSTANT_BUFFER)) return src;
  if (box && (box->top != 0 || box->bottom != 1 || box->front != 0 || box->back != 1)) return src;
  const UINT len = box ? (box->right > box->left ? box->right - box->left : 0) : bd.ByteWidth;
  if (len < 64) return src;
  const uint8_t* s = static_cast<const uint8_t*>(src);
  if (g_ovlProbeLeft > 0) {
    --g_ovlProbeLeft;
    g_st.ovlProbe++;
    const int k = MvpOfCamera(s, std::min<UINT>(len, kMaxSrc), cam->vp);
    if (k == 1) g_st.ovlProbeMvp++;
    if (k == 2) g_st.ovlProbeVp++;
  }
  if (PathCpu()) {  // R32: DCS built these bytes with the camera we set per record; they are only observed
    if (ocpu::Installed()) ocpu::ObserveUpload(r, s, std::min<UINT>(len, kMaxSrc));
    return src;
  }
  if (!patchOn) return src;
  const Frame& f = g_f;
  ViewFrame& vf = g_f.v[t];
  if (f.off || !vf.patched || vf.failed || !NonZero(vf.dw) || !vf.haveOrig) return src;
  g_st.mvpSeen++;
  if (len > kMaxSrc) {
    g_st.mvpBig++;
    return src;
  }
  const MvpScan sc = ScanMvpsCached(r, s, len, cam->vpi, cam->vm, vf.C);
  if (g_mvpDumpLeft > 0 && sc.n) DumpMvps(t, r, len, sc);
  g_st.mvpRejMatrices += static_cast<uint64_t>(sc.implausible);
  g_st.mvpFar += static_cast<uint64_t>(sc.nFar);
  if (!sc.patched) {
    // Nothing usable: DCS's bytes. An upload with refused matrices only draws them at the boosted eye.
    (sc.implausible ? g_st.mvpImplOnly : g_st.mvpNone)++;
    if (sc.implausible) ++vf.mvpRejN;
    return src;
  }
  if (sc.implausible) g_st.mvpMixed++;  // the usable ones are patched, the refused ones left
  if (f.observe) {
    g_st.mvpObserved++;
    ++t_mvpPatchedN;
    return src;
  }
  // Not restored at the pass end (CockpitTrueIpdOverlayRestore=0, the default) for simplicity only. The reason
  // given here before R32 was wrong: DCS does not skip "unchanged" effect uploads (FX11 CheckAndUpdateCB_FX tests
  // only its dirty bit, and every setter sets it: one upload before every symbology draw, dx11backend 0x68620), so
  // restore and no-restore draw the same. The frames whose uploads dropped from ~165 were uploads that went past
  // our hooks after a d3d11 table toggle (R32 2.3 / 2.4): the reason this path can never be complete, and why the
  // cpu path replaced it. This path also moves the collimated HUD to the true eye, which de-collimates it (R32 2.6).
  if (g_cfgOvlRestore.load(std::memory_order_relaxed) &&
      !NoteRestore(r, box ? box->left : 0, box ? box->right : len, box, s, us1, true)) {
    g_st.mvpRestFull++;
    ++vf.mvpRejN;
    return src;
  }
  memcpy(g_scratch, s, len);
  ApplyMvps(g_scratch, sc, cam->vp, vf.dw);
  g_st.mvpPatched++;
  g_st.mvpMatrices += static_cast<uint64_t>(sc.patched);
  ++t_mvpPatchedN;
  ++vf.mvpN;
  return g_scratch;
}

// A cockpit-class upload of view t in a frame that is off (offNext, offMulti,
// offView0; not foreign hooks, not a refuted gPrevFrameViewProj, not observe):
// gPrevFrameViewProj / gPrevFrameTransform moved by the verified store's Dp,
// every other byte DCS's (gViewProj unchanged: Dw 0). Only for a view not
// patched in full earlier in this frame (a second cockpit pass keeps DCS's).
const void* TailOff(ID3D11Resource* r, const D3D11_BOX* box, const uint8_t* base, UINT at, UINT len, bool us1, int t) {
  Frame& f = g_f;
  ViewFrame& vf = f.v[t];
  const uint8_t* s = base + at;
  if (!f.offTail || f.observe || g_relRefuted.load(std::memory_order_relaxed) || (t_cls != kClsGb && t_cls != kClsFwd))
    return base;
  if (vf.patched && !vf.tailOff) return base;
  if (!vf.captured || !vf.storeOk || (vf.relHave && !vf.relOk) || !NonZero(vf.dpStore) || vf.failed) return base;
  if (SelfCheck(s) & ~kChkCam) return base;
  if (!NoteRestore(r, box ? box->left : 0, box ? box->right : len, box, base, us1, true)) return base;
  const double zero[3] = {0, 0, 0};
  memcpy(g_scratch, base, len);
  PatchStruct(g_scratch + at, zero, vf.dpStore);
  if (!vf.tailOff) g_st.offTail++;
  vf.tailOff = true;
  vf.patched = true;  // dw 0: EndFrame records g_prevDw 0 and the store's sent = DCS's gViewProj
  for (int i = 0; i < 3; ++i) vf.dw[i] = 0, vf.dp[i] = vf.dpStore[i];
  vf.dwReady = true;
  ++t_patchedN;
  if (t_cls == kClsGb && !g_cur[t].patched && g_cur[t].tag == g_frame + 1) {
    g_cur[t].sent = LoadM(g_scratch + at, kOffViewProj);
    g_cur[t].patched = true;
  }
  g_st.patched++;
  (t_cls == kClsGb ? g_st.gbPatched : g_st.fwdPatched)++;
  return g_scratch;
}

// UsHook / Us1Hook (render thread, DCS's context): the pointer to forward.
const void* OnUploadImpl(ID3D11Resource* r, UINT sub, const D3D11_BOX* box, const void* src, bool us1) {
  if (!src || t_cls == kClsNone) return src;
  if (!IsKnown(r)) {
    if (t_cls == kClsGb || t_cls == kClsFwd) g_st.unknownBuf++;
    if (t_cls == kClsOvl) {
      {
        bool have = false;
        for (int i = 0; i < t_ovlUpN && !have; ++i) have = t_ovlUp[i] == r;
        if (!have && t_ovlUpN < 64) t_ovlUp[t_ovlUpN++] = r;
      }
      for (int i = 0; i < g_ovlRestN; ++i)
        if (g_ovlRest[i].res == r) g_ovlRest[i].uploaded = true;
      return OvlEffectUpload(r, sub, box, src, us1);  // probe; MVPs of a moved view
    }
    return src;
  }
  g_st.uploadsSeen++;
  ++t_uploads;
  if (t_cls == kClsLight) ++t_lightUploads;  // every known struct upload of the lighting arm (LightB7True)
  if (t_cls == kClsWatch) return src;
  if (sub != 0) {
    g_st.subNz++;
    return src;
  }
  if (box && (box->top != 0 || box->bottom != 1 || box->front != 0 || box->back != 1 || box->right <= box->left)) {
    g_st.partialBox++;
    return src;
  }
  Known* k = PickKnown(r, box ? box->left : 0, box ? box->right : 0xffffffffu);
  if (!k) {
    // No learned struct of this buffer inside the box, or several and b7 does not say which one.
    (box ? g_st.partialBox : g_st.ambiguous)++;
    return src;
  }
  const uint8_t* base = static_cast<const uint8_t*>(src);
  UINT len = k->size, at = k->base;
  if (box) {
    len = box->right - box->left;
    at = k->base - box->left;
  }
  if (len > kMaxSrc || at + kCbBytes > len) {
    g_st.bigSrc++;
    return src;
  }
  const uint8_t* s = base + at;
  if (t_cls == kClsOwn || t_cls == kClsOwnFwd) return OwnUpload(r, box, base, at, len, us1);
  if (t_cls == kClsLight) {
    // Phase 2: DCS's bytes of this struct kept (the split's world draw binds them), and the upload itself
    // forwarded at the true eye: whatever DCS draws with it, also a draw that goes past the draw hooks, lights
    // the cockpit pixels from the camera their G-buffer was drawn with. Restored at the arm's end.
    LightCopy* lc = nullptr;
    for (LightCopy& l : g_lightCopy)
      if (l.res == r && l.base == k->base) lc = &l;
    if (!lc)
      for (LightCopy& l : g_lightCopy)
        if (!l.valid) {
          lc = &l;
          break;
        }
    if (!lc) lc = &g_lightCopy[1];
    lc->res = r;
    lc->base = k->base;
    lc->len = kCbBytes;
    memcpy(lc->bytes, s, kCbBytes);
    lc->valid = true;
    lc->fwdPatched = false;
    const int tl = t_view;
    if (tl < 0 || tl > 3) return src;
    const ViewFrame& vl = g_f.v[tl];
    if (g_f.off || g_f.observe || !vl.patched || vl.failed || !NonZero(vl.dw)) return src;
    if (!NoteRestore(r, box ? box->left : 0, box ? box->right : len, box, base, us1, true)) {
      g_st.restFull++;
      return src;
    }
    memcpy(g_scratch, base, len);
    PatchStruct(g_scratch + at, vl.dw, vl.dp);
    lc->fwdPatched = true;
    ++t_lightFwdN;
    g_st.lightFwd++;
    return g_scratch;
  }
  const int t = t_view;
  if (t < 0 || t > 3) return src;
  Frame& f = g_f;
  ViewFrame& vf = f.v[t];
  if (t_cls == kClsOvl) {
    // An overlay pass of a view whose G-buffer was patched (OvlBegin): the
    // view's own Dw / Dp, nothing latched, verified or recorded here.
    g_st.ovlUploads++;
    if (!SameCamera(s, vf)) {  // another camera (2D GUI, a sensor view): DCS's, not a failure
      g_st.ovlOtherCam++;
      ++t_ovlOther;
      return src;
    }
    // The cpu path leaves b7 as DCS's: a pure eye translation of the camera does not move any symbol through it
    // (line widening and the GS use gProj / gProjInv / gViewInv consistently; R32 3).
    if (PathCpu()) return src;
    if (f.off || !vf.patched || vf.failed || !NonZero(vf.dw)) return src;  // a failure at the pass end
    ++g_ovlAttempts;
    if (const uint32_t ovlChk = SelfCheck(s); ovlChk & ~kChkCam) {
      ++g_ovlFails;
      g_st.selfFail++;
      NoteSelfFail(ovlChk, t);
      return src;
    }
    if (!f.observe && !NoteRestore(r, box ? box->left : 0, box ? box->right : len, box, base, us1, true)) {
      ++g_ovlFails;
      g_st.restFull++;
      return src;
    }
    ++t_patchedN;
    if (f.observe) {
      g_st.observed++;
      return src;
    }
    memcpy(g_scratch, base, len);
    PatchStruct(g_scratch + at, vf.dw, vf.dp);
    g_st.patched++;
    g_st.ovlPatched++;
    return g_scratch;
  }
  if (!vf.haveOrig) {
    vf.haveOrig = true;
    Camera(s, vf.C, vf.R);
    vf.fovOk = StructFov(s, vf.fov);
    if (t_cls == kClsGb) CapturePrev(t, s);
    NoteDcsEye(t, vf.C);
    if (t == 0) {  // (the world trace: gOrigin of view 0's camera)
      float o[4];
      memcpy(o, s + kOffOrigin, sizeof(o));
      for (int c = 0; c < 3; ++c) g_dcsOrigin[c] = o[c];
    }
  }
  // A frame that is off: recorded for the gPrev check; when the previous frame
  // drew this view's cockpit at T(-Dw), the gPrev tail still goes out (Dw 0,
  // Dp from the verified store), so its motion vectors match what is in DLSS's
  // history (header: "a frame whose Dw is 0 with Dp != 0 patches the tail").
  if (t_capOnly) return TailOff(r, box, base, at, len, us1, t);
  if (t == 0 && !f.latched) LatchFrame(s);
  if (t == 1 && !f.verified && f.v[0].haveOrig) VerifyFrame();
  if (!f.latched) return src;
  if (f.off) return TailOff(r, box, base, at, len, us1, t);
  ComputeDw(t);
  if (!NonZero(vf.dw) && !NonZero(vf.dp)) return src;
  // R6 gate: gPrevFrameViewProj is not the previous camera of this view's eye
  // (or the store disagrees with the recorded Dw): not patched, rather than
  // patched with wrong motion vectors.
  if ((vf.relHave && !vf.relOk) || !vf.storeOk) {
    if (!vf.gated) {
      g_st.prevGate++;
      if (g_gateLogs < 5) {
        ++g_gateLogs;
        Log("cockpit ipd: frame %llu view %d not patched: %s", static_cast<unsigned long long>(g_frame), t,
            !vf.storeOk ? "the stored previous gViewProj disagrees with the recorded shift"
                        : "gPrevFrameViewProj is not the previous camera of this view's eye");
      }
    }
    vf.gated = true;
    vf.failed = true;
    return src;
  }
  const uint32_t chk = SelfCheck(s);
  if (chk & kChkCam) g_st.camFar++;
  ++g_winAttempts;
  if (chk & ~kChkCam) {
    ++g_winFails;
    g_st.selfFail++;
    NoteSelfFail(chk, t);
    vf.selfFailed = true;
    vf.failed = true;
    return src;
  }
  // DCS's bytes for the restore at the pass end; no free entry: not patched
  // (a patched buffer that cannot be restored would leak into later passes).
  if (!f.observe && !NoteRestore(r, box ? box->left : 0, box ? box->right : len, box, base, us1, true)) {
    ++g_winFails;
    g_st.restFull++;
    vf.failed = true;
    return src;
  }
  vf.patched = true;
  f.anyPatched = true;
  ++t_patchedN;
  if (!NonZero(vf.dw)) g_st.tail++;
  if (f.observe) {
    g_st.observed++;
    return src;
  }
  memcpy(g_scratch, base, len);
  if (PatchStruct(g_scratch + at, vf.dw, vf.dp) & kFXfAlt) g_st.xfAlt++;
  if (t_cls == kClsGb || t_cls == kClsFwd) {  // for the helmet models' camera switch in this pass
    HelmetSrc& hs = t_helmetSrc;
    hs.valid = true;
    hs.res = r;
    hs.at = at;
    hs.len = len;
    hs.hasBox = box != nullptr;
    if (box) hs.box = *box;
    hs.us1 = us1;
    hs.frame = g_frame;
    hs.view = t;
    memcpy(hs.dcs, base, len);
    memcpy(hs.sent, g_scratch, len);
  }
  if (t_cls == kClsGb && !g_cur[t].patched && g_cur[t].tag == g_frame + 1) {  // the gViewProj really sent
    g_cur[t].sent = LoadM(g_scratch + at, kOffViewProj);
    g_cur[t].patched = true;
  }
  g_st.patched++;
  (t_cls == kClsGb ? g_st.gbPatched : g_st.fwdPatched)++;
  return g_scratch;
}

// The pointer to forward; every upload forwarded with DCS's bytes is merged
// into the pass's restore entries (the restore never writes older bytes).
const void* OnUpload(ID3D11Resource* r, UINT sub, const D3D11_BOX* box, const void* src, bool us1) {
  const void* out = OnUploadImpl(r, sub, box, src, us1);
  if (out == src) NoteForwarded(r, sub, box, src);
  return out;
}

// UsHook / Us1Hook. Counted in g_upBusy before g_on is read, so Stop (which
// clears g_on, then drains both counts) never releases or resets state under it.
// After a fault (Active() false, g_on still set) only the restore bookkeeping
// runs: the pass end, closed on the render thread, restores DCS's latest bytes.
const void* OnUploadGuarded(ID3D11Resource* r, UINT sub, const D3D11_BOX* box, const void* src, bool us1) {
  const void* out = src;
  if (g_on.load()) {
    __try {
      if (Active())
        out = OnUpload(r, sub, box, src, us1);
      else
        NoteForwarded(r, sub, box, src);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
      g_fault = true;
      out = src;
    }
  }
  return out;
}
const void* OnUploadSeh(ID3D11Resource* r, UINT sub, const D3D11_BOX* box, const void* src, bool us1) {
  const qvbusy::Scope in(g_upBusy, PayloadLean(kPlBusy));
  return OnUploadGuarded(r, sub, box, src, us1);
}

// DCS's bytes back into every buffer that took a patched upload in this pass
// (through the context: the upload hooks forward it unchanged).
void RestoreAll() {
  State& s = g_s;
  const int n = g_restN;
  g_restN = 0;
  if (!s.ctx) return;
  for (int i = 0; i < n; ++i) {
    Restore& e = g_rest[i];
    if (e.us1 && s.ctx1)
      s.ctx1->UpdateSubresource1(e.res, e.sub, e.hasBox ? &e.box : nullptr, e.bytes, 0, 0, 0);
    else
      s.ctx->UpdateSubresource(e.res, e.sub, e.hasBox ? &e.box : nullptr, e.bytes, 0, 0);
    g_st.restored++;
  }
}
