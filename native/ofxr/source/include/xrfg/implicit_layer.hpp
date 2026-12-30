#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace xrfg::implicit_layer {

// One manual-reset kernel event per arm. Old readers retain their own event;
// re-arming cannot accidentally reactivate a session that was already stopped.
[[nodiscard]] std::wstring arm_signal_name(const std::filesystem::path& manifest);
[[nodiscard]] void* create_arm_signal(const std::filesystem::path& manifest,
                                      std::wstring* error = nullptr) noexcept;
[[nodiscard]] bool signal_arm_stop(const std::filesystem::path& manifest,
                                    std::wstring* error = nullptr) noexcept;
class ManualArmControl {
public:
    explicit ManualArmControl(const std::filesystem::path& module_directory) noexcept;
    ~ManualArmControl();
    ManualArmControl(const ManualArmControl&) = delete;
    ManualArmControl& operator=(const ManualArmControl&) = delete;
    [[nodiscard]] bool stop_requested() const noexcept;
private:
    void* event_{};
    bool managed_{};
};

inline constexpr wchar_t kRegistrySubkey[] =
    L"SOFTWARE\\Khronos\\OpenXR\\1\\ApiLayers\\Implicit";
inline constexpr wchar_t kManifestPrefix[] =
    L"XR_APILAYER_XRFrameBridge_manual-";
inline constexpr wchar_t kManifestSuffix[] = L".json";
// The Vulkan implicit layer that serialises queue submissions, registered
// beside the OpenXR one while the bridge is armed with Vulkan support on.
// Same value scheme: the manifest path as the value name, DWORD 0.
inline constexpr wchar_t kVulkanRegistrySubkey[] =
    L"SOFTWARE\\Khronos\\Vulkan\\ImplicitLayers";
inline constexpr wchar_t kVulkanManifestPrefix[] =
    L"OFXR_vulkan_queue_manual-";
inline constexpr wchar_t kVulkanLayerName[] = L"VK_LAYER_OFXR_queue_serialize";
inline constexpr wchar_t kVulkanLayerDll[] = L"OFXR_vulkan_queue_layer.dll";

enum class RegistryScope {
    current_user,
    local_machine,
};

[[nodiscard]] RegistryScope registry_scope_for_integrity_rid(
    std::uint32_t integrity_rid) noexcept;
[[nodiscard]] RegistryScope preferred_registry_scope() noexcept;
[[nodiscard]] std::wstring_view registry_scope_name(RegistryScope scope) noexcept;

enum class ConfiguredFlowBackend {
    fidelity_fx,
    nvidia,
};

enum class ConfiguredNvidiaPerformancePreset {
    slow,
    medium,
    fast,
};

enum class ConfiguredNvidiaInputScale {
    full,
    three_quarter,
    half,
};

struct ConfiguredNvidiaOptions {
    ConfiguredNvidiaPerformancePreset preset{
        ConfiguredNvidiaPerformancePreset::medium};
    ConfiguredNvidiaInputScale input_scale{
        ConfiguredNvidiaInputScale::half};
    bool bidirectional{};
};

[[nodiscard]] ConfiguredFlowBackend read_flow_backend(
    const std::filesystem::path& module_directory) noexcept;

// `[ofxr] deep_pipeline`: one display period of extra depth, bought with one
// display period of latency. On unless set to 0. Read once per session, at
// xrCreateSession; the tray calls it "Prefer FPS over latency". DCS VR
// Control (0007): it applies to 3X as well (see read_triple_frame_gen).
[[nodiscard]] bool read_deep_pipeline(
    const std::filesystem::path& module_directory) noexcept;

// `[ofxr] triple_frame_gen`: two synthetic frames per application frame
// instead of one, for an application running at a third of the display rate.
// Off unless set to 1. Read at xrCreateSession and then followed while the
// session runs, where the session can take either shape. DCS VR Control
// (0007): with deep_pipeline=1 it takes 3X's own deeper pipeline on a D3D12
// binding (the D3D11 bridge's included), the shallow one otherwise. The tray
// calls it "3X Frame Gen".
[[nodiscard]] bool read_triple_frame_gen(
    const std::filesystem::path& module_directory) noexcept;

// DCS VR Control. `[ofxr] adaptive_frame_gen`: the session moves between 2X
// and 3X on its own, from the application's measured work per frame; the
// triple_frame_gen value is the mode it starts in, and a change of it while
// the session runs is taken as the user's choice: the session switches to it
// and the adaptive dwell starts over from there. Off unless set to 1. Read at
// xrCreateSession, where it reserves what 3X needs, and then followed live.
[[nodiscard]] bool read_adaptive_frame_gen(
    const std::filesystem::path& module_directory) noexcept;

// DCS VR Control. `[ofxr] display_time_correction`: the display time the
// application is told under the presenter names the scanout its real frame
// actually lands on (measured), so it predicts its head pose for when the
// frame is shown. On unless set to 0. Read once per session.
[[nodiscard]] bool read_display_time_correction(
    const std::filesystem::path& module_directory) noexcept;

// DCS VR Control (0006). `[ofxr] late_frame_skip`: in 3X, on a runtime other
// than SteamVR, a first synthetic that keeps reaching the runtime late is not
// made while that lasts, and its slot re-presents the previous real frame on
// time instead. Read once per session.
//
// DCS VR Control (0009): off unless set to 1. A skipped first synthetic turns
// 3X's 90 fresh frames a second into 60 (two of every three slots), and on a
// live DCS flight the skip, once on, held for minutes: its exit test needed
// the first synthetic ready three periods after release, which a pipelined
// application whose frame took 36-40 ms from release to synthesis never
// was. The deeper pipeline now takes as many slots as that latency needs
// (xrfg::latency::TripleDepth), and the skip, where it is turned on, engages
// only once that depth is exhausted - a last resort for an application that
// has fallen below a third of the refresh rate.
[[nodiscard]] bool read_late_frame_skip(
    const std::filesystem::path& module_directory) noexcept;

// DCS VR Control (0007). `[ofxr] adaptive_probe`: under adaptive 2X/3X, a
// stable 3X tries 2X now and then and keeps it when it holds (see
// xrfg::latency::AdaptiveConfig::probe). On unless set to 0. Read once per
// session.
[[nodiscard]] bool read_adaptive_probe(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0032). `[ofxr] adaptive_cadence`: under adaptive_frame_gen=1,
// the session keeps 2X's shape and each application frame gets the
// synthetics its own interval needs - one or two - instead of one
// multiplier for seconds at a time, and an application with room to spare
// at the full rate is shown unchanged (1X); see
// xrfg::latency::CadenceController. Off unless set to 1. Read once per
// session.
[[nodiscard]] bool read_adaptive_cadence(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0070). `[ofxr] cadence_preference`: how readily adaptive
// cadence passes frames through - 0 steady (0032's rule), 1 balanced, 2 rate;
// see xrfg::latency::CadencePreference. 0 where absent or anything else. Read
// once per session.
[[nodiscard]] std::uint32_t read_cadence_preference(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0160). `[ofxr] free_cadence`: under adaptive cadence, the
// application is not held to its frame's cadence; each frame's cadence is
// the refreshes until its successor can be ready (see
// xrfg::latency::free_cadence). Off unless set to 1. Read once per session.
[[nodiscard]] bool read_free_cadence(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0210). `[ofxr] free_cadence_slots`: under free cadence, each
// pair's slots show content on one smooth line (xrfg/free_slots.hpp): its
// synthetics at the slots' own fractions, and the slot at the real frame's
// display time a synthetic where it is not the real frame. Off unless set to 1
// (and nothing without free_cadence=1). Read once per session.
[[nodiscard]] bool read_free_cadence_slots(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0210). A free cadence's slots value in us, `[ofxr] <key>`:
// `fallback` where absent, clamped to [low, high].
[[nodiscard]] std::int32_t read_free_cadence_slots_us(
    const std::filesystem::path& module_directory,
    const wchar_t* key,
    std::int32_t fallback,
    std::int32_t low,
    std::int32_t high) noexcept;

// DCS Control (0190). `[ofxr] frame_contract`: read DCS Control's frame
// contract (Local\DcsVrFrameContract_v1; xrfg/frame_contract_reader.hpp):
// tag each application frame with DCS's content time and log the display vs
// content step once a second (adaptive_switch result 41). Measure only. Off
// unless set to 1. Read at each session's start.
[[nodiscard]] bool read_frame_contract(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0160). `[ofxr] max_extra_latency_ms`: under free cadence, a
// frame whose told time lies more than this past what adaptive cadence's own
// level would tell it gets adaptive cadence's level and hold instead. 0 (the
// default) no cap; at most 200.
[[nodiscard]] std::uint32_t read_max_extra_latency_ms(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0160). `[ofxr] free_cadence_synthesis_us`: free cadence's
// GPU-queue guard, the GPU time of one synthetic in us (a frame's synthetics
// are queued ahead of the next frame's GPU work). Default 1000; 0 no guard;
// at most 5000.
[[nodiscard]] std::uint32_t read_free_cadence_synthesis_us(
    const std::filesystem::path& module_directory) noexcept;

// DCS VR Control (0007). `[ofxr] own_binding_queue`: a D3D11 session the
// bridge took over hands every runtime a queue of the layer's own, as it
// always did on SteamVR, so a submission waits on the GPU only for what it
// names. On unless set to 0. Read once per session.
[[nodiscard]] bool read_own_binding_queue(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0078). `[ofxr] leader_lead`: at the shallow depth, off
// SteamVR, on a runtime whose xrEndFrame is seen to wait for a first
// synthetic's output and lose its slot, the application is released earlier
// by what that output was late (xrfg::latency::LeaderLead). On unless set to
// 0; nothing changes on a runtime that does not wait. Read once per session.
// At a fixed 2X with adaptive control off only with `leader_lead_fixed`
// below (0131, 0133; see xrfg::latency::HandOverBlock).
[[nodiscard]] bool read_leader_lead(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0133). `[ofxr] leader_lead_fixed`: 0131's own fence for 0078's
// detector at a fixed 2X with adaptive control off, at the shallow depth
// (Pimax's own quad views). Off unless set to 1: off, that case is 0.7.2's
// (the detector never arms there) until a flight shows a gain. Read once per
// session; nothing without `leader_lead`.
[[nodiscard]] bool read_leader_lead_fixed(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0138). `[ofxr] steady_2x_deadline`: at a steady 2X on a
// pipelined presenter with `pipelined_deep_hold`, a slot that finds nothing
// queued three quarters of a period after its wait returned re-presents the
// last real frame (presenter_transition 412), as 1X's deadline does (0059).
// On unless set to 0; read once per session.
[[nodiscard]] bool read_steady_2x_deadline(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0292). `[ofxr] compositor_pacing`: on a SteamVR runtime, the
// hand-over follows the compositor's own start and a whole refresh of error is
// taken back in one step (xrfg/compositor_pacing.hpp). Off unless set to 1;
// read once per session.
[[nodiscard]] bool read_compositor_pacing(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0079). `[ofxr] cadence_accountable`: adaptive cadence at the
// shallow depth, off SteamVR (GitHub #23). The application's release is
// moved a slot earlier when first synthetics keep being handed over late
// (xrfg::latency::ReleaseRephase); a first synthetic counts as a missed
// slot only from half a period late (xrfg::latency::cadence_leader_missed);
// and a cadence of 3 that misses as many slots as 2 did goes back to 2 and
// is not taken on missed slots alone again
// (xrfg::latency::CadenceConfig::three_accountable). On unless set to 0;
// nothing changes at a fixed 2X or 3X or in the deeper pipeline (but for the
// re-phase and three_accountable, while
// its hold has nothing it may re-present, 0241), and none of it acts
// while 0078's detector is armed (a runtime that holds
// xrEndFrame: `leader_lead` is what answers there). Read once per session.
[[nodiscard]] bool read_cadence_accountable(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0098). `[ofxr] cadence_3x_exit`: adaptive cadence under the
// balanced and rate preferences leaves 3 on the work less its own excess at 3
// (measured per scene, at most 4 ms; 0.90 of two periods until measured), and
// slots missed in the first 300 ms after a return to 2 send nothing back to 3
// (xrfg::latency::CadenceConfig::three_exit_learned). On unless set to 0 (the
// rule before: 0.85 of two periods). Read once per session.
[[nodiscard]] bool read_cadence_3x_exit(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0081). `[ofxr] release_offset_guard`: at 2X off SteamVR, the
// release offset is not stepped to where a frame that fits the slots of its
// cadence would no longer fit them, and is dropped when it is what keeps
// such a frame behind its count (xrfg::latency::ReleaseOffsetGuard). On
// unless set to 0; nothing changes while every hold waits, at 3X, at 1X or
// under 0078's lead. Read once per session.
// With the Smoothness buffer on it also refuses every step that raises the
// offset while the buffer paces the application (record 805 about once a
// second): a known limit, see xrfg::latency::ReleaseOffsetGuard.
[[nodiscard]] bool read_release_offset_guard(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0262). `[ofxr] presenter_priority`: the Windows priority of the
// presenter's thread, which hands every frame to the runtime: 0 (default, and
// anything else) as created, 1 above normal, 2 highest. Taken in live
// (embedded::live_presenter_priority).
[[nodiscard]] int read_presenter_priority(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0237). `[ofxr] release_offset_unfit`: at 2X off SteamVR, the
// release offset is not slept, and not stepped, while the application does
// not make its cadence even without it (xrfg::latency::ReleaseOffsetUnfit).
// Off unless set to 1; off with `release_offset_guard=0`. Nothing changes for
// an application that holds its cadence. Taken in live
// (embedded::live_release_offset_unfit); off there, the offset is
// slept again as the steering had it.
[[nodiscard]] bool read_release_offset_unfit(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0257). `[ofxr] triple_depth_keep`: in fixed 3X with the deeper
// pipeline, off SteamVR, a release that came a slot late does not cost a slot
// of the depth for good (xrfg::latency::triple_hold_owed). Off unless set to
// 1. Taken in live (embedded::live_triple_depth_keep).
[[nodiscard]] bool read_triple_depth_keep(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0276). `[ofxr] flow_fence_per_eye`: see
// D3D12NvidiaOpticalFlowOptions::flow_fence_per_eye. Off unless set to 1. Read
// once per session.
[[nodiscard]] bool read_flow_fence_per_eye(
    const std::filesystem::path& module_directory) noexcept;

// DCS VR Control (0007). `[ofxr] diag_vram`: the diagnostic panel shows the
// GPU's memory ("VRAM 28.4 / 32.0 GB"). Off unless set to 1. Read once per
// session.
[[nodiscard]] bool read_diag_vram(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0030). `[ofxr] nvidia_occlusion_aware`: the NVIDIA
// composition's moving-edge handling, 0 (default) or 1
// (D3D12NvidiaOpticalFlowOptions::occlusion_aware); anything else is 0. Read
// once per session.
// DCS Control (0057): levels 2 and 3 (the occlusion choice, everywhere or
// outside the cockpit mask) are gone: an old ini's 2 or 3 reads as 0.
[[nodiscard]] std::uint32_t read_nvidia_occlusion_aware(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0031). `[ofxr] cockpit_mask`: read DCS Control's cockpit mask
// (xrfg::CockpitMaskConsumer) and hand each frame's to the synthesis. Off
// (0) by default and when the key is missing. Read once per session.
[[nodiscard]] bool read_cockpit_mask(
    const std::filesystem::path& module_directory) noexcept;
// DCS Control (0035). `[ofxr] cockpit_depth`: with cockpit_mask, also read the
// cockpit depth DCS Control's engine module shares beside the mask
// (Local\DcsVrCockpitDepth_v1) and compose the cockpit by its 6DoF
// reprojection between the two real frames. Off (0) by default and when the
// key is missing. Read once per session.
[[nodiscard]] bool read_cockpit_depth(
    const std::filesystem::path& module_directory) noexcept;
// DCS Control (0036). `[ofxr] dcs_motion`: with cockpit_mask, also read DCS's
// own motion vectors the engine module shares beside the mask
// (Local\DcsVrMotion_v1) and compose the world along them where they hold
// (the optical flow elsewhere). Off (0) by default and when the key is
// missing. Read once per session.
[[nodiscard]] bool read_dcs_motion(
    const std::filesystem::path& module_directory) noexcept;
// DCS Control (0128). `[ofxr] dcs_motion_focus`: with dcs_motion, also take
// the focus views' own MVs and the per-pixel depth plane where the engine
// module publishes them (motion contract revision 4) and resample the focus
// inset from them at 4 px cells. Off (0) by default and when the key is
// missing: everything exactly as before. Read once per session.
[[nodiscard]] bool read_dcs_motion_focus(
    const std::filesystem::path& module_directory) noexcept;
// DCS Control (0049). `[ofxr] hud_symbology`: with cockpit_mask, also read the
// HUD / helmet symbology the engine module shares beside the mask
// (Local\DcsVrSymbology_v1), take it out of the real frames before the
// optical flow and the composition and put the nearest frame's back into
// each generated frame. Off (0) by default and when the key is missing. Read
// once per session.
[[nodiscard]] bool read_hud_symbology(
    const std::filesystem::path& module_directory) noexcept;
// DCS Control (0230): `[ofxr] hud_helmet_head_lock`, with hud_symbology: the
// helmet symbology re-added where the runtime's reprojection to the head pose
// at each generated frame's display time puts it back on its place in its own
// frame (xrfg/helmet_head_lock.hpp, GitHub #64), instead of at the same pixel.
// On (1) by default and when the key is missing; 0 for an A/B. Read once per
// session.
[[nodiscard]] bool read_hud_helmet_head_lock(
    const std::filesystem::path& module_directory) noexcept;
// Foveated layers. `[ofxr] foveated_layers`: the application above (Quad
// Views) submits two projection layers per eye pair instead of one composed
// image: an opaque periphery layer and a focus layer blended by its alpha
// (unpremultiplied), whose field of view follows the gaze. With it the
// generated frames take their alpha from the current real frame at the very
// pixel, 0034's focus-edge band is not applied, the FPS counter and the
// panel are placed by the projection layer with the widest field of view,
// and the smooth cursor and the HUD symbology are left out of every
// swapchain that is not that layer's. Off (0) by default and when the key is
// missing: everything exactly as before. Read once per session.
[[nodiscard]] bool read_foveated_layers(
    const std::filesystem::path& module_directory) noexcept;
// DCS Control (0099): `[ofxr] foveated_single_layer` (with foveated_layers):
// a frame with a periphery and a focus projection layer is composed into one
// image per eye before the runtime sees it and goes down as ONE opaque
// projection layer (the runtime then has no layer border to sample across with
// its chromatic aberration correction, and no focus alpha to blend over its own
// periphery). 1 (also when the key is missing) on, 0 the two layers as before.
// Read at the session's start, then followed live (embedded::
// live_foveated_single_layer).
[[nodiscard]] bool read_foveated_single_layer(
    const std::filesystem::path& module_directory) noexcept;
// DCS Control (0099): `[ofxr] foveated_single_layer_scale`, the composed
// image's size in percent of the runtime's recommended view size: 25 to 200,
// 100 when missing or out of range. Read once per session.
[[nodiscard]] std::uint32_t read_foveated_single_layer_scale(
    const std::filesystem::path& module_directory) noexcept;
// Foveated layers. `[ofxr] foveated_periphery_flow_scale` (with
// foveated_layers): the optical flow's input scale, in percent, for the
// swapchains of the periphery layer alone: 50, 75 or 100. The periphery image
// is small (about a fifth of the composed image's side), so its flow at the
// session's 50 % has one vector per 8 periphery pixels; 100 gives it one per
// 4. The focus layer keeps the session's nvidia_input_scale. Returns 0 (the
// session's scale for every swapchain, the default) when the key is missing
// or holds anything else. Read once per session.
[[nodiscard]] std::uint32_t read_foveated_periphery_flow_scale(
    const std::filesystem::path& module_directory) noexcept;
// Foveated layers. `[ofxr] foveated_uncovered_alpha` (with foveated_layers):
// on the focus layer, a generated frame's alpha goes to 0 where the previous
// focus image has no content for it (after a gaze move), over a ramp of this
// many focus pixels inside the previous image's edge, so the periphery
// layer's interpolated pixels show there instead of the current focus frame
// alone. 0 (the default, and a missing key): off, exactly as before; values
// above 64 read as 64. Read once per session.
[[nodiscard]] std::uint32_t read_foveated_uncovered_alpha(
    const std::filesystem::path& module_directory) noexcept;
// Foveated layers, round 6 (with foveated_layers; both off (0) by default and
// when missing; read once per session).
// `[ofxr] foveated_uncovered_exact` (with foveated_uncovered_alpha): the
// alpha ramp follows the exact geometry of the previous focus image alone,
// not also the place the flow vector reads it at.
// `[ofxr] foveated_uncovered_fill`: where the previous focus image has no
// content, the generated frame is the current focus frame moved along the
// pair's own flow from inside the previous image, at full resolution with
// its own alpha, instead of a held frame (key off) or the periphery layer
// (foveated_uncovered_alpha, which stays the fallback where it is set too).
[[nodiscard]] bool read_foveated_uncovered_exact(
    const std::filesystem::path& module_directory) noexcept;
// Round 7: a number, 0 off, 1 the focus pair's own flow, 2 the periphery
// layer's flow of the same pair (1's where that is not to be had); anything
// above 2 reads as 2.
[[nodiscard]] std::uint32_t read_foveated_uncovered_fill(
    const std::filesystem::path& module_directory) noexcept;
// DCS Control (0104): the frame-generation quality keys, each 0 (default) or
// 1, and the bit of D3D12NvidiaOpticalFlowOptions::fg_quality each sets
// (xrfg::kFgQuality*, d3d12_frame_synthesizer.hpp). Live: a running session
// takes a change in (0066's watcher) without a rebuild: they are shader bits
// (D3D12FrameSynthesizer::set_fg_quality).
struct FgQualityKey {
    const wchar_t* name;
    std::uint32_t bit;
    std::uint32_t missing{}; // DCS Control (0282): the value of a missing key
};
inline constexpr std::array<FgQualityKey, 10> kFgQualityKeys{{
    {L"dcs_motion_sky_occlusion", 1U},
    {L"nvidia_edge_choice", 2U},
    {L"dcs_motion_mask_band", 4U},
    {L"dcs_motion_hud_guard", 8U},
    {L"dcs_motion_cover", 16U}, // DCS Control (0130)
    {L"sharp_composition", 32U}, // DCS Control (0141): with foveated_layers only
    {L"flow_input_fill", 64U}, // DCS Control (0260): NVIDIA's flow input
    {L"flow_input_srgb", 128U}, // DCS Control (0261): FidelityFX's flow input
    {L"cockpit_head_mesh", 256U, 1U}, // DCS Control (0282): with cockpit_depth; on unless 0
    {L"hud_fix", 512U}, // HUD fix: the still mask, NVIDIA's compositions
}};
[[nodiscard]] std::uint32_t read_fg_quality(
    const std::filesystem::path& module_directory) noexcept;
// DCS Control (0057): `[ofxr] content_time_fraction` (0037) and
// `slot_content_time` (0039) are gone; an old ini's keys are ignored.
// DCS Control (0038). `[ofxr] parallel_eye_synthesis` (a developer key):
// where synthesis runs on a queue of the layer's own (a D3D12 session, or a
// D3D11 one through the bridge), 1 gives each application swapchain's
// synthesizer a queue of its own, so one eye's synthesis stops waiting
// behind the other's, with the same pixels; the eyes' NVIDIA optical-flow
// jobs may then run on the engine at the same time. 0 (off), the default,
// when the key is missing and for anything else. Read once per session.
// DCS Control (0057): level 2 (the flows in one order) is gone and reads as
// 0.
[[nodiscard]] std::uint32_t read_parallel_eye_synthesis(
    const std::filesystem::path& module_directory) noexcept;
// DCS Control (0034). `[ofxr] lazy_synthetic_slot`: adaptive 2X/3X at the
// shallow depth makes the synthetic ring's second slot (one more private
// swapchain per application swapchain) only when 3X, or adaptive cadence's
// frame of three, first needs it, on a thread of its own; 3X waits at 2X
// until it is there. On (1) by default; 0 makes both slots at arming, as
// before. Read once per session.
[[nodiscard]] bool read_lazy_synthetic_slot(
    const std::filesystem::path& module_directory) noexcept;
// DCS Control (0034). `[ofxr] cockpit_parallax_limit`: the cockpit's
// worst-case parallax between two real frames (at 0.6 m, in output pixels)
// over which the cockpit mask's same-pixel rule is off for that eye and pair
// (xrfg::cockpit_parallax_pixels). 0.5 by default (also for a missing or
// unreadable value); 0 turns the gate off (0031's rule as it was). Read once
// per session.
[[nodiscard]] float read_cockpit_parallax_limit(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0057): `[ofxr] fast_composition` (0033) is gone; an old ini's
// key is ignored.

// DCS Control (0050). `[ofxr] pipelined_deep_hold`: at 2X with the deeper
// pipeline on a pipelined presenter (DCS: wait and end on two threads), the
// deeper pipeline's hold re-presents the previous real frame from the
// late-frame skip's copy (one made of the layer's own projection layers
// only), so the hold engages and the queue keeps its extra slot. Off (0) by
// default and when the key is missing. Read once per session.
[[nodiscard]] bool read_pipelined_deep_hold(
    const std::filesystem::path& module_directory) noexcept;
// DCS Control (0291). `[ofxr] pipelined_deep_hold_panels`: with
// `pipelined_deep_hold`, also a real frame with quad or cylinder layers (a
// kneeboard, a performance panel). On unless the key is 0. Read once per
// session.
[[nodiscard]] bool read_pipelined_deep_hold_panels(
    const std::filesystem::path& module_directory) noexcept;
// DCS Control (0050). `[ofxr] async_arm`: frame generation for a swapchain a
// projection layer names for the first time (a D3D12 session, the D3D11
// bridge's included) is armed on a thread of its own; its frames pass
// through until it is ready, instead of one long hold inside xrEndFrame. Off
// (0) by default and when the key is missing. Read once per session.
[[nodiscard]] bool read_async_arm(
    const std::filesystem::path& module_directory) noexcept;
// Start-up stall (notes-r4, round 5). `[ofxr] warm_private_images`: before
// the presenter starts, every image of the private swapchains is named once
// in a frame, in projection layers under the frame's own, so the runtime's
// first-use cost (Pimax: 8-10 ms per view named, 35 ms more per array
// swapchain) is paid at the briefing and on the first frames after a load
// instead of on the first generated frames. Both modes. Off (0) by default
// and when the key is missing. Read once per session.
[[nodiscard]] bool read_warm_private_images(
    const std::filesystem::path& module_directory) noexcept;

// DCS VR Control (0008). `[ofxr] lazy_runtime_swapchains`: a bridged D3D11
// session's colour swapchains hold no runtime swapchain of their own while
// nothing is shown from it - the application renders into the bridge's
// shared textures, generation shows them through the layer's private
// swapchains, and a runtime swapchain is made only for a frame that names
// the application's swapchain directly (and given back once none has for
// `lazy_runtime_reclaim_ms`, 5000 by default). On unless set to 0. Read once
// per session.
[[nodiscard]] bool read_lazy_runtime_swapchains(
    const std::filesystem::path& module_directory) noexcept;
[[nodiscard]] std::uint32_t read_lazy_runtime_reclaim_ms(
    const std::filesystem::path& module_directory) noexcept;

// DCS VR Control (0008). `[ofxr] history_in_place`: on such a lazy
// swapchain, frame generation reads the application's frames straight from
// the bridge's shared textures instead of copying each into a history ring
// of its own. On unless set to 0. Read once per swapchain.
[[nodiscard]] bool read_history_in_place(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0258). `[ofxr] private_ring_textures`: under the foveated single
// layer, the private rings' outputs are one texture of the layer's per slot
// instead of a runtime swapchain of three images (PrivateTexture in
// openxr_layer.cpp). Off unless set to 1. Read once per session.
[[nodiscard]] bool read_private_ring_textures(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0277). `[ofxr] composed_ring_textures`: without foveated_layers,
// the same textures for the one composed layer, shown through one runtime
// swapchain per application swapchain (SharedShown in openxr_layer.cpp). A copy
// per image shown for five images less per eye at 3X or the deeper pipeline.
// Off unless set to 1. Read once per session.
[[nodiscard]] bool read_composed_ring_textures(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0278). `[ofxr] current_in_place`: with private_ring_textures, a
// real frame is composed from the history's texture itself: no texture and no
// copy for its slots (PrivateTexture::borrowed in openxr_layer.cpp). Not with
// free cadence or hud_symbology. Off unless set to 1. Read once per session.
[[nodiscard]] bool read_current_in_place(
    const std::filesystem::path& module_directory) noexcept;

// DCS VR Control (0008). `[ofxr] visibility_mask`: the generated frame's
// final draw skips what the runtime's visibility mask (XR_KHR_visibility_mask)
// says the lens never shows. On unless set to 0. Read once per instance.
[[nodiscard]] bool read_visibility_mask(
    const std::filesystem::path& module_directory) noexcept;

// DCS VR Control (0010). `[ofxr] smooth_cursor`: generated frames draw the
// application's mouse cursor where it is at their own instant (see
// D3D12SmoothCursorOptions). Off unless set to 1. Read when a swapchain's
// synthesis is set up.
[[nodiscard]] bool read_smooth_cursor(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0082). `[ofxr] cursor_follow_mouse`: the smooth cursor's
// detection takes, of what could be the cursor in a frame, the candidate
// that moves with the mouse instead of the one that scores best (a HUD's
// symbols and the cockpit's small lights look like the cursor's dot, and one
// of them taken once was tracked for a whole flight). Off unless set to 1.
// Read when a swapchain's synthesis is set up.
[[nodiscard]] bool read_cursor_follow_mouse(
    const std::filesystem::path& module_directory) noexcept;

// DCS VR Control (0010). `[ofxr] cursor_templates`: a directory holding the
// game's Visualizer.dll, read for the cursor images when the running game has
// not loaded one of its own (see load_dcs_cursor_templates). Empty: none.
[[nodiscard]] std::filesystem::path read_cursor_templates(
    const std::filesystem::path& module_directory) noexcept;

// Held by every running session that cannot follow the "3X Frame Gen"
// switch live - one started with "Prefer FPS over latency" off, or one the
// runtime's swapchain limit pushed back to a single synthetic. The tray asks
// whether any exists to tell the user a game restart is needed. A named
// event, so the handle count is the session count and nothing outlives the
// last session.
class FixedFrameMultiplierMarker {
public:
    FixedFrameMultiplierMarker() noexcept = default;
    ~FixedFrameMultiplierMarker();
    FixedFrameMultiplierMarker(const FixedFrameMultiplierMarker&) = delete;
    FixedFrameMultiplierMarker& operator=(const FixedFrameMultiplierMarker&) = delete;
    void hold() noexcept;
    void release() noexcept;

private:
    void* event_{};
};

// Whether a running game holds the marker above.
[[nodiscard]] bool running_session_needs_restart_for_3x() noexcept;

// `[ofxr] vulkan_bridge`: whether the layer generates for Vulkan sessions.
// On unless the key says 0. A Vulkan session needs the queue-serialising
// Vulkan layer registered beside this one, which the tray does at every arm
// unless tray.ini says vulkan_bridge=0; without it the presenter's
// submissions race the game's on its queue.
// [ofxr] d3d11_bridge: a D3D11 session is given to the runtime as a D3D12
// one, with the application's images bridged through shared textures. On
// unless the key says 0; kept as a switch for diagnosing a title against the
// direct D3D11 path.
[[nodiscard]] bool read_d3d11_bridge(
    const std::filesystem::path& module_directory) noexcept;
[[nodiscard]] bool read_vulkan_support(
    const std::filesystem::path& module_directory) noexcept;

[[nodiscard]] ConfiguredNvidiaOptions read_nvidia_options(
    const std::filesystem::path& module_directory) noexcept;

// DCS Control (0066): the [ofxr] keys a running session follows (the optical
// flow: nvidia_preset, nvidia_input_scale, nvidia_bidirectional,
// nvidia_occlusion_aware) and the ones it reads only at its start, from one
// read of the section: a writer that replaces the file (DCS Control's
// temporary-and-rename) is seen whole, never half old, half new. The values
// mean what read_nvidia_options and read_nvidia_occlusion_aware make of the
// same text. `found`: the file has an [ofxr] section; without one nothing
// here is taken (a missing file is not a request for the defaults).
// `start_only` holds the raw text of kOfxrStartOnlyKeys, in order (empty:
// the key is missing), so a change of one can be logged and left for the
// next launch.
// DCS Control (0099): foveated_single_layer last, read here to be followed
// live (as diag_vram, it is never reported as a start-only change).
inline constexpr std::array<const wchar_t*, 18> kOfxrStartOnlyKeys{
    L"enabled", L"backend", L"motion_vectors", L"d3d11_bridge",
    L"deep_pipeline", L"pipelined_deep_hold", L"async_arm",
    L"adaptive_cadence", L"hud_symbology", L"cockpit_mask", L"cockpit_depth",
    L"dcs_motion", L"smooth_cursor", L"cursor_templates", L"diag_vram",
    L"visibility_mask", L"parallel_eye_synthesis", L"foveated_single_layer"};
struct OfxrSectionValues {
    bool found{};
    ConfiguredNvidiaOptions nvidia{};
    std::uint32_t occlusion_aware{};
    std::uint32_t fg_quality{}; // DCS Control (0104): kFgQualityKeys' bits
    // DCS Control (0140): triple_frame_gen and adaptive_frame_gen, as
    // read_triple_frame_gen and read_adaptive_frame_gen read them (off unless
    // 1). The session's quarter-second poll takes them from here, so a read
    // that finds no file is skipped instead of being taken as "2X, adaptive off".
    bool triple_frame_gen{};
    bool adaptive_frame_gen{};
    std::array<std::wstring, kOfxrStartOnlyKeys.size()> start_only{};
};
// `section`: GetPrivateProfileSectionW's buffer (key=value lines, each ended
// by a NUL). Comment lines (';', '#') are skipped; the first of a repeated
// key counts, as GetPrivateProfileStringW takes it.
[[nodiscard]] OfxrSectionValues parse_ofxr_section(std::wstring_view section);
[[nodiscard]] OfxrSectionValues read_ofxr_section(
    const std::filesystem::path& module_directory) noexcept;

[[nodiscard]] bool register_manifest(
    const std::filesystem::path& manifest,
    RegistryScope scope,
    std::wstring* error = nullptr,
    std::wstring_view registry_subkey = kRegistrySubkey) noexcept;

[[nodiscard]] bool unregister_manifest(
    const std::filesystem::path& manifest,
    RegistryScope scope,
    std::wstring* error = nullptr,
    std::wstring_view registry_subkey = kRegistrySubkey) noexcept;

[[nodiscard]] bool manifest_registered(
    const std::filesystem::path& manifest,
    RegistryScope scope,
    std::wstring_view registry_subkey = kRegistrySubkey) noexcept;

// prefix says which of the tray's manifests: the OpenXR layer's
// (kManifestPrefix) or the Vulkan layer's (kVulkanManifestPrefix).
[[nodiscard]] bool owned_manifest_path(
    const std::filesystem::path& manifest,
    const std::filesystem::path& runtime_directory,
    std::wstring_view prefix = kManifestPrefix) noexcept;

// Recognizes only tray-owned manual manifests in RuntimeLayer (legacy) or
// RuntimeLayer/vNNN. Does not require the manifest or DLL to still exist.
[[nodiscard]] bool owned_registration_path(
    const std::filesystem::path& manifest,
    const std::filesystem::path& local_directory,
    std::wstring_view prefix = kManifestPrefix) noexcept;

// Disable before deleting; read back registry state, and retain the JSON when
// deregistration fails. The caller must report a false result, never claim Off.
[[nodiscard]] bool retire_manifest(
    const std::filesystem::path& manifest,
    RegistryScope scope,
    std::wstring* error = nullptr,
    std::wstring_view registry_subkey = kRegistrySubkey) noexcept;

// Registry-first recovery across ALL versions, including missing JSON files.
// Removes only owned registration values and owned JSONs, never DLLs/settings.
[[nodiscard]] bool cleanup_owned_registrations(
    const std::filesystem::path& local_directory,
    RegistryScope scope,
    std::wstring* error = nullptr,
    std::wstring_view registry_subkey = kRegistrySubkey,
    std::wstring_view prefix = kManifestPrefix) noexcept;

} // namespace xrfg::implicit_layer
