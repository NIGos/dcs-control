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
//
// DCS Control (0035): with [ofxr] cockpit_depth, also the cockpit depth
// companion (xrfg/dcsvr_cockpit_depth.h), copied with the mask (see
// D3D12CockpitDepthView); a frame without it is a frame with its mask alone.
//
// DCS Control (0036): with [ofxr] dcs_motion, also DCS's own motion vectors
// (xrfg/dcsvr_motion.h, R70 Stage 2), copied with the mask after the same
// fence wait (D3D12DcsMotionView); a frame without them composes its world by
// the optical flow, as before.
//
// DCS Control (0057): 0039's content time from the companions (R74a SlotTime)
// is no longer read: the contracts keep the fields, OFXR leaves them alone.
//
// DCS Control (0049): with [ofxr] hud_symbology, also the HUD / helmet
// symbology DCS drew into each frame (xrfg/dcsvr_symbology.h, R89 v1): per HMD
// view a window of the linear delta it added (RGBA16F) and its class (R8),
// copied with the mask after the same fence wait (D3D12HudSymbology). The
// synthesis takes it out of both real frames and puts the nearest frame's
// back into the synthetic (xrfg/hud_symbology.hpp); a frame without it is
// composed as before.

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
#include <optional>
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

// DCS Control (0040): whether the rect (x, y, width, height) lies inside a
// texture of `texture_width` x `texture_height` texels, in 64 bits: the
// producer contracts' own view_usable() adds x + w in 32, where a rect near
// the top of the range wraps and passes.
[[nodiscard]] constexpr bool cockpit_rect_inside(std::uint32_t x, std::uint32_t y, std::uint32_t width,
    std::uint32_t height, std::uint64_t texture_width, std::uint64_t texture_height) noexcept {
    return std::uint64_t(x) + width <= texture_width && std::uint64_t(y) + height <= texture_height;
}

// DCS Control (0143): the cockpit mask lookup that found no slot for its
// display time (CockpitMaskLookup::no_slot), described for the flight log
// (cockpit_mask result=25, xrfg/bridge_flight_logger.hpp): what the three
// slots held when the frame asked, and so why it missed.
enum class CockpitMaskMissKind : std::uint32_t {
    none = 0,
    reused = 1,         // every pairable slot is newer: the producer committed 3 frames since this one
    never_written = 2,  // the time lies between the slots' and none carries it (no commit for it, or another time)
    ahead = 3,          // every pairable slot is older: this frame was not committed yet
    unusable = 4,       // a slot carries the time but is not pairable (late commit, not valid, never written)
    no_time = 5,        // the frame has no display time (0)
    no_slot = 6,        // no slot is pairable at all
};
// One slot as the miss saw it. pairable: valid and display_time flags, maskSeq != 0 (find_slot's own test).
struct CockpitMaskMissSlot {
    std::int64_t display_time{};
    std::uint64_t engine_frame{};
    std::uint64_t mask_seq{};
    std::int64_t qpc_commit{};
    bool pairable{};
};
struct CockpitMaskMissRecord {
    std::uint64_t a{};
    std::uint64_t b{};
    std::uint64_t c{};
    CockpitMaskMissKind kind{};
};
// a= the display time asked for; b= per slot i (bits 16i..16i+15, i = 0-2) its
// display time minus that one in 0.1 ms (int16, saturated; -32768 = the slot
// is not pairable), the kind (48-51), the newest slot (52-53), misses not
// logged since the previous record (54-63, saturated); c= per slot (8 bits
// each, 0-23) newest_seq - its maskSeq (255: never written or further
// behind), per slot (8 bits each, 24-47) its engine frame minus the newest
// slot's (int8, saturated), the newest slot's commit age at the lookup in
// 0.1 ms (48-63, saturated).
[[nodiscard]] inline CockpitMaskMissRecord describe_cockpit_mask_miss(std::int64_t display_time,
    const std::array<CockpitMaskMissSlot, 3>& slots, std::uint64_t newest_seq, std::uint32_t newest_slot,
    std::int64_t now_qpc, std::int64_t qpc_frequency, std::uint64_t unlogged) noexcept {
    CockpitMaskMissRecord out{};
    out.a = static_cast<std::uint64_t>(display_time);
    const auto tenths_ms = [qpc_frequency](std::int64_t ticks) -> std::int64_t {
        return qpc_frequency > 0 ? ticks * 10000 / qpc_frequency : 0;
    };
    std::int64_t lowest = std::numeric_limits<std::int64_t>::max();
    std::int64_t highest = std::numeric_limits<std::int64_t>::min();
    bool any_pairable = false;
    bool time_unusable = false;
    for (std::size_t i = 0; i < slots.size(); ++i) {
        const CockpitMaskMissSlot& slot = slots[i];
        std::uint16_t field = 0x8000U;
        if (slot.pairable) {
            any_pairable = true;
            lowest = std::min(lowest, slot.display_time);
            highest = std::max(highest, slot.display_time);
            // XrTime is ns: 0.1 ms = 100000 ns.
            const std::int64_t delta = (slot.display_time - display_time) / 100000;
            field = static_cast<std::uint16_t>(static_cast<std::int16_t>(std::clamp<std::int64_t>(delta, -32767, 32767)));
        } else if (display_time != 0 && slot.display_time == display_time) {
            time_unusable = true;
        }
        out.b |= static_cast<std::uint64_t>(field) << (16U * i);
        const std::uint64_t lag = slot.mask_seq == 0 || slot.mask_seq > newest_seq ? 255U
            : std::min<std::uint64_t>(newest_seq - slot.mask_seq, 255U);
        out.c |= lag << (8U * i);
    }
    const std::size_t newest = newest_slot < slots.size() ? newest_slot : 0U;
    for (std::size_t i = 0; i < slots.size(); ++i) {
        const std::int64_t frames = static_cast<std::int64_t>(slots[i].engine_frame - slots[newest].engine_frame);
        const auto field = static_cast<std::uint8_t>(static_cast<std::int8_t>(std::clamp<std::int64_t>(frames, -127, 127)));
        out.c |= static_cast<std::uint64_t>(field) << (24U + 8U * i);
    }
    const std::int64_t age = slots[newest].qpc_commit > 0 && now_qpc >= slots[newest].qpc_commit
        ? tenths_ms(now_qpc - slots[newest].qpc_commit) : 0;
    out.c |= static_cast<std::uint64_t>(std::clamp<std::int64_t>(age, 0, 0xffff)) << 48U;
    out.kind = display_time == 0 ? CockpitMaskMissKind::no_time
        : time_unusable          ? CockpitMaskMissKind::unusable
        : !any_pairable          ? CockpitMaskMissKind::no_slot
        : display_time < lowest  ? CockpitMaskMissKind::reused
        : display_time > highest ? CockpitMaskMissKind::ahead
                                 : CockpitMaskMissKind::never_written;
    out.b |= static_cast<std::uint64_t>(out.kind) << 48U;
    out.b |= static_cast<std::uint64_t>(newest & 3U) << 52U;
    out.b |= std::min<std::uint64_t>(unlogged, 0x3ffU) << 54U;
    return out;
}

// DCS Control (0040): DCS's motion vectors' backoff (0036), one decision per
// pair for every eye. A pixel whose MV fails the colour check is composed by
// both the MVs and the flow (about 1.7 times the flow's cost): where more
// than a fifth of the sampled pixels of kWindowPairs pairs fell back (thick
// smoke or cloud, a scene the MVs do not describe), the next kBackoffPairs
// pairs take the flow alone, as before 0036. 0036 kept this per synthesizer,
// that is per eye in DCS (a swapchain each), so the two eyes could decide
// apart and one compose along the MVs while the other took the flow, for a
// second or two. Now the consumer's frames share one: the first eye to ask
// about a pair (its current frame's display time) decides, and every other
// eye asking about that pair gets the same answer; both eyes' results feed
// one window.
class DcsMotionBackoff {
public:
    static constexpr std::uint64_t kWindowPairs = 32;
    static constexpr std::uint64_t kBackoffPairs = 96;

    // Whether the pair whose current frame has display time `pair` takes the
    // flow alone.
    [[nodiscard]] bool backing_off(std::int64_t pair) noexcept {
        std::scoped_lock lock(mutex_);
        for (const Decision& decision : decided_) {
            if (decision.known && decision.pair == pair) {
                return decision.back_off;
            }
        }
        const bool back_off = left_ != 0;
        if (back_off) {
            --left_;
        }
        decided_[next_] = {true, pair, back_off};
        next_ = (next_ + 1) % decided_.size();
        return back_off;
    }
    // One eye's sampled pixels along its MVs and back to the flow, of the
    // pair `pair`. The window counts a pair once, when it first sees a newer
    // one than before.
    // DCS Control (0272): the window that switched them off, once, when it
    // closes; nothing otherwise.
    struct Hold {
        std::uint64_t pixels{};    // sampled pixels along their MVs
        std::uint64_t fallbacks{}; // sampled pixels back to the flow
    };
    std::optional<Hold> add(std::int64_t pair, std::uint64_t pixels, std::uint64_t fallbacks) noexcept {
        std::scoped_lock lock(mutex_);
        std::optional<Hold> hold;
        window_pixels_ += pixels;
        window_fallbacks_ += fallbacks;
        if (window_seen_ && pair <= window_last_pair_) {
            return hold;
        }
        window_seen_ = true;
        window_last_pair_ = pair;
        if (++window_pairs_ >= kWindowPairs) {
            if (window_fallbacks_ * 5U > window_pixels_ + window_fallbacks_) {
                left_ = kBackoffPairs;
                hold = Hold{window_pixels_, window_fallbacks_};
            }
            window_pixels_ = 0;
            window_fallbacks_ = 0;
            window_pairs_ = 0;
        }
        return hold;
    }
    // The pairs it still holds the MVs off for.
    [[nodiscard]] std::uint64_t remaining() noexcept {
        std::scoped_lock lock(mutex_);
        return left_;
    }

private:
    struct Decision {
        bool known{};
        std::int64_t pair{};
        bool back_off{};
    };
    std::mutex mutex_;
    // The last pairs decided: the eyes are at most a few pairs apart.
    std::array<Decision, 16> decided_{};
    std::size_t next_{};
    std::uint64_t left_{};
    std::uint64_t window_pixels_{};
    std::uint64_t window_fallbacks_{};
    std::uint64_t window_pairs_{};
    std::int64_t window_last_pair_{};
    bool window_seen_{};
};

// DCS Control (0034): what the synthesis did with the masks it was handed,
// per eye of each pair that bound one; the consumer logs them with its ten
// second counters (cockpit_mask result=7) and starts them over.
struct CockpitMaskPairCounters {
    std::atomic<std::uint64_t> eyes{};            // eyes composed with a mask bound
    std::atomic<std::uint64_t> parallax_skips{};  // ... the same-pixel rule off (head translation)
    std::atomic<std::uint64_t> focus_band_eyes{}; // ... the moving focus edge's band applied
    std::atomic<std::uint32_t> parallax_max_centipixels{}; // the largest parallax judged, 1/100 px
    // DCS Control (0035): the cockpit depth (cockpit_mask result=8). Pairs
    // that bound it for at least one eye, and, counted on the GPU by the
    // resample (one per cell of the target-view mask, as pixels: cells times
    // the cell's area), the masked cockpit pixels both real frames' depth
    // reprojects (composed by the 6DoF reprojection unless the two frames
    // disagree there) and those without (0031/0034 as before).
    std::atomic<std::uint64_t> depth_pairs{};
    std::atomic<std::uint64_t> depth_pixels{};
    std::atomic<std::uint64_t> depth_fallback_pixels{};
    // DCS Control (0282): cockpit geometry that moves with the head
    // (`[ofxr] cockpit_head_mesh`, cockpit_mask result=28), counted as above:
    // its pixels; cockpit pixels between its depth limit and twice that (0
    // there: the limit takes all of it); generated views the pass drew.
    std::atomic<std::uint64_t> head_pixels{};
    std::atomic<std::uint64_t> head_beyond_pixels{};
    std::atomic<std::uint64_t> head_views{};
    // DCS Control (0036): DCS's motion vectors (cockpit_mask result=11 and
    // 12). Pairs that bound them for at least one eye; pairs whose current
    // frame had them but whose previous capture is not the frame they point
    // to (prevDisplayTime), so flow; and, counted on the GPU by the
    // composition on one pixel in 256 (scaled back to pixels), the pixels
    // composed along the MV and those whose colour check fell back to flow.
    std::atomic<std::uint64_t> motion_pairs{};
    std::atomic<std::uint64_t> motion_previous_mismatch{};
    // Pairs with MVs the synthesis composed by the flow alone because the
    // MVs had fallen back on over a fifth of the pixels just before.
    std::atomic<std::uint64_t> motion_backoff_pairs{};
    std::atomic<std::uint64_t> motion_pixels{};
    std::atomic<std::uint64_t> motion_fallback_pixels{};
    // DCS Control (0130): pairs whose focus MVs an eye left out because the
    // previous frame had no focus record for it or its focus tangents moved
    // by more than a quarter texel (cockpit_mask result=12, c bits 16-31).
    std::atomic<std::uint64_t> motion_focus_moved{};
    // DCS Control (0040): the backoff itself, shared by every eye.
    DcsMotionBackoff motion_backoff;
    // DCS Control (0049): the HUD symbology (cockpit_mask result=20). Views
    // whose symbology was taken out of both real frames and put back into
    // the synthetics; views left as before because only one frame of the
    // pair had symbology there; the synthetics' views given the previous
    // frame's or the current one's; and why the synthesis could not use it
    // at all (0 it could; xrfg::kHudFallback*), the last reason seen.
    std::atomic<std::uint64_t> hud_views{};
    std::atomic<std::uint64_t> hud_fallback_views{};
    std::atomic<std::uint64_t> hud_from_previous{};
    std::atomic<std::uint64_t> hud_from_current{};
    std::atomic<std::uint32_t> hud_fallback_reason{};
    // DCS Control (0054): synthetic views re-composed with coverage alpha
    // (both frames of the pair with it valid, the view not latched), and
    // views latched additive (HudAlphaLatch: cockpit_mask result=23).
    std::atomic<std::uint64_t> hud_alpha_readds{};
    std::atomic<std::uint64_t> hud_alpha_latched{};
    // DCS Control (0230): synthetic views whose helmet symbology was re-added
    // head-locked on the headset (an eye display pose for the output) and
    // without one (as before), and the correction angles (milli-degrees)
    // summed and the largest (cockpit_mask result=26).
    std::atomic<std::uint64_t> hud_helmet_locked{};
    std::atomic<std::uint64_t> hud_helmet_unlocked{};
    std::atomic<std::uint64_t> hud_helmet_angle_mdeg{};
    std::atomic<std::uint64_t> hud_helmet_angle_max_mdeg{};
};

// DCS Control (0049): why the synthesis left a pair's symbology alone
// (CockpitMaskPairCounters::hud_fallback_reason).
inline constexpr std::uint32_t kHudFallbackNone = 0;
inline constexpr std::uint32_t kHudFallbackFormat = 1;    // no sRGB view of the images (an exact UNORM format)
inline constexpr std::uint32_t kHudFallbackPasses = 2;    // the passes or a clean copy could not be made
inline constexpr std::uint32_t kHudFallbackGameMotion = 3; // the pair took the DLSS motion-vector path

// DCS Control (0049): one HMD view's symbology in a frame's private copy
// (dcsvr_symbology::EmissionView, checked): the view's fixed atlas sub-rect
// origin, its output size, and this frame's window in its output pixels
// (view pixel (window_x + i, window_y + j) is atlas texel (x + i, y + j)).
// `present` false: nothing for this view this frame (not present, overflow,
// or a record that does not check); the rest is then not read.
struct D3D12HudSymbologyView {
    bool present{};
    std::uint32_t x{};
    std::uint32_t y{};
    std::uint32_t out_width{};
    std::uint32_t out_height{};
    std::uint32_t window_x{};
    std::uint32_t window_y{};
    std::uint32_t window_width{};
    std::uint32_t window_height{};
    std::uint32_t flags{}; // dcsvr_symbology::view_flags, for the log
};

// DCS Control (0049): where Quad Views put eye e's focus view (2 + e) in the
// stereo eye image this frame: u0, v0, u1, v1, normalised (u right, v down),
// from the published tangents (dcsvr_symbology::focus_rect). `layout` false:
// not known this frame, and the eye's symbology is not used.
struct D3D12HudSymbologyEye {
    bool layout{};
    std::array<float, 4> focus_rect{};
};

// DCS Control (0049): a frame's symbology (D3D12CockpitMaskFrame::hud_texture
// and hud_class_texture hold its windows). Views 0 / 1 the periphery of the
// left / right eye (1:1 over the stereo eye image), 2 / 3 their focus views;
// Quad Views' edge blend from focus_smoothing and focus_shape
// (dcsvr_symbology::focus_weight).
struct D3D12HudSymbology {
    std::array<D3D12HudSymbologyView, 4> views{};
    std::array<D3D12HudSymbologyEye, 2> eyes{};
    float focus_smoothing{};
    float focus_shape{};
    // emission_flags::alpha_valid: E.a is the symbols' coverage.
    bool alpha_valid{};
    std::uint32_t emission_flags{};
    // DCS Control (0054): the symbology block's generation (HudAlphaLatch).
    std::uint32_t generation{};
    // Whether eye `eye` (0, 1) has symbology to take out this frame: a known
    // focus layout and its periphery or its focus view present.
    [[nodiscard]] bool eye_present(std::uint32_t eye) const noexcept {
        return eye < 2U && eyes[eye].layout && (views[eye].present || views[2U + eye].present);
    }
};

// DCS Control (0036): one eye's DCS motion vectors in a frame (R70 Stage 2,
// contract xrfg/dcsvr_motion.h, revision 2): the rect in the frame's motion
// copy (render texels: the MV atlas's own grid, not the mask's), the tangents
// of its edges (DCS's jittered projection, as the mask's) and the offset that
// makes a raw MV the true motion (dcsvr_motion::true_motion: 0 for DCS's
// jitter-free MVs, -(jitterPrev - jitterCur) with includes_jitter). A raw MV
// is in render pixels, +x right, +y down, B to A (the previous position = the
// current one + MV), ownship and head motion included.
struct D3D12DcsMotionView {
    bool valid{};
    std::uint32_t x{};
    std::uint32_t y{};
    std::uint32_t width{};
    std::uint32_t height{};
    std::array<float, 4> fov_tan{};
    std::array<float, 2> offset_px{};
    // The class atlas's bits 0-2 are not known for this view (no stencil).
    bool no_stencil{};
    // DCS Control (0128): the frame's depth copy (motion_depth_texture) holds
    // this view's per-pixel linear depth in the same rect (contract revision
    // 4, dcsvr_motion::depth_usable).
    bool depth{};
};

// DCS Control (0035): the cockpit depth (R68 Stage 1, contract
// xrfg/dcsvr_cockpit_depth.h). DCS Control's engine module writes, beside
// each frame's cockpit mask and on the same grid, the cockpit's linear depth
// (metres along the view axis; the nearest cockpit texel of each mask texel,
// 0 where it has none) and the camera DCS drew that frame's cockpit from.
// The cockpit is rigid and still in tracking space, so with the depth of both
// real frames a cockpit pixel's position at any instant between them is a
// closed-form function of the two cameras: the synthesis reprojects the
// masked pixels in 6DoF (frame_synthesis.hlsl, XRFG_COCKPIT_DEPTH) instead of
// 0034's same-pixel rule and parallax gate, which remain the fallback. One
// eye's depth view of a frame: the cockpit camera's orientation and centre
// (DCS's own submitted pose, its dual-camera shift taken off; tracking space
// of the frame's XrSpace) and DLSS's jitter (render texels; for the record
// only: the rect's tangents come from DCS's jittered projection, so the depth
// texels are already where the jittered render put them).
struct D3D12CockpitDepthView {
    bool valid{};
    Quaternion orientation{};
    Vec3 cockpit_position{};
    bool jitter_known{};
    std::array<float, 2> jitter_px{};
};

namespace cockpit_mask_detail {
[[nodiscard]] inline bool finite(const Vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
}  // namespace cockpit_mask_detail

// DCS Control (0035): the cockpit camera's move from `previous` to `current`
// (both frames' depth views of one eye), in the current camera's own frame
// (OpenXR axes: x right, y up, z back), metres. The synthetic's target camera
// at instant t has the current orientation and the centre
// lerp(previous, current, t) (R68 answer 2), so a frame's camera sits
// (1 - t) * delta (current) or -t * delta (previous) from it. False where
// either view is unusable.
[[nodiscard]] inline bool cockpit_camera_delta(const D3D12CockpitDepthView& previous,
    const D3D12CockpitDepthView& current, Vec3& delta) noexcept {
    delta = {};
    if (!previous.valid || !current.valid || !cockpit_mask_detail::finite(previous.cockpit_position) ||
        !cockpit_mask_detail::finite(current.cockpit_position)) {
        return false;
    }
    const Quaternion& o = current.orientation;
    const float length_squared = o.x * o.x + o.y * o.y + o.z * o.z + o.w * o.w;
    if (!(length_squared > 1.0e-6F) || !std::isfinite(length_squared)) {
        return false;
    }
    const Quaternion q = cockpit_mask_detail::unit(o);
    const Quaternion inverse{-q.x, -q.y, -q.z, q.w};
    const Vec3 moved{current.cockpit_position.x - previous.cockpit_position.x,
        current.cockpit_position.y - previous.cockpit_position.y,
        current.cockpit_position.z - previous.cockpit_position.z};
    delta = cockpit_mask_detail::rotate(inverse, moved);
    // More than a metre between two real frames is not a head.
    return cockpit_mask_detail::finite(delta) &&
        delta.x * delta.x + delta.y * delta.y + delta.z * delta.z < 1.0F;
}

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

// DCS Control (0132): with Pupil shift on, the pupil shift layer (above Quad
// Views) gives DCS a shifted FOV to render with and puts the runtime's own
// back on the submitted views (dcsvr_pupil_fov.h): the stereo image this
// layer receives is DCS's render stretched over the ORIGINAL FOV. The engine
// module's blocks give the tangents of DCS's projection (the shifted FOV), so
// a texel of theirs lands on its colour pixel only once its tangents are
// carried over the same way: per axis, linearly in tangent, from `shifted` to
// `original` (each left, right, up, down tangents of a view's FOV). The
// tangents unchanged where either FOV is empty, and where the two are equal.
[[nodiscard]] inline std::array<float, 4> relabel_tangents(const std::array<float, 4>& tangents,
    const std::array<float, 4>& shifted, const std::array<float, 4>& original) noexcept {
    const float shifted_x = shifted[1] - shifted[0], shifted_y = shifted[2] - shifted[3];
    const float original_x = original[1] - original[0], original_y = original[2] - original[3];
    if (!(shifted_x > 0.0F) || !(shifted_y > 0.0F) || !(original_x > 0.0F) || !(original_y > 0.0F) ||
        !std::isfinite(shifted_x) || !std::isfinite(shifted_y) || !std::isfinite(original_x) ||
        !std::isfinite(original_y)) {
        return tangents;
    }
    const float scale_x = original_x / shifted_x, scale_y = original_y / shifted_y;
    return {original[0] + (tangents[0] - shifted[0]) * scale_x, original[0] + (tangents[1] - shifted[0]) * scale_x,
        original[3] + (tangents[2] - shifted[3]) * scale_y, original[3] + (tangents[3] - shifted[3]) * scale_y};
}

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
    // Foveated layers (CockpitMaskConsumerOptions::focus_views): the focus
    // views' own masks in `texture` (the producer's views 2 left and 3 right,
    // at the focus views' own resolution), per eye; none valid without the
    // option or where the producer does not export them. A swapchain of the
    // focus layer reads these instead of mapping the periphery view's texels
    // by tangent. And their depth cameras (as depth_views; valid only with
    // `depth` and the focus view's depth on the focus mask's grid).
    std::array<D3D12CockpitMaskView, 2> focus_views{};
    std::array<D3D12CockpitDepthView, 2> focus_depth_views{};
    std::shared_ptr<CockpitMaskPairCounters> counters;
    // DCS Control (0035): the frame's cockpit depth, with [ofxr]
    // cockpit_depth: an R16G16_FLOAT texture laid out as `texture` (the same
    // rects; x the nearest cockpit depth of the texel in metres, 0 none; y the
    // farthest depth), copied with it and complete with it (ready_fence), and
    // per eye the camera the cockpit was drawn from. `depth` false: none for
    // this frame (depth_texture may still hold an older frame's).
    Microsoft::WRL::ComPtr<ID3D12Resource> depth_texture;
    bool depth{};
    std::array<D3D12CockpitDepthView, 2> depth_views{};
    // The XrSpace DCS submitted the poses in: two frames' cameras compare
    // only within one.
    std::uint64_t depth_space{};
    // DCS Control (0036): with [ofxr] dcs_motion, the frame's own motion
    // vectors (B to A): an R16G16_FLOAT copy of the MV atlas and, when the
    // producer shares one, an R8_UINT copy of the class atlas on the same
    // grid, copied with the mask and complete with it (ready_fence). `motion`
    // false: none for this frame (the textures may hold an older frame's).
    // Usable for a pair only when its previous capture is the frame they
    // point to: motion_previous_display_time == that capture's display_time.
    Microsoft::WRL::ComPtr<ID3D12Resource> motion_texture;
    Microsoft::WRL::ComPtr<ID3D12Resource> motion_class_texture;
    bool motion{};
    bool motion_class{};
    std::array<D3D12DcsMotionView, 2> motion_views{};
    std::int64_t motion_previous_display_time{};
    std::uint32_t motion_slot_flags{};
    // DCS Control (0128): with [ofxr] dcs_motion_focus (contract revision 4),
    // per eye the focus view's own MVs and class (the producer's views 2 left
    // and 3 right, in the same copies, at the focus view's render
    // resolution), valid only where the producer publishes them for this
    // frame with their jitter proven (dcsvr_motion::true_motion_view); and the
    // per-pixel linear depth plane (R16_FLOAT, metres, 65504 the sky) copied
    // with them on the same grid, `motion_depth` where any view used has it.
    // Without the key, or from an older producer: none, exactly as before.
    std::array<D3D12DcsMotionView, 2> motion_focus_views{};
    Microsoft::WRL::ComPtr<ID3D12Resource> motion_depth_texture;
    bool motion_depth{};
    // DCS Control (0049): with [ofxr] hud_symbology, the frame's HUD / helmet
    // symbology: an R16G16B16A16_FLOAT copy of the emission atlas and an
    // R8_UINT copy of its class atlas (the present views' windows only),
    // copied with the mask and complete with it (ready_fence). `hud` false:
    // none for this frame (the textures may hold an older frame's).
    Microsoft::WRL::ComPtr<ID3D12Resource> hud_texture;
    Microsoft::WRL::ComPtr<ID3D12Resource> hud_class_texture;
    bool hud{};
    D3D12HudSymbology hud_symbology{};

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
    // A copy did not complete in time: off until the copy queue has run
    // everything and the backoff has passed (DCS Control 0040), or for the
    // session when the device is removed or a fence signal failed.
    stalled = 14,
    disabled = 15,        // not initialized
};

// DCS Control (0035): why the last frame with a mask got its depth or not.
// Anything but `paired` is that frame without depth: the mask alone, as 0034.
// Values are logged.
enum class CockpitDepthLookup : std::uint32_t {
    none = 0,
    paired = 1,            // the frame's depth, copied with its mask
    off = 2,               // [ofxr] cockpit_depth is not on
    no_block = 3,          // no depth block (the export is off), or not yet looked for
    header_busy = 4,       // the writer held the seqlock through every attempt
    header_unusable = 5,   // inactive, other version, process or adapter, other atlas
    idle = 6,              // the producer idles (a heartbeat not fresh)
    fence_mismatch = 7,    // not the mask's fence (one fence covers both)
    generation_mismatch = 8, // made apart from the mask's textures
    unpaired = 9,          // no depth slot of this frame's index, seq and generation
    late_commit = 10,      // committed without DCS's poses
    no_view = 11,          // no eye with a usable, posed view on the mask's grid
    open_failed = 12,      // a shared handle did not open on this device
    no_texture = 13,       // the private copy could not be made
};

// DCS Control (0036): why the last frame with a mask got its motion vectors
// or not. Anything but `paired` is that frame without them: flow, as before.
// Values are logged.
enum class CockpitMotionLookup : std::uint32_t {
    none = 0,
    paired = 1,              // the frame's MVs, copied with its mask
    off = 2,                 // [ofxr] dcs_motion is not on
    no_block = 3,            // no motion block (the export is off), or not yet looked for
    header_busy = 4,         // the writer held the seqlock through every attempt
    header_unusable = 5,     // inactive, other version, process or adapter, other format
    idle = 6,                // the producer idles (a heartbeat not fresh)
    fence_mismatch = 7,      // not the mask's fence (one fence covers all three)
    generation_mismatch = 8, // made apart from the mask's textures
    unpaired = 9,            // no motion slot of this frame's index, seq and generation (F10: none)
    late_commit = 10,        // committed without xrEndFrame's hook
    reset = 11,              // slot_flags::reset, or no previous frame (prevSeq / prevDisplayTime 0)
    unproven = 12,           // neither jitter_free nor includes_jitter, or not sky_is_infinity
    no_view = 13,            // no eye with a usable view (jitter unknown, bad rect or tangents)
    open_failed = 14,        // a shared handle did not open on this device
    no_texture = 15,         // the private copy could not be made
};

// DCS Control (0049): why the last frame with a mask got its HUD symbology or
// not. Anything but `paired` is that frame without it: composed as before.
// Values are logged.
enum class CockpitHudLookup : std::uint32_t {
    none = 0,
    paired = 1,              // the frame's symbology, copied with its mask
    off = 2,                 // [ofxr] hud_symbology is not on
    no_block = 3,            // no symbology block (the export is off), or not yet looked for
    header_busy = 4,         // the writer held the seqlock through every attempt
    header_unusable = 5,     // inactive, other version, process, adapter or format
    idle = 6,                // the producer idles (a heartbeat not fresh)
    fence_mismatch = 7,      // not the mask's fence (one fence covers all)
    generation_mismatch = 8, // made apart from the mask's textures
    unpaired = 9,            // no symbology slot of this frame's index, seq and generation
    late_commit = 10,        // committed without xrEndFrame's hook
    no_view = 11,            // no view present (or every one overflowed), or no eye with a focus layout
    open_failed = 12,        // a shared handle did not open on this device
    no_texture = 13,         // the private copy could not be made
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
    // DCS Control (0040): copy stalls, and the recoveries from them.
    std::uint64_t stalls{};
    std::uint64_t stall_recoveries{};
    CockpitMaskLookup last{CockpitMaskLookup::none};
    CockpitMaskPresence presence{CockpitMaskPresence::absent};
    std::uint32_t generation{};
    // DCS Control (0035): the depth companion.
    std::uint64_t depth_paired{};
    std::uint64_t depth_misses{};
    std::uint64_t depth_generations_opened{};
    std::uint64_t depth_heartbeats_stored{};
    CockpitDepthLookup depth_last{CockpitDepthLookup::none};
    // DCS Control (0036): the motion vectors. Frames given them, and the
    // frames without them by reason (the 10 s log's resets by reason).
    std::uint64_t motion_paired{};
    std::uint64_t motion_partial{};
    std::uint64_t motion_resets{};
    std::uint64_t motion_late{};
    std::uint64_t motion_unproven{};
    std::uint64_t motion_no_view{};
    std::uint64_t motion_unpaired{};
    std::uint64_t motion_other{};
    std::uint64_t motion_generations_opened{};
    std::uint64_t motion_heartbeats_stored{};
    CockpitMotionLookup motion_last{CockpitMotionLookup::none};
    // DCS Control (0128): frames paired with a focus view's MVs (either eye),
    // with the depth plane, and the frames whose producer published focus
    // views that were left out (jitter not proven, a bad rect or tangents).
    std::uint64_t motion_focus_paired{};
    std::uint64_t motion_depth_paired{};
    std::uint64_t motion_focus_refused{};
    // DCS Control (0043): the producer's opened sets (mask, depth, motion)
    // held now, those retired but kept until the copies that read them
    // complete, and the retired sets dropped since the start.
    std::uint32_t sets_opened{};
    std::uint32_t sets_retired{};
    std::uint64_t sets_dropped{};
    // DCS Control (0044): acquires that found the export off with the
    // generation opened: the sets kept, nothing copied.
    std::uint64_t inactive_kept{};
    // DCS Control (0049): the HUD symbology. Frames given it and those
    // without (by any reason but `off`), the views present (per view) and
    // overflowed (all views) in the frames looked at, frames whose slot had
    // no focus layout, generations opened, heartbeats stored.
    std::uint64_t hud_paired{};
    std::uint64_t hud_misses{};
    std::array<std::uint64_t, 4> hud_view_present{};
    std::uint64_t hud_overflow{};
    std::uint64_t hud_no_layout{};
    std::uint64_t hud_generations_opened{};
    std::uint64_t hud_heartbeats_stored{};
    CockpitHudLookup hud_last{CockpitHudLookup::none};
    // DCS Control (0054): the frames' private symbology copies (an emission
    // and a class copy each): in existence now (on frames or spare), made and
    // freed so far, and taken over from a ring entry nobody held any more.
    std::uint64_t hud_copies{};
    std::uint64_t hud_copies_made{};
    std::uint64_t hud_copies_freed{};
    std::uint64_t hud_copies_reused{};
    // DCS Control (0097): shared-handle opens of a generation that failed
    // (an OpenSharedHandle or a check of what it opened), and the acquires
    // that did not try that generation again before its retry interval
    // (retry_milliseconds) was over. Per block: mask, depth, motion, HUD.
    std::uint64_t open_failures{};
    std::uint64_t open_retry_waits{};
    std::uint64_t depth_open_failures{};
    std::uint64_t depth_open_retry_waits{};
    std::uint64_t motion_open_failures{};
    std::uint64_t motion_open_retry_waits{};
    std::uint64_t hud_open_failures{};
    std::uint64_t hud_open_retry_waits{};
    // DCS Control (0132): frames whose tangents were relabelled from DCS's
    // FOV to the submitted one (the pupil shift layer's pair for that display
    // time, Local\DcsVrPupilFov_v1; see relabel_tangents).
    std::uint64_t pupil_relabelled{};
};

struct CockpitMaskConsumerOptions {
    // Appended to the block name; by default the environment variable
    // DCSVR_PERCEPTION_SHM_SUFFIX, as the producer does.
    bool suffix_from_environment{true};
    std::wstring suffix;
    // How often to look for a missing block. DCS Control (0097): and to try
    // again the handles of a generation that failed to open (a new
    // generation is tried at once).
    std::uint32_t retry_milliseconds{1000};
    // The heartbeat's allowed age.
    double heartbeat_milliseconds{500.0};
    // Signal the producer's release fence (when it offers one) after each
    // copy, so it never overwrites a slot being copied.
    bool use_release_fence{true};
    // A copy outstanding this long: the copy queue is taken as stuck, its
    // dependants are released and masks are off.
    std::uint32_t stall_milliseconds{1000};
    // DCS Control (0040): and back on once the copy queue has run everything
    // queued before the stall (a DCS frame of over a second, a mission load,
    // is no reason to lose masks, depth and MVs for the session), but not
    // before this long after the stall, doubled for each stall after the
    // first (at most kMaximumStallRecoveryMilliseconds), so a queue that keeps
    // stalling does not flap. A removed device, or a fence signal that
    // failed, is off for the session.
    std::uint32_t stall_recovery_milliseconds{1000};
    static constexpr std::uint32_t kMaximumStallRecoveryMilliseconds = 60000;
    // Minimum interval between two presence-change log lines.
    std::uint32_t log_interval_milliseconds{1000};
    // Private copies kept.
    std::uint32_t ring_size{6};
    // The reader heartbeat's store interval (the producer idles after 2 s
    // without one).
    std::uint32_t heartbeat_store_milliseconds{250};
    // DCS Control (0035): [ofxr] cockpit_depth. Also read the cockpit depth
    // companion (Local\DcsVrCockpitDepth_v1, the same suffix), opened only
    // once the mask's block is, and store its reader heartbeat beside the
    // mask's (the producer writes depth only while both are fresh).
    bool cockpit_depth{false};
    // DCS Control (0036): [ofxr] dcs_motion. Also read DCS's motion vectors
    // (Local\DcsVrMotion_v1, the same suffix), opened only once the mask's
    // block is, with a reader heartbeat of its own (the producer copies MVs
    // only while it and the mask's are fresh).
    bool dcs_motion{false};
    // DCS Control (0128): [ofxr] dcs_motion_focus (with dcs_motion). Also take
    // the focus views' MVs and the per-pixel depth plane where the producer
    // publishes them (contract revision 4): D3D12CockpitMaskFrame::
    // motion_focus_views, motion_depth_texture. Off: exactly as before.
    bool dcs_motion_focus{false};
    // DCS Control (0049): [ofxr] hud_symbology. Also read the HUD / helmet
    // symbology (Local\DcsVrSymbology_v1, the same suffix), opened only once
    // the mask's block is, with a reader heartbeat of its own (the producer
    // writes it only while it and the mask's are fresh).
    bool hud_symbology{false};
    // Foveated layers ([ofxr] foveated_layers): also import the focus views'
    // mask texels (the producer's views 2 and 3, where it exports them) and
    // their depth: D3D12CockpitMaskFrame::focus_views, focus_depth_views. The
    // one copy per frame covers their rects as well. Off: the periphery
    // views' texels alone, exactly as before.
    bool focus_views{false};
    // DCS Control (0041): tests only. Makes one step of every copy fail as
    // it would on a broken device (the list's Reset, its Close, the queue's
    // Wait, the copy fence's Signal after the copy is queued), and is called
    // after a block's handles opened, before the header is read again (0
    // mask, 1 depth, 2 motion; DCS Control (0049): 3 symbology).
    static constexpr std::uint32_t kTestFailListReset = 1;
    static constexpr std::uint32_t kTestFailListClose = 2;
    static constexpr std::uint32_t kTestFailQueueWait = 3;
    static constexpr std::uint32_t kTestFailCopySignal = 4;
    std::uint32_t test_copy_failure{0};
    std::function<void(int)> test_before_open_recheck;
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

    // DCS Control (0043): drops the retired sets (the producer's textures of
    // a generation or header no longer used) whose copies have completed.
    // A fence read alone: never waits. Called on every xrEndFrame, frame
    // generation on or off: acquire() drops them too, but runs only while
    // generation does.
    void drop_idle() noexcept;

    [[nodiscard]] CockpitMaskConsumerStats stats() const noexcept;

    // Tests (DCS Control 0214): the copy timer's pairs recorded or armed and
    // not yet harvested or cancelled (0 without a timer).
    [[nodiscard]] std::uint32_t test_copy_timer_pairs() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace xrfg
