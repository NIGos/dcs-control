// The line between the eyes as the layer sends it, and the record it belongs to (pure)
// Part of cockpit_ipd.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// "Fast head-turn compensation" (docs/EDGE_LEAD.md): DCS draws with views that are turned ahead,
// another turn in every frame, while the eyes stay where they are. So the line
// between them is no constant in view 0's axes any more and cannot be learnt
// (Axis): the layer sends it with each record. It then matters which record is
// the frame's, also while the eye distance does not change (Matcher tells
// records apart by it): the eyes as measured in the frame say so.
// ---------------------------------------------------------------------------

// A record's line in world space (view 0's rows: right, up, forward).
inline void LineWorld(const float line[3], const double R0[3][3], double out[3]) {
  for (int j = 0; j < 3; ++j)
    out[j] = double(line[0]) * R0[0][j] + double(line[1]) * R0[1][j] - double(line[2]) * R0[2][j];
}

struct LinePick {
  static constexpr int kN = Matcher::kLags + Matcher::kCarryMax + 1;  // as far back as Matcher looks
  // Another record is taken only if it moves the cockpit by more than this, and none that is further off than kFar
  // (radians): then the measured eyes are no record's.
  static constexpr double kMoveM = 0.02e-3, kFar = 0.0175;
  int n = 0, used = -1;
  Rec rec[kN];

  bool Has() const { return used >= 0; }
  const Rec& Used() const { return rec[used]; }
  // The newest records and the one the matcher took; none without a line in it.
  void Take(const Matcher& m, int back) {
    n = 0;
    used = -1;
    if (back < 0 || back >= m.count || !m.At(back).HasLine()) return;
    for (; n < kN && n < m.count; ++n) rec[n] = m.At(n);
    used = std::min(back, n - 1);
  }
  // The record whose line the measured one (between the eyes in world space, whichever way round) lies along, for a
  // shift of h metres; -1: the one in use is as good.
  int Better(const double R0[3][3], const double eyes[3], double h) const {
    const double len = std::sqrt(eyes[0] * eyes[0] + eyes[1] * eyes[1] + eyes[2] * eyes[2]);
    if (!Has() || !(len > 1e-4)) return -1;
    double off[kN];
    int best = -1;
    for (int b = 0; b < n; ++b) {
      off[b] = 1e9;
      if (!rec[b].HasLine()) continue;
      double u[3];
      LineWorld(rec[b].seen, R0, u);
      const double sg = u[0] * eyes[0] + u[1] * eyes[1] + u[2] * eyes[2] < 0 ? -1.0 : 1.0;
      double d = 0;
      for (int j = 0; j < 3; ++j) d += (sg * eyes[j] / len - u[j]) * (sg * eyes[j] / len - u[j]);
      off[b] = std::sqrt(d);  // radians
      if (best < 0 || off[b] < off[best]) best = b;
    }
    if (best < 0 || best == used || off[best] > kFar || (off[used] - off[best]) * std::fabs(h) < kMoveM) return -1;
    return best;
  }
};
