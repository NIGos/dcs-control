// Cockpit at the true eye distance while Depth boost renders the world at the
// boosted one ([Perception] CockpitTrueIpd, default 0; design: docs/research
// R31_dual_camera_boost.md, option 3). Not a performance optimization: outside
// the kill switch, not one of the status word's features.
//
// Approach A of the Perception contract (dcsvr_perception_shm.h, BoostOut, a
// verbatim copy of the layer's perception_shm.h): the pupil shift layer keeps
// returning boosted eye poses from xrLocateViews, each eye moved along the
// eye axis by h = (renderedIpdM - baseIpdM) / 2 in every view of that eye. DCS
// renders the whole frame with them. This module moves only the cockpit-class
// passes of HMD views 0-3 back to the true eye by rewriting the bytes of their
// cPerView upload (register b7, 0x970 bytes, uploaded with UpdateSubresource
// inside the pass by ContextBase::updateBuffers); every other pass, the world,
// shadows and MFD views keep DCS's bytes (the per-view overlay passes: below).
// Every failure forwards DCS's own bytes, i.e. today's frame.
//
// Which passes (R31 3.2):
//  - GBufferPass executions with shading model 4 (SM_GBUFFER_PBR_COCKPIT),
//    classified in gbpass::Hook (gb_batch.h, slot 19) before DCS's binder
//    uploads cPerView inside the same execution: gbpass::ItemVector ->
//    gbrec::ExecKeyGuarded -> CollKey.sm (tag 600 only counted as a cross
//    check). The HMD view is fixation_depth.h's CopyToHMDPass ordinal.
//  - TransparentCockpitPass / TransparentCockpitDecalPass (any name containing
//    "TransparentCockpit"), only when that view's sm 4 G-buffer pass was
//    patched this frame ([Perception] CockpitTrueIpdForward, default 1). Their
//    upload entries are armed alone, with the OM / viewport entries as re-arm
//    points, or nested in another feature's in-pass arm (ArmUsOnly in
//    fixation_depth.h).
//  - The cockpit symbology of the per-HMD-view overlay passes OverlayHDRPass /
//    OverlayLDRPass ([Perception] CockpitTrueIpdOverlays, default 1; with
//    HUD_MFD_after_DLSS = true DCS draws it after DLSS). R32 decided per element
//    which camera it needs (a symbol uses the camera of the object it is
//    attached to): cockpit-surface symbology (DED, MFD LCD quads, EHSI) the
//    true eye, with the bezels; the collimated HUD and its DED repeater DCS's
//    own boosted camera. DCS builds the HUD per eye at infinity (O = E_t + d F):
//    with its own camera its disparity against the far horizon is 0 px, moved
//    to the true eye it is 20 px (the HUD "jump" of 2026-10-13 was the correct
//    image showing through in frames our hooks missed). The claim made here
//    before R32, that rewriting the camera's translation leaves the HUD alone
//    because it is drawn at w = 0, was wrong: DCS's symbology vertices are w = 1
//    (MaterialBase.hlsl ILS: float4(pos, 1) * matWorldViewProj).
//    [Perception] CockpitTrueIpdOverlayPath=cpu (default, ovl_cpu.h): DCS's
//    per-record MVP camera (currentContext+0x1b4) is set in its record replay
//    and record filter hooks, per learned record class; the d3d11 hooks of the
//    overlay passes only observe (the learner's samples, the cpu-miss count),
//    write nothing, and b7 stays DCS's. A d3d11 table toggle therefore cannot
//    change any image. The overlay passes are armed (as an observer) only for an
//    HMD view 0-3 whose sm 4 G-buffer pass was patched this frame with Dw != 0.
//    =d3d11 (A/B only): the path before R32. The view's cPerView uploads in
//    those passes (its own camera only: MFD sensor views, MFDOverlayPass and 2D
//    GUI cameras are never touched) and every MVP of the view's boosted camera
//    found in other constant-buffer uploads (X = MVP * VP^-1 affine; patched as
//    row 3 += (-Dw, 0) * VP, rows 0..2 bit-identical) are rewritten to the true
//    eye. It moves the HUD (wrong, above) and world labels drawn in these
//    passes, and it can never be complete: FX11 uploads the effect buffer before
//    every draw, and after a d3d11 toggle (Flush, ExecuteCommandList, GetData, a
//    waiting Map, or a submit inside a state call) the next upload goes out
//    before any hook of ours runs. fixation_depth.h repairs toggles at its
//    toggle points (also the "normal, not ours" state left by the first call
//    through a toggled entry, R32 4.5) and counts what it lost; an overlay pass
//    that ends with the upload entries lost counts as failed (> 1 % over 300
//    frames: overlays at DCS's camera for the load). Not restored at the pass
//    end (CockpitTrueIpdOverlayRestore=1 restores; R32: DCS re-uploads before
//    every draw, so both draw the same).
//    [Perception] CockpitTrueIpdMvpDump=N logs the first N recognised
//    matrices; CockpitTrueIpdFrameDump=N writes N frames of the focus views
//    for tools\flicker_check.py; the first kOvlDrawProbe overlay passes count
//    draws with an effect buffer restored and not uploaded again (d3d11 path).
//  - Nothing else (CockpitGlassEffects only after the live L0 trace shows it
//    uploads its own b7; the trace below reports that).
// One h per view and frame: every class of a view (G-buffer, lighting split,
// forward, overlay) uses that view's Dw / Dp, fixed at its first cockpit
// G-buffer upload (ComputeDw); a class of a view whose G-buffer was not
// patched is not patched either. An ambiguous scale step gives view 0 the
// smallest plausible shift and views 1-3 the verified record (Matcher::Latch),
// each view consistent in itself.
//
// The patch (R31 3.4), in double, written back as float, matrices stored
// transposed (logical M[r][c] at f[c * 4 + r]), row vectors:
//   gView        T(-Dw) * V           gViewInv      VI * T(Dw)
//   gViewProj    T(-Dw) * VP          gViewProjInv  VPI * T(Dw)
//   gPrevFrameViewProj  T(-Dp) * PVP (PVP: DCS's own gPrevFrameViewProj)
//   gPrevFrameTransform += outer(A[:, 3], (Dw - Dp, 0) * PVP), A = DCS's
//                (current clip -> world) map of X = A * PVP: gViewProjInv, or
//                X * PVP^-1 when X was built with another inverse
//   gCameraPos   xyz += Dw
// gProj (DLSS jitter), gProjInv and every other byte are DCS's. A cell whose
// value does not change keeps its exact bits.
//   Dw = sigma * h * k * u: sigma +1 for views 0 and 2 (left eye, moved back to
//   its right), -1 for views 1 and 3; h from the frame latch; k DCS units per
//   metre (1 unless the learned estimate is more than 1 % off); u the eye axis,
//   learned as a head-frame constant from views 0/1 (unit(C1 - C0) in view 0's
//   camera frame, 120 frames), the view's own right axis until then.
//   Dp = the world translation between DCS's gViewProj of the same view in
//   the previous frame and the gViewProj we really sent for it (a per-view
//   store: W = sent * DCS's^-1 must be a pure translation T(-Dp); 0 when that
//   view was not patched). It must agree with the Dw recorded for that view
//   within 0.02 mm; Dp is then that recorded vector exactly. A frame whose Dw
//   is 0 with Dp != 0 patches only the two gPrev fields (tail).
// Why T(-Dp) * PVP is exact (R31 R6): any projective camera matrix M has one
// centre c ((c, 1) * M has x = y = w = 0), and T(-d) * M is the same camera
// with its centre at c + d. DLSS jitter, an unjittered or other projection
// (near / far), and a camera-origin rebase (a translation, which commutes with
// T(-Dp)) all keep that relation, so the correction is exact whenever PVP's
// centre is the previous camera of this view's eye. It is not when PVP is
// another eye's or a centre camera. The check: the centre of PVP minus DCS's
// previous camera of the view (gViewInv row 3, stored), d_t, is one common
// translation for every view of the frame (a rebase, or 0); view 0 is the
// reference, views 1-3 must agree within 8 mm (the other eye is ~65 mm away).
// A view whose check fails, or whose store disagrees with the recorded Dw, is
// not patched (today's image; the frame then follows the failure rules
// below), and every later frame stays unpatched until 30 frames agree again
// (no alternating frames). Leaving PVP as DCS's while gViewProj moves is not
// a fallback: the cockpit is a model whose motion vectors use PVP, so it would
// carry a parallax of Dw (tens of pixels) in every frame, not only when h
// changes. gPrevFrameTransform alone is shift-invariant (unchanged when
// Dw == Dp); gPrevFrameViewProj is not.
// Self-checks per upload (failure: not patched, counted; > 1 % of the patch
// attempts over 300 frames latches the option inert): |gViewInv row 0| in
// [0.99, 1.01], gViewProj == gView * gProj within 1e-4 relative, finite
// matrices; |gCameraPos - gViewInv row 3| < 1 m is logged only.
// Restore: at the end of each pass that forwarded a patched upload, DCS's
// original bytes are uploaded again into the same buffer and box (one extra
// upload, ordered by D3D11 after the pass's draws), so later binder-less
// passes and copies see DCS's content. Every later upload of such a buffer
// in the pass that is forwarded as DCS's is merged into the restore entry, so
// the restore never writes older bytes over newer ones. A struct whose
// buffer holds several learned structs (offset binding) is the one the box
// covers alone, else the one b7 binds now; else it is forwarded (ambiguous).
//
// The observe flag and h are latched once per frame (a mode change applies
// from the next frame, so Dp always describes what was really applied).
// Frame pairing (R31 3.5): BoostOut (Local\DcsVrDepthBoost_v1 plus the
// DCSVR_PERCEPTION_SHM_SUFFIX suffix) opened read-only only when the option is
// on, retried once per second, seqlock read (3 tries) at each top-level pass
// boundary, new records into a 16-entry ring. One latch per frame at view 0's
// cockpit upload, used by all views and passes: (1) all candidates (records
// newer than the previous latch, the newest and the 3 a lag can pick) agree
// within 0.05 mm: the newest; (2) the FOV fingerprint: view 0's FOV from this upload's gProj
// against a GazeOut ring, decisive only (pupil shift on); (3) the learned lag
// L (0..2 records behind the newest); when the records around L differ by
// more than 2 mm in h (a scale step), view 0 gets the smallest of them and
// views 1-3 the record |C1 - C0| verifies (Matcher::Latch explains the
// trade-off). Verification at view 1's upload: the
// measured |C1 - C0| / k against each lag's record plus a learned bias; a lag
// better by 0.3 mm for 3 frames of a changing scale is adopted; > 3 mm at every
// lag for 10 frames latches pairFault (h = 0) until 60 frames agree again.
// Latches without a new record (DCS locates the next frame on another thread,
// so its record sometimes lands before this frame's latch: that latch sees
// two, the next none; live 2026-10-13: 143 such pairs in 13531 frames, each
// had gone "dry", h 0 for the whole frame: the cockpit, HUD and MFD jumped by
// h for one frame about once a second): the record / latch phase (Matcher::
// ahead) names the frame's own record; a latch with none is served from the
// ring for up to kCarryMax latches beyond the lag.
// Fallbacks (h = 0, the tail frame still runs): no block, stale (no new
// record for 30 frames, or none for more than lag + kCarryMax latches: dry),
// enabled/applied clear, scale within 1e-3 of 1,
// h < 0.05 mm, h > 40 mm, pairFault, k outside [0.95, 1.05], axis sign wrong,
// self-check rate. Whole frame unpatched: foreign table hooks at the latch
// (gpu_pass_timing / gpu_dedup / D3D meter; configured at load: refused),
// view 0's cockpit pass not handled, a second sm 4 pass in a view or more than
// four; a frame that patched some views and failed a later one forces the
// next frame off; so does a forward cockpit pass of a moved view that was not
// armed, lost its arm or forwarded a cPerView upload unpatched (also counted
// with the self-check rate). Such an off frame (offNext, offMulti, offView0;
// not foreign hooks or a refuted gPrevFrameViewProj) still sends the gPrev
// tail (Dw 0, Dp from the store) for each view whose previous frame was
// moved, so DLSS's motion vectors match its history (TailOff). SEH anywhere
// (or a fixation depth fault): off for this load; a pass of ours open at the
// fault is still closed (restore, arm).
// [Perception] CockpitTrueIpd=2 (observe): everything above runs and is
// logged, nothing is modified. CockpitTrueIpdLog=N: a per-pass trace for N
// frames (view, pass, sm, tag, uploads of a known cPerView, Dw, restores) also
// of every pass whose name contains "Cockpit". CockpitTrueIpdPrevLog=N: for N
// frames (at most 150), per HMD view's first cockpit upload, "pv <frame> v<t>"
// lines: gViewProj, gPrevFrameViewProj, gProj (with the jitter), gOrigin /
// gCameraPos / gViewInv row 3, the stored gViewProj of the same view in the
// previous frame (DCS's and the one sent), Y = prevVP^-1 * PVP (a clip-space
// relation: jitter shows in Y[3][0..1]) and X = PVP * prevVP^-1 (a world
// relation: a rebase shows as X row 3), the centre offset d_t and the
// verdict. CockpitTrueIpdTestShiftMm:
// shift the cockpit passes by that many mm per eye without the layer
// (ignored while BoostOut reports a real boost).
// Phase 2 (CockpitTrueIpdLighting=1, default 1 since R107 as shipped, R31 3.7): during a patched
// HMD view's GBufferLightingPass (in-pass arm: OM / viewport / upload and the
// draw entries) the pass's cPerView upload goes to the GPU at the true eye
// (restored at the pass end), and a non-indexed full-screen Draw(3|4, 0)
// whose PS b7 is a known cPerView buffer, which reads the cockpit pass's
// depth texture at a PS SRV, and whose RTV matches that texture's size, is
// drawn twice through a read-only DSV on it: stencil NOT_EQUAL 0x28 (mask
// 0x38) with a private b7 holding DCS's bytes (world pixels, DCS's camera),
// then EQUAL with the bound b7 (cockpit pixels, the true eye). DSV,
// depth-stencil state and ref, VS/PS b7 are put back exactly (also after a
// fault inside: SplitCap). MSAA depth, a bound state that already uses
// stencil or writes depth, compute and other draws: drawn once with the
// true eye's b7 (the cockpit right, the world from the true eye: ~13 mm).
// The rest of this paragraph is history (2026-10-13), kept for the record:
// a lighting draw that went past the draw hook (d3d11 toggles the draw slots
// after a Flush / ExecuteCommandList; live 2026-10-13: ~0.3 % of the patched
// views, one shadow "flash" per second) left that view's cockpit lit from
// the boosted eye for one frame while its G-buffer was at the true eye. The
// upload hooks re-arm the draw entries too (the binder's cPerView upload is
// the last call before the draw). A switch can still come later (inside one
// of the effect's state calls, which are not hooked). Such an arm is
// repaired once the pass is learned as one full-screen Draw (16 arms with
// exactly one draw, split; never more than one):
//  - at the frame-buffer change: DCS pops the pass's frame buffer (back to
//    its 816x804 default) inside the pass, before the pass-end callback, so
//    the old pass-end repair always found the wrong render target bound
//    (live 2026-10-13: repaired 0 of 46). The OM hooks (armed for the pass)
//    see that call before it is forwarded: no draw seen yet and the lighting
//    frame buffer recorded at its bind still bound = the whole draw state is
//    still the lighting draw's: the repair runs there;
//  - else at the pass end with the recorded frame buffer and viewport bound
//    again for the repair (the OM hooks lost too), then DCS's put back.
// The repair: blending off on every bound target: draw 2 alone (cockpit
// pixels, private b7) over DCS's draw gives the split's image. Additive
// blending (ONE / ONE / ADD per channel group, others ONE / ZERO) on float
// targets: first DCS's contribution taken out again on the cockpit pixels
// (DCS's b7, the same blend with REV_SUBTRACT), then draw 2 with DCS's blend.
// Any other blending, or the checks of the split: not repaired, counted by
// reason. Neither repair ever succeeded live (DCS unbinds the draw's SRVs
// before both points); with the b7 at the true eye such a draw lights the
// cockpit right by itself, and the repairs are gone. Every view-frame whose
// G-buffer moved with Dw != 0 but whose cockpit was lit from the boosted eye
// is counted with its reason (lightMiss).
// R128 dormant mode ([Perception] CockpitIpdDormant, default 1; 0 = the full
// work in every frame, as before; design: docs/research R128_ipd_dormant.md).
// A frame's h is fixed at its latch (view 0's first cockpit G-buffer upload,
// before any of the frame's work that depends on it: the G-buffer passes of
// views 1-3, lighting, forward, ownship, overlay passes and replays all come
// later). A frame is dormant when, at its latch: CockpitTrueIpd=1, the frame
// is not off, h is 0 and not ambiguous (VerifyFrame cannot change it), no view
// was moved in the previous frame (no gPrev tail) and no trace or dump runs.
// Such a frame patches nothing in today's code either; what it skips is only
// work whose result nothing uses at h 0: the forward / ownship / lighting /
// overlay pass-begin name checks (they cannot arm at h 0; the learner's
// overlay arm, one frame in four, still runs), the stencil cross-check and
// the depth-texture pick at a G-buffer end, the upload hook's body for an
// upload outside any class of ours, and the cpu overlay path's sample setup
// for a replay whose pass the learner did not arm (computed from the saved
// bytes if a sample is taken). Everything that carries state into later
// frames runs as before: BoostOut / GazeOut polls, the latch and view 1's
// verification (lag, k, eye axis, measured separation), the gPrev captures and
// store, LearnBound, the helmet sides, the ownship lock step, the overlay
// learner (records seen, samples in its frames), the replay latch, the stereo
// ack, the symbology export's record types through the render point. So the
// first frame whose latch has h != 0 runs the full work with the same state
// as without the mode: bit-identical output in every frame (r128_test.h).
// One eligible frame in 32 (a frame-number hash) still runs the full work: the
// cost line compares the two kinds for its saved-time estimate.
// Included from fixation_depth.h inside namespace fixdepth (after State, the
// shared-memory globals and far_depth.h).
#pragma once
#include "cost_timing.h"  // [Log] CostTiming

namespace ckipd {

namespace psh = ::dcsvr_perception;

#include "cockpit_ipd/config.inc"  // Configuration (config thread writes, render thread reads)
#include "cockpit_ipd/patch_math.inc"  // cPerView's layout and patch, the eye axis: maths, and the log line for a view left alone
#include "cockpit_ipd/pairing.inc"  // The layer's records paired with the frame DCS renders (pure)
#include "cockpit_ipd/eye_line.inc"  // The line between the eyes as the layer sends it, and the record it belongs to (pure)
#include "cockpit_ipd/shared.inc"  // Shared memory: BoostOut, the gaze ring, the StereoAck block; the statistics
#include "cockpit_ipd/state.inc"  // The render thread's state, what an upload buffer holds and how it is put back
#include "cockpit_ipd/frame.inc"  // A frame's camera latched and checked, the previous frame's matrices
#include "cockpit_ipd/uploads.inc"  // DCS's constant uploads: world-view-projections found and patched, the overlay effect's, the hook's decision
#include "cockpit_ipd/helmet.inc"  // The G-buffer observer's slots; helmet models anchored to one eye
#include "cockpit_ipd/ownship.inc"  // The own aircraft's exterior model at the true eye ([Perception] CockpitTrueIpdOwnship)
#include "cockpit_ipd/gbuffer.inc"  // The G-buffer pass: begin, end, the world item traces
#include "cockpit_ipd/passes.inc"  // The other passes: transparent and overlay, the acknowledgement, the frame's end
#include "cockpit_ipd/split_light.inc"  // Phase 2: lighting split at the cockpit's stencil
#include "cockpit_ipd/frame_dump.inc"  // [Perception] CockpitTrueIpdFrameDump: consecutive frames written to disk (developer)
#include "cockpit_ipd/control.inc"  // Dormant mode; config thread: Configure, Start, Stop, statistics lines
}  // namespace ckipd
