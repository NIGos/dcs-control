// DCS Control (0160): free cadence's planner (xrfg/free_cadence.hpp).
#include "xrfg/free_cadence.hpp"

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

} // namespace

int main() {
    try {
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
    } catch (const std::exception& error) {
        std::cerr << "free_cadence_tests failed: " << error.what() << '\n';
        return 1;
    }
    std::cout << "free_cadence_tests passed\n";
    return 0;
}
