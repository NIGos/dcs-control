// DCS VR Control latency controls: the 3X release delay, the display time the
// application is told, and adaptive 2X/3X.
#include "xrfg/latency_control.hpp"

#include <cstdint>
#include <deque>
#include <iostream>
#include <stdexcept>
#include <string>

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
    require(display_time_mode(3, true) == 2 && display_time_mode(3, false) == 2 &&
            display_time_mode(2, true) == 1 && display_time_mode(2, false) == 0,
        "mode keys");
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
// DCS VR Control (0006): late submissions, the late-frame skip, and the
// synthesis GPU split.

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
        // Ready every time: leaves after two good windows, not before the dwell.
        const Nanoseconds entered = now;
        int ready_frames = 0;
        while (skip.active() && ready_frames < 2000) {
            now += frame;
            step = skip.observe_skipped(now, true);
            ++ready_frames;
        }
        require(!skip.active() && step.transition == LateSkipTransition::left, "leaves once there is room");
        require(now - entered >= LateSkipConfig{}.min_dwell, "not before the dwell");
        require(ready_frames >= 60, "two good windows at least: " + std::to_string(ready_frames));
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
        require(window(30).transition == LateSkipTransition::none, "one good window is not enough");
        require(window(20).transition == LateSkipTransition::none && skip.active(), "a bad one resets");
        require(window(28).transition == LateSkipTransition::none, "good again: one");
        require(window(29).transition == LateSkipTransition::left && !skip.active(), "two in a row: leaves");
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
        // engine per eye, composition 0.9 ms - 7.4 ms of span, 1.5 of shader.
        const auto split = split_synthesis_gpu_time(600, 2900, 2950, 900, 7400);
        require(split.shader == 1'500'000, "shader is pack plus composition: " + std::to_string(split.shader));
        require(split.optical_flow_wait == 5'850'000, "the engine waits apart");
    }
    {
        // FidelityFX: no stage marks, the span is shader work.
        const auto split = split_synthesis_gpu_time(0, 0, 0, 0, 4200);
        require(split.shader == 4'200'000 && split.optical_flow_wait == 0, "span is shader");
    }
    {
        // A single eye.
        const auto split = split_synthesis_gpu_time(400, 2500, 0, 500, 3500);
        require(split.shader == 900'000 && split.optical_flow_wait == 2'500'000, "one eye");
    }
}

} // namespace

int main() {
    try {
        triple_release_tests();
        triple_slack_tests();
        display_time_tests();
        adaptive_tests();
        late_submission_tests();
        late_skip_tests();
        gpu_split_tests();
        std::cout << "Latency control tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
