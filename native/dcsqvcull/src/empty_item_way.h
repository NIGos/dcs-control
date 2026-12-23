// [D3D] EmptyItemSkipFlight: where an aircraft goes from here, by its places of the last seconds (notes/empty-items-flight.md §17). Pure code: no D3D, no hooks.
// Straight on, or in a turn along the turn's arc, given as straight pieces the proof can take (empty_region.h Way). A guess only: what a list leaves out rests on the
// distance of each frame's camera from these pieces, never on the guess being right.
#pragma once
#include <vector>
#include "empty_region.h"

namespace eiway {
struct Pos {
  double t;
  double p[3];
};
struct Way : eregion::Way {
  double len = 0, speed = 0, v[3] = {}, turn = 0;  // metres along all pieces; m/s; the velocity of now; rad/s about the vertical (0: taken as straight)
};
constexpr double kChord = 1.5, kBefore = 1;             // the velocity over the last 1.5 s, the one it is compared with over at least 1 s before
constexpr double kTurnLeast = 0.01, kTurnMost = 0.6;    // rad/s: 0.6 deg/s bends 15 s of 250 m/s by 280 m; more than 34 deg/s is no aircraft's lasting turn
constexpr double kTurnSpeed = 15, kSpeedJump = 1.5;     // m/s over the ground; two speeds further apart than this factor are a jump of the camera, not a turn
constexpr double kPiece = 3.14159265358979323846 / 6;   // 30 degrees a piece: at 2.4 km radius within 41 m of the arc, the first within 61 (it begins on it)
constexpr double kMostAngle = (eregion::kBends + 1) * kPiece;
inline double Turned(double a) { return std::remainder(a, 2 * 3.14159265358979323846); }

// The turn: the headings of two chords one after the other, over the time between their middles. 0: none that can be told.
inline double TurnOf(const std::vector<Pos>& pos, size_t from) {
  const Pos &a = pos[from], &b = pos.back();
  size_t before = from;
  while (before > 0 && a.t - pos[before].t < kBefore) --before;
  const Pos& c = pos[before];
  const double d1 = a.t - c.t, d2 = b.t - a.t;
  if (!(d1 >= 0.5 * kBefore) || !(d2 >= 0.5)) return 0;
  const double x1 = (a.p[0] - c.p[0]) / d1, z1 = (a.p[2] - c.p[2]) / d1, x2 = (b.p[0] - a.p[0]) / d2, z2 = (b.p[2] - a.p[2]) / d2;
  const double s1 = std::hypot(x1, z1), s2 = std::hypot(x2, z2);
  if (!(s1 >= kTurnSpeed && s2 >= kTurnSpeed && s1 < kSpeedJump * s2 && s2 < kSpeedJump * s1)) return 0;
  const double w = Turned(std::atan2(z2, x2) - std::atan2(z1, x1)) / (0.5 * (d1 + d2));
  return std::fabs(w) >= kTurnLeast && std::fabs(w) <= kTurnMost ? w : 0;
}
// `ahead` seconds, at most `most` metres; slower than `rest` m/s: a point. turns: false is the straight way only (the study's comparison). False: not known yet.
inline bool WayAhead(const std::vector<Pos>& pos, double ahead, double most, double rest, Way& w, bool turns = true) {
  w = Way{};
  if (pos.size() < 2) return false;
  const Pos& b = pos.back();
  size_t i0 = 0;
  while (i0 + 1 < pos.size() && b.t - pos[i0 + 1].t >= kChord) ++i0;
  const Pos& a = pos[i0];
  const double dt = b.t - a.t;
  if (!(dt >= 0.5)) return false;
  for (int i = 0; i < 3; ++i) w.v[i] = (b.p[i] - a.p[i]) / dt, w.speed += w.v[i] * w.v[i];
  w.speed = std::sqrt(w.speed);
  if (!std::isfinite(w.speed) || w.speed < rest) return true;
  double sec = (std::min)(ahead, most / w.speed);
  w.turn = turns ? TurnOf(pos, i0) : 0;
  if (std::fabs(w.turn) * sec < 0.1) w.turn = 0;  // under 6 degrees over the whole way: a straight one is as near
  if (w.turn == 0) {
    for (int i = 0; i < 3; ++i) w.seg[i] = w.v[i] * sec;
    w.len = w.speed * sec;
    return true;
  }
  // The chord's heading is the one of its middle: on to now, and the chord is a little shorter than the arc.
  const double half = 0.5 * w.turn * dt, g = std::hypot(w.v[0], w.v[2]) * half / std::sin(half), head = std::atan2(w.v[2], w.v[0]) + half;
  w.v[0] = g * std::cos(head), w.v[2] = g * std::sin(head);
  sec = (std::min)(sec, kMostAngle / std::fabs(w.turn));
  const int n = (std::min)(eregion::kBends + 1, (std::max)(2, static_cast<int>(std::ceil(std::fabs(w.turn) * sec / kPiece - 1e-9))));
  const double part = w.turn * sec / n, out = 0.5 * (1 - std::cos(0.5 * part)), r = g / w.turn;  // the corners a little outside of the arc, the pieces' middles as much inside
  double was[3] = {};
  for (int i = 1; i <= n; ++i) {
    const double h = head + part * i, k = 1 + out;
    // the arc's centre is r to the side of the heading of now; each corner lies on the circle around it
    const double at[3] = {-r * std::sin(head) + k * r * std::sin(h), w.v[1] * sec * i / n, r * std::cos(head) - k * r * std::cos(h)};
    double d = 0;
    for (int j = 0; j < 3; ++j) d += (at[j] - was[j]) * (at[j] - was[j]), was[j] = at[j];
    w.len += std::sqrt(d);
    for (int j = 0; j < 3; ++j) {  // floats, as a list carries them
      const float f = static_cast<float>(at[j]);
      if (i == 1) w.seg[j] = f;
      else w.bend.at[i - 2][j] = f;
    }
  }
  w.bend.n = n - 1;
  return true;
}
}  // namespace eiway
