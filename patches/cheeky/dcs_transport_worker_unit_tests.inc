// DCS Control (A1): the transport worker's queue (dcs_transport_worker.hpp) and its frame routing, without a GPU.
//   - tasks run in push order, all on one thread that is not the caller's;
//   - drain() returns 0 when idle, waits for running work, and is a no-op on the worker itself;
//   - a task that throws never stops the worker;
//   - stress: 100000 tasks from two producers with drains in between, none lost, none run twice, never concurrent;
//   - routing: every combination of the inputs, only the documented frames go to the worker.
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

    // Routing: all 2^7 input combinations.
    unsigned worker_frames{};
    for (unsigned bits = 0; bits < 128U; ++bits) {
        cheeky::dcsvr::DcsWorkerRouteInput in{};
        in.key = bits & 1U; in.latched_off = bits & 2U; in.peripheral_dlaa = bits & 4U; in.nr_enabled = bits & 8U;
        in.nr_suppressed = bits & 16U; in.nr_before = bits & 32U; in.nr_in_place = bits & 64U;
        const auto route = dcs_worker_route(in);
        const bool nr_runs = in.nr_enabled && !in.nr_suppressed;
        const bool expected_worker = in.key && !in.latched_off && !in.peripheral_dlaa &&
            (!nr_runs || (in.nr_before && in.nr_in_place));
        require((route == DcsWorkerRoute::worker) == expected_worker, "Route: worker exactly for the documented frames");
        if (!in.key) require(route == DcsWorkerRoute::key_off, "Route: key off wins");
        else if (in.latched_off) require(route == DcsWorkerRoute::latched_off, "Route: a failure keeps frames on the render thread");
        else if (in.peripheral_dlaa) require(route == DcsWorkerRoute::peripheral_dlaa, "Route: PeripheralDlaa stays on the render thread");
        else if (nr_runs && !in.nr_before) require(route == DcsWorkerRoute::nr_after_upscaling, "Route: NR after upscaling stays");
        else if (nr_runs && !in.nr_in_place) require(route == DcsWorkerRoute::nr_separate_textures, "Route: NR on separate textures stays");
        require(std::string(cheeky::dcsvr::dcs_worker_route_name(route)) != "?", "Every route has a name");
        worker_frames += route == DcsWorkerRoute::worker ? 1U : 0U;
    }
    // The pilot's configuration (DLSS 5 before upscaling, in place) and SR alone (DLSS 5 off) go to the worker.
    require(worker_frames == 13U, "Route: 13 of 128 combinations run on the worker");
    std::cout << "DCS transport worker: order, drain, exceptions, 100000-task stress and 128 routes passed\n";
}
