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
// DCS Control (0219): the need is the application's own time. On DCS (flight 2026-12-10 10:40, arms a2slots_a2_b)
// the layer held the game 15-20 ms of every frame inside xrEndFrame (the presenter's capacity before synthesis and
// the downstream end frame): time the samples took as the frame's need. The held time scales with the cadence the
// planner picked (a frame of 3 is held until its told time is three periods away), so N = 3 sustained itself: 30
// frames a second where adaptive cadence's 2 gave 45. And DCS waits one frame ahead on a second thread (xrWaitFrame
// for frame k+1 right after xrEndFrame of frame k-1), so a sample spans two frames' holds. With
// Config::net_layer_time the caller gives, per ready frame, every layer call's time that delayed it (Held, from
// LayerTime: the frame thread's xrWaitFrame, xrBeginFrame and xrEndFrame, and another thread's layer calls where the
// frame thread waited for them between its xrEndFrame and its next xrBeginFrame - the one-ahead wait overlaps the
// frame before's own work and costs nothing there), and the sample is the application's own time over the span,
// plus `end_cost` for each xrEndFrame in it (the layer's own work there stays on the application's path at any
// cadence). The planner's own hold is part of the layer's time where it delayed the frame, and only there.
// Safer start: active only with `min_span` of samples in the window, none from the first `settle` after a start
// or a reset (a load's stalls), none over `stall_ratio` times the window's median while warming up; the first
// planned frame keeps adaptive cadence's level (`start_from_level`) and the lead moves from there by at most
// `lead_up` / `lead_down` a decision. A downward pull (`pull_after`): held at one N of 2 or 3 for that many
// decisions, a frame takes N - 1 where the application's own time per frame (its cycle, Held::cycle) fits N - 1
// periods; a late frame within a second of a pull doubles the wait before the next (at most 8 times). The lead's
// trim (`trim_up`): the margin and the deep pipeline's period are the planner's allowance for where the presenter
// needs a frame; while no frame came late for `trim_quiet` the lead gives up to that allowance back, a late frame
// takes `trim_back` of it again, past nothing down to `trim_floor` (a lead above the planner's own: the call chain's
// deep pipeline needs its frames a few ms before its allowance says, and without it every N = 2 came late until the
// fallback, 2026-12-10 exp4). Defaults
// keep 0160's rule (the step-0 model's, tools/fgpace); the layer sets them (openxr_layer.cpp, 0219).
// Once a second (take_second) the planner hands the caller its N mix, need, lead, the worst gap (a ready frame
// against its deadline, told_{k-1} + period on the display timeline) and the layer time per frame: record 40 a=7.
//
// Header only, free of Windows, D3D and OpenXR; all times are nanoseconds. Two timelines: the steady one (now,
// waited, ready, late: only their differences are taken) and the display one (display_now, the told times); the
// caller maps one instant onto both at every decision.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>

// DCS Control (0219): Held, LayerTime, Second and the Config fields below (tools/fgpace/callreplay.cpp builds
// against this header and the one before it).
#define XRFG_FREE_CADENCE_0219 1
// DCS Control (0222): Planner::own_wait.
#define XRFG_FREE_CADENCE_0222 1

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
    // DCS Control (0219), see the header. The defaults keep 0160's rule.
    // ready(at, Held): samples net of every layer call's time that delayed the frame (the caller's LayerTime);
    // ready(at, blocked) keeps 0160's (the larger of the planner's hold and `blocked`).
    bool net_layer_time{false};
    // Added back for each xrEndFrame inside a sample's span, and once to a cycle: the layer's own work there.
    Ns end_cost{0};
    // Active only once the samples in the window span this much time (newest - oldest).
    Ns min_span{0};
    // No sample from a frame ready within this of the first ready after a start or a reset.
    Ns settle{0};
    // While not active: no sample over this many times the window's median (0: none).
    std::uint32_t stall_ratio{0};
    // The first planned frame after activation keeps adaptive cadence's level; the lead starts where that puts it.
    bool start_from_level{false};
    // The most the lead moves a decision, up and down (0: at once).
    Ns lead_up{0};
    Ns lead_down{0};
    // Downward pull: after this many decisions at one N of 2 or 3, a frame takes N - 1 where the quantile of the
    // application's own time per frame plus `pull_margin` fits N - 1 periods (0: no pull).
    std::uint32_t pull_after{0};
    Ns pull_margin{1 * kMs};
    // The lead's trim: the margin and the deep pipeline's period in the lead are the planner's own allowance for
    // where the presenter needs a frame; where it needs it later, the allowance only holds the game. While no
    // frame came late for `trim_quiet`, the lead is trimmed by `trim_up` a second, up to that allowance
    // (margin + depth periods); each late frame gives back `trim_back` (0: no trim). `trim_floor`: how far below
    // nothing the late frames take it - a lead above the planner's own, where the presenter needs frames earlier than
    // its allowance says (0: never below the planner's lead).
    Ns trim_up{0};
    Ns trim_back{0};
    Ns trim_quiet{2 * kS};
    Ns trim_floor{0};
};

// DCS Control (0219): what the layer held the application over a ready frame's spans (LayerTime::held): from the
// wait before its own (sample_from), from its own wait (own_from), and from the frame before's ready (cycle_from;
// -1: not known, no cycle sample).
struct Held {
    Ns sample{};
    Ns own{};
    Ns cycle{-1};
};

// DCS Control (0219): the layer's calls on the application's threads, as intervals: the frame thread's own
// (xrWaitFrame, xrBeginFrame, xrEndFrame where it calls them) count wherever they fall; another thread's (DCS's wait
// thread) only where the frame thread waited for them, between its xrEndFrame's return and its next xrBeginFrame
// (the stretch in which the frame waits to begin at all). The union, not the sum. Not thread-safe: the caller locks.
class LayerTime {
public:
    static constexpr std::size_t kCapacity = 128;
    enum class Call : std::uint8_t { wait = 0, begin = 1, end = 2 };

    void add(std::uint32_t thread, Call call, Ns start, Ns end) noexcept {
        if (end < start) {
            return;
        }
        entries_[next_] = {start, end, thread, call};
        next_ = (next_ + 1) % kCapacity;
        filled_ = std::min(filled_ + 1, kCapacity);
    }
    void reset() noexcept {
        next_ = 0;
        filled_ = 0;
    }

    // The layer's time over (from, to] that delayed `frame_thread`.
    [[nodiscard]] Ns held(Ns from, Ns to, std::uint32_t frame_thread) const noexcept {
        if (to <= from || filled_ == 0) {
            return 0;
        }
        std::array<std::pair<Ns, Ns>, kCapacity * 2> spans{};
        std::size_t n = 0;
        const auto clip = [&](Ns a, Ns b) {
            a = std::max(a, from);
            b = std::min(b, to);
            if (b > a && n < spans.size()) {
                spans[n++] = {a, b};
            }
        };
        // The frame thread's own calls, and the gaps in which it waited to begin (its xrEndFrame's return to its next
        // xrBeginFrame's entry, or `to` where none came yet).
        std::array<std::pair<Ns, Ns>, kCapacity> gaps{};
        std::size_t g = 0;
        for (std::size_t i = 0; i < filled_; ++i) {
            const Entry& e = entries_[i];
            if (e.thread != frame_thread) {
                continue;
            }
            clip(e.start, e.end);
            if (e.call == Call::end && e.end < to) {
                Ns begin = to;
                for (std::size_t j = 0; j < filled_; ++j) {
                    const Entry& b = entries_[j];
                    if (b.thread == frame_thread && b.call == Call::begin && b.start >= e.end && b.start < begin) {
                        begin = b.start;
                    }
                }
                if (g < gaps.size()) {
                    gaps[g++] = {e.end, begin};
                }
            }
        }
        for (std::size_t i = 0; i < filled_; ++i) {
            const Entry& e = entries_[i];
            if (e.thread == frame_thread) {
                continue;
            }
            for (std::size_t k = 0; k < g; ++k) {
                clip(std::max(e.start, gaps[k].first), std::min(e.end, gaps[k].second));
            }
        }
        std::sort(spans.begin(), spans.begin() + static_cast<std::ptrdiff_t>(n));
        Ns total = 0;
        Ns at = from;
        for (std::size_t i = 0; i < n; ++i) {
            const Ns a = std::max(spans[i].first, at);
            if (spans[i].second > a) {
                total += spans[i].second - a;
                at = spans[i].second;
            }
        }
        return total;
    }

private:
    struct Entry {
        Ns start{};
        Ns end{};
        std::uint32_t thread{};
        Call call{Call::wait};
    };
    std::array<Entry, kCapacity> entries_{};
    std::size_t next_{};
    std::size_t filled_{};
};

// DCS Control (0219): a second of the planner's decisions, for record 40 a=7 (take_second).
struct Second {
    std::array<std::uint32_t, 4> frames{};  // planned frames by N (index 1..3)
    std::uint32_t pulls{};                  // frames the downward pull took N - 1 for
    std::uint32_t late{};                   // late frames noted while active
    Ns need{};                              // the last decision's need (the quantile of the samples)
    Ns lead{};                              // its lead (after the rate limit)
    Ns gap{};                               // the worst ready frame against its deadline (negative: late)
    bool has_gap{};
    Ns held{};                              // the layer's time per ready frame over its cycle (mean), -1 none
    Ns span{};                              // the second's own span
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
        cycle_count_ = 0; // DCS Control (0219)
        cycle_next_ = 0;
        late_count_ = 0; // DCS Control (0212)
        late_next_ = 0;
        has_previous_wait_ = false;
        active_ = false;
        capped_ = false;
        settle_from_ = 0; // DCS Control (0219): the next ready starts the settling
        has_lead_ = false;
        run_frames_ = 0;
        run_length_ = 0;
        pull_scale_ = 1;
        trim_ = 0;
        trim_at_ = 0;
        ready_count_ = 0;
        ready_next_ = 0;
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
        waits_[wait_count_++] = {at, hold, pending_ahead_, pending_deadline_, pending_offset_};
        pending_ahead_ = 0;
        pending_deadline_ = 0;
        pending_offset_ = 0;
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
        Held held{};
        held.sample = blocked;
        held.own = 0;
        held.cycle = -1;
        take_ready(at, held, false);
    }

    // DCS Control (0219): the same with every layer call's time that delayed the frame (Config::net_layer_time;
    // LayerTime::held over sample_from(), own_from() and cycle_from() to `at`). The planner's own hold is in it
    // where it delayed the frame, and is not taken off again.
    void ready(Ns at, const Held& held) noexcept { take_ready(at, held, config_.net_layer_time); }

    // DCS Control (0222): the ready frame's own wait (its xrWaitFrame's return as waited() noted it), before its
    // ready(): the waits noted before it are frames that never ended - DCS waits for a frame at the session's start
    // and never submits it - and are dropped, so the ready pairs with its own wait. Paired in call order alone, that
    // one wait put every sample one frame early for the whole session (reset() keeps the waits): each spanned a
    // frame more, the need rose by the game's own time per frame (76 ms where its own two frames ahead took 60), and
    // N = 3 held (flight 2026-12-11 11:06, a2engage). Nothing where its own wait is not outstanding.
    void own_wait(Ns at) noexcept {
        std::size_t own = 0;
        while (own < wait_count_ && waits_[own].at != at) {
            ++own;
        }
        if (own == 0 || own == wait_count_) {
            return;
        }
        for (std::size_t i = own; i < wait_count_; ++i) waits_[i - own] = waits_[i];
        wait_count_ -= own;
    }

    // DCS Control (0210): the synthetics the pair ending with the frame just ended really queued ahead of the next
    // frame's GPU work (free_slots: 0 to N; 0 where no pair was made). Replaces N - 1 at the next decide().
    void queued(std::uint32_t synthetics) noexcept {
        queued_ = synthetics;
        queued_set_ = true;
    }

    // Where the next ready's sample counts from (the wait before that frame's own), 0 when it takes none.
    [[nodiscard]] Ns sample_from() const noexcept { return has_previous_wait_ ? previous_wait_ : 0; }
    // DCS Control (0219): where the next ready frame's own span starts (its own wait), 0 when none is outstanding;
    // and its cycle's (the ready before it), 0 when none.
    [[nodiscard]] Ns own_from() const noexcept { return wait_count_ != 0 ? waits_[0].at : 0; }
    [[nodiscard]] Ns cycle_from() const noexcept { return ready_count_ != 0 ? last_ready_ : 0; }

    // A late real frame (the presenter lost `count` slots for it). DCS Control (0212): counted only while the
    // planner is active (its own frames); before it engages, while it warms up or is fallen back, not at all.
    // DCS Control (0225): one late frame a call, however many slots it lost. The slots were counted as frames: one
    // hitch of 10 slots (111 ms at 90 Hz, no scene change) was `fallback_late` late frames at once, 30 s of adaptive
    // cadence's own level, and one of 4 slots took the whole trim to its floor (about 20 s of an extra period of
    // lead before it gave it back). `fallback_late` and `trim_back` are per late frame, as their texts say.
    void late(Ns at, std::uint32_t count = 1) noexcept {
        if (!active_ || count == 0) {
            return;
        }
        late_[late_next_] = at;
        late_next_ = (late_next_ + 1) % kLate;
        late_count_ = std::min(late_count_ + 1, kLate);
        second_.late += 1;
        // DCS Control (0219): the trim gives back its step.
        trim_ = std::max<Ns>(-config_.trim_floor, trim_ - config_.trim_back);
        last_late_at_ = at;
        // DCS Control (0219): a late frame soon after a pull: the pull waits twice as long before the next.
        if (last_pull_at_ != 0 && at - last_pull_at_ <= kS) {
            pull_scale_ = std::min<std::uint32_t>(pull_scale_ * 2, 8);
            last_pull_at_ = 0;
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
        // DCS Control (0219): this frame's deadline on the display timeline (the first synthetic after the frame
        // before), and where `now` lies on it, for the gap at its ready.
        pending_deadline_ = told_previous > 0 && period > 0 ? told_previous + period : 0;
        pending_offset_ = display_now - now;
        if (second_start_ == 0) {
            second_start_ = now;
        }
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
        Ns oldest = now;
        Ns newest = 0;
        for (std::size_t i = 0; i < sample_count_; ++i) {
            const auto& s = samples_[i];
            if (s.at <= now && now - s.at <= config_.window) {
                own[n] = s.own;
                window[n++] = s.value;
                oldest = std::min(oldest, s.at);
                newest = std::max(newest, s.at);
            }
        }
        step.samples = static_cast<std::uint32_t>(n);
        // DCS Control (0219): and `min_span` of them.
        if (n < config_.min_samples || n == 0 || newest - oldest < config_.min_span) {
            active_ = false;
            return step;
        }
        const bool engaging = !active_;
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
        Ns base = need + margin - period;
        const Ns from = told_previous <= 0 ? display_now : told_previous;
        // DCS Control (0219): the first planned frame keeps adaptive cadence's level (the lead that tells it level
        // periods after the frame before), and the lead moves from there by at most lead_up / lead_down a decision.
        // The GPU-queue guard's synthesis for that level is inside it, so the guard below keeps the level too.
        const bool from_level = config_.start_from_level && engaging;
        if (from_level) {
            const Ns kept = std::clamp<Ns>(level, config_.min_frames, config_.max_frames);
            lead_ = from + kept * period - display_now -
                config_.synthesis * (kept - 1 + (config_.slot_synthetic ? 1 : 0));
            has_lead_ = true;
            base = lead_;
        } else if (config_.lead_up > 0 || config_.lead_down > 0 || has_lead_) {
            if (!has_lead_) {
                lead_ = base;
                has_lead_ = true;
            } else if (base > lead_) {
                lead_ = config_.lead_up > 0 ? std::min(base, lead_ + config_.lead_up) : base;
            } else if (base < lead_) {
                lead_ = config_.lead_down > 0 ? std::max(base, lead_ - config_.lead_down) : base;
            }
            base = lead_;
        }
        // DCS Control (0219): the trim, within the allowance (margin and the deep pipeline's periods).
        if (config_.trim_up > 0) {
            if (trim_at_ != 0 && now > trim_at_ && (last_late_at_ == 0 || now - last_late_at_ >= config_.trim_quiet)) {
                trim_ += static_cast<Ns>(static_cast<double>(config_.trim_up) * static_cast<double>(now - trim_at_) /
                                         static_cast<double>(kS));
            }
            trim_ = std::clamp<Ns>(trim_, -config_.trim_floor, margin);
            trim_at_ = now;
            if (!from_level) {
                base -= trim_;
            }
        }
        second_.need = need;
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
        // DCS Control (0219): the downward pull. Held at one N of 2 or 3 for pull_after decisions (times the scale a
        // late pulled frame doubled), a frame takes N - 1 where the application's own time per frame fits it.
        if (config_.pull_after > 0 && periods >= 2 && periods == static_cast<Ns>(run_frames_) &&
            run_length_ >= config_.pull_after * pull_scale_ && cycle_count_ >= config_.min_samples &&
            periods - 1 >= static_cast<Ns>(config_.min_frames)) {
            const Ns cycle = cycle_quantile(now);
            if (cycle >= 0 && cycle + config_.pull_margin + queued(periods - 1) <= (periods - 1) * period) {
                --periods;
                run_length_ = 0;
                last_pull_at_ = now;
                ++second_.pulls;
            }
        }
        if (periods == static_cast<Ns>(run_frames_)) {
            ++run_length_;
        } else {
            run_frames_ = static_cast<std::uint32_t>(periods);
            run_length_ = 1;
        }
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

    // DCS Control (0219): the second of decisions since the last call, once it spans a second (and has a planned
    // frame); false otherwise (nothing taken). The window then starts again at `now`.
    [[nodiscard]] bool take_second(Ns now, Second& out) noexcept {
        if (second_start_ == 0 || now - second_start_ < kS) {
            return false;
        }
        const std::uint32_t planned = second_.frames[1] + second_.frames[2] + second_.frames[3];
        const bool any = planned != 0;
        if (any) {
            out = second_;
            out.span = now - second_start_;
            out.held = second_held_count_ != 0 ? second_held_sum_ / static_cast<Ns>(second_held_count_) : -1;
        }
        second_ = {};
        second_held_sum_ = 0;
        second_held_count_ = 0;
        second_start_ = now;
        return any;
    }

private:
    void take_ready(Ns at, const Held& held, bool net) noexcept {
        if (wait_count_ == 0) {
            return;
        }
        const Wait own = waits_[0];
        for (std::size_t i = 1; i < wait_count_; ++i) waits_[i - 1] = waits_[i];
        --wait_count_;
        // DCS Control (0219): the end frames inside the span (sample_from() to `at`): the frames ready in it.
        std::uint32_t ends = 0;
        std::uint32_t own_ends = 0;
        for (std::size_t i = 0; i < std::min<std::size_t>(ready_count_, kReady); ++i) {
            ends += readies_[i] > previous_wait_ && readies_[i] < at ? 1U : 0U;
            own_ends += readies_[i] > own.at && readies_[i] < at ? 1U : 0U;
        }
        if (settle_from_ == 0) {
            settle_from_ = at;
        }
        const bool settling = config_.settle > 0 && at - settle_from_ < config_.settle;
        if (has_previous_wait_ && !settling) {
            const Ns sample = net
                ? at - previous_wait_ - held.sample + static_cast<Ns>(ends) * config_.end_cost - own.ahead
                : at - previous_wait_ - std::max(own.hold, held.sample) - own.ahead;
            const Ns own_need = net
                ? at - own.at - held.own + static_cast<Ns>(own_ends) * config_.end_cost - own.ahead
                : at - own.at - own.ahead;
            if (sample > 0 && sample <= config_.stall && !over_ratio(sample, at)) {
                samples_[sample_next_] = {at, sample, std::max<Ns>(0, own_need)};
                sample_next_ = (sample_next_ + 1) % kSamples;
                sample_count_ = std::min(sample_count_ + 1, kSamples);
            }
        }
        // DCS Control (0219): the application's own time per frame (its cycle), for the pull; and the gap.
        if (held.cycle >= 0 && ready_count_ != 0 && !settling) {
            const Ns cycle = at - last_ready_ - held.cycle + config_.end_cost;
            if (cycle > 0 && cycle <= config_.stall) {
                cycles_[cycle_next_] = {at, cycle};
                cycle_next_ = (cycle_next_ + 1) % kSamples;
                cycle_count_ = std::min(cycle_count_ + 1, kSamples);
            }
            second_held_sum_ += held.cycle;
            ++second_held_count_;
        }
        if (own.deadline != 0 && active_) {
            const Ns gap = own.deadline - (at + own.offset);
            second_.gap = second_.has_gap ? std::min(second_.gap, gap) : gap;
            second_.has_gap = true;
        }
        readies_[ready_next_] = at;
        ready_next_ = (ready_next_ + 1) % kReady;
        ++ready_count_;
        last_ready_ = at;
        previous_wait_ = own.at;
        has_previous_wait_ = true;
    }

    // While not active, a sample over stall_ratio times the window's median is a stall (a load's): not taken.
    [[nodiscard]] bool over_ratio(Ns sample, Ns at) const noexcept {
        if (config_.stall_ratio == 0 || active_ || sample_count_ < 5) {
            return false;
        }
        std::array<Ns, kSamples> values{};
        std::size_t n = 0;
        for (std::size_t i = 0; i < sample_count_; ++i) {
            if (samples_[i].at <= at && at - samples_[i].at <= config_.window) {
                values[n++] = samples_[i].value;
            }
        }
        if (n < 5) {
            return false;
        }
        std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(n / 2),
                         values.begin() + static_cast<std::ptrdiff_t>(n));
        return sample > values[n / 2] * static_cast<Ns>(config_.stall_ratio);
    }

    // The quantile of the cycles in the window, -1 with fewer than min_samples.
    [[nodiscard]] Ns cycle_quantile(Ns now) const noexcept {
        std::array<Ns, kSamples> values{};
        std::size_t n = 0;
        for (std::size_t i = 0; i < cycle_count_; ++i) {
            if (cycles_[i].at <= now && now - cycles_[i].at <= config_.window) {
                values[n++] = cycles_[i].value;
            }
        }
        if (n < config_.min_samples || n == 0) {
            return -1;
        }
        std::sort(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(n));
        std::size_t rank = static_cast<std::size_t>(std::ceil(config_.quantile * static_cast<double>(n)));
        rank = std::clamp<std::size_t>(rank, 1, n);
        return values[rank - 1];
    }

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
        if (step.active && step.frames >= 1 && step.frames <= 3) {
            ++second_.frames[step.frames]; // DCS Control (0219)
            second_.lead = step.lead;
        }
        return step;
    }

    struct Sample {
        Ns at{};
        Ns value{};
        Ns own{};  // ready - the frame's own wait (after its hold): what a hold of the frame itself has to leave
    };
    struct Cycle {
        Ns at{};
        Ns value{};
    };
    struct Wait {
        Ns at{};
        Ns hold{};
        Ns ahead{};     // synthesis queued ahead of this frame on the GPU (Config::synthesis)
        Ns deadline{};  // DCS Control (0219): told_{k-1} + period (display timeline), 0 none
        Ns offset{};    // display_now - now at its decision
    };
    static constexpr std::size_t kReady = 8;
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
    std::array<Cycle, kSamples> cycles_{};  // DCS Control (0219)
    std::size_t cycle_count_{};
    std::size_t cycle_next_{};
    std::array<Wait, kWaits> waits_{};
    std::size_t wait_count_{};
    Ns previous_wait_{};
    bool has_previous_wait_{};
    std::array<Ns, kReady> readies_{};       // DCS Control (0219): the last readies (end frames in a span)
    std::size_t ready_next_{};
    std::size_t ready_count_{};
    Ns last_ready_{};
    Ns settle_from_{};
    std::array<Ns, kLate> late_{};
    std::size_t late_count_{};
    std::size_t late_next_{};
    Ns fallback_until_{};
    bool active_{};
    bool capped_{};
    Event pending_event_{Event::none};
    std::uint32_t last_frames_{};  // N of the last decide (the caller's level where the planner stood aside)
    Ns pending_ahead_{};           // synthesis ahead of the frame decided last, for its waited()
    Ns pending_deadline_{};        // DCS Control (0219): its deadline and display offset, for its waited()
    Ns pending_offset_{};
    std::uint32_t queued_{};       // DCS Control (0210): queued(), for the next decide
    bool queued_set_{};
    Ns lead_{};                    // DCS Control (0219): the lead after the rate limit
    bool has_lead_{};
    std::uint32_t run_frames_{};   // the N of the current run of decisions, and its length
    std::uint32_t run_length_{};
    std::uint32_t pull_scale_{1};
    Ns last_pull_at_{};
    Ns trim_{};                    // the lead's trim, and when it last moved
    Ns trim_at_{};
    Ns last_late_at_{};
    Second second_{};
    Ns second_start_{};
    Ns second_held_sum_{};
    std::uint32_t second_held_count_{};
};

// DCS Control (0220): free cadence and its slots switched live (`[ofxr] free_cadence`, `free_cadence_slots`, read by
// the live ini watcher; the layer takes a change at its next xrWaitFrame). The mode is two flags, slots only under
// free cadence. `bits` are the watcher's reading (bit 0 free_cadence, bit 1 free_cadence_slots; negative: none).
struct Mode {
    bool free{};
    bool slots{};
    friend constexpr bool operator==(const Mode& a, const Mode& b) noexcept {
        return a.free == b.free && a.slots == b.slots;
    }
};
[[nodiscard]] constexpr Mode mode_of_bits(int bits) noexcept {
    return Mode{(bits & 1) != 0, (bits & 1) != 0 && (bits & 2) != 0};
}
[[nodiscard]] constexpr std::uint32_t bits_of_mode(const Mode& mode) noexcept {
    return (mode.free ? 1U : 0U) | (mode.slots ? 2U : 0U);
}
enum class LiveSwitchKind {
    none,     // no reading, or the mode asked for is the one running
    switched, // `to` is the new mode
    ignored,  // asked for another mode but free cadence cannot run (adaptive cadence was off at the session's start)
};
struct LiveSwitch {
    LiveSwitchKind kind{LiveSwitchKind::none};
    Mode to{};
};
[[nodiscard]] constexpr LiveSwitch live_switch(int bits, const Mode& current, bool available) noexcept {
    if (bits < 0) {
        return {};
    }
    const Mode want = mode_of_bits(bits);
    if (want == current) {
        return {};
    }
    if (!available && (want.free || want.slots)) {
        return {LiveSwitchKind::ignored, want};
    }
    return {LiveSwitchKind::switched, want};
}

}  // namespace xrfg::latency::free_cadence
