#pragma once

// DCS Control (0099): foveated single layer (`[ofxr] foveated_single_layer`).
// Composes a frame's periphery and focus projection layers into one image per
// eye (src/d3d12/foveated_compose.hlsl says how), on the queue the runtime
// orders its swapchain images against, so the frame goes to the runtime as one
// opaque projection layer. The caller owns every resource it names and keeps
// them alive until the queue has run the work.

#include <d3d12.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>

#include "xrfg/edge_rim.hpp"

namespace xrfg {

// One source view: a slice of a texture (array or not), the sub-image the view
// shows, its field of view as tangents and its orientation.
struct D3D12FoveatedComposeSource {
    ID3D12Resource* resource{};
    std::uint32_t array_slice{};
    std::int32_t x{};
    std::int32_t y{};
    std::uint32_t width{};
    std::uint32_t height{};
    // tan(angleLeft), tan(angleRight), tan(angleUp), tan(angleDown).
    std::array<float, 4> tangents{};
    // x, y, z, w of the view's orientation (XrQuaternionf).
    std::array<float, 4> orientation{0.0F, 0.0F, 0.0F, 1.0F};
    // DCS Control (0271): the state the resource is in before and after: one
    // frame's sources need not rest alike.
    D3D12_RESOURCE_STATES state{D3D12_RESOURCE_STATE_RENDER_TARGET};
};

enum class D3D12FoveatedFocusAlpha : std::uint32_t {
    opaque = 0,          // no SOURCE_ALPHA: the focus colour inside its field of view
    unpremultiplied = 1, // SOURCE_ALPHA | UNPREMULTIPLIED: f * a + p * (1 - a)
    premultiplied = 2,   // SOURCE_ALPHA: f + p * (1 - a)
};

// One eye: the output slice `target_slice` covers the periphery view's field
// of view (its pose).
struct D3D12FoveatedComposeView {
    D3D12FoveatedComposeSource periphery;
    D3D12FoveatedComposeSource focus;
    D3D12FoveatedFocusAlpha alpha{D3D12FoveatedFocusAlpha::unpremultiplied};
    std::uint32_t target_slice{};
    edge_rim::Pixels rim{}; // the soft edge of "Fast head-turn compensation": the picture starts at the target's pixel rim.left (prepare_rim first)
};

struct D3D12FoveatedComposeTarget { // width and height of the picture; the resource is wider by a view's rim
    ID3D12Resource* resource{};
    std::uint32_t width{};
    std::uint32_t height{};
};

// The composition's GPU time, from timestamps on the queue, once the queue has
// run it (consume_gpu_timing).
struct D3D12FoveatedComposeTiming {
    std::uint64_t microseconds{};
    std::uint64_t sequence{};
};

// Root constants: the cbuffer of foveated_compose.hlsl, 40 32-bit values.
struct D3D12FoveatedComposeConstants {
    float periphery_rect[4];
    float periphery_clamp[4];
    float focus_rect[4];
    float focus_clamp[4];
    float output_tan[4];
    float focus_tan[4];
    float rotation0[4];
    float rotation1[4];
    float rotation2[4];
    std::uint32_t modes[4];
};
static_assert(sizeof(D3D12FoveatedComposeConstants) == 160);

// How a texture is viewed by the pass: the view format and whether the pass
// converts (a typeless R8G8B8A8 texture: the UNORM view of the stored bytes; a
// typed sRGB one: its own view, encoded / decoded in the shader).
struct D3D12FoveatedViewFormat {
    DXGI_FORMAT format{DXGI_FORMAT_UNKNOWN};
    bool srgb_typed{};
};
[[nodiscard]] D3D12FoveatedViewFormat foveated_view_format(DXGI_FORMAT resource_format) noexcept;

// The constants for one eye (exposed for the tests): `source_width` /
// `source_height` are the textures' full sizes.
[[nodiscard]] D3D12FoveatedComposeConstants make_foveated_compose_constants(
    const D3D12FoveatedComposeView& view,
    std::uint32_t periphery_texture_width,
    std::uint32_t periphery_texture_height,
    std::uint32_t focus_texture_width,
    std::uint32_t focus_texture_height,
    bool periphery_encode,
    bool focus_encode,
    bool output_decode) noexcept;

class D3D12FoveatedComposer final {
public:
    D3D12FoveatedComposer();
    ~D3D12FoveatedComposer();
    D3D12FoveatedComposer(const D3D12FoveatedComposer&) = delete;
    D3D12FoveatedComposer& operator=(const D3D12FoveatedComposer&) = delete;

    [[nodiscard]] HRESULT initialize(ID3D12Device* device) noexcept;

    // Records and executes the composition of `views` into `target` on
    // `queue`. Every source is in its own `state` before and after (a runtime's
    // colour swapchain image: RENDER_TARGET), the target in RENDER_TARGET.
    // Nothing waits on the CPU unless every recording slot is still in flight.
    [[nodiscard]] HRESULT compose(
        ID3D12CommandQueue* queue,
        const D3D12FoveatedComposeTarget& target,
        std::span<const D3D12FoveatedComposeView> views) noexcept;

    // What painting a rim needs, for targets of this resource format. Not made before somebody wants one.
    [[nodiscard]] HRESULT prepare_rim(DXGI_FORMAT target) noexcept;

    // S_OK and a timing for each composition the queue has finished, in order;
    // S_FALSE when none is waiting.
    [[nodiscard]] HRESULT consume_gpu_timing(D3D12FoveatedComposeTiming* timing) noexcept;

    // Blocks until every composition recorded so far has run (tests, teardown).
    [[nodiscard]] HRESULT wait_idle() noexcept;

private:
    struct Impl;
    std::mutex mutex_;
    std::unique_ptr<Impl> impl_;
};

// DCS Control (0103): one side of the composed image when the runtime gives no
// recommended view size: the periphery's span (a difference of tangents) at the
// focus layer's pixel density, times `scale`, never smaller than the periphery
// image (nor 16), at most 8192. A span that is not finite (a field of view that
// is not) counts as none: the periphery image's own size, never a NaN reaching
// std::clamp and std::lround.
[[nodiscard]] inline std::uint32_t foveated_composed_side(double periphery_span, double focus_span,
    std::int32_t focus_pixels, std::int32_t periphery_pixels, double scale) noexcept {
    const double low = static_cast<double>(std::clamp(periphery_pixels, 16, 8192));
    double pixels = std::isfinite(periphery_span) && std::isfinite(focus_span) && focus_span > 1.0e-6
        ? periphery_span / focus_span * focus_pixels * scale
        : 0.0;
    if (!std::isfinite(pixels)) pixels = 0.0;
    return static_cast<std::uint32_t>(std::lround(std::clamp(pixels, low, 8192.0)));
}

// DCS Control (0099): a side of the composed image from the runtime's
// recommended one, at most what the runtime takes (0: it does not say).
[[nodiscard]] inline std::uint32_t foveated_scaled_side(std::uint32_t recommended, double scale, std::uint32_t most) noexcept {
    const double limit = std::max<double>(recommended, std::min(most == 0 ? 8192U : most, 8192U));
    return static_cast<std::uint32_t>(std::lround(std::clamp(recommended * scale, 16.0, std::max(limit, 16.0))));
}

// DCS Control (0287): the size of the composed images, one swapchain with a
// slice per eye: the larger eye's, per side. The eyes can differ (a horizontal
// lens offset or a field of view set per eye): the left eye's size alone gave a
// larger right eye fewer pixels than the runtime asks for.
struct FoveatedEyeSize {
    std::uint32_t width{}, height{};
};
[[nodiscard]] inline FoveatedEyeSize foveated_shared_size(std::span<const FoveatedEyeSize> eyes) noexcept {
    FoveatedEyeSize size;
    for (const FoveatedEyeSize& eye : eyes) {
        size.width = std::max(size.width, eye.width);
        size.height = std::max(size.height, eye.height);
    }
    return size;
}

} // namespace xrfg
