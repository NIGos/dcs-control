#pragma once
// DCS Control (0228, GitHub #68): the frame generation modes a pilot switches
// between in flight, with the key (DCSVR_FG_HOTKEY) or from DCS Control
// (`[ofxr] native_frame_gen`, triple_frame_gen, adaptive_frame_gen). Pure:
// no Windows or OpenXR calls, unit tested on its own.
//
// Native: generation paused, the game's frames go to the headset as they are
// (1x) and the game is told the display's own period. Auto: adaptive control
// (2x / 3x, and 1x too under adaptive cadence). 2x and 3x: fixed.

#include <cstdint>
#include <string>

namespace xrfg {

enum class FgMode : std::uint32_t { none = 0, native = 1, automatic = 2, fixed2 = 3, fixed3 = 4 };

// The mode a session runs: paused, else adaptive, else its multiplier.
[[nodiscard]] constexpr FgMode current_fg_mode(bool native, bool adaptive, std::uint32_t multiplier) noexcept {
    return native ? FgMode::native : adaptive ? FgMode::automatic : multiplier >= 3 ? FgMode::fixed3 : FgMode::fixed2;
}

// The key's next mode: Native, then Auto, then 2x, then 3x, then Native again. A session that cannot change its
// multiplier (no two-slot ring) only pauses and resumes: Native, then
// `running` (what it runs when not paused), then Native.
[[nodiscard]] constexpr FgMode next_fg_mode(FgMode current, bool switchable, FgMode running) noexcept {
    if (!switchable) return current == FgMode::native ? (running == FgMode::native || running == FgMode::none ? FgMode::fixed2 : running) : FgMode::native;
    switch (current) {
    case FgMode::native: return FgMode::automatic;
    case FgMode::automatic: return FgMode::fixed2;
    case FgMode::fixed2: return FgMode::fixed3;
    default: return FgMode::native;
    }
}

// The panel's line for a mode, shown for a moment after the key.
[[nodiscard]] inline std::string fg_mode_label(FgMode mode) {
    switch (mode) {
    case FgMode::native: return "Frame generation: Native (1x)";
    case FgMode::automatic: return "Frame generation: Auto";
    case FgMode::fixed2: return "Frame generation: 2x";
    case FgMode::fixed3: return "Frame generation: 3x";
    default: return "Frame generation: unchanged";
    }
}

} // namespace xrfg
