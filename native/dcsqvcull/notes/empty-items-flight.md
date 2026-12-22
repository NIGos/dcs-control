# Empty terrain items in flight (`[D3D] EmptyItemSkipFlight`)

Branch `dev/empty-items-flight` (from `integ/levers-079`). Status: built and tested on WARP/CPU only, **default off**.
Flown once (round 20261222-0325): no list was ever used, and a slow check ended it. Causes and changes: §9. The changes are not flown.
The question: make `EmptyItemSkip` (notes/empty-items.md) useful in real flight, on any map, aircraft or view, with the same guarantee —
the image is identical, and the lever turns itself off at the first difference.

All numbers below come from the parked/taxi recordings already on disk. They are offline proofs on the CPU, with no DCS and no GPU:
- rounds 20261216-2201: Caucasus, 32 recordings; sessions 220630 and 220807;
- 20261217-0219: 022333 parked, 022420 turning;
- 20261217-1316;
- 20261221-1400: DCS 2.9.34.

The tool is `tools/empty_items/empty_items_flight.cpp`, target `EmptyItemsFlight`, built only on request. Its outputs are
`artifacts/native/eif/study.jsonl` and `path.jsonl`. The tool reproduces the old note's numbers: 25 m gives 2,435 items, 250 m gives 2,100.

## 1. Why items are empty (25 m, every judged pass, items a frame)

| reason (bits of `EvalWhy`) | share |
|---|---|
| far only: every instance of the type is beyond the level's band or the draw gate (`distOff·max(s,1) + s·lodsMaxFar·f`) | 90.9-92.5 % |
| far, and its parent object is too far | 3.4-5.3 % |
| only the parent too far (sub-objects) | 2.7-3.1 % |
| some instance nearer than the band (the "near" side) | 0.6-1.9 % |
| type absent from the loaded blocks / mask / light index | 0 |

Emptiness is about distance, and in practice "too far". So no frame-independent predicate exists: a type that is too far here is drawn
2 km away. The usable fact is that "too far by at least r" stays exact for every camera within r. By the triangle inequality, this holds
for the band, the gate and the parent test alike. The proof already uses that rule for its 25 m radius. Flight needs it to hold along a
path, and with a radius for each place.

## 2. Coverage against distance, height and path

Sphere around the recorded camera (2201; 1400 in brackets):

| radius | 0 | 25 m | 100 m | 250 m | 500 m | 1 km | 2 km | 4 km | 8 km | 32 km |
|---|---|---|---|---|---|---|---|---|---|---|
| items | 2,468 | 2,435 (2,287) | 2,334 | 2,100 (1,970) | 1,906 | 1,541 (1,379) | 1,170 (1,017) | 905 (697) | 499 | 233 |

Height (2201). The camera is lifted over the same blocks, so these are estimates (rows: height; columns: radius):

| h | 0 | 25 m | 250 m | 1 km | 4 km |
|---|---|---|---|---|---|
| 150 m | 2,524 | 2,484 | 2,109 | 1,541 | 905 |
| 600 m | 2,992 | 2,958 | 2,605 | 1,605 | 905 |
| 1,500 m | 3,435 | 3,427 | 3,379 | 2,629 | 933 |
| 3,000 m | 3,800 | 3,800 | 3,716 | 3,544 | 1,045 |
| 6,000 m | 4,260 | 4,260 | 4,248 | 4,192 | 3,470 |

A sphere big enough for flight loses most of the gain: 2 km keeps 48 %. A **capsule** loses little: the camera stays within r of a
segment of length L ahead. Radius 50 m at the ground, L = 0.5/1/2/4 km, keeps 2,259/2,240/2,202/2,170 items along x and
2,216/2,179/2,129/2,062 along z. That is 85-89 % of the 25 m count over 4 km. At 1400 and 4 km it keeps 1,896-2,008.

**The lever's own list along a path** (`MakeList` with a `Path`: tiers 25/50/100/250/500/1000 m, blocks of all recordings, origin slack
20 km), items a frame left out when the camera is on the path (or 50 / 250 m beside it). Path length = speed × 15 s ahead:

| | 0 kt | 150 kt (1.2 km) | 300 kt (2.3 km) | 500 kt (3.9 km) | 500 kt, 30 s (7.7 km) |
|---|---|---|---|---|---|
| 2201 ground | 2,435 | 2,262-2,298 | 2,204-2,266 | 2,153-2,238 | 2,115-2,195 |
| 2201 ground, 250 m beside | 2,100 | 1,972-2,020 | 1,913-1,982 | 1,903-1,962 | 1,877-1,935 |
| 2201 at 600 m | 2,958 | 2,867-2,898 | 2,849-2,862 | 2,816-2,826 | 2,771-2,794 |
| 2201 at 3,000 m | 3,800 | 3,800 | 3,796-3,800 | 3,792-3,796 | 3,788-3,796 |
| 1400 ground | 2,287 | 2,097-2,150 | 2,030-2,130 | 1,982-2,081 | 1,903-2,043 |
| 1400 at 600 m | 2,810 | 2,725-2,754 | 2,698-2,734 | 2,666-2,677 | 2,597-2,626 |

At 500 kt on the ground, **88-92 % of the parked count survives on the path**. At altitude it is 95-100 %. A list along the path takes
150-420 ms on the worker (the block part is cached for each zoom key).

**Share of the parked gain to expect in flight:**
- A new list comes when half of the path has been flown (7.5 s at 15 s ahead, no sooner than 3 s apart).
- Each new list needs a check round. In flight mode the round asks a call every 2 frames once the first full check has passed: about
  1.2 s, an estimate.
- So the lever is on about 84 % of the time, and the in-flight gain is about 0.84 × 0.9 ≈ **75 % of the parked gain** at low level.
- With `EmptyItemSkipAhead=30` it is about 85 %, at 3-5 % fewer items.

The unmeasured terms are:
- blocks that DCS loads ahead. The guard judges them with `Fits`, at each place's own reach, 64 a second;
- chains refused for new blocks;
- frame-time tails while checking.

## 3. The "zoom" refusal

It is not a zoom. Chain 4 of the 9 a frame never draws in a judged pass, so the lever never records it. Its key matches no recorded camera,
so every call is refused as "zoom", about 1.07 a frame. The chain feeds only "other" calls:
- 25: shading 8, four 1024² targets, 43 items;
- 26: shading 17, 4 items;
- 9: shading 15, 1076×1060.

None of its places is in the list, so the refusal costs nothing. It stays refused.

A real zoom (a factor change, from FOV or zoom) can be covered exactly by proving over a factor interval. That means taking the band at
both ends and widening the parent and gate terms over both factors. This is not built: no recording shows it mattering.

## 4. Design (built)

- **Proof along a path** (`empty_region.h`):
  - `Region.seg` is a segment from lodZero to lodZero + seg. The least distance from that segment to a record's box is exact
    (`SegBoxMin`, piecewise quadratic, tested against a fine walk). The most distance is taken at the segment's far corner.
  - The GPU rounding pad uses the largest magnitude over the whole path, plus 2 × the origin slack.
  - The frustum test is off along a path.
  - A random test checks soundness: points within r of the path, under another origin, against the point proof.
- **List v5** (`empty_item_list.h`):
  - Each proven place carries its own **reach**, as float bits. The tiers 25-1000 m are nested: the largest tier at which every
    recording proves the place.
  - Each camera carries its path and an **origin slack**.
  - `Usable` measures the frame's distance from the path in double precision, with lodZero moved by the origin difference. DCS moves
    TerrainContext_Origin in 64 m steps, and exact equality would void the list every 64 m (the main point of the Codex review).
  - `LookRaw` leaves a place out only while `ProvenAt(place, d)`.
  - `Fits` judges a new block at each reach tier around the path.
  - v4 files still read, with their one radius.
- **Lists along the way** (`empty_item_lever.h`, `EmptyItemSkipFlight=1`):
  - The recordings stay in memory. The first list is already one for the way ahead (§9; until 2026-12-22 a list around the recorded cameras came first).
  - Every time the camera leaves 50 m of the path or has flown half of it (no sooner than 3 s apart), the worker proves a new list for
    the segment of velocity × `EmptyItemSkipAhead` (default 15 s, 3-60, at most 8 km). The blocks are those of all recordings that
    agree on table and instances.
  - The new list goes through the usual `g_next` exchange, with no stall on the render thread.
  - Every list is checked against DCS's own call twice, as before. The guard and the session-off on any difference are unchanged.
  - If most chains are refused for blocks the recordings lack, for 5 s, it records again.
- **Fixes found on the way:**
  - A list made before a mission event no longer survives it: `g_next` is retired on drop.
  - The check interval is a variable (`g_checkEvery`).

## 5. Generalisation

- Nothing specific to a version or a map was added. The proof reads DCS's own tables, as the measurement does, and layouts are found by
  content as before. Version 2.9.34 (1400) gives the same shares.
- Helicopters fly slowly, with short paths, and come close to the parked figure. Jets go fast and low and are the worst case (the tables
  above).
- F10 and external views change the zoom key or the cascade split: chains refuse as "zoom" or "cell" and the lever stands aside.
  Exactness holds; coverage is lost until a recording happens in that view.
- Mission restarts drop the list, `g_next` and the memory; the next recording starts again.

## 6. Codex review (gpt-6.3-astra, read-only, design and diff)

What was taken:
- the capsule and tier logic is sound, provided the pad uses the largest endpoint magnitude and both item parts qualify at d;
- keep the sanity proof at the recording camera;
- origin rebasing defeats exact origin equality: done as a bounded slack;
- discard `g_next` on drop;
- refuse a factor change, and prove over an interval only if it is needed.

What was left for the flight:
- "prejudge the guard's blocks for each new list (judgments are cleared at adoption)";
- "check stalls may cost more than 3-5 %";
- moving coverage and frame-time tails must be measured.

## 7. Tests (WARP/CPU, BelowNormal)

- `QV_EOR_ONLY`: 9 new checks under `empty items flight:`.
  - `SegBoxMin` exactness;
  - path band (min and max distance);
  - random soundness with origin shifts;
  - the path list with tiers, union blocks and slack;
  - `ProvenAt`;
  - `Usable` by distance and under another origin;
  - `Fits` per reach;
  - the next list from cached recordings;
  - v4 read.
- `QV_EMPTYSKIP_ONLY`: 3 new lever checks: reach gating, `g_next` dropped with the list, and `PathDue`.
- `QV_ESKIP_ONLY`.

All of these pass with 0 failures, and the existing checks pass unchanged.

## 8. Flight test (unattended; fly later, PC free)

Nobody flies it. `tools/live/rig/flights/fly-r12-eifflight.ps1` flies one start of about 30 min on `eif_flight_senaki.miz`. The
mission is made by `tools/live/rig/missions/make_eif_miz.py` from `qvbench_i23_f16_ap_nomap.miz`, and
`test_make_eif_miz.py` loads it as Lua and checks the route.
- **The aircraft.** An AI F-16 `EIF-1` is invisible, immortal and on weapons hold. Its own script starts it at 60 s.
- **The route.**
  - parked 60 s at Senaki, then taxi and take-off;
  - a low pass at 120 m above ground (RADIO) and 257 m/s, east to Kutaisi;
  - a climb to 6,000 m, then back west;
  - a descent, and a 360° turn at 600 m on a circle of 2,400 m at 200 m/s (1.97 g);
  - a second low pass at 257 m/s with a 90° turn.
- **The camera.** It rides at the aircraft's cockpit: `rig_orbit.lua` mode `follow`, F11 view, `Export.LoSetCameraPosition` every
  frame, the aircraft found with `LoGetWorldObjects`.
- **The views.** Then the rig shows F10 (command 15) for 20 s and F2 for 20 s, restarts the mission once, and rides 90 s with the
  parked aircraft.

The keys are `EmptyItemSkip=1`, `EmptyItemSkipFlight=1`, `EmptyItemSkipAhead=15`, and `TreeCull=0` for the first flight.

**Phases.** The mission's script writes `EIFPHASE <phase>` in dcs.log: parked, taxi, takeoff, lowpass1, climb, high, descent,
turn360, lowpass2, lowpass2_90, recover, land, or lost. Every 5 s it also writes `EIFAP` with the height above ground, speed,
bank and turn rate. The rig's marks `view f10` / `view f2` / `view follow` bound the view steps.

**Rule.** `tools/live/readers/specs/emptyskip_flight_20261221.json`, read by `readout_logcheck.py`.
- PASS needs all of these:
  - the route was flown;
  - the lever was on in flight mode (`... flight=1 ahead=15 s` on its "on" line);
  - no KILLED line, and no check or control with diff, order, rows_other, blind or targets_blind above 0;
  - at least 5 lists along the way;
  - items were left out;
  - a list again after the restart.
- It is NO DATA when the lever was not in flight mode or the route was not flown.

**Per-phase numbers.** `readout_emptyskip_flight.py` gives for each phase:
- lists made (along the way, with speed, path and ms) and the seconds from a list to its check done;
- items and items left out a frame;
- refusals a frame, chains by reason, unchecked calls;
- the AI's height above ground, speed and bank.

It also applies the same FAIL gates.

**Only the first start can check:**
- the AI's taxi time at Senaki and its route over the real terrain;
- `LoGetWorldObjects` and `LoSetCameraPosition` from the GUI state at 257 m/s;
- the sign of the follow camera's bank;
- F10 by command 15 sent from the extension;
- the follow again after a restart.

The time a frame takes (with against without the keys) needs a second flight; exactness comes first.

## 9. The first flight (round 20261222-0325) and what was changed (2026-12-22)

Seen: 20 minutes of "nothing can be proven", then one list, then `KILLED: the check took too long`. No check round was completed and no
difference was seen. Four causes:

1. **The birds.** A producer with t7 of 24 bytes and t8 of 36 stood in all 6 chains of the traced frame (03:27:23). The proof took any shape
   but 52 and 32 bytes as "everything possible", and one such recording ended the whole list. The old log line did not name the reason, so
   that it was the birds every time is inferred from that one trace. It is `birdRoute`: 12 kernels in the 2.9.31 dump.
2. **The first list was a point list.** It was made around the recorded cameras, with their exact origin. At 250 m/s nearly every chain was
   refused for "origin". The list for the way ahead was not made: no camera positions are collected while recording.
3. **No list for the way ahead could ever be made.** `Along` compared the list's watch with `g_countWatch`, which is 0 once the recordings
   have ended, so each would have been refused with "another watch began meanwhile". No log on disk has a list along the way.
4. **The check waited for refused calls one after the other**: 10 tries of 7 frames each, about 30 calls. That does not fit into 45 s, and
   running out of time ended the lever for the session.

Changes:

- **Recordings are left out one by one** (`MakeList`), with the reason and the producers' shapes in the log. Sound because no part of a list
  speaks of a chain by its number. The guard takes a chain only by what it reads: a kept recording's camera, blocks a kept recording had (or
  that were judged since), the tables of the watch, and every other producer by shape and types. Ground details whose list is cut, a place
  with two buckets, and a recording that contradicts its own proof still end the whole list.
- **The birds are in the proof.** Their type is one word of b0 (`parseInstance__object`, byte 8) for the whole dispatch. In all 12 kernels every
  record is a level of that type, and every parent is that type [S]. The proof takes all its levels and children, at any place.
- **The birds are in the guard.** The type is read from the effect's constant buffer right behind DCS's Apply of the pass (the lever's own Apply
  hook), when that buffer is clean, so its bytes are the uploaded ones. It is good for one dispatch, in the same frame, with that buffer bound,
  and no other Apply between. Anything else, or a type that is not harmless, refuses the chain. That this holds in DCS (the pass goes through
  this Apply, b0 is an effect buffer) is read from the code, not seen live. If it does not hold, `type_not_known` in the log's `birds` line
  counts it and the chains stay DCS's.
- **The first list is for the way ahead.** The camera is followed while recording. The list's watch is kept with the recordings.
- **A check that runs out of time** drops its list (`check given up`); nothing is left out, and the next list comes after 20 s, up to 160 s. Any
  difference still ends the session, and so does everything else that did. The measurement `EmptyItemsSkip` still ends itself.
- **Refused calls are waited for side by side.** Each still has its 10 tries, one in 7 frames; the comparisons go on meanwhile. The first check in
  flight asks every 4th frame. A first check counts as one only when it compared calls in all four rounds; else the next list has all four again.
- **Waiting after recordings without a list**: 10 s, at most 60 s in flight (was 30 s to 5 min).

Open: a bird dispatch the Dispatch hook misses is not noticed (as any missed ground-detail dispatch before). A bird type that was recorded is
harmless by construction; one that was not could then go unseen until the read-back (one frame in 8) or a check finds it.
Kernels of 2.9.34 were not dumped; the shape is the same as in the trace.
