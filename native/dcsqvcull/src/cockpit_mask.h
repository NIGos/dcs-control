// Cockpit mask export for a frame-generation layer ([Perception] CockpitMaskExport, default 0; contract:
// dcsvr_cockpit_mask.h; design: docs/research/R65_cockpit_mask_export.md). Not a performance optimization: outside
// the kill switch, not one of the status word's 18 features (its own status bits 39 / 40).
//
// Per frame, on the render thread (fixation_depth.h's boundary callback and the xrEndFrame hook below):
//  1. Views. CloseRun gives each HMD view's G-buffer run (DCS's per-view depth target, its viewport and cPerView, the
//     CopyToHMDPass ordinal = HMD view). A configured view ([Perception] CockpitMaskViews, bit mask, default 3 = the
//     two periphery views; 15 adds the focus views) is kept pending when the identity is certain: two or four HMD views
//     in the previous frame, the learnt HMD offset 0.
//  2. Sample point. The pending view is sampled at its WaterSeaPass end (after the opaque G-buffer and the water, as
//     the fixation depth and the far depth export), else at its GBufferLightingPass begin, else at the begin of the
//     first pass whose name contains "Transparent" (counted), else at the next view's passes. Never later: DCS's
//     transparent cockpit materials (BM_TRANSPARENT, Bazar/shaders/model/common/shader_macroses.hlsl
//     ENABLE_RO_DEPTH_BUFFER_COCKPIT) write the COCKPIT composition into the stencil too, so after
//     TransparentCockpitPass the canopy glass would be "cockpit".
//  3. Dispatch. One compute dispatch per view (fixation_depth.h RunCs: CS shader, CS CB 0-1, SRV 0-1, UAV 0 and, when
//     DCS's DSV is the sampled texture, the OM targets are saved and put back exactly): one thread per mask texel
//     reads its divisor x divisor block of the viewport ([Perception] CockpitMaskDivisor, 1-8; 0 = auto, the
//     default: per view the smallest divisor that keeps it <= 512 texels wide, e.g. DLSS periphery 476 -> 1,
//     focus 1176 -> 3) (plus `dilate` blocks of apron) and writes 1.0 (255) when any
//     texel has the stencil composition COCKPIT ((s & 0x38) == 0x28) or, with [Perception] CockpitMaskNearM > 0, a
//     forward distance below that (from this view's gProj in cPerView, bound as b1 like the grid), else 0. The output
//     is the view's rect in the frame's slot texture (an R8_UNORM atlas, views left to right in view order).
//  4. FOV. The rect's tangents from this frame's gProj on the CPU (far_depth.h's cPerView capture: the upload entries
//     are armed during GBufferPass while the export is on), else from the Perception layer's GazeOut fovTan of that
//     view (the FOV DCS renders with), else the view is not valid this frame (counted).
//  5. Commit. In DCS's xrEndFrame call (the OpenXR dispatch entry slot 35 that Visualizer's trampoline at +0x1b6abf
//     calls through; same table as frame_start.h's probes), on the render thread, before the call reaches any API
//     layer: the fence (a shared ID3D11Fence) is signalled with the slot's maskSeq on DCS's immediate context, then
//     the header is written (seqlock) with XrFrameEndInfo::displayTime. Without the hook (another Visualizer build,
//     table not found) a frame is committed at the next frame's first pass, flagged late_commit, displayTime 0.
//  6. Slots. Three textures (NT handles), reused oldest first; a slot whose previous maskSeq the reader has not
//     released (its release fence, when it uses it) is not written: that frame gets no mask (never a wait).
//  7. Layout. The atlas is laid out from the views' source sizes; a size change (resolution, DLSS mode) makes new
//     textures at the next commit (new generation; the old NT handles are closed 2 s later, by the config thread).
//  8. Reader heartbeat (R67, contract: readerHeartbeatQpc). At each frame's first pass (OnEndFrame) the reader's
//     heartbeat is read (one QPC + one acquire load): 0 or older than 2 s -> idle: no view kept (NoteRun), so no
//     dispatch, no timestamp query, no fence Signal (the Flush-priced call, R66), no per-frame header write, no
//     relayout, the CPU gProj capture unarmed (fdexport::g_maskUploads), the xrEndFrame hook returns at once, status
//     bits 39 / 40 clear; header_flags::idle published once at the transition. Fresh again -> active from that frame.
//     What remains while idle: that check, a 4-bool HasPending test per pass boundary, the hook's forward; and fixation
//     depth's boundary callback itself when the mask is its only user (it stays installed: CockpitMaskExport is the
//     master switch). Transitions are logged by Tick (at most one line per 5 s).
//  9. Depth companion (R69 = R68 Stage 1; [Perception] CockpitDepthExport, default 0, requires CockpitMaskExport;
//     contract dcsvr_cockpit_depth.h). The same dispatch, a shader variant with a second UAV (u1), also writes per mask
//     texel (R16G16_FLOAT, the same atlas layout, a second set of three NT-handle textures made with the mask's):
//     .x the nearest cockpit texel's depth (clip w, metres; 0 none), .y the farthest depth of the block (65504 sky).
//     The depth variant reads the whole block (no early exit). It runs only while the depth block's reader heartbeat
//     AND the mask's are fresh; otherwise the mask-only variant runs (or nothing, mask idle): idle depth adds nothing.
//     The commit writes the depth slot (same index, seq = maskSeq) BEFORE the mask header, then the mask slot with
//     slot_flags::depth; one fence Signal for both. Per view it adds: the dual camera's world-minus-cockpit shift and
//     Depth boost's h (cockpit_ipd.h, this frame), the DLSS jitter (this frame's gProj against DCS's submitted FOV)
//     and DCS's submitted pose / FOV / space (read from the XrFrameEndInfo in the xrEndFrame hook). Status bit 41.
// 10. Motion companion (R70 = R68 Stage 2; [Perception] CockpitMotionExport, default 0, requires CockpitMaskExport,
//     independent of the depth; contract dcsvr_motion.h). fixation_depth.h's OM hooks also note the G-buffer pass's
//     motion-vector render target (the single R16G16_FLOAT / RGBA16F RTV bound with the DSV); at the periphery views'
//     sample point a second dispatch copies DCS's MVs (render resolution, verbatim) into the slot's MV atlas and writes
//     the class byte (stencil composition + sky bit) into the class atlas. Its own heartbeat (and the mask's); the
//     commit writes the motion slot first (prevSeq / prevDisplayTime, both jitters, reset flags), then the depth slot,
//     then the mask header; one fence Signal. Status bit 42.
// 11. Held set (R85). A switch of an export key (mask, depth or motion: fixation_depth.h Tick uninstalls and installs)
//     does NOT release the shared set any more: the slot textures (+ UAVs), both shared fences and their NT handles,
//     the shaders and queries stay alive on DCS's device (Uninstall(hold)); the blocks get their last record with the
//     SAME generation and the same handles, header_flags::active clear (slots invalid, maskSeq kept). The install after
//     it keeps that record; the first Relayout whose layout is the held one republishes it active: same generation,
//     same handles (no texture, fence or handle is made, a reader has nothing to import). Released (R76: a new
//     generation, flags 0, the handles' 2 s grace) only on: a layout change (size, divisor, views, a companion wanted
//     that the set lacks, the motion class byte), a device change (EnsureBase) or a removed device (Install,
//     CheckHeld), the payload stop or reload (fixation_depth.h Shutdown: Uninstall(false) + ReleaseHeld), a fault.
//     Why: each reader open of an NT-handle texture adds its size to PDH Dedicated Usage for good (R1b, an accounting
//     artefact, not real VRAM; R84b / Dev's import bench), so opens must be rare. The held
//     set costs its own size while the exports are off (DLSS periphery views 476x468, auto divisor 1: atlas 952x468;
//     mask 3 x 0.4 MB, depth 3 x 1.7 MB, motion 3 x 1.7 MB + class 3 x 0.4 MB: about 13 MB; mask only about 1.3 MB).
// 12. F10 / loading hold (R88, agreed with Dev: option B). A layout change seen while no flight frame is drawn (the F10
//     map, loading screens, menus: they render at other sizes, R87 A2) does NOT relayout: the set is held as in 11.,
//     its blocks stay mapped and their records go inactive with the SAME generation and handles (header_flags::active
//     clear, slots invalid, maskSeq kept), and every later frame re-validates. With nothing made yet nothing is made
//     (the record stays inactive). Flight frame (FlightGateOpen): main.cpp's collect hook culled a Quad Views world
//     frame (g_quadFrame: one per culled world frame; none in the F10 map or a load, R87's scene-cut gaps) since the
//     previous commit, for this commit and the one before. No signal (no quad frame culled yet in this payload: two
//     views only, or before the first flight), or a hold of more than g_mapHoldMaxMs (15 min): the layout is taken
//     at once, as before R88. Resume: the first frame whose layout is the held one republishes it (same generation
//     and handles: nothing to import); another layout on a flight frame releases it (a new generation, as any layout
//     change). The motion companion has no source in the map: inactive there anyway.
// 13. Off the render thread (R91 = R90 phase 2). The shaders compile and the base objects (parameter buffer, both
//     fences and their NT handles, the timing queries) are made by Install on the config thread when DCS's device is
//     known (else by the render thread at the first capture, as before). A new set's textures and UAVs
//     are made by the builder thread (BuilderLoop): the render thread requests the set at the relayout, makes the NT
//     handles of the made set (MakeHandles: IDXGIResource1::CreateSharedHandle is a DXGI call, and D3D11 forbids DXGI
//     calls while another thread uses the immediate context; a few per commit, g_handleBudgetUs) and swaps it
//     in at a later commit (SwapIn: the clears, the generation, the records; the old set released there, as by
//     CreateAtlas before). Generations and the R85 / R86 release semantics are unchanged. g_asyncBuild 0 makes the set
//     on the render thread (the old path); g_buildWaitMs (tests) waits for the builder in the same commit.
// 14. Symbology companion (R95; [Perception] SymbologyExport, default 0, requires CockpitMaskExport; contract
//     dcsvr_symbology.h; symbology_block.h, symbology.h). Per HMD view (all four), in its OverlayHDRPass the HUD /
//     helmet records' change of DCS's HDR target is accumulated over a capacity window chosen on the CPU, and the
//     tone-map draw (color_pass.h) evaluates the tone map a second time without it: E = dec(F) - dec(C) and the
//     coverage alpha into an RGBA16F atlas, the class into an R8_UINT atlas (both in the shared set: same generation,
//     held set, builder thread). Its own heartbeat (and the mask's); the commit writes its slot first; one fence
//     Signal. Status bit 43.
// 15. Focus-view motion and the depth plane (motion contract revision 4, docs/FOCUS_MOTION.md; [Perception]
//     CockpitMotionFocus / CockpitMotionDepth, default 0, both need CockpitMotionExport). The same motion dispatch, at
//     each view's own sample point inside its passes (the focus views' runs are kept like the periphery's), also copies
//     the focus views' (2 / 3) MVs and class into their rects of the SAME atlases (periphery 0 above 1 in a column at
//     x = 0, focus 2 and 3 to its right; MotionRectsOf), and with the plane writes every view's linear depth (w = near /
//     d from its gProj, the viewport depth range undone; 65504 sky) into a third shared R16_FLOAT texture (u2) on the
//     same rects. Records: header.focusView[s][v - 2], viewMask bits 2 / 3, view_flags focus / depth_plane /
//     jitter_proven, slot_flags focus_partial / depth_plane, header_flags focus_views / depth_plane, depthFormat /
//     depthTextureHandle; the depth block's header_flags::per_pixel_in_motion. Read only from DCS's targets (MV, DSV,
//     stencil) before DLSSPass, every CS binding saved and put back (RunCs), no NGX call, no reference past the pass.
//     Once CockpitMotionFocus was on, the set's layout includes 2 / 3 for the rest of the payload (EffectiveViews), so
//     its switch-off keeps the larger set (R85: the first switch-on of either key is one new generation; off and on
//     again keep it). Review MEDIUM-1 (fg-cover): a focus view kept only for its MVs (not in CockpitMaskViews) is
//     captured for the motion copy alone: no mask or depth dispatch for it and no mask or depth record (MaskViews), so
//     the mask and depth blocks publish exactly the configured views and a reader's image does not change with the key.
//     A set whose larger motion atlases cannot be made falls back to revision 3's (logged once, latched until a key turns
//     on from both off or the layout changes, review LOW-1: no build loop). Both off: the motion records are revision 3's byte for byte (plus
//     revision 4 and view_flags::jitter_proven on views 0 / 1).
// Cost: GPU timestamps around each dispatch, render-thread QPC around the capture + commit; both in the 30 s log line.
// SEH: the capture and the commit run inside the boundary callback's / the hook's __try; a fault latches the export
// off for this load (fixation_depth.h g_fault for the callback, g_fault here for the hook).
// Included from fixation_depth.h inside namespace fixdepth, after RunCs.
#pragma once
#include "cost_timing.h"  // [Log] CostTiming

namespace cmask {

namespace cm = ::dcsvr_cockpit_mask;
namespace cdp = ::dcsvr_cockpit_depth;
namespace cmv = ::dcsvr_motion;
namespace csy = ::dcsvr_symbology;  // R95
namespace sym {  // R95 (symbology.h)
// Private allocation key, not shared memory. The v1 reader takes x/y/capW/capH
// from each emission view. With one wide eye, stack the smaller focus over
// the two peripheries in a single column. No second large empty square.
struct Wide {
  uint32_t side = 0, eyes = 0;
  bool operator==(const Wide& b) const { return side == b.side && eyes == b.eyes; }
};
// Default packing stacks the periphery windows beside both focus windows.
struct Pack {
  uint32_t x[4] = {}, y[4] = {}, cap[4] = {}, W = 0, H = 0;
};
inline Pack MakePack(uint32_t cp, uint32_t cf, Wide wide = {}) {
  Pack p;
  p.x[0] = 0, p.y[0] = 0, p.x[1] = 0, p.y[1] = cp, p.x[2] = cp, p.y[2] = 0, p.x[3] = cp + cf, p.y[3] = 0;
  p.cap[0] = p.cap[1] = cp, p.cap[2] = p.cap[3] = cf;
  p.W = cp + 2 * cf;
  p.H = std::max(2 * cp, cf);
  if (wide.side > cf && wide.eyes) {
    if (wide.eyes == 3) return MakePack(cp, wide.side);
    const int big = wide.eyes == 1 ? 2 : 3;
    const int otherEye = 5 - big;
    p.x[otherEye] = 0;
    p.y[0] = p.y[1] = cf;
    p.x[1] = cp;
    p.cap[big] = wide.side;
    p.x[big] = std::max(cf, 2 * cp);
    p.W = p.x[big] + wide.side;
    p.H = std::max(wide.side, cf + cp);
  }
  return p;
}

bool CompileCs(pD3DCompile compile, std::string& err);
bool MakeBase(ID3D11Device* dev);
void ReleaseBase();
void ReleaseTargets();
void MakeQueriesB(ID3D11Device* dev);
void ReleaseQueriesB();
}

#include "cockpit_mask/config.inc"  // Configuration, statistics and the pure helpers
#include "cockpit_mask/shaders.inc"  // The mask, depth and motion compute shaders and their compilation
#include "cockpit_mask/resources.inc"  // D3D resources and the shared blocks: atlases, the builder thread, the sets handed to readers
#include "cockpit_mask/frame.inc"  // A view's capture on the render thread; a new set taken in, the layout
#include "cockpit_mask/debug_dump.inc"  // [Perception] CockpitMaskDump and CockpitMaskLog (developer)
#include "cockpit_mask/fg_fixture.inc"  // [Perception] CockpitFgDump: consecutive frames as a frame generation fixture (developer)
#include "cockpit_mask/commit.inc"  // A frame committed: motion, depth and mask slots
#include "cockpit_mask/xr_hook.inc"  // The xrEndFrame hook
#include "cockpit_mask/control.inc"  // Config thread: install, uninstall, Tick, statistics lines
}  // namespace cmask
