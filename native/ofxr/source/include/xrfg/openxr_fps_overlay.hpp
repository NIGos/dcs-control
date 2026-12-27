#pragma once

#include "xrfg/fps_overlay_model.hpp"
#include "xrfg/diagnostic_overlay_model.hpp"
#include "xrfg/fg_mode_key.hpp"
#include "xrfg/overlay_ini_values.hpp" // DCS Control (0149)
#include "xrfg/steamvr_delivery.hpp"
#include <d3d11_4.h>
#include <d3d12.h>
#include <openxr/openxr.h>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace xrfg {

// Tests only: stands for the keyboard, with the game in front (null: the real ones).
void set_overlay_keys_for_tests(bool (*down)(const DiagnosticHotkey& key)) noexcept;

// Owns only its VIEW space and small color swapchain. Never modifies a game
// image, temporal history, game space, optical-flow job, or frame schedule.
class OpenXrFpsOverlay final {
public:
    OpenXrFpsOverlay(XrInstance instance, XrSession session, XrSystemId system,
        PFN_xrGetInstanceProcAddr get_proc, PFN_xrEndFrame end_frame,
        ID3D12Device* device12, ID3D12CommandQueue* queue12,
        ID3D11Device* device11, const std::filesystem::path& ini,
        // Borrowed, owned by the session, and may be null. Shared with the
        // presenter, which reads the vsync anchor from the same connection.
        SteamVrDelivery* delivery);
    ~OpenXrFpsOverlay();
    // DCS Control (0042): the session's runtime-entry gate (D3D11: one
    // runtime call at a time across the application's thread and the
    // presenter). Runs `call` inside it when it can be taken at once and
    // returns true; returns false without running it otherwise. Each image
    // upload (acquire, wait, copy, release) goes through it; one that cannot
    // is tried again on the application's next frame. None set: uploads run
    // ungated.
    using RuntimeGate = std::function<bool(const std::function<void()>& call)>;
    void set_runtime_gate(RuntimeGate gate) noexcept;
    // DCS Control (0149): where each refresh takes the ini's position,
    // panel_position and foveated_layers from (the live ini watcher's last
    // reading, no file IO on the frame thread). None set, or the source has
    // no reading: the refresh reads `ini` itself, as before.
    void set_ini_source(OverlayIniSource source) noexcept;
    // DCS VR Control diagnostic panel: the generation state shown on it. Called
    // on the application's end-frame thread before application_frame.
    void set_generation_status(const GenerationStatus& status) noexcept;
    // DCS VR Control (0007): `[ofxr] diag_vram` - the panel's VRAM line, as
    // last sampled off the render path. `show` false leaves the line out.
    void set_vram_status(const VramStatus& status, bool show) noexcept;
    // DCS Control (0228, GitHub #68): the frame generation key
    // (DCSVR_FG_HOTKEY, a keyboard key or a joystick button): called on the
    // application's end-frame thread, under the overlay's lock (the handler
    // must not call back into the overlay), when the key is pressed with the
    // game in front; the line it returns is shown on the panel for 2.5 s (the
    // panel's first line alone while the panel is hidden). None set: the key
    // is not read.
    using FgModeKeyHandler = std::function<FgMode()>; // the mode it switched to
    void set_fg_mode_key_handler(FgModeKeyHandler handler) noexcept;
    using HelmetKeyHandler = std::function<std::string(bool, unsigned)>;
    bool set_helmet_key_handler(HelmetKeyHandler handler) noexcept;
    // Whether the diagnostic panel is currently toggled on (session only).
    [[nodiscard]] bool diagnostic_visible() const noexcept;
    // Called on the application's end-frame thread, not the presenter thread.
    // Draws at most 4 Hz; no explicit GPU fence wait, image-wait timeout zero.
    void application_frame(const XrFrameEndInfo* info) noexcept;
    // `new_content` is false for a repeat - the presenter handing the runtime
    // a frame it already submitted, to keep the cadence when the application
    // produced nothing. The quad still goes on, but it is not a frame and the
    // counter must not treat it as one.
    [[nodiscard]] XrResult end_frame(
        const XrFrameEndInfo* info, bool synthetic, bool new_content = true);
    void reset_metrics() noexcept;
    // Terminal for this session. Keep resources alive until normal teardown;
    // stop adding the quad or uploading textures immediately.
    void suspend() noexcept;
    [[nodiscard]] FpsSnapshot metrics() const noexcept;
    // Angular counter bounds for a diagnostic burned into the S projection.
    // Available without a spare runtime quad layer; Off/suspend disables it.
    [[nodiscard]] std::optional<OverlayPlacement> marker_placement() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace xrfg
