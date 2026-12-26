#pragma once
// DCS Control (0232): a control change (the frame generation key's Native,
// Auto or 2x, 0228; a live setting) whose GPU wait ran out. Every wait it
// makes is bounded at 2 s (0029, 0225, 0226) so nothing hangs; a plain
// time-out (the GPU still busy: a mission load, the F10 map, a shader compile)
// no longer turns anything off for the session. The change stays pending,
// generation stays bypassed, and a later frame tries it again: first after
// 0.5 s, then 1, 2 and 4 s apart, until a try completes (or fails otherwise).
// Pure: no Windows or OpenXR calls, unit tested on its own.

#include <algorithm>
#include <cstdint>

namespace xrfg {

// A wait that ran out with the GPU still busy, and nothing else:
// HRESULT_FROM_WIN32(ERROR_TIMEOUT) (the synthesizer's and the history's
// bound) or HRESULT_FROM_WIN32(WAIT_TIMEOUT) (wait_fence_event, the D3D11
// interop's). A removed device, a failed arm or any other error is not one.
[[nodiscard]] constexpr bool is_plain_wait_timeout(std::int32_t result) noexcept {
    return static_cast<std::uint32_t>(result) == 0x800705B4u ||  // ERROR_TIMEOUT (1460)
           static_cast<std::uint32_t>(result) == 0x80070102u;    // WAIT_TIMEOUT (258)
}

class ControlRetry {
public:
    static constexpr std::int64_t kFirstDelayNs = 500'000'000;  // 0.5 s
    static constexpr std::int64_t kMaxDelayNs = 4'000'000'000;  // 4 s

    // Whether a change may be tried now: always, unless a try timed out and
    // its delay has not passed.
    [[nodiscard]] bool may_attempt(std::int64_t now_ns) const noexcept {
        return attempts_ == 0 || now_ns >= next_attempt_ns_;
    }
    // A try timed out at `now_ns`: the next waits for the delay. Returns true
    // for the first time-out of a burst (the one to log).
    bool timed_out(std::int64_t now_ns) noexcept {
        const bool first = attempts_ == 0;
        const std::uint32_t doublings = std::min<std::uint32_t>(attempts_, 3U);
        attempts_ = attempts_ < 0xFFFF'FFFFu ? attempts_ + 1 : attempts_;
        next_attempt_ns_ = now_ns + std::min(kFirstDelayNs << doublings, kMaxDelayNs);
        return first;
    }
    // A try completed (or failed for another reason): the burst is over.
    // Returns how many tries of it had timed out (0 when none).
    std::uint32_t settled() noexcept {
        const std::uint32_t timed_out_tries = attempts_;
        attempts_ = 0;
        next_attempt_ns_ = 0;
        return timed_out_tries;
    }
    [[nodiscard]] bool pending() const noexcept { return attempts_ != 0; }
    [[nodiscard]] std::uint32_t attempts() const noexcept { return attempts_; }
    [[nodiscard]] std::int64_t next_attempt_ns() const noexcept { return next_attempt_ns_; }

private:
    std::uint32_t attempts_{};
    std::int64_t next_attempt_ns_{};
};

} // namespace xrfg
