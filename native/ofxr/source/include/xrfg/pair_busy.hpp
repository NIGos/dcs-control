#pragma once

// DCS Control (0145): a pair refused as busy, and the bounded wait that can
// keep it.
//
// D3D12FrameSynthesizer::submit_pair never waits: when the GPU still owes an
// earlier pair, one of its checks answers ERROR_BUSY and the frame passes
// through with its generation continuity reset (two repeated slots on the
// headset, 2026-12-05 drops analysis #1). At 90 Hz under 3X it is almost
// always the frame's SECOND swapchain: its pair was queued behind the
// first's on the GPU, and the same two synthetic slots serve every frame in
// 3X. Here: which check refuses (classify_pair_busy, the order submit_pair
// asks in), and a wait on that one fence with a hard bound
// (wait_fence_bounded), so the layer can wait a little before giving the
// pair up. Nothing here changes a pixel: a pair that waited is the normal
// pair. The bound is one per frame (PairBusyFrameBudget: every swapchain of
// the frame waits up to the same deadline, so DCS's thread is held at most
// the bound in total, not the bound per swapchain), the waits sleep on one
// high-resolution timer per session (PairBusyWaitTimer; without one nothing
// waits) and BusyFenceWatch measures, with logging only, when a refused
// pair's fence came after all.

#include <windows.h>
#include <d3d12.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace xrfg {

// The check of submit_pair that refuses a pair, in the order it asks.
enum class PairBusyCheck : std::uint32_t {
    none = 0,
    current_destination = 1,
    synthetic_destination = 2,
    extra_synthetic_destination = 3, // 3X's second synthetic
    work_slot = 4,                   // every work slot still in flight
    source_read = 5,                 // DCS Control (0264): the history slot's last read
};

struct PairBusy {
    PairBusyCheck check{PairBusyCheck::none};
    // The value of the synthesizer's fence the refusing check waits for (for
    // the work slots, the one that completes first), and the fence's value
    // when asked.
    std::uint64_t fence_value{};
    std::uint64_t completed{};
    // How many submissions the GPU is short of it.
    [[nodiscard]] constexpr std::uint64_t distance() const noexcept {
        return fence_value > completed ? fence_value - completed : 0;
    }
};

// What submit_pair's checks answer for these fence values: the first check
// that would refuse, or none. A value of 0 is a resource never used (ready).
// A fence that reads UINT64_MAX (device removed) is reported as none: the
// submission itself then fails as before.
[[nodiscard]] constexpr PairBusy classify_pair_busy(
    std::uint64_t completed,
    std::uint64_t current_destination,
    std::uint64_t synthetic_destination,
    std::optional<std::uint64_t> extra_synthetic_destination,
    std::span<const std::uint64_t> work_slots) noexcept {
    PairBusy output{};
    output.completed = completed;
    if (completed == std::numeric_limits<std::uint64_t>::max()) {
        return output;
    }
    const auto pending = [completed](std::uint64_t value) noexcept {
        return value != 0 && completed < value;
    };
    if (pending(current_destination)) {
        output.check = PairBusyCheck::current_destination;
        output.fence_value = current_destination;
        return output;
    }
    if (pending(synthetic_destination)) {
        output.check = PairBusyCheck::synthetic_destination;
        output.fence_value = synthetic_destination;
        return output;
    }
    if (extra_synthetic_destination && pending(*extra_synthetic_destination)) {
        output.check = PairBusyCheck::extra_synthetic_destination;
        output.fence_value = *extra_synthetic_destination;
        return output;
    }
    if (work_slots.empty()) {
        return output;
    }
    std::uint64_t soonest = std::numeric_limits<std::uint64_t>::max();
    for (const std::uint64_t value : work_slots) {
        if (!pending(value)) {
            return output; // a free slot: acquire_work_slot takes it
        }
        soonest = std::min(soonest, value);
    }
    output.check = PairBusyCheck::work_slot;
    output.fence_value = soonest;
    return output;
}

// DCS Control (0264): the check behind those: the history slot the submission
// reads from still has its last read on the GPU (acquire_consumer refuses it;
// a copying history only, in place the GPU orders the two).
// The values are those of the fence that read completes on, not always the
// synthesizer's.
[[nodiscard]] constexpr PairBusy classify_source_busy(
    std::uint64_t completed, std::uint64_t last_read) noexcept {
    PairBusy output{};
    output.completed = completed;
    if (completed != std::numeric_limits<std::uint64_t>::max() && last_read != 0 && completed < last_read) {
        output.check = PairBusyCheck::source_read;
        output.fence_value = last_read;
    }
    return output;
}

// `[ofxr] busy_wait_us`: the bound, 0 (off) to 2000 us; anything above is
// 2000, anything below 0 is 0.
inline constexpr std::uint32_t kPairBusyWaitMaxUs = 2000;
[[nodiscard]] constexpr std::uint32_t pair_busy_wait_budget_us(int configured) noexcept {
    return configured <= 0 ? 0U
        : static_cast<std::uint32_t>(std::min<int>(configured, static_cast<int>(kPairBusyWaitMaxUs)));
}

// DCS Control (0256): the bounds, 0 (off) to 10000 us, of `[ofxr]
// prime_busy_wait_us` (a refused prime) and `[ofxr] cold_busy_wait_us` (any
// refused frame whose pass-through would have a runtime swapchain made again
// first: 180-200 ms inside the application's xrEndFrame, against the few ms
// the GPU still needs).
inline constexpr std::uint32_t kRefusedWaitMaxUs = 10000;
[[nodiscard]] constexpr std::uint32_t refused_wait_budget_us(int configured) noexcept {
    return configured <= 0 ? 0U
        : static_cast<std::uint32_t>(std::min<int>(configured, static_cast<int>(kRefusedWaitMaxUs)));
}

struct FenceWaitResult {
    bool reached{};
    std::chrono::nanoseconds waited{};
};

// One high-resolution waitable timer per session, made at its first use and
// closed with the session: the bounded waits sleep on it in 100 us steps.
// Never a busy loop: when the timer cannot be made (before Windows 10 1803)
// or another thread is waiting on it right now, acquire() gives nothing and
// the caller does not wait (the pair is refused as before the key).
class PairBusyWaitTimer {
public:
    PairBusyWaitTimer() = default;
    PairBusyWaitTimer(const PairBusyWaitTimer&) = delete;
    PairBusyWaitTimer& operator=(const PairBusyWaitTimer&) = delete;
    ~PairBusyWaitTimer() {
        if (timer_ != nullptr) {
            CloseHandle(timer_);
        }
    }

    // The timer, held until release(); null: no wait.
    [[nodiscard]] HANDLE acquire() noexcept {
        if (in_use_.test_and_set(std::memory_order_acquire)) {
            return nullptr;
        }
        try {
            std::call_once(made_, [this]() noexcept {
                timer_ = CreateWaitableTimerExW(
                    nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
            });
        } catch (...) {
        }
        if (timer_ == nullptr) {
            in_use_.clear(std::memory_order_release);
        }
        return timer_;
    }
    void release() noexcept { in_use_.clear(std::memory_order_release); }
    // Tests: how many timers this object made (0 or 1).
    [[nodiscard]] bool made() const noexcept { return timer_ != nullptr; }

private:
    std::once_flag made_;
    std::atomic_flag in_use_; // clear (C++20)
    HANDLE timer_{};
};

// The frame's one bound (REVIEW_R7 #1). prepare_projection_frame makes one
// per frame with the `[ofxr] busy_wait_us` budget read once; every swapchain
// of the frame asks it how long a wait starting now may take. The first wait
// of the frame fixes the deadline (its start + the budget); later waits of the
// same frame end by that deadline, so all of them together hold the
// application's thread at most the budget (plus one timer step of overshoot),
// whatever the number of swapchains.
class PairBusyFrameBudget {
public:
    constexpr explicit PairBusyFrameBudget(std::uint32_t budget_us = 0) noexcept
        : budget_us_(budget_us) {}
    [[nodiscard]] constexpr std::uint32_t budget_us() const noexcept { return budget_us_; }
    [[nodiscard]] std::chrono::nanoseconds remaining(
        std::chrono::steady_clock::time_point now) noexcept {
        if (budget_us_ == 0) {
            return std::chrono::nanoseconds::zero();
        }
        if (!deadline_) {
            deadline_ = now + std::chrono::microseconds(budget_us_);
        }
        return *deadline_ > now
            ? std::chrono::duration_cast<std::chrono::nanoseconds>(*deadline_ - now)
            : std::chrono::nanoseconds::zero();
    }
    [[nodiscard]] bool started() const noexcept { return deadline_.has_value(); }

private:
    std::uint32_t budget_us_{};
    std::optional<std::chrono::steady_clock::time_point> deadline_;
};

// DCS Control (0225): a bounded wait for `fence` to reach `value` on an auto-reset `event` the caller keeps for this
// fence. A wake of the event proves nothing by itself: a bounded wait that ran out leaves its registration behind, and
// the fence sets the event when that older value completes, perhaps during a later wait for another value. So the
// fence is read again after every wake and the wait is armed again until `milliseconds` have passed in all (as the
// synthesizer's and the bridge's waits do). S_OK: reached. HRESULT_FROM_WIN32(WAIT_TIMEOUT): not within the bound.
// DXGI_ERROR_DEVICE_REMOVED: the fence reads UINT64_MAX (never taken for "reached"). Other failures: not waited.
[[nodiscard]] inline HRESULT wait_fence_event(
    ID3D12Fence* fence,
    HANDLE event,
    std::uint64_t value,
    DWORD milliseconds) noexcept {
    if (value == 0) {
        return S_OK;
    }
    if (fence == nullptr || event == nullptr) {
        return E_INVALIDARG;
    }
    const ULONGLONG deadline = GetTickCount64() + milliseconds;
    for (;;) {
        const std::uint64_t completed = fence->GetCompletedValue();
        if (completed == std::numeric_limits<std::uint64_t>::max()) {
            return DXGI_ERROR_DEVICE_REMOVED;
        }
        if (completed >= value) {
            return S_OK;
        }
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) {
            return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
        }
        const HRESULT armed = fence->SetEventOnCompletion(value, event);
        if (FAILED(armed)) {
            return armed;
        }
        const DWORD waited = WaitForSingleObject(event, static_cast<DWORD>(deadline - now));
        if (waited != WAIT_OBJECT_0 && waited != WAIT_TIMEOUT) {
            return E_FAIL;
        }
        // Woken (perhaps by a stale registration) or timed out: the fence itself decides, at the top.
    }
}

// Waits until `fence` reaches `value` or `budget` has passed, whichever is
// first, polling the fence on the session's high-resolution timer every
// 100 us (no event: one given to SetEventOnCompletion could not be closed
// safely once the bound ran out, the fence would still signal it later).
// Returns at once when the value is already reached. A fence that reads
// UINT64_MAX (device removed) is not waited for, and nothing waits without
// the timer (`timers` gives none: never a spin).
[[nodiscard]] inline FenceWaitResult wait_fence_bounded(
    ID3D12Fence* fence,
    std::uint64_t value,
    std::chrono::nanoseconds budget,
    PairBusyWaitTimer& timers) noexcept {
    const auto started = std::chrono::steady_clock::now();
    FenceWaitResult result{};
    if (fence == nullptr) {
        return result;
    }
    const auto reached = [&]() noexcept {
        const std::uint64_t completed = fence->GetCompletedValue();
        return completed != std::numeric_limits<std::uint64_t>::max() &&
            completed >= value;
    };
    if (reached()) {
        result.reached = true;
        return result;
    }
    if (fence->GetCompletedValue() == std::numeric_limits<std::uint64_t>::max() ||
        budget <= std::chrono::nanoseconds::zero()) {
        return result;
    }
    const HANDLE timer = timers.acquire();
    if (timer == nullptr) {
        return result;
    }
    constexpr auto kStep = std::chrono::microseconds(100);
    for (;;) {
        const auto now = std::chrono::steady_clock::now();
        const auto elapsed = now - started;
        if (elapsed >= budget) {
            break;
        }
        const auto step = std::min<std::chrono::nanoseconds>(
            kStep, std::chrono::duration_cast<std::chrono::nanoseconds>(budget - elapsed));
        LARGE_INTEGER due{};
        due.QuadPart = -std::max<LONGLONG>(1, static_cast<LONGLONG>(step.count() / 100));
        if (!SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) ||
            WaitForSingleObject(timer, 50) != WAIT_OBJECT_0) {
            break; // the timer failed: give the pair up rather than spin
        }
        if (reached()) {
            result.reached = true;
            break;
        }
    }
    timers.release();
    result.waited = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - started);
    return result;
}

// Whether a watch that is still armed is given up for a new one (REVIEW_R7
// #7): the new refusal names another fence (the synthesizer was made again),
// or the armed one has waited `stale_after` without its value coming (a
// device removed, a fence that never gets there).
inline constexpr std::chrono::seconds kBusyFenceWatchStale{1};
[[nodiscard]] constexpr bool busy_fence_watch_rearm(
    bool same_fence, std::chrono::nanoseconds armed_for,
    std::chrono::nanoseconds stale_after = kBusyFenceWatchStale) noexcept {
    return !same_fence || armed_for >= stale_after;
}

// When the fence of a pair refused as busy came after all, measured on a
// thread-pool wait so that nothing waits for it (synthesis_busy result=3,
// bridge_flight_logger.hpp; the layer gives the sink). One at a time per
// session: a refusal while one is pending is not watched, unless the pending
// one is stale (busy_fence_watch_rearm): then the new one is armed at once on
// a fresh wait and event, and the stale wait is cancelled, its callback
// drained and its event closed by a thread-pool work item (DCS Control 0216:
// the application's thread, which makes the refusal, never waits for a
// callback; a callback of a wait that is no longer the current one does
// nothing). The old event is closed when its fence has passed the value, else
// left open: closed, its handle value could be reused and signalled later; at
// most kMaxAbandonedEvents per session, then nothing more is watched.
// Destroyed with the session: the work items finish, then the wait is
// cancelled and its callback drained.
class BusyFenceWatch {
public:
    using Sink = void (*)(std::uint64_t elapsed_us, std::uint64_t a, std::uint64_t b,
                          std::uint64_t c) noexcept;
    static constexpr int kMaxAbandonedEvents = 16;

    explicit BusyFenceWatch(Sink sink,
        std::chrono::nanoseconds stale_after = kBusyFenceWatchStale) noexcept
        : sink_(sink), stale_after_(stale_after) {}
    BusyFenceWatch(const BusyFenceWatch&) = delete;
    BusyFenceWatch& operator=(const BusyFenceWatch&) = delete;
    ~BusyFenceWatch() {
        {
            // DCS Control (0216): the retiring work items (they use this).
            std::unique_lock lock(mutex_);
            retire_done_.wait(lock, [this] { return retiring_ == 0; });
        }
        if (wait_ != nullptr) {
            SetThreadpoolWait(wait_, nullptr, nullptr);
            WaitForThreadpoolWaitCallbacks(wait_, TRUE);
            CloseThreadpoolWait(wait_);
        }
        close_or_abandon(event_, fence_, value_, armed_);
        if (fence_ != nullptr) {
            fence_->Release();
        }
    }

    // Nothing when a fresh one is pending or anything fails.
    void watch(ID3D12Fence* watched, std::uint64_t watched_value,
               std::uint64_t record_a, std::uint64_t record_b, std::uint64_t record_c) noexcept {
        if (watched == nullptr || watched_value == 0) {
            return;
        }
        try {
            PTP_WAIT stale_wait{};
            HANDLE stale_event{};
            ID3D12Fence* stale_fence{};
            std::uint64_t stale_value{};
            {
                std::scoped_lock lock(mutex_);
                if (abandoned_ >= kMaxAbandonedEvents) {
                    return;
                }
                if (armed_) {
                    if (!busy_fence_watch_rearm(fence_ == watched,
                            std::chrono::steady_clock::now() - refused_at_, stale_after_)) {
                        return;
                    }
                    // stale: taken out under the lock, cancelled below without it (the
                    // callback takes the lock)
                    armed_ = false;
                    stale_wait = wait_;
                    wait_ = nullptr; // the next arming makes its own (0216)
                    stale_event = event_;
                    event_ = nullptr;
                    stale_fence = fence_;
                    fence_ = nullptr;
                    stale_value = value_;
                    ++rearmed_;
                }
            }
            if (stale_wait != nullptr || stale_event != nullptr || stale_fence != nullptr) {
                retire({this, stale_wait, stale_event, stale_fence, stale_value});
            }
            std::scoped_lock lock(mutex_);
            if (armed_ || abandoned_ >= kMaxAbandonedEvents) {
                return;
            }
            if (event_ == nullptr) {
                event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            }
            if (wait_ == nullptr && event_ != nullptr) {
                wait_ = CreateThreadpoolWait(&BusyFenceWatch::fired, this, nullptr);
            }
            if (event_ == nullptr || wait_ == nullptr) {
                return;
            }
            refused_at_ = std::chrono::steady_clock::now();
            a_ = record_a;
            b_ = record_b;
            c_ = record_c;
            watched->AddRef();
            fence_ = watched;
            value_ = watched_value;
            armed_ = true;
            SetThreadpoolWait(wait_, event_, nullptr);
            if (FAILED(watched->SetEventOnCompletion(watched_value, event_))) {
                armed_ = false;
                fence_->Release();
                fence_ = nullptr;
                SetThreadpoolWait(wait_, nullptr, nullptr);
            }
        } catch (...) {
        }
    }

    // Tests: the state seen from outside.
    [[nodiscard]] bool armed() noexcept {
        std::scoped_lock lock(mutex_);
        return armed_;
    }
    [[nodiscard]] int rearmed() noexcept {
        std::scoped_lock lock(mutex_);
        return rearmed_;
    }
    [[nodiscard]] int abandoned() noexcept {
        std::scoped_lock lock(mutex_);
        return abandoned_;
    }
    // DCS Control (0216): stale watches retired so far, and the thread of the
    // last one (a pool thread: never the one that called watch).
    [[nodiscard]] int retired() noexcept {
        std::scoped_lock lock(mutex_);
        return retired_;
    }
    [[nodiscard]] std::thread::id last_retire_thread() noexcept {
        std::scoped_lock lock(mutex_);
        return last_retire_thread_;
    }

private:
    // DCS Control (0216): a stale watch taken out of the object.
    struct Retired {
        BusyFenceWatch* owner{};
        PTP_WAIT wait{};
        HANDLE event{};
        ID3D12Fence* fence{};
        std::uint64_t value{};
    };

    // Cancels the wait, drains its callback, closes it; then its event is
    // closed or left open, and its fence released.
    void retire_now(const Retired& stale) noexcept {
        if (stale.wait != nullptr) {
            SetThreadpoolWait(stale.wait, nullptr, nullptr);
            WaitForThreadpoolWaitCallbacks(stale.wait, TRUE);
            CloseThreadpoolWait(stale.wait);
        }
        std::scoped_lock lock(mutex_);
        close_or_abandon(stale.event, stale.fence, stale.value, true);
        if (stale.fence != nullptr) {
            stale.fence->Release();
        }
        ++retired_;
        last_retire_thread_ = std::this_thread::get_id();
    }

    // On a thread-pool thread; the application's thread only queues it. When
    // the pool refuses the work item it is done here, as before 0216.
    void retire(const Retired& stale) noexcept {
        try {
            auto* const job = new Retired(stale);
            {
                std::scoped_lock lock(mutex_);
                ++retiring_;
            }
            if (TrySubmitThreadpoolCallback(&BusyFenceWatch::retire_work, job, nullptr)) {
                return;
            }
            {
                std::scoped_lock lock(mutex_);
                --retiring_;
            }
            delete job;
        } catch (...) {
        }
        retire_now(stale);
    }

    static void CALLBACK retire_work(PTP_CALLBACK_INSTANCE, PVOID context) noexcept {
        std::unique_ptr<Retired> job(static_cast<Retired*>(context));
        BusyFenceWatch* const self = job->owner;
        try {
            self->retire_now(*job);
        } catch (...) {
        }
        std::scoped_lock lock(self->mutex_);
        --self->retiring_;
        self->retire_done_.notify_all(); // under the lock: the destructor waits on it
    }

    static void CALLBACK fired(
        PTP_CALLBACK_INSTANCE, PVOID context, PTP_WAIT wait, TP_WAIT_RESULT) noexcept {
        auto* const self = static_cast<BusyFenceWatch*>(context);
        try {
            std::scoped_lock lock(self->mutex_);
            // DCS Control (0216): a wait that was replaced (its watch stale)
            // and is being drained must not complete the new watch.
            if (!self->armed_ || wait != self->wait_) {
                return;
            }
            const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - self->refused_at_).count();
            if (self->sink_ != nullptr) {
                self->sink_(static_cast<std::uint64_t>(std::max<std::int64_t>(elapsed, 0)),
                    self->a_, self->b_, self->c_);
            }
            self->armed_ = false;
            if (self->fence_ != nullptr) {
                self->fence_->Release();
                self->fence_ = nullptr;
            }
        } catch (...) {
        }
    }
    // An event whose fence may still signal it is left open (counted).
    void close_or_abandon(HANDLE event, ID3D12Fence* fence, std::uint64_t value,
                          bool was_armed) noexcept {
        if (event == nullptr) {
            return;
        }
        const bool may_be_signalled = was_armed && fence != nullptr &&
            fence->GetCompletedValue() < value;
        if (may_be_signalled) {
            ++abandoned_;
        } else {
            CloseHandle(event);
        }
    }

    Sink sink_{};
    std::chrono::nanoseconds stale_after_{};
    std::mutex mutex_;
    PTP_WAIT wait_{};
    HANDLE event_{};
    ID3D12Fence* fence_{};
    std::uint64_t value_{};
    std::chrono::steady_clock::time_point refused_at_{};
    std::uint64_t a_{}, b_{}, c_{};
    bool armed_{};
    int rearmed_{};
    int abandoned_{};
    std::condition_variable retire_done_; // DCS Control (0216)
    int retiring_{};
    int retired_{};
    std::thread::id last_retire_thread_{};
};

} // namespace xrfg
