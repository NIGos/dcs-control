# IHADSS double during head turns

## Picture → Frame generation → Generated picture → Helmet symbols

The app reads `frameGenHelmetSymbols` from the profile. A missing choice means Best.
Sharp HUD is independent. The OFXR session reads both [ofxr] keys at startup.

| Choice | hud_helmet_whole | hud_helmet_pair_relative | Comparison mode |
|---|---:|---:|---|
| Best (default) | 1 | 1 | 3, whole + pair |
| Faster | 0 | 1 | 2, pair |
| Off | 0 (omitted) | 0 (omitted) | 1, 0.7.7 head lock |

Both keys are omitted without a VR symbology layer. OFXR defaults missing keys to zero.
Pair timing applies to 2× pairs (0242) and 3× pairs ([0274](#three-times-0274)). Whole coverage needs a detected helmet
focus view and a matching engine. The developer-only `DCSVR_HELMET_HOTKEY`
overrides the profile for a comparison session and starts at 1. Leave it unset
to measure the app choices. Modes 4 and 5 are diagnostics.

**0.7.8 and 0.7.8 preview.2: off without `HUD_MFD_after_DLSS`** (GitHub #64, 2026-12-21). DCS then runs an
OverlayHDRPassDLSS before each view's OverlayHDRPass. 915ed93a kept its mark, and the tone map refused every view
(`views present 0`, `pre-DLSS HUD` = every window in DcsQvCull.log). Fixed in 0.8.0 and flown: [Q84](MEASUREMENTS.md#q84).

The AH-64D pilot reported no doubling with 2 or 3 on 18 December and saw no
difference between 2, 3 and 5. On the 04:24 rig run the right focus window
cut 1,778/1,778 samples in 2 and 0/870 in 3. The switch preallocates both
paths, so measure costs in separate launches. The original trial rules below
remain the record of that experiment. The VIEW marker is a separate study.

## Three times (0274)

At 3× only 0230 ran until 0274. It turns the generated symbols back by the whole age of the submitted pose. The real
frame's symbols keep that lag, so the images were apart by the pose's age plus the refreshes between them.

**The runtime predicts about 20 ms from the moment of the call, whatever display time is asked for** ([EDGE_LEAD.md](EDGE_LEAD.md#the-forecast)),
and nothing beyond. Read from the pilot's flight of 2026-12-18 (`pilot-ihadss-20261218-1548`, 2×, 90 Hz,
`pose_drift=1`, 3,164 pairs with the head above 5°/s). Asked at the application's xrEndFrame for two display times 11.1 ms
apart, Pimax's runtime gave 0.07-0.16 of the turn the head then made between them. The poses follow the time of the
call: the handoff's were 29 ms of head motion further than xrEndFrame's, and the wall clock between the two was 29 ms.
The submitted pose was 62-69 ms behind the real frame's at handoff (88 in one group), although the real frame was shown
within about 1 ms of its render time.

| Head motion between an image's symbols and the real frame's | 2×, S | 3×, S1 | 3×, S2 |
|---|---:|---:|---:|
| No correction | 11.1 ms | 22.2 ms | 11.1 ms |
| 0230 alone (3× before 0274) | about 40 ms | about 60 ms | about 49 ms |
| 0242 (2× today) | about 10 ms | - | - |
| 0274, constant turn | 0 (with its 2× key) | 0 | 0 |

The 3× column takes a pose 38 ms old at xrEndFrame. That is the 43.6 ms from the application's wait to its xrEndFrame in
the GitHub #64 package of 2026-12-22, less the 5 ms seen on the pilot's PC.

**What 0274 does.** Both synthetics are placed against the one real frame that follows them. The turn between the images
is the head's measured rate, from the poses located at successive frames, times the refreshes between them. A runtime
whose answers do turn with the head (at least half the measured turn over the last frames) is used as it answers.

| Case | What the 3× pair takes |
|---|---|
| No rate yet: first frame, after more than 100 ms without a pair (1×, a pause), a recentre, another space | the runtime's answer for the real frame |
| The real frame's locate fails | the measured turn |
| Neither | 0230, as before |
| One synthetic without a pose | the other keeps its step |
| A 3× late-skip frame | its one synthetic, one refresh before the real frame |
| Auto between 2× and 3× | each frame by its own cadence; the rate is kept through the change |
| Free cadence's slots | no pose, as before |

The rate is the head's of the last frame, so a turn that speeds up or reverses leaves a rest. Replayed on the pilot's
real head motion, with an assumed 20 ms from handoff to the display: at 20-60°/s a median 0.29° of the first synthetic's
0.71° step and 0.16° of the second's 0.36°. Below 20°/s the median rest is 0.19° and 0.10°, and around reversals the step can add more than it takes away.

**2×.** 0242 leaves about nine tenths of its 11.1 ms step on this runtime: 0.15° at 15°/s, 0.6° at 60°/s. The measured turn
is taken there too (`[ofxr] hud_helmet_head_turn_2x`, 1 if absent, not written by the app), from 15°/s of head speed on and
whole at 40: below that a turn's own change is as large as the step. Replayed on the pilot's recorded head path: the median step
at 60-300°/s 0.95° before, 0.14 to 0.17° with it; at 20-60°/s 0.45° and 0.17 to 0.21°.

## Symbols that stand still on the aircraft

Not every helmet symbol goes with the head. The AH-64D's dashed diamond shows where the nose points, a fighter's target box
where the target is: DCS moves them across the display as the head turns. Frame generation held them to the head like the
rest, so in every generated image they went along with it and came back in the next real one.

**How the engine tells them** ([`helmet_fixed.h`](../native/dcsqvcull/src/helmet_fixed.h)). DCS gives each symbol a matrix of
its own. The engine reads it with the view's camera, finds the axes of the display (those most symbols share) and compares each
symbol's place in them with the last frame's, while the head turns. One that goes back by the whole turn stands still. After
three such frames it is written as class 1, like the HUD's symbols, and OFXR keeps it with the world. One that moves by a part of
the turn (a heading tape) stays the head's. In the recordings of 2026-12-18 (AH-64D, twelve pieces of 30 frames) these are the
diamond's 24 dashes and nothing else, and in one of them 4 elements more for its last 3 frames.

`[Perception] SymbologyHelmetFixed=0` turns it off, live. DcsQvCull.log, in the symbology cost line: `helmet symbols that stand
still`. The symbols keep their light either way; only their class changes.

**What is DCS's own.** In real frames the diamond moves 1.2 % further than the head turned (1.687° for 1.666° in the
recordings, the same in every one of its dashes). It drifts a little against the world in a head turn without frame
generation too. The engine leaves it as DCS draws it.

## The monocle rim (0282)

In a head turn the monocle's black rim was torn into blocks, doubled and see-through in generated frames, while the green
symbols and every real frame were right. Not new in 0.8: the captures of 2026-12-18 (between 0.7.7 and 0.7.8) show the
same as those of 2026-12-23 and 12-24. Before 0242 the symbols jumped as well, so the rim stood out less (inferred).

**Why.** DCS draws the helmet model in the cockpit pass, so the mask and the cockpit depth call the rim cockpit. The
composition takes the cockpit for still in tracking space (0031, 0034, 0035) and gives it none of DCS's motion vectors. The
rim turns with the head: once the previous frame is carried into the current camera, it has two places, 100 to 140 px
apart at 75 deg/s. Where the frames disagree, each cell follows the optical flow or a cross-fade.

**What 0282 does.** The resample marks cockpit cells nearer than 0.12 m in both real frames at the same tangent of the
eye. The AH-64D's helmet model reaches 156 mm ahead of its origin, 81 mm behind the eyes: none of it is further than about
75 mm, and no part of its cockpit is that near. A pass after the composition draws that geometry from the current frame
alone at the place its symbols take (the same turn, 0230/0242/0274), and behind it whichever real frame shows the scene
there. The pass starts a frame or two after such geometry is first counted and is not drawn at all without it. It is drawn
in tiles, without those where it is sure to keep no pixel: the rim is a few percent of the view. Other aircraft can have
geometry that near as well (one pilot's flight logs count some nearly always in the F-16C and the F/A-18C), so it runs for
them too.

**The glass.** Its tint is a transparent draw, in no depth, so at the rim's inner edge the two real frames disagreed and the
blocks came back there in fast turns. The pass now takes the scene behind the rim, pixel by pixel, from the real frame that has it
on the same side of the rim. With Fast head-turn compensation it also knows how each frame's views were turned. Tested with
known motion, glass and turned views on the GPU: 0.4 % of the pixels torn at most, 0.1 % doubled.

**Its shade.** The glass gets darker towards the rim. That shade turns with the head, the scene behind it does not, so the
real frame that shows the scene had it under another part of the glass: small steps, a cell each, stayed beside the rim in
fast turns (round `20261226-2216`, with Fast head-turn compensation on and off). The two real frames show one piece of the
scene through two places of the glass; their ratio gives the shade, and the pass takes each pixel to the shade of its own
place. Tested with a glass like it: the mean error beside the rim 0.84 and 0.98 codes before, 0.55 and 0.59 after.

Left as it is: head-fixed geometry further away than the limit (flight log, `cockpit_mask` result=28, b counts cockpit pixels up to twice the limit).

The limit is a depth, not a speed: how far the head turns between two real frames does not decide what is marked. Tested
with 0.8 to 6 degrees a real frame (75 deg/s is 1.7 at 45 fps, 2.5 at 30).

`[ofxr] cockpit_head_mesh=0` turns it off, live (needs 0283: before it, the first live change of any key switched it off
for the session, seen in flight 20261224-1037). Measure: `read_monocle.py`, limits in
[MEASUREMENTS](MEASUREMENTS.md#q-new-fix-monocle-rim).

## Crew menus

DCS's files give the VR menus of the AH-64D's George and the Mi-24P's Petrovich, and the F-14's LANTIRN panel, the type of
a helmet symbol (HELMET), in both eyes. The engine takes them as such after the tone map, and frame generation places them
as it places the symbols. The F-14's Jester menu is another type (COMMON) and stays in the image.

**0.7.8 to 0.8.1: a second menu that follows the eyes.** With Pimax native Quad Views DCS hands over four images, and
frame generation took both focus images for the finished picture of the whole left eye. The left eye's symbols therefore
went into the generated focus images as well, shrunk to the focus area, and moved with it. The IHADSS does not show this:
DCS draws it for the right eye alone. Mended by 0d9b5fc6 (every image gets the symbols of its own view); bundled Quad Views
and plain stereo never had it. Tests on WARP: the engine's "crew menu" cases (the IHADSS and a menu in one view, the menu
in the focus and beside it, Sharp HUD switched in flight), and frame generation's `test_hud_crew_menu`, which also shows the
second menu when the mend is left out.

DcsQvCull.log counts them: `helmet symbols and crew menus after the tone map: frames taken by view: left eye ...; runs
taken ..., seen but not taken ... (reasons)`. The line is missing while the aircraft draws none. A "left eye" count that
grows with a menu open says that DCS draws it for the left eye. "Seen but not taken" does not say how much stayed in the
image: a view in which no place is known counts on its scan frames only, and also when it shows nothing of the menu (a focus
image that looks elsewhere). A menu taken only in part counts as taken; its sign is "helmet windows cut to the capacity" in
the line before. A menu that opens stays in the image, at its own place, until a scan of the view has found it (up to
64 frames). No flight with a menu open has been read yet: [queue](MEASUREMENTS.md#q-new-fix-crew-menu-ghost).

## Real helmet evidence gate

The 0244 marker passed 72/72 on the rig. The marker key still selects the
marker. No aircraft has a verified fixed-element binding. Keep all real draws
in the scene. The IPD learner's T class includes cockpit-fixed records and
its B class does not identify a Lua cue. Never ship a list of resource keys
or use the record number as a cross-frame identity.

For a text-only recording use the 2X rig with a live OFXR cockpit mask
reader, Depth boost at scale 1, and HUD_MFD_after_DLSS enabled. Set these
engine options before launch. The mask heartbeat enables the CPU camera
capture. No marker, CostTiming or change to sparse learning is needed.

```ini
[Perception]
CockpitMaskExport=1
CockpitTrueIpd=1
CockpitTrueIpdOverlays=1
CockpitTrueIpdOverlayPath=cpu
SymbologyTraceViews=0
SymbologyTraceSegments=0
SymbologyTraceTone=0
SymbologyTraceEffects=0
SymbologyTrace=0
```

Once settled, change only SymbologyTrace to 30. After one learn frame the
next 30 frames record every HDR helmet replay, including frames skipped by
the IPD learner. Wait for the session to finish and the files to flush.
Set the key back to zero and let the rig reload it before retriggering.
Each `symtrace: helmet frame` log line reports render-thread microseconds
in the trace and observed upload scopes, including regular observer work.
The nested text time measures formatting and appending rows to memory.
The scopes exclude game draws, file writing, draw callbacks and hook setup.
Measure net frame time separately.

In the AH-64D, record a stationary baseline, yaw in both directions, pitch
and roll, then change page and target designation. Include a moving conformal
cue. Save the frame numbers, poses, page and matched eye images. A parked
yaw sweep alone cannot exercise attitude or every controller. Do timing
separately, without tracing. Read each sym_trace session directory separately.

```powershell
tools/rig/read-helmet-runs.ps1 -Session $session -ExpectedFrames 30 | Format-Table
tools/rig/read-helmet-runs.ps1 -Session $session -ExpectedFrames 30 -RequireComplete
tools/rig/test_helmet_runs.ps1
scripts/test-helmet-view.ps1
```

Keep the raw files. With ExpectedFrames, reject gaps, duplicate or missing
camera/pose rows and non-increasing display times. Omit for legacy files.
Each A row contains engine frame, view, gViewInv right/up/forward and position.
Each E row contains engine frame, submitted displayTime, view count, view,
orientation xyzw, eye position xyz and FOV left/right/up/down in radians.
Use matching view and frame only, with XR forward along negative Z.
H lines enumerate HDR type-2 RenderObject calls by view and draw sequence.
M lines are observed MVP uploads inside the aligned render call. W lines
give the matched world matrix's four xyz rows for that view and draw.
Since phase 13 the text burst also arms the existing overlay draw and
state observers during HDR. J closes H with view, draw, record alignment,
entry arm (0 unavailable, 1 intact, 2 repaired), exit arm (0/1), observed
D3D draw calls and observed eligible buffer uploads. Zero draws with intact
endpoints suggests an empty render. A transient loss inside the call is
still possible. Keep these records in C10. RequireComplete rejects any H
without one verified M/W pair or with known observer trouble. The first
command keeps partial evidence available for diagnosis. Legacy sessions
have no J and cannot distinguish empty calls from missed observations.
Never carry a transform across frames. For helmruns the runner reserves
at least 110 submissions per burst to cover the one-second polling gap
at 90 Hz. Verify actual overlap by QPC and keep real/generated labels.
The reader
checks the D run list and reports resource reuse, missing or ambiguous samples
and the span of the projected model origin. Spans include projection motion,
especially in the focus views. A constant origin cannot rule out animated
vertices, controller changes, clipping or a mixed batch. Zero or multiple
uploads are missing evidence. The reader cannot authorize diversion. Require
a binding from every record to the actual element, controllers and clip
chain before accepting any fixed classification. Verify independently with
labelled draws including a target crossing the reticle.

The offline colour reference in helmet_colour.h requires two independently
finished, registered images in sRGB and premultiplied linear blending.
An unchanged release is valid only for the same optical geometry, symbols,
clipping **and background under the strokes**. The marker has no DCS
tone-map dependency. Do not extend its hold
to a background-dependent colour solution. The R95 test compares the shared
second evaluation to an independent HDR input but keeps the bloom and
luminance textures fixed. It cannot certify independent bloom. Require
independent effect chains, including focus composition, for the live test.

## 0243 registration probe (rig only)

This is a geometry instrument. **No live helmet symbol leaves the DCS image.**
Use `DCSVR_HELMET_HOTKEY=marker` for the continuous white right-eye cross, or
`DCSVR_HELMET_HOTKEY=probe:119:3` for Ctrl+Alt+F8 with the 2X trial configuration
below. The latter cycles Off → Best → Off with marker → Off.
The marker is centred at (9/16, 7/16) of the submitted right projection and spans
1/32 of each axis including transparent padding. Size and placement follow the
source FOV, eye pose and projection-space-to-VIEW transform at source time.
Since 0244 a missed lookup or queued pose match can reuse the complete last
accepted quad in VIEW space. It stays tied to the same released image, space,
eye, field of view and stereo geometry. A fresh match takes over immediately.
There is no replay across mode switches or a suspension. With no valid prior
quad or no spare layer the game image remains intact. A rejected marker
submission disables the probe for the session. Restart to retry.

With `pose_drift=1` the bridge records exceptional cases only. Result 18 uses
a = source time and b = reason (1 gate busy, 2 inside runtime end, 3 setup,
4 locate error, 5 invalid pose). Result 19 uses a = submitted display time
and b = 1 for a held quad or 0 for no compatible hold after a failed match.
The source time in results 12/13 joins the two halves to result 18.
Never reuse the old world transform against a new head pose. The static
marker has one release. Changing symbols require an immutable release and
matching content and clipping. Leave uncertain draws in the scene.

1. Use the parked 45/90 rig sweep, marker only. Save a complete capture after
   warm-up with the panel hidden. Repeat in Native and 2X, with Quad Views off/on.
   Run `tools/rig/check-helmet-view.ps1 -Capture <cap-directory>` on each burst.
   Require every submission to have one right-only VIEW cross, stable image,
   valid pose and correct angular extent. This checks metadata, not visible placement.
2. Do **not** fly real symbols until the engine can identify fixed elements and
   guarantee recovery. Stock rigtap omits quad pixels. A future paired capture must
   save independent direct and reprojected binary coverage for each submission n,
   `direct-n.mask` and `layer-n.mask` (0/255 bytes, full right projection grid),
   and `registration-n.json` with displayTime, directSource, layerSource, releaseSeq
   and maximum projected displacement maxErrorPx from corresponding source texels.
   No fitted image shifts. Require `-Stage Registration` to pass on every burst,
   no changed mask pixel, no displacement above 0.5 px, and no left-eye leakage.
   Check the individual focus and periphery views against the direct render too.
   The rig cannot measure final runtime reprojection.

Offline checks are `scripts/test-helmet-view.ps1` after applying through 0244 and
`tools/rig/test_helmet_view.ps1`. Both write test products under artifacts.

## Flight

[Q83](MEASUREMENTS.md#q83) was amended **before any flight**. Requiring a double in 4 would discard the strongest evidence against 0230. A small computed residual tests internal consistency only. The runtime can apply a different warp, and the same sign assumption is used in the correction and its evaluation. Uniform doubling makes a centre test more discriminating than a capacity test. The changes separate those tests and avoid crediting B for tiny baseline errors.

Use the matching engine and OFXR builds. Keep the 12-17 profile, 90 Hz, a custom 45 fps cap and Quad Views. In the launched ofxr_bridge.ini keep cockpit_mask, hud_symbology and hud_helmet_head_lock on in [ofxr]. Set logging_enabled=1 and pose_drift=1 in [diagnostics]. Set the launch environment variable `DCSVR_HELMET_HOTKEY=119:3` for Ctrl+Alt+F8 if unused. Bind a separate frame generation mode key in the profile (0228). Confirm 2X and the actual cap after binding. Native may still be limited to 45. Record its actual rate. Both keys support the existing joystick format. Leave the helmet key unset outside the trial.

### Pilot card

1. Fly straight and level at 45 fps, 2X. Start in 1. Allow about three minutes.
2. Turn your head 30 degrees each way, one second across. Watch the centre, then the tape and columns.
3. Spend 12 seconds per number. Say single or double for centre and edges. Mention lag or shimmer.
4. Tap the helmet key for 2, then 4, then 5. Wait for the number to settle. Report any persistent n/a.
5. Expect flicker in 5. Can you still see a second copy, especially in the centre?
6. Tap to 3 only to judge doubled edges left in 2. Otherwise tap twice through to 1 without judging 3.
7. Return to 1 and repeat that round. Then use the separate frame generation key to reach Native.
8. Repeat the turns in Native. Expect no generated copy or mode-5 flicker. Report any double or uneven motion.

The rig's unattended flight uses the same modes but stands parked with rotors running: the Apache does not hold the air without a pilot. That is enough to check the submitted images. It is not the view in the headset, which stays with this card.

### Decision table

Score centre and edges separately. Read the four letters in **1, 2, 4, 5** order. S means one image, D means a spatial double. Flicker alone counts as S in 5. Use the middle column when 3 was skipped. The last two columns cover all 32 five-mode outcomes, including an unexpected result if 3 was tried at the centre. Apply the Native check below to every row.

| 1245 | Evidence and next step | 3 single | 3 double |
|---|---|---|---|
| SSSS | No reproduction. Keep defaults and retry a faster turn. | No A benefit | A introduces a fault. Reject A. |
| SSSD | Only omission doubles. Check partial subtraction and holds in 5. | Keep 1 | Reject A too. Inspect coverage. |
| SSDS | Both locks help. Keep 1, check timing on higher-drag pairs. | No A benefit | Reject A for regression. |
| SSDD | Both locks help but 5 retains a copy. Inspect residue and repeats. | Keep 1 | Reject A and inspect the seam. |
| SDSS | Pair timing alone makes it worse. Reject B and check real prediction. | A masks B's regression. Keep 1. | Reject B with or without A. |
| SDSD | B and omission expose a fault. Compare removal and cadence. | Check cuts in 2 and 5. Keep 1. | Reject B. Trace residue in 5. |
| SDDS | Only 0230 clears the normal generated image. Retain 1 and check B's sign. | Test whole coverage without B later. | Reject B. Keep 1. |
| SDDD | 0230 alone works. Retain it and check holds and uncovered pixels. | Investigate masking by A. | Reject B and inspect 5. |
| DSSS | Lock off clears the baseline. Challenge the warp premise before crediting B. | Compare 2 vs 4 for lag. | Reject A. Repeat 1 vs 4. |
| DSSD | Lock off and B clear it, yet omission doubles. Verify mode 5 and repeated reals. | Investigate 1 vs 4 first. | Reject A and check masking. |
| DSDS | B candidate. Apply the timing gate below. | No need for A here. | A regresses. Retain B candidate alone. |
| DSDD | B helps by eye despite a double without re-add. Audit repeat and residue before promotion. | Compare B against Native. | Reject A. Check both layers. |
| DDSS | Both corrections hurt. Prefer 4 for diagnosis and obtain independent warp evidence. | Check whether coverage explains 1 and 2. | Reject both locks pending sign check. |
| DDSD | Only 4 works. Recheck warp and omission separately. | Compare 3 with 4 for coverage. | Keep 4 as control. Inspect residue. |
| DDDS | Omission alone clears it. Investigate re-add timing, sign and class selection. | A candidate at edges. Check cuts. | Neither fix works. Trace re-add. |
| DDDD | A copy survives omission. Audit removal, repeat slots and Native. | A candidate at edges. Verify outside counts. | Both fixes fail. Isolate other image sources. |

* **Native double** means synthetic re-add cannot explain everything. Check repeated real frames, the headset/runtime and the original game image first. **Native single** localizes the difference to the generated cadence or its processing. If the real rate changes, repeat with a matched cap before attributing it to generation. No visible symbol, n/a, changed answers or a cadence break require repeating the affected sweep, keeping those observations and the repeat log.
* Whenever **1 doubles and 4 is single**, stop promotion and check actual headset motion versus submitted images using independent capture. At 60 degrees/s the nominal splits for 1, 2 and 4 are 0.04-0.21, near zero and 0.67 degrees. Reversing the effective correction gives about 1.1-1.3, 1.33 and 0.67 degrees. Even this reversed model predicts a double in 4. A single 4 challenges the reprojection premise or visibility threshold too. Do not reverse a quaternion on that evidence alone.
* **5** omits extracted class 2 on generated outputs only. Class 1, real frames and the standard window remain. A double here calls for checking unextracted pixels, altered emission after Quad Views processing, mismatched classes, holds and Native. It cannot by itself identify which. A hold can keep a previously rendered image. Flicker at half refresh is expected.

### Timing and coverage gates

Run `py -3 -I tools/rig/pose_drift.py <flight.log> --engine <DcsQvCull.log> --json`. Keep the complete log including switches. Use helmet.timing for B. Keep centres and edges separate. Judge stable sweeps on both rounds, excluding the first three seconds after a switch. Check the first confirmed synthetic within one second. A persistent n/a means the requested mode was unavailable. Never count the fallback as that mode.

For 1 and 2 require source-matched adjacent S/R pairs, both right layers, current-source re-add, applied rotation, relative prediction in 2, R minus S of 10-12 ms and uncorrected separation of 0.45-0.90 degrees. Report repeats separately. For each eligible pair compute the predicted split with the original 0230 lookup, even in mode 2. Require it on **both** layers to reach max(0.12 degrees, three times pooled p90 synthetic prediction error). Use the larger layer error per pair, comparing the original S forecast with the later S handoff locate. This is a conservative engineering threshold. At 60 degrees/s the floor is 2 ms or about 8 px, almost five times the 0.42 ms peak-to-peak timing variation in the first steady interval below. The measured term also covers changing pose predictions. Neither measures the compositor.

Require at least 100 above-threshold pairs per scored 1 and 2 sweep. If they are rare yet a double persists, predicted real drag is a poor explanation for that stretch. Keep B off, inspect 4, 5, repeats and Native, then seek independent capture. For B to pass, require DSDS at the centre both rounds, Native single, and at least halved p90 residual on each layer vs 1 on those pairs. The pilot cannot label individual pairs. The residual is a consistency check, never proof of the compositor's sign.

For A require 2 double and 3 single at the edges both times with a single centre, nonzero right-focus outside class-2 changes in 2 and zero cuts and outside changes in 3. Require all 16 strips observed per mode (strip_mask 65535) and positive class-2 samples. These are counts across different frames. Check the raw sampled frames and switches for transitions. A fixed-HUD regression, new lag, cadence loss or other artefact fails the affected change. Confirm hardware costs without diagnostics and check another runtime and binocular helmets before enabling a passing key. Otherwise leave it off.

## What the log establishes

Line references here use the supplied 0.7.7 snapshot in artifacts/ofxr-source. F is the supplied OFXR flight log, D is DcsQvCull.log. The OFXR settings at lines 4–18 enable deep pipeline, pipelined hold and adaptive cadence. Preference 2 alone does not establish a 2X pair.

* Both synthetic S and current R use the application's current projection pose T and FOV for its requested XrTime t. See src/layer/openxr_layer.cpp 9240–9290, 16926, 17390–17435 and 23071–23083. The layer cannot prove the time DCS actually sampled the pose. Deep mode queues S then R, allows three outstanding after enqueue and can be presenting the preceding pair at the next application end (16881–16896, 23360–23384, 23652–23673).
* The presenter substitutes its wait prediction for displayTime (14584–14611, 14809–14826, 15362–15373). A hold can resubmit an earlier safe real image at another time with its old pixels and pose (12475–12514, 13923, 14024–14043, 14253). There is no second helmet correction. A fresh rotational warp would add another 0.667 degrees per held refresh at 60 degrees/s. Runtime drops, warp, repeat policy and actual scanout are invisible here.
* For each interval below, discard incomplete boundary pairs. The 900 remaining presenter_submission records alternate c=2 then 1. Match the first S to the penultimate phase=B app_end_frame and advance one application per pair. This FIFO alignment agrees with the measured synthetic offset in result 10. It is an inference. Matching the nearest event instead shifts a pair by 22.2 ms. F650525, 650528, 650551, 650566, 650588 and 650603 illustrate it. For t=811765409971 ns the first apparent pair is −29.929/−18.822 ms. The next is −7.697/+3.422 ms, consistent with the measured −7.707 ms (c bit 0). That record is the last plan in a window, not a per-frame observation.

| F lines | median S−t / R−t, ms | predicted S / R displacement at 60 degrees/s | separation after ideal 0230 |
|---|---|---|---|
| 455334–472221 | −10.517 / +0.593 | +0.631° / −0.036° | 2.3 px |
| 647295–664111 | −7.587 / +3.528 | +0.455° / −0.212° | 13.8 px |

Positive follows the head turn. At 65 px/degree, mode 4 gives about 43 px separation. Mode 1 cancels only S if its prediction holds. B1 predicts zero split with both images lagging by R's displacement. B2 predicts zero split and zero lag, but requires clean removal and a rotated re-add on the current output of each affected layer, keeping history intact. It exposes the real image to filtering, subtraction errors and a second prediction error. Neither solves a missed refresh. Test B1 first.

For orientation Q at display, D = inverse(Q) times T maps the submitted ray into the eye. The shader does a backward lookup L, so the apparent ray is D times inverse(L) times the symbol ray. 0230 uses L = D_s. B1 uses L = inverse(D_r) times D_s, in that order. See include/xrfg/helmet_head_lock.hpp and src/d3d12/hud_symbology.hlsl 163–184, 217–249. The synthetic time still uses 0230's last-eight offset median or initial plan. Estimate R one presenter period later in the same prediction pass. Bad R keeps 0230. Translation is excluded for head-fixed directions.

F has magnitudes and timing only. There are no signed poses for a real-data sign check. Patch 0242 logs the requested mode in pose_drift 11, signed right-eye D_s and D_r at handoff with the confirmed mode in 12/13 (0 means unconfirmed or no trial), actual shader lookup in 14/15 and the counterfactual 0230 lookup in 16/17 (periphery/focus). Join by original t. Engine flags 24/26/27/28/56 identify modes 1-5 with diagnostics after the backup handshake. Each sample counts changed HDR pixels per observed run, so a pixel touched by two runs can count twice.

## Where a second copy can survive

Each right layer uses its own emission (views 1 and 3, src/d3d12/hud_symbology.cpp 183–198). Removal precedes synthesis, followed by class-specific re-add and restoration (d3d12_frame_synthesizer.cpp 10092–10099, 10501, 10555). Missing or refused inputs can keep scenery pixels or use the previous source (7449–7479). F562869–562876 shows 450 pairs and 900 rotated views. Counters cannot prove complete subtraction. D2710–2711 to D3655–3656 adds 5,099 cuts over 10,199 windowed views and zero overflows. A cut cannot explain a consistently doubled centre. Single-eye records retain the original camera. The model and glass are separate. No second symbol replay was found in native/dcsqvcull/src/cockpit_ipd.h 3442–3451, 3589–3594 or ovl_cpu.h 516–557.

The opaque focus already includes the blend (native/quadviews/dcsvr_twolayer_ps.hlsl 197–223, 227–276, flight Quad Views settings 56–87). The periphery does not simply add another centre reticle. At unit layer opacity the residual before clamping in linear colour is a(E′f−Ef) + (1−a)(E′p−Ef), where a is the focus weight and primes include filtering, gain and sampling. HudRemovePS subtracts Ef (191–198). An unchanged opaque centre leaves zero. A displaced unit periphery stroke on black at a=0.5 and Ef=0 leaves 0.5 linear, about 188/255 sRGB. A full-strength remainder is possible. No flight pixels quantify it. Matching the nonlinear sharpener, edge filter, band gain and temporal fade on clean and dirty inputs requires a separate Quad Views change. Do not apply a blanket gain.

## Cost against the standard path

* B adds one xrLocateViews per eligible helmet pair, no GPU dispatch or texture. A local optimized CPU loop with varying yaw measured a median extra 29 ns per lookup across seven million-iteration comparisons. The runtime call remains unmeasured.
* A keeps the existing dispatches and enlarges their bounds. A full 1952×1928 focus avoids stale learned bounds during gaze changes. The single wide eye shares a 2976×1952 atlas with three normal views. Compared with 2560×1024, three emission/class slots at 9 B/px add 86.07 MB, two scratch surfaces at 24 B/px add 66.28 MB. Allow 28.69 MB per resident private copy (default six slots), about 21.72 MB for two 4 B backups per affected slice before rounding, plus transient overlap during replacement. Backups keep their high-water mark until released (cockpit_mask.cpp 1292–1322, d3d12_frame_synthesizer.cpp 7078–7112). Binocular helmets can need both large slots.
* One extra 2,714,880-pixel region per run at an illustrative 84 B/px (snapshot 16, accumulation 33, class read 1, atlas copy 18, backup/restore 16) is 228 MB or 0.23 ms at an assumed effective 1 TB/s. This excludes shading, caches and additional runs. No new per-pixel CPU loop. Isolating Wanted, MakePack and WholeView for four views in an optimized loop gave a median +10.4 ns/frame over the standard selection (seven 500,000-frame runs, varying width, compact dimension fixture). Neither CPU microbenchmark measures driver or allocation time. Measure actual render-thread and GPU deltas with CostTiming, hardware R95 and the OFXR helmet benchmark plus a full-size A/B capture. WARP cannot price hardware.
* After the normal readback detects changed helmet texels, the bound trial preallocates the atlas and both full focus backups, including in mode 1. Only mode 3 uses larger windows. Unbound [ofxr] hud_helmet_whole and hud_helmet_pair_relative are independent, both default 0. No helmet means no upgrade or extra locate. The existing v1 records carry actual rectangles. OFXR_HelmetControlV2 verifies both ends and withholds whole extraction until the affected synthesizers have backups. Earlier versions keep standard behaviour. Failure to reserve either backup preserves the old pair. Failed atlas growth retains standard windows. A focus side over 4096 gets a window of 2048 instead of a whole one: always that large, around the symbols, whose place is kept as directions before the eye so that it holds when the gaze moves the view (`kWideCut`, `HelmetPlaced`). Mode 3 then falls back to pair timing and flashes n/a.
* Diagnostics rotate through four views, copying and scanning one sixteenth of the selected view per frame per run. At 1952 by 1928 that is at most 121 rows or 236,192 pixels. The snapshot takes 1.89 MB vs 30.1 MB. At 32 B/pixel for copy and two reads, peak traffic is 7.56 MB per run vs 120.43 MB for focus alone, about 7.6 microseconds at an assumed 1 TB/s before dispatch and atomics. Mean traffic per view is one full scan every 64 frames instead of 16. The scratch texture grows to the largest width and strip height encountered. Confirm real timing on hardware.
