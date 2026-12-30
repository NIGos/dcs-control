# OFXR layer: known limits

What the frame-generation layer (DCS Control's build of the OFXR Bridge fork, `native/ofxr/source`) is known not to do well. The
limits below were first measured in the bug-fix round of 2026-11-15/16 (0.6.6 and the 0.6.7 builds); later rows carry
their own dates. Each limit has its numbers and the file they come from.

State: `integ/0.8` (0a9bf2da), 2026-12-23, series 0001-0276 (0237 went in as 0247; the series and each patch's
keys are in [LEVERS.md](LEVERS.md)). Free cadence: OFXR 0219 (planner v2) flew LOCKED at 3X on 2026-12-11; with 0222 /
0223 it engages at 2X (2026-12-12), and the A/B against adaptive 2X is NOT RESOLVED: the scene had no headroom to gain
([MEASUREMENTS.md, OFXR 0219](MEASUREMENTS.md#r12-ofxr-0219-free-cadence), [Q6](MEASUREMENTS.md#q6)). The 0220 / 0221
pacing suite passed in the cand-r12d build on 2026-12-12 (OFXR 97 + 95 tests).

The evidence files are flight notes and logs in the developer's `artifacts\` folder. That folder is not in the
repository; the names are given so a number can be traced to its flight. Patch numbers are commits of
`native/ofxr/source`, listed in [native/ofxr/HISTORY.md](../native/ofxr/HISTORY.md).

Two things about the numbers. The series has no 0052: no file with that number was ever committed (0050, 0051 and
0053 arrived together); the patch it stood for was withdrawn before release and the number is not reused. And the
code that 0087 and 0088 add is tagged `DCS Control (0082)` in its comments (84 lines of 0087, 3 of 0088, and the
flight log's `result=7` comment): 0082 was the cursor work's number while it was a candidate. In this repository
0082 is the lead's scene change, so read "(0082)" beside cursor code as 0087. The tags stay as they are until the
layer is rebuilt for another reason.

Terms: *two layers* = foveated frame generation (a periphery and a focus layer per frame; built for 0.6.7, which was not released, and first shipped in 0.7; off by default);
*composed* or *twin* = the same flight with that option off; *buffer* = the Smoothness buffer (`deep_pipeline`).

## 1. Smooth mouse cursor (0087, 0088)

**1.1 The cursor is redrawn less often over bright cockpit areas, and less with two layers than composed.**
In the stretch flown low in the cockpit (`panel-48`), the cursor was redrawn in 237 of 450 synthetic pairs with two
layers (0.53) against 696 of 900 composed (0.77). The refusals are `score too low` (145 with two layers, 159
composed): the cursor is drawn soft and fat there and matches its template weakly. A refused frame shows the
interpolated cursor (a fainter, smeared cross), never a cross in a wrong place (0 found in either mode).
The captured part of that stretch was over the lower HUD glass. **A cursor over a panel or over the DED text has not
been captured in any flight.**
Evidence: `artifacts\foveated\notes-r4\cursor-flight-check.md`, second flight
(`cursor-speeds2_2x_1115-2347_on` / `_off`), section 3.

**1.2 A cross arm lying on a bright green line is drawn dark or washed out for one synthetic frame.**
Seen in 3 of 54 synthetic frames with two layers and 2 of 54 composed, per eye; 37 to 53 % of the arm's yellow is
gone in that frame. Both modes, so it is not a two-layer defect. The cursor is separated from the scene by how close
a pixel's colour is to the cursor's (0087); yellow on bright green fails that test. 0090 states it, and 1.1, in a
comment beside that test (`cursor_likeness`, `src/d3d12/frame_synthesis.hlsl`).
Evidence: the same file, second flight, section 2 and "Verdicts, second flight", point 2.

**1.3 Fast mouse motion was not flown.** The fastest stretch reached 10 to 11 focus pixels per frame (single steps
up to 19). 20 to 30 pixels per frame, a moving gaze and 3X were never captured.
Evidence: the same file, "What the captures cannot show" and "Verdicts, second flight", point 1.

Where the cursor crosses the focus border there is no visible step: the focus layer's alpha is 0 there, the cursor
shown is the periphery layer's, and the two halves differ by at most 5.7 composed pixels (under one periphery pixel).

## 2. Pimax native quad views at a fixed 2X, adaptive control off, buffer off: 0078 does not arm (0131 is off)

**Off by default (0133).** 0131's change runs only with `[ofxr] leader_lead_fixed=1`. The app writes `0`; the profile
field `frameGenLeaderLeadFixed` has no control. Off, this case behaves as in 0.7.2: the detector never arms here. It
stays off until a flight shows a gain.

0078 moves the release earlier when the first synthetic frame is handed to the runtime before it is written. At a
fixed 2X with adaptive control off and the buffer off a pair has no readiness fence, so nothing is observed, no record
410 is written and the release is not moved. 0083 stated this in comments (`latency_control.hpp`, `read_leader_lead`); 0131 rewrites them.
Under Auto the case is answered by cadence 3; with the bundled Quad Views it does not arise.

0131 gives the detector a fence of its own for this case (`GeneratedFrameEndInfo::leader_ready`, read by nothing else). It was flown as a candidate on the 0001..0089 tree, one flight per arm, F-16C, 150 s:

| | DCS fps (mean) | first synthetic's xrEndFrame p50 / p90 | Pimax "Missed" per second | records 410 / 411 |
|---|---|---|---|---|
| native quad views, 0.6.7 as packaged | 37.6 | 8.36 / 14.98 ms | 15.70 | 0 / 0 |
| native quad views, with the candidate | 39.7 | 5.51 / 11.85 ms | 11.12 | 1 / 227 |
| bundled Quad Views, with the candidate | 45.0 | 0.31 / 0.40 ms | 0.04 | 0 / 0 |

A gain, not a cure: the lead goes at once to its ceiling (one display period, 11.1 ms) and the output is still
written 6 to 10 ms after its hand-over, so about a third of the frames are lost instead of half. A real remedy needs
more than one period of lead. Not in 0.6.6 to 0.7.2. As 0131 (rebased on 0130; the candidate's `leader_block_*` reset is already in 0090) the whole suite passed on 2026-11-28 (two load-sensitive cadence tests outside its path needed one retry), with the new pacing tests `xrfg_layer_adaptive_off_leader_fixed_held` / `_free`. Flown once as 0131 on 2026-11-28 (native quad views, fixed 2X, buffer off, F-16C at dusk with Depth boost, 120 s): 410 once, 411 131 times, every raise taken back (lateness 15-17 ms against the one-period ceiling), 26.0 fps, Pimax "Missed" 39.7 per second: it arms, it does not hold the rate. Since then the readiness probe reads adaptive control once per frame, so its latency report and the lead's samples never mix. With no gain shown, 0133 (2026-11-29) puts 0131 behind `leader_lead_fixed`, off by default; `xrfg_layer_adaptive_off_leader_fixed_off` checks that without the key nothing arms on the held runtime.
Evidence: `artifacts\foveated\port\final\candidate-native-fixed-2x\README.md`;
`artifacts\foveated\notes-r4\four-points-progress.md`, section A2; flights `verify067\a2_native_old`,
`a2_native_new`, `a2_bundled_new`.

## 3. The 2X release offset guard counts the wait for the presenter (0081, 0084)

With the buffer on, the guard of 0081 measures the application's own time including its wait for the presenter's
capacity (7 to 9.5 ms a frame at 90 Hz). It therefore refuses every step that would raise the release offset while
the buffer paces the application (record 805, about once a second), and in steady flight the offset stays at 1.7 to
3.6 ms. No harm was seen from this.

Around the F10 map the offset does not stay there. As flown: the final 0.6.7 package reached 9.55 ms at the return
from the map (two layers) and was back at 3.41 ms 26 s later; the build of the round before it reached 9.15 to
9.76 ms composed. So with the buffer on, expect up to about 9.5 to 10 ms around a map visit and 3 to 4 ms again
within half a minute.

0084 as shipped is comments only: it states the limit at `ReleaseOffsetGuard` and
`read_release_offset_guard`.

The other form of 0084 (the guard's own time without that wait) was flown and dropped:

| Flight (composed profile, buffer on, mission with a map visit) | Release offset |
|---|---|
| 0.6.6 with the fix form (`flight20_066_user`) | 16 steps; 5.08 ms after 10 s; 10.6 ms during the map (1X); 4.37 ms back at 2X; 5.66 ms at the end and still rising |
| A/B, fix form (`flight17_ab_c1`) | 9 steps, 3.92 ms |
| A/B, 0081 as flown (`flight16_ab_0081`) | 3 steps, 2.27 ms |
| 0.6.6 final, comment form (`flight25_066def_user`) | 3 steps up to 3.20 ms, 805 x155 |

Both 0.6.6 flights held 45 fps with 0.2 % of frames late. The fix form let the offset climb back to the values 0081
was made to end, with no gain in any flight, so the guard stays as flown.
Evidence: `artifacts\overnight\2026-11-15\_registro.md`, entries 03:42 and 05:35;
OFXR 0084; commit 97bf2c6.

**Where the frame does not fit two refreshes by itself (0237, file 0247, 2026-12-15).** The guard left this regime alone, so the
offset was slept in every frame and bought nothing: a frame that misses its slots lands anywhere in the cycle. Flight
`20261215-1600` (F-4E ramp, fixed 2X, DLSS 5 off): 1.4-1.7 ms a frame, 38.2 fps, 35 % of the real images late; after the
guard happened to drop it, with the same own time, 40.4 fps and 23 %; later one step put 4.9 ms there and the rate fell to
33 fps for 3 s. 0237 (`release_offset_unfit=1`, off by default) keeps it but does not sleep it once eight of the last 64 releases were late with a frame over its
slots, and sleeps it again after 128 releases with at most two such (up to 1024 when it closes again soon). Where 2X
holds nothing changes: in the replay of 159 flight logs one of 38586 blocks of 64 holding releases was touched. Near the
limit, where fewer frames are then late, the model has the real image up to 3 ms older at the mean (it waits for its
slot). Gain in flight: not measured; its one flight (`20261216-1055`) was INVALID by pairs refused as busy, not by the
lever, [queued](MEASUREMENTS.md#q-new-dev-fg-wait).

## 4. Review findings kept as designed

From the review of 0077..0081 (`artifacts\overnight\2026-11-15\ofxr-review-0077-0081.md`); the decisions are in
`artifacts\foveated\notes-r4\bugfix-round-progress.md` (C4, C5).

**Finding 4: the hold after missed slots at cadence 2 never lapses by itself.** It ends on the application's work
changing, a scene change, a start or a stop. That is 0079's stated and flown rule, and the unit tests assert it. A
lapse would be a change of policy on the path flown for issue #23, which only a flight can judge. The sequence that
would justify it has not been produced: `adaptive_switch result=16` followed by `presenter_transition result=802` and
missed slots at 2.

**Findings 6 and 8, what 0090 changed.** At a presenter start the run of late first synthetics (`leader_late_streak`)
and the hand-over still to be judged (`leader_block_pending / written / call`) start over, beside the state that
already did; the table of private swapchain images kept for the log (`g_private_image_log`, 128 entries for the
process) is emptied when a session is destroyed. None of the three is shown by an offline test (state inside the
layer; the fake runtime hands out the same handles again): the whole suite passes with them. Left as it was from
finding 6: the application's completion samples keep filling while 0078's lead is in force.
**Finding 5: `release_rephase_anchor` stays set across a surplus hold.** After a re-phase the estimate of the time
told to the application can be one period off until the count starts over at a presenter start. By the review's own
account this restarts nothing by itself; it was not reproduced, and no rig observes that estimate.
**Audit 2026-12-12 F9: the adaptive 2X/3X sample ring is shorter than its longest window.** `kWorkSamples` is 512
(`latency_control.hpp`), about 17 s of application frames at 3X/90 Hz, while the back-off after flaps doubles the
down-shift window to 24 and 48 s. `stats()` sees only the newest 512 samples; the time gate still holds the level for
the whole window, so 17 clean seconds at its end are enough to go down. Kept: it only matters without adaptive cadence
(Auto with Only when needed off), and a ring sized to 48 s at 1X (over 4000 samples) would be sorted for its p90 every
decision.
**Audit 2026-12-12 F5: the learned 3X exit can meet the entry threshold.** With `cadence_3x_exit` (balanced and rate
only), load that grows during the settle after a move to 3 is learned as excess up to the 4 ms cap, and the exit
limit can reach `up_fraction`. A fixed gap under `up_fraction` was tried and refused: it keeps the 16:50 replay of
2026-11-23 at 3 for good (`cadence_3x_exit_tests` (b)), where the return to 2 is right. Left open until a replay
shows the 2 <-> 3 cycle.

## 5. Two layers cost more than composed when the focus area is very large

With a focus swapchain of 4556x2700 per eye (heavy profile, buffer on, Auto, running at cadence 3):

| | Two layers (`flight14_load_fov`) | Composed (`flight15_load_off`) |
|---|---|---|
| synthesis of a pair on the GPU | 11.2 to 11.5 ms (p95 12.2 to 13.3) | 7.8 ms (p95 8.3 to 8.5) |
| median margin before the first synthetic's slot | 4.8 ms | 8.2 ms |
| record 406 (a pair finished after its slot) | 225 | 22 |

The focus layer alone takes 9.6 to 10.6 ms at that size. With a focus of 3580x3536 at a fixed 2X two layers were
still the cheaper (5.48 / 6.07 ms against 7.07 / 10.41, p50 / p95); the size at which the two are equal was not
measured.
Evidence: `artifacts\foveated\notes-r4\startup-warm-and-overload.md`, point 6 and its section;
`artifacts\overnight\2026-11-15\foveated.md`.

## 6. `[ofxr]` keys that are never written, or always written the same

The app writes `ofxr_bridge.ini` (`ConfigurationWriters.cs`); the layer reads it (`implicit_layer.cpp`). Every key
the app writes is read, and no reader is left for a removed key.

**Read by the layer, never written by the app.** The default always applies. They are kept as kill switches (one
line each, and the off arm is what the `*_off` tests run) unless marked otherwise.

| Key | Patch | Default | What it is |
|---|---|---|---|
| `adaptive_probe` | 0007 | 1 | kill switch |
| `own_binding_queue` | 0007 | 1 | kill switch |
| `display_time_correction` | 0003 | 1 | kill switch |
| `lazy_runtime_swapchains` | 0008 | 1 | kill switch |
| `history_in_place` | 0008 | 1 | kill switch |
| `lazy_synthetic_slot` | 0034 | 1 | kill switch |
| `leader_lead` | 0078 | 1 | kill switch |
| `cadence_accountable` | 0079, 0241 | 1 | kill switch; since 0241 also with the Smoothness buffer on while another program's panel is on every frame |
| `release_offset_guard` | 0081 | 1 | kill switch |
| `release_offset_unfit` | 0237 (file 0247) | 0 if absent | The app writes 1 with frame generation. Live: with 1, at 2X the release offset is not slept, and takes no step, while DCS does not make 45 frames a second even without it (section 3). Records `presenter_transition` 806 (no longer slept) and 807 (slept again), `live_settings` 237. Off with `release_offset_guard=0`. Not flown to a verdict |
| `triple_depth_keep` | 0257 | 0 if absent | The app writes 1 when its option is on (off by default). Live: with 1, in fixed 3X with `deep_pipeline=1` off SteamVR, a release that came late does not cost the depth a slot for good. Records `presenter_transition` 808 (slots owed, at most one a second), `live_settings` 1257. Nothing in 2X or under adaptive cadence. Not flown |
| `compositor_pacing` | 0292 | 0 if absent | The app writes 1 with frame generation on the SteamVR headset route only. SteamVR runtimes, read once per session: with 1, a real frame is handed over 1 ms after the compositor's own start (`m_flCompositorRenderStartMs`, the middle one of the last fifteen), 1.5 to 3 ms before the refresh, so the usual 3 ms stays where the compositor starts 4 ms or more before it; and a hand-over a whole refresh early is moved back in one step instead of a quarter per frame, at most once in twelve real frames until one is back. Records `presenter_vsync_lock` 917 (a the new margin, b the old, ns) and 918 (a the error, b the step, ns). Not flown |
| `presenter_priority` | 0262 | 0 | off until flown, live: priority of the presenter thread, 0 as created (normal), 1 above normal, 2 highest. Never time-critical. The thread waits on timers and events and does not spin. Records `live_settings` 262, `presenter_transition` 961 (a the key, b the priority in force, c the error) |
| (no key) refused frames | 0263, 0265 | built in | a real or generated frame the runtime refuses for its contents (layer invalid, too many layers, bad rectangle, bad pose) is dropped instead of ending the presenter and the session; a refused repeat drops the kept frame. 120 in a row end it as before; since 0265 a slot sent without a layer in between does not start that count over. Records `presenter_transition` 962 (a in a row, b 0 repeat, 1 real, 2 first generated, 3 other generated, c the error without its sign) |
| (no key) generated images in RENDER_TARGET | 0266 | built in | on every adapter but NVIDIA's: under a synthesis queue the layer's private images rest in COMMON and are now moved to RENDER_TARGET for the draws and back; before, they were drawn in COMMON, which D3D12 does not allow. NVIDIA, and an adapter that cannot be told, as before (there the pair cost about a third of the frame rate). The cost on AMD is not measured |
| (no key) FidelityFX seed | 0267 | built in | a frame at 1X runs the FidelityFX flow once instead of six times while captures follow each other; six times for a new context and after a break (a missed capture, a cleared continuity, a pause of more than 250 ms), as the engine gives no flow for its first six frames. The GPU time won is not measured |
| (no key) flow rebuilt live | 0269, 0288 | built in | after a live change of the flow settings each swapchain's synthesizer gets the smooth cursor and the visibility masks back at once; before, both were gone until the session ended (the masks until the runtime changed one). Record `visibility_mask` 4 (masks given: a swapchain, b version). Since 0288 the rebuilt one goes on with the old fences and values: before, a frame still queued when the rebuild ended made the runtime's queue wait for a value minutes ahead, and the picture stood still for good. That takes a runtime that holds the presenter over the whole rebuild (offline test only) |
| (no key) swapchain made in flight | 0289 | built in | a colour swapchain the application makes while generation runs no longer pauses it for a second (an overlay's or a panel's is never generated from; a replaced projection swapchain is armed by the first frame that names it). `continuity_reset` result=1 is gone. Giving one back costs one prime, as before |
| (no key) one stalled frame at 2X | - | built in | the Smoothness buffer's hold shows a real frame again. When the runtime keeps that frame for more than 50 ms, the application's frame passes through (0063; `slow_step` result=6 with c=2). The next frame then starts again alone, and the one after it has its pair. Before, it paired across the gap: the pair was refused (`synthesis_pair` below 0) and generation paused for a second (`continuity_reset` result=8), 3 times in 14 flight logs. Not seen in flight since: none of the 10 waits of two flights ran out |
| (no key) period told at fixed 2X and 3X | 0290 | built in | a multiple of the period the presenter paces on, as under adaptive cadence, instead of the runtime's value for that frame, which SteamVR and Virtual Desktop double on the wait after a missed slot. A lowered refresh rate is told once it held for 90 waits (`presenter_transition` 409, 0063), a higher one at once; with generation off DCS gets the runtime's own value. No change on Pimax, whose period is constant (one value in each of 572 flight logs) |
| (no key) refresh rate changed while running | - | built in | a period more than 5% off the one before, either way. The display time correction (`display_time_correction`) keeps its number of periods, now of the new rate, and measures again; before, it kept the old rate's nanoseconds and stayed up to half a period off (90 to 72 Hz, three periods deep: 5.6 ms). Adaptive cadence's told time starts over, now also when the rate goes up. Record `display_time_correction` 0 |
| (no key) 3X Smoothness buffer grows | 0009 | built in | the tenth late first generated frame of a window of 30 takes the next slot, not the window's end: a load that needs three more slots gets them in 1 s instead of 3 at 90 Hz (offline). Three late in two windows running still take one, and slots are given back as before |
| (no key) DCS motion vectors held off | 0036, 0272 | built in | when over a fifth of the pixels of 32 pairs fell back from DCS's motion vectors to the flow, the next 96 pairs take the flow alone, for the whole image. Unchanged by 0272, which makes it visible: `cockpit_mask` 27 as a hold begins (a pixels along their vectors, b back to the flow, c pairs held in bits 0-15, pairs judged in 16-31, the share in permille in 32-47); `cockpit_mask` 12 still counts the pairs held every 10 s. For GitHub #79 |
| `pipelined_deep_hold_panels` | 0291 | 1 | kill switch, read once per session, with `pipelined_deep_hold=1` only: the Smoothness buffer's hold (406), the deadlines at 1X and 2X (407, 412) and 3X's held slots re-present a real frame that carries quad or cylinder layers too. A panel then shows its newest released image, one frame newer than the world at most, as frames of the queue already did; the runtime's queue waits for that image's own GPU work, and on the D3D11 bridge a panel the application has hidden is still copied at its release while the presenter holds a frame with it. Destroying the panel's swapchain or space drops the kept frame first. Not with passthrough, cube or equirect layers. A runtime that refuses such a repeat: one record (962 b=0), none with panels again in that session. Not flown |
| `flow_input_fill` | 0260 | 0 if absent | The app writes 1 with NVIDIA. Live, NVIDIA flow: `fg_quality` bit 64, where the previous frame, turned into the current camera, has no pixel, the flow engine gets the current frame's instead of black. Real frames unchanged |
| `flow_input_srgb` | 0261 | 0 if absent | The app writes 1 with FidelityFX. Live, FidelityFX flow on sRGB swapchains: `fg_quality` bit 128, the engine gets the encoded bytes it is told it gets, not linear light. The first pair after a live change compares the two encodings: one generated frame. Real frames unchanged |
| `steady_2x_deadline` | 0138 | 1 | kill switch: a steady 2X slot with nothing queued 3/4 of a period after its wait re-presents the last real frame (412). Flown: its 412 transition appears in every FG start, and in the 2026-12-11 start-up stall dumps as a victim of the lock, not its trigger ([MEASUREMENTS.md](MEASUREMENTS.md#r12-startup-stall)) |
| `cadence_3x_exit` | 0098, 0102 | 1 | kill switch: adaptive cadence leaves 3X on the work it would cost at 2X (the learned 2X-to-3X excess is taken off before the 0.85-of-two-periods rule; 0.90 until measured). Balanced and Prefer refresh only. Made for the flight of 2026-11-23 (95 % of the mission at 3X). `0` keeps the older rule |
| `hud_helmet_head_lock` | 0230 | 1 | kill switch (GitHub #64): with `hud_symbology=1`, a generated frame's helmet symbols (class 2) are re-added to cancel the predicted reprojection of the synthetic alone (the eyes' orientation located at that time; the time is the real frame's plus the offset the runtime showed synthetics planned as many refreshes before their real frame at, median of the last 8, so a 2X/3X switch or a late-skip frame reads the right slot; before 3 samples the plan, refreshes of the presenter's period). The history starts over after a stall (200 ms), a refresh rate change, a session state change or a recentre. A 3X frame whose second synthetic gets no pose keeps the first's. `0`: at the same pixel, as in 0.7.5, and no new record. Not under free cadence's slots. Records (key on only): `cockpit_mask` result=26 (views head-locked, mean and largest correction), `pose_drift` result=10 (frames planned, not frames paired; offsets used, frames posed in part, restarts) |
| `cockpit_head_mesh` | 0282 | 1 | Live, both backends, with `cockpit_depth=1`: `fg_quality` bit 256. Cockpit geometry nearer than 0.12 m in both real frames at the same tangent of the eye (the AH-64D's monocle rim) moves with the head; in a generated frame it is taken from the current frame alone, at the helmet symbols' place, and what it leaves free from the frame that shows it. Without such geometry no pass is drawn and no byte changes. With it the view is drawn in tiles of 4 x 4 mask cells, without those where the pass is sure to keep no pixel: the image of a pass over the whole view, for less GPU time ([measured](MEASUREMENTS.md#head-mesh-tiles)). Flight log: `cockpit_mask` result=28 ([IHADSS](IHADSS.md#the-monocle-rim-0282)). From 0276 to 0282 any live change (a flow or quality key, Native on or off) set all quality keys to 0 for the rest of the session and shifted other options for whatever was built later; 0283 mends it |
| `hud_helmet_pair_relative` | 0242 | 0 if absent | The app writes 1 for Best (default) and Faster. With head lock and a detected helmet, use the predicted real eye as the reference for the generated eye at 2×, and since 0274 at 3× with the head's measured turn. At 2× a bad real pose keeps 0230, and so does missing engine support at either. Off omits both keys. [Choices and telemetry](IHADSS.md) |
| (no key) helmet symbols at 3× | 0274 | built in | with `hud_helmet_pair_relative=1`: both synthetics of a 3× pair (or a late-skip frame's one) against the one real frame that follows them. The turn between the images is the head's rate, measured from the poses located at successive frames, because Pimax's runtime answers xrLocateViews with nearly the same pose for both display times; a runtime that predicts is used as it answers. One xrLocateViews more per 3× pair with a helmet in view. Rest after a change of head speed: [IHADSS](IHADSS.md#three-times-0274) |
| `hud_helmet_head_turn_2x` | 0274 | 1 if absent | the measured turn at 2× too, from 15°/s of head speed on, in place of 0242's second locate. Not written by the app |
| `hud_helmet_whole` | 0242 | 0 if absent | The app writes 1 for Best and 0 for Faster. Grow the emission atlas on demand for each helmet focus view. Standard windows until the V2 handshake and optional backup pair are ready or on failure. The developer binding DCSVR_HELMET_HOTKEY prewarms both ends. Mode 5 suppresses class-2 re-add on synthetics only. [Choices](IHADSS.md) |
| `DCSVR_HELMET_HOTKEY` (environment) | 0242–0245 | unset | Developer bindings cycle 1 Off, 2 Faster, 4 Lock off, 5 No generated symbols, 3 Best. Unconfirmed modes show n/a. [Rig probe](IHADSS.md#0243-registration-probe-rig-only). `marker` appends a right-eye VIEW test cross. `probe:` before a binding selects the three-position diagnostic cycle. Needs an available composition layer. No real symbol diversion. |
| `foveated_single_layer` | 0099, 0101, 0103 | 1 | kill switch, live: with foveated frame generation the presenter composes the periphery and focus layers into one opaque image per eye before the runtime sees them (removes Pimax's red line at the focus border and the right-eye focus flicker of the 2026-11-22/23 flights). A refused composition sends that frame as two layers; only a failure that cannot be undone latches it off. Nothing without `foveated_layers=1` |
| `foveated_single_layer_scale` | 0099, 0287 | 100 | the composed image's size in percent of the runtime's recommended view size, the larger eye's if they differ (25-200, at most what the runtime takes; other values give 100), read at start. The app writes the size of **Picture for the headset** when it is not 100% |
| `private_ring_textures` | 0258, 0270 | 0 if absent | The app writes 1 with foveated frame generation. VRAM lever, read per session: under `foveated_single_layer=1` on D3D12, a private ring slot (current and generated images, both layers) is one texture of the layer's instead of a runtime swapchain of three images: computed about 310 MB less. The runtime swapchain each slot is described from stays beside it for frames that are not composed (a copy, `foveated_mode` 8) and goes back after 3 s unused (10); until then the peak is one image per slot higher than without the key. No ring exists at Native unless frames were generated before, so nothing changes there. A copy that fails (9) shows the last frame again. A second generated slot whose texture cannot be made (3X, video memory full) is given back and tried again after 5 s, doubling up to 60 s, with 2X meanwhile (0270, `synthetic_slot` 5); before, 3X was off for the session. With `cold_busy_wait_us` / `prime_busy_wait_us` the wait is for the work slots and, since 0264, for the last read of a copying history's slot the frame reads from (see `busy_wait_us`); a texture is never refused for its destination |
| `busy_wait_us` | 0145, 0217, 0264 | 0 | pacing diagnostic, live, off: a pair the synthesizer refuses as busy waits on one fence up to this bound (0-2000 us, one budget per frame) instead of passing the frame through. With any of the three wait keys, 0264 also waits when the frame is refused because the last read of the history slot it reads from is still on the GPU (`synthesis_busy` check 5, on that read's own fence, same bound). Only a history that copies refuses for that (a D3D12 application's, or where DCS's texture cannot be read in place); one read in place, the usual case with DCS, orders the two reads on the GPU and only counts them (`synthesis_busy` 4). With all three at 0 nothing more is asked and the record says check 0. 0264: offline tests only. Offline PASS; rig A/B 2026-12-06, before 0264, saw 0 busy events (no verdict) |
| `prime_busy_wait_us` | 0255, 0256, 0264 | 0 if absent | The app writes 10000 with frame generation. Pacing diagnostic, live: a prime (adaptive cadence's 1X frame, or the first after a reset) refused as busy waits on that fence up to this bound (0-10000 us, one budget per frame). `synthesis_busy` flag 8 says it is a prime. The history slot's last read (0264) as at `busy_wait_us`. |
| `cold_busy_wait_us` | 0256, 0264 | 0 if absent | The app writes 10000 with frame generation. Stall fix, live: while a swapchain of the frame has no runtime swapchain (given back after `lazy_runtime_reclaim_ms`), a refused frame, prime or pair, waits up to this bound (0-10000 us) before it is passed through; the pass-through would have the runtime swapchain made again, about 190 ms. When both bounds apply the longer one counts. `synthesis_busy` flag 16. The history slot's last read (0264) as at `busy_wait_us`. |
| `reset_prime_private` | 0146 | 0 | pacing diagnostic, live, off: a frame refused as busy is primed on the private swapchains, so no lazy runtime swapchain is made again inside DCS's xrEndFrame. Same state as `busy_wait_us`. Not asked while the foveated single layer composes from ring textures (`private_ring_textures=1`, as the app sets it): there a refused frame is always primed, as DCS's own two layers beside composed frames flicker (GitHub #100), and the prime waits up to `prime_busy_wait_us` |
| `dev_submission_trace` | 0093, 0216 | 0 | developer trace: one line per runtime xrEndFrame in a ring file next to the layer (foveated flicker hunt, `tools\runtime-probe`). Also on with a file `ofxr_submission_trace.flag` next to the layer; the live watcher reads both every 250 ms |
| `cockpit_parallax_limit` | 0034 | built in | tuning value, never exposed |
| `late_frame_skip` | 0006 (off since 0009) | 0 | unshipped experiment: the late-skip path is permanently off, kept alive by its tests |
| `foveated_uncovered_alpha` | 0080 | 0 | unshipped experiment |
| `foveated_uncovered_exact` | 0080 | 0 | unshipped experiment |
| `[diagnostics] hud_capture` | 0053 | 0 | developer capture |
| `[diagnostics] join_probe` | 0150 | 0 | developer diagnostic: the JoinProbe (records 913, 914, 916); also on with `frame_records=1` |
| `[diagnostics] stall_note` | 0284 | 1 | the stall note (GitHub #86), with logging only: a DCS frame over 1.5 times the median of the 21 before it and over 5 ms more; at most four sampled a second and 4000 lines a session; 0.6 us a frame |
| `[diagnostics] copy_timers` | 0156 | 0 | developer diagnostic: GPU timestamps around every OFXR copy (bridge, history, current, repeat, prime, HUD clean copy, backups and restore, cockpit mask copy queue), one `copy_gpu` record per application frame and kind (`result` kind, `dur_us` GPU us, `a` copies, `b` bytes, `c` frame + untimed copies << 40); parser `tools\rig\copy_gpu.py`. Off: one relaxed load per frame, no query heap |
| `[diagnostics] pose_drift` | 0224 | 0 | developer diagnostic (GitHub #64): before every runtime xrEndFrame the layer makes, xrLocateViews for the first projection layer's first view at that image's display time, and the angle to the pose submitted with it, by place in the pair (0 real, 1 first synthetic, 2 second synthetic, 3 repeat), with the head's angular speed and the expected angle (speed x \|rendered - shown display time\|). Per 10 s of display time `pose_drift` records: result=0-3 per place (mean, p90, max, expected in micro-degrees, mean offset in us), result=8 head speed (mean, p90, max in milli-degrees/s, failed locates), result=9 once per session; result=20 (0274, with `hud_helmet_pair_relative`, written with logging on also without this key) per 10 s where the helmet pairs' real pose came from: a = the runtime \| the measured turn << 24, b = none (0230), c = the share of the head's turn the runtime's answers held, 1/1000; parser `tools\rig\pose_drift.py` (with the pre-registered rule, Retest queue Q42; the file header says Q40, its number before the merge). Changes nothing submitted. Off: one relaxed load per submission, no xrLocateViews. On: one xrLocateViews per submission inside the runtime entry gate (counted in runtime_entry_section) |
| `[diagnostics] vram_registry`, `vram_registry_interval_s` | 0180 | 0 / 10 | developer diagnostic: every runtime swapchain counted by category (composite, rings current/synthetic, lazy runtime, app) with its images' bytes and the process usage delta around the runtime's call; synthesizer, cockpit consumer, bridge textures and composer bracketed; a summary per category every interval (`vram_status` result=20-25; since 0213 also result=21 for each swapchain a destroyed session still had); parser `tools\rig\vram_registry.py`. Off: no wrapper, one relaxed load per creation |
| `lazy_runtime_evict_ms` | 0180 | 0 | VRAM lever, off until a live A/B: an unused lazy runtime swapchain is Evicted after this many ms (100-600000) instead of given back, made resident again (EnqueueMakeResident + fence) before use; `d3d11_bridge` result=16/17/18; a failure turns it off for the session, and since 0213 is logged once and the runtime swapchain is given back and made again (before, every frame retried it with a 2 s wait) |
| `residency_priority` | 0180 | 0 | VRAM protection, off: high residency priority on the composed swapchain and private ring images (`vram_status` result=25); frees nothing |
| `free_cadence` | 0160 | 0 | pacing option, off until flown: under adaptive cadence the application is not held to its frame's cadence; each frame gets the refreshes until its successor can be ready (`xrfg/free_cadence.hpp`). Falls back to adaptive cadence's hold after 10 presenter slips within 2 s, for 30 s; since 0212 only slips while it is engaged count, and a restart forgets them (they used to make it fall back about 0.1 s after engaging). Nothing without `adaptive_cadence=1`; adaptive_switch result=40. Since 0220 live: the watcher reads the key while the game runs and the wait thread switches at its next xrWaitFrame (the planner starts over); adaptive_switch result=43 per switch (a new mode, b old, bit 0 free cadence / bit 1 slots, c the raw QPC), result=44 for a request that cannot be taken (`adaptive_cadence=0` at the start), live_settings result=147 when the watcher reads a change. Verdicts: as built (0160 + 0210) KILL 2026-12-10 by the lead limit (+24.8 ms p50 over +15); planner v2 (0219) LOCKED at 3X 2026-12-11, fix 0222 on `fix/ofxr-0219-lock` (merged into r12 2026-12-11; engage NOT RESOLVED 12-11 20:20, 37.3 fps, 2-3 alternation); 0223 on `fix/ofxr-free-cadence-trim`: a planned frame takes two periods at the least (`min_frames` 2: its frames of 1 made the repeat bursts that pinned the trim), not flown ([MEASUREMENTS.md](MEASUREMENTS.md#free-cadence-slots-a2-as-built)) |
| `max_extra_latency_ms` | 0160 | 0 | free cadence's latency cap (0 none, at most 200): a frame told a display time more than this past what adaptive cadence would tell it gets adaptive cadence's level and hold |
| `free_cadence_synthesis_us` | 0160 | 1000 | free cadence's GPU-queue guard: one synthetic's GPU time in us (0 none, at most 5000) |
| `free_cadence_slots` | 0210 | 0 | pacing option, off until flown: under free cadence, each pair's slots placed on one smooth content line (`xrfg/free_slots.hpp`), the real frame's slot a synthetic where it is not the real frame; a free frame's release is its own xrWaitFrame return (0210, ex 0211). Records 41 a=2/a=3 (per window of at most a second, `dur_us` its span) and 42. Nothing without `free_cadence=1`. Live since 0220 together with `free_cadence` (the tuning keys below are read at each switch into the mode) |
| `free_cadence_slots_eps_us`, `free_cadence_slots_cap_us`, `free_cadence_slots_tail_us` | 0210 | 1000 / 10000 / 3000 | the slots' tuning: a slot within eps of the real frame shows it (0-5000); the band's top at most cap above its bottom (0 none, at most 50000); the tail (0-20000) |
| `frame_contract` | 0190 | 0 | developer measurement: reads the engine module's frame contract (`Local\DcsVrFrameContract_v1`, needs `[Contract] Enable=1` in DcsQvCull.ini; revision 2 adds DCS's raw model time per frame, which this reader ignores), tags each frame with DCS's content time and logs the display vs content step once a second (adaptive_switch result 41); changes nothing shown. Since 0215 a run of tagged frames ends at an untagged one, and pose and begin content times are not compared |
| `vulkan_bridge`, `control_event`, `frame_generation` | upstream | 1 / empty / - | upstream's own |

**Written by the app with one constant value.**

| Key | Patch | Written | What it is |
|---|---|---|---|
| `motion_vectors` | upstream | `off` | constant |
| `cockpit_mask` | 0031 | `1` | constant (costs nothing without the engine module) |
| `cockpit_depth` | 0035 | `1` | constant |
| `[diagnostics] flush_each_event` | upstream | `0` | constant |
| `parallel_eye_synthesis` | 0038 | `0` | app option *Generate both eyes in parallel*, Developer options only since 0.7.5 (writes `1`). Flown 2026-12: the two eyes' syntheses never overlapped on the GPU (0 of 11,120 pairs; one optical-flow engine) and a pair cost 0.09-0.29 ms more at the same 2X/3X; off |
| `flow_fence_per_eye` | 0276 | 0 if absent | The app writes 1 with foveated frame generation: with both eyes in one image (foveated frame generation, NVIDIA) each eye's optical flow signals a fence of its own, so the second eye's flow does not wait for the first; the composition waits for both. Read once per session. Bench `STEREO_LAYERS`: equal bytes at 2X and 3X on an RTX 5090 (2026-12-23). First flight [OPEN](MEASUREMENTS.md#r1222-j1) |
| `foveated_periphery_flow_scale` | 0080 | `100` | the reader accepts 50, 75 and 100; only 100 is written |

**Written from a profile field that has no control in the app:** `pipelined_deep_hold`, `diag_vram`,
`leader_lead_fixed` (0133, written `0`; see section 2),
`sharp_composition` (0141, written `0`; `1` only with the profile field and foveated frame generation: a clamped
Catmull-Rom read of the frames in the compositions, followed live by OFXR; off until flown).

**Not independent:** `foveated_layers`, `foveated_uncovered_fill`, `warm_private_images` and
`lazy_runtime_reclaim_ms` all follow the one foveated switch; `cursor_follow_mouse` always equals `smooth_cursor`.

Related, and not reachable in DCS: with `warm_private_images=1` (written whenever foveated frame generation is on)
the warm-up counts an image per view before the layer's other views are known usable. DCS uses array swapchains, so
the second view finds its swapchain already handled.

## 7. The generated-frame mode in flight (0140, 0157, 0228; GitHub #68)

Which `[ofxr]` keys the layer takes while DCS runs, for the frame-generation mode, and what the app writes live
(`LiveSettings.cs`, `ControlService.ApplyLive`). Read from `apply_live_frame_multiplier` and the session's start in
`src/layer/openxr_layer.cpp` with the series applied.

**Live.** `triple_frame_gen` and `adaptive_frame_gen`: the quarter-second poll of `apply_live_frame_multiplier` takes
them from the live watcher's reading (0157; before 0157 from its own read of the file, with 0140 a read that finds no
`[ofxr]` section changes nothing). `adaptive_frame_gen` 1 to 0 stops adaptive control and adaptive cadence (adaptive_switch
result=5, then result=13 with b=0) and switches to `triple_frame_gen`'s 2X or 3X (a manual switch, result=4 when the
multiplier changes); 0 to 1 starts the adaptive controller at the current multiplier, and adaptive cadence again only if
the session started with it (`cadence_configured`). With adaptive control on and cadence configured, `triple_frame_gen`
is only taken. The app writes both keys live with NVIDIA frame generation when the installed layer has 0157 (its
`OFXR_FrameMultiplierPollV1` export) and the session can switch.

**Not live.** The poll returns at once unless the session is `triple_switchable`: a D3D12 binding (the D3D11 bridge's
included) with the two-slot synthetic ring, which the start reserves only with `adaptive_frame_gen=1`, at 3X or with
`deep_pipeline=1` (the Smoothness buffer). A session started at a fixed 2X without the buffer holds its multiplier; so
does one whose deep pipeline fell back (`deep_pipeline_fallback`). `enabled` (Method on or off), `adaptive_cadence`
(Only when needed) and `cadence_preference` (Stop generating) are read at the session's start. `free_cadence` is the
watcher's (0220) but has no control in the app. DCS's own frame limit (`graphics.maxFPS` in options.lua, which follows
the mode) is read by DCS at start: the app writes a new mode live only while that limit lets DCS render what the mode
asks (a 3X start's 30 FPS limit holds a switch to 2X or Auto back to the next launch).

**Lost at run time.** A session that gives up its two-slot ring while running (`fall_back_to_shallow_pipeline`: the
runtime refused the images of the buffer or of 3X) clears `triple_switchable` and holds the fixed-multiplier event
(`Local\OFXRBridgeFixedFrameMultiplier`, `FixedFrameMultiplierMarker`), as a session started without the ring does. The
app asks for that event (`LiveSettings.FgMultiplierHeld`): while it exists the mode is not offered live and a change
waits for the next launch. Since 0226 a session left on the D3D11 interop (`d3d11_bridge=0` or the bridge refused; no
D3D12 binding, one synthetic) holds the same event from its start, so the app treats it the same way.

**While the stall latch is tripped.** The poll also returns while `generation_stalled` is set, and when the presenter
does not drain within its bound; the next poll (250 ms) tries again. For Auto to a fixed mode, adaptive control and
cadence are turned off before the drain (adaptive_switch result=5, 12, 13) and the multiplier changes after it
(`presenter_transition 700`, result=4): in a log, result=5 can come well before result=4. Nothing is half-switched.

**Kept as started.** A fixed 2X or 3X written live leaves `adaptive_cadence` and `cadence_preference` at their installed
values: they mean nothing to the layer while adaptive control is off, and adaptive cadence comes back with Auto only
if the session started with it. A full apply writes them as the profile says; the next launch does that.

**Native and the frame generation key (0228).** `native_frame_gen` (written 1 when Generated frames is Native,
`ConfigurationWriters.cs`) pauses generation without unloading it: `apply_embedded_control` takes the existing pause
path with the synthesizers kept, and `xrWaitFrame` paces at the display's period. A session that starts in Native
makes its devices as for generation on (it starts as Auto, `adaptive_frame_gen=1`) and pauses on its first
`xrEndFrame`. `native_frame_gen` is live: the watcher reads it with `triple_frame_gen` and `adaptive_frame_gen`: when one of the
three changes in the file, Native follows the ini and the key's override is dropped, so the app's write wins; an
unchanged file keeps the key's choice (live_settings result=228). Leaving Native starts adaptive control and adaptive
cadence over from the multiplier the session holds, as at a scene change. The app writes Native to or from live only
when the installed layer has 0228's `OFXR_FgModeV1` export (`LiveSettings.FgNativeInstalled`), on top of the
conditions above; a session that holds its multiplier makes the change wait for the next launch. The key
(`DCSVR_FG_HOTKEY`, a keyboard combination or a joystick button as 0227 reads `DCSVR_DIAG_HOTKEY`, read at launch)
cycles Native → Auto → 2X → Native, 3X → Native; a session that is not `triple_switchable` only pauses and resumes its
fixed multiplier. Each press logs adaptive_switch result=228 (a new mode, b old: 1 Native, 2 Auto, 3 2X, 4 3X; c 1
when switchable) and the panel shows the new mode for 2.5 s, alone in a 32-pixel strip while the panel is hidden (0232:
a visible panel gets no extra line, its Framegen line shows the mode, so a full panel keeps its last line). A pause or
resume whose GPU wait runs out (2 s: a mission load, the F10 map, a shader compile) no longer turns anything off for the
session (0232): the change stays pending with generation bypassed and is tried again after 0.5, 1, 2, then every 4 s,
without a synthesizer rebuild; the first time-out of a burst logs `embedded_configuration` with the time-out as result
and c=2, the try that completes the usual record (c 0 or 1). With
the key bound the app writes the full refresh rate as DCS's frame limit under Match refresh
(`FramePacing.WrittenCapDivider`), so Native is not held at half by a limit DCS read at start. Merged in r12 as Q50
([MEASUREMENTS.md](MEASUREMENTS.md#q50)), not flown.

Flown from the app on 2026-12-12 (cand-r12d): Auto → 2X → Auto, PASS ([MEASUREMENTS.md](MEASUREMENTS.md#fg-mode-live-switch)).
