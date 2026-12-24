// [D3D] EmptyItemSkipFlight: where an aircraft goes from here, by its places of the last seconds, and whether it is in a lasting turn (notes/empty-items-flight.md §17, §18).
// Pure code: no D3D, no hooks. The way ahead is straight: a list for a turn's arc (e408b92a, 0.8.2's trial packages) cost more than it saved (round 20261224-1237).
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

namespace eiway {
struct Pos {
  double t;
  double p[3];
};
struct Way {
  double seg[3] = {}, len = 0, speed = 0, v[3] = {}, turn = 0;  // the way ahead a list is made for, its length; m/s; the velocity; rad/s about the vertical (0: none, or none known)
};
constexpr double kChord = 1.5, kBefore = 1;           // the velocity over the last 1.5 s, the one it is compared with over at least 1 s before
constexpr double kTurnLeast = 0.01, kTurnMost = 0.6;  // rad/s: 0.6 deg/s is no turn; more than 34 deg/s is no aircraft's lasting turn
constexpr double kTurnSpeed = 15, kSpeedJump = 1.5;   // m/s over the ground; two speeds further apart than this factor are a jump of the camera, not a turn
inline double Turned(double a) { return std::remainder(a, 2 * 3.14159265358979323846); }
inline size_t ChordFrom(const std::vector<Pos>& pos) {
  size_t i = 0;
  while (i + 1 < pos.size() && pos.back().t - pos[i + 1].t >= kChord) ++i;
  return i;
}
// The turn: the headings of two chords one after the other, over the time between their middles. known: false after a jump, or with too few places.
inline double TurnOf(const std::vector<Pos>& pos, bool* known = nullptr, double* speed = nullptr) {
  if (known) *known = false;
  if (pos.size() < 3) return 0;
  const size_t from = ChordFrom(pos);
  const Pos &a = pos[from], &b = pos.back();
  size_t before = from;
  while (before > 0 && a.t - pos[before].t < kBefore) --before;
  const Pos& c = pos[before];
  const double d1 = a.t - c.t, d2 = b.t - a.t;
  if (!(d1 >= 0.5 * kBefore) || !(d2 >= 0.5)) return 0;
  const double x1 = (a.p[0] - c.p[0]) / d1, z1 = (a.p[2] - c.p[2]) / d1, x2 = (b.p[0] - a.p[0]) / d2, z2 = (b.p[2] - a.p[2]) / d2;
  const double s1 = std::hypot(x1, z1), s2 = std::hypot(x2, z2);
  if (!std::isfinite(s1) || !std::isfinite(s2)) return 0;
  if (speed) *speed = s2;
  if (s1 < kTurnSpeed && s2 < kTurnSpeed) return known ? *known = true, 0 : 0;  // stands, taxis, hovers
  if (!(s1 >= kTurnSpeed && s2 >= kTurnSpeed && s1 < kSpeedJump * s2 && s2 < kSpeedJump * s1)) return 0;
  if (known) *known = true;
  const double w = Turned(std::atan2(z2, x2) - std::atan2(z1, x1)) / (0.5 * (d1 + d2));
  return std::fabs(w) >= kTurnLeast && std::fabs(w) <= kTurnMost ? w : 0;
}
// `ahead` seconds, at most `most` metres; slower than `rest` m/s: a point. False: not known yet.
inline bool WayAhead(const std::vector<Pos>& pos, double ahead, double most, double rest, Way& w) {
  w = Way{};
  if (pos.size() < 2) return false;
  const Pos &a = pos[ChordFrom(pos)], &b = pos.back();
  const double dt = b.t - a.t;
  if (!(dt >= 0.5)) return false;
  for (int i = 0; i < 3; ++i) w.v[i] = (b.p[i] - a.p[i]) / dt, w.speed += w.v[i] * w.v[i];
  w.speed = std::sqrt(w.speed);
  if (!std::isfinite(w.speed) || w.speed < rest) return true;
  const double sec = (std::min)(ahead, most / w.speed);
  for (int i = 0; i < 3; ++i) w.seg[i] = w.v[i] * sec;
  w.len = w.speed * sec;
  w.turn = TurnOf(pos);
  return true;
}

// Is the aircraft in a lasting turn? There the lever rests: its lists hold for a straight way, and each costs its check. By how far a turn takes the aircraft off a straight
// way, which is half its acceleration times the time squared, not by its rate: at 10 m/s2 (45 degrees of bank; 2.3 deg/s at 250 m/s) that is 250 m after 7 s, about one check.
constexpr double kTurnAcc = 10, kLevelAcc = 5;  // m/s2: in at the one, out below the other
constexpr double kTurnWide = 250;               // m: a circle no wider never leaves its list (the lever's kOffPath)
constexpr double kTurnSec = 10;                 // so long before it rests: about what coming back costs, so a short turn changes nothing
constexpr double kLevelSec = 4, kLevelMost = 32, kTurnAgain = 60;  // so long straight before it is back; twice as long each time a turn followed within a minute
// m/s2 across the way; -1: not known (a jump of the camera, too few places).
inline double Across(const std::vector<Pos>& pos) {
  bool known = false;
  double speed = 0;
  const double w = std::fabs(TurnOf(pos, &known, &speed));
  if (!known) return -1;
  return w > 0 && 2 * speed / w > kTurnWide ? speed * w : 0;
}
// In motion the lever does not pay (frame time, rounds 20261224-2128 and -2219): 250 m/s 0.77 ms longer, 60 m/s 0.22 longer, 20 m/s +-0 with 2,200 items left out.
constexpr double kFastMps = 10, kFastSec = 3, kSlowSec = 5;  // in at this speed for so long, out below 0.8 of it for so long
struct Cruise {
  bool rests = false;
  double since = -1;
  // mps: below 0 = not known, nothing changes.
  bool Step(double now, double mps) {
    const bool other = mps >= 0 && (rests ? mps < 0.8 * kFastMps : mps >= kFastMps);
    if (mps >= 0 && !other) since = -1;
    if (other && since < 0) since = now;
    if (other && now - since >= (rests ? kSlowSec : kFastSec)) rests = !rests, since = -1;
    return rests;
  }
};
// The camera's speed over the ground of the last seconds; below 0: not known (too few places, or a jump).
inline double SpeedNow(const std::vector<Pos>& pos) {
  bool known = false;
  double speed = 0;
  TurnOf(pos, &known, &speed);
  return known ? speed : -1;
}
struct Turning {
  bool rests = false;
  double since = -1, left = -1e9, wait = kLevelSec;
  bool Step(double now, double across) {
    if (!rests) {
      if (across >= kTurnAcc && since < 0) since = now;
      if (across >= 0 && across < kLevelAcc) since = -1;
      if (since >= 0 && across >= kTurnAcc && now - since >= kTurnSec) wait = now - left < kTurnAgain ? (std::min)(2 * wait, kLevelMost) : kLevelSec, rests = true, since = -1;
    } else {
      if (!(across >= 0 && across < kLevelAcc)) since = -1;
      else if (since < 0) since = now;
      if (since >= 0 && now - since >= wait) rests = false, left = now, since = -1;
    }
    return rests;
  }
};
}  // namespace eiway
