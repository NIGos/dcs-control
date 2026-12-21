# Compute cull of the periphery terrain: design

**Parked 2026-12-16**: the observer costs about 0.040 ms in DCS (limit 0.032). Reopen only for dense scenes limited by the GPU,
offline first: skip draws under 1,024 triangles by index count (half; estimate 0.027).
**2026-12-21**: the skip is built ([below](#small-draw-skip-2026-12-21-devccull-078-on-078--dcs-2934)); it saves less than the 0.027 estimate assumed (that took all four calls of a small draw away; the skip removes only part of the draw's note). Expected 0.033-0.034: a GPU bench decides whether it flies.

[Reviewed by Codex](#review). Only the observer runs; the lever's GPU core is built and tested but [not wired](#the-levers-core-2026-12-21-devcompute-cull-lever-built-and-tested-not-wired). Bench:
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

Memory: 120-180 MB in dense scenes, hard cap 192; unused patches go after 600 frames. Under 1.5 GB of free VRAM everything is released.

## Switches

`[D3D] ComputeCull`: 0 off, 1 observer, later 2; live. Kill switch, fault, failed creation, identity or verify:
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

## The lever's core (2026-12-21, dev/compute-cull-lever): built and tested, NOT wired

`src/compute_cull.h`, `compute_cull_hlsl.h`, `test/compute_cull_test.h` (in `QV_CCULL_ONLY=1`). Not in the payload; `[D3D]
ComputeCull=2` still reads as 0. **It must not fly**: the list below is open.

What it does: `Build` makes packed indices and boxes of a patch on the GPU from DCS's own buffers at its draw and answers
frames later without waiting; `Cull` culls one view into indirect arguments and an index buffer; `DrawOne` replaces one draw.
b11 is bound as it is. The compute stage comes back whole (class instances, constant ranges, append counters).

- Memory: fixed when it is made, `SizesFor(cap)`. 192 MB: pool 9.3 M triangles, a view 9.2 M (dense F1: 8.8). 96 and 48 MB scale.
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

The three strongest objections, and what answers them:

1. **A vertex buffer written after its boxes were made cuts holes, and nothing sees it in time.** The observer's re-read finds one
   patch every two seconds, takes a write before its first reading as the original, and misses a write that is undone. Zero changes in
   14 readings and the static reading of the loader make it unlikely, not impossible. Answer: a watch on every write to a pooled buffer
   (UpdateSubresource and 1, CopyResource, CopySubresourceRegion and 1, CopyStructureCount, unknown lists) for as long as
   the pool lives; a gap drops the pool. Not built. Estimate 4-10 us a frame at about 8,000 uploads: it must fit the price.
2. **The shaders are recognised by behaviour, not by identity.** Equal output on sampled vertices does not prove the vertex shader on
   another level of detail or camera; a pixel shader with SV_PrimitiveID changes its image (planted: seen in 12 of 12 views).
   Answer: the exact bytecode at creation (`early_shaders.h` sees creations; shaders made before it loads stay stock) for the
   vertex shader, and for each pixel shader no SV_PrimitiveID, no UAV. Not built.
3. **The price may eat the rule's margin.** Observer 0.033-0.034 ms expected, the bench's swap up to 0.039 ms cold (the two overlap),
   plus the watch of 1; the rule allows 0.033 on ramp F2 and 0.06 at most. Answer: only a measurement of the whole on the PC's GPU,
   after the observer's own gate (`run-observer-perf.ps1`, ratio 0.75 or less), and a floor of about 11.3 M triangles. If the
   observer's gate fails, the lever is dead whatever its exactness.

Also open before a flight: hooks in the window for viewport, targets, geometry shader and VSSetConstantBuffers1 (or a read at every
replaced draw); a live check that copies targets and depth as `tree_cull.h` does (a depth-only or occlusion-query check can pass a wrong
colour); no replaced draw inside an occlusion, stream-output or statistics query of DCS's; the raw d3d11 entries for our index bind
and indirect draw (`Core::setIb`, `drawInd`: the billboard spread takes indirect draws for its own); the gate on the GPU's limit;
key, log line, release on switch-off, device change and low memory; the proof on the PC's GPU. The observer's `Audit` reads the
view of a patch it holds no reference on (drawn in the last frame): to be held before the lever relies on it.

Beside others: TreeCull runs later in the pass and restores the same stage: compatible. The recorder's lists come before the surface:
compatible as long as they write no pooled buffer. Refuse with SubmitThread, the D3D proxy, the GapAttrib / VRS probes and
FocusTwin (it replays terrain inside this window).

Commands owed, on the PC's GPU (nothing else running), from the build's `test` folder:
`$env:QV_CCULL_ONLY=1; $env:QV_CCULL_HW=1; $env:QV_CCULL_CAMS=200; .\test_main.exe`
and the same with `QV_CCULL_SCENE=<scene.ccr>` and `QV_CCULL_SCENE_VS=<surface vs.dxbc>`.

## Review

`artifacts/fable-audit-2026-12-07/audit-2026-12-14/second-opinion/SO6-*`: Codex's answer, accepted.
