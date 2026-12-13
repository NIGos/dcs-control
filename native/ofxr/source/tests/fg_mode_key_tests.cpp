// DCS Control (0228, GitHub #68): the frame generation key's modes and the
// panel's lines for them.
#include "xrfg/control_retry.hpp" // DCS Control (0232)
#include "xrfg/diagnostic_overlay_model.hpp"
#include "xrfg/fg_mode_key.hpp"
#include <windows.h>
#include <winerror.h>
#include <cstdint>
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
        // DCS Control (0232): the key's line is drawn only while the panel is
        // hidden; on a visible panel (its Framegen line names the mode) it
        // neither pushes the last line off nor shifts the others.
        {
            DiagnosticInputs full{};
            full.generation = {true, true, true, false, false, 2};
            full.show_vram = true;
            full.vram = {true, 6ULL << 30, 7ULL << 30, 24ULL << 30, 32ULL << 30};
            full.engine = {true, kEngineRunning | kEngineOn | (13ULL << 8)};
            full.pupil = {true, kPupilRunning | kPupilOn | kPupilGaze | (32ULL << 8)};
            full.hotkey = {0x7B, 6}; // Alt+Shift+F12
            const std::string flash = fg_mode_label(FgMode::automatic);
            const auto plain = format_diagnostic_lines(full);
            const auto visible = diagnostic_panel_lines(full, flash, true);
            require(visible.size() == plain.size() && !visible.empty(), "visible: the panel's own lines only");
            for (std::size_t i = 0; i < visible.size(); ++i)
                require(visible[i].text == plain[i].text && visible[i].text != flash, "visible: no line inserted or shifted");
            require(visible.back().text.find(": hide") != std::string::npos, "visible: the hide hint stays last");
            const auto hidden = diagnostic_panel_lines(full, flash, false);
            require(hidden.size() == 1 && hidden[0].text == flash && hidden[0].color == DiagnosticColor::white,
                "hidden: the key's line alone");
            require(diagnostic_panel_lines(full, "", false).empty(), "hidden without a line: nothing");
        }
        // DCS Control (0232): a control change whose GPU wait ran out.
        static_assert(is_plain_wait_timeout(static_cast<std::int32_t>(0x800705B4u)));
        static_assert(is_plain_wait_timeout(static_cast<std::int32_t>(0x80070102u)));
        require(is_plain_wait_timeout(HRESULT_FROM_WIN32(ERROR_TIMEOUT)), "ERROR_TIMEOUT is a plain time-out");
        require(is_plain_wait_timeout(HRESULT_FROM_WIN32(WAIT_TIMEOUT)), "WAIT_TIMEOUT is a plain time-out");
        require(!is_plain_wait_timeout(DXGI_ERROR_DEVICE_REMOVED), "a removed device is not");
        require(!is_plain_wait_timeout(E_FAIL) && !is_plain_wait_timeout(S_OK) &&
                !is_plain_wait_timeout(HRESULT_FROM_WIN32(ERROR_BUSY)) &&
                !is_plain_wait_timeout(HRESULT_FROM_WIN32(ERROR_IO_INCOMPLETE)), "other failures are not");
        {
            ControlRetry retry;
            constexpr std::int64_t s = 1'000'000'000;
            require(!retry.pending() && retry.may_attempt(0), "idle: a change is tried at once");
            require(retry.timed_out(10 * s), "the first time-out of a burst is logged");
            require(retry.pending() && retry.attempts() == 1, "pending after a time-out");
            require(!retry.may_attempt(10 * s) && !retry.may_attempt(10 * s + s / 2 - 1), "not again before 0.5 s");
            require(retry.may_attempt(10 * s + s / 2), "again after 0.5 s");
            require(!retry.timed_out(11 * s), "a later time-out of the burst is not logged");
            require(retry.next_attempt_ns() == 12 * s, "then 1 s");
            require(!retry.timed_out(12 * s) && retry.next_attempt_ns() == 14 * s, "then 2 s");
            require(!retry.timed_out(14 * s) && retry.next_attempt_ns() == 18 * s, "then 4 s");
            require(!retry.timed_out(18 * s) && retry.next_attempt_ns() == 22 * s, "and 4 s from then on");
            require(retry.settled() == 5, "the burst's time-outs counted");
            require(!retry.pending() && retry.may_attempt(22 * s - 1), "settled: tried at once again");
            require(retry.settled() == 0, "no burst, nothing counted");
            require(retry.timed_out(30 * s) && retry.next_attempt_ns() == 30 * s + s / 2, "a new burst starts at 0.5 s");
        }
        std::cout << "Frame generation key modes, labels, panel strip and control retry passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
