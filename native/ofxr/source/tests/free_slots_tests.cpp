// DCS Control (0210): free cadence's slots (xrfg/free_slots.hpp) and the planner's slot accounting
// (free_cadence.hpp Config::slot_synthetic, Planner::queued()).
#include "xrfg/free_cadence.hpp"
#include "xrfg/free_slots.hpp"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = xrfg::latency::free_slots;
namespace fc = xrfg::latency::free_cadence;
using fs::Ns;

void require(bool pass, const std::string& message) {
    if (!pass) {
        throw std::runtime_error(message);
    }
}

constexpr Ns kMs = 1'000'000;
constexpr Ns kP = 10 * kMs; // a round period, for hand-checked numbers

bool near(float value, double expected) { return std::fabs(static_cast<double>(value) - expected) < 1e-5; }

void helper_tests() {
    // The defaults: the model's winner (g0.5_0_e1_c10_t3_o).
    const fs::Config defaults{};
    require(defaults.rate == 500'000 && defaults.margin == 0 && defaults.eps == kMs && defaults.eps_previous == 0 &&
                defaults.cap == 10 * kMs && defaults.pull == -1 && defaults.ofxr_shape,
            "defaults: the winner");
    require(fs::half(7) == 3 && fs::half(-7) == -4 && fs::half(-8) == -4 && fs::half(0) == 0, "half: floor(v / 2)");
    require(fs::ceil_div(1, 10) == 1 && fs::ceil_div(10, 10) == 1 && fs::ceil_div(11, 10) == 2, "ceil_div: up");
    require(fs::ceil_div(0, 10) == 0 && fs::ceil_div(-15, 10) == -1, "ceil_div: zero and below");
    // Deadline t_{k-1} + period - margin = 100 + 10 - 2 = 108 ms.
    require(fs::expected_skip(108 * kMs, 100 * kMs, kP, 2 * kMs) == 0, "skip: ready at the deadline");
    require(fs::expected_skip(108 * kMs + 1, 100 * kMs, kP, 2 * kMs) == 1, "skip: a nanosecond late loses a slot");
    require(fs::expected_skip(123 * kMs, 100 * kMs, kP, 2 * kMs) == 2, "skip: 15 ms late loses two");
    require(fs::expected_skip(200 * kMs, 100 * kMs, 0, 2 * kMs) == 0, "skip: no period, no skip");
}

fs::Config raw_config() {
    fs::Config config{};
    config.margin = kMs;
    config.eps = 0;
    config.cap = -1;
    config.ofxr_shape = false;
    return config;
}

// u0 = 0 shown at t0 = 50, u1 = 25 told for 70 (two slots): band [70 - 25, 60 - 0] = [45, 60], L starts at its middle
// 52.5; slot 60 shows 7.5 (f 0.3), slot 70 shows 17.5 (f 0.7).
void pair_tests() {
    fs::Slot out[fs::Controller::kMaxSlots]{};
    fs::Controller plain(raw_config());
    require(!plain.started(), "pair: not started");
    require(plain.pair(0, 50 * kMs, 25 * kMs, 2, 0, kP, out) == 2, "pair: two synthetics");
    require(plain.started() && plain.latency() == 52'500'000, "pair: L at the band's middle");
    const Ns plain_bottom = plain.band_bottom(); // DCS Control (0219)
    const Ns plain_latency = plain.latency();
    require(out[0].display == 60 * kMs && out[0].content == 7'500'000 && out[0].kind == fs::Kind::synthetic &&
                near(out[0].fraction, 0.3),
            "pair: first slot");
    require(out[1].display == 70 * kMs && out[1].content == 17'500'000 && out[1].kind == fs::Kind::synthetic &&
                near(out[1].fraction, 0.7),
            "pair: last slot");
    plain.reset();
    require(!plain.started(), "pair: reset starts over");

    // eps 10 ms: 17.5 lies within it of u1 = 25, the last slot is the real frame k.
    fs::Config config = raw_config();
    config.eps = 10 * kMs;
    fs::Controller eps(config);
    require(eps.pair(0, 50 * kMs, 25 * kMs, 2, 0, kP, out) == 1, "eps: one synthetic");
    require(out[1].kind == fs::Kind::real_current && out[1].content == 25 * kMs && near(out[1].fraction, 1.0),
            "eps: the real frame in the last slot");
    // OFXR's shape keeps a real frame in the last slot of two.
    config.ofxr_shape = true;
    fs::Controller eps_shaped(config);
    require(eps_shaped.pair(0, 50 * kMs, 25 * kMs, 2, 0, kP, out) == 1 && out[1].kind == fs::Kind::real_current,
            "shape: real frame kept in the last slot");

    // eps_previous 10 ms: 7.5 lies within it of u0 = 0: the real frame k-1 again; OFXR's shape draws it as the
    // synthetic at fraction 0 (content u0).
    config = raw_config();
    config.eps_previous = 10 * kMs;
    fs::Controller previous(config);
    require(previous.pair(0, 50 * kMs, 25 * kMs, 2, 0, kP, out) == 1 && out[0].kind == fs::Kind::real_previous &&
                out[0].content == 0,
            "eps_previous: the real frame k-1 again");
    config.ofxr_shape = true;
    fs::Controller previous_shaped(config);
    require(previous_shaped.pair(0, 50 * kMs, 25 * kMs, 2, 0, kP, out) == 2 &&
                out[0].kind == fs::Kind::synthetic && out[0].content == 0 && near(out[0].fraction, 0.0),
            "shape: real frame k-1 drawn as the synthetic at 0");

    // A pair of one slot (u0 = 0 at 50, u1 = 8 for 60): band [52, 60], L 56, content 4. With eps 5 ms the slot is the
    // real frame; OFXR's shape always presents a one-slot pair as its synthetic (at fraction 1).
    config = raw_config();
    config.eps = 5 * kMs;
    fs::Controller one(config);
    require(one.pair(0, 50 * kMs, 8 * kMs, 1, 0, kP, out) == 0 && out[0].kind == fs::Kind::real_current,
            "one slot: the real frame without the shape");
    config.ofxr_shape = true;
    fs::Controller one_shaped(config);
    require(one_shaped.pair(0, 50 * kMs, 8 * kMs, 1, 0, kP, out) == 1 && out[0].kind == fs::Kind::synthetic &&
                out[0].content == 8 * kMs && near(out[0].fraction, 1.0),
            "shape: one slot is its synthetic");

    // A skip: two slots shown after one expected lost, at t0 + 2 P and t0 + 3 P.
    fs::Controller skipped(raw_config());
    require(skipped.pair(0, 50 * kMs, 25 * kMs, 2, 1, kP, out) == 2, "skip: two slots written");
    require(out[0].display == 70 * kMs && out[1].display == 80 * kMs, "skip: the slots after the lost one");
    require(out[1].content <= 25 * kMs && out[0].content < out[1].content, "skip: content rises, within the pair");

    // cap 0: L at the band's bottom (the lowest latency): the last slot shows u1 exactly.
    config = raw_config();
    config.cap = 0;
    fs::Controller capped(config);
    static_cast<void>(capped.pair(0, 50 * kMs, 25 * kMs, 2, 0, kP, out));
    require(capped.latency() == 45 * kMs && out[1].content == 25 * kMs, "cap 0: L at the band's bottom");
    // DCS Control (0219): the band bottom (t_k - u_k), for record 42: L above it.
    require(capped.band_bottom() == 45 * kMs && plain_bottom == 45 * kMs && plain_latency - plain_bottom == 7'500'000,
            "band bottom: t_k - u_k");
}

// Random pairs: every slot's content lies within the pair and rises, fractions match it, and OFXR's shape leaves a
// real frame only in the last slot of two or more (the model agreement, compare_replay.py, checks every decision).
void fuzz_tests() {
    std::mt19937 rng(11);
    for (int shape = 0; shape < 2; ++shape) {
        for (int config_index = 0; config_index < 4; ++config_index) {
            fs::Config config{};
            config.ofxr_shape = shape != 0;
            config.rate = (config_index + 1) * 250'000;
            config.margin = config_index % 2 == 0 ? 0 : kMs;
            config.eps = config_index * 500'000;
            config.eps_previous = config_index == 3 ? kMs : 0;
            config.cap = config_index == 2 ? 8 * kMs : -1;
            fs::Controller controller(config);
            Ns u0 = 0, t0 = 40 * kMs;
            for (int k = 0; k < 4000; ++k) {
                const auto count = static_cast<std::uint32_t>(1 + rng() % 3);
                const auto skip = static_cast<std::uint32_t>(rng() % 7 == 0 ? 1 + rng() % 2 : 0);
                const Ns step = 5 * kMs + static_cast<Ns>(rng() % (35 * kMs));
                const Ns u1 = u0 + step;
                fs::Slot out[fs::Controller::kMaxSlots]{};
                const std::uint32_t synthetics = controller.pair(u0, t0, u1, count, skip, kP, out);
                std::uint32_t counted = 0;
                for (std::uint32_t i = 0; i < count; ++i) {
                    const fs::Slot& slot = out[i];
                    require(slot.display == t0 + static_cast<Ns>(skip + i + 1) * kP, "fuzz: display times");
                    require(slot.content >= u0 && slot.content <= u1, "fuzz: content within the pair");
                    require(i == 0 || slot.content >= out[i - 1].content, "fuzz: content rises");
                    require(slot.fraction >= 0.0F && slot.fraction <= 1.0F, "fuzz: fraction in 0..1");
                    const double f = static_cast<double>(slot.content - u0) / static_cast<double>(u1 - u0);
                    require(std::fabs(static_cast<double>(slot.fraction) - f) < 1e-4, "fuzz: fraction of the content");
                    counted += slot.kind == fs::Kind::synthetic ? 1U : 0U;
                    if (config.ofxr_shape) {
                        require(slot.kind != fs::Kind::real_previous, "fuzz: shape draws k-1 as a synthetic");
                        require(slot.kind != fs::Kind::real_current || (i + 1 == count && count > 1),
                                "fuzz: shape leaves a real frame only in the last of two or more");
                    }
                }
                require(counted == synthetics, "fuzz: the synthetics returned");
                u0 = u1;
                t0 += static_cast<Ns>(count + skip) * kP;
                if (k % 500 == 499) {
                    controller.reset();
                }
            }
        }
    }
}

// The planner: with slot_synthetic, the lead counts N synthetics for N (the real frame's slot too); queued() replaces
// N - 1 in the next frame's sample.
void planner_tests() {
    constexpr fc::Ns period = 11'111'111;
    const fc::Ns next = 60'000 * kMs;
    const auto warm = [&](fc::Planner& planner) {
        for (fc::Ns t = next - 21 * kMs * 10; t < next; t += 21 * kMs / 2) {
            planner.waited(t);
            planner.ready(t + 21 * kMs / 2);
        }
    };
    fc::Config config{};
    config.margin = 2 * kMs;
    config.min_frames = 1;
    config.max_frames = 3;
    config.stall = 1000 * fc::kS;
    config.fallback_late = 1U << 30;
    config.synthesis = kMs;
    fc::Planner open(config);
    warm(open);
    fc::Step step = open.decide(next, next, next, period, 2);
    require(step.active && step.frames == 2 && step.lead == 21 * kMs + 2 * kMs - period + kMs,
            "planner: N 2 queues one synthetic");
    config.slot_synthetic = true;
    fc::Planner slots(config);
    warm(slots);
    step = slots.decide(next, next, next, period, 2);
    require(step.active && step.frames == 2 && step.lead == 21 * kMs + 2 * kMs - period + 2 * kMs,
            "planner: with slots N 2 queues two");

    // queued(): frames every 10 ms, each ready 14 ms after its wait (samples of 24 ms), each pair queuing q
    // synthetics of 1 ms ahead of the next frame: the samples are taken net of them.
    const auto run = [&](int q) {
        fc::Planner planner(config);
        fc::Ns t = next;
        fc::Step last{};
        for (int i = 0; i < 30; ++i) {
            last = planner.decide(t, t, 0, period, 2);
            planner.waited(t);
            planner.ready(t + 14 * kMs);
            if (q >= 0) {
                planner.queued(static_cast<std::uint32_t>(q));
            }
            t += 10 * kMs;
        }
        return last;
    };
    const fc::Step none = run(0), three = run(3), unset = run(-1);
    require(none.active && three.active && unset.active, "queued: active");
    require(none.frames == three.frames && none.frames == unset.frames, "queued: same N");
    require(none.lead - three.lead == 3 * kMs, "queued: three synthetics ahead come off the sample");
    // Not said: N - 1 of the planner's last level (2): one synthetic.
    require(none.lead - unset.lead == kMs, "queued: not said, N - 1");
}

// DCS Control (0210): a frame's content time (frame_content) and a placeable pair. The flight of 2026-12-08 (arm
// a2slots_a2_b): free cadence holds no xrEndFrame, so the hold's release (the snapshot's released_at_ns) stood at the
// last held frame's while free cadence ran; with it as u, the first free pair was placed and no other (four records
// 42 a=1 in seven minutes, one per engagement; 41 a=3 never). Replayed here as the layer keeps the times: three
// frames held at 3 periods (each released by its hold, in xrEndFrame), then free frames of 2.6 periods (released at
// their xrWaitFrame's return). u by the hold alone places one free pair; u by frame_content places every one, and
// the controller then gives each a band and fractions inside the pair.
void release_tests() {
    require(fs::frame_content(5, 9) == 9 && fs::frame_content(5, 0) == 5 && fs::frame_content(0, 0) == 0,
            "frame_content: the free frame's own release, else the hold's");
    require(fs::placeable(1, 2) && !fs::placeable(2, 2) && !fs::placeable(3, 2) && !fs::placeable(0, 2),
            "placeable: both known, increasing");

    struct Frame {
        Ns hold_release{};  // ProjectionSnapshot::released_at_ns (application_released_at at its xrEndFrame)
        Ns free_release{};  // PendingApplicationFrame::waited_ns where no hold released it (0: a held frame)
    };
    constexpr Ns kPeriod = 11'111'111;
    constexpr int kHeld = 3;
    constexpr int kFree = 40;
    Ns application_released_at = 1'000 * kMs; // moved by a hold only
    Ns now = application_released_at;
    std::vector<Frame> frames;
    for (int k = 0; k < kHeld + kFree; ++k) {
        const bool free = k >= kHeld;
        Frame frame{};
        if (free) {
            now += 26 * kMs + (k % 3) * kMs; // its xrWaitFrame returns: the frame starts
            frame.free_release = now;
        }
        frame.hold_release = application_released_at; // taken at its xrEndFrame, before any hold
        if (!free) {
            now += 3 * kPeriod;
            application_released_at = now; // its hold releases the next frame
        }
        frames.push_back(frame);
    }
    int by_hold = 0;
    int by_frame = 0;
    fs::Controller controller{};
    fs::Slot out[fs::Controller::kMaxSlots]{};
    Ns t0 = 2'000 * kMs;
    for (int k = kHeld; k < kHeld + kFree; ++k) {
        const Frame& previous = frames[static_cast<std::size_t>(k - 1)];
        const Frame& current = frames[static_cast<std::size_t>(k)];
        by_hold += fs::placeable(previous.hold_release, current.hold_release) ? 1 : 0;
        const Ns u0 = fs::frame_content(previous.hold_release, previous.free_release);
        const Ns u1 = fs::frame_content(current.hold_release, current.free_release);
        if (!fs::placeable(u0, u1)) {
            continue;
        }
        ++by_frame;
        const std::uint32_t count = (u1 - u0) > 28 * kMs ? 3U : 2U;
        const std::uint32_t synthetics = controller.pair(u0, t0, u1, count, 0, kPeriod, out);
        require(synthetics >= count - 1 && synthetics <= count, "release: a pair's synthetics");
        for (std::uint32_t i = 0; i < count; ++i) {
            require(out[i].fraction >= 0.0F && out[i].fraction <= 1.0F && out[i].content >= u0 &&
                        out[i].content <= u1,
                    "release: every slot inside its pair");
        }
        t0 += static_cast<Ns>(count) * kPeriod;
    }
    require(by_hold == 1, "release: by the hold's release one free pair is placeable (the flight's bug), got " +
                              std::to_string(by_hold));
    require(by_frame == kFree, "release: by each frame's own release every free pair is placeable, got " +
                                   std::to_string(by_frame));
}

} // namespace

int main() {
    try {
        helper_tests();
        pair_tests();
        fuzz_tests();
        planner_tests();
        release_tests(); // DCS Control (0210)
    } catch (const std::exception& error) {
        std::cerr << "free_slots_tests failed: " << error.what() << '\n';
        return 1;
    }
    std::cout << "free_slots_tests passed\n";
    return 0;
}
