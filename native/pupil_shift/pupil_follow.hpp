#pragma once
// How the pupil correction follows the eyes (docs/PUPIL_SHIFT.md, "How the pupil moves"). No OpenXR and no clock here.
#include <utility>

#include "pupil_math.hpp"

namespace pupil_shift {

// The correction is worth fractions of a degree, so a movement of it that shows costs more than it gives. The gaze it uses
// is therefore a direction in the world, not in the head:
// - While the head turns with the eyes on a point, the eyes turn back in the head by the same amount. The direction in the
//   world stays, so the pupil moves back with no lag at all: the head pose carries it, not the eye tracker. This is the
//   movement that keeps the picture still, and the one a flight is full of.
// - When the eyes jump to another point, the direction glides there, too slowly to be seen (kGlideDegS; 5 deg/s move a panel
//   at 0.6 m by about 0.05 deg/s). It never jumps: the picture shows tens of milliseconds after the eyes have landed, when a
//   jump is in plain sight. While the head turns, the glide may be faster (kTurnShare): the turn hides it.
// - When the eyes turn along with the head (a look over the shoulder), the direction stays in the head instead: it is carried
//   by the turn as far as that brings it nearer to the gaze. Fixed in the world it would fall behind to the other side.
// The median of the last kMedian samples ignores tracker spikes, and the glide leaves nothing of the tracker's noise.
// Everything counts in seconds, so 30 and 90 fps behave the same.
class PupilFollow {
public:
    static constexpr int kMedian = 5;
    static constexpr float kGlideDegS = 5.0f, kTurnShare = 0.25f, kHoldS = 0.3f, kJumpDegS = 1000.0f, kCarryDeg = 2.0f;  // nearer than kCarryDeg only the glide moves it: the tracker's noise
    struct Stats { unsigned samples{}, missing{}, jumps{}; float behind_deg{}; };

    // gaze: both eyes' gaze in the world, or nullptr for a frame without one. head: the head's orientation (any frame fixed to
    // it); forward: straight ahead in the world. smooth_s: the glide's time constant near its end. Returns whether out
    // (world) is set: false when the eyes are at rest and there is no gaze.
    bool update(const Vec3* gaze, Quat head, Vec3 forward, float dt, float smooth_s, float max_gaze_deg, Vec3 out[2]) {
        dt = std::max(dt, 0.0f);
        const float turned = have_head_ ? angle_deg(forward, forward_) : 0.0f;
        const bool jumped = have_head_ && dt > 0 && turned > kJumpDegS * dt;  // the space was recentred, not the head turned
        if (jumped) { ++stats_.jumps; count_ = 0; }
        const Quat head_before = head_;
        gap_s_ = gaze ? 0.0f : gap_s_ + dt;
        const bool lost = gap_s_ > kHoldS;  // longer than a blink
        if (!active_) {
            if (!gaze) { remember(head, forward); return false; }
            active_ = true;
            count_ = 0;
            held_[0] = held_[1] = forward;
        } else if (lost || jumped) {
            for (Vec3& h : held_) h = rotate(head, rotate(conjugate(head_), h));  // along with the head
        }
        remember(head, forward);
        if (gaze) { ++stats_.samples; push(gaze); } else ++stats_.missing;
        if (lost) count_ = 0;

        const float cap = (kGlideDegS + (jumped || dt <= 0 ? 0.0f : kTurnShare * turned / dt)) * dt;
        bool at_rest = true;
        for (int e = 0; e < 2; ++e) {
            if (count_ > 0 && !jumped && turned > 0) carry(held_[e], rotate(head, rotate(conjugate(head_before), held_[e])), clamp_gaze(median(e), forward, max_gaze_deg));
            held_[e] = clamp_gaze(held_[e], forward, max_gaze_deg);
            const Vec3 target = lost ? forward : count_ > 0 ? clamp_gaze(median(e), forward, max_gaze_deg) : held_[e];
            const float away = angle_deg(held_[e], target);
            const float step = std::min(away * std::min(1.0f, dt / std::max(smooth_s, 0.001f)), cap);
            if (away > 1e-3f) held_[e] = normalized(held_[e] + (target - held_[e]) * (step / away));
            stats_.behind_deg = std::max(stats_.behind_deg, away - step);
            at_rest = at_rest && angle_deg(held_[e], forward) < 0.05f;
            out[e] = held_[e];
        }
        if (lost && at_rest) { active_ = false; return false; }
        return true;
    }
    void reset() { *this = PupilFollow{}; }
    Stats take_stats() { return std::exchange(stats_, Stats{}); }

private:
    // atan2 of the cross and dot products: exact for small angles, where acos of a float is not.
    static float angle_deg(Vec3 a, Vec3 b) { return std::atan2(length(cross(a, b)), dot(a, b)) * 57.29578f; }
    // Moves held towards carried (where the head's turn alone would take it) up to the place nearest to target, never nearer to
    // it than kCarryDeg. Along with the head, so it does not show.
    static void carry(Vec3& held, Vec3 carried, Vec3 target) {
        const Vec3 way = carried - held;
        const float length2 = dot(way, way), room = angle_deg(held, target) - kCarryDeg;
        if (length2 < 1e-12f || room <= 0) return;
        const float nearest = std::clamp(dot(target - held, way) / length2, 0.0f, 1.0f);
        held = normalized(held + way * std::min(nearest, room / angle_deg(held, carried)));
    }
    void remember(Quat head, Vec3 forward) { head_ = head; forward_ = forward; have_head_ = true; }
    void push(const Vec3* gaze) {
        for (int e = 0; e < 2; ++e) samples_[e][next_] = normalized(gaze[e]);
        next_ = (next_ + 1) % kMedian;
        count_ = std::min(count_ + 1, kMedian);
    }
    // Per axis, over the last count_ samples.
    Vec3 median(int e) const {
        float v[3][kMedian];
        for (int i = 0; i < count_; ++i) {
            const Vec3 s = samples_[e][(next_ + kMedian - 1 - i) % kMedian];
            v[0][i] = s.x; v[1][i] = s.y; v[2][i] = s.z;
        }
        for (auto& axis : v) std::nth_element(axis, axis + count_ / 2, axis + count_);
        return normalized({v[0][count_ / 2], v[1][count_ / 2], v[2][count_ / 2]});
    }
    Vec3 held_[2]{{0, 0, -1}, {0, 0, -1}}, samples_[2][kMedian]{};
    Quat head_{};
    Vec3 forward_{0, 0, -1};
    int next_{}, count_{};
    float gap_s_{};
    bool active_{}, have_head_{};
    Stats stats_{};
};

}  // namespace pupil_shift
