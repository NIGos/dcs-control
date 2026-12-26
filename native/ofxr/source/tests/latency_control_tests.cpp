// DCS VR Control latency controls: the 3X release delay, the display time the
// application is told, and adaptive 2X/3X.
#include "xrfg/latency_control.hpp"
#include "xrfg/helmet_head_lock.hpp" // DCS Control (0234)

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace xrfg::latency;

void require(bool pass, const std::string& message) {
    if (!pass) {
        throw std::runtime_error(message);
    }
}

constexpr Nanoseconds kPeriod = 11'111'111; // 90 Hz

// ---------------------------------------------------------------------------
// 3X release delay.

// A Pimax-like session judged at the first synthetic's own hand-over: the
// application finishes in time while the delay stays at or under `room`.
struct TunerRun {
    std::uint32_t late_frames{};
    std::uint32_t failed_windows{};
    Nanoseconds final_delay{};
    Nanoseconds max_delay{};
};

TunerRun run_tuner(TripleReleaseTuner& tuner, Nanoseconds room, std::uint32_t frames) {
    TunerRun run{};
    for (std::uint32_t frame = 0; frame < frames; ++frame) {
        const bool late = tuner.delay > room;
        run.late_frames += late ? 1U : 0U;
        const auto window = observe_triple_release(tuner, kPeriod, late);
        if (window.closed && window.late >= 2) {
            ++run.failed_windows;
        }
        run.max_delay = std::max(run.max_delay, tuner.delay);
    }
    run.final_delay = tuner.delay;
    return run;
}

void triple_release_tests() {
    {
        // No delay yet and frames on time: the first window sets the ceiling
        // to two periods and steps up.
        TripleReleaseTuner tuner;
        TripleReleaseWindow window{};
        for (std::uint32_t i = 0; i < TripleReleaseTuner::kWindowFrames; ++i) {
            window = observe_triple_release(tuner, kPeriod, false);
        }
        require(window.closed, "window closes after thirty frames");
        require(window.ceiling == 2 * kPeriod, "first ceiling is two periods");
        require(window.delay == TripleReleaseTuner::kRaiseStep, "first clean window raises 2 ms");
    }
    {
        // Late frames with no delay applied move nothing.
        TripleReleaseTuner tuner;
        for (std::uint32_t i = 0; i < 10 * TripleReleaseTuner::kWindowFrames; ++i) {
            observe_triple_release(tuner, kPeriod, true);
        }
        require(tuner.delay == 0 && tuner.ceiling == 2 * kPeriod,
            "lateness without a delay must not set the ceiling");
    }
    {
        // The log that motivated this: Pimax, 90 Hz, room for ~9.5 ms. The
        // tuner settles near the room without late frames in steady state.
        TripleReleaseTuner tuner;
        const Nanoseconds room = 9'500'000;
        const auto first = run_tuner(tuner, room, 90 * 30); // 90 s at 30 fps
        require(first.final_delay <= room, "settled delay is on time");
        require(first.final_delay >= room - TripleReleaseTuner::kBackoffStep - TripleReleaseTuner::kRaiseStep,
            "settled delay is within a step of the room: " + std::to_string(first.final_delay));
        // Each failed probe costs a window; backoff keeps them rare: at most
        // one per hold, and holds double.
        require(first.failed_windows <= 6, "probes above the room are backed off: " +
            std::to_string(first.failed_windows));
        require(first.late_frames <= first.failed_windows * TripleReleaseTuner::kWindowFrames,
            "late frames only in probing windows");
        // Steady state afterwards: a further minute has fewer failures still.
        const auto second = run_tuner(tuner, room, 60 * 30);
        require(second.failed_windows <= 2, "backoff keeps steady-state probes rare: " +
            std::to_string(second.failed_windows));
        require(tuner.backoff > TripleReleaseTuner::kBaseHoldWindows || second.failed_windows == 0,
            "repeated failures lengthen the hold");
    }
    {
        // A ceiling pushed to zero comes back: the old tuner stayed at
        // "delay 0, ceiling 0, all late" for a whole flight.
        TripleReleaseTuner tuner;
        run_tuner(tuner, 9'000'000, 30 * 30);
        require(tuner.delay > 0, "delay found first");
        // The scene gets heavy: no room at all for a while.
        run_tuner(tuner, -1, 60 * 30);
        require(tuner.delay == 0 && tuner.ceiling == 0, "pushed down to zero");
        // Light again: it must probe up from zero, after its hold.
        const auto recovered = run_tuner(tuner, 9'000'000, 120 * 30);
        require(recovered.final_delay >= 4'000'000,
            "a zero ceiling probes again: " + std::to_string(recovered.final_delay));
    }
    {
        // Backoff doubles on consecutive failures and is capped.
        TripleReleaseTuner tuner;
        tuner.ceiling = 2 * kPeriod;
        std::uint32_t previous_hold = 0;
        for (int round = 0; round < 8; ++round) {
            tuner.delay = 10'000'000;
            tuner.hold = 0;
            for (std::uint32_t i = 0; i < TripleReleaseTuner::kWindowFrames; ++i) {
                observe_triple_release(tuner, kPeriod, i < 2);
            }
            require(tuner.hold >= previous_hold, "hold never shrinks on a failure");
            require(tuner.hold <= TripleReleaseTuner::kMaxHoldWindows, "hold capped");
            previous_hold = tuner.hold;
        }
        require(previous_hold == TripleReleaseTuner::kMaxHoldWindows, "hold reaches its cap");
        require(tuner.ceiling == 10'000'000 - TripleReleaseTuner::kBackoffStep, "ceiling 3 ms under the failure");
    }
    {
        // Unwritten counts are reported per window.
        TripleReleaseTuner tuner;
        tuner.window_unwritten = 3;
        TripleReleaseWindow window{};
        for (std::uint32_t i = 0; i < TripleReleaseTuner::kWindowFrames; ++i) {
            window = observe_triple_release(tuner, kPeriod, false);
        }
        require(window.unwritten == 3 && tuner.window_unwritten == 0, "unwritten reported and reset");
        require(observe_triple_release(tuner, 0, true).closed == false && tuner.window_late == 0,
            "no period, no observation");
    }
}

// ---------------------------------------------------------------------------
// Display time. A presenter on a grid of kPeriod; the application is told the
// presenter's prediction plus one virtual period plus the correction, and its
// real frame lands a fixed number of periods after the uncorrected time, set
// by the pipeline's shape. The residual of a frame is known only once it has
// been presented, `depth` application frames after it was told.

struct Pipeline {
    std::uint32_t frames{3};
    bool deep{};
    Nanoseconds offset_periods{5};
};

struct TellSimulation {
    DisplayTimeCorrector corrector;
    std::deque<std::pair<Nanoseconds, Nanoseconds>> in_flight; // told, real
    Nanoseconds now{1'000'000'000'000};
    std::size_t depth{2};
    Nanoseconds jitter{};
    std::uint64_t frame{};

    // Runs `count` application frames; returns how many of the last `tail`
    // were told exactly the time their real frame was presented for.
    std::size_t run(const Pipeline& pipeline, std::size_t count, std::size_t tail) {
        std::size_t exact = 0;
        const Nanoseconds virtual_period = kPeriod * pipeline.frames;
        for (std::size_t i = 0; i < count; ++i) {
            const Nanoseconds uncorrected = now + virtual_period;
            const Nanoseconds told = uncorrected + corrector.correction;
            const Nanoseconds noise = jitter == 0 ? 0
                : static_cast<Nanoseconds>((frame * 7919U) % 3U) * jitter - jitter;
            const Nanoseconds real = uncorrected + pipeline.offset_periods * kPeriod + noise;
            in_flight.emplace_back(told, real);
            if (in_flight.size() > depth) {
                const auto [presented_told, presented_real] = in_flight.front();
                in_flight.pop_front();
                observe_presented(corrector, presented_real - presented_told, kPeriod);
            }
            if (i + tail >= count && told == real) {
                ++exact;
            }
            now += virtual_period;
            ++frame;
        }
        return exact;
    }

    void switch_to(const Pipeline& from, const Pipeline& to) {
        rebase_display_time_correction(
            corrector, display_time_mode(to.frames, to.deep),
            kPeriod * from.frames, kPeriod * to.frames, kPeriod);
    }
};


// DCS VR Control (0004): the slack-steered release delay.
void triple_slack_tests() {
    {
        // The live flight: every first synthetic written ~28 ms after its
        // hand-over. Nothing to give back at zero delay; the window reports
        // the shortfall.
        TripleReleaseTuner tuner;
        TripleReleaseWindow window{};
        for (std::uint32_t i = 0; i < 10 * TripleReleaseTuner::kWindowFrames; ++i) {
            window = observe_triple_slack(tuner, kPeriod, -28 * kMillisecond);
        }
        require(window.closed && window.slack_valid, "slack window closes");
        require(tuner.delay == 0 && window.late == 30, "no delay, all late");
        require(window.slack_low == -28 * kMillisecond, "shortfall reported");
    }
    {
        // Room: written 12 ms before the hand-over at zero delay, and the
        // delay eats into it one for one. Ramps up to the room less the
        // margin, without late windows, and holds there.
        TripleReleaseTuner tuner;
        const Nanoseconds room = 12 * kMillisecond;
        std::uint32_t late_windows = 0;
        Nanoseconds first_raise = -1;
        for (std::uint32_t i = 0; i < 60 * TripleReleaseTuner::kWindowFrames; ++i) {
            const Nanoseconds jitter = (i % 7) * 100'000;
            const auto window = observe_triple_slack(tuner, kPeriod, room - tuner.delay - jitter);
            if (window.closed) {
                late_windows += window.late >= 2 ? 1U : 0U;
                if (first_raise < 0) first_raise = window.delay;
            }
        }
        require(first_raise == kMaxSlackRaise, "first window raises by the capped step");
        require(late_windows == 0, "ramp never late");
        require(tuner.delay >= room - kSlackMargin - kMillisecond && tuner.delay <= room - kSlackMargin,
            "settles at the room less the margin: " + std::to_string(tuner.delay));
    }
    {
        // A title with two slow frames a second and 15 ms of room on the
        // rest: the binary test never raised here; the second-lowest sample
        // is the judge, so this one does.
        TripleReleaseTuner tuner;
        for (std::uint32_t i = 0; i < 20 * TripleReleaseTuner::kWindowFrames; ++i) {
            const bool slow = i % TripleReleaseTuner::kWindowFrames == 0;
            observe_triple_slack(tuner, kPeriod, slow ? -5 * kMillisecond : 15 * kMillisecond - tuner.delay);
        }
        TripleReleaseTuner binary;
        for (std::uint32_t i = 0; i < 20 * TripleReleaseTuner::kWindowFrames; ++i) {
            observe_triple_release(binary, kPeriod, i % 15 == 0);
        }
        require(binary.delay == 0, "binary test frozen by two late frames a window");
        require(tuner.delay >= 10 * kMillisecond, "slack test ramps past one outlier: " + std::to_string(tuner.delay));
    }
    {
        // The room shrinks (the title got heavier): a late window backs off
        // by the shortfall, holds, and the delay ends back inside the room.
        TripleReleaseTuner tuner;
        Nanoseconds room = 14 * kMillisecond;
        for (std::uint32_t i = 0; i < 20 * TripleReleaseTuner::kWindowFrames; ++i) {
            observe_triple_slack(tuner, kPeriod, room - tuner.delay);
        }
        const Nanoseconds before = tuner.delay;
        require(before >= 10 * kMillisecond, "ramped first");
        room = 5 * kMillisecond;
        TripleReleaseWindow window{};
        for (std::uint32_t i = 0; i < TripleReleaseTuner::kWindowFrames; ++i) {
            window = observe_triple_slack(tuner, kPeriod, room - tuner.delay);
        }
        require(window.late == 30 && tuner.delay <= room - kSlackMargin && tuner.hold > 0,
            "one failed window backs off by the whole shortfall: " + std::to_string(tuner.delay));
        require(tuner.last_failure == before, "failure remembered");
        for (std::uint32_t i = 0; i < 40 * TripleReleaseTuner::kWindowFrames; ++i) {
            const auto w = observe_triple_slack(tuner, kPeriod, room - tuner.delay);
            require(!w.closed || w.late < 2, "no further late windows");
        }
        require(tuner.delay <= room && tuner.delay >= room - kSlackMargin - kMaxSlackRaise, "held inside the room");
    }
    {
        // Slots that came with nothing queued arrive as minus one period.
        TripleReleaseTuner tuner;
        tuner.delay = 6 * kMillisecond;
        tuner.ceiling = 6 * kMillisecond;
        TripleReleaseWindow window{};
        for (std::uint32_t i = 0; i < TripleReleaseTuner::kWindowFrames; ++i) {
            window = observe_triple_slack(tuner, kPeriod, i < 3 ? -kPeriod : 3 * kMillisecond);
        }
        require(window.closed && tuner.delay == 0, "missed slots back off fully");
        require(observe_triple_slack(tuner, 0, -1).closed == false, "no period, no observation");
    }
}

void display_time_tests() {
    // DCS VR Control (0007): 3X has a deeper pipeline of its own.
    // DCS VR Control (0008): 3X deep by the slots actually taken; none taken
    // is 3X's own shape.
    require(display_time_mode(3, true, 1) == 3 && display_time_mode(3, true, 2) == 4 &&
            display_time_mode(3, true, 0) == 2 && display_time_mode(3, true) == 2 &&
            display_time_mode(3, false, 1) == 2 &&
            display_time_mode(2, true) == 1 && display_time_mode(2, false) == 0,
        "mode keys");
    {
        // What was learned in 3X shallow is not what 3X deep starts from: a
        // shape of its own, first scaled, then learned.
        DisplayTimeCorrector corrector;
        corrector.mode = display_time_mode(3, false);
        corrector.correction = 2 * kPeriod;
        corrector.learned[2] = 2 * kPeriod;
        const auto deep = rebase_display_time_correction(
            corrector, display_time_mode(3, true, 1), 3 * kPeriod, 3 * kPeriod, kPeriod);
        require(corrector.mode == 3 && deep == 2 * kPeriod, "3X deep starts from the scaled 3X value");
        corrector.learned[3] = 3 * kPeriod;
        rebase_display_time_correction(corrector, 2, 3 * kPeriod, 3 * kPeriod, kPeriod);
        require(corrector.correction == 2 * kPeriod, "3X shallow keeps its own");
        rebase_display_time_correction(corrector, 3, 3 * kPeriod, 3 * kPeriod, kPeriod);
        require(corrector.correction == 3 * kPeriod, "3X deep its own");
    }
    {
        // DCS VR Control (0008): a slot taken after the switch moves every
        // real frame a period later. Nothing learned with one slot yet: the
        // correction moves by that period and settles; learned: restored.
        DisplayTimeCorrector corrector;
        corrector.mode = display_time_mode(3, true, 0);
        corrector.correction = 2 * kPeriod;
        corrector.count = 7;
        corrector.pending_step = 1;
        const auto one = rebase_display_time_for_depth(
            corrector, display_time_mode(3, true, 1), 1, kPeriod);
        require(one == 3 * kPeriod && corrector.mode == 3 &&
                corrector.skip == DisplayTimeCorrector::kSettleSamples &&
                corrector.count == 0 && corrector.pending_step == 0,
            "one slot: a period more, settled");
        corrector.learned[4] = 6 * kPeriod;
        rebase_display_time_for_depth(corrector, display_time_mode(3, true, 2), 1, kPeriod);
        require(corrector.correction == 6 * kPeriod && corrector.mode == 4, "two slots: learned");
        // A new presenter forgets its slots; the period is not known there.
        corrector.learned[2] = -1;
        corrector.last_period = kPeriod;
        rebase_display_time_for_depth(corrector, display_time_mode(3, true, 0), -2, 0);
        require(corrector.correction == 4 * kPeriod && corrector.mode == 2,
            "a new presenter: two periods back, on the last period seen");
        // Never below zero, never past the ceiling.
        corrector.correction = kPeriod;
        rebase_display_time_for_depth(corrector, 3, -1, kPeriod);
        rebase_display_time_for_depth(corrector, 3, -1, kPeriod);
        require(corrector.correction == 0, "clamped at zero");
        // observe_presented remembers the period.
        DisplayTimeCorrector fresh;
        observe_presented(fresh, 0, kPeriod);
        require(fresh.last_period == kPeriod, "last period kept");
    }
    {
        // DCS VR Control (0004): the first live 3X flight with release
        // anchoring held 33.3 ms (one virtual period, not the 55.6 ms the
        // presenter-anchored version had learned). Its real frames against
        // the told times, matched frame by frame in the log: 119 of 150
        // exact, 26 one period late (frames that missed their slot), 4 later
        // still. The median says the correction is right, and a window that
        // mixed cannot move it either way.
        DisplayTimeCorrector corrector;
        corrector.mode = 2;
        corrector.correction = 3 * kPeriod;
        bool moved = false;
        for (int i = 0; i < 150 * 4; ++i) {
            const int slot = i % 150;
            const Nanoseconds residual = slot < 119 ? 0 : slot < 145 ? kPeriod : 2 * kPeriod;
            moved = observe_presented(corrector, residual, kPeriod).changed || moved;
        }
        require(!moved && corrector.correction == 3 * kPeriod,
            "live 3X residuals keep the release-anchored correction");
        // All exact: learned for the shape, so a switch back restores it.
        for (std::size_t i = 0; i < DisplayTimeCorrector::kWindowSamples; ++i) {
            observe_presented(corrector, 0, kPeriod);
        }
        require(corrector.learned[2] == 3 * kPeriod, "learned in 3X");
    }
    const Pipeline triple{3, false, 5};      // measured on DCS/Pimax: +55.56 ms at 90 Hz
    const Pipeline deep_pair{2, true, 3};    // +33.3 ms
    const Pipeline shallow_pair{2, false, 2};
    {
        // Each shape on its own: told == real presentation time once settled.
        for (const Pipeline& pipeline : {triple, deep_pair, shallow_pair}) {
            TellSimulation sim;
            const std::size_t exact = sim.run(pipeline, 300, 100);
            require(exact == 100, "told time is the real presentation time in mode " +
                std::to_string(pipeline.frames) + (pipeline.deep ? " deep" : "") +
                " (" + std::to_string(exact) + "/100, correction " +
                std::to_string(sim.corrector.correction) + ")");
            require(sim.corrector.correction == pipeline.offset_periods * kPeriod,
                "correction equals the measured offset");
        }
    }
    {
        // Settles within a few seconds and never overshoots, although every
        // residual arrives two frames late.
        TellSimulation sim;
        Nanoseconds peak = 0;
        for (int i = 0; i < 200; ++i) {
            sim.run(triple, 1, 0);
            peak = std::max(peak, sim.corrector.correction);
        }
        require(sim.corrector.correction == 5 * kPeriod, "3X settles at five periods");
        require(peak == 5 * kPeriod, "no overshoot");
    }
    {
        // Switching shapes keeps it right: scaled the first time, learned after.
        TellSimulation sim;
        sim.run(triple, 300, 0);
        sim.switch_to(triple, deep_pair);
        require(sim.corrector.correction == 3 * kPeriod,
            "3X -> deep 2X rebases by the virtual periods: " + std::to_string(sim.corrector.correction));
        require(sim.run(deep_pair, 200, 150) == 150, "deep 2X exact after the switch");
        sim.switch_to(deep_pair, triple);
        require(sim.corrector.correction == 5 * kPeriod, "back to 3X uses what was learned there");
        require(sim.run(triple, 100, 90) == 90, "3X exact after switching back");
        sim.switch_to(triple, shallow_pair);
        require(sim.run(shallow_pair, 300, 100) == 100, "shallow 2X learned by measurement");
        require(sim.corrector.correction == 2 * kPeriod, "shallow 2X at two periods");
    }
    {
        // Small jitter (well under half a period) still converges to the grid.
        TellSimulation sim;
        sim.jitter = 300'000;
        sim.run(triple, 300, 0);
        require(sim.corrector.correction == 5 * kPeriod, "jitter tolerated");
    }
    {
        // Frames that disagree about where they land teach nothing.
        DisplayTimeCorrector corrector;
        for (int i = 0; i < 300; ++i) {
            observe_presented(corrector, (i % 2) ? 5 * kPeriod : 0, kPeriod);
        }
        require(corrector.correction == 0, "a spread window does not move the correction");
    }
    {
        // Never earlier than the presenter's own anchor, never beyond the cap.
        DisplayTimeCorrector corrector;
        for (int i = 0; i < 300; ++i) {
            observe_presented(corrector, -3 * kPeriod, kPeriod);
        }
        require(corrector.correction == 0, "correction is not negative");
        for (int i = 0; i < 3000; ++i) {
            observe_presented(corrector, 40 * kPeriod, kPeriod);
        }
        require(corrector.correction == DisplayTimeCorrector::kMaxPeriods * kPeriod, "correction capped");
        require(observe_presented(corrector, 0, 0).window_closed == false, "no period, no observation");
    }
    {
        // One stray window is not enough to move it.
        DisplayTimeCorrector corrector;
        for (std::size_t i = 0; i < DisplayTimeCorrector::kWindowSamples; ++i) {
            observe_presented(corrector, 2 * kPeriod, kPeriod);
        }
        require(corrector.correction == 0 && corrector.pending_step == 2, "first window only proposes");
        for (std::size_t i = 0; i < DisplayTimeCorrector::kWindowSamples; ++i) {
            observe_presented(corrector, 0, kPeriod);
        }
        require(corrector.correction == 0 && corrector.pending_step == 0, "a settled window cancels it");
    }
}

// ---------------------------------------------------------------------------
// Adaptive 2X/3X. Samples at the application's paced rate.

struct AdaptiveRun {
    Nanoseconds switched_at{-1};
    std::uint32_t target{};
    AdaptiveDecision decision;
};

// Feeds `seconds` of frames with a constant work time and asks for a decision
// each frame; stops at the first switch, which it applies.
AdaptiveRun drive(AdaptiveFrameGenController& controller, Nanoseconds& now, Nanoseconds seconds,
    Nanoseconds work, std::uint32_t late_every = 0) {
    AdaptiveRun run{};
    const Nanoseconds frame = kPeriod * controller.mode();
    const Nanoseconds end = now + seconds;
    std::uint32_t index = 0;
    while (now < end) {
        now += frame;
        controller.add_frame(now, work, work);
        if (late_every != 0 && ++index % late_every == 0) {
            controller.add_late(now);
        }
        const auto decision = controller.evaluate(now, kPeriod);
        if (decision.target != 0) {
            run.switched_at = now;
            run.target = decision.target;
            run.decision = decision;
            controller.switched(decision.target, now);
            return run;
        }
    }
    return run;
}

void adaptive_tests() {
    const Nanoseconds start = 50 * kSecond;
    {
        // DCS in 3X, paced to 30 but needing 15 ms: room for 45 with margin.
        AdaptiveFrameGenController controller;
        controller.start(3, start);
        Nanoseconds now = start;
        const auto run = drive(controller, now, 20 * kSecond, 15 * kMillisecond);
        require(run.target == 2 && run.decision.reason == AdaptiveReason::headroom, "3X -> 2X on headroom");
        require(run.switched_at - start >= 5 * kSecond, "not within the minimum dwell");
        require(run.switched_at - start <= 5 * kSecond + 2 * kPeriod * 3, "as soon as dwell and window allow");
        require(run.decision.stats.p90 == 15 * kMillisecond && run.decision.stats.samples >= 20, "stats reported");
        require(controller.mode() == 2, "controller follows the switch");
    }
    {
        // 20 ms is over 85% of two periods (18.9 ms): stays in 3X.
        AdaptiveFrameGenController controller;
        controller.start(3, start);
        Nanoseconds now = start;
        require(drive(controller, now, 60 * kSecond, 20 * kMillisecond).target == 0, "no downshift without margin");
    }
    {
        // Headroom, but its first synthetics are late now and then: stays.
        AdaptiveFrameGenController controller;
        controller.start(3, start);
        Nanoseconds now = start;
        require(drive(controller, now, 60 * kSecond, 12 * kMillisecond, 60).target == 0,
            "missed slots block a downshift");
    }
    {
        // A p90 is a p90: one slow frame in ten does not block it.
        AdaptiveFrameGenController controller;
        controller.start(3, start);
        for (int i = 0; i < 9; ++i) controller.add_frame(start + 2 * kSecond + i, 10 * kMillisecond, 10 * kMillisecond);
        controller.add_frame(start + 2 * kSecond + 9, 30 * kMillisecond, 30 * kMillisecond);
        const auto stats = controller.stats(start + 3 * kSecond, 3 * kSecond);
        require(stats.samples == 10 && stats.p90 == 10 * kMillisecond, "nearest-rank p90");
        // Samples inside the settle after a start are not counted.
        controller.add_frame(start + kSecond / 2, 50 * kMillisecond, 50 * kMillisecond);
        require(controller.stats(start + 3 * kSecond, 3 * kSecond).samples == 10, "settle ignored");
    }
    {
        // In 2X: slow frames send it back to 3X quickly, but never within
        // the dwell of the downshift.
        AdaptiveFrameGenController controller;
        controller.start(3, start);
        Nanoseconds now = start;
        const auto down = drive(controller, now, 20 * kSecond, 15 * kMillisecond);
        require(down.target == 2, "downshift first");
        const auto up = drive(controller, now, 20 * kSecond, 26 * kMillisecond);
        require(up.target == 3 && up.decision.reason == AdaptiveReason::slow, "2X -> 3X when p90 > two periods");
        require(up.switched_at - down.switched_at >= 5 * kSecond, "upshift respects the dwell");
        require(up.switched_at - down.switched_at <= 5 * kSecond + kSecond, "and is quick after it");
        // That was a flap: the next downshift needs twice the evidence.
        require(controller.downshift_window() == 6 * kSecond, "flap doubles the downshift window");
        const auto again = drive(controller, now, 30 * kSecond, 15 * kMillisecond);
        require(again.target == 2 && again.switched_at - up.switched_at >= 7 * kSecond,
            "second downshift waits for the longer window");
    }
    {
        // In 2X: missed slots send it back even when the work looks fine.
        AdaptiveFrameGenController controller;
        controller.start(2, start);
        Nanoseconds now = start;
        const auto up = drive(controller, now, 20 * kSecond, 10 * kMillisecond, 10);
        require(up.target == 3 && up.decision.reason == AdaptiveReason::late, "2X -> 3X on missed slots");
        require(up.switched_at - start >= 5 * kSecond && up.switched_at - start < 6 * kSecond, "after the dwell");
    }
    {
        // A downshift that holds for longer than the flap window resets the
        // evidence needed for the next one.
        AdaptiveFrameGenController controller;
        controller.start(3, start);
        Nanoseconds now = start;
        drive(controller, now, 20 * kSecond, 15 * kMillisecond);
        drive(controller, now, 30 * kSecond, 15 * kMillisecond); // stays in 2X
        const auto up = drive(controller, now, 10 * kSecond, 30 * kMillisecond);
        require(up.target == 3, "upshift");
        require(controller.downshift_window() == 3 * kSecond, "no flap, base window");
    }
    {
        // DCS VR Control (0004), the live flight's shape at 90 Hz: pipeline
        // latency 40 ms (what the first version judged, and never left 3X
        // on), but 15 ms of CPU and 18 ms of GPU per frame. Downshifts.
        AdaptiveFrameGenController controller;
        controller.start(3, start);
        Nanoseconds now = start;
        AdaptiveRun run{};
        while (now < start + 20 * kSecond && run.target == 0) {
            now += 3 * kPeriod;
            controller.add_latency(now, 40 * kMillisecond);
            controller.add_frame(now, 15 * kMillisecond, 18 * kMillisecond);
            const auto decision = controller.evaluate(now, kPeriod);
            if (decision.target != 0) { run.target = decision.target; run.decision = decision; }
        }
        require(run.target == 2 && run.decision.reason == AdaptiveReason::headroom, "throughput downshift");
        require(run.decision.stats.cpu_p90 == 15 * kMillisecond && run.decision.stats.gpu_p90 == 18 * kMillisecond &&
            run.decision.stats.latency_p90 == 40 * kMillisecond && run.decision.stats.p90 == 18 * kMillisecond,
            "components reported");
        require(run.decision.stats.limiter == AdaptiveLimiter::gpu, "GPU is the limiter");
    }
    {
        // Same, with 25 ms of GPU: two periods cannot hold it. Stays 3X.
        AdaptiveFrameGenController controller;
        controller.start(3, start);
        Nanoseconds now = start;
        bool moved = false;
        while (now < start + 60 * kSecond) {
            now += 3 * kPeriod;
            controller.add_latency(now, 40 * kMillisecond);
            controller.add_frame(now, 15 * kMillisecond, 25 * kMillisecond);
            moved = moved || controller.evaluate(now, kPeriod).target != 0;
        }
        require(!moved, "GPU-bound stays 3X");
    }
    {
        // No GPU figure: the latency stands in, so the live flight's 50 ms
        // keeps 3X ...
        AdaptiveFrameGenController controller;
        controller.start(3, start);
        Nanoseconds now = start;
        bool moved = false;
        while (now < start + 30 * kSecond) {
            now += 3 * kPeriod;
            controller.add_latency(now, 50 * kMillisecond);
            controller.add_frame(now, 15 * kMillisecond, -1);
            moved = moved || controller.evaluate(now, kPeriod).target != 0;
        }
        require(!moved, "latency fallback is conservative");
        const auto stats = controller.stats(now, kSecond);
        require(stats.gpu_samples == 0 && stats.p90 == 50 * kMillisecond, "fallback value");
    }
    {
        // ... and with no evidence at all for the GPU, nothing is judged.
        AdaptiveFrameGenController controller;
        controller.start(3, start);
        Nanoseconds now = start;
        bool moved = false;
        while (now < start + 30 * kSecond) {
            now += 3 * kPeriod;
            controller.add_frame(now, 10 * kMillisecond, -1);
            moved = moved || controller.evaluate(now, kPeriod).target != 0;
        }
        const auto stats = controller.stats(now, kSecond);
        require(!moved && stats.samples == 0 && stats.frames > 0 && stats.cpu_p90 == 10 * kMillisecond,
            "CPU alone never downshifts");
    }
    {
        // Mostly measured, a few frames without: still judged while nine in
        // ten have evidence; with fewer, not.
        for (int unmeasured_every : {20, 5}) {
            AdaptiveFrameGenController controller;
            controller.start(3, start);
            Nanoseconds now = start;
            bool moved = false;
            int index = 0;
            while (now < start + 20 * kSecond && !moved) {
                now += 3 * kPeriod;
                const bool unmeasured = ++index % unmeasured_every == 0;
                controller.add_frame(now, 12 * kMillisecond, unmeasured ? -1 : 14 * kMillisecond);
                moved = controller.evaluate(now, kPeriod).target != 0;
            }
            require(moved == (unmeasured_every == 20), "nine in ten judged");
        }
    }
    {
        // 2X: CPU over two periods goes back to 3X on its own.
        AdaptiveFrameGenController controller;
        controller.start(2, start);
        Nanoseconds now = start;
        AdaptiveDecision decision{};
        while (now < start + 10 * kSecond && decision.target == 0) {
            now += 2 * kPeriod;
            controller.add_frame(now, 24 * kMillisecond, 10 * kMillisecond);
            decision = controller.evaluate(now, kPeriod);
        }
        require(decision.target == 3 && decision.reason == AdaptiveReason::slow &&
            decision.stats.limiter == AdaptiveLimiter::cpu, "CPU-bound upshift");
    }
    {
        // DCS VR Control (0005), the live flights' shape: steady 2X at 12-16
        // ms of work, with one long application frame now and then (52, 72,
        // 100 ms) that leaves two first synthetics unwritten 20 ms apart.
        // That used to be the whole test for 2X -> 3X; it is one episode now.
        AdaptiveFrameGenController controller;
        controller.start(2, start);
        Nanoseconds now = start;
        AdaptiveDecision decision{};
        bool moved = false;
        std::uint32_t frame = 0;
        while (now < start + 60 * kSecond && !moved) {
            ++frame;
            // A hitch every 7 s: one 72 ms frame, then two misses 20 ms apart.
            const bool hitch = frame % 315 == 0;
            now += hitch ? 72 * kMillisecond : 2 * kPeriod;
            controller.add_frame(now, hitch ? 70 * kMillisecond : 14 * kMillisecond, 15 * kMillisecond);
            if (hitch) {
                controller.add_late(now);
                controller.add_late(now + 20 * kMillisecond);
            }
            decision = controller.evaluate(now, kPeriod);
            moved = decision.target != 0;
        }
        require(!moved, "single hitches do not leave 2X");
        require(controller.stats(now, 60 * kSecond).late >= 5, "each hitch is one episode");
    }
    {
        // A longer hitch, misses over 150 ms: two episodes, still not enough.
        AdaptiveFrameGenController controller;
        controller.start(2, start);
        const Nanoseconds at = start + 10 * kSecond;
        controller.add_late(at);
        controller.add_late(at + 50 * kMillisecond);
        controller.add_late(at + 99 * kMillisecond);
        controller.add_late(at + 150 * kMillisecond);
        const auto stats = controller.stats(at + kSecond, 2 * kSecond);
        require(stats.late == 2, "misses within the gap of an episode's first belong to it");
        require(controller.evaluate(at + 200 * kMillisecond, kPeriod).target == 0, "two episodes stay in 2X");
        // A third, distinct one inside the window: the trouble is sustained.
        controller.add_late(at + 900 * kMillisecond);
        const auto decision = controller.evaluate(at + 900 * kMillisecond, kPeriod);
        require(decision.target == 3 && decision.reason == AdaptiveReason::late && decision.stats.late == 3,
            "three episodes in the late window go to 3X");
        // The same three spread wider than the window do not.
        AdaptiveFrameGenController spread;
        spread.start(2, start);
        spread.add_late(at);
        spread.add_late(at + kSecond);
        spread.add_late(at + 2100 * kMillisecond);
        require(spread.evaluate(at + 2100 * kMillisecond, kPeriod).target == 0, "episodes outside the window");
    }
    {
        // An application that cannot hold 2X misses continuously: one miss
        // every 50 ms is an episode every 100 ms, and it leaves 2X as soon as
        // the dwell allows.
        AdaptiveFrameGenController controller;
        controller.start(2, start);
        Nanoseconds now = start;
        AdaptiveDecision decision{};
        while (now < start + 10 * kSecond && decision.target == 0) {
            now += 50 * kMillisecond;
            controller.add_frame(now, 14 * kMillisecond, 15 * kMillisecond);
            controller.add_late(now);
            decision = controller.evaluate(now, kPeriod);
        }
        require(decision.target == 3 && decision.reason == AdaptiveReason::late, "sustained misses go to 3X");
        require(now - start < 5 * kSecond + 100 * kMillisecond, "right after the dwell");
    }
    {
        // A stall (a pause, a loading screen) is not a rate: its frame is not
        // a sample, in either direction.
        AdaptiveFrameGenController controller;
        controller.start(2, start);
        Nanoseconds now = start + 10 * kSecond;
        for (int i = 0; i < 5; ++i) {
            now += 2 * kPeriod;
            controller.add_frame(now, 14 * kMillisecond, 15 * kMillisecond);
        }
        now += 15 * kSecond;
        controller.add_frame(now, 15 * kSecond, 15 * kSecond);
        controller.add_latency(now, 15 * kSecond);
        for (int i = 0; i < 2; ++i) {
            now += 2 * kPeriod;
            controller.add_frame(now, 14 * kMillisecond, 15 * kMillisecond);
        }
        const auto stats = controller.stats(now, 20 * kSecond);
        require(stats.frames == 7 && stats.p90 == 15 * kMillisecond && stats.latency_p90 == -1,
            "stall frames are not counted");
        require(controller.evaluate(now, kPeriod).target == 0, "a stall does not leave 2X");
        // But a frame of 200 ms, under the stall bound, is still evidence.
        controller.add_frame(now + 1, 200 * kMillisecond, 15 * kMillisecond);
        require(controller.stats(now + 1, 20 * kSecond).frames == 8, "slow frames count");
    }
    {
        // Steady 2X with margin stays there.
        AdaptiveFrameGenController controller;
        controller.start(2, start);
        Nanoseconds now = start;
        require(drive(controller, now, 60 * kSecond, 16 * kMillisecond).target == 0, "2X holds");
        require(controller.evaluate(now, 0).target == 0, "no period, no decision");
    }
}

// ---------------------------------------------------------------------------
// DCS Control (0047): the reversal back-off.

struct SwitchLog {
    std::vector<Nanoseconds> at;
    std::vector<std::uint32_t> to;
    std::vector<AdaptiveDecision> decisions;
};

// Frames at the shape's paced rate, `work3` in 3X and `work2` in 2X, with a
// missed slot every `late_gap2` in 2X (0: none); every switch is applied,
// and the run ends after `max_switches` of them (0: no limit).
SwitchLog drive_switches(AdaptiveFrameGenController& controller, Nanoseconds& now,
    Nanoseconds seconds, Nanoseconds work3, Nanoseconds work2, Nanoseconds late_gap2,
    std::size_t max_switches = 0) {
    SwitchLog log{};
    const Nanoseconds end = now + seconds;
    Nanoseconds next_late = now;
    while (now < end) {
        const bool two = controller.mode() == 2;
        now += kPeriod * controller.mode();
        const Nanoseconds work = two ? work2 : work3;
        controller.add_frame(now, work, work);
        if (two && late_gap2 > 0 && now >= next_late) {
            controller.add_late(now);
            next_late = now + late_gap2;
        }
        const auto decision = controller.evaluate(now, kPeriod);
        if (decision.target != 0 && decision.target != controller.mode()) {
            log.at.push_back(now);
            log.to.push_back(decision.target);
            log.decisions.push_back(decision);
            controller.switched(decision.target, now, decision.reason);
            if (max_switches != 0 && log.at.size() >= max_switches) {
                break;
            }
        }
    }
    return log;
}

// The soak's shape: 9 ms of work in either shape, and in 2X a missed slot
// every 200 ms (about five episodes a second).
constexpr Nanoseconds kSoakWork = 9 * kMillisecond;
constexpr Nanoseconds kSoakLate = 200 * kMillisecond;

void backoff_tests() {
    const Nanoseconds start = 50 * kSecond;
    const Nanoseconds slack = 200 * kMillisecond;
    {
        // The soak's ping-pong: every return to 3X is at min_dwell, and each
        // quick one doubles the next 3X stay: 5, 10, 20, 40 s, then the
        // flap-doubled downshift window's 49 s (48 + the settle).
        AdaptiveFrameGenController controller;
        controller.start(2, start);
        Nanoseconds now = start;
        const auto log = drive_switches(controller, now, 190 * kSecond, kSoakWork, kSoakWork,
            kSoakLate);
        require(log.at.size() >= 10, "the ping-pong still switches");
        const Nanoseconds three_stays[] = {5 * kSecond, 10 * kSecond, 20 * kSecond,
            40 * kSecond, 49 * kSecond};
        Nanoseconds before = start;
        std::size_t threes = 0;
        for (std::size_t i = 0; i < log.at.size(); ++i) {
            const Nanoseconds stay = log.at[i] - before;
            if (log.to[i] == 3) {
                require(log.decisions[i].reason == AdaptiveReason::late, "up on missed slots");
                require(stay >= 5 * kSecond && stay <= 5 * kSecond + slack,
                    "2X -> 3X at min_dwell at every level");
            } else {
                require(log.decisions[i].reason == AdaptiveReason::headroom, "down on headroom");
                if (threes < 5) {
                    require(stay >= three_stays[threes] && stay <= three_stays[threes] + slack,
                        "3X stay " + std::to_string(threes) + " doubles");
                }
                ++threes;
            }
            before = log.at[i];
        }
        require(threes >= 5, "five 3X stays");
        require(controller.backoff_level(now) == 3, "level 3 at most");
        // Without the back-off (0046's controller: a hold that never grows)
        // the same 190 s switch more, and 3X is left after 5 s at first.
        AdaptiveConfig old_config{};
        old_config.max_hold = old_config.min_dwell;
        AdaptiveFrameGenController old_controller(old_config);
        old_controller.start(2, start);
        Nanoseconds old_now = start;
        const auto old_log = drive_switches(old_controller, old_now, 190 * kSecond,
            kSoakWork, kSoakWork, kSoakLate);
        require(old_log.at.size() > log.at.size(), "the switches thin out");
        require(old_log.at[3] - old_log.at[2] < 7 * kSecond + slack, "0046 left 3X within 7 s");
    }
    {
        // At level 3, 2X -> 3X still takes min_dwell: on missed slots and on
        // overload (24 ms, over two periods) alike.
        for (int which = 0; which < 2; ++which) {
            AdaptiveFrameGenController controller;
            controller.start(2, start);
            Nanoseconds now = start;
            // Up 5, down 10, up 15, down 25, up 30, down 50, up 55 (level
            // 3), down 95.
            drive_switches(controller, now, 120 * kSecond, kSoakWork, kSoakWork, kSoakLate, 7);
            const auto down = drive_switches(controller, now, 60 * kSecond, kSoakWork,
                kSoakWork, 0, 1);
            require(down.at.size() == 1 && controller.mode() == 2 &&
                controller.backoff_level(now) == 3, "in 2X at level 3");
            const auto up = which == 0
                ? drive_switches(controller, now, 20 * kSecond, kSoakWork, kSoakWork, kSoakLate, 1)
                : drive_switches(controller, now, 20 * kSecond, kSoakWork, 24 * kMillisecond, 0, 1);
            require(up.at.size() == 1 && up.decisions[0].reason ==
                (which == 0 ? AdaptiveReason::late : AdaptiveReason::slow), "with its reason");
            require(up.at[0] - down.at[0] >= 5 * kSecond &&
                up.at[0] - down.at[0] <= 5 * kSecond + slack, "at min_dwell");
        }
    }
    {
        // A sustained clean 2X never pays any hold: it stays, and when it
        // does need 3X later it goes as soon as the evidence says so.
        AdaptiveFrameGenController controller;
        controller.start(2, start);
        Nanoseconds now = start;
        require(drive_switches(controller, now, 200 * kSecond, kSoakWork, kSoakWork, 0).at.empty(),
            "clean 2X stays");
        require(controller.backoff_level(now) == 0, "and owes nothing");
        const Nanoseconds from = now;
        const auto up = drive_switches(controller, now, 10 * kSecond, kSoakWork,
            30 * kMillisecond, 0, 1);
        require(up.at.size() == 1 && up.at[0] - from <= kSecond, "at once");
    }
    {
        // The level decays: one off per clean minute since the last quick
        // return to 3X; a return long after leaving it does not raise it.
        AdaptiveFrameGenController controller;
        controller.start(2, start);
        Nanoseconds now = start;
        const auto log = drive_switches(controller, now, 120 * kSecond, kSoakWork, kSoakWork,
            kSoakLate, 7);
        const Nanoseconds raised = log.at.at(6); // the return at 55 s: level 3
        require(controller.backoff_level(raised) == 3, "level 3");
        require(controller.backoff_level(raised + 59 * kSecond) == 3 &&
            controller.hold(raised + 59 * kSecond) == 40 * kSecond, "a minute holds it");
        require(controller.backoff_level(raised + 60 * kSecond) == 2 &&
            controller.hold(raised + 60 * kSecond) == 20 * kSecond, "a clean minute halves the hold");
        require(controller.backoff_level(raised + 120 * kSecond) == 1 &&
            controller.hold(raised + 120 * kSecond) == 10 * kSecond, "two, a quarter");
        require(controller.backoff_level(raised + 180 * kSecond) == 0 &&
            controller.hold(raised + 180 * kSecond) == 5 * kSecond, "three, back to min_dwell");
        // Down at 95 s; clean 2X until 150 s after the raise (level 1),
        // then missed slots: the return is long after leaving 3X.
        const auto calm = drive_switches(controller, now, raised + 150 * kSecond - now,
            kSoakWork, kSoakWork, 0);
        require(calm.at.size() == 1 && calm.to[0] == 2 && controller.backoff_level(now) == 1,
            "down once, decayed to 1");
        const auto up = drive_switches(controller, now, 20 * kSecond, kSoakWork, kSoakWork,
            kSoakLate, 1);
        require(up.at.size() == 1 && controller.backoff_level(up.at[0]) == 1, "not raised");
        // 3X then holds level 1's 10 s, and a quick return raises it to 2.
        const auto pair = drive_switches(controller, now, 40 * kSecond, kSoakWork, kSoakWork,
            kSoakLate, 2);
        require(pair.at.size() == 2 && pair.at[0] - up.at[0] >= 10 * kSecond &&
            pair.at[0] - up.at[0] <= 10 * kSecond + slack, "level 1's 10 s in 3X");
        require(pair.at[1] - pair.at[0] <= 5 * kSecond + slack &&
            controller.backoff_level(pair.at[1]) == 2, "raised by the quick return");
        // A start (a manual choice, a scene change) clears it.
        controller.start(3, now);
        require(controller.backoff_level(now) == 0 && controller.hold(now) == 5 * kSecond,
            "start clears the back-off");
    }
    {
        // Probes are trials with a back-off of their own: a failed one does
        // not raise the level.
        AdaptiveConfig config{};
        config.probe = true;
        AdaptiveFrameGenController controller(config);
        controller.start(3, start);
        const Nanoseconds at = start + 30 * kSecond;
        controller.switched(2, at, AdaptiveReason::probe);
        controller.switched(3, at + 2 * kSecond, AdaptiveReason::probe_failed);
        require(controller.backoff_level(at + 2 * kSecond) == 0, "probes are not counted");
    }
}

// ---------------------------------------------------------------------------
// DCS VR Control (0006): late submissions, the late-frame skip, and the
// synthesis GPU split.

// ---------------------------------------------------------------------------
// DCS VR Control (0007): probing 2X from a stable 3X.

struct ProbeRun {
    std::vector<Nanoseconds> started;
    std::vector<Nanoseconds> failed;
    std::vector<Nanoseconds> kept;
    std::vector<Nanoseconds> skipped;
    std::vector<Nanoseconds> intervals; // the next interval at each failure
    Nanoseconds other_switch{-1};
};

// An application whose work reads `work3` in 3X (inflated by the cap or not)
// and `work2` in 2X, missing a 2X slot every `late_every_2x` frames (0:
// never). Probe events are acted on as the layer acts on them.
ProbeRun drive_probes(AdaptiveFrameGenController& controller, Nanoseconds& now,
    Nanoseconds seconds, Nanoseconds work3, Nanoseconds work2,
    std::uint32_t late_every_2x, double projected_load = -1.0) {
    ProbeRun run{};
    const Nanoseconds end = now + seconds;
    std::uint32_t index = 0;
    while (now < end) {
        const Nanoseconds frame = kPeriod * controller.mode();
        now += frame;
        const Nanoseconds work = controller.mode() == 3 ? work3 : work2;
        controller.add_frame(now, work, work);
        if (controller.mode() == 2 && late_every_2x != 0 && ++index % late_every_2x == 0) {
            controller.add_late(now);
        }
        if (projected_load >= 0.0) {
            controller.set_projected_gpu_load(now, projected_load);
        }
        const auto decision = controller.evaluate(now, kPeriod);
        switch (decision.probe) {
        case AdaptiveProbeEvent::started: run.started.push_back(now); break;
        case AdaptiveProbeEvent::failed:
            run.failed.push_back(now);
            run.intervals.push_back(decision.probe_interval);
            break;
        case AdaptiveProbeEvent::kept:
            run.kept.push_back(now);
            controller.probe_kept(now);
            break;
        case AdaptiveProbeEvent::skipped:
            run.skipped.push_back(now);
            controller.probe_skipped(now);
            break;
        default: break;
        }
        if (decision.target != 0) {
            if (decision.reason != AdaptiveReason::probe &&
                decision.reason != AdaptiveReason::probe_failed &&
                run.other_switch < 0) {
                run.other_switch = now;
            }
            controller.switched(decision.target, now, decision.reason);
        }
    }
    return run;
}

void probe_tests() {
    const Nanoseconds start = 50 * kSecond;
    AdaptiveConfig config;
    config.probe = true;
    {
        // Off by default: the 0004-0006 behaviour is unchanged without it.
        AdaptiveFrameGenController controller;
        controller.start(3, start);
        Nanoseconds now = start;
        const auto run = drive_probes(controller, now, 60 * kSecond, 27 * kMillisecond, 20 * kMillisecond, 0);
        require(run.started.empty() && controller.mode() == 3, "no probe unless configured");
    }
    {
        // The live case: 3X reads 27 ms a frame - its own cap, not the
        // application's work - over the 18.9 ms the headroom rule needs, so
        // the rules alone never leave 3X. The application really needs 20 ms
        // and holds 2X (45 at 90 Hz) without a missed slot: the probe finds
        // that and keeps 2X.
        AdaptiveFrameGenController controller(config);
        controller.start(3, start);
        Nanoseconds now = start;
        const auto run = drive_probes(controller, now, 90 * kSecond, 27 * kMillisecond, 20 * kMillisecond, 0);
        require(run.started.size() == 1, "one probe: " + std::to_string(run.started.size()));
        require(run.started[0] - start >= 20 * kSecond && run.started[0] - start < 20 * kSecond + 4 * kPeriod,
            "after the probe interval in a stable 3X");
        require(run.kept.size() == 1 && run.failed.empty(), "the window held");
        // DCS VR Control (0009): a three-second window.
        require(run.kept[0] - run.started[0] >= 3000 * kMillisecond &&
                run.kept[0] - run.started[0] < 3000 * kMillisecond + 3 * kPeriod,
            "kept at the end of the window");
        require(run.other_switch < 0 && controller.mode() == 2, "and 2X stays");
        require(!controller.probing() && controller.probe_interval() == 20 * kSecond, "the interval is the base one");
    }
    {
        // An application that cannot hold 2X: a slot missed every third
        // frame. Each probe goes back to 3X within a second (past the dwell),
        // and the interval doubles to its ceiling: 20, 40, 80, 120, 120 s.
        AdaptiveFrameGenController controller(config);
        controller.start(3, start);
        Nanoseconds now = start;
        const auto run = drive_probes(controller, now, 500 * kSecond, 27 * kMillisecond, 20 * kMillisecond, 3);
        require(run.started.size() >= 5 && run.failed.size() >= 5, "probes made and failed: " +
            std::to_string(run.started.size()) + "/" + std::to_string(run.failed.size()));
        require(run.kept.empty() && run.other_switch < 0, "never kept, never another switch");
        for (std::size_t i = 0; i < run.failed.size(); ++i) {
            // DCS VR Control (0009): a settle of a second.
            require(run.failed[i] - run.started[i] < 1500 * kMillisecond,
                "back to 3X quickly: " + std::to_string(run.failed[i] - run.started[i]));
            require(run.failed[i] - run.started[i] >= 1000 * kMillisecond, "not before the probe's settle");
        }
        const Nanoseconds expected[] = {40 * kSecond, 80 * kSecond, 120 * kSecond, 120 * kSecond};
        for (std::size_t i = 0; i < 4; ++i) {
            require(run.intervals[i] == expected[i], "backoff " + std::to_string(i) + ": " +
                std::to_string(run.intervals[i]));
            const Nanoseconds gap = run.started[i + 1] - run.failed[i];
            require(gap >= expected[i] && gap < expected[i] + 4 * kPeriod,
                "next probe after the grown interval: " + std::to_string(gap));
        }
        require(controller.mode() == 3, "ends in 3X");
    }
    {
        // A failure resets once one holds: back to the base interval.
        AdaptiveFrameGenController controller(config);
        controller.start(3, start);
        Nanoseconds now = start;
        auto first = drive_probes(controller, now, 25 * kSecond, 27 * kMillisecond, 20 * kMillisecond, 3);
        require(first.failed.size() == 1 && controller.probe_interval() == 40 * kSecond, "one failure");
        auto second = drive_probes(controller, now, 50 * kSecond, 27 * kMillisecond, 20 * kMillisecond, 0);
        // DCS VR Control (0008): kept is not yet held; the interval stands
        // until a return to 3X says whether 2X lasted past flap_window.
        require(second.kept.size() == 1 && controller.probe_interval() == 40 * kSecond,
            "a kept probe is judged later: " + std::to_string(controller.probe_interval()));
        // 2X holds for a minute, then the application slows down for good:
        // the probe succeeded, and the next one is due at the base interval.
        auto held = drive_probes(controller, now, 60 * kSecond, 27 * kMillisecond, 20 * kMillisecond, 0);
        require(held.other_switch < 0 && controller.mode() == 2, "2X holds");
        auto slowed = drive_probes(controller, now, 3 * kSecond, 27 * kMillisecond, 25 * kMillisecond, 0);
        require(slowed.other_switch >= 0 && controller.mode() == 3, "back to 3X on the rules");
        require(controller.probe_interval() == 20 * kSecond,
            "a probe that held past flap_window resets: " + std::to_string(controller.probe_interval()));
    }
    {
        // DCS VR Control (0008): the review's flapping case. 20 ms of work a
        // frame (2X holds it, the headroom rule's 18.9 ms never lets 3X go)
        // and a 0.8 s burst of 26 ms every 7 s. 0007 kept every probe whose
        // 2.5 s window missed the burst, went back to 3X on the burst a few
        // seconds later, reset the interval to 20 s and cleared the flap
        // record: 24 switches in ten minutes.
        AdaptiveFrameGenController controller(config);
        controller.start(2, start);
        Nanoseconds now = start;
        std::uint32_t switches = 0;
        std::uint32_t probe_switches = 0;
        const Nanoseconds end = now + 600 * kSecond;
        while (now < end) {
            const Nanoseconds phase = (now - start) % (7 * kSecond);
            const Nanoseconds work = phase < 800 * kMillisecond ? 26 * kMillisecond : 20 * kMillisecond;
            const Nanoseconds frame = controller.mode() == 3
                ? 3 * kPeriod
                : std::max(2 * kPeriod, work);
            now += frame;
            controller.add_frame(now, work, work);
            if (controller.mode() == 2 && work > 2 * kPeriod) {
                controller.add_late(now);
            }
            const auto decision = controller.evaluate(now, kPeriod);
            if (decision.probe == AdaptiveProbeEvent::kept) {
                controller.probe_kept(now);
            } else if (decision.probe == AdaptiveProbeEvent::skipped) {
                controller.probe_skipped(now);
            }
            if (decision.target != 0 && decision.target != controller.mode()) {
                ++switches;
                probe_switches += decision.reason == AdaptiveReason::probe ? 1U : 0U;
                controller.switched(decision.target, now, decision.reason);
            }
        }
        std::cout << "  flapping burst case: " << switches << " switches in 10 min ("
                  << probe_switches << " probes), probe interval now "
                  << controller.probe_interval() / kSecond << " s\n";
        require(switches <= 14, "a burst every 7 s does not flap: " + std::to_string(switches));
        require(controller.probe_interval() == 120 * kSecond, "backed off to the ceiling");
    }
    {
        // DCS VR Control (0008): a probe does not wipe the headroom rule's
        // flap record. A headroom downshift, an upshift within flap_window
        // (doubles the window to 6 s), a probe that fails: the window stays
        // doubled rather than being reset by the probe's upshift.
        AdaptiveConfig flap = config;
        flap.probe_interval = 8 * kSecond;
        AdaptiveFrameGenController controller(flap);
        controller.start(3, start);
        Nanoseconds now = start;
        controller.switched(2, now += 10 * kSecond, AdaptiveReason::headroom);
        controller.switched(3, now += 6 * kSecond, AdaptiveReason::slow);
        require(controller.downshift_window() == 6 * kSecond, "a real flap doubles the window");
        controller.switched(2, now += 9 * kSecond, AdaptiveReason::probe);
        controller.switched(3, now += 6 * kSecond, AdaptiveReason::probe_failed);
        require(controller.downshift_window() == 6 * kSecond,
            "a probe's upshift leaves it doubled: " + std::to_string(controller.downshift_window()));
        require(controller.probe_interval() == 16 * kSecond, "and backs the probe off");
    }
    {
        // DCS VR Control (0008): a started probe the layer could not act on
        // (the presenter's drain failed) is moved on with probe_skipped, and
        // is not started again on every following frame.
        AdaptiveFrameGenController controller(config);
        controller.start(3, start);
        Nanoseconds now = start + 21 * kSecond;
        for (int i = 0; i < 40; ++i) {
            controller.add_frame(now - i * 3 * kPeriod, 20 * kMillisecond, 20 * kMillisecond);
        }
        auto decision = controller.evaluate(now, kPeriod);
        require(decision.probe == AdaptiveProbeEvent::started, "a probe is due");
        require(controller.evaluate(now + kPeriod, kPeriod).probe == AdaptiveProbeEvent::started,
            "and stays due while nothing acts on it");
        controller.probe_skipped(now);
        require(controller.evaluate(now + 3 * kPeriod, kPeriod).probe == AdaptiveProbeEvent::none,
            "not started again once skipped");
        require(controller.next_probe_at() == now + 20 * kSecond && controller.mode() == 3,
            "next one an interval later, still in 3X");
    }
    {
        // Clearly impossible: a median of 32 ms is more than 1.4 x two
        // periods (31.1 ms). No probe, and no backoff for it either.
        AdaptiveFrameGenController controller(config);
        controller.start(3, start);
        Nanoseconds now = start;
        const auto run = drive_probes(controller, now, 70 * kSecond, 32 * kMillisecond, 20 * kMillisecond, 0);
        require(run.started.empty() && run.skipped.size() == 3, "skipped at 20, 40, 60 s: " +
            std::to_string(run.skipped.size()));
        require(controller.probe_interval() == 20 * kSecond, "skips do not grow the interval");
    }
    {
        // Or the GPU says so: at 2X it would need 115% of the adapter.
        AdaptiveFrameGenController controller(config);
        controller.start(3, start);
        Nanoseconds now = start;
        const auto run = drive_probes(controller, now, 30 * kSecond, 27 * kMillisecond, 20 * kMillisecond, 0, 1.15);
        require(run.started.empty() && run.skipped.size() == 1, "GPU rules it out");
        Nanoseconds later = now;
        const auto fits = drive_probes(controller, later, 30 * kSecond, 27 * kMillisecond, 20 * kMillisecond, 0, 0.8);
        require(fits.started.size() == 1, "and in once it fits");
    }
    {
        // A probe that runs slow in 2X (p90 over two periods) without a
        // missed slot fails as well.
        AdaptiveFrameGenController controller(config);
        controller.start(3, start);
        Nanoseconds now = start;
        const auto run = drive_probes(controller, now, 25 * kSecond, 27 * kMillisecond, 25 * kMillisecond, 0);
        require(run.failed.size() == 1 && run.failed[0] - run.started[0] < 1500 * kMillisecond,
            "slow fails the probe");
    }
    {
        // The median is reported beside the p90.
        AdaptiveFrameGenController controller;
        controller.start(3, start);
        for (int i = 0; i < 10; ++i) {
            controller.add_frame(start + 2 * kSecond + i, (10 + i) * kMillisecond, 1 * kMillisecond);
        }
        const auto stats = controller.stats(start + 3 * kSecond, 3 * kSecond);
        require(stats.p50 == 14 * kMillisecond && stats.p90 == 18 * kMillisecond, "p50 and p90: " +
            std::to_string(stats.p50) + " " + std::to_string(stats.p90));
    }
}

// ---------------------------------------------------------------------------
// DCS VR Control (0007): holds attributed to frames.

void blocked_interval_tests() {
    constexpr std::uint32_t render = 1;
    constexpr std::uint32_t wait = 2;
    {
        // DCS's shape: the render thread released at 0 and held 5 ms in its
        // xrEndFrame at the end; the wait thread held 4 ms in xrWaitFrame
        // before the render thread could begin (at 8 ms), and 10 ms later
        // while the render thread drew. Only the first wait counts.
        BlockedIntervalLog log;
        log.add(render, 30 * kMillisecond, 35 * kMillisecond);
        log.add(wait, 2 * kMillisecond, 6 * kMillisecond);
        log.add(wait, 12 * kMillisecond, 22 * kMillisecond);
        const auto split = log.blocked(0, 35 * kMillisecond, render, 8 * kMillisecond);
        require(split.own == 5 * kMillisecond, "own holds: " + std::to_string(split.own));
        require(split.total == 9 * kMillisecond, "plus the wait before the begin: " + std::to_string(split.total));
    }
    {
        // Two threads held at once delay the frame once; a hold straddling
        // the frame's start is clipped to it.
        BlockedIntervalLog log;
        log.add(render, -5 * kMillisecond, 3 * kMillisecond);
        log.add(wait, 1 * kMillisecond, 4 * kMillisecond);
        const auto split = log.blocked(0, 20 * kMillisecond, render, 20 * kMillisecond);
        require(split.own == 3 * kMillisecond && split.total == 4 * kMillisecond, "union, clipped");
    }
    {
        // Holds outside the frame do not count; an empty interval is zero.
        BlockedIntervalLog log;
        log.add(render, 50 * kMillisecond, 60 * kMillisecond);
        log.add(render, 5, 5);
        require(log.blocked(0, 40 * kMillisecond, render, 40 * kMillisecond).total == 0, "outside");
        require(log.blocked(10, 10, render, 10).total == 0, "empty frame");
        // The ring forgets the oldest.
        for (std::size_t i = 0; i < BlockedIntervalLog::kCapacity; ++i) {
            log.add(render, 100 * kMillisecond + static_cast<Nanoseconds>(i) * 10, 100 * kMillisecond + static_cast<Nanoseconds>(i) * 10 + 5);
        }
        require(log.blocked(0, 70 * kMillisecond, render, 0).total == 0, "overwritten");
        log.reset();
        require(log.blocked(0, 200 * kMillisecond, render, 0).total == 0, "reset");
    }
}

// ---------------------------------------------------------------------------
// DCS Control (0148): the application's GPU bracket only while the sampler's
// reading is not judged. sample_application_throughput, modelled frame by
// frame: at frame k's entry the open bracket is closed (it completes on the
// GPU two frames later and is collected at the first entry after that), the
// judged GPU figure is the sampler's reading (valid, with frames, at most a
// second old) or else the newest bracket collected within 250 ms, or none;
// when frame k returns, a bracket is opened - always (before 0148) or only
// while frame_gpu_bracket_wanted says so. The judged figure must be the same
// one, frame by frame: the sampler, the very same bracket, or none.

struct BracketGateRun {
    // Per frame: -1 the sampler, -2 nothing, otherwise the frame whose
    // bracket was judged.
    std::vector<std::int64_t> judged;
    std::size_t opens{};
};

BracketGateRun run_bracket_gate(bool gated, Nanoseconds interval, bool sampler,
    Nanoseconds stop, Nanoseconds restart, Nanoseconds end) {
    BracketGateRun run;
    constexpr Nanoseconds kSamplerInterval = 250 * kMillisecond;
    struct Pending { std::int64_t frame; Nanoseconds complete; };
    std::deque<Pending> pending;
    std::int64_t open_frame = -1;
    std::int64_t last_bracket = -1;
    Nanoseconds last_bracket_at = 0;
    bool wanted = true;
    std::int64_t frame = 0;
    for (Nanoseconds now = 0; now < end; now += interval, ++frame) {
        if (open_frame >= 0) {
            pending.push_back({open_frame, now + 2 * interval});
            open_frame = -1;
        }
        while (!pending.empty() && pending.front().complete <= now) {
            last_bracket = pending.front().frame;
            last_bracket_at = now;
            pending.pop_front();
        }
        GpuBusyReading reading{};
        if (sampler) {
            // The newest reading at or before now: one every 250 ms, none
            // taken in [stop, restart).
            Nanoseconds at = (now / kSamplerInterval) * kSamplerInterval;
            if (at >= stop && at < restart) {
                at = ((stop - 1) / kSamplerInterval) * kSamplerInterval;
            }
            if (at > 0) {
                reading.valid = true;
                reading.at = at;
                reading.per_frame = kMillisecond;
            }
        }
        std::int64_t judged = -2;
        if (reading.valid && now - reading.at <= kSecond && reading.per_frame >= 0) {
            judged = -1;
        } else if (last_bracket >= 0 && now - last_bracket_at < 250 * kMillisecond) {
            judged = last_bracket;
        }
        run.judged.push_back(judged);
        // The layer decides from its second frame on (the first has no
        // interval to judge and leaves the bracket on).
        if (frame > 0) {
            wanted = !gated || frame_gpu_bracket_wanted(sampler, reading, now);
        }
        if (wanted) {
            open_frame = frame;
            ++run.opens;
        }
    }
    return run;
}

void gpu_bracket_gate_tests() {
    {
        GpuBusyReading reading{};
        require(frame_gpu_bracket_wanted(false, reading, kSecond), "bracket: no sampler, always");
        require(frame_gpu_bracket_wanted(true, reading, kSecond), "bracket: no reading yet");
        reading.valid = true;
        reading.at = 10 * kSecond;
        reading.per_frame = -1;
        require(frame_gpu_bracket_wanted(true, reading, 10 * kSecond), "bracket: a reading without frames");
        reading.per_frame = 5 * kMillisecond;
        require(!frame_gpu_bracket_wanted(true, reading, 10 * kSecond), "bracket: a fresh reading, none");
        require(!frame_gpu_bracket_wanted(true, reading, 10 * kSecond + kSecond - kGpuBracketLead),
            "bracket: none up to the lead");
        require(frame_gpu_bracket_wanted(true, reading, 10 * kSecond + kSecond - kGpuBracketLead + 1),
            "bracket: on past the lead");
        require(frame_gpu_bracket_wanted(false, reading, 10 * kSecond), "bracket: no sampler, a reading ignored");
    }
    // 90, 30 and 10 frames a second; the sampler stops for three seconds and
    // comes back, or is not there at all.
    for (const Nanoseconds interval : {11'111'111LL, 33'333'333LL, 100'000'000LL}) {
        for (const bool sampler : {true, false}) {
            const auto before = run_bracket_gate(false, interval, sampler, 3 * kSecond, 6 * kSecond, 9 * kSecond);
            const auto after = run_bracket_gate(true, interval, sampler, 3 * kSecond, 6 * kSecond, 9 * kSecond);
            require(before.judged.size() == after.judged.size(), "bracket: same frames");
            for (std::size_t index = 0; index < before.judged.size(); ++index) {
                require(before.judged[index] == after.judged[index],
                    "bracket: frame " + std::to_string(index) + " at " + std::to_string(interval) +
                        " ns judged " + std::to_string(after.judged[index]) + ", before 0148 " +
                        std::to_string(before.judged[index]));
            }
            std::size_t fallback = 0;
            for (std::size_t index = 0; index < after.judged.size(); ++index) {
                // The first bracket is collected at the fourth frame.
                require(index < 3 || after.judged[index] != -2,
                    "bracket: frame " + std::to_string(index) + " has no GPU figure");
                fallback += after.judged[index] >= 0 ? 1U : 0U;
            }
            if (sampler) {
                // The fallback still produces timings while the sampler is
                // stale (more than a second without a reading)...
                require(fallback >= static_cast<std::size_t>((2 * kSecond) / interval) - 1U,
                    "bracket: the fallback has brackets while the sampler is stale: " + std::to_string(fallback));
                // ...and brackets run only around that: from the lead before
                // the reading turns stale until a fresh one, of 9 s.
                require(after.opens * 2 < before.opens,
                    "bracket: brackets run while the sampler is fresh: " + std::to_string(after.opens) + " of " +
                        std::to_string(before.opens));
            } else {
                require(after.opens == before.opens, "bracket: no sampler, every frame bracketed as before");
            }
        }
    }
    std::cout << "GPU bracket only while the sampler is not judged: same judged figure, frame by frame\n";
}

// ---------------------------------------------------------------------------
// DCS VR Control (0007): GPU busy per frame.

void gpu_busy_tests() {
    {
        GpuBusyMeter meter;
        require(!meter.latest().valid, "nothing yet");
        // 250 ms: the process's busiest engine ran 100 ms, the adapter's
        // 150 ms, over 8 application frames.
        meter.observe({kSecond, 100 * kMillisecond, 150 * kMillisecond, 8, 250 * kMillisecond});
        const auto reading = meter.latest();
        require(reading.valid && reading.per_frame == 12'500'000, "busy per frame: " + std::to_string(reading.per_frame));
        require(reading.process_load > 0.399 && reading.process_load < 0.401, "process load");
        require(reading.adapter_load > 0.599 && reading.adapter_load < 0.601, "adapter load");
        require(meter.fresh(kSecond + 500 * kMillisecond, kSecond).valid, "fresh");
        require(!meter.fresh(3 * kSecond, kSecond).valid, "stale");
    }
    {
        // Short samples are folded into the next.
        GpuBusyMeter meter;
        meter.observe({100 * kMillisecond, 20 * kMillisecond, 20 * kMillisecond, 2, 100 * kMillisecond});
        require(!meter.latest().valid, "too short alone");
        meter.observe({200 * kMillisecond, 30 * kMillisecond, 40 * kMillisecond, 3, 100 * kMillisecond});
        require(meter.latest().valid && meter.latest().per_frame == 10 * kMillisecond, "folded: " +
            std::to_string(meter.latest().per_frame));
        // No frames: loads, but nothing per frame.
        meter.observe({500 * kMillisecond, 30 * kMillisecond, 40 * kMillisecond, 0, 300 * kMillisecond});
        require(meter.latest().valid && meter.latest().per_frame == -1, "no frames");
        // Counters that went backwards start over.
        meter.observe({600 * kMillisecond, -5, 10, 1, 100 * kMillisecond});
        meter.observe({700 * kMillisecond, 10 * kMillisecond, 10 * kMillisecond, 1, 100 * kMillisecond});
        require(meter.latest().at == 500 * kMillisecond, "the bad sample and its fold are dropped");
        // The adapter is never less loaded than the process on it.
        GpuBusyMeter other;
        other.observe({kSecond, 200 * kMillisecond, 100 * kMillisecond, 4, 400 * kMillisecond});
        require(other.latest().adapter_load >= other.latest().process_load, "adapter >= process");
    }
    {
        // 2X projection: the process's 40% grows by half, the 20% that is
        // everyone else's stays.
        const double load = projected_gpu_load_at_double_rate(0.4, 0.6);
        require(load > 0.799 && load < 0.801, "projected: " + std::to_string(load));
        require(projected_gpu_load_at_double_rate(0.7, 0.7) > 1.0, "a busy GPU projects past 1");
    }
}

// ---------------------------------------------------------------------------
// DCS VR Control (0007): 3X's deeper pipeline.

// DCS VR Control (0009): the live flight of 2026-10-05 23:22, light mission
// -> heavy mission -> the light one reloaded, at the controller's level.
void scene_change_tests() {
    const Nanoseconds start = 70 * kSecond;
    AdaptiveConfig config;
    config.probe = true;
    {
        require(!scene_change_gap(999 * kMillisecond), "under a second is a hitch");
        require(scene_change_gap(kSecond) && scene_change_gap(25 * kSecond), "a second or more is a scene");
    }
    {
        // DCS Control (0045): the locked part of a scene change is retried
        // without waiting, its gap kept; a newer gap starts it over.
        SceneReset reset;
        require(!reset.pending && reset.gap < 0, "nothing pending at first");
        reset.missed();
        require(!reset.pending && !reset.retrying, "a miss with nothing pending keeps nothing");
        reset.begin(22 * kSecond);
        require(reset.pending && !reset.zero_wait(false) && reset.zero_wait(true),
            "a first attempt waits, bounded, unless the latch has tripped");
        reset.missed();
        require(reset.pending && reset.gap == 22 * kSecond && reset.zero_wait(false),
            "a retry keeps the first attempt's gap and never waits");
        reset.missed();
        require(reset.pending && reset.zero_wait(false), "nor at the next frame");
        reset.begin(3 * kSecond);
        require(reset.pending && reset.gap == 3 * kSecond && !reset.zero_wait(false),
            "a newer gap replaces it and waits again");
        reset.done();
        require(!reset.pending && !reset.retrying && reset.gap < 0, "done");
    }
    {
        // Light mission: 3X reads 20 ms of work a frame (the headroom rule's
        // 18.9 ms keeps it there), and two probes fail on missed slots - the
        // interval backs off to 80 s, as it had at the heavy mission's load.
        AdaptiveFrameGenController controller(config);
        controller.start(3, start);
        Nanoseconds now = start;
        auto light = drive_probes(controller, now, 70 * kSecond, 20 * kMillisecond, 19 * kMillisecond, 3);
        require(light.failed.size() == 2 && controller.probe_interval() == 80 * kSecond,
            "two failures: 80 s: " + std::to_string(controller.probe_interval()));
        require(controller.mode() == 3, "3X");
        // The mission load: 25 s without a frame, then the scene change.
        now += 25 * kSecond;
        const Nanoseconds changed = now;
        controller.scene_changed(now);
        require(controller.probe_interval() == 20 * kSecond, "the backoff is gone");
        require(controller.downshift_window() == AdaptiveConfig{}.downshift_window, "and the flap record");
        require(controller.next_probe_at() == changed + config.scene_settle + config.scene_probe_delay,
            "first probe a settle and a delay later");
        require(controller.mode() == 3, "the mode stays");
        // The first two seconds: frames of 46-215 ms and missed slots - none
        // of it judged or counted.
        while (now < changed + config.scene_settle - kPeriod) {
            now += 3 * kPeriod;
            controller.add_frame(now, 180 * kMillisecond, 46 * kMillisecond);
            controller.add_late(now);
            const auto decision = controller.evaluate(now, kPeriod);
            require(decision.target == 0, "nothing decided while the scene settles");
        }
        // The reloaded light mission holds 2X (the probe keeps it) at most
        // a few seconds past the settle, instead of 80 s later.
        auto after = drive_probes(controller, now, 20 * kSecond, 20 * kMillisecond, 19 * kMillisecond, 0);
        require(after.started.size() == 1, "one probe after the scene change");
        require(after.started[0] - changed <= config.scene_settle + config.scene_probe_delay + 4 * kPeriod,
            "within six seconds of the load: " + std::to_string(after.started[0] - changed));
        require(after.kept.size() == 1 && controller.mode() == 2, "kept: 2X at 45");
    }
    {
        // Without the scene change the same reload waits out the 80 s
        // backoff (what the flight did: no probe in the 31 s it lasted).
        AdaptiveFrameGenController controller(config);
        controller.start(3, start);
        Nanoseconds now = start;
        drive_probes(controller, now, 70 * kSecond, 20 * kMillisecond, 19 * kMillisecond, 3);
        now += 25 * kSecond;
        auto after = drive_probes(controller, now, 31 * kSecond, 20 * kMillisecond, 19 * kMillisecond, 0);
        require(after.started.empty(), "0008: no probe in the reloaded mission's 31 s");
    }
    {
        // A mission start in 2X: the load's first frames (p90 46-215 ms,
        // missed slots) sent 2X to 3X within half a second every time. Now
        // they are not counted, and a scene 2X holds stays in 2X.
        AdaptiveFrameGenController controller(config);
        controller.start(2, start);
        Nanoseconds now = start + 30 * kSecond;
        controller.scene_changed(now);
        const Nanoseconds changed = now;
        for (int i = 0; i < 20; ++i) {
            now += 2 * kPeriod;
            controller.add_frame(now, 46 * kMillisecond + i * kMillisecond, 30 * kMillisecond);
            controller.add_late(now);
            require(controller.evaluate(now, kPeriod).target == 0, "the transient decides nothing");
        }
        Nanoseconds first_switch = -1;
        while (now < changed + 15 * kSecond) {
            now += 2 * kPeriod;
            controller.add_frame(now, 15 * kMillisecond, 19 * kMillisecond);
            const auto decision = controller.evaluate(now, kPeriod);
            if (decision.target != 0 && first_switch < 0) {
                first_switch = now;
            }
        }
        require(first_switch < 0 && controller.mode() == 2, "2X holds after the transient");
        // And a scene that really is too heavy for 2X goes to 3X as soon as
        // the settle is over.
        controller.scene_changed(now);
        const Nanoseconds again = now;
        Nanoseconds upshift = -1;
        while (now < again + 5 * kSecond && upshift < 0) {
            now += 2 * kPeriod;
            controller.add_frame(now, 28 * kMillisecond, 26 * kMillisecond);
            const auto decision = controller.evaluate(now, kPeriod);
            if (decision.target == 3) {
                upshift = now;
                controller.switched(3, now, decision.reason);
            }
        }
        require(upshift >= again + config.scene_settle &&
                upshift < again + config.scene_settle + kSecond,
            "too heavy: 3X right after the settle: " + std::to_string(upshift - again));
    }
    {
        // In 3X with headroom (2X's 45 at 13 ms of work): 2X a full
        // downshift window after the settle - quickly, not after a dwell.
        AdaptiveFrameGenController controller(config);
        controller.start(3, start);
        Nanoseconds now = start + 3 * kSecond;
        controller.add_frame(now, 13 * kMillisecond, 13 * kMillisecond);
        controller.switched(3, now); // a switch just before the load
        controller.scene_changed(now);
        const Nanoseconds changed = now;
        Nanoseconds downshift = -1;
        while (now < changed + 10 * kSecond && downshift < 0) {
            now += 3 * kPeriod;
            controller.add_frame(now, 13 * kMillisecond, 13 * kMillisecond);
            const auto decision = controller.evaluate(now, kPeriod);
            if (decision.target == 2) {
                downshift = now;
                require(decision.reason == AdaptiveReason::headroom, "on the headroom rule");
            }
        }
        const Nanoseconds expected = changed + config.scene_settle + AdaptiveConfig{}.downshift_window;
        require(downshift >= expected && downshift < expected + 4 * kPeriod,
            "2X a settle and a window after the load: " + std::to_string(downshift - changed));
    }
    {
        // The display time correction keeps its value and measures again,
        // forgetting what the heavy mission's shapes taught.
        DisplayTimeCorrector corrector;
        corrector.correction = 4 * kPeriod;
        corrector.learned[4] = 4 * kPeriod;
        corrector.learned[2] = 5 * kPeriod;
        corrector.count = 12;
        corrector.pending_step = -1;
        restart_display_time_learning(corrector);
        require(corrector.correction == 4 * kPeriod, "the correction in force stays");
        require(corrector.count == 0 && corrector.pending_step == 0 &&
                corrector.skip == DisplayTimeCorrector::kSettleSamples, "measured again");
        for (const auto value : corrector.learned) {
            require(value < 0, "nothing learned is kept");
        }
    }
}

void triple_depth_tests() {
    {
        TripleDepth depth;
        depth.arm(true, 2);
        require(!depth.pending, "2X has its own deeper pipeline");
        depth.arm(false, 3);
        require(!depth.pending, "shallow 3X takes no shift");
        depth.arm(true, 3);
        require(depth.pending, "deep 3X arms");
        require(!depth.take(false, true, true), "only at a slot after a real frame");
        require(!depth.take(true, false, true), "not ahead of a frame's second synthetic");
        require(!depth.take(true, true, false), "not without a frame to re-present");
        require(depth.take(true, true, true) && depth.inserted == 1 && depth.slots == 1, "taken once");
        require(!depth.take(true, true, true) && depth.inserted == 1, "and only once");
        // On time: no more.
        for (std::uint32_t i = 0; i < 10 * TripleDepth::kWindow; ++i) {
            require(!depth.observe_leader(i % 15 == 0), "two late in thirty asks for nothing");
        }
        require(!depth.pending && depth.slots == 1, "one slot holds");
        // One hitch - three late at once, then on time - asks for nothing.
        for (std::uint32_t i = 0; i < 4 * TripleDepth::kWindow; ++i) {
            require(!depth.observe_leader(i >= 40 && i < 43), "one hitch asks for nothing");
        }
        // Three late in a window, two windows running: one more slot, then
        // no more past two.
        bool asked = false;
        std::uint32_t seen = 0;
        for (std::uint32_t i = 0; i < 2 * TripleDepth::kWindow && !asked; ++i, ++seen) {
            asked = depth.observe_leader(i % 10 == 0);
        }
        require(asked && depth.pending && seen == 2 * TripleDepth::kWindow,
            "three late in thirty, twice, asks for a second slot");
        require(!depth.observe_leader(true), "nothing counted while one is pending");
        require(!depth.exhausted(), "a pending slot is depth still to come");
        require(depth.take(true, true, true) && depth.slots == 2 && depth.inserted == 2, "second slot");
        // DCS VR Control (0009): a window with every first synthetic late
        // (the live heavy mission at two slots) asks for the next at once,
        // up to four.
        for (std::uint32_t slot = 3; slot <= TripleDepth::kMaxSlots; ++slot) {
            require(!depth.exhausted(), "slots left: not exhausted");
            seen = 0;
            asked = false;
            for (std::uint32_t i = 0; i < TripleDepth::kWindow && !asked; ++i, ++seen) {
                asked = depth.observe_leader(true);
            }
            require(asked && seen == TripleDepth::kWindow,
                "one window of late first synthetics asks for slot " + std::to_string(slot));
            require(depth.take(true, true, true) && depth.slots == slot, "slot taken");
        }
        require(TripleDepth::kMaxSlots == 4, "four slots: five periods for a first synthetic");
        require(depth.exhausted(), "every slot taken: exhausted");
        for (std::uint32_t i = 0; i < 3 * TripleDepth::kWindow; ++i) {
            require(!depth.observe_leader(true), "four is the most");
        }
        depth.arm(true, 3);
        require(depth.pending && depth.slots == 0 && !depth.exhausted(), "a new shape starts over");
        require(depth.take(true, true, true) && depth.inserted == 5 && depth.slots == 1, "re-armed by a new shape");
        depth.arm(true, 2);
        require(!depth.active && !depth.observe_leader(true), "inactive outside 3X");
        require(depth.exhausted(), "no depth to take outside 3X: the skip may judge");
        depth.arm(false, 3);
        require(depth.exhausted(), "nor in shallow 3X");
    }
    {
        // DCS VR Control (0009): nine late of thirty, then on time - a burst
        // under the fast threshold - asks for nothing on its own.
        TripleDepth depth;
        depth.arm(true, 3);
        require(depth.take(true, true, true), "first slot");
        bool asked = false;
        for (std::uint32_t i = 0; i < TripleDepth::kWindow; ++i) {
            asked = depth.observe_leader(i < TripleDepth::kGrowLateFast - 1) || asked;
        }
        for (std::uint32_t i = 0; i < 3 * TripleDepth::kWindow; ++i) {
            asked = depth.observe_leader(false) || asked;
        }
        require(!asked && depth.slots == 1, "a burst under the fast threshold is a hitch");
    }
    {
        // DCS VR Control (0009): off SteamVR a first synthetic is late for
        // the depth by its slack, past half a period. The live flight's
        // light mission at two slots: written ~2 ms after its hand-over,
        // shown (0-4 missed a second) - on time. At one slot 10-13 ms after,
        // 29 missed a second - late. Light2 / heavy at two slots: the frame
        // took 36-40 ms against 33.3, written 3-7 ms after - late from 5.6.
        require(!triple_depth_leader_late(4 * kMillisecond, kPeriod), "written before: on time");
        require(!triple_depth_leader_late(-2 * kMillisecond, kPeriod), "2 ms after: shown");
        require(!triple_depth_leader_late(-kPeriod / 2, kPeriod), "half a period: still on time");
        require(triple_depth_leader_late(-kPeriod / 2 - 1, kPeriod), "past half a period: late");
        require(triple_depth_leader_late(-7 * kMillisecond, kPeriod), "7 ms after: late");
        require(triple_depth_leader_late(-12 * kMillisecond, kPeriod), "12 ms after: late");
        require(triple_depth_leader_late(-kPeriod, kPeriod), "a slot with nothing queued: late");
        require(!triple_depth_leader_late(-21 * kMillisecond, 0), "no period: nothing judged");
        require(triple_depth_leader_late(4 * kMillisecond, kPeriod, true), "handed over late: late");
        // Fed a heavy mission's samples, the depth grows from two slots to
        // three within a window, and stays once they are on time.
        TripleDepth depth;
        depth.arm(true, 3);
        require(depth.take(true, true, true), "first slot");
        const auto feed = [&](Nanoseconds slack, std::uint32_t frames) {
            bool asked = false;
            for (std::uint32_t i = 0; i < frames; ++i) {
                asked = depth.observe_leader(triple_depth_leader_late(slack, kPeriod)) || asked;
                if (depth.pending) {
                    require(depth.take(true, true, true), "taken");
                }
            }
            return asked;
        };
        require(feed(-12 * kMillisecond, TripleDepth::kWindow) && depth.slots == 2, "one slot short: a second");
        require(feed(-7 * kMillisecond, TripleDepth::kWindow) && depth.slots == 3, "heavy: a third");
        require(!feed(4 * kMillisecond, 10 * TripleDepth::kWindow) && depth.slots == 3, "on time: holds");
    }
    {
        // The display time modes follow the slots: 3X's own shape without
        // one, then one mode per slot, up to four.
        require(display_time_mode(3, true, 0) == 2, "no slot: 3X's own");
        require(display_time_mode(3, true, 1) == 3 && display_time_mode(3, true, 2) == 4,
            "one and two slots as before");
        require(display_time_mode(3, true, 3) == 5 && display_time_mode(3, true, 4) == 6,
            "three and four");
        require(display_time_mode(3, true, 9) == DisplayTimeCorrector::kModes - 1, "capped");
        require(display_time_mode(3, false, 4) == 2, "shallow 3X has no depth");
    }
    {
        // The release delay keeps the depth's period in hand.
        require(triple_slack_for_tuner(14 * kMillisecond, kPeriod, true) == 14 * kMillisecond - kPeriod, "deep");
        require(triple_slack_for_tuner(14 * kMillisecond, kPeriod, false) == 14 * kMillisecond, "shallow");
        // A deep 3X with 13.1 ms of measured slack (a period plus 2 ms) sits
        // in the tuner's band: no raise, no back-off.
        TripleReleaseTuner tuner;
        TripleReleaseWindow window{};
        for (std::uint32_t i = 0; i < TripleReleaseTuner::kWindowFrames; ++i) {
            window = observe_triple_slack(tuner, kPeriod,
                triple_slack_for_tuner(kPeriod + 2 * kMillisecond + 100'000, kPeriod, true));
        }
        require(window.closed && tuner.delay <= kMillisecond, "a period kept: delay " + std::to_string(tuner.delay));
        // And one that falls under a period backs off at once.
        tuner.delay = 6 * kMillisecond;
        for (std::uint32_t i = 0; i < TripleReleaseTuner::kWindowFrames; ++i) {
            window = observe_triple_slack(tuner, kPeriod,
                triple_slack_for_tuner(kPeriod - 3 * kMillisecond, kPeriod, true));
        }
        require(window.closed && tuner.delay < 6 * kMillisecond, "under a period backs off: " +
            std::to_string(tuner.delay));
    }
}

void late_submission_tests() {
    {
        // The threshold is exclusive and configurable.
        require(!submission_late(0), "an immediate submission is on time");
        require(!submission_late(kLateSubmissionThreshold), "exactly the threshold is on time");
        require(submission_late(kLateSubmissionThreshold + 1), "past the threshold is late");
        require(!submission_late(3 * kMillisecond, 5 * kMillisecond), "a wider threshold holds");
        require(submission_late(6 * kMillisecond, 5 * kMillisecond), "and is still a threshold");
    }
    {
        // The live flight's shape: real and second synthetics on time, the
        // first synthetic late most of the time; counted per kind.
        SubmissionTally tally;
        for (int frame = 0; frame < 30; ++frame) {
            tally.add(SubmissionKind::real, 600'000);
            tally.add(SubmissionKind::gen1, frame % 3 == 0 ? 900'000 : 8'500'000);
            tally.add(SubmissionKind::gen2, 700'000);
        }
        tally.add(SubmissionKind::repeat, 300'000);
        require(tally.frames[0] == 30 && tally.frames[1] == 30 && tally.frames[2] == 30 &&
                tally.frames[3] == 1, "frames are counted by kind");
        require(tally.late[0] == 0 && tally.late[1] == 20 && tally.late[2] == 0 &&
                tally.late[3] == 0, "late are counted by kind: " + std::to_string(tally.late[1]));
        require(tally.worst_gen1 == 8'500'000 && tally.worst == 8'500'000, "worst is kept");
        tally.reset();
        require(tally.frames[1] == 0 && tally.worst == 0, "a reset starts over");
    }
    {
        // Slack: written early but handed over late is late by the excess.
        require(lead_slack_with_lateness(4 * kMillisecond, 1 * kMillisecond) == 4 * kMillisecond,
            "on time, the written slack stands");
        require(lead_slack_with_lateness(4 * kMillisecond, 7 * kMillisecond) == -5 * kMillisecond,
            "handed over 5 ms past the threshold is 5 ms short");
        require(lead_slack_with_lateness(-9 * kMillisecond, 7 * kMillisecond) == -9 * kMillisecond,
            "written later still keeps the larger shortfall");
    }
    {
        // Fed to the slack tuner, late hand-overs back a delay off even when
        // the first synthetic was written in time.
        TripleReleaseTuner tuner;
        tuner.delay = 8 * kMillisecond;
        tuner.ceiling = 2 * kPeriod;
        TripleReleaseWindow window{};
        for (std::uint32_t i = 0; i < TripleReleaseTuner::kWindowFrames; ++i) {
            const Nanoseconds lateness = i % 2 == 0 ? 6 * kMillisecond : 500'000;
            window = observe_triple_slack(
                tuner, kPeriod, lead_slack_with_lateness(5 * kMillisecond, lateness));
        }
        require(window.closed && window.late == 15, "half the window late");
        require(tuner.delay < 8 * kMillisecond, "the delay backed off: " + std::to_string(tuner.delay));
    }
    {
        // Adaptive: late first synthetics are counted and shown, never acted on.
        AdaptiveFrameGenController controller;
        const Nanoseconds start = 100 * kSecond;
        controller.start(3, start);
        Nanoseconds now = start + 2 * kSecond;
        for (int i = 0; i < 60; ++i) {
            now += 3 * kPeriod;
            controller.add_frame(now, 10 * kMillisecond, 12 * kMillisecond);
            controller.add_late_leaders(now, 1);
        }
        const auto stats = controller.stats(now, kSecond);
        require(stats.late_leaders >= 29 && stats.late_leaders <= 31,
            "late first synthetics over a second: " + std::to_string(stats.late_leaders));
        require(stats.late == 0, "they are not missed-slot episodes");
        controller.add_late_leaders(now, 0);
        require(controller.stats(now, kSecond).late_leaders == stats.late_leaders,
            "a zero count adds nothing");
    }
}

void late_skip_tests() {
    const Nanoseconds start = 1000 * kSecond;
    // One application frame every three periods.
    const Nanoseconds frame = 3 * kPeriod;
    {
        // Steady, a few late first synthetics a second: never engages.
        LateFrameSkipController skip;
        Nanoseconds now = start;
        for (int i = 0; i < 30 * 60; ++i) {
            now += frame;
            const auto step = skip.observe_leader(now, i % 10 == 0); // 3 a window
            require(step.transition == LateSkipTransition::none, "3 of 30 late does not engage");
        }
        require(!skip.active(), "stays off");
    }
    {
        // The live flight: two in three late. Engages on the first window.
        LateFrameSkipController skip;
        Nanoseconds now = start;
        LateSkipStep step{};
        int frames = 0;
        while (!skip.active() && frames < 200) {
            now += frame;
            step = skip.observe_leader(now, frames % 3 != 0);
            ++frames;
        }
        require(skip.active() && frames == 30, "engages on the first window: " + std::to_string(frames));
        require(step.transition == LateSkipTransition::entered && step.window_late == 20,
            "and says why");
        // While on, a frame that was prepared before it engaged is not judged.
        require(skip.observe_leader(now, true).transition == LateSkipTransition::none,
            "first synthetics while on are ignored");
        // Ready every time: leaves at the first good window past the dwell.
        const Nanoseconds entered = now;
        int ready_frames = 0;
        while (skip.active() && ready_frames < 2000) {
            now += frame;
            step = skip.observe_skipped(now, true);
            ++ready_frames;
        }
        require(!skip.active() && step.transition == LateSkipTransition::left, "leaves once there is room");
        require(now - entered >= LateSkipConfig{}.min_dwell, "not before the dwell");
        require(ready_frames >= 30, "a good window at least: " + std::to_string(ready_frames));
        require(ready_frames <= 120, "and soon after the dwell: " + std::to_string(ready_frames));
    }
    {
        // Hysteresis: a window with too few ready resets the run of good ones.
        LateSkipConfig config;
        config.min_dwell = 0;
        LateFrameSkipController skip(config);
        Nanoseconds now = start;
        for (int i = 0; i < 30; ++i) {
            now += frame;
            skip.observe_leader(now, true);
        }
        require(skip.active(), "engaged");
        auto window = [&](std::uint32_t ready) {
            LateSkipStep last{};
            for (std::uint32_t i = 0; i < 30; ++i) {
                now += frame;
                last = skip.observe_skipped(now, i < ready);
            }
            return last;
        };
        // DCS VR Control (0009): one window with 24 of 30 that would have
        // been ready is enough (0006: two windows of 28).
        require(window(20).transition == LateSkipTransition::none && skip.active(), "20 of 30 holds it");
        require(window(23).transition == LateSkipTransition::none && skip.active(), "23 of 30 holds it");
        require(window(24).transition == LateSkipTransition::left && !skip.active(), "24 of 30: leaves");
    }
    {
        // DCS VR Control (0009): the live heavy mission - the skip on, three
        // to eleven of thirty skipped slots that would have been ready, for a
        // minute - stays on (it cannot help); once the deeper pipeline makes
        // them ready (26-30 of 30), it lets go within a window of the dwell.
        LateFrameSkipController skip;
        Nanoseconds now = start;
        for (int i = 0; i < 30; ++i) {
            now += frame;
            skip.observe_leader(now, true);
        }
        require(skip.active(), "engaged");
        const std::uint32_t heavy_ready[] = {0, 0, 1, 11, 0, 3, 2, 0, 3, 0};
        for (const std::uint32_t ready : heavy_ready) {
            for (std::uint32_t i = 0; i < 30; ++i) {
                now += frame;
                skip.observe_skipped(now, i < ready);
            }
        }
        require(skip.active(), "never ready: stays on");
        int frames = 0;
        while (skip.active() && frames < 300) {
            now += frame;
            skip.observe_skipped(now, frames % 15 != 0); // 28 of 30
            ++frames;
        }
        require(!skip.active() && frames == 30, "ready again: off after one window, " +
            std::to_string(frames));
    }
    {
        // Flapping: back within the flap window doubles the dwell, up to the
        // maximum; a long stretch off resets it.
        LateFrameSkipController skip;
        Nanoseconds now = start;
        auto engage = [&] {
            for (int i = 0; i < 30; ++i) {
                now += frame;
                skip.observe_leader(now, true);
            }
        };
        auto leave = [&] {
            int guard = 0;
            while (skip.active() && guard++ < 100000) {
                now += frame;
                skip.observe_skipped(now, true);
            }
        };
        engage();
        require(skip.active() && skip.dwell() == 3 * kSecond, "first dwell is the minimum");
        leave();
        engage();
        require(skip.active() && skip.dwell() == 6 * kSecond, "a flap doubles it");
        leave();
        engage();
        leave();
        engage();
        require(skip.dwell() == 24 * kSecond, "up to the maximum: " + std::to_string(skip.dwell()));
        leave();
        engage();
        require(skip.dwell() == 24 * kSecond, "and no further");
        leave();
        // Off for longer than the flap window: back to the minimum.
        for (int i = 0; i < 30 * 20; ++i) {
            now += frame;
            skip.observe_leader(now, false);
        }
        engage();
        require(skip.dwell() == 3 * kSecond, "a long stretch off resets the dwell");
        skip.reset();
        require(!skip.active() && skip.dwell() == 3 * kSecond, "reset is off");
    }
}

void gpu_split_tests() {
    {
        // The live flight's NVIDIA record: pack 0.6 ms, 2.9 ms waiting on the
        // engine per eye (one figure for both since 0235), composition 0.9 ms -
        // 7.4 ms of span, 1.5 of shader.
        const auto split = split_synthesis_gpu_time(600, 5850, 900, 7400);
        require(split.shader == 1'500'000, "shader is pack plus composition: " + std::to_string(split.shader));
        require(split.optical_flow_wait == 5'850'000, "the engine waits apart");
    }
    {
        // FidelityFX: no stage marks, the span is shader work.
        const auto split = split_synthesis_gpu_time(0, 0, 0, 4200);
        require(split.shader == 4'200'000 && split.optical_flow_wait == 0, "span is shader");
    }
    {
        // DCS Control (0275): FidelityFX with its stages: the span is shader
        // work still, but 1X runs the pack and the flow too.
        const auto split = split_synthesis_gpu_time(300, 1900, 2000, 4300, true);
        require(split.shader == 4'300'000 && split.optical_flow_wait == 0, "FidelityFX: span is shader");
        require(split.freed_at_one == 2'100'000, "FidelityFX: 1X keeps the pack and the flow");
        require(split_synthesis_gpu_time(300, 1900, 2000, 2000, true).freed_at_one == 0, "never negative");
        const auto nvidia = split_synthesis_gpu_time(600, 5850, 900, 7400);
        require(nvidia.freed_at_one == nvidia.shader, "NVIDIA: 1X frees all of it");
    }
    {
        // A single eye.
        const auto split = split_synthesis_gpu_time(400, 2500, 500, 3500);
        require(split.shader == 900'000 && split.optical_flow_wait == 2'500'000, "one eye");
    }
}

// ---------------------------------------------------------------------------
// DCS Control (0029): the deeper pipeline gives slots back.

// One window of first synthetics, each with `slack` (the one at `late_at`
// a missed slot); a slot asked for is taken at once, a give-back applied
// when `drop_safe`.
struct DepthFeed {
    TripleDepth& depth;
    bool drop_safe{true};
    std::uint32_t given{};
    std::uint32_t taken{};

    void window(Nanoseconds slack, std::uint32_t late_at = TripleDepth::kWindow) {
        for (std::uint32_t i = 0; i < TripleDepth::kWindow; ++i) {
            const Nanoseconds sample = i == late_at ? -kPeriod : slack;
            depth.observe_leader(
                triple_depth_leader_late(sample, kPeriod),
                triple_depth_leader_spare(sample, kPeriod));
            if (depth.pending && depth.take(true, true, true)) {
                ++taken;
            }
            if (depth.shrink_pending && depth.give_back(drop_safe)) {
                ++given;
            }
        }
    }
};

// DCS Control (0257): triple_hold_owed.
void triple_hold_owed_tests() {
    using xrfg::latency::triple_hold_owed;
    require(triple_hold_owed(true, 2, 0) == 0, "owed: nothing late, nothing owed");
    require(triple_hold_owed(true, 2, 1) == 1 && triple_hold_owed(true, 2, 2) == 2,
        "owed: the slots it came late by");
    require(triple_hold_owed(true, 2, 9) == 2, "owed: never more than the depth holds");
    require(triple_hold_owed(true, 0, 3) == 0, "owed: nothing without a slot taken");
    using xrfg::latency::triple_owed_anchor;
    require(triple_owed_anchor(1'000'000, 0, 11'111) == 1'000'000 &&
            triple_owed_anchor(1'000'000, 2, 11'111) == 977'778 &&
            triple_owed_anchor(5, 2, 11'111) == 5 && triple_owed_anchor(9, 1, 0) == 9,
        "owed: the told time is counted from the slot the release belongs to");
    require(triple_hold_owed(false, 4, 3) == 0, "owed: nothing outside fixed 3X's deeper pipeline");
}

// DCS Control (0257): fixed 3X at 90 Hz on logged frames: a rig run of
// 2026-12-09 (96 frames in a row, tenths of a millisecond: the application's
// own time from its release to its hand-over, and from there to the written
// output). The presenter's slots, its queue, the hold's count and the depth
// (TripleDepth itself) are modelled; the frames repeat for five minutes. In
// `wake_every` frames one hold wakes after the presenter has counted once
// more (4 ms on: the logged ones had two counts within 1 ms, the presenter
// catching up). Returns the late first synthetics of each half minute.
struct TripleHoldRun {
    std::vector<int> late;
    std::uint32_t slots{};
};
TripleHoldRun triple_hold_run(bool keep, int wake_every, int heavy_frames = 0) {
    static constexpr int kLogged[][2] = {
        {226, 96}, {222, 120}, {228, 95}, {237, 106}, {238, 98}, {229, 99}, {227, 94}, {229, 102},
        {221, 102}, {219, 99}, {227, 103}, {211, 111}, {230, 90}, {228, 104}, {235, 104}, {223, 126},
        {227, 103}, {233, 98}, {223, 104}, {230, 106}, {238, 98}, {243, 106}, {247, 108}, {263, 91},
        {254, 99}, {237, 111}, {231, 99}, {230, 107}, {235, 101}, {231, 101}, {225, 100}, {230, 121},
        {219, 113}, {226, 109}, {218, 123}, {228, 103}, {227, 105}, {221, 118}, {235, 99}, {225, 100},
        {225, 107}, {227, 99}, {221, 99}, {228, 101}, {222, 97}, {228, 114}, {227, 107}, {225, 100},
        {224, 109}, {226, 108}, {220, 99}, {228, 93}, {230, 98}, {231, 93}, {221, 100}, {229, 118},
        {226, 91}, {226, 100}, {231, 95}, {246, 112}, {233, 98}, {260, 96}, {224, 101}, {233, 115},
        {233, 112}, {222, 104}, {235, 105}, {247, 100}, {239, 105}, {221, 111}, {228, 98}, {231, 100},
        {236, 81}, {247, 107}, {219, 99}, {224, 101}, {221, 110}, {223, 102}, {236, 86}, {244, 106},
        {231, 95}, {224, 103}, {226, 103}, {223, 102}, {225, 94}, {224, 111}, {226, 103}, {219, 105},
        {241, 103}, {232, 96}, {225, 95}, {223, 111}, {237, 102}, {238, 88}, {229, 101}, {242, 106}};
    constexpr int kFrames = 9000;
    constexpr double kPeriod = 1000.0 / 90.0;
    struct Queued { int kind; double written; }; // 1, 2: a synthetic; 0: real
    TripleHoldRun run;
    TripleDepth depth;
    depth.arm(true, 3);
    std::deque<Queued> queue;
    const auto own = [&](int frame) {
        return frame < heavy_frames ? 38.0 : kLogged[frame % std::size(kLogged)][0] / 10.0;
    };
    const auto tail = [&](int frame) {
        return frame < heavy_frames ? 15.0 : kLogged[frame % std::size(kLogged)][1] / 10.0;
    };
    std::uint64_t serial = 0;
    std::uint64_t served = 0;
    int frame = 0;
    double arrives = own(0); // the hand-over of `frame`
    bool handed = false;
    bool previous_real = true;
    const auto hand_over = [&] {
        const double written = arrives + tail(frame);
        queue.push_back({1, written});
        queue.push_back({2, written});
        queue.push_back({0, written});
        handed = true;
    };
    const auto release = [&](double now, bool waited) {
        std::uint64_t reached = serial;
        if (waited && wake_every != 0 && frame % wake_every == wake_every - 1) {
            ++reached;
            now += 4.0;
        }
        const std::uint64_t surplus = reached > served + 3 ? reached - served - 3 : 0;
        served = reached -
            (keep ? xrfg::latency::triple_hold_owed(depth.active, depth.slots, surplus) : 0);
        handed = false;
        if (++frame < kFrames) {
            arrives = now + own(frame);
        }
    };
    for (double tick = 0.0; frame < kFrames; tick += kPeriod) {
        ++serial;
        while (frame < kFrames && !handed && arrives <= tick) {
            hand_over();
            if (serial - 1 < served + 3) {
                break;
            }
            --serial;
            release(arrives, false);
            ++serial;
        }
        if (handed && serial >= served + 3) {
            release(tick, true);
        }
        if (depth.take(previous_real, queue.empty() || queue.front().kind == 1, true)) {
            continue;
        }
        double submitted = tick;
        if (queue.empty()) {
            if (handed) {
                release(tick, false); // starved: the hold ends
            }
            if (frame >= kFrames) {
                break;
            }
            submitted = std::max(tick, arrives);
            hand_over();
            if (serial >= served + 3) {
                release(submitted, false);
            }
        }
        Queued front = queue.front();
        queue.pop_front();
        if (front.kind == 1) {
            if (depth.give_back(front.written <= submitted)) {
                front = queue.front();
                queue.pop_front();
            } else {
                const bool late = submitted - tick > 2.0;
                const bool unwritten = front.written > submitted + kPeriod / 2;
                const std::size_t bin = static_cast<std::size_t>(submitted / 30'000.0);
                if (run.late.size() <= bin) {
                    run.late.resize(bin + 1);
                }
                run.late[bin] += late ? 1 : 0;
                static_cast<void>(depth.observe_leader(late || unwritten,
                    submitted - front.written > kPeriod / 2));
            }
        }
        previous_real = front.kind == 0;
        if (previous_real && queue.empty() && handed) {
            release(submitted, false);
        }
        while (tick + kPeriod <= submitted) {
            tick += kPeriod;
        }
    }
    run.slots = depth.slots;
    return run;
}

void triple_hold_model_tests() {
    // No hold wakes late: the same with and without.
    const auto off = triple_hold_run(false, 0);
    const auto on = triple_hold_run(true, 0);
    require(off.late == on.late && off.slots == on.slots, "3X hold: the same with every wake in time");
    require(off.late.size() >= 10, "3X hold: five minutes");
    for (std::size_t bin = 1; bin < off.late.size(); ++bin) {
        require(off.late[bin] <= 5, "3X hold: and at most five late in half a minute");
    }
    // One in 780 (every 26 s, as logged): without the key the depth goes
    // slot by slot until every first synthetic is late, with four slots
    // counted; with it at most five in half a minute are.
    for (const int heavy : {0, 300}) {
        const auto lost = triple_hold_run(false, 780, heavy);
        const auto kept = triple_hold_run(true, 780, heavy);
        require(lost.slots == TripleDepth::kMaxSlots, "3X hold: every slot counted as taken");
        for (std::size_t bin = 5; bin < 9; ++bin) {
            require(lost.late[bin] > 600, "3X hold: without the key the depth is gone for good");
        }
        for (std::size_t bin = 1; bin < 9; ++bin) {
            require(kept.late[bin] <= 5, "3X hold: with it at most five are late in half a minute");
        }
        require(kept.slots <= 2, "3X hold: and no more depth than the frames need");
    }
}

void triple_depth_shrink_tests() {
    {
        require(triple_depth_leader_spare(kPeriod / 2 + 1, kPeriod), "past half a period: spare");
        require(!triple_depth_leader_spare(kPeriod / 2, kPeriod), "half a period: not spare");
        require(!triple_depth_leader_spare(2 * kMillisecond, kPeriod), "2 ms: not spare");
        require(!triple_depth_leader_spare(-kPeriod, kPeriod), "late: not spare");
        require(!triple_depth_leader_spare(kPeriod, kPeriod, true), "handed over late: not spare");
        require(!triple_depth_leader_spare(kPeriod, 0), "no period: nothing judged");
        require(TripleDepth::kBaseSlots == 1, "the arm's slot is the base");
    }
    {
        // Grow from one slot to three on a heavy stretch, then the frames
        // come back on time with room: nothing is given back within the dwell
        // after the last grow, then one slot once it has passed with
        // kShrinkWindows clean windows, the next after as many again, and
        // never below the base.
        TripleDepth depth;
        depth.arm(true, 3);
        require(depth.take(true, true, true) && depth.slots == 1, "the base slot");
        DepthFeed feed{depth};
        feed.window(-12 * kMillisecond);
        feed.window(-12 * kMillisecond);
        require(depth.slots == 3 && feed.taken == 2, "heavy: three slots");
        require(depth.dwell == TripleDepth::kDwellWindows, "a grow starts the dwell");
        const Nanoseconds roomy = 8 * kMillisecond; // more than half a period
        for (std::uint32_t w = 1; w < TripleDepth::kDwellWindows; ++w) {
            feed.window(roomy);
            require(feed.given == 0 && !depth.shrink_pending,
                "within the dwell nothing is given back (window " + std::to_string(w) + ")");
        }
        feed.window(roomy);
        require(feed.given == 1 && depth.slots == 2 && depth.given_back == 1,
            "past the dwell, after three clean windows: one slot back");
        for (std::uint32_t w = 1; w < TripleDepth::kShrinkWindows; ++w) {
            feed.window(roomy);
        }
        require(feed.given == 1 && depth.slots == 2, "not before kShrinkWindows more");
        feed.window(roomy);
        require(feed.given == 2 && depth.slots == 1, "then the next");
        for (std::uint32_t w = 0; w < 20; ++w) {
            feed.window(roomy);
        }
        require(feed.given == 2 && depth.slots == 1 && !depth.shrink_pending,
            "never below the base slot");
        require(depth.inserted == 3, "grows counted");
    }
    {
        // Any late first synthetic in a window - or one without room -
        // keeps every slot: one late every other window never gives back.
        TripleDepth depth;
        depth.arm(true, 3);
        require(depth.take(true, true, true), "first slot");
        DepthFeed feed{depth};
        feed.window(-12 * kMillisecond);
        feed.window(-12 * kMillisecond);
        require(depth.slots == 3, "three slots");
        for (std::uint32_t w = 0; w < 4 * TripleDepth::kDwellWindows; ++w) {
            feed.window(8 * kMillisecond, w % 2 == 0 ? 7U : TripleDepth::kWindow);
        }
        require(feed.given == 0 && depth.slots == 3, "a late window resets the count");
        for (std::uint32_t w = 0; w < 4 * TripleDepth::kDwellWindows; ++w) {
            // On time but under half a period of room: a period less would
            // make it late.
            feed.window(3 * kMillisecond);
        }
        require(feed.given == 0 && depth.slots == 3, "no room: nothing given back");
        // A give-back pending is not applied while the presenter cannot drop
        // safely, and a late first synthetic cancels it.
        feed.drop_safe = false;
        for (std::uint32_t w = 0; w < TripleDepth::kShrinkWindows; ++w) {
            feed.window(8 * kMillisecond);
        }
        require(depth.shrink_pending && depth.slots == 3, "pending until a safe slot");
        require(!depth.give_back(false), "not dropped without a written pair");
        depth.observe_leader(true, false);
        require(!depth.shrink_pending, "a late first synthetic cancels it");
        depth.arm(true, 3);
        require(!depth.shrink_pending && depth.dwell == 0 && depth.slots == 0, "arm starts over");
    }
    {
        // The dwell: a slot taken soon after one was given back doubles it,
        // up to the maximum; a long calm stretch brings it back.
        TripleDepth depth;
        depth.arm(true, 3);
        require(depth.take(true, true, true), "first slot");
        DepthFeed feed{depth};
        feed.window(-kPeriod);
        require(depth.slots == 2 && depth.dwell == TripleDepth::kDwellWindows, "base dwell");
        for (std::uint32_t w = 0; w < TripleDepth::kDwellWindows; ++w) {
            feed.window(8 * kMillisecond);
        }
        require(feed.given == 1 && depth.slots == 1, "given back");
        feed.window(-kPeriod);
        require(depth.slots == 2 && depth.dwell == 2 * TripleDepth::kDwellWindows,
            "a grow right after a give-back doubles the dwell");
        std::uint32_t windows = 0;
        while (feed.given == 1 && windows < 200) {
            feed.window(8 * kMillisecond);
            ++windows;
        }
        require(windows == 2 * TripleDepth::kDwellWindows,
            "the doubled dwell is held: " + std::to_string(windows));
        for (int flap = 0; flap < 6; ++flap) {
            feed.window(-kPeriod);
            int guard = 0;
            while (depth.slots > 1 && guard++ < 1000) {
                feed.window(8 * kMillisecond);
            }
        }
        require(depth.dwell_length == TripleDepth::kMaxDwellWindows, "up to the maximum");
        for (std::uint32_t w = 0; w < TripleDepth::kFlapWindows; ++w) {
            feed.window(8 * kMillisecond);
        }
        feed.window(-kPeriod);
        require(depth.dwell == TripleDepth::kDwellWindows, "a calm stretch resets it");
    }
    {
        // SteamVR's yes/no lateness carries no room: nothing is given back.
        TripleDepth depth;
        depth.arm(true, 3);
        require(depth.take(true, true, true), "first slot");
        for (std::uint32_t i = 0; i < 2 * TripleDepth::kWindow; ++i) {
            depth.observe_leader(true);
            if (depth.pending) {
                require(depth.take(true, true, true), "taken");
            }
        }
        for (std::uint32_t i = 0; i < 40 * TripleDepth::kWindow; ++i) {
            depth.observe_leader(false);
        }
        require(!depth.shrink_pending && depth.slots == 3, "no room measured, nothing given");
    }
}

// ---------------------------------------------------------------------------
// DCS Control (0029): bounded waits on the presenter, failing open.

// A fake runtime whose frame comes only after `stall` (or when released):
// the presenter it would wake is stuck until then, and the application's
// wait has to give up within its bound.
struct StalledRuntime {
    std::mutex mutex;
    std::condition_variable condition;
    bool frame_done{};
    std::atomic<bool> release{false};
    std::thread thread;
    explicit StalledRuntime(std::chrono::milliseconds stall)
        : thread([this, stall] {
              const auto until = std::chrono::steady_clock::now() + stall;
              while (!release.load() && std::chrono::steady_clock::now() < until) {
                  std::this_thread::sleep_for(std::chrono::milliseconds(1));
              }
              {
                  std::scoped_lock lock(mutex);
                  frame_done = true;
              }
              condition.notify_all();
          }) {}
    StalledRuntime(const StalledRuntime&) = delete;
    StalledRuntime& operator=(const StalledRuntime&) = delete;
    ~StalledRuntime() {
        release = true;
        thread.join();
    }
};

Nanoseconds steady_now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

void generation_stall_tests() {
    {
        GenerationStall stall;
        require(stall.wait_bound() == GenerationStall::kWaitBound, "500 ms while armed");
        stall.rearm(10 * kSecond);
        require(stall.timed_out(11 * kSecond) == StallVerdict::keep_waiting,
            "within the quiet period after a re-arm: keep waiting");
        require(!stall.stalled, "not tripped in the quiet");
        require(stall.timed_out(12 * kSecond) == StallVerdict::tripped && stall.trips == 1,
            "past the quiet: tripped, once");
        require(stall.timed_out(13 * kSecond) == StallVerdict::stalled && stall.trips == 1,
            "then failing open, not logged again");
        require(stall.wait_bound() == GenerationStall::kStalledWaitBound,
            "a shorter bound once stalled");
        stall.rearm(20 * kSecond);
        require(!stall.stalled && stall.wait_bound() == GenerationStall::kWaitBound, "re-armed");
        require(stall.timed_out(21 * kSecond) == StallVerdict::keep_waiting, "a new quiet period");
        require(stall.timed_out(23 * kSecond) == StallVerdict::tripped && stall.trips == 2,
            "trips again");
        require(GenerationStall::kQuiet == AdaptiveConfig{}.scene_settle,
            "the quiet is the scene settle");
    }
    {
        // DCS Control (0040): re-armed in flight, after kHealthyFrames frames
        // passed through with every wait well within the bound and
        // rearm_delay() after the trip, which doubles with each trip.
        GenerationStall stall;
        const Nanoseconds healthy = 12 * kMillisecond;
        require(!stall.passed_through(kSecond, healthy, true), "armed: nothing to re-arm");
        require(stall.timed_out(10 * kSecond) == StallVerdict::tripped && stall.trips == 1, "tripped");
        require(stall.rearm_delay() == 2 * kSecond, "the first trip holds 2 s");
        Nanoseconds now = 10 * kSecond;
        bool rearm = false;
        std::uint32_t frames = 0;
        // Healthy frames at 90/s: enough of them before 2 s, but not the delay.
        while (!rearm && now < 20 * kSecond) {
            now += 11 * kMillisecond;
            ++frames;
            rearm = stall.passed_through(now, healthy, true);
            require(!rearm || now - 10 * kSecond >= 2 * kSecond, "not before the delay");
        }
        require(rearm && now - 10 * kSecond < 2 * kSecond + 20 * kMillisecond,
            "re-armed once the delay passed: " + std::to_string(frames) + " frames");
        stall.rearm(now);
        require(!stall.stalled, "re-armed");
        // The second trip: 4 s, and a slow frame or a wait that ran out starts
        // the count over.
        now += 5 * kSecond; // past the quiet period
        require(stall.timed_out(now) == StallVerdict::tripped && stall.trips == 2, "tripped again");
        require(stall.rearm_delay() == 4 * kSecond, "doubled");
        const Nanoseconds tripped = now;
        now += 5 * kSecond;
        for (std::uint32_t i = 0; i + 1 < GenerationStall::kHealthyFrames; ++i) {
            now += 11 * kMillisecond;
            require(!stall.passed_through(now, healthy, true), "counting");
        }
        require(!stall.passed_through(now + kMillisecond, GenerationStall::kHealthyWait + 1, true),
            "a slow frame starts over");
        for (std::uint32_t i = 0; i + 1 < GenerationStall::kHealthyFrames; ++i) {
            now += 11 * kMillisecond;
            require(!stall.passed_through(now, healthy, true), "counting again");
        }
        require(stall.timed_out(now) == StallVerdict::stalled, "a wait runs out again");
        require(!stall.passed_through(now, healthy, true), "and the count starts over");
        require(!stall.passed_through(now, healthy, false), "a frame whose wait ran out does not count");
        std::uint32_t needed = 0;
        do {
            now += 11 * kMillisecond;
            ++needed;
        } while (!stall.passed_through(now, healthy, true));
        require(needed == GenerationStall::kHealthyFrames && now - tripped >= 4 * kSecond,
            "re-armed after a full run of healthy frames");
        // The delay doubles to at most 64 s.
        for (int trip = 0; trip < 10; ++trip) {
            stall.rearm(now);
            now += 5 * kSecond;
            require(stall.timed_out(now) == StallVerdict::tripped, "trips");
        }
        // DCS Control (0042): at most 16 s (0040: 64 s).
        require(stall.rearm_delay() == 16 * kSecond, "at most 16 s");
        // DCS Control (0042): and decays, halved for every 60 s armed
        // without a trip, before the next trip doubles it.
        const auto trip_after = [&](Nanoseconds clean) {
            stall.rearm(now);
            now += clean;
            require(stall.timed_out(now) == StallVerdict::tripped, "decay: trips");
            return stall.rearm_delay();
        };
        require(trip_after(30 * kSecond) == 16 * kSecond, "decay: under 60 s keeps the cap");
        require(trip_after(120 * kSecond + kSecond) == 8 * kSecond,
            "decay: 2 minutes clean halves it twice, the trip doubles it once");
        require(trip_after(60 * kSecond) == 8 * kSecond, "decay: 60 s clean, one halving and a doubling");
        require(trip_after(10 * 60 * kSecond) == 2 * kSecond, "decay: a long clean stretch is back to the base");
        require(trip_after(5 * kSecond) == 4 * kSecond, "decay: and doubles again from there");
        require(stall.trips == 17, "decay: every trip still counted");
    }
    {
        // Stalled for good: the wait gives up after its bound and trips once.
        StalledRuntime runtime(std::chrono::seconds(30));
        GenerationStall stall; // never re-armed: no quiet period
        bool tripped = false;
        const auto on_timeout = [&] {
            const auto verdict = stall.timed_out(steady_now_ns());
            tripped = tripped || verdict == StallVerdict::tripped;
            return verdict == StallVerdict::keep_waiting;
        };
        const auto started = std::chrono::steady_clock::now();
        std::unique_lock lock(runtime.mutex);
        const bool done = wait_bounded(
            runtime.condition, lock, [&] { return runtime.frame_done; },
            [] { return 40 * kMillisecond; }, on_timeout);
        const auto waited = std::chrono::steady_clock::now() - started;
        require(!done && tripped && stall.stalled, "a stalled runtime trips the latch");
        require(waited < std::chrono::seconds(2), "and the wait is bounded");
        // Stalled again, already tripped: gives up again, silently.
        tripped = false;
        const bool again = wait_bounded(
            runtime.condition, lock, [&] { return runtime.frame_done; },
            [] { return 20 * kMillisecond; }, on_timeout);
        require(!again && !tripped && stall.trips == 1,
            "fails open again without a second trip");
    }
    {
        // A stall shorter than the quiet period (a mission's first frames):
        // the wait keeps waiting through it and nothing trips.
        StalledRuntime runtime(std::chrono::milliseconds(150));
        GenerationStall stall;
        stall.rearm(steady_now_ns());
        bool tripped = false;
        std::unique_lock lock(runtime.mutex);
        const bool done = wait_bounded(
            runtime.condition, lock, [&] { return runtime.frame_done; },
            [] { return 30 * kMillisecond; },
            [&] {
                const auto verdict = stall.timed_out(steady_now_ns());
                tripped = tripped || verdict == StallVerdict::tripped;
                return verdict == StallVerdict::keep_waiting;
            });
        require(done && !tripped && !stall.stalled, "the quiet period rides out a load");
    }
    {
        // A healthy runtime: the predicate holds within the bound.
        StalledRuntime runtime(std::chrono::milliseconds(5));
        bool timed_out = false;
        std::unique_lock lock(runtime.mutex);
        const bool done = wait_bounded(
            runtime.condition, lock, [&] { return runtime.frame_done; },
            [] { return 2 * kSecond; },
            [&] {
                timed_out = true;
                return false;
            });
        require(done && !timed_out, "a healthy wait never times out");
    }
}

// ---------------------------------------------------------------------------
// DCS Control (0029): interpolation positions from measured release times.

void measured_interpolation_tests() {
    const Nanoseconds start = 50 * kSecond;
    const auto at = [&](double periods) {
        return start + static_cast<Nanoseconds>(periods * static_cast<double>(kPeriod));
    };
    const auto near = [](std::optional<float> value, double expected) {
        return value.has_value() && *value > expected - 0.002 && *value < expected + 0.002;
    };
    // The regular cadence, and jitter within a quarter period: the fixed
    // answer stands.
    require(!measured_interpolation_fraction(at(0), at(3), kPeriod, 3, 0), "3X on cadence");
    require(!measured_interpolation_fraction(at(0), at(3.2), kPeriod, 3, 1), "3X jitter");
    require(!measured_interpolation_fraction(at(0), at(1.8), kPeriod, 2, 0), "2X jitter");
    // A late frame: four periods between releases in 3X. The first synthetic
    // goes out two periods before its real frame: half way; the second three
    // quarters.
    require(near(measured_interpolation_fraction(at(0), at(4), kPeriod, 3, 0), 0.5),
        "late: first at 1/2");
    require(near(measured_interpolation_fraction(at(0), at(4), kPeriod, 3, 1), 0.75),
        "late: second at 3/4");
    // The frame after it, early: 2.5 periods.
    require(near(measured_interpolation_fraction(at(4), at(6.5), kPeriod, 3, 0), 0.2),
        "early: first at 0.2");
    require(near(measured_interpolation_fraction(at(4), at(6.5), kPeriod, 3, 1), 0.6),
        "early: second at 0.6");
    // 2X, three periods: the synthetic one period before its frame.
    require(near(measured_interpolation_fraction(at(0), at(3), kPeriod, 2, 0), 2.0 / 3.0),
        "2X late");
    // An irregular sequence: every answer within [0, 1], the first synthetic
    // before the second, and each the measured formula's.
    const std::vector<double> releases{0, 3, 4.6, 8.1, 11.0, 15.4, 17.9, 21.3, 25.0, 27.2};
    std::size_t measured = 0;
    for (std::size_t i = 1; i < releases.size(); ++i) {
        const auto first = measured_interpolation_fraction(
            at(releases[i - 1]), at(releases[i]), kPeriod, 3, 0);
        const auto second = measured_interpolation_fraction(
            at(releases[i - 1]), at(releases[i]), kPeriod, 3, 1);
        require(first.has_value() == second.has_value(), "both or neither");
        if (first) {
            ++measured;
            const double interval = releases[i] - releases[i - 1];
            require(*first >= 0.0F && *first <= 1.0F && *second >= 0.0F && *second <= 1.0F,
                "clamped to [0, 1]");
            require(*first < *second, "the first before the second");
            require(near(first, 1.0 - 2.0 / interval) && near(second, 1.0 - 1.0 / interval),
                "the measured interval's position");
        }
    }
    require(measured >= 5, "irregular intervals are measured: " + std::to_string(measured));
    // Missing or implausible: nothing, and the caller keeps its own answer.
    require(!measured_interpolation_fraction(0, at(4), kPeriod, 3, 0), "no previous release");
    require(!measured_interpolation_fraction(at(4), at(4), kPeriod, 3, 0), "no interval");
    require(!measured_interpolation_fraction(at(4), at(0), kPeriod, 3, 0), "out of order");
    require(!measured_interpolation_fraction(at(0), at(2), kPeriod, 3, 0), "too short to hold two");
    require(!measured_interpolation_fraction(at(0), at(6.5), kPeriod, 3, 0), "past twice the cadence");
    require(!measured_interpolation_fraction(at(0), at(4), 0, 3, 0), "no period");
    require(!measured_interpolation_fraction(at(0), at(4), kPeriod, 3, 2), "no third synthetic");
    // DCS Control (0040): across a change of cadence the release interval is
    // the previous frame's hold. 3 -> 2: three periods is that frame's
    // regular cadence, not a late frame (it was measured at 2/3).
    require(near(measured_interpolation_fraction(at(0), at(3), kPeriod, 2, 0), 2.0 / 3.0),
        "without the previous cadence: three periods read as late at 2X");
    require(!measured_interpolation_fraction(at(0), at(3), kPeriod, 2, 0, 3), "3 -> 2 on cadence");
    require(!measured_interpolation_fraction(at(0), at(3.2), kPeriod, 2, 0, 3), "3 -> 2 jitter");
    // 2 -> 3: two periods and a little is the previous frame's cadence; it
    // flipped between ~0.05 and the fixed answer on the release's jitter.
    require(measured_interpolation_fraction(at(0), at(2.1), kPeriod, 3, 0).has_value(),
        "without the previous cadence: 2.1 periods read as early at 3X");
    require(!measured_interpolation_fraction(at(0), at(2.1), kPeriod, 3, 0, 2) &&
            !measured_interpolation_fraction(at(0), at(2.1), kPeriod, 3, 1, 2),
        "2 -> 3 on cadence");
    // Still measured off the previous cadence: 2 -> 3 a period late, 3 -> 2
    // a period late.
    require(near(measured_interpolation_fraction(at(0), at(3), kPeriod, 3, 0, 2), 1.0 / 3.0) &&
            near(measured_interpolation_fraction(at(0), at(3), kPeriod, 3, 1, 2), 2.0 / 3.0),
        "2 -> 3, late: the measured interval");
    require(near(measured_interpolation_fraction(at(0), at(4), kPeriod, 2, 0, 3), 0.75),
        "3 -> 2, late: the measured interval");
    require(!measured_interpolation_fraction(at(0), at(6.5), kPeriod, 2, 0, 3) &&
            near(measured_interpolation_fraction(at(0), at(5.5), kPeriod, 2, 0, 3), 1.0 - 1.0 / 5.5),
        "3 -> 2: twice the previous cadence bounds it");
    // The same cadence given explicitly: as without it.
    require(near(measured_interpolation_fraction(at(0), at(4), kPeriod, 3, 0, 3), 0.5) &&
            !measured_interpolation_fraction(at(0), at(3), kPeriod, 3, 0, 3),
        "an unchanged cadence: as before");
    // DCS Control (0234): the period the layer gives it is the presenter's
    // while the presenter runs (helmet_head_lock::planning_period, as the
    // helmet plan): the runtime's smallest is kept only while the presenter
    // is off, so a session that started with the presenter had 0 here and
    // every late frame kept the fixed answer.
    {
        namespace hl = xrfg::helmet_head_lock;
        const Nanoseconds presenter_on = hl::planning_period(kPeriod, 0);
        require(!measured_interpolation_fraction(at(0), at(4), hl::planning_period(0, 0), 3, 0) &&
                near(measured_interpolation_fraction(at(0), at(4), presenter_on, 3, 0), 0.5) &&
                near(measured_interpolation_fraction(at(0), at(4), presenter_on, 3, 1), 0.75),
            "0234: the presenter's period measures a late frame the runtime's 0 left fixed");
        // A stale runtime period from before the presenter (twice the
        // presenter's: a throttled one, say) does not decide it.
        require(near(measured_interpolation_fraction(
                         at(0), at(4), hl::planning_period(kPeriod, kPeriod * 2), 3, 0), 0.5),
            "0234: the presenter's period over a stale runtime one");
    }
}

// ---------------------------------------------------------------------------
// DCS Control (0032): adaptive cadence.

// The application under CadenceController: each frame ends one hold (the
// level in force) after the one before, is fed, and a decision follows.
struct CadenceSim {
    CadenceController controller;
    Nanoseconds now{10 * kSecond};
    Nanoseconds started{10 * kSecond};
    std::uint32_t changes{};
    std::vector<CadenceStep> events;

    explicit CadenceSim(CadenceConfig config = {}) : controller(config) {
        controller.start(now);
    }
    CadenceStep frame(Nanoseconds cpu, Nanoseconds gpu, Nanoseconds synthesis = 0) {
        now += kPeriod * controller.level();
        controller.add_frame(now, cpu, gpu, synthesis);
        const CadenceStep step = controller.decide(now, kPeriod);
        changes += step.level != step.previous ? 1U : 0U;
        if (step.event != CadenceEvent::none) {
            events.push_back(step);
        }
        return step;
    }
    // Frames of the given work until `event`, at most `limit` of them;
    // when it happened, or -1.
    Nanoseconds until(CadenceEvent event, int limit, Nanoseconds cpu,
        Nanoseconds gpu, Nanoseconds synthesis = 0) {
        for (int index = 0; index < limit; ++index) {
            if (frame(cpu, gpu, synthesis).event == event) {
                return now;
            }
        }
        return -1;
    }
};

// Light enough for 1X: CPU 6 ms; GPU 10 ms of which 2 are synthesis, so 8 at
// 1X - under 80% of the period (8.9 ms).
constexpr Nanoseconds kOneCpu = 6 * kMillisecond;
constexpr Nanoseconds kOneGpu = 10 * kMillisecond;
constexpr Nanoseconds kOneSynthesis = 2 * kMillisecond;
// Over 95% of the period at 1X (10.6 ms), well inside two.
constexpr Nanoseconds kOneHeavy = 12 * kMillisecond;

// DCS Control (0034): no frame of three before the caller allows it (its
// second synthetic slot is made lazily): a 2 -> 3 that is due holds the level
// at 2 and says so, and is taken at the first decision once allowed.
void cadence_three_allowed_tests() {
    constexpr Nanoseconds kHeavy = 25 * kMillisecond; // over 95% of 22.2 ms
    CadenceSim sim;
    sim.controller.set_three_allowed(false);
    bool held = false;
    for (int index = 0; index < 60; ++index) {
        const CadenceStep step = sim.frame(kHeavy, 20 * kMillisecond);
        require(step.level == 2, "three not allowed: the level stays 2");
        held = held || step.three_held;
    }
    require(held && sim.changes == 0, "three not allowed: held, and said so");
    sim.controller.set_three_allowed(true);
    const CadenceStep step = sim.frame(kHeavy, 20 * kMillisecond);
    require(step.level == 3 && step.previous == 2 && !step.three_held,
        "three allowed: taken at the first decision");
    // Light: a frame of three that is not due is never held.
    CadenceSim light;
    light.controller.set_three_allowed(false);
    for (int index = 0; index < 60; ++index) {
        require(!light.frame(15 * kMillisecond, 14 * kMillisecond).three_held, "light: nothing held");
    }
}

void cadence_choice_tests() {
    constexpr Nanoseconds kLight = 15 * kMillisecond;
    constexpr Nanoseconds kHeavy = 25 * kMillisecond; // over 95% of 22.2 ms
    {
        // Light for two periods: 2, and it never moves. Its GPU is 14 ms,
        // so 1X is never in question.
        CadenceSim sim;
        for (int index = 0; index < 300; ++index) {
            sim.frame(kLight, 14 * kMillisecond);
        }
        require(sim.controller.level() == 2 && sim.changes == 0 && sim.events.empty(),
            "light: 2, no change");
        // Heavy: 3 within a few frames - the first frames over two periods
        // that put the window's p90 there.
        int to_three = -1;
        for (int index = 0; index < 30 && to_three < 0; ++index) {
            if (sim.frame(kHeavy, 20 * kMillisecond).level == 3) {
                to_three = index;
            }
        }
        require(to_three >= 0 && to_three <= 3,
            "heavy -> 3 within frames: " + std::to_string(to_three));
        // Light again: not before the minimum run, and once the heavy frames
        // have left the window (half a second), back to 2.
        int to_two = -1;
        for (int index = 0; index < 60 && to_two < 0; ++index) {
            if (sim.frame(kLight, 14 * kMillisecond).level == 2) {
                to_two = index;
            }
        }
        require(to_two + 1 >= static_cast<int>(CadenceConfig{}.min_run_three) &&
                to_two <= 20,
            "light -> 2 after the run and the window: " + std::to_string(to_two));
        require(sim.changes == 2, "two changes, no flapping");
    }
    {
        // One frame in twenty over two periods is not a trend.
        CadenceSim sim;
        for (int index = 0; index < 600; ++index) {
            sim.frame(index % 20 == 19 ? 24 * kMillisecond : kLight, 14 * kMillisecond);
        }
        require(sim.controller.level() == 2 && sim.changes == 0, "spikes: no change");
    }
    {
        // A varying trace: alternating stretches of 2 and 3 follow the work,
        // a stretch at a time - every change is a stretch's, none flaps.
        CadenceSim sim;
        std::uint32_t at_two = 0;
        std::uint32_t at_three = 0;
        for (int stretch = 0; stretch < 8; ++stretch) {
            const bool heavy = stretch % 2 == 1;
            for (int index = 0; index < 60; ++index) {
                const CadenceStep step = sim.frame(
                    heavy ? kHeavy : kLight, heavy ? 23 * kMillisecond : 14 * kMillisecond);
                if (index == 59) {
                    at_two += step.level == 2 ? 1U : 0U;
                    at_three += step.level == 3 ? 1U : 0U;
                }
            }
        }
        require(at_two == 4 && at_three == 4, "each stretch ends at its own cadence");
        require(sim.changes == 7, "one change per stretch: " + std::to_string(sim.changes));
    }
    {
        // Between 85% and 95% of two periods (19.5 ms): whichever level is in
        // force holds - the band is the hysteresis.
        CadenceSim at_two;
        for (int index = 0; index < 300; ++index) {
            at_two.frame(19'500'000, 14 * kMillisecond);
        }
        require(at_two.controller.level() == 2 && at_two.changes == 0, "band holds 2");
        CadenceSim at_three;
        for (int index = 0; index < 10; ++index) {
            at_three.frame(kHeavy, 20 * kMillisecond);
        }
        require(at_three.controller.level() == 3, "heavy to 3 first");
        for (int index = 0; index < 300; ++index) {
            at_three.frame(19'500'000, 14 * kMillisecond);
        }
        require(at_three.controller.level() == 3 && at_three.changes == 1, "band holds 3");
        // A trace that wobbles across the band every frame does not flap.
        CadenceSim wobble;
        for (int index = 0; index < 600; ++index) {
            wobble.frame(index % 2 == 0 ? 19 * kMillisecond : 20'500'000, 14 * kMillisecond);
        }
        require(wobble.changes == 0, "wobble inside the band: no change");
    }
    {
        // Missed slots: one episode is not enough, two within a second are.
        CadenceSim sim;
        for (int index = 0; index < 50; ++index) {
            sim.frame(kLight, 14 * kMillisecond);
        }
        sim.controller.add_late(sim.now, 1);
        sim.controller.add_late(sim.now + 50 * kMillisecond, 1); // the same episode
        sim.frame(kLight, 14 * kMillisecond);
        sim.frame(kLight, 14 * kMillisecond);
        require(sim.controller.level() == 2, "one episode: still 2");
        for (int index = 0; index < 5; ++index) {
            sim.frame(kLight, 14 * kMillisecond);
        }
        sim.controller.add_late(sim.now, 2);
        require(sim.frame(kLight, 14 * kMillisecond).level == 3, "two episodes: 3");
        // At 3 the misses decide nothing (they were 2's): back to 2 after
        // the minimum run, the work being light.
        int run = 0;
        while (sim.frame(kLight, 14 * kMillisecond).level == 3 && run < 100) {
            ++run;
        }
        require(run + 1 == static_cast<int>(CadenceConfig{}.min_run_three),
            "3 -> 2 after the run: " + std::to_string(run + 1));
        // 2 does not hold - misses again at once - so 3 is held twice as long
        // each time it comes back within the flap window, up to the cap.
        std::uint32_t expected = CadenceConfig{}.min_run_three;
        for (int flap = 0; flap < 4; ++flap) {
            sim.frame(kLight, 14 * kMillisecond);
            sim.controller.add_late(sim.now, 1);
            sim.frame(kLight, 14 * kMillisecond);
            sim.controller.add_late(sim.now + 120 * kMillisecond, 1);
            for (int index = 0; index < 8 && sim.controller.level() == 2; ++index) {
                sim.frame(kLight, 14 * kMillisecond);
            }
            expected *= 2;
            require(sim.controller.level() == 3, "missed again: 3");
            run = 0;
            while (sim.frame(kLight, 14 * kMillisecond).level == 3 && run < 1000) {
                ++run;
            }
            require(run + 1 == static_cast<int>(expected),
                "flap " + std::to_string(flap) + ": run " + std::to_string(run + 1));
        }
        // 2 held for the flap window: the next return to 3 needs the base run.
        while (sim.now < sim.started + 60 * kSecond) {
            sim.frame(kLight, 14 * kMillisecond);
        }
        for (int index = 0; index < 10; ++index) {
            sim.frame(25 * kMillisecond, 20 * kMillisecond);
        }
        require(sim.controller.level() == 3, "heavy: 3");
        run = 0;
        while (sim.frame(kLight, 14 * kMillisecond).level == 3 && run < 1000) {
            ++run;
        }
        // The heavy frames leave the window after half a second (15 frames).
        require(run + 1 >= static_cast<int>(CadenceConfig{}.min_run_three) && run < 40,
            "the base run again: " + std::to_string(run + 1));
    }
    {
        // Stalls (a loading screen) are not a rate.
        CadenceSim sim;
        for (int index = 0; index < 50; ++index) {
            sim.frame(index % 5 == 0 ? 300 * kMillisecond : kLight, 14 * kMillisecond);
        }
        require(sim.controller.level() == 2, "stalled frames are not counted");
    }
}

void cadence_one_tests() {
    {
        // 1X: from 2 after five seconds of CPU and GPU-at-1X under 80% of
        // the period, and no sooner.
        CadenceSim sim;
        const Nanoseconds entered =
            sim.until(CadenceEvent::one_entered, 1000, kOneCpu, kOneGpu, kOneSynthesis);
        require(entered >= sim.started + 5 * kSecond &&
                entered <= sim.started + 5 * kSecond + 500 * kMillisecond,
            "1X after five clean seconds");
        require(sim.controller.level() == 1 && sim.events.back().previous == 2,
            "1X from 2");
        require(sim.events.back().predicted_gpu_one == kOneGpu - kOneSynthesis,
            "the GPU at 1X is the GPU less synthesis");
        // At 1X, light: it stays (ten seconds).
        for (int index = 0; index < 900; ++index) {
            sim.frame(kOneCpu, kOneGpu - kOneSynthesis, 0);
        }
        require(sim.controller.level() == 1 && sim.events.size() == 1, "1X holds");
    }
    {
        // Never without a GPU figure, with the CPU over 80%, or with a GPU
        // that synthesis does not free enough of (11 - 2 = 9 ms > 8.9).
        CadenceSim no_gpu;
        CadenceSim cpu;
        CadenceSim gpu;
        for (int index = 0; index < 600; ++index) {
            no_gpu.frame(kOneCpu, -1);
            cpu.frame(9'500'000, kOneGpu, kOneSynthesis);
            gpu.frame(kOneCpu, 11 * kMillisecond, kOneSynthesis);
        }
        require(no_gpu.events.empty() && cpu.events.empty() && gpu.events.empty(),
            "no 1X without the room for it");
    }
    {
        // A missed slot starts the five seconds over.
        CadenceSim sim;
        for (int index = 0; index < 180; ++index) { // four seconds
            sim.frame(kOneCpu, kOneGpu, kOneSynthesis);
        }
        sim.controller.add_late(sim.now, 1);
        const Nanoseconds missed = sim.now;
        const Nanoseconds entered =
            sim.until(CadenceEvent::one_entered, 1000, kOneCpu, kOneGpu, kOneSynthesis);
        require(entered >= missed + 5 * kSecond, "a miss restarts the clean stretch");
    }
    {
        // Only ever from 2: held at 3 (a run it cannot leave), light enough
        // for 1X, it does not go there.
        CadenceConfig config{};
        config.min_run_three = 100'000;
        CadenceSim sim(config);
        for (int index = 0; index < 10; ++index) {
            sim.frame(25 * kMillisecond, 20 * kMillisecond);
        }
        require(sim.controller.level() == 3, "at 3");
        for (int index = 0; index < 600; ++index) {
            sim.frame(kOneCpu, kOneGpu, kOneSynthesis);
        }
        require(sim.controller.level() == 3 && sim.events.empty(), "not from 3");
    }
    {
        // Off by the configuration.
        CadenceConfig config{};
        config.one_enabled = false;
        CadenceSim sim(config);
        for (int index = 0; index < 600; ++index) {
            sim.frame(kOneCpu, kOneGpu, kOneSynthesis);
        }
        require(sim.events.empty() && sim.controller.level() == 2, "1X can be off");
    }
}

// Runs light frames until 1X is entered; when.
Nanoseconds enter_one(CadenceSim& sim) {
    const Nanoseconds entered =
        sim.until(CadenceEvent::one_entered, 20'000, kOneCpu, kOneGpu, kOneSynthesis);
    require(entered >= 0, "1X entered");
    return entered;
}

void cadence_one_exit_tests() {
    {
        // Slow at 1X: nothing is judged in the first second, then the p90
        // over half a second (once there are samples after the grace) over
        // 95% of the period leaves.
        CadenceSim sim;
        const Nanoseconds entered = enter_one(sim);
        const Nanoseconds left =
            sim.until(CadenceEvent::one_left_slow, 400, kOneHeavy, kOneHeavy);
        require(left >= entered + kSecond &&
                left <= entered + kSecond + 10 * kPeriod,
            "slow: left after the grace");
        require(sim.controller.level() == 2 && sim.events.back().previous == 1,
            "back to 2");
        require(sim.events.back().predicted == kOneHeavy, "with the p90 that left");
    }
    {
        // Missed slots: in the grace they do not count; two episodes within
        // a second after it leave.
        CadenceSim sim;
        const Nanoseconds entered = enter_one(sim);
        sim.controller.add_late(entered + 200 * kMillisecond, 1);
        sim.controller.add_late(entered + 600 * kMillisecond, 1);
        while (sim.now < entered + 1500 * kMillisecond) {
            sim.frame(kOneCpu, kOneGpu - kOneSynthesis, 0);
        }
        require(sim.controller.level() == 1, "misses in the grace ignored");
        sim.controller.add_late(sim.now, 1);
        require(sim.frame(kOneCpu, kOneGpu - kOneSynthesis, 0).level == 1, "one episode stays");
        sim.controller.add_late(sim.now + 300 * kMillisecond, 1);
        while (sim.now < entered + 1900 * kMillisecond) {
            sim.frame(kOneCpu, kOneGpu - kOneSynthesis, 0);
        }
        require(sim.controller.level() == 2 &&
                sim.events.back().event == CadenceEvent::one_left_late &&
                sim.events.back().late_episodes == 2,
            "two episodes in a second: left");
    }
    {
        // A scene change leaves at once and forgets every sample: 1X needs
        // five clean seconds of the new scene, and the spacing after it.
        CadenceSim sim;
        enter_one(sim);
        const CadenceStep step = sim.controller.scene_changed(sim.now);
        require(step.event == CadenceEvent::one_left_scene && step.level == 2 &&
                step.previous == 1 && sim.controller.level() == 2,
            "scene: left at once");
        require(sim.controller.backoff() == 0, "a scene change is not a failure");
        const Nanoseconds scene = sim.now;
        const Nanoseconds again = enter_one(sim);
        require(again >= scene + CadenceConfig{}.one_spacing &&
                again <= scene + CadenceConfig{}.one_spacing + 3 * kPeriod,
            "back after the spacing");
    }
    {
        // A scene change at 2 forgets the clean stretch too.
        CadenceSim sim;
        for (int index = 0; index < 180; ++index) {
            sim.frame(kOneCpu, kOneGpu, kOneSynthesis);
        }
        const CadenceStep step = sim.controller.scene_changed(sim.now);
        require(step.event == CadenceEvent::none && step.level == 2, "scene at 2");
        const Nanoseconds scene = sim.now;
        require(enter_one(sim) >= scene + 5 * kSecond, "five seconds of the new scene");
    }
    {
        // Stopped (cadence or generation off): left, back to 2, no backoff.
        CadenceSim sim;
        enter_one(sim);
        const CadenceStep step = sim.controller.stop(sim.now);
        require(step.event == CadenceEvent::one_left_stopped && step.level == 2 &&
                sim.controller.backoff() == 0,
            "stopped");
    }
}

// DCS Control (0070): the pass-through preference (issue #17).
void cadence_preference_tests() {
    using xrfg::latency::cadence_config_for;
    using xrfg::latency::cadence_preference_from;
    using xrfg::latency::CadencePreference;
    require(cadence_preference_from(0) == CadencePreference::steady &&
            cadence_preference_from(1) == CadencePreference::balanced &&
            cadence_preference_from(2) == CadencePreference::rate &&
            cadence_preference_from(3) == CadencePreference::steady,
        "preference: 0, 1, 2; steady otherwise");
    {
        const CadenceConfig steady = cadence_config_for(CadencePreference::steady);
        const CadenceConfig base{};
        require(steady.one_enter_fraction == base.one_enter_fraction &&
                steady.one_exit_fraction == base.one_exit_fraction &&
                steady.one_exit_slow && steady.one_exit_sparse_episodes == 0,
            "steady is 0032's rule");
    }
    // Issue #17's cockpit view as 2 measures it: CPU 10.5 ms, GPU 12.2 ms of
    // which 1.2 are synthesis - 11 ms at 1X, 99% of the period.
    constexpr Nanoseconds kHoldCpu = 10'500'000;
    constexpr Nanoseconds kHoldGpu = 12'200'000;
    constexpr Nanoseconds kHoldSynthesis = 1'200'000;
    // 13.5 ms at 1X, 1.215 periods: only the rate preference tries it.
    constexpr Nanoseconds kEdgeGpu = 14'700'000;
    // 14.5 ms at 1X, 1.3 periods: nobody does.
    constexpr Nanoseconds kFarGpu = 15'700'000;
    {
        CadenceSim steady(cadence_config_for(CadencePreference::steady));
        CadenceSim balanced(cadence_config_for(CadencePreference::balanced));
        CadenceSim rate(cadence_config_for(CadencePreference::rate));
        for (int index = 0; index < 600; ++index) {
            steady.frame(kHoldCpu, kHoldGpu, kHoldSynthesis);
        }
        require(steady.events.empty() && steady.controller.level() == 2,
            "steady: 99% of the period never enters 1X");
        const Nanoseconds entered = balanced.until(
            CadenceEvent::one_entered, 1000, kHoldCpu, kHoldGpu, kHoldSynthesis);
        require(entered >= balanced.started + 5 * kSecond &&
                entered <= balanced.started + 5 * kSecond + 500 * kMillisecond,
            "balanced: 99% of the period enters after the five seconds");
        require(rate.until(CadenceEvent::one_entered, 1000, kHoldCpu, kHoldGpu,
                    kHoldSynthesis) >= 0,
            "rate: enters too");
        // At 1X the work is the period less a short wait, 97% of it: kept
        // (steady would leave over 95%), ten seconds of it.
        for (int index = 0; index < 900; ++index) {
            balanced.frame(10'800'000, 9'500'000, 0);
            rate.frame(10'800'000, 9'500'000, 0);
        }
        require(balanced.controller.level() == 1 && balanced.events.size() == 1 &&
                rate.controller.level() == 1 && rate.events.size() == 1,
            "balanced and rate: 1X is not left on the p90");
    }
    {
        CadenceSim balanced(cadence_config_for(CadencePreference::balanced));
        CadenceSim rate(cadence_config_for(CadencePreference::rate));
        CadenceSim far(cadence_config_for(CadencePreference::rate));
        for (int index = 0; index < 600; ++index) {
            balanced.frame(kHoldCpu, kEdgeGpu, kHoldSynthesis);
            far.frame(kHoldCpu, kFarGpu, kHoldSynthesis);
        }
        require(balanced.events.empty(), "balanced: 1.2 periods is out of reach");
        require(far.events.empty() && far.controller.level() == 2,
            "rate: 1.3 periods is out of reach");
        require(rate.until(CadenceEvent::one_entered, 1000, kHoldCpu, kEdgeGpu,
                    kHoldSynthesis) >= 0,
            "rate: 1.2 periods is tried");
    }
    {
        // DCS Control (0071). At 1X: frames of 97% of the period until `at`,
        // then a miss; and misses every `step` for `span`.
        const auto run_to = [](CadenceSim& sim, Nanoseconds at) {
            while (sim.now < at) {
                sim.frame(10'800'000, 9'500'000, 0);
            }
        };
        const auto miss_at = [&](CadenceSim& sim, Nanoseconds at) {
            run_to(sim, at);
            sim.controller.add_late(sim.now, 1);
            sim.frame(10'800'000, 9'500'000, 0);
        };
        const auto enter = [](CadenceSim& sim) {
            const Nanoseconds entered = sim.until(
                CadenceEvent::one_entered, 30'000, kHoldCpu, kHoldGpu, kHoldSynthesis);
            require(entered >= 0, "preference: entered");
            return entered;
        };
        // The flown hiccup (Smoothness buffer off, 0070): the runtime's wait
        // two periods long twice, 180 ms apart, and again five seconds on.
        // One episode each under balanced and rate: 1X stays. Under steady
        // (light frames: its own entry) they are two within a second: left.
        CadenceSim balanced(cadence_config_for(CadencePreference::balanced));
        CadenceSim rate(cadence_config_for(CadencePreference::rate));
        for (CadenceSim* sim : {&balanced, &rate}) {
            const Nanoseconds entered = enter(*sim);
            for (int hiccup = 0; hiccup < 2; ++hiccup) {
                miss_at(*sim, entered + (5 + 5 * hiccup) * kSecond);
                miss_at(*sim, entered + (5 + 5 * hiccup) * kSecond + 180 * kMillisecond);
            }
            run_to(*sim, entered + 14 * kSecond);
            require(sim->controller.level() == 1 && sim->events.size() == 1,
                "balanced and rate: a hiccup of two misses 180 ms apart stays");
        }
        {
            CadenceSim steady;
            const Nanoseconds entered = enter_one(steady);
            while (steady.now < entered + 5 * kSecond) {
                steady.frame(kOneCpu, kOneGpu - kOneSynthesis, 0);
            }
            steady.controller.add_late(steady.now, 1);
            steady.frame(kOneCpu, kOneGpu - kOneSynthesis, 0);
            steady.controller.add_late(steady.now + 180 * kMillisecond, 1);
            for (int index = 0; index < 60; ++index) {
                steady.frame(kOneCpu, kOneGpu - kOneSynthesis, 0);
            }
            require(steady.controller.level() == 2 &&
                    steady.events.back().event == CadenceEvent::one_left_late,
                "steady: the same hiccup leaves, as before");
        }
        // One miss every 1.5 s from here: balanced leaves at the fifth within
        // ten seconds; rate (ten) stays.
        const Nanoseconds sparse_from = balanced.now + 12 * kSecond;
        for (CadenceSim* sim : {&balanced, &rate}) {
            for (int miss = 0; miss < 6 && sim->controller.level() == 1; ++miss) {
                miss_at(*sim, sparse_from + miss * 1500 * kMillisecond);
            }
        }
        require(balanced.controller.level() == 2 &&
                balanced.events.back().event == CadenceEvent::one_left_late &&
                balanced.now >= sparse_from + 6 * kSecond,
            "balanced: five episodes in ten seconds leave, not four");
        require(rate.controller.level() == 1 && rate.events.size() == 1,
            "rate: a miss every 1.5 s stays");
        // The flown run of misses (Smoothness buffer on, 0070): a slot
        // re-presented every 120 ms. Both leave within a second.
        for (CadenceSim* sim : {&balanced, &rate}) {
            if (sim->controller.level() != 1) {
                enter(*sim);
            }
            run_to(*sim, sim->now + 20 * kSecond);
            const Nanoseconds from = sim->now;
            for (int miss = 0; miss < 12 && sim->controller.level() == 1; ++miss) {
                miss_at(*sim, from + miss * 120 * kMillisecond);
            }
            require(sim->controller.level() == 2 &&
                    sim->events.back().event == CadenceEvent::one_left_late &&
                    sim->now <= from + 1 * kSecond,
                "balanced and rate: a run of misses leaves within a second");
        }
    }
    {
        // DCS Control (0071): an attempt that fails at once, three times in a
        // row under balanced: 1X is not tried again in this scene, however
        // light it stays; a scene change allows it again. Steady never gives up.
        const auto fail = [](CadenceSim& sim) {
            const Nanoseconds entered = sim.until(
                CadenceEvent::one_entered, 40'000, kHoldCpu, kHoldGpu, kHoldSynthesis);
            if (entered < 0) {
                return false;
            }
            for (int miss = 0; miss < 30 && sim.controller.level() == 1; ++miss) {
                const Nanoseconds at = entered + 1200 * kMillisecond + miss * 120 * kMillisecond;
                while (sim.now < at) {
                    sim.frame(10'800'000, 9'500'000, 0);
                }
                sim.controller.add_late(sim.now, 1);
                sim.frame(10'800'000, 9'500'000, 0);
            }
            return sim.controller.level() == 2;
        };
        CadenceSim balanced(cadence_config_for(CadencePreference::balanced));
        require(fail(balanced) && !balanced.controller.one_given_up() &&
                balanced.controller.backoff() == 30 * kSecond,
            "balanced: the first failed attempt backs off");
        require(fail(balanced) && !balanced.controller.one_given_up() && fail(balanced) &&
                balanced.controller.one_given_up(),
            "balanced: three failed in a row give up");
        // DCS Control (0075): given up, 2 not clean (a missed slot every two
        // seconds): not tried, ten minutes of it.
        bool entered_unclean = false;
        for (int index = 0; index < 27'000; ++index) {
            if (index % 90 == 0) {
                balanced.controller.add_late(balanced.now, 1);
            }
            entered_unclean = entered_unclean ||
                balanced.frame(kHoldCpu, kHoldGpu, kHoldSynthesis).event ==
                    CadenceEvent::one_entered;
        }
        require(!entered_unclean && balanced.controller.one_given_up() &&
                balanced.controller.level() == 2,
            "balanced: given up, 1X is not tried again while 2 misses slots");
        // Clean from here: one more attempt after three minutes of it.
        const Nanoseconds clean_from = balanced.now;
        const Nanoseconds retried = balanced.until(
            CadenceEvent::one_entered, 40'000, kHoldCpu, kHoldGpu, kHoldSynthesis);
        require(retried >= clean_from + 175 * kSecond && // its clean second began before
                retried <= clean_from + 190 * kSecond && !balanced.controller.one_given_up(),
            "balanced: three clean minutes at 2 lift the give-up for one attempt");
        // That attempt failing gives up again; the work dropping to 0032's
        // own entry (80% of the period) lifts it within seconds.
        for (int miss = 0; miss < 30 && balanced.controller.level() == 1; ++miss) {
            const Nanoseconds at = retried + 1200 * kMillisecond + miss * 120 * kMillisecond;
            while (balanced.now < at) {
                balanced.frame(10'800'000, 9'500'000, 0);
            }
            balanced.controller.add_late(balanced.now, 1);
            balanced.frame(10'800'000, 9'500'000, 0);
        }
        require(balanced.controller.level() == 2 && balanced.controller.one_given_up(),
            "balanced: the lifted attempt failing gives up again");
        const Nanoseconds dropped_from = balanced.now;
        const Nanoseconds light = balanced.until(
            CadenceEvent::one_entered, 4'000, kOneCpu, kOneGpu, kOneSynthesis);
        require(light >= 0 && light <= dropped_from + 12 * kSecond,
            "balanced: the work dropped to 80%: tried again within seconds");
        // Given up once more (a third failed run), a scene change lifts it too.
        for (int miss = 0; miss < 30 && balanced.controller.level() == 1; ++miss) {
            const Nanoseconds at = light + 1200 * kMillisecond + miss * 120 * kMillisecond;
            while (balanced.now < at) {
                balanced.frame(10'800'000, 9'500'000, 0);
            }
            balanced.controller.add_late(balanced.now, 1);
            balanced.frame(10'800'000, 9'500'000, 0);
        }
        require(balanced.controller.one_given_up(), "balanced: given up again");
        static_cast<void>(balanced.controller.scene_changed(balanced.now));
        require(!balanced.controller.one_given_up() &&
                balanced.until(CadenceEvent::one_entered, 40'000, kHoldCpu, kHoldGpu,
                    kHoldSynthesis) >= 0,
            "balanced: a new scene is tried again");
        CadenceSim rate(cadence_config_for(CadencePreference::rate));
        for (int attempt = 0; attempt < 5; ++attempt) {
            require(fail(rate) && !rate.controller.one_given_up(), "rate: five failures retry");
        }
        require(fail(rate) && rate.controller.one_given_up(), "rate: the sixth gives up");
    }
    {
        // DCS Control (0072): the flown 2 after a failed 1X - 12.7 ms of
        // work, a slot counted missed every 110 ms. Balanced and rate stay at
        // 2 (3 has nothing to give 57% of two periods); steady goes to 3, as
        // 0032 does; and with the work for it (17 ms, 77%) so do the others.
        const auto missing = [](CadenceSim& sim, Nanoseconds cpu, Nanoseconds gpu) {
            std::uint32_t threes = 0;
            for (int index = 0; index < 450; ++index) {
                if (index % 5 == 0) {
                    sim.controller.add_late(sim.now, 1);
                }
                threes += sim.frame(cpu, gpu, kMillisecond).level == 3 ? 1U : 0U;
            }
            return threes;
        };
        // DCS Control (0075): only what a failed 1X left behind is judged
        // so. A session that never tried 1X goes to 3 on misses under every
        // preference; after a failed 1X the misses that go on stay at 2 until
        // 2 has been clean five seconds, and misses after that go to 3.
        const auto fail_one = [](CadenceSim& sim) {
            const Nanoseconds entered = sim.until(
                CadenceEvent::one_entered, 40'000, kHoldCpu, kHoldGpu, kHoldSynthesis);
            require(entered >= 0, "gate: entered");
            for (int miss = 0; miss < 30 && sim.controller.level() == 1; ++miss) {
                const Nanoseconds at = entered + 1200 * kMillisecond + miss * 120 * kMillisecond;
                while (sim.now < at) {
                    sim.frame(10'800'000, 9'500'000, 0);
                }
                sim.controller.add_late(sim.now, 1);
                sim.frame(10'800'000, 9'500'000, 0);
            }
            require(sim.controller.level() == 2, "gate: 1X failed");
        };
        CadenceSim steady(cadence_config_for(CadencePreference::steady));
        require(missing(steady, 12'700'000, 12'000'000) > 0, "steady: misses at 2 go to 3");
        for (const CadencePreference preference :
            {CadencePreference::balanced, CadencePreference::rate}) {
            CadenceSim fresh(cadence_config_for(preference));
            require(missing(fresh, 12'700'000, 12'000'000) > 0,
                "balanced and rate: without a failed 1X, misses at 2 go to 3");
            CadenceSim after(cadence_config_for(preference));
            fail_one(after);
            const std::uint32_t changes = after.changes;
            require(missing(after, 12'700'000, 12'000'000) == 0 && after.changes == changes,
                "balanced and rate: the misses a failed 1X leaves stay at 2");
            for (int index = 0; index < 280; ++index) { // six seconds clean
                after.frame(12'700'000, 12'000'000, kMillisecond);
            }
            require(after.controller.level() == 2 &&
                    missing(after, 12'700'000, 12'000'000) > 0,
                "balanced and rate: once 2 has been clean, misses go to 3 again");
            CadenceSim heavy(cadence_config_for(preference));
            fail_one(heavy);
            require(missing(heavy, 17 * kMillisecond, 16 * kMillisecond) > 0,
                "balanced and rate: after a failed 1X, misses with the work for it go to 3");
        }
    }
    {
        // DCS Control (0075): the CPU's own entry limit, 95% of the period:
        // 11.5 ms of CPU with a GPU that fits is not tried (it could not
        // hold), 10.4 ms is. Steady keeps its one limit for both.
        for (const CadencePreference preference :
            {CadencePreference::balanced, CadencePreference::rate}) {
            CadenceSim over(cadence_config_for(preference));
            for (int index = 0; index < 600; ++index) {
                over.frame(11'500'000, 11 * kMillisecond, kMillisecond);
            }
            require(over.events.empty() && over.controller.level() == 2,
                "balanced and rate: CPU over 95% of the period is not tried");
            CadenceSim under(cadence_config_for(preference));
            require(under.until(CadenceEvent::one_entered, 1000, 10'400'000,
                        11 * kMillisecond, kMillisecond) >= 0,
                "balanced and rate: CPU under 95% with the GPU in reach is tried");
        }
        const CadenceConfig steady = cadence_config_for(CadencePreference::steady);
        require(steady.one_enter_cpu_fraction == 0.0 && steady.one_give_up_clean == 0 &&
                steady.up_late_min_fraction == 0.0,
            "steady: no CPU limit of its own, no give-up, no gate");
    }
}

void cadence_backoff_tests() {
    {
        // Failed attempts (left within 30 s): 30, 60, 120, 240, 240 s.
        CadenceSim sim;
        const std::array<Nanoseconds, 5> expected{
            30 * kSecond, 60 * kSecond, 120 * kSecond, 240 * kSecond, 240 * kSecond};
        enter_one(sim);
        for (const Nanoseconds backoff : expected) {
            const Nanoseconds left =
                sim.until(CadenceEvent::one_left_slow, 400, kOneHeavy, kOneHeavy);
            require(left >= 0, "the attempt fails");
            require(sim.controller.backoff() == backoff, "backoff " +
                std::to_string(backoff / kSecond) + " s: " +
                std::to_string(sim.controller.backoff() / kSecond));
            const Nanoseconds again = enter_one(sim);
            require(again >= left + backoff && again <= left + backoff + 3 * kPeriod,
                "the next attempt waits the backoff: " +
                    std::to_string((again - left) / kMillisecond) + " ms");
        }
    }
    {
        // Held for a minute: the backoff is cleared, and the next attempt
        // waits the spacing alone (fifteen seconds).
        CadenceSim sim;
        enter_one(sim);
        require(sim.until(CadenceEvent::one_left_slow, 400, kOneHeavy, kOneHeavy) >= 0, "fails");
        require(sim.controller.backoff() == 30 * kSecond, "backed off");
        const Nanoseconds entered = enter_one(sim);
        while (sim.now < entered + 61 * kSecond) {
            sim.frame(kOneCpu, kOneGpu - kOneSynthesis, 0);
        }
        require(sim.controller.level() == 1 && sim.controller.backoff() == 0,
            "a minute at 1X clears the backoff");
        const Nanoseconds left =
            sim.until(CadenceEvent::one_left_slow, 400, kOneHeavy, kOneHeavy);
        require(left >= 0 && sim.controller.backoff() == 0, "not a failure");
        const Nanoseconds again = enter_one(sim);
        require(again >= left + 15 * kSecond && again <= left + 15 * kSecond + 3 * kPeriod,
            "the spacing alone");
    }
    {
        // Held between 30 s and a minute: not a failure, the backoff stays
        // as it was, and the spacing applies.
        CadenceSim sim;
        enter_one(sim);
        require(sim.until(CadenceEvent::one_left_slow, 400, kOneHeavy, kOneHeavy) >= 0, "fails");
        const Nanoseconds entered = enter_one(sim);
        while (sim.now < entered + 40 * kSecond) {
            sim.frame(kOneCpu, kOneGpu - kOneSynthesis, 0);
        }
        const Nanoseconds left =
            sim.until(CadenceEvent::one_left_slow, 400, kOneHeavy, kOneHeavy);
        require(left >= 0 && sim.controller.backoff() == 30 * kSecond, "unchanged");
        require(enter_one(sim) <= left + 15 * kSecond + 3 * kPeriod, "spacing only");
    }
}

void cadence_frame_tests() {
    // A frame's told time: the one before's plus its cadence and the slots
    // gained since; the presenter's estimate with nothing before, or once the
    // two are more than two periods apart.
    constexpr Nanoseconds kAt = 1000 * kPeriod;
    require(cadence_told_time(0, 2, 0, kAt, kPeriod) == kAt, "nothing before: the estimate");
    require(cadence_told_time(kAt, 2, 0, kAt + kPeriod, kPeriod) == kAt + 2 * kPeriod,
        "two periods on, the estimate a period away");
    require(cadence_told_time(kAt, 3, 0, kAt + kPeriod, kPeriod) == kAt + 3 * kPeriod,
        "three, the estimate two away");
    require(cadence_told_time(kAt, 1, 0, kAt + kPeriod, kPeriod) == kAt + kPeriod, "1X");
    require(cadence_told_time(kAt, 2, 1, kAt + 2 * kPeriod, kPeriod) == kAt + 3 * kPeriod,
        "a lost slot carried");
    require(cadence_told_time(kAt, 2, -1, kAt + 2 * kPeriod, kPeriod) == kAt + kPeriod,
        "a frame short of its cadence given back");
    require(cadence_told_time(kAt, 2, 0, kAt + 5 * kPeriod, kPeriod) == kAt + 5 * kPeriod,
        "drifted three periods: re-anchored");
    require(cadence_told_time(kAt, 2, -3, kAt + 2 * kPeriod, kPeriod) == kAt + 2 * kPeriod,
        "never before the one before");
    require(cadence_told_time(kAt, 1, -1, kAt + kPeriod, kPeriod) == kAt,
        "1X, a refresh predicted twice: lands on the one before's");
    // What the runtime's next prediction says of the slots between.
    require(cadence_wait_slip(kPeriod, kPeriod) == 0 &&
                cadence_wait_slip(kPeriod * 3 / 5, kPeriod) == 0 &&
                cadence_wait_slip(kPeriod * 7 / 5, kPeriod) == 0,
        "a refresh on");
    require(cadence_wait_slip(0, kPeriod) == -1 && cadence_wait_slip(1, kPeriod) == -1 &&
                cadence_wait_slip(-1, kPeriod) == -1 && cadence_wait_slip(-kPeriod / 4, kPeriod) == -1,
        "the same refresh again, a little later or earlier");
    require(cadence_wait_slip(2 * kPeriod - 1, kPeriod) == 1 &&
                cadence_wait_slip(3 * kPeriod, kPeriod) == 2,
        "refreshes skipped");
    require(cadence_wait_slip(-kPeriod / 2, kPeriod) == 0 && cadence_wait_slip(-kPeriod, kPeriod) == 0 &&
                cadence_wait_slip(8 * kPeriod, kPeriod) == 0 &&
                cadence_wait_slip(kPeriod, 0) == 0,
        "not a cadence: a session change, no period");
    // The admission bound: the frame before last gone, and the synthetic
    // slots this one takes.
    require(cadence_admission_bound(2, 2, true) == 2, "2 after 2: as 2X deep");
    require(cadence_admission_bound(3, 2, true) == 1, "3 after 2: both slots");
    require(cadence_admission_bound(3, 3, true) == 1, "3 after 3: as 3X");
    require(cadence_admission_bound(2, 3, true) == 2, "2 after 3: its first synthetic gone");
    require(cadence_admission_bound(1, 1, true) == 1, "1X after 1X");
    require(cadence_admission_bound(1, 3, true) == 3, "1X after 3");
    require(cadence_admission_bound(3, 1, true) == 1, "3 after 1X");
    require(cadence_admission_bound(2, 0, true) == 1, "after a pass-through");
    require(cadence_admission_bound(2, 2, false) == 1 &&
                cadence_admission_bound(3, 3, false) == 1,
        "the shallow pipeline keeps one");

    // A first-in, first-out presenter over a mix of cadences, a prime (a
    // frame that queued one, short of its cadence of two) and lost slots (a
    // slot the runtime skipped, or one shown again): every real frame lands
    // at the display time it was told - but a frame short of its own
    // cadence, told before it was short, which lands that much earlier.
    struct Frame {
        std::uint32_t frames;
        std::uint32_t queued;
        bool slot_lost_after;
    };
    const std::vector<Frame> script{
        {2, 2, false}, {2, 2, false}, {3, 3, false}, {3, 3, true},
        {2, 2, false}, {1, 1, false}, {1, 1, true}, {1, 1, false},
        {2, 2, false}, {2, 1, false}, {2, 2, false}, {3, 3, false},
        {2, 2, true}, {3, 3, true}, {2, 2, false}, {2, 2, false}};
    Nanoseconds slot = kAt;
    Nanoseconds told = 0;
    std::int64_t slip = 0;
    std::optional<Nanoseconds> offset; // told less landed, as the first frame
    std::size_t index = 0;
    for (const Frame& frame : script) {
        // The presenter's estimate, a period off: inside the drift bound.
        const Nanoseconds estimate =
            slot + static_cast<Nanoseconds>(frame.frames) * kPeriod;
        told = cadence_told_time(told, frame.frames, slip, estimate, kPeriod);
        slip = 0;
        const Nanoseconds landed =
            slot + static_cast<Nanoseconds>(frame.queued - 1) * kPeriod;
        if (!offset) {
            offset = told - landed;
        }
        require(told - landed - *offset ==
                static_cast<Nanoseconds>(frame.frames - frame.queued) * kPeriod,
            "frame " + std::to_string(index) + " lands where it was told");
        slot += static_cast<Nanoseconds>(frame.queued) * kPeriod;
        slip -= static_cast<std::int64_t>(frame.frames) -
            static_cast<std::int64_t>(frame.queued);
        if (frame.slot_lost_after) {
            slot += kPeriod;
            ++slip;
        }
        ++index;
    }
}

// DCS Control (0050): what the 2X deeper pipeline's hold re-presents.
void deep_hold_repeat_tests() {
    RepeatCandidate real{};
    real.present = true;
    real.projections = 1;
    real.layer_count = 1;
    real.capture_epoch = 7;
    // A pipelined presenter, 2X deep, key on: the skip repeat, while the
    // capture after next has not begun (two current slots).
    require(deep_hold_repeat(false, real, true, true, 2, true, 7, 2) ==
                DeepHoldRepeat::skip_repeat,
        "deep hold: a projection-only real frame is re-presented");
    require(deep_hold_repeat(false, real, true, true, 2, true, 8, 2) ==
                DeepHoldRepeat::skip_repeat,
        "deep hold: the next frame's capture writes the other slot");
    require(deep_hold_repeat(false, real, true, true, 2, true, 9, 2) ==
                DeepHoldRepeat::none,
        "deep hold: the slot's next capture has begun");
    // The presenter's own last frame always comes first, key on or off.
    require(deep_hold_repeat(true, real, true, true, 2, true, 7, 2) ==
                DeepHoldRepeat::last_frame,
        "deep hold: the last frame first");
    require(deep_hold_repeat(true, RepeatCandidate{}, false, true, 2, false, 0, 2) ==
                DeepHoldRepeat::last_frame,
        "deep hold: key off keeps the last frame");
    // Key off: as before, nothing without a last frame.
    require(deep_hold_repeat(false, real, false, true, 2, true, 7, 2) ==
                DeepHoldRepeat::none,
        "deep hold: key off gives nothing");
    // Not a synthetic, not a frame with other composition layers, not one
    // with a layer that is no projection of the layer's own.
    RepeatCandidate synthetic = real;
    synthetic.synthetic = true;
    require(deep_hold_repeat(false, synthetic, true, true, 2, true, 7, 2) ==
                DeepHoldRepeat::none,
        "deep hold: a synthetic is never re-presented");
    RepeatCandidate quad = real;
    quad.composition_layers = 1;
    quad.layer_count = 2;
    require(deep_hold_repeat(false, quad, true, true, 2, true, 7, 2) ==
                DeepHoldRepeat::none,
        "deep hold: a frame with a quad layer is never re-presented");
    // DCS Control (0291): unless every one of them is a panel a repeat may
    // carry.
    quad.panels = 1;
    require(deep_hold_repeat(false, quad, true, true, 2, true, 7, 2) ==
                DeepHoldRepeat::skip_repeat,
        "deep hold: a frame with a panel is re-presented");
    require(deep_hold_repeat(false, quad, true, true, 2, true, 9, 2) ==
                DeepHoldRepeat::none,
        "deep hold: a panel changes nothing about the private slot");
    RepeatCandidate mixed = quad;
    mixed.composition_layers = 2;
    mixed.layer_count = 3;
    require(!repeatable_real(mixed), "deep hold: a panel beside another kind of layer");
    quad.panels = 0;
    RepeatCandidate unowned = real;
    unowned.layer_count = 2;
    require(deep_hold_repeat(false, unowned, true, true, 2, true, 7, 2) ==
                DeepHoldRepeat::none,
        "deep hold: a frame with a layer of the application's");
    RepeatCandidate empty = real;
    empty.projections = 0;
    empty.layer_count = 0;
    require(deep_hold_repeat(false, empty, true, true, 2, true, 7, 2) ==
                DeepHoldRepeat::none,
        "deep hold: a frame with no layers");
    require(deep_hold_repeat(false, RepeatCandidate{}, true, true, 2, true, 7, 2) ==
                DeepHoldRepeat::none,
        "deep hold: no frame at all");
    RepeatCandidate unknown_epoch = real;
    unknown_epoch.capture_epoch = 0;
    require(deep_hold_repeat(false, unknown_epoch, true, true, 2, true, 1, 2) ==
                DeepHoldRepeat::none,
        "deep hold: a frame whose capture is not known");
    // Only at 2X, deep, pipelined.
    require(deep_hold_repeat(false, real, true, false, 2, true, 7, 2) ==
                DeepHoldRepeat::none,
        "deep hold: shallow pipeline");
    require(deep_hold_repeat(false, real, true, true, 3, true, 7, 2) ==
                DeepHoldRepeat::none,
        "deep hold: 3X has its own re-presented slot");
    require(deep_hold_repeat(false, real, true, true, 2, false, 7, 2) ==
                DeepHoldRepeat::none,
        "deep hold: not pipelined");
    require(repeatable_real(real) && !repeatable_real(synthetic) &&
                !repeatable_real(quad) && !repeatable_real(RepeatCandidate{}),
        "deep hold: repeatable_real");
    require(!capture_slot_reused(5, 6, 2) && capture_slot_reused(5, 7, 2) &&
                capture_slot_reused(0, 0, 2),
        "deep hold: capture_slot_reused");
}

// DCS Control (0059): a residual in whole periods, rounded half down from
// 0.75 of a period (the frame_slot record's periods late, and the resync's
// unit).
void residual_period_tests() {
    constexpr Nanoseconds kP = 11'111'111;
    require(residual_periods(0, kP) == 0, "residual: on time");
    require(residual_periods(kP / 2, kP) == 0,
        "residual: exactly half a period (5.6 ms at 90 Hz) is not late");
    require(residual_periods(-(kP / 2), kP) == 0, "residual: half a period early is 0");
    require(residual_periods(kP * 3 / 4 - 1, kP) == 0, "residual: just under 0.75 is 0");
    require(residual_periods(kP * 3 / 4 + 1, kP) == 1, "residual: 0.75 is one period");
    require(residual_periods(kP, kP) == 1 && residual_periods(-kP, kP) == -1,
        "residual: one period either way");
    require(residual_periods(kP * 3 / 2, kP) == 1, "residual: 1.5 rounds down");
    require(residual_periods(kP * 3 / 2 + 2, kP) == 2, "residual: past 1.5 is two");
    require(residual_periods(22'207'000, kP) == 2, "residual: R110's late=2 frames");
    require(residual_periods(-22'221'000, kP) == -2, "residual: R110's early 1X frames");
    require(residual_periods(kP, 0) == 0, "residual: no period");
    require(cadence_one_deadline(kP) == kP / 2 && cadence_one_deadline(0) == 0,
        "1X deadline: half a period");
}

// DCS Control (0059): adaptive cadence's told time resynchronised per level.
void cadence_resync_tests() {
    constexpr Nanoseconds kP = 10'000'000;
    {
        CadenceTimeResync resync{};
        Nanoseconds told = 1'000'000'000;
        // DCS Control (0060): nine frames off by two periods: not yet (0059
        // moved the 2/3 cadence on the third).
        for (std::uint32_t index = 0; index + 1 < CadenceTimeResync::kConfirmCadence; ++index) {
            require(resync.observe(2, told += kP,
                        2 * kP + (index % 2 == 0 ? 300'000 : -200'000), kP,
                        told + 3 * kP) == 0,
                "resync: nine frames do not move the 2/3 cadence");
        }
        // The tenth does; 1X follows the common part.
        // DCS Control (0061): 1X and 3, not learnt yet, are told 2's.
        const Nanoseconds last_told = told + 3 * kP;
        require(resync.observe(2, told += kP, 2 * kP - 200'000, kP, last_told) == 2,
            "resync: ten frames two periods late move it two later");
        require(resync.periods_for(2) == 2 && resync.periods_for(3) == 2 &&
                    resync.periods_for(1) == 2 && resync.moves == 1,
            "resync: levels not learnt yet are told 2's");
        // Frames told before the move are not judged.
        for (int index = 0; index < 5; ++index) {
            require(resync.observe(2, last_told - index, 2 * kP, kP, last_told + kP) == 0,
                "resync: frames told before the move are settled");
        }
        require(resync.streak[1] == 0, "resync: settled frames start no run"); // 0061
        // A frame on time breaks a run.
        told = last_told;
        require(resync.observe(1, told += kP, -kP, kP, told) == 0 &&
                    resync.observe(1, told += kP, -kP, kP, told) == 0 &&
                    resync.observe(1, told += kP, 0, kP, told) == 0 &&
                    resync.observe(1, told += kP, -kP, kP, told) == 0 &&
                    resync.observe(1, told += kP, -kP, kP, told) == 0,
            "resync: a frame on time breaks the run");
        require(resync.observe(1, told += kP, -kP, kP, told) == -1,
            "resync: 1X one period early moves its own part");
        // DCS Control (0061): 1X's own offset, learnt from 2's (2) and moved
        // one earlier, whole.
        require(resync.periods_for(1) == 1 && resync.periods_for(2) == 2 &&
                    resync.offset[0] == 1,
            "resync: 1X's offset leaves 2's alone");
        // Levels do not mix in one run (0061: each keeps its own, which a
        // frame of another level does not break).
        require(resync.observe(1, told += kP, kP, kP, told) == 0 &&
                    resync.observe(2, told += kP, kP, kP, told) == 0 &&
                    resync.observe(1, told += kP, kP, kP, told) == 0 &&
                    resync.streak[0] == 2 && resync.streak[1] == 1,
            "resync: a run is one level's");
        // A lost slot settles what was told so far.
        resync.settle(told);
        require(resync.observe(2, told, kP, kP, told) == 0 && resync.streak[1] == 0 &&
                    resync.streak[0] == 0,
            "resync: settle");
        // Outside adaptive cadence (frames 0) nothing.
        require(resync.observe(0, told + kP, 5 * kP, kP, told + kP) == 0,
            "resync: no cadence");
    }
    {
        // Bounded either way.
        CadenceTimeResync resync{};
        Nanoseconds told = 1'000'000'000;
        for (int run = 0; run < 3; ++run) {
            for (std::uint32_t index = 0; index < CadenceTimeResync::kConfirmCadence; ++index) { // 0060
                static_cast<void>(resync.observe(2, told += kP, 5 * kP, kP, told));
            }
            told += 10 * kP;
        }
        require(resync.periods_for(2) == CadenceTimeResync::kMaxPeriods,
            "resync: bounded at kMaxPeriods");
        resync.reset();
        require(resync.periods_for(1) == 0 && resync.moves == 0, "resync: reset");
    }
    {
        // R110's shape: 1X's frames land two periods sooner than 2's. Told
        // with the resync's offset, shown at the level's own shape; each
        // frame observed two frames after it was told (frames in flight).
        // Before 0059 every entry was shown 2 periods early until the
        // correction learned 1X, and every exit 2 periods late (43-44
        // frames) until it learned 2 again.
        CadenceTimeResync resync{};
        struct Told { std::uint32_t frames; Nanoseconds told; std::int64_t periods; };
        std::vector<Told> in_flight;
        Nanoseconds told = 1'000'000'000;
        const auto shape = [](std::uint32_t frames) -> std::int64_t {
            return frames == 1 ? -2 : 0;
        };
        const auto run = [&](std::uint32_t frames, int count) {
            int off = 0;
            for (int index = 0; index < count; ++index) {
                told += frames * kP;
                in_flight.push_back({frames, told, resync.periods_for(frames)});
                if (in_flight.size() > 2) {
                    const Told shown = in_flight.front();
                    in_flight.erase(in_flight.begin());
                    // Jitter of a quarter period either way.
                    const Nanoseconds jitter = (index % 3 - 1) * kP / 4;
                    const Nanoseconds residual =
                        (shape(shown.frames) - shown.periods) * kP + jitter;
                    off += residual_periods(residual, kP) != 0 ? 1 : 0;
                    static_cast<void>(resync.observe(
                        shown.frames, shown.told, residual, kP, told));
                }
            }
            return off;
        };
        require(run(2, 300) == 0, "resync shape: 2 on time from the start");
        const int first_entry = run(1, 300);
        require(first_entry > 0 && first_entry <= 6,
            "resync shape: the first 1X is resynchronised within a few frames (" +
                std::to_string(first_entry) + ")");
        require(run(2, 300) == 0, "resync shape: the exit is on time");
        require(run(1, 300) == 0, "resync shape: the next 1X comes back where it was");
        require(run(2, 300) == 0 && resync.moves == 1,
            "resync shape: one move in all (" + std::to_string(resync.moves) + ")");
    }
}

// DCS Control (0060): the 2/3 cadence's resync confirms over ten frames and
// holds a move against its last one (CadenceTimeResync::kReverseHold).
void cadence_resync_hysteresis_tests() {
    constexpr Nanoseconds kP = 11'111'111;
    {
        // R112's hunting: GPU bound at 2/3 (frames of 2 and 3 periods,
        // mixed), bursts of 3-7 frames late by three periods or early by
        // two, alternately, between 1-4 frames on time, a quarter period of
        // jitter, each frame observed two frames after it was told. 0059 moved
        // on any three in a row: 13 moves in 25 s, +3/-2 alternately. Then a
        // real shift - every frame a period late - which is resynchronised.
        CadenceTimeResync resync{};
        struct Told { std::uint32_t frames; Nanoseconds told; std::int64_t periods; std::int64_t spike; };
        std::vector<Told> in_flight;
        std::uint32_t lcg = 0x5EED0060U;
        const auto draw = [&](int low, int high) {
            lcg = lcg * 1664525U + 1013904223U;
            return low + static_cast<int>((lcg >> 8) % static_cast<std::uint32_t>(high - low + 1));
        };
        Nanoseconds told = 1'000'000'000;
        std::vector<std::pair<Nanoseconds, std::int64_t>> moved_at;
        int runs_of_three = 0;
        int run_length = 0;
        std::int64_t run_value = 0;
        std::int64_t shift = 0;
        const auto frame = [&](std::int64_t spike, int index) {
            const std::uint32_t frames = index % 3 == 0 ? 3U : 2U;
            told += frames * kP;
            in_flight.push_back({frames, told, resync.periods_for(frames), spike});
            if (in_flight.size() <= 2) {
                return;
            }
            const Told shown = in_flight.front();
            in_flight.erase(in_flight.begin());
            const Nanoseconds jitter = (draw(0, 2) - 1) * kP / 4;
            const Nanoseconds residual = (shift + shown.spike - shown.periods) * kP + jitter;
            const std::int64_t off = residual_periods(residual, kP);
            if (off != 0 && off == run_value) {
                runs_of_three += ++run_length == 3 ? 1 : 0;
            } else {
                run_value = off;
                run_length = off != 0 ? 1 : 0;
            }
            const std::int64_t moved = resync.observe(shown.frames, shown.told, residual, kP, told);
            if (moved != 0) {
                moved_at.emplace_back(shown.told, moved);
            }
        };
        int index = 0;
        bool late = true;
        // About 25 s at 2/3 (90 Hz).
        while (told < 1'000'000'000 + 25 * kSecond) {
            const int burst = draw(3, 7);
            for (int count = 0; count < burst; ++count) {
                frame(late ? 3 : -2, index++);
            }
            late = !late;
            const int calm = draw(1, 4);
            for (int count = 0; count < calm; ++count) {
                frame(0, index++);
            }
        }
        require(runs_of_three >= 13,
            "resync hunting: the input has runs 0059 moved on (" +
                std::to_string(runs_of_three) + ")");
        require(moved_at.empty() && resync.moves == 0,
            "resync hunting: no move on bursts (" + std::to_string(resync.moves) + ")");
        // DCS Control (0061): 2 and 3 each move once (0060: the shared
        // offset once).
        shift = 1;
        for (int count = 0; count < 60; ++count) {
            frame(0, index++);
        }
        require(moved_at.size() == 2 && moved_at[0].second == 1 && moved_at[1].second == 1 &&
                    resync.moves == 2 && resync.periods_for(2) == 1 &&
                    resync.periods_for(3) == 1,
            "resync hunting: a real shift moves each level once (" +
                std::to_string(resync.moves) + ")");
        for (std::size_t at = 1; at < moved_at.size(); ++at) {
            require(moved_at[at].second * moved_at[at - 1].second > 0 ||
                        moved_at[at].first - moved_at[at - 1].first >=
                            CadenceTimeResync::kReverseHold,
                "resync hunting: no opposite move within the hold");
        }
    }
    {
        // The hold and its back-off, frame by frame (the clock is the told
        // time). Each run: `count` 2-frames, `off` periods off, last_told the
        // frame's own (so the next frame is judged).
        // DCS Control (0062): with 0060/0061's hysteresis (2 s doubled up to
        // 16 s, no restart); 0062's own is cadence_resync_level_hold_tests'.
        constexpr CadenceResyncHysteresis k61 = kCadenceResyncHysteresis0061;
        constexpr Nanoseconds k61Hold = k61.reverse_hold;
        CadenceTimeResync resync{};
        resync.hysteresis = k61;
        Nanoseconds told = 1'000'000'000;
        // DCS Control (0061): and the blocked moves to record (result=15).
        std::vector<CadenceTimeResync::BlockedMove> blocked;
        const auto feed = [&](std::uint32_t frames, std::uint32_t count, std::int64_t off) {
            std::int64_t moved = 0;
            for (std::uint32_t index = 0; index < count; ++index) {
                told += frames * kP;
                moved += resync.observe(frames, told, off * kP, kP, told);
                if (resync.blocked.periods != 0) {
                    blocked.push_back(resync.blocked);
                }
            }
            return moved;
        };
        const std::uint32_t n = CadenceTimeResync::kConfirmCadence;
        require(feed(2, n - 1, 2) == 0 && feed(2, 1, 2) == 2 && resync.backoff[1] == 0,
            "hysteresis: ten frames move the 2 cadence");
        const Nanoseconds first_move = told;
        // Same direction: no hold. DCS Control (0061): 3's own first move,
        // from 2's offset it was told by; 2's stays.
        require(feed(3, n, 1) == 1 && resync.moves == 2 && resync.periods_for(3) == 3 &&
                    resync.periods_for(2) == 2,
            "hysteresis: the same way is not held");
        // Against 2's last move within 2 s: held, however long it lasts.
        require(feed(2, 3 * n, -2) == 0 && resync.held >= 3 && resync.periods_for(2) == 2,
            "hysteresis: an opposite move within 2 s is held");
        // DCS Control (0061): recorded once a second at most: the first.
        require(blocked.size() == 1 && blocked[0].level == 1 && blocked[0].periods == -2 &&
                    blocked[0].count == 1 && blocked[0].backoff == 0 &&
                    blocked[0].hold == k61Hold,
            "hysteresis: the blocked move recorded, rate-limited (" +
                std::to_string(blocked.size()) + ")");
        // 1X is not held, and confirms on three (0061: from 2's offset, 2).
        require(feed(1, 3, -1) == -1 && resync.offset[0] == 1,
            "hysteresis: 1X moves on three frames, unheld");
        // Past the hold: it moves, and the reversal raises the back-off.
        told = std::max(told, first_move + k61Hold);
        told += 2 * kSecond;
        require(feed(2, n, -2) == -2 && resync.backoff[1] == 1 &&
                    resync.reverse_hold(1, told) == 2 * k61Hold,
            "hysteresis: after the hold it moves, back-off 1 (4 s)");
        const Nanoseconds second_move = told;
        // Back again 3 s later: held (4 s now).
        told += 3 * kSecond;
        require(feed(2, n, 2) == 0, "hysteresis: the back-off lengthens the hold");
        // DCS Control (0061): recorded, with the two blocked unrecorded before.
        require(blocked.size() == 2 && blocked[1].level == 1 && blocked[1].periods == 2 &&
                    blocked[1].count == 3 && blocked[1].backoff == 1 &&
                    blocked[1].hold == 2 * k61Hold,
            "hysteresis: the second record counts the blocks since the first");
        told = second_move + 4 * kSecond;
        require(feed(2, n, 2) == 2 && resync.backoff[1] == 2,
            "hysteresis: past 4 s it moves, back-off 2 (8 s)");
        // Capped at 16 s; one level off per minute without a reversal.
        require(resync.reverse_hold(1, told) == 4 * k61Hold,
            "hysteresis: 8 s at level 2");
        require(resync.backoff_level(1, told + 61 * kSecond) == 1 &&
                    resync.backoff_level(1, told + 121 * kSecond) == 0 &&
                    resync.reverse_hold(1, told + 121 * kSecond) == k61Hold,
            "hysteresis: the back-off decays a level a minute");
        // DCS Control (0061): 3's back-off is its own.
        require(resync.backoff[2] == 0 &&
                    resync.reverse_hold(2, told) == k61Hold,
            "hysteresis: each level has its own back-off");
        CadenceTimeResync capped{};
        capped.hysteresis = k61; // DCS Control (0062)
        capped.backoff[1] = 9;
        capped.backoff_at[1] = told;
        require(capped.reverse_hold(1, told) == k61.max_reverse_hold,
            "hysteresis: capped at 16 s");
        // DCS Control (0062): no restart with 0061's hysteresis.
        require(resync.hold_restarts == 0, "hysteresis: 0061's never restarts the hold");
        resync.reset();
        require(resync.backoff[1] == 0 && resync.last_move_sign[1] == 0 && resync.held == 0 &&
                    !resync.learnt[0] && !resync.learnt[1] && !resync.learnt[2] &&
                    resync.level_moves[1] == 0 && resync.hysteresis.reverse_hold == k61Hold,
            "hysteresis: reset (0062: keeps its hysteresis)");
    }
    {
        // The 1X deadline's idle test.
        // DCS Control (0061): past max(two periods, 150 ms).
        constexpr Nanoseconds kPeriod = 11'111'111;
        require(!cadence_application_idle(false, 0, 5 * kSecond, kPeriod),
            "idle: no frame yet is not idle");
        require(!cadence_application_idle(false, kSecond, kSecond + 2 * kPeriod + 1, kPeriod),
            "idle: past two periods is not idle yet (0061)");
        require(!cadence_application_idle(false, kSecond, kSecond + 95 * kMillisecond, kPeriod),
            "idle: R113's 95 ms stall is not idle (0061)");
        require(!cadence_application_idle(false, kSecond, kSecond + 150 * kMillisecond, kPeriod),
            "idle: 150 ms is not idle yet (0061)");
        require(cadence_application_idle(false, kSecond, kSecond + 150 * kMillisecond + 1, kPeriod),
            "idle: past 150 ms (0061)");
        require(cadence_idle_limit(100 * kMillisecond) == 200 * kMillisecond &&
                    cadence_idle_limit(kPeriod) == kCadenceIdleMinimum,
            "idle: two periods where they are longer (0061)");
        require(cadence_application_idle(false, kSecond, kSecond + 1, kPeriod, true) &&
                    cadence_application_idle(true, kSecond, kSecond + 1, kPeriod, true),
            "idle: the session stopping is idle at once (0061)");
        require(!cadence_application_idle(true, kSecond, kSecond + 50 * kPeriod, kPeriod),
            "idle: a frame held inside xrEndFrame is not idle");
        require(!cadence_application_idle(false, kSecond, 2 * kSecond, 0), "idle: no period");
    }
}

// DCS Control (0061): R113's mixed scene - the cadence alternating 2 and 3
// with each 20 s view change - with a 2 frame shown three periods after the
// time it is told before any resync and a 3 frame six (its synthetics queued
// in front of it), a quarter period of jitter, each frame observed two frames
// after it was told. `shared` is 0059/0060's model, the one offset 2 and 3
// shared (a 3 frame judged and told as a 2: the same confirmation, hysteresis
// and back-off as 0060's common part). That moves it 3 <-> 6 on every change
// of cadence, as R113's offset did; one offset per level moves each once and
// never again.
void cadence_resync_per_level_tests() {
    constexpr Nanoseconds kP = 11'111'111;
    constexpr int kPhases = 8;
    struct Outcome {
        std::array<int, kPhases> moves{};
        std::array<int, kPhases> off{};
        std::array<std::int64_t, kPhases> offset_at_end{};
    };
    const auto run = [&](bool shared) {
        CadenceTimeResync resync{};
        // DCS Control (0062): the shared model with 0060's hysteresis, as
        // 0061 compared it.
        if (shared) {
            resync.hysteresis = kCadenceResyncHysteresis0061;
        }
        Outcome outcome{};
        struct Told { std::uint32_t frames; Nanoseconds told; std::int64_t periods; };
        std::vector<Told> in_flight;
        std::uint32_t lcg = 0x5EED0061U;
        const auto draw = [&](int low, int high) {
            lcg = lcg * 1664525U + 1013904223U;
            return low + static_cast<int>((lcg >> 8) % static_cast<std::uint32_t>(high - low + 1));
        };
        const auto as_told = [&](std::uint32_t frames) {
            return shared && frames == 3 ? 2U : frames;
        };
        const auto lands = [](std::uint32_t frames) -> std::int64_t {
            return frames == 3 ? 6 : 3;
        };
        Nanoseconds told = 1'000'000'000;
        for (int phase = 0; phase < kPhases; ++phase) {
            const std::uint32_t frames = phase % 2 == 0 ? 2U : 3U;
            const Nanoseconds phase_end = told + 20 * kSecond;
            while (told < phase_end) {
                told += frames * kP;
                in_flight.push_back({frames, told, resync.periods_for(as_told(frames))});
                if (in_flight.size() <= 2) {
                    continue;
                }
                const Told shown = in_flight.front();
                in_flight.erase(in_flight.begin());
                const Nanoseconds jitter = (draw(0, 2) - 1) * kP / 4;
                const Nanoseconds residual = (lands(shown.frames) - shown.periods) * kP + jitter;
                outcome.off[phase] += residual_periods(residual, kP) != 0 ? 1 : 0;
                outcome.moves[phase] +=
                    resync.observe(as_told(shown.frames), shown.told, residual, kP, told) != 0
                        ? 1
                        : 0;
            }
            outcome.offset_at_end[phase] = resync.periods_for(as_told(frames));
        }
        return outcome;
    };
    const auto describe = [](const Outcome& outcome) {
        std::string text;
        for (int phase = 0; phase < kPhases; ++phase) {
            text += " [" + std::to_string(outcome.moves[phase]) + " moves, " +
                std::to_string(outcome.off[phase]) + " off, offset " +
                std::to_string(outcome.offset_at_end[phase]) + "]";
        }
        return text;
    };
    const Outcome shared = run(true);
    const Outcome per_level = run(false);
    std::cout << "cadence resync, 2/3 alternating every 20 s: shared offset (0060)"
              << describe(shared) << "; per level (0061)" << describe(per_level) << '\n';
    // The hypothesis: one shared offset moves on every change of cadence,
    // 3 <-> 6, and frames are shown off before each move.
    for (int phase = 1; phase < kPhases; ++phase) {
        require(shared.moves[phase] >= 1 && shared.off[phase] >= CadenceTimeResync::kConfirmCadence &&
                    shared.offset_at_end[phase] == (phase % 2 == 0 ? 3 : 6),
            "per level: the shared offset moves on every switch (phase " +
                std::to_string(phase) + ":" + describe(shared) + ")");
    }
    // One offset per level: 2 learnt in the first phase, 3 in the second,
    // nothing after.
    require(per_level.moves[0] == 1 && per_level.moves[1] == 1,
        "per level: each level learns once (" + describe(per_level) + ")");
    for (int phase = 2; phase < kPhases; ++phase) {
        require(per_level.moves[phase] == 0 && per_level.off[phase] == 0 &&
                    per_level.offset_at_end[phase] == (phase % 2 == 0 ? 3 : 6),
            "per level: no move and no frame off once both have learnt (phase " +
                std::to_string(phase) + ":" + describe(per_level) + ")");
    }
}

// DCS Control (0074): the told-time move a 1X exit needs (issue #17). Frames
// of 2 land two periods late and the level learns +2; after a 1X they land
// where they were told without it - two periods before the offset's time.
void cadence_resync_rephase_tests() {
    constexpr Nanoseconds kP = 11'111'111;
    struct Sim {
        CadenceTimeResync resync{};
        Nanoseconds told{kSecond};
        std::vector<std::pair<Nanoseconds, std::int64_t>> moved;
        std::uint32_t blocked{};
    };
    // Frames of 2 for `duration`, each shown `lands` periods after the time
    // it would be told with no offset.
    const auto run = [&](Sim& sim, Nanoseconds duration, std::int64_t lands) {
        const Nanoseconds until = sim.told + duration;
        while (sim.told < until) {
            sim.told += 2 * kP;
            const std::int64_t with = sim.resync.periods_for(2);
            const std::int64_t moved = sim.resync.observe(
                2, sim.told, (lands - with) * kP, kP, sim.told, with);
            if (moved != 0) {
                sim.moved.emplace_back(sim.told, moved);
            }
            sim.blocked += sim.resync.blocked.periods != 0 ? 1U : 0U;
        }
    };
    const auto learnt = [&](Sim& sim) {
        run(sim, 20 * kSecond, 2);
        require(sim.moved.size() == 1 && sim.moved[0].second == 2 &&
                sim.resync.periods_for(2) == 2 && sim.blocked == 0,
            "rephase: 2 learns its +2");
    };
    {
        // Without the exit's word (0062 as it was): the move against the
        // last one is held, and said so about once a second.
        Sim held;
        learnt(held);
        run(held, 12 * kSecond, 0);
        require(held.moved.size() == 1 && held.resync.periods_for(2) == 2 &&
                held.blocked >= 8,
            "rephase: without left_one the hold refuses the move (result=15)");
    }
    Sim sim;
    learnt(sim);
    const Nanoseconds left = sim.told;
    sim.resync.left_one(sim.told);
    run(sim, 12 * kSecond, 0);
    require(sim.moved.size() == 2 && sim.moved[1].second == -2 &&
            sim.moved[1].first <= left + 1 * kSecond &&
            sim.resync.periods_for(2) == 0 && sim.blocked == 0,
        "rephase: after a 1X the first confirmed move is taken, within a second");
    require(sim.resync.backoff[1] == 0 && sim.resync.rephase_until[1] == 0,
        "rephase: not a reversal, and the one move of its window");
    // The protections stand: the load's swing back within the hold is held,
    // inside what was the exit's window as well.
    Sim swing;
    learnt(swing);
    swing.resync.left_one(swing.told);
    run(swing, 2 * kSecond, 0);
    require(swing.moved.size() == 2, "rephase: moved");
    run(swing, 6 * kSecond, 2);
    require(swing.moved.size() == 2 && swing.blocked > 0,
        "rephase: one move per exit; the swing back is held as before");
    // A level found on time after the exit ends its window: a shift a few
    // seconds later is the hold's to judge.
    Sim on_time;
    learnt(on_time);
    on_time.resync.left_one(on_time.told);
    run(on_time, 2 * kSecond, 2);
    require(on_time.resync.rephase_until[1] == 0, "rephase: on time ends the window");
    run(on_time, 6 * kSecond, 0);
    require(on_time.moved.size() == 1 && on_time.blocked > 0,
        "rephase: a later shift inside the hold is held");
    // 3 has its own window from the same exit; 1X has no hold to pass.
    CadenceTimeResync levels{};
    levels.left_one(5 * kSecond);
    require(levels.rephase_until[0] == 0 &&
            levels.rephase_until[1] == 5 * kSecond + CadenceTimeResync::kRephaseWindow &&
            levels.rephase_until[2] == levels.rephase_until[1],
        "rephase: 2 and 3, not 1X");
}

// A told time taken from the estimate although there was one before: every
// frame after is off by what the estimate missed, often against the offset's
// last move. Frames of 2 on a presenter that shows them first in, first out.
void cadence_resync_reanchor_tests() {
    constexpr Nanoseconds kP = 11'111'111;
    for (const std::int64_t away : {-203, 203}) {
        CadenceTimeResync resync{};
        Nanoseconds base = kSecond;
        Nanoseconds told = base;
        Nanoseconds shown = base + 2 * kP;
        std::uint32_t off = 0;
        const auto frame = [&](std::int64_t slip, Nanoseconds apart) {
            const Nanoseconds estimate = base + (2 + slip) * kP + apart;
            base = resync.next_base(base, 2, slip, estimate, kP, told);
            shown += (2 + slip) * kP;
            const std::int64_t with = resync.periods_for(2);
            told = base + with * kP;
            off += xrfg::latency::residual_periods(shown - told, kP) != 0 ? 1U : 0U;
            static_cast<void>(resync.observe(2, told, shown - told, kP, told, with));
        };
        for (int index = 0; index < 500; ++index) {
            frame(0, kP / 2);
        }
        require(resync.periods_for(2) == 2 && resync.moves == 1, "re-anchor: 2 learns its +2");
        off = 0;
        frame(1, kP / 2);
        require(off == 0 && resync.rephase_until[1] == 0,
            "re-anchor: a lost slot alone is carried, no window");
        frame(1, away * kP / 100);
        for (int index = 0; index < 500; ++index) {
            frame(0, kP / 2);
        }
        require(off > 0 && off <= CadenceTimeResync::kConfirmCadence + 1 && resync.held == 0,
            "re-anchor: right again within a dozen frames, was off for " + std::to_string(off));
    }
}

// DCS Control (0062): R114 - a load swapped every 20 s (a square wave), and
// the level's landing with it: 3 between 4 and 5 periods after its told time
// (2 between 3 and 5), a quarter period of jitter, each frame observed two
// frames after it was told. 0061's hysteresis (2 s doubled up to 16 s) moved
// the offset on every phase; 0062's (30 s up to 120 s, counted from the
// level's last frame on time in a confirmed run) moves it in the first two
// phases only (the first settle: from 0 to the one landing, then the other,
// the same way), then never. A genuine persistent shift still moves.
void cadence_resync_level_hold_tests() {
    constexpr Nanoseconds kP = 11'111'111;
    constexpr Nanoseconds kStart = 1'000'000'000;
    constexpr Nanoseconds kPhase = 20 * kSecond;
    constexpr int kPhases = 10;
    struct Sim {
        CadenceTimeResync resync{};
        std::uint32_t frames{};
        Nanoseconds told{kStart};
        std::uint32_t lcg{0x5EED0062U};
        std::vector<std::pair<Nanoseconds, std::int64_t>> in_flight;
        std::vector<std::pair<Nanoseconds, std::int64_t>> moved_at;
    };
    // The level's frames up to `until`, each landing `lands(told)` periods
    // after its told time before any resync.
    const auto run = [&](Sim& sim, Nanoseconds until, const auto& lands) {
        while (sim.told < until) {
            sim.told += sim.frames * kP;
            sim.in_flight.emplace_back(sim.told, sim.resync.periods_for(sim.frames));
            if (sim.in_flight.size() <= 2) {
                continue;
            }
            const auto shown = sim.in_flight.front();
            sim.in_flight.erase(sim.in_flight.begin());
            sim.lcg = sim.lcg * 1664525U + 1013904223U;
            const Nanoseconds jitter =
                (static_cast<Nanoseconds>((sim.lcg >> 8) % 3U) - 1) * kP / 4;
            const Nanoseconds residual = (lands(shown.first) - shown.second) * kP + jitter;
            const std::int64_t moved =
                sim.resync.observe(sim.frames, shown.first, residual, kP, sim.told);
            if (moved != 0) {
                sim.moved_at.emplace_back(shown.first, moved);
            }
        }
    };
    const auto square = [&](Sim& sim, std::int64_t low, std::int64_t high) {
        run(sim, kStart + kPhases * kPhase, [&](Nanoseconds at) {
            return ((at - kStart) / kPhase) % 2 == 0 ? low : high;
        });
    };
    const auto after = [](const Sim& sim, Nanoseconds from) {
        int count = 0;
        for (const auto& move : sim.moved_at) {
            count += move.first >= from ? 1 : 0;
        }
        return count;
    };
    const auto describe = [](const Sim& sim) {
        std::string text;
        for (const auto& move : sim.moved_at) {
            text += " " + std::to_string((move.first - kStart) / kMillisecond) + "ms:" +
                std::to_string(move.second);
        }
        return text;
    };
    const Nanoseconds settled = kStart + 2 * kPhase;
    for (const std::uint32_t frames : {3U, 2U}) {
        const std::size_t level = CadenceTimeResync::level_index(frames);
        const std::int64_t low = frames == 3 ? 4 : 3;
        const std::int64_t high = 5;
        const std::string name = "level " + std::to_string(frames) + ": ";
        Sim old_hold{};
        old_hold.frames = frames;
        old_hold.resync.hysteresis = kCadenceResyncHysteresis0061;
        square(old_hold, low, high);
        Sim hold{};
        hold.frames = frames;
        square(hold, low, high);
        std::cout << "cadence resync, " << name << "20 s square wave " << low << "/" << high
                  << ": 0061 moves" << describe(old_hold) << "; 0062 moves" << describe(hold)
                  << " (hold restarts " << hold.resync.hold_restarts << ")\n";
        require(after(old_hold, settled) >= 4,
            name + "0061's hysteresis follows the square wave (" + describe(old_hold) + ")");
        require(hold.moved_at.size() == 2 && after(hold, settled) == 0 &&
                    hold.resync.periods_for(frames) == high &&
                    hold.resync.level_moves[level] == 2 && hold.resync.hold_restarts >= 3,
            name + "0062: no move after the first settle (" + describe(hold) + ")");

        // A genuine persistent shift against the last move (5 -> low for
        // good): held the hold from its start (30 s), then one move, and
        // none after.
        Sim shift = hold;
        const Nanoseconds shift_at = shift.told;
        run(shift, shift_at + 90 * kSecond, [&](Nanoseconds) { return low; });
        const int shift_moves = after(shift, shift_at);
        const Nanoseconds delay =
            shift_moves > 0 ? shift.moved_at.back().first - shift_at : -1;
        std::cout << "cadence resync, " << name << "persistent shift to " << low
                  << " moved after " << delay / kMillisecond << " ms\n";
        require(shift_moves == 1 && shift.moved_at.back().second == low - high &&
                    delay <= CadenceTimeResync::kReverseHold + kSecond &&
                    shift.resync.periods_for(frames) == low &&
                    shift.resync.level_moves[level] == 3,
            name + "0062: a persistent shift moves once, within the hold (" +
                describe(shift) + ")");
        // The same way as the last move (5 -> 6): unheld, under a second.
        Sim onward = hold;
        const Nanoseconds onward_at = onward.told;
        run(onward, onward_at + 10 * kSecond, [&](Nanoseconds) { return high + 1; });
        require(after(onward, onward_at) == 1 && onward.moved_at.back().second == 1 &&
                    onward.moved_at.back().first - onward_at < kSecond,
            name + "0062: a shift the same way moves at once (" + describe(onward) + ")");
    }
    {
        // 0062's hold shape: 30 s doubled per back-off level up to 120 s, a
        // level off per 240 s.
        CadenceTimeResync resync{};
        const Nanoseconds at = 500 * kSecond;
        resync.backoff[2] = 1;
        resync.backoff_at[2] = at;
        require(resync.reverse_hold(2, at) == 60 * kSecond &&
                    resync.reverse_hold(1, at) == 30 * kSecond,
            "level hold: 60 s at back-off 1, 30 s at 0");
        resync.backoff[2] = 2;
        require(resync.reverse_hold(2, at) == 120 * kSecond &&
                    resync.backoff_level(2, at + 239 * kSecond) == 2 &&
                    resync.backoff_level(2, at + 240 * kSecond) == 1 &&
                    resync.backoff_level(2, at + 480 * kSecond) == 0,
            "level hold: 120 s at back-off 2, a level off per 240 s");
        resync.backoff[2] = 9;
        require(resync.reverse_hold(2, at) == CadenceTimeResync::kMaxReverseHold &&
                    CadenceTimeResync::kMaxReverseHold == 120 * kSecond,
            "level hold: capped at 120 s");
    }
    {
        // The moves per level (adaptive_switch result=14's c bits 32-47).
        CadenceTimeResync resync{};
        Nanoseconds told = kStart;
        const auto feed = [&](std::uint32_t frames, std::uint32_t count, std::int64_t off) {
            std::int64_t moved = 0;
            for (std::uint32_t index = 0; index < count; ++index) {
                told += frames * kP;
                moved += resync.observe(frames, told, off * kP, kP, told);
            }
            return moved;
        };
        const std::uint32_t n = CadenceTimeResync::kConfirmCadence;
        require(feed(2, n, 2) == 2 && feed(3, n, 1) == 1 && feed(3, n, 1) == 1 &&
                    feed(1, CadenceTimeResync::kConfirm, -1) == -1,
            "level moves: the moves");
        require(resync.level_moves[0] == 1 && resync.level_moves[1] == 1 &&
                    resync.level_moves[2] == 2 && resync.moves == 4,
            "level moves: counted per level (" + std::to_string(resync.level_moves[0]) + "/" +
                std::to_string(resync.level_moves[1]) + "/" +
                std::to_string(resync.level_moves[2]) + ")");
    }
}

// DCS Control (0063): the adversarial review's fixes in the cadence model.
void cadence_review_fixes_tests() {
    constexpr Nanoseconds kP = 11'111'111;
    constexpr Nanoseconds kStart = 1'000'000'000;
    const std::uint32_t n = CadenceTimeResync::kConfirmCadence;
    {
        // A level's first judged frame learns the offset it was told with,
        // not what periods_for gives when it is shown: 3 was told 2's 3, and
        // 2 moved to 5 before the 3 frame was shown.
        for (const bool carried : {true, false}) {
            CadenceTimeResync resync{};
            resync.offset[1] = 3;
            resync.learnt[1] = true;
            resync.last_level = 1;
            const std::int64_t told_with = resync.periods_for(3);
            resync.offset[1] = 5; // 2's move, between the 3 frame's wait and its showing
            const std::optional<std::int64_t> passed =
                carried ? std::optional<std::int64_t>(told_with) : std::nullopt;
            require(resync.observe(3, kStart, 0, kP, kStart, passed) == 0 && resync.learnt[2],
                "told with: the first 3 frame judged");
            require(resync.offset[2] == (carried ? 3 : 5),
                "told with: learnt " + std::to_string(resync.offset[2]) +
                    (carried ? ", not the 3 it was told with" : ", 0062's periods_for at the call"));
        }
        // And a move judged from it: ten 3 frames told with 3, shown a
        // period late, while 2 (the level judged last) is at 5: 3 goes to 4.
        CadenceTimeResync resync{};
        resync.offset[1] = 5;
        resync.learnt[1] = true;
        resync.last_level = 1;
        std::int64_t moved = 0;
        Nanoseconds told = kStart;
        for (std::uint32_t index = 0; index < n; ++index) {
            told += 3 * kP;
            moved += resync.observe(3, told, kP, kP, told, 3);
        }
        require(moved == 1 && resync.offset[2] == 4,
            "told with: a 3 frame told with 3 and shown a period late moves 3 to 4 (moved " +
                std::to_string(moved) + ", offset " + std::to_string(resync.offset[2]) + ")");
    }
    {
        // At back-off level 2 (hold 120 s), a shift against the last move that
        // every judged frame since agrees on moves within ~30 s; one whose
        // frames disagree now and then is held the whole 120 s.
        const auto shift_delay = [&](bool unanimous_shift) {
            CadenceTimeResync resync{};
            Nanoseconds told = kStart;
            std::int64_t moved = 0;
            // A real move (+2) starts the hold.
            for (std::uint32_t index = 0; index < n; ++index) {
                told += 3 * kP;
                moved += resync.observe(3, told, 2 * kP, kP, told, resync.periods_for(3));
            }
            require(moved == 2 && resync.last_move_sign[2] == 1, "unanimous: the first move");
            const Nanoseconds hold_start = resync.hold_from[2];
            resync.backoff[2] = 2;
            resync.backoff_at[2] = hold_start;
            require(resync.reverse_hold(2, hold_start) == 120 * kSecond, "unanimous: back-off 2 holds 120 s");
            // Then every frame a period early (every 15th two, if not unanimous).
            std::uint32_t count = 0;
            while (told < hold_start + 200 * kSecond) {
                told += 3 * kP;
                ++count;
                const std::int64_t off = !unanimous_shift && count % 15 == 0 ? -2 : -1;
                if (resync.observe(3, told, off * kP, kP, told, resync.periods_for(3)) != 0) {
                    return told - hold_start;
                }
            }
            return Nanoseconds{-1};
        };
        const Nanoseconds unanimous = shift_delay(true);
        const Nanoseconds mixed = shift_delay(false);
        std::cout << "cadence resync (0063): at back-off 2 a unanimous shift moved after "
                  << unanimous / kMillisecond << " ms, a mixed one after " << mixed / kMillisecond << " ms\n";
        require(unanimous > 0 && unanimous <= CadenceTimeResync::kUnanimousHold + kSecond &&
                    unanimous >= CadenceTimeResync::kUnanimousHold,
            "unanimous: a unanimous shift at back-off 2 is held 30 s, not 120 s");
        require(mixed >= 120 * kSecond && mixed <= 121 * kSecond,
            "unanimous: a shift whose frames disagree keeps the 120 s hold");
    }
    {
        // adaptive_switch result=14's c: the move count saturates (it wrapped).
        const std::uint64_t c = xrfg::latency::resync_record_c(-2, 70000, 300, 300);
        require((c & 0xFFFFFFFFULL) == 0xFFFFFFFEULL && ((c >> 32) & 0xFFFFULL) == 0xFFFFULL &&
                    ((c >> 48) & 0xFFULL) == 0xFFULL && (c >> 56) == 0xFFULL,
            "result=14: fields saturate");
        require(((xrfg::latency::resync_record_c(3, 65536, 1, 2) >> 32) & 0xFFFFULL) == 0xFFFFULL &&
                    ((xrfg::latency::resync_record_c(3, 65535, 1, 2) >> 32) & 0xFFFFULL) == 0xFFFFULL &&
                    ((xrfg::latency::resync_record_c(3, 7, 1, 2) >> 32) & 0xFFFFULL) == 7ULL,
            "result=14: 65,536 moves read 65,535, not 0");
        require(xrfg::latency::resync_record_signed(-1) == 0xFFFFFFFFULL, "result=14: signed field");
    }
    {
        // The display period: 90 Hz to 72 Hz mid-session is taken after 90
        // waits (with the scanout agreeing, or none measured), the throttle's
        // multiples never, a scanout that disagrees never.
        constexpr Nanoseconds k90 = 11'111'111;
        constexpr Nanoseconds k72 = 13'888'889;
        for (const bool measured : {true, false}) {
            xrfg::latency::DisplayPeriodRise rise{};
            std::uint32_t adopted_at = 0;
            Nanoseconds adopted{};
            for (std::uint32_t wait = 1; wait <= 200 && adopted_at == 0; ++wait) {
                const Nanoseconds jitter = (wait % 3) * 1000;
                if (const auto taken = rise.observe(k90, k72 + jitter,
                        measured ? std::optional<Nanoseconds>(k72) : std::nullopt)) {
                    adopted_at = wait;
                    adopted = *taken;
                }
            }
            require(adopted_at == xrfg::latency::DisplayPeriodRise::kWaits &&
                        adopted >= k72 && adopted <= k72 + 2000,
                "display period: 90 -> 72 Hz taken after 90 waits (at " + std::to_string(adopted_at) + ")");
            // The layer's glue on adoption: told time and resync start over.
            CadenceTimeResync resync{};
            resync.offset[1] = 4;
            resync.learnt[1] = true;
            resync.reset();
            require(!resync.learnt[1] && resync.offset[1] == 0, "display period: the resync starts over");
        }
        xrfg::latency::DisplayPeriodRise throttled{};
        bool taken = false;
        const std::array<Nanoseconds, 3> multiples{5 * k90, 2 * k90, 3 * k90};
        for (std::uint32_t wait = 0; wait < 1000; ++wait) {
            taken = taken || throttled.observe(k90, multiples[wait % 3], std::nullopt).has_value();
        }
        require(!taken, "display period: SteamVR's jumping multiples are never taken");
        xrfg::latency::DisplayPeriodRise disagreeing{};
        for (std::uint32_t wait = 0; wait < 1000; ++wait) {
            taken = taken || disagreeing.observe(k90, k72, k90).has_value();
        }
        require(!taken, "display period: a scanout still at 90 Hz keeps it");
        xrfg::latency::DisplayPeriodRise broken{};
        for (std::uint32_t wait = 0; wait < 1000; ++wait) {
            // A normal report every 89 waits starts the run again.
            taken = taken || broken.observe(k90, wait % 89 == 88 ? k90 : k72, std::nullopt).has_value();
        }
        require(!taken, "display period: a run broken before 90 waits is not taken");
    }
    {
        // 0050's epoch: a capture whose wait for the re-presented slot ran
        // out does not capture (nor take a number); the next frame tries the
        // same number again.
        using xrfg::latency::capture_epoch_step;
        using xrfg::latency::capture_slot_reused;
        const std::uint64_t in_flight = 5;
        const std::uint64_t epoch = 6;
        require(capture_slot_reused(in_flight, epoch + 1, 2), "epoch: the next capture would take the slot");
        const auto ran_out = capture_epoch_step(epoch, true);
        require(!ran_out.capture && ran_out.epoch == epoch, "epoch: ran out, no capture, no number taken");
        const auto clear = capture_epoch_step(epoch, false);
        require(clear.capture && clear.epoch == epoch + 1, "epoch: the slot went out, the capture goes ahead");
    }
}

// DCS Control (0078): the first synthetic on a runtime whose xrEndFrame
// waits for its output (GitHub #23). Numbers from the live flight of
// 2026-11-15 at 90 Hz: cadence 3, the output written 13.5-16.7 ms after its
// hand-over, the runtime's call returning 1.3 ms after that and its next
// wait a period late; and the same runtime with two views, returning in
// 0.3 ms before the output was written.
void leader_lead_tests() {
    using xrfg::latency::HandOverBlock;
    using xrfg::latency::LeaderLead;
    using xrfg::latency::leader_lead_release;
    using xrfg::latency::kMillisecond;
    using xrfg::latency::Nanoseconds;
    const Nanoseconds period = 11'111'128;
    {
        // The runtime's own quad views: every hand-over held until written,
        // every one a slot lost. Armed after kLatch of them, not before.
        HandOverBlock block{};
        for (std::uint32_t i = 0; i + 1 < HandOverBlock::kLatch; ++i) {
            require(!block.observe(true, 16 * kMillisecond, true) && !block.latched,
                "hand-over block: not armed before its count");
        }
        require(block.observe(true, 16 * kMillisecond, true) && block.latched,
            "hand-over block: armed on held calls that lost their slots");
        // A held call that kept its slot, or a short one, says nothing.
        require(!block.observe(true, 5 * kMillisecond, false) && block.latched,
            "hand-over block: a held call in its slot changes nothing");
        // One hand-over returned unwritten takes kFreeStep back; the score
        // is at kLatch + 0, so it disarms at once.
        require(block.observe(false, 300'000, false) && !block.latched,
            "hand-over block: a call returned before the output disarms it");
    }
    {
        // The bundled Quad Views on the same runtime: 0.3 ms calls, the
        // output written later, a slot lost now and then for other reasons.
        HandOverBlock block{};
        for (int i = 0; i < 10'000; ++i) {
            const bool slot_lost = i % 400 == 0;
            // One in fifty happens to be written by the time the call is back.
            const bool written = i % 50 == 0;
            require(!block.observe(written, 300'000, slot_lost) && !block.latched,
                "hand-over block: a runtime that does not wait never arms");
        }
        // Nor a long call that lost its slot while the output was unwritten
        // (a stall of the runtime's own).
        for (int i = 0; i < 100; ++i) {
            require(!block.observe(false, 20 * kMillisecond, true),
                "hand-over block: a long call with the output unwritten is not a wait for it");
        }
        // Nor held calls that lose a slot now and then between free ones.
        for (int i = 0; i < 1'000; ++i) {
            block.observe(i % 4 == 0, 12 * kMillisecond, i % 4 == 0);
            require(!block.latched, "hand-over block: mixed evidence does not arm");
        }
    }
    {
        // The release: no lead, the offset as it was.
        auto release = leader_lead_release(0, 6'600'000, period, 3);
        require(release.turns == 0 && release.delay == 6'600'000,
            "lead release: no lead leaves the offset");
        // A lead inside the offset shortens it.
        release = leader_lead_release(4 * kMillisecond, 6'600'000, period, 3);
        require(release.turns == 0 && release.delay == 2'600'000,
            "lead release: a small lead is taken from the offset");
        // The live case: 20 ms at cadence 3 with 6.6 ms of offset is two
        // presenter frames less 8.8 ms.
        release = leader_lead_release(20 * kMillisecond, 6'600'000, period, 3);
        require(release.turns == 2 && release.delay == 2 * period - 13'400'000,
            "lead release: carried into the presenter frames before");
        // The same lead at cadence 2 has one presenter frame to take.
        release = leader_lead_release(20 * kMillisecond, 6'600'000, period, 2);
        require(release.turns == 1 && release.delay == 0,
            "lead release: never the whole of the application frame");
        // 1X has none, and a period not known yet changes nothing.
        release = leader_lead_release(20 * kMillisecond, 6'600'000, period, 1);
        require(release.turns == 0 && release.delay == 6'600'000,
            "lead release: nothing at one presenter frame a frame");
        release = leader_lead_release(20 * kMillisecond, 6'600'000, 0, 3);
        require(release.turns == 0 && release.delay == 6'600'000,
            "lead release: nothing without a period");
        // The moment of the release moves by exactly the lead.
        for (Nanoseconds lead = 0; lead <= 2 * period; lead += 137'000) {
            const auto r = leader_lead_release(lead, 6'600'000, period, 3);
            const Nanoseconds moved =
                6'600'000 - (r.delay - static_cast<Nanoseconds>(r.turns) * period);
            require(moved == lead && r.delay >= 0 && r.delay < period + 6'600'000,
                "lead release: the release moves by the lead");
        }
    }
    {
        // Not armed: nothing, however late.
        LeaderLead lead{};
        for (int i = 0; i < 200; ++i) {
            const auto step = lead.observe(15 * kMillisecond, period, 3, false);
            require(!step.closed && lead.lead == 0, "lead: not armed, no lead");
        }
    }
    {
        // A simulated frame: its first synthetic is written `base` after its
        // hand-over with no lead, less the lead (the release moves the whole
        // frame), with the live flight's spread.
        const auto run = [&](LeaderLead& lead, Nanoseconds base, int frames,
                             std::uint32_t shape, Nanoseconds floor_lateness,
                             int* raises, int* taken_back, Nanoseconds* worst_after) {
            Nanoseconds applied = lead.lead;
            int settle = 0;
            for (int i = 0; i < frames; ++i) {
                const Nanoseconds jitter = ((i * 7919) % 3200 - 1600) * 1000;
                Nanoseconds lateness = base - applied + jitter;
                if (lateness < floor_lateness) {
                    lateness = floor_lateness + jitter;
                }
                const auto step = lead.observe(lateness, period, shape, true);
                if (step.closed && step.reason == LeaderLead::Reason::raised && raises) {
                    ++*raises;
                }
                if (step.closed && step.reason == LeaderLead::Reason::taken_back && taken_back) {
                    ++*taken_back;
                }
                if (step.changed) {
                    applied = lead.lead;
                    settle = 2;
                } else if (settle > 0) {
                    --settle;
                } else if (worst_after != nullptr && i > 120) {
                    *worst_after = std::max(*worst_after, lateness);
                }
            }
        };
        // The live lock: 15 ms late at cadence 3. One window, one raise, and
        // from then on written within 2.5 ms of its hand-over.
        LeaderLead lead{};
        int raises = 0;
        int taken_back = 0;
        Nanoseconds worst = -100 * kMillisecond;
        run(lead, 15 * kMillisecond, 900, 3, -100 * kMillisecond, &raises, &taken_back, &worst);
        require(raises == 1 && taken_back == 0, "lead: one raise settles the live case");
        require(lead.lead >= 14 * kMillisecond && lead.lead <= 18 * kMillisecond,
            "lead: about what the output was late");
        require(worst <= LeaderLead::kRaiseAbove, "lead: written by its hand-over from then on");
        // The scene gets lighter by 12 ms: the lead comes back down, in
        // halves, and never below what keeps the output written in time.
        const Nanoseconds before = lead.lead;
        worst = -100 * kMillisecond;
        run(lead, 3 * kMillisecond, 1'500, 3, -100 * kMillisecond, nullptr, nullptr, &worst);
        require(lead.lead < before - 6 * kMillisecond && lead.lead >= 0,
            "lead: given back when the scene is lighter");
        require(worst <= LeaderLead::kRaiseAbove, "lead: never lowered into lateness");
        // And all the way to zero when nothing is late any more.
        run(lead, -20 * kMillisecond, 3'000, 3, -100 * kMillisecond, nullptr, nullptr, nullptr);
        require(lead.lead == 0, "lead: back to zero with room to spare");
    }
    {
        // Bugfix round (review finding 6): a raise, then a scene change
        // before the window that would judge it. The new scene is heavier:
        // its first synthetic is 5 ms late with the 6 ms of lead in force.
        // That is the new scene's lateness, not the raise having bought
        // nothing: the lead grows by it, and is not taken back and held for
        // ten windows on a comparison with the old scene.
        constexpr Nanoseconds kPeriod = 11'111'111;
        LeaderLead lead{};
        LeaderLead::Step step{};
        for (std::uint32_t index = 0; index < LeaderLead::kWindowFrames; ++index) {
            step = lead.observe(6 * kMillisecond, kPeriod, 3, true);
        }
        require(step.reason == LeaderLead::Reason::raised && lead.lead == 6 * kMillisecond,
            "lead: raised by the first window's lateness");
        lead.scene_changed();
        step = LeaderLead::Step{};
        for (std::uint32_t index = 0;
             index < LeaderLead::kSettleFrames + LeaderLead::kWindowFrames; ++index) {
            step = lead.observe(5 * kMillisecond, kPeriod, 3, true);
        }
        require(step.closed && step.reason == LeaderLead::Reason::raised &&
                lead.lead == 11 * kMillisecond && lead.hold == 0,
            "lead: a scene change does not have the old scene's raise judged on the new one");
    }
    {
        // Lateness the release does not move (the frame is bound by
        // something else): the raise is taken back and not tried again for
        // the hold, which doubles.
        LeaderLead lead{};
        int raises = 0;
        int taken_back = 0;
        for (int i = 0; i < 30 * 45; ++i) {
            const auto step = lead.observe(9 * kMillisecond, period, 3, true);
            if (step.closed && step.reason == LeaderLead::Reason::raised) {
                ++raises;
            }
            if (step.closed && step.reason == LeaderLead::Reason::taken_back) {
                ++taken_back;
                require(lead.lead == 0, "lead: a raise that bought nothing is taken back");
            }
        }
        // 45 windows less the settling frames: raise, take back, hold 10,
        // raise, take back, hold 20: two raises, at most three.
        require(raises >= 2 && raises <= 3 && taken_back >= 2 && taken_back == raises - (lead.raise_step > 0 ? 1 : 0),
            "lead: raises that buy nothing back off");
    }
    {
        // The ceiling: every presenter frame of the application frame but
        // one. 30 ms late at cadence 2's shape cannot be led past a period.
        LeaderLead lead{};
        for (int i = 0; i < 300; ++i) {
            lead.observe(30 * kMillisecond, period, 2, true);
            require(lead.lead <= period, "lead: never past its ceiling");
        }
        require(LeaderLead::ceiling(period, 3) == 2 * period &&
                LeaderLead::ceiling(period, 2) == period &&
                LeaderLead::ceiling(period, 1) == 0,
            "lead: the ceiling by shape");
        // Disarmed: back to zero at once, reported once.
        LeaderLead armed{};
        for (int i = 0; i < 40; ++i) {
            armed.observe(15 * kMillisecond, period, 3, true);
        }
        require(armed.lead > 0, "lead: raised before the disarm");
        const auto off = armed.observe(0, 0, 0, false);
        require(off.closed && off.changed && off.reason == LeaderLead::Reason::disarmed &&
                armed.lead == 0,
            "lead: disarmed, back to zero");
        require(!armed.observe(0, 0, 0, false).closed, "lead: the disarm is reported once");
    }
    {
        // One slow frame a window (a hitch) moves nothing: the judgment is
        // on the second-highest.
        LeaderLead lead{};
        for (int i = 0; i < 600; ++i) {
            lead.observe(i % 30 == 7 ? 25 * kMillisecond : -1 * kMillisecond, period, 3, true);
        }
        require(lead.lead == 0, "lead: one late frame a window raises nothing");
    }
}

// DCS Control (0078): the loop closed, on a model of the layer's pacing in
// 2X's shape at the shallow depth. Nothing here is the layer's code but the
// three pieces under test (HandOverBlock, LeaderLead, leader_lead_release);
// the rest restates, in steps of 50 us, what the live flight of 2026-11-15
// measured and what openxr_layer.cpp does around them:
//   the runtime    its wait returns on a grid of display periods, at the
//                  next point after it is called; its xrEndFrame takes
//                  0.3 ms, or - a runtime that waits - returns 1.3 ms after
//                  the submission's output is written
//   the presenter  one submission a wait, first in first out, 0.3 ms after
//                  the wait returns, or when the application queues one
//   the application  `cpu` from its release to its xrEndFrame; its rendering
//                  is done on the GPU `gpu` later and synthesis `synth`
//                  after that; admitted once only one submission is
//                  outstanding; then held until the presenter has run its
//                  frame's count since the last release, less the lead's
//                  turns, plus the delay - or at once when the presenter has
//                  nothing left queued (presenter_starved)
// With the flight's numbers (90 Hz, cadence 3, 8 ms of CPU, 14.7 ms of
// rendering, 7.2 ms of synthesis, a release offset of 6.6 ms) the model
// without the lead reproduces the lock - four periods a frame, the first
// synthetic written about 14 ms after its hand-over, a slot lost every
// frame - which is what makes its answer with the lead worth having.
struct LeadModelResult {
    double early_periods{};   // mean periods per frame, 0.3-1.0 s
    double late_periods{};    // mean periods per frame, the last 5 s
    int late_lost{};          // slots lost in the last 5 s
    double early_lateness_ms{}; // mean first-synthetic lateness, 0.3-1.0 s
    double late_lateness_ms{};  // worst in the last 5 s
    bool latched{};
    bool ever_latched{};
    xrfg::latency::Nanoseconds lead{};
    int raises{};
};

LeadModelResult run_lead_model(
    std::uint32_t frames,
    xrfg::latency::Nanoseconds cpu,
    xrfg::latency::Nanoseconds gpu,
    xrfg::latency::Nanoseconds synth,
    bool runtime_waits,
    bool lead_enabled,
    xrfg::latency::Nanoseconds lighter_after = 0,
    xrfg::latency::Nanoseconds lighter_gpu = 0) {
    using xrfg::latency::Nanoseconds;
    using xrfg::latency::kMillisecond;
    using xrfg::latency::kSecond;
    const Nanoseconds period = 11'111'128;
    const Nanoseconds offset = 6'600'000;
    const Nanoseconds step_ns = 50'000;
    const Nanoseconds total = 20 * kSecond;
    struct Submission {
        bool synthetic{};
        bool leader{};
        Nanoseconds written{};
    };
    std::deque<Submission> queue;
    int in_flight = 0;
    std::uint64_t serial = 0;
    std::uint64_t served = 0;
    xrfg::latency::HandOverBlock block{};
    xrfg::latency::LeaderLead lead{};
    LeadModelResult result{};

    enum class Presenter { waiting, ready, ending } presenter = Presenter::ready;
    Nanoseconds presenter_until = 0;
    Nanoseconds ready_at = 0;
    Nanoseconds wait_returned = 0;
    Nanoseconds previous_wait_returned = -1;
    Nanoseconds handed = 0;
    Submission current{};
    bool leader_unwritten = false;
    bool evidence_pending = false;
    bool evidence_written = false;
    Nanoseconds evidence_call = 0;

    enum class Application { cpu, admission, capacity, hold, delay } application = Application::cpu;
    Nanoseconds application_until = cpu;
    Nanoseconds gpu_free = 0;
    Nanoseconds render_done = 0;
    xrfg::latency::LeaderLeadRelease release{0, offset};
    // The phase the flight ran in: the application is released while the
    // real frame before its own is still queued (its xrEndFrame came 3.8 ms
    // after that frame was taken, its first synthetic went out the slot
    // after). The hold keeps whatever phase it is given - it counts
    // presenter frames from the last release - so the model is put there
    // once: a first real frame already queued (the prime), and one
    // presenter frame the first hold does not wait for.
    std::uint64_t phase_credit = 1;
    queue.push_back(Submission{false, false, 0});

    std::vector<Nanoseconds> real_pops;
    std::vector<Nanoseconds> lost_at;
    double early_lateness = 0.0;
    int early_lateness_count = 0;
    double late_lateness = -1.0e9;

    for (Nanoseconds now = 0; now < total; now += step_ns) {
        const Nanoseconds gpu_now = lighter_after != 0 && now >= lighter_after ? lighter_gpu : gpu;
        // The presenter.
        if (presenter == Presenter::waiting && now >= presenter_until) {
            wait_returned = presenter_until;
            ++serial;
            const bool slot_lost = previous_wait_returned >= 0 &&
                wait_returned - previous_wait_returned > period * 3 / 2;
            if (slot_lost) {
                lost_at.push_back(wait_returned);
            }
            if (evidence_pending) {
                evidence_pending = false;
                block.observe(evidence_written, evidence_call, slot_lost);
                result.ever_latched = result.ever_latched || block.latched;
            }
            previous_wait_returned = wait_returned;
            ready_at = wait_returned + 300'000;
            presenter = Presenter::ready;
        }
        if (presenter == Presenter::ready && now >= ready_at && !queue.empty()) {
            current = queue.front();
            queue.pop_front();
            in_flight = 1;
            handed = now;
            leader_unwritten = current.leader && current.written > now;
            if (current.leader) {
                const Nanoseconds lateness = current.written - handed;
                if (now >= 300 * kMillisecond && now < kSecond) {
                    early_lateness += static_cast<double>(lateness) / 1.0e6;
                    ++early_lateness_count;
                }
                if (now >= total - 5 * kSecond) {
                    late_lateness = std::max(late_lateness, static_cast<double>(lateness) / 1.0e6);
                }
                if (lead_enabled) {
                    if (block.latched) {
                        const auto step = lead.observe(lateness, period, frames, true);
                        if (step.closed && step.reason == xrfg::latency::LeaderLead::Reason::raised) {
                            ++result.raises;
                        }
                    } else if (lead.lead != 0) {
                        static_cast<void>(lead.observe(0, 0, 0, false));
                    }
                }
            }
            if (!current.synthetic) {
                real_pops.push_back(now);
            }
            presenter_until = runtime_waits
                ? std::max(now, current.written) + 1'300'000
                : now + 300'000;
            presenter = Presenter::ending;
        }
        if (presenter == Presenter::ending && now >= presenter_until) {
            in_flight = 0;
            if (leader_unwritten) {
                evidence_pending = true;
                evidence_written = current.written <= now;
                evidence_call = now - handed;
            }
            presenter_until = (now / period + 1) * period;
            presenter = Presenter::waiting;
        }
        // The application.
        const std::size_t outstanding = queue.size() + static_cast<std::size_t>(in_flight);
        if (application == Application::cpu && now >= application_until) {
            render_done = std::max(gpu_free, now) + gpu_now;
            gpu_free = render_done;
            application = Application::admission;
        }
        if (application == Application::admission && outstanding <= 1) {
            const Nanoseconds written = std::max(render_done, now) + synth;
            gpu_free = std::max(gpu_free, written);
            queue.push_back(Submission{true, true, written});
            if (frames >= 3) {
                queue.push_back(Submission{true, false, written});
            }
            queue.push_back(Submission{false, false, 0});
            application = Application::capacity;
        } else if (application == Application::capacity &&
                   queue.size() + static_cast<std::size_t>(in_flight) <= frames) {
            release = lead_enabled && block.latched && lead.lead > 0
                ? xrfg::latency::leader_lead_release(lead.lead, offset, period, frames)
                : xrfg::latency::LeaderLeadRelease{0, offset};
            application = Application::hold;
        }
        if (application == Application::hold &&
            (serial + release.turns + phase_credit >= served + frames || queue.empty())) {
            served = serial + release.turns;
            phase_credit = 0;
            application_until = now + release.delay;
            application = Application::delay;
        }
        if (application == Application::delay && now >= application_until) {
            application_until = now + cpu;
            application = Application::cpu;
        }
    }
    const auto mean_periods = [&](Nanoseconds from, Nanoseconds to) {
        Nanoseconds first = -1;
        Nanoseconds last = -1;
        int count = 0;
        for (const Nanoseconds at : real_pops) {
            if (at < from || at >= to) {
                continue;
            }
            if (first < 0) {
                first = at;
            }
            last = at;
            ++count;
        }
        return count > 1
            ? static_cast<double>(last - first) / static_cast<double>(count - 1) /
                  static_cast<double>(period)
            : 0.0;
    };
    result.early_periods = mean_periods(300 * kMillisecond, kSecond);
    result.late_periods = mean_periods(total - 5 * kSecond, total);
    for (const Nanoseconds at : lost_at) {
        result.late_lost += at >= total - 5 * kSecond ? 1 : 0;
    }
    result.early_lateness_ms = early_lateness_count != 0
        ? early_lateness / early_lateness_count
        : 0.0;
    result.late_lateness_ms = late_lateness;
    result.latched = block.latched;
    result.lead = lead.lead;
    return result;
}

void leader_lead_model_tests() {
    using xrfg::latency::kMillisecond;
    using xrfg::latency::kSecond;
    const auto near = [](double value, double target, double tolerance) {
        return std::abs(value - target) <= tolerance;
    };
    const auto describe = [](const LeadModelResult& r) {
        return " (early " + std::to_string(r.early_periods) + " periods/frame, late " +
            std::to_string(r.late_periods) + ", lost " + std::to_string(r.late_lost) +
            ", early lateness " + std::to_string(r.early_lateness_ms) + " ms, late lateness " +
            std::to_string(r.late_lateness_ms) + " ms, lead " +
            std::to_string(static_cast<double>(r.lead) / 1.0e6) + " ms, raises " +
            std::to_string(r.raises) + ")";
    };
    // The flight's lock, without the lead: four periods a frame for good,
    // the first synthetic about 14 ms late, a slot lost every frame.
    {
        const auto r = run_lead_model(3, 8 * kMillisecond, 14'700'000, 7'200'000, true, false);
        std::cout << "lead model, cadence 3, a runtime that waits, no lead:" << describe(r) << '\n';
        require(near(r.early_periods, 4.0, 0.05) && near(r.late_periods, 4.0, 0.05),
            "lead model: the lock is four periods a frame" + describe(r));
        require(r.early_lateness_ms > 12.0 && r.early_lateness_ms < 17.0,
            "lead model: the lock's lateness is the flight's" + describe(r));
        require(r.late_lost > 100, "lead model: the lock loses a slot a frame" + describe(r));
    }
    // With it: the same first second, then three periods a frame, no slot
    // lost, the first synthetic written by its hand-over.
    {
        const auto r = run_lead_model(3, 8 * kMillisecond, 14'700'000, 7'200'000, true, true);
        std::cout << "lead model, cadence 3, a runtime that waits, with the lead:" << describe(r) << '\n';
        require(near(r.early_periods, 4.0, 0.3),
            "lead model: locked until the lead arms" + describe(r));
        require(r.latched && r.lead > 10 * kMillisecond && r.lead <= 2 * 11'111'128,
            "lead model: armed, a lead of about the lateness" + describe(r));
        require(near(r.late_periods, 3.0, 0.02) && r.late_lost == 0,
            "lead model: three periods a frame, no slot lost" + describe(r));
        require(r.late_lateness_ms <= 2.6,
            "lead model: written by its hand-over" + describe(r));
        require(r.raises >= 1 && r.raises <= 3, "lead model: settles in a few steps" + describe(r));
    }
    // The same application on a runtime that does not wait (the bundled
    // Quad Views): three periods a frame as it always was, never armed.
    {
        const auto with = run_lead_model(3, 8 * kMillisecond, 14'700'000, 7'200'000, false, true);
        const auto without = run_lead_model(3, 8 * kMillisecond, 14'700'000, 7'200'000, false, false);
        std::cout << "lead model, cadence 3, a runtime that does not wait:" << describe(with) << '\n';
        require(!with.ever_latched && with.lead == 0,
            "lead model: never armed on a runtime that does not wait" + describe(with));
        require(with.late_periods == without.late_periods &&
                with.early_periods == without.early_periods &&
                with.late_lateness_ms == without.late_lateness_ms,
            "lead model: nothing changes on a runtime that does not wait" + describe(with));
        require(near(with.late_periods, 3.0, 0.02), "lead model: three periods there" + describe(with));
    }
    // Cadence 2 on the waiting runtime, a frame that fits two periods with
    // room (12 ms of rendering): about every other slot lost without the
    // lead - the fixed 2X flight's 36 fps was 2.5 periods a frame - and two
    // periods a frame with it.
    {
        const auto without = run_lead_model(2, 7 * kMillisecond, 12 * kMillisecond, 7'200'000, true, false);
        const auto with = run_lead_model(2, 7 * kMillisecond, 12 * kMillisecond, 7'200'000, true, true);
        std::cout << "lead model, cadence 2, a runtime that waits, no lead:" << describe(without) << '\n';
        std::cout << "lead model, cadence 2, a runtime that waits, with the lead:" << describe(with) << '\n';
        require(without.late_periods > 2.4, "lead model: 2X loses slots without the lead" + describe(without));
        require(near(with.late_periods, 2.0, 0.02) && with.late_lost == 0,
            "lead model: 2X holds two periods a frame with it" + describe(with));
    }
    // The scene gets lighter (rendering 14.7 -> 3 ms after 8 s): the lead
    // comes down and the frame stays at three periods with no slot lost.
    {
        const auto r = run_lead_model(3, 8 * kMillisecond, 14'700'000, 7'200'000, true, true,
            8 * kSecond, 3 * kMillisecond);
        std::cout << "lead model, cadence 3, lighter after 8 s:" << describe(r) << '\n';
        require(r.lead < 9 * kMillisecond, "lead model: the lead comes down with the load" + describe(r));
        require(near(r.late_periods, 3.0, 0.02) && r.late_lost == 0,
            "lead model: and the cadence holds" + describe(r));
    }
}

// ---------------------------------------------------------------------------
// DCS Control (0079): adaptive cadence answering for its missed slots
// (GitHub #23): CadenceConfig::three_accountable, cadence_leader_missed and
// ReleaseRephase.

constexpr Nanoseconds kAccountLight = 12 * kMillisecond;   // 54% of two periods
constexpr Nanoseconds kAccountBetween = 20 * kMillisecond; // over 85%, under 95%
constexpr Nanoseconds kAccountHeavy = 25 * kMillisecond;   // over 95% of 22.2 ms

struct AccountableRun {
    std::uint32_t final_level{};
    std::uint32_t changes{};
    // The second half of the run: frames, those of cadence 3, changes.
    std::uint32_t frames_last{};
    std::uint32_t three_last{};
    std::uint32_t changes_last{};
    std::uint32_t no_gain{};
    std::uint32_t lifted{};
    std::uint32_t max_run_required{};
    bool miss_hold{};
    // Each decision: the level, the run a return needs, the event.
    std::vector<std::uint32_t> trace;
};

// CadenceSim over `duration` with the application's work (CPU and GPU the
// same, too much for 1X) from `work(index, since the start)` and the slots
// each frame missed from `missed(level, index, since the start)`.
template <typename Work, typename Missed>
AccountableRun run_accountable(
    CadenceConfig config, Nanoseconds duration, Work work, Missed missed) {
    CadenceSim sim(config);
    AccountableRun run{};
    const Nanoseconds end = sim.now + duration;
    const Nanoseconds half = sim.now + duration / 2;
    std::uint64_t index = 0;
    while (sim.now < end) {
        const std::uint32_t level = sim.controller.level();
        // When this frame ends (CadenceSim::frame advances by the same).
        const Nanoseconds at = sim.now + kPeriod * level;
        const std::uint32_t count = missed(level, index, at - sim.started);
        if (count != 0) {
            sim.controller.add_late(at, count);
        }
        const Nanoseconds cost = work(index, at - sim.started);
        const CadenceStep step = sim.frame(cost, cost);
        run.max_run_required = std::max(run.max_run_required, step.run_required);
        run.no_gain += step.event == CadenceEvent::three_left_no_gain ? 1U : 0U;
        run.lifted += step.event == CadenceEvent::miss_hold_lifted ? 1U : 0U;
        if (sim.now > half) {
            ++run.frames_last;
            run.three_last += step.level == 3 ? 1U : 0U;
            run.changes_last += step.level != step.previous ? 1U : 0U;
        }
        run.trace.push_back(step.level * 100'000U + step.run_required * 10U +
            static_cast<std::uint32_t>(step.event));
        ++index;
    }
    run.final_level = sim.controller.level();
    run.changes = sim.changes;
    run.miss_hold = sim.controller.miss_hold();
    return run;
}

std::string describe_accountable(const AccountableRun& run) {
    return " (level " + std::to_string(run.final_level) + ", changes " +
        std::to_string(run.changes) + ", in the second half " +
        std::to_string(run.changes_last) + ", frames of 3 there " +
        std::to_string(run.three_last) + " of " + std::to_string(run.frames_last) +
        ", no-gain returns " + std::to_string(run.no_gain) + ", holds lifted " +
        std::to_string(run.lifted) + ", longest run required " +
        std::to_string(run.max_run_required) + ", hold " +
        std::to_string(run.miss_hold ? 1 : 0) + ")";
}

// ---------------------------------------------------------------------------
// DCS Control (0098): CadenceConfig::three_exit_learned (`[ofxr]
// cadence_3x_exit`). The user's flight of 2026-11-23 16:50 replayed: the
// view reads 16.5 ms of work at 2 and 20.7 ms at 3 (CPU and GPU alike), two
// missed-slot episodes send 2 to 3, and every return to 2 brings the switch's
// own late frames (0, 120 and 240 ms after it).

struct ExitRun {
    std::uint32_t frames_last{};
    std::uint32_t three_last{};
    std::uint32_t returns{};
    std::uint32_t ups{};
    std::uint32_t final_level{};
    Nanoseconds excess{-1};
};

// `work(level)`: the frame's work at that level. `first_misses`: the frame
// indices (from the start) whose end misses a slot. `return_misses`: offsets
// after each 3 -> 2 at which a frame misses.
template <typename Work>
ExitRun run_exit(bool learned, Nanoseconds duration, Work work,
    std::vector<std::uint64_t> first_misses, std::vector<Nanoseconds> return_misses,
    CadencePreference preference = CadencePreference::balanced) {
    CadenceConfig config = cadence_config_for(preference);
    CadenceSim sim(config);
    sim.controller.set_three_exit_learned(learned);
    ExitRun run{};
    const Nanoseconds end = sim.now + duration;
    const Nanoseconds half = sim.now + duration / 2;
    Nanoseconds returned_at = -1;
    std::size_t return_next = 0;
    std::uint64_t index = 0;
    while (sim.now < end) {
        const std::uint32_t level = sim.controller.level();
        const Nanoseconds at = sim.now + kPeriod * level;
        bool miss = std::find(first_misses.begin(), first_misses.end(), index) != first_misses.end();
        if (returned_at >= 0 && return_next < return_misses.size() &&
            at - returned_at >= return_misses[return_next]) {
            miss = true;
            ++return_next;
        }
        if (miss) {
            sim.controller.add_late(at, 1);
        }
        const Nanoseconds cost = work(level);
        const CadenceStep step = sim.frame(cost, cost);
        if (step.previous == 3 && step.level == 2) {
            ++run.returns;
            returned_at = sim.now;
            return_next = 0;
        }
        run.ups += step.previous == 2 && step.level == 3 ? 1U : 0U;
        if (sim.now > half) {
            ++run.frames_last;
            run.three_last += step.level == 3 ? 1U : 0U;
        }
        ++index;
    }
    run.final_level = sim.controller.level();
    run.excess = sim.controller.three_excess();
    return run;
}

std::string describe_exit(const ExitRun& run) {
    return " (level " + std::to_string(run.final_level) + ", ups " + std::to_string(run.ups) +
        ", returns " + std::to_string(run.returns) + ", frames of 3 in the second half " +
        std::to_string(run.three_last) + " of " + std::to_string(run.frames_last) +
        ", excess " + std::to_string(run.excess) + " ns)";
}

void cadence_3x_exit_tests() {
    require(!CadenceConfig{}.three_exit_learned &&
            !cadence_config_for(CadencePreference::balanced).three_exit_learned &&
            !cadence_config_for(CadencePreference::rate).three_exit_learned,
        "3x exit: off in every configuration until the caller turns it on");
    static constexpr Nanoseconds kAtTwo = 16'500'000;
    static constexpr Nanoseconds kAtThree = 20'700'000;
    const auto flight = [](std::uint32_t level) { return level == 3 ? kAtThree : kAtTwo; };
    // Two episodes 150 ms apart, after 3 s at 2 (135 frames of 22.2 ms).
    const std::vector<std::uint64_t> burst{135, 142};
    const std::vector<Nanoseconds> own{0, 120 * kMillisecond, 240 * kMillisecond};

    for (const CadencePreference preference : {CadencePreference::balanced, CadencePreference::rate}) {
        const std::string name = " [preference " + std::to_string(static_cast<std::uint32_t>(preference)) + "]";
        // (a) The 16:50 flight, rule 0: 3 for good (20.7 ms never meets 18.9).
        {
            const auto r = run_exit(false, 60 * kSecond, flight, burst, own, preference);
            std::cout << "3x exit, 16:50 replay, cadence_3x_exit=0" << name << ":" << describe_exit(r) << '\n';
            require(r.ups == 1 && r.returns == 0 && r.final_level == 3 && r.three_last == r.frames_last,
                "3x exit: the old rule never leaves 3" + name + describe_exit(r));
        }
        // (b) Rule 1: the excess (4.2 ms, capped at 4) is measured, 2 comes
        // back, the switch's own late frames do not send it up again.
        {
            const auto r = run_exit(true, 60 * kSecond, flight, burst, own, preference);
            std::cout << "3x exit, 16:50 replay, cadence_3x_exit=1" << name << ":" << describe_exit(r) << '\n';
            require(r.excess == 4 * kMillisecond,
                "3x exit: the excess measured and capped" + name + describe_exit(r));
            require(r.ups == 1 && r.returns == 1 && r.final_level == 2 && r.three_last == 0,
                "3x exit: back at 2 and it stays" + name + describe_exit(r));
        }
        // (c) Rule 1, work that does need 3 (25 ms at 2, 27 at 3): it goes up
        // on the work and stays.
        {
            const auto heavy = [](std::uint32_t level) { return level == 3 ? 27 * kMillisecond : 25 * kMillisecond; };
            const auto r = run_exit(true, 30 * kSecond, heavy, {}, own, preference);
            std::cout << "3x exit, heavy, cadence_3x_exit=1" << name << ":" << describe_exit(r) << '\n';
            require(r.ups == 1 && r.returns == 0 && r.final_level == 3 && r.excess == 2 * kMillisecond,
                "3x exit: work that needs 3 keeps it" + name + describe_exit(r));
        }
        // (d) Up on misses without the work at 2 behind them (no sample the
        // controller takes at 2: -1): no excess, the plain limit (0.90 of two
        // periods, 20.0 ms) lets 19.5 ms go back to 2; the old rule keeps 3.
        {
            const auto plain = [](std::uint32_t level) -> Nanoseconds { return level == 3 ? 19'500'000 : -1; };
            const std::vector<std::uint64_t> early{0, 6};
            const auto off = run_exit(false, 30 * kSecond, plain, early, {}, preference);
            const auto on = run_exit(true, 30 * kSecond, plain, early, {}, preference);
            std::cout << "3x exit, unmeasured, 0 / 1" << name << ":" << describe_exit(off) << describe_exit(on) << '\n';
            require(off.ups == 1 && off.returns == 0 && off.final_level == 3,
                "3x exit: unmeasured, the old rule keeps 3" + name + describe_exit(off));
            require(on.ups == 1 && on.returns == 1 && on.final_level == 2 && on.excess < 0,
                "3x exit: unmeasured, the plain limit returns" + name + describe_exit(on));
        }
        // (e) Rule 1: misses after the settle still count: two episodes 400
        // and 550 ms after the return send 2 back to 3.
        {
            const std::vector<Nanoseconds> late_after{400 * kMillisecond, 550 * kMillisecond};
            const auto r = run_exit(true, 30 * kSecond, flight, burst, late_after, preference);
            std::cout << "3x exit, misses after the settle" << name << ":" << describe_exit(r) << '\n';
            require(r.ups >= 2 && r.returns >= 1,
                "3x exit: misses past the settle still go to 3" + name + describe_exit(r));
        }
    }
}

// DCS Control (0102): 0098's settle after a 3 -> 2 (missed slots in its first
// two_settle_after_three not counted) belongs to that 2 only. 3 -> 2 -> 1X ->
// 2: the 2 that 1X leaves for counts its missed slots from the start, as
// before 0098 (the flag stayed set through 1X and hid them for 300 ms).
void cadence_3x_exit_after_one_tests() {
    CadenceSim sim(cadence_config_for(CadencePreference::steady));
    sim.controller.set_three_exit_learned(true);
    constexpr Nanoseconds kHeavy = 24 * kMillisecond;
    constexpr Nanoseconds kLight = 6 * kMillisecond;
    bool up = false, down = false, one = false;
    for (int index = 0; index < 200 && !up; ++index) {
        up = sim.frame(kHeavy, kHeavy).level == 3;
    }
    for (int index = 0; index < 400 && !down; ++index) {
        const CadenceStep step = sim.frame(kLight, kLight);
        down = step.previous == 3 && step.level == 2;
    }
    for (int index = 0; index < 1000 && !one; ++index) {
        one = sim.frame(kLight, kLight).event == CadenceEvent::one_entered;
    }
    require(up && down && one, "3x exit after 1X: 3, back to 2, then 1X");
    // Past 1X's grace, two missed-slot episodes leave it for 2.
    for (int index = 0; index < 100; ++index) { // a second at 1X: past its grace
        sim.frame(kLight, kLight);
    }
    bool left = false;
    for (int index = 0; index < 30 && !left; ++index) {
        sim.controller.add_late(sim.now + kPeriod, 1);
        left = sim.frame(kLight, kLight).event == CadenceEvent::one_left_late;
        for (int gap = 0; gap < 12 && !left; ++gap) {
            left = sim.frame(kLight, kLight).event == CadenceEvent::one_left_late;
        }
    }
    require(left && sim.controller.level() == 2, "3x exit after 1X: 1X left on missed slots");
    // Two episodes 130 ms apart, both within 300 ms of the return to 2.
    const Nanoseconds returned = sim.now;
    std::uint32_t level = 2;
    for (int index = 0; index < 12 && level == 2; ++index) {
        if (index == 1 || index == 7) {
            sim.controller.add_late(sim.now + kPeriod * 2, 1);
        }
        level = sim.frame(kLight, kLight).level;
    }
    std::cout << "3x exit after 1X: level " << level << " "
              << (sim.now - returned) / kMillisecond << " ms after the return to 2\n";
    require(level == 3 && sim.now - returned < 300 * kMillisecond,
        "3x exit after 1X: missed slots count from the start of a 2 that 1X left for");
}

void cadence_accountable_tests() {
    const auto light = [](std::uint64_t, Nanoseconds) { return kAccountLight; };
    const auto between = [](std::uint64_t, Nanoseconds) { return kAccountBetween; };
    const auto heavy = [](std::uint64_t, Nanoseconds) { return kAccountHeavy; };
    const auto none = [](std::uint32_t, std::uint64_t, Nanoseconds) { return 0U; };
    const auto every = [](std::uint32_t, std::uint64_t, Nanoseconds) { return 1U; };
    const auto at_two = [](std::uint32_t level, std::uint64_t, Nanoseconds) {
        return level == 2 ? 1U : 0U;
    };
    require(!CadenceConfig{}.three_accountable &&
            !cadence_config_for(CadencePreference::balanced).three_accountable &&
            !cadence_config_for(CadencePreference::rate).three_accountable,
        "accountable: off in every configuration until the caller turns it on");

    for (const CadencePreference preference :
         {CadencePreference::steady, CadencePreference::balanced, CadencePreference::rate}) {
        const CadenceConfig off = cadence_config_for(preference);
        CadenceConfig on = off;
        on.three_accountable = true;
        const std::string name = " [preference " +
            std::to_string(static_cast<std::uint32_t>(preference)) + "]";

        // (a) Light frames whose first synthetic misses its slot on every
        // frame, at 3 as at 2 (the release a slot off): 3 is tried, found no
        // better, left for 2 and not taken again.
        {
            const auto r = run_accountable(on, 120 * kSecond, light, every);
            std::cout << "accountable, light, a missed slot every frame, on" << name << ":"
                      << describe_accountable(r) << '\n';
            require(r.final_level == 2 && r.miss_hold,
                "accountable: back at 2 with the hold" + name + describe_accountable(r));
            require(r.no_gain == 1,
                "accountable: one no-gain return" + name + describe_accountable(r));
            require(r.changes <= 6 && r.changes_last == 0 && r.three_last == 0,
                "accountable: and 2 stays" + name + describe_accountable(r));
            require(r.max_run_required <= 40,
                "accountable: the run never grows long" + name + describe_accountable(r));
        }
        // (d) The same with the key off: the old behaviour, 3 for 640
        // decisions at a time.
        {
            const auto r = run_accountable(off, 120 * kSecond, light, every);
            std::cout << "accountable, light, a missed slot every frame, off" << name << ":"
                      << describe_accountable(r) << '\n';
            require(r.no_gain == 0 && r.lifted == 0 && !r.miss_hold,
                "accountable off: no new event" + name + describe_accountable(r));
            require(r.max_run_required == 640,
                "accountable off: the run doubles to 640" + name + describe_accountable(r));
            require(r.three_last * 10 >= r.frames_last * 9,
                "accountable off: 3 nearly all the time" + name + describe_accountable(r));
        }
        // (c) Work that needs 3: taken and kept, with missed slots or
        // without; and work between the two thresholds entered on missed
        // slots is kept too (it does not fit 2).
        {
            const auto quiet = run_accountable(on, 60 * kSecond, heavy, none);
            const auto missing = run_accountable(on, 60 * kSecond, heavy, every);
            const auto middle = run_accountable(on, 60 * kSecond, between, every);
            for (const AccountableRun* r : {&quiet, &missing, &middle}) {
                require(r->final_level == 3 && r->three_last == r->frames_last &&
                        r->changes == 1 && r->no_gain == 0 && !r->miss_hold,
                    "accountable: heavy work goes to 3 and stays" + name +
                        describe_accountable(*r));
            }
            // And decision for decision what the key off decides.
            require(quiet.trace == run_accountable(off, 60 * kSecond, heavy, none).trace &&
                    missing.trace == run_accountable(off, 60 * kSecond, heavy, every).trace &&
                    middle.trace == run_accountable(off, 60 * kSecond, between, every).trace,
                "accountable: heavy work is decided as before" + name);
        }
        // A 3 that cures the missed slots (none at 3) is kept by the run and
        // its doubling exactly as before; and without missed slots nothing
        // differs either.
        {
            const auto cured_on = run_accountable(on, 120 * kSecond, light, at_two);
            const auto cured_off = run_accountable(off, 120 * kSecond, light, at_two);
            require(cured_on.trace == cured_off.trace && cured_on.no_gain == 0 &&
                    !cured_on.miss_hold && cured_on.max_run_required == 640,
                "accountable: a 3 that cures the misses is as before" + name +
                    describe_accountable(cured_on));
            const auto healthy_on = run_accountable(on, 60 * kSecond, light, none);
            const auto healthy_off = run_accountable(off, 60 * kSecond, light, none);
            require(healthy_on.trace == healthy_off.trace && healthy_on.changes == 0 &&
                    healthy_on.final_level == 2,
                "accountable: a healthy 2 is as before" + name +
                    describe_accountable(healthy_on));
        }
        // Light enough for 1X, no missed slots: 1X is entered and kept,
        // decision for decision as with the key off.
        {
            CadenceSim with(on);
            CadenceSim without(off);
            for (int index = 0; index < 3000; ++index) {
                const CadenceStep a = with.frame(kOneCpu, kOneGpu, kOneSynthesis);
                const CadenceStep b = without.frame(kOneCpu, kOneGpu, kOneSynthesis);
                require(a.level == b.level && a.event == b.event &&
                        a.run_required == b.run_required && !a.miss_hold,
                    "accountable: 1X is decided as before" + name);
            }
            require(with.controller.level() == 1, "accountable: and 1X is reached" + name);
        }
        // The hold ends when the work itself asks for 3 (over up_fraction),
        // and missed slots count again after it: light and missing (held at
        // 2), heavy for ten seconds (3, the hold lifted), light and missing
        // again (3 once more, found no better again, 2 with the hold).
        {
            const auto rising = [](std::uint64_t, Nanoseconds at) {
                return at >= 20 * kSecond && at < 30 * kSecond ? kAccountHeavy
                                                               : kAccountLight;
            };
            const auto r = run_accountable(on, 60 * kSecond, rising, every);
            std::cout << "accountable, light / heavy / light, a missed slot every frame"
                      << name << ":" << describe_accountable(r) << '\n';
            require(r.lifted == 1 && r.no_gain == 2,
                "accountable: the work lifts the hold, once" + name + describe_accountable(r));
            require(r.final_level == 2 && r.miss_hold && r.changes_last <= 6,
                "accountable: and 2 is held again after it" + name + describe_accountable(r));
        }
        // Turned off by the caller (0078's detector armed: a runtime that
        // holds xrEndFrame), nothing is judged: decision for decision the
        // key off, a slot missed on every frame at 3 as at 2.
        {
            CadenceSim armed(on);
            CadenceSim without(off);
            armed.controller.set_three_accountable(false);
            for (int index = 0; index < 3000; ++index) {
                armed.controller.add_late(
                    armed.now + kPeriod * armed.controller.level(), 1);
                without.controller.add_late(
                    without.now + kPeriod * without.controller.level(), 1);
                const CadenceStep a = armed.frame(kAccountLight, kAccountLight);
                const CadenceStep b = without.frame(kAccountLight, kAccountLight);
                require(a.level == b.level && a.event == b.event &&
                        a.run_required == b.run_required && !a.miss_hold,
                    "accountable: turned off by the caller it is the key off" + name);
            }
            require(armed.controller.level() == 3,
                "accountable: and 3 is kept as before" + name);
        }
        // A scene change ends the hold, and so does turning the key off.
        {
            CadenceSim sim(on);
            for (int index = 0; index < 2000 && !sim.controller.miss_hold(); ++index) {
                sim.controller.add_late(
                    sim.now + kPeriod * sim.controller.level(), 1);
                static_cast<void>(sim.frame(kAccountLight, kAccountLight));
            }
            require(sim.controller.miss_hold() && sim.controller.level() == 2,
                "accountable: held" + name);
            CadenceSim other = sim;
            const CadenceStep scene = sim.controller.scene_changed(sim.now);
            require(!scene.miss_hold && !sim.controller.miss_hold(),
                "accountable: a scene change ends the hold" + name);
            other.controller.set_three_accountable(false);
            require(!other.controller.miss_hold(),
                "accountable: the key off ends the hold" + name);
        }
    }

    // What counts as a missed slot for a frame's first synthetic.
    require(!cadence_leader_missed(1'900'000, kPeriod, true) &&
            !cadence_leader_missed(2'300'000, kPeriod, true) &&
            !cadence_leader_missed(5'000'000, kPeriod, true) &&
            cadence_leader_missed(kPeriod / 2, kPeriod, true) &&
            cadence_leader_missed(8'000'000, kPeriod, true),
        "leader missed: from half a period on with the deadline");
    require(!cadence_leader_missed(1'900'000, kPeriod, false) &&
            cadence_leader_missed(2'300'000, kPeriod, false) &&
            cadence_leader_missed(2'300'000, 0, true),
        "leader missed: the 2 ms line without the deadline, or without a period");

    // (b) The reporter's bundled Quad Views at 2: work between 14 and
    // 17.6 ms a frame (p90 under the 18.9 ms a return to 2 asks), and five
    // first synthetics a second handed over 2.3-5 ms after their slot's wait
    // (the fixed 2X flight: 11% past 2 ms, p99 4.8 ms), the rest on time.
    {
        const auto work = [](std::uint64_t index, Nanoseconds) {
            return 14 * kMillisecond + static_cast<Nanoseconds>(index % 10) * 400'000;
        };
        const auto hand_over = [](std::uint64_t index) -> Nanoseconds {
            return index % 9 == 0
                ? 2'300'000 + static_cast<Nanoseconds>((index / 9) % 4) * 900'000
                : 200'000;
        };
        const auto with_deadline = [&](std::uint32_t, std::uint64_t index, Nanoseconds) {
            return cadence_leader_missed(hand_over(index), kPeriod, true) ? 1U : 0U;
        };
        const auto two_ms_line = [&](std::uint32_t, std::uint64_t index, Nanoseconds) {
            return cadence_leader_missed(hand_over(index), kPeriod, false) ? 1U : 0U;
        };
        CadenceConfig off = cadence_config_for(CadencePreference::balanced);
        CadenceConfig on = off;
        on.three_accountable = true;
        const auto fixed = run_accountable(on, 60 * kSecond, work, with_deadline);
        std::cout << "accountable, the reporter's 2X, the key on:" << describe_accountable(fixed) << '\n';
        require(fixed.final_level == 2 && fixed.changes == 0 && !fixed.miss_hold,
            "accountable: slightly late first synthetics leave 2 alone" +
                describe_accountable(fixed));
        // (d) The key off: the 2 ms line counts them, and 2 is left for 3.
        const auto old = run_accountable(off, 60 * kSecond, work, two_ms_line);
        std::cout << "accountable, the reporter's 2X, the key off:" << describe_accountable(old) << '\n';
        require(old.changes > 0 && old.three_last * 2 > old.frames_last &&
                old.max_run_required == 640,
            "accountable off: slightly late first synthetics send 2 to 3" +
                describe_accountable(old));
        // The controller's part alone (the 2 ms line still counting, at 3
        // as at 2): 3 is found no better and 2 is held.
        const auto judged = run_accountable(on, 60 * kSecond, work, two_ms_line);
        require(judged.final_level == 2 && judged.miss_hold && judged.three_last == 0,
            "accountable: the 2 ms line alone ends at 2 as well" +
                describe_accountable(judged));
    }
}

// The once-per-frame hold and the presenter, in 50 us steps, with nothing of
// the layer but ReleaseRephase and submission_late: the presenter takes one
// submission per display period, counts a frame at each slot's wait and,
// with nothing queued, waits in the slot for the next submission; the
// application queues a frame's submissions (its first synthetic first, its
// real frame last), is held until the presenter has counted the frame's
// cadence since the last release, sleeps `offset` and works `work`.
// `late_start`: the count starts on the slot of the real frame (what a slot
// with nothing fresh in it or a visit to 1X leave behind); otherwise on the
// slot before it.
struct RephaseModelResult {
    int frames{};
    int rephases{};
    // First synthetics handed over, and those late: the first second, the
    // last five, and the frames of the cadence switched to.
    int leaders_first{};
    int late_first{};
    int leaders_last{};
    int late_last{};
    int leaders_after{};
    int late_after{};
};

RephaseModelResult run_rephase_model(
    bool enabled,
    std::uint32_t cadence,
    Nanoseconds offset,
    Nanoseconds work,
    bool late_start,
    Nanoseconds switch_at = 0,
    std::uint32_t switch_cadence = 0,
    Nanoseconds period = kPeriod) {
    constexpr Nanoseconds kTick = 50'000;
    constexpr Nanoseconds kTotal = 20 * kSecond;
    struct Item {
        bool leader{};
        std::uint32_t cadence{};
    };
    RephaseModelResult result{};
    std::deque<Item> queue;
    std::uint64_t serial = late_start ? 0U : 1U;
    std::uint64_t served = 0;
    // The presenter: its next slot's wait returns at `slot_at`; `slot_open`
    // is the wait of a slot still without its submission (-1: none open).
    Nanoseconds slot_at = period;
    Nanoseconds slot_open = -1;
    // The application: 0 working until `app_at`, 1 held, 2 sleeping the
    // release offset until `app_at`.
    int app = 0;
    Nanoseconds app_at = kMillisecond;
    std::uint32_t frame_cadence = cadence;
    std::uint64_t hold_frames = 0;
    std::uint64_t shift = 0;
    std::uint32_t streak = 0;
    ReleaseRephase rephase;
    for (Nanoseconds now = 0; now < kTotal; now += kTick) {
        if (slot_open < 0 && now >= slot_at) {
            ++serial;
            slot_open = slot_at;
        }
        if (slot_open >= 0 && !queue.empty()) {
            const Item item = queue.front();
            queue.pop_front();
            if (item.leader) {
                const bool late = submission_late(now - slot_open);
                streak = late ? streak + 1 : 0;
                if (now < kSecond) {
                    ++result.leaders_first;
                    result.late_first += late ? 1 : 0;
                }
                if (now >= kTotal - 5 * kSecond) {
                    ++result.leaders_last;
                    result.late_last += late ? 1 : 0;
                }
                if (switch_at > 0 && item.cadence == switch_cadence) {
                    ++result.leaders_after;
                    result.late_after += late ? 1 : 0;
                }
            }
            // The runtime's next wait returns at the next slot.
            slot_at = (now / period + 1) * period;
            slot_open = -1;
        }
        if (app == 0 && now >= app_at) {
            queue.push_back(Item{true, frame_cadence});
            for (std::uint32_t rest = 1; rest < frame_cadence; ++rest) {
                queue.push_back(Item{false, frame_cadence});
            }
            hold_frames = frame_cadence;
            shift = 0;
            if (enabled && rephase.due(streak, now)) {
                shift = 1;
                rephase.used(now);
                streak = 0;
                ++result.rephases;
            }
            app = 1;
            ++result.frames;
        }
        if (app == 1 && serial + shift >= served + hold_frames) {
            // Not credited with the shift: the next hold is the frame's own
            // count again.
            served = serial;
            app = 2;
            app_at = now + offset;
        }
        if (app == 2 && now >= app_at) {
            app = 0;
            app_at = now + work;
            frame_cadence = switch_at > 0 && now >= switch_at ? switch_cadence : cadence;
        }
    }
    return result;
}

// DCS Control (0081): ReleaseOffsetGuard.
void release_offset_guard_tests() {
    constexpr Nanoseconds kMs = 1'000'000;
    constexpr Nanoseconds kPeriod = 11'111'111;
    constexpr Nanoseconds kBudget = 2 * kPeriod;
    // The flight: 10.5 ms of offset learnt on a 3 ms frame, then a 13.6 ms
    // frame (work and xrEndFrame), one release in five behind.
    {
        ReleaseOffsetGuard guard;
        const Nanoseconds offset = 10'500'000;
        for (int index = 0; index < 300; ++index) {
            guard.note(3 * kMs);
            require(!guard.observe(false, offset, 3 * kMs, kBudget),
                "guard: an offset that fits is kept (light frames, no surplus)");
        }
        int dropped_at = -1;
        for (int index = 0; index < 64 && dropped_at < 0; ++index) {
            guard.note(13'600'000);
            if (guard.observe(index % 5 == 4, offset, 13'600'000, kBudget)) {
                dropped_at = index;
            }
        }
        require(dropped_at == 14 && guard.drops == 1,
            "guard: dropped at the third release behind its count");
        require(!guard.observe(true, 0, 13'600'000, kBudget) && guard.judged == 0,
            "guard: nothing to judge without an offset");
    }
    // A frame that does not fit its slots by itself is not the offset's.
    {
        ReleaseOffsetGuard guard;
        for (int index = 0; index < 500; ++index) {
            guard.note(25 * kMs);
            require(!guard.observe(true, 4 * kMs, 25 * kMs, kBudget),
                "guard: a frame over its slots charges nothing");
        }
        require(guard.fits(8 * kMs, kBudget),
            "guard: steps are as before for a frame over its slots");
    }
    // Stalls now and then (a long frame, then surplus while the offset
    // fits) charge nothing; two charged in a window are forgotten.
    {
        ReleaseOffsetGuard guard;
        for (int index = 0; index < 1000; ++index) {
            const bool stall = index % 20 == 0;
            require(!guard.observe(stall, 3 * kMs, stall ? 40 * kMs : 12 * kMs, kBudget),
                "guard: a stall is not charged");
        }
        for (int window = 0; window < 10; ++window) {
            for (std::uint32_t index = 0; index < ReleaseOffsetGuard::kWindow; ++index) {
                require(!guard.observe(index < 2, 10 * kMs, 13 * kMs, kBudget),
                    "guard: two in a window are not enough");
            }
        }
        require(guard.drops == 0, "guard: no drop");
    }
    // The step's bound: the longest of the last eight frames.
    {
        ReleaseOffsetGuard guard;
        require(guard.fits(10 * kMs, kBudget), "guard: no frame known, any step");
        for (int index = 0; index < 8; ++index) {
            guard.note(18 * kMs);
        }
        require(!guard.fits(5 * kMs, kBudget) && guard.fits(4 * kMs, kBudget),
            "guard: a step may not put a frame that fits past its slots");
        for (int index = 0; index < 7; ++index) {
            guard.note(3 * kMs);
        }
        require(!guard.fits(5 * kMs, kBudget), "guard: the long frame is still among the eight");
        guard.note(3 * kMs);
        require(guard.fits(10 * kMs, kBudget) && guard.longest() == 3 * kMs,
            "guard: eight light frames, the step is free");
        require(guard.fits(10 * kMs, 3 * kPeriod) && !guard.fits(10 * kMs, kPeriod + 1 * kMs),
            "guard: the budget is the cadence's");
    }
}

// DCS Control (0263): RefusedSubmissions.
void refused_submissions_tests() {
    RefusedSubmissions refused;
    require(refused.goes_on(true, false) && refused.goes_on(false, true) && refused.in_a_row == 1U,
        "one refused frame does not end the presenter (0263)");
    require(!RefusedSubmissions{}.goes_on(false, false), "any other failure ends it (0263)");
    require(refused.goes_on(true, false) && refused.in_a_row == 0U, "a frame taken starts the count over (0263)");
    for (std::uint32_t index = 0; index < RefusedSubmissions::kMostInARow; ++index) {
        require(refused.goes_on(false, true), "refused in a row, still under the limit (0263)");
    }
    require(!refused.goes_on(false, true), "a runtime that takes nothing ends the presenter (0263)");
    // DCS Control (0265): the same with every tenth slot left empty, which
    // the runtime takes: those neither count nor start the count over.
    RefusedSubmissions gaps;
    std::uint32_t refusals = 0;
    bool ended = false;
    for (std::uint32_t slot = 1; slot <= 1000U && !ended; ++slot) {
        if (slot % 10U == 0U) {
            require(gaps.goes_on(true, false, false), "an empty slot goes on (0265)");
        } else {
            ended = !gaps.goes_on(false, true);
            ++refusals;
        }
    }
    require(ended && refusals == RefusedSubmissions::kMostInARow + 1U,
        "every frame refused, some slots empty: the presenter ends all the same (0265)");
    gaps = {};
    static_cast<void>(gaps.goes_on(false, true));
    require(gaps.goes_on(true, false, true) && gaps.in_a_row == 0U,
        "a frame with layers taken starts the count over (0265)");
}

// DCS Control (0237): ReleaseOffsetUnfit.
void release_offset_unfit_tests() {
    using Step = ReleaseOffsetUnfit::Step;
    constexpr Nanoseconds kMs = 1'000'000;
    constexpr Nanoseconds kPeriod90 = 11'111'111;
    constexpr Nanoseconds kBudget = 2 * kPeriod90;
    // An application that holds its cadence is never behind, whatever its
    // own time adds up to with the waits inside it; one late because it
    // completed on the boundary has a frame that fits; a stall now and then
    // is one release in twenty. None of them closes it.
    {
        ReleaseOffsetUnfit unfit;
        for (int index = 0; index < 2000; ++index) {
            require(unfit.observe(false, 24 * kMs, kBudget) == Step::none,
                "unfit: not behind is never counted");
            require(unfit.observe(true, 21 * kMs, kBudget) == Step::none,
                "unfit: a frame that fits its slots is never counted");
            require(unfit.observe(true, kBudget, kBudget) == Step::none,
                "unfit: a frame of exactly its slots fits");
        }
        ReleaseOffsetUnfit stalls;
        for (int index = 0; index < 2000; ++index) {
            const bool stall = index % 20 == 0;
            require(stalls.observe(stall, stall ? 60 * kMs : 12 * kMs, kBudget) ==
                    Step::none,
                "unfit: one stall in twenty releases does not close");
        }
        require(unfit.closings == 0 && stalls.closings == 0, "unfit: never closed");
    }
    // The flight: 25 ms frames, one release in three behind. Closed at the
    // eighth; closed it stays while they go on; open after kBack without one,
    // and one more restarts the count.
    {
        ReleaseOffsetUnfit unfit;
        int closed_at = -1;
        for (int index = 0; index < 64 && closed_at < 0; ++index) {
            if (unfit.observe(index % 3 == 2, 25 * kMs, kBudget) == Step::closed) {
                closed_at = index;
            }
        }
        require(closed_at == 23 && unfit.closed && unfit.count() == 8,
            "unfit: closed at the eighth release behind its count");
        for (int index = 0; index < 900; ++index) {
            require(unfit.observe(index % 40 == 39, 25 * kMs, kBudget) == Step::none &&
                    unfit.closed,
                "unfit: one in forty keeps it closed, once and silently");
        }
        // A third one in a run starts the run over, from that release on.
        while (unfit.clean != 0) {
            static_cast<void>(unfit.observe(true, 25 * kMs, kBudget));
        }
        for (std::uint32_t index = 1; index < ReleaseOffsetUnfit::kBack; ++index) {
            require(unfit.observe(index == 20 || index == 110, 25 * kMs, kBudget) == Step::none,
                "unfit: not open before kBack");
        }
        require(unfit.observe(true, 20 * kMs, kBudget) == Step::opened &&
                !unfit.closed && unfit.count() == 0,
            "unfit: open at kBack with two of them in it, the count from zero");
    }
    // One in a hundred for good, after a burst: open again (it holds its
    // cadence), and it stays open.
    {
        ReleaseOffsetUnfit unfit;
        for (int index = 0; index < 8; ++index) {
            static_cast<void>(unfit.observe(true, 25 * kMs, kBudget));
        }
        require(unfit.closed, "unfit: the burst closes it");
        int opened = 0;
        for (int index = 0; index < 2000; ++index) {
            opened += unfit.observe(index % 100 == 50, 25 * kMs, kBudget) == Step::opened ? 1 : 0;
        }
        require(opened == 1 && !unfit.closed && unfit.closings == 1,
            "unfit: a rare long frame does not keep it closed");
        // The allowance of a long way back is not spent on a new burst: 504
        // without one, then eight in a row.
        ReleaseOffsetUnfit late;
        late.back = 512;
        late.closed = true;
        late.budget = kBudget;
        for (int index = 0; index < 504; ++index) {
            require(late.observe(false, 20 * kMs, kBudget) == Step::none, "unfit: 504 of 512");
        }
        for (int index = 0; index < 40; ++index) {
            require(late.observe(true, 25 * kMs, kBudget) == Step::none && late.closed,
                "unfit: not opened by a burst at the end of the way back");
        }
        require(!unfit.restart() && unfit.closings == 0 && unfit.budget == 0,
            "unfit: restart of an open one says so");
        for (int index = 0; index < 8; ++index) {
            static_cast<void>(unfit.observe(true, 25 * kMs, kBudget));
        }
        require(unfit.closed && unfit.restart() && !unfit.closed && unfit.count() == 0 &&
                unfit.back == ReleaseOffsetUnfit::kBack,
            "unfit: restart of a closed one, all from zero");
    }
    // At the limit: closing again soon doubles the way back, up to the most;
    // a long hold in between starts it over.
    {
        ReleaseOffsetUnfit unfit;
        const auto close = [&] {
            for (int index = 0; index < 8; ++index) {
                const Step step = unfit.observe(true, 25 * kMs, kBudget);
                require((step == Step::closed) == (index == 7), "unfit: eight in a row close");
            }
        };
        const auto reopen = [&] {
            std::uint32_t releases = 1;
            while (unfit.observe(false, 20 * kMs, kBudget) != Step::opened) {
                ++releases;
            }
            return releases;
        };
        std::uint32_t expected = ReleaseOffsetUnfit::kBack;
        for (int round = 0; round < 8; ++round) {
            close();
            require(reopen() == expected, "unfit: the way back doubles, to the most");
            expected = expected * 2 > ReleaseOffsetUnfit::kMaxBack
                ? ReleaseOffsetUnfit::kMaxBack : expected * 2;
        }
        for (std::uint32_t index = 0; index < ReleaseOffsetUnfit::kSoon * ReleaseOffsetUnfit::kMaxBack; ++index) {
            static_cast<void>(unfit.observe(false, 20 * kMs, kBudget));
        }
        close();
        require(reopen() == ReleaseOffsetUnfit::kBack,
            "unfit: a long hold starts the way back over");
    }
    // Another cadence: judged afresh, open at once.
    {
        ReleaseOffsetUnfit unfit;
        for (int index = 0; index < 8; ++index) {
            static_cast<void>(unfit.observe(true, 25 * kMs, kBudget));
        }
        require(unfit.closed, "unfit: closed at 2");
        require(unfit.observe(true, 25 * kMs, 3 * kPeriod90) == Step::opened &&
                !unfit.closed && unfit.count() == 0,
            "unfit: 25 ms fit three slots, open with the change");
        for (int index = 0; index < 500; ++index) {
            require(unfit.observe(true, 25 * kMs, 3 * kPeriod90) == Step::none,
                "unfit: and stays open");
        }
        ReleaseOffsetUnfit counting;
        for (int index = 0; index < 7; ++index) {
            static_cast<void>(counting.observe(true, 40 * kMs, kBudget));
        }
        require(counting.observe(true, 40 * kMs, 3 * kPeriod90) == Step::none &&
                counting.count() == 1,
            "unfit: the count does not cross a change of cadence");
    }
}

// The deeper pipeline at 2 (90 Hz) with the release offset, its steering and
// its guards as wait_for_presenter_pair has them, in closed loop: what the
// offset costs an application near or past the limit, and that 0237 changes
// nothing where it holds. `work` is the frame with its xrEndFrame, `jitter`
// the spread either way.
struct OffsetModelResult {
    double frame_ms{};
    double late_share{};      // real frames not two slots after the last
    double offset_ms{};       // slept per release
    double latency_ms{};      // release to the slot of its real frame, mean
    double tail_latency_ms{}; // of the last quarter
    double tail_offset_ms{};  // and the offset slept there
    std::uint32_t steps{};
    std::uint32_t changes{};  // 806 and 807
    std::uint64_t trace{1469598103934665603ULL}; // of every release and slot
};

OffsetModelResult run_offset_model(
    bool with_unfit, Nanoseconds work, Nanoseconds jitter,
    Nanoseconds offset_at_start, int frames = 6000,
    Nanoseconds (*frame_of)(int) = nullptr) {
    constexpr Nanoseconds kT = 11'111'111;
    constexpr Nanoseconds kBand = 2'500'000;
    OffsetModelResult result{};
    ReleaseOffsetGuard guard;
    ReleaseOffsetUnfit unfit;
    std::array<Nanoseconds, 8> ring{};
    std::uint32_t samples = 0;
    std::uint32_t random = 12345;
    Nanoseconds offset = offset_at_start;
    Nanoseconds released = 0;
    std::int64_t served = 0;
    std::int64_t slot = 2; // of the last real frame
    std::int64_t late = 0;
    Nanoseconds slept = 0;
    Nanoseconds latency = 0;
    Nanoseconds tail_latency = 0;
    Nanoseconds tail_slept = 0;
    const auto mix = [&](std::int64_t value) {
        result.trace = (result.trace ^ static_cast<std::uint64_t>(value)) *
            1099511628211ULL;
    };
    for (int index = 0; index < frames; ++index) {
        random = random * 1664525U + 1013904223U;
        const Nanoseconds spread = jitter == 0 ? 0
            : static_cast<Nanoseconds>((random >> 8) % (2U * static_cast<std::uint32_t>(jitter / 1000) + 1U)) * 1000 - jitter;
        const Nanoseconds completed = released +
            (frame_of != nullptr ? frame_of(index) : work) + spread;
        ring[samples % ring.size()] = completed % kT;
        ++samples;
        // Its pair goes out from the next free slot, its real frame after
        // the synthetic; the queue takes it once the pair before it has only
        // its real frame left.
        const std::int64_t ready = completed / kT + 1;
        const std::int64_t real = std::max(slot + 2, ready + 1);
        const Nanoseconds room = (slot) * kT;
        late += real != slot + 2 ? 1 : 0;
        slot = real;
        const Nanoseconds shown = real * kT - released;
        latency += shown;
        tail_latency += index >= frames - frames / 4 ? shown : 0;
        const Nanoseconds entered = std::max(completed, room);
        const Nanoseconds release = std::max(entered, (served + 2) * kT);
        const std::int64_t serial = release / kT;
        const bool behind = serial > served + 2;
        served = serial;
        const Nanoseconds own = entered - released;
        guard.note(own);
        if (guard.observe(behind, unfit.closed ? 0 : offset, own, 2 * kT)) {
            offset = 0;
            samples = 0;
        }
        if (with_unfit) {
            const auto step = unfit.observe(behind, own, 2 * kT);
            result.changes += step != ReleaseOffsetUnfit::Step::none ? 1U : 0U;
            if (unfit.closed || step != ReleaseOffsetUnfit::Step::none) {
                samples = 0;
            }
        }
        if (samples >= ring.size()) {
            auto sorted = ring;
            std::sort(sorted.begin(), sorted.end());
            const Nanoseconds median = sorted[sorted.size() / 2];
            Nanoseconds widest = 0;
            for (const Nanoseconds sample : sorted) {
                Nanoseconds away = sample - median;
                away += away > kT / 2 ? -kT : away < -(kT / 2) ? kT : 0;
                widest = std::max(widest, away < 0 ? -away : away);
            }
            if (widest < kT / 4 && (median < kBand || median > kT - kBand)) {
                const Nanoseconds step = (kT / 4 - median + kT) % kT;
                const Nanoseconds stepped = (offset + step) % kT;
                if (guard.fits(stepped, 2 * kT)) {
                    offset = stepped;
                    samples = 0;
                    ++result.steps;
                }
            }
        }
        const Nanoseconds sleep = unfit.closed ? 0 : offset;
        released = release + sleep;
        slept += sleep;
        tail_slept += index >= frames - frames / 4 ? sleep : 0;
        mix(released);
        mix(real);
    }
    result.frame_ms = static_cast<double>(released) / frames / 1e6;
    result.late_share = static_cast<double>(late) / frames;
    result.offset_ms = static_cast<double>(slept) / frames / 1e6;
    result.latency_ms = static_cast<double>(latency) / frames / 1e6;
    result.tail_latency_ms = static_cast<double>(tail_latency) / (frames / 4) / 1e6;
    result.tail_offset_ms = static_cast<double>(tail_slept) / (frames / 4) / 1e6;
    return result;
}

void release_offset_unfit_model_tests() {
    constexpr Nanoseconds kUs = 1'000;
    const bool print = std::getenv("XRFG_TEST_PRINT_OFFSET_MODEL") != nullptr;
    for (const Nanoseconds jitter : {0 * kUs, 1'000 * kUs, 2'500 * kUs}) {
        for (Nanoseconds work = 6'000 * kUs; work <= 30'000 * kUs; work += 500 * kUs) {
            for (const Nanoseconds start : {0 * kUs, 1'600 * kUs, 5'000 * kUs}) {
                const auto before = run_offset_model(false, work, jitter, start);
                const auto after = run_offset_model(true, work, jitter, start);
                if (print) {
                    std::printf("%5.1f +-%.1f start %.1f | before %6.2f ms late %4.1f%% offset %5.2f steps %3u shown %5.1f"
                                " | 0237 %6.2f ms late %4.1f%% offset %5.2f steps %3u shown %5.1f changes %u%s\n",
                        static_cast<double>(work) / 1e6, static_cast<double>(jitter) / 1e6,
                        static_cast<double>(start) / 1e6, before.frame_ms, 100 * before.late_share,
                        before.offset_ms, before.steps, before.latency_ms, after.frame_ms, 100 * after.late_share,
                        after.offset_ms, after.steps, after.latency_ms, after.changes,
                        before.trace == after.trace ? " same" : "");
                }
                // Where no frame can be over its slots, every release and
                // every slot is the same.
                if (work + jitter <= 2 * 11'111 * kUs) {
                    require(before.trace == after.trace && after.changes == 0,
                        "unfit model: an application that fits is not touched");
                }
                require(after.frame_ms <= before.frame_ms + 0.02 &&
                        after.late_share <= before.late_share + 0.005,
                    "unfit model: never slower, never more late frames");
                // What it costs: a pair that is not late waits for its
                // slot, at most half a refresh more on the mean.
                require(after.latency_ms <= before.latency_ms + 5.6,
                    "unfit model: the real frame within half a refresh of where it was");
                // 6000 releases: at most a handful of changes of mind.
                require(after.changes <= 16, "unfit model: no hunting at the limit");
                // Clearly past its slots nothing is slept any more.
                if (work - jitter > 23'000 * kUs) {
                    require(after.offset_ms < 0.06, "unfit model: nothing slept past the limit");
                }
            }
        }
    }
    // A burst past the slots, then frames that fit: the tail is the one it
    // was without the rule, the offset and the latency with it.
    {
        const auto burst = [](int index) -> Nanoseconds {
            return index < 24 ? 26'000'000 : 12'000'000;
        };
        const auto before = run_offset_model(false, 0, 0, 1'600 * kUs, 6000, burst);
        const auto after = run_offset_model(true, 0, 0, 1'600 * kUs, 6000, burst);
        if (print) {
            std::printf("burst: before tail offset %.2f shown %.2f | 0237 %.2f %.2f changes %u\n",
                before.tail_offset_ms, before.tail_latency_ms,
                after.tail_offset_ms, after.tail_latency_ms, after.changes);
        }
        require(after.changes == 2 && after.tail_offset_ms == before.tail_offset_ms &&
                after.tail_latency_ms == before.tail_latency_ms && before.tail_offset_ms > 1.5,
            "unfit model: after a burst the offset and the latency are those of before");
    }
}

void release_rephase_tests() {
    // The rule: eight late in a row, then not again for 5 s, and for twice
    // the wait each time it is needed again within twice that wait.
    {
        ReleaseRephase rephase;
        require(!rephase.due(0, 0) && !rephase.due(7, 0) && rephase.due(8, 0),
            "rephase: due on eight late first synthetics in a row");
        rephase.used(1 * kSecond);
        require(rephase.interval == ReleaseRephase::kFirstInterval &&
                !rephase.due(100, 5 * kSecond) && rephase.due(8, 6 * kSecond) &&
                !rephase.due(7, 60 * kSecond),
            "rephase: not again within the first interval");
        rephase.used(6 * kSecond);
        require(rephase.interval == 10 * kSecond && !rephase.due(8, 15 * kSecond) &&
                rephase.due(8, 16 * kSecond),
            "rephase: needed again at once, the wait doubles");
        Nanoseconds at = 6 * kSecond;
        for (int index = 0; index < 6; ++index) {
            at += rephase.interval;
            rephase.used(at);
        }
        require(rephase.interval == ReleaseRephase::kMaxInterval,
            "rephase: the wait stops at its ceiling");
        rephase.used(at + 200 * kSecond);
        require(rephase.interval == ReleaseRephase::kFirstInterval && rephase.uses == 9,
            "rephase: after a long quiet stretch the first interval again");
    }
    const auto describe = [](const RephaseModelResult& r) {
        return " (frames " + std::to_string(r.frames) + ", re-phased " +
            std::to_string(r.rephases) + ", late first synthetics: first second " +
            std::to_string(r.late_first) + " of " + std::to_string(r.leaders_first) +
            ", last five " + std::to_string(r.late_last) + " of " +
            std::to_string(r.leaders_last) + ", after the switch " +
            std::to_string(r.late_after) + " of " + std::to_string(r.leaders_after) + ")";
    };
    // The reporter's 3 (GitHub #23): a release offset of 8.8 ms and 5.9 ms
    // from the release to the application's xrEndFrame, the count on the
    // real frame's slot: every first synthetic 3.6 ms late, for good - and
    // every one of the frames of 2 after a change of cadence as well.
    constexpr Nanoseconds kOffsetThree = 8'800'000;
    constexpr Nanoseconds kWorkThree = 5'900'000;
    {
        const auto r = run_rephase_model(false, 3, kOffsetThree, kWorkThree, true,
            10 * kSecond, 2);
        std::cout << "rephase model, cadence 3 then 2, the count a slot off, the key off:"
                  << describe(r) << '\n';
        require(r.rephases == 0 && r.leaders_last > 200 && r.late_last == r.leaders_last,
            "rephase model: without it every first synthetic stays late" + describe(r));
        require(r.leaders_after > 300 && r.late_after == r.leaders_after,
            "rephase model: and at 2 after the change as well" + describe(r));
    }
    // With it: one hold a presenter frame short within the first second,
    // then on time at 3, and at 2 from the first frame after the change.
    {
        const auto r = run_rephase_model(true, 3, kOffsetThree, kWorkThree, true,
            10 * kSecond, 2);
        std::cout << "rephase model, cadence 3 then 2, the count a slot off, the key on:"
                  << describe(r) << '\n';
        require(r.rephases == 1,
            "rephase model: one re-phase" + describe(r));
        require(r.late_first >= 8 && r.late_first <= 10,
            "rephase model: after eight late first synthetics" + describe(r));
        require(r.leaders_last > 200 && r.late_last == 0,
            "rephase model: then on time" + describe(r));
        require(r.leaders_after > 300 && r.late_after == 0,
            "rephase model: and at 2 from the first frame after the change" + describe(r));
    }
    // Our own flights after a visit to 1X at 2: offset 10.9 ms and 7 ms of
    // the application, every first synthetic 6.8 ms late; with the
    // re-phase, on time within a few frames.
    {
        const auto without = run_rephase_model(false, 2, 10'900'000, 7 * kMillisecond, true);
        const auto with = run_rephase_model(true, 2, 10'900'000, 7 * kMillisecond, true);
        std::cout << "rephase model, cadence 2, the count a slot off, the key off:"
                  << describe(without) << '\n';
        std::cout << "rephase model, cadence 2, the count a slot off, the key on:"
                  << describe(with) << '\n';
        require(without.late_last == without.leaders_last && without.leaders_last > 200,
            "rephase model: 2 stays late without it" + describe(without));
        require(with.rephases == 1 && with.late_last == 0 && with.leaders_last > 200 &&
                with.late_first <= 12,
            "rephase model: 2 is on time with it" + describe(with));
        require(with.frames == without.frames || with.frames == without.frames + 1,
            "rephase model: the frame rate is the cadence's either way" + describe(with));
    }
    // A session whose count is where it should be: never used, and nothing
    // differs from the key off.
    for (const std::uint32_t cadence : {2U, 3U}) {
        const auto with = run_rephase_model(true, cadence, kOffsetThree, kWorkThree, false);
        const auto without = run_rephase_model(false, cadence, kOffsetThree, kWorkThree, false);
        require(with.rephases == 0 && with.late_first == 0 && with.late_last == 0 &&
                with.frames == without.frames && with.leaders_last == without.leaders_last,
            "rephase model: a healthy session is left alone" + describe(with));
    }
    // An application too slow for its cadence (30 ms of its own at 2) is
    // late whatever the count: the re-phase is tried, backs off (5, 10,
    // 20 s) and costs no frame.
    {
        const auto with = run_rephase_model(true, 2, kOffsetThree, 30 * kMillisecond, true);
        const auto without = run_rephase_model(false, 2, kOffsetThree, 30 * kMillisecond, true);
        std::cout << "rephase model, cadence 2, an application too slow for it, the key on:"
                  << describe(with) << '\n';
        require(with.rephases >= 2 && with.rephases <= 4,
            "rephase model: tried a few times, backing off" + describe(with));
        require(with.frames >= without.frames,
            "rephase model: and no frame is lost to it" + describe(with));
    }
}

// DCS Control (0241), GitHub #79, from the report's two logs (72 Hz, the
// Smoothness buffer on, a panel of another program on every frame): 9.7 ms
// of work, each release 10.3 ms after its slot, 99% of first synthetics 5-7
// ms late at 2 and at 3 alike.
void cadence_deep_panel_tests() {
    constexpr Nanoseconds kPeriod72 = 13'810'000;
    require(cadence_paced_shallow(false, false) && cadence_paced_shallow(false, true) &&
            !cadence_paced_shallow(true, false),
        "deep panel: the shallow depth, and a deep pipeline whose hold works, as before");
    // What calls the hold unavailable: `frames` real frames, the hold refused
    // on every `every`th (0: on none); the count of turns on and off.
    const auto refused = [](int every, int frames, DeepHoldRefusal& state) {
        int turns = 0;
        for (int index = 1; index <= frames; ++index) {
            const bool was = state.unavailable();
            turns += state.real_frame(true, every == 0 || index % every != 0) != was;
        }
        return turns;
    };
    {
        DeepHoldRefusal panel;
        require(refused(1, 7, panel) == 0 && !panel.unavailable() && refused(1, 1, panel) == 1,
            "deep panel: eight frames with a panel make the hold unavailable");
        require(refused(1, 1000, panel) == 0 && refused(2, 1000, panel) == 0 && refused(8, 1000, panel) == 0,
            "deep panel: one that comes and goes keeps it so");
        require(refused(0, 59, panel) == 0 && refused(0, 1, panel) == 1 && !panel.unavailable(),
            "deep panel: sixty frames without it end it");
        DeepHoldRefusal alternate;
        require(refused(2, 1000, alternate) == 1 && alternate.unavailable(),
            "deep panel: on every second frame, unavailable once and for good");
        DeepHoldRefusal seldom;
        DeepHoldRefusal eighth;
        require(refused(8, 400, eighth) == 0 && refused(8, 100, eighth) == 1,
            "deep panel: one frame in eight is enough");
        require(refused(9, 5000, seldom) == 0 && refused(0, 5000, seldom) == 0,
            "deep panel: a frame now and then, or none, never");
        require(panel.real_frame(true, false) == false && refused(1, 20, panel) == 1 &&
                !panel.real_frame(false, false),
            "deep panel: a presenter without the hold ends it at once");
    }
    const auto handed = [&](bool unavailable) {
        CadenceController controller(cadence_config_for(CadencePreference::rate));
        controller.set_three_exit_learned(true);
        Nanoseconds now = kSecond;
        controller.start(now);
        std::array<std::uint32_t, 4> frames{};
        for (int index = 0; index < 1500; ++index) {
            controller.add_late(now, 1);
            controller.add_frame(now, 9'700'000, 9'700'000, 2'700'000);
            controller.set_three_accountable(cadence_paced_shallow(true, unavailable));
            const CadenceStep step = controller.decide(now, kPeriod72);
            ++frames[step.level];
            now += kPeriod72 * step.level;
        }
        return frames;
    };
    const auto before = handed(false);
    const auto after = handed(true);
    std::cout << "deep panel: frames of 3, the hold taken as working " << before[3]
              << " of 1500, known unavailable " << after[3] << '\n';
    require(before[3] > 1300, "deep panel: the report's 24 fps is reproduced");
    require(after[3] < 100, "deep panel: 2 is kept once the hold is known unavailable");
    const auto late = run_rephase_model(
        cadence_paced_shallow(true, false), 3, 10'300'000, 9'700'000, true, 10 * kSecond, 2, kPeriod72);
    const auto cured = run_rephase_model(
        cadence_paced_shallow(true, true), 3, 10'300'000, 9'700'000, true, 10 * kSecond, 2, kPeriod72);
    require(late.leaders_last > 100 && late.late_last == late.leaders_last &&
            late.late_after == late.leaders_after,
        "deep panel: every first synthetic late at 3 and at 2 without the re-phase");
    require(cured.rephases == 1 && cured.late_last == 0 && cured.late_after == 0,
        "deep panel: one re-phase and they are on time, at 3 and at 2");
}

} // namespace

int main() {
    try {
        cadence_review_fixes_tests(); // DCS Control (0063)
        residual_period_tests(); // DCS Control (0059)
        cadence_resync_tests(); // DCS Control (0059)
        cadence_resync_hysteresis_tests(); // DCS Control (0060)
        cadence_resync_per_level_tests(); // DCS Control (0061)
        cadence_resync_level_hold_tests(); // DCS Control (0062)
        cadence_resync_rephase_tests(); // DCS Control (0074)
        cadence_resync_reanchor_tests();
        triple_release_tests();
        triple_slack_tests();
        display_time_tests();
        adaptive_tests();
        backoff_tests(); // DCS Control (0047)
        late_submission_tests();
        late_skip_tests();
        gpu_split_tests();
        probe_tests();
        blocked_interval_tests();
        gpu_busy_tests();
        gpu_bracket_gate_tests(); // DCS Control (0148)
        triple_depth_tests();
        scene_change_tests(); // 0009
        triple_depth_shrink_tests(); // DCS Control (0029)
        generation_stall_tests(); // DCS Control (0029)
        measured_interpolation_tests(); // DCS Control (0029)
        cadence_choice_tests(); // DCS Control (0032)
        cadence_three_allowed_tests(); // DCS Control (0034)
        cadence_one_tests();
        cadence_one_exit_tests();
        cadence_preference_tests(); // DCS Control (0070)
        cadence_backoff_tests();
        cadence_frame_tests();
        deep_hold_repeat_tests(); // DCS Control (0050)
        leader_lead_tests(); // DCS Control (0078)
        leader_lead_model_tests(); // DCS Control (0078)
        cadence_accountable_tests(); // DCS Control (0079)
        cadence_3x_exit_tests(); // DCS Control (0098)
        cadence_3x_exit_after_one_tests(); // DCS Control (0102)
        release_rephase_tests(); // DCS Control (0079)
        refused_submissions_tests(); // DCS Control (0263)
        release_offset_guard_tests(); // DCS Control (0081)
        cadence_deep_panel_tests(); // DCS Control (0241)
        release_offset_unfit_tests(); // DCS Control (0237)
        release_offset_unfit_model_tests(); // DCS Control (0237)
        triple_hold_owed_tests(); // DCS Control (0257)
        triple_hold_model_tests(); // DCS Control (0257)
        std::cout << "Latency control tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
