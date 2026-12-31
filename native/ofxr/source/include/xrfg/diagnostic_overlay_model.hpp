#pragma once
// DCS VR Control: in-headset diagnostic panel (session-only toggle) drawn by the
// FPS overlay. Pure model: no Windows or OpenXR calls, unit tested on its own.
//
// The panel shows the overall FPS, DLSS 5 (DLSS-NR) state read from the status
// block the patched Cheeky runtime publishes in Local\DcsVrControlStatus-<pid>,
// and this layer's own frame-generation state with application vs output rate.

#include "xrfg/dcsvr_keys.h"
#include "xrfg/fps_overlay_model.hpp"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace xrfg {

// ABI shared with native/cheeky/source/src/dcs_status_block.hpp (DcsVrStatusV1). The
// static_asserts below pin the same layout on both sides.
inline constexpr std::uint32_t kDcsVrStatusMagic = 0x53525644U; // "DVRS"
inline constexpr std::uint32_t kDcsVrStatusVersion = 1U;
enum DcsVrStatusFlag : std::uint32_t {
    dcsvr_nr_enabled = 1U,
    dcsvr_quad_focus = 2U,
    dcsvr_nr_hotkey = 4U,
    dcsvr_graphics_ready = 8U,
    dcsvr_sr_enabled = 16U,
    dcsvr_nr_foveated = 32U,
};
struct DcsVrStatusV1 {
    std::uint32_t magic;
    std::uint32_t version;
    std::uint32_t structure_size;
    std::uint32_t sequence;
    std::uint64_t publish_tick_ms;
    std::uint32_t publisher_pid;
    std::uint32_t flags;
    std::uint32_t nr_state;
    std::uint32_t nr_evaluations_per_second;
    std::uint32_t nr_failures_per_second;
    std::uint32_t focus_views_mapped;
    std::uint32_t focus_accepts_per_second;
    std::uint32_t focus_rejects_per_second;
    std::uint32_t focus_last_reject;
    std::uint32_t nr_hotkey;
    float nr_gpu_ms;
    float present_fps;
    char reason[56];
};
static_assert(sizeof(DcsVrStatusV1) == 128U);
static_assert(offsetof(DcsVrStatusV1, sequence) == 12U && offsetof(DcsVrStatusV1, publish_tick_ms) == 16U);
static_assert(offsetof(DcsVrStatusV1, flags) == 28U && offsetof(DcsVrStatusV1, focus_views_mapped) == 44U);
static_assert(offsetof(DcsVrStatusV1, nr_gpu_ms) == 64U && offsetof(DcsVrStatusV1, reason) == 72U);

// Sequence-counter read of a block another thread may be writing. False when
// no settled copy was obtained or the block is not a V1 status.
[[nodiscard]] bool load_dcsvr_status(const DcsVrStatusV1& shared, DcsVrStatusV1& out) noexcept;
// Older than this and the panel says the status is not updating.
inline constexpr std::uint64_t kDcsVrStatusStaleMs = 2000U;

// "virtual-key:modifiers" in decimal (Ctrl 1, Alt 2, Shift 4), as DCSVR_NR_HOTKEY.
// DCS Control (0227, GitHub #71): or a joystick button, "joy:VVVV:PPPP:B": the
// device's USB vendor and product ids in four hex digits each (as winmm
// reports them, JOYCAPS wMid and wPid) and the button, 1-32. virtual_key is
// then 0; the layer polls the button itself (xrfg::JoystickButtons).
struct DiagnosticHotkey {
    unsigned virtual_key{}, modifiers{};
    unsigned joy_vendor{}, joy_product{}, joy_button{};
    [[nodiscard]] bool joystick() const noexcept { return joy_button != 0; }
    [[nodiscard]] bool set() const noexcept { return virtual_key != 0 || joy_button != 0; }
};
[[nodiscard]] bool parse_diagnostic_hotkey(std::string_view text, DiagnosticHotkey& hotkey) noexcept;
[[nodiscard]] std::string diagnostic_hotkey_label(const DiagnosticHotkey& hotkey);
// The key plus exactly the chosen modifiers (xrfg/dcsvr_keys.h), so
// Alt+Shift+F12 does not fire on Ctrl+Alt+Shift+F12.
// key_down(virtual_key) reports the physical state.
template<class KeyDown>
bool diagnostic_hotkey_down(const DiagnosticHotkey& hotkey, KeyDown key_down) {
    return hotkey.virtual_key && key_down(hotkey.virtual_key) &&
        dcsvr_keys::Match(dcsvr_keys::ReadModifiers(key_down), static_cast<int>(hotkey.modifiers));
}
// Whether its press can be meant for the game (dcsvr_keys.h): a simple key or
// a joystick button only with the game in front, asked of in_front().
template<class InFront>
bool diagnostic_hotkey_for_dcs(const DiagnosticHotkey& hotkey, InFront in_front) {
    return dcsvr_keys::ForDcs(static_cast<int>(hotkey.modifiers), in_front);
}

// Edge-triggered, session-only visibility. Never persisted.
class DiagnosticToggle {
public:
    explicit DiagnosticToggle(bool visible = false) noexcept : visible_(visible) {}
    // `foreground`: the press is the game's (diagnostic_hotkey_for_dcs). True when toggled.
    bool poll(bool down, bool foreground) noexcept {
        const bool pressed = down && !was_down_;
        was_down_ = down;
        if (!pressed || !foreground) return false;
        visible_ = !visible_;
        return true;
    }
    // DCS Control: a whole press that came without the keyboard. The key's own state is left as it is.
    bool press(bool foreground) noexcept {
        if (foreground) visible_ = !visible_;
        return foreground;
    }
    [[nodiscard]] bool visible() const noexcept { return visible_; }
private:
    bool visible_{};
    bool was_down_{};
};

// What this layer knows about its own generation, sampled on the application's
// xrEndFrame thread right after the live controls are applied.
struct GenerationStatus {
    bool known{};
    bool enabled{};            // [ofxr] enabled and the last control revision applied
    bool nvidia{};             // optical-flow backend in use
    bool nvidia_unavailable{}; // NVIDIA failed to initialise; FidelityFX took over
    bool budget_exhausted{};   // runtime refused private swapchains: pass-through
    std::uint32_t multiplier{2};
    bool adaptive{};           // [ofxr] adaptive_frame_gen: the multiplier is chosen live
    // DCS Control (0228, GitHub #68): Native, generation paused on purpose
    // (`[ofxr] native_frame_gen` or the frame generation key): the game's
    // frames go to the headset as they are (1x).
    bool native{};
    // DCS Control (0042): turned on while the game ran, in a session that
    // started with it off (panel only): refused until the game restarts.
    bool restart_needed{};
};

// DCS VR Control (0007): the GPU's memory, for `[ofxr] diag_vram`; sampled
// off the render path (xrfg::GpuStatsSampler). Bytes.
struct VramStatus {
    bool known{};                 // the process figures below were read
    std::uint64_t process_usage{}; // this process, local segment group (DXGI CurrentUsage)
    std::uint64_t budget{};        // the budget DXGI gives this process
    std::uint64_t adapter_used{};  // every process, resident in dedicated memory; 0 unknown
    std::uint64_t adapter_total{}; // the adapter's dedicated memory; 0 unknown
};

enum class DiagnosticColor : std::uint8_t { white, green, amber, grey, red };
struct DiagnosticLine {
    std::string text;
    DiagnosticColor color{DiagnosticColor::white};
};

// DCS Control (0013): what DcsQvCull.dll's DcsQvCull_Status() export reports
// (the engine optimizations inside DCS). Bit 0 running, bit 1 optimizations
// on (not switched off in flight), bit 2 something turned itself off this
// session, bits 8-15 optimizations active, bits 16-23 turned off by
// themselves. known is false when the module or its export is absent.
// DCS Control (0042): bit 3 warming up (shader variants still compiling after
// the start; the counts are not final yet), bit 38 Perception only (the engine
// optimizations off by design: no engine line).
struct EngineStatus {
    bool known{};
    std::uint64_t bits{};
};
inline constexpr std::uint64_t kEngineRunning = 1ULL << 0;
inline constexpr std::uint64_t kEngineOn = 1ULL << 1;
// DCS Control (0028): Perception only (engine optimizations off by design): no engine line.
inline constexpr std::uint64_t kEnginePerceptionOnly = 1ULL << 38;
inline constexpr std::uint64_t kEngineLatched = 1ULL << 2;
inline constexpr std::uint64_t kEngineWarming = 1ULL << 3; // DCS Control (0042)
// DCS Control (0069): warm-up progress. Bits 44-50 percent done (0-100), bit
// 51 valid (the percent is meaningful), bit 52 cache prewarm running (main
// menu). 0 from modules older than these fields: the line has no percent.
inline constexpr int kEngineWarmPercentShift = 44;
inline constexpr std::uint64_t kEngineWarmValid = 1ULL << 51;
inline constexpr std::uint64_t kEnginePrewarm = 1ULL << 52;
// DCS Control (0025): DcsQvCull.dll's DcsQvCull_DualCameraStatus() (cockpit true
// IPD, the dual camera): bit 0 configured, bit 1 patched in the last frame, bit
// 2 paused by its key, bit 3 waiting for Depth boost, bit 4 observe only, bits
// 8-15 the world scale x100, bits 16-31 patched frames per second. 0 when not
// configured. known is false when the module or its export is absent.
struct DualCameraStatus {
    bool known{};
    std::uint64_t bits{};
};
inline constexpr std::uint64_t kDualCameraConfigured = 1ULL << 0;
inline constexpr std::uint64_t kDualCameraOn = 1ULL << 1;
inline constexpr std::uint64_t kDualCameraPaused = 1ULL << 2;
inline constexpr std::uint64_t kDualCameraWaiting = 1ULL << 3;
inline constexpr std::uint64_t kDualCameraObserve = 1ULL << 4;
// DCS Control (0028): an external view (F2, F10) has no cockpit to correct.
inline constexpr std::uint64_t kDualCameraNoCockpit = 1ULL << 5;

// DCS Control (0015): what the pupil shift layer's PupilShift_Status() export
// reports (XR_APILAYER_DCSVR_pupil_shift.dll). Bit 0 running, bit 1
// correction on, bit 2 a gaze was applied in the last second, bit 3 the gaze
// is simulated, bit 4 runtime poses were put back, bits 8-15 the largest pupil
// shift in 0.1 mm. known is false when the layer is not loaded.
struct PupilStatus {
    bool known{};
    std::uint64_t bits{};
};
inline constexpr std::uint64_t kPupilRunning = 1ULL << 0;
inline constexpr std::uint64_t kPupilOn = 1ULL << 1;
inline constexpr std::uint64_t kPupilGaze = 1ULL << 2;
inline constexpr std::uint64_t kPupilSimulated = 1ULL << 3;
inline constexpr std::uint64_t kPupilRestored = 1ULL << 4;
// DCS Control (0017): Depth boost, carried by the same layer. Bit 5 on (enabled
// and not switched off in flight), bit 6 the gaze carries each eye's vergence,
// bit 7 the pupil correction is off in the profile (the layer runs for Depth
// boost only), bits 16-23 the render IPD scale as round((s - 1) * 100), bits
// 24-25 the fixation (1 cockpit, 2 far), bit 26 Depth boost enabled in the
// profile, bit 27 the focus views share one gaze (no depth). A layer without
// Depth boost leaves them 0: the 0015 line is unchanged.
inline constexpr std::uint64_t kDepthOn = 1ULL << 5;
inline constexpr std::uint64_t kDepthSource = 1ULL << 6;
inline constexpr std::uint64_t kPupilDisabled = 1ULL << 7;
inline constexpr std::uint64_t kDepthEnabled = 1ULL << 26;
inline constexpr std::uint64_t kDepthConstant = 1ULL << 27;
// DCS Control (0022): bits 28-29 what drives the fixation distance: 1 the
// eyes' vergence, 2 the scene depth DCS drew where the pilot looks.
inline constexpr unsigned kDepthFixSourceShift = 28;
// DCS Control (0018): the same layer's PupilShift_Ipd() export. Bits 0-15 the
// base eye distance in 0.01 mm (the profile's Ipd= or the runtime's), bits
// 16-31 the eye distance rendered now (the base times Depth boost's scale),
// bits 32-47 the larger pupil offset in 0.01 mm, bit 48 the base is the
// runtime's, bit 49 the profile's. 0 until known; known is false without it.
struct PupilIpd {
    bool known{};
    std::uint64_t bits{};
};
// DCS Control (0018): the bundled Quad Views' DcsVr_QuadViewsPeripheryStatus()
// export. Bit 0 the periphery stability pass is on, bit 1 the last frame was
// filtered, bits 8-15 the strength x100, bits 16-31 frames filtered in the
// last second, bits 32-47 resets in the last second. known is false when the
// bundled Quad Views (or its export) is not loaded.
// 0020: bit 0 means on and active (the opaque periphery, not the focus debug
// view), bit 2 the status is valid (0 before the first frame), bits 48-55 an
// update counter; stale is set by the panel when that counter stopped moving.
struct PeripheryStatus {
    bool known{};
    std::uint64_t bits{};
    bool stale{};
};
inline constexpr std::uint64_t kPeripheryOn = 1ULL << 0;
inline constexpr std::uint64_t kPeripheryValid = 1ULL << 2;
// DCS Control (0023): the bundled Quad Views' DcsVr_QuadViewsDisparityStatus()
// (Far depth): bit 0 on, bit 2 the engine's depth was valid this frame, bit 3
// the last field is held (a frame without depth). known is false without it.
// 0024: with DcsVr_QuadViewsDisparityStatus2 (extended): bit 4 switched off by
// its key, bits 8-15 gain x100, bits 16-31 frames warped in the last second,
// bits 32-39 HUD coverage % (255 unknown), bits 40-47 frames held.
struct FarDepthStatus {
    bool known{};
    std::uint64_t bits{};
    bool extended{};
};
inline constexpr std::uint64_t kFarDepthKeyOff = 1ULL << 4;
// 0137 (GitHub #53): extended bit 6, the engine reports DCS's depth as MSAA, so
// Far depth cannot run ("Far depth: off with MSAA" instead of waiting).
inline constexpr std::uint64_t kFarDepthMsaa = 1ULL << 6;
inline constexpr std::uint64_t kFarDepthOn = 1ULL << 0;
inline constexpr std::uint64_t kFarDepthValid = 1ULL << 2;
inline constexpr std::uint64_t kFarDepthHeld = 1ULL << 3;

// DCS Control (0229, GitHub #73): the optimizations that are off by themselves,
// from DcsQvCull.dll's DcsQvCull_OffParts() (one bit each) and
// DcsQvCull_OffPartName(bit) (the name the app's Engine page shows; several bits
// can share one). known is false when the module or its exports are absent.
struct EngineOffParts {
    bool known{};
    std::vector<std::string> off;     // distinct names off now: the Engine line's count
    std::vector<std::string> message; // distinct names that turned off lately: the timed message line
};
// The distinct names of the set bits, in bit order; a bit without a name (a
// newer module) counts as "another optimization".
[[nodiscard]] std::vector<std::string> engine_off_names(std::uint64_t bits, const std::string (&names)[64]);
// Which turned-off parts the panel announces: a part that turns off is shown
// for kEngineOffMessageMs from the first refresh that sees it with the panel
// shown, or until the panel is toggled; a part announced once is not shown
// again unless it came back on and turned off once more. Only the panel's
// thread uses it.
inline constexpr std::uint64_t kEngineOffMessageMs = 10'000;
class EngineOffTracker {
public:
    // The off bits read now, at the panel's refresh time `now_ms`.
    void update(std::uint64_t bits, std::uint64_t now_ms) noexcept;
    // The bits to name in the message at `now_ms` (0: no message).
    [[nodiscard]] std::uint64_t message(std::uint64_t now_ms) const noexcept;
    // The panel was toggled: the message ends; what it named stays announced.
    void panel_toggled() noexcept;
private:
    std::uint64_t current_{}, announced_{}, shown_{}, until_ms_{};
};

struct DiagnosticInputs {
    float output_fps{};        // what the overlay's counter shows
    float app_fps{};           // distinct application frames
    bool generating{};         // a synthetic frame reached the runtime in the last 0.5 s
    GenerationStatus generation;
    bool cheeky_present{};     // the status block exists
    bool cheeky_fresh{};       // and was published within kDcsVrStatusStaleMs
    DcsVrStatusV1 cheeky{};
    // DCS Control (0273): no status block, but DLSS 5's own library is in the
    // game: Cheeky's original version runs it, and says nothing of it.
    bool dlss5_loaded{};
    DiagnosticHotkey hotkey;   // shown as the hide hint when valid
    // DCS VR Control (0007): `[ofxr] diag_vram`.
    bool show_vram{};
    VramStatus vram;
    // DCS Control (0013): the engine optimizations and their in-flight switch.
    EngineStatus engine;
    DiagnosticHotkey engine_hotkey;
    // DCS Control (0015): the pupil shift layer and its in-flight switch.
    PupilStatus pupil;
    DiagnosticHotkey pupil_hotkey;
    // DCS Control (0017): Depth boost's in-flight switch (DCSVR_DEPTH_HOTKEY).
    DiagnosticHotkey depth_hotkey;
    // DCS Control (0018): the eye distance and the periphery stability pass.
    PupilIpd ipd;
    PeripheryStatus periphery;
    FarDepthStatus far_depth; // 0023
    DiagnosticHotkey far_depth_hotkey; // 0024: DCSVR_FARDEPTH_HOTKEY
    DualCameraStatus dual_camera; // 0025
    EngineOffParts engine_off; // 0229
};

[[nodiscard]] std::string format_dlss_line(const DiagnosticInputs& inputs, DiagnosticColor& color);
[[nodiscard]] std::string format_generation_line(const DiagnosticInputs& inputs, DiagnosticColor& color);
// DCS Control (0013, 0014; 0021 names it "Engine Opt.:"): with the count switched on in DcsQvCull.ini
// (bits 24-31): "Engine Opt.: all 17 on" green, "Engine Opt.: 12 of 17 on" amber (with
// ", 1 turned off" when some turned themselves off), "Engine Opt.: none on" red.
// A module without that count: "Engine Opt.: ON (13)" green, "Engine Opt.: ON, 1
// turned off" amber. Always "Engine Opt.: OFF (Alt+Shift+F11)" grey when switched
// off in flight, "Engine Opt.: starting" grey. Empty when the module is not loaded
// (the line is then left out).
// DCS Control (0229): with DcsQvCull_OffParts the count of what turned off is
// the number of distinct names off (the status-line parts included), as the
// message line names them.
[[nodiscard]] std::string format_engine_line(const DiagnosticInputs& inputs, DiagnosticColor& color);
// DCS Control (0229, GitHub #73): "Turned off: Multi-threaded shadows, Skip
// hidden water" amber, right under the Engine line, while engine_off.message
// has names; cut to the panel's width with "+2 more". Empty otherwise.
[[nodiscard]] std::string format_engine_off_line(const DiagnosticInputs& inputs, DiagnosticColor& color);
// DCS Control (0015): "Pupil shift: ON, 3.2 mm" green, "Pupil shift: no gaze"
// amber, "Pupil shift: OFF (Ctrl+Shift+F10)" grey. Empty without the layer.
// 0017: with Depth boost on the same line, "Pupil shift: ON, 3.2 mm; Depth
// x1.32 far"; Depth boost alone, "Depth boost: x1.32 far" green, "Depth
// boost: x1.00 cockpit" green, "Depth boost: waiting" grey (no per-eye
// vergence seen yet), "Depth boost: no depth (shared gaze)" amber, "Depth
// boost: OFF (Alt+Shift+F10)" grey. One line either way: the panel's height
// is unchanged.
[[nodiscard]] std::string format_pupil_line(const DiagnosticInputs& inputs, DiagnosticColor& color);
// DCS Control (0026): with the dual camera configured (DcsQvCull_DualCameraStatus)
// the Depth part says "(dual camera)" while it draws the cockpit at the true eye
// distance, and turns amber with ", no dual camera" when Depth boost boosts but
// the cockpit is not corrected (0027: short enough for the panel with Pupil shift).
// DCS Control (0018): with PupilShift_Ipd() the Depth part names the eye
// distance rendered now, "Depth boost: x1.18 far, IPD 77.4 mm". And the
// periphery line: "Periphery: ON 0.50, 88 fps" green, "Periphery: ON, not
// filtering" amber (the pass runs but filtered nothing in the last second),
// "Periphery: OFF" grey. Empty without the bundled Quad Views' export.
// 0020: "Periphery: starting" grey before its first frame, "Periphery: not
// updating" amber when its status stopped changing for 2 s.
[[nodiscard]] std::string format_periphery_line(const DiagnosticInputs& inputs, DiagnosticColor& color);
// DCS Control (0023): "Far depth: ON" green while the engine's depth arrives (or
// is held for a frame), "Far depth: waiting for engine" grey while it is on
// without depth. Empty when Far depth is off or the export is absent.
[[nodiscard]] std::string format_far_depth_line(const DiagnosticInputs& inputs, DiagnosticColor& color);
// DCS VR Control (0007): "VRAM 28.4 / 32.0 GB" - what every process has
// resident in the adapter's dedicated memory against that memory, where the
// adapter-wide figure can be read, followed by this process's own usage and
// budget; this process's usage against its budget otherwise. Gigabytes are
// 2^30 bytes, as the GPU's own figures are. Amber from 90% of the total (or
// of the budget, for this process), red past the budget: the driver starts
// moving this process's memory out to system RAM there.
[[nodiscard]] std::string format_vram_line(const VramStatus& vram, DiagnosticColor& color);
[[nodiscard]] std::vector<DiagnosticLine> format_diagnostic_lines(const DiagnosticInputs& inputs);
// DCS Control (0232): what the panel draws. Visible: format_diagnostic_lines
// alone - the Framegen line already names the mode the frame generation key
// chose (0228), and its line inserted first pushed the full panel's last line
// (VRAM or the hide hint) off and shifted every other for 2.5 s. Hidden: the
// key's line `flash` alone (empty when there is none), drawn in the strip.
[[nodiscard]] std::vector<DiagnosticLine> diagnostic_panel_lines(
    const DiagnosticInputs& inputs, const std::string& flash, bool panel_visible);

inline constexpr std::uint32_t kDiagnosticPanelWidth = 768;
inline constexpr std::uint32_t kDiagnosticPanelHeight = 216; // DCS Control (0018, 0023): two more lines (0026: the dual camera shares Depth boost's)
// DCS Control (0228): the strip of the panel's image (its first line) shown
// alone for a moment after the frame generation key, the panel being hidden.
inline constexpr std::uint32_t kDiagnosticPanelFlashHeight = 32;
// Characters per line at the panel's fixed glyph scale; longer lines are cut.
[[nodiscard]] std::size_t diagnostic_panel_columns(std::uint32_t width) noexcept;
// Premultiplied RGBA (or BGRA) with a translucent dark background.
[[nodiscard]] std::vector<std::uint32_t> rasterize_diagnostic_panel(
    std::uint32_t width, std::uint32_t height, const std::vector<DiagnosticLine>& lines, bool bgra);
// Beside the counter's corner (upper_right when the counter is off), towards
// the centre, inside the same central 90 degrees.
[[nodiscard]] OverlayPlacement diagnostic_panel_placement(
    FpsOverlayPosition position, float left, float right, float down, float up) noexcept;

} // namespace xrfg
