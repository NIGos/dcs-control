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
//   turn()     at xrLocateViews: one answer per told display time, whoever asks and in whatever space
//   turn_view()   puts that answer into a view. The head itself is never turned: what DCS fixes to it stays calm.
// Header only, free of Windows, OpenXR and allocations. Not thread safe: the caller holds one lock.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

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
    double ahead_ms{};         // from the question to the light of its picture; 0 while the hand-over is not known
    double lead_ms{};          // the end of it that the runtime's answer leaves to the forecast
    double speed{}, degrees{};
};

// The turn of something fixed to the head at an angle of its own, in its own axes: `offset` is its orientation in the head
// (an eye's, of xrLocateViews in VIEW space).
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

// How far ahead the runtime's own answers reach, in ms. A runtime may answer for the asked time, or for a fixed time ahead at
// most, whatever was asked (Pimax: about 20 ms). Each answer is laid beside the way the head then really made: where on it does
// the answer lie? Fast turns count most. Until a movement has shown it the runtime is taken to predict everything: add nothing.
//
// A runtime that foresees the way and one that goes straight on at the head's speed are told apart by nothing in the answer, so
// each is measured in its own way and the longer of the two horizons holds: a forecast too much is worse than one too short.
class Horizon {
public:
    // Answers that reach to within this of the asked time are answers for that time, however far ahead the next one asks.
    static constexpr double kRest = 5.0;

    // At `at` the head was `head`; for `ahead_ms` later the runtime answered `answered`, from there in the head's axes.
    void ask(std::int64_t at, Quat head, Vec answered, double ahead_ms) noexcept {
        if (count_ < asked_.size()) {
            asked_[count_++] = {at, head, answered, ahead_ms};
        }
    }
    // `head_at(time)`: where the head was, up to `newest`. Takes the questions whose time has come.
    template <class HeadAt>
    void learn(std::int64_t newest, const HeadAt& head_at) noexcept {
        for (std::size_t i = 0; i < count_;) {
            const Asked& a = asked_[i];
            if (a.at + ns(a.ahead_ms) > newest) {
                ++i;
                continue;
            }
            weigh(a, [&](double ms) { return to_vector(multiply(conjugate(a.head), head_at(a.at + ns(ms)))); });
            asked_[i] = asked_[--count_];
        }
    }
    void drop() noexcept { count_ = 0; } // a gap or a recentre: the open questions have no answer

    // Infinite: as far as anyone asks, or not known yet.
    [[nodiscard]] double ms() const noexcept {
        return known_ && ms_ < reach_ - kRest ? ms_ : std::numeric_limits<double>::infinity();
    }

private:
    struct Asked {
        std::int64_t at{};
        Quat head;
        Vec answered;
        double ahead_ms{};
    };
    static constexpr double kEnough = 0.015 / kDegreesPerRadian; // radians per ms: one question in a turn of 15 deg/s
    [[nodiscard]] static std::int64_t ns(double ms) noexcept { return static_cast<std::int64_t>(ms * 1e6); }

    // One way to measure, summed over the questions.
    struct Fit {
        double along{}, asked_ms{}, power{};
        [[nodiscard]] double ms() const noexcept { return along / power; }
        // The answer's place on the straight line that touches the way `here` ms after the question.
        template <class Way>
        void add(const Asked& a, const Way& way, double here) noexcept {
            const double from = std::max(0.0, here - 6.0), to = std::min(a.ahead_ms, here + 6.0);
            const Vec rate = (way(to) - way(from)) * (1.0 / (to - from));
            const double weight = dot(rate, rate);
            along = along * kKept + dot(a.answered - way(here), rate) + here * weight;
            asked_ms = asked_ms * kKept + a.ahead_ms * weight;
            power = power * kKept + weight;
        }
    };
    static constexpr double kKept = 0.95;

    template <class Way>
    void weigh(const Asked& a, const Way& way) noexcept {
        foreseen_.add(a, way, std::min(ms_, a.ahead_ms));
        straight_on_.add(a, way, 0.0);
        if (std::min(foreseen_.power, straight_on_.power) >= kEnough * kEnough) {
            ms_ = std::max({0.0, foreseen_.ms(), straight_on_.ms()});
            reach_ = foreseen_.asked_ms / foreseen_.power;
            known_ = true;
        }
    }

    Fit foreseen_, straight_on_;
    double ms_{20.0}, reach_{};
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
                forget_path(); // a gap: the past says nothing
            }
        }
        if (samples_ > 1) {
            noise_.step(at(1).t, at(1).q, at(0).t, at(0).q, now, head);
        }
        newest_ = (newest_ + 1) % ring_.size();
        ring_[newest_] = {now, head};
        samples_ = std::min(samples_ + 1, ring_.size());
        horizon_.learn(now, [&](std::int64_t time) { return head_at(time); });
    }

    // The world was set anew (a recentre): the head's path so far does not lead to the next answer. What is known about the
    // runtime and its clock stays.
    void recentred() noexcept {
        forget_path();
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
        const double ahead = static_cast<double>(told - constant_ - now) * 1e-6 + s_.light_ms;
        if (!ready_ || !(ahead > 0.0)) {
            return keep(told, {});
        }
        if (samples_ > 0) {
            horizon_.ask(now, at_now, to_vector(multiply(conjugate(at_now), at_told)), ahead);
        }
        Turn out;
        const double left = ahead - horizon_.ms();
        if (noise_.quiet() && left > Horizon::kRest) {
            out = forecast(now, at_now, ahead - left, std::min(ahead, ahead - left + s_.longest_ms));
        }
        out.ahead_ms = ahead;
        return keep(told, out);
    }

    // How far ahead the runtime's own answers reach; infinite: as far as DCS asks, or not known yet.
    [[nodiscard]] double horizon_ms() const noexcept { return horizon_.ms(); }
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
    void forget_path() noexcept {
        samples_ = 0;
        horizon_.drop();
    }
    // The head's path between its samples; at its ends, the end.
    [[nodiscard]] Quat head_at(std::int64_t time) const noexcept {
        std::size_t back = 0;
        while (back + 1 < samples_ && at(back).t > time) {
            ++back;
        }
        const Sample& from = at(back);
        if (back == 0 || from.t >= time) {
            return from.q;
        }
        const Sample& to = at(back - 1);
        const double part = static_cast<double>(time - from.t) / static_cast<double>(to.t - from.t);
        return multiply(from.q, to_quat(to_vector(multiply(conjugate(from.q), to.q)) * part));
    }
    // Faster than any head since the last sample: the world was set anew and nobody said so.
    [[nodiscard]] bool jumped(std::int64_t now, Quat head) const noexcept {
        const double ms = samples_ > 0 ? static_cast<double>(now - at(0).t) * 1e-6 : 0.0;
        return ms > 0.0 && !(length(to_vector(multiply(conjugate(at(0).q), head))) * kDegreesPerRadian <= s_.fastest * ms * 1e-3 + 0.2);
    }
    [[nodiscard]] const Sample& at(std::size_t back) const noexcept { return ring_[(newest_ + ring_.size() - back) % ring_.size()]; }

    // The head's turn between two times after `now`, in ms: a straight line through the turn rates of the last window; each
    // rate weighs by the square of its step.
    [[nodiscard]] Turn forecast(std::int64_t now, Quat at_now, double from, double to) const noexcept {
        Turn out;
        out.lead_ms = to - from;
        if (samples_ < 2) {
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
        const double slow = std::max(0.0, -along) * s_.brake, faster = std::max(0.0, along) * s_.push;
        const auto way = [&](double ms) {
            const double braked = slow > 0.0 ? std::min(ms, speed / slow) : ms, pushed = std::min(ms, s_.push_ms);
            return speed * braked - 0.5 * slow * braked * braked + faster * (pushed * ms - 0.5 * pushed * pushed);
        };
        const double angle = std::min((way(to) - way(from)) * gate * s_.gain, s_.cap / kDegreesPerRadian);
        if (!(angle > 0.0) || !std::isfinite(angle)) {
            return out;
        }
        out.on = true;
        out.degrees = angle * kDegreesPerRadian;
        out.by = to_quat(v * (angle / speed));
        return out;
    }

    Settings s_;
    Horizon horizon_;
    RestNoise noise_;
    std::array<Sample, 32> ring_{};
    std::size_t newest_{}, samples_{};
    std::array<std::int64_t, 9> late_{};
    std::size_t late_count_{};
    std::int64_t constant_{};
    bool ready_{};
    std::array<Kept, 16> kept_{};
    std::size_t kept_count_{};
};

} // namespace xrfg::edge_lead
