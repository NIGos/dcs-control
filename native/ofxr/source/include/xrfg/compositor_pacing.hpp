#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>

namespace xrfg {

// DCS Control (0292). `[ofxr] compositor_pacing=1`: where the SteamVR presenter
// hands its frames over, for a compositor that does not keep SteamVR's usual
// times. Off, the hand-over leaves 3 ms of the refresh, whatever the headset.
//
// The compositor starts to compose some time before each refresh. A frame that
// arrives after that start is for the next refresh, one that arrives before it
// is for this one: a hand-over near the start falls now on one side and now on
// the other, and of a real and a generated frame that fall on the same side one
// is never shown. With most headsets the start is 4 to 5 ms before the refresh,
// so 3 ms is after it. With a PlayStation VR2 it was measured at 3.1 ms
// (upstream's issue 44): 62 frames of 90 shown.
//
// Used by the presenter's thread alone.
class CompositorPacing {
public:
    using ns = std::chrono::nanoseconds;
    static constexpr ns kUsualMargin{3'000'000}; // every other route's
    static constexpr ns kLeastMargin{1'500'000}; // the call itself takes up to 1 ms
    static constexpr ns kAfterStart{1'000'000};  // later than the start by this much

    // Where the compositor started to compose a frame that was shown, counted
    // from the refresh before it (m_flCompositorRenderStartMs). A value outside
    // the refresh says nothing about it and is left out.
    void note_start(float after_refresh_ms, ns refresh) noexcept {
        if (!(after_refresh_ms > 0.0F) || refresh <= ns::zero()) return;
        const ns start{static_cast<std::int64_t>(static_cast<double>(after_refresh_ms) * 1e6)};
        if (start >= refresh) return;
        starts_[next_] = start;
        next_ = (next_ + 1) % starts_.size();
        count_ = std::min(count_ + 1, starts_.size());
    }

    // How much of the refresh the hand-over leaves: the usual 3 ms, or less
    // where the compositor starts so late that 3 ms would not be after it. The
    // start is the middle one of the last fifteen, so a frame or two that the
    // compositor began early or late move nothing.
    [[nodiscard]] ns margin(ns refresh) const noexcept {
        if (count_ < starts_.size() || refresh <= ns::zero()) return kUsualMargin;
        auto sorted = starts_;
        const auto middle = sorted.begin() + sorted.size() / 2;
        std::nth_element(sorted.begin(), middle, sorted.end());
        if (*middle >= refresh) return kUsualMargin; // the refresh rate changed
        return std::clamp(refresh - *middle - kAfterStart, kLeastMargin, kUsualMargin);
    }

    // The whole refreshes to move the schedule by at once, given how far a real
    // frame's hand-over was from the margin (positive: too early). After one
    // disturbed frame the hand-over can be a whole refresh early: every frame is
    // then taken for the wrong refresh until it is back, and a quarter of the
    // way per frame that takes some twenty frames. In one step it takes one.
    // Not again until a hand-over came back near the margin, or a dozen frames
    // passed: a compositor that keeps answering a refresh early is walked back
    // as before, not skipped at every frame.
    [[nodiscard]] ns whole_refreshes(ns early, ns refresh) noexcept {
        if (refresh <= ns::zero()) return ns::zero();
        if (early <= refresh / 2) { rest_ = 0; return ns::zero(); }
        if (rest_ > 0) { --rest_; return ns::zero(); }
        rest_ = kRestFrames;
        return refresh * std::clamp<std::int64_t>((early + refresh / 2) / refresh, 1, 2);
    }

private:
    static constexpr int kRestFrames = 12;
    std::array<ns, 15> starts_{};
    std::size_t next_{}, count_{};
    int rest_{};
};

} // namespace xrfg
