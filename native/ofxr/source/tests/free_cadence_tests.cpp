// DCS Control (0160): free cadence's planner (xrfg/free_cadence.hpp).
#include "xrfg/free_cadence.hpp"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace xrfg::latency::free_cadence;

void require(bool pass, const std::string& message) {
    if (!pass) {
        throw std::runtime_error(message);
    }
}

constexpr Ns kPeriod = 11'111'111; // 90 Hz

Ns ms(double value) { return static_cast<Ns>(value * 1e6 + (value >= 0 ? 0.5 : -0.5)); }

struct Run {
    std::string frames;  // N per frame ('0' while the planner is not active)
    std::string late;    // '1' where the frame missed its interpolation deadline
    std::vector<Step> steps;
    Ns elapsed{};
};

// The step-0 model's physics (tools/fgpace/fgmodel.simulate_grid): the application starts frame k at u_k (after the
// planner's hold), is ready at u_k + work + tail, and frame k is late when it is ready after told_{k-1} + period -
// margin (its synthetics are shown from the refresh after frame k-1's); a late frame loses the slots it missed. Not
// active: `default_frames`, told from the frame before. Every decision is the planner's.
Run simulate(Planner& planner, const std::vector<double>& work_ms, double tail_ms, std::uint32_t default_frames,
             std::uint32_t level = 3) {
    Run run;
    const Ns tail = ms(tail_ms);
    const Ns margin = planner.config().margin;
    Ns u = ms(1000.0);
    Ns told_prev = 0;
    for (const double w : work_ms) {
        const Step step = planner.decide(u, u, told_prev, kPeriod, level);
        run.steps.push_back(step);
        std::uint32_t n = 0;
        Ns told = 0;
        if (step.active) {
            n = step.frames;
            told = step.told;
            u += step.hold;
        } else {
            n = default_frames;
            told = (told_prev != 0 ? told_prev : u) + static_cast<Ns>(n) * kPeriod;
        }
        planner.waited(u, step.active ? step.hold : 0);
        const Ns done = u + ms(w) + tail;
        bool late = false;
        if (told_prev != 0) {
            const Ns deadline = told_prev + kPeriod - margin;
            if (done > deadline) {
                late = true;
                const Ns lost = (done - deadline + kPeriod - 1) / kPeriod;
                told += lost * kPeriod;
                planner.late(done, static_cast<std::uint32_t>(lost));
            }
        }
        planner.ready(done);
        run.frames.push_back(step.active ? static_cast<char>('0' + n) : '0');
        run.late.push_back(late ? '1' : '0');
        told_prev = told;
        u += ms(w);
    }
    run.elapsed = u - ms(1000.0);
    return run;
}

Config model_config(std::uint32_t min_frames, std::uint32_t max_frames) {
    Config config{};
    config.margin = ms(2.0);
    config.min_frames = min_frames;
    config.max_frames = max_frames;
    config.stall = 1000 * kS;
    config.fallback_late = 1U << 30;
    return config;
}

std::vector<double> golden_work() {
    std::vector<double> work;
    for (int i = 0; i < 240; ++i) {
        work.push_back(20.0 + static_cast<double>((i * 37) % 17) + (i == 100 ? 40.0 : 0.0) +
                       (i >= 150 && i < 190 ? 8.0 : 0.0));
    }
    return work;
}

// The planner decides what the step-0 model decides: N and late flags of fgmodel.simulate_grid (tail 3 ms, synthesis
// margin 2 ms, 90 Hz) on a fixed sequence with a hitch and a heavier stretch. The model counts its default frames as
// N, the planner reports 0 there: the warm-up (min_samples samples known at the decision).
void golden_tests() {
    struct Case {
        std::uint32_t min_frames;
        const char* frames;
        const char* late;
    };
    const Case cases[] = {
        {1,
         "333333312233323233222333222333223332223332223332233313232323233322323223233223333223232232332232333223322233"
         "322233322333132233232333223232232332233233233333333333333333333333333333333333333333333232332323322233322233"
         "323233222333222333223331",
         "010000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000011000000"
         "000000000000000000000000000000000000000000001000010000101000100000110000010001000000000000000000000000000000"
         "000000000000000000000000"},
        {2,
         "333333322323332233222333223233322332223332223332323322233322233322333222333222333223332223332232332323323223"
         "323233322323223233223323322332232332232333233333333333333333333333333333333333333333333223332323322233322233"
         "322333222323322333223232",
         "010000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000011000000"
         "000000000000000000000000000000000000000000001000001000011000010000010000110000100000000000000000000000000000"
         "000000000000000000000000"},
    };
    for (const auto& c : cases) {
        Planner planner(model_config(c.min_frames, 3));
        const Run run = simulate(planner, golden_work(), 3.0, 3);
        std::string frames = run.frames;
        for (std::size_t i = 0; i < frames.size(); ++i) {
            if (frames[i] == '0') {
                require(i < 8, "golden: the planner is active after its warm-up");
                frames[i] = '3';
            }
        }
        require(frames == c.frames, "golden: N per frame as the model (min_frames " + std::to_string(c.min_frames) + ")");
        require(run.late == c.late, "golden: late frames as the model (min_frames " + std::to_string(c.min_frames) + ")");
    }
}

// Not active until min_samples samples; then one `active` event and N within [min_frames, max_frames].
void warm_up_tests() {
    Planner planner(model_config(1, 3));
    const Run run = simulate(planner, std::vector<double>(40, 26.0), 3.0, 3);
    for (std::size_t i = 0; i < run.steps.size(); ++i) {
        require(run.steps[i].active == (i >= 7), "warm-up: active once five samples are known");
        require((run.steps[i].event == Event::active) == (i == 7), "warm-up: one active event");
    }
}

// A steady application of 2.6 periods: the planner mixes 2 and 3 so the told spacing follows it, never late after
// the warm-up, and the real rate is the application's own: over 25 % above adaptive cadence's steady 3.
void steady_rate_tests() {
    const double work = 26.0; // + 3 ms tail: 29 ms a frame, 2.6 periods
    Planner planner(model_config(1, 3));
    const Run run = simulate(planner, std::vector<double>(900, work), 3.0, 3);
    std::uint32_t twos = 0, threes = 0, late = 0;
    for (std::size_t i = 20; i < run.frames.size(); ++i) {
        twos += run.frames[i] == '2';
        threes += run.frames[i] == '3';
        late += run.late[i] == '1';
    }
    require(late == 0, "steady: no late frame after the warm-up");
    require(twos > 0 && threes > 0, "steady: a mix of 2 and 3");
    // A frame of 1 where the told time ran ahead of the frame (it waits a slot): rare.
    require(twos + threes + 18 >= run.frames.size() - 20, "steady: nearly only 2 and 3");
    const double fps = 900.0 / (static_cast<double>(run.elapsed) / 1e9);
    // Held only on the odd frame of 1 (a slot waited for): within 1 % of its own rate, 38.5 a second against 30.
    require(fps > 1000.0 / 26.0 * 0.99 && fps < 1000.0 / 26.0 * 1.001, "steady: the application is not held");
    // Told spacing: N averages the application's interval in periods.
    const double mean_n = (2.0 * twos + 3.0 * threes) / (twos + threes);
    require(mean_n * 11.111 > 26.0 - 0.3 && mean_n * 11.111 < 26.0 + 0.3, "steady: N averages the frame's interval");
}

// An application faster than min_frames: frames of min_frames, held by what it is ahead.
void hold_tests() {
    Planner planner(model_config(2, 3));
    const Run run = simulate(planner, std::vector<double>(200, 8.0), 1.0, 2);
    std::uint32_t held = 0;
    for (std::size_t i = 30; i < run.steps.size(); ++i) {
        require(run.steps[i].frames == 2, "hold: frames of min_frames");
        held += run.steps[i].hold > 0;
        require(run.steps[i].hold < 3 * kPeriod, "hold: bounded");
        require(run.late[i] == '0', "hold: never late");
    }
    require(held > 140, "hold: the fast application is held");
    const double fps = 200.0 / (static_cast<double>(run.elapsed) / 1e9);
    // Half the display rate (the warm-up's unheld frames lift the average a little).
    require(fps > 44.9 && fps < 46.5, "hold: paced at half the display rate");
}

// Over max_frames: N stays at max_frames and the frames are late (the presenter's late handling, as today).
void over_cap_tests() {
    Planner planner(model_config(1, 3));
    const Run run = simulate(planner, std::vector<double>(100, 42.0), 3.0, 3);
    for (std::size_t i = 10; i < run.steps.size(); ++i) {
        require(run.steps[i].frames == 3, "over cap: N at max_frames");
        require(run.steps[i].hold == 0, "over cap: not held");
    }
}

// 1X: the planner stands aside and starts over (one reset event), and comes back after min_samples samples.
void one_x_tests() {
    Planner planner(model_config(1, 3));
    static_cast<void>(simulate(planner, std::vector<double>(20, 26.0), 3.0, 3));
    require(planner.active(), "1X: active before");
    Ns now = ms(5000.0);
    Step step = planner.decide(now, now, 0, kPeriod, 1);
    require(!step.active && step.event == Event::reset, "1X: reset");
    require(!planner.active(), "1X: inactive");
    step = planner.decide(now + kPeriod, now + kPeriod, 0, kPeriod, 1);
    require(step.event == Event::none, "1X: one reset event");
    step = planner.decide(now + kPeriod, now + kPeriod, 0, kPeriod, 2);
    require(!step.active && step.samples == 0, "1X: samples forgotten");
    // The level argument is the controller's: a stopped period does nothing either.
    step = planner.decide(now, now, 0, 0, 3);
    require(!step.active, "no period: not active");
}

// Too many late frames: adaptive cadence's own level for fallback_hold, then the planner resumes.
void fallback_tests() {
    Config config = model_config(1, 3);
    config.fallback_late = 10;
    config.late_window = 2 * kS;
    config.fallback_hold = 30 * kS;
    Planner planner(config);
    // DCS Control (0212): late frames count only while the planner is active, so they come right after the warm-up,
    // while its samples are in the window (it was 10 s later, the planner already inactive).
    const Run warm = simulate(planner, std::vector<double>(20, 26.0), 3.0, 3);
    const Ns now = ms(1000.0) + warm.elapsed;
    require(planner.active(), "fallback: active after the warm-up");
    for (int i = 0; i < 9; ++i) planner.late(now - ms(10.0 * i));
    Step step = planner.decide(now, now, 0, kPeriod, 2);
    require(step.late == 9 && step.event != Event::fell_back, "fallback: 9 late frames do not trip it");
    planner.late(now);
    step = planner.decide(now, now, 0, kPeriod, 2);
    require(!step.active && step.event == Event::fell_back, "fallback: the tenth does");
    require(planner.fallen_back(now + 29 * kS), "fallback: held 30 s");
    step = planner.decide(now + 29 * kS, now + 29 * kS, 0, kPeriod, 2);
    require(!step.active && step.event == Event::none, "fallback: inactive while held");
    // Samples stay (the late window's frames are old by now): it resumes at once when the hold ends, if the window
    // has samples; here they aged out (4 s window), so it resumes and waits for samples.
    step = planner.decide(now + 31 * kS, now + 31 * kS, 0, kPeriod, 2);
    require(step.event == Event::resumed, "fallback: resumed after the hold");
    // Old late frames (outside the late window) do not trip it.
    Planner other(config);
    static_cast<void>(simulate(other, std::vector<double>(20, 26.0), 3.0, 3));
    for (int i = 0; i < 20; ++i) other.late(ms(1000.0) + ms(10.0 * i));
    const Ns later = ms(1000.0) + 3 * kS;
    step = other.decide(later, later, 0, kPeriod, 2);
    require(step.event != Event::fell_back, "fallback: only late frames within the window");
}

// DCS Control (0212): late frames noted before the planner is active (adaptive cadence's own frames while it warms up
// at a scene's start, or while it is fallen back) never count, and a reset forgets the ones it had. Flight 2026-12-08,
// block 2, arm A: engaged with 8 late frames in the window (a scene start) and fell back 53 ms later at 10, for 30 s.
// The layer's order each frame: late(slip) for what the presenter lost since, then decide().
void late_before_active_tests() {
    Config config = model_config(1, 3);
    config.fallback_late = 10;
    config.late_window = 2 * kS;
    config.fallback_hold = 30 * kS;
    // Warming up: frames of 26 ms, the presenter late for many of them (12 slots) before the planner engages.
    Planner planner(config);
    Ns t = ms(1000.0);
    planner.waited(t);
    bool engaged = false;
    for (int i = 0; i < 40 && !engaged; ++i) {
        planner.late(t, i < 12 ? 1U : 0U);
        const Step step = planner.decide(t, t, 0, kPeriod, 3);
        require(step.event != Event::fell_back, "late before active: never a fallback while warming up");
        engaged = step.event == Event::active;
        if (engaged) {
            require(step.active && step.late == 0, "late before active: engaged with none counted, got " +
                                                       std::to_string(step.late));
        }
        planner.ready(t + ms(26.0));
        t += ms(26.0);
        planner.waited(t);
    }
    require(engaged, "late before active: the planner engaged");
    // Arm A: two more late frames within 53 ms of engaging: 2, not 10.
    planner.late(t, 1);
    Step step = planner.decide(t, t, 0, kPeriod, 3);
    planner.late(t + ms(26.0), 1);
    step = planner.decide(t + ms(26.0), t + ms(26.0), 0, kPeriod, 3);
    require(step.active && step.event != Event::fell_back && step.late == 2,
            "late before active: only the late frames since it engaged count, got " + std::to_string(step.late));
    // Eight more (ten since it engaged): its own late frames trip it as before.
    for (int i = 0; i < 8; ++i) planner.late(t + ms(30.0 + i), 1);
    step = planner.decide(t + ms(40.0), t + ms(40.0), 0, kPeriod, 3);
    require(!step.active && step.event == Event::fell_back && step.late == 10,
            "late before active: ten of its own within the window still fall back");
    // While fallen back nothing is counted either: resumed with none.
    for (int i = 0; i < 12; ++i) planner.late(t + 29 * kS + ms(10.0 * i), 1);
    step = planner.decide(t + 31 * kS, t + 31 * kS, 0, kPeriod, 3);
    require(step.event == Event::resumed && step.late == 0, "late before active: none counted while fallen back");

    // A reset (a scene change) forgets the late frames: 9 before it and 1 after are not 10.
    Planner other(config);
    static_cast<void>(simulate(other, std::vector<double>(20, 26.0), 3.0, 3));
    require(other.active(), "late after reset: active before");
    const Ns now = ms(10000.0);
    for (int i = 0; i < 9; ++i) other.late(now - ms(10.0 * i));
    other.reset();
    // Active again at once: samples since the reset (waits and ends in turn, as reset_pairing_tests).
    Ns r = now;
    other.waited(r);
    for (int i = 0; i < 8; ++i) {
        other.ready(r + ms(25.0));
        r += ms(25.0);
        other.waited(r);
    }
    step = other.decide(r, r, 0, kPeriod, 3);
    require(step.active && step.late == 0, "late after reset: the late frames before the reset are forgotten");
    other.late(r, 1);
    step = other.decide(r + ms(1.0), r + ms(1.0), 0, kPeriod, 3);
    require(step.active && step.event != Event::fell_back && step.late == 1,
            "late after reset: one late frame since, got " + std::to_string(step.late));
    std::cout << "free cadence: late frames count only while the planner is active (0212)\n";
}

// A sample over `stall` (a load) is not taken; samples are ready - the wait before the frame's own.
void sample_tests() {
    Config config = model_config(1, 3);
    config.stall = 250 * kMs;
    Planner planner(config);
    Ns t = ms(1000.0);
    // Waits and ends in DCS's order: it waits for the frame after next, so two waits are outstanding.
    planner.waited(t);
    planner.waited(t + ms(1.0));
    for (int i = 0; i < 10; ++i) {
        planner.ready(t + ms(30.0));       // frame i ends 30 ms after its wait
        planner.waited(t + ms(31.0));      // frame i + 2 waits
        t += ms(30.0);
    }
    Step step = planner.decide(t, t, 0, kPeriod, 2);
    require(step.active && step.samples == 9, "samples: one per frame after the first");
    // ready_k - waited_{k-1}, the wait of the frame before in call order: 60 ms for the second frame (waited at 0,
    // ready at 60), 89 ms from the third on (the frame before waited 1 ms after its own frame before ended). The
    // 0.98-quantile of the nine is the largest: lead = need + margin - period.
    require(step.lead == ms(89.0) + ms(2.0) - kPeriod, "samples: need is ready - the wait before");
    // A stall: not taken.
    planner.ready(t + ms(400.0));
    step = planner.decide(t + ms(400.0), t + ms(400.0), 0, kPeriod, 2);
    require(step.samples == 9, "samples: a stall is not taken");
}

// A reset keeps the waits in flight, so the ends that follow still pair with their own waits.
void reset_pairing_tests() {
    Planner planner(model_config(1, 3));
    Ns t = ms(1000.0);
    planner.waited(t);
    planner.waited(t + ms(1.0));
    planner.reset();
    for (int i = 0; i < 10; ++i) {
        planner.ready(t + ms(25.0));
        planner.waited(t + ms(26.0));
        t += ms(25.0);
    }
    const Step step = planner.decide(t, t, 0, kPeriod, 2);
    // Reset, then active again at once (the samples since are enough): the later event is the one reported.
    require(step.event == Event::active && step.active, "reset: active again");
    planner.reset();
    const Step after = planner.decide(t + ms(30.0), t, 0, kPeriod, 2);
    require(after.event == Event::reset && !after.active, "reset: reported at the next decision while warming up");
    // As sample_tests: 50 ms, then 74 ms (25 + 25 + 24) from the third frame on: the first end after the reset paired
    // with its own wait, not with one issued after the reset.
    require(step.samples == 9 && step.lead == ms(74.0) + ms(2.0) - kPeriod, "reset: pairing kept");
}

// The told time carries the presenter's slip and re-anchors when it left the window a frame can land in.
void told_time_tests() {
    Planner planner(model_config(1, 3));
    const Ns next = ms(50000.0);
    // Samples of 26 ms (frames of 13 ms, waited and ended in turn): lead = 26 + 2 - 11.11 = 16.89 ms.
    for (Ns t = next - ms(13.0 * 20); t < next; t += ms(13.0)) {
        planner.waited(t);
        planner.ready(t + ms(13.0));
    }
    const Ns prev = next + kPeriod;
    Step step = planner.decide(next, next, prev, kPeriod, 2);
    require(step.active, "told: active");
    require(planner.told_time(step, prev, 0, next, kPeriod) == prev + static_cast<Ns>(step.frames) * kPeriod,
            "told: the frame before's plus N periods");
    require(planner.told_time(step, prev, 1, next, kPeriod) == prev + static_cast<Ns>(step.frames + 1) * kPeriod,
            "told: plus a lost slot");
    // Far behind (a stale previous): re-anchored on display_next.
    const Ns stale = next - 20 * kPeriod;
    step = planner.decide(next, next, stale, kPeriod, 2);
    const Ns told = planner.told_time(step, stale, 0, next, kPeriod);
    require(told >= next + kPeriod && told <= next + 5 * kPeriod, "told: re-anchored when behind");
    // Far ahead: re-anchored too.
    const Ns ahead = next + 20 * kPeriod;
    step = planner.decide(next, next, ahead, kPeriod, 2);
    require(planner.told_time(step, ahead, 0, next, kPeriod) <= next + 5 * kPeriod, "told: re-anchored when ahead");
    // An application that waits ahead (a lead of several periods): its told times, as far past display_now as its
    // lead, are advanced, not re-anchored (the window counts from the target).
    {
        Planner deep(model_config(1, 3));
        const Ns start = ms(80000.0);
        // Frames of 26 ms, each ready three frames after its wait: samples of 4 x 26 = 104 ms, lead = 104 + 2 - 11.11.
        for (int i = 0; i < 30; ++i) {
            deep.waited(start + ms(26.0 * i));
            if (i >= 2) {
                deep.ready(start + ms(26.0 * (i + 1)));
            }
        }
        const Ns now = start + ms(26.0 * 30);
        const Ns previous = now + 6 * kPeriod;
        const Step far = deep.decide(now, now, previous, kPeriod, 2);
        require(far.active && far.lead > 6 * kPeriod, "told: a lead of several periods");
        require(deep.told_time(far, previous, 0, now, kPeriod) == previous + static_cast<Ns>(far.frames) * kPeriod,
                "told: advanced within the lead's window");
        const Ns beyond = now + far.lead + 9 * kPeriod;
        require(deep.told_time(far, beyond, 0, now, kPeriod) < beyond, "told: re-anchored past the lead's window");
    }
    Step off{};
    require(planner.told_time(off, prev, 0, next, kPeriod) == 0, "told: 0 when not active");
}

// max_extra_latency: a frame told more than the cap past display_now + level periods is handed back (adaptive
// cadence's level and hold), with capped / uncapped on the change.
void cap_tests() {
    Config config = model_config(1, 3);
    config.max_extra_latency = ms(5.0);
    Planner planner(config);
    const Ns next = ms(60000.0);
    // Samples of 26 ms: lead = 26 + 2 - 11.11 = 16.89 ms.
    for (Ns t = next - ms(13.0 * 20); t < next; t += ms(13.0)) {
        planner.waited(t);
        planner.ready(t + ms(13.0));
    }
    // Planned first (its event is active), then the frame before told 3 periods ahead: N = 1 (and a hold), told
    // next + 4 periods, 2 periods past level 2's.
    Step step = planner.decide(next, next, next + kPeriod, kPeriod, 2);
    require(step.active && step.event == Event::active, "cap: active first");
    step = planner.decide(next, next, next + 3 * kPeriod, kPeriod, 2);
    require(step.capped && !step.active && step.frames == 0 && step.told == 0 && step.hold == 0,
            "cap: over the cap, handed back");
    require(step.event == Event::capped, "cap: capped on the change");
    step = planner.decide(next, next, next + 3 * kPeriod, kPeriod, 2);
    require(step.capped && step.event == Event::none, "cap: capped once");
    // The frame before one period ahead: N = 1, told next + 2 periods, level 2's own: planned.
    step = planner.decide(next, next, next + kPeriod, kPeriod, 2);
    require(step.active && !step.capped && step.frames == 1 && step.event == Event::uncapped, "cap: uncapped");
    // No cap (0): never handed back.
    Planner open(model_config(1, 3));
    for (Ns t = next - ms(13.0 * 20); t < next; t += ms(13.0)) {
        open.waited(t);
        open.ready(t + ms(13.0));
    }
    step = open.decide(next, next, next + 3 * kPeriod, kPeriod, 2);
    require(step.active && !step.capped, "cap: none by default");
}

// GPU-queue guard (Config::synthesis): the next frame's lead adds the (N - 1) synthetics this frame's N queues ahead of
// it, N the smallest that leaves room for them; samples are net of the synthesis queued ahead of their own frame.
void guard_tests() {
    const Ns next = ms(60000.0);
    // Frames every step ms, each ready a step after its wait: a sample (ready - the wait before) of two steps.
    const auto warm = [&](Planner& planner, double sample_ms) {
        const double step_ms = sample_ms / 2.0;
        for (Ns t = next - ms(step_ms * 20); t < next; t += ms(step_ms)) {
            planner.waited(t);
            planner.ready(t + ms(step_ms));
        }
    };
    // Samples of 21 ms: lead = 21 + 2 - 11.11 = 11.89 ms; from the frame before told at next: N = 2 (22.2 ms).
    Planner open(model_config(1, 3));
    warm(open, 21.0);
    Step step = open.decide(next, next, next, kPeriod, 2);
    require(step.active && step.frames == 2, "guard: N 2 without it");
    // 1 ms per synthetic: N 2 queues 1 ahead of the next frame, lead 12.89 ms: still N = 2.
    Config config = model_config(1, 3);
    config.synthesis = ms(1.0);
    Planner guarded(config);
    warm(guarded, 21.0);
    step = guarded.decide(next, next, next, kPeriod, 2);
    require(step.active && step.frames == 2 && step.lead == ms(21.0) + ms(2.0) - kPeriod + ms(1.0),
            "guard: N 2 with room for its synthetic");
    // 11 ms per synthetic: N 2 needs 22.89 ms past next (over 2 periods): N = 3 queues 2 (33.89 ms, over 3 periods): the most, 3, with the lead of 3.
    config.synthesis = ms(11.0);
    Planner heavy(config);
    warm(heavy, 21.0);
    step = heavy.decide(next, next, next, kPeriod, 2);
    require(step.active && step.frames == 3 && step.lead == ms(21.0) + ms(2.0) - kPeriod + ms(22.0),
            "guard: N grows to leave room for the queue");
}

// The quantile is the ceil(q * n)-th smallest, as the model takes it.
void quantile_tests() {
    Config config = model_config(1, 3);
    Planner planner(config);
    Ns t = ms(1000.0);
    planner.waited(t);
    for (int i = 0; i < 50; ++i) {
        planner.ready(t + ms(20.0 + i));    // samples (i >= 1): 20 + i ms
        planner.waited(t);
    }
    const Step step = planner.decide(t + ms(80.0), t, 0, kPeriod, 2);
    require(step.samples == 49, "quantile: 49 samples");
    // ceil(0.98 * 49) = 49: the largest, 69 ms.
    require(step.lead == ms(69.0) + ms(2.0) - kPeriod, "quantile: the ceil(q n)-th smallest");
}


// DCS Control (0219): the layer's time as the planner nets it: the frame thread's calls wherever they fall, another
// thread's only where the frame thread waited to begin (its xrEndFrame's return to its next xrBeginFrame); a union.
void layer_time_tests() {
    LayerTime time;
    time.add(1, LayerTime::Call::end, 10, 20);
    time.add(2, LayerTime::Call::wait, 15, 30);   // the one-ahead wait: counts only within 20..25
    time.add(1, LayerTime::Call::begin, 25, 26);
    time.add(1, LayerTime::Call::end, 40, 45);
    time.add(2, LayerTime::Call::wait, 50, 60);   // after the last end, no begin yet: counts
    time.add(2, LayerTime::Call::wait, 27, 35);   // while the frame works: does not count
    require(time.held(0, 100, 1) == 10 + 5 + 1 + 5 + 10, "layer time: union over the frame thread's waits");
    require(time.held(12, 55, 1) == 8 + 5 + 1 + 5 + 5, "layer time: clipped to the span");
    require(time.held(0, 100, 2) == 20 + 10, "layer time: another frame thread's own calls (a union)");
    time.reset();
    require(time.held(0, 100, 1) == 0, "layer time: reset");
}

Config net_config() {
    Config config = model_config(1, 3);
    config.net_layer_time = true;
    config.end_cost = ms(1.0);
    return config;
}

// Net samples: ready - the wait before - the layer's time over the span + end_cost per xrEndFrame in it. The
// planner's own hold is inside the layer's time and not taken off again.
void net_sample_tests() {
    for (const Ns hold : {Ns{0}, ms(5.0)}) {
        Planner planner(net_config());
        Ns t = ms(1000.0);
        for (int i = 0; i < 10; ++i) {
            planner.waited(t, hold);
            Held held{};
            held.sample = ms(12.0);
            planner.ready(t + ms(25.0), held);
            t += ms(30.0);
        }
        // r_i - w_{i-1} = 55 ms, less 12 ms held, plus 1 ms for the xrEndFrame of frame i-1 inside the span.
        const Step step = planner.decide(t, t, 0, kPeriod, 2);
        require(step.active && step.samples == 9, "net: nine samples");
        require(step.lead == ms(44.0) + ms(2.0) - kPeriod, "net: the game's own time is the need");
    }
    // 0160's rule on the same frames: the larger of the hold and the blocked time off, no end cost.
    Planner old(model_config(1, 3));
    Ns t = ms(1000.0);
    for (int i = 0; i < 10; ++i) {
        old.waited(t);
        old.ready(t + ms(25.0), ms(12.0));
        t += ms(30.0);
    }
    require(old.decide(t, t, 0, kPeriod, 2).lead == ms(43.0) + ms(2.0) - kPeriod, "net: 0160's rule kept");
}

// Warm a planner with samples of `sample` ms (net, nothing held), readies `spacing` ms apart from `t` (count + 1 of
// them): the wait paired with each ready is `sample` before the next ready, so the next sample is `sample`.
Ns warm_net(Planner& planner, Ns t, int count, double sample, double spacing, Ns cycle_held = -1) {
    for (int i = 0; i <= count; ++i) {
        planner.waited(t + 2 * ms(spacing) - ms(sample));
        Held held{};
        held.cycle = cycle_held;
        planner.ready(t + ms(spacing), held);
        t += ms(spacing);
    }
    return t;
}

// Safer start: min_span of samples, none in the first `settle`, no stall over stall_ratio x the median while warming.
void start_tests() {
    Config config = net_config();
    config.min_span = kS;
    Planner span(config);
    Ns t = warm_net(span, ms(1000.0), 20, 30.0, 10.0);
    require(!span.decide(t, t, 0, kPeriod, 2).active, "start: 20 samples over 0.2 s are not enough");
    t = warm_net(span, t, 100, 30.0, 10.0);
    require(span.decide(t, t, 0, kPeriod, 2).active, "start: a second of samples is");

    config = net_config();
    config.settle = kS;
    Planner settle(config);
    t = warm_net(settle, ms(1000.0), 99, 30.0, 20.0);   // readies at 0..1980 ms from the first
    require(settle.decide(t, t, 0, kPeriod, 2).samples == 50, "start: none from the first second");
    settle.reset();
    t = warm_net(settle, t + kS, 49, 30.0, 20.0);
    require(settle.decide(t, t, 0, kPeriod, 2).samples == 0, "start: the reset settles again");

    config = net_config();
    config.stall_ratio = 3;
    config.min_samples = 1000;
    Planner stall(config);
    t = warm_net(stall, ms(1000.0), 10, 20.0, 25.0);
    t = warm_net(stall, t, 0, 100.0, 120.0);   // one sample of 100 ms: over 3 x 20
    t = warm_net(stall, t, 0, 50.0, 60.0);     // one of 50: kept
    require(stall.decide(t, t, 0, kPeriod, 2).samples == 11, "start: a load's stall is not taken");
}

// The first planned frame keeps adaptive cadence's level; the lead moves from there by lead_up / lead_down.
void level_start_tests() {
    Config config = net_config();
    config.start_from_level = true;
    config.lead_up = ms(2.0);
    config.lead_down = ms(0.5);
    Planner planner(config);
    const Ns t = warm_net(planner, ms(1000.0), 10, 30.0, 30.0);
    const Ns told = t + ms(5.0);
    Step step = planner.decide(t, t, told, kPeriod, 3);
    require(step.active && step.event == Event::active && step.frames == 3 && step.told == told + 3 * kPeriod,
            "level start: keeps the level");
    require(step.lead == told + 3 * kPeriod - t, "level start: the lead the level gives");
    step = planner.decide(t, t, told, kPeriod, 3);
    require(step.lead == told + 3 * kPeriod - t - ms(0.5), "level start: lead_down a decision");
    for (int i = 0; i < 200; ++i) {
        step = planner.decide(t, t, told, kPeriod, 3);
    }
    require(step.lead == ms(30.0) + ms(2.0) - kPeriod && step.frames == 2, "level start: the need's lead in time");

    // With the GPU-queue guard and slots the level is still kept (its synthesis inside the level's lead).
    config.synthesis = ms(1.0);
    config.slot_synthetic = true;
    Planner guarded(config);
    const Ns g = warm_net(guarded, ms(1000.0), 10, 30.0, 30.0);
    step = guarded.decide(g, g, g, kPeriod, 2);
    require(step.active && step.frames == 2, "level start: guard keeps the level");
    // And up: by lead_up.
    Planner up(config);
    const Ns u = warm_net(up, ms(1000.0), 10, 60.0, 60.0);
    const Step first = up.decide(u, u, u, kPeriod, 2);
    const Step second = up.decide(u, u, u, kPeriod, 2);
    // (the step's lead carries the guard's synthesis for its own N on top)
    require(second.lead - first.lead ==
                ms(2.0) + (static_cast<Ns>(second.frames) - static_cast<Ns>(first.frames)) * ms(1.0),
            "level start: lead_up a decision");
}

// The downward pull: held at N for pull_after decisions, a frame takes N - 1 where the game's cycle fits it; a late
// frame within a second of a pull doubles the wait. take_second reports the N mix, the pulls and the layer time.
void pull_tests() {
    Config config = net_config();
    config.end_cost = 0;
    config.pull_after = 4;
    Planner planner(config);
    // Samples 35 ms (N = 3 from the lead); readies 30 ms apart of which the layer held 15: a cycle of 15 ms.
    Ns t = warm_net(planner, ms(1000.0), 10, 35.0, 30.0, ms(15.0));
    std::string frames;
    for (int i = 0; i < 14; ++i) {
        const Step step = planner.decide(t, t, t, kPeriod, 3);
        frames.push_back(static_cast<char>('0' + step.frames));
        if (i == 4) {
            planner.late(t + ms(500.0));
        }
        t += ms(10.0);
    }
    require(frames == "33332" "33333333" "2", "pull: N - 1 after the run, later after a late pull: " + frames);
    Second second{};
    require(planner.take_second(t + kS, second), "second: taken after a second");
    require(second.frames[3] == 12 && second.frames[2] == 2 && second.pulls == 2 && second.late == 1,
            "second: the N mix, pulls and late frames");
    require(second.held == ms(15.0) && second.need == ms(35.0), "second: the layer time and the need");
    require(!planner.take_second(t + kS + ms(10.0), second), "second: not again within the second");

    // A cycle that does not fit N - 1: no pull.
    Planner full(config);
    t = warm_net(full, ms(1000.0), 10, 35.0, 30.0, ms(5.0));   // cycle 25 ms > 2 periods - 1 ms
    std::string kept;
    for (int i = 0; i < 10; ++i) {
        kept.push_back(static_cast<char>('0' + full.decide(t, t, t, kPeriod, 3).frames));
    }
    require(kept == "3333333333", "pull: none where the cycle does not fit: " + kept);
}

// The lead's trim: trim_up a second while no frame came late for trim_quiet, at most the margin (and the deep
// pipeline's periods); trim_back per late frame.
void trim_tests() {
    Config config = net_config();
    config.trim_up = ms(1.0);
    config.trim_back = ms(3.0);
    Planner planner(config);
    const Ns t = warm_net(planner, ms(1000.0), 10, 30.0, 30.0);
    const Ns base = ms(30.0) + ms(2.0) - kPeriod;
    require(planner.decide(t, t, 0, kPeriod, 2).lead == base, "trim: none at first");
    require(planner.decide(t + kS, t + kS, 0, kPeriod, 2).lead == base - ms(1.0), "trim: trim_up a second");
    require(planner.decide(t + 3 * kS, t + 3 * kS, 0, kPeriod, 2).lead == base - ms(2.0), "trim: at most the margin");
    planner.late(t + 3 * kS);
    require(planner.decide(t + 3 * kS + kS / 2, t + 3 * kS + kS / 2, 0, kPeriod, 2).lead == base,
            "trim: a late frame gives it back, and it waits trim_quiet");
    // trim_floor: late frames take the lead above the planner's own, down to the floor.
    Config floored = config;
    floored.trim_floor = ms(4.0);
    Planner below(floored);
    const Ns u = warm_net(below, ms(1000.0), 10, 30.0, 30.0);
    require(below.decide(u, u, 0, kPeriod, 2).lead == base, "trim floor: none at first");
    below.late(u);
    require(below.decide(u + kS / 4, u + kS / 4, 0, kPeriod, 2).lead == base + ms(3.0), "trim floor: a late frame adds");
    below.late(u + kS / 2);
    require(below.decide(u + kS / 2 + 1, u + kS / 2 + 1, 0, kPeriod, 2).lead == base + ms(4.0), "trim floor: at most the floor");
    require(planner.decide(t + 4 * kS, t + 4 * kS, 0, kPeriod, 2).lead <= base, "trim: no floor, never above");
}

// DCS's frame loop (flight 2026-12-10, C/B arms): xrWaitFrame for frame k+1 on a second thread right after
// xrEndFrame of frame k-1, and the layer's xrEndFrame returning `rel` before the frame's told time (the presenter's
// capacity), display_now 6 ms ahead (the replay's fit to the B arms). The game works 14 ms a frame (between one and
// two periods). 0160's samples carry the end-frame hold, which tracks the told time: it holds the game. Net of the
// layer's time the planner follows the game's own time.
struct DcsRun {
    std::uint32_t frames[4]{};
    double fps{};
};

// DCS Control (0222): `orphan`, DCS's first wait for a frame it never ends (every flight since 2026-12-10), noted
// before frame 0's; `own`, the layer naming each ready frame's own wait (Planner::own_wait).
DcsRun dcs_loop(bool net, bool orphan = false, bool name_own = false, double work_ms = 14.0) {
    Config config = net ? net_config() : model_config(1, 3);
    config.margin = ms(2.0);
    if (net) {
        config.end_cost = ms(1.0);
        config.start_from_level = true;
        config.lead_up = ms(2.0);
        config.lead_down = ms(0.5);
        config.pull_after = 45;
    }
    Planner planner(config);
    LayerTime time;
    constexpr std::uint32_t kRender = 1, kWait = 2;
    constexpr std::size_t kFrames = 2000;
    const Ns work = ms(work_ms), rel = ms(31.0), e = ms(1.4);
    std::vector<Ns> told(kFrames), exit(kFrames), ready(kFrames), wret(kFrames), begin(kFrames);
    DcsRun run{};
    // The wait for frame k, called at `call` (in time order: before frame k-1 is ready).
    const auto wait_for = [&](std::size_t k, Ns call, Ns gate) {
        const Ns told_prev = k >= 1 ? told[k - 1] : 0;
        // display_now 6 ms ahead of the told chain's steady image (the flight's, tools/fgpace/callreplay.py).
        const Ns display_now = call + ms(6.0);
        const Step step = planner.decide(call, display_now, told_prev, kPeriod, 2, 1);
        told[k] = step.active ? step.told : (told_prev > 0 ? told_prev + 2 * kPeriod : display_now + 2 * kPeriod);
        if (step.active && k >= kFrames / 2) {
            ++run.frames[step.frames];
        }
        // It returns once the frame before began (the layer's pending-begin gate), after the planner's hold.
        wret[k] = std::max(call + ms(0.1), gate) + (step.active ? step.hold : 0);
        planner.waited(wret[k], step.active ? step.hold : 0);
        time.add(kWait, LayerTime::Call::wait, call, wret[k]);
    };
    if (orphan) {
        planner.waited(ms(990.0));
    }
    wait_for(0, ms(1000.0), 0);
    for (std::size_t k = 0; k < kFrames; ++k) {
        // Frame k begins once xrEndFrame of k-1 returned and its own wait did.
        begin[k] = std::max(k >= 1 ? exit[k - 1] + ms(0.2) : 0, wret[k]);
        time.add(kRender, LayerTime::Call::begin, begin[k], begin[k] + ms(0.1));
        // The wait for frame k+1: right after xrEndFrame of k-1, on the wait thread.
        if (k + 1 < kFrames) {
            wait_for(k + 1, (k >= 1 ? exit[k - 1] : begin[k]) + ms(0.2), begin[k] + ms(0.05));
        }
        ready[k] = begin[k] + ms(0.1) + work;
        if (name_own) {
            planner.own_wait(wret[k]);
        }
        if (net) {
            Held held{};
            const Ns from = planner.sample_from(), own = planner.own_from(), cycle = planner.cycle_from();
            held.sample = from > 0 ? time.held(from, ready[k], kRender) : 0;
            held.own = own > 0 ? time.held(own, ready[k], kRender) : 0;
            held.cycle = cycle > 0 ? time.held(cycle, ready[k], kRender) : -1;
            planner.ready(ready[k], held);
        } else {
            planner.ready(ready[k]);
        }
        exit[k] = std::max(ready[k] + e, told[k] - rel);
        time.add(kRender, LayerTime::Call::end, ready[k], exit[k]);
    }
    run.fps = 1e9 * static_cast<double>(kFrames / 2 - 1) / static_cast<double>(ready[kFrames - 1] - ready[kFrames / 2]);
    return run;
}

void dcs_loop_tests() {
    const DcsRun old = dcs_loop(false);
    const DcsRun fixed = dcs_loop(true);
    std::cout << "dcs loop: 0160 " << old.frames[1] << "/" << old.frames[2] << "/" << old.frames[3] << " " << old.fps
              << " fps; 0219 " << fixed.frames[1] << "/" << fixed.frames[2] << "/" << fixed.frames[3] << " " << fixed.fps
              << " fps\n";
    // 0160: the samples carry the hold, which tracks the told time: the game (14 ms a frame) is held to 2 periods
    // on average, half its frames told 3. 0219: never 3, 1 for most frames, the game's own rate.
    require(old.frames[3] > 300 && old.fps < 46.0,
            "dcs loop: 0160 holds the game (" + std::to_string(old.frames[3]) + " at 3, " + std::to_string(old.fps) +
                " fps)");
    require(fixed.frames[3] == 0 && fixed.frames[1] > fixed.frames[2] && fixed.fps > 60.0,
            "dcs loop: 0219 plans by the game's own time (" + std::to_string(fixed.frames[1]) + "/" +
                std::to_string(fixed.frames[2]) + "/" + std::to_string(fixed.frames[3]) + ", " +
                std::to_string(fixed.fps) + " fps)");
}

// DCS Control (0222): a ready pairs with its own wait (Planner::own_wait), whatever waits came before it that no frame
// ended. Flight 2026-12-11 11:06 (a2engage): DCS's first wait is for a frame it never ends; paired in call order
// every sample then spanned a frame more (the need 76 ms where its own was 60) and N = 3 held at 30 fps.
void own_wait_tests() {
    // The pairing (net_sample_tests' frames): 44 ms with its own wait, whatever wait came first.
    for (const bool orphan : {false, true}) {
        for (const bool own : {false, true}) {
            Planner planner(net_config());
            Ns t = ms(1000.0);
            if (orphan) {
                planner.waited(t - ms(500.0));
            }
            for (int i = 0; i < 10; ++i) {
                planner.waited(t);
                if (own) {
                    planner.own_wait(t);
                }
                Held held{};
                held.sample = ms(12.0);
                planner.ready(t + ms(25.0), held);
                t += ms(30.0);
            }
            const Step step = planner.decide(t, t, 0, kPeriod, 2);
            const bool paired = !orphan || own;
            require(step.active && (paired ? step.lead == ms(44.0) + ms(2.0) - kPeriod
                                           : step.lead > ms(44.0) + ms(2.0) - kPeriod),
                    std::string("own wait: ") + (orphan ? "orphan" : "none") + (own ? ", named" : ", call order"));
        }
    }
    // Its own wait not outstanding (a ready the planner never saw the wait of): call order stands.
    Planner planner(net_config());
    planner.waited(ms(1000.0));
    planner.own_wait(ms(999.0));
    require(planner.own_from() == ms(1000.0), "own wait: unknown, nothing dropped");
    planner.waited(ms(1010.0));
    planner.own_wait(ms(1010.0));
    require(planner.own_from() == ms(1010.0), "own wait: the earlier wait dropped");
    // DCS's loop as the flights run it (the game 18 ms a frame, between one and two periods; tests/dcs_loop): with
    // the start's orphan wait, in call order the need grows by a frame and the game is held near 3; named, as with no
    // orphan at all.
    const DcsRun clean = dcs_loop(true, false, false, 18.0);
    const DcsRun orphaned = dcs_loop(true, true, false, 18.0);
    const DcsRun named = dcs_loop(true, true, true, 18.0);
    std::cout << "own wait: no orphan " << clean.frames[1] << "/" << clean.frames[2] << "/" << clean.frames[3] << " "
              << clean.fps << " fps; orphan in call order " << orphaned.frames[1] << "/" << orphaned.frames[2] << "/"
              << orphaned.frames[3] << " " << orphaned.fps << " fps; orphan named " << named.frames[1] << "/"
              << named.frames[2] << "/" << named.frames[3] << " " << named.fps << " fps\n";
    require(named.frames[1] == clean.frames[1] && named.frames[2] == clean.frames[2] &&
                named.frames[3] == clean.frames[3],
            "own wait: the orphan named changes nothing");
    require(orphaned.fps < clean.fps - 5.0, "own wait: in call order the orphan holds the game");
}

// DCS Control (0220): the live switch's decision (mode_of_bits, live_switch).
void live_switch_tests() {
    // The bits: slots count only under free cadence.
    require(mode_of_bits(0) == Mode{false, false}, "bits 0: off");
    require(mode_of_bits(1) == Mode{true, false}, "bits 1: free cadence");
    require(mode_of_bits(3) == Mode{true, true}, "bits 3: free cadence with slots");
    require(mode_of_bits(2) == Mode{false, false}, "bits 2: slots without free cadence are nothing");
    require(bits_of_mode(Mode{true, true}) == 3U && bits_of_mode(Mode{true, false}) == 1U &&
                bits_of_mode(Mode{false, false}) == 0U,
            "bits of a mode");
    // No reading, or the mode already running: nothing.
    require(live_switch(-1, Mode{}, true).kind == LiveSwitchKind::none, "no reading");
    require(live_switch(0, Mode{}, true).kind == LiveSwitchKind::none, "off while off");
    require(live_switch(2, Mode{}, true).kind == LiveSwitchKind::none, "slots alone while off is off");
    require(live_switch(3, Mode{true, true}, true).kind == LiveSwitchKind::none, "on while on");
    // Every move between the three modes, both ways.
    const Mode modes[3] = {Mode{false, false}, Mode{true, false}, Mode{true, true}};
    for (const Mode& from : modes) {
        for (const Mode& to : modes) {
            const LiveSwitch change = live_switch(static_cast<int>(bits_of_mode(to)), from, true);
            if (from == to) {
                require(change.kind == LiveSwitchKind::none, "same mode: no switch");
            } else {
                require(change.kind == LiveSwitchKind::switched && change.to == to, "a move between modes");
            }
        }
    }
    // Free cadence cannot run without adaptive cadence: asked for, ignored; off while off is still nothing.
    LiveSwitch ignored = live_switch(1, Mode{}, false);
    require(ignored.kind == LiveSwitchKind::ignored && ignored.to == Mode{true, false}, "no adaptive cadence: ignored");
    ignored = live_switch(3, Mode{}, false);
    require(ignored.kind == LiveSwitchKind::ignored && ignored.to == Mode{true, true}, "no adaptive cadence: slots too");
    require(live_switch(0, Mode{}, false).kind == LiveSwitchKind::none, "no adaptive cadence: off is nothing");
}

} // namespace

// DCS Control (0225): a late frame is one late frame, however many slots the presenter lost for it. The layer calls
// late(now, slip) with the slots lost since the frame before (openxr_layer.cpp), then decide().
void hitch_tests() {
    // One hitch of 10 slots (111 ms at 90 Hz: a stutter, not a scene change): no fallback, the planner stays active.
    Config config = model_config(1, 3);
    config.fallback_late = 10;
    config.late_window = 2 * kS;
    config.fallback_hold = 30 * kS;
    Planner planner(config);
    const Run warm = simulate(planner, std::vector<double>(20, 26.0), 3.0, 3);
    const Ns now = ms(1000.0) + warm.elapsed;
    require(planner.active(), "hitch: active after the warm-up");
    planner.late(now, 10);
    Step step = planner.decide(now, now, 0, kPeriod, 2);
    require(step.late == 1, "hitch: 10 lost slots are one late frame, got " + std::to_string(step.late));
    require(step.event != Event::fell_back && !planner.fallen_back(now + kS),
            "hitch: one hitch of 10 slots does not fall back for 30 s");
    // A call without a lost slot is no late frame.
    planner.late(now + ms(11.0), 0);
    step = planner.decide(now + ms(11.0), now + ms(11.0), 0, kPeriod, 2);
    require(step.late == 1, "hitch: no slot lost, no late frame");
    // Nine more late frames of several slots each (ten frames in the window): a pathological run still falls back.
    for (int i = 1; i <= 8; ++i) planner.late(now + ms(22.0 * i), 2);
    step = planner.decide(now + ms(180.0), now + ms(180.0), 0, kPeriod, 2);
    require(step.late == 9 && step.event != Event::fell_back, "hitch: nine late frames do not trip it");
    planner.late(now + ms(200.0), 3);
    step = planner.decide(now + ms(200.0), now + ms(200.0), 0, kPeriod, 2);
    require(!step.active && step.event == Event::fell_back && step.late == 10,
            "hitch: ten late frames within the window fall back as before");

    // The trim, with the layer's values (3 ms back a late frame, 10 ms floor, 0.5 ms a second after 2 s quiet): one
    // hitch of 10 slots takes one step, not the whole floor.
    Config trimmed = net_config();
    trimmed.trim_up = ms(0.5);
    trimmed.trim_back = ms(3.0);
    trimmed.trim_floor = ms(10.0);
    Planner below(trimmed);
    const Ns u = warm_net(below, ms(1000.0), 10, 30.0, 30.0);
    const Ns base = ms(30.0) + ms(2.0) - kPeriod;
    require(below.decide(u, u, 0, kPeriod, 2).lead == base, "hitch trim: none at first");
    below.late(u, 10);
    const Ns after = below.decide(u + kS / 4, u + kS / 4, 0, kPeriod, 2).lead;
    require(after == base + ms(3.0), "hitch trim: 10 lost slots give one trim_back, got " +
                                         std::to_string(after - base) + " ns over the base");
    std::cout << "free cadence: a hitch of many slots is one late frame (0225)\n";
}

int main() {
    try {
        hitch_tests(); // DCS Control (0225)
        live_switch_tests(); // DCS Control (0220)
        golden_tests();
        warm_up_tests();
        steady_rate_tests();
        hold_tests();
        over_cap_tests();
        one_x_tests();
        fallback_tests();
        late_before_active_tests(); // DCS Control (0212)
        sample_tests();
        reset_pairing_tests();
        told_time_tests();
        cap_tests();
        guard_tests();
        quantile_tests();
        layer_time_tests(); // DCS Control (0219)
        net_sample_tests();
        start_tests();
        level_start_tests();
        pull_tests();
        trim_tests();
        dcs_loop_tests();
        own_wait_tests(); // DCS Control (0222)
    } catch (const std::exception& error) {
        std::cerr << "free_cadence_tests failed: " << error.what() << '\n';
        return 1;
    }
    std::cout << "free_cadence_tests passed\n";
    return 0;
}
