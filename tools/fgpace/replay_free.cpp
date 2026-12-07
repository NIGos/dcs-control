// replay_free: OFXR's free cadence planner (patch 0160, xrfg/free_cadence.hpp) on frame sequences, for the check that
// the planner decides what the step-0 model (fgmodel.simulate_grid) decides.
//
// Input (stdin), one stretch per line:  P_ms tail_ms synth_ms n_min n_cap default_frames cap_ms gpu_ms guard align_ms
// T1_ms ...  (align_ms: 0200's align hold, Config::align, 0 off; the model is tools/fgpace/judder.sim_plan's 'prev'
// hold.)
// (gpu_ms: GPU time of one synthetic - the N - 1 synthetics of a frame delay the next frame's readiness by
// (N - 1) * gpu_ms, the model's physics; guard 1: the planner counts it, Config::synthesis = gpu_ms.)
// (cap_ms: max_extra_latency, 0 none; a frame handed back keeps default_frames and today's hold, modelled as a start no
// earlier than the previous frame's start + N periods, as fgmodel._grid.)
// Output (stdout), one line per stretch: N:late per frame, space separated ("2:0 3:1 ...").
// The physics (start times, readiness, late frames and the slots they lose) are the model's; every decision (N, the
// hold) is the planner's. Build, after the OFXR fork is patched (0160 adds the header):
//   scripts/msvc.cmd cl /std:c++20 /O2 /EHsc /I external/ofxr-djules75/include tools/fgpace/replay_free.cpp
#include "xrfg/free_cadence.hpp"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fc = xrfg::latency::free_cadence;

static fc::Ns ms(double value) { return static_cast<fc::Ns>(std::llround(value * 1e6)); }

int main() {
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream in(line);
        double p_ms = 0, tail_ms = 0, synth_ms = 0, cap_ms = 0, gpu_ms = 0, align_ms = 0;
        int guard = 0;
        std::uint32_t n_min = 1, n_cap = 3, default_frames = 3;
        if (!(in >> p_ms >> tail_ms >> synth_ms >> n_min >> n_cap >> default_frames >> cap_ms >> gpu_ms >> guard >>
              align_ms)) {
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
        config.fallback_late = 1U << 30; // the model has no fallback
        config.max_extra_latency = ms(cap_ms);
        config.synthesis = guard != 0 ? ms(gpu_ms) : 0;
        config.align = ms(align_ms);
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
        for (const double t_ms : frames) {
            const fc::Ns t = ms(t_ms);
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
            if (have_prev) {
                const fc::Ns deadline = told_prev + period - synth;
                if (done > deadline) {
                    late = true;
                    const fc::Ns lost = (done - deadline + period - 1) / period;
                    told += lost * period;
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
