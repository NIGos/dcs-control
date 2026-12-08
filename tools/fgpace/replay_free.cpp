// replay_free: OFXR's free cadence planner (patch 0160, xrfg/free_cadence.hpp) on frame sequences, for the check that
// the planner decides what the step-0 model (fgmodel.simulate_grid) decides.
//
// Input (stdin), one stretch per line:
//   P_ms tail_ms synth_ms n_min n_cap default_frames cap_ms gpu_ms guard fallback_late late_window_ms fallback_hold_ms
//   T1_ms ...
// (fallback_late: Config::fallback_late, 0 none - the model's default; the slots the frame before lost are noted
// with Planner::late at the frame's decision, before it, as the layer does with the presenter's slip.)
// (gpu_ms: GPU time of one synthetic - the N - 1 synthetics of a frame delay the next frame's readiness by
// (N - 1) * gpu_ms, the model's physics; guard 1: the planner counts it, Config::synthesis = gpu_ms.)
// (cap_ms: max_extra_latency, 0 none; a frame handed back keeps default_frames and today's hold, modelled as a start no
// earlier than the previous frame's start + N periods, as fgmodel._grid.)
// Output (stdout), one line per stretch: N:late per frame, space separated ("2:0 3:1 ...").
// The physics (start times, readiness, late frames and the slots they lose) are the model's; every decision (N, the
// hold) is the planner's. Build, after the OFXR fork is patched (0160 adds the header):
//   scripts/msvc.cmd cl /std:c++20 /O2 /EHsc /I external/ofxr-djules75/include tools/fgpace/replay_free.cpp
#include "xrfg/free_cadence.hpp"
#include "xrfg/free_slots.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fc = xrfg::latency::free_cadence;

static fc::Ns ms(double value) { return static_cast<fc::Ns>(std::llround(value * 1e6)); }

// DCS Control (0210): free cadence's slots (xrfg/free_slots.hpp), the model tools/fgpace/slots.py sim_slots. Line:
//   slots P S G_guard G_real S_late throttle pred_tail hold_pair rate margin eps eps_prev cap pull shape  T1@tail1 ...
// every value integer nanoseconds (pred_tail, cap, pull: -1 none); T@tail: the frame's time and its GPU tail.
// Output: per frame N:late, and for a frame that ends a pair :lost:skip:kind/content,kind/content,...
static std::string replay_slots(std::istringstream& in) {
    namespace fs = xrfg::latency::free_slots;
    fc::Ns period = 0, synth = 0, gpu_guard = 0, gpu_real = 0, synth_late = 0, pred_tail = -1;
    long long throttle = 0, hold_pair = 1, shape = 1;
    fs::Config slots_config{};
    if (!(in >> period >> synth >> gpu_guard >> gpu_real >> synth_late >> throttle >> pred_tail >> hold_pair >>
          slots_config.rate >> slots_config.margin >> slots_config.eps >> slots_config.eps_previous >>
          slots_config.cap >> slots_config.pull >> shape)) {
        return {};
    }
    slots_config.ofxr_shape = shape != 0;
    std::vector<std::pair<fc::Ns, fc::Ns>> frames;
    for (std::string token; in >> token;) {
        const auto at = token.find('@');
        frames.emplace_back(std::stoll(token.substr(0, at)), std::stoll(token.substr(at + 1)));
    }
    fc::Config config{};
    config.window = 4 * fc::kS;
    config.quantile = 0.98;
    config.min_samples = 5;
    config.margin = synth;
    config.min_frames = 1;
    config.max_frames = 3;
    config.stall = 1000 * fc::kS;
    config.fallback_late = 1U << 30;
    config.synthesis = gpu_guard;
    config.slot_synthetic = true;
    fc::Planner planner(config);
    fs::Controller controller(slots_config);
    std::vector<fc::Ns> dones;
    std::uint32_t queued_before = 0;
    fc::Ns u = 0, u_prev = 0, told_prev = 0;
    bool have_prev = false;
    std::ostringstream out;
    for (const auto& [t, tail] : frames) {
        fc::Ns hold = 0;
        if (throttle > 0 && dones.size() >= static_cast<std::size_t>(throttle)) {
            const fc::Ns h = std::max<fc::Ns>(0, dones[dones.size() - static_cast<std::size_t>(throttle)] - u);
            hold += h;
            u += h;
        }
        const fc::Step step = planner.decide(u, u, have_prev ? told_prev : 0, period, 3);
        std::uint32_t n = 3;
        fc::Ns told = (have_prev ? told_prev : u) + 3 * period;
        if (step.active) {
            n = step.frames;
            told = step.told;
            hold += step.hold;
            u += step.hold;
        }
        planner.waited(u, hold);
        const fc::Ns ahead = gpu_guard * static_cast<fc::Ns>(queued_before);
        const fc::Ns done = u + t + tail + gpu_real * static_cast<fc::Ns>(queued_before);
        fc::Ns lost = 0;
        std::uint32_t skip = 0;
        if (have_prev) {
            const fc::Ns deadline = told_prev + period - synth_late;
            if (done > deadline) {
                lost = (done - deadline + period - 1) / period;
            }
            if (pred_tail >= 0) {
                skip = fs::expected_skip(u + t + pred_tail + ahead, told_prev, period, synth);
                if (hold_pair != 0) {
                    lost = std::max<fc::Ns>(lost, skip);
                }
            }
            told += lost * period;
        }
        planner.ready(done);
        out << n << ':' << (lost > 0 ? 1 : 0);
        if (have_prev) {
            fs::Slot slots[fs::Controller::kMaxSlots]{};
            queued_before = controller.pair(u_prev, told_prev, u, n, skip, period, slots);
            out << ':' << lost << ':' << skip << ':';
            for (std::uint32_t i = 0; i < n; ++i) {
                out << (i ? "," : "") << static_cast<int>(slots[i].kind) << '/' << slots[i].content;
            }
        } else {
            queued_before = 0;
        }
        planner.queued(queued_before);
        out << ' ';
        dones.push_back(done);
        told_prev = told;
        have_prev = true;
        u_prev = u;
        u += t;
    }
    return out.str();
}

int main() {
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream in(line);
        if (line.rfind("slots ", 0) == 0) {
            std::string tag;
            in >> tag;
            std::cout << replay_slots(in) << '\n';
            continue;
        }
        double p_ms = 0, tail_ms = 0, synth_ms = 0, cap_ms = 0, gpu_ms = 0;
        int guard = 0;
        std::uint32_t n_min = 1, n_cap = 3, default_frames = 3, fallback_late = 0;
        double late_window_ms = 0, fallback_hold_ms = 0;
        if (!(in >> p_ms >> tail_ms >> synth_ms >> n_min >> n_cap >> default_frames >> cap_ms >> gpu_ms >> guard >>
              fallback_late >> late_window_ms >> fallback_hold_ms)) {
            continue;
        }
        std::vector<double> frames;
        for (double t = 0; in >> t;) frames.push_back(t);
        fc::Config config{};
        config.window = 4 * fc::kS;
        config.quantile = 0.98;
        config.min_samples = 5;
        config.margin = ms(synth_ms);
        config.min_frames = n_min;
        config.max_frames = n_cap;
        config.stall = 1000 * fc::kS; // the model takes every sample
        // DCS Control (0212): the model's fallback where the line asks for one (0: none).
        config.fallback_late = fallback_late != 0 ? fallback_late : 1U << 30;
        config.late_window = ms(late_window_ms);
        config.fallback_hold = ms(fallback_hold_ms);
        config.max_extra_latency = ms(cap_ms);
        config.synthesis = guard != 0 ? ms(gpu_ms) : 0;
        const fc::Ns gpu = ms(gpu_ms);
        std::uint32_t n_last = 0;
        fc::Planner planner(config);
        const fc::Ns period = ms(p_ms);
        const fc::Ns tail = ms(tail_ms);
        const fc::Ns synth = ms(synth_ms);
        fc::Ns u = 0;
        fc::Ns u_prev = 0;
        fc::Ns told_prev = 0;
        bool have_prev = false;
        std::ostringstream out;
        std::uint32_t lost_prev = 0;
        for (const double t_ms : frames) {
            const fc::Ns t = ms(t_ms);
            if (lost_prev > 0) {
                planner.late(u, lost_prev);
            }
            const fc::Step step = planner.decide(u, u, have_prev ? told_prev : 0, period, 3);
            std::uint32_t n = 0;
            fc::Ns told = 0;
            fc::Ns hold = 0;
            if (step.active) {
                n = step.frames;
                told = step.told;
                hold = step.hold;
                u += step.hold;
            } else {
                n = default_frames;
                told = (have_prev ? told_prev : u) + static_cast<fc::Ns>(n) * period;
                if (step.capped && have_prev) {
                    hold = std::max<fc::Ns>(0, u_prev + static_cast<fc::Ns>(n) * period - u);
                    u += hold;
                }
            }
            planner.waited(u, hold);
            const fc::Ns done = u + t + tail + gpu * static_cast<fc::Ns>(n_last > 1 ? n_last - 1 : 0);
            n_last = n;
            bool late = false;
            lost_prev = 0;
            if (have_prev) {
                const fc::Ns deadline = told_prev + period - synth;
                if (done > deadline) {
                    late = true;
                    const fc::Ns lost = (done - deadline + period - 1) / period;
                    told += lost * period;
                    lost_prev = static_cast<std::uint32_t>(lost);
                }
            }
            planner.ready(done);
            out << n << ':' << (late ? 1 : 0) << ' ';
            told_prev = told;
            have_prev = true;
            u_prev = u;
            u += t;
        }
        std::cout << out.str() << '\n';
    }
    return 0;
}
