// DCS Control (0049): the HUD / helmet symbology's passes (see
// xrfg/hud_symbology.hpp and hud_symbology.hlsl).

#include "xrfg/hud_symbology.hpp"
#include "xrfg/dcsvr_symbology.h" // DCS Control (0053)

#include <windows.h>
#include <wrl/client.h>

#include "hud_fullscreen_vertex_shader.hpp"
#include "hud_readd_alpha_pixel_shader.hpp"
#include "hud_readd_pixel_shader.hpp"
#include "hud_remove_pixel_shader.hpp"

#include <algorithm>
#include <atomic> // DCS Control (0055)
#include <climits>
#include <cmath>
#include <cstring>
#include <mutex>
#include <utility>
#include <vector>

namespace xrfg {

using Microsoft::WRL::ComPtr;

namespace {

// hud_symbology.hlsl's HudParameters, 48 constants at b0 (DCS Control (0055): 40 before, 0230: 44).
struct HudConstants {
    std::array<float, 4> eye_rect{};
    std::array<std::uint32_t, 4> periphery_atlas{};
    std::array<std::uint32_t, 4> periphery_window{};
    std::array<std::uint32_t, 4> focus_atlas{};
    std::array<std::uint32_t, 4> focus_window{};
    std::array<float, 4> focus_rect{};
    std::array<float, 4> target_to_source{0.0F, 0.0F, 0.0F, 1.0F};
    std::array<float, 4> target_tangents{};
    std::array<float, 4> source_tangents{};
    float focus_smoothing{};
    float focus_shape{};
    std::uint32_t flags{};
    std::uint32_t slice{};
    // DCS Control (0055): where the source holds the image's pixel (0, 0),
    // and its slice (HudRemovePS; the image's own: 0, 0 and `slice`).
    std::array<std::int32_t, 2> source_offset{};
    std::uint32_t source_slice{};
    std::uint32_t source_padding{};
    // DCS Control (0230): the helmet symbology's rotation (kFlagHelmetRotate).
    std::array<float, 4> helmet_to_source{0.0F, 0.0F, 0.0F, 1.0F};
};
static_assert(sizeof(HudConstants) == 48U * 4U, "HudParameters is 48 constants"); // DCS Control (0055, 0230)
constexpr UINT kHudConstantCount = sizeof(HudConstants) / 4U;
constexpr std::uint32_t kFlagPeriphery = 1U;
constexpr std::uint32_t kFlagFocus = 2U;
constexpr std::uint32_t kFlagRotate = 4U;
constexpr std::uint32_t kFlagNegative = 8U;
constexpr std::uint32_t kFlagAlpha = 16U;
// Foveated layers, round 4: the helmet symbology by its tangents (HudRotation).
constexpr std::uint32_t kFlagHelmetTangents = 32U;
// DCS Control (0230): the helmet symbology through helmet_to_source (HudRotation).
constexpr std::uint32_t kFlagHelmetRotate = 64U;
constexpr UINT kDescriptorsPerCall = 3;
constexpr int kMarginPixels = 2;

[[nodiscard]] bool finite4(const std::array<float, 4>& values) noexcept {
    return std::isfinite(values[0]) && std::isfinite(values[1]) && std::isfinite(values[2]) &&
        std::isfinite(values[3]);
}

[[nodiscard]] std::array<float, 3> rotate(const std::array<float, 4>& q, const std::array<float, 3>& v) noexcept {
    // v + 2 * cross(q.xyz, cross(q.xyz, v) + w * v), as the shader.
    const std::array<float, 3> c1{q[1] * v[2] - q[2] * v[1] + q[3] * v[0], q[2] * v[0] - q[0] * v[2] + q[3] * v[1],
        q[0] * v[1] - q[1] * v[0] + q[3] * v[2]};
    return {v[0] + 2.0F * (q[1] * c1[2] - q[2] * c1[1]), v[1] + 2.0F * (q[2] * c1[0] - q[0] * c1[2]),
        v[2] + 2.0F * (q[0] * c1[1] - q[1] * c1[0])};
}

// Tangents (left, right, up, down) to uv and back.
[[nodiscard]] std::array<float, 2> uv_to_tangent(const std::array<float, 4>& t, float u, float v) noexcept {
    return {t[0] + (t[1] - t[0]) * u, t[2] + (t[3] - t[2]) * v};
}
[[nodiscard]] std::array<float, 2> tangent_to_uv(const std::array<float, 4>& t, float x, float y) noexcept {
    return {(x - t[0]) / (t[1] - t[0]), (t[2] - y) / (t[2] - t[3])};
}

// `from`'s uv into `to`'s through `q` (false behind).
[[nodiscard]] bool map_uv(const std::array<float, 4>& q, const std::array<float, 4>& from,
    const std::array<float, 4>& to, float u, float v, float& out_u, float& out_v) noexcept {
    const auto tangent = uv_to_tangent(from, u, v);
    const auto ray = rotate(q, {tangent[0], tangent[1], -1.0F});
    if (!(ray[2] < -1.0e-5F)) {
        return false;
    }
    const auto uv = tangent_to_uv(to, ray[0] / -ray[2], ray[1] / -ray[2]);
    out_u = uv[0];
    out_v = uv[1];
    return std::isfinite(out_u) && std::isfinite(out_v);
}

// The eye uv range a view's window covers: [u0, u1] x [v0, v1].
struct UvBox {
    float u0{1.0e9F};
    float v0{1.0e9F};
    float u1{-1.0e9F};
    float v1{-1.0e9F};
    void add(float u, float v) noexcept {
        u0 = std::min(u0, u);
        v0 = std::min(v0, v);
        u1 = std::max(u1, u);
        v1 = std::max(v1, v);
    }
    [[nodiscard]] bool empty() const noexcept { return !(u1 >= u0 && v1 >= v0); }
};

[[nodiscard]] UvBox windows_box(const HudEyeInput& eye) noexcept {
    UvBox box;
    const auto window = [](const D3D12HudSymbologyView& view, float& u0, float& v0, float& u1, float& v1) {
        const float width = static_cast<float>(std::max<std::uint32_t>(view.out_width, 1U));
        const float height = static_cast<float>(std::max<std::uint32_t>(view.out_height, 1U));
        u0 = static_cast<float>(view.window_x) / width;
        v0 = static_cast<float>(view.window_y) / height;
        u1 = static_cast<float>(view.window_x + view.window_width) / width;
        v1 = static_cast<float>(view.window_y + view.window_height) / height;
    };
    float u0 = 0.0F, v0 = 0.0F, u1 = 0.0F, v1 = 0.0F;
    if (eye.periphery.present) {
        window(eye.periphery, u0, v0, u1, v1);
        box.add(u0, v0);
        box.add(u1, v1);
    }
    if (eye.focus.present) {
        window(eye.focus, u0, v0, u1, v1);
        const auto& r = eye.focus_rect;
        box.add(r[0] + u0 * (r[2] - r[0]), r[1] + v0 * (r[3] - r[1]));
        box.add(r[0] + u1 * (r[2] - r[0]), r[1] + v1 * (r[3] - r[1]));
    }
    return box;
}

[[nodiscard]] HudConstants eye_constants(const HudEyeInput& eye, const HudImageRect& image, std::uint32_t slice) noexcept {
    HudConstants constants{};
    constants.eye_rect = {static_cast<float>(image.x), static_cast<float>(image.y),
        static_cast<float>(image.width), static_cast<float>(image.height)};
    const auto fill = [](const D3D12HudSymbologyView& view, std::array<std::uint32_t, 4>& atlas,
                          std::array<std::uint32_t, 4>& window) {
        atlas = {view.x, view.y, view.window_x, view.window_y};
        window = {view.window_width, view.window_height, view.out_width, view.out_height};
    };
    if (eye.periphery.present) {
        fill(eye.periphery, constants.periphery_atlas, constants.periphery_window);
        constants.flags |= kFlagPeriphery;
    }
    if (eye.focus.present) {
        fill(eye.focus, constants.focus_atlas, constants.focus_window);
        constants.flags |= kFlagFocus;
    }
    constants.focus_rect = eye.focus_rect;
    constants.focus_smoothing = eye.focus_smoothing;
    constants.focus_shape = eye.focus_shape;
    constants.slice = slice;
    constants.source_slice = slice; // DCS Control (0055)
    return constants;
}

}  // namespace

HudEyeInput hud_eye_input(const D3D12HudSymbology& symbology, std::uint32_t eye) noexcept {
    HudEyeInput input{};
    if (eye >= 2U) {
        return input;
    }
    input.periphery = symbology.views[eye];
    input.focus = symbology.views[2U + eye];
    input.focus_rect = symbology.eyes[eye].focus_rect;
    input.focus_smoothing = symbology.focus_smoothing;
    input.focus_shape = symbology.focus_shape;
    return input;
}

// Foveated layers, round 4.
HudEyeInput hud_layer_eye_input(const D3D12HudSymbology& symbology, std::uint32_t eye, bool focus_layer) noexcept {
    HudEyeInput input{};
    if (eye >= 2U) {
        return input;
    }
    input.periphery = symbology.views[focus_layer ? 2U + eye : eye];
    input.focus = {};
    input.focus_rect = kHudLayerNoFocusRect;
    input.focus_smoothing = 0.0F;
    input.focus_shape = 0.0F;
    return input;
}

bool hud_layer_eye_present(const D3D12HudSymbology& symbology, std::uint32_t eye, bool focus_layer) noexcept {
    return eye < 2U && symbology.views[focus_layer ? 2U + eye : eye].present;
}

bool hud_rotate_uv(const HudRotation& rotation, float u, float v, float& source_u, float& source_v) noexcept {
    return map_uv(rotation.target_to_source, rotation.target_tangents, rotation.source_tangents, u, v, source_u,
        source_v);
}

bool hud_helmet_rotate_uv(const HudRotation& rotation, float u, float v, float& source_u, float& source_v) noexcept {
    return map_uv(rotation.helmet_to_source, rotation.target_tangents, rotation.source_tangents, u, v, source_u,
        source_v);
}

D3D12_RECT hud_pass_rect(const HudEyeInput& eye, const HudImageRect& image, const HudRotation* rotation) noexcept {
    D3D12_RECT none{0, 0, 0, 0};
    UvBox box = windows_box(eye);
    if (box.empty() || !std::isfinite(box.u0) || !std::isfinite(box.v0) || !std::isfinite(box.u1) ||
        !std::isfinite(box.v1)) {
        return none;
    }
    if (rotation != nullptr && rotation->enabled) {
        // Where the collimated symbology lands: the box's corners carried from
        // the source frame into the target (the inverse rotation), added to
        // the box itself (the helmet symbology stays).
        const std::array<float, 4>& q = rotation->target_to_source;
        const std::array<float, 4> inverse{-q[0], -q[1], -q[2], q[3]};
        const UvBox source = box;
        for (int corner = 0; corner < 4; ++corner) {
            float u = 0.0F, v = 0.0F;
            if (!map_uv(inverse, rotation->source_tangents, rotation->target_tangents,
                    (corner & 1) != 0 ? source.u1 : source.u0, (corner & 2) != 0 ? source.v1 : source.v0, u, v)) {
                // Behind: the whole image.
                box.add(0.0F, 0.0F);
                box.add(1.0F, 1.0F);
                break;
            }
            box.add(u, v);
        }
    }
    if (rotation != nullptr && rotation->helmet_rotate) {
        // DCS Control (0230): where the helmet symbology lands when it is
        // carried by helmet_to_source (the inverse, from the source frame's
        // tangents into the target's).
        const std::array<float, 4>& q = rotation->helmet_to_source;
        const std::array<float, 4> inverse{-q[0], -q[1], -q[2], q[3]};
        const UvBox source = windows_box(eye);
        for (int corner = 0; corner < 4; ++corner) {
            float u = 0.0F, v = 0.0F;
            if (!map_uv(inverse, rotation->source_tangents, rotation->target_tangents,
                    (corner & 1) != 0 ? source.u1 : source.u0, (corner & 2) != 0 ? source.v1 : source.v0, u, v)) {
                box.add(0.0F, 0.0F);
                box.add(1.0F, 1.0F);
                break;
            }
            box.add(u, v);
        }
    } else if (rotation != nullptr && rotation->helmet_by_tangents) {
        // Foveated layers, round 4: where the helmet symbology lands when it
        // is carried by its tangents alone (the source frame's field of view
        // into the target's, no rotation).
        const std::array<float, 4> identity{0.0F, 0.0F, 0.0F, 1.0F};
        const UvBox source = windows_box(eye);
        for (int corner = 0; corner < 4; ++corner) {
            float u = 0.0F, v = 0.0F;
            if (map_uv(identity, rotation->source_tangents, rotation->target_tangents,
                    (corner & 1) != 0 ? source.u1 : source.u0, (corner & 2) != 0 ? source.v1 : source.v0, u, v)) {
                box.add(u, v);
            }
        }
    }
    const auto pixel = [](float uv, std::uint32_t offset, std::uint32_t extent, bool high) {
        const double value = static_cast<double>(offset) + static_cast<double>(uv) * extent;
        const double clamped = std::clamp(high ? std::ceil(value) + kMarginPixels : std::floor(value) - kMarginPixels,
            static_cast<double>(offset), static_cast<double>(offset) + extent);
        return static_cast<LONG>(clamped);
    };
    D3D12_RECT rect{pixel(box.u0, image.x, image.width, false), pixel(box.v0, image.y, image.height, false),
        pixel(box.u1, image.x, image.width, true), pixel(box.v1, image.y, image.height, true)};
    return rect.right > rect.left && rect.bottom > rect.top ? rect : none;
}

DXGI_FORMAT hud_srgb_format(DXGI_FORMAT format) noexcept {
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    default:
        return DXGI_FORMAT_UNKNOWN;
    }
}

DXGI_FORMAT hud_typeless_format(DXGI_FORMAT format) noexcept {
    switch (hud_srgb_format(format)) {
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        return DXGI_FORMAT_R8G8B8A8_TYPELESS;
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        return DXGI_FORMAT_B8G8R8A8_TYPELESS;
    default:
        return DXGI_FORMAT_UNKNOWN;
    }
}

bool hud_srgb_viewable(DXGI_FORMAT resource_format, DXGI_FORMAT srgb_format) noexcept {
    return srgb_format != DXGI_FORMAT_UNKNOWN &&
        (resource_format == srgb_format || resource_format == hud_typeless_format(srgb_format));
}

struct D3D12HudSymbologyPasses::Impl {
    struct Pipelines {
        DXGI_FORMAT format{DXGI_FORMAT_UNKNOWN};
        ComPtr<ID3D12PipelineState> remove;
        ComPtr<ID3D12PipelineState> add;
        ComPtr<ID3D12PipelineState> subtract;
        ComPtr<ID3D12PipelineState> alpha;
    };

    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12RootSignature> root_signature;
    ComPtr<ID3D12DescriptorHeap> heap;
    ComPtr<ID3D12DescriptorHeap> rtv_heap;
    UINT increment{};
    UINT rtv_increment{};
    std::uint32_t slots{};
    std::vector<Pipelines> pipelines;

    [[nodiscard]] HRESULT create_root_signature() noexcept {
        D3D12_DESCRIPTOR_RANGE range{};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors = kDescriptorsPerCall;
        range.BaseShaderRegister = 0;
        range.OffsetInDescriptorsFromTableStart = 0;
        std::array<D3D12_ROOT_PARAMETER, 2> parameters{};
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[0].DescriptorTable.NumDescriptorRanges = 1;
        parameters[0].DescriptorTable.pDescriptorRanges = &range;
        parameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[1].Constants.ShaderRegister = 0;
        parameters[1].Constants.Num32BitValues = kHudConstantCount;
        parameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC description{};
        description.NumParameters = static_cast<UINT>(parameters.size());
        description.pParameters = parameters.data();
        ComPtr<ID3DBlob> blob;
        ComPtr<ID3DBlob> errors;
        HRESULT result = D3D12SerializeRootSignature(
            &description, D3D_ROOT_SIGNATURE_VERSION_1, blob.GetAddressOf(), errors.GetAddressOf());
        if (FAILED(result)) {
            return result;
        }
        return device->CreateRootSignature(
            0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(root_signature.GetAddressOf()));
    }

    [[nodiscard]] HRESULT create_pipeline(DXGI_FORMAT format, const void* pixel, std::size_t pixel_size,
        const D3D12_RENDER_TARGET_BLEND_DESC& blend, ComPtr<ID3D12PipelineState>& out) noexcept {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC description{};
        description.pRootSignature = root_signature.Get();
        description.VS = {g_xrfg_hud_fullscreen_vertex_shader, sizeof(g_xrfg_hud_fullscreen_vertex_shader)};
        description.PS = {pixel, pixel_size};
        description.BlendState.RenderTarget[0] = blend;
        description.SampleMask = UINT_MAX;
        description.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        description.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        description.RasterizerState.DepthClipEnable = TRUE;
        description.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        description.NumRenderTargets = 1;
        description.RTVFormats[0] = format;
        description.SampleDesc.Count = 1;
        return device->CreateGraphicsPipelineState(&description, IID_PPV_ARGS(out.GetAddressOf()));
    }

    // The four pipelines for render targets of `format`, made at first use.
    [[nodiscard]] const Pipelines* pipelines_for(DXGI_FORMAT format) noexcept {
        for (const Pipelines& set : pipelines) {
            if (set.format == format) {
                return &set;
            }
        }
        try {
            Pipelines set{};
            set.format = format;
            D3D12_RENDER_TARGET_BLEND_DESC blend{};
            blend.SrcBlend = D3D12_BLEND_ONE;
            blend.DestBlend = D3D12_BLEND_ZERO;
            blend.BlendOp = D3D12_BLEND_OP_ADD;
            blend.SrcBlendAlpha = D3D12_BLEND_ONE;
            blend.DestBlendAlpha = D3D12_BLEND_ZERO;
            blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            blend.LogicOp = D3D12_LOGIC_OP_NOOP;
            // The alpha channel stays the frame's (the copy's, the synthetic's).
            blend.RenderTargetWriteMask =
                D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
            if (FAILED(create_pipeline(format, g_xrfg_hud_remove_pixel_shader, sizeof(g_xrfg_hud_remove_pixel_shader),
                    blend, set.remove))) {
                return nullptr;
            }
            blend.BlendEnable = TRUE;
            blend.DestBlend = D3D12_BLEND_ONE;
            blend.SrcBlendAlpha = D3D12_BLEND_ZERO;
            blend.DestBlendAlpha = D3D12_BLEND_ONE;
            if (FAILED(create_pipeline(format, g_xrfg_hud_readd_pixel_shader, sizeof(g_xrfg_hud_readd_pixel_shader),
                    blend, set.add))) {
                return nullptr;
            }
            blend.BlendOp = D3D12_BLEND_OP_REV_SUBTRACT; // dest - source
            if (FAILED(create_pipeline(format, g_xrfg_hud_readd_pixel_shader, sizeof(g_xrfg_hud_readd_pixel_shader),
                    blend, set.subtract))) {
                return nullptr;
            }
            blend.BlendOp = D3D12_BLEND_OP_ADD;
            blend.DestBlend = D3D12_BLEND_INV_SRC1_ALPHA; // S + B * (1 - a)
            if (FAILED(create_pipeline(format, g_xrfg_hud_readd_alpha_pixel_shader,
                    sizeof(g_xrfg_hud_readd_alpha_pixel_shader), blend, set.alpha))) {
                return nullptr;
            }
            pipelines.push_back(std::move(set));
            return &pipelines.back();
        } catch (...) {
            return nullptr;
        }
    }

    // t0-t2 and the render target of call `call` of slot `slot`.
    [[nodiscard]] bool bind(ID3D12GraphicsCommandList* list, std::uint32_t slot, std::uint32_t call,
        ID3D12Resource* image, DXGI_FORMAT srgb_format, ID3D12Resource* emission, ID3D12Resource* classes,
        ID3D12Resource* target, std::uint32_t slice, const HudImageRect& rect_image, const D3D12_RECT& scissor,
        D3D12_CPU_DESCRIPTOR_HANDLE* rtv) noexcept {
        if (slot >= slots || call >= kCallsPerSlot || target == nullptr || emission == nullptr ||
            classes == nullptr) {
            return false;
        }
        const UINT index = slot * kCallsPerSlot + call;
        D3D12_CPU_DESCRIPTOR_HANDLE cpu = heap->GetCPUDescriptorHandleForHeapStart();
        cpu.ptr += static_cast<SIZE_T>(index) * kDescriptorsPerCall * increment;
        D3D12_GPU_DESCRIPTOR_HANDLE gpu = heap->GetGPUDescriptorHandleForHeapStart();
        gpu.ptr += static_cast<UINT64>(index) * kDescriptorsPerCall * increment;
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = srgb_format;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2DArray.MipLevels = 1;
        view.Texture2DArray.ArraySize = image != nullptr ? image->GetDesc().DepthOrArraySize : 1U;
        device->CreateShaderResourceView(image, &view, cpu);
        cpu.ptr += increment;
        D3D12_SHADER_RESOURCE_VIEW_DESC flat{};
        flat.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        flat.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        flat.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        flat.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(emission, &flat, cpu);
        cpu.ptr += increment;
        flat.Format = DXGI_FORMAT_R8_UINT;
        device->CreateShaderResourceView(classes, &flat, cpu);
        D3D12_RENDER_TARGET_VIEW_DESC target_view{};
        target_view.Format = srgb_format;
        target_view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
        target_view.Texture2DArray.FirstArraySlice = slice;
        target_view.Texture2DArray.ArraySize = 1;
        *rtv = rtv_heap->GetCPUDescriptorHandleForHeapStart();
        rtv->ptr += static_cast<SIZE_T>(index) * rtv_increment;
        device->CreateRenderTargetView(target, &target_view, *rtv);
        ID3D12DescriptorHeap* heaps[] = {heap.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetGraphicsRootSignature(root_signature.Get());
        list->SetGraphicsRootDescriptorTable(0, gpu);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->OMSetRenderTargets(1, rtv, FALSE, nullptr);
        const D3D12_VIEWPORT viewport{static_cast<float>(rect_image.x), static_cast<float>(rect_image.y),
            static_cast<float>(rect_image.width), static_cast<float>(rect_image.height), 0.0F, 1.0F};
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        return true;
    }
};

D3D12HudSymbologyPasses::D3D12HudSymbologyPasses() noexcept = default;
D3D12HudSymbologyPasses::~D3D12HudSymbologyPasses() = default;

HRESULT D3D12HudSymbologyPasses::initialize(ID3D12Device* device, std::uint32_t slots) noexcept {
    if (device == nullptr || slots == 0) {
        return E_INVALIDARG;
    }
    try {
        auto impl = std::make_unique<Impl>();
        impl->device = device;
        impl->slots = slots;
        HRESULT result = impl->create_root_signature();
        if (FAILED(result)) {
            return result;
        }
        D3D12_DESCRIPTOR_HEAP_DESC description{};
        description.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        description.NumDescriptors = slots * kCallsPerSlot * kDescriptorsPerCall;
        description.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        result = device->CreateDescriptorHeap(&description, IID_PPV_ARGS(impl->heap.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }
        description.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        description.NumDescriptors = slots * kCallsPerSlot;
        description.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        result = device->CreateDescriptorHeap(&description, IID_PPV_ARGS(impl->rtv_heap.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }
        impl->increment = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        impl->rtv_increment = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        impl_ = std::move(impl);
        return S_OK;
    } catch (...) {
        return E_OUTOFMEMORY;
    }
}

bool D3D12HudSymbologyPasses::record_removal(ID3D12GraphicsCommandList* list, std::uint32_t slot,
    std::uint32_t call, ID3D12Resource* source, ID3D12Resource* clean, DXGI_FORMAT srgb_format, std::uint32_t slice,
    const HudImageRect& image, const HudEyeInput& eye, ID3D12Resource* emission, ID3D12Resource* classes,
    std::int32_t source_x, std::int32_t source_y, std::uint32_t source_slice) noexcept {
    if (impl_ == nullptr || list == nullptr || source == nullptr) {
        return false;
    }
    const D3D12_RECT scissor = hud_pass_rect(eye, image);
    if (scissor.right <= scissor.left || scissor.bottom <= scissor.top) {
        return true; // nothing to take out
    }
    const Impl::Pipelines* pipelines = impl_->pipelines_for(srgb_format);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
    if (pipelines == nullptr ||
        !impl_->bind(list, slot, call, source, srgb_format, emission, classes, clean, slice, image, scissor, &rtv)) {
        return false;
    }
    HudConstants constants = eye_constants(eye, image, slice);
    // DCS Control (0055): the original pixels from a backup of the window.
    constants.source_offset = {source_x, source_y};
    if (source_slice != kHudSourceSameSlice) {
        constants.source_slice = source_slice;
    }
    list->SetPipelineState(pipelines->remove.Get());
    list->SetGraphicsRoot32BitConstants(1, kHudConstantCount, &constants, 0);
    list->DrawInstanced(3, 1, 0, 0);
    return true;
}

bool D3D12HudSymbologyPasses::record_readd(ID3D12GraphicsCommandList* list, std::uint32_t slot, std::uint32_t call,
    ID3D12Resource* destination, DXGI_FORMAT srgb_format, std::uint32_t slice, const HudImageRect& image,
    const HudEyeInput& eye, ID3D12Resource* emission, ID3D12Resource* classes, ID3D12Resource* clean_source,
    const HudRotation& rotation, bool alpha_valid, bool* helmet_rotated) noexcept {
    if (helmet_rotated != nullptr) {
        *helmet_rotated = false;
    }
    if (impl_ == nullptr || list == nullptr || (alpha_valid && clean_source == nullptr)) {
        return false;
    }
    const bool rotate = rotation.enabled && finite4(rotation.target_to_source) &&
        finite4(rotation.target_tangents) && finite4(rotation.source_tangents) &&
        rotation.target_tangents[1] != rotation.target_tangents[0] &&
        rotation.source_tangents[1] != rotation.source_tangents[0] &&
        rotation.source_tangents[2] != rotation.source_tangents[3];
    HudRotation used = rotation;
    used.enabled = rotate;
    // Foveated layers, round 4 (false unless asked for): see HudRotation.
    const bool helmet_by_tangents = rotation.helmet_by_tangents && finite4(rotation.target_tangents) &&
        finite4(rotation.source_tangents) && rotation.target_tangents[1] != rotation.target_tangents[0] &&
        rotation.target_tangents[2] != rotation.target_tangents[3] &&
        rotation.source_tangents[1] != rotation.source_tangents[0] &&
        rotation.source_tangents[2] != rotation.source_tangents[3];
    used.helmet_by_tangents = helmet_by_tangents;
    // DCS Control (0230): the helmet rotation, with the same checks; it takes
    // the place of helmet_by_tangents (with no rotation the same mapping).
    const bool helmet_rotate = rotation.helmet_rotate && finite4(rotation.helmet_to_source) &&
        finite4(rotation.target_tangents) && finite4(rotation.source_tangents) &&
        rotation.target_tangents[1] != rotation.target_tangents[0] &&
        rotation.target_tangents[2] != rotation.target_tangents[3] &&
        rotation.source_tangents[1] != rotation.source_tangents[0] &&
        rotation.source_tangents[2] != rotation.source_tangents[3];
    used.helmet_rotate = helmet_rotate;
    if (helmet_rotate) {
        used.helmet_by_tangents = false;
    }
    const D3D12_RECT scissor = hud_pass_rect(eye, image, &used);
    if (scissor.right <= scissor.left || scissor.bottom <= scissor.top) {
        return true;
    }
    const Impl::Pipelines* pipelines = impl_->pipelines_for(srgb_format);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
    if (pipelines == nullptr ||
        !impl_->bind(list, slot, call, alpha_valid ? clean_source : nullptr, srgb_format, emission, classes,
            destination, slice, image, scissor, &rtv)) {
        return false;
    }
    HudConstants constants = eye_constants(eye, image, slice);
    if (rotate) {
        constants.flags |= kFlagRotate;
        constants.target_to_source = rotation.target_to_source;
        constants.target_tangents = rotation.target_tangents;
        constants.source_tangents = rotation.source_tangents;
    }
    if (rotation.omit_helmet) constants.flags |= 128U;
    if (helmet_rotate) { // DCS Control (0230)
        constants.flags |= kFlagHelmetRotate;
        constants.helmet_to_source = rotation.helmet_to_source;
        constants.target_tangents = rotation.target_tangents;
        constants.source_tangents = rotation.source_tangents;
    } else if (helmet_by_tangents) { // foveated layers, round 4
        constants.flags |= kFlagHelmetTangents;
        constants.target_tangents = rotation.target_tangents;
        constants.source_tangents = rotation.source_tangents;
    }
    if (helmet_rotated != nullptr) { // DCS Control (0230): drawn below
        *helmet_rotated = helmet_rotate;
    }
    if (alpha_valid) {
        constants.flags |= kFlagAlpha;
        list->SetPipelineState(pipelines->alpha.Get());
        list->SetGraphicsRoot32BitConstants(1, kHudConstantCount, &constants, 0);
        list->DrawInstanced(3, 1, 0, 0);
        return true;
    }
    // B + D: the positive part added, then the negative part taken off.
    list->SetPipelineState(pipelines->add.Get());
    list->SetGraphicsRoot32BitConstants(1, kHudConstantCount, &constants, 0);
    list->DrawInstanced(3, 1, 0, 0);
    constants.flags |= kFlagNegative;
    list->SetPipelineState(pipelines->subtract.Get());
    list->SetGraphicsRoot32BitConstants(1, kHudConstantCount, &constants, 0);
    list->DrawInstanced(3, 1, 0, 0);
    return true;
}

// DCS Control (0053) ---------------------------------------------------------

bool hud_capture_eye_region(const D3D12HudSymbology& symbology, std::uint32_t eye, std::uint32_t width,
    std::uint32_t height, HudImageRect& region) noexcept {
    region = {};
    if (!symbology.eye_present(eye) || width == 0 || height == 0) {
        return false;
    }
    const D3D12_RECT rect = hud_pass_rect(hud_eye_input(symbology, eye), HudImageRect{0, 0, width, height});
    if (rect.right <= rect.left || rect.bottom <= rect.top) {
        return false;
    }
    region = {static_cast<std::uint32_t>(rect.left), static_cast<std::uint32_t>(rect.top),
        static_cast<std::uint32_t>(rect.right - rect.left), static_cast<std::uint32_t>(rect.bottom - rect.top)};
    return true;
}

HudImageRect hud_capture_fallback_region(std::uint32_t width, std::uint32_t height, std::uint32_t side) noexcept {
    const std::uint32_t w = std::min(width, side);
    const std::uint32_t h = std::min(height, side);
    return {(width - w) / 2U, (height - h) / 2U, w, h};
}

HudImageRect hud_capture_union(const HudImageRect& a, const HudImageRect& b) noexcept {
    if (a.width == 0 || a.height == 0) {
        return b;
    }
    if (b.width == 0 || b.height == 0) {
        return a;
    }
    const std::uint64_t right = std::max<std::uint64_t>(std::uint64_t(a.x) + a.width, std::uint64_t(b.x) + b.width);
    const std::uint64_t bottom =
        std::max<std::uint64_t>(std::uint64_t(a.y) + a.height, std::uint64_t(b.y) + b.height);
    const std::uint32_t x = std::min(a.x, b.x);
    const std::uint32_t y = std::min(a.y, b.y);
    return {x, y, static_cast<std::uint32_t>(right - x), static_cast<std::uint32_t>(bottom - y)};
}

bool hud_symbology_from_header(const void* header_bytes, int slot, D3D12HudSymbology& out) noexcept {
    namespace csy = dcsvr_symbology;
    out = {};
    if (header_bytes == nullptr || slot < 0 || slot >= csy::slot_count) {
        return false;
    }
    const csy::Header& header = *static_cast<const csy::Header*>(header_bytes);
    const csy::EmissionSlot& source = header.slot[slot];
    const auto finite4 = [](const float (&values)[4]) {
        return std::isfinite(values[0]) && std::isfinite(values[1]) && std::isfinite(values[2]) &&
            std::isfinite(values[3]);
    };
    // As 0049's pair_hud: Quad Views' edge blend (its defaults where unknown),
    // the focus rect from the tangents, else rectNorm.
    const bool qv_known = (header.flags & csy::header_flags::qv_settings) != 0;
    const float smoothing = qv_known ? header.qv.smoothenFocusViewEdges : 0.2F;
    const float shape = qv_known ? header.qv.focusViewShape : 0.0F;
    out.focus_smoothing = std::isfinite(smoothing) ? std::clamp(smoothing, 0.0F, 0.5F) : 0.2F;
    out.focus_shape = std::isfinite(shape) ? std::clamp(shape, 0.0F, 16.0F) : 0.0F;
    out.alpha_valid = (header.emissionFlags & csy::emission_flags::alpha_valid) != 0;
    out.emission_flags = header.emissionFlags;
    out.generation = header.generation; // DCS Control (0054)
    if (csy::layout_usable(header, slot)) {
        for (int eye = 0; eye < csy::eye_count; ++eye) {
            const csy::EyeFocus& focus = source.focus.eye[eye];
            float rect[4]{};
            bool ok = finite4(focus.eyeFovTan) && finite4(focus.focusFovTan) &&
                csy::focus_rect(focus.eyeFovTan, focus.focusFovTan, rect) && finite4(rect);
            if (!ok && finite4(focus.rectNorm) && focus.rectNorm[2] > focus.rectNorm[0] &&
                focus.rectNorm[3] > focus.rectNorm[1]) {
                std::copy(std::begin(focus.rectNorm), std::end(focus.rectNorm), std::begin(rect));
                ok = true;
            }
            out.eyes[static_cast<std::size_t>(eye)].layout = ok;
            out.eyes[static_cast<std::size_t>(eye)].focus_rect = {rect[0], rect[1], rect[2], rect[3]};
        }
    }
    for (int view = 0; view < csy::max_views; ++view) {
        const csy::EmissionView& m = source.view[view];
        if (!csy::view_present(header, slot, view) ||
            !cockpit_rect_inside(m.x, m.y, m.capW, m.capH, header.atlasW, header.atlasH) ||
            !cockpit_rect_inside(m.winX, m.winY, m.winW, m.winH, m.outW, m.outH) || m.winW > m.capW ||
            m.winH > m.capH) {
            continue;
        }
        D3D12HudSymbologyView& entry = out.views[static_cast<std::size_t>(view)];
        entry.present = true;
        entry.x = m.x;
        entry.y = m.y;
        entry.out_width = m.outW;
        entry.out_height = m.outH;
        entry.window_x = m.winX;
        entry.window_y = m.winY;
        entry.window_width = m.winW;
        entry.window_height = m.winH;
        entry.flags = m.flags;
    }
    return out.eye_present(0) || out.eye_present(1);
}

std::wstring hud_symbology_block_name_from_environment() {
    std::wstring name = dcsvr_symbology::block_name;
    std::array<wchar_t, 128> suffix{};
    const DWORD length = GetEnvironmentVariableW(
        L"DCSVR_PERCEPTION_SHM_SUFFIX", suffix.data(), static_cast<DWORD>(suffix.size()));
    if (length > 0 && length < suffix.size()) {
        name.append(suffix.data(), length);
    }
    return name;
}

HudSymbologyWindowReader::HudSymbologyWindowReader(std::wstring name) noexcept : name_(std::move(name)) {}

HudSymbologyWindowReader::~HudSymbologyWindowReader() {
    if (view_ != nullptr) {
        UnmapViewOfFile(view_);
    }
    if (mapping_ != nullptr) {
        CloseHandle(static_cast<HANDLE>(mapping_));
    }
}

HudSymbologyWindowReader::Result HudSymbologyWindowReader::read(std::int64_t display_time) noexcept {
    namespace csy = dcsvr_symbology;
    Result result{};
    if (view_ == nullptr) {
        const std::uint64_t now = GetTickCount64();
        if (next_open_ms_ != 0 && now < next_open_ms_) {
            return result;
        }
        next_open_ms_ = now + 1000U;
        // Read only: never the reader heartbeat (the producer's "wanted").
        HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, name_.c_str());
        if (mapping == nullptr) {
            return result;
        }
        const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(csy::Header));
        if (view == nullptr) {
            CloseHandle(mapping);
            return result;
        }
        mapping_ = mapping;
        view_ = view;
    }
    // The header is 2 KB: on the heap, once per read (a capture's rate).
    std::unique_ptr<csy::Header> header;
    try {
        header = std::make_unique<csy::Header>();
    } catch (...) {
        return result;
    }
    if (!csy::seqlock_read(static_cast<const csy::Header*>(view_), *header) ||
        !csy::header_usable(*header, GetCurrentProcessId())) {
        return result;
    }
    int slot = csy::find_slot(*header, display_time);
    result.source = HudCaptureSource::block_frame;
    if (slot < 0 || !csy::layout_usable(*header, slot)) {
        slot = -1;
        for (int index = 0; index < csy::slot_count; ++index) {
            const csy::EmissionSlot& s = header->slot[index];
            if ((s.flags & csy::slot_flags::valid) == 0 || s.seq == 0 || !csy::layout_usable(*header, index)) {
                continue;
            }
            if (slot < 0 || s.seq > header->slot[slot].seq) {
                slot = index;
            }
        }
        result.source = HudCaptureSource::block_newest;
    }
    if (slot < 0) {
        result.source = HudCaptureSource::fallback;
        return result;
    }
    static_cast<void>(hud_symbology_from_header(header.get(), slot, result.symbology));
    result.block = true;
    result.seq = header->slot[slot].seq;
    result.generation = header->generation;
    return result;
}

// DCS Control (0054) ---------------------------------------------------------

HudAlphaLatch::Decision HudAlphaLatch::decide(
    std::uint32_t generation, std::uint32_t view, bool previous_valid, bool current_valid) noexcept {
    if (!started_ || generation != generation_) {
        started_ = true;
        generation_ = generation;
        last_.fill(0);
        latched_.fill(false);
    }
    Decision decision{};
    if (view >= kViews) {
        return decision;
    }
    // valid -> invalid anywhere in the view's sequence of frames: the newer
    // frame of its last pair, this pair's older, this pair's newer.
    const bool fell = (last_[view] == 2U && !previous_valid) || (previous_valid && !current_valid);
    last_[view] = current_valid ? 2U : 1U;
    if (fell && !latched_[view]) {
        latched_[view] = true;
        decision.latched_now = true;
    }
    decision.alpha = !latched_[view] && previous_valid && current_valid;
    return decision;
}

HudAllocationRecord hud_allocation_record(const HudAllocation& allocation, std::uint64_t owner_total_bytes) noexcept {
    const auto bits = [](std::uint64_t value, std::uint64_t width) {
        const std::uint64_t limit = (std::uint64_t{1} << width) - 1U;
        return std::min(value, limit);
    };
    HudAllocationRecord record{};
    record.a = bits(static_cast<std::uint32_t>(allocation.kind), 8) |
        (bits(static_cast<std::uint32_t>(allocation.format), 8) << 8U) | (bits(allocation.count, 16) << 16U) |
        (bits(allocation.array_size, 16) << 32U) | (bits(allocation.owner, 8) << 48U);
    record.b = static_cast<std::uint64_t>(allocation.width) | (static_cast<std::uint64_t>(allocation.height) << 32U);
    const std::uint64_t mib = (owner_total_bytes + (std::uint64_t{1} << 20U) - 1U) >> 20U;
    record.c = bits(allocation.bytes, 40) | (bits(mib, 24) << 40U);
    return record;
}

HudAllocation hud_allocation_from_record(const HudAllocationRecord& record, std::uint64_t* owner_total_mib) noexcept {
    HudAllocation allocation{};
    allocation.kind = static_cast<HudAllocationKind>(record.a & 0xffU);
    allocation.format = static_cast<DXGI_FORMAT>((record.a >> 8U) & 0xffU);
    allocation.count = static_cast<std::uint32_t>((record.a >> 16U) & 0xffffU);
    allocation.array_size = static_cast<std::uint32_t>((record.a >> 32U) & 0xffffU);
    allocation.owner = static_cast<std::uint32_t>((record.a >> 48U) & 0xffU);
    allocation.width = static_cast<std::uint32_t>(record.b & 0xffffffffU);
    allocation.height = static_cast<std::uint32_t>(record.b >> 32U);
    allocation.bytes = record.c & ((std::uint64_t{1} << 40U) - 1U);
    if (owner_total_mib != nullptr) {
        *owner_total_mib = record.c >> 40U;
    }
    return allocation;
}

std::uint64_t hud_texture_bytes(ID3D12Device* device, std::uint32_t width, std::uint32_t height,
    std::uint32_t array_size, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags) noexcept {
    if (device != nullptr) {
        D3D12_RESOURCE_DESC description{};
        description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        description.Width = width;
        description.Height = height;
        description.DepthOrArraySize = static_cast<UINT16>(std::max<std::uint32_t>(array_size, 1U));
        description.MipLevels = 1;
        description.Format = format;
        description.SampleDesc.Count = 1;
        description.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        description.Flags = flags;
        const D3D12_RESOURCE_ALLOCATION_INFO info = device->GetResourceAllocationInfo(0, 1, &description);
        if (info.SizeInBytes != 0 && info.SizeInBytes != UINT64_MAX) {
            return info.SizeInBytes;
        }
    }
    std::uint64_t texel = 4;
    switch (format) {
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        texel = 8;
        break;
    case DXGI_FORMAT_R8_UINT:
    case DXGI_FORMAT_R8_TYPELESS:
    case DXGI_FORMAT_R8_UNORM:
        texel = 1;
        break;
    default:
        break;
    }
    const std::uint64_t raw = texel * width * height * std::max<std::uint32_t>(array_size, 1U);
    constexpr std::uint64_t kAlignment = 64U * 1024U;
    return (raw + kAlignment - 1U) / kAlignment * kAlignment;
}

// DCS Control (0055) ---------------------------------------------------------

bool hud_capture_fallback_allowed(
    bool block_seen, std::uint64_t& waiting_since_ms, std::uint64_t now_ms, std::uint32_t after_ms) noexcept {
    if (block_seen) {
        return false;
    }
    if (waiting_since_ms == 0) {
        waiting_since_ms = std::max<std::uint64_t>(now_ms, 1U);
    }
    return now_ms >= waiting_since_ms && now_ms - waiting_since_ms >= after_ms;
}

std::uint32_t hud_clean_window_side(std::uint32_t needed, std::uint32_t limit) noexcept {
    const std::uint64_t rounded = (static_cast<std::uint64_t>(needed) + kHudCleanWindowGranularity - 1U) /
        kHudCleanWindowGranularity * kHudCleanWindowGranularity;
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(std::max<std::uint64_t>(rounded, 1U),
        std::max<std::uint32_t>(limit, needed)));
}

namespace {
std::atomic<HudAllocationObserver> g_hud_allocation_observer{nullptr};
}  // namespace

void set_hud_allocation_observer(HudAllocationObserver observer) noexcept {
    g_hud_allocation_observer.store(observer, std::memory_order_release);
}

void notify_hud_allocation(const HudAllocationRecord& record) noexcept {
    if (const HudAllocationObserver observer = g_hud_allocation_observer.load(std::memory_order_acquire)) {
        observer(record);
    }
}

// DCS Control (0056): result=24's fields (xrfg/bridge_flight_logger.hpp),
// each saturated to its width.
HudRestoreFields hud_restore_fields(const HudRestoreRecord& record) noexcept {
    const auto bits = [](std::uint64_t value, std::uint64_t width) {
        const std::uint64_t limit = (std::uint64_t{1} << width) - 1U;
        return std::min(value, limit);
    };
    HudRestoreFields fields{};
    fields.a = bits(static_cast<std::uint32_t>(record.kind), 8) | (bits(record.owner, 8) << 8U);
    switch (record.kind) {
    case HudRestoreRecordKind::summary: {
        const HudRestoreCounts& c = record.counts;
        fields.b = bits(c.pairs, 24) | (bits(c.restored, 24) << 24U) | (bits(c.failure_restored, 16) << 48U);
        fields.c = bits(c.lost, 16) | (bits(c.full_copy_pairs, 24) << 16U) | (bits(c.seconds, 16) << 40U);
        break;
    }
    case HudRestoreRecordKind::lost:
        fields.b = bits(static_cast<std::uint32_t>(record.loss), 8) | (bits(record.losses, 32) << 8U);
        fields.c = bits(record.slot, 8) | (bits(record.previous_views, 8) << 8U) |
            (bits(record.current_views, 8) << 16U);
        break;
    case HudRestoreRecordKind::path:
        fields.b = bits(static_cast<std::uint32_t>(record.path), 8);
        fields.c = bits(static_cast<std::uint32_t>(record.reason), 8);
        break;
    }
    return fields;
}

HudRestoreRecord hud_restore_from_fields(const HudRestoreFields& fields) noexcept {
    const auto at = [](std::uint64_t value, unsigned shift, unsigned width) {
        return (value >> shift) & ((std::uint64_t{1} << width) - 1U);
    };
    HudRestoreRecord record{};
    record.kind = static_cast<HudRestoreRecordKind>(at(fields.a, 0, 8));
    record.owner = static_cast<std::uint32_t>(at(fields.a, 8, 8));
    switch (record.kind) {
    case HudRestoreRecordKind::summary:
        record.counts.pairs = at(fields.b, 0, 24);
        record.counts.restored = at(fields.b, 24, 24);
        record.counts.failure_restored = at(fields.b, 48, 16);
        record.counts.lost = at(fields.c, 0, 16);
        record.counts.full_copy_pairs = at(fields.c, 16, 24);
        record.counts.seconds = at(fields.c, 40, 16);
        break;
    case HudRestoreRecordKind::lost:
        record.loss = static_cast<HudRestoreLoss>(at(fields.b, 0, 8));
        record.losses = at(fields.b, 8, 32);
        record.slot = static_cast<std::uint32_t>(at(fields.c, 0, 8));
        record.previous_views = static_cast<std::uint32_t>(at(fields.c, 8, 8));
        record.current_views = static_cast<std::uint32_t>(at(fields.c, 16, 8));
        break;
    case HudRestoreRecordKind::path:
        record.path = static_cast<HudCleanPath>(at(fields.b, 0, 8));
        record.reason = static_cast<HudCleanPathReason>(at(fields.c, 0, 8));
        break;
    }
    return record;
}

namespace {
std::atomic<HudRestoreObserver> g_hud_restore_observer{nullptr};
std::atomic<bool> g_hud_restore_drop{false};
}  // namespace

void set_hud_restore_observer(HudRestoreObserver observer) noexcept {
    g_hud_restore_observer.store(observer, std::memory_order_release);
}

void notify_hud_restore(const HudRestoreFields& fields) noexcept {
    if (const HudRestoreObserver observer = g_hud_restore_observer.load(std::memory_order_acquire)) {
        observer(fields);
    }
}

void set_hud_restore_drop_for_tests(bool drop) noexcept {
    g_hud_restore_drop.store(drop, std::memory_order_release);
}

bool hud_restore_drop_for_tests() noexcept {
    return g_hud_restore_drop.load(std::memory_order_acquire);
}

}  // namespace xrfg
