// DCS Control (0292): xrfg/compositor_pacing.hpp. A compositor that starts to
// compose a fixed time before each refresh, and the presenter's own steps: a
// quarter of the error per real frame outside a quarter of a millisecond.
#include "xrfg/compositor_pacing.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>

using ns = std::chrono::nanoseconds;
using Pacing = xrfg::CompositorPacing;

namespace {
int failures = 0;
void expect(bool condition, const char* what) {
    if (!condition) { std::cerr << "FAILED: " << what << '\n'; ++failures; }
}
constexpr ns ms(double value) { return ns{static_cast<std::int64_t>(value * 1e6)}; }

struct Flight { double shown{}; double left_ms{}; };
// Two seconds at 90 Hz, a real and a generated frame in turn, handed over with
// 0.6 ms of jitter; `start` is how long before the refresh the compositor
// starts. A frame goes to the first start at or after its hand-over, and of two
// that go to the same one the later is shown. The last second is counted.
Flight fly(double start_ms, bool follow, double seed_left_ms) {
    const ns refresh{11'111'111}, start = ms(start_ms);
    Pacing pacing;
    ns shift{ms(11.111111) - ms(seed_left_ms)}, margin = Pacing::kUsualMargin;
    std::int64_t last_taken = -1; int shown = 0, counted = 0; double left_total = 0;
    std::uint32_t noise = 12345;
    for (int frame = 0; frame < 180; ++frame) {
        noise = noise * 1664525U + 1013904223U;
        const ns jitter = ms((static_cast<double>(noise >> 16) / 65535.0 - .5) * 1.2);
        const ns at = refresh * frame + shift + jitter; // refreshes are at whole multiples
        const std::int64_t taken = (at + start + refresh - ns{1}) / refresh; // the refresh it is composed for
        if (frame >= 90) { ++counted; shown += taken != last_taken; }
        last_taken = taken;
        const ns left = refresh * (frame + 1) - at;
        if (follow) pacing.note_start(static_cast<float>((refresh - start).count() / 1e6), refresh);
        if (frame % 2 == 0) continue; // a generated frame moves nothing
        if (frame >= 90) left_total += left.count() / 1e6 / 45.0;
        if (follow) margin = pacing.margin(refresh);
        const ns error = left - margin;
        if (error > ms(.25) || error < -ms(.25)) shift += error / 4;
    }
    return {static_cast<double>(shown) / counted, left_total};
}

// Real frames until a hand-over that came a whole refresh early is back.
int frames_to_recover(bool at_once, ns refresh, int refreshes = 1) {
    Pacing pacing; ns left = Pacing::kUsualMargin + refresh * refreshes;
    for (int frame = 1; frame < 100; ++frame) {
        ns error = left - Pacing::kUsualMargin;
        if (at_once) { const ns whole = pacing.whole_refreshes(error, refresh); error -= whole; left -= whole; }
        if (error > ms(.25) || error < -ms(.25)) left -= error / 4;
        if (left - Pacing::kUsualMargin < refresh / 2) return frame;
    }
    return 100;
}
} // namespace

int main() {
    // The usual compositor, 4.0 to 5.0 ms before the refresh: 3 ms stays, exactly.
    for (const double start : {4.0, 4.4, 5.0}) {
        Pacing pacing;
        for (int i = 0; i < 40; ++i) pacing.note_start(static_cast<float>(11.111111 - start), ns{11'111'111});
        expect(pacing.margin(ns{11'111'111}) == Pacing::kUsualMargin, "a start 4 to 5 ms before the refresh keeps 3 ms");
    }
    // 3.1 ms, as measured on a PlayStation VR2: with 3 ms frames are lost, following the start none is.
    for (const double seed : {.8, 3.0, 6.5, 10.0}) {
        const auto fixed = fly(3.1, false, seed), followed = fly(3.1, true, seed);
        expect(fixed.shown < .9, "3 ms on a compositor that starts at 3.1 ms loses frames");
        expect(followed.shown > .999, "following the start shows every frame");
        expect(std::abs(followed.left_ms - 2.1) < .3, "about 1 ms after the start");
        expect(fly(4.4, true, seed).shown > .999 && fly(4.4, false, seed).shown > .999, "nothing lost at 4.4 ms either way");
    }
    // Never closer to the refresh than 1.5 ms, and 120 Hz by its own refresh.
    Pacing late; for (int i = 0; i < 15; ++i) late.note_start(9.6F, ns{11'111'111});
    expect(late.margin(ns{11'111'111}) == Pacing::kLeastMargin, "a start 1.5 ms before the refresh stops at 1.5 ms");
    Pacing fast; for (int i = 0; i < 15; ++i) fast.note_start(5.2333333F, ns{8'333'333});
    expect(std::abs((fast.margin(ns{8'333'333}) - ms(2.1)).count()) < 1000, "120 Hz");
    // Until fifteen starts are known, with nonsense, or after the refresh rate rose: 3 ms.
    Pacing few; for (int i = 0; i < 14; ++i) few.note_start(8.0F, ns{11'111'111});
    expect(few.margin(ns{11'111'111}) == Pacing::kUsualMargin, "fourteen starts are not enough");
    few.note_start(8.0F, ns{11'111'111});
    expect(few.margin(ns{11'111'111}) < Pacing::kUsualMargin && few.margin(ns{6'944'444}) == Pacing::kUsualMargin, "and fifteen are; a start beyond the refresh says nothing");
    Pacing none; for (int i = 0; i < 40; ++i) { none.note_start(0.0F, ns{11'111'111}); none.note_start(-3.0F, ns{11'111'111}); none.note_start(15.0F, ns{11'111'111}); none.note_start(NAN, ns{11'111'111}); none.note_start(8.0F, ns{0}); }
    expect(none.margin(ns{11'111'111}) == Pacing::kUsualMargin, "no reading, no change");
    // Two odd frames among fifteen move nothing.
    Pacing odd; for (int i = 0; i < 15; ++i) odd.note_start(i % 7 == 0 ? 2.0F : 8.0F, ns{11'111'111});
    expect(std::abs((odd.margin(ns{11'111'111}) - ms(2.111111)).count()) < 1000, "a few early starts move nothing");
    // A whole refresh early: one real frame instead of several, at each rate, for one refresh and for two.
    for (const ns refresh : {ns{13'888'889}, ns{11'111'111}, ns{8'333'333}}) {
        expect(frames_to_recover(false, refresh) >= 3 && frames_to_recover(true, refresh) == 1, "one refresh early");
        expect(frames_to_recover(false, refresh, 2) >= 5 && frames_to_recover(true, refresh, 2) == 1, "two refreshes early");
    }
    // Not at every frame: a compositor that stays a refresh early is stepped once in a dozen frames.
    Pacing stuck; int steps = 0;
    for (int i = 0; i < 26; ++i) steps += stuck.whole_refreshes(ms(11.2), ns{11'111'111}) > ns::zero();
    expect(steps == 2, "a reading that stays early is stepped twice in 26 frames");
    // Back near the margin, the next one counts again; half a refresh or less is never stepped.
    Pacing again; expect(again.whole_refreshes(ms(11.2), ns{11'111'111}) == ns{11'111'111} && again.whole_refreshes(ms(.1), ns{11'111'111}) == ns::zero()
        && again.whole_refreshes(ms(11.2), ns{11'111'111}) == ns{11'111'111}, "the next disturbance is stepped at once");
    Pacing half; expect(half.whole_refreshes(ms(5.5), ns{11'111'111}) == ns::zero() && half.whole_refreshes(-ms(8), ns{11'111'111}) == ns::zero()
        && half.whole_refreshes(ms(50), ns{0}) == ns::zero() && half.whole_refreshes(ms(90), ns{11'111'111}) == ns{22'222'222}, "bounds");
    if (failures != 0) { std::cerr << failures << " check(s) failed\n"; return EXIT_FAILURE; }
    std::cout << "compositor pacing: passed (3.1 ms start: " << fly(3.1, false, 3.0).shown * 100 << "% shown with 3 ms, "
              << fly(3.1, true, 3.0).shown * 100 << "% following it)\n";
    return EXIT_SUCCESS;
}
