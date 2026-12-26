#include "xrfg/diagnostic_overlay_model.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace xrfg {

bool load_dcsvr_status(const DcsVrStatusV1& shared, DcsVrStatusV1& out) noexcept {
    std::atomic_ref<std::uint32_t> sequence(const_cast<std::uint32_t&>(shared.sequence));
    for (int attempt = 0; attempt < 8; ++attempt) {
        const auto before = sequence.load(std::memory_order_acquire);
        if (before & 1U) continue;
        std::memcpy(&out, &shared, sizeof(out));
        std::atomic_thread_fence(std::memory_order_acquire);
        if (sequence.load(std::memory_order_relaxed) != before) continue;
        out.reason[sizeof(out.reason) - 1] = 0;
        return out.magic == kDcsVrStatusMagic && out.version == kDcsVrStatusVersion &&
            out.structure_size == sizeof(out);
    }
    return false;
}

bool parse_diagnostic_hotkey(std::string_view text, DiagnosticHotkey& hotkey) noexcept {
    // DCS Control (0227): "joy:VVVV:PPPP:B", a joystick button.
    if (text.size() >= 4 && (text[0] == 'j' || text[0] == 'J') && (text[1] == 'o' || text[1] == 'O') &&
        (text[2] == 'y' || text[2] == 'Y') && text[3] == ':') {
        const auto rest = text.substr(4);
        if (rest.size() < 11 || rest.size() > 12 || rest[4] != ':' || rest[9] != ':') return false;
        const auto hex = [](std::string_view digits, unsigned& value) noexcept {
            value = 0;
            for (const char c : digits) {
                const unsigned d = c >= '0' && c <= '9' ? static_cast<unsigned>(c - '0')
                    : c >= 'a' && c <= 'f' ? static_cast<unsigned>(c - 'a' + 10)
                    : c >= 'A' && c <= 'F' ? static_cast<unsigned>(c - 'A' + 10) : 16U;
                if (d > 15U) return false;
                value = value * 16U + d;
            }
            return true;
        };
        unsigned vendor = 0, product = 0, button = 0;
        if (!hex(rest.substr(0, 4), vendor) || !hex(rest.substr(5, 4), product)) return false;
        for (const char c : rest.substr(10)) {
            if (c < '0' || c > '9') return false;
            button = button * 10U + static_cast<unsigned>(c - '0');
        }
        if (button == 0 || button > 32) return false;
        hotkey = {};
        hotkey.joy_vendor = vendor;
        hotkey.joy_product = product;
        hotkey.joy_button = button;
        return true;
    }
    const auto colon = text.find(':');
    if (colon == std::string_view::npos || colon == 0 || colon + 1 >= text.size()) return false;
    unsigned values[2]{};
    const std::string_view parts[2]{text.substr(0, colon), text.substr(colon + 1)};
    for (int i = 0; i < 2; ++i) {
        if (parts[i].size() > 4) return false;
        for (const char c : parts[i]) {
            if (c < '0' || c > '9') return false;
            values[i] = values[i] * 10U + static_cast<unsigned>(c - '0');
        }
    }
    if (values[0] == 0 || values[0] > 0xFE || values[1] > 7) return false;
    hotkey = {values[0], values[1]};
    return true;
}

std::string diagnostic_hotkey_label(const DiagnosticHotkey& hotkey) {
    if (hotkey.joystick()) return "Joy button " + std::to_string(hotkey.joy_button); // 0227
    if (!hotkey.virtual_key) return {};
    std::string label;
    if (hotkey.modifiers & 1U) label += "Ctrl+";
    if (hotkey.modifiers & 2U) label += "Alt+";
    if (hotkey.modifiers & 4U) label += "Shift+";
    const unsigned key = hotkey.virtual_key;
    char name[16]{};
    if (key >= 0x70U && key <= 0x87U) std::snprintf(name, sizeof(name), "F%u", key - 0x6FU);
    else if ((key >= '0' && key <= '9') || (key >= 'A' && key <= 'Z')) name[0] = static_cast<char>(key);
    else switch (key) {
        case 0x21U: std::snprintf(name, sizeof(name), "PageUp"); break;
        case 0x22U: std::snprintf(name, sizeof(name), "PageDown"); break;
        case 0x23U: std::snprintf(name, sizeof(name), "End"); break;
        case 0x24U: std::snprintf(name, sizeof(name), "Home"); break;
        case 0x2DU: std::snprintf(name, sizeof(name), "Insert"); break;
        case 0x2EU: std::snprintf(name, sizeof(name), "Delete"); break;
        default: std::snprintf(name, sizeof(name), "Key%u", key); break;
    }
    return label + name;
}

namespace {
std::string fixed(float value, int decimals) {
    char text[32]{};
    std::snprintf(text, sizeof(text), "%.*f", decimals,
        std::isfinite(value) ? static_cast<double>(std::clamp(value, 0.0f, 9999.0f)) : 0.0);
    return text;
}
std::string whole(float value) { return fixed(value, 0); }
}

std::string format_dlss_line(const DiagnosticInputs& in, DiagnosticColor& color) {
    const auto& s = in.cheeky;
    if (!in.cheeky_present) {
        color = DiagnosticColor::grey;
        return in.dlss5_loaded ? "DLSS 5: loaded (no live status)" : "DLSS 5: not loaded"; // DCS Control (0273)
    }
    if (!in.cheeky_fresh) { color = DiagnosticColor::amber; return "DLSS 5: status not updating"; }
    if (!(s.flags & dcsvr_nr_enabled)) { color = DiagnosticColor::grey; return "DLSS 5: OFF"; }
    if (s.nr_evaluations_per_second == 0U) {
        color = DiagnosticColor::amber;
        std::string reason = s.reason[0] ? std::string(s.reason, strnlen(s.reason, sizeof(s.reason)))
                                         : std::string("no NR evaluations");
        // DCS Control (0016): the reason is cut to the panel's width with an
        // ellipsis, so the closing parenthesis and the cut both show.
        const std::string prefix = "DLSS 5: ON but not applied (";
        const std::size_t columns = diagnostic_panel_columns(kDiagnosticPanelWidth);
        if (columns > prefix.size() + 4 && prefix.size() + reason.size() + 1 > columns) {
            reason.resize(columns - prefix.size() - 1 - 3);
            reason += "...";
        }
        return prefix + reason + ")";
    }
    color = DiagnosticColor::green;
    std::string detail;
    if (s.flags & dcsvr_quad_focus) {
        detail = std::to_string(s.focus_views_mapped) +
            (s.focus_views_mapped == 1U ? " focus view" : " focus views");
    } else {
        detail = std::to_string(s.nr_evaluations_per_second) + "/s";
    }
    if (s.nr_gpu_ms > 0.0f && std::isfinite(s.nr_gpu_ms)) detail += ", " + fixed(s.nr_gpu_ms, 1) + " ms";
    if (s.nr_failures_per_second) {
        detail += ", " + std::to_string(s.nr_failures_per_second) + " failed/s";
        color = DiagnosticColor::amber;
    }
    return "DLSS 5: ON (" + detail + ")";
}

std::string format_generation_line(const DiagnosticInputs& in, DiagnosticColor& color) {
    const auto& g = in.generation;
    if (!g.known) { color = DiagnosticColor::grey; return "Framegen: unknown"; }
    if (g.restart_needed) { color = DiagnosticColor::amber; return "Framegen: restart the game to turn on"; } // 0042
    // DCS Control (0228): paused on purpose (the key, or Native in the app).
    if (g.native) { color = DiagnosticColor::green; return "Framegen: native 1x"; }
    if (!g.enabled) { color = DiagnosticColor::grey; return "Framegen: off"; }
    if (g.budget_exhausted) { color = DiagnosticColor::red; return "Framegen: fallback (swapchain limit)"; }
    std::string text = std::string("Framegen: OFXR ") + (g.nvidia && !g.nvidia_unavailable ? "NVIDIA" : "FidelityFX") +
        // DCS Control (0067): 1x under adaptive cadence (DCS at the full rate, nothing generated).
        " " + std::to_string(std::clamp<std::uint32_t>(g.multiplier, g.adaptive ? 1U : 2U, 3U)) + "x";
    if (g.adaptive) text += " auto";
    if (g.nvidia_unavailable) text += " (NVIDIA failed)";
    // DCS Control: 1x under adaptive cadence generates nothing by decision.
    if (!in.generating && !(g.adaptive && g.multiplier == 1)) {
        color = DiagnosticColor::amber;
        return text + " - not generating";
    }
    color = g.nvidia_unavailable ? DiagnosticColor::amber : DiagnosticColor::green;
    return text;
}

std::string format_vram_line(const VramStatus& vram, DiagnosticColor& color) {
    if (!vram.known) { color = DiagnosticColor::grey; return "VRAM: not available"; }
    constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
    const auto gb = [](std::uint64_t bytes) { return fixed(static_cast<float>(static_cast<double>(bytes) / kGiB), 1); };
    const bool adapter_wide = vram.adapter_used != 0 && vram.adapter_total != 0;
    const std::uint64_t used = adapter_wide ? vram.adapter_used : vram.process_usage;
    const std::uint64_t total = adapter_wide ? vram.adapter_total
        : vram.budget != 0 ? vram.budget : vram.adapter_total;
    std::string text = "VRAM " + gb(used) + " / " + gb(total) + " GB";
    if (adapter_wide) {
        text += " (app " + gb(vram.process_usage);
        if (vram.budget != 0) text += ", budget " + gb(vram.budget);
        text += ")";
    } else if (vram.budget != 0) {
        text += " (app / budget)";
    }
    color = DiagnosticColor::white;
    if (vram.budget != 0 && vram.process_usage > vram.budget) color = DiagnosticColor::red;
    else if ((total != 0 && used * 10 >= total * 9) ||
             (vram.budget != 0 && vram.process_usage * 10 >= vram.budget * 9)) color = DiagnosticColor::amber;
    return text;
}

std::vector<std::string> engine_off_names(std::uint64_t bits, const std::string (&names)[64]) {
    std::vector<std::string> out;
    for (unsigned bit = 0; bit < 64; ++bit) {
        if (!(bits & (1ULL << bit))) continue;
        const std::string name = names[bit].empty() ? std::string("another optimization") : names[bit];
        if (std::find(out.begin(), out.end(), name) == out.end()) out.push_back(name);
    }
    return out;
}

void EngineOffTracker::update(std::uint64_t bits, std::uint64_t now_ms) noexcept {
    current_ = bits;
    announced_ &= bits; // a part back on is announced again when it turns off once more
    if (const auto fresh = bits & ~announced_) {
        shown_ = (now_ms < until_ms_ ? shown_ : 0ULL) | fresh;
        until_ms_ = now_ms + kEngineOffMessageMs;
        announced_ |= fresh;
    }
}

std::uint64_t EngineOffTracker::message(std::uint64_t now_ms) const noexcept {
    return now_ms < until_ms_ ? shown_ & current_ : 0ULL;
}

void EngineOffTracker::panel_toggled() noexcept {
    shown_ = 0;
    until_ms_ = 0;
}

std::string format_engine_off_line(const DiagnosticInputs& in, DiagnosticColor& color) {
    const auto& names = in.engine_off.message;
    if (!in.engine_off.known || names.empty()) return {};
    color = DiagnosticColor::amber;
    const std::size_t columns = diagnostic_panel_columns(kDiagnosticPanelWidth);
    std::string text = "Turned off: " + names.front();
    std::size_t used = 1;
    for (; used < names.size(); ++used) {
        const auto left = names.size() - used - 1; // still to name after this one
        const std::string more = left ? " +" + std::to_string(left) + " more" : std::string();
        if (text.size() + 2 + names[used].size() + more.size() > columns) break;
        text += ", " + names[used];
    }
    if (used < names.size()) text += " +" + std::to_string(names.size() - used) + " more";
    return text;
}

std::string format_engine_line(const DiagnosticInputs& in, DiagnosticColor& color) {
    const auto& e = in.engine;
    if (!e.known || (e.bits & kEnginePerceptionOnly)) return {};
    if (!(e.bits & kEngineRunning)) { color = DiagnosticColor::grey; return "Engine Opt.: starting"; }
    if (!(e.bits & kEngineOn)) {
        color = DiagnosticColor::grey;
        const auto key = diagnostic_hotkey_label(in.engine_hotkey);
        return key.empty() ? std::string("Engine Opt.: OFF") : "Engine Opt.: OFF (" + key + ")";
    }
    // DCS Control (0042): during warm-up the counts are not final yet.
    if (e.bits & kEngineWarming) {
        color = DiagnosticColor::grey;
        // DCS Control (0069): how far, when the module reports it.
        const auto percent = static_cast<unsigned>((e.bits >> kEngineWarmPercentShift) & 0x7FU);
        if ((e.bits & kEngineWarmValid) && percent <= 100U) return "Engine Opt.: warming up " + std::to_string(percent) + "%";
        return "Engine Opt.: warming up";
    }
    const auto active = static_cast<unsigned>((e.bits >> 8) & 0xFFU);
    // 0229: the distinct names off, where the module names them.
    const auto latched = in.engine_off.known ? static_cast<unsigned>(in.engine_off.off.size())
                                             : static_cast<unsigned>((e.bits >> 16) & 0xFFU);
    // 0014: optimizations switched on in the ini; 0 from a module that does
    // not report it, which keeps the 0013 wording.
    const auto configured = static_cast<unsigned>((e.bits >> 24) & 0xFFU);
    if (configured) {
        const auto off = latched ? ", " + std::to_string(latched) + " turned off" : std::string();
        if (active == 0) { color = DiagnosticColor::red; return "Engine Opt.: none on" + off; }
        if (active >= configured && !latched) { color = DiagnosticColor::green; return "Engine Opt.: all " + std::to_string(configured) + " on"; }
        color = DiagnosticColor::amber;
        // 0229: every counted one on, but a part outside the count (a status-line part) is off.
        if (active >= configured) return "Engine Opt.: " + std::to_string(active) + " on" + off;
        return "Engine Opt.: " + std::to_string(active) + " of " + std::to_string(configured) + " on" + off;
    }
    if ((!in.engine_off.known && (e.bits & kEngineLatched)) || latched) {
        color = DiagnosticColor::amber;
        return "Engine Opt.: ON, " + std::to_string(latched ? latched : 1U) + " turned off";
    }
    color = DiagnosticColor::green;
    return "Engine Opt.: ON (" + std::to_string(active) + ")";
}

namespace {
std::string pupil_part(const DiagnosticInputs& in, DiagnosticColor& color) {
    const auto& p = in.pupil;
    if (!(p.bits & kPupilOn)) {
        color = DiagnosticColor::grey;
        const auto key = diagnostic_hotkey_label(in.pupil_hotkey);
        return key.empty() ? std::string("Pupil shift: OFF") : "Pupil shift: OFF (" + key + ")";
    }
    if (!(p.bits & kPupilGaze)) { color = DiagnosticColor::amber; return "Pupil shift: no gaze"; }
    if (p.bits & kPupilSimulated) { color = DiagnosticColor::amber; return "Pupil shift: ON, simulated gaze"; }
    if (!(p.bits & kPupilRestored)) { color = DiagnosticColor::amber; return "Pupil shift: ON, poses not restored"; }
    const auto tenths = static_cast<unsigned>((p.bits >> 8) & 0xFFU);
    color = DiagnosticColor::green;
    return "Pupil shift: ON, " + std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " mm";
}

// DCS Control (0017): Depth boost, "Depth boost: ..." alone or "Depth ..."
// after the pupil shift.
std::string depth_part(const DiagnosticInputs& in, DiagnosticColor& color, bool alone) {
    const auto bits = in.pupil.bits;
    const std::string name = alone ? "Depth boost: " : "Depth ";
    if (!(bits & kDepthOn)) {
        color = DiagnosticColor::grey;
        const auto key = alone ? diagnostic_hotkey_label(in.depth_hotkey) : std::string();
        return name + (key.empty() ? std::string("OFF") : "OFF (" + key + ")");
    }
    if (bits & kDepthConstant) { color = DiagnosticColor::amber; return name + (alone ? "no depth (shared gaze)" : "no depth"); }
    // 0022: waiting only while neither the eyes' vergence nor the scene depth drives it.
    if (!(bits & kDepthSource) && ((bits >> kDepthFixSourceShift) & 3U) == 0U) { color = DiagnosticColor::grey; return name + "waiting"; }
    const auto percent = static_cast<unsigned>((bits >> 16) & 0xFFU);
    const auto fixation = static_cast<unsigned>((bits >> 24) & 3U);
    const auto hundredths = std::to_string(percent % 100);
    color = DiagnosticColor::green;
    auto text = name + "x" + std::to_string(1U + percent / 100) + "." + (hundredths.size() < 2 ? "0" : "") + hundredths +
        (fixation == 2U ? " far" : fixation == 1U ? " cockpit" : "");
    // DCS Control (0026): the engine's dual camera keeps the cockpit at the true eye distance.
    if (const auto& d = in.dual_camera; d.known && (d.bits & kDualCameraConfigured)) {
        if (d.bits & kDualCameraOn) text += " (dual camera)";
        else if (!(d.bits & (kDualCameraPaused | kDualCameraWaiting | kDualCameraObserve | kDualCameraNoCockpit)) && percent > 0U) {
            color = DiagnosticColor::amber;
            text += ", no dual camera";
        }
    }
    // DCS Control (0018): the eye distance rendered now, in tenths of a mm.
    const auto rendered = static_cast<unsigned>((in.ipd.bits >> 16) & 0xFFFFU);
    if (in.ipd.known && rendered > 0U) {
        const auto tenths = (rendered + 5U) / 10U;
        text += ", IPD " + std::to_string(tenths / 10U) + "." + std::to_string(tenths % 10U) + " mm";
    }
    return text;
}
}

std::string format_far_depth_line(const DiagnosticInputs& in, DiagnosticColor& color) {
    const auto& f = in.far_depth;
    if (!f.known) return {};
    // 0024: switched off by its key, so the A/B shows which side is on screen.
    if (f.extended && (f.bits & kFarDepthKeyOff)) {
        color = DiagnosticColor::grey;
        const auto key = diagnostic_hotkey_label(in.far_depth_hotkey);
        return key.empty() ? std::string("Far depth: OFF") : "Far depth: OFF (" + key + ")";
    }
    if (!(f.bits & kFarDepthOn)) return {};
    if (!(f.bits & (kFarDepthValid | kFarDepthHeld))) {
        color = DiagnosticColor::grey;
        // 0137 (#53): DCS's depth is MSAA, which Far depth cannot read: say so rather than wait.
        if (f.extended && (f.bits & kFarDepthMsaa)) return "Far depth: off with MSAA";
        return "Far depth: waiting for engine";
    }
    color = DiagnosticColor::green;
    std::string text = "Far depth: ON";
    if (!f.extended) return text;
    const auto gain = static_cast<unsigned>((f.bits >> 8) & 0xFFU);
    const auto warped = static_cast<unsigned>((f.bits >> 16) & 0xFFFFU);
    const auto coverage = static_cast<unsigned>((f.bits >> 32) & 0xFFU);
    if (gain < 100U) text += " " + std::to_string(gain) + "%";
    text += ", " + std::to_string(warped) + " fps";
    if (coverage != 255U) {
        text += ", HUD " + std::to_string(coverage) + "%";
        // More than 60% of the view taken as HUD means the coverage is wrong, not the HUD.
        if (coverage > 60U) color = DiagnosticColor::amber;
    }
    return text;
}

std::string format_periphery_line(const DiagnosticInputs& in, DiagnosticColor& color) {
    const auto& p = in.periphery;
    if (!p.known) return {};
    if (!(p.bits & kPeripheryValid)) { color = DiagnosticColor::grey; return "Periphery: starting"; }
    if (p.stale) { color = DiagnosticColor::amber; return "Periphery: not updating"; }
    if (!(p.bits & kPeripheryOn)) { color = DiagnosticColor::grey; return "Periphery: OFF"; }
    const auto frames = static_cast<unsigned>((p.bits >> 16) & 0xFFFFU);
    if (frames == 0U) { color = DiagnosticColor::amber; return "Periphery: ON, not filtering"; }
    const auto strength = static_cast<unsigned>((p.bits >> 8) & 0xFFU);
    const auto hundredths = std::to_string(strength % 100U);
    color = DiagnosticColor::green;
    return "Periphery: ON " + std::to_string(strength / 100U) + "." + (hundredths.size() < 2 ? "0" : "") + hundredths +
        ", " + std::to_string(frames) + " fps";
}

std::string format_pupil_line(const DiagnosticInputs& in, DiagnosticColor& color) {
    const auto& p = in.pupil;
    if (!p.known) return {};
    const bool depth = (p.bits & kDepthEnabled) != 0;
    if (!(p.bits & kPupilRunning)) {
        color = DiagnosticColor::grey;
        return depth && (p.bits & kPupilDisabled) ? "Depth boost: starting" : "Pupil shift: starting";
    }
    if (p.bits & kPupilDisabled) {
        if (!depth) return {};
        return depth_part(in, color, true);
    }
    auto text = pupil_part(in, color);
    if (!depth) return text;
    DiagnosticColor depth_color{};
    text += "; " + depth_part(in, depth_color, false);
    // DCS Control (0019): a line too long for the panel drops the eye distance
    // rather than being cut in the middle of it.
    if (const auto ipd = text.find(", IPD "); ipd != std::string::npos &&
        text.size() > diagnostic_panel_columns(kDiagnosticPanelWidth))
        text.erase(ipd);
    // The line takes the more urgent colour of its two parts.
    if (color == DiagnosticColor::amber || depth_color == DiagnosticColor::amber) color = DiagnosticColor::amber;
    else if (color == DiagnosticColor::green || depth_color == DiagnosticColor::green) color = DiagnosticColor::green;
    return text;
}

std::vector<DiagnosticLine> format_diagnostic_lines(const DiagnosticInputs& in) {
    std::vector<DiagnosticLine> lines;
    lines.push_back({"FPS " + whole(in.output_fps), DiagnosticColor::white});
    DiagnosticLine dlss, generation;
    dlss.text = format_dlss_line(in, dlss.color);
    generation.text = format_generation_line(in, generation.color);
    lines.push_back(std::move(dlss));
    lines.push_back(std::move(generation));
    DiagnosticLine engine; // 0013
    engine.text = format_engine_line(in, engine.color);
    if (!engine.text.empty()) lines.push_back(std::move(engine));
    DiagnosticLine engine_off; // 0229: under the Engine line, the hint goes first when the panel is full
    engine_off.text = format_engine_off_line(in, engine_off.color);
    if (!engine_off.text.empty()) lines.push_back(std::move(engine_off));
    DiagnosticLine pupil; // 0015
    pupil.text = format_pupil_line(in, pupil.color);
    if (!pupil.text.empty()) lines.push_back(std::move(pupil));
    DiagnosticLine periphery; // 0018
    periphery.text = format_periphery_line(in, periphery.color);
    if (!periphery.text.empty()) lines.push_back(std::move(periphery));
    DiagnosticLine far_depth; // 0023
    far_depth.text = format_far_depth_line(in, far_depth.color);
    if (!far_depth.text.empty()) lines.push_back(std::move(far_depth));
    lines.push_back({"App " + whole(in.app_fps) + " fps -> out " + whole(in.output_fps) + " fps",
        DiagnosticColor::white});
    if (in.show_vram) { // 0007
        DiagnosticLine vram;
        vram.text = format_vram_line(in.vram, vram.color);
        lines.push_back(std::move(vram));
    }
    if (in.hotkey.set())
        lines.push_back({diagnostic_hotkey_label(in.hotkey) + ": hide", DiagnosticColor::grey});
    return lines;
}

// DCS Control (0232).
std::vector<DiagnosticLine> diagnostic_panel_lines(
    const DiagnosticInputs& inputs, const std::string& flash, bool panel_visible) {
    if (panel_visible) return format_diagnostic_lines(inputs);
    std::vector<DiagnosticLine> lines;
    if (!flash.empty()) lines.push_back({flash, DiagnosticColor::white});
    return lines;
}

namespace {
// Original 5x7 bitmap glyphs, rows top to bottom, bit 4 leftmost. Lowercase
// letters are drawn as capitals; anything unknown as '?'.
std::array<unsigned char, 7> text_glyph(char c) noexcept {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    switch (c) {
    case ' ': return {0,0,0,0,0,0,0};
    case '0': return {14,17,19,21,25,17,14};
    case '1': return {4,12,4,4,4,4,14};
    case '2': return {14,17,1,2,4,8,31};
    case '3': return {30,1,1,14,1,1,30};
    case '4': return {2,6,10,18,31,2,2};
    case '5': return {31,16,16,30,1,1,30};
    case '6': return {14,16,16,30,17,17,14};
    case '7': return {31,1,2,4,8,8,8};
    case '8': return {14,17,17,14,17,17,14};
    case '9': return {14,17,17,15,1,1,14};
    case 'A': return {14,17,17,31,17,17,17};
    case 'B': return {30,17,17,30,17,17,30};
    case 'C': return {14,17,16,16,16,17,14};
    case 'D': return {28,18,17,17,17,18,28};
    case 'E': return {31,16,16,30,16,16,31};
    case 'F': return {31,16,16,30,16,16,16};
    case 'G': return {14,17,16,23,17,17,15};
    case 'H': return {17,17,17,31,17,17,17};
    case 'I': return {14,4,4,4,4,4,14};
    case 'J': return {7,2,2,2,2,18,12};
    case 'K': return {17,18,20,24,20,18,17};
    case 'L': return {16,16,16,16,16,16,31};
    case 'M': return {17,27,21,21,17,17,17};
    case 'N': return {17,17,25,21,19,17,17};
    case 'O': return {14,17,17,17,17,17,14};
    case 'P': return {30,17,17,30,16,16,16};
    case 'Q': return {14,17,17,17,21,18,13};
    case 'R': return {30,17,17,30,20,18,17};
    case 'S': return {15,16,16,14,1,1,30};
    case 'T': return {31,4,4,4,4,4,4};
    case 'U': return {17,17,17,17,17,17,14};
    case 'V': return {17,17,17,17,17,10,4};
    case 'W': return {17,17,17,21,21,21,10};
    case 'X': return {17,17,10,4,10,17,17};
    case 'Y': return {17,17,17,10,4,4,4};
    case 'Z': return {31,1,2,4,8,16,31};
    case '.': return {0,0,0,0,0,12,12};
    case ',': return {0,0,0,0,12,4,8};
    case ':': return {0,12,12,0,12,12,0};
    case ';': return {0,12,12,0,12,4,8};
    case '(': return {2,4,8,8,8,4,2};
    case ')': return {8,4,2,2,2,4,8};
    case '[': return {14,8,8,8,8,8,14};
    case ']': return {14,2,2,2,2,2,14};
    case '-': return {0,0,0,31,0,0,0};
    case '+': return {0,4,4,31,4,4,0};
    case '=': return {0,0,31,0,31,0,0};
    case '/': return {0,1,2,4,8,16,0};
    case '>': return {8,4,2,1,2,4,8};
    case '<': return {2,4,8,16,8,4,2};
    case '_': return {0,0,0,0,0,0,31};
    case '\'': return {12,4,8,0,0,0,0};
    case '!': return {4,4,4,4,4,0,4};
    case '%': return {24,25,2,4,8,19,3};
    case '#': return {10,10,31,10,31,10,10};
    case '*': return {0,4,21,14,21,4,0};
    default: return {14,17,1,2,4,0,4}; // '?'
    }
}
constexpr unsigned kGlyphScale = 2;
constexpr unsigned kCellWidth = 6 * kGlyphScale;
constexpr unsigned kLineHeight = 10 * kGlyphScale;
constexpr unsigned kMargin = 4 * kGlyphScale;
}

std::size_t diagnostic_panel_columns(std::uint32_t width) noexcept {
    return width > 2 * kMargin ? (width - 2 * kMargin + kGlyphScale) / kCellWidth : 0;
}

std::vector<std::uint32_t> rasterize_diagnostic_panel(
    std::uint32_t width, std::uint32_t height, const std::vector<DiagnosticLine>& lines, bool bgra) {
    if (width < 64 || width > 4096 || height < 32 || height > 2048) return {};
    const auto color = [bgra](unsigned r, unsigned g, unsigned b) {
        return 0xff000000u | (bgra ? b | (g << 8) | (r << 16) : r | (g << 8) | (b << 16));
    };
    // Premultiplied: black at 60% coverage keeps the text readable over the cockpit.
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(width) * height, 0x99000000u);
    const auto columns = diagnostic_panel_columns(width);
    unsigned top = kMargin;
    for (const auto& line : lines) {
        if (top + 7 * kGlyphScale > height - kMargin / 2) break;
        std::uint32_t ink{};
        switch (line.color) {
        case DiagnosticColor::green: ink = color(64, 235, 112); break;
        case DiagnosticColor::amber: ink = color(255, 190, 60); break;
        case DiagnosticColor::grey: ink = color(165, 165, 165); break;
        case DiagnosticColor::red: ink = color(255, 80, 80); break;
        default: ink = color(240, 240, 240); break;
        }
        unsigned x = kMargin;
        for (std::size_t i = 0; i < line.text.size() && i < columns; ++i, x += kCellWidth) {
            const auto rows = text_glyph(line.text[i]);
            for (unsigned y = 0; y < 7; ++y) for (unsigned column = 0; column < 5; ++column) {
                if ((rows[y] & (1u << (4 - column))) == 0) continue;
                for (unsigned sy = 0; sy < kGlyphScale; ++sy) for (unsigned sx = 0; sx < kGlyphScale; ++sx) {
                    const unsigned px = x + column * kGlyphScale + sx;
                    const unsigned py = top + y * kGlyphScale + sy;
                    if (px < width && py < height) pixels[static_cast<std::size_t>(py) * width + px] = ink;
                }
            }
        }
        top += kLineHeight;
    }
    return pixels;
}

OverlayPlacement diagnostic_panel_placement(
    FpsOverlayPosition position, float left, float right, float down, float up) noexcept {
    if (position == FpsOverlayPosition::off) position = FpsOverlayPosition::upper_right;
    const auto counter = overlay_placement(position, left, right, down, up);
    left = std::clamp(left, -1.0f, -0.1f);
    right = std::clamp(right, 0.1f, 1.0f);
    down = std::clamp(down, -1.0f, -0.1f);
    up = std::clamp(up, 0.1f, 1.0f);
    const float span_x = right - left, span_y = up - down;
    // Tangent units; the quad sits 2 m away, so poses and sizes are doubled.
    const float width = span_x * 0.30f;
    const float height = width * static_cast<float>(kDiagnosticPanelHeight) / static_cast<float>(kDiagnosticPanelWidth);
    const float cx = counter.x * 0.5f, cy = counter.y * 0.5f;
    const float cw = counter.width * 0.5f, ch = counter.height * 0.5f;
    const bool on_left = position == FpsOverlayPosition::upper_left || position == FpsOverlayPosition::lower_left;
    const bool on_top = position == FpsOverlayPosition::upper_left || position == FpsOverlayPosition::upper_right;
    const float gap = ch * 0.25f;
    float x = on_left ? cx - cw * 0.5f + width * 0.5f : cx + cw * 0.5f - width * 0.5f;
    float y = on_top ? cy - ch * 0.5f - gap - height * 0.5f : cy + ch * 0.5f + gap + height * 0.5f;
    const float margin_x = span_x * 0.02f, margin_y = span_y * 0.02f;
    x = std::clamp(x, left + margin_x + width * 0.5f, std::max(left + margin_x + width * 0.5f, right - margin_x - width * 0.5f));
    y = std::clamp(y, down + margin_y + height * 0.5f, std::max(down + margin_y + height * 0.5f, up - margin_y - height * 0.5f));
    return {2.0f * x, 2.0f * y, -2.0f, 2.0f * width, 2.0f * height};
}

} // namespace xrfg
