# Fast head-turn compensation: views turned ahead (first called "Clear edges")

State: 2026-12-26. Every part is here (OFXR, Quad Views, the pupil shift, the engine's dual camera, 3D audio, the app) and they
pass their tests together, without a headset. A first flight showed helmet symbols and the monocle moving in steps: since then
the turn is in the views alone. The rim passed its probe in a Pimax Crystal Super the same day
([EDGE.md](../tools/runtime-probe/EDGE.md)). Next: [a flight](MEASUREMENTS.md#q-new-feat-head-turn).

## What it is for

A finished picture is shown some time after DCS asked where the head is: about 44 ms later at 1X, 63 to 74 ms at 2X and
73 to 95 ms at 3X (measured on a Pimax Crystal Super at 90 Hz). The headset turns the picture to the newest head, so in a
fast look a strip at the leading edge has no picture: 1 degree per 100 deg/s for each 10 ms. It is black.

**Fast head-turn compensation** (one switch, off by default) does two things:

1. DCS gets views that already point where the head will point when the picture lights up. This costs no GPU time.
2. A soft edge of 2 degrees at the left and right side of the finished picture hides what the forecast misses, up to
   those 2 degrees.

What is left (calculated with the pilot's recorded head path, 5 minutes, a runtime that predicts 17 ms, the calm settings):

| Pictures that miss more than 2 degrees | 1X | 2X | 3X |
|---|---|---|---|
| all, without -> with the forecast | 1.7 -> 0.0 % | 5.8 -> 0.9 % | 11.7 -> 4.8 % |
| in turns of over 60 deg/s | 64 -> 0 % | 99 -> 15 % | 100 -> 39 % |

A head that turns back while the picture is made (over 40 deg/s one way, then over 20 the other) is the worst case: the forecast
then goes the wrong way and the strip is wider than without it, in the middle 1.7 degrees instead of 0.1 at 2X and 2.9
instead of 0.6 at 3X. That is rare: 9 of 13,528 pictures at 2X, 19 of 9,014 at 3X.

## The turn

- Only the **direction** of the views is turned. Each eye keeps the place the runtime gave, bit for bit. Two pictures from
  one point differ by a turn alone, at every distance, so the headset corrects a wrong forecast exactly: an error moves
  only the edge, never the cockpit.
- The picture is submitted with the pose DCS was given. No layer puts the runtime's pose back.
- One forecast per display time, for every caller and every space.

With `turn` and `eyeTurn` from the contract, `*` the quaternion product, and `given` what the runtime answered:

| Asked for one display time | Answer |
|---|---|
| Views in any space but VIEW | orientation = given * eyeTurn[eye], position = given |
| Everything else: the head (VIEW), an eye tracker's gaze or a controller in VIEW, views in VIEW | given |

`eyeTurn` is `turn` in one eye's own axes (they differ on headsets with canted displays). Focus views use the turn
of their eye: view 2 as 0, view 3 as 1. Nothing is turned if the orientation is not valid, or if the display time is not ahead
of now.

**Why not the head.** DCS places helmet symbols, the monocle and its camera's children by the head (VIEW). Until the first
flight that one was turned too. The forecast is a little wrong in every frame, another way each time: in the world the
headset takes that out exactly, but what is fixed to the head got the error as a movement of its own. Measured with the pilot's
recorded head path in the AH-64D (round `20261226-2045`, one flight, 2X): the reticle's change of speed from image to image
1.57 degrees instead of 0.33 without the option; with the head left alone it is as without.

## The rule for a gaze

> A gaze goes to the world through the head the runtime gave, and to pixels through the view DCS draws.

The turn changes from frame to frame. A filter, an eye-jump test or a rest direction that saw it would take it for a
movement of the eye. So:

1. The gaze is in the runtime's head already; bring the views there (`view_to_given`).
2. Compare, filter and decide there, as without the option.
3. Turn only the result into the drawn view (`in_head_to_drawn`, `in_eye_to_drawn`) for a focus centre, a tangent or a
   pixel.

## The contract

[`dcsvr_edge_lead.h`](../native/ofxr/source/include/xrfg/dcsvr_edge_lead.h) describes the block `Local\DcsVrEdgeLead_v1`:
the turns of the last 16 display times, written by OFXR, read by Quad Views and the pupil shift layer. Copies are checked by
`scripts/check-contracts.ps1`.

- An entry is whole before the first locate call for its display time returns, and never changes afterwards. A reader looks
  it up after its own locate call. Nobody waits for a lock.
- `find()` is false without a block, with another version, or without an entry for that time: the views are the runtime's
  and nothing may be touched. Do not ask `mode` instead: frames that DCS located before the option was switched off were
  drawn turned.
- With the option off nothing is written, and a reader's look-up is one load.
- Either side may create the mapping first. Open it once at the start, not in every frame.

The engine module needs no turn, only the **eye line**. Depth boost moves the cockpit's cameras along the line between the
eyes, and the engine learns that line in the axes of the drawn view, where it now changes in every frame. The pupil shift
layer sends it with each `BoostOut` record (`eyeLine`, formerly unused; size unchanged): the unit vector from the left to
the right eye in the axes of view 0 as DCS draws it. In the engine's camera rows (right, up, forward) the world direction is
`x * R0 + y * R1 - z * R2`. All zero means the views were not turned: the engine goes on as before. `placesLine` (unused before,
too) is y and z of the same vector between the places DCS draws from, which the pupil shift has moved off that line by up to
0.4 degrees: the engine measures those places and knows a frame's record by them.

## Quad Views, the pupil shift and the engine

- **Quad Views** measures, filters and decides in the runtime's head, and turns only the focus centre into the drawn view
  ([`dcsvr_edge_gaze.h`](../native/quadviews/dcsvr_edge_gaze.h)). The gaze that Quad Views hands to the pupil shift layer is in
  the runtime's eye axes.
- **The pupil shift layer** works on the views as the runtime gave them: the pupils' rest direction, Pimax's own gaze, Depth
  boost's gaze and scale, the log. Only what the engine reads per pixel (`GazeOut`) and the pose of its depth grid are the
  drawn ones. It reads the focus views of a runtime with quad views of its own in the same way.
- **3D audio** hears from the head itself. Where the pupil shift layer has only the views to know it by, the `HeadPoseShm`
  entry carries their turn (formerly unused bytes, 0 without one).
- **The engine's dual camera** moves the cockpit along the sent eye line and learns nothing while there is one
  ([`eye_line.inc`](../native/dcsqvcull/src/cockpit_ipd/eye_line.inc)). Which record a frame belongs to: the culling call gives
  both eyes' places before the frame renders, and the line between them lies along the right record's line, also while the
  scale is constant. Another record is taken only if that moves the cockpit by more than 0.02 mm. View 1 checks again: a wrong
  record is right for views 1 to 3 of the same frame and for all of the next.
- **Quad Views' soft rim** (`dcsvr_edge_rim`, [`dcsvr_edge_rim.h`](../native/quadviews/dcsvr_edge_rim.h)) is the one of OFXR's
  composed picture: the same pixels, the same shader. There is none with two layers (OFXR composes then), with a mesh over the
  view's edges, with a fixed field of view, or in a frame that carries depth or is see-through.
- Nothing to change in: Cheeky (it finds the gaze through OpenXR in DCS's space and puts it into the view DCS drew), Far depth
  (both eyes' submitted poses, those of the frame), OFXR's smooth cursor (the submitted poses against the
  runtime's own prediction), the headset panel (fixed to the runtime's head).
- `[Cull]` (peripheral exclusion, off, developers only) goes on for 6 frames without its saving when the focus moves by over 1
  degree within the periphery. The turn does move it there, so that stays: 23 % of the frames instead of 12 on a recorded
  flight if the eyes always hold a point of the world. It costs a part of that saving and never a pixel. Eye-focus blur lets go
  above 120 degrees a second in the same way: 1.5 % of the frames instead of 1.1.

## Keys

| Key | Default | Values | Live |
|---|---|---|---|
| ofxr_bridge.ini `[ofxr] edge_lead` | 0 | 0 off, 1 on, 2 calculate and log, turn nothing | yes |
| `[ofxr] edge_lead_light_ms` | 0 | -30 to 60 ms, added to the lead: from the hand-over of a picture to its light | yes |
| `[ofxr] edge_rim` | 0 (app: 2) | 0 to 4 degrees at each side | off and back on: yes; a new width: next start |
| Quad Views settings.cfg `dcsvr_edge_rim` | 0 (app: 2) | the same, where Quad Views composes the picture itself (frame generation off) | off and back on: yes |

The app writes them only while the option is on, so the files stay byte for byte as they were without it. `edge_rim` stands in OFXR's
ini also when Quad Views draws the rim: above 0 the forecast uses its calm settings (nothing below 15 deg/s of head speed, all
of it from 40). Without a rim it starts at 5 and is whole at 15.

OFXR carries the forecast also when frame generation is off, with `enabled=0`, as it already does for the headset panel. If
DCS started with frame generation, the headset panel and this option all off, OFXR is not loaded: the option then begins
at the next start.

## The forecast

[`edge_lead.hpp`](../native/ofxr/source/include/xrfg/edge_lead.hpp). The head's angular velocity is fitted over the last
33 ms (calm: 55), with a brake when it slows down. It looks ahead to the moment the picture will be handed over, which is
learnt: display time told minus time handed over is a constant, whatever the cadence (the median of the last 9 pictures). At
most 15 degrees; a head faster than 720 deg/s is taken for a recentre.

**What the runtime predicts itself** is learnt too, in milliseconds: each of its answers for a display time is laid beside the
way the head then made. Pimax's reaches about 20 ms ahead, however far DCS asks; other runtimes predict the whole time. The
forecast starts where the runtime's answer ends, with the speed the head has slowed to by then, and goes to the
hand-over. What was learnt at one frame rate holds at every other.

It adds nothing, and the head comes back bit for bit, when

- the head is slower than the settings above,
- fewer than 5 pictures were handed over, or there is a gap or a recentre in the head's path,
- the runtime predicts to within 5 ms of the hand-over or beyond, or how far is not known yet,
- the head's noise at rest is above 0.03 degrees (back on below 0.02),
- the runtime gives no valid pose.

`EdgeLead` has no lock of its own: its owner calls it under one.

## OFXR's part

[`edge_lead_layer.cpp`](../native/ofxr/source/src/layer/edge_lead_layer.cpp) answers `xrLocateViews`. At the
first question for a display time it asks the runtime for the head twice, now and at that time, and keeps the one answer for
16 display times. OFXR's own questions go straight to the runtime and are never turned.

- **The monocle** is drawn by DCS at the head, in views turned another way in every frame. The pass that keeps its rim whole
  ([IHADSS.md](IHADSS.md#the-monocle-rim-0282)) knows each frame's turn (`D3D12ReprojectionView::ahead`) and looks for the rim
  where the head has it.
- **Keys** count from the display time of the next `xrWaitFrame`. Times DCS already asked for keep their answer, so switching
  the option while DCS runs never gives one frame two heads. 16 frames after it was switched off the hooks are one load again.
- **The clock**: OFXR asks the runtime for `XR_KHR_win32_convert_performance_counter_time` if the option is on when DCS starts.
  Switched on later, or with a runtime that has no such function, "now" is estimated from the hand-overs. The
  estimate runs a little ahead of the runtime's clock, never behind it.
- **A recentre** the runtime announces cuts the head's path at its time.
- **The flight log** has one operation, `edge_lead`, every 10 seconds while the option is on. Its fields are described in
  [`bridge_flight_logger.hpp`](../native/ofxr/source/include/xrfg/bridge_flight_logger.hpp): noise at rest, how far the runtime predicts, how close the lead
  was, the cost of the head questions, eye places that came back changed, and the strip without a picture at three head
  speeds and after a fast turn that ended or went back (result 10), with and without the forecast. The strip is computed from the poses. It is not a look at the panel.

## The soft rim

The composed picture gets whole extra pixels at both sides, at the pixel pitch it already has, and its field of view is
widened by exactly those pixels ([`edge_rim.hpp`](../native/ofxr/source/include/xrfg/edge_rim.hpp)). The picture itself is
composed as before. The rim repeats its nearest border, blurred more the farther out
([`edge_rim.hlsl`](../native/ofxr/source/src/d3d12/edge_rim.hlsl)). The renderer draws nothing more.

Picture and rim together stay within the largest image the runtime takes (8192 pixels at most): a picture enlarged by Focus
resolution gets a little narrower for it, but never narrower than the runtime recommends.

There is no rim where the runtime hides the edges of the view with a mesh, or says that the field of view cannot change; the
forecast then keeps its designed settings. And OFXR draws none where it does not compose the picture: with the foveated single
layer off, or on a frame that falls back to two layers.

The images get their size at the start of a session. If the option is switched on later, the forecast begins at once and the
rim at the next start. Switched off, the same images are sent without their rim.

## Why in OFXR, with frame generation off too

`tests/layer_edge_lead_tests.cpp` runs the built layer over a fake runtime with the ini the app writes then: the hooks of
`xrWaitFrame`, `xrBeginFrame` and `xrEndFrame` run inline on DCS's thread, make no call of their own, and pass both of Quad Views'
layers on byte for byte. So OFXR sees every hand-over there, which is all the forecast needs besides the head, and a
layer of its own would only add one more to the chain. `xrLocateViews` was not hooked so far; with the option off its hook
costs one load.

## Tests

- `xrfg_edge_lead_tests`: the rules above, with runtimes that predict nothing, 17 ms or everything at 1X, 2X and 3X, 200 forecasts against a second implementation in Python
  (`edge_lead_reference.py`, limit 0.05 degrees), and the block: absent, empty, another version, overwritten, switched
  off, undone, read while written.
- `qv_edge_test`: the built Quad Views over a pretend runtime. With turned views the filter gets the same gaze, decides the same
  eye jumps, and the focus lies on the same point of the world. `qv_gaze_test`: the pieces of it.
- `qv_rim_test`: whole frames at a Crystal Super's size. The picture keeps its bytes (99.99 %, the rest one step of 255),
  the rim has its colours and no steps.
- `edge_views`: the built pupil shift layer with each of its four gaze sources, and what the engine and 3D audio read from it.
- `edge_chain`: the three built layers at once, as DCS loads them, with whole frames and OFXR's own forecast. Everything above
  holds in the real chain; with the option off it can compare every byte with DLLs from before it (`tests/edge-lead/chain_test.cpp`).
- `DcsQvCullTests`, "eye line": the cockpit's cameras on the runtime's eyes to 0.05 mm, records in step, early or always one ahead.
- `xrfg_layer_edge_lead_off`: the layer with frame generation and this option off changes nothing.
- `xrfg_layer_edge_lead_on`, `_log`: the built layer over a fake runtime with a turning head. Every pose DCS gets, 10,000 calls
  from several spaces, no eye place changed; switched off and on, a recentre, a second session, the block and the log.
- `xrfg_layer_edge_lead_1x`, `_2x`, `_3x`, `_rim`: with frame generation. Every picture goes to the runtime with the pose DCS was
  given; the rim's pixels, field of view, and off and on. On a PC so busy that most display times are past when DCS asks, the
  first three cannot judge the lead and say skipped.
- `xrfg_cockpit_mask_tests`, "turned ahead": the monocle's rim and glass between two frames with different turns.
- `xrfg_foveated_composer_tests`: the rim at full size on the software GPU.
- `xrfg_d3d12_edge_lead_frames`: generated pictures between views that lead the head, against today's, with known motion.

## Open

The turned views have flown, and the last form, with the head left alone, too (round `20261226-2216`).

- What NVIDIA's optical flow makes of the larger steps between two frames. The offline test has known motion.
- When the panel really lights up after the hand-over (0 to 24 ms). Decides how good the forecast is, not whether it is
  safe.
- How DLSS, DLSS 5 and optical flow take the larger steps of the drawn view.
- Whether DCS keeps the given eye places to the bit. With DCS's own IPD option on (eye distance "DCS's custom IPD", or a
  distance by hand without Pupil shift and Depth boost) DCS places the eyes itself, along the turned head's side: 5.6 mm an
  eye fore and aft at 10 degrees (calculated). Where the forecast is right those are nearly the true places; what stays wrong
  is its error, 1 to 2 mm.
- Switched on in flight after a start with it off, the forecast works at once, the soft rim from the next start.
- A recentre the runtime does not announce is found by its speed (over 720 degrees a second between two answers). One of
  less than about 5 degrees passes for a quick head: a picture or two then get a forecast too many.
- A runtime's own quad views (Quad Views not in use): it places the focus on the view it gave, OFXR turns that view, and the
  focus then lies beside the gaze by the turn: a few degrees in a fast look, never at rest. Moving it back would hand the runtime
  a focus field of view it did not give; whether it takes that nobody has tried.
- VectorXR sits between Quad Views and OFXR and turns the views in the world. Undoing `eyeTurn` still gives its view of the
  runtime's head (it turns from the left, `eyeTurn` from the right); its Pivot then follows the forecast head. Not tried.
- Other headsets than the Pimax. A runtime that predicts by itself gets no forecast.
