// DCS VR Control: deferred DX11 game feature (dcs_deferred_feature.inc) on the
// generic DX11 host. The game creates, evaluates and releases through the NGX
// core (a fixture copy that forwards DX11 to the snippet, like NVIDIA's core),
// with DCSVR_QUAD_FOCUS=1 and the SR-replacing NR-before transport selected.
// Scenarios: 0 the deferred lifecycle (no OpenXR layer: bilinear hold, then
// DCS's own feature after the bound), 1 the startup path before the Quad Views
// proof (private D3D12 SR without NR, then NR on the same textures; the idle
// view's resources given back at the next mission's create), 2 DLSS 5
// toggled off in flight (private D3D12 SR without NR, never DCS's feature; the session-only key never reaches
// the INI), 3 DLSS 5 evaluations that keep failing (stopped for the session after dcs_nr_failure_limit attempts,
// the private SR goes on), 4 a transport that rejects frames (brief runs held with a bilinear upscale, only a
// lasting one creates DCS's own feature),
// 8 a headset whose two eyes have images of different sizes (GitHub #78: 1960x1888 and 1824x1888): both focus views
// proven by size only, DLSS 5 on each at its own size, also after a mission change that leaves the old features.
#include "dcs_quad_focus_policy.hpp"
#include "dcs_nr_failure_latch.hpp"
using cheeky::foveated_dlss::DcsNrFailureLatch;
using cheeky::foveated_dlss::dcs_nr_failure_limit;
std::uint32_t dcs_created_quality{~0U};
void dcs_observe_created(const cheeky::foveated_dlss::NgxParameters* created) {
    dcs_created_quality = cheeky::foveated_dlss::get_ui(created, "PerfQualityValue");
}

// What the private D3D12 SR feature (fixture snippet) was created with.
std::uint32_t dcs_private_quality{~0U}, dcs_private_preset{~0U};
void dcs_observe_private_created(const cheeky::foveated_dlss::NgxParameters* created) {
    dcs_private_quality = cheeky::foveated_dlss::get_ui(created, "PerfQualityValue");
    dcs_private_preset = cheeky::foveated_dlss::get_ui(created, "DLSS.Hint.Render.Preset.Quality");
}

float dcs_half_to_float(std::uint16_t h) {
    const unsigned exponent = (h >> 10U) & 31U, mantissa = h & 1023U;
    const float value = exponent == 0U ? std::ldexp(float(mantissa), -24)
        : exponent == 31U ? INFINITY : std::ldexp(float(mantissa | 1024U), int(exponent) - 25);
    return (h & 0x8000U) ? -value : value;
}
std::array<float, 4> dcs_read_pixel(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* texture,
    unsigned x, unsigned y) {
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    desc.Width = desc.Height = 1U; desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = 0U;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ; desc.MiscFlags = 0U;
    ComPtr<ID3D11Texture2D> staging;
    require(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging)), "Readback texture");
    const D3D11_BOX box{x, y, 0U, x + 1U, y + 1U, 1U};
    context->CopySubresourceRegion(staging.Get(), 0U, 0U, 0U, 0U, texture, 0U, &box);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    require(SUCCEEDED(context->Map(staging.Get(), 0U, D3D11_MAP_READ, 0U, &mapped)), "Map readback");
    std::uint16_t half[4]{};
    std::memcpy(half, mapped.pData, sizeof(half));
    context->Unmap(staging.Get(), 0U);
    return {dcs_half_to_float(half[0]), dcs_half_to_float(half[1]), dcs_half_to_float(half[2]), dcs_half_to_float(half[3])};
}
void dcs_clear(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* texture, const float (&value)[4]) {
    ComPtr<ID3D11UnorderedAccessView> view;
    require(SUCCEEDED(device->CreateUnorderedAccessView(texture, nullptr, &view)), "Clear view");
    context->ClearUnorderedAccessViewFloat(view.Get(), value);
}
bool dcs_pixel_is(const std::array<float, 4>& pixel, const float (&value)[4]) {
    for (unsigned i = 0; i < 4; ++i) if (std::fabs(pixel[i] - value[i]) > 0.002F) return false;
    return true;
}

void verify_dcs_deferred(CheekyRuntimeCommandFn command, CheekyRuntimeSnapshotFn get,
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
    // Transport textures (shared D3D11/D3D12) allocated so far.
    const auto allocations = [&] {
        dcs_flush_trace_log(); // the runtime's ring first (audit 2026-12-08, item 4)
        std::ifstream log(log_path);
        unsigned count{};
        for (std::string line; std::getline(log, line);)
            count += line.find("Transport texture ") != std::string::npos && line.find(" shared via ") != std::string::npos ? 1U : 0U;
        return count;
    };
    // The fixture core also exports EvaluateFeature_C (NVIDIA's does not); both must be detoured.
    for (unsigned i = 0; i < 400 && log_count("Direct detour installed export=NVSDK_NGX_D3D11_EvaluateFeature_C") < 2U; ++i) Sleep(25);
    require(log_count("Direct detour installed export=NVSDK_NGX_D3D11_EvaluateFeature_C") >= 2U,
        "DCS quad focus installs the core DX11 evaluate detours");
    require(ngx_succeeded(proc<Init>(ngx, "NVSDK_NGX_D3D11_Init")(42, L".", device, nullptr, 1)), "Record DX11 initialization");
    // Scenario 2 starts with DLSS 5 off, as DCS Control installs it when it is off but loaded.
    require(command(attachment, (std::string{"1\n40\nset\nEnabled=false\nNrFoveated=false\nPeripheralDlaa=false\n"
        "NrProcessingOrder=1\nD3D11D3D12Transport=true\nAutoStereoAlignment=false\nNrEnabled="} +
        (scenario == 2 ? "false" : "true")).c_str()), "Select NR before upscaling on the transport");
    const auto counter = [&](HMODULE module, const char* name) { return proc<unsigned(*)()>(module, name)(); };
    const auto create = proc<Create>(core, "NVSDK_NGX_D3D11_CreateFeature");
    const auto evaluate = proc<Evaluate>(core, "NVSDK_NGX_D3D11_EvaluateFeature");
    const auto release = proc<Release>(core, "NVSDK_NGX_D3D11_ReleaseFeature");
    proc<void(*)(void(*)(const NgxParameters*))>(core, "CheekyFakeObserveCreated")(&dcs_observe_created);

    MockNgxParameters parameters;
    parameters.Set("Width", 128U); parameters.Set("Height", 128U);
    parameters.Set("OutWidth", 256U); parameters.Set("OutHeight", 256U);
    parameters.Set("DLSS.Feature.Create.Flags", 2); parameters.Set("PerfQualityValue", 2);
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
    // The game's render: one flat colour, so any upscale of it is that colour.
    constexpr float scene[4]{0.25F, 0.5F, 0.75F, 1.0F};
    constexpr float sentinel[4]{1.0F, 0.0F, 1.0F, 1.0F};
    dcs_clear(device, context, textures[0].Get(), scene);
    const auto output = textures[3].Get();
    const auto output_written = [&] { return !dcs_pixel_is(dcs_read_pixel(device, context, output, 128U, 128U), sentinel); };
    const auto creates0 = counter(core, "CheekyFakeCreates"), releases0 = counter(core, "CheekyFakeReleases");
    const auto snippet_creates0 = counter(ngx, "CheekyFakeCreates");
    // The DLSS-NR runtime fixture is loaded with the first NR evaluation.
    const auto nr_evaluates = [&] { const auto module = GetModuleHandleW(L"nvngx_dlssnr.dll"); return module ? counter(module, "CheekyFakeEvaluates") : 0U; };

    if (scenario == 8) {
        const auto layer = LoadLibraryW((bin / "test-fixtures/dcs-layer/CheekyOpenXRLayer.dll").c_str());
        require(layer != nullptr, "Load the Quad Views layer fixture");
        const auto publish = proc<void(*)(const CheekyGazeSnapshotV1*, const DcsQuadLayoutV1*)>(layer, "CheekyFakeDcsLayer");
        DcsQuadLayoutV1 layout{};
        layout.structure_size = sizeof(layout); layout.valid = 1U; layout.session_generation = 1U; layout.sequence = 1U;
        layout.width = {1828U, 1700U, 1960U, 1824U}; layout.height = {1708U, 1708U, 1888U, 1888U};
        layout.swapchain = {1U, 2U, 3U, 4U};
        // No resource of the layer is an NGX output, as in DCS (its post-processing runs after DLSS): only the size route is left.
        const auto publish_frame = [&](bool ready) {
            CheekyGazeSnapshotV1 sample{};
            sample.abi_version = CHEEKY_GAZE_ABI_VERSION; sample.structure_size = sizeof(sample);
            sample.status_flags = dcs_quad_focus_required_flags & (ready ? ~0U : ~CHEEKY_GAZE_STATUS_MAPPING_READY);
            sample.view_count = 2U; sample.session_generation = 1U; sample.predicted_display_time = 1;
            LARGE_INTEGER now{}; QueryPerformanceCounter(&now);
            sample.publication_qpc = static_cast<std::uint64_t>(now.QuadPart);
            for (unsigned eye = 0; eye < 2U; ++eye) {
                auto& view = sample.views[eye];
                view.structure_size = sizeof(view); view.view_index = eye; view.flags = CHEEKY_GAZE_VIEW_RESOURCE_VALID;
                view.image_rect_width = layout.width[2U + eye]; view.image_rect_height = layout.height[2U + eye];
                view.resource_identity = 0x1234U + eye; view.swapchain_identity = layout.swapchain[2U + eye];
            }
            auto published = layout;
            published.publication_qpc = sample.publication_qpc;
            publish(&sample, &published);
        };
        struct View { std::array<ComPtr<ID3D11Texture2D>, 4> textures; MockNgxParameters parameters; unsigned width{}, height{}; };
        std::array<View, 4> views; // the layout's order: periphery left and right, focus left and right
        for (unsigned v = 0; v < 4U; ++v) {
            auto& view = views[v];
            view.width = layout.width[v]; view.height = layout.height[v];
            const unsigned in_width = dcs_dlaa ? view.width : view.width * 2U / 3U, in_height = dcs_dlaa ? view.height : view.height * 2U / 3U;
            view.parameters = parameters;
            view.parameters.Set("Width", in_width); view.parameters.Set("Height", in_height);
            view.parameters.Set("OutWidth", view.width); view.parameters.Set("OutHeight", view.height);
            for (unsigned i = 0; i < 4U; ++i) {
                D3D11_TEXTURE2D_DESC desc{};
                textures[i]->GetDesc(&desc);
                desc.Width = i == 3U ? view.width : in_width; desc.Height = i == 3U ? view.height : in_height;
                require(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &view.textures[i])), "View texture");
                view.parameters.Set(names[i], static_cast<ID3D11Resource*>(view.textures[i].Get()));
            }
            dcs_clear(device, context, view.textures[0].Get(), scene);
        }
        const auto create_views = [&] {
            std::array<NgxHandle*, 4> handles{};
            for (unsigned v = 0; v < 4U; ++v) {
                publish_frame(false);
                require(ngx_succeeded(create(context, 1, &views[v].parameters, &handles[v])) && handles[v], "View create");
            }
            return handles;
        };
        const auto run_view = [&](const std::array<NgxHandle*, 4>& handles, unsigned v) {
            publish_frame(true);
            require(ngx_succeeded(evaluate(context, handles[v], &views[v].parameters, nullptr)), "View frame");
        };
        const auto run_frame = [&](const std::array<NgxHandle*, 4>& handles, const std::array<unsigned, 4>& order) {
            for (const unsigned v : order) run_view(handles, v);
            context->Flush();
        };
        // DLSS 5 evaluations of each focus view alone in one steady frame.
        const auto nr_per_focus_view = [&](const std::array<NgxHandle*, 4>& handles) {
            std::array<unsigned, 2> runs{};
            run_view(handles, 0U); run_view(handles, 1U);
            for (unsigned eye = 0; eye < 2U; ++eye) {
                const auto before = nr_evaluates();
                run_view(handles, 2U + eye);
                runs[eye] = nr_evaluates() - before;
            }
            context->Flush();
            return runs;
        };
        // Waits until the GPU has finished every view (WARP under load needs longer for one frame than the census window
        // of 250 ms): the frames that follow are only recorded, so they lie close together however slow the drawing is.
        const auto drain = [&] {
            for (auto& view : views) (void)dcs_read_pixel(device, context, view.textures[3].Get(), 0U, 0U);
        };
        const auto settle = [&](const std::array<NgxHandle*, 4>& handles, const std::array<unsigned, 4>& order, const char* what) {
            bool both{};
            const auto started = GetTickCount64();
            while (!both && GetTickCount64() - started < 60000U) {
                drain();
                run_frame(handles, order);
                both = nr_per_focus_view(handles) == std::array<unsigned, 2>{1U, 1U};
            }
            if (!both) puts(snapshot(get).c_str());
            require(both, what);
        };
        constexpr std::array<unsigned, 4> left_first{0U, 1U, 2U, 3U}, right_first{3U, 1U, 2U, 0U};

        const auto handles = create_views();
        const auto own_creates = counter(core, "CheekyFakeCreates");
        require(own_creates == creates0 + 2U, "Only the two peripheral views get DCS's own feature at their create");
        settle(handles, left_first, "Eyes of different sizes: DLSS 5 runs on both focus views");
        for (unsigned i = 0; i < 4U; ++i) run_frame(handles, left_first);
        require(log_count("mapped focus accepted") >= 2U && log_count("route=size-bijection") >= 1U,
            "Both focus views proven by size");
        require(log_count(dcs_dlaa ? "region=1960x1888@0,0" : "region=1306x1258@0,0") >= 1U &&
            log_count(dcs_dlaa ? "region=1824x1888@0,0" : "region=1216x1258@0,0") >= 1U,
            "DLSS 5 over each eye's own render size (before upscaling)");
        // Steady: nothing is made again while the two sizes alternate, in either eye order.
        const auto steady = allocations();
        const auto steady_private = counter(ngx, "CheekyFakeCreates");
        const auto steady_nr = counter(GetModuleHandleW(L"nvngx_dlssnr.dll"), "CheekyFakeCreates");
        // The proof needs all four views inside the census window. Two frames in a row, the second one judged: it counts
        // when both together took less than the window, and then no view may be held, in either order.
        constexpr std::uint64_t census_window_ms = 250U, tick_ms = 32U;
        std::array<unsigned, 2> judged{};
        const auto steady_started = GetTickCount64();
        for (unsigned i = 0; (judged[0] < 5U || judged[1] < 5U) && GetTickCount64() - steady_started < 60000U; ++i) {
            drain();
            const auto burst = GetTickCount64();
            run_frame(handles, i % 2U ? left_first : right_first);
            const auto held = log_count("DCS quad focus: holding focus");
            run_frame(handles, i % 2U ? right_first : left_first);
            if (GetTickCount64() - burst > census_window_ms - tick_ms) continue;
            require(log_count("DCS quad focus: holding focus") == held, "Steady frames have their own proof, none is held");
            ++judged[i % 2U];
        }
        require(judged[0] >= 5U && judged[1] >= 5U, "Steady frames inside the census window, in both eye orders");
        require(allocations() == steady && counter(ngx, "CheekyFakeCreates") == steady_private &&
            counter(GetModuleHandleW(L"nvngx_dlssnr.dll"), "CheekyFakeCreates") == steady_nr,
            "Alternating sizes make no texture and no feature again");
        for (unsigned eye = 0; eye < 2U; ++eye) {
            const auto& view = views[2U + eye];
            dcs_clear(device, context, view.textures[3].Get(), sentinel);
            run_frame(handles, left_first);
            for (const auto& [x, y] : {std::pair{0U, 0U}, std::pair{view.width - 1U, view.height - 1U}, std::pair{view.width / 2U, view.height / 2U}})
                require(!dcs_pixel_is(dcs_read_pixel(device, context, view.textures[3].Get(), x, y), sentinel),
                    "The whole output of each eye is written, to its last pixel");
        }
        // The peripheral views stay DCS's own: no DLSS 5 there.
        {
            const auto before = nr_evaluates();
            run_view(handles, 0U); run_view(handles, 1U);
            require(nr_evaluates() == before, "No DLSS 5 on the peripheral views");
        }
        // The reduced DLSS 5 area (the app's 70 %, fixed and centred), before and after upscaling: each eye has its own region.
        require(command(attachment, "1\n46\nset\nNrFoveated=true\nNrUseSrFoveation=false\nNrWidth=0.7\nNrHeight=0.7\nNrTransitionWidth=0.04"),
            "DLSS 5 area 70 %, before upscaling");
        settle(handles, left_first, "DLSS 5 runs on 70 % of both focus views, before upscaling");
        const auto own_region = [&](const char* left, const char* right) {
            return log_count(left) >= 1U && log_count(right) >= 1U;
        };
        require(dcs_dlaa ? own_region("input=1376x1328", "input=1280x1328") : own_region("input=920x888", "input=856x888"),
            "DLSS 5 area 70 %, before upscaling: each eye's own region");
        for (const auto v : {2U, 3U}) {
            const auto& view = views[v];
            dcs_clear(device, context, view.textures[3].Get(), sentinel);
            run_frame(handles, left_first);
            for (const auto& [x, y] : {std::pair{0U, 0U}, std::pair{view.width - 1U, view.height - 1U}, std::pair{view.width / 2U, view.height / 2U}})
                require(!dcs_pixel_is(dcs_read_pixel(device, context, view.textures[3].Get(), x, y), sentinel),
                    "DLSS 5 area 70 %: the whole output of each eye is written");
        }
        require(counter(core, "CheekyFakeCreates") == own_creates, "Before upscaling no focus view needs DCS's own feature");
        // After upscaling DCS's own feature does the upscaling (made once per focus view); DLSS 5 runs on its output.
        require(command(attachment, "1\n47\nset\nNrProcessingOrder=0"), "DLSS 5 after upscaling");
        settle(handles, right_first, "DLSS 5 runs on 70 % of both focus views, after upscaling");
        require(own_region("input=1376x1328", "input=1280x1328"), "DLSS 5 area 70 %, after upscaling: each eye's own region");
        require(command(attachment, "1\n48\nset\nNrProcessingOrder=1\nNrFoveated=false"), "Back to the whole view before upscaling");
        const auto before_mission = counter(core, "CheekyFakeCreates");
        // Mission change: DCS never releases the old features. Four new ones of the same sizes run; the old ones leave the
        // census after its window, and DLSS 5 runs on the two new focus views.
        const auto next = create_views();
        settle(next, right_first, "DLSS 5 runs on both focus views after a mission change");
        require(counter(core, "CheekyFakeCreates") == before_mission + 2U, "The second mission's focus views never needed DCS's own feature");
        for (const auto handle : next) require(ngx_succeeded(release(handle)), "Release the second mission's views");
        for (const auto handle : handles) require(ngx_succeeded(release(handle)), "Release the first mission's views");
        context->Flush();
        return;
    }
    if (scenario != 0) {
        // The adapted OpenXR layer's two exports, as published after a mission load.
        const auto layer = LoadLibraryW((bin / "test-fixtures/dcs-layer/CheekyOpenXRLayer.dll").c_str());
        require(layer != nullptr, "Load the Quad Views layer fixture");
        const auto publish = proc<void(*)(const CheekyGazeSnapshotV1*, const DcsQuadLayoutV1*)>(layer, "CheekyFakeDcsLayer");
        LARGE_INTEGER frequency{}; QueryPerformanceFrequency(&frequency);
        const auto qpc = [] { LARGE_INTEGER now{}; QueryPerformanceCounter(&now); return static_cast<std::uint64_t>(now.QuadPart); };
        IUnknown* identity{};
        require(SUCCEEDED(output->QueryInterface(IID_PPV_ARGS(&identity))), "Output identity");
        const auto output_identity = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(identity));
        identity->Release();
        // Layout: peripheral 128x128 (views 0/1), focus 256x256 (views 2/3).
        DcsQuadLayoutV1 layout{};
        layout.structure_size = sizeof(layout); layout.valid = 1U; layout.session_generation = 1U; layout.sequence = 1U;
        layout.width = {128U, 128U, 256U, 256U}; layout.height = {128U, 128U, 256U, 256U};
        layout.swapchain = {1U, 2U, 3U, 4U};
        // mode 0: last published a second ago (DCS was loading). 1 (proven): this frame's
        // snapshot names this NGX output as the left focus view (exact resource). 2: published
        // now, but the layer's mapping is not ready (no proof, the layout is fresh).
        const auto publish_frame = [&](int mode) {
            const bool proven = mode == 1;
            CheekyGazeSnapshotV1 sample{};
            sample.abi_version = CHEEKY_GAZE_ABI_VERSION; sample.structure_size = sizeof(sample);
            sample.status_flags = dcs_quad_focus_required_flags & (mode == 2 ? ~CHEEKY_GAZE_STATUS_MAPPING_READY : ~0U);
            sample.view_count = 2U;
            sample.session_generation = 1U; sample.predicted_display_time = 1;
            sample.publication_qpc = qpc() - (mode != 0 ? 0U : static_cast<std::uint64_t>(frequency.QuadPart));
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
        // DCS creates its feature with one quality and later reuses the shared bag with other values:
        // the private SR must keep DCS's creation-time quality and preset hint on every path.
        proc<void(*)(void(*)(const NgxParameters*))>(ngx, "CheekyFakeObserveCreated")(&dcs_observe_private_created);
        parameters.Set("DLSS.Hint.Render.Preset.Quality", 3U);
        const auto diverge_bag = [&] { parameters.Set("PerfQualityValue", 0); parameters.Set("DLSS.Hint.Render.Preset.Quality", 0U); };
        const auto private_mirrors_creation = [&] {
            int bag_quality{-1};
            return dcs_private_quality == 2U && dcs_private_preset == 3U &&
                ngx_succeeded(parameters.Get("PerfQualityValue", &bag_quality)) && bag_quality == 0;
        };
        const auto frame = [&](const NgxHandle* handle, bool proven) {
            publish_frame(proven ? 1 : 0);
            require(ngx_succeeded(evaluate(context, handle, &parameters, nullptr)), "Focus view frame");
            context->Flush();
        };
        if (scenario == 1) {
            // 1. Mission start: DCS evaluates its focus views before the Quad Views proof exists.
            publish_frame(0);
            NgxHandle* focus{};
            require(ngx_succeeded(create(context, 1, &parameters, &focus)) && focus, "Deferred focus create");
            require(log_count("focus=unclassified") == 1U && log_count("focus=layout") == 0U,
                "A layout published a second ago never classifies a create");
            diverge_bag();
            dcs_clear(device, context, output, sentinel);
            const auto core_evaluates0 = counter(core, "CheekyFakeEvaluates");
            const auto snippet_evaluates0 = counter(ngx, "CheekyFakeEvaluates");
            const auto nr_evaluates0 = nr_evaluates();
            for (unsigned i = 0; i < 8; ++i) frame(focus, false);
            require(log_count("reason=snapshot-not-ready") + log_count("size_route=layout-stale") >= 1U, "The gate rejects the unproven frames");
            require(counter(core, "CheekyFakeCreates") == creates0 && counter(core, "CheekyFakeEvaluates") == core_evaluates0 &&
                log_count("DCS deferred DX11 DLSS materialized") == 0U, "Unproven focus frames never create or evaluate DCS's own feature");
            require(log_count("kept on the private D3D12 SR without NR") >= 1U && log_count("reason=focus-proof-pending") >= 1U,
                "Unproven focus frames run on the private D3D12 SR (an older layout's focus extent may keep them there)");
            require(counter(ngx, "CheekyFakeEvaluates") >= snippet_evaluates0 + 8U && nr_evaluates() == nr_evaluates0,
                "Private SR evaluated every unproven frame, NR never");
            require(contains(snapshot(get), "\"execution_path\":\"DX12 Transport\"") && output_written(), "The transport writes the focus output");
            require(private_mirrors_creation() && log_count("creation-time DLSS parameters") >= 1U,
                "Unproven frames: the private SR uses DCS's creation-time quality and preset; DCS's bag is restored");
            const auto sr_only_allocations = allocations();
            require(sr_only_allocations >= 4U, "The SR-only frames built the view's transport textures");
            // 2. The proof arrives: NR starts on the same feature and textures.
            bool active{};
            for (unsigned i = 0; i < 100 && !active; ++i) {
                frame(focus, true);
                active = contains(snapshot(get), "\"nr\":\"Active\"") && nr_evaluates() > nr_evaluates0;
            }
            for (unsigned i = 0; i < 6; ++i) frame(focus, true);
            if (!active) puts(snapshot(get).c_str());
            require(active && log_count("mapped focus accepted") >= 1U, "NR starts once the focus proof arrives");
            require(allocations() == sr_only_allocations, "NR resumes on the SR-only textures: nothing is rebuilt");
            require(private_mirrors_creation(), "With NR the private SR keeps DCS's creation-time quality and preset");
            require(counter(core, "CheekyFakeCreates") == creates0 && counter(core, "CheekyFakeEvaluates") == core_evaluates0,
                "The proven focus view never needed DCS's own feature");
            // 3. DCS never releases a mission's features: the next mission's create gives back the idle
            //    view's private resources, and the old handle still works should DCS ever use it again.
            Sleep(5200U);
            const auto idle_before = log_count("FEATURE_IDLE released private resources");
            NgxHandle* next_mission{};
            publish_frame(2);
            require(ngx_succeeded(create(context, 1, &parameters, &next_mission)) && next_mission, "Next mission's focus create");
            require(log_count("focus=layout") == 1U, "A layout of this session published now classifies the create");
            require(log_count("FEATURE_IDLE released private resources") == idle_before + 1U,
                "The next create releases the idle view's private resources");
            const auto released_allocations = allocations();
            dcs_clear(device, context, output, sentinel);
            for (unsigned i = 0; i < 6; ++i) frame(focus, true);
            require(output_written() && allocations() > released_allocations,
                "An idle-released view is rebuilt on its next evaluation");
            require(counter(core, "CheekyFakeCreates") == creates0, "Rebuilding never needs DCS's own feature");
            require(ngx_succeeded(release(next_mission)), "Release the next mission's focus");
            require(ngx_succeeded(release(focus)) && counter(core, "CheekyFakeReleases") == releases0, "Release without any NGX release");
            // 4. A view created before any layout that turns out peripheral gets DCS's own feature at once.
            publish(nullptr, nullptr);
            MockNgxParameters peripheral_parameters = parameters;
            peripheral_parameters.Set("Width", 64U); peripheral_parameters.Set("Height", 64U);
            peripheral_parameters.Set("OutWidth", 128U); peripheral_parameters.Set("OutHeight", 128U);
            NgxHandle* peripheral{};
            require(ngx_succeeded(create(context, 1, &peripheral_parameters, &peripheral)) && peripheral &&
                log_count("focus=unclassified") >= 1U, "Unclassifiable create is deferred");
            // An old layout never decides that a view is peripheral: the frame is held.
            publish_frame(0);
            require(ngx_succeeded(evaluate(context, peripheral, &peripheral_parameters, nullptr)), "Peripheral frame, old layout");
            require(counter(core, "CheekyFakeCreates") == creates0 && log_count("reason=layout-unknown") >= 1U,
                "An old layout's peripheral extent holds the view instead of creating DCS's own feature");
            publish_frame(2);
            require(ngx_succeeded(evaluate(context, peripheral, &peripheral_parameters, nullptr)), "Peripheral frame");
            require(counter(core, "CheekyFakeCreates") == creates0 + 1U && log_count("reason=not-a-focus-extent") == 1U,
                "A peripheral extent of a fresh layout creates DCS's own feature at once");
            require(ngx_succeeded(release(peripheral)) && counter(core, "CheekyFakeReleases") == releases0 + 1U, "Peripheral release");
        } else if (scenario == 3) {
            // DCS Control: DLSS 5 evaluations that keep failing stop for the session (dcs_nr_failure_latch.hpp).
            // Policy first: a run below the limit retries; the limit, a lost-device result or a removed device
            // closes the latch, and only the closing failure reports it.
            {
                DcsNrFailureLatch latch;
                require(!latch.failed(1U, 0xBAD00007U, 0U) && !latch.failed(dcs_nr_failure_limit - 1U, 0xBAD00007U, 0U) &&
                    !latch.active(), "Fewer than the limit of consecutive failures keep DLSS 5 retrying");
                require(latch.failed(dcs_nr_failure_limit, 0xBAD00007U, 0U) && latch.active() &&
                    !latch.failed(dcs_nr_failure_limit + 1U, 0xBAD00007U, 0U), "The limit stops DLSS 5, reported once");
                DcsNrFailureLatch hung, removed;
                require(hung.failed(1U, 0xBAD00007U, 0x887A0006U) && hung.active(), "A hung device stops DLSS 5 at its first failure");
                require(removed.failed(1U, 0x887A0005U, 0U) && removed.active(), "A device-removed result stops DLSS 5 at once");
            }
            publish_frame(true);
            NgxHandle* focus{};
            require(ngx_succeeded(create(context, 1, &parameters, &focus)) && focus, "Deferred focus create");
            bool active{};
            for (unsigned i = 0; i < 100 && !active; ++i) {
                frame(focus, true);
                active = contains(snapshot(get), "\"nr\":\"Active\"");
            }
            require(active, "DLSS 5 active on the focus view");
            const auto nr_module = GetModuleHandleW(L"nvngx_dlssnr.dll");
            require(nr_module != nullptr, "DLSS-NR runtime fixture loaded");
            const auto core_evaluates0 = counter(core, "CheekyFakeEvaluates");
            // A short run of failed evaluations (a transient error) retries and recovers.
            proc<void(*)(unsigned)>(nr_module, "CheekyFakeFailNextEvaluations")(5U);
            for (unsigned i = 0; i < 12; ++i) frame(focus, true);
            require(contains(snapshot(get), "\"nr\":\"Active\"") && log_count("DLSS-NR stopped for this session") == 0U,
                "A transient run of failures recovers");
            // A runtime that keeps failing: exactly the limit of attempts, then none for the rest of the session.
            proc<void(*)(bool)>(nr_module, "CheekyFakeFailEvaluations")(true);
            const auto failing0 = nr_evaluates();
            for (unsigned i = 0; i < dcs_nr_failure_limit + 20U; ++i) frame(focus, true);
            require(nr_evaluates() - failing0 == dcs_nr_failure_limit, "DLSS 5 is attempted exactly the limit of times");
            require(log_count("DLSS-NR stopped for this session") == 1U, "The stop is logged once");
            dcs_clear(device, context, output, sentinel);
            frame(focus, true);
            require(output_written() && contains(snapshot(get), "\"execution_path\":\"DX12 Transport\""),
                "After the stop the focus view still gets its DLSS upscale from the private D3D12 SR");
            // The runtime works again: DLSS 5 stays off until DCS restarts, and DCS's own feature was never needed.
            proc<void(*)(bool)>(nr_module, "CheekyFakeFailEvaluations")(false);
            const auto stopped = nr_evaluates();
            for (unsigned i = 0; i < 10; ++i) frame(focus, true);
            require(nr_evaluates() == stopped && !contains(snapshot(get), "\"nr\":\"Active\""), "DLSS 5 stays off for the session");
            require(counter(core, "CheekyFakeCreates") == creates0 && counter(core, "CheekyFakeEvaluates") == core_evaluates0,
                "The stop never creates or evaluates DCS's own feature");
            require(ngx_succeeded(release(focus)) && counter(core, "CheekyFakeReleases") == releases0, "Release of the focus view");
        } else if (scenario == 5) {
            // DCS Control (Q_LOAD3D_BURST #1): the private D3D12 device, NGX init and DLSS-NR runtime are made at
            // DCS's focus create (mission load), so the first focus evaluation finds them ready.
            publish_frame(1);
            const auto init0 = log_count("Private D3D12 NGX Init_Ext");
            const auto nr_init0 = log_count("DLSS-NR 310.8 feature-18 runtime initialized");
            NgxHandle* focus{};
            require(ngx_succeeded(create(context, 1, &parameters, &focus)) && focus, "Deferred focus create");
            require(log_count("DCS transport prewarm at the focus feature's creation: private D3D12 device + NGX init made") == 1U &&
                log_count("DLSS-NR runtime ready") == 1U, "The create makes the private device, NGX init and the NR runtime");
            require(log_count("Private D3D12 NGX Init_Ext") == init0 + 1U &&
                log_count("at focus feature creation (prewarm)") == 1U &&
                log_count("DLSS-NR 310.8 feature-18 runtime initialized") == nr_init0 + 1U &&
                GetModuleHandleW(L"nvngx_dlssnr.dll") != nullptr, "Device and NR runtime made once, at the create");
            require(counter(core, "CheekyFakeCreates") == creates0 && allocations() == 0U,
                "The prewarm makes no DLSS feature and no per-view texture");
            NgxHandle* second{};
            require(ngx_succeeded(create(context, 1, &parameters, &second)) && second &&
                log_count("NGX init already ready") == 1U && log_count("Private D3D12 NGX Init_Ext") == init0 + 1U,
                "A second focus create reuses the prewarmed device");
            // Q_LOAD3D_BURST #3 (DCSVR_NR_WARMUP_MS=600 here): DLSS 5 starts 600 ms after the proof, SR only before.
            const auto nr_evaluates0 = nr_evaluates();
            const auto started = GetTickCount64();
            while (GetTickCount64() - started < 350U) frame(focus, true);
            require(nr_evaluates() == nr_evaluates0 && log_count("reason=nr-warmup") >= 1U &&
                log_count("DLSS 5 starts in 600 ms") == 1U, "No DLSS 5 during the warm-up: private SR only");
            require(log_count("Private D3D12 NGX Init_Ext") == init0 + 1U && log_count("at the first focus evaluation") == 0U &&
                log_count("DLSS-NR 310.8 feature-18 runtime initialized") == nr_init0 + 1U,
                "The first focus evaluations found the device and the NR runtime ready");
            require(contains(snapshot(get), "\"execution_path\":\"DX12 Transport\"") && output_written(),
                "The warm-up frames are upscaled by the private D3D12 SR");
            bool active{};
            std::uint64_t active_after{};
            while (!active && GetTickCount64() - started < 4000U) {
                frame(focus, true);
                active = contains(snapshot(get), "\"nr\":\"Active\"") && nr_evaluates() > nr_evaluates0;
                active_after = GetTickCount64() - started;
            }
            require(active && active_after >= 600U && log_count("DLSS 5 warm-up over") == 1U,
                "DLSS 5 starts after the warm-up");
            require(counter(core, "CheekyFakeCreates") == creates0, "DCS's own feature never needed");
            require(ngx_succeeded(release(second)) && ngx_succeeded(release(focus)) &&
                counter(core, "CheekyFakeReleases") == releases0, "Release without any NGX release");
        } else if (scenario == 4) {
            // DCS Control: the transport rejects frames of an accepted deferred focus view (slot timeout, private
            // device or shared texture creation failing under VRAM pressure, a sync failure); here the private
            // SR evaluation fails. DCS's own feature would never be freed again, so only a lasting failure creates it.
            publish_frame(1);
            NgxHandle* focus{};
            require(ngx_succeeded(create(context, 1, &parameters, &focus)) && focus, "Deferred focus create");
            bool active{};
            for (unsigned i = 0; i < 100 && !active; ++i) {
                frame(focus, true);
                active = contains(snapshot(get), "\"execution_path\":\"DX12 Transport\"");
            }
            require(active, "The focus view runs on the transport");
            const auto core_evaluates0 = counter(core, "CheekyFakeEvaluates");
            const auto fail_next = proc<void(*)(unsigned)>(ngx, "CheekyFakeFailNextEvaluations");
            const auto fail_all = proc<void(*)(bool)>(ngx, "CheekyFakeFailEvaluations");
            const auto never_created = [&] {
                return counter(core, "CheekyFakeCreates") == creates0 && counter(core, "CheekyFakeEvaluates") == core_evaluates0 &&
                    log_count("DCS deferred DX11 DLSS materialized") == 0U;
            };
            const auto held_frame = [&] {
                dcs_clear(device, context, output, sentinel);
                frame(focus, true);
                return dcs_pixel_is(dcs_read_pixel(device, context, output, 128U, 128U), scene) &&
                    dcs_pixel_is(dcs_read_pixel(device, context, output, 0U, 0U), scene);
            };
            // 1. Three failing frames: each held with a bilinear upscale of DCS's render; then the transport resumes.
            fail_next(3U);
            for (unsigned i = 0; i < 3; ++i) require(held_frame(), "A failed transport frame is held with the upscaled render");
            require(log_count("reason=transport-failed") >= 1U && never_created(), "Brief transport failures never create DCS's own feature");
            dcs_clear(device, context, output, sentinel);
            frame(focus, true);
            require(output_written() && contains(snapshot(get), "\"execution_path\":\"DX12 Transport\""),
                "The transport resumes on the next frame");
            // 2. Failures separated by working frames never add up: a transported frame ends the run.
            const auto started = GetTickCount64();
            fail_next(1U);
            require(held_frame(), "First isolated failure held");
            while (GetTickCount64() - started <= 3300U) { frame(focus, true); Sleep(15); }
            fail_next(1U);
            require(held_frame(), "A failure more than the hold bound after the previous one is held too");
            require(never_created() && log_count("transport-failure-timeout") == 0U,
                "Only consecutive failures count towards the bound");
            // 3. DLSS 5 off (private SR without NR): a failing frame is held the same way.
            require(command(attachment, "1\n44\nset_session\nNrEnabled=0"), "DLSS 5 key: off");
            for (unsigned i = 0; i < 2; ++i) frame(focus, true);
            const auto unavailable = log_count("private D3D12 SR unavailable");
            fail_next(2U);
            for (unsigned i = 0; i < 2; ++i) require(held_frame(), "DLSS 5 off: a failed private SR frame is held");
            require(log_count("private D3D12 SR unavailable") == unavailable + 2U && never_created(),
                "DLSS 5 off: brief failures never create DCS's own feature");
            dcs_clear(device, context, output, sentinel);
            frame(focus, true);
            require(output_written() && log_count("reason=dlss5-off") >= 1U, "DLSS 5 off: the private SR resumes");
            require(command(attachment, "1\n45\nset_session\nNrEnabled=1"), "DLSS 5 key: on");
            // 4. A lasting failure: held for the bound, then DCS's own feature (the genuine fallback).
            fail_all(true);
            const auto failing_since = GetTickCount64();
            std::uint64_t materialized_after{};
            while (!materialized_after && GetTickCount64() - failing_since < 8000U) {
                publish_frame(1);
                static_cast<void>(evaluate(context, focus, &parameters, nullptr)); // DCS's own feature fails here too.
                context->Flush();
                if (counter(core, "CheekyFakeCreates") != creates0) materialized_after = GetTickCount64() - failing_since;
                else Sleep(20);
            }
            fail_all(false);
            require(materialized_after >= 2900U && counter(core, "CheekyFakeCreates") == creates0 + 1U &&
                log_count("reason=transport-failure-timeout") == 1U,
                "A transport failing for longer than the bound creates DCS's own feature once");
            const auto status_calls0 = counter(core, "CheekyFakeStatusCalls"); // audit 2026-12-08 (gaps)
            require(ngx_succeeded(release(focus)) && counter(core, "CheekyFakeReleases") == releases0 + 1U,
                "The materialized feature is released with the handle");
            // Cheeky's own call into the core's ReleaseFeature (the materialized feature) passes a status of its own
            // in rdx and null r8 and r9, not what the game's call left there; the fixture core writes through rdx.
            require(counter(core, "CheekyFakeStatusCalls") == status_calls0 + 1U,
                "Cheeky's own core ReleaseFeature call passes its own status pointer and null r8 and r9");
        } else {
            // DLSS 5 off since the start, turned on by DCS Control's write to the INI, then off and on with its key.
            publish_frame(true);
            NgxHandle* focus{};
            require(ngx_succeeded(create(context, 1, &parameters, &focus)) && focus, "Deferred focus create");
            diverge_bag();
            const auto nr_evaluates_start = nr_evaluates();
            dcs_clear(device, context, output, sentinel);
            for (unsigned i = 0; i < 8; ++i) frame(focus, true);
            require(output_written() && nr_evaluates() == nr_evaluates_start && log_count("reason=dlss5-off") >= 1U &&
                counter(core, "CheekyFakeCreates") == creates0, "Started off: the private SR alone, no DLSS 5 work");
            {
                const auto ini_path = log_path.parent_path() / "CheekyFoveatedDLSS.ini";
                const auto read = [&] {
                    std::ifstream ini(ini_path, std::ios::binary);
                    return std::string{std::istreambuf_iterator<char>(ini), {}};
                };
                std::error_code error;
                const auto stamp = std::filesystem::last_write_time(ini_path, error);
                require(command(attachment, "1\n46\nsave"), "Save the settings DLSS 5 is off in");
                for (unsigned i = 0; i < 300 && std::filesystem::last_write_time(ini_path, error) == stamp; ++i) Sleep(10);
                Sleep(100);
                auto text = read();
                const auto line = text.find("\nNrEnabled=");
                require(line != text.npos && text.compare(line + 11, 1, "0") == 0, "The INI has DLSS 5 off");
                text.replace(line + 11, 1, "1");
                std::ofstream(ini_path, std::ios::binary) << text;
                for (unsigned i = 0; i < 300 && log_count("DCS Control turned DLSS 5 on") == 0U; ++i) { frame(focus, true); Sleep(10); }
                require(log_count("DCS Control turned DLSS 5 on") == 1U, "DCS Control turns DLSS 5 on in flight");
            }
            bool active{};
            for (unsigned i = 0; i < 100 && !active; ++i) {
                frame(focus, true);
                active = contains(snapshot(get), "\"nr\":\"Active\"");
            }
            for (unsigned i = 0; i < 4; ++i) frame(focus, true);
            require(active, "DLSS 5 active on the focus view");
            const auto with_nr = allocations();
            const auto core_evaluates0 = counter(core, "CheekyFakeEvaluates");
            require(command(attachment, "1\n41\nset_session\nNrEnabled=0"), "DLSS 5 key: off");
            {
                // The session-only key never reaches the INI, whatever saves the settings while it is off.
                const auto ini_path = log_path.parent_path() / "CheekyFoveatedDLSS.ini";
                const auto saved_nr = [&] {
                    std::ifstream ini(ini_path);
                    for (std::string line; std::getline(ini, line);)
                        if (line.rfind("NrEnabled=", 0) == 0) return line.substr(10);
                    return std::string{};
                };
                const auto written = [&] {
                    std::error_code error;
                    return std::filesystem::last_write_time(ini_path, error);
                };
                const auto stamp = written();
                require(command(attachment, "1\n43\nsave"), "Save while DLSS 5 is off for the session");
                for (unsigned i = 0; i < 300 && written() == stamp; ++i) Sleep(10);
                Sleep(100);
                require(written() != stamp && (saved_nr() == "1" || saved_nr() == "true"),
                    "A save while the DLSS 5 key has it off keeps the persisted NrEnabled");
                require(contains(snapshot(get), "\"NrEnabled\":false"), "...while the session keeps DLSS 5 off");
            }
            const auto nr_evaluates_off = nr_evaluates();
            const auto snippet_evaluates_off = counter(ngx, "CheekyFakeEvaluates");
            dcs_clear(device, context, output, sentinel);
            for (unsigned i = 0; i < 8; ++i) frame(focus, true);
            require(counter(core, "CheekyFakeCreates") == creates0 && counter(core, "CheekyFakeEvaluates") == core_evaluates0 &&
                log_count("DCS deferred DX11 DLSS materialized") == 0U, "DLSS 5 off never creates or evaluates DCS's own feature");
            require(log_count("reason=dlss5-off") >= 1U && contains(snapshot(get), "\"execution_path\":\"DX12 Transport\""),
                "DLSS 5 off keeps the private D3D12 SR");
            require(counter(ngx, "CheekyFakeEvaluates") >= snippet_evaluates_off + 8U && nr_evaluates() == nr_evaluates_off,
                "Private SR every frame, no NR, while DLSS 5 is off");
            require(output_written() && allocations() == with_nr, "Valid output from the same transport textures");
            require(private_mirrors_creation(), "DLSS 5 off: the private SR keeps DCS's creation-time quality and preset");
            // A feature DCS creates while DLSS 5 is off (mission restart) is still deferred.
            NgxHandle* later{};
            const auto deferred_creates = log_count("DCS deferred DX11 DLSS create");
            require(ngx_succeeded(create(context, 1, &parameters, &later)) && later &&
                log_count("DCS deferred DX11 DLSS create") == deferred_creates + 1U &&
                counter(core, "CheekyFakeCreates") == creates0, "Creation with DLSS 5 off is deferred too");
            // Two focus views on the private SR, frame after frame: the second adopts the first's
            // transport textures (same role, size, format) and both keep producing their output.
            const auto shared_before = log_count("shared with view=");
            const auto allocations_before = allocations();
            for (unsigned i = 0; i < 4; ++i) {
                dcs_clear(device, context, output, sentinel);
                frame(later, true);
                require(output_written(), "The second focus view writes its output");
                dcs_clear(device, context, output, sentinel);
                frame(focus, true);
                require(output_written(), "The first focus view still writes its output");
            }
            require(log_count("shared with view=") >= shared_before + 3U && allocations() == allocations_before,
                "The second focus view shares the first's transport textures instead of allocating its own");
            require(command(attachment, "1\n42\nset_session\nNrEnabled=1"), "DLSS 5 key: on");
            for (unsigned i = 0; i < 6; ++i) frame(focus, true);
            require(nr_evaluates() >= nr_evaluates_off + 6U && contains(snapshot(get), "\"nr\":\"Active\"") &&
                allocations() == with_nr, "DLSS 5 resumes on the same textures");
            // DLSS 5 on both focus views: the second shares the first's DLSS-NR intermediates.
            const auto nr_shared_before = log_count("shared between views");
            for (unsigned i = 0; i < 6; ++i) { frame(later, true); frame(focus, true); }
            require(log_count("shared between views") > nr_shared_before && output_written(),
                "The second focus view shares the first's DLSS-NR intermediates");
            require(ngx_succeeded(release(later)) && counter(core, "CheekyFakeReleases") == releases0,
                "Release of the second focus view");
            require(ngx_succeeded(release(focus)) && counter(core, "CheekyFakeReleases") == releases0 &&
                counter(core, "CheekyFakeCreates") == creates0, "The focus view never created DCS's own feature");
        }
        context->Flush();
        return;
    }

    // 1. Creation is deferred: neither the core nor the snippet allocates a feature.
    NgxHandle* never_used{};
    require(ngx_succeeded(create(context, 1, &parameters, &never_used)) && never_used, "Deferred create returns a handle");
    require(counter(core, "CheekyFakeCreates") == creates0 && counter(ngx, "CheekyFakeCreates") == snippet_creates0,
        "Deferred create allocates no NGX feature");
    require(log_count("DCS deferred DX11 DLSS create") == 1U, "Deferred create is logged");
    // 2. A never-evaluated feature releases nothing in NGX.
    require(ngx_succeeded(release(never_used)), "Release of a never-created feature succeeds");
    require(counter(core, "CheekyFakeReleases") == releases0, "Never-created feature makes no NGX release");
    require(log_count("FEATURE_RELEASE route=D3D11-core") == 1U && log_count("deferred=1") >= 1U,
        "Release of the deferred handle is in the feature ledger");

    // 3. No Quad Views layout at all (no OpenXR layer): a bounded bilinear hold,
    //    then DCS's own feature, created with the creation-time values.
    NgxHandle* handle{};
    require(ngx_succeeded(create(context, 1, &parameters, &handle)) && handle, "Second deferred create");
    parameters.Set("PerfQualityValue", 0); // DCS reuses one bag; evaluation values differ from creation.
    dcs_clear(device, context, output, sentinel);
    const auto held_started = GetTickCount64();
    const auto hold_evaluates0 = counter(core, "CheekyFakeEvaluates");
    require(ngx_succeeded(evaluate(context, handle, &parameters, nullptr)), "Held frame without a layout");
    require(counter(core, "CheekyFakeCreates") == creates0 && counter(core, "CheekyFakeEvaluates") == hold_evaluates0 &&
        log_count("held with a bilinear upscale") == 1U, "No layout yet: a bilinear hold, no NGX feature");
    require(dcs_pixel_is(dcs_read_pixel(device, context, output, 128U, 128U), scene) &&
        dcs_pixel_is(dcs_read_pixel(device, context, output, 0U, 0U), scene) &&
        dcs_pixel_is(dcs_read_pixel(device, context, output, 255U, 255U), scene), "The held frame is the upscaled render");
    while (GetTickCount64() - held_started <= 3100U) Sleep(50);
    const auto core_evaluates0 = counter(core, "CheekyFakeEvaluates");
    require(ngx_succeeded(evaluate(context, handle, &parameters, nullptr)), "Fallback evaluation of the deferred feature");
    require(counter(core, "CheekyFakeCreates") == creates0 + 1U && counter(ngx, "CheekyFakeCreates") == snippet_creates0 + 1U,
        "Fallback materializes exactly one real feature");
    require(log_count("reason=layout-unknown-timeout") == 1U, "The bounded hold ends in DCS's own feature");
    require(counter(core, "CheekyFakeEvaluates") == core_evaluates0 + 1U, "Fallback evaluates the real feature once");
    require(dcs_created_quality == 2U, "Real feature created with the creation-time PerfQualityValue");
    int evaluation_quality{-1};
    require(ngx_succeeded(parameters.Get("PerfQualityValue", &evaluation_quality)) && evaluation_quality == 0,
        "Evaluation parameters restored after materialization");
    require(log_count("DCS deferred DX11 DLSS materialized") == 1U, "Materialization is logged");
    for (unsigned i = 0; i < 3; ++i) require(ngx_succeeded(evaluate(context, handle, &parameters, nullptr)), "Fallback frames");
    require(counter(core, "CheekyFakeCreates") == creates0 + 1U && counter(core, "CheekyFakeEvaluates") == core_evaluates0 + 4U,
        "Later fallbacks reuse the real feature");

    // 4. A focus view the transport owns from its first frame never creates DCS's
    //    own feature: no NGX create, evaluate or release for its whole lifetime.
    NgxHandle* transported{};
    require(ngx_succeeded(create(context, 1, &parameters, &transported)) && transported, "Third deferred create");
    SetEnvironmentVariableW(L"DCSVR_QUAD_FOCUS", nullptr); // Gate open (no Quad Views proof needed).
    const auto transport_core_evaluates = counter(core, "CheekyFakeEvaluates");
    bool transport{};
    for (unsigned frame = 0; frame < 100 && !transport; ++frame) {
        require(ngx_succeeded(evaluate(context, transported, &parameters, nullptr)), "Transport frame");
        context->Flush();
        transport = contains(snapshot(get), "\"execution_path\":\"DX12 Transport\"") && contains(snapshot(get), "\"nr\":\"Active\"");
        if (!transport) Sleep(25);
    }
    for (unsigned frame = 0; frame < 6; ++frame)
        require(ngx_succeeded(evaluate(context, transported, &parameters, nullptr)), "Steady transport frame");
    context->Flush();
    if (!transport) puts(snapshot(get).c_str());
    require(transport, "Deferred handle runs NR before upscaling on the transport");
    require(counter(core, "CheekyFakeEvaluates") == transport_core_evaluates && counter(core, "CheekyFakeCreates") == creates0 + 1U,
        "Transport frames neither create nor evaluate the game's feature");
    require(ngx_succeeded(release(transported)) && counter(core, "CheekyFakeReleases") == releases0,
        "A transport-only deferred feature is released without any NGX release");
    // The materialized feature keeps its real feature through transport frames (NGX would pool, not return, its VRAM).
    for (unsigned frame = 0; frame < 6; ++frame)
        require(ngx_succeeded(evaluate(context, handle, &parameters, nullptr)), "Transport frame of the materialized handle");
    context->Flush();
    require(counter(core, "CheekyFakeEvaluates") == transport_core_evaluates && counter(core, "CheekyFakeReleases") == releases0,
        "Transport frames neither evaluate nor release a materialized game feature");

    // 5. A later fallback reuses it; the game's release then releases it exactly once.
    SetEnvironmentVariableW(L"DCSVR_QUAD_FOCUS", L"1");
    require(ngx_succeeded(evaluate(context, handle, &parameters, nullptr)), "Fallback after the transport stretch");
    require(counter(core, "CheekyFakeCreates") == creates0 + 1U && counter(core, "CheekyFakeEvaluates") == transport_core_evaluates + 1U,
        "Fallback after transport frames reuses the real feature");
    require(ngx_succeeded(release(handle)), "Release materialized deferred feature");
    require(counter(core, "CheekyFakeReleases") == releases0 + 1U, "Game release frees the real feature exactly once");
    require(log_count("DCS deferred DX11 DLSS first evaluation") == 1U, "First evaluation of the real feature is logged with VRAM");
    require(log_count("FEATURE_VRAM first-evaluation") >= 2U, "First evaluations of game features are logged with VRAM");
    require(log_count("FEATURE_RELEASE route=D3D11-core") == 3U, "Every deferred release is in the feature ledger");
    context->Flush();
}
