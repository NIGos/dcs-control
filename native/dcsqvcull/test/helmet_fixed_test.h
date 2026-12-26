// helmet_fixed.h: which helmet symbols stand still on the aircraft. Every symbol of a pretend IHADSS gets the matrix DCS
// gives it (the display's axes, its place on the plane 1 m ahead); the head looks around as a pilot's does.
#pragma once

namespace helfixtest {

using V3 = std::array<double, 3>;
using M3 = std::array<V3, 3>;  // rows: forward, up, right

inline M3 Look(double yaw, double pitch) {
  const double cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
  return {{{cy * cp, sp, sy * cp}, {-cy * sp, cp, -sy * sp}, {-sy, 0, cy}}};
}
inline M3 Roll(const M3& a, double angle) {
  M3 b = a;
  for (int i = 0; i < 3; ++i) {
    b[1][i] = std::cos(angle) * a[1][i] + std::sin(angle) * a[2][i];
    b[2][i] = -std::sin(angle) * a[1][i] + std::cos(angle) * a[2][i];
  }
  return b;
}
constexpr double kEye[3] = {7.29, 30.29, 3.08};
inline helfix::Place At(const M3& axes, double up, double right, const M3* own = nullptr) {
  helfix::Place p;
  p.ok = true;
  const M3& a = own ? *own : axes;
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c) p.world[r * 4 + c] = float(a[r][c]);
  for (int i = 0; i < 3; ++i) {
    p.world[12 + i] = float(kEye[i] + axes[0][i] + up * axes[1][i] + right * axes[2][i]);
    p.eye[i] = kEye[i];
  }
  p.world[15] = 1;
  return p;
}
// A direction of the world on the display of a head that looks along `axes`: up and right, tangents.
inline std::array<double, 2> Seen(const M3& axes, const V3& way) {
  const auto dot = [&](int r) { return axes[r][0] * way[0] + axes[r][1] * way[1] + axes[r][2] * way[2]; };
  return {dot(1) / dot(0), dot(2) / dot(0)};
}

enum Kind { kHead, kNose, kScaled, kLate, kTape, kHorizon, kTwice, kKinds };

inline void Run() {
  printf("-- helmet symbols that stand still --\n");
  const char* const names[] = {"the head's", "the nose's", "the nose's, 1.2 % too far", "the nose's, two frames late",
                               "a heading tape, a tenth of the turn", "a rolled horizon line", "two records of one key"};
  const double kD = 3.14159265358979 / 180;
  const auto yaw = [&](double t) { return (25 * std::sin(t * 2.1) + 8 * std::sin(t * 5.3)) * kD; };
  const auto pitch = [&](double t) { return 6 * std::sin(t * 3.1) * kD; };
  // flying 0: a parked aircraft; 1: one that turns and rolls under the head.
  for (int flying = 0; flying < 2; ++flying) {
    helfix::View view;
    int right[kKinds] = {}, asked = 0, first = -1;
    constexpr double kStep = 1 / 45.0;
    for (int f = 1; f <= 400; ++f) {
      const double t = f * kStep, course = flying ? 12 * kD * t : 0;
      const auto axes = [&](double when) { return Look(yaw(when) + course, pitch(when)); };
      const M3 now = axes(t), late = axes(t - 2 * kStep);
      const V3 nose = Look(course, 0)[0];
      const auto at = Seen(now, nose), was = Seen(late, nose);
      for (int i = 0; i < 12; ++i) view.Note(100 + i, At(now, 0.1 * (i % 5) - 0.2, 0.1 * (i % 7) - 0.3));
      view.Note(200 + kHead, At(now, 0, 0));
      view.Note(200 + kNose, At(now, at[0], at[1]));
      view.Note(200 + kScaled, At(now, at[0] * 1.012, at[1] * 1.012));
      view.Note(200 + kLate, At(now, was[0], was[1]));
      view.Note(200 + kTape, At(now, 0.2, 0.1 * at[1]));
      const M3 own = Roll(now, 0.3 * std::sin(t));
      view.Note(200 + kHorizon, At(now, 0, 0, &own));
      view.Note(200 + kTwice, At(now, at[0], at[1]));
      view.Note(200 + kTwice, At(now, 0.1, 0.1));
      view.End(1000 + f);
      if (first < 0 && view.Fixed(200 + kNose)) first = f;
      if (f <= 40 || !view.Turning()) continue;
      ++asked;
      for (int k = 0; k < kKinds; ++k) right[k] += view.Fixed(200 + k) == (k == kNose || k == kScaled || k == kLate);
      for (int i = 0; i < 12; ++i) right[kHead] -= view.Fixed(100 + i);
    }
    for (int k = 0; k < kKinds; ++k) {
      char what[200];
      sprintf_s(what, "helmet symbols, %s: %s in %d of %d frames (the first after %d)", flying ? "in a turn" : "level", names[k], right[k],
                asked, first);
      Check(asked > 200 && right[k] >= asked * (k == kLate ? 90 : 97) / 100 && first > 0 && first < 25, what);
    }
  }
  // A still head, a gap in the frames, a display that is off: nothing is learnt, nothing breaks.
  helfix::View still;
  for (int f = 1; f < 60; ++f) {
    const M3 axes = Look(0.2, 0);
    for (int i = 0; i < 5; ++i) still.Note(1 + i, At(axes, 0.1 * i, 0));
    still.End(f * 2);
  }
  still.End(121);
  Check(!still.Turning() && still.Known() == 0, "helmet symbols: a still head and lost frames tell nothing");
}

}  // namespace helfixtest
