// callreplay: OFXR's free cadence planner (xrfg/free_cadence.hpp) on DCS's own call timings - the replay behind
// tools/fgpace/callreplay.py. Where replay_free.cpp runs the planner on the step-0 model's serial application (one
// thread, released at its wait), this runs DCS's frame loop as a flight log shows it:
//   - the wait thread calls xrWaitFrame for frame k right after the render thread's xrEndFrame of frame k-2 returns
//     (one frame ahead), once the render thread has begun frame k-1 (the layer's pending-begin gate) and not while
//     the render thread's xrEndFrame holds the frame lock (end-frame serialisation); the planner decides there and
//     may hold the wait thread (Step::hold, at most two periods);
//   - the render thread begins frame k once its xrEndFrame of k-1 returned and the wait for k did, works W_k (its own
//     time between xrBeginFrame and xrEndFrame, from the log), and is ready at xrEndFrame's entry, no sooner than the
//     GPU allows (the frame before's ready plus the GPU-bound frame time Tg_k, fgmodel's);
//   - the layer's xrEndFrame returns at the later of the frame's own floor (e_k: the layer's work there) and the
//     presenter's release, `rel` before the frame's shown time (the capacity the pair waits for: measured on the C
//     and B arms alike, see callreplay.py --calibrate);
//   - frame k is late where it is ready (plus `tail`) after the first synthetic after the frame before (its shown
//     time plus a period, less `synth`); the slots it loses push it and come back in the next told time (slip).
// Display times are on the steady timeline plus S (display_now = now + S).
// Policy: adaptive (adaptive cadence's level and hold, no planner) or planner (every decision the planner's; frames
// it does not plan keep the level). Net: 0 ready(at) - the layer before 0219 (its blocked log held none of a free
// frame's xrEndFrame, flight 2026-12-10); 1 ready(at, Held) from a LayerTime of the replayed calls (0219).
//
// DCS Control (0223): `min_frames`, the planner's Config::min_frames (1: the header's default; the layer sets 2 from
// 0223).
// DCS Control (0222): `orphan` waits noted before frame 0 (frames DCS waited for and never ended), `own_wait` each
// ready frame's own wait named to the planner (Planner::own_wait, the 0222 header). Open loop: lines
// "call wcall wret bentry bexit eentry eexit" (ns, a flight's own calls, test_callreplay_own_wait.py) instead of the
// frame lines: the planner is fed the calls as they were (its decisions change nothing) and prints, once a second,
// "second <ms> <need ns> <samples>": the need it took from them (with net=1, the 0219 header).
// Input (stdin): "cfg key=value ..." then one line per frame "W g bd dw wd e Tg" (integer ns); a line "reset" resets
// the planner there (a scene change). Output: one line per frame
//   k active N hold wcall wret bentry ready exit told shown lost event lead samples
// then "end". Build: scripts/msvc.cmd cl /std:c++20 /O2 /EHsc /I <include dir with xrfg/free_cadence.hpp>
//   tools/fgpace/callreplay.cpp /Fe:<exe> (callreplay.py --build does it for the patched and the unpatched header).
#include "xrfg/free_cadence.hpp"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace fc = xrfg::latency::free_cadence;

namespace {

struct Frame {
    fc::Ns W{}, g{}, bd{}, dw{}, wd{}, e{}, Tg{};
    bool reset_before{};
};

struct Call {
    fc::Ns wcall{}, wret{}, bentry{}, bexit{}, eentry{}, eexit{};
};

struct Out {
    bool active{};
    std::uint32_t N{};
    fc::Ns hold{}, wcall{}, tw{}, wret{}, bentry{}, bexit{}, ready{}, exit{}, told{}, shown{};
    std::int64_t lost{};
    std::uint32_t event{};
    fc::Ns lead{};
    std::uint32_t samples{};
    bool decided{}, returned{}, begun{}, readied{};
};

fc::Ns ceil_div(fc::Ns v, fc::Ns d) { return v <= 0 ? -((-v) / d) : (v + d - 1) / d; }

}  // namespace

int main() {
    std::string line;
    std::map<std::string, long long> cfg{
        {"P", 11'111'111}, {"S", 0}, {"Slate", -1'000'000'000}, {"rel", 40'000'000}, {"tail", 3'000'000}, {"synth", 2'000'000},
        {"policy", 1}, {"level", 2}, {"net", 0}, {"depth", 1}, {"margin", 2'000'000}, {"synthesis", 1'000'000},
        {"slots", 1}, {"min_samples", 5}, {"window", 4'000'000'000LL}, {"fallback_late", 10},
        {"stall", 250'000'000}, {"hold_cap", 2}, {"end_cost", 0}, {"min_span", 0}, {"settle", 0},
        {"stall_ratio", 0}, {"from_level", 0}, {"lead_up", 0}, {"lead_down", 0}, {"pull_after", 0},
        {"pull_margin", 1'000'000}, {"trim_up", 0}, {"trim_back", 0}, {"trim_quiet", 2'000'000'000}, {"trim_floor", 0},
        {"orphan", 0}, {"own_wait", 0}, {"queued", -1}, {"min_frames", 1}};
    std::vector<Frame> frames;
    std::vector<Call> calls;
    bool pending_reset = false;
    while (std::getline(std::cin, line)) {
        std::istringstream in(line);
        std::string head;
        if (!(in >> head)) continue;
        if (head == "cfg") {
            for (std::string kv; in >> kv;) {
                const auto eq = kv.find('=');
                if (eq != std::string::npos) cfg[kv.substr(0, eq)] = std::stoll(kv.substr(eq + 1));
            }
            continue;
        }
        if (head == "reset") {
            pending_reset = true;
            continue;
        }
        if (head == "call") {
            Call c{};
            in >> c.wcall >> c.wret >> c.bentry >> c.bexit >> c.eentry >> c.eexit;
            calls.push_back(c);
            continue;
        }
        Frame f{};
        f.W = std::stoll(head);
        in >> f.g >> f.bd >> f.dw >> f.wd >> f.e >> f.Tg;
        f.reset_before = pending_reset;
        pending_reset = false;
        frames.push_back(f);
    }
    const fc::Ns P = cfg["P"], S = cfg["S"], rel = cfg["rel"], tail = cfg["tail"], synth = cfg["synth"];
    // The late rule's own offset (where the presenter needs a frame against display_now's timeline); S unless given.
    const fc::Ns s_late = cfg["Slate"] > -1'000'000'000 ? cfg["Slate"] : S;
    const bool use_planner = cfg["policy"] != 0;
    const std::uint32_t level = static_cast<std::uint32_t>(cfg["level"]);
    fc::Config config{};
    config.margin = cfg["margin"];
    config.synthesis = cfg["synthesis"];
    config.slot_synthetic = cfg["slots"] != 0;
    config.min_samples = static_cast<std::uint32_t>(cfg["min_samples"]);
    config.window = cfg["window"];
    config.fallback_late = static_cast<std::uint32_t>(cfg["fallback_late"]);
    config.stall = cfg["stall"];
    // DCS Control (0223): the fewest periods a planned frame takes (the layer sets 2 from 0223: no 1X frame inside
    // a 2X/3X stream; 1 before, the header's default).
    config.min_frames = static_cast<std::uint32_t>(cfg["min_frames"]);
#ifdef XRFG_FREE_CADENCE_0219
    config.net_layer_time = cfg["net"] != 0;
    config.end_cost = cfg["end_cost"];
    config.min_span = cfg["min_span"];
    config.settle = cfg["settle"];
    config.stall_ratio = static_cast<std::uint32_t>(cfg["stall_ratio"]);
    config.start_from_level = cfg["from_level"] != 0;
    config.lead_up = cfg["lead_up"];
    config.lead_down = cfg["lead_down"];
    config.pull_after = static_cast<std::uint32_t>(cfg["pull_after"]);
    config.pull_margin = cfg["pull_margin"];
    config.trim_up = cfg["trim_up"];
    config.trim_back = cfg["trim_back"];
    config.trim_quiet = cfg["trim_quiet"];
    config.trim_floor = cfg["trim_floor"];
    fc::LayerTime layer_time;
#else
    if (cfg["net"] != 0) {
        std::cerr << "net=1 needs the 0219 header\n";
        return 2;
    }
#endif
    fc::Planner planner(config);
    // DCS's waits at the session's start for frames it never ends (`orphan`; one on the 2026-12-10 and 2026-12-11
    // flights: its first xrWaitFrame's frame is never submitted), noted before frame 0's: paired in call order, every
    // ready then takes the wait before its own. `own_wait` (0222): each ready frame's own wait named to the planner.
    for (long long i = 0; use_planner && i < cfg["orphan"]; ++i) planner.waited(1'000'000 + i);
#ifndef XRFG_FREE_CADENCE_0222
    if (cfg["own_wait"] != 0) {
        std::cerr << "own_wait=1 needs the 0222 header\n";
        return 2;
    }
#endif
#ifdef XRFG_FREE_CADENCE_0219
    if (!calls.empty()) {
        // Open loop: every call at its own time, in time order (a frame's wait, its begin, its ready, its end's
        // return); the layer's calls go into LayerTime as the layer records them (at their return).
        enum Kind { kDecide = 0, kWaited = 1, kBegun = 2, kReady = 3, kEnded = 4 };
        std::vector<std::pair<fc::Ns, std::pair<int, std::size_t>>> events;
        for (std::size_t k = 0; k < calls.size(); ++k) {
            const Call& c = calls[k];
            events.push_back({c.wcall, {kDecide, k}});
            events.push_back({c.wret, {kWaited, k}});
            events.push_back({c.bexit, {kBegun, k}});
            events.push_back({c.eentry, {kReady, k}});
            events.push_back({c.eexit, {kEnded, k}});
        }
        std::stable_sort(events.begin(), events.end());
        fc::LayerTime calls_time;
        constexpr std::uint32_t kRenderThread = 1, kWaitThread = 2;
        // (The `orphan` waits are noted above, before any call.)
        std::ostringstream out;
        for (const auto& [t, what] : events) {
            const Call& c = calls[what.second];
            switch (what.first) {
            case kDecide: {
                (void)planner.decide(t, t + S, 0, P, level, static_cast<std::uint32_t>(cfg["depth"]));
                fc::Second second{};
                if (planner.take_second(t, second)) {
                    out << "second " << t / 1'000'000 << ' ' << second.need << ' '
                        << second.frames[1] + second.frames[2] + second.frames[3] << '\n';
                }
                break;
            }
            case kWaited:
                planner.waited(t, 0);
                calls_time.add(kWaitThread, fc::LayerTime::Call::wait, c.wcall, c.wret);
                break;
            case kBegun:
                calls_time.add(kRenderThread, fc::LayerTime::Call::begin, c.bentry, c.bexit);
                break;
            case kReady: {
#ifdef XRFG_FREE_CADENCE_0222
                if (cfg["own_wait"] != 0) planner.own_wait(c.wret);
#endif
                fc::Held held{};
                const fc::Ns from = planner.sample_from(), own_from = planner.own_from(), cycle_from = planner.cycle_from();
                held.sample = from > 0 && from < t ? calls_time.held(from, t, kRenderThread) : 0;
                held.own = own_from > 0 && own_from < t ? calls_time.held(own_from, t, kRenderThread) : 0;
                held.cycle = cycle_from > 0 && cycle_from < t ? calls_time.held(cycle_from, t, kRenderThread) : -1;
                planner.ready(t, held);
                // The synthetics the frame's pair queued, where the caller gives them (`queued`, -1: none).
                if (cfg["queued"] >= 0) planner.queued(static_cast<std::uint32_t>(cfg["queued"]));
                break;
            }
            default:
                calls_time.add(kRenderThread, fc::LayerTime::Call::end, c.eentry, c.eexit);
                break;
            }
        }
        out << "end\n";
        std::cout << out.str();
        return 0;
    }
#endif
    const std::size_t n = frames.size();
    std::vector<Out> o(n);
    constexpr std::uint32_t kRender = 1, kWait = 2;
    std::int64_t slip = 0;          // slots lost since the last decision
    std::size_t kw = 0, kwr = 0, kb = 0, kr = 0;
    const auto exit_of = [&](std::ptrdiff_t k) -> fc::Ns { return k < 0 ? 0 : o[static_cast<std::size_t>(k)].exit; };
    const fc::Ns kNever = INT64_MAX;
    while (kr < n) {
        // Candidate times of the next event of each kind (kNever: not yet possible).
        fc::Ns t_call = kNever, t_ret = kNever, t_begin = kNever, t_ready = kNever;
        if (kw < n && (kw < 2 || kr >= kw - 1) && (kw < 1 || kb >= kw)) {
            // Its call follows the xrEndFrame of k-2 (exit known once k-2 is ready); the pending-begin gate: begin k-1.
            const fc::Ns call = exit_of(static_cast<std::ptrdiff_t>(kw) - 2) + frames[kw].dw;
            fc::Ns at = std::max(call, kw >= 1 ? o[kw - 1].bentry : 0);
            // End-frame serialisation: not inside the render thread's xrEndFrame of k-1 (a ready of k-1 that comes
            // first is taken first: its candidate time is the earlier).
            if (kw >= 1 && kr >= kw && o[kw - 1].ready <= at && at < o[kw - 1].exit) at = o[kw - 1].exit;
            t_call = at;
            o[kw].wcall = call;
        }
        if (kwr < kw) t_ret = o[kwr].wret;
        if (kb < n && kb < kwr && (kb == 0 || kr >= kb)) t_begin = std::max(kb == 0 ? 0 : o[kb - 1].exit + frames[kb].g, o[kb].wret);
        if (kr < kb) t_ready = std::max(o[kr].bexit + frames[kr].W, kr >= 1 ? o[kr - 1].ready + frames[kr].Tg : 0);
        const fc::Ns t = std::min({t_call, t_ret, t_begin, t_ready});
        if (t == kNever) {
            std::cerr << "replay stalled at frame " << kr << "\n";
            return 3;
        }
        if (t == t_ready) {
            Out& f = o[kr];
            f.ready = t;
            if (use_planner) {
#ifdef XRFG_FREE_CADENCE_0222
                if (cfg["own_wait"] != 0) planner.own_wait(f.wret);
#endif
#ifdef XRFG_FREE_CADENCE_0219
                if (config.net_layer_time) {
                    fc::Held held{};
                    const fc::Ns from = planner.sample_from(), own_from = planner.own_from(),
                                 cycle_from = planner.cycle_from();
                    held.sample = from > 0 && from < t ? layer_time.held(from, t, kRender) : 0;
                    held.own = own_from > 0 && own_from < t ? layer_time.held(own_from, t, kRender) : 0;
                    held.cycle = cycle_from > 0 && cycle_from < t ? layer_time.held(cycle_from, t, kRender) : -1;
                    planner.ready(t, held);
                } else {
                    planner.ready(t);
                }
#else
                planner.ready(t);
#endif
                // The pair's synthetics (free_slots: the real frame's slot one more).
                planner.queued(f.N == 0 ? 0 : (config.slot_synthetic ? f.N : f.N - 1));
            }
            // Late against the first synthetic after the frame before (on the display timeline).
            const fc::Ns prev_shown = kr >= 1 ? o[kr - 1].shown : 0;
            f.shown = kr >= 1 ? std::max(f.told, prev_shown + P) : f.told;
            if (kr >= 1) {
                const fc::Ns deadline = prev_shown + P - synth;
                const fc::Ns at = t + tail + s_late;
                if (at > deadline) {
                    f.lost = ceil_div(at - deadline, P);
                    f.shown += f.lost * P;
                    slip += f.lost;
                }
            }
            f.exit = std::max(t + frames[kr].e, f.shown - rel);
#ifdef XRFG_FREE_CADENCE_0219
            layer_time.add(kRender, fc::LayerTime::Call::end, t, f.exit);
#endif
            f.readied = true;
            ++kr;
        } else if (t == t_begin) {
            Out& f = o[kb];
            f.bentry = t;
            f.bexit = t + frames[kb].bd;
#ifdef XRFG_FREE_CADENCE_0219
            layer_time.add(kRender, fc::LayerTime::Call::begin, f.bentry, f.bexit);
#endif
            f.begun = true;
            ++kb;
        } else if (t == t_ret) {
            Out& f = o[kwr];
            if (use_planner) planner.waited(f.wret, f.hold);
#ifdef XRFG_FREE_CADENCE_0219
            layer_time.add(kWait, fc::LayerTime::Call::wait, f.wcall, f.wret);
#endif
            f.returned = true;
            ++kwr;
        } else {
            Out& f = o[kw];
            f.tw = t;
            if (frames[kw].reset_before && use_planner) planner.reset();
            const fc::Ns told_prev = kw >= 1 ? o[kw - 1].told : 0;
            const fc::Ns display_now = t + S;
            std::uint32_t N = level;
            fc::Ns told = told_prev > 0 ? told_prev + (static_cast<fc::Ns>(level) + slip) * P : display_now + level * P;
            fc::Ns hold = 0;
            if (use_planner) {
                if (slip > 0) planner.late(t, static_cast<std::uint32_t>(slip));
                const fc::Step step = planner.decide(t, display_now, told_prev, P, level,
                                                     static_cast<std::uint32_t>(cfg["depth"]));
                const fc::Ns planned = planner.told_time(step, told_prev, slip, display_now, P);
                f.event = static_cast<std::uint32_t>(step.event);
                f.samples = step.samples;
                f.lead = step.lead;
                if (step.active && planned > 0) {
                    f.active = true;
                    N = step.frames;
                    told = planned;
                    hold = std::min<fc::Ns>(step.hold, cfg["hold_cap"] * P);
                }
            }
            slip = 0;
            f.N = N;
            f.told = told;
            f.hold = hold;
            f.wret = t + frames[kw].wd + hold;
            f.decided = true;
            ++kw;
        }
    }
    std::ostringstream out;
    for (std::size_t k = 0; k < n; ++k) {
        const Out& f = o[k];
        out << k << ' ' << (f.active ? 1 : 0) << ' ' << f.N << ' ' << f.hold << ' ' << f.wcall << ' ' << f.wret << ' '
            << f.bentry << ' ' << f.ready << ' ' << f.exit << ' ' << f.told << ' ' << f.shown << ' ' << f.lost << ' '
            << f.event << ' ' << f.lead << ' ' << f.samples << '\n';
    }
    out << "end\n";
    std::cout << out.str();
    return 0;
}
