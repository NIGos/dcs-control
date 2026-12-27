// Fixation depth publisher for Depth boost ([Perception] FixationDepth,
// default 0; design: dlss5vrframegen docs/FIXATION_DEPTH.md, read-only here).
// Not a performance optimization: it is outside the kill switch and is not
// one of the status word's 18 features.
//
// Interface (named file mappings in the session, both #pragma pack(8),
// little-endian, seq odd while writing and even when stable):
//  - reads  Local\DcsVrPerceptionGaze_v1  (GazeOut, the pupil shift layer
//    writes it at each xrLocateViews);
//  - writes Local\DcsVrFixationDepth_v1   (DepthIn, one record per rendered
//    frame, in frame order).
//  - writes Local\DcsVrDepthGrid_v1 ([Perception] DepthGrid, independent of
//    FixationDepth; DepthGrid struct below): a 32 x 32 grid over the whole
//    left periphery view (HMD view 0), read after the water passes like the
//    cone, for the layer's saccade landing prediction. One dispatch of
//    32 x 32 groups reduces every texel of that view (476 x 468 with DLSS:
//    about 15 x 15 texels per cell): nearestM = min distance, typicalM =
//    geometric mean (log-mean) of the distances, nearShare = share under
//    1.5 m (0..255), water bit per cell. 12 KB copied to a 3-slot staging
//    ring, mapped DO_NOT_WAIT >= 2 frames later (the grid is 2 frames old
//    when published), every frame. fovTan from DCS's projection (signed).
//
// Per frame, on the render thread (pass_timing.h's g_depthBoundary):
//  1. Views. DCS renders each main view's G-buffer as a run of GBufferPass
//     executions (cockpit, main, decal; R24 1.2) on the view's own depth
//     target. That DSV and its viewport are bound only inside the pass (see
//     the in-pass capture before CaptureRun); at each GBufferPass end they
//     and the G-buffer's cPerView constant buffer (VS b7, else PS b7) are
//     taken; consecutive passes on the same DSV and viewport are one run. A
//     run closes at the next pass that is not a GBufferPass.
//     When it is sampled: DCS's water passes draw water into the same depth
//     target with depth writes on and stencil composition WATER
//     (Bazar/shaders/enlight/waterCommon.hlsl Water_DepthStencilState,
//     common/stencil.hlsl), after the G-buffer and before the lighting and
//     every transparent pass (pass trace: RiversPass, WaterSeaPass, ...,
//     GBufferLightingPass, TransparentPass, TransparentCockpitPass). So the
//     target run is sampled at the end of WaterSeaPass: opaque scene plus
//     water, no glass or particles (flag bit4). A view without WaterSeaPass
//     is sampled at its GBufferLightingPass / the next view / the frame end.
//     Which run: every HMD view ends with a CopyToHMDPass and DCS renders
//     them in order (periphery L, periphery R, focus L, focus R; MFD sensor
//     views come before all of them), so HMD view t's run is the first run
//     after the t-th CopyToHMDPass of the frame. Measured 2026-10-11 (F-4E,
//     DLSS): all four views render their G-buffer at 816x804 into one shared
//     depth target, so size cannot tell focus from periphery. t = 2 with four
//     HMD views, else 0; the FOV check below moves t if needed. Without
//     CopyToHMDPass (fallback): the largest run size of the previous frame,
//     rank 0 among runs of that size. A frame ends at the next
//     CascadeShadowPass / HeightMapPass after a run or an HMD copy.
//  2. Gaze. GazeOut is read with a seq-guarded copy; the newest record is
//     used (DCS's xrWaitFrame/xrBeginFrame are not hooked in production, so
//     the frame's own displayTime is unknown) and its displayTime is
//     published. A record whose seq has not changed for 30 frames
//     counts as no gaze. Wanted view: 2 (left focus) with four views, else 0.
//     Periphery fallback (Decide, once per frame at its first G-buffer run):
//     when the 1° cone around the gaze is not inside the left focus view's
//     FOV (QV clamps the focus at the edges, or it lags the gaze), view 0
//     (left periphery, rendered first) is sampled instead with its own gaze
//     tangents; its cone is widened so it holds >= 40 texels (ConeDegFor:
//     about 1.1° at the DLSS periphery size, wider at lower densities) and
//     the ring is 1.5 times the cone. Flags: bit2 clear, bit5 set, view 0.
//  3. Projection. DCS's cPerView (Bazar/shaders/common/context.hlsl: gLocal,
//     gLocalInv, gView, gViewInv, gProj at byte 256) is bound to our compute
//     shader as b1, declared exactly as DCS declares it (default column-major
//     packing, DCS compiles with O3 only), so gProj[r][c] means what DCS's
//     shaders mean: clip = mul(float4(view, 1), gProj). The shader writes
//     gProj into the readback, so the CPU converts with the projection of
//     that very frame and view. Reverse-Z and an infinite far plane are
//     detected from it (ParseProj); the viewport's MinDepth/MaxDepth are
//     undone first.
//  4. Window. The shader maps the gaze tangents through gProj into the
//     viewport (exact for the rendered image) and Loads a G x G grid of
//     depth texels around it (stride s), G = 2 * half + 1 <= 127, sized on
//     the CPU from the view's pixels per tangent so the grid covers the 1.5°
//     ring (about 101 x 101 texels, stride 1, at 2028 px over ±31.5°). It
//     writes into our typed UAV buffer, copied (only the used bytes) into one
//     of 3 staging buffers, mapped with DO_NOT_WAIT >= 2 frames later. The
//     depth SRV is created on DCS's typeless depth texture (R32G8X24, R24G8,
//     R32, R16), Texture2D / Array / MS / MS array. While the shader runs,
//     DCS's DSV is unbound when it is the sampled texture (else d3d11 would
//     null our SRV) and put back exactly.
//  5. State. Everything touched on DCS's immediate context is saved and
//     restored: CS shader (+ class instances), CS CB 0-1 (with their *1
//     offsets), CS SRV 0-1 (depth, stencil), CS UAV 0 (counter kept with -1), OM RTVs + DSV (only
//     when the DSV had to be unbound; OM UAVs kept). No sampler, no other
//     stage. The split filter filters only VS/PS/IA/OM-blend/depth/RS setters
//     (none touched here) and its OM rule is unaffected; the d3dstate meter
//     treats OMSetRenderTargets* as "SRVs unknown" (correct). We run between
//     passes, never inside a pass, so no recorder ExecuteCommandList is open.
//  6. Summary (a worker thread, not the render thread): per sample the
//     direction from the texel centre (gProj inverted), the angle to the gaze,
//     the range in metres (forward distance x |dir|). Cone <= 1° (wider in
//     the periphery, see 2), ring (cone, 1.5 cone]. Water in the cone (the
//     stencil plane read with the depth: composition WATER or UNDERWATER)
//     sets flag bit3; its distances are the water surface's (sampled after
//     the water passes). near < 1.5 m, far > 3 m. medianM / nearestM over the
//     cone (ranges clamped to 20 km; sky = 20 km), farMedianM the object among
//     its far samples (far_object.h), 16-bin log histogram 0.2 m .. 20 km of
//     the cone. View check: DCS's FOV tangents
//     from gProj are compared with GazeOut.fovTan of every view; a decisive
//     best match other than the wanted view makes the frame invalid, and three
//     in a row move the target (HMD view index by the difference, or the
//     other eye's run in the fallback).
//  7. Publication in frame order; a frame that cannot be sampled is queued as
//     valid = 0 in the same FIFO. latencyFrames = frames between the dispatch
//     and the readback.
// Cost: GPU timestamps around our work (dispatch + copy), CPU QPC around the
// render-thread part; both in the 30 s log line.
// Test gaze ([Perception] FixationDepthTestGaze = "x,y", tangents): when no
// GazeOut mapping exists we create one and write that fixed gaze for every
// view, with each view's fovTan from DCS's projection of that HMD view once
// sampled (a self-consistent check only). [Perception] FixationDepthVerify=1
// samples every HMD view (or run) in turn and logs per index its size, DCS
// FOV tangents, best GazeOut match, camera x and median; =2 also logs one
// trace of the top-level passes and the DSVs bound in them.
// [Perception] FixationDepthDump=1 writes the next window as a PGM and logs
// a whole-texture readback of the depth target (one stall, debug only).
// [Perception] FarDepthExport (far_depth.h, independent of FixationDepth and
// DepthGrid) reuses the run capture, the CopyToHMDPass ordinal and the
// WaterSeaPass flush to copy HMD views 2 and 3 for Quad Views' Far depth; its
// in-pass arm also redirects UpdateSubresource to read cPerView on the CPU.
// SEH contains the render-thread and worker code; a fault latches the
// feature off. Install/uninstall are hot-reload safe: callback out and
// drained, worker joined, D3D objects released, views unmapped, handles closed.
// Included once from main.cpp inside its anonymous namespace, after
// pass_timing.h and pass_kind.h (plod::KindRaw).
#pragma once
#include "cost_timing.h"  // [Log] CostTiming
// (Inside main.cpp's anonymous namespace: no standard headers here; main.cpp
// has <algorithm>, <condition_variable>, <thread>, d3d11_1.h, d3dcompiler.h.)

#include "perception_suffix.h"  // R79: DCSVR_PERCEPTION_SHM_SUFFIX, one rule for every block
#include "far_depth_mask.h"     // [Perception] FarDepthOverlayMask: MaskMain (far_depth.h 5f)
#include "star_size.h"          // [Color] StarSize: the star draws by angle (StarBoundary)

namespace fixdepth {

#include "fixation_depth/far_object.h"  // The distance of the object in the gaze cone
#include "fixation_depth/records.inc"  // The shared records, their names and seq guard, DCS's projection, the depth window and its summary; where the eye distance is read
#include "fixation_depth/shaders.inc"  // The compute shaders of the cone and the grid, the grid's cells, their compilation, the depth formats
#include "fixation_depth/state.inc"  // Statistics, the latched fault and its sites, the render thread's state (Slot, Run, State)
#include "far_depth.h"  // [Perception] FarDepthExport: the focus views' depth for Quad Views' Far depth

// Shared memory (opened by Tick, used by the render thread and the worker).
HANDLE g_gazeMap = nullptr;
std::atomic<void*> g_gazeView{nullptr};
bool g_gazeOwned = false;  // created by our test writer
uint64_t g_testWriterSeq = 0;                  // the seq our last test write left (render thread)
std::atomic<bool> g_testWriterYielded{false};  // another writer appeared: test writes stopped
HANDLE g_depthMap = nullptr;
std::atomic<void*> g_depthView{nullptr};
HANDLE g_gridMap = nullptr;
std::atomic<void*> g_gridView{nullptr};
std::atomic<bool> g_testGaze{false};
std::atomic<float> g_testGx{0}, g_testGy{0};

// [Perception] CockpitTrueIpd (cockpit_ipd.h, R31 option 3): rides on this
// module's boundary callback, in-pass arm and upload hooks.
void PassName(void* pass, char* out, size_t cap);
bool ForeignTableHooks();
void NoteContextTable(ID3D11DeviceContext* c);  // #61 (below)
ID3D11Resource* PassDepthTexNow();
unsigned HelmetTraceArm(bool repair);
#include "sym_trace.h"  // R94: [Perception] SymbologyTrace (dev, default off): the live HUD trace (ovl_cpu.h reports into it)
#include "cockpit_ipd.h"

#include "fixation_depth/worker.inc"  // The worker thread: a sample's summary and its publication
#include "fixation_depth/device.inc"  // The device's objects and the depth SRV cache
#include "fixation_depth/upload_draw_hooks.inc"  // The in-pass hooks on uploads and draws, and what puts them back when d3d11 changes its table
#include "fixation_depth/bind_hooks.inc"  // The render target and viewport hooks; arming and taking out every in-pass entry
#include "fixation_depth/sample.inc"  // A G-buffer run captured, the gaze, DCS's state kept around our dispatch, the dispatch
#include "cockpit_mask.h"  // R65: [Perception] CockpitMaskExport (per-view cockpit mask for a frame-generation layer)

#include "fixation_depth/target.inc"  // Which run is sampled and with which gaze (Decide, Sample), the readback (Poll)
#include "fixation_depth/run_end.inc"  // The frame-boundary trace, a run's end, the grid's sampling, Far depth's copies
#include "fixation_depth/probes.inc"  // Developer probes: tone map, swap, geometry only; colour mode arming; the symbology and effects traces
#include "fixation_depth/draw_masks.inc"  // The masks of DCS's transparent draws for the DLSS repair: classes, replay into our target, DCS's state back
#include "fixation_depth/color.inc"  // Per HMD view: the tone map's inputs, the colour modes' and the star size's pass boundaries
#include "fixation_depth/draw_entries.inc"  // What runs before and after a draw while the draw entries are ours, and its fault guards
#include "fixation_depth/far_overlay.inc"  // Far depth's overlay mask and pre-overlay colour (LDR and HDR), its trace
#include "fixation_depth/boundary.inc"  // DCS's pass boundaries: what waits is flushed, the frame's end, each feature's part per pass
#include "fixation_depth/control.inc"  // Config thread: mappings, install and uninstall, statistics lines, Tick
}  // namespace fixdepth
