// DCS Control: the smooth cursor after a gap and after a gaze step. Part of d3d12_history_tests.cpp.
// With `cursor_follow_mouse`, a cursor whose believed place went out of date is
// found by the first pairs that hold it in both frames:
//  - after a gap: two pairs, then frames that are only primed while the mouse
//    carries the cursor 200 pixels away, then pairs again: the first is drawn;
//  - on images whose field of view follows the gaze: the view steps by 150
//    pixels at a frame that does not show the cursor. The pair into that frame
//    and the one out of it cannot be drawn, the next one is.
void test_cursor_belief_out_of_date(D3D12WarpFixture& fixture) {
    constexpr UINT kWidth = 640, kHeight = 480;
    struct Frame {
        CursorPosition mouse{}; // the cursor's place, in the first frame's image
        bool pair{true};
        bool shown{true};
        int view_shift{}; // the image's left edge, in pixels right of the first frame's
    };
    const Sprite sprite = make_sprite(xrfg::built_in_arrow_template());
    // The pairs drawn after each frame.
    const auto run = [&](const char* name, const std::vector<Frame>& frames, bool gaze) {
        std::vector<ComPtr<ID3D12Resource>> sources;
        std::vector<ID3D12Resource*> source_pointers;
        for (const Frame& frame : frames) {
            StereoPattern image;
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                image[eye].resize(static_cast<std::size_t>(kWidth) * kHeight * kBytesPerPixel);
                for (UINT y = 0; y < kHeight; ++y)
                    for (UINT x = 0; x < kWidth; ++x) {
                        const RgbaBytes texel = cursor_background_texel(
                            (x + static_cast<UINT>(frame.view_shift)) % kCursorWidth, y % kCursorHeight, eye);
                        std::copy(texel.begin(), texel.end(), image[eye].begin() +
                            static_cast<std::ptrdiff_t>((static_cast<std::size_t>(y) * kWidth + x) * kBytesPerPixel));
                    }
            }
            if (frame.shown)
                draw_cursor_into(&image, kWidth, kHeight,
                    CursorPosition{frame.mouse[0] - frame.view_shift, frame.mouse[1]}, sprite);
            sources.push_back(create_source_texture(fixture, kWidth, kHeight));
            upload_pattern(fixture, sources.back().Get(), image);
            source_pointers.push_back(sources.back().Get());
        }
        std::array<ComPtr<ID3D12Resource>, 2> currents;
        std::array<ComPtr<ID3D12Resource>, 2> synthetics;
        for (auto& texture : currents) texture = create_source_texture(fixture, kWidth, kHeight);
        for (auto& texture : synthetics) texture = create_source_texture(fixture, kWidth, kHeight);
        std::array<ID3D12Resource*, 2> current_pointers{currents[0].Get(), currents[1].Get()};
        std::array<ID3D12Resource*, 2> synthetic_pointers{synthetics[0].Get(), synthetics[1].Get()};
        auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        require_hresult(history->initialize(fixture.device(), fixture.queue(),
            std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
            D3D12_RESOURCE_STATE_RENDER_TARGET), "cursor belief: history");
        xrfg::D3D12NvidiaOpticalFlowOptions flow{};
        flow.foveated_layers = gaze; // places by their tangents (kCursorFlagFoveatedFocus)
        xrfg::D3D12FrameSynthesizer synthesizer;
        require_hresult(synthesizer.initialize(fixture.device(), fixture.queue(), history,
            std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
            std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
            kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET, xrfg::D3D12OpticalFlowBackend::fidelity_fx, flow),
            "cursor belief: synthesizer");
        xrfg::D3D12SmoothCursorOptions options{};
        options.enabled = true;
        options.templates.push_back(xrfg::built_in_arrow_template());
        options.follow_mouse = true;
        require(synthesizer.set_smooth_cursor(options) == S_OK, "cursor belief: set_smooth_cursor");
        const std::shared_ptr<xrfg::D3D12FoveatedLink> link =
            gaze ? std::make_shared<xrfg::D3D12FoveatedLink>() : nullptr;
        std::vector<std::uint64_t> drawn;
        xrfg::D3D12SmoothCursorStats stats{};
        for (std::size_t index = 0; index < frames.size(); ++index) {
            const Frame& frame = frames[index];
            ReprojectionViews views = make_reprojection_views();
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                views[eye].image_rect = xrfg::D3D12ImageRect{0, 0, kWidth, kHeight};
                const float left = std::tan(views[eye].fov.angle_left);
                const float right = std::tan(views[eye].fov.angle_right);
                const float shift = (right - left) * static_cast<float>(frame.view_shift) / static_cast<float>(kWidth);
                if (frame.view_shift != 0) {
                    views[eye].fov.angle_left = std::atan(left + shift);
                    views[eye].fov.angle_right = std::atan(right + shift);
                }
            }
            if (gaze) synthesizer.set_foveated_link(link, true, 1000U * (index + 1U));
            synthesizer.note_cursor_position(frame.mouse[0], frame.mouse[1], 300'000U + index * 11U);
            xrfg::D3D12HistoryCaptureTicket capture{};
            xrfg::D3D12FrameSynthesisTicket ticket{};
            require_hresult(history->capture(static_cast<std::uint32_t>(index), &capture), "cursor belief: capture");
            require_hresult(history->commit(capture), "cursor belief: commit");
            const UINT output = static_cast<UINT>(index % 2U);
            if (!frame.pair) // as the layer does before a frame that starts a new history
                require_hresult(synthesizer.retire_previous(), "cursor belief: retire");
            require_hresult(frame.pair ? synthesizer.submit_pair(capture, views, views, 0, output, &ticket)
                                       : synthesizer.submit_prime(capture, views, output, &ticket),
                (std::string("cursor belief: submission of frame ") + std::to_string(index)).c_str());
            require_hresult(synthesizer.wait_for_previous_submission(kTestGateMs), "cursor belief: frame-start gate");
            fixture.drain_queue(60'000);
            require_hresult(synthesizer.smooth_cursor_stats(&stats), "cursor belief: stats");
            drawn.push_back(stats.drawn);
        }
        require_hresult(synthesizer.wait_for_idle(), "cursor belief: idle");
        require_hresult(history->invalidate(), "cursor belief: history invalidate");
        std::cout << "cursor belief, " << name << ": pairs drawn after each frame:";
        for (const std::uint64_t value : drawn) std::cout << ' ' << value;
        std::cout << " (of " << stats.pairs << "; not found " << stats.not_found << ", jump " << stats.jump << ")\n";
        return drawn;
    };
    std::vector<Frame> gap;
    for (int frame = 0; frame < 9; ++frame) {
        const int primed = std::clamp(frame - 2, 0, 3); // of frames 3, 4 and 5
        gap.push_back({{140 + frame * 8 + primed * 64, 200 + frame * 4}, frame != 0 && (frame < 3 || frame > 5)});
    }
    const std::vector<std::uint64_t> after_gap = run("a gap", gap, false);
    std::vector<Frame> gaze;
    for (int frame = 0; frame < 8; ++frame)
        gaze.push_back({{240 + frame * 8, 200 + frame * 4}, frame != 0, frame != 3, frame < 3 ? 0 : 150});
    const std::vector<std::uint64_t> after_gaze = run("a gaze step", gaze, true);
    require(after_gap[2] == 2U && after_gaze[2] == 2U, "cursor belief: the first two pairs were not drawn");
    require(after_gap[6] == 3U, "cursor belief: the first pair after a gap was searched at the old place");
    require(after_gap.back() == 5U, "cursor belief: a later pair after the gap was not drawn");
    require(after_gaze[5] == 3U, "cursor belief: a gaze step left the search at the old image's place");
    require(after_gaze.back() == 5U, "cursor belief: a later pair after the gaze step was not drawn");
}
