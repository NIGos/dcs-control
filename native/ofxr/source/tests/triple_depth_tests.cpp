// The depth of 3X's deeper pipeline (xrfg::latency::TripleDepth): when a slot is taken and when one is given back.
#include "xrfg/latency_control.hpp"

#include <cstdint>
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

// One window of first synthetics, each with `slack` (the one at `late_at`
// a missed slot); a slot asked for is taken at once, a give-back applied
// when `drop_safe`.
struct DepthFeed {
    TripleDepth& depth;
    bool drop_safe{true};
    std::uint32_t given{};
    std::uint32_t taken{};

    void frame(Nanoseconds slack) {
        depth.observe_leader(
            triple_depth_leader_late(slack, kPeriod),
            triple_depth_leader_spare(slack, kPeriod));
        if (depth.pending && depth.take(true, true, true)) {
            ++taken;
        }
        if (depth.shrink_pending && depth.give_back(drop_safe)) {
            ++given;
        }
    }
    void window(Nanoseconds slack, std::uint32_t late_at = TripleDepth::kWindow) {
        for (std::uint32_t i = 0; i < TripleDepth::kWindow; ++i) {
            frame(i == late_at ? -kPeriod : slack);
        }
    }
    // Every first synthetic late until the next slot is taken.
    void grow() {
        for (std::uint32_t i = 0; i < TripleDepth::kGrowLateFast; ++i) {
            frame(-kPeriod);
        }
    }
};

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
        // DCS VR Control (0009): every first synthetic late (the live heavy
        // mission at two slots) asks for the next with the tenth, not at the
        // window's end, up to four.
        for (std::uint32_t slot = 3; slot <= TripleDepth::kMaxSlots; ++slot) {
            require(!depth.exhausted(), "slots left: not exhausted");
            seen = 0;
            asked = false;
            for (std::uint32_t i = 0; i < TripleDepth::kWindow && !asked; ++i, ++seen) {
                asked = depth.observe_leader(true);
            }
            require(asked && seen == TripleDepth::kGrowLateFast,
                "ten late first synthetics ask for slot " + std::to_string(slot));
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
        // The late ones need not be in a row: the tenth of a window decides.
        std::uint32_t seen = 0;
        while (!asked && seen < TripleDepth::kWindow) {
            asked = depth.observe_leader(seen++ % 2 == 0);
        }
        require(asked && seen == 2 * TripleDepth::kGrowLateFast - 1, "every other one late: with the tenth");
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
        // three within ten frames, and stays once they are on time.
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
        require(feed(-12 * kMillisecond, TripleDepth::kGrowLateFast) && depth.slots == 2, "one slot short: a second");
        require(feed(-7 * kMillisecond, TripleDepth::kGrowLateFast) && depth.slots == 3, "heavy: a third");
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
        feed.grow();
        feed.grow();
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
        feed.grow();
        feed.grow();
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
        feed.grow();
        require(depth.slots == 2 && depth.dwell == TripleDepth::kDwellWindows, "base dwell");
        for (std::uint32_t w = 0; w < TripleDepth::kDwellWindows; ++w) {
            feed.window(8 * kMillisecond);
        }
        require(feed.given == 1 && depth.slots == 1, "given back");
        feed.grow();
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
            feed.grow();
            int guard = 0;
            while (depth.slots > 1 && guard++ < 1000) {
                feed.window(8 * kMillisecond);
            }
        }
        require(depth.dwell_length == TripleDepth::kMaxDwellWindows, "up to the maximum");
        for (std::uint32_t w = 0; w < TripleDepth::kFlapWindows; ++w) {
            feed.window(8 * kMillisecond);
        }
        feed.grow();
        require(depth.dwell == TripleDepth::kDwellWindows, "a calm stretch resets it");
    }
    {
        // The dwell is counted in whole windows only: ten late ones at the
        // most slots close none early, and neither does a grow count as one.
        TripleDepth depth;
        depth.arm(true, 3);
        require(depth.take(true, true, true), "first slot");
        DepthFeed feed{depth};
        for (std::uint32_t slot = 2; slot <= TripleDepth::kMaxSlots; ++slot) {
            feed.grow();
            require(depth.slots == slot && depth.dwell == TripleDepth::kDwellWindows &&
                    depth.window == 0 && depth.late_windows == 0 &&
                    depth.since_given_back == TripleDepth::kFlapWindows,
                "each grow starts a whole dwell");
        }
        feed.grow();
        require(depth.window == TripleDepth::kGrowLateFast && depth.dwell == TripleDepth::kDwellWindows,
            "at the most slots the window runs to its end");
        for (std::uint32_t i = depth.window; i < TripleDepth::kWindow; ++i) {
            feed.frame(-kPeriod);
        }
        require(depth.window == 0 && depth.dwell == TripleDepth::kDwellWindows - 1, "and counts once");
    }
    {
        // SteamVR's yes/no lateness carries no room: nothing is given back.
        TripleDepth depth;
        depth.arm(true, 3);
        require(depth.take(true, true, true), "first slot");
        for (std::uint32_t i = 0; i < 2 * TripleDepth::kGrowLateFast; ++i) {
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

} // namespace

int main() {
    try {
        triple_depth_tests();
        triple_depth_shrink_tests();
        std::cout << "3X depth tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
