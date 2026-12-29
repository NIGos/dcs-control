#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include "xrfg/overlay_ini_values.hpp" // DCS Control (0149)
#include "xrfg/fg_mode_key.hpp" // DCS Control (0228)

namespace xrfg::embedded {
// CPU-only interface: no NGX/FFX structures cross the host/backend ABI boundary.
struct Settings {
    bool enabled{true};
    int backend{}; // 0 FidelityFX, 1 NVIDIA
    int preset{1}; // 0 slow, 1 medium, 2 fast
    int scale{2}; // 0 full, 1 three-quarter, 2 half
    bool backward{};
    int motion_vectors{}; // 0 optical flow, 1 DLSS ingress
    int frame_generation{}; // ABI compatibility: standalone accepts only 0.
    bool operator==(const Settings&) const = default;
};
struct Snapshot {
    Settings desired{};
    std::uint64_t revision{1};
    unsigned sessions{}, pending{}, bypass{}, ready{}, errors{};
    long last_error{};
    // DCS Control (0066): `[ofxr] nvidia_occlusion_aware` as last taken in
    // live (0 or 1); -1 while nothing has been, when each session keeps the
    // value it read at its start. Not in Settings: the provider ABI's
    // requests carry no such field, and one must not reset it.
    std::int32_t occlusion_aware{-1};
    // DCS Control (0104): the [ofxr] quality keys' bits (implicit_layer::kFgQualityKeys)
    // as last taken in live; -1 while nothing has been (each session keeps its own).
    std::int64_t fg_quality{-1};
    // DCS Control (0228, GitHub #68): Native, generation paused while the
    // game runs (`[ofxr] native_frame_gen` or the frame generation key). Not
    // in Settings for the same reason as occlusion_aware; every session's
    // apply_embedded_control runs as disabled while it is set, and resumes
    // (a revision) when it is cleared. desired.enabled is left as it is.
    bool native{};
};
Snapshot snapshot();

// HUD fix: `[ofxr] hud_fix` as the sessions have it: 1 on, 0 off, -1 while
// nothing has read the ini. No lock. What it does is told in the frame
// generation log (live_settings 1278 and 1280 to 1283), by the live watcher's thread.
int hud_fix_state() noexcept;
bool request(Settings settings); // persists only owned keys; false means INI write failed
std::uint64_t attach();
void detach(std::uint64_t id);
void applied(std::uint64_t id, std::uint64_t revision, bool enabled, long error);
bool logging_setting();
bool set_logging_setting(bool enabled); // next process: logger is initialized once
int overlay_setting();
bool set_overlay_setting(int position); // existing overlay polls its INI live

// DCS Control (0066): the optical flow keys of ofxr_bridge.ini a running
// session follows. DCS Control writes them while DCS runs (temporary file and
// rename); adopt_live takes them in without writing the ini, bumps the
// revision when one differs, and every session's apply_embedded_control then
// rebuilds its synthesis on its own frame thread, as for a menu request.
// Backend, enabled and motion_vectors are left as they are: start-only.
struct LiveFlow {
    int preset{1}; // as Settings::preset
    int scale{2}; // as Settings::scale
    bool backward{};
    std::uint32_t occlusion_aware{}; // 0 or 1
    std::uint32_t fg_quality{}; // DCS Control (0104): implicit_layer::kFgQualityKeys' bits
    bool operator==(const LiveFlow&) const = default;
};
// Bits of LiveAdoption::keys (and of the live_settings record's c).
inline constexpr std::uint32_t kLivePreset = 1U;
inline constexpr std::uint32_t kLiveScale = 2U;
inline constexpr std::uint32_t kLiveBidirectional = 4U;
inline constexpr std::uint32_t kLiveOcclusion = 8U;
inline constexpr std::uint32_t kLiveFgQuality = 16U; // DCS Control (0104)
struct LiveAdoption {
    std::uint32_t keys{}; // what differed; 0: nothing taken in
    LiveFlow before{}, after{};
    std::uint64_t revision{};
};
// `first`: the occlusion value only sets the baseline, no change (each session
// already read the same file at its start).
LiveAdoption adopt_live(const LiveFlow& flow, bool first = false);
// The live_settings record's a and b: preset (Settings::preset) in bits 0-7,
// the input scale in percent (100, 75, 50) in bits 8-15, bidirectional in bit
// 16, occlusion_aware in bits 24-31; DCS Control (0104): the quality keys' bits in 32-47.
[[nodiscard]] std::uint64_t live_flow_code(const LiveFlow& flow) noexcept;

// DCS Control (0095): `[ofxr] diag_vram` as the live watcher last read it (0
// or 1); -1 before any read. Each session compares it with what it shows on
// its xrEndFrame thread and turns the panel's VRAM line and the sampler's
// memory reading on or off (an atomic read: no file IO on a frame thread).
[[nodiscard]] int live_diag_vram() noexcept;

// DCS Control (0145): `[ofxr] busy_wait_us` as the live watcher last read it
// (0, off, when the key is missing; clamped to 0-2000 by its reader,
// xrfg::pair_busy_wait_budget_us); -1 before any read. The bound, per frame
// (xrfg::PairBusyFrameBudget), of the waits for pairs refused as busy after
// an earlier swapchain of the frame paired.
[[nodiscard]] int live_busy_wait_us() noexcept;

// DCS Control (0256): `[ofxr] prime_busy_wait_us` and
// `[ofxr] cold_busy_wait_us` (0-10000 us), the same way; both 0, off, when
// missing. The bounds of the waits for a refused prime, and for any refused
// frame whose pass-through would have a runtime swapchain made again.
[[nodiscard]] int live_prime_busy_wait_us() noexcept;
[[nodiscard]] int live_cold_busy_wait_us() noexcept;

// DCS Control (0216): whether the submission trace (0093) is switched on, as
// the live watcher last looked: `[ofxr] dev_submission_trace` non-zero (read as
// GetPrivateProfileIntW reads it) or a file ofxr_submission_trace.flag next to
// the layer, 1 on and 0 off; -1 before any read. The watcher looks on every
// poll (250 ms, on its own thread), so trace_runtime_submission reads an atomic
// instead of the ini and the file system on the application's thread.
[[nodiscard]] int live_submission_trace() noexcept;

// DCS Control (0099): `[ofxr] foveated_single_layer` as the live watcher last
// read it (1 also when the key is missing, 0 when it is 0); -1 before any
// read. Each session's presenter follows it from its next fresh submission.
[[nodiscard]] int live_foveated_single_layer() noexcept;

// DCS Control (0262): `[ofxr] presenter_priority` as the live watcher last
// read it (0, 1 or 2); -1 before any read. The presenter's thread follows it
// at its next slot.
[[nodiscard]] int live_presenter_priority() noexcept;

// DCS Control (0146): `[ofxr] reset_prime_private` as the live watcher last
// read it (0 when the key is missing or 0, 1 otherwise); -1 before any read.
// On: a frame whose pair a swapchain refused as busy goes down as a prime on
// the private swapchains instead of as the application's own composition.
// The setter is the watcher's: it returns the value before.
[[nodiscard]] int live_reset_prime_private() noexcept;
int exchange_live_reset_prime_private(int value) noexcept;

// DCS Control (0237): `[ofxr] release_offset_unfit` as the live watcher last
// read it (0 without the key); -1 before any read. Each session
// follows it at its next 2X release.
[[nodiscard]] int live_release_offset_unfit() noexcept;

// DCS Control (0257): `[ofxr] triple_depth_keep`, the same way. Each session
// follows it at its next release.
[[nodiscard]] int live_triple_depth_keep() noexcept;

// DCS Control (0220): `[ofxr] free_cadence` (bit 0) and `free_cadence_slots`
// (bit 1) as the live watcher last read them (each 1 only when the key reads
// non-zero, as the session's start read them; the slots bit as written, the
// layer applies it only under free_cadence); -1 before any read. The watcher
// keeps the last reading while the file is missing or has no [ofxr] section.
// Each session's wait thread compares it with the mode it runs and switches at
// its next xrWaitFrame (apply_live_free_cadence).
[[nodiscard]] int live_free_cadence() noexcept;

// "Fast head-turn compensation" (docs/EDGE_LEAD.md): `[ofxr] edge_lead`, `edge_lead_light_ms` and `edge_rim` as the live watcher last read
// them, held inside their limits; all 0 before any read and with no watcher left. Followed at the next xrWaitFrame
// (edge_lead_layer.hpp); the rim's width is the one of the session's start.
struct EdgeLeadKeys {
    std::uint8_t mode{}; // 0 off, 1 on, 2 calculate and log only
    std::uint8_t rim{};  // degrees
    std::int16_t light_ms{};
    bool operator==(const EdgeLeadKeys&) const = default;
};
[[nodiscard]] EdgeLeadKeys live_edge_lead() noexcept;
[[nodiscard]] EdgeLeadKeys read_edge_lead(const std::filesystem::path& ini) noexcept; // from the file, now

// DCS Control (0149): the FPS overlay's three ini values (xrfg::OverlayIniValues:
// [overlay] position and panel_position, [ofxr] foveated_layers) as a live
// watcher last read them, when it made the session and then every 250 ms only
// when the file changed, off every frame thread. False while no watcher has a
// reading (none made yet or all destroyed, or the file could not be found at
// the last poll): the overlay then reads the file itself, as before. Given to
// the overlay by OpenXrFpsOverlay::set_ini_source.
[[nodiscard]] bool live_overlay_ini(OverlayIniValues& values) noexcept;

// DCS Control (0157): [ofxr] triple_frame_gen and adaptive_frame_gen as the
// live watcher last read them with read_ofxr_section (the same function and
// file the session's quarter-second poll in apply_live_frame_multiplier read
// on the render thread), off every frame thread. `found` false: the watcher's
// last read found the file without an [ofxr] section (the poll then changes
// nothing, as before). The function returns false while no watcher has a
// reading (none made yet or all destroyed, or the file could not be found at
// the last poll): the poll then reads the file itself, as before.
struct LiveFrameMultiplierIni {
    bool found{};
    bool triple_frame_gen{};
    bool adaptive_frame_gen{};
};
[[nodiscard]] bool live_frame_multiplier_ini(LiveFrameMultiplierIni& values) noexcept;

// DCS Control (0228, GitHub #68): the frame generation mode in flight.
// Snapshot::native as an atomic (the frame thread's quarter-second poll).
[[nodiscard]] bool native_requested() noexcept;
// The frame generation key pressed: Native pauses generation (a revision);
// Auto or 2x (or 3x) resume it (a revision when it was paused) and override
// triple_frame_gen / adaptive_frame_gen for the multiplier poll
// (key_multiplier_override) until DCS Control writes one of the three keys
// (native_frame_gen, triple_frame_gen, adaptive_frame_gen) again: the app's
// later choice wins, and the key's lasts until then or the next session.
void request_fg_mode_from_key(FgMode mode);
// The key's Auto, 2x or 3x for the multiplier poll; FgMode::none while the
// ini's keys hold (none pressed, or the app wrote them since).
[[nodiscard]] FgMode key_multiplier_override() noexcept;
// The watcher's: `[ofxr] native_frame_gen` read with the multiplier's keys.
// `changed_mode` true when one of the three differs from its last reading
// (or `first`, a session's first read): native follows the ini and the key's
// override is dropped. Returns whether native changed (a revision).
bool adopt_live_fg_mode(bool native, bool changed_mode);

// DCS Control (0066): one per session. It reads ofxr_bridge.ini once when made
// (on the xrCreateSession thread), then every 250 ms on a thread of its own:
// only when the file's time or size changed, and then the [ofxr] section in
// one read. Live keys go to adopt_live; a start-only key that differs from
// what the session started with is logged (live_settings result=2) and left
// for the next launch. No file IO on a frame or presenter thread. Destroyed
// (thread stopped and joined, at most one poll) with the session, before the
// layer can be unloaded, as GpuStatsSampler.
class LiveIniWatcher final {
public:
    explicit LiveIniWatcher(std::filesystem::path module_directory);
    ~LiveIniWatcher();
    LiveIniWatcher(const LiveIniWatcher&) = delete;
    LiveIniWatcher& operator=(const LiveIniWatcher&) = delete;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
