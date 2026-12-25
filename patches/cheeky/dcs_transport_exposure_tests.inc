// DCS Control: the game's exposure on the D3D11 -> D3D12 transport (dcs_transport_exposure.inc), on the generic DX11
// host with the fixture SR snippet as the private D3D12 runtime. What the private SR evaluation receives is read from
// its parameter block (CheekyFakeObserve) and the exposure texture's content read back on the GPU.
//   1. auto exposure on, fresh device: no ExposureTexture, no DLSS.Pre.Exposure / DLSS.Exposure.Scale (as upstream);
//   2. auto exposure off: the game's texture (same size and format, same content, every frame) and its pre-exposure
//      and scale under the NGX names;
//   3. auto exposure off without a game texture: none passed, the pre-exposure still is;
//   4. auto exposure on again on the same device: no texture, the DLSS.* names back to NGX's default 1;
//   5. DLSS 5 (NrGameExposure, dcs_nr_exposure.hpp), before upscaling on the render thread and on the transport worker,
//      after it, and after it behind the game's own DLSS, with auto exposure on and off: the picture the model gets
//      (DLSSNR.Color, read on the GPU) has the game's exposure, the scene comes back in its own units, DLSS gets what
//      1-4 say; the exposure glides, snaps on the game's reset, holds without a texture, is one for two views; the key
//      off gives the picture of before.
// The game's own parameter block is never changed.
bool dcs_exposure_mode{};

struct DcsExposureSeen {
    unsigned evaluations{};
    Microsoft::WRL::ComPtr<ID3D12Resource> texture;
    bool texture_named{}, pre_named{}, scale_named{};
    float pre{}, scale{};
};
DcsExposureSeen dcs_exposure_seen;

void dcs_observe_exposure(const cheeky::foveated_dlss::NgxParameters* p) {
    using namespace cheeky::foveated_dlss;
    ID3D12Resource* color{};
    // The game's DX11 evaluation holds D3D11 resources: only the private D3D12 SR is recorded.
    if (p == nullptr || !ngx_succeeded(p->Get("Color", &color)) || color == nullptr) return;
    DcsExposureSeen seen{};
    seen.evaluations = dcs_exposure_seen.evaluations + 1U;
    ID3D12Resource* texture{};
    seen.texture_named = ngx_succeeded(p->Get("ExposureTexture", &texture));
    seen.texture = seen.texture_named ? texture : nullptr;
    seen.pre_named = ngx_succeeded(p->Get("DLSS.Pre.Exposure", &seen.pre));
    seen.scale_named = ngx_succeeded(p->Get("DLSS.Exposure.Scale", &seen.scale));
    dcs_exposure_seen = std::move(seen);
}

// What the DLSS 5 model was given (DLSSNR.Color of the fixture runtime's last evaluation).
struct DcsModelSeen {
    unsigned evaluations{};
    Microsoft::WRL::ComPtr<ID3D12Resource> color;
};
DcsModelSeen dcs_model_seen;
void dcs_observe_model(const cheeky::foveated_dlss::NgxParameters* p) {
    ID3D12Resource* color{};
    if (p == nullptr || !cheeky::foveated_dlss::ngx_succeeded(p->Get("DLSSNR.Color", &color)) || color == nullptr) return;
    ++dcs_model_seen.evaluations;
    dcs_model_seen.color = color;
}

// The first texel of a D3D12 R32_FLOAT texture, or the red of an R16G16B16A16_FLOAT one, read on its own device (the
// work that wrote it has completed and left it in `state`).
float dcs_read_d3d12_texel(ID3D12Resource* texture, const D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON) {
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    require(SUCCEEDED(texture->GetDevice(IID_PPV_ARGS(&device))), "Exposure texture device");
    const auto desc = texture->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT64 total{};
    device->GetCopyableFootprints(&desc, 0U, 1U, 0U, &footprint, nullptr, nullptr, &total);
    D3D12_HEAP_PROPERTIES heap{}; heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer_desc{};
    buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; buffer_desc.Width = total; buffer_desc.Height = 1U;
    buffer_desc.DepthOrArraySize = 1U; buffer_desc.MipLevels = 1U; buffer_desc.SampleDesc.Count = 1U;
    buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> list;
    Microsoft::WRL::ComPtr<ID3D12Fence> fence;
    const D3D12_COMMAND_QUEUE_DESC queue_desc{D3D12_COMMAND_LIST_TYPE_DIRECT};
    require(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer_desc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&buffer))) &&
        SUCCEEDED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue))) &&
        SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) &&
        SUCCEEDED(device->CreateCommandList(0U, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list))) &&
        SUCCEEDED(device->CreateFence(0U, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))), "Exposure readback objects");
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {texture, 0U, state, D3D12_RESOURCE_STATE_COPY_SOURCE};
    list->ResourceBarrier(1U, &barrier);
    D3D12_TEXTURE_COPY_LOCATION destination{}, source{};
    destination.pResource = buffer.Get(); destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destination.PlacedFootprint = footprint;
    source.pResource = texture; source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    list->CopyTextureRegion(&destination, 0U, 0U, 0U, &source, nullptr);
    std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
    list->ResourceBarrier(1U, &barrier);
    require(SUCCEEDED(list->Close()), "Exposure readback list");
    ID3D12CommandList* lists[]{list.Get()};
    queue->ExecuteCommandLists(1U, lists);
    require(SUCCEEDED(queue->Signal(fence.Get(), 1U)), "Exposure readback signal");
    for (unsigned i = 0; i < 2000U && fence->GetCompletedValue() < 1U; ++i) Sleep(1);
    require(fence->GetCompletedValue() >= 1U, "Exposure readback completes");
    void* mapped{};
    const D3D12_RANGE range{0U, sizeof(float)};
    require(SUCCEEDED(buffer->Map(0U, &range, &mapped)), "Map exposure readback");
    float value{};
    if (desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        std::uint16_t half{};
        std::memcpy(&half, mapped, sizeof(half));
        const int exponent = (half >> 10U) & 31;
        const float mantissa = static_cast<float>(half & 1023U) / 1024.0F;
        value = exponent == 0 ? std::ldexp(mantissa, -14) : std::ldexp(1.0F + mantissa, exponent - 15);
        if (half & 0x8000U) value = -value;
    } else {
        std::memcpy(&value, mapped, sizeof(value));
    }
    const D3D12_RANGE none{};
    buffer->Unmap(0U, &none);
    return value;
}

// A texture's bytes once the frame that wrote it has completed (dcs_transport_worker_tests.inc).
std::vector<std::uint8_t> dcs_worker_read_all(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* texture);

void verify_dcs_transport_exposure(CheekyRuntimeCommandFn command, std::uint64_t attachment, CheekyRuntimeSnapshotFn get,
    ID3D11Device* device, ID3D11DeviceContext* context, HMODULE ngx, const std::filesystem::path& log_path) {
    using namespace cheeky::foveated_dlss;
    using Init = NgxResult (*)(unsigned long long, const wchar_t*, ID3D11Device*, const void*, unsigned);
    using Create = NgxResult (*)(ID3D11DeviceContext*, unsigned, NgxParameters*, NgxHandle**);
    using Evaluate = NgxResult (*)(ID3D11DeviceContext*, const NgxHandle*, const NgxParameters*, NgxProgressCallback);
    using Release = NgxResult (*)(NgxHandle*);
    for (unsigned i = 0; i < 200 && !contains(snapshot(get), "\"direct_detour\":true"); ++i) Sleep(25);
    require(contains(snapshot(get), "\"direct_detour\":true"), "NGX detours installed for the exposure fixture");
    require(ngx_succeeded(proc<Init>(ngx, "NVSDK_NGX_D3D11_Init")(42, L".", device, nullptr, 1)),
        "Record DX11 initialization for the private transport");
    // As in verify_transport: the private SR runs on the snippet's lifecycle, never on the core's.
    const auto core_runtime = GetModuleHandleW(L"_nvngx.dll");
    proc<void(*)(bool)>(ngx, "CheekyFakeFailInitialization")(true);
    proc<void(*)(bool)>(core_runtime, "CheekyFakeFailEvaluations")(true);
    proc<void(*)(void(*)(const NgxParameters*))>(ngx, "CheekyFakeObserve")(&dcs_observe_exposure);

    MockNgxParameters parameters;
    parameters.Set("Width", 128U); parameters.Set("Height", 128U);
    parameters.Set("OutWidth", 256U); parameters.Set("OutHeight", 256U);
    parameters.Set("DLSS.Feature.Create.Flags", 0x42U); parameters.Set("PerfQualityValue", 2U);
    parameters.Set("MV.Scale.X", 1.F); parameters.Set("MV.Scale.Y", 1.F);
    parameters.Set("DLSS.Pre.Exposure", 0.5F); parameters.Set("DLSS.Exposure.Scale", 2.0F);
    const char* names[]{"Color", "Depth", "MotionVectors", "Output"};
    std::array<ComPtr<ID3D11Texture2D>, 4> textures;
    for (unsigned i = 0; i < textures.size(); ++i) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = i == 3 ? 256U : 128U;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = i == 1 ? DXGI_FORMAT_R32_FLOAT : i == 2 ? DXGI_FORMAT_R16G16_FLOAT : DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        require(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &textures[i])), "Exposure fixture game texture");
        parameters.Set(names[i], static_cast<ID3D11Resource*>(textures[i].Get()));
    }
    // DCS's exposure: a 1x1 R32_FLOAT (night Kola ~28.8).
    D3D11_TEXTURE2D_DESC exposure_desc{};
    exposure_desc.Width = exposure_desc.Height = 1U;
    exposure_desc.MipLevels = exposure_desc.ArraySize = exposure_desc.SampleDesc.Count = 1;
    exposure_desc.Format = DXGI_FORMAT_R32_FLOAT;
    exposure_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const float night = 28.8F;
    const D3D11_SUBRESOURCE_DATA initial{&night, sizeof(float), sizeof(float)};
    ComPtr<ID3D11Texture2D> exposure;
    require(SUCCEEDED(device->CreateTexture2D(&exposure_desc, &initial, &exposure)), "Game exposure texture");
    parameters.Set("ExposureTexture", static_cast<ID3D11Resource*>(exposure.Get()));

    NgxHandle* handle{};
    require(ngx_succeeded(proc<Create>(ngx, "NVSDK_NGX_D3D11_CreateFeature")(context, 1, &parameters, &handle)),
        "Create the DX11 game feature");
    const auto evaluate = proc<Evaluate>(ngx, "NVSDK_NGX_D3D11_EvaluateFeature");
    require(command(attachment, "1\n20\nset\nEnabled=true\nWidth=0.63\nPeripheralDlaa=false\nAutoStereoAlignment=false\n"
        "CenterMode=0\nD3D11D3D12Transport=true\nNrEnabled=false"), "Enable the DX11 transport");
    // One frame through the transport; the D3D11 work (input copies, the wait on the private queue) completes.
    const auto frame = [&](const char* what) {
        const auto before = parameters.values;
        const auto seen_before = dcs_exposure_seen.evaluations;
        bool active{};
        for (unsigned i = 0; i < 100 && !active; ++i) {
            require(ngx_succeeded(evaluate(context, handle, &parameters, nullptr)), what);
            require(parameters.values == before, "The transport leaves the game's parameters unchanged");
            active = dcs_exposure_seen.evaluations != seen_before &&
                contains(snapshot(get), "\"execution_path\":\"DX12 Transport\"");
            if (!active) Sleep(25);
        }
        require(active, what);
        ComPtr<ID3D11Query> done;
        const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT, 0};
        require(SUCCEEDED(device->CreateQuery(&query, &done)), "Frame completion query");
        context->End(done.Get());
        context->Flush();
        BOOL finished{};
        for (unsigned i = 0; i < 4000U && context->GetData(done.Get(), &finished, sizeof(finished), 0) != S_OK; ++i) Sleep(1);
        require(finished, "Frame completes on the GPU");
    };
    const auto log_count = [&](const char* text) {
        unsigned count{};
        for (unsigned attempt = 0; attempt < 80U && count == 0U; ++attempt) {
            if (attempt) Sleep(25);
            dcs_flush_trace_log(); // the runtime's ring first (audit 2026-12-08, item 4)
            std::ifstream log(log_path);
            for (std::string line; std::getline(log, line);) count += line.find(text) != std::string::npos ? 1U : 0U;
        }
        return count;
    };

    // 1. Auto exposure on (DCS Control's default), fresh device: what upstream passed.
    frame("Transport frame with auto exposure on");
    require(dcs_exposure_seen.texture == nullptr, "Auto exposure on: no exposure texture reaches DLSS");
    require(!dcs_exposure_seen.pre_named && !dcs_exposure_seen.scale_named,
        "Auto exposure on: DLSS.Pre.Exposure / DLSS.Exposure.Scale are never written (as upstream)");
    require(log_count("DCS transport exposure view=") >= 1U && log_count("ExposureTexture=ignored (auto exposure)") >= 1U,
        "Auto exposure on is logged");

    // 2. Auto exposure off: DCS's exposure and pre-exposure.
    parameters.Set("DLSS.Feature.Create.Flags", 0x02U);
    frame("Transport frame with auto exposure off");
    require(dcs_exposure_seen.texture != nullptr, "Auto exposure off: the game's exposure texture reaches DLSS");
    const auto passed = dcs_exposure_seen.texture->GetDesc();
    require(passed.Width == 1U && passed.Height == 1U && passed.Format == DXGI_FORMAT_R32_FLOAT,
        "The exposure texture keeps the game's size and format");
    require(dcs_exposure_seen.pre_named && dcs_exposure_seen.pre == 0.5F &&
        dcs_exposure_seen.scale_named && dcs_exposure_seen.scale == 2.0F,
        "Auto exposure off: the game's DLSS.Pre.Exposure and DLSS.Exposure.Scale reach DLSS");
    require(dcs_read_d3d12_texel(dcs_exposure_seen.texture.Get()) == night, "DLSS reads the game's exposure value");
    const float dusk = 18.5F;
    context->UpdateSubresource(exposure.Get(), 0U, nullptr, &dusk, sizeof(float), sizeof(float));
    frame("Transport frame with a new exposure");
    require(dcs_exposure_seen.texture != nullptr && dcs_read_d3d12_texel(dcs_exposure_seen.texture.Get()) == dusk,
        "The exposure is copied every frame");
    require(log_count("ExposureTexture=passed format=41 size=1x1 gamePreExposure=0.5 gameExposureScale=2") >= 1U,
        "Auto exposure off is logged with the texture and the pre-exposure");

    // 3. Auto exposure off, the game gives no exposure texture: none passed, the pre-exposure still is.
    parameters.values.erase("ExposureTexture");
    frame("Transport frame without a game exposure texture");
    require(dcs_exposure_seen.texture == nullptr && dcs_exposure_seen.pre_named && dcs_exposure_seen.pre == 0.5F,
        "No game exposure texture: none passed, pre-exposure kept");
    require(log_count("ExposureTexture=none from the game") >= 1U, "A missing game exposure texture is logged");

    // 4. Auto exposure on again (a mission loaded with the option on, same device): back to NGX's defaults.
    parameters.Set("ExposureTexture", static_cast<ID3D11Resource*>(exposure.Get()));
    parameters.Set("DLSS.Feature.Create.Flags", 0x42U);
    frame("Transport frame with auto exposure on again");
    require(dcs_exposure_seen.texture == nullptr, "Auto exposure on again: no exposure texture");
    require(dcs_exposure_seen.pre_named && dcs_exposure_seen.pre == 1.0F &&
        dcs_exposure_seen.scale_named && dcs_exposure_seen.scale == 1.0F,
        "Auto exposure on again: the DLSS.* exposure values are back to NGX's default 1");

    // 5. DLSS 5. The scene is a flat grey of 0.01 in DCS's units; the fixture model returns its input.
    unsigned sequence = 20U;
    const auto set = [&](const std::string& body) {
        require(command(attachment, ("1\n" + std::to_string(++sequence) + "\nset\n" + body).c_str()), body.c_str());
    };
    set("Enabled=false\nNrEnabled=true\nNrFoveated=false\nNrProcessingOrder=1\nDcsTransportWorker=false");
    const auto exposure_value = [&](float value) {
        context->UpdateSubresource(exposure.Get(), 0U, nullptr, &value, sizeof(float), sizeof(float)); };
    constexpr float grey = 0.01F;
    const float scene_colour[4]{grey, grey, grey, 1.0F};
    HMODULE model{};
    // One evaluation; returns what the model saw, as the display's linear value.
    const auto evaluate_model = [&](NgxHandle* feature, const char* what) {
        dcs_clear(device, context, textures[0].Get(), scene_colour);
        dcs_clear(device, context, textures[3].Get(), scene_colour);
        const auto seen_before = dcs_model_seen.evaluations;
        require(ngx_succeeded(evaluate(context, feature, &parameters, nullptr)), what);
        static_cast<void>(dcs_worker_read_all(device, context, textures[3].Get())); // the frame completes on the GPU
        if (dcs_model_seen.evaluations == seen_before) return -1.0F;
        const float encoded = dcs_read_d3d12_texel(dcs_model_seen.color.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        return encoded <= 0.04045F ? encoded / 12.92F : std::pow((encoded + 0.055F) / 1.055F, 2.4F);
    };
    const auto settled = [&](NgxHandle* feature, const char* what) {
        float value = -1.0F;
        for (unsigned i = 0; i < 200U && value < 0.0F; ++i) {
            if (!model && (model = GetModuleHandleW(L"nvngx_dlssnr.dll")) != nullptr) {
                proc<void(*)(void(*)(const NgxParameters*))>(model, "CheekyFakeObserve")(&dcs_observe_model);
                proc<void(*)(bool)>(model, "CheekyFakeCopyNrColor")(true);
            }
            value = evaluate_model(feature, what);
            if (value < 0.0F) Sleep(10);
        }
        require(value >= 0.0F, what);
        return value;
    };
    // The proxy is fp16 sRGB: a linear value comes back within 0.3 %.
    const auto near_value = [](float value, float expected) { return std::fabs(value / expected - 1.0F) <= 0.004F; };
    const auto cut = [&](NgxHandle* feature, const char* what) {
        parameters.Set("Reset", 1);
        const float value = settled(feature, what);
        parameters.Set("Reset", 0);
        return value;
    };
    parameters.Set("DLSS.Pre.Exposure", 1.0F); parameters.Set("DLSS.Exposure.Scale", 1.0F);
    struct Route { const char* name; const char* settings; bool worker; bool native; };
    for (const Route& route : {Route{"before upscaling", "Enabled=false\nNrProcessingOrder=1\nDcsTransportWorker=false", false, false},
            Route{"before upscaling, transport worker", "Enabled=false\nNrProcessingOrder=1\nDcsTransportWorker=true", true, false},
            Route{"after upscaling", "Enabled=true\nNrProcessingOrder=0\nDcsTransportWorker=false", false, false},
            Route{"after the game's own DLSS", "Enabled=false\nNrProcessingOrder=0\nDcsTransportWorker=false", false, true}}) {
        set(route.settings);
        for (const bool auto_exposure : {true, false}) {
            const auto what = std::string("DLSS 5 ") + route.name + (auto_exposure ? ", auto exposure on" : ", auto exposure off");
            parameters.Set("DLSS.Feature.Create.Flags", auto_exposure ? 0x43U : 0x03U); // HDR colour
            exposure_value(night);
            const auto sr_before = dcs_exposure_seen.evaluations;
            for (unsigned i = 0; i < 4U; ++i) static_cast<void>(settled(handle, what.c_str()));
            const float at_night = cut(handle, what.c_str());
            require(near_value(at_night, grey * night), (what + ": the model gets the night scene as the display shows it").c_str());
            // The model changed nothing, so the scene is back in DCS's units, wherever the evaluation ran.
            if (!route.native && dcs_exposure_seen.evaluations != sr_before) {
                require((dcs_exposure_seen.texture != nullptr) == !auto_exposure,
                    (what + ": DLSS gets the texture with auto exposure off only").c_str());
            }
            if (std::string(route.name).starts_with("after")) {
                const auto bytes = dcs_worker_read_all(device, context, textures[3].Get());
                std::uint16_t half{};
                std::memcpy(&half, bytes.data(), sizeof(half));
                require(std::abs(static_cast<int>(half) - static_cast<int>(0x211FU)) <= 1, (what + ": the scene comes back unchanged").c_str());
            }
            // A new exposure glides, 2 % a frame; the game's reset takes it at once.
            exposure_value(dusk);
            const float glided = settled(handle, what.c_str());
            require(near_value(glided, grey * night / 1.02F), (what + ": a new exposure moves it 2 % in a frame").c_str());
            require(near_value(cut(handle, what.c_str()), grey * dusk), (what + ": the game's reset takes the exposure at once").c_str());
            // No texture, a black one: the last value.
            parameters.values.erase("ExposureTexture");
            require(near_value(settled(handle, what.c_str()), grey * dusk), (what + ": no texture keeps the last value").c_str());
            parameters.Set("ExposureTexture", static_cast<ID3D11Resource*>(exposure.Get()));
            exposure_value(0.0F);
            require(near_value(settled(handle, what.c_str()), grey * dusk), (what + ": a zero exposure keeps the last value").c_str());
            exposure_value(dusk);
            // Pre-exposure 2: the colour is twice as bright as the scene.
            parameters.Set("DLSS.Pre.Exposure", 2.0F);
            require(near_value(cut(handle, what.c_str()), grey * dusk / 2.0F), (what + ": the pre-exposure counts").c_str());
            parameters.Set("DLSS.Pre.Exposure", 1.0F);
            // The way back, live: the picture of before; on again, the exposure at once.
            set("NrGameExposure=false");
            require(near_value(settled(handle, what.c_str()), grey), (what + ": the key off gives the unexposed picture").c_str());
            set("NrGameExposure=true");
            require(near_value(settled(handle, what.c_str()), grey * dusk), (what + ": the key on again").c_str());
        }
        if (route.worker) require(log_count("DCS transport worker engaged") >= 1U, "The transport worker ran these frames");
    }
    require(log_count("DLSS-NR exposure view=") >= 3U && log_count(": from the game (NrGameExposure=1 hdr=1 format=41 multiplier=1)") >= 1U &&
        log_count(": off (NrGameExposure=0") >= 1U && log_count(": none from the game (") >= 1U, "What DLSS 5 gets is logged");
    require(log_count("DLSS-NR exposure: paper white x") >= 1U, "The value in use is logged");
    // Two views whose textures differ (the game updates its exposure in the first one): one value, the first view's.
    {
        set("Enabled=false\nNrProcessingOrder=1\nDcsTransportWorker=false");
        NgxHandle* second{};
        require(ngx_succeeded(proc<Create>(ngx, "NVSDK_NGX_D3D11_CreateFeature")(context, 1, &parameters, &second)),
            "Create the second view's feature");
        for (unsigned frame_index = 0; frame_index < 6U; ++frame_index) {
            parameters.Set("Reset", frame_index < 3U ? 1 : 0);
            exposure_value(night);
            const float left = settled(handle, "First view");
            exposure_value(dusk);
            const float right = settled(second, "Second view");
            if (frame_index >= 2U) require(near_value(left, grey * night) && near_value(right, grey * night),
                "Both views of a frame get the first view's exposure");
        }
        require(ngx_succeeded(proc<Release>(ngx, "NVSDK_NGX_D3D11_ReleaseFeature")(second)), "Release the second view's feature");
    }
    proc<void(*)(void(*)(const NgxParameters*))>(model, "CheekyFakeObserve")(nullptr);
    // The D3D12 debug layer, where Windows has it: no error in the private device's work (resource states above all).
    {
        ComPtr<ID3D12Device> private_device;
        ComPtr<ID3D12InfoQueue> messages;
        require(SUCCEEDED(dcs_model_seen.color->GetDevice(IID_PPV_ARGS(&private_device))), "Private device");
        if (SUCCEEDED(private_device.As(&messages))) {
            unsigned errors{};
            for (UINT64 i = 0; i < messages->GetNumStoredMessages(); ++i) {
                SIZE_T size{};
                messages->GetMessage(i, nullptr, &size);
                std::vector<std::uint8_t> storage(size);
                auto* const message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
                if (FAILED(messages->GetMessage(i, message, &size)) || message->Severity > D3D12_MESSAGE_SEVERITY_ERROR) continue;
                if (++errors <= 8U) std::fprintf(stderr, "D3D12: %s\n", message->pDescription);
            }
            require(errors == 0U, "The D3D12 debug layer reports no error");
            puts("D3D12 debug layer: no error");
        }
    }
    dcs_model_seen = {};

    proc<void(*)(void(*)(const NgxParameters*))>(ngx, "CheekyFakeObserve")(nullptr);
    dcs_exposure_seen = {};
    require(ngx_succeeded(proc<Release>(ngx, "NVSDK_NGX_D3D11_ReleaseFeature")(handle)), "Release the DX11 game feature");
}
