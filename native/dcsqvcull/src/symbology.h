// R95: the HUD symbology emission export ([Perception] SymbologyExport=0 default, SymbologyAlpha=1; contract
// dcsvr_symbology.h, Local\DcsVrSymbology_v1; design docs/research/R89_hud_layer_fg.md §6, R94_hud_trace.md; the
// writer: docs/research/R95_symbology_export.md). A companion of the cockpit mask (the same seq, slot index, fence,
// generation, held set; its block and heartbeat in symbology_block.h).
//
// Per HMD view v (0..3), on DCS's render thread:
//  1. OverlayHDRPass begin (PassBegin): the view's capacity WINDOW is chosen on the CPU, before anything is drawn:
//     the collimated symbology's learnt direction rectangle in the tracking (cockpit) space (azimuth / elevation of
//     the HUD's field), projected with this frame's located pose and FOV (cockpit_time.h's xrLocateViews ring: the
//     record with the smallest displayTime after the last committed one), united with the helmet symbology's learnt
//     view-pixel extent; a margin of 10 % + 4 px (+ what symbols at the window edge added); larger than the capacity
//     (periphery 512, focus 1024) -> overflow (present 0). Nothing learnt yet, symbols at the window edge last time,
//     or every 64 frames: a SCAN of the whole view (8 x 8-tile signatures) learns where the symbology is.
//  2. The cockpit record replay (ovl_cpu.h's render point, record byte +0xc9 = DCS's indicator type, before DCS draws
//     the record): at most 3 contiguous type runs per view (R94). A COLLIMATOR (1) or HELMET (2) run's start copies the
//     window of DCS's HDR target (RunStart: `pre`); its end (the next type, the replay end) adds what the run changed
//     to the fp32 accumulator (RunEnd, one dispatch): acc = sum over the 1 / 2 runs of (HDR after - HDR before), and
//     writes the class atlas (1 / 2 where the run changed the texel, else 0), the per-type bounding boxes, the changed
//     texels at the window's inner edges and the coverage-alpha check into the statistics buffer. COMMON (0) runs
//     (MFD / DED quads) are never accumulated: they stay in both tone-map evaluations and cancel exactly.
//  3. ToneMappingPass's draw (color_pass.h, the draw we own: [Color] Mode 1 / 2, or the stock replica psFxStock in
//     Mode 0): the same pixel shader evaluates the tone map twice per window texel with acc != 0: on the HDR as DCS
//     tone-maps it (post, what it returns: DCS's bytes F) and on post - acc (C); it writes E = dec(q8(T(post))) -
//     dec(q8(T(post - acc))) (sRGB-decoded linear light, the swapchain's bytes) and the coverage alpha into the
//     emission atlas (a PS UAV). Glare, night-vision low-pass and GazeDof's gather read the same auxiliaries in both
//     evaluations (they are computed from post), so dec(F) - E == dec(C) holds to the byte for every mode.
//  4. The xrEndFrame commit (Commit, before the mask header): the slot (seq = maskSeq), the views' windows and flags,
//     the per-eye focus layout from the submitted (or the pupil shift layer's original) FOVs, Quad Views' settings.
//  5. The frame end (FrameEnd): the statistics copied to a staging ring and read back >= 2 frames later (never waiting)
//     to learn the rectangle / extent, the alpha validity per view and the margin.
// Cost (R95 doc §6): copies and dispatches over the windows only; the second evaluation only where acc != 0.
// R97 (docs/research/R97_symbology_fixes.md, after R96's live run): the field projected with view-frustum clipping and
// learnt from the GPU's tracking-space angles of the type 1 groups; the helmet's extent decays (6 x 32 frames); the
// HUD-only fallback (present, overflow clear; the helmet stays in the image) when the union overflows; alpha_valid only
// from complete still read-backs, on after 256 valid ones, latched off for the generation at the first invalid one
// (opaque cores required); timestamps on every 8th frame, constants written on change, the window / learning cached,
// the finalize gated by the class atlas, atomics test-and-max; the cost breakdown line; [Dev] SymbologyPublishAlways.
// R101 (docs/research/R101_symbology_window_decay.md, after R100 �5.2: the F-16's focus views overflowed from the first
// roll weave on, for the rest of the session): the collimated field ages (each side the extreme of its recent
// observations, aged only by frames that could see it); a recent-field fallback with a margin clamped to the capacity
// when even the long field's HUD alone overflows; faster scans in the fallback and in overflow.
// Late helmets (2026-12-20): an aircraft may declare its helmet display with purposes GENERAL_AFTER_POSTEFFECTS /
// HUD_ONLY_VIEW_AFTER_POSTEFFECTS (the A-10C II's HMCS, the OH-58D's ODA): DCS then draws it in OverlayLDRPass, after
// the tone map, into an 8-bit target. Its HELMET (2) runs there are taken too: the run's start copies the window of
// that target, the end writes E += dec(bytes after) - dec(bytes before) and class 2 into the same atlas rectangle (the
// first such run of a view whose tone map left no E clears the rectangle first). No tone map is involved, so
// dec(F) - E == dec(C) holds to the byte as above. The window is the view's one window of the frame, chosen at its
// OverlayHDRPass (or at the OverlayLDRPass when it had none); the helmet's extent is learnt by the same scans. COLLIMATOR
// and COMMON records of that pass stay in the image. The VR menus of a crew member are HELMET indicators in DCS's files too
// (AH-64D George, Mi-24P Petrovich's wheel, the F-14's LANTIRN panel): taken as the symbols are, in every view DCS draws
// them in, beside the IHADSS of the OverlayHDRPass. The contract's emission_flags::ldr_overlay stays unset (readers do not
// need it: E and the class mean the same). E.a is 0 there, and counted as no coverage alpha.
// Scene overlays (GitHub #79): a HELMET indicator need not be symbols. The tinted visor of the F-4E, F-14, OH-58D, JF-17,
// F-15E and M-2000C, the helmet glass of the C-101, Mirage F1 and F-104 and the SA342's sunglasses are full-view quads of
// that type. Their E is the scene's own light times -(1 - k): taken out and put back head-locked it leaves a ghost of the
// scene in the generated frames, up to the window's edge. Such an element belongs to the scene and stays in the image
// (SceneVeil below): found by what it does to the picture, never by the aircraft.
// Included from cockpit_mask.h inside namespace fixdepth::cmask (after cockpit_overlay.h: covl::RunOv).
#pragma once
#include "cost_timing.h"  // [Log] CostTiming

namespace sym {

constexpr int kViews = 4;
constexpr uint32_t kTile = 8;          // scan tile (output px)
constexpr uint32_t kScanTiles = 1024;  // the scan signature texture: at most 1024 x 1024 tiles (views up to 8192 px)
constexpr uint32_t kMaxWide = 4096;    // the widest whole-view window (the atlas grows with it)
// A focus view wider than that (Pimax's own Quad Views on a Crystal Super: 4556 x 4500 px, round 20261226-0823) gets a
// window of this side instead of the standard one, always whole and around the symbols, wherever the gaze puts them in the
// view (HelmetPlaced): the AH-64D's cover about 1210 x 1290 px there. About 0.27 GB of video memory; a whole view of that
// size would take 1.2 GB.
constexpr uint32_t kWideCut = 2048;
// A view the scans cover. Without Quad Views an eye is one large view: 5424 x 5356 px on a Crystal Super (flight
// 2026-12-20 18:35: the old limit of 4096 px left Sharp HUD and Helmet symbols without a target there).
constexpr bool ViewFits(uint32_t w, uint32_t h) { return w && h && w <= kScanTiles * kTile && h <= kScanTiles * kTile; }
constexpr int kStatU = 32;             // statistics words per view
constexpr int kRing = 4;               // statistics / timing frames in flight
constexpr int kVeilSlots = 8;          // elements judged in one frame
constexpr int kVeilU = 3;              // statistics words per slot: tinted tiles, their columns (a bit each), other changed tiles
constexpr int kStatVeil = kViews * kStatU;                    // the slots' first word, after the views'
constexpr int kStatAll = kStatVeil + kVeilSlots * kVeilU;
// Tests only (never set by the module): the poll below waits for each older frame's statistics copy instead of
// skipping one not ready, so the learning sees every frame one frame late whatever the GPU's pace (WARP under CPU load
// lagged several frames and the pipeline tests' "learnt after N frames" checks failed, GitHub #31).
std::atomic<bool> g_waitReadbacks{false};
constexpr int kTsOps = 24;             // timestamped GPU operations per frame
constexpr uint64_t kScanEvery = 64;    // frames between a view's periodic scans
constexpr uint64_t kScanRetry = 4;     // frames between scans while nothing is learnt
// #64 R2 #1: scans that keep finding nothing back off (4, 8, 16, 32, then every 64 frames): records of a type that
// draw nothing in DCS's HDR target (an F-16 HMCS switched off, a HUD drawn in another pass) no longer cost two
// full-view scans every 4 frames for the whole flight. A symbol that appears is found within 64 frames.
constexpr int kScanBackoffMax = 4;
inline uint64_t ScanRetryEvery(int emptyScans) {
  return kScanRetry << std::min(std::max(emptyScans, 0), kScanBackoffMax);
}
constexpr int kMaxExtra = 64;          // px: the most symbols at the window edge add to the margin
// R97: the helmet's view-pixel extent decays: the union of its observations in the last kHelBuckets buckets of
// kHelBucket frames (6 x 32 = 192 frames, ~4 s at 45 fps; at least two of the view's 64-frame scans). R95 kept a union
// until 900 frames unseen, which grew under head turns (the JHMCS's world-referenced cues) and never shrank.
constexpr uint64_t kHelBucket = 32;
constexpr int kHelBuckets = 6;
// R97: the HUD-only fallback (the helmet left out of E and the class plane, so the window needs only the collimated
// field) starts at the first frame the union overflows and the HUD alone fits; it ends after kHelmetBack frames in a
// row in which the union fits.
constexpr int kHelmetBack = 45;
// R101: the collimated field ages. R97 kept it as a union for the session. The HUD's frame is fixed in the cockpit, but
// what it draws is not: the horizon line and the pitch ladder rotate against the cockpit with the bank, so a banked
// frame lights parts of the HUD a level frame leaves dark, and a weave (left and right bank in turn) adds both sides:
// the union grew past the focus capacity and stayed there (R100: v3 818 -> 1014 px within 0.25 s at 25-31 deg of bank,
// overflow from the next peak to the end of the session, wings level or not). The HUD's footprint does not roll in the
// view (the head and the HUD are both fixed in the tracking space); its content does, so no roll-invariant form helps:
// a disc around the rotating symbols is larger than any box of them. Each side of the field (azimuth min / max,
// elevation min / max) is instead the extreme of its observations in a ring of buckets:
//  - LONG (the window's field, as R97's: it grows at once): kColBuckets buckets of kColBucket frames (~8.5 s: longer
//    than R100's 8 s weave period, so a symbol that comes back once a cycle stays in the window);
//  - RECENT (used only when even the long field's HUD alone overflows): kRecBuckets of kRecBucket frames (~0.7 s).
// A frame moves a side's ring to a new bucket only when it could see that side: the side's visible part (its outline
// samples inside the view) inside the rectangle the frame observed (the window for the accumulation, the view for a
// scan), and at least one sample visible. A HUD out of view, behind the window's edge or outside a view's frustum keeps
// its field (no shrinking from what was not looked at: R97's yaw replay keeps 0 misses).
constexpr uint64_t kColBucket = 32;
constexpr int kColBuckets = 12;
constexpr uint64_t kRecBucket = 8;
constexpr int kRecBuckets = 4;
// R101: the recent-field fallback starts at the first frame the long field overflows even with the HUD alone while the
// recent field fits (the helmet left out, as R97's HUD-only); it ends after kRecentBack frames in a row in which the long
// field's HUD fits. Its window's margin shrinks to fit the capacity, down to kMinMargin px; the rest of the capacity
// covers as much of the long field as fits. A view in the fallback or in overflow scans every kScanFallback frames
// (the long field ages from the scans: its sides are outside the fallback's window).
constexpr int kRecentBack = 45;
constexpr uint64_t kScanFallback = 8;
constexpr int kMinMargin = 4;
// Statistics words of a view (all InterlockedMax / Add on zero-cleared words; a box's minimum is stored as ~x).
// R97: kStAlphaCore counts the type 1 / 2 texels whose added alpha is >= 0.75 (an opaque core: a coverage alpha has
// them); kStAng1 / kStScanAng1: the tracking-space azimuth / elevation box (EncAng) of the type 1 run's changed texels /
// of the changed tiles of a type 1 scan (the collimated field is learnt from them, not from the pixel box).
enum : int {
  kStBox1 = 0, kStBox2 = 4, kStEdge = 8, kStChanged = 9, kStAlphaBad = 10, kStAlphaCore = 11, kStScan1 = 12,
  kStScan2 = 16, kStAng1 = 20, kStScanAng1 = 24
};
// The pixel shader's slots (color_pass.h binds them around the tone-map draw).
constexpr UINT kPsCbSlot = 10, kPsSrvSlot = 25, kPsUavSlot = 1;

std::atomic<uint32_t> g_capPeri{csy::default_capacity_periphery}, g_capFocus{csy::default_capacity_focus};  // tests
std::atomic<uint32_t> g_resetGen{0};  // mission events (main.cpp): the learnt fields belong to the previous aircraft
inline void NoteMissionEvent() { g_resetGen.fetch_add(1, std::memory_order_acq_rel); }

#include "symbology/helmet_control.inc"  // Config thread: the handshake with OFXR's layer about the helmet symbols (TickHelmet)
#include "symbology/windows.inc"  // Maths, tested offline: directions, the learned field, a view's window, its statistics
#include "symbology/shaders.inc"  // The accumulation, scan and veil compute shaders and their objects
#include "symbology/state.inc"  // The render thread's state, bound state kept and put back, GPU timestamps
#include "symbology/frame.inc"  // The frame: runs of symbology replayed into our target, the second tone map's inputs
#include "symbology/commit.inc"  // Learning from a read-back frame, the frame's end, the commit
#include "symbology/config.inc"  // Config thread: Quad Views' settings, the focus layout, statistics text
}  // namespace sym
