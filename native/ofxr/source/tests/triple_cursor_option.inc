// DCS Control: 3X with the smooth cursor and an option of its own pipeline. Part of d3d12_history_tests.cpp.
// 3X composes both generated images of both eyes in one pass (NVIDIA). With an
// option that has a pipeline of its own on, the cursor's redraw after the first
// eye must not leave the plain one bound for the second: away from the cursor
// both eyes are, byte for byte, what they are without the cursor.
void test_triple_cursor_keeps_the_option(D3D12WarpFixture& fixture) {
    xrfg::D3D12NvidiaOpticalFlowOptions plain{};
    plain.foveated_layers = true;
    xrfg::D3D12NvidiaOpticalFlowOptions sharp = plain;
    sharp.fg_quality = xrfg::kFgQualitySharpComposition;
    CursorScenario with{};
    with.triple = true;
    with.yaw = 0.03F;
    CursorScenario without = with;
    without.feature = false;
    const auto run = [&](const xrfg::D3D12NvidiaOpticalFlowOptions& options, const CursorScenario& scenario) {
        return run_cursor_scenario(fixture, xrfg::D3D12OpticalFlowBackend::nvidia, options, scenario);
    };
    const CursorRun cursor = run(sharp, with);
    const CursorRun none = run(sharp, without);
    const CursorRun without_option = run(plain, without);
    require(cursor.stats.drawn == 1, "3X cursor with an option: the cursor was not redrawn");
    // Bytes that differ away from the cursor's places in the two frames.
    const auto differing = [&](const CursorRun& a, const CursorRun& b, UINT output, UINT eye) {
        constexpr int kReach = 48;
        const CursorPosition from = with.previous[eye];
        std::size_t count = 0;
        for (int y = 0; y < static_cast<int>(kCursorHeight); ++y)
            for (int x = 0; x < static_cast<int>(kCursorWidth); ++x) {
                if (x >= from[0] - kReach && x < from[0] + with.motion[0] + 32 + kReach &&
                    y >= from[1] - kReach && y < from[1] + with.motion[1] + 32 + kReach) continue;
                const std::size_t at = (static_cast<std::size_t>(y) * kCursorWidth + static_cast<std::size_t>(x)) *
                    kBytesPerPixel;
                for (std::size_t channel = 0; channel < kBytesPerPixel; ++channel)
                    count += a.synthetic[output][eye][at + channel] != b.synthetic[output][eye][at + channel];
            }
        return count;
    };
    std::array<std::array<std::size_t, kEyeCount>, 2> wrong{};
    for (UINT output = 0; output < 2U; ++output)
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            wrong[output][eye] = differing(cursor, none, output, eye);
            const std::size_t option = differing(none, without_option, output, eye);
            std::cout << "3X cursor with sharp_composition: output " << output << " eye " << eye << ": "
                      << wrong[output][eye] << " bytes away from the cursor not as without it (the option changes "
                      << option << ")\n";
            require(option > 100, "3X cursor with an option: the option changes nothing here, this proves nothing");
        }
    require(wrong == std::array<std::array<std::size_t, kEyeCount>, 2>{},
        "3X cursor with an option: an eye was composed without the option");
}
