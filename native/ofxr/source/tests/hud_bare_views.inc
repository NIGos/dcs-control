// DCS Control: the symbology of a headset's own quad views, whose four images nothing composes. Part of
// hud_symbology_tests.inc.
// One view of a layer of four that nothing composes (a headset's own quad views), on a one-image swapchain of its
// own and marked as the layer marks it, in 3X. `previous`: its place in the older frame, where that differs.
HudSynthesisResult hud_synthesize_bare(Gpu& gpu, UINT view_index, const std::vector<std::uint8_t>& a,
    const std::vector<std::uint8_t>& b, const std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, 2>& frames,
    const xrfg::D3D12HudDisplayPoses* display_poses = nullptr, const xrfg::D3D12FieldOfView* previous = nullptr) {
    const DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    const auto image = [&] {
        return hud_texture(gpu, kHudSynthWidth, kHudSynthHeight, format, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
            D3D12_HEAP_FLAG_NONE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    };
    std::array<ComPtr<ID3D12Resource>, 2> sources{image(), image()};
    auto current = image();
    auto synthetic = image();
    auto extra = image();
    hud_upload(gpu, sources[0].Get(), a, kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    hud_upload(gpu, sources[1].Get(), b, kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    std::array<ID3D12Resource*, 2> input{sources[0].Get(), sources[1].Get()};
    std::array<ID3D12Resource*, 1> current_out{current.Get()};
    std::array<ID3D12Resource*, 2> synthetic_out{synthetic.Get(), extra.Get()};
    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require_hresult(history->initialize(gpu.device.Get(), gpu.queue.Get(), input, D3D12_RESOURCE_STATE_RENDER_TARGET),
        "bare views: history");
    xrfg::D3D12NvidiaOpticalFlowOptions options{};
    options.cockpit_mask = true;
    options.hud_symbology = true;
    xrfg::D3D12FrameSynthesizer synth;
    require_hresult(synth.initialize(gpu.device.Get(), gpu.queue.Get(), history, current_out, synthetic_out, format,
                        D3D12_RESOURCE_STATE_RENDER_TARGET, xrfg::D3D12OpticalFlowBackend::fidelity_fx, options),
        "bare views: initialize");
    std::array<xrfg::D3D12ReprojectionView, 1> view{hud_synthesis_views()[view_index & 1U]};
    view[0].array_slice = 0;
    if (view_index < 2U) {
        view[0].mask_view = view_index;
    }
    xrfg::mark_bare_view(view[0], view_index, 4);
    auto previous_view = view;
    if (previous != nullptr) {
        previous_view[0].fov = *previous;
    }
    xrfg::D3D12HistoryCaptureTicket ca{}, cb{};
    xrfg::D3D12FrameSynthesisTicket output{};
    require_hresult(history->capture(0, &ca), "bare views: capture A");
    require_hresult(history->commit(ca), "bare views: commit A");
    synth.set_cockpit_mask(frames[0]);
    require_hresult(synth.submit_prime(ca, previous_view, 0, &output), "bare views: prime");
    hud_run(gpu, [](ID3D12GraphicsCommandList*) {}); // the prime done (wait_for_idle would retire it)
    require_hresult(history->capture(1, &cb), "bare views: capture B");
    require_hresult(history->commit(cb), "bare views: commit B");
    synth.set_cockpit_mask(frames[1]);
    if (display_poses != nullptr) {
        synth.set_hud_display_poses(*display_poses);
    }
    require_hresult(synth.submit_pair(cb, view, view, 0, 0, &output, std::nullopt, {}, false, 1.0F / 3.0F,
                        std::optional<xrfg::D3D12ExtraSynthetic>(xrfg::D3D12ExtraSynthetic{1, 2.0F / 3.0F})),
        "bare views: pair");
    require_hresult(synth.wait_for_idle(), "bare views: idle");
    HudSynthesisResult result;
    result.synthetic = hud_readback(gpu, synthetic.Get(), kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    result.extra = hud_readback(gpu, extra.Get(), kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    result.current = hud_readback(gpu, current.Get(), kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    return result;
}

// Four bare views over a black night: helmet symbols in the right eye alone, one bar in the wide view (1), another in
// the focus view (3), as the engine names them, beside the layout Quad Views would compose them by.
//  - each image loses and gets back its own bar and no other: the real frames, within 2 codes, and the left eye's
//    images as if there were no symbols at all;
//  - the head lock turns the right eye's bar by the right eye's turn (none), not by the left eye's;
//  - a focus image whose place moved between the frames: the older frame's bar comes back at its tangent.
void test_hud_bare_views(Gpu& gpu) {
    constexpr UINT kShift = 8; // the focus image's move, in pixels
    const std::array<std::size_t, 2> bars{44, 76}; // the wide view's bar, the focus view's
    const auto scene_of = [&](std::size_t bar, bool both) {
        HudScene scene;
        scene.width = scene.atlas_width = kHudSynthWidth;
        scene.height = scene.atlas_height = kHudSynthHeight;
        scene.frame.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight * 4U, 255);
        scene.emission.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight * 8U, 0);
        scene.classes.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight, 0);
        const std::array<float, 3> green{0.1F, 0.9F, 0.15F};
        for (UINT y = 0; y < kHudSynthHeight; ++y) {
            for (UINT x = 0; x < kHudSynthWidth; ++x) {
                const std::size_t at = static_cast<std::size_t>(y) * kHudSynthWidth + x;
                const auto on = [&](std::size_t left) { return x >= left && x < left + 3U && y >= 34 && y < 62; };
                const bool drawn = on(bar);
                if (drawn || (both && (on(bars[0]) || on(bars[1])))) {
                    for (int ch = 0; ch < 3; ++ch) {
                        const std::uint16_t half = hud_half(green[ch]);
                        std::memcpy(&scene.emission[at * 8U + ch * 2U], &half, 2);
                    }
                    scene.classes[at] = 2;
                }
                for (int ch = 0; ch < 3; ++ch) {
                    scene.frame[at * 4U + ch] = drawn ? hud_encode(green[ch]) : 0;
                }
            }
        }
        return scene;
    };
    const HudScene wide = scene_of(bars[0], true);
    const HudScene focus = scene_of(bars[1], true);
    const std::vector<std::uint8_t> black = [&] {
        std::vector<std::uint8_t> image(wide.frame.size(), 0);
        for (std::size_t at = 3; at < image.size(); at += 4U) image[at] = 255;
        return image;
    }();
    const auto view_of = [](UINT window_x, UINT window_width) {
        xrfg::D3D12HudSymbologyView view{};
        view.present = true;
        view.x = kHudSynthWidth + window_x; // the atlas half of the right eye
        view.y = 24;
        view.out_width = kHudSynthWidth;
        view.out_height = kHudSynthHeight;
        view.window_x = window_x;
        view.window_y = 24;
        view.window_width = window_width;
        view.window_height = 48;
        return view;
    };
    const auto frames_of = [&](const HudScene& older, const HudScene& newer, bool present) {
        std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, 2> frames{
            hud_synthesis_frame(gpu, older, false, 1), hud_synthesis_frame(gpu, newer, false, 2)};
        for (auto& frame : frames) {
            if (present) {
                frame->hud_symbology.views[1] = view_of(32, 32);
                frame->hud_symbology.views[3] = view_of(64, 32);
            }
            for (auto& eye : frame->hud_symbology.eyes) {
                eye.layout = true;
                eye.focus_rect = {0.25F, 0.2F, 0.75F, 0.8F};
            }
        }
        return frames;
    };
    // The left eye turned at the display time, the right one not.
    xrfg::D3D12HudDisplayPoses poses{};
    poses.requested = true;
    poses.valid = {true, true};
    for (auto& output : poses.eyes) {
        output[0] = {0.0F, std::sin(0.04F), 0.0F, std::cos(0.04F)};
        output[1] = {0.0F, 0.0F, 0.0F, 1.0F};
    }
    for (UINT view = 0; view < 4; ++view) {
        const bool right = (view & 1U) != 0U;
        const std::vector<std::uint8_t>& image = !right ? black : view == 1 ? wide.frame : focus.frame;
        const auto frames = frames_of(wide, wide, true);
        const auto shown = hud_synthesize_bare(gpu, view, image, image, frames, &poses);
        const auto& counters = *frames[1]->counters;
        const int worst = std::max(hud_max_difference(shown.synthetic, image), hud_max_difference(shown.extra, image));
        std::cout << "hud bare views: view " << view << ": cleaned " << counters.hud_views.load() << ", head-locked "
                  << counters.hud_helmet_locked.load() << " by at most "
                  << counters.hud_helmet_angle_max_mdeg.load() << " mdeg, generated images worst " << worst
                  << " code(s) from the frame\n";
        require(shown.current == image, "bare views: a real frame changed");
        require(counters.hud_views.load() == (right ? 1U : 0U), "bare views: a view did not clean its own symbols alone");
        require(counters.hud_helmet_locked.load() == (right ? 2U : 0U) && counters.hud_helmet_angle_max_mdeg.load() == 0,
            "bare views: a view's symbols are not turned by its own eye");
        require(worst <= 2, "bare views: a generated image does not show the view's own symbols in their place");
        if (!right) {
            const auto none = hud_synthesize_bare(gpu, view, image, image, frames_of(wide, wide, false));
            require(shown.synthetic == none.synthetic && shown.extra == none.extra,
                "bare views: the left eye's image was given the right eye's symbols");
        }
    }
    // The focus image moved to the right by kShift pixels: a head-locked bar stands that much further left in it.
    const HudScene before = scene_of(bars[1] + kShift, false);
    const HudScene after = scene_of(bars[1], false);
    const float step = 2.0F * std::tan(0.7F) / static_cast<float>(kHudSynthWidth) * static_cast<float>(kShift);
    const xrfg::D3D12FieldOfView older{
        std::atan(std::tan(-0.7F) - step), std::atan(std::tan(0.7F) - step), 0.55F, -0.55F};
    const auto moved =
        hud_synthesize_bare(gpu, 3, before.frame, after.frame, frames_of(before, after, true), nullptr, &older);
    const int moved_worst =
        std::max(hud_max_difference(moved.synthetic, after.frame), hud_max_difference(moved.extra, after.frame));
    std::cout << "hud bare views: a focus image moved " << kShift << " px: worst " << moved_worst << " code(s)\n";
    require(moved_worst <= 4, "bare views: a moved focus image's symbols are not at their tangent");
}
