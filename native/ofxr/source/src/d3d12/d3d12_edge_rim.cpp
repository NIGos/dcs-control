#include "xrfg/d3d12_edge_rim.hpp"

#include "edge_rim_paint_pixel_shader.hpp"
#include "edge_rim_reduce_pixel_shader.hpp"
#include "foveated_compose_vertex_shader.hpp"

#include <algorithm>

namespace xrfg {
namespace {
constexpr std::uint32_t kEyes = 2;
// The small copy's side. Its pixels are as wide as the blur's taps are apart (0.6 degrees on a Pimax Crystal Super).
constexpr std::uint32_t kReduced = 160;
constexpr DXGI_FORMAT kReducedFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

struct Constants { // the cbuffer of edge_rim.hlsl
    std::array<float, 4> periphery_rect, periphery_clamp;
    edge_rim::Tangents picture, output;
    std::array<std::uint32_t, 4> modes;
};
constexpr UINT kRootConstants = sizeof(Constants) / 4;
static_assert(kRootConstants == 20);

// Whether the shader sees encoded values through this view: an sRGB view converts by itself, a float image is linear.
[[nodiscard]] bool encoded(DXGI_FORMAT view) noexcept {
    switch (view) {
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R11G11B10_FLOAT:
        return false;
    default:
        return true;
    }
}

[[nodiscard]] D3D12_RESOURCE_BARRIER transition(ID3D12Resource* resource, UINT slice, D3D12_RESOURCE_STATES before,
                                                D3D12_RESOURCE_STATES after) noexcept {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {resource, slice, before, after};
    return barrier;
}
[[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE offset(D3D12_CPU_DESCRIPTOR_HANDLE start, UINT index, UINT size) noexcept {
    return {start.ptr + static_cast<SIZE_T>(index) * size};
}
} // namespace

HRESULT D3D12EdgeRim::initialize(ID3D12Device* device, std::uint32_t slots, DXGI_FORMAT target_format) noexcept {
    device_ = device;
    target_encoded_ = encoded(target_format);
    const std::uint32_t slices = slots * kEyes;
    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0};
    std::array<D3D12_ROOT_PARAMETER, 2> parameters{};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[0].Constants.Num32BitValues = kRootConstants;
    parameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[1].DescriptorTable = {1, &range};
    parameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    const D3D12_ROOT_SIGNATURE_DESC root{static_cast<UINT>(parameters.size()), parameters.data(), 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    Microsoft::WRL::ComPtr<ID3DBlob> blob, errors;
    HRESULT result = D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors);
    if (SUCCEEDED(result)) {
        result = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(root_signature_.ReleaseAndGetAddressOf()));
    }
    if (SUCCEEDED(result)) {
        const D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, slices * 2, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        result = device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(srv_heap_.ReleaseAndGetAddressOf()));
    }
    if (SUCCEEDED(result)) {
        const D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, slices, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        result = device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(rtv_heap_.ReleaseAndGetAddressOf()));
    }
    if (SUCCEEDED(result)) {
        const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC texture{};
        texture.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        texture.Width = texture.Height = kReduced;
        texture.DepthOrArraySize = static_cast<UINT16>(slices);
        texture.MipLevels = 1;
        texture.Format = kReducedFormat;
        texture.SampleDesc.Count = 1;
        texture.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        result = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &texture, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                                                 IID_PPV_ARGS(reduced_.ReleaseAndGetAddressOf()));
    }
    if (FAILED(result)) {
        return result;
    }
    const UINT size = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    for (UINT slice = 0; slice < slices; ++slice) {
        D3D12_RENDER_TARGET_VIEW_DESC view{};
        view.Format = kReducedFormat;
        view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
        view.Texture2DArray.FirstArraySlice = slice;
        view.Texture2DArray.ArraySize = 1;
        device->CreateRenderTargetView(reduced_.Get(), &view, offset(rtv_heap_->GetCPUDescriptorHandleForHeapStart(), slice, size));
    }
    reduce_ = make_pipeline(kReducedFormat, {g_xrfg_edge_rim_reduce_pixel_shader, sizeof(g_xrfg_edge_rim_reduce_pixel_shader)});
    paint_ = make_pipeline(target_format, {g_xrfg_edge_rim_paint_pixel_shader, sizeof(g_xrfg_edge_rim_paint_pixel_shader)});
    return reduce_ && paint_ ? S_OK : E_FAIL;
}

Microsoft::WRL::ComPtr<ID3D12PipelineState> D3D12EdgeRim::make_pipeline(DXGI_FORMAT format, const D3D12_SHADER_BYTECODE& shader) const noexcept {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = root_signature_.Get();
    desc.VS = {g_xrfg_foveated_compose_vertex_shader, sizeof(g_xrfg_foveated_compose_vertex_shader)};
    desc.PS = shader;
    desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    desc.SampleMask = UINT_MAX;
    desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    desc.RasterizerState.DepthClipEnable = TRUE;
    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    desc.NumRenderTargets = 1;
    desc.RTVFormats[0] = format;
    desc.SampleDesc.Count = 1;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> state;
    return SUCCEEDED(device_->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(state.GetAddressOf()))) ? state : nullptr;
}

void D3D12EdgeRim::paint(ID3D12GraphicsCommandList* list, std::uint32_t slot, std::uint32_t width, std::uint32_t height,
                         std::span<const D3D12EdgeRimView> views) const noexcept {
    ID3D12DescriptorHeap* const heap = srv_heap_.Get();
    list->SetDescriptorHeaps(1, &heap);
    list->SetGraphicsRootSignature(root_signature_.Get());
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const UINT srv_size = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const UINT rtv_size = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    const auto draw = [&](ID3D12PipelineState* pipeline, D3D12_CPU_DESCRIPTOR_HANDLE target, std::uint32_t w, std::uint32_t h, const D3D12_RECT& part) {
        const D3D12_VIEWPORT viewport{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1};
        list->SetPipelineState(pipeline);
        list->OMSetRenderTargets(1, &target, FALSE, nullptr);
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &part);
        list->DrawInstanced(3, 1, 0, 0);
    };
    for (UINT eye = 0; eye < std::min<std::size_t>(views.size(), kEyes); ++eye) {
        const D3D12EdgeRimView& view = views[eye];
        if (view.rim.both() == 0) {
            continue;
        }
        const UINT slice = slot * kEyes + eye;
        const auto show = [&](ID3D12Resource* resource, DXGI_FORMAT format, UINT from, UINT index) {
            D3D12_SHADER_RESOURCE_VIEW_DESC desc{};
            desc.Format = format;
            desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            desc.Texture2DArray.MipLevels = 1;
            desc.Texture2DArray.FirstArraySlice = from;
            desc.Texture2DArray.ArraySize = 1;
            device_->CreateShaderResourceView(resource, &desc, offset(srv_heap_->GetCPUDescriptorHandleForHeapStart(), slice * 2 + index, srv_size));
        };
        show(view.periphery, view.periphery_format, view.periphery_slice, 0);
        show(reduced_.Get(), kReducedFormat, slice, 1);
        const Constants constants{view.periphery_rect, view.periphery_clamp, view.picture, edge_rim::widened(view.picture, width, view.rim),
                                  {encoded(view.periphery_format) ? 1U : 0U, target_encoded_ ? 1U : 0U, 0, 0}};
        list->SetGraphicsRoot32BitConstants(0, kRootConstants, &constants, 0);
        list->SetGraphicsRootDescriptorTable(1, {srv_heap_->GetGPUDescriptorHandleForHeapStart().ptr + static_cast<UINT64>(slice) * 2 * srv_size});
        draw(reduce_.Get(), offset(rtv_heap_->GetCPUDescriptorHandleForHeapStart(), slice, rtv_size), kReduced, kReduced, {0, 0, kReduced, kReduced});
        const auto readable = transition(reduced_.Get(), slice, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        list->ResourceBarrier(1, &readable);
        const LONG left = static_cast<LONG>(view.rim.left), right = static_cast<LONG>(view.rim.left + width);
        const LONG end = static_cast<LONG>(width + view.rim.both()), bottom = static_cast<LONG>(height);
        for (const D3D12_RECT& strip : {D3D12_RECT{0, 0, left, bottom}, D3D12_RECT{right, 0, end, bottom}}) {
            if (strip.right > strip.left) {
                draw(paint_.Get(), view.target, width + view.rim.both(), height, strip);
            }
        }
        const auto writable = transition(reduced_.Get(), slice, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->ResourceBarrier(1, &writable);
    }
}

} // namespace xrfg
