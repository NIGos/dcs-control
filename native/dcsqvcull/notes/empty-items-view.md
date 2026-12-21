# Empty terrain items out of view (`[D3D] EmptyItemSkipView`)

Extends `EmptyItemSkip` (notes/empty-items.md). Default off, not flown. Same guarantee: the image is identical, and the lever ends for the session at
the first difference. The proof is in the head of `src/empty_item_view.h`.

**What is left.** The distance proof (250 m) leaves 1,230-1,290 empty items a frame in the four perspective views, not the 2,000 first estimated.

**How.** The worker stores, for each place the distance does not prove, from which directions (64 x 8 cells) and at which apparent sizes (5) an object
could fill it. The render thread asks once per chain which (cell, size) ONE plane of that chain's own frustum throws out whole. A place with nothing else
is left out. A head turn needs no new list. Two planes that each cut off a part of an object prove nothing (Codex review 2026-12-21).

**Offline** (`EmptyItemsView`, CPU, the lever's own list against each recorded frustum):

| session | more items a frame | G-buffer / flat shadow | wrong draws |
|---|---|---|---|
| 20261221-1400 | 905 | 690 / 215 | 0 of 3,820 |
| 20261217-0219, head turning | 708 | 540 / 168 | 0 of 4,407 |
| 20261216-2201 | 895 | 683 / 212 | 0 of 3,780 |
| 20261217-1316 | 895 | 683 / 212 | 0 of 3,780 |

At the measured 0.45-0.6 us an item: 0.3-0.5 ms of render thread, less about 0.05 ms for the masks. An estimate, not a measurement.

**When the view part stands aside** (the distance part goes on): a cascade; more than 100 m from the list's camera; another origin; a longer sun shadow;
a rewritten block whose objects lie elsewhere (judged apart, `g_fitsView`); another producer's object that could fill a hidden place; a call whose check
had not used the masks; a list along a way longer than 100 m (flight); and draw arguments that no kernel was seen to fill after the chain's last
producer, since they may still hold another view's counts. In the call census of 2025-11 that kernel is a plain Dispatch, which the hook sees.

**The three strongest objections** (the design had one Codex review; the finished code had none):

1. *The counts may be another view's.* "Out of view" is only true of this chain's counts, and the arguments buffer is shared by all views. Answer: a
   place is left out only when a kernel with that very buffer as its output was seen after the chain's last known producer. Still open: this shows
   that the buffer was bound for writing, not what was written. The check and the read-back (one frame in 8) cover that, by sampling.
2. *The proof copies the kernel's test; a wrong radius or rounding would drop something visible at the edge.* Answer: DCS's own Parse kernels on WARP
   (150 perspective scenes, both layouts): nothing written is hidden. 60,000 random balls, 3,750 of the kept ones at an edge: none hidden. Allowances
   for rounding are in every bound. Still open: a DCS update that changes the kernel, which the read-back would find only after a wrong frame.
3. *The check runs once per list, for one view direction, yet the masks are used in all directions.* Answer: the check shows that the calls and the state
   are right, not each direction; direction rests on the proof, on each recording asked with its own frustum, and on the read-back in every direction
   flown. Still open: a wrong place could be missing for up to some frames before the lever ends itself.

**Log.** `empty items lever: list N view part: on places=...` (or `none: why`), and `empty items skip: view frames= left_out= chains_on= chains_off= last_off=`.

**What a flight must show.** Parked A/B, FG off, `EmptyItemSkip=1` in both, `EmptyItemSkipView` 1 against 0: no KILLED, every check diff 0, `chains_on`
near 4, `left_out` 700 or more, and at least 0.25 ms less render thread. Then the same with the head turning: no KILLED.
