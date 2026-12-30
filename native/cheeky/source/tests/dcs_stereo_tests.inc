// DCS Control: the profiles without Quad Views, on DCS Control's runtime against the one they ran up to 0.8.1 (Cheeky's
// release; here with one shader corrected, scripts/cheeky-stereo-runtime.py: bin/<config>/stereo).
// --dcs-stereo-parity runs --transport-dcs-stereo-record once with each runtime, in its own process, and compares the
// two records line by line: every parameter each private DLSS and DLSS 5 evaluation gets, how many features are created
// and evaluated, and a hash of the game's output, for both eyes. The settings are those DCS Control writes for these
// profiles (ConfigurationWriters.Cheeky), with NrGameExposure and the brightness match off: with them off nothing may
// differ, DLSS 5 on or off, except one Reset: a focus that jumps no longer restarts the periphery's history (CT-2). DCS
// Control's runtime then runs the same frames with NrGameExposure on: DLSS still gets the
// same, and only the picture the DLSS 5 model sees changes.
bool dcs_stereo_record{}, dcs_stereo_parity{};

std::filesystem::path dcs_stereo_environment(const wchar_t* name) {
    std::array<wchar_t, 32768> text{};
    const auto length = GetEnvironmentVariableW(name, text.data(), static_cast<DWORD>(text.size()));
    require(length != 0U && length < text.size(), "The stereo record is started by --dcs-stereo-parity");
    return text.data();
}

std::string dcs_stereo_value(const MockNgxParameters::Value& value) {
    return std::visit([](const auto& v) -> std::string {
        using V = std::decay_t<decltype(v)>;
        char text[80]{};
        if constexpr (std::is_same_v<V, ID3D12Resource*>) {
            if (v == nullptr) return "none";
            const auto desc = v->GetDesc();
            sprintf_s(text, "%llux%u/%u", static_cast<unsigned long long>(desc.Width), desc.Height, static_cast<unsigned>(desc.Format));
        } else if constexpr (std::is_same_v<V, ID3D11Resource*>) {
            ComPtr<ID3D11Texture2D> texture;
            if (v == nullptr || FAILED(v->QueryInterface(IID_PPV_ARGS(&texture)))) return v ? "buffer" : "none";
            D3D11_TEXTURE2D_DESC desc{};
            texture->GetDesc(&desc);
            sprintf_s(text, "%ux%u/%u", desc.Width, desc.Height, static_cast<unsigned>(desc.Format));
        } else if constexpr (std::is_pointer_v<V>) {
            return v ? "set" : "none";
        } else {
            sprintf_s(text, "%.9g", static_cast<double>(v));
        }
        return text;
    }, value);
}
std::vector<std::string> dcs_stereo_calls; // this frame's evaluations
ULONGLONG dcs_stereo_called_at{};          // and when the first of them came
void dcs_stereo_note(const char* kind, const cheeky::foveated_dlss::NgxParameters* p) {
    if (dcs_stereo_calls.empty()) dcs_stereo_called_at = GetTickCount64();
    std::vector<std::string> parts;
    for (const auto& [name, value] : static_cast<const MockNgxParameters*>(p)->values) {
        const auto text = dcs_stereo_value(value);
        // A null resource and a name never written are the same to NGX.
        if (text != "none") parts.push_back(name + "=" + text);
    }
    std::sort(parts.begin(), parts.end());
    std::string line = kind;
    for (const auto& part : parts) line += " " + part;
    dcs_stereo_calls.push_back(std::move(line));
}

void record_dcs_stereo(CheekyRuntimeCommandFn command, CheekyRuntimeSnapshotFn get, std::uint64_t attachment,
    ID3D11Device* device, ID3D11DeviceContext* context, HMODULE ngx, const std::filesystem::path& bin,
    const std::filesystem::path& path) {
    using namespace cheeky::foveated_dlss;
    using Init = NgxResult (*)(unsigned long long, const wchar_t*, ID3D11Device*, const void*, unsigned);
    using Create = NgxResult (*)(ID3D11DeviceContext*, unsigned, NgxParameters*, NgxHandle**);
    using Evaluate = NgxResult (*)(ID3D11DeviceContext*, const NgxHandle*, const NgxParameters*, NgxProgressCallback);
    using Release = NgxResult (*)(NgxHandle*);
    const bool ours = dcs_runtime_flush_log != nullptr;
    std::ofstream record(path, std::ios::binary);
    require(static_cast<bool>(record), "Stereo record file");
    for (unsigned i = 0; i < 200 && !contains(snapshot(get), "\"direct_detour\":true"); ++i) Sleep(25);
    require(contains(snapshot(get), "\"direct_detour\":true"), "NGX detours installed for the stereo record");
    require(ngx_succeeded(proc<Init>(ngx, "NVSDK_NGX_D3D11_Init")(42, L".", device, nullptr, 1)), "Record DX11 initialization");
    proc<void(*)(bool)>(ngx, "CheekyFakeCopySrColor")(true);
    proc<void(*)(void(*)(const NgxParameters*))>(ngx, "CheekyFakeObserve")(
        [](const NgxParameters* p) { dcs_stereo_note("SR", p); });
    const auto layer = LoadLibraryW((bin / "test-fixtures/dcs-layer/CheekyOpenXRLayer.dll").c_str());
    require(layer != nullptr, "Load the layer fixture");
    const auto publish = proc<DcsPublishLayer>(layer, "CheekyFakeDcsLayer");
    const auto sr_creates = proc<unsigned(*)()>(ngx, "CheekyFakeCreates");
    HMODULE model{};

    unsigned sequence = 100U;
    const auto set = [&](const std::string& body) {
        require(command(attachment, ("1\n" + std::to_string(++sequence) + "\nset\n" + body).c_str()), body.c_str());
    };
    // DCS's textures, their real formats: one set of inputs, an output per eye.
    constexpr unsigned out_width = 512U, out_height = 480U;
    const unsigned render_width = dcs_dlaa ? out_width : 256U, render_height = dcs_dlaa ? out_height : 240U;
    const auto texture = [&](unsigned width, unsigned height, DXGI_FORMAT format) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width; desc.Height = height; desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1U;
        desc.Format = format;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        ComPtr<ID3D11Texture2D> made;
        require(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &made)), "Stereo fixture texture");
        return made;
    };
    const auto color = texture(render_width, render_height, DXGI_FORMAT_R16G16B16A16_FLOAT);
    const auto depth = texture(render_width, render_height, DXGI_FORMAT_R32_FLOAT);
    const auto motion = texture(render_width, render_height, DXGI_FORMAT_R16G16_FLOAT);
    const std::array outputs{texture(out_width, out_height, DXGI_FORMAT_R16G16B16A16_FLOAT),
        texture(out_width, out_height, DXGI_FORMAT_R16G16B16A16_FLOAT)};
    const auto exposure = texture(1U, 1U, DXGI_FORMAT_R32_FLOAT);
    const float night = 28.8F;
    context->UpdateSubresource(exposure.Get(), 0U, nullptr, &night, sizeof(float), sizeof(float));
    // A picture that differs in every pixel, frame and eye: values from 0 to about 8, above and below paper white.
    std::vector<std::uint16_t> pixels(render_width * render_height * 4U);
    std::vector<float> depths(render_width * render_height);
    std::vector<std::uint16_t> motions(render_width * render_height * 2U);
    const auto draw = [&](unsigned content) {
        for (unsigned y = 0; y < render_height; ++y)
            for (unsigned x = 0; x < render_width; ++x) {
                const auto at = y * render_width + x;
                for (unsigned c = 0; c < 3U; ++c)
                    pixels[at * 4U + c] = static_cast<std::uint16_t>((x * (37U + c * 11U) + y * (101U - c * 7U) + content * 977U) % 0x4800U);
                pixels[at * 4U + 3U] = 0x3C00U;
                depths[at] = static_cast<float>((x + y * 3U + content * 5U) % 1000U) / 1000.0F;
                motions[at * 2U] = static_cast<std::uint16_t>((x + content) % 0x0400U);
                motions[at * 2U + 1U] = static_cast<std::uint16_t>((y + content * 2U) % 0x0400U);
            }
        context->UpdateSubresource(color.Get(), 0U, nullptr, pixels.data(), render_width * 8U, 0U);
        context->UpdateSubresource(depth.Get(), 0U, nullptr, depths.data(), render_width * 4U, 0U);
        context->UpdateSubresource(motion.Get(), 0U, nullptr, motions.data(), render_width * 4U, 0U);
    };
    // The stereo projection as the OpenXR layer publishes it, with the gaze (null: nothing published).
    std::uint64_t session = 1U;
    std::int64_t display_time{};
    bool published = true;
    // The runtime holds the last gaze for GazeHoldMs, a second at most, then looks straight ahead again. A PC that stops
    // for longer between two frames of an eye therefore changes the areas, rightly; such a profile is flown once more
    // (stalled). So does a gaze older than 50 ms (gaze_stale_seconds) when the runtime reads it, before the first model call.
    bool stalled = false, follows_gaze = false;
    std::array<ULONGLONG, 2> shown_at{};
    const auto publish_stereo = [&](float u, float v) {
        if (!published) return publish(nullptr, nullptr);
        CheekyGazeSnapshotV1 sample{};
        sample.abi_version = CHEEKY_GAZE_ABI_VERSION; sample.structure_size = sizeof(sample);
        sample.status_flags = CHEEKY_GAZE_STATUS_LAYER_ACTIVE | CHEEKY_GAZE_STATUS_EXTENSION_ENABLED |
            CHEEKY_GAZE_STATUS_SYSTEM_SUPPORTED | CHEEKY_GAZE_STATUS_SESSION_FOCUSED | CHEEKY_GAZE_STATUS_ACTION_ACTIVE |
            CHEEKY_GAZE_STATUS_GAZE_VALID | CHEEKY_GAZE_STATUS_MAPPING_READY;
        sample.view_count = 2U; sample.session_generation = session; sample.swapchain_generation = session;
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        sample.publication_qpc = static_cast<std::uint64_t>(now.QuadPart);
        sample.sequence = static_cast<std::uint64_t>(++display_time);
        sample.predicted_display_time = sample.sample_time = display_time;
        for (unsigned eye = 0; eye < 2U; ++eye) {
            auto& view = sample.views[eye];
            view.structure_size = sizeof(view); view.view_index = eye;
            view.flags = CHEEKY_GAZE_VIEW_ORIENTATION_VALID | CHEEKY_GAZE_VIEW_ORIENTATION_TRACKED |
                CHEEKY_GAZE_VIEW_RESOURCE_VALID | CHEEKY_GAZE_VIEW_FOV_VALID | CHEEKY_GAZE_VIEW_FORWARD_VALID |
                CHEEKY_GAZE_VIEW_SUBMITTED_PROJECTION;
            view.center_u = u + (eye == 0U ? 0.02F : -0.02F); view.center_v = v;
            view.forward_u = eye == 0U ? 0.54F : 0.46F; view.forward_v = 0.5F;
            view.fov_left = eye == 0U ? -0.9F : -0.8F; view.fov_right = eye == 0U ? 0.8F : 0.9F;
            view.fov_up = 0.85F; view.fov_down = -0.85F;
            view.image_rect_width = out_width; view.image_rect_height = out_height;
            view.resource_identity = dcs_output_identity(outputs[eye].Get());
            view.swapchain_identity = session * 10U + eye;
        }
        publish(&sample, nullptr);
    };

    MockNgxParameters parameters;
    parameters.Set("Width", render_width); parameters.Set("Height", render_height);
    parameters.Set("OutWidth", out_width); parameters.Set("OutHeight", out_height);
    parameters.Set("PerfQualityValue", dcs_dlaa ? 5U : 2U); parameters.Set("Reset", 0);
    parameters.Set("MV.Scale.X", static_cast<float>(render_width)); parameters.Set("MV.Scale.Y", static_cast<float>(render_height));
    parameters.Set("DLSS.Pre.Exposure", 1.0F); parameters.Set("DLSS.Exposure.Scale", 1.0F);
    parameters.Set("Color", static_cast<ID3D11Resource*>(color.Get()));
    parameters.Set("Depth", static_cast<ID3D11Resource*>(depth.Get()));
    parameters.Set("MotionVectors", static_cast<ID3D11Resource*>(motion.Get()));
    parameters.Set("ExposureTexture", static_cast<ID3D11Resource*>(exposure.Get()));
    const auto create = proc<Create>(ngx, "NVSDK_NGX_D3D11_CreateFeature");
    const auto evaluate = proc<Evaluate>(ngx, "NVSDK_NGX_D3D11_EvaluateFeature");
    const auto release = proc<Release>(ngx, "NVSDK_NGX_D3D11_ReleaseFeature");

    std::array<NgxHandle*, 2> eyes{};
    float gaze_u = 0.5F, gaze_v = 0.5F;
    // One eye's frame; its output, once it is complete on the GPU.
    const auto draw_eye = [&](unsigned eye, unsigned content) {
        draw(content * 2U + eye);
        const float grey[4]{0.25F, 0.5F, 0.75F, 1.0F};
        dcs_clear(device, context, outputs[eye].Get(), grey);
        parameters.Set("Output", static_cast<ID3D11Resource*>(outputs[eye].Get()));
        parameters.Set("Jitter.Offset.X", static_cast<float>(static_cast<int>(content % 8U) - 4) / 16.0F);
        parameters.Set("Jitter.Offset.Y", static_cast<float>(static_cast<int>(content * 3U % 8U) - 4) / 16.0F);
        const auto publishing = GetTickCount64();
        publish_stereo(gaze_u, gaze_v);
        dcs_stereo_calls.clear();
        const auto before = parameters.values;
        require(ngx_succeeded(evaluate(context, eyes[eye], &parameters, nullptr)), "Stereo frame");
        stalled = stalled || (shown_at[eye] != 0U && GetTickCount64() - shown_at[eye] > 800U) ||
            (follows_gaze && published && !dcs_stereo_calls.empty() && dcs_stereo_called_at - publishing > 40U);
        if (published) shown_at[eye] = publishing;
        // The release leaves names of its own in the game's block; then DCS Control's runtime has to leave the same.
        for (const auto& [name, value] : parameters.values)
            if (!before.contains(name)) dcs_stereo_calls.push_back("game's parameters: " + name + "=" + dcs_stereo_value(value));
        return dcs_worker_read_all(device, context, outputs[eye].Get());
    };
    const auto hash = [](const std::vector<std::uint8_t>& bytes) {
        std::uint64_t value = 1469598103934665603ULL;
        for (std::size_t i = 0; i + 8U <= bytes.size(); i += 8U) {
            std::uint64_t word{};
            std::memcpy(&word, bytes.data() + i, sizeof(word));
            value = (value ^ word) * 1099511628211ULL;
            value ^= value >> 29U;
        }
        return value;
    };
    const auto model_calls = [&] {
        return std::count_if(dcs_stereo_calls.begin(), dcs_stereo_calls.end(), [](const auto& call) { return call.starts_with("NR"); });
    };

    struct Profile { const char* name; const char* body; bool dlss5; };
    const Profile profiles[]{
        {"DLSS 5 before upscaling", "Enabled=0\nD3D11D3D12Transport=1\nPeripheralDlaa=0\nNrEnabled=1\nNrProcessingOrder=1", true},
        {"DLSS 5 before upscaling, foveated DLSS", "Enabled=1\nD3D11D3D12Transport=1\nPeripheralDlaa=1\nNrEnabled=1\nNrProcessingOrder=1", true},
        {"DLSS 5 after upscaling", "Enabled=0\nD3D11D3D12Transport=1\nPeripheralDlaa=0\nNrEnabled=1\nNrProcessingOrder=0", true},
        {"DLSS 5 after upscaling, foveated DLSS", "Enabled=1\nD3D11D3D12Transport=1\nPeripheralDlaa=1\nNrEnabled=1\nNrProcessingOrder=0", true},
        {"foveated DLSS, DLSS 5 off with its key", "Enabled=1\nD3D11D3D12Transport=1\nPeripheralDlaa=1\nNrEnabled=0\nNrProcessingOrder=1", false},
        {"foveated DLSS alone", "Enabled=1\nD3D11D3D12Transport=0\nPeripheralDlaa=1\nNrEnabled=0\nNrProcessingOrder=1", false},
    };
    set("D3D12LowerHook=1\nPeripheralDlaaScale=0.5\nPeripheralDlaaPreset=5\nWidth=0.57\nHeight=0.34\nAutoStereoAlignment=1\n"
        "EyeCalibrationContinuous=0\nGazeSmoothingMs=0\nGazeHoldMs=1000\nTransitionWidth=0.04\nNrFoveated=1\nNrUseSrFoveation=1\n"
        "NrWidth=0.57\nNrHeight=0.34\nNrRoundness=0\nCenterPreset=0\nNrTransitionWidth=0.12\nNrWorkingScale=1\nNrIntensity=1\n"
        "NrLocalToneStrength=1\nNrLocalStructureStrength=1\nNrSkinStructureStrength=1\nNrUiCorrection=1\nNrColorStrength=1\n"
        "NrHdrTransferStrength=1\nNrPaperWhiteScale=1\nNrDepthConvention=0\nNrMotionScaleXMultiplier=1\nNrMotionScaleYMultiplier=1\n"
        "NrStyle=0\nNrAutomaticMask=1");
    if (ours) set("NrBrightnessMatch=0\nDcsTransportWorker=0\nNrGameExposure=0"); // names the release does not know
    unsigned frames{}, exposed{};
    for (const auto& profile : profiles)
        for (const unsigned flags : {0x2BU, 0x6BU}) // DCS's own, and with DLSS auto exposure
            for (const bool tracked : {false, true}) for (unsigned attempt = 0;; ++attempt) {
                require(attempt < 40U, "A PC that does not stop in the middle of every stereo profile");
                follows_gaze = tracked;
                set(std::string(profile.body) + (tracked ? "\nCenterMode=1" : "\nCenterMode=0"));
                parameters.Set("DLSS.Feature.Create.Flags", flags);
                for (auto& eye : eyes) require(ngx_succeeded(create(context, 1, &parameters, &eye)) && eye, "Stereo eye feature");
                session = 1U; published = true; gaze_u = gaze_v = 0.5F;
                // The hooks, the DLSS 5 runtime and the eye mapping settle first.
                unsigned settled{};
                for (unsigned i = 0; i < 400U && settled < 12U; ++i) {
                    bool active = true;
                    for (unsigned eye = 0; eye < 2U; ++eye) {
                        static_cast<void>(draw_eye(eye, i % 8U));
                        if (!model && (model = GetModuleHandleW(L"nvngx_dlssnr.dll")) != nullptr) {
                            proc<void(*)(void(*)(const NgxParameters*))>(model, "CheekyFakeObserve")(
                                [](const NgxParameters* p) { dcs_stereo_note("NR", p); });
                            proc<void(*)(bool)>(model, "CheekyFakeCopyNrColor")(true);
                        }
                        active = active && !dcs_stereo_calls.empty() && (model_calls() != 0) == profile.dlss5;
                    }
                    settled = active ? settled + 1U : 0U;
                    if (!active) Sleep(10);
                }
                require(settled >= 12U, "The stereo profile settles");
                const auto end_attempt = [&] {
                    for (auto& eye : eyes) { require(ngx_succeeded(release(eye)), "Release the stereo eye feature"); eye = nullptr; }
                };
                stalled = false; shown_at = {};
                const auto creates = sr_creates();
                const auto run = [&](std::vector<std::string>& lines, std::vector<std::vector<std::uint8_t>>& pictures) {
                    published = true; session = 1U; gaze_u = gaze_v = 0.5F;
                    for (unsigned i = 0; i < 16U; ++i) {
                        // The game's reset; the gaze moves; no projection for two frames, then a new OpenXR session; a jump.
                        parameters.Set("Reset", i == 0U ? 1 : 0);
                        if (i == 4U) { gaze_u = 0.3F; gaze_v = 0.4F; }
                        if (i == 7U) gaze_u = 0.33F;
                        if (i == 10U) published = false;
                        if (i == 12U) { published = true; session = 2U; }
                        if (i == 14U) gaze_u = 0.65F;
                        for (unsigned eye = 0; eye < 2U; ++eye) {
                            auto picture = draw_eye(eye, i);
                            std::ostringstream line;
                            line << profile.name << (flags & 0x40U ? ", auto exposure" : "") << (tracked ? ", eye tracking" : "")
                                << ", frame " << i << " eye " << eye << ": output " << std::hex << hash(picture) << std::dec;
                            lines.push_back(line.str());
                            for (const auto& call : dcs_stereo_calls) lines.push_back("  " + call);
                            pictures.push_back(std::move(picture));
                        }
                    }
                };
                std::vector<std::string> lines;
                std::vector<std::vector<std::uint8_t>> pictures;
                run(lines, pictures);
                if (stalled) { end_attempt(); continue; }
                // Without foveated DLSS the app writes PeripheralDlaa=0: one DLSS evaluation an eye and frame, the picture's own.
                if (std::string(profile.body).starts_with("Enabled=0")) {
                    const auto evaluations = std::count_if(lines.begin(), lines.end(), [](const auto& line) { return line.starts_with("  SR"); });
                    if (static_cast<std::size_t>(evaluations) != pictures.size()) printf("%s: %td DLSS evaluations in %zu pictures\n", profile.name, evaluations, pictures.size());
                    require(static_cast<std::size_t>(evaluations) == pictures.size(), "DLSS 5 without foveated DLSS makes no periphery DLAA");
                }
                std::ostringstream flown;
                for (const auto& line : lines) flown << line << "\n";
                flown << "  private DLSS features made while flying: " << sr_creates() - creates << "\n";
                const auto flown_frames = static_cast<unsigned>(pictures.size());
                if (ours && profile.dlss5) {
                    // The game's exposure for DLSS 5: every DLSS evaluation gets exactly the same as without it, each run
                    // after a run before it.
                    lines.clear(); pictures.clear();
                    run(lines, pictures);
                    set("NrGameExposure=1");
                    std::vector<std::string> with_exposure;
                    std::vector<std::vector<std::uint8_t>> exposed_pictures;
                    run(with_exposure, exposed_pictures);
                    set("NrGameExposure=0");
                    if (stalled) { end_attempt(); continue; }
                    const auto dlss = [](const std::vector<std::string>& all) {
                        std::vector<std::string> kept;
                        for (const auto& line : all) if (line.starts_with("  SR")) kept.push_back(line);
                        return kept;
                    };
                    const auto without = dlss(lines), with = dlss(with_exposure);
                    for (std::size_t i = 0, shown = 0; i < (std::min)(without.size(), with.size()) && shown < 3U; ++i)
                        if (without[i] != with[i]) { printf("%s: evaluation %zu\n  without: %s\n  with:    %s\n", profile.name, i, without[i].c_str(), with[i].c_str()); ++shown; }
                    require(!without.empty() && without == with, "DLSS 5 with the game's exposure changes nothing DLSS gets");
                    for (std::size_t i = 0; i < pictures.size(); ++i) exposed += pictures[i] != exposed_pictures[i] ? 1U : 0U;
                }
                record << flown.str();
                frames += flown_frames;
                end_attempt();
                break;
            }
    require(!ours || exposed != 0U, "The game's exposure reaches the DLSS 5 model");
    if (model) proc<void(*)(void(*)(const NgxParameters*))>(model, "CheekyFakeObserve")(nullptr);
    proc<void(*)(void(*)(const NgxParameters*))>(ngx, "CheekyFakeObserve")(nullptr);
    record << "frames " << frames << "\n";
    record.close();
    require(static_cast<bool>(record), "Write the stereo record");
}

int run_dcs_stereo_parity(const std::filesystem::path& bin) {
    std::array<wchar_t, 32768> self{};
    require(GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size())) != 0U, "Test executable path");
    const auto directory = bin / "runtime-host-test-data" / (std::to_wstring(GetCurrentProcessId()) + (dcs_dlaa ? L"-stereo-dlaa" : L"-stereo"));
    std::filesystem::create_directories(directory);
    std::array<std::vector<std::string>, 2> records;
    const std::array runtimes{bin / "CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll", bin / "stereo/CheekyFoveatedDLSSRuntime.dll"};
    for (unsigned i = 0; i < 2U; ++i) {
        require(std::filesystem::exists(runtimes[i]), i == 0U ? "DCS Control's runtime is there"
            : "The release's runtime is there (scripts/cheeky-stereo-runtime.py)");
        const auto file = directory / (i == 0U ? L"dcs-control.txt" : L"release.txt");
        SetEnvironmentVariableW(L"DCSC_TEST_RUNTIME", runtimes[i].c_str());
        SetEnvironmentVariableW(L"DCSC_TEST_RECORD", file.c_str());
        std::wstring line = L"\"" + std::wstring(self.data()) + L"\" --transport-dcs-stereo-record" + (dcs_dlaa ? L" --dcs-dlaa" : L"");
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES; // the recording's own failure text belongs in this test's output
        startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE); startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        SetHandleInformation(startup.hStdOutput, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        SetHandleInformation(startup.hStdError, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        PROCESS_INFORMATION process{};
        require(CreateProcessW(self.data(), line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process) != 0,
            "Start the stereo record");
        const auto waited = WaitForSingleObject(process.hProcess, 600000U);
        if (waited != WAIT_OBJECT_0) TerminateProcess(process.hProcess, 1U);
        DWORD code{1U};
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hThread); CloseHandle(process.hProcess);
        require(waited == WAIT_OBJECT_0 && code == 0U, i == 0U ? "The record with DCS Control's runtime ends well"
            : "The record with the release's runtime ends well");
        std::ifstream in(file, std::ios::binary);
        for (std::string text; std::getline(in, text);) records[i].push_back(text);
        require(records[i].size() > 100U, "The stereo record has its frames");
    }
    unsigned different{}, frames{}, periphery_kept{};
    std::string frame;
    for (std::size_t i = 0; i < (std::max)(records[0].size(), records[1].size()); ++i) {
        const std::string ours = i < records[0].size() ? records[0][i] : "(no line)", theirs = i < records[1].size() ? records[1][i] : "(no line)";
        if (theirs.find(": output ") != std::string::npos) { frame = theirs; ++frames; }
        if (ours == theirs) continue;
        // CT-2: at a reset of the focus' own (never at the game's, frame 0) the periphery's evaluation, and nothing else, has
        // Reset 0.
        if (const auto reset = theirs.find(" Reset=1 "); reset != std::string::npos &&
            frame.find(", frame 0 ") == std::string::npos && theirs.find(" DLSS.Hint.Render.Preset.DLAA=5 ") != std::string::npos &&
            ours == std::string(theirs).replace(reset, 9U, " Reset=0 ")) { ++periphery_kept; continue; }
        if (++different <= 12U) printf("%s\n  DCS Control: %s\n  release:     %s\n", frame.c_str(), ours.c_str(), theirs.c_str());
    }
    printf("%u frames, %zu lines compared, %u different, periphery kept at %u resets of the focus\n", frames, records[1].size(), different, periphery_kept);
    require(different == 0U, "Without Quad Views DCS Control's runtime gives DLSS, DLSS 5 and the picture exactly what the release's gave");
    // The three foveated profiles on the transport, with and without auto exposure, both eyes: at the new session, and with eye
    // tracking at the jump. At DLAA's size the same moves of the eye are twice the pixels, and two more of them are jumps.
    require(periphery_kept == (dcs_dlaa ? 60U : 36U), "A focus that jumps leaves the periphery's history alone");
    puts("PASS: DCS stereo parity: DCS Control's runtime and the release's, the same pictures and the same DLSS calls");
    return 0;
}
