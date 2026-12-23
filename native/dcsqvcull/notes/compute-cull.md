# Compute cull of the periphery terrain: design

**Parked 2026-12-16**: the observer costs about 0.040 ms in DCS (limit 0.032). Reopen only for dense scenes limited by the GPU,
offline first: skip draws under 1,024 triangles by index count (half; estimate 0.027).
**2026-12-21**: the skip is built ([below](#small-draw-skip-2026-12-21-devccull-078-on-078--dcs-2934)); it saves less than the 0.027 estimate assumed (that took all four calls of a small draw away; the skip removes only part of the draw's note). Expected 0.033-0.034: a GPU bench decides whether it flies.

[Reviewed by Codex](#review). The lever is [built and wired](#the-lever-live-2026-12-21-devcompute-cull-lever), default off, never flown. Bench:
`tools/compute_cull_bench`, [ledger](../../../docs/MEASUREMENTS.md#w-9-compute-cull-in-the-periphery-a7).

## What the recorded frames say

- A view has up to three G-buffer executions (cockpit, world, rest). In the world's, **the recorder's
  command lists, or DCS's model draws, come before the surface** (missed until the 12-15 smoke).
- 136-147 draws, 3-5 others between. Each surface shader has its own b0; only its bytes, t0/t1 and the index buffer change. A patch has the same bytes in both eyes and frames.
- Index buffers are IMMUTABLE. Vertex buffers are DEFAULT; unwritten in eight frames.

## Shape

At the first surface draw of a view the cull runs for the patches **expected**: drawn in this view last frame, or
in the other eye this frame. A DCS draw equal to an expected one becomes `DrawIndexedInstancedIndirect` with our index
buffer, in place. The rest stays DCS's.

**DCS's index buffer bind is held back** while ours is bound, put back before any other draw
(instanced and indirect too) and at the end. Bench, cold caches: +0.019-0.025 ms.

## Recognising the draws

Window: around DCS's GBufferPass. No terrain function is touched. Noted: UpdateSubresource, VSSetShaderResources, IASetIndexBuffer, DrawIndexed. Some
entries belong to the billboard spread (two setters) and fixation depth (uploads). So:

- an entry holding d3d11's own code is taken for the window;
- an entry of those owners stays, and the owner calls our note;
- anything else, or the submit thread: stock.
- d3d11 rewrites two when it submits work: put back after each call; a draw whose upload may be missed is stock.
  TreeCull's own calls can be where it submits (WARP: 99 of 5,892 batches): the view's remaining terrain is then DCS's. Not
  measured on a graphics card (`all_levers_test.h`, quiet frames).

Behind the surface the window closes after 4 foreign DrawIndexed or 2 command lists, or at the pass end. Only executions that
had surface get one.

A surface draw: t0/t1 structured, stride 36; R32 indices at 0; count = whole immutable buffer; start, base 0; b0 of 176 bytes,
translation only. **Read live** at the run's first draw and after any other draw: triangle list, no HS/DS/GS, solid, not
conservative, one sample, viewport = whole target, the same b10/b11 (camera), unwritten. Anything else: stock.

**The lever must also** (Codex, 12-15): take the sample grid from the target (the bench shader has 624x616 fixed); hook the
setters of that state for the window, so that a change between two draws is seen before the draw (the observer only counts it, on
deep frames); watch Map and copies into b0, b10, b11 and both vertex buffers.

**Shader**: identified by output against our own build of DCS's source with a proven code hash (`early_shaders.h`). Anything
else, so any shader changed by ED, is stock.

## Exactness of the boxes

`--fuzz`: no hole in 39 million boxes. Patches with non-finite vertices, bad next indices or over 2^21 vertices stay stock.

## State for the next stock draw

Compute stage put back whole. Graphics: only the index buffer.

## Other levers

SRV trim: partial sets are merged. Three-view reuse: lists stay as recorded.

## Pool

Boxes are keyed by index buffer, both views and the next-LOD offset. Each object carries one destruction notice; if that
fails, no entry. No reference is held. Device or mission end: drop all.

Memory: 120-180 MB in dense scenes, hard cap 192 (the lever: 156 since 2026-12-22); unused patches go after 600 frames. Under 1.5 GB of free VRAM everything is released.

## Switches

`[D3D] ComputeCull`: 0 off, 1 observer, 2 the lever while the GPU limits, 3 always; live, but the lever knows only shaders made after the key was set. Kill switch, fault, failed creation, identity or verify:
stock for the session.

## Proof in DCS

At intervals, one view: targets and depth are copied at the first surface draw. Every draw of the window runs twice: stock
into DCS's targets, ours into the copies. Then all are compared bit for bit. Every other time both are stock.

## What can still kill it

The observer over its limit, or under 80 % of the main terrain shader's triangles (12-15: was all; the bench gain is the main one's). Then: a vertex buffer that changes, state that changes unseen, patches that stream
too fast, the whole lever over its limit.

## Price limit

Set 2026-12-15 **before any flight**, for the whole lever: at most **a fifth of its GPU gain in that scene, and never over 0.06 ms**. 0.06 is a fifth of dense F2's 0.31.

The observer alone: **0.032 ms** = 0.06 - 0.028, the bench's dearest upper bound for the rest. On the bench DCS's order with the
split filter decides. In flight a reading of 0.024-0.040 is undecided: once more, then the mean.

The lever acts only while
GPU minus render thread >= gain + price + 0.5 ms, and stops under 0.25 (as `trees_by_limit.h`; not built yet). Stopped or under
the floor: at most one window in 16 frames.

Low / central / high (12-16; wall, wall, worst run of the own clock): observer 0.016 / 0.020 / 0.029, rest 0.005 / 0.012 / 0.028,
**whole 0.021 / 0.032 / 0.057**.

- Dense F2 and F1 (limit 0.06): pass, even high.
- Ramp F2 (limit 0.033): low passes, central is at the limit. Ramp F1: loss.
- Floor: about 11.3 million triangles (0.285 ms, five times 0.057).

## Small-draw skip (2026-12-21, dev/ccull-078 on 0.7.8 / DCS 2.9.34)

The 12-16 smoke (run 20261216-1002, ramp) read 0.054 ms raw, about 0.040 after the clock's own cost, against 0.032. Half
the draws of a window are under 1,024 triangles (81 of 177, 0.4 % of the triangles); they are never pooled.

- `[D3D] ComputeCull` stays default 0. On normal frames a draw under 1,024 triangles is classed from the split filter's
  notes (vertex shader, b0) and the noted index buffer: the main run's (same shader and b0, R32 from 0, both views, an
  immutable index buffer of exactly that many indices) or not. Deep frames and the checked draw still read it whole.
- Exact: nothing is drawn differently either way. The window, its coverage, the shadow checks and the state reads are the
  same as without the skip in the WARP tests (`ccull small:` checks). Deep frames count where the skip would be wrong:
  `small_odd` (taken as the run's, but not), `small_miss` (the reverse); the checked draw compares the noted shader with
  d3d11 (`bad_vs`).
- A ClearState or a state swap since the last note (split filter `g_forgetGen`) asks d3d11 again. The observer refuses to
  start when the command-list probe is someone else's (GapAttrib, the VRS probe), and stands down if it is taken later.
- Cost (WARP, the calling thread; the parts at 2,000 x 20): a small draw's note 20.2 ns whole, 13.0 ns skipped; a large
  draw's 21.3 ns; the setter notes 1.3-3.4 ns; an empty clock pair on a timed frame 15.4 ns. The skip saves about 7 ns of
  the four calls of each small draw: about 1.2 µs a frame for both views. Expected in DCS: **0.035-0.039 ms** (0.040 less
  12 % if the cost goes with the work in the notes, less 0.001 if it goes with the calls). Over 0.032; most of 0.035-0.039
  is inside the undecided band.
- The DCS mix on WARP (77 large + 18 mutable + 81 small, split filter, 9 model draws and 12 lists first), own clock per timed
  frame, as flown / skip, in turns: 0.1134 / 0.0934, 0.1036 / 0.0735, 0.0917 / 0.0879 (20 timed frames each), 0.1408 / 0.1104
  (6), 0.1310 / 0.1338 (50). Ratio 0.71-1.02, median 0.82, mean 0.86: 0.040 x 0.82-0.86 = **0.033-0.034 ms** expected in DCS
  (0.028-0.041 over the five pairs). Over 0.032 at the centre, inside the undecided band.
- Gate before any flight (2026-12-21, before the bench): `tools/compute_cull_bench/run-observer-perf.ps1` on the PC's GPU.
  Fly only if its median skip / as-flown ratio over the cold and warm pairs is at most **0.75** (0.040 x 0.75 = 0.030, room
  for the band's noise). Otherwise parked again: the skip alone cannot reach 0.032.
- Rule: `specs/ccull_observer_20261221.json`, written before any flight. Every limit and assertion of
  `ccull_observer.json` unchanged; plus `fast_main` >= 1 and `small_odd` = 0 as preconditions (NO DATA otherwise),
  `bad_vs` = 0 (FAIL), `small_miss` and the skipped count as reports. `fly-r12-ccull.ps1 -Rule 20261221` (default).

What would bring it under 0.032 is not the draw note but the calls: four notes per draw, about 31 ns each in DCS. Not
noting the setters of small draws needs to know a draw is small before it is drawn; no exact way is known.

## The lever's core (2026-12-21, dev/compute-cull-lever)

`src/compute_cull.h`, `compute_cull_hlsl.h`, `test/compute_cull_test.h` (in `QV_CCULL_ONLY=1`).

What it does: `Build` makes packed indices and boxes of a patch on the GPU from DCS's own buffers at its draw and answers
frames later without waiting; `Cull` culls one view into indirect arguments and an index buffer; `DrawOne` replaces one draw.
b11 is bound as it is. The compute stage comes back whole (class instances, constant ranges, append counters).

- Memory: fixed when it is made, `SizesFor(cap)`. 156 MB: pool 9.4 M triangles, one cull 6.1 M. The survivors' share is the worst
  case (every triangle), so a longer list is culled in parts, each when the draws reach it (`CullPart`): the draws come in the
  last frame's order (parked, three recorded scenes: 0 of about 8,100 draws did not; in motion not checked), and one that comes back to a finished part is DCS's own. Before
  2026-12-22 it was 192 MB with 9.2 M a view, and a longer list (10.2 M in one recorded scene) was refused whole. The largest
  list of the 2.9.34 flights was 5.6 M. A second part costs a second cull; not measured on a graphics card.
- Refuses: an index or next index out of range, a position or offset that is not finite, not the whole index buffer, no room, too
  many draws, any predicate. Refused means that the draw stays DCS's.
- **Box codes.** The bench rounded them on the CPU and decoded them on the GPU; a driver that fuses the multiply-add may decode a
  corner inside the triangle. Now codes 0 and 255 are the group's corners exactly, the corners have a margin, and each code is
  decoded again when it is made. Test: 3.2 million bounds, 1 cm to 1,000 km, rounded and fused: all hold.
- The observer's `TakeMats` now also wants no vertex offset (row 6.x) and 0 0 0 1 in row 10: the shader reads both. All 890
  recorded draws have them. A new next-surface offset gives the patch a new serial.

WARP results: see [W-9](../../../docs/MEASUREMENTS.md#w-9-compute-cull-in-the-periphery-a7). Five planted faults (another place,
another camera, rewritten vertices, boxes a tenth too small, a pixel shader that reads the triangle's number) are each seen by the
same comparison, though not in every view: a single compared frame proves little.

## The lever, live (2026-12-21, dev/compute-cull-lever)

`src/compute_cull_lever.h`, `main/diag.inc` `CullTick`, `test/compute_cull_lever_test.h`. `[D3D] ComputeCull=2` (while the GPU
limits) or `3` (always, to measure); default 0; never flown. `ComputeCullFloor` (thousand triangles in one view's list, 3000
since 2026-12-22), `ComputeCullCheck=N`.

**Set the key before DCS starts.** The terrain's shaders are known by a tag (DXBC checksum, what the code declares) that is put on
the object when DCS creates it. A shader older than the record has no tag, and the lever stands aside and says so. The tag lives and
dies with the object, so a new shader at an old address has its own.

The vertex shader must be `77c7e37c...`, in every recorded flight on both maps (2.9.33) the only one of the surface in the G-buffer.
The core was first tested with `60e6233d...`, the height map pass's shader; the position code of the two is the same instruction for
instruction, 77c7 adds the previous frame's position. A DCS update or a map with another one: stands aside, `shader_refused`.

The objections of the core's stage, and what answers them now:

1. **A vertex buffer written after its boxes were made.** Each write is told at its source: the functions of dx11backend's buffer
   classes that write a buffer (update, map, copy, copy of a part, copy of a count; `empty_item_guard.h`, the same hooks as
   `EmptyItemSkip`'s guard, shared with it). The patches of that buffer lose their boxes before the write. A write on another thread
   drops all boxes before and after it, and nothing is made from that buffer while it lasts; DCS's threads write through the one
   immediate context, so a finished write lies before what follows. Writes that no such function makes are refused by the buffer's
   flags: UAV, stream output, render target, CPU access, shared, tiled, the recorders' own. Release: the observer's death notices, a
   serial per patch. A patch rewritten more than 3 times stays DCS's. The observer's re-read still runs and takes the buffer at a draw,
   with a reference; a change it finds that was not told is KILLED, and so is another hook in those slots.
   Until 2026-12-22 the watch sat in the context's table (`empty_skip_watch.h`). Its first flight ended it after 10 s: Present, Signal,
   EnqueueSetEvent, a keyed mutex and SetMultithreadProtected write 24 to 130 entries of d3d11's table anew (measured on the RTX 5090),
   so no frame of DCS's was ever wholly covered. No test did any of these between passes; now each frame signals a fence.
2. **The shaders by behaviour.** By bytecode, above; a pixel shader that reads SV_PrimitiveID, declares any UAV or does not read
   to its end is refused.
3. **The price.** Still open: only the PC's GPU and a flight can say. On normal frames a replaced draw now also compares 26 table
   entries and the noted state. The rule stays: the whole at most 0.06 ms and a fifth of the gain.

**The check** (`ComputeCullCheck=N`): in every Nth frame up to 4 draws are made twice, culled into copies of DCS's targets and as
DCS makes them into its own; colour, depth and stencil are compared on the GPU and read frames later. Every fourth is a control (DCS's
draw twice). In the checked draws the picture is DCS's. KILLED, for the session: a difference, a write unseen, notes that are not what
d3d11 has, a fault, somebody else in the buffer classes' slots.

**Three objections to the live lever, against myself:**

1. *The check samples; a wrong pixel between samples flies.* True. It guards against a rule that is wrong, not a rare event. Rare events
   are the watch's part, and that is proven per call, not by sampling. The first flight has no floor and N=61.
2. *The write watch sees DCS's buffer classes only.* That dx11backend alone writes DCS's structured buffers was read in its code, not
   proven by a flight of this lever. What would write past them: a driver or overlay that knows DCS's terrain buffers. The re-read of
   the buffers in flight is the check on it.
3. *A table written anew inside a window can hide an upload of constants.* That draw, or that view, is DCS's own in that frame (one
   frame in 200 on the RTX 5090), never a wrong one.

Beside others: TreeCull and the G-buffer recorder run with it (the stage and the targets come back; the recorder's lists write only
tagged buffers, which are refused). Refused, with the reason in the log: SubmitThread, a D3D proxy, the GapAttrib / VRS probe, GapDev,
the D3D meter, FocusTwin, EmptySkip2. Under 1.5 GB of free video memory everything is given back, from
2 GB on it returns. Switch-off, another device, a removed device, payload stop: released; if a pass did not leave the hooks in a
second, the objects are left alone rather than freed under it.

Tests on WARP, through the pass observer as in DCS: 30 cameras, both eyes, 16 draws a frame replaced, 20 % of the triangles left:
colour, depth and stencil the same bits. Each write path between two draws of a culled view, each refusal, low video memory, a fault,
the stop. Planted for the check: vertices written unseen, boxes a tenth too small: both KILLED. The four recorded scenes with
77c7: 56 views, 0 differ (12-34 % left). Not tested: the creation hook on DCS's device, a real driver, DCS's own overlay of levers.

**The floor.** It was 5600: half of the 11.3 M triangles at which the price is a fifth of the gain. The flights that gave the GO
(2026-12-22, 0302, 0309, 0706) flew without one, and in their 508 windows with culls the largest list was 5.56 M: with the
default floor the lever would never have run. 3000 keeps 99 % or more of the frames in those windows. The bench gains 0.17 ms for 4.1
and 4.5 M a view and loses 0.01 for 1.1 M. The own cost, 0.08-0.10 ms, is over the price of 0.06; it is paid only while the
GPU limits (mode 2), where the render thread has that time.

Not covered: a pipeline-statistics query of DCS's would count fewer primitives (occlusion queries count the same samples).

Commands owed, on the PC's GPU (nothing else running), from the build's `test` folder (WARP rounds its own way, NVIDIA fuses):
`$env:QV_CCULL_ONLY=1; $env:QV_CCULL_HW=1; $env:QV_CCULL_CAMS=200; .\test_main.exe`
and the same with `QV_CCULL_SCENE=<scene.ccr>` and `QV_CCULL_SCENE_VS=<77c7e37c....dxbc>`. Then `fly-r12-ccull.ps1 -Lever`, rule
`ccull_lever_20261221.json`. In the flights of 12-16 a view had 2.7-2.8 M triangles: with the default floor the lever would have
stood aside there.

## The focus views (2026-12-23)

`[D3D] ComputeCullFocus=1` (default 0, live, only while the lever runs): the observer's window opens on all four views (`g_views`), taken over at
a frame's start; the next frame looks at every execution again, so that the focus views' are found. Nothing else is new: one cull a view at its
first large draw, the same pool (a patch is keyed by its buffers, a view that draws one the other views have needs no second box), the same
verdict at each draw, the same check, the same stop for every view. The list of a view is what it drew in the last frame and what the other eye
of the same pair drew in this one.

**Its floor**, `ComputeCullFocusFloor` = 2000 thousand triangles in one view's list. Bench of 2026-12-15, both focus views, arm c8, and the
triangles of the same recorded frames (`artifacts/research-2026-12-22/C/sim_*.txt`):

| Frame | triangles a focus view | GPU, both |
|---|---:|---:|
| low, F1 | 3.4 M | +0.123 ms |
| low, F2 | 2.7 M | +0.056 |
| ramp, F2 | 2.3 M | +0.029 |
| ramp, F1 | 0.8 M | −0.044 |

A line through the two lowest crosses zero near 1.7 M. When every focus window of a log interval is under it, they stay shut for 60 s: the notes
cost render-thread time too.

**Memory.** `ComputeCullMB` (156). Not known before a flight: how many of the focus views' patches the periphery has already. `no_room` tells.

**Not covered.** The water mask draws the terrain in four views with another vertex shader (bench: +0.06, +0.11, 0.00, −0.04 ms): another pass, a
window of its own and a second proof of the position code. Occlusion on top (C3) needs a depth pyramid in the middle of the G-buffer pass: another lever, not an arm of this one.

## Review

`artifacts/fable-audit-2026-12-07/audit-2026-12-14/second-opinion/SO6-*`: Codex's answer, accepted.
