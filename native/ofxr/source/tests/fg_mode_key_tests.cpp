// DCS Control (0228, GitHub #68): the frame generation key's modes and the
// panel's lines for them.
#include "xrfg/diagnostic_overlay_model.hpp"
#include "xrfg/fg_mode_key.hpp"
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool pass, const std::string& message) { if (!pass) throw std::runtime_error(message); }
}

int main() {
    try {
        using namespace xrfg;
        // What a session runs.
        static_assert(current_fg_mode(true, true, 3) == FgMode::native);
        static_assert(current_fg_mode(false, true, 2) == FgMode::automatic);
        static_assert(current_fg_mode(false, false, 2) == FgMode::fixed2);
        static_assert(current_fg_mode(false, false, 3) == FgMode::fixed3);
        // The cycle: Native, Auto, 2x, Native; a fixed 3x goes to Native.
        static_assert(next_fg_mode(FgMode::native, true, FgMode::automatic) == FgMode::automatic);
        static_assert(next_fg_mode(FgMode::automatic, true, FgMode::automatic) == FgMode::fixed2);
        static_assert(next_fg_mode(FgMode::fixed2, true, FgMode::fixed2) == FgMode::native);
        static_assert(next_fg_mode(FgMode::fixed3, true, FgMode::fixed3) == FgMode::native);
        // Three presses from any mode come back to it (3x leaves the cycle).
        for (const auto start : {FgMode::native, FgMode::automatic, FgMode::fixed2}) {
            FgMode mode = start;
            for (int i = 0; i < 3; ++i) mode = next_fg_mode(mode, true, FgMode::automatic);
            require(mode == start, "the cycle has three steps");
        }
        // A session that holds its multiplier only pauses and resumes.
        static_assert(next_fg_mode(FgMode::fixed2, false, FgMode::fixed2) == FgMode::native);
        static_assert(next_fg_mode(FgMode::native, false, FgMode::fixed2) == FgMode::fixed2);
        static_assert(next_fg_mode(FgMode::native, false, FgMode::fixed3) == FgMode::fixed3);
        static_assert(next_fg_mode(FgMode::native, false, FgMode::native) == FgMode::fixed2);
        // The panel's line after the key.
        require(fg_mode_label(FgMode::native) == "Frame generation: Native (1x)", "native label");
        require(fg_mode_label(FgMode::automatic) == "Frame generation: Auto", "auto label");
        require(fg_mode_label(FgMode::fixed2) == "Frame generation: 2x", "2x label");
        require(fg_mode_label(FgMode::fixed3) == "Frame generation: 3x", "3x label");
        require(fg_mode_label(FgMode::native).size() <= diagnostic_panel_columns(kDiagnosticPanelWidth), "the line fits");
        // The Framegen line while Native pauses generation.
        DiagnosticInputs in{};
        in.generation = {true, false, true, false, false, 2};
        DiagnosticColor color{};
        require(format_generation_line(in, color) == "Framegen: off" && color == DiagnosticColor::grey, "off stays off");
        in.generation.native = true;
        require(format_generation_line(in, color) == "Framegen: native 1x" && color == DiagnosticColor::green, "native line");
        // The strip shown alone holds the first line and fits the rasteriser's margins.
        require(kDiagnosticPanelFlashHeight >= 30 && kDiagnosticPanelFlashHeight < kDiagnosticPanelHeight, "flash strip");
        const auto pixels = rasterize_diagnostic_panel(kDiagnosticPanelWidth, kDiagnosticPanelHeight,
            {{fg_mode_label(FgMode::native), DiagnosticColor::white}}, false);
        bool ink_in_strip = false, ink_below = false;
        for (std::uint32_t y = 0; y < kDiagnosticPanelHeight; ++y)
            for (std::uint32_t x = 0; x < kDiagnosticPanelWidth; ++x)
                if (pixels[static_cast<std::size_t>(y) * kDiagnosticPanelWidth + x] != 0x99000000u)
                    (y < kDiagnosticPanelFlashHeight ? ink_in_strip : ink_below) = true;
        require(ink_in_strip && !ink_below, "the key's line is drawn inside the strip");
        std::cout << "Frame generation key modes, labels and panel strip passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
