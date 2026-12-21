# Phase 13 · AH-64D, 29710c32

**Keep the symbols in the scene.** The flight distinguishes motion, but cannot certify a safe head-fixed list. References below use flight-1218d, engine src and installed DSPLS scripts.

## Why 0/360

I counted 120,216 H render requests. Exactly 107,990 have one M (camera match 1) and one W. The other 12,226 have neither in the raw text. The reader reproduced that count, with 3,955 incomplete and 183 observed view/token groups. It checks structure separately from coverage.

* Three tokens per burst never produce matrices in either right view. Ground draws 270/272/273 and air 268/270/271 account for 2,160 misses, enough to fail every frame (ground s2 frame_3328:505–511). Their location among status text fits empty fields (COMMON.lua:181–188). H precedes RenderObject, so an actual draw, upload or rejected scan cannot be distinguished here.
* Excluding those three, 639/720 views are complete, 40 entirely missing and 41 lose exactly a suffix (ground s1 frames 2869–70). Every engine frame has M rows. This contradicts quarter-rate gating. The CPU arm omitted draw/state repairs after D3D table switches, a documented way to lose a suffix (fixation_depth.h:2073–88,8072–81). Likely, unconfirmed. ovl_cpu.h:1842–57 can also reject observations.

**Never hold last.** All 49,002 paired W rows agree exactly across views 1/3. Another 9,986 have one witness. Ground s2 draw 174 loses view 1 at 3339:206,528–530 while view 3 world X moves 7.40266 → 7.42630 → 7.44945 across 3338–40. No consecutive same-view/token MVPs matched exactly. R32:65–72 describes unconditional dirtying. R105's 50 ms content clock cannot justify stale matrices.

## Yaw

PHASE13-RUNS.csv counts each session token once across both views, using whichever same-frame witness exists. Of 690 tracks, **0 certified head-fixed, 100 world-following during observation, 590 uncertain**. Permanent world identity also remains unproved. I removed E FOV from M, compared projected origin motion with E yaw, and measured W origin minus A eye. World-following required ≥7 samples, ≥9.9° yaw, horizontal span within 0.4° of yaw and world azimuth/elevation spans below 0.30°/0.12°. Of the uncertain tracks, 484 had every tangent-space matrix coefficient stable within 0.0002. Vertices can still move.

Ground yaw 1/2/3 each show 24 world-following draws (318–341, 21.93° across 21.67° yaw). Air 2479 adds four flight-path strokes (339–342) to 303–326. Likely matches include tracker plus cued reticle (8+16), ground LOS 276–279, acceleration circle 290 (air 288 moves off centre), heading 175 onward and vertical scale 291 onward. Air 330–337 fit eight horizon dashes, not proof of a cruise ladder (DSPLS_Symbology.lua:680–784,1011–1086, HOVER.lua:6–124, TRANSITION.lua:19–23).

## Doubles and cost

Air yaw s0084 shows displaced P-HMD strokes, s0097/0109 single (images/index.tsv:10–12). The strong left stroke shifts from x≈588 to ≈622. At 75°/s one slot predicts ~31 px near that label (2,118 px per tangent unit). Both extraction and lock were enabled (run.json:51–52). The tap copies individual composed submissions before runtime warp (rigtap.cpp:465–491). FG residue fits. Missing submission labels and upstream images prevent isolating FG, Quad Views or DCS. The air navigation text and horizon match TRANSITION content absent on the ground, but do not establish a commanded page change.

Ground log lines 2/14 give 2.078/1.199 ms for 332/166 matrices. Formatting and append consumed 70% on WARP, unknown in flight. Disk writing was excluded. R105:239–250 measured 45–75 µs extra on jets. Benchmark a numeric Apache classifier separately.

## Next flight

Text HDR now repairs observation and logs J draw/buffer counts, alignment, arm health and separate text timing. Use both reader commands in docs/IHADSS.md. Keep strict C10. Check whether the three persistent gaps show intact observation and zero draws. Helmruns now requests ≥110 submissions. Verify QPC overlap, retain real/generated labels and pre-FG images, repeat both yaw directions, change pitch/bank ≥2° with head still (maximum 1.06° this time), switch pages and track a moving designation.

BelowNormal CPU/WARP passed 447 checks across five shards, one DCS signature check skipped. PowerShell passed 24 fixtures and two schedule checks. Live repair remains unverified.
