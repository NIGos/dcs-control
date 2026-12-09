// DCS Control: the game's exposure on the D3D11 -> D3D12 transport (dcs_transport_exposure.inc), on the generic DX11
// host with the fixture SR snippet as the private D3D12 runtime. What the private SR evaluation receives is read from
// its parameter block (CheekyFakeObserve) and the exposure texture's content read back on the GPU.
//   1. auto exposure on, fresh device: no ExposureTexture, no DLSS.Pre.Exposure / DLSS.Exposure.Scale (as upstream);
//   2. auto exposure off: the game's texture (same size and format, same content, every frame) and its pre-exposure
//      and scale under the NGX names;
//   3. auto exposure off without a game texture: none passed, the pre-exposure still is;
//   4. auto exposure on again on the same device: no texture, the DLSS.* names back to NGX's default 1.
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

// The first texel of a D3D12 R32_FLOAT texture, read on its own device (the D3D11 copy into it has completed).
float dcs_read_d3d12_texel(ID3D12Resource* texture) {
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
    barrier.Transition = {texture, 0U, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE};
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
    std::memcpy(&value, mapped, sizeof(value));
    const D3D12_RANGE none{};
    buffer->Unmap(0U, &none);
    return value;
}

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

    proc<void(*)(void(*)(const NgxParameters*))>(ngx, "CheekyFakeObserve")(nullptr);
    dcs_exposure_seen = {};
    require(ngx_succeeded(proc<Release>(ngx, "NVSDK_NGX_D3D11_ReleaseFeature")(handle)), "Release the DX11 game feature");
}
