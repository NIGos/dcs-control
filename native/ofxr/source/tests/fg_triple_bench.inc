// DCS Control (0123): the NVIDIA composition's GPU time with DCS's cockpit mask and motion vectors, as DCS runs it
// (cockpit_mask, dcs_motion, one-way flow, occlusion handling on), in 2X (one synthetic at 1/2) and in 3X (two at 1/3
// and 2/3), at a headset's eye image (XRFG_TEST_FG_TRIPLE_BENCH). The flight log's comp+pack per pair is the
// composition's and the pack's time printed here. With XRFG_BENCH_FG_EXTRAS (this tree's quality keys):
// XRFG_TEST_FG_TRIPLE_QUALITY=<bits> sets them; unset, every key is off.
// Written so the same file builds against the 0.7.0 patch set (0001-0103) for a like-for-like comparison.
void bench_fg_motion_triple(D3D12WarpFixture& fixture, UINT width, UINT height) {
    constexpr UINT kFrames = 4;
    constexpr int kPairs = 240;
    const double pi = 3.14159265358979;
    DcsMotionScene scene;
    scene.divisor = 9;
    scene.layers = {
        {1, 1.0, 1.0 * pi / 180.0, 18.0, -4.0, 1, 1, 1.0, true, {0.35, 0.35, 0.35}},
        {0, 0.25, 1.0 * pi / 180.0, 0.0, 6.0, 0, 0, 1.0, true, {1.0, 1.0, 1.0}},
    };
    const ReprojectionViews views = make_reprojection_views();
    const DcsMotionFrame a = dcs_motion_frame(scene, width, height, 0.0);
    const DcsMotionFrame b = dcs_motion_frame(scene, width, height, 1.0);
    std::uint32_t quality = 0U;
#ifdef XRFG_BENCH_FG_EXTRAS
    if (char text[32]{}; GetEnvironmentVariableA("XRFG_TEST_FG_TRIPLE_QUALITY", text, sizeof(text)) != 0)
        quality = static_cast<std::uint32_t>(std::strtoul(text, nullptr, 0));
#endif
    struct Pipeline {
        bool triple{};
        std::array<ComPtr<ID3D12Resource>, kFrames> sources{};
        std::array<ComPtr<ID3D12Resource>, 2> currents{};
        std::array<ComPtr<ID3D12Resource>, 2> synthetics{};
        std::shared_ptr<xrfg::D3D12SwapchainHistory> history;
        std::unique_ptr<xrfg::D3D12FrameSynthesizer> synthesizer;
        std::vector<std::uint64_t> composition, pack, total;
    };
    auto counters = std::make_shared<xrfg::CockpitMaskPairCounters>();
    std::array<Pipeline, 2> pipelines{};
    for (UINT index = 0; index < pipelines.size(); ++index) {
        Pipeline& pipeline = pipelines[index];
        pipeline.triple = index == 1;
        for (UINT frame = 0; frame < kFrames; ++frame) {
            pipeline.sources[frame] = create_source_texture(fixture, width, height);
            upload_pattern(fixture, pipeline.sources[frame].Get(), frame % 2U == 0U ? a.image : b.image);
        }
        for (auto& c : pipeline.currents) c = create_source_texture(fixture, width, height);
        for (auto& s : pipeline.synthetics) s = create_source_texture(fixture, width, height);
        std::array<ID3D12Resource*, kFrames> source_pointers{};
        for (UINT i = 0; i < kFrames; ++i) source_pointers[i] = pipeline.sources[i].Get();
        std::array<ID3D12Resource*, 2> current_pointers{pipeline.currents[0].Get(), pipeline.currents[1].Get()};
        std::array<ID3D12Resource*, 2> synthetic_pointers{pipeline.synthetics[0].Get(), pipeline.synthetics[1].Get()};
        pipeline.history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        require(operation_succeeded(pipeline.history->initialize(fixture.device(), fixture.queue(),
                    std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
                    D3D12_RESOURCE_STATE_RENDER_TARGET)), "fg triple bench: history");
        xrfg::D3D12NvidiaOpticalFlowOptions options{};
        options.occlusion_aware = 1;
        options.cockpit_mask = true;
        options.dcs_motion = true;
#ifdef XRFG_BENCH_FG_EXTRAS
        options.fg_quality = quality;
#endif
        pipeline.synthesizer = std::make_unique<xrfg::D3D12FrameSynthesizer>();
        require(operation_succeeded(pipeline.synthesizer->initialize(fixture.device(), fixture.queue(),
                    pipeline.history,
                    std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
                    std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
                    kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET,
                    xrfg::D3D12OpticalFlowBackend::nvidia, options, true)), "fg triple bench: synthesizer");
    }
    const auto with_mvs_b = make_dcs_motion_frame(fixture, scene, width, height, views, 0, 0, true, counters);
    const auto with_mvs_a =
        make_dcs_motion_frame(fixture, scene, width, height, views, 0, 0, true, counters, 0.0, 1.0);
    for (int frame = 0; frame <= kPairs; ++frame) {
        const UINT slot = static_cast<UINT>(frame) % kFrames;
        for (Pipeline& pipeline : pipelines) {
            xrfg::D3D12HistoryCaptureTicket capture{};
            xrfg::D3D12FrameSynthesisTicket ticket{};
            require(operation_succeeded(pipeline.history->capture(slot, &capture)) &&
                        operation_succeeded(pipeline.history->commit(capture)), "fg triple bench: capture");
            auto mask = std::make_shared<xrfg::D3D12CockpitMaskFrame>();
            const auto& source = slot % 2U == 0U ? with_mvs_a : with_mvs_b;
            mask->texture = source->texture;
            mask->ready_fence = source->ready_fence;
            mask->ready_value = source->ready_value;
            mask->views = source->views;
            mask->counters = counters;
            mask->motion_texture = source->motion_texture;
            mask->motion_class_texture = source->motion_class_texture;
            mask->motion = frame > 0;
            mask->motion_class = true;
            mask->motion_views = source->motion_views;
            mask->display_time = 1000 + frame;
            mask->motion_previous_display_time = 999 + frame;
            pipeline.synthesizer->set_cockpit_mask(mask);
            const HRESULT submitted = frame == 0
                ? pipeline.synthesizer->submit_prime(capture, views, 0, &ticket)
                : pipeline.triple
                ? pipeline.synthesizer->submit_pair(capture, views, views, 0, 1, &ticket, std::nullopt, {}, false,
                      1.0F / 3.0F, xrfg::D3D12ExtraSynthetic{1, 2.0F / 3.0F})
                : pipeline.synthesizer->submit_pair(capture, views, views, 0,
                      static_cast<std::uint32_t>(frame % 2), &ticket, std::nullopt, {}, false, 0.5F);
            require(operation_succeeded(submitted), "fg triple bench: submission");
            require_frame_start_gate(*pipeline.synthesizer, "fg triple bench: frame-start gate");
            xrfg::D3D12NvidiaGpuTiming timing{};
            while (pipeline.synthesizer->consume_nvidia_gpu_timing(&timing) == S_OK) {
                if (timing.previous_serial == 0) continue;
                pipeline.composition.push_back(timing.composition_microseconds);
                pipeline.pack.push_back(timing.pack_microseconds);
                pipeline.total.push_back(timing.total_microseconds);
            }
        }
    }
    require(operation_succeeded(pipelines[0].synthesizer->wait_for_idle()) &&
                operation_succeeded(pipelines[1].synthesizer->wait_for_idle()), "fg triple bench: idle");
    const auto median = [](std::vector<std::uint64_t> values) -> std::uint64_t {
        if (values.empty()) return 0;
        std::sort(values.begin(), values.end());
        return values[values.size() / 2];
    };
    for (const Pipeline& pipeline : pipelines) {
        std::cout << "fg triple bench " << width << "x" << height << " x2 " << (pipeline.triple ? "3X" : "2X")
                  << " quality " << quality << ": composition median "
                  << median(pipeline.composition) << " us, pack " << median(pipeline.pack) << " us, comp+pack "
                  << median(pipeline.composition) + median(pipeline.pack) << " us, whole pair "
                  << median(pipeline.total) << " us (" << pipeline.composition.size() << " pairs)" << std::endl;
    }
}
