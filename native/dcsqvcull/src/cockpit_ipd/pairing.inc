// The layer's records paired with the frame DCS renders (pure)
// Part of cockpit_ipd.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Pairing the layer's records with the frame DCS renders (pure)
// ---------------------------------------------------------------------------

struct Rec {
  int64_t displayTime = 0;
  uint32_t flags = 0, frame = 0;
  float scale = 1, base = 0, rendered = 0;
  float line[3] = {};  // BoostOut.eyeLine; 0: the views are the runtime's, the engine learns the line (Axis)
  float seen[3] = {};  // and the line between the places DCS draws from (placesLine)
  bool HasLine() const {
    return std::fabs(line[0] * line[0] + line[1] * line[1] + line[2] * line[2] - 1.0f) < 0.01f;  // (false for NaN)
  }
};
inline Rec FromBoost(const psh::BoostOut& b) {
  Rec r;
  r.displayTime = b.displayTime;
  r.flags = b.flags;
  r.frame = b.frame;
  r.scale = b.scale;
  r.base = b.baseIpdM;
  r.rendered = b.renderedIpdM;
  for (int i = 0; i < 3; ++i) r.line[i] = b.eyeLine[i];
  r.seen[1] = b.placesLine[0], r.seen[2] = b.placesLine[1];
  r.seen[0] = std::sqrt(std::max(0.0f, 1 - r.seen[1] * r.seen[1] - r.seen[2] * r.seen[2]));
  return r;
}
// Per-eye shift (metres) the record's views carry; 0 when nothing was applied.
inline double RecH(const Rec& r) {
  if (!(r.flags & psh::boost_flags::enabled) || !(r.flags & psh::boost_flags::applied)) return 0;
  if (!(std::fabs(r.scale - 1.0f) >= 1e-3f)) return 0;
  const double h = (static_cast<double>(r.rendered) - static_cast<double>(r.base)) / 2;
  return std::isfinite(h) ? h : 0.0;
}
// The eye distance DCS renders that record's views with (metres).
inline double RecIpd(const Rec& r) { return RecH(r) != 0 ? r.rendered : r.base; }

struct GazeRec {
  int64_t displayTime = 0;
  float fov[4] = {};
};
struct GazeRing {
  static constexpr int kN = 16;
  GazeRec r[kN];
  int n = 0, head = 0;
  const GazeRec& At(int back) const { return r[(head - 1 - back + 2 * kN) % kN]; }
  void Push(const GazeRec& g) {
    if (n && At(0).displayTime == g.displayTime) return;
    r[head] = g;
    head = (head + 1) % kN;
    if (n < kN) ++n;
  }
};

enum Path : int { kPathNone = 0, kPathSame = 1, kPathFov = 2, kPathLag = 3, kPathTest = 4 };
const char* const kPathNames[5] = {"none", "same", "fov", "lag", "test"};

struct Matcher {
  static constexpr int kRing = 16, kLags = 3, kStaleFrames = 30;
  Rec ring[kRing];
  int count = 0, head = 0;
  uint64_t lastPushDcs = 0;
  uint64_t pushes = 0, latchedPushes = 0;  // records pushed; the count at the previous latch
  int dry = 0;                              // consecutive latches without a new record
  uint64_t drys = 0;                        // diagnostics
  bool latchedAny = false;
  uint32_t latchedFrame = 0;
  // Record / latch phase. The layer writes one record per xrLocateViews, DCS
  // locates frame k + 1 on another thread while frame k renders, so record
  // k + 1 sometimes lands before latch k: that latch sees two new records,
  // the next one none (live 2026-10-13: boost reads == frames, dry 143 =
  // one double + one empty latch each). `ahead`: how many records the newest
  // is ahead of this frame's own one beyond the learned lag (+1 after such an
  // early record, back to 0 at the empty latch that follows; -1 when a record
  // is late). A latch without a new record is served from the ring (the
  // record the phase names) for up to kCarryMax consecutive latches beyond the
  // lag; only then is it dry (h 0: the layer stopped writing).
  static constexpr int kCarryMax = 2;
  int ahead = 0, aheadAge = 0;
  uint64_t lastLatchDcs = ~0ull;
  uint64_t carried = 0, carriedLate = 0, early = 0, resyncs = 0;  // diagnostics
  bool Dry() const { return dry > lag + kCarryMax; }
  int lag = 0;
  int better[kLags] = {};
  bool fault = false;
  int bad = 0, good = 0;
  double bias = 0, kEst = 1;
  int biasN = 0, kN = 0;
  // diagnostics
  uint64_t paths[5] = {}, switches = 0, faults = 0, verifies = 0, ambs = 0;
  double residSum = 0, residMax = 0;
  uint64_t residN = 0;

  const Rec& At(int back) const { return ring[(head - 1 - back + 2 * kRing) % kRing]; }
  // A new record (render thread); false when it is the newest one already.
  bool Push(const Rec& r, uint64_t dcsFrame) {
    if (count && At(0).frame == r.frame && At(0).displayTime == r.displayTime) return false;
    ring[head] = r;
    head = (head + 1) % kRing;
    if (count < kRing) ++count;
    lastPushDcs = dcsFrame;
    ++pushes;
    return true;
  }
  bool Stale(uint64_t dcsFrame) const { return !count || dcsFrame - lastPushDcs >= static_cast<uint64_t>(kStaleFrames); }
  // k: DCS units per metre (1 unless the learned estimate is more than 1 % off).
  double K() const { return kN >= 30 && std::fabs(kEst - 1) > 0.01 ? kEst : 1.0; }
  bool KBad() const { return kN >= 30 && std::fabs(kEst - 1) > 0.05; }

  // A lag-path pick whose plausible records (the learned lag and its
  // neighbours) differ by more than this in h is not used as the frame's h.
  static constexpr double kAmbH = 2e-3;
  // The |C1 - C0| verification picks a record only within this residual and
  // this margin over any record with another eye distance.
  static constexpr double kVerTol = 1.5e-3, kVerMargin = 1e-3;

  struct LatchOut {
    double h = 0;
    int path = kPathNone;
    bool stale = true, any = false;
    bool dry = false;  // stale because no new record came for more latches than the lag and the carry cover
    // No new record at this latch: served from the ring by the record / latch phase (carried), or
    // the frame's own record has not arrived yet and the newest one stands in (late, approximate).
    bool carried = false, late = false;
    int ahead = 0;  // the phase this latch used (Matcher::ahead)
    int pick = 0;   // the record used (back index from the newest)
    // Lag path across a scale step: h is the smallest plausible shift (hLow),
    // not the lag's record; view 1's verification picks the record (VerifiedH).
    bool ambiguous = false;
    double hLow = 0, hSpread = 0, hLo = 0, hHi = 0;  // hLo..hHi: the plausible records' h
    Rec rec;
    Rec lagRec[kLags];
    bool lagOk[kLags] = {};
    // R77: the ambiguity window's records (pick - 1 .. pick + 1), also candidates of VerifiedH: with lag + ahead
    // >= 2 they lie past lagRec.
    Rec ambRec[3];
    int ambN = 0;
  };

  // The FOV fingerprint: the boost record (back index) whose displayTime is
  // the one of the gaze record matching view 0's FOV decisively; -1 if none.
  int FovPick(const GazeRing& g, const double fov[4]) const {
    int best = -1;
    double bestD = 1e9, second = 1e9;
    for (int i = 0; i < g.n; ++i) {
      double d = 0;
      for (int k = 0; k < 4; ++k) d = std::max(d, std::fabs(static_cast<double>(g.At(i).fov[k]) - fov[k]));
      if (d < bestD) {
        second = bestD;
        bestD = d;
        best = i;
      } else if (d < second) {
        second = d;
      }
    }
    if (best < 0 || bestD > 0.004 || second - bestD < 0.002) return -1;
    const int64_t dt = g.At(best).displayTime;
    for (int b = 0; b < count; ++b)
      if (At(b).displayTime == dt) return b;
    return -1;
  }

  // Once per DCS frame, at view 0's cockpit upload.
  LatchOut Latch(uint64_t dcsFrame, const GazeRing* gaze, const double* fov) {
    LatchOut o;
    o.stale = Stale(dcsFrame);
    if (!count) return o;
    for (int L = 0; L < kLags; ++L) {
      o.lagOk[L] = L < count;
      if (o.lagOk[L]) o.lagRec[L] = At(L);
    }
    const uint64_t n = pushes - latchedPushes;
    latchedPushes = pushes;
    // The phase only means something between latches of consecutive frames
    // (external views, menus and loading have no cockpit latch).
    const bool consecutive = latchedAny && lastLatchDcs + 1 == dcsFrame;
    lastLatchDcs = dcsFrame;
    if (o.stale) {
      ahead = aheadAge = 0;
      return o;
    }
    // The layer writes one record per xrLocateViews (also with Depth boost
    // switched off in flight: then with h 0), so each DCS frame brings one.
    // A latch without a new record is served from the ring while the phase
    // explains it (an early record of the previous latch, or the learned lag
    // covers it); beyond kCarryMax more latches the poses are not described
    // (the layer stopped writing): h 0, and no verification on it.
    dry = n ? 0 : dry + 1;
    if (!consecutive) {
      ahead = aheadAge = 0;
    } else {
      ahead += static_cast<int>(std::min<uint64_t>(n, 8)) - 1;
      ahead = std::clamp(ahead, -(kCarryMax + kLags), kLags - 1);
      if (ahead > 0 && n >= 2) ++early;
      // A phase that does not come back within 3 latches is not a one-off
      // early / late record: the lag learning owns systematic offsets.
      aheadAge = ahead ? aheadAge + 1 : 0;
      if (aheadAge > 3) {
        ahead = aheadAge = 0;
        ++resyncs;
      }
    }
    if (Dry()) {
      o.stale = o.dry = true;
      bad = 0;  // a pairing fault needs consecutive verified frames
      ahead = aheadAge = 0;
      ++drys;
      return o;
    }
    o.ahead = ahead;
    // The records as this frame sees them: lagRec[L] is the record L behind
    // this frame's own (the newest shifted by the phase); a record that has
    // not arrived yet is not available (no verification against it).
    for (int L = 0; L < kLags; ++L) {
      const int b = L + ahead;
      o.lagOk[L] = b >= 0 && b < count;
      o.lagRec[L] = o.lagOk[L] ? At(b) : Rec{};
    }
    if (!n) {
      o.carried = true;
      o.late = lag + ahead < 0;
      ++(o.late ? carriedLate : carried);
    }
    o.any = true;
    // Candidates: records newer than the previous latch, plus the newest and
    // every record a learnable lag could pick (0..kLags-1 behind the newest).
    int nc = 0;
    for (int b = 0; b < count; ++b) {
      if (latchedAny && static_cast<int32_t>(At(b).frame - latchedFrame) <= 0) break;
      ++nc;
    }
    nc = std::max(nc, std::min(count, kLags));
    bool same = true;
    const double ipd0 = RecIpd(At(0));
    const bool h0 = RecH(At(0)) != 0;
    for (int b = 1; b < nc && same; ++b)
      if (std::fabs(RecIpd(At(b)) - ipd0) > 0.05e-3 || (RecH(At(b)) != 0) != h0) same = false;
    int pick = 0;
    if (same) {
      o.path = kPathSame;
      pick = std::clamp(lag + ahead, 0, std::min(count, kLags) - 1);  // all candidates agree: the frame's own
    } else {
      const int f = gaze && fov ? FovPick(*gaze, fov) : -1;
      if (f >= 0) {
        pick = f;
        o.path = kPathFov;
      } else {
        pick = std::clamp(lag + ahead, 0, count - 1);  // late (lag + ahead < 0): the newest stands in
        o.path = kPathLag;
        // The lag is a timing estimate, and DCS's frame vs the layer's write
        // jitters by a record: across a scale step (Depth boost's cockpit
        // return drops ~25 mm of eye distance in one record) the lag's record
        // and its neighbour can differ by the whole step, and a wrong pick
        // moves all four views' cockpit by it for that frame (live
        // 2026-10-13: resid max 25.5 mm = one full step at the current lag).
        // Such a frame is not patched with the pick: view 0 (latched here,
        // before any other camera of the frame exists) gets the smallest
        // plausible shift, views 1-3 the record view 1's |C1 - C0| verifies
        // (VerifiedH). Why the smallest shift for view 0 and not the pick or
        // none: with plausible shifts a <= b, applying a errs by 0 or b - a,
        // only ever towards DCS's (boosted) camera, never past the true eye;
        // the pick errs by 0 or b - a in either direction (an over-correction
        // is the visible inward jerk); no patch errs by a or b. With an
        // unboosted candidate (the cockpit return, a = 0) it is no patch: the
        // cockpit at the boosted eye for that frame in view 0 only. The cost:
        // view 0 (left periphery) can differ from view 2 (left focus) by
        // b - a for one frame at the focus inset's edge, against all four
        // views off by b - a with a wrong pick.
        // R77: the window is the pick's neighbours in the ring; it was capped at back index kLags - 1, so with
        // lag + ahead >= 2 the older neighbour (and from 3 on the pick itself) was left out and a step there was
        // not seen as ambiguous.
        double lo = 1e9, hi = -1e9;
        const int b1 = std::min(count - 1, pick + 1);
        for (int b = std::max(0, pick - 1); b <= b1; ++b) {
          const double h = RecH(At(b));
          lo = std::min(lo, h);
          hi = std::max(hi, h);
          if (o.ambN < 3) o.ambRec[o.ambN++] = At(b);
        }
        o.hSpread = hi - lo;
        o.hLo = lo;
        o.hHi = hi;
        if (o.hSpread > kAmbH) {
          o.ambiguous = true;
          o.hLow = lo >= 0 ? lo : hi <= 0 ? hi : 0.0;
          ++ambs;
        }
      }
    }
    latchedAny = true;
    latchedFrame = At(0).frame;
    o.pick = pick;
    o.rec = At(pick);
    o.h = fault ? 0.0 : o.ambiguous ? o.hLow : RecH(o.rec);
    paths[o.path]++;
    return o;
  }

  // The record whose eye distance (plus the learned bias) is the measured separation of the frame's eyes (sep,
  // DCS units, measured before the frame renders), among the newest records a lag and the carry can reach: within
  // tol, and every record with another eye distance (by more than margin) at least margin worse. -1: none.
  int MeasuredPick(double sep, double tol, double margin) const {
    if (!(sep > 0) || !count) return -1;
    const double meas = sep / K();
    const int n = std::min(count, kLags + kCarryMax + 1);
    int best = -1;
    double rb = 1e9;
    for (int b = 0; b < n; ++b) {
      const double r = std::fabs(meas - (RecIpd(At(b)) + bias));
      if (r < rb) rb = r, best = b;
    }
    if (best < 0 || !(rb <= tol)) return -1;
    const double ipdBest = RecIpd(At(best));
    for (int b = 0; b < n; ++b)
      if (std::fabs(RecIpd(At(b)) - ipdBest) > margin && !(std::fabs(meas - (RecIpd(At(b)) + bias)) >= rb + margin))
        return -1;
    return best;
  }

  // An ambiguous latch, at view 1's first upload (before Verify): the h of
  // the record (0..kLags-1 behind the latch's newest) whose eye distance the
  // measured |C1 - C0| (DCS units) matches within kVerTol, kVerMargin better
  // than every record with another eye distance. False when none does.
  bool VerifiedH(double sep, const LatchOut& lo, double* h) const {
    if (lo.stale || !lo.ambiguous || !(sep > 0)) return false;
    const double meas = sep / K();
    // R77: the lag records and the ambiguity window's (which a lag + ahead >= 2 puts past them)
    constexpr int kCand = kLags + 3;
    const Rec* cand[kCand] = {};
    int nc = 0;
    for (int L = 0; L < kLags; ++L)
      if (lo.lagOk[L]) cand[nc++] = &lo.lagRec[L];
    for (int k = 0; k < lo.ambN && k < 3; ++k) cand[nc++] = &lo.ambRec[k];
    double res[kCand];
    int best = -1;
    for (int i = 0; i < nc; ++i) {
      res[i] = std::fabs(meas - (RecIpd(*cand[i]) + bias));
      if (best < 0 || res[i] < res[best]) best = i;
    }
    if (best < 0 || !(res[best] <= kVerTol)) return false;
    const double ipdBest = RecIpd(*cand[best]);
    for (int i = 0; i < nc; ++i)
      if (i != best && std::fabs(RecIpd(*cand[i]) - ipdBest) > 0.5e-3 && !(res[i] >= res[best] + kVerMargin))
        return false;
    *h = RecH(*cand[best]);
    return true;
  }

  // Once per DCS frame at view 1: the measured eye separation (DCS units).
  void Verify(double sep, const LatchOut& lo) {
    if (lo.stale || !lo.lagOk[0] || !(sep > 0)) return;  // a stale or dry latch describes no record
    ++verifies;
    bool allPlain = true;
    for (int L = 0; L < kLags; ++L)
      if (lo.lagOk[L] && (RecH(lo.lagRec[L]) != 0 || !(lo.lagRec[L].base > 0) ||
                          std::fabs(lo.lagRec[L].base - lo.lagRec[0].base) > 1e-6f))
        allPlain = false;
    if (allPlain) {  // nothing applied around this frame: k and the bias
      const double a = 1.0 / std::min(kN + 1, 64);
      kEst = kEst * (1 - a) + sep / lo.lagRec[0].base * a;
      ++kN;
      const double b = 1.0 / std::min(biasN + 1, 64);
      bias = bias * (1 - b) + (sep / K() - lo.lagRec[0].base) * b;
      ++biasN;
    }
    const double meas = sep / K();
    double res[kLags];
    int best = -1;
    double lo_ = 1e9, hi = -1e9;
    for (int L = 0; L < kLags; ++L) {
      res[L] = 1e9;
      if (!lo.lagOk[L]) continue;
      const double ipd = RecIpd(lo.lagRec[L]);
      res[L] = std::fabs(meas - (ipd + bias));
      lo_ = std::min(lo_, ipd);
      hi = std::max(hi, ipd);
      if (best < 0 || res[L] < res[best]) best = L;
    }
    if (best < 0) return;
    const int cur = std::min(lag, kLags - 1);
    const double rc = lo.lagOk[cur] ? res[cur] : res[best];
    residSum += rc * 1e3;
    residMax = std::max(residMax, rc * 1e3);
    ++residN;
    const bool changing = hi - lo_ > 0.3e-3;
    if (changing) {
      if (best != cur && res[best] + 0.3e-3 < rc) {
        for (int L = 0; L < kLags; ++L)
          if (L != best) better[L] = 0;
        if (++better[best] >= 3) {
          lag = best;
          ++switches;
          for (int& x : better) x = 0;
        }
      } else {
        for (int& x : better) x = 0;
      }
    }
    if (!fault) {
      bad = res[best] > 3e-3 ? bad + 1 : 0;
      if (bad >= 10) {
        fault = true;
        good = 0;
        ++faults;
      }
    } else {
      good = rc < 0.5e-3 ? good + 1 : 0;
      if (good >= 60) {
        fault = false;
        bad = 0;
      }
    }
  }
};
