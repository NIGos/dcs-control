// DCS Control (A1): the transport worker's queue (dcs_transport_worker.hpp) and its frame routing, without a GPU.
//   - tasks run in push order, all on one thread that is not the caller's;
//   - drain() returns 0 when idle, waits for running work, and is a no-op on the worker itself;
//   - a task that throws never stops the worker;
//   - stress: 100000 tasks from two producers with drains in between, none lost, none run twice, never concurrent;
//   - routing: every combination of the inputs, only the documented frames go to the worker;
//   - review 2026-12-07: drain_for() bound, callback and dead-thread exit (M3); thread name and priority (L5);
//     done never before ready, the flush request, the deferred done (H1); eye-independent coverage routed off (L3);
//   - review 3: the deferred done waiter is bounded (gives up without signalling) and never moves the fence back.
void dcs_transport_worker_unit_test() {
    using cheeky::dcsvr::DcsSerialWorker;
    using cheeky::dcsvr::DcsWorkerRoute;
    using cheeky::dcsvr::dcs_worker_route;
    auto& worker = *new DcsSerialWorker; // leaked and never joined, as in the runtime
    require(worker.idle() && worker.drain() == 0U && worker.thread_id() == 0U, "A new worker is idle and has no thread");

    // Order and thread.
    std::vector<int> order;
    std::atomic<DWORD> seen_thread{};
    std::atomic<bool> other_thread{};
    for (int i = 0; i < 1000; ++i) {
        require(worker.push([&order, &seen_thread, &other_thread, i] {
            const auto id = GetCurrentThreadId();
            DWORD expected{};
            if (!seen_thread.compare_exchange_strong(expected, id) && expected != id) other_thread = true;
            order.push_back(i);
        }), "Push a task");
    }
    worker.drain();
    require(worker.idle() && order.size() == 1000U, "Every task ran before drain() returned");
    for (int i = 0; i < 1000; ++i) require(order[static_cast<std::size_t>(i)] == i, "Tasks run in push order");
    require(!other_thread && seen_thread == worker.thread_id() && worker.thread_id() != GetCurrentThreadId(),
        "Every task ran on the one worker thread, never the caller's");
    require(!worker.on_worker(), "The caller is not the worker");
    require(worker.drain() == 0U, "drain() on an idle worker does not wait");

    // drain() waits for a running task; on the worker it is a no-op (no self-deadlock).
    std::atomic<bool> release{}, finished{};
    std::atomic<std::uint64_t> inner_drain{~0ULL};
    std::atomic<bool> inner_on_worker{};
    require(worker.push([&] {
        inner_on_worker = worker.on_worker();
        inner_drain = worker.drain();
        while (!release) Sleep(1);
        finished = true;
    }), "Push a blocking task");
    std::thread releaser([&] { Sleep(30); release = true; });
    const auto waited = worker.drain();
    releaser.join();
    require(finished && waited >= 10000U, "drain() waited for the running task (about 30 ms)");
    require(inner_on_worker && inner_drain == 0U, "drain() from a task returns at once");

    // Flight 2026-12-08 (A1 on): "the render thread's wait ended after 610.8 ms (worker idle)" was the worker's own job
    // (the first DLSS 5 frame: D3D12 observer set-up and the DLSS-NR feature create, ~600 ms; the render thread spends
    // ~750 ms on it with the key off), not a lost wakeup. This pins that: a drain ends right after the work it waits for,
    // never later. 200 rounds of a task of 0-3 ms racing the drain, then one task of 600 ms; the drain must return
    // within 50 ms of the task's last instruction (the drain polls every millisecond, so a missed notify costs ~1 ms).
    {
        LARGE_INTEGER frequency{}; QueryPerformanceFrequency(&frequency);
        const auto now_us = [&] {
            LARGE_INTEGER t{}; QueryPerformanceCounter(&t);
            return static_cast<std::uint64_t>(t.QuadPart * 1000000 / frequency.QuadPart);
        };
        std::uint64_t worst_late_us{}, long_late_us{}, long_waited_us{};
        for (unsigned round = 0; round <= 200U; ++round) {
            const DWORD work_ms = round == 200U ? 600U : round % 4U;
            std::atomic<std::uint64_t> ended_us{};
            require(worker.push([&, work_ms] { Sleep(work_ms); ended_us = now_us(); }), "Push a timed task");
            if (round % 3U == 1U) Sleep(1); // sometimes the drain starts with the task already running
            const auto waited = worker.drain();
            const auto returned = now_us();
            require(ended_us != 0U, "drain() returned after the task ran");
            const auto late = returned - ended_us;
            if (round == 200U) { long_late_us = late; long_waited_us = waited; }
            else worst_late_us = (std::max)(worst_late_us, late);
        }
        std::printf("A1 drain wakeup: worst %llu us after a short task ended; 600 ms task: waited %llu us, returned %llu us "
            "after it ended\n", static_cast<unsigned long long>(worst_late_us),
            static_cast<unsigned long long>(long_waited_us), static_cast<unsigned long long>(long_late_us));
        require(worst_late_us < 50000U && long_late_us < 50000U, "A drain ends within 50 ms of the work it waits for");
        require(long_waited_us >= 550000U, "A long job is waited for (the 610 ms flight waits were the job itself)");
    }

    // A throwing task does not kill the worker.
    std::atomic<bool> after_throw{};
    require(worker.push([] { throw std::runtime_error("worker task failure"); }) &&
        worker.push([&] { after_throw = true; }), "Push a throwing task and a follower");
    worker.drain();
    require(after_throw && worker.idle(), "The worker goes on after a task throws");

    // Stress: two producers, 100000 tasks, drains from both, never two tasks at once.
    constexpr unsigned per_producer = 50000U;
    std::atomic<unsigned> running{}, overlap{}, ran{};
    std::vector<std::atomic<unsigned char>> hits(2U * per_producer);
    const auto executed0 = worker.executed();
    const auto produce = [&](unsigned producer) {
        for (unsigned i = 0; i < per_producer; ++i) {
            const auto index = producer * per_producer + i;
            while (!worker.push([&, index] {
                if (running.fetch_add(1U) != 0U) ++overlap;
                hits[index].fetch_add(1U);
                ++ran;
                running.fetch_sub(1U);
            })) {}
            if ((i % 997U) == 0U) worker.drain();
        }
    };
    std::thread second([&] { produce(1U); });
    produce(0U);
    second.join();
    worker.drain();
    require(ran == 2U * per_producer && worker.executed() - executed0 == 2U * per_producer, "Stress: every task ran");
    require(overlap == 0U, "Stress: never two tasks at once");
    for (auto& hit : hits) require(hit.load() == 1U, "Stress: no task lost or run twice");

    // Review M3: drain_for() is bounded, calls back while it waits, and returns at once when the thread is gone.
    {
        std::atomic<bool> go{};
        require(worker.push([&] { while (!go) Sleep(1); }), "Push a task that waits");
        unsigned callbacks{};
        std::uint64_t last_waited{};
        const auto bounded = worker.drain_for([&](std::uint64_t waited) { ++callbacks; last_waited = waited; }, 60U);
        require(bounded.end == DcsSerialWorker::DrainEnd::timeout && bounded.waited_us >= 60000U &&
            bounded.waited_us < 1000000U, "drain_for: the bound ends the wait");
        require(callbacks >= 5U && last_waited > 0U, "drain_for: calls back while it waits");
        go = true;
        require(worker.drain_for([](std::uint64_t) {}, INFINITE).end == DcsSerialWorker::DrainEnd::idle && worker.idle(),
            "drain_for: idle once the task ends");
        auto& doomed = *new DcsSerialWorker; // leaked: its thread ends inside a task, as ExitProcess would end it
        require(doomed.push([] { ExitThread(0U); }), "Push a task that ends the thread");
        for (unsigned i = 0; i < 2000U && !doomed.thread_gone(); ++i) Sleep(1);
        const auto gone = doomed.drain_for([](std::uint64_t) {}, INFINITE);
        require(doomed.thread_gone() && !doomed.idle() && gone.end == DcsSerialWorker::DrainEnd::thread_gone,
            "drain_for: a worker thread that is gone (task never finished) ends the wait at once");
        require(!cheeky::dcsvr::dcs_process_exiting(), "The process is not exiting");
    }
    // Review L5: the thread is named and runs at the priority of the thread that first pushed.
    {
        const auto previous = GetThreadPriority(GetCurrentThread());
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        auto& named = *new DcsSerialWorker; // leaked, never joined
        require(named.push([] {}), "Push to a new worker");
        named.drain();
        SetThreadPriority(GetCurrentThread(), previous);
        const auto thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, named.thread_id());
        require(thread != nullptr, "Open the worker thread");
        require(GetThreadPriority(thread) == THREAD_PRIORITY_ABOVE_NORMAL, "The worker runs at the pushing thread's priority");
        using Describe = HRESULT(WINAPI*)(HANDLE, PWSTR*);
        if (const auto describe = reinterpret_cast<Describe>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription"))) {
            PWSTR name{};
            require(SUCCEEDED(describe(thread, &name)) && name != nullptr &&
                std::wstring(name) == L"DCS Control transport worker", "The worker thread is named");
            LocalFree(name);
        }
        CloseHandle(thread);
    }

    // Routing: all 2^8 input combinations.
    unsigned worker_frames{};
    for (unsigned bits = 0; bits < 256U; ++bits) {
        cheeky::dcsvr::DcsWorkerRouteInput in{};
        in.key = bits & 1U; in.latched_off = bits & 2U; in.peripheral_dlaa = bits & 4U; in.nr_enabled = bits & 8U;
        in.nr_suppressed = bits & 16U; in.nr_before = bits & 32U; in.nr_in_place = bits & 64U;
        in.eye_independent_coverage = bits & 128U;
        const auto route = dcs_worker_route(in);
        const bool nr_runs = in.nr_enabled && !in.nr_suppressed;
        const bool expected_worker = in.key && !in.latched_off && !in.peripheral_dlaa && !in.eye_independent_coverage &&
            (!nr_runs || (in.nr_before && in.nr_in_place));
        require((route == DcsWorkerRoute::worker) == expected_worker, "Route: worker exactly for the documented frames");
        if (!in.key) require(route == DcsWorkerRoute::key_off, "Route: key off wins");
        else if (in.latched_off) require(route == DcsWorkerRoute::latched_off, "Route: a failure keeps frames on the render thread");
        else if (in.peripheral_dlaa) require(route == DcsWorkerRoute::peripheral_dlaa, "Route: PeripheralDlaa stays on the render thread");
        else if (in.eye_independent_coverage) require(route == DcsWorkerRoute::eye_independent_coverage, "Route: eye-independent coverage stays");
        else if (nr_runs && !in.nr_before) require(route == DcsWorkerRoute::nr_after_upscaling, "Route: NR after upscaling stays");
        else if (nr_runs && !in.nr_in_place) require(route == DcsWorkerRoute::nr_separate_textures, "Route: NR on separate textures stays");
        require(std::string(cheeky::dcsvr::dcs_worker_route_name(route)) != "?", "Every route has a name");
        worker_frames += route == DcsWorkerRoute::worker ? 1U : 0U;
    }
    // The pilot's configuration (DLSS 5 before upscaling, in place) and SR alone (DLSS 5 off) go to the worker; never
    // with eye-independent coverage (review L3).
    require(worker_frames == 13U, "Route: 13 of 256 combinations run on the worker");
    // The fence is always signalled (dcs_force_fence_done), on a WARP D3D12 device.
    {
        using cheeky::dcsvr::DcsForceDone;
        using cheeky::dcsvr::dcs_force_fence_done;
        Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
        Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
        Microsoft::WRL::ComPtr<ID3D12Device> device12;
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
        Microsoft::WRL::ComPtr<ID3D12Fence> fence;
        check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
        check(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)));
        check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device12)));
        const D3D12_COMMAND_QUEUE_DESC desc{D3D12_COMMAND_LIST_TYPE_DIRECT};
        check(device12->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)));
        check(device12->CreateFence(0U, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&fence)));
        const auto wait_value = [&](std::uint64_t value) {
            for (unsigned i = 0; i < 2000U && fence->GetCompletedValue() < value; ++i) Sleep(1);
            return fence->GetCompletedValue() >= value;
        };
        // Queue path: done follows ready on the GPU, never before it.
        require(dcs_force_fence_done(queue.Get(), fence.Get(), 1U, 2U) == DcsForceDone::queue, "Usable queue: queue path");
        Sleep(50);
        require(fence->GetCompletedValue() == 0U, "Queue path: done never passes DCS's ready value");
        check(fence->Signal(1U)); // DCS's D3D11 Signal of ready
        require(wait_value(2U), "Queue path: done reached once ready is there");
        // CPU path, ready arrives later: waits for it, then signals done.
        std::thread dcs([&] { Sleep(100); static_cast<void>(fence->Signal(3U)); });
        const auto started = GetTickCount64();
        require(dcs_force_fence_done(nullptr, fence.Get(), 3U, 4U) == DcsForceDone::cpu, "Unusable queue: CPU path");
        const auto cpu_waited = GetTickCount64() - started;
        dcs.join();
        require(cpu_waited >= 80U && fence->GetCompletedValue() == 4U, "CPU path: waits for ready, then done");
        // Review H1: DCS's ready reaches the GPU only when its context is flushed. The CPU path asks for that flush
        // (on_wait) while it waits; here the "flush" makes ready arrive: done follows at once, never before ready.
        std::atomic<unsigned> flush_requests{};
        std::thread flusher;
        const auto flushed_start = GetTickCount64();
        require(dcs_force_fence_done(nullptr, fence.Get(), 5U, 6U, 2000U, [&] {
            if (flush_requests++ == 0U) flusher = std::thread([&] { Sleep(20); static_cast<void>(fence->Signal(5U)); });
        }) == DcsForceDone::cpu, "CPU path with a flush request: done from the CPU");
        flusher.join();
        require(flush_requests >= 1U && fence->GetCompletedValue() == 6U && GetTickCount64() - flushed_start < 1000U,
            "CPU path: asks for DCS's flush, then done right after ready (no 2 s stall)");
        // Ready never arrives within the bound: done is NOT signalled (the fence never passes DCS's ready value, so
        // DCS's later Signal(ready) cannot move it back); a waiter signals done once ready is there.
        const auto bounded = GetTickCount64();
        require(dcs_force_fence_done(nullptr, fence.Get(), 10U, 11U, 200U) == DcsForceDone::deferred,
            "CPU path without ready: deferred after the bound");
        require(GetTickCount64() - bounded < 1000U, "CPU path: the wait is bounded");
        Sleep(50);
        require(fence->GetCompletedValue() == 6U, "Deferred: done never before ready");
        check(fence->Signal(10U)); // DCS's ready, late
        require(wait_value(11U) && fence->GetCompletedValue() == 11U, "Deferred: done follows ready");
        // Review 3: the waiter is bounded. Ready never comes within give_up_ms: it ends without signalling done.
        auto& stats = cheeky::dcsvr::dcs_deferred_done_stats();
        const auto abandoned0 = stats.abandoned.load(), past0 = stats.past_done.load(), signalled0 = stats.signalled.load();
        require(dcs_force_fence_done(nullptr, fence.Get(), 20U, 21U, 50U, [] {}, 200U) == DcsForceDone::deferred,
            "Bounded waiter: deferred");
        for (unsigned i = 0; i < 2000U && stats.abandoned.load() == abandoned0; ++i) Sleep(1);
        require(stats.abandoned.load() == abandoned0 + 1U && fence->GetCompletedValue() == 11U,
            "Bounded waiter: gives up after its bound without signalling done");
        check(fence->Signal(20U));
        Sleep(100);
        require(fence->GetCompletedValue() == 20U, "Bounded waiter: nothing signalled after it gave up");
        // Review 3: the waiter never moves the fence back. DCS's queue ran past done (a later ready, 40) before the
        // waiter signalled: it leaves the fence alone.
        require(dcs_force_fence_done(nullptr, fence.Get(), 30U, 31U, 50U, [] {}, 10000U, 200U) == DcsForceDone::deferred,
            "Held waiter: deferred");
        check(fence->Signal(30U));
        check(fence->Signal(40U));
        for (unsigned i = 0; i < 2000U && stats.past_done.load() == past0; ++i) Sleep(1);
        require(stats.past_done.load() == past0 + 1U && fence->GetCompletedValue() == 40U,
            "Waiter: never moves the fence back below a later value");
        // The ordered case (DCS's queue waits for done after its ready): the held waiter signals done.
        require(dcs_force_fence_done(nullptr, fence.Get(), 50U, 51U, 50U, [] {}, 10000U, 100U) == DcsForceDone::deferred,
            "Ordered waiter: deferred");
        check(fence->Signal(50U));
        require(wait_value(51U) && fence->GetCompletedValue() == 51U && stats.signalled.load() >= signalled0 + 1U,
            "Ordered waiter: done follows ready");
        // No fence at all: reported, nothing to signal.
        require(dcs_force_fence_done(queue.Get(), nullptr, 1U, 2U) == DcsForceDone::failed, "No fence: failed");
        // Device removed: the fence reads UINT64_MAX, so no wait at all.
        Microsoft::WRL::ComPtr<ID3D12Device5> device5;
        if (SUCCEEDED(device12.As(&device5))) {
            device5->RemoveDevice();
            const auto removed = GetTickCount64();
            static_cast<void>(dcs_force_fence_done(nullptr, fence.Get(), 100U, 101U));
            require(GetTickCount64() - removed < 1000U && fence->GetCompletedValue() == UINT64_MAX,
                "Device removed: no wait, every wait on the fence completes");
        }
    }
    std::cout << "DCS transport worker: order, drain, exceptions, 100000-task stress, 128 routes and fence signalling passed\n";
}
