#pragma once

// DCS Control (0031): the cockpit mask, read from DCS Control's engine module
// (contract: xrfg/dcsvr_cockpit_mask.h, R65 v1) and handed to the synthesis.
//
// Where DCS drew cockpit geometry in each eye of a real frame, as a small R8
// mask on DCS's GPU, paired with the frame by XrFrameEndInfo::displayTime. The
// synthesis composes the pixels it covers from the camera mapping alone (the
// cockpit moves with the head, which the rotation pre-warp already follows)
// and keeps the flow from carrying samples across its edge
// (frame_synthesis.hlsl, D3D12FrameSynthesizer::set_cockpit_mask).
//
// Anything missing, stale or failed is "no mask for this frame": the
// composition as before. Nothing here waits on the CPU for the GPU.

#include "xrfg/pose.hpp"

#include <d3d12.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace xrfg {

// DCS Control (0034): the cockpit's same-pixel rule needs the cockpit still on
// screen after the rotation pre-warp, and only a head that did not translate
// leaves it there: the eyes move whenever the head leans and, about the neck,
// whenever it turns (100 deg/s is 15 px at 0.6 m in 2X). So each eye of each
// pair is judged once, on the CPU, by the cockpit's worst-case parallax: the
// eye's translation between the two real frames (their submitted view poses,
// metres) seen at kCockpitParallaxNearMeters, the nearest cockpit the mask is
// built around, in output pixels of the target view. Over
// kCockpitParallaxLimitPixels (or [ofxr] cockpit_parallax_limit) the rule is
// off for that eye and pair wherever the flow stays in the cockpit: such a
// masked pixel takes the flow, its own vector kept (frame_synthesis.hlsl).
// Where the flow left the cockpit - the world's motion taken for a thin
// cockpit part, the case the flow is weakest at - the rule stays. The world
// beside the cockpit is handled as in 0031 either way.
inline constexpr float kCockpitParallaxNearMeters = 0.6F;
inline constexpr float kCockpitParallaxLimitPixels = 0.5F;
// DCS Control (0034): the moving focus edge. Quad Views' focus inset (a change
// of resolution, and of DLSS's tone and detail) moves with the gaze and, in
// the rotation pre-warped pair the flow sees, with every head turn as well:
// the flow can take that edge for motion. Where it moved between the two real
// frames by more than kFocusEdgeMovedPixels, the flow's confidence is lowered
// within kFocusBandFraction of the view's width of both frames' edges (to
// 1 - kFocusBandDepth at the edge itself, back to 1 at the band's limit), so
// the composition leans on the two frames at the very pixel there.
inline constexpr float kFocusBandFraction = 0.03F;
inline constexpr float kFocusEdgeMovedPixels = 0.5F;
inline constexpr float kFocusBandDepth = 0.5F;

namespace cockpit_mask_detail {
[[nodiscard]] inline Vec3 rotate(const Quaternion& q, const Vec3& v) noexcept {
    // v + 2 * cross(q.xyz, cross(q.xyz, v) + w * v), as frame_synthesis.hlsl.
    const Vec3 c1{q.y * v.z - q.z * v.y + q.w * v.x, q.z * v.x - q.x * v.z + q.w * v.y,
        q.x * v.y - q.y * v.x + q.w * v.z};
    return {v.x + 2.0F * (q.y * c1.z - q.z * c1.y), v.y + 2.0F * (q.z * c1.x - q.x * c1.z),
        v.z + 2.0F * (q.x * c1.y - q.y * c1.x)};
}

[[nodiscard]] inline Quaternion unit(const Quaternion& q) noexcept {
    const float length = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return length > 1.0e-12F ? Quaternion{q.x / length, q.y / length, q.z / length, q.w / length}
                             : Quaternion{};
}
}  // namespace cockpit_mask_detail

// DCS Control (0034): the cockpit's worst-case parallax between two real
// frames of one eye, in output pixels: the eye's translation from `previous`
// to `current` (tracking space, metres) in the current view's own frame, seen
// at `near_m`. Across the view axis it shifts every point at that distance by
// |d_perp| / near_m in tangent; along it, a point at tangent t by t * |d_z| /
// near_m, the most at the view's widest tangents. `tangents` are the current
// view's left, right, up, down tangents and `width` x `height` its image
// rectangle, which give the pixels per unit of tangent. 0 for an unusable
// view.
[[nodiscard]] inline float cockpit_parallax_pixels(const Pose& previous, const Pose& current,
    const std::array<float, 4>& tangents, float width, float height,
    float near_m = kCockpitParallaxNearMeters) noexcept {
    const float tangent_width = tangents[1] - tangents[0];
    const float tangent_height = std::abs(tangents[2] - tangents[3]);
    if (!(tangent_width > 1.0e-6F) || !(tangent_height > 1.0e-6F) || !(width > 0.0F) ||
        !(height > 0.0F) || !(near_m > 0.0F)) {
        return 0.0F;
    }
    const Quaternion q = cockpit_mask_detail::unit(current.orientation);
    const Quaternion inverse{-q.x, -q.y, -q.z, q.w};
    const Vec3 moved{current.position.x - previous.position.x,
        current.position.y - previous.position.y, current.position.z - previous.position.z};
    const Vec3 local = cockpit_mask_detail::rotate(inverse, moved);
    if (!std::isfinite(local.x) || !std::isfinite(local.y) || !std::isfinite(local.z)) {
        return 0.0F;
    }
    const float focal_x = width / tangent_width;
    const float focal_y = height / tangent_height;
    const float across = std::sqrt(local.x * focal_x * local.x * focal_x +
                             local.y * focal_y * local.y * focal_y) /
        near_m;
    const float widest_x = std::max(std::abs(tangents[0]), std::abs(tangents[1])) * focal_x;
    const float widest_y = std::max(std::abs(tangents[2]), std::abs(tangents[3])) * focal_y;
    const float along =
        std::abs(local.z) * std::sqrt(widest_x * widest_x + widest_y * widest_y) / near_m;
    return across + along;
}

// DCS Control (0034): how far the focus inset's edge moved between two real
// frames as the composition sees it, in output pixels: the previous frame's
// focus rectangle (`previous_focus`, its own left, right, up, down tangents)
// carried into the current camera by the pair's rotation (`target_to_previous`,
// x y z w: the rotation the composition maps the current view into the
// previous one with) against the current one's, the largest move of the four
// corners. `target_tangents` and `width` x `height` as cockpit_parallax_pixels.
[[nodiscard]] inline float focus_edge_motion_pixels(const std::array<float, 4>& previous_focus,
    const std::array<float, 4>& current_focus, const std::array<float, 4>& target_to_previous,
    const std::array<float, 4>& target_tangents, float width, float height) noexcept {
    const float tangent_width = target_tangents[1] - target_tangents[0];
    const float tangent_height = std::abs(target_tangents[2] - target_tangents[3]);
    if (!(tangent_width > 1.0e-6F) || !(tangent_height > 1.0e-6F) || !(width > 0.0F) ||
        !(height > 0.0F)) {
        return 0.0F;
    }
    const float focal_x = width / tangent_width;
    const float focal_y = height / tangent_height;
    // Previous to target: the inverse of target_to_previous.
    const Quaternion q = cockpit_mask_detail::unit(
        {target_to_previous[0], target_to_previous[1], target_to_previous[2], target_to_previous[3]});
    const Quaternion previous_to_target{-q.x, -q.y, -q.z, q.w};
    float largest = 0.0F;
    for (int corner = 0; corner < 4; ++corner) {
        const float x = previous_focus[corner & 1];
        const float y = previous_focus[2 + (corner >> 1)];
        const Vec3 ray = cockpit_mask_detail::rotate(previous_to_target, {x, y, -1.0F});
        if (!(ray.z < -1.0e-5F)) {
            return std::numeric_limits<float>::infinity();
        }
        const float moved_x = (ray.x / -ray.z - current_focus[corner & 1]) * focal_x;
        const float moved_y = (ray.y / -ray.z - current_focus[2 + (corner >> 1)]) * focal_y;
        largest = std::max(largest, std::sqrt(moved_x * moved_x + moved_y * moved_y));
    }
    return std::isfinite(largest) ? largest : std::numeric_limits<float>::infinity();
}

// DCS Control (0034): what the synthesis did with the masks it was handed,
// per eye of each pair that bound one; the consumer logs them with its ten
// second counters (cockpit_mask result=7) and starts them over.
struct CockpitMaskPairCounters {
    std::atomic<std::uint64_t> eyes{};            // eyes composed with a mask bound
    std::atomic<std::uint64_t> parallax_skips{};  // ... the same-pixel rule off (head translation)
    std::atomic<std::uint64_t> focus_band_eyes{}; // ... the moving focus edge's band applied
    std::atomic<std::uint32_t> parallax_max_centipixels{}; // the largest parallax judged, 1/100 px
};

// DCS Control (0034): one eye's focus inset in a frame (the producer's focus
// view of that eye, 2 + eye), by its tangents: left, right, up, down.
struct D3D12CockpitFocusView {
    bool valid{};
    std::array<float, 4> fov_tan{};
};

// One eye's mask inside a D3D12CockpitMaskFrame's texture.
struct D3D12CockpitMaskView {
    bool valid{};
    // The rectangle in the texture, in texels.
    std::uint32_t x{};
    std::uint32_t y{};
    std::uint32_t width{};
    std::uint32_t height{};
    // Tangents of the rectangle's outer edges: left, right, up, down (x
    // right, y up), as dcsvr_cockpit_mask::MaskView::fovTan.
    std::array<float, 4> fov_tan{};
};

// One real frame's cockpit mask on the synthesis device: an R8_UNORM texture
// (non-zero: cockpit) that rests in COMMON, complete once ready_fence reaches
// ready_value. Shared between the consumer, which reuses it only when nobody
// else holds it and every read noted on it has completed, and the
// synthesizers that read it (the frame's own pair, and the next pair as its
// previous frame).
class D3D12CockpitMaskFrame final {
public:
    Microsoft::WRL::ComPtr<ID3D12Resource> texture;
    Microsoft::WRL::ComPtr<ID3D12Fence> ready_fence;
    std::uint64_t ready_value{};
    // Index 0 the left eye, 1 the right (the projection layer's views).
    std::array<D3D12CockpitMaskView, 2> views{};
    std::int64_t display_time{};
    std::uint64_t mask_seq{};
    // DCS Control (0034): the focus insets of this frame (Quad Views' focus
    // views, when the producer exports them: [Perception] CockpitMaskViews=15),
    // per eye; and where the synthesis counts what it did with the mask (null:
    // nowhere).
    std::array<D3D12CockpitFocusView, 2> focus{};
    std::shared_ptr<CockpitMaskPairCounters> counters;

    // A submission that reads the texture completes at `value` of `fence`.
    void note_reader(ID3D12Fence* fence, std::uint64_t value) noexcept;
    // Every noted read has completed (or none was noted).
    [[nodiscard]] bool readers_complete() noexcept;
    void clear_readers() noexcept;

private:
    std::mutex mutex_;
    std::vector<std::pair<Microsoft::WRL::ComPtr<ID3D12Fence>, std::uint64_t>> readers_;
};

// Why the last acquire returned what it did. Values are logged.
enum class CockpitMaskLookup : std::uint32_t {
    none = 0,
    paired = 1,           // a mask for the frame
    no_block = 2,         // the shared block does not exist (export off, or not DCS)
    retry_wait = 3,       // the block was missing; the next look is due later
    header_busy = 4,      // the writer held the seqlock through every attempt
    header_unusable = 5,  // inactive, other version, other process, no fence
    adapter_mismatch = 6, // DCS renders on another adapter
    stale = 7,            // the heartbeat is older than 500 ms
    open_failed = 8,      // a shared handle did not open on this device
    generation_changed = 9, // the textures changed while they were opened
    no_slot = 10,         // no slot committed for this displayTime
    no_view = 11,         // neither eye's view is valid in that slot
    ring_busy = 12,       // every private copy is still in use
    copy_failed = 13,     // recording or queueing the copy failed
    stalled = 14,         // a copy never completed: off for the session
    disabled = 15,        // not initialized
};

// Whether a mask is coming, as the flight log reports changes of it.
enum class CockpitMaskPresence : std::uint32_t {
    absent = 0,   // no block
    inactive = 1, // a block, but not usable (inactive, stale, other adapter)
    unpaired = 2, // usable, but frames find no slot of their own
    active = 3,   // frames get their masks
};

struct CockpitMaskConsumerStats {
    std::uint64_t lookups{};
    std::uint64_t paired{};
    std::uint64_t no_slot{};
    std::uint64_t stale{};
    std::uint64_t other_misses{};
    std::uint64_t generations_opened{};
    std::uint64_t releases_signalled{};
    std::uint64_t heartbeats_stored{};
    std::uint64_t heartbeats_stopped{};
    CockpitMaskLookup last{CockpitMaskLookup::none};
    CockpitMaskPresence presence{CockpitMaskPresence::absent};
    std::uint32_t generation{};
};

struct CockpitMaskConsumerOptions {
    // Appended to the block name; by default the environment variable
    // DCSVR_PERCEPTION_SHM_SUFFIX, as the producer does.
    bool suffix_from_environment{true};
    std::wstring suffix;
    // How often to look for a missing block.
    std::uint32_t retry_milliseconds{1000};
    // The heartbeat's allowed age.
    double heartbeat_milliseconds{500.0};
    // Signal the producer's release fence (when it offers one) after each
    // copy, so it never overwrites a slot being copied.
    bool use_release_fence{true};
    // A copy outstanding this long: the copy queue is taken as stuck, its
    // dependants are released and masks are off for the session.
    std::uint32_t stall_milliseconds{1000};
    // Minimum interval between two presence-change log lines.
    std::uint32_t log_interval_milliseconds{1000};
    // Private copies kept.
    std::uint32_t ring_size{6};
    // The reader heartbeat's store interval (the producer idles after 2 s
    // without one).
    std::uint32_t heartbeat_store_milliseconds{250};
};

class CockpitMaskConsumer final {
public:
    // result, a, b, c of a flight-log record (BridgeFlightOperation::cockpit_mask).
    using Logger = std::function<void(std::int64_t, std::uint64_t, std::uint64_t, std::uint64_t)>;

    CockpitMaskConsumer() noexcept;
    ~CockpitMaskConsumer();
    CockpitMaskConsumer(const CockpitMaskConsumer&) = delete;
    CockpitMaskConsumer& operator=(const CockpitMaskConsumer&) = delete;

    // The device the copies are made on and read from (the synthesis device).
    [[nodiscard]] HRESULT initialize(
        ID3D12Device* device,
        Logger logger = {},
        CockpitMaskConsumerOptions options = CockpitMaskConsumerOptions{}) noexcept;

    // The mask of the frame the application submits with `display_time`,
    // copied out of the producer's slot on a queue of its own (after a GPU
    // wait for the producer's fence), or null: no mask for this frame. The
    // same frame is returned again for the same display time (one frame, more
    // than one swapchain). Never blocks on the GPU. Called only while frame
    // generation runs: it also keeps the reader heartbeat fresh (the producer
    // works only while it is), and stops it when the copies stall.
    [[nodiscard]] std::shared_ptr<D3D12CockpitMaskFrame> acquire(
        std::int64_t display_time) noexcept;

    [[nodiscard]] CockpitMaskConsumerStats stats() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace xrfg
