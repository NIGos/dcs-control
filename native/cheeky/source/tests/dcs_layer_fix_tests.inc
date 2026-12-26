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
    DcsPublishLayer publish{};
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
        publish = proc<DcsPublishLayer>(layer, "CheekyFakeDcsLayer");
    }
    // The game's output proven as the left focus view, as the adapted OpenXR layer does every frame.
    void publish_proven() { dcs_publish_focus(publish, textures[3].Get()); }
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
// CT-1: Foveated SR on the D3D11 path gives a finished mission's private focus DLSS back, at the next create (idle) or at
// the first frame of the view after it (superseded). DCS releases no feature itself.
void dcs_layer_idle_private(DcsLayerFixture& f) {
    f.set("set", "Enabled=true\nNrEnabled=false\nPeripheralDlaa=false\nD3D11D3D12Transport=false\n"
        "AutoStereoAlignment=false\nCenterMode=0\nWidth=0.5\nHeight=0.5\nCenterSupersampling=1");
    f.parameters.Set("Reset", 0);
    static int reset;
    proc<void(*)(void(*)(const cheeky::foveated_dlss::NgxParameters*))>(f.ngx, "CheekyFakeObserve")(
        [](const cheeky::foveated_dlss::NgxParameters* seen) { seen->Get("Reset", &reset); });
    const auto creates = proc<unsigned(*)()>(f.ngx, "CheekyFakeCreates");
    const auto releases = proc<unsigned(*)()>(f.ngx, "CheekyFakeReleases");
    const auto run = [&](cheeky::foveated_dlss::NgxHandle* handle) { for (unsigned i = 0; i < 4U; ++i) f.frame(handle); };
    const auto first = f.new_feature();
    auto made = creates();
    run(first);
    require(creates() == made + 1U && releases() == 0U && reset == 0, "The first mission's view makes its private focus DLSS");
    Sleep(5200U);
    const auto second = f.new_feature();
    require(f.log_count("FEATURE_IDLE released private resources") == 1U && releases() == 1U,
        "The next load's create gives the idle private focus DLSS back");
    made = creates();
    run(second);
    require(creates() == made + 1U && releases() == 1U, "The view in use keeps its own");
    const auto third = f.new_feature();
    Sleep(1200U);
    made = creates();
    run(third);
    require(creates() == made + 1U && releases() == 2U, "The first frame of a quick mission change gives the last mission's back");
    f.frame(first);
    require(creates() == made + 2U && reset == 1, "Used again, a view makes its private focus DLSS anew and restarts its history");
    f.frame(first);
    require(creates() == made + 2U && reset == 0, "And keeps it");
}
// #5: the private SR history restarts after a frame the transport rejected.
int dcs_layer_reset{-1};
unsigned dcs_layer_evaluations{};
void dcs_layer_held_reset(DcsLayerFixture& f, bool worker) {
    f.set("set", "Enabled=false\nNrEnabled=true\nNrFoveated=true\nPeripheralDlaa=false\nNrProcessingOrder=1\n"
        "D3D11D3D12Transport=true\nAutoStereoAlignment=false");
    f.set("set", worker ? "DcsTransportWorker=true" : "DcsTransportWorker=false");
    if (worker) f.set("set_session", "NrEnabled=0"); // the private SR alone
    f.parameters.Set("Reset", 0);
    const auto handle = f.new_feature();
    proc<void(*)(void(*)(const cheeky::foveated_dlss::NgxParameters*))>(f.ngx, "CheekyFakeObserve")(
        [](const cheeky::foveated_dlss::NgxParameters* seen) { ++dcs_layer_evaluations; seen->Get("Reset", &dcs_layer_reset); });
    if (worker) {
        // DCSVR_TRANSPORT_WORKER_TEST_QUEUE_FAIL_AT=8: the ninth job never evaluates.
        while (f.log_count("DCS transport worker", "queue wait or command list reset failed") == 0U && dcs_layer_evaluations < 40U)
            f.frame(handle);
        require(f.log_count("DCS transport worker", "queue wait or command list reset failed") == 1U && dcs_layer_evaluations == 8U,
            "The ninth frame's private work failed on the worker");
        f.frame(handle);
        require(dcs_layer_evaluations == 9U && dcs_layer_reset == 1, "The first SR evaluation after the lost frame resets its history");
        f.frame(handle);
        require(dcs_layer_reset == 0, "The next one keeps it");
        return;
    }
    for (unsigned i = 0; i < 6U; ++i) f.frame(handle);
    require(dcs_layer_evaluations == 6U && dcs_layer_reset == 0, "Steady frames keep the SR history");
    ComPtr<ID3D11Texture2D> cut_depth; // smaller than the render size: the transport rejects the frame
    D3D11_TEXTURE2D_DESC desc{};
    f.textures[1]->GetDesc(&desc);
    desc.Width = desc.Height = 32U;
    require(SUCCEEDED(f.device->CreateTexture2D(&desc, nullptr, &cut_depth)), "Small depth");
    for (unsigned held : {1U, 3U}) {
        const auto evaluated = dcs_layer_evaluations;
        f.parameters.Set("Depth", static_cast<ID3D11Resource*>(cut_depth.Get()));
        for (unsigned i = 0; i < held; ++i) f.frame(handle);
        require(dcs_layer_evaluations == evaluated, "A held frame never evaluates the private SR");
        f.parameters.Set("Depth", static_cast<ID3D11Resource*>(f.textures[1].Get()));
        f.frame(handle);
        require(dcs_layer_evaluations == evaluated + 1U && dcs_layer_reset == 1, "The first SR evaluation after held frames resets its history");
        f.frame(handle);
        require(dcs_layer_reset == 0, "The next one keeps it");
    }
}
// #6: a private feature whose create fails is not created again every frame, and comes back once it can be created.
void dcs_layer_create_retry(DcsLayerFixture& f, bool transport) {
    const auto attempts = proc<unsigned(*)()>(f.ngx, "CheekyFakeCreateAttempts");
    const auto fail = proc<void(*)(bool)>(f.ngx, "CheekyFakeFailCreates");
    // 100 frames while every create fails, then frames until one succeeds.
    const auto check = [&](cheeky::foveated_dlss::NgxHandle* handle, const char* name) {
        const auto attempts0 = attempts();
        const auto started = GetTickCount64();
        unsigned frames{};
        for (; frames < 100U && GetTickCount64() - started < 1500U; ++frames) f.frame(handle, false);
        const auto elapsed = GetTickCount64() - started;
        const auto tried = attempts() - attempts0;
        std::printf("%s: %u frames in %llu ms while the create fails: %u create calls\n", name, frames,
            static_cast<unsigned long long>(elapsed), tried);
        require(tried >= 1U && tried <= 1U + elapsed / 250U && tried <= 4U, "A failing create waits before it is tried again");
        fail(false);
        const auto until = GetTickCount64() + 1500U;
        const auto failing = attempts();
        while (attempts() == failing && GetTickCount64() < until) f.frame(handle, false);
        require(attempts() == failing + 1U, "The create is tried again within the hold and succeeds");
        for (unsigned i = 0; i < 5U; ++i) f.frame(handle);
        require(attempts() == failing + 1U, "A created feature is never created again");
    };
    if (transport) {
        f.set("set", "Enabled=false\nNrEnabled=true\nNrFoveated=true\nPeripheralDlaa=false\nNrProcessingOrder=1\n"
            "D3D11D3D12Transport=true\nAutoStereoAlignment=false\nDcsTransportWorker=false");
        const auto handle = f.new_feature();
        fail(true);
        check(handle, "private D3D12 SR");
        require(f.log_count("DCS deferred DX11 DLSS materialized") == 0U, "DCS's own feature is never created for it");
        require(f.log_count("D3D12 canonical create view=") <= 5U, "Only real creates are logged");
        return;
    }
    f.set("set", "Enabled=true\nNrEnabled=false\nPeripheralDlaa=false\nD3D11D3D12Transport=false\n"
        "AutoStereoAlignment=false\nCenterMode=0\nWidth=0.5\nHeight=0.5\nCenterSupersampling=1");
    const auto handle = f.new_feature();
    fail(true);
    check(handle, "private D3D11 SR");
    require(f.log_count("Foveated SR: private D3D11 feature not created", "result=0xBAD00009") == 1U, "The refused create is logged once");
    // Another crop is another feature: tried at once.
    fail(true);
    const auto size = attempts();
    f.set("set", "Width=0.6");
    f.frame(handle);
    require(attempts() == size + 1U, "A changed feature is created at once");
    f.set("set", "Width=0.7");
    f.frame(handle);
    require(attempts() == size + 2U, "Another changed feature does not wait for the last one");
    fail(false);
    f.set("set", "Width=0.5");
    f.frame(handle);
    f.set("set", "PeripheralDlaa=true");
    fail(true);
    check(handle, "periphery D3D11");
    require(f.log_count("Periphery DLAA: private D3D11 feature not created", "result=0xBAD00009") == 1U, "The refused periphery create is logged once");
}
// layers #3: a DLSS 5 that did not start is logged once, then rarely, and always with its real error.
void dcs_layer_nr_failed(DcsLayerFixture& f, bool initialization) {
    wchar_t path[MAX_PATH]{};
    require(GetModuleFileNameW(f.ngx, path, MAX_PATH) != 0U, "Fixture folder");
    const auto nr = LoadLibraryW((std::filesystem::path(path).parent_path() / "nvngx_dlssnr.dll").c_str());
    require(nr != nullptr, "DLSS-NR runtime fixture loaded");
    proc<void(*)(bool)>(nr, initialization ? "CheekyFakeFailInitialization" : "CheekyFakeFailCreates")(true);
    f.set("set", "Enabled=false\nNrEnabled=true\nNrFoveated=true\nPeripheralDlaa=false\nNrProcessingOrder=1\n"
        "D3D11D3D12Transport=true\nAutoStereoAlignment=false\nDcsTransportWorker=false");
    const auto handle = f.new_feature();
    for (unsigned i = 0; i < 1000U; ++i) f.frame(handle, i % 50U == 0U);
    const auto rejected = f.log_count("DLSS-NR rejected ");
    const char* const code = initialization ? "result=0xBAD00002" : "result=0xBAD00009";
    const char* const state = initialization ? "state=DLSS-NR runtime initialization failed" : "state=DLSS-NR feature 18 creation failed";
    std::printf("1000 frames with a DLSS 5 that did not start: %u rejected lines, %u with the real error\n", rejected,
        f.log_count("DLSS-NR rejected ", code));
    require(rejected >= 1U && rejected <= 20U, "The rejected line becomes rare");
    require(f.log_count("DLSS-NR rejected ", code) == rejected && f.log_count("DLSS-NR rejected ", state) == rejected,
        "Every rejected line names the real error");
    require(f.log_count(initialization ? "DLSS-NR Init_Ext failed result=0xBAD00002" : "DLSS-NR feature 18 creation failed view=") == 1U,
        "The failure itself is logged once");
}

// CT-4: on the transport the composite reads the private DLSS's shared output; a D3D11 texture of the focus' size is made
// only for the D3D11 path, which still gets its own.
using DcsCreateTexture2D = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const D3D11_TEXTURE2D_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Texture2D**);
DcsCreateTexture2D dcs_create_texture{};
std::atomic<unsigned> dcs_focus_textures{};
HRESULT STDMETHODCALLTYPE dcs_count_texture(ID3D11Device* device, const D3D11_TEXTURE2D_DESC* desc, const D3D11_SUBRESOURCE_DATA* data, ID3D11Texture2D** made) {
    if (desc && desc->Width == 128U && desc->Height == 128U && desc->MiscFlags == 0U && made) ++dcs_focus_textures;
    return dcs_create_texture(device, desc, data, made);
}
void dcs_layer_composite_only(DcsLayerFixture& f) {
    f.set("set", "Enabled=true\nNrEnabled=false\nPeripheralDlaa=false\nD3D11D3D12Transport=true\n"
        "AutoStereoAlignment=false\nCenterMode=0\nWidth=0.5\nHeight=0.5\nCenterSupersampling=1\nDcsTransportWorker=false");
    const auto handle = f.new_feature();
    auto* const slot = *reinterpret_cast<DcsCreateTexture2D**>(f.device) + 5; // ID3D11Device::CreateTexture2D
    DWORD protection{};
    require(VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &protection) != 0, "Writable device table");
    dcs_create_texture = std::exchange(*slot, &dcs_count_texture);
    const auto creates = proc<unsigned(*)()>(f.ngx, "CheekyFakeCreates");
    for (unsigned i = 0; i < 4U; ++i) f.frame(handle);
    const auto transport = dcs_focus_textures.exchange(0U);
    require(creates() == 1U, "The transport's private focus DLSS runs");
    f.set("set", "D3D11D3D12Transport=false");
    for (unsigned i = 0; i < 4U; ++i) f.frame(handle);
    const auto direct = dcs_focus_textures.load();
    *slot = dcs_create_texture;
    VirtualProtect(slot, sizeof(*slot), protection, &protection);
    std::printf("D3D11 textures of the focus' size: transport %u, D3D11 path %u\n", transport, direct);
    require(transport == 0U, "The composite makes no texture it never reads");
    require(creates() == 2U && direct == 1U, "The D3D11 path of the same size makes its own, once");
}

void verify_dcs_layer_fix(CheekyRuntimeCommandFn command, std::uint64_t attachment, ID3D11Device* device,
    ID3D11DeviceContext* context, HMODULE ngx, const std::filesystem::path& log_path, const std::filesystem::path& bin) {
    DcsLayerFixture fixture{command, attachment, device, context, ngx, log_path};
    fixture.start(bin);
    const std::string name = dcs_layer_fix_scenario;
    if (name == "idle-motion") return dcs_layer_idle_motion(fixture);
    if (name == "idle-private") return dcs_layer_idle_private(fixture);
    if (name == "composite-only") return dcs_layer_composite_only(fixture);
    if (name == "held-reset" || name == "held-reset-worker") return dcs_layer_held_reset(fixture, name == "held-reset-worker");
    if (name == "create-retry" || name == "create-retry-transport") return dcs_layer_create_retry(fixture, name == "create-retry-transport");
    if (name == "nr-init-failed" || name == "nr-create-failed") return dcs_layer_nr_failed(fixture, name == "nr-init-failed");
    throw std::runtime_error("Unknown layer fix fixture");
}
