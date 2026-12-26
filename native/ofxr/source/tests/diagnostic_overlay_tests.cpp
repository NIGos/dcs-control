// DCS VR Control diagnostic panel: status ABI, hotkey, toggle, text and placement.
#include "xrfg/diagnostic_overlay_model.hpp"
#include <cmath>
#include <cstring>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>

namespace {
void require(bool pass, const std::string& message) { if (!pass) throw std::runtime_error(message); }
xrfg::DcsVrStatusV1 status(std::uint32_t flags) {
    xrfg::DcsVrStatusV1 s{};
    s.magic = xrfg::kDcsVrStatusMagic; s.version = xrfg::kDcsVrStatusVersion; s.structure_size = sizeof(s);
    s.flags = flags | xrfg::dcsvr_graphics_ready;
    return s;
}
xrfg::DiagnosticInputs inputs() {
    xrfg::DiagnosticInputs in;
    in.output_fps = 89.6f; in.app_fps = 44.8f; in.generating = true;
    in.generation = {true, true, true, false, false, 2};
    in.cheeky_present = in.cheeky_fresh = true;
    in.cheeky = status(xrfg::dcsvr_nr_enabled | xrfg::dcsvr_quad_focus);
    in.cheeky.nr_evaluations_per_second = 90; in.cheeky.focus_views_mapped = 2; in.cheeky.nr_gpu_ms = 1.84f;
    return in;
}
std::string dlss(const xrfg::DiagnosticInputs& in, xrfg::DiagnosticColor expected) {
    xrfg::DiagnosticColor color{};
    auto text = xrfg::format_dlss_line(in, color);
    require(color == expected, "DLSS line colour for: " + text);
    return text;
}
std::string generation(const xrfg::DiagnosticInputs& in, xrfg::DiagnosticColor expected) {
    xrfg::DiagnosticColor color{};
    auto text = xrfg::format_generation_line(in, color);
    require(color == expected, "Framegen line colour for: " + text);
    return text;
}
}

int main() {
    try {
        using namespace xrfg;
        using C = DiagnosticColor;
        // ABI pinned identically by native/cheeky/source/src/dcs_status_block.hpp.
        require(sizeof(DcsVrStatusV1) == 128 && offsetof(DcsVrStatusV1, reason) == 72 &&
            kDcsVrStatusMagic == 0x53525644U, "status ABI");

        // Sequence-counter read: settled copy only, V1 only.
        DcsVrStatusV1 shared = status(dcsvr_nr_enabled), read{};
        shared.sequence = 4; shared.nr_evaluations_per_second = 90;
        std::memset(shared.reason, 'x', sizeof(shared.reason)); // unterminated on purpose
        require(load_dcsvr_status(shared, read) && read.nr_evaluations_per_second == 90 &&
            std::strlen(read.reason) == sizeof(read.reason) - 1, "settled status not read or not terminated");
        shared.sequence = 5;
        require(!load_dcsvr_status(shared, read), "torn status accepted");
        shared.sequence = 6; shared.structure_size = 64;
        require(!load_dcsvr_status(shared, read), "foreign status size accepted");

        // DCS Control (0013): the engine optimizations line.
        {
            auto in = inputs();
            const auto engine = [&](std::uint64_t bits, C expected) {
                in.engine = {true, bits};
                C color{};
                auto text = format_engine_line(in, color);
                require(color == expected, "Engine line colour for: " + text);
                return text;
            };
            in.engine_hotkey = {0x7A, 6}; // Alt+Shift+F11
            require(engine(kEngineRunning | kEngineOn | (13ULL << 8), C::green) == "Engine Opt.: ON (13)", "engine on");
            require(engine(kEngineRunning | (13ULL << 8), C::grey) == "Engine Opt.: OFF (Alt+Shift+F11)", "engine off in flight");
            require(engine(kEngineRunning | kEngineOn | kEngineLatched | (12ULL << 8) | (1ULL << 16), C::amber) == "Engine Opt.: ON, 1 turned off", "engine latched");
            require(engine(0, C::grey) == "Engine Opt.: starting", "engine not ready");
            // 0042: warming up (bit 3), grey, whatever the counts say meanwhile; OFF in flight still wins.
            require(engine(kEngineRunning | kEngineOn | kEngineWarming | (12ULL << 8) | (17ULL << 24), C::grey) ==
                "Engine Opt.: warming up", "engine warming up");
            require(engine(kEngineRunning | kEngineWarming | (12ULL << 8), C::grey) ==
                "Engine Opt.: OFF (Alt+Shift+F11)", "off in flight wins over warming up");
            // 0069: the warm-up percent (bits 44-50) when bit 51 says it is valid; an older module sends neither.
            require(engine(kEngineRunning | kEngineOn | kEngineWarming | kEngineWarmValid | (60ULL << kEngineWarmPercentShift), C::grey) ==
                "Engine Opt.: warming up 60%", "warming up with a percent");
            require(engine(kEngineRunning | kEngineOn | kEngineWarming | (60ULL << kEngineWarmPercentShift), C::grey) ==
                "Engine Opt.: warming up", "a percent without the valid bit is ignored");
            require(engine(kEngineRunning | kEngineOn | kEngineWarming | kEngineWarmValid, C::grey) ==
                "Engine Opt.: warming up 0%", "warming up at 0%");
            require(engine(kEngineRunning | kEngineOn | kEngineWarmValid | kEnginePrewarm | (40ULL << kEngineWarmPercentShift) | (17ULL << 8) | (17ULL << 24), C::green) ==
                "Engine Opt.: all 17 on", "a menu prewarm alone keeps the counts line");
            // 0028: Perception only (bit 38): the engine optimizations are off by design, so no line.
            require(engine(kEngineRunning | kEnginePerceptionOnly, C{}).empty(), "perception only: no engine line");
            // 0014: all, some or none of the optimizations switched on in the ini.
            const auto count = [](std::uint64_t active, std::uint64_t latched, std::uint64_t configured) {
                return kEngineRunning | kEngineOn | (active << 8) | (latched << 16) | (configured << 24) | (latched ? kEngineLatched : 0);
            };
            require(engine(count(17, 0, 17), C::green) == "Engine Opt.: all 17 on", "all on");
            require(engine(count(12, 0, 17), C::amber) == "Engine Opt.: 12 of 17 on", "some on");
            require(engine(count(15, 1, 17), C::amber) == "Engine Opt.: 15 of 17 on, 1 turned off", "some turned off");
            require(engine(count(0, 0, 17), C::red) == "Engine Opt.: none on", "none on");
            require(engine(count(0, 0, 17) & ~kEngineOn, C::grey) == "Engine Opt.: OFF (Alt+Shift+F11)", "off in flight wins");
            in.engine = {};
            C color{};
            require(format_engine_line(in, color).empty(), "no line without the module");
            const auto with = [&](bool known) { in.engine = {known, kEngineRunning | kEngineOn | (13ULL << 8)}; return format_diagnostic_lines(in).size(); };
            require(with(true) == with(false) + 1, "the engine line is added only with the module");
        }

        // DCS Control (0229, GitHub #73): what turned itself off, by name.
        {
            std::string names[64];
            names[1] = names[10] = "Faster shadow drawing";
            names[14] = "Multi-threaded shadows";
            names[21] = "Skip hidden water";
            require(engine_off_names((1ULL << 1) | (1ULL << 10) | (1ULL << 21), names) ==
                std::vector<std::string>{"Faster shadow drawing", "Skip hidden water"}, "names: distinct, in bit order");
            require(engine_off_names(1ULL << 40, names) == std::vector<std::string>{"another optimization"},
                "names: a bit without a name");
            require(engine_off_names(0, names).empty(), "names: none off");

            // Tracker: shown 10 s from the first refresh that sees it, ended by a toggle, announced once.
            EngineOffTracker t;
            t.update(0, 1000);
            require(t.message(1000) == 0, "tracker: nothing off, no message");
            t.update(1ULL << 14, 2000);
            require(t.message(2000) == (1ULL << 14) && t.message(2000 + kEngineOffMessageMs - 1) == (1ULL << 14),
                "tracker: a part that turns off is shown for 10 s");
            require(t.message(2000 + kEngineOffMessageMs) == 0, "tracker: the message clears after 10 s");
            t.update(1ULL << 14, 13000);
            require(t.message(13000) == 0, "tracker: a part announced once is not shown again while it stays off");
            t.update((1ULL << 14) | (1ULL << 21), 14000);
            require(t.message(14000) == (1ULL << 21), "tracker: a second part gets its own message");
            t.update((1ULL << 14) | (1ULL << 21) | (1ULL << 1), 15000);
            require(t.message(15000) == ((1ULL << 21) | (1ULL << 1)) && t.message(24999) != 0 && t.message(25000) == 0,
                "tracker: a part turning off while a message shows joins it and restarts the 10 s");
            t.update(1ULL << 14, 16000);
            require(t.message(16000) == 0, "tracker: a part back on leaves the message");
            t.update((1ULL << 14) | (1ULL << 21), 30000);
            require(t.message(30000) == (1ULL << 21), "tracker: a part back on is announced again when it turns off again");
            t.panel_toggled();
            require(t.message(30001) == 0, "tracker: toggling the panel ends the message");
            t.update((1ULL << 14) | (1ULL << 21), 31000);
            require(t.message(31000) == 0, "tracker: what a toggle cleared stays announced");

            // The message line.
            auto in = inputs();
            C color{};
            require(format_engine_off_line(in, color).empty(), "off line: none without the module");
            in.engine_off = {true, {"Multi-threaded shadows"}, {}};
            require(format_engine_off_line(in, color).empty(), "off line: none when nothing turned off lately");
            in.engine_off.message = {"Multi-threaded shadows", "Skip hidden water"};
            require(format_engine_off_line(in, color) == "Turned off: Multi-threaded shadows, Skip hidden water" &&
                color == C::amber, "off line: names, amber");
            in.engine_off.message = {"Multi-threaded G-buffer", "Multi-threaded shadows", "Skip duplicate texture requests",
                "Faster object culling"};
            const auto cut = format_engine_off_line(in, color);
            require(cut == "Turned off: Multi-threaded G-buffer, Multi-threaded shadows +2 more" ||
                cut == "Turned off: Multi-threaded G-buffer +3 more", "off line: cut with a count: " + cut);
            require(cut.size() <= diagnostic_panel_columns(kDiagnosticPanelWidth), "off line: fits the panel: " + cut);
            const auto lines = format_diagnostic_lines(in);
            in.engine_off.message.clear();
            require(lines.size() == format_diagnostic_lines(in).size() + 1, "off line: added only while it has names");

            // The Engine line counts distinct names off where the module names them.
            const auto bits = kEngineRunning | kEngineOn | (17ULL << 8) | (17ULL << 24);
            in.engine = {true, bits};
            in.engine_off = {true, {"Skip hidden water"}, {}};
            require(format_engine_line(in, color) == "Engine Opt.: 17 on, 1 turned off" && color == C::amber,
                "engine line: a status-line part off makes the count amber");
            in.engine = {true, kEngineRunning | kEngineOn | kEngineLatched | (14ULL << 8) | (2ULL << 16) | (17ULL << 24)};
            in.engine_off = {true, {"Faster shadow drawing"}, {}};
            require(format_engine_line(in, color) == "Engine Opt.: 14 of 17 on, 1 turned off",
                "engine line: two shadow parts latched are one name");
            in.engine_off = {true, {}, {}};
            in.engine = {true, bits};
            require(format_engine_line(in, color) == "Engine Opt.: all 17 on" && color == C::green,
                "engine line: nothing off, all on");
            in.engine_off = {};
            in.engine = {true, kEngineRunning | kEngineOn | kEngineLatched | (14ULL << 8) | (2ULL << 16) | (17ULL << 24)};
            require(format_engine_line(in, color) == "Engine Opt.: 14 of 17 on, 2 turned off",
                "engine line: an older module keeps its own count");
        }

        // DCS Control (0015): the pupil shift line.
        {
            auto in = inputs();
            const auto pupil = [&](std::uint64_t bits, C expected) {
                in.pupil = {true, bits};
                C color{};
                auto text = format_pupil_line(in, color);
                require(color == expected, "Pupil line colour for: " + text);
                return text;
            };
            in.pupil_hotkey = {0x79, 5}; // Ctrl+Shift+F10
            const auto on = kPupilRunning | kPupilOn | kPupilGaze | kPupilRestored | (32ULL << 8);
            require(pupil(on, C::green) == "Pupil shift: ON, 3.2 mm", "pupil on");
            require(pupil(on & ~kPupilOn, C::grey) == "Pupil shift: OFF (Ctrl+Shift+F10)", "pupil off in flight");
            require(pupil(kPupilRunning | kPupilOn, C::amber) == "Pupil shift: no gaze", "pupil without gaze");
            require(pupil(on | kPupilSimulated, C::amber) == "Pupil shift: ON, simulated gaze", "pupil simulated");
            require(pupil(on & ~kPupilRestored, C::amber) == "Pupil shift: ON, poses not restored", "pupil not restored");
            require(pupil(0, C::grey) == "Pupil shift: starting", "pupil not ready");
            const auto with = [&](bool known) { in.pupil = {known, on}; return format_diagnostic_lines(in).size(); };
            require(with(true) == with(false) + 1, "the pupil line is added only with the layer");

            // DCS Control (0017): Depth boost on the same line, or alone.
            in.depth_hotkey = {0x79, 6}; // Alt+Shift+F10
            const auto boost = kDepthEnabled | kDepthOn | kDepthSource | (32ULL << 16) | (2ULL << 24);
            require(pupil(on | boost, C::green) == "Pupil shift: ON, 3.2 mm; Depth x1.32 far", "both");
            require(pupil(on | (boost & ~(0xFFULL << 16) & ~(3ULL << 24)) | (1ULL << 24), C::green) == "Pupil shift: ON, 3.2 mm; Depth x1.00 cockpit", "both, cockpit");
            require(pupil(on | (boost & ~kDepthOn), C::green) == "Pupil shift: ON, 3.2 mm; Depth OFF", "depth switched off");
            require(pupil(on | (boost | kDepthConstant), C::amber) == "Pupil shift: ON, 3.2 mm; Depth no depth", "shared gaze");
            const auto alone = kPupilRunning | kPupilDisabled | kPupilRestored | boost;
            require(pupil(alone, C::green) == "Depth boost: x1.32 far", "depth alone");
            require(pupil((alone & ~(0xFFULL << 16)) | (5ULL << 16), C::green) == "Depth boost: x1.05 far", "two decimals");
            require(pupil(alone & ~kDepthSource, C::grey) == "Depth boost: waiting", "no vergence yet");
            require(pupil((alone & ~kDepthSource) | (2ULL << kDepthFixSourceShift), C::green) == "Depth boost: x1.32 far", "the scene depth drives it without vergence");
            require(pupil(alone | kDepthConstant, C::amber) == "Depth boost: no depth (shared gaze)", "no depth");
            require(pupil(alone & ~kDepthOn, C::grey) == "Depth boost: OFF (Alt+Shift+F10)", "depth off in flight");
            require(pupil(kPupilDisabled | kDepthEnabled, C::grey) == "Depth boost: starting", "depth not ready");
            in.pupil = {true, kPupilRunning | kPupilDisabled};
            C none{};
            require(format_pupil_line(in, none).empty(), "neither: no line");
            const auto lines = [&](std::uint64_t bits) { in.pupil = {true, bits}; return format_diagnostic_lines(in).size(); };
            require(lines(on | boost) == lines(on) && lines(alone) == lines(on), "one line either way");

            // DCS Control (0018): the eye distance rendered now, and the periphery line.
            in.ipd = {true, 6560ULL | (7742ULL << 16) | (120ULL << 32) | (1ULL << 48)};
            require(pupil(alone, C::green) == "Depth boost: x1.32 far, IPD 77.4 mm", "depth with the eye distance");
            require(pupil(on | boost, C::green) == "Pupil shift: ON, 3.2 mm; Depth x1.32 far, IPD 77.4 mm", "both with the eye distance");
            const auto cockpit = (on | boost | kPupilSimulated) & ~(3ULL << 24) | (1ULL << 24);
            require(pupil(cockpit, C::amber) == "Pupil shift: ON, simulated gaze; Depth x1.32 cockpit", "too long: the IPD is dropped, not cut");
            in.ipd = {true, 0};
            require(pupil(alone, C::green) == "Depth boost: x1.32 far", "eye distance not known yet");
            in.ipd = {};
            const auto periphery = [&](bool known, std::uint64_t bits, C expected) {
                in.periphery = {known, bits};
                C color{};
                auto text = format_periphery_line(in, color);
                if (!text.empty()) require(color == expected, "Periphery colour for: " + text);
                return text;
            };
            const auto valid = kPeripheryValid;
            require(periphery(true, valid | kPeripheryOn | 2ULL | (50ULL << 8) | (88ULL << 16) | (3ULL << 32), C::green) == "Periphery: ON 0.50, 88 fps", "periphery on");
            require(periphery(true, valid | kPeripheryOn | (5ULL << 8), C::amber) == "Periphery: ON, not filtering", "periphery idle");
            require(periphery(true, valid, C::grey) == "Periphery: OFF", "periphery off");
            require(periphery(true, 0, C::grey) == "Periphery: starting", "before the first frame");
            in.periphery = {true, valid | kPeripheryOn | (88ULL << 16), true};
            { C color{}; require(format_periphery_line(in, color) == "Periphery: not updating" && color == C::amber, "stale status"); }
            require(periphery(false, 0, C::grey).empty(), "no bundled Quad Views: no line");
            const auto rows = [&](bool known) { in.periphery = {known, kPeripheryValid | kPeripheryOn | (40ULL << 16)}; return format_diagnostic_lines(in).size(); };
            require(rows(true) == rows(false) + 1, "the periphery line is added only with the export");
            in.periphery = {};

            // DCS Control (0023): the Far depth line.
            const auto far = [&](bool known, std::uint64_t bits, C expected) {
                in.far_depth = {known, bits};
                C color{};
                auto text = format_far_depth_line(in, color);
                if (!text.empty()) require(color == expected, "Far depth colour for: " + text);
                return text;
            };
            require(far(true, kFarDepthOn | kFarDepthValid, C::green) == "Far depth: ON", "far depth on");
            require(far(true, kFarDepthOn | kFarDepthHeld, C::green) == "Far depth: ON", "held field");
            require(far(true, kFarDepthOn, C::grey) == "Far depth: waiting for engine", "no engine depth yet");
            require(far(true, 0, C::grey).empty() && far(false, kFarDepthOn, C::grey).empty(), "off or absent: no line");
            // 0024: the extended status.
            const auto far2 = [&](std::uint64_t bits, C expected) {
                in.far_depth = {true, bits, true};
                C color{};
                auto text = format_far_depth_line(in, color);
                require(color == expected, "Far depth colour for: " + text);
                return text;
            };
            in.far_depth_hotkey = {0x77, 6}; // Alt+Shift+F8
            // DCS Control (0026): the dual camera inside the Depth boost line.
            {
                DiagnosticInputs d{};
                d.pupil = {true, kPupilRunning | kPupilDisabled | kDepthEnabled | kDepthOn | kDepthSource | (30ULL << 16) | (2ULL << 24)};
                C color{};
                require(format_pupil_line(d, color) == "Depth boost: x1.30 far" && color == C::green, "no dual camera: as before");
                d.dual_camera = {true, kDualCameraConfigured | kDualCameraOn | (130ULL << 8) | (88ULL << 16)};
                require(format_pupil_line(d, color) == "Depth boost: x1.30 far (dual camera)" && color == C::green, "dual camera on");
                d.dual_camera = {true, kDualCameraConfigured};
                require(format_pupil_line(d, color) == "Depth boost: x1.30 far, no dual camera" && color == C::amber, "boosting without the dual camera");
                d.dual_camera = {true, kDualCameraConfigured | kDualCameraWaiting};
                require(format_pupil_line(d, color) == "Depth boost: x1.30 far" && color == C::green, "waiting for Depth boost's scale");
                // 0028: an external view (F2, F10) has no cockpit to correct: no warning.
                d.dual_camera = {true, kDualCameraConfigured | kDualCameraNoCockpit};
                require(format_pupil_line(d, color) == "Depth boost: x1.30 far" && color == C::green, "external view: no dual camera warning");
                const auto lines = format_diagnostic_lines(d);
                for (const auto& line : lines) require(line.text.rfind("Dual camera", 0) != 0, "no separate line");
                // 0027: with Pupil shift too, the warning still fits the panel.
                d.pupil.bits = (d.pupil.bits & ~kPupilDisabled) | (31ULL << 8);
                d.dual_camera = {true, kDualCameraConfigured};
                const auto both = format_pupil_line(d, color);
                require(both.size() <= diagnostic_panel_columns(kDiagnosticPanelWidth) && both.find("no dual camera") != std::string::npos, "fits with Pupil shift: " + both);
            }
            const auto running = kFarDepthOn | 2ULL | kFarDepthValid | (100ULL << 8) | (88ULL << 16) | (12ULL << 32);
            require(far2(running, C::green) == "Far depth: ON, 88 fps, HUD 12%", "full gain shows just ON");
            require(far2((running & ~(0xFFULL << 8)) | (35ULL << 8), C::green) == "Far depth: ON 35%, 88 fps, HUD 12%", "ramping gain");
            require(far2((running & ~(0xFFULL << 32)) | (76ULL << 32), C::amber) == "Far depth: ON, 88 fps, HUD 76%", "too much taken as HUD");
            require(far2((running & ~(0xFFULL << 32)) | (255ULL << 32), C::green) == "Far depth: ON, 88 fps", "coverage unknown");
            require(far2(2ULL | (1ULL << 4), C::grey) == "Far depth: OFF (Alt+Shift+F8)", "switched off by its key");
            require(far2(kFarDepthOn | 2ULL, C::grey) == "Far depth: waiting for engine", "no depth yet");
            // 0137 (#53): the engine reports MSAA depth.
            require(far2(kFarDepthOn | 2ULL | kFarDepthMsaa, C::grey) == "Far depth: off with MSAA", "MSAA reported");
            require(far2(running | kFarDepthMsaa, C::green) == "Far depth: ON, 88 fps, HUD 12%", "depth valid wins over a stale MSAA bit");
            require(far2(2ULL | (1ULL << 4) | kFarDepthMsaa, C::grey) == "Far depth: OFF (Alt+Shift+F8)", "the key's OFF first");
            in.far_depth = {true, kFarDepthOn | kFarDepthMsaa, false};
            {
                C color{};
                require(format_far_depth_line(in, color) == "Far depth: waiting for engine", "the older 32-bit status has no MSAA bit");
            }
            in.far_depth = {};
            in.far_depth = {};
        }

        // Hotkey: same format as DCSVR_NR_HOTKEY.
        DiagnosticHotkey key{};
        require(parse_diagnostic_hotkey("123:6", key) && key.virtual_key == 123 && key.modifiers == 6, "Alt+Shift+F12 not parsed");
        for (const char* bad : {"0:0", "", "123", ":6", "123:", "123:8", "255:1", "12a:1", "12345:1", "-1:2"})
            require(!parse_diagnostic_hotkey(bad, key), std::string("invalid hotkey accepted: ") + bad);
        require(diagnostic_hotkey_label({0x7B, 6}) == "Alt+Shift+F12", "label F12");
        require(diagnostic_hotkey_label({0x24, 7}) == "Ctrl+Alt+Shift+Home", "label Home");
        require(diagnostic_hotkey_label({0x79, 7}) == "Ctrl+Alt+Shift+F10", "label F10");
        require(diagnostic_hotkey_label({0x2D, 5}) == "Ctrl+Shift+Insert", "label Insert");
        require(diagnostic_hotkey_label({}).empty(), "label of no key");
        const auto held = [](std::set<unsigned> keys) { return [keys](unsigned k) { return keys.count(k) != 0; }; };
        const DiagnosticHotkey alt_shift_f12{0x7B, 6};
        require(diagnostic_hotkey_down(alt_shift_f12, held({0x7B, 0x12, 0x10})), "Alt+Shift+F12 not detected");
        require(!diagnostic_hotkey_down(alt_shift_f12, held({0x7B, 0x11, 0x10})), "Ctrl+Shift+F12 (DLSS 5 toggle) fired the panel");
        require(!diagnostic_hotkey_down(alt_shift_f12, held({0x7B, 0x11, 0x12, 0x10})), "extra Ctrl accepted");
        require(!diagnostic_hotkey_down(alt_shift_f12, held({0x12, 0x10})), "modifiers alone fired");
        require(!diagnostic_hotkey_down({}, held({0x7B, 0x12, 0x10})), "disabled hotkey fired");
        // The rule every in-flight key follows (xrfg/dcsvr_keys.h). AltGr: Right Alt with a Left Ctrl of Windows' own.
        const auto alt_gr_shift_f12 = held({0x7B, 0xA5, 0x12, 0xA2, 0x11, 0xA0, 0x10});
        require(diagnostic_hotkey_down(alt_shift_f12, alt_gr_shift_f12), "AltGr+Shift+F12 is not Alt+Shift+F12");
        require(diagnostic_hotkey_down({0x7B, 7}, alt_gr_shift_f12), "a key saved from AltGr as Ctrl+Alt+Shift+F12 stopped working");
        require(!diagnostic_hotkey_down({0x7B, 5}, alt_gr_shift_f12), "AltGr+Shift+F12 fired Ctrl+Shift+F12");
        require(!diagnostic_hotkey_down(alt_shift_f12, held({0x7B, 0xA4, 0x12, 0xA2, 0x11, 0xA0, 0x10})), "Ctrl+Alt+Shift+F12 fired Alt+Shift+F12");
        const auto behind = [] { return false; };
        require(diagnostic_hotkey_for_dcs(alt_shift_f12, behind), "Alt+Shift+F12 dead with another window in front");
        DiagnosticHotkey button{};
        button.joy_button = 7;
        for (const DiagnosticHotkey& simple : {DiagnosticHotkey{0x24, 0}, DiagnosticHotkey{0x43, 1}, button})
            require(!diagnostic_hotkey_for_dcs(simple, behind) && diagnostic_hotkey_for_dcs(simple, [] { return true; }),
                    "a simple key or a button works only while DCS is in front");

        // Toggle: edge-triggered, foreground only, starts as configured.
        DiagnosticToggle toggle;
        require(!toggle.visible(), "starts hidden by default");
        require(!toggle.poll(true, false) && !toggle.visible(), "background press toggled");
        require(!toggle.poll(false, true), "release toggled");
        require(toggle.poll(true, true) && toggle.visible(), "press did not show");
        require(!toggle.poll(true, true) && toggle.visible(), "held key repeated");
        toggle.poll(false, true);
        require(toggle.poll(true, true) && !toggle.visible(), "second press did not hide");
        require(DiagnosticToggle(true).visible(), "DCSVR_DIAG_OVERLAY=1 start");

        // DLSS 5 line.
        auto in = inputs();
        require(dlss(in, C::green) == "DLSS 5: ON (2 focus views, 1.8 ms)", "quad ON line: " + dlss(in, C::green));
        in.cheeky.nr_gpu_ms = 0;
        require(dlss(in, C::green) == "DLSS 5: ON (2 focus views)", "ON without timing");
        in.cheeky.flags &= ~dcsvr_quad_focus; in.cheeky.nr_gpu_ms = 2.0f;
        require(dlss(in, C::green) == "DLSS 5: ON (90/s, 2.0 ms)", "stereo ON line: " + dlss(in, C::green));
        in.cheeky.nr_failures_per_second = 3;
        require(dlss(in, C::amber) == "DLSS 5: ON (90/s, 2.0 ms, 3 failed/s)", "failures");
        in = inputs(); in.cheeky.nr_evaluations_per_second = 0;
        { const char text[] = "focus views not identified"; std::memcpy(in.cheeky.reason, text, sizeof(text)); }
        require(dlss(in, C::amber) == "DLSS 5: ON but not applied (focus views not identified)", "not applied");
        in.cheeky.reason[0] = 0;
        require(dlss(in, C::amber) == "DLSS 5: ON but not applied (no NR evaluations)", "not applied fallback");
        in = inputs(); in.cheeky.flags &= ~dcsvr_nr_enabled;
        require(dlss(in, C::grey) == "DLSS 5: OFF", "OFF");
        in.cheeky_fresh = false;
        require(dlss(in, C::amber) == "DLSS 5: status not updating", "stale");
        in.cheeky_present = false;
        require(dlss(in, C::grey) == "DLSS 5: not loaded", "absent");
        // DCS Control (0273): Cheeky's original build publishes no status.
        in.dlss5_loaded = true;
        require(dlss(in, C::grey) == "DLSS 5: loaded (no live status)", "loaded without a status block");
        in.cheeky_present = in.cheeky_fresh = true; in.cheeky.flags |= dcsvr_nr_enabled;
        require(dlss(in, C::green).starts_with("DLSS 5: ON ("), "the status block goes first");

        // Framegen line.
        in = inputs();
        require(generation(in, C::green) == "Framegen: OFXR NVIDIA 2x", "NVIDIA 2x");
        in.generation.multiplier = 3;
        require(generation(in, C::green) == "Framegen: OFXR NVIDIA 3x", "3x");
        in.generation.adaptive = true;
        require(generation(in, C::green) == "Framegen: OFXR NVIDIA 3x auto", "3x auto");
        in.generation.multiplier = 2;
        require(generation(in, C::green) == "Framegen: OFXR NVIDIA 2x auto", "2x auto");
        // DCS Control (0067): adaptive cadence's 1X shows as such; a fixed 2X/3X never reads below 2x.
        in.generation.multiplier = 1;
        require(generation(in, C::green) == "Framegen: OFXR NVIDIA 1x auto", "1x auto");
        in.generating = false;
        require(generation(in, C::green) == "Framegen: OFXR NVIDIA 1x auto", "1x auto generates nothing on purpose");
        in.generating = true;
        in.generation.adaptive = false;
        require(generation(in, C::green) == "Framegen: OFXR NVIDIA 2x", "fixed never 1x");
        in.generation.adaptive = true; in.generation.multiplier = 2;
        in.generating = false;
        require(generation(in, C::amber) == "Framegen: OFXR NVIDIA 2x auto - not generating", "auto not generating");
        in.generating = true; in.generation.adaptive = false;
        in.generation.multiplier = 2; in.generation.nvidia = false;
        require(generation(in, C::green) == "Framegen: OFXR FidelityFX 2x", "FidelityFX");
        in.generation.nvidia_unavailable = true;
        require(generation(in, C::amber) == "Framegen: OFXR FidelityFX 2x (NVIDIA failed)", "NVIDIA fallback");
        in = inputs(); in.generating = false;
        require(generation(in, C::amber) == "Framegen: OFXR NVIDIA 2x - not generating", "not generating");
        in.generation.budget_exhausted = true;
        require(generation(in, C::red) == "Framegen: fallback (swapchain limit)", "budget");
        in.generation.enabled = false;
        require(generation(in, C::grey) == "Framegen: off", "off");
        in.generation.restart_needed = true; // 0042
        require(generation(in, C::amber) == "Framegen: restart the game to turn on", "restart needed");
        in.generation.restart_needed = false;
        in.generation.known = false;
        require(generation(in, C::grey) == "Framegen: unknown", "unknown");

        // Whole panel.
        in = inputs(); in.hotkey = {0x7B, 6};
        const auto lines = format_diagnostic_lines(in);
        require(lines.size() == 5 && lines[0].text == "FPS 90" && lines[3].text == "App 45 fps -> out 90 fps" &&
            lines[4].text == "Alt+Shift+F12: hide" && lines[4].color == C::grey, "panel lines");
        in.hotkey = {};
        require(format_diagnostic_lines(in).size() == 4, "hint without a key");

        // DCS VR Control (0007): the VRAM line, only with diag_vram.
        {
            constexpr std::uint64_t GiB = 1024ULL * 1024ULL * 1024ULL;
            const auto vram_text = [](const VramStatus& status, DiagnosticColor expected) {
                DiagnosticColor color{};
                const auto text = format_vram_line(status, color);
                require(color == expected, "VRAM line colour for: " + text);
                return text;
            };
            VramStatus status{};
            require(vram_text(status, C::grey) == "VRAM: not available", "VRAM unknown");
            // The live case: 28.4 of 32.0 GB in use across the GPU, this process 25.1 of a 30.2 budget.
            status.known = true;
            status.adapter_total = 32ULL * GiB;
            status.adapter_used = static_cast<std::uint64_t>(28.4 * GiB);
            status.process_usage = static_cast<std::uint64_t>(25.1 * GiB);
            status.budget = static_cast<std::uint64_t>(30.2 * GiB);
            require(vram_text(status, C::white) == "VRAM 28.4 / 32.0 GB (app 25.1, budget 30.2)",
                "adapter-wide VRAM line: " + vram_text(status, C::white));
            status.adapter_used = static_cast<std::uint64_t>(29.5 * GiB);
            require(vram_text(status, C::amber) == "VRAM 29.5 / 32.0 GB (app 25.1, budget 30.2)", "90% is amber");
            status.process_usage = static_cast<std::uint64_t>(30.5 * GiB);
            require(vram_text(status, C::red) == "VRAM 29.5 / 32.0 GB (app 30.5, budget 30.2)", "over budget is red");
            // Without the adapter-wide figure: the process against its budget.
            status.adapter_used = 0;
            status.process_usage = 12ULL * GiB;
            require(vram_text(status, C::white) == "VRAM 12.0 / 30.2 GB (app / budget)", "process-only line: " +
                vram_text(status, C::white));
            status.budget = 0;
            require(vram_text(status, C::white) == "VRAM 12.0 / 32.0 GB", "no budget either");
            // In the panel after the rate line, and it fits.
            in = inputs(); in.hotkey = {0x7B, 6};
            in.show_vram = true;
            in.vram.known = true; in.vram.adapter_total = 32ULL * GiB; in.vram.adapter_used = 28ULL * GiB;
            in.vram.process_usage = 25ULL * GiB; in.vram.budget = 30ULL * GiB;
            const auto with_vram = format_diagnostic_lines(in);
            require(with_vram.size() == 6 && with_vram[4].text.rfind("VRAM 28.0 / 32.0 GB", 0) == 0 &&
                with_vram[5].text == "Alt+Shift+F12: hide", "VRAM line placed before the hint");
            require(with_vram[4].text.size() <= diagnostic_panel_columns(kDiagnosticPanelWidth), "VRAM line cut");
            // Six lines fit the panel's height.
            const auto pixels = rasterize_diagnostic_panel(kDiagnosticPanelWidth, kDiagnosticPanelHeight,
                {{"1", C::white}, {"2", C::white}, {"3", C::white}, {"4", C::white}, {"5", C::white}, {"6", C::white}}, false);
            bool last_line_inked = false;
            for (unsigned y = 8 + 5 * 20; y < 8 + 5 * 20 + 14 && !last_line_inked; ++y)
                for (unsigned x = 0; x < 40 && !last_line_inked; ++x)
                    last_line_inked = pixels[static_cast<std::size_t>(y) * kDiagnosticPanelWidth + x] != 0x99000000u;
            require(last_line_inked, "sixth line drawn");
            in.show_vram = false;
            require(format_diagnostic_lines(in).size() == 5, "no VRAM line without diag_vram");
        }
        // Every line the formatter can produce fits the panel.
        in = inputs(); in.cheeky.nr_evaluations_per_second = 0;
        std::memset(in.cheeky.reason, 'w', sizeof(in.cheeky.reason) - 1); in.cheeky.reason[sizeof(in.cheeky.reason) - 1] = 0;
        require(diagnostic_panel_columns(kDiagnosticPanelWidth) >= 50, "panel too narrow");
        require(diagnostic_panel_columns(kDiagnosticPanelWidth) >=
            std::string("Framegen: OFXR FidelityFX 3x (NVIDIA failed) - not generating").size(), "framegen line cut");
        // DCS Control (0016): the longest "not applied" reason is cut with an
        // ellipsis to the panel's width, closing parenthesis included.
        {
            const std::string text = dlss(in, C::amber);
            require(text.size() == diagnostic_panel_columns(kDiagnosticPanelWidth) &&
                    text.size() >= 4 && text.compare(text.size() - 4, 4, "...)") == 0,
                "long DLSS reason not cut to the panel: " + text);
        }
        // DCS Control (0016): every optional line at once still fits the
        // panel's height - the last one is drawn.
        {
            in.show_vram = true;
            in.vram = {true, 6ULL << 30, 7ULL << 30, 24ULL << 30, 32ULL << 30};
            in.engine = {true, kEngineRunning | kEngineOn | (13ULL << 8)};
            in.pupil = {true, kPupilRunning | kPupilOn | kPupilGaze | (32ULL << 8)};
            in.hotkey = {0x7B, 6}; // Alt+Shift+F12
            const auto all = format_diagnostic_lines(in);
            require(all.size() == 8 && in.hotkey.virtual_key, "not every optional line present");
            const auto pixels = rasterize_diagnostic_panel(kDiagnosticPanelWidth, kDiagnosticPanelHeight, all, false);
            const unsigned last_top = 8 + static_cast<unsigned>(all.size() - 1) * 20;
            bool last_inked = false;
            for (unsigned y = last_top; y < last_top + 14 && y < kDiagnosticPanelHeight && !last_inked; ++y)
                for (unsigned x = 0; x < kDiagnosticPanelWidth && !last_inked; ++x)
                    last_inked = pixels[static_cast<std::size_t>(y) * kDiagnosticPanelWidth + x] != 0x99000000u;
            require(last_inked, "the panel does not hold every optional line (" + std::to_string(all.size()) + ")");
        }

        // Raster: translucent background, coloured ink, BGRA swap, long lines cut, bad sizes refused.
        std::vector<DiagnosticLine> sample{{"DLSS 5: ON", C::green}, {"Framegen: off", C::grey},
            {std::string(200, '#'), C::amber}};
        const auto rgba = rasterize_diagnostic_panel(kDiagnosticPanelWidth, kDiagnosticPanelHeight, sample, false);
        const auto bgra = rasterize_diagnostic_panel(kDiagnosticPanelWidth, kDiagnosticPanelHeight, sample, true);
        require(rgba.size() == static_cast<std::size_t>(kDiagnosticPanelWidth) * kDiagnosticPanelHeight, "raster size");
        std::size_t background = 0, green = 0, green_bgra = 0, grey = 0, amber = 0, amber_right_edge = 0;
        for (std::size_t i = 0; i < rgba.size(); ++i) {
            background += rgba[i] == 0x99000000u;
            green += rgba[i] == 0xff70eb40u;
            green_bgra += bgra[i] == 0xff40eb70u;
            grey += rgba[i] == 0xffa5a5a5u;
            amber += rgba[i] == 0xff3cbeffu;
            if (rgba[i] == 0xff3cbeffu && i % kDiagnosticPanelWidth >= kDiagnosticPanelWidth - 4) ++amber_right_edge;
        }
        require(background > rgba.size() / 2, "background not translucent black");
        require(green > 100 && green == green_bgra && grey > 100 && amber > 100, "line colours missing");
        require(amber_right_edge == 0, "long line drawn past the margin");
        require(rasterize_diagnostic_panel(8, 8, sample, false).empty(), "tiny raster accepted");

        // Placement: inside the central 90 degrees, beside the counter, never on top of it.
        for (auto position : {FpsOverlayPosition::upper_right, FpsOverlayPosition::upper_left,
                 FpsOverlayPosition::lower_left, FpsOverlayPosition::lower_right, FpsOverlayPosition::off}) {
            for (const float wide : {1.0f, 0.6f}) {
                const auto panel = diagnostic_panel_placement(position, -wide, wide, -0.9f, 0.8f);
                const auto counter = overlay_placement(
                    position == FpsOverlayPosition::off ? FpsOverlayPosition::upper_right : position, -wide, wide, -0.9f, 0.8f);
                const float l = panel.x - panel.width / 2, r = panel.x + panel.width / 2;
                const float b = panel.y - panel.height / 2, t = panel.y + panel.height / 2;
                require(panel.z == -2.0f && panel.width > counter.width && panel.height > 0, "panel size");
                require(l >= -2.0f * wide && r <= 2.0f * wide && b >= -1.8f && t <= 1.6f, "panel outside the view");
                const bool top = position == FpsOverlayPosition::upper_left || position == FpsOverlayPosition::upper_right ||
                    position == FpsOverlayPosition::off;
                require(top ? t <= counter.y - counter.height / 2 : b >= counter.y + counter.height / 2, "panel overlaps the counter");
                require((panel.y > 0) == top, "panel left the counter's half");
                require(std::abs(panel.width / panel.height -
                    static_cast<float>(kDiagnosticPanelWidth) / kDiagnosticPanelHeight) < 0.01f, "panel aspect");
            }
        }
        std::cout << "Diagnostic overlay status, hotkey, toggle, text, raster and placement passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
