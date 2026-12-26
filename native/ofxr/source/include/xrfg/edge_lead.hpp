#pragma once
// "Fast head-turn compensation" (docs/EDGE_LEAD.md): how far the head will have turned when the picture DCS is about to draw lights up.
//
// Only directions are turned. A view keeps the place the runtime gave it, bit for bit, and its picture is submitted with
// the turned pose: two pictures from one point differ by a turn alone, at every distance, so the runtime corrects a wrong
// forecast exactly and only the picture's edge moves.
//
// The caller:
//   sample()   with every answer for the head it gets, about one per refresh
//   shown()    when a real picture is handed over: the display time DCS was told, and the time of the hand-over
//   turn()     at xrLocateViews and xrLocateSpace: one answer per told display time, whoever asks and in whatever space
//   turn_view(), turn_head(), turn_in_head()   put that answer into the three kinds of poses that carry the head
// Header only, free of Windows, OpenXR and allocations. Not thread safe: the caller holds one lock.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace xrfg::edge_lead {

constexpr double kDegreesPerRadian = 57.29577951308232;

struct Vec {
    double x{}, y{}, z{};
};
inline Vec operator+(Vec a, Vec b) noexcept { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec operator-(Vec a, Vec b) noexcept { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec operator*(Vec a, double s) noexcept { return {a.x * s, a.y * s, a.z * s}; }
inline double dot(Vec a, Vec b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline double length(Vec a) noexcept { return std::sqrt(dot(a, a)); }

struct Quat {
    double x{}, y{}, z{}, w{1.0};
};
inline Quat multiply(Quat a, Quat b) noexcept {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Quat conjugate(Quat q) noexcept { return {-q.x, -q.y, -q.z, q.w}; }
inline Vec rotate(Quat q, Vec v) noexcept {
    const Quat r = multiply(multiply(q, {v.x, v.y, v.z, 0.0}), conjugate(q));
    return {r.x, r.y, r.z};
}
// The rotation vector of a unit quaternion, the short way round (radians), and back.
inline Vec to_vector(Quat q) noexcept {
    if (q.w < 0.0) {
        q = {-q.x, -q.y, -q.z, -q.w};
    }
    const double n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
    const double s = n > 1e-12 ? 2.0 * std::atan2(n, q.w) / n : 2.0;
    return {q.x * s, q.y * s, q.z * s};
}
inline Quat to_quat(Vec v) noexcept {
    const double a = length(v), s = a > 1e-12 ? std::sin(a * 0.5) / a : 0.5;
    return {v.x * s, v.y * s, v.z * s, std::cos(a * 0.5)};
}
[[nodiscard]] inline bool usable(Quat q) noexcept {
    const double n = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    return n > 0.98 && n < 1.02; // false for anything that is not a number too
}

struct Settings {
    double window_ms{33.0};    // the speed and its change come from this much of the past
    double quiet{5.0};         // deg/s: below it nothing is added
    double moving{15.0};       // deg/s: from here on the whole forecast
    double brake{1.0};         // share of a measured slow-down that is believed
    double push{0.3};          // share of a measured speed-up that is believed, for push_ms
    double push_ms{40.0};
    double gain{0.9};
    double cap{15.0};          // degrees
    double fastest{720.0};     // deg/s: more is a recentre, not a head
    double light_ms{0.0};      // added to the lead: from the hand-over to the light, `[ofxr] edge_lead_light_ms`
    double longest_ms{130.0};

    // For the forecast alone.
    [[nodiscard]] static Settings designed() noexcept { return {}; }
    // With the soft rim, which takes the small errors: slow looks at instruments stay as they are.
    [[nodiscard]] static Settings calm() noexcept {
        Settings s;
        s.window_ms = 55.0;
        s.quiet = 15.0;
        s.moving = 40.0;
        s.brake = 0.5;
        s.push = 0.0;
        return s;
    }
};

// `by`: the turn in the head's own axes (drawn head = given head * by). Off: nothing may be touched.
struct Turn {
    bool on{};
    Quat by{};
    double lead_ms{}, speed{}, degrees{};
};

// The turn of something fixed to the head at an angle of its own, in its own axes: `offset` is its orientation in the head
// (an eye's of xrLocateViews in VIEW space, a VIEW space's own offset).
[[nodiscard]] inline Quat turn_of(const Turn& t, Quat offset) noexcept {
    return multiply(multiply(conjugate(offset), t.by), offset);
}

namespace detail {
inline Quat load(const float q[4]) noexcept { return {q[0], q[1], q[2], q[3]}; }
inline void store(Quat from, float q[4]) noexcept {
    q[0] = static_cast<float>(from.x);
    q[1] = static_cast<float>(from.y);
    q[2] = static_cast<float>(from.z);
    q[3] = static_cast<float>(from.w);
}
} // namespace detail
// x, y, z, w as in XrQuaternionf. A view: its place stays with the caller, untouched.
inline void turn_view(const Turn& t, Quat eye_in_head, float orientation[4]) noexcept {
    if (t.on) {
        detail::store(multiply(detail::load(orientation), turn_of(t, eye_in_head)), orientation);
    }
}
// VIEW located in the world: its place stays too.
inline void turn_head(const Turn& t, float orientation[4]) noexcept {
    if (t.on) {
        detail::store(multiply(detail::load(orientation), t.by), orientation);
    }
}
// Anything located in VIEW (a gaze, a controller, the world): the same thing seen from the turned head.
inline void turn_in_head(const Turn& t, float position[3], float orientation[4]) noexcept {
    if (t.on) {
        const Quat back = conjugate(t.by);
        const Vec p = rotate(back, {position[0], position[1], position[2]});
        position[0] = static_cast<float>(p.x);
        position[1] = static_cast<float>(p.y);
        position[2] = static_cast<float>(p.z);
        detail::store(multiply(back, detail::load(orientation)), orientation);
    }
}

// How much of the way to the asked display time the runtime's own answers cover: the turn between its answer for now and
// its answer for that time, against the turn the head had really made when that time came. 1 (all of it: add nothing)
// until a movement has shown it, and from kPredicts on: such a runtime is left alone.
class Cover {
public:
    static constexpr double kPredicts = 0.6;
    void step(Vec travel, double ms) noexcept {
        for (std::size_t i = 0; i < count_;) {
            Asked& a = asked_[i];
            a.seen = a.seen + travel * std::min(1.0, a.left / ms);
            a.left -= ms;
            if (a.left > 0.0) {
                ++i;
                continue;
            }
            along_ = along_ * 0.95 + dot(a.answered, a.seen);
            power_ = power_ * 0.95 + dot(a.seen, a.seen);
            if (power_ >= kEnough) {
                share_ = std::clamp(along_ / power_, 0.0, 1.0);
                known_ = true;
            }
            asked_[i] = asked_[--count_];
        }
    }
    void ask(Vec answered, double ahead_ms) noexcept {
        if (count_ < asked_.size()) {
            asked_[count_++] = {answered, {}, ahead_ms};
        }
    }
    void drop() noexcept { count_ = 0; } // a gap or a recentre: the open questions have no answer
    [[nodiscard]] double share() const noexcept { return known_ && share_ < kPredicts ? share_ : 1.0; }

private:
    struct Asked {
        Vec answered;
        Vec seen;
        double left{};
    };
    // As much movement as 15 deg/s over 50 ms.
    static constexpr double kEnough = (15.0 / kDegreesPerRadian * 0.05) * (15.0 / kDegreesPerRadian * 0.05);
    double along_{}, power_{}, share_{1.0};
    bool known_{};
    std::array<Asked, 16> asked_{};
    std::size_t count_{};
};

// How much the runtime's answers shake while the head is at rest, in degrees per axis. A shake at rest would become a shake
// of the drawn picture, many times larger, so above kMost there is no forecast until it is below kLess again.
//
// Three answers in a row: how far the middle one lies from the straight way between the other two. Real changes of speed
// add to that, so the quieter quarter of 64 of them counts, and of the last 16 such blocks (about 12 s) the quietest.
class RestNoise {
public:
    static constexpr double kMost = 0.03, kLess = 0.02;
    void step(std::int64_t t0, Quat q0, std::int64_t t1, Quat q1, std::int64_t t2, Quat q2) noexcept {
        const double part = static_cast<double>(t1 - t0) / static_cast<double>(t2 - t0);
        const Vec off = to_vector(multiply(conjugate(q0), q1)) - to_vector(multiply(conjugate(q0), q2)) * part;
        off_[off_count_++] = length(off) / std::sqrt(1.0 + part * part + (1.0 - part) * (1.0 - part));
        if (off_count_ < off_.size()) {
            return;
        }
        off_count_ = 0;
        std::nth_element(off_.begin(), off_.begin() + off_.size() / 4, off_.end());
        // 1.101: the lower quarter of the length of three normal numbers.
        blocks_[block_count_++ % blocks_.size()] = off_[off_.size() / 4] / 1.101 * kDegreesPerRadian;
        degrees_ = *std::min_element(blocks_.begin(), blocks_.begin() + std::min(block_count_, blocks_.size()));
        quiet_ = degrees_ <= (quiet_ ? kMost : kLess);
    }
    [[nodiscard]] bool quiet() const noexcept { return quiet_; } // false until the first block is full
    [[nodiscard]] double degrees() const noexcept { return degrees_; }

private:
    std::array<double, 64> off_{};
    std::size_t off_count_{};
    std::array<double, 16> blocks_{};
    std::size_t block_count_{};
    double degrees_{};
    bool quiet_{};
};

class EdgeLead {
public:
    explicit EdgeLead(const Settings& settings = Settings::designed()) noexcept : s_(settings) {}
    // Takes effect at the next display time.
    void settings(const Settings& settings) noexcept { s_ = settings; }
    // A new session: another clock, another runtime state.
    void reset() noexcept { *this = EdgeLead(s_); }

    // `now` in ns on the caller's clock; `head`: VIEW as the runtime answers for now, in a space that does not move.
    void sample(std::int64_t now, Quat head) noexcept {
        if (!usable(head)) {
            return;
        }
        if (samples_ > 0) {
            const double ms = static_cast<double>(now - at(0).t) * 1e-6;
            if (ms <= 0.0) {
                return;
            }
            if (jumped(now, head)) {
                recentred();
            } else if (ms > 100.0) {
                samples_ = 0; // a gap: the past says nothing
            }
        }
        if (samples_ > 1) {
            noise_.step(at(1).t, at(1).q, at(0).t, at(0).q, now, head);
        }
        newest_ = (newest_ + 1) % ring_.size();
        ring_[newest_] = {now, head};
        samples_ = std::min(samples_ + 1, ring_.size());
    }

    // The world was set anew (a recentre): the head's path so far does not lead to the next answer. What is known about the
    // runtime and its clock stays.
    void recentred() noexcept {
        samples_ = 0;
        asked_ = 0;
        cover_.drop();
    }

    // `told`: the display time DCS had for this picture. Its distance to the hand-over is one constant per session (the two
    // clocks and the layer's target), whatever the cadence.
    void shown(std::int64_t told, std::int64_t handed_over) noexcept {
        late_[late_count_++ % late_.size()] = told - handed_over;
        std::array<std::int64_t, 9> sorted = late_;
        const std::size_t n = std::min(late_count_, late_.size());
        std::nth_element(sorted.begin(), sorted.begin() + n / 2, sorted.begin() + n);
        constant_ = sorted[n / 2];
        ready_ = n >= 5;
    }

    // `at_now`, `at_told`: VIEW as the runtime answers for now and for the told time, in the space of sample().
    [[nodiscard]] Turn turn(std::int64_t told, std::int64_t now, Quat at_now, Quat at_told) noexcept {
        for (const Kept& k : kept_) {
            if (k.used && k.told == told) {
                return k.turn;
            }
        }
        if (!usable(at_now) || !usable(at_told)) {
            return keep(told, {});
        }
        if (jumped(now, at_now)) { // since the last sample, which the caller takes only every few ms
            recentred();
            sample(now, at_now);
        }
        const double gap = static_cast<double>(now - asked_) * 1e-6;
        if (asked_ != 0 && gap > 0.0 && gap <= 100.0) {
            cover_.step(to_vector(multiply(conjugate(asked_head_), at_now)), gap);
        } else {
            cover_.drop();
        }
        asked_ = now;
        asked_head_ = at_now;
        const double ahead = static_cast<double>(told - constant_ - now) * 1e-6 + s_.light_ms;
        if (ready_ && ahead > 0.0) {
            cover_.ask(to_vector(multiply(conjugate(at_now), at_told)), ahead);
        }
        if (!ready_ || !noise_.quiet() || cover_.share() >= Cover::kPredicts) {
            return keep(told, {});
        }
        return keep(told, forecast(now, at_now, std::clamp(ahead * (1.0 - cover_.share()), 0.0, s_.longest_ms)));
    }

    [[nodiscard]] double share() const noexcept { return cover_.share(); }
    [[nodiscard]] double noise_deg() const noexcept { return noise_.degrees(); }

private:
    struct Sample {
        std::int64_t t{};
        Quat q{};
    };
    struct Kept {
        std::int64_t told{};
        Turn turn{};
        bool used{};
    };
    Turn keep(std::int64_t told, const Turn& turn) noexcept {
        kept_[kept_count_++ % kept_.size()] = {told, turn, true};
        return turn;
    }
    // Faster than any head since the last sample: the world was set anew and nobody said so.
    [[nodiscard]] bool jumped(std::int64_t now, Quat head) const noexcept {
        const double ms = samples_ > 0 ? static_cast<double>(now - at(0).t) * 1e-6 : 0.0;
        return ms > 0.0 && !(length(to_vector(multiply(conjugate(at(0).q), head))) * kDegreesPerRadian <= s_.fastest * ms * 1e-3 + 0.2);
    }
    [[nodiscard]] const Sample& at(std::size_t back) const noexcept { return ring_[(newest_ + ring_.size() - back) % ring_.size()]; }

    // A straight line through the turn rates of the last window; each rate weighs by the square of its step.
    [[nodiscard]] Turn forecast(std::int64_t now, Quat at_now, double lead) const noexcept {
        Turn out;
        out.lead_ms = lead;
        if (!(lead > 0.0) || samples_ < 2) {
            return out;
        }
        std::array<Vec, 16> rate{};
        std::array<double, 16> middle{}, weight{};
        std::size_t n = 0;
        Quat newer = at_now;
        double t1 = 0.0;
        for (std::size_t i = 0; i < samples_ && n < rate.size(); ++i) {
            const double t0 = static_cast<double>(at(i).t - now) * 1e-6;
            if (t1 - t0 < 4.0) {
                continue; // the sample just before the call adds only noise
            }
            if (t0 < -s_.window_ms - 6.0) {
                break;
            }
            const double ms = t1 - t0;
            rate[n] = to_vector(multiply(conjugate(at(i).q), newer)) * (1.0 / ms);
            middle[n] = 0.5 * (t0 + t1);
            weight[n] = ms * ms;
            ++n;
            newer = at(i).q;
            t1 = t0;
        }
        if (n == 0) {
            return out;
        }
        double sum = 0.0, centre = 0.0;
        Vec mean{};
        for (std::size_t i = 0; i < n; ++i) {
            sum += weight[i];
            centre += weight[i] * middle[i];
            mean = mean + rate[i] * weight[i];
        }
        centre /= sum;
        mean = mean * (1.0 / sum);
        double spread = 0.0;
        Vec slope{};
        for (std::size_t i = 0; i < n; ++i) {
            const double d = middle[i] - centre;
            spread += weight[i] * d * d;
            slope = slope + rate[i] * (weight[i] * d);
        }
        slope = n > 1 && spread > 0.0 ? slope * (1.0 / spread) : Vec{};
        const Vec v = mean - slope * centre;
        const double speed = length(v);
        // The gate looks at the newer half, unfitted: the fit is the noisier of the two.
        double newer_sum = 0.0;
        Vec newer_mean{};
        for (std::size_t i = 0; i < std::max<std::size_t>(1, n / 2); ++i) {
            newer_sum += weight[i];
            newer_mean = newer_mean + rate[i] * weight[i];
        }
        out.speed = length(newer_mean) / newer_sum * kDegreesPerRadian * 1e3;
        const double r = std::clamp((out.speed - s_.quiet) / std::max(1e-9, s_.moving - s_.quiet), 0.0, 1.0);
        const double gate = r * r * (3.0 - 2.0 * r);
        if (!(gate > 0.0) || !(speed > 1e-9)) {
            return out;
        }
        const double along = dot(slope, v) / speed;
        double way = 0.0;
        if (along < 0.0 && s_.brake > 0.0) {
            const double slow = -along * s_.brake, until = std::min(lead, speed / slow);
            way = speed * until - 0.5 * slow * until * until;
        } else {
            const double faster = std::max(0.0, along) * s_.push, during = std::min(lead, s_.push_ms);
            way = speed * lead + faster * (during * lead - 0.5 * during * during);
        }
        const double angle = std::min(way * gate * s_.gain, s_.cap / kDegreesPerRadian);
        if (!(angle > 0.0) || !std::isfinite(angle)) {
            return out;
        }
        out.on = true;
        out.degrees = angle * kDegreesPerRadian;
        out.by = to_quat(v * (angle / speed));
        return out;
    }

    Settings s_;
    Cover cover_;
    RestNoise noise_;
    std::array<Sample, 32> ring_{};
    std::size_t newest_{}, samples_{};
    std::array<std::int64_t, 9> late_{};
    std::size_t late_count_{};
    std::int64_t constant_{};
    bool ready_{};
    std::array<Kept, 16> kept_{};
    std::size_t kept_count_{};
    std::int64_t asked_{};
    Quat asked_head_{};
};

} // namespace xrfg::edge_lead
