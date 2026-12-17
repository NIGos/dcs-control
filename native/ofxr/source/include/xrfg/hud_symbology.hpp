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
//
// DCS Control (0055): the removal is done in place. The pack, the flow and
// the composition read the real frames' history (D3D12SwapchainHistory: the
// synthesizer's private copies, or with history_in_place the game's shared
// textures, which no one else reads or writes while the pair holds them), so
// the pair takes P - D out of the history itself, inside each view's
// hud_pass_rect only, after copying the original pixels of that rectangle
// into a window-sized backup (two per synthesizer: the previous and the
// current frame). The removal reads P from the backup (SourceOffset). Once
// the compositions and the re-adds are recorded, the backup is copied back:
// the 0053 capture and the current output's copy read the true originals,
// and the history is bit for bit what it was before the pair. Inside the
// pair the history is exactly what 0049's full-size clean copy held, so every
// output is unchanged; outside the rectangles nothing is touched at all. If
// the NVIDIA pair fails after its pack ran, a restore list of its own puts
// the pixels back (no CPU wait). 0049's clean copies remain only where the
// history cannot be a render target, and for the tests' comparison
// (D3D12NvidiaOpticalFlowOptions::hud_full_clean_copies).
//
// DCS Control (0055), reading the live data (cockpit_mask result=20, the
// re-add): the layer submits every synthetic with the CURRENT real frame's
// views (submit_pair's target views are the current frame's source views,
// pose and FOV), and the runtime's own reprojection carries it to the head
// pose at its display time. So the composition targets the current frame's
// camera: its camera mapping from the current frame is the identity, from
// the previous frame the previous-to-current head rotation. The re-add from
// the current frame (k/N >= 0.5) therefore puts the symbology back exactly
// where it was, rotation or not, and under pure head yaw (the world at
// infinity, a still cockpit, no translation) the composed world equals the
// current frame as well: synthetic == current frame, by design. The head
// rotation to the synthetic's display time is the runtime's, not 0049's.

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

// Foveated layers, round 4 ([ofxr] foveated_layers with two projection
// layers): the image is ONE of Quad Views' views, not their composition. The
// periphery layer's image is the eye's periphery view (eye), the focus
// layer's its focus view (2 + eye), each 1:1 over its own image; the edge
// blend is the runtime's (the focus layer's alpha), so none is modelled: the
// layer's view goes in HudEyeInput::periphery (the slot that is read 1:1 over
// the image), the focus slot is absent and its rectangle lies outside the
// image, where focus_weight is 0. Nothing in the passes or the shader changes
// for it. `focus_layer`: the image is the focus layer's.
[[nodiscard]] HudEyeInput hud_layer_eye_input(
    const D3D12HudSymbology& symbology, std::uint32_t eye, bool focus_layer) noexcept;
// Whether that layer's image of eye `eye` has symbology to take out: its own
// view present (the focus layout is not needed: nothing is composed).
[[nodiscard]] bool hud_layer_eye_present(
    const D3D12HudSymbology& symbology, std::uint32_t eye, bool focus_layer) noexcept;
// The focus rectangle hud_layer_eye_input gives: outside every image.
inline constexpr std::array<float, 4> kHudLayerNoFocusRect{2.0F, 2.0F, 3.0F, 3.0F};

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
    // Foveated layers, round 4 (false: as before, the helmet symbology at the
    // same pixel): the helmet symbology, head-locked, is read where the
    // target pixel's own tangent lies in the source frame's field of view
    // (no rotation): for a focus layer whose field of view moved between the
    // source frame and the target. Needs the tangents above; used with or
    // without `enabled`.
    bool helmet_by_tangents{};
    // DCS Control (0230): the helmet symbology head-locked on the headset
    // (xrfg/helmet_head_lock.hpp, GitHub #64). The synthetic goes to the
    // runtime with the current real frame's pose, and the runtime's
    // reprojection carries it to the head pose at the synthetic's own display
    // time: that moved 0049's "where it was" with the world. With this, a
    // target pixel's direction is turned by `helmet_to_source` (the target
    // camera into the eye's camera at the display time: conj(display) *
    // target) and the helmet symbology read where that direction lies in the
    // source frame's tangents, so the reprojection puts it back where it was
    // in its own frame. Needs the tangents above; takes the place of
    // `helmet_by_tangents` (identity: the same mapping).
    bool helmet_rotate{};
    bool omit_helmet{}; // 0242, synthetic outputs only
    std::array<float, 4> helmet_to_source{0.0F, 0.0F, 0.0F, 1.0F};
};

// The shader's mapping on the CPU: the source frame's eye uv showing target
// eye uv (u, v) (0..1, v down); false behind the source camera.
[[nodiscard]] bool hud_rotate_uv(const HudRotation& rotation, float u, float v, float& source_u,
    float& source_v) noexcept;
// DCS Control (0230): the helmet part's mapping on the CPU (helmet_to_source
// through the same tangents); false behind the source camera.
[[nodiscard]] bool hud_helmet_rotate_uv(const HudRotation& rotation, float u, float v, float& source_u,
    float& source_v) noexcept;

// The pixels a pass needs to touch: the eye image's pixels the present views'
// windows map to (with a re-add's `rotation`, also where the collimated
// symbology lands, and with helmet_rotate where the helmet symbology does:
// DCS Control (0230)), two pixels around, inside `image`. right <= left: none.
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
    // DCS Control (0055): `source_x` / `source_y` / `source_slice`: where the
    // source holds the image's pixel (0, 0) and the slice it is in, for a
    // window-sized backup of the pixels (the removal in place: `clean` is the
    // frame itself); kHudSourceSameSlice: `slice`.
    static constexpr std::uint32_t kHudSourceSameSlice = 0xffffffffU;
    [[nodiscard]] bool record_removal(ID3D12GraphicsCommandList* list, std::uint32_t slot, std::uint32_t call,
        ID3D12Resource* source, ID3D12Resource* clean, DXGI_FORMAT srgb_format, std::uint32_t slice,
        const HudImageRect& image, const HudEyeInput& eye, ID3D12Resource* emission, ID3D12Resource* classes,
        std::int32_t source_x = 0, std::int32_t source_y = 0,
        std::uint32_t source_slice = kHudSourceSameSlice) noexcept;

    // The frame's symbology into slice `slice` of `destination` (the
    // synthetic): class 1 through `rotation` (when enabled), class 2 where it
    // was; added, or with `alpha_valid` re-composed over the clean copy
    // `clean_source` (the same frame's, slice `slice`).
    // DCS Control (0230): `helmet_rotated` (optional) says whether the
    // helmet rotation was drawn (asked for, valid and the pass not empty).
    [[nodiscard]] bool record_readd(ID3D12GraphicsCommandList* list, std::uint32_t slot, std::uint32_t call,
        ID3D12Resource* destination, DXGI_FORMAT srgb_format, std::uint32_t slice, const HudImageRect& image,
        const HudEyeInput& eye, ID3D12Resource* emission, ID3D12Resource* classes,
        ID3D12Resource* clean_source, const HudRotation& rotation, bool alpha_valid,
        bool* helmet_rotated = nullptr) noexcept;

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
// DCS Control (0055): the first live sets were taken while the mission was
// loading (a centred square, display time 0). A pair whose current frame has
// no mask frame or display time 0 is never captured; the square is used only
// once no block was found for kHudCaptureFallbackAfterMs since the session's
// first capture wanted one (D3D12HudCaptureOptions::fallback_after_ms), and
// never once a block was seen (it is then skipped while the block is away).
inline constexpr std::uint32_t kHudCaptureFallbackAfterMs = 10000;
// Whether a capture with no window of its own may use the square: `block_seen`
// the session has seen a block, `waiting_since_ms` when it first wanted one
// (0: not yet; set to `now_ms` here).
[[nodiscard]] bool hud_capture_fallback_allowed(
    bool block_seen, std::uint64_t& waiting_since_ms, std::uint64_t now_ms, std::uint32_t after_ms) noexcept;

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
    // DCS Control (0055): the removal in place: a synthesizer's window-sized
    // backup of a real frame's original pixels under its views' pass
    // rectangles (two per synthesizer, an array slice per view); made again,
    // larger, when the windows outgrow it (each logged; the owner's total
    // counts the live ones). clean_copy then appears only where the history
    // cannot be a render target.
    clean_window = 7,
};

// DCS Control (0055): a backup's side for a pass rectangle of `needed`
// pixels: rounded up to kHudCleanWindowGranularity, at most `limit` (the
// image's), so a window that moves a little does not make it again.
inline constexpr std::uint32_t kHudCleanWindowGranularity = 64;
[[nodiscard]] std::uint32_t hud_clean_window_side(std::uint32_t needed, std::uint32_t limit) noexcept;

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

// DCS Control (0055): for the tests, every result=22 record a synthesizer
// logs is also handed to this function (null: none, the default).
using HudAllocationObserver = void (*)(const HudAllocationRecord& record);
void set_hud_allocation_observer(HudAllocationObserver observer) noexcept;
void notify_hud_allocation(const HudAllocationRecord& record) noexcept;

// DCS Control (0056): the removal in place's restores in the flight log
// (cockpit_mask result=24, xrfg/bridge_flight_logger.hpp), per synthesizer.
inline constexpr std::int64_t kHudRestoreResult = 24;
inline constexpr std::uint64_t kHudRestoreSummaryMs = 10000;
enum class HudRestoreRecordKind : std::uint32_t {
    summary = 1, // every 10 s, and when the synthesizer goes idle
    lost = 2,    // at once: a cleaned history whose restore did not run
    path = 3,    // once per path and reason: in place or 0049's full copies
};
enum class HudRestoreLoss : std::uint32_t {
    none = 0,
    not_recorded = 1,    // the pair's list holds no copy-back for a cleaned frame
    list_missing = 2,    // NVIDIA: failed after the pack, its restore list gone
    no_restore_list = 3, // failed after the pack, no restore list recorded
    // DCS Control (0063): the pair's copy-back could not be recorded after
    // its removal, so the pair was not submitted at all (a hard error, the
    // frame passes through): the history kept its HUD. Not counted as lost.
    pair_dropped = 4,
};
enum class HudCleanPath : std::uint32_t {
    in_place = 1,
    full_copies = 2,
};
enum class HudCleanPathReason : std::uint32_t {
    none = 0,                  // in place
    full_copies_asked = 1,     // [ofxr] hud_full_clean_copies
    previous_not_drawable = 2, // the previous frame's history is no render target
    current_not_drawable = 3,  // the current frame's
};
struct HudRestoreCounts {
    std::uint64_t pairs{};            // removals in place that reached the GPU
    std::uint64_t restored{};         // put back after the pair
    std::uint64_t failure_restored{}; // put back by the NVIDIA restore list
    std::uint64_t lost{};             // not put back (record 2 each)
    std::uint64_t full_copy_pairs{};  // cleaned with 0049's full-size copies
    std::uint64_t seconds{};          // the time counted
    [[nodiscard]] bool any() const noexcept {
        return pairs != 0 || restored != 0 || failure_restored != 0 || lost != 0 || full_copy_pairs != 0;
    }
};
struct HudRestoreRecord {
    HudRestoreRecordKind kind{};
    std::uint32_t owner{};
    HudRestoreCounts counts{};      // summary
    HudRestoreLoss loss{};          // lost
    std::uint64_t losses{};         // lost: this session's, with this one
    std::uint32_t slot{};           // lost: the work slot
    std::uint32_t previous_views{}; // lost: views cleaned in the previous frame
    std::uint32_t current_views{};  // lost: in the current one
    HudCleanPath path{};            // path
    HudCleanPathReason reason{};    // path
};
struct HudRestoreFields {
    std::uint64_t a{};
    std::uint64_t b{};
    std::uint64_t c{};
};
[[nodiscard]] HudRestoreFields hud_restore_fields(const HudRestoreRecord& record) noexcept;
[[nodiscard]] HudRestoreRecord hud_restore_from_fields(const HudRestoreFields& fields) noexcept;
// For the tests: every result=24 record is also handed to this function
// (null: none, the default), and a removal's restore can be dropped from the
// pair's list (record 2's reason 1; false: never, the default).
using HudRestoreObserver = void (*)(const HudRestoreFields& fields);
void set_hud_restore_observer(HudRestoreObserver observer) noexcept;
void notify_hud_restore(const HudRestoreFields& fields) noexcept;
void set_hud_restore_drop_for_tests(bool drop) noexcept;
[[nodiscard]] bool hud_restore_drop_for_tests() noexcept;

}  // namespace xrfg
