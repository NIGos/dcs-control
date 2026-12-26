#pragma once
// Paints the soft edge of "Fast head-turn compensation" (docs/EDGE_LEAD.md) left and right of the pictures D3D12FoveatedComposer has just
// composed, into the same command list. How it looks: src/d3d12/edge_rim.hlsl.
#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <span>

#include "xrfg/edge_rim.hpp"

namespace xrfg {

struct D3D12EdgeRimView {
    ID3D12Resource* periphery{};        // in PIXEL_SHADER_RESOURCE
    DXGI_FORMAT periphery_format{};     // of its view
    std::uint32_t periphery_slice{};
    std::array<float, 4> periphery_rect{}, periphery_clamp{}; // as foveated_compose.hlsl has them
    edge_rim::Tangents picture{};       // without the rim
    edge_rim::Pixels rim{};
    D3D12_CPU_DESCRIPTOR_HANDLE target{};
};

class D3D12EdgeRim final {
public:
    // For this many recordings in flight at once, into targets of this view format.
    [[nodiscard]] HRESULT initialize(ID3D12Device* device, std::uint32_t slots, DXGI_FORMAT target_format) noexcept;
    // The pictures are `width` x `height` pixels, each in its target (in RENDER_TARGET) from the pixel rim.left on. Leaves its own
    // descriptor heap and root signature set.
    void paint(ID3D12GraphicsCommandList* list, std::uint32_t slot, std::uint32_t width, std::uint32_t height,
               std::span<const D3D12EdgeRimView> views) const noexcept;

private:
    [[nodiscard]] Microsoft::WRL::ComPtr<ID3D12PipelineState> make_pipeline(DXGI_FORMAT format,
                                                                            const D3D12_SHADER_BYTECODE& shader) const noexcept;

    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> root_signature_;
    Microsoft::WRL::ComPtr<ID3D12Resource> reduced_; // one slice per slot and eye, in RENDER_TARGET between two recordings
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> srv_heap_, rtv_heap_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> reduce_, paint_;
    bool target_encoded_{};
};

} // namespace xrfg
