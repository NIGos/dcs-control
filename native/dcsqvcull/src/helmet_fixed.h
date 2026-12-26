// Which of a helmet display's symbols stand still on the aircraft or the world instead of on the head: the AH-64D's dashed
// diamond where the nose or the weapon points, a target box in a fighter's helmet. DCS draws all of them as HELMET records,
// each with its own matrix, and moves these across the display as the head turns.
//
// Frame generation moves symbols of class 2 with the head between two real frames. One that stands still has to stay with
// the world there (class 1, as the HUD's), or every generated image shows it a refresh of head turn away from the real one.
//
// How it is told: by its place in the axes of the helmet display, which most of the records share to the bit (Turn). In a
// head that turns, a symbol of the head keeps its place, one of the aircraft goes back by the whole turn. The share of the
// turn, over the last frames, decides; one that moves by a part of it (a heading tape) stays the head's. An aircraft that
// turns under a still head tells nothing false for long, and with a still head both classes give the same image.
//
// Pure: no DCS, no D3D. One object per HMD view, render thread.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace helfix {

struct Place {
  bool ok = false;
  float world[16] = {};  // the record's matrix: rows forward, up, right, place (row vectors)
  double eye[3] = {};    // the view's camera
};

class View {
 public:
  // The record's symbol stands on the aircraft or the world, as known from the frames before.
  bool Fixed(uint64_t key) const {
    const Track* t = Find(key);
    return t && t->fixed;
  }
  // The head turned in the last frames: only then the class matters.
  bool Turning() const { return turning_ > 0; }
  int Known() const { return known_; }

  void Note(uint64_t key, const Place& p) {
    if (key && p.ok && seen_.size() < 1024) seen_.push_back({key, p});
  }
  // The view's records of this frame are all noted. `frame` counts on by one from frame to frame.
  void End(uint64_t frame) {
    Axes now{};
    const bool head = Head(now);
    const bool next = head && had_ && frame == last_ + 1;
    double turn = 0;
    if (next)
      for (int r = 0; r < 3; ++r) turn += Dot(now[r], was_[r]);
    // cos = (trace - 1) / 2
    turn = next ? std::acos(std::min(1.0, std::max(-1.0, (turn - 1) / 2))) : 0;
    turning_ = turn > kTurning ? kTurningHold : std::max(0, turning_ - 1);
    known_ = 0;
    for (const Seen& s : seen_) {
      Track* t = Take(s.key, frame);
      if (!t) break;
      std::array<double, 3> to{};
      for (int i = 0; i < 3; ++i) to[i] = s.place.world[12 + i] - s.place.eye[i];
      double at[2];
      const bool ok = head && On(now, to, at);
      if (t->frame == frame) t->twice = true;  // two records of one key: whose place is it
      if (next && ok && t->ok && t->frame + 1 == frame && turn > kLeast) Judge(*t, now, at);
      if (t->twice) t->fixed = false;
      known_ += t->fixed;
      t->ok = ok;
      t->at[0] = at[0], t->at[1] = at[1];
      t->frame = frame;
    }
    seen_.clear();
    was_ = now;
    had_ = head;
    last_ = frame;
  }

 private:
  using Axes = std::array<std::array<double, 3>, 3>;
  struct Seen {
    uint64_t key;
    Place place;
  };
  struct Track {
    uint64_t key = 0, frame = 0;
    double at[2] = {};  // up and right of the display's axis, tangents
    double moved = 0, rest = 0, whole = 0;
    int n = 0;
    bool ok = false, fixed = false, twice = false;
  };
  static constexpr double kDegree = 0.017453292519943295;
  static constexpr double kLeast = 0.1 * kDegree;    // a frame's turn that tells something
  static constexpr double kTurning = 0.05 * kDegree;
  static constexpr int kTurningHold = 10;
  static constexpr size_t kSlots = 1024, kProbe = 16;
  static constexpr uint64_t kForget = 600;

  static double Dot(const std::array<double, 3>& a, const std::array<double, 3>& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
  }
  static bool On(const Axes& a, const std::array<double, 3>& to, double at[2]) {
    const double ahead = Dot(a[0], to);
    at[0] = at[1] = 0;
    if (!(ahead > 0.05)) return false;
    at[0] = Dot(a[1], to) / ahead, at[1] = Dot(a[2], to) / ahead;
    return std::fabs(at[0]) < 2 && std::fabs(at[1]) < 2;
  }
  // The display's axes: the ones most of its records have (a record of its own, as a horizon line, is rolled).
  bool Head(Axes& a) const {
    const Seen* most = nullptr;
    int votes = 0;
    for (const Seen& s : seen_) {
      if (!votes) most = &s;
      votes += Same(*most, s) ? 1 : -1;
    }
    int n = 0;
    for (const Seen& s : seen_) n += Same(*most, s);
    if (n < 2 || size_t(n) * 2 < seen_.size()) return false;
    for (int r = 0; r < 3; ++r) {
      for (int c = 0; c < 3; ++c) a[r][c] = most->place.world[r * 4 + c];
      const double length = std::sqrt(Dot(a[r], a[r]));
      if (!(length > 1e-6) || !std::isfinite(length)) return false;
      for (double& x : a[r]) x /= length;
    }
    return std::fabs(Dot(a[0], a[1])) < 1e-3 && std::fabs(Dot(a[0], a[2])) < 1e-3 && std::fabs(Dot(a[1], a[2])) < 1e-3;
  }
  static bool Same(const Seen& a, const Seen& b) { return memcmp(a.place.world, b.place.world, 11 * sizeof(float)) == 0; }

  void Judge(Track& t, const Axes& now, const double at[2]) const {
    // Where it would be had it kept its direction in the world.
    std::array<double, 3> way{};
    for (int i = 0; i < 3; ++i) way[i] = was_[0][i] + t.at[0] * was_[1][i] + t.at[1] * was_[2][i];
    double kept[2];
    if (!On(now, way, kept)) return;
    const double a[2] = {kept[0] - t.at[0], kept[1] - t.at[1]}, d[2] = {at[0] - t.at[0], at[1] - t.at[1]};
    constexpr double kKeep = 0.8;
    t.moved = t.moved * kKeep + a[0] * d[0] + a[1] * d[1];
    t.rest = t.rest * kKeep + (d[0] - a[0]) * (d[0] - a[0]) + (d[1] - a[1]) * (d[1] - a[1]);
    t.whole = t.whole * kKeep + a[0] * a[0] + a[1] * a[1];
    if (t.whole < kLeast * kLeast || ++t.n < 3) return;
    const double share = t.moved / t.whole;
    if (share > 0.7 && t.rest < 0.25 * t.whole) t.fixed = true;
    else if (share < 0.4) t.fixed = false;
  }
  const Track* Find(uint64_t key) const {
    if (track_.empty()) return nullptr;
    for (size_t i = 0; i < kProbe; ++i)
      if (const Track& t = track_[(key + i) % kSlots]; t.key == key) return &t;
    return nullptr;
  }
  Track* Take(uint64_t key, uint64_t frame) {
    if (const Track* t = Find(key)) return const_cast<Track*>(t);
    if (track_.empty()) track_.resize(kSlots);  // (a view without a helmet display has none)
    for (size_t i = 0; i < kProbe; ++i) {
      Track& t = track_[(key + i) % kSlots];
      if (t.key && frame - t.frame < kForget) continue;
      t = Track{};
      t.key = key;
      return &t;
    }
    return nullptr;
  }

  std::vector<Seen> seen_;
  std::vector<Track> track_;
  Axes was_{};
  uint64_t last_ = 0;
  int turning_ = 0, known_ = 0;
  bool had_ = false;
};

}  // namespace helfix
