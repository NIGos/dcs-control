# Empty terrain items in flight (`[D3D] EmptyItemSkipFlight`)

Branch `dev/empty-items-flight` (from `integ/levers-079`). Status: **GO in flight 2026-12-23** (round 20261223-0230, `docs/MEASUREMENTS.md#empty-items-flight-levers079`); module default 0, the app writes 1 since 0.8.
Flown three times: 20261222-0325 (no list ever used, §9), 20261222-0638 (AI aircraft, camera in F11: lists used, most chains refused at speed) and
20261222-0927 (cockpit: no list at all). Causes of the last two and the changes: §10. The rounds since: §11 to §13.
The question: make `EmptyItemSkip` (notes/empty-items.md) useful in real flight, on any map, aircraft or view, with the same guarantee —
the image is identical, and the lever turns itself off at the first difference.

All numbers below come from the parked/taxi recordings already on disk. They are offline proofs on the CPU, with no DCS and no GPU:
- rounds 20261216-2201: 32 recordings; sessions 220630 and 220807;
- 20261217-0219: 022333 parked, 022420 turning;
- 20261217-1316;
- 20261221-1400: DCS 2.9.34.

All of them were flown with `heavy_germany_f4.miz`, so on the **Germany** map (corrected 2026-12-22; this list said Caucasus). No other map was ever recorded offline; what Senaki gives is in §13.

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
  - Every time the camera leaves 250 m of the path (50 m until §10) or has flown half of it (no sooner than 3 s apart), the worker proves a new list for
    the segment of velocity × `EmptyItemSkipAhead` (default 15 s, 3-60, at most 8 km). The blocks are those of all recordings that
    agree on table and instances.
  - The new list goes through the usual `g_next` exchange, with no stall on the render thread.
  - Every list is checked against DCS's own call twice, as before. The guard and the session-off on any difference are unchanged.
  - If chains are refused for something the recordings lack, for 1 s, every chain is recorded once more beside the list in use (§10).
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

## 10. The cockpit flight (round 20261222-0927), the F11 flight (0638) and what was changed (2026-12-22)

**Seen in the cockpit:** six tries, each "no recording in 40 s (failed 0, no layout 0)".

1. **Every recording was thrown away as one of an odd frame.** DCS dispatches addsubobjects for 9 chains a frame, always. In flight the two nearest
   cascades have no block in reach, and then their Parse with blocks does not come: 50,246 Parses to 64,597 addsubobjects in the first window, and
   7 to 9 in all six. The trace of 09:33:50 shows `a52 S | a52 S | B503 a52 S | ...`. The capture counted Parses, found 7 chains instead of 9, and
   dropped the recording without a counter. The parked round 0352 has 9 Parses.
2. **The recordings were slow.** The worker looked once a second, with three capture slots and one 16 MB block copy a look. One window lost about
   5,500 captures for want of a slot and copied 419,846 blocks: at 256 MB the whole block cache was thrown away, with blocks that waiting chains needed.

**Seen in F11 at speed:**

3. **"zoom".** One a frame is chain 4 (§3). The rest: a list made from recordings that lacked a chain (40 s were over), and the cascades' word for the
   realtime lights, which is not initialised by DCS (0 in one frame, a58fe768 in the next). The guard compares whether it is 0.
4. **"block".** The guard judged 64 blocks once a second and forgot its judgments with each new list, every 3-8 s. A block that could fill one
   place anywhere refused its whole chain. After 5 s of that the list was dropped and everything recorded anew, 25-41 s without a list, 14 times.

**Changes:**

- **Chains without blocks are counted as chains.** A chain is `[Parse with blocks] (other producer)* addsubobjects`. One without the first is DCS's,
  as is a chain whose Parse was missed. After 8 frames in a row the recordings wait for it no longer. When it has blocks again and its camera is
  not in the list, it is refused for "zoom", and that starts new recordings (below). A frame's number of chains is learned while recording (seen in 4
  of the last 16 frames), so a mirror or a pod does not stop them.
- **Each chain is asked for once**, the next that has no recording. The worker looks every 50 ms while recording and between a list and its
  check. The cache keeps what a waiting chain needs.
- **The lights' word**: a camera with lights on lets through a subset of what one with lights off does (`EvalRecRegion` returns before any
  mark). Cascades are proven for lights off, and the list then holds for both. The guard's comparison is unchanged.
- **Blocks DCS wrote are in the next list.** The guard keeps their contents (up to 24,576 blocks, 96 MB) and in which order they came. A list along
  the way takes over what was written before it was made; whatever is written later is judged, as before.
- **A new block takes places back, not the chain** (`eilist::Lower`). Places it could fill go down to the reach they are still proven for, 0 being never.
  That is the reach a list made anew with the block has, checked place by place: 200 random cases, and eight recorded sessions with 101-214 blocks taken
  out and streamed back in (`EmptyItemsFlight --stream`): 0 places differ. Judged by a thread of its own as soon as it is written (12-17 us a block).
- **Recordings beside the list.** When chains are refused for a zoom, a producer or a block nobody knows whole for 1 s, every chain is recorded once more
  under the same watch while the list stays in use. At most every 5 s, up to 60 s when it does not help.
- **A new list for leaving the path** only from 250 m on: up to there each place's own reach already decides, and 97-99 % of the items stay.
- **No silent give-up.** Every way a recording can end without a result is counted, and the lines name it.

**Lines to read after a flight** (`DcsQvCull.log`):

- `empty items lever: recorded in ... s: chains=9 recorded=2,3,5,6,7,8 without=0(no blocks),1(no blocks),4(drew nothing) ... lost: ...`
- `empty items lever: recording since ... s:` with the same state, every log window, while it is not done;
- `empty items lever: list N blocks=... written_since=... not_whole=... cams=... judge_ms=...` for each list along the way;
- `empty items skip: run ...` (unchanged) and after it `empty items skip: own ... watch_ms=... blocks written=... fit=... places_given_back_for=... not=... missed: ...`.

**What to expect in the cockpit.** An estimate, not a measurement. 0927 has about 2,490 items a frame in the four views and cascades 2 and 3, about
2,080 of them empty (oracle, by chain). Of the judged items a list left out 47 % offline (2201, 300 kt), 27 % live in 0352 (two cascades refused), 19 %
in 0638 before take-off. That is 500-1,200 items a frame while a list is in use, and it is in use about 84 % of the time (§2). At 0.45-0.6 us an item:
**0.2-0.6 ms a frame**.

**Own price on the render thread:** 1.0-1.6 us a chain for the question at its start with every block of its list judged (2,500-3,900 blocks), 0.13 us
a streamed block plus the wake of the judge. That is below 0.03 ms a frame. What looks at the items is in `loop_ms`, as before. `watch_ms` gives the live value.

**Not covered:** the view part above 100 m of path (so what is empty only because it is out of view is drawn at speed); the items of chains without
blocks (about 100 a cascade); a chain with a kernel nobody knows. More than 24,576 blocks written under one watch: the rest stay unknown until
the next recordings (`no_room`).

**Tests.** `QV_EOR_ONLY` 120 -> 126 checks, `QV_EMPTYSKIP_ONLY` 625 -> 637, `QV_ESKIP_ONLY` unchanged, 0 failures. The flying situation against the old code:
no chain recorded in any of four frame patterns; items left out in 0 of 600 frames with a block streamed in each. Now: every chain with blocks, 600 of 600.

## 11. The first check in a flown cockpit (round 20261222-1052) and what was changed (2026-12-22)

**Seen:** recorded in 1.8 s, first list 7 s after the lever went on, at 297 m/s. 40 control calls and 69 checked calls had no difference but one: the call of the first
G-buffer view, third round, 925 items, 312 left out. One item drawn in both makings had another view at PS t0; its commands were as many, the image, the
order and the state at the end were equal. The same call had passed in both rounds before. The lever ended for the session.

**Cause: DCS's texture streaming fits everything seen; the log does not prove it.** DCS's view getter (`0x47c60`) takes over a finished load of a texture
when an item asks for the view (`0x49ca0`), and loads finish on threads of their own: whichever making comes first after that binds the new view.
The lever writes to no texture. It refuses an item with a finished load, and asks for the textures of an item left out as DCS's own call does. A fault of the lever would come
back with the same list, call and camera path; two rounds had passed. In flight the streaming ran in 34-42 windows of a second (`prefetch:` lines). The log had no address, size or mips; the new lines have.

**The check now** (`Check` in `empty_item_skip.h`):

- With items left out, then DCS's, as before. Equal in everything: through. So a call that passes, passes the same comparison as before, at the same price.
- Not equal: three makings more in the same frame, DCS's, with items left out, DCS's. The first two each start from what a call of DCS's left behind. DCS's two equal and the
  one between them not: the end, as before. Anything else is no verdict; the call is asked again two steps later, beside the others.
- The very first making is kept because it alone starts from what the frame really had. Against DCS's, A B A by itself would not see an item that leans on
  a state left from before the call.
- The control's difference is asked again as well.
- **16 tries.** One of 69 checked calls differed, one of about 9 of the G-buffer. If six in ten did, 16 in a row happen once in 3,500. A call that never stands still costs about 2 s at 60 frames/s.
  Then nothing is left out in this call with this list, it does not count as compared (also not from earlier rounds), and the next list asks it again. The other calls are used: each has its own verdict.
- The views bound in a check are held until it is judged, so none gets the address of an old one, and size and mips can be read.

**Also looked at, for what else streaming could end:**

- Targets that cannot be compared, or commands of DCS's own call that cannot be read: that call is DCS's for the list. They ended the session.
- `cut`: the item behind the one left out is read as drawn for certain, and DCS passes over it. If what that reading rested on has changed since (an item or a type
  unloaded), that call is DCS's for the session (`cut by DCS`); if not, it is the end as before. Whether DCS unloads during its loop is not known; no flight had a cut.
- Unchanged, still the end: a count or another bucket read back under an item left out, a lost read-back, a read fault, a failed texture request. DCS's own code reads the same objects at the same place.
- `TerrainHold` shares only the recorder, not the check; it judges nothing on its own there.

**Lines to read:** `not judged ...` (two lines: what differed, and what DCS's own two calls and the second making with items left out say), `differs call= item= at=srv.PS.t0 in order: left_out <view>(texture <address> WxH mips= ...); dcs ...`,
`call=N ... is not used with this list`, `check done ... not_judged= calls_not_used=`. **Streaming is confirmed** when `dcs against dcs` has diff > 0, or when the order is old, new, new, new, new with
another size or number of mips. Against it speaks `left_out` always one view and `dcs` always another: that is the end, with the lines beside it.

**Where the items of that flight stand** (both whole rounds of the check, 8 G-buffer calls, 6,015 items): 35 % left out, 19 % not proven (`kPlace`), 1.5 % in front of a class not seen, 45 % of classes the
lever does not judge. Over all calls 1,630 of 4,490 items a round. Not cheap to gain: the not proven ones need the view part, which stops at 100 m of path (the path was 4,460 m). Chain 4 (three calls, "zoom" each time) draws nothing in the recordings, so
its camera and places are in no list; it had 18 and 4 items when it was measured.

**Not covered:** a difference that is only ever in the very first making never ends the lever; the call stays unused. In a call that DCS never lets stand still a fault of the lever is not found, and nothing is left out there. A
view that changes and changes back within the makings would look like the lever's.

**Tests.** `QV_EMPTYSKIP_ONLY` 637 -> 676 checks. On the code before, 15 of the new ones fail.

**Five flight tests that failed together under load** (about 5 of 192 runs with 32 at once; 1 of 384 at d0196cbe, whose tests give the GPU less to do): the lever had ended
with "a read-back was lost". The test's frames had no Present, so on a loaded PC they ran more than 240 frames ahead of WARP. A frame of DCS ends in a Present and in the VR
runtime's own frame, which wait when the GPU is a few frames behind; no log on disk has that end. The rule is unchanged, the tests' frames now wait as Present does, and the KILLED line
says whether the GPU was late or the Map failed. `LostBack` holds a read-back back on purpose.

## 12. The lost frames at each new list (rounds 20261222-1215 and -1254) and what was changed (2026-12-22)

F-16C cockpit, 450 m, 300 m/s. No KILLED, over 2,600 calls compared, 2 not judged. Net saving 0.337 ms a frame [0.309, 0.365]. But after each new list (every 8.1 s) a window of 2 s
ran at 85-87 fps instead of 90: 8 to 10 lost frames.

**Cause, measured** (`QV_EIF_BENCH=1`, RTX 5090, 33 calls a frame, targets of the real sizes, 5.4 ms of GPU load; 231 checked calls, 1,883 ms):

| part | ms in all |
|---|---|
| waiting for the GPU at the mapped copies, and comparing their rows | 1,703.5 (7.4 a call) |
| textures made for the copies | 90.3 |
| the making with items left out / DCS's | 40.0 / 39.1 |
| freeing, commands and constants, copies | 5.3, 4.5, 0.6 |

So each of the 33 checked calls was a frame 11 to 13 ms too long. And nothing was left out until the check was done.

**Now:**

- **No wait** (`empty_item_image.h`). Commands, constants, order, places and state are compared at once. The images are copied into textures of our own (a pool, 384 MB at most, kept from list to
  list) and read back in strips of 2 MB a frame with `DO_NOT_WAIT`. The call counts as compared when every strip was read and equal. Late by more than 240 frames, a failed Map, or a list
  that goes meanwhile: never compared.
- **The way back is tried first.** D3D11 drops a copy it does not allow without a word; then two staging textures would be equal for ever. So per format two small textures that differ in the last texel go the
  same way, and nothing of that format counts before the difference was found.
- **A difference only in the image** is known too late to make the call again as it was. At its next turn the call is made five times (as in §11): the lever's making differs and DCS's two do not: the end.
  DCS's differ: no verdict. Nothing differs any more: the call stays DCS's with this list (stricter than before: it was asked again). Until then nothing is left out in it, with the old list neither.
- **Spread.** A checked call that cost n times 0.25 ms is followed by n frames without one (at most 16).
- **The list before stays in use** while the new one is checked. Each has its own state of the chains and its own judgments of the blocks DCS writes. The new one takes over when its check is
  through; if it was compared nowhere, or its check ran out of time, the old one stays. Every list is still checked before anything is left out with it.
- **The recording:** the worker's block requests come in order now; the render thread sorted and copied all that were left (up to 23,000) at each step. 1.10 -> 0.14-0.18 ms a step (1.38 in flight).
- **The watch** (0.149-0.159 ms a frame): a clock was read twice at each of DCS's buffer updates, for a look that costs 3 ns; and each update was charged 20 ns.
  One update 25.1 -> 12.7 ns, charged 16. The test of a chain's list of blocks 3.1 -> 1.8 us (4,000 blocks). `writes_seen=` in the `own` line now says how many updates a frame there are; without it the flight's 0.15 ms cannot be split.

| bench, render thread | before | after |
|---|---|---|
| a later list: worst frame over DCS's own | +11.5 to +12.9 ms | none from the check (its own worst: 0.93-0.95 ms, less than what is saved in the same frame) |
| ... frames over by more than 3 ms | 33 of 104 | 0 of 249-259 |
| ... in all | 232-235 ms | 20-21 ms |
| ... frames with nothing left out | all | none |
| first check: worst frame | +11.8 ms | +1.5 ms |
| ... frames over by more than 3 ms; in all | 165; 1,162 ms | 0; 122 ms |
| GPU, worst frame | +7.3 ms | +1.2 to +1.3 ms (first check +1.8) |

The check of a later list takes 2.7-2.9 s at 90 fps instead of 1.2 (1.8 in flight). Four frames of it stay over 0.5 ms: the four G-buffer calls, each made once more in one frame. Making less of the call
would prove less. Single frames of +0.6 and +1.3 ms were seen in the bench in which the check's own clock says 0.00; one like them (+0.9) came in a window without a check.

**Lines to read:** `check cost list=N through|given up beside_a_list= frames= calls_made= render_ms= worst_frame_ms= worst_call= frames_over_half_ms= read_back_mb= waited_frames= most= not_waited_for= textures_made= pool_mb=`,
one a list; `list N was compared in no call: list M stays`; `own ... writes_seen=`; `recorded in ... step_us_most=`.

**Not covered:** the copies on the GPU (up to 752 MB a list). At a GPU less than 1.3 ms from its limit a big call may still cost a frame. A fault that only the image shows is found some frames later than before (6 on average, 20 at most in the bench) and confirmed at the next turn of its call; meanwhile nothing is left out in it with the new list.

**Tests.** `empty_item_late_test.h`; on the code before, "maps no image that the render thread would wait for" and "items are left out with the one before" fail. 384 runs of `QV_EMPTYSKIP_ONLY`, 32 at once: no failure.
The first such series found 97 of 384 failing: the pace counted the time Windows had taken the thread away, so one call could hold the check up for hundreds of frames. Hence the bound of 16.

**A fault of the judge's thread** (code review, same day) ended DCS: it was the one thread of the lever that did not run under `exit_guard.h`. Now it ends that thread only: `KILLED: the thread that judges DCS's new
blocks died`, nothing is left out from then on, and the guard's and the judge's locks are given back (a fault skips the destructors, and DCS's render thread takes the guard's lock at each upload).
The same when the engine's worker dies (`KILLED: the engine's worker thread died`): the lever stayed on before, while the log said all was off.

## 13. The long route (round 20261222-1504, Senaki) and what was changed (2026-12-22)

AI F-16, camera in F11, 25 minutes, 170 lists: 6,932 checks, 0 differences. But from the first height on nothing was left out for the rest of the flight, and before that 49 to 162 items a frame.

**Why nothing was left out.** Not the distance from the recordings' origin: a list along the way is proven around the origin of the moment it is made, whatever the recordings' was. The `origin` and `cell`
refusals in the `run` lines are those of list 54, which stayed in use while the aircraft flew away from it, because 173 newer lists were "compared in no call". Those were refused for `block` (3,416 lines), `zoom` (1,304),
no blocks (587), origin (44), cell (24):

| cause | change |
|---|---|
| The guard keeps the contents of 24,576 written blocks. Full at 15:18:40, after 13 minutes; every block written from then on was unknown for good (`no_room` 0 to 78,844) | The lever takes the contents over at each list (`TakeNews`) and the guard lets them go once the lists in use have judged them (`Release`). What was written of a block stays noted. The lever holds each block once, at most the whole table: 72,234 blocks, 290 MB; a recorded content goes when DCS overwrites it |
| Only refusals of the list in use asked for new recordings | Those of the new list, counted in its check, ask as well, at once (`the new list's own chains are refused`) |
| New recordings replaced the old ones whole. High up the near cascades have no blocks and are not recorded; coming down they were refused for `zoom` | Up to 8 chains of earlier recordings go on for zooms the new ones do not have (`kept of those before: zooms= blocks=`) |
| `blocks=65536/65536 cut=6698`: only the nearest 65,536 blocks are recorded, those the chain lists first. The rest is unknown: a chain that lists one is DCS's, so it is safe | A block an earlier recording had, and DCS has not written to since, stays known |
| Standing after the restart, five recordings were never made into a list: the next list waited for the camera to move | New recordings have a list made at once |
| At 30 frames a second a check takes 9 to 11 s, the way ahead was 15 s, and the next list is due at half of it: gaps (`cell`) in take-off and the first low pass | The way ahead is at least 2.5 times the last check + 2 s (60 s and 8 km at most) |

Sound because all of it is under one watch, which ends at any write into the tables. A block's instances carry the number of their last write; a new entry alone is put to the contents of that number, and
contents of an earlier write are never used. Kept chains bring their camera and other producers only, never blocks.

**The account.** On that route the lever cost more than it brought: 162 items are worth 0.065 ms (0.38 to 0.43 us an item, `split` lines of round 20261222-1436; 0.4 is used), the watch 0.12 to 0.18 ms, a check 26 to 35 ms.
Now, over at least 3 lists and 20 s, or 60 s without lists: when the items left out are worth less than watch and checks together, it goes quiet. No list, no recordings, no checks; the guard follows the two camera constants only.
It tries again after 30 s (then 60, 120, 240) if the height is another by 500 m, the place by 20 km or the speed by 60 m/s, and without that after four times as long. A window that pays sets it back to 30 s.
Lines: `quiet: N items left out a frame are worth ...` and `back after N s: why`. What the rest itself costs a frame is not measured. In the measurement with `EmptyItemSkipSplit=1` the items count twice (half the frames are DCS's).

**Why Senaki gives so little.** All earlier numbers are from Germany. In taxi all 8 chains with blocks were in order and no block was unknown to the lists (`not_whole=0`; the `own` line's counter of that name counts the first of a block's two
writes), so it is neither F11, nor the near cascades, nor unknown blocks. The proof itself calls only 21 to 27 places empty (95 to 101 high up), in Germany 465 to 511. The same 20 places come back in each call: G-buffer 20 of 315 to 378 items
(Germany 283 to 314 of 900), a cascade 20 of 98 to 100 (232 of 357). Whether the 213 to 843 items refused for `place` are empty at all cannot be told from these logs, so nothing was changed in the proof.
Two new outputs tell it: for each set of recordings `of the recorded draws N, without an instance E, of those proven P, not proven for blocks= cpu_objects= ground= children= another_chain=`, and `not_listed= not_proven= too_far=` in the `own` line.
If E is small, there is nothing to win on that map. If E is large, the largest of the five says where a sharper proof would pay; `ground` and `cpu_objects` count a type with all its levels, wherever it stands.

**The first check.** One strip of 2 MB a frame like the later ones, for its first 10 s, then two (the 45 s limit stands; at 30 frames a second it would not be through otherwise). At most one texture over 8 MB is made in a frame, and
no copies are put into the frame that made them. Not measured on a GPU yet.

**Also:** `writes_seen=` was always 0 in flight. Before a mission is loaded the lever says `not there yet` once and looks every 5 s, not `not started` and 60 s. Open: single steps of 12.9 and 14.4 ms at 15:19:02 and 15:19:25 while
recordings were made, inside the copy commands of one fetch; the log cannot say whether the driver or a preempted thread, and fewer recordings make them rarer, not impossible.

**Tests.** `LongWay`: 120 km, 60 origins, 34,000 written blocks, four new sets of recordings, three of them without the zoom flown with, one of those with a chain nothing can be proven from; items are left out in every frame. `Account`: the account, quiet, back.
Each fails when its change is taken out: room, kept zoom, recordings while standing, the new list's refusals, and the number of a block's last write.

## 14. The view part at slow speed (2026-12-23)

Up to here a list along the way had a view part only when its whole way was 100 m or less: up to about 7 m/s. Its masks were made at the start of the way, so
half of what they cover lay behind the camera. A list from a fast time stayed after the landing: a parked camera never comes to the half of its way.

- **The place of the masks** is ahead: half the way, at most 90 m (`ViewAt`). Any place is right: the masks are made for it over the blocks of the whole list,
  and the render thread asks each chain whether it is within 100 m of it (`eiview::Holds`), as before. The length of the way was never part of that proof.
- **None** when the camera would be past them within its check and 5 s more: about 20 m/s at 90 frames a second, 12 m/s at 30, 9 m/s before the first check.
- **Another list** (`SlowDue`, at most every 3 s) when the way of the one in use is over four times the way of now and 250 m more, when the camera has become slow
  enough for a view part (with a quarter to spare), and before it leaves the masks.

Without the flight mode a list with its masks holds from one place and is made again only below about 14 to 20 m/s, 20 s after the last recordings: at 8 m/s the masks
serve 12 of 31 s. What stays different while parked: a list along the way is proven over the blocks of all recordings together, the other over each recording's own.
That is safe and can prove less; how much is for the parked pair to say.

**Test** (`SlowView`, WARP): 5 to 30 m/s, straight and in turns of 6 and 17 degrees a second, a restless head, every frame against the kernel's own test of its camera. No
item with something to draw is left out; the masks are used in 95 to 100 % of the frames up to 20 m/s and never beyond 100 m; from 25 m/s there are none. After 120 m/s and a stop
they are back within 9 s and stay. Masks of a place 800 m off make it fail.

## 15. Beside Skip hidden water (2026-12-23)

Round `20261223-0322` (parked, the default keys, no water in view): no list in 5 minutes, "a watched buffer was written to past DCS's buffer classes" at each of 14 recordings.
The writer was ours: [Water] SkipHiddenWater keeps DCS's uploads during the mask pass of a tested view and issues the last of each buffer once more behind it. Since 949a1bd9 that
goes through the upload capture, and the guard took it for a strange write. With water in view the skip rests: round `20261223-0243` had one break, at its only new tests.

- **The replay is known** (`eiguard::Block`, `Again`): it is taken only for a buffer that DCS's classes wrote in that block. Constants and the block list are compared with the bytes known here;
  if they differ, that buffer is not known until DCS writes it again.
- **A block that may have lost an upload**: what was written in it is not known until DCS writes it again; a table or a terrain block ends the guard.
- **The line names** the buffer, its size, what was written and the callers.
- The water skip itself no longer loses uploads: DCS's buffer classes tell it of each write first, and its hook goes back when d3d11 took it out (`w1_water.h` BlockWrite, HookBack).

**Tests** (`BesideWater`; `w1_water_test.h` 8e): two blocks in each frame, a flush inside each: 30 items left out, as without them. Without the guard's part: none, and the guard's line names b10.

## 16. A crash with a full table of calls (2026-12-23)

Round `20261223-0357`: C0000005, read of 0x31, six seconds after the flight began. `Render` read `at->compared` for its log count behind DCS's call, and `at` was null.

- The table of calls has 64 places (`kSites`) and all were taken. A call without one leaves nothing out: `g_chainOk` is cleared before it.
- DCS starts a cascade's chain inside its first call (shading 15). When that call returned, `g_chainOk` was true again: it was the next call's.
- `g_on` was true: the first check had just gone through.

What is counted for a call is now taken before it. **Test** (`Twice`): a full table, a list in use, a chain started inside a call without a place. Without the change the test program
ends with the same exception. A line of the log, `beyond the table of 64 calls`, gives the calls and items a frame that have no place; without it there were none.

**What DCS's own call can change on the same thread before it returns** (its chains, producers, dispatches and passes run our hooks inside it):

| State | Changed by | Read behind the call |
|---|---|---|
| `g_chainOk`, `g_chainSerial`, `g_whyNot`, `g_viewOn`, `g_side` | a chain that starts, a producer that refuses | `uncompared` and `zoom` were, both are taken before now; the check takes `proven` before and compares the serial for the view part; `Item` stops at another serial |
| `g_passIx` | a pass inside a pass | `judged` was; taken before now |
| `g_on`, `g_running`, `g_checkThis` | a frame's start (`Step`), which only follows DCS's frame count | `usual` and the counts do not read them |
| `g_list`, `g_cand` | `LeverFrame`, `GiveUp`, `RoundOver`, at a frame's start | not while `g_call` is set, and it is set for each call that leaves items out or is checked; the plain call holds no list |
| `g_call` | a terrain call inside another | with `g_call` set the inner one only passes on; without it the inner one takes a place of its own, and the outer one uses only `at` and its own values |
| `g_ord`, `g_starts` | calls, chains, a frame's start | counts only: a wrong one refuses the next call |

**Every use of a place in the table**: `SiteOf` is the only source and the only one that can be null. `Render` tests it at each use; `CheckedCall`, `Check`, `NotJudged`, `Settle` and the verdicts
take a reference and are reached only with a place. The images that wait keep a pointer into the table: it is a fixed array, and `ForgetSites` and `ResetState` drop them. `Mine` (the guard's judgments of a
list) can be null and is tested at its three uses; `JudgedFor` gives an empty one.

**What another thread may replace while the render thread reads it**:

| Pointer | Replaced by | Why the reader is safe |
|---|---|---|
| `g_list`, `g_cand` | the render thread only, at a frame's start | a list put aside is freed by the worker when no hook is in (`g_inHook`); one that comes in later finds the new one. The judge thread reads under the lock the lists are freed under |
| `g_next` | the worker; the render thread takes it | both by exchange: each list has one owner |
| all of them at the end (`ResetState`) | the worker | the phase is off first, then no hook is in; each hook looks at the phase again after it has counted itself in |
| the guard's buffers, bytes, judgments (`g_buf`, `g_cb10`, `g_judged`) | uploads of any thread, the judge | the guard's lock, held through `OnParse` and the chain it hands on; `Chain` points into it and is not kept |
| `g_ctx`, the arguments buffer of a pass (`Pass::args`) | DCS | the context lives as long as the device; the buffer is read within the call that named it |
| `g_applyOrig`, `g_drawOrig`, `g_checkSlots` | the worker, before the hooks go in | never changed while they are in |

## 17. In a lasting turn: a list along the arc (2026-12-23; flown, NO-GO, taken out 2026-12-24, see 18)

Rounds `20261223-1815` and `-1827`, scene `low`: the camera circles at 2,400 m radius, 250 m/s, 6 deg/s, 30 real frames a second. Nothing was left out, every chain refused for "cell", and
the watch cost 0.22 to 0.26 ms a frame.

**Not the camera.** `orbit.tsv` shows an even circle (5.96 deg/s, 2,399.9 m), and the lists had its speed right (249 to 251 m/s). Three things together:

- **The straight way.** At this radius the circle leaves it by 250 m after 4 s and by 1,000 m, the widest reach, after 9 s.
- **The slow check.** List 3 began with the control again (DCS's own call made twice, which says nothing of a list): 15 s of its 18. The first round that asked for the list came when the camera was
  more than 1,000 m off. Each new list did the same, because no check had been through with four full rounds: list 1 had three of them at 45 s, was given up, and all three were forgotten.
- **No quiet.** The account began only after a first check was through. And the refusals had every chain recorded once more each time, which could not help.

**As tried (e408b92a).** The first two points are out again, the last three stay:

- **The way ahead follows the turn** (`empty_item_way.h`): the headings of two chords of the last 4 s give the rate; from 0.6 to 34 deg/s the way is the turn's arc in straight pieces of up to 30
  degrees (at most 12, once round, 8 km), the corners a little outside, so that no place of the arc is more than 41 m off at 2,400 m, on the first piece, which begins at the camera, 61 m. A jump of the camera is no turn.
- **The same proof** (`eregion::Way`): a place is proven only if it is empty within its reach of every piece. A chain's distance is the one from the nearest piece, a new block is judged along all of
  them. A list still has one camera a zoom, not one a piece. The guess is never relied on: only the distance of the frame's own camera counts.
- **What was compared stays compared.** A call that passed the control is not asked for it again. The first four full rounds may be those of several lists; each list still has at least one of its own
  before it is used, as every later list had.
- **A list left behind ends its check** after 30 frames beyond its widest reach (`LeftBehind`, log: `check ended: the camera has left the way`, `left behind`), without the pause of a check that ran
  out of time and without new recordings.
- **Three lists one after another that held for no call: quiet** (`HoldsNowhere`), 30 s, then twice as long each time up to 4 minutes, unless the list in use pays. The guard then follows the camera
  only. Another turn (by 2 deg/s) wakes it like another height, place or speed.

**Replay** (`EmptyItemsFlight --turn --fly`, recordings of `20261221-1400`; no DCS): the lever's own steps, a check of 235 frames as measured in round `20261223-0230`. Items a frame left out, and the
share of frames with none:

| Way at 250 m/s | 30 fps straight | 30 fps turn | 45 fps straight | 45 fps turn |
|---|---|---|---|---|
| straight | 4,272 (0 %) | 4,272 (0 %) | 4,386 (0 %) | 4,386 (0 %) |
| 2 deg/s | 3,158 (20 %) | 4,081 (0 %) | 4,073 (0 %) | 4,196 (0 %) |
| 3 deg/s | 1,615 (53 %) | 3,587 (0 %) | 3,552 (0 %) | 3,717 (0 %) |
| 4 deg/s | 727 (73 %) | 2,758 (0 %) | 2,178 (23 %) | 2,972 (0 %) |
| 6 deg/s | 42 (98 %) | 2,291 (0 %) | 965 (54 %) | 2,508 (0 %) |
| 10 deg/s | 0 (100 %) | 1,900 (0 %) | 257 (84 %) | 2,062 (0 %) |
| flown, `20261223-1827` | 53 (97 %) | 1,906 (0 %) | 861 (54 %) | 2,149 (0 %) |

"straight" is a list for the straight way with the *short* check; as flown, with the control each time, it was 0. The recordings are of one dense place: the counts say what a turn keeps of a straight
flight, not what another scene has. A tight circle stays near that place, so part of the fall with the rate is the scene's.

At 90 fps the check is short enough for the straight way too; what a turn keeps there is less checking (7.8 lists a minute instead of up to 16) and some items. "Bound" is what a list for the
camera's own place would leave out in every frame. The second recording is `20261216-2201`:

| Way at 250 m/s | 90 fps straight | 90 fps turn | Bound | Second: 30 fps straight | 30 fps turn | 90 fps straight | 90 fps turn | Bound |
|---|---|---|---|---|---|---|---|---|
| straight | 4,441 | 4,441 | 4,557 | 4,178 | 4,178 | 4,333 | 4,333 | 4,456 |
| 3 deg/s | 3,688 | 3,713 | 4,051 | 1,623 (53 %) | 3,609 | 3,714 | 3,743 | 4,055 |
| 6 deg/s | 2,307 | 2,511 | 3,183 | 44 (98 %) | 2,412 | 2,386 | 2,610 | 3,208 |
| 10 deg/s | 1,577 (10 %) | 2,089 | 2,884 | 0 (100 %) | 2,074 | 1,707 (10 %) | 2,243 | 2,940 |
| flown | 1,964 | 2,052 | 2,873 | 55 (97 %) | 2,072 | 2,047 | 2,172 | 2,896 |

(No percentage: no frame without items.) Of the bound the turn's way has 89 % at 3 deg/s, 74 % at 6 and 68 % at 10 at 30 fps, and 92, 80 and 74 % at 90 fps; a straight flight has 94 and 97 %.

**Expected render time, an estimate and not measured in flight.** That share of the live count times 0.4 us an item, less the watch (0.24 ms a frame at 30 fps, 0.10 at 90) and the check (26 ms a list,
at 30 fps up to 55; 5.6 lists a minute at 30 fps, 7.8 at 90, so 0.08 to 0.17 ms and 0.04 ms a frame). Net ms a frame, for two live counts: 2,400 items (scene `low`, parked) and 1,100 (the split of
round `20261223-0230`):

| Way | 30 fps, 2,400 | 30 fps, 1,100 | 90 fps, 2,400 | 90 fps, 1,100 |
|---|---|---|---|---|
| straight | 0.49 to 0.58 | 0.00 to 0.09 | 0.80 | 0.29 |
| 3 deg/s | 0.44 to 0.53 | -0.02 to 0.07 | 0.75 | 0.27 |
| 6 deg/s | 0.30 to 0.39 | -0.09 to 0.00 | 0.63 | 0.21 |
| 10 deg/s | 0.24 to 0.33 | -0.11 to -0.02 | 0.57 | 0.19 |

The same sum for the straight way at 6 deg/s: -0.47 to -0.34 at 30 fps, 0.53 and 0.15 at 90. So the gain of the arc itself is large at 30 fps and 0.06 to 0.10 ms at 90. At 30 fps with few items a turn
does not pay; there the account's quiet has to end it.

**Tests** (WARP): soundness on every piece of a turning way with a planted fault, the way ahead at 1 to 10 deg/s, a reversal, straight again, a jump, the lever in a turn of 6 deg/s with the check of 30
fps, a list left behind, and the quiet after three lists. In the turn of 6 deg/s, with the check of 30 fps (7.8 s), items were left out in every frame; after a reversal they were back after 5.5 s,
straight again after 6.5 s (with a check of 2.6 s: 0.2 s and at once). They found a deadlock before any flight: a frame's start runs inside the guard's lock, and `LeftBehind` asked for the camera under the same
lock. It now uses the camera of the last chain, copied where the lock is held.

Flown twice: `20261224-0521` OPEN, `20261224-1237` NO-GO.

## 18. In a lasting turn it rests (2026-12-24)

**Round `20261224-1237`** (scene `low`, circle at 6 deg/s, 250 m/s, 67 fps uncapped, FG off, render thread 95 % busy, 8 circles 0 1 1 0 0 1 1 0): 0.42 ms a frame *worse* with the lever [0.11, 0.72], though its own split says +0.04 net of the watch
(0.28 ms; checks 0.05).

**Where it goes** [M: the 2 s `perf:` windows compared at the same place of the circle, because the scene around it differs]. Circles 2 and 3 were mostly quiet ("3 lists held for no call") and the round itself got 0.8 to 1 ms faster from the first circle to the fourth, so only circles 6 and 7 say anything of the lever at work:

| Against the circles without it | ms a frame |
|---|---|
| a list in use, no check running | +0.04 ± 0.09 |
| more, while a check runs | +0.47 ± 0.13 |
| ... in round `20261224-0521`, uncapped | +0.24 ± 0.15 and +0.33 ± 0.20 |

A check ran 62 % of the time (a list every 8 s, its check 5 s). Its own account knows 0.145 ms a frame of it. About 0.35 ms are seen by no account; candidates, which these logs cannot tell apart: the hooks on d3d11's draws, in only during a check; the calls made twice, which the GPU draws twice; 700 to 780 MB a list read back.
Not the cause: recordings (none in these two circles). Not told apart: making a list (105 to 125 ms of a worker).
So the arc gains nothing even with free checks, and fewer lists or a cheaper watch would not make it worth keeping.

**The released way (0.8.1) loses there too** [M]. Straight lists, 30 fps: round `20261223-1815` nothing left out once off the way, watch 0.225 to 0.258 ms a frame, checks up to 0.18, quiet after 41 s; `20261223-1827` nothing in 61 s, watch 0.225 to 0.241, checks 0.13 to 0.15, never quiet. Net -0.22 and -0.41 ms by its own account, without
what that does not see. No uncapped flight of it.

**Now:**

- **The way ahead is straight again.** Of 17 stay: what a list compared stays compared, a list left behind ends its check, quiet after three lists that held for no call.
- **In a lasting turn the lever rests** (`eiway::Turning`, `TurnRest`). A turn is told by its acceleration across the way, not its rate: that is what takes the aircraft off a straight list. In at 10 m/s2 (45 degrees of bank, 2.3 deg/s at 250 m/s) held for 10 s; out below 5 m/s2 for 4 s, twice as long (up to 32 s) each time a turn followed within a
  minute. Between the two it stays as it is, and so it does when a jump of the camera makes the turn unknown. A circle no wider than 250 m never leaves its list and is no turn.
- **At rest every hook is out**, by the way the key's own 0 takes (`Off`): no list, recordings, check or watch, and the oracle's hooks go as well (`main/worker.inc`). The quiet of 11 to 13 keeps its slots and has never been measured, so it was not used. What is left: one store of the camera a frame and a look a second. That it costs nothing follows from the state
  being that of the key at 0; it is not measured.
- **The camera at rest** is the one the culling hook decodes in any case (`left_cam.h`). Without Quad Views there is none: there it is the quiet of 13, until the way is straight.
- **Back** it starts as switched on, with new recordings, but its first check needs one full round, not four, if four had been through. The key or the flight mode at 0 ends the rest, and so does no camera for 3 s (the mission left); after a restart the aircraft stands or flies level, which ends it like any straight way.

**Open: the check's hidden cost in straight flight.** In the round of the GO (`20261223-0230`) a check ran 49 % of the time. If it costs there what it costs in the turn, most of the 0.20 ms net goes. Its block pairs (interval -0.02 [-0.06, +0.02], at the headset's cap) cannot tell; it needs the key 0 and 1 in turn, straight, uncapped, by frame time: `ewflight` in the ledger's row.
Parked is not in this doubt: no check ran in the parked stretches of rounds `20261223-0427` (130 s) and `20261224-1210` (368 s).

**Where a check's time goes, by the code and the logs** (nothing built for it).

- In its account (0.126 to 0.155 ms a frame): the calls made twice, the copies' commands, the compares and the read-back, all on the render thread, spread by `kPaceMs`.
- Not the cause: the watch's second question while two lists stand (watch_ms with a check in the line 0.101, 0.279, 0.223 against 0.099, 0.272, 0.227 without; rounds `20261223-0230`, `20261224-1237`, `-0521`).
- In no account, and not told apart by these logs: the card's side of it (each checked call draws twice, copies whole targets four times and reads two back, 2.3 to 3 MB a frame); the caches after that; the hooks on every draw of DCS during the whole check, though only the checked call needs them.

**Fewer checks with the proof whole** [estimate, not flown]. Fewer calls or items a list: no, each list is new and each of its calls has to be compared before it leaves anything out. Fewer lists: yes, by a key there is, `EmptyItemSkipAhead=30`
(the path is made anew at its half: every 12 to 15 s, not 7.5): about half the checks for about 2 % fewer items on the recordings (500 kt), 0.08 to 0.12 ms a frame if a running check costs 0.47. A longer path meets more blocks written since. Two more, not built: the draw
hooks in for the checked call only; the compare on the card, bit for bit, with a few bytes read back, not the pictures.

**Tests** (`Turns`, WARP): the flown circle, parked, taxi, take-off, 2 deg/s, turns of 5 and 7 s, a helicopter's circle, F2 and back, a turn the other way, weaving, 20 turns one after another; the rest with every hook out and DCS's own calls, the way back, switched off at rest, no camera, without Quad Views.

## 19. Fast flight: it rests there too (2026-12-24)

[M] Round `20261224-2128`, 250 m/s, no cap: a frame is 0.77 ms longer with the lever [0.47, 1.06], in four pairs of four. By what it was doing, against the passes without it at the same place: items left out and a check running
+0.87, items left out and no check +0.82, no list in use +0.5 to +0.8. In the same stretches the engine's split said 0.22 ms saved. The cost is there whenever the lever is in, whatever it does; which part of it (hooks, watch, what
the worker writes) is not told apart. The split weighs frames with and without skipping while everything else stays in, so it cannot see it.

**Now** (`eiway::Cruise`): over the ground at `kFastMps` or more for 3 s the lever rests exactly as in a lasting turn (18: every hook out); back below 0.8 of it for 5 s. The speed is the camera's; a jump to another view changes nothing.
The line is `quiet: fast flight (N m/s), no gain there: ...`, then `off: at rest in fast flight`, and `back after N s: straight again, or slower`.

[M] Round `20261224-2219`, the same line and reader, rules written before: 20 m/s +0.02 ms [-0.16, +0.20], 60 m/s -0.22 [-0.41, -0.02], at work 99 and 100 % of the time, 2,200 items a frame left out. So `kFastMps` is 10: what is left is
an aircraft that stands, taxis slowly or hovers. The rest in a turn (18) then acts below that speed only, which is never a turn by its rule; it stays as the way out that both use.
[M] Round `20261224-2248`, parked in the cockpit with the flight mode and the view part on, rules written before: a frame is 0.49 ms shorter [0.27, 0.71], four pairs of four, 2,740 items a frame left out. Behind it 30 s at 60 m/s: at rest
after 7.6 s with the hooks out, back 5.7 s behind it, at work again after 17.2 s.
