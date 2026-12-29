#include "xrfg/head_mesh_pass.hpp"

#include "head_mesh_pixel_shader.hpp"
#include "head_mesh_tiles_vertex_shader.hpp"

namespace xrfg {

Microsoft::WRL::ComPtr<ID3D12PipelineState> create_head_mesh_pipeline(
    ID3D12Device* device, D3D12_GRAPHICS_PIPELINE_STATE_DESC description) noexcept {
    description.VS = {g_xrfg_head_mesh_tiles_vertex_shader, sizeof(g_xrfg_head_mesh_tiles_vertex_shader)};
    description.PS = {g_xrfg_head_mesh_pixel_shader, sizeof(g_xrfg_head_mesh_pixel_shader)};
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline;
    if (FAILED(device->CreateGraphicsPipelineState(&description, IID_PPV_ARGS(pipeline.GetAddressOf())))) {
        pipeline.Reset();
    }
    return pipeline;
}

void draw_head_mesh(ID3D12GraphicsCommandList* list, const std::array<float, 4>& target_rect,
                    UINT synthesis_flags) noexcept {
    constexpr UINT kTileCells = 4U; // kHeadTileCells of the shader, which finds a tile's place by the same count
    const UINT side = kTileCells * (4U << ((synthesis_flags >> 6U) & 3U));
    const auto tiles = [side](float pixels) { return (static_cast<UINT>(pixels) + side - 1U) / side; };
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    list->DrawInstanced(4, tiles(target_rect[2]) * tiles(target_rect[3]), 0, 0);
}

} // namespace xrfg
