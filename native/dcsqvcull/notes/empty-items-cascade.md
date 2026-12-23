# Empty terrain items outside a cascade ([D3D] EmptyItemSkipCascade)

State 2026-12-23: tested offline and on WARP, off by default, not flown. Code: `src/empty_item_cells.h` (the proof), `empty_item_proof.h` MakeCells, `empty_item_skip.h` CascStarts and Hidden,
`empty_item_guard.h` fitsCells. Tests: `QV_EICASC_ONLY=1`. Offline count: target `EmptyItemsCascade`.

## Why
Round 20261223-0427 (parked): the lever left 1,930 empty draws a frame to DCS as not proven, and refused 1,121 items of the four cascades for their place. The distance cannot prove
them: something that could fill them is near enough, but outside that cascade's box. EmptyItemSkipView does not ask cascades: it knows directions from the camera, and a cascade's box is not seen from there.

## The proof
- DCS's parser drops an object when `n.c + d < -r` for one of the six planes in `TerrainContext_FrustumPlanes`. No instance, no draw count.
- Objects go into cells by their place around the list's camera (64 directions, 16 rings, small and large apart). Each cell has one box around all balls in it and their largest radius. Each bucket has the
  cells that hold something that could land in it at any level its distance allows, for 25, 100 and 250 m around the path.
- For each cascade's chain its own planes are tested against the boxes. A box that one plane throws out whole holds no object the parser keeps. All cells of a bucket thrown out: the item is empty.
- How objects are put into cells can only cost gain, never be wrong: the box is made from what is in the cell.

## What it rests on
- **Casters between the sun and the picture.** The planes are those DCS uploaded for this very chain and its parser tests. Its near side towards the sun is in them, however DCS makes it. The visible slice is never used.
- **Bounds.** The ball's middle turned any way, its radius with the shadow reach the parser gives it (sun 10 % longer than recorded; a longer shadow: the chain is DCS's), rounding on top.
- **Wind** moves vertices in the vertex shader. The parser's ball does not move, and it alone decides the count.
- **Children** exist only where the parent was kept: they get the parent's cells at all levels.
- **The CPU's objects and the ground details** have no bound: a place they could fill is not in the part. Another type in flight: the chain's cascade part goes.
- **The lights' word** of a cascade is not initialised by DCS: the proof takes every light for there.
- **A block DCS writes later** takes back the places it could fill from another cell or from outside its box, for good. The others stay.
- **The draws' arguments** must have been seen filled after the chain's last producer (as the view part).
- The third class ([D3D] EmptyItemSkipVert) shares the buckets and is taken along.

Checked as ever: DCS's own call twice for each call site before anything is left out in it, one frame in eight read back, a count other than 0 ends the lever for the session.

## Lines
- `empty items lever: list N cascade part: on places= buckets= boxes= cams=`, or `none: ` and why.
- `cascade frames= left_out= chains_on= chains_off= last_off= boxes_us=`.
- `cascade split frames=on/off loop_ms on= without= boxes_ms= apply_ms= net= left_out=on/off` with `[RtMeasure] EmptyItemSkipCascadeSplit=1`: **the line that settles it**. `net` has the boxes' time and the Apply hook's 0.02 us
  for each further item taken off. The checks of a list are not in it (`SayCost`): with or without this part a call is checked as often.

## Offline (2026-12-23, `EmptyItemsCascade` over the recordings of 2026-12-16 to 12-21)
Items a frame, the lever's own list at 250 m, four cascades a frame. Eight recordings of similar parked scenes, so not eight independent ones; a ninth has a cut ground details' list and gives no list at all.

| recording | items | empty | by distance | by view | by cascade | wrong | us a chain | ms to make | along 1,000 m |
|---|---|---|---|---|---|---|---|---|---|
| 20261216_220630 | 5644 | 4344 | 2100 | 895 | 708 | 0 | 3.4 | 148 | 576 |
| 20261216_220807 | 5666 | 4360 | 2100 | 895 | 691 | 0 | 6.1 | 145 | 563 |
| 20261217_022333 | 5646 | 4346 | 2100 | 895 | 708 | 0 | 6.2 | 184 | 576 |
| 20261217_022420, head turning | 5407 | 4056 | 1918 | 708 | 664 | 0 | 6.2 | 178 | 525 |
| 20261217_052910 | 5655 | 4351 | 2100 | 895 | 706 | 0 | 5.1 | 202 | 576 |
| 20261217_132301 | 5655 | 4351 | 2100 | 895 | 706 | 0 | 3.6 | 176 | 576 |
| 20261221_132402 | 5334 | 4158 | 1970 | 905 | 690 | 0 | 4.5 | 143 | 563 |
| 20261221_140623 | 5334 | 4158 | 1970 | 905 | 690 | 0 | 5.4 | 138 | 563 |

"wrong": a draw with a count whose item would have been left out; also 0 along the 1,000 m. That is 72-74 % of the 904-962 cascade items that are empty and not proven by distance.

Children (written by another dispatch, so the Parse kernel's test does not see them): 785 cascade draws that children filled lie in the part, 0 of them left out. With the fault planted on the same recordings (no type has children) 773 filled draws would be left out, all of them children's.

## Tests (`QV_EICASC_ONLY=1`, also in QV_EMPTYSKIP_ONLY and QV_EOR_ONLY)
- 76,800 random balls against the kernel's test of a ball and six planes: none kept by it is hidden, 116 of them within 0.1 m of a side. Boxes without their radius (832 wrong) or width (245) are seen.
- DCS's own Parse kernels on WARP, 300 cascade scenes: no bucket written and no parent appended is hidden. Planted and seen: a set for a nearer camera, the shadow's reach forgotten, the near side cut to the visible slice.
- The list: children, lights, the third class, a contradicting recording, the way ahead, a new block. The engine: each thing that has to take the part away, the split, four cascades a frame with the read-back, wrong boxes end in KILLED.
