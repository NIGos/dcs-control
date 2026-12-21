# Scope counters for an own terrain renderer

State: built and tested offline, 2026-12-16 (`dev/scope-counters`, for cand-res3). Never in DCS. All keys 0 by default; observers only: DCS
makes every draw and every call itself, with its own arguments.

Two keys carry them. They use hooks that exist already, so no new place in DCS is written.

| Counter | Key |
|---|---|
| 4 empty items, 2 distant trees, 5 draw order | `[Diag] TerrainItemsScope=1` together with `TerrainItems=1` (`src/scope_counters.h`) |
| 1 freed items | `[OwnCensus] On=1`, two more fields in its `events` line |
| 3 unread compute shader | none: read offline (below) |

They are never on together (one observer on the terrain slots, "one census at a time").

Every number marked [E] is an estimate. The rules were written before any flight and tightened on 2026-12-15 and 12-16 after two read-only
reviews, still before any flight. While `TerrainItemsScope` is on, the other figures of `TerrainItems` are not to be used: they carry its cost.

What both census keys share: an item is known by its address. An address freed and used again between two reads is not noticed. After a
mission event, a jump of the frame number or other view textures all that was read before is forgotten. An item with one draw whose count
is not known (no argument buffer, a GPU predicate) is left out of that frame and counted (`cut`); one with no room is counted too (`over`)
and spoils the window.

## 3. The unread "aux" shader: read, no counter

Question: what does the second producer of the culling chain draw, and can it be bounded? It stopped the empty-item proof: 66-84 false
empties, all from it.

It was never unreadable. The dump of 2026-11-17 (`artifacts/gpu-review/live/shaders`, taken from the running DCS) holds the whole family:

| DXBC | Inputs | Passes where it was bound | In the census of the chain |
|---|---|---|---|
| `b018e02e` (5 levels of detail), `cf6eeaf6` (6), also `579dbaf0` (3), `544fd817` (4) | t7 52 bytes | cascades 0-3, views | S15, S71 |
| `937d8581` (3) | t7 32 bytes, t8 and t9 4 bytes (`surfaceDetails5` hint lists), t102 and t110 (height map) | views only | S125 |
| `17d0fd3b` (8) | t7 64 bytes (the parents) | every pass | S18, ParseChilds |

The match is by inputs and passes, not by a recorded pointer: the census of that day kept no hash for shaders made before it.

- **S15 / S71.** One group of 128 threads; `cb0[0].z` is the number of objects, t7 is a list the CPU writes. Each object passes the tests of
  the main Parse: distance, sphere against the six planes, level of detail by distance, the same append to the main buffer with the same
  bucket. New are only an optional shrink with distance and the number of levels, which the variant fixes. The bound of the main Parse holds
  here too, per object, from bytes the CPU has before the dispatch. The shrink changes nothing in it: all four variants take the size for the
  level, the sphere and the limit from the object before the shrink, and only the drawn axes get smaller (read again 2026-12-16; a note of
  that morning said otherwise and was wrong).
- **S125.** Ground details repeated around the camera: t7 is the pattern (place, size, type at byte 24, `cb0[3].x` elements), the height map
  gives the height, and t8 / t9 only say on which ground a detail may stand. A bound: every level of every type in t7 counts as possible.
  Who writes t7, and how often, was not looked at.
- **ParseChilds** is readable too. The proof only assumed what it does; it can now be checked.

What this changes: the producer is no longer a reason to stop the proof. The other reason stands: the proof took 1.6-1.9 ms and was ready
before the first draw 0 times (a proof that could be: last chapter).

**Is it the same in 2.9.33?** The dump is from DCS **2.9.31** (its own README; an earlier version of this note said 2.9.32).
- DCS's packed shader source (`metashaders.edce`, not opened) is the same file: its date is older than the dump, and its SHA1
  `ff81dc49d7ebb54b6d2de5c17cca9b422275885a` stands in the Steam manifest of the 2.9.33 depot.
- The six shaders are in no cache on disk (`fxo.edcz` with 5,823 different shaders, the two folders in Saved Games, the terrain caches):
  DCS compiles them at run time. So their bytes cannot be compared offline.
- Open: the compiler DLL of Windows changed on 2026-11-20, and `edterrainGraphics41.dll`, which sets defines and inputs, was rebuilt.
- **What cand-res3 has to log: nothing new.** One start with `[Diag] ShaderCatalog=1` (an existing key), then compare the SHA1 of the SHEX
  part. Equal: the same code. Different: it has to be read again before a proof uses it.

| DXBC | SHA1 of its SHEX part |
|---|---|
| `17d0fd3b` | `472fb8b5d536e7701f9844856e7d60865f999fa0` |
| `544fd817` | `e10ab5efb108f53ed57132b6f9ca18c1b56cf512` |
| `579dbaf0` | `ef6a3ff799f50cdbde395c001b989db622aae864` |
| `937d8581` | `ed3b94a233ecb6c04e614e558d5df2cfdece6241` |
| `b018e02e` | `6706dbb5a93c879c3ceb57369425b225a9572245` |
| `cf6eeaf6` | `bd4dd670dd9d0e901b6ab77b25584604f3f2ad58` |

## 4. Empty items

**Void, 2026-12-16:** up to then this counter read the wrong words of the argument buffer (DCS gives the place in 4-byte words, it was taken as bytes). Its
empty items, refills and `empty_ms` of flights 20261216-1002 to -1251 say nothing; item counts and times, trees and draw order do not use that
place. Fixed in `terrain_items.h`; the right numbers are in `empty-items.md`, first chapter.

- **Question.** How many instancer items draw nothing at all, what do they cost, and how many of them have instances again three frames
  later? Three frames stand for the delay of a read-back [E]; one that fills and empties in between is not seen.
- **Decides.** Whether a proof is worth building only for the items that were empty three frames ago, instead of for all.
- **Rule.** `empty_ms` is an estimate [E]: empty items a frame x the mean time of items that were empty at their last read (up to 128 frames
  before). Over the four views, the four cascades and the flat shadows, nothing else; the lower of two blocks:
  - under 0.30 ms: closed for this scene;
  - from 0.50 ms, and at most 20 % filled again at the third frame: the small proof is designed;
  - between, or more refills: stays open, no work now.
  - History alone never skips an item, whatever the refill rate: one wrong skip is a missing tree or house. The rate only says how good the
    candidates are.
- **How.** Frames 0 and 3 of each 64: the instance count of every indirect draw is copied on the GPU (4 bytes each) and mapped later with
  DO_NOT_WAIT. A copy that is not ready waits for the next frame; nothing waits for it. One that is still not there when its buffer is
  needed again is dropped and counted (`lost`).
- **Cost.** [E] 1-2 ms on a read frame (3,000-5,000 copies and state reads), 0.03-0.06 ms on average; 0.05-0.1 ms on average for the
  look-ups of the timed frames. Read frames are in no timing.

## 2. Distant trees

- **Question.** How much of the items and of DCS's own time are the billboard trees, with their own draw hook in and out?
- **Decides.** Whether the first version of the own renderer takes the trees as a class of their own or leaves them to DCS.
- **Rule.** `trees_ms` over all passes with the hook **out**: from 0.50 ms a class of their own, under that they stay with DCS. With the hook
  in, the time holds our packing as well: it is only compared, never added.
- **How.** What is bound at the item's draws, by the same test as the trees' own hook (`vb_spread.h` Identify; buffers of the same size with
  other vertices are no tree). `hook=in|out` is how the hook was set at the start of the frame, not proof that it worked in that pass; with
  `BillboardVbSpreadTiming` on it counts as in. Out is
  `[D3D] BillboardVbSpread=0`, or `TreesByLimit` taking it out; the flight needs a block of each.
- **Cost.** In the figures above.

## 5. Draw order

- **Question.** May the items of a shadow pass be drawn in another order, so that equal ones become one draw?
- **Decides.** Where the own renderer may sort or join items.
- **Rule.** A screen, not a permission. Per pass: at least 90 % of its draws of one and the same kind out of `near`, `far`, `min`, `max` and
  `nothing`: sorting is worth designing there (all into the same targets through the same views, which the log does not say; `min` and `max`
  also need one format). Under that it is closed for the pass. Two kinds never change places with each other. What may then move is only a
  run of draws of one kind with no other draw between them, patches included; that order is not recorded here and has to be checked by the
  renderer itself. `ties` (a colour target, no blending) does not count: two items at the very same depth may swap. Every `fixed` and `ties`
  shader is named in the log.
- **How.** Blend, depth and stencil state, targets and all unordered views, read after each indirect draw. Of a patch only its last state is
  seen; it is listed apart and enters no share. Not looked at: rasterizer state (a depth bias by slope does not depend on order).
- **Cost.** In the figures above.

## 1. Freed items

- **Question.** Does DCS free terrain items on another thread, or while its own item loop runs?
- **Decides.** Whether our code may follow an item's address inside that loop without a guard, and whether a worker may ever.
- **Rule.** One is enough: the guard stays and no worker may hold an address. Both 0 over at least 1,000 freed items, a mission restart and
  the camera away and back: no case seen, which is not a proof. The guard still stays until DCS's own code shows why it cannot happen; the
  zero only says that looking for that reason is worth the time. Fewer than 1,000: no answer. A worker stays excluded either way: it runs
  outside the loop.
- **How.** Both are taken at the start of the free and travel with it. A loop is every terrain pass the census knows: G-buffer, cascades,
  flat shadow, water mask, rivers, decals, height map. Calls before its first frame are not seen.
- **Cost.** A thread number and two loads per freed item.

## When the smoke flight says WORKS

`scope` in `fly-r12-smoke.ps1 -Keys scope` (45 s, Germany ramp), read by `readout_keysmoke.py`. Its on and off lines, no fault, and the last
whole window has all its lines and says `terrain scope self: instrument=OK`. That asks for: 8 frames read and at most 1 in 10 lost; items in
the G-buffer, the cascades and the flat shadows; four G-buffer views told apart; 500 items in both frames of a pair, 100 of them empty; 100
empty items timed; at most 1 in 5 timed items never read before, 1 in 20 drawn twice in a view, 1 in 100 cut; a distant tree; states in both
shadow passes; nothing dropped for room. Otherwise the reason is named.

Changed 2026-12-16 after the smoke flight 20261216-1002, before the scope flight: the flat shadow pass walks its items four times a frame and
they share one column, so "drawn twice" failed there by design. The reader accepts such a window when every repeat is proven to be in the flat
column, and prices that column by its draws (`flat` in the header of `readout_scope.py`). The module still prints FAIL.

`own` (part `census`) has to show the two new fields, or it reads DOES NOT READ. A zero there is no answer in the smoke; it counts only
under the rule above.

## The long flight

Read by `tools/live/readers/readout_scope.py`; what the rules above leave open is fixed in its header, before any flight.

- `fly-r12-scope.ps1 -Trial <package> -Commit <sha prefix>`, one start, about 12 minutes, only after `scope` was WORKS in the smoke with the same
  payload. Test: `test-scope.ps1`.
- Heavy Germany (`heavy_germany_f4.miz`), not the ramp as written here first (changed 2026-12-16, before any flight): the item counts of the paper
  below and of the first version of the renderer come from that scene. Cockpit, view held, frame generation and DLSS 5 off, `TreesByLimit=0`.
- Four blocks of 70 s: `in 1`, `out 1`, `in 2`, `out 2`. `in`: `BillboardVbSpread` as shipped; `out`: 0. The two of a kind are the A/A: a value nearer
  to its line than they are apart is OPEN. A block with DCS not in front for over 10 % of it is not used.
- The same start has `[Diag] ShaderCatalog=1` and compares the six shaders above by itself.
- The freed items need no flight of their own: the census flight (`fly-r12-towncensus.ps1`) with a payload from cand-res3 has the restart
  (block 0) and the camera's trips (the first 600 s of block 3). Give that round with `--census-run`.

## A proof of emptiness that is small enough (paper, 2026-12-16)

The old proof asked for one camera and one frame, so it had to be made between the camera's last move and the first draw: 1.6-1.9 ms, ready 0
times. Asked for a **cell** instead of a point, it can be made ahead of time.

**What is proven.** "No level of any type that could land in this draw's bucket can be chosen, for any instance in any block DCS has loaded,
from any camera within `m` metres." Only the distance bands of the levels, no frustum. So the head may turn freely, and one answer serves
all views with the same zoom factor (one factor for the four views, one for the cascades). A worker makes it for the cell ahead; the render
thread only looks it up.

**Does it find enough?** Counted offline on 32 recorded chains (F-14B ramp, low F-16 flight), m = 25 m, draws proven empty of all draws:

| | proven / all | really empty |
|---|---|---|
| G-buffer, low flight | 562-606 / 943-1,033 | 813-854 |
| G-buffer, ramp | 114 / 275 | |
| cascade 2 | 159-183 / 316-345 (ramp 95 / 202) | |
| cascade 3 | 280-311 / 524-555 (ramp 111 / 224) | |
| cascades 0, 1, ramp | 62 / 161 | |

0 false, but this says little: the types the second producer can write were learnt from the same chains, and its objects are not in the blocks at
all. A real proof has to test them where the CPU uploads them. The margin costs little (m = 0 / 25 / 100: 635 / 634 / 629 draws with a
view's own blocks).

**Cost.**
- Worker [E], from measured parts (1.1-1.6 ms for 1,618 blocks): 6-9 ms a proof for 9,400 blocks, two factors, so 13-18 ms per cell. At 150
  m/s a 25 m cell lasts about 0.33 s: 4-5 % of one core. A block list for the full circle may be 2-4 times as long. Once per map area: 30-45
  ms and up to 38 MB read back.
- Render thread [E]: about 0.1 ms a frame. It checks that every block of every list is one the proof knew, unchanged, and that camera and
  factor are inside the cell.

- Not priced: the watch on writes, the tests of the second producer's uploads, the sampled read-back, reading blocks again after a change.

**Gain after cost [E].** Heavy Germany has about 3,057 instancer items in the G-buffer and 1,638 in the cascades. If 45-60 % of the G-buffer ones
were proven, and 10 % lost because all parts of an item must be empty, that is about 2,000 items a frame with the cascades. Both are guesses for
heavy Germany: the table counts draws, not whole items, and no chain was recorded there.
- Skipped inside DCS's own loop: 0.4-0.7 us each, so 0.7-1.3 ms. Their texture requests have to be made all the same (priced in).
- Skipped inside the own renderer: about 0.4 us each, so about 0.7 ms on top of it. Not to be added to the line above.
- Usable in only 80 % of the frames, at 0.4 us: 0.54 ms. With 35 % of the items proven as well: 0.43 ms, which is not worth building.

**What a wrong answer looks like.** One level of one tree or house type is missing in a ring around the camera, or only its shadow is. Not a
flicker: it stays as long as the cell does, 0.2-0.3 s in flight, without end when parked. What could cause it, and what has to stand against it:

| Cause | Guard |
|---|---|
| Another zoom factor, orthographic mode or distance, light switch, or origin (it moves in 64 m steps) | all equal to the bit, as `empty_region.h` `Inside` asks; the cell ends when the origin moves |
| A write to instances, types, children or blocks after the proof | every way to write them is watched, and the count of writes is compared **again at the draw**, not only when the chain begins |
| Another table bound without any write | the bound buffers are compared at each dispatch of the chain |
| The second producer (`empty_skip_live.h` gives up when it runs) | its objects tested at upload; no answer for a pass in which one was not tested |
| A place in the argument buffer given to another bucket, or a count not cleared in this frame | the record is read again whenever the buffer is written; the clear of this frame must have been seen |
| A block loaded in between, a restart | every listed block known and unchanged; a restart forgets everything |

A sampled read-back of skipped counts switches it off for good, but it can miss the one wrong draw: it is an alarm, not a guard. History
alone never skips.

**Kill lines**, in this order:
1. Counter 4 under 0.30 ms: closed (the rule above).
2. Whole items proven in heavy Germany x 0.4 us x the share of frames it is usable, less every cost measured: under 0.5 ms, not built. This is
   counted offline first, from chains recorded there.
3. Shadow mode (proof made, everything still drawn): one false empty ends it for that pass. No answer before each pass has 2,000 proven draws
   in each of: level flight, loading new blocks, after a restart, with the second producer active.
4. Usable in under 80 % of the frames of a flight, counted per pass: ends it for that pass.

**Verdict on paper: not closed, not worth building yet.** The old reason against it (not ready before the first draw) falls away, because the
answer holds for a cell. What is left is the gain: 0.5 ms at the low end, right at the kill line, before the costs that have no price yet. So no
code now. Next are counter 4 in heavy Germany and, only if that says 0.50 ms or more, chains recorded there and counted by whole items.
`EmptySkip2` had a write watch and skipped nothing in 6,141 frames on 2026-12-08; a fault in how it saw the slots was fixed since, and it has not
flown again. Reviewed read-only on 2026-12-16; the guards at the draw, the second producer and the kill lines come from that review.

**After the scope flight** (20261216-1251: 2.473 ms, view held) the design goes on in `empty-items.md`.
