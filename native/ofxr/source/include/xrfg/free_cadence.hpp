#pragma once
// DCS Control (0160): free cadence (`[ofxr] free_cadence=1`, under adaptive_frame_gen=1 and adaptive_cadence=1).
//
// Adaptive cadence gives every application frame a whole number of display periods N (1, 2 or 3) and holds the
// application in xrEndFrame until the presenter has run N frames since its last release. An application whose
// frame takes 2.6 periods is held to 3 (30 frames a second at 90 Hz where it could render 34), and one that takes
// 3.2 misses its slot every frame. Measured on the pilot's flights (A2 step 0, tools/fgpace): the render thread waits
// 5-12 ms per frame in that hold at 3, 2-5 ms at 2.
//
// Under free cadence the application is not held: it starts its next frame as soon as xrEndFrame has queued the last
// one. Each frame is still told a display time on the refresh grid - real frames are shown at their own content time
// and the synthetics between two real frames at k/N, exactly as adaptive cadence does - but N is no longer a level
// the controller picks for seconds at a time: it is the number of refreshes from the frame before's told time to the
// first refresh this frame's successor can be ready for:
//
//   told_k = the first refresh at or after  display_now + lead       (display_now: `now` on the display timeline -
//            the display time of a submission the presenter took at the application's wait for frame k)
//   lead   = the `quantile` of (ready_{k+1} - waited_k) over the last `window`, plus `margin`, less one period.
//
// ready_{k+1} - waited_k is what the next frame needs: from this frame's xrWaitFrame to the next frame's
// xrEndFrame, less the planner's own hold of the next frame (it is the planner's choice, not the frame's need). Interpolation puts the synthetics between frames k and k+1 in the refreshes right after frame k's, so it
// is frame k+1 that must be ready one refresh after told_k (less `margin`: synthesis and the hand-over).
//
// N = (told_k - told_{k-1}) / period is kept within [min_frames, max_frames]. Over max_frames the frame keeps
// max_frames and may be late (the presenter's late-frame handling, as today). Under min_frames the application is
// ahead of the grid: the frame takes min_frames and the caller holds the application `hold` nanoseconds, what it is
// ahead less half a period (so the hold never puts the next frame on the edge of its deadline), and never more than
// lets the frame itself make its own deadline (the quantile of ready - its own wait).
//
// GPU-queue guard (Config::synthesis, `[ofxr] free_cadence_synthesis_us`): the N - 1 synthetics between frames k-1
// and k are queued when frame k is ready, ahead of frame k+1's GPU work. Samples are taken net of the synthesis queued
// ahead of their own frame, and the lead adds back what this frame's N queues: N is the smallest that leaves room
// for its own synthetics. Where the GPU is the limit it is the throttle: N grows before frames come late.
//
// N stays within 3: the presenter builds at most the 3X shape (a frame and two synthetics); a frame of 4 would show
// its real frame a period early and the told chain would drift (the call chain's heavy stretch, 0160 trial).
//
// Until `min_samples` samples are in the window, and while fallen back, the planner is not active and the caller
// keeps adaptive cadence's own level and hold. It falls back for `fallback_hold` when `fallback_late` or more late
// real frames came within `late_window` (a pathological run: the pilot's flights had 1-4 a second at worst today),
// and starts over (samples and late frames forgotten) on a scene change, a stop or a level of 1X. Only late frames
// noted while it is active count: those of adaptive cadence's own frames before (a scene's start, warming up) are
// not its own, and counted they made it fall back a tenth of a second after it engaged, at every scene start
// (DCS Control 0212; flight 2026-12-08 block 2: arm A engaged with 8 late, fell back 53 ms later).
//
// Header only, free of Windows, D3D and OpenXR; all times are nanoseconds. Two timelines: the steady one (now,
// waited, ready, late: only their differences are taken) and the display one (display_now, the told times); the
// caller maps one instant onto both at every decision.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace xrfg::latency::free_cadence {

using Ns = std::int64_t;
inline constexpr Ns kMs = 1'000'000;
inline constexpr Ns kS = 1'000'000'000;

struct Config {
    Ns window{4 * kS};
    double quantile{0.98};
    std::uint32_t min_samples{5};
    Ns margin{2 * kMs};
    std::uint32_t min_frames{1};
    std::uint32_t max_frames{3};
    Ns late_window{2 * kS};
    std::uint32_t fallback_late{10};
    Ns fallback_hold{30 * kS};
    // A sample over this (a stall, a load) is not taken.
    Ns stall{250 * kMs};
    // `[ofxr] max_extra_latency_ms`: a frame whose told time lies more than this past where adaptive cadence's own
    // level would show it - display_now + (level - 1) periods + the frame's own need (the quantile of ready - its
    // own wait) + the margin: held to the level, its successor starts level periods after it and must be ready one
    // period after its told time - is not planned (Step::capped): the caller keeps adaptive cadence's level and
    // hold for it. 0: no cap.
    Ns max_extra_latency{0};
    // GPU-queue guard (`[ofxr] free_cadence_synthesis_us`): the GPU time of one synthetic. The N - 1 synthetics
    // between frames k-1 and k are queued when frame k is ready, ahead of frame k+1's GPU work, and delay it by
    // (N - 1) * synthesis. Samples are taken net of the synthesis queued ahead of their own frame, and the lead of
    // frame k+1 adds back what this frame's N queues ahead of it (N and that delay settled together: the smallest N
    // whose told time leaves room for it). 0: no guard (the samples carry today's queue as they come).
    Ns synthesis{0};
    // DCS Control (0210): free cadence's slots (`[ofxr] free_cadence_slots`, xrfg/free_slots.hpp): the real frame's
    // slot may be a synthetic too, so a frame's N queues up to N synthetics: the guard counts N for its own frame,
    // and the caller says what the pair before really queued (queued()).
    bool slot_synthetic{false};
};

enum class Event : std::uint32_t {
    none = 0,
    active = 1,     // enough samples: the planner decides from here on
    fell_back = 2,  // too many late frames: adaptive cadence's own level for fallback_hold
    resumed = 3,    // the fallback ran out
    reset = 4,      // scene change, stop, 1X: samples forgotten
    capped = 5,     // max_extra_latency exceeded: adaptive cadence's level and hold from this frame
    uncapped = 6,   // back within it
};

struct Step {
    bool active{};
    std::uint32_t frames{};  // N for this frame (0 when not active: the caller's own)
    Ns told{};               // the told display time (0 when not active)
    Ns lead{};               // display_now to told target (quantile + margin - period); 0 when not active
    Ns hold{};               // how long the application is ahead of min_frames (0: not held)
    Event event{Event::none};
    std::uint32_t samples{};
    std::uint32_t late{};    // late frames in late_window
    bool capped{};           // over max_extra_latency: not planned (active false), adaptive cadence's own
};

class Planner {
public:
    static constexpr std::size_t kSamples = 512;
    static constexpr std::size_t kWaits = 8;
    static constexpr std::size_t kLate = 64;

    explicit Planner(Config config = {}) noexcept : config_(config) {}

    [[nodiscard]] const Config& config() const noexcept { return config_; }
    [[nodiscard]] bool active() const noexcept { return active_; }
    [[nodiscard]] bool fallen_back(Ns now) const noexcept { return fallback_until_ > now; }

    // Scene change, stop, mission switch, 1X: forget every sample and late frame and wait (the fallback is kept).
    // The waits still outstanding are kept: they are the frames in flight, and their xrEndFrame calls pair with them
    // in call order.
    void reset() noexcept {
        sample_count_ = 0;
        sample_next_ = 0;
        late_count_ = 0; // DCS Control (0212)
        late_next_ = 0;
        has_previous_wait_ = false;
        active_ = false;
        capped_ = false;
        pending_event_ = Event::reset;
    }

    // The application returned from xrWaitFrame for its next frame (in call order), `hold` after the planner held
    // it (Step::hold; 0 when it was not held). It carries the synthesis queued ahead of this frame on the GPU (the
    // frame before's N - 1 synthetics, Config::synthesis) from the decide() before it.
    void waited(Ns at, Ns hold = 0) noexcept {
        if (wait_count_ == kWaits) {
            // More waits than frames ended: the oldest is dropped (an application that waits twice).
            for (std::size_t i = 1; i < kWaits; ++i) waits_[i - 1] = waits_[i];
            --wait_count_;
        }
        waits_[wait_count_++] = {at, hold, pending_ahead_};
        pending_ahead_ = 0;
    }

    // The application entered xrEndFrame with a frame: it is ready at `at`. Pairs it with the oldest outstanding
    // wait (its own) and takes ready - (the wait before it) - (its own hold) as a sample: what the frame needs from
    // the wait before, less what the planner itself added (a hold taken into the need would raise the lead, the
    // lead the next hold, and so on). `blocked`: the time the application was held by the layer over the same span
    // (sample_from() to `at`), its own hold included where the caller counts it (the larger of the two is taken
    // off): the layer's other holds - the presenter's capacity bound after a hand-over - are no more the frame's
    // need than the planner's own hold is. Taken into it they raised the lead to the largest cadence and the
    // capacity bound then held the application to it (the call chain: 30 frames a second at any load).
    void ready(Ns at, Ns blocked = 0) noexcept {
        if (wait_count_ == 0) {
            return;
        }
        const Wait own = waits_[0];
        for (std::size_t i = 1; i < wait_count_; ++i) waits_[i - 1] = waits_[i];
        --wait_count_;
        if (has_previous_wait_) {
            const Ns sample = at - previous_wait_ - std::max(own.hold, blocked) - own.ahead;
            if (sample > 0 && sample <= config_.stall) {
                samples_[sample_next_] = {at, sample, std::max<Ns>(0, at - own.at - own.ahead)};
                sample_next_ = (sample_next_ + 1) % kSamples;
                sample_count_ = std::min(sample_count_ + 1, kSamples);
            }
        }
        previous_wait_ = own.at;
        has_previous_wait_ = true;
    }

    // DCS Control (0210): the synthetics the pair ending with the frame just ended really queued ahead of the next
    // frame's GPU work (free_slots: 0 to N; 0 where no pair was made). Replaces N - 1 at the next decide().
    void queued(std::uint32_t synthetics) noexcept {
        queued_ = synthetics;
        queued_set_ = true;
    }

    // Where the next ready's sample counts from (the wait before that frame's own), 0 when it takes none.
    [[nodiscard]] Ns sample_from() const noexcept { return has_previous_wait_ ? previous_wait_ : 0; }

    // A late real frame (the presenter lost `count` slots for it). DCS Control (0212): counted only while the
    // planner is active (its own frames); before it engages, while it warms up or is fallen back, not at all.
    void late(Ns at, std::uint32_t count = 1) noexcept {
        if (!active_) {
            return;
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            late_[late_next_] = at;
            late_next_ = (late_next_ + 1) % kLate;
            late_count_ = std::min(late_count_ + 1, kLate);
        }
    }

    // At the application's xrWaitFrame, at `now` (the steady timeline of waited, ready and late). `display_now`: the
    // same instant on the told times' timeline - the display time of a submission the presenter took now, its
    // predicted display time plus the time since it predicted it; `told_previous`: the told time of the frame before
    // (0: none); `level`: adaptive cadence's decision (1 at 1X, where the planner stands aside and starts over);
    // `depth`: the whole periods the presenter keeps queued ahead of what it shows (1 at the deep pipeline, which
    // holds each synthetic a period longer): a frame has to be ready that much earlier, so the lead grows by it.
    [[nodiscard]] Step decide(Ns now, Ns display_now, Ns told_previous, Ns period, std::uint32_t level,
                              std::uint32_t depth = 0) noexcept {
        Step step{};
        step.event = pending_event_;
        pending_event_ = Event::none;
        // The synthesis the frame before queued ahead of this frame (its N - 1 synthetics), for this frame's wait.
        // DCS Control (0210): what the pair really queued, where the caller said it (queued()).
        const Ns ahead = config_.synthesis * static_cast<Ns>(
            queued_set_ ? queued_ : (last_frames_ > 1 ? last_frames_ - 1 : 0));
        queued_set_ = false;
        pending_ahead_ = ahead;
        last_frames_ = level < 2 ? 1U : level;
        if (period <= 0 || level < 2) {
            if (level == 1 && (sample_count_ != 0 || active_)) {
                reset();
                step.event = Event::reset;
                pending_event_ = Event::none;
            }
            active_ = false;
            return step;
        }
        step.late = late_within(now);
        if (fallback_until_ > now) {
            active_ = false;
            return step;
        }
        if (fallback_until_ != 0) {
            fallback_until_ = 0;
            step.event = Event::resumed;
        }
        if (step.late >= config_.fallback_late) {
            fallback_until_ = now + config_.fallback_hold;
            late_count_ = 0;
            late_next_ = 0;
            active_ = false;
            step.event = Event::fell_back;
            return step;
        }
        std::array<Ns, kSamples> window{};
        std::array<Ns, kSamples> own{};
        std::size_t n = 0;
        for (std::size_t i = 0; i < sample_count_; ++i) {
            const auto& s = samples_[i];
            if (s.at <= now && now - s.at <= config_.window) {
                own[n] = s.own;
                window[n++] = s.value;
            }
        }
        step.samples = static_cast<std::uint32_t>(n);
        if (n < config_.min_samples) {
            active_ = false;
            return step;
        }
        if (!active_) {
            active_ = true;
            step.event = Event::active;
        }
        std::sort(window.begin(), window.begin() + static_cast<std::ptrdiff_t>(n));
        std::sort(own.begin(), own.begin() + static_cast<std::ptrdiff_t>(n));
        // The q-quantile as the replay model takes it: the ceil(q * n)-th smallest.
        std::size_t rank = static_cast<std::size_t>(std::ceil(config_.quantile * static_cast<double>(n)));
        rank = std::clamp<std::size_t>(rank, 1, n);
        const Ns need = window[rank - 1];
        // This frame's own need: its net need plus the synthesis queued ahead of it.
        const Ns own_need = own[rank - 1] + ahead;
        const Ns margin = config_.margin + static_cast<Ns>(depth) * period;
        // The next frame's lead, net of the synthesis this frame's N queues ahead of it.
        const Ns base = need + margin - period;
        const Ns from = told_previous <= 0 ? display_now : told_previous;
        // The smallest N whose told time leaves room for the (N - 1) synthetics it queues: N only grows, and stops
        // at max_frames (at most max_frames passes).
        Ns periods = ceil_div(display_now + base - from, period);
        // DCS Control (0210): the real frame's slot may be a synthetic: N of them for the frame's own N.
        const Ns own_extra = config_.slot_synthetic ? 1 : 0;
        for (std::uint32_t pass = 0; config_.synthesis > 0 && pass < config_.max_frames; ++pass) {
            const Ns n = std::clamp<Ns>(periods, config_.min_frames, config_.max_frames);
            const Ns grown = ceil_div(display_now + base + config_.synthesis * (n - 1 + own_extra) - from, period);
            if (grown <= periods) {
                break;
            }
            periods = grown;
        }
        const auto queued = [&](Ns n) {
            return config_.synthesis *
                (std::clamp<Ns>(n, config_.min_frames, config_.max_frames) - 1 + own_extra);
        };
        if (told_previous <= 0) {
            // No frame before: the first refresh at or after the target, counted from display_now.
            step.frames = static_cast<std::uint32_t>(std::clamp<Ns>(
                periods, config_.min_frames, config_.max_frames));
            step.lead = base + queued(step.frames);
            step.told = display_now + static_cast<Ns>(step.frames) * period;
            step.active = true;
            return cap(step, display_now, period, level, own_need + margin);
        }
        step.lead = base + queued(periods);
        const Ns target = display_now + step.lead;
        if (periods < static_cast<Ns>(config_.min_frames)) {
            // Held to half a period short of the edge: held to the edge itself, the next frame would be ready exactly
            // at its deadline whenever the frames take what the quantile says, and late on a nanosecond.
            // And never past what the frame itself needs to make its own deadline (told_previous + period - margin):
            // the hold delays this frame as well as the next.
            step.hold = std::max<Ns>(
                0, std::min<Ns>(told_previous + static_cast<Ns>(config_.min_frames) * period - target - period / 2,
                                told_previous + period - margin - display_now - own_need));
            periods = config_.min_frames;
        }
        periods = std::min<Ns>(periods, config_.max_frames);
        step.frames = static_cast<std::uint32_t>(periods);
        step.told = told_previous + periods * period;
        step.active = true;
        return cap(step, display_now, period, level, own_need + margin);
    }

    // The told display time: the frame before's plus (frames + slip) periods - slip, the slots the presenter lost
    // since (+1 each) less what a frame queued short of its cadence (-1 each), as adaptive cadence carries them.
    // Re-anchored on display_now + max(1, ceil(lead / period)) periods where that left the window a frame can land
    // in: before display_now + one period (already gone) or past the target (display_now + lead) by more than
    // max_frames + 2 periods. The window counts from the target, not from display_now: the lead is the application's
    // own need (two frames and more where it waits ahead, 95 ms on the call chain), and a window of max_frames + 2
    // periods from display_now re-anchored every frame of such an application.
    [[nodiscard]] Ns told_time(const Step& step, Ns told_previous, std::int64_t slip, Ns display_now,
                               Ns period) const noexcept {
        if (!step.active || period <= 0) {
            return 0;
        }
        const Ns advanced = (told_previous > 0 ? told_previous : display_now) +
            (static_cast<Ns>(step.frames) + (told_previous > 0 ? slip : 0)) * period;
        if (advanced >= display_now + period &&
            advanced <= display_now + std::max<Ns>(0, step.lead) +
                    static_cast<Ns>(config_.max_frames + 2) * period) {
            return advanced;
        }
        return display_now + std::max<Ns>(1, ceil_div(step.lead, period)) * period;
    }

private:
    // max_extra_latency: a planned frame told past adaptive cadence's own time for it (display_now + (level - 1)
    // periods + its own need and the margin, `own`) by more than the cap is handed back (not active, no hold):
    // adaptive cadence's level and hold. capped/uncapped on the change.
    Step cap(Step step, Ns display_now, Ns period, std::uint32_t level, Ns own) noexcept {
        if (step.active) {
            last_frames_ = step.frames;
        }
        const Ns today = display_now + (static_cast<Ns>(level) - 1) * period + own;
        const bool over = config_.max_extra_latency > 0 && step.told - today > config_.max_extra_latency;
        if (over != capped_) {
            capped_ = over;
            // Recorded with this frame, or with the next where this one has its own event.
            if (step.event == Event::none) {
                step.event = over ? Event::capped : Event::uncapped;
            } else {
                pending_event_ = over ? Event::capped : Event::uncapped;
            }
        }
        if (over) {
            last_frames_ = level;
            step.capped = true;
            step.active = false;
            step.frames = 0;
            step.told = 0;
            step.hold = 0;
        }
        return step;
    }

    struct Sample {
        Ns at{};
        Ns value{};
        Ns own{};  // ready - the frame's own wait (after its hold): what a hold of the frame itself has to leave
    };
    struct Wait {
        Ns at{};
        Ns hold{};
        Ns ahead{};  // synthesis queued ahead of this frame on the GPU (Config::synthesis)
    };
    static Ns ceil_div(Ns value, Ns divisor) noexcept {
        if (value <= 0) {
            return -((-value) / divisor);
        }
        return (value + divisor - 1) / divisor;
    }
    [[nodiscard]] std::uint32_t late_within(Ns now) const noexcept {
        std::uint32_t count = 0;
        for (std::size_t i = 0; i < late_count_; ++i) {
            if (late_[i] <= now && now - late_[i] <= config_.late_window) {
                ++count;
            }
        }
        return count;
    }

    Config config_;
    std::array<Sample, kSamples> samples_{};
    std::size_t sample_count_{};
    std::size_t sample_next_{};
    std::array<Wait, kWaits> waits_{};
    std::size_t wait_count_{};
    Ns previous_wait_{};
    bool has_previous_wait_{};
    std::array<Ns, kLate> late_{};
    std::size_t late_count_{};
    std::size_t late_next_{};
    Ns fallback_until_{};
    bool active_{};
    bool capped_{};
    Event pending_event_{Event::none};
    std::uint32_t last_frames_{};  // N of the last decide (the caller's level where the planner stood aside)
    Ns pending_ahead_{};           // synthesis ahead of the frame decided last, for its waited()
    std::uint32_t queued_{};       // DCS Control (0210): queued(), for the next decide
    bool queued_set_{};
};

}  // namespace xrfg::latency::free_cadence
