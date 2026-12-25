// DCS Control (0235): XRFG_TEST_STEREO_LAYERS_BENCH=1 on NVIDIA hardware: a frame's generation the way Quad Views hands
// it over with foveated frame generation: two swapchains with BOTH eyes in one image (two slices), the periphery
// (flow input at 100 %) and the focus (at 50 %), each with its synthesizer, both on one synthesis queue, at 2X and 3X.
// run_layer_swapchains has one swapchain per eye instead, so a difference between the eyes' flows does not show there.
// First every byte of the generated and the real images of 12 pairs, as one hash per swapchain (the same content in
// every run: two builds' lines must be equal), then the times: each synthesizer's own span, and from the periphery's
// pack to the focus's last copy. Sizes: XRFG_STEREO_LAYERS_PERIPHERY / _FOCUS = <width>x<height> (default: a Crystal
// Super's in the user's profile). XRFG_STEREO_LAYERS_PAIRS (default 300, the first 20 left out).
// DCS Control (0276): each part with `flow_fence_per_eye` off and on; the two hashes must be equal.
struct StereoLayer {
    std::array<ComPtr<ID3D12Resource>, 3> sources{};
    std::array<ComPtr<ID3D12Resource>, 2> currents{};
    std::array<ComPtr<ID3D12Resource>, 2> synthetics{};
    std::shared_ptr<xrfg::D3D12SwapchainHistory> history;
    std::unique_ptr<xrfg::D3D12FrameSynthesizer> synthesizer;
    ComPtr<ID3D12Fence> completion;
};

struct StereoLayersRun {
    std::array<std::vector<double>, 2> total_us, pack_us, composition_us; // [0] periphery, [1] focus
    std::vector<double> written_us;
    std::array<std::uint64_t, 2> hash{14695981039346656037ULL, 14695981039346656037ULL}; // FNV-1a, 8 bytes a step
    std::uint64_t bytes{};
};

StereoLayersRun run_stereo_layers(D3D12WarpFixture& fixture, const std::array<std::pair<UINT, UINT>, 2>& sizes,
    int pairs, int warm_up, bool triple, bool hash_outputs, bool fence_per_eye) {
    const ComPtr<ID3D12CommandQueue> shared = synthesis_queue(fixture);
    std::array<StereoLayer, 2> layers{};
    for (std::size_t index = 0; index < layers.size(); ++index) {
        StereoLayer& layer = layers[index];
        const auto [width, height] = sizes[index];
        const UINT step = std::max(1U, (width * 12U + 2712U) / 5424U);
        StereoPattern background;
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            background[eye].resize(static_cast<std::size_t>(width) * height * kBytesPerPixel);
            for (UINT y = 0; y < height; ++y) {
                for (UINT x = 0; x < width; ++x) {
                    const RgbaBytes texel =
                        cursor_background_texel((x + 7U * y / 5U) % kCursorWidth, y % kCursorHeight, eye);
                    std::copy(texel.begin(), texel.end(), background[eye].begin() +
                        static_cast<std::ptrdiff_t>((static_cast<std::size_t>(y) * width + x) * kBytesPerPixel));
                }
            }
        }
        std::array<ID3D12Resource*, 3> source_pointers{};
        for (UINT frame = 0; frame < layer.sources.size(); ++frame) {
            layer.sources[frame] = create_source_texture(fixture, width, height);
            source_pointers[frame] = layer.sources[frame].Get();
            StereoPattern image = background;
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                std::rotate(image[eye].begin(), image[eye].begin() + frame * step * kBytesPerPixel, image[eye].end());
            }
            upload_pattern(fixture, layer.sources[frame].Get(), image);
        }
        for (auto* set : {&layer.currents, &layer.synthetics}) {
            for (auto& texture : *set) {
                texture = create_source_texture(fixture, width, height, D3D12_RESOURCE_STATE_COMMON);
            }
        }
        const std::array<ID3D12Resource*, 2> current_pointers{layer.currents[0].Get(), layer.currents[1].Get()};
        const std::array<ID3D12Resource*, 2> synthetic_pointers{layer.synthetics[0].Get(), layer.synthetics[1].Get()};
        layer.history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        require(operation_succeeded(layer.history->initialize(fixture.device(), fixture.queue(),
                    std::span<ID3D12Resource* const>(source_pointers), D3D12_RESOURCE_STATE_RENDER_TARGET)),
            "stereo layers: history");
        xrfg::D3D12NvidiaOpticalFlowOptions options{};
        options.input_scale = index == 0 ? xrfg::D3D12NvidiaInputScale::full : xrfg::D3D12NvidiaInputScale::half;
        options.foveated_layers = true;
        options.flow_fence_per_eye = fence_per_eye;
        layer.synthesizer = std::make_unique<xrfg::D3D12FrameSynthesizer>();
        require(operation_succeeded(layer.synthesizer->initialize(fixture.device(), shared.Get(), layer.history,
                    std::span<ID3D12Resource* const>(current_pointers),
                    std::span<ID3D12Resource* const>(synthetic_pointers), kFormat, D3D12_RESOURCE_STATE_COMMON,
                    xrfg::D3D12OpticalFlowBackend::nvidia, options, true)), "stereo layers: synthesizer");
        layer.synthesizer->set_foveated_focus(index == 1);
        require_hresult(layer.synthesizer->completion_fence(layer.completion.GetAddressOf()),
            "stereo layers: completion fence");
    }
    const ReprojectionViews views = make_reprojection_views();
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    const HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    StereoLayersRun run;
    for (int frame = 0; frame <= pairs; ++frame) {
        const UINT slot = static_cast<UINT>(frame) % 3U;
        std::array<xrfg::D3D12HistoryCaptureTicket, 2> captures{};
        std::array<xrfg::D3D12FrameSynthesisTicket, 2> tickets{};
        for (std::size_t index = 0; index < layers.size(); ++index) {
            require(operation_succeeded(layers[index].history->capture(slot, &captures[index])) &&
                        operation_succeeded(layers[index].history->commit(captures[index])), "stereo layers: capture");
        }
        for (std::size_t index = 0; index < layers.size(); ++index) {
            xrfg::D3D12FrameSynthesizer& synthesizer = *layers[index].synthesizer;
            const HRESULT submitted = frame == 0
                ? synthesizer.submit_prime(captures[index], views, 0, &tickets[index])
                : synthesizer.submit_pair(captures[index], views, views, 0, 0, &tickets[index], std::nullopt, {}, false,
                      triple ? 1.0F / 3.0F : 0.5F,
                      triple ? std::optional<xrfg::D3D12ExtraSynthetic>(xrfg::D3D12ExtraSynthetic{1, 2.0F / 3.0F})
                             : std::nullopt);
            require(operation_succeeded(submitted), "stereo layers: submission at frame " + std::to_string(frame));
        }
        // Both pairs waited for, then an idle GPU for 4 ms, as between DCS frames.
        for (std::size_t index = 0; index < layers.size(); ++index) {
            if (layers[index].completion->GetCompletedValue() < tickets[index].fence_value) {
                require_hresult(layers[index].completion->SetEventOnCompletion(tickets[index].fence_value, event),
                    "stereo layers: completion event");
                require(WaitForSingleObject(event, 10000) == WAIT_OBJECT_0, "stereo layers: a pair never completed");
            }
        }
        if (frame > 0 && hash_outputs) {
            for (std::size_t index = 0; index < layers.size(); ++index) {
                for (ID3D12Resource* texture : {layers[index].synthetics[0].Get(),
                         triple ? layers[index].synthetics[1].Get() : nullptr, layers[index].currents[0].Get()}) {
                    if (texture == nullptr) continue;
                    const StereoPattern image = readback_pattern(fixture, texture, D3D12_RESOURCE_STATE_COMMON);
                    for (const std::vector<std::uint8_t>& eye : image) {
                        for (std::size_t at = 0; at < eye.size(); at += 8) {
                            std::uint64_t value = 0;
                            std::memcpy(&value, eye.data() + at, std::min<std::size_t>(8, eye.size() - at));
                            run.hash[index] = (run.hash[index] ^ value) * 1099511628211ULL;
                        }
                        run.bytes += eye.size();
                    }
                }
            }
        }
        if (frame > warm_up && !hash_outputs) {
            std::array<xrfg::D3D12NvidiaGpuTiming, 2> matched{};
            bool timed = true;
            for (std::size_t index = 0; index < layers.size(); ++index) {
                bool found = false;
                for (int attempt = 0; attempt < 50 && !found; ++attempt) {
                    xrfg::D3D12NvidiaGpuTiming timing{};
                    while (layers[index].synthesizer->consume_nvidia_gpu_timing(&timing) == S_OK) {
                        if (timing.current_serial == captures[index].serial) {
                            matched[index] = timing;
                            found = true;
                        }
                    }
                    if (!found) Sleep(1);
                }
                timed = timed && found && matched[index].eye_count == kEyeCount;
            }
            if (timed) {
                for (std::size_t index = 0; index < layers.size(); ++index) {
                    run.total_us[index].push_back(static_cast<double>(matched[index].total_microseconds));
                    run.pack_us[index].push_back(static_cast<double>(matched[index].pack_microseconds));
                    run.composition_us[index].push_back(static_cast<double>(matched[index].composition_microseconds));
                }
                run.written_us.push_back(static_cast<double>(matched[1].gpu_end_qpc - matched[0].gpu_begin_qpc) *
                    1.0e6 / static_cast<double>(frequency.QuadPart));
            }
        }
        Sleep(4);
    }
    for (StereoLayer& layer : layers) {
        require(operation_succeeded(layer.synthesizer->wait_for_idle()), "stereo layers: idle");
    }
    CloseHandle(event);
    fixture.require_no_debug_errors();
    return run;
}

void bench_stereo_layers() {
    D3D12WarpFixture fixture(true);
    const auto size_from = [](const char* name, UINT width, UINT height) {
        char text[32]{};
        const DWORD length = GetEnvironmentVariableA(name, text, sizeof(text));
        if (length > 0 && length < sizeof(text)) {
            char* rest = nullptr;
            width = static_cast<UINT>(std::strtoul(text, &rest, 10));
            height = rest != nullptr && *rest == 'x' ? static_cast<UINT>(std::strtoul(rest + 1, nullptr, 10)) : 0U;
            require(width >= 64U && height >= 64U && width <= 16384U && height <= 16384U,
                std::string(name) + " must be <width>x<height>, 64..16384");
        }
        return std::pair<UINT, UINT>{width, height};
    };
    const std::array<std::pair<UINT, UINT>, 2> sizes{size_from("XRFG_STEREO_LAYERS_PERIPHERY", 1076, 1060),
        size_from("XRFG_STEREO_LAYERS_FOCUS", 1952, 1928)};
    char text[16]{};
    const DWORD length = GetEnvironmentVariableA("XRFG_STEREO_LAYERS_PAIRS", text, sizeof(text));
    const int pairs = std::max(length > 0 && length < sizeof(text) ? std::atoi(text) : 300, 40);
    const auto print = [](const char* label, std::vector<double> values) {
        std::sort(values.begin(), values.end());
        const auto at = [&](double p) {
            return values.empty() ? 0.0 : values[static_cast<std::size_t>(p * static_cast<double>(values.size() - 1))];
        };
        std::cout << "; " << label << " " << at(0.1) << "/" << at(0.5) << "/" << at(0.9);
    };
    for (const bool triple : {false, true}) {
        const char* const mode = triple ? "3X" : "2X";
        const StereoLayersRun bytes = run_stereo_layers(fixture, sizes, 12, 0, triple, true, false);
        const StereoLayersRun apart = run_stereo_layers(fixture, sizes, 12, 0, triple, true, true);
        require(bytes.bytes == apart.bytes && bytes.hash == apart.hash,
            std::string("stereo layers: a fence per eye changed the ") + mode + " output");
        std::cout << "stereo layers bytes " << mode << " 12 pairs, " << bytes.bytes << " bytes, hash periphery "
                  << std::hex << bytes.hash[0] << " focus " << bytes.hash[1] << std::dec << std::endl;
    }
    for (const bool fence_per_eye : {false, true}) for (const bool triple : {false, true}) {
        const StereoLayersRun run = run_stereo_layers(fixture, sizes, pairs, 20, triple, false, fence_per_eye);
        std::cout << "stereo layers times " << (triple ? "3X" : "2X") << (fence_per_eye ? " fence per eye" : "") << " " << sizes[0].first << "x" << sizes[0].second
                  << " + " << sizes[1].first << "x" << sizes[1].second << ", p10/p50/p90 us";
        print("periphery total", run.total_us[0]);
        print("focus total", run.total_us[1]);
        print("both written", run.written_us);
        print("periphery pack", run.pack_us[0]);
        print("focus pack", run.pack_us[1]);
        print("periphery composition", run.composition_us[0]);
        print("focus composition", run.composition_us[1]);
        std::cout << "; " << run.written_us.size() << " pairs" << std::endl;
    }
}
