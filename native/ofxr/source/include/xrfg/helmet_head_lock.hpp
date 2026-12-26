#pragma once
// DCS Control (0230): helmet symbols head-locked on the headset (GitHub #64).
//
// Every image of a pair goes to the runtime with its real frame's render pose: the synthetic is composed in the
// current real frame's camera (hud_symbology.hpp, 0055), and the runtime's reprojection carries it from that pose to
// the head pose it predicts for the image's own display time. That is right for the world and for the collimated HUD,
// but a helmet symbol (class 2: IHADSS, JHMCS, HMCS) is fixed to the head, and 0049 re-added it at the same pixel of
// the synthetic: the reprojection then moved it with the world, by the head's rotation between the render pose and
// the synthetic's display time. In the 0.7.5 package of GitHub #64 (Pimax Crystal Light, 72 Hz, 2X) the synthetic was
// shown one refresh (13.4-13.9 ms) before its real frame's render time, and in one stretch of the second flight 8 ms
// before it while the real frame was 22 ms off as well: a step of head speed x that time between each synthetic and
// its real frame, the "reticle at the sim's frame rate" the pilot saw (a sawtooth at the application's rate).
//
// The fix: the synthetic's helmet symbology is placed where the reprojection will take it back to the place it had in
// its own frame. For a target pixel t (a ray in the submitted, i.e. target, camera) the runtime shows the direction
// conj(q_display) * q_target * t in the eye's camera at the display time; the helmet symbol belongs at its own
// frame's direction h (head-locked: the same tangent in every eye camera). So the re-add reads the source frame's
// helmet symbology at h = rotate(conj(q_display) * q_target, t) through the source frame's tangents: the same mapping
// as the collimated part's, with the predicted display pose in place of the source frame's pose (HudRotation::
// helmet_to_source). With no rotation it is 0049's "where it was" (and the foveated layers' "by its tangents").
//
// q_display is the runtime's own prediction (xrLocateViews in the layer's space) for the time the image will be
// shown. That time is the real frame's display time plus the offset the presenter actually showed images planned
// that many refreshes before their real frame at, in the last few pairs (ShownOffsets, measured at every runtime
// xrEndFrame the layer makes), or, before there are enough samples, the planned one: periods_before refreshes
// earlier. The key is the refreshes before the real frame, not the synthetic's number in its pair: at 2X the first
// synthetic is one refresh before its real frame, at 3X the first is two and the second one, and a 3X late-skip
// frame's only synthetic sits in the second's slot (one). So a cadence switch finds the right history at once, and
// a skip-led frame reads the slot it is shown in. Free cadence's slot frames, primes and repeats are not recorded.
// Header only, free of Windows, D3D and OpenXR; not thread safe (the layer holds a lock around a session's tracker).
#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

namespace xrfg::helmet_head_lock {

// Refreshes before its real frame a synthetic of a pair is planned at: 1 or 2. 0 is the real frame itself, and
// marks an image that is not recorded (a repeat, a prime, a free cadence slot frame).
constexpr std::uint32_t kMaxPeriodsBefore = 2;
// The offsets kept per key, their median used once kMinSamples were seen.
constexpr std::size_t kSamples = 8;
constexpr std::size_t kMinSamples = 3;
// Offsets beyond this are not a pair's place (a stall, a resync): not recorded.
constexpr std::int64_t kMaxOffsetNs = 250'000'000;
// Two images handed to the runtime this far apart in shown time (either way): a stall, a pause, a resync; the
// history starts over. The presenter hands one over every refresh, the inline path every application frame.
constexpr std::int64_t kStallNs = 200'000'000;

// Shown minus rendered display time by refreshes before the real frame, from the images the layer hands to the
// runtime.
class ShownOffsets {
public:
    // `periods_before`: as planned for the image (1..kMaxPeriodsBefore a pair's synthetic, recorded; anything else
    // only marks the time, for the stall test). A shown time <= 0 is ignored.
    void note(std::uint32_t periods_before, std::int64_t shown, std::int64_t rendered) noexcept {
        if (shown <= 0) {
            return;
        }
        if (last_shown_ > 0 && (shown - last_shown_ > kStallNs || last_shown_ - shown > kStallNs)) {
            clear();
        }
        last_shown_ = shown;
        if (periods_before == 0 || periods_before > kMaxPeriodsBefore || rendered <= 0) {
            return;
        }
        const std::int64_t offset = shown - rendered;
        if (offset > kMaxOffsetNs || offset < -kMaxOffsetNs) {
            return;
        }
        Ring& ring = rings_[periods_before];
        ring.values[ring.next] = offset;
        ring.next = (ring.next + 1U) % kSamples;
        ring.count = std::min<std::size_t>(ring.count + 1U, kSamples);
    }

    // The median of the key's last offsets; nothing before kMinSamples.
    [[nodiscard]] std::optional<std::int64_t> offset(std::uint32_t periods_before) const noexcept {
        if (periods_before == 0 || periods_before > kMaxPeriodsBefore ||
            rings_[periods_before].count < kMinSamples) {
            return std::nullopt;
        }
        const Ring& ring = rings_[periods_before];
        std::array<std::int64_t, kSamples> sorted{};
        std::copy_n(ring.values.begin(), ring.count, sorted.begin());
        std::sort(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(ring.count));
        const std::size_t half = ring.count / 2U;
        return ring.count % 2U != 0U ? sorted[half] : (sorted[half - 1U] + sorted[half]) / 2;
    }

    // The display period the offsets are measured at: one that changes by more than 1/16 (the headset's refresh
    // rate changed) starts the history over. 0 (not known) changes nothing.
    void set_period(std::int64_t period) noexcept {
        if (period <= 0) {
            return;
        }
        if (period_ > 0 && (period - period_ > period_ / 16 || period_ - period > period_ / 16)) {
            clear();
        }
        period_ = period;
    }

    // Everything forgotten (a session state change, a recentre).
    void reset() noexcept {
        clear();
        last_shown_ = 0;
        period_ = 0;
    }

    // How often the history started over (stalls, period changes, resets), for the records.
    [[nodiscard]] std::uint32_t restarts() const noexcept {
        return restarts_;
    }

private:
    struct Ring {
        std::array<std::int64_t, kSamples> values{};
        std::size_t next{};
        std::size_t count{};
    };
    void clear() noexcept {
        rings_ = {};
        ++restarts_;
    }
    std::array<Ring, kMaxPeriodsBefore + 1U> rings_{};
    std::int64_t last_shown_{};
    std::int64_t period_{};
    std::uint32_t restarts_{};
};

// The refreshes before its real frame that synthetic output `output` (0 the first, 1 the second at 3X) of a frame of
// `frames` refreshes is planned at; `skip_led`: a 3X late-skip frame, whose only synthetic takes the second's slot.
// 0 for an output the frame does not have.
[[nodiscard]] constexpr std::uint32_t periods_before(
    std::uint32_t frames, bool skip_led, std::uint32_t output) noexcept {
    const std::uint32_t index = (skip_led ? 1U : 0U) + output;
    return frames > index + 1U ? frames - 1U - index : 0U;
}

// When the synthetic planned `periods_before` refreshes before its real frame (rendered for `rendered`) will be
// shown: by the offsets measured for that key, else `periods_before` refreshes of `period` before it (the plan). 0
// when nothing is known.
[[nodiscard]] inline std::int64_t display_time(const ShownOffsets& offsets, std::int64_t rendered,
    std::uint32_t periods_before, std::int64_t period) noexcept {
    if (rendered <= 0 || periods_before == 0) {
        return 0;
    }
    if (const auto measured = offsets.offset(periods_before)) {
        const std::int64_t time = rendered + *measured;
        return time > 0 ? time : 0;
    }
    if (period <= 0) {
        return 0;
    }
    const std::int64_t time = rendered - static_cast<std::int64_t>(periods_before) * period;
    return time > 0 ? time : 0;
}

// The display period the plan steps back by: the continuous presenter's (the scanout it paces to) while it runs,
// else the smallest the runtime reported to the application's own waits (kept only while the presenter is off).
[[nodiscard]] constexpr std::int64_t planning_period(std::int64_t presenter_period, std::int64_t runtime_minimum) noexcept {
    return presenter_period > 0 ? presenter_period : (runtime_minimum > 0 ? runtime_minimum : 0);
}

// A frame's synthetic display times, per output (0 the first synthetic, 1 the second at 3X): 0 for an output the
// frame does not have or whose time is not known. `measured`: bit `output` set where the time is a measured one.
struct PlannedTimes {
    std::array<std::int64_t, 2> time{};
    std::uint32_t measured{};
};

// The display times of a frame of `frames` refreshes whose real frame is rendered for `rendered`: `skip_led` a 3X
// late-skip frame (one synthetic, in the second's slot), `extra` a second synthetic follows the first. Each output
// on its own: one without a time leaves the other as it is.
[[nodiscard]] inline PlannedTimes plan_times(const ShownOffsets& offsets, std::int64_t rendered, std::uint32_t frames,
    bool skip_led, bool extra, std::int64_t period) noexcept {
    PlannedTimes planned{};
    const std::uint32_t outputs = extra ? 2U : 1U;
    for (std::uint32_t output = 0; output < outputs; ++output) {
        const std::uint32_t before = periods_before(frames, skip_led, output);
        planned.time[output] = display_time(offsets, rendered, before, period);
        if (planned.time[output] > 0 && offsets.offset(before)) {
            planned.measured |= 1U << output;
        }
    }
    return planned;
}

struct Quat {
    float x{};
    float y{};
    float z{};
    float w{1.0F};
};

// conj(display) * target, normalised: a target camera ray into the eye camera at the display time. Both orientations
// in the same space; neither needs unit length. Nothing for a zero or non-finite one.
[[nodiscard]] inline std::optional<Quat> target_to_display(const Quat& display, const Quat& target) noexcept {
    const auto norm = [](const Quat& q) {
        return std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    };
    const float nd = norm(display);
    const float nt = norm(target);
    if (!(nd > 1.0e-6F) || !(nt > 1.0e-6F) || !std::isfinite(nd) || !std::isfinite(nt)) {
        return std::nullopt;
    }
    const Quat a{-display.x / nd, -display.y / nd, -display.z / nd, display.w / nd};
    const Quat b{target.x / nt, target.y / nt, target.z / nt, target.w / nt};
    Quat r{a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
    const float nr = norm(r);
    if (!(nr > 1.0e-6F) || !std::isfinite(nr)) {
        return std::nullopt;
    }
    r = {r.x / nr, r.y / nr, r.z / nr, r.w / nr};
    if (r.w < 0.0F) { // the same rotation, the short way round
        r = {-r.x, -r.y, -r.z, -r.w};
    }
    return r;
}

// The angle of a unit quaternion's rotation, in degrees (for the records).
[[nodiscard]] inline double angle_deg(const Quat& q) noexcept {
    const double v = std::sqrt(static_cast<double>(q.x) * q.x + static_cast<double>(q.y) * q.y +
        static_cast<double>(q.z) * q.z);
    return 2.0 * std::atan2(v, std::fabs(static_cast<double>(q.w))) * 57.295779513082320876798;
}

// D_i = inverse(display_i)*target takes submitted rays to the displayed eye.
// Backward lookup inverse(D_real)*D_syn places h at inverse(lookup)*h.
// Displayed there it becomes D_real*h. A missing/bad R keeps 0230.
inline std::optional<Quat> lookup(Quat synthetic, Quat target, const Quat* real) noexcept {
    const auto s = target_to_display(synthetic, target);
    if (!real || !s) return s;
    const auto r = target_to_display(*real, target);
    return r ? target_to_display(*r, *s) : s;
}

// DCS Control (0274): the head's turn between a synthetic and its real frame, for the pair-relative lookup at 3X
// (and at 2X unless `[ofxr] hud_helmet_head_turn_2x=0`). lookup() needs only the turn from the synthetic's display to the
// real frame's. Pimax's runtime answers xrLocateViews with nearly the same pose for both times (a pilot's flight of
// 2026-12-18: 0.07-0.10 of the turn the head then made between the two), so the pair of locates 0242 makes cancels
// little of it there. The head's turn rate is measured instead, from the poses located at successive frames, and
// carried over the refreshes between the images. A runtime that does predict is told by its own answers and used.

using Turn = std::array<double, 3>; // a rotation vector, radians, in the first pose's axes

// The turn from pose `a` to pose `b`; nothing for a zero or non-finite pose.
[[nodiscard]] inline std::optional<Turn> turn_between(const Quat& a, const Quat& b) noexcept {
    const auto q = target_to_display(a, b); // conj(a) * b
    if (!q) {
        return std::nullopt;
    }
    const double v = std::sqrt(static_cast<double>(q->x) * q->x + static_cast<double>(q->y) * q->y +
        static_cast<double>(q->z) * q->z);
    const double scale = v > 1.0e-9 ? 2.0 * std::atan2(v, static_cast<double>(q->w)) / v : 2.0;
    return Turn{q->x * scale, q->y * scale, q->z * scale};
}

// Pose `a` after `turn` times `factor`.
[[nodiscard]] inline std::optional<Quat> turned(const Quat& a, const Turn& turn, double factor) noexcept {
    const Turn r{turn[0] * factor, turn[1] * factor, turn[2] * factor};
    const double angle = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    const double scale = angle > 1.0e-9 ? std::sin(angle * 0.5) / angle : 0.5;
    const Quat step{static_cast<float>(r[0] * scale), static_cast<float>(r[1] * scale),
        static_cast<float>(r[2] * scale), static_cast<float>(std::cos(angle * 0.5))};
    return target_to_display({-a.x, -a.y, -a.z, a.w}, step); // a * step
}

// Where a pair's real pose came from: none (0230's lookup stays), the runtime's own answer, the measured turn.
enum class RealSource : std::uint32_t { none, runtime, measured };

// A pair's eye orientations: per synthetic output and eye, and the real frame's per eye, all in one space.
struct PairEyes {
    std::array<bool, 2> valid{};
    std::array<std::array<Quat, 2>, 2> synthetic{};
    std::array<Quat, 2> real{};
    RealSource source{};
};

// Whether a frame of `frames` refreshes takes its real pose from HeadTurn: 3X (its late-skip frames too), and 2X
// unless switched off. 2X then keeps 0242's pair of locates.
[[nodiscard]] constexpr bool uses_head_turn(std::uint32_t frames, bool at_2x) noexcept {
    return frames == 3U || (frames == 2U && at_2x);
}

class HeadTurn {
public:
    // Poses located this far apart give a rate; a longer gap starts over.
    static constexpr std::int64_t kMinGapNs = 4'000'000;
    static constexpr std::int64_t kMaxGapNs = 100'000'000;
    static constexpr double kMaxTurn = 0.5; // radians between two samples: a recentre, not a head
    static constexpr double kKeep = 0.95;   // the runtime comparison's memory, per frame
    static constexpr double kSeen = 7.6e-7; // radians squared (0.05 degrees): less motion says nothing

    // A frame's located eyes, at the monotonic time `now` of the call. `space`: the space they are in.
    void note(std::uint64_t space, std::int64_t now, const std::array<Quat, 2>& eyes) noexcept {
        const std::int64_t gap = now - at_;
        const bool follows = at_ > 0 && space == space_ && gap <= kMaxGapNs && gap > 0;
        if (!follows) {
            agreement_ = {};
        }
        rated_ = false;
        if (follows && gap >= kMinGapNs) {
            rated_ = true;
            for (std::size_t eye = 0; eye < eyes.size(); ++eye) {
                const auto turn = turn_between(eyes_[eye], eyes[eye]);
                if (!turn || (*turn)[0] * (*turn)[0] + (*turn)[1] * (*turn)[1] + (*turn)[2] * (*turn)[2] >
                        kMaxTurn * kMaxTurn) {
                    rated_ = false;
                    break;
                }
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    rate_[eye][axis] = (*turn)[axis] / static_cast<double>(gap);
                }
            }
        }
        space_ = space;
        at_ = now;
        eyes_ = eyes;
    }

    // The output whose synthetic is shown nearest its real frame; outputs without a pose are passed over. 2: none.
    [[nodiscard]] static std::uint32_t nearest(const std::array<bool, 2>& valid,
        const std::array<std::uint32_t, 2>& before) noexcept {
        std::uint32_t best = 2;
        for (std::uint32_t output = 0; output < 2U; ++output) {
            if (valid[output] && before[output] != 0 && (best == 2U || before[output] < before[best])) {
                best = output;
            }
        }
        return best;
    }

    // Gives every synthetic of the pair the same real frame to be placed against. `before`: periods_before per
    // output; `runtime`: the runtime's answer for the real frame's display time, null when it gave none. With the
    // measured turn both synthetics are set back from that one real pose. Without either the source is none.
    // `calm`: the measured turn counts only from kCalmFrom degrees a second on, whole at kCalmWhole. At 2X the step is one
    // refresh, and in a slow head the turn's own change is as large as the step it takes away.
    void align(PairEyes& pair, const std::array<std::uint32_t, 2>& before, std::int64_t period,
        const std::array<Quat, 2>* runtime, bool calm = false) noexcept {
        pair.source = RealSource::none;
        const std::uint32_t base = nearest(pair.valid, before);
        if (base == 2U || period <= 0) {
            return;
        }
        const double ahead = static_cast<double>(before[base]) * static_cast<double>(period);
        const std::array<Quat, 2> from = pair.synthetic[base];
        std::array<Turn, 2> answered{};
        for (std::size_t eye = 0; runtime != nullptr && eye < 2U; ++eye) {
            const auto turn = turn_between(from[eye], (*runtime)[eye]);
            if (!turn) {
                runtime = nullptr;
            } else {
                answered[eye] = *turn;
            }
        }
        if (runtime != nullptr && rated_) {
            double along = 0.0;
            double square = 0.0;
            for (std::size_t eye = 0; eye < 2U; ++eye) {
                for (std::size_t axis = 0; axis < 3U; ++axis) {
                    const double expected = rate_[eye][axis] * ahead;
                    along += answered[eye][axis] * expected;
                    square += expected * expected;
                }
            }
            agreement_[0] = agreement_[0] * kKeep + along;
            agreement_[1] = agreement_[1] * kKeep + square;
        }
        if (rated_ && (runtime == nullptr || !predicts())) {
            PairEyes measured = pair;
            for (std::size_t eye = 0; eye < 2U; ++eye) {
                const auto real = turned(from[eye], rate_[eye], calm ? ahead * calm_share(rate_[eye]) : ahead);
                if (!real) {
                    return;
                }
                measured.real[eye] = *real;
                for (std::uint32_t output = 0; output < 2U; ++output) {
                    if (output == base || !pair.valid[output]) {
                        continue;
                    }
                    const double back = static_cast<double>(before[base]) - static_cast<double>(before[output]);
                    const auto shown = turned(from[eye], rate_[eye], back * static_cast<double>(period));
                    if (!shown) {
                        return;
                    }
                    measured.synthetic[output][eye] = *shown;
                }
            }
            pair = measured;
            pair.source = RealSource::measured;
        } else if (runtime != nullptr) {
            pair.real = *runtime;
            pair.source = RealSource::runtime;
        }
    }

    // Whether the runtime's answers for later times turn with the head: at least half the measured turn over the
    // last frames. True until enough motion was seen.
    [[nodiscard]] bool predicts() const noexcept {
        return agreement_[1] < kSeen || agreement_[0] >= agreement_[1] * 0.5;
    }

    // The share of the measured turn the runtime's answers held, for the records; 0 before motion was seen.
    [[nodiscard]] double share() const noexcept {
        return agreement_[1] < kSeen ? 0.0 : agreement_[0] / agreement_[1];
    }

    void reset() noexcept {
        *this = {};
    }

private:
    static constexpr double kCalmFrom = 15.0, kCalmWhole = 40.0; // degrees a second
    [[nodiscard]] static double calm_share(const Turn& rate) noexcept {
        const double speed = std::sqrt(rate[0] * rate[0] + rate[1] * rate[1] + rate[2] * rate[2]) * 1.0e9 * 57.295779513082320877;
        return std::clamp((speed - kCalmFrom) / (kCalmWhole - kCalmFrom), 0.0, 1.0);
    }
    std::uint64_t space_{};
    std::int64_t at_{};
    std::array<Quat, 2> eyes_{};
    std::array<Turn, 2> rate_{}; // radians per nanosecond
    bool rated_{};
    std::array<double, 2> agreement_{}; // the answers along the expected turn, the expected turn squared
};

inline std::uint64_t pack(Quat q) noexcept {
    const auto enc = [](float x) {
        return static_cast<std::uint64_t>(std::lround(x * 1000000.0)) & 0x1fffffULL;
    };
    return enc(q.x) | (enc(q.y) << 21) | (enc(q.z) << 42);
}

// Private V2 poll. V1 engines cannot acknowledge the backup handshake.
// A V2 reader and writer verify both magic values before enabling a trial.
constexpr unsigned whole = 1, relative = 2, unlocked = 4, diagnostics = 8, armed = 16, omit = 32, reserve = 64;
constexpr unsigned query = 0x48420000u, reply = 0x52420000u;
constexpr unsigned mode_flags(unsigned mode) noexcept {
    return mode == 2 ? relative : mode == 3 ? whole | relative : mode == 4 ? unlocked : mode == 5 ? omit : 0;
}
constexpr unsigned next_mode(unsigned mode) noexcept {
    return mode == 1 ? 2 : mode == 2 ? 4 : mode == 4 ? 5 : mode == 5 ? 3 : 1;
}

// One DCS session. Each focus synthesizer acknowledges its own backup pair.
// Submitters tag actual re-adds by the source XrTime, before queueing S and R.
struct Trial {
    std::atomic<unsigned> views{}, ready{};
    std::atomic<bool> failed{};
    std::array<std::atomic<std::uint64_t>,4> drew{};
    void reset() noexcept {
        views.store(0);
        ready.store(0);
        failed.store(false);
        for (auto& time : drew) time.store(0);
    }
    unsigned poll(unsigned request, unsigned flags) noexcept {
        if ((request & ~15u) != query) return 0;
        const unsigned seen = request & 15u;
        if (!seen) { reset(); return reply; }
        views.store(seen);
        const unsigned focus = seen & 12u;
        if ((flags & whole) && !(flags & armed)) flags |= reserve;
        if (!focus || failed.load() || (ready.load() & focus) != focus) flags &= ~whole;
        // 0246: after a failure the engine gives its wide atlas back too.
        if (failed.load() && !(flags & armed)) flags &= ~reserve;
        return reply | flags;
    }
    bool confirmed(unsigned mode, std::uint64_t time) const noexcept {
        const auto seen = views.load();
        if (!mode || !time || !seen || (mode == 3 && (!(seen & 12u) || failed.load()))) return false;
        for (unsigned v = 0; v < drew.size(); ++v)
            if ((seen & (1u << v)) && drew[v].load() != time) return false;
        return true;
    }
};
inline Trial trial;
inline std::atomic<int> fail_reserve_role_for_tests{-1};
constexpr bool needs_real(unsigned flags, unsigned views) noexcept {
    return (flags & relative) && views;
}
constexpr unsigned reserve_mask(unsigned mode, unsigned options, unsigned views) noexcept {
    return (mode || (options & whole)) ? views & 12u : 0;
}

// Make both replacements before retiring either working backup. On failure
// the temporary references die here and standard extraction can continue.
template<class Pair, class Make, class Publish>
bool grow_pair(Pair& active, Make make, Publish publish) {
    Pair staged{};
    for (unsigned i = 0; i < staged.size(); ++i)
        if (!make(i, staged[i])) return false;
    for (unsigned i = 0; i < staged.size(); ++i)
        if (staged[i]) {
            publish(i, staged[i]);
            active[i] = std::move(staged[i]);
        }
    return true;
}

}  // namespace xrfg::helmet_head_lock
