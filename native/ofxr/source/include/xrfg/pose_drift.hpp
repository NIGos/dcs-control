#pragma once
// DCS Control (0224): the pose drift diagnostic (`[diagnostics] pose_drift=1`, with logging on; a developer key, the
// app never writes it). GitHub #64: helmet symbols ghost with frame generation.
//
// Every image of a pair goes to the runtime with its real frame's render pose (the synthetic is made in that frame's
// camera), and the compositor reprojects each image by the head pose it predicts for the image's display time minus
// the submitted pose. That is right for the world, but it moves head-locked symbols with the world: if the
// hypothesis holds, a synthetic shown k refreshes before its real frame's display time carries a pose about
// head speed x k / refresh away from the head at its own display time, and the real frame about none (a sawtooth at
// the simulation rate).
//
// This measures it. For every image the layer hands to the runtime: the angle between the pose it submits (the first
// projection layer's first view) and the pose the runtime predicts for that view at the image's display time
// (xrLocateViews in the layer's space, just before xrEndFrame), by the image's place in its pair (0 the real frame,
// 1 the first synthetic, 2 the second, 3 a repeat), with the head's angular speed from successive predicted poses and
// the expected angle (that speed x |rendered - shown display time|). Per window of 10 s of display time it gives
// per place the mean, p90 and max angle, the mean expected angle and the mean display-time offset, and the head
// speed's mean, p90 and max (records: pack_place, pack_speed; parser tools\rig\pose_drift.py in DCS Control).
//
// Header only, free of Windows, D3D and OpenXR. Not thread safe: the layer holds a lock around a session's window.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace xrfg::pose_drift {

// Set by the flight logger's initialize from `[diagnostics] pose_drift` (logging on), cleared at its shutdown.
inline std::atomic<bool> g_enabled{false};

[[nodiscard]] inline bool enabled() noexcept {
    return g_enabled.load(std::memory_order_relaxed);
}

struct Quat {
    double x{};
    double y{};
    double z{};
    double w{1.0};
};

constexpr double kDegreesPerRadian = 57.295779513082320876798;

// The angle, in degrees (0-180), of the rotation that takes `a` to `b`. q and -q are one rotation, and neither needs
// unit length. atan2 of the relative rotation's vector and scalar parts keeps small angles exact (acos of a dot
// product near 1 does not). A zero quaternion gives 0.
[[nodiscard]] inline double angle_deg(const Quat& a, const Quat& b) noexcept {
    // r = conj(a) * b
    const double w = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
    const double x = a.w * b.x - a.x * b.w - a.y * b.z + a.z * b.y;
    const double y = a.w * b.y + a.x * b.z - a.y * b.w - a.z * b.x;
    const double z = a.w * b.z - a.x * b.y + a.y * b.x - a.z * b.w;
    const double v = std::sqrt(x * x + y * y + z * z);
    if (!(v > 0.0) && !(std::fabs(w) > 0.0)) {
        return 0.0;
    }
    return 2.0 * std::atan2(v, std::fabs(w)) * kDegreesPerRadian;
}

// Degrees per second between two orientations `dt_ns` apart; 0 when dt is not in (0, max_dt_ns].
[[nodiscard]] inline double angular_speed_deg_s(
    const Quat& a, const Quat& b, std::int64_t dt_ns, std::int64_t max_dt_ns = 100'000'000) noexcept {
    if (dt_ns <= 0 || dt_ns > max_dt_ns) {
        return 0.0;
    }
    return angle_deg(a, b) * 1e9 / static_cast<double>(dt_ns);
}

enum Place : std::uint32_t {
    real = 0,
    first_synthetic = 1,
    second_synthetic = 2,
    repeat = 3,
};
constexpr std::size_t kPlaces = 4;
constexpr std::int64_t kWindowNs = 10'000'000'000;
constexpr std::int64_t kSpeedGapNs = 100'000'000;
// Samples kept for a p90, per place and window (10 s at 90 Hz is 900 images in all); past it mean and max still
// count every sample.
constexpr std::size_t kSampleCap = 4096;
// Record results: places 0-3 (pack_place), the window's head speed (pack_speed), a session's first sample (layer).
constexpr std::int64_t kSpeedResult = 8;
constexpr std::int64_t kStartResult = 9;

struct Stats {
    std::uint32_t count{};
    double mean{};
    double p90{};
    double max{};
};

// Nearest-rank p90 of the kept samples (reorders them); mean and max of every sample added.
class Series {
public:
    void add(double value) {
        ++count_;
        sum_ += value;
        max_ = (std::max)(max_, value);
        if (samples_.size() < kSampleCap) {
            samples_.push_back(static_cast<float>(value));
        }
    }
    [[nodiscard]] Stats take() {
        Stats stats{};
        stats.count = count_;
        if (count_ != 0) {
            stats.mean = sum_ / static_cast<double>(count_);
            stats.max = max_;
            const std::size_t n = samples_.size();
            const std::size_t rank = (n * 9 + 9) / 10; // ceil(0.9 n), 1-based
            const auto nth = samples_.begin() + static_cast<std::ptrdiff_t>(rank == 0 ? 0 : rank - 1);
            std::nth_element(samples_.begin(), nth, samples_.end());
            stats.p90 = *nth;
        }
        count_ = 0;
        sum_ = 0.0;
        max_ = 0.0;
        samples_.clear();
        return stats;
    }
    [[nodiscard]] std::uint32_t count() const noexcept { return count_; }

private:
    std::uint32_t count_{};
    double sum_{};
    double max_{};
    std::vector<float> samples_;
};

struct PlaceRecord {
    Stats angle;            // degrees, submitted vs predicted pose at the shown display time
    double expected_mean{}; // degrees, head speed x |rendered - shown|
    double offset_mean_ms{}; // rendered - shown display time, ms (positive: the pose is from a later time)
};

struct WindowRecord {
    std::uint64_t number{}; // from 1, per session
    std::int64_t span_ns{}; // display time from the window's first sample to its last
    std::array<PlaceRecord, kPlaces> places{};
    Stats speed;            // degrees per second
    std::uint32_t locate_failures{};
};

class Window {
public:
    // One image: its place, the orientation it is submitted with, the runtime's predicted orientation for the same
    // view at `shown_ns` (its display time), and `rendered_ns`, the display time its pose was located for (the
    // application's frame). True, with `out` filled and a new window started, when this sample closed a window
    // (it then counts in the new one).
    bool add(Place place, const Quat& submitted, const Quat& predicted, std::int64_t shown_ns,
             std::int64_t rendered_ns, WindowRecord* out) {
        const bool closed = close_if_due(shown_ns, out);
        // The head's speed between this image's predicted pose and the previous image's: only forward in display
        // time and over at most kSpeedGapNs (a longer gap leaves no speed, so no expected angle).
        if (has_last_ && shown_ns > last_shown_ns_) {
            if (shown_ns - last_shown_ns_ <= kSpeedGapNs) {
                last_speed_ = angular_speed_deg_s(last_predicted_, predicted, shown_ns - last_shown_ns_, kSpeedGapNs);
                speed_.add(last_speed_);
            } else {
                last_speed_ = 0.0;
            }
        }
        if (!has_last_ || shown_ns >= last_shown_ns_) {
            last_predicted_ = predicted;
            last_shown_ns_ = shown_ns;
            has_last_ = true;
        }
        const std::size_t p = place < kPlaces ? place : repeat;
        angles_[p].add(angle_deg(submitted, predicted));
        const double offset_ns = static_cast<double>(rendered_ns - shown_ns);
        expected_sum_[p] += last_speed_ * std::fabs(offset_ns) * 1e-9;
        offset_sum_ns_[p] += offset_ns;
        last_sample_ns_ = shown_ns;
        return closed;
    }
    // A sample the runtime could not give (xrLocateViews failed or the orientation was not valid).
    void note_failure() noexcept { ++failures_; }

    [[nodiscard]] WindowRecord take() {
        WindowRecord record{};
        record.number = ++windows_;
        record.span_ns = started_ ? last_sample_ns_ - start_ns_ : 0;
        for (std::size_t p = 0; p < kPlaces; ++p) {
            const std::uint32_t n = angles_[p].count();
            record.places[p].angle = angles_[p].take();
            record.places[p].expected_mean = n ? expected_sum_[p] / n : 0.0;
            record.places[p].offset_mean_ms = n ? offset_sum_ns_[p] / n * 1e-6 : 0.0;
            expected_sum_[p] = 0.0;
            offset_sum_ns_[p] = 0.0;
        }
        record.speed = speed_.take();
        record.locate_failures = failures_;
        failures_ = 0;
        started_ = false;
        return record;
    }

private:
    bool close_if_due(std::int64_t shown_ns, WindowRecord* out) {
        if (!started_) {
            started_ = true;
            start_ns_ = shown_ns;
            return false;
        }
        if (shown_ns - start_ns_ < kWindowNs) {
            return false;
        }
        const WindowRecord record = take();
        if (out != nullptr) {
            *out = record;
        }
        started_ = true;
        start_ns_ = shown_ns;
        return true;
    }

    std::array<Series, kPlaces> angles_;
    std::array<double, kPlaces> expected_sum_{};
    std::array<double, kPlaces> offset_sum_ns_{};
    Series speed_;
    std::uint32_t failures_{};
    std::uint64_t windows_{};
    bool started_{};
    std::int64_t start_ns_{};
    std::int64_t last_sample_ns_{};
    bool has_last_{};
    Quat last_predicted_{};
    std::int64_t last_shown_ns_{};
    double last_speed_{};
};

// The record's columns (op=pose_drift): result, dur_us, a, b, c.
struct Fields {
    std::int64_t result{};
    std::uint64_t dur_us{};
    std::uint64_t a{};
    std::uint64_t b{};
    std::uint64_t c{};
};

[[nodiscard]] inline std::uint64_t to_u32(double value) noexcept {
    if (!(value > 0.0)) {
        return 0;
    }
    return value >= 4294967295.0 ? 0xFFFFFFFFULL : static_cast<std::uint64_t>(std::llround(value));
}

// Place p (result = p): dur_us = samples; a = mean | p90 << 32, b = max | expected mean << 32 (angles in
// micro-degrees); c = the mean offset (rendered - shown, us, int32 two's complement) | window number << 32.
[[nodiscard]] inline Fields pack_place(const WindowRecord& record, std::size_t place) noexcept {
    const PlaceRecord& r = record.places[place < kPlaces ? place : repeat];
    const double offset_us = std::clamp(r.offset_mean_ms * 1000.0, -2147483648.0, 2147483647.0);
    const auto offset = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::llround(offset_us)));
    return Fields{
        static_cast<std::int64_t>(place),
        r.angle.count,
        to_u32(r.angle.mean * 1e6) | (to_u32(r.angle.p90 * 1e6) << 32),
        to_u32(r.angle.max * 1e6) | (to_u32(r.expected_mean * 1e6) << 32),
        static_cast<std::uint64_t>(offset) | ((record.number & 0xFFFFFFFFULL) << 32),
    };
}

// The window (result = kSpeedResult): dur_us = its span in us; a = mean | p90 << 32, b = max | samples << 32 (head
// speed in milli-degrees per second); c = locate failures | window number << 32.
[[nodiscard]] inline Fields pack_speed(const WindowRecord& record) noexcept {
    return Fields{
        kSpeedResult,
        static_cast<std::uint64_t>((std::max<std::int64_t>)(0, record.span_ns) / 1000),
        to_u32(record.speed.mean * 1e3) | (to_u32(record.speed.p90 * 1e3) << 32),
        to_u32(record.speed.max * 1e3) | (static_cast<std::uint64_t>(record.speed.count) << 32),
        static_cast<std::uint64_t>(record.locate_failures) | ((record.number & 0xFFFFFFFFULL) << 32),
    };
}

} // namespace xrfg::pose_drift
