// DCS Control (A1): DcsTransportWorker=1 (dcs_transport_worker.inc) on the deferred DCS focus view, with the pilot's
// transport (DLSS 5 before upscaling, in place, NrFoveated, no PeripheralDlaa). The fixture SR copies its input into
// its output (CheekyFakeCopySrColor) and the fixture DLSS-NR its input (CheekyFakeCopyNrColor), so DCS's output is a
// function of this frame's render; each frame has its own colour from a palette. DCS's whole output texture is read
// back after every frame (the read waits for the D3D11 Wait on the private queue's fence).
// Scenarios:
//   0 exactness and lifecycle: references with the key off; with the key on every frame is byte-identical, with DLSS 5
//     toggled live, the key toggled live, the feature released and created again (mission switch); then a stress run of
//     600 frames toggling all of them; logs: engaged, the per-second count, no failure;
//   1 a DLSS SR evaluation failing on the worker: the frame completes (no wait forever), the worker stops for the
//     session (logged once), the next frames run on the render thread and are byte-identical again;
//   2 a DLSS 5 evaluation failing on the worker: the same, DLSS 5 goes on (on the render thread);
//   4/7 the private device removed inside SR / DLSS 5 on the worker, 5 the same with the key off (baseline): every
//     DCS frame completes; 6 no worker thread (the job runs inline): byte-identical;
//   3 timing (not a ctest): the render thread's time in DCS's evaluate call, key off and on in alternating blocks;
//     DCSC_TEST_HARDWARE=1 runs it on the GPU instead of WARP.
// Review fixes (2026-12-07):
//   8/9 (H1) the private queue unusable (DCSVR_TRANSPORT_WORKER_TEST_QUEUE_FAIL_AT=8) on the worker / inline, with no
//     Flush between DCS's evaluates: no render-thread stall, done never before ready, every frame completes;
//   10 (H2) the SR evaluation fails on the first frame of a new feature (mission switch; a preset hint changed, which recreates only the private feature):
//     the image is the key-off image, the worker is not stopped;
//   2 (L1, L2) a DLSS 5 failure on the worker: the key-off image of that frame, the worker goes on;
//   13 (L2) the same with DCS's colour at a subrect offset (1024) and a non-dyadic scale (128 -> 240), patterned input;
//   11/12 (M1) NGX D3D11 Shutdown / Shutdown1 right after a slow worker frame: the shutdown waits for the evaluation.
// Review 3 (2026-12-07):
//   14 inline (no worker thread), the private queue unusable for job 8, DCS's ready value reaching the GPU 2.5 s late
//     (DCS's queue held by a fence the test signals from the CPU) and no Flush between evaluates: the job's done is
//     deferred to a waiter (held 300 ms more by DCSVR_TRANSPORT_WORKER_TEST_DEFERRED_DELAY_MS); DCS's queue must wait
//     for that done before the next frame's ready, so the waiter never finds the fence past done (which would mean
//     the fence moved back: the H1 hang), every frame completes, the output is byte-identical afterwards.
// Start-up stall (2026-12-11):
//   15 the warm-start gate (dcs_transport_worker.hpp, DcsWorkerWarmGate) with 12 frames: the key switched on, DLSS 5
//     stopped, DLSS 5 started and a mission switch each keep the view on the render thread for twelve frames, then it
//     goes to the worker; byte-identical output throughout. Every other scenario runs the gate's first-frame rule
//     (DCSVR_TRANSPORT_WORKER_WARM_FRAMES=0, _WARM_MS=0).
int dcs_worker_scenario{-1};

// Exact half-precision bits of k/256 (k < 256), for the patterned colour of scenario 13.
std::uint16_t dcs_worker_half(unsigned k) {
    if (k == 0U) return 0U;
    unsigned e = 0U;
    while ((2U << e) <= k) ++e;
    return static_cast<std::uint16_t>(((e + 7U) << 10U) | ((k - (1U << e)) << (10U - e)));
}
void dcs_worker_fill_pattern(ID3D11DeviceContext* context, ID3D11Texture2D* texture, unsigned colour) {
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    std::vector<std::uint16_t> texels(static_cast<std::size_t>(desc.Width) * desc.Height * 4U);
    for (unsigned y = 0; y < desc.Height; ++y)
        for (unsigned x = 0; x < desc.Width; ++x) {
            auto* texel = &texels[(static_cast<std::size_t>(y) * desc.Width + x) * 4U];
            texel[0] = dcs_worker_half((x * 7U + y * 3U + colour * 11U) % 256U);
            texel[1] = dcs_worker_half((x * 13U + y * 5U + colour * 37U) % 256U);
            texel[2] = dcs_worker_half((x * 3U + y * 17U + colour * 29U) % 256U);
            texel[3] = 0x3C00U;
        }
    context->UpdateSubresource(texture, 0U, nullptr, texels.data(), desc.Width * 8U, 0U);
}

std::vector<std::uint8_t> dcs_worker_read_all(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* texture) {
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = 0U; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ; desc.MiscFlags = 0U;
    ComPtr<ID3D11Texture2D> staging;
    require(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging)), "Output readback texture");
    context->CopyResource(staging.Get(), texture);
    // Poll until the copy (after the D3D11 Wait on the private fence) has run, then map. WARP's D3D11 Map blocks with a
    // lock its D3D12 device also takes (ID3D12CommandAllocator::Reset), so a blocking Map while the worker records
    // deadlocks on WARP. DCSC_TEST_BLOCKING_MAP=1 maps at once (for the GPU run). Ten seconds without the frame = hang.
    if (!GetEnvironmentVariableW(L"DCSC_TEST_BLOCKING_MAP", nullptr, 0)) {
        ComPtr<ID3D11Query> done;
        const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT, 0};
        require(SUCCEEDED(device->CreateQuery(&query, &done)), "Frame completion query");
        context->End(done.Get());
        context->Flush();
        BOOL finished{};
        const auto started = GetTickCount64();
        while (context->GetData(done.Get(), &finished, sizeof(finished), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) {
            require(GetTickCount64() - started < 10000U, "The frame completes on the GPU (no wait forever on the private fence)");
            Sleep(0);
        }
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    require(SUCCEEDED(context->Map(staging.Get(), 0U, D3D11_MAP_READ, 0U, &mapped)), "Map output readback");
    const std::size_t row = desc.Width * 8U; // R16G16B16A16_FLOAT
    std::vector<std::uint8_t> bytes(row * desc.Height);
    for (unsigned y = 0; y < desc.Height; ++y)
        std::memcpy(bytes.data() + y * row, static_cast<const std::uint8_t*>(mapped.pData) + y * mapped.RowPitch, row);
    context->Unmap(staging.Get(), 0U);
    return bytes;
}

void verify_dcs_transport_worker(CheekyRuntimeCommandFn command, CheekyRuntimeSnapshotFn get,
    std::uint64_t attachment, ID3D11Device* device, ID3D11DeviceContext* context, HMODULE ngx,
    const std::filesystem::path& log_path, const std::filesystem::path& bin, int scenario) {
    using namespace cheeky::foveated_dlss;
    using Init = NgxResult (*)(unsigned long long, const wchar_t*, ID3D11Device*, const void*, unsigned);
    using Create = NgxResult (*)(ID3D11DeviceContext*, unsigned, NgxParameters*, NgxHandle**);
    using Evaluate = NgxResult (*)(ID3D11DeviceContext*, const NgxHandle*, const NgxParameters*, NgxProgressCallback);
    using Release = NgxResult (*)(NgxHandle*);
    const auto core = GetModuleHandleW(L"_nvngx.dll");
    require(core != nullptr, "Fixture NGX core loaded");
    const auto log_count = [&](const char* text) {
        dcs_flush_trace_log(); // the runtime's ring first (audit 2026-12-08, item 4)
        std::ifstream log(log_path);
        unsigned count{};
        for (std::string line; std::getline(log, line);) count += line.find(text) != std::string::npos ? 1U : 0U;
        return count;
    };
    // The frames counted by the per-second lines.
    const auto logged_worker_frames = [&] {
        dcs_flush_trace_log(); // the runtime's ring first (audit 2026-12-08, item 4)
        std::ifstream log(log_path);
        std::uint64_t total{};
        const std::string key = "DCS transport worker: ";
        for (std::string line; std::getline(log, line);) {
            const auto at = line.find(key);
            if (at != std::string::npos && line.find("focus evaluations off the render thread") != std::string::npos)
                total += std::stoull(line.substr(at + key.size()));
        }
        return total;
    };
    for (unsigned i = 0; i < 400 && log_count("Direct detour installed export=NVSDK_NGX_D3D11_EvaluateFeature_C") < 2U; ++i) Sleep(25);
    require(log_count("Direct detour installed export=NVSDK_NGX_D3D11_EvaluateFeature_C") >= 2U, "Core DX11 evaluate detours");
    require(ngx_succeeded(proc<Init>(ngx, "NVSDK_NGX_D3D11_Init")(42, L".", device, nullptr, 1)), "Record DX11 initialization");
    // The pilot's transport settings, the key off.
    unsigned sequence = 40U;
    const auto set = [&](const char* verb, const char* body) {
        const auto text = "1\n" + std::to_string(++sequence) + "\n" + verb + "\n" + body;
        require(command(attachment, text.c_str()), body);
    };
    set("set", "Enabled=false\nNrEnabled=true\nNrFoveated=true\nPeripheralDlaa=false\nNrProcessingOrder=1\n"
        "D3D11D3D12Transport=true\nAutoStereoAlignment=false\nDcsTransportWorker=false");
    const auto counter = [&](HMODULE module, const char* name) { return proc<unsigned(*)()>(module, name)(); };
    const auto create = proc<Create>(core, "NVSDK_NGX_D3D11_CreateFeature");
    const auto evaluate = proc<Evaluate>(core, "NVSDK_NGX_D3D11_EvaluateFeature");
    const auto release = proc<Release>(core, "NVSDK_NGX_D3D11_ReleaseFeature");
    proc<void(*)(bool)>(ngx, "CheekyFakeCopySrColor")(true);

    // 13: DCS's colour at a subrect offset in a wider texture and a non-dyadic upscale (review L2).
    const bool subrect = scenario == 13;
    const unsigned out_size = subrect ? 240U : 256U, colour_base = subrect ? 1024U : 0U;
    MockNgxParameters parameters;
    parameters.Set("Width", 128U); parameters.Set("Height", 128U);
    parameters.Set("OutWidth", out_size); parameters.Set("OutHeight", out_size);
    parameters.Set("DLSS.Feature.Create.Flags", 2); parameters.Set("PerfQualityValue", 2);
    parameters.Set("MV.Scale.X", 1.F); parameters.Set("MV.Scale.Y", 1.F);
    if (subrect) {
        parameters.Set("DLSS.Input.Color.Subrect.Base.X", colour_base);
        parameters.Set("DLSS.Render.Subrect.Dimensions.Width", 128U);
        parameters.Set("DLSS.Render.Subrect.Dimensions.Height", 128U);
    }
    const char* names[]{"Color", "Depth", "MotionVectors", "Output"};
    std::array<ComPtr<ID3D11Texture2D>, 4> textures;
    for (unsigned i = 0; i < textures.size(); ++i) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = i == 3 ? out_size : 128U;
        if (i == 0) desc.Width += colour_base;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = i == 1 ? DXGI_FORMAT_R32_FLOAT : i == 2 ? DXGI_FORMAT_R16G16_FLOAT : DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        require(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &textures[i])), "Game texture");
        parameters.Set(names[i], static_cast<ID3D11Resource*>(textures[i].Get()));
    }
    const auto output = textures[3].Get();

    // The adapted OpenXR layer's exports: this NGX output proven as the left focus view, every frame.
    const auto layer = LoadLibraryW((bin / "test-fixtures/dcs-layer/CheekyOpenXRLayer.dll").c_str());
    require(layer != nullptr, "Load the Quad Views layer fixture");
    const auto publish = proc<void(*)(const CheekyGazeSnapshotV1*, const DcsQuadLayoutV1*)>(layer, "CheekyFakeDcsLayer");
    const auto qpc = [] { LARGE_INTEGER now{}; QueryPerformanceCounter(&now); return static_cast<std::uint64_t>(now.QuadPart); };
    IUnknown* identity{};
    require(SUCCEEDED(output->QueryInterface(IID_PPV_ARGS(&identity))), "Output identity");
    const auto output_identity = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(identity));
    identity->Release();
    DcsQuadLayoutV1 layout{};
    layout.structure_size = sizeof(layout); layout.valid = 1U; layout.session_generation = 1U; layout.sequence = 1U;
    layout.width = {128U, 128U, out_size, out_size}; layout.height = {128U, 128U, out_size, out_size};
    layout.swapchain = {1U, 2U, 3U, 4U};
    const auto publish_proven = [&] {
        CheekyGazeSnapshotV1 sample{};
        sample.abi_version = CHEEKY_GAZE_ABI_VERSION; sample.structure_size = sizeof(sample);
        sample.status_flags = dcs_quad_focus_required_flags;
        sample.view_count = 2U;
        sample.session_generation = 1U; sample.predicted_display_time = 1;
        sample.publication_qpc = qpc();
        for (unsigned eye = 0; eye < 2U; ++eye) {
            auto& view = sample.views[eye];
            view.structure_size = sizeof(view); view.view_index = eye; view.flags = CHEEKY_GAZE_VIEW_RESOURCE_VALID;
            view.image_rect_width = view.image_rect_height = out_size;
            view.resource_identity = eye == 0U ? output_identity : 0x1234U;
            view.swapchain_identity = layout.swapchain[2U + eye];
        }
        auto published = layout;
        published.publication_qpc = sample.publication_qpc;
        publish(&sample, &published);
    };

    // Eight scene colours (values exact in half precision).
    constexpr float palette[8][4]{
        {0.25F, 0.5F, 0.75F, 1.0F}, {0.75F, 0.25F, 0.125F, 1.0F}, {0.0625F, 0.875F, 0.375F, 1.0F}, {1.0F, 1.0F, 0.5F, 1.0F},
        {0.5F, 0.0F, 1.0F, 1.0F}, {0.125F, 0.125F, 0.125F, 1.0F}, {0.875F, 0.625F, 0.0F, 1.0F}, {0.375F, 0.75F, 0.9375F, 1.0F}};
    constexpr float sentinel[4]{1.0F, 0.0F, 1.0F, 1.0F};
    NgxHandle* focus{};
    const auto paint = [&](unsigned colour) {
        if (subrect) dcs_worker_fill_pattern(context, textures[0].Get(), colour);
        else dcs_clear(device, context, textures[0].Get(), palette[colour]);
    };
    const auto frame = [&](unsigned colour) {
        paint(colour);
        dcs_clear(device, context, output, sentinel);
        publish_proven();
        require(ngx_succeeded(evaluate(context, focus, &parameters, nullptr)), "Focus view frame");
        context->Flush();
        return dcs_worker_read_all(device, context, output);
    };
    const auto new_feature = [&] {
        publish_proven();
        require(ngx_succeeded(create(context, 1, &parameters, &focus)) && focus, "Focus view create");
    };
    const auto nr_active = [&] { return contains(snapshot(get), "\"nr\":\"Active\""); };
    const auto on_transport = [&] { return contains(snapshot(get), "\"execution_path\":\"DX12 Transport\""); };
    new_feature();
    for (unsigned i = 0; i < 100 && !(nr_active() && on_transport()); ++i) frame(0U);
    require(nr_active() && on_transport(), "DLSS 5 active on the focus view, private D3D12 transport");
    const auto nr_module = GetModuleHandleW(L"nvngx_dlssnr.dll");
    require(nr_module != nullptr, "DLSS-NR runtime fixture loaded");
    proc<void(*)(bool)>(nr_module, "CheekyFakeCopyNrColor")(true);
    const auto core_creates0 = counter(core, "CheekyFakeCreates"), core_evaluates0 = counter(core, "CheekyFakeEvaluates");

    // References, key off: with DLSS 5 (nr) and without (sr). Two passes each: the output is a function of the frame.
    std::array<std::vector<std::uint8_t>, 8> ref_nr, ref_sr;
    const auto record = [&](std::array<std::vector<std::uint8_t>, 8>& ref) {
        for (unsigned pass = 0; pass < 2U; ++pass)
            for (unsigned c = 0; c < 8U; ++c) {
                auto bytes = frame(c);
                if (pass == 0U) ref[c] = std::move(bytes);
                else require(bytes == ref[c], "Reference frames repeat exactly with the key off");
            }
        for (unsigned c = 1; c < 8U; ++c) require(ref[c] != ref[c - 1U], "Each frame's output follows its own render");
        const auto sentinel_bytes = [&] {
            dcs_clear(device, context, output, sentinel);
            return dcs_worker_read_all(device, context, output);
        }();
        for (unsigned c = 0; c < 8U; ++c) require(ref[c] != sentinel_bytes, "The transport wrote DCS's output");
    };
    record(ref_nr);
    set("set_session", "NrEnabled=0");
    record(ref_sr);
    set("set_session", "NrEnabled=1");
    for (unsigned i = 0; i < 50 && !nr_active(); ++i) frame(0U);
    require(nr_active(), "DLSS 5 back on");
    require(frame(3U) == ref_nr[3], "DLSS 5 back on: the same output");
    require(log_count("DCS transport worker engaged") == 0U, "The key off never engages the worker");

    bool nr_on = true;
    const auto check = [&](unsigned c, const char* what) {
        require(frame(c) == (nr_on ? ref_nr[c] : ref_sr[c]), what);
    };
    if (scenario == 0) {
        // Key on: every frame byte-identical.
        set("set", "DcsTransportWorker=true");
        for (unsigned round = 0; round < 3U; ++round)
            for (unsigned c = 0; c < 8U; ++c) check(c, "Key on, DLSS 5 on: byte-identical output");
        require(log_count("DCS transport worker engaged") == 1U, "The worker engaged once");
        // DLSS 5 off and on again live.
        set("set_session", "NrEnabled=0"); nr_on = false;
        for (unsigned c = 0; c < 8U; ++c) check(c, "Key on, DLSS 5 off: byte-identical output");
        set("set_session", "NrEnabled=1"); nr_on = true;
        for (unsigned i = 0; i < 50 && !nr_active(); ++i) frame(0U);
        for (unsigned c = 0; c < 8U; ++c) check(c, "Key on, DLSS 5 on again: byte-identical output");
        // Key off and on again live.
        set("set", "DcsTransportWorker=false");
        for (unsigned c = 0; c < 8U; ++c) check(c, "Key off again: byte-identical output");
        require(log_count("DCS transport worker not used: key off") >= 1U, "Key off is logged");
        set("set", "DcsTransportWorker=true");
        for (unsigned c = 0; c < 8U; ++c) check(c, "Key on again: byte-identical output");
        require(log_count("DCS transport worker engaged") == 2U, "Engaged again");
        // Mission switch: DCS releases its feature and creates a new one (the release drains the worker first).
        require(ngx_succeeded(release(focus)), "Release the focus view (mission end)");
        focus = nullptr;
        new_feature();
        for (unsigned i = 0; i < 100 && !(nr_active() && on_transport()); ++i) frame(0U);
        for (unsigned c = 0; c < 8U; ++c) check(c, "New feature on the worker: byte-identical output");
        // Release with the frame's work possibly still queued: no frame in between.
        frame(5U);
        require(ngx_succeeded(release(focus)), "Release right after a worker frame");
        focus = nullptr;
        new_feature();
        for (unsigned i = 0; i < 100 && !(nr_active() && on_transport()); ++i) frame(0U);
        // Stress: 600 frames, random colours, toggles of the key, DLSS 5 and the feature.
        std::uint32_t random = 0x2468ACE1U;
        const auto next = [&] { random ^= random << 13U; random ^= random >> 17U; random ^= random << 5U; return random; };
        bool key = true;
        const auto started = GetTickCount64();
        for (unsigned i = 0; i < 600U; ++i) {
            if (i % 37U == 36U) { key = !key; set("set", key ? "DcsTransportWorker=true" : "DcsTransportWorker=false"); }
            if (i % 53U == 52U) {
                nr_on = !nr_on;
                set("set_session", nr_on ? "NrEnabled=1" : "NrEnabled=0");
                if (nr_on) for (unsigned j = 0; j < 50 && !nr_active(); ++j) frame(0U);
            }
            if (i % 200U == 199U) {
                require(ngx_succeeded(release(focus)), "Stress: release");
                focus = nullptr;
                new_feature();
                for (unsigned j = 0; j < 100 && !on_transport(); ++j) frame(0U);
                if (nr_on) for (unsigned j = 0; j < 50 && !nr_active(); ++j) frame(0U);
            }
            const auto c = next() % 8U;
            check(c, "Stress: byte-identical output");
        }
        const auto stress_ms = GetTickCount64() - started;
        // One more second on the worker so the per-second line is written.
        if (!key) set("set", "DcsTransportWorker=true");
        if (!nr_on) { set("set_session", "NrEnabled=1"); nr_on = true; for (unsigned j = 0; j < 50 && !nr_active(); ++j) frame(0U); }
        const auto tail = GetTickCount64();
        while (GetTickCount64() - tail < 1200U) check(static_cast<unsigned>(next() % 8U), "Tail: byte-identical output");
        require(logged_worker_frames() > 0U && log_count("focus evaluations off the render thread") >= 1U,
            "The per-second line counts frames evaluated off the render thread");
        // The running counts are labelled as such (audit 2026-12-08 M3): the rest of the line is per second.
        require(log_count("; since start: failures ") >= 1U,
            "The per-second line labels its running counts since start");
        require(log_count("DCS transport worker stopped for this session") == 0U, "No failure on the worker");
        require(counter(core, "CheekyFakeCreates") == core_creates0 && counter(core, "CheekyFakeEvaluates") == core_evaluates0,
            "DCS's own feature never created or evaluated");
        std::printf("A1 stress: 600 frames in %llu ms; frames logged off the render thread: %llu\n",
            static_cast<unsigned long long>(stress_ms), static_cast<unsigned long long>(logged_worker_frames()));
    } else if (scenario == 2 || scenario == 13) {
        // A DLSS 5 evaluation failing on the worker (review L1, L2): the frame is the key-off frame with the same failure
        // (DCS's colour, unchanged by the failed DLSS 5, under the composite), and the worker goes on.
        const auto fail_nr = [&] { proc<void(*)(unsigned)>(nr_module, "CheekyFakeFailNextEvaluations")(1U); };
        std::array<std::vector<std::uint8_t>, 8> ref_fail;
        unsigned same_as_success{};
        for (unsigned c = 0; c < 8U; ++c) {
            fail_nr();
            ref_fail[c] = frame(c);
            same_as_success += ref_fail[c] == ref_nr[c] ? 1U : 0U;
            for (unsigned i = 0; i < 50 && !nr_active(); ++i) frame(0U);
        }
        set("set", "DcsTransportWorker=true");
        for (unsigned c = 0; c < 8U; ++c) check(c, "Key on before the failure: byte-identical output");
        require(log_count("DCS transport worker engaged") == 1U, "Engaged");
        unsigned identical{};
        for (unsigned c = 0; c < 8U; ++c) {
            fail_nr();
            const auto failed = frame(c);
            identical += failed == ref_fail[c] ? 1U : 0U;
            for (unsigned i = 0; i < 50 && !nr_active(); ++i) frame(0U);
        }
        std::printf("A1 DLSS 5 failure (%s): %u of 8 failing frames byte-identical to key off; key off: %u of 8 failing "
            "frames equal to the successful ones\n", subrect ? "colour at x=1024, 128->240" : "colour at 0, 128->256",
            identical, same_as_success);
        require(identical == 8U, "A failing DLSS 5 frame on the worker is the key-off frame, byte for byte");
        require(log_count("DCS transport worker stopped for this session") == 0U, "A DLSS 5 failure never stops the worker");
        for (unsigned round = 0; round < 2U; ++round)
            for (unsigned c = 0; c < 8U; ++c) check(c, "After the DLSS 5 failures: byte-identical output on the worker");
        require(log_count("DCS transport worker engaged") == 1U && log_count("DCS transport worker not used") == 0U,
            "The frames stay on the worker");
        require(nr_active(), "DLSS 5 goes on after the failures");
    } else if (scenario == 8 || scenario == 9) {
        // Review H1: the private queue is unusable for job 8 while the fence and DCS's device work; DCS does not Flush
        // between its evaluates. "done" must follow DCS's "ready" (only on the GPU after DCS's context is flushed), and
        // the render thread must not stall on the worker's wait for it.
        set("set", "DcsTransportWorker=true");
        for (unsigned c = 0; c < 8U; ++c) check(c, "Before the queue failure: byte-identical output");
        LARGE_INTEGER frequency{}; QueryPerformanceFrequency(&frequency);
        double longest_ms{};
        for (unsigned i = 0; i < 6U; ++i) {
            paint(i % 8U);
            publish_proven();
            LARGE_INTEGER a{}, b{};
            QueryPerformanceCounter(&a);
            static_cast<void>(evaluate(context, focus, &parameters, nullptr)); // no Flush after it, as in DCS
            QueryPerformanceCounter(&b);
            longest_ms = (std::max)(longest_ms, double(b.QuadPart - a.QuadPart) * 1000.0 / double(frequency.QuadPart));
        }
        dcs_worker_read_all(device, context, output); // fails after 10 s if DCS's queue never gets past its Wait
        const auto flushes = log_count("flushed DCS's context");
        std::printf("A1 queue unusable (%s), no Flush between evaluates: longest evaluate %.1f ms, flushes for the CPU "
            "done %u\n", scenario == 8 ? "worker" : "inline", longest_ms, flushes);
        require(longest_ms < 1000.0, "No render-thread stall waiting for DCS's ready value");
        require(log_count("signalled from the CPU (ok)") == 1U, "done signalled from the CPU, after ready");
        // Inline the job runs before DCS's commands are submitted, so it must flush; on the worker, WARP may already
        // have run DCS's ready signal (the GPU gate runs this on NVIDIA, where it waits for the flush).
        if (scenario == 9) require(flushes >= 1U, "Inline: DCS's context flushed so its ready signal reaches the GPU");
        for (unsigned c = 0; c < 8U; ++c) check(c, "After the queue failure: byte-identical output");
    } else if (scenario == 14) {
        set("set", "DcsTransportWorker=true");
        for (unsigned c = 0; c < 8U; ++c) check(c, "Before the queue failure: byte-identical output");
        // A fence on DCS's adapter, shared into DCS's device: DCS's queue waits on it, the test signals it from the CPU.
        ComPtr<IDXGIDevice> dxgi_device;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<ID3D12Device> device12;
        ComPtr<ID3D12Fence> gate12;
        ComPtr<ID3D11Device5> device5;
        ComPtr<ID3D11Fence> gate11;
        ComPtr<ID3D11DeviceContext4> context4;
        require(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi_device))) && SUCCEEDED(dxgi_device->GetAdapter(&adapter)),
            "DCS's adapter");
        require(SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device12))),
            "D3D12 device on DCS's adapter");
        require(SUCCEEDED(device12->CreateFence(0U, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&gate12))), "Gate fence");
        HANDLE shared{};
        require(SUCCEEDED(device12->CreateSharedHandle(gate12.Get(), nullptr, GENERIC_ALL, nullptr, &shared)), "Share the gate");
        require(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&device5))) &&
            SUCCEEDED(device5->OpenSharedFence(shared, IID_PPV_ARGS(&gate11))), "Open the gate in DCS's device");
        CloseHandle(shared);
        require(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&context4))), "DCS's context 4");
        // Job 8: DCS's queue is held before its ready signal for 2.5 s (more than the 2 s CPU bound of the done).
        require(SUCCEEDED(context4->Wait(gate11.Get(), 1U)), "Hold DCS's queue");
        context->Flush();
        const auto held = GetTickCount64();
        std::thread opener([&] { Sleep(2500U); static_cast<void>(gate12->Signal(1U)); });
        LARGE_INTEGER frequency{}; QueryPerformanceFrequency(&frequency);
        double first_ms{}, later_ms{};
        for (unsigned i = 0; i < 6U; ++i) {
            paint(i % 8U);
            publish_proven();
            LARGE_INTEGER a{}, b{};
            QueryPerformanceCounter(&a);
            static_cast<void>(evaluate(context, focus, &parameters, nullptr)); // no Flush after it, as in DCS
            QueryPerformanceCounter(&b);
            const double ms = double(b.QuadPart - a.QuadPart) * 1000.0 / double(frequency.QuadPart);
            if (i == 0U) first_ms = ms; else later_ms = (std::max)(later_ms, ms);
        }
        opener.join();
        dcs_worker_read_all(device, context, output); // fails after 10 s if DCS's queue never gets past a Wait
        const auto completed_ms = GetTickCount64() - held;
        // At least a second of frames afterwards: the per-second line reports the waiter's outcome.
        const auto tail = GetTickCount64();
        unsigned c = 0;
        while (GetTickCount64() - tail < 1300U) check(c++ % 8U, "After the late ready: byte-identical output");
        std::printf("A1 inline, queue unusable, DCS's ready 2.5 s late, no Flush: failing evaluate %.0f ms, later evaluates "
            "up to %.0f ms, all frames done after %llu ms; deferred done signalled %u, found past done %u\n",
            first_ms, later_ms, static_cast<unsigned long long>(completed_ms),
            log_count("a deferred done reached the fence after DCS's late ready value"),
            log_count("found the fence already past it"));
        require(log_count("deferred: DCS's ready value was not there after 2 s") == 1U,
            "The failing job's done was deferred to a waiter (ready more than 2 s late)");
        require(log_count("found the fence already past it") == 0U,
            "DCS's queue waited for the deferred done: the fence never ran past it (it would have moved back)");
        require(log_count("a deferred done reached the fence after DCS's late ready value") == 1U,
            "The waiter signalled done once, after DCS's ready value");
        require(log_count("gave up after") == 0U, "The waiter did not give up");
    } else if (scenario == 10) {
        // Review H2: the SR evaluation fails on the first frame of a new private feature. The key-off frame first.
        const auto private_evaluations = [&] { return counter(ngx, "CheekyFakeEvaluates"); };
        const auto failing_frame = [&](unsigned c) {
            const auto before = private_evaluations();
            proc<void(*)(unsigned)>(ngx, "CheekyFakeFailNextEvaluations")(1U);
            for (unsigned i = 0; i < 100U; ++i) {
                auto bytes = frame(c);
                if (private_evaluations() > before) return bytes;
            }
            require(false, "The failing SR evaluation ran");
            return std::vector<std::uint8_t>{};
        };
        const auto settle = [&] {
            for (unsigned i = 0; i < 100 && !(nr_active() && on_transport()); ++i) frame(0U);
            frame(0U); frame(0U);
        };
        const auto mission_switch = [&] {
            require(ngx_succeeded(release(focus)), "Release the focus view (mission end)");
            focus = nullptr;
            new_feature();
        };
        mission_switch();
        const auto ref_new = failing_frame(1U);
        settle();
        parameters.Set("DLSS.Hint.Render.Preset.Balanced", 4U);
        const auto ref_quality = failing_frame(2U);
        parameters.Set("DLSS.Hint.Render.Preset.Balanced", 0U);
        settle();
        set("set", "DcsTransportWorker=true");
        for (unsigned c = 0; c < 8U; ++c) check(c, "Key on: byte-identical output");
        require(log_count("DCS transport worker engaged") == 1U, "Engaged");
        mission_switch();
        require(failing_frame(1U) == ref_new, "SR failing on a new feature's first frame: the key-off image");
        settle();
        // A preset hint DCS did not set when it created this feature (keys set at creation are replayed).
        const auto feature_creates = log_count("D3D12 canonical create");
        parameters.Set("DLSS.Hint.Render.Preset.Performance", 4U);
        require(failing_frame(2U) == ref_quality, "SR failing on a recreated feature's first frame: the key-off image");
        require(log_count("D3D12 canonical create") == feature_creates + 1U, "The preset hint recreated the private feature");
        parameters.Set("DLSS.Hint.Render.Preset.Performance", 0U);
        settle();
        for (unsigned c = 0; c < 8U; ++c) check(c, "After the first-frame failures: byte-identical output");
        require(log_count("DCS transport worker stopped for this session") == 0U,
            "A failure on a first frame (run on the render thread) never stops the worker");
        require(log_count("first frame of a new") >= 2U, "The first frames ran on the render thread, logged");
    } else if (scenario == 11 || scenario == 12) {
        // Review M1: DCS shuts NGX down right after a frame whose evaluation is still running on the worker.
        set("set", "DcsTransportWorker=true");
        for (unsigned c = 0; c < 8U; ++c) check(c, "Key on: byte-identical output");
        static HMODULE observed_ngx{};
        static std::atomic<int> met_evaluation{-1};
        observed_ngx = ngx;
        proc<void(*)(void(*)())>(core, "CheekyFakeObserveShutdown")(
            [] { met_evaluation = proc<bool(*)()>(observed_ngx, "CheekyFakeInEvaluation")() ? 1 : 0; });
        proc<void(*)(unsigned)>(ngx, "CheekyFakeSlowEvaluations")(200U);
        paint(3U);
        publish_proven();
        require(ngx_succeeded(evaluate(context, focus, &parameters, nullptr)), "Slow worker frame");
        const auto in_evaluation = proc<bool(*)()>(ngx, "CheekyFakeInEvaluation");
        for (unsigned i = 0; i < 2000U && !in_evaluation(); ++i) Sleep(1);
        require(in_evaluation(), "The worker is inside the slow SR evaluation");
        // Shutdown1 as DCS's SDK library calls the core: the device and a pointer to the status the core writes.
        std::uint32_t status = 0xFFFFFFFFU;
        proc<void(*)(std::uint32_t*)>(core, "CheekyFakeExpectShutdownStatus")(&status);
        const auto started = GetTickCount64();
        if (scenario == 11) require(ngx_succeeded(proc<NgxResult(*)()>(core, "NVSDK_NGX_D3D11_Shutdown")()), "Shutdown");
        else require(ngx_succeeded(proc<NgxResult(*)(ID3D11Device*, std::uint32_t*, void*, void*)>(core,
            "NVSDK_NGX_D3D11_Shutdown1")(device, &status, nullptr, nullptr)), "Shutdown1");
        const auto shutdown_ms = GetTickCount64() - started;
        if (scenario == 12)
            require(proc<std::uint32_t*(*)()>(core, "CheekyFakeShutdownStatus")() == &status && status == 0U,
                "Shutdown1 after the drain: the core got DCS's status pointer and wrote it");
        proc<void(*)(unsigned)>(ngx, "CheekyFakeSlowEvaluations")(0U);
        proc<void(*)(void(*)())>(core, "CheekyFakeObserveShutdown")(nullptr);
        dcs_worker_read_all(device, context, output);
        std::printf("A1 NGX D3D11 %s after a slow worker frame: returned after %llu ms, met the evaluation: %d\n",
            scenario == 11 ? "Shutdown" : "Shutdown1", static_cast<unsigned long long>(shutdown_ms), met_evaluation.load());
        require(met_evaluation == 0 && shutdown_ms >= 50U, "The NGX shutdown waits for the worker's evaluation");
        focus = nullptr; // the core dropped every feature at shutdown
    } else if (scenario == 1) {
        set("set", "DcsTransportWorker=true");
        for (unsigned c = 0; c < 8U; ++c) check(c, "Key on before the failure: byte-identical output");
        require(log_count("DCS transport worker engaged") == 1U, "Engaged");
        const auto failing = ngx;
        proc<void(*)(unsigned)>(failing, "CheekyFakeFailNextEvaluations")(1U);
        // The failing frame completes: the read below waits for the D3D11 Wait on the private fence.
        const auto failed = frame(4U);
        require(log_count("DCS transport worker stopped for this session") == 1U, "The failure stops the worker, logged once");
        dcs_clear(device, context, output, sentinel);
        require(failed != dcs_worker_read_all(device, context, output), "The failing frame still wrote DCS's output");
        // Later frames on the render thread, as with the key off.
        for (unsigned round = 0; round < 2U; ++round)
            for (unsigned c = 0; c < 8U; ++c) check(c, "After the failure: byte-identical output on the render thread");
        require(log_count("DCS transport worker not used: stopped after a failure on the worker") == 1U,
            "The next frames are logged back on the render thread");
        require(nr_active(), "DLSS 5 goes on after one failure");
        require(log_count("DCS transport worker stopped for this session") == 1U, "Stopped once");
    } else if (scenario == 4 || scenario == 5 || scenario == 7) {
        // The private D3D12 device is removed inside the SR evaluation (the fixture calls ID3D12Device5::RemoveDevice).
        // On the worker (4) the queue is gone: the "done" value must still reach DCS's D3D11 Wait (from the CPU, or
        // by the removal itself), so every DCS frame completes; the worker stops. 5 is the same with the key off.
        if (scenario != 5) set("set", "DcsTransportWorker=true");
        for (unsigned c = 0; c < 8U; ++c) check(c, "Before the removal: byte-identical output");
        if (scenario != 5) require(log_count("DCS transport worker engaged") == 1U, "Engaged");
        // 7: removed inside DLSS 5, so the SR evaluation, Close and the queue's Signal meet a removed device.
        proc<void(*)(bool)>(scenario == 7 ? nr_module : ngx, "CheekyFakeRemoveDeviceOnNextEvaluation")(true);
        unsigned failed{};
        for (unsigned i = 0; i < 30U; ++i) {
            dcs_clear(device, context, textures[0].Get(), palette[i % 8U]);
            publish_proven();
            failed += ngx_succeeded(evaluate(context, focus, &parameters, nullptr)) ? 0U : 1U;
            context->Flush();
            dcs_worker_read_all(device, context, output); // fails after 10 s if the frame never completes
        }
        if (scenario != 5)
            require(log_count("DCS transport worker stopped for this session") == 1U, "The removal stops the worker, logged once");
        else
            require(log_count("DCS transport worker engaged") == 0U, "Key off: never engaged");
        std::printf("A1 device removed (%s): 30 frames completed after the removal, %u returned a failure to DCS\n",
            scenario == 4 ? "worker, in SR" : scenario == 7 ? "worker, in DLSS 5" : "key off", failed);
    } else if (scenario == 6) {
        // No worker thread (DCSVR_TRANSPORT_WORKER_INLINE=1): the job runs inline on the render thread, unchanged.
        set("set", "DcsTransportWorker=true");
        for (unsigned round = 0; round < 3U; ++round)
            for (unsigned c = 0; c < 8U; ++c) check(c, "Inline, DLSS 5 on: byte-identical output");
        set("set_session", "NrEnabled=0"); nr_on = false;
        for (unsigned c = 0; c < 8U; ++c) check(c, "Inline, DLSS 5 off: byte-identical output");
        set("set_session", "NrEnabled=1"); nr_on = true;
        for (unsigned i = 0; i < 50 && !nr_active(); ++i) frame(0U);
        const auto tail = GetTickCount64();
        unsigned c = 0;
        while (GetTickCount64() - tail < 1200U) check(c++ % 8U, "Inline tail: byte-identical output");
        require(log_count("its thread could not be made") == 1U && log_count("DCS transport worker engaged") == 0U,
            "No thread: logged once, never engaged");
        require(logged_worker_frames() == 0U && log_count("focus evaluations off the render thread in") >= 1U &&
            log_count("(inline 0,") == 0U, "The per-second line counts the frames run inline, none off the render thread");
        require(log_count("DCS transport worker stopped for this session") == 0U, "No failure inline");
    } else if (scenario == 15) {
        // Warm-start gate (start-up stall 2026-12-11; DCSVR_TRANSPORT_WORKER_WARM_FRAMES=12, no time bound, no gap): a
        // view's frames go to the worker only after twelve inline frames, and again after each break.
        const auto warm_logs = [&] { return log_count("inline frames in"); };
        const auto cold_logs = [&] { return log_count("back on the render thread: "); };
        set("set", "DcsTransportWorker=true");
        // The key switched on: the view's first twelve frames run inline, the thirteenth goes to the worker.
        for (unsigned c = 0; c < 12U; ++c) check(c % 8U, "Warming up: byte-identical output");
        require(warm_logs() == 0U, "Twelve frames: still on the render thread");
        check(4U, "The first frame on the worker: byte-identical output");
        require(log_count("warm after 12 inline frames") == 1U, "Warm after twelve inline frames, logged once");
        require(log_count("warm-start gate 12 frames, 0 ms, gap 600000 ms") == 1U, "The gate's numbers are logged once");
        for (unsigned c = 0; c < 8U; ++c) check(c, "Warm: byte-identical output");
        // DLSS 5 stopped: back on the render thread for twelve frames.
        set("set_session", "NrEnabled=0"); nr_on = false;
        for (unsigned c = 0; c < 11U; ++c) check(c % 8U, "DLSS 5 off, warming up again: byte-identical output");
        require(cold_logs() == 1U && log_count("back on the render thread: DLSS 5 stopped") == 1U && warm_logs() == 1U,
            "DLSS 5 stopped: the view is back on the render thread and not warm after eleven frames");
        check(2U, "DLSS 5 off, twelfth inline frame: byte-identical output");
        check(3U, "DLSS 5 off, on the worker again: byte-identical output");
        require(warm_logs() == 2U, "Warm again after twelve inline frames");
        // DLSS 5 started again: the same (its feature, if made again, on the render thread).
        set("set_session", "NrEnabled=1"); nr_on = true;
        for (unsigned i = 0; i < 50 && !nr_active(); ++i) frame(0U);
        for (unsigned c = 0; c < 16U; ++c) check(c % 8U, "DLSS 5 on again: byte-identical output");
        require(cold_logs() == 2U && warm_logs() == 3U, "DLSS 5 started: one break, warm again after it");
        // Mission switch: the new view warms up from its first frame (new slots, SR and DLSS 5 features inline).
        require(ngx_succeeded(release(focus)), "Release the focus view (mission end)");
        focus = nullptr;
        new_feature();
        for (unsigned i = 0; i < 100 && !(nr_active() && on_transport()); ++i) frame(0U);
        for (unsigned c = 0; c < 24U; ++c) check(c % 8U, "New view: byte-identical output");
        require(warm_logs() == 4U, "The new view warm once, after its own warm-up");
        const auto tail = GetTickCount64();
        unsigned c = 0;
        while (GetTickCount64() - tail < 1200U) check(c++ % 8U, "Tail: byte-identical output");
        require(logged_worker_frames() > 0U, "Warm frames ran off the render thread");
        require(log_count(", warm-up inline ") >= 1U, "The per-second line counts the warm-up frames");
        require(log_count("DCS transport worker stopped for this session") == 0U, "No failure");
    } else if (scenario == 3) {
        const auto timed = [&](bool key_on, unsigned frames, std::vector<double>& out) {
            set("set", key_on ? "DcsTransportWorker=true" : "DcsTransportWorker=false");
            for (unsigned i = 0; i < 20U; ++i) frame(i % 8U);
            LARGE_INTEGER frequency{}; QueryPerformanceFrequency(&frequency);
            for (unsigned i = 0; i < frames; ++i) {
                dcs_clear(device, context, textures[0].Get(), palette[i % 8U]);
                publish_proven();
                LARGE_INTEGER a{}, b{};
                QueryPerformanceCounter(&a);
                require(ngx_succeeded(evaluate(context, focus, &parameters, nullptr)), "Timed frame");
                QueryPerformanceCounter(&b);
                out.push_back(double(b.QuadPart - a.QuadPart) * 1e6 / double(frequency.QuadPart));
                // Wait for the frame on the GPU, as a game frame would before the next one.
                ComPtr<ID3D11Query> done;
                const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT, 0};
                require(SUCCEEDED(device->CreateQuery(&query, &done)), "Frame query");
                context->End(done.Get());
                context->Flush();
                BOOL finished{};
                while (context->GetData(done.Get(), &finished, sizeof(finished), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) Sleep(0);
            }
        };
        std::vector<double> off, on;
        for (unsigned block = 0; block < 4U; ++block) {
            if (block % 2U == 0U) { timed(false, 150U, off); timed(true, 150U, on); }
            else { timed(true, 150U, on); timed(false, 150U, off); }
        }
        const auto stats = [](std::vector<double> v) {
            std::sort(v.begin(), v.end());
            return std::array<double, 3>{v[v.size() / 2U], v[v.size() * 9U / 10U], v[v.size() * 99U / 100U]};
        };
        const auto a = stats(off), b = stats(on);
        std::printf("A1 timing (%s): render thread in DCS's evaluate, us: key off median %.1f p90 %.1f p99 %.1f | "
            "key on median %.1f p90 %.1f p99 %.1f (%zu frames each)\n",
            GetEnvironmentVariableW(L"DCSC_TEST_HARDWARE", nullptr, 0) ? "GPU" : "WARP",
            a[0], a[1], a[2], b[0], b[1], b[2], off.size());
        require(log_count("DCS transport worker stopped for this session") == 0U, "No failure while timing");
    }
    proc<void(*)(bool)>(ngx, "CheekyFakeCopySrColor")(false);
    proc<void(*)(bool)>(nr_module, "CheekyFakeCopyNrColor")(false);
    if (focus) require(ngx_succeeded(release(focus)), "Release the focus view");
}
