#pragma once
// DCS Control (0149): the three ofxr_bridge.ini values the FPS overlay reads at
// each refresh ([overlay] position and panel_position, [ofxr] foveated_layers),
// read by one function, so the live ini watcher (off the render thread, only
// when the file changed) and the overlay's own fallback read them the same way.
#include <array>
#include <filesystem>

namespace xrfg {

struct OverlayIniValues {
    // As GetPrivateProfileStringW leaves them in a 32-character buffer
    // (defaults upper_right and off).
    std::array<wchar_t, 32> position{};
    std::array<wchar_t, 32> panel_position{};
    // As GetPrivateProfileIntW reads it (missing: 0), as 0 or 1; -1 not read.
    int foveated_layers{-1};
};

// The positions, and foveated_layers too when `foveated_layers` is set: the
// reads the overlay made before 0149 (openxr_fps_overlay.cpp).
void read_overlay_ini_values(
    const std::filesystem::path& ini, OverlayIniValues& values, bool foveated_layers) noexcept;

// Where an overlay takes the values from instead of the file: true and
// `values` filled (all three), or false (no current reading: the overlay
// reads the file itself, as before 0149).
using OverlayIniSource = bool (*)(OverlayIniValues& values) noexcept;

} // namespace xrfg
