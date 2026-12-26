# Leaving out empty terrain items: design (2026-12-16)

The design, and since 2026-12-16 the count of step 0; no lever code. It follows the scope flight (`scope-counters.md`, counter 4) and the proof in that note's last chapter; what is written
there is not repeated. [M] measured, [S] read in code or shader, [E] estimated.

**In short.** 2.47 ms a frame go into items that draw nothing. After a proof that is safe, 0 to 1.3 ms of it can be had, 0.6 in the middle [E].
The own rule asks for at least 0.5 ms, and at its cautious price the middle case gives only 0.35. So the next step is a count that can close
it, not a lever.

Reviewed read-only by a second model on 2026-12-16, its claims checked in the code; what it changed is marked (R).

## Correction, 2026-12-16: the empty counts below were wrong

`terrain_items.h`, which the scope counter uses, took DCS's place of a draw's arguments as bytes. It is in 4-byte words, so the hook read counts,
base vertices and bucket numbers of other draws. Shown on the recordings of flight 20261216-2105 (stopped as INVALID, never judged): the same
wrong words give the scope flight's cascade numbers to the item, 171 / 206 / 310 / 382. Fixed, with a test on recorded places.

| | as written below | right [M, 2105, the same items: 3,060 / 1,768 / 827] |
|---|---|---|
| empty items a frame: G-buffer / cascades / flat | 1,853 / 1,066 / 508 = 3,427 | 2,332 / 1,449 / 574 = 4,355 |
| an empty item, mean | 0.722 us | 0.733-0.750 us |
| ms a frame in empty items | 2.47 | 3.2-3.3 |
| filled again at the third frame | 0 of 919,870 pairs | not measured: void, also where section 4 uses it |

- Not touched: the numbers of items and their times. The price above comes from the mean time of all items of a pass in the scope flight and from
  the empty : filled ratio of the recordings.
- **The line of step 0 stays at 2,344 items**, now 54 % of the empty ones. The new price alone gives 2,255-2,308; 0.3 us for a flat shadow item, as
  the low case below has it, brings it to 2,333-2,388. Added: the proven items have to cost 1.69 ms a frame now (2,344 x 0.722 us), each at its own
  pass's price, since one of cascade 0 is worth two of the flat shadow.
- Known before the refly: without the ground details, which is no proof, 2,538 items of 2105 are proven. The ground details' list was cut at 1 MiB
  of 7.1 MB by the recorder, so with them nothing was proven in the views; the recorder now takes lists up to 16 MiB.
- The shares of section 2 (55 % and so on) are of 3,427 and the overlap with the own renderer in section 3 is of 1,853: to be worked out again once
  step 0 has an answer.
- What the longer list costs the recorder [E]: 6 MB more in one GPU copy per recorded view chain, about 1.5 a second, under 1 ms of GPU time in
  that frame; on the render thread only the call, and once a 7 MB buffer for each place in the ring (about 20-35 MB of memory); the rest is on the
  worker and the disk (about 250 MB more a flight). Step 0 has no rule on a time.

## The count flown, and what a skipped item saves (2026-12-16, 22:20)

**Round 20261216-2201: OPEN.** Parked: 2,534 of 4,351 empty items proven, +0.56 ms by the rule, 1.83 ms of DCS's time (1.69 asked), no wrong draw; ground
details cost 4 items. The view did not turn: `[Suite] PoseRotateDps` needs a hook that refuses the installed Quad-Views-Foveated. The refly turns the
head by the rig's capture layer, 60 degrees to each side.

**Round 20261217-0219: GO ON TO STEP 1.** The head turning over 197 degrees: 2,534 items proven (2,517 to 2,534), +0.56 ms by the rule, 1.83 ms of DCS's time, no wrong draw. Places, buckets
and proven set are those of 2201, in another start of DCS. Held against a list made from its parked recordings, the 48 recordings with the head turning had 13 of 13,213 draws at its places filled, all in
chains the live guard refuses; in the chains it accepts, none. So the list alone is not enough when the view turns, and list and guard together were.

**Is it the old NO-GO again? No.** [S] The skip sits in the item call, `MetaMaterial_Instancer2` vt[8], a slot we have hooked for long (`terrain_slots.h`), not
in the list of protected functions. Leaving that call out leaves out DCS's own work: parameters, binders, FX Apply, texture requests, the draws. The NO-GO of
12-06 was the D3D call alone, 0.01-0.03 us, with all of that already done. The price used here (0.72 us a proven item) is that whole call, entry to exit [M].

**What of it would be saved [E]**, from records, instead of the guess of 0.4 us:

| | us an item | from |
|---|---|---|
| the whole call, proven items of 2201 | 0.72 | scope flight's times, hook out [M] |
| texture requests, which must still be made | -0.12 | 6.3 an instancer, 1.6 of them not repeats (views 2-4, round 20261216-1002) [M]; 0.064 and 0.005 us each |
| state the next item then sets itself | 0 to -0.04 | below |
| **saved** | **0.56-0.60** | +0.9 ms by the same rule, where 0.4 gives +0.56; needed for 0.5 ms: **0.37** |

- *The next item.* Empty items stand in runs of 7.5 on average, so only one item in 7.5 has a full one behind it. The same item costs the same after a full as
  after an empty one: 286 items seen both ways, median difference 0.005 us [M, 2201]. In two recorded frames of 2.9.30, leaving out half of the
  instancers in such runs also removes 94-96 % of their share of state changes [M].
- Not covered by this: whether all 6.3 requests reach DCS when `StreamDedupe` is off (then about 0.3 us are left and the line is missed), the first view and the
  shadow passes (requests not counted there), the 0.25 ms of checks, the 80 % of usable frames.
- So the 0.4 is on the careful side, but it is still not a measurement, and the rule keeps it.

**The shortest measurement in flight (design, no code).** One start, parked as in 2201, about 7 minutes, no lever:

1. *What is skipped.* The proven items of round 2201 as a list (place of the arguments, bucket), made offline by `tools/empty_items`. Used only while the tables'
   hashes, the origin and the zoom factor are those of the list and the camera is inside its 25 m cell. So it is the very set the rule counts, and no live proof is needed.
2. *Left-out item.* `vt[8]` is not called; its texture requests are made, as noted when DCS last drew it.
3. *Same image.* In every 8th frame one copy of each argument buffer is read back later: one count other than 0 under a skipped item ends it. Before the first
   block two frames are compared, one with and one without the skip: every remaining draw with the same shaders, bindings, constants and states, to the bit. One
   difference ends it. First the same comparison offline on a recording.
4. *Blocks of 5 s*: 4 without any skip for the noise, then 8 as on off off on. Hook and lookup run in both. Value: the time of the whole item loop (`TerrainPrefetchSpanSec`'s
   clock), so what a neighbour pays is inside; off less on, by the number skipped.
5. *Rule*: saved per item with its 95 % range. All of it at 0.75 / (0.8 x proven items) or more, 0.37 us with 2,534: go on. All of it under: CLOSED. Else OPEN.

It also gives the cost of the lookup. It says nothing about the write watch (step 1) or how often a proof dies.

## What was measured

Run 20261216-1251, heavy Germany, cockpit, frame generation and DLSS 5 off, view held, medians of the two blocks with the hook out [M]:

| Pass | instancer items a frame | empty | us an empty one | ms a frame |
|---|---|---|---|---|
| G-buffer, 4 views | 3,060 | 1,853 | 1.05 / 0.70 / 0.63 / 0.60 | 1.40 |
| cascades 0-3 | 1,767 | 1,066 | 1.23 / 0.77 / 0.70 / 0.58 | 0.81 |
| flat shadow, 4 calls | 827 | 508 | 0.57 | 0.29 |

The rows sum to 2.50: each is a median of its own. Priced by what an item was at its last look [E]. An empty item costs DCS as much as a full
one. 0 of 919,870 pairs filled again at the third frame. **The view was held**, so this says nothing
about a moving head or aircraft.

## 1. What makes an item empty, and what can fill it

An instancer item has up to two parts. Each is an indirect draw whose count is written by the GPU: the number of objects that landed in its
bucket (one type at one level of detail). Empty item: all its active parts have count 0 [S].

An object lands in a bucket only if its distance, divided by its size and the zoom factor, is inside the level's band **and** it is in view. The
proof uses only the band: no object of this type in any loaded block can be in this band from anywhere in a cell of 25 m. "Out of view" is never
a reason to skip.

| Event | Can it fill a proven item? | Signal, read only | Price on the render thread |
|---|---|---|---|
| Head or view turn | no, the view is not in the proof. New blocks come into the list: they must be in the proof already | every entry of DCS's uploaded block list is one the proof knew | a bit test per entry, about 650 (cascades) to 1,743 (a view) a chain |
| Aircraft moves, level of detail changes | only outside the cell | camera position inside the cell | a few compares a chain |
| Zoom, light switch, orthographic mode | yes | those words equal to the bit | the same |
| Origin jumps (64 m steps) | rounding changes | origin equal to the bit; the worker makes the next cell for the next origin as well | the same |
| Sun or cascade limits move | no: they act only on the in-view test [S], while live cascades measure distance from the camera (mode 2) [M] | mode word | the same |
| Block loaded or freed | yes; the block table changes in flight [M] | every write to the four tables and the object buffer goes through a D3D call we can see; it raises one counter | the watch, see costs |
| Other buffers, ranges or constants bound, with no write (R) | yes | what is bound at **this** dispatch: buffer, range, length of the list, constants uploaded for this chain | a few compares a chain |
| A bucket's place in the argument buffer changes | yes | the old watch has no role for this buffer (R): one is added. The place is read from the item at each draw, never remembered by item | in the lookup |
| Counts not made anew for this chain (R) | yes, old counts stay | the clear and every producer of this very chain seen, in order; a clear in the same frame is not enough when buffers are used again | in the chain check |
| Children (objects on objects) | yes | all levels of all child types of a possible parent count as possible | none, worker |
| Second producers: the CPU's list of 20-80 objects, and ground details | yes, they are in no block | the CPU list is tested at its upload. Ground details: the types they can make count as never empty until their bounds are proven | the test of the list |
| Mission change, restart, device change | yes | other buffers, so nothing matches; a restart also forgets everything | none |

Nothing is taken from the terrain visitor, its zone check or the file load functions, neither hook nor clock nor result. All signals are D3D
calls, words of the item DCS is drawing, and buffers DCS uploads.

**The shrink in the second producer (R).** It can shrink an object with distance, and a smaller object could fall into a *farther* band. Read again
on 2026-12-16 in all four variants: the size used for the band is taken before the shrink, which changes only the drawn axes [S]. So nothing has to
be refused for it; the count shows what refusing would have cost. Unknown variants are still refused.

`Inside` in `empty_region.h` also compares sun and view planes, so the cell needs a check of its own without them.

**Any doubt means DCS draws the item.** The counter of writes is compared again at each item, not only when the chain begins.

**History is not a signal.** "Empty for 100 frames" may mean "behind you", and the head can turn within one frame.

## 2. What can be had

| | low | middle | high |
|---|---|---|---|
| whole items proven, of the empty ones [E] | 35 % | 55 % | 75 % |
| frames in which the proof may be used [E] | 60 % | 80 % | 95 % |
| saved per skipped item [E] | 0.4 us | 0.5 us | 0.6 us |
| G-buffer, ms | 0.16 | 0.41 | 0.79 |
| cascades | 0.09 | 0.24 | 0.46 |
| flat shadow (cheaper: 0.3 / 0.4 / 0.45 us) | 0.03 | 0.09 | 0.16 |
| cost on the render thread [E] | -0.25 | -0.17 | -0.10 |
| **net, ms a frame** | **0.0** | **0.6** | **1.3** |

It can also be a loss: the low case leaves 0.03 ms, and the costs are not measured.

- *Proven*: in the recorded low flight 66-75 % of the empty G-buffer draws, as a ratio of ranges; no chain from heavy Germany, no whole items.
- *Saved*: less than the 0.57-1.23 us measured. The texture requests still have to be made (0.06 us each [M, bench]), the lookup costs, and part
  of an item's work is a state change that the next item then pays. Nobody has measured this last part.
- *Cost*: checks at the chains and lookups 0.1; write watch 0 to 0.15, never priced.
- The worker needs 13-18 ms for each cell, 4-5 % of a core at 150 m/s [E].

**What the kill line asks for.** At 0.4 us and 80 % usable frames, 0.5 ms after cost needs 1,875 proven items a frame at 0.10 ms cost and 2,344 at
0.25 ms: 55 to 68 % of all 3,427 empty ones. That is about what the low flight gave for draws. With only the
G-buffer and the cascades it would be 64 to 80 %. The middle case, at 0.4 us and 0.25 ms, gives 0.35 ms: **it fails.** (R)

## 3. What is counted twice, and why the old NO-GO does not settle it

**Own terrain renderer** (census 20261216-1305, its G-buffer net 1.39-1.49 ms, 1.20-1.29 with a 10 % reserve). It takes 4,785 G-buffer items. It
refuses 36 instancers, so about 1,817 or more of the 1,853 empty ones are among its items. Two flights compared by count: an
estimate, not a bound.

| | G-buffer, ms a frame |
|---|---|
| A skipped item is worth to the own renderer alone | about 0.3 us (stock price less own price) |
| A skipped item is worth on top of the own renderer | about 0.4 us (its own price), not DCS's price |
| Own renderer once the middle case is skipped (815 items) | 1.39-1.49 less 0.25 = about 1.1-1.2 |
| Own renderer once every empty item is skipped | 0.8-0.9, under its line of 1.0 |

So the two do not add up, but neither replaces the other at the shares expected here. The own renderer falls under its line only when about 70-90 %
of the empty items are skipped, or 36-52 % if its 10 % reserve is taken off first (R). Its cascades (net 0.26-0.32) overlap in the same way.

**The old results** (`docs/MEASUREMENTS.md`, rows on empty draws):

| Old result | Why this is another thing |
|---|---|
| Skip at the D3D call: NO-GO, 0.01-0.03 us a draw | There DCS had done all the work already. Here the whole item is left out, before its parameters and its state |
| Proof in the same frame: ready 0 times (1.6-1.9 ms against 25-110 us) | It was made for one camera, after the camera was known. A cell is proven ahead |
| Cascades only, 0.72 ms, 0.105 where provable | The second producer was unread, so its chains were given up. It has been read since. It still has to be tested at run time |
| `EmptySkip2`: skipped nothing in 6,141 frames | Its write watch never saw all its slots. Repaired since, not flown: this design needs the same watch, so it is the first thing to show alive |

The 0.72 ms is **part** of the 2.47, not on top of it.

## 4. The proof, step by step

Every step ends the work if it fails. None changes the picture before step 4.

**Step 0, the count** (0a, a recording without new code, was dropped: it could not decide the middle case). Built 2026-12-16, not flown:
`[RtMeasure] EmptyItemsCount` (`src/empty_count.h`) writes what the old chain dump lacked: the draws of each item, the inputs of the second
producers, every block around the camera, also behind it, and the flat shadow. `tools/empty_items` counts offline, m = 25 m, the view not used.
- Go on only if proven items x 0.4 us x 0.8 - 0.25 ms is 0.5 ms or more, so 2,344, and if they cost DCS 1.69 ms or more (see the correction). Another price than 0.4 us only from a measurement.
- One draw called empty whose count is not 0: stop, find the cause. Asked of each recording's own proof and of each proof used for another
  moment or another view direction inside the cell.
- The flight, `fly-r12-emptyitems.ps1`: one start as the scope flight's, parked, then the view turning. The low pass needs a start of its own
  and is left to step 2.
- `readout_emptyitems.py` has the entry rules. Since the correction it compares only the items with the scope flight, not the empty ones; its 33
  windows stay inside the limit of 15 %. Read as a count, that flight gives no data.
- 60 s into the parked leg the rig reads the recordings and ends the start if they are not complete, or not this scene. No rule uses a frame
  time, so a GPU-limited scene is as good as a CPU-limited one.
- What the second model's review of the code changed (12-16): a chain that draws nothing, one in most frames of the old flights, counts as complete;
  a producer with another camera, other tables or a list not read from its start proves nothing; a wrong draw counts also outside the marks.
- Shown beside the verdict, not judged: what is lost if the CPU's list is refused, what the missing bound of the ground details costs, and
  the most there could be.

**Step 1, the watch alone.** `EmptySkip2`'s watch on, nothing proven, nothing skipped. Needed: all slots covered in 95 % of the frames, at most
0.10 ms a frame, writes a frame per table. This also says how often a proof would die, so whether 80 % usable frames is possible.

**Step 2, shadow mode.** The lever predicts at each item and DCS draws everything. The counts come from the counter's read-back (copied after the
draw, read frames later, no waiting), here for one frame in 8 on average, at random: a fixed step can miss a fault that comes
back at the same rhythm (R). Per pass:

| Counter | Rule |
|---|---|
| wrong: predicted empty, count not 0. The count is taken from the buffer and place **of the D3D draw itself**, not from the place the prediction used, and its bucket must agree (R): else a wrong place confirms itself | one ends it for the pass, with item, bucket and cell in the log |
| places: different pairs of bucket and cell predicted **and** checked | 2,000 in each of: low flight, head turning, blocks loading, after a restart, second producer active |
| cells | 50 or more in flight |
| spread (R) | also counted by each new binding of a buffer, each mix of producers, and each passage over a cell edge or origin jump; draws with no count, or under a GPU predicate, prove nothing |
| usable frames | 80 % or more |
| predicted items a frame, lookup time | the gain of section 2 is worked out again with them, 0.5 ms or more |
| planted fault: one level's band narrowed, a write hidden, an unknown block | each must be caught as wrong or refused; otherwise the check is blind and the flight says nothing |

**Step 3, twin check**, in the replay bench: the same recorded frames with and without the proven items, all colour targets, depth and stencil
equal to the bit. Shadow mode says nothing about what a left-out item would have handed on (R): effect values, bindings, constants, also from the
last item of a pass into the next pass. So the state at each following draw is compared too, and the texture requests with their order, values
and number. Kept cascade slices are included. Whatever must be repeated is priced.

**Step 4, skipping**, default off, live key, 1 skipped item in 64 copied and read back; one wrong count switches it off until restart. ABBA with frame
generation and DLSS 5 off.

**These rules tried on this flight.** Its data knows only the simplest prediction, "empty in the last look, so empty now": 0 wrong of 919,870.
Counted by draws, as my older note asked (2,000 per pass), it would have passed after 4 to 12 looks, and it is a prediction that fails at the first
turn of the head. Counted by places it stays at one cell, with no turn, no load and no restart: **no answer**. That is why the rule now counts
places and cells. The cell proof itself cannot be tried on this data, because the log has no buckets, positions or blocks.

## The saving, measured

Written 2026-12-16, 23:00, sharpened 2026-12-17, 01:30, 02:30 and 03:30, after three reviews; all before any flight of it. Step 0 gave a number of items (2,534 parked) and the 0.4 us an item is a guess. Before the watch
and the shadow mode are built, the guess is replaced by a measurement: `[RtMeasure] EmptyItemsSkip` (`src/empty_item_skip.h`), developer payload
only, default 0. It is no lever: it knows one camera cell of one start, leaves the proven items out in blocks of 4 s and ends by itself.

**The list.** `EmptyItemsCount.exe <session> --list <file>` makes it from recordings of the same start: the places in DCS's argument buffer that the
proofs of **all** culling chains call empty (the CPU's object list refused), with their bucket, and each chain's camera and known blocks. One list
for all passes is enough: place and bucket belong to each other one to one, the same in all 80 recordings of round `20261216-2201`. Session `220630`:
522 of 1,076 places, 2,435 items a frame. `--check` holds a list against later recordings: 0 wrong in both sessions, 24,350 draws. The list also names the number of its write watch (below),
each camera's parser layout, which other producers the recordings had, and for each of the 15,487 object types whether it, or any of its children, has a bucket that the list calls empty (209 do).

**The live guard** (`src/empty_item_guard.h`, since 2026-12-17). The offline proof answers for a chain only if the tables, the parser's layout, the
content of the listed blocks and the chain's other producers are those of the recording. While DCS runs the same is asked, at least as strictly:

| What the proof used | Live |
|---|---|
| objects, levels, sub-objects, ground details | the same buffer as at the recordings, read from its start, not writable by the GPU, and not one write to it since; else the proof ends until new recordings. Sub-objects or ground details the recordings did not have: the chain is DCS's |
| block table and instances | a write marks the block, whatever was written; a chain that lists it is DCS's. The same buffers, else as above |
| the list of blocks, b10, b11 | DCS's own upload of it, whole, a new list for each chain |
| the parser's layout of the instances | that of the recorded camera |
| the CPU's 52-byte objects | each type of the last upload, and those an earlier, longer one left behind it, must be one the list knows as harmless; after an upload DCS refused, the old ones count as not known until one as long has come; places do not count. The dispatch must not reach past the last upload by a group of 128; the count in cb0 is not read, so objects left from before the buffer was first seen are not known of (DCS would have to ask for more than it has just uploaded) |
| any other producer: shape, first element, other camera | the chain is DCS's. The same kernel with the same inputs dispatched again after an upload is looked at again |
| that a chain has started at all | d3d11 can hide a dispatch from the hook. How many chains start before each terrain call of a frame is learnt from all frames; a call with fewer is DCS's, and so are the later ones of that frame. Besides, a block list uploaded since the chain's start ends its permission: a new chain comes, seen or not. Objects (52 bytes) uploaded without a dispatch that was seen count as a producer unless all are harmless (all three: `missed=` in the block's line) Objects replaced or let go before any dispatch of them was seen refuse the rest of that chain in the same way, unless harmless. Left open: a buffer of objects never dispatched before, whose first dispatch of all is hidden. A recording is kept only when its whole frame had 9 chains, so that its chain number is the right one, and it names such objects, so that the check after the landing refuses what the guard refuses. |
| an unknown kernel that writes the chain's records, from the chain's start to the frame's last terrain call, whether seen before or not | the chain's remaining calls are DCS's. The recordings look only up to the chain's first draw |

Writes are seen at their source, not at D3D: dx11backend's `DX11StructuredBuffer` and `DX11ConstantBuffer` slots 2 (update) and 3 (map), `DX11StructuredBuffer` slots 11 and 12 (a
counter's value into a buffer) and `DX11Renderer` slots 17, 18, 19, 21, 22 (its copies between buffers). After a copy or a map the content counts as not known [S: the whole code of
dx11backend searched for calls and jumps through D3D's `Map`, `UpdateSubresource`, `CopyResource`, `CopySubresourceRegion` and `CopyStructureCount`, none of it protected. A first search looked
only at functions with unwind data and missed the copies; the second review found them]. The other places write vertex, index and plain buffers, textures and the effects' own constants. Of DCS's modules only dx11backend imports
d3d11, and no slot of the class gives out D3D's buffer. As a cross-check the older capture at D3D's table ends the proof when it sees an update of a watched buffer that did not come this
way. Not covered: a `Map` or copy at D3D by code that has the pointer from elsewhere, and a copy through the recorders' own copy of the renderer's vtable. Writes from another thread than the render thread end the proof.
**Would the guard accept DCS's buffers?** [M] In round `20261210-0810` (2.9.33.31054) the watch of `EmptySkip2` found none of t3, t4, t8, sub-objects, t7, t9, b10, b11 writable by the GPU in
59,926 looks. The ground details' list was not among them [S]: the one writable 32-byte buffer edterrainGraphics41 creates is the grass's, always a multiple of 131,072 bytes; the list has
7,138,912. If one is refused after all, the log says which and why at the first recording, and the first look ends the start.
edterrainGraphics41 writes all the tables through slot 2. The older capture at D3D's table missed some: the block table changed once in round `20261216-2201` without a write
seen, and the camera differed in about one chain of 40. The watch begins with each folder of recordings, on the render thread; only captures of later frames
are recorded, so a block without a mark is the recorded one to the byte. Its cost on a chain is on the ON side; an update of a buffer it does not know
costs about 10 ns on both sides and is charged to the ON side with 20.

**What DCS's item call does besides its draw** (`MetaMaterial_Instancer2` vt[8], read function by function), and what becomes of it:

| In DCS's call | Left out, it is |
|---|---|
| the item's number for the pass, the manager's table and bits | read here from the same places; pure getters |
| early ends: no technique, no number, no count, shader not ready | not left out, DCS makes the call |
| the shader's parameters, buffers and textures | not set; the next item that draws sets its own. Compared in the check |
| streaming: each texture is asked for before it is set (DX11Texture vt[23], size 0) | asked for, the same textures in the same order, read from the item at that moment, through the same slot |
| a texture whose load has finished is exchanged by its view getter | such an item is not left out |
| the technique's record of what to unbind, made when it first ends | made later, when it first ends |
| FX Apply, vertex and index buffer, draws with no instance | left out |
| the state it leaves to what follows | left out only when the next item of DCS's list is of a class the hook sees; in front of another class, and at the end of the list, the item is DCS's. Should DCS pass over the next one, the last item left out is drawn after the loop, unless something was applied behind it. Behind the loop 0x12c6e0 does nothing with D3D; context and view are the dispatcher's own objects, the item is in the renderable's list: none is the loop's |
| counters, allocations kept, lists | there are none |

Refused item by item: another material, texture or binder class, a getter parameter, an empty parameter block, a place not in the list, another pass
object than at the start of the loop. Off for a chain: 25 m, another origin, zoom or projection, an unknown block, whatever the guard refuses. Off with
the key and the kill switch. A place whose type in DCS's table is not the one of its first look is DCS's. Off for the session: mission event, the guard's end, `EmptyOracle` off, `StreamDedupe` off (the requests run through its filter; for the lever DCS
then makes every call itself, and it is the end only after 10 s: the engine key and the test suite take the filter out a moment before the lever), a failed read, a count other than 0 or another bucket
read back (every left-out place, 1 frame in 8 in no fixed step, some frames later, the last ones before the end is said), one difference in the check.

**The control** comes first: each terrain call of one frame is made twice as DCS does it, also where the proof does not hold. If those two differ, a difference says nothing about the items: INVALID. **The check**, before the first block and after the last: each terrain call of a frame, in 4 frames, is made twice in that frame into the same
targets, first with items left out, then as DCS does it; the second stays. Same frame, same camera: nothing has to be held still. Equal to the bit:
each command, binding, constant and argument of each item drawn in both; colour, depth and stencil; shaders, blend, depth, raster and input
state at the end. Texture, sampler and constant slots that differ at the end are counted, not judged: a later pass binds what it reads, or it would
already show what lay there before. Each line names the pass and the depth target, so the reader can ask for all 4 G-buffer views and the 4 cascades.
Uploads inside a terrain call are charged twice, in the call's time and as the hook's: against the saving. Not compared: vertex strides and offsets, targets, viewports and scissors at a call's end. Not seen: what one call leaves for the next call, because the second making starts from the first one's leftovers.

**Time.** Both sides run without the oracle's own part of every draw (its timing and count copies would go with the items left out and flatter the number). The clock stands around DCS's terrain render call on both sides. With items left out it holds guard, lookup, requests and the late last call; the
time of the hooks that test camera and blocks is added, without the measurement's own work at a frame's end (read-backs, log). A product would need a cheaper test, so the number is net and rather too low. Not in it: what making
and renewing a proof in flight costs (steps 1 and 2).

**Rule.** 4 blocks without, then 8 x (with, without, without, with). Saving per quad, one-sided 95 % bound from 8 quads. Lower bound 0.5 ms or more:
**GO**. Upper bound under 0.5 ms: **CLOSED**. Else **OPEN**. One difference, one count other than 0, one failed read: **KILL**. Checks not through, blocks missing,
an end from outside, DCS not in front, under 2,191 items left out without a GO: **INVALID**. Also INVALID, since 2026-12-17: a check in which a G-buffer view or a cascade c0 to c3 was
never compared; more than 0.02 calls a frame of difference between the sides in the judged passes (G-buffer, cascades, flat shadow), in place of 2 % of all calls;
more than 1 in 100 read-backs lost; recordings before or after that lack one of the 8 chains that draw (4 each), cannot be read, or whose own proof
no longer calls every listed place empty. Added at 02:30, also before any flight: the control differs, or fewer than half the calls of a frame had one; a draw called empty by the list that draws in the recordings after it, when the guard saw DCS rewrite a block or table in between or lost sight of the writes, from the list to the end of those recordings, the time between two watches included
(those recordings do not know of it; without a rewrite it stays KILL. The module logs the rewrites up to the end of those recordings; a chain with a type the live guard refuses is refused there too); another bucket at a place of the list; the blocks with items left out have not 9 chain starts a frame in the mean, 0.02 either side (all 80
recordings stand in frames of 9); an end without a reason in the log. Not told apart by itself: a texture that finishes loading between the two makings of a check's call, behind the control, reads as a KILL; such a line is looked at by hand
before the verdict is written down (`first=` names the kind of command that differs first). The start rests 110 s before the recordings: in round `20261216-2201` DCS loaded one more far block (15790) 109 s after it was
flying, nothing in the 125 s after it, and cascade 3, which lists it, could not use the list any more. The second look ends the start when a chain is refused; since 2026-12-17, before any further flight, also when an ON block has `cut=` above 0, when the first check left nothing out in a cascade or the flat shadow, and below 700 items left out a frame (0.5 ms at the 0.72 us an item costs DCS). The 0.02 is from the scope flights `20261216-1251` and `-1112` of the same scene: 35 windows of 10 s with 16.00 judged
calls, 0.02 at most beside it, while DCS's other passes went from 14.8 to 18.1 by themselves; 2 % of all calls would have failed by chance. The line is the one of step 0 and does not move. The frame
interval is reported, not judged. Pairs needed: quads of 11 s windows of the same items in round `20261216-1251` spread by 0.021 ms, so 3 quads would do;
8 (16 pairs) hold a bound of 0.1 ms up to a spread of 0.15 ms. Expected: 2,435 items x 0.56 to 0.60 us = about 1.4 ms, less what the ON side costs.

**Zone check.** Nothing of `tools/symbols/protected.json` is read, hooked or called. Every function named here was shown with the repository's own
disassembly helper, which refuses protected functions, their callers and callees (`symlib.exclusions`); it refused none. The two slots hooked are the
ones that `docs/ROBUSTNESS.md`, "Zone-check evidence", keeps (`terrain_slots.h`); the three of the check are those of `[TerrainHold]`.

Flight: `fly-r12-emptyskip.ps1`, `readout_emptyskip.py`; one start, about 14 minutes. KILL and INVALID end with exit 1.

**Round `20261217-0523`: KILL** (module 7935406a). The control was equal in all 29 calls. The first checked call with items left out (call 12, flat shadow, 216 items, 91 left out and the last
one drawn late) had the same commands, constants, depth and order, but another state at the end, and 5 slots. Nothing was measured; the line of 0.5 ms stands.

- *What it was.* [S] Behind its item loop DCS's render function (0x12c6e0) only counts and ends two scopes, and that end is an empty function: there is no epilogue. All 827 items of the flat shadow's
  4 calls draw (rounds `20261216-1112` and `-1251`, the same numbers of items), so the late item did not stay without effect either. What remains: the list holds materials of classes whose call
  the hook does not see. edterrainGraphics41 has several (VertInstancer2, Instancer21, Compute2, roads, sea, grass and more), each with its own vt[8]. In DCS such an item came behind the last one
  left out and its state stayed; here the late call came behind it. [inferred: the log of that round does not name the items or the state that differed]
- *Reproduced.* The WARP test lets the loop end on an item of a class the hook does not see: the module as flown ends with "another state at the end of a call".
- *Mended.* An item is left out only when the next one in DCS's list is of a class the hook sees (`refused` has a seventh number for the others). So an item of another class finds the state DCS's item in
  front of it leaves, also what it does not set itself (index buffer, blend, raster), and the call ends with DCS's own last item. Items that DCS's loop passes over for certain are looked past: the first two
  tests of the loop read the material's bits of passes (+0x1f0), its technique and the item's byte for it (+0xdc), the same for MetaMaterial, Instancer2, VertInstancer2, Instancer21 and Compute2 [S]; the item's level (+0x24) and an Instancer2 without a number are plain reads too.
  With more than one level in the renderable's list (+0x790) DCS runs the loop again for each: nothing is left out in such a call.
  DCS may pass over the next one for another reason. For that case the hook of
  DCS's Apply, until now in for the checks only, stays in for the blocks: when nothing was applied behind the last item left out, it is drawn after the loop (`late=`); when an item of another class was, it is not
  (`cut=`), and what that one kept may be an earlier item's. The check sees that case; in a block it makes the flight INVALID. The hook runs on both sides; what the left-out items did not run of it is charged to their
  side (0.02 us each, 0.008 measured). When another part takes the slot, the measurement ends. The check compares how many passes of other classes there were, and its line names the state that differs (`end=`, `other=`).
- *What it costs.* The own census of round `20261216-0220` (same scene) counts 1,312 items of other classes a frame in the lists of the judged passes (4 x 120, 4 x 88, 4 x 120) among 19,716, without their
  order. Each can keep one item from being left out, unless DCS passes over it for certain. All of them in front of a proven one: 1,222 of 2,534 left, under the 2,344 that step 0 asks. Evenly mixed: about
  2,365. The seventh number of `refused` in the first check says what it is.
- *Two more, found in the review.* An item that DCS's call draws nothing for no longer stands for the one left out before it. An end while a render call runs waits for that call before the hooks go out.
- *Second fault, same log.* No item of the cascades could be left out: the module knew 8 techniques, DCS has 37 (material +8 to +0x128, item +0x108 to +0x198), and the cascades are number 20.
  Without them the lever could not have shown what it saves. The reader now says INVALID when a check saw no item left out in one of c0 to c3: these passes were never checked with items left out; the same for the flat shadow.
- *Added after Codex's reading.* DCS's own making of each item left out must draw from exactly the places the item was judged by, or it is a difference (KILL).

**Round `20261217-1316`: INVALID** (module bd03c6f4). No time was measured: 0 of 36 blocks. 26 calls of the first check were looked at, 20 made, all equal to the bit.

- *What ended it.* The second look, 70 s after "skip on": the first check was not through. The rig then closed DCS, and the module logged that as a mission event; the reader says so now. The check was late because
  the control waited 57 s for a frame with a 30th terrain call [M]; most frames have fewer.
- *It would hardly have become valid anyway.* `cut=` was above 0 in all 3 cascades and 4 views compared (2, 3, 7; 3, 3, 6, 5); the same in a block with items left out is INVALID. Cascade 3 was refused, and with it the 3 calls behind it
  that start no chain of their own; DCS had rewritten 8 blocks since the recordings (the line does not name the reason [inferred], round `20261216-2201` lost cascade 3 that way). Had it stayed so, the second look would have ended the start for 8 of 9 chains, and the check had never compared cascade 3.
- *What was left out*, against the list made from this start's recordings, instancers a frame [M]:

| call | in the list | left out | of these cut | shader not read | another class behind |
|---|---|---|---|---|---|
| cascades 0 / 1 / 2 | 68 / 106 / 182 | 67 / 103 / 179 | 2 / 3 / 7 | 0 / 2 / 2 | 1 / 1 / 1 |
| cascade 3 | 259 | not made | | | |
| G-buffer, 4 views | 405 / 405 / 330 / 345 | 393 / 393 / 321 / 335 | 3 / 3 / 6 / 5 | 5 / 5 / 5 / 5 | 7 / 7 / 4 / 5 |
| flat shadow, 2 of 4 | 92 / 74 | 84 / 67 | 0 / 0 | 0 / 0 | 8 / 7 |
| flat shadow, the others | 92 / 77 | not made | | | |
| **a frame** | **2,435** | **1,942 of 2,007 seen** | **29** | **24** | **41** |

  The other refusals are items the list does not call empty (`refused`, first number). Idle, number, texture and swap: 0.
- *What could explain the cuts.* [S] The look at the next item misses one test of DCS's loop: MetaMaterial_Instancer2 vt[6] (0xb40d0) also passes over an item when the types of both its levels are not loaded, a bit the module reads elsewhere.
  Such an item counts as "seen behind", DCS skips it, and an item of another class comes next. [inferred for the 29: the log names neither the items nor the reason] An item's own list of conditions (+0x70) can do the same. The correct rule reads the bit and, behind an
  item that is not certain to draw, looks on. Each cut item is then DCS's.
- *How many the correct rule leaves out.* 1,942 - 29 = 1,913 in the calls seen. The calls not seen hold 428: **at most 2,341 a frame**, with no loss there at all (for these calls, taken from several frames; an item refused today because of an unseen one that never draws could be won back, how many is not known); about **2,310 to 2,320** with the losses of their kind [E]. With cascade 3 refused, as in
  this start, at most 2,082.
- *Against the line of step 0* (2,344, set 2026-12-16, not moved): **missed**, by 3 at best and about 30 in all likelihood. By that rule 2,341 items are 0.499 ms and 2,315 are 0.491, 0.5 asked for. Items in front of another class can be had only by proof that
  this class keeps nothing of theirs; the state at the end in round 05:23 speaks against it, without naming the class.
- *What that is not.* Not a measured cost. The line stands on 0.4 us an item, a guess this flight was to replace; the estimate from records is 0.56 to 0.60 (0.79 to 0.86 ms by the same rule with 2,315). The limits of this measurement are 0.5 ms net for a GO and 2,191 items
  for a valid CLOSED; 2,315 is above the second. So the count misses its line by about 1 %, and the saving is unknown.
- *Verdict.* INVALID for the flight, **OPEN** for the saving; no NO-GO. A second model, asked read-only which of the two the rules written before support, chose the same: step 0 was passed on proven items, the measurement has its own rule, and at 2,315
  items the old line needs only 0.405 us an item. Its argument for a NO-GO: the line was fixed, and only a measurement may change the price.
- *Before another flight*: the exact look behind (loaded types, the item's conditions), a control that does not wait for rare calls, the reason in the line "not made", and a list that outlives the rewriting of far blocks in cascade 3.

**The next flight, written before it (2026-12-17, afternoon).** The verdict is the measured time: **lower bound of the net saving 0.5 ms a frame or more = GO**, upper bound under it = CLOSED, else OPEN; the limit of "The saving, measured" above, not moved. The line of step 0
(2,344 items) was missed by the last round and stays on record as missed; nothing in this flight is judged by it. KILL and INVALID as above, the latter also for a check that did not see the 4 flat calls of a frame.

- *The look behind.* Each test DCS's loop makes before it draws an item is now read as it stands in the code (2.9.33.31054, 0x12c6e0 with 0x12c320, 0xb8620, 0xb9210, 0xb40d0; none is in `tools/symbols/protected.json`): the level of the run, hidden by the view or
  the renderable (level +0x24, kind +0x20), the pass bits, technique and byte, for Instancer2 the view's switch +0x8b0, its number and the loaded bit of its two types. Passed over for certain: look on. Certain to draw (loaded, no conditions of its own, something to draw) and of a
  seen class: the item in front may be left out. Of another class and not passed over for certain: it may not. Anything else: the one behind that must hold too. `cut=` stays as the detector of a test that was missed.
- *Calls by what they are.* The nth call of a pass and shading in its frame, not the nth of the frame: the frame has 26 to 30, and places shift. A round ends when every call that any of the last 30 frames had is done. The control may take 15 s, a check 45 s; past that the module ends the start.
  A check every 7th frame; about 25 s expected, the second look comes at 70 s. A call of a judged pass whose chain is refused is asked up to 10 times; the line "not made" says why.
- *Blocks DCS rewrites.* The list carries DCS's tables of objects, levels and sub-objects. The guard keeps what DCS writes into a block; the worker runs the proof's own test on it (each recorded camera, 25 m around it, without the frustum), and if no proven place can be filled the block is
  known again. Until then, and if an instance of it was never seen, the chain stays DCS's. `block_fits=`, `block_fits_not=` count them. The reader's tool judges the blocks of the recordings afterwards the same way.
  On recordings there are: in round `20261216-2201` the list made parked could be used for 0 of the 6 later recordings of cascade 3, now for 6 of 6; in the turning round `20261217-0219` for 2, now 5. 0 draws called empty had a count in either, and by their own listed blocks
  0 were possible.
- *Review* (one reader who had not seen it, code and disassembly; nothing that stops the flight). Taken in: a call is checked only after its own control; a block leaves items out only in calls a check compared (`unchecked=` counts the others); each of the 4 G-buffer views
  and 4 flat calls must have had an item left out in both checks; `cut=` in a block is the total, so that one is not rounded away; a MetaMaterial is certain to draw only with the number it hands to its shader (+0xd8). Left: a call is told by pass, shading and number, so a rare call that comes first
  in its frame takes the place of the next one; the proof, the counts read back and `cut=` cover it. DCS draws some items before its main loop (0x12cd6f); whether one of them is also in the list is not known, `cut=` would show it.

**Ported onto 0.7.8 (DCS 2.9.34), 2026-12-21** (`dev/empty-skip-078`, from `dev/empty-skip-measure` e734932d; nothing of the rule above moved, the reader is the same file, 7216e5b0430c88d4).

- *What 2.9.34 changed for it.* Nothing found. Its terrain module is the same code as 2.9.33.31054's, dx11backend and metaShader are unchanged; the offline tests find on the installed 2.9.34 the four classes with their getter, the eleven slots of dx11backend the guard watches, the item call, and every place of the resolver (the census's 17 added ones included) where this build knows them. The places of "the look behind" (0x12c6e0, 0x12c320, 0xb8620, 0xb9210, 0xb40d0) are in that unchanged code.
- *Why about 2,315 and not 2,344, checked again against the module's log of round `20261217-1316`.* The table above comes from the first check's lines (`left_out`, `cut`, `refused`, numbers 4 and 7): in the list = left out + shader not read + another class behind, call by call (68 = 67 + 0 + 1 ... 74 = 67 + 0 + 7), 2,007 in the calls seen, 1,942 left out, 29 cut; the calls not made (cascade 3, two flat calls) hold 259 + 92 + 77 = 428 by the list, 2,435 in all. 2,344 is not a count of anything: it is where step 0's price line crosses 0.5 ms (N x 0.4 us x 0.8 - 0.25 ms = 0.5 ms gives N = 2,343.75). The correct rule gives every cut item to DCS (1,913 in the calls seen) and, behind an item of another class not passed over for certain, leaves nothing out; the 428 unseen can add 428 at best (2,341) and, with the losses the seen calls had (94 of 2,007, 4.7 %), about 408 (~2,320). So the gap of 30 is the 29 cut items plus the refusals of the same kind expected in the three calls not seen; nothing in it is a fault of the count or of the reader.
- *The line of step 0 needs nothing.* It was a gate to go on to a measurement, set 2026-12-16 on a guessed price of 0.4 us; it is missed by about 1 % and stays on record as missed. The measurement has its own limits, written before it: 0.5 ms net with its 95 % bound for a GO, 2,191 items a frame (9/10 of 2,435) for a valid CLOSED, 700 below which the line cannot be reached. 2,315 is inside them; the flight decides by the time. No reader fix: the reader was read against these numbers and holds them.
- *Codex's reading of the port (2026-12-21, read only; each point checked in the code before it was taken).* No dropped or doubled wiring, nothing installed or written with the keys at 0. Mended in the module, nothing in the rule or the reader: (1) the guard could break off after a chain was taken and the skip went on leaving its items out until the worker's next look; now `Render` and `Item` stop at once (`eiguard::g_brokeOff`); (2) an item whose texture request failed was left out all the same; now it is DCS's; (3) the block's `cut=` lost what came in its first half second, the rule asks for its whole; (4) "the places of an item left out" took an offset alone; now each draw must be indirect and from the pass's own argument buffer; (5) the shared item slots of `terrain_slots.h` were not looked at, and the end for a slot another part took read as KILL in the reader, against the rule's INVALID for a cause from outside: both now end with "a vtable slot was taken by another part" (the reader's `OUTSIDE`). Not taken: a late item whose inputs moved has its constants not compared (`moved=`); the targets, the commands and the state at the end still are, and in round 1316 it was 0 everywhere.

## 5. The hook, and the order of cascades 0-3

The hook for both exists: `terrain_slots.h`, the item call. Today its contract is "call DCS's function exactly once". A skip needs "once or not at
all, and then make the texture requests"; only one user may have that right, and a census must see the decision.

Order c0-c3 **cannot simply share it**. The item call sees one item at a time, so a sort must hold items back and draw them at the end of DCS's
loop, from the loop hook in the same file. Then everything the loop sets between items has to be known, held or repeated, also the 4 patches in
cascade 3. Shared would be the pass and target test, the place of the arguments and the write counter. It is a lever of its own.

Nor is it worth it now. "100 % far" says that the order *may* change, not that this saves anything. With every empty item gone, 701 items would
remain in the four cascades, 0.51 ms in all [E, at the full items' own price]; in the middle case about 1,300 (R). A sort can have only a part
of their time, and nobody has priced which. The patches were judged only by their last state. It belongs
into the own renderer if that is built.

## What is asked for

Step 0 is flown, parked and turning (GO ON, 2026-12-17). Next: "The saving, measured", one start, about 14 minutes; with a GO, step 1.

**Round `20261221-1318` (2.9.34): INVALID**, "the check took too long", 0 blocks of 36. The control went through (30 calls, 13:24:44-48, all equal); then no line for 40 s. Cause, in the module: DCS starts a cascade's chain inside its first call (shading 15), and the check read the chain after the call, so that call's tries went back to 0 each time; as the first call of every frame it took every check slot and the round never ended. The call could also count as compared without a comparison. Fixed on `fix/emptyskip-check-stall`: the chain as it stood when the call began decides (test "a call inside which DCS starts its chain ..."). Nothing of the rule or the reader moved.

## The lever: `[D3D] EmptyItemSkip` (2026-12-21, `dev/empty-items-lever`, not flown)

Round `20261221-1400` (F-4E, 2.9.34) saved 0.9-1.2 ms of render thread a frame parked with 0 differences, but the measurement needs a list
made by `EmptyItemsCount.exe` from recordings of the same start and the oracle's developer keys. The lever (`src/empty_item_lever.h`, default 0,
live) makes its own list and runs the measurement's hooks without end. App: "Leave out empty terrain items" (Individual optimizations,
shown with Developer options or while on); written only with Skip duplicate texture requests and Faster terrain and shader paths.

**How.** (1) Record: the oracle captures every culling chain, one a frame, into memory (`empty_count.h LeverJob`: the bytes the files would
hold) under a new write watch; meanwhile the render thread notes the type DCS's table has at each place of the items it sees. (2) Prove on
the worker with the offline tool's code (`src/empty_item_proof.h MakeList`, moved there from `tools/empty_items/count.h`, which now
includes it) for `EmptyItemSkipMove` metres (default 250) around each recorded camera. (3) The render thread takes the list at a frame's
start, outside any call; the first list of a session gets the full check (control plus 4 rounds), every later one 1 round. (4) Run: every
frame; each left-out place is read back one frame in 8. (5) Again: a new recording when more than half the chains are refused for
cell/origin/block/written for 3 s while the camera has stood still for 3 s (at most every 20 s); after a mission event (a load or restart:
the list goes, never the lever) and after the guard's end, once the scene has run 20 s. Zoom refusals stand aside and are named per call
(pass/shading/nth) in the run line.

**Ended for the session** (`KILLED`): a count other than 0 or another bucket read back (by the buckets of the list the copy was made with),
a read-back lost or not made, any check difference, other slots at a call's end or a moved late item (the measurement only counts both; 0
in every check flown), cut > 0, a read fault, a texture request failure, StreamDedupe off, a vtable slot taken. **Not started**: a measurement
key of the empty items, StreamDedupe off, ShaderFast or ChainFast off, TerrainHold, another observer of the
item slots (the terrain census, the own terrain renderer).

**Codex review (2026-12-21, read-only) and what was done.** Items kept the chain's permission after a chain started inside the call: the call
now holds the chain serial and stops leaving out on any change. Place types learnt at first use: learnt only while recording, unknown or
two-typed places are DCS's. End-slot differences and moved late calls only logged: latches in the lever. Read faults collapsed into refusals:
a fault flag ends it. Judgments of rewritten blocks belonged to no list: keyed by the list's id, cleared at adoption (lock-free request, taken
at the guard's next locked step). Read-backs judged against the list in use: each copy keeps its buckets. The radius is carried through
`MakeList`/`Fits`/`Usable`.

**Found while building it.** The oracle groups each chain's draws into items in its own hook of the Instancer2 item slot; the lever holds that
slot (`terrain_slots.h` has one observer), so while it records its observer does the same grouping (`empty_live.h ItemAround`), and the
oracle leaves the slot alone from the lever's first tick (`eiskip::Ask(on, lever)`). The list is taken inside a chain's callback, where the
guard's lock is held: adoption only asks, and the guard clears its judgments at its next locked step (a test deadlocked on the first version).

**Radius, on the 32 parked recordings of round 20261216-2201 (CPU only, 0 wrong draws at every radius):** 25 m 2,435 items a frame, 100 m 2,334,
250 m 2,100, 500 m 1,906, 1,000 m 1,541, 2,000 m 1,170. 250 m keeps 86 % of the items and lets a taxiing or hovering aircraft keep its list
longer; a fast aircraft leaves the cells and the lever stands aside (v1 is a parked/taxi/hover lever).

**Cost (expected, to be measured).** Running: the guard's hooks (0.32 ms watch in round 1400 against 0.045 ms without) and a 1-in-8
read-back; recording bursts of 3-8 s with the oracle's captures and about 66 MB of block reads; the proof ~0.5 s of one worker core, ~130 MB
while it runs. The proof runs on the module's worker thread: its other ticks wait that long (once per recording).

**What a flight must show.** `fly-r12-leverson.ps1 -EmptyItems` (rule `specs/leverson_soak_emptyitems_20261221.json`; about 26 min, one start):
no KILLED, no slot taken, every check diff 0, a new list after each mission load and items left out after the last, tree cull identity checks
beside it. Then a parked A/B of the frame time with the lever against without (the measurement's net time is the reference).

**Later, not done: the tree cull (`tree_cull.h`) and this proof.** The tree cull dispatches its compute cull before large batches of packed
distant trees; those are billboard draws (`bb_pack.h`), not the terrain instancer items this proof covers, so the proof says nothing about them
today. Sharing would need the proof extended to the billboard path; left for later.

**In flight: `notes/empty-items-flight.md`.** Lists along a predicted path (list v5: a reach per place, a path and an origin slack per
camera), `[D3D] EmptyItemSkipFlight=1`, default off; offline 88-92 % of the parked count kept on the path at 500 kt low, not flown yet.

**Round `20261223-0653`: the third class ended itself after 12 s** ([D3D] EmptyItemSkipVert). `third class: off for this session: the check: diff=0 order=0 blind=0 rows_other=0 moved=0 end=vb0`, call 16, flat shadow. Same draws, same image; vertex buffer slot 0 was another one when the call ended.

- *Cause.* [S] An item's vertex streams are its own (GeometryBinder's sub-item, +8), and a draw sets as many slots as it has streams (setVertexBuffers 0x1ad10); without any it leaves what stands there. The last item of a run was DCS's, but an item with fewer streams than one left out before it does not bring that one's buffer back. [inferred: the log names the slot, not the items]
- *Mended.* An item is left out only when one behind it in its run, drawn for certain, binds every slot it binds (`Covers`): same shader, the same technique of each level, as many streams, no buffer of the shader missing. That one is DCS's or is covered in turn, so the run ends with DCS's own bindings. `another_shape=` in the `vert` line counts what this costs; it has not flown.
- *The check* now compares stride and offset of the 32 vertex buffer slots too.
- *Tests* (`QV_EMPTYSKIP_ONLY`): ten lists of mixed shapes, each made twice and compared; four planted calls that bind more than their items say (slot 0 as flown, only the stride, slot 1, a texture) are seen by the check. The stand-in's draws had bound slot 0 for every item, which hid the fault; they now set the item's own streams only.
- *What no count or flight has reached for this class:* its read-back during the blocks (the round ended in the first check), its records once DCS rewrites the table, the calls behind number 24.

**Round `20261224-0430`: the same end again, with `Covers` in** (`third class: off ... end=vb0`, all else 0; fix on `fix/third-class-end`, not flown).

- *Which call* [inferred from the order of the log]: 16, the flat shadow of the first view (shading 4), as in round 0653. In both logs 13-15 and 17 come around the line, 16 itself comes behind it, made again without the class (104 of 189 items left out, equal). Call 8 has no line at all, in the control neither, so it is not the one. The
  cascades and the first G-buffer view had passed with the class seen.
- *Not DCS's own.* A verdict that speaks against the class needs the call made five times and DCS's own two calls around it equal in everything, slots included (`Verdict`); where they differ it was always "not judged".
- *How DCS binds* [S, 2.9.34, by the bytes]. The entries at a sub-item's +8 are vertex elements, not streams: {stream, number}. GeometryBinder 0xc3405 leaves out one whose number is -1; DX11Shader vt[37] 0x1dd90 puts a buffer on the shader's list once, however many elements it has. The list lives in the shader and is emptied by the first thing put on
  it behind a draw, or by the index buffer call (0x1a9c0, 0x1dfd0) that setupParams (metaShader 0x723a0) ends with when the item has the word +0xa8. A draw with an empty list sets no slot.
- *Cause* [likely, not certain]. `Covers` counted every element. An item whose elements are all unused counted as one that binds slot 0 and binds nothing, so the one left out in front of it was the last to set the slot. It gives this line exactly (`diff=0`, only vb0) and it is the only way found in the code that does; that such items stand in the flat shadow is not
  seen in any recording: none holds them.
- *Mended.* `BindsOf` reads what the code reads: the elements used, the buffers they are in, whether the item sets a list of its own. An item is left out only for one behind it with as many slots, the same kind of list, and an index buffer if it has one; and not at all when one that may be drawn in between would draw with the list it leaves (`Hangs`). A sub-item missing for
  any binder: not certain to draw. What this costs is in `another_shape=`; it cannot be counted offline.
- *The log names it.* When the class is dropped: `third class: failed in call=.. pass=.. nth=.. shading=.. items=.. left_out=.. of_the_class=..; dcs against dcs: ..`, whose item each vertex buffer 0 is, and the last ten items: slots, elements and buffers as judged beside what DCS's draw had. `items do not bind what was judged` (8 lines at most) names an item the rule reads wrong
  even where the call's end is equal: if that line comes, the rule above is wrong. Where DCS's own two calls differ the log says that it does not count against the class.
- *The drop for the session stays*: a second difference would mean the rule is still wrong, and then no call is safe by one check.
- *Tests* (`QV_EMPTYSKIP_ONLY`): the stand-in now binds as DCS's code does, by the item's bytes and with a list per shader; eight more shapes, each made twice and compared. With the old count the case of the two rounds ends in `end=vb0`.

**Round `20261224-0944`: the third drop, and what it says of the lever itself** (fix on `fix/third-class-end2`, not flown).

- *What the log says* [M]. Flat shadow of the first view: DCS ends with item 119's vertex buffer, we with item 118's. 119 is an Instancer2 item we left out; none of the 104 items behind it sets a slot.
- *Why not without the class.* Not another comparison: both checks are the same code and compare all 32 slots with stride and offset. Another set of items: with the class seen 106 Instancer2 items are left out in that call, without it 104. With the key off the same call ended equal (`end_slots=0`), which it could not have with 119 left out,
  so 119 was DCS's there. Likely how [inferred]: behind it in DCS's list stands an item of the third class that DCS passes over because no level of it is loaded. Unseen, that class makes the item in front DCS's; seen, its bits are read, it is looked past, and the next Instancer2 item drawn for certain lets 119 go.
- *The fault is the lever's, not the class's.* [S, reproduced on WARP] The rule for Instancer2 items asked only that the next one be drawn, taking it that a draw sets the vertex buffer. A draw sets as many slots as its item has, down to none. Two lists with no third class in them end in
  `KILLED: the check: other slots at the end of a call` with the rule as shipped in 0.8. In flight it was never seen: no check line of any round without the class has a slot that differs (about 19,700 lines, 2,423 of flat shadows; one more, round `20261217-0523`, was the fault mended then). Not covered by that: the view and cascade parts choose other items every frame, and a block is not checked for its end.
  What it could do to a picture: only a later draw that reads slot 0 without setting it would notice; none is known.
- *Mended.* `SetsSlotsOf`: an Instancer2 item is left out only when one behind it, before any of an unseen class, is drawn for certain and sets at least as many slots; past 64 drawn ones it is DCS's. That one is DCS's or has such a one behind it again, so the last item of a call to set a slot is always DCS's, for all classes together.
  An item whose list cannot be read, or one in between that would draw with the shader's list as the item left it, makes it DCS's too. Nothing is bound by us. The other way, binding DCS's last buffer at the end, was not taken: it goes around DCS's own class.
- *Price.* 12 to 18 ns an item left out with all in the cache (test, CPU), so 0.02-0.04 ms a frame at 1,500-2,000 items, more with cold memory; and the items it gives back. Line `bound frames=.. dcs_for_a_vertex_buffer=..` counts those; no recording can.
- *Not covered.* An item without vertex elements and without an index buffer word draws with the list its shader has; if one stands behind the item that sets the slots, and the item left out had put that list there, it draws with an older one. Instancer2 draws are indexed, so none is expected; a check would name it as another command.
- *Tests* (`QV_EMPTYSKIP_ONLY`): the round's order with the class, without it and without any item of it; two slots before one; a list not read; 150 lists of both classes in any order, each made twice and compared; a planted call that sets a slot its item does not name ends the lever, and the log now names the item (`other slots at the end:`) for the lever too.

**What the third class can gain, from the checks of rounds 0430 and 0944** (heavy, parked). Left out of the class = left out, less the Instancer2 items not refused:

| cascade 0 / 1 / 2 / 3 | G-buffer, first view | flat shadow, first view | a frame, the other three views taken as the first [E] |
|---|---|---|---|
| 10 / 11 / 10 / 7 | 11 | 1 | 86 of 727, of 389 empty |

At the prices of round `20261223-0534` those 86 calls take 0.080 ms whole. A call left out does not save its whole price: the Instancer2 items saved 0.37-0.48 us each by the engine's own split (5 flights) at a price of 0.72. The same share here is 0.04-0.05 ms, and the class pays more looks for it (8 for each one left out, not 1.5 to 3)
and read-backs of its own. So heavy and parked it is at or under the 0.05 ms that count [E], not measured. Low flight: 322 empty of 371, 0.226-0.252 ms, and no check has ever run there with the class seen: nothing is known of how many can be left out. 0.05 ms would need about 120 of them.

**Flown with the mend.** `20261224-1059` (key off for the class, long route and restart): PASS, all 274 last compares equal, `end_slots=0` in all 722 lines, `dcs_for_a_vertex_buffer` 0.1 a frame. With the class: `20261224-1210` heavy parked, net -0.036 ms a frame [-0.073, 0.000], 3,090 left out with it and 2,997 without;
`20261224-1226` low flight -0.015 [-0.046, +0.015], 1,197 and 1,147. It was not stopped, and gains nothing: the reader says OPEN, the pilot's rule (virtually nil is left alone) closes it as NO-GO. The key stays 0.
