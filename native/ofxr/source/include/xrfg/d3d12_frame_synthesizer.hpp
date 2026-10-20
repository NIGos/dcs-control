#pragma once

#include "xrfg/cockpit_mask.hpp"
#include "xrfg/d3d12_history.hpp"
#include "xrfg/dlss_motion_vectors.hpp"
#include "xrfg/fps_overlay_model.hpp"
#include "xrfg/pose.hpp"

#include <d3d12.h>

#include <array>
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
};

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
    std::uint64_t eye0_microseconds{};
    std::uint64_t eye1_microseconds{};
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
    // 2: that, and where the two frames still disagree there the frame that
    // shows the pixel (revealed: current; covered: previous) instead of the
    // cross-fade of both.
    // DCS Control (0031): 3: level 2 only where a cockpit mask is bound and
    // does not cover the pixel, level 1 everywhere else (and without a mask).
    // With a mask bound, every level leaves the masked pixels to the cockpit
    // rule (see set_cockpit_mask).
    std::uint32_t occlusion_aware{0};
    // DCS Control (0031): [ofxr] cockpit_mask. The compositions that read a
    // cockpit mask are made (with the others, at initialization) only with
    // this; without it set_cockpit_mask is ignored and the composition is as
    // before.
    bool cockpit_mask{};
    // DCS Control (0033): [ofxr] fast_composition. On the NVIDIA backend a
    // pass before the composition finds the still tiles of each view (16 x 16
    // pixels with exactly zero flow left after the head-rotation warp, away
    // from the cockpit mask), and a view with at least an eighth of its tiles
    // still is drawn by a counterpart of its composition that gives their
    // pixels the value the full composition comes to there directly: the
    // same image for less GPU time. Without it the composition is exactly as
    // before.
    bool fast_composition{};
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

// DCS Control (0038): under `[ofxr] parallel_eye_synthesis=2`, the order in
// which several synthesizers (one per application swapchain: DCS has one per
// eye), each on a queue of its own, hand their NVIDIA optical-flow jobs to the
// engine, shared between them. Each job waits for the one handed over before
// it (whichever synthesizer it came from), so the engine never has two jobs
// in flight, as when they all shared one queue. The last job's output fence
// point, under mutex.
struct D3D12OpticalFlowChain {
    D3D12OpticalFlowChain() noexcept = default;
    D3D12OpticalFlowChain(const D3D12OpticalFlowChain&) = delete;
    D3D12OpticalFlowChain& operator=(const D3D12OpticalFlowChain&) = delete;
    ~D3D12OpticalFlowChain() {
        if (fence != nullptr) {
            fence->Release();
        }
    }

    std::mutex mutex;
    ID3D12Fence* fence{}; // AddRef'd; null until the first job
    std::uint64_t value{};
};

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
        std::optional<D3D12ExtraSynthetic> extra_synthetic = std::nullopt) noexcept;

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
    [[nodiscard]] HRESULT retire_previous() noexcept;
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
    // first submission; E_ILLEGAL_METHOD_CALL afterwards. Off by default.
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

    // DCS Control (0038): the optical-flow order this synthesizer's NVIDIA
    // jobs join (null: none, the default - its jobs wait only for its own).
    // Set before the first submission; kept across reconfigure. Changes no
    // pixel: only when the engine starts a job.
    void set_optical_flow_chain(std::shared_ptr<D3D12OpticalFlowChain> chain) noexcept;

    // DCS Control (0034): more synthetic destination images, after the ones
    // initialize took (a second synthetic slot made when it is first needed):
    // they take the next flat indices, in the order given. The same checks
    // as initialize's; on failure nothing changes. Between submissions.
    [[nodiscard]] HRESULT add_synthetic_destinations(
        std::span<ID3D12Resource* const> synthetic_destination_images) noexcept;

    // Caller excludes presenter use and new history captures. Keeps XR destinations.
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

    [[nodiscard]] bool initialized() const noexcept;

private:
    struct Impl;

    mutable std::mutex mutex_;
    std::unique_ptr<Impl> impl_;
};

}  // namespace xrfg
