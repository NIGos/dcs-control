// DCS Control: the history read from the application's own image while an earlier read is still unfinished (a graphics card
// at its limit). Part of d3d12_history_tests.cpp.
[[nodiscard]] ComPtr<ID3D12Resource> create_shared_source(D3D12WarpFixture& fixture) {
    const D3D12_HEAP_PROPERTIES properties = heap_properties(D3D12_HEAP_TYPE_DEFAULT);
    D3D12_RESOURCE_DESC description = stereo_texture_description();
    description.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
    ComPtr<ID3D12Resource> texture;
    require_hresult(
        fixture.device()->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &description,
            D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(texture.GetAddressOf())),
        "ID3D12Device::CreateCommittedResource(shared source)");
    return texture;
}

// A source read in place comes round again while its last read is still on the GPU: the application's write of it
// waited for that read on the GPU, so the new read is given at once. The old read stays known until the new one is
// retired: a cancelled lease changes nothing for wait_for_idle.
void test_in_place_read_behind_an_unfinished_one(D3D12WarpFixture& fixture) {
    const ComPtr<ID3D12Resource> source = create_shared_source(fixture);
    ID3D12Resource* const source_pointer = source.Get();
    xrfg::D3D12SwapchainHistory history;
    require(operation_succeeded(history.initialize_in_place(fixture.device(), fixture.queue(),
                std::span<ID3D12Resource* const>(&source_pointer, 1), D3D12_RESOURCE_STATE_COMMON)),
        "in-place order: history");
    ComPtr<ID3D12Fence> read;
    require_hresult(fixture.device()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(read.GetAddressOf())),
        "ID3D12Device::CreateFence(in-place order)");
    xrfg::D3D12HistoryCaptureTicket ticket{};
    const auto take = [&] {
        require(operation_succeeded(history.capture(0, &ticket)) && operation_succeeded(history.commit(ticket)),
            "in-place order: capture");
    };
    take();
    CaptureResources held = acquire_capture_for_inspection(history, ticket);
    require(operation_succeeded(history.retire_consumer(held.lease, read.Get(), 7)), "in-place order: first read");
    take();
    ComPtr<ID3D12Fence> pending;
    std::uint64_t pending_value = 0;
    require(history.pending_consumer(ticket, pending.GetAddressOf(), &pending_value) == S_OK && pending == nullptr,
        "in-place order: nothing to wait for on the CPU");
    held = acquire_capture_for_inspection(history, ticket);
    history.cancel_consumer(held.lease);
    require(read->GetCompletedValue() == 0, "in-place order: the first read is still open");
    std::thread finish([&read] {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        static_cast<void>(read->Signal(7));
    });
    const HRESULT idle = history.wait_for_idle();
    const std::uint64_t completed = read->GetCompletedValue();
    finish.join();
    require(operation_succeeded(idle) && completed == 7, "in-place order: idle waits for the first read");
    held = acquire_capture_for_inspection(history, ticket);
    require(operation_succeeded(history.retire_consumer(held.lease, read.Get(), 9)) &&
                operation_succeeded(read->Signal(9)) && operation_succeeded(history.wait_for_idle()),
        "in-place order: the new read takes the old one's place");
}

// The same with a GPU that is behind: DCS's writes, the reads and the pairs are all queued while the synthesis queue
// is held, on the waits the D3D11 bridge queues (the next write of a source waits for its last read, the pair for
// that write). Every pair is made at once and every picture is the one made with the GPU idle between the frames.
void test_in_place_history_on_a_slow_queue(
    D3D12WarpFixture& fixture,
    xrfg::D3D12OpticalFlowBackend backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx) {
    constexpr std::uint32_t kRing = 3;
    constexpr std::uint32_t kFrames = 7; // a prime, then two rounds of three pairs
    std::array<ComPtr<ID3D12Resource>, kFrames> rendered;
    std::array<StereoPattern, kFrames> frames;
    for (std::uint32_t frame = 0; frame < kFrames; ++frame) {
        frames[frame] = translated_motion_pattern(kWidth, kHeight,
            {static_cast<int>(frame % 4U), static_cast<int>((frame * 2U) % 5U)});
        rendered[frame] = create_shared_source(fixture);
        upload_pattern(fixture, rendered[frame].Get(), frames[frame], true);
    }
    std::array<std::vector<StereoPattern>, 2> pictures; // 0: idle between the frames, 1: held
    std::uint32_t behind = 0;
    for (std::size_t run = 0; run < pictures.size(); ++run) {
        const bool slow = run == 1;
        D3D12_COMMAND_QUEUE_DESC queue_description{};
        queue_description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        queue_description.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH; // as the layer's
        ComPtr<ID3D12CommandQueue> queue;
        require_hresult(fixture.device()->CreateCommandQueue(&queue_description,
                            IID_PPV_ARGS(queue.GetAddressOf())),
            "slow queue: synthesis queue");
        std::array<ComPtr<ID3D12Resource>, kRing> sources, current, synthetic;
        std::array<ID3D12Resource*, kRing> source_pointers{}, current_pointers{}, synthetic_pointers{};
        for (std::uint32_t index = 0; index < kRing; ++index) {
            sources[index] = create_shared_source(fixture);
            current[index] = create_source_texture(fixture);
            synthetic[index] = create_source_texture(fixture);
            source_pointers[index] = sources[index].Get();
            current_pointers[index] = current[index].Get();
            synthetic_pointers[index] = synthetic[index].Get();
        }
        auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        require(operation_succeeded(history->initialize_in_place(fixture.device(), fixture.queue(),
                    std::span<ID3D12Resource* const>(source_pointers), D3D12_RESOURCE_STATE_COMMON)),
            "slow queue: history");
        struct Read {
            ComPtr<ID3D12Fence> fence;
            std::uint64_t value{};
        };
        std::array<Read, kRing> last_read;
        history->set_read_retired_hook([&](std::uint32_t source, ID3D12Fence* fence, std::uint64_t value) {
            last_read[source].fence = fence;
            last_read[source].value = value;
        });
        xrfg::D3D12FrameSynthesizer synthesizer;
        require(operation_succeeded(synthesizer.initialize(fixture.device(), queue.Get(), history,
                    std::span<ID3D12Resource* const>(current_pointers),
                    std::span<ID3D12Resource* const>(synthetic_pointers), kFormat,
                    D3D12_RESOURCE_STATE_RENDER_TARGET, backend)),
            "slow queue: synthesizer");
        const ReprojectionViews views = make_reprojection_views();
        ComPtr<ID3D12Fence> gate;
        require_hresult(fixture.device()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(gate.GetAddressOf())),
            "ID3D12Device::CreateFence(slow queue)");
        std::array<ComPtr<ID3D12CommandAllocator>, kFrames> allocators;
        std::array<ComPtr<ID3D12GraphicsCommandList>, kFrames> lists;
        xrfg::D3D12FrameSynthesisTicket ticket{};
        const auto land = [&] { // wait_for_idle would drop the frame the next pair starts from
            require(operation_succeeded(synthesizer.wait_for_previous_submission(10'000)), "slow queue: idle");
        };
        const auto show = [&](std::uint32_t frame) {
            const std::uint32_t source = frame % kRing;
            // The application's write of the source, as D3D11BridgeSwapchain::before_write queues it.
            const Read& read = last_read[source];
            const bool unfinished = read.fence != nullptr && read.fence->GetCompletedValue() < read.value;
            if (read.fence != nullptr) {
                require_hresult(fixture.queue()->Wait(read.fence.Get(), read.value), "slow queue: the write waits");
            }
            require_hresult(fixture.device()->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                IID_PPV_ARGS(allocators[frame].ReleaseAndGetAddressOf())),
                "slow queue: allocator");
            require_hresult(fixture.device()->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                allocators[frame].Get(), nullptr,
                                IID_PPV_ARGS(lists[frame].ReleaseAndGetAddressOf())),
                "slow queue: list");
            lists[frame]->CopyResource(sources[source].Get(), rendered[frame].Get());
            require_hresult(lists[frame]->Close(), "slow queue: close");
            ID3D12CommandList* const list = lists[frame].Get();
            fixture.queue()->ExecuteCommandLists(1, &list);
            xrfg::D3D12HistoryCaptureTicket capture{};
            require(operation_succeeded(history->capture(source, &capture)) &&
                        operation_succeeded(history->commit(capture)),
                "slow queue: capture");
            const HRESULT result = frame == 0
                ? synthesizer.submit_prime(capture, views, 0, &ticket)
                : synthesizer.submit_pair(capture, views, views, source, source, &ticket);
            if (slow && frame != 0) {
                require(gate->GetCompletedValue() < (frame + kRing - 1U) / kRing, "slow queue: the GPU is held");
                behind += unfinished ? 1U : 0U;
            }
            require(operation_succeeded(result),
                "slow queue: frame " + std::to_string(frame) + (slow ? " held" : "") +
                    (unfinished ? ", its source's last read unfinished," : "") + " was refused");
            if (!slow) {
                land();
            }
        };
        show(0);
        land();
        for (std::uint32_t round = 1; round <= (kFrames - 1U) / kRing; ++round) {
            if (slow) {
                require_hresult(queue->Wait(gate.Get(), round), "slow queue: hold");
            }
            for (std::uint32_t index = 0; index < kRing; ++index) {
                show((round - 1U) * kRing + 1U + index);
            }
            require_hresult(gate->Signal(round), "slow queue: release");
            land();
            for (std::uint32_t index = 0; index < kRing; ++index) {
                const std::uint32_t frame = (round - 1U) * kRing + 1U + index;
                pictures[run].push_back(readback_pattern(
                    fixture, current[frame % kRing].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET));
                require(pictures[run].back() == frames[frame], "slow queue: a real frame is not its own picture");
                pictures[run].push_back(readback_pattern(
                    fixture, synthetic[frame % kRing].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET));
            }
        }
        require(operation_succeeded(synthesizer.wait_for_idle()), "slow queue: the end");
    }
    require(behind == 2, "slow queue: the case did not come up once a round");
    require(pictures[0] == pictures[1], "slow queue: a picture differs from the one made without load");
    std::cout << "in-place history on a slow queue: " << behind << " pairs read behind an unfinished read, "
              << "every picture the same ("
              << (backend == xrfg::D3D12OpticalFlowBackend::nvidia ? "NVIDIA" : "FidelityFX") << ")\n";
}
