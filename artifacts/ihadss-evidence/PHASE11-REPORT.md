# Phase 11 · Real-symbol decision

**No aircraft cleared for diversion.** I built the engine trace, run reader and offline colour reconstruction. The payload still draws every real cue in the scene. The existing switch still selects Standard, Whole + pair and the 0244 marker. No real-symbol producer or live layer was enabled. The marker's 72/72 flight establishes submission continuity for a static image.

I set the limits before testing at zero false fixed classifications, unchanged clipping, maximum 0.5 px displacement and maximum one 8-bit sRGB code per channel.

## What identifies a draw

The installed Apache DSPLS scripts share stroke material and collimation (DSPLS_Symbology.lua:17–26). COMMON.lua:9–35 puts the lubber, masks and moving scale under related parents. HOVER.lua:6,48–53 and CRUISE.lua:19–25 mix the reticle, velocity and pitch cues. F-16C and FA-18C combine readouts and targets (HMD_common.lua:19–22 and 16–30, HMD_AG.lua:8–12 and 32 respectively). Scorpion HMCS_common_page.lua:34–36,201–222 includes altitude and horizon. I found no equivalent classic A-10C page.

At replay, type 2 identifies the indicator. Resource pairs and occurrence order can alias. The IPD classifier groups cockpit and head together (ovl_cpu.h:38–66). A constant matrix can carry changing vertices or a stationary designation. Neither clip membership nor a short motion history proves identity. The observed upload arrives **inside** render, too late to authorize that draw (1379–1413,1831–1870).

All four engine logs have aggregate counts, no labelled draw trace (DcsQvCull.log:3756, flight-1218:6008, 1218b:14275, 1218c:4251). R71/R95 use constructed inputs. **Zero labelled real runs were available. False positives are unmeasurable.** No new DCS interception or protected function change. Only existing replay, render and upload observations feed the trace.

## Colour result

For independently finished direct F and clean C, helmet_colour.h solves premultiplied RGB = F − (1−α)C in linear light with the smallest representable common alpha keeping RGB within [0,α]. This preserves the frame's curve and exposure without fitting constants.

* WARP sRGB blending peaked at one code over 624,000 pixels, including overlapping synthetic strokes over 20 flight PNG crops. Those images lack independent clean truth. A 20-pixel background displacement with the original layer reached **27 codes** on those crops.
* Even a perfect static solver fails for some backgrounds. HDR green 5 and 16 both map to 255. Identical strokes drawn before Filmic give 233 and 255. Any unchanged layer over identical inputs misses by at least 11 codes (helmet_view_warp.cpp:297–311).
* Six R95 configurations met one code using independent draws. Shared auxiliaries left **139 codes** peak with GazeDof, 4,980 off-stroke channel errors above one (r95_tone_test.h:377–400). Glare fixture peak was zero with bloom held constant. Actual bloom remains unknown. Both effects ran in 1218b:6818–19.

Keep 0244 for the marker. Real symbols require verified element and clip ownership plus independently processed backgrounds through Quad Views. Recompute for changed backgrounds. Post-release runtime refusal still cannot restore that same frame.

## Verification and flight

BelowNormal Release engine build. WARP/CPU groups cktest, r94, r95test and mask65test passed 485 checks. One DCS binary signature check skipped. scripts/test-helmet-view.ps1 passed 390 byte-identical fallbacks including off, 71,193,120 projected centres (peak 0.001336 px), 768,000 seam pixels and synthetic clipping. Eight trace and six marker fixtures passed. Optional Python regression `py -3 -I tools/rig/test_pose_drift.py` remains unrun.

**Next rig run is evidence only.** Follow docs/IHADSS.md for 30-frame text bursts. Capture labelled page changes, turns and a moving target. Require a verified cue-to-draw link before a real trial. Trace off adds no GPU call or texture. Trace CPU cost is unmeasured. One full 5424×5356 RGBA8 image costs 111 MiB before buffering.

Future 45/90 Standard–layer–Standard trial needs synchronized direct, clean and quad pixels before composition, including generated/repeated frames. Fail on any extra ring, missing coverage, left-eye leak, refusal or limit violation. Compare capture-free 20-second tails for render CPU, GPU, internal end, cadence and VRAM against baseline noise.

### Pilot card · only after clearance

1. Compare Standard and Layer against sky and terrain.
2. Turn both ways, then nod. Watch the centre, arrows and edges.
3. Check the right eye alone, then the left for leakage.
4. Roll and track a target. Check alignment, brightness and clipping.
5. Return to Standard immediately if anything disappears or moves incorrectly.
