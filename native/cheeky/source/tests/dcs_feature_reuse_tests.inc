// DCS Control (F): DcsReuseFeatures=1 (dcs_feature_reuse.hpp) on the deferred DCS focus view, with the pilot's
// transport (DLSS 5 before upscaling, in place, NrFoveated, no PeripheralDlaa). The fixture SR and DLSS-NR copy their
// input into their output, so DCS's output is a function of each frame's render (palette colours). A "load" is what
// DCS does: it never releases the finished mission's feature, it creates a new one; the create gives back the old
// view's private resources once it has been idle for 5 s (dcs_release_idle_views).
// Scenarios:
//   0 two loads, same key: the old view's SR and DLSS-NR features are parked (no NGX release), the new view takes
//     them (no NGX create), its first evaluation resets the history, its output is byte-identical to the first
//     load's; DCS's old handle evaluated again gets its own new features; at the end every private feature created
//     was released (nothing left in the pool);
//   1 a different key (DCS's creation-time preset hint, DLSS 5 intensity): the parked features are released before
//     the new ones are created;
//   2 DLSS 5 switched off before the next load: the parked DLSS-NR feature is released once the window after the
//     first new view is over (DCSVR_REUSE_UNCLAIMED_MS=1500), the SR feature is taken;
//   3 the key switched off after the park: the next view releases the parked features and creates its own;
//   4 scenario 0 with the A1 transport worker on (the release drains the worker before parking);
//   5 the key off: the old behaviour (released at the idle release, created again).
// 10 a restart (reuse off, worker off; 11 worker on): DCS creates the next set less than 5 s after the last frame, so the
//     create gives nothing back; the new view's first evaluation does, before it creates its own private features. A
//     view still evaluated after the new one was created is kept.
// DCS exit (2026-12-08 regression, every exit with Cheeky crashed in _nvngx under DCS's NGX shutdown):
//   6 reuse on, worker off; 7 reuse on, worker on; 8 reuse off, worker off; 9 reuse off, worker on. Two loads as above,
//     then what DCS does at exit, in its order: a last frame (no Flush, no wait), no ReleaseFeature (DCS never releases
//     its features), then DX11Renderer::shutdown's NVSDK_NGX_D3D11_Shutdown1(device), whose SDK library calls the
//     core's export with a second argument, a pointer to a 32-bit status the core writes and DCS checks is 0. The core
//     must get that very pointer; then the last frame completes and the host detaches the runtime (the unload drain
//     and transport release with features still alive, parked ones included when the key is on).
int dcs_reuse_scenario{-1};

void verify_dcs_feature_reuse(CheekyRuntimeCommandFn command, CheekyRuntimeSnapshotFn get,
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
    for (unsigned i = 0; i < 400 && log_count("Direct detour installed export=NVSDK_NGX_D3D11_EvaluateFeature_C") < 2U; ++i) Sleep(25);
    require(log_count("Direct detour installed export=NVSDK_NGX_D3D11_EvaluateFeature_C") >= 2U, "Core DX11 evaluate detours");
    require(ngx_succeeded(proc<Init>(ngx, "NVSDK_NGX_D3D11_Init")(42, L".", device, nullptr, 1)), "Record DX11 initialization");
    unsigned sequence = 40U;
    const auto set = [&](const char* verb, const char* body) {
        const auto text = "1\n" + std::to_string(++sequence) + "\n" + verb + "\n" + body;
        require(command(attachment, text.c_str()), body);
    };
    const bool dcs_exit = scenario >= 6 && scenario <= 9;
    const bool key = scenario != 5 && scenario < 8;
    const bool worker = scenario == 4 || scenario == 7 || scenario == 9 || scenario == 11;
    set("set", "Enabled=false\nNrEnabled=true\nNrFoveated=true\nPeripheralDlaa=false\nNrProcessingOrder=1\n"
        "D3D11D3D12Transport=true\nAutoStereoAlignment=false");
    set("set", key ? "DcsReuseFeatures=true" : "DcsReuseFeatures=false");
    set("set", worker ? "DcsTransportWorker=true" : "DcsTransportWorker=false");
    const auto counter = [&](HMODULE module, const char* name) { return proc<unsigned(*)()>(module, name)(); };
    const auto create = proc<Create>(core, "NVSDK_NGX_D3D11_CreateFeature");
    const auto evaluate = proc<Evaluate>(core, "NVSDK_NGX_D3D11_EvaluateFeature");
    const auto release = proc<Release>(core, "NVSDK_NGX_D3D11_ReleaseFeature");
    proc<void(*)(bool)>(ngx, "CheekyFakeCopySrColor")(true);

    MockNgxParameters parameters;
    parameters.Set("Width", 128U); parameters.Set("Height", 128U);
    parameters.Set("OutWidth", 256U); parameters.Set("OutHeight", 256U);
    parameters.Set("DLSS.Feature.Create.Flags", 2); parameters.Set("PerfQualityValue", 2);
    parameters.Set("DLSS.Hint.Render.Preset.Quality", 3U);
    parameters.Set("MV.Scale.X", 1.F); parameters.Set("MV.Scale.Y", 1.F);
    const char* names[]{"Color", "Depth", "MotionVectors", "Output"};
    std::array<ComPtr<ID3D11Texture2D>, 4> textures;
    for (unsigned i = 0; i < textures.size(); ++i) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = i == 3 ? 256U : 128U;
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
    layout.width = {128U, 128U, 256U, 256U}; layout.height = {128U, 128U, 256U, 256U};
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
            view.image_rect_width = view.image_rect_height = 256U;
            view.resource_identity = eye == 0U ? output_identity : 0x1234U;
            view.swapchain_identity = layout.swapchain[2U + eye];
        }
        auto published = layout;
        published.publication_qpc = sample.publication_qpc;
        publish(&sample, &published);
    };
    constexpr float palette[8][4]{
        {0.25F, 0.5F, 0.75F, 1.0F}, {0.75F, 0.25F, 0.125F, 1.0F}, {0.0625F, 0.875F, 0.375F, 1.0F}, {1.0F, 1.0F, 0.5F, 1.0F},
        {0.5F, 0.0F, 1.0F, 1.0F}, {0.125F, 0.125F, 0.125F, 1.0F}, {0.875F, 0.625F, 0.0F, 1.0F}, {0.375F, 0.75F, 0.9375F, 1.0F}};
    constexpr float sentinel[4]{1.0F, 0.0F, 1.0F, 1.0F};
    const auto frame = [&](NgxHandle* handle, unsigned colour) {
        dcs_clear(device, context, textures[0].Get(), palette[colour]);
        dcs_clear(device, context, output, sentinel);
        publish_proven();
        require(ngx_succeeded(evaluate(context, handle, &parameters, nullptr)), "Focus view frame");
        context->Flush();
        return dcs_worker_read_all(device, context, output);
    };
    const auto new_feature = [&] {
        NgxHandle* handle{};
        publish_proven();
        require(ngx_succeeded(create(context, 1, &parameters, &handle)) && handle, "Focus view create");
        return handle;
    };
    const auto nr_active = [&] { return contains(snapshot(get), "\"nr\":\"Active\""); };
    const auto on_transport = [&] { return contains(snapshot(get), "\"execution_path\":\"DX12 Transport\""); };
    // The snapshot is the runtime's, not the handle's: a few frames first, then until it reads as wanted.
    const auto warm = [&](NgxHandle* handle, bool want_nr) {
        for (unsigned i = 0; i < 4U; ++i) frame(handle, 0U);
        for (unsigned i = 0; i < 100 && !((!want_nr || nr_active()) && on_transport()); ++i) frame(handle, 0U);
        require((!want_nr || nr_active()) && on_transport(), want_nr ? "DLSS 5 active on the private D3D12 transport"
            : "Private D3D12 transport active");
    };

    // Load 1.
    NgxHandle* first = new_feature();
    warm(first, true);
    const auto nr_module = GetModuleHandleW(L"nvngx_dlssnr.dll");
    require(nr_module != nullptr, "DLSS-NR runtime fixture loaded");
    proc<void(*)(bool)>(nr_module, "CheekyFakeCopyNrColor")(true);
    std::array<std::vector<std::uint8_t>, 8> reference;
    for (unsigned pass = 0; pass < 2U; ++pass)
        for (unsigned c = 0; c < 8U; ++c) {
            auto bytes = frame(first, c);
            if (pass == 0U) reference[c] = std::move(bytes);
            else require(bytes == reference[c], "Reference frames repeat exactly");
        }
    for (unsigned c = 1; c < 8U; ++c) require(reference[c] != reference[c - 1U], "Each frame's output follows its own render");
    const auto core_creates0 = counter(core, "CheekyFakeCreates");
    const auto sr_creates = [&] { return counter(ngx, "CheekyFakeCreates"); };
    const auto sr_releases = [&] { return counter(ngx, "CheekyFakeReleases"); };
    const auto nr_creates = [&] { return counter(nr_module, "CheekyFakeCreates"); };
    const auto nr_releases = [&] { return counter(nr_module, "CheekyFakeReleases"); };
    const auto sr_c0 = sr_creates(), sr_r0 = sr_releases(), nr_c0 = nr_creates(), nr_r0 = nr_releases();
    require(sr_c0 >= 1U && nr_c0 >= 1U, "Load 1 created a private SR and a DLSS-NR feature");
    const auto first_resets = log_count("calls=1 resets=1");
    const auto first_nr_resets = log_count("reset=yes reason=explicit calls=1 moves=0 resets=1");

    if (scenario >= 10) {
        const auto released = [&] { return log_count("FEATURE_IDLE released private resources"); };
        const auto idle0 = released();
        NgxHandle* unused = new_feature(); // DCS makes two sets per load and evaluates the second
        NgxHandle* second = new_feature();
        require(released() == idle0 && sr_releases() == sr_r0, "A restart's creates come too early for the idle release");
        // The views the eye calibration knows, from the snapshot.
        const auto known = [&] {
            const auto text = snapshot(get);
            const auto at = text.find("\"views\":");
            require(at != std::string::npos, "The snapshot names the eye calibration's views");
            return std::stoul(text.substr(at + 8U));
        };
        const auto known0 = known();
        Sleep(1200U);
        frame(second, 0U);
        require(released() == idle0 + 1U && sr_releases() == sr_r0 + 1U,
            "The new view's first evaluation gives back the finished mission's view");
        const auto forgotten = [&] { return log_count("FEATURE_IDLE eye calibration no longer waits for"); };
        require(forgotten() == 1U, "The finished mission's view leaves the eye calibration, the unused one stays");
        require(known() + 1U == known0, "The eye calibration knows one view less");
        warm(second, true);
        require(released() == idle0 + 1U && sr_creates() == sr_c0 + 1U && nr_creates() == nr_c0 + 1U &&
            nr_releases() == nr_r0 + 1U, "One private SR and one DLSS-NR feature stay alive");
        for (unsigned c = 0; c < 8U; ++c) require(frame(second, c) == reference[c], "Restart: same output");
        // DCS's old handle evaluated again (never happens in DCS) builds its own features again.
        warm(first, true);
        for (unsigned c = 0; c < 8U; ++c) require(frame(first, c) == reference[c], "Old handle: same output");
        require(known() == known0, "An old view that is drawn again is known again");
        // Both views still in use after a third one was created: nothing is given back.
        frame(second, 0U);
        NgxHandle* third = new_feature();
        require(released() == idle0 + 1U, "The third create finds no view idle for 5 s");
        frame(first, 0U);
        frame(second, 0U);
        Sleep(1200U);
        frame(third, 0U);
        require(released() == idle0 + 1U, "Views evaluated since the new one was created are kept");
        require(forgotten() == 1U, "Views in use stay in the eye calibration");
        require(counter(core, "CheekyFakeCreates") == core_creates0, "DCS's own feature never created");
        for (auto* handle : {unused, second, third, first}) require(ngx_succeeded(release(handle)), "Release");
        require(sr_creates() == sr_releases(), "Every private SR feature created was released");
        return;
    }

    // Changes before the next load.
    if (scenario == 1) {
        parameters.Set("DLSS.Hint.Render.Preset.Quality", 4U); // DCS creates the next feature with another preset hint
        set("set", "NrIntensity=0.75");                       // and DLSS 5 has another intensity
    }
    if (scenario == 2) set("set_session", "NrEnabled=0");

    // Load 2: DCS stops evaluating the first view, then creates a new one (its create runs the idle release).
    Sleep(5200U);
    const auto idle0 = log_count("FEATURE_IDLE released private resources");
    NgxHandle* second = new_feature();
    require(log_count("FEATURE_IDLE released private resources") == idle0 + 1U, "The create gives back the idle view");
    // The SR feature goes at the idle release itself; the DLSS-NR feature once its last recording has completed (its
    // command list reset by the next frame), at the latest at the next view's first DLSS-NR evaluation.
    if (key) {
        require(log_count("FEATURE_REUSE parked kind=SR") == 1U, "The old view's SR feature is parked");
        require(sr_releases() == sr_r0 && nr_releases() == nr_r0, "Parking releases no NGX feature");
    } else {
        require(log_count("FEATURE_REUSE") == 0U, "Key off: nothing parked");
        require(sr_releases() == sr_r0 + 1U, "Key off: the idle release releases the SR feature");
    }
    if (scenario == 3) set("set", "DcsReuseFeatures=false");
    const auto armed = GetTickCount64();
    warm(second, scenario != 2);
    if (key) require(log_count("FEATURE_REUSE parked kind=NR") == 1U, "The old view's DLSS-NR feature is parked");
    else require(log_count("FEATURE_REUSE") == 0U && nr_releases() == nr_r0 + 1U, "Key off: the DLSS-NR feature is released");

    if (dcs_exit) {
        if (key) require(sr_creates() == sr_c0 && nr_creates() == nr_c0 && log_count("FEATURE_REUSE adopted kind=SR") == 1U &&
            log_count("FEATURE_REUSE adopted kind=NR") == 1U, "Exit fixture, key on: the new view took both parked features");
        else require(sr_creates() == sr_c0 + 1U && nr_creates() == nr_c0 + 1U, "Exit fixture, key off: new features");
        for (unsigned c = 0; c < 8U; ++c) require(frame(second, c) == reference[c], "Exit fixture: same output");
    } else if (scenario == 0 || scenario == 4) {
        require(sr_creates() == sr_c0 && nr_creates() == nr_c0, "The new view creates no feature");
        require(log_count("FEATURE_REUSE adopted kind=SR") == 1U && log_count("FEATURE_REUSE adopted kind=NR") == 1U,
            "The new view takes both parked features");
        require(log_count("calls=1 resets=1") == first_resets + 1U, "The reused SR feature's first evaluation resets its history");
        require(log_count("reset=yes reason=explicit calls=1 moves=0 resets=1") == first_nr_resets + 1U,
            "The reused DLSS-NR feature's first evaluation resets its history");
        for (unsigned pass = 0; pass < 2U; ++pass)
            for (unsigned c = 0; c < 8U; ++c) require(frame(second, c) == reference[c], "Reused features: byte-identical output");
        // DCS's old handle evaluated again (never happens in DCS) gets its own features, never the ones it gave away.
        warm(first, true);
        require(sr_creates() == sr_c0 + 1U && nr_creates() == nr_c0 + 1U, "The old handle builds its own features again");
        for (unsigned c = 0; c < 8U; ++c) require(frame(first, c) == reference[c] && frame(second, c) == reference[c],
            "Both handles: byte-identical output");
    } else if (scenario == 1) {
        require(log_count("FEATURE_REUSE released kind=SR") == 1U && log_count("reason=mismatch") == 2U &&
            log_count("FEATURE_REUSE released kind=NR") == 1U, "Both parked features released: their keys no longer match");
        require(log_count("FEATURE_REUSE adopted") == 0U, "Nothing adopted");
        require(sr_creates() == sr_c0 + 1U && nr_creates() == nr_c0 + 1U && sr_releases() == sr_r0 + 1U &&
            nr_releases() == nr_r0 + 1U, "Released before the new features were created");
        for (unsigned c = 0; c < 8U; ++c) require(frame(second, c) == reference[c], "New features: same output");
    } else if (scenario == 2) {
        require(log_count("FEATURE_REUSE adopted kind=SR") == 1U && sr_creates() == sr_c0, "SR taken, DLSS 5 off");
        if (GetTickCount64() - armed < 1300U)
            require(log_count("FEATURE_REUSE released kind=NR") == 0U, "Not released before the window");
        while (log_count("FEATURE_REUSE released kind=NR") == 0U && GetTickCount64() - armed < 6000U) frame(second, 1U);
        require(log_count("FEATURE_REUSE released kind=NR") == 1U && log_count("reason=unclaimed") == 1U &&
            nr_releases() == nr_r0 + 1U, "The unclaimed DLSS-NR feature is released after the window");
        require(GetTickCount64() - armed >= 1500U, "Not before the window");
        set("set_session", "NrEnabled=1");
        warm(second, true);
        require(nr_creates() == nr_c0 + 1U, "DLSS 5 on again: a new DLSS-NR feature");
        for (unsigned c = 0; c < 8U; ++c) require(frame(second, c) == reference[c], "Same output");
    } else if (scenario == 3) {
        require(log_count("reason=key-off") == 2U && log_count("FEATURE_REUSE adopted") == 0U,
            "Key off: the next view releases both parked features");
        require(sr_creates() == sr_c0 + 1U && nr_creates() == nr_c0 + 1U, "Key off: new features");
    } else {
        require(sr_creates() == sr_c0 + 1U && nr_creates() == nr_c0 + 1U, "Key off: new features, as before");
        for (unsigned c = 0; c < 8U; ++c) require(frame(second, c) == reference[c], "Key off: same output");
    }
    require(counter(core, "CheekyFakeCreates") == core_creates0, "DCS's own feature never created");

    if (dcs_exit) {
        // DCS's last frame: evaluated, not flushed, not waited for (with the worker on it may still be evaluating).
        dcs_clear(device, context, textures[0].Get(), palette[6]);
        dcs_clear(device, context, output, sentinel);
        publish_proven();
        require(ngx_succeeded(evaluate(context, second, &parameters, nullptr)), "Last frame before the exit");
        // No ReleaseFeature: DX11Renderer::shutdown goes straight to the SDK's Shutdown1, which calls the core's
        // export with the device and &status (status set to 0 before, checked to be 0 after; any value here would do).
        std::uint32_t status = 0xFFFFFFFFU;
        proc<void(*)(std::uint32_t*)>(core, "CheekyFakeExpectShutdownStatus")(&status);
        const auto shutdowns0 = counter(core, "CheekyFakeShutdowns");
        // DCS passes two arguments; r8 and r9 carry markers here, so the test also sees that the hook hands every
        // register argument on as it got it (a future core reading a third or fourth one gets the caller's value).
        const auto shutdown1 = proc<NgxResult(*)(ID3D11Device*, std::uint32_t*, void*, void*)>(core, "NVSDK_NGX_D3D11_Shutdown1");
        const auto marker3 = reinterpret_cast<void*>(std::uintptr_t{0x3333CAFEU});
        const auto marker4 = reinterpret_cast<void*>(std::uintptr_t{0x4444CAFEU});
        require(ngx_succeeded(shutdown1(device, &status, marker3, marker4)), "DCS exit: NGX D3D11 Shutdown1 succeeds");
        const auto argument = proc<void*(*)(unsigned)>(core, "CheekyFakeShutdownArgument");
        require(argument(3U) == marker3 && argument(4U) == marker4,
            "The core's Shutdown1 got the caller's third and fourth register arguments unchanged");
        const auto received = proc<std::uint32_t*(*)()>(core, "CheekyFakeShutdownStatus")();
        std::printf("DCS exit (reuse %s, worker %s): the core's Shutdown1 got status pointer %p (DCS passed %p), status 0x%08X\n",
            key ? "on" : "off", worker ? "on" : "off", static_cast<void*>(received), static_cast<void*>(&status), status);
        require(counter(core, "CheekyFakeShutdowns") == shutdowns0 + 1U, "The core's Shutdown1 ran once");
        require(received == &status, "The core's Shutdown1 got DCS's status pointer (its second argument)");
        require(status == 0U, "The core wrote DCS's status");
        require(log_count("DCS deferred DX11 DLSS shutdown1: forgot") == 1U, "Cheeky forgot the core-owned features once");
        // Audit 2026-12-08 (M10): the other core hooks that do work before a non-tail call to the core, the D3D12
        // Shutdown1 and both ReleaseFeature hooks, hand rdx, r8 and r9 on as they got them (markers here; the
        // releases free a handle the fixture core made, which Cheeky does not know).
        const auto core_argument = proc<void*(*)(unsigned, unsigned)>(core, "CheekyFakeCoreArgument");
        const auto new_feature = proc<NgxHandle*(*)()>(core, "CheekyFakeNewFeature");
        const auto marker2 = reinterpret_cast<void*>(std::uintptr_t{0x2222CAFEU});
        const auto forwarded = [&](unsigned which) {
            return core_argument(which, 2U) == marker2 && core_argument(which, 3U) == marker3 &&
                core_argument(which, 4U) == marker4;
        };
        const auto shutdown12 = proc<NgxResult(*)(ID3D12Device*, void*, void*, void*)>(core, "NVSDK_NGX_D3D12_Shutdown1");
        proc<void(*)(bool)>(core, "CheekyFakeStrictStatus")(false); // markers, not a status: no status check here
        require(ngx_succeeded(shutdown12(nullptr, marker2, marker3, marker4)) && forwarded(0U),
            "The core's D3D12 Shutdown1 got the caller's second, third and fourth register arguments unchanged");
        const auto release11 = proc<NgxResult(*)(NgxHandle*, void*, void*, void*)>(core, "NVSDK_NGX_D3D11_ReleaseFeature");
        require(ngx_succeeded(release11(new_feature(), marker2, marker3, marker4)) && forwarded(1U),
            "The core's D3D11 ReleaseFeature got the caller's second, third and fourth register arguments unchanged");
        const auto release12 = proc<NgxResult(*)(NgxHandle*, void*, void*, void*)>(core, "NVSDK_NGX_D3D12_ReleaseFeature");
        require(ngx_succeeded(release12(new_feature(), marker2, marker3, marker4)) && forwarded(2U),
            "The core's D3D12 ReleaseFeature got the caller's second, third and fourth register arguments unchanged");
        // The last frame still completes (its D3D11 Wait on the private fence is satisfied).
        context->Flush();
        dcs_worker_read_all(device, context, output);
        return; // the host detaches the runtime next, as the process exit unloads it
    }

    // DCS releases both handles (as at exit): every private feature created is released, nothing stays parked.
    require(ngx_succeeded(release(second)) && ngx_succeeded(release(first)), "Release both handles");
    require(sr_creates() == sr_releases(), "Every private SR feature created was released");
    // A released view's DLSS-NR feature goes once its last recording completes (its command list reset by a later
    // frame), as before: at most the two last views' features are still waiting here.
    require(nr_creates() - nr_releases() <= 2U, "Every other DLSS-NR feature created was released");
    // Nothing stays parked: every park ended in an adoption or a release.
    require(log_count("FEATURE_REUSE parked ") == log_count("FEATURE_REUSE adopted ") + log_count("FEATURE_REUSE released "),
        "Every parked feature was adopted or released");
}
