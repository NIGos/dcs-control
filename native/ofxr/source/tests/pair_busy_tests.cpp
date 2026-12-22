// DCS Control (0145): the busy checks of a pair (xrfg::classify_pair_busy, in
// submit_pair's order), the bound of `[ofxr] busy_wait_us`, and the bounded
// fence wait on a WARP device's fence signalled from the CPU. REVIEW_R7: the
// bound is one per frame (four refused swapchains wait the budget in total),
// the waits use one timer per session and never spin, and a stale fence
// watch is re-armed.

#include "xrfg/pair_busy.hpp"

#include <dxgi1_6.h>
#include <wrl/client.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

namespace {

int g_failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", what);
        ++g_failures;
    }
}

using xrfg::PairBusyCheck;

void classify_sequences() {
    const std::array<std::uint64_t, 3> slots_free{5, 9, 0};
    const std::array<std::uint64_t, 3> slots_busy{11, 12, 13};
    const std::array<std::uint64_t, 3> slots_one_done{11, 10, 13};
    // Nothing pending: none.
    {
        const auto busy = xrfg::classify_pair_busy(10, 9, 10, std::nullopt, slots_free);
        check(busy.check == PairBusyCheck::none, "all complete reads none");
        check(busy.distance() == 0, "none has no distance");
    }
    // Never used (0) is ready.
    check(xrfg::classify_pair_busy(0, 0, 0, std::uint64_t{0}, slots_free).check == PairBusyCheck::none,
        "values of 0 are ready");
    // The current destination is asked first, even with the others pending.
    {
        const auto busy = xrfg::classify_pair_busy(10, 12, 14, std::uint64_t{15}, slots_busy);
        check(busy.check == PairBusyCheck::current_destination, "current destination first");
        check(busy.fence_value == 12 && busy.distance() == 2, "current destination's value and distance");
    }
    // Then the synthetic destination: the 3X case of the second swapchain
    // (its previous pair, queued behind the first swapchain's, still owes
    // the slot both of 3X's synthetics use).
    {
        const auto busy = xrfg::classify_pair_busy(10, 10, 11, std::uint64_t{11}, slots_free);
        check(busy.check == PairBusyCheck::synthetic_destination, "synthetic destination second");
        check(busy.fence_value == 11 && busy.distance() == 1, "synthetic destination's value");
    }
    // Then 3X's second synthetic, only when asked for.
    {
        const auto busy = xrfg::classify_pair_busy(10, 10, 9, std::uint64_t{13}, slots_free);
        check(busy.check == PairBusyCheck::extra_synthetic_destination, "extra synthetic third");
        check(busy.fence_value == 13, "extra synthetic's value");
        check(xrfg::classify_pair_busy(10, 10, 9, std::nullopt, slots_free).check == PairBusyCheck::none,
            "no extra synthetic asked: none");
    }
    // Then the work slots: busy only when every one is, and the value is
    // the one that completes first.
    {
        const auto busy = xrfg::classify_pair_busy(10, 10, 10, std::nullopt, slots_busy);
        check(busy.check == PairBusyCheck::work_slot, "every work slot in flight");
        check(busy.fence_value == 11 && busy.distance() == 1, "the soonest work slot");
        check(xrfg::classify_pair_busy(10, 10, 10, std::nullopt, slots_one_done).check ==
                  PairBusyCheck::none,
            "one work slot complete: none");
        check(xrfg::classify_pair_busy(10, 10, 10, std::nullopt, {}).check == PairBusyCheck::none,
            "no work slots known: none");
    }
    // A removed device's fence: none (the submission fails on its own).
    check(xrfg::classify_pair_busy(UINT64_MAX, 12, 14, std::nullopt, slots_busy).check ==
              PairBusyCheck::none,
        "device removed reads none");
    // The sequence of one late frame at 90 Hz: refused while the GPU owes
    // the value, ready once it has passed it.
    for (std::uint64_t completed = 20; completed <= 23; ++completed) {
        const auto busy = xrfg::classify_pair_busy(completed, 19, 22, std::uint64_t{22}, slots_free);
        check((busy.check == PairBusyCheck::synthetic_destination) == (completed < 22),
            "refused exactly until the fence passes the value");
    }
}

void budget_bounds() {
    check(xrfg::pair_busy_wait_budget_us(0) == 0, "0 is off");
    check(xrfg::pair_busy_wait_budget_us(-5) == 0, "negative is off");
    check(xrfg::pair_busy_wait_budget_us(1500) == 1500, "1500 kept");
    check(xrfg::pair_busy_wait_budget_us(2000) == 2000, "2000 kept");
    check(xrfg::pair_busy_wait_budget_us(50000) == 2000, "above 2000 is 2000");
}

// REVIEW_R7 #1: the frame's one deadline, on made-up times.
void frame_budget() {
    using namespace std::chrono;
    const steady_clock::time_point t0{};
    {
        xrfg::PairBusyFrameBudget off(0);
        check(off.remaining(t0) == nanoseconds::zero() && !off.started(), "budget 0: no wait, no deadline");
    }
    xrfg::PairBusyFrameBudget budget(2000);
    check(budget.budget_us() == 2000 && !budget.started(), "a frame's budget starts unstarted");
    check(budget.remaining(t0 + microseconds(300)) == microseconds(2000) && budget.started(),
        "the first wait of the frame gets the whole budget and fixes the deadline");
    check(budget.remaining(t0 + microseconds(1300)) == microseconds(1000),
        "a later swapchain's wait ends by the same deadline");
    check(budget.remaining(t0 + microseconds(2300)) == nanoseconds::zero(),
        "at the deadline nothing is left");
    check(budget.remaining(t0 + microseconds(9000)) == nanoseconds::zero(),
        "after the deadline nothing is left");
}

// REVIEW_R7 #7: when a pending watch is given up for a new one.
void watch_rearm_rule() {
    using namespace std::chrono;
    check(!xrfg::busy_fence_watch_rearm(true, milliseconds(10)), "same fence, fresh: kept");
    check(xrfg::busy_fence_watch_rearm(false, milliseconds(10)), "another fence: re-armed");
    check(xrfg::busy_fence_watch_rearm(true, seconds(1)), "same fence, a second old: re-armed");
    check(xrfg::busy_fence_watch_rearm(true, milliseconds(60), milliseconds(50)), "stale bound is the caller's");
}

std::atomic<int> g_sink_calls{0};
std::atomic<std::uint64_t> g_sink_b{0};
void test_sink(std::uint64_t, std::uint64_t, std::uint64_t b, std::uint64_t) noexcept {
    g_sink_b = b;
    ++g_sink_calls;
}

int fence_waits() {
    using Microsoft::WRL::ComPtr;
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<ID3D12Device> device;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf()))) ||
        FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(adapter.GetAddressOf()))) ||
        FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
            IID_PPV_ARGS(device.GetAddressOf())))) {
        std::fprintf(stderr, "FAILED: no WARP D3D12 device\n");
        return 1;
    }
    ComPtr<ID3D12Fence> fence;
    if (FAILED(device->CreateFence(5, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.GetAddressOf())))) {
        std::fprintf(stderr, "FAILED: CreateFence\n");
        return 1;
    }
    using namespace std::chrono;
    xrfg::PairBusyWaitTimer timers;
    // Reached already: no wait at all.
    {
        const auto result = xrfg::wait_fence_bounded(fence.Get(), 5, microseconds(2000), timers);
        check(result.reached && result.waited == nanoseconds::zero(), "a reached value returns at once");
    }
    // Never reached: the bound is kept. Its lower side exactly; its upper
    // side with slack for a loaded test machine (a 100 us step overshoots by
    // the scheduler's latency at most once).
    {
        const auto result = xrfg::wait_fence_bounded(fence.Get(), 6, microseconds(2000), timers);
        check(!result.reached, "an unreached value is given up");
        check(result.waited >= microseconds(2000), "the bound is waited out");
        check(result.waited < milliseconds(25), "the bound is not overrun");
    }
    // A zero bound never waits.
    {
        const auto result = xrfg::wait_fence_bounded(fence.Get(), 6, nanoseconds::zero(), timers);
        check(!result.reached && result.waited < milliseconds(5), "a zero bound does not wait");
    }
    // Reached within the bound: the wait ends soon after the signal, well
    // before the bound (a generous one here, so a slow machine still tells
    // the two apart).
    {
        std::thread signaller([&] {
            std::this_thread::sleep_for(milliseconds(1));
            static_cast<void>(fence->Signal(7));
        });
        const auto result = xrfg::wait_fence_bounded(fence.Get(), 7, milliseconds(500), timers);
        signaller.join();
        check(result.reached, "a value signalled within the bound is reached");
        check(result.waited >= microseconds(500) && result.waited < milliseconds(400),
            "the wait ends with the signal, not the bound");
    }
    // A null fence is not waited for.
    check(!xrfg::wait_fence_bounded(nullptr, 1, microseconds(2000), timers).reached, "no fence: not reached");

    // REVIEW_R7 #6: one timer for every wait of the session, made once; a
    // timer another thread holds means no wait at all (never a spin).
    check(timers.made(), "the session's timer was made at the first wait");
    {
        const HANDLE held = timers.acquire();
        check(held != nullptr, "the timer can be taken");
        const auto result = xrfg::wait_fence_bounded(fence.Get(), 100, microseconds(2000), timers);
        check(!result.reached && result.waited == nanoseconds::zero(),
            "the timer in use: no wait, no spin");
        check(timers.acquire() == nullptr, "a held timer is not given twice");
        timers.release();
        check(timers.acquire() == held, "released, the same timer is given again");
        timers.release();
    }

    // REVIEW_R7 #1: four swapchains of one frame each refused on a fence
    // that never comes, as prepare_frame_generation asks: all of them
    // together wait the frame's budget, not the budget each.
    {
        constexpr std::uint32_t kBudgetUs = 2000;
        xrfg::PairBusyFrameBudget frame(kBudgetUs);
        const auto frame_started = steady_clock::now();
        nanoseconds waited_each[4]{};
        for (int swapchain = 0; swapchain < 4; ++swapchain) {
            const auto left = frame.remaining(steady_clock::now());
            if (left <= nanoseconds::zero()) {
                continue; // prepare_frame_generation gives the pair up at once
            }
            waited_each[swapchain] =
                xrfg::wait_fence_bounded(fence.Get(), 1000, left, timers).waited;
        }
        const auto total = steady_clock::now() - frame_started;
        check(waited_each[0] >= microseconds(kBudgetUs), "the first refused swapchain waits the budget");
        check(waited_each[1] + waited_each[2] + waited_each[3] < microseconds(500),
            "the frame's later refused swapchains find the deadline passed");
        // the old bound per swapchain held the thread 4 x 2 ms; the slack is
        // one timer step overshoot on a loaded machine
        check(total < microseconds(kBudgetUs) + milliseconds(2),
            "four refused swapchains in one frame wait the budget in total");
        std::printf("  4 refused swapchains: %.3f ms in total (budget %.3f ms)\n",
            duration<double, std::milli>(total).count(), kBudgetUs / 1000.0);
    }

    // REVIEW_R7 #7: a watch on a fence that never comes is re-armed for a
    // new refusal on another fence or once stale, and the new one fires.
    {
        ComPtr<ID3D12Fence> never;
        ComPtr<ID3D12Fence> later;
        if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(never.GetAddressOf()))) ||
            FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(later.GetAddressOf())))) {
            std::fprintf(stderr, "FAILED: CreateFence\n");
            return 1;
        }
        {
            xrfg::BusyFenceWatch watch(&test_sink, milliseconds(50));
            g_sink_calls = 0;
            watch.watch(never.Get(), 10, 1, 11, 1);
            check(watch.armed(), "a refusal is watched");
            watch.watch(never.Get(), 11, 1, 12, 1);
            check(watch.armed() && watch.rearmed() == 0, "same fence, fresh: the pending watch is kept");
            watch.watch(later.Get(), 5, 2, 22, 1);
            check(watch.armed() && watch.rearmed() == 1, "another fence: the stale watch is re-armed");
            // DCS Control (0216): the stale watch is cancelled and drained by
            // a pool thread, never by the thread that made the refusal, and
            // its old fence coming later completes nothing.
            for (int i = 0; i < 200 && watch.retired() < 1; ++i) {
                std::this_thread::sleep_for(milliseconds(5));
            }
            check(watch.retired() == 1 && watch.last_retire_thread() != std::this_thread::get_id(),
                "the stale watch is retired on a pool thread, not on the calling thread (0216)");
            static_cast<void>(never->Signal(11));
            std::this_thread::sleep_for(milliseconds(60));
            check(g_sink_calls.load() == 0 && watch.armed(),
                "the retired watch's old fence coming does not complete the new watch (0216)");
            static_cast<void>(later->Signal(5));
            for (int i = 0; i < 200 && g_sink_calls.load() == 0; ++i) {
                std::this_thread::sleep_for(milliseconds(5));
            }
            check(g_sink_calls.load() == 1 && g_sink_b.load() == 22 && !watch.armed(),
                "the re-armed watch fires for the new fence (result=3 measured again)");
            watch.watch(never.Get(), 20, 3, 33, 1);
            std::this_thread::sleep_for(milliseconds(80));
            watch.watch(never.Get(), 21, 3, 34, 1);
            check(watch.armed() && watch.rearmed() == 2, "same fence, older than the stale bound: re-armed");
            // The retirement looks at the old fence before it is signalled.
            for (int i = 0; i < 200 && watch.retired() < 2; ++i) {
                std::this_thread::sleep_for(milliseconds(5));
            }
            static_cast<void>(never->Signal(21));
            for (int i = 0; i < 200 && g_sink_calls.load() < 2; ++i) {
                std::this_thread::sleep_for(milliseconds(5));
            }
            check(g_sink_calls.load() == 2 && g_sink_b.load() == 34, "the re-armed watch on the same fence fires");
            check(watch.retired() == 2 && watch.abandoned() == 2,
                "the two events whose fence had not come yet when re-armed are left open, counted");
        }
    }

    // DCS Control (0225): the bounded wait on an event (xrfg::wait_fence_event, the foveated composer's wait). A wait
    // that ran out leaves its registration on the shared event; when that older value completes the event is set,
    // and the next wait, for a value still pending, must not take that wake for its own.
    {
        constexpr std::uint64_t kBase = 0x0000'0001'0002'5F3AULL; // a long session's fence value, past 32 bits
        ComPtr<ID3D12Fence> composed;
        if (FAILED(device->CreateFence(kBase, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(composed.GetAddressOf())))) {
            std::fprintf(stderr, "FAILED: CreateFence\n");
            return 1;
        }
        const HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        check(event != nullptr, "event wait: the event is made");
        check(xrfg::wait_fence_event(composed.Get(), event, 0, 250) == S_OK, "event wait: no value, nothing to wait for");
        check(xrfg::wait_fence_event(composed.Get(), event, kBase, 250) == S_OK, "event wait: a reached value");
        check(xrfg::wait_fence_event(nullptr, event, kBase, 250) == E_INVALIDARG, "event wait: no fence");
        // Slot k's composition does not complete within the bound (a GPU stall): timed out, its registration stays.
        auto started = steady_clock::now();
        check(xrfg::wait_fence_event(composed.Get(), event, kBase + 1, 40) == HRESULT_FROM_WIN32(WAIT_TIMEOUT),
            "event wait: a pending value times out");
        check(steady_clock::now() - started >= milliseconds(20), "event wait: the bound is waited");
        // It completes later: the stale registration sets the event while nobody waits.
        static_cast<void>(composed->Signal(kBase + 1));
        check(WaitForSingleObject(event, 2000) == WAIT_OBJECT_0, "event wait: the stale registration sets the event");
        SetEvent(event); // as it was left: set, not consumed
        // The next real wait, two compositions later, on a value the GPU has not reached: the wake is not its own.
        started = steady_clock::now();
        check(xrfg::wait_fence_event(composed.Get(), event, kBase + 3, 60) == HRESULT_FROM_WIN32(WAIT_TIMEOUT),
            "event wait: a stale wake is not taken for the value (the allocator would be reset under the GPU)");
        check(steady_clock::now() - started >= milliseconds(40), "event wait: after a stale wake the bound is still waited");
        // Reached within the bound, with one more stale wake on the way (the registration for kBase + 3 above fires
        // at kBase + 3 while the wait is for kBase + 4).
        {
            std::thread signaller([&] {
                std::this_thread::sleep_for(milliseconds(5));
                static_cast<void>(composed->Signal(kBase + 3));
                std::this_thread::sleep_for(milliseconds(30));
                static_cast<void>(composed->Signal(kBase + 4));
            });
            started = steady_clock::now();
            const HRESULT result = xrfg::wait_fence_event(composed.Get(), event, kBase + 4, 5000);
            const auto waited = steady_clock::now() - started;
            signaller.join();
            check(result == S_OK && composed->GetCompletedValue() >= kBase + 4,
                "event wait: returns only when the value itself is reached");
            check(waited >= milliseconds(25) && waited < milliseconds(4000),
                "event wait: ends with the value's signal, not with the stale wake nor the bound");
        }
        // A removed device's fence reads UINT64_MAX: never "reached".
        static_cast<void>(composed->Signal(std::numeric_limits<std::uint64_t>::max()));
        check(xrfg::wait_fence_event(composed.Get(), event, kBase + 9, 250) == DXGI_ERROR_DEVICE_REMOVED,
            "event wait: a removed device is reported, not taken for complete");
        if (event != nullptr) {
            CloseHandle(event);
        }
    }
    return 0;
}

} // namespace

// DCS Control (0256): the refused frame's bound; and a prime's checks: no
// synthetic, the current destination before the work slots.
void cold_budget_and_prime() {
    check(xrfg::refused_wait_budget_us(-1) == 0 && xrfg::refused_wait_budget_us(0) == 0,
        "cold budget: off unless set");
    check(xrfg::refused_wait_budget_us(8000) == 8000 && xrfg::refused_wait_budget_us(99999) == 10000,
        "cold budget: as set, 10 ms at most");
    const std::array<std::uint64_t, 3> slots{5, 6, 7};
    const auto late = xrfg::classify_pair_busy(5, 6, 0, std::nullopt, slots);
    check(late.check == xrfg::PairBusyCheck::current_destination && late.fence_value == 6 && late.distance() == 1,
        "prime: the current destination's earlier work");
    const auto full = xrfg::classify_pair_busy(4, 3, 0, std::nullopt, slots);
    check(full.check == xrfg::PairBusyCheck::work_slot && full.fence_value == 5, "prime: every work slot in flight");
    check(xrfg::classify_pair_busy(5, 4, 0, std::nullopt, slots).check == xrfg::PairBusyCheck::none, "prime: free");
}

// DCS Control (0264): the last read of the history slot, on its own fence.
void source_read() {
    const auto late = xrfg::classify_source_busy(5, 7);
    check(late.check == xrfg::PairBusyCheck::source_read && late.fence_value == 7 && late.distance() == 2,
        "source: its last read is on the GPU");
    check(xrfg::classify_source_busy(7, 7).check == xrfg::PairBusyCheck::none, "source: read");
    check(xrfg::classify_source_busy(0, 0).check == xrfg::PairBusyCheck::none, "source: never read");
    check(xrfg::classify_source_busy(UINT64_MAX, 7).check == xrfg::PairBusyCheck::none, "source: device removed");
}

int main() {
    classify_sequences();
    cold_budget_and_prime();
    source_read();
    budget_bounds();
    frame_budget();
    watch_rearm_rule();
    if (fence_waits() != 0) {
        return 1;
    }
    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("pair busy tests passed\n");
    return 0;
}
