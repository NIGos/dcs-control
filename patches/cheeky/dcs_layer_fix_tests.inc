// DCS Control: the findings of the 2026-12-22 review of this layer, end to end on the deferred DCS focus view (WARP and
// the fixture NGX). One scenario a process (--transport-dcs-layer-<name>).
const char* dcs_layer_fix_scenario{};

struct DcsLayerFixture {
    using Create = cheeky::foveated_dlss::NgxResult (*)(ID3D11DeviceContext*, unsigned,
        cheeky::foveated_dlss::NgxParameters*, cheeky::foveated_dlss::NgxHandle**);
    using Evaluate = cheeky::foveated_dlss::NgxResult (*)(ID3D11DeviceContext*, const cheeky::foveated_dlss::NgxHandle*,
        const cheeky::foveated_dlss::NgxParameters*, cheeky::foveated_dlss::NgxProgressCallback);
    CheekyRuntimeCommandFn command;
    std::uint64_t attachment;
    ID3D11Device* device;
    ID3D11DeviceContext* context;
    HMODULE ngx;
    std::filesystem::path log_path;
    HMODULE core{};
    Create create{};
    Evaluate evaluate{};
    MockNgxParameters parameters{};
    std::array<ComPtr<ID3D11Texture2D>, 4> textures{};
    void (*publish)(const CheekyGazeSnapshotV1*, const cheeky::foveated_dlss::DcsQuadLayoutV1*){};
    unsigned sequence{40U};

    unsigned log_count(const char* text, const char* also = "") const {
        dcs_flush_trace_log();
        std::ifstream log(log_path);
        unsigned count{};
        for (std::string line; std::getline(log, line);)
            count += line.find(text) != std::string::npos && line.find(also) != std::string::npos ? 1U : 0U;
        return count;
    }
    void set(const char* verb, const char* body) {
        const auto text = "1\n" + std::to_string(++sequence) + "\n" + verb + "\n" + body;
        require(command(attachment, text.c_str()), body);
    }
    void start(const std::filesystem::path& bin) {
        using namespace cheeky::foveated_dlss;
        using Init = NgxResult (*)(unsigned long long, const wchar_t*, ID3D11Device*, const void*, unsigned);
        core = GetModuleHandleW(L"_nvngx.dll");
        require(core != nullptr, "Fixture NGX core loaded");
        for (unsigned i = 0; i < 400 && log_count("Direct detour installed export=NVSDK_NGX_D3D11_EvaluateFeature_C") < 2U; ++i) Sleep(25);
        require(log_count("Direct detour installed export=NVSDK_NGX_D3D11_EvaluateFeature_C") >= 2U, "Core DX11 evaluate detours");
        require(ngx_succeeded(proc<Init>(ngx, "NVSDK_NGX_D3D11_Init")(42, L".", device, nullptr, 1)), "Record DX11 initialization");
        create = proc<Create>(core, "NVSDK_NGX_D3D11_CreateFeature");
        evaluate = proc<Evaluate>(core, "NVSDK_NGX_D3D11_EvaluateFeature");
        parameters.Set("Width", 128U); parameters.Set("Height", 128U);
        parameters.Set("OutWidth", 256U); parameters.Set("OutHeight", 256U);
        parameters.Set("DLSS.Feature.Create.Flags", 0); parameters.Set("PerfQualityValue", 2); // motion at output size
        parameters.Set("MV.Scale.X", 1.F); parameters.Set("MV.Scale.Y", 1.F);
        const char* names[]{"Color", "Depth", "MotionVectors", "Output"};
        for (unsigned i = 0; i < textures.size(); ++i) {
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = desc.Height = i >= 2 ? 256U : 128U;
            desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
            desc.Format = i == 1 ? DXGI_FORMAT_R32_FLOAT : i == 2 ? DXGI_FORMAT_R16G16_FLOAT : DXGI_FORMAT_R16G16B16A16_FLOAT;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            require(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &textures[i])), "Game texture");
            parameters.Set(names[i], static_cast<ID3D11Resource*>(textures[i].Get()));
        }
        const auto layer = LoadLibraryW((bin / "test-fixtures/dcs-layer/CheekyOpenXRLayer.dll").c_str());
        require(layer != nullptr, "Load the Quad Views layer fixture");
        publish = proc<void(*)(const CheekyGazeSnapshotV1*, const DcsQuadLayoutV1*)>(layer, "CheekyFakeDcsLayer");
    }
    // The game's output proven as the left focus view, as the adapted OpenXR layer does every frame.
    void publish_proven() {
        using namespace cheeky::foveated_dlss;
        IUnknown* identity{};
        require(SUCCEEDED(textures[3]->QueryInterface(IID_PPV_ARGS(&identity))), "Output identity");
        const auto output_identity = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(identity));
        identity->Release();
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        DcsQuadLayoutV1 layout{};
        layout.structure_size = sizeof(layout); layout.valid = 1U; layout.session_generation = 1U; layout.sequence = 1U;
        layout.width = {128U, 128U, 256U, 256U}; layout.height = {128U, 128U, 256U, 256U};
        layout.swapchain = {1U, 2U, 3U, 4U};
        layout.publication_qpc = static_cast<std::uint64_t>(now.QuadPart);
        CheekyGazeSnapshotV1 sample{};
        sample.abi_version = CHEEKY_GAZE_ABI_VERSION; sample.structure_size = sizeof(sample);
        sample.status_flags = dcs_quad_focus_required_flags;
        sample.view_count = 2U;
        sample.session_generation = 1U; sample.predicted_display_time = 1;
        sample.publication_qpc = layout.publication_qpc;
        for (unsigned eye = 0; eye < 2U; ++eye) {
            auto& view = sample.views[eye];
            view.structure_size = sizeof(view); view.view_index = eye; view.flags = CHEEKY_GAZE_VIEW_RESOURCE_VALID;
            view.image_rect_width = view.image_rect_height = 256U;
            view.resource_identity = eye == 0U ? output_identity : 0x1234U;
            view.swapchain_identity = layout.swapchain[2U + eye];
        }
        publish(&sample, &layout);
    }
    cheeky::foveated_dlss::NgxHandle* new_feature() {
        cheeky::foveated_dlss::NgxHandle* handle{};
        publish_proven();
        require(cheeky::foveated_dlss::ngx_succeeded(create(context, 1, &parameters, &handle)) && handle, "Focus view create");
        return handle;
    }
    // One frame, complete on the GPU when it returns.
    void frame(cheeky::foveated_dlss::NgxHandle* handle, bool wait = true) {
        publish_proven();
        require(cheeky::foveated_dlss::ngx_succeeded(evaluate(context, handle, &parameters, nullptr)), "Focus view frame");
        context->Flush();
        if (wait) static_cast<void>(dcs_worker_read_all(device, context, textures[3].Get()));
    }
};

// #2: the D3D11 crop-motion cache gives the game's motion texture back with the idle view.
void dcs_layer_idle_motion(DcsLayerFixture& f) {
    f.set("set", "Enabled=true\nNrEnabled=false\nPeripheralDlaa=false\nD3D11D3D12Transport=false\n"
        "AutoStereoAlignment=false\nCenterMode=0\nWidth=0.5\nHeight=0.5\nCenterSupersampling=1.5");
    const auto references = [&] { f.textures[2]->AddRef(); return f.textures[2]->Release(); };
    const auto handle = f.new_feature();
    const auto before = references();
    for (unsigned i = 0; i < 4U; ++i) f.frame(handle);
    const auto used = references();
    require(used > before, "Foveated SR runs its crop-motion pass on the game's motion texture");
    Sleep(5200U);
    static_cast<void>(f.new_feature());
    require(f.log_count("FEATURE_IDLE released private resources") == 1U, "The create gives back the idle view");
    std::printf("motion texture references: before %lu, in use %lu, after the idle release %lu\n", before, used, references());
    require(references() == before, "Nothing keeps the finished mission's motion texture");
}

void verify_dcs_layer_fix(CheekyRuntimeCommandFn command, std::uint64_t attachment, ID3D11Device* device,
    ID3D11DeviceContext* context, HMODULE ngx, const std::filesystem::path& log_path, const std::filesystem::path& bin) {
    DcsLayerFixture fixture{command, attachment, device, context, ngx, log_path};
    fixture.start(bin);
    const std::string name = dcs_layer_fix_scenario;
    if (name == "idle-motion") return dcs_layer_idle_motion(fixture);
    throw std::runtime_error("Unknown layer fix fixture");
}
