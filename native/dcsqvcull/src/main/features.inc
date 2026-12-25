// Update-robust wave 0: the resolver's write path is the loader registry's HookSlot; slots read through SlotOriginal.
static const bool g_resolveWired = (resolve::ledger::g_hookSlot = &HookSlot, resolve::g_slotRead = &SlotOriginal, true);
#include "d3d_proxy.h"  // R146: DCS's D3D11 objects behind a device proxy (ReShade): detection, one log line
#include "shadow_tight.h"
#include "alloc_slab.h"
#include "slot_resolve.h"  // S7c: developer counters' vtable slots found and written through the resolver
#include "tex_bind.h"
#include "part_weights.h"
#include "terrain_count.h"
#include "binder_count.h"
#include "inst_count.h"
#include "gb_count.h"
#include "shadow_tex.h"
#include "shadow_inst.h"
#include "shadow_batch.h"
#include "gb_batch.h"
#include "fx_apply_count.h"
#include "pacer.h"
#include "pose_sweep.h"
#include "edtime.h"
#include "srv_span_count.h"
#include "join_tail_count.h"
#include "shadow_rec_count.h"
#include "split_filter.h"
#include "srv_tail_trim.h"
#include "fx_skip.h"  // A3: FX pass Apply repeat counter and lean Apply ([D3D] FxApplySkip, default 0)
#include "terrain_census.h"  // terrain recorder feasibility: binder / FX write / draw census ([TerrainCensus] On, measure only, default 0)
#include "terrain_rec.h"  // terrain shadow recorder, step 1a: observe mode ([TerrainRec] Observe, measure only, default 0)
#include "pass_flush.h"
#include "clip_watch.h"  // E1: DCS's ground texture arrays and their writes since creation ([D3D] TerrainTilesWatch, counts only, default 0)
#include "zero_tiles.h"  // GPU map: what large resources really hold (gap_plan.txt lines "zero" and "hdr", [GapDev] Enable only)
#include "gap_ablate.h"  // GPU map ([GapDev] Enable, development only, default 0): pass-level draw classes and their ablation
#include "shadow_rec.h"
#include "gb_rec_count.h"
#include "gb_rec.h"
#include "fwd_rec_count.h"
#include "fwd_split.h"  // A5: forward pass split glass/terrain/flat/models/other per view ([Suite] ForwardSplit, default 0)
#include "gpu_pass_timing.h"
#include "gap_attrib.h"  // GPU map: between-pass gap attribution ([Suite] GapAttrib, measure only, default 0)
#include "part_status.h"  // the "<part> status:" line the Engine page reads (chain fast, shader fast, early shaders, water skip)
#include "w1_water.h"  // W1 ([Water] SkipHiddenWater, default 0): water mask / refraction / water passes only for views with water
#include "pass_kind.h"  // DCS's render passes by kind, the boundary probe
#include "periph_lod.h"
#include "cascade_cache.h"  // R33: far shadow cascade static depth cache ([Shadows] CascadeCache, prototype)
#include "chain_fast.h"  // R34: shorter terrain/forest culling chains ([D3D] ChainFast, default 7)
#include "shader_fast.h"  // R36: wider grids for two single-SM kernels ([D3D] ShaderFast, default 0)
#include "chain_derive.h"  // audit A2/B4: focus chain = filtered periphery chain? ([Suite] ChainDeriveCensus, measure only, default 0)
#include "dlss_views.h"  // R122: per-view DLSS preset ([DLSS] PeripheryPreset / FocusPreset / IgnoreDriverPreset, default 0)
#include "night_tone.h"   // R37: opt-in night darkening through DCS's tone mapper ([Night] NightTone, default 0)
#include "run_threads.h"
#include "d3d11_submit_xr.h"  // r10: the submission thread's OpenXR section wrapper state; our OpenXR hooks chain behind it (HookXr)
#include "frame_start.h"
#include "frame_heap.h"
#include "big_pages.h"
#include "par_upload.h"
#include "du_count.h"
#include "direct_upload.h"
#include "motion_probes.h"
#include "motion.h"
#include "view_profile.h"
#include "vram_count.h"
#include "prefetch_fix.h"
#include "perception_device.h"  // [General] PerceptionOnly: DCS's D3D11 context without the engine modules
#include "fixation_depth.h"  // Depth boost: fixation depth publisher ([Perception] FixationDepth)
#include "cube_overlap.h"  // [D3D] CubeOverlap (default 0, live): the cockpit cube filter's passes without the waits between them
#include "late_run.h"  // [D3D] LateDrawRuns (default 0, live): repeated state left out in DCS's transparent passes; HUD / display cost line
#include "altitude_export.h"  // Depth boost's low-altitude gate: the Lua hook's height above the ground ([Perception] AltitudeExport)
#include "water_merge.h"  // F9 ([Water] MergeWaterSample / FrustumLogEvery, [Log] LogicWait; default 0): water sample merge, its instrument, DCS's logic wait
#include "perf_mon.h"  // R30: env/perf/features/warmup/toggle/vram lines and the governor's driver
#include "thread_place.h"  // R39: [Threads] Census (default off) / WorkerPlacement (R44: default 2, selective)
#include "frame_timeline.h"  // R52: [Perf] FrameTimeline / PoseProbe / EventLog (measure only, default 0)
#include "focus_twin.h"  // R123: [Model] FocusTwin (opt-in, default 0): focus terrain patches replayed from the periphery
#include "vrs_probe.h"  // R139: [Suite] VrsProbe (measure only, default 0): NvAPI variable rate shading A/B probe
#include "measure_kit.h"  // Perf audit 2026-11-10: pass timeline, chain census, GPU bundle (measure only, default 0)
#include "periph_census.h"  // Perf audit B6: periphery instance census ([Suite] PeriphCensus, measure only, default 0)
#include "asub_grid.h"  // "Faster object culling": addsubobjects with a GPU-sized grid ([ChainFast] AsubGpuGrid; the app writes 1 on, 0 off; module default 0)
#include "three_views.h"  // 0.7 three views ([Views] ThreeViews, default 0): right periphery = strip + cockpit, Quad Views fills the rest
#include "rt_measure.h"  // rt-audit 2026-12-05 measurement round ([RtMeasure] keys; measure only, developer ini, default 0)
#include "vb_spread.h"  // billboard VB spread, "Faster distant trees" ([D3D] BillboardVbSpread; the app writes 256 on, 0 off; module default 0)
#include "view_fix.h"  // what the periphery draws differently from the focus: the view tracker, the lamps ([Views] LampLight, default 0)
#include "early_shaders.h"  // 0.7: shaders DCS creates before load: identity by output, SSAO water skip, census ([D3D] EarlyShaders / [Suite] EarlyShaderCensus, default 0)
#include "star_size_build.h"  // [Color] StarSize (default 0, live): the stars' shader compiled and DCS's identified; star_size.h
#include "vb_pin.h"  // billboard VB pinned at creation ([D3D] BillboardPinAtCreation; default 0: nothing installed; 1 pin, 2 observe)
#include "clip_watch_hook.h"  // its CreateTexture2D hook and its place in the write watch
#include "gap_run.h"  // GPU map: the plan runner of gap_ablate.h (gap_plan.txt next to the dev ini, [GapDev] Enable only)
#include "shcat_capture.h"  // f7 [Diag] ShaderCatalog (measure only, default 0): every shader DCS creates, written once
#include "small_exact.h"  // small exact levers' A/B: [D3D] SmallExactOff / SmallExactLogSec / SmallExactBlock (measure only, default 0)
#include "small_rt2.h"  // small RT 2's scope line: [D3D] SmallRt2Timing (measure only, default 0) with SmallExactLogSec / Block
#include "dxbc_container.h"  // DXBC containers read and built, their checksum
#include "per_eye_pass.h"  // One geometry pass per eye, stage 0 (PER_EYE_PASS_DESIGN.md): pure parts, [Suite] PerEyePassCensus (default 0)
#include "bb_pack.h"  // billboard packing, "Packed distant trees", on vb_spread.h's hook ([D3D] BillboardPack; the app writes 16 on, 0 off; module default 0; uses pep)
#include "per_eye_live.h"  // ... stage 2: live captures C2 / C4 / C5 / C7 ([Suite] PerEyeC2 / C4 / C5 / C7 seconds, measure only, default 0)
#include "audio_voice.h"   // binaural audio ([Audio] Binaural, default 0): ed_sound structures, mono gain rule, VoiceMeta
#include "audio_render.h"  // binaural audio: the output rule inside ed_sound's mix, re-pan fallback, budget, events
#include "audio_sim.h"     // binaural audio: voice ownership and the tag (simulation thread)
#include "audio_hooks.h"   // binaural audio: ed_sound's call sites found, validated and patched
#include "audio_config.h"  // binaural audio: the [Audio] keys
#include "diag_kit.h"        // Fable audit G3 / G8b ([Diag] BlackBox / FrameMarks, measure only): pass classifier, black box, frame marks
#include "terrain_slots.h"   // the one hook on DCS's terrain item slots: [D3D] TerrainPrefetch (default 0), its span timer, one observer
#include "terrain_items.h"   // Fable audit B1 ([Diag] TerrainItems, measure only, default 0): terrain item cost per class and view, empty items
#include "vert_slot.h"       // the one hook on the third class of terrain items (VertInstancer2)
#include "vert_items.h"      // [Diag] VertItems (measure only, default 0): its items, how many are empty, what a call costs
#include "terrain_own.h"     // [OwnCensus] On (measure only, default 0): could our own code draw the terrain items from kept records (Q64)
#include "terrain_hold.h"  // [TerrainHold] On (measure only, default 0): what share of the later views' terrain commands repeats an earlier view's of the same frame
#include "empty_item_skip.h"  // [RtMeasure] EmptyItemsSkip (measure only, default 0): what leaving out the proven empty terrain items saves
#include "empty_item_lever.h"  // [D3D] EmptyItemSkip (default 0, live): the same, as a lever that makes its own list
#include "terrain_hold_ride.h"  // [TerrainHold] WithSkip (measure only, default 0): the terrain census beside that lever, of the items it leaves to DCS
#include "compute_cull_observe.h"  // compute cull of the periphery terrain, step one: the observer ([D3D] ComputeCull=1, measure only, default 0)
#include "sps_terrain.h"  // stereo terrain, stage 1: a timing-only prototype, the right eye is WRONG while it runs ([D3D] StereoTerrain, default 0)
#include "cb_share_count.h"  // [Suite] CbShareCount (measure only, default 0): same-frame repeats and price of DCS's constant uploads (Q62)
#include "tree_cull_observe.h"  // compute cull of the distant trees: the observer ([D3D] TreeCull=1, measure only, default 0)
#include "tree_cull.h"  // ... and the lever ([D3D] TreeCull=2 or 3, default 0)
#include "compute_cull_lever.h"  // compute cull of the periphery terrain: the lever ([D3D] ComputeCull=2 or 3, default 0)
#include "terrain_phases.h"  // Fable audit G6 ([Diag] TerrainPhases, measure only, default 0): DCS's own terrain update phase timers
#include "raw_model_time.h"  // frame contract revision 2: DCS's raw model time ([Contract] RawModelTime, Visualizer's stored sample or World.dll's export)
#include "contract_frame.h"  // frame contract ([Contract] Enable, passive): views, passes, content time, HUD range, events
#include "d3d11_submit_wire.h"  // f7 [D3D] SubmitThread (default 0, prototype): d3d11 submission thread wiring
