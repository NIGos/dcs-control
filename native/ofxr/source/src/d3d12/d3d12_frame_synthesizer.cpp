#include "xrfg/d3d12_frame_synthesizer.hpp"
#include "xrfg/bridge_flight_logger.hpp"
#include "xrfg/copy_gpu_timer.hpp" // DCS Control (0156)
#include "xrfg/hud_fix_report.hpp" // HUD fix
#include "xrfg/hud_symbology.hpp" // DCS Control (0049)
#include "xrfg/adapter_vendor.hpp"
#include "xrfg/helmet_head_lock.hpp" // DCS Control (0230)
#include "xrfg/implicit_layer.hpp" // DCS Control (0104): kFgQualityKeys

#include <windows.h>
#include <cstdio>
#include <string>
#include <thread>
#include <wrl/client.h>

#include <FidelityFX/host/backends/dx12/ffx_dx12.h>
#include <FidelityFX/host/ffx_opticalflow.h>
#include <nvOpticalFlowD3D12.h>

#include "fullscreen_vertex_shader.hpp"
#include "game_motion_synthesize_midpoint_pixel_shader.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader.hpp"
#include "nvidia_pack_flow_input_shader.hpp"
#include "nvidia_pack_luma_input_shader.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader.hpp"
#include "pack_flow_input_shader.hpp"
#include "synthesize_midpoint_pixel_shader.hpp"
// DCS VR Control (0010): the smooth cursor's detection (smooth_cursor.hlsl).
#include "cursor_arguments_shader.hpp"
#include "cursor_begin_shader.hpp"
#include "cursor_composite_pixel_shader.hpp"
#include "cursor_gate_shader.hpp"
#include "cursor_import_shader.hpp" // foveated layers, round 4
#include "cursor_motion_enlarged_shader.hpp" // foveated layers, round 8
#include "cursor_pick_enlarged_shader.hpp"
#include "cursor_search_enlarged_shader.hpp"
#include "cursor_verify_enlarged_shader.hpp"
#include "cursor_capture_shader.hpp"
#include "cursor_motion_shader.hpp"
#include "cursor_region_vertex_shader.hpp"
#include "cursor_pick_shader.hpp" // DCS Control (0082)
#include "cursor_search_shader.hpp"
#include "cursor_verify_shader.hpp"
// DCS Control (0031): the cockpit mask's resample (cockpit_mask.hlsl), and
// the compositions with the mask compiled in.
#include "cockpit_mask_resample_shader.hpp"
#include "synthesize_midpoint_pixel_shader_masked.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader_masked.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked.hpp"
// DCS Control (0057): 0033's still-tile compositions and classification are
// gone with [ofxr] fast_composition.
// DCS Control (0035): the cockpit depth's resample and the compositions with
// the depth compiled in (XRFG_COCKPIT_DEPTH=1).
#include "cockpit_mask_resample_depth_shader.hpp"
#include "head_mesh_pixel_shader.hpp" // DCS Control (0282)
#include "synthesize_midpoint_pixel_shader_masked_depth.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader_masked_depth.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_depth.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked_depth.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked_depth.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_depth.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_depth.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth.hpp"
// DCS Control (0036): DCS's motion vectors' resample and scatter, and the
// NVIDIA compositions with them compiled in (XRFG_DCS_MOTION=1), masked or
// with depth.
#include "dcs_motion_resample_shader.hpp"
#include "dcs_motion_scatter_shader.hpp"
#include "dcs_motion_near_shader.hpp" // DCS Control (0130)
#include "nvidia_synthesize_midpoint_pixel_shader_masked_motion.hpp"
// DCS Control (0123): the NVIDIA compositions with the quality options
// compiled in (XRFG_FG_EXTRAS=1).
#include "nvidia_synthesize_midpoint_pixel_shader_extras.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_extras.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_extras.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_extras.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_extras.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_extras.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_extras.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_extras.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader_masked_extras.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_extras.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked_extras.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_extras.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked_extras.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_extras.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_extras.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_extras.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader_masked_depth_extras.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_extras.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked_depth_extras.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_extras.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked_depth_extras.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_extras.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_depth_extras.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_extras.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader_masked_motion_extras.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_motion_extras.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked_motion_extras.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_motion_extras.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked_motion_extras.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_motion_extras.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_motion_extras.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_motion_extras.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader_masked_depth_motion_extras.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion_extras.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked_depth_motion_extras.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion_extras.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked_depth_motion_extras.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion_extras.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_depth_motion_extras.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion_extras.hpp"
// DCS Control (0130): the _cover twins of the compositions with DCS's MVs (dcs_motion_cover alone compiled in).
#include "nvidia_synthesize_midpoint_pixel_shader_masked_motion_cover.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_motion_cover.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked_motion_cover.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_motion_cover.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked_motion_cover.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_motion_cover.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_motion_cover.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_motion_cover.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader_masked_depth_motion_cover.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion_cover.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked_depth_motion_cover.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion_cover.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked_depth_motion_cover.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion_cover.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_depth_motion_cover.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion_cover.hpp"
// HUD fix: the compositions' _hud twins, and the still mask's passes.
#include "nvidia_synthesize_midpoint_pixel_shader_hud.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_hud.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_hud.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_hud.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_hud.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_hud.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_hud.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_hud.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader_masked_hud.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_hud.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked_hud.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_hud.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked_hud.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_hud.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_hud.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_hud.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader_masked_depth_hud.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_hud.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked_depth_hud.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_hud.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked_depth_hud.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_hud.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_depth_hud.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_hud.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader_masked_motion_hud.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_motion_hud.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked_motion_hud.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_motion_hud.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked_motion_hud.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_motion_hud.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_motion_hud.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_motion_hud.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader_masked_depth_motion_hud.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion_hud.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked_depth_motion_hud.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion_hud.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked_depth_motion_hud.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion_hud.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_depth_motion_hud.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion_hud.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader_hud_extras.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_hud_extras.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_hud_extras.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_hud_extras.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_hud_extras.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_hud_extras.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_hud_extras.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_hud_extras.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader_masked_hud_extras.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_hud_extras.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked_hud_extras.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_hud_extras.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked_hud_extras.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_hud_extras.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_hud_extras.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_hud_extras.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader_masked_depth_hud_extras.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_hud_extras.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked_depth_hud_extras.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_hud_extras.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked_depth_hud_extras.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_hud_extras.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_depth_hud_extras.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_hud_extras.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader_masked_motion_hud_extras.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_motion_hud_extras.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked_motion_hud_extras.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_motion_hud_extras.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked_motion_hud_extras.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_motion_hud_extras.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_motion_hud_extras.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_motion_hud_extras.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader_masked_depth_motion_hud_extras.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion_hud_extras.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked_depth_motion_hud_extras.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion_hud_extras.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked_depth_motion_hud_extras.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion_hud_extras.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_depth_motion_hud_extras.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion_hud_extras.hpp"
#include "still_mask_build_shader.hpp"
#include "still_mask_dilate_shader.hpp"
#include "still_mask_coarse_shader.hpp"
#include "still_mask_reduce_shader.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_motion.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked_motion.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_motion.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked_motion.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_motion.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_motion.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_motion.hpp"
#include "nvidia_synthesize_midpoint_pixel_shader_masked_depth_motion.hpp"
#include "nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion.hpp"
#include "nvidia_fast_synthesize_midpoint_pixel_shader_masked_depth_motion.hpp"
#include "nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion.hpp"
#include "nvidia_triple_synthesize_midpoint_pixel_shader_masked_depth_motion.hpp"
#include "nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion.hpp"
#include "nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_depth_motion.hpp"
#include "nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib> // DCS Control (0059)
#include <cstring>
#include <cctype>             // DCS Control (0129)
#include <condition_variable> // DCS Control (0129)
#include <deque>              // DCS Control (0129)
#include <filesystem>         // DCS Control (0129)
#include <limits>
#include <mutex>              // DCS Control (0129)
#include <share.h>            // DCS Control (0129)
#include <new>
#include <tuple>
#include <utility>
#include <vector>

namespace xrfg {
namespace {

using Microsoft::WRL::ComPtr;

// Diagnostic-only XRFG-V092 markers. Keep them on the same explicit switch as
// the flight recorder so a normal run records no diagnostic GPU commands.
void dred_marker(ID3D12GraphicsCommandList* command_list, const char* label) noexcept {
    if (command_list != nullptr && label != nullptr &&
        bridge_flight_logger().enabled()) {
        command_list->SetMarker(1U, label, static_cast<UINT>(std::strlen(label)));
    }
}

constexpr std::uint32_t kWorkSlotCount = D3D12SwapchainHistory::kSlotCount;
constexpr UINT kFidelityFxFlowBlockSize = 8;
constexpr UINT kNvidiaFlowBlockSize = 4;
constexpr UINT kEyeGapPixels = 64;
constexpr UINT kMinimumFlowDimension = 64;
// The optical-flow engine takes no input this large, not even at 50 %: told
// apart from an engine that is not there (E_NOTIMPL).
const HRESULT kFlowInputTooLarge = HRESULT_FROM_WIN32(ERROR_BAD_LENGTH);
// Keep only one complete OFXR transaction resident on the graphics queue.  A
struct NvidiaInputScaleRatio {
    UINT numerator;
    UINT denominator;
};

[[nodiscard]] constexpr NvidiaInputScaleRatio nvidia_input_scale_ratio(
    D3D12NvidiaInputScale scale) noexcept {
    switch (scale) {
    case D3D12NvidiaInputScale::three_quarter:
        return {3U, 4U};
    case D3D12NvidiaInputScale::half:
        return {1U, 2U};
    case D3D12NvidiaInputScale::full:
    default:
        return {1U, 1U};
    }
}
constexpr UINT kMaxReprojectionViews = 2;
// DCS VR Control (0008): the eighth, t7, is the visibility mask's vertices.
// DCS VR Control (0010): the ninth and tenth, t8 and t9, the smooth cursor's
// templates and its state (the gate's record the composition reads).
// DCS Control (0031): the eleventh, t10, the cockpit mask resampled into the
// target view (a constant-0 1x1 texture where none is bound).
// DCS Control (0036): the twelfth and thirteenth, t11 and t12, DCS's motion
// vectors resampled into the target view and their scatter (bound once at
// creation with [ofxr] dcs_motion; read only by the compositions that have
// them compiled in).
// HUD fix: the fourteenth, t13, the still mask (null until `[ofxr] hud_fix`
// is on; read only by the compositions' _hud twins).
constexpr UINT kSrvDescriptorCount = 14;
constexpr UINT kStillMaskSrvDescriptor = 13;
constexpr UINT kDcsMotionSrvDescriptor = 11;
constexpr UINT kDcsMotionScatterSrvDescriptor = 12;
constexpr UINT kMaskSrvDescriptor = 7;
constexpr UINT kCursorTemplateSrvDescriptor = 8;
constexpr UINT kCursorStateSrvDescriptor = 9;
constexpr UINT kCockpitMaskSrvDescriptor = 10;
constexpr UINT kMaskVerticesPerView = D3D12FrameSynthesizer::kMaxMaskVertices;
// DCS Control (0016): repeated as kMaskVerticesPerView in frame_synthesis.hlsl.
static_assert(kMaskVerticesPerView == 3072U,
              "update kMaskVerticesPerView in frame_synthesis.hlsl as well");
constexpr UINT kUavDescriptorCount = 3;
constexpr UINT kDescriptorBlockSize =
    kSrvDescriptorCount + kUavDescriptorCount;
// DCS Control (0031): one block more, after the views' blocks, for the cockpit
// mask's resample (t0/t1 the two frames' masks, u0 the resampled mask).
constexpr UINT kCockpitMaskBlock = kMaxReprojectionViews;
constexpr UINT kDescriptorCount =
    kDescriptorBlockSize * (kMaxReprojectionViews + 1U);
// DCS Control (0057): 0033's still tiles are gone with [ofxr]
// fast_composition. The block after the cockpit mask's that held their
// classification stays reserved (allocated with dcs_motion only), so the MVs'
// block below keeps its place in the slot heap.
// DCS Control (0036): with [ofxr] dcs_motion, one block more after that
// reserved one: the MVs' resample and scatter (t0 the MV copy, t1 the class
// copy, t2 the resampled motion; u0 the resampled motion, u1 the scatter).
constexpr UINT kDcsMotionBlock = kMaxReprojectionViews + 2U;
// HUD fix: per view the still mask's slices (frame_synthesis.hlsl,
// kStillMaskSlices), its format, and its passes' constants (GameMotionPadding).
constexpr UINT kStillMaskSlicesPerView = 6;
constexpr UINT kStillMaskMips = 5;
constexpr std::array<UINT, kUavDescriptorCount> kStillMaskUavMips{0U, 3U, 4U}; // u0-u2 of the passes
constexpr DXGI_FORMAT kStillMaskFormat = DXGI_FORMAT_R8_UINT;
constexpr UINT kStillMaskParityBit = 1U;
// From the last pass to the last composition: drawn with, and copied from.
constexpr D3D12_RESOURCE_STATES kStillMaskReadState =
    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_COPY_SOURCE;
constexpr UINT kStillMaskAgedBit = 2U;
constexpr UINT kStillMaskCoarse = 1U << (kStillMaskMips - 1U); // mask texels a coarse tile is wide
// Its global bits and count of tiles (ReduceStillMask), three texels a view,
// in the readback buffer: a region per work slot and view.
constexpr UINT kStillMaskGlobalSlice = 3;
constexpr UINT kStillMaskGlobalTexels = 3;
constexpr UINT kStillMaskReadbackBytes = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
// DCS Control (0123): each NVIDIA composition and its _extras twin (the same
// entry point with the quality options compiled in).
struct ExtrasShader {
    const void* plain;
    const void* extras;
    SIZE_T extras_size;
    // DCS Control (0130): the _cover twin (the compositions with DCS's MVs; null for the others, which have no
    // dcs_motion_cover code: a cover-only pair composes with the plain one there).
    const void* cover;
    SIZE_T cover_size;
    // HUD fix: the _hud twins: the light one ([0], with the _cover twins' options compiled in and no others) and the one
    // with every quality option ([1]).
    std::array<D3D12_SHADER_BYTECODE, 2> hud;
};
#define XRFG_HUD_TWINS(name) \
    {{{name##_hud, sizeof(name##_hud)}, {name##_hud_extras, sizeof(name##_hud_extras)}}}
#define XRFG_EXTRAS_TWIN(name) ExtrasShader{name, name##_extras, sizeof(name##_extras), nullptr, 0, XRFG_HUD_TWINS(name)}
#define XRFG_COVER_TWIN(name) \
    ExtrasShader{name, name##_extras, sizeof(name##_extras), name##_cover, sizeof(name##_cover), XRFG_HUD_TWINS(name)}
const std::array kExtrasShaders{
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_synthesize_midpoint_pixel_shader),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_bidirectional_synthesize_midpoint_pixel_shader),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_fast_synthesize_midpoint_pixel_shader),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_triple_synthesize_midpoint_pixel_shader),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_triple_fast_synthesize_midpoint_pixel_shader),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_synthesize_midpoint_pixel_shader_masked),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_fast_synthesize_midpoint_pixel_shader_masked),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_triple_synthesize_midpoint_pixel_shader_masked),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_synthesize_midpoint_pixel_shader_masked_depth),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_depth),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_fast_synthesize_midpoint_pixel_shader_masked_depth),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_triple_synthesize_midpoint_pixel_shader_masked_depth),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_depth),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_depth),
    XRFG_EXTRAS_TWIN(g_xrfg_nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth),
    XRFG_COVER_TWIN(g_xrfg_nvidia_synthesize_midpoint_pixel_shader_masked_motion),
    XRFG_COVER_TWIN(g_xrfg_nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_motion),
    XRFG_COVER_TWIN(g_xrfg_nvidia_fast_synthesize_midpoint_pixel_shader_masked_motion),
    XRFG_COVER_TWIN(g_xrfg_nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_motion),
    XRFG_COVER_TWIN(g_xrfg_nvidia_triple_synthesize_midpoint_pixel_shader_masked_motion),
    XRFG_COVER_TWIN(g_xrfg_nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_motion),
    XRFG_COVER_TWIN(g_xrfg_nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_motion),
    XRFG_COVER_TWIN(g_xrfg_nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_motion),
    XRFG_COVER_TWIN(g_xrfg_nvidia_synthesize_midpoint_pixel_shader_masked_depth_motion),
    XRFG_COVER_TWIN(g_xrfg_nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion),
    XRFG_COVER_TWIN(g_xrfg_nvidia_fast_synthesize_midpoint_pixel_shader_masked_depth_motion),
    XRFG_COVER_TWIN(g_xrfg_nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion),
    XRFG_COVER_TWIN(g_xrfg_nvidia_triple_synthesize_midpoint_pixel_shader_masked_depth_motion),
    XRFG_COVER_TWIN(g_xrfg_nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion),
    XRFG_COVER_TWIN(g_xrfg_nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_depth_motion),
    XRFG_COVER_TWIN(g_xrfg_nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion)
};
#undef XRFG_EXTRAS_TWIN
#undef XRFG_COVER_TWIN
#undef XRFG_HUD_TWINS
[[nodiscard]] const ExtrasShader* find_extras_shader(const void* plain) noexcept {
    for (const ExtrasShader& shader : kExtrasShaders) {
        if (shader.plain == plain) return &shader;
    }
    return nullptr;
}
constexpr UINT kNvidiaTimestampPackBegin = 0;
constexpr UINT kNvidiaTimestampPackEnd = 1;
// DCS Control (0235): no mark between the eyes' optical flows (see
// execute_nvidia_and_signal). Every index here is written by every timed NVIDIA
// pair: they are resolved together, and an unwritten query may not be.
constexpr UINT kNvidiaTimestampCompositionBegin = 2;
constexpr UINT kNvidiaTimestampCompositionEnd = 3;
// Two more, written by both backends, bracketing all of a pair's GPU work.
// The NVIDIA stage marks above stay as they are; these exist so the
// FidelityFX path is measurable too, and so the span can be reported as
// absolute times rather than only as a duration.
constexpr UINT kSpanBegin = 4;
constexpr UINT kSpanEnd = 5;
// DCS VR Control (0010): around the smooth cursor's detection passes.
constexpr UINT kCursorBegin = 6;
constexpr UINT kCursorEnd = 7;
constexpr UINT kTimestampCount = 8;
constexpr float kPositionToleranceMeters = 1.0e-4F;
constexpr float kCameraTolerance = 1.0e-5F;
constexpr D3D12_RESOURCE_STATES kShaderReadState =
    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

[[nodiscard]] bool same_device(
    ID3D12Device* expected,
    ID3D12DeviceChild* object) noexcept {
    if (expected == nullptr || object == nullptr) {
        return false;
    }

    ComPtr<ID3D12Device> actual;
    if (FAILED(object->GetDevice(IID_PPV_ARGS(actual.GetAddressOf())))) {
        return false;
    }

    ComPtr<IUnknown> expected_identity;
    ComPtr<IUnknown> actual_identity;
    return SUCCEEDED(expected->QueryInterface(IID_PPV_ARGS(expected_identity.GetAddressOf()))) &&
           SUCCEEDED(actual->QueryInterface(IID_PPV_ARGS(actual_identity.GetAddressOf()))) &&
           expected_identity.Get() == actual_identity.Get();
}

[[nodiscard]] bool same_adapter(
    ID3D12Device* expected,
    ID3D12DeviceChild* object) noexcept {
    if (expected == nullptr || object == nullptr) {
        return false;
    }
    ComPtr<ID3D12Device> actual;
    if (FAILED(object->GetDevice(IID_PPV_ARGS(actual.GetAddressOf())))) {
        return false;
    }
    const LUID expected_luid = expected->GetAdapterLuid();
    const LUID actual_luid = actual->GetAdapterLuid();
    return expected_luid.HighPart == actual_luid.HighPart &&
           expected_luid.LowPart == actual_luid.LowPart;
}

// DCS Control (0267): FidelityFxSeed's clock.
[[nodiscard]] std::int64_t steady_now_ns() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The optical-flow input scale in percent, for the flight log.
[[nodiscard]] constexpr std::uint64_t input_scale_percent(D3D12OpticalFlowInputScale scale) noexcept {
    const NvidiaInputScaleRatio ratio = nvidia_input_scale_ratio(scale);
    return 100U * ratio.numerator / ratio.denominator;
}

[[nodiscard]] bool copy_compatible(
    const D3D12_RESOURCE_DESC& left,
    const D3D12_RESOURCE_DESC& right) noexcept {
    return left.Dimension == right.Dimension &&
           left.Width == right.Width &&
           left.Height == right.Height &&
           left.DepthOrArraySize == right.DepthOrArraySize &&
           left.MipLevels == right.MipLevels &&
           left.Format == right.Format &&
           left.SampleDesc.Count == right.SampleDesc.Count &&
           left.SampleDesc.Quality == right.SampleDesc.Quality &&
           left.Layout == right.Layout;
}

[[nodiscard]] bool compatible_view_format(
    DXGI_FORMAT resource_format,
    DXGI_FORMAT view_format) noexcept {
    switch (view_format) {
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            return resource_format == DXGI_FORMAT_R8G8B8A8_TYPELESS ||
                   resource_format == view_format;
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            return resource_format == DXGI_FORMAT_B8G8R8A8_TYPELESS ||
                   resource_format == view_format;
        default:
            return false;
    }
}

[[nodiscard]] DXGI_FORMAT motion_vector_view_format(DXGI_FORMAT format) noexcept {
    switch (format) {
    case DXGI_FORMAT_R16G16_FLOAT:
    case DXGI_FORMAT_R16G16_SNORM:
    case DXGI_FORMAT_R16G16_UNORM:
    case DXGI_FORMAT_R32G32_FLOAT:
        return format;
    case DXGI_FORMAT_R16G16_TYPELESS:
        return DXGI_FORMAT_R16G16_FLOAT;
    case DXGI_FORMAT_R32G32_TYPELESS:
        return DXGI_FORMAT_R32G32_FLOAT;
    default:
        return DXGI_FORMAT_UNKNOWN;
    }
}

[[nodiscard]] D3D12_RESOURCE_BARRIER transition_barrier(
    ID3D12Resource* resource,
    D3D12_RESOURCE_STATES before,
    D3D12_RESOURCE_STATES after) noexcept {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    return barrier;
}

[[nodiscard]] D3D12_RESOURCE_BARRIER uav_barrier(
    ID3D12Resource* resource) noexcept {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.UAV.pResource = resource;
    return barrier;
}

[[nodiscard]] D3D12_HEAP_PROPERTIES default_heap_properties(
    UINT node_mask) noexcept {
    D3D12_HEAP_PROPERTIES properties{};
    properties.Type = D3D12_HEAP_TYPE_DEFAULT;
    properties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    properties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    properties.CreationNodeMask = node_mask == 0 ? 1U : node_mask;
    properties.VisibleNodeMask = properties.CreationNodeMask;
    return properties;
}

[[nodiscard]] D3D12_RESOURCE_DESC texture2d_description(
    UINT width,
    UINT height,
    DXGI_FORMAT format,
    D3D12_RESOURCE_FLAGS flags) noexcept {
    D3D12_RESOURCE_DESC description{};
    description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    description.Alignment = 0;
    description.Width = width;
    description.Height = height;
    description.DepthOrArraySize = 1;
    description.MipLevels = 1;
    description.Format = format;
    description.SampleDesc.Count = 1;
    description.SampleDesc.Quality = 0;
    description.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    description.Flags = flags;
    return description;
}

[[nodiscard]] HRESULT ffx_result(FfxErrorCode result) noexcept {
    return result == FFX_OK ? S_OK : E_FAIL;
}

[[nodiscard]] HRESULT nvidia_result(NV_OF_STATUS result) noexcept {
    return result == NV_OF_SUCCESS
               ? S_OK
               : MAKE_HRESULT(
                     SEVERITY_ERROR,
                     FACILITY_ITF,
                     static_cast<unsigned>(result) & 0xffffU);
}

[[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE offset_cpu_handle(
    D3D12_CPU_DESCRIPTOR_HANDLE handle,
    UINT index,
    UINT increment) noexcept {
    handle.ptr += static_cast<SIZE_T>(index) * increment;
    return handle;
}

[[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE offset_gpu_handle(
    D3D12_GPU_DESCRIPTOR_HANDLE handle,
    UINT index,
    UINT increment) noexcept {
    handle.ptr += static_cast<UINT64>(index) * increment;
    return handle;
}

struct CameraMapping {
    std::array<float, 4> target_to_source_rotation{};
    std::array<float, 4> source_tangents{};
    std::array<float, 4> target_tangents{};
    std::array<float, 4> source_rect{};
    std::array<float, 4> target_rect{};
};

struct SynthesisParameters {
    UINT width{};
    UINT height{};
    UINT array_size{};
    UINT packed_width{};
    UINT packed_height{};
    UINT packed_eye_stride{};
    UINT flow_width{};
    UINT flow_height{};
    UINT flow_block_size{};
    UINT view_index{};
    UINT use_game_motion{};
    UINT game_motion_padding{};
    std::array<float, 4> game_motion_rect{};
    std::array<float, 2> game_motion_scale{};
    std::array<float, 2> game_motion_jitter_delta{};
    std::array<CameraMapping, kMaxReprojectionViews> previous_mappings{};
    UINT slice{};
    // Bit 0 is the repeated-capture flag; bits 8-23 carry the synthetic's
    // position between the two captures in 1/65535ths. They share a slot
    // because the root signature is full - see the assert below.
    UINT synthesis_flags{};
};

// Packs the synthetic's position between the two captures into the spare
// bits of synthesis_flags. Zero is reserved for "not set", which the shader
// decodes as the old fixed midpoint, so a half that rounds to zero is nudged
// rather than silently meaning something else.
[[nodiscard]] constexpr UINT packed_synthesis_fraction(float fraction) noexcept {
    const float clamped = fraction < 0.0F ? 0.0F : (fraction > 1.0F ? 1.0F : fraction);
    UINT packed = static_cast<UINT>(clamped * 65535.0F + 0.5F);
    if (packed == 0U) {
        packed = 1U;
    }
    return packed << 8U;
}

// DCS Control (0030): SynthesisFlags bit 2, the NVIDIA composition's
// moving-edge following (frame_synthesis.hlsl). Bits 0-7 survive the
// per-output fraction updates, which keep the low byte.
// DCS Control (0057): bit 3 (the occlusion choice, nvidia_occlusion_aware=2)
// and bit 5 (that outside the cockpit mask, =3) are gone.
constexpr UINT kSynthesisMovingEdgeFlag = 4U;
// Foveated layers (`[ofxr] foveated_layers`): bit 3 again, with a new
// meaning: the synthetic's alpha is the current frame's at the very pixel
// (frame_synthesis.hlsl, foveated_alpha). Every composition reads it, the 3X
// pass and the cursor pass included.
constexpr UINT kSynthesisFoveatedAlphaFlag = 8U;
// Foveated layers (`[ofxr] foveated_uncovered_alpha`): bits 24-30, the width
// in pixels of the ramp that takes a focus synthetic's alpha to 0 where the
// previous focus image does not cover it (frame_synthesis.hlsl,
// foveated_cover); 0 = off. Above the fraction's bits, so the per-output
// fraction updates keep them as well as the low byte (kSynthesisKeptBits).
constexpr UINT kSynthesisFoveatedUncoveredShift = 24U;
// DCS Control (0092): 63, not the key's 64, so that bit 30 is free for
// kSynthesisFoveatedPremultipliedFlag (a ramp of 63 pixels for 64 is the
// only change, and the app does not write the key).
constexpr UINT kSynthesisFoveatedUncoveredMax = 63U;
// DCS Control (0092): bit 30, the focus layer is submitted with premultiplied
// colour (XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT without
// XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT, Quad Views'
// dcsvr_two_layers_alpha 1 or 2): foveated_alpha scales the colour by the same
// factor as the alpha it sets (frame_synthesis.hlsl). Focus swapchains only,
// with bit 3; kept by the fraction updates (inside kSynthesisKeptBits).
constexpr UINT kSynthesisFoveatedPremultipliedFlag = 1U << 30;
// Round 6: bit 5 (free since 0057), `[ofxr] foveated_uncovered_exact`: the
// ramp by the pixel's own cover alone. Bit 31, `[ofxr]
// foveated_uncovered_fill`: the uncovered zone filled from the current frame
// (frame_synthesis.hlsl, foveated_fill). Both only on a focus swapchain; both
// kept by the fraction updates (bit 5 is in the low byte).
constexpr UINT kSynthesisFoveatedExactFlag = 32U;
constexpr UINT kSynthesisFoveatedFillFlag = 0x80000000U;
constexpr UINT kSynthesisKeptBits =
    0xFFU | (0x7FU << kSynthesisFoveatedUncoveredShift) | kSynthesisFoveatedFillFlag;
// DCS Control (0031): bit 4, a cockpit mask is bound for this pair (t10);
// bits 6-7, the mask's cell, 4 << n pixels.
constexpr UINT kSynthesisCockpitMaskFlag = 16U;
constexpr UINT kSynthesisCockpitMaskCellShift = 6U;

// DCS Control (0031): cockpit_mask.hlsl's constants, in the 62 at b0.
struct CockpitMaskParameters {
    UINT output_width{};
    UINT output_height{};
    UINT cell{};
    // DCS Control (0034): the focus band's half width in target pixels, as
    // the bits of a float (flags bit 3).
    UINT focus_band_bits{};
    UINT slice{};
    UINT flags{};
    // DCS Control (0282): kHeadMeshLimitMetres, as the bits of a float (flags
    // bit 6).
    UINT head_limit_bits{};
    UINT padding1{};
    std::array<float, 4> target_rect{};
    std::array<float, 4> target_tangents{};
    std::array<float, 4> target_to_previous{};
    std::array<float, 4> current_rect{};
    std::array<float, 4> current_fov{};
    std::array<float, 4> previous_rect{};
    std::array<float, 4> previous_fov{};
    // DCS Control (0034): each frame's focus inset of the eye.
    std::array<float, 4> current_focus{};
    std::array<float, 4> previous_focus{};
    // DCS Control (0035): the cockpit camera's move between the two frames
    // (current camera's frame, metres) and the instant the resample solves
    // the 6DoF reprojection for.
    std::array<float, 4> depth_delta{};
    // DCS Control (0282): head_to_previous().
    std::array<float, 4> head_to_previous{0.0F, 0.0F, 0.0F, 1.0F};
};
static_assert(sizeof(CockpitMaskParameters) == sizeof(UINT) * 52U);
static_assert(sizeof(CockpitMaskParameters) <= sizeof(UINT) * 62U);
// DCS Control (0034): cockpit_mask.hlsl's Flags bits 2 (the cockpit's
// same-pixel rule off for the eye: head translation) and 3 (the focus band).
constexpr UINT kCockpitMaskParallaxFlag = 4U;
constexpr UINT kCockpitMaskFocusBandFlag = 8U;
// DCS Control (0034): the target-view mask's format: the mask and the focus
// band's confidence (cockpit_mask.hlsl).
constexpr DXGI_FORMAT kCockpitMaskTargetFormat = DXGI_FORMAT_R8G8_UNORM;
// DCS Control (0035): cockpit_mask.hlsl's Flags bits 4 and 5 (the current and
// the previous frame's depth of the eye, set together); the target-view mask
// a pair with depth writes instead (x and y as kCockpitMaskTargetFormat's, z
// and w the current and previous frame's cockpit depth along the target
// view's axis in metres: negative at a cockpit edge, 0 none); the source
// depth's format; the resample's counters (cumulative cells: masked with both
// frames' depth, masked without), copied per work slot to a readback region.
constexpr UINT kCockpitMaskDepthFlags = 48U;
// DCS Control (0282): cockpit_mask.hlsl's Flags bit 6: cockpit geometry nearer
// than this in both frames at one tangent of the eye moves with the head (the
// AH-64D's monocle). The AH-64D's helmet model reaches 156 mm ahead of its
// origin, and DCS puts that 81 mm behind the eyes: nothing of it is further
// than about 75 mm; no part of a cockpit is that near an eye.
constexpr UINT kCockpitMaskHeadMeshFlag = 64U;
// Where geometry fixed to the head stands in the previous frame's view, from its direction in the current one
// (D3D12ReprojectionView::ahead): the same direction, bit for bit, while no view was turned ahead.
[[nodiscard]] std::array<float, 4> head_to_previous(
    const D3D12ReprojectionView& previous, const D3D12ReprojectionView& current) noexcept {
    const auto turn = helmet_head_lock::target_to_display({previous.ahead.x, previous.ahead.y, previous.ahead.z, previous.ahead.w},
        {current.ahead.x, current.ahead.y, current.ahead.z, current.ahead.w});
    return turn ? std::array<float, 4>{turn->x, turn->y, turn->z, turn->w} : std::array<float, 4>{0.0F, 0.0F, 0.0F, 1.0F};
}
constexpr float kHeadMeshLimitMetres = 0.12F;
// Pairs the head-mesh pass stays on after the resample last counted such
// geometry (read back a pair or two later): without any, no pass is drawn.
constexpr UINT kHeadMeshHoldPairs = 240U;
constexpr DXGI_FORMAT kCockpitDepthTargetFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr DXGI_FORMAT kCockpitDepthSourceFormat = DXGI_FORMAT_R16G16_FLOAT;
constexpr UINT kCockpitDepthCounterBytes = 16;
constexpr UINT kCockpitDepthReadbackStride = 64;

// DCS Control (0036): dcs_motion.hlsl's constants, in the 62 at b0.
struct DcsMotionParameters {
    UINT output_width{};
    UINT output_height{};
    UINT cell{};
    UINT slice{};
    // Bit 0 the class copy is bound, bit 1 its composition bits are unknown.
    UINT flags{};
    UINT outputs{};
    float fraction0{};
    float fraction1{};
    std::array<float, 4> target_rect{};
    std::array<float, 4> target_tangents{};
    std::array<float, 4> target_to_previous{};
    std::array<float, 4> source_rect{};
    std::array<float, 4> source_fov{};
    std::array<float, 4> offset{};
    // DCS Control (0128): [ofxr] dcs_motion_focus. The focus view's MV rect
    // and fovTan, what its raw MV takes to be the true motion, and the flags:
    // bit 0 the fine grid (`cell` 4 px; the periphery's cells
    // `periphery_cell` pixels, duplicated on it), bit 1 the focus view's MVs
    // bound, bit 2 its composition bits unknown, bit 3 its depth plane (t3).
    std::array<float, 4> focus_rect{};
    std::array<float, 4> focus_fov{};
    std::array<float, 2> focus_offset{};
    UINT focus_flags{};
    UINT periphery_cell{};
    // DCS Control (0130): the pair's previous frame's focus fovTan (zeros:
    // unknown, the shader then maps with focus_fov).
    std::array<float, 4> focus_prev_fov{};
};
static_assert(sizeof(DcsMotionParameters) == sizeof(UINT) * 48U && sizeof(DcsMotionParameters) <= sizeof(UINT) * 62U);
// DCS Control (0128): dcs_motion.hlsl's FocusFlags.
constexpr UINT kDcsMotionFocusFineGrid = 1U;
constexpr UINT kDcsMotionFocusBound = 2U;
constexpr UINT kDcsMotionFocusNoStencil = 4U;
constexpr UINT kDcsMotionFocusDepth = 8U;
// DCS Control (0130): dcs_motion.hlsl's Flags bit 2 (dcs_motion_cover in the
// resample), and the largest move of a focus view's tangents between the
// pair's frames, in its MV texels, for which its MVs are still used.
constexpr UINT kDcsMotionCoverFlag = 4U;
// Live round 2 (gate P1, fixed gaze): a focus view's fovTan is DCS's jittered projection's, so it moves by the DLSS
// jitter (0.5-1 focus texel) every frame while DCS's focus MVs match the CURRENT fovTan at both ends exactly (residual
// 0.000 px against the periphery's MVs): the residual keeps the current fovTan (focus_prev_fov stays zero), and a pair
// is refused only where the fovTan moved by more than the jitter can (the gaze moved the inset).
constexpr float kDcsMotionFocusMaxMoveTexels = 1.5F;
// The fine grid's cell, and the depth plane's place in the MVs' block (t3).
constexpr UINT kDcsMotionFineCell = 4U;
constexpr UINT kDcsMotionDepthSrvIndex = 3U;
// The scatter's key keeps 22 bits for the cell's index (dcs_motion.hlsl).
constexpr UINT64 kDcsMotionScatterCells = 1ULL << 22U;
// The composition's UseGameMotion bits (frame_synthesis.hlsl, XRFG_DCS_MOTION;
// the game-motion composition alone reads that field otherwise): bound for the
// view, the sky's MVs used, a test's MVs without checks, count this output,
// the cell (4 << n pixels, bits 4-5), the output (two passes, bit 8).
constexpr UINT kDcsMotionBoundBit = 1U;
constexpr UINT kDcsMotionSkyBit = 2U;
constexpr UINT kDcsMotionOnlyBit = 4U;
constexpr UINT kDcsMotionCountBit = 8U;
constexpr UINT kDcsMotionCellShift = 4U;
constexpr UINT kDcsMotionOutputBit = 256U;
// DCS Control (0128): the pair's grid is the fine one (bit 9), the
// periphery's own cell in bits 10-11 (frame_synthesis.hlsl,
// dcs_motion_reach_cell).
constexpr UINT kDcsMotionFineBit = 512U;
constexpr UINT kDcsMotionReachCellShift = 10U;
// The resampled motion (xy residual, z class, w surface), the scatter (a key
// per cell and output), and the composition's counters: 16 buckets of two
// uints (pixels along an MV, pixels back to the flow), one pixel in 256,
// copied per work slot to a readback region.
constexpr DXGI_FORMAT kDcsMotionTargetFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr DXGI_FORMAT kDcsMotionScatterFormat = DXGI_FORMAT_R32_UINT;
constexpr UINT kDcsMotionCounterBuckets = 16;
constexpr UINT kDcsMotionCounterBytes = kDcsMotionCounterBuckets * 8U;
constexpr UINT kDcsMotionSampledPixels = 256;
// DCS Control (0104): the quality options' shader bits (frame_synthesis.hlsl,
// kQuality*), in UseGameMotion bits 16-20 of the NVIDIA compositions
// (above the MVs' bits 0-8; the game-motion composition, the only other
// reader of that field, never gets them). kQualityLinearInputBit is no key:
// the frames are read through an sRGB view (decoded to linear light).
constexpr UINT kQualitySkyOcclusionBit = 1U << 16U;
constexpr UINT kQualityLinearInputBit = 1U << 17U;
constexpr UINT kQualityEdgeChoiceBit = 1U << 18U;
constexpr UINT kQualityMaskBandBit = 1U << 19U;
constexpr UINT kQualityHudGuardBit = 1U << 20U;
constexpr UINT kQualityCoverBit = 1U << 21U; // DCS Control (0130)
constexpr UINT kQualityShaderBits = 0x3FU << 16U;
// DCS Control (0141): sharp_composition's bit (frame_synthesis.hlsl,
// kSharpComposition): the compositions' frame reads (bilinear_*_source) take
// a clamped Catmull-Rom. Its code is compiled into the twins only (the plain
// compositions stay byte for byte as before: the branch alone, never taken,
// cost the composed 3X composition 8 %), so a pair with it binds a twin: the
// light _cover one where the composition has one, else _extras. Set in every
// composition (apply_quality), never in a pack (their constants are their
// own, use_game_motion 0).
constexpr UINT kSharpCompositionBit = 1U << 23U;
// DCS Control (0260): the same field in a pack's constants
// (frame_synthesis.hlsl, kPack*).
constexpr UINT kPackFillUncoveredBit = 1U;
constexpr UINT kPackEncodeSrgbBit = 2U; // DCS Control (0261)
// The ini keys and the option bits are one list (implicit_layer::kFgQualityKeys).
static_assert(implicit_layer::kFgQualityKeys.size() == 10U &&
    implicit_layer::kFgQualityKeys[8].bit == kFgQualityHeadMesh && // DCS Control (0282)
    (kFgQualityHeadMesh & kFgQualityAll) == 0U &&
    implicit_layer::kFgQualityKeys[0].bit == kFgQualitySkyOcclusion &&
    implicit_layer::kFgQualityKeys[1].bit == kFgQualityEdgeChoice &&
    implicit_layer::kFgQualityKeys[2].bit == kFgQualityMaskBand &&
    implicit_layer::kFgQualityKeys[3].bit == kFgQualityHudGuard &&
    implicit_layer::kFgQualityKeys[4].bit == kFgQualityCover &&
    implicit_layer::kFgQualityKeys[5].bit == kFgQualitySharpComposition && // DCS Control (0141)
    implicit_layer::kFgQualityKeys[6].bit == kFgQualityFlowInputFill && // DCS Control (0260)
    (kFgQualityFlowInputFill & kFgQualityAll) == 0U &&
    implicit_layer::kFgQualityKeys[7].bit == kFgQualityFlowInputSrgb && // DCS Control (0261)
    (kFgQualityFlowInputSrgb & kFgQualityAll) == 0U &&
    implicit_layer::kFgQualityKeys[9].bit == kFgQualityHudFix && // HUD fix
    (kFgQualityHudFix & kFgQualityAll) == 0U &&
    (kFgQualitySharpComposition & kFgQualityAll) == 0U &&
    (kFgQualitySkyOcclusion | kFgQualityEdgeChoice | kFgQualityMaskBand | kFgQualityHudGuard | kFgQualityCover) ==
        kFgQualityAll);
// The sky's MVs (the camera's motion at infinity, R70 T2) instead of its flow
// (the fixtures: a little closer to the true middle frame, and no worse).
constexpr bool kDcsMotionSkyDefault = true;
// The MVs' backoff: DCS Control (0040) moved it to the consumer, one for
// every eye (xrfg::DcsMotionBackoff).

constexpr UINT kSynthesisConstantCount =
    static_cast<UINT>(sizeof(SynthesisParameters) / sizeof(UINT));
static_assert(sizeof(CameraMapping) == sizeof(float) * 20U);
static_assert(sizeof(SynthesisParameters) == sizeof(UINT) * 62U);
static_assert(offsetof(SynthesisParameters, game_motion_rect) == sizeof(UINT) * 12U);
static_assert(offsetof(SynthesisParameters, game_motion_scale) == sizeof(UINT) * 16U);
static_assert(offsetof(SynthesisParameters, game_motion_jitter_delta) == sizeof(UINT) * 18U);
static_assert(offsetof(SynthesisParameters, previous_mappings) == sizeof(UINT) * 20U);
static_assert(offsetof(SynthesisParameters, slice) == sizeof(UINT) * 60U);
static_assert(kSynthesisConstantCount + 2U <= 64U);

// DCS VR Control (0010): the smooth cursor. Layouts mirror smooth_cursor.hlsl.
constexpr UINT kCursorTemplateTexels =
    kD3D12CursorTemplateSize * kD3D12CursorTemplateSize;
constexpr UINT kCursorSamplesPerTemplate = 64;
constexpr UINT kCursorSampleBase = kD3D12MaxCursorTemplates * kCursorTemplateTexels;
constexpr UINT kCursorInfoBase =
    kCursorSampleBase + kD3D12MaxCursorTemplates * kCursorSamplesPerTemplate;
// DCS Control (0082): then, per template, the mean colour of its opaque
// texels (smooth_cursor.hlsl, kColourBase).
constexpr UINT kCursorColourBase = kCursorInfoBase + kD3D12MaxCursorTemplates;
constexpr UINT kCursorTemplateWords = kCursorColourBase + kD3D12MaxCursorTemplates;
constexpr UINT kCursorStateWords = 1024;
// The tiles one detection can visit (smooth_cursor.hlsl kMaxListEntries),
// each with a candidate per template.
constexpr UINT kCursorListEntries = 400;
constexpr UINT kCursorStatsBase = 192;
constexpr UINT kCursorStatsWords = 16; // 13 before: 0082's kStatPicked, round 8's three counters in two words
static_assert(kCursorStatsWords * sizeof(std::uint32_t) <= 64U); // one slot's readback region
constexpr UINT kCursorTileSize = 32;
// (0011) The diagnostic capture's layout (smooth_cursor.hlsl CursorCaptureCS).
constexpr UINT kCaptureHeaderWords = 64;
constexpr UINT kCaptureCrop = 384;
constexpr UINT kCaptureOverviewMax = 720;
constexpr UINT kCaptureWords =
    kCaptureHeaderWords + 2U * kCaptureCrop * kCaptureCrop + kCaptureOverviewMax * kCaptureOverviewMax;
constexpr UINT kCursorNoEntry = 2;

struct CursorParameters {
    UINT width{};
    UINT height{};
    UINT flags{};
    UINT template_count{};
    UINT entry_index{};
    UINT track_index{kCursorNoEntry};
    UINT tiles_x{};
    UINT tiles_y{};
    std::array<float, 2> mouse_delta{};
    // The views (bits 0-7) and each one's array slice (8-15, 16-23).
    UINT view_info{};
    float enlarge{}; // foveated layers, round 8 (padding before)
    std::array<CameraMapping, kMaxReprojectionViews> mappings{};
};
constexpr UINT kCursorConstantCount =
    static_cast<UINT>(sizeof(CursorParameters) / sizeof(UINT));
static_assert(sizeof(CursorParameters) == sizeof(UINT) * 52U);
static_assert(offsetof(CursorParameters, mappings) == sizeof(UINT) * 12U);
// One table, four root descriptors and the constants.
static_assert(1U + 2U * 4U + kCursorConstantCount <= 64U);
// DCS Control (0082): D3D12SmoothCursorOptions::follow_mouse.
constexpr UINT kCursorFlagFollowMouse = 64U;
// With it: the place the cursor is believed at is out of date (plan_cursor).
constexpr UINT kCursorFlagBeliefStale = 128U;
// Foveated layers: the pixels per tangent at which the game's cockpit cursor
// image (32 texels over about 2 degrees) is 80 pixels across, scale step
// 2.52 of the detection's ladder (plan_foveated_cursor).
constexpr float kCursorNominalDensity = 2117.0F;
constexpr UINT kCursorFlagLinear = 1U;
constexpr UINT kCursorFlagPrevious = 2U;
constexpr UINT kCursorFlagMouseKnown = 4U;
// Foveated layers, round 4 (smooth_cursor.hlsl, Flags bit 3): the views'
// fields of view may differ between the two frames (the focus layer's box
// follows the gaze), so the view-locked cursor's place in the other frame is
// found by its tangents, and the gate also writes its record as tangents for
// the periphery layer's synthesizer (CursorImportCS). Never set otherwise.
constexpr UINT kCursorFlagFoveatedFocus = 8U;
// Round 8: CursorImportCS after the layer's own detection (its own record
// stays where it agrees with the one followed).
constexpr UINT kCursorFlagRefine = 32U;

[[nodiscard]] bool srgb_view_format(DXGI_FORMAT format) noexcept {
    return format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
           format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
}

[[nodiscard]] float cursor_template_luma(std::uint32_t rgba) noexcept {
    return (0.2126F * static_cast<float>(rgba & 0xffU) +
            0.7152F * static_cast<float>((rgba >> 8U) & 0xffU) +
            0.0722F * static_cast<float>((rgba >> 16U) & 0xffU)) / 255.0F;
}

// The words the detection reads for the templates: their texels, up to 64
// sample positions each (spread over the shape, the even ones first so the
// first 32 are the coarse pass's) and each one's sample count. A template
// with inner contrast samples its opaque texels and is matched on their
// brightness; one of a single colour samples 40 of its opaque texels and 24
// of the transparent ring around them, weighted 255 and 0 in bits 16-23, and
// is matched on that shape (info bit 16). A template with fewer than eight
// opaque texels has a count of 0: it is never matched, but lends its shape.
// DCS Control (0082), `far_ring` (D3D12SmoothCursorOptions::follow_mouse): a
// single-colour template's ring is taken three texels out instead of right
// beside its opaque texels. The game draws the cockpit cursor fatter and
// softer than its image wherever the image is a near surface's or comes from
// a coarser layer (bars of 7 to 8 pixels for 5): the ring beside the bars
// then lands on the bar's skirt and the match fails (0.52-0.64 measured on
// real frames, 0.87-0.92 with the far ring; 0.97 against 0.99 on the sky).
[[nodiscard]] std::vector<std::uint32_t> cursor_template_words(
    const std::vector<D3D12CursorTemplate>& templates,
    std::uint32_t* matchable,
    bool far_ring = false) {
    std::vector<std::uint32_t> words(kCursorTemplateWords, 0U);
    std::uint32_t usable = 0;
    const std::size_t count = std::min<std::size_t>(
        templates.size(), kD3D12MaxCursorTemplates);
    for (std::size_t index = 0; index < count; ++index) {
        const auto& texels = templates[index].rgba;
        std::copy(texels.begin(), texels.end(),
            words.begin() + static_cast<std::ptrdiff_t>(index * kCursorTemplateTexels));
        constexpr std::uint32_t kSize = kD3D12CursorTemplateSize;
        const auto alpha = [&](int x, int y) {
            return x < 0 || y < 0 || x >= static_cast<int>(kSize) || y >= static_cast<int>(kSize)
                ? 0U
                : texels[static_cast<std::size_t>(y) * kSize + static_cast<std::size_t>(x)] >> 24U;
        };
        std::vector<std::uint32_t> opaque;
        std::vector<std::uint32_t> ring;
        std::vector<std::uint32_t> distant; // (0082) three texels from the nearest opaque one, none nearer
        std::vector<std::uint32_t> rim;     // (0082) half-transparent, beside an opaque one
        std::array<std::uint64_t, 3> colour_sum{};
        const auto opaque_within = [&](int x, int y, int reach) {
            for (int dy = -reach; dy <= reach; ++dy) {
                for (int dx = -reach; dx <= reach; ++dx) {
                    if (alpha(x + dx, y + dy) >= 192U) {
                        return true;
                    }
                }
            }
            return false;
        };
        for (std::uint32_t texel = 0; texel < kCursorTemplateTexels; ++texel) {
            const int x = static_cast<int>(texel % kSize);
            const int y = static_cast<int>(texel / kSize);
            if (alpha(x, y) >= 192U) {
                opaque.push_back(texel);
                colour_sum[0] += texels[texel] & 0xffU;
                colour_sum[1] += (texels[texel] >> 8U) & 0xffU;
                colour_sum[2] += (texels[texel] >> 16U) & 0xffU;
            } else if (alpha(x, y) == 0U &&
                       (alpha(x - 1, y) >= 192U || alpha(x + 1, y) >= 192U ||
                        alpha(x, y - 1) >= 192U || alpha(x, y + 1) >= 192U)) {
                ring.push_back(texel);
            } else if (far_ring && alpha(x, y) == 0U && opaque_within(x, y, 3) && !opaque_within(x, y, 2)) {
                distant.push_back(texel);
            } else if (far_ring && alpha(x, y) != 0U &&
                       (alpha(x - 1, y) >= 192U || alpha(x + 1, y) >= 192U ||
                        alpha(x, y - 1) >= 192U || alpha(x, y + 1) >= 192U)) {
                rim.push_back(texel);
            }
        }
        if (!opaque.empty()) {
            const std::uint64_t n = opaque.size();
            words[kCursorColourBase + index] = static_cast<std::uint32_t>(
                (colour_sum[0] / n) | ((colour_sum[1] / n) << 8U) | ((colour_sum[2] / n) << 16U));
        }
        const auto spread_out = [](const std::vector<std::uint32_t>& from, std::size_t wanted) {
            std::vector<std::uint32_t> chosen;
            wanted = std::min(wanted, from.size());
            for (std::size_t sample = 0; sample < wanted; ++sample) {
                chosen.push_back(from[sample * from.size() / wanted]);
            }
            return chosen;
        };
        // Inner contrast: the opaque texels' brightness varies enough to
        // match on alone.
        float sum = 0.0F;
        float sum_squares = 0.0F;
        const std::vector<std::uint32_t> inner = spread_out(opaque, kCursorSamplesPerTemplate);
        for (const std::uint32_t texel : inner) {
            const float value = cursor_template_luma(texels[texel]);
            sum += value;
            sum_squares += value * value;
        }
        const float n = static_cast<float>(std::max<std::size_t>(inner.size(), 1U));
        const float mean = sum / n;
        const bool contrast = inner.size() >= 8U &&
            sum_squares - n * mean * mean >= n * 4.0e-3F;
        const bool shape = !contrast && opaque.size() >= 8U && ring.size() >= 8U;
        // (0082) The far ring cannot tell the sprite's size: a template steps
        // too small, laid inside a cross, has its ring on the background as
        // the right one has (0.99 at step 2.0 for a cross of step 2.52: the
        // redraw then moved a cross with its arms cut short). The image's
        // own half-transparent rim texels (the yellow cross's dark end caps)
        // are what lies right beyond the sprite: up to eight of them are
        // sampled too, marked with weight 1. They take no part in the match
        // (as ring samples they cost a soft cross 0.1 of its score); they
        // say whether the template is too small: then they lie on the sprite
        // (smooth_cursor.hlsl, follow_score's `undersize`).
        std::size_t rim_samples = 0;
        if (shape && distant.size() >= 8U) {
            ring = distant;
            rim_samples = std::min<std::size_t>(rim.size(), 8U);
        }
        // (texel, weight) pairs in raster order, then the even ones first.
        std::vector<std::pair<std::uint32_t, std::uint32_t>> chosen;
        if (contrast) {
            for (const std::uint32_t texel : inner) {
                chosen.emplace_back(texel, 255U);
            }
        } else if (shape) {
            for (const std::uint32_t texel : spread_out(opaque, 40U)) {
                chosen.emplace_back(texel, 255U);
            }
            for (const std::uint32_t texel : spread_out(rim, rim_samples)) {
                chosen.emplace_back(texel, 1U);
            }
            for (const std::uint32_t texel :
                 spread_out(ring, kCursorSamplesPerTemplate - chosen.size())) {
                chosen.emplace_back(texel, 0U);
            }
            std::sort(chosen.begin(), chosen.end());
        }
        std::vector<std::pair<std::uint32_t, std::uint32_t>> ordered;
        for (std::size_t sample = 0; sample < chosen.size(); sample += 2) {
            ordered.push_back(chosen[sample]);
        }
        for (std::size_t sample = 1; sample < chosen.size(); sample += 2) {
            ordered.push_back(chosen[sample]);
        }
        for (std::size_t sample = 0; sample < ordered.size(); ++sample) {
            const std::uint32_t texel = ordered[sample].first;
            words[kCursorSampleBase + index * kCursorSamplesPerTemplate + sample] =
                (texel % kSize) | ((texel / kSize) << 8U) | (ordered[sample].second << 16U);
        }
        words[kCursorInfoBase + index] = static_cast<std::uint32_t>(ordered.size()) |
            (shape ? 0x10000U : 0U);
        usable += contrast || shape ? 1U : 0U;
    }
    if (matchable != nullptr) {
        *matchable = usable;
    }
    return words;
}

// DCS VR Control (0011): one diagnostic capture's files (see
// D3D12SmoothCursorOptions::capture_directory).
void write_cursor_capture_files(
    const std::vector<std::uint32_t>& capture,
    const std::filesystem::path& directory,
    std::uint32_t index) noexcept {
    try {
        const std::uint32_t* words = capture.data();
        if (words[0] == 0x43535243U) {
            const std::wstring stem = L"cursor-capture-" + std::to_wstring(GetCurrentProcessId()) +
                L"-" + std::to_wstring(index);
            const auto bmp = [&](const wchar_t* suffix, const std::uint32_t* pixels,
                                 UINT width, UINT height, UINT stride) {
                const UINT row = (width * 3U + 3U) & ~3U;
                std::vector<std::uint8_t> file(54U + static_cast<std::size_t>(row) * height, 0U);
                const auto put32 = [&](std::size_t at, std::uint32_t value) {
                    for (int b = 0; b < 4; ++b) file[at + b] = static_cast<std::uint8_t>(value >> (8 * b));
                };
                file[0] = 'B'; file[1] = 'M';
                put32(2, static_cast<std::uint32_t>(file.size())); put32(10, 54); put32(14, 40);
                put32(18, width); put32(22, height);
                file[26] = 1; file[28] = 24;
                put32(34, row * height);
                for (UINT y = 0; y < height; ++y) {
                    std::uint8_t* out = file.data() + 54 + static_cast<std::size_t>(height - 1U - y) * row;
                    for (UINT x = 0; x < width; ++x) {
                        const std::uint32_t rgba = pixels[static_cast<std::size_t>(y) * stride + x];
                        out[x * 3U] = static_cast<std::uint8_t>(rgba >> 16U);
                        out[x * 3U + 1U] = static_cast<std::uint8_t>(rgba >> 8U);
                        out[x * 3U + 2U] = static_cast<std::uint8_t>(rgba);
                    }
                }
                HANDLE handle = CreateFileW((directory / (stem + suffix)).c_str(),
                    GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (handle != INVALID_HANDLE_VALUE) {
                    DWORD written = 0;
                    WriteFile(handle, file.data(), static_cast<DWORD>(file.size()), &written, nullptr);
                    CloseHandle(handle);
                }
            };
            const std::uint32_t* crops = words + kCaptureHeaderWords;
            bmp(L"-previous.bmp", crops, kCaptureCrop, kCaptureCrop, kCaptureCrop);
            bmp(L"-current.bmp", crops + kCaptureCrop * kCaptureCrop, kCaptureCrop, kCaptureCrop, kCaptureCrop);
            const UINT overview_width = std::min<UINT>(words[2] & 0xffffU, kCaptureOverviewMax);
            const UINT overview_height = std::min<UINT>(words[2] >> 16U, kCaptureOverviewMax);
            if (overview_width != 0U && overview_height != 0U) {
                bmp(L"-overview.bmp", crops + 2U * kCaptureCrop * kCaptureCrop,
                    overview_width, overview_height, kCaptureOverviewMax);
            }
            float values[8]{};
            std::memcpy(values, words + 6, sizeof(values));
            float rect[4]{};
            std::memcpy(rect, words + 48, sizeof(rect));
            std::string text;
            char line[256]{};
            std::snprintf(line, sizeof(line),
                "image %ux%u flags %u view0 rect %.0f,%.0f %.0fx%.0f overview step %u\n"
                "mouse delta %.1f,%.1f\nprevious crop centre %.1f,%.1f\ncurrent crop centre %.1f,%.1f\n",
                words[4] & 0xffffU, words[4] >> 16U, words[5], rect[0], rect[1], rect[2], rect[3], words[3],
                values[0], values[1], values[2], values[3], values[4], values[5]);
            text += line;
            for (int frame = 0; frame < 2; ++frame) {
                const std::uint32_t* entry = words + (frame == 0 ? 16 : 32);
                float score = 0.0F;
                float second = 0.0F;
                std::memcpy(&score, entry + 5, sizeof(score));
                std::memcpy(&second, entry + 6, sizeof(second));
                std::snprintf(line, sizeof(line),
                    "%s: status %u at %d,%d template %u scale step %u score %.3f look-alike %.3f mode %u\n",
                    frame == 0 ? "previous" : "current", entry[0], static_cast<std::int32_t>(entry[1]),
                    static_cast<std::int32_t>(entry[2]), entry[3], entry[4], score, second, entry[9]);
                text += line;
            }
            if ((words[5] & 64U) != 0U) { // DCS Control (0082): the gate's record
                float record[12]{};
                float fat = 0.0F;
                std::memcpy(&fat, words + 12, sizeof(fat));
                std::memcpy(record, words + 52, sizeof(record));
                std::snprintf(line, sizeof(line),
                    "record: redraw %u from %.1f,%.1f to %.1f,%.1f scale %.3f %.3f colour %.3f %.3f %.3f held %.2f\n",
                    words[52], record[1], record[2], record[3], record[4], record[7], record[8],
                    record[9], record[10], record[11], fat);
                text += line;
            }
            HANDLE handle = CreateFileW((directory / (stem + L"-info.txt")).c_str(),
                GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle != INVALID_HANDLE_VALUE) {
                DWORD written = 0;
                WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
                CloseHandle(handle);
            }
        }
    } catch (...) {
    }
}

[[nodiscard]] bool finite(float value) noexcept {
    return std::isfinite(value);
}

[[nodiscard]] float quaternion_length_squared(const Quaternion& value) noexcept {
    return value.x * value.x + value.y * value.y +
           value.z * value.z + value.w * value.w;
}

[[nodiscard]] bool valid_view(const D3D12ReprojectionView& view) noexcept {
    constexpr float kHalfPi = 1.57079632679489661923F;
    const Quaternion& orientation = view.pose.orientation;
    const Vec3& position = view.pose.position;
    const D3D12FieldOfView& fov = view.fov;
    const float length_squared = quaternion_length_squared(orientation);
    return finite(orientation.x) && finite(orientation.y) &&
           finite(orientation.z) && finite(orientation.w) &&
           finite(position.x) && finite(position.y) && finite(position.z) &&
           finite(fov.angle_left) && finite(fov.angle_right) &&
           finite(fov.angle_up) && finite(fov.angle_down) &&
           length_squared > 1.0e-12F && finite(length_squared) &&
           fov.angle_left < fov.angle_right &&
           // OpenXR encodes a vertically flipped image by reversing Up/Down.
           // Preserve that signed mapping; only an empty/out-of-range FOV is invalid.
           fov.angle_down != fov.angle_up &&
           fov.angle_left > -kHalfPi && fov.angle_right < kHalfPi &&
           std::min(fov.angle_down, fov.angle_up) > -kHalfPi &&
           std::max(fov.angle_down, fov.angle_up) < kHalfPi &&
           ((view.image_rect.width == 0 && view.image_rect.height == 0) ||
            (view.image_rect.width != 0 && view.image_rect.height != 0));
}

[[nodiscard]] bool rect_within_resource(
    const D3D12ImageRect& rect,
    UINT width,
    UINT height) noexcept {
    if (rect.width == 0 && rect.height == 0) {
        return true;
    }
    return rect.width != 0 && rect.height != 0 &&
           rect.offset_x < width && rect.offset_y < height &&
           static_cast<std::uint64_t>(rect.offset_x) + rect.width <= width &&
           static_cast<std::uint64_t>(rect.offset_y) + rect.height <= height;
}

[[nodiscard]] UINT resolved_array_slice(
    const D3D12ReprojectionView& view,
    std::size_t view_index,
    std::size_t view_count,
    UINT array_size) noexcept {
    if (view.array_slice != std::numeric_limits<std::uint32_t>::max()) {
        return view.array_slice < array_size
            ? static_cast<UINT>(view.array_slice)
            : std::numeric_limits<UINT>::max();
    }
    return view_count == array_size && view_index < array_size
        ? static_cast<UINT>(view_index)
        : std::numeric_limits<UINT>::max();
}

[[nodiscard]] bool rectangles_overlap(
    const D3D12ImageRect& left,
    const D3D12ImageRect& right) noexcept {
    const std::uint64_t left_right =
        static_cast<std::uint64_t>(left.offset_x) + left.width;
    const std::uint64_t left_bottom =
        static_cast<std::uint64_t>(left.offset_y) + left.height;
    const std::uint64_t right_right =
        static_cast<std::uint64_t>(right.offset_x) + right.width;
    const std::uint64_t right_bottom =
        static_cast<std::uint64_t>(right.offset_y) + right.height;
    return left.offset_x < right_right && right.offset_x < left_right &&
           left.offset_y < right_bottom && right.offset_y < left_bottom;
}

[[nodiscard]] bool valid_view_layout(
    std::span<const D3D12ReprojectionView> views,
    UINT width,
    UINT height,
    UINT array_size) noexcept {
    if (views.empty() || views.size() > kMaxReprojectionViews ||
        array_size == 0 || array_size > kMaxReprojectionViews) {
        return false;
    }
    std::array<bool, kMaxReprojectionViews> covered_slices{};
    for (std::size_t view_index = 0; view_index < views.size(); ++view_index) {
        const D3D12ReprojectionView& view = views[view_index];
        const UINT slice = resolved_array_slice(
            view,
            view_index,
            views.size(),
            array_size);
        if (slice == std::numeric_limits<UINT>::max() ||
            !valid_view(view) ||
            !rect_within_resource(view.image_rect, width, height)) {
            return false;
        }
        covered_slices[slice] = true;
        for (std::size_t preceding = 0; preceding < view_index; ++preceding) {
            if (resolved_array_slice(
                    views[preceding],
                    preceding,
                    views.size(),
                    array_size) != slice) {
                continue;
            }
            if (view.image_rect.width == 0 || view.image_rect.height == 0 ||
                views[preceding].image_rect.width == 0 ||
                views[preceding].image_rect.height == 0 ||
                rectangles_overlap(view.image_rect, views[preceding].image_rect)) {
                return false;
            }
        }
    }
    return std::all_of(
        covered_slices.begin(),
        covered_slices.begin() + array_size,
        [](bool covered) { return covered; });
}

[[nodiscard]] bool same_view_layout(
    std::span<const D3D12ReprojectionView> left,
    std::span<const D3D12ReprojectionView> right,
    UINT array_size) noexcept {
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t view_index = 0; view_index < left.size(); ++view_index) {
        if (resolved_array_slice(
                left[view_index], view_index, left.size(), array_size) !=
                resolved_array_slice(
                    right[view_index], view_index, right.size(), array_size) ||
            left[view_index].image_rect.offset_x !=
                right[view_index].image_rect.offset_x ||
            left[view_index].image_rect.offset_y !=
                right[view_index].image_rect.offset_y ||
            left[view_index].image_rect.width !=
                right[view_index].image_rect.width ||
            left[view_index].image_rect.height !=
                right[view_index].image_rect.height) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] D3D12ImageRect resolved_rect(
    const D3D12ImageRect& rect,
    UINT width,
    UINT height) noexcept {
    return rect.width == 0 && rect.height == 0
        ? D3D12ImageRect{0, 0, width, height}
        : rect;
}

void set_viewport_and_scissor(
    ID3D12GraphicsCommandList* command_list,
    const D3D12ImageRect& image_rect,
    UINT width,
    UINT height) noexcept {
    const D3D12ImageRect rect = resolved_rect(image_rect, width, height);
    const D3D12_VIEWPORT viewport{
        static_cast<float>(rect.offset_x),
        static_cast<float>(rect.offset_y),
        static_cast<float>(rect.width),
        static_cast<float>(rect.height),
        0.0F,
        1.0F,
    };
    const D3D12_RECT scissor{
        static_cast<LONG>(rect.offset_x),
        static_cast<LONG>(rect.offset_y),
        static_cast<LONG>(rect.offset_x + rect.width),
        static_cast<LONG>(rect.offset_y + rect.height),
    };
    command_list->RSSetViewports(1, &viewport);
    command_list->RSSetScissorRects(1, &scissor);
}

void clear_synthetic_marker(ID3D12GraphicsCommandList* commands,
    D3D12_CPU_DESCRIPTOR_HANDLE rtv, const D3D12ReprojectionView& view,
    UINT width, UINT height, const std::optional<OverlayPlacement>& marker,
    const float* colour = nullptr, float x_shift = 0.0F) noexcept {
    if (!marker) return; // No extra GPU work with diagnostics off.
    const auto& box = *marker;
    if (!finite(box.x) || !finite(box.y) || !finite(box.z) ||
        !finite(box.width) || !finite(box.height) || box.z >= -1.0e-5F ||
        box.width <= 0 || box.height <= 0) return;
    const auto rect = resolved_rect(view.image_rect, width, height);
    const float left = std::tan(view.fov.angle_left);
    const float right = std::tan(view.fov.angle_right);
    const float up = std::tan(view.fov.angle_up);
    const float down = std::tan(view.fov.angle_down);
    const float depth = -box.z;
    const float shifted = box.x + x_shift * box.width;
    const float x0 = ((shifted - box.width * 0.5F) / depth - left) / (right - left);
    const float x1 = ((shifted + box.width * 0.5F) / depth - left) / (right - left);
    const float y0 = ((box.y - box.height * 0.5F) / depth - up) / (down - up);
    const float y1 = ((box.y + box.height * 0.5F) / depth - up) / (down - up);
    if (!finite(x0) || !finite(x1) || !finite(y0) || !finite(y1)) return;
    const auto low = [](float a, float b, UINT offset, UINT extent) {
        return static_cast<LONG>(offset + std::floor(std::clamp(std::min(a, b), 0.0F, 1.0F) * extent));
    };
    const auto high = [](float a, float b, UINT offset, UINT extent) {
        return static_cast<LONG>(offset + std::ceil(std::clamp(std::max(a, b), 0.0F, 1.0F) * extent));
    };
    const D3D12_RECT mark{low(x0, x1, rect.offset_x, rect.width), low(y0, y1, rect.offset_y, rect.height),
                          high(x0, x1, rect.offset_x, rect.width), high(y0, y1, rect.offset_y, rect.height)};
    if (mark.left >= mark.right || mark.top >= mark.bottom) return;
    // Only the bridge-owned S render target is touched, AFTER interpolation.
    // It then follows the same fence, D3D11 publication and XR release as S.
    constexpr float purple[4]{0.75F, 0.0F, 1.0F, 1.0F};
    commands->ClearRenderTargetView(rtv, colour ? colour : purple, 1, &mark);
}

[[nodiscard]] bool same_position(
    const Vec3& left,
    const Vec3& right) noexcept {
    const float delta_x = left.x - right.x;
    const float delta_y = left.y - right.y;
    const float delta_z = left.z - right.z;
    return delta_x * delta_x + delta_y * delta_y + delta_z * delta_z <=
           kPositionToleranceMeters * kPositionToleranceMeters;
}

[[nodiscard]] float quaternion_dot(
    const Quaternion& left,
    const Quaternion& right) noexcept {
    return left.x * right.x + left.y * right.y +
           left.z * right.z + left.w * right.w;
}

[[nodiscard]] bool same_orientation(
    Quaternion left,
    Quaternion right) noexcept {
    left = normalize(left);
    right = normalize(right);
    return std::abs(std::abs(quaternion_dot(left, right)) - 1.0F) <=
           kCameraTolerance;
}

[[nodiscard]] bool same_fov(
    const D3D12FieldOfView& left,
    const D3D12FieldOfView& right) noexcept {
    return std::abs(left.angle_left - right.angle_left) <= kCameraTolerance &&
           std::abs(left.angle_right - right.angle_right) <= kCameraTolerance &&
           std::abs(left.angle_up - right.angle_up) <= kCameraTolerance &&
           std::abs(left.angle_down - right.angle_down) <= kCameraTolerance;
}

[[nodiscard]] bool same_camera(
    const D3D12ReprojectionView& left,
    const D3D12ReprojectionView& right) noexcept {
    return same_position(left.pose.position, right.pose.position) &&
           same_orientation(left.pose.orientation, right.pose.orientation) &&
           same_fov(left.fov, right.fov) &&
           left.image_rect.offset_x == right.image_rect.offset_x &&
           left.image_rect.offset_y == right.image_rect.offset_y &&
           left.image_rect.width == right.image_rect.width &&
           left.image_rect.height == right.image_rect.height;
}

[[nodiscard]] Quaternion multiply(
    const Quaternion& left,
    const Quaternion& right) noexcept {
    return {
        left.w * right.x + left.x * right.w +
            left.y * right.z - left.z * right.y,
        left.w * right.y - left.x * right.z +
            left.y * right.w + left.z * right.x,
        left.w * right.z + left.x * right.y -
            left.y * right.x + left.z * right.w,
        left.w * right.w - left.x * right.x -
            left.y * right.y - left.z * right.z,
    };
}

[[nodiscard]] std::array<float, 4> fov_tangents(
    const D3D12FieldOfView& fov) noexcept {
    return {
        std::tan(fov.angle_left),
        std::tan(fov.angle_right),
        std::tan(fov.angle_up),
        std::tan(fov.angle_down),
    };
}

[[nodiscard]] CameraMapping make_camera_mapping(
    const D3D12ReprojectionView& source,
    const D3D12ReprojectionView& target,
    UINT width,
    UINT height) noexcept {
    const Quaternion source_orientation = normalize(source.pose.orientation);
    const Quaternion target_orientation = normalize(target.pose.orientation);
    const Quaternion inverse_source{
        -source_orientation.x,
        -source_orientation.y,
        -source_orientation.z,
        source_orientation.w,
    };
    const Quaternion target_to_source =
        normalize(multiply(inverse_source, target_orientation));
    const D3D12ImageRect source_rect =
        resolved_rect(source.image_rect, width, height);
    const D3D12ImageRect target_rect =
        resolved_rect(target.image_rect, width, height);
    return {
        {
            target_to_source.x,
            target_to_source.y,
            target_to_source.z,
            target_to_source.w,
        },
        fov_tangents(source.fov),
        fov_tangents(target.fov),
        {
            static_cast<float>(source_rect.offset_x),
            static_cast<float>(source_rect.offset_y),
            static_cast<float>(source_rect.width),
            static_cast<float>(source_rect.height),
        },
        {
            static_cast<float>(target_rect.offset_x),
            static_cast<float>(target_rect.offset_y),
            static_cast<float>(target_rect.width),
            static_cast<float>(target_rect.height),
        },
    };
}

// DCS Control (0053): the HUD capture's formats. The bytes of a texel as
// stored (0: not captured).
[[nodiscard]] UINT hud_capture_bytes_per_pixel(DXGI_FORMAT format) noexcept {
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_TYPELESS:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R11G11B10_FLOAT:
        return 4;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_UNORM:
        return 8;
    default:
        return 0;
    }
}

// The channel order of an 8-bit RGBA / BGRA texel (a 24-bit BMP of its
// bytes): 1 R G B A, 2 B G R A; 0 another format (written as .raw).
[[nodiscard]] int hud_capture_bmp_order(DXGI_FORMAT format) noexcept {
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        return 1;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_TYPELESS:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        return 2;
    default:
        return 0;
    }
}

[[nodiscard]] std::string hud_capture_format_name(DXGI_FORMAT format) {
    const char* name = nullptr;
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: name = "R8G8B8A8_TYPELESS"; break;
    case DXGI_FORMAT_R8G8B8A8_UNORM: name = "R8G8B8A8_UNORM"; break;
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: name = "R8G8B8A8_UNORM_SRGB"; break;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: name = "B8G8R8A8_TYPELESS"; break;
    case DXGI_FORMAT_B8G8R8A8_UNORM: name = "B8G8R8A8_UNORM"; break;
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: name = "B8G8R8A8_UNORM_SRGB"; break;
    case DXGI_FORMAT_B8G8R8X8_TYPELESS: name = "B8G8R8X8_TYPELESS"; break;
    case DXGI_FORMAT_B8G8R8X8_UNORM: name = "B8G8R8X8_UNORM"; break;
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: name = "B8G8R8X8_UNORM_SRGB"; break;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: name = "R10G10B10A2_TYPELESS"; break;
    case DXGI_FORMAT_R10G10B10A2_UNORM: name = "R10G10B10A2_UNORM"; break;
    case DXGI_FORMAT_R11G11B10_FLOAT: name = "R11G11B10_FLOAT"; break;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: name = "R16G16B16A16_TYPELESS"; break;
    case DXGI_FORMAT_R16G16B16A16_FLOAT: name = "R16G16B16A16_FLOAT"; break;
    case DXGI_FORMAT_R16G16B16A16_UNORM: name = "R16G16B16A16_UNORM"; break;
    default: break;
    }
    return std::string("DXGI_FORMAT_") + (name != nullptr ? name : "UNKNOWN") + " (" +
        std::to_string(static_cast<unsigned>(format)) + ")";
}

// What the stored bytes are, from the format the swapchain is viewed in.
[[nodiscard]] const char* hud_capture_encoding(DXGI_FORMAT view_format) noexcept {
    switch (view_format) {
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        return "srgb8, as stored in the swapchain";
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
        return "unorm8 without sRGB (the bytes as the game wrote them), as stored in the swapchain";
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
        return "float16 RGBA (linear), as stored in the swapchain, written raw (.raw, 8 bytes a pixel)";
    case DXGI_FORMAT_R10G10B10A2_UNORM:
        return "unorm10 packed R10G10B10A2, as stored in the swapchain, written raw (.raw, 4 bytes a pixel)";
    case DXGI_FORMAT_R11G11B10_FLOAT:
        return "float11/11/10 packed, as stored in the swapchain, written raw (.raw, 4 bytes a pixel)";
    default:
        return "as stored in the swapchain, written raw (.raw)";
    }
}

[[nodiscard]] bool hud_capture_write_file(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) noexcept {
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const BOOL ok = WriteFile(handle, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
    CloseHandle(handle);
    return ok != FALSE && written == bytes.size();
}

// One image of a HUD capture set, `width` x `height` texels `row_pitch` apart
// at `pixels`: a 24-bit bottom-up BMP of its bytes (the R, G and B bytes as
// stored, alpha dropped; no conversion), or for another format its rows as
// stored (.raw, top-down, tightly packed).
[[nodiscard]] std::vector<std::uint8_t> hud_capture_image_file(const std::uint8_t* pixels, UINT width, UINT height,
    UINT row_pitch, UINT bytes_per_pixel, int order) {
    std::vector<std::uint8_t> file;
    if (order == 0) {
        const std::size_t row = static_cast<std::size_t>(width) * bytes_per_pixel;
        file.resize(row * height);
        for (UINT y = 0; y < height; ++y) {
            std::memcpy(file.data() + row * y, pixels + static_cast<std::size_t>(row_pitch) * y, row);
        }
        return file;
    }
    const UINT row = (width * 3U + 3U) & ~3U;
    file.assign(54U + static_cast<std::size_t>(row) * height, 0U);
    const auto put32 = [&](std::size_t at, std::uint32_t value) {
        for (int b = 0; b < 4; ++b) file[at + b] = static_cast<std::uint8_t>(value >> (8 * b));
    };
    file[0] = 'B'; file[1] = 'M';
    put32(2, static_cast<std::uint32_t>(file.size())); put32(10, 54); put32(14, 40);
    put32(18, width); put32(22, height);
    file[26] = 1; file[28] = 24;
    put32(34, row * height);
    for (UINT y = 0; y < height; ++y) {
        std::uint8_t* out = file.data() + 54 + static_cast<std::size_t>(height - 1U - y) * row;
        const std::uint8_t* in = pixels + static_cast<std::size_t>(row_pitch) * y;
        for (UINT x = 0; x < width; ++x) {
            const std::uint8_t* texel = in + static_cast<std::size_t>(x) * 4U;
            // BMP stores B, G, R.
            out[x * 3U] = order == 1 ? texel[2] : texel[0];
            out[x * 3U + 1U] = texel[1];
            out[x * 3U + 2U] = order == 1 ? texel[0] : texel[2];
        }
    }
    return file;
}

// DCS Control (0129, dev only): the frame-generation diagnosis dump. Off
// unless the process has XRFG_DEV_FG_DIAG=1 and a folder (XRFG_DEV_FG_DIAG_DIR,
// else the capture layer's RIGTAP_DIR): nothing below then runs, no resource
// is made and no composition changes. With them, a trigger file
// <folder>\fgdiag.txt (key=value lines, all optional: pairs=N the pairs each
// synthesizer dumps, every=K one pair in K, delay_ms, seconds, tag,
// window=l,r,u,d the tangents of the target view to dump, eye=0|1) starts a
// session: it is renamed fgdiag.taken-<n>.txt, and from delay_ms on each
// synthesizer with that eye dumps up to N of its pairs with DCS's MVs into
// <folder>\fgdiag<n>_<tag>\: per pair s<owner>_p<k>.bin (the per-pixel
// records of frame_synthesis.hlsl's dcs_motion_diag_write, then the resampled
// grid's three slices and the scatter's two of that view, then the frame's MV
// and class atlases as OFXR copied them; offsets and pitches in the .json)
// and s<owner>_p<k>.json, plus s<owner>_pairs.csv (every pair the
// synthesizer recorded in the session, with why it was not dumped).
constexpr UINT kDcsMotionDiagBit = 1U << 28U;
constexpr UINT64 kFgDiagHeaderOffset = 128;
constexpr UINT64 kFgDiagRecordsOffset = 256;
constexpr std::uint32_t kFgDiagMagic = 0x47444746U; // 'FGDG'
constexpr UINT64 kFgDiagRecordBytes = 16; // DCS Control (0130): 8 before (frame_synthesis.hlsl)

struct FgDiagSession {
    std::uint32_t id{};
    std::string tag;
    std::int64_t start_qpc{};
    std::int64_t end_qpc{};
    std::uint32_t pairs{12};
    std::uint32_t every{1};
    std::array<float, 4> window{-100.0F, 100.0F, 100.0F, -100.0F};
    std::uint32_t eye{};
    std::filesystem::path directory;
};

class FgDiagTrigger {
public:
    static FgDiagTrigger& get() noexcept {
        static FgDiagTrigger trigger;
        return trigger;
    }
    [[nodiscard]] bool enabled() const noexcept { return enabled_; }
    [[nodiscard]] std::int64_t frequency() const noexcept { return frequency_; }
    [[nodiscard]] UINT64 record_bytes() const noexcept { return record_bytes_; }
    [[nodiscard]] UINT ring() const noexcept { return ring_; }
    [[nodiscard]] static std::int64_t now() noexcept {
        LARGE_INTEGER value{};
        QueryPerformanceCounter(&value);
        return value.QuadPart;
    }
    // The current session (id 0: none yet), the trigger file polled at most
    // every 50 ms (any thread).
    [[nodiscard]] FgDiagSession current() noexcept {
        std::scoped_lock lock(mutex_);
        const std::int64_t at = now();
        if (enabled_ && at - last_poll_ >= frequency_ / 20) {
            last_poll_ = at;
            try {
                poll(at);
            } catch (...) {
            }
        }
        return session_;
    }

private:
    FgDiagTrigger() noexcept {
        LARGE_INTEGER frequency{};
        QueryPerformanceFrequency(&frequency);
        frequency_ = (std::max)(frequency.QuadPart, static_cast<LONGLONG>(1));
        try {
            const auto env = [](const wchar_t* name) {
                std::wstring value(4096, L'\0');
                const DWORD length = GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size()));
                value.resize(length < value.size() ? length : 0U);
                return value;
            };
            std::wstring directory = env(L"XRFG_DEV_FG_DIAG_DIR");
            if (directory.empty()) directory = env(L"RIGTAP_DIR");
            enabled_ = env(L"XRFG_DEV_FG_DIAG") == L"1" && !directory.empty();
            directory_ = directory;
            const std::wstring megabytes = env(L"XRFG_DEV_FG_DIAG_MB");
            const std::wstring ring = env(L"XRFG_DEV_FG_DIAG_RING");
            if (!megabytes.empty()) record_bytes_ = std::clamp<UINT64>(_wtoi(megabytes.c_str()), 8, 512) << 20U;
            if (!ring.empty()) ring_ = std::clamp<UINT>(static_cast<UINT>(_wtoi(ring.c_str())), 1U, 16U);
        } catch (...) {
            enabled_ = false;
        }
    }
    void poll(std::int64_t at) {
        const std::filesystem::path trigger = directory_ / L"fgdiag.txt";
        const DWORD attributes = GetFileAttributesW(trigger.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0U) return;
        std::string text;
        if (FILE* file = _wfsopen(trigger.c_str(), L"rb", _SH_DENYNO)) {
            char buffer[2048];
            const std::size_t read = fread(buffer, 1, sizeof(buffer), file);
            fclose(file);
            text.assign(buffer, read);
        } else {
            return;
        }
        const std::uint32_t id = ++count_;
        const std::filesystem::path taken = directory_ / (L"fgdiag.taken-" + std::to_wstring(id) + L".txt");
        if (!MoveFileExW(trigger.c_str(), taken.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(trigger.c_str());
        FgDiagSession session{};
        session.id = id;
        double delay_ms = 0.0;
        double seconds = 4.0;
        std::size_t begin = 0;
        while (begin < text.size()) {
            std::size_t end = text.find('\n', begin);
            if (end == std::string::npos) end = text.size();
            std::string line = text.substr(begin, end - begin);
            begin = end + 1;
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            const std::size_t equals = line.find('=');
            if (equals == std::string::npos) continue;
            const std::string key = line.substr(0, equals);
            const std::string value = line.substr(equals + 1);
            if (key == "pairs") session.pairs = static_cast<std::uint32_t>(std::clamp(atoi(value.c_str()), 1, 400));
            else if (key == "every") session.every = static_cast<std::uint32_t>(std::clamp(atoi(value.c_str()), 1, 100));
            else if (key == "delay_ms") delay_ms = (std::max)(0.0, atof(value.c_str()));
            else if (key == "seconds") seconds = std::clamp(atof(value.c_str()), 0.1, 60.0);
            else if (key == "eye") session.eye = static_cast<std::uint32_t>(std::clamp(atoi(value.c_str()), 0, 1));
            else if (key == "tag") {
                for (const char c : value) {
                    if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') session.tag += c;
                }
            } else if (key == "window") {
                float w[4]{};
                if (sscanf_s(value.c_str(), "%f,%f,%f,%f", &w[0], &w[1], &w[2], &w[3]) == 4 && w[1] > w[0] && w[2] > w[3]) {
                    session.window = {w[0], w[1], w[2], w[3]};
                }
            }
        }
        session.start_qpc = at + static_cast<std::int64_t>(delay_ms * 1.0e-3 * static_cast<double>(frequency_));
        session.end_qpc = session.start_qpc + static_cast<std::int64_t>(seconds * static_cast<double>(frequency_));
        std::wstring name = L"fgdiag" + std::to_wstring(id);
        if (!session.tag.empty()) name += L"_" + std::wstring(session.tag.begin(), session.tag.end());
        session.directory = directory_ / name;
        std::error_code error;
        std::filesystem::create_directories(session.directory, error);
        session_ = session;
    }
    bool enabled_{};
    std::filesystem::path directory_;
    std::int64_t frequency_{1};
    std::int64_t last_poll_{};
    UINT64 record_bytes_{UINT64{96} << 20U};
    UINT ring_{4};
    std::uint32_t count_{};
    FgDiagSession session_{};
    std::mutex mutex_;
};

}  // namespace

struct D3D12FrameSynthesizer::Impl {
    struct Destination {
        ComPtr<ID3D12Resource> resource;
        std::uint64_t fence_value{};
    };

    struct NvidiaEyeResources {
        ComPtr<ID3D12Resource> previous_input;
        ComPtr<ID3D12Resource> current_input;
        ComPtr<ID3D12Resource> flow;
        ComPtr<ID3D12Resource> cost;
        ComPtr<ID3D12Resource> backward_flow;
        ComPtr<ID3D12Resource> backward_cost;
        NvOFGPUBufferHandle previous_input_handle{};
        NvOFGPUBufferHandle current_input_handle{};
        NvOFGPUBufferHandle flow_handle{};
        NvOFGPUBufferHandle cost_handle{};
        NvOFGPUBufferHandle backward_flow_handle{};
        NvOFGPUBufferHandle backward_cost_handle{};
    };

    // DCS Control (0156): a timed copy recorded into a slot's lists, armed
    // with the slot's fence value once the slot is submitted.
    struct SlotCopyTime {
        std::uint32_t token{CopyGpuTimer::kNone};
        CopyGpuKind kind{CopyGpuKind::current};
        std::uint64_t bytes{};
    };
    struct WorkSlot {
        ID3D12Resource* still_mask_views{}; // HUD fix: the still mask its descriptors name
        UINT still_mask_read{}; // the views whose global bits its work copied to the readback buffer
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> command_list;
        // DCS Control (0156): copy_timers only.
        std::array<SlotCopyTime, 8> copy_times{};
        std::uint32_t copy_time_count{};
        ComPtr<ID3D12CommandAllocator> synthesis_allocator;
        ComPtr<ID3D12GraphicsCommandList> synthesis_command_list;
        // The bit-exact copy of B into the current output. Recorded apart from
        // the synthesis and submitted only once the synthetic frame has been
        // handed to the runtime, so it is not queued ahead of it.
        ComPtr<ID3D12CommandAllocator> current_copy_allocator;
        ComPtr<ID3D12GraphicsCommandList> current_copy_command_list;
        ComPtr<ID3D12DescriptorHeap> descriptor_heap;
        // DCS VR Control (0008): this slot's visibility-mask vertices, one
        // region of kMaskVerticesPerView per target view, written when the
        // slot records and read by its draws (an upload buffer, mapped).
        ComPtr<ID3D12Resource> mask_vertices;
        float* mask_mapped{};
        std::array<NvidiaEyeResources, kMaxReprojectionViews> nvidia_eyes;
        D3D12NvidiaGpuTiming timing_metadata{};
        D3D12NvidiaGpuTiming cached_timing{};
        // DCS VR Control (0010): the NVIDIA path's smooth-cursor detection,
        // queued between the pack and the optical flow so that it runs while
        // the flow engine works. Recorded only for a pair that runs it.
        ComPtr<ID3D12CommandAllocator> cursor_allocator;
        ComPtr<ID3D12GraphicsCommandList> cursor_command_list;
        // Foveated layers, round 4: the focus layer's cursor state buffers
        // this slot's import read (kept alive until the slot is reused).
        std::array<ComPtr<ID3D12Resource>, kMaxReprojectionViews> cursor_foreign;
        // Foveated layers, round 7: the periphery layer's flow and cost
        // textures this slot's composition reads, per view (kept alive until
        // the slot's next pair), and whether their views are in its heap.
        std::array<std::array<ComPtr<ID3D12Resource>, 2>, kMaxReprojectionViews> fill_foreign;
        bool fill_views_written{};
        // DCS Control (0055): the HUD removal in place. The backups this
        // slot's pair used (kept alive until the slot is reused), and on the
        // NVIDIA path a list that only puts the history's pixels back,
        // queued when the pair fails after its pack ran (made at first use).
        std::array<ComPtr<ID3D12Resource>, 2> hud_backups;
        ComPtr<ID3D12CommandAllocator> hud_restore_allocator;
        ComPtr<ID3D12GraphicsCommandList> hud_restore_command_list;
        bool hud_restore_recorded{};
        bool cursor_recorded{};
        bool cursor_timed{};
        // (0011) This slot's list took the diagnostic capture.
        bool cursor_capture{};
        // Nonzero while this slot's copy of the cursor counters waits to be
        // read: the order it was submitted in.
        std::uint64_t cursor_order{};
        // DCS Control (0035): nonzero while this slot's copy of the cockpit
        // depth's counters waits to be read (the order its pair was
        // recorded in), where to add them, and the cell's area in pixels.
        std::uint64_t depth_order{};
        std::shared_ptr<CockpitMaskPairCounters> depth_sink;
        std::uint64_t depth_cell_area{};
        // DCS Control (0036): the same for the MVs' counters.
        std::uint64_t motion_order{};
        std::shared_ptr<CockpitMaskPairCounters> motion_sink;
        // DCS Control (0040): the pair (its current frame's display time),
        // for the shared backoff's window.
        std::int64_t motion_pair{};
        // DCS Control (0128): the view blocks' t11 / t12 name the fine
        // grid's resampled motion and scatter (else the grid's own).
        bool motion_views_fine{};
        // DCS Control (0129): this slot's pair copied a diagnosis dump into
        // ring entry fg_diag_entry - 1 (0: none), handed to the writer once
        // the slot's work has completed; and whether the view blocks' u0
        // names the diagnosis buffer (else the counters).
        UINT fg_diag_entry{};
        bool fg_diag_uav{};
        std::uint64_t fence_value{};
        UINT timing_query_base{};
        bool timing_pending{};
        // DCS Control (0275): this submission's own list resolves the marks.
        bool timing_resolved{};
        bool timing_cached{};
    };

    struct RollingSource {
        D3D12HistoryCaptureTicket ticket{};
        D3D12HistoryConsumerLease lease{};
        ComPtr<ID3D12Resource> resource;
        ComPtr<ID3D12Fence> producer_fence;
        std::array<D3D12ReprojectionView, kMaxReprojectionViews> views{};
        UINT view_count{};
        std::uint64_t last_use_fence_value{};
        std::shared_ptr<const DlssMotionVectorSet> motion_vectors;

        [[nodiscard]] bool active() const noexcept {
            return lease.lease_serial != 0;
        }

        void clear() noexcept {
            ticket = {};
            lease = {};
            resource.Reset();
            producer_fence.Reset();
            views = {};
            view_count = 0;
            last_use_fence_value = 0;
            motion_vectors.reset();
        }
    };

    ComPtr<ID3D12Device> device;
    // DCS Control (0156): GPU timers on the copies (copy_timers only).
    std::unique_ptr<CopyGpuTimer> copy_timer;
    ComPtr<ID3D12CommandQueue> queue;
    std::shared_ptr<D3D12SwapchainHistory> history;
    std::vector<Destination> current_destinations;
    std::vector<Destination> synthetic_destinations;
    // DCS Control (0258): see set_queue_ordered_destinations.
    bool queue_ordered_destinations{};
    bool current_in_place{}; // DCS Control (0278): see set_current_in_place
    std::array<WorkSlot, kWorkSlotCount> work_slots;
    ComPtr<ID3D12DescriptorHeap> rtv_heap;
    UINT current_rtv_base{};
    ComPtr<ID3D12RootSignature> root_signature;
    ComPtr<ID3D12PipelineState> pack_pipeline;
    ComPtr<ID3D12PipelineState> graphics_pipeline;
    ComPtr<ID3D12PipelineState> game_motion_graphics_pipeline;
    ComPtr<ID3D12PipelineState> nvidia_pack_pipeline;
    ComPtr<ID3D12PipelineState> nvidia_luma_pack_pipeline;
    ComPtr<ID3D12PipelineState> nvidia_graphics_pipeline;
    ComPtr<ID3D12PipelineState> nvidia_bidirectional_graphics_pipeline;
    // (0011) 3X in one pass: both synthetics into two render targets.
    ComPtr<ID3D12PipelineState> nvidia_triple_graphics_pipeline;
    ComPtr<ID3D12PipelineState> nvidia_triple_bidirectional_graphics_pipeline;
    ComPtr<ID3D12Resource> packed_color;
    ComPtr<ID3D12Resource> optical_flow_vector;
    ComPtr<ID3D12Resource> optical_flow_scene_change;
    std::vector<std::byte> ffx_scratch;
    FfxOpticalflowContext ffx_context{};
    HMODULE nvidia_module{};
    NV_OF_D3D12_API_FUNCTION_LIST nvidia_api{};
    std::array<NvOFHandle, kMaxReprojectionViews> nvidia_contexts{};
    // What the OFA input textures are: R8 where the driver accepts grayscale
    // input, which every engine since Turing does and which is a quarter of
    // the bytes to write and to read for the same vectors; BGRA8 otherwise.
    // Decided against the first context, before any input is created.
    DXGI_FORMAT nvidia_input_format{DXGI_FORMAT_B8G8R8A8_UNORM};
    ComPtr<ID3D12Fence> fence;
    // Carries the runtime's acquire guarantee from the queue it knows about
    // onto the one it does not. Kept apart from `fence` so it cannot disturb
    // the submission values the rest of the pipeline tracks against that one.
    ComPtr<ID3D12Fence> acquire_fence;
    std::uint64_t next_acquire_fence_value{1};
    ComPtr<ID3D12Fence> nvidia_fence;
    // DCS Control (0276): [ofxr] flow_fence_per_eye with two eyes to an image:
    // the first eye's flow signals this one, so the second eye's flow does not
    // wait for it (null without the key: both signal nvidia_fence, in order).
    ComPtr<ID3D12Fence> nvidia_first_eye_fence;
    std::uint64_t last_nvidia_first_eye_value{};
    ComPtr<ID3D12QueryHeap> nvidia_timestamp_heap;
    // Maps GPU ticks onto QueryPerformanceCounter, sampled once when the
    // heap is created. Without it a timestamp is only a duration; with it
    // it is a moment that can be compared to when the frame was submitted.
    std::uint64_t calibration_gpu_ticks{};
    std::uint64_t calibration_qpc_ticks{};
    // DCS VR Control (0004): when the calibration above was last taken, on
    // the QPC timeline. It was taken once, at creation, and the GPU's
    // timestamp clock and QPC can drift apart: six and a half minutes into a
    // live DCS flight the synthesis spans placed on the log's timeline ended
    // ~25 ms before the readiness fence reported the same output written,
    // and never later than 14 ms before they were harvested. The durations,
    // differences of GPU ticks, cannot be affected. Taken again at most once
    // a second while timings are harvested, so a span's place on the
    // timeline is never more than a second's drift out.
    std::uint64_t calibration_refreshed_qpc{};
    std::uint64_t qpc_frequency{};
    ComPtr<ID3D12Resource> nvidia_timestamp_readback;
    HANDLE fence_event{};
    // DCS Control (0029): a bounded fence wait ran out (logged once).
    bool fence_wait_timeout_logged{};
    RollingSource previous;
    RollingSource untracked_source;
    D3D12_RESOURCE_DESC image_description{};
    DXGI_FORMAT view_format{DXGI_FORMAT_UNKNOWN};
    D3D12_RESOURCE_STATES release_state{};
    bool barrier_synthetic_draws{}; // DCS Control (0266): synthetic_draws_need_barriers
    UINT descriptor_increment{};
    UINT rtv_increment{};
    // What the flow input is packed at: nvidia_options.input_scale, or the
    // next smaller scale the card's optical flow takes (fit_nvidia_input).
    D3D12OpticalFlowInputScale flow_input_scale{};
    UINT packed_width{};
    UINT packed_height{};
    UINT packed_eye_stride{};
    UINT flow_width{};
    UINT flow_height{};
    UINT flow_block_size{};
    std::uint64_t next_fence_value{1};
    // DCS Control (0288): next_fence_value before this Impl's first
    // submission: 1, or where the one before it stopped (continue_fences_of).
    std::uint64_t first_fence_value{1};
    std::uint64_t last_submitted_fence_value{};
    // Set by each submit_pair from the interval its two captures span. Half
    // is only correct when the application runs at exactly half the display
    // rate; away from that the synthetic belongs somewhere else between them.
    float synthetic_fraction{0.5F};
    // The pair's second synthetic, when the caller asked for one: set and
    // cleared by each submit_pair alongside the fraction above. Every
    // composition loop draws once per output, so the flow a pair computed
    // serves both.
    std::optional<std::uint32_t> extra_synthetic_destination;
    float extra_synthetic_fraction{0.5F};
    // DCS Control (0210): free cadence's slots (D3D12PairSlots): the current
    // output drawn as a synthetic at this fraction instead of copied, the
    // pair's last output; set and cleared by each submit_pair as the above.
    std::optional<float> current_output_fraction;
    std::uint32_t current_output_destination{};
    // DCS Control (0210): the MV resample's per-view constants of the pair
    // (record_dcs_motion), for a third output's own resample.
    std::array<DcsMotionParameters, kMaxReprojectionViews> pair_motion_views{};

    [[nodiscard]] UINT synthetic_output_count() const noexcept {
        return (extra_synthetic_destination ? 2U : 1U) + (current_output_fraction ? 1U : 0U);
    }
    // DCS Control (0210): the current output, when it is drawn, is the last.
    [[nodiscard]] bool output_is_current(UINT output) const noexcept {
        return current_output_fraction.has_value() && output + 1U == synthetic_output_count();
    }
    [[nodiscard]] float synthetic_output_fraction(UINT output) const noexcept {
        if (output_is_current(output)) {
            return *current_output_fraction;
        }
        return output == 0U ? synthetic_fraction : extra_synthetic_fraction;
    }
    [[nodiscard]] std::uint32_t synthetic_output_destination(
        UINT output,
        std::uint32_t first_destination) const noexcept {
        return output == 0U ? first_destination : extra_synthetic_destination.value_or(first_destination);
    }
    // DCS Control (0210): an output's first RTV (its image's slice 0) and its
    // image, the current output's included.
    [[nodiscard]] UINT synthetic_output_first_rtv(
        UINT output,
        std::uint32_t first_destination) const noexcept {
        return output_is_current(output)
            ? current_rtv_base + current_output_destination * image_description.DepthOrArraySize
            : synthetic_output_destination(output, first_destination) * image_description.DepthOrArraySize;
    }
    [[nodiscard]] ID3D12Resource* synthetic_output_resource(
        UINT output,
        std::uint32_t first_destination) const noexcept {
        if (output_is_current(output)) {
            return current_output_destination < current_destinations.size()
                ? current_destinations[current_output_destination].resource.Get()
                : nullptr;
        }
        const std::uint32_t destination = synthetic_output_destination(output, first_destination);
        return destination < synthetic_destinations.size()
            ? synthetic_destinations[destination].resource.Get()
            : nullptr;
    }
    // The work slot whose current copy has been recorded and closed but not
    // yet submitted, and the fence value that submission will signal. The
    // slot cannot be recycled and the history lease cannot retire until it
    // has, so every entry point that needs either flushes first.
    static constexpr std::uint32_t kNoPendingCopy =
        std::numeric_limits<std::uint32_t>::max();
    std::uint32_t pending_copy_slot{kNoPendingCopy};
    std::uint64_t pending_copy_fence_value{};
    // The value the most recent submission signalled once the synthetic's
    // pixels existed, as opposed to the value the whole pair completes at.
    std::uint64_t last_synthetic_fence_value{};
    std::uint64_t next_nvidia_fence_value{1};
    std::uint64_t last_nvidia_fence_value{};
    std::uint64_t nvidia_timestamp_frequency{};
    std::uint32_t next_work_slot{};
    std::uint32_t next_timing_slot{};
    D3D12OpticalFlowBackend backend{D3D12OpticalFlowBackend::fidelity_fx};
    D3D12NvidiaOpticalFlowOptions nvidia_options{};
    // Foveated layers: every backend's composition (see
    // kSynthesisFoveatedAlphaFlag), and whether this swapchain is the focus
    // layer's (set_foveated_focus): no smooth cursor and no HUD symbology
    // there, both of which model the composed image.
    bool foveated_focus{};
    // DCS Control (0092): the focus layer's colour is premultiplied by its
    // alpha (set_foveated_premultiplied).
    bool foveated_premultiplied{};
    [[nodiscard]] UINT foveated_alpha_flag() const noexcept {
        if (!nvidia_options.foveated_layers) {
            return 0U;
        }
        // foveated_uncovered_alpha: the ramp's width, on the focus layer's
        // swapchains alone (the periphery layer is opaque and covers itself).
        const UINT width = foveated_focus
            ? (std::min)(static_cast<UINT>(nvidia_options.foveated_uncovered_alpha),
                  kSynthesisFoveatedUncoveredMax)
            : 0U;
        // Round 6: the exact mask (with a width) and the fill, focus only.
        const UINT exact = foveated_focus && width != 0U && nvidia_options.foveated_uncovered_exact
            ? kSynthesisFoveatedExactFlag
            : 0U;
        const UINT fill = foveated_focus && nvidia_options.foveated_uncovered_fill != 0U
            ? kSynthesisFoveatedFillFlag
            : 0U;
        // DCS Control (0092): a premultiplied focus layer (set_foveated_premultiplied).
        const UINT premultiplied = foveated_focus && foveated_premultiplied
            ? kSynthesisFoveatedPremultipliedFlag
            : 0U;
        return kSynthesisFoveatedAlphaFlag | (width << kSynthesisFoveatedUncoveredShift) | exact | fill |
            premultiplied;
    }
    [[nodiscard]] bool foveated_bypass() const noexcept {
        return nvidia_options.foveated_layers && foveated_focus;
    }
    // Foveated layers, round 4 (set_foveated_link): the session's link, that
    // the frame has a focus layer beside the periphery layer, and the frame's
    // token. `foveated_linked`: the smooth cursor and the HUD symbology run
    // per layer. Without the key, a link or two layers, false: as before.
    std::shared_ptr<D3D12FoveatedLink> foveated_link;
    bool foveated_two_layers{};
    std::uint64_t foveated_frame_token{};
    [[nodiscard]] bool foveated_linked() const noexcept {
        return nvidia_options.foveated_layers && foveated_two_layers && foveated_link != nullptr;
    }
    [[nodiscard]] bool foveated_focus_layer() const noexcept {
        return foveated_linked() && foveated_focus;
    }
    [[nodiscard]] bool foveated_periphery_layer() const noexcept {
        return foveated_linked() && !foveated_focus;
    }
    // What plan_cursor and the HUD pair leave out: round 2d's bypass on a
    // focus swapchain, unless the layers are linked.
    [[nodiscard]] bool foveated_feature_bypass() const noexcept {
        return foveated_bypass() && !foveated_linked();
    }
    // The frame each capture serial was submitted with (the last few): a
    // pair is named by its two frames' tokens, which both layers share.
    struct FoveatedToken {
        std::uint64_t serial{};
        std::uint64_t token{};
    };
    std::array<FoveatedToken, 4> foveated_tokens{};
    std::uint32_t foveated_token_next{};
    void note_foveated_token(std::uint64_t serial) noexcept {
        if (!nvidia_options.foveated_layers || serial == 0) {
            return;
        }
        for (FoveatedToken& entry : foveated_tokens) {
            if (entry.serial == serial) {
                entry.token = foveated_frame_token;
                return;
            }
        }
        foveated_tokens[foveated_token_next].serial = serial;
        foveated_tokens[foveated_token_next].token = foveated_frame_token;
        foveated_token_next =
            (foveated_token_next + 1U) % static_cast<std::uint32_t>(foveated_tokens.size());
    }
    [[nodiscard]] std::uint64_t foveated_token_of(std::uint64_t serial) const noexcept {
        if (serial == 0) {
            return 0;
        }
        for (const FoveatedToken& entry : foveated_tokens) {
            if (entry.serial == serial) {
                return entry.token;
            }
        }
        return 0;
    }
    // HUD symbology per layer (round 4): the eye's input and whether the eye
    // has symbology, for this swapchain's layer. Not linked: exactly
    // hud_eye_input / eye_present, the composed image's model.
    // A bare view (D3D12ReprojectionView::bare_eye) holds one image alone too.
    [[nodiscard]] static bool bare_view(const D3D12ReprojectionView& view) noexcept {
        return view.bare_eye < 2U;
    }
    [[nodiscard]] HudEyeInput hud_input_of(
        const D3D12HudSymbology& symbology, const D3D12ReprojectionView& view, UINT eye) const noexcept {
        if (bare_view(view)) {
            return hud_layer_eye_input(symbology, eye, view.bare_focus);
        }
        return foveated_linked() ? hud_layer_eye_input(symbology, eye, foveated_focus)
                                 : hud_eye_input(symbology, eye);
    }
    [[nodiscard]] bool hud_present_of(
        const D3D12HudSymbology& symbology, const D3D12ReprojectionView& view, UINT eye) const noexcept {
        if (bare_view(view)) {
            return hud_layer_eye_present(symbology, eye, view.bare_focus);
        }
        return foveated_linked() ? hud_layer_eye_present(symbology, eye, foveated_focus)
                                 : symbology.eye_present(eye);
    }
    // Whether this view's image is a focus image alone, and whether it holds
    // the focus image's symbols (alone, or composed into the wide image).
    [[nodiscard]] bool focus_image(const D3D12ReprojectionView& view) const noexcept {
        return bare_view(view) ? view.bare_focus : foveated_focus_layer();
    }
    [[nodiscard]] bool holds_focus_symbols(const D3D12ReprojectionView& view) const noexcept {
        return bare_view(view) ? view.bare_focus : foveated_focus_layer() || !foveated_linked();
    }
    // Foveated layers: the session's queued Waits (set_queue_wait_ledger);
    // null: wait_once is queue->Wait.
    std::shared_ptr<D3D12QueueWaitLedger> wait_ledger;
    // queue->Wait(fence, value), unless this queue already has that Wait (or
    // a later one of the same fence) queued, by the ledger. DCS Control
    // (0151): nor when the fence has completed the value already (a no-op
    // Wait); see d3d12_queue_wait_once.
    [[nodiscard]] HRESULT wait_once(ID3D12Fence* wait_fence, std::uint64_t value) noexcept {
        return d3d12_queue_wait_once(queue.Get(), wait_fence, value, wait_ledger.get());
    }
    // Foveated layers: the view of `frame`'s mask an eye of this swapchain
    // reads: on the focus layer's swapchains the eye's focus view, where the
    // frame carries its texels (the producer exported views 2 and 3 and the
    // consumer imported them), otherwise the periphery view, which is mapped
    // by its tangents as before. `from_focus`: which it was.
    [[nodiscard]] const D3D12CockpitMaskView* cockpit_mask_view_of(
        const D3D12CockpitMaskFrame& frame, UINT eye, bool* from_focus) const noexcept {
        *from_focus = false;
        if (eye >= 2U) {
            return nullptr;
        }
        if (foveated_bypass() && frame.focus_views[eye].valid) {
            *from_focus = true;
            return &frame.focus_views[eye];
        }
        return frame.views[eye].valid ? &frame.views[eye] : nullptr;
    }
    // DCS Control (0030): read by the NVIDIA composition only.
    [[nodiscard]] UINT occlusion_aware_flag() const noexcept {
        // DCS Control (0057): level 1 only (2 and 3 are gone).
        return backend == D3D12OpticalFlowBackend::nvidia && nvidia_options.occlusion_aware != 0U
            ? kSynthesisMovingEdgeFlag
            : 0U;
    }
    // DCS Control (0031): the cockpit mask (set_cockpit_mask). pending is the
    // next submission's; previous_cockpit_mask the retained capture's; the
    // pair_ ones are what the pair being recorded binds.
    std::shared_ptr<D3D12CockpitMaskFrame> pending_cockpit_mask;
    // DCS Control (0230): the display poses (set_hud_display_poses): pending
    // the next submission's, pair_ what the pair being recorded re-adds by.
    D3D12HudDisplayPoses pending_hud_display{};
    D3D12HudDisplayPoses pair_hud_display{};
    std::shared_ptr<D3D12CockpitMaskFrame> previous_cockpit_mask;
    std::shared_ptr<D3D12CockpitMaskFrame> pair_mask_current;
    std::shared_ptr<D3D12CockpitMaskFrame> pair_mask_previous;
    bool pair_mask_bound{};
    bool pair_mask_previous_bound{};
    ComPtr<ID3D12Resource> cockpit_mask_zero;
    ComPtr<ID3D12Resource> cockpit_mask_target;
    ComPtr<ID3D12PipelineState> cockpit_mask_pipeline;
    // The compositions that read the mask, each the counterpart of the one
    // named (made only with nvidia_options.cockpit_mask).
    ComPtr<ID3D12PipelineState> graphics_pipeline_masked;
    ComPtr<ID3D12PipelineState> nvidia_graphics_pipeline_masked;
    ComPtr<ID3D12PipelineState> nvidia_bidirectional_graphics_pipeline_masked;
    ComPtr<ID3D12PipelineState> nvidia_triple_graphics_pipeline_masked;
    ComPtr<ID3D12PipelineState> nvidia_triple_bidirectional_graphics_pipeline_masked;
    // The masked counterpart of `pipeline`, or null where there is none.
    [[nodiscard]] ID3D12PipelineState* masked_pipeline(
        ID3D12PipelineState* pipeline) const noexcept {
        const std::array<std::pair<ID3D12PipelineState*, ID3D12PipelineState*>, 5> pairs{{
            {graphics_pipeline.Get(), graphics_pipeline_masked.Get()},
            {nvidia_graphics_pipeline.Get(), nvidia_graphics_pipeline_masked.Get()},
            {nvidia_bidirectional_graphics_pipeline.Get(),
                nvidia_bidirectional_graphics_pipeline_masked.Get()},
            {nvidia_triple_graphics_pipeline.Get(), nvidia_triple_graphics_pipeline_masked.Get()},
            {nvidia_triple_bidirectional_graphics_pipeline.Get(),
                nvidia_triple_bidirectional_graphics_pipeline_masked.Get()},
        }};
        for (const auto& [plain, masked] : pairs) {
            if (pipeline != nullptr && plain == pipeline) {
                return masked;
            }
        }
        return nullptr;
    }
    // DCS Control (0035): the compositions that read the cockpit depth, each
    // the counterpart of the one named (made only with
    // nvidia_options.cockpit_depth); the depth's resample; the target-view
    // mask with depth; the resample's counters and their readback; and what
    // the pair being recorded binds (pair_depth_bound: the depth target, with
    // per view the cockpit camera's move, x y z, and 1 where the view has
    // depth, which the composition reads at GameMotionRect: a field only the
    // game-motion composition reads otherwise).
    ComPtr<ID3D12PipelineState> graphics_pipeline_depth;
    ComPtr<ID3D12PipelineState> nvidia_graphics_pipeline_depth;
    ComPtr<ID3D12PipelineState> nvidia_bidirectional_graphics_pipeline_depth;
    ComPtr<ID3D12PipelineState> nvidia_triple_graphics_pipeline_depth;
    ComPtr<ID3D12PipelineState> nvidia_triple_bidirectional_graphics_pipeline_depth;
    ComPtr<ID3D12PipelineState> cockpit_mask_depth_pipeline;
    ComPtr<ID3D12Resource> cockpit_depth_target;
    ComPtr<ID3D12Resource> cockpit_depth_counters;
    ComPtr<ID3D12Resource> cockpit_depth_readback;
    bool pair_depth_bound{};
    std::array<std::array<float, 4>, kMaxReprojectionViews> pair_depth_constants{};
    std::uint64_t cockpit_depth_next_order{1};
    std::uint64_t cockpit_depth_harvested_order{};
    std::array<std::uint32_t, 4> cockpit_depth_harvested{}; // DCS Control (0282): 4, were 2
    // DCS Control (0282): the head-mesh pass, whether this pair looked for
    // head-fixed geometry, and the pairs it is still drawn for.
    ComPtr<ID3D12PipelineState> head_mesh_pipeline;
    bool pair_head_mesh{};
    std::array<std::array<float, 4>, kMaxReprojectionViews> pair_head_to_previous{};
    UINT head_mesh_pairs_left{};
    [[nodiscard]] ID3D12PipelineState* depth_pipeline(ID3D12PipelineState* pipeline) const noexcept {
        const std::array<std::pair<ID3D12PipelineState*, ID3D12PipelineState*>, 5> pairs{{
            {graphics_pipeline.Get(), graphics_pipeline_depth.Get()},
            {nvidia_graphics_pipeline.Get(), nvidia_graphics_pipeline_depth.Get()},
            {nvidia_bidirectional_graphics_pipeline.Get(),
                nvidia_bidirectional_graphics_pipeline_depth.Get()},
            {nvidia_triple_graphics_pipeline.Get(), nvidia_triple_graphics_pipeline_depth.Get()},
            {nvidia_triple_bidirectional_graphics_pipeline.Get(),
                nvidia_triple_bidirectional_graphics_pipeline_depth.Get()},
        }};
        for (const auto& [plain, depth] : pairs) {
            if (pipeline != nullptr && plain == pipeline) {
                return depth;
            }
        }
        return nullptr;
    }
    // DCS Control (0036): DCS's motion vectors. The compositions that read
    // them (made only with dcs_motion_enabled()), each the counterpart of the
    // plain NVIDIA composition named, without and with depth; the resample
    // and scatter; the resampled motion, the scatter and the counters; and
    // what the pair being recorded binds (per view the UseGameMotion bits).
    ComPtr<ID3D12PipelineState> nvidia_graphics_pipeline_motion;
    ComPtr<ID3D12PipelineState> nvidia_graphics_pipeline_depth_motion;
    ComPtr<ID3D12PipelineState> nvidia_bidirectional_graphics_pipeline_motion;
    ComPtr<ID3D12PipelineState> nvidia_bidirectional_graphics_pipeline_depth_motion;
    ComPtr<ID3D12PipelineState> nvidia_triple_graphics_pipeline_motion;
    ComPtr<ID3D12PipelineState> nvidia_triple_graphics_pipeline_depth_motion;
    ComPtr<ID3D12PipelineState> nvidia_triple_bidirectional_graphics_pipeline_motion;
    ComPtr<ID3D12PipelineState> nvidia_triple_bidirectional_graphics_pipeline_depth_motion;
    ComPtr<ID3D12PipelineState> dcs_motion_resample_pipeline;
    ComPtr<ID3D12PipelineState> dcs_motion_scatter_pipeline;
    ComPtr<ID3D12PipelineState> dcs_motion_near_pipeline; // DCS Control (0130)
    ComPtr<ID3D12Resource> dcs_motion_target;
    ComPtr<ID3D12Resource> dcs_motion_scatter;
    ComPtr<ID3D12Resource> dcs_motion_counters;
    ComPtr<ID3D12Resource> dcs_motion_readback;
    UINT dcs_motion_cell{4};
    UINT dcs_motion_cell_code{};
    UINT dcs_motion_test_bits{};
    bool pair_motion_bound{};
    std::array<UINT, kMaxReprojectionViews> pair_motion_bits{};
    // DCS Control (0128): [ofxr] dcs_motion_focus. The fine grid's resampled
    // motion and scatter (made only where the periphery's cell is coarser
    // than kDcsMotionFineCell: else the grid above is the fine one), whether
    // a pair may use a fine grid at all, and the pair's own target and
    // scatter (the grid it resampled into).
    ComPtr<ID3D12Resource> dcs_motion_fine_target;
    ComPtr<ID3D12Resource> dcs_motion_fine_scatter;
    bool dcs_motion_fine_ready{};
    ID3D12Resource* pair_motion_target{};
    ID3D12Resource* pair_motion_scatter{};
    [[nodiscard]] bool dcs_motion_focus_enabled() const noexcept {
        return nvidia_options.dcs_motion_focus && dcs_motion_enabled();
    }
    std::uint64_t dcs_motion_next_order{1};
    std::uint64_t dcs_motion_harvested_order{};
    std::array<std::uint32_t, 2> dcs_motion_harvested{};
    [[nodiscard]] bool dcs_motion_enabled() const noexcept {
        return nvidia_options.dcs_motion && nvidia_options.cockpit_mask &&
            backend == D3D12OpticalFlowBackend::nvidia;
    }
    // The MV counterpart of the plain NVIDIA composition `pipeline` (with
    // depth or without), or null.
    [[nodiscard]] ID3D12PipelineState* motion_pipeline(ID3D12PipelineState* pipeline, bool depth) const noexcept {
        const std::array<std::tuple<ID3D12PipelineState*, ID3D12PipelineState*, ID3D12PipelineState*>, 4> sets{{
            {nvidia_graphics_pipeline.Get(), nvidia_graphics_pipeline_motion.Get(),
                nvidia_graphics_pipeline_depth_motion.Get()},
            {nvidia_bidirectional_graphics_pipeline.Get(), nvidia_bidirectional_graphics_pipeline_motion.Get(),
                nvidia_bidirectional_graphics_pipeline_depth_motion.Get()},
            {nvidia_triple_graphics_pipeline.Get(), nvidia_triple_graphics_pipeline_motion.Get(),
                nvidia_triple_graphics_pipeline_depth_motion.Get()},
            {nvidia_triple_bidirectional_graphics_pipeline.Get(),
                nvidia_triple_bidirectional_graphics_pipeline_motion.Get(),
                nvidia_triple_bidirectional_graphics_pipeline_depth_motion.Get()},
        }};
        for (const auto& [plain, masked, with_depth] : sets) {
            if (pipeline != nullptr && plain == pipeline) {
                return depth ? with_depth : masked;
            }
        }
        return nullptr;
    }
    // The composition constants' per-view part of the MVs (UseGameMotion),
    // for the view and output about to be drawn; nothing without them.
    void apply_dcs_motion(SynthesisParameters& parameters, UINT view_index, UINT output) const noexcept {
        if (pair_motion_bound && view_index < kMaxReprojectionViews) {
            const UINT bits = pair_motion_bits[view_index];
            parameters.use_game_motion = bits == 0U ? 0U
                : bits | (output != 0U ? kDcsMotionOutputBit : kDcsMotionCountBit);
        }
    }
    // DCS Control (0104): the quality options' shader bits for this
    // synthesizer (NVIDIA backend only; 0 without a key, every composition
    // then exactly as before). Read per pair: set_fg_quality needs no rebuild.
    [[nodiscard]] UINT quality_bits() const noexcept {
        const std::uint32_t q = nvidia_options.fg_quality & kFgQualityAll;
        if (backend != D3D12OpticalFlowBackend::nvidia || q == 0U) {
            return 0U;
        }
        UINT bits = srgb_view_format(view_format) ? kQualityLinearInputBit : 0U;
        bits |= (q & kFgQualitySkyOcclusion) != 0U ? kQualitySkyOcclusionBit : 0U;
        bits |= (q & kFgQualityEdgeChoice) != 0U ? kQualityEdgeChoiceBit : 0U;
        bits |= (q & kFgQualityMaskBand) != 0U ? kQualityMaskBandBit : 0U;
        bits |= (q & kFgQualityHudGuard) != 0U ? kQualityHudGuardBit : 0U;
        bits |= (q & kFgQualityCover) != 0U ? kQualityCoverBit : 0U; // DCS Control (0130)
        return bits;
    }
    // DCS Control (0104): the quality bits next to the MVs' (apply_dcs_motion
    // leaves the field as it was without MVs, or writes bits 0-8 alone).
    void apply_quality(SynthesisParameters& parameters) const noexcept {
        parameters.use_game_motion = (parameters.use_game_motion & ~(kQualityShaderBits | kSharpCompositionBit)) |
            quality_bits() | sharp_composition_bit();
    }
    // DCS Control (0141): sharp_composition's shader bit for this synthesizer:
    // the key, NVIDIA backend, foveated layers (a composed swapchain stays
    // bilinear). Read per pair, as quality_bits.
    [[nodiscard]] UINT sharp_composition_bit() const noexcept {
        return backend == D3D12OpticalFlowBackend::nvidia && nvidia_options.foveated_layers &&
                (nvidia_options.fg_quality & kFgQualitySharpComposition) != 0U
            ? kSharpCompositionBit
            : 0U;
    }
    // The target-view mask the pair being recorded binds (t10).
    [[nodiscard]] ID3D12Resource* bound_cockpit_mask_target() const noexcept {
        return pair_depth_bound ? cockpit_depth_target.Get() : cockpit_mask_target.Get();
    }
    // The composition constants' per-view part of the depth (GameMotionRect),
    // for the view about to be drawn; nothing without depth.
    void apply_cockpit_depth(SynthesisParameters& parameters, UINT view_index) const noexcept {
        if (pair_depth_bound && view_index < kMaxReprojectionViews) {
            parameters.game_motion_rect = pair_depth_constants[view_index];
        }
    }
    // DCS Control (0123): the _extras twins of the compositions made
    // (create_composition_pipeline registers one per composition whose shader
    // has a twin). A twin's pipeline is made on its first use (pair_extras:
    // the first pair after a quality key is turned on; made at
    // creation when the options already have one), so a synthesizer with
    // every key off makes none and composes exactly as before 0104.
    // HUD fix: a _hud twin's pipeline, made on a thread of its own the first
    // time a pair needs it (a composition of these takes hundreds of
    // milliseconds to compile): never on the frame thread, and never without
    // `[ofxr] hud_fix`. It has its own references, so it outlives a rebuild.
    struct HudFixPipeline {
        ComPtr<ID3D12Device> device;
        ComPtr<ID3D12RootSignature> root;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC description{};
        ComPtr<ID3D12PipelineState> pipeline;
        std::atomic<std::uint8_t> state{0}; // 0 to make, 1 made, 2 failed
    };
    struct ExtrasTwin {
        ComPtr<ID3D12PipelineState> plain;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC description{};
        ComPtr<ID3D12PipelineState> pipeline;
        bool failed{};
        // DCS Control (0130): the _cover twin (has_cover: a composition with DCS's MVs), and both twins' places in a
        // background build's list.
        bool has_cover{};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC cover_description{};
        ComPtr<ID3D12PipelineState> cover_pipeline;
        bool cover_failed{};
        std::size_t build_index{};
        std::size_t cover_build_index{};
        // HUD fix: the _hud twins (ExtrasShader::hud) and what makes each.
        std::array<D3D12_SHADER_BYTECODE, 2> hud_shaders{};
        std::array<std::shared_ptr<HudFixPipeline>, 2> hud_pipelines{};
    };
    std::vector<ExtrasTwin> extras_twins;
    [[nodiscard]] HRESULT create_composition_pipeline(
        const D3D12_GRAPHICS_PIPELINE_STATE_DESC* description, REFIID riid, void** out) {
        const HRESULT result = device->CreateGraphicsPipelineState(description, riid, out);
        if (SUCCEEDED(result) && riid == __uuidof(ID3D12PipelineState) && out != nullptr && *out != nullptr) {
            if (const ExtrasShader* shader = find_extras_shader(description->PS.pShaderBytecode)) {
                ExtrasTwin twin{};
                twin.plain = static_cast<ID3D12PipelineState*>(*out);
                twin.description = *description;
                twin.description.PS = {shader->extras, shader->extras_size};
                twin.hud_shaders = shader->hud; // HUD fix
                if (shader->cover != nullptr) { // DCS Control (0130)
                    twin.has_cover = true;
                    twin.cover_description = *description;
                    twin.cover_description.PS = {shader->cover, shader->cover_size};
                }
                extras_twins.push_back(std::move(twin));
            }
        }
        return result;
    }
    // Whether the pair being recorded needs the _extras compositions: a
    // quality bit (quality_bits: NVIDIA only).
    [[nodiscard]] bool pair_extras() const noexcept {
        // DCS Control (0129): or a pair the diagnosis dump records (its code
        // is in the twins only; with no quality bit they compose as the plain).
        // DCS Control (0141): or sharp_composition in effect (its code too).
        return quality_bits() != 0U || sharp_composition_bit() != 0U || fg_diag_pair;
    }
    // DCS Control (0130): the pair's only quality key is dcs_motion_cover (and no diagnosis records): its _cover twin
    // (where the composition has one; the plain composition where it has no cover code).
    [[nodiscard]] bool pair_cover_only() const noexcept {
        const UINT bits = quality_bits();
        // DCS Control (0141): sharp_composition alone takes the light twin too.
        return !fg_diag_pair && ((bits & kQualityCoverBit) != 0U || (bits == 0U && sharp_composition_bit() != 0U)) &&
            (bits & kQualityShaderBits & ~(kQualityCoverBit | kQualityLinearInputBit)) == 0U;
    }
    // DCS Control (0125): with DCS's motion vectors (NVIDIA), the twins are
    // made on a thread of their own (start_extras_build), off the frame
    // thread: made there on first use, they held the first pair after a key
    // was turned on 369-824 ms. The build starts with the first pair that
    // needs a twin (a quality key turned on from all off), so a
    // session that never turns one on makes no twin and holds no extra
    // pipeline, as 0.7.0. A pair that needs a twin not made yet
    // composes with the plain pipeline and asks for that twin next (urgent),
    // so the key takes effect a pair or two later; each twin is taken over as
    // it is ready (extras_twin). The build has its own references (device,
    // root signatures, descriptions): a rebuild leaves it to stop after the
    // pipeline it is making, and only the destructor waits for it.
    struct ExtrasBuild {
        ComPtr<ID3D12Device> device;
        std::vector<ComPtr<ID3D12RootSignature>> roots;
        std::vector<D3D12_GRAPHICS_PIPELINE_STATE_DESC> descriptions;
        std::vector<ComPtr<ID3D12PipelineState>> pipelines;
        std::unique_ptr<std::atomic<std::uint8_t>[]> states; // 0 to make, 1 made, 2 failed
        std::atomic<int> urgent{-1};
        std::atomic<bool> stop{false};
        std::atomic<bool> done{false};
        std::atomic<std::uint64_t> microseconds{0};
    };
    std::shared_ptr<ExtrasBuild> extras_build;
    std::thread extras_build_thread;
    std::vector<std::thread> retired_extras_builds; // joined at the destructor
    std::uint64_t extras_build_microseconds{};       // the last build's, once it is done
    std::uint64_t extras_binds{};                    // compositions recorded with a twin (tests)
    bool extras_build_started{};                     // the background build was started for these twins
    [[nodiscard]] bool extras_twin_missing() const noexcept {
        for (const ExtrasTwin& twin : extras_twins) {
            if (twin.pipeline == nullptr && !twin.failed) return true;
            if (twin.has_cover && twin.cover_pipeline == nullptr && !twin.cover_failed) return true; // 0130
        }
        return false;
    }
    // DCS Control (0125): the background build of the twins, once for these
    // twins, with DCS's motion vectors and a twin still to make.
    void start_extras_build_once() noexcept {
        if (extras_build_started || extras_build != nullptr || !dcs_motion_enabled() || !extras_twin_missing()) return;
        extras_build_started = true;
        start_extras_build();
    }
    void retire_extras_build() noexcept {
        if (extras_build != nullptr) extras_build->stop.store(true, std::memory_order_relaxed);
        extras_build.reset();
        if (extras_build_thread.joinable()) {
            try {
                retired_extras_builds.push_back(std::move(extras_build_thread));
            } catch (...) {
                extras_build_thread.join();
            }
        }
    }
    void start_extras_build() noexcept {
        retire_extras_build();
        if (extras_twins.empty()) return;
        try {
            auto build = std::make_shared<ExtrasBuild>();
            build->device = device;
            build->descriptions.reserve(extras_twins.size() * 2U);
            for (ExtrasTwin& twin : extras_twins) {
                twin.build_index = build->descriptions.size();
                build->descriptions.push_back(twin.description);
                build->roots.emplace_back(twin.description.pRootSignature);
            }
            // DCS Control (0130): the _cover twins after them (the same list, the same thread).
            for (ExtrasTwin& twin : extras_twins) {
                if (!twin.has_cover) continue;
                twin.cover_build_index = build->descriptions.size();
                build->descriptions.push_back(twin.cover_description);
                build->roots.emplace_back(twin.cover_description.pRootSignature);
            }
            build->pipelines.resize(build->descriptions.size());
            build->states = std::make_unique<std::atomic<std::uint8_t>[]>(build->descriptions.size());
            for (std::size_t index = 0; index < build->descriptions.size(); ++index) build->states[index].store(0);
            extras_build_thread = std::thread([build] {
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                const auto started = std::chrono::steady_clock::now();
                const std::size_t count = build->descriptions.size();
                std::size_t next = 0;
                while (!build->stop.load(std::memory_order_relaxed)) {
                    std::size_t index = count;
                    const int urgent = build->urgent.exchange(-1, std::memory_order_acq_rel);
                    if (urgent >= 0 && static_cast<std::size_t>(urgent) < count &&
                        build->states[static_cast<std::size_t>(urgent)].load(std::memory_order_acquire) == 0U) {
                        index = static_cast<std::size_t>(urgent);
                    } else {
                        while (next < count && build->states[next].load(std::memory_order_acquire) != 0U) ++next;
                        index = next;
                    }
                    if (index >= count) break;
                    const bool made = SUCCEEDED(build->device->CreateGraphicsPipelineState(
                        &build->descriptions[index], IID_PPV_ARGS(build->pipelines[index].GetAddressOf())));
                    if (!made) build->pipelines[index].Reset();
                    build->states[index].store(made ? 1U : 2U, std::memory_order_release);
                }
                build->microseconds.store(static_cast<std::uint64_t>((std::max)(
                    std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - started).count(),
                    std::chrono::microseconds::rep{0})), std::memory_order_relaxed);
                build->done.store(true, std::memory_order_release);
            });
            extras_build = std::move(build);
        } catch (...) {
            extras_build.reset(); // no thread: the twins are made on first use, as in 0123
        }
    }
    // DCS Control (0130): `cover`: the _cover twin instead (the plain composition where there is none).
    // DCS Control (0141): `extras_without_cover`: where there is no _cover twin, the _extras one (sharp_composition's
    // code is in both) instead of the plain composition.
    [[nodiscard]] ID3D12PipelineState* extras_twin(
        ID3D12PipelineState* pipeline, bool cover = false, bool extras_without_cover = false) noexcept {
        if (pipeline == nullptr) return nullptr;
        for (std::size_t index = 0; index < extras_twins.size(); ++index) {
            ExtrasTwin& twin = extras_twins[index];
            if (twin.plain.Get() != pipeline) continue;
            if (cover && !twin.has_cover) {
                if (!extras_without_cover) return pipeline;
                cover = false;
            }
            ComPtr<ID3D12PipelineState>& made = cover ? twin.cover_pipeline : twin.pipeline;
            bool& failed = cover ? twin.cover_failed : twin.failed;
            const D3D12_GRAPHICS_PIPELINE_STATE_DESC& description = cover ? twin.cover_description : twin.description;
            const std::size_t at = cover ? twin.cover_build_index : twin.build_index;
            if (made == nullptr && !failed && extras_build != nullptr && at < extras_build->descriptions.size()) {
                // 0125: from the background build, or the plain pipeline until it is there.
                const std::uint8_t state = extras_build->states[at].load(std::memory_order_acquire);
                if (state == 0U) {
                    extras_build->urgent.store(static_cast<int>(at), std::memory_order_release);
                    return pipeline;
                }
                made = extras_build->pipelines[at];
                failed = state != 1U || made == nullptr; // the keys then do nothing here
            } else if (made == nullptr && !failed &&
                FAILED(device->CreateGraphicsPipelineState(&description, IID_PPV_ARGS(made.GetAddressOf())))) {
                failed = true; // the keys then do nothing for this composition
            }
            return made != nullptr ? made.Get() : pipeline;
        }
        return pipeline;
    }
    // The background build, once it has made every twin: its thread joined
    // (it has ended: no wait), its time kept. Called per pair; cheap.
    void finish_extras_build() noexcept {
        if (extras_build == nullptr || !extras_build->done.load(std::memory_order_acquire)) return;
        for (ExtrasTwin& twin : extras_twins) {
            if (twin.pipeline == nullptr && !twin.failed && twin.build_index < extras_build->descriptions.size()) {
                twin.pipeline = extras_build->pipelines[twin.build_index];
                twin.failed = extras_build->states[twin.build_index].load(std::memory_order_acquire) != 1U ||
                    twin.pipeline == nullptr;
            }
            // DCS Control (0130): and its _cover twin.
            if (twin.has_cover && twin.cover_pipeline == nullptr && !twin.cover_failed &&
                twin.cover_build_index < extras_build->descriptions.size()) {
                twin.cover_pipeline = extras_build->pipelines[twin.cover_build_index];
                twin.cover_failed = extras_build->states[twin.cover_build_index].load(std::memory_order_acquire) != 1U ||
                    twin.cover_pipeline == nullptr;
            }
        }
        extras_build_microseconds = extras_build->microseconds.load(std::memory_order_relaxed);
        extras_build.reset();
        if (extras_build_thread.joinable()) extras_build_thread.join();
    }
    // HUD fix. The still mask, half the image's size, kStillMaskSlicesPerView
    // slices per view: one for the synthesizer, not one per work slot, because
    // its ages carry over from pair to pair (the pairs run in order on one
    // queue). In COMMON between pairs, whether or not a pair was submitted.
    // `still_mask_serial`: the current capture of the last submitted pair that
    // built it; a pair whose previous capture is another starts the ages over.
    // The texture and the four passes are made on a thread of their own by
    // the first pair that needs them, as the _hud twins are.
    struct StillMaskParts {
        ComPtr<ID3D12Device> device;
        ComPtr<ID3D12RootSignature> root;
        ComPtr<ID3D12Resource> mask;
        ComPtr<ID3D12Resource> readback; // null: the picture is too small to be reported
        std::array<ComPtr<ID3D12PipelineState>, 4> passes; // build, dilate, coarse, reduce
        UINT views{};
        HRESULT result{E_PENDING};
        std::atomic<std::uint8_t> state{0}; // 0 to make, 1 made, 2 failed
    };
    std::shared_ptr<StillMaskParts> still_mask_parts;
    ComPtr<ID3D12Resource> still_mask; // the parts' texture, once made
    bool still_mask_settled{};         // made or failed, and logged
    UINT still_mask_parity{};
    std::uint64_t still_mask_serial{};
    bool pair_still_bound{}; // t13 holds this pair's mask
    bool pair_still_built{}; // it was recorded for this pair
    std::uint64_t hud_fix_binds{}; // compositions recorded with a _hud twin
    std::vector<std::thread> hud_fix_threads; // joined at the destructor
    // The key, NVIDIA backend, a composed image. With foveated layers too, each
    // layer's synthesizer with its own mask: a focus layer's field of view
    // follows the gaze, and the shader maps a place before the eye from one
    // frame's to the other's (still_image_place).
    [[nodiscard]] bool hud_fix_enabled() const noexcept {
        return backend == D3D12OpticalFlowBackend::nvidia &&
            (nvidia_options.fg_quality & kFgQualityHudFix) != 0U;
    }
    // The _hud twin of `pipeline` for this pair, or null until it is made: the
    // pair then composes without the fix, exactly as with it off.
    [[nodiscard]] ID3D12PipelineState* hud_fix_twin(ID3D12PipelineState* pipeline) noexcept {
        if (pipeline == nullptr) return nullptr;
        // The light one where the pair needs no quality option but the cover.
        const bool full = fg_diag_pair ||
            (quality_bits() & kQualityShaderBits & ~(kQualityCoverBit | kQualityLinearInputBit)) != 0U;
        for (ExtrasTwin& twin : extras_twins) {
            if (twin.plain.Get() != pipeline) continue;
            std::shared_ptr<HudFixPipeline>& made = twin.hud_pipelines[full ? 1U : 0U];
            if (made == nullptr) {
                try {
                    auto build = std::make_shared<HudFixPipeline>();
                    build->device = device;
                    build->root = twin.description.pRootSignature;
                    build->description = twin.description;
                    build->description.PS = twin.hud_shaders[full ? 1U : 0U];
                    hud_fix_threads.emplace_back([build] {
                        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                        const bool done = SUCCEEDED(build->device->CreateGraphicsPipelineState(
                            &build->description, IID_PPV_ARGS(build->pipeline.GetAddressOf())));
                        build->state.store(done ? 1U : 2U, std::memory_order_release);
                    });
                    made = std::move(build);
                } catch (...) {
                    return nullptr; // no thread: tried again by the next pair
                }
            }
            return made->state.load(std::memory_order_acquire) == 1U ? made->pipeline.Get() : nullptr;
        }
        return nullptr;
    }
    // `pipeline`, or its _extras twin when the pair needs it.
    [[nodiscard]] ID3D12PipelineState* with_extras(ID3D12PipelineState* pipeline) noexcept {
        finish_extras_build(); // DCS Control (0125)
        // HUD fix: its twin, which has the quality options too.
        if (pair_still_bound) {
            if (ID3D12PipelineState* const twin = hud_fix_twin(pipeline)) {
                ++hud_fix_binds;
                hud_fix_report().images.fetch_add(1, std::memory_order_relaxed);
                if (fg_diag_pair) fg_diag_twin = true;
                return twin;
            }
        }
        if (!pair_extras()) return pipeline;
        // DCS Control (0125): the background build normally starts when the
        // key is turned on (set_fg_quality); a pair that
        // needs a twin before that starts it here (a thread start, no
        // pipeline made here). Until a twin is there the pair composes with
        // the plain pipeline.
        start_extras_build_once();
        ID3D12PipelineState* const twin = extras_twin(pipeline, pair_cover_only(), // DCS Control (0130)
            sharp_composition_bit() != 0U); // DCS Control (0141)
        if (twin != pipeline) ++extras_binds;
        if (twin != pipeline && fg_diag_pair) fg_diag_twin = true; // DCS Control (0129)
        return twin;
    }
    // Every twin made now (the options have a key on at creation).
    void make_extras_twins() noexcept {
        for (ExtrasTwin& twin : extras_twins) {
            static_cast<void>(extras_twin(twin.plain.Get()));
            static_cast<void>(extras_twin(twin.plain.Get(), true)); // DCS Control (0130)
        }
    }
    // The composition for `pipeline`: its masked counterpart while the pair
    // being recorded binds a mask (record_cockpit_mask binds one only when
    // that counterpart exists), else itself.
    // DCS Control (0035): its depth counterpart while the pair binds depth.
    // DCS Control (0123): and its _extras twin when the pair needs it.
    [[nodiscard]] ID3D12PipelineState* composition_pipeline(
        ID3D12PipelineState* pipeline) noexcept {
        // DCS Control (0036): its MV counterpart while the pair binds MVs
        // (record_dcs_motion binds them only when that exists).
        ID3D12PipelineState* const motion =
            pair_motion_bound ? motion_pipeline(pipeline, pair_depth_bound) : nullptr;
        if (motion != nullptr) {
            return with_extras(motion);
        }
        ID3D12PipelineState* const depth = pair_depth_bound ? depth_pipeline(pipeline) : nullptr;
        if (depth != nullptr) {
            return with_extras(depth);
        }
        ID3D12PipelineState* const masked = pair_mask_bound ? masked_pipeline(pipeline) : nullptr;
        return with_extras(masked != nullptr ? masked : pipeline);
    }
    UINT cockpit_mask_cell{4};
    UINT cockpit_mask_cell_code{};
    // DCS Control (0049): [ofxr] hud_symbology (hud_enabled()). The passes
    // (made at first use), two clean copies of real frames (the two a pair
    // reads; made at first use, the images' size, their format family's
    // TYPELESS format), each tagged with the capture and the mask frame whose
    // symbology it had taken out (serial 0: nothing valid), and what the pair
    // being recorded uses (record_hud_removal to commit_hud_pair).
    std::unique_ptr<D3D12HudSymbologyPasses> hud_passes;
    bool hud_passes_failed{};
    struct HudClean {
        ComPtr<ID3D12Resource> texture;
        std::uint64_t serial{};
        std::uint64_t mask_seq{};
    };
    std::array<HudClean, 2> hud_clean{};
    // DCS Control (0055): the removal in place (xrfg/hud_symbology.hpp). Per
    // frame of the pair (0 previous, 1 current): the history texture cleaned,
    // and per view its slice and the pass rectangle whose original pixels the
    // backup holds (array slice = the view; empty: nothing taken out).
    struct HudInPlaceFrame {
        ID3D12Resource* frame{}; // the RollingSource's (it holds it)
        std::array<UINT, kMaxReprojectionViews> slices{};
        std::array<D3D12_RECT, kMaxReprojectionViews> boxes{};
        UINT views{};
    };
    struct HudPair {
        bool active{};
        int previous_entry{-1};
        int current_entry{-1};
        UINT next_call{};
        bool in_place{}; // DCS Control (0055)
        std::array<HudInPlaceFrame, 2> frames{};
    };
    HudPair hud_pair{};
    // DCS Control (0055): the two window-sized backups (previous, current
    // frame; made at first use and again, larger, when the rectangles
    // outgrow them: a work slot keeps the ones its pair used alive), and
    // whether the NVIDIA pair being submitted ran its pack (the history
    // cleaned) without its synthesis list (which puts it back) yet.
    std::array<ComPtr<ID3D12Resource>, 2> hud_backup{};
    std::array<std::uint64_t, 2> hud_backup_bytes{};
    unsigned helmet_reserved{};
    bool hud_restore_armed{};
    // DCS Control (0056): the pair being submitted's removal and restore, as
    // far as the flight log is concerned (result=24): a removal in place
    // recorded (views cleaned per frame), its copy-back recorded into the
    // pair's own list, the list holding the removal and the one holding the
    // copy-back submitted, a pair cleaned with full copies; the counts since
    // the last summary, when it was, this session's losses, the paths logged
    // (a bit per path x 4 + reason).
    struct HudRestoreTrack {
        bool removed{};
        std::array<UINT, 2> views{};
        bool restore_recorded{};
        bool removal_submitted{};
        bool restore_submitted{};
        bool full_copies{};
    };
    HudRestoreTrack hud_track{};
    HudRestoreCounts hud_restore_counts{};
    std::uint64_t hud_restore_summary_ms{};
    std::uint64_t hud_restore_losses{};
    std::uint32_t hud_paths_logged{};
    // DCS Control (0054): the coverage alpha per eye, pair-wide and latched
    // (HudAlphaLatch); this synthesizer's number in the allocation record
    // (result=22, from 1; 0 until it needs one) and its HUD bytes.
    HudAlphaLatch hud_alpha_latch;
    std::uint32_t hud_owner{};
    std::uint64_t hud_bytes{};
    [[nodiscard]] std::uint32_t hud_allocation_owner() noexcept {
        if (hud_owner == 0) {
            static std::atomic<std::uint32_t> next_owner{1};
            hud_owner = std::max<std::uint32_t>(next_owner.fetch_add(1, std::memory_order_relaxed) % 256U, 1U);
        }
        return hud_owner;
    }
    // DCS Control (0055): `replaced_bytes`, an allocation of the owner's this
    // one replaces (no longer counted in its total). Returns this one's bytes.
    std::uint64_t log_hud_allocation(HudAllocationKind kind, const D3D12_RESOURCE_DESC& description,
        std::uint32_t count, D3D12_HEAP_TYPE heap_type = D3D12_HEAP_TYPE_DEFAULT,
        std::uint64_t replaced_bytes = 0) noexcept {
        HudAllocation allocation{};
        allocation.kind = kind;
        allocation.format = description.Format;
        allocation.width = static_cast<std::uint32_t>(std::min<UINT64>(description.Width, 0xffffffffULL));
        allocation.height = description.Height;
        allocation.array_size = description.DepthOrArraySize;
        allocation.count = count;
        allocation.owner = hud_allocation_owner();
        const D3D12_RESOURCE_ALLOCATION_INFO info = device->GetResourceAllocationInfo(0, 1, &description);
        allocation.bytes = info.SizeInBytes != UINT64_MAX ? info.SizeInBytes : 0U;
        if (heap_type == D3D12_HEAP_TYPE_DEFAULT) {
            hud_bytes -= std::min(hud_bytes, replaced_bytes); // DCS Control (0055)
            hud_bytes += allocation.bytes;
        }
        const HudAllocationRecord record = hud_allocation_record(allocation, hud_bytes);
        bridge_flight_logger().event(BridgeFlightOperation::cockpit_mask, 22, record.a, record.b, record.c);
        notify_hud_allocation(record); // DCS Control (0055): the tests'
        return allocation.bytes;
    }
    // DCS Control (0056): a result=24 record into the flight log (and the
    // tests' observer).
    void log_hud_restore(HudRestoreRecord record) noexcept {
        record.owner = hud_allocation_owner();
        const HudRestoreFields fields = hud_restore_fields(record);
        bridge_flight_logger().event(BridgeFlightOperation::cockpit_mask, kHudRestoreResult, fields.a, fields.b,
            fields.c);
        notify_hud_restore(fields);
    }
    // DCS Control (0056): the clean path a pair takes, logged once per path
    // and reason (record 3).
    void log_hud_clean_path(HudCleanPathReason reason) noexcept {
        const HudCleanPath path = reason == HudCleanPathReason::none ? HudCleanPath::in_place : HudCleanPath::full_copies;
        const std::uint32_t bit = 1U << (static_cast<std::uint32_t>(path) * 4U + static_cast<std::uint32_t>(reason));
        if ((hud_paths_logged & bit) != 0) {
            return;
        }
        hud_paths_logged |= bit;
        HudRestoreRecord record{};
        record.kind = HudRestoreRecordKind::path;
        record.path = path;
        record.reason = reason;
        log_hud_restore(record);
    }
    // DCS Control (0056): the counts since the last summary as record 1,
    // when 10 s have passed (or `now`, the synthesizer going idle) and any
    // pair cleaned the HUD.
    void log_hud_restore_summary(bool now) noexcept {
        const std::uint64_t ms = GetTickCount64();
        if (hud_restore_summary_ms == 0) {
            hud_restore_summary_ms = ms;
        }
        const std::uint64_t elapsed = ms - hud_restore_summary_ms;
        if (!now && elapsed < kHudRestoreSummaryMs) {
            return;
        }
        if (hud_restore_counts.any()) {
            HudRestoreRecord record{};
            record.kind = HudRestoreRecordKind::summary;
            record.counts = hud_restore_counts;
            record.counts.seconds = (elapsed + 500U) / 1000U;
            log_hud_restore(record);
        }
        hud_restore_counts = {};
        hud_restore_summary_ms = ms;
    }
    // DCS Control (0056): what became of the submitted pair's removal in
    // place: put back after the pair, by the NVIDIA restore list (the pair
    // failed after its pack), or lost: logged at once (record 2), as the
    // history may then keep frames without their HUD.
    void account_hud_restore(WorkSlot& slot, HRESULT result) noexcept {
        const HudRestoreTrack track = hud_track;
        hud_track = {};
        if (track.full_copies && SUCCEEDED(result)) {
            ++hud_restore_counts.full_copy_pairs;
        }
        HudRestoreLoss loss = HudRestoreLoss::none;
        if (track.removed && track.removal_submitted) {
            ++hud_restore_counts.pairs;
            if (track.restore_submitted && track.restore_recorded) {
                ++hud_restore_counts.restored;
            } else if (track.restore_submitted) {
                loss = HudRestoreLoss::not_recorded;
            } else if (hud_restore_armed) {
                if (restore_hud_after_failure(slot)) {
                    ++hud_restore_counts.failure_restored;
                } else {
                    loss = HudRestoreLoss::list_missing;
                }
            } else {
                loss = HudRestoreLoss::no_restore_list;
            }
        } else if (FAILED(result) && hud_restore_armed) {
            static_cast<void>(restore_hud_after_failure(slot)); // as 0055
        }
        hud_restore_armed = false;
        if (loss != HudRestoreLoss::none) {
            ++hud_restore_counts.lost;
            HudRestoreRecord record{};
            record.kind = HudRestoreRecordKind::lost;
            record.loss = loss;
            record.losses = ++hud_restore_losses;
            record.slot = static_cast<std::uint32_t>(&slot - work_slots.data());
            record.previous_views = track.views[0];
            record.current_views = track.views[1];
            log_hud_restore(record);
        }
        log_hud_restore_summary(false);
    }
    [[nodiscard]] bool hud_enabled() const noexcept {
        return nvidia_options.hud_symbology && nvidia_options.cockpit_mask;
    }
    bool synthesis_enabled{};
    bool completion_unknown{};
    bool ffx_context_created{};
    bool flow_output_consumed{};
    // DCS Control (0268): a prime has run, so packed_color rests in
    // NON_PIXEL_SHADER_RESOURCE, not as it was created.
    bool packed_color_read{};
    // DCS Control (0267): what the FidelityFX context has seen; the runs
    // recorded, for the tests.
    FidelityFxSeed fidelityfx_seed;
    std::uint64_t fidelityfx_runs{};
    bool nvidia_gpu_timing_enabled{};

    // DCS VR Control (0010): the smooth cursor (smooth_cursor.hlsl). The
    // template and state buffers exist from initialize on, so every
    // descriptor block names real resources whether or not it is used; the
    // rest is made by set_smooth_cursor. Every buffer rests in COMMON between
    // submissions and is promoted where it is used.
    ComPtr<ID3D12Resource> cursor_templates;
    ComPtr<ID3D12Resource> cursor_state;
    ComPtr<ID3D12Resource> cursor_candidates;
    // The motion pass's and the search's dispatch sizes, which the detection
    // decides on the GPU (ExecuteIndirect).
    ComPtr<ID3D12Resource> cursor_arguments;
    ComPtr<ID3D12CommandSignature> cursor_dispatch_signature;
    ComPtr<ID3D12Resource> cursor_upload;
    ComPtr<ID3D12CommandAllocator> cursor_upload_allocator;
    ComPtr<ID3D12GraphicsCommandList> cursor_upload_list;
    ComPtr<ID3D12Resource> cursor_stats_readback;
    ComPtr<ID3D12RootSignature> cursor_root_signature;
    ComPtr<ID3D12PipelineState> cursor_begin_pipeline;
    ComPtr<ID3D12PipelineState> cursor_motion_pipeline;
    ComPtr<ID3D12PipelineState> cursor_arguments_pipeline;
    ComPtr<ID3D12PipelineState> cursor_search_pipeline;
    ComPtr<ID3D12PipelineState> cursor_verify_pipeline;
    ComPtr<ID3D12PipelineState> cursor_gate_pipeline;
    // (0011) The diagnostic capture: its pipeline, its buffer and readback,
    // and how many were taken.
    ComPtr<ID3D12PipelineState> cursor_capture_pipeline;
    ComPtr<ID3D12Resource> cursor_capture;
    ComPtr<ID3D12Resource> cursor_capture_readback;
    std::filesystem::path cursor_capture_directory;
    // DCS Control (0016): the thread writing the last capture's files, joined
    // before the next one starts and in ~Impl, so it cannot outlive the
    // module; cursor_capture_writing is cleared by it as it finishes.
    std::thread cursor_capture_thread;
    std::atomic<bool> cursor_capture_writing{false};
    std::uint32_t cursor_capture_limit{};
    std::uint32_t cursor_capture_interval_ms{};
    std::uint32_t cursor_captures{};
    std::uint64_t cursor_capture_last_ms{};
    // The slot whose list holds the capture not yet written, or none.
    std::uint64_t cursor_capture_fence{};
    bool cursor_capture_pending{};
    bool cursor_capture_now{};
    // The pass that redraws the pixels around the cursor after the
    // composition (frame_synthesis.hlsl CursorRegionVS/CursorCompositePS).
    ComPtr<ID3D12PipelineState> cursor_composite_pipeline;
    bool cursor_enabled{};
    UINT cursor_template_count{};
    bool cursor_follow_mouse{}; // DCS Control (0082)
    ComPtr<ID3D12PipelineState> cursor_pick_pipeline;
    UINT cursor_tiles_x{};
    UINT cursor_tiles_y{};
    std::uint32_t cursor_active_milliseconds{5000};
    std::int32_t cursor_x{};
    std::int32_t cursor_y{};
    bool cursor_position_known{};
    std::uint64_t cursor_moved_milliseconds{};
    std::uint64_t cursor_now_milliseconds{};
    // Which application frame's detection each of the two ring entries
    // holds (its capture serial; 0 none).
    std::array<std::uint64_t, 2> cursor_entry_serial{};
    // The Windows cursor as it was noted for the last submitted frame.
    std::uint64_t cursor_pointer_serial{};
    std::int32_t cursor_pointer_x{};
    std::int32_t cursor_pointer_y{};
    // ... and for the last frame the detection judged: where its place of the
    // cursor (kConfirmBase) stands.
    std::int32_t cursor_judged_x{};
    std::int32_t cursor_judged_y{};
    // This pair's plan: set by submit_pair, read by the recorders.
    struct CursorPlan {
        bool run{};
        bool detect_previous{};
        bool belief_stale{};
        bool mouse_known{};
        UINT previous_entry{};
        UINT current_entry{1};
        std::array<float, 2> mouse_delta{};
        // Foveated layers, round 4: on the periphery layer the pair runs no
        // detection: it takes the focus layer's record of the same pair
        // (one per view) and converts it (record_cursor_import).
        bool follow{};
        std::array<D3D12FoveatedLink::CursorRecord, kMaxReprojectionViews> sources{};
        // Round 8: the roles are the other way round (the periphery layer
        // detects, the focus layer follows its record), and the focus layer
        // also runs its own detection first: `refine`, the import comes
        // after it and leaves its record where the two agree.
        bool refine{};
    };
    CursorPlan cursor_plan{};
    // Round 8: D3D12SmoothCursorOptions::small_sprite.
    bool cursor_small{};
    // The scale its detection enlarges the image to, fixed the first time it
    // is known (the tracking and the mouse's gain are in enlarged pixels);
    // 0 until then, and the detection does not run.
    float cursor_enlarge{};
    // A view's pixels per tangent across its image.
    [[nodiscard]] float view_density(const D3D12ReprojectionView& view) const noexcept {
        const float span = std::tan(view.fov.angle_right) - std::tan(view.fov.angle_left);
        const float width = view.image_rect.width != 0
            ? static_cast<float>(view.image_rect.width)
            : static_cast<float>(image_description.Width);
        return span > 1.0e-6F ? width / span : 0.0F;
    }
    // Fixes the scale: a quarter step, 1 to 8, and no more tiles than the
    // search's 16 bits name. False: not usable (the detection stays off).
    [[nodiscard]] bool fix_cursor_enlarge(float wanted) noexcept {
        if (!(wanted > 1.0F)) {
            return false;
        }
        float factor = std::clamp(std::round(wanted * 4.0F) / 4.0F, 1.25F, 8.0F);
        const auto tiles = [&](float by) {
            const UINT64 across = (static_cast<UINT64>(std::lround(
                static_cast<float>(image_description.Width) * by)) + kCursorTileSize - 1U) / kCursorTileSize;
            const UINT64 down = (static_cast<UINT64>(std::lround(
                static_cast<float>(image_description.Height) * by)) + kCursorTileSize - 1U) / kCursorTileSize;
            return std::pair<UINT64, UINT64>{across, down};
        };
        while (factor > 1.25F && tiles(factor).first * tiles(factor).second > 0x10000U) {
            factor -= 0.25F;
        }
        if (tiles(factor).first * tiles(factor).second > 0x10000U) {
            return false;
        }
        cursor_enlarge = factor;
        cursor_tiles_x = static_cast<UINT>(tiles(factor).first);
        cursor_tiles_y = static_cast<UINT>(tiles(factor).second);
        return true;
    }
    // Foveated layers, round 4: CursorImportCS, made when first needed.
    ComPtr<ID3D12PipelineState> cursor_import_pipeline;
    // Round 8: the passes that read the frames, built for an enlarged image
    // (smooth_cursor.hlsl, XRFG_CURSOR_ENLARGE); made with small_sprite.
    ComPtr<ID3D12PipelineState> cursor_motion_enlarged_pipeline;
    ComPtr<ID3D12PipelineState> cursor_search_enlarged_pipeline;
    ComPtr<ID3D12PipelineState> cursor_verify_enlarged_pipeline;
    ComPtr<ID3D12PipelineState> cursor_pick_enlarged_pipeline;
    [[nodiscard]] HRESULT create_cursor_enlarged_pipelines(UINT node_mask) noexcept {
        const auto pipeline = [&](const BYTE* code, std::size_t size,
                                  ComPtr<ID3D12PipelineState>* output) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
            compute.pRootSignature = cursor_root_signature.Get();
            compute.CS = {code, size};
            compute.NodeMask = node_mask;
            return device->CreateComputePipelineState(
                &compute, IID_PPV_ARGS(output->GetAddressOf()));
        };
        HRESULT result = pipeline(g_xrfg_cursor_motion_enlarged_shader,
            sizeof(g_xrfg_cursor_motion_enlarged_shader), &cursor_motion_enlarged_pipeline);
        if (SUCCEEDED(result)) {
            result = pipeline(g_xrfg_cursor_search_enlarged_shader,
                sizeof(g_xrfg_cursor_search_enlarged_shader), &cursor_search_enlarged_pipeline);
        }
        if (SUCCEEDED(result)) {
            result = pipeline(g_xrfg_cursor_verify_enlarged_shader,
                sizeof(g_xrfg_cursor_verify_enlarged_shader), &cursor_verify_enlarged_pipeline);
        }
        if (SUCCEEDED(result)) {
            result = pipeline(g_xrfg_cursor_pick_enlarged_shader,
                sizeof(g_xrfg_cursor_pick_enlarged_shader), &cursor_pick_enlarged_pipeline);
        }
        return result;
    }
    bool cursor_import_failed{};
    D3D12SmoothCursorStats cursor_stats{};
    std::uint64_t cursor_stats_order{};
    std::uint64_t cursor_next_order{1};
    D3D12SmoothCursorStats cursor_logged{};
    std::uint64_t cursor_log_milliseconds{};

    // DCS Control (0053): the HUD captures (set_hud_capture). Each set is one
    // eye's region of the synthetic and of its two real frames, in one
    // readback buffer at `offset`s (rows `row_pitch` apart); recorded into a
    // pair's list (recorded), pending until that pair's fence passes, then
    // read and written by a thread of its own (hud_capture_writing until it
    // is done; nothing is recorded meanwhile).
    struct HudCaptureImage {
        UINT64 offset{};
        UINT row_pitch{};
        DXGI_FORMAT format{DXGI_FORMAT_UNKNOWN};
        UINT bytes_per_pixel{};
    };
    struct HudCaptureSet {
        std::string stem;
        std::string info;
        UINT width{};
        UINT height{};
        std::array<HudCaptureImage, 3> images{}; // synth, prev, cur
        std::uint64_t log_a{};
        std::uint64_t log_b{};
        std::uint64_t log_c{};
    };
    enum class HudCaptureState { idle, recorded, pending };
    D3D12HudCaptureOptions hud_capture_options;
    bool hud_capture_on{};
    std::unique_ptr<HudSymbologyWindowReader> hud_capture_reader;
    ComPtr<ID3D12Resource> hud_capture_readback;
    UINT64 hud_capture_readback_size{};
    std::vector<HudCaptureSet> hud_capture_sets;
    HudCaptureState hud_capture_state{HudCaptureState::idle};
    std::uint64_t hud_capture_fence{};
    std::thread hud_capture_thread;
    std::atomic<bool> hud_capture_writing{false};
    // What 0049 did with the pair being recorded (its code 20 outcome):
    // views left as before (and the last reason), views cleaned, and the
    // re-adds into each synthetic output.
    struct HudCaptureOutcome {
        bool fallback{};
        std::uint32_t reason{};
        UINT cleaned_views{};
        std::array<UINT, 2> readds{};
    };
    HudCaptureOutcome hud_capture_outcome{};

    ~Impl() {
        if (cursor_capture_thread.joinable()) {
            cursor_capture_thread.join();
        }
        // DCS Control (0129): the diagnosis dump's pair list and its writer
        // (it writes what is queued, then stops).
        fg_diag_end_session();
        fg_diag_stop_writer();
        // DCS Control (0125): a background _extras build stops after the
        // pipeline it is making.
        retire_extras_build();
        for (std::thread& build : retired_extras_builds) {
            if (build.joinable()) build.join();
        }
        for (std::thread& build : hud_fix_threads) { // HUD fix
            if (build.joinable()) build.join();
        }
        if (hud_capture_thread.joinable()) { // DCS Control (0053)
            hud_capture_thread.join();
        }
        // Nothing outside this object waits on the synthesis queue. Its work
        // writes into the slot command allocators and reads the history
        // slots, so releasing them with submissions still in flight is a
        // use-after-free - which the debug layer reports at destruction
        // rather than where it happened. When the synthesis runs on the
        // application's queue the application drains it; on a queue of the
        // layer's own, nobody does.
        //
        // Signal a fresh value rather than waiting on the tracked one. A
        // deferred current copy that was never flushed has already reserved
        // last_submitted_fence_value, and nothing will ever signal it, so
        // waiting there would hang instead of draining. The acquire fence is
        // used because its values are not part of that bookkeeping.
        if (queue != nullptr && acquire_fence != nullptr &&
            fence_event != nullptr) {
            const std::uint64_t drain = next_acquire_fence_value++;
            if (SUCCEEDED(queue->Signal(acquire_fence.Get(), drain))) {
                static_cast<void>(wait_for_fence(acquire_fence.Get(), drain));
                // DCS Control (0053): the queue has drained: a pending HUD
                // capture's copies ran (its fence may be a deferred copy's
                // that nothing signals now).
                write_hud_captures(true);
                if (hud_capture_thread.joinable()) {
                    hud_capture_thread.join();
                }
            }
        }
        if (ffx_context_created) {
            static_cast<void>(ffxOpticalflowContextDestroy(&ffx_context));
        }
        if (nvidia_fence != nullptr && last_nvidia_fence_value != 0) {
            static_cast<void>(wait_for_fence(
                nvidia_fence.Get(),
                last_nvidia_fence_value));
        }
        if (nvidia_first_eye_fence != nullptr && last_nvidia_first_eye_value != 0) { // 0276
            static_cast<void>(wait_for_fence(
                nvidia_first_eye_fence.Get(), last_nvidia_first_eye_value));
        }
        if (nvidia_api.nvOFUnregisterResourceD3D12 != nullptr) {
            for (WorkSlot& slot : work_slots) {
                for (NvidiaEyeResources& eye : slot.nvidia_eyes) {
                    const std::array<NvOFGPUBufferHandle*, 6> handles{
                        &eye.backward_cost_handle,
                        &eye.backward_flow_handle,
                        &eye.cost_handle,
                        &eye.flow_handle,
                        &eye.current_input_handle,
                        &eye.previous_input_handle,
                    };
                    for (NvOFGPUBufferHandle* handle : handles) {
                        if (*handle == nullptr) {
                            continue;
                        }
                        NV_OF_UNREGISTER_RESOURCE_PARAMS_D3D12 parameters{};
                        parameters.hOFGpuBuffer = *handle;
                        static_cast<void>(
                            nvidia_api.nvOFUnregisterResourceD3D12(&parameters));
                        *handle = nullptr;
                    }
                }
            }
        }
        for (WorkSlot& slot : work_slots) {
            for (NvidiaEyeResources& eye : slot.nvidia_eyes) {
                eye.backward_cost.Reset();
                eye.backward_flow.Reset();
                eye.cost.Reset();
                eye.flow.Reset();
                eye.current_input.Reset();
                eye.previous_input.Reset();
            }
        }
        if (nvidia_api.nvOFDestroy != nullptr) {
            for (NvOFHandle& context : nvidia_contexts) {
                if (context == nullptr) {
                    continue;
                }
                static_cast<void>(nvidia_api.nvOFDestroy(context));
                context = nullptr;
            }
        }
        if (nvidia_module != nullptr) {
            FreeLibrary(nvidia_module);
            nvidia_module = nullptr;
        }
        if (fence_event != nullptr) {
            CloseHandle(fence_event);
        }
    }

    // DCS Control (0057): 0033's fast_composition_enabled and
    // composition_shader (the still-tile variants) are gone.
    [[nodiscard]] HRESULT create_root_signature_and_pipelines(UINT node_mask) noexcept {
        std::array<D3D12_DESCRIPTOR_RANGE, 2> ranges{};
        ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ranges[0].NumDescriptors = kSrvDescriptorCount;
        ranges[0].BaseShaderRegister = 0;
        ranges[0].RegisterSpace = 0;
        ranges[0].OffsetInDescriptorsFromTableStart = 0;
        ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ranges[1].NumDescriptors = kUavDescriptorCount;
        ranges[1].BaseShaderRegister = 0;
        ranges[1].RegisterSpace = 0;
        ranges[1].OffsetInDescriptorsFromTableStart = 0;

        std::array<D3D12_ROOT_PARAMETER, 3> parameters{};
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[0].DescriptorTable.NumDescriptorRanges = 1;
        parameters[0].DescriptorTable.pDescriptorRanges = &ranges[0];
        parameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[1].DescriptorTable.NumDescriptorRanges = 1;
        parameters[1].DescriptorTable.pDescriptorRanges = &ranges[1];
        parameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[2].Constants.ShaderRegister = 0;
        parameters[2].Constants.RegisterSpace = 0;
        parameters[2].Constants.Num32BitValues = kSynthesisConstantCount;
        parameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        D3D12_ROOT_SIGNATURE_DESC root_description{};
        root_description.NumParameters = static_cast<UINT>(parameters.size());
        root_description.pParameters = parameters.data();
        D3D12_STATIC_SAMPLER_DESC linear_clamp{};
        linear_clamp.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        linear_clamp.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        linear_clamp.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        linear_clamp.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        linear_clamp.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        linear_clamp.MaxLOD = 0.0F;
        linear_clamp.ShaderRegister = 0;
        linear_clamp.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        root_description.NumStaticSamplers = 1;
        root_description.pStaticSamplers = &linear_clamp;
        root_description.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ComPtr<ID3DBlob> serialized;
        ComPtr<ID3DBlob> error;
        HRESULT result = D3D12SerializeRootSignature(
            &root_description,
            D3D_ROOT_SIGNATURE_VERSION_1,
            serialized.GetAddressOf(),
            error.GetAddressOf());
        if (FAILED(result)) {
            return result;
        }
        result = device->CreateRootSignature(
            node_mask,
            serialized->GetBufferPointer(),
            serialized->GetBufferSize(),
            IID_PPV_ARGS(root_signature.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }

        D3D12_COMPUTE_PIPELINE_STATE_DESC compute_description{};
        compute_description.pRootSignature = root_signature.Get();
        compute_description.CS = {
            g_xrfg_pack_flow_input_shader,
            sizeof(g_xrfg_pack_flow_input_shader),
        };
        compute_description.NodeMask = node_mask;
        result = device->CreateComputePipelineState(
            &compute_description,
            IID_PPV_ARGS(pack_pipeline.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }

        compute_description.CS = {
            g_xrfg_nvidia_pack_flow_input_shader,
            sizeof(g_xrfg_nvidia_pack_flow_input_shader),
        };
        result = device->CreateComputePipelineState(
            &compute_description,
            IID_PPV_ARGS(nvidia_pack_pipeline.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }

        compute_description.CS = {
            g_xrfg_nvidia_pack_luma_input_shader,
            sizeof(g_xrfg_nvidia_pack_luma_input_shader),
        };
        result = device->CreateComputePipelineState(
            &compute_description,
            IID_PPV_ARGS(nvidia_luma_pack_pipeline.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }

        // DCS Control (0031).
        compute_description.CS = {
            g_xrfg_cockpit_mask_resample_shader,
            sizeof(g_xrfg_cockpit_mask_resample_shader),
        };
        result = device->CreateComputePipelineState(
            &compute_description,
            IID_PPV_ARGS(cockpit_mask_pipeline.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }
        // DCS Control (0035): the depth's resample (where it cannot be made,
        // no pair binds depth).
        if (nvidia_options.cockpit_mask && nvidia_options.cockpit_depth) {
            compute_description.CS = {
                g_xrfg_cockpit_mask_resample_depth_shader,
                sizeof(g_xrfg_cockpit_mask_resample_depth_shader),
            };
            if (FAILED(device->CreateComputePipelineState(
                    &compute_description, IID_PPV_ARGS(cockpit_mask_depth_pipeline.GetAddressOf())))) {
                cockpit_mask_depth_pipeline.Reset();
            }
        }
        // DCS Control (0036): the MVs' resample and scatter (where they
        // cannot be made, no pair binds MVs).
        if (dcs_motion_enabled()) {
            compute_description.CS = {
                g_xrfg_dcs_motion_resample_shader, sizeof(g_xrfg_dcs_motion_resample_shader)};
            if (FAILED(device->CreateComputePipelineState(
                    &compute_description, IID_PPV_ARGS(dcs_motion_resample_pipeline.GetAddressOf())))) {
                dcs_motion_resample_pipeline.Reset();
            }
            compute_description.CS = {
                g_xrfg_dcs_motion_scatter_shader, sizeof(g_xrfg_dcs_motion_scatter_shader)};
            if (FAILED(device->CreateComputePipelineState(
                    &compute_description, IID_PPV_ARGS(dcs_motion_scatter_pipeline.GetAddressOf())))) {
                dcs_motion_scatter_pipeline.Reset();
            }
            // DCS Control (0130): dcs_motion_cover's reach flag (where it
            // cannot be made, the composition never sees an aircraft near).
            compute_description.CS = {g_xrfg_dcs_motion_near_shader, sizeof(g_xrfg_dcs_motion_near_shader)};
            if (FAILED(device->CreateComputePipelineState(
                    &compute_description, IID_PPV_ARGS(dcs_motion_near_pipeline.GetAddressOf())))) {
                dcs_motion_near_pipeline.Reset();
            }
        }
        D3D12_GRAPHICS_PIPELINE_STATE_DESC graphics_description{};
        graphics_description.pRootSignature = root_signature.Get();
        graphics_description.VS = {
            g_xrfg_fullscreen_vertex_shader,
            sizeof(g_xrfg_fullscreen_vertex_shader),
        };
        graphics_description.PS = {
            g_xrfg_synthesize_midpoint_pixel_shader,
            sizeof(g_xrfg_synthesize_midpoint_pixel_shader),
        };
        graphics_description.BlendState.AlphaToCoverageEnable = FALSE;
        graphics_description.BlendState.IndependentBlendEnable = FALSE;
        D3D12_RENDER_TARGET_BLEND_DESC& target_blend =
            graphics_description.BlendState.RenderTarget[0];
        target_blend.BlendEnable = FALSE;
        target_blend.LogicOpEnable = FALSE;
        target_blend.SrcBlend = D3D12_BLEND_ONE;
        target_blend.DestBlend = D3D12_BLEND_ZERO;
        target_blend.BlendOp = D3D12_BLEND_OP_ADD;
        target_blend.SrcBlendAlpha = D3D12_BLEND_ONE;
        target_blend.DestBlendAlpha = D3D12_BLEND_ZERO;
        target_blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        target_blend.LogicOp = D3D12_LOGIC_OP_NOOP;
        target_blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        graphics_description.SampleMask = std::numeric_limits<UINT>::max();
        graphics_description.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        graphics_description.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        graphics_description.RasterizerState.FrontCounterClockwise = FALSE;
        graphics_description.RasterizerState.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
        graphics_description.RasterizerState.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
        graphics_description.RasterizerState.SlopeScaledDepthBias =
            D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
        graphics_description.RasterizerState.DepthClipEnable = TRUE;
        graphics_description.RasterizerState.MultisampleEnable = FALSE;
        graphics_description.RasterizerState.AntialiasedLineEnable = FALSE;
        graphics_description.RasterizerState.ForcedSampleCount = 0;
        graphics_description.RasterizerState.ConservativeRaster =
            D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
        graphics_description.DepthStencilState.DepthEnable = FALSE;
        graphics_description.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        graphics_description.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        graphics_description.DepthStencilState.StencilEnable = FALSE;
        graphics_description.DepthStencilState.StencilReadMask = D3D12_DEFAULT_STENCIL_READ_MASK;
        graphics_description.DepthStencilState.StencilWriteMask = D3D12_DEFAULT_STENCIL_WRITE_MASK;
        graphics_description.InputLayout = {nullptr, 0};
        graphics_description.IBStripCutValue = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED;
        graphics_description.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        graphics_description.NumRenderTargets = 1;
        graphics_description.RTVFormats[0] = view_format;
        graphics_description.DSVFormat = DXGI_FORMAT_UNKNOWN;
        graphics_description.SampleDesc.Count = 1;
        graphics_description.SampleDesc.Quality = 0;
        graphics_description.NodeMask = node_mask;
        result = create_composition_pipeline(
            &graphics_description,
            IID_PPV_ARGS(graphics_pipeline.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }
        // DCS Control (0057): 0033's still-tile counterparts (make_still) are
        // gone with [ofxr] fast_composition.
        // DCS Control (0031): the masked counterparts, made the same way.
        // DCS Control (0035): and with [ofxr] cockpit_depth their depth
        // counterparts (one that cannot be made leaves its pairs to the
        // masked composition).
        // DCS Control (0036): and with [ofxr] dcs_motion (NVIDIA) their MV
        // counterparts, masked and with depth (one that cannot be made leaves
        // its pairs to the flow).
        const auto make_masked = [&](D3D12_SHADER_BYTECODE masked_shader,
                                     ComPtr<ID3D12PipelineState>& masked,
                                     D3D12_SHADER_BYTECODE depth_shader,
                                     ComPtr<ID3D12PipelineState>& depth,
                                     D3D12_SHADER_BYTECODE masked_motion_shader = {},
                                     ComPtr<ID3D12PipelineState>* masked_motion = nullptr,
                                     D3D12_SHADER_BYTECODE depth_motion_shader = {},
                                     ComPtr<ID3D12PipelineState>* depth_motion = nullptr) -> HRESULT {
            if (!nvidia_options.cockpit_mask) {
                return S_OK;
            }
            const D3D12_SHADER_BYTECODE plain = graphics_description.PS;
            const auto make_motion = [&](D3D12_SHADER_BYTECODE shader, ComPtr<ID3D12PipelineState>* motion) {
                if (!dcs_motion_enabled() || motion == nullptr || shader.pShaderBytecode == nullptr) {
                    return;
                }
                graphics_description.PS = shader;
                if (FAILED(create_composition_pipeline(
                        &graphics_description, IID_PPV_ARGS(motion->ReleaseAndGetAddressOf())))) {
                    motion->Reset();
                }
            };
            graphics_description.PS = masked_shader;
            const HRESULT made = create_composition_pipeline(
                &graphics_description, IID_PPV_ARGS(masked.ReleaseAndGetAddressOf()));
            if (SUCCEEDED(made)) {
                make_motion(masked_motion_shader, masked_motion); // DCS Control (0036)
                if (nvidia_options.cockpit_depth) { // DCS Control (0035)
                    graphics_description.PS = depth_shader;
                    if (SUCCEEDED(create_composition_pipeline(
                            &graphics_description, IID_PPV_ARGS(depth.ReleaseAndGetAddressOf())))) {
                        make_motion(depth_motion_shader, depth_motion); // DCS Control (0036)
                    } else {
                        depth.Reset();
                    }
                }
            }
            graphics_description.PS = plain;
            return made;
        };
        result = make_masked({g_xrfg_synthesize_midpoint_pixel_shader_masked,
                                 sizeof(g_xrfg_synthesize_midpoint_pixel_shader_masked)},
            graphics_pipeline_masked,
            {g_xrfg_synthesize_midpoint_pixel_shader_masked_depth,
                sizeof(g_xrfg_synthesize_midpoint_pixel_shader_masked_depth)},
            graphics_pipeline_depth);
        if (FAILED(result)) {
            return result;
        }
        // DCS Control (0282): the head-mesh pass (where it cannot be made, the
        // compositions stay as they are).
        head_mesh_pipeline.Reset();
        if (nvidia_options.cockpit_mask && nvidia_options.cockpit_depth) {
            const D3D12_SHADER_BYTECODE plain = graphics_description.PS;
            graphics_description.PS = {g_xrfg_head_mesh_pixel_shader, sizeof(g_xrfg_head_mesh_pixel_shader)};
            if (FAILED(device->CreateGraphicsPipelineState(
                    &graphics_description, IID_PPV_ARGS(head_mesh_pipeline.GetAddressOf())))) {
                head_mesh_pipeline.Reset();
            }
            graphics_description.PS = plain;
        }

        graphics_description.PS = {
            g_xrfg_game_motion_synthesize_midpoint_pixel_shader,
            sizeof(g_xrfg_game_motion_synthesize_midpoint_pixel_shader),
        };
        result = create_composition_pipeline(
            &graphics_description,
            IID_PPV_ARGS(game_motion_graphics_pipeline.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }

        graphics_description.PS = {
            g_xrfg_nvidia_synthesize_midpoint_pixel_shader,
            sizeof(g_xrfg_nvidia_synthesize_midpoint_pixel_shader),
        };
        if (nvidia_options.preset == D3D12NvidiaPerformancePreset::fast) {
            graphics_description.PS = {
                g_xrfg_nvidia_fast_synthesize_midpoint_pixel_shader,
                sizeof(g_xrfg_nvidia_fast_synthesize_midpoint_pixel_shader),
            };
        }
        result = create_composition_pipeline(
            &graphics_description,
            IID_PPV_ARGS(nvidia_graphics_pipeline.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }
        const bool fast_preset = nvidia_options.preset == D3D12NvidiaPerformancePreset::fast;
        result = make_masked(fast_preset
                ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_fast_synthesize_midpoint_pixel_shader_masked,
                      sizeof(g_xrfg_nvidia_fast_synthesize_midpoint_pixel_shader_masked)}
                : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_synthesize_midpoint_pixel_shader_masked,
                      sizeof(g_xrfg_nvidia_synthesize_midpoint_pixel_shader_masked)},
            nvidia_graphics_pipeline_masked,
            fast_preset
                ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_fast_synthesize_midpoint_pixel_shader_masked_depth,
                      sizeof(g_xrfg_nvidia_fast_synthesize_midpoint_pixel_shader_masked_depth)}
                : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_synthesize_midpoint_pixel_shader_masked_depth,
                      sizeof(g_xrfg_nvidia_synthesize_midpoint_pixel_shader_masked_depth)},
            nvidia_graphics_pipeline_depth,
            fast_preset ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_fast_synthesize_midpoint_pixel_shader_masked_motion, sizeof(g_xrfg_nvidia_fast_synthesize_midpoint_pixel_shader_masked_motion)} : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_synthesize_midpoint_pixel_shader_masked_motion, sizeof(g_xrfg_nvidia_synthesize_midpoint_pixel_shader_masked_motion)},
            &nvidia_graphics_pipeline_motion,
            fast_preset ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_fast_synthesize_midpoint_pixel_shader_masked_depth_motion, sizeof(g_xrfg_nvidia_fast_synthesize_midpoint_pixel_shader_masked_depth_motion)} : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_synthesize_midpoint_pixel_shader_masked_depth_motion, sizeof(g_xrfg_nvidia_synthesize_midpoint_pixel_shader_masked_depth_motion)},
            &nvidia_graphics_pipeline_depth_motion);
        if (FAILED(result)) {
            return result;
        }

        graphics_description.PS = {
            g_xrfg_nvidia_bidirectional_synthesize_midpoint_pixel_shader,
            sizeof(g_xrfg_nvidia_bidirectional_synthesize_midpoint_pixel_shader),
        };
        if (nvidia_options.preset == D3D12NvidiaPerformancePreset::fast) {
            graphics_description.PS = {
                g_xrfg_nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader,
                sizeof(g_xrfg_nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader),
            };
        }
        result = create_composition_pipeline(
            &graphics_description,
            IID_PPV_ARGS(
                nvidia_bidirectional_graphics_pipeline.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }
        result = make_masked(fast_preset
                ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked,
                      sizeof(g_xrfg_nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked)}
                : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked,
                      sizeof(g_xrfg_nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked)},
            nvidia_bidirectional_graphics_pipeline_masked,
            fast_preset
                ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth,
                      sizeof(g_xrfg_nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth)}
                : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_depth,
                      sizeof(g_xrfg_nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_depth)},
            nvidia_bidirectional_graphics_pipeline_depth,
            fast_preset ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_motion, sizeof(g_xrfg_nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_motion)} : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_motion, sizeof(g_xrfg_nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_motion)},
            &nvidia_bidirectional_graphics_pipeline_motion,
            fast_preset ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion, sizeof(g_xrfg_nvidia_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion)} : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion, sizeof(g_xrfg_nvidia_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion)},
            &nvidia_bidirectional_graphics_pipeline_depth_motion);
        if (FAILED(result)) {
            return result;
        }
        // DCS VR Control (0011): the 3X single-pass variants. Without them
        // 3X draws one pass per synthetic as before (also when the
        // environment sets XRFG_TRIPLE_TWO_PASSES, for comparison).
        if (GetEnvironmentVariableW(L"XRFG_TRIPLE_TWO_PASSES", nullptr, 0) != 0) {
            return S_OK;
        }
        const bool fast = nvidia_options.preset == D3D12NvidiaPerformancePreset::fast;
        graphics_description.NumRenderTargets = 2;
        graphics_description.RTVFormats[1] = view_format;
        graphics_description.BlendState.RenderTarget[1] = graphics_description.BlendState.RenderTarget[0];
        graphics_description.PS = fast
            ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_fast_synthesize_midpoint_pixel_shader,
                  sizeof(g_xrfg_nvidia_triple_fast_synthesize_midpoint_pixel_shader)}
            : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_synthesize_midpoint_pixel_shader,
                  sizeof(g_xrfg_nvidia_triple_synthesize_midpoint_pixel_shader)};
        if (FAILED(create_composition_pipeline(&graphics_description,
                IID_PPV_ARGS(nvidia_triple_graphics_pipeline.GetAddressOf())))) {
            nvidia_triple_graphics_pipeline.Reset();
        } else if (FAILED(make_masked(fast
                           ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked,
                                 sizeof(g_xrfg_nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked)}
                           : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_synthesize_midpoint_pixel_shader_masked,
                                 sizeof(g_xrfg_nvidia_triple_synthesize_midpoint_pixel_shader_masked)},
                       nvidia_triple_graphics_pipeline_masked,
                       fast
                           ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_depth,
                                 sizeof(g_xrfg_nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_depth)}
                           : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_synthesize_midpoint_pixel_shader_masked_depth,
                                 sizeof(g_xrfg_nvidia_triple_synthesize_midpoint_pixel_shader_masked_depth)},
                       nvidia_triple_graphics_pipeline_depth,
            fast ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_motion, sizeof(g_xrfg_nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_motion)} : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_synthesize_midpoint_pixel_shader_masked_motion, sizeof(g_xrfg_nvidia_triple_synthesize_midpoint_pixel_shader_masked_motion)},
            &nvidia_triple_graphics_pipeline_motion,
            fast ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_depth_motion, sizeof(g_xrfg_nvidia_triple_fast_synthesize_midpoint_pixel_shader_masked_depth_motion)} : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_synthesize_midpoint_pixel_shader_masked_depth_motion, sizeof(g_xrfg_nvidia_triple_synthesize_midpoint_pixel_shader_masked_depth_motion)},
            &nvidia_triple_graphics_pipeline_depth_motion))) {
            // DCS Control (0031): a masked pair then takes two passes.
            nvidia_triple_graphics_pipeline_masked.Reset();
            nvidia_triple_graphics_pipeline_depth.Reset(); // DCS Control (0035)
            nvidia_triple_graphics_pipeline_motion.Reset(); // DCS Control (0036)
            nvidia_triple_graphics_pipeline_depth_motion.Reset();
        }
        graphics_description.PS = fast
            ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader,
                  sizeof(g_xrfg_nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader)}
            : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader,
                  sizeof(g_xrfg_nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader)};
        if (FAILED(create_composition_pipeline(&graphics_description,
                IID_PPV_ARGS(nvidia_triple_bidirectional_graphics_pipeline.GetAddressOf())))) {
            nvidia_triple_bidirectional_graphics_pipeline.Reset();
        } else if (FAILED(make_masked(fast
                           ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked,
                                 sizeof(g_xrfg_nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked)}
                           : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked,
                                 sizeof(g_xrfg_nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked)},
                       nvidia_triple_bidirectional_graphics_pipeline_masked,
                       fast
                           ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth,
                                 sizeof(g_xrfg_nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth)}
                           : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_depth,
                                 sizeof(g_xrfg_nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_depth)},
                       nvidia_triple_bidirectional_graphics_pipeline_depth,
            fast ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_motion, sizeof(g_xrfg_nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_motion)} : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_motion, sizeof(g_xrfg_nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_motion)},
            &nvidia_triple_bidirectional_graphics_pipeline_motion,
            fast ? D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion, sizeof(g_xrfg_nvidia_triple_fast_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion)} : D3D12_SHADER_BYTECODE{g_xrfg_nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion, sizeof(g_xrfg_nvidia_triple_bidirectional_synthesize_midpoint_pixel_shader_masked_depth_motion)},
            &nvidia_triple_bidirectional_graphics_pipeline_depth_motion))) {
            nvidia_triple_bidirectional_graphics_pipeline_masked.Reset();
            nvidia_triple_bidirectional_graphics_pipeline_depth.Reset(); // DCS Control (0035)
            nvidia_triple_bidirectional_graphics_pipeline_motion.Reset(); // DCS Control (0036)
            nvidia_triple_bidirectional_graphics_pipeline_depth_motion.Reset();
        }
        return S_OK;
    }

    [[nodiscard]] HRESULT create_fidelityfx_resources(UINT node_mask) {
        const D3D12_HEAP_PROPERTIES heap_properties =
            default_heap_properties(node_mask);

        const D3D12_RESOURCE_DESC packed_description = texture2d_description(
            packed_width,
            packed_height,
            DXGI_FORMAT_R8G8B8A8_UNORM,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        HRESULT result = device->CreateCommittedResource(
            &heap_properties,
            D3D12_HEAP_FLAG_NONE,
            &packed_description,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            nullptr,
            IID_PPV_ARGS(packed_color.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }

        const size_t scratch_size =
            ffxGetScratchMemorySizeDX12(FFX_OPTICALFLOW_CONTEXT_COUNT);
        if (scratch_size == 0) {
            return E_FAIL;
        }
        ffx_scratch.resize(scratch_size);

        FfxOpticalflowContextDescription context_description{};
        result = ffx_result(ffxGetInterfaceDX12(
            &context_description.backendInterface,
            ffxGetDeviceDX12(device.Get()),
            ffx_scratch.data(),
            ffx_scratch.size(),
            FFX_OPTICALFLOW_CONTEXT_COUNT));
        if (FAILED(result)) {
            return result;
        }
        context_description.flags = 0;
        context_description.resolution = {packed_width, packed_height};
        result = ffx_result(ffxOpticalflowContextCreate(
            &ffx_context,
            &context_description));
        if (FAILED(result)) {
            return result;
        }
        ffx_context_created = true;

        FfxOpticalflowSharedResourceDescriptions shared{};
        result = ffx_result(ffxOpticalflowGetSharedResourceDescriptions(
            &ffx_context,
            &shared));
        if (FAILED(result)) {
            return result;
        }
        flow_width = shared.opticalFlowVector.resourceDescription.width;
        flow_height = shared.opticalFlowVector.resourceDescription.height;
        if (flow_width == 0 || flow_height == 0 ||
            shared.opticalFlowVector.resourceDescription.depth != 1 ||
            shared.opticalFlowVector.resourceDescription.mipCount != 1 ||
            shared.opticalFlowSCD.resourceDescription.width != 3 ||
            shared.opticalFlowSCD.resourceDescription.height != 1) {
            return E_FAIL;
        }

        const D3D12_RESOURCE_DESC flow_description = texture2d_description(
            flow_width,
            flow_height,
            ffxGetDX12FormatFromSurfaceFormat(
                shared.opticalFlowVector.resourceDescription.format),
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        result = device->CreateCommittedResource(
            &heap_properties,
            D3D12_HEAP_FLAG_NONE,
            &flow_description,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            nullptr,
            IID_PPV_ARGS(optical_flow_vector.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }
        const D3D12_RESOURCE_DESC scene_change_description =
            texture2d_description(
                shared.opticalFlowSCD.resourceDescription.width,
                shared.opticalFlowSCD.resourceDescription.height,
                ffxGetDX12FormatFromSurfaceFormat(
                    shared.opticalFlowSCD.resourceDescription.format),
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        return device->CreateCommittedResource(
            &heap_properties,
            D3D12_HEAP_FLAG_NONE,
            &scene_change_description,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            nullptr,
            IID_PPV_ARGS(optical_flow_scene_change.GetAddressOf()));
    }

    [[nodiscard]] bool nvidia_surface_format_supported(
        NvOFHandle context,
        NV_OF_BUFFER_USAGE usage,
        DXGI_FORMAT required_format) const noexcept {
        std::uint32_t count = 0;
        if (nvidia_api.nvOFGetSurfaceFormatCountD3D12(
                context,
                usage,
                NV_OF_MODE_OPTICALFLOW,
                &count) != NV_OF_SUCCESS ||
            count == 0) {
            return false;
        }
        try {
            std::vector<DXGI_FORMAT> formats(count);
            if (nvidia_api.nvOFGetSurfaceFormatD3D12(
                    context,
                    usage,
                    NV_OF_MODE_OPTICALFLOW,
                    formats.data()) != NV_OF_SUCCESS) {
                return false;
            }
            return std::find(formats.begin(), formats.end(), required_format) !=
                   formats.end();
        } catch (...) {
            return false;
        }
    }

    [[nodiscard]] bool nvidia_capability_contains(
        NvOFHandle context,
        NV_OF_CAPS capability,
        std::uint32_t required_value) const noexcept {
        std::uint32_t count = 0;
        if (nvidia_api.nvOFGetCaps(
                context,
                capability,
                nullptr,
                &count) != NV_OF_SUCCESS ||
            count == 0) {
            return false;
        }
        try {
            std::vector<std::uint32_t> values(count);
            if (nvidia_api.nvOFGetCaps(
                    context,
                    capability,
                    values.data(),
                    &count) != NV_OF_SUCCESS) {
                return false;
            }
            return std::find(values.begin(), values.begin() + count, required_value) !=
                   values.begin() + count;
        } catch (...) {
            return false;
        }
    }

    // The smallest and the largest input the card's optical flow takes on one
    // axis; false when the driver does not say.
    [[nodiscard]] bool nvidia_dimension_limits(
        NvOFHandle context,
        NV_OF_CAPS minimum_capability,
        NV_OF_CAPS maximum_capability,
        std::uint32_t& minimum,
        std::uint32_t& maximum) const noexcept {
        std::uint32_t minimum_count = 0;
        std::uint32_t maximum_count = 0;
        if (nvidia_api.nvOFGetCaps(
                context,
                minimum_capability,
                nullptr,
                &minimum_count) != NV_OF_SUCCESS ||
            nvidia_api.nvOFGetCaps(
                context,
                maximum_capability,
                nullptr,
                &maximum_count) != NV_OF_SUCCESS ||
            minimum_count != 1 || maximum_count != 1) {
            return false;
        }
        return nvidia_api.nvOFGetCaps(
                   context,
                   minimum_capability,
                   &minimum,
                   &minimum_count) == NV_OF_SUCCESS &&
               nvidia_api.nvOFGetCaps(
                   context,
                   maximum_capability,
                   &maximum,
                   &maximum_count) == NV_OF_SUCCESS;
    }

    // An RTX 20 card's optical flow takes smaller pictures than later cards.
    // An input over the card's limit is packed at the next smaller scale (100,
    // 75, 50 %) that fits, and NVIDIA goes on; refusing it here would hand the
    // whole session to FidelityFX. An input that fits is left as it is.
    // kFlowInputTooLarge: not even 50 % fits.
    [[nodiscard]] HRESULT fit_nvidia_input(NvOFHandle context) noexcept {
        std::uint32_t minimum_width = 0;
        std::uint32_t maximum_width = 0;
        std::uint32_t minimum_height = 0;
        std::uint32_t maximum_height = 0;
        if (!nvidia_dimension_limits(context, NV_OF_CAPS_WIDTH_MIN, NV_OF_CAPS_WIDTH_MAX,
                minimum_width, maximum_width) ||
            !nvidia_dimension_limits(context, NV_OF_CAPS_HEIGHT_MIN, NV_OF_CAPS_HEIGHT_MAX,
                minimum_height, maximum_height)) {
            return E_NOTIMPL;
        }
        const std::uint64_t wanted_size = (static_cast<std::uint64_t>(packed_width) << 32) | packed_height;
        HRESULT result = S_OK;
        while (packed_width > maximum_width || packed_height > maximum_height) {
            if (flow_input_scale == D3D12OpticalFlowInputScale::half) {
                result = kFlowInputTooLarge;
                break;
            }
            result = set_flow_input_size(flow_input_scale == D3D12OpticalFlowInputScale::full
                ? D3D12OpticalFlowInputScale::three_quarter
                : D3D12OpticalFlowInputScale::half);
            if (FAILED(result)) {
                return result;
            }
        }
        if (FAILED(result) || flow_input_scale != nvidia_options.input_scale) {
            log_smaller_flow_input(SUCCEEDED(result), wanted_size,
                (static_cast<std::uint64_t>(maximum_width) << 32) | maximum_height);
        }
        if (FAILED(result)) {
            return result;
        }
        return packed_width >= minimum_width && packed_height >= minimum_height ? S_OK : E_NOTIMPL;
    }

    // live_settings result=6 (bridge_flight_logger.hpp), once per process for
    // each pair of scales asked for and used: every eye, layer and rebuild
    // comes to the same answer.
    void log_smaller_flow_input(bool fits, std::uint64_t wanted_size, std::uint64_t largest_size) const noexcept {
        static std::atomic<std::uint32_t> logged{0};
        if (!bridge_flight_logger().enabled()) {
            return;
        }
        const std::uint32_t used = fits ? static_cast<std::uint32_t>(flow_input_scale) : 3U;
        const std::uint32_t bit = 1U << (static_cast<std::uint32_t>(nvidia_options.input_scale) * 4U + used);
        if ((logged.fetch_or(bit) & bit) != 0U) {
            return;
        }
        bridge_flight_logger().event(
            BridgeFlightOperation::live_settings,
            6,
            input_scale_percent(nvidia_options.input_scale) |
                ((fits ? input_scale_percent(flow_input_scale) : 0U) << 8U),
            wanted_size,
            largest_size);
    }

    [[nodiscard]] HRESULT register_nvidia_resource(
        NvOFHandle context,
        ID3D12Resource* resource,
        NvOFGPUBufferHandle* output_handle) noexcept {
        if (resource == nullptr || output_handle == nullptr ||
            *output_handle != nullptr || fence == nullptr ||
            nvidia_fence == nullptr || next_nvidia_fence_value == 0 ||
            next_nvidia_fence_value ==
                std::numeric_limits<std::uint64_t>::max()) {
            return E_INVALIDARG;
        }
        NV_OF_REGISTER_RESOURCE_PARAMS_D3D12 parameters{};
        parameters.resource = resource;
        parameters.inputFencePoint.fence = fence.Get();
        parameters.inputFencePoint.value = 0;
        parameters.hOFGpuBuffer = output_handle;
        parameters.outputFencePoint.fence = nvidia_fence.Get();
        parameters.outputFencePoint.value = next_nvidia_fence_value;
        HRESULT result = nvidia_result(
            nvidia_api.nvOFRegisterResourceD3D12(
                context,
                &parameters));
        if (FAILED(result)) {
            return result;
        }
        last_nvidia_fence_value = next_nvidia_fence_value;
        ++next_nvidia_fence_value;
        // Resource registration is asynchronous in D3D12. V080 uses one OFA
        // context per independent eye stream, so do not let registration
        // signals from different contexts race on the shared ordered fence.
        // This is initialization-only and cannot affect steady-state pacing.
        result = wait_for_fence(
            nvidia_fence.Get(),
            last_nvidia_fence_value);
        return result;
    }

    [[nodiscard]] HRESULT create_nvidia_resources(UINT node_mask) noexcept {
        nvidia_module = LoadLibraryExW(
            L"nvofapi64.dll",
            nullptr,
            LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (nvidia_module == nullptr) {
            return HRESULT_FROM_WIN32(GetLastError());
        }

        using CreateInstanceFunction = NV_OF_STATUS(NVOFAPI*)(
            std::uint32_t,
            NV_OF_D3D12_API_FUNCTION_LIST*);
        const auto create_instance = reinterpret_cast<CreateInstanceFunction>(
            GetProcAddress(nvidia_module, "NvOFAPICreateInstanceD3D12"));
        if (create_instance == nullptr) {
            return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        }
        HRESULT result = nvidia_result(
            create_instance(NV_OF_API_VERSION, &nvidia_api));
        if (FAILED(result)) {
            return result;
        }
        result = device->CreateFence(
            0,
            D3D12_FENCE_FLAG_NONE,
            IID_PPV_ARGS(nvidia_fence.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }
        if (nvidia_options.flow_fence_per_eye && image_description.DepthOrArraySize == 2U) { // 0276
            result = device->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                IID_PPV_ARGS(nvidia_first_eye_fence.GetAddressOf()));
            if (FAILED(result)) {
                return result;
            }
        }

        // The first context, before any texture: the first point the driver
        // can be asked what it accepts.
        result = nvidia_result(nvidia_api.nvCreateOpticalFlowD3D12(
            device.Get(),
            &nvidia_contexts[0]));
        if (FAILED(result) || nvidia_contexts[0] == nullptr) {
            return FAILED(result) ? result : E_FAIL;
        }
        result = fit_nvidia_input(nvidia_contexts[0]);
        if (FAILED(result)) {
            return result;
        }

        flow_width =
            (packed_width + kNvidiaFlowBlockSize - 1U) /
            kNvidiaFlowBlockSize;
        flow_height =
            (packed_height + kNvidiaFlowBlockSize - 1U) /
            kNvidiaFlowBlockSize;
        const D3D12_HEAP_PROPERTIES heap_properties =
            default_heap_properties(node_mask);
        // The format is settled below against the first context.
        D3D12_RESOURCE_DESC input_description = texture2d_description(
            packed_width,
            packed_height,
            nvidia_input_format,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        const D3D12_RESOURCE_DESC flow_description = texture2d_description(
            flow_width,
            flow_height,
            DXGI_FORMAT_R16G16_SINT,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        const D3D12_RESOURCE_DESC cost_description = texture2d_description(
            flow_width,
            flow_height,
            DXGI_FORMAT_R8_UINT,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);

        NV_OF_INIT_PARAMS initialization{};
        initialization.width = packed_width;
        initialization.height = packed_height;
        initialization.outGridSize = NV_OF_OUTPUT_VECTOR_GRID_SIZE_4;
        initialization.hintGridSize = NV_OF_HINT_VECTOR_GRID_SIZE_UNDEFINED;
        initialization.mode = NV_OF_MODE_OPTICALFLOW;
        switch (nvidia_options.preset) {
        case D3D12NvidiaPerformancePreset::fast:
            initialization.perfLevel = NV_OF_PERF_LEVEL_FAST;
            break;
        case D3D12NvidiaPerformancePreset::slow:
            initialization.perfLevel = NV_OF_PERF_LEVEL_SLOW;
            break;
        case D3D12NvidiaPerformancePreset::medium:
        default:
            initialization.perfLevel = NV_OF_PERF_LEVEL_MEDIUM;
            break;
        }
        initialization.enableExternalHints = NV_OF_FALSE;
        initialization.enableOutputCost = NV_OF_TRUE;
        initialization.disparityRange = NV_OF_STEREO_DISPARITY_RANGE_UNDEFINED;
        initialization.enableRoi = NV_OF_FALSE;
        initialization.predDirection = nvidia_options.bidirectional
            ? NV_OF_PRED_DIRECTION_BOTH
            : NV_OF_PRED_DIRECTION_FORWARD;
        initialization.enableGlobalFlow = NV_OF_FALSE;
        initialization.inputBufferFormat = NV_OF_BUFFER_FORMAT_ABGR8;
        for (UINT eye_index = 0;
             eye_index < image_description.DepthOrArraySize;
             ++eye_index) {
            NvOFHandle& context = nvidia_contexts[eye_index];
            if (eye_index != 0) {
                result = nvidia_result(nvidia_api.nvCreateOpticalFlowD3D12(
                    device.Get(),
                    &context));
                if (FAILED(result) || context == nullptr) {
                    return FAILED(result) ? result : E_FAIL;
                }
            } else {
                nvidia_input_format = nvidia_surface_format_supported(
                        context,
                        NV_OF_BUFFER_USAGE_INPUT,
                        DXGI_FORMAT_R8_UNORM)
                    ? DXGI_FORMAT_R8_UNORM
                    : DXGI_FORMAT_B8G8R8A8_UNORM;
                initialization.inputBufferFormat =
                    nvidia_input_format == DXGI_FORMAT_R8_UNORM
                        ? NV_OF_BUFFER_FORMAT_GRAYSCALE8
                        : NV_OF_BUFFER_FORMAT_ABGR8;
                input_description.Format = nvidia_input_format;
            }
            if (!nvidia_surface_format_supported(
                    context,
                    NV_OF_BUFFER_USAGE_INPUT,
                    nvidia_input_format) ||
                !nvidia_surface_format_supported(
                    context,
                    NV_OF_BUFFER_USAGE_OUTPUT,
                    DXGI_FORMAT_R16G16_SINT) ||
                !nvidia_surface_format_supported(
                    context,
                    NV_OF_BUFFER_USAGE_COST,
                    DXGI_FORMAT_R8_UINT) ||
                !nvidia_capability_contains(
                    context,
                    NV_OF_CAPS_SUPPORTED_OUTPUT_GRID_SIZES,
                    kNvidiaFlowBlockSize)) {
                return E_NOTIMPL;
            }
            result = nvidia_result(
                nvidia_api.nvOFInit(context, &initialization));
            if (FAILED(result)) {
                return result;
            }

            // Each command-list work slot owns a complete OFA surface set.
            // A later application frame can therefore be queued while the
            // previous slot is still executing without overwriting registered
            // input, flow or cost resources.  The per-eye contexts remain
            // independent and fence points preserve submission order.
            for (WorkSlot& slot : work_slots) {
                NvidiaEyeResources& eye = slot.nvidia_eyes[eye_index];
                const std::array<std::pair<const D3D12_RESOURCE_DESC*,
                                           ComPtr<ID3D12Resource>*>, 4>
                    resources{{
                        {&input_description, &eye.previous_input},
                        {&input_description, &eye.current_input},
                        {&flow_description, &eye.flow},
                        {&cost_description, &eye.cost},
                    }};
                for (const auto& [description, resource] : resources) {
                    result = device->CreateCommittedResource(
                        &heap_properties,
                        D3D12_HEAP_FLAG_NONE,
                        description,
                        D3D12_RESOURCE_STATE_COMMON,
                        nullptr,
                        IID_PPV_ARGS(resource->GetAddressOf()));
                    if (FAILED(result)) {
                        return result;
                    }
                }

                if (nvidia_options.bidirectional) {
                    result = device->CreateCommittedResource(
                        &heap_properties,
                        D3D12_HEAP_FLAG_NONE,
                        &flow_description,
                        D3D12_RESOURCE_STATE_COMMON,
                        nullptr,
                        IID_PPV_ARGS(eye.backward_flow.GetAddressOf()));
                    if (FAILED(result)) {
                        return result;
                    }
                    result = device->CreateCommittedResource(
                        &heap_properties,
                        D3D12_HEAP_FLAG_NONE,
                        &cost_description,
                        D3D12_RESOURCE_STATE_COMMON,
                        nullptr,
                        IID_PPV_ARGS(eye.backward_cost.GetAddressOf()));
                    if (FAILED(result)) {
                        return result;
                    }
                }

                const std::array<
                    std::pair<ID3D12Resource*, NvOFGPUBufferHandle*>, 4>
                    registrations{{
                        {eye.previous_input.Get(), &eye.previous_input_handle},
                        {eye.current_input.Get(), &eye.current_input_handle},
                        {eye.flow.Get(), &eye.flow_handle},
                        {eye.cost.Get(), &eye.cost_handle},
                    }};
                for (const auto& [resource, handle] : registrations) {
                    result = register_nvidia_resource(context, resource, handle);
                    if (FAILED(result)) {
                        return result;
                    }
                }
                if (nvidia_options.bidirectional) {
                    result = register_nvidia_resource(
                        context,
                        eye.backward_flow.Get(),
                        &eye.backward_flow_handle);
                    if (FAILED(result)) {
                        return result;
                    }
                    result = register_nvidia_resource(
                        context,
                        eye.backward_cost.Get(),
                        &eye.backward_cost_handle);
                    if (FAILED(result)) {
                        return result;
                    }
                }
            }
        }
        return S_OK;
    }

    // A GPU timestamp as a QueryPerformanceCounter value, using the
    // calibration sampled at creation. Both clocks run at a fixed rate, so
    // one simultaneous sample plus the two frequencies is enough.
    [[nodiscard]] std::uint64_t timestamp_qpc(
        std::uint64_t gpu_ticks) const noexcept {
        if (calibration_gpu_ticks == 0 || qpc_frequency == 0 ||
            nvidia_timestamp_frequency == 0) {
            return 0;
        }
        const double gpu_delta =
            static_cast<double>(gpu_ticks) -
            static_cast<double>(calibration_gpu_ticks);
        const double qpc_delta = gpu_delta *
            static_cast<double>(qpc_frequency) /
            static_cast<double>(nvidia_timestamp_frequency);
        return static_cast<std::uint64_t>(
            static_cast<double>(calibration_qpc_ticks) + qpc_delta);
    }

    [[nodiscard]] HRESULT create_nvidia_timing_resources(
        UINT node_mask) noexcept {
        if (!nvidia_gpu_timing_enabled) {
            return S_OK;
        }
        HRESULT result = queue->GetTimestampFrequency(
            &nvidia_timestamp_frequency);
        if (FAILED(result) || nvidia_timestamp_frequency == 0) {
            return FAILED(result) ? result : E_FAIL;
        }

        D3D12_QUERY_HEAP_DESC query_description{};
        query_description.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        query_description.Count =
            kTimestampCount * static_cast<UINT>(work_slots.size());
        query_description.NodeMask = node_mask;
        LARGE_INTEGER qpc_hz{};
        if (QueryPerformanceFrequency(&qpc_hz) && qpc_hz.QuadPart > 0) {
            qpc_frequency = static_cast<std::uint64_t>(qpc_hz.QuadPart);
        }
        if (FAILED(queue->GetClockCalibration(
                &calibration_gpu_ticks, &calibration_qpc_ticks))) {
            calibration_gpu_ticks = 0;
            calibration_qpc_ticks = 0;
        }
        calibration_refreshed_qpc = calibration_qpc_ticks;
        result = device->CreateQueryHeap(
            &query_description,
            IID_PPV_ARGS(nvidia_timestamp_heap.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }

        D3D12_HEAP_PROPERTIES readback_heap{};
        readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
        readback_heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
        readback_heap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
        readback_heap.CreationNodeMask = node_mask;
        readback_heap.VisibleNodeMask = node_mask;
        D3D12_RESOURCE_DESC readback_description{};
        readback_description.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        readback_description.Alignment = 0;
        readback_description.Width =
            static_cast<UINT64>(query_description.Count) * sizeof(std::uint64_t);
        readback_description.Height = 1;
        readback_description.DepthOrArraySize = 1;
        readback_description.MipLevels = 1;
        readback_description.Format = DXGI_FORMAT_UNKNOWN;
        readback_description.SampleDesc.Count = 1;
        readback_description.SampleDesc.Quality = 0;
        readback_description.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        readback_description.Flags = D3D12_RESOURCE_FLAG_NONE;
        return device->CreateCommittedResource(
            &readback_heap,
            D3D12_HEAP_FLAG_NONE,
            &readback_description,
            D3D12_RESOURCE_STATE_COPY_DEST,
            nullptr,
            IID_PPV_ARGS(nvidia_timestamp_readback.GetAddressOf()));
    }

    // DCS VR Control (0008): see set_visibility_mask. Per view: tangent
    // x, y pairs of a triangle list, empty for none.
    std::array<std::vector<float>, kMaxReprojectionViews> visibility_masks;

    // Writes each target view's mask into the slot's vertex buffer, mapped
    // into the view's field of view (clip space of its image rectangle).
    // Returns per view the first vertex and the count, 0 for the whole
    // rectangle.
    [[nodiscard]] std::array<std::pair<UINT, UINT>, kMaxReprojectionViews> write_view_masks(
        WorkSlot& slot,
        std::span<const D3D12ReprojectionView> views) noexcept {
        std::array<std::pair<UINT, UINT>, kMaxReprojectionViews> result{};
        if (slot.mask_mapped == nullptr) {
            return result;
        }
        for (UINT index = 0; index < views.size() && index < kMaxReprojectionViews; ++index) {
            const D3D12ReprojectionView& view = views[index];
            if (view.mask_view >= kMaxReprojectionViews) {
                continue;
            }
            const std::vector<float>& mask = visibility_masks[view.mask_view];
            const std::size_t vertices = mask.size() / 2U;
            if (vertices < 3 || vertices > kMaskVerticesPerView) {
                continue;
            }
            const float left = std::tan(view.fov.angle_left);
            const float right = std::tan(view.fov.angle_right);
            const float up = std::tan(view.fov.angle_up);
            const float down = std::tan(view.fov.angle_down);
            if (!(right - left > 1.0e-6F) || !(up - down > 1.0e-6F)) {
                continue;
            }
            float* const output = slot.mask_mapped +
                static_cast<std::size_t>(index) * kMaskVerticesPerView * 2U;
            for (std::size_t vertex = 0; vertex < vertices; ++vertex) {
                output[vertex * 2U] =
                    2.0F * (mask[vertex * 2U] - left) / (right - left) - 1.0F;
                output[vertex * 2U + 1U] =
                    2.0F * (mask[vertex * 2U + 1U] - down) / (up - down) - 1.0F;
            }
            result[index] = {index * kMaskVerticesPerView, static_cast<UINT>(vertices)};
        }
        return result;
    }

    static void draw_view(
        ID3D12GraphicsCommandList* command_list,
        const std::pair<UINT, UINT>& mask) noexcept {
        if (mask.second != 0) {
            // DCS Control (0016): the shader finds the view's region from
            // ViewIndex (mask.first), so the draw starts at vertex 0.
            command_list->DrawInstanced(mask.second, 1, 0, 0);
        } else {
            command_list->DrawInstanced(3, 1, 0, 0);
        }
    }

    [[nodiscard]] HRESULT set_visibility_mask(
        std::uint32_t view, std::span<const float> tangent_xy) {
        if (view >= kMaxReprojectionViews || tangent_xy.size() % 6U != 0) {
            return E_INVALIDARG;
        }
        visibility_masks[view].assign(tangent_xy.begin(), tangent_xy.end());
        return S_OK;
    }

    // DCS VR Control (0010) ------------------------------------------------
    [[nodiscard]] static D3D12_RESOURCE_DESC buffer_description(
        UINT64 bytes,
        D3D12_RESOURCE_FLAGS flags) noexcept {
        D3D12_RESOURCE_DESC description{};
        description.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        description.Width = bytes;
        description.Height = 1;
        description.DepthOrArraySize = 1;
        description.MipLevels = 1;
        description.Format = DXGI_FORMAT_UNKNOWN;
        description.SampleDesc.Count = 1;
        description.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        description.Flags = flags;
        return description;
    }

    // The two buffers every descriptor block names. Committed resources start
    // zeroed: no detection, no record.
    [[nodiscard]] HRESULT create_cursor_buffers(UINT node_mask) noexcept {
        const D3D12_HEAP_PROPERTIES heap = default_heap_properties(node_mask);
        D3D12_RESOURCE_DESC description = buffer_description(
            static_cast<UINT64>(kCursorTemplateWords) * sizeof(std::uint32_t),
            D3D12_RESOURCE_FLAG_NONE);
        HRESULT result = device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &description,
            D3D12_RESOURCE_STATE_COMMON, nullptr,
            IID_PPV_ARGS(cursor_templates.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }
        description = buffer_description(
            static_cast<UINT64>(kCursorStateWords) * sizeof(std::uint32_t),
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        return device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &description,
            D3D12_RESOURCE_STATE_COMMON, nullptr,
            IID_PPV_ARGS(cursor_state.GetAddressOf()));
    }

    [[nodiscard]] HRESULT create_cursor_pipelines(UINT node_mask) noexcept {
        D3D12_DESCRIPTOR_RANGE frames{};
        frames.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        frames.NumDescriptors = 2;
        frames.BaseShaderRegister = 0;
        frames.OffsetInDescriptorsFromTableStart = 0;
        std::array<D3D12_ROOT_PARAMETER, 6> parameters{};
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[0].DescriptorTable.NumDescriptorRanges = 1;
        parameters[0].DescriptorTable.pDescriptorRanges = &frames;
        parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        parameters[1].Descriptor.ShaderRegister = 2;
        parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        parameters[2].Descriptor.ShaderRegister = 0;
        parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        parameters[3].Descriptor.ShaderRegister = 1;
        parameters[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        parameters[4].Descriptor.ShaderRegister = 2;
        parameters[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[5].Constants.ShaderRegister = 0;
        parameters[5].Constants.Num32BitValues = kCursorConstantCount;
        for (D3D12_ROOT_PARAMETER& parameter : parameters) {
            parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        }
        D3D12_ROOT_SIGNATURE_DESC description{};
        description.NumParameters = static_cast<UINT>(parameters.size());
        description.pParameters = parameters.data();
        ComPtr<ID3DBlob> serialized;
        ComPtr<ID3DBlob> error;
        HRESULT result = D3D12SerializeRootSignature(
            &description, D3D_ROOT_SIGNATURE_VERSION_1,
            serialized.GetAddressOf(), error.GetAddressOf());
        if (FAILED(result)) {
            return result;
        }
        result = device->CreateRootSignature(
            node_mask, serialized->GetBufferPointer(), serialized->GetBufferSize(),
            IID_PPV_ARGS(cursor_root_signature.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }
        const auto pipeline = [&](const BYTE* code, std::size_t size,
                                  ComPtr<ID3D12PipelineState>* output) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
            compute.pRootSignature = cursor_root_signature.Get();
            compute.CS = {code, size};
            compute.NodeMask = node_mask;
            return device->CreateComputePipelineState(
                &compute, IID_PPV_ARGS(output->GetAddressOf()));
        };
        result = pipeline(g_xrfg_cursor_begin_shader,
            sizeof(g_xrfg_cursor_begin_shader), &cursor_begin_pipeline);
        if (SUCCEEDED(result)) {
            result = pipeline(g_xrfg_cursor_motion_shader,
                sizeof(g_xrfg_cursor_motion_shader), &cursor_motion_pipeline);
        }
        if (SUCCEEDED(result)) {
            result = pipeline(g_xrfg_cursor_arguments_shader,
                sizeof(g_xrfg_cursor_arguments_shader), &cursor_arguments_pipeline);
        }
        if (SUCCEEDED(result)) {
            result = pipeline(g_xrfg_cursor_search_shader,
                sizeof(g_xrfg_cursor_search_shader), &cursor_search_pipeline);
        }
        if (SUCCEEDED(result)) {
            result = pipeline(g_xrfg_cursor_verify_shader,
                sizeof(g_xrfg_cursor_verify_shader), &cursor_verify_pipeline);
        }
        if (SUCCEEDED(result)) { // DCS Control (0082)
            result = pipeline(g_xrfg_cursor_pick_shader,
                sizeof(g_xrfg_cursor_pick_shader), &cursor_pick_pipeline);
        }
        if (SUCCEEDED(result)) {
            result = pipeline(g_xrfg_cursor_gate_shader,
                sizeof(g_xrfg_cursor_gate_shader), &cursor_gate_pipeline);
        }
        if (SUCCEEDED(result)) {
            result = pipeline(g_xrfg_cursor_capture_shader,
                sizeof(g_xrfg_cursor_capture_shader), &cursor_capture_pipeline);
        }
        if (SUCCEEDED(result)) {
            D3D12_INDIRECT_ARGUMENT_DESC dispatch{};
            dispatch.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
            D3D12_COMMAND_SIGNATURE_DESC signature{};
            signature.ByteStride = sizeof(D3D12_DISPATCH_ARGUMENTS);
            signature.NumArgumentDescs = 1;
            signature.pArgumentDescs = &dispatch;
            signature.NodeMask = node_mask;
            result = device->CreateCommandSignature(
                &signature, nullptr,
                IID_PPV_ARGS(cursor_dispatch_signature.GetAddressOf()));
        }
        return result;
    }

    // The composition's own root signature and output, no blending: it
    // overwrites what the composition wrote under it.
    [[nodiscard]] HRESULT create_cursor_composite_pipeline(UINT node_mask) noexcept {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC description{};
        description.pRootSignature = root_signature.Get();
        description.VS = {g_xrfg_cursor_region_vertex_shader,
            sizeof(g_xrfg_cursor_region_vertex_shader)};
        description.PS = {g_xrfg_cursor_composite_pixel_shader,
            sizeof(g_xrfg_cursor_composite_pixel_shader)};
        D3D12_RENDER_TARGET_BLEND_DESC& blend = description.BlendState.RenderTarget[0];
        blend.SrcBlend = D3D12_BLEND_ONE;
        blend.DestBlend = D3D12_BLEND_ZERO;
        blend.BlendOp = D3D12_BLEND_OP_ADD;
        blend.SrcBlendAlpha = D3D12_BLEND_ONE;
        blend.DestBlendAlpha = D3D12_BLEND_ZERO;
        blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        blend.LogicOp = D3D12_LOGIC_OP_NOOP;
        blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        description.SampleMask = std::numeric_limits<UINT>::max();
        description.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        description.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        description.RasterizerState.DepthClipEnable = TRUE;
        description.DepthStencilState.DepthEnable = FALSE;
        description.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        description.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        description.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        description.NumRenderTargets = 1;
        description.RTVFormats[0] = view_format;
        description.DSVFormat = DXGI_FORMAT_UNKNOWN;
        description.SampleDesc.Count = 1;
        description.NodeMask = node_mask;
        return device->CreateGraphicsPipelineState(
            &description, IID_PPV_ARGS(cursor_composite_pipeline.GetAddressOf()));
    }

    // After a view's composition draw, with its root constants still bound:
    // the cursor pass, when this pair ran the detection. `restore` is the
    // composition's pipeline, set back for the next view.
    void draw_cursor_region(
        ID3D12GraphicsCommandList* list,
        const WorkSlot& slot,
        ID3D12PipelineState* restore) noexcept {
        if (!slot.cursor_recorded || cursor_composite_pipeline == nullptr) {
            return;
        }
        list->SetPipelineState(cursor_composite_pipeline.Get());
        list->DrawInstanced(6, 1, 0, 0);
        list->SetPipelineState(restore);
    }

    [[nodiscard]] HRESULT set_smooth_cursor(
        const D3D12SmoothCursorOptions& options) noexcept {
        if (device == nullptr || queue == nullptr || cursor_templates == nullptr) {
            return E_UNEXPECTED;
        }
        // Before any submission: the templates are uploaded on the queue
        // ahead of everything that reads them. DCS Control (0288): this
        // Impl's own submissions; a rebuilt one starts past the old values.
        if (cursor_enabled || next_fence_value != first_fence_value) {
            return E_ILLEGAL_METHOD_CALL;
        }
        if (!options.enabled) {
            return S_OK;
        }
        if (options.templates.empty() ||
            options.templates.size() > kD3D12MaxCursorTemplates) {
            return E_INVALIDARG;
        }
        const UINT tiles_x = static_cast<UINT>(
            (image_description.Width + kCursorTileSize - 1U) / kCursorTileSize);
        const UINT tiles_y = (image_description.Height + kCursorTileSize - 1U) / kCursorTileSize;
        // The best candidate's tile travels in 16 bits.
        if (static_cast<UINT64>(tiles_x) * tiles_y > 0x10000U) {
            return E_INVALIDARG;
        }
        try {
            std::uint32_t matchable = 0;
            const std::vector<std::uint32_t> words =
                cursor_template_words(options.templates, &matchable, options.follow_mouse);
            const UINT node_mask = queue->GetDesc().NodeMask;
            HRESULT result = create_cursor_pipelines(node_mask);
            if (FAILED(result)) {
                return result;
            }
            result = create_cursor_composite_pipeline(node_mask);
            if (FAILED(result)) {
                return result;
            }
            if (options.small_sprite) { // foveated layers, round 8
                result = create_cursor_enlarged_pipelines(node_mask);
                if (FAILED(result)) {
                    return result;
                }
            }
            const D3D12_HEAP_PROPERTIES heap = default_heap_properties(node_mask);
            D3D12_RESOURCE_DESC description = buffer_description(
                static_cast<UINT64>(kCursorListEntries) * kD3D12MaxCursorTemplates * 2U *
                    sizeof(std::uint32_t),
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            result = device->CreateCommittedResource(
                &heap, D3D12_HEAP_FLAG_NONE, &description,
                D3D12_RESOURCE_STATE_COMMON, nullptr,
                IID_PPV_ARGS(cursor_candidates.GetAddressOf()));
            if (FAILED(result)) {
                return result;
            }
            description = buffer_description(
                2U * sizeof(D3D12_DISPATCH_ARGUMENTS),
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            result = device->CreateCommittedResource(
                &heap, D3D12_HEAP_FLAG_NONE, &description,
                D3D12_RESOURCE_STATE_COMMON, nullptr,
                IID_PPV_ARGS(cursor_arguments.GetAddressOf()));
            if (FAILED(result)) {
                return result;
            }
            D3D12_HEAP_PROPERTIES upload_heap{};
            upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
            upload_heap.CreationNodeMask = node_mask == 0 ? 1U : node_mask;
            upload_heap.VisibleNodeMask = upload_heap.CreationNodeMask;
            description = buffer_description(
                static_cast<UINT64>(words.size()) * sizeof(std::uint32_t),
                D3D12_RESOURCE_FLAG_NONE);
            result = device->CreateCommittedResource(
                &upload_heap, D3D12_HEAP_FLAG_NONE, &description,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                IID_PPV_ARGS(cursor_upload.GetAddressOf()));
            if (FAILED(result)) {
                return result;
            }
            void* mapped = nullptr;
            const D3D12_RANGE no_read{0, 0};
            result = cursor_upload->Map(0, &no_read, &mapped);
            if (FAILED(result)) {
                return result;
            }
            std::memcpy(mapped, words.data(), words.size() * sizeof(std::uint32_t));
            cursor_upload->Unmap(0, nullptr);
            D3D12_HEAP_PROPERTIES readback_heap{};
            readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
            readback_heap.CreationNodeMask = upload_heap.CreationNodeMask;
            readback_heap.VisibleNodeMask = upload_heap.CreationNodeMask;
            description = buffer_description(
                static_cast<UINT64>(work_slots.size()) * 64U, D3D12_RESOURCE_FLAG_NONE);
            result = device->CreateCommittedResource(
                &readback_heap, D3D12_HEAP_FLAG_NONE, &description,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(cursor_stats_readback.GetAddressOf()));
            if (FAILED(result)) {
                return result;
            }
            result = device->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(cursor_upload_allocator.GetAddressOf()));
            if (FAILED(result)) {
                return result;
            }
            result = device->CreateCommandList(
                node_mask, D3D12_COMMAND_LIST_TYPE_DIRECT,
                cursor_upload_allocator.Get(), nullptr,
                IID_PPV_ARGS(cursor_upload_list.GetAddressOf()));
            if (FAILED(result)) {
                return result;
            }
            // Promoted to COPY_DEST here and decayed back to COMMON once the
            // list has run; every later list on the queue reads it after.
            cursor_upload_list->CopyBufferRegion(
                cursor_templates.Get(), 0, cursor_upload.Get(), 0,
                static_cast<UINT64>(words.size()) * sizeof(std::uint32_t));
            result = cursor_upload_list->Close();
            if (FAILED(result)) {
                return result;
            }
            ID3D12CommandList* lists[] = {cursor_upload_list.Get()};
            queue->ExecuteCommandLists(1, lists);
            // (0011) The diagnostic capture, only when asked for.
            if (!options.capture_directory.empty() && options.capture_limit != 0U) {
                description = buffer_description(
                    static_cast<UINT64>(kCaptureWords) * sizeof(std::uint32_t),
                    D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
                if (SUCCEEDED(device->CreateCommittedResource(
                        &heap, D3D12_HEAP_FLAG_NONE, &description,
                        D3D12_RESOURCE_STATE_COMMON, nullptr,
                        IID_PPV_ARGS(cursor_capture.GetAddressOf())))) {
                    description = buffer_description(
                        static_cast<UINT64>(kCaptureWords) * sizeof(std::uint32_t),
                        D3D12_RESOURCE_FLAG_NONE);
                    if (SUCCEEDED(device->CreateCommittedResource(
                            &readback_heap, D3D12_HEAP_FLAG_NONE, &description,
                            D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                            IID_PPV_ARGS(cursor_capture_readback.GetAddressOf())))) {
                        cursor_capture_directory = options.capture_directory;
                        cursor_capture_limit = options.capture_limit;
                        cursor_capture_interval_ms = options.capture_interval_ms;
                    } else {
                        cursor_capture.Reset();
                    }
                }
            }
            cursor_tiles_x = tiles_x;
            cursor_tiles_y = tiles_y;
            cursor_template_count = static_cast<UINT>(options.templates.size());
            cursor_active_milliseconds = options.active_milliseconds;
            cursor_follow_mouse = options.follow_mouse; // DCS Control (0082)
            cursor_small = options.small_sprite; // round 8
            cursor_enlarge = 0.0F;
            if (options.small_sprite && options.small_sprite_enlarge > 1.0F) {
                static_cast<void>(fix_cursor_enlarge(options.small_sprite_enlarge));
            }
            cursor_stats = {};
            cursor_stats.templates = cursor_template_count;
            cursor_stats.matchable_templates = matchable;
            cursor_logged = cursor_stats;
            cursor_enabled = matchable != 0U;
            return cursor_enabled ? S_OK : S_FALSE;
        } catch (...) {
            return E_OUTOFMEMORY;
        }
    }

    void note_cursor_position(
        std::int32_t x, std::int32_t y, std::uint64_t milliseconds) noexcept {
        cursor_now_milliseconds = milliseconds;
        if (cursor_position_known && (x != cursor_x || y != cursor_y)) {
            cursor_moved_milliseconds = milliseconds;
        }
        cursor_x = x;
        cursor_y = y;
        cursor_position_known = true;
    }

    // What this pair does about the cursor: nothing unless the feature is on
    // and the mouse moved within the active window. A frame whose detection
    // the ring still holds (the previous pair's current frame) is not
    // searched again.
    void plan_cursor(std::uint64_t previous_serial, UINT view_count) noexcept {
        cursor_plan = {};
        if (!cursor_enabled || foveated_feature_bypass() || view_count == 0 || view_count > kMaxReprojectionViews) {
            return;
        }
        const bool active = cursor_position_known && cursor_moved_milliseconds != 0 &&
            cursor_now_milliseconds >= cursor_moved_milliseconds &&
            cursor_now_milliseconds - cursor_moved_milliseconds <= cursor_active_milliseconds;
        if (!active) {
            ++cursor_stats.idle_pairs;
            return;
        }
        cursor_plan.run = true;
        cursor_plan.detect_previous = true;
        cursor_plan.previous_entry = 0;
        for (UINT entry = 0; entry < 2U; ++entry) {
            if (previous_serial != 0 && cursor_entry_serial[entry] == previous_serial) {
                cursor_plan.previous_entry = entry;
                cursor_plan.detect_previous = false;
            }
        }
        cursor_plan.current_entry = 1U - cursor_plan.previous_entry;
        // (0011) A diagnostic capture with this pair, now and then.
        cursor_capture_now = cursor_capture != nullptr && !cursor_capture_pending &&
            cursor_captures < cursor_capture_limit &&
            (cursor_capture_last_ms == 0 ||
                cursor_now_milliseconds - cursor_capture_last_ms >= cursor_capture_interval_ms);
        cursor_plan.mouse_known =
            previous_serial != 0 && cursor_pointer_serial == previous_serial;
        if (cursor_plan.mouse_known) {
            cursor_plan.mouse_delta = {
                static_cast<float>(cursor_x - cursor_pointer_x),
                static_cast<float>(cursor_y - cursor_pointer_y)};
        }
        // Frames without a detection lie between the last judged pair and
        // this one, and the mouse moved in them (or, on a focus image, its
        // view may have): the previous frame, searched anew, says where the
        // cursor is, not the old place.
        cursor_plan.belief_stale = cursor_plan.detect_previous &&
            (!cursor_plan.mouse_known || foveated_focus_layer() ||
                cursor_pointer_x != cursor_judged_x || cursor_pointer_y != cursor_judged_y);
    }

    // After a submission: which frames the ring now holds, and the pointer
    // this frame was submitted with.
    void finish_cursor_pair(
        WorkSlot& slot,
        std::uint64_t previous_serial,
        std::uint64_t current_serial,
        bool submitted) noexcept {
        if (cursor_plan.run) {
            if (submitted && slot.cursor_recorded) {
                cursor_entry_serial[cursor_plan.previous_entry] = previous_serial;
                cursor_entry_serial[cursor_plan.current_entry] = current_serial;
                cursor_judged_x = cursor_x;
                cursor_judged_y = cursor_y;
                slot.cursor_order = cursor_next_order++;
                if (slot.cursor_capture) {
                    cursor_capture_pending = true;
                    cursor_capture_fence = slot.fence_value;
                    cursor_capture_last_ms = cursor_now_milliseconds;
                }
            } else {
                cursor_entry_serial = {};
            }
        }
        slot.cursor_capture = false;
        cursor_capture_now = false;
        if (cursor_position_known) {
            cursor_pointer_serial = current_serial;
            cursor_pointer_x = cursor_x;
            cursor_pointer_y = cursor_y;
        }
        cursor_plan = {};
    }

    // Foveated layers, round 4: CursorImportCS (smooth_cursor.hlsl), on the
    // detection's root signature; made the first time a periphery swapchain
    // follows the focus layer's cursor, never otherwise.
    [[nodiscard]] bool ensure_cursor_import_pipeline() noexcept {
        if (cursor_import_pipeline != nullptr) {
            return true;
        }
        if (cursor_import_failed || device == nullptr || queue == nullptr ||
            cursor_root_signature == nullptr) {
            return false;
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
        compute.pRootSignature = cursor_root_signature.Get();
        compute.CS = {g_xrfg_cursor_import_shader, sizeof(g_xrfg_cursor_import_shader)};
        compute.NodeMask = queue->GetDesc().NodeMask;
        if (FAILED(device->CreateComputePipelineState(
                &compute, IID_PPV_ARGS(cursor_import_pipeline.GetAddressOf())))) {
            cursor_import_pipeline.Reset();
            cursor_import_failed = true;
            return false;
        }
        return true;
    }

    // Foveated layers, after plan_cursor: the frame of this capture is noted,
    // and the two layers' plans are tied together.
    // Round 8 (round 4 had it the other way round, and smoothed the cursor
    // only while it was wholly inside the focus image): the PERIPHERY layer's
    // swapchain runs the detection as planned, on its own images (the whole
    // field of view: small-sprite scales and templates), and its gate is the
    // one decision for the eye and the pair. A FOCUS layer's swapchain
    // follows the periphery layer's record of the same two frames for every
    // one of its views (the layer submits the periphery swapchains first),
    // or does nothing about the cursor at all - so the two layers never
    // disagree about a pair. Where its own plan runs too, its own detection
    // comes first and CursorImportCS keeps its record where it agrees with
    // the one followed (`refine`): the same decision, the position at the
    // focus image's own precision. Outside that (the cursor outside the
    // focus image, cut by its border, in the fade) the periphery layer's
    // position stands on both layers.
    void plan_foveated_cursor(const RollingSource& previous_source, std::uint64_t current_serial) noexcept {
        const std::uint64_t previous_token = foveated_token_of(previous_source.ticket.serial);
        note_foveated_token(current_serial);
        if (foveated_focus_layer()) {
            for (UINT view = 0; view < std::min<UINT>(previous_source.view_count, kMaxReprojectionViews); ++view) {
                foveated_link->note_focus_density(
                    cockpit_mask_eye(previous_source.views[view], view),
                    view_density(previous_source.views[view]));
            }
        }
        if (!foveated_focus_layer()) {
            // The periphery layer's detection reads its image enlarged to
            // the focus layer's scale; until that is known it does not run.
            if (cursor_plan.run && cursor_small && cursor_enlarge <= 1.0F) {
                bool fixed = false;
                if (foveated_periphery_layer() && previous_source.view_count != 0) {
                    const float own_density = view_density(previous_source.views[0]);
                    const float focus_density = foveated_link->focus_density(
                        cockpit_mask_eye(previous_source.views[0], 0));
                    fixed = own_density > 0.0F && focus_density > own_density &&
                        fix_cursor_enlarge(focus_density / own_density);
                    // With `cursor_follow_mouse`: to the scale the composed
                    // mode's detection sees the cockpit cursor at, not the
                    // focus layer's. Flown at the focus layer's scale (6
                    // times), the cross was 57 pixels across: scale 3.6,
                    // above the ladder's top step (3.17), and the layer
                    // that decides accepted nothing in any stretch, while
                    // the composed twin had it at 40 pixels on step 2.52.
                    // The composed image is not known here; the cursor's
                    // angle is (the game draws its 32-texel image over about
                    // 2 degrees: 80 pixels at 2117 pixels a tangent, the
                    // composed image's density in that flight, step 2.52):
                    // the image is enlarged to that density. 5 times there.
                    if (cursor_follow_mouse && own_density > 0.0F) {
                        fixed = own_density * 1.25F <= kCursorNominalDensity &&
                            fix_cursor_enlarge(kCursorNominalDensity / own_density);
                    }
                }
                if (!fixed) {
                    cursor_plan = {};
                    cursor_capture_now = false;
                }
            }
            // (No diagnostic capture of an enlarged detection: its crops are
            // taken in real pixels.)
            if (cursor_small) {
                cursor_capture_now = false;
            }
            return;
        }
        const CursorPlan own = cursor_plan;
        cursor_plan = {};
        const UINT view_count = previous_source.view_count;
        if (!cursor_enabled || view_count == 0 || view_count > kMaxReprojectionViews ||
            !ensure_cursor_import_pipeline()) {
            cursor_capture_now = false;
            return;
        }
        CursorPlan plan = own;
        for (UINT view = 0; view < view_count; ++view) {
            const UINT eye = cockpit_mask_eye(previous_source.views[view], view);
            if (!foveated_link->cursor(eye, previous_token, foveated_frame_token, &plan.sources[view])) {
                cursor_capture_now = false;
                return;
            }
        }
        plan.refine = own.run;
        plan.run = true;
        plan.follow = true;
        cursor_plan = plan;
    }

    // Foveated layers, round 4: the GPU waits of the linked cursor, queued
    // with the pair's other waits. The periphery layer's pair waits for the
    // focus layer's gate to have written the record it follows; the focus
    // layer's detection waits for the periphery layer's last read of the
    // buffer it is about to write. On one shared synthesis queue both are
    // already in order; on queues of their own this is what orders them.
    [[nodiscard]] HRESULT wait_foveated_cursor(const RollingSource& previous_source) noexcept {
        if (!foveated_linked() || !cursor_plan.run) {
            return S_OK;
        }
        const UINT view_count = std::min<UINT>(previous_source.view_count, kMaxReprojectionViews);
        for (UINT view = 0; view < view_count; ++view) {
            HRESULT result = S_OK;
            if (cursor_plan.follow) {
                result = wait_once(cursor_plan.sources[view].fence.Get(), cursor_plan.sources[view].fence_value);
            } else if (!foveated_focus) { // round 8: the detecting layer is the periphery's
                D3D12FoveatedLink::CursorReader reader{};
                if (foveated_link->cursor_reader(cockpit_mask_eye(previous_source.views[view], view), &reader)) {
                    result = wait_once(reader.fence.Get(), reader.fence_value);
                }
            }
            if (FAILED(result)) {
                return result;
            }
        }
        return S_OK;
    }

    // Foveated layers, round 4, before finish_cursor_pair: what this pair
    // leaves in the link. The focus layer: where its gate's record is and
    // which pair it is of, or nothing when no detection ran (the periphery
    // layer then does nothing either). The periphery layer: when its read of
    // that record is done.
    void publish_foveated_cursor(const WorkSlot& slot, const RollingSource& previous_source,
        std::uint64_t current_serial, bool submitted) noexcept {
        if (!foveated_linked()) {
            return;
        }
        const UINT view_count = std::min<UINT>(previous_source.view_count, kMaxReprojectionViews);
        const bool recorded = submitted && cursor_plan.run && slot.cursor_recorded;
        for (UINT view = 0; view < view_count; ++view) {
            const UINT eye = cockpit_mask_eye(previous_source.views[view], view);
            if (!foveated_focus) { // round 8: the detecting layer is the periphery's
                if (!recorded || cursor_plan.follow) {
                    foveated_link->clear_cursor(eye);
                    continue;
                }
                D3D12FoveatedLink::CursorRecord record{};
                record.state = cursor_state;
                record.view = view;
                record.fence = fence;
                record.fence_value = last_synthetic_fence_value;
                record.previous_token = foveated_token_of(previous_source.ticket.serial);
                record.current_token = foveated_token_of(current_serial);
                foveated_link->publish_cursor(eye, record);
            } else if (recorded && cursor_plan.follow) {
                foveated_link->note_cursor_reader(eye, fence.Get(), last_synthetic_fence_value);
            }
        }
    }

    // ------------------------------------------------------------------
    // Foveated layers, round 7: `foveated_uncovered_fill = 2`, the periphery
    // layer's flow for the focus layer's fill.
    //  - A periphery swapchain's pair (linked, NVIDIA flow) leaves in the
    //    link, per eye, its flow and cost textures and what maps a direction
    //    to a flow texel (publish_foveated_flow).
    //  - A focus swapchain's pair of the same two frames, submitted AFTER it,
    //    binds them to its composition in the forward flow's slots (t4, t5:
    //    null without nvidia_bidirectional) and gives the shader the map from
    //    its own pixels to that flow's texels in GameMotionScale /
    //    GameMotionJitterDelta (unused by the NVIDIA compositions).
    //  - Order on the GPU: the focus pair waits for the periphery pair's
    //    synthetic fence (the textures rest in COMMON again from there), the
    //    periphery layer's next pair for the focus pair's (its read). On one
    //    shared synthesis queue both are already in order.
    // Without the key at 2, without a link, with nvidia_bidirectional, on
    // FidelityFX: nothing here does anything.
    struct FillPlan {
        bool use{};
        D3D12FoveatedLink::FlowRecord record;
    };
    std::array<FillPlan, kMaxReprojectionViews> fill_plan{};
    // Per view of the pair being recorded: bound, and scale x, y, offset x, y.
    std::array<bool, kMaxReprojectionViews> pair_fill_bound{};
    std::array<std::array<float, 4>, kMaxReprojectionViews> pair_fill_map{};
    // The periphery side: what record_nvidia_pair noted of its views.
    struct FlowStash {
        bool valid{};
        UINT slice{};
        std::array<float, 4> tangents{};
        std::array<float, 4> rect{};
    };
    std::array<FlowStash, kMaxReprojectionViews> flow_stash{};
    float flow_stash_ratio{};
    UINT flow_stash_block{};

    [[nodiscard]] bool foveated_fill_from_periphery() const noexcept {
        return foveated_focus_layer() && nvidia_options.foveated_uncovered_fill >= 2U &&
            backend == D3D12OpticalFlowBackend::nvidia && !nvidia_options.bidirectional;
    }

    // After plan_foveated_cursor: the periphery layer's flow of this pair,
    // per view, where the link has it.
    void plan_foveated_flow(const RollingSource& previous_source) noexcept {
        fill_plan = {};
        pair_fill_bound = {};
        flow_stash = {};
        if (!foveated_fill_from_periphery()) {
            return;
        }
        const std::uint64_t previous_token = foveated_token_of(previous_source.ticket.serial);
        const UINT view_count = std::min<UINT>(previous_source.view_count, kMaxReprojectionViews);
        for (UINT view = 0; view < view_count; ++view) {
            const UINT eye = cockpit_mask_eye(previous_source.views[view], view);
            D3D12FoveatedLink::FlowRecord record{};
            if (foveated_link->flow(eye, previous_token, foveated_frame_token, &record) &&
                record.block_size != 0U && record.input_ratio > 0.0F) {
                fill_plan[view].use = true;
                fill_plan[view].record = std::move(record);
            }
        }
    }

    // In record_nvidia_pair, once the composition's own barriers are down.
    // Periphery layer: its views are noted for publish_foveated_flow. Focus
    // layer at fill = 2: per view the foreign flow and cost go into the
    // view's descriptor block (nulls where there is none, as at creation)
    // and into the shader-read state, and the map is worked out.
    void begin_foveated_flow(
        ID3D12GraphicsCommandList* list,
        WorkSlot& slot,
        const SynthesisParameters& parameters,
        std::span<const D3D12ReprojectionView> target_views) noexcept {
        if (!nvidia_options.foveated_layers || !foveated_linked()) {
            return;
        }
        const UINT view_count = std::min<UINT>(static_cast<UINT>(target_views.size()), kMaxReprojectionViews);
        if (foveated_periphery_layer()) {
            flow_stash_ratio = parameters.width != 0U
                ? std::min(1.0F, static_cast<float>(parameters.packed_width) / static_cast<float>(parameters.width))
                : 0.0F;
            flow_stash_block = parameters.flow_block_size;
            for (UINT view = 0; view < view_count; ++view) {
                flow_stash[view].valid = true;
                flow_stash[view].slice = resolved_array_slice(
                    target_views[view], view, target_views.size(), image_description.DepthOrArraySize);
                flow_stash[view].tangents = parameters.previous_mappings[view].target_tangents;
                flow_stash[view].rect = parameters.previous_mappings[view].target_rect;
            }
            return;
        }
        if (!foveated_fill_from_periphery() || slot.descriptor_heap == nullptr) {
            return;
        }
        const D3D12_CPU_DESCRIPTOR_HANDLE cpu_start =
            slot.descriptor_heap->GetCPUDescriptorHandleForHeapStart();
        const UINT increment =
            device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_SHADER_RESOURCE_VIEW_DESC view_description{};
        view_description.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view_description.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view_description.Texture2D.MostDetailedMip = 0;
        view_description.Texture2D.MipLevels = 1;
        std::array<D3D12_RESOURCE_BARRIER, 2U * kMaxReprojectionViews> barriers{};
        UINT barrier_count = 0;
        for (UINT view = 0; view < view_count; ++view) {
            const UINT slice = resolved_array_slice(
                target_views[view], view, target_views.size(), image_description.DepthOrArraySize);
            const FillPlan& plan = fill_plan[view];
            const std::array<float, 4>& own = parameters.previous_mappings[view].target_tangents;
            const std::array<float, 4>& own_rect = parameters.previous_mappings[view].target_rect;
            const std::array<float, 4>& theirs = plan.record.tangents;
            const std::array<float, 4>& theirs_rect = plan.record.rect;
            bool use = plan.use && slice < kMaxReprojectionViews &&
                plan.record.block_size == parameters.flow_block_size &&
                own_rect[2] >= 1.0F && own_rect[3] >= 1.0F && theirs_rect[2] >= 1.0F && theirs_rect[3] >= 1.0F &&
                std::abs(theirs[1] - theirs[0]) > 1.0e-6F && std::abs(theirs[3] - theirs[2]) > 1.0e-6F;
            std::array<float, 4> map{};
            if (use) {
                // A pixel of this image -> its tangent -> the periphery
                // image's pixel -> the flow's texel (frame_synthesis.hlsl,
                // flow_input_coordinate and flow_for_pixel_spread):
                // texel = (q + 0.5) * ratio / block - 0.5, q the periphery
                // pixel; tangent = t0 + (t1 - t0) * (pixel - x + 0.5) / w.
                const float to_texel = plan.record.input_ratio / static_cast<float>(plan.record.block_size);
                const float step_x = (own[1] - own[0]) / (theirs[1] - theirs[0]) * theirs_rect[2] / own_rect[2];
                const float step_y = (own[3] - own[2]) / (theirs[3] - theirs[2]) * theirs_rect[3] / own_rect[3];
                const float first_x = theirs_rect[0] + (own[0] - theirs[0]) / (theirs[1] - theirs[0]) * theirs_rect[2] +
                    step_x * (0.5F - own_rect[0]);
                const float first_y = theirs_rect[1] + (own[2] - theirs[2]) / (theirs[3] - theirs[2]) * theirs_rect[3] +
                    step_y * (0.5F - own_rect[1]);
                map = {step_x * to_texel, step_y * to_texel, first_x * to_texel - 0.5F,
                    first_y * to_texel - 0.5F};
                use = std::isfinite(map[0]) && std::isfinite(map[1]) && std::isfinite(map[2]) &&
                    std::isfinite(map[3]) && map[0] > 0.0F && map[1] > 0.0F;
            }
            if (slice < kMaxReprojectionViews) {
                view_description.Format = DXGI_FORMAT_R16G16_SINT;
                device->CreateShaderResourceView(use ? plan.record.flow.Get() : nullptr, &view_description,
                    offset_cpu_handle(cpu_start, slice * kDescriptorBlockSize + 4U, increment));
                view_description.Format = DXGI_FORMAT_R8_UINT;
                device->CreateShaderResourceView(use ? plan.record.cost.Get() : nullptr, &view_description,
                    offset_cpu_handle(cpu_start, slice * kDescriptorBlockSize + 5U, increment));
            }
            slot.fill_foreign[view] = {};
            if (use) {
                slot.fill_foreign[view] = {plan.record.flow, plan.record.cost};
                barriers[barrier_count++] = transition_barrier(plan.record.flow.Get(),
                    D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                barriers[barrier_count++] = transition_barrier(plan.record.cost.Get(),
                    D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                pair_fill_bound[view] = true;
                pair_fill_map[view] = map;
            }
        }
        slot.fill_views_written = true;
        if (barrier_count != 0U) {
            list->ResourceBarrier(barrier_count, barriers.data());
        }
    }

    // The foreign textures back to rest, after the pair's compositions.
    void end_foveated_flow(ID3D12GraphicsCommandList* list, WorkSlot& slot) noexcept {
        std::array<D3D12_RESOURCE_BARRIER, 2U * kMaxReprojectionViews> barriers{};
        UINT barrier_count = 0;
        for (UINT view = 0; view < kMaxReprojectionViews; ++view) {
            if (!pair_fill_bound[view] || slot.fill_foreign[view][0] == nullptr ||
                slot.fill_foreign[view][1] == nullptr) {
                continue;
            }
            barriers[barrier_count++] = transition_barrier(slot.fill_foreign[view][0].Get(),
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
            barriers[barrier_count++] = transition_barrier(slot.fill_foreign[view][1].Get(),
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
        }
        if (barrier_count != 0U) {
            list->ResourceBarrier(barrier_count, barriers.data());
        }
    }

    // The composition constants' per-view part of the fill: the map, or
    // zeros (not bound). Only on a focus swapchain at fill = 2; the
    // constants are otherwise left as they are.
    void apply_foveated_flow(SynthesisParameters& parameters, UINT view_index) const noexcept {
        if (!foveated_fill_from_periphery() || view_index >= kMaxReprojectionViews) {
            return;
        }
        const bool bound = pair_fill_bound[view_index];
        parameters.game_motion_scale = bound
            ? std::array<float, 2>{pair_fill_map[view_index][0], pair_fill_map[view_index][1]}
            : std::array<float, 2>{};
        parameters.game_motion_jitter_delta = bound
            ? std::array<float, 2>{pair_fill_map[view_index][2], pair_fill_map[view_index][3]}
            : std::array<float, 2>{};
    }

    // The GPU waits, with the pair's other waits.
    [[nodiscard]] HRESULT wait_foveated_flow(const RollingSource& previous_source) noexcept {
        if (!foveated_linked() || backend != D3D12OpticalFlowBackend::nvidia) {
            return S_OK;
        }
        const UINT view_count = std::min<UINT>(previous_source.view_count, kMaxReprojectionViews);
        for (UINT view = 0; view < view_count; ++view) {
            HRESULT result = S_OK;
            if (foveated_focus) {
                if (pair_fill_bound[view]) {
                    result = wait_once(fill_plan[view].record.fence.Get(), fill_plan[view].record.fence_value);
                }
            } else {
                D3D12FoveatedLink::CursorReader reader{};
                if (foveated_link->flow_reader(cockpit_mask_eye(previous_source.views[view], view), &reader)) {
                    result = wait_once(reader.fence.Get(), reader.fence_value);
                }
            }
            if (FAILED(result)) {
                return result;
            }
        }
        return S_OK;
    }

    // What this pair leaves in the link: the periphery layer its flow, the
    // focus layer when its read of it is done.
    void publish_foveated_flow(const WorkSlot& slot, const RollingSource& previous_source,
        std::uint64_t current_serial, bool submitted) noexcept {
        if (!foveated_linked() || backend != D3D12OpticalFlowBackend::nvidia) {
            return;
        }
        const UINT view_count = std::min<UINT>(previous_source.view_count, kMaxReprojectionViews);
        for (UINT view = 0; view < view_count; ++view) {
            const UINT eye = cockpit_mask_eye(previous_source.views[view], view);
            if (foveated_focus) {
                if (submitted && pair_fill_bound[view]) {
                    foveated_link->note_flow_reader(eye, fence.Get(), last_synthetic_fence_value);
                }
                continue;
            }
            const FlowStash& stash = flow_stash[view];
            if (!submitted || !stash.valid || stash.slice >= kMaxReprojectionViews ||
                flow_stash_block == 0U || !(flow_stash_ratio > 0.0F)) {
                foveated_link->clear_flow(eye);
                continue;
            }
            D3D12FoveatedLink::FlowRecord record{};
            record.flow = slot.nvidia_eyes[stash.slice].flow;
            record.cost = slot.nvidia_eyes[stash.slice].cost;
            record.fence = fence;
            record.fence_value = last_synthetic_fence_value;
            record.previous_token = foveated_token_of(previous_source.ticket.serial);
            record.current_token = foveated_token_of(current_serial);
            record.tangents = stash.tangents;
            record.rect = stash.rect;
            record.input_ratio = flow_stash_ratio;
            record.block_size = flow_stash_block;
            foveated_link->publish_flow(eye, record);
        }
    }

    // Foveated layers, round 4: the periphery layer's stand-in for the
    // detection, at the same place in the same list: per view, the focus
    // layer's record (its state buffer bound where the templates are, t2)
    // converted by CursorImportCS into this image's pixels and written where
    // the gate writes its record, so the cursor pass of the composition draws
    // from it unchanged. Ends as record_cursor_detection does.
    void record_cursor_import(
        ID3D12GraphicsCommandList* list,
        WorkSlot& slot,
        const RollingSource& previous_source,
        std::span<const D3D12ReprojectionView> target_views) noexcept {
        const UINT slot_index = static_cast<UINT>(&slot - work_slots.data());
        ID3D12DescriptorHeap* heaps[] = {slot.descriptor_heap.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetComputeRootSignature(cursor_root_signature.Get());
        list->SetComputeRootDescriptorTable(
            0, slot.descriptor_heap->GetGPUDescriptorHandleForHeapStart());
        list->SetComputeRootUnorderedAccessView(2, cursor_state->GetGPUVirtualAddress());
        list->SetComputeRootUnorderedAccessView(3, cursor_candidates->GetGPUVirtualAddress());
        list->SetComputeRootUnorderedAccessView(4, cursor_arguments->GetGPUVirtualAddress());
        slot.cursor_timed = false;
        CursorParameters parameters{};
        parameters.width = static_cast<UINT>(image_description.Width);
        parameters.height = image_description.Height;
        parameters.template_count = cursor_template_count;
        parameters.tiles_x = cursor_tiles_x;
        parameters.tiles_y = cursor_tiles_y;
        const UINT view_count = static_cast<UINT>(
            std::min<std::size_t>(target_views.size(), kMaxReprojectionViews));
        parameters.view_info = view_count;
        for (UINT view = 0; view < view_count; ++view) {
            const UINT slice = resolved_array_slice(
                target_views[view], view, target_views.size(),
                image_description.DepthOrArraySize);
            parameters.view_info |= (slice & 0xffU) << (8U + 8U * view);
            parameters.mappings[view] = make_camera_mapping(
                previous_source.views[view], target_views[view],
                static_cast<UINT>(image_description.Width), image_description.Height);
        }
        parameters.flags = srgb_view_format(view_format) ? kCursorFlagLinear : 0U;
        dred_marker(list, "OFXR smooth cursor import");
        list->SetPipelineState(cursor_import_pipeline.Get());
        const D3D12_RESOURCE_BARRIER written = uav_barrier(cursor_state.Get());
        for (UINT view = 0; view < view_count; ++view) {
            slot.cursor_foreign[view] = cursor_plan.sources[view].state;
            list->SetComputeRootShaderResourceView(
                1, cursor_plan.sources[view].state->GetGPUVirtualAddress());
            // The view written here, and the view of the focus layer's record.
            parameters.entry_index = view;
            parameters.track_index = cursor_plan.sources[view].view;
            list->SetComputeRoot32BitConstants(5, kCursorConstantCount, &parameters, 0);
            list->Dispatch(1, 1, 1);
            list->ResourceBarrier(1, &written);
        }
        // As the detection: the counters to this slot's readback region (none
        // are counted here), and the record readable by the composition.
        const D3D12_RESOURCE_BARRIER to_copy = transition_barrier(
            cursor_state.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->ResourceBarrier(1, &to_copy);
        list->CopyBufferRegion(
            cursor_stats_readback.Get(), static_cast<UINT64>(slot_index) * 64U,
            cursor_state.Get(), static_cast<UINT64>(kCursorStatsBase) * sizeof(std::uint32_t),
            static_cast<UINT64>(kCursorStatsWords) * sizeof(std::uint32_t));
        const D3D12_RESOURCE_BARRIER to_read = transition_barrier(
            cursor_state.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, kShaderReadState);
        list->ResourceBarrier(1, &to_read);
        slot.cursor_recorded = true;
    }

    // Finds the cursor in this pair's frames and writes the gate's record
    // (smooth_cursor.hlsl). Both frames must be in a shader-read state, with
    // their views in the slot's first descriptor block. Leaves the state
    // readable by the composition that follows in the same list (a later
    // list finds it decayed to COMMON, from which a read promotes it).
    void record_cursor_detection(
        ID3D12GraphicsCommandList* list,
        WorkSlot& slot,
        const RollingSource& previous_source,
        std::span<const D3D12ReprojectionView> target_views) noexcept {
        // Foveated layers, round 4: the periphery layer follows the focus
        // layer's detection instead of running its own.
        if (cursor_plan.follow && !cursor_plan.refine) { // round 8: with no detection of its own
            record_cursor_import(list, slot, previous_source, target_views);
            return;
        }
        const UINT slot_index = static_cast<UINT>(&slot - work_slots.data());
        ID3D12DescriptorHeap* heaps[] = {slot.descriptor_heap.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetComputeRootSignature(cursor_root_signature.Get());
        list->SetComputeRootDescriptorTable(
            0, slot.descriptor_heap->GetGPUDescriptorHandleForHeapStart());
        list->SetComputeRootShaderResourceView(1, cursor_templates->GetGPUVirtualAddress());
        list->SetComputeRootUnorderedAccessView(2, cursor_state->GetGPUVirtualAddress());
        list->SetComputeRootUnorderedAccessView(3, cursor_candidates->GetGPUVirtualAddress());
        list->SetComputeRootUnorderedAccessView(4, cursor_arguments->GetGPUVirtualAddress());
        slot.cursor_timed = nvidia_gpu_timing_enabled && nvidia_timestamp_heap != nullptr;
        if (slot.cursor_timed) {
            list->EndQuery(nvidia_timestamp_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
                slot.timing_query_base + kCursorBegin);
        }
        CursorParameters parameters{};
        parameters.width = static_cast<UINT>(image_description.Width);
        parameters.height = image_description.Height;
        parameters.template_count = cursor_template_count;
        parameters.tiles_x = cursor_tiles_x;
        parameters.tiles_y = cursor_tiles_y;
        const UINT view_count = static_cast<UINT>(
            std::min<std::size_t>(target_views.size(), kMaxReprojectionViews));
        parameters.view_info = view_count;
        for (UINT view = 0; view < view_count; ++view) {
            const UINT slice = resolved_array_slice(
                target_views[view], view, target_views.size(),
                image_description.DepthOrArraySize);
            parameters.view_info |= (slice & 0xffU) << (8U + 8U * view);
            parameters.mappings[view] = make_camera_mapping(
                previous_source.views[view], target_views[view],
                static_cast<UINT>(image_description.Width), image_description.Height);
        }
        // Foveated layers, round 8: the detection's image is the real one
        // enlarged (smooth_cursor.hlsl, enlarge_factor): its size, its tiles
        // (fix_cursor_enlarge) and the views' rectangles with it.
        if (cursor_small && cursor_enlarge > 1.0F) {
            parameters.enlarge = cursor_enlarge;
            parameters.width = static_cast<UINT>(std::lround(
                static_cast<float>(image_description.Width) * cursor_enlarge));
            parameters.height = static_cast<UINT>(std::lround(
                static_cast<float>(image_description.Height) * cursor_enlarge));
            for (UINT view = 0; view < view_count; ++view) {
                for (float& value : parameters.mappings[view].source_rect) {
                    value *= cursor_enlarge;
                }
                for (float& value : parameters.mappings[view].target_rect) {
                    value *= cursor_enlarge;
                }
            }
        }
        const UINT base_flags = (srgb_view_format(view_format) ? kCursorFlagLinear : 0U) |
            (cursor_plan.mouse_known ? kCursorFlagMouseKnown : 0U) |
            // Foveated layers, round 4 (round 8: on both linked layers: the
            // periphery layer's record is the one followed now, by tangents).
            (foveated_linked() ? kCursorFlagFoveatedFocus : 0U);
        const std::array<D3D12_RESOURCE_BARRIER, 2> uav{
            uav_barrier(cursor_state.Get()), uav_barrier(cursor_candidates.Get())};
        // The dispatch sizes go from written (UAV) to read as arguments and
        // back, with the state's and candidates' writes made visible too.
        const std::array<D3D12_RESOURCE_BARRIER, 3> to_arguments{
            uav_barrier(cursor_state.Get()), uav_barrier(cursor_candidates.Get()),
            transition_barrier(cursor_arguments.Get(),
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT)};
        const std::array<D3D12_RESOURCE_BARRIER, 3> from_arguments{
            uav_barrier(cursor_state.Get()), uav_barrier(cursor_candidates.Get()),
            transition_barrier(cursor_arguments.Get(),
                D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS)};
        // Round 8: an enlarged image is read by its own builds of the passes.
        const bool enlarged = parameters.enlarge > 1.0F && cursor_verify_enlarged_pipeline != nullptr;
        ID3D12PipelineState* const motion_pipeline =
            enlarged ? cursor_motion_enlarged_pipeline.Get() : cursor_motion_pipeline.Get();
        ID3D12PipelineState* const search_pipeline =
            enlarged ? cursor_search_enlarged_pipeline.Get() : cursor_search_pipeline.Get();
        ID3D12PipelineState* const verify_pipeline =
            enlarged ? cursor_verify_enlarged_pipeline.Get() : cursor_verify_pipeline.Get();
        ID3D12PipelineState* const pick_pipeline =
            enlarged ? cursor_pick_enlarged_pipeline.Get() : cursor_pick_pipeline.Get();
        const auto detect = [&](UINT entry, UINT track, bool previous,
                                std::array<float, 2> mouse) {
            parameters.entry_index = entry;
            parameters.track_index = track;
            parameters.flags = base_flags | (previous ? kCursorFlagPrevious : 0U) |
                (cursor_follow_mouse ? kCursorFlagFollowMouse : 0U) | // DCS Control (0082)
                (cursor_plan.belief_stale ? kCursorFlagBeliefStale : 0U);
            parameters.mouse_delta = mouse;
            list->SetComputeRoot32BitConstants(5, kCursorConstantCount, &parameters, 0);
            list->SetPipelineState(cursor_begin_pipeline.Get());
            list->Dispatch(1, 1, 1);
            list->ResourceBarrier(static_cast<UINT>(to_arguments.size()), to_arguments.data());
            list->SetPipelineState(motion_pipeline);
            list->ExecuteIndirect(cursor_dispatch_signature.Get(), 1,
                cursor_arguments.Get(), 0, nullptr, 0);
            list->ResourceBarrier(static_cast<UINT>(from_arguments.size()), from_arguments.data());
            list->SetPipelineState(cursor_arguments_pipeline.Get());
            list->Dispatch(1, 1, 1);
            list->ResourceBarrier(static_cast<UINT>(to_arguments.size()), to_arguments.data());
            list->SetPipelineState(search_pipeline);
            list->ExecuteIndirect(cursor_dispatch_signature.Get(), 1,
                cursor_arguments.Get(), sizeof(D3D12_DISPATCH_ARGUMENTS), nullptr, 0);
            list->ResourceBarrier(static_cast<UINT>(from_arguments.size()), from_arguments.data());
            // DCS Control (0082): which candidate the verification takes.
            if (cursor_follow_mouse) {
                list->SetPipelineState(pick_pipeline);
                list->Dispatch(1, 1, view_count);
                list->ResourceBarrier(static_cast<UINT>(uav.size()), uav.data());
            }
            list->SetPipelineState(verify_pipeline);
            list->Dispatch(1, 1, view_count);
            list->ResourceBarrier(static_cast<UINT>(uav.size()), uav.data());
        };
        dred_marker(list, "OFXR smooth cursor detection");
        if (cursor_plan.detect_previous) {
            detect(cursor_plan.previous_entry, kCursorNoEntry, true,
                {-cursor_plan.mouse_delta[0], -cursor_plan.mouse_delta[1]});
        }
        detect(cursor_plan.current_entry, cursor_plan.previous_entry, false,
            cursor_plan.mouse_delta);
        parameters.entry_index = cursor_plan.current_entry;
        parameters.track_index = cursor_plan.previous_entry;
        parameters.flags = base_flags | (cursor_follow_mouse ? kCursorFlagFollowMouse : 0U); // 0082: the gate too
        parameters.mouse_delta = cursor_plan.mouse_delta;
        list->SetComputeRoot32BitConstants(5, kCursorConstantCount, &parameters, 0);
        list->SetPipelineState(cursor_gate_pipeline.Get());
        list->Dispatch(1, 1, 1);
        if (cursor_capture_now) {
            // (0011) The capture reads the entries the gate just used: the
            // capture buffer stands in for the candidates for one dispatch.
            list->ResourceBarrier(static_cast<UINT>(uav.size()), uav.data());
            list->SetComputeRootUnorderedAccessView(3, cursor_capture->GetGPUVirtualAddress());
            list->SetPipelineState(cursor_capture_pipeline.Get());
            list->Dispatch((kCaptureOverviewMax + 7U) / 8U, (kCaptureOverviewMax + 7U) / 8U, 3);
            const D3D12_RESOURCE_BARRIER capture_to_copy = transition_barrier(
                cursor_capture.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_COPY_SOURCE);
            list->ResourceBarrier(1, &capture_to_copy);
            list->CopyBufferRegion(cursor_capture_readback.Get(), 0, cursor_capture.Get(), 0,
                static_cast<UINT64>(kCaptureWords) * sizeof(std::uint32_t));
            list->SetComputeRootUnorderedAccessView(3, cursor_candidates->GetGPUVirtualAddress());
            slot.cursor_capture = true;
        }
        // Foveated layers, round 8: a focus layer's pair that ran its own
        // detection: the periphery layer's record of the same pair, per view,
        // over the gate's (CursorImportCS with kCursorFlagRefine; the foreign
        // buffer stands where the templates are for these dispatches, as in
        // record_cursor_import).
        if (cursor_plan.follow) {
            list->ResourceBarrier(static_cast<UINT>(uav.size()), uav.data());
            list->SetPipelineState(cursor_import_pipeline.Get());
            parameters.flags = base_flags | kCursorFlagRefine;
            for (UINT view = 0; view < view_count; ++view) {
                slot.cursor_foreign[view] = cursor_plan.sources[view].state;
                list->SetComputeRootShaderResourceView(
                    1, cursor_plan.sources[view].state->GetGPUVirtualAddress());
                parameters.entry_index = view;
                parameters.track_index = cursor_plan.sources[view].view;
                list->SetComputeRoot32BitConstants(5, kCursorConstantCount, &parameters, 0);
                list->Dispatch(1, 1, 1);
                list->ResourceBarrier(static_cast<UINT>(uav.size()), uav.data());
            }
            list->SetComputeRootShaderResourceView(1, cursor_templates->GetGPUVirtualAddress());
        }
        // The counters go to this slot's readback region, read when the slot
        // is next taken.
        const D3D12_RESOURCE_BARRIER to_copy = transition_barrier(
            cursor_state.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->ResourceBarrier(1, &to_copy);
        list->CopyBufferRegion(
            cursor_stats_readback.Get(), static_cast<UINT64>(slot_index) * 64U,
            cursor_state.Get(), static_cast<UINT64>(kCursorStatsBase) * sizeof(std::uint32_t),
            static_cast<UINT64>(kCursorStatsWords) * sizeof(std::uint32_t));
        // The composition reads the record through a shader resource view.
        const D3D12_RESOURCE_BARRIER to_read = transition_barrier(
            cursor_state.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, kShaderReadState);
        list->ResourceBarrier(1, &to_read);
        if (slot.cursor_timed) {
            list->EndQuery(nvidia_timestamp_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
                slot.timing_query_base + kCursorEnd);
        }
        slot.cursor_recorded = true;
    }

    // Every mark a resolve reads has to have been written: a pair without the
    // detection writes the two cursor marks as an empty interval.
    void write_unused_cursor_marks(ID3D12GraphicsCommandList* list, WorkSlot& slot) noexcept {
        if (!slot.cursor_timed && nvidia_timestamp_heap != nullptr) {
            list->EndQuery(nvidia_timestamp_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
                slot.timing_query_base + kCursorBegin);
            list->EndQuery(nvidia_timestamp_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
                slot.timing_query_base + kCursorEnd);
        }
    }

    void harvest_cursor_stats(WorkSlot& slot) noexcept {
        if (slot.cursor_order == 0 || cursor_stats_readback == nullptr ||
            fence_status(fence.Get(), slot.fence_value) != S_OK) {
            return;
        }
        const UINT slot_index = static_cast<UINT>(&slot - work_slots.data());
        const SIZE_T begin = static_cast<SIZE_T>(slot_index) * 64U;
        const D3D12_RANGE read_range{begin, begin + kCursorStatsWords * sizeof(std::uint32_t)};
        void* mapped = nullptr;
        if (SUCCEEDED(cursor_stats_readback->Map(0, &read_range, &mapped)) && mapped != nullptr) {
            std::array<std::uint32_t, kCursorStatsWords> values{};
            std::memcpy(values.data(), static_cast<const std::byte*>(mapped) + begin,
                sizeof(values));
            const D3D12_RANGE no_write{0, 0};
            cursor_stats_readback->Unmap(0, &no_write);
            if (slot.cursor_order > cursor_stats_order) {
                cursor_stats_order = slot.cursor_order;
                cursor_stats.pairs = values[0];
                cursor_stats.drawn = values[1];
                cursor_stats.not_found = values[2];
                cursor_stats.low_score = values[3];
                cursor_stats.ambiguous = values[4];
                cursor_stats.stereo = values[5];
                cursor_stats.jump = values[6];
                cursor_stats.busy = values[7];
                cursor_stats.acquired = values[8];
                cursor_stats.tracked = values[9];
                cursor_stats.weak_score_milli = values[10];
                cursor_stats.weak_scale_steps = values[11];
                cursor_stats.last_weak = values[12];
                cursor_stats.picked = values[13]; // DCS Control (0082)
                cursor_stats.follow_inside = values[14] & 0xffffU; // round 8
                cursor_stats.follow_cut = values[14] >> 16U;
                cursor_stats.follow_outside = values[15] & 0xffffU;
                cursor_stats.follow_own = values[15] >> 16U;
            }
        }
        slot.cursor_order = 0;
    }

    void harvest_all_cursor_stats() noexcept {
        for (WorkSlot& slot : work_slots) {
            harvest_cursor_stats(slot);
        }
        write_cursor_capture();
    }

    // (0011) The pending diagnostic capture, once its list has run: copied
    // out of the readback buffer here, written as three 24-bit BMPs and the
    // detection's figures as text on a thread of its own, so the frame that
    // finds it ready does not wait for the files.
    void write_cursor_capture() noexcept {
        if (!cursor_capture_pending || cursor_capture_readback == nullptr ||
            fence_status(fence.Get(), cursor_capture_fence) != S_OK) {
            return;
        }
        // DCS Control (0016): one writer at a time; the capture stays
        // pending until the previous one's files are written.
        if (cursor_capture_thread.joinable()) {
            if (cursor_capture_writing.load(std::memory_order_acquire)) {
                return;
            }
            cursor_capture_thread.join();
        }
        cursor_capture_pending = false;
        const std::uint32_t index = ++cursor_captures;
        void* mapped = nullptr;
        const D3D12_RANGE read_range{0, static_cast<SIZE_T>(kCaptureWords) * sizeof(std::uint32_t)};
        if (FAILED(cursor_capture_readback->Map(0, &read_range, &mapped)) || mapped == nullptr) {
            return;
        }
        std::shared_ptr<std::vector<std::uint32_t>> copy;
        try {
            const auto* source = static_cast<const std::uint32_t*>(mapped);
            copy = std::make_shared<std::vector<std::uint32_t>>(source, source + kCaptureWords);
        } catch (...) {
        }
        const D3D12_RANGE no_write{0, 0};
        cursor_capture_readback->Unmap(0, &no_write);
        if (!copy || (*copy)[0] != 0x43535243U) {
            return;
        }
        bridge_flight_logger().event(BridgeFlightOperation::smooth_cursor, 4, index,
            (*copy)[32], (*copy)[16]);
        try {
            cursor_capture_writing.store(true, std::memory_order_release);
            cursor_capture_thread = std::thread(
                [this, copy, directory = cursor_capture_directory, index] {
                    write_cursor_capture_files(*copy, directory, index);
                    cursor_capture_writing.store(false, std::memory_order_release);
                });
        } catch (...) {
            cursor_capture_writing.store(false, std::memory_order_release);
        }
    }

    // Once a second while the feature is on, into the flight log
    // (BridgeFlightOperation::smooth_cursor).
    void log_smooth_cursor() noexcept {
        if (!cursor_enabled || !bridge_flight_logger().enabled()) {
            return;
        }
        const std::uint64_t now = GetTickCount64();
        if (cursor_log_milliseconds == 0) {
            cursor_log_milliseconds = now;
            return;
        }
        if (now - cursor_log_milliseconds < 1000U) {
            return;
        }
        cursor_log_milliseconds = now;
        harvest_all_cursor_stats();
        const D3D12SmoothCursorStats& c = cursor_stats;
        const D3D12SmoothCursorStats& l = cursor_logged;
        const auto field = [](std::uint64_t now_value, std::uint64_t then_value) {
            const std::uint64_t delta = now_value >= then_value ? now_value - then_value : 0U;
            return std::min<std::uint64_t>(delta, 0xffffU);
        };
        const std::uint64_t timed = c.timed_pairs >= l.timed_pairs ? c.timed_pairs - l.timed_pairs : 0U;
        const std::uint64_t mean_us = timed == 0 ? 0U
            : std::min<std::uint64_t>(
                  (c.detection_microseconds - l.detection_microseconds) / timed, 0xffffU);
        const std::uint64_t a = field(c.pairs, l.pairs) | (field(c.drawn, l.drawn) << 16U) |
            (field(c.acquired, l.acquired) << 32U) | (field(c.tracked, l.tracked) << 48U);
        const std::uint64_t b = field(c.not_found, l.not_found) |
            (field(c.low_score, l.low_score) << 16U) |
            (field(c.ambiguous, l.ambiguous) << 32U) | (field(c.stereo, l.stereo) << 48U);
        const std::uint64_t d = field(c.jump, l.jump) | (field(c.busy, l.busy) << 16U) |
            (field(c.idle_pairs, l.idle_pairs) << 32U) | (mean_us << 48U);
        if (a != 0U || b != 0U || d != 0U) {
            bridge_flight_logger().event(BridgeFlightOperation::smooth_cursor, 1, a, b, d);
        }
        // (0011) Matches too weak this second: their mean score (x1000) and
        // mean scale step (x100), and the latest one as the GPU packed it.
        const std::uint64_t weak = c.low_score >= l.low_score ? c.low_score - l.low_score : 0U;
        if (weak != 0U) {
            const std::uint64_t score_sum = c.weak_score_milli >= l.weak_score_milli
                ? c.weak_score_milli - l.weak_score_milli : 0U;
            const std::uint64_t step_sum = c.weak_scale_steps >= l.weak_scale_steps
                ? c.weak_scale_steps - l.weak_scale_steps : 0U;
            bridge_flight_logger().event(BridgeFlightOperation::smooth_cursor, 3,
                score_sum / weak, step_sum * 100U / weak, c.last_weak);
        }
        // DCS Control (0082): result=7, once a second while it acts: a= the
        // frame-views where the candidate that moves with the mouse was not
        // the one with the best score (`[ofxr] cursor_follow_mouse`), b= the
        // pairs the gate judged | drew << 16 in the same second.
        if (cursor_follow_mouse && c.picked != l.picked) {
            bridge_flight_logger().event(BridgeFlightOperation::smooth_cursor, 7,
                static_cast<std::uint64_t>(c.picked - l.picked),
                field(c.pairs, l.pairs) | (field(c.drawn, l.drawn) << 16U), 0);
        }
        // Foveated layers, round 8: on linked layers, which layer this is
        // and, for a focus layer's swapchain, how its pairs were drawn.
        // result=6: a= 1 the periphery layer's (it detects and decides), 2
        // the focus layer's (it follows), then the image's width in bits
        // 16-31 and height in bits 32-47; b= this second's pairs the gate
        // judged | drawn << 16 (the layer's own gate); c= views of pairs the
        // focus layer drew, by how: its own record (the cursor wholly in the
        // focus image, found there too) | the periphery's with the box
        // inside the image << 16 | cut by the image's border << 32 | no pixel
        // of it in the image (the periphery layer alone shows it) << 48.
        if (foveated_linked()) {
            const auto wrapped = [](std::uint32_t now_value, std::uint32_t then_value) {
                return static_cast<std::uint64_t>((now_value - then_value) & 0xffffU);
            };
            const std::uint64_t judged = field(c.pairs, l.pairs) | (field(c.drawn, l.drawn) << 16U);
            const std::uint64_t how = wrapped(c.follow_own, l.follow_own) |
                (wrapped(c.follow_inside, l.follow_inside) << 16U) |
                (wrapped(c.follow_cut, l.follow_cut) << 32U) |
                (wrapped(c.follow_outside, l.follow_outside) << 48U);
            if (judged != 0U || how != 0U) {
                bridge_flight_logger().event(BridgeFlightOperation::smooth_cursor, 6,
                    (foveated_focus ? 2U : 1U) |
                        ((static_cast<std::uint64_t>(image_description.Width) & 0xffffU) << 16U) |
                        ((static_cast<std::uint64_t>(image_description.Height) & 0xffffU) << 32U),
                    judged, how);
            }
        }
        cursor_logged = cursor_stats;
    }
    // ---------------------------------------------------------------------

    // DCS Control (0031): the cockpit mask's own textures: the constant-0
    // one bound where no mask is, and the target-view mask the resample
    // writes, one slice per view, one texel per cell x cell pixels (the cell
    // the smallest power of two from 4 that keeps it within 512 texels, about
    // the engine module's own mask texel on a headset's eye image).
    [[nodiscard]] HRESULT create_cockpit_mask_resources(UINT node_mask) noexcept {
        const D3D12_HEAP_PROPERTIES heap = default_heap_properties(node_mask);
        D3D12_RESOURCE_DESC description = texture2d_description(
            1, 1, DXGI_FORMAT_R8_UNORM, D3D12_RESOURCE_FLAG_NONE);
        // A committed resource is created zeroed.
        HRESULT result = device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &description, kShaderReadState, nullptr,
            IID_PPV_ARGS(cockpit_mask_zero.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }
        const UINT width = static_cast<UINT>(image_description.Width);
        cockpit_mask_cell = 4;
        cockpit_mask_cell_code = 0;
        while ((width + cockpit_mask_cell - 1U) / cockpit_mask_cell > 512U &&
               cockpit_mask_cell_code < 3U) {
            cockpit_mask_cell *= 2U;
            ++cockpit_mask_cell_code;
        }
        description = texture2d_description(
            (width + cockpit_mask_cell - 1U) / cockpit_mask_cell,
            (image_description.Height + cockpit_mask_cell - 1U) / cockpit_mask_cell,
            kCockpitMaskTargetFormat, // DCS Control (0034)
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        description.DepthOrArraySize = static_cast<UINT16>(kMaxReprojectionViews);
        result = device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &description, D3D12_RESOURCE_STATE_COMMON, nullptr,
            IID_PPV_ARGS(cockpit_mask_target.GetAddressOf()));
        if (SUCCEEDED(result)) {
            cockpit_mask_zero->SetName(L"OFXR Cockpit Mask None");
            cockpit_mask_target->SetName(L"OFXR Cockpit Mask Target");
        }
        // DCS Control (0035): with [ofxr] cockpit_depth, the target-view mask
        // with depth (the same grid), the resample's counters (created
        // zeroed) and their readback, one region per work slot. Where they
        // cannot be made no pair binds depth.
        if (SUCCEEDED(result) && nvidia_options.cockpit_mask && nvidia_options.cockpit_depth) {
            description.Format = kCockpitDepthTargetFormat;
            const D3D12_RESOURCE_DESC counters =
                buffer_description(kCockpitDepthCounterBytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            D3D12_HEAP_PROPERTIES readback_heap = heap;
            readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
            const D3D12_RESOURCE_DESC readback = buffer_description(
                static_cast<UINT64>(work_slots.size()) * kCockpitDepthReadbackStride, D3D12_RESOURCE_FLAG_NONE);
            if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
                    D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(cockpit_depth_target.GetAddressOf()))) ||
                FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &counters,
                    D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(cockpit_depth_counters.GetAddressOf()))) ||
                FAILED(device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &readback,
                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                    IID_PPV_ARGS(cockpit_depth_readback.GetAddressOf())))) {
                cockpit_depth_target.Reset();
                cockpit_depth_counters.Reset();
                cockpit_depth_readback.Reset();
            } else {
                cockpit_depth_target->SetName(L"OFXR Cockpit Mask Target With Depth");
                cockpit_depth_counters->SetName(L"OFXR Cockpit Depth Counters");
            }
        }
        return result;
    }

    // DCS Control (0031): t10 of every view block: the target-view mask, or
    // the constant-0 texture.
    // DCS Control (0035): `depth`: the target-view mask with depth.
    void write_cockpit_mask_view(WorkSlot& slot, bool bound, bool depth = false) noexcept {
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        // DCS Control (0034): the constant-0 texture stays one channel (its
        // second reads 0: no focus band).
        view.Format = bound ? (depth ? kCockpitDepthTargetFormat : kCockpitMaskTargetFormat)
                            : DXGI_FORMAT_R8_UNORM;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2DArray.MipLevels = 1;
        view.Texture2DArray.ArraySize = bound ? kMaxReprojectionViews : 1U;
        const D3D12_CPU_DESCRIPTOR_HANDLE start =
            slot.descriptor_heap->GetCPUDescriptorHandleForHeapStart();
        for (UINT block = 0; block < kMaxReprojectionViews; ++block) {
            device->CreateShaderResourceView(
                bound ? (depth ? cockpit_depth_target.Get() : cockpit_mask_target.Get())
                      : cockpit_mask_zero.Get(),
                &view,
                offset_cpu_handle(
                    start,
                    block * kDescriptorBlockSize + kCockpitMaskSrvDescriptor,
                    descriptor_increment));
        }
    }

    // DCS Control (0031): the resample's block: the two frames' masks (t0
    // previous, t1 current), the target-view mask (u0), typed nulls besides.
    // DCS Control (0035): with depth, also t2/t3 the two frames' depth, u0
    // the target-view mask with depth and u2 the counters.
    void write_cockpit_mask_block(WorkSlot& slot, ID3D12Resource* previous_mask,
        ID3D12Resource* current_mask, ID3D12Resource* previous_depth = nullptr,
        ID3D12Resource* current_depth = nullptr) noexcept {
        const bool depth = current_depth != nullptr && previous_depth != nullptr;
        const D3D12_CPU_DESCRIPTOR_HANDLE start =
            slot.descriptor_heap->GetCPUDescriptorHandleForHeapStart();
        const UINT base = kCockpitMaskBlock * kDescriptorBlockSize;
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_R8_UNORM;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2D.MipLevels = 1;
        for (UINT index = 0; index < kSrvDescriptorCount; ++index) {
            ID3D12Resource* resource = index == 0 ? previous_mask
                : index == 1                     ? current_mask
                : !depth                         ? nullptr
                : index == 2                     ? previous_depth
                : index == 3                     ? current_depth
                                                 : nullptr;
            D3D12_SHADER_RESOURCE_VIEW_DESC typed = view;
            if (depth && (index == 2 || index == 3)) {
                typed.Format = kCockpitDepthSourceFormat;
            }
            device->CreateShaderResourceView(
                resource, &typed, offset_cpu_handle(start, base + index, descriptor_increment));
        }
        D3D12_UNORDERED_ACCESS_VIEW_DESC target{};
        target.Format = depth ? kCockpitDepthTargetFormat : kCockpitMaskTargetFormat; // 0034, 0035
        target.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
        target.Texture2DArray.ArraySize = kMaxReprojectionViews;
        device->CreateUnorderedAccessView(
            depth ? cockpit_depth_target.Get() : cockpit_mask_target.Get(), nullptr, &target,
            offset_cpu_handle(start, base + kSrvDescriptorCount, descriptor_increment));
        D3D12_UNORDERED_ACCESS_VIEW_DESC null_target{};
        null_target.Format = DXGI_FORMAT_R8_UNORM;
        null_target.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        for (UINT index = 1; index < kUavDescriptorCount; ++index) {
            if (depth && index == 2) {
                D3D12_UNORDERED_ACCESS_VIEW_DESC counters{};
                counters.Format = DXGI_FORMAT_R32_TYPELESS;
                counters.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
                counters.Buffer.NumElements = kCockpitDepthCounterBytes / 4U;
                counters.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
                device->CreateUnorderedAccessView(cockpit_depth_counters.Get(), nullptr, &counters,
                    offset_cpu_handle(start, base + kSrvDescriptorCount + index, descriptor_increment));
                continue;
            }
            device->CreateUnorderedAccessView(
                nullptr, nullptr, &null_target,
                offset_cpu_handle(start, base + kSrvDescriptorCount + index, descriptor_increment));
        }
    }

    // The eye of a frame's mask a view uses: a bare view's eye, its mask_view,
    // or for a direct caller (neither) the view's own index.
    [[nodiscard]] static UINT cockpit_mask_eye(
        const D3D12ReprojectionView& view, UINT view_index) noexcept {
        if (bare_view(view)) {
            return view.bare_eye;
        }
        return view.mask_view < 2U ? view.mask_view : (view_index < 2U ? view_index : 2U);
    }

    // DCS Control (0031): records the resample of pair_mask_current (and
    // pair_mask_previous where it has the eye) into the target-view mask, on
    // `list` before the composition, and binds it (t10). Returns the
    // composition's flag bits, 0 where nothing was bound.
    [[nodiscard]] UINT record_cockpit_mask(
        ID3D12GraphicsCommandList* list,
        WorkSlot& slot,
        const RollingSource& previous_source,
        std::span<const D3D12ReprojectionView> target_views) noexcept {
        pair_mask_bound = false;
        pair_mask_previous_bound = false;
        pair_depth_bound = false; // DCS Control (0035)
        pair_depth_constants = {};
        // DCS Control (0282): read per pair, so the key is live.
        pair_head_mesh = false;
        const bool head_mesh =
            (nvidia_options.fg_quality & kFgQualityHeadMesh) != 0U && head_mesh_pipeline != nullptr;
        if (!head_mesh) {
            head_mesh_pairs_left = 0U;
        }
        D3D12CockpitMaskFrame* const current = pair_mask_current.get();
        D3D12CockpitMaskFrame* const previous_frame = pair_mask_previous.get();
        // DCS Control (0031): only where the masked composition exists
        // ([ofxr] cockpit_mask made it).
        ID3D12PipelineState* const plain = backend == D3D12OpticalFlowBackend::nvidia
            ? (nvidia_options.bidirectional ? nvidia_bidirectional_graphics_pipeline.Get()
                                            : nvidia_graphics_pipeline.Get())
            : graphics_pipeline.Get();
        if (current == nullptr || current->texture == nullptr || current->ready_fence == nullptr ||
            cockpit_mask_target == nullptr || cockpit_mask_pipeline == nullptr ||
            masked_pipeline(plain) == nullptr) {
            write_cockpit_mask_view(slot, false);
            return 0;
        }
        // DCS Control (0035): depth only where its composition and resample
        // exist ([ofxr] cockpit_depth made them), for a pair whose two frames
        // both carry it, from cameras in one XrSpace.
        const bool depth_possible = nvidia_options.cockpit_depth && cockpit_depth_target != nullptr &&
            cockpit_depth_counters != nullptr && cockpit_depth_readback != nullptr &&
            cockpit_mask_depth_pipeline != nullptr && depth_pipeline(plain) != nullptr &&
            previous_frame != nullptr && previous_frame != current && current->depth &&
            previous_frame->depth && current->depth_texture != nullptr &&
            previous_frame->depth_texture != nullptr && current->depth_space != 0 &&
            current->depth_space == previous_frame->depth_space;
        bool any_depth = false;
        std::array<CockpitMaskParameters, kMaxReprojectionViews> views{};
        bool any = false;
        bool previous_used = false;
        const UINT width = static_cast<UINT>(image_description.Width);
        for (UINT index = 0; index < static_cast<UINT>(target_views.size()); ++index) {
            CockpitMaskParameters& parameters = views[index];
            const CameraMapping mapping = make_camera_mapping(
                previous_source.views[index], target_views[index], width, image_description.Height);
            parameters.cell = cockpit_mask_cell;
            parameters.slice = index;
            parameters.target_rect = mapping.target_rect;
            parameters.target_tangents = mapping.target_tangents;
            parameters.target_to_previous = mapping.target_to_source_rotation;
            parameters.output_width =
                (static_cast<UINT>(mapping.target_rect[2]) + cockpit_mask_cell - 1U) / cockpit_mask_cell;
            parameters.output_height =
                (static_cast<UINT>(mapping.target_rect[3]) + cockpit_mask_cell - 1U) / cockpit_mask_cell;
            const UINT current_eye = cockpit_mask_eye(target_views[index], index);
            // Foveated layers: each frame's view by cockpit_mask_view_of (the
            // periphery view, views[eye], unless this is a focus swapchain
            // and the frame has the focus view's texels).
            bool current_from_focus = false;
            bool previous_from_focus = false;
            if (const D3D12CockpitMaskView* const current_view =
                    cockpit_mask_view_of(*current, current_eye, &current_from_focus);
                current_view != nullptr) {
                const D3D12CockpitMaskView& view = *current_view;
                parameters.flags |= 2U;
                parameters.current_rect = {float(view.x), float(view.y), float(view.width), float(view.height)};
                parameters.current_fov = view.fov_tan;
            }
            const UINT previous_eye = cockpit_mask_eye(previous_source.views[index], index);
            // Only with the current frame's own: a frame without its mask is
            // not given another frame's.
            if (const D3D12CockpitMaskView* const previous_view =
                    (parameters.flags & 2U) != 0U && previous_frame != nullptr && previous_frame != current &&
                        previous_frame->texture != nullptr && previous_frame->ready_fence != nullptr
                    ? cockpit_mask_view_of(*previous_frame, previous_eye, &previous_from_focus)
                    : nullptr;
                previous_view != nullptr) {
                const D3D12CockpitMaskView& view = *previous_view;
                parameters.flags |= 1U;
                parameters.previous_rect = {float(view.x), float(view.y), float(view.width), float(view.height)};
                parameters.previous_fov = view.fov_tan;
                previous_used = true;
            }
            // DCS Control (0034): this eye's head translation between the
            // two real frames, as the cockpit's parallax on screen, and the
            // moving focus edge; both judged once here, per eye and pair.
            if ((parameters.flags & 2U) != 0U) {
                const float parallax = cockpit_parallax_pixels(previous_source.views[index].pose,
                    target_views[index].pose, mapping.target_tangents, mapping.target_rect[2],
                    mapping.target_rect[3]);
                const float limit = nvidia_options.cockpit_parallax_limit_pixels;
                if (limit > 0.0F && !(parallax <= limit)) {
                    parameters.flags |= kCockpitMaskParallaxFlag;
                }
                const D3D12CockpitFocusView* const current_focus =
                    current_eye < 2U && current->focus[current_eye].valid ? &current->focus[current_eye]
                                                                          : nullptr;
                const D3D12CockpitFocusView* const previous_focus = previous_frame != nullptr &&
                        previous_eye < 2U && previous_frame->focus[previous_eye].valid
                    ? &previous_frame->focus[previous_eye]
                    : nullptr;
                bool band = false;
                // Foveated layers and bare views: no inset focus edge inside either image.
                if (current_focus != nullptr && previous_focus != nullptr && !nvidia_options.foveated_layers &&
                    !bare_view(target_views[index])) {
                    const float moved = focus_edge_motion_pixels(previous_focus->fov_tan,
                        current_focus->fov_tan, mapping.target_to_source_rotation,
                        mapping.target_tangents, mapping.target_rect[2], mapping.target_rect[3]);
                    band = moved > kFocusEdgeMovedPixels;
                    if (band) {
                        const float band_pixels = kFocusBandFraction * mapping.target_rect[2];
                        parameters.flags |= kCockpitMaskFocusBandFlag;
                        std::memcpy(&parameters.focus_band_bits, &band_pixels, sizeof(float));
                        parameters.current_focus = current_focus->fov_tan;
                        parameters.previous_focus = previous_focus->fov_tan;
                    }
                }
                if (current->counters) {
                    CockpitMaskPairCounters& counters = *current->counters;
                    counters.eyes.fetch_add(1U, std::memory_order_relaxed);
                    if ((parameters.flags & kCockpitMaskParallaxFlag) != 0U) {
                        counters.parallax_skips.fetch_add(1U, std::memory_order_relaxed);
                    }
                    if (band) {
                        counters.focus_band_eyes.fetch_add(1U, std::memory_order_relaxed);
                    }
                    const float clamped = std::isfinite(parallax)
                        ? std::min(parallax * 100.0F, 4.0e9F)
                        : 4.0e9F;
                    const auto centipixels = static_cast<std::uint32_t>(std::max(clamped, 0.0F));
                    std::uint32_t seen = counters.parallax_max_centipixels.load(std::memory_order_relaxed);
                    while (centipixels > seen &&
                           !counters.parallax_max_centipixels.compare_exchange_weak(
                               seen, centipixels, std::memory_order_relaxed)) {
                    }
                }
            }
            // DCS Control (0035): this eye's depth: both frames' (the mask of
            // each frame bound as well) and the cockpit camera's move between
            // them, in the current camera's frame.
            Vec3 delta{};
            // Foveated layers: the depth lies on its mask view's grid, so a
            // frame whose mask is read from the focus view gives the focus
            // view's depth camera (invalid, hence no depth, where the frame
            // has the focus mask without the focus depth).
            if (depth_possible && (parameters.flags & 3U) == 3U && current_eye < 2U && previous_eye < 2U &&
                cockpit_camera_delta(
                    previous_from_focus ? previous_frame->focus_depth_views[previous_eye]
                                        : previous_frame->depth_views[previous_eye],
                    current_from_focus ? current->focus_depth_views[current_eye]
                                       : current->depth_views[current_eye],
                    delta)) {
                parameters.flags |= kCockpitMaskDepthFlags;
                if (head_mesh) { // DCS Control (0282)
                    parameters.flags |= kCockpitMaskHeadMeshFlag;
                    std::memcpy(&parameters.head_limit_bits, &kHeadMeshLimitMetres, sizeof(float));
                    pair_head_to_previous[index] = head_to_previous(previous_source.views[index], target_views[index]);
                    parameters.head_to_previous = pair_head_to_previous[index];
                }
                pair_depth_constants[index] = {delta.x, delta.y, delta.z, 1.0F};
                // The instant: the outputs' middle (3X: between its two;
                // the solution moves little with it, and each output's own
                // instant scales the move per pixel).
                float instant = 0.0F;
                const UINT outputs = std::max(synthetic_output_count(), 1U);
                for (UINT output = 0; output < outputs; ++output) {
                    instant += synthetic_output_fraction(output);
                }
                parameters.depth_delta = {delta.x, delta.y, delta.z, instant / static_cast<float>(outputs)};
                any_depth = true;
            }
            any = any || parameters.flags != 0U;
        }
        if (!any) {
            write_cockpit_mask_view(slot, false);
            return 0;
        }
        ID3D12Resource* const current_texture = current->texture.Get();
        ID3D12Resource* const previous_texture =
            previous_used ? previous_frame->texture.Get() : current_texture;
        // DCS Control (0035): with depth, both frames' depth as well, into
        // the target-view mask with depth (an eye without depth gets its mask
        // there and depth 0).
        ID3D12Resource* const current_depth = any_depth ? current->depth_texture.Get() : nullptr;
        ID3D12Resource* const previous_depth = any_depth ? previous_frame->depth_texture.Get() : nullptr;
        ID3D12Resource* const target = any_depth ? cockpit_depth_target.Get() : cockpit_mask_target.Get();
        write_cockpit_mask_block(slot, previous_texture, current_texture, previous_depth, current_depth);
        write_cockpit_mask_view(slot, true, any_depth);

        // DCS Control (0040): no barrier on the frames' masks and depth: the
        // consumer's textures, read by every eye's synthesizer, each on a
        // queue of its own under [ofxr] parallel_eye_synthesis, where two
        // queues' explicit transitions of one resource at once are undefined.
        // They rest in COMMON (made there; the copy queue's writes decay back
        // to it), are only read here, and are promoted implicitly to
        // NON_PIXEL_SHADER_RESOURCE by the first read and decay back to COMMON
        // when the work completes - what the explicit pair did, per queue.
        std::array<D3D12_RESOURCE_BARRIER, 2> before{};
        UINT before_count = 0;
        before[before_count++] = transition_barrier(
            target, D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if (any_depth) {
            before[before_count++] = transition_barrier(cockpit_depth_counters.Get(),
                D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        list->ResourceBarrier(before_count, before.data());
        ID3D12DescriptorHeap* heaps[] = {slot.descriptor_heap.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetComputeRootSignature(root_signature.Get());
        list->SetPipelineState(any_depth ? cockpit_mask_depth_pipeline.Get() : cockpit_mask_pipeline.Get());
        const D3D12_GPU_DESCRIPTOR_HANDLE block = offset_gpu_handle(
            slot.descriptor_heap->GetGPUDescriptorHandleForHeapStart(),
            kCockpitMaskBlock * kDescriptorBlockSize,
            descriptor_increment);
        list->SetComputeRootDescriptorTable(0, block);
        list->SetComputeRootDescriptorTable(
            1, offset_gpu_handle(block, kSrvDescriptorCount, descriptor_increment));
        for (UINT index = 0; index < static_cast<UINT>(target_views.size()); ++index) {
            const CockpitMaskParameters& parameters = views[index];
            if (parameters.output_width == 0 || parameters.output_height == 0) {
                continue;
            }
            // A view without a mask of its own is written all 0, so nothing
            // left over from an earlier pair stays in its slice.
            list->SetComputeRoot32BitConstants(
                2, static_cast<UINT>(sizeof(CockpitMaskParameters) / sizeof(UINT)), &parameters, 0);
            list->Dispatch(
                (parameters.output_width + 7U) / 8U, (parameters.output_height + 7U) / 8U, 1);
        }
        std::array<D3D12_RESOURCE_BARRIER, 2> after{};
        UINT after_count = 0;
        after[after_count++] = transition_barrier(
            target, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        if (any_depth) {
            after[after_count++] = transition_barrier(cockpit_depth_counters.Get(),
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        }
        list->ResourceBarrier(after_count, after.data());
        if (any_depth) {
            // DCS Control (0035): the counters (cumulative) to this slot's
            // readback region, read once the slot's work has completed.
            const UINT slot_index = static_cast<UINT>(&slot - work_slots.data());
            list->CopyBufferRegion(cockpit_depth_readback.Get(),
                static_cast<UINT64>(slot_index) * kCockpitDepthReadbackStride, cockpit_depth_counters.Get(), 0,
                kCockpitDepthCounterBytes);
            const D3D12_RESOURCE_BARRIER counters_back = transition_barrier(cockpit_depth_counters.Get(),
                D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
            list->ResourceBarrier(1, &counters_back);
            slot.depth_order = cockpit_depth_next_order++;
            slot.depth_sink = current->counters;
            slot.depth_cell_area = static_cast<std::uint64_t>(cockpit_mask_cell) * cockpit_mask_cell;
            if (current->counters) {
                current->counters->depth_pairs.fetch_add(1U, std::memory_order_relaxed);
            }
        }
        pair_mask_bound = true;
        pair_mask_previous_bound = previous_used;
        pair_depth_bound = any_depth; // DCS Control (0035)
        pair_head_mesh = any_depth && head_mesh; // DCS Control (0282)
        return kSynthesisCockpitMaskFlag |
            (cockpit_mask_cell_code << kSynthesisCockpitMaskCellShift);
    }

    // DCS Control (0035): the cockpit depth's counters of a slot whose work
    // has completed, added (as pixels) to where its pair's mask counts.
    // Cumulative on the GPU: each read is taken against the newest one read
    // before, so a slot read late adds nothing twice.
    void harvest_cockpit_depth(WorkSlot& slot) noexcept {
        if (slot.depth_order == 0 || cockpit_depth_readback == nullptr ||
            fence_status(fence.Get(), slot.fence_value) != S_OK) {
            return;
        }
        const UINT slot_index = static_cast<UINT>(&slot - work_slots.data());
        const SIZE_T begin = static_cast<SIZE_T>(slot_index) * kCockpitDepthReadbackStride;
        const D3D12_RANGE read_range{begin, begin + 4U * sizeof(std::uint32_t)};
        void* mapped = nullptr;
        if (SUCCEEDED(cockpit_depth_readback->Map(0, &read_range, &mapped)) && mapped != nullptr) {
            std::array<std::uint32_t, 4> values{};
            std::memcpy(values.data(), static_cast<const std::byte*>(mapped) + begin, sizeof(values));
            const D3D12_RANGE no_write{0, 0};
            cockpit_depth_readback->Unmap(0, &no_write);
            if (slot.depth_order > cockpit_depth_harvested_order) {
                const std::uint32_t pixels = values[0] - cockpit_depth_harvested[0];
                const std::uint32_t fallbacks = values[1] - cockpit_depth_harvested[1];
                // A region this slot's work never wrote reads as older
                // counts: nothing to add then.
                const std::uint32_t head = values[2] - cockpit_depth_harvested[2]; // DCS Control (0282)
                const std::uint32_t beyond = values[3] - cockpit_depth_harvested[3];
                if (pixels < 0x80000000U && fallbacks < 0x80000000U && head < 0x80000000U && beyond < 0x80000000U) {
                    cockpit_depth_harvested = values;
                    if (head != 0U) {
                        head_mesh_pairs_left = kHeadMeshHoldPairs;
                    }
                    cockpit_depth_harvested_order = slot.depth_order;
                    if (slot.depth_sink) {
                        slot.depth_sink->depth_pixels.fetch_add(
                            pixels * slot.depth_cell_area, std::memory_order_relaxed);
                        slot.depth_sink->depth_fallback_pixels.fetch_add(
                            fallbacks * slot.depth_cell_area, std::memory_order_relaxed);
                        slot.depth_sink->head_pixels.fetch_add( // DCS Control (0282)
                            head * slot.depth_cell_area, std::memory_order_relaxed);
                        slot.depth_sink->head_beyond_pixels.fetch_add(
                            beyond * slot.depth_cell_area, std::memory_order_relaxed);
                    }
                }
            }
        }
        slot.depth_order = 0;
        slot.depth_sink.reset();
    }

    // DCS Control (0031): after the composition: the target-view mask back
    // to COMMON, where the next pair's resample takes it from.
    void finish_cockpit_mask(ID3D12GraphicsCommandList* list) noexcept {
        if (!pair_mask_bound) {
            return;
        }
        const D3D12_RESOURCE_BARRIER barrier = transition_barrier(
            bound_cockpit_mask_target(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, // 0035
            D3D12_RESOURCE_STATE_COMMON);
        list->ResourceBarrier(1, &barrier);
    }

    // DCS Control (0036): DCS's motion vectors' own resources, with
    // dcs_motion_enabled(): the resampled motion (three slices per view: the
    // current frame's field and each output's fixed point; one texel
    // per cell x cell pixels: the cell the smallest power of two from 4 that
    // keeps it within 1024 texels, about DCS's render texel on a headset's
    // eye image), the scatter (a slice per view and output), the counters
    // (created zeroed) and their readback, one region per work slot. Where
    // they cannot be made no pair binds MVs.
    // DCS Control (0128, from 0120): tests only, XRFG_TEST_DCS_MOTION_CELL=
    // 4|8|16|32: the resampled motion's cell forced, so a small test image has
    // the cell the headset's eye image gets (8 at 5424 pixels) against its
    // MVs' texel.
    void apply_test_dcs_motion_cell() noexcept {
        std::array<char, 8> text{};
        const DWORD length = GetEnvironmentVariableA("XRFG_TEST_DCS_MOTION_CELL", text.data(),
            static_cast<DWORD>(text.size()));
        if (length == 0 || length >= text.size()) {
            return;
        }
        const int cell = std::atoi(text.data());
        for (UINT code = 0; code < 4U; ++code) {
            if (cell == int(4U << code)) {
                dcs_motion_cell = 4U << code;
                dcs_motion_cell_code = code;
            }
        }
    }

    // DCS Control (0128): with dcs_motion_focus_enabled(), the fine grid's
    // own resampled motion and scatter where the grid above is coarser (its
    // cells' index must fit the scatter's key); where they cannot be made, no
    // pair uses the focus views' MVs (the periphery's, as without the key).
    void create_dcs_motion_fine_resources(const D3D12_HEAP_PROPERTIES& heap) noexcept {
        dcs_motion_fine_ready = false;
        if (!dcs_motion_focus_enabled() || dcs_motion_target == nullptr) {
            return;
        }
        if (dcs_motion_cell == kDcsMotionFineCell) {
            dcs_motion_fine_ready = true;
            return;
        }
        const UINT width = (static_cast<UINT>(image_description.Width) + kDcsMotionFineCell - 1U) / kDcsMotionFineCell;
        const UINT height = (image_description.Height + kDcsMotionFineCell - 1U) / kDcsMotionFineCell;
        if (static_cast<UINT64>(width) * height >= kDcsMotionScatterCells) {
            return;
        }
        D3D12_RESOURCE_DESC description = texture2d_description(width, height, kDcsMotionTargetFormat,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        description.DepthOrArraySize = static_cast<UINT16>(kMaxReprojectionViews * 3U);
        D3D12_RESOURCE_DESC scatter = description;
        scatter.Format = kDcsMotionScatterFormat;
        scatter.DepthOrArraySize = static_cast<UINT16>(kMaxReprojectionViews * 2U);
        if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
                D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(dcs_motion_fine_target.GetAddressOf()))) ||
            FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &scatter,
                D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(dcs_motion_fine_scatter.GetAddressOf())))) {
            dcs_motion_fine_target.Reset();
            dcs_motion_fine_scatter.Reset();
            return;
        }
        dcs_motion_fine_target->SetName(L"OFXR DCS Motion Target (focus)");
        dcs_motion_fine_scatter->SetName(L"OFXR DCS Motion Scatter (focus)");
        dcs_motion_fine_ready = true;
    }

    [[nodiscard]] HRESULT create_dcs_motion_resources(UINT node_mask) noexcept {
        if (!dcs_motion_enabled()) {
            return S_OK;
        }
        const UINT width = static_cast<UINT>(image_description.Width);
        dcs_motion_cell = 4;
        dcs_motion_cell_code = 0;
        while ((width + dcs_motion_cell - 1U) / dcs_motion_cell > 1024U && dcs_motion_cell_code < 3U) {
            dcs_motion_cell *= 2U;
            ++dcs_motion_cell_code;
        }
        apply_test_dcs_motion_cell(); // DCS Control (0128, from 0120)
        // Tests only: the sky's MVs on (1) or off (0), and the MVs without
        // any check (XRFG_TEST_DCS_MOTION_ONLY), to measure what each gives.
        std::array<char, 4> sky{};
        const DWORD sky_length = GetEnvironmentVariableA(
            "XRFG_TEST_DCS_MOTION_SKY", sky.data(), static_cast<DWORD>(sky.size()));
        const bool sky_mvs = sky_length == 1 ? sky[0] == '1' : kDcsMotionSkyDefault;
        dcs_motion_test_bits = (sky_mvs ? kDcsMotionSkyBit : 0U) |
            (GetEnvironmentVariableW(L"XRFG_TEST_DCS_MOTION_ONLY", nullptr, 0) != 0 ? kDcsMotionOnlyBit : 0U);
        const D3D12_HEAP_PROPERTIES heap = default_heap_properties(node_mask);
        D3D12_RESOURCE_DESC description = texture2d_description(
            (width + dcs_motion_cell - 1U) / dcs_motion_cell,
            (image_description.Height + dcs_motion_cell - 1U) / dcs_motion_cell,
            kDcsMotionTargetFormat, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        description.DepthOrArraySize = static_cast<UINT16>(kMaxReprojectionViews * 3U);
        D3D12_RESOURCE_DESC scatter = description;
        scatter.Format = kDcsMotionScatterFormat;
        scatter.DepthOrArraySize = static_cast<UINT16>(kMaxReprojectionViews * 2U);
        const D3D12_RESOURCE_DESC counters =
            buffer_description(kDcsMotionCounterBytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        D3D12_HEAP_PROPERTIES readback_heap = heap;
        readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
        const D3D12_RESOURCE_DESC readback = buffer_description(
            static_cast<UINT64>(work_slots.size()) * kDcsMotionCounterBytes, D3D12_RESOURCE_FLAG_NONE);
        if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
                D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(dcs_motion_target.GetAddressOf()))) ||
            FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &scatter,
                D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(dcs_motion_scatter.GetAddressOf()))) ||
            FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &counters,
                D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(dcs_motion_counters.GetAddressOf()))) ||
            FAILED(device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &readback,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(dcs_motion_readback.GetAddressOf())))) {
            dcs_motion_target.Reset();
            dcs_motion_scatter.Reset();
            dcs_motion_counters.Reset();
            dcs_motion_readback.Reset();
            return S_OK;
        }
        dcs_motion_target->SetName(L"OFXR DCS Motion Target");
        dcs_motion_scatter->SetName(L"OFXR DCS Motion Scatter");
        dcs_motion_counters->SetName(L"OFXR DCS Motion Counters");
        create_dcs_motion_fine_resources(heap); // DCS Control (0128)
        return S_OK;
    }

    // DCS Control (0128): the fine grid's resampled motion and scatter (the
    // grid's own where that is already fine).
    [[nodiscard]] ID3D12Resource* fine_motion_target() const noexcept {
        return dcs_motion_fine_target != nullptr ? dcs_motion_fine_target.Get() : dcs_motion_target.Get();
    }
    [[nodiscard]] ID3D12Resource* fine_motion_scatter() const noexcept {
        return dcs_motion_fine_scatter != nullptr ? dcs_motion_fine_scatter.Get() : dcs_motion_scatter.Get();
    }

    // DCS Control (0128): t11 and t12 of every view block of `slot` naming
    // the fine grid's resampled motion and scatter (`fine`) or the grid's own,
    // rewritten only where the slot's blocks name the other.
    void write_dcs_motion_grid(WorkSlot& slot, bool fine) noexcept {
        if (slot.motion_views_fine == fine || dcs_motion_fine_target == nullptr) {
            return;
        }
        const D3D12_CPU_DESCRIPTOR_HANDLE start = slot.descriptor_heap->GetCPUDescriptorHandleForHeapStart();
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2DArray.MipLevels = 1;
        for (UINT block = 0; block < kMaxReprojectionViews; ++block) {
            const UINT base = block * kDescriptorBlockSize;
            view.Format = kDcsMotionTargetFormat;
            view.Texture2DArray.ArraySize = kMaxReprojectionViews * 3U;
            device->CreateShaderResourceView(fine ? fine_motion_target() : dcs_motion_target.Get(), &view,
                offset_cpu_handle(start, base + kDcsMotionSrvDescriptor, descriptor_increment));
            view.Format = kDcsMotionScatterFormat;
            view.Texture2DArray.ArraySize = kMaxReprojectionViews * 2U;
            device->CreateShaderResourceView(fine ? fine_motion_scatter() : dcs_motion_scatter.Get(), &view,
                offset_cpu_handle(start, base + kDcsMotionScatterSrvDescriptor, descriptor_increment));
        }
        slot.motion_views_fine = fine;
    }

    // DCS Control (0036): t11, t12 and u0 of every view block, written once:
    // the resampled motion, the scatter and the counters (null without
    // them; only the MV compositions read them).
    void write_dcs_motion_views(WorkSlot& slot) noexcept {
        const bool made = dcs_motion_target != nullptr && dcs_motion_scatter != nullptr &&
            dcs_motion_counters != nullptr;
        const D3D12_CPU_DESCRIPTOR_HANDLE start = slot.descriptor_heap->GetCPUDescriptorHandleForHeapStart();
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2DArray.MipLevels = 1;
        for (UINT block = 0; block < kMaxReprojectionViews; ++block) {
            const UINT base = block * kDescriptorBlockSize;
            view.Format = kDcsMotionTargetFormat;
            view.Texture2DArray.ArraySize = kMaxReprojectionViews * 3U;
            device->CreateShaderResourceView(made ? dcs_motion_target.Get() : nullptr, &view,
                offset_cpu_handle(start, base + kDcsMotionSrvDescriptor, descriptor_increment));
            view.Format = kDcsMotionScatterFormat;
            view.Texture2DArray.ArraySize = kMaxReprojectionViews * 2U;
            device->CreateShaderResourceView(made ? dcs_motion_scatter.Get() : nullptr, &view,
                offset_cpu_handle(start, base + kDcsMotionScatterSrvDescriptor, descriptor_increment));
            if (made) {
                D3D12_UNORDERED_ACCESS_VIEW_DESC counters{};
                counters.Format = DXGI_FORMAT_R32_TYPELESS;
                counters.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
                counters.Buffer.NumElements = kDcsMotionCounterBytes / 4U;
                counters.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
                device->CreateUnorderedAccessView(dcs_motion_counters.Get(), nullptr, &counters,
                    offset_cpu_handle(start, base + kSrvDescriptorCount, descriptor_increment));
            }
        }
        slot.motion_views_fine = false; // DCS Control (0128)
    }

    // HUD fix. t13 of every view block, and the passes' own u0-u2 at the end
    // of the slot's heap: the still mask, or nulls without one.
    [[nodiscard]] UINT still_mask_uav_base() const noexcept {
        return kDescriptorCount + (dcs_motion_enabled() ? 2U * kDescriptorBlockSize : 0U);
    }
    void write_still_mask_views(WorkSlot& slot) noexcept {
        const UINT slices = kStillMaskSlicesPerView * (still_mask != nullptr ? still_mask_parts->views : 1U);
        const D3D12_CPU_DESCRIPTOR_HANDLE start = slot.descriptor_heap->GetCPUDescriptorHandleForHeapStart();
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = kStillMaskFormat;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2DArray.MipLevels = kStillMaskMips;
        view.Texture2DArray.ArraySize = slices;
        for (UINT block = 0; block < kMaxReprojectionViews; ++block) {
            device->CreateShaderResourceView(still_mask.Get(), &view,
                offset_cpu_handle(start, block * kDescriptorBlockSize + kStillMaskSrvDescriptor, descriptor_increment));
        }
        D3D12_UNORDERED_ACCESS_VIEW_DESC target{};
        target.Format = kStillMaskFormat;
        target.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
        target.Texture2DArray.ArraySize = slices;
        for (UINT index = 0; index < kUavDescriptorCount; ++index) {
            target.Texture2DArray.MipSlice = kStillMaskUavMips[index];
            device->CreateUnorderedAccessView(still_mask.Get(), nullptr, &target,
                offset_cpu_handle(start, still_mask_uav_base() + index, descriptor_increment));
        }
        slot.still_mask_views = still_mask.Get();
    }

    // HUD fix: the still mask's texture and passes. False until they are made,
    // and for good (until a rebuild) where this device cannot.
    [[nodiscard]] bool ensure_still_mask(UINT views) noexcept {
        if (still_mask_parts == nullptr) {
            try {
                auto parts = std::make_shared<StillMaskParts>();
                parts->device = device;
                parts->root = root_signature;
                parts->views = views;
                const UINT node_mask = queue->GetDesc().NodeMask;
                // Whole coarse tiles, so that every mip has all of its texels.
                const auto padded = [](UINT size) {
                    return ((size + 1U) / 2U + kStillMaskCoarse - 1U) / kStillMaskCoarse * kStillMaskCoarse;
                };
                D3D12_RESOURCE_DESC description = texture2d_description(
                    padded(static_cast<UINT>(image_description.Width)), padded(image_description.Height),
                    kStillMaskFormat, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
                description.DepthOrArraySize = static_cast<UINT16>(kStillMaskSlicesPerView * views);
                description.MipLevels = static_cast<UINT16>(kStillMaskMips);
                const UINT64 readback_bytes = description.Width / kStillMaskCoarse >= kStillMaskGlobalTexels
                    ? static_cast<UINT64>(work_slots.size()) * kMaxReprojectionViews * kStillMaskReadbackBytes : 0U;
                hud_fix_threads.emplace_back([parts, description, node_mask, readback_bytes] {
                    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                    parts->result = make_still_mask_parts(*parts, description, node_mask, readback_bytes);
                    parts->state.store(SUCCEEDED(parts->result) ? 1U : 2U, std::memory_order_release);
                });
                still_mask_parts = std::move(parts);
            } catch (...) {
            }
            return false; // no thread: tried again by the next pair
        }
        const std::uint8_t state = still_mask_parts->state.load(std::memory_order_acquire);
        if (state == 0U) return false;
        if (!still_mask_settled) {
            still_mask_settled = true;
            if (state == 1U) still_mask = still_mask_parts->mask;
            HudFixReport& report = hud_fix_report();
            if (state != 1U) report.error.store(still_mask_parts->result, std::memory_order_relaxed);
            (state == 1U ? report.made : report.failed).fetch_add(1, std::memory_order_release);
            // live_settings result=1278.
            bridge_flight_logger().event(BridgeFlightOperation::live_settings, 1278, state == 1U ? 1U : 0U,
                state == 1U ? (((image_description.Width + 1U) / 2U) << 32U) | ((image_description.Height + 1U) / 2U)
                            : static_cast<std::uint64_t>(static_cast<std::uint32_t>(still_mask_parts->result)),
                views);
        }
        return state == 1U && views <= still_mask_parts->views;
    }
    [[nodiscard]] static HRESULT make_still_mask_parts(
        StillMaskParts& parts, const D3D12_RESOURCE_DESC& description, UINT node_mask, UINT64 readback_bytes) noexcept {
        // The passes read R8_UINT through a typed UAV.
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{};
        support.Format = kStillMaskFormat;
        HRESULT result = parts.device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support));
        if (FAILED(result)) return result;
        if ((support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW) == 0 ||
            (support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD) == 0 ||
            (support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) == 0) {
            return DXGI_ERROR_UNSUPPORTED;
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
        compute.pRootSignature = parts.root.Get();
        compute.NodeMask = node_mask;
        const std::array<D3D12_SHADER_BYTECODE, 4> shaders{{
            {g_xrfg_still_mask_build_shader, sizeof(g_xrfg_still_mask_build_shader)},
            {g_xrfg_still_mask_dilate_shader, sizeof(g_xrfg_still_mask_dilate_shader)},
            {g_xrfg_still_mask_coarse_shader, sizeof(g_xrfg_still_mask_coarse_shader)},
            {g_xrfg_still_mask_reduce_shader, sizeof(g_xrfg_still_mask_reduce_shader)},
        }};
        for (std::size_t pass = 0; pass < shaders.size(); ++pass) {
            compute.CS = shaders[pass];
            result = parts.device->CreateComputePipelineState(
                &compute, IID_PPV_ARGS(parts.passes[pass].GetAddressOf()));
            if (FAILED(result)) return result;
        }
        const D3D12_HEAP_PROPERTIES heap = default_heap_properties(node_mask);
        result = parts.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
            D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(parts.mask.GetAddressOf()));
        if (FAILED(result)) return result;
        parts.mask->SetName(L"OFXR Still Mask");
        if (readback_bytes != 0U) {
            // Without it the fix works the same, only unreported.
            D3D12_HEAP_PROPERTIES readback_heap = heap;
            readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
            const D3D12_RESOURCE_DESC readback = buffer_description(readback_bytes, D3D12_RESOURCE_FLAG_NONE);
            if (SUCCEEDED(parts.device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &readback,
                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(parts.readback.GetAddressOf())))) {
                parts.readback->SetName(L"OFXR Still Mask Readback");
            }
        }
        return result;
    }

    // HUD fix: the still mask of this pair (frame_synthesis.hlsl,
    // BuildStillMask), on `list` after the MVs' resample and before the
    // compositions, which then find it at t13 (pair_still_bound). The flow
    // must be readable by a compute shader (still_mask_flow_state). `drawn`:
    // the pair's constants, with its camera mappings.
    void record_still_mask(ID3D12GraphicsCommandList* list, WorkSlot& slot, const SynthesisParameters& drawn,
        std::uint64_t previous_serial, std::span<const D3D12ReprojectionView> target_views) noexcept {
        pair_still_bound = false;
        if (!hud_fix_enabled() || target_views.empty() || target_views.size() > kMaxReprojectionViews ||
            !ensure_still_mask(static_cast<UINT>(target_views.size()))) {
            return;
        }
        if (slot.still_mask_views != still_mask.Get()) write_still_mask_views(slot);
        dred_marker(list, "OFXR still mask");
        const D3D12_RESOURCE_BARRIER writable = transition_barrier(
            still_mask.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list->ResourceBarrier(1, &writable);
        ID3D12DescriptorHeap* heaps[] = {slot.descriptor_heap.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetComputeRootSignature(root_signature.Get());
        const D3D12_GPU_DESCRIPTOR_HANDLE start = slot.descriptor_heap->GetGPUDescriptorHandleForHeapStart();
        list->SetComputeRootDescriptorTable(1, offset_gpu_handle(start, still_mask_uav_base(), descriptor_increment));
        const UINT ages = still_mask_parity |
            (still_mask_serial != 0 && still_mask_serial == previous_serial ? kStillMaskAgedBit : 0U);
        const UINT width = (static_cast<UINT>(image_description.Width) + 1U) / 2U;
        const UINT height = (image_description.Height + 1U) / 2U;
        const auto dispatch = [&](ID3D12PipelineState* pipeline, UINT columns, UINT rows) {
            list->SetPipelineState(pipeline);
            for (UINT view_index = 0; view_index < static_cast<UINT>(target_views.size()); ++view_index) {
                SynthesisParameters parameters = drawn;
                parameters.slice = resolved_array_slice(target_views[view_index], view_index, target_views.size(),
                    image_description.DepthOrArraySize);
                parameters.view_index = view_index;
                parameters.use_game_motion = 0U;
                apply_dcs_motion(parameters, view_index, 0U);
                // The bit the edges are encoded by (still_encoded), whether or
                // not a quality option is on.
                parameters.use_game_motion |= srgb_view_format(view_format) ? kQualityLinearInputBit : 0U;
                parameters.game_motion_padding = ages;
                list->SetComputeRootDescriptorTable(0,
                    offset_gpu_handle(start, parameters.slice * kDescriptorBlockSize, descriptor_increment));
                list->SetComputeRoot32BitConstants(2, kSynthesisConstantCount, &parameters, 0);
                list->Dispatch((columns + 7U) / 8U, (rows + 7U) / 8U, 1);
            }
        };
        const D3D12_RESOURCE_BARRIER written = uav_barrier(still_mask.Get());
        dispatch(still_mask_parts->passes[0].Get(), width, height);
        list->ResourceBarrier(1, &written);
        dispatch(still_mask_parts->passes[1].Get(), width, height);
        list->ResourceBarrier(1, &written);
        dispatch(still_mask_parts->passes[2].Get(), (width + kStillMaskCoarse - 1U) / kStillMaskCoarse,
            (height + kStillMaskCoarse - 1U) / kStillMaskCoarse);
        list->ResourceBarrier(1, &written);
        dispatch(still_mask_parts->passes[3].Get(), 1U, 1U);
        const D3D12_RESOURCE_BARRIER readable = transition_barrier(
            still_mask.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, kStillMaskReadState);
        list->ResourceBarrier(1, &readable);
        read_back_still_mask(list, slot, static_cast<UINT>(target_views.size()));
        hud_fix_report().pairs.fetch_add(1, std::memory_order_relaxed);
        still_mask_parity ^= kStillMaskParityBit;
        pair_still_bound = true;
        pair_still_built = true;
    }

    // HUD fix: each view's global bits and how many of its tiles hold
    // something, for the frame generation log. Read when the slot is taken again, so nothing
    // ever waits for them.
    void read_back_still_mask(ID3D12GraphicsCommandList* list, WorkSlot& slot, UINT views) noexcept {
        slot.still_mask_read = 0;
        if (still_mask_parts->readback == nullptr) return;
        const UINT64 slot_index = static_cast<UINT64>(&slot - work_slots.data());
        for (UINT view = 0; view < views; ++view) {
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = still_mask.Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            source.SubresourceIndex = kStillMaskMips - 1U +
                (view * kStillMaskSlicesPerView + kStillMaskGlobalSlice) * kStillMaskMips;
            D3D12_TEXTURE_COPY_LOCATION target{};
            target.pResource = still_mask_parts->readback.Get();
            target.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            target.PlacedFootprint.Offset = (slot_index * kMaxReprojectionViews + view) * kStillMaskReadbackBytes;
            target.PlacedFootprint.Footprint = {
                kStillMaskFormat, kStillMaskGlobalTexels, 1U, 1U, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT};
            const D3D12_BOX texels{0U, 0U, 0U, kStillMaskGlobalTexels, 1U, 1U};
            list->CopyTextureRegion(&target, 0U, 0U, 0U, &source, &texels);
        }
        slot.still_mask_read = views;
    }
    void harvest_still_mask(WorkSlot& slot) noexcept {
        if (slot.still_mask_read == 0U || still_mask_parts == nullptr || still_mask_parts->readback == nullptr ||
            fence_status(fence.Get(), slot.fence_value) != S_OK) {
            return;
        }
        const SIZE_T begin = static_cast<SIZE_T>(&slot - work_slots.data()) *
            kMaxReprojectionViews * kStillMaskReadbackBytes;
        const D3D12_RANGE read_range{begin, begin + static_cast<SIZE_T>(slot.still_mask_read) * kStillMaskReadbackBytes};
        void* mapped = nullptr;
        if (SUCCEEDED(still_mask_parts->readback->Map(0, &read_range, &mapped)) && mapped != nullptr) {
            for (UINT view = 0; view < slot.still_mask_read; ++view) {
                std::array<std::uint8_t, kStillMaskGlobalTexels> texels{};
                std::memcpy(texels.data(), static_cast<const std::byte*>(mapped) + begin +
                    static_cast<SIZE_T>(view) * kStillMaskReadbackBytes, texels.size());
                hud_fix_report().looked(static_cast<std::uint32_t>(image_description.Width), image_description.Height,
                    texels[0], texels[1] | (static_cast<std::uint32_t>(texels[2]) << 8U));
            }
            const D3D12_RANGE no_write{0, 0};
            still_mask_parts->readback->Unmap(0, &no_write);
        }
        slot.still_mask_read = 0;
    }

    // HUD fix: after the pair's last composition.
    void finish_still_mask(ID3D12GraphicsCommandList* list) noexcept {
        if (!pair_still_bound) return;
        const D3D12_RESOURCE_BARRIER done = transition_barrier(
            still_mask.Get(), kStillMaskReadState, D3D12_RESOURCE_STATE_COMMON);
        list->ResourceBarrier(1, &done);
        pair_still_bound = false;
    }

    // DCS Control (0036): records the resample and the scatter of the
    // current frame's MVs into the target views, on `list` after the cockpit
    // mask's resample, for a pair that bound a mask whose current frame
    // carries MVs pointing at the previous capture (its display time), where
    // the composition about to draw has its MV counterpart; sets
    // pair_motion_bound and each view's UseGameMotion bits.
    void record_dcs_motion(
        ID3D12GraphicsCommandList* list,
        WorkSlot& slot,
        const RollingSource& previous_source,
        std::span<const D3D12ReprojectionView> target_views) noexcept {
        pair_motion_bound = false;
        pair_motion_bits = {};
        // DCS Control (0129): the diagnosis dump's session, and the pair's
        // line at every exit below (nothing without the dev trigger).
        fg_diag_begin_pair(slot);
        struct FgDiagLineAtExit {
            Impl* self;
            ~FgDiagLineAtExit() { self->fg_diag_line(); }
        } fg_diag_line_at_exit{this};
        D3D12CockpitMaskFrame* const current = pair_mask_current.get();
        D3D12CockpitMaskFrame* const previous_frame = pair_mask_previous.get();
        ID3D12PipelineState* const plain = nvidia_options.bidirectional
            ? nvidia_bidirectional_graphics_pipeline.Get()
            : nvidia_graphics_pipeline.Get();
        if (!dcs_motion_enabled() || !pair_mask_bound || current == nullptr || !current->motion ||
            current->motion_texture == nullptr || dcs_motion_target == nullptr ||
            dcs_motion_resample_pipeline == nullptr || dcs_motion_scatter_pipeline == nullptr ||
            motion_pipeline(plain, pair_depth_bound) == nullptr) {
            fg_diag_note = !pair_mask_bound ? "no mask" : (current == nullptr || !current->motion ||
                current->motion_texture == nullptr) ? "no MVs in the frame" : "MV path not made";
            return;
        }
        // The MVs point at the frame DCS drew before this one: only a pair
        // whose previous capture is that frame may use them.
        if (previous_frame == nullptr || previous_frame == current ||
            previous_frame->display_time != current->motion_previous_display_time) {
            if (current->counters) {
                current->counters->motion_previous_mismatch.fetch_add(1U, std::memory_order_relaxed);
            }
            fg_diag_note = "previous capture is not the MVs' previous frame";
            return;
        }
        // Backing off (the MVs fell back too often lately): the flow alone.
        // DCS Control (0040): decided once per pair for every eye (the
        // consumer's DcsMotionBackoff), so the eyes never compose apart.
        if (current->counters && current->counters->motion_backoff.backing_off(current->display_time)) {
            current->counters->motion_backoff_pairs.fetch_add(1U, std::memory_order_relaxed);
            fg_diag_note = "backoff";
            return;
        }
        const UINT outputs = std::clamp(synthetic_output_count(), 1U, 2U);
        std::array<DcsMotionParameters, kMaxReprojectionViews> views{};
        bool any = false;
        const UINT width = static_cast<UINT>(image_description.Width);
        // DCS Control (0128): the fine grid for the whole pair where the
        // current frame has a focus view's MVs for an eye a target view uses
        // (one grid per pair: the view blocks share t11 / t12).
        bool fine = false;
        // DCS Control (0130): review HIGH-1. With eye-tracked Quad Views the
        // focus projection moves with the gaze, and DCS's MVs of a focus view
        // may carry the change of that view's projection. An eye's focus MVs
        // are used only where the previous frame has the same eye's focus
        // record too and the tangents moved by at most
        // kDcsMotionFocusMaxMoveTexels (the DLSS jitter moves them every
        // frame; the MVs then match the current tangents at both ends, gate
        // P1 live). Otherwise that eye's focus region takes the periphery's
        // MVs, as without the key.
        std::array<bool, 2> focus_usable{};
        bool focus_moved = false;
        if (dcs_motion_focus_enabled() && dcs_motion_fine_ready) {
            for (UINT eye = 0; eye < 2U; ++eye) {
                const D3D12DcsMotionView& now = current->motion_focus_views[eye];
                const D3D12DcsMotionView& before = previous_frame->motion_focus_views[eye];
                if (!now.valid) {
                    continue;
                }
                bool still = before.valid && now.width > 0U && now.height > 0U;
                const float span_x = now.fov_tan[1] - now.fov_tan[0];
                const float span_y = now.fov_tan[2] - now.fov_tan[3];
                for (int edge = 0; edge < 4 && still; ++edge) {
                    const float texels = edge < 2 ? float(now.width) / std::max(span_x, 1.0e-6F)
                                                  : float(now.height) / std::max(span_y, 1.0e-6F);
                    const float moved = std::abs(now.fov_tan[edge] - before.fov_tan[edge]) * texels;
                    still = std::isfinite(moved) && moved <= kDcsMotionFocusMaxMoveTexels;
                }
                focus_usable[eye] = still;
                focus_moved = focus_moved || !still;
            }
            for (UINT index = 0; index < static_cast<UINT>(target_views.size()) && index < kMaxReprojectionViews;
                 ++index) {
                const UINT eye = cockpit_mask_eye(target_views[index], index);
                fine = fine || (eye < 2U && focus_usable[eye]);
            }
        }
        if (focus_moved && current->counters) {
            current->counters->motion_focus_moved.fetch_add(1U, std::memory_order_relaxed);
        }
        // DCS Control (0130): dcs_motion_cover in the resample.
        const bool cover = (quality_bits() & kQualityCoverBit) != 0U;
        const UINT grid_cell = fine ? kDcsMotionFineCell : dcs_motion_cell;
        bool any_depth = false;
        for (UINT index = 0; index < static_cast<UINT>(target_views.size()) && index < kMaxReprojectionViews;
             ++index) {
            const UINT eye = cockpit_mask_eye(target_views[index], index);
            const bool with_focus = fine && eye < 2U && focus_usable[eye]; // DCS Control (0130)
            if (eye >= 2U || (!current->motion_views[eye].valid && !with_focus)) {
                continue;
            }
            const D3D12DcsMotionView& motion = current->motion_views[eye];
            const CameraMapping mapping = make_camera_mapping(
                previous_source.views[index], target_views[index], width, image_description.Height);
            DcsMotionParameters& parameters = views[index];
            parameters.cell = grid_cell;
            parameters.slice = index;
            parameters.output_width =
                (static_cast<UINT>(mapping.target_rect[2]) + grid_cell - 1U) / grid_cell;
            parameters.output_height =
                (static_cast<UINT>(mapping.target_rect[3]) + grid_cell - 1U) / grid_cell;
            parameters.flags = (current->motion_class && current->motion_class_texture != nullptr ? 1U : 0U) |
                (motion.no_stencil ? 2U : 0U) | (cover ? kDcsMotionCoverFlag : 0U); // DCS Control (0130)
            // DCS Control (0128): the fine grid's periphery cells, and the
            // focus view's MVs (and depth) of this eye where the frame has them.
            if (fine) {
                parameters.focus_flags = kDcsMotionFocusFineGrid;
                parameters.periphery_cell = dcs_motion_cell;
                if (with_focus) {
                    const D3D12DcsMotionView& focus = current->motion_focus_views[eye];
                    const bool depth = focus.depth && current->motion_depth && current->motion_depth_texture != nullptr;
                    parameters.focus_flags |= kDcsMotionFocusBound | (focus.no_stencil ? kDcsMotionFocusNoStencil : 0U) |
                        (depth ? kDcsMotionFocusDepth : 0U);
                    parameters.focus_rect = {float(focus.x), float(focus.y), float(focus.width), float(focus.height)};
                    parameters.focus_fov = focus.fov_tan;
                    parameters.focus_offset = {focus.offset_px[0], focus.offset_px[1]};
                    any_depth = any_depth || depth;
                }
            }
            parameters.outputs = outputs;
            parameters.fraction0 = synthetic_output_fraction(0);
            parameters.fraction1 = outputs > 1U ? synthetic_output_fraction(1) : parameters.fraction0;
            parameters.target_rect = mapping.target_rect;
            parameters.target_tangents = mapping.target_tangents;
            parameters.target_to_previous = mapping.target_to_source_rotation;
            parameters.source_rect = {float(motion.x), float(motion.y), float(motion.width), float(motion.height)};
            parameters.source_fov = motion.fov_tan;
            parameters.offset = {motion.offset_px[0], motion.offset_px[1], 0.0F, 0.0F};
            if (parameters.output_width == 0 || parameters.output_height == 0) {
                continue;
            }
            pair_motion_bits[index] = kDcsMotionBoundBit | dcs_motion_test_bits |
                ((fine ? 0U : dcs_motion_cell_code) << kDcsMotionCellShift) |
                // DCS Control (0128): the fine grid, and the periphery's cell.
                (fine ? kDcsMotionFineBit | (dcs_motion_cell_code << kDcsMotionReachCellShift) : 0U);
            any = true;
        }
        if (!any) {
            pair_motion_bits = {};
            fg_diag_note = "no view with MVs";
            return;
        }
        // DCS Control (0128): the grid the pair resamples into, named by the
        // slot's view blocks too.
        pair_motion_target = fine ? fine_motion_target() : dcs_motion_target.Get();
        pair_motion_scatter = fine ? fine_motion_scatter() : dcs_motion_scatter.Get();
        // DCS Control (0129): whether the diagnosis dump records this pair.
        fg_diag_prepare(slot, *current, *previous_frame, views, target_views, outputs);
        write_dcs_motion_grid(slot, fine);
        ID3D12Resource* const depth_plane = any_depth ? current->motion_depth_texture.Get() : nullptr;
        ID3D12Resource* const source = current->motion_texture.Get();
        ID3D12Resource* const classes = (views[0].flags & 1U) != 0U || (views[1].flags & 1U) != 0U
            ? current->motion_class_texture.Get()
            : nullptr;
        // The block: t0 the MVs, t1 the classes, t2 the resampled motion;
        // u0 the resampled motion, u1 the scatter; typed nulls besides.
        const D3D12_CPU_DESCRIPTOR_HANDLE start = slot.descriptor_heap->GetCPUDescriptorHandleForHeapStart();
        const UINT base = kDcsMotionBlock * kDescriptorBlockSize;
        for (UINT index = 0; index < kSrvDescriptorCount; ++index) {
            D3D12_SHADER_RESOURCE_VIEW_DESC view{};
            view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            view.Texture2D.MipLevels = 1;
            view.Format = DXGI_FORMAT_R8_UNORM;
            ID3D12Resource* resource = nullptr;
            if (index == 0) {
                resource = source;
                view.Format = DXGI_FORMAT_R16G16_FLOAT;
            } else if (index == 1) {
                resource = classes;
                view.Format = DXGI_FORMAT_R8_UINT;
            } else if (index == 2) {
                resource = pair_motion_target;
                view.Format = kDcsMotionTargetFormat;
                view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
                view.Texture2DArray.MipLevels = 1;
                view.Texture2DArray.ArraySize = kMaxReprojectionViews * 3U;
            } else if (index == kDcsMotionDepthSrvIndex && depth_plane != nullptr) {
                // DCS Control (0128): the focus views' depth plane (t3).
                resource = depth_plane;
                view.Format = DXGI_FORMAT_R16_FLOAT;
            }
            device->CreateShaderResourceView(resource, &view, offset_cpu_handle(start, base + index, descriptor_increment));
        }
        D3D12_UNORDERED_ACCESS_VIEW_DESC target{};
        target.Format = kDcsMotionTargetFormat;
        target.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
        target.Texture2DArray.ArraySize = kMaxReprojectionViews * 3U;
        device->CreateUnorderedAccessView(pair_motion_target, nullptr, &target,
            offset_cpu_handle(start, base + kSrvDescriptorCount, descriptor_increment));
        target.Format = kDcsMotionScatterFormat;
        target.Texture2DArray.ArraySize = kMaxReprojectionViews * 2U;
        device->CreateUnorderedAccessView(pair_motion_scatter, nullptr, &target,
            offset_cpu_handle(start, base + kSrvDescriptorCount + 1U, descriptor_increment));
        D3D12_UNORDERED_ACCESS_VIEW_DESC null_target{};
        null_target.Format = DXGI_FORMAT_R8_UNORM;
        null_target.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        device->CreateUnorderedAccessView(nullptr, nullptr, &null_target,
            offset_cpu_handle(start, base + kSrvDescriptorCount + 2U, descriptor_increment));

        // DCS Control (0040): none on the frame's MV and class copies (the
        // consumer's, read by every eye's queue): promoted from COMMON by the
        // read and decayed back, as the masks' (record_cockpit_mask).
        std::array<D3D12_RESOURCE_BARRIER, 2> before{};
        UINT before_count = 0;
        before[before_count++] = transition_barrier(
            pair_motion_target, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        before[before_count++] = transition_barrier(
            pair_motion_scatter, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list->ResourceBarrier(before_count, before.data());
        ID3D12DescriptorHeap* heaps[] = {slot.descriptor_heap.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetComputeRootSignature(root_signature.Get());
        const D3D12_GPU_DESCRIPTOR_HANDLE block = offset_gpu_handle(
            slot.descriptor_heap->GetGPUDescriptorHandleForHeapStart(), base, descriptor_increment);
        list->SetComputeRootDescriptorTable(0, block);
        list->SetComputeRootDescriptorTable(1, offset_gpu_handle(block, kSrvDescriptorCount, descriptor_increment));
        list->SetPipelineState(dcs_motion_resample_pipeline.Get());
        for (UINT index = 0; index < kMaxReprojectionViews; ++index) {
            if (pair_motion_bits[index] == 0U) {
                continue;
            }
            list->SetComputeRoot32BitConstants(
                2, static_cast<UINT>(sizeof(DcsMotionParameters) / sizeof(UINT)), &views[index], 0);
            list->Dispatch((views[index].output_width + 7U) / 8U, (views[index].output_height + 7U) / 8U, 1);
        }
        // The resampled motion is read by the scatter, the scatter cleared.
        const std::array<D3D12_RESOURCE_BARRIER, 2> resampled{
            transition_barrier(pair_motion_target, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, kShaderReadState),
            uav_barrier(pair_motion_scatter),
        };
        list->ResourceBarrier(static_cast<UINT>(resampled.size()), resampled.data());
        list->SetPipelineState(dcs_motion_scatter_pipeline.Get());
        for (UINT index = 0; index < kMaxReprojectionViews; ++index) {
            if (pair_motion_bits[index] == 0U) {
                continue;
            }
            list->SetComputeRoot32BitConstants(
                2, static_cast<UINT>(sizeof(DcsMotionParameters) / sizeof(UINT)), &views[index], 0);
            list->Dispatch((views[index].output_width + 7U) / 8U, (views[index].output_height + 7U) / 8U, 1);
        }
        // DCS Control (0130): dcs_motion_cover's reach flag, on the scatter's
        // final keys (every InterlockedMax done first).
        if (cover && dcs_motion_near_pipeline != nullptr) {
            const D3D12_RESOURCE_BARRIER scattered = uav_barrier(pair_motion_scatter);
            list->ResourceBarrier(1, &scattered);
            list->SetPipelineState(dcs_motion_near_pipeline.Get());
            for (UINT index = 0; index < kMaxReprojectionViews; ++index) {
                if (pair_motion_bits[index] == 0U) {
                    continue;
                }
                list->SetComputeRoot32BitConstants(
                    2, static_cast<UINT>(sizeof(DcsMotionParameters) / sizeof(UINT)), &views[index], 0);
                list->Dispatch((views[index].output_width + 7U) / 8U, (views[index].output_height + 7U) / 8U, 1);
            }
        }
        std::array<D3D12_RESOURCE_BARRIER, 2> after{};
        UINT after_count = 0;
        after[after_count++] = transition_barrier(
            pair_motion_scatter, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        after[after_count++] = transition_barrier(
            dcs_motion_counters.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list->ResourceBarrier(after_count, after.data());
        fg_diag_record_header(list); // DCS Control (0129)
        pair_motion_views = views; // DCS Control (0210)
        pair_motion_bound = true;
        if (current->counters) {
            current->counters->motion_pairs.fetch_add(1U, std::memory_order_relaxed);
        }
        slot.motion_sink = current->counters;
        slot.motion_pair = current->display_time; // DCS Control (0040)
    }

    // DCS Control (0210): a third output (free cadence's slots: a pair of
    // three whose current output is a synthetic). The resample keeps two
    // outputs' instants (slices +1 and +2 of each view), so once outputs 0 and
    // 1 are composed it runs again for this output's instant into output 0's
    // slice (and the scatter's), which the output then reads (output bit 0).
    // The same dispatches as record_dcs_motion's, the counters untouched.
    // Leaves the compute pipeline set: the caller sets its composition's.
    void resample_dcs_motion_output(ID3D12GraphicsCommandList* list, WorkSlot& slot, float fraction) noexcept {
        if (!pair_motion_bound) {
            return;
        }
        std::array<DcsMotionParameters, kMaxReprojectionViews> views = pair_motion_views;
        for (DcsMotionParameters& view : views) {
            view.outputs = 1U;
            view.fraction0 = fraction;
            view.fraction1 = fraction;
        }
        const std::array<D3D12_RESOURCE_BARRIER, 2> before{
            transition_barrier(pair_motion_target, kShaderReadState, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
            transition_barrier(
                pair_motion_scatter, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
        };
        list->ResourceBarrier(static_cast<UINT>(before.size()), before.data());
        ID3D12DescriptorHeap* heaps[] = {slot.descriptor_heap.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetComputeRootSignature(root_signature.Get());
        const UINT base = kDcsMotionBlock * kDescriptorBlockSize;
        const D3D12_GPU_DESCRIPTOR_HANDLE block = offset_gpu_handle(
            slot.descriptor_heap->GetGPUDescriptorHandleForHeapStart(), base, descriptor_increment);
        list->SetComputeRootDescriptorTable(0, block);
        list->SetComputeRootDescriptorTable(1, offset_gpu_handle(block, kSrvDescriptorCount, descriptor_increment));
        const auto dispatch_views = [&]() {
            for (UINT index = 0; index < kMaxReprojectionViews; ++index) {
                if (pair_motion_bits[index] == 0U) {
                    continue;
                }
                list->SetComputeRoot32BitConstants(
                    2, static_cast<UINT>(sizeof(DcsMotionParameters) / sizeof(UINT)), &views[index], 0);
                list->Dispatch((views[index].output_width + 7U) / 8U, (views[index].output_height + 7U) / 8U, 1);
            }
        };
        list->SetPipelineState(dcs_motion_resample_pipeline.Get());
        dispatch_views();
        const std::array<D3D12_RESOURCE_BARRIER, 2> resampled{
            transition_barrier(pair_motion_target, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, kShaderReadState),
            uav_barrier(pair_motion_scatter),
        };
        list->ResourceBarrier(static_cast<UINT>(resampled.size()), resampled.data());
        list->SetPipelineState(dcs_motion_scatter_pipeline.Get());
        dispatch_views();
        if ((quality_bits() & kQualityCoverBit) != 0U && dcs_motion_near_pipeline != nullptr) {
            const D3D12_RESOURCE_BARRIER scattered = uav_barrier(pair_motion_scatter);
            list->ResourceBarrier(1, &scattered);
            list->SetPipelineState(dcs_motion_near_pipeline.Get());
            dispatch_views();
        }
        const D3D12_RESOURCE_BARRIER after = transition_barrier(
            pair_motion_scatter, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        list->ResourceBarrier(1, &after);
    }

    // DCS Control (0036): after the composition: the MVs' targets back to
    // COMMON, and the counters (cumulative) to this slot's readback region,
    // read once the slot's work has completed.
    void finish_dcs_motion(ID3D12GraphicsCommandList* list, WorkSlot& slot) noexcept {
        if (!pair_motion_bound) {
            return;
        }
        fg_diag_record_copies(list, slot); // DCS Control (0129)
        const std::array<D3D12_RESOURCE_BARRIER, 3> barriers{
            transition_barrier(pair_motion_target, kShaderReadState, D3D12_RESOURCE_STATE_COMMON),
            transition_barrier(
                pair_motion_scatter, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON),
            transition_barrier(
                dcs_motion_counters.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE),
        };
        list->ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());
        const UINT slot_index = static_cast<UINT>(&slot - work_slots.data());
        list->CopyBufferRegion(dcs_motion_readback.Get(), static_cast<UINT64>(slot_index) * kDcsMotionCounterBytes,
            dcs_motion_counters.Get(), 0, kDcsMotionCounterBytes);
        const D3D12_RESOURCE_BARRIER back = transition_barrier(
            dcs_motion_counters.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
        list->ResourceBarrier(1, &back);
        slot.motion_order = dcs_motion_next_order++;
        pair_motion_bound = false;
    }

    // DCS Control (0036): the MVs' counters of a slot whose work has
    // completed, added (as pixels) to where its pair's mask counts, as the
    // cockpit depth's.
    void harvest_dcs_motion(WorkSlot& slot) noexcept {
        if (slot.motion_order == 0 || dcs_motion_readback == nullptr ||
            fence_status(fence.Get(), slot.fence_value) != S_OK) {
            return;
        }
        // DCS Control (0129): a diagnosis dump of this slot's pair, complete.
        if (slot.fg_diag_entry != 0U) {
            FgDiagJob job;
            job.entry = slot.fg_diag_entry - 1U;
            slot.fg_diag_entry = 0;
            fg_diag_queue(std::move(job));
        }
        const UINT slot_index = static_cast<UINT>(&slot - work_slots.data());
        const SIZE_T begin = static_cast<SIZE_T>(slot_index) * kDcsMotionCounterBytes;
        const D3D12_RANGE read_range{begin, begin + kDcsMotionCounterBytes};
        void* mapped = nullptr;
        if (SUCCEEDED(dcs_motion_readback->Map(0, &read_range, &mapped)) && mapped != nullptr) {
            std::array<std::uint32_t, kDcsMotionCounterBuckets * 2U> words{};
            std::memcpy(words.data(), static_cast<const std::byte*>(mapped) + begin, sizeof(words));
            const D3D12_RANGE no_write{0, 0};
            dcs_motion_readback->Unmap(0, &no_write);
            std::array<std::uint32_t, 2> values{};
            for (UINT bucket = 0; bucket < kDcsMotionCounterBuckets; ++bucket) {
                values[0] += words[bucket * 2U];
                values[1] += words[bucket * 2U + 1U];
            }
            if (slot.motion_order > dcs_motion_harvested_order) {
                const std::uint32_t pixels = values[0] - dcs_motion_harvested[0];
                const std::uint32_t fallbacks = values[1] - dcs_motion_harvested[1];
                if (pixels < 0x80000000U && fallbacks < 0x80000000U) {
                    dcs_motion_harvested = values;
                    dcs_motion_harvested_order = slot.motion_order;
                    if (slot.motion_sink) {
                        // DCS Control (0040): into the window every eye
                        // shares.
                        if (const auto hold = // DCS Control (0272): said when it begins
                            slot.motion_sink->motion_backoff.add(slot.motion_pair, pixels, fallbacks)) {
                            const std::uint64_t sampled = hold->pixels + hold->fallbacks;
                            bridge_flight_logger().event(BridgeFlightOperation::cockpit_mask, 27,
                                hold->pixels * kDcsMotionSampledPixels, hold->fallbacks * kDcsMotionSampledPixels,
                                DcsMotionBackoff::kBackoffPairs | (DcsMotionBackoff::kWindowPairs << 16U) |
                                    ((hold->fallbacks * 1000U / std::max<std::uint64_t>(sampled, 1U)) << 32U));
                        }
                        slot.motion_sink->motion_pixels.fetch_add(
                            std::uint64_t(pixels) * kDcsMotionSampledPixels, std::memory_order_relaxed);
                        slot.motion_sink->motion_fallback_pixels.fetch_add(
                            std::uint64_t(fallbacks) * kDcsMotionSampledPixels, std::memory_order_relaxed);
                    }
                }
            }
        }
        slot.motion_order = 0;
        slot.motion_sink.reset();
    }

    // ---- DCS Control (0129, dev only): the frame-generation diagnosis dump
    // (FgDiagTrigger). Nothing here runs or is made unless the trigger is
    // enabled and a session is active for this synthesizer's eye.
    struct FgDiagEntry {
        ComPtr<ID3D12Resource> readback;
        UINT64 size{};
        UINT64 used{};
        std::atomic<bool> busy{false};
        std::filesystem::path stem;
        std::string json;
    };
    struct FgDiagJob {
        UINT entry{UINT_MAX};       // a ring entry to write, or
        std::filesystem::path path; // a text file
        std::string text;
    };
    std::unique_ptr<FgDiagEntry[]> fg_diag_ring;
    UINT fg_diag_ring_count{};
    ComPtr<ID3D12Resource> fg_diag_buffer;
    UINT64 fg_diag_buffer_size{};
    UINT64 fg_diag_entry_size{};
    bool fg_diag_failed{};
    std::uint32_t fg_diag_session{};
    FgDiagSession fg_diag_current{};
    bool fg_diag_in_window{};
    bool fg_diag_session_open{};
    std::uint32_t fg_diag_lines{};
    std::uint32_t fg_diag_bound{};
    std::uint32_t fg_diag_dumped{};
    std::string fg_diag_csv;
    // The pair being recorded.
    bool fg_diag_pair{};
    bool fg_diag_twin{};
    UINT fg_diag_entry_index{};
    UINT fg_diag_view{};
    std::array<UINT, 4> fg_diag_rect{};
    UINT fg_diag_outputs{};
    std::string fg_diag_note;
    std::thread fg_diag_thread;
    std::mutex fg_diag_mutex;
    std::condition_variable fg_diag_cv;
    std::deque<FgDiagJob> fg_diag_jobs;
    bool fg_diag_stop{};

    [[nodiscard]] static UINT64 fg_diag_align(UINT64 value) noexcept {
        return (value + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1U) &
            ~static_cast<UINT64>(D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1U);
    }
    static bool fg_diag_write_file(const std::filesystem::path& path, const void* data, UINT64 size) noexcept {
        HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) return false;
        bool ok = true;
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        while (ok && size > 0U) {
            const DWORD chunk = static_cast<DWORD>((std::min)(size, UINT64{1} << 26U));
            DWORD written = 0;
            ok = WriteFile(handle, bytes, chunk, &written, nullptr) != FALSE && written == chunk;
            bytes += chunk;
            size -= chunk;
        }
        CloseHandle(handle);
        return ok;
    }
    void fg_diag_queue(FgDiagJob job) noexcept {
        try {
            if (!fg_diag_thread.joinable()) {
                fg_diag_thread = std::thread([this] {
                    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                    for (;;) {
                        FgDiagJob next;
                        {
                            std::unique_lock lock(fg_diag_mutex);
                            fg_diag_cv.wait(lock, [this] { return fg_diag_stop || !fg_diag_jobs.empty(); });
                            if (fg_diag_jobs.empty()) return;
                            next = std::move(fg_diag_jobs.front());
                            fg_diag_jobs.pop_front();
                        }
                        if (next.entry == UINT_MAX) {
                            static_cast<void>(fg_diag_write_file(next.path, next.text.data(), next.text.size()));
                            continue;
                        }
                        FgDiagEntry& entry = fg_diag_ring[next.entry];
                        void* mapped = nullptr;
                        const D3D12_RANGE read_range{0, static_cast<SIZE_T>(entry.used)};
                        bool written = false;
                        if (SUCCEEDED(entry.readback->Map(0, &read_range, &mapped)) && mapped != nullptr) {
                            std::filesystem::path bin = entry.stem;
                            bin += L".bin";
                            written = fg_diag_write_file(bin, mapped, entry.used);
                            const D3D12_RANGE no_write{0, 0};
                            entry.readback->Unmap(0, &no_write);
                        }
                        std::filesystem::path json = entry.stem;
                        json += L".json";
                        std::string text = entry.json;
                        text += written ? ",\"written\":true}\n" : ",\"written\":false}\n";
                        static_cast<void>(fg_diag_write_file(json, text.data(), text.size()));
                        entry.busy.store(false, std::memory_order_release);
                    }
                });
            }
            {
                std::scoped_lock lock(fg_diag_mutex);
                fg_diag_jobs.push_back(std::move(job));
            }
            fg_diag_cv.notify_one();
        } catch (...) {
            if (job.entry != UINT_MAX && fg_diag_ring) fg_diag_ring[job.entry].busy.store(false);
        }
    }
    void fg_diag_stop_writer() noexcept {
        if (!fg_diag_thread.joinable()) return;
        {
            std::scoped_lock lock(fg_diag_mutex);
            fg_diag_stop = true;
        }
        fg_diag_cv.notify_all();
        fg_diag_thread.join();
    }
    // The session's pair list, once it has ended (or another began).
    void fg_diag_end_session() noexcept {
        if (!fg_diag_session_open) return;
        fg_diag_session_open = false;
        try {
            FgDiagJob job;
            job.path = fg_diag_current.directory / (L"s" + std::to_wstring(hud_allocation_owner()) + L"_pairs.csv");
            job.text = "qpc,owner,line,image_w,image_h,cur_display_time,cur_seq,prev_display_time,prev_seq,bound,"
                       "outputs,fraction0,fraction1,dumped,note\n" + fg_diag_csv;
            fg_diag_csv.clear();
            fg_diag_queue(std::move(job));
        } catch (...) {
        }
    }
    // At the start of record_dcs_motion: the session state for this pair; the
    // slot's u0 back to the counters.
    void fg_diag_begin_pair(WorkSlot& slot) noexcept {
        fg_diag_pair = false;
        fg_diag_twin = false;
        fg_diag_in_window = false;
        fg_diag_note.clear();
        fg_diag_bind_uav(slot, false);
        FgDiagTrigger& trigger = FgDiagTrigger::get();
        if (!trigger.enabled()) return;
        // DCS Control (0130): with the dev variable the _extras twins (which
        // hold the records' code) are built in the background from the first
        // pair with MVs, not at the first trigger: live, the first session's
        // pairs (fg-diag cap00, 26 pairs) were dumped before they existed.
        start_extras_build_once();
        const FgDiagSession session = trigger.current();
        const std::int64_t now = FgDiagTrigger::now();
        if (session.id != fg_diag_session) {
            fg_diag_end_session();
            fg_diag_session = session.id;
            fg_diag_current = session;
            fg_diag_lines = fg_diag_bound = fg_diag_dumped = 0;
        }
        fg_diag_in_window = session.id != 0 && now >= session.start_qpc && now <= session.end_qpc;
        if (!fg_diag_in_window && now > session.end_qpc) fg_diag_end_session();
        if (fg_diag_in_window) {
            fg_diag_session_open = true;
            start_extras_build_once(); // the _extras twins hold the records' code
        }
    }
    // At every exit of record_dcs_motion within a session: the pair's line.
    void fg_diag_line() noexcept {
        if (!fg_diag_in_window) return;
        try {
            const D3D12CockpitMaskFrame* const current = pair_mask_current.get();
            const D3D12CockpitMaskFrame* const previous = pair_mask_previous.get();
            char line[512];
            snprintf(line, sizeof(line), "%lld,%u,%u,%llu,%u,%lld,%llu,%lld,%llu,%d,%u,%.4f,%.4f,%d,%s\n",
                static_cast<long long>(FgDiagTrigger::now()), hud_allocation_owner(), fg_diag_lines++,
                static_cast<unsigned long long>(image_description.Width), image_description.Height,
                static_cast<long long>(current ? current->display_time : 0),
                static_cast<unsigned long long>(current ? current->mask_seq : 0),
                static_cast<long long>(previous ? previous->display_time : 0),
                static_cast<unsigned long long>(previous ? previous->mask_seq : 0), pair_motion_bound ? 1 : 0,
                synthetic_output_count(), synthetic_output_fraction(0),
                synthetic_output_count() > 1U ? synthetic_output_fraction(1) : 0.0F,
                fg_diag_pair ? static_cast<int>(fg_diag_dumped) - 1 : -1,
                fg_diag_note.empty() ? (fg_diag_pair ? "dumped" : "-") : fg_diag_note.c_str());
            fg_diag_csv += line;
        } catch (...) {
        }
    }
    // The view blocks' u0 of `slot`: the diagnosis buffer or the counters.
    void fg_diag_bind_uav(WorkSlot& slot, bool diag) noexcept {
        if (slot.fg_diag_uav == diag || (diag && fg_diag_buffer == nullptr) || dcs_motion_counters == nullptr) return;
        const D3D12_CPU_DESCRIPTOR_HANDLE start = slot.descriptor_heap->GetCPUDescriptorHandleForHeapStart();
        D3D12_UNORDERED_ACCESS_VIEW_DESC counters{};
        counters.Format = DXGI_FORMAT_R32_TYPELESS;
        counters.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        counters.Buffer.NumElements = static_cast<UINT>((diag ? fg_diag_buffer_size : kDcsMotionCounterBytes) / 4U);
        counters.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
        for (UINT block = 0; block < kMaxReprojectionViews; ++block) {
            device->CreateUnorderedAccessView(diag ? fg_diag_buffer.Get() : dcs_motion_counters.Get(), nullptr,
                &counters, offset_cpu_handle(start, block * kDescriptorBlockSize + kSrvDescriptorCount, descriptor_increment));
        }
        slot.fg_diag_uav = diag;
    }
    // The copy footprint of one subresource of `resource` at `offset`.
    [[nodiscard]] UINT64 fg_diag_footprint(ID3D12Resource* resource, UINT subresource, UINT64 offset,
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT& footprint) const noexcept {
        const D3D12_RESOURCE_DESC description = resource->GetDesc();
        UINT rows = 0;
        UINT64 row_bytes = 0;
        UINT64 total = 0;
        device->GetCopyableFootprints(&description, subresource, 1, offset, &footprint, &rows, &row_bytes, &total);
        return total;
    }
    // What a dump of this pair needs besides its records.
    [[nodiscard]] UINT64 fg_diag_extra_bytes(const D3D12CockpitMaskFrame& current) const noexcept {
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT64 bytes = 0;
        bytes += 3U * fg_diag_align(fg_diag_footprint(pair_motion_target, 0, 0, footprint));
        bytes += 2U * fg_diag_align(fg_diag_footprint(pair_motion_scatter, 0, 0, footprint));
        bytes += fg_diag_align(fg_diag_footprint(current.motion_texture.Get(), 0, 0, footprint));
        if (current.motion_class && current.motion_class_texture != nullptr) {
            bytes += fg_diag_align(fg_diag_footprint(current.motion_class_texture.Get(), 0, 0, footprint));
        }
        return bytes;
    }
    // After record_dcs_motion has filled `views` (pair_motion_target and
    // pair_motion_scatter chosen): whether this pair is dumped, and if so its
    // view's bit, the slot's u0 and the ring entry's description.
    void fg_diag_prepare(WorkSlot& slot, const D3D12CockpitMaskFrame& current, const D3D12CockpitMaskFrame& previous,
        const std::array<DcsMotionParameters, kMaxReprojectionViews>& views,
        std::span<const D3D12ReprojectionView> target_views, UINT outputs) noexcept {
        if (!fg_diag_in_window) return;
        const FgDiagSession& session = fg_diag_current;
        const std::uint32_t bound = fg_diag_bound++;
        if (fg_diag_dumped >= session.pairs) { fg_diag_note = "pairs done"; return; }
        if (bound % session.every != 0U) { fg_diag_note = "every"; return; }
        UINT view = kMaxReprojectionViews;
        for (UINT index = 0; index < static_cast<UINT>(target_views.size()) && index < kMaxReprojectionViews; ++index) {
            if (pair_motion_bits[index] != 0U && cockpit_mask_eye(target_views[index], index) == session.eye) {
                view = index;
                break;
            }
        }
        if (view >= kMaxReprojectionViews) { fg_diag_note = "eye not here"; return; }
        const DcsMotionParameters& p = views[view];
        const auto& tr = p.target_rect;
        const auto& tt = p.target_tangents;
        const auto& w = session.window;
        if (!(tt[1] > tt[0]) || !(tt[2] > tt[3]) || tr[2] < 1.0F || tr[3] < 1.0F) { fg_diag_note = "no tangents"; return; }
        const auto px = [&](float tangent) { return tr[0] + (tangent - tt[0]) / (tt[1] - tt[0]) * tr[2]; };
        const auto py = [&](float tangent) { return tr[1] + (tt[2] - tangent) / (tt[2] - tt[3]) * tr[3]; };
        const float x0 = std::clamp(px(w[0]), tr[0], tr[0] + tr[2]);
        const float x1 = std::clamp(px(w[1]), tr[0], tr[0] + tr[2]);
        const float y0 = std::clamp(py(w[2]), tr[1], tr[1] + tr[3]);
        const float y1 = std::clamp(py(w[3]), tr[1], tr[1] + tr[3]);
        UINT rx = static_cast<UINT>(std::floor(x0));
        UINT ry = static_cast<UINT>(std::floor(y0));
        UINT rw = static_cast<UINT>(std::ceil(x1)) > rx ? static_cast<UINT>(std::ceil(x1)) - rx : 0U;
        UINT rh = static_cast<UINT>(std::ceil(y1)) > ry ? static_cast<UINT>(std::ceil(y1)) - ry : 0U;
        if (rw == 0U || rh == 0U) { fg_diag_note = "window outside"; return; }
        const UINT64 cap = FgDiagTrigger::get().record_bytes();
        const UINT64 max_rows = cap / (static_cast<UINT64>(rw) * outputs * kFgDiagRecordBytes);
        if (max_rows == 0U) { fg_diag_note = "window too wide"; return; }
        if (rh > max_rows) {
            ry += (rh - static_cast<UINT>(max_rows)) / 2U;
            rh = static_cast<UINT>(max_rows);
        }
        const UINT64 records = static_cast<UINT64>(rw) * rh * outputs * kFgDiagRecordBytes;
        const UINT64 need = fg_diag_align(records) + fg_diag_extra_bytes(current);
        // The buffers, made once (the first pair of the first session here).
        if (fg_diag_buffer == nullptr && !fg_diag_failed) {
            fg_diag_failed = true;
            const D3D12_HEAP_PROPERTIES heap = default_heap_properties(0);
            D3D12_HEAP_PROPERTIES readback_heap = heap;
            readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
            fg_diag_buffer_size = kFgDiagRecordsOffset + cap;
            const D3D12_RESOURCE_DESC buffer =
                buffer_description(fg_diag_buffer_size, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            fg_diag_entry_size = fg_diag_align(cap) + fg_diag_extra_bytes(current) * 2U + (UINT64{8} << 20U);
            const D3D12_RESOURCE_DESC entry = buffer_description(fg_diag_entry_size, D3D12_RESOURCE_FLAG_NONE);
            try {
                fg_diag_ring_count = FgDiagTrigger::get().ring();
                fg_diag_ring = std::make_unique<FgDiagEntry[]>(fg_diag_ring_count);
                bool made = SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
                    D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(fg_diag_buffer.GetAddressOf())));
                for (UINT index = 0; made && index < fg_diag_ring_count; ++index) {
                    made = SUCCEEDED(device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &entry,
                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(fg_diag_ring[index].readback.GetAddressOf())));
                    fg_diag_ring[index].size = fg_diag_entry_size;
                }
                fg_diag_failed = !made;
            } catch (...) {
            }
            if (fg_diag_failed) {
                fg_diag_buffer.Reset();
                fg_diag_ring.reset();
                fg_diag_ring_count = 0;
            } else {
                fg_diag_buffer->SetName(L"OFXR FG diagnosis buffer (dev)");
            }
        }
        if (fg_diag_failed) { fg_diag_note = "buffers not made"; return; }
        UINT entry = fg_diag_ring_count;
        for (UINT index = 0; index < fg_diag_ring_count; ++index) {
            if (!fg_diag_ring[index].busy.load(std::memory_order_acquire)) {
                entry = index;
                break;
            }
        }
        if (entry >= fg_diag_ring_count) { fg_diag_note = "ring full"; return; }
        if (need > fg_diag_ring[entry].size) { fg_diag_note = "entry too small"; return; }
        try {
            FgDiagEntry& e = fg_diag_ring[entry];
            const std::uint32_t index = fg_diag_dumped;
            e.stem = session.directory /
                (L"s" + std::to_wstring(hud_allocation_owner()) + L"_p" + std::to_wstring(index));
            char text[4096];
            const auto f4 = [](const std::array<float, 4>& a) {
                char b[160];
                snprintf(b, sizeof(b), "[%.9g,%.9g,%.9g,%.9g]", a[0], a[1], a[2], a[3]);
                return std::string(b);
            };
            snprintf(text, sizeof(text),
                "{\"session\":%u,\"tag\":\"%s\",\"owner\":%u,\"pair\":%u,\"line\":%u,\"qpc\":%lld,\"qpcFreq\":%lld,"
                "\"image\":[%llu,%u,%u],\"format\":%d,\"view\":%u,\"eye\":%u,\"slice\":%u,"
                "\"current\":{\"displayTime\":%lld,\"maskSeq\":%llu},\"previous\":{\"displayTime\":%lld,\"maskSeq\":%llu},"
                "\"outputs\":%u,\"fractions\":[%.6f,%.6f],\"rect\":[%u,%u,%u,%u],\"recordBytes\":%llu,"
                "\"cell\":%u,\"grid\":[%u,%u],\"useGameMotion\":%u,\"qualityBits\":%u,\"motionFlags\":%u,"
                "\"targetRect\":%s,\"targetTangents\":%s,\"targetToPrevious\":%s,\"sourceRect\":%s,\"sourceFov\":%s,"
                "\"offset\":%s,\"focusRect\":%s,\"focusFov\":%s,\"focusOffset\":[%.9g,%.9g],\"focusFlags\":%u,"
                "\"peripheryCell\":%u,\"maskBound\":%d,\"depthBound\":%d,\"recordStride\":%llu",
                session.id, session.tag.c_str(), hud_allocation_owner(), index, fg_diag_lines,
                static_cast<long long>(FgDiagTrigger::now()), static_cast<long long>(FgDiagTrigger::get().frequency()),
                static_cast<unsigned long long>(image_description.Width), image_description.Height,
                static_cast<UINT>(image_description.DepthOrArraySize), static_cast<int>(view_format), view,
                session.eye, p.slice, static_cast<long long>(current.display_time),
                static_cast<unsigned long long>(current.mask_seq), static_cast<long long>(previous.display_time),
                static_cast<unsigned long long>(previous.mask_seq), outputs, p.fraction0, p.fraction1, rx, ry, rw, rh,
                static_cast<unsigned long long>(records), p.cell, p.output_width, p.output_height,
                pair_motion_bits[view] | kDcsMotionDiagBit, quality_bits(), p.flags, f4(p.target_rect).c_str(),
                f4(p.target_tangents).c_str(), f4(p.target_to_previous).c_str(), f4(p.source_rect).c_str(),
                f4(p.source_fov).c_str(), f4(p.offset).c_str(), f4(p.focus_rect).c_str(), f4(p.focus_fov).c_str(),
                p.focus_offset[0], p.focus_offset[1], p.focus_flags, p.periphery_cell, pair_mask_bound ? 1 : 0,
                pair_depth_bound ? 1 : 0, static_cast<unsigned long long>(kFgDiagRecordBytes));
            e.json = text;
            e.used = 0;
            e.busy.store(true, std::memory_order_release);
        } catch (...) {
            fg_diag_note = "no memory";
            return;
        }
        fg_diag_pair = true;
        fg_diag_entry_index = entry;
        fg_diag_view = view;
        fg_diag_rect = {rx, ry, rw, rh};
        fg_diag_outputs = outputs;
        ++fg_diag_dumped;
        pair_motion_bits[view] |= kDcsMotionDiagBit;
        fg_diag_bind_uav(slot, true);
    }
    // After record_dcs_motion's last barrier (the counters in UAV): the
    // counters copied into the diagnosis buffer, its header written.
    void fg_diag_record_header(ID3D12GraphicsCommandList* list) noexcept {
        if (!fg_diag_pair) return;
        ComPtr<ID3D12GraphicsCommandList2> list2;
        if (FAILED(list->QueryInterface(IID_PPV_ARGS(list2.GetAddressOf())))) {
            // Never reached on Windows 10 1709 or later; the records stay
            // unwritten (the magic is not there) and the dump says so.
            fg_diag_note = "no WriteBufferImmediate";
            return;
        }
        const std::array<D3D12_RESOURCE_BARRIER, 2> before{
            transition_barrier(dcs_motion_counters.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE),
            transition_barrier(fg_diag_buffer.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST),
        };
        list->ResourceBarrier(static_cast<UINT>(before.size()), before.data());
        list->CopyBufferRegion(fg_diag_buffer.Get(), 0, dcs_motion_counters.Get(), 0, kDcsMotionCounterBytes);
        const std::array<UINT, 8> values{fg_diag_rect[0], fg_diag_rect[1], fg_diag_rect[2], fg_diag_rect[3],
            kFgDiagMagic, static_cast<UINT>(kFgDiagRecordsOffset), fg_diag_outputs, 0U};
        std::array<D3D12_WRITEBUFFERIMMEDIATE_PARAMETER, 8> parameters{};
        const D3D12_GPU_VIRTUAL_ADDRESS base = fg_diag_buffer->GetGPUVirtualAddress() + kFgDiagHeaderOffset;
        for (UINT index = 0; index < 8U; ++index) {
            parameters[index].Dest = base + index * 4U;
            parameters[index].Value = values[index];
        }
        list2->WriteBufferImmediate(static_cast<UINT>(parameters.size()), parameters.data(), nullptr);
        const std::array<D3D12_RESOURCE_BARRIER, 2> after{
            transition_barrier(dcs_motion_counters.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
            transition_barrier(fg_diag_buffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
        };
        list->ResourceBarrier(static_cast<UINT>(after.size()), after.data());
    }
    // In finish_dcs_motion, before its barriers (the diagnosis buffer and the
    // counters in UAV, the resampled motion readable, the scatter a pixel
    // shader resource): the counters back from the diagnosis buffer, and the
    // records, grids and the frame's atlases into the ring entry.
    void fg_diag_record_copies(ID3D12GraphicsCommandList* list, WorkSlot& slot) noexcept {
        if (!fg_diag_pair) return;
        fg_diag_pair = false;
        FgDiagEntry& e = fg_diag_ring[fg_diag_entry_index];
        const D3D12CockpitMaskFrame* const current = pair_mask_current.get();
        const std::array<D3D12_RESOURCE_BARRIER, 4> before{
            transition_barrier(fg_diag_buffer.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE),
            transition_barrier(dcs_motion_counters.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST),
            transition_barrier(pair_motion_target, kShaderReadState, D3D12_RESOURCE_STATE_COPY_SOURCE),
            transition_barrier(pair_motion_scatter, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE),
        };
        list->ResourceBarrier(static_cast<UINT>(before.size()), before.data());
        list->CopyBufferRegion(dcs_motion_counters.Get(), 0, fg_diag_buffer.Get(), 0, kDcsMotionCounterBytes);
        const UINT64 records = static_cast<UINT64>(fg_diag_rect[2]) * fg_diag_rect[3] * fg_diag_outputs * kFgDiagRecordBytes;
        list->CopyBufferRegion(e.readback.Get(), 0, fg_diag_buffer.Get(), kFgDiagRecordsOffset, records);
        std::string layout = ",\"twin\":";
        layout += fg_diag_twin ? "true" : "false";
        char b[320];
        snprintf(b, sizeof(b), ",\"layout\":{\"records\":{\"offset\":0,\"bytes\":%llu}", static_cast<unsigned long long>(records));
        layout += b;
        UINT64 offset = fg_diag_align(records);
        const auto copy = [&](const char* name, ID3D12Resource* resource, UINT subresource, bool more) {
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            const UINT64 total = fg_diag_footprint(resource, subresource, offset, footprint);
            D3D12_TEXTURE_COPY_LOCATION destination{};
            destination.pResource = e.readback.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = footprint;
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = resource;
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            source.SubresourceIndex = subresource;
            list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
            snprintf(b, sizeof(b), "%s{\"offset\":%llu,\"rowPitch\":%u,\"width\":%u,\"height\":%u,\"format\":%d,\"subresource\":%u}%s",
                name, static_cast<unsigned long long>(footprint.Offset), footprint.Footprint.RowPitch,
                footprint.Footprint.Width, footprint.Footprint.Height, static_cast<int>(footprint.Footprint.Format),
                subresource, more ? "," : "");
            layout += b;
            offset = fg_diag_align(offset + total);
        };
        layout += ",\"grid\":[";
        for (UINT k = 0; k < 3U; ++k) copy("", pair_motion_target, fg_diag_view * 3U + k, k < 2U);
        layout += "],\"scatter\":[";
        for (UINT k = 0; k < 2U; ++k) copy("", pair_motion_scatter, fg_diag_view * 2U + k, k < 1U);
        layout += "]";
        if (current != nullptr && current->motion_texture != nullptr) {
            // The consumer's copies rest in COMMON: promoted to COPY_SOURCE
            // by this read (a read state, as the resample's).
            copy(",\"mv\":", current->motion_texture.Get(), 0, false);
            if (current->motion_class && current->motion_class_texture != nullptr) {
                copy(",\"class\":", current->motion_class_texture.Get(), 0, false);
            }
        }
        layout += "}";
        const std::array<D3D12_RESOURCE_BARRIER, 4> after{
            transition_barrier(fg_diag_buffer.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON),
            transition_barrier(dcs_motion_counters.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
            transition_barrier(pair_motion_target, D3D12_RESOURCE_STATE_COPY_SOURCE, kShaderReadState),
            transition_barrier(pair_motion_scatter, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
        };
        list->ResourceBarrier(static_cast<UINT>(after.size()), after.data());
        try {
            e.json += layout;
        } catch (...) {
        }
        e.used = offset;
        slot.fg_diag_entry = fg_diag_entry_index + 1U;
    }

    // DCS Control (0049): a pair's symbology fallback, counted where its
    // current frame's mask counts (cockpit_mask result=20).
    void count_hud_fallback(std::uint32_t reason, std::uint64_t views) noexcept {
        // DCS Control (0053): and for the HUD capture's info file.
        hud_capture_outcome.fallback = true;
        if (reason != kHudFallbackNone) {
            hud_capture_outcome.reason = reason;
        }
        D3D12CockpitMaskFrame* const current = pair_mask_current.get();
        if (current == nullptr || !current->counters) {
            return;
        }
        current->counters->hud_fallback_views.fetch_add(views, std::memory_order_relaxed);
        if (reason != kHudFallbackNone) {
            current->counters->hud_fallback_reason.store(reason, std::memory_order_relaxed);
        }
    }

    // DCS Control (0049): the passes and the two clean copies, made at first
    // use; false (for the session) where they cannot be.
    // DCS Control (0055): the clean copies only with `full_copies` (0049's
    // way); the removal in place makes its backups (ensure_hud_backups).
    [[nodiscard]] bool ensure_hud_resources(bool full_copies = true) noexcept {
        if (hud_passes_failed) {
            return false;
        }
        if (!hud_passes) {
            try {
                auto passes = std::make_unique<D3D12HudSymbologyPasses>();
                if (FAILED(passes->initialize(device.Get(), static_cast<std::uint32_t>(work_slots.size())))) {
                    hud_passes_failed = true;
                    return false;
                }
                hud_passes = std::move(passes);
            } catch (...) {
                hud_passes_failed = true;
                return false;
            }
        }
        if (!full_copies) {
            return true; // DCS Control (0055)
        }
        for (HudClean& clean : hud_clean) {
            if (clean.texture) {
                continue;
            }
            const D3D12_HEAP_PROPERTIES heap = default_heap_properties(0);
            D3D12_RESOURCE_DESC description = texture2d_description(static_cast<UINT>(image_description.Width),
                image_description.Height, hud_typeless_format(view_format), D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
            // The frames' own shape, so the whole-frame copy is legal.
            description.DepthOrArraySize = image_description.DepthOrArraySize;
            description.MipLevels = image_description.MipLevels;
            if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
                    D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(clean.texture.GetAddressOf())))) {
                clean.texture.Reset();
                hud_passes_failed = true;
                return false;
            }
            clean.texture->SetName(L"OFXR HUD Symbology Clean Frame");
            clean.serial = 0;
            // DCS Control (0054): logged once, when made (result=22). Two per
            // synthesizer (one per swapchain: per eye under Quad Views), the
            // frames' own size: the pack, the flow and the composition read
            // them whole in place of the real frames, so no window would do,
            // and they are not shared between synthesizers (their pairs'
            // passes may interleave on one queue, or run on queues of their
            // own under parallel_eye_synthesis).
            log_hud_allocation(HudAllocationKind::clean_copy, description,
                static_cast<std::uint32_t>(&clean - hud_clean.data()) + 1U);
        }
        return true;
    }

    // DCS Control (0055): the two backups, for pass rectangles up to `width`
    // x `height` in `views` views (a slice each); never made smaller. A
    // backup made again is logged again (result=22, replacing the old one in
    // the owner's total); slots whose pairs used the old one keep it alive.
    // False (for the session, as 0049's clean copies) where one cannot be.
    [[nodiscard]] bool ensure_hud_backups(UINT width, UINT height, UINT views, bool optional = false,
        bool prewarm = false) noexcept {
        const auto make = [&](unsigned role, ComPtr<ID3D12Resource>& made) {
            ComPtr<ID3D12Resource>& backup = hud_backup[role];
            D3D12_RESOURCE_DESC old{};
            if (backup) {
                old = backup->GetDesc();
                if (old.Width >= width && old.Height >= height && old.DepthOrArraySize >= views) {
                    return true;
                }
            }
            if (prewarm && helmet_head_lock::fail_reserve_role_for_tests.load() == static_cast<int>(role)) return false;
            const UINT made_width = std::max<UINT>(
                hud_clean_window_side(width, static_cast<UINT>(image_description.Width)), static_cast<UINT>(old.Width));
            const UINT made_height =
                std::max<UINT>(hud_clean_window_side(height, image_description.Height), old.Height);
            const D3D12_HEAP_PROPERTIES heap = default_heap_properties(0);
            D3D12_RESOURCE_DESC description = texture2d_description(
                made_width, made_height, hud_typeless_format(view_format), D3D12_RESOURCE_FLAG_NONE);
            description.DepthOrArraySize =
                static_cast<UINT16>(std::max<UINT>(std::max<UINT>(views, 1U), old.DepthOrArraySize));
            if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
                    D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(made.GetAddressOf())))) {
                return false;
            }
            made->SetName(L"OFXR HUD Symbology Window Backup");
            return true;
        };
        const bool ok = helmet_head_lock::grow_pair(hud_backup, make, [&](unsigned role, const auto& made) {
            hud_backup_bytes[role] = log_hud_allocation(HudAllocationKind::clean_window, made->GetDesc(),
                role + 1U, D3D12_HEAP_TYPE_DEFAULT, hud_backup_bytes[role]);
        });
        if (!ok) {
            if (optional) helmet_head_lock::trial.failed.store(true);
            else hud_passes_failed = true;
        }
        return ok;
    }

    // DCS Control (0055): the slot's restore list (the NVIDIA path), made at
    // first use.
    [[nodiscard]] bool ensure_hud_restore_list(WorkSlot& slot) noexcept {
        if (slot.hud_restore_command_list) {
            return true;
        }
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        if (FAILED(device->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(allocator.GetAddressOf()))) ||
            FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                IID_PPV_ARGS(list.GetAddressOf()))) ||
            FAILED(list->Close())) {
            return false;
        }
        list->SetName(L"OFXR HUD Symbology Restore");
        slot.hud_restore_allocator = std::move(allocator);
        slot.hud_restore_command_list = std::move(list);
        return true;
    }

    // DCS Control (0055): the history can be drawn into (the removal in
    // place), and the pair is not asked for 0049's clean copies.
    // DCS Control (0056): as the reason it cannot (none: in place).
    [[nodiscard]] HudCleanPathReason hud_clean_path_reason(const RollingSource& previous_source,
        const RollingSource& current_source) const noexcept {
        const auto drawable = [](ID3D12Resource* resource) {
            return resource != nullptr &&
                (resource->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) != 0;
        };
        if (nvidia_options.hud_full_clean_copies) {
            return HudCleanPathReason::full_copies_asked;
        }
        if (!drawable(previous_source.resource.Get())) {
            return HudCleanPathReason::previous_not_drawable;
        }
        if (!drawable(current_source.resource.Get())) {
            return HudCleanPathReason::current_not_drawable;
        }
        return HudCleanPathReason::none;
    }

    // DCS Control (0055): the original pixels back into the pair's history
    // from the backups, recorded on `list` with the two frames in the states
    // given (and left in them); nothing without a removal in place.
    // DCS Control (0056): false when a frame with a rectangle got no
    // copy-back (no list, its frame or its backup missing).
    // DCS Control (0156): `timed` the slot whose list this is, to time the
    // copies with copy_timers (null: a list that is not the slot's own).
    bool record_hud_restore(ID3D12GraphicsCommandList* list, D3D12_RESOURCE_STATES previous_state,
        D3D12_RESOURCE_STATES current_state, WorkSlot* timed = nullptr) noexcept {
        if (!hud_pair.in_place) {
            return true;
        }
        if (list == nullptr) {
            return false;
        }
        bool complete = true;
        const UINT mips = std::max<UINT>(image_description.MipLevels, 1U);
        const std::array<D3D12_RESOURCE_STATES, 2> states{previous_state, current_state};
        for (std::size_t role = 0; role < hud_pair.frames.size(); ++role) {
            const HudInPlaceFrame& frame = hud_pair.frames[role];
            ID3D12Resource* const backup = hud_backup[role].Get();
            bool any = false;
            for (UINT index = 0; index < frame.views; ++index) {
                any = any || frame.boxes[index].right > frame.boxes[index].left;
            }
            if (!any) {
                continue;
            }
            if (frame.frame == nullptr || backup == nullptr) {
                complete = false; // DCS Control (0056)
                continue;
            }
            const std::uint32_t copy_token =
                timed != nullptr ? copy_time_begin(*timed, list, CopyGpuKind::hud) : CopyGpuTimer::kNone; // 0156
            std::uint64_t copy_bytes = 0;
            const std::array<D3D12_RESOURCE_BARRIER, 2> before{
                transition_barrier(frame.frame, states[role], D3D12_RESOURCE_STATE_COPY_DEST),
                transition_barrier(backup, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE)};
            list->ResourceBarrier(static_cast<UINT>(before.size()), before.data());
            for (UINT index = 0; index < frame.views; ++index) {
                const D3D12_RECT& box = frame.boxes[index];
                if (box.right <= box.left || box.bottom <= box.top) {
                    continue;
                }
                D3D12_TEXTURE_COPY_LOCATION destination{};
                destination.pResource = frame.frame;
                destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                destination.SubresourceIndex = frame.slices[index] * mips;
                D3D12_TEXTURE_COPY_LOCATION source{};
                source.pResource = backup;
                source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                source.SubresourceIndex = index;
                const D3D12_BOX region{0, 0, 0, static_cast<UINT>(box.right - box.left),
                    static_cast<UINT>(box.bottom - box.top), 1};
                list->CopyTextureRegion(&destination, static_cast<UINT>(box.left), static_cast<UINT>(box.top), 0,
                    &source, &region);
                if (timed != nullptr && copy_timer) {
                    copy_bytes += copy_gpu_box_bytes(device.Get(), backup, region); // 0156
                }
            }
            const std::array<D3D12_RESOURCE_BARRIER, 2> after{
                transition_barrier(frame.frame, D3D12_RESOURCE_STATE_COPY_DEST, states[role]),
                transition_barrier(backup, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON)};
            list->ResourceBarrier(static_cast<UINT>(after.size()), after.data());
            if (timed != nullptr) {
                copy_time_end(*timed, list, copy_token, copy_bytes); // 0156
            }
        }
        return complete;
    }

    // DCS Control (0056): the copy-back after the pair, into its own list
    // (noted for result=24; the tests can leave it out, record 2's reason 1).
    // DCS Control (0063): false when the history was cleaned in place and
    // the copy-back is not in the list: the caller must not submit the pair
    // (record_pair fails with E_ABORT, a hard error: the frame passes
    // through), so the history is never left without its HUD. The slot's
    // NVIDIA restore list is no help here: it is made from the same frames
    // and backups (a copy-back that cannot be recorded now could not be
    // then; record_hud_removal_in_place now refuses a removal whose restore
    // list is incomplete), and it puts both frames back from COMMON, where
    // after the synthesis list the real frame rests in the shader-read state.
    // Logged as record 2 with reason 4 (pair_dropped).
    [[nodiscard]] bool record_hud_restore_after_pair(ID3D12GraphicsCommandList* list,
        D3D12_RESOURCE_STATES previous_state, D3D12_RESOURCE_STATES current_state,
        WorkSlot* timed = nullptr) noexcept {
        hud_track.restore_recorded =
            !hud_restore_drop_for_tests() && record_hud_restore(list, previous_state, current_state, timed);
        if (hud_track.restore_recorded || !hud_track.removed) {
            return true;
        }
        HudRestoreRecord record{};
        record.kind = HudRestoreRecordKind::lost;
        record.loss = HudRestoreLoss::pair_dropped;
        record.losses = hud_restore_losses;
        record.previous_views = hud_track.views[0];
        record.current_views = hud_track.views[1];
        log_hud_restore(record);
        hud_track = {};
        return false;
    }

    // DCS Control (0055): the symbology taken out of the pair's two frames in
    // their history itself: per frame, the views' pass rectangles copied into
    // its backup (a slice per view), then P - D drawn into the frame over each
    // rectangle, P read from the backup. Every pair cleans both frames (0049
    // kept the previous frame's clean copy instead: the same bits, as the
    // frame and its symbology are the same). On the NVIDIA path the slot's
    // restore list is recorded first. False: nothing is left changed (what
    // was drawn is put back on `list` at once).
    [[nodiscard]] bool record_hud_removal_in_place(ID3D12GraphicsCommandList* list, WorkSlot& slot,
        const RollingSource& previous_source, const RollingSource& current_source,
        const D3D12CockpitMaskFrame& previous_frame, const D3D12CockpitMaskFrame& current) noexcept {
        const DXGI_FORMAT srgb = hud_srgb_format(view_format);
        const UINT width = static_cast<UINT>(image_description.Width);
        const UINT height = image_description.Height;
        const UINT mips = std::max<UINT>(image_description.MipLevels, 1U);
        const std::array<const RollingSource*, 2> sources{&previous_source, &current_source};
        const std::array<const D3D12CockpitMaskFrame*, 2> masks{&previous_frame, &current};
        std::array<HudInPlaceFrame, 2> frames{};
        UINT needed_width = 0, needed_height = 0, needed_views = 0;
        for (std::size_t role = 0; role < frames.size(); ++role) {
            const RollingSource& source = *sources[role];
            HudInPlaceFrame& frame = frames[role];
            frame.frame = source.resource.Get();
            frame.views = std::min<UINT>(source.view_count, kMaxReprojectionViews);
            for (UINT index = 0; index < frame.views; ++index) {
                const UINT eye = cockpit_mask_eye(source.views[index], index);
                if (!hud_present_of(masks[role]->hud_symbology, source.views[index], eye)) {
                    continue;
                }
                const UINT slice = resolved_array_slice(
                    source.views[index], index, source.view_count, image_description.DepthOrArraySize);
                if (slice == std::numeric_limits<UINT>::max()) {
                    return false;
                }
                const D3D12ImageRect rect = resolved_rect(source.views[index].image_rect, width, height);
                const D3D12_RECT box = hud_pass_rect(
                    hud_input_of(masks[role]->hud_symbology, source.views[index], eye),
                    HudImageRect{rect.offset_x, rect.offset_y, rect.width, rect.height});
                if (box.right <= box.left || box.bottom <= box.top) {
                    continue;
                }
                frame.slices[index] = slice;
                frame.boxes[index] = box;
                needed_width = std::max<UINT>(needed_width, static_cast<UINT>(box.right - box.left));
                needed_height = std::max<UINT>(needed_height, static_cast<UINT>(box.bottom - box.top));
                needed_views = std::max<UINT>(needed_views, index + 1U);
            }
        }
        hud_pair.in_place = true;
        hud_pair.frames = frames;
        if (needed_views == 0) {
            return true; // no rectangle: nothing taken out, nothing to put back
        }
        // 0242: standard pair first, then optional full-image backups. Never
        // latch the session failure on a wide frame crossing a layout change.
        bool wide = false;
        for (UINT i = 0; i < current_source.view_count && pair_hud_display.reserve_views != 0; ++i) {
            wide = wide || holds_focus_symbols(current_source.views[i]);
        }
        if (!ensure_hud_backups(needed_width, needed_height, needed_views, wide)) {
            hud_pair.in_place = false;
            return false;
        }
        if (wide && !helmet_head_lock::trial.failed.load()) {
            unsigned mask = 0;
            for (UINT i = 0; i < current_source.view_count; ++i) {
                const auto eye = cockpit_mask_eye(current_source.views[i], i);
                if (eye < 2 && holds_focus_symbols(current_source.views[i]))
                    mask |= (4U << eye) & pair_hud_display.reserve_views;
            }
            if ((mask & ~helmet_reserved) &&
                ensure_hud_backups(width, height, current_source.view_count, true, true)) helmet_reserved |= mask;
            if (mask && (helmet_head_lock::trial.ready.load() & mask) != mask)
                helmet_head_lock::trial.ready.fetch_or(mask & helmet_reserved);
        }
        slot.hud_backups = hud_backup;
        if (backend == D3D12OpticalFlowBackend::nvidia) {
            const bool recorded = ensure_hud_restore_list(slot) &&
                SUCCEEDED(slot.hud_restore_allocator->Reset()) &&
                SUCCEEDED(slot.hud_restore_command_list->Reset(slot.hud_restore_allocator.Get(), nullptr));
            if (!recorded) {
                hud_pair.in_place = false;
                return false;
            }
            // DCS Control (0063): a restore list that could not put every
            // cleaned frame back refuses the removal (0055 ignored it).
            const bool complete = record_hud_restore(slot.hud_restore_command_list.Get(),
                D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON);
            if (FAILED(slot.hud_restore_command_list->Close()) || !complete) {
                hud_pair.in_place = false;
                return false;
            }
            slot.hud_restore_recorded = true;
        }
        const UINT slot_index = static_cast<UINT>(&slot - work_slots.data());
        UINT call = 0;
        bool ok = true;
        std::array<bool, 2> saved{};
        for (std::size_t role = 0; ok && role < frames.size(); ++role) {
            const HudInPlaceFrame& frame = frames[role];
            const RollingSource& source = *sources[role];
            const D3D12CockpitMaskFrame& mask = *masks[role];
            ID3D12Resource* const backup = hud_backup[role].Get();
            bool any = false;
            for (UINT index = 0; index < frame.views; ++index) {
                any = any || frame.boxes[index].right > frame.boxes[index].left;
            }
            if (!any) {
                continue;
            }
            const std::uint32_t copy_token = copy_time_begin(slot, list, CopyGpuKind::hud); // 0156
            std::uint64_t copy_bytes = 0;
            const std::array<D3D12_RESOURCE_BARRIER, 2> before_copy{
                transition_barrier(frame.frame, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE),
                transition_barrier(backup, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST)};
            list->ResourceBarrier(static_cast<UINT>(before_copy.size()), before_copy.data());
            for (UINT index = 0; index < frame.views; ++index) {
                const D3D12_RECT& box = frame.boxes[index];
                if (box.right <= box.left || box.bottom <= box.top) {
                    continue;
                }
                D3D12_TEXTURE_COPY_LOCATION destination{};
                destination.pResource = backup;
                destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                destination.SubresourceIndex = index;
                D3D12_TEXTURE_COPY_LOCATION origin{};
                origin.pResource = frame.frame;
                origin.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                origin.SubresourceIndex = frame.slices[index] * mips;
                const D3D12_BOX region{static_cast<UINT>(box.left), static_cast<UINT>(box.top), 0,
                    static_cast<UINT>(box.right), static_cast<UINT>(box.bottom), 1};
                list->CopyTextureRegion(&destination, 0, 0, 0, &origin, &region);
                if (copy_timer) {
                    copy_bytes += copy_gpu_box_bytes(device.Get(), backup, region); // 0156
                }
            }
            copy_time_end(slot, list, copy_token, copy_bytes); // 0156
            saved[role] = true;
            const std::array<D3D12_RESOURCE_BARRIER, 2> before_draw{
                transition_barrier(frame.frame, D3D12_RESOURCE_STATE_COPY_SOURCE,
                    D3D12_RESOURCE_STATE_RENDER_TARGET),
                transition_barrier(backup, D3D12_RESOURCE_STATE_COPY_DEST,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)};
            list->ResourceBarrier(static_cast<UINT>(before_draw.size()), before_draw.data());
            for (UINT index = 0; index < frame.views; ++index) {
                const D3D12_RECT& box = frame.boxes[index];
                if (box.right <= box.left || box.bottom <= box.top) {
                    continue;
                }
                const UINT eye = cockpit_mask_eye(source.views[index], index);
                const D3D12ImageRect rect = resolved_rect(source.views[index].image_rect, width, height);
                ok = ok &&
                    hud_passes->record_removal(list, slot_index, call++, backup, frame.frame, srgb,
                        frame.slices[index], HudImageRect{rect.offset_x, rect.offset_y, rect.width, rect.height},
                        hud_input_of(mask.hud_symbology, source.views[index], eye), mask.hud_texture.Get(),
                        mask.hud_class_texture.Get(), box.left, box.top, index);
            }
            const std::array<D3D12_RESOURCE_BARRIER, 2> after_draw{
                transition_barrier(frame.frame, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON),
                transition_barrier(backup, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    D3D12_RESOURCE_STATE_COMMON)};
            list->ResourceBarrier(static_cast<UINT>(after_draw.size()), after_draw.data());
        }
        if (!ok) {
            // Whatever was drawn is put back now (from the backups this list
            // filled, not a frame never saved): the pair goes on as before.
            for (std::size_t role = 0; role < saved.size(); ++role) {
                if (!saved[role]) {
                    hud_pair.frames[role] = {};
                }
            }
            record_hud_restore(list, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON);
            hud_pair.in_place = false;
            hud_pair.frames = {};
            slot.hud_restore_recorded = false;
            return false;
        }
        // DCS Control (0056): taken out of the history: to be put back.
        hud_track.removed = true;
        for (std::size_t role = 0; role < frames.size(); ++role) {
            for (UINT index = 0; index < frames[role].views; ++index) {
                hud_track.views[role] += frames[role].boxes[index].right > frames[role].boxes[index].left ? 1U : 0U;
            }
        }
        return true;
    }

    // DCS Control (0049): the symbology taken out of the pair's two real
    // frames, recorded on `list` before the pack: each frame copied whole
    // into a clean copy of its own and P - D drawn over its windows (every
    // view of the frame that carries symbology), the previous frame's copy
    // kept from the pair before when it holds that very frame. On success
    // *previous_resource and *current_resource name the clean copies, which
    // the pack, the flow, the composition (and the cursor's detection) read
    // instead; the current output's copy keeps reading the real frame. Only
    // for a pair whose two frames carry symbology for the same views (a view
    // in one frame only would leave a half-faded symbol: the pair is composed
    // as before instead). Nothing waits; the frames' copies are waited for
    // by the queue (submit_pair).
    void record_hud_removal(ID3D12GraphicsCommandList* list, WorkSlot& slot, const RollingSource& previous_source,
        const RollingSource& current_source, std::span<const D3D12ReprojectionView> target_views,
        ID3D12Resource** previous_resource, ID3D12Resource** current_resource) noexcept {
        hud_pair = {};
        slot.hud_restore_recorded = false; // DCS Control (0055)
        hud_track = {}; // DCS Control (0056)
        if (!hud_enabled() || foveated_feature_bypass() ||
            current_in_place) { // DCS Control (0278): the frame may be on its way to the headset
            return;
        }
        D3D12CockpitMaskFrame* const current = pair_mask_current.get();
        D3D12CockpitMaskFrame* const previous_frame = pair_mask_previous.get();
        const bool current_has = current != nullptr && current->hud && current->hud_texture != nullptr &&
            current->hud_class_texture != nullptr;
        const bool previous_has = previous_frame != nullptr && previous_frame != current && previous_frame->hud &&
            previous_frame->hud_texture != nullptr && previous_frame->hud_class_texture != nullptr;
        const UINT view_count = static_cast<UINT>(target_views.size());
        if (!current_has || !previous_has) {
            if (current_has != previous_has) {
                count_hud_fallback(kHudFallbackNone, view_count);
            }
            return;
        }
        // Every view: both frames with symbology for its eye, or neither.
        UINT active_views = 0;
        for (UINT index = 0; index < view_count; ++index) {
            const D3D12ReprojectionView& target = target_views[index];
            const D3D12ReprojectionView& source = previous_source.views[index];
            const bool now = hud_present_of(current->hud_symbology, target, cockpit_mask_eye(target, index));
            const bool before =
                hud_present_of(previous_frame->hud_symbology, source, cockpit_mask_eye(source, index));
            if (now != before) {
                count_hud_fallback(kHudFallbackNone, view_count);
                return;
            }
            active_views += now ? 1U : 0U;
        }
        if (active_views == 0) {
            return;
        }
        // sRGB views of the frames, the clean copies and the synthetics: the
        // symbology is in the linear light of an sRGB decode.
        const DXGI_FORMAT srgb = hud_srgb_format(view_format);
        bool viewable = hud_srgb_viewable(image_description.Format, srgb);
        for (const Destination& destination : synthetic_destinations) {
            viewable = viewable && destination.resource &&
                hud_srgb_viewable(destination.resource->GetDesc().Format, srgb);
        }
        if (!viewable) {
            // Foveated layers, round 4: said to the other layer, which then
            // leaves its symbology in too (below).
            if (foveated_linked()) {
                foveated_link->refuse_hud(foveated_focus);
            }
            count_hud_fallback(kHudFallbackFormat, view_count);
            return;
        }
        // Foveated layers, round 4: the other layer cannot take its symbology
        // out, so this one does not either: never a cleaned HUD on one layer
        // beside a smeared one on the other.
        if (foveated_linked() && foveated_link->hud_refused(!foveated_focus)) {
            count_hud_fallback(kHudFallbackFormat, view_count);
            return;
        }
        // DCS Control (0055): in place where the history can be drawn into:
        // the pack, the flow and the composition then read the history itself
        // (the resources stay the RollingSources'), put back by
        // record_hud_restore once the compositions and the re-adds are done.
        // DCS Control (0056): which, and why, logged once each (record 3).
        const HudCleanPathReason path_reason = hud_clean_path_reason(previous_source, current_source);
        const bool in_place = path_reason == HudCleanPathReason::none;
        log_hud_clean_path(path_reason);
        if (!ensure_hud_resources(!in_place)) {
            count_hud_fallback(kHudFallbackPasses, view_count);
            return;
        }
        if (in_place) {
            if (!record_hud_removal_in_place(list, slot, previous_source, current_source, *previous_frame, *current)) {
                hud_pair = {};
                count_hud_fallback(kHudFallbackPasses, view_count);
                return;
            }
            hud_pair.active = true;
            hud_pair.next_call = D3D12HudSymbologyPasses::kCallsPerSlot / 2U;
            hud_capture_outcome.cleaned_views = active_views; // DCS Control (0053)
            if (current->counters) {
                current->counters->hud_views.fetch_add(active_views, std::memory_order_relaxed);
            }
            return;
        }
        // Full clean copies already cover the entire image.
        if (pair_hud_display.reserve_views) {
            for (UINT i = 0; i < view_count; ++i) {
                const auto eye = cockpit_mask_eye(target_views[i], i);
                if (eye < 2 && holds_focus_symbols(target_views[i]))
                    helmet_head_lock::trial.ready.fetch_or(pair_hud_display.reserve_views & (4U << eye));
            }
        }
        int previous_entry = -1;
        for (int entry = 0; entry < static_cast<int>(hud_clean.size()); ++entry) {
            if (hud_clean[entry].serial != 0 && hud_clean[entry].serial == previous_source.ticket.serial &&
                hud_clean[entry].mask_seq == previous_frame->mask_seq) {
                previous_entry = entry;
            }
        }
        const bool previous_kept = previous_entry >= 0;
        const int current_entry = previous_kept ? 1 - previous_entry : 0;
        if (!previous_kept) {
            previous_entry = 1;
        }
        const UINT slot_index = static_cast<UINT>(&slot - work_slots.data());
        UINT call = 0;
        const UINT width = static_cast<UINT>(image_description.Width);
        const auto make_clean = [&](const RollingSource& source, HudClean& clean,
                                    const D3D12CockpitMaskFrame& frame) noexcept {
            // Nothing valid in it until the pair is submitted (commit_hud_pair).
            clean.serial = 0;
            ID3D12Resource* const image = source.resource.Get();
            ID3D12Resource* const target = clean.texture.Get();
            const std::array<D3D12_RESOURCE_BARRIER, 2> before_copy{
                transition_barrier(image, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE),
                transition_barrier(target, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST)};
            const std::uint32_t copy_token = copy_time_begin(slot, list, CopyGpuKind::hud); // 0156
            list->ResourceBarrier(static_cast<UINT>(before_copy.size()), before_copy.data());
            list->CopyResource(target, image);
            const std::array<D3D12_RESOURCE_BARRIER, 2> before_draw{
                transition_barrier(image, D3D12_RESOURCE_STATE_COPY_SOURCE,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                transition_barrier(target, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET)};
            list->ResourceBarrier(static_cast<UINT>(before_draw.size()), before_draw.data());
            copy_time_end(slot, list, copy_token, copy_time_bytes(target)); // 0156
            bool ok = true;
            for (UINT index = 0; index < source.view_count; ++index) {
                const UINT eye = cockpit_mask_eye(source.views[index], index);
                if (!hud_present_of(frame.hud_symbology, source.views[index], eye)) {
                    continue;
                }
                const UINT slice = resolved_array_slice(
                    source.views[index], index, source.view_count, image_description.DepthOrArraySize);
                const D3D12ImageRect rect = resolved_rect(source.views[index].image_rect, width,
                    image_description.Height);
                ok = ok && slice != std::numeric_limits<UINT>::max() &&
                    hud_passes->record_removal(list, slot_index, call++, image, target, srgb, slice,
                        HudImageRect{rect.offset_x, rect.offset_y, rect.width, rect.height},
                        hud_input_of(frame.hud_symbology, source.views[index], eye), frame.hud_texture.Get(),
                        frame.hud_class_texture.Get());
            }
            const std::array<D3D12_RESOURCE_BARRIER, 2> after_draw{
                transition_barrier(image, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON),
                transition_barrier(target, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON)};
            list->ResourceBarrier(static_cast<UINT>(after_draw.size()), after_draw.data());
            return ok;
        };
        bool ok = previous_kept || make_clean(previous_source, hud_clean[previous_entry], *previous_frame);
        ok = ok && make_clean(current_source, hud_clean[current_entry], *current);
        if (!ok) {
            // The copies recorded are harmless: nothing reads them.
            count_hud_fallback(kHudFallbackPasses, view_count);
            return;
        }
        hud_pair.active = true;
        hud_track.full_copies = true; // DCS Control (0056)
        hud_pair.previous_entry = previous_entry;
        hud_pair.current_entry = current_entry;
        hud_pair.next_call = D3D12HudSymbologyPasses::kCallsPerSlot / 2U;
        *previous_resource = hud_clean[previous_entry].texture.Get();
        *current_resource = hud_clean[current_entry].texture.Get();
        hud_capture_outcome.cleaned_views = active_views; // DCS Control (0053)
        if (current->counters) {
            current->counters->hud_views.fetch_add(active_views, std::memory_order_relaxed);
        }
    }

    // DCS Control (0049): the nearest real frame's symbology back into each
    // synthetic of the pair (all its outputs), recorded on `list` after the
    // composition: from the current frame from half way on, else from the
    // previous one, never both. Collimated symbology through the head
    // rotation between that frame's camera and the synthetic's (the
    // composition's own camera mapping), helmet symbology where it was.
    // DCS Control (0230): or, with the output's display pose
    // (pair_hud_display), where the runtime's reprojection to that pose puts
    // it back where it was in its own frame (HudRotation::helmet_rotate).
    // DCS Control (0282): the turn the helmet symbology of `output` is looked up
    // through for `eye` (0230/0242/0274), nothing without the output's display
    // pose: the symbology's own, shared with the head-mesh pass, so the
    // monocle stands around its symbols.
    [[nodiscard]] std::optional<helmet_head_lock::Quat> helmet_lookup(
        UINT output, UINT eye, const Quaternion& target) const noexcept {
        if (output >= pair_hud_display.valid.size() || !pair_hud_display.valid[output] || eye >= 2U) {
            return std::nullopt;
        }
        const Quaternion& display = pair_hud_display.eyes[output][eye];
        const Quaternion& real = pair_hud_display.real[eye];
        const helmet_head_lock::Quat r{real.x, real.y, real.z, real.w};
        return helmet_head_lock::lookup({display.x, display.y, display.z, display.w},
            {target.x, target.y, target.z, target.w}, pair_hud_display.relative ? &r : nullptr);
    }

    // DCS Control (0282): the head-mesh pass (frame_synthesis.hlsl, HeadMeshPS)
    // over every synthetic, after its composition and before the symbology
    // goes back in: geometry that moves with the head from the current frame
    // alone, where the symbology stands. `parameters`: the composition's;
    // `slice_blocks`: its descriptor block per slice (the NVIDIA path), else
    // the first. Nothing is recorded without such geometry in the last pairs.
    void record_head_mesh(ID3D12GraphicsCommandList* list, WorkSlot& slot, SynthesisParameters parameters,
        std::span<const D3D12ReprojectionView> target_views, std::uint32_t synthetic_destination_index,
        bool slice_blocks) noexcept {
        if (!pair_head_mesh || !pair_depth_bound || head_mesh_pairs_left == 0U || head_mesh_pipeline == nullptr) {
            return;
        }
        --head_mesh_pairs_left;
        const D3D12_CPU_DESCRIPTOR_HANDLE rtv_start = rtv_heap->GetCPUDescriptorHandleForHeapStart();
        const D3D12_GPU_DESCRIPTOR_HANDLE gpu_start = slot.descriptor_heap->GetGPUDescriptorHandleForHeapStart();
        ID3D12DescriptorHeap* heaps[] = {slot.descriptor_heap.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetGraphicsRootSignature(root_signature.Get());
        list->SetPipelineState(head_mesh_pipeline.Get());
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        parameters.use_game_motion = srgb_view_format(view_format) ? kQualityLinearInputBit : 0U;
        for (UINT output = 0; output < synthetic_output_count(); ++output) {
            if (output_is_current(output)) {
                continue;
            }
            // The whole view (no visibility mask: bit 1 off).
            parameters.synthesis_flags = ((parameters.synthesis_flags & kSynthesisKeptBits) & ~2U) |
                packed_synthesis_fraction(synthetic_output_fraction(output));
            const UINT first_rtv = synthetic_output_first_rtv(output, synthetic_destination_index);
            for (UINT index = 0; index < static_cast<UINT>(target_views.size()); ++index) {
                const UINT slice = resolved_array_slice(
                    target_views[index], index, target_views.size(), image_description.DepthOrArraySize);
                if (index >= kMaxReprojectionViews || pair_depth_constants[index][3] <= 0.5F) {
                    continue;
                }
                parameters.slice = slice;
                parameters.view_index = index;
                helmet_head_lock::Quat turn{};
                if (const auto q = helmet_lookup(
                        output, cockpit_mask_eye(target_views[index], index), target_views[index].pose.orientation)) {
                    turn = *q;
                }
                parameters.game_motion_scale = {turn.x, turn.y};
                parameters.game_motion_jitter_delta = {turn.z, turn.w};
                parameters.game_motion_rect = pair_head_to_previous[index];
                const D3D12_GPU_DESCRIPTOR_HANDLE block = offset_gpu_handle(
                    gpu_start, slice_blocks ? slice * kDescriptorBlockSize : 0U, descriptor_increment);
                list->SetGraphicsRootDescriptorTable(0, block);
                list->SetGraphicsRootDescriptorTable(
                    1, offset_gpu_handle(block, kSrvDescriptorCount, descriptor_increment));
                list->SetGraphicsRoot32BitConstants(2, kSynthesisConstantCount, &parameters, 0);
                const D3D12_CPU_DESCRIPTOR_HANDLE rtv =
                    offset_cpu_handle(rtv_start, first_rtv + slice, rtv_increment);
                list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
                set_viewport_and_scissor(list, target_views[index].image_rect,
                    static_cast<UINT>(image_description.Width), image_description.Height);
                list->DrawInstanced(3, 1, 0, 0);
                if (pair_mask_current != nullptr && pair_mask_current->counters) {
                    pair_mask_current->counters->head_views.fetch_add(1U, std::memory_order_relaxed);
                }
            }
        }
    }

    void record_hud_readd(ID3D12GraphicsCommandList* list, WorkSlot& slot, const RollingSource& previous_source,
        const RollingSource& current_source, std::span<const D3D12ReprojectionView> target_views,
        std::uint32_t synthetic_destination_index) noexcept {
        if (!hud_pair.active || !hud_passes) {
            return;
        }
        D3D12CockpitMaskFrame* const current = pair_mask_current.get();
        D3D12CockpitMaskFrame* const previous_frame = pair_mask_previous.get();
        if (current == nullptr || previous_frame == nullptr) {
            return;
        }
        const DXGI_FORMAT srgb = hud_srgb_format(view_format);
        const UINT slot_index = static_cast<UINT>(&slot - work_slots.data());
        const UINT width = static_cast<UINT>(image_description.Width);
        const UINT view_count = static_cast<UINT>(target_views.size());
        // DCS Control (0054): coverage alpha only where both frames of the
        // pair have it for the eye, and not after it fell from valid to
        // invalid in this symbology generation (HudAlphaLatch: once per pair
        // and eye, before the outputs; the latch logged once, result=23).
        std::array<bool, HudAlphaLatch::kViews> alpha{};
        for (UINT index = 0; index < view_count && index < current_source.view_count; ++index) {
            const UINT eye = cockpit_mask_eye(current_source.views[index], index);
            if (eye >= HudAlphaLatch::kViews ||
                !hud_present_of(current->hud_symbology, current_source.views[index], eye) ||
                !hud_present_of(previous_frame->hud_symbology, current_source.views[index], eye)) {
                continue;
            }
            const HudAlphaLatch::Decision decision = hud_alpha_latch.decide(current->hud_symbology.generation, eye,
                previous_frame->hud_symbology.alpha_valid, current->hud_symbology.alpha_valid);
            alpha[eye] = decision.alpha;
            if (decision.latched_now) {
                bridge_flight_logger().event(BridgeFlightOperation::cockpit_mask, 23,
                    current->hud_symbology.generation,
                    static_cast<std::uint64_t>(eye) | (static_cast<std::uint64_t>(hud_allocation_owner()) << 8U),
                    current->mask_seq);
                if (current->counters) {
                    current->counters->hud_alpha_latched.fetch_add(1U, std::memory_order_relaxed);
                }
            }
        }
        for (UINT output = 0; output < synthetic_output_count(); ++output) {
            const bool from_current = hud_readd_from_current(synthetic_output_fraction(output));
            const D3D12CockpitMaskFrame& frame = from_current ? *current : *previous_frame;
            const RollingSource& source = from_current ? current_source : previous_source;
            // DCS Control (0055): in place, the frame's history is its clean copy.
            ID3D12Resource* const clean = hud_pair.in_place
                ? hud_pair.frames[from_current ? 1U : 0U].frame
                : hud_clean[static_cast<std::size_t>(from_current ? hud_pair.current_entry : hud_pair.previous_entry)]
                      .texture.Get();
            // DCS Control (0210): the current output's image when it is drawn.
            ID3D12Resource* const destination = synthetic_output_resource(output, synthetic_destination_index);
            if (destination == nullptr) {
                continue;
            }
            for (UINT index = 0; index < view_count && index < source.view_count; ++index) {
                const UINT eye = cockpit_mask_eye(source.views[index], index);
                if (!hud_present_of(frame.hud_symbology, source.views[index], eye) ||
                    hud_pair.next_call >= D3D12HudSymbologyPasses::kCallsPerSlot) {
                    continue;
                }
                const UINT slice = resolved_array_slice(
                    target_views[index], index, view_count, image_description.DepthOrArraySize);
                if (slice == std::numeric_limits<UINT>::max()) {
                    continue;
                }
                const D3D12ImageRect rect = resolved_rect(target_views[index].image_rect, width,
                    image_description.Height);
                const CameraMapping mapping =
                    make_camera_mapping(source.views[index], target_views[index], width, image_description.Height);
                HudRotation rotation{};
                rotation.enabled = true;
                rotation.target_to_source = mapping.target_to_source_rotation;
                rotation.target_tangents = mapping.target_tangents;
                rotation.source_tangents = mapping.source_tangents;
                // Foveated layers, round 4: a focus image's field of view
                // moves with the gaze between the two frames, so the helmet
                // symbology of the previous frame (head-locked: the same
                // tangent, not the same pixel) is found by its tangents.
                rotation.helmet_by_tangents = focus_image(source.views[index]) && !from_current;
                // DCS Control (0230): the helmet symbology head-locked on the
                // headset, from the eye's predicted orientation at this
                // output's display time (none: as above).
                rotation.omit_helmet = pair_hud_display.mode == 5 && !output_is_current(output);
                bool helmet_locked = false;
                double helmet_angle = 0.0;
                if (!output_is_current(output) && output < pair_hud_display.valid.size() &&
                    pair_hud_display.valid[output] && eye < 2U) {
                    if (const auto q = helmet_lookup(output, eye, target_views[index].pose.orientation)) { // 0282: shared
                        rotation.helmet_rotate = true;
                        rotation.helmet_to_source = {q->x, q->y, q->z, q->w};
                        rotation.helmet_by_tangents = false;
                        helmet_locked = true;
                        helmet_angle = helmet_head_lock::angle_deg(*q);
                    }
                }
                // DCS Control (0054): the pair's decision, not the frame's own flag.
                const bool with_alpha = eye < alpha.size() && alpha[eye];
                bool helmet_rotated = false; // DCS Control (0230)
                const bool recorded = hud_passes->record_readd(list, slot_index, hud_pair.next_call++, destination,
                    srgb, slice, HudImageRect{rect.offset_x, rect.offset_y, rect.width, rect.height},
                    hud_input_of(frame.hud_symbology, source.views[index], eye), frame.hud_texture.Get(),
                    frame.hud_class_texture.Get(), clean, rotation, with_alpha, &helmet_rotated);
                if (pair_hud_display.trial_time && eye < 2 && output < 2 && recorded && from_current) {
                    const unsigned mode = pair_hud_display.mode;
                    const bool correct = mode == 5 ? rotation.omit_helmet : mode == 4 ? !helmet_rotated :
                        helmet_rotated && (mode == 1 || pair_hud_display.relative);
                    for (unsigned v = eye; correct && v < 4; v += 2) {
                        if ((foveated_linked() || bare_view(source.views[index])) &&
                            (v >= 2) != focus_image(source.views[index])) continue;
                        const auto& m = frame.hud_symbology.views[v];
                        if (!m.present) continue;
                        if (mode == 3 && v >= 2) {
                            const auto full = [](const auto& view) {
                                return view.present && view.window_width == view.out_width &&
                                    view.window_height == view.out_height;
                            };
                            if (!full(m) || !full(previous_frame->hud_symbology.views[v])) continue;
                        }
                        helmet_head_lock::trial.drew[v].store(pair_hud_display.trial_time);
                    }
                }
                if (pair_hud_display.trace_time && eye == 1 && output < 2 && !output_is_current(output) && recorded) {
                    // Baseline lookup also in mode 2/3, to score the same
                    // predicted 0230 split on these very pairs.
                    // DCS Control (0274): c bit 2: the pair's second synthetic.
                    const std::uint64_t second = output == 1 ? 4U : 0U;
                    if (pair_hud_display.valid[output]) {
                        const auto& s = pair_hud_display.eyes[output][1];
                        const auto& t = target_views[index].pose.orientation;
                        if (const auto base = helmet_head_lock::target_to_display({s.x,s.y,s.z,s.w}, {t.x,t.y,t.z,t.w}))
                            bridge_flight_logger().event(BridgeFlightOperation::pose_drift,
                                focus_image(source.views[index]) ? 17 : 16, pair_hud_display.trace_time,
                                helmet_head_lock::pack(*base), second);
                    }
                    const auto& q = rotation.helmet_to_source;
                    const auto actual = helmet_rotated ? helmet_head_lock::Quat{q[0], q[1], q[2], q[3]}
                                                       : helmet_head_lock::Quat{};
                    bridge_flight_logger().event(BridgeFlightOperation::pose_drift,
                        focus_image(source.views[index]) ? 15 : 14, pair_hud_display.trace_time,
                        helmet_head_lock::pack(actual), (helmet_rotated ? 1U : 0U) | (from_current ? 2U : 0U) | second);
                }
                if (recorded && current->counters) {
                    (from_current ? current->counters->hud_from_current : current->counters->hud_from_previous)
                        .fetch_add(1U, std::memory_order_relaxed);
                    // DCS Control (0230): cockpit_mask result=26, only where
                    // the layer runs the head lock (the key off: nothing
                    // counted, no record): head-locked where the pass drew
                    // the rotation, else as before (no pose for the output,
                    // a rotation the pass refused, or nothing to draw).
                    if (helmet_locked && helmet_rotated) {
                        const auto mdeg = static_cast<std::uint64_t>(std::min(helmet_angle * 1000.0, 1.0e9));
                        current->counters->hud_helmet_locked.fetch_add(1U, std::memory_order_relaxed);
                        current->counters->hud_helmet_angle_mdeg.fetch_add(mdeg, std::memory_order_relaxed);
                        std::uint64_t seen = current->counters->hud_helmet_angle_max_mdeg.load(std::memory_order_relaxed);
                        while (mdeg > seen && !current->counters->hud_helmet_angle_max_mdeg.compare_exchange_weak(
                                                  seen, mdeg, std::memory_order_relaxed)) {
                        }
                    } else if (pair_hud_display.requested) {
                        current->counters->hud_helmet_unlocked.fetch_add(1U, std::memory_order_relaxed);
                    }
                    if (with_alpha) { // DCS Control (0054)
                        current->counters->hud_alpha_readds.fetch_add(1U, std::memory_order_relaxed);
                    }
                }
                if (recorded && output < hud_capture_outcome.readds.size()) { // DCS Control (0053)
                    ++hud_capture_outcome.readds[output];
                }
            }
        }
    }

    // DCS Control (0055): an NVIDIA pair that failed after its pack ran (the
    // history cleaned in place) and before its synthesis list (which puts it
    // back): the slot's restore list, queued behind the pack, and a signal
    // the slot is then tracked against. Nothing waits on the CPU.
    // DCS Control (0056): false when there was no list to execute.
    bool restore_hud_after_failure(WorkSlot& slot) noexcept {
        if (!slot.hud_restore_recorded || !slot.hud_restore_command_list) {
            return false;
        }
        ID3D12CommandList* lists[] = {slot.hud_restore_command_list.Get()};
        queue->ExecuteCommandLists(1, lists);
        slot.hud_restore_recorded = false;
        if (next_fence_value != 0 && next_fence_value < std::numeric_limits<std::uint64_t>::max() &&
            SUCCEEDED(queue->Signal(fence.Get(), next_fence_value))) {
            slot.fence_value = next_fence_value;
            last_submitted_fence_value = std::max(last_submitted_fence_value, next_fence_value);
            ++next_fence_value;
        }
        return true;
    }

    // DCS Control (0049): after the pair was submitted, its clean copies hold
    // their frames: the current one's is the next pair's previous.
    void commit_hud_pair(std::uint64_t previous_serial, std::uint64_t previous_mask_seq,
        std::uint64_t current_serial, std::uint64_t current_mask_seq) noexcept {
        if (hud_pair.active && hud_pair.previous_entry >= 0 && hud_pair.current_entry >= 0) {
            hud_clean[static_cast<std::size_t>(hud_pair.previous_entry)].serial = previous_serial;
            hud_clean[static_cast<std::size_t>(hud_pair.previous_entry)].mask_seq = previous_mask_seq;
            hud_clean[static_cast<std::size_t>(hud_pair.current_entry)].serial = current_serial;
            hud_clean[static_cast<std::size_t>(hud_pair.current_entry)].mask_seq = current_mask_seq;
        }
        hud_pair = {};
    }

    // DCS Control (0053): see D3D12HudCaptureOptions.
    void set_hud_capture(const D3D12HudCaptureOptions& options) {
        hud_capture_options = options;
        if (!hud_capture_options.budget) {
            hud_capture_options.budget = std::make_shared<D3D12HudCaptureBudget>();
        }
        if (hud_capture_options.block_name.empty()) {
            hud_capture_options.block_name = hud_symbology_block_name_from_environment();
        }
        hud_capture_reader.reset();
        hud_capture_on = hud_capture_options.limit != 0U && !hud_capture_options.directory.empty();
    }

    // DCS Control (0053): what 0049 did with this pair, for the info file.
    [[nodiscard]] std::string hud_capture_outcome_text(UINT output) const {
        if (!hud_enabled() || foveated_feature_bypass()) {
            return "off (hud_symbology=0" + std::string(nvidia_options.cockpit_mask ? "" : ", cockpit_mask=0") +
                "): nothing taken out or put back";
        }
        if (hud_capture_outcome.cleaned_views != 0U) {
            const UINT readds = output < hud_capture_outcome.readds.size() ? hud_capture_outcome.readds[output] : 0U;
            return "cleaned and re-added (code 20): " + std::to_string(hud_capture_outcome.cleaned_views) +
                " view(s) taken out of both real frames, " + std::to_string(readds) +
                " view(s) put back into this synthetic from the " +
                (hud_readd_from_current(synthetic_output_fraction(output)) ? "current" : "previous") + " frame";
        }
        if (hud_capture_outcome.fallback) {
            static constexpr const char* reasons[] = {"one frame of the pair without symbology there",
                "no sRGB view of the images", "the passes or a clean copy could not be made",
                "the DLSS motion-vector path"};
            const std::uint32_t reason = hud_capture_outcome.reason < 4U ? hud_capture_outcome.reason : 0U;
            return std::string("left as before (code 20 fallback): ") + reasons[reason];
        }
        return "not applied: neither real frame carried symbology";
    }

    // DCS Control (0053): the HUD capture of this pair, recorded on `list`
    // after the composition and the re-add, where the pair's resources
    // stand as the current copy expects them: the real previous frame in
    // COMMON, the real current one in COMMON when 0049 made a clean copy of
    // it (else still readable by the shaders), the synthetics in
    // release_state. Each eye due a set gets its region of the synthetic
    // (one output, alternating at 3X) and of the two real frames (the
    // RollingSources: before any removal) copied into the readback buffer.
    void record_hud_capture(ID3D12GraphicsCommandList* list, const RollingSource& previous_source,
        const RollingSource& current_source, std::span<const D3D12ReprojectionView> target_views,
        std::uint32_t synthetic_destination_index, bool current_cleaned) noexcept {
        if (!hud_capture_on || hud_capture_state != HudCaptureState::idle ||
            hud_capture_writing.load(std::memory_order_acquire)) {
            return;
        }
        try {
            record_hud_capture_sets(list, previous_source, current_source, target_views,
                synthetic_destination_index, current_cleaned);
        } catch (...) {
            hud_capture_sets.clear();
            hud_capture_state = HudCaptureState::idle;
        }
    }

    void record_hud_capture_sets(ID3D12GraphicsCommandList* list, const RollingSource& previous_source,
        const RollingSource& current_source, std::span<const D3D12ReprojectionView> target_views,
        std::uint32_t synthetic_destination_index, bool current_cleaned) {
        D3D12HudCaptureBudget& budget = *hud_capture_options.budget;
        const std::uint64_t now = GetTickCount64();
        const std::uint32_t limit = hud_capture_options.limit;
        const auto due = [&](UINT eye) {
            return budget.taken[eye] < limit &&
                (budget.last_milliseconds[eye] == 0 ||
                    now - budget.last_milliseconds[eye] >= hud_capture_options.interval_ms);
        };
        std::array<bool, 2> eye_due{};
        std::array<std::uint32_t, 2> next_k{};
        {
            std::scoped_lock lock(budget.mutex);
            for (UINT eye = 0; eye < 2U; ++eye) {
                eye_due[eye] = due(eye);
                next_k[eye] = budget.taken[eye] + 1U;
            }
        }
        if (!eye_due[0] && !eye_due[1]) {
            return;
        }
        const UINT width = static_cast<UINT>(image_description.Width);
        const UINT height = image_description.Height;
        const UINT array_size = image_description.DepthOrArraySize;
        D3D12CockpitMaskFrame* const current = pair_mask_current.get();
        D3D12CockpitMaskFrame* const previous_frame = pair_mask_previous.get();
        const std::int64_t display_time = current != nullptr ? current->display_time : 0;
        if (display_time == 0) {
            return; // DCS Control (0055): no mask frame or no display time (loading): no capture
        }
        std::optional<HudSymbologyWindowReader::Result> block;
        const UINT outputs = synthetic_output_count();
        struct Planned {
            UINT eye{};
            UINT view{};
            UINT output{};
            HudImageRect region{};
            HudCaptureSource source{};
            std::uint64_t block_seq{};
            std::array<ID3D12Resource*, 3> resources{};
            std::array<UINT, 3> slices{};
            std::array<D3D12ImageRect, 3> eye_rects{};
        };
        std::vector<Planned> planned;
        std::array<bool, 2> eye_done{};
        const UINT view_count = static_cast<UINT>(target_views.size());
        for (UINT index = 0; index < view_count && index < previous_source.view_count &&
             index < current_source.view_count; ++index) {
            const UINT eye = cockpit_mask_eye(target_views[index], index);
            if (eye >= 2U || !eye_due[eye] || eye_done[eye]) {
                continue;
            }
            const D3D12ImageRect eye_rect = resolved_rect(target_views[index].image_rect, width, height);
            Planned plan{};
            plan.eye = eye;
            plan.view = index;
            // 0049's windows, from the pair's own symbology where it has it.
            if (hud_enabled()) {
                for (D3D12CockpitMaskFrame* frame : {previous_frame, current}) {
                    HudImageRect region{};
                    if (frame != nullptr && frame->hud &&
                        hud_capture_eye_region(frame->hud_symbology, eye, eye_rect.width, eye_rect.height, region)) {
                        plan.region = hud_capture_union(plan.region, region);
                    }
                }
            }
            if (plan.region.width != 0U) {
                plan.source = HudCaptureSource::pair;
                std::scoped_lock lock(budget.mutex); // DCS Control (0055)
                budget.block_seen = true;
            } else {
                // Else the block's header alone (no texture, no heartbeat).
                if (!block) {
                    if (!hud_capture_reader) {
                        hud_capture_reader = std::make_unique<HudSymbologyWindowReader>(hud_capture_options.block_name);
                    }
                    block = hud_capture_reader->read(display_time);
                }
                if (block->block) {
                    {
                        std::scoped_lock lock(budget.mutex); // DCS Control (0055)
                        budget.block_seen = true;
                    }
                    if (!hud_capture_eye_region(block->symbology, eye, eye_rect.width, eye_rect.height, plan.region)) {
                        continue; // no HUD window in this eye: not a capture
                    }
                    plan.source = block->source;
                    plan.block_seq = block->seq;
                } else {
                    // DCS Control (0055): the square only once no block was
                    // found for fallback_after_ms, and never after one was
                    // seen (the loading screen is not a HUD capture).
                    bool allowed = false;
                    {
                        std::scoped_lock lock(budget.mutex);
                        allowed = hud_capture_fallback_allowed(budget.block_seen,
                            budget.block_wait_since_milliseconds, now, hud_capture_options.fallback_after_ms);
                    }
                    if (!allowed) {
                        continue;
                    }
                    plan.region = hud_capture_fallback_region(eye_rect.width, eye_rect.height);
                    plan.source = HudCaptureSource::fallback;
                }
            }
            if (plan.region.width == 0U || plan.region.height == 0U) {
                continue;
            }
            plan.output = outputs == 2U ? (next_k[eye] - 1U) % 2U : 0U;
            ID3D12Resource* const destination = // DCS Control (0210)
                synthetic_output_resource(plan.output, synthetic_destination_index);
            if (destination == nullptr) {
                continue;
            }
            plan.resources = {destination, previous_source.resource.Get(), current_source.resource.Get()};
            const std::array<const D3D12ReprojectionView*, 3> views{
                &target_views[index], &previous_source.views[index], &current_source.views[index]};
            bool usable = true;
            for (std::size_t role = 0; role < 3U; ++role) {
                plan.slices[role] = resolved_array_slice(*views[role], index, view_count, array_size);
                plan.eye_rects[role] = resolved_rect(views[role]->image_rect, width, height);
                usable = usable && plan.resources[role] != nullptr &&
                    plan.slices[role] != std::numeric_limits<UINT>::max() &&
                    hud_capture_bytes_per_pixel(plan.resources[role]->GetDesc().Format) != 0U &&
                    std::uint64_t(plan.region.x) + plan.region.width <= plan.eye_rects[role].width &&
                    std::uint64_t(plan.region.y) + plan.region.height <= plan.eye_rects[role].height;
            }
            if (!usable) {
                continue;
            }
            eye_done[eye] = true;
            planned.push_back(plan);
        }
        if (planned.empty()) {
            return;
        }
        // The readback layout: every image's rows 256-byte aligned, each
        // image 512-byte aligned.
        std::vector<HudCaptureSet> sets;
        UINT64 total = 0;
        for (const Planned& plan : planned) {
            HudCaptureSet set{};
            set.width = plan.region.width;
            set.height = plan.region.height;
            for (std::size_t role = 0; role < 3U; ++role) {
                HudCaptureImage& image = set.images[role];
                image.format = plan.resources[role]->GetDesc().Format;
                image.bytes_per_pixel = hud_capture_bytes_per_pixel(image.format);
                image.row_pitch = (set.width * image.bytes_per_pixel + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1U) &
                    ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1U);
                total = (total + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1U) &
                    ~static_cast<UINT64>(D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1U);
                image.offset = total;
                total += static_cast<UINT64>(image.row_pitch) * set.height;
            }
            sets.push_back(std::move(set));
        }
        if (!hud_capture_readback || hud_capture_readback_size < total) {
            hud_capture_readback.Reset();
            hud_capture_readback_size = 0;
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_READBACK;
            heap.CreationNodeMask = queue->GetDesc().NodeMask == 0 ? 1U : queue->GetDesc().NodeMask;
            heap.VisibleNodeMask = heap.CreationNodeMask;
            const D3D12_RESOURCE_DESC description = buffer_description(total, D3D12_RESOURCE_FLAG_NONE);
            if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(hud_capture_readback.GetAddressOf())))) {
                hud_capture_readback.Reset();
                return;
            }
            hud_capture_readback->SetName(L"OFXR HUD Capture Readback");
            hud_capture_readback_size = total;
            log_hud_allocation(HudAllocationKind::capture_readback, description, 1U, // DCS Control (0054)
                D3D12_HEAP_TYPE_READBACK);
        }
        // Claim the sets (k is the eye's set number of N).
        std::array<std::uint32_t, 2> k{};
        {
            std::scoped_lock lock(budget.mutex);
            for (const Planned& plan : planned) {
                if (!due(plan.eye)) {
                    return;
                }
            }
            for (const Planned& plan : planned) {
                k[plan.eye] = ++budget.taken[plan.eye];
                budget.last_milliseconds[plan.eye] = now;
            }
        }
        // The resources' states as the current copy expects them here, to
        // copy sources and back. A destination named twice is moved once.
        std::vector<D3D12_RESOURCE_BARRIER> to_copy;
        const auto add_state = [&](ID3D12Resource* resource, D3D12_RESOURCE_STATES state) {
            for (const D3D12_RESOURCE_BARRIER& barrier : to_copy) {
                if (barrier.Transition.pResource == resource) {
                    return;
                }
            }
            to_copy.push_back(transition_barrier(resource, state, D3D12_RESOURCE_STATE_COPY_SOURCE));
        };
        for (const Planned& plan : planned) {
            add_state(plan.resources[0], release_state);
            add_state(plan.resources[1], D3D12_RESOURCE_STATE_COMMON);
            add_state(plan.resources[2], current_cleaned ? D3D12_RESOURCE_STATE_COMMON : kShaderReadState);
        }
        std::vector<D3D12_RESOURCE_BARRIER> back(to_copy);
        for (D3D12_RESOURCE_BARRIER& barrier : back) {
            std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        }
        dred_marker(list, "OFXR HUD capture");
        list->ResourceBarrier(static_cast<UINT>(to_copy.size()), to_copy.data());
        static constexpr const char* roles[] = {"synth", "prev", "cur"};
        static constexpr const char* sources[] = {"the pair's own symbology (0049, hud_symbology on)",
            "the symbology block's slot of this frame (header read only)",
            "the symbology block's newest slot (none of this frame; header read only)",
            "no symbology block: a centred 1024 square"};
        const bool symbology = hud_enabled();
        for (std::size_t index = 0; index < planned.size(); ++index) {
            const Planned& plan = planned[index];
            HudCaptureSet& set = sets[index];
            for (std::size_t role = 0; role < 3U; ++role) {
                const HudCaptureImage& image = set.images[role];
                D3D12_TEXTURE_COPY_LOCATION source{};
                source.pResource = plan.resources[role];
                source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                // DCS Control (0063): an array slice's mip 0 is subresource
                // slice x MipLevels (the slice alone named a mip of slice 0
                // on a swapchain with mips).
                source.SubresourceIndex =
                    plan.slices[role] * std::max<UINT>(plan.resources[role]->GetDesc().MipLevels, 1U);
                D3D12_TEXTURE_COPY_LOCATION destination{};
                destination.pResource = hud_capture_readback.Get();
                destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                destination.PlacedFootprint.Offset = image.offset;
                destination.PlacedFootprint.Footprint = {image.format, set.width, set.height, 1, image.row_pitch};
                const D3D12ImageRect& rect = plan.eye_rects[role];
                const D3D12_BOX box{rect.offset_x + plan.region.x, rect.offset_y + plan.region.y, 0,
                    rect.offset_x + plan.region.x + set.width, rect.offset_y + plan.region.y + set.height, 1};
                list->CopyTextureRegion(&destination, 0, 0, 0, &source, &box);
            }
            const std::uint32_t k_value = k[plan.eye];
            const UINT cadence = outputs + 1U;
            const bool cleaned = hud_capture_outcome.cleaned_views != 0U;
            set.stem = "hud-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(plan.eye) + "-" +
                std::to_string(display_time) + "-k" + std::to_string(k_value) + "of" + std::to_string(limit) +
                "-sym" + (symbology ? "1" : "0");
            char fraction[32]{};
            std::snprintf(fraction, sizeof(fraction), "%.4f", synthetic_output_fraction(plan.output));
            std::string info;
            info += "stem: " + set.stem + "\n";
            info += "display_time_ns: " + std::to_string(display_time) +
                " (the current real frame's XrTime; 0 unknown)\n";
            info += "k/N: " + std::to_string(k_value) + "/" + std::to_string(limit) +
                " (this eye's capture set k of hud_capture=N)\n";
            info += "cadence: " + std::to_string(cadence) + "X; this synthetic is " + std::to_string(plan.output + 1U) +
                " of the pair's " + std::to_string(outputs) + ", at fraction " + fraction +
                " between prev (0) and cur (1)\n";
            info += std::string("hud_symbology: ") + (symbology ? "1" : "0") + " (cockpit_mask " +
                (nvidia_options.cockpit_mask ? "1" : "0") + ")\n";
            info += "eye: " + std::to_string(plan.eye) + " (view " + std::to_string(plan.view) + ")\n";
            info += "region: x=" + std::to_string(plan.region.x) + " y=" + std::to_string(plan.region.y) +
                " w=" + std::to_string(set.width) + " h=" + std::to_string(set.height) +
                " (eye pixels, from the eye image's top left)\n";
            info += "eye_image: " + std::to_string(plan.eye_rects[0].width) + "x" +
                std::to_string(plan.eye_rects[0].height) + " at " + std::to_string(plan.eye_rects[0].offset_x) + "," +
                std::to_string(plan.eye_rects[0].offset_y) + ", array slice " + std::to_string(plan.slices[0]) +
                " of the swapchain image\n";
            info += std::string("region_source: ") + sources[static_cast<std::uint32_t>(plan.source)];
            if (plan.source == HudCaptureSource::block_frame || plan.source == HudCaptureSource::block_newest) {
                info += ", slot seq " + std::to_string(plan.block_seq);
            }
            info += "\n";
            info += "swapchain_format: " + hud_capture_format_name(image_description.Format) + ", viewed as " +
                hud_capture_format_name(view_format) + "\n";
            for (std::size_t role = 0; role < 3U; ++role) {
                info += std::string("format_") + roles[role] + ": " +
                    hud_capture_format_name(set.images[role].format) + "\n";
            }
            info += std::string("encoding: ") + hud_capture_encoding(view_format) + "\n";
            info += std::string("file: ") +
                (hud_capture_bmp_order(set.images[0].format) != 0
                        ? "24-bit BMP, bottom-up; each pixel's stored R, G, B bytes (alpha dropped), not converted"
                        : ".raw, top-down rows of the stored texels, tightly packed") +
                "\n";
            info += "hud_0049: " + hud_capture_outcome_text(plan.output) + "\n";
            set.info = std::move(info);
            set.log_a = static_cast<std::uint64_t>(display_time);
            set.log_b = static_cast<std::uint64_t>(plan.eye & 0xffU) |
                (static_cast<std::uint64_t>(k_value & 0xffffU) << 8U) |
                (static_cast<std::uint64_t>(limit & 0xffffU) << 24U) |
                (static_cast<std::uint64_t>(symbology ? 1U : 0U) << 40U) |
                (static_cast<std::uint64_t>(static_cast<std::uint32_t>(plan.source) & 7U) << 41U) |
                (static_cast<std::uint64_t>(cleaned ? 1U : 0U) << 44U) |
                (static_cast<std::uint64_t>((plan.output + 1U) & 0xfU) << 48U) |
                (static_cast<std::uint64_t>(cadence & 0xfU) << 52U);
            set.log_c = static_cast<std::uint64_t>(plan.region.x & 0xffffU) |
                (static_cast<std::uint64_t>(plan.region.y & 0xffffU) << 16U) |
                (static_cast<std::uint64_t>(set.width & 0xffffU) << 32U) |
                (static_cast<std::uint64_t>(set.height & 0xffffU) << 48U);
        }
        list->ResourceBarrier(static_cast<UINT>(back.size()), back.data());
        hud_capture_sets = std::move(sets);
        hud_capture_state = HudCaptureState::recorded;
    }

    // DCS Control (0053): after the pair's submission: its capture waits for
    // `fence_value`, or is dropped with a submission that failed.
    void commit_hud_capture(bool submitted, std::uint64_t fence_value) noexcept {
        if (hud_capture_state != HudCaptureState::recorded) {
            return;
        }
        if (submitted && fence_value != 0) {
            hud_capture_state = HudCaptureState::pending;
            hud_capture_fence = fence_value;
        } else {
            hud_capture_sets.clear();
            hud_capture_state = HudCaptureState::idle;
        }
    }

    // DCS Control (0053): a capture recorded into a pair that never got
    // submitted (an error path) is dropped before the next one records.
    void drop_unsubmitted_hud_capture() noexcept {
        if (hud_capture_state == HudCaptureState::recorded) {
            hud_capture_sets.clear();
            hud_capture_state = HudCaptureState::idle;
        }
    }

    // DCS Control (0053): the pending capture, once its fence passed (`ready`:
    // the caller knows it did): a flight-log record per set here, the
    // readback mapped and the files written on a thread of its own. Nothing
    // waits.
    void write_hud_captures(bool ready) noexcept {
        if (hud_capture_state != HudCaptureState::pending || !hud_capture_readback) {
            return;
        }
        if (!ready && fence_status(fence.Get(), hud_capture_fence) != S_OK) {
            return;
        }
        if (hud_capture_thread.joinable()) {
            if (hud_capture_writing.load(std::memory_order_acquire)) {
                return;
            }
            hud_capture_thread.join();
        }
        hud_capture_state = HudCaptureState::idle;
        try {
            auto sets = std::make_shared<std::vector<HudCaptureSet>>(std::move(hud_capture_sets));
            hud_capture_sets.clear();
            for (const HudCaptureSet& set : *sets) {
                bridge_flight_logger().event(
                    BridgeFlightOperation::cockpit_mask, 21, set.log_a, set.log_b, set.log_c);
            }
            hud_capture_writing.store(true, std::memory_order_release);
            hud_capture_thread = std::thread(
                [this, sets, readback = hud_capture_readback, size = hud_capture_readback_size,
                    directory = hud_capture_options.directory] {
                    void* mapped = nullptr;
                    const D3D12_RANGE read_range{0, static_cast<SIZE_T>(size)};
                    if (SUCCEEDED(readback->Map(0, &read_range, &mapped)) && mapped != nullptr) {
                        static constexpr const wchar_t* roles[] = {L"-synth", L"-prev", L"-cur"};
                        try {
                            for (const HudCaptureSet& set : *sets) {
                                const std::wstring stem(set.stem.begin(), set.stem.end());
                                for (std::size_t role = 0; role < 3U; ++role) {
                                    const HudCaptureImage& image = set.images[role];
                                    const int order = hud_capture_bmp_order(image.format);
                                    static_cast<void>(hud_capture_write_file(
                                        directory / (stem + roles[role] + (order != 0 ? L".bmp" : L".raw")),
                                        hud_capture_image_file(static_cast<const std::uint8_t*>(mapped) + image.offset,
                                            set.width, set.height, image.row_pitch, image.bytes_per_pixel, order)));
                                }
                                static_cast<void>(hud_capture_write_file(directory / (stem + L"-info.txt"),
                                    std::vector<std::uint8_t>(set.info.begin(), set.info.end())));
                            }
                        } catch (...) {
                        }
                        const D3D12_RANGE no_write{0, 0};
                        readback->Unmap(0, &no_write);
                    }
                    hud_capture_writing.store(false, std::memory_order_release);
                });
        } catch (...) {
            hud_capture_sets.clear();
            hud_capture_writing.store(false, std::memory_order_release);
        }
    }

    [[nodiscard]] HRESULT create_work_slots(UINT node_mask) noexcept {

        descriptor_increment = device->GetDescriptorHandleIncrementSize(
            D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        if (descriptor_increment == 0) {
            return E_FAIL;
        }

        for (WorkSlot& slot : work_slots) {
            slot.timing_query_base = static_cast<UINT>(
                &slot - work_slots.data()) * kTimestampCount;
            HRESULT result = device->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(slot.allocator.GetAddressOf()));
            if (FAILED(result)) {
                return result;
            }
            result = device->CreateCommandList(
                node_mask,
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                slot.allocator.Get(),
                nullptr,
                IID_PPV_ARGS(slot.command_list.GetAddressOf()));
            if (FAILED(result)) {
                return result;
            }
            // Stable DRED names let the host identify which bridge phase was executing when
            // a GPU device removal occurred. They have no effect on command recording/order.
            slot.command_list->SetName(L"OFXR Pack and Composite");
            result = slot.command_list->Close();
            if (FAILED(result)) {
                return result;
            }
            result = device->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(slot.current_copy_allocator.GetAddressOf()));
            if (FAILED(result)) {
                return result;
            }
            result = device->CreateCommandList(
                node_mask,
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                slot.current_copy_allocator.Get(),
                nullptr,
                IID_PPV_ARGS(slot.current_copy_command_list.GetAddressOf()));
            if (FAILED(result)) {
                return result;
            }
            result = slot.current_copy_command_list->Close();
            if (FAILED(result)) {
                return result;
            }
            if (backend == D3D12OpticalFlowBackend::nvidia) {
                result = device->CreateCommandAllocator(
                    D3D12_COMMAND_LIST_TYPE_DIRECT,
                    IID_PPV_ARGS(slot.synthesis_allocator.GetAddressOf()));
                if (FAILED(result)) {
                    return result;
                }
                result = device->CreateCommandList(
                    node_mask,
                    D3D12_COMMAND_LIST_TYPE_DIRECT,
                    slot.synthesis_allocator.Get(),
                    nullptr,
                    IID_PPV_ARGS(slot.synthesis_command_list.GetAddressOf()));
                if (FAILED(result)) {
                    return result;
                }
                slot.synthesis_command_list->SetName(L"OFXR NVIDIA Synthesis");
                result = slot.synthesis_command_list->Close();
                if (FAILED(result)) {
                    return result;
                }
                // DCS VR Control (0010).
                result = device->CreateCommandAllocator(
                    D3D12_COMMAND_LIST_TYPE_DIRECT,
                    IID_PPV_ARGS(slot.cursor_allocator.GetAddressOf()));
                if (FAILED(result)) {
                    return result;
                }
                result = device->CreateCommandList(
                    node_mask,
                    D3D12_COMMAND_LIST_TYPE_DIRECT,
                    slot.cursor_allocator.Get(),
                    nullptr,
                    IID_PPV_ARGS(slot.cursor_command_list.GetAddressOf()));
                if (FAILED(result)) {
                    return result;
                }
                slot.cursor_command_list->SetName(L"OFXR Smooth Cursor");
                result = slot.cursor_command_list->Close();
                if (FAILED(result)) {
                    return result;
                }
            }

            D3D12_DESCRIPTOR_HEAP_DESC descriptor_description{};
            descriptor_description.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            descriptor_description.NumDescriptors = kDescriptorCount +
                (dcs_motion_enabled() ? kDescriptorBlockSize : 0U) + // 0033's place, reserved (0057)
                (dcs_motion_enabled() ? kDescriptorBlockSize : 0U) + // DCS Control (0036)
                kUavDescriptorCount; // HUD fix: the still mask's passes' UAVs (still_mask_uav_base)
            descriptor_description.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            descriptor_description.NodeMask = node_mask;
            result = device->CreateDescriptorHeap(
                &descriptor_description,
                IID_PPV_ARGS(slot.descriptor_heap.GetAddressOf()));
            if (FAILED(result)) {
                return result;
            }
            const D3D12_CPU_DESCRIPTOR_HANDLE cpu_start =
                slot.descriptor_heap->GetCPUDescriptorHandleForHeapStart();
            // DCS Control (0031): no cockpit mask until a pair binds one.
            write_cockpit_mask_view(slot, false);
            write_cockpit_mask_block(slot, nullptr, nullptr);
            write_still_mask_views(slot); // HUD fix: none until a pair builds one

            // DCS VR Control (0008): the visibility mask's vertices, the
            // same view in every block.
            {
                D3D12_HEAP_PROPERTIES upload_heap{};
                upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
                upload_heap.CreationNodeMask = node_mask == 0 ? 1U : node_mask;
                upload_heap.VisibleNodeMask = upload_heap.CreationNodeMask;
                D3D12_RESOURCE_DESC buffer{};
                buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                buffer.Width = static_cast<UINT64>(kMaxReprojectionViews) *
                    kMaskVerticesPerView * 2U * sizeof(float);
                buffer.Height = 1;
                buffer.DepthOrArraySize = 1;
                buffer.MipLevels = 1;
                buffer.SampleDesc.Count = 1;
                buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                slot.mask_vertices.Reset();
                slot.mask_mapped = nullptr;
                result = device->CreateCommittedResource(
                    &upload_heap,
                    D3D12_HEAP_FLAG_NONE,
                    &buffer,
                    D3D12_RESOURCE_STATE_GENERIC_READ,
                    nullptr,
                    IID_PPV_ARGS(slot.mask_vertices.GetAddressOf()));
                if (FAILED(result)) {
                    return result;
                }
                void* mapped = nullptr;
                const D3D12_RANGE no_read{0, 0};
                result = slot.mask_vertices->Map(0, &no_read, &mapped);
                if (FAILED(result)) {
                    return result;
                }
                slot.mask_mapped = static_cast<float*>(mapped);
                D3D12_SHADER_RESOURCE_VIEW_DESC mask_view{};
                mask_view.Format = DXGI_FORMAT_UNKNOWN;
                mask_view.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                mask_view.Shader4ComponentMapping =
                    D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                mask_view.Buffer.FirstElement = 0;
                mask_view.Buffer.NumElements =
                    kMaxReprojectionViews * kMaskVerticesPerView;
                mask_view.Buffer.StructureByteStride = 2U * sizeof(float);
                for (UINT block = 0; block < kMaxReprojectionViews; ++block) {
                    device->CreateShaderResourceView(
                        slot.mask_vertices.Get(),
                        &mask_view,
                        offset_cpu_handle(
                            cpu_start,
                            block * kDescriptorBlockSize + kMaskSrvDescriptor,
                            descriptor_increment));
                }
            }

            // DCS VR Control (0010): the smooth cursor's templates and state,
            // the same views in every block.
            {
                D3D12_SHADER_RESOURCE_VIEW_DESC templates_view{};
                templates_view.Format = DXGI_FORMAT_UNKNOWN;
                templates_view.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                templates_view.Shader4ComponentMapping =
                    D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                templates_view.Buffer.FirstElement = 0;
                templates_view.Buffer.NumElements = kCursorTemplateWords;
                templates_view.Buffer.StructureByteStride = sizeof(std::uint32_t);
                D3D12_SHADER_RESOURCE_VIEW_DESC state_view{};
                state_view.Format = DXGI_FORMAT_R32_TYPELESS;
                state_view.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                state_view.Shader4ComponentMapping =
                    D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                state_view.Buffer.FirstElement = 0;
                state_view.Buffer.NumElements = kCursorStateWords;
                state_view.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
                for (UINT block = 0; block < kMaxReprojectionViews; ++block) {
                    device->CreateShaderResourceView(
                        cursor_templates.Get(),
                        &templates_view,
                        offset_cpu_handle(
                            cpu_start,
                            block * kDescriptorBlockSize + kCursorTemplateSrvDescriptor,
                            descriptor_increment));
                    device->CreateShaderResourceView(
                        cursor_state.Get(),
                        &state_view,
                        offset_cpu_handle(
                            cpu_start,
                            block * kDescriptorBlockSize + kCursorStateSrvDescriptor,
                            descriptor_increment));
                }
            }

            D3D12_SHADER_RESOURCE_VIEW_DESC srv_description{};
            srv_description.Shader4ComponentMapping =
                D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv_description.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv_description.Texture2D.MostDetailedMip = 0;
            srv_description.Texture2D.MipLevels = 1;
            srv_description.Texture2D.PlaneSlice = 0;
            srv_description.Texture2D.ResourceMinLODClamp = 0.0F;
            D3D12_UNORDERED_ACCESS_VIEW_DESC uav_description{};
            uav_description.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            uav_description.Texture2D.MipSlice = 0;
            uav_description.Texture2D.PlaneSlice = 0;
            if (backend == D3D12OpticalFlowBackend::nvidia) {
                for (UINT eye_index = 0;
                     eye_index < image_description.DepthOrArraySize;
                     ++eye_index) {
                    const UINT base = eye_index * kDescriptorBlockSize;
                    NvidiaEyeResources& eye = slot.nvidia_eyes[eye_index];
                    srv_description.Format = DXGI_FORMAT_R16G16_SINT;
                    device->CreateShaderResourceView(
                        eye.flow.Get(),
                        &srv_description,
                        offset_cpu_handle(
                            cpu_start,
                            base + 2,
                            descriptor_increment));
                    srv_description.Format = DXGI_FORMAT_R8_UINT;
                    device->CreateShaderResourceView(
                        eye.cost.Get(),
                        &srv_description,
                        offset_cpu_handle(
                            cpu_start,
                            base + 3,
                            descriptor_increment));
                    srv_description.Format = DXGI_FORMAT_R16G16_SINT;
                    device->CreateShaderResourceView(
                        nvidia_options.bidirectional
                            ? eye.backward_flow.Get()
                            : nullptr,
                        &srv_description,
                        offset_cpu_handle(
                            cpu_start,
                            base + 4,
                            descriptor_increment));
                    srv_description.Format = DXGI_FORMAT_R8_UINT;
                    device->CreateShaderResourceView(
                        nvidia_options.bidirectional
                            ? eye.backward_cost.Get()
                            : nullptr,
                        &srv_description,
                        offset_cpu_handle(
                            cpu_start,
                            base + 5,
                            descriptor_increment));
                    uav_description.Format = nvidia_input_format;
                    device->CreateUnorderedAccessView(
                        nullptr,
                        nullptr,
                        &uav_description,
                        offset_cpu_handle(
                            cpu_start,
                            base + kSrvDescriptorCount,
                            descriptor_increment));
                    device->CreateUnorderedAccessView(
                        eye.previous_input.Get(),
                        nullptr,
                        &uav_description,
                        offset_cpu_handle(
                            cpu_start,
                            base + kSrvDescriptorCount + 1,
                            descriptor_increment));
                    device->CreateUnorderedAccessView(
                        eye.current_input.Get(),
                        nullptr,
                        &uav_description,
                        offset_cpu_handle(
                            cpu_start,
                            base + kSrvDescriptorCount + 2,
                            descriptor_increment));
                }
            } else {
                srv_description.Format = DXGI_FORMAT_R16G16_SINT;
                device->CreateShaderResourceView(
                    optical_flow_vector.Get(),
                    &srv_description,
                    offset_cpu_handle(cpu_start, 2, descriptor_increment));
                srv_description.Format = DXGI_FORMAT_R32_UINT;
                device->CreateShaderResourceView(
                    optical_flow_scene_change.Get(),
                    &srv_description,
                    offset_cpu_handle(cpu_start, 3, descriptor_increment));
                srv_description.Format = DXGI_FORMAT_R16G16_SINT;
                device->CreateShaderResourceView(
                    optical_flow_vector.Get(),
                    &srv_description,
                    offset_cpu_handle(cpu_start, 4, descriptor_increment));
                srv_description.Format = DXGI_FORMAT_R32_UINT;
                device->CreateShaderResourceView(
                    optical_flow_scene_change.Get(),
                    &srv_description,
                    offset_cpu_handle(cpu_start, 5, descriptor_increment));
                uav_description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                device->CreateUnorderedAccessView(
                    packed_color.Get(),
                    nullptr,
                    &uav_description,
                    offset_cpu_handle(
                        cpu_start,
                        kSrvDescriptorCount,
                        descriptor_increment));
            }
            D3D12_SHADER_RESOURCE_VIEW_DESC null_motion{};
            null_motion.Format = DXGI_FORMAT_R16G16_FLOAT;
            null_motion.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            null_motion.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            null_motion.Texture2DArray.MostDetailedMip = 0;
            null_motion.Texture2DArray.MipLevels = 1;
            null_motion.Texture2DArray.FirstArraySlice = 0;
            null_motion.Texture2DArray.ArraySize = 1;
            const UINT block_count = backend == D3D12OpticalFlowBackend::nvidia
                ? image_description.DepthOrArraySize
                : 1U;
            for (UINT block = 0; block < block_count; ++block) {
                device->CreateShaderResourceView(nullptr, &null_motion,
                    offset_cpu_handle(cpu_start,
                        block * kDescriptorBlockSize + 6U,
                        descriptor_increment));
            }
            // DCS Control (0036): DCS's motion vectors' views (nulls without).
            write_dcs_motion_views(slot);
        }
        return S_OK;
    }

    [[nodiscard]] HRESULT create_rtv_heap(UINT node_mask) noexcept {
        // Synthetic destinations first, then current: the current ones exist
        // only so the diagnostic marker can be drawn on the real frame, which
        // is otherwise indistinguishable from a frame that never arrived.
        const UINT64 descriptor_count =
            static_cast<UINT64>(synthetic_destinations.size() +
                current_destinations.size()) *
            image_description.DepthOrArraySize;
        if (descriptor_count == 0 ||
            descriptor_count > std::numeric_limits<UINT>::max()) {
            return E_INVALIDARG;
        }

        D3D12_DESCRIPTOR_HEAP_DESC description{};
        description.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        description.NumDescriptors = static_cast<UINT>(descriptor_count);
        description.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        description.NodeMask = node_mask;
        HRESULT result = device->CreateDescriptorHeap(
            &description,
            IID_PPV_ARGS(rtv_heap.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }
        rtv_increment = device->GetDescriptorHandleIncrementSize(
            D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        if (rtv_increment == 0) {
            return E_FAIL;
        }

        D3D12_RENDER_TARGET_VIEW_DESC rtv_description{};
        rtv_description.Format = view_format;
        rtv_description.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
        rtv_description.Texture2DArray.MipSlice = 0;
        rtv_description.Texture2DArray.ArraySize = 1;
        rtv_description.Texture2DArray.PlaneSlice = 0;
        const D3D12_CPU_DESCRIPTOR_HANDLE start =
            rtv_heap->GetCPUDescriptorHandleForHeapStart();
        UINT descriptor_index = 0;
        for (const Destination& destination : synthetic_destinations) {
            for (UINT slice = 0; slice < image_description.DepthOrArraySize;
                 ++slice) {
                rtv_description.Texture2DArray.FirstArraySlice = slice;
                device->CreateRenderTargetView(
                    destination.resource.Get(),
                    &rtv_description,
                    offset_cpu_handle(start, descriptor_index, rtv_increment));
                ++descriptor_index;
            }
        }
        current_rtv_base = descriptor_index;
        for (const Destination& destination : current_destinations) {
            for (UINT slice = 0; slice < image_description.DepthOrArraySize;
                 ++slice) {
                rtv_description.Texture2DArray.FirstArraySlice = slice;
                device->CreateRenderTargetView(
                    destination.resource.Get(),
                    &rtv_description,
                    offset_cpu_handle(start, descriptor_index, rtv_increment));
                ++descriptor_index;
            }
        }
        return S_OK;
    }

    // DCS Control (0034): see D3D12FrameSynthesizer::add_synthetic_destinations.
    // The render target views are made again for the longer list (they are
    // read when a list is recorded, never later, so the old heap can go).
    [[nodiscard]] HRESULT add_synthetic_destinations(
        std::span<ID3D12Resource* const> images) noexcept {
        if (device == nullptr || queue == nullptr || images.empty()) {
            return E_INVALIDARG;
        }
        const auto known = [this](ID3D12Resource* resource) noexcept {
            const auto same = [resource](const Destination& destination) noexcept {
                return destination.resource.Get() == resource;
            };
            return std::any_of(current_destinations.begin(), current_destinations.end(), same) ||
                std::any_of(synthetic_destinations.begin(), synthetic_destinations.end(), same);
        };
        for (std::size_t index = 0; index < images.size(); ++index) {
            ID3D12Resource* const image = images[index];
            if (image == nullptr || !same_adapter(device.Get(), image) ||
                !copy_compatible(image_description, image->GetDesc()) ||
                !compatible_view_format(image->GetDesc().Format, view_format) ||
                (image->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) == 0 ||
                known(image) ||
                std::find(images.begin(), images.begin() + static_cast<std::ptrdiff_t>(index), image) !=
                    images.begin() + static_cast<std::ptrdiff_t>(index)) {
                return E_INVALIDARG;
            }
        }
        try {
            const std::size_t kept = synthetic_destinations.size();
            const ComPtr<ID3D12DescriptorHeap> kept_heap = rtv_heap;
            const UINT kept_base = current_rtv_base;
            for (ID3D12Resource* image : images) {
                Destination destination{};
                destination.resource = image;
                synthetic_destinations.push_back(std::move(destination));
            }
            rtv_heap.Reset();
            const HRESULT result = create_rtv_heap(queue->GetDesc().NodeMask);
            if (FAILED(result)) {
                synthetic_destinations.resize(kept);
                rtv_heap = kept_heap;
                current_rtv_base = kept_base;
                return result;
            }
            return S_OK;
        } catch (...) {
            return E_OUTOFMEMORY;
        }
    }

    // The flow input's size at `input_scale` (packed_width and the rest).
    [[nodiscard]] HRESULT set_flow_input_size(D3D12OpticalFlowInputScale input_scale) noexcept {
        const bool separate_nvidia_eyes =
            backend == D3D12OpticalFlowBackend::nvidia;
        // One input scale for whichever backend is running. The FidelityFX
        // path packs both eyes into one texture, so its stride and packed
        // height come from the scaled per-eye height, not the source.
        const NvidiaInputScaleRatio scale =
            nvidia_input_scale_ratio(input_scale);
        const auto scaled = [&](UINT64 value) -> UINT64 {
            return (value * scale.numerator + scale.denominator - 1U) /
                scale.denominator;
        };
        const UINT64 flow_input_width = scaled(image_description.Width);
        const UINT64 flow_input_height =
            scaled(image_description.Height);
        const UINT64 stride = separate_nvidia_eyes
            ? 0U
            : (flow_input_height + kEyeGapPixels +
               flow_block_size - 1U) /
                  flow_block_size * flow_block_size;
        const UINT64 unaligned_packed_height = separate_nvidia_eyes
            ? flow_input_height
            : stride * (image_description.DepthOrArraySize - 1U) +
                  flow_input_height;
        const UINT64 packed_height_value = std::max<UINT64>(
            (unaligned_packed_height + flow_block_size - 1U) /
                flow_block_size * flow_block_size,
            kMinimumFlowDimension);
        const UINT64 packed_width_value = std::max<UINT64>(
            (flow_input_width + flow_block_size - 1U) /
                flow_block_size * flow_block_size,
            kMinimumFlowDimension);
        if ((!separate_nvidia_eyes &&
             image_description.Height >
                 D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION - kEyeGapPixels) ||
            stride > std::numeric_limits<UINT>::max() ||
            unaligned_packed_height > std::numeric_limits<UINT>::max() ||
            packed_width_value > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            packed_height_value > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION) {
            return E_INVALIDARG;
        }
        packed_width = static_cast<UINT>(packed_width_value);
        packed_height = static_cast<UINT>(packed_height_value);
        packed_eye_stride = static_cast<UINT>(stride);
        flow_input_scale = input_scale;
        return S_OK;
    }

    [[nodiscard]] HRESULT initialize(
        ID3D12Device* input_device,
        ID3D12CommandQueue* input_queue,
        std::shared_ptr<D3D12SwapchainHistory> input_history,
        std::span<ID3D12Resource* const> input_current_images,
        std::span<ID3D12Resource* const> input_synthetic_images,
        DXGI_FORMAT input_view_format,
        D3D12_RESOURCE_STATES input_release_state,
        D3D12OpticalFlowBackend input_backend,
        D3D12NvidiaOpticalFlowOptions input_nvidia_options,
        bool enable_nvidia_gpu_timing) {
        if (input_device == nullptr || input_queue == nullptr ||
            input_history == nullptr || !input_history->initialized() ||
            input_current_images.empty() || input_synthetic_images.empty() ||
            (input_release_state != D3D12_RESOURCE_STATE_RENDER_TARGET &&
             input_release_state != D3D12_RESOURCE_STATE_COMMON) ||
            input_queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT ||
            !same_device(input_device, input_queue) ||
            (input_backend != D3D12OpticalFlowBackend::fidelity_fx &&
             input_backend != D3D12OpticalFlowBackend::nvidia)) {
            return E_INVALIDARG;
        }

        ID3D12Resource* const first = input_current_images.front();
        if (first == nullptr || !same_adapter(input_device, first)) {
            return E_INVALIDARG;
        }
        const D3D12_RESOURCE_DESC description = first->GetDesc();
        if (description.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
            description.Width == 0 ||
            description.Width > static_cast<UINT64>(std::numeric_limits<LONG>::max()) ||
            description.Height == 0 ||
            description.Height > static_cast<UINT>(std::numeric_limits<LONG>::max()) ||
            description.DepthOrArraySize == 0 ||
            description.DepthOrArraySize > kMaxReprojectionViews ||
            description.MipLevels != 1 ||
            description.SampleDesc.Count != 1 ||
            description.SampleDesc.Quality != 0 ||
            (description.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) == 0 ||
            !compatible_view_format(description.Format, input_view_format)) {
            return E_INVALIDARG;
        }

        D3D12_FEATURE_DATA_FORMAT_SUPPORT format_support{};
        format_support.Format = input_view_format;
        HRESULT result = input_device->CheckFeatureSupport(
            D3D12_FEATURE_FORMAT_SUPPORT,
            &format_support,
            sizeof(format_support));
        constexpr D3D12_FORMAT_SUPPORT1 kRequiredSupport =
            D3D12_FORMAT_SUPPORT1_TEXTURE2D |
            D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE |
            D3D12_FORMAT_SUPPORT1_RENDER_TARGET;
        if (FAILED(result) ||
            (format_support.Support1 & kRequiredSupport) != kRequiredSupport) {
            return FAILED(result) ? result : E_NOTIMPL;
        }

        D3D12_FEATURE_DATA_FORMAT_SUPPORT packed_format_support{};
        packed_format_support.Format =
            input_backend == D3D12OpticalFlowBackend::nvidia
                ? DXGI_FORMAT_B8G8R8A8_UNORM
                : DXGI_FORMAT_R8G8B8A8_UNORM;
        result = input_device->CheckFeatureSupport(
            D3D12_FEATURE_FORMAT_SUPPORT,
            &packed_format_support,
            sizeof(packed_format_support));
        if (FAILED(result) ||
            (packed_format_support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D) == 0 ||
            (packed_format_support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) == 0) {
            return FAILED(result) ? result : E_NOTIMPL;
        }

        const auto contains_resource = [](
            const std::vector<Destination>& retained,
            ID3D12Resource* resource) noexcept {
            return std::any_of(
                retained.begin(),
                retained.end(),
                [resource](const Destination& destination) noexcept {
                    return destination.resource.Get() == resource;
                });
        };

        current_destinations.reserve(input_current_images.size());
        for (ID3D12Resource* image : input_current_images) {
            if (image == nullptr || !same_adapter(input_device, image) ||
                !copy_compatible(description, image->GetDesc()) ||
                (image->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) == 0 ||
                !compatible_view_format(image->GetDesc().Format, input_view_format) ||
                contains_resource(current_destinations, image)) {
                return E_INVALIDARG;
            }
            Destination destination{};
            destination.resource = image;
            current_destinations.push_back(std::move(destination));
        }

        synthetic_destinations.reserve(input_synthetic_images.size());
        for (ID3D12Resource* image : input_synthetic_images) {
            if (image == nullptr || !same_adapter(input_device, image) ||
                !copy_compatible(description, image->GetDesc()) ||
                !compatible_view_format(image->GetDesc().Format, input_view_format) ||
                (image->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) == 0 ||
                contains_resource(current_destinations, image) ||
                contains_resource(synthetic_destinations, image)) {
                return E_INVALIDARG;
            }
            Destination destination{};
            destination.resource = image;
            synthetic_destinations.push_back(std::move(destination));
        }

        backend = input_backend;
        image_description = description;
        flow_block_size =
            backend == D3D12OpticalFlowBackend::nvidia
                ? kNvidiaFlowBlockSize
                : kFidelityFxFlowBlockSize;
        result = set_flow_input_size(input_nvidia_options.input_scale);
        if (FAILED(result)) {
            return result;
        }

        device = input_device;
        queue = input_queue;
        if (copy_gpu_timing()) { // DCS Control (0156)
            copy_timer = std::make_unique<CopyGpuTimer>();
            if (!copy_timer->initialize(device.Get(), queue.Get(), D3D12_COMMAND_LIST_TYPE_DIRECT, 48)) {
                copy_timer.reset();
            }
        }
        history = std::move(input_history);
        view_format = input_view_format;
        release_state = input_release_state;
        barrier_synthetic_draws = release_state == D3D12_RESOURCE_STATE_COMMON && // DCS Control (0266)
            synthetic_draws_need_barriers(release_state, adapter_vendor(device->GetAdapterLuid()));
        nvidia_options = input_nvidia_options;
        // Timing is no longer NVIDIA only: the span marks below are written by
        // both backends, and FidelityFX is the one that had no measurement.
        nvidia_gpu_timing_enabled =
            enable_nvidia_gpu_timing;
        const UINT node_mask = queue->GetDesc().NodeMask;

        // Start-up stall (notes-r4, round 5), logging only
        // (`logging_enabled`): each step's time, to tell what two
        // synthesizers initialised side by side take turns on. One record
        // per step: slow_step result=12, dur_us and a (ms) the step; b= the
        // step (1 root signature and pipelines, 2 optical-flow resources, 3
        // GPU timing and cursor buffers, 4 cockpit mask, 5 DCS motion, 6
        // work slots, 7 render-target views); c= the image's width in bits
        // 32-63 and height in bits 0-31.
        const bool time_steps = bridge_flight_logger().enabled();
        auto step_started = time_steps
            ? std::chrono::steady_clock::now()
            : std::chrono::steady_clock::time_point{};
        const auto step_done = [&](std::uint64_t step) noexcept {
            if (!time_steps) {
                return;
            }
            const auto now = std::chrono::steady_clock::now();
            const std::uint64_t took_us = static_cast<std::uint64_t>((std::max)(
                std::chrono::duration_cast<std::chrono::microseconds>(now - step_started).count(),
                std::chrono::microseconds::rep{0}));
            bridge_flight_logger().timed_event(
                BridgeFlightOperation::slow_step,
                12,
                took_us,
                took_us / 1000U,
                step,
                (static_cast<std::uint64_t>(image_description.Width) << 32) |
                    static_cast<std::uint64_t>(image_description.Height));
            step_started = now;
        };

        retire_extras_build(); // DCS Control (0125): a build for the old twins is left to finish
        extras_twins.clear(); // DCS Control (0123): registered again with the pipelines
        extras_build_started = false; // DCS Control (0125): a key turned on later builds the new ones
        // HUD fix: made again for this image, by the next pair that needs it.
        still_mask_parts.reset();
        still_mask.Reset();
        still_mask_settled = false;
        still_mask_serial = 0;
        pair_still_bound = false;
        pair_still_built = false;
        result = create_root_signature_and_pipelines(node_mask);
        if (FAILED(result)) {
            return result;
        }
        // DCS Control (0123): the _extras compositions now when the options
        // already have a quality key (else on first use).
        // DCS Control (0125): with every key off none is made: the first pair
        // a key is turned on for starts their background build (with_extras),
        // so it never waits for them on the frame thread.
        if (quality_bits() != 0U || sharp_composition_bit() != 0U) { // DCS Control (0141): or sharp_composition
            make_extras_twins();
        }
        step_done(1);
        result = device->CreateFence(
            0,
            D3D12_FENCE_FLAG_NONE,
            IID_PPV_ARGS(fence.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }
        result = device->CreateFence(
            0,
            D3D12_FENCE_FLAG_NONE,
            IID_PPV_ARGS(acquire_fence.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }
        fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (fence_event == nullptr) {
            const DWORD error = GetLastError();
            return HRESULT_FROM_WIN32(
                error == ERROR_SUCCESS ? ERROR_NOT_ENOUGH_MEMORY : error);
        }
        result = backend == D3D12OpticalFlowBackend::nvidia
                     ? create_nvidia_resources(node_mask)
                     : create_fidelityfx_resources(node_mask);
        if (FAILED(result)) {
            return result;
        }
        step_done(2);
        result = create_nvidia_timing_resources(node_mask);
        if (FAILED(result)) {
            nvidia_gpu_timing_enabled = false;
            nvidia_timestamp_frequency = 0;
            nvidia_timestamp_readback.Reset();
            nvidia_timestamp_heap.Reset();
        }
        result = create_cursor_buffers(node_mask);
        if (FAILED(result)) {
            return result;
        }
        step_done(3);
        result = create_cockpit_mask_resources(node_mask); // DCS Control (0031)
        if (FAILED(result)) {
            return result;
        }
        step_done(4);
        result = create_dcs_motion_resources(node_mask); // DCS Control (0036)
        if (FAILED(result)) {
            return result;
        }
        step_done(5);
        result = create_work_slots(node_mask);
        if (FAILED(result)) {
            return result;
        }
        step_done(6);
        result = create_rtv_heap(node_mask);
        if (FAILED(result)) {
            return result;
        }
        step_done(7);
        synthesis_enabled = true;
        return S_OK;
    }

    [[nodiscard]] static HRESULT fence_status(
        ID3D12Fence* input_fence,
        std::uint64_t value) noexcept {
        if (value == 0) {
            return S_OK;
        }
        if (input_fence == nullptr) {
            return E_UNEXPECTED;
        }
        const std::uint64_t completed = input_fence->GetCompletedValue();
        if (completed == std::numeric_limits<std::uint64_t>::max()) {
            return E_FAIL;
        }
        return completed >= value ? S_OK : S_FALSE;
    }

    [[nodiscard]] std::uint64_t timestamp_microseconds(
        std::uint64_t begin,
        std::uint64_t end) const noexcept {
        if (end < begin || nvidia_timestamp_frequency == 0) {
            return 0;
        }
        const long double microseconds =
            static_cast<long double>(end - begin) * 1'000'000.0L /
            static_cast<long double>(nvidia_timestamp_frequency);
        return microseconds >=
                static_cast<long double>(
                    std::numeric_limits<std::uint64_t>::max())
            ? std::numeric_limits<std::uint64_t>::max()
            : static_cast<std::uint64_t>(microseconds + 0.5L);
    }

    void refresh_clock_calibration() noexcept {
        LARGE_INTEGER now{};
        if (qpc_frequency == 0 || !QueryPerformanceCounter(&now) ||
            static_cast<std::uint64_t>(now.QuadPart) <
                calibration_refreshed_qpc + qpc_frequency) {
            return;
        }
        std::uint64_t gpu_ticks = 0;
        std::uint64_t qpc_ticks = 0;
        if (SUCCEEDED(queue->GetClockCalibration(&gpu_ticks, &qpc_ticks)) &&
            gpu_ticks != 0) {
            calibration_gpu_ticks = gpu_ticks;
            calibration_qpc_ticks = qpc_ticks;
        }
        calibration_refreshed_qpc = static_cast<std::uint64_t>(now.QuadPart);
    }

    [[nodiscard]] HRESULT harvest_nvidia_gpu_timing(
        WorkSlot& slot) noexcept {
        if (!nvidia_gpu_timing_enabled || !slot.timing_pending) {
            return S_FALSE;
        }
        const HRESULT status = fence_status(fence.Get(), slot.fence_value);
        if (status != S_OK) {
            return status;
        }

        const SIZE_T byte_begin =
            static_cast<SIZE_T>(slot.timing_query_base) *
            sizeof(std::uint64_t);
        const SIZE_T byte_end = byte_begin +
            kTimestampCount * sizeof(std::uint64_t);
        const D3D12_RANGE read_range{byte_begin, byte_end};
        void* mapped = nullptr;
        HRESULT result = nvidia_timestamp_readback->Map(
            0, &read_range, &mapped);
        if (FAILED(result) || mapped == nullptr) {
            slot.timing_pending = false;
            return FAILED(result) ? result : E_FAIL;
        }
        const auto* timestamps = static_cast<const std::uint64_t*>(mapped) +
            slot.timing_query_base;
        std::array<std::uint64_t, kTimestampCount> values{};
        std::copy_n(timestamps, values.size(), values.begin());
        const D3D12_RANGE no_write{0, 0};
        nvidia_timestamp_readback->Unmap(0, &no_write);

        // The span marks are written by both backends; the stage marks only
        // by NVIDIA, so their ordering is checked only where they exist.
        slot.cached_timing = slot.timing_metadata;
        refresh_clock_calibration();
        slot.cached_timing.gpu_begin_qpc = timestamp_qpc(values[kSpanBegin]);
        slot.cached_timing.gpu_end_qpc = timestamp_qpc(values[kSpanEnd]);
        slot.cached_timing.total_microseconds = timestamp_microseconds(
            values[kSpanBegin], values[kSpanEnd]);
        // DCS VR Control (0010).
        if (slot.cursor_timed) {
            slot.cached_timing.cursor_microseconds = timestamp_microseconds(
                values[kCursorBegin], values[kCursorEnd]);
            ++cursor_stats.timed_pairs;
            cursor_stats.detection_microseconds += slot.cached_timing.cursor_microseconds;
            slot.cursor_timed = false;
        }
        // DCS Control (0275): FidelityFX writes the stage marks too.
        slot.cached_timing.flow_on_queue = backend != D3D12OpticalFlowBackend::nvidia;
        if (values[kNvidiaTimestampPackBegin] >
                values[kNvidiaTimestampPackEnd] ||
            values[kNvidiaTimestampPackEnd] >
                values[kNvidiaTimestampCompositionBegin] ||
            values[kNvidiaTimestampCompositionBegin] >
                values[kNvidiaTimestampCompositionEnd]) {
            slot.timing_pending = false;
            if (slot.cached_timing.flow_on_queue) {
                // DCS Control (0275): the span alone, as before the stages.
                slot.timing_cached = true;
                return S_OK;
            }
            return E_FAIL;
        }

        slot.cached_timing.pack_microseconds = timestamp_microseconds(
            values[kNvidiaTimestampPackBegin],
            values[kNvidiaTimestampPackEnd]);
        // DCS Control (0235): the wait for the optical flow of every eye.
        slot.cached_timing.optical_flow_microseconds = timestamp_microseconds(
            values[kNvidiaTimestampPackEnd],
            values[kNvidiaTimestampCompositionBegin]);
        slot.cached_timing.composition_microseconds = timestamp_microseconds(
            values[kNvidiaTimestampCompositionBegin],
            values[kNvidiaTimestampCompositionEnd]);
        if (!slot.cached_timing.flow_on_queue) { // else the span, as before 0275
            slot.cached_timing.total_microseconds = timestamp_microseconds(
                values[kNvidiaTimestampPackBegin],
                values[kNvidiaTimestampCompositionEnd]);
        }
        slot.timing_pending = false;
        slot.timing_cached = true;
        return S_OK;
    }

    [[nodiscard]] HRESULT consume_nvidia_gpu_timing(
        D3D12NvidiaGpuTiming* output_timing) noexcept {
        if (output_timing == nullptr) {
            return E_POINTER;
        }
        *output_timing = {};
        if (!nvidia_gpu_timing_enabled) {
            return S_FALSE;
        }
        for (std::uint32_t offset = 0; offset < work_slots.size(); ++offset) {
            const std::uint32_t index =
                (next_timing_slot + offset) %
                static_cast<std::uint32_t>(work_slots.size());
            WorkSlot& slot = work_slots[index];
            if (!slot.timing_cached) {
                const HRESULT result = harvest_nvidia_gpu_timing(slot);
                if (FAILED(result)) {
                    return result;
                }
            }
            if (slot.timing_cached) {
                *output_timing = slot.cached_timing;
                slot.cached_timing = {};
                slot.timing_cached = false;
                next_timing_slot = (index + 1U) %
                    static_cast<std::uint32_t>(work_slots.size());
                return S_OK;
            }
        }
        return S_FALSE;
    }

    // DCS Control (0029): bounded. A fence that never signals - a deferred
    // copy nobody flushed, a queue waiting on a value nobody signals - held
    // the caller (the application's thread, a drain before a swapchain goes)
    // for good. Past kFenceWaitBoundMs this fails with ERROR_TIMEOUT, which
    // the callers treat as any fence failure: synthesis turns off. Logged
    // once per synthesizer: presenter_transition result=952, a= the value
    // waited for, b= the fence's completed value, c= the bound in ms.
    static constexpr DWORD kFenceWaitBoundMs = 2000;

    [[nodiscard]] HRESULT wait_for_fence(
        ID3D12Fence* input_fence,
        std::uint64_t value) noexcept {
        if (fence_event == nullptr) {
            return E_UNEXPECTED;
        }
        xrfg::FrameHoldFenceWait frame_hold_fence; // DCS Control (0048)
        const ULONGLONG deadline = GetTickCount64() + kFenceWaitBoundMs;
        for (;;) {
            const HRESULT status = fence_status(input_fence, value);
            if (status != S_FALSE) {
                return status;
            }
            HRESULT result = input_fence->SetEventOnCompletion(value, fence_event);
            if (FAILED(result)) {
                return result;
            }
            const ULONGLONG now = GetTickCount64();
            const DWORD wait_result = now >= deadline
                ? WAIT_TIMEOUT
                : WaitForSingleObject(
                      fence_event, static_cast<DWORD>(deadline - now));
            if (wait_result == WAIT_TIMEOUT) {
                const HRESULT last = fence_status(input_fence, value);
                if (last != S_FALSE) {
                    return last;
                }
                if (!fence_wait_timeout_logged) {
                    fence_wait_timeout_logged = true;
                    bridge_flight_logger().event(
                        BridgeFlightOperation::presenter_transition,
                        952,
                        value,
                        input_fence->GetCompletedValue(),
                        kFenceWaitBoundMs);
                }
                return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            }
            if (wait_result != WAIT_OBJECT_0) {
                const DWORD error = GetLastError();
                return HRESULT_FROM_WIN32(
                    error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error);
            }
            // A prior bounded wait may still own a registration on this
            // reusable event. Its earlier fence can therefore wake us before
            // the target above; validate and re-arm instead of reporting a
            // false synchronization failure.
        }
    }

    [[nodiscard]] HRESULT wait_for_previous_submission(
        std::uint32_t timeout_milliseconds) noexcept {
        if (last_submitted_fence_value == 0) {
            return S_OK;
        }

        // last_submitted_fence_value is the value a deferred copy will signal,
        // so waiting for it without submitting that copy can only time out.
        // Waiting for the synthetic alone instead was built as V160 and again
        // here: it leaves the previous copy in flight at the next capture, the
        // real frame's hand-over then blocks on it (realCall 0.677 -> 1.792 ms)
        // and both halves lose scanouts. This wait is what gives the copy its
        // time; do not take it away without giving it back elsewhere.
        static_cast<void>(flush_pending_copy());

        const HRESULT initial_status =
            fence_status(fence.Get(), last_submitted_fence_value);
        if (initial_status == S_OK) {
            return S_OK;
        }
        if (FAILED(initial_status)) {
            synthesis_enabled = false;
            return initial_status;
        }
        if (fence_event == nullptr) {
            synthesis_enabled = false;
            return E_UNEXPECTED;
        }

        auto& flight = bridge_flight_logger();
        const auto token = flight.begin(
            BridgeFlightOperation::synthesis_frame_start_wait,
            reinterpret_cast<std::uintptr_t>(fence.Get()),
            last_submitted_fence_value,
            fence->GetCompletedValue());

        xrfg::FrameHoldFenceWait frame_hold_fence; // DCS Control (0048)
        HRESULT result = S_FALSE;
        const ULONGLONG deadline =
            GetTickCount64() + timeout_milliseconds;
        while (result == S_FALSE) {
            result = fence_status(fence.Get(), last_submitted_fence_value);
            if (result != S_FALSE) {
                break;
            }
            result = fence->SetEventOnCompletion(
                last_submitted_fence_value,
                fence_event);
            if (FAILED(result)) {
                break;
            }
            const ULONGLONG now = GetTickCount64();
            if (now >= deadline) {
                result = HRESULT_FROM_WIN32(ERROR_BUSY);
                break;
            }
            const DWORD remaining = static_cast<DWORD>(deadline - now);
            const DWORD wait_result = WaitForSingleObject(fence_event, remaining);
            if (wait_result == WAIT_TIMEOUT) {
                result = HRESULT_FROM_WIN32(ERROR_BUSY);
            } else if (wait_result != WAIT_OBJECT_0) {
                const DWORD error = GetLastError();
                result = HRESULT_FROM_WIN32(
                    error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error);
            } else {
                // May be a stale registration left by an earlier bounded
                // wait. The loop checks the actual fence and re-arms while
                // preserving the original deadline.
                // DCS Control (0234): past the deadline the fence is read
                // once more before answering busy: the event that woke the
                // wait is most often the submission completing, just as the
                // time ran out, and the frame-start gate then refused a
                // frame whose previous submission had in fact finished.
                result = S_FALSE;
                if (GetTickCount64() >= deadline) {
                    result = fence_status(fence.Get(), last_submitted_fence_value);
                    if (result == S_FALSE) {
                        result = HRESULT_FROM_WIN32(ERROR_BUSY);
                    }
                }
            }
        }

        flight.end(
            token,
            BridgeFlightOperation::synthesis_frame_start_wait,
            result,
            reinterpret_cast<std::uintptr_t>(fence.Get()),
            last_submitted_fence_value,
            fence->GetCompletedValue());
        if (FAILED(result) &&
            result != HRESULT_FROM_WIN32(ERROR_BUSY)) {
            synthesis_enabled = false;
        }
        return result;
    }

    [[nodiscard]] HRESULT destination_available(
        const Destination& destination) noexcept {
        if (queue_ordered_destinations) { // DCS Control (0258)
            return S_OK;
        }
        const HRESULT status = fence_status(fence.Get(), destination.fence_value);
        if (status == S_FALSE) {
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }
        if (FAILED(status)) {
            synthesis_enabled = false;
        }
        return status;
    }

    // DCS Control (0145): see D3D12FrameSynthesizer::pair_busy. The same
    // fence values submit_pair's checks read (destination_available,
    // acquire_work_slot), asked in the same order, nothing harvested.
    [[nodiscard]] PairBusy pair_busy(
        std::uint32_t synthetic_destination_index,
        std::uint32_t current_destination_index,
        std::optional<std::uint32_t> extra_destination_index) noexcept {
        if (!synthesis_enabled || fence == nullptr ||
            synthetic_destination_index >= synthetic_destinations.size() ||
            current_destination_index >= current_destinations.size() ||
            (extra_destination_index &&
             *extra_destination_index >= synthetic_destinations.size())) {
            return {};
        }
        static_cast<void>(flush_pending_copy());
        std::array<std::uint64_t, kWorkSlotCount> slot_values{};
        for (std::size_t index = 0; index < work_slots.size(); ++index) {
            slot_values[index] = work_slots[index].fence_value;
        }
        if (queue_ordered_destinations) { // DCS Control (0258): the work slots alone
            return classify_pair_busy(fence->GetCompletedValue(), 0, 0, std::nullopt,
                std::span<const std::uint64_t>(slot_values.data(), slot_values.size()));
        }
        return classify_pair_busy(
            fence->GetCompletedValue(),
            current_destinations[current_destination_index].fence_value,
            synthetic_destinations[synthetic_destination_index].fence_value,
            extra_destination_index
                ? std::optional<std::uint64_t>(
                      synthetic_destinations[*extra_destination_index].fence_value)
                : std::nullopt,
            std::span<const std::uint64_t>(slot_values.data(), slot_values.size()));
    }

    // DCS Control (0255): see D3D12FrameSynthesizer::prime_busy: submit_prime's
    // checks, in its order.
    [[nodiscard]] PairBusy prime_busy(std::uint32_t current_destination_index) noexcept {
        if (!synthesis_enabled || fence == nullptr ||
            current_destination_index >= current_destinations.size()) {
            return {};
        }
        static_cast<void>(flush_pending_copy());
        std::array<std::uint64_t, kWorkSlotCount> slot_values{};
        for (std::size_t index = 0; index < work_slots.size(); ++index) {
            slot_values[index] = work_slots[index].fence_value;
        }
        if (queue_ordered_destinations) { // DCS Control (0258): the work slots alone, as submit_prime
            return classify_pair_busy(fence->GetCompletedValue(), 0, 0, std::nullopt,
                std::span<const std::uint64_t>(slot_values.data(), slot_values.size()));
        }
        return classify_pair_busy(
            fence->GetCompletedValue(),
            current_destinations[current_destination_index].fence_value,
            0, // a prime writes no synthetic
            std::nullopt,
            std::span<const std::uint64_t>(slot_values.data(), slot_values.size()));
    }

    // DCS Control (0264): see D3D12FrameSynthesizer::source_busy. Only what
    // acquire_source will ask: submit_pair acquires `current` when it follows
    // the source it holds, submit_prime when it holds none.
    [[nodiscard]] PairBusy source_busy(
        const D3D12HistoryCaptureTicket& current, bool pair, ID3D12Fence** output_fence) noexcept {
        if (!synthesis_enabled || history == nullptr || previous.active() != pair ||
            (pair && current.serial == previous.ticket.serial)) {
            return {};
        }
        std::uint64_t value = 0;
        if (history->pending_consumer(current, output_fence, &value) != S_FALSE) {
            return {};
        }
        return classify_source_busy((*output_fence)->GetCompletedValue(), value);
    }

    // DCS Control (0264): tests only, see D3D12FrameSynthesizer.
    [[nodiscard]] bool test_hold_source(
        const D3D12HistoryCaptureTicket& current, std::uint32_t hold_us) {
        if (!synthesis_enabled || queue == nullptr || fence == nullptr || history == nullptr) {
            return false;
        }
        static_cast<void>(flush_pending_copy());
        D3D12HistoryConsumerLease lease{};
        ComPtr<ID3D12Resource> resource;
        ComPtr<ID3D12Fence> producer;
        if (FAILED(history->acquire_consumer(
                current, &lease, resource.GetAddressOf(), producer.GetAddressOf()))) {
            return false;
        }
        const std::uint64_t value = test_hold_queue(hold_us);
        if (value == 0) {
            history->cancel_consumer(lease);
            return false;
        }
        return SUCCEEDED(history->retire_consumer(lease, fence.Get(), value));
    }

    // DCS Control (0255): tests only, see D3D12FrameSynthesizer.
    [[nodiscard]] bool test_hold_current(
        std::uint32_t current_destination_index, std::uint32_t hold_us) {
        if (!synthesis_enabled || queue == nullptr || fence == nullptr ||
            current_destination_index >= current_destinations.size()) {
            return false;
        }
        static_cast<void>(flush_pending_copy());
        const std::uint64_t value = test_hold_queue(hold_us);
        if (value == 0) {
            return false;
        }
        current_destinations[current_destination_index].fence_value = value;
        if (queue_ordered_destinations) { // DCS Control (0258): only the work slots refuse then
            for (auto& slot : work_slots) {
                slot.fence_value = value;
            }
        }
        return true;
    }

    // Tests only: the queue held for `hold_us`; the fence value behind it, 0: nothing held.
    [[nodiscard]] std::uint64_t test_hold_queue(std::uint32_t hold_us) {
        ComPtr<ID3D12Fence> gate;
        if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(gate.GetAddressOf())))) {
            return 0;
        }
        // The thread first: a queue never waits for a fence nobody signals.
        std::thread([gate, hold_us]() noexcept {
            PairBusyWaitTimer timer; // high resolution: sleep_for's step can be 15 ms
            LARGE_INTEGER due{};
            due.QuadPart = -static_cast<LONGLONG>(std::max(1U, hold_us)) * 10;
            if (const HANDLE handle = timer.acquire(); handle != nullptr &&
                SetWaitableTimer(handle, &due, 0, nullptr, nullptr, FALSE)) {
                WaitForSingleObject(handle, INFINITE);
            }
            static_cast<void>(gate->Signal(1));
        }).detach();
        if (FAILED(queue->Wait(gate.Get(), 1)) || FAILED(queue->Signal(fence.Get(), next_fence_value))) {
            return 0;
        }
        last_submitted_fence_value = next_fence_value;
        return next_fence_value++;
    }

    [[nodiscard]] HRESULT acquire_work_slot(std::uint32_t* output_index) noexcept {
        if (output_index == nullptr) {
            return E_POINTER;
        }
        for (std::uint32_t offset = 0; offset < work_slots.size(); ++offset) {
            const std::uint32_t index =
                (next_work_slot + offset) %
                static_cast<std::uint32_t>(work_slots.size());
            const HRESULT status =
                fence_status(fence.Get(), work_slots[index].fence_value);
            if (status == S_OK) {
                harvest_cursor_stats(work_slots[index]); // DCS VR Control (0010)
                harvest_cockpit_depth(work_slots[index]); // DCS Control (0035)
                harvest_dcs_motion(work_slots[index]); // DCS Control (0036)
                harvest_still_mask(work_slots[index]); // HUD fix
                const HRESULT timing_result =
                    harvest_nvidia_gpu_timing(work_slots[index]);
                if (FAILED(timing_result)) {
                    work_slots[index].timing_pending = false;
                }
                *output_index = index;
                return S_OK;
            }
            if (FAILED(status)) {
                synthesis_enabled = false;
                return status;
            }
        }
        return HRESULT_FROM_WIN32(ERROR_BUSY);
    }

    [[nodiscard]] HRESULT acquire_source(
        const D3D12HistoryCaptureTicket& ticket,
        std::span<const D3D12ReprojectionView> source_views,
        RollingSource* output_source) noexcept {
        if (output_source == nullptr) {
            return E_POINTER;
        }
        output_source->clear();
        if (!valid_view_layout(
                source_views,
                static_cast<UINT>(image_description.Width),
                image_description.Height,
                image_description.DepthOrArraySize)) {
            return E_INVALIDARG;
        }
        ID3D12Resource* raw_resource = nullptr;
        ID3D12Fence* raw_fence = nullptr;
        HRESULT result = history->acquire_consumer(
            ticket,
            &output_source->lease,
            &raw_resource,
            &raw_fence);
        if (FAILED(result)) {
            return result;
        }
        output_source->ticket = ticket;
        output_source->resource.Attach(raw_resource);
        output_source->producer_fence.Attach(raw_fence);
        output_source->view_count = static_cast<UINT>(source_views.size());
        std::copy(
            source_views.begin(),
            source_views.end(),
            output_source->views.begin());
        if (!same_adapter(device.Get(), output_source->resource.Get()) ||
            !same_adapter(device.Get(), output_source->producer_fence.Get()) ||
            !copy_compatible(
                image_description,
                output_source->resource->GetDesc()) ||
            !compatible_view_format(
                output_source->resource->GetDesc().Format,
                view_format)) {
            history->cancel_consumer(output_source->lease);
            output_source->clear();
            return E_INVALIDARG;
        }
        return S_OK;
    }

    void create_source_views(
        WorkSlot& slot,
        ID3D12Resource* previous_resource,
        ID3D12Resource* current_resource) noexcept {
        D3D12_SHADER_RESOURCE_VIEW_DESC description{};
        description.Format = view_format;
        description.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        description.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        description.Texture2DArray.MostDetailedMip = 0;
        description.Texture2DArray.MipLevels = 1;
        description.Texture2DArray.FirstArraySlice = 0;
        description.Texture2DArray.ArraySize = image_description.DepthOrArraySize;
        description.Texture2DArray.PlaneSlice = 0;
        description.Texture2DArray.ResourceMinLODClamp = 0.0F;
        const D3D12_CPU_DESCRIPTOR_HANDLE start =
            slot.descriptor_heap->GetCPUDescriptorHandleForHeapStart();
        const UINT block_count = image_description.DepthOrArraySize;
        for (UINT block = 0; block < block_count; ++block) {
            const UINT base = block * kDescriptorBlockSize;
            device->CreateShaderResourceView(
                previous_resource,
                &description,
                offset_cpu_handle(start, base, descriptor_increment));
            device->CreateShaderResourceView(
                current_resource,
                &description,
                offset_cpu_handle(start, base + 1, descriptor_increment));
        }
    }

    [[nodiscard]] HRESULT create_game_motion_views(
        WorkSlot& slot,
        const DlssMotionVectorSet& frames) noexcept {
        if (frames.eye_count == 0 ||
            frames.eye_count != image_description.DepthOrArraySize ||
            frames.eye_count > kDlssMotionVectorEyeCount) {
            return E_INVALIDARG;
        }
        const D3D12_CPU_DESCRIPTOR_HANDLE start =
            slot.descriptor_heap->GetCPUDescriptorHandleForHeapStart();
        for (UINT eye = 0; eye < frames.eye_count; ++eye) {
            const auto& frame = frames.eyes[eye];
            if (!frame || !frame->motion_vectors ||
                !same_device(device.Get(), frame->motion_vectors.Get())) {
                return E_INVALIDARG;
            }
            const D3D12_RESOURCE_DESC resource = frame->motion_vectors->GetDesc();
            const DXGI_FORMAT format = motion_vector_view_format(resource.Format);
            if (format == DXGI_FORMAT_UNKNOWN ||
                resource.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
                resource.MipLevels == 0 ||
                frame->motion_slice >= resource.DepthOrArraySize ||
                frame->motion_width == 0 || frame->motion_height == 0 ||
                static_cast<std::uint64_t>(frame->motion_x) +
                        frame->motion_width > resource.Width ||
                static_cast<std::uint64_t>(frame->motion_y) +
                        frame->motion_height > resource.Height) {
                return E_INVALIDARG;
            }
            D3D12_SHADER_RESOURCE_VIEW_DESC description{};
            description.Format = format;
            description.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            description.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            description.Texture2DArray.MostDetailedMip = 0;
            description.Texture2DArray.MipLevels = 1;
            description.Texture2DArray.FirstArraySlice = frame->motion_slice;
            description.Texture2DArray.ArraySize = 1;
            description.Texture2DArray.PlaneSlice = 0;
            device->CreateShaderResourceView(frame->motion_vectors.Get(), &description,
                offset_cpu_handle(start,
                    eye * kDescriptorBlockSize + 6U,
                    descriptor_increment));
        }
        return S_OK;
    }

    // NOTE: the synthetic destination is drawn into while the private
    // swapchains rest in COMMON, which is not a state D3D12 promotes to
    // RENDER_TARGET implicitly - it promotes into the copy and shader-read
    // states, not that one. Bracketing the draws with an explicit
    // COMMON -> RENDER_TARGET -> COMMON pair is correct by the spec and was
    // tried in V148: it cost about a third of the frame rate and made frame
    // times erratic, which is what a barrier through COMMON does to a large
    // render target - a full decompress, and on this path a serialisation
    // against the other queue that gives back the overlap the private queue
    // exists to win.
    //
    // So on NVIDIA the draws are left as they are. This is undefined behaviour
    // that NVIDIA tolerates, but it is undefined behaviour and it is written
    // down here rather than discovered again. DCS Control (0266): the
    // dedicated queue is made on every adapter, so on any other than NVIDIA's
    // the draws get the pair (synthetic_draw_barriers), whatever it costs
    // there: that is not measured. The way out is not a cheaper barrier: it
    // is to stop writing runtime-owned images from the private queue at all,
    // compositing into layer-owned intermediates that can carry
    // ALLOW_SIMULTANEOUS_ACCESS and copying across on the application's
    // queue - which is what the D3D11 interop path already does.

    // DCS Control (0266): the images a pair draws into, from COMMON to
    // RENDER_TARGET before its draws (`begin`) and back after the last of
    // them. `current_drawn`: with the current output among them
    // (current_output_fraction). An image open to several queues at once is
    // promoted by itself. Nothing recorded on NVIDIA.
    void synthetic_draw_barriers(ID3D12GraphicsCommandList* list, std::uint32_t synthetic_destination_index,
        bool begin, bool current_drawn) const noexcept {
        if (!barrier_synthetic_draws) return;
        std::array<D3D12_RESOURCE_BARRIER, 3> barriers{};
        UINT count = 0;
        const auto add = [&](ID3D12Resource* image) {
            if (image == nullptr ||
                (image->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS) != 0) {
                return;
            }
            barriers[count++] = begin
                ? transition_barrier(image, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET)
                : transition_barrier(image, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
        };
        add(synthetic_destinations[synthetic_destination_index].resource.Get());
        if (extra_synthetic_destination) add(synthetic_destinations[*extra_synthetic_destination].resource.Get());
        if (current_drawn) add(current_destinations[current_output_destination].resource.Get());
        if (count != 0) list->ResourceBarrier(count, barriers.data());
    }

    [[nodiscard]] bool valid_game_motion_pair(
        const RollingSource& previous_source,
        const RollingSource& current_source) const noexcept {
        const auto& previous_vectors = previous_source.motion_vectors;
        const auto& current = current_source.motion_vectors;
        if (!previous_vectors || !current || previous_vectors->eye_count == 0 ||
            previous_vectors->eye_count != current->eye_count ||
            current->eye_count != image_description.DepthOrArraySize ||
            current->eye_count > kDlssMotionVectorEyeCount) {
            return false;
        }
        for (UINT eye = 0; eye < current->eye_count; ++eye) {
            const auto& a = previous_vectors->eyes[eye];
            const auto& b = current->eyes[eye];
            if (!a || !b || b->reset || a->stream != b->stream ||
                a->epoch != b->epoch || a->serial == 0 ||
                b->previous_serial != a->serial || b->serial <= a->serial ||
                !b->motion_vectors || !b->producer_queue ||
                !same_device(device.Get(), b->motion_vectors.Get())) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool has_complete_game_motion_set(
        const RollingSource& source) const noexcept {
        const auto& frames = source.motion_vectors;
        if (!frames || frames->eye_count == 0 ||
            frames->eye_count != image_description.DepthOrArraySize ||
            frames->eye_count > kDlssMotionVectorEyeCount) {
            return false;
        }
        for (UINT eye = 0; eye < frames->eye_count; ++eye) {
            const auto& frame = frames->eyes[eye];
            if (!frame || frame->stream == 0 || frame->epoch == 0 ||
                frame->serial == 0) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool unchanged_game_motion_pair(
        const RollingSource& previous_source,
        const RollingSource& current_source) const noexcept {
        const auto& previous_vectors = previous_source.motion_vectors;
        const auto& current = current_source.motion_vectors;
        if (!previous_vectors || !current || previous_vectors->eye_count == 0 ||
            previous_vectors->eye_count != current->eye_count ||
            current->eye_count != image_description.DepthOrArraySize ||
            current->eye_count > kDlssMotionVectorEyeCount) {
            return false;
        }
        for (UINT eye = 0; eye < current->eye_count; ++eye) {
            const auto& a = previous_vectors->eyes[eye];
            const auto& b = current->eyes[eye];
            if (!a || !b || a->reset || b->reset || a->stream != b->stream ||
                a->epoch != b->epoch || a->serial == 0 ||
                a->serial != b->serial ||
                a->previous_serial != b->previous_serial) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] HRESULT record_game_motion_pair(
        WorkSlot& slot,
        const RollingSource& previous_source,
        const RollingSource& current_source,
        std::span<const D3D12ReprojectionView> target_views,
        std::uint32_t synthetic_destination_index,
        std::uint32_t current_destination_index,
        const std::optional<OverlayPlacement>& debug_marker) noexcept {
        const auto& guides = current_source.motion_vectors;
        if (!guides || !valid_game_motion_pair(previous_source, current_source)) {
            return E_INVALIDARG;
        }
        dred_marker(slot.command_list.Get(), "OFXR DLSS-vector begin");
        ID3D12Resource* const previous_resource = previous_source.resource.Get();
        ID3D12Resource* const current_resource = current_source.resource.Get();
        ID3D12Resource* const current_destination =
            current_destinations[current_destination_index].resource.Get();
        ID3D12Resource* const synthetic_destination =
            synthetic_destinations[synthetic_destination_index].resource.Get();
        for (UINT eye = 0; eye < guides->eye_count; ++eye) {
            ID3D12Resource* const motion_resource = guides->eyes[eye]->motion_vectors.Get();
            if (motion_resource == previous_resource || motion_resource == current_resource ||
                motion_resource == current_destination ||
                motion_resource == synthetic_destination) {
                return E_INVALIDARG;
            }
        }
        for (UINT view_index = 0; view_index < target_views.size(); ++view_index) {
            const UINT slice = resolved_array_slice(target_views[view_index], view_index,
                target_views.size(), image_description.DepthOrArraySize);
            if (slice >= guides->eye_count) return E_INVALIDARG;
            const auto& guide = guides->eyes[slice];
            const D3D12ImageRect rect = resolved_rect(
                target_views[view_index].image_rect,
                static_cast<UINT>(image_description.Width), image_description.Height);
            const std::uint64_t rect_right =
                static_cast<std::uint64_t>(rect.offset_x) + rect.width;
            const std::uint64_t rect_bottom =
                static_cast<std::uint64_t>(rect.offset_y) + rect.height;
            const std::uint64_t guide_right =
                static_cast<std::uint64_t>(guide->output_x) + guide->output_width;
            const std::uint64_t guide_bottom =
                static_cast<std::uint64_t>(guide->output_y) + guide->output_height;
            if (rect.width == 0 || rect.height == 0 ||
                rect.offset_x < guide->output_x || rect.offset_y < guide->output_y ||
                rect_right > guide_right || rect_bottom > guide_bottom) {
                return E_INVALIDARG;
            }
        }
        create_source_views(slot, previous_resource, current_resource);
        HRESULT result = create_game_motion_views(slot, *guides);
        if (FAILED(result)) return result;
        // NVIDIA work slots also own a second command list. This route bypasses
        // OFA, but the list was reset with the slot and must still be closed
        // before the slot can be reused on a later frame.
        if (backend == D3D12OpticalFlowBackend::nvidia) {
            result = slot.synthesis_command_list->Close();
            if (FAILED(result)) return result;
        }

        std::array<D3D12_RESOURCE_BARRIER, 4> before{};
        UINT before_count = 0;
        before[before_count++] = transition_barrier(previous_resource,
            D3D12_RESOURCE_STATE_COMMON, kShaderReadState);
        before[before_count++] = transition_barrier(current_resource,
            D3D12_RESOURCE_STATE_COMMON, kShaderReadState);
        for (UINT eye = 0; eye < guides->eye_count; ++eye) {
            const auto& guide = guides->eyes[eye];
            if (guide->resource_state != kShaderReadState &&
                (eye == 0 || guide->motion_vectors.Get() !=
                                 guides->eyes[0]->motion_vectors.Get())) {
                before[before_count++] = transition_barrier(guide->motion_vectors.Get(),
                    guide->resource_state, kShaderReadState);
            }
        }
        slot.command_list->ResourceBarrier(before_count, before.data());
        // DCS VR Control (0010).
        if (cursor_plan.run) {
            record_cursor_detection(
                slot.command_list.Get(), slot, previous_source, target_views);
        }

        ID3D12DescriptorHeap* heaps[] = {slot.descriptor_heap.Get()};
        slot.command_list->SetDescriptorHeaps(1, heaps);
        slot.command_list->SetGraphicsRootSignature(root_signature.Get());
        const auto gpu_start = slot.descriptor_heap->GetGPUDescriptorHandleForHeapStart();
        slot.command_list->SetPipelineState(game_motion_graphics_pipeline.Get());
        dred_marker(slot.command_list.Get(), "OFXR DLSS-vector compose");
        slot.command_list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        SynthesisParameters parameters{};
        parameters.synthesis_flags = packed_synthesis_fraction(synthetic_fraction) |
            occlusion_aware_flag() | foveated_alpha_flag(); // DCS Control (0030); foveated layers
        parameters.width = static_cast<UINT>(image_description.Width);
        parameters.height = image_description.Height;
        parameters.array_size = image_description.DepthOrArraySize;
        parameters.flow_block_size = 1;
        parameters.use_game_motion = 1;
        for (UINT view_index = 0; view_index < target_views.size(); ++view_index) {
            parameters.previous_mappings[view_index] = make_camera_mapping(
                previous_source.views[view_index], target_views[view_index],
                static_cast<UINT>(image_description.Width), image_description.Height);
        }

        const auto rtv_start = rtv_heap->GetCPUDescriptorHandleForHeapStart();
        // DCS VR Control (0008): each target view's visibility mask.
        const auto view_masks = write_view_masks(slot, target_views);
        synthetic_draw_barriers(slot.command_list.Get(), synthetic_destination_index, true,
            current_output_fraction.has_value()); // 0266
        for (UINT output = 0; output < synthetic_output_count(); ++output) {
            parameters.synthesis_flags = (parameters.synthesis_flags & kSynthesisKeptBits) |
                packed_synthesis_fraction(synthetic_output_fraction(output));
            const UINT first_rtv = synthetic_output_first_rtv(output, synthetic_destination_index); // 0210
            for (UINT view_index = 0; view_index < target_views.size(); ++view_index) {
                const UINT slice = resolved_array_slice(target_views[view_index], view_index,
                    target_views.size(), image_description.DepthOrArraySize);
                if (slice >= guides->eye_count) return E_INVALIDARG;
                const auto& guide = guides->eyes[slice];
                const UINT descriptor_base = slice * kDescriptorBlockSize;
                slot.command_list->SetGraphicsRootDescriptorTable(0,
                    offset_gpu_handle(gpu_start, descriptor_base, descriptor_increment));
                slot.command_list->SetGraphicsRootDescriptorTable(1,
                    offset_gpu_handle(gpu_start, descriptor_base + kSrvDescriptorCount,
                        descriptor_increment));
                parameters.slice = slice;
                parameters.view_index = view_index;
                parameters.synthesis_flags = view_masks[view_index].second != 0
                    ? (parameters.synthesis_flags | 2U)
                    : (parameters.synthesis_flags & ~2U);
                // The optical-flow fields are unused by the game-motion branch.
                // Reuse them to carry the DLSS output rectangle associated with
                // the stable eye stream without growing the root constants.
                parameters.flow_width = guide->output_x;
                parameters.flow_height = guide->output_y;
                parameters.flow_block_size = guide->output_width;
                parameters.game_motion_padding = guide->output_height;
                parameters.game_motion_rect = {
                    static_cast<float>(guide->motion_x),
                    static_cast<float>(guide->motion_y),
                    static_cast<float>(guide->motion_width),
                    static_cast<float>(guide->motion_height)};
                // DLSS low-resolution vectors are expressed in render-space pixel
                // units after applying MV_Scale. Synthesis and pose reprojection
                // operate in the final output rectangle's pixel space, so convert
                // both vector components into that same coordinate system.
                parameters.game_motion_scale = {
                    guide->scale_x * static_cast<float>(guide->output_width) /
                        static_cast<float>(guide->motion_width),
                    guide->scale_y * static_cast<float>(guide->output_height) /
                        static_cast<float>(guide->motion_height)};
                parameters.game_motion_jitter_delta = guide->jittered
                    ? std::array<float, 2>{
                          guide->jitter_x - guide->previous_jitter_x,
                          guide->jitter_y - guide->previous_jitter_y}
                    : std::array<float, 2>{};
                slot.command_list->SetGraphicsRoot32BitConstants(2,
                    kSynthesisConstantCount, &parameters, 0);
                const auto rtv = offset_cpu_handle(rtv_start, first_rtv + slice, rtv_increment);
                slot.command_list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
                set_viewport_and_scissor(slot.command_list.Get(), target_views[view_index].image_rect,
                    static_cast<UINT>(image_description.Width), image_description.Height);
                draw_view(slot.command_list.Get(), view_masks[view_index]);
                draw_cursor_region(slot.command_list.Get(), slot,
                    game_motion_graphics_pipeline.Get()); // 0010
                clear_synthetic_marker(slot.command_list.Get(), rtv, target_views[view_index],
                    static_cast<UINT>(image_description.Width), image_description.Height, debug_marker);
            }
        }

        synthetic_draw_barriers(slot.command_list.Get(), synthetic_destination_index, false,
            current_output_fraction.has_value()); // 0266
        std::array<D3D12_RESOURCE_BARRIER, 5> after{};
        UINT after_count = 0;
        // DCS Control (0210): with the current output drawn above, no copy:
        // the real frame back to COMMON, as the copy would leave it.
        // DCS Control (0278): nor with the real frame shown from where it is.
        const bool current_drawn = current_output_fraction.has_value() || current_in_place;
        after[after_count++] = transition_barrier(previous_resource,
            kShaderReadState, D3D12_RESOURCE_STATE_COMMON);
        after[after_count++] = transition_barrier(current_resource,
            kShaderReadState, current_drawn ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_COPY_SOURCE);
        if (!current_drawn) {
            after[after_count++] = transition_barrier(current_destination,
                release_state, D3D12_RESOURCE_STATE_COPY_DEST);
        }
        for (UINT eye = 0; eye < guides->eye_count; ++eye) {
            const auto& guide = guides->eyes[eye];
            if (guide->resource_state != kShaderReadState &&
                (eye == 0 || guide->motion_vectors.Get() !=
                                 guides->eyes[0]->motion_vectors.Get())) {
                after[after_count++] = transition_barrier(guide->motion_vectors.Get(),
                    kShaderReadState, guide->resource_state);
            }
        }
        slot.command_list->ResourceBarrier(after_count, after.data());
        if (!current_drawn) { // DCS Control (0210)
            dred_marker(slot.command_list.Get(), "OFXR DLSS-vector current copy");
            const std::uint32_t copy_token = copy_time_begin(slot, slot.command_list.Get(), CopyGpuKind::current); // 0156
            slot.command_list->CopyResource(current_destination, current_resource);
            const std::array<D3D12_RESOURCE_BARRIER, 2> finish{
                transition_barrier(current_resource, D3D12_RESOURCE_STATE_COPY_SOURCE,
                    D3D12_RESOURCE_STATE_COMMON),
                transition_barrier(current_destination, D3D12_RESOURCE_STATE_COPY_DEST,
                    release_state)};
            slot.command_list->ResourceBarrier(static_cast<UINT>(finish.size()), finish.data());
            copy_time_end(slot, slot.command_list.Get(), copy_token, copy_time_bytes(current_destination));
        }
        dred_marker(slot.command_list.Get(), "OFXR DLSS-vector complete");
        // DCS Control (0016): this path resolves no timestamps, so the
        // readback still holds an earlier pair's marks; the detection's time
        // must not be taken from them.
        slot.cursor_timed = false;
        return S_OK;
    }

    // DCS Control (0156): the bracket around a copy (and its barriers) in
    // one of `slot`'s lists; nothing without copy_timers. The slot keeps the
    // bracket from here (armed at its submission, cancelled at its next reset
    // when it never went), so a failure before copy_time_end leaks no pair.
    // A slot already holding all it can keep gives no bracket (an untimed
    // copy), so no pair is ever recorded that the slot cannot account for.
    [[nodiscard]] std::uint32_t copy_time_begin(
        WorkSlot& slot, ID3D12GraphicsCommandList* list, CopyGpuKind kind) noexcept {
        if (!copy_timer) {
            return CopyGpuTimer::kNone;
        }
        if (slot.copy_time_count >= slot.copy_times.size()) {
            g_copy_gpu_ledger.miss(kind);
            return CopyGpuTimer::kNone;
        }
        const std::uint32_t token = copy_timer->begin(list);
        // kNone kept too: counted as missed when the slot is armed.
        slot.copy_times[slot.copy_time_count++] = SlotCopyTime{token, kind, 0};
        return token;
    }
    void copy_time_end(WorkSlot& slot, ID3D12GraphicsCommandList* list, std::uint32_t token,
        std::uint64_t bytes) noexcept {
        if (!copy_timer || token == CopyGpuTimer::kNone) {
            return;
        }
        copy_timer->end(list, token);
        for (std::uint32_t index = 0; index < slot.copy_time_count; ++index) {
            if (slot.copy_times[index].token == token) {
                slot.copy_times[index].bytes = bytes;
                break;
            }
        }
    }
    [[nodiscard]] std::uint64_t copy_time_bytes(ID3D12Resource* resource) const noexcept {
        return copy_timer ? copy_gpu_bytes(device.Get(), resource) : 0;
    }
    // The slot went to the queue, which signals `value` on the fence after
    // every list of it (the deferred current copy included).
    void copy_times_arm(WorkSlot& slot, std::uint64_t value) noexcept {
        if (copy_timer) {
            for (std::uint32_t index = 0; index < slot.copy_time_count; ++index) {
                const SlotCopyTime& time = slot.copy_times[index];
                copy_timer->arm(time.token, time.kind, time.bytes, fence.Get(), value);
            }
        }
        slot.copy_time_count = 0;
    }
    // Brackets of a use of the slot that never went to the queue.
    void copy_times_drop(WorkSlot& slot) noexcept {
        if (copy_timer) {
            for (std::uint32_t index = 0; index < slot.copy_time_count; ++index) {
                copy_timer->cancel(slot.copy_times[index].token);
            }
            copy_timer->harvest();
        }
        slot.copy_time_count = 0;
    }

    [[nodiscard]] HRESULT reset_work_slot(WorkSlot& slot) noexcept {
        copy_times_drop(slot); // DCS Control (0156)
        slot.timing_resolved = false; // DCS Control (0275)
        slot.timing_metadata = {};
        // DCS VR Control (0010).
        slot.cursor_recorded = false;
        slot.cursor_timed = false;
        HRESULT result = slot.allocator->Reset();
        if (FAILED(result)) {
            synthesis_enabled = false;
            return result;
        }
        result = slot.command_list->Reset(slot.allocator.Get(), nullptr);
        if (SUCCEEDED(result) && nvidia_gpu_timing_enabled &&
            nvidia_timestamp_heap) {
            // First mark on the list both backends record into, so the span
            // starts where the GPU starts this pair's work.
            slot.command_list->EndQuery(
                nvidia_timestamp_heap.Get(),
                D3D12_QUERY_TYPE_TIMESTAMP,
                slot.timing_query_base + kSpanBegin);
        }
        if (FAILED(result)) {
            synthesis_enabled = false;
            return result;
        }
        result = slot.current_copy_allocator->Reset();
        if (FAILED(result)) {
            synthesis_enabled = false;
            return result;
        }
        result = slot.current_copy_command_list->Reset(
            slot.current_copy_allocator.Get(),
            nullptr);
        if (FAILED(result)) {
            synthesis_enabled = false;
            return result;
        }
        if (backend == D3D12OpticalFlowBackend::nvidia) {
            result = slot.synthesis_allocator->Reset();
            if (FAILED(result)) {
                synthesis_enabled = false;
                return result;
            }
            result = slot.synthesis_command_list->Reset(
                slot.synthesis_allocator.Get(),
                nullptr);
            if (FAILED(result)) {
                synthesis_enabled = false;
            }
        }
        return result;
    }

    [[nodiscard]] HRESULT record_prime(
        WorkSlot& slot,
        const RollingSource& source,
        ID3D12Resource* destination) noexcept {
        if (backend == D3D12OpticalFlowBackend::nvidia) {
            if (current_in_place) { // DCS Control (0278): nothing to copy
                return slot.synthesis_command_list->Close();
            }
            dred_marker(slot.command_list.Get(), "OFXR NVIDIA prime copy");
            const std::array<D3D12_RESOURCE_BARRIER, 2> before_copy{
                transition_barrier(
                    source.resource.Get(),
                    D3D12_RESOURCE_STATE_COMMON,
                    D3D12_RESOURCE_STATE_COPY_SOURCE),
                transition_barrier(
                    destination,
                    release_state,
                    D3D12_RESOURCE_STATE_COPY_DEST),
            };
            const std::uint32_t copy_token = copy_time_begin(slot, slot.command_list.Get(), CopyGpuKind::prime); // 0156
            slot.command_list->ResourceBarrier(
                static_cast<UINT>(before_copy.size()),
                before_copy.data());
            slot.command_list->CopyResource(destination, source.resource.Get());
            const std::array<D3D12_RESOURCE_BARRIER, 2> after_copy{
                transition_barrier(
                    source.resource.Get(),
                    D3D12_RESOURCE_STATE_COPY_SOURCE,
                    D3D12_RESOURCE_STATE_COMMON),
                transition_barrier(
                    destination,
                    D3D12_RESOURCE_STATE_COPY_DEST,
                    release_state),
            };
            slot.command_list->ResourceBarrier(
                static_cast<UINT>(after_copy.size()),
                after_copy.data());
            copy_time_end(slot, slot.command_list.Get(), copy_token, copy_time_bytes(destination)); // 0156
            dred_marker(slot.command_list.Get(), "OFXR NVIDIA prime complete");
            return slot.synthesis_command_list->Close();
        }

        dred_marker(slot.command_list.Get(), "OFXR FidelityFX prime begin");

        create_source_views(
            slot,
            source.resource.Get(),
            source.resource.Get());
        const std::array<D3D12_RESOURCE_BARRIER, 2> before_copy{
            transition_barrier(
                source.resource.Get(),
                D3D12_RESOURCE_STATE_COMMON,
                kShaderReadState),
            transition_barrier(
                destination,
                release_state,
                D3D12_RESOURCE_STATE_COPY_DEST),
        };
        slot.command_list->ResourceBarrier(
            current_in_place ? 1U : static_cast<UINT>(before_copy.size()), // 0278: the source alone
            before_copy.data());
        if (packed_color_read) { // DCS Control (0268): as record_pair
            const D3D12_RESOURCE_BARRIER before_pack = transition_barrier(
                packed_color.Get(),
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            slot.command_list->ResourceBarrier(1, &before_pack);
        }

        ID3D12DescriptorHeap* heaps[] = {slot.descriptor_heap.Get()};
        slot.command_list->SetDescriptorHeaps(1, heaps);
        slot.command_list->SetComputeRootSignature(root_signature.Get());
        const D3D12_GPU_DESCRIPTOR_HANDLE gpu_start =
            slot.descriptor_heap->GetGPUDescriptorHandleForHeapStart();
        slot.command_list->SetComputeRootDescriptorTable(0, gpu_start);
        slot.command_list->SetComputeRootDescriptorTable(
            1,
            offset_gpu_handle(
                gpu_start,
                kSrvDescriptorCount,
                descriptor_increment));
        slot.command_list->SetPipelineState(pack_pipeline.Get());

        SynthesisParameters parameters{};
        parameters.synthesis_flags = packed_synthesis_fraction(synthetic_fraction) |
            occlusion_aware_flag() | foveated_alpha_flag(); // DCS Control (0030); foveated layers
        parameters.width = static_cast<UINT>(image_description.Width);
        parameters.height = image_description.Height;
        parameters.array_size = image_description.DepthOrArraySize;
        parameters.packed_width = packed_width;
        parameters.packed_height = packed_height;
        parameters.packed_eye_stride = packed_eye_stride;
        parameters.flow_width = flow_width;
        parameters.flow_height = flow_height;
        parameters.flow_block_size = flow_block_size;
        parameters.use_game_motion |= fidelityfx_pack_bits(); // DCS Control (0261)
        for (UINT view_index = 0; view_index < source.view_count;
             ++view_index) {
            parameters.previous_mappings[view_index] = make_camera_mapping(
                source.views[view_index],
                source.views[view_index],
                static_cast<UINT>(image_description.Width),
                image_description.Height);
        }
        slot.command_list->SetComputeRoot32BitConstants(
            2,
            kSynthesisConstantCount,
            &parameters,
            0);
        slot.command_list->Dispatch(
            (packed_width + 7U) / 8U,
            (packed_height + 7U) / 8U,
            1);

        dred_marker(slot.command_list.Get(), "OFXR FidelityFX prime optical-flow");

        const D3D12_RESOURCE_BARRIER before_fidelityfx = transition_barrier(
            packed_color.Get(),
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        slot.command_list->ResourceBarrier(1, &before_fidelityfx);

        // FidelityFX suppresses optical flow through frame index five. Seed
        // its temporal history with the prime frame so the first real A/B pair
        // reaches the first usable B dispatch without presenting warm-up flow.
        // DCS Control (0267): once per context and after a break; else one run.
        const std::uint32_t runs = fidelityfx_seed.runs(source.ticket.serial, steady_now_ns());
        for (std::uint32_t seed_index = 0; seed_index < runs; ++seed_index) {
            const HRESULT seed_result = dispatch_fidelityfx(
                slot.command_list.Get(),
                flow_output_consumed ? FFX_RESOURCE_STATE_PIXEL_READ // DCS Control (0268): as record_pair
                                     : FFX_RESOURCE_STATE_UNORDERED_ACCESS);
            if (FAILED(seed_result)) {
                return seed_result;
            }
        }
        if (current_in_place) { // DCS Control (0278)
            const D3D12_RESOURCE_BARRIER done = transition_barrier(
                source.resource.Get(), kShaderReadState, D3D12_RESOURCE_STATE_COMMON);
            slot.command_list->ResourceBarrier(1, &done);
            dred_marker(slot.command_list.Get(), "OFXR FidelityFX prime complete");
            return S_OK;
        }
        const D3D12_RESOURCE_BARRIER before_source_copy = transition_barrier(
            source.resource.Get(),
            kShaderReadState,
            D3D12_RESOURCE_STATE_COPY_SOURCE);
        const std::uint32_t copy_token = copy_time_begin(slot, slot.command_list.Get(), CopyGpuKind::prime); // 0156
        slot.command_list->ResourceBarrier(1, &before_source_copy);
        dred_marker(slot.command_list.Get(), "OFXR FidelityFX prime current copy");
        slot.command_list->CopyResource(destination, source.resource.Get());
        const std::array<D3D12_RESOURCE_BARRIER, 2> after_copy{
            transition_barrier(
                source.resource.Get(),
                D3D12_RESOURCE_STATE_COPY_SOURCE,
                D3D12_RESOURCE_STATE_COMMON),
            transition_barrier(
                destination,
                D3D12_RESOURCE_STATE_COPY_DEST,
                release_state),
        };
        slot.command_list->ResourceBarrier(
            static_cast<UINT>(after_copy.size()),
            after_copy.data());
        copy_time_end(slot, slot.command_list.Get(), copy_token, copy_time_bytes(destination)); // 0156
        dred_marker(slot.command_list.Get(), "OFXR FidelityFX prime complete");
        return S_OK;
    }

    // DCS Control (0261): PackFlowInput's part of the pack constants, for the
    // prime and the pair alike (the engine keeps the frame it was last given,
    // so the first pair after a live change compares the two encodings).
    [[nodiscard]] UINT fidelityfx_pack_bits() const noexcept {
        return (nvidia_options.fg_quality & kFgQualityFlowInputSrgb) != 0U && srgb_view_format(view_format)
            ? kPackEncodeSrgbBit : 0U;
    }

    [[nodiscard]] HRESULT dispatch_fidelityfx(
        ID3D12GraphicsCommandList* command_list,
        FfxResourceStates output_state) noexcept {
        FfxOpticalflowDispatchDescription dispatch{};
        dispatch.commandList = ffxGetCommandListDX12(command_list);
        dispatch.color = ffxGetResourceDX12(
            packed_color.Get(),
            ffxGetResourceDescriptionDX12(packed_color.Get()),
            L"XRFG packed color",
            FFX_RESOURCE_STATE_COMPUTE_READ);
        dispatch.opticalFlowVector = ffxGetResourceDX12(
            optical_flow_vector.Get(),
            ffxGetResourceDescriptionDX12(optical_flow_vector.Get()),
            L"XRFG FidelityFX optical flow",
            output_state);
        dispatch.opticalFlowSCD = ffxGetResourceDX12(
            optical_flow_scene_change.Get(),
            ffxGetResourceDescriptionDX12(optical_flow_scene_change.Get()),
            L"XRFG FidelityFX scene change",
            output_state);
        dispatch.reset = false;
        dispatch.backbufferTransferFunction =
            FFX_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
        dispatch.minMaxLuminance = {0.0F, 1.0F};
        ++fidelityfx_runs; // DCS Control (0267)
        return ffx_result(ffxOpticalflowContextDispatch(
            &ffx_context,
            &dispatch));
    }

    [[nodiscard]] HRESULT record_nvidia_pair(
        WorkSlot& slot,
        const RollingSource& previous_source,
        const RollingSource& current_source,
        std::span<const D3D12ReprojectionView> target_views,
        std::uint32_t synthetic_destination_index,
        std::uint32_t current_destination_index,
        const std::optional<OverlayPlacement>& debug_marker) noexcept {
        if (slot.synthesis_command_list == nullptr) {
            return E_UNEXPECTED;
        }
        dred_marker(slot.command_list.Get(), "OFXR NVIDIA pack begin");
        ID3D12Resource* previous_resource = previous_source.resource.Get();
        ID3D12Resource* current_resource = current_source.resource.Get();
        ID3D12Resource* const current_destination =
            current_destinations[current_destination_index].resource.Get();
        // DCS Control (0049): with the HUD symbology taken out, the pack and
        // the composition read the clean copies; the current output's copy
        // still reads the real frame.
        ID3D12Resource* const current_copy_resource = current_resource;
        record_hud_removal(slot.command_list.Get(), slot, previous_source, current_source, target_views,
            &previous_resource, &current_resource);
        const bool current_cleaned = current_resource != current_copy_resource;
        create_source_views(slot, previous_resource, current_resource);
        if (nvidia_gpu_timing_enabled) {
            slot.timing_metadata = {};
            slot.timing_metadata.previous_serial = previous_source.ticket.serial;
            slot.timing_metadata.current_serial = current_source.ticket.serial;
            slot.timing_metadata.eye_count = image_description.DepthOrArraySize;
            slot.command_list->EndQuery(
                nvidia_timestamp_heap.Get(),
                D3D12_QUERY_TYPE_TIMESTAMP,
                slot.timing_query_base + kNvidiaTimestampPackBegin);
        }

        std::array<D3D12_RESOURCE_BARRIER,
                   2U + 2U * kMaxReprojectionViews> before_pack{};
        UINT before_pack_count = 0;
        before_pack[before_pack_count++] = transition_barrier(
            previous_resource,
            D3D12_RESOURCE_STATE_COMMON,
            kShaderReadState);
        before_pack[before_pack_count++] = transition_barrier(
            current_resource,
            D3D12_RESOURCE_STATE_COMMON,
            kShaderReadState);
        for (UINT eye_index = 0;
             eye_index < image_description.DepthOrArraySize;
             ++eye_index) {
            NvidiaEyeResources& eye = slot.nvidia_eyes[eye_index];
            before_pack[before_pack_count++] = transition_barrier(
                eye.previous_input.Get(),
                D3D12_RESOURCE_STATE_COMMON,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            before_pack[before_pack_count++] = transition_barrier(
                eye.current_input.Get(),
                D3D12_RESOURCE_STATE_COMMON,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        slot.command_list->ResourceBarrier(before_pack_count, before_pack.data());

        ID3D12DescriptorHeap* heaps[] = {slot.descriptor_heap.Get()};
        slot.command_list->SetDescriptorHeaps(1, heaps);
        slot.command_list->SetComputeRootSignature(root_signature.Get());
        const D3D12_GPU_DESCRIPTOR_HANDLE gpu_start =
            slot.descriptor_heap->GetGPUDescriptorHandleForHeapStart();
        slot.command_list->SetPipelineState(
            nvidia_input_format == DXGI_FORMAT_R8_UNORM
                ? nvidia_luma_pack_pipeline.Get()
                : nvidia_pack_pipeline.Get());

        SynthesisParameters parameters{};
        parameters.synthesis_flags = packed_synthesis_fraction(synthetic_fraction) |
            occlusion_aware_flag() | foveated_alpha_flag(); // DCS Control (0030); foveated layers
        parameters.width = static_cast<UINT>(image_description.Width);
        parameters.height = image_description.Height;
        parameters.array_size = image_description.DepthOrArraySize;
        parameters.packed_width = packed_width;
        parameters.packed_height = packed_height;
        parameters.packed_eye_stride = packed_eye_stride;
        parameters.flow_width = flow_width;
        parameters.flow_height = flow_height;
        parameters.flow_block_size = flow_block_size;
        if ((nvidia_options.fg_quality & kFgQualityFlowInputFill) != 0U) {
            parameters.use_game_motion |= kPackFillUncoveredBit; // DCS Control (0260)
        }
        for (UINT view_index = 0;
             view_index < static_cast<UINT>(target_views.size());
             ++view_index) {
            parameters.previous_mappings[view_index] = make_camera_mapping(
                previous_source.views[view_index],
                target_views[view_index],
                static_cast<UINT>(image_description.Width),
                image_description.Height);
        }
        for (UINT eye_index = 0;
             eye_index < image_description.DepthOrArraySize;
             ++eye_index) {
            parameters.slice = eye_index;
            const D3D12_GPU_DESCRIPTOR_HANDLE block = offset_gpu_handle(
                gpu_start,
                eye_index * kDescriptorBlockSize,
                descriptor_increment);
            slot.command_list->SetComputeRootDescriptorTable(0, block);
            slot.command_list->SetComputeRootDescriptorTable(
                1,
                offset_gpu_handle(
                    block,
                    kSrvDescriptorCount,
                    descriptor_increment));
            slot.command_list->SetComputeRoot32BitConstants(
                2,
                kSynthesisConstantCount,
                &parameters,
                0);
            slot.command_list->Dispatch(
                (packed_width + 7U) / 8U,
                (packed_height + 7U) / 8U,
                1);
        }

        std::array<D3D12_RESOURCE_BARRIER,
                   2U * kMaxReprojectionViews> uav_barriers{};
        UINT uav_barrier_count = 0;
        for (UINT eye_index = 0;
             eye_index < image_description.DepthOrArraySize;
             ++eye_index) {
            NvidiaEyeResources& eye = slot.nvidia_eyes[eye_index];
            uav_barriers[uav_barrier_count++] =
                uav_barrier(eye.previous_input.Get());
            uav_barriers[uav_barrier_count++] =
                uav_barrier(eye.current_input.Get());
        }
        slot.command_list->ResourceBarrier(
            uav_barrier_count,
            uav_barriers.data());

        std::array<D3D12_RESOURCE_BARRIER,
                   2U + 2U * kMaxReprojectionViews> after_pack{};
        UINT after_pack_count = 0;
        after_pack[after_pack_count++] = transition_barrier(
            previous_resource,
            kShaderReadState,
            D3D12_RESOURCE_STATE_COMMON);
        after_pack[after_pack_count++] = transition_barrier(
            current_resource,
            kShaderReadState,
            D3D12_RESOURCE_STATE_COMMON);
        for (UINT eye_index = 0;
             eye_index < image_description.DepthOrArraySize;
             ++eye_index) {
            NvidiaEyeResources& eye = slot.nvidia_eyes[eye_index];
            after_pack[after_pack_count++] = transition_barrier(
                eye.previous_input.Get(),
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_COMMON);
            after_pack[after_pack_count++] = transition_barrier(
                eye.current_input.Get(),
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_COMMON);
        }
        slot.command_list->ResourceBarrier(after_pack_count, after_pack.data());
        dred_marker(slot.command_list.Get(), "OFXR NVIDIA pack complete");
        // DCS VR Control (0010): the smooth cursor's detection, in a list of
        // its own that execute_nvidia_and_signal queues after the pack, where
        // it runs while the optical-flow engine works.
        if (cursor_plan.run && slot.cursor_command_list != nullptr) {
            ID3D12GraphicsCommandList* const cursor = slot.cursor_command_list.Get();
            HRESULT cursor_result = slot.cursor_allocator->Reset();
            if (SUCCEEDED(cursor_result)) {
                cursor_result = cursor->Reset(slot.cursor_allocator.Get(), nullptr);
            }
            if (FAILED(cursor_result)) {
                return cursor_result;
            }
            const std::array<D3D12_RESOURCE_BARRIER, 2> cursor_before{
                transition_barrier(previous_resource, D3D12_RESOURCE_STATE_COMMON,
                    kShaderReadState),
                transition_barrier(current_resource, D3D12_RESOURCE_STATE_COMMON,
                    kShaderReadState)};
            cursor->ResourceBarrier(
                static_cast<UINT>(cursor_before.size()), cursor_before.data());
            record_cursor_detection(cursor, slot, previous_source, target_views);
            const std::array<D3D12_RESOURCE_BARRIER, 2> cursor_after{
                transition_barrier(previous_resource, kShaderReadState,
                    D3D12_RESOURCE_STATE_COMMON),
                transition_barrier(current_resource, kShaderReadState,
                    D3D12_RESOURCE_STATE_COMMON)};
            cursor->ResourceBarrier(
                static_cast<UINT>(cursor_after.size()), cursor_after.data());
            cursor_result = cursor->Close();
            if (FAILED(cursor_result)) {
                slot.cursor_recorded = false;
                return cursor_result;
            }
        }
        if (nvidia_gpu_timing_enabled) {
            slot.command_list->EndQuery(
                nvidia_timestamp_heap.Get(),
                D3D12_QUERY_TYPE_TIMESTAMP,
                slot.timing_query_base + kNvidiaTimestampPackEnd);
        }

        ID3D12GraphicsCommandList* const synthesis =
            slot.synthesis_command_list.Get();
        dred_marker(synthesis, "OFXR NVIDIA composition begin");
        if (nvidia_gpu_timing_enabled) {
            synthesis->EndQuery(
                nvidia_timestamp_heap.Get(),
                D3D12_QUERY_TYPE_TIMESTAMP,
                slot.timing_query_base +
                    kNvidiaTimestampCompositionBegin);
        }
        // HUD fix: the still mask's passes read the flow too.
        const D3D12_RESOURCE_STATES flow_read_state =
            hud_fix_enabled() ? kShaderReadState : D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        std::array<D3D12_RESOURCE_BARRIER,
                   2U + 4U * kMaxReprojectionViews> before_synthesis{};
        UINT before_synthesis_count = 0;
        before_synthesis[before_synthesis_count++] = transition_barrier(
            previous_resource,
            D3D12_RESOURCE_STATE_COMMON,
            kShaderReadState);
        before_synthesis[before_synthesis_count++] = transition_barrier(
            current_resource,
            D3D12_RESOURCE_STATE_COMMON,
            kShaderReadState);
        for (UINT eye_index = 0;
             eye_index < image_description.DepthOrArraySize;
             ++eye_index) {
            NvidiaEyeResources& eye = slot.nvidia_eyes[eye_index];
            before_synthesis[before_synthesis_count++] = transition_barrier(
                eye.flow.Get(),
                D3D12_RESOURCE_STATE_COMMON,
                flow_read_state);
            before_synthesis[before_synthesis_count++] = transition_barrier(
                eye.cost.Get(),
                D3D12_RESOURCE_STATE_COMMON,
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            if (nvidia_options.bidirectional) {
                before_synthesis[before_synthesis_count++] = transition_barrier(
                    eye.backward_flow.Get(),
                    D3D12_RESOURCE_STATE_COMMON,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                before_synthesis[before_synthesis_count++] = transition_barrier(
                    eye.backward_cost.Get(),
                    D3D12_RESOURCE_STATE_COMMON,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            }
        }
        synthesis->ResourceBarrier(
            before_synthesis_count,
            before_synthesis.data());
        // Foveated layers, round 7: the periphery layer's flow for the fill
        // (nothing without foveated_layers and a link).
        begin_foveated_flow(synthesis, slot, parameters, target_views);
        // DCS Control (0031): the cockpit mask, resampled into the target
        // views (counted in the composition's time).
        parameters.synthesis_flags |= record_cockpit_mask(
            synthesis, slot, previous_source, target_views);
        // DCS Control (0036): DCS's motion vectors, resampled into the target
        // views (counted in the composition's time as well).
        record_dcs_motion(synthesis, slot, previous_source, target_views);
        record_still_mask(synthesis, slot, parameters, previous_source.ticket.serial, target_views); // HUD fix

        synthesis->SetDescriptorHeaps(1, heaps);
        synthesis->SetGraphicsRootSignature(root_signature.Get());
        synthesis->SetPipelineState(composition_pipeline( // DCS Control (0031)
            nvidia_options.bidirectional
                ? nvidia_bidirectional_graphics_pipeline.Get()
                : nvidia_graphics_pipeline.Get()));

        dred_marker(synthesis, "OFXR NVIDIA composition draw");
        synthesis->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        const D3D12_CPU_DESCRIPTOR_HANDLE rtv_start =
            rtv_heap->GetCPUDescriptorHandleForHeapStart();
        // DCS VR Control (0008): each target view's visibility mask.
        const auto view_masks = write_view_masks(slot, target_views);
        // DCS VR Control (0011): 3X composes both synthetics in one pass.
        // DCS Control (0031): with a mask, its masked counterpart, or two
        // passes where that could not be made.
        ID3D12PipelineState* const triple_plain = nvidia_options.bidirectional
            ? nvidia_triple_bidirectional_graphics_pipeline.Get()
            : nvidia_triple_graphics_pipeline.Get();
        // DCS Control (0035): with depth its depth counterpart, or the masked
        // one where that could not be made (it reads the mask alone).
        ID3D12PipelineState* const triple_depth =
            pair_depth_bound && pair_mask_bound ? depth_pipeline(triple_plain) : nullptr;
        // DCS Control (0036): with MVs their counterpart, where it exists.
        ID3D12PipelineState* const triple_motion =
            pair_motion_bound ? motion_pipeline(triple_plain, pair_depth_bound) : nullptr;
        ID3D12PipelineState* const triple_pipeline = triple_motion != nullptr ? triple_motion
            : triple_depth != nullptr                                        ? triple_depth
            : pair_mask_bound                                                ? masked_pipeline(triple_plain)
                                                                             : triple_plain;
        // DCS Control (0210): any pair of two outputs or more (free cadence's
        // slots: a synthetic and the current output, or a pair of three whose
        // third is the current output, composed after it on its own).
        const bool triple_pass = synthetic_output_count() >= 2U && triple_pipeline != nullptr;
        if (triple_pass) {
            ID3D12PipelineState* const bound = with_extras(triple_pipeline); // DCS Control (0123)
            synthesis->SetPipelineState(bound);
            const UINT first_rtvs[2] = {
                synthetic_output_first_rtv(0, synthetic_destination_index),
                synthetic_output_first_rtv(1, synthetic_destination_index)};
            const UINT second_fraction =
                packed_synthesis_fraction(synthetic_output_fraction(1)) >> 8U;
            for (UINT view_index = 0;
                 view_index < static_cast<UINT>(target_views.size());
                 ++view_index) {
                const UINT slice = resolved_array_slice(
                    target_views[view_index],
                    view_index,
                    target_views.size(),
                    image_description.DepthOrArraySize);
                parameters.slice = slice;
                parameters.view_index = view_index;
                parameters.game_motion_padding = second_fraction;
                const D3D12_GPU_DESCRIPTOR_HANDLE block = offset_gpu_handle(
                    gpu_start,
                    slice * kDescriptorBlockSize,
                    descriptor_increment);
                synthesis->SetGraphicsRootDescriptorTable(0, block);
                synthesis->SetGraphicsRootDescriptorTable(
                    1,
                    offset_gpu_handle(
                        block,
                        kSrvDescriptorCount,
                        descriptor_increment));
                const D3D12_CPU_DESCRIPTOR_HANDLE rtvs[2] = {
                    offset_cpu_handle(rtv_start, first_rtvs[0] + slice, rtv_increment),
                    offset_cpu_handle(rtv_start, first_rtvs[1] + slice, rtv_increment)};
                set_viewport_and_scissor(
                    synthesis,
                    target_views[view_index].image_rect,
                    static_cast<UINT>(image_description.Width),
                    image_description.Height);
                for (UINT output = 0; output < 2U; ++output) {
                    parameters.synthesis_flags = (parameters.synthesis_flags & kSynthesisKeptBits) |
                        packed_synthesis_fraction(synthetic_output_fraction(output));
                    parameters.synthesis_flags = view_masks[view_index].second != 0
                        ? (parameters.synthesis_flags | 2U)
                        : (parameters.synthesis_flags & ~2U);
                    apply_cockpit_depth(parameters, view_index); // DCS Control (0035)
                    apply_foveated_flow(parameters, view_index); // foveated layers, round 7
                    apply_dcs_motion(parameters, view_index, 0U); // DCS Control (0036)
                    apply_quality(parameters); // DCS Control (0104)
                    synthesis->SetGraphicsRoot32BitConstants(
                        2,
                        kSynthesisConstantCount,
                        &parameters,
                        0);
                    if (output == 0U) {
                        synthesis->OMSetRenderTargets(2, rtvs, FALSE, nullptr);
                        draw_view(synthesis, view_masks[view_index]); // DCS Control (0057)
                    }
                    // The cursor and the marker are per synthetic.
                    synthesis->OMSetRenderTargets(1, &rtvs[output], FALSE, nullptr);
                    draw_cursor_region(synthesis, slot, bound); // 0010
                    clear_synthetic_marker(synthesis, rtvs[output], target_views[view_index],
                        static_cast<UINT>(image_description.Width), image_description.Height, debug_marker);
                }
            }
            parameters.game_motion_padding = 0U;
        }
        for (UINT output = triple_pass ? 2U : 0U; output < synthetic_output_count(); ++output) {
            // DCS Control (0210): a third output: the MVs resampled for its
            // instant (output 0's slices), and the one-output composition.
            const bool third = output == 2U;
            if (third) {
                resample_dcs_motion_output(synthesis, slot, synthetic_output_fraction(output));
                synthesis->SetPipelineState(composition_pipeline(nvidia_options.bidirectional
                    ? nvidia_bidirectional_graphics_pipeline.Get()
                    : nvidia_graphics_pipeline.Get()));
            }
            parameters.synthesis_flags = (parameters.synthesis_flags & kSynthesisKeptBits) |
                packed_synthesis_fraction(synthetic_output_fraction(output));
            const UINT first_rtv = synthetic_output_first_rtv(output, synthetic_destination_index);
            for (UINT view_index = 0;
                 view_index < static_cast<UINT>(target_views.size());
                 ++view_index) {
                const UINT slice = resolved_array_slice(
                    target_views[view_index],
                    view_index,
                    target_views.size(),
                    image_description.DepthOrArraySize);
                parameters.slice = slice;
                parameters.view_index = view_index;
                parameters.synthesis_flags = view_masks[view_index].second != 0
                    ? (parameters.synthesis_flags | 2U)
                    : (parameters.synthesis_flags & ~2U);
                apply_cockpit_depth(parameters, view_index); // DCS Control (0035)
                apply_foveated_flow(parameters, view_index); // foveated layers, round 7
                // DCS Control (0036): the MVs' bits; without the single-pass
                // 3X composition, two passes: the second does not count.
                // DCS Control (0210): a third output reads output 0's slices.
                apply_dcs_motion(parameters, view_index, third ? 0U : output);
                apply_quality(parameters); // DCS Control (0104)
                const D3D12_GPU_DESCRIPTOR_HANDLE block = offset_gpu_handle(
                    gpu_start,
                    slice * kDescriptorBlockSize,
                    descriptor_increment);
                synthesis->SetGraphicsRootDescriptorTable(0, block);
                synthesis->SetGraphicsRootDescriptorTable(
                    1,
                    offset_gpu_handle(
                        block,
                        kSrvDescriptorCount,
                        descriptor_increment));
                synthesis->SetGraphicsRoot32BitConstants(
                    2,
                    kSynthesisConstantCount,
                    &parameters,
                    0);
                const D3D12_CPU_DESCRIPTOR_HANDLE rtv = offset_cpu_handle(
                    rtv_start,
                    first_rtv + slice,
                    rtv_increment);
                synthesis->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
                set_viewport_and_scissor(
                    synthesis,
                    target_views[view_index].image_rect,
                    static_cast<UINT>(image_description.Width),
                    image_description.Height);
                draw_view(synthesis, view_masks[view_index]); // DCS Control (0057)
                draw_cursor_region(synthesis, slot,
                    composition_pipeline(nvidia_options.bidirectional
                        ? nvidia_bidirectional_graphics_pipeline.Get()
                        : nvidia_graphics_pipeline.Get())); // 0010, 0031
                clear_synthetic_marker(synthesis, rtv, target_views[view_index],
                    static_cast<UINT>(image_description.Width), image_description.Height, debug_marker);
            }
        }
        // DCS Control (0282): the monocle and its like, before its symbology.
        record_head_mesh(synthesis, slot, parameters, target_views, synthetic_destination_index, true);
        // DCS Control (0049): the nearest frame's HUD symbology back into
        // every synthetic, after its composition.
        record_hud_readd(synthesis, slot, previous_source, current_source, target_views,
            synthetic_destination_index);

        finish_still_mask(synthesis); // HUD fix
        finish_cockpit_mask(synthesis); // DCS Control (0031)
        finish_dcs_motion(synthesis, slot); // DCS Control (0036)
        end_foveated_flow(synthesis, slot); // foveated layers, round 7
        std::array<D3D12_RESOURCE_BARRIER,
                   3U + 4U * kMaxReprojectionViews> before_current_copy{};
        UINT before_current_copy_count = 0;
        for (UINT eye_index = 0;
             eye_index < image_description.DepthOrArraySize;
             ++eye_index) {
            NvidiaEyeResources& eye = slot.nvidia_eyes[eye_index];
            before_current_copy[before_current_copy_count++] =
                transition_barrier(
                    eye.flow.Get(),
                    flow_read_state,
                    D3D12_RESOURCE_STATE_COMMON);
            before_current_copy[before_current_copy_count++] =
                transition_barrier(
                    eye.cost.Get(),
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    D3D12_RESOURCE_STATE_COMMON);
            if (nvidia_options.bidirectional) {
                before_current_copy[before_current_copy_count++] =
                    transition_barrier(
                        eye.backward_flow.Get(),
                        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                        D3D12_RESOURCE_STATE_COMMON);
                before_current_copy[before_current_copy_count++] =
                    transition_barrier(
                        eye.backward_cost.Get(),
                        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                        D3D12_RESOURCE_STATE_COMMON);
            }
        }
        before_current_copy[before_current_copy_count++] = transition_barrier(
            previous_resource,
            kShaderReadState,
            D3D12_RESOURCE_STATE_COMMON);
        if (current_cleaned) {
            // DCS Control (0049): the clean copy is done with here; the copy
            // below takes the real frame from COMMON.
            before_current_copy[before_current_copy_count++] = transition_barrier(
                current_resource, kShaderReadState, D3D12_RESOURCE_STATE_COMMON);
        }
        synthesis->ResourceBarrier(
            before_current_copy_count,
            before_current_copy.data());
        // DCS Control (0055): the removal in place undone (every composition
        // and re-add is above): the capture and the current copy below read
        // the true originals.
        // DCS Control (0063): no copy-back after a removal: the pair (its
        // pack holds the removal) is not submitted.
        if (!record_hud_restore_after_pair(synthesis, D3D12_RESOURCE_STATE_COMMON, // DCS Control (0056)
                current_cleaned ? D3D12_RESOURCE_STATE_COMMON : kShaderReadState, &slot)) {
            return E_ABORT;
        }
        // DCS Control (0053): the developer's HUD capture, now and then.
        record_hud_capture(synthesis, previous_source, current_source, target_views,
            synthetic_destination_index, current_cleaned);
        if (nvidia_gpu_timing_enabled && nvidia_timestamp_heap) {
            // Last mark of the pair's synthesis, before the current copy
            // that is submitted separately. The span therefore covers
            // exactly the work the synthetic frame is waiting on.
            synthesis->EndQuery(
                nvidia_timestamp_heap.Get(),
                D3D12_QUERY_TYPE_TIMESTAMP,
                slot.timing_query_base + kSpanEnd);
        }
        // DCS Control (0210): the current output drawn above (free cadence's
        // slots): no copy; the real frame back to COMMON, as the copy leaves it.
        if (current_output_fraction || current_in_place) { // 0278
            if (!current_cleaned) {
                const D3D12_RESOURCE_BARRIER done = transition_barrier(
                    current_copy_resource, kShaderReadState, D3D12_RESOURCE_STATE_COMMON);
                slot.current_copy_command_list->ResourceBarrier(1, &done);
            }
        } else {
            // The copy's own transitions travel with the copy, so the resources
            // are left in their normal states while it waits to be submitted.
            const std::array<D3D12_RESOURCE_BARRIER, 2> before_copy_states{
                transition_barrier(
                    current_copy_resource, // DCS Control (0049): the real frame
                    current_cleaned ? D3D12_RESOURCE_STATE_COMMON : kShaderReadState,
                    D3D12_RESOURCE_STATE_COPY_SOURCE),
                transition_barrier(
                    current_destination,
                    release_state,
                    D3D12_RESOURCE_STATE_COPY_DEST),
            };
            const std::uint32_t current_copy_token =
                copy_time_begin(slot, slot.current_copy_command_list.Get(), CopyGpuKind::current); // 0156
            slot.current_copy_command_list->ResourceBarrier(
                static_cast<UINT>(before_copy_states.size()),
                before_copy_states.data());
            // Recorded here but submitted only after the synthetic frame has gone
            // to the runtime; see flush_current_copy.
            dred_marker(slot.current_copy_command_list.Get(), "OFXR NVIDIA current copy");
            slot.current_copy_command_list->CopyResource(
                current_destination,
                current_copy_resource);
            // DIAGNOSTIC. The real frame is otherwise indistinguishable from one
            // that never arrived: the purple marker rides only on the synthetic,
            // so a steady purple square means either "only synthetics are shown"
            // or "both are shown and 45 Hz reads as steady". Green, offset to the
            // right of the purple one, separates those two readings in one look.
            if (debug_marker) {
                constexpr float green[4]{0.0F, 0.9F, 0.2F, 1.0F};
                const auto marker_to_rt = transition_barrier(
                    current_destination,
                    D3D12_RESOURCE_STATE_COPY_DEST,
                    D3D12_RESOURCE_STATE_RENDER_TARGET);
                slot.current_copy_command_list->ResourceBarrier(1, &marker_to_rt);
                const D3D12_CPU_DESCRIPTOR_HANDLE marker_rtv_start =
                    rtv_heap->GetCPUDescriptorHandleForHeapStart();
                const UINT marker_first_rtv = current_rtv_base +
                    current_destination_index * image_description.DepthOrArraySize;
                for (UINT marker_view = 0;
                     marker_view < static_cast<UINT>(target_views.size());
                     ++marker_view) {
                    const UINT marker_slice = resolved_array_slice(
                        target_views[marker_view],
                        marker_view,
                        target_views.size(),
                        image_description.DepthOrArraySize);
                    clear_synthetic_marker(
                        slot.current_copy_command_list.Get(),
                        offset_cpu_handle(
                            marker_rtv_start,
                            marker_first_rtv + marker_slice,
                            rtv_increment),
                        target_views[marker_view],
                        static_cast<UINT>(image_description.Width),
                        image_description.Height,
                        debug_marker,
                        green,
                        1.6F);
                }
                const auto marker_from_rt = transition_barrier(
                    current_destination,
                    D3D12_RESOURCE_STATE_RENDER_TARGET,
                    D3D12_RESOURCE_STATE_COPY_DEST);
                slot.current_copy_command_list->ResourceBarrier(1, &marker_from_rt);
            }
            const std::array<D3D12_RESOURCE_BARRIER, 2> after_current_copy{
                transition_barrier(
                    current_copy_resource, // DCS Control (0049)
                    D3D12_RESOURCE_STATE_COPY_SOURCE,
                    D3D12_RESOURCE_STATE_COMMON),
                transition_barrier(
                    current_destination,
                    D3D12_RESOURCE_STATE_COPY_DEST,
                    release_state),
            };
            slot.current_copy_command_list->ResourceBarrier(
                static_cast<UINT>(after_current_copy.size()),
                after_current_copy.data());
            copy_time_end(slot, slot.current_copy_command_list.Get(), current_copy_token,
                copy_time_bytes(current_destination)); // 0156
        }
        if (nvidia_gpu_timing_enabled) {
            synthesis->EndQuery(
                nvidia_timestamp_heap.Get(),
                D3D12_QUERY_TYPE_TIMESTAMP,
                slot.timing_query_base + kNvidiaTimestampCompositionEnd);
            write_unused_cursor_marks(synthesis, slot); // 0010
            slot.timing_resolved = true; // DCS Control (0275)
            synthesis->ResolveQueryData(
                nvidia_timestamp_heap.Get(),
                D3D12_QUERY_TYPE_TIMESTAMP,
                slot.timing_query_base,
                kTimestampCount,
                nvidia_timestamp_readback.Get(),
                static_cast<UINT64>(slot.timing_query_base) *
                    sizeof(std::uint64_t));
        }
        dred_marker(synthesis, "OFXR NVIDIA composition complete");
        return S_OK;
    }

    [[nodiscard]] HRESULT record_pair(
        WorkSlot& slot,
        const RollingSource& previous_source,
        const RollingSource& current_source,
        std::span<const D3D12ReprojectionView> target_views,
        std::uint32_t synthetic_destination_index,
        std::uint32_t current_destination_index,
        const std::optional<OverlayPlacement>& debug_marker,
        bool* used_game_motion) noexcept {
        if (used_game_motion == nullptr) return E_POINTER;
        *used_game_motion = false;
        hud_pair = {}; // DCS Control (0049)
        slot.hud_restore_recorded = false; // DCS Control (0055)
        hud_track = {}; // DCS Control (0056)
        hud_capture_outcome = {}; // DCS Control (0053)
        if (valid_game_motion_pair(previous_source, current_source)) {
            const HRESULT result = record_game_motion_pair(slot, previous_source,
                current_source, target_views, synthetic_destination_index,
                current_destination_index, debug_marker);
            if (SUCCEEDED(result)) {
                *used_game_motion = true;
                // DCS Control (0049): that path leaves the symbology alone.
                if (hud_enabled() && pair_mask_current && pair_mask_current->hud) {
                    count_hud_fallback(kHudFallbackGameMotion, target_views.size());
                }
                return result;
            }
            report_dlss_motion_vector_status(DlssMotionVectorStatus::invalid_input);
        } else if (current_source.motion_vectors) {
            report_dlss_motion_vector_status(DlssMotionVectorStatus::temporal_mismatch);
        }
        if (backend == D3D12OpticalFlowBackend::nvidia) {
            return record_nvidia_pair(
                slot,
                previous_source,
                current_source,
                target_views,
                synthetic_destination_index,
                current_destination_index,
                debug_marker);
        }
        ID3D12Resource* previous_resource = previous_source.resource.Get();
        ID3D12Resource* current_resource = current_source.resource.Get();
        ID3D12Resource* const current_destination =
            current_destinations[current_destination_index].resource.Get();
        // DCS Control (0049): as the NVIDIA path: the clean copies for the
        // pack and the composition, the real frame for the current copy.
        ID3D12Resource* const current_copy_resource = current_resource;
        record_hud_removal(slot.command_list.Get(), slot, previous_source, current_source, target_views,
            &previous_resource, &current_resource);
        const bool current_cleaned = current_resource != current_copy_resource;
        create_source_views(slot, previous_resource, current_resource);
        dred_marker(slot.command_list.Get(), "OFXR FidelityFX pair begin");

        const std::array<D3D12_RESOURCE_BARRIER, 2> before_synthesis{
            transition_barrier(
                previous_resource,
                D3D12_RESOURCE_STATE_COMMON,
                kShaderReadState),
            transition_barrier(
                current_resource,
                D3D12_RESOURCE_STATE_COMMON,
                kShaderReadState),
        };
        slot.command_list->ResourceBarrier(
            static_cast<UINT>(before_synthesis.size()),
            before_synthesis.data());

        const D3D12_RESOURCE_BARRIER before_pack = transition_barrier(
            packed_color.Get(),
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        slot.command_list->ResourceBarrier(1, &before_pack);

        ID3D12DescriptorHeap* heaps[] = {slot.descriptor_heap.Get()};
        slot.command_list->SetDescriptorHeaps(1, heaps);
        slot.command_list->SetComputeRootSignature(root_signature.Get());
        const D3D12_GPU_DESCRIPTOR_HANDLE gpu_start =
            slot.descriptor_heap->GetGPUDescriptorHandleForHeapStart();
        slot.command_list->SetComputeRootDescriptorTable(0, gpu_start);
        slot.command_list->SetComputeRootDescriptorTable(
            1,
            offset_gpu_handle(
                gpu_start,
                kSrvDescriptorCount,
                descriptor_increment));
        slot.command_list->SetPipelineState(pack_pipeline.Get());
        // DCS Control (0275): the stage marks, as NVIDIA's: a prime runs the pack
        // and the flow again, so 1X does not free them (see split_synthesis_gpu_time).
        const auto stage_mark = [&](UINT index) {
            if (nvidia_gpu_timing_enabled && nvidia_timestamp_heap) {
                slot.command_list->EndQuery(nvidia_timestamp_heap.Get(),
                    D3D12_QUERY_TYPE_TIMESTAMP, slot.timing_query_base + index);
            }
        };
        stage_mark(kNvidiaTimestampPackBegin);

        SynthesisParameters parameters{};
        parameters.synthesis_flags = packed_synthesis_fraction(synthetic_fraction) |
            occlusion_aware_flag() | foveated_alpha_flag(); // DCS Control (0030); foveated layers
        parameters.width = static_cast<UINT>(image_description.Width);
        parameters.height = image_description.Height;
        parameters.array_size = image_description.DepthOrArraySize;
        parameters.packed_width = packed_width;
        parameters.packed_height = packed_height;
        parameters.packed_eye_stride = packed_eye_stride;
        parameters.flow_width = flow_width;
        parameters.flow_height = flow_height;
        parameters.flow_block_size = flow_block_size;
        parameters.use_game_motion |= fidelityfx_pack_bits(); // DCS Control (0261)
        parameters.slice = 0;
        for (UINT view_index = 0;
             view_index < static_cast<UINT>(target_views.size());
             ++view_index) {
            parameters.previous_mappings[view_index] = make_camera_mapping(
                previous_source.views[view_index],
                target_views[view_index],
                static_cast<UINT>(image_description.Width),
                image_description.Height);
        }
        slot.command_list->SetComputeRoot32BitConstants(
            2,
            kSynthesisConstantCount,
            &parameters,
            0);
        slot.command_list->Dispatch(
            (packed_width + 7U) / 8U,
            (packed_height + 7U) / 8U,
            1);
        dred_marker(slot.command_list.Get(), "OFXR FidelityFX packed input complete");
        const D3D12_RESOURCE_BARRIER before_fidelityfx = transition_barrier(
            packed_color.Get(),
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        slot.command_list->ResourceBarrier(1, &before_fidelityfx);
        stage_mark(kNvidiaTimestampPackEnd); // DCS Control (0275)

        const FfxResourceStates first_output_state = flow_output_consumed
            ? FFX_RESOURCE_STATE_PIXEL_READ
            : FFX_RESOURCE_STATE_UNORDERED_ACCESS;
        HRESULT result = dispatch_fidelityfx(
            slot.command_list.Get(),
            first_output_state);
        if (FAILED(result)) {
            return result;
        }
        stage_mark(kNvidiaTimestampCompositionBegin); // DCS Control (0275)
        dred_marker(slot.command_list.Get(), "OFXR FidelityFX optical-flow complete");

        if (!flow_output_consumed) {
            const std::array<D3D12_RESOURCE_BARRIER, 2> before_pixel{
                transition_barrier(
                    optical_flow_vector.Get(),
                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                transition_barrier(
                    optical_flow_scene_change.Get(),
                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
            };
            slot.command_list->ResourceBarrier(
                static_cast<UINT>(before_pixel.size()),
                before_pixel.data());
        }
        flow_output_consumed = true;
        // DCS VR Control (0010).
        if (cursor_plan.run) {
            record_cursor_detection(
                slot.command_list.Get(), slot, previous_source, target_views);
        }
        // DCS Control (0031): the cockpit mask, resampled into the target views.
        parameters.synthesis_flags |= record_cockpit_mask(
            slot.command_list.Get(), slot, previous_source, target_views);

        slot.command_list->SetDescriptorHeaps(1, heaps);
        slot.command_list->SetGraphicsRootSignature(root_signature.Get());
        slot.command_list->SetGraphicsRootDescriptorTable(0, gpu_start);
        slot.command_list->SetGraphicsRootDescriptorTable(
            1,
            offset_gpu_handle(
                gpu_start,
                kSrvDescriptorCount,
                descriptor_increment));
        slot.command_list->SetPipelineState(
            composition_pipeline(graphics_pipeline.Get())); // DCS Control (0031)
        dred_marker(slot.command_list.Get(), "OFXR FidelityFX composition draw");
        slot.command_list->IASetPrimitiveTopology(
            D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        const D3D12_CPU_DESCRIPTOR_HANDLE rtv_start =
            rtv_heap->GetCPUDescriptorHandleForHeapStart();
        // DCS VR Control (0008): each target view's visibility mask.
        const auto view_masks = write_view_masks(slot, target_views);
        synthetic_draw_barriers(slot.command_list.Get(), synthetic_destination_index, true,
            current_output_fraction.has_value()); // 0266
        for (UINT output = 0; output < synthetic_output_count(); ++output) {
            parameters.synthesis_flags = (parameters.synthesis_flags & kSynthesisKeptBits) |
                packed_synthesis_fraction(synthetic_output_fraction(output));
            const UINT first_rtv = synthetic_output_first_rtv(output, synthetic_destination_index); // 0210
            for (UINT view_index = 0;
                 view_index < static_cast<UINT>(target_views.size());
                 ++view_index) {
                const UINT slice = resolved_array_slice(
                    target_views[view_index],
                    view_index,
                    target_views.size(),
                    image_description.DepthOrArraySize);
                parameters.slice = slice;
                parameters.view_index = view_index;
                parameters.synthesis_flags = view_masks[view_index].second != 0
                    ? (parameters.synthesis_flags | 2U)
                    : (parameters.synthesis_flags & ~2U);
                apply_cockpit_depth(parameters, view_index); // DCS Control (0035)
                slot.command_list->SetGraphicsRoot32BitConstants(
                    2,
                    kSynthesisConstantCount,
                    &parameters,
                    0);
                const D3D12_CPU_DESCRIPTOR_HANDLE rtv = offset_cpu_handle(
                    rtv_start,
                    first_rtv + slice,
                    rtv_increment);
                slot.command_list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
                set_viewport_and_scissor(
                    slot.command_list.Get(),
                    target_views[view_index].image_rect,
                    static_cast<UINT>(image_description.Width),
                    image_description.Height);
                draw_view(slot.command_list.Get(), view_masks[view_index]);
                draw_cursor_region(slot.command_list.Get(), slot,
                    composition_pipeline(graphics_pipeline.Get())); // 0010, 0031
                clear_synthetic_marker(slot.command_list.Get(), rtv, target_views[view_index],
                    static_cast<UINT>(image_description.Width), image_description.Height, debug_marker);
            }
        }
        // DCS Control (0282): the monocle and its like, before its symbology.
        record_head_mesh(slot.command_list.Get(), slot, parameters, target_views, synthetic_destination_index, false);
        // DCS Control (0049): the nearest frame's HUD symbology back.
        record_hud_readd(slot.command_list.Get(), slot, previous_source, current_source, target_views,
            synthetic_destination_index);
        synthetic_draw_barriers(slot.command_list.Get(), synthetic_destination_index, false,
            current_output_fraction.has_value()); // 0266

        finish_cockpit_mask(slot.command_list.Get()); // DCS Control (0031)
        const std::array<D3D12_RESOURCE_BARRIER, 2> before_current_copy{
            transition_barrier(
                previous_resource,
                kShaderReadState,
                D3D12_RESOURCE_STATE_COMMON),
            // DCS Control (0049): with a clean copy, it is done with here.
            transition_barrier(
                current_resource,
                kShaderReadState,
                D3D12_RESOURCE_STATE_COMMON),
        };
        slot.command_list->ResourceBarrier(
            current_cleaned ? 2U : 1U,
            before_current_copy.data());
        // DCS Control (0055): the removal in place undone, as the NVIDIA path.
        // DCS Control (0063): no copy-back after a removal: the list holding
        // both is not submitted.
        if (!record_hud_restore_after_pair(slot.command_list.Get(), D3D12_RESOURCE_STATE_COMMON, // DCS Control (0056)
                current_cleaned ? D3D12_RESOURCE_STATE_COMMON : kShaderReadState, &slot)) {
            return E_ABORT;
        }
        // DCS Control (0053): the developer's HUD capture, now and then.
        record_hud_capture(slot.command_list.Get(), previous_source, current_source, target_views,
            synthetic_destination_index, current_cleaned);
        stage_mark(kNvidiaTimestampCompositionEnd); // DCS Control (0275)
        if (nvidia_gpu_timing_enabled && nvidia_timestamp_heap) {
            // Last mark of the pair's synthesis, before the current copy
            // that is submitted separately. The span therefore covers
            // exactly the work the synthetic frame is waiting on.
            slot.command_list->EndQuery(
                nvidia_timestamp_heap.Get(),
                D3D12_QUERY_TYPE_TIMESTAMP,
                slot.timing_query_base + kSpanEnd);
            // Only this path records a resolve of its own; the NVIDIA path
            // resolves on its synthesis list. Without one the span marks
            // never reach the readback buffer at all.
            write_unused_cursor_marks(slot.command_list.Get(), slot); // 0010
            slot.timing_resolved = true; // DCS Control (0275)
            slot.command_list->ResolveQueryData(
                nvidia_timestamp_heap.Get(),
                D3D12_QUERY_TYPE_TIMESTAMP,
                slot.timing_query_base,
                kTimestampCount,
                nvidia_timestamp_readback.Get(),
                static_cast<UINT64>(slot.timing_query_base) *
                    sizeof(std::uint64_t));
        }
        // DCS Control (0210): the current output drawn above (free cadence's
        // slots): no copy; the real frame back to COMMON, as the copy leaves it.
        if (current_output_fraction || current_in_place) { // 0278
            if (!current_cleaned) {
                const D3D12_RESOURCE_BARRIER done = transition_barrier(
                    current_copy_resource, kShaderReadState, D3D12_RESOURCE_STATE_COMMON);
                slot.current_copy_command_list->ResourceBarrier(1, &done);
            }
        } else {
            // The copy's own transitions travel with the copy, so the resources
            // are left in their normal states while it waits to be submitted.
            const std::array<D3D12_RESOURCE_BARRIER, 2> before_copy_states{
                transition_barrier(
                    current_copy_resource, // DCS Control (0049): the real frame
                    current_cleaned ? D3D12_RESOURCE_STATE_COMMON : kShaderReadState,
                    D3D12_RESOURCE_STATE_COPY_SOURCE),
                transition_barrier(
                    current_destination,
                    release_state,
                    D3D12_RESOURCE_STATE_COPY_DEST),
            };
            const std::uint32_t current_copy_token =
                copy_time_begin(slot, slot.current_copy_command_list.Get(), CopyGpuKind::current); // 0156
            slot.current_copy_command_list->ResourceBarrier(
                static_cast<UINT>(before_copy_states.size()),
                before_copy_states.data());
            // Recorded here but submitted only after the synthetic frame has gone
            // to the runtime; see flush_current_copy.
            dred_marker(slot.current_copy_command_list.Get(), "OFXR FidelityFX current copy");
            slot.current_copy_command_list->CopyResource(
                current_destination,
                current_copy_resource);
            // DIAGNOSTIC. The real frame is otherwise indistinguishable from one
            // that never arrived: the purple marker rides only on the synthetic,
            // so a steady purple square means either "only synthetics are shown"
            // or "both are shown and 45 Hz reads as steady". Green, offset to the
            // right of the purple one, separates those two readings in one look.
            if (debug_marker) {
                constexpr float green[4]{0.0F, 0.9F, 0.2F, 1.0F};
                const auto marker_to_rt = transition_barrier(
                    current_destination,
                    D3D12_RESOURCE_STATE_COPY_DEST,
                    D3D12_RESOURCE_STATE_RENDER_TARGET);
                slot.current_copy_command_list->ResourceBarrier(1, &marker_to_rt);
                const D3D12_CPU_DESCRIPTOR_HANDLE marker_rtv_start =
                    rtv_heap->GetCPUDescriptorHandleForHeapStart();
                const UINT marker_first_rtv = current_rtv_base +
                    current_destination_index * image_description.DepthOrArraySize;
                for (UINT marker_view = 0;
                     marker_view < static_cast<UINT>(target_views.size());
                     ++marker_view) {
                    const UINT marker_slice = resolved_array_slice(
                        target_views[marker_view],
                        marker_view,
                        target_views.size(),
                        image_description.DepthOrArraySize);
                    clear_synthetic_marker(
                        slot.current_copy_command_list.Get(),
                        offset_cpu_handle(
                            marker_rtv_start,
                            marker_first_rtv + marker_slice,
                            rtv_increment),
                        target_views[marker_view],
                        static_cast<UINT>(image_description.Width),
                        image_description.Height,
                        debug_marker,
                        green,
                        1.6F);
                }
                const auto marker_from_rt = transition_barrier(
                    current_destination,
                    D3D12_RESOURCE_STATE_RENDER_TARGET,
                    D3D12_RESOURCE_STATE_COPY_DEST);
                slot.current_copy_command_list->ResourceBarrier(1, &marker_from_rt);
            }
            const std::array<D3D12_RESOURCE_BARRIER, 2> after_current_copy{
                transition_barrier(
                    current_copy_resource, // DCS Control (0049)
                    D3D12_RESOURCE_STATE_COPY_SOURCE,
                    D3D12_RESOURCE_STATE_COMMON),
                transition_barrier(
                    current_destination,
                    D3D12_RESOURCE_STATE_COPY_DEST,
                    release_state),
            };
            slot.current_copy_command_list->ResourceBarrier(
                static_cast<UINT>(after_current_copy.size()),
                after_current_copy.data());
            copy_time_end(slot, slot.current_copy_command_list.Get(), current_copy_token,
                copy_time_bytes(current_destination)); // 0156
        }
        dred_marker(slot.command_list.Get(), "OFXR FidelityFX pair complete");
        return S_OK;
    }

    [[nodiscard]] HRESULT record_repeated_pair(
        WorkSlot& slot,
        const RollingSource& retained_source,
        std::span<const D3D12ReprojectionView> target_views,
        std::uint32_t synthetic_destination_index,
        std::uint32_t current_destination_index,
        const std::optional<OverlayPlacement>& debug_marker) noexcept {
        ID3D12Resource* const source = retained_source.resource.Get();
        ID3D12Resource* const current_destination =
            current_destinations[current_destination_index].resource.Get();
        create_source_views(slot, source, source);
        dred_marker(slot.command_list.Get(), "OFXR repeated pair begin");

        if (current_in_place) { // DCS Control (0278): shown from where it is
            const D3D12_RESOURCE_BARRIER readable = transition_barrier(
                source, D3D12_RESOURCE_STATE_COMMON, kShaderReadState);
            slot.command_list->ResourceBarrier(1, &readable);
        } else {
            const std::array<D3D12_RESOURCE_BARRIER, 2> before_current_copy{
                transition_barrier(
                    source,
                    D3D12_RESOURCE_STATE_COMMON,
                    D3D12_RESOURCE_STATE_COPY_SOURCE),
                transition_barrier(
                    current_destination,
                    release_state,
                    D3D12_RESOURCE_STATE_COPY_DEST),
            };
            const std::uint32_t copy_token = copy_time_begin(slot, slot.command_list.Get(), CopyGpuKind::repeat); // 0156
            slot.command_list->ResourceBarrier(
                static_cast<UINT>(before_current_copy.size()),
                before_current_copy.data());
            slot.command_list->CopyResource(current_destination, source);
            const std::array<D3D12_RESOURCE_BARRIER, 2> before_synthesis{
                transition_barrier(
                    source,
                    D3D12_RESOURCE_STATE_COPY_SOURCE,
                    kShaderReadState),
                transition_barrier(
                    current_destination,
                    D3D12_RESOURCE_STATE_COPY_DEST,
                    release_state),
            };
            slot.command_list->ResourceBarrier(
                static_cast<UINT>(before_synthesis.size()),
                before_synthesis.data());
            copy_time_end(slot, slot.command_list.Get(), copy_token, copy_time_bytes(current_destination)); // 0156
        }

        ID3D12DescriptorHeap* heaps[] = {slot.descriptor_heap.Get()};
        slot.command_list->SetDescriptorHeaps(1, heaps);
        slot.command_list->SetGraphicsRootSignature(root_signature.Get());
        slot.command_list->SetPipelineState(with_extras( // DCS Control (0123)
            backend == D3D12OpticalFlowBackend::nvidia
                ? (nvidia_options.bidirectional
                       ? nvidia_bidirectional_graphics_pipeline.Get()
                       : nvidia_graphics_pipeline.Get())
                : graphics_pipeline.Get()));
        slot.command_list->IASetPrimitiveTopology(
            D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        SynthesisParameters parameters{};
        parameters.synthesis_flags = packed_synthesis_fraction(synthetic_fraction) |
            occlusion_aware_flag() | foveated_alpha_flag(); // DCS Control (0030); foveated layers
        // DCS Control (0104): as every NVIDIA composition (each option is off on a
        // repeated capture; record_prime's pack is PackFlowInput, which reads none).
        apply_quality(parameters);
        parameters.width = static_cast<UINT>(image_description.Width);
        parameters.height = image_description.Height;
        parameters.array_size = image_description.DepthOrArraySize;
        parameters.packed_width = packed_width;
        parameters.packed_height = packed_height;
        parameters.packed_eye_stride = packed_eye_stride;
        parameters.flow_width = flow_width;
        parameters.flow_height = flow_height;
        parameters.flow_block_size = flow_block_size;
        parameters.synthesis_flags |= 1U;
        for (UINT view_index = 0;
             view_index < static_cast<UINT>(target_views.size());
             ++view_index) {
            parameters.previous_mappings[view_index] = make_camera_mapping(
                retained_source.views[view_index],
                target_views[view_index],
                static_cast<UINT>(image_description.Width),
                image_description.Height);
        }

        const D3D12_GPU_DESCRIPTOR_HANDLE gpu_start =
            slot.descriptor_heap->GetGPUDescriptorHandleForHeapStart();
        const D3D12_CPU_DESCRIPTOR_HANDLE rtv_start =
            rtv_heap->GetCPUDescriptorHandleForHeapStart();
        // DCS VR Control (0008): each target view's visibility mask.
        const auto view_masks = write_view_masks(slot, target_views);
        synthetic_draw_barriers(slot.command_list.Get(), synthetic_destination_index, true, false); // 0266
        for (UINT output = 0; output < synthetic_output_count(); ++output) {
            parameters.synthesis_flags = (parameters.synthesis_flags & kSynthesisKeptBits) |
                packed_synthesis_fraction(synthetic_output_fraction(output));
            const UINT first_rtv =
                synthetic_output_destination(output, synthetic_destination_index) *
                image_description.DepthOrArraySize;
            for (UINT view_index = 0;
                 view_index < static_cast<UINT>(target_views.size());
                 ++view_index) {
                const UINT slice = resolved_array_slice(
                    target_views[view_index],
                    view_index,
                    target_views.size(),
                    image_description.DepthOrArraySize);
                parameters.slice = slice;
                parameters.view_index = view_index;
                parameters.synthesis_flags = view_masks[view_index].second != 0
                    ? (parameters.synthesis_flags | 2U)
                    : (parameters.synthesis_flags & ~2U);
                const UINT descriptor_base =
                    backend == D3D12OpticalFlowBackend::nvidia
                        ? slice * kDescriptorBlockSize
                        : 0;
                const D3D12_GPU_DESCRIPTOR_HANDLE block = offset_gpu_handle(
                    gpu_start,
                    descriptor_base,
                    descriptor_increment);
                slot.command_list->SetGraphicsRootDescriptorTable(0, block);
                slot.command_list->SetGraphicsRootDescriptorTable(
                    1,
                    offset_gpu_handle(
                        block,
                        kSrvDescriptorCount,
                        descriptor_increment));
                slot.command_list->SetGraphicsRoot32BitConstants(
                    2,
                    kSynthesisConstantCount,
                    &parameters,
                    0);
                const D3D12_CPU_DESCRIPTOR_HANDLE rtv = offset_cpu_handle(
                    rtv_start,
                    first_rtv + slice,
                    rtv_increment);
                slot.command_list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
                set_viewport_and_scissor(
                    slot.command_list.Get(),
                    target_views[view_index].image_rect,
                    static_cast<UINT>(image_description.Width),
                    image_description.Height);
                draw_view(slot.command_list.Get(), view_masks[view_index]);
                clear_synthetic_marker(slot.command_list.Get(), rtv, target_views[view_index],
                    static_cast<UINT>(image_description.Width), image_description.Height, debug_marker);
            }
        }

        synthetic_draw_barriers(slot.command_list.Get(), synthetic_destination_index, false, false); // 0266
        const D3D12_RESOURCE_BARRIER after_synthesis = transition_barrier(
            source,
            kShaderReadState,
            D3D12_RESOURCE_STATE_COMMON);
        slot.command_list->ResourceBarrier(1, &after_synthesis);
        dred_marker(slot.command_list.Get(), "OFXR repeated pair complete");
        return S_OK;
    }

    // Submits the recorded work. The current output's copy is closed either
    // way, but with defer_current_copy it is held back for flush_current_copy
    // to submit once the synthetic frame has reached the runtime. Two fence
    // values are reserved in that case: the first is signalled here and marks
    // the synthetic's pixels done, the second is what the copy will signal and
    // is what the slot, the destination and the history lease are tracked
    // against, so none of them come free until the copy has actually run.
    [[nodiscard]] HRESULT execute_and_signal(
        WorkSlot& slot,
        std::uint32_t slot_index,
        RollingSource* newly_acquired,
        std::uint64_t* output_fence_value,
        bool defer_current_copy) noexcept {
        if (newly_acquired == nullptr || output_fence_value == nullptr ||
            slot.current_copy_command_list == nullptr ||
            next_fence_value == 0 ||
            next_fence_value >=
                std::numeric_limits<std::uint64_t>::max() - 1U) {
            synthesis_enabled = false;
            return E_FAIL;
        }

        HRESULT result = slot.command_list->Close();
        if (FAILED(result)) {
            synthesis_enabled = false;
            return result;
        }
        result = slot.current_copy_command_list->Close();
        if (FAILED(result)) {
            synthesis_enabled = false;
            return result;
        }
        ID3D12CommandList* lists[] = {slot.command_list.Get()};
        queue->ExecuteCommandLists(1, lists);
        completion_unknown = true;
        // DCS Control (0056): the removal and its copy-back are one list here.
        hud_track.removal_submitted = true;
        hud_track.restore_submitted = true;

        std::uint64_t value = 0;
        if (defer_current_copy) {
            // Signal the synthetic first: its pixels exist now, and it goes
            // to the runtime a display period before the current frame.
            const std::uint64_t synthetic_value = next_fence_value;
            HRESULT signal_result =
                queue->Signal(fence.Get(), synthetic_value);
            if (FAILED(signal_result)) {
                synthesis_enabled = false;
                untracked_source = std::move(*newly_acquired);
                return signal_result;
            }
            ++next_fence_value;
            last_synthetic_fence_value = synthetic_value;
            value = next_fence_value;
            ++next_fence_value;
            pending_copy_slot = slot_index;
            pending_copy_fence_value = value;
        } else {
            ID3D12CommandList* copy_lists[] = {
                slot.current_copy_command_list.Get()};
            queue->ExecuteCommandLists(1, copy_lists);
            value = next_fence_value;
            ++next_fence_value;
            last_synthetic_fence_value = value;
            HRESULT signal_result = queue->Signal(fence.Get(), value);
            if (FAILED(signal_result)) {
                synthesis_enabled = false;
                untracked_source = std::move(*newly_acquired);
                return signal_result;
            }
        }

        completion_unknown = false;
        slot.fence_value = value;
        copy_times_arm(slot, value); // DCS Control (0156)
        // Both backends now write timestamps, so both must mark the slot as
        // having a resolve waiting to be read back.
        // DCS Control (0275): only what this submission resolved. A prime (every
        // frame at 1X), a repeated capture and a DLSS-vector pair resolve
        // nothing: their slot still held an older pair's marks, which were read
        // and charged again, every frame.
        slot.timing_pending = nvidia_gpu_timing_enabled && slot.timing_resolved;
        last_submitted_fence_value = value;
        *output_fence_value = value;
        return S_OK;
    }

    // Submits a copy left pending by execute_and_signal and signals the value
    // the rest of the pipeline is already tracking against it.
    [[nodiscard]] HRESULT flush_pending_copy() noexcept {
        if (pending_copy_slot == kNoPendingCopy) {
            return S_OK;
        }
        if (pending_copy_slot >= work_slots.size() || !synthesis_enabled) {
            pending_copy_slot = kNoPendingCopy;
            // DCS Control (0156): the deferred list never runs: the pairs
            // armed on its value are freed unread (with the slot's other
            // brackets of that value: their timing is lost, not wrong).
            if (copy_timer) {
                (void)copy_timer->drop_armed(fence.Get(), pending_copy_fence_value);
            }
            // DCS Control (0225): its value is signalled all the same. The
            // value was handed out when the pair was submitted: the history
            // has it as the retired source's last read (on the D3D11 bridge
            // the application's next write of that image queues a Wait for
            // it on the session's queue), the slot and the destination are
            // tracked against it and wait_for_idle waits for it. Synthesis
            // switched off between the pair and its flush (a failed retire,
            // a failed wait) left it never signalled: every later copy of
            // the bridge, the real frames in pass-through too, queued behind
            // a Wait nothing ends. Nothing reads behind the value now (the
            // copy is not run), and it is still the newest one: every later
            // signal comes after a flush. A failed signal (device removed)
            // changes nothing.
            if (queue != nullptr && fence != nullptr && pending_copy_fence_value != 0) {
                static_cast<void>(queue->Signal(fence.Get(), pending_copy_fence_value));
            }
            return E_FAIL;
        }
        WorkSlot& slot = work_slots[pending_copy_slot];
        const std::uint64_t value = pending_copy_fence_value;
        pending_copy_slot = kNoPendingCopy;
        ID3D12CommandList* copy_lists[] = {
            slot.current_copy_command_list.Get()};
        queue->ExecuteCommandLists(1, copy_lists);
        const HRESULT result = queue->Signal(fence.Get(), value);
        if (FAILED(result)) {
            synthesis_enabled = false;
            // DCS Control (0156): `value` is never signalled.
            if (copy_timer) {
                (void)copy_timer->drop_armed(fence.Get(), value);
            }
        }
        return result;
    }

    [[nodiscard]] HRESULT execute_nvidia_and_signal(
        WorkSlot& slot,
        std::uint32_t slot_index,
        RollingSource* newly_acquired,
        std::uint64_t* output_fence_value,
        bool defer_current_copy) noexcept {
        if (newly_acquired == nullptr || output_fence_value == nullptr ||
            slot.synthesis_command_list == nullptr ||
            slot.current_copy_command_list == nullptr ||
            next_fence_value == 0 ||
            next_fence_value >=
                std::numeric_limits<std::uint64_t>::max() - 1U ||
            next_nvidia_fence_value == 0 ||
            next_nvidia_fence_value >
                std::numeric_limits<std::uint64_t>::max() -
                    image_description.DepthOrArraySize) {
            synthesis_enabled = false;
            return E_FAIL;
        }

        HRESULT result = slot.command_list->Close();
        if (FAILED(result)) {
            synthesis_enabled = false;
            return result;
        }
        result = slot.synthesis_command_list->Close();
        if (FAILED(result)) {
            synthesis_enabled = false;
            return result;
        }
        result = slot.current_copy_command_list->Close();
        if (FAILED(result)) {
            synthesis_enabled = false;
            return result;
        }
        // DCS Control (0155): the gate before the pack (the previous pair's
        // optical flow done: its inputs free to overwrite, and no optical flow
        // of this pair can signal the shared fence before it) is left out when
        // the fence has already completed that value, which a pair later it
        // nearly always has. Exact: the fence only reaches the value when the
        // previous pair's last optical flow has signalled it (no later one can
        // exist yet: this gate is what orders them), so the queue would pass
        // the Wait at once; see d3d12_queue_wait_once (0151). No ledger here.
        result = d3d12_queue_wait_once(
            queue.Get(), nvidia_fence.Get(), last_nvidia_fence_value, nullptr);
        if (SUCCEEDED(result) && nvidia_first_eye_fence != nullptr) { // 0276
            result = d3d12_queue_wait_once(queue.Get(), nvidia_first_eye_fence.Get(),
                last_nvidia_first_eye_value, nullptr);
        }
        if (FAILED(result)) {
            synthesis_enabled = false;
            return result;
        }

        ID3D12CommandList* pack_lists[] = {slot.command_list.Get()};
        queue->ExecuteCommandLists(1, pack_lists);
        completion_unknown = true;
        // DCS Control (0055): the history now holds the frames with their
        // symbology taken out until the synthesis list below runs.
        hud_restore_armed = slot.hud_restore_recorded;
        hud_track.removal_submitted = true; // DCS Control (0056)

        const std::uint64_t pack_ready_value = next_fence_value;
        result = queue->Signal(fence.Get(), pack_ready_value);
        if (FAILED(result)) {
            synthesis_enabled = false;
            untracked_source = std::move(*newly_acquired);
            return result;
        }
        ++next_fence_value;
        // DCS VR Control (0010): after the pack's signal, so the optical-flow
        // engine starts without it, and before the wait for that engine, so
        // this queue runs it meanwhile.
        if (slot.cursor_recorded && slot.cursor_command_list != nullptr) {
            ID3D12CommandList* cursor_lists[] = {slot.cursor_command_list.Get()};
            queue->ExecuteCommandLists(1, cursor_lists);
        }

        // DCS Control (0235): nothing runs on this queue between the eyes'
        // optical flows. With two eyes to an image there was a list here that
        // held one timestamp, behind a wait for the first eye's flow: a switch
        // of the 3D engine per pair, in front of the second flow's own
        // preparation. Only the split of the flow wait between the eyes came
        // from it. No order came from it either: each flow names what it waits
        // for (the pack, the eye before it), the wait below is for the last
        // flow, which starts after the others have signalled, and the slot's
        // fence, the next pair's gate and the teardown stand behind that one.
        std::uint64_t preceding_eye_value = 0;
        // DCS Control (0057): 0038's optical-flow chain (parallel_eye_synthesis=2)
        // is gone: each job waits for its pack and this synthesizer's last.
        for (UINT eye_index = 0;
             eye_index < image_description.DepthOrArraySize;
             ++eye_index) {
            NvidiaEyeResources& eye = slot.nvidia_eyes[eye_index];
            std::array<NV_OF_FENCE_POINT, 2> input_fence_points{};
            input_fence_points[0].fence = fence.Get();
            input_fence_points[0].value = pack_ready_value;
            UINT input_fence_count = 1;
            if (preceding_eye_value != 0) {
                input_fence_points[input_fence_count].fence =
                    nvidia_fence.Get();
                input_fence_points[input_fence_count].value =
                    preceding_eye_value;
                ++input_fence_count;
            }

            NV_OF_EXECUTE_INPUT_PARAMS_D3D12 input{};
            input.inputFrame = eye.current_input_handle;
            input.referenceFrame = eye.previous_input_handle;
            input.disableTemporalHints = NV_OF_TRUE;
            input.numFencePoints = input_fence_count;
            input.fencePoint = input_fence_points.data();

            // DCS Control (0276): the eyes' flows share nothing (a context, the
            // inputs and the outputs of its own each); the second waited for the
            // first only so that one fence is signalled in order. Its packets on
            // the 3D engine then stood behind the first flow, and with DCS's next
            // frame running, behind DCS's packets too.
            const bool first_eye_alone = nvidia_first_eye_fence != nullptr && eye_index == 0;
            NV_OF_FENCE_POINT output_fence_point{};
            output_fence_point.fence = first_eye_alone ? nvidia_first_eye_fence.Get() : nvidia_fence.Get();
            output_fence_point.value = first_eye_alone ? last_nvidia_first_eye_value + 1U : next_nvidia_fence_value;
            NV_OF_EXECUTE_OUTPUT_PARAMS_D3D12 output{};
            output.outputBuffer = eye.flow_handle;
            output.outputCostBuffer = eye.cost_handle;
            if (nvidia_options.bidirectional) {
                output.bwdOutputBuffer = eye.backward_flow_handle;
                output.bwdOutputCostBuffer = eye.backward_cost_handle;
            }
            output.fencePoint = &output_fence_point;
            result = nvidia_result(nvidia_api.nvOFExecuteD3D12(
                nvidia_contexts[eye_index],
                &input,
                &output));
            if (FAILED(result)) {
                synthesis_enabled = false;
                untracked_source = std::move(*newly_acquired);
                return result;
            }
            if (first_eye_alone) {
                ++last_nvidia_first_eye_value;
                continue;
            }
            preceding_eye_value = next_nvidia_fence_value;
            last_nvidia_fence_value = next_nvidia_fence_value;
            ++next_nvidia_fence_value;
        }
        result = queue->Wait(nvidia_fence.Get(), last_nvidia_fence_value);
        if (SUCCEEDED(result) && nvidia_first_eye_fence != nullptr) { // 0276
            result = queue->Wait(nvidia_first_eye_fence.Get(), last_nvidia_first_eye_value);
        }
        if (FAILED(result)) {
            synthesis_enabled = false;
            untracked_source = std::move(*newly_acquired);
            return result;
        }
        // DCS VR Control (0011): without a deferred copy the composition and
        // the current copy go in one submission (the same order, the same
        // signal after both).
        ID3D12CommandList* synthesis_lists[] = {
            slot.synthesis_command_list.Get(),
            slot.current_copy_command_list.Get()};
        queue->ExecuteCommandLists(defer_current_copy ? 1U : 2U, synthesis_lists);
        hud_restore_armed = false; // DCS Control (0055): it puts the pixels back
        hud_track.restore_submitted = true; // DCS Control (0056)

        // The synthetic's pixels exist once this signals. The current copy
        // is held back so it is not queued ahead of the synthetic frame.
        std::uint64_t completion_value = 0;
        if (defer_current_copy) {
            // Signal the synthetic first: its pixels exist now, and it goes
            // to the runtime a display period before the current frame.
            const std::uint64_t synthetic_value = next_fence_value;
            HRESULT signal_result =
                queue->Signal(fence.Get(), synthetic_value);
            if (FAILED(signal_result)) {
                synthesis_enabled = false;
                untracked_source = std::move(*newly_acquired);
                return signal_result;
            }
            ++next_fence_value;
            last_synthetic_fence_value = synthetic_value;
            completion_value = next_fence_value;
            ++next_fence_value;
            pending_copy_slot = slot_index;
            pending_copy_fence_value = completion_value;
        } else {
            completion_value = next_fence_value;
            ++next_fence_value;
            last_synthetic_fence_value = completion_value;
            HRESULT signal_result = queue->Signal(fence.Get(), completion_value);
            if (FAILED(signal_result)) {
                synthesis_enabled = false;
                untracked_source = std::move(*newly_acquired);
                return signal_result;
            }
        }

        completion_unknown = false;
        slot.fence_value = completion_value;
        copy_times_arm(slot, completion_value); // DCS Control (0156)
        // DCS Control (0275): only what this submission resolved. A prime (every
        // frame at 1X), a repeated capture and a DLSS-vector pair resolve
        // nothing: their slot still held an older pair's marks, which were read
        // and charged again, every frame.
        slot.timing_pending = nvidia_gpu_timing_enabled && slot.timing_resolved;
        last_submitted_fence_value = completion_value;
        *output_fence_value = completion_value;
        return S_OK;
    }

    [[nodiscard]] HRESULT submit_prime(
        const D3D12HistoryCaptureTicket& current,
        std::span<const D3D12ReprojectionView> current_source_views,
        std::uint32_t current_destination_index,
        D3D12FrameSynthesisTicket* output_ticket,
        std::shared_ptr<const DlssMotionVectorSet> motion_vectors) noexcept {
        // DCS Control (0031): consumed by this submission whatever happens.
        std::shared_ptr<D3D12CockpitMaskFrame> prime_mask = std::move(pending_cockpit_mask);
        pending_cockpit_mask.reset();
        pending_hud_display = {}; // DCS Control (0230)
        // Foveated layers, round 8: the focus layer's scale, for the
        // periphery layer's detection (also said by every pair's plan; here
        // so that the first pair has it). Nothing without a link.
        if (foveated_focus_layer()) {
            for (std::size_t view = 0;
                 view < std::min<std::size_t>(current_source_views.size(), kMaxReprojectionViews); ++view) {
                foveated_link->note_focus_density(
                    cockpit_mask_eye(current_source_views[view], static_cast<UINT>(view)),
                    view_density(current_source_views[view]));
            }
        }
        if (output_ticket == nullptr) {
            return E_POINTER;
        }
        *output_ticket = {};
        if (!synthesis_enabled || previous.active() || untracked_source.active() ||
            current.serial == 0 || current.fence_value == 0 ||
            !valid_view_layout(
                current_source_views,
                static_cast<UINT>(image_description.Width),
                image_description.Height,
                image_description.DepthOrArraySize) ||
            current_destination_index >= current_destinations.size()) {
            return E_INVALIDARG;
        }
        // Before anything is asked about outstanding work. A copy still
        // pending holds its work slot and history lease, and the value it
        // will signal is what wait_for_previous_submission tests, so a caller
        // that never flushed would otherwise read as permanently busy rather
        // than costing a frame of latency.
        static_cast<void>(flush_pending_copy());
        HRESULT result =
            destination_available(current_destinations[current_destination_index]);
        if (FAILED(result)) {
            return result;
        }
        std::uint32_t work_slot_index = 0;
        result = acquire_work_slot(&work_slot_index);
        if (FAILED(result)) {
            return result;
        }

        RollingSource next{};
        result = acquire_source(current, current_source_views, &next);
        if (FAILED(result)) {
            return result;
        }
        next.motion_vectors = std::move(motion_vectors);
        const auto cancel_next = [this, &next]() noexcept {
            history->cancel_consumer(next.lease);
            next.clear();
        };
        if ((next.resource.Get() ==
             current_destinations[current_destination_index].resource.Get()) != current_in_place) { // 0278
            cancel_next();
            return E_INVALIDARG;
        }

        WorkSlot& slot = work_slots[work_slot_index];
        result = reset_work_slot(slot);
        if (FAILED(result)) {
            cancel_next();
            return result;
        }
        result = record_prime(
            slot,
            next,
            current_destinations[current_destination_index].resource.Get());
        if (FAILED(result)) {
            synthesis_enabled = false;
            cancel_next();
            return result;
        }
        result = wait_once(next.producer_fence.Get(), current.fence_value); // foveated layers
        if (FAILED(result)) {
            cancel_next();
            return result;
        }

        std::uint64_t fence_value = 0;
        result = execute_and_signal(
            slot, work_slot_index, &next, &fence_value, false);
        if (FAILED(result)) {
            if (next.active()) {
                cancel_next();
            }
            return result;
        }
        if (backend == D3D12OpticalFlowBackend::fidelity_fx) {
            fidelityfx_seed.ran(current.serial, steady_now_ns()); // DCS Control (0267)
            packed_color_read = true; // DCS Control (0268)
        }
        next.last_use_fence_value = fence_value;
        previous = std::move(next);
        // DCS Control (0031): this capture's mask, for the pair that follows.
        previous_cockpit_mask = std::move(prime_mask);
        current_destinations[current_destination_index].fence_value = fence_value;
        next_work_slot = (work_slot_index + 1U) %
            static_cast<std::uint32_t>(work_slots.size());
        cursor_plan = {}; // DCS VR Control (0010)
        note_foveated_token(current.serial); // foveated layers, round 4 (nothing without the key)
        finish_cursor_pair(slot, 0, current.serial, true);

        output_ticket->previous_serial = 0;
        output_ticket->current_serial = current.serial;
        output_ticket->fence_value = fence_value;
        output_ticket->synthetic_fence_value = last_synthetic_fence_value;
        output_ticket->work_slot = work_slot_index;
        output_ticket->synthetic_destination_index =
            std::numeric_limits<std::uint32_t>::max();
        output_ticket->current_destination_index = current_destination_index;
        return S_OK;
    }

    [[nodiscard]] HRESULT submit_pair(
        const D3D12HistoryCaptureTicket& current,
        std::span<const D3D12ReprojectionView> current_source_views,
        std::span<const D3D12ReprojectionView> synthetic_target_views,
        std::uint32_t synthetic_destination_index,
        std::uint32_t current_destination_index,
        D3D12FrameSynthesisTicket* output_ticket,
        const std::optional<OverlayPlacement>& debug_marker,
        std::shared_ptr<const DlssMotionVectorSet> motion_vectors,
        bool defer_current_copy,
        float interpolation_fraction,
        const std::optional<D3D12ExtraSynthetic>& extra_synthetic,
        const std::optional<D3D12PairSlots>& slots) noexcept {
        // A degenerate interval says the pairing is not in a steady cadence;
        // half is the safe answer there, not an extrapolation.
        // DCS Control (0210): free cadence's slots place every output where
        // its slot's content is, 0 and 1 included: clamped, as given.
        const bool exact_fractions = slots.has_value();
        const auto usable_fraction = [exact_fractions](float fraction) noexcept {
            if (exact_fractions) {
                return fraction >= 0.0F ? (fraction <= 1.0F ? fraction : 1.0F) : 0.0F;
            }
            return fraction > 0.05F && fraction < 0.95F ? fraction : 0.5F;
        };
        // DCS Control (0053): a HUD capture whose pair has completed goes to
        // its writer (nothing pending: one comparison).
        write_hud_captures(false);
        synthetic_fraction = usable_fraction(interpolation_fraction);
        extra_synthetic_destination.reset();
        current_output_fraction.reset(); // DCS Control (0210)
        if (slots && slots->current_fraction) {
            if (!current_in_place) { // DCS Control (0278)
                current_output_fraction = usable_fraction(*slots->current_fraction);
            }
            current_output_destination = current_destination_index;
        }
        // DCS Control (0031): consumed by this submission whatever happens.
        std::shared_ptr<D3D12CockpitMaskFrame> current_mask = std::move(pending_cockpit_mask);
        pending_cockpit_mask.reset();
        // DCS Control (0230): likewise the display poses.
        pair_hud_display = pending_hud_display;
        pending_hud_display = {};
        if (output_ticket == nullptr) {
            return E_POINTER;
        }
        *output_ticket = {};
        if (extra_synthetic) {
            if (extra_synthetic->destination_index >= synthetic_destinations.size() ||
                extra_synthetic->destination_index == synthetic_destination_index) {
                return E_INVALIDARG;
            }
            extra_synthetic_destination = extra_synthetic->destination_index;
            extra_synthetic_fraction =
                usable_fraction(extra_synthetic->interpolation_fraction);
        }
        const bool repeated_capture =
            previous.active() && current.serial == previous.ticket.serial &&
            current.fence_value == previous.ticket.fence_value &&
            current.slot == previous.ticket.slot &&
            current.source_index == previous.ticket.source_index;
        const bool advanced_capture =
            previous.active() &&
            previous.ticket.serial != std::numeric_limits<std::uint64_t>::max() &&
            current.serial == previous.ticket.serial + 1U &&
            current.slot != previous.ticket.slot;
        if (!synthesis_enabled || !previous.active() || untracked_source.active() ||
            current.serial == 0 || current.fence_value == 0 ||
            previous.ticket.serial == std::numeric_limits<std::uint64_t>::max() ||
            (!repeated_capture && !advanced_capture) ||
            previous.view_count !=
                static_cast<UINT>(current_source_views.size()) ||
            synthetic_target_views.size() != current_source_views.size() ||
            !valid_view_layout(
                current_source_views,
                static_cast<UINT>(image_description.Width),
                image_description.Height,
                image_description.DepthOrArraySize) ||
            !valid_view_layout(
                synthetic_target_views,
                static_cast<UINT>(image_description.Width),
                image_description.Height,
                image_description.DepthOrArraySize) ||
            synthetic_destination_index >= synthetic_destinations.size() ||
            current_destination_index >= current_destinations.size()) {
            return E_INVALIDARG;
        }
        const std::span<const D3D12ReprojectionView> previous_views(
            previous.views.data(),
            previous.view_count);
        if (!same_view_layout(
                previous_views,
                current_source_views,
                image_description.DepthOrArraySize) ||
            !same_view_layout(
                current_source_views,
                synthetic_target_views,
                image_description.DepthOrArraySize)) {
            return E_INVALIDARG;
        }
        for (std::size_t view_index = 0;
             view_index < current_source_views.size();
             ++view_index) {
            const D3D12ReprojectionView& current_view =
                current_source_views[view_index];
            const D3D12ReprojectionView& target_view =
                synthetic_target_views[view_index];
            if (!valid_view(current_view) || !valid_view(target_view) ||
                !rect_within_resource(
                    current_view.image_rect,
                    static_cast<UINT>(image_description.Width),
                    image_description.Height) ||
                !rect_within_resource(
                    target_view.image_rect,
                    static_cast<UINT>(image_description.Width),
                    image_description.Height) ||
                !same_camera(current_view, target_view)) {
                return E_INVALIDARG;
            }
        }
        // Before anything is asked about outstanding work. A copy still
        // pending holds its work slot and history lease, and the value it
        // will signal is what wait_for_previous_submission tests, so a caller
        // that never flushed would otherwise read as permanently busy rather
        // than costing a frame of latency.
        static_cast<void>(flush_pending_copy());
        HRESULT result =
            destination_available(current_destinations[current_destination_index]);
        if (FAILED(result)) {
            return result;
        }
        result = destination_available(
            synthetic_destinations[synthetic_destination_index]);
        if (FAILED(result)) {
            return result;
        }
        if (extra_synthetic_destination) {
            result = destination_available(
                synthetic_destinations[*extra_synthetic_destination]);
            if (FAILED(result)) {
                return result;
            }
        }
        ID3D12Resource* const extra_destination = extra_synthetic_destination
            ? synthetic_destinations[*extra_synthetic_destination].resource.Get()
            : nullptr;
        std::uint32_t work_slot_index = 0;
        result = acquire_work_slot(&work_slot_index);
        if (FAILED(result)) {
            return result;
        }

        if (repeated_capture) {
            ID3D12Resource* const repeated_resource = previous.resource.Get();
            ID3D12Resource* const synthetic_destination =
                synthetic_destinations[synthetic_destination_index].resource.Get();
            ID3D12Resource* const current_destination =
                current_destinations[current_destination_index].resource.Get();
            if (repeated_resource == synthetic_destination ||
                (repeated_resource == current_destination) != current_in_place || // 0278
                repeated_resource == extra_destination) {
                return E_INVALIDARG;
            }

            WorkSlot& slot = work_slots[work_slot_index];
            result = reset_work_slot(slot);
            if (FAILED(result)) {
                return result;
            }
            result = record_repeated_pair(
                slot,
                previous,
                synthetic_target_views,
                synthetic_destination_index,
                current_destination_index,
                debug_marker);
            if (FAILED(result)) {
                synthesis_enabled = false;
                return result;
            }
            if (slot.synthesis_command_list != nullptr) {
                result = slot.synthesis_command_list->Close();
                if (FAILED(result)) {
                    synthesis_enabled = false;
                    return result;
                }
            }

            RollingSource no_new_source{};
            std::uint64_t fence_value = 0;
            result = execute_and_signal(
                slot, work_slot_index, &no_new_source, &fence_value, false);
            if (FAILED(result)) {
                return result;
            }

            previous.ticket = current;
            previous.view_count = static_cast<UINT>(current_source_views.size());
            std::copy(
                current_source_views.begin(),
                current_source_views.end(),
                previous.views.begin());
            previous.last_use_fence_value = fence_value;
            cursor_plan = {}; // DCS VR Control (0010)
            note_foveated_token(current.serial); // foveated layers, round 4 (nothing without the key)
            finish_cursor_pair(slot, 0, current.serial, true);
            current_destinations[current_destination_index].fence_value = fence_value;
            synthetic_destinations[synthetic_destination_index].fence_value = fence_value;
            if (extra_synthetic_destination) {
                synthetic_destinations[*extra_synthetic_destination].fence_value =
                    fence_value;
            }
            next_work_slot = (work_slot_index + 1U) %
                static_cast<std::uint32_t>(work_slots.size());

            output_ticket->previous_serial = current.serial;
            output_ticket->current_serial = current.serial;
            output_ticket->fence_value = fence_value;
            output_ticket->work_slot = work_slot_index;
            output_ticket->synthetic_destination_index =
                synthetic_destination_index;
            output_ticket->current_destination_index = current_destination_index;
            return S_OK;
        }

        RollingSource next{};
        result = acquire_source(current, current_source_views, &next);
        if (FAILED(result)) {
            return result;
        }
        next.motion_vectors = std::move(motion_vectors);
        const auto cancel_next = [this, &next]() noexcept {
            history->cancel_consumer(next.lease);
            next.clear();
        };
        ID3D12Resource* const synthetic_destination =
            synthetic_destinations[synthetic_destination_index].resource.Get();
        ID3D12Resource* const current_destination =
            current_destinations[current_destination_index].resource.Get();
        if (previous.resource.Get() == next.resource.Get() ||
            previous.resource.Get() == synthetic_destination ||
            previous.resource.Get() == current_destination ||
            next.resource.Get() == synthetic_destination ||
            (next.resource.Get() == current_destination) != current_in_place || // 0278
            (extra_destination != nullptr &&
             (previous.resource.Get() == extra_destination ||
              next.resource.Get() == extra_destination))) {
            cancel_next();
            return E_INVALIDARG;
        }

        WorkSlot& slot = work_slots[work_slot_index];
        result = reset_work_slot(slot);
        if (FAILED(result)) {
            cancel_next();
            return result;
        }
        // DCS VR Control (0010).
        plan_cursor(previous.ticket.serial, previous.view_count);
        if (nvidia_options.foveated_layers) { // foveated layers, round 4
            plan_foveated_cursor(previous, current.serial);
            plan_foveated_flow(previous); // round 7
        }
        const std::uint64_t cursor_previous_serial = previous.ticket.serial;
        bool used_game_motion = false;
        // DCS Control (0031): what record_pair's resample binds.
        pair_mask_current = current_mask;
        pair_mask_previous = previous_cockpit_mask;
        pair_mask_bound = false;
        pair_mask_previous_bound = false;
        pair_depth_bound = false; // DCS Control (0035)
        pair_motion_bound = false; // DCS Control (0036)
        pair_still_bound = false; // HUD fix
        pair_still_built = false;
        drop_unsubmitted_hud_capture(); // DCS Control (0053)
        result = record_pair(
            slot,
            previous,
            next,
            synthetic_target_views,
            synthetic_destination_index,
            current_destination_index,
            debug_marker,
            &used_game_motion);
        if (FAILED(result)) {
            synthesis_enabled = false;
            pair_mask_current.reset(); // DCS Control (0031)
            pair_mask_previous.reset();
            hud_pair = {}; // DCS Control (0049)
            finish_cursor_pair(slot, cursor_previous_serial, current.serial, false);
            cancel_next();
            return result;
        }
        // Foveated layers: wait_once (the ledger; queue->Wait without one).
        result = wait_once(
            previous.producer_fence.Get(),
            previous.ticket.fence_value);
        if (FAILED(result)) {
            finish_cursor_pair(slot, cursor_previous_serial, current.serial, false); // 0011
            cancel_next();
            return result;
        }
        result = wait_once(next.producer_fence.Get(), current.fence_value);
        if (FAILED(result)) {
            finish_cursor_pair(slot, cursor_previous_serial, current.serial, false);
            cancel_next();
            return result;
        }
        // DCS Control (0031): the masks' copies, on the GPU (the consumer's
        // copy queue waits for the producer's fence in turn).
        const bool mask_bound = pair_mask_bound;
        const bool previous_mask_bound = pair_mask_previous_bound;
        pair_mask_current.reset();
        pair_mask_previous.reset();
        // DCS Control (0049): the symbology copies came with both frames'
        // masks (the same ready fence): waited for here where the mask itself
        // was not bound, and kept unwritten until the pair completes.
        const bool hud_used = hud_pair.active;
        const bool hud_current_wait = hud_used && !mask_bound;
        const bool hud_previous_wait = hud_used && !previous_mask_bound;
        if (mask_bound) {
            result = wait_once(current_mask->ready_fence.Get(), current_mask->ready_value);
            if (SUCCEEDED(result) && previous_mask_bound) {
                result = wait_once(previous_cockpit_mask->ready_fence.Get(),
                    previous_cockpit_mask->ready_value);
            }
            if (FAILED(result)) {
                hud_pair = {}; // DCS Control (0049)
                finish_cursor_pair(slot, cursor_previous_serial, current.serial, false);
                cancel_next();
                return result;
            }
        }
        if (hud_current_wait || hud_previous_wait) {
            result = S_OK;
            if (hud_current_wait) {
                result = wait_once(current_mask->ready_fence.Get(), current_mask->ready_value);
            }
            if (SUCCEEDED(result) && hud_previous_wait) {
                result = wait_once(previous_cockpit_mask->ready_fence.Get(), previous_cockpit_mask->ready_value);
            }
            if (FAILED(result)) {
                hud_pair = {};
                finish_cursor_pair(slot, cursor_previous_serial, current.serial, false);
                cancel_next();
                return result;
            }
        }

        // Foveated layers, round 4: the linked cursor's waits (none unless
        // the layers are linked and this pair runs the cursor).
        if (nvidia_options.foveated_layers) {
            result = wait_foveated_cursor(previous);
            if (SUCCEEDED(result)) {
                result = wait_foveated_flow(previous); // round 7
            }
            if (FAILED(result)) {
                hud_pair = {};
                finish_cursor_pair(slot, cursor_previous_serial, current.serial, false);
                cancel_next();
                return result;
            }
        }

        std::uint64_t fence_value = 0;
        result = backend == D3D12OpticalFlowBackend::nvidia && !used_game_motion
                     ? execute_nvidia_and_signal(
                           slot, work_slot_index, &next, &fence_value,
                           defer_current_copy)
                     : execute_and_signal(
                           slot, work_slot_index, &next, &fence_value,
                           defer_current_copy);
        // DCS Control (0055): an NVIDIA pair that failed after its pack is
        // put back by the slot's restore list; DCS Control (0056): and every
        // pair's restore accounted for (result=24).
        account_hud_restore(slot, result);
        if (nvidia_options.foveated_layers) { // foveated layers, round 4
            publish_foveated_cursor(slot, previous, current.serial, SUCCEEDED(result));
            publish_foveated_flow(slot, previous, current.serial, SUCCEEDED(result)); // round 7
        }
        finish_cursor_pair(slot, cursor_previous_serial, current.serial, SUCCEEDED(result));
        commit_hud_capture(SUCCEEDED(result), fence_value); // DCS Control (0053)
        log_smooth_cursor();
        if (FAILED(result)) {
            if (next.active()) {
                cancel_next();
            }
            return result;
        }
        if (used_game_motion) report_dlss_motion_vector_use();
        if (backend == D3D12OpticalFlowBackend::fidelity_fx && !used_game_motion) {
            fidelityfx_seed.ran(current.serial, steady_now_ns()); // DCS Control (0267)
        }

        next.last_use_fence_value = fence_value;
        result = history->retire_consumer(
            previous.lease,
            fence.Get(),
            fence_value);
        if (FAILED(result)) {
            synthesis_enabled = false;
            untracked_source = std::move(next);
            return result;
        }

        const std::uint64_t previous_serial = previous.ticket.serial;
        // HUD fix: the edges' ages are this pair's (0: it built none, or not
        // on this path: the next pair's start over).
        still_mask_serial = pair_still_built ? current.serial : 0U;
        previous = std::move(next);
        // DCS Control (0031): the masks this pair read stay unwritten until
        // it completes; the current one is the next pair's previous.
        if (mask_bound) {
            current_mask->note_reader(fence.Get(), fence_value);
            if (previous_mask_bound) {
                previous_cockpit_mask->note_reader(fence.Get(), fence_value);
            }
        }
        if (hud_current_wait) { // DCS Control (0049)
            current_mask->note_reader(fence.Get(), fence_value);
        }
        if (hud_previous_wait) {
            previous_cockpit_mask->note_reader(fence.Get(), fence_value);
        }
        if (hud_used) {
            commit_hud_pair(previous_serial, previous_cockpit_mask ? previous_cockpit_mask->mask_seq : 0U,
                current.serial, current_mask ? current_mask->mask_seq : 0U);
        }
        hud_pair = {};
        previous_cockpit_mask = std::move(current_mask);
        current_destinations[current_destination_index].fence_value = fence_value;
        synthetic_destinations[synthetic_destination_index].fence_value = fence_value;
        if (extra_synthetic_destination) {
            synthetic_destinations[*extra_synthetic_destination].fence_value =
                fence_value;
        }
        next_work_slot = (work_slot_index + 1U) %
            static_cast<std::uint32_t>(work_slots.size());

        output_ticket->previous_serial = previous_serial;
        output_ticket->current_serial = current.serial;
        output_ticket->fence_value = fence_value;
        output_ticket->synthetic_fence_value = last_synthetic_fence_value;
        output_ticket->work_slot = work_slot_index;
        output_ticket->synthetic_destination_index = synthetic_destination_index;
        output_ticket->current_destination_index = current_destination_index;
        return S_OK;
    }

    [[nodiscard]] HRESULT retire_previous(bool continuity_broken = false) noexcept {
        if (continuity_broken) fidelityfx_seed.broken(); // DCS Control (0267)
        if (completion_unknown || untracked_source.active()) {
            synthesis_enabled = false;
            return HRESULT_FROM_WIN32(ERROR_IO_INCOMPLETE);
        }
        previous_cockpit_mask.reset(); // DCS Control (0031)
        if (!previous.active()) return S_OK;
        if (previous.last_use_fence_value == 0 || fence == nullptr) {
            synthesis_enabled = false;
            return E_UNEXPECTED;
        }
        const HRESULT result = history->retire_consumer(
            previous.lease,
            fence.Get(),
            previous.last_use_fence_value);
        if (FAILED(result)) {
            synthesis_enabled = false;
            return result;
        }
        previous.clear();
        return S_OK;
    }

    // DCS Control (0042): see D3D12FrameSynthesizer::submitted_reads_fence.
    [[nodiscard]] HRESULT submitted_reads_fence(
        ID3D12Fence** output_fence, std::uint64_t* output_value) noexcept {
        *output_fence = nullptr;
        *output_value = 0;
        if (last_submitted_fence_value == 0) {
            return S_FALSE;
        }
        if (fence == nullptr || completion_unknown) {
            return E_UNEXPECTED;
        }
        const HRESULT flushed = flush_pending_copy();
        if (FAILED(flushed)) {
            return flushed;
        }
        fence.CopyTo(output_fence);
        *output_value = last_submitted_fence_value;
        return S_OK;
    }

    // DCS Control (0288, upstream V499): a live rebuild signals the old
    // Impl's fences on from where it stopped. A frame handed out before it
    // still carries the old values, and the presenter joins the runtime's
    // queue on them afterwards: on a new fence they lay minutes ahead, with
    // that queue parked until then. `old` is idle; its destructor drains its
    // queue on the next acquire value, so this one starts behind it.
    void continue_fences_of(const Impl& old) noexcept {
        fence = old.fence;
        next_fence_value = old.next_fence_value;
        first_fence_value = old.next_fence_value;
        last_submitted_fence_value = old.last_submitted_fence_value;
        acquire_fence = old.acquire_fence;
        next_acquire_fence_value = old.next_acquire_fence_value + 1;
    }

    // DCS Control (0232): keep_on_timeout (wait_for_idle_for_retry): a plain
    // time-out (ERROR_TIMEOUT, the GPU still busy past kFenceWaitBoundMs)
    // leaves synthesis on; any other failure turns it off, as always.
    [[nodiscard]] HRESULT wait_for_idle(bool keep_on_timeout = false) noexcept {
        const auto disable = [&](HRESULT failure) noexcept {
            if (!keep_on_timeout || failure != HRESULT_FROM_WIN32(ERROR_TIMEOUT)) synthesis_enabled = false;
        };
        // DCS Control (0056): the restores counted since the last summary
        // (result=24) logged now, not lost with the synthesizer.
        log_hud_restore_summary(true);
        // last_submitted_fence_value is the value a deferred copy will signal,
        // so waiting for it without submitting that copy would never return.
        static_cast<void>(flush_pending_copy());
        HRESULT result = retire_previous();
        if (FAILED(result)) {
            return result;
        }
        result = wait_for_fence(fence.Get(), last_submitted_fence_value);
        if (FAILED(result)) {
            disable(result);
            return result;
        }
        if (backend == D3D12OpticalFlowBackend::nvidia) {
            result = wait_for_fence(
                nvidia_fence.Get(),
                last_nvidia_fence_value);
            if (SUCCEEDED(result) && nvidia_first_eye_fence != nullptr) { // 0276
                result = wait_for_fence(nvidia_first_eye_fence.Get(), last_nvidia_first_eye_value);
            }
            if (FAILED(result)) {
                disable(result);
                return result;
            }
        }
        result = keep_on_timeout ? history->wait_for_idle_for_retry() : history->wait_for_idle();
        if (FAILED(result)) {
            disable(result);
        }
        // DCS Control (0035): everything has completed: every slot's depth
        // counters can be read, in the order they were recorded.
        std::array<WorkSlot*, kWorkSlotCount> ordered{};
        for (std::size_t index = 0; index < work_slots.size(); ++index) {
            ordered[index] = &work_slots[index];
        }
        std::sort(ordered.begin(), ordered.end(),
            [](const WorkSlot* a, const WorkSlot* b) { return a->depth_order < b->depth_order; });
        for (WorkSlot* slot : ordered) {
            harvest_cockpit_depth(*slot);
        }
        // DCS Control (0036): and the MVs' counters.
        std::sort(ordered.begin(), ordered.end(),
            [](const WorkSlot* a, const WorkSlot* b) { return a->motion_order < b->motion_order; });
        for (WorkSlot* slot : ordered) {
            harvest_dcs_motion(*slot);
            harvest_still_mask(*slot); // HUD fix
        }
        // DCS Control (0053): and a pending HUD capture is written.
        write_hud_captures(false);
        return result;
    }
};

D3D12FrameSynthesizer::D3D12FrameSynthesizer() noexcept = default;

D3D12FrameSynthesizer::~D3D12FrameSynthesizer() {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ != nullptr && FAILED(impl_->wait_for_idle())) {
            // Keep every resource and active history lease alive when an
            // executed submission cannot be proven complete.
            static_cast<void>(impl_.release());
        }
    } catch (...) {
        // Destruction must not let synchronization failures escape.
    }
}

HRESULT D3D12FrameSynthesizer::initialize(
    ID3D12Device* device,
    ID3D12CommandQueue* queue,
    std::shared_ptr<D3D12SwapchainHistory> history,
    std::span<ID3D12Resource* const> current_destination_images,
    std::span<ID3D12Resource* const> synthetic_destination_images,
    DXGI_FORMAT view_format,
    D3D12_RESOURCE_STATES release_state,
    D3D12OpticalFlowBackend backend,
    D3D12NvidiaOpticalFlowOptions nvidia_options,
    bool enable_nvidia_gpu_timing) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ != nullptr) {
            return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        }
        auto candidate = std::make_unique<Impl>();
        const HRESULT result = candidate->initialize(
            device,
            queue,
            std::move(history),
            current_destination_images,
            synthetic_destination_images,
            view_format,
            release_state,
            backend,
            nvidia_options,
            enable_nvidia_gpu_timing);
        if (FAILED(result)) {
            return result;
        }
        // DCS Control (0059): with what synchronize_consumer_queue uses.
        std::scoped_lock consumer_lock(consumer_mutex_);
        impl_ = std::move(candidate);
        consumer_fence_ = impl_->fence.Get();
        consumer_queue_ = impl_->queue.Get();
        return S_OK;
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    } catch (...) {
        return E_FAIL;
    }
}

void D3D12FrameSynthesizer::set_current_in_place() noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_) {
            impl_->current_in_place = true;
        }
    } catch (...) {
    }
}

void D3D12FrameSynthesizer::set_queue_ordered_destinations() noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_) {
            impl_->queue_ordered_destinations = true;
        }
    } catch (...) {
    }
}

HRESULT D3D12FrameSynthesizer::add_synthetic_destinations(
    std::span<ID3D12Resource* const> synthetic_destination_images) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (!impl_) {
            return E_UNEXPECTED;
        }
        return impl_->add_synthetic_destinations(synthetic_destination_images);
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT D3D12FrameSynthesizer::reconfigure(D3D12OpticalFlowBackend backend,
    D3D12NvidiaOpticalFlowOptions options) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (!impl_) return E_UNEXPECTED;
        const HRESULT idle = impl_->wait_for_idle();
        if (FAILED(idle)) return idle; // never free pending GPU work
        std::vector<ID3D12Resource*> current, synthetic;
        for (const auto& d : impl_->current_destinations) current.push_back(d.resource.Get());
        for (const auto& d : impl_->synthetic_destinations) synthetic.push_back(d.resource.Get());
        auto candidate = std::make_unique<Impl>();
        const HRESULT result = candidate->initialize(impl_->device.Get(), impl_->queue.Get(),
            impl_->history, current, synthetic, impl_->view_format, impl_->release_state,
            backend, options, impl_->nvidia_gpu_timing_enabled);
        if (FAILED(result)) return result;
        candidate->queue_ordered_destinations = impl_->queue_ordered_destinations; // 0258
        candidate->current_in_place = impl_->current_in_place; // 0278
        candidate->continue_fences_of(*impl_); // 0288
        // DCS Control (0059): the old Impl goes with consumer_mutex_ held,
        // so no join is still using its fence or queue.
        std::scoped_lock consumer_lock(consumer_mutex_);
        impl_ = std::move(candidate);
        consumer_fence_ = impl_->fence.Get();
        consumer_queue_ = impl_->queue.Get();
        return S_OK;
    } catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
      catch (...) { return E_FAIL; }
}

HRESULT D3D12FrameSynthesizer::submit_prime(
    const D3D12HistoryCaptureTicket& current,
    std::span<const D3D12ReprojectionView> current_source_views,
    std::uint32_t current_destination_index,
    D3D12FrameSynthesisTicket* ticket,
    std::shared_ptr<const DlssMotionVectorSet> motion_vectors) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        // DCS Control (0059): tests only. XRFG_TEST_SLOW_PRIME=<ms>, read
        // once: each time the test signals the auto-reset event
        // XRFG_TEST_SLOW_PRIME_<pid>, the next prime holds this lock <ms>
        // first, as a driver call held one 210 ms in R110 (DCS at 1X).
        // layer_call_chain's dcs-cadence-jitter checks the presenter keeps
        // its slots meanwhile. Unset: one comparison.
        static const std::pair<DWORD, HANDLE> slow_prime = [] {
            char text[32]{};
            if (GetEnvironmentVariableA("XRFG_TEST_SLOW_PRIME", text, sizeof(text)) == 0) {
                return std::pair<DWORD, HANDLE>{0, nullptr};
            }
            const DWORD milliseconds =
                static_cast<DWORD>(std::strtoul(text, nullptr, 10));
            const std::wstring name =
                L"XRFG_TEST_SLOW_PRIME_" + std::to_wstring(GetCurrentProcessId());
            return std::pair<DWORD, HANDLE>{
                milliseconds, CreateEventW(nullptr, FALSE, FALSE, name.c_str())};
        }();
        if (slow_prime.first != 0 && slow_prime.second != nullptr &&
            WaitForSingleObject(slow_prime.second, 0) == WAIT_OBJECT_0) {
            Sleep(slow_prime.first);
        }
        if (impl_ == nullptr) {
            if (ticket != nullptr) {
                *ticket = {};
            }
            return E_UNEXPECTED;
        }
        return impl_->submit_prime(
            current,
            current_source_views,
            current_destination_index,
            ticket,
            std::move(motion_vectors));
    } catch (...) {
        if (ticket != nullptr) {
            *ticket = {};
        }
        return E_FAIL;
    }
}

HRESULT D3D12FrameSynthesizer::submit_pair(
    const D3D12HistoryCaptureTicket& current,
    std::span<const D3D12ReprojectionView> current_source_views,
    std::span<const D3D12ReprojectionView> synthetic_target_views,
    std::uint32_t synthetic_destination_index,
    std::uint32_t current_destination_index,
    D3D12FrameSynthesisTicket* ticket,
    std::optional<OverlayPlacement> debug_marker,
    std::shared_ptr<const DlssMotionVectorSet> motion_vectors,
    bool defer_current_copy,
    float interpolation_fraction,
    std::optional<D3D12ExtraSynthetic> extra_synthetic,
    std::optional<D3D12PairSlots> slots) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        // DCS Control (0138): tests only, as XRFG_TEST_SLOW_PRIME for the
        // prime: XRFG_TEST_SLOW_PAIR=<ms>, read once; each time the test
        // signals the auto-reset event XRFG_TEST_SLOW_PAIR_<pid>, the next
        // pair holds this lock <ms> first (a driver call held inside
        // synthesis at 2X). Unset: one comparison.
        static const std::pair<DWORD, HANDLE> slow_pair = [] {
            char text[32]{};
            if (GetEnvironmentVariableA("XRFG_TEST_SLOW_PAIR", text, sizeof(text)) == 0) {
                return std::pair<DWORD, HANDLE>{0, nullptr};
            }
            const DWORD milliseconds =
                static_cast<DWORD>(std::strtoul(text, nullptr, 10));
            const std::wstring name =
                L"XRFG_TEST_SLOW_PAIR_" + std::to_wstring(GetCurrentProcessId());
            return std::pair<DWORD, HANDLE>{
                milliseconds, CreateEventW(nullptr, FALSE, FALSE, name.c_str())};
        }();
        if (slow_pair.first != 0 && slow_pair.second != nullptr &&
            WaitForSingleObject(slow_pair.second, 0) == WAIT_OBJECT_0) {
            Sleep(slow_pair.first);
        }
        if (impl_ == nullptr) {
            if (ticket != nullptr) {
                *ticket = {};
            }
            return E_UNEXPECTED;
        }
        return impl_->submit_pair(
            current,
            current_source_views,
            synthetic_target_views,
            synthetic_destination_index,
            current_destination_index,
            ticket,
            debug_marker,
            std::move(motion_vectors),
            defer_current_copy,
            interpolation_fraction,
            extra_synthetic,
            slots);
    } catch (...) {
        if (ticket != nullptr) {
            *ticket = {};
        }
        return E_FAIL;
    }
}

HRESULT D3D12FrameSynthesizer::flush_current_copy(
    ID3D12CommandQueue* consumer_queue,
    std::uint64_t copy_fence_value) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ == nullptr) {
            return S_OK;
        }
        const HRESULT result = impl_->flush_pending_copy();
        // Now that the copy is on the queue, the value it will signal is a
        // value something is actually working towards, so a consumer can
        // wait on it without parking.
        //
        // This pair's value, never the synthesiser's latest. Several pairs
        // can be outstanding at once, and the copy is usually already
        // submitted by the time this runs, so flush_pending_copy above is a
        // no-op and the latest value belongs to a *later* pair whose
        // synthesis has not started. Joining the application's queue to that
        // blocks the real frame inside xrEndFrame for a whole synthesis
        // cycle, and the compositor keeps the synthetic and discards the real
        // frame - measured as the real half's hand-over p90 going 1.0 to
        // 4.8 ms with a 14 ms tail while the synthetic's stayed flat, costing
        // 12-18 real frames a second at 13.6 megapixels an eye.
        if (SUCCEEDED(result) && consumer_queue != nullptr &&
            consumer_queue != impl_->queue.Get() &&
            impl_->fence != nullptr &&
            copy_fence_value != 0) {
            static_cast<void>(consumer_queue->Wait(
                impl_->fence.Get(),
                copy_fence_value));
        }
        return result;
    } catch (...) {
        return E_FAIL;
    }
}

// DCS Control (0267)
std::uint64_t D3D12FrameSynthesizer::fidelityfx_runs() const noexcept {
    try {
        std::scoped_lock lock(mutex_);
        return impl_ == nullptr ? 0U : impl_->fidelityfx_runs;
    } catch (...) {
        return 0;
    }
}

HRESULT D3D12FrameSynthesizer::retire_previous(bool continuity_broken) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        return impl_ == nullptr ? S_OK : impl_->retire_previous(continuity_broken);
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT D3D12FrameSynthesizer::submitted_reads_fence(
    ID3D12Fence** fence, std::uint64_t* value) noexcept {
    try {
        if (fence == nullptr || value == nullptr) {
            return E_POINTER;
        }
        *fence = nullptr;
        *value = 0;
        std::scoped_lock lock(mutex_);
        return impl_ == nullptr ? S_FALSE : impl_->submitted_reads_fence(fence, value);
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT D3D12FrameSynthesizer::set_visibility_mask(
    std::uint32_t view, std::span<const float> tangent_xy) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        return impl_ == nullptr ? E_UNEXPECTED
                                : impl_->set_visibility_mask(view, tangent_xy);
    } catch (...) {
        return E_FAIL;
    }
}

// DCS Control (0031).
void D3D12FrameSynthesizer::set_cockpit_mask(
    std::shared_ptr<D3D12CockpitMaskFrame> frame) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ != nullptr) {
            impl_->pending_cockpit_mask = std::move(frame);
        }
    } catch (...) {
    }
}

// DCS Control (0230).
void D3D12FrameSynthesizer::set_hud_display_poses(const D3D12HudDisplayPoses& poses) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ != nullptr) {
            impl_->pending_hud_display = poses;
        }
    } catch (...) {
    }
}

void D3D12FrameSynthesizer::set_foveated_focus(bool focus) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ != nullptr) {
            impl_->foveated_focus = focus;
        }
    } catch (...) {
    }
}

// DCS Control (0104): the quality options without a rebuild. They are shader
// bits read per pair (quality_bits): the next pair takes them.
void D3D12FrameSynthesizer::set_fg_quality(std::uint32_t fg_quality) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ != nullptr) {
            impl_->nvidia_options.fg_quality = fg_quality;
            // DCS Control (0125): a key turned on starts the _extras build in the background.
            if (impl_->quality_bits() != 0U || impl_->sharp_composition_bit() != 0U) impl_->start_extras_build_once(); // 0141
        }
    } catch (...) {
    }
}

D3D12FrameSynthesizer::FgSettings D3D12FrameSynthesizer::fg_settings() const noexcept {
    FgSettings settings{};
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ != nullptr) {
            settings.quality = impl_->nvidia_options.fg_quality;
            settings.shader_bits = impl_->quality_bits() | impl_->sharp_composition_bit(); // 0141: bit 23
            settings.extras_building = impl_->extras_build != nullptr && // DCS Control (0125)
                !impl_->extras_build->done.load(std::memory_order_acquire);
            settings.extras_build_us = impl_->extras_build_microseconds;
            settings.extras_binds = impl_->extras_binds;
            settings.hud_fix_binds = impl_->hud_fix_binds; // HUD fix
            settings.flow_input_scale = impl_->flow_input_scale;
        }
    } catch (...) {
    }
    return settings;
}

// DCS Control (0092).
void D3D12FrameSynthesizer::set_foveated_premultiplied(bool premultiplied) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ != nullptr) {
            impl_->foveated_premultiplied = premultiplied;
        }
    } catch (...) {
    }
}

// Foveated layers, round 4.
void D3D12FrameSynthesizer::set_foveated_link(std::shared_ptr<D3D12FoveatedLink> link, bool two_layers,
    std::uint64_t frame_token) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ != nullptr) {
            impl_->foveated_link = std::move(link);
            impl_->foveated_two_layers = two_layers;
            impl_->foveated_frame_token = frame_token;
        }
    } catch (...) {
    }
}

void D3D12FrameSynthesizer::set_queue_wait_ledger(
    std::shared_ptr<D3D12QueueWaitLedger> ledger) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ != nullptr) {
            impl_->wait_ledger = std::move(ledger);
        }
    } catch (...) {
    }
}

HRESULT D3D12FrameSynthesizer::set_smooth_cursor(
    const D3D12SmoothCursorOptions& options) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ == nullptr) {
            return E_UNEXPECTED;
        }
        return impl_->set_smooth_cursor(options);
    } catch (...) {
        return E_FAIL;
    }
}

// DCS Control (0053).
HRESULT D3D12FrameSynthesizer::set_hud_capture(
    const D3D12HudCaptureOptions& options) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ == nullptr) {
            return E_UNEXPECTED;
        }
        impl_->set_hud_capture(options);
        return S_OK;
    } catch (...) {
        return E_FAIL;
    }
}

void D3D12FrameSynthesizer::note_cursor_position(
    std::int32_t x, std::int32_t y, std::uint64_t milliseconds) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ != nullptr) {
            impl_->note_cursor_position(x, y, milliseconds);
        }
    } catch (...) {
    }
}

HRESULT D3D12FrameSynthesizer::smooth_cursor_stats(
    D3D12SmoothCursorStats* stats) noexcept {
    if (stats == nullptr) {
        return E_POINTER;
    }
    *stats = {};
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ == nullptr) {
            return E_UNEXPECTED;
        }
        impl_->harvest_all_cursor_stats();
        *stats = impl_->cursor_stats;
        return S_OK;
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT D3D12FrameSynthesizer::wait_for_idle() noexcept {
    try {
        std::scoped_lock lock(mutex_);
        return impl_ == nullptr ? S_OK : impl_->wait_for_idle();
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT D3D12FrameSynthesizer::wait_for_idle_for_retry() noexcept {
    try {
        std::scoped_lock lock(mutex_);
        return impl_ == nullptr ? S_OK : impl_->wait_for_idle(true);
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT D3D12FrameSynthesizer::wait_for_previous_submission(
    std::uint32_t timeout_milliseconds) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        return impl_ == nullptr
            ? S_OK
            : impl_->wait_for_previous_submission(timeout_milliseconds);
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT D3D12FrameSynthesizer::consume_nvidia_gpu_timing(
    D3D12NvidiaGpuTiming* timing) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ == nullptr) {
            if (timing != nullptr) {
                *timing = {};
            }
            return E_UNEXPECTED;
        }
        return impl_->consume_nvidia_gpu_timing(timing);
    } catch (...) {
        if (timing != nullptr) {
            *timing = {};
        }
        return E_FAIL;
    }
}

HRESULT D3D12FrameSynthesizer::synchronize_producer_queue(
    ID3D12CommandQueue* queue) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ == nullptr || queue == nullptr) {
            return E_INVALIDARG;
        }
        if (impl_->queue == nullptr || impl_->acquire_fence == nullptr) {
            return E_UNEXPECTED;
        }
        // Same queue on both sides means the acquire already applies; the
        // signal and wait would be redundant rather than wrong.
        if (queue == impl_->queue.Get()) {
            return S_FALSE;
        }
        const std::uint64_t value = impl_->next_acquire_fence_value;
        const HRESULT signal_result =
            queue->Signal(impl_->acquire_fence.Get(), value);
        if (FAILED(signal_result)) {
            return signal_result;
        }
        ++impl_->next_acquire_fence_value;
        return impl_->queue->Wait(impl_->acquire_fence.Get(), value);
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT D3D12FrameSynthesizer::synchronize_consumer_queue(
    ID3D12CommandQueue* queue,
    const D3D12FrameSynthesisTicket& ticket) noexcept {
    try {
        // DCS Control (0059): consumer_mutex_ alone, never mutex_: a
        // submission on the application thread holds that for as long as
        // the driver takes, and this is the presenter's.
        std::scoped_lock lock(consumer_mutex_);
        if (consumer_queue_ == nullptr || queue == nullptr) {
            return E_INVALIDARG;
        }
        // The synthetic's value, never the pair's, and it only matters while
        // the current copy is deferred. Deferred, fence_value is what that
        // copy will signal and the copy is not submitted until the presenter
        // flushes it a display period later, so waiting on it here would park
        // the application's own queue for that whole window, every frame, and
        // the game could not start rendering until it cleared.
        //
        // Submitted inline - every D3D11 title, and any session running the
        // deeper pipeline - the two values are the same, because the synthetic
        // and the copy are signalled together. The choice is then moot, and
        // the application's queue waits for the copy as well as the synthesis:
        // one resource copy more than it used to, against a synthesis cycle
        // saved. Keep preferring the synthetic's value, because the deferred
        // path is still what native D3D12 runs with the depth off.
        const std::uint64_t value = ticket.synthetic_fence_value != 0
            ? ticket.synthetic_fence_value
            : ticket.fence_value;
        if (value == 0 || consumer_fence_ == nullptr) {
            return E_UNEXPECTED;
        }
        // Same queue on both sides means the submission is already ordered;
        // the wait would be redundant rather than wrong.
        if (queue == consumer_queue_) {
            return S_FALSE;
        }
        return queue->Wait(consumer_fence_, value);
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT D3D12FrameSynthesizer::completion_fence(
    ID3D12Fence** output_fence) const noexcept {
    try {
        if (output_fence == nullptr) {
            return E_POINTER;
        }
        *output_fence = nullptr;
        std::scoped_lock lock(mutex_);
        if (impl_ == nullptr || impl_->fence == nullptr) {
            return E_UNEXPECTED;
        }
        *output_fence = impl_->fence.Get();
        (*output_fence)->AddRef();
        return S_OK;
    } catch (...) {
        return E_FAIL;
    }
}

PairBusy D3D12FrameSynthesizer::pair_busy(
    std::uint32_t synthetic_destination_index,
    std::uint32_t current_destination_index,
    std::optional<std::uint32_t> extra_synthetic_destination_index) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        return impl_ == nullptr
            ? PairBusy{}
            : impl_->pair_busy(
                  synthetic_destination_index,
                  current_destination_index,
                  extra_synthetic_destination_index);
    } catch (...) {
        return {};
    }
}

PairBusy D3D12FrameSynthesizer::prime_busy(std::uint32_t current_destination_index) noexcept { // DCS Control (0255)
    try {
        std::scoped_lock lock(mutex_);
        return impl_ == nullptr ? PairBusy{} : impl_->prime_busy(current_destination_index);
    } catch (...) {
        return {};
    }
}

PairBusy D3D12FrameSynthesizer::source_busy( // DCS Control (0264)
    const D3D12HistoryCaptureTicket& current, bool pair, ID3D12Fence** output_fence) noexcept {
    if (output_fence == nullptr) {
        return {};
    }
    *output_fence = nullptr;
    try {
        std::scoped_lock lock(mutex_);
        return impl_ == nullptr ? PairBusy{} : impl_->source_busy(current, pair, output_fence);
    } catch (...) {
        return {};
    }
}

bool D3D12FrameSynthesizer::test_hold_source(
    const D3D12HistoryCaptureTicket& current, std::uint32_t hold_us) noexcept { // DCS Control (0264)
    try {
        std::scoped_lock lock(mutex_);
        return impl_ != nullptr && impl_->test_hold_source(current, hold_us);
    } catch (...) {
        return false;
    }
}

bool D3D12FrameSynthesizer::test_hold_current(
    std::uint32_t current_destination_index, std::uint32_t hold_us) noexcept { // DCS Control (0255)
    try {
        std::scoped_lock lock(mutex_);
        return impl_ != nullptr && impl_->test_hold_current(current_destination_index, hold_us);
    } catch (...) {
        return false;
    }
}

bool D3D12FrameSynthesizer::initialized() const noexcept {
    try {
        std::scoped_lock lock(mutex_);
        return impl_ != nullptr && impl_->synthesis_enabled;
    } catch (...) {
        return false;
    }
}

}  // namespace xrfg
