#pragma once
// DCS Control (0284): the stall note (GitHub #86). When the application's own part of a frame (its xrBeginFrame returned,
// its xrEndFrame not yet called) takes far longer than its neighbours', the flight log says how its thread spent it:
// running, ready without a core, or waiting, and on what kind of wait. See BridgeFlightOperation::stall_note.
//
// Two sources, no hook, no suspension, no stack, no elevation:
//  - the frame thread itself, at the two calls it makes anyway: QueryThreadCycleTime against the time stamp counter
//    (how long it ran) and its processor;
//  - a watcher thread, only while a frame is already over its limit: NtQuerySystemInformation(SystemProcessInformation),
//    twice a few ms apart, for the thread's state, wait reason and context switches. Capped (kSampledStallsPerSecond).
// What it cannot say: which function waits. That needs a stack.

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace xrfg::stall_note {

// `[diagnostics] stall_note` (default 1), with logging only; the flight logger sets it.
inline std::atomic<bool> g_enabled{false};

inline constexpr std::size_t kNeighbours = 21;
inline constexpr std::uint32_t kExtraUs = 5000;
inline constexpr std::uint32_t kSampledStallsPerSecond = 4;
inline constexpr std::uint32_t kMaximumLines = 4000;

// The rule, from the logs of GitHub #86: over 1.5 times the median of the 21 frames before it, and over 5 ms more.
[[nodiscard]] constexpr std::uint32_t limit_us(std::uint32_t median) noexcept {
    const std::uint64_t limit = std::max<std::uint64_t>(std::uint64_t{median} * 3U / 2U, std::uint64_t{median} + kExtraUs);
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(limit, 0xFFFFFFFFU));
}

// The parts of the last frames, stalled ones too: a lasting change becomes the new normal after eleven frames.
class Neighbours {
public:
    void push(std::uint32_t part_us) noexcept {
        parts_[next_] = part_us;
        next_ = (next_ + 1U) % kNeighbours;
        count_ = std::min(count_ + 1U, kNeighbours);
    }
    // 0 until there are enough neighbours to judge by.
    [[nodiscard]] std::uint32_t median() const noexcept {
        if (count_ < kNeighbours) {
            return 0;
        }
        auto sorted = parts_;
        std::nth_element(sorted.begin(), sorted.begin() + kNeighbours / 2U, sorted.end());
        return sorted[kNeighbours / 2U];
    }

private:
    std::array<std::uint32_t, kNeighbours> parts_{};
    std::size_t next_{};
    std::size_t count_{};
};

// How long the thread ran in a span: its cycles over the counter's.
[[nodiscard]] constexpr std::uint32_t running_us(
    std::uint32_t part_us, std::uint64_t thread_cycles, std::uint64_t counter_cycles) noexcept {
    if (counter_cycles == 0) {
        return 0;
    }
    const double share = static_cast<double>(thread_cycles) / static_cast<double>(counter_cycles);
    return static_cast<std::uint32_t>(static_cast<double>(part_us) * std::min(share, 1.0));
}

// KTHREAD_STATE, as SYSTEM_THREAD_INFORMATION::ThreadState reports it.
enum class Spent : std::uint8_t { unknown, running, ready, waiting };
[[nodiscard]] constexpr Spent spent_of(std::uint32_t thread_state) noexcept {
    switch (thread_state) {
    case 2: return Spent::running;
    case 1: case 3: case 7: return Spent::ready;  // ready, standby, deferred ready
    case 5: case 6: return Spent::waiting;        // waiting; transition: its stack paged out
    default: return Spent::unknown;
    }
}

// Lines and samples allowed. The totals (result=9) are never capped.
class Budget {
public:
    [[nodiscard]] bool line() noexcept {
        return lines_.fetch_add(1, std::memory_order_relaxed) < kMaximumLines;
    }
    [[nodiscard]] bool sample(std::uint64_t now_us) noexcept {  // the watcher alone
        if (now_us - second_us_ >= 1'000'000U) {
            second_us_ = now_us;
            in_second_ = 0;
        }
        return in_second_ < kSampledStallsPerSecond && ++in_second_ != 0;
    }

private:
    std::atomic<std::uint32_t> lines_{0};
    std::uint64_t second_us_{};
    std::uint32_t in_second_{};
};

// The application's calls into this layer that can fall inside its part of the frame.
enum class Call : std::uint8_t { none, acquire, wait, release };

// The application's frame thread. Nothing blocks and nothing is allocated, but for the watcher's start at the first frame.
void frame_open() noexcept;
void frame_close() noexcept;
// The presenter names itself, so a sample says what it did too.
void presenter_thread(std::uint32_t thread_id) noexcept;
// The frame thread queued a GPU wait on the application's own context; pending: its fence had not completed yet, so the
// application's GPU work stands behind this layer's queue (and, with NVIDIA, behind the optical flow engine).
void context_wait(bool pending) noexcept;
// Ends the watcher (the session is destroyed; never under the loader lock). The next frame_open starts it again.
void stop() noexcept;

class CallScope {
public:
    explicit CallScope(Call call) noexcept;
    ~CallScope();
    CallScope(const CallScope&) = delete;
    CallScope& operator=(const CallScope&) = delete;

private:
    std::int64_t entered_{};
};

}  // namespace xrfg::stall_note
