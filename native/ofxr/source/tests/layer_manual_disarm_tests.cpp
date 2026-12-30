#define main existing_call_chain_main
#include "layer_call_chain.cpp"
#undef main
#include "xrfg/implicit_layer.hpp"
#include "xrfg/provider_api.hpp" // DCS Control (0066): the control snapshot
#include <filesystem>

// Read the runtime-facing D3D11 textures, after publication/retirement, not the
// D3D12 staging output or the independently submitted FPS quad.
std::array<std::size_t, 2> marker_pixels(
    const std::array<ComPtr<ID3D11Texture2D>, 3>& images) {
    std::array<std::size_t, 2> counts{};
    for (const auto& image : images) {
        D3D11_TEXTURE2D_DESC source{}; image->GetDesc(&source);
        auto desc = source;
        desc.ArraySize = desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.Usage = D3D11_USAGE_STAGING; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        desc.BindFlags = desc.MiscFlags = 0;
        ComPtr<ID3D11Texture2D> readback;
        if (FAILED(g_d3d11_device->CreateTexture2D(&desc, nullptr, &readback)))
            throw std::runtime_error("create marker readback");
        for (UINT eye = 0; eye < 2; ++eye) {
            g_d3d11_context->CopySubresourceRegion(readback.Get(), 0, 0, 0, 0,
                image.Get(), D3D11CalcSubresource(0, eye, source.MipLevels), nullptr);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(g_d3d11_context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
                throw std::runtime_error("map marker readback");
            for (UINT y = 0; y < desc.Height; ++y) for (UINT x = 0; x < desc.Width; ++x) {
                const auto* p = static_cast<const unsigned char*>(mapped.pData) + y * mapped.RowPitch + x * 4;
                if (p[0] >= 190 && p[0] <= 192 && p[1] == 0 && p[2] == 255 && p[3] == 255) ++counts[eye];
            }
            g_d3d11_context->Unmap(readback.Get(), 0);
        }
    }
    return counts;
}

// The new file over the old one. The layer's watcher may have that open for its
// read: tried again for a second.
bool replace_file(const std::filesystem::path& temporary, const std::filesystem::path& target) {
    for (int attempt = 0; attempt < 50; ++attempt) {
        if (MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE) return true;
        Sleep(20);
    }
    return false;
}

// The same for taking the file away.
bool remove_file(const std::filesystem::path& target) {
    for (int attempt = 0; attempt < 50; ++attempt) {
        if (DeleteFileW(target.c_str()) != FALSE) return true;
        Sleep(20);
    }
    return false;
}

int main(int argc, char** argv) {
    if (argc != 3 && argc != 4) return 1;
    const std::string mode = argv[2];
    // DCS Control (0066): "live-ini" rewrites ofxr_bridge.ini's optical flow
    // keys (and the start-only backend) while generation runs, then disarms
    // as the other modes do.
    const bool live_ini = argc == 4 && std::string(argv[3]) == "live-ini";
    const std::string marker_mode = argc == 4 && !live_ini ? argv[3] : "";
    if (!marker_mode.empty() && (mode != "d3d11" ||
        (marker_mode != "on" && marker_mode != "off" && marker_mode != "hidden"))) return 1;
    g_flight_simulator_mode = mode == "flight";
    g_steamvr_runtime_mode = g_steamvr_presenter_mode = mode == "steamvr";
    g_d3d11_interop_mode = mode == "d3d11";
    g_unused_swapchain_mode = live_ini; // DCS Control (0123)
    g_test_application_thread_id = GetCurrentThreadId();
    const auto root = std::filesystem::temp_directory_path() /
        (L"ofxr-disarm-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    const auto manifest = root / L"XR_APILAYER_XRFrameBridge_manual-1-1.json";
    HMODULE module = nullptr;
    HANDLE signal = nullptr;
    XrInstance instance = XR_NULL_HANDLE;
    XrSession session = XR_NULL_HANDLE;
    XrSwapchain swapchain = XR_NULL_HANDLE;
    PFN_xrEndSession end_session = nullptr;
    PFN_xrDestroySession destroy_session = nullptr;
    PFN_xrDestroySwapchain destroy_swapchain = nullptr;
    PFN_xrDestroyInstance destroy_instance = nullptr;
    const auto require = [](bool value, const char* message) {
        if (!value) throw std::runtime_error(message);
    };
    int result = 1;
    try {
        std::filesystem::create_directories(root);
        const auto dll = root / L"OptiScaler.dll";
        std::filesystem::copy_file(argv[1], dll);
        signal = xrfg::implicit_layer::create_arm_signal(manifest);
        require(signal != nullptr, "create isolated arm signal");
        const auto control = xrfg::implicit_layer::arm_signal_name(manifest);
        std::string ascii_control;
        for (const wchar_t c : control) ascii_control.push_back(static_cast<char>(c));
        {
            std::ofstream ini(root / L"ofxr_bridge.ini");
            ini << "[ofxr]\nbackend=fidelityfx\n" << (live_ini ? "smooth_cursor=1\n" : "") // 0269
                << "control_event=" << ascii_control
                << "\n[diagnostics]\nlogging_enabled=" << (marker_mode == "on" || marker_mode == "hidden" || live_ini ? 1 : 0)
                << "\n[overlay]\nposition=" << (!marker_mode.empty() && marker_mode != "hidden" ? "upper_right" : "off") << '\n';
        }
        require(g_d3d11_interop_mode ? initialize_d3d11() : initialize_d3d12(), "initialize GPU fixture");
        if (!marker_mode.empty()) {
            // Deterministic black images: no uninitialized texture can look like
            // a marker, including private slots the fake runtime never acquires.
            for (const auto* images : {&g_d3d11_application_swapchain_images,
                    &g_d3d11_current_swapchain_images, &g_d3d11_current_swapchain_b_images,
                    &g_d3d11_synthetic_swapchain_images, &g_d3d11_synthetic_swapchain_b_images}) {
                for (const auto& image : *images) {
                    D3D11_RENDER_TARGET_VIEW_DESC rtv{};
                    rtv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                    rtv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
                    rtv.Texture2DArray.ArraySize = 2;
                    ComPtr<ID3D11RenderTargetView> target;
                    require(SUCCEEDED(g_d3d11_device->CreateRenderTargetView(image.Get(), &rtv, &target)), "initialize marker target");
                    constexpr float black[4]{0, 0, 0, 1};
                    g_d3d11_context->ClearRenderTargetView(target.Get(), black);
                }
            }
            require(wait_for_queue_idle(), "initialize marker pixels");
        }
        module = LoadLibraryW(dll.c_str());
        require(module != nullptr, "load exact candidate DLL");
        if (live_ini) {
            // DCS Control (0157): before any session there is no live watcher:
            // the frame multiplier's poll reads the file itself (bit 3), and
            // takes its values from it (found, triple, adaptive).
            using MultiplierPoll = int (*)();
            const auto poll =
                reinterpret_cast<MultiplierPoll>(GetProcAddress(module, "OFXR_FrameMultiplierPollV1"));
            require(poll != nullptr, "frame multiplier poll export (0157)");
            std::string start_ini;
            {
                std::ifstream in(root / L"ofxr_bridge.ini", std::ios::binary);
                start_ini.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            }
            {
                std::ofstream(root / L"ofxr_bridge.ini", std::ios::binary | std::ios::trunc)
                    << "[ofxr]\ntriple_frame_gen=1\nadaptive_frame_gen=1\n";
            }
            require(poll() == (1 | 2 | 4 | 8), "multiplier poll: no watcher, the file's values (0157)");
            { std::ofstream(root / L"ofxr_bridge.ini", std::ios::binary | std::ios::trunc) << start_ini; }
            require(poll() == (1 | 8), "multiplier poll: no watcher, the start file (0157)");
            // DCS Control (0216): the same before any watcher: the submission
            // trace's switch is looked at in the file (bit 1), off here; on
            // with the ini key, and on with the flag file.
            using TraceWanted = int (*)();
            const auto trace_wanted =
                reinterpret_cast<TraceWanted>(GetProcAddress(module, "OFXR_SubmissionTraceWantedV1"));
            require(trace_wanted != nullptr, "submission trace switch export (0216)");
            require(trace_wanted() == 2, "trace switch: no watcher, the file says off (0216)");
            {
                std::ofstream(root / L"ofxr_bridge.ini", std::ios::binary | std::ios::trunc)
                    << "[ofxr]\ndev_submission_trace=1\n";
            }
            require(trace_wanted() == 3, "trace switch: no watcher, the ini key says on (0216)");
            { std::ofstream(root / L"ofxr_bridge.ini", std::ios::binary | std::ios::trunc) << start_ini; }
            { std::ofstream(root / L"ofxr_submission_trace.flag", std::ios::binary | std::ios::trunc) << "x"; }
            require(trace_wanted() == 3, "trace switch: no watcher, the flag file says on (0216)");
            require(DeleteFileW((root / L"ofxr_submission_trace.flag").c_str()) != FALSE, "remove the trace flag");
            require(trace_wanted() == 2, "trace switch: no watcher, flag removed (0216)");
        }
        const auto negotiate = reinterpret_cast<PFN_xrNegotiateLoaderApiLayerInterface>(
            GetProcAddress(module, "xrNegotiateLoaderApiLayerInterface"));
        require(negotiate != nullptr, "negotiation export");
        XrNegotiateLoaderInfo loader{};
        loader.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
        loader.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
        loader.structSize = sizeof(loader);
        loader.minInterfaceVersion = 1;
        loader.maxInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
        loader.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
        loader.maxApiVersion = XR_CURRENT_API_VERSION;
        XrNegotiateApiLayerRequest request{};
        request.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST;
        request.structVersion = XR_API_LAYER_INFO_STRUCT_VERSION;
        request.structSize = sizeof(request);
        require(XR_SUCCEEDED(negotiate(&loader, kLayerName, &request)), "negotiate");
        XrApiLayerNextInfo next{};
        next.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO;
        next.structVersion = XR_API_LAYER_NEXT_INFO_STRUCT_VERSION;
        next.structSize = sizeof(next);
        strcpy_s(next.layerName, kLayerName);
        next.nextGetInstanceProcAddr = fake_get_instance_proc_addr;
        next.nextCreateApiLayerInstance = fake_create_api_layer_instance;
        XrApiLayerCreateInfo layer{};
        layer.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO;
        layer.structVersion = XR_API_LAYER_CREATE_INFO_STRUCT_VERSION;
        layer.structSize = sizeof(layer);
        layer.nextInfo = &next;
        XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
        info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
        require(XR_SUCCEEDED(request.createApiLayerInstance(&info, &layer, &instance)), "create instance");
        const auto get = request.getInstanceProcAddr;
        const auto create_session = get_layer_function<PFN_xrCreateSession>(get, "xrCreateSession");
        const auto begin_session = get_layer_function<PFN_xrBeginSession>(get, "xrBeginSession");
        end_session = get_layer_function<PFN_xrEndSession>(get, "xrEndSession");
        destroy_session = get_layer_function<PFN_xrDestroySession>(get, "xrDestroySession");
        destroy_instance = get_layer_function<PFN_xrDestroyInstance>(get, "xrDestroyInstance");
        const auto create_swapchain = get_layer_function<PFN_xrCreateSwapchain>(get, "xrCreateSwapchain");
        destroy_swapchain = get_layer_function<PFN_xrDestroySwapchain>(get, "xrDestroySwapchain");
        const auto enumerate = get_layer_function<PFN_xrEnumerateSwapchainImages>(get, "xrEnumerateSwapchainImages");
        const auto acquire = get_layer_function<PFN_xrAcquireSwapchainImage>(get, "xrAcquireSwapchainImage");
        const auto wait_image = get_layer_function<PFN_xrWaitSwapchainImage>(get, "xrWaitSwapchainImage");
        const auto release_image = get_layer_function<PFN_xrReleaseSwapchainImage>(get, "xrReleaseSwapchainImage");
        const auto wait = get_layer_function<PFN_xrWaitFrame>(get, "xrWaitFrame");
        const auto begin = get_layer_function<PFN_xrBeginFrame>(get, "xrBeginFrame");
        const auto end = get_layer_function<PFN_xrEndFrame>(get, "xrEndFrame");
        require(create_session && begin_session && create_swapchain && enumerate && acquire && wait_image && release_image && wait && begin && end,
            "frame functions");
        XrGraphicsBindingD3D12KHR binding12{XR_TYPE_GRAPHICS_BINDING_D3D12_KHR};
        binding12.device = g_device.Get(); binding12.queue = g_queue.Get();
        XrGraphicsBindingD3D11KHR binding11{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
        binding11.device = g_d3d11_device.Get();
        XrSessionCreateInfo session_info{XR_TYPE_SESSION_CREATE_INFO};
        session_info.systemId = 1;
        session_info.next = g_d3d11_interop_mode ? static_cast<void*>(&binding11) : static_cast<void*>(&binding12);
        require(XR_SUCCEEDED(create_session(instance, &session_info, &session)), "create session");
        XrSessionBeginInfo begin_info{XR_TYPE_SESSION_BEGIN_INFO};
        begin_info.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        require(XR_SUCCEEDED(begin_session(session, &begin_info)), "begin session");
        XrSwapchainCreateInfo sc{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        sc.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        sc.format = DXGI_FORMAT_R8G8B8A8_UNORM; sc.sampleCount = 1;
        sc.width = sc.height = 4; sc.faceCount = 1; sc.arraySize = 2; sc.mipCount = 1;
        require(XR_SUCCEEDED(create_swapchain(session, &sc, &swapchain)), "create swapchain");
        std::array<XrSwapchainImageD3D12KHR, 3> images12{};
        std::array<XrSwapchainImageD3D11KHR, 3> images11{};
        for (auto& image : images12) image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR;
        for (auto& image : images11) image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR;
        uint32_t count{};
        require(XR_SUCCEEDED(enumerate(swapchain, 3, &count, g_d3d11_interop_mode
            ? reinterpret_cast<XrSwapchainImageBaseHeader*>(images11.data())
            : reinterpret_cast<XrSwapchainImageBaseHeader*>(images12.data()))), "enumerate images");
        // DCS Control (0123): with live-ini, a second colour swapchain made
        // and enumerated as DCS makes its early ones, and never named by a
        // projection layer: the live change below must not arm it.
        XrSwapchain unused_swapchain = XR_NULL_HANDLE;
        if (live_ini) {
            XrSwapchainCreateInfo unused_info = sc;
            unused_info.width = unused_info.height = 6;
            require(XR_SUCCEEDED(create_swapchain(session, &unused_info, &unused_swapchain)) &&
                    unused_swapchain == g_application_unused_swapchain,
                "create the unused swapchain");
            uint32_t unused_count{};
            require(XR_SUCCEEDED(enumerate(unused_swapchain, 3, &unused_count, g_d3d11_interop_mode
                ? reinterpret_cast<XrSwapchainImageBaseHeader*>(images11.data())
                : reinterpret_cast<XrSwapchainImageBaseHeader*>(images12.data()))), "enumerate the unused swapchain");
        }
        const auto capture = [&] {
            XrSwapchainImageAcquireInfo a{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
            XrSwapchainImageWaitInfo w{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; w.timeout = XR_INFINITE_DURATION;
            XrSwapchainImageReleaseInfo r{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO}; uint32_t index{};
            require(XR_SUCCEEDED(acquire(swapchain, &a, &index)) && XR_SUCCEEDED(wait_image(swapchain, &w)) &&
                XR_SUCCEEDED(release_image(swapchain, &r)), "capture/release image");
        };
        const auto submit = [&](XrTime time) {
            std::array<XrCompositionLayerProjectionView, 2> views{};
            for (uint32_t i = 0; i < 2; ++i) {
                const auto view = fake_submitted_view_for_time(time, i);
                views[i].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
                views[i].pose = view.pose; views[i].fov = view.fov;
                views[i].subImage.swapchain = swapchain;
                views[i].subImage.imageRect.extent = {4, 4}; views[i].subImage.imageArrayIndex = i;
            }
            XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
            projection.space = g_space; projection.viewCount = 2; projection.views = views.data();
            const auto* base = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection);
            XrFrameEndInfo e{XR_TYPE_FRAME_END_INFO};
            e.displayTime = time; e.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            e.layerCount = 1; e.layers = &base;
            // The layer runs its inline second cycle from inside this call;
            // the fake runtime throttles that wait and not the application's.
            g_application_in_end_frame.store(true, std::memory_order_release);
            const XrResult end_result = end(session, &e);
            g_application_in_end_frame.store(false, std::memory_order_release);
            require(XR_SUCCEEDED(end_result), "end frame");
        };
        XrFrameState current{XR_TYPE_FRAME_STATE};
        require(XR_SUCCEEDED(wait(session, nullptr, &current)), "first wait");
        // One more warm-up frame than the promotion needs on its own: the frame
        // that arms generation passes through, so the first pair - and the
        // throttled inline cycle the promotion counts - is one frame later.
        for (int i = 0; i < 9; ++i) {
            require(XR_SUCCEEDED(begin(session, nullptr)), "warmup begin");
            capture();
            XrFrameState next_frame{XR_TYPE_FRAME_STATE};
            if (g_flight_simulator_mode) require(XR_SUCCEEDED(wait(session, nullptr, &next_frame)), "overlapping wait");
            submit(current.predictedDisplayTime + (g_flight_simulator_mode ? kFakeDisplayPeriod : 0));
            require(wait_for_queue_idle(), "warmup GPU retirement");
            if (g_flight_simulator_mode) current = next_frame;
            else require(XR_SUCCEEDED(wait(session, nullptr, &current)), "warmup wait");
        }
        require(g_synthetic_release_calls.load() > 0, "generation active before Disarm");
        if (g_steamvr_presenter_mode || g_flight_simulator_mode)
            require(current.predictedDisplayPeriod == kFakeDisplayPeriod * 2, "presenter active before Disarm");
        std::string live_ini_written; // DCS Control (0066)
        if (live_ini) {
            // As DCS Control writes it while DCS runs: a whole new file renamed
            // over the old. The flow keys change, and backend (start-only),
            // which must stay FidelityFX (WARP has no NVIDIA flow anyway).
            using SnapshotFunction = int (*)(OFXR_ControlSnapshotV1*);
            const auto control_snapshot =
                reinterpret_cast<SnapshotFunction>(GetProcAddress(module, "OFXR_GetControlSnapshotV1"));
            require(control_snapshot != nullptr, "control snapshot export");
            OFXR_ControlSnapshotV1 before{};
            require(control_snapshot(&before) != 0, "control snapshot before");
            require(before.desired.preset == 1 && before.desired.scale == 2 && before.desired.backward == 0 &&
                    before.desired.backend == 0 && before.revision == 1,
                "live ini: the start values (medium, 50, one-way, FidelityFX)");
            {
                std::ostringstream text;
                text << "[ofxr]\nbackend=nvidia\nsmooth_cursor=1\ncontrol_event=" << ascii_control
                     << "\nnvidia_preset=fast\nnvidia_input_scale=75\nnvidia_bidirectional=1\n"
                        "nvidia_occlusion_aware=1\ndiag_vram=1\n[diagnostics]\nlogging_enabled=1\n[overlay]\nposition=off\n";
                live_ini_written = text.str();
                const auto temporary = root / L"ofxr_bridge.ini.tmp";
                { std::ofstream(temporary, std::ios::binary | std::ios::trunc) << live_ini_written; }
                require(replace_file(temporary, root / L"ofxr_bridge.ini"), "live ini: replace the ini");
            }
            const auto synthetic_before_live = g_synthetic_release_calls.load();
            // DCS Control (0123): no private swapchain is made by the change.
            const auto creates_before_live = g_create_swapchain_calls.load();
            OFXR_ControlSnapshotV1 after{};
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            bool taken = false;
            while (!taken && std::chrono::steady_clock::now() < deadline) {
                XrFrameState frame{XR_TYPE_FRAME_STATE};
                if (g_flight_simulator_mode) {
                    require(XR_SUCCEEDED(begin(session, nullptr)), "live begin");
                    capture();
                    require(XR_SUCCEEDED(wait(session, nullptr, &frame)), "live overlapping wait");
                    submit(current.predictedDisplayTime + kFakeDisplayPeriod);
                    current = frame;
                } else {
                    require(XR_SUCCEEDED(begin(session, nullptr)), "live begin");
                    capture(); submit(current.predictedDisplayTime);
                    require(XR_SUCCEEDED(wait(session, nullptr, &current)), "live wait");
                }
                require(wait_for_queue_idle(), "live GPU retirement");
                require(control_snapshot(&after) != 0, "control snapshot after");
                // Taken in, and every session applied that revision.
                taken = after.revision > before.revision && after.pending == 0;
            }
            require(taken, "live ini: the flow keys were taken in and applied within 5 s");
            require(after.desired.preset == 2 && after.desired.scale == 1 && after.desired.backward == 1,
                "live ini: fast, 75, bidirectional");
            require(after.desired.backend == 0 && after.desired.enabled == 1, "live ini: backend is start-only");
            require(after.errors == 0 && after.ready == 1, "live ini: the rebuild succeeded, generation on");
            require(after.revision == before.revision + 1, "live ini: one revision for one change");
            // DCS Control (0095): diag_vram taken in live, without a rebuild.
            using LiveDiagVram = int (*)();
            const auto live_diag_vram =
                reinterpret_cast<LiveDiagVram>(GetProcAddress(module, "OFXR_LiveDiagVramV1"));
            require(live_diag_vram != nullptr && live_diag_vram() == 1, "live ini: diag_vram taken in live");
            // DCS Control (0157): the frame multiplier's keys come from the
            // watcher's read of the same file (found, triple and adaptive
            // missing: off), the render thread's poll takes them from there.
            using LiveMultiplier = int (*)();
            const auto live_multiplier =
                reinterpret_cast<LiveMultiplier>(GetProcAddress(module, "OFXR_LiveFrameMultiplierV1"));
            require(live_multiplier != nullptr && live_multiplier() == 1,
                "live ini: the frame multiplier's reading is the watcher's (found, 2X, adaptive off)");
            // The render thread's poll (apply_live_frame_multiplier) takes it
            // from the watcher, not the file (bit 3 clear).
            using MultiplierPoll = int (*)();
            const auto multiplier_poll =
                reinterpret_cast<MultiplierPoll>(GetProcAddress(module, "OFXR_FrameMultiplierPollV1"));
            require(multiplier_poll != nullptr && multiplier_poll() == 1,
                "live ini: the multiplier poll takes the watcher's reading (0157)");
            {
                const auto replace = [&](const std::string& text) {
                    const auto temporary = root / L"ofxr_bridge.ini.tmp";
                    { std::ofstream(temporary, std::ios::binary | std::ios::trunc) << text; }
                    require(replace_file(temporary, root / L"ofxr_bridge.ini"), "live ini: replace the ini (0157)");
                };
                const auto reads = [&](int expected) {
                    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                    while (live_multiplier() != expected && std::chrono::steady_clock::now() < until) {
                        Sleep(20);
                    }
                    return live_multiplier() == expected;
                };
                // A file without [ofxr]: a reading with found off (the poll
                // changes nothing, as after its own read of such a file).
                replace("[diagnostics]\nlogging_enabled=1\n[overlay]\nposition=off\n");
                require(reads(0), "live ini: a file without [ofxr] reads as not found (0157)");
                // Gone: no reading (the poll reads the file itself, as before).
                require(remove_file(root / L"ofxr_bridge.ini"), "live ini: remove the ini");
                require(reads(-1), "live ini: no file, no reading (0157)");
                require(multiplier_poll() == 8,
                    "live ini: no reading, the poll reads the (missing) file itself (0157)");
                // Back as it was: found again, the flow keys unchanged.
                replace(live_ini_written);
                require(reads(1), "live ini: the file back, the reading back (0157)");
                require(multiplier_poll() == 1, "live ini: the poll back on the watcher's reading (0157)");
                // DCS Control (0220): free_cadence (bit 0) and free_cadence_slots
                // (bit 1) as the watcher reads them: the keys missing read 0,
                // each switch of the file is taken, a missing file keeps the
                // last reading, and the file back as it was reads 0 again.
                using LiveFree = int (*)();
                const auto live_free =
                    reinterpret_cast<LiveFree>(GetProcAddress(module, "OFXR_LiveFreeCadenceV1"));
                require(live_free != nullptr, "live ini: the free cadence export (0220)");
                const auto free_reads = [&](int expected) {
                    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                    while (live_free() != expected && std::chrono::steady_clock::now() < until) {
                        Sleep(20);
                    }
                    return live_free() == expected;
                };
                const auto with_free = [&](const char* keys) {
                    std::string text = live_ini_written;
                    const std::string section = "[ofxr]\n";
                    const auto at = text.find(section);
                    require(at != std::string::npos, "live ini: the written ini has [ofxr] (0220)");
                    text.insert(at + section.size(), keys);
                    return text;
                };
                require(free_reads(0), "live ini: no free cadence keys read 0 (0220)");
                replace(with_free("free_cadence=1\nfree_cadence_slots=1\n"));
                require(free_reads(3), "live ini: free cadence with its slots (0220)");
                replace(with_free("free_cadence=1\n"));
                require(free_reads(1), "live ini: free cadence alone (0220)");
                replace(with_free("free_cadence_slots=1\n"));
                require(free_reads(2), "live ini: the slots bit as written, the layer takes it only under free cadence (0220)");
                replace(with_free("free_cadence=0\nfree_cadence_slots=0\n"));
                require(free_reads(0), "live ini: both written 0 read 0 (0220)");
                replace(with_free("free_cadence=1\n"));
                require(free_reads(1), "live ini: free cadence on again (0220)");
                require(remove_file(root / L"ofxr_bridge.ini"), "live ini: remove the ini (0220)");
                Sleep(600);
                require(live_free() == 1, "live ini: a missing file keeps the last reading (0220)");
                replace(live_ini_written);
                require(free_reads(0), "live ini: the file back as it was reads off (0220)");
                // DCS Control (0228, GitHub #68): `[ofxr] native_frame_gen` and
                // the frame generation key (OFXR_FgModeV1: bit 0 Native, bits
                // 8-15 the key's override). The key's choice holds until the
                // app writes one of the three mode keys again.
                {
                    using FgModeRead = int (*)();
                    using FgModeKey = int (*)(int);
                    const auto fg_mode = reinterpret_cast<FgModeRead>(GetProcAddress(module, "OFXR_FgModeV1"));
                    const auto fg_key = reinterpret_cast<FgModeKey>(GetProcAddress(module, "OFXR_FgModeKeyV1"));
                    require(fg_mode != nullptr && fg_key != nullptr, "live ini: the frame generation mode exports (0228)");
                    const auto fg_reads = [&](int expected) {
                        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                        while (fg_mode() != expected && std::chrono::steady_clock::now() < until) {
                            Sleep(20);
                        }
                        return fg_mode() == expected;
                    };
                    require(fg_reads(0), "live ini: no native_frame_gen, no key: generating (0228)");
                    replace(with_free("native_frame_gen=1\n"));
                    require(fg_reads(1), "live ini: native_frame_gen=1 pauses generation (0228)");
                    require(fg_key(2) == 1 && fg_mode() == (2 << 8), "live ini: the key's Auto resumes, overriding the multiplier keys (0228)");
                    require(fg_key(3) == 1 && fg_mode() == (3 << 8), "live ini: the key's 2x (0228)");
                    require(fg_key(1) == 1 && fg_mode() == (1 | (3 << 8)), "live ini: the key's Native keeps the 2x for its resume (0228)");
                    require(fg_key(0) == 0 && fg_key(5) == 0, "live ini: no mode outside 1-4 (0228)");
                    Sleep(600);
                    require(fg_mode() == (1 | (3 << 8)), "live ini: an unchanged file keeps the key's choice (0228)");
                    replace(with_free("native_frame_gen=0\n"));
                    require(fg_reads(0), "live ini: the app's write wins: generating, the override dropped (0228)");
                    require(fg_key(1) == 1 && fg_mode() == 1, "live ini: the key's Native from the app's mode (0228)");
                    replace(live_ini_written);
                    require(fg_reads(1), "live ini: a file whose mode keys did not change keeps the key's Native (0228)");
                    replace(with_free("adaptive_frame_gen=1\n"));
                    require(fg_reads(0), "live ini: a multiplier key written resumes from Native (0228)");
                    replace(live_ini_written);
                    require(fg_reads(0), "live ini: back as it was (0228)");
                }
                // HUD fix: hud_fix, taken in while the game runs, on and back off.
                {
                    const auto hud_fix = reinterpret_cast<int (*)()>(GetProcAddress(module, "OFXR_HudFixV1"));
                    const auto* marker = reinterpret_cast<const char*>(GetProcAddress(module, "OFXR_HudFixContract"));
                    require(hud_fix != nullptr && marker != nullptr &&
                            std::string(marker) == "DCSC-OFXR-HUD-FIX/1", "live ini: the HUD fix exports");
                    const auto hud_reads = [&](int expected) {
                        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                        while (hud_fix() != expected && std::chrono::steady_clock::now() < until) Sleep(20);
                        return hud_fix() == expected;
                    };
                    require(hud_reads(0), "live ini: no hud_fix: off");
                    replace(with_free("hud_fix=1\n"));
                    require(hud_reads(1), "live ini: HUD fix on");
                    replace(live_ini_written);
                    require(hud_reads(0), "live ini: HUD fix back off");
                }
                // DCS Control (0262): presenter_priority, 0 without the key
                // and for a value it does not know.
                {
                    const auto live_priority = reinterpret_cast<int (*)()>(
                        GetProcAddress(module, "OFXR_LivePresenterPriorityV1"));
                    require(live_priority != nullptr, "presenter_priority export (0262)");
                    const auto priority_reads = [&](const char* value, int expected) {
                        std::string text = live_ini_written;
                        if (value != nullptr) {
                            text.insert(text.find("[ofxr]\n") + 7, std::string("presenter_priority=") + value + "\n");
                        }
                        replace(text);
                        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                        while (live_priority() != expected && std::chrono::steady_clock::now() < until) {
                            Sleep(20);
                        }
                        return live_priority() == expected;
                    };
                    require(priority_reads(nullptr, 0), "live ini: presenter_priority is 0 without the key (0262)");
                    require(priority_reads("2", 2), "live ini: presenter_priority=2 (0262)");
                    require(priority_reads("15", 0), "live ini: a presenter_priority it does not know is 0 (0262)");
                    require(priority_reads("1", 1), "live ini: presenter_priority=1 (0262)");
                    require(priority_reads(nullptr, 0), "live ini: the key gone, 0 again (0262)");
                }
                // DCS Control (0237): release_offset_unfit, off without the
                // key, on with 1, off again with it gone.
                {
                    using LiveUnfit = int (*)();
                    const auto live_unfit = reinterpret_cast<LiveUnfit>(
                        GetProcAddress(module, "OFXR_LiveReleaseOffsetUnfitV1"));
                    require(live_unfit != nullptr, "release_offset_unfit export (0237)");
                    const auto unfit_reads = [&](int expected) {
                        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                        while (live_unfit() != expected && std::chrono::steady_clock::now() < until) {
                            Sleep(20);
                        }
                        return live_unfit() == expected;
                    };
                    require(unfit_reads(0), "live ini: release_offset_unfit is off without the key (0237)");
                    std::string with_unfit = live_ini_written;
                    with_unfit.insert(with_unfit.find("[ofxr]\n") + 7, "release_offset_unfit=1\n");
                    replace(with_unfit);
                    require(unfit_reads(1), "live ini: release_offset_unfit=1 reads on (0237)");
                    replace(live_ini_written);
                    require(unfit_reads(0), "live ini: the key gone, off again (0237)");
                }
                // DCS Control (0257): triple_depth_keep, the same way.
                {
                    using LiveKeep = int (*)();
                    const auto live_keep = reinterpret_cast<LiveKeep>(
                        GetProcAddress(module, "OFXR_LiveTripleDepthKeepV1"));
                    require(live_keep != nullptr, "triple_depth_keep export (0257)");
                    const auto keep_reads = [&](int expected) {
                        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                        while (live_keep() != expected && std::chrono::steady_clock::now() < until) {
                            Sleep(20);
                        }
                        return live_keep() == expected;
                    };
                    require(keep_reads(0), "live ini: triple_depth_keep is off without the key (0257)");
                    std::string with_keep = live_ini_written;
                    with_keep.insert(with_keep.find("[ofxr]\n") + 7, "triple_depth_keep=1\n");
                    replace(with_keep);
                    require(keep_reads(1), "live ini: triple_depth_keep=1 reads on (0257)");
                    replace(live_ini_written);
                    require(keep_reads(0), "live ini: the key gone, off again (0257)");
                }
                // DCS Control (0216): the submission trace's switch is the
                // watcher's too: off with this file, on with the ini key,
                // back off, on with the flag file next to the layer, back
                // off; the application's thread takes each from the
                // watcher (bit 1 clear), not from the file system.
                using LiveTrace = int (*)();
                const auto live_trace =
                    reinterpret_cast<LiveTrace>(GetProcAddress(module, "OFXR_LiveSubmissionTraceV1"));
                const auto trace_wanted =
                    reinterpret_cast<LiveTrace>(GetProcAddress(module, "OFXR_SubmissionTraceWantedV1"));
                require(live_trace != nullptr && trace_wanted != nullptr, "trace switch exports (0216)");
                const auto trace_reads = [&](int expected) {
                    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                    while (live_trace() != expected && std::chrono::steady_clock::now() < until) {
                        Sleep(20);
                    }
                    return live_trace() == expected && trace_wanted() == expected;
                };
                require(trace_reads(0), "live ini: the trace switch reads off, from the watcher (0216)");
                std::string with_trace = live_ini_written;
                with_trace.insert(with_trace.find("[ofxr]\n") + 7, "dev_submission_trace=1\n");
                replace(with_trace);
                require(trace_reads(1), "live ini: dev_submission_trace=1 reads on (0216)");
                replace(live_ini_written);
                require(trace_reads(0), "live ini: the key gone, off again (0216)");
                { std::ofstream(root / L"ofxr_submission_trace.flag", std::ios::binary | std::ios::trunc) << "x"; }
                require(trace_reads(1), "live ini: the flag file reads on, ini unchanged (0216)");
                require(DeleteFileW((root / L"ofxr_submission_trace.flag").c_str()) != FALSE, "remove the trace flag");
                require(trace_reads(0), "live ini: the flag file gone, off again (0216)");
            }
            // DCS Control (0123): the live contract DCS Control looks for.
            const auto* contract = reinterpret_cast<const char*>(GetProcAddress(module, "OFXR_LiveFgContract"));
            require(contract != nullptr && std::string(contract) == "DCSC-OFXR-LIVE-FG/2",
                "live ini: the live contract marker");
            for (int i = 0; i < 6; ++i) {
                if (g_flight_simulator_mode) {
                    XrFrameState frame{XR_TYPE_FRAME_STATE};
                    require(XR_SUCCEEDED(begin(session, nullptr)), "rebuilt begin");
                    capture();
                    require(XR_SUCCEEDED(wait(session, nullptr, &frame)), "rebuilt overlapping wait");
                    submit(current.predictedDisplayTime + kFakeDisplayPeriod);
                    current = frame;
                } else {
                    require(XR_SUCCEEDED(begin(session, nullptr)), "rebuilt begin");
                    capture(); submit(current.predictedDisplayTime);
                    require(XR_SUCCEEDED(wait(session, nullptr, &current)), "rebuilt wait");
                }
                require(wait_for_queue_idle(), "rebuilt GPU retirement");
            }
            require(g_synthetic_release_calls.load() > synthetic_before_live, "live ini: synthesis goes on after the rebuild");
            // DCS Control (0283): a quality key alone, off and on again: each
            // reaches the synthesizer without a rebuild (read from the log below).
            for (const bool key_on : {false, true}) {
                std::string text = live_ini_written;
                if (!key_on) text.insert(text.find("[ofxr]\n") + 7, "cockpit_head_mesh=0\n");
                OFXR_ControlSnapshotV1 held{}, now_held{};
                require(control_snapshot(&held) != 0, "control snapshot before the quality key");
                const auto temporary = root / L"ofxr_bridge.ini.tmp";
                { std::ofstream(temporary, std::ios::binary | std::ios::trunc) << text; }
                require(replace_file(temporary, root / L"ofxr_bridge.ini"), "live ini: replace the ini (0283)");
                bool applied = false;
                const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                while (!applied && std::chrono::steady_clock::now() < until) {
                    XrFrameState frame{XR_TYPE_FRAME_STATE};
                    require(XR_SUCCEEDED(begin(session, nullptr)), "quality key begin");
                    capture();
                    if (g_flight_simulator_mode) {
                        require(XR_SUCCEEDED(wait(session, nullptr, &frame)), "quality key overlapping wait");
                        submit(current.predictedDisplayTime + kFakeDisplayPeriod);
                        current = frame;
                    } else {
                        submit(current.predictedDisplayTime);
                        require(XR_SUCCEEDED(wait(session, nullptr, &current)), "quality key wait");
                    }
                    require(wait_for_queue_idle(), "quality key GPU retirement");
                    require(control_snapshot(&now_held) != 0, "control snapshot after the quality key");
                    applied = now_held.revision > held.revision && now_held.pending == 0;
                }
                require(applied && now_held.errors == 0, "live ini: a quality key alone was applied within 5 s (0283)");
            }
            require(g_create_swapchain_calls.load() == creates_before_live,
                "live ini: the live change made no private swapchain (the unused swapchain stays unarmed)");
            std::ifstream read_back(root / L"ofxr_bridge.ini", std::ios::binary);
            const std::string now((std::istreambuf_iterator<char>(read_back)), std::istreambuf_iterator<char>());
            require(now == live_ini_written, "live ini: the layer did not write the ini");
        }
#ifdef XRFG_EMBEDDED_MENU_TEST
        using Request = int (*)(int, int, int, int, int);
        auto menu_request = reinterpret_cast<Request>(GetProcAddress(module, "OFXR_EmbeddedRequestV1"));
        require(menu_request != nullptr, "embedded menu export");
        require(menu_request(0, 0, 1, 2, 0) != 0, "request reversible bypass");
#else
        require(xrfg::implicit_layer::signal_arm_stop(manifest), "signal Disarm");
#endif
        // Begin/end the already-waited frame first. It may carry the old period,
        // but no new synthetic can be prepared after this stop boundary.
        require(XR_SUCCEEDED(begin(session, nullptr)), "stop boundary begin");
        capture(); submit(current.predictedDisplayTime);
        const auto synthetic_after_stop = g_synthetic_release_calls.load();
        std::size_t records_after_stop{};
        { std::scoped_lock lock(g_end_records_mutex); records_after_stop = g_end_records.size(); }
        for (int i = 0; i < 6; ++i) {
            XrFrameState frame{XR_TYPE_FRAME_STATE};
            require(XR_SUCCEEDED(wait(session, nullptr, &frame)), "disarmed wait");
            require(frame.predictedDisplayPeriod == kFakeDisplayPeriod, "native application period after Disarm");
            require(XR_SUCCEEDED(begin(session, nullptr)), "disarmed begin");
            capture(); submit(frame.predictedDisplayTime);
        }
        require(g_synthetic_release_calls.load() == synthetic_after_stop, "no synthesis after Disarm");
        { std::scoped_lock lock(g_end_records_mutex);
          require(g_end_records.size() >= records_after_stop + 6, "original frames continue");
          for (std::size_t i = records_after_stop; i < g_end_records.size(); ++i)
              require(g_end_records[i].target == SubmittedTarget::original, "only originals after Disarm"); }
        require(wait_for_queue_idle(), "final GPU retirement");
#ifdef XRFG_EMBEDDED_MENU_TEST
        // Force context recreation with a different options tuple while keeping
        // FidelityFX so this same test runs on WARP and non-NVIDIA machines.
        require(menu_request(1, 0, 2, 1, 1) != 0, "request re-enable and options change");
        for (int i = 0; i < 10; ++i) {
            XrFrameState frame{XR_TYPE_FRAME_STATE};
            require(XR_SUCCEEDED(wait(session, nullptr, &frame)), "re-enabled wait");
            require(XR_SUCCEEDED(begin(session, nullptr)), "re-enabled begin");
            capture(); submit(frame.predictedDisplayTime);
            require(wait_for_queue_idle(), "re-enabled GPU retirement");
        }
        require(g_synthetic_release_calls.load() > synthetic_after_stop, "synthesis resumes in same XR session");
        require(menu_request(1, 8, 2, 1, 1) == 0, "invalid backend rejected");
        const auto before_failure = g_synthetic_release_calls.load();
        require(menu_request(1, 1, 1, 2, 0) != 0, "request unavailable NVIDIA on WARP");
        for (int i = 0; i < 4; ++i) {
            XrFrameState frame{XR_TYPE_FRAME_STATE};
            require(XR_SUCCEEDED(wait(session, nullptr, &frame)), "failed-config wait");
            require(XR_SUCCEEDED(begin(session, nullptr)), "failed-config begin");
            capture(); submit(frame.predictedDisplayTime);
        }
        // D3D12 fixture is WARP; the D3D11 interop fixture uses the real adapter
        // and may successfully run NVIDIA, so it cannot assert unavailability.
        if (!g_d3d11_interop_mode)
            require(g_synthetic_release_calls.load() == before_failure, "failed backend must bypass");
        require(menu_request(1, 0, 1, 2, 0) != 0, "recover FidelityFX after configuration failure");
        for (int i = 0; i < 10; ++i) {
            XrFrameState frame{XR_TYPE_FRAME_STATE};
            require(XR_SUCCEEDED(wait(session, nullptr, &frame)), "recovered wait");
            require(XR_SUCCEEDED(begin(session, nullptr)), "recovered begin");
            capture(); submit(frame.predictedDisplayTime);
            require(wait_for_queue_idle(), "recovered GPU retirement");
        }
        require(g_synthetic_release_calls.load() > before_failure, "same-session recovery after backend failure");
        require(GetPrivateProfileIntW(L"diagnostics", L"logging_enabled", 42, (root / L"ofxr_bridge.ini").c_str()) == 0,
            "menu preserves diagnostic flag");
#endif
        if (!marker_mode.empty()) {
            const auto synthetic = marker_pixels(g_d3d11_synthetic_swapchain_images);
            for (const auto count : synthetic)
                require((count > 0) == (marker_mode == "on"), "D3D11 published marker/debug/Off gate");
            for (const auto* images : {&g_d3d11_application_swapchain_images, &g_d3d11_current_swapchain_images})
                for (const auto count : marker_pixels(*images)) require(count == 0, "marker contaminated an original");
            std::cout << "D3D11 runtime-facing synthetic marker " << marker_mode << ": "
                      << synthetic[0] << '/' << synthetic[1] << " purple pixels; originals clean\n";
        }
        result = 0;
    } catch (const std::exception& error) { std::cerr << mode << ": " << error.what() << '\n'; }
    if (session && end_session) end_session(session);
    if (live_ini && destroy_swapchain && session) destroy_swapchain(g_application_unused_swapchain); // 0123
    if (swapchain && destroy_swapchain) destroy_swapchain(swapchain);
    if (session && destroy_session) destroy_session(session);
    if (instance && destroy_instance) destroy_instance(instance);
    if (module) FreeLibrary(module);
    if (signal) CloseHandle(signal);
    if (live_ini && result == 0) {
        // DCS Control (0066): one live_settings record per change (the flow
        // keys: a= new, b= old, c= keys 15 and revision 2; then the
        // start-only backend, c=2), and the rebuild's embedded_configuration
        // for revision 2, in the log the teardown closed.
        std::string log;
        std::error_code listing;
        for (const auto& entry : std::filesystem::directory_iterator(root, listing)) {
            if (entry.path().filename().wstring().starts_with(L"ofxr-bridge-flight-")) {
                std::ifstream stream(entry.path(), std::ios::binary);
                log.append(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
            }
        }
        const auto count = [&](const std::string& needle) {
            std::size_t found = 0;
            for (auto at = log.find(needle); at != std::string::npos; at = log.find(needle, at + 1)) ++found;
            return found;
        };
        for (auto at = log.find(" op=live_settings result=5 "); at != std::string::npos; // 0283
             at = log.find(" op=live_settings result=5 ", at + 1)) {
            std::cout << "synthesizer" << log.substr(at, log.find('\r', at) - at) << '\n';
        }
        const std::string unused_handle =
            std::to_string(reinterpret_cast<std::uint64_t>(g_application_unused_swapchain)); // 0123
        // DCS Control (0282): both with cockpit_head_mesh, on where it is missing.
        const std::string flow = " op=live_settings result=1 dur_us=0 a=" +
            std::to_string(2ULL | (75ULL << 8) | (1ULL << 16) | (1ULL << 24) | (256ULL << 32)) +
            " b=" + std::to_string(1ULL | (50ULL << 8) | (256ULL << 32)) + " c=" + std::to_string(15ULL | (2ULL << 32)) + "\r\n";
        if (count(flow) != 1 || count(" op=live_settings result=1 ") != 5 || // 0283: and the quality key off and on; HUD fix on and off
            count(" op=live_settings result=2 dur_us=0 a=0 b=0 c=2\r\n") != 1 ||
            count(" op=live_settings result=2 ") != 1 ||
            // 0095: diag_vram 0 -> 1 is its own record, not a start-only key.
            count(" op=live_settings result=3 dur_us=0 a=1 b=0 c=0\r\n") != 1 ||
            count(" op=live_settings result=3 ") != 1 ||
            // HUD fix: the session's start, off and with a flow it cannot run on; never drawn with.
            count(" op=live_settings result=1280 dur_us=0 a=0 b=0 c=0\r\n") != 1 ||
            count(" op=live_settings result=1280 ") != 1 || count(" op=live_settings result=1281 ") != 0 ||
            count(" op=embedded_configuration result=0 dur_us=0 a=2 ") != 1 ||
            // DCS Control (0123): the unused swapchain waited for a projection
            // layer and was never armed (no ready record, no history); the
            // rebuild's synthesizer state logged (live_settings result=5,
            // why 3 in bits 16-23 of a).
            count(" op=swapchain_eligibility result=17 dur_us=0 a=" + unused_handle + " ") != 1 ||
            count(" op=swapchain_eligibility result=0 dur_us=0 a=" + unused_handle + " ") != 0 ||
            count(" op=swapchain_eligibility result=24 dur_us=0 a=" + unused_handle + " ") != 0 ||
            count(" op=live_settings result=5 ") < 2 ||
            // DCS Control (0283): what the synthesizer then holds is what the
            // ini says: kept by the rebuild (why 3), off and on by the key
            // alone (why 2). FidelityFX: no composition bits.
            count(" op=live_settings result=5 dur_us=0 a=" + std::to_string(256ULL | (3ULL << 16)) + " ") != 1 ||
            count(" op=live_settings result=5 dur_us=0 a=" + std::to_string(2ULL << 16) + " ") != 1 ||
            count(" op=live_settings result=5 dur_us=0 a=" + std::to_string(256ULL | (2ULL << 16)) + " ") != 1) {
            std::cerr << mode << ": live ini: the flight log lacks the live_settings records\n" << log << '\n';
            result = 1;
        }
        // DCS Control (0269): the rebuilt synthesizer has the smooth cursor
        // and the visibility masks again: each given once more, the masks
        // with a frame after the rebuild's record.
        const std::size_t rebuilt = log.find(" op=embedded_configuration result=0 dur_us=0 a=2 ");
        if (result == 0 &&
            (rebuilt == std::string::npos || count(" op=smooth_cursor result=2 ") != 2 ||
             count(" op=visibility_mask result=4 ") != 2 ||
             log.rfind(" op=visibility_mask result=4 ") < rebuilt)) {
            std::cerr << mode << ": live ini: after the rebuild, smooth cursor set up "
                      << count(" op=smooth_cursor result=2 ") << " times and visibility masks given "
                      << count(" op=visibility_mask result=4 ") << " times in all, not 2 and 2 (0269)\n";
            result = 1;
        }
    }
    std::error_code ignored;
    if (root.is_absolute() && root.filename().wstring().starts_with(L"ofxr-disarm-")) std::filesystem::remove_all(root, ignored);
    if (!result) std::cout << "Live Disarm: " << mode << " passed\n";
    return result;
}
