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
// unload deadlocks on the loader lock). If it cannot be made, push() returns false and the caller runs the task itself.
#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <utility>

namespace cheeky::dcsvr {

class DcsSerialWorker {
public:
    using Task = std::function<void()>;

    // Makes the thread if it is not there yet. False when it cannot be made (then never tried again).
    bool start() noexcept {
        std::lock_guard lock(mutex_);
        return start_locked();
    }

    // Queues a task. False (task not taken) when the thread cannot be made; the caller then runs it inline.
    bool push(Task task) noexcept {
        try {
            std::lock_guard lock(mutex_);
            if (!start_locked()) return false;
            queue_.push_back(std::move(task));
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
        if (pending_.load(std::memory_order_acquire) == 0U) return 0U;
        if (on_worker()) return 0U;
        LARGE_INTEGER start{}, end{}, frequency{};
        QueryPerformanceCounter(&start);
        {
            std::unique_lock lock(mutex_);
            idle_.wait(lock, [&] { return pending_.load(std::memory_order_acquire) == 0U; });
        }
        QueryPerformanceCounter(&end);
        QueryPerformanceFrequency(&frequency);
        const auto waited = frequency.QuadPart > 0
            ? static_cast<std::uint64_t>((end.QuadPart - start.QuadPart) * 1000000 / frequency.QuadPart) : 0U;
        return waited == 0U ? 1U : waited; // a real wait is never reported as "idle"
    }

    [[nodiscard]] bool idle() const noexcept { return pending_.load(std::memory_order_acquire) == 0U; }
    [[nodiscard]] bool on_worker() const noexcept {
        return thread_id_ != 0U && GetCurrentThreadId() == thread_id_;
    }
    [[nodiscard]] DWORD thread_id() const noexcept { return thread_id_; }
    [[nodiscard]] std::uint64_t pushed() const noexcept { return pushed_; }
    [[nodiscard]] std::uint64_t executed() const noexcept { return executed_.load(std::memory_order_acquire); }

private:
    bool start_locked() noexcept {
        if (start_failed_) return false;
        if (thread_ != nullptr) return true;
        DWORD id{};
        thread_ = CreateThread(nullptr, 0U, &DcsSerialWorker::main, this, 0U, &id);
        if (thread_ == nullptr) { start_failed_ = true; return false; }
        thread_id_ = id;
        return true;
    }
    static DWORD WINAPI main(void* self) noexcept { static_cast<DcsSerialWorker*>(self)->run(); }
    [[noreturn]] void run() noexcept {
        for (;;) {
            Task task;
            {
                std::unique_lock lock(mutex_);
                work_.wait(lock, [&] { return !queue_.empty(); });
                task = std::move(queue_.front());
                queue_.pop_front();
            }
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
    }

    std::mutex mutex_;
    std::condition_variable work_, idle_;
    std::deque<Task> queue_;
    std::atomic<std::uint32_t> pending_{}; // queued + running
    std::atomic<std::uint64_t> executed_{};
    std::uint64_t pushed_{};
    HANDLE thread_{};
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
};
enum class DcsWorkerRoute : std::uint32_t { worker, key_off, latched_off, peripheral_dlaa, nr_after_upscaling, nr_separate_textures };
[[nodiscard]] constexpr DcsWorkerRoute dcs_worker_route(const DcsWorkerRouteInput& in) noexcept {
    if (!in.key) return DcsWorkerRoute::key_off;
    if (in.latched_off) return DcsWorkerRoute::latched_off;
    if (in.peripheral_dlaa) return DcsWorkerRoute::peripheral_dlaa;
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
    }
    return "?";
}

}  // namespace cheeky::dcsvr
