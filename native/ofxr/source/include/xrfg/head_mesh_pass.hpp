#pragma once
// DCS Control (0282): how the head-mesh pass (src/d3d12/head_mesh.hlsl) is drawn over one view of a generated image.
#include <d3d12.h>
#include <wrl/client.h>

#include <array>

namespace xrfg {

// `description`: the compositions', whose shaders this pass replaces. Null where the pipeline cannot be made.
[[nodiscard]] Microsoft::WRL::ComPtr<ID3D12PipelineState> create_head_mesh_pipeline(
    ID3D12Device* device, D3D12_GRAPHICS_PIPELINE_STATE_DESC description) noexcept;

// Draws it, the view in tiles: that pipeline and the view's root arguments, target and viewport are set, the mask in a
// state for every shader stage (the vertex shader reads it). `target_rect` (x, y, width, height) and `synthesis_flags`: as
// the shader has them among its constants. Leaves its own primitive topology set.
void draw_head_mesh(ID3D12GraphicsCommandList* list, const std::array<float, 4>& target_rect,
                    UINT synthesis_flags) noexcept;

} // namespace xrfg
