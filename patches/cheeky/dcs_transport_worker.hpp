#pragma once
// DCS Control (A1, Fable audit 2026-12-07): one worker thread that runs queued tasks in order, one at a time.
//
// The D3D11 -> D3D12 transport (d3d11_d3d12_transport.cpp) uses it to take its private D3D12 work (the DLSS 5 and
// DLSS SR NGX evaluations, the command list and ExecuteCommandLists) off DCS's render thread. A task is a closure;
// tasks run strictly in push order, so every private NGX call is made from this one thread, never two at once.
// drain() returns once every pushed task has finished: the render thread calls it before anything else that touches
// the private device, the NGX runtime or the transport state, so those are never used from two threads at once.
//
// The thread is made on the first push and lives until the process ends (it is never joined: joining in DllMain at
// unload deadlocks on the loader lock). It is named "DCS Control transport worker" and runs at the priority of the
// thread that first pushed (DCS's render thread). If it cannot be made, push() returns false and the caller runs the
// task itself.
//
// Review 2026-12-07 (H1, M2, M3): drain_for() waits in slices of about a millisecond and calls back on every slice
// (the transport flushes DCS's context there when the worker asks for it, and logs a watchdog line); it returns at
// once when the worker thread is gone (killed by ExitProcess) or the process is exiting, and after an optional bound.
#include <windows.h>
#include <d3d12.h>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <new>
#include <utility>
#include <vector>

namespace cheeky::dcsvr {

// True once the process has begun exiting (ExitProcess: the other threads are gone, DllMain runs under the loader
// lock). Nothing may wait for a worker then.
[[nodiscard]] inline bool dcs_process_exiting() noexcept {
    using Fn = BOOLEAN(NTAPI*)();
    static const auto in_progress = [] {
        const auto ntdll = GetModuleHandleW(L"ntdll.dll");
        return ntdll ? reinterpret_cast<Fn>(GetProcAddress(ntdll, "RtlDllShutdownInProgress")) : nullptr;
    }();
    return in_progress != nullptr && in_progress() != 0;
}

class DcsSerialWorker {
public:
    using Task = std::function<void()>;
    enum class DrainEnd : std::uint32_t { idle, timeout, thread_gone, process_exit };
    struct DrainResult {
        std::uint64_t waited_us{}; // 0 when there was nothing to wait for
        DrainEnd end{DrainEnd::idle};
    };

    // Makes the thread if it is not there yet. False when it cannot be made (then never tried again).
    bool start() noexcept {
        std::lock_guard lock(mutex_);
        return start_locked();
    }

    // From now on behave as if the thread could not be made (only before it exists; tests).
    void refuse_thread() noexcept {
        std::lock_guard lock(mutex_);
        if (thread_ == nullptr) start_failed_ = true;
    }

    // Queues a task. False (task not taken) when the thread cannot be made; the caller then runs it inline.
    bool push(Task task) noexcept {
        try {
            std::lock_guard lock(mutex_);
            if (!start_locked()) return false;
            queue_.push_back(std::move(task)); // the vectors keep their capacity: no allocation once warmed up
            pending_.fetch_add(1U, std::memory_order_acq_rel);
            ++pushed_;
        } catch (...) {
            return false;
        }
        work_.notify_one();
        return true;
    }

    // Waits until every task pushed so far has finished. Returns the microseconds waited (0 when it was idle).
    // A no-op on the worker thread itself (a task can never wait for itself).
    std::uint64_t drain() noexcept {
        return drain_for([](std::uint64_t) noexcept {}, INFINITE).waited_us;
    }

    // drain() with a callback on every slice of about a millisecond (with the microseconds waited so far) and a bound
    // (INFINITE: none). Ends early when the worker thread is gone or the process is exiting: then nothing is waited for.
    template <class OnWait>
    DrainResult drain_for(OnWait&& on_wait, const DWORD timeout_ms) noexcept {
        if (pending_.load(std::memory_order_acquire) == 0U) return {};
        if (on_worker()) return {};
        if (dcs_process_exiting()) return {0U, DrainEnd::process_exit};
        LARGE_INTEGER start{}, now{}, frequency{};
        QueryPerformanceFrequency(&frequency);
        QueryPerformanceCounter(&start);
        const auto elapsed_us = [&] {
            QueryPerformanceCounter(&now);
            return frequency.QuadPart > 0
                ? static_cast<std::uint64_t>((now.QuadPart - start.QuadPart) * 1000000 / frequency.QuadPart) : 0U;
        };
        DrainResult result{};
        for (;;) {
            bool finished{};
            {
                std::unique_lock lock(mutex_);
                if (pending_.load(std::memory_order_acquire) != 0U)
                    static_cast<void>(idle_.wait_for(lock, std::chrono::milliseconds(1)));
                finished = pending_.load(std::memory_order_acquire) == 0U;
            }
            const auto waited = elapsed_us();
            result.waited_us = waited;
            if (finished) break;
            if (thread_gone()) { result.end = DrainEnd::thread_gone; break; }
            if (dcs_process_exiting()) { result.end = DrainEnd::process_exit; break; }
            on_wait(waited);
            if (timeout_ms != INFINITE && waited >= static_cast<std::uint64_t>(timeout_ms) * 1000U) {
                result.end = DrainEnd::timeout;
                break;
            }
        }
        if (result.waited_us == 0U) result.waited_us = 1U; // a real wait is never reported as "idle"
        return result;
    }

    // Wakes every drain_for() now (the worker has something for the waiting thread to do, e.g. a flush).
    void wake_drainers() noexcept {
        { std::lock_guard lock(mutex_); }
        idle_.notify_all();
    }

    [[nodiscard]] bool idle() const noexcept { return pending_.load(std::memory_order_acquire) == 0U; }
    [[nodiscard]] bool on_worker() const noexcept {
        return thread_id_ != 0U && GetCurrentThreadId() == thread_id_;
    }
    // The thread was made and has ended (only ExitProcess or a task calling ExitThread ends it).
    [[nodiscard]] bool thread_gone() const noexcept {
        const auto thread = thread_.load(std::memory_order_acquire);
        return thread != nullptr && WaitForSingleObject(thread, 0U) == WAIT_OBJECT_0;
    }
    [[nodiscard]] DWORD thread_id() const noexcept { return thread_id_; }
    [[nodiscard]] std::uint64_t pushed() const noexcept { return pushed_; }
    [[nodiscard]] std::uint64_t executed() const noexcept { return executed_.load(std::memory_order_acquire); }

private:
    bool start_locked() noexcept {
        if (start_failed_) return false;
        if (thread_.load(std::memory_order_relaxed) != nullptr) return true;
        DWORD id{};
        const auto thread = CreateThread(nullptr, 0U, &DcsSerialWorker::main, this, CREATE_SUSPENDED, &id);
        if (thread == nullptr) { start_failed_ = true; return false; }
        // It does the render thread's work: the render thread's priority, and a name for profilers and dumps.
        static_cast<void>(SetThreadPriority(thread, GetThreadPriority(GetCurrentThread())));
        using Describe = HRESULT(WINAPI*)(HANDLE, PCWSTR);
        if (const auto kernel = GetModuleHandleW(L"kernel32.dll"))
            if (const auto describe = reinterpret_cast<Describe>(GetProcAddress(kernel, "SetThreadDescription")))
                static_cast<void>(describe(thread, L"DCS Control transport worker"));
        thread_id_ = id;
        thread_.store(thread, std::memory_order_release);
        ResumeThread(thread);
        return true;
    }
    static DWORD WINAPI main(void* self) noexcept { static_cast<DcsSerialWorker*>(self)->run(); }
    [[noreturn]] void run() noexcept {
        std::vector<Task> batch;
        for (;;) {
            {
                std::unique_lock lock(mutex_);
                work_.wait(lock, [&] { return !queue_.empty(); });
                batch.swap(queue_); // queue_ gets batch's empty buffer back: both keep their capacity
            }
            for (auto& task : batch) {
                // A task must never throw (the transport's are noexcept); a stray exception must not kill the thread
                // with the render thread waiting on it.
                try { task(); } catch (...) {}
                task = nullptr;
                executed_.fetch_add(1U, std::memory_order_acq_rel);
                {
                    std::lock_guard lock(mutex_);
                    pending_.fetch_sub(1U, std::memory_order_acq_rel);
                }
                idle_.notify_all();
            }
            batch.clear();
        }
    }

    std::mutex mutex_;
    std::condition_variable work_, idle_;
    std::vector<Task> queue_;
    std::atomic<std::uint32_t> pending_{}; // queued + running
    std::atomic<std::uint64_t> executed_{};
    std::uint64_t pushed_{};
    std::atomic<HANDLE> thread_{};
    std::atomic<DWORD> thread_id_{};
    bool start_failed_{};
};

// Which transport frames may run on the worker. Only those whose D3D11 work after the evaluation (the composite)
// does not depend on the private evaluation's outcome; every other frame stays on the render thread, unchanged.
struct DcsWorkerRouteInput {
    bool key{};                 // DcsTransportWorker=1
    bool latched_off{};         // a failure on the worker stopped it for the session
    bool peripheral_dlaa{};     // PeripheralDlaa: its result picks the composite base
    bool nr_enabled{};
    bool nr_suppressed{};       // SR only (DLSS 5 off for this view or stopped)
    bool nr_before{};           // NrProcessingOrder=1 (before upscaling)
    bool nr_in_place{};         // NR on the SR input itself (its failure leaves that input untouched)
    bool eye_independent_coverage{}; // AFW envelopes: the NR outcome changes later work (review L3)
};
enum class DcsWorkerRoute : std::uint32_t {
    worker, key_off, latched_off, peripheral_dlaa, nr_after_upscaling, nr_separate_textures, eye_independent_coverage
};
[[nodiscard]] constexpr DcsWorkerRoute dcs_worker_route(const DcsWorkerRouteInput& in) noexcept {
    if (!in.key) return DcsWorkerRoute::key_off;
    if (in.latched_off) return DcsWorkerRoute::latched_off;
    if (in.peripheral_dlaa) return DcsWorkerRoute::peripheral_dlaa;
    if (in.eye_independent_coverage) return DcsWorkerRoute::eye_independent_coverage;
    const bool nr_runs = in.nr_enabled && !in.nr_suppressed;
    if (nr_runs && !in.nr_before) return DcsWorkerRoute::nr_after_upscaling;
    if (nr_runs && !in.nr_in_place) return DcsWorkerRoute::nr_separate_textures;
    return DcsWorkerRoute::worker;
}
[[nodiscard]] constexpr const char* dcs_worker_route_name(DcsWorkerRoute route) noexcept {
    switch (route) {
    case DcsWorkerRoute::worker: return "worker";
    case DcsWorkerRoute::key_off: return "key off";
    case DcsWorkerRoute::latched_off: return "stopped after a failure on the worker";
    case DcsWorkerRoute::peripheral_dlaa: return "PeripheralDlaa on";
    case DcsWorkerRoute::nr_after_upscaling: return "DLSS 5 after upscaling";
    case DcsWorkerRoute::nr_separate_textures: return "DLSS 5 on separate textures";
    case DcsWorkerRoute::eye_independent_coverage: return "eye-independent coverage (AFW)";
    }
    return "?";
}

// done after ready, off the calling thread: a small thread waits for DCS's ready value on the fence (an event set by
// the fence itself), then signals done from the CPU. Used when ready has not arrived within the bound: done is never
// signalled before ready (a monitored fence must not go backwards), and DCS's D3D11 Wait on done still completes once
// DCS has submitted its ready signal. False when it cannot be set up.
// Review 3 (2026-12-07): the caller always queues DCS's D3D11 Wait(done) right after its Signal(ready), so DCS's queue
// cannot signal a later ready before this done; the waiter still never moves the fence back (it does not signal when
// the fence is already at or past done, counted in past_done) and it is bounded: it ends without signalling when the
// device is removed (the removal completes every wait) or after give_up_ms (default 60 s, far beyond the 2 s TDR: a
// ready value that late means DCS stopped submitting, so its queue never reaches the Wait(done); counted in
// abandoned). delay_ms (tests only) holds the signal after ready arrived, to show that DCS's queue waits for it.
struct DcsDeferredDoneStats {
    std::atomic<std::uint64_t> started{}, signalled{}, past_done{}, abandoned{}, removed{};
};
inline DcsDeferredDoneStats& dcs_deferred_done_stats() noexcept {
    static DcsDeferredDoneStats stats;
    return stats;
}
inline constexpr DWORD dcs_deferred_done_give_up_ms = 60000U;
struct DcsDeferredDone {
    ID3D12Fence* fence{};
    std::uint64_t done{};
    HANDLE event{};
    DWORD give_up_ms{dcs_deferred_done_give_up_ms};
    DWORD delay_ms{};
};
inline DWORD WINAPI dcs_deferred_done_main(void* argument) noexcept {
    auto* const state = static_cast<DcsDeferredDone*>(argument);
    auto& stats = dcs_deferred_done_stats();
    const auto start = GetTickCount64();
    bool ready{};
    for (;;) {
        if (WaitForSingleObject(state->event, 50U) == WAIT_OBJECT_0) { ready = true; break; }
        if (state->fence->GetCompletedValue() == UINT64_MAX) { stats.removed.fetch_add(1U); break; }
        if (GetTickCount64() - start >= state->give_up_ms) { stats.abandoned.fetch_add(1U); break; }
    }
    if (ready) {
        if (state->delay_ms != 0U) Sleep(state->delay_ms);
        if (state->fence->GetCompletedValue() >= state->done) stats.past_done.fetch_add(1U); // never move it back
        else if (SUCCEEDED(state->fence->Signal(state->done))) stats.signalled.fetch_add(1U);
    }
    state->fence->Release();
    CloseHandle(state->event);
    delete state;
    return 0U;
}
[[nodiscard]] inline bool dcs_defer_fence_done(ID3D12Fence* const fence, const std::uint64_t ready,
    const std::uint64_t done, const DWORD give_up_ms = dcs_deferred_done_give_up_ms, const DWORD delay_ms = 0U) noexcept {
    const auto event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (event == nullptr) return false;
    auto* const state = new (std::nothrow) DcsDeferredDone{fence, done, event, give_up_ms, delay_ms};
    if (state == nullptr || FAILED(fence->SetEventOnCompletion(ready, event))) {
        delete state;
        CloseHandle(event);
        return false;
    }
    fence->AddRef();
    const auto thread = CreateThread(nullptr, 64U * 1024U, &dcs_deferred_done_main, state,
        STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (thread == nullptr) {
        fence->Release();
        CloseHandle(event);
        delete state;
        return false;
    }
    dcs_deferred_done_stats().started.fetch_add(1U);
    CloseHandle(thread);
    return true;
}

// The "done" value must reach the shared fence whatever happened on the worker, or DCS's D3D11 queue waits forever,
// and it must never get there before DCS's "ready" value (review H1: a CPU Signal(done) followed by DCS's GPU
// Signal(ready), a lower value, may move a monitored fence back and hang DCS's queue on its Wait(done)).
// queue: an empty Wait(ready) + Signal(done) on the private queue, so the value still follows DCS's inputs on the GPU.
// cpu: the queue is unusable (null, or its calls fail): wait on the CPU (at most bound_ms) until DCS's ready value is
//   there (or the device is removed: the fence reads UINT64_MAX), then signal done from the CPU. on_wait() runs on every
//   poll: the transport asks DCS's render thread to flush its context there, so that ready reaches the GPU.
// deferred: ready did not arrive within the bound; a waiter signals done once it does (dcs_defer_fence_done).
// failed: the fence is missing, the CPU signal failed (device removed: the removal itself completes every wait on the
//   fence), or the waiter could not be set up.
enum class DcsForceDone : std::uint32_t { queue, cpu, deferred, failed };
template <class OnWait>
[[nodiscard]] DcsForceDone dcs_force_fence_done(ID3D12CommandQueue* const queue, ID3D12Fence* const fence,
    const std::uint64_t ready, const std::uint64_t done, const DWORD bound_ms, OnWait&& on_wait,
    const DWORD give_up_ms = dcs_deferred_done_give_up_ms, const DWORD delay_ms = 0U) noexcept {
    if (fence == nullptr) return DcsForceDone::failed;
    if (queue != nullptr && SUCCEEDED(queue->Wait(fence, ready)) && SUCCEEDED(queue->Signal(fence, done)))
        return DcsForceDone::queue;
    const auto start = GetTickCount64();
    for (;;) {
        const auto completed = fence->GetCompletedValue();
        if (completed == UINT64_MAX || completed >= ready)
            return SUCCEEDED(fence->Signal(done)) ? DcsForceDone::cpu : DcsForceDone::failed;
        if (GetTickCount64() - start >= bound_ms) break;
        on_wait();
        Sleep(1);
    }
    return dcs_defer_fence_done(fence, ready, done, give_up_ms, delay_ms) ? DcsForceDone::deferred : DcsForceDone::failed;
}
[[nodiscard]] inline DcsForceDone dcs_force_fence_done(ID3D12CommandQueue* const queue, ID3D12Fence* const fence,
    const std::uint64_t ready, const std::uint64_t done, const DWORD bound_ms = 2000U) noexcept {
    return dcs_force_fence_done(queue, fence, ready, done, bound_ms, [] () noexcept {});
}

// Warm-start gate (start-up stall, 2026-12-11). With the key on from the first frame, 4 of 13 DCS starts hung 2-6
// frames after the mission load: DCS's D3D11 queue stopped on the GPU inside the first three worker frames of each
// focus view (calls 4-6, the first reuse of each slot after the three inline first frames), while every job had been
// submitted and the worker was idle. A worker frame is the only place where DCS's queue gets its Wait(done) before the
// private queue has the matching Signal(done) (the worker submits it after the evaluate returns: a wait before its
// signal); the render thread's path always submits Signal(done) first. ~40 engagements switched on mid-flight (the
// session warm: features made, VRAM settled) never hung. So the worker now takes a view's frames only in that regime:
//   - the frame's private SR feature exists and its slot is not fresh (review H2, as before);
//   - when DLSS 5 runs on the frame, its DLSS-NR feature exists for the view (its create, 130-690 ms at DLSS 5's start,
//     runs on the render thread exactly as with the key off: no render-thread wait for the worker, no 0.7 s wait
//     before signal on DCS's queue);
//   - the view ran `frames` consecutive frames inline (key on, worker route), over at least `ms` milliseconds, with the
//     same DLSS 5 state (running or not) and the same DLSS-NR feature;
//   - every other transport view seen in the last `gap_ms` is warm too (all frames move to the worker together).
// Any break sends the view back to the render thread and restarts its count: a fresh slot or textures, a new SR or
// DLSS-NR feature, DLSS 5 starting or stopping, or no frame of the view for more than `gap_ms` (mission load, F10 map,
// pause; a start-up frame longer than that). Defaults: 120 frames, 5000 ms, 1000 ms: at the 45-90 fps of a focus view,
// 2-3 s of frames, and never before 5 s after the view's first frame or its last break, so not before DLSS 5 has
// started (2 s after the focus proof) and run 5 s. frames = ms = 0 (fixtures only) is review H2's first-frame rule plus
// the DLSS-NR feature rule: inline only for a fresh slot or a new SR or DLSS-NR feature; no new-view, DLSS 5 state, gap
// or all-views rule.
inline constexpr std::uint32_t dcs_worker_warm_frames = 120U;
inline constexpr std::uint64_t dcs_worker_warm_ms = 5000U;
inline constexpr std::uint64_t dcs_worker_warm_gap_ms = 1000U;
struct DcsWorkerWarmConfig {
    std::uint32_t frames{dcs_worker_warm_frames};
    std::uint64_t ms{dcs_worker_warm_ms};
    std::uint64_t gap_ms{dcs_worker_warm_gap_ms};
    [[nodiscard]] constexpr bool legacy() const noexcept { return frames == 0U && ms == 0U; }
};
// One transport frame of a view whose route is the worker.
struct DcsWorkerWarmFrame {
    bool slot_fresh{};          // textures or slot (re)made by this frame
    bool sr_feature_ready{};    // the private SR feature exists for this frame's key (no create)
    bool nr_runs{};             // DLSS 5 runs on this frame (in place, before upscaling)
    std::uintptr_t nr_feature{}; // the view's DLSS-NR feature (0: none: this frame would create it)
    std::uint64_t now_ms{};
};
enum class DcsWorkerWarm : std::uint32_t {
    warm, warming, new_view, gap, slot_fresh, sr_feature_new, nr_feature_new, nr_started, nr_stopped, nr_feature_changed
};
[[nodiscard]] constexpr const char* dcs_worker_warm_name(const DcsWorkerWarm state) noexcept {
    switch (state) {
    case DcsWorkerWarm::warm: return "warm";
    case DcsWorkerWarm::warming: return "warming up";
    case DcsWorkerWarm::new_view: return "new view";
    case DcsWorkerWarm::gap: return "no frame of the view for over a second";
    case DcsWorkerWarm::slot_fresh: return "new slot or textures";
    case DcsWorkerWarm::sr_feature_new: return "new private SR feature";
    case DcsWorkerWarm::nr_feature_new: return "new DLSS 5 feature";
    case DcsWorkerWarm::nr_started: return "DLSS 5 started";
    case DcsWorkerWarm::nr_stopped: return "DLSS 5 stopped";
    case DcsWorkerWarm::nr_feature_changed: return "DLSS 5 feature changed";
    }
    return "?";
}
// True for the states that restart the count (the frame runs inline and is the first of a new run).
[[nodiscard]] constexpr bool dcs_worker_warm_break(const DcsWorkerWarm state) noexcept {
    return state != DcsWorkerWarm::warm && state != DcsWorkerWarm::warming;
}
struct DcsWorkerWarmView {
    std::uint64_t view_id{};
    bool seen{}, warm{}, nr_runs{};
    std::uint32_t streak{};        // consecutive inline frames of this run (the break frame is the first)
    std::uint64_t since_ms{}, last_ms{};
    std::uintptr_t nr_feature{};
};
// One frame of one view: warm (the worker may take it) or why not. Updates the view's run.
[[nodiscard]] inline DcsWorkerWarm dcs_worker_warm_step(DcsWorkerWarmView& view, const DcsWorkerWarmFrame& frame,
    const DcsWorkerWarmConfig& config) noexcept {
    // Legacy (fixtures): only the frame's own features and slot count, as review H2's first-frame rule did.
    const bool legacy = config.legacy();
    auto state = DcsWorkerWarm::warm;
    if (!view.seen && !legacy) state = DcsWorkerWarm::new_view;
    else if (view.seen && !legacy && frame.now_ms >= view.last_ms && frame.now_ms - view.last_ms > config.gap_ms)
        state = DcsWorkerWarm::gap;
    else if (frame.slot_fresh) state = DcsWorkerWarm::slot_fresh;
    else if (!frame.sr_feature_ready) state = DcsWorkerWarm::sr_feature_new;
    else if (frame.nr_runs && frame.nr_feature == 0U) state = DcsWorkerWarm::nr_feature_new;
    else if (view.seen && !legacy && frame.nr_runs != view.nr_runs)
        state = frame.nr_runs ? DcsWorkerWarm::nr_started : DcsWorkerWarm::nr_stopped;
    else if (!legacy && frame.nr_runs && view.nr_feature != 0U && frame.nr_feature != view.nr_feature)
        state = DcsWorkerWarm::nr_feature_changed;
    view.seen = true;
    view.last_ms = frame.now_ms;
    view.nr_runs = frame.nr_runs;
    view.nr_feature = frame.nr_runs ? frame.nr_feature : 0U;
    if (state != DcsWorkerWarm::warm) {
        view.warm = false;
        view.streak = 1U;
        view.since_ms = frame.now_ms;
        return state;
    }
    if (view.warm) return DcsWorkerWarm::warm;
    if (view.streak >= config.frames && frame.now_ms - view.since_ms >= config.ms) {
        view.warm = true;
        return DcsWorkerWarm::warm;
    }
    if (view.streak != UINT32_MAX) ++view.streak;
    return DcsWorkerWarm::warming;
}
// The gate over the transport's views (the render thread, under transport_mutex). Views are found by id; a new id takes
// an unused entry or the one seen longest ago (its run starts again if it comes back: never warm by mistake).
template <std::size_t Count>
struct DcsWorkerWarmGate {
    struct Step {
        DcsWorkerWarm state{DcsWorkerWarm::new_view};
        bool worker{};          // this frame may go to the worker
        bool became_warm{};     // this frame ended the view's warm-up
        bool went_cold{};       // the view was warm and this frame sent it back to the render thread
        std::uint32_t streak{}; // inline frames of the run that just ended (became_warm) or of this run
        std::uint64_t run_ms{}; // its length in milliseconds
        bool others_cold{};     // the view is warm but another recent view is not
    };
    DcsWorkerWarmConfig config{};
    std::array<DcsWorkerWarmView, Count> views{};

    Step step(const std::uint64_t view_id, const DcsWorkerWarmFrame& frame) noexcept {
        DcsWorkerWarmView* entry{};
        for (auto& view : views) if (view.seen && view.view_id == view_id) { entry = &view; break; }
        if (entry == nullptr) {
            for (auto& view : views) if (!view.seen) { entry = &view; break; }
            if (entry == nullptr) {
                entry = &views[0];
                for (auto& view : views) if (view.last_ms < entry->last_ms) entry = &view;
            }
            *entry = DcsWorkerWarmView{};
            entry->view_id = view_id;
        }
        const bool was_warm = entry->warm;
        const auto streak = entry->streak;
        const auto since = entry->since_ms;
        Step result{};
        result.state = dcs_worker_warm_step(*entry, frame, config);
        result.became_warm = !was_warm && entry->warm;
        result.went_cold = was_warm && !entry->warm;
        result.streak = result.became_warm ? streak : entry->streak;
        result.run_ms = frame.now_ms - (result.became_warm ? since : entry->since_ms);
        bool others_warm = true;
        if (!config.legacy())
            for (const auto& other : views)
                if (&other != entry && other.seen && !other.warm && frame.now_ms >= other.last_ms &&
                    frame.now_ms - other.last_ms <= config.gap_ms) others_warm = false;
        result.worker = result.state == DcsWorkerWarm::warm && others_warm;
        result.others_cold = result.state == DcsWorkerWarm::warm && !others_warm;
        return result;
    }
};

// Review (start-up stall): every fence value comes from the device's counter, so the shared fence is always below it.
// A fence at or past the next value (something signalled a value never handed out, or a counter that went back) would
// let the private queue's Wait(ready) pass before DCS's inputs, and DCS's lower Signal(ready) would move the fence back
// under a value a queue waits for: never queue a frame on the worker then. UINT64_MAX is a removed device (its own path).
[[nodiscard]] constexpr bool dcs_fence_past_next(const std::uint64_t completed, const std::uint64_t next) noexcept {
    return completed != UINT64_MAX && completed >= next;
}
// Whether this frame is queued on the worker. Everything else runs inline, where DCS's Wait(done) follows the private
// queue's Signal(done) (no wait before its signal) and a failure is known before the composite.
struct DcsWorkerQueueInput {
    bool warm{};          // DcsWorkerWarmGate::Step::worker
    bool fence_ordered{}; // !dcs_fence_past_next
    bool worker_idle{};   // nothing queued or running (the one job storage is free)
    bool thread_alive{};  // the worker thread was made and has not ended (or is not made yet)
};
[[nodiscard]] constexpr bool dcs_worker_may_queue(const DcsWorkerQueueInput& in) noexcept {
    return in.warm && in.fence_ordered && in.worker_idle && in.thread_alive;
}

}  // namespace cheeky::dcsvr
