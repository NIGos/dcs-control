# Terrain items on workers: who owns the memory, and what a worker may read

2026-12-14, DCS 2.9.33.31054, `dev/terrain-workers`. The worker observer of 075aaac0 was
withdrawn unflown. What is built instead is the census at the end of this note (`src/terrain_hold.h`). Its first form (frame to frame checks, task pump and
gc counters, upload census) was cut down on 2026-12-15 after a safety review; the points below that only that form needed are kept as study.
[S] = read in the disassembly (unload / destructor side only), [I] = inferred, [?] = open.

## Design

1. Ownership: the engine gives a worker none. A list record holds a raw item pointer: `~TerrainRenderable` (edtg41 0x12ba90)
   frees the list arrays and releases nothing per item [S]; renderables lie by value in the graphics object's vector [S].
2. `ITerrainGraphicsImpl4::gc` (0x108c20) queues its work with `ed::push_render_thread_task` [S], so eviction runs on the render
   thread [I: the per-file calls it makes were not followed]. A worker can therefore lose an item between a check and a read.
3. Rule: a worker never holds an engine pointer it may dereference. Addresses are identity numbers only. This replaces the walk,
   the headers, the instance manager calls and the reread of a closed frame's renderable.
4. The only copy point is the render thread inside DCS's own call, with that renderable or item as DCS's argument. DCS follows
   the same pointers there, and the thread that runs gc is the one that is busy in the call.
5. Item packet, by value, at DCS's item call: the commands DCS issued (the witness's capture), constant bytes, requests, and the
   shallow fields that decide them. Every D3D object in it is AddRef'd on the render thread: that reference is the ownership.
6. Packets are learnt under a budget per frame (about 64), refreshed in rotation, and dropped on gc, mission change and unload.
7. Workers build and finish the lists for frame N+1 from frame N's copied list order and packets. No engine memory is read.
8. At the entry of DCS's call in N+1 the render thread compares this frame's records and the items' few changing fields with the
   copies. A difference cuts the run: DCS draws it. This is per-item work on the render thread, and its price is measured.
9. Price [estimate, not measured]: check 0.10-0.25 us per item. One cascade family: 1,638 x (0.750 stock - 0.134 execute
   - 0.064 request - check) = 0.49-0.74 ms, less 0.06-0.20 ms for lists and calls: net about 0.3-0.7 ms. The GO line is 0.4.
10. Stop rule: if the measured check is over 0.30 us per item, or a moving head breaks most runs, this family is closed.

## What this costs the idea

The plan was "every per-item decision on workers". That part cannot be made safe on this evidence: the comparison at the call has
to stay on the render thread. W-3's full check cost 1.646 ms for 2,333 items (0.71 us each) and left no gain. This one is smaller
because the deep inputs (shader parameters, texture set) are not compared. They can change without being noticed, so the
witness must show 0 false hits for them; the memory is safe either way, the picture is not until that is shown.

## Rejected

- Workers reading this frame's lists from the first pass on: needs a wait of the render thread for a preempted worker before
  gc, the next parse and unload. A worker cannot be proved out without one.
- The render thread copying this frame's lists at the first pass: earlier, and it would follow head motion. It needs two proofs
  that are missing [?]: that an asynchronous parse (vf2 can use `ed::push_urgent_task` with a barrier [S]) is always waited for
  before the first pass, and an engine root that gives the live renderable vector. A `_Ref_count<TerrainRenderable>` exists, so
  some renderables may also be owned elsewhere.
- SEH, epochs, header signatures: they detect some changes after the read. They prove nothing.

## The two open points, settled on the 2.9.33.31054 disassembly

**Does DCS's own item call read every field the check touches?** Yes for the item, the material and the pass, after three changes.
- Patches (MetaMaterial vt[8] 0xb99e0, vt[6] 0xb9210): material +8+8*index, item +0xdc+index, +0x24, +0x58, +0x48 (a view, passed on as a
  pointer), +0x50 and 8 bytes behind it only if the material has that variable (+0x170), +0xd8 [S].
- Instancer2 (vt[8] 0xb4180): item +0x108+4*index, +0xb0, +0xb4, +0xb8, the instance manager's five buffers, and per LOD count and
  arguments only if it has instances there [S].
- Two inputs the first check did not have: the technique selectors of the pass (+0x328 and +0x350 of the object the context gives,
  index 0 only, 0xb85d0 / 0xb9abd), and the buffer LOD 1 gets (+0xc8 of the dispatch's second object, 0xb4473). Both are in now.
- The third change: the check follows a pointer only where DCS's call follows it (count and arguments of an empty LOD, the 8 bytes
  behind +0x50).
- Binder inputs are those of the recorder's earlier study (the header of `terrain_rec.h`, tag `archive/2026-12-25/before-cleanup`). The binders' own render functions are not
  hashed by the resolver: the classes are, by name. [?] The census's witness is the test of this part.

**Can DCS run render thread tasks inside a terrain call?** No path found. In the seven modules looked at, three functions call the pump (edtg41 0xddca0,
Visualizer 0x181700 and 0x19efc0). From the item calls, the binders, the shader, the textures and the three renderer functions (172
roots, 1,044 functions) none of them is reached by direct calls, imports or callbacks [S]. The one way to the pump in that module set
goes through the texture manager's timer call (vt[7]), which is not on the item path by type [I: virtual calls were judged by the
class of the object, not proved]. Independent of that: DCS's own loop holds raw item pointers across these calls, so an eviction
inside one would break DCS first [I].

Neither answer makes the copy unsafe.

## The census (src/terrain_hold.h, [TerrainHold])

One question since 2026-12-15: what share of the commands of the later G-buffer views is the same as in an earlier view of the same frame, in runs a replay
could use. Six vtable slots: the terrain render call, the item call of both materials, FX Apply, the renderer's draw and indirect draw. The frame boundary
(`diag_kit.h`) and the streaming request hook (`tex_bind.h`) are the payload's own. The rule is in `tools/live/readers/readout_thold.py`, written before
any flight. The recorder and its binder census are out of the source (tag `archive/2026-12-25/before-cleanup`).

The first three slots have one shared hook, `src/terrain_slots.h`; the census is its observer, and only one observer is taken at a time. `[D3D] TerrainPrefetch`
and its timer use the same hook and must be off: frames with either on are counted and the reader says INVALID. Checked against the first review: the observer
is a constant, never freed; it has left only when no call is inside the shared hook nor inside ours, also when the hook itself was taken out meanwhile; a slot that
does not hold the verified function is refused, and one that changes between the check and the write gets back what was taken out.

Out of the build, not only off: the import slots of edCore's pumps and the decoding of their queue, the gc slot, the constant buffers of objects
seen in earlier calls, DCS's getters, the upload census, the frame to frame checks and their copies.

- **What is read.** Only what hangs on the arguments of the call that is running: item and material at the item call, the pass block and its dependencies after
  DCS's Apply, the renderer's context and shader after its draw, D3D's own getters. No address kept from an earlier call is followed, and no function of
  DCS's is called. A frame is judged at its end from copies.
- **Who may write.** Every hook reads one atomic flag first. An item, Apply or draw hook works only inside a terrain call that the render thread's own hook took,
  through pointers that exist per thread. At DCS's exit the flag goes down before anything else is torn down, and nothing sets it again. If a hook has not left
  in time, its state stays and nothing is installed again.
- **Views** are told by the identity of the bound depth texture (`terrain_items.h` ViewMap). A frame counts only whole, its four views in order.
- **Witness.** Every binding with stage and register, every state block (what a pass leaves unset is read from the context at the draw), draw arguments in
  32 bits. UAVs, tbuffers, own targets, compute, a left over shader or a range past the last register: refused, never equal.
  Of a constant buffer the D3D buffer, DCS's object, its size and its bytes are compared. A differing word that equals an input in both views counts as explained only when
  it is no small integer and no round number.
- **Runs** come from frames captured whole, one in 64 in random order, and end where an item fails. Time and lookup are taken in other frames;
  the price is that of the items in the lists of the last captured frame.

**Not observed**, and said with every verdict: where a constant word comes from that equals no input of the call (one value per view is a hint, no proof); tasks and gc
requests between the views; uploads. A GO is a GO to a prototype that has to prove these.

## Reuse across the views of one frame

The idea: an item drawn in one view is drawn again in the next views milliseconds later. Pay for its preparation once per frame.

**Can a gc or another render thread task run between the views?** No path found [S, direct calls and vtable slots only]. A gc request
only queues a task (point 2 above); the task runs in one of DCS's pumps. All callers of the pumps in the installed modules:
- `ed::make_render_thread_tasks` (edCore 0x24350): Visualizer's frame start handler (0x18c9e0), SceneManagerRenderGraph vt[17] (through
  0x19efc0) and its destructor; edtg41 0xddca0, reached only from ITerrainGraphicsImpl4 vt[1] (load) and vt[2] (the update once per frame).
- `ed::SyncTaskQueue::proceed` (edCore 0x37b40): edtg41 0x138a50, 0x139510, 0x139650 (load, update, openTerrain's callback) and 0x1397c0
  (ClipmapLoader, its own queue); inside edCore also `try_wait_all_pools` and two others (0x4ac40, 0x4d2d0).
None is a render pass. Open [?]: when in the frame vt[17] and ClipmapLoader vt[5] are called, who reaches edCore's own callers, and other modules
than those in `bin`. The census does not count them (the first form did, through three import slots).

**What was already known.** FocusTwin replayed the periphery's items in the focus view of the same eye; it was shelved because taking the commands
cost as much as it saved (404-433 us per pass of about 745 items, 0.56 us each). New here: three later views share one taking, not one.
Items and DCS's price per G-buffer view, flown 2026-12-08 on 2.9.32 (heavy Germany): periphery L 1,551 for 1.83 ms, periphery R 1,582 for 1.31,
focus L 1,131 for 0.82, focus R 1,169 for 0.82. The last three: 3,882 items, 2.94 ms.

Desk estimate [arithmetic on those, every item reusable]: 2.94 - 0.52 (replay) - 0.87 (taking) - 0.12 to 0.39 (check) - 0 to 0.25 (requests) -
about 0.2 (lists) = 0.7 to 1.2 ms. The line is 0.8, so it passes only if nearly everything repeats, in long runs. The cascades cannot reach it:
all their items together cost 1.2 ms. An older capture (R120b, F-4E) had 100 % of the focus instancer draws and about 84 % of the patches
equal to the periphery's of the same eye.

Left eye against right eye, from one recorded F2 frame of an older build (`DEBATE-CODEX.md` of the 2026-12-14 audit, survivor 2; not checked again
here): 339 of 433 periphery patch draws and 227 of 237 focus patch draws match. All 339 saw other contents in one 64-byte buffer at VS/PS t87. So
textures and buffers are live inputs: which one is bound is compared, its contents never, and a replay must read them when it runs. Instancers look
poor: presence bits per view, rewritten lists and counts, 12.9 % of the instances in the left eye only. Hence the main figure of the census: right
eye against left eye of the same kind, patches and instancers apart.

Patches alone, right from left [arithmetic on the counts above]: 1,216 items at 0.80 us. Each taking is used once, so an item saves
0.80 - 0.134 (replay) - 0.56 (taking) = about 0.1 us: at most 0.12 ms before checks and lists, against a line of 0.30 ms. With FocusTwin's price the line
cannot be met; the taking would have to cost under about 0.3 us an item. The census does not measure that price. At the
benched prices see the table below: 0.3 to 0.6 ms if every patch repeats.

**The price of taking, benched before any flight (2026-12-15, `tools/item_price_bench`, RTX 5090, 5 runs of 300 rounds, caches warm and cold).** The commands are those of one recorded G-buffer view (2026-11-17, F2 on the ramp: 695 patches, 771 instancers; per item one upload of about 150 bytes, 3.5
texture views, at most one new pair of shaders, one draw). The item is read at its draw from the split filter's shadow and the renderer's view
cache, not by listening to calls. Every draw's state rebuilt from the packets equals the view's. us per item, range of the five runs' means (standard error in a run at most 0.005):

| | warm | cold (128 MB walked before each pass) |
|---|---|---|
| noise, A - A | -0.001 to +0.004 | -0.006 to +0.004 |
| taking | 0.023 to 0.028 | 0.032 to 0.038 |
| taking, a reference held on every object | 0.147 to 0.149 | 0.232 to 0.238 |
| replay on the immediate context, constants in one mapped buffer | 0.087 to 0.094 | 0.193 to 0.196 |
| replay from command lists of 64 (only the execute call) | 0.019 to 0.020 | 0.029 to 0.030 |
| recording those lists (another thread's time) | 0.41 to 0.44 | 0.69 to 0.71 |

So FocusTwin's 0.56 us was mostly listening to every call. These are lower bounds: no hook entry, none of DCS's code between two items. For the replay
the flown 0.134 us stays in the arithmetic, being dearer than the benched lists.

Putting DCS's state back after a list, from a second set of five runs (`result-2026-12-15b-rtx5090.txt`): 2.1 to 2.7 us per list; the same runs gave 0.132 to 0.153
and 0.227 to 0.239 us for the taking with references.

**The gate before the flight**, on the counts of 2026-12-08, net in ms of render thread per frame. Corrected on 2026-12-15 after a second opinion
(`SO1-CODEX63.md`, e): the first version charged the taking in proportion to what is reused and gave "68 %". EVERY taking is charged now, reused or not, with the
checks, requests, lists and 2.7 us per list for the state. Lines: 0.80 for the three later views, 0.30 for patches alone. Taking at 0.147 / 0.238 us:

| lever | net if all repeat | share needed, taking in the first view only | share needed, later views' new items taken too |
|---|---|---|---|
| three later views, check 0.03 us, 1 list a call, no requests | 2.03 / 1.89 | 49 / 55 % | 56 / 65 % |
| the same, check 0.07 us, 6 lists a call, one request an item | 1.40 / 1.26 | 72 / 79 % | 77 / 84 % |
| the same, check 0.10 us, 24 lists a call | 0.49 / 0.35 | never | never |
| patches right from left, check 0.03 us, 1 list a view, no requests | 0.57 / 0.46 | 67 / 80 % | - |
| the same, check 0.07 us, 2 lists a view, one request an item | 0.41 / 0.30 | 85 / 99 % | - |

In the middle case 68 % gives 0.71 / 0.57 ms. Without the 2.7 us and at 0.24 us it is 77 % and 0.61 ms, the figures of the second opinion. The census counts the last column: what
a later view draws for the first time is in the table for the views after it.

Both levers can still reach 0.8 ms, so this arithmetic does not close the flight. Two things it cannot say: the share that repeats, and DCS's price per item today (the levers
shipped since 2026-12-08 made some of these calls cheaper).

**For the reviewer.** Review of 2026-12-15 (SO5-THOLD-CODEX63.md), finding by finding: 1 `tools/symbols/reachable.py` cuts the bytes before the decoder gets them.
2, 4, 5 the code is gone. 3 flag first, thread local capture, off at exit, state kept when a hook does not leave. 6 `Tok`, `ApplyRaw`. 7 whole frames,
`Runs`; the reading with items left out can only close the question. 8 `SeeView`, `taken` per item put in. 9 the reader checks every count against the others and each
window names its number of lines. 10 random order, the hooks' own cost measured and taken off, runs priced by their own items, lookup with its insertion.

Second and third review of 2026-12-15 (Codex, of 8cf37460 and fdc18369, both FIX FIRST). Fixed, each with a test:
- Closing down: a timed item is not read once the flag is down, and no slot, also of the shared hook, is written once DCS closes.
- The D3D context comes from DCS's renderer inside DCS's own draw call, with one reference of ours until every hook has left; no pointer kept elsewhere is used.
- A slot another part takes, or whose module is gone, ends the census and is left alone (guarded reads). While a benchmark or suite runs, which patch from their own
  thread, the census is out.
- The bound D3D buffer is in the witness. An input explains a word only when it does in every item of both views that binds the buffer, and never a round number.
- Twelve lists of a call for the kinds a lever replays; price, requests and hooks are those of the items in runs; a call with both kinds is charged once, two calls twice.
- The reader closes the question only when no reading can reach the line. It refuses items without lists, more pairs than items, numbers below zero or not finite, more timed
  than there is, and a window that is inside a block by its time but does not fit it.
- The constant count that runs after the census (`cb_share_count.h`) is off at exit and times one Apply at a time.

Not taken over:
- Waiting in `Quiesce` for a hook to leave. The hook is inside DCS's own item call on DCS's render thread; waiting could hold up the exit it is called from. After the
  flag is down it reads nothing more of DCS's, and what it writes to is never freed.
- An exchange with an expected value in the loader. Between check and write only a foreign DLL could come in. The write then still puts a hook in that calls DCS's verified
  function, the registry's value is checked after it, and the next tick sees a slot that is not ours.
- A price from items proven equal in the very frame that is timed. Timing and comparing exclude each other; the sample is the items in the last captured frame's lists, at
  most 126 frames old, and the same for every reading. What of them was not timed apart costs nothing for the side that proves a GO, and for the side that closes
  three times the mean of the other repeats, at most all of their time.

Fourth review of 2026-12-15 (Codex, of ee0a9491): nothing left that can crash DCS, read freed memory or change the picture in this flight. Two points in the reader, both fixed with a
test: the price above, and the 2 % limits (not captured, not supported, same numbers) now hold in every window, not only over a state.

Fifth review of 2026-12-15 (Codex, of a6bc9b1e, with the owner's shared hook): nothing against the flight. Again the reader: the price of items not timed apart was an estimate and is now a
bound on each side, and the 2 % limits hold for each lever by itself. The sixth (of a5632508) showed that the timed lists can be others than
the captured ones; so at least 90 % of the items have to be timed apart for a GO. The seventh (of b46c6c06) showed that this does not cure it: lists nearly as long could
stand in for them. The observer now keeps the items of the captured lists and times these, with no second choice; the first 64 frames only capture. Eighth (of e2a0f54e): FLY.

## First seconds in DCS (2026-12-15, round 20261215-1757, Germany ramp, F-4E, 41 s, payload of cand-res1)

The census ran, no frame was dropped, nothing was refused. The reader rejected all four windows: too many patches with the numbers of another.

| patches a frame | view 0 | view 1 | view 2 | view 3 |
|---|---|---|---|---|
| drawn | 749 | 778 | 411 | 438 |
| with the key of one before it in the view | 61 (8.1 %) | 60 (7.7 %) | 20 (4.9 %) | 20 (4.6 %) |
| with a partner in the left eye | - | 690 | - | 400 |
| of those, commands equal (strict) | - | 668 (96.8 %) | - | 395 (98.8 %) |

Instancers: no double among 802, 804, 717 and 728, and every one with a partner in the left eye is equal. The counts are the same in every window: the scene stands still.

That patches share their numbers is DCS: material, geometry and the three numbers of the key are not all of what makes a patch. That the census could not tell them apart was
the census: DCS passes place, height range and the entry's own numbers with the item (context +0x98, +0x358, +0x378), and the key left them out. The n-th was taken for the
n-th, which is wrong as soon as one eye leaves one out or the order changes. The results only err to one side: a wrong partner with other commands counts as different. At most
22 of 690 pairs (3.2 %) and 5 of 400 (1.3 %) differ at all, whatever the reason; but each also cuts a run. Hence a fix and not a verdict.

Second fault, found in the same lines: requests are counted before the payload's own dedupe, 7.5 a patch and 6.2 an instancer. The reader charged each 0.064 us, up to 0.48 us
of an item that costs 0.75 to 0.95. Counted apart now: what reaches DCS, and what is answered as a repeat.

Not judged, and not to be quoted as a result: with the old pairing only a quarter (view 1) and two fifths (view 3) of the equal patches stand in runs of 30 or more.

Ninth review (Codex, of e00b4359): the census was at fault, neither lever is closed by these seconds (sums below, requests free), nothing against the
flight. Two points, fixed with a test each: twins were paired one by one as they came, so a new one could take the partner of another; and a twin has no name that lasts from the captured
frame to the timed one. Now the whole frame is paired, best fit first, and twins are timed only when all of them stood in the lists.

Tenth review (Codex, of 2a9c68fc): both points closed, nothing against the flight, one more way to a false no: the right focus view was paired by what the left one had been taken for
further out. Now the best two records of a key go together first, whatever their views, and each pair of views is also paired by itself. A test for both.

Why 1.04 and 2 ms for the views: one formula, the last window, the cheap end, requests free (us a frame). Neither is a measured gain.

| | items in runs | DCS would save | replay, skipped | lists | taking, looking up, calls | left |
|---|---|---|---|---|---|---|
| strict runs as counted (old pairing) | 1309 | 1137 | 178 | 20: 294 | 581 | 84 |
| loose runs as counted (Codex) | 3033 | 2503 | 473 | 28: 412 | 581 | 1038 |
| every repeat, one list a family and view | 3780 | 3170 | 513 | 6: 88 | 581 | 1988 |

The 950 between the last two: 667 for the repeats outside the runs, 323 for 22 lists fewer, less 40 for replaying more. The last row is no ceiling to plan with: instancers have
no twins, so the new pairing does not lengthen their runs. **The ceiling that holds for this window is 1717 (loose; strict 1070)**, against a line of 800: instancers as counted, patches
paired perfectly and in one list a view (the eleventh review redid the sums). Even that is the best case: pairing closes no gap where one view draws what the other does not.
Patches by the same sum: 446 at best, line 300. Requests come off all of these, 0.064 us for one that reaches DCS and 0.005 for a repeat; only the next flight counts them apart.

Eleventh review (Codex, of fa3ccb71): the point closed for both readings, nothing against the flight, one more way to a false no: of two new twins that fit one earlier item equally well,
one is paired and the other was left over without a word. It counts as a doubt now, under the same limit of 2 %.

Twelfth review (Codex, of b34dbcbd): census and sums right; but under the limit a doubt still cost its run on the side that closes. The reader now gives each back there: 59 items at three
times the mean price. Thirteenth review (of 64998a5a): filling up one block evened out the four and made the error bar smaller, so the bound could fall. It now holds whatever part of
the allowance is true (`upper` in the reader). Fourteenth (of d6f0c254): the lists a doubt splits off belong to it too, also where hardly a repeat is left outside the runs. The allowance can only turn a NO-GO into OPEN.

Fifteenth review (of 612eb15d), two more and fixed: a doubt in one captured frame alone was spread over all recorded frames (`tie` is now in the shot rows too), and of several items a
twin could as well be only the last was compared. Not changed: the reader asks for 90 % of the items timed over a window, not for each captured frame. A last captured frame whose items were
not timed any more before the window ended can hide in that (88.9 % read as 100 % in the review's example, 200 items in one window). Judged by frame, ordinary windows would fail too, as
a window often ends between a captured frame and the next timed one. The verdict rests on the lower bound over all windows of four blocks, and a GO leads to a prototype that is measured itself.

Sixteenth review (of 4965a220): both closed, but the new comparison could read before the first record when DCS went back to an earlier view within a frame (never seen: one call a view and
frame on the ramp). Such a frame is dropped now. On the coverage it found 0.003 ms for one window and 0.013 for two in a turn: GO now needs 0.02 ms more than the line.

## What it is worth, and when its judged flight comes (2026-12-15)

The scope review of our own terrain renderer (audit 2026-12-14, OWN-RENDERER-SCOPE.md, section 3) puts both on one sheet: alone 0.8 to 1.3 ms of render thread (estimate), beside the
renderer 0 likely and 0.05 at best.

- **The renderer is built: almost nothing.** It draws these same items from its own records, in every view; what is left over for reuse between views is what it hands back to DCS.
- **It is not built: this is the fallback** for the same items, smaller, and without keeping anything from one frame to the next.

So the judged flight of TerrainHold comes **after the verdict of the renderer's census** (Q64, OwnCensus), not before:

| verdict of Q64 | TerrainHold |
|---|---|
| prototype | waits; flown only if the prototype fails |
| closed | flown next |
| parked between the lines | flown next: Q64's own rule waits for this census then |

The short ramp smoke depends on none of that and can ride in any research package: it only shows that the census reads.

## Beside the empty items lever: `[TerrainHold] WithSkip` (2026-12-21, not flown)

`[D3D] EmptyItemSkip` takes about 2,100 to 2,300 items a frame out of the terrain loops. What is TerrainHold still worth on what is left? The census above cannot
run beside the lever: one observer holds the item slots, and the lever's own check uses the census's frame and its Apply and draw hooks. `src/terrain_hold_ride.h` can.

**The order.** DCS's loop, the ride, the lever, the ride's timer, DCS's item call. The slot's one pointer names the ride's observer, which calls the lever's and gives it a timer
in the place of DCS's function. The lever decides first and alone; an item it leaves out never reaches the timer, the late one does. Frames in which the lever checks, records or
has no list are not counted and no item is read in them. Key off: the pointer is the lever's own observer, the path as before. The lever's end takes the ride out with it.
Codex read it on 2026-12-21: nothing changes what the lever leaves out, checks or ends on. It found `most` no real bound (only the 12 longest runs of a call, losing ones charged, doubtful twins not given back), the
lookup's price open to interrupts, and the read-back's copies in the loop time. All fixed, with tests.

**What it does not do.** It compares the inputs of the item calls (key, item fields, heights, place), not the commands. That a partner has the same commands is taken from round
20261215-1757 (Germany ramp, F-4E): 96.8 and 98.8 % of the patches, every instancer. No requests are counted, and nothing says where a constant comes from.

**Why the code does not close it already** [arithmetic]. Round 20261221-1400, first check: the four G-buffer views have 1,258 / 1,265 / 961 / 990 items, 360 / 365 / 266 / 281 left out, so 900, 695
and 709 stay in the later views. Right eye from left at 0.76-0.91 us an item and the prices of `readout_thold.py`: about 0.65 ms if all of it stood in one list a view and kind,
nothing with the lists as counted on 12-15 (22 a frame with 64 % of the items, twins still paired the old way). The lengths of the runs decide, and items left out in one eye only cut more of them.
Hence a count.

**How it rides.** No flight of its own: on the FG-off parked start that compares EmptyItemSkip on and off, after the last judged block, lever on, `[TerrainHold] WithSkip=1` for about 2
minutes, then 0. Never during the A/B's blocks: it costs time, and it is in the lever's own `loop_ms`. Read the last pair of lines; each counts from the start of the ride.

- `left:` `loop_ms` is DCS's terrain loops with the lever on, by the lever's own clock, from the frames that are not judged; its `gbuffer` part is what the own terrain renderer (Q64) could still act on, against its line of
  1.0 net. Then items and time by pass and kind. `census_ms` is the ride's own cost a frame, to be taken off; `loop beside it` is the loop in judged frames without the ride's own time, and shows by its
  distance from `loop_ms` how much the timers disturb.
- `repeat:` for each pair of views and kind: items / with a partner / of those with equal inputs / in runs of 30 or more (in every run that pays for its list, gaps of up to 8 allowed). `worth_ms least` charges the
  dear prices and takes equal inputs only; `most` is a bound from above: cheap prices, no request, any partner, every run that pays, doubtful twins given back, the best choice of views for each kind. Under 100 judged frames, or with over 5 % dropped: `NOT ENOUGH FRAMES`.

**The line.** TerrainHold is dropped when `most` is under 0.30 ms a frame on top of the skip: a parked A/B resolves about 0.2 ms, and what `most` leaves out takes the other 0.1: the requests alone
about 0.07 ms if every one is a repeat, then putting differing words into recorded commands and the contention of the recording threads. At 0.30 or more nothing is decided but that a prototype may be looked at; the replay is not built.
