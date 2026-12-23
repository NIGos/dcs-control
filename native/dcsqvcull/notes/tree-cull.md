# Compute cull of the distant trees: design

The observer is built and passed on the ramp (`src/tree_cull_observe.h`). The lever is built (`src/tree_cull.h`, `src/tree_cull_hlsl.h`), flown (GO on the ramp 2026-12-17) and
on by default in the app since 0.8; the rule below was written before its code. Bench: `tools/compute_cull_bench/tree_cull_bench.cpp`, arm `full`;
[ledger](../../../docs/MEASUREMENTS.md#q66); rule: queue row `q-new-dev-tree-cull`.

## What it does

A distant tree is two flat cards. Right before DCS draws a big batch of them in a **periphery** view, a compute shader drops every tree
that covers no sample or lies behind the depth already drawn. The rest keep their order. Bench, on top of spread and packing: 0.192 ms of GPU on
the ramp in F2, 0.356 in F1; two views, two batches each.

**Not the focus views:** 0.014 and 0.052 ms there, under five times the price.

**Price** (bench): +0.005 ms warm, +0.022 cold, upper bound 0.023. A fifth of the gain is 0.038 (F2) and 0.06 (F1, cap). The state checks at
each batch come on top: the observer measures them, and 0.015 ms is left for them. Memory 1.5 MB.

## Rule and expected gain, written 2026-12-16 before the lever's code

GPU saved a frame, both periphery views, on top of spread and packing. Bench figures times the share of trees the observer recognised; not
measured in DCS yet.

| Scene | Trees a view | Expected GPU gain | Render thread, expected | Allowed |
|---|---|---|---|---|
| Germany ramp, F1 | 337,000 | 0.33-0.34 ms | 0.022 + 0.011 = 0.033 ms | 0.06 |
| Germany ramp, F2 | 232,000 | 0.18-0.19 ms | 0.022 + 0.009 = 0.031 ms | 0.037 |
| Low flight over towns, F2 | 259,000 | about 0.11 ms | about 0.03 ms | guard only |
| Under 100,000 trees a view (desert, sea, high altitude), F10 map | - | 0: not culled | the checks only | - |
| The render thread limits | any | 0: the gate keeps it off | 0 | - |

The render-thread figure is the bench's price with cold caches plus the state checks as flown (runs 20261216-1055). F2 has the smallest margin:
0.006 ms. The gain is GPU time, so it gives frames only where the GPU limits.

**GO** (limits of row Q66, unchanged): Germany ramp, frame generation and DLSS 5 on, ON against OFF in one start, at least 8 clean pairs in each
of F1 and F2. In both views:

1. the lower 95 % bound of the GPU time saved is at least 0.10 ms;
2. the render thread pays at most a fifth of the gain measured there, never over 0.06 ms;
3. the identity check compares at least 200 batches, over both eyes, and finds no differing bit in targets, depth or stencil; its control
   (DCS against DCS) is clean too.

**KILL:** the upper bound under 0.10 ms in either view, one differing bit, or the price over. Else not resolved. **Guard**, low flight F2: ON minus
OFF at most +0.03 ms of GPU, upper bound.

**NO DATA:** ON culled batches in under 90 % of its frames, OFF culled any, `TreesByLimit` or a latch took the trees' hook out, a fault, or a
pair with another view or weather. Pairs with the identity check running do not count for time: it runs in a phase of its own.

**Offline first**, else no flight: bit-identical on the GPU and on WARP, planted faults found, the bench's price repeated with the real hook.

## Offline state, 2026-12-16

Through the real hook, targets, depth, stencil and DCS's state compared with the packed trees (`test/tree_cull_test.h`):

| Trees and shaders | Device | Result |
|---|---|---|
| synthetic forest, 6,000 trees a view | WARP | bit-identical |
| synthetic forest, 325,000 trees a view | RTX 5090 | bit-identical |
| recorded DCS frames: ramp F1, ramp F2, towns F2, with DCS's own tree shaders and the terrain in front (`QV_TCULL_REAL`) | RTX 5090 | bit-identical; 86 %, 80 % and 45 % of the trees dropped |
| the same, ramp F1 and F2 | WARP | bit-identical |

The recorded frames give DCS's trees, lists, cameras, meshes and terrain (of towns F2 rebuilt, not recorded); textures and the other constants are stand-ins.
Planted faults (wrong count, other camera, list outside its buffer, no room, unknown shader, depth-writing pixel shader, a fault at four places,
visible trees dropped) are all found.

**Price and gain with the real hook** (result `result-2026-12-16-tree-hook-price-rtx5090.txt`, not committed, 2026-12-16 21:29, exclusive lock,
recorded terrain, 600 warm and 200 cold pairs, medians):

| Ramp | GPU saved, warm / cold | Price warm | Price cold, upper bound | A fifth of the gain, cap 0.06 | |
|---|---|---|---|---|---|
| F1 | 0.300 / wide spread | 0.009 ms | 0.038 | 0.060 | holds |
| F2 | 0.146 / 0.144 ms | 0.013 ms | 0.040 | 0.029 | **over, cold** |

The gain clears 0.10 ms in both views, in F2 by less than half of it; the bench's 0.19 is not reached there. The price rule (upper bound, cold caches) fails in
F2, so **no flight yet**. DCS lies between warm and cold: the state checks cost 0.0088 ms in F2 as flown, here 0.005 warm and 0.019 cold; by that the
whole price there would be about 0.02 ms. An estimate, it does not replace the rule.

**Since then: a batch is culled only from 65,000 trees on** (`g_drawTrees`, was 20,000), in any view. A batch costs the render thread the same whatever its
size; what it saves goes by the tree. At the price estimated for DCS, 0.005 ms a batch, five times the price is 0.025 ms: 55,000 trees at F1's saving per tree,
83,000 at F2's. In F2 that leaves the batch of 54,000 to the packing; F1 keeps both (257,000 and 77,000). Judged by the limits above, unchanged: GPU
saved = warm median, its lower bound at least 0.10 ms; price, cold upper bound, at most a fifth of it and 0.06 ms; both views.

**Timed again, 21:58** (result `result-2026-12-16b-tree-hook-price-rtx5090.txt`, not committed): **holds in both views.**

| Ramp | GPU saved (of) | Price warm | Price cold, upper bound | A fifth of the gain, cap 0.06 |
|---|---|---|---|---|
| F1 | 0.284 (0.482) ms | 0.011 | 0.031 | 0.057 |
| F2 | 0.179 (0.411) ms | 0.009 | 0.028 | 0.036 |

F2 saved more than the 0.11 ms estimated. The estimate took a fifth, the small batch's share of the trees, off the 0.146 of 21:29; but that whole run had read
F2 lower: its trees without the cull took 0.365 ms, against 0.411 here and 0.413 in the void run of 21:04, which saved 0.191 with both batches. Against that
one the small batch was worth about 0.01 ms, far less than its share. Why one run reads lower is not known (the GPU's clock is a guess), so figures compare
only inside a run. The allowed price moved with the gain, not the rule: a fifth of 0.146 was 0.029, of 0.179 it is 0.036; of 0.300 it was 0.060, of 0.284 it is 0.057.

**The camera moving**, through the hook, every frame compared with the packed trees' of the same camera: identical on WARP, synthetic forest (64 frames: 24 of fast
turning flight, 40 anywhere; then the lever's own check over 180) and recorded ramp F1 and F2 (6 frames), and on the GPU (ramp F1 and F2, towns F2: 64 frames). The recorded
frames allow it: their trees and terrain stand still, only the camera is ours.

**Which shader:** the cull asks which shader of DCS's cache the packing draws with, and culls only those compared on the GPU, culled against packed, bit for bit
(by the hash of their code, `kVs47`): #40, #41 and #54 of the packing's list on this PC, two of them also as a second build with the same instructions. Compared with
all 88 of DCS's shaders as candidates, the packing choosing (2026-12-17).

**Flight 20261217-1245, NOT RESOLVED, nothing culled:** the lever, not the flight. DCS drew as in the starts before, but the packing took #40, the first that fitted, and the cull
knew only #41. The packing had a fault of its own there: it took the first of several shaders that fitted one draw, and they are not always equal
(`fix/pack-tie`, taken in here). A pair is now always the same shader for both: the cull follows the packing's choice. The log says in one line whether trees are culled and,
if not, why (`tree cull status:`), and a test start ends in its first minute when nothing is proven.

**Not culled:** #42 (moving trees; its proof did not come in one test, cause not found) and every other shader, among them the ones of Caucasus, Nevada and Persian Gulf.

## Second reader, 2026-12-16 (Codex, read only)

Each point checked in the code.

| Point | Found | Done |
|---|---|---|
| A fault behind a batch the shaders had refused: its trees, owed to the second draw, were never drawn | true | the second draw follows also after a fault; planted |
| A fault in the spread's own part behind the draw left our lists and the packed binding in place | true, in the shipped hook too | put back (`PostAbort`); planted |
| References kept after a fault (compute stage half taken, the check's targets, the pass's depth view) | true | let go; counted in the test |
| Our compute binds were noted as DCS's by `chain_fast.h` | true, no wrong image shown | the note is put back |
| The GPU gate stays open when the load is not known any more | true | shuts after 10 s |
| A refused batch counted as a good comparison | true | the flight's reader wants no refusal |
| A pixel shader that writes depth, made after the caches were read | possible in principle; DCS had one tree pixel shader in all observer flights, none in its caches writes depth | closed 2026-12-17: see [Identity check](#identity-check), each new pair proves itself first; planted on WARP, not flown |
| Another input layout on the proven vertex shader | the same; layouts were not counted in DCS | closed, the same |
| The price in F2 was over | read before the 21:58 run | holds now |

## The flight, rule written 2026-12-16 before it

`tools/live/rig/flights/fly-r12-treecull.ps1`, one start of about 12 minutes; limits as above; the reader's header (`tools/live/readers/readout_treecull.py`)
holds the rule in full. Identity first, 40 s in each view, then eight ON/OFF pairs of 8 s blocks in F2 and in F1. Changed 12-17, before any block was flown: a
block that switches the lever on lasts 10 s and counts from second 4, the others from second 2 (it was 2.5 for all). The engine reads its file up to 1 s late and
the lever, rebuilt at each switch, culls 2.1 s after that (log of `20261217-0227`); as planned before, most pairs would have been lost. Limits untouched.

**Can 0.18 to 0.28 ms be resolved in that time?** Not on the whole frame: frame interval and render-thread time vary by 0.1 to 0.3 ms between pairs. Yes on the
trees' own draws, which the engine can time: from block to block that clock varied by 0.002 to 0.008 ms on this mission (rounds 20261203-0452 and -0607,
frame generation off), so eight pairs resolve about 0.01 to 0.02 ms. With frame generation on the spread is not known; even ten times as much would do. That
clock left out what the cull itself costs; `BillboardVbSpreadTiming` bit 5 puts it in. The render thread's price is read by the lever's own clock, as in the bench.

**Flight `20261217-0227`: INVALID, ended by the watchdog.** Nothing was compared: DCS's G-buffer targets are slices of one array texture (its
`deferred/Decoder.hlsl`), the identity check refused every target that was not a plain texture, once a frame (`check_unable`). The check now takes slices and mips and
logs why, if it ever cannot; the test's targets are slices as DCS's. The starter's four OFF steps were one object, so no OFF would have been written: fixed, and
the dry check compares the order. What the run says: the lever culls in the game (96 % of the trees dropped in F1, 90 % in F2, no batch refused), price 0.024-0.026 ms
in F1 and 0.016-0.019 in F2, under the limits. (A first reading of this log, "no sign
of the saving", was wrong: it took `flat_billboard_ms`, the shadow pass's trees, which the lever does not touch. `billboard_ms` was 0.87 ms before the switch.)

**Flight `20261217-0334`: GO on the ramp.** 381 culled batches compared, none differs, the control clean. Eight clean pairs a view:

| View | GPU saved, trees | Price, render thread | Allowed | Trees dropped |
|---|---|---|---|---|
| F1 | 0.341 ms [0.329, 0.353] of 0.870 | 0.025 ms | 0.060 | 96 % |
| F2 | 0.202 ms [0.176, 0.227] of 0.501 | 0.017 ms | 0.040 | 90 % |

**Is it saved for the whole frame?** Looked at after the flight, so a check, not part of the rule. Yes. F1, held at 30 fps: the GPU's load, all programs, falls by 1.13
points [0.89, 1.36] of a 33.3 ms frame, 0.37 ms; DCS's GPU time a frame falls by 0.36 ms [0.16, 0.56]. F2, the four pairs with the same frame generation step: 0.37 ms
[0.16, 0.58]. The shadow pass, which draws the same trees, did not change (+0.006 and +0.017 ms, both around 0). Frame interval: no change, the frame rate was capped.

**Guard, low flight, written 2026-12-17 before it:** `fly-r12-treelow.ps1`, `readout_treelow.py` (rule in its header), one start, 12 minutes: identity while trees,
detail levels and camera move, then eight groups OFF ON ON OFF in F2. The cull may add at most 0.03 ms of GPU, upper bound; it can stop the lever, never carry it.

**Flight `20261217-0533`: guard NOT RESOLVED.** Identity good with trees, detail levels and camera moving: 334 batches compared, none differs. GPU added +0.0024 ms
[-0.0456, +0.0505], 0.030 allowed: only the width fails. 32 % of the trees dropped, batches culled in 83 % of the ON frames, price 0.012 ms. The scenery moves the
trees' time by 0.072 ms from group to group; at that spread a cull that adds nothing needs about 50 groups to pass nine times in ten.

**Second guard flight, rule written 2026-12-17 before it, limit unchanged:** 16 groups, and the trees' time is corrected by the shadow pass's trees (the same trees,
same frames, untouched by the lever): minus 2.61 x `flat_billboard_ms`, the slope fixed from the OFF blocks of 0533. On 0533 that takes the spread to 0.029 ms, fitted on
the same data, so the flight may show more; at 0.029 to 0.035 the half width is 0.013 to 0.015 ms. Not believed if the shadow trees differ by over 0.02 ms ON against OFF.

**Flight `20261217-0901`: its PASS does not count.** -0.0997 ms [-0.1205, -0.0790], but not in the low flight: at model time 80.8 s the mission took the F2 camera to
another object, 379 km away (camera distance in the rig's `orbit.tsv`), and 60 of the 64 blocks measured that fixed place. In 0533 the same jump came before its blocks
and F2 was pressed again: its result stands. The reader now drops a group with the camera over 1 km from the aircraft. The 192 "refused" batches followed the jump: a
batch known as large is empty for a moment, the packing gives it no indices, the shader called that a refusal. Nothing was missing; it is not counted any more, and
tested. Its 84 comparisons were made before the jump and count.

**The combined flight, rule written 2026-12-17 before it:** `fly-r12-treefull.ps1`, `readout_treefull.py`, two starts, 25 minutes. Low flight: each new pixel shader and
input layout proves itself, the GPU gate of mode 2, a turning head in the cockpit, the guard (16 groups). Afghanistan in August: identity in both views.

**Before a release, besides that flight:** a switch in the app with its texts; mode 2 together with `TreesByLimit=3`, as the app writes it (the rig's rules keep the two
apart in a flight; with the packing away there is no cull). A tree shader it does not know is left alone. Not in the way: near trees, the focus views and the shadow of the trees, which stay DCS's own.

## Hooks

None new: it sits in `bb_pack.h` `DrawPre`, after the packing has accepted the draw, and in `DrawPost`.

**Nothing is foreseen.** Each batch is culled by itself, at its own draw, from what is bound there: instances and lists (VS t4-t7), constants
(b0 with the batch's bucket, b10, b11), DCS's arguments, the depth as it is then. So no stale record, and no question of what happens
between cull and draw. (The first design culled all batches at the first tree, from last frame's records: cheaper by 0.002 ms, but a changed bucket
would have drawn the wrong trees. Found by the Codex review.)

The only thing carried over is *whether* a batch is worth it: its tree count, read back later without waiting. At least 65,000 trees in the batch and
100,000 in the view; else packing alone. Card sizes: from the mesh bytes the packing reads back.

The shader checks before it drops anything: the packing's arguments (made from DCS's) are for exactly the trees in the list, and the list lies
inside its buffer. If not, our draw gets no trees and the **packed draw itself**, kept right behind ours, runs as it is. Normally that second draw
is the empty one.

Removing trees changes the number a tree has in its draw. DCS's shader may use that number only to look up the list. True for today's shader (the
images are identical, and only shaders proven so are culled). DCS's alternate camera is refused too.

The draw: the packing's swap, with our lists in t5-t7 and our arguments. DCS's t5-t7 back right after.

## With the shipped tree levers

| Lever | Needed | If it is off |
|---|---|---|
| Spread (`BillboardVbSpread`) | yes, its hook | no cull |
| Packing (`BillboardPack` 16) | yes, its shader proof and swap | no cull |
| Fast reject | no; it parks the hook between trees | same |
| VB pin | no; but `TreesByLimit=3` acts only with it | same |
| `TreesByLimit` | – | when the render thread limits it takes packing and hook away: no cull, same image |

**GPU gate of its own**, in the same second and style as `TreesByLimit`: on while GPU minus render thread is at least 0.5 ms + gain + price, off
under 0.25. `ComputeCull=2` has the same gate and takes its gain off the same difference. When one of the two switches, the other starts its 10 s and
its mean anew: until 0.8 both opened in the same second between 0.85 and about 0.95 ms, closed the difference together, shut, and so on every
11 s (`all_levers_test.h`, `Gates`).

The room between 0.85 and 0.25 holds for a lever that takes less than 0.60 ms off the difference, as both do on an RTX 5090 (0.35 and 0.37). On a card
of about 57 % of its speed or less one alone takes more, shuts its own gate and opens it again: in the closed loop up to 65 switches in 11 minutes
and 0.4 to 0.5 ms a frame lost at the loads where it happens, 0.03 to 0.08 with the rule below (derived: the saving scaled with the card, not flown). Since 2026-12-23 a gate remembers what its own
lever took when it came in and when it went out, the smaller of the two; over 0.5 ms the shutting line goes down by the rest (`Gate::ShutAt`), so
the lever goes when the difference without it is under 0.75 ms.

## Depth and stencil

Hidden: every sample the card can touch holds strictly nearer depth (DCS tests GREATER_EQUAL, equal depth is kept). Trees hide trees too.
That leaves no trace only if, **read at the draw**:

- depth test on, GREATER_EQUAL, writes on; stencil off, or no write mask, or on both faces KEEP on depth fail
  and, unless the stencil test is ALWAYS, KEEP on stencil fail (under ALWAYS that operation never runs). **DCS's own state**, seen live on
  2026-12-15: ALWAYS, read 03, write 3f, reference 29, REPLACE on stencil fail and pass, KEEP on depth fail. So a hidden tree writes nothing;
  the bench proves it on the stencil too (`--stencil dcs`, with planted faults);
- no depth bias, depth clip, solid, no forced samples, not conservative, no alpha to coverage;
- one plain float depth texture that can be read (fixed point would round to equal), the same as at the pass's first tree; one viewport over all of it, depth 0..1;
- no unordered views at the output, no predicate, no geometry or tessellation stage;
- a pixel shader without depth output. Checked in the bytecode of every tree pixel shader of DCS's caches, not at the draw: Direct3D does not say which bytecode
  a bound shader has.

Otherwise packing alone, for that draw.

The depth is read in place: targets off, dispatch, targets back, through d3d11's own entries so that our other levers' notes of DCS's binds stay right.
**No copy of the depth:** in the bench, on the RTX 5090, a dispatch after `CopyResource` read old contents (found by the identity check). Cause found 2026-12-15 (`tools/depth_copy_bench`): the driver serves an old copy when the copy of a drawn target is bound for a dispatch that does not read it (here the arguments kernel) and the next dispatch reads it through the same binding. Binding the copy after the arguments kernel makes every arm bit-identical; the read in place never has it.
Put back: all eight targets and the depth, compute shader with class instances, its views, constant buffers with ranges, unordered views with their
counters.

## Identity check

One culled batch at a time, rotating over batches and both eyes: targets, depth and stencil copied before the draw; DCS's draw goes to DCS's targets, the
culled one to the copies, a shader compares every bit. Every other time both are DCS's: the control. Flushed after each copy, because of the finding
above. The doubled draw would count in a query DCS has open, which Direct3D does not show: another reason why the check is for measuring only. (A statistics
query around a culled draw counts fewer trees; an occlusion query the same samples; the image is the same.)

**Always, also with `TreeCullCheck=0`:** a pixel shader and input layout not met before in the mission proves itself first. Its batches stay packed until two of them
were compared this way without a differing bit, trees left out and the batch not refused; a differing bit latches the cull off, after 64 tries without proof the pair
stays packed until the mission's reset. At most 16 pairs. The copies of the targets are let go 120 frames after the last check.

## When it stops

For the session, one log line, packing goes on: a differing bit, a fault, a failed creation. For the draw only: state not as assumed. Device or mission
end: all dropped. `[D3D] TreeCull`: 0 off, 1 observer, 2 cull behind the GPU gate, 3 cull always (for measuring); live; kill switch. `TreeCullCheck=N`: the identity
check every N frames, 0 off. A fault puts back what was taken before DCS's draw runs.

## Port onto 0.7.8 (dev/tree-cull-078, 2026-12-21; offline, not flown)

Observer and lever from `dev/tree-cull-res5` (30f50c22) on top of `fix/q82-grass-settle` (cce6f641). The packing's
`bb_pack.h` takes only the research hunks the cull reads (a candidate's vertex shader code and slots, the depth-output scan, the
two cards' box, the draw's candidate); the Q82 rules stay as they are. **The cull acts only on a committed shader** (`VsEntry`
state 2 with a candidate): a shader whose rounds are down to one candidate and wait for DCS's draws with trees is state 0, and
its batches are DCS's own; a planted test (`tree_cull_test.h`) puts the packing back to that state, sees nothing culled and the
image DCS's, then culled again, the same image, once DCS's draws commit it again. App: `engineTreeCull` (Engine page, GPU
savings; since 0.8 on by default and shown to all) writes `TreeCull=2` beside Packed distant trees' `TreesByLimit=3`.

**Why the flight of 2026-12-17 12:45 (`20261217-1245`) culled nothing (2,129 batches "unknown shader"):** not the Q82 cause (a
shader whose draws hold no tree never proving itself). The flown payload (built 12-17 09:33) knew one tree vertex shader code,
`0xd5575920a720ecf4`. Its packing, before the tie fix, took the first of several equal candidates (DcsQvCull.log 12:51:58: candidate
#40, `6814b23f...meta2 @105428`, "more than one candidate of the batch equal: the first taken"); that blob's vertex code is
`0xc4160441786e0688`, not in the table (the one at `@219474`, #41, is `0xd557...`). So every large packed batch stopped at the
observer's `if (!bbpk::g_rt.cullVs ...) return SayShader(), kShader;`: `unknown_shader` counted, `gpu_batches=0`, no frame culled.
Fixed before this port by the packing's tie fix (main) and by the table of five codes keyed by candidate (f23eb733, 30f50c22).

**DCS 2.9.34.31370:** the cull has no DCS address and no hook of its own, only the five vertex codes. All five are in the shipped
map caches of 2026-12-17 (`0xd557...` 22 blobs, `0xc416...` 22, `0x0068...` 11, `0x661a...` 2, `0x037d...` 1); four other vertex codes of
that cache file are not in the table: a batch drawn with one of them stays with the packing (status: unknown shader).

## Which maps it reaches, and the smaller far meshes (2026-12-23, offline)

What DCS 2.9.34 draws far away, read from the maps' own shader caches and tree models. The levers knew one mesh only: 10 vertices, 18 indices.

| Map | Tree shader | Far meshes (species) | Reached before | With BillboardSmallMeshes |
|---|---|---|---|---|
| Caucasus | speedtree4.1 | 6 and 4 vertices, two draws a tree (11) | no | yes |
| Persian Gulf | speedtree4.1 | the same (11) | no | yes |
| Nevada | speedtree4.1 | 12 vertices of 24 bytes | no | no: under 2,000 trees a view |
| Sinai | speedtree5.1 | 10 (5), 8 (9) | in part | yes |
| Normandy | speedtree5.1 | 10 (14), 8 (3) | in part | yes |
| Germany | speedtree5.1 | 10 (15), 8 (2) | in part | yes |
| Syria | speedtree5.1 | 10 (8), 8 (1), 12 (1) | in part | all but the 12 |
| Afghanistan | speedtree5.1 | 10 (39), 8 (1) | in part | yes |
| Iraq | speedtree5.1 | 10 (5), 6 (1) | in part | yes |
| South Atlantic | speedtree5.1 | 10 (47), 6 (9) | in part | yes |
| Marianas WWII | speedtree5.1 | 10 (13), 6 (1) | in part | yes |
| Kola, Marianas, the Channel | speedtree5.1 | 10 (39, 12, 20) | yes | no change |

`[D3D] BillboardSmallMeshes=1` (default 0) admits the pairs of buffer sizes 48/576, 48/432 and 24/288 bytes (indices/vertices, stride 72) in the
G-buffer passes, not in the flat shadow pass. A packed copy keeps ten vertex places, so the patched vertex shaders stay the same.

**speedtree4.1** (`ST4` in `tree_cull_hlsl.h`): the bucket is `cb0[32].z`, the camera `cb10[8]`; any nonzero `cb11[44].x` gives another view
direction, so the batch is refused then. The standing card is pulled by `min(1, (1.7 - |d.y|)^8)`, the flat one by `min(1, (|d.y| + .3)^1.5)`, both whole
and towards the root. Twelve vertex shader codes; slots {2,5}, with last frame's records {2,6}.

**Shaders that no card can tell apart** (`CardKin`): the packing reads all maps' caches and commits a shader only when one is left. The 4.1 shader of
Caucasus and that of Nevada and the Persian Gulf stream the same bytes for every card, so on these maps it would never have committed. They are now
taken as equal, for immutable meshes of cards only.

**Checked** on WARP (`QV_TCULL_ONLY=1`), DCS's own twelve shaders with all maps' shaders as candidates: packed and culled against DCS's own
draw without a hook, 37 cameras each, every shader output in the targets, depth and stencil: bit for bit. Planted: the 5.1 pull for the flat card (trees missing),
a 4.1 shader taken for a 5.1 one (refused), a mesh that is not cards (not packed).

**Not known until a flight:** the buffer sizes DCS binds for these meshes at run time (computed from the model files; 229 logs of Caucasus with the spread
on say `seen=0`), the counts and the hidden share there. Model estimate of trees in a 110 degree view at this PC's distances: Caucasus 78,000 to
447,000, Persian Gulf 19,000 to 230,000, Nevada under 2,000. The model gives about half to two thirds of what Germany measured.

## Left for later

The flat shadow pass draws the same lists, laid along the sun onto the height map. Ours are separate, so it stays DCS's; its cull needs bounds
from the height map.

## What can kill it

Stencil written on depth fail; the observer's cost over the price; under 80 % of the trees recognised; under 100,000 trees a view on the ramp.
