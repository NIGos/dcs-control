#pragma once

#include "xrfg/adapter_vendor.hpp"
#include "xrfg/cockpit_mask.hpp"
#include "xrfg/d3d12_history.hpp"
#include "xrfg/dlss_motion_vectors.hpp"
#include "xrfg/fps_overlay_model.hpp"
#include "xrfg/pair_busy.hpp" // DCS Control (0145)
#include "xrfg/pose.hpp"

#include <d3d12.h>

#include <algorithm>
#include <array>
#include <atomic> // foveated layers, round 4 (D3D12FoveatedLink)
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string> // DCS Control (0053)
#include <vector>

namespace xrfg {

struct D3D12FieldOfView {
    float angle_left{};
    float angle_right{};
    float angle_up{};
    float angle_down{};
};

struct D3D12ImageRect {
    std::uint32_t offset_x{};
    std::uint32_t offset_y{};
    std::uint32_t width{};
    std::uint32_t height{};
};

struct D3D12ReprojectionView {
    Pose pose{};
    D3D12FieldOfView fov{};
    // A zero-sized rectangle preserves the legacy full-resource contract for
    // direct synthesizer callers. The OpenXR layer always supplies the exact
    // submitted XrSwapchainSubImage rectangle.
    D3D12ImageRect image_rect{};
    // OpenXR callers provide the physical texture-array slice explicitly.
    // The sentinel preserves the legacy direct-call contract where one view
    // per array slice is supplied in slice order.
    std::uint32_t array_slice{
        std::numeric_limits<std::uint32_t>::max()};
    // DCS VR Control (0008): which view of the session's view configuration
    // this is (0 left, 1 right), for the visibility mask
    // (set_visibility_mask); the sentinel draws the whole rectangle.
    std::uint32_t mask_view{
        std::numeric_limits<std::uint32_t>::max()};
    // One projection layer of four views, not composed to two (a headset
    // runtime's own quad views: two wide images, then their two focus images):
    // the eye the view belongs to, and whether it is a focus image, which has
    // no mask_view. The sentinel: not such a layer.
    std::uint32_t bare_eye{
        std::numeric_limits<std::uint32_t>::max()};
    bool bare_focus{};
    // How far `pose` was turned ahead of the head the frame was drawn with, in the view's own axes ("Fast head-turn
    // compensation", docs/EDGE_LEAD.md): pose.orientation = the runtime's * ahead. Geometry fixed to the head stands there.
    Quaternion ahead{0.0F, 0.0F, 0.0F, 1.0F};
};

// Marks `view` as view `index` of a layer of `count` views (OpenXR's order:
// left, right, left focus, right focus).
constexpr void mark_bare_view(
    D3D12ReprojectionView& view, std::size_t index, std::size_t count) noexcept {
    if (count == 4 && index < 4) {
        view.bare_eye = static_cast<std::uint32_t>(index & 1U);
        view.bare_focus = index >= 2;
    }
}

struct D3D12FrameSynthesisTicket {
    std::uint64_t previous_serial{};
    std::uint64_t current_serial{};
    // The value the whole pair completes at, which on the deferred path is
    // what the held-back current copy will signal - so it is not signalled
    // until flush_current_copy submits that copy, a display period later.
    std::uint64_t fence_value{};
    // The value at which the synthetic's pixels exist, signalled as soon as
    // the synthesis work is queued. Anything waiting for the synthetic and
    // only the synthetic must use this: waiting on fence_value instead
    // blocks until a copy that has not been submitted yet completes.
    std::uint64_t synthetic_fence_value{};
    std::uint32_t work_slot{};
    std::uint32_t synthetic_destination_index{
        std::numeric_limits<std::uint32_t>::max()};
    std::uint32_t current_destination_index{};
};

// Completed direct-queue GPU intervals for one NVIDIA Optical Flow pair.
// Values are expressed in microseconds and become available asynchronously
// after the pair's completion fence has passed.
struct D3D12NvidiaGpuTiming {
    std::uint64_t previous_serial{};
    std::uint64_t current_serial{};
    std::uint64_t pack_microseconds{};
    // DCS Control (0235): the queue's wait for the optical flow of every eye
    // (pack end to composition begin); it was two fields, one per eye.
    std::uint64_t optical_flow_microseconds{};
    std::uint64_t composition_microseconds{};
    std::uint64_t total_microseconds{};
    // The pair's whole GPU span, as QueryPerformanceCounter values. Zero
    // when the device offered no calibration.
    std::uint64_t gpu_begin_qpc{};
    std::uint64_t gpu_end_qpc{};
    std::uint32_t eye_count{};
    // DCS VR Control (0010): the smooth cursor's detection passes, when the
    // pair ran them; 0 otherwise.
    std::uint64_t cursor_microseconds{};
    // DCS Control (0275): FidelityFX: the flow is shader work on the queue, not
    // a wait for an engine, and a prime runs it (and the pack) again.
    bool flow_on_queue{};
};

// DCS VR Control (0010): smooth mouse cursor. One cursor image the detection
// matches and the synthesis uses as the sprite's shape: 32x32 texels, straight
// alpha, RGBA8 with red in the low byte. Positions everywhere are the box's
// top-left corner, so a hotspot plays no part.
inline constexpr std::uint32_t kD3D12CursorTemplateSize = 32;
inline constexpr std::uint32_t kD3D12MaxCursorTemplates = 16;

struct D3D12CursorTemplate {
    std::array<std::uint32_t,
        kD3D12CursorTemplateSize * kD3D12CursorTemplateSize> rgba{};
    // Where it came from (a resource id), for the log only.
    std::uint32_t source_id{};
};

struct D3D12SmoothCursorOptions {
    bool enabled{};
    // At most kD3D12MaxCursorTemplates; one with too little inner contrast to
    // be matched on its own (a plain dot) is kept for the shape but never
    // matched.
    std::vector<D3D12CursorTemplate> templates;
    // The detection runs only while the Windows cursor moved within this
    // long; otherwise nothing of the feature runs at all.
    std::uint32_t active_milliseconds{5000};
    // (0011) Where to write diagnostic captures of what the detection sees
    // (empty: none), at most capture_limit of them, capture_interval_ms
    // apart, while the mouse moves: cursor-capture-<pid>-<n>-previous.bmp,
    // -current.bmp (384x384 around each frame's detection), -overview.bmp
    // (the first view at an eighth of its size) and -info.txt.
    std::filesystem::path capture_directory;
    std::uint32_t capture_limit{8};
    std::uint32_t capture_interval_ms{5000};
    // DCS Control (0082), `[ofxr] cursor_follow_mouse`: of the search's
    // candidates, the one that moves with the mouse is taken, not the one
    // with the best score (smooth_cursor.hlsl, CursorPickCS): a look-alike
    // that stands still while the mouse moves is passed over, and the place
    // the last match is expected at counts for a candidate.
    bool follow_mouse{};
    // Foveated layers, round 8: this synthesizer's images show the cursor
    // small (a periphery layer's: about 12 pixels of a 1040-pixel image, a
    // cross with bars under a pixel wide). The detection then reads the
    // image enlarged with a bilinear filter to the focus layer's scale (the
    // focus layer's pixels per tangent over this image's, taken once from
    // the D3D12FoveatedLink: about five), as the composed mode's detection
    // reads the periphery after Quad Views has enlarged it, with the same
    // templates, scales and rules; nothing runs until that scale is known.
    // Set by the layer for a periphery layer's swapchains under
    // `foveated_layers`; never otherwise.
    bool small_sprite{};
    // Tests only: that scale given directly (0: from the link), for a
    // synthesizer that is not linked.
    float small_sprite_enlarge{};
};

// DCS Control (0053): `[diagnostics] hud_capture=N`, a developer's diagnostic
// for measuring HUD smear (hud_symbology on against off). Shared by every
// synthesizer of the process (both eyes, recreated swapchains): how many
// sets each eye has taken and when its last one was.
struct D3D12HudCaptureBudget {
    std::mutex mutex;
    std::array<std::uint32_t, 2> taken{};
    std::array<std::uint64_t, 2> last_milliseconds{};
    // DCS Control (0055): a symbology block (or a pair's own symbology) seen
    // by any synthesizer, and when a capture first found none (the centred
    // square waits for D3D12HudCaptureOptions::fallback_after_ms after it).
    bool block_seen{};
    std::uint64_t block_wait_since_milliseconds{};
};

// DCS Control (0053): with limit != 0, the first `limit` synthesized outputs
// per eye that have a HUD window, at most one per eye every interval_ms, are
// read back with the same region of their two real frames (as the synthesis
// gets them, before any HUD removal) and written to `directory` as 24-bit
// BMPs of the bytes as stored:
// hud-<pid>-<eye>-<displayTimeNs>-k<k>of<N>-sym<0|1>-<synth|prev|cur>.bmp
// (k the set's number for that eye, N = limit, sym = hud_symbology; a format
// that is not 8-bit RGBA / BGRA is written as .raw) and -info.txt; one
// cockpit_mask result=21 flight-log record per set. The region: 0049's
// windows of the eye (xrfg/hud_symbology.hpp), from the pair's symbology or
// the block's header read alone (block_name; empty: the environment's), else
// a centred 1024 square. The copies ride the pair's own list into one
// readback buffer, mapped once its fence passed; the files are written on a
// thread of their own. limit 0: nothing at all.
// DCS Control (0055): a pair whose current frame has no mask frame or
// display time 0 (loading) is not captured, nor one with no window while no
// block was ever seen; the square only after fallback_after_ms without one.
struct D3D12HudCaptureOptions {
    std::filesystem::path directory;
    std::uint32_t limit{};
    std::uint32_t interval_ms{500};
    std::wstring block_name;
    std::shared_ptr<D3D12HudCaptureBudget> budget;
    std::uint32_t fallback_after_ms{10000}; // DCS Control (0055): kHudCaptureFallbackAfterMs
};

// Running totals since set_smooth_cursor. The GPU counts are as of the latest
// completed work slot, so they trail the submissions by a frame or two.
struct D3D12SmoothCursorStats {
    std::uint64_t pairs{};          // pairs the gate judged
    std::uint64_t drawn{};          // ... and accepted: the cursor was redrawn
    std::uint64_t not_found{};      // a frame or view without a match
    std::uint64_t low_score{};      // a match below the acceptance score
    std::uint64_t ambiguous{};      // a look-alike too close in score
    std::uint64_t stereo{};         // the two views disagree
    std::uint64_t jump{};           // an impossible move
    std::uint64_t busy{};           // too much moved to search the frame
    std::uint64_t acquired{};       // frame-views searched where motion was
    std::uint64_t tracked{};        // frame-views searched around the last find
    std::uint64_t idle_pairs{};     // pairs with the mouse idle (nothing ran)
    std::uint64_t timed_pairs{};    // pairs whose detection was GPU-timed
    std::uint64_t detection_microseconds{}; // their summed GPU time
    // (0011) The too-weak matches: their summed scores (x1000) and scale
    // steps, and the latest one (template | step << 8 | score x255 << 16 |
    // look-alike x255 << 24).
    std::uint64_t weak_score_milli{};
    std::uint64_t weak_scale_steps{};
    std::uint32_t last_weak{};
    std::uint32_t templates{};      // templates uploaded
    std::uint32_t matchable_templates{};
    // DCS Control (0082): frame-views where another candidate than the best
    // score was taken (follow_mouse).
    std::uint32_t picked{};
    // Foveated layers, round 8, on a focus layer's swapchain that follows the
    // periphery layer's decision, per view of a pair it drew: its own
    // detection agreed and its own record was used; the periphery's record
    // was used with the cursor's box inside this image in both frames; cut by
    // the image's border in a frame; with no pixel of it in the image (the
    // cursor is drawn by the periphery layer alone). The two middle ones
    // count modulo 65536.
    std::uint32_t follow_own{};
    std::uint32_t follow_inside{};
    std::uint32_t follow_cut{};
    std::uint32_t follow_outside{};
};

enum class D3D12OpticalFlowBackend {
    fidelity_fx,
    nvidia,
};

enum class D3D12NvidiaPerformancePreset {
    slow,
    medium,
    fast,
};

// Ratio the optical-flow input is packed at. Shared by both backends: the
// FidelityFX path ran at full resolution and honoured no scale at all, while
// NVIDIA has defaulted to half per axis all along. One control now covers both.
enum class D3D12OpticalFlowInputScale {
    full,
    three_quarter,
    half,
};

// The name the NVIDIA options and the tray settings already use.
using D3D12NvidiaInputScale = D3D12OpticalFlowInputScale;

struct D3D12NvidiaOpticalFlowOptions {
    D3D12NvidiaPerformancePreset preset{
        D3D12NvidiaPerformancePreset::medium};
    // Applies to whichever backend is running: the FidelityFX pack and flow
    // honour it too, so there is one input-resolution control rather than
    // one per backend.
    D3D12OpticalFlowInputScale input_scale{
        D3D12OpticalFlowInputScale::half};
    bool bidirectional{};
    // DCS Control (0030): [ofxr] nvidia_occlusion_aware. 0: the composition
    // as before. 1: at a moving edge each flow vector is followed to the
    // pixel it belongs to (two fixed-point steps where the field changes).
    // DCS Control (0057): levels 2 and 3 (the occlusion choice) are gone;
    // any value but 0 is level 1.
    // DCS Control (0031): with a mask bound, it leaves the masked pixels to
    // the cockpit rule (see set_cockpit_mask).
    std::uint32_t occlusion_aware{0};
    // DCS Control (0031): [ofxr] cockpit_mask. The compositions that read a
    // cockpit mask are made (with the others, at initialization) only with
    // this; without it set_cockpit_mask is ignored and the composition is as
    // before.
    bool cockpit_mask{};
    // DCS Control (0057): 0033's fast_composition is gone.
    // DCS Control (0034): [ofxr] cockpit_parallax_limit. With a cockpit mask
    // bound, an eye whose cockpit parallax between the pair's two real frames
    // (xrfg::cockpit_parallax_pixels) is over this many output pixels has the
    // mask's same-pixel rule off: its masked pixels take the flow. 0: the
    // rule as 0031 had it, whatever the head did.
    float cockpit_parallax_limit_pixels{kCockpitParallaxLimitPixels};
    // DCS Control (0035): [ofxr] cockpit_depth (with cockpit_mask). The
    // compositions that read the cockpit depth (and its resample) are made
    // only with this; a pair whose two masks carry the depth of an eye
    // composes that eye's masked pixels by their 6DoF reprojection between
    // the two real frames' cockpit cameras, 0034's rules where it cannot.
    // Without it, or without depth, the composition is exactly as before.
    bool cockpit_depth{};
    // DCS Control (0036): [ofxr] dcs_motion (with cockpit_mask, NVIDIA
    // backend). The compositions that read DCS's motion vectors (and their
    // resample) are made only with this; a pair whose current frame carries
    // proven MVs pointing at the pair's previous capture composes the world's
    // G-buffer surfaces along them where both frames agree at the MV's ends,
    // the optical flow elsewhere. Without it, or without MVs, the composition
    // is exactly as before.
    bool dcs_motion{};
    // DCS Control (0049): [ofxr] hud_symbology (with cockpit_mask). A pair
    // whose two frames both carry HUD / helmet symbology for every view
    // (D3D12CockpitMaskFrame::hud) has it taken out of both before the flow
    // and the composition (clean copies; the current output's copy still
    // reads the real frame) and the nearest frame's put back into each
    // synthetic (xrfg/hud_symbology.hpp). Any other pair, and every pair
    // without it, is composed exactly as before.
    // DCS Control (0055): the symbology is taken out of the history in place,
    // inside the windows, and put back once the pair's compositions are done
    // (a window-sized backup; the same outputs, bit for bit).
    bool hud_symbology{};
    // DCS Control (0055): 0049's full-size clean copies instead of the
    // removal in place (no ini key: the tests' bit-identity comparison).
    bool hud_full_clean_copies{};
    // Foveated layers: [ofxr] foveated_layers. The application (Quad Views)
    // submits two projection layers per frame, a periphery layer and a focus
    // layer blended by its alpha, each on swapchains of its own. With it: a
    // synthetic's alpha is the current frame's at the very pixel instead of
    // an interpolated one (the focus edge's fade is fixed in the focus
    // image's pixels and the synthetic is in the current frame's camera);
    // 0034's focus-edge confidence band is not applied (no inset edge inside
    // either image); and a swapchain named the focus layer's
    // (set_foveated_focus) gets no smooth cursor and no HUD symbology
    // (round 4: unless the layer gave a link and said the frame has two
    // layers, set_foveated_link: then both run on both layers).
    // Without it everything is exactly as before.
    bool foveated_layers{};
    // DCS Control (0276): [ofxr] flow_fence_per_eye. With both eyes in one image
    // each eye's optical flow signals a fence of its own and waits for the pack
    // alone; the composition waits for both. The same pixels, fewer turns taken
    // with the 3D engine. NVIDIA; nothing with one eye to an image.
    bool flow_fence_per_eye{};
    // Foveated layers: [ofxr] foveated_uncovered_alpha, a ramp width in
    // pixels of the focus image (0 = off, at most 64). After a gaze move the
    // previous focus image does not hold everything the current one shows,
    // and a synthetic there is the current frame alone: not interpolated,
    // beside a periphery layer that is. With it, on a swapchain named the
    // focus layer's (set_foveated_focus) and only with foveated_layers, a
    // synthetic's alpha goes to 0 where the previous focus image has nothing
    // to give (the pixel's direction, or the place its flow vector reads the
    // previous frame at, is outside it), rising to the current frame's alpha
    // over this many pixels inside the previous image's edge, so the runtime
    // shows the periphery layer's interpolated pixels there. Colour is never
    // changed, and alpha only where that ramp is below 1.
    // Round 5: where the pair's cockpit mask says cockpit, the alpha is left
    // as the current frame's (the cockpit is still: the current frame alone
    // is right there, at the focus layer's resolution). Not in the smooth
    // cursor's redraw rectangle, whose shader is built without the mask.
    std::uint32_t foveated_uncovered_alpha{};
    // Round 6: [ofxr] foveated_uncovered_exact (with foveated_uncovered_alpha).
    // The alpha follows the exact geometry alone (the previous image's
    // rectangle carried through both head poses, per pixel); the cover of the
    // place the flow vector reads the previous frame at is left out (it
    // follows noisy vectors near the previous image's edge).
    bool foveated_uncovered_exact{};
    // Round 6: [ofxr] foveated_uncovered_fill. On a focus swapchain, where
    // the previous focus image does not hold what the current one shows (and
    // within six flow cells of its edge), a synthetic is the current frame
    // moved along a flow vector taken from inside the previous image: sharp,
    // interpolated in time, with the current frame's alpha. NVIDIA flow
    // only. Where the vector cannot be trusted the pixel is the current
    // frame unmoved, with foveated_uncovered_alpha's ramp if that is set too.
    // Round 7: a number. 1: the vector is the focus pair's own flow from
    // inside the previous image (round 6). 2: the PERIPHERY layer's flow of
    // the same pair at the pixel itself, through the session's link (the
    // periphery layer sees the uncovered directions in both frames, so
    // objects that move on their own and the cockpit's border are in its
    // flow), where the periphery swapchain of the frame was submitted first
    // and its vector's cost is trusted; 1's vector otherwise. Not with
    // nvidia_bidirectional (the flow rides in the forward flow's slot).
    std::uint32_t foveated_uncovered_fill{};
    // DCS Control (0104): frame-generation quality options, one [ofxr] key
    // each (kFgQuality* below, implicit_layer::kFgQualityKeys), NVIDIA path
    // only. 0: every composition exactly as before.
    std::uint32_t fg_quality{};
    // DCS Control (0128): [ofxr] dcs_motion_focus (with dcs_motion; contract
    // revision 4). A pair whose current frame carries a focus view's own MVs
    // (D3D12CockpitMaskFrame::motion_focus_views) resamples DCS's MVs on a
    // 4 px grid: inside the focus inset (by tangent; the whole image of a
    // focus layer's swapchain) from the focus view's MVs with an edge-aware
    // filter guided by their class and per-pixel depth, a one-cell feather at
    // the inset's edge, and outside it the periphery's cells exactly as
    // without the key (duplicated on the finer grid). Every other pair, and
    // every pair without the key, is composed exactly as before.
    bool dcs_motion_focus{};
};

// DCS Control (0104): the bits of D3D12NvidiaOpticalFlowOptions::fg_quality.
// Sky occlusion side (dcs_motion_sky_occlusion): on DCS's MV path a sky pixel
// whose two samples differ beyond a relative threshold, where a G-buffer
// surface is found around it and the two frames do not agree at the pixel
// itself, is one frame's sample alone (the object's composition, or the frame
// whose end is sky), never their cross-fade.
inline constexpr std::uint32_t kFgQualitySkyOcclusion = 1U;
// Edge vector choice (nvidia_edge_choice): at a motion edge (not where the two
// frames agree at the pixel itself) the flow vector whose two ends agree best
// of the four around the pixel and their bilinear.
inline constexpr std::uint32_t kFgQualityEdgeChoice = 2U;
// Mask band (dcs_motion_mask_band): DCS's MVs also inside the cockpit mask's
// conservative edge where DCS's class says world at the pixel and at both of
// the vector's ends, with the strict colour check on encoded values.
inline constexpr std::uint32_t kFgQualityMaskBand = 4U;
// HUD guard (dcs_motion_hud_guard): the MV path's colour checks (the samples'
// agreement, 0057's still-content guard) on encoded values on an sRGB view, as
// on a UNORM one (the same values there).
inline constexpr std::uint32_t kFgQualityHudGuard = 8U;
// DCS Control (0130): aircraft cover (dcs_motion_cover): on DCS's MV path a
// distant aircraft's vector and class are spread over its edge (a sky cell
// next to a model texel takes the model's), and a sky gather with an aircraft
// within reach is accepted only after the aircraft's own vector was tried
// (else, where the two samples differ, one frame alone).
inline constexpr std::uint32_t kFgQualityCover = 16U;
inline constexpr std::uint32_t kFgQualityAll = 31U;
// DCS Control (0141): sharp composition ([ofxr] sharp_composition): with
// foveated_layers the compositions read the two frames with a 5-tap
// Catmull-Rom clamped to the four texels bilinear would use, instead of
// bilinear (generated frames keep more of the real frames' fine detail).
// The flow packs stay bilinear. Not one of kFgQualityAll (no quality shader
// bit): its code is in the compositions' twins only, the light _cover twin
// where there is one (else _extras), so the plain compositions are unchanged.
// Without foveated layers it does nothing: a composed swapchain stays
// bilinear (at 5424 px the taps cost about 0.4 ms a pair).
inline constexpr std::uint32_t kFgQualitySharpComposition = 32U;
// DCS Control (0260): `[ofxr] flow_input_fill`: where the current camera sees
// beyond the previous frame, NVIDIA's flow gets the current frame's own pixel
// for the previous one instead of black (no rim to match in a head turn). A
// bit of the pack alone, not one of kFgQualityAll: no composition changes.
inline constexpr std::uint32_t kFgQualityFlowInputFill = 64U;
// DCS Control (0261): `[ofxr] flow_input_srgb`: the FidelityFX flow (AMD,
// Intel) gets the encoded values of an sRGB swapchain instead of linear light
// (dark scenes keep their contrast in its 8-bit luma). The pack alone, as
// above; nothing on a UNORM view, nothing on the NVIDIA backend.
inline constexpr std::uint32_t kFgQualityFlowInputSrgb = 128U;
// DCS Control (0282): `[ofxr] cockpit_head_mesh`, with cockpit_depth, either
// backend: cockpit geometry that moves with the head (the AH-64D's monocle
// rim) is taken from the current frame alone at the helmet symbology's place,
// by a pass over the composed image; torn and doubled in a head turn without.
// Not one of kFgQualityAll: no composition shader changes. On by default in
// the ini (implicit_layer::kFgQualityKeys), off here.
inline constexpr std::uint32_t kFgQualityHeadMesh = 256U;
// HUD fix: `[ofxr] hud_fix` (the still mask of djules75's OFXR-Bridge, as its
// nightly v1365 has it, ported): the strokes and borders that stay where they
// are while the world behind them moves (a HUD, DCS's frame rate counter) are
// found once per pair from both frames' edges, kept in place in the generated
// frames, and no sample is taken across them. NVIDIA flow only, with or
// without foveated layers and hud_symbology. Not one of kFgQualityAll: its
// code is in the compositions' _hud twins alone, and with the key off neither
// they nor the mask are made.
inline constexpr std::uint32_t kFgQualityHudFix = 512U;


// Foveated layers: the Waits a command queue already has queued, by fence.
// Four swapchains of one frame are four submissions on one synthesis queue,
// and each queued the same waits again: the frame's cockpit mask copy (one
// fence value for all four), the previous frame's mask (waited for a frame
// ago, as the current one) and the previous capture (waited for a pair ago,
// as the current one). A queue runs in order, so a Wait for a fence at a
// value is implied by an earlier Wait on the same queue for the same fence
// at that value or a later one: those calls are left out. The entries hold
// their queue and fence, so neither address can come back as another object
// while it is listed. Given to a synthesizer by set_queue_wait_ledger (one
// for the session's synthesizers); without one every Wait is queued as
// before. Thread-safe.
class D3D12QueueWaitLedger final {
public:
    // Whether `queue` has a Wait for `fence` at `value` or later noted here.
    [[nodiscard]] bool covered(
        ID3D12CommandQueue* queue, ID3D12Fence* fence, std::uint64_t value) noexcept {
        if (queue == nullptr || fence == nullptr) {
            return false;
        }
        try {
            std::scoped_lock lock(mutex_);
            for (Entry& entry : entries_) {
                if (entry.queue.Get() == queue && entry.fence.Get() == fence) {
                    if (entry.value >= value) {
                        entry.used = ++clock_;
                        ++skipped_;
                        return true;
                    }
                    return false;
                }
            }
        } catch (...) {
        }
        return false;
    }
    // A Wait for `fence` at `value` was queued on `queue` (it succeeded).
    void note(ID3D12CommandQueue* queue, ID3D12Fence* fence, std::uint64_t value) noexcept {
        if (queue == nullptr || fence == nullptr) {
            return;
        }
        try {
            std::scoped_lock lock(mutex_);
            Entry* oldest = &entries_[0];
            for (Entry& entry : entries_) {
                if (entry.queue.Get() == queue && entry.fence.Get() == fence) {
                    entry.value = std::max(entry.value, value);
                    entry.used = ++clock_;
                    return;
                }
                if (entry.used < oldest->used) {
                    oldest = &entry;
                }
            }
            oldest->queue = queue;
            oldest->fence = fence;
            oldest->value = value;
            oldest->used = ++clock_;
        } catch (...) {
        }
    }
    // How many Waits covered() answered for (they were not queued).
    [[nodiscard]] std::uint64_t skipped() noexcept {
        try {
            std::scoped_lock lock(mutex_);
            return skipped_;
        } catch (...) {
            return 0;
        }
    }

private:
    struct Entry {
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
        Microsoft::WRL::ComPtr<ID3D12Fence> fence;
        std::uint64_t value{};
        std::uint64_t used{};
    };
    std::mutex mutex_;
    std::array<Entry, 16> entries_{};
    std::uint64_t clock_{};
    std::uint64_t skipped_{};
};

// DCS Control (0151): queue->Wait(fence, value), left out when it would be a
// no-op: the fence has already completed `value` (GetCompletedValue, a read of
// the fence's CPU-visible value), so the queue would pass it at once. Fence
// values only grow here (every fence a synthesizer waits for is signalled
// with increasing values), so a value completed now is completed when the
// queue gets there. A removed device (UINT64_MAX) or no fence: the Wait as
// before, with its result. Otherwise the ledger's rule (foveated layers,
// D3D12QueueWaitLedger) where there is one, then the Wait. `skipped`, when
// given: set to whether nothing was queued.
[[nodiscard]] inline HRESULT d3d12_queue_wait_once(ID3D12CommandQueue* queue, ID3D12Fence* fence,
    std::uint64_t value, D3D12QueueWaitLedger* ledger, bool* skipped = nullptr) noexcept {
    if (skipped != nullptr) {
        *skipped = false;
    }
    if (fence != nullptr) {
        const std::uint64_t completed = fence->GetCompletedValue();
        if (completed != UINT64_MAX && completed >= value) {
            if (skipped != nullptr) {
                *skipped = true;
            }
            return S_OK;
        }
    }
    if (ledger == nullptr) {
        return queue->Wait(fence, value);
    }
    if (ledger->covered(queue, fence, value)) {
        if (skipped != nullptr) {
            *skipped = true;
        }
        return S_OK;
    }
    const HRESULT result = queue->Wait(fence, value);
    if (SUCCEEDED(result)) {
        ledger->note(queue, fence, value);
    }
    return result;
}

// Foveated layers, round 4: the smooth cursor's positions between the two
// layers. Both layers of an eye have the same pose, so each image is an affine
// function of the tangent plane (z = -1): a position of one image (in pixels
// from the texture's corner, a pixel covering [i, i + 1): the cursor box's
// top-left corner is such a position) has a tangent, and that tangent has a
// position in the other image. `rect` is the view's image rectangle (x, y,
// width, height), `tangents` its field of view (left, right, up, down), as
// the camera mapping carries them. smooth_cursor.hlsl (cursor_tangent,
// cursor_position) mirrors these.
[[nodiscard]] inline std::array<float, 2> foveated_cursor_tangent(
    const std::array<float, 2>& position,
    const std::array<float, 4>& rect,
    const std::array<float, 4>& tangents) noexcept {
    const float u = (position[0] - rect[0]) / rect[2];
    const float v = (position[1] - rect[1]) / rect[3];
    return {tangents[0] + (tangents[1] - tangents[0]) * u,
        tangents[2] + (tangents[3] - tangents[2]) * v};
}
[[nodiscard]] inline std::array<float, 2> foveated_cursor_position(
    const std::array<float, 2>& tangent,
    const std::array<float, 4>& rect,
    const std::array<float, 4>& tangents) noexcept {
    const float u = (tangent[0] - tangents[0]) / (tangents[1] - tangents[0]);
    const float v = (tangent[1] - tangents[2]) / (tangents[3] - tangents[2]);
    return {rect[0] + u * rect[2], rect[1] + v * rect[3]};
}

// Foveated layers, round 4: what the synthesizers of a session's two layers
// tell each other (one object per session, given to each synthesizer before
// every submission by set_foveated_link). Thread-safe.
//
// Smooth cursor. The detection runs on the focus layer's images alone (their
// pixel scale is the one the templates' scales were made for). After a pair
// whose detection ran, the focus synthesizer publishes, per eye, where its
// gate's record is (its cursor state buffer and the view's index in it), the
// fence value at which that record is written, and which two frames the pair
// was made of (the tokens the layer gave: one per application frame). The
// periphery synthesizer of the same eye, submitted after it in the frame,
// takes the record of the same two frames - or does nothing about the
// cursor - converts it by angle into its own pixels on the GPU
// (smooth_cursor.hlsl, CursorImportCS) and redraws from that: one detection,
// one decision, one angular position for both layers. It publishes in turn
// the fence value at which its read is done, which the focus synthesizer's
// next detection waits for on the GPU before it writes the buffer again.
//
// HUD symbology. A layer whose images take no sRGB view cannot have its
// symbology taken out; it says so here and the other layer then leaves its
// own in as well, so the two layers never show a cleaned HUD beside a
// smeared one.
class D3D12FoveatedLink final {
public:
    struct CursorRecord {
        Microsoft::WRL::ComPtr<ID3D12Resource> state;
        std::uint32_t view{};
        Microsoft::WRL::ComPtr<ID3D12Fence> fence;
        std::uint64_t fence_value{};
        std::uint64_t previous_token{};
        std::uint64_t current_token{};
    };
    struct CursorReader {
        Microsoft::WRL::ComPtr<ID3D12Fence> fence;
        std::uint64_t fence_value{};
    };

    // The focus layer's record for `eye` (0, 1); a record without a state
    // buffer or with a zero token is the same as clear_cursor.
    void publish_cursor(std::uint32_t eye, const CursorRecord& record) noexcept {
        if (eye >= kEyes) {
            return;
        }
        try {
            std::scoped_lock lock(mutex_);
            if (record.state == nullptr || record.fence == nullptr || record.previous_token == 0 ||
                record.current_token == 0) {
                cursor_[eye] = {};
            } else {
                cursor_[eye] = record;
            }
        } catch (...) {
        }
    }
    void clear_cursor(std::uint32_t eye) noexcept {
        if (eye >= kEyes) {
            return;
        }
        try {
            std::scoped_lock lock(mutex_);
            cursor_[eye] = {};
        } catch (...) {
        }
    }
    // The record of `eye` for the pair made of exactly these two frames;
    // false (and *record untouched) for any other pair, or none.
    [[nodiscard]] bool cursor(std::uint32_t eye, std::uint64_t previous_token,
        std::uint64_t current_token, CursorRecord* record) noexcept {
        if (eye >= kEyes || record == nullptr || previous_token == 0 || current_token == 0) {
            return false;
        }
        try {
            std::scoped_lock lock(mutex_);
            const CursorRecord& held = cursor_[eye];
            if (held.state == nullptr || held.previous_token != previous_token ||
                held.current_token != current_token) {
                return false;
            }
            *record = held;
            return true;
        } catch (...) {
            return false;
        }
    }
    // The periphery layer read `eye`'s record; the read is done at `value`.
    void note_cursor_reader(std::uint32_t eye, ID3D12Fence* fence, std::uint64_t value) noexcept {
        if (eye >= kEyes || fence == nullptr) {
            return;
        }
        try {
            std::scoped_lock lock(mutex_);
            reader_[eye].fence = fence;
            reader_[eye].fence_value = value;
        } catch (...) {
        }
    }
    // The last read of `eye`'s record; false: none was noted.
    [[nodiscard]] bool cursor_reader(std::uint32_t eye, CursorReader* reader) noexcept {
        if (eye >= kEyes || reader == nullptr) {
            return false;
        }
        try {
            std::scoped_lock lock(mutex_);
            if (reader_[eye].fence == nullptr) {
                return false;
            }
            *reader = reader_[eye];
            return true;
        } catch (...) {
            return false;
        }
    }
    // Round 7 (foveated_uncovered_fill = 2): the periphery layer's optical
    // flow of a pair, for the focus layer's fill. Per eye: the flow and cost
    // textures of the pair (resting in COMMON once `fence` reached
    // `fence_value`), the pair's two frames, and what maps a direction to a
    // flow texel: the periphery view's tangents (left, right, up, down) and
    // rectangle (x, y, width, height) in the synthetic's camera, the flow
    // input's size as a part of the image's, and the flow's block size.
    struct FlowRecord {
        Microsoft::WRL::ComPtr<ID3D12Resource> flow;
        Microsoft::WRL::ComPtr<ID3D12Resource> cost;
        Microsoft::WRL::ComPtr<ID3D12Fence> fence;
        std::uint64_t fence_value{};
        std::uint64_t previous_token{};
        std::uint64_t current_token{};
        std::array<float, 4> tangents{};
        std::array<float, 4> rect{};
        float input_ratio{};
        std::uint32_t block_size{};
    };
    void publish_flow(std::uint32_t eye, const FlowRecord& record) noexcept {
        if (eye >= kEyes) {
            return;
        }
        try {
            std::scoped_lock lock(mutex_);
            if (record.flow == nullptr || record.cost == nullptr || record.fence == nullptr ||
                record.previous_token == 0 || record.current_token == 0) {
                flow_[eye] = {};
            } else {
                flow_[eye] = record;
            }
        } catch (...) {
        }
    }
    void clear_flow(std::uint32_t eye) noexcept {
        if (eye >= kEyes) {
            return;
        }
        try {
            std::scoped_lock lock(mutex_);
            flow_[eye] = {};
        } catch (...) {
        }
    }
    // The flow of `eye` for the pair made of exactly these two frames.
    [[nodiscard]] bool flow(std::uint32_t eye, std::uint64_t previous_token,
        std::uint64_t current_token, FlowRecord* record) noexcept {
        if (eye >= kEyes || record == nullptr || previous_token == 0 || current_token == 0) {
            return false;
        }
        try {
            std::scoped_lock lock(mutex_);
            const FlowRecord& held = flow_[eye];
            if (held.flow == nullptr || held.previous_token != previous_token ||
                held.current_token != current_token) {
                return false;
            }
            *record = held;
            return true;
        } catch (...) {
            return false;
        }
    }
    // The focus layer read `eye`'s flow; the read is done at `value`. The
    // periphery layer's next pair waits for it before it writes a flow.
    void note_flow_reader(std::uint32_t eye, ID3D12Fence* fence, std::uint64_t value) noexcept {
        if (eye >= kEyes || fence == nullptr) {
            return;
        }
        try {
            std::scoped_lock lock(mutex_);
            flow_reader_[eye].fence = fence;
            flow_reader_[eye].fence_value = value;
        } catch (...) {
        }
    }
    [[nodiscard]] bool flow_reader(std::uint32_t eye, CursorReader* reader) noexcept {
        if (eye >= kEyes || reader == nullptr) {
            return false;
        }
        try {
            std::scoped_lock lock(mutex_);
            if (flow_reader_[eye].fence == nullptr) {
                return false;
            }
            *reader = flow_reader_[eye];
            return true;
        } catch (...) {
            return false;
        }
    }
    // Round 7: the periphery layer's swapchain of frame `token` was
    // submitted without a cursor record to follow (it went first, or the
    // focus layer ran no detection): the focus layer's swapchain of the same
    // frame then runs no detection either, so the two layers never disagree
    // about a pair whichever was submitted first.
    // Round 8: the focus layer's pixels per tangent (horizontal), per eye, as
    // its synthesizer last saw them; 0 until it has. The periphery layer's
    // detection enlarges its image to it (D3D12SmoothCursorOptions::
    // small_sprite).
    void note_focus_density(std::uint32_t eye, float pixels_per_tangent) noexcept {
        if (eye < kEyes) {
            focus_density_[eye].store(pixels_per_tangent, std::memory_order_relaxed);
        }
    }
    [[nodiscard]] float focus_density(std::uint32_t eye) const noexcept {
        return eye < kEyes ? focus_density_[eye].load(std::memory_order_relaxed) : 0.0F;
    }
    void decline_cursor(std::uint32_t eye, std::uint64_t token) noexcept {
        if (eye < kEyes) {
            cursor_declined_[eye].store(token, std::memory_order_relaxed);
        }
    }
    [[nodiscard]] bool cursor_declined(std::uint32_t eye, std::uint64_t token) const noexcept {
        return eye < kEyes && token != 0 &&
            cursor_declined_[eye].load(std::memory_order_relaxed) == token;
    }
    // HUD symbology: the focus layer (`focus`) or the periphery layer cannot
    // take its symbology out (sticky for the session).
    void refuse_hud(bool focus) noexcept {
        hud_refused_[focus ? 1U : 0U].store(true, std::memory_order_relaxed);
    }
    [[nodiscard]] bool hud_refused(bool focus) const noexcept {
        return hud_refused_[focus ? 1U : 0U].load(std::memory_order_relaxed);
    }

private:
    static constexpr std::uint32_t kEyes = 2;
    std::mutex mutex_;
    std::array<CursorRecord, kEyes> cursor_{};
    std::array<CursorReader, kEyes> reader_{};
    std::array<FlowRecord, kEyes> flow_{};
    std::array<CursorReader, kEyes> flow_reader_{};
    std::array<std::atomic<std::uint64_t>, kEyes> cursor_declined_{};
    std::array<std::atomic<float>, kEyes> focus_density_{};
    std::array<std::atomic<bool>, 2> hud_refused_{};
};

// A second synthetic produced from the same pair, for a session that hands
// the runtime three frames per application frame. The optical flow is the
// pair's and is computed once; this costs one more composition pass, into
// its own destination image and at its own instant between the two captures.
struct D3D12ExtraSynthetic {
    std::uint32_t destination_index{};
    // As submit_pair's interpolation_fraction: 0 at the previous capture, 1
    // at the current one.
    float interpolation_fraction{0.5F};
};

// DCS Control (0230): the head's predicted orientation at each synthetic's display time, for the helmet symbology
// (HudRotation::helmet_rotate, xrfg/helmet_head_lock.hpp; GitHub #64). Per synthetic output of the pair (0 its first
// synthetic, 1 its second at 3X; free cadence's current output drawn as a synthetic has none): whether it holds, and
// per eye (0 left, 1 right: the views' mask_view, else their index) the eye's orientation the runtime predicts for
// that output's display time, in the space of the views' poses. Without one the helmet symbology is re-added where
// it was, as before. `requested`: the layer runs the head lock (`[ofxr] hud_helmet_head_lock`), so the re-adds
// without a pose are counted (cockpit_mask result=26); false (the key off) counts nothing, as before 0230.
struct D3D12HudDisplayPoses {
    bool requested{};
    std::array<bool, 2> valid{};
    std::array<std::array<Quaternion, 2>, 2> eyes{};
    bool relative{};
    std::array<Quaternion, 2> real{};
    std::uint64_t trace_time{}; // 0242: pair id while pose_drift is on
    std::uint64_t trial_time{};
    unsigned mode{}, reserve_views{};
};

// DCS Control (0210): free cadence's slots (`[ofxr] free_cadence_slots`). Given, the pair's fractions are taken as
// they are (0..1, clamped; no fallback to half for a fraction near 0 or 1), and with current_fraction the current
// output is drawn as a synthetic of the pair at that fraction instead of being copied: the slot at the real frame's
// display time shows a synthetic. The history keeps the real frame for the next pair either way. One composition
// more (with DCS's motion vectors and a third output, one resample more), in the same submission.
struct D3D12PairSlots {
    std::optional<float> current_fraction;
};

// DCS Control (0266): whether the synthetic outputs are moved from COMMON,
// where the private images rest under a synthesis queue, to RENDER_TARGET
// around the draws into them. D3D12 asks for it; NVIDIA's driver does without
// and the pair costs it dearly (see the note in d3d12_frame_synthesizer.cpp),
// so nothing changes there, nor with an adapter that cannot be told (0).
[[nodiscard]] constexpr bool synthetic_draws_need_barriers(
    D3D12_RESOURCE_STATES release_state, std::uint32_t vendor_id) noexcept {
    return release_state == D3D12_RESOURCE_STATE_COMMON && vendor_id != 0U && vendor_id != kNvidiaVendorId;
}

// DCS Control (0267): how often a prime runs the FidelityFX flow. The engine
// gives no flow for its first six frames, and its scene-change history holds
// a few frames: six runs of the same frame pass both. Needed for a new
// context and after a break (captures it never saw, a cleared continuity, a
// pause), not while captures follow each other, as at 1X, where every frame
// is a prime: there one run leaves the frame as the next pair's previous one.
struct FidelityFxSeed {
    static constexpr std::uint32_t kRuns = 6;
    static constexpr std::int64_t kPauseNs = 250'000'000;
    std::uint64_t serial{}; // the last capture whose flow ran, 0 none
    std::int64_t at_ns{};
    [[nodiscard]] constexpr std::uint32_t runs(std::uint64_t capture, std::int64_t now_ns) const noexcept {
        // The next capture, or the same one again.
        return serial != 0U && (capture == serial || capture == serial + 1U) && now_ns - at_ns <= kPauseNs
            ? 1U : kRuns;
    }
    constexpr void ran(std::uint64_t capture, std::int64_t now_ns) noexcept {
        serial = capture;
        at_ns = now_ns;
    }
    constexpr void broken() noexcept { serial = 0; }
};

// DCS Control (0057): 0038's D3D12OpticalFlowChain (`[ofxr]
// parallel_eye_synthesis=2`, the eyes' optical-flow jobs in one order) is
// gone with that level.

// Owns a rolling exclusive history lease. Each resource supports at most two
// bounded projection views. They ordinarily map one-to-one to at most two
// array slices, while a single slice may also contain two non-overlapping
// viewports for double-wide stereo. Each logical view is extracted into
// independent mono A/B/S resources. FidelityFX uses one persistent optical-flow
// context and temporal history per view; NVIDIA uses the same explicit A/B/S
// boundary with one OFA context per eye and a strict cross-context fence chain.
// submit_pair subtracts the
// image-space component generated by the OpenXR orientation/FOV mapping and
// renders residual scene motion in B's camera plane. The target camera must
// equal B, so current remains a bit-exact B copy and both outputs use B pose/FOV
// metadata. Translation remains depth-unaware. A repeated capture ticket is a
// legal unchanged-resource input: each view reuses only its own retained mono
// image while camera metadata advances. Submission calls never wait on the CPU.
class D3D12FrameSynthesizer final {
public:
    D3D12FrameSynthesizer() noexcept;
    ~D3D12FrameSynthesizer();

    D3D12FrameSynthesizer(const D3D12FrameSynthesizer&) = delete;
    D3D12FrameSynthesizer& operator=(const D3D12FrameSynthesizer&) = delete;

    [[nodiscard]] HRESULT initialize(
        ID3D12Device* device,
        ID3D12CommandQueue* queue,
        std::shared_ptr<D3D12SwapchainHistory> history,
        std::span<ID3D12Resource* const> current_destination_images,
        std::span<ID3D12Resource* const> synthetic_destination_images,
        DXGI_FORMAT view_format,
        // Native D3D12 OpenXR destinations use RENDER_TARGET. Shared D3D11
        // interop mirrors use COMMON at both API ownership boundaries.
        D3D12_RESOURCE_STATES release_state,
        D3D12OpticalFlowBackend backend =
            D3D12OpticalFlowBackend::fidelity_fx,
        D3D12NvidiaOpticalFlowOptions nvidia_options = {},
        bool enable_nvidia_gpu_timing = false) noexcept;

    [[nodiscard]] HRESULT submit_prime(
        const D3D12HistoryCaptureTicket& current,
        std::span<const D3D12ReprojectionView> current_source_views,
        std::uint32_t current_destination_index,
        D3D12FrameSynthesisTicket* ticket,
        std::shared_ptr<const DlssMotionVectorSet> motion_vectors = {}) noexcept;

    [[nodiscard]] HRESULT submit_pair(
        const D3D12HistoryCaptureTicket& current,
        std::span<const D3D12ReprojectionView> current_source_views,
        std::span<const D3D12ReprojectionView> synthetic_target_views,
        std::uint32_t synthetic_destination_index,
        std::uint32_t current_destination_index,
        D3D12FrameSynthesisTicket* ticket,
        std::optional<OverlayPlacement> debug_marker = std::nullopt,
        std::shared_ptr<const DlssMotionVectorSet> motion_vectors = {},
        // Records the current output's copy but leaves it unsubmitted for
        // flush_current_copy to hand over once the synthetic frame has gone
        // to the runtime. Defaults off: a caller that never flushes would
        // publish a stale current frame.
        bool defer_current_copy = false,
        // Where the synthetic sits between the previous capture and the
        // current one, 0 at the previous and 1 at the current. Half is right
        // only when the application runs at exactly half the display rate,
        // because only then are the two captures two display periods apart
        // and the synthetic shown one period before the current frame.
        // Clamped internally; out-of-range values fall back to half.
        float interpolation_fraction = 0.5F,
        // A second synthetic from the same pair, written in the same
        // submission and complete at the same fence value. Its destination
        // is another image of the synthetic set and must differ from
        // synthetic_destination_index.
        std::optional<D3D12ExtraSynthetic> extra_synthetic = std::nullopt,
        // DCS Control (0210): free cadence's slots (D3D12PairSlots); none: as before.
        std::optional<D3D12PairSlots> slots = std::nullopt) noexcept;

    // Executes the current output's copy, which submit_pair records but
    // deliberately leaves unsubmitted. The synthetic frame is handed to the
    // runtime a display period before the current one, and a runtime waits
    // for the whole queue when it takes a frame, so a copy left queued ahead
    // of the synthetic makes the frame with the tighter deadline wait for a
    // full-resolution copy it never reads. The caller submits the synthetic
    // first and calls this immediately afterwards, leaving the copy a whole
    // period to finish before the current frame needs it.
    //
    // Safe to call when nothing is pending. Submission entry points flush
    // any copy still outstanding themselves, so a caller that never gets
    // here costs a frame of latency rather than correctness.
    // Submits the held-back copy. consumer_queue, when the synthesis runs on
    // a queue of its own, is made to wait for that copy here rather than at
    // the pair's submission: at submission the copy has not been queued yet,
    // so the wait would park the consumer for a whole display period.
    // copy_fence_value is this pair's own D3D12FrameSynthesisTicket
    // fence_value - the value the held-back copy signals. It is a parameter
    // rather than read from the synthesiser's latest submission because more
    // than one pair can be in flight: the latest value may belong to a later
    // pair whose synthesis has not run, and joining the consumer to that
    // parks the real frame's hand-over for a whole synthesis cycle.
    [[nodiscard]] HRESULT flush_current_copy(
        ID3D12CommandQueue* consumer_queue,
        std::uint64_t copy_fence_value) noexcept;

    // Relinquishes the retained rolling source against its last GPU-use fence.
    // This is nonblocking and is required before history invalidation.
    // DCS Control (0267): `continuity_broken`: the frames to come do not
    // follow the ones before (FidelityFxSeed).
    [[nodiscard]] HRESULT retire_previous(bool continuity_broken = false) noexcept;
    // DCS Control (0267): FidelityFX flow runs recorded so far (tests).
    [[nodiscard]] std::uint64_t fidelityfx_runs() const noexcept;
    // DCS Control (0042): a fence and value that complete every GPU read of
    // the history this synthesizer has submitted (a held-back current copy
    // is submitted first, so the value is sure to be signalled). Nonblocking.
    // S_FALSE with no fence when nothing was submitted; a failure when the
    // completion is unknown (a failed signal): no such value exists.
    [[nodiscard]] HRESULT submitted_reads_fence(
        ID3D12Fence** fence, std::uint64_t* value) noexcept;

    // Called after the runtime has paced the next application frame but before
    // that frame is returned to the application. Gives the previous complete
    // bridge transaction a bounded opportunity to leave the shared graphics
    // queue before the game records and submits its next frame. A timeout is
    // transient ERROR_BUSY; submission remains nonblocking and cannot enqueue
    // another transaction while this fence is pending.
    [[nodiscard]] HRESULT wait_for_previous_submission(
        std::uint32_t timeout_milliseconds) noexcept;

    [[nodiscard]] HRESULT wait_for_idle() noexcept;
    // DCS Control (0232): as wait_for_idle, except that a plain time-out
    // (HRESULT_FROM_WIN32(ERROR_TIMEOUT): the GPU still busy past the 2 s
    // bound) leaves synthesis and the history's capture on, so a control
    // change that tries again later needs no rebuild. Any other failure turns
    // them off, as wait_for_idle does.
    [[nodiscard]] HRESULT wait_for_idle_for_retry() noexcept;

    // DCS VR Control (0008): the runtime's visibility mask
    // (XR_KHR_visibility_mask, VISIBLE_TRIANGLE_MESH) for view `view` (0, 1):
    // a triangle list, as x, y pairs of tangents on the view's z = -1 plane
    // (x right, y up). From the next submission, a synthetic target view
    // whose mask_view names it is drawn only over those triangles, mapped
    // into its own field of view and image rectangle; every pixel they cover
    // comes out exactly as before, and the pixels outside - which the lens
    // never shows - are left as they were. The caller decides any margin.
    // An empty list (or more than kMaxMaskVertices vertices) draws the whole
    // rectangle again.
    static constexpr std::uint32_t kMaxMaskVertices = 3072;
    [[nodiscard]] HRESULT set_visibility_mask(
        std::uint32_t view, std::span<const float> tangent_xy) noexcept;
    // DCS VR Control (0010): turns the smooth cursor on with its templates
    // (see D3D12SmoothCursorOptions and smooth_cursor.hlsl). Only before the
    // first submission, or the first after a reconfigure (0288);
    // E_ILLEGAL_METHOD_CALL afterwards. Off by default.
    [[nodiscard]] HRESULT set_smooth_cursor(
        const D3D12SmoothCursorOptions& options) noexcept;
    // The Windows cursor's position (GetCursorPos, screen pixels) and the
    // time in milliseconds (GetTickCount64), noted once per application frame
    // before its submission. It decides whether the detection runs (the
    // cursor moved recently) and predicts where to look.
    void note_cursor_position(
        std::int32_t x, std::int32_t y, std::uint64_t milliseconds) noexcept;
    [[nodiscard]] HRESULT smooth_cursor_stats(
        D3D12SmoothCursorStats* stats) noexcept;
    // DCS Control (0053): the HUD captures (D3D12HudCaptureOptions); any
    // time, from the next pair on. A limit of 0 turns them off.
    [[nodiscard]] HRESULT set_hud_capture(
        const D3D12HudCaptureOptions& options) noexcept;
    // DCS Control (0031): the cockpit mask of the frame the next submission
    // captures (submit_prime or submit_pair; null: none), from
    // CockpitMaskConsumer. A pair whose current frame has one composes the
    // pixels that it or the previous frame's mask covers (resampled into the
    // target view and widened by a mask texel) from the camera mapping alone,
    // with no residual motion: the cockpit moves with the head. Elsewhere a
    // flow vector whose ends land in the mask, or that was measured next to
    // it, is replaced by a nearby vector of the world, or the frame whose end
    // is in the world is used alone. The submission's queue waits on the GPU
    // for the frame's copy; nothing waits on the CPU. Consumed by the next
    // submission. Without one the composition is as before.
    // The caller keeps every frame alive until its readers complete
    // (D3D12CockpitMaskFrame::readers_complete), as the consumer's ring does:
    // the older frame of a pair is let go here as the pair is submitted, with
    // the GPU still reading it (0282).
    // DCS Control (0035): with [ofxr] cockpit_depth, a pair whose two frames
    // carry the cockpit depth of an eye (D3D12CockpitMaskFrame::depth, the
    // cameras in one XrSpace) composes that eye's masked pixels inside cockpit
    // surfaces by their 6DoF reprojection (frame_synthesis.hlsl,
    // XRFG_COCKPIT_DEPTH); every other pixel as above.
    // DCS Control (0036): with [ofxr] dcs_motion, a pair whose current frame
    // carries DCS's motion vectors (D3D12CockpitMaskFrame::motion) that point
    // at the previous frame (motion_previous_display_time == its
    // display_time) composes the world along them (frame_synthesis.hlsl,
    // XRFG_DCS_MOTION); every pixel they do not hold for, as above.
    // DCS Control (0049): with [ofxr] hud_symbology, a pair whose two frames
    // carry HUD symbology (D3D12CockpitMaskFrame::hud) for each of its views
    // composes clean frames and gets the nearest frame's symbology back.
    void set_cockpit_mask(std::shared_ptr<D3D12CockpitMaskFrame> frame) noexcept;
    // DCS Control (0230): the display poses of the next submission's synthetics (D3D12HudDisplayPoses), consumed by
    // it as the cockpit mask is; read only where the pair re-adds helmet symbology. None: as before.
    void set_hud_display_poses(const D3D12HudDisplayPoses& poses) noexcept;
    // Foveated layers: whether this swapchain belongs to a projection layer
    // other than the periphery layer (the caller decides which that is).
    // Read by the next submissions, and only with
    // D3D12NvidiaOpticalFlowOptions::foveated_layers; survives reconfigure
    // only if set again (the layer sets it before every submission).
    void set_foveated_focus(bool focus) noexcept;
    // DCS Control (0092): whether this focus swapchain's layer carries colour
    // premultiplied by its alpha (SOURCE_ALPHA without UNPREMULTIPLIED). With
    // it the generated colour is scaled with the alpha foveated_alpha sets, so
    // colour never exceeds alpha (no bright fringe). Read only together with
    // set_foveated_focus(true); set again by the layer before every submission.
    void set_foveated_premultiplied(bool premultiplied) noexcept;
    // DCS Control (0104): D3D12NvidiaOpticalFlowOptions::fg_quality changed
    // without a rebuild (every option is a shader bit read per pair).
    void set_fg_quality(std::uint32_t fg_quality) noexcept;
    // DCS Control (0123): what the next pair composes with, for the flight
    // log's live_settings result=5. quality= the fg_quality keys held,
    // shader_bits= the composition's quality bits they give here (0 off the
    // NVIDIA backend; DCS Control (0141): bit 23 sharp_composition's, where
    // it is in effect).
    struct FgSettings {
        std::uint32_t quality{};
        std::uint32_t shader_bits{};
        // DCS Control (0125): the _extras twins. building= their background
        // build (started when a key is first turned on) is still running;
        // build_us= how long the last one taken over took; binds= the
        // compositions recorded with a twin so far.
        bool extras_building{};
        std::uint64_t extras_build_us{};
        std::uint64_t extras_binds{};
        std::uint64_t hud_fix_binds{}; // HUD fix: the compositions recorded with a _hud twin so far
        // What the flow input is packed at: input_scale, or a smaller one
        // when an RTX 20 card's optical flow does not take that size.
        D3D12OpticalFlowInputScale flow_input_scale{};
    };
    [[nodiscard]] FgSettings fg_settings() const noexcept;
    // Foveated layers: the session's ledger of queued Waits (see
    // D3D12QueueWaitLedger), or null: every Wait queued as before. As
    // set_foveated_focus, set again by the layer before every submission.
    void set_queue_wait_ledger(std::shared_ptr<D3D12QueueWaitLedger> ledger) noexcept;
    // Foveated layers, round 4: the session's link between its two layers'
    // synthesizers (see D3D12FoveatedLink), whether this frame really has a
    // focus layer beside the periphery layer (`two_layers`: two projection
    // layers or more), and a value that names the application frame being
    // submitted (the same for every swapchain of the frame, different from
    // one frame to the next, never 0: its display time). With a link and
    // two_layers, and only with D3D12NvidiaOpticalFlowOptions::
    // foveated_layers: the smooth cursor is detected on the focus layer's
    // swapchains and redrawn on both layers from that one detection, and the
    // HUD symbology is taken out of and put back into each layer from its own
    // view of the symbology (the periphery view on the periphery layer, the
    // focus view on the focus layer; no edge blend: the runtime blends the
    // layers). Without a link, or without two_layers, both are as before
    // (off on a focus swapchain, the composed image's model elsewhere). As
    // set_foveated_focus, set again by the layer before every submission.
    void set_foveated_link(std::shared_ptr<D3D12FoveatedLink> link, bool two_layers,
        std::uint64_t frame_token) noexcept;

    // DCS Control (0258): the destinations are reused in queue order: whoever
    // reads one has queued its read, and synchronize_producer_queue was called
    // for that queue, before a submission that writes it again. A destination
    // whose last write is still on the GPU then refuses nothing (the work
    // slots still bound what is in flight). Kept by reconfigure.
    void set_queue_ordered_destinations() noexcept;

    // DCS Control (0278): the current destinations given to initialize are the
    // history's own slots, in slot order: the current output is the captured
    // image itself. Nothing is copied or drawn for it (free cadence's current
    // fraction is not used); a submission's current_destination_index must be
    // its ticket's slot, and the caller holds that slot
    // (D3D12SwapchainHistory::hold) until it has been shown. Kept by reconfigure.
    void set_current_in_place() noexcept;

    // DCS Control (0034): more synthetic destination images, after the ones
    // initialize took (a second synthetic slot made when it is first needed):
    // they take the next flat indices, in the order given. The same checks
    // as initialize's; on failure nothing changes. Between submissions.
    [[nodiscard]] HRESULT add_synthetic_destinations(
        std::span<ID3D12Resource* const> synthetic_destination_images) noexcept;

    // Caller excludes presenter use and new history captures. Keeps XR destinations.
    // DCS Control (0288): and the fences and where their values stand, so a
    // ticket from before it can still be waited for.
    [[nodiscard]] HRESULT reconfigure(D3D12OpticalFlowBackend backend,
        D3D12NvidiaOpticalFlowOptions options) noexcept;

    // Returns S_OK and consumes one completed NVIDIA timing record, S_FALSE
    // when none is ready, or an error for an invalid output pointer/readback.
    [[nodiscard]] HRESULT consume_nvidia_gpu_timing(
        D3D12NvidiaGpuTiming* timing) noexcept;

    // Makes another queue wait on this ticket's completion before its own
    // later work runs. Required when the synthesizer owns a queue of its own
    // and writes into swapchain images: an OpenXR D3D12 runtime synchronizes
    // those images against the queue the application supplied at session
    // create, and sees nothing submitted elsewhere. Joining the two queues
    // here is what makes the runtime's own ordering cover the synthesis. This
    // is a GPU-side wait queued on the target; it never blocks the CPU.
    [[nodiscard]] HRESULT synchronize_consumer_queue(
        ID3D12CommandQueue* queue,
        const D3D12FrameSynthesisTicket& ticket) noexcept;

    // The other half of that join, and the one a fence alone cannot be
    // assumed to cover. xrWaitSwapchainImage makes an image safe to write on
    // the queue the application supplied at session create; the runtime knows
    // nothing about a private synthesis queue and inserts no wait for it. So
    // the guarantee has to be carried across explicitly: the application's
    // queue signals once the acquire has returned, and the synthesis queue
    // waits on that before it writes. Without it the synthesis can land in an
    // image the compositor has not finished with, which shows up as a
    // synthetic that was generated, paced and complete and still never
    // reached the headset. Call once per pair, after the images are acquired
    // and before the pair is submitted.
    [[nodiscard]] HRESULT synchronize_producer_queue(
        ID3D12CommandQueue* queue) noexcept;

    // The fence a ticket's values are signalled on, AddRef'd into *fence.
    // For a caller that has to know whether a pair's output exists yet
    // without taking this object's lock: ID3D12Fence::GetCompletedValue is
    // safe from any thread, so the presenter can poll it while the
    // application thread is inside a submission.
    [[nodiscard]] HRESULT completion_fence(ID3D12Fence** fence) const noexcept;

    // DCS Control (0145): which of submit_pair's checks would refuse a pair
    // with these destinations now (PairBusyCheck::none: none would), with
    // the fence value it waits for. Nonblocking; flushes a held-back current
    // copy first, as submit_pair does. Callers hold the session's GPU lock.
    // With `extra_synthetic_destination_index`, 3X's second synthetic.
    [[nodiscard]] PairBusy pair_busy(
        std::uint32_t synthetic_destination_index,
        std::uint32_t current_destination_index,
        std::optional<std::uint32_t> extra_synthetic_destination_index) noexcept;
    // DCS Control (0255): the same for submit_prime (the current destination,
    // then the work slots).
    [[nodiscard]] PairBusy prime_busy(std::uint32_t current_destination_index) noexcept;
    // DCS Control (0264): the last check of both: the history slot the
    // submission would read `current` from still has its last read on the GPU
    // (PairBusyCheck::source_read). *fence is the fence of that read, AddRef'd
    // (null with none): the one to wait for, another than completion_fence()
    // when an earlier synthesizer made the read. The pair's other source is a
    // lease held since the frame before, and a repeated capture is read
    // through that same lease: neither is acquired, so neither is asked.
    [[nodiscard]] PairBusy source_busy(
        const D3D12HistoryCaptureTicket& current, bool pair, ID3D12Fence** fence) noexcept;
    // DCS Control (0264): tests only, as test_hold_current: the late work is
    // the last read of `current`'s history slot, and nothing else.
    [[nodiscard]] bool test_hold_source(
        const D3D12HistoryCaptureTicket& current, std::uint32_t hold_us) noexcept;
    // DCS Control (0255): tests only. The GPU is `hold_us` late with the work
    // on this current destination: the synthesis queue waits for a fence a
    // thread signals after that long, and the destination's fence value comes
    // behind it. False: nothing was held.
    [[nodiscard]] bool test_hold_current(
        std::uint32_t current_destination_index, std::uint32_t hold_us) noexcept;

    [[nodiscard]] bool initialized() const noexcept;

private:
    struct Impl;

    mutable std::mutex mutex_;
    std::unique_ptr<Impl> impl_;
    // DCS Control (0059): what synchronize_consumer_queue needs - the Impl's
    // completion fence and synthesis queue - under a lock of its own, taken
    // after mutex_ wherever both are held (initialize, reconfigure: the Impl
    // is replaced with it held) and alone by synchronize_consumer_queue. The
    // presenter joins its queue there while the application thread may be
    // inside a submission, which holds mutex_ for as long as the driver
    // takes: R110 (DCS, 1X) held one 210 ms, and the presenter, behind it,
    // missed every slot meanwhile.
    mutable std::mutex consumer_mutex_;
    ID3D12Fence* consumer_fence_{};
    ID3D12CommandQueue* consumer_queue_{};
};

}  // namespace xrfg
