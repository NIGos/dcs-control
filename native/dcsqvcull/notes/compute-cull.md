# Compute cull of the periphery terrain: design

**Parked 2026-12-16**: the observer costs about 0.040 ms in DCS (limit 0.032). Reopen only for dense scenes limited by the GPU,
offline first: skip draws under 1,024 triangles by index count (half; estimate 0.027).

[Reviewed by Codex](#review). Only the observer is built. Bench:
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

## Review

`artifacts/fable-audit-2026-12-07/audit-2026-12-14/second-opinion/SO6-*`: Codex's answer, accepted.
