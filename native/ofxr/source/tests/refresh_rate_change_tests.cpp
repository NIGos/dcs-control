// The headset's refresh rate changed while frames are generated: what the application is told (xrfg::latency::
// retime_display_time_correction, cadence_told_time).
#include "xrfg/latency_control.hpp"

#include <cstdint>
#include <deque>
#include <exception>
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

// The headset's refresh rate changes while frames of `depth` periods are in
// the queue: how far the told time is off at the end, and the real frames
// until it is right.
struct RefreshChange {
    Nanoseconds off{};
    int frames{};
};
RefreshChange refresh_change(Nanoseconds from, Nanoseconds to, std::int64_t depth) {
    DisplayTimeCorrector corrector;
    std::deque<Nanoseconds> told(3, 0);
    RefreshChange change{};
    for (int frame = -300; frame < 600; ++frame) {
        const Nanoseconds period = frame < 0 ? from : to;
        told.push_back(corrector.correction);
        observe_presented(corrector, depth * period - told.front(), period);
        told.pop_front();
        change.off = depth * period - corrector.correction;
        if (frame >= 0 && change.off != 0) {
            change.frames = frame + 1;
        }
    }
    return change;
}

void refresh_rate_change_tests() {
    constexpr Nanoseconds k72 = 13'888'889;
    constexpr Nanoseconds k80 = 12'500'000;
    constexpr Nanoseconds k120 = 8'333'333;
    require(display_period_changed(kPeriod, k72) && display_period_changed(k72, kPeriod) &&
            display_period_changed(k72, k80) && display_period_changed(k80, kPeriod) &&
            display_period_changed(kPeriod, k120),
        "refresh rate: the usual ones are told apart");
    require(!display_period_changed(kPeriod, kPeriod * 104 / 100) &&
            !display_period_changed(kPeriod, kPeriod * 96 / 100) &&
            !display_period_changed(0, kPeriod) && !display_period_changed(kPeriod, 0),
        "refresh rate: noise and a period not known are no change");
    // Right with the first real frame, whatever the rates and the depth.
    for (const Nanoseconds from : {k72, k80, kPeriod, k120}) {
        for (const Nanoseconds to : {k72, k80, kPeriod, k120}) {
            for (std::int64_t depth = 0; depth <= DisplayTimeCorrector::kMaxPeriods; ++depth) {
                const auto change = refresh_change(from, to, depth);
                require(change.off == 0 && change.frames == 0,
                    "refresh rate: the told time follows at once, " + std::to_string(change.off) +
                        " ns off, " + std::to_string(change.frames) + " frames");
            }
        }
    }
    DisplayTimeCorrector corrector;
    corrector.correction = 3 * kPeriod;
    corrector.last_period = kPeriod;
    corrector.learned[1] = 2 * kPeriod;
    corrector.count = 7;
    // A noisy smallest period, 0.2 ms down in steps: nothing is dropped, and
    // the rate it is measured against does not creep along.
    for (Nanoseconds noise = 0; noise <= 200'000; noise += 50'000) {
        require(!retime_display_time_correction(corrector, kPeriod - noise), "refresh rate: noise");
    }
    require(corrector.correction == 3 * kPeriod && corrector.learned[1] == 2 * kPeriod &&
            corrector.count == 7 && corrector.last_period == kPeriod,
        "refresh rate: noise changes nothing");
    const auto step = observe_presented(corrector, 40 * kMillisecond, k72);
    require(step.changed && !step.window_closed && step.before == 3 * kPeriod && step.after == 3 * k72,
        "refresh rate: the step says what moved");
    require(corrector.learned[1] == -1 && corrector.count == 0 &&
            corrector.skip == DisplayTimeCorrector::kSettleSamples && corrector.last_period == k72,
        "refresh rate: what was learned is dropped, the queue settles");
    // A switch of shape or a slot taken before the next real frame is shown.
    corrector.learned[1] = 2 * k72;
    require(rebase_display_time_correction(corrector, 1, 2 * kPeriod, 2 * kPeriod, kPeriod) == 3 * kPeriod,
        "refresh rate: a switch restores nothing learned at the old one");
    require(rebase_display_time_for_depth(corrector, 3, 1, k72) == 4 * k72,
        "refresh rate: a slot taken adds one of the new periods");
    // Adaptive cadence's told time, stepped on over a rise of the rate, stays
    // off the new grid by a part of a period; started over it is on it.
    const Nanoseconds old_grid = 100 * k72;
    const Nanoseconds estimate = 126 * kPeriod;
    require((cadence_told_time(old_grid, 1, 0, estimate, kPeriod) - estimate) % kPeriod != 0 &&
            cadence_told_time(0, 1, 0, estimate, kPeriod) == estimate,
        "refresh rate: the cadence's told time has to start over");
}

} // namespace

int main() {
    try {
        refresh_rate_change_tests();
        std::cout << "Refresh rate change tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
