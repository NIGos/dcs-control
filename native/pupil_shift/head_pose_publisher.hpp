// The writer side of Local\DcsVrHeadPose_v1 (native/binaural/include/head_pose_shm.h) for the pupil shift layer: the
// head pose of each display time DCS locates, for binaural audio's late head rotation (docs/BINAURAL_AUDIO.md).
//
// Pure and header-only (no OpenXR types, no Windows calls) so the unit tests use exactly what the layer runs:
//   - Publisher::claim: once per display time, across threads (DCS may locate the same display time again);
//   - from_views: the head from the two primary eye views, when the runtime cannot locate the VIEW space;
//   - answers_for_the_call: whether the runtime's pose for the moment of the call is one;
//   - Publisher::publish: checks and normalises the pose, takes the angular / linear velocity from the previous entry
//     (same base space, at most 100 ms before) unless the runtime gave the one that belongs to it, and writes the entry under the block's per-entry seqlock. One
//     writer at a time (its own mutex), entries strictly in display-time order.
// Publishing never changes the views the layer hands to DCS: it only reads them.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>

#include "head_pose_shm.h"

namespace head_pose {

namespace hp = dcsvr_headpose;

// A located head pose in the base space of xrLocateViews (OpenXR axes, metres, rad/s, m/s).
struct Sample {
    float orientation[4]{0, 0, 0, 1};  // x, y, z, w; for the display time, as DCS draws with it
    float turn[4]{};                   // orientation = the head's own * turn ("Fast head-turn compensation"); 0, 0, 0, 0: not turned
    float position[3]{};
    float angular_velocity[3]{};
    float linear_velocity[3]{};
    std::uint32_t flags{};             // hp::entry_flags
    // The head at the moment of the call, when the runtime tells it.
    bool at_call{};
    float call_orientation[4]{0, 0, 0, 1};
    float call_position[3]{};
};

// Normalises q in place; false when it is not finite or too far from unit length to be a rotation (|q| outside 0.5..2).
inline bool normalize_orientation(float q[4]) {
    const double n = std::sqrt(static_cast<double>(q[0]) * q[0] + static_cast<double>(q[1]) * q[1] +
                               static_cast<double>(q[2]) * q[2] + static_cast<double>(q[3]) * q[3]);
    if (!std::isfinite(n) || n < 0.5 || n > 2.0) return false;
    for (int i = 0; i < 4; ++i) q[i] = static_cast<float>(q[i] / n);
    return true;
}

inline bool finite3(const float v[3]) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }

// The head from the two primary views (left, right): their midpoint and the rotation half-way between them (the views
// may be canted outwards symmetrically, as Pimax's are). Flags from the view state; no velocity (publish derives it).
// False when the two orientations are not usable.
inline bool from_views(const float q_left[4], const float p_left[3], const float q_right[4], const float p_right[3],
                       bool orientation_valid, bool position_valid, bool orientation_tracked, bool position_tracked, Sample& out) {
    float l[4]{q_left[0], q_left[1], q_left[2], q_left[3]}, r[4]{q_right[0], q_right[1], q_right[2], q_right[3]};
    if (!orientation_valid || !normalize_orientation(l) || !normalize_orientation(r)) return false;
    // q and -q are the same rotation: average on the same hemisphere.
    const float sign = l[0] * r[0] + l[1] * r[1] + l[2] * r[2] + l[3] * r[3] < 0 ? -1.0f : 1.0f;
    Sample s;
    for (int i = 0; i < 4; ++i) s.orientation[i] = l[i] + sign * r[i];
    if (!normalize_orientation(s.orientation)) return false;
    s.flags = hp::entry_flags::orientation_valid | hp::entry_flags::from_views |
              (orientation_tracked ? hp::entry_flags::orientation_tracked : 0u);
    if (position_valid && finite3(p_left) && finite3(p_right)) {
        for (int i = 0; i < 3; ++i) s.position[i] = 0.5f * (p_left[i] + p_right[i]);
        s.flags |= hp::entry_flags::position_valid | (position_tracked ? hp::entry_flags::position_tracked : 0u);
    }
    out = s;
    return true;
}

// Whether two answers are one and the same pose.
inline bool same_pose(const Sample& a, const Sample& b) {
    float apart = 0;
    for (int i = 0; i < 4; ++i) apart = std::fmax(apart, std::fabs(a.orientation[i] - b.orientation[i]));
    for (int i = 0; i < 3; ++i) apart = std::fmax(apart, std::fabs(a.position[i] - b.position[i]));
    return apart < 2e-6f;
}

// Whether `now` is the head at the moment of the call. It is when the runtime answers something else for the display time.
// One pose for both comes from a runtime that never predicts (then it is), from one that answers for the display time alone,
// or from a head at rest: locate_before(out), the answer for a little earlier, tells.
template <class LocateBefore>
bool answers_for_the_call(const Sample& now, const Sample& displayed, LocateBefore&& locate_before) {
    if (!same_pose(now, displayed)) return true;
    Sample before;
    return locate_before(before) && !same_pose(now, before);
}

// The longest gap over which a missing velocity is derived from the previous entry.
constexpr double kDeriveMaxS = 0.100;

class Publisher {
public:
    // True for the first caller with a display time newer than every earlier claim (lock-free).
    bool claim(std::int64_t display_time) {
        if (display_time <= 0) return false;
        std::int64_t seen = claimed_.load(std::memory_order_relaxed);
        while (display_time > seen)
            if (claimed_.compare_exchange_weak(seen, display_time, std::memory_order_relaxed)) return true;
        return false;
    }

    // A new instance: XrTime is comparable only within one, so the times start over (the entry numbers go on).
    void reset() {
        std::lock_guard lock(mutex_);
        claimed_.store(0, std::memory_order_relaxed);
        last_time_ = 0;
        last_ = {};
    }

    // Publishes s as the entry of display_time (seqlock per entry, head_pose_shm.h). Refused (false): no block, a display
    // time not newer than the last published one (a later claim published first), an orientation that is not a
    // rotation, or no orientation at all. A position or velocity that is not finite is dropped with its flag.
    bool publish(hp::Block* b, std::int64_t display_time, std::int64_t qpc_locate, std::int64_t qpc_display,
                 std::uint64_t base_space, Sample s) {
        if (!b || !(s.flags & hp::entry_flags::orientation_valid) || !normalize_orientation(s.orientation)) return false;
        if (!finite3(s.position)) s.flags &= ~(hp::entry_flags::position_valid | hp::entry_flags::position_tracked);
        if (!finite3(s.angular_velocity)) s.flags &= ~hp::entry_flags::angular_velocity_valid;
        if (!finite3(s.linear_velocity)) s.flags &= ~hp::entry_flags::linear_velocity_valid;
        std::lock_guard lock(mutex_);
        if (display_time <= last_time_) return false;
        const bool at_call = s.at_call && normalize_orientation(s.call_orientation) && finite3(s.call_position);
        hp::Entry e{};
        for (int i = 0; i < 4; ++i) { e.orientation[i] = s.orientation[i]; e.turn[i] = s.turn[i]; }
        Head head;
        head.known = true;
        head.at_call = at_call;
        head.seconds = at_call ? static_cast<double>(qpc_locate) / static_cast<double>(b->qpcFrequency) : static_cast<double>(display_time) * 1e-9;
        head.base = base_space;
        head.has_position = (s.flags & hp::entry_flags::position_valid) != 0;
        for (int i = 0; i < 3; ++i) head.p[i] = at_call ? s.call_position[i] : s.position[i];
        const Sample given = s;
        if (at_call) {
            head.q = {s.call_orientation[0], s.call_orientation[1], s.call_orientation[2], s.call_orientation[3]};
            const hp::Quat turn = hp::Mul(hp::Conj(head.q), hp::OrientationOf(e));
            const double by[4]{turn.x, turn.y, turn.z, turn.w};
            for (int i = 0; i < 4; ++i) e.turn[i] = static_cast<float>(by[i]);
            // The runtime's velocity belongs to its prediction, and a layer that amplifies the head's turns passes it on as it was:
            // it stands only where the previous entry gives none, for the first frame and the first after a pause.
            s.flags &= ~(hp::entry_flags::angular_velocity_valid | hp::entry_flags::linear_velocity_valid);
        } else {
            head.q = finite3(s.turn) && s.turn[3] != 0 ? hp::HeadOf(e) : hp::OrientationOf(e);
        }
        derive_velocity(head, s);
        if (at_call) take_missing_velocity(given, s);
        e.displayTime = display_time;
        e.qpcLocate = qpc_locate;
        e.qpcDisplay = at_call ? 0 : qpc_display;
        e.positionAheadS = at_call ? position_ahead(s) : 0.0f;
        e.baseSpace = base_space;
        e.flags = s.flags;
        e.frame = frame_.fetch_add(1, std::memory_order_relaxed) + 1;
        for (int i = 0; i < 3; ++i) {
            e.position[i] = (s.flags & hp::entry_flags::position_valid) ? s.position[i] : 0.0f;
            e.angularVelocity[i] = (s.flags & hp::entry_flags::angular_velocity_valid) ? s.angular_velocity[i] : 0.0f;
            e.linearVelocity[i] = (s.flags & hp::entry_flags::linear_velocity_valid) ? s.linear_velocity[i] : 0.0f;
        }
        hp::Publish(b, e);
        last_time_ = display_time;
        last_ = head;
        return true;
    }

    std::uint32_t frames() const { return frame_.load(std::memory_order_relaxed); }

private:
    // The head itself and its time: the call's, or the display time.
    struct Head {
        bool known{}, at_call{}, has_position{};
        double seconds{};
        std::uint64_t base{};
        hp::Quat q{0, 0, 0, 1};
        float p[3]{};
    };

    // A velocity that is not known yet, from the previous entry of the same base space (at most kDeriveMaxS apart, both
    // timed the same way). Angular: q = dq * q_last in base axes, so dq = q * conj(q_last).
    void derive_velocity(const Head& head, Sample& s) const {
        if (!last_.known || head.base != last_.base || head.at_call != last_.at_call) return;
        const double dt = head.seconds - last_.seconds;
        if (!(dt > 0) || dt > kDeriveMaxS) return;
        if (!(s.flags & hp::entry_flags::angular_velocity_valid)) {
            hp::Quat dq = hp::Normalize(hp::Mul(head.q, hp::Conj(last_.q)));
            if (dq.w < 0) dq = {-dq.x, -dq.y, -dq.z, -dq.w};
            const double sn = std::sqrt(dq.x * dq.x + dq.y * dq.y + dq.z * dq.z);
            const double angle = 2.0 * std::atan2(sn, dq.w);
            const double k = sn > 1e-12 ? angle / (sn * dt) : 2.0 / dt;  // small angles: 2 v / dt
            s.angular_velocity[0] = static_cast<float>(dq.x * k);
            s.angular_velocity[1] = static_cast<float>(dq.y * k);
            s.angular_velocity[2] = static_cast<float>(dq.z * k);
            if (finite3(s.angular_velocity)) s.flags |= hp::entry_flags::angular_velocity_valid;
        }
        if (!(s.flags & hp::entry_flags::linear_velocity_valid) && head.has_position && last_.has_position) {
            for (int i = 0; i < 3; ++i) s.linear_velocity[i] = static_cast<float>((head.p[i] - last_.p[i]) / dt);
            if (finite3(s.linear_velocity)) s.flags |= hp::entry_flags::linear_velocity_valid;
        }
    }
    static void take_missing_velocity(const Sample& from, Sample& s) {
        const std::uint32_t missing = from.flags & ~s.flags;
        if (missing & hp::entry_flags::angular_velocity_valid) std::copy_n(from.angular_velocity, 3, s.angular_velocity);
        if (missing & hp::entry_flags::linear_velocity_valid) std::copy_n(from.linear_velocity, 3, s.linear_velocity);
        s.flags |= missing & (hp::entry_flags::angular_velocity_valid | hp::entry_flags::linear_velocity_valid);
    }
    // How long after the call the head is where the runtime has it for the display time, along its way.
    static float position_ahead(const Sample& s) {
        if (!(s.flags & hp::entry_flags::linear_velocity_valid)) return 0;
        double along = 0, speed2 = 0;
        for (int i = 0; i < 3; ++i) {
            along += static_cast<double>(s.position[i] - s.call_position[i]) * s.linear_velocity[i];
            speed2 += static_cast<double>(s.linear_velocity[i]) * s.linear_velocity[i];
        }
        constexpr double kSlowest = 0.02, kLongest = 0.2;  // m/s: below it there is no way to speak of; s
        return speed2 > kSlowest * kSlowest ? static_cast<float>(std::fmin(std::fmax(along / speed2, 0.0), kLongest)) : 0.0f;
    }

    std::atomic<std::int64_t> claimed_{0};
    std::mutex mutex_;
    std::int64_t last_time_{};
    Head last_;
    std::atomic<std::uint32_t> frame_{0};
};

}  // namespace head_pose
