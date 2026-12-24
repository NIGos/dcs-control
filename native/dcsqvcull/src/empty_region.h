// Empty terrain buckets, region proof (REVIEW-2 2026-12-07 §1.1 route V1). Pure code: no D3D, no hooks.
//
// empty_oracle.h proves, for ONE camera, which instancer buckets the Parse kernel can write. This header widens that
// proof to a camera REGION, so a proof computed on a worker from frame N's inputs stays valid on the render thread for
// any later frame whose camera constants lie inside the region (checked in a few hundred nanoseconds by Inside()):
//   - lodZeroPos within `move` metres of the proof's (distance / LOD band / gate / parent tests widened by `move`);
//   - every frustum plane i with |n'_i - n_i| <= e and |d'_i - d_i + (n'_i - n_i) . lodZero_proof| <= move, where
//     e = 2 sin(rot / 2): then for every point p, |f'_i(p) - f_i(p)| <= e |p - lodZero_proof| + move, which the plane
//     test adds as slack (e (dMax + rho) + move) [D: f'(p) - f(p) = (n'-n).(p - c) + (d'-d + (n'-n).c)];
//   - the sun direction within `sunEps` (euclidean) of the proof's (only the sphere radius of a non-ortho-1 camera
//     reads it: |sun.y| lower bound and |sun.xz| upper bound);
//   - origin, orthoCamera, orthoCameraDistance, instancerFactor and the realtime-lights word bit-equal.
// The block list, the block table, the instances and the static tables are NOT part of the region: the caller proves
// over a block set and requires the frame's list to be a subset of it, with every block's content unchanged.
// Everything stays as conservative as empty_oracle.h (same float slack); move = rot = sunEps = 0 gives exactly
// EvalRec's answer.
#pragma once
#include "empty_oracle.h"

namespace eregion {
using eoracle::Block;
using eoracle::Cam;
using eoracle::Lod;
using eoracle::Obj;
using eoracle::Rec;
using eoracle::Result;
using eoracle::Tables;

// A path that turns (notes/empty-items-flight.md §17): behind lodZero .. lodZero + seg it goes on in straight pieces, each from the end of the one before to `at`
// (metres from lodZero; floats, as a list carries them: the proof and the render thread's distance are of the same pieces).
constexpr int kBends = 11;
struct Bends {
  int n = 0;
  float at[kBends][3] = {};
};
inline bool Same(const Bends& a, const Bends& b) { return a.n == b.n && !memcmp(a.at, b.at, sizeof(float) * 3 * static_cast<size_t>(a.n)); }
struct Way {
  double seg[3] = {0, 0, 0};
  Bends bend;
};

struct Region {
  double move = 0;    // metres: lodZeroPos and plane offsets
  double rot = 0;     // radians: plane normals
  double sunEps = 0;  // sun direction, euclidean
  double seg[3] = {0, 0, 0};  // a path (notes/empty-items-flight.md): lodZeroPos anywhere within `move` of the segment lodZero .. lodZero + seg. Not with the frustum test
  Bends bend;                 // ... and on, in pieces: anywhere within `move` of any of them
  double originSlack = 0;     // metres: the frame's TerrainContext_Origin may differ from the proof's by this much on each axis (DCS moves it in 64 m steps with the
                              // camera). Positions relative to the origin then differ by exactly the origin's change, which cancels in every distance; what does
                              // not cancel is the GPU's rounding, bounded by padP of the largest magnitude, so the slack is added there
  double NormalEps() const { return 2.0 * std::sin(rot * 0.5); }
  bool Path() const { return seg[0] != 0 || seg[1] != 0 || seg[2] != 0 || bend.n; }
  void Along(const Way& w) {
    for (int k = 0; k < 3; ++k) seg[k] = w.seg[k];
    bend = w.bend;
  }
};

// The least distance from a point of the segment a + t d (t in [0, 1]) to the box [lo, hi]. Exact: the square is a quadratic in t between the at most
// six places where an axis enters or leaves the box's slab, and each piece's least value is found in closed form; a non-finite input gives 0.
inline double SegBoxMin(const double a[3], const double d[3], const double lo[3], const double hi[3]) {
  double cut[8] = {0, 1};
  int n = 2;
  for (int k = 0; k < 3; ++k) {
    if (!std::isfinite(a[k]) || !std::isfinite(d[k]) || !std::isfinite(lo[k]) || !std::isfinite(hi[k])) return 0;
    if (d[k] == 0) continue;
    for (const double b : {lo[k], hi[k]}) {
      const double t = (b - a[k]) / d[k];
      if (t > 0 && t < 1) cut[n++] = t;
    }
  }
  std::sort(cut, cut + n);
  auto at = [&](double t) {
    double s = 0;
    for (int k = 0; k < 3; ++k) {
      const double z = a[k] + t * d[k];
      const double e = z < lo[k] ? lo[k] - z : (z > hi[k] ? z - hi[k] : 0.0);
      s += e * e;
    }
    return s;
  };
  double best = (std::min)(at(0), at(1));
  for (int i = 0; i + 1 < n; ++i) {
    const double t0 = cut[i], t1 = cut[i + 1];
    if (!(t1 > t0)) continue;
    const double m = 0.5 * (t0 + t1);  // which side of each slab the piece lies on
    double A = 0, B = 0;                // the square is sum (c + t d)^2 over the axes outside: A t^2 + 2 B t + C
    for (int k = 0; k < 3; ++k) {
      const double z = a[k] + m * d[k];
      if (z < lo[k]) A += d[k] * d[k], B += (a[k] - lo[k]) * d[k];
      else if (z > hi[k]) A += d[k] * d[k], B += (a[k] - hi[k]) * d[k];
    }
    best = (std::min)(best, (std::min)(at(t0), at(t1)));
    if (A > 0) {
      const double t = -B / A;
      if (t > t0 && t < t1) best = (std::min)(best, at(t));
    }
  }
  return std::sqrt((std::max)(best, 0.0));
}

// ... and over all pieces of a path.
inline double WayBoxMin(const double a[3], const double seg[3], const Bends& bend, const double lo[3], const double hi[3]) {
  double best = SegBoxMin(a, seg, lo, hi), from[3] = {a[0] + seg[0], a[1] + seg[1], a[2] + seg[2]};
  for (int i = 0; i < bend.n && best > 0; ++i) {
    double d[3];
    for (int k = 0; k < 3; ++k) d[k] = a[k] + bend.at[i][k] - from[k];
    best = (std::min)(best, SegBoxMin(from, d, lo, hi));
    for (int k = 0; k < 3; ++k) from[k] = a[k] + bend.at[i][k];
  }
  return best;
}

// Which tests may prove a bucket impossible (the ablations of the offline study; the live proof uses all).
struct Tests {
  bool frustum = true;
  bool gate = true;
};

// empty_oracle.h EvalRec with the region's slack. Same structure, comment per difference.
template <class Out>
inline void EvalRecRegion(const Tables& t, const Cam& c, const Region& g, const Block& blk, const Rec& r, Out& out,
                          Tests use = {}) {
  ++out.recs;
  if (r.type < 0 || static_cast<size_t>(r.type) >= t.nObj) return;
  const Obj& o = t.obj[r.type];
  if (c.rtLights != 0 && o.lightIndex >= 0) return;  // Inside() requires the same rtLights word
  if (r.bad || !std::isfinite(c.factor) || c.factor <= 0) {
    ++out.recsPassed;
    eoracle::MarkAllLods(t, r.type, out);
    if (o.subCount > 0) out.MarkParent(r.type);
    return;
  }
  double lo[3], hi[3], mag = 0;
  for (int k = 0; k < 3; ++k) {
    double reach = std::fabs(g.seg[k]);
    for (int i = 0; i < g.bend.n; ++i) reach = (std::max)(reach, std::fabs(static_cast<double>(g.bend.at[i][k])));
    const double rel = static_cast<double>(blk.pos[k]) - c.origin[k];
    lo[k] = r.pMin[k] + rel, hi[k] = r.pMax[k] + rel;
    mag = (std::max)(mag, std::fabs(static_cast<double>(blk.pos[k])) + std::fabs(c.origin[k]) +
                              (std::max)(std::fabs(static_cast<double>(r.pMin[k])), std::fabs(static_cast<double>(r.pMax[k]))) +
                              std::fabs(c.lodZero[k]) + reach + g.move + 2 * g.originSlack);
  }
  const double padP = mag * 4e-7 + 1e-4;
  for (int k = 0; k < 3; ++k) lo[k] -= padP, hi[k] += padP;
  double dMin, dMax;
  if (c.ortho == 1) {
    dMin = dMax = c.orthoDist;  // constant: lodZeroPos is not read
  } else {
    double n2 = 0, f2 = 0;
    for (int k = 0; k < 3; ++k) {
      const double z = c.lodZero[k];
      const double dn = z < lo[k] ? lo[k] - z : (z > hi[k] ? z - hi[k] : 0.0);
      const double df = (std::max)(std::fabs(z - lo[k]), std::fabs(z - hi[k]));
      n2 += dn * dn, f2 += df * df;
    }
    dMin = std::sqrt(n2), dMax = std::sqrt(f2);
    if (g.Path()) {  // the path: the least distance over the segment; the farthest is at one of its ends (the distance to a far corner is convex)
      const double a[3] = {c.lodZero[0], c.lodZero[1], c.lodZero[2]};
      dMin = (std::min)(dMin, WayBoxMin(a, g.seg, g.bend, lo, hi));
      for (int i = -1; i < g.bend.n; ++i) {  // each piece's end
        double e2 = 0;
        for (int k = 0; k < 3; ++k) {
          const double z = c.lodZero[k] + (i < 0 ? g.seg[k] : static_cast<double>(g.bend.at[i][k]));
          const double df = (std::max)(std::fabs(z - lo[k]), std::fabs(z - hi[k]));
          e2 += df * df;
        }
        dMax = (std::max)(dMax, std::sqrt(e2));
      }
      if (!std::isfinite(dMin) || !std::isfinite(dMax)) dMin = 0, dMax = HUGE_VAL;
    }
    // region: lodZeroPos moves by at most `move` (triangle inequality)
    dMin = (std::max)(dMin - g.move, 0.0), dMax += g.move;
  }
  // lever arm of a plane rotation about the proof's lodZeroPos: the farthest pivot corner (before the move slack)
  double lever = 0;
  for (int k = 0; k < 3; ++k) {
    const double z = c.lodZero[k];
    const double df = (std::max)(std::fabs(z - lo[k]), std::fabs(z - hi[k]));
    lever += df * df;
  }
  lever = std::sqrt(lever);
  dMin = dMin * (1 - eoracle::kRel) - eoracle::kAbs, dMax = dMax * (1 + eoracle::kRel) + eoracle::kAbs;
  const double f = c.factor;
  const double sLo = r.sMin, sHi = r.sMax;
  if (use.gate) {
    auto gateAt = [&](double s) { return o.distOff * (std::max)(s, 1.0) + s * o.lodsMaxFar * f; };
    double gMax = (std::max)(gateAt(sLo), gateAt(sHi));
    if (sLo < 1 && sHi > 1) gMax = (std::max)(gMax, gateAt(1.0));
    if (std::isfinite(gMax) && gMax + std::fabs(gMax) * eoracle::kRel + eoracle::kAbs < dMin) return;
  }
  double R;
  if (c.ortho == 1) R = std::fabs(static_cast<double>(o.bs[3]));
  else {
    // region: |sun.y| >= |sun0.y| - eps, |sun.xz| <= |sun0.xz| + eps (an upper bound of the radius)
    const double sy = (std::max)(std::fabs(static_cast<double>(c.sun[1])) - g.sunEps, 0.2);
    const double a = std::fabs(o.maxY / sy);
    const double sxz = std::sqrt(static_cast<double>(c.sun[0]) * c.sun[0] + static_cast<double>(c.sun[2]) * c.sun[2]) + g.sunEps;
    R = (std::max)(a * sxz, static_cast<double>(o.bs[3]));
  }
  const double rMax = (std::max)(sHi * R, sLo * R);
  const double rho = std::fabs(o.bs[0]) * sHi + std::fabs(o.bs[1]) * sHi + std::fabs(o.bs[2]) * r.zMax;
  if (use.frustum && !g.Path() && std::isfinite(rMax) && std::isfinite(rho)) {  // a path proves nothing by the view
    const double e = g.NormalEps();
    for (int i = 0; i < 6; ++i) {
      const float* P = c.planes[i];
      double m = P[3], scale = std::fabs(P[3]);
      for (int k = 0; k < 3; ++k) {
        m += (std::max)(P[k] * lo[k], P[k] * hi[k]);
        scale += std::fabs(P[k]) * (std::max)(std::fabs(lo[k]), std::fabs(hi[k]));
      }
      const double pn = std::sqrt(static_cast<double>(P[0]) * P[0] + static_cast<double>(P[1]) * P[1] + static_cast<double>(P[2]) * P[2]);
      m += pn * rho;
      // region: any plane inside the region moves the test value of any point by <= e |p - c| + move; the sphere
      // centre lies within rho of a pivot
      m += e * (lever + rho) + g.move;
      if (std::isfinite(m) && m + rMax + scale * eoracle::kRel + pn * rMax * eoracle::kRel + eoracle::kAbs * (1 + pn) < 0) return;
    }
  }
  ++out.recsPassed;
  const double cLo = (std::min)((std::max)(sLo, 1e-4), 1.0) * f, cHi = (std::min)((std::max)(sHi, 1e-4), 1.0) * f;
  const double qMin = (std::max)(dMin, 0.0) / cHi * (1 - eoracle::kRel) - 1e-6, qMax = dMax / cLo * (1 + eoracle::kRel) + 1e-6;
  const uint32_t opts = r.optOr | 2u | static_cast<uint32_t>(o.modelOptions);
  const bool mod8 = (o.modelOptions & 8) != 0;
  const bool canNo8 = r.anyNo8 && !mod8, can8 = r.any8 || mod8;
  const int n = (std::min)(o.lodCount, eoracle::kMaxLods);
  for (int l = 0; l < n; ++l) {
    const int64_t li = static_cast<int64_t>(o.lodStart) + l;
    if (li < 0 || static_cast<size_t>(li) >= t.nLod) continue;
    const Lod& L = t.lod[li];
    ++out.lodTests;
    if ((opts & static_cast<uint32_t>(L.mask)) == 0) continue;
    const double hiD = L.d[3];
    bool ok = false;
    if (canNo8 && qMax > L.d[0] && qMin < hiD) ok = true;
    if (can8 && L.last != 0 && qMax > 0.0 && qMin < hiD) ok = true;
    if (!std::isfinite(hiD) || !std::isfinite(L.d[0])) ok = true;
    if (ok) out.Mark(L.iFragment);
  }
  if (o.subCount > 0) {
    const double rq = static_cast<double>(o.objRadius) / cLo;
    const double rqMin = static_cast<double>(o.objRadius) / cHi;
    const double qq = qMin - (std::max)(rq, rqMin);
    if (!std::isfinite(qq) || !(qq - std::fabs(qq) * eoracle::kRel - eoracle::kAbs >= o.subMaxDist)) out.MarkParent(r.type);
  }
}

// Render thread: is the frame's camera `now` inside the region of the proof's camera `p`? A few dozen flops.
inline bool Inside(const Cam& p, const Cam& now, const Region& g) {
  if (now.ortho != p.ortho || now.rtLights != p.rtLights) return false;
  if (memcmp(&now.orthoDist, &p.orthoDist, 4) || memcmp(&now.factor, &p.factor, 4) || memcmp(now.origin, p.origin, 12))
    return false;
  double d2 = 0, s2 = 0;
  for (int k = 0; k < 3; ++k) {
    const double dz = static_cast<double>(now.lodZero[k]) - p.lodZero[k];
    const double ds = static_cast<double>(now.sun[k]) - p.sun[k];
    d2 += dz * dz, s2 += ds * ds;
  }
  if (!(d2 <= g.move * g.move) || !(s2 <= g.sunEps * g.sunEps)) return false;
  const double e = g.NormalEps();
  for (int i = 0; i < 6; ++i) {
    double dn2 = 0, dot = 0;
    for (int k = 0; k < 3; ++k) {
      const double dn = static_cast<double>(now.planes[i][k]) - p.planes[i][k];
      dn2 += dn * dn, dot += dn * p.lodZero[k];
    }
    if (!(dn2 <= e * e)) return false;
    const double dd = static_cast<double>(now.planes[i][3]) - p.planes[i][3] + dot;
    if (!(std::fabs(dd) <= g.move)) return false;
  }
  return true;
}

}  // namespace eregion
