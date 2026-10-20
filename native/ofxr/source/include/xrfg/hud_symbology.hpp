#pragma once

// DCS Control (0049): the HUD / helmet symbology in frame generation, [ofxr]
// hud_symbology (R89 v1, contract xrfg/dcsvr_symbology.h). DCS Control's
// engine module publishes, per real frame and HMD view, the linear delta its
// collimated (HUD, gunsight: class 1) and helmet (class 2) symbology added to
// the view, in a window of the view (CockpitMaskConsumer copies it with the
// frame's mask: D3D12CockpitMaskFrame::hud_symbology). The synthesis
//  - takes it out of both real frames before the flow and the composition
//    (a clean copy of each frame: P - D in the windows), so the flow never
//    follows a symbol and the composition never smears one;
//  - composes the synthetic from the clean frames as before;
//  - puts the symbology of the real frame nearest in time back into the
//    synthetic (k/N < 0.5 the older frame, else the newer; never a
//    cross-fade): collimated symbology carried by the head rotation between
//    that frame and the synthetic's camera at infinity, helmet symbology where
//    it was.
// The real frames themselves (the current output's copy) are never changed.
// These are the passes that do it, and the math they share with the tests.

#include "xrfg/cockpit_mask.hpp"

#include <d3d12.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string> // DCS Control (0053)

namespace xrfg {

// Consumer rule 3: the synthetic at `fraction` between the previous real
// frame (0) and the current one (1) is given the current frame's symbology
// from half way on, the previous frame's before.
[[nodiscard]] constexpr bool hud_readd_from_current(float fraction) noexcept {
    return !(fraction < 0.5F);
}

// One eye of one frame as the passes read it: its periphery view (eye) and
// its focus view (2 + eye), where the focus sits in the eye image, and Quad
// Views' edge blend.
struct HudEyeInput {
    D3D12HudSymbologyView periphery{};
    D3D12HudSymbologyView focus{};
    std::array<float, 4> focus_rect{};
    float focus_smoothing{};
    float focus_shape{};
};

[[nodiscard]] HudEyeInput hud_eye_input(const D3D12HudSymbology& symbology, std::uint32_t eye) noexcept;

// The eye image's rectangle in its texture, in pixels.
struct HudImageRect {
    std::uint32_t x{};
    std::uint32_t y{};
    std::uint32_t width{};
    std::uint32_t height{};
};

// The collimated symbology's move: a target pixel's direction (its tangent
// on the target's z = -1 plane) turned by target_to_source (x y z w) into the
// source frame's camera, whose tangents give its pixel. As the composition's
// own camera mapping (make_camera_mapping), rotation only: collimated
// symbology is at infinity.
struct HudRotation {
    bool enabled{};
    std::array<float, 4> target_to_source{0.0F, 0.0F, 0.0F, 1.0F};
    std::array<float, 4> target_tangents{};
    std::array<float, 4> source_tangents{};
};

// The shader's mapping on the CPU: the source frame's eye uv showing target
// eye uv (u, v) (0..1, v down); false behind the source camera.
[[nodiscard]] bool hud_rotate_uv(const HudRotation& rotation, float u, float v, float& source_u,
    float& source_v) noexcept;

// The pixels a pass needs to touch: the eye image's pixels the present views'
// windows map to (with a re-add's `rotation`, also where the collimated
// symbology lands), two pixels around, inside `image`. right <= left: none.
[[nodiscard]] D3D12_RECT hud_pass_rect(
    const HudEyeInput& eye, const HudImageRect& image, const HudRotation* rotation = nullptr) noexcept;

// The sRGB format of an 8-bit RGBA / BGRA family (UNKNOWN for any other),
// whether a resource of `resource_format` takes a view of it (its TYPELESS
// format, or the sRGB format itself), and the family's TYPELESS format.
[[nodiscard]] DXGI_FORMAT hud_srgb_format(DXGI_FORMAT format) noexcept;
[[nodiscard]] bool hud_srgb_viewable(DXGI_FORMAT resource_format, DXGI_FORMAT srgb_format) noexcept;
[[nodiscard]] DXGI_FORMAT hud_typeless_format(DXGI_FORMAT format) noexcept;

// The passes (hud_symbology.hlsl). Descriptors live in heaps of their own, a
// region per (work slot, call), so a slot's are rewritten only when the slot
// is reused (its work completed). Each record_* sets its own descriptor heap,
// root signature, pipeline, viewport and scissor: the caller sets its own
// again afterwards. Resource states are the caller's: `source` / `clean_source`
// readable by the pixel shader, the target a render target, the frame's
// symbology copies readable (they rest in COMMON and are promoted).
class D3D12HudSymbologyPasses final {
public:
    static constexpr std::uint32_t kCallsPerSlot = 8;

    D3D12HudSymbologyPasses() noexcept;
    ~D3D12HudSymbologyPasses();
    D3D12HudSymbologyPasses(const D3D12HudSymbologyPasses&) = delete;
    D3D12HudSymbologyPasses& operator=(const D3D12HudSymbologyPasses&) = delete;

    [[nodiscard]] HRESULT initialize(ID3D12Device* device, std::uint32_t slots) noexcept;

    // P - D (P `source`'s slice `slice`, D the eye's composed delta of
    // classes 1 and 2) into slice `slice` of `clean`, which already holds a
    // copy of `source`; only where D is not 0, only over hud_pass_rect.
    [[nodiscard]] bool record_removal(ID3D12GraphicsCommandList* list, std::uint32_t slot, std::uint32_t call,
        ID3D12Resource* source, ID3D12Resource* clean, DXGI_FORMAT srgb_format, std::uint32_t slice,
        const HudImageRect& image, const HudEyeInput& eye, ID3D12Resource* emission,
        ID3D12Resource* classes) noexcept;

    // The frame's symbology into slice `slice` of `destination` (the
    // synthetic): class 1 through `rotation` (when enabled), class 2 where it
    // was; added, or with `alpha_valid` re-composed over the clean copy
    // `clean_source` (the same frame's, slice `slice`).
    [[nodiscard]] bool record_readd(ID3D12GraphicsCommandList* list, std::uint32_t slot, std::uint32_t call,
        ID3D12Resource* destination, DXGI_FORMAT srgb_format, std::uint32_t slice, const HudImageRect& image,
        const HudEyeInput& eye, ID3D12Resource* emission, ID3D12Resource* classes,
        ID3D12Resource* clean_source, const HudRotation& rotation, bool alpha_valid) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// DCS Control (0053): `[diagnostics] hud_capture=N`, a developer's diagnostic
// (D3D12HudCaptureOptions): the region of a stereo eye image a HUD capture
// reads back, and where it came from. It is 0049's own: the eye's symbology
// windows (periphery 1:1, focus through focus_rect) as hud_pass_rect maps
// them without a rotation (2 pixels around), the union over the frames that
// carry it; read from the frame's symbology (hud_symbology on) or, without
// it, from the block's header alone (HudSymbologyWindowReader: no texture
// opened, no heartbeat stored); with no block a centred square.
enum class HudCaptureSource : std::uint32_t {
    pair = 0,         // the pair's own frames' symbology (0049, hud_symbology on)
    block_frame = 1,  // the block's slot of the current frame (read only)
    block_newest = 2, // the block's newest slot with a layout (none of this frame)
    fallback = 3,     // no block: a centred kHudCaptureFallbackSide square
};
inline constexpr std::uint32_t kHudCaptureFallbackSide = 1024;

// Eye `eye`'s region in its eye image (width x height, eye pixels from its
// top left); false where that eye has nothing present (or no focus layout).
[[nodiscard]] bool hud_capture_eye_region(const D3D12HudSymbology& symbology, std::uint32_t eye,
    std::uint32_t width, std::uint32_t height, HudImageRect& region) noexcept;
// The fallback: a centred side x side square, clamped to the image.
[[nodiscard]] HudImageRect hud_capture_fallback_region(
    std::uint32_t width, std::uint32_t height, std::uint32_t side = kHudCaptureFallbackSide) noexcept;
// The smallest rectangle holding both (an empty one is ignored).
[[nodiscard]] HudImageRect hud_capture_union(const HudImageRect& a, const HudImageRect& b) noexcept;
// The symbology of slot `slot` of a symbology header (dcsvr_symbology::Header,
// read with its seqlock): the views present by consumer rule 1 and 0049's own
// checks, the eyes' focus rects; nothing else is read. False: no view and no
// eye usable.
[[nodiscard]] bool hud_symbology_from_header(const void* header, int slot, D3D12HudSymbology& symbology) noexcept;
// Local\DcsVrSymbology_v1 with the suffix in DCSVR_PERCEPTION_SHM_SUFFIX (as
// CockpitMaskConsumer's suffix_from_environment).
[[nodiscard]] std::wstring hud_symbology_block_name_from_environment();

// DCS Control (0053): the symbology block's windows, read only: the mapping
// opened FILE_MAP_READ (looked for at most once a second while missing), the
// header copied with the same seqlock read 0049 uses, never a heartbeat.
class HudSymbologyWindowReader final {
public:
    explicit HudSymbologyWindowReader(std::wstring name) noexcept;
    ~HudSymbologyWindowReader();
    HudSymbologyWindowReader(const HudSymbologyWindowReader&) = delete;
    HudSymbologyWindowReader& operator=(const HudSymbologyWindowReader&) = delete;

    struct Result {
        // false: no block, a header that is not this process's active one,
        // or no slot with a focus layout; the caller falls back.
        bool block{};
        HudCaptureSource source{HudCaptureSource::fallback};
        std::uint64_t seq{};
        std::uint32_t generation{};
        D3D12HudSymbology symbology{};
    };
    // The slot of `display_time` (XrTime; 0 unknown), else the newest slot
    // with a focus layout.
    [[nodiscard]] Result read(std::int64_t display_time) noexcept;

private:
    std::wstring name_;
    void* mapping_{};
    const void* view_{};
    std::uint64_t next_open_ms_{};
};

// DCS Control (0054): the coverage alpha of a re-add, pair-wide and latched.
// The first live run (R96) saw the producer's alpha_valid (each frame's
// emission_flags::alpha_valid, D3D12HudSymbology::alpha_valid) flip 44 times
// under yaw. A view is re-composed with coverage only when BOTH frames of the
// pair have it valid; once the view has seen it go from valid to invalid
// within a symbology generation it stays additive for the rest of that
// generation (latched; a new generation starts over). Between the two the
// synthetic differs by the composite's own a (C - W'), so the latch keeps
// that step to one per generation instead of one per flip.
class HudAlphaLatch final {
public:
    static constexpr std::uint32_t kViews = 8;
    struct Decision {
        bool alpha{};       // re-compose this pair's view with coverage
        bool latched_now{}; // this pair latched the view (logged once: cockpit_mask result=23)
    };
    // View `view` (the eye of the stereo image) of a pair whose current
    // frame has symbology generation `generation`: the previous and current
    // frames' alpha_valid. Call once per pair and view, in pair order.
    [[nodiscard]] Decision decide(
        std::uint32_t generation, std::uint32_t view, bool previous_valid, bool current_valid) noexcept;
    [[nodiscard]] bool latched(std::uint32_t view) const noexcept {
        return view < kViews && latched_[view];
    }
    [[nodiscard]] std::uint32_t generation() const noexcept {
        return generation_;
    }

private:
    bool started_{};
    std::uint32_t generation_{};
    // The newer frame of the view's last pair: 0 none yet, 1 invalid, 2 valid.
    std::array<std::uint8_t, kViews> last_{};
    std::array<bool, kViews> latched_{};
};

// DCS Control (0054): the HUD symbology's GPU allocations, each logged once
// when it is made (cockpit_mask result=22, the live run's VRAM accounting).
enum class HudAllocationKind : std::uint32_t {
    clean_copy = 1,           // a synthesizer's real frame with its symbology taken out (two per synthesizer)
    symbology_copy = 2,       // the consumer's private copy of a frame's emission atlas (RGBA16F)
    symbology_class_copy = 3, // and of its class atlas (R8_UINT)
    producer_atlas = 4,       // a producer's emission atlas opened (an NT handle import, its size counted)
    producer_class_atlas = 5, // a producer's class atlas opened
    capture_readback = 6,     // 0053's developer capture read-back (a readback heap: not dedicated VRAM)
};

// Who holds an allocation: the consumer (the session's), or synthesizer n
// (one per swapchain, numbered from 1 in the order they first make one).
inline constexpr std::uint32_t kHudAllocationOwnerConsumer = 0;

struct HudAllocation {
    HudAllocationKind kind{};
    DXGI_FORMAT format{};
    std::uint32_t width{};
    std::uint32_t height{};
    std::uint32_t array_size{1};
    // How many of this kind the owner holds with this one.
    std::uint32_t count{};
    std::uint32_t owner{};
    // This one's size in bytes (GetResourceAllocationInfo).
    std::uint64_t bytes{};
};

// result=22's fields: a= kind (0-7), DXGI format (8-15), count (16-31),
// array size (32-47), owner (48-55); b= width (0-31), height (32-63); c= this
// one's bytes (0-39) and the owner's HUD bytes with it, MiB (40-63).
struct HudAllocationRecord {
    std::uint64_t a{};
    std::uint64_t b{};
    std::uint64_t c{};
};
[[nodiscard]] HudAllocationRecord hud_allocation_record(
    const HudAllocation& allocation, std::uint64_t owner_total_bytes) noexcept;
[[nodiscard]] HudAllocation hud_allocation_from_record(
    const HudAllocationRecord& record, std::uint64_t* owner_total_mib = nullptr) noexcept;
// A texture's size: the device's (GetResourceAllocationInfo) when given one,
// else bytes per texel x texels, rounded up to 64 KiB.
[[nodiscard]] std::uint64_t hud_texture_bytes(ID3D12Device* device, std::uint32_t width, std::uint32_t height,
    std::uint32_t array_size, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) noexcept;

}  // namespace xrfg
