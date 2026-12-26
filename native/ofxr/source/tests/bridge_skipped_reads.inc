// DCS Control (0236): a release that was skipped is not a read. Included by
// d3d11_bridge_tests.cpp: two tests with the layer's queue held by a fence, and
// the bench of the calling thread (XRFG_TEST_BRIDGE_SKIPPED_BENCH=1).

// Whether the application's context finishes everything given to it so far.
[[nodiscard]] bool context_finishes(const Devices& devices, std::chrono::milliseconds limit) {
    ComPtr<ID3D11Query> query;
    const D3D11_QUERY_DESC description{D3D11_QUERY_EVENT, 0};
    if (FAILED(devices.d3d11->CreateQuery(&description, query.GetAddressOf()))) {
        return false;
    }
    devices.context->End(query.Get());
    devices.context->Flush();
    const auto deadline = std::chrono::steady_clock::now() + limit;
    do {
        BOOL done = FALSE;
        if (devices.context->GetData(query.Get(), &done, sizeof(done), 0) == S_OK && done) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);
    return false;
}

// A copy of a shared texture queued on the layer's queue and left there, as
// the history capture is.
struct QueuedCapture {
    ComPtr<ID3D12Resource> readback;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;

    [[nodiscard]] bool queue(const Devices& devices, ID3D12Resource* shared) {
        const D3D12_RESOURCE_DESC description = shared->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT64 total = 0;
        devices.d3d12->GetCopyableFootprints(
            &description, 0, 1, 0, &footprint, nullptr, nullptr, &total);
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = total;
        buffer.Height = 1;
        buffer.DepthOrArraySize = 1;
        buffer.MipLevels = 1;
        buffer.SampleDesc.Count = 1;
        buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(devices.d3d12->CreateCommittedResource(
                &heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
                nullptr, IID_PPV_ARGS(readback.GetAddressOf()))) ||
            FAILED(devices.d3d12->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(allocator.GetAddressOf()))) ||
            FAILED(devices.d3d12->CreateCommandList(
                0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                IID_PPV_ARGS(list.GetAddressOf())))) {
            return false;
        }
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = shared; // simultaneous access: no barrier
        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = readback.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        destination.PlacedFootprint = footprint;
        list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
        if (FAILED(list->Close())) {
            return false;
        }
        ID3D12CommandList* const lists[] = {list.Get()};
        devices.queue->ExecuteCommandLists(1, lists);
        return true;
    }

    // Every pixel's red, or -1 where they differ. Once the queue is idle.
    [[nodiscard]] int red() const {
        void* mapped = nullptr;
        const D3D12_RANGE range{0, 8 * 4};
        if (FAILED(readback->Map(0, &range, &mapped))) {
            return -1;
        }
        const auto* bytes = static_cast<const std::uint8_t*>(mapped);
        int value = bytes[0];
        for (std::size_t pixel = 1; pixel < 8; ++pixel) {
            value = bytes[pixel * 4] == bytes[0] ? value : -1;
        }
        const D3D12_RANGE none{0, 0};
        readback->Unmap(0, &none);
        return value;
    }
};

// The layer's queue is stuck behind a fence. A source no frame names (DCS's
// quad-view swapchains behind Quad Views) is written again and again: nothing
// reads it, so the application's context must not wait for that queue.
void test_skipped_release_is_no_read(const Devices& devices) {
    UnsubmittedFixture fixture;
    if (!create_unsubmitted_fixture(devices, &fixture, "skipped read: bridge initialised")) {
        return;
    }
    auto& bridge = fixture.bridge;
    expect(SUCCEEDED(bridge.make_virtual(0)), "skipped read: virtual");
    ComPtr<ID3D12Fence> blocker;
    if (FAILED(devices.d3d12->CreateFence(
            0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(blocker.GetAddressOf())))) {
        expect(false, "skipped read: blocking fence");
        return;
    }
    expect(SUCCEEDED(devices.queue->Wait(blocker.Get(), 1)), "skipped read: queue held");
    for (std::uint32_t frame = 0; frame < 9; ++frame) {
        HRESULT released = E_FAIL;
        expect(render_and_release(devices, bridge, frame % 3,
                   static_cast<std::uint8_t>(10 + frame), &released) && released == S_FALSE,
            "skipped read: the release is skipped");
        expect(bridge.mark_read(frame % 3) == S_FALSE, "skipped read: nothing to mark");
        expect(SUCCEEDED(bridge.frame_ended(false)), "skipped read: unnamed frame");
    }
    expect(context_finishes(devices, std::chrono::milliseconds(1000)),
        "skipped read: the application does not wait for the layer's queue");
    expect(SUCCEEDED(blocker->Signal(1)), "skipped read: queue released");
    // A frame names it after all: the fallback hands over and copies.
    expect(SUCCEEDED(bridge.frame_ended(true)), "skipped read: named");
    expect(bridge.copy_pending_to(fixture.runtime[0].Get()) == S_FALSE,
        "skipped read: the last release is copied on demand");
    expect(SUCCEEDED(bridge.wait_for_idle()), "skipped read: idle");
    expect(runtime_red(devices, fixture.runtime[0].Get()) == 18,
        "skipped read: the runtime image holds the last release");
}

// The application's context waits for the layer's last read of an image only while that read runs: once it has ended
// the next write queues no wait, and the read has seen what it was given either way.
void test_ended_read_queues_no_wait(const Devices& devices) {
    UnsubmittedFixture fixture;
    if (!create_unsubmitted_fixture(devices, &fixture, "ended read: bridge initialised")) {
        return;
    }
    auto& bridge = fixture.bridge;
    HRESULT released = E_FAIL;
    expect(render_and_release(devices, bridge, 0, 40, &released) && released == S_OK &&
        SUCCEEDED(bridge.mark_read(0)) && SUCCEEDED(bridge.wait_for_idle()), "ended read: a read, ended");
    const std::uint64_t before = bridge.context_waits();
    expect(render_and_release(devices, bridge, 0, 50, &released) && SUCCEEDED(bridge.wait_for_idle()),
        "ended read: written again");
    expect(bridge.context_waits() == before, "ended read: the context was made to wait for a read that had ended");
    ComPtr<ID3D12Fence> blocker;
    if (FAILED(devices.d3d12->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(blocker.GetAddressOf())))) {
        expect(false, "ended read: blocking fence");
        return;
    }
    expect(SUCCEEDED(devices.queue->Wait(blocker.Get(), 1)), "ended read: queue held");
    QueuedCapture capture;
    const bool queued = capture.queue(devices, bridge.shared_images()[0]);
    expect(queued && bridge.mark_read(0) == S_OK, "ended read: a read that does not end");
    expect(render_and_release(devices, bridge, 0, 60, &released), "ended read: written while it is read");
    expect(bridge.context_waits() == before + 1, "ended read: the context does not wait for a read still running");
    expect(!context_finishes(devices, std::chrono::milliseconds(200)), "ended read: the write overtakes the read");
    expect(SUCCEEDED(blocker->Signal(1)), "ended read: queue released");
    expect(context_finishes(devices, std::chrono::milliseconds(5000)), "ended read: the application goes on");
    expect(SUCCEEDED(bridge.wait_for_idle()), "ended read: idle");
    expect(queued && capture.red() == 50, "ended read: the read saw the image it was given");
}

// A read that really was queued, then skipped releases of the same image: the
// application still waits for that read, so the read sees what it was given.
void test_outstanding_read_survives_skip(const Devices& devices) {
    UnsubmittedFixture fixture;
    if (!create_unsubmitted_fixture(devices, &fixture, "kept read: bridge initialised")) {
        return;
    }
    auto& bridge = fixture.bridge;
    expect(SUCCEEDED(bridge.make_virtual(0)), "kept read: virtual");
    expect(SUCCEEDED(bridge.frame_ended(true)), "kept read: named, so it hands over");
    constexpr std::uint32_t threshold = xrfg::D3D11BridgeSwapchain::kUnsubmittedFramesBeforeSkip;
    HRESULT released = E_FAIL;
    for (std::uint32_t frame = 0; frame + 1 < threshold; ++frame) {
        expect(render_and_release(devices, bridge, 1 + frame % 2, 200, &released) &&
                   released == S_OK && SUCCEEDED(bridge.frame_ended(false)),
            "kept read: handed over while it counts");
    }
    expect(SUCCEEDED(bridge.wait_for_idle()), "kept read: idle before the queue is held");
    ComPtr<ID3D12Fence> blocker;
    if (FAILED(devices.d3d12->CreateFence(
            0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(blocker.GetAddressOf())))) {
        expect(false, "kept read: blocking fence");
        return;
    }
    expect(SUCCEEDED(devices.queue->Wait(blocker.Get(), 1)), "kept read: queue held");
    std::vector<std::uint8_t> pixels(8 * 8 * 4, 11);
    expect(SUCCEEDED(bridge.before_write(0)), "kept read: before_write");
    devices.context->UpdateSubresource(bridge.d3d11_images()[0], 0, nullptr, pixels.data(), 8 * 4, 0);
    expect(bridge.release(0) == S_OK, "kept read: the last release that hands over");
    QueuedCapture capture;
    const bool queued = capture.queue(devices, bridge.shared_images()[0]);
    expect(queued, "kept read: capture queued");
    expect(bridge.mark_read(0) == S_OK, "kept read: the capture is marked");
    expect(SUCCEEDED(bridge.frame_ended(false)), "kept read: from here it skips");
    for (const std::uint8_t red : {std::uint8_t{99}, std::uint8_t{120}}) {
        expect(render_and_release(devices, bridge, 0, red, &released) && released == S_FALSE,
            "kept read: a skipped release of the image being read");
        expect(SUCCEEDED(bridge.frame_ended(false)), "kept read: unnamed frame");
    }
    expect(!context_finishes(devices, std::chrono::milliseconds(200)),
        "kept read: the application waits for the read still running");
    expect(SUCCEEDED(blocker->Signal(1)), "kept read: queue released");
    expect(context_finishes(devices, std::chrono::milliseconds(5000)), "kept read: the application goes on");
    expect(SUCCEEDED(bridge.wait_for_idle()), "kept read: idle");
    expect(queued && capture.red() == 11, "kept read: the read saw the image it was given");
    expect(SUCCEEDED(bridge.frame_ended(true)), "kept read: named again");
    expect(bridge.copy_pending_to(fixture.runtime[2].Get()) == S_FALSE, "kept read: copied on demand");
    expect(SUCCEEDED(bridge.wait_for_idle()), "kept read: idle after the copy");
    expect(runtime_red(devices, fixture.runtime[2].Get()) == 120, "kept read: the last release is what is copied");
}

// Bench: four sources no frame names beside two that are copied every frame,
// the shape of DCS behind Quad Views. Microseconds of the calling thread in
// the four's before_write, release and mark_read, and of the whole frame; and a
// hash of every image at the end.
void bench_skipped_sources(const Devices& devices) {
    std::array<UnsubmittedFixture, 4> unused;
    std::array<UnsubmittedFixture, 2> named;
    for (auto& source : unused) {
        if (!create_unsubmitted_fixture(devices, &source, "skipped bench: source") ||
            FAILED(source.bridge.make_virtual(0))) {
            expect(false, "skipped bench: source");
            return;
        }
    }
    for (auto& source : named) {
        if (!create_unsubmitted_fixture(devices, &source, "skipped bench: named source")) {
            return;
        }
    }
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> view;
    D3D11_TEXTURE2D_DESC description{};
    description.Width = 512;
    description.Height = 512;
    description.MipLevels = 1;
    description.ArraySize = 1;
    description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D12Fence> fence;
    if (FAILED(devices.d3d11->CreateTexture2D(&description, nullptr, texture.GetAddressOf())) ||
        FAILED(devices.d3d11->CreateRenderTargetView(texture.Get(), nullptr, view.GetAddressOf())) ||
        FAILED(devices.d3d12->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.GetAddressOf())))) {
        expect(false, "skipped bench: work texture");
        return;
    }
    using Clock = std::chrono::steady_clock;
    const auto microseconds = [](Clock::duration value) {
        return std::chrono::duration<double, std::micro>(value).count();
    };
    std::vector<std::uint8_t> pixels(8 * 8 * 4, 0);
    const auto paint = [&](xrfg::D3D11BridgeSwapchain& bridge, std::uint32_t index, std::uint32_t value) {
        const float colour[4] = {static_cast<float>(value % 7) * 0.1F, 0, 0, 1};
        for (int draw = 0; draw < 8; ++draw) {
            devices.context->ClearRenderTargetView(view.Get(), colour);
        }
        std::fill(pixels.begin(), pixels.end(), static_cast<std::uint8_t>(value * 31 + 7));
        devices.context->UpdateSubresource(bridge.d3d11_images()[index], 0, nullptr, pixels.data(), 8 * 4, 0);
    };
    constexpr std::uint32_t kWarm = 300;
    constexpr std::uint32_t kFrames = 1500;
    std::vector<double> before, after, sum, whole;
    for (std::uint32_t frame = 0; frame < kWarm + kFrames; ++frame) {
        const std::uint32_t index = frame % 3;
        const auto start = Clock::now();
        double in_before = 0;
        double in_after = 0;
        for (std::uint32_t source = 0; source < unused.size(); ++source) {
            auto& bridge = unused[source].bridge;
            const auto t0 = Clock::now();
            const HRESULT waited = bridge.before_write(index);
            const auto t1 = Clock::now();
            paint(bridge, index, frame + source);
            const auto t2 = Clock::now();
            const HRESULT released = bridge.release(index);
            const HRESULT marked = bridge.mark_read(index);
            const auto t3 = Clock::now();
            in_before += microseconds(t1 - t0);
            in_after += microseconds(t3 - t2);
            if (FAILED(waited) || released != S_FALSE || FAILED(marked)) {
                expect(false, "skipped bench: an unused source");
                return;
            }
        }
        for (std::uint32_t source = 0; source < named.size(); ++source) {
            auto& bridge = named[source].bridge;
            bool good = SUCCEEDED(bridge.before_write(index));
            paint(bridge, index, frame + 100 + source);
            good = good && bridge.release(index) == S_OK && SUCCEEDED(bridge.mark_read(index));
            if (!good) {
                expect(false, "skipped bench: a named source");
                return;
            }
        }
        for (auto& source : unused) static_cast<void>(source.bridge.frame_ended(false));
        for (auto& source : named) static_cast<void>(source.bridge.frame_ended(true));
        static_cast<void>(devices.queue->Signal(fence.Get(), frame + 1));
        const double frame_us = microseconds(Clock::now() - start);
        if (frame >= kWarm) {
            before.push_back(in_before);
            after.push_back(in_after);
            sum.push_back(in_before + in_after);
            whole.push_back(frame_us);
        }
        // 3 ms a frame at least, and never more than one frame behind.
        while (fence->GetCompletedValue() + 1 < frame + 1 ||
               microseconds(Clock::now() - start) < 3000.0) {
            YieldProcessor();
        }
    }
    std::uint64_t hash = 1469598103934665603ULL;
    const auto add = [&](ID3D12Resource* image) {
        std::vector<std::uint8_t> bytes;
        UINT pitch = 0;
        expect(read_back(devices, image, false, &bytes, &pitch) && !bytes.empty(), "skipped bench: read back");
        for (std::size_t row = 0; row < 8 && !bytes.empty(); ++row) {
            for (std::size_t byte = 0; byte < 8 * 4; ++byte) {
                hash = (hash ^ bytes[row * pitch + byte]) * 1099511628211ULL;
            }
        }
    };
    for (auto& source : unused) {
        static_cast<void>(source.bridge.frame_ended(true));
        expect(source.bridge.copy_pending_to(source.runtime[0].Get()) == S_FALSE,
            "skipped bench: the last release copied on demand");
        expect(SUCCEEDED(source.bridge.wait_for_idle()), "skipped bench: idle");
        add(source.runtime[0].Get());
    }
    for (auto& source : named) {
        expect(SUCCEEDED(source.bridge.wait_for_idle()), "skipped bench: named idle");
        for (auto& image : source.runtime) add(image.Get());
    }
    const auto report = [](std::vector<double>& values) {
        std::sort(values.begin(), values.end());
        double total = 0;
        for (std::size_t index = 0; index < values.size() * 99 / 100; ++index) total += values[index];
        std::cout << values[values.size() / 2] << "/" << total / static_cast<double>(values.size() * 99 / 100)
                  << "/" << values[values.size() * 99 / 100];
    };
    std::cout << "skipped sources bench, us a frame p50/mean of 99 %/p99: four unused ";
    report(sum);
    std::cout << "; before_write ";
    report(before);
    std::cout << "; release and mark ";
    report(after);
    std::cout << "; whole frame ";
    report(whole);
    std::cout << "; " << kFrames << " frames; hash " << std::hex << hash << std::dec << '\n';
}
