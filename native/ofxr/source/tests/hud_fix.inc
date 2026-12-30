// HUD fix: `[ofxr] hud_fix` (djules75's still mask) on NVIDIA hardware. A HUD whose strokes stay where they are, over a
// textured world that moves fast behind it: translucent, dim, and on the cockpit's glass while the head turns; and DCS's
// own FPS counter, a dark see-through window before the eye, also while the head turns and in a focus layer whose field of
// view follows the gaze. Every
// pair's generated frame is measured against the true middle one, with the key off, with it on, and with it turned off
// again, which has to be the same bytes as never on (XRFG_TEST_HUD_FIX, tests/d3d12_history_tests.cpp).
struct HudFixScene {
    const char* name;
    double world_x, world_y; // the world's motion, pixels a frame
    double yaw;              // the head's, radians a frame; the HUD stays with the cockpit
    double alpha;            // the HUD's opacity
    double must_improve;     // the key's stroke error at most this share of the one without it
    bool counter{};          // the FPS counter instead of the HUD: it stays before the eye
    double gaze{};           // the field of view's shift, pixels a frame (a foveated game's focus layer)
};

constexpr UINT kHudFixWidth = 1024;
constexpr UINT kHudFixHeight = 1024;

// The HUD's coverage at a point of the cockpit, in pixels from the image's middle: a pitch ladder, a circle and a row of
// box digits, their lines about two pixels wide.
double hud_fix_coverage(double x, double y) noexcept {
    double distance = 100.0;
    const auto segment = [&](double x0, double y0, double x1, double y1) {
        const double dx = x1 - x0, dy = y1 - y0;
        const double at = std::clamp(((x - x0) * dx + (y - y0) * dy) / (dx * dx + dy * dy), 0.0, 1.0);
        distance = std::min(distance, std::hypot(x - x0 - at * dx, y - y0 - at * dy));
    };
    if (std::abs(x) > 260.0 || std::abs(y) > 240.0) return 0.0;
    for (int bar = -2; bar <= 2; ++bar) {
        const double level = bar * 80.0;
        segment(-170.0, level, -60.0, level);
        segment(60.0, level, 170.0, level);
        segment(-170.0, level, -170.0, level + 14.0);
        segment(170.0, level, 170.0, level + 14.0);
    }
    distance = std::min(distance, std::abs(std::hypot(x, y) - 40.0));
    for (int digit = 0; digit < 5; ++digit) {
        const double left = -250.0 + digit * 15.0;
        segment(left, -50.0, left + 9.0, -50.0);
        segment(left, -42.0, left + 9.0, -42.0);
        segment(left, -34.0, left + 9.0, -34.0);
        segment(left, -50.0, left, -34.0);
        segment(left + 9.0, -50.0, left + 9.0, -34.0);
    }
    return std::clamp(1.5 - distance, 0.0, 1.0);
}

// The FPS counter: 1 its window, 2 its digits, 0 beside it, -1 its very edge.
int hud_fix_counter(double x, double y) noexcept {
    if (x < -262.0 || x > -148.0 || y < -62.0 || y > -22.0) return 0;
    if (x < -258.0 || x > -152.0 || y < -58.0 || y > -26.0) return -1;
    for (int digit = 0; digit < 5; ++digit) {
        const double left = -250.0 + digit * 19.0;
        if (x < left || x > left + 14.0 || y < -53.0 || y > -31.0) continue;
        if (x < left + 3.0 || x > left + 11.0 || y < -50.0 || y > -34.0 || std::abs(y + 42.0) < 1.5) return 2;
    }
    return 1;
}

// The frame's field of view, shifted by `gaze` pixels of the image to the right.
ReprojectionViews hud_fix_views(double yaw, double gaze) {
    ReprojectionViews views = make_reprojection_views(static_cast<float>(yaw));
    for (auto& view : views) {
        const double left = std::tan(view.fov.angle_left), right = std::tan(view.fov.angle_right);
        const double shift = gaze * (right - left) / kHudFixWidth;
        view.fov.angle_left = static_cast<float>(std::atan(left + shift));
        view.fov.angle_right = static_cast<float>(std::atan(right + shift));
    }
    return views;
}

struct HudFixImage {
    StereoPattern image;
    std::vector<std::uint8_t> stroke; // 1 a stroke, 2 clear of any
};

// The head and the field of view at `turn` frames of their motion, the world at `time` of its own. ahead: how much of a
// frame's turn the runtime still takes back from the picture when it shows it. A generated frame goes out with the pose of
// the real one after it and is shown before it, so what stays before the eye is drawn that much to the side.
HudFixImage hud_fix_image(const HudFixScene& scene, double turn, double time, double ahead = 0.0) {
    const double yaw = turn * scene.yaw;
    const ReprojectionViews views = hud_fix_views(0.0, turn * scene.gaze);
    HudFixImage frame;
    frame.stroke.assign(static_cast<std::size_t>(kHudFixWidth) * kHudFixHeight * kEyeCount, 0);
    const double turn_cos = std::cos(yaw), turn_sin = std::sin(yaw);
    const double ahead_cos = std::cos(ahead * scene.yaw), ahead_sin = std::sin(ahead * scene.yaw);
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        const auto& fov = views[eye].fov;
        const double left = std::tan(fov.angle_left), right = std::tan(fov.angle_right);
        const double up = std::tan(fov.angle_up), down = std::tan(fov.angle_down);
        const double scale_x = kHudFixWidth / (right - left), scale_y = kHudFixHeight / (up - down);
        auto& bytes = frame.image[eye];
        bytes.resize(static_cast<std::size_t>(kHudFixWidth) * kHudFixHeight * 4U);
        for (UINT y = 0; y < kHudFixHeight; ++y) for (UINT x = 0; x < kHudFixWidth; ++x) {
            // The pixel's ray, turned by the head (about y, forward is -z).
            const double tx = left + (x + 0.5) / scale_x, ty = up - (y + 0.5) / scale_y;
            const double forward = turn_cos + tx * turn_sin;
            const double cx = (tx * turn_cos - turn_sin) / forward * scale_x;
            const double cy = -ty / forward * scale_y;
            const double wx = cx - scene.world_x * time + 5000.0, wy = cy - scene.world_y * time + 5000.0;
            const double world = 0.14 + 0.30 * occlusion_noise(wx, wy, 11.0, 7U) + 0.26 * occlusion_noise(wx, wy, 37.0, 11U);
            double cover = 0.0, alpha = 0.0, red = 0.15, green = 0.95, blue = 0.30;
            if (scene.counter) {
                const double depth = ahead_cos + tx * ahead_sin;
                const int part = hud_fix_counter((tx * ahead_cos - ahead_sin) / depth * scale_x, -ty / depth * scale_y);
                cover = part == 0 ? 0.0 : part < 0 ? 0.25 : 1.0;
                alpha = part == 0 ? 0.0 : part == 2 ? 1.0 : scene.alpha;
                red = green = blue = part == 2 ? 1.0 : 0.02;
            } else {
                cover = hud_fix_coverage(cx, cy);
                alpha = cover * scene.alpha;
            }
            const std::size_t i = (static_cast<std::size_t>(y) * kHudFixWidth + x) * 4U;
            bytes[i] = static_cast<std::uint8_t>(std::lround(255.0 * (world * 0.8 * (1.0 - alpha) + red * alpha)));
            bytes[i + 1] = static_cast<std::uint8_t>(std::lround(255.0 * (world * (1.0 - alpha) + green * alpha)));
            bytes[i + 2] = static_cast<std::uint8_t>(std::lround(255.0 * (world * 0.6 * (1.0 - alpha) + blue * alpha)));
            bytes[i + 3] = 255;
            if (x < 96U || y < 96U || x + 96U >= kHudFixWidth || y + 96U >= kHudFixHeight) continue;
            frame.stroke[static_cast<std::size_t>(eye) * kHudFixWidth * kHudFixHeight + static_cast<std::size_t>(y) * kHudFixWidth + x] =
                cover >= 0.5 ? 1U : cover == 0.0 ? 2U : 0U;
        }
    }
    return frame;
}

struct HudFixError {
    double stroke{}, beside{};
};

HudFixError hud_fix_error(const StereoPattern& image, const HudFixImage& truth) {
    double sums[3]{};
    std::size_t counts[3]{};
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(kHudFixWidth) * kHudFixHeight; ++pixel) {
            const std::uint8_t kind = truth.stroke[static_cast<std::size_t>(eye) * kHudFixWidth * kHudFixHeight + pixel];
            for (std::size_t channel = 0; channel < 3U; ++channel) {
                sums[kind] += std::abs(static_cast<int>(image[eye][pixel * 4U + channel]) -
                    static_cast<int>(truth.image[eye][pixel * 4U + channel]));
            }
            counts[kind] += 3U;
        }
    }
    return {sums[1] / static_cast<double>(std::max<std::size_t>(counts[1], 1U)),
        sums[2] / static_cast<double>(std::max<std::size_t>(counts[2], 1U))};
}

void run_hud_fix(D3D12WarpFixture& fixture) {
    constexpr std::array<HudFixScene, 6> scenes{{
        {"translucent HUD over fast ground", 26.0, 9.0, 0.0, 0.7, 0.6},
        // So dim that a line kept still is told from the ground behind it more than from its ghosts: the number may
        // rise a little where the picture is steadier.
        {"dim HUD over fast ground", 26.0, 9.0, 0.0, 0.15, 1.6},
        {"cockpit HUD, fast ground, the head turning", 24.0, 8.0, 0.01, 0.7, 0.85},
        {"FPS counter over fast ground", 26.0, 9.0, 0.0, 0.7, 0.95, true},
        {"FPS counter, the head turning", 24.0, 8.0, 0.01, 0.7, 0.95, true},
        {"FPS counter in a focus layer, the gaze moving", 26.0, 9.0, 0.0, 0.7, 0.95, true, 5.3},
    }};
    constexpr int kSequence = 7; // frames; the last pair's generated frame is measured
    std::uint64_t held = 0;
    for (const HudFixScene& scene : scenes) {
        std::vector<HudFixImage> frames;
        std::vector<ReprojectionViews> views;
        for (int frame = 0; frame < kSequence; ++frame) {
            frames.push_back(hud_fix_image(scene, frame, frame));
            views.push_back(hud_fix_views(frame * scene.yaw, frame * scene.gaze));
        }
        const HudFixImage truth = hud_fix_image(scene, kSequence - 1, kSequence - 1.5, 0.5);
        // 0 off, 1 on, 2 on and then off before the measured pairs.
        std::array<StereoPattern, 3> images;
        std::array<double, 3> gpu{}; // the composition with the mask, microseconds a pair
        for (int mode = 0; mode < 3; ++mode) {
            std::array<ComPtr<ID3D12Resource>, 2> sources{create_source_texture(fixture, kHudFixWidth, kHudFixHeight),
                create_source_texture(fixture, kHudFixWidth, kHudFixHeight)};
            auto current = create_source_texture(fixture, kHudFixWidth, kHudFixHeight);
            auto synthetic = create_source_texture(fixture, kHudFixWidth, kHudFixHeight);
            std::array<ID3D12Resource*, 2> inputs{sources[0].Get(), sources[1].Get()};
            std::array<ID3D12Resource*, 1> current_out{current.Get()}, synthetic_out{synthetic.Get()};
            auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
            require_hresult(history->initialize(fixture.device(), fixture.queue(), inputs,
                D3D12_RESOURCE_STATE_RENDER_TARGET), "hud fix: history");
            xrfg::D3D12FrameSynthesizer synthesizer;
            xrfg::D3D12NvidiaOpticalFlowOptions options;
            options.occlusion_aware = 1;
            options.foveated_layers = scene.gaze != 0.0;
            require_hresult(synthesizer.initialize(fixture.device(), fixture.queue(), history, current_out, synthetic_out,
                kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET, xrfg::D3D12OpticalFlowBackend::nvidia, options, true),
                "hud fix: synthesizer");
            unsigned captured = 0;
            const auto play = [&](int frame, bool prime) {
                const UINT slot = captured++ % 2U;
                upload_pattern(fixture, sources[slot].Get(), frames[static_cast<std::size_t>(frame)].image);
                xrfg::D3D12HistoryCaptureTicket capture{};
                xrfg::D3D12FrameSynthesisTicket ticket{};
                require_hresult(history->capture(slot, &capture), "hud fix: capture");
                require_hresult(history->commit(capture), "hud fix: commit");
                const auto& at = views[static_cast<std::size_t>(frame)];
                require_hresult(prime ? synthesizer.submit_prime(capture, at, 0, &ticket)
                                           : synthesizer.submit_pair(capture, at, at, 0, 0, &ticket), "hud fix: submission");
                // Not wait_for_idle, which lets the previous frame go.
                require_hresult(synthesizer.wait_for_previous_submission(5000), "hud fix: the pair is done");
            };
            play(0, true);
            if (mode != 0) {
                require(synthesizer.fg_settings().hud_fix_binds == 0, "hud fix: nothing bound before the key");
                synthesizer.set_fg_quality(xrfg::kFgQualityHudFix);
                // The pipelines are made on threads of their own: pairs go on without them meanwhile.
                const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
                int frame = 0;
                while (synthesizer.fg_settings().hud_fix_binds == 0 && std::chrono::steady_clock::now() < until) {
                    play(1 - frame, false);
                    frame = 1 - frame;
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                require(synthesizer.fg_settings().hud_fix_binds > 0, "hud fix: the key took effect");
            }
            if (mode == 2) synthesizer.set_fg_quality(0U);
            const auto bound = synthesizer.fg_settings().hud_fix_binds;
            xrfg::D3D12NvidiaGpuTiming timing{};
            while (synthesizer.consume_nvidia_gpu_timing(&timing) == S_OK) {}
            for (int frame = 0; frame < kSequence; ++frame) play(frame, false);
            const auto after = synthesizer.fg_settings().hud_fix_binds;
            require(mode == 1 ? after >= bound + kSequence : after == bound, "hud fix: bound with the key, and only then");
            images[static_cast<std::size_t>(mode)] =
                readback_pattern(fixture, synthetic.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
            require_hresult(synthesizer.wait_for_idle(), "hud fix: drain");
            for (int pairs = 1; synthesizer.consume_nvidia_gpu_timing(&timing) == S_OK; ++pairs) {
                gpu[static_cast<std::size_t>(mode)] += (static_cast<double>(timing.composition_microseconds) -
                    gpu[static_cast<std::size_t>(mode)]) / pairs;
            }
            if (mode == 1) {
                // What the frame generation log tells of it.
                const auto& seen = xrfg::hud_fix_report().pictures[0];
                require(seen.size.load() == ((static_cast<std::uint64_t>(kHudFixWidth) << 32U) | kHudFixHeight) &&
                        seen.holding.load() > held && seen.tiles.load() > 0 && seen.tiles.load() < seen.all_tiles.load(),
                    "hud fix: the report says that something was kept still");
                held = seen.holding.load();
            }
            fixture.require_no_debug_errors();
        }
        const HudFixError off = hud_fix_error(images[0], truth), on = hud_fix_error(images[1], truth);
        std::cout << "hud fix: " << scene.name << ": stroke error off " << off.stroke << ", on " << on.stroke
                  << "; beside off " << off.beside << ", on " << on.beside
                  << "; composition " << gpu[0] << " us, " << gpu[1] << " us with it" << std::endl;
        require(images[2] == images[0], "hud fix: turned off again, the same bytes as never on");
        require(on.stroke <= scene.must_improve * off.stroke,
            "hud fix: the strokes stay in place");
        require(on.beside <= off.beside + 1.5, "hud fix: the world beside the HUD is composed as well as before");
    }
}
