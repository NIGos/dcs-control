# Measurement ledger

Every live or bench verdict on a performance lever or idea, in one place: what shipped, what was closed and on what
evidence, what can be reopened, and what was never measured. State: 2026-12-11 morning, integration branch `r12/integ`.

What each key does and its default are in [LEVERS.md](LEVERS.md). Branches that hold unmerged lever code are in
[PARKED.md](PARKED.md). Known limits of the frame-generation layer are in [OFXR_LIMITS.md](OFXR_LIMITS.md).

Every row has its own anchor: the lever's name in lower case, words joined by hyphens (for example
`MEASUREMENTS.md#vb-pin-at-creation`; reopen candidates start with their number, `#w-3-terrain-shadow-recorder-trec`).
LEVERS.md links each lever to its row.

**The evidence is local.** Paths that start with `artifacts/` point into the developer's `artifacts\` folder, which git
ignores: it holds the flight runs, readouts and audits and is not published. "Engine research notes" are the
reports of the October engine research, kept in a local folder outside the repository. "Dev notes" means the developer's
session notes, which are not in the repository either. Flight runs live in `artifacts/motion-study/fg-diag/runs/`.

## Measurement rules

- **Pre-registered.** Each live item has its endpoint, its GO / NO-GO / KILL thresholds and its validity gates written
  in the plan and in the reader before the flight. A rule changed after seeing data is marked so in the plan
  (`artifacts/audit-2026-12-08/live-ready/RUNNER_PLAN.md`, "CHANGED AFTER SEEING DATA").
- **Primary endpoint: frame interval.** For a gain the ABBA pairs are read on the frame interval, one-sided 95 %.
  GO: upper bound < 0. PASS (non-inferior): upper bound < +0.15 ms. KILL: lower bound > 0. Render-thread time is
  secondary. A render-thread drop with no frame-interval drop is "render-thread cycles only", not a win.
- **Validity gates.** A/A frame interval within 0.50 ms. CPU share of the A/A seconds at least 0.60 for a CPU lever.
  Every ON block engaged and no OFF block engaged (proof from the log). Clean exit. DCS in front. No other load on the
  PC (agents' builds and tests included). A start that fails a gate is INVALID.
- **NO-GO needs evidence.** Only evidence about DCS closes a lever. An instrument that produced no data, missing
  tooling, an effort estimate or "too much code" never does. A zero with no opportunities is not a result. INVALID,
  NO DATA and INERT never count as NO-GO or toward a stop rule.
- **Gains are judged FG off and uncapped, on a CPU-bound scene** (heavy mission or Germany ramp, CPU-bound gate). With
  frame generation on DCS is capped, so the frame interval cannot move. FG-on flights are only for headroom (margin)
  and for FG-specific checks (frame-gen levers, cadence, regressions).
- **Small exact levers ship.** An exact (lossless) lever is worth shipping even when small. A size threshold alone
  ("below gate") is not a NO-GO.
- **Zone check rule.** The terrain visitor's zone check in `edterrainGraphics41` is an ED protection helper. It is
  never cached, patched, hooked, timed or fed different inputs, and its result is never reused, not even as an opt-in
  option. Reading it is allowed. Reducing terrain visits upstream through DCS's own paths is allowed. A lever that needs
  to change it is closed by rule, whatever it measured.
- **Render-thread levers are judged where the render thread limits** (Germany ramp, heavy cockpit). The F-14B
  Afghanistan ramp is GPU-bound.

Notation: RT = render-thread ms per frame, FI = frame interval (ms), GPU = GPU ms. ON−OFF or B−A: negative is faster.
CI = one-sided 95 % unless stated. DCS version by date: until 10-27 = 2.9.30; 10-28 to mid-November = 2.9.31;
12-02 to 12-09 = 2.9.32; from 12-09 evening = 2.9.33. "~" = version inferred from the date. "n.s." = not stated in
the source. The ATMOSX mod is installed for every flight from 11-13. Dates are 2026.

## Shipped GO

In the app: on by default, or offered as an option. Levers with a GO that the app does not write yet are in
[GO, not yet shipped](#go-not-yet-shipped).

| Lever | ini key | Verdict | Date | DCS | Effect (CI) | Scene / aircraft | Evidence |
|---|---|---|---|---|---|---|---|
| <a id="recorder-probe-memo"></a>Recorder probe memo | `RtLeanOff` bits 4/8/16 (OFF arm 28) | GO | 12-06 | 2.9.32 | RT −2.73 (6/6 ABBA pairs); repeat −2.26 on the consolidated build; fps unchanged (GPU-bound) | F-14B cockpit, FG off | `artifacts/final-audit-2026-12-06/D_VERDICTS.md` §1; `artifacts/nogo-audit-2026-12-06/NOGO_AUDIT.md` §6a |
| <a id="rtlean-ownship-prefetch-drawpre-masks-only"></a>RtLean (ownship prefetch, DrawPre masks only) | `RtLeanOff` bits | GO | 12-06 | 2.9.32 | −0.15 on its own cost lines; total RT 19.17 vs 19.19 (±0.3, not decidable) | F-14B | `artifacts/final-audit-2026-12-06/D_VERDICTS.md` §2 |
| <a id="small-rt-fixes"></a>Small RT fixes | `RtLeanOff` 0 vs 480 | GO | 12-06 | 2.9.32 | −0.10..−0.12 on own lines; total pairs noise | F-14B | `artifacts/final-audit-2026-12-06/D_VERDICTS.md` §3; `artifacts/live-round-2026-12-05-RESULTS.md` §10 |
| <a id="small-rt-2"></a>Small RT 2 | (rc set) | kept, exact; gain NOT RESOLVED | 12-07 | 2.9.32 | first −0.80 withdrawn; 8/8 clean pairs, MDE 0.22 | — | `artifacts/audit-2026-12-09/gonogo/VERDICTS.md` 1c |
| <a id="billboard-vb-spread"></a>Billboard VB spread | `[D3D] BillboardVbSpread=256` | GO | 12-03 | ~2.9.32 | launch ramp F1 −0.83 (unlucky layout), 0 (lucky); flight −0.2 | F-4E | dev notes, perf round 12-03 |
| <a id="flat-shadow-spread"></a>Flat-shadow spread | `[D3D] BillboardVbSpreadPasses=5` | GO (holds) | 12-06 | 2.9.32 | GPU −0.373 (4 pairs, F-4E); −0.26 (F-14B, fps 46.6→47.4); rerun on rc +0.014; external view +0.035..+0.054 slower 12/12 | F-4E Germany, F-14B | `artifacts/final-audit-2026-12-06/D_VERDICTS.md` §4 |
| <a id="k16-packing-in-flat-shadows"></a>K16 packing in flat shadows | `[D3D] BillboardPack=272` (NVIDIA) | GO | 12-06 | 2.9.32 | flat pass −0.150 (3 clean pairs F-4E), −0.156 (F-14B 4/4); byte check on the real GPU passed | F-4E Germany, F-14B | `artifacts/final-audit-2026-12-06/D_VERDICTS.md` §5 |
| <a id="k16-v3-packing-over-spread"></a>K16 v3 packing over spread | `[D3D] BillboardPack` | GO | 12-03 | ~2.9.32 | −0.1..−0.4 live (bench −0.5) | — | dev notes, perf round 12-03 |
| <a id="faster-object-culling-addsubobjects-gpu-grid-cha"></a>Faster object culling (addsubobjects GPU grid, ChainFast 2) | `ChainFast` / asub grid | GO, exact | 12-03 | ~2.9.32 | frame −0.4..−1.1 | — | dev notes, perf round 12-03 |
| <a id="b3-cockpit-recorder"></a>B3 cockpit recorder | (cockpit recorder) | GO small (reopened from 11-11 NO-GO) | 12-03 | ~2.9.32 | RT −0.155 GPU-limited, −0.073 CPU-limited (18 compares); 0 diff on F-4E, F-14B, F-16C | F1 cockpit | `artifacts/perf-ground-2026-12-03/cockpit/COCKPIT.md` |
| <a id="ia-prefilter"></a>IA prefilter | `[D3D] RtLeanOff` prefilter bits (base cache on) | GO | 12-07 | 2.9.32 | ~0.23 RT; DrawPre 650→420 µs | F-4E Germany ramp | `artifacts/final-audit-2026-12-06/I_LEVERS.md` §3 |
| <a id="stereo-dlss-5-nr-in-place-m2"></a>Stereo DLSS 5 NR in place (m2) | stereonr | GO | 12-09 | 2.9.32 | headline only (12-10 repeat: NO DATA) | — | `artifacts/motion-study/fg-diag/runs/20261209-1750/` |
| <a id="foveated-sr-periphery-0-75"></a>Foveated SR periphery 0.75 | fsr | KEEP 0.75 | 12-10 | 2.9.33 | DLSSPass +0.148 GPU vs 0.2 (≤ 0.5 threshold); 1 start per arm, MDE ~0.52 | — | `artifacts/motion-study/fg-diag/runs/20261210-0641/readout-block4.md` |
| <a id="edgerepair-parking-by-day"></a>EdgeRepair parking by day | `[DLSS] EdgeRepairParkAfter` | GO | 12-10 | 2.9.33 | 80 MB per view freed while parked; 2 cycles clean | low flight | `artifacts/motion-study/fg-diag/runs/20261210-0641/readout-block4.md` |
| <a id="texbind-dedupe"></a>Texbind dedupe | texbind | on | Oct | 2.9.30 | the 0.37-0.42 ms left is the call itself | — | `artifacts/final-audit-2026-12-06/I_LEVERS.md` §3 |
| <a id="terrain-prefetch-fix"></a>Terrain prefetch fix | pffix | on since 0.5.5 | — | — | 94.9 % of calls skipped; frees ~1.7 cores, no fps (GPU-bound) | — | `artifacts/final-audit-2026-12-06/I_LEVERS.md` §3 |
| <a id="prefetch-spincap"></a>Prefetch SpinCap | `[Prefetch] SpinCap=600` (default 600) | GO, default | 11-23 | n.s. | 600: skip-mode RT −7.5 % (was +18.2 %); matrix stock-sparse −10.6 % | stock Germany low | dev notes, 0.7 plan |
| <a id="shadow-recorder-deferred-contexts"></a>Shadow recorder (deferred contexts) | `ShadowRecorder` | shipped, exact | 10-09 | 2.9.30 | fps +3..+5 %, p95 −4..−7 %; 0 of ~10.5e9 texels differ | F2 airfield | engine research notes, candidates table |
| <a id="g-buffer-recorder"></a>G-buffer recorder | `GBufferRecorder` | shipped, exact | 10-10 | 2.9.30 | fps +21.7 / +23.7 % | F2 | same |
| <a id="all-engine-optimizations-vs-stock"></a>All engine optimizations vs stock | — | measured | 10-10 | 2.9.30 | fps 42.9→62.7 (+45.98 % ±1.07), p95 −33 % | F2, yaw 285 | same |
| <a id="shadow-caster-instancing-r12"></a>Shadow caster instancing (R12) | `ShadowBatching` | shipped, exact | 10-08 | 2.9.30 | 0 of 6.0e9 texels differ; motion frame −3.7 %, p95 30.0→25.7 | F2 sweep | same |
| <a id="shadow-texture-skip-r10-c2"></a>Shadow texture skip (R10 C2) | `ShadowTextureSkip` | shipped, exact | Oct | 2.9.30 | 97.5 % of shadow texture sets skipped | — | same |
| <a id="prefilter-size-cache"></a>Prefilter size cache | `[D3D] BillboardPrefilterCache=1` (app 1 with Faster distant trees, r12) | PASS non-inferior (was NOT RESOLVED 12-07, −0.18, MDE 0.39) | 12-09 | 2.9.32 | FI −0.082 [−0.206, +0.042], 12/12 pairs; RT −0.09 | heavy Germany F-4E, FG off | `artifacts/motion-study/fg-diag/runs/20261209-1644/readout-refly-prefilter.md` |
| <a id="a1-cheeky-transport-worker"></a>A1 Cheeky transport worker | `[CheekyFoveatedDLSS] DcsTransportWorker=1` (app 1 with DLSS 5, profile field `neuralTransportWorker`, r12) | GO + PILOT CHECK | 12-09 | 2.9.32 | FI −0.352 [−0.485, −0.218], 9/12 pairs; RT −0.67 [−0.83, −0.50]; GPU use +1.33 points | heavy, FG off | `artifacts/motion-study/fg-diag/runs/20261209-1528/readout-refly-a1live.md` |
| <a id="shadow-planner-async"></a>Shadow planner async | `[Model] ShadowPlanAsync` | shipped, exact | Oct | 2.9.30 | planner was 2.4 % of RT | — | same |
| <a id="edcore-frame-heap-slabs"></a>edCore frame-heap slabs | — | shipped | Oct | 2.9.30 | fps +1.53 %, culling −9.3 % | — | same |
| <a id="partition-weight-getter-hook"></a>Partition weight getter hook | — | shipped (later superseded) | Oct | 2.9.30 | +2.75 % | — | same |
| <a id="triangle-counter-cb-skip"></a>Triangle counter + CB skip | — | shipped | Oct | 2.9.30 | together +3.6 % ±2.4 (counter alone +1.6 ±2.3, noise) | — | same |
| <a id="task-queue-clock"></a>Task-queue clock | — | shipped | Oct | 2.9.30 | frame-start drain 2.9→1.6 and 4.5→2.5 ms at 100 m/s | synthetic flight | same |
| <a id="split-filter"></a>Split filter | `[D3D] SplitFilter` | on since R15/R49 | 10-09 | 2.9.30 | exact; process CPU −1.2 %; fps −0.12 ±1.20 (noise); own cost 0.30-0.33 ms on 12-06; net not re-measured (see Not resolved) | — | same; `artifacts/final-audit-2026-12-06/I_LEVERS.md` §4 |
| <a id="tablebits-20"></a>TableBits 20 | `TableBits=20` | kept | 11-11 | 2.9.31 | RT −6 % | — | dev notes, overnight 11-11 |
| <a id="worker-placement-2"></a>Worker placement 2 | `WorkerPlacement=2` | default | 10-16 | 2.9.30 | after the pass-cost fix | — | dev notes, R44 |
| <a id="chainfast-r34"></a>ChainFast (R34) | `[D3D] ChainFast=7` | measured; shipped in "Faster terrain and shader paths" | 10-16 | 2.9.30 | mask 7 −0.42 ±0.04 ms/frame; mask 5 −0.26 | F-4 Germany F2 | dev notes, R34 live |
| <a id="shaderfast-r36"></a>ShaderFast (R36) | `[D3D] ShaderFast=3` | passed; shipped in "Faster terrain and shader paths" | 10-16 | 2.9.30 | passes −0.23 ±0.06; period −0.29 ±0.10 | F-4 Germany F2 | dev notes, R36 live |
| <a id="ofxr-composition-via-tmu-3x-single-pass-mrt"></a>OFXR composition via TMU, 3X single-pass MRT | OFXR 0012 | shipped | 10-07 | — | composition −15 % (1587→1354 µs/pair); 3X −3..−5 %, bit-identical | bench 5424² | [PERFORMANCE.md](PERFORMANCE.md) |
| <a id="cheeky-shared-transport-and-nr-textures-idle-vie"></a>Cheeky shared transport and NR textures, idle-view release | Cheeky | shipped | 10-07 | — | ~57 + 34 MB; ~1.0 GB after a light mission | — | [PERFORMANCE.md](PERFORMANCE.md) |
| <a id="quad-views-composition-early-out-cas-tile-skip"></a>Quad Views composition early-out + CAS tile skip | Quad Views | shipped | 10-07 | — | 0.01-0.03 GPU (estimate was 0.10-0.15) | bench 5400² | [PERFORMANCE.md](PERFORMANCE.md) |
| <a id="pipelined-deep-hold"></a>Pipelined deep hold | OFXR 0050 `FrameGenPipelinedDeepHold` | default on | 10-20 | 2.9.30 | late-rule 6/56 min vs 34/41; late first synthetics ~2/min vs 32/min | R92, 85 min | dev notes, OFXR 0029-0033 round |
| <a id="adaptive-cadence"></a>Adaptive cadence | OFXR 0032 `adaptive_cadence` | default on | 10-21 | 2.9.30 | R110 / R112 live wins | — | same |
| <a id="depth-and-motion-exports-to-ofxr"></a>Depth and motion exports to OFXR | R69 / R70 | shipped | 10-18 | 2.9.30 | no fps or RT cost; OFXR composition −0.26 ms each (n=1) | — | dev notes, R72 |
| <a id="foveated-frame-generation"></a>Foveated frame generation | `[ofxr] foveated_layers` / `dcsvr_two_layers` | GO (stages a-d), re-measured 11-24 | 11-15 | 2.9.31 | synthesis 3.56 vs 6.87 ms (2X); pair 3.76 vs 9.75 ms; VRAM 22.2 vs 25.3 GB; no fps gain at the cap | — | dev notes, overnight 11-15, FG cadence R5 |
| <a id="cockpitipddormant"></a>CockpitIpdDormant | `[Perception] CockpitIpdDormant=1` | merged | 10-22 | 2.9.30 | lossless, ceiling ~9-11 µs | — | dev notes, R128 |
| <a id="mask-replay-e2-e3"></a>Mask replay E2 / E3 | — | exact, kept | 12-07 | 2.9.32 | 0 differences in 4.6 M blends; gain not claimed | — | `artifacts/audit-2026-12-09/gonogo/VERDICTS.md` 1c |
| <a id="sharp-hud-helmet-symbology-layer-r95-r96"></a>Sharp HUD / helmet symbology layer (R95 / R96) | `[Perception] SymbologyExport`, OFXR `hud_symbology` | GO, exact | 10 | 2.9.30 | E exact live (p99 ≤ 2 codes, 0 saturated); GPU 155 µs (F-16), RT 43-48 µs; VRAM +590..800 MB; the alpha channel is unusable (DLSS writes alpha by day) | F-16, F-4E, F/A-18 | dev notes, R95 / R96 |
| <a id="dual-camera-depth-boost"></a>Dual camera (Depth boost) | `[Perception] CockpitTrueIpd=1` | shipped (pilot chose it in the headset) | 10-15 | 2.9.30 | image choice, not a cost lever | headset test | dev notes, 0.5.9 release |
| <a id="colour-modes-fix-enhanced"></a>Colour modes (Fix / Enhanced) | `[Color] Mode`, `[ColorFix]`, `[ColorEnhanced]` | colour checks PASS; option, off | 10-17 | 2.9.30 | grey flash fixed (0 misses, 0 grey frames at night); view 0 tone-maps 0.08 EV below views 1-3 | night, day | dev notes, R42 / R44 / R47 |
| <a id="live-mode-live-reload"></a>Live mode / live reload | `LiveSettings` keys (DcsQvCull.ini, PupilShift.ini) | PASS (joint test R143) | 10-25 | 2.9.30 | 11 steps applied live, reload 2.2-3.0 s; one hitch, one frame +5.5 ms on a Fix→Enhanced swap | F-16 day | dev notes, R142 / R143 |
| <a id="3d-headphone-audio-hrtf"></a>3D headphone audio (HRTF) | `[Audio] Binaural` | live PASS; option, off | 11-26 | n.s. | not a frame-time lever; room CPU see cockpit space | — | dev notes, HRTF audio state; [BINAURAL_AUDIO.md](BINAURAL_AUDIO.md) |
| <a id="cockpit-space"></a>Cockpit space | `[Audio] CockpitSpace` | live PASS (rounds 4-5); listening test pending | 11-26 | n.s. | level vs Off within 0.2 dB, no clicks; room CPU p99 0.18-0.29 ms (0.40 under load) | — | dev notes, cockpit space; [COCKPIT_SPACE.md](COCKPIT_SPACE.md) |
| <a id="generated-frames-auto-2x-3x"></a>Generated frames Auto 2X / 3X | OFXR `adaptive_frame_gen` | soak PASS (R87) | 10-19 | 2.9.30 | 66 min: 0 faults, 0 desync, imports exactly 1 per stream per generation; DXGI flat at 17.8 GB after every restart | sea wind, 5 restarts, 9 F10 visits | dev notes, R87 |
| <a id="latency-control-told-display-time"></a>Latency control: told display time | OFXR `display_time_correction` | measured; default on | 11 | n.s. | frame to photon 3X ~88 ms, 2X ~55 ms | — | [FRAME_PACING.md](FRAME_PACING.md) |
| <a id="3x-exit-learned"></a>3X exit learned | OFXR `cadence_3x_exit` (patch 0098) | default on | 11-23 | n.s. | made for the 11-23 flight that sat 95 % at 3X; exit threshold changes: see the 3X exit row below | pilot flight | dev notes, 0.7 plan |
| <a id="2x-release-offset-guard"></a>2X release offset guard | OFXR `release_offset_guard` | default on | 11-16 | 2.9.31 | offset 2.3-3.6 ms steady; the 0084 fix form (own time without the capacity wait) gave no gain and no harm | — | dev notes, 0.6.6 / 0.6.7 state |
| <a id="leader-lead"></a>Leader lead | OFXR `leader_lead` (patch 0078) | default on (issue 23 fix) | 11-15 | 2.9.31 | fix for the 22.5 fps cap of issue 23 (a detector plus a controller that releases DCS earlier); no ms verdict recorded | issue 23 profile | dev notes, overnight 11-15 |
| <a id="prepare-in-the-background"></a>Prepare in the background | OFXR `async_arm` | GO (R92); option, off | 10-20 | 2.9.30 | leaving F10 40.5 vs 52.3 ms; with the deep hold, late switches and missed slots ~10× fewer | R92 B-A-B, 105 min | dev notes, R92 |
| <a id="smooth-mouse-cursor"></a>Smooth mouse cursor | OFXR `smooth_cursor` | flown; option, off | 10-07 | 2.9.30 | redraw on 0.53-0.77 of pairs after the 0011 fix (templates 147 / 145 / 116) | cockpit | dev notes, DCS cockpit ray cursor |
| <a id="optical-flow-resolution-quality-bidirectional"></a>Optical flow resolution, quality, bidirectional | OFXR `nvidia_input_scale`, `nvidia_preset` | shipped settings (R148) | 10-28 | 2.9.31 | a flow preset change re-initialises synthesis: 5.5 s (6.8 s freeze); DCS capped at 45, cadence never switched | F-16 day | dev notes, R148 |
| <a id="quad-views-focus-adapter"></a>Quad Views focus adapter | env `DCSVR_QUAD_FOCUS`, profile field | shipped | 10 | 2.9.30 | flown in every DLSS 5 Quad Views flight since 0.6.x; no own cost verdict | — | [QUAD_FOCUS_ADAPTER.md](QUAD_FOCUS_ADAPTER.md) |

### GO, not yet shipped

Verdict GO or PASS, but the code default is 0 and the app does not write the key. They need a decision and an app
switch (or a default change) before they reach pilots.

| Lever | ini key | Verdict | Date | DCS | Effect (CI) | Scene / aircraft | Evidence |
|---|---|---|---|---|---|---|---|
| <a id="trees-by-limiter-k2-n4-governor"></a>Trees by limiter (K2 / N4 governor) | `[D3D] TreesByLimit` | GO | 12-09 | 2.9.32 | FI −0.089 [−0.142, −0.037], 10 pairs; the trees' RT cost +0.582 [+0.507, +0.656] | pilot FG regime, ramp | `artifacts/motion-study/fg-diag/runs/20261209-1038/readout-block5.r2.md` (the earlier "no loss" read was INVALID) |
| <a id="vb-pin-at-creation"></a>VB pin at creation | `[D3D] BillboardPinAtCreation=1` | GO (bench 12-08, live 12-09) | 12-09 | 2.9.32 | FI −0.498 [−0.633, −0.363], 12/12; RT −0.49; DCS GPU use +7.25 points | heavy, FG off, CPU-bound | `artifacts/motion-study/fg-diag/runs/20261209-1605/readout-refly-vbpin.md` |
| <a id="cum-ramp-set-v2-pack-prefilter-worker"></a>cum_ramp (set v2: pack + prefilter + worker) | set: `BillboardPack` + `BillboardPrefilterCache` + `DcsTransportWorker` | GO (headroom under the FG cap) | 12-10 | 2.9.33 | RT −0.432 [−0.526, −0.339]; DCS GPU busy −0.507 [−0.551, −0.463] ms/frame; FI −0.028 (capped, 3X 100 %); 12/12 | F-4E ramp, pilot FG regime | `artifacts/motion-study/fg-diag/runs/20261210-1328/readout-block5.md` |

## NO-GO (strong evidence)

Closed on evidence about DCS.

| Lever / idea | ini key | Verdict | Date | DCS | Effect / evidence | Scene | Evidence |
|---|---|---|---|---|---|---|---|
| <a id="f9-water-sample-merge"></a>F9 water sample merge | `[Water] MergeWaterSample` (robust/water-merge, found by content) | NO-GO (not exact) | 12-11 | 2.9.33 | DCS's water frustum is not always inside the main one: 2734 of 2852 instrument lines outside (views 0/1 min clearance −70 / −61 m, focus views 2/3 never inside); observe mode 3: merge_ok 300, outside 5180; mode 1 cannot be exact on this scene. Timing not judged (exactness first, pre-registered) | heavy_germany_f4, FG off, CPU share 1.00 | `artifacts/motion-study/fg-diag/runs/20261211-0237/readout-water-heavy.md` |
| <a id="terrain-lookup-replacement-ours-vs-dcs-s-own"></a>Terrain lookup replacement (ours vs DCS's own) | terrab mode 1 vs 2 | KILL | 12-10 | 2.9.33 | ours slower per call: +42.1 µs [+27.7, +56.4], 3 pairs, 18,114 calls per start; worst frame worse in every pair | — | `artifacts/motion-study/fg-diag/runs/20261210-1242/readout-terrab.md` |
| <a id="free-cadence-slots-a2-as-built"></a>Free cadence slots (A2), as built | OFXR `free_cadence` (patch 0160) | harmful as built (readout NOT RESOLVED) | 12-10 | 2.9.33 | real frames −33.1 / −33.2 %; lead +24.8 / +24.4 ms p50 (KILL limit +15). Planner defect: the game held 15-20 ms in xrEndFrame and the one-ahead wait was ignored. Stays 0. Model had predicted +15.4 % | C B B C, 4 starts | `artifacts/audit-2026-12-10/a2slots-1040/FINDINGS.md`; `artifacts/motion-study/fg-diag/runs/20261210-1040/readout-block3.md` |
| <a id="submit-thread-l2-fg-off"></a>Submit thread (L2), FG off | `[D3D] SubmitThread` | NO-GO at FG off | 12-09 | 2.9.32 | FI +0.439 [+0.290, +0.589]; RT +0.464; 12 pairs | heavy, FG off | `artifacts/motion-study/fg-diag/runs/20261209-1038/readout-block5.r2.md` (FG-on arm: see NO-GO weak) |
| <a id="vram-trim-at-fly-180-s"></a>VRAM trim at FLY +180 s | dxgi trim | KILL | 12-09 | 2.9.32 | 0 MB freed (17333→17333), control flat; the trim call took 46.8 ms | — | `artifacts/motion-study/fg-diag/runs/20261209-1238/readout-block3.md` |
| <a id="black-box-shipped-on-g3"></a>Black box shipped on (G3) | `[Diag] BlackBox` | KILL | 12-08 | 2.9.32 | self cost 72.7 µs/frame (71.3-74.5 in 34 windows), limit 20 µs | instrument arm | `artifacts/audit-2026-12-09/gonogo/VERDICTS.md` 1a |
| <a id="g-buffer-terrain-recorder-b1"></a>G-buffer terrain recorder (B1) | — | NO-GO | 12-08 | 2.9.32 | net 0.887 µs per item vs 1.6 µs threshold; 16 windows, 7,633 frames | — | same 1a |
| <a id="guard-route-a"></a>Guard route A | — | NO-GO | 12-08 | — | 0.206 µs vs 0.10 target, 5/5 clean | bench | same 1b |
| <a id="map-instead-of-updatesubresource-a6"></a>Map instead of UpdateSubresource (A6) | — | NO-GO | 12-08 | — | +6..+22 % slower, twice; images identical; repeat on a quiet PC | bench | same 1b |
| <a id="glare-at-half-allocation"></a>Glare at half allocation | — | FAIL on hardware | 12-08 | — | 0.5-1.7 % of bilinear samples differ on the RTX 5090 | bench | same 1b |
| <a id="reference-instead-of-copy-a3"></a>Reference instead of copy (A3) | — | NO-GO (copies also bound by OpenXR rules) | 12-08 | 2.9.32 | 0.221 ms live vs 0.4 threshold | — | same 1a |
| <a id="move-xrendframe-work-a4"></a>Move xrEndFrame work (A4) | — | NO-GO | 12-07 | 2.9.32 | share 0.0 / 3.9 / 1.2 % in three versions | — | same 1c |
| <a id="nr-guide-cache-sharing-g"></a>NR guide cache sharing (G) | — | NO-GO | 12-08 | 2.9.32 | 12.4 MB | — | same 1c |
| <a id="command-list-release-off-the-render-thread-n2"></a>Command-list release off the render thread (N2) | — | NO-GO | 12-07 | 2.9.32 | the cost returns elsewhere, ×1.6 | — | `artifacts/final-audit-2026-12-06/N_SMALL_RT2_REVIEW.md` |
| <a id="ofxr-submit-off-the-render-thread-submit-2"></a>OFXR submit off the render thread (SUBMIT #2) | — | NO-GO | 12 | 2.9.32 | it is work, not wait | — | `artifacts/audit-2026-12-10/reopen/PLAN.md` §1 |
| <a id="empty-indirect-draws-skip-at-the-d3d-call"></a>Empty indirect draws, skip at the D3D call | — | NO-GO | 12-06 | 2.9.32 | the call costs 0.01-0.03 µs per draw → ~0.01 ms/frame RT (`instrument=OK`); the time is in binder, setupParams and FX Apply before the call. GPU side not measured (see weak W-6) | F-14B ramp | `artifacts/empty-draws/REPORT.md` |
| <a id="same-frame-vt-8-skip-with-a-cpu-proof"></a>Same-frame vt[8] skip with a CPU proof | — | NO-GO (timing proof) | 12-06 | 2.9.32 | proof p50 1.6-1.9 ms, first draw 25-110 µs after the Parse dispatch; ready 0 times in ~1,700 chains | F-14B ramp, F-16 low | `artifacts/empty-draws/REPORT.md` |
| <a id="cascade-cache-exact"></a>Cascade cache (exact) | `[Model] CascadeCache` (off) | NO-GO | 12-06 | 2.9.32 | ON costs +0.03..+0.08 GPU (6/6 pairs), reuse 5 %; refusals are 1-ULP jitter plus a sun step every ~6.9 s. Earlier R55 (10-17, 2.9.30): +2.85 fps but 0.16 % of texels flip | — | `artifacts/nogo-audit-2026-12-06/NOGO_AUDIT.md` §4 |
| <a id="shadow-recorder-probe-repeats"></a>Shadow recorder probe repeats | `RecorderDetail` | closed | 12-06 | 2.9.32 | 36 windows `probes 0`; only the F-14B logged | F-14B Afghanistan | same §8 |
| <a id="focustwin"></a>FocusTwin | `[Suite] FocusTwinTapBaseline` | shelved | 11-11 | 2.9.31 | tee 0.42 ms per pass (0.85 per frame) vs ceiling 0.9; never engages on 2.9.31 | — | `native/dcsqvcull/FOCUS_TWIN_RETEST.md` |
| <a id="culling-threads-b7-partitionboost"></a>Culling threads (B7, PartitionBoost) | — | NO-GO | 12-05 | 2.9.32 | collect_ms per quad 3.007 vs 2.974, 45 windows | — | `artifacts/audit-2026-12-10/reopen/PLAN.md` §1 |
| <a id="fx-apply-skip-a3-overnight"></a>FX Apply skip (A3 overnight) | — | NO-GO | 11-11 | 2.9.31 | the check costs 1.1-1.3 ms vs a ~0.1 ceiling | — | dev notes, overnight 11-11 |
| <a id="nested-shadow-lists-a6"></a>Nested shadow lists (A6) | — | NO-GO | 11-11 | 2.9.31 | −0.042 ±0.084, 8 pairs | — | same |
| <a id="zero-coverage-instances-b6"></a>Zero-coverage instances (B6) | — | closed | 11-11 | 2.9.31 | 3.3 % of instances is the ceiling | — | same |
| <a id="fastgs-tree-broadcast-r53"></a>FastGS tree broadcast (R53) | `[D3D] FocusBroadcast=2` | NO-GO (key retired) | 10-17 | 2.9.30 | F2 G-buffer +0.10, period +0.07, F1 +0.06; early-Z lost (periphery PS 1.25 M→10 M) | Germany F1/F2 | dev notes, R53 |
| <a id="r45-rank-1"></a>R45 rank 1 | — | NO-GO | 10-16 | 2.9.30 | zero coverage 1.4-2.8 % of instances | F2 | dev notes, R45 |
| <a id="conformal-hud-v2-r103-r105"></a>Conformal HUD v2 (R103 / R105) | OFXR 0057 | NO-GO | 10-20 | 2.9.30 | the learner freezes in fast rolls; DCS's HUD runs on a 20 Hz clock | — | dev notes, R103 / R105 |
| <a id="vrs-r138-r141"></a>VRS (R138 / R141) | `[Suite] VrsProbe` | closed (lossy, pilot decision) | 10-25 | 2.9.30 | focus 2x2 −1.54 ±0.27; ring −0.44..−0.49; PSNR ~28 vs a 42 floor; 96 ABBA blocks | — | dev notes, R138 |
| <a id="skip-hidden-water-mode-1"></a>Skip hidden water, mode 1 | `[Water] SkipHiddenWater=1` | NO-GO | 12 | 2.9.32 | module A/B, 8 pairs | — | `artifacts/audit-2026-12-10/reopen/PLAN.md` §1 |
| <a id="spread-in-cascades"></a>Spread in cascades | — | NO-GO | 12-03 | ~2.9.32 | 51.8 draws/frame, ceiling ≤ 0.10 ms | — | same |
| <a id="shadow-crown-sort-below-dash-plane-focus-core-ex"></a>Shadow crown sort, below-dash plane, focus-core exclusion, invariant dispatches, R16, grass, BC4, non-indexed buildings | — | NO-GO | 12-02/03 | ~2.9.32 | bench with DCS's real shaders, or census | — | `artifacts/perf-audit-2026-12-02/FINAL.md` |
| <a id="per-eye-single-pass-prototype-all-families"></a>Per-eye single pass prototype (all families) | dev branch (archived) | parked | 11-19 | n.s. | frame +0.09 ±0.04 slower (16 pairs) low flight; forest + buildings +0.10 on the ramp (F1 variant: see weak W-12) | ATMOSX | dev notes, 0.7 plan |
| <a id="cockpit-mask-fence-flush-c4-late-shadow-budget-c"></a>Cockpit-mask fence flush (C4), late shadow budget (C5) | — | NO-GO | 12 | 2.9.32 | code reading + 391 sessions; ceiling 0.05 ms | — | `artifacts/audit-2026-12-10/reopen/PLAN.md` §1 |
| <a id="3x-exit-thresholds-0-90-0-99"></a>3X exit thresholds 0.90 / 0.99 | OFXR cadence | no default change | 11-24 | n.s. | replay of 44 logs (94-96 % agreement): 3X 45→32 % but more late frames | pilot flights | dev notes, FG cadence R5 |
| <a id="left-right-periphery-in-one-pass-real-pairing"></a>Left + right periphery in one pass (real pairing) | `[Views] LrPeriphery` pairing (lrp S1-S8) | NO-GO (S9 verify: partly refuted, NO-GO stands) | 12-10 | 2.9.33 | 0.10-0.17 ms gross, ~0-0.07 net vs a 1.0 ms criterion; the G-buffer recorder already records 99.8 % | — | `artifacts/audit-2026-12-09/lr-periphery/VERIFY-S9.md` |
| <a id="foveated-fg-lower-flow-resolution-or-skip-flow"></a>Foveated FG: lower flow resolution or skip flow | — | NO-GO (NVIDIA) | 12-03 | ~2.9.32 | the 3.76 ms per pair is the optical-flow unit wait (3.41); DCS frame unchanged | — | dev notes, FG cadence R5 |
| <a id="fast-composition"></a>Fast composition | OFXR 0033 `fast_composition` | off | 10-19 | 2.9.30 | +0.7 ms RT for −0.04 GPU | — | dev notes, OFXR 0029-0033 round |
| <a id="content-time-fraction-slot-content-time"></a>Content-time fraction / slot content time | OFXR 0037 / 0039 | not enabled | 10-19 | 2.9.30 | offline: fixed k/N gives the lowest image error | offline | same |
| <a id="occlusion-aware-level-2"></a>Occlusion-aware level 2 | OFXR 0030 `nvidia_occlusion_aware` | worse | 10 | 2.9.30 | worse on a still canopy over a moving world | — | same |
| <a id="fg-low-light-variants-ofxr-0140-nvidia-low-light"></a>FG low-light variants (OFXR 0140 `nvidia_low_light`, colour checks, still guard, bidirectional flow) | — | NO-GO | 11-29 | n.s. | neutral (−2 %) / +3..+18 % / +6..+62 % / +4..+17 % worse on real triplets | dusk | dev notes, FG low light 11-29 |
| <a id="fg-aircraft-cover-focus-mv"></a>FG aircraft cover / focus MV | OFXR 0130 `dcs_motion_cover` | NO-GO as default | 11-26 | n.s. | night orbit no gain; day mixed | — | dev notes, cockpit space / FG cover |
| <a id="exact-building-shader-rewrites"></a>Exact building shader rewrites | `[ShaderExact]` | NO-GO | 11-18 | n.s. | bit-identical, no measurable gain | ATMOSX | `artifacts/gpu-review/SUMMARY.md` |
| <a id="early-d3d11-redundant-state-filter-peer"></a>Early D3D11 redundant-state filter (peer) | — | rejected | 10 | 2.9.30 | −3..−5 % end to end | — | engine research notes, candidates table |
| <a id="timer-resolution-rt-isolation-more-culling-threa"></a>Timer resolution, RT isolation, more culling threads (peer) | — | rejected | 10 | 2.9.30 | no gain, measured | — | same |
| <a id="power-plan-high-performance-peer"></a>Power plan High performance (peer) | — | rejected | 10-08 | 2.9.30 | −0.3 % (49.86 vs 49.72 fps), 14 blocks | — | same |
| <a id="material-cb-upload-skip-peer"></a>Material CB upload skip (peer) | — | rejected | 10 | 2.9.30 | 2.0 % repeats; fps −0.18 % | — | same |
| <a id="main-thread-pacer-mwaitx-peer"></a>Main-thread pacer MWAITX (peer) | — | parked off | 10 | 2.9.30 | fps −0.74 ±1.61 | — | same |
| <a id="flush-at-pass-boundaries-peer"></a>Flush at pass boundaries (peer) | `[Model] PassFlush` | rejected | 10-10 | 2.9.30 | fps −10.19 ±2.50 | — | same |
| <a id="parallelupload-gbufferbatching-peer"></a>ParallelUpload + GBufferBatching (peer) | — | rejected | 10-09 | 2.9.30 | fps −11.31 ±4.22, 8/8 negative | — | same |
| <a id="g-buffer-instancing-r13"></a>G-buffer instancing (R13) | `GBufferBatching` | exact, no gain, parked | 10 | 2.9.30 | — | — | same |
| <a id="direct-upload-into-mapped-pages-r16"></a>Direct upload into mapped pages (R16) | `[Model] DirectUpload` | exact, no gain, parked | 10-09 | 2.9.30 | — | — | same |
| <a id="forward-transparent-recorder-s0-r21"></a>Forward / transparent recorder S0 (R21) | `[Suite] ForwardRecCount` | NO-GO | 10-10 | 2.9.30 | ModelMaterialMT only 0.63 / 1.16 ms of 2.6-3.6 ms | F2 | same |
| <a id="frame-start-drain-deferred-release-earlier-culli"></a>Frame-start drain, deferred release, earlier culling start, terrain per-LOD rescans, binder memo (R8 C2), instance-visibility rewrite (≤ 0.254 ms), glass shadow casters (0/frame), tighter casters, height-map caching (peer) | — | rejected / closed | 10 | 2.9.30 | see the peer table rows | — | same |
| <a id="gpu-gap-starvation-gpu-dedup-content-id-uav-over"></a>GPU-gap starvation; gpu_dedup content id; UAV overlap; peripheral LOD ×0.5 (R26, peer) | `[Model] PeripheralLodScale` | NO-GO | 10-11 | 2.9.30 | LOD ×0.5 lossy: 0.70 ms, +4.55 % fps, PSNR 27-30; UAV overlap unprovable (ceiling 0.43) | F-4E Germany F2 | same |
| <a id="forest-hidden-settings-cheaper-shader-variants-r"></a>Forest hidden settings; cheaper shader variants (R27 / R28, peer) | — | NO-GO | 10-11 | 2.9.30 | no exact route ≥ 0.3 ms (calcoffsets: see weak W-15) | offline | same |
| <a id="leader-lead-at-fixed-2x"></a>Leader lead at fixed 2X | OFXR `leader_lead_fixed` (patch 0131) | NO-GO as default | 11-28 | n.s. | flown: arms, no gain; kept behind `leader_lead_fixed=0` | pilot flight | dev notes, 0.7.3 release |
| <a id="turbo-mode"></a>Turbo mode | Quad Views `turbo_mode` | NO-GO (always written 0) | 10 | 2.9.30 | pose mismatch: old frames shown | — | dev notes |

**Closed by rule or pilot decision, not by measurement:** quadtree per eye with visitor sharing (zone check; it
measured exact ~0.2 ms), LrPairTerrain and pyramid narrowing (zone check), Three views (−0.7..−1.4 GPU but artefacts,
pilot 11-21 / 12-03), DLSS 5 area / B2, forest ×0.5 in the periphery and peripheral LOD (lossy), A3 copies under
OpenXR rules, unpack / driver / system tuning (pilot ruled system tuning out). The October risk rejections (shared flow
inputs 58 MB, per-eye queues, one flush per frame, NGX prewarm, composite as copy, barrier batching, decode in place)
were closed as hazards and never measured ([PERFORMANCE.md](PERFORMANCE.md)).

## NO-GO weak (reopen candidates)

Closed on something other than evidence about DCS, or on evidence from the wrong regime. Each row says what is missing.

| # | Lever / idea | ini key | Closed | DCS | Closed on | Best number | Evidence missing | Evidence |
|---|---|---|---|---|---|---|---|---|
| <a id="w-1-submit-thread-under-fg-l2"></a>W-1 | Submit thread under FG (L2) | `[D3D] SubmitThread` | 12-09 / 12-10 | 2.9.32 / 2.9.33 | +0.44 ms at FG off; the FG-on arm (cum 0810) INVALID (kill race) | est. 1-3 ms under FG | a valid FG-on headroom read; drain batching (1,244 per frame vs < 100) not built | `artifacts/audit-2026-12-10/cum-0810/FINDINGS.md`; `artifacts/audit-2026-12-10/reopen/PLAN.md` §1 |
| <a id="w-2-biased-d3d11-context-lock-b-1-l1-lock-cost-u"></a>W-2 | Biased d3d11 context lock (b.1), L1 lock cost under FG | `[D3D] MtLockBench` | never built; mtlock NO CHANGE 12-10 | 2.9.33 | effort; the probe samples the frame boundary only | est. 1-3.6 ms with FG (bench-derived) | a probe inside the frame; the ring-2 third-mode bench | `artifacts/motion-study/fg-diag/runs/20261210-1403/readout-reopen-mtlock.md` |
| <a id="w-3-terrain-shadow-recorder-trec"></a>W-3 | Terrain shadow recorder (TREC) | `[TerrainRec]` (branch `claude/perf-terrain-recorder-696cbf`) | 12-06 effort → 12-07 modelled floor | 2.9.32 | effort, then a modelled floor (guard + restore ≈ DCS item 0.5-0.8 µs); FG off only, 2 aircraft. ON/OFF cost well measured (+3.56 ±0.06 / +1.88 ±0.09 ms) | floor −0.6..+0.5 ms (F-4E); maybe −0.5..−1 under FG | trim, port to 2.9.33, a measured per-item stock cost on accepted items, an FG-on read | `artifacts/nogo-audit-2026-12-06/NOGO_AUDIT.md` §2; `artifacts/final-audit-2026-12-06/M_TREC_NOGO_CHECK.md` |
| <a id="w-4-empty-indirect-draws-first-closure-4-oracle"></a>W-4 | Empty indirect draws, first closure (4 oracle flights) | `EmptySkip` | 12-06 | 2.9.32 | `flat=0`, `noSub`, staging cap: the oracle never ran on a real chain (superseded by the `instrument=OK` rows above) | ceiling 2.07-2.24 ms RT (all empty draws, gap-based) | none for the D3D call; see W-5 / W-6 for what is left | `artifacts/nogo-audit-2026-12-06/NOGO_AUDIT.md` §1 |
| <a id="w-5-cascade-empty-draw-skip-w1-per-item-before-p"></a>W-5 | Cascade empty-draw skip (W1, per item before preparation) | — | 12-07 | 2.9.32 | tables-only proof does not apply (`orthoCamera=2` in 16/16 chains); 0/16 chains empty; flight ceiling ≤ 0.12 ms from one low flight | ramp 0.58 (c0+c1); ~0 in flight | c0/c1 with > ~100 draws per frame in flight and no aux kernel; a flight with `instrument=OK` and parse coverage 100 % (was 79 %, c0 never seen) | `artifacts/final-audit-2026-12-06/W1_CASCADE_SKIP.md`; `artifacts/empty-draws/REPORT.md` |
| <a id="w-6-gpu-cost-of-empty-indirect-draws-w2-emptyski"></a>W-6 | GPU cost of empty indirect draws (W2, EmptySkip 3) | `[Suite] GpuPassTiming` | never | — | the D3D skip was closed on RT only; EmptySkip2 was inert (INVALID 12-08) | est. 0.1-0.5 GPU | a GPU ablation run | `artifacts/final-audit-2026-12-06/U_MISSED_WINS.md` §2 |
| <a id="w-7-glass-forward-cockpit-recorder-a5"></a>W-7 | Glass / forward cockpit recorder (A5) | `ForwardSplit` | 11-11 | 2.9.31 | the split looked at another cockpit; on 12-03 ForwardSplit did not start (2.9.30 address) | est. 0.03-0.27 ms | a ForwardSplit port to 2.9.33 and one cockpit read | `artifacts/audit-2026-12-10/reopen/PLAN.md` §1 |
| <a id="w-8-derived-focus-culling-a2"></a>W-8 | Derived focus culling (A2) | — | 11-11 | 2.9.31 | ≤ 0.1 ms, "not always exact" | 0.1-0.3 | decoding the ~1 % of records with unknown high bytes | same |
| <a id="w-9-compute-cull-in-the-periphery-a7"></a>W-9 | Compute cull in the periphery (A7) | — | 12-03 | ~2.9.32 | "marginal" + VRAM 29-30 GB | 0.19-0.23 ms GPU, exact | premise stale: block 1 peaked at 24.7 GB (3.8 GB headroom vs +225 MB); small exact levers ship | `artifacts/audit-2026-12-09/gonogo/VERDICTS.md` 1c; `artifacts/final-audit-2026-12-06/U_MISSED_WINS.md` R4 |
| <a id="w-10-mask-replay-tracked-om-targets-n3a"></a>W-10 | Mask replay: tracked OM targets (N3a) | — | 12-07 | 2.9.32 | d3d11 unbinds an RTV without an OM call, 12/12 on WARP | 0.10-0.15 ms RT (est.) | the same check on the real GPU | `artifacts/final-audit-2026-12-06/I_LEVERS.md` N3 |
| <a id="w-11-prefilter-from-notes-one-way-n1"></a>W-11 | Prefilter from notes, one-way (N1) | — | 12-07 | 2.9.32 | "stale notes = inexact" | 0.25-0.35 ms RT (IAGet* 0.98 % RT) | a build: the error is one-way (a wrong reject stays stock, so exact) | `artifacts/final-audit-2026-12-06/I_LEVERS.md` N1 |
| <a id="w-12-per-eye-single-pass-in-f1"></a>W-12 | Per-eye single pass in F1 | — | 11-11 / 12-02 | n.s. | stage-3 0.19 / 0.56 / 0.29 vs a 0.41 gate; the slower prototype was not F1 | 0.3-0.6 ms | an F1 measurement (MFD passes make it hard) | `native/dcsqvcull/PER_EYE_PASS_DESIGN.md`; `artifacts/audit-2026-12-09/gonogo/VERDICTS.md` 1c |
| <a id="w-13-chain-batching-between-cameras"></a>W-13 | Chain batching between cameras | — | 12-03 | ~2.9.32 | effort, "5-8 weeks for ~0.2 ms" | ~0.2 ms | a measured first step | `artifacts/audit-2026-12-10/reopen/PLAN.md` §1 |
| <a id="w-14-front-to-back-sort-index-reorder-e2-e3"></a>W-14 | Front-to-back sort, index reorder (E2 / E3) | — | 10-11 | 2.9.30 | each 0.03-0.35 ms "below gate"; premise "exact GPU levers exhausted" superseded 12-08 | E2 ≤ 0.15-0.22; G-buffer reorder ≤ 0.21-0.35 (not exact); E3 ≤ 0.03 | a live A/B (closed by size alone) | engine research notes, candidates table |
| <a id="w-15-instancemanager2-calcoffsets-parallel-scan"></a>W-15 | `instancemanager2.calcoffsets` parallel scan (R28) | — | 10-11 | 2.9.30 | bit-identical offline, "below gate" | ≈ 0.21 ms | a live A/B | same |
| <a id="w-16-recorder-gpu-cost-r26"></a>W-16 | Recorder GPU cost (R26) | — | 10-11 | 2.9.30 | "below gate" | ≤ 0.22 ms GPU | a live A/B | same |
| <a id="w-17-small-cpu-candidates-closed-by-gate-fx-appl"></a>W-17 | Small CPU candidates closed by gate: FX Apply same-pass fast path (R14 L4), G-buffer texture skip (R14 L3), per-view CB upload skip (R9 C2, 36 % identical), R8 terrain small set | — | 10-08/10 | 2.9.30 | "below gate" / "below the measurement floor" | R8 set 0.5-1 ms in total | live A/Bs with today's rig (MDE ~0.2 ms) | same |
| <a id="w-18-srv-identical-tail-trim-r3-n5"></a>W-18 | SRV identical-tail trim (R3 / N5) | `[Model] SrvTailTrim`, `[Suite] SrvSpanCount` | OPEN (r12 12-11, pre-registered open >= 0.3): build the SrvTailTrim research payload, then its verify + ABBA | 2.9.33 | srvspan read in flight (5 s, CPU-bound heavy start): 23025 setShaderResources calls/frame, 72953 slots bound, identical tail 31306/frame, share 0.429 (stage 0: 62.3 %, stage 4: 24.5 %); cost model 45.4 ns/call + 9.48 ns/slot (R² 0.03) | est. 0.2-0.6 ms (not measured) | build + verify + ABBA | `artifacts/motion-study/fg-diag/runs/20261211-0405/readout-reopen-sfilt.md`; `artifacts/final-audit-2026-12-06/U_MISSED_WINS.md` R3 |
| <a id="w-19-culling-join-tail-r15-f3"></a>W-19 | Culling join tail (R15 F3) | `[Suite] JoinTailCount` | NOT RESOLVED (r12 12-11, instrument): the suite ran with JoinTailCount=1 but the counter skipped itself: "GraphicsCore collect wait loop differs" on 2.9.33 | 2.9.33 | 2.9.30 read: 0.022 ms/frame mean (p95 0.174, max 0.449) vs a 0.2 ms gate | 0.022 ms (2.9.30) | re-anchor the counter to 2.9.33 GraphicsCore, then one suite read | `artifacts/motion-study/fg-diag/runs/20261211-0405/readout-reopen-sfilt.md` |
| <a id="w-20-dx12-vulkan-port-r137-d3d11on12-probe-p0"></a>W-20 | DX12 / Vulkan port (R137, D3D11On12 probe P0) | — | 10-25 | 2.9.30 | effort, 17-37 engineer-months; ED building Vulkan is a valid side reason | est. +3-10 % fps | a P0 device-swap probe | dev notes, R137 |
| <a id="w-21-ofxr-busy-refusal-fixes"></a>W-21 | OFXR busy-refusal fixes | OFXR 0145 / 0146 | 12-06 kept off | 2.9.32 | "0 busy refusals in clean flights" | smoothness, not ms | premise wrong: rig arms 3-58 and pilot flights 23-394 busy refusals; a flight with the diagnostic keys | `artifacts/nogo-audit-2026-12-06/NOGO_AUDIT.md` §5 |
| <a id="w-22-parallel-eye-synthesis-x6"></a>W-22 | Parallel eye synthesis (X6) | OFXR 0038 `parallel_eye_synthesis` | 12-05 | 2.9.32 | across launches, 72 Hz, a different 3X regime | pair 0.8-1.3 ms sooner | an in-start A/B at the pilot's Hz | `artifacts/nogo-audit-2026-12-06/NOGO_AUDIT.md` §9 |
| <a id="w-23-reclaim-window-20-s"></a>W-23 | Reclaim window 20 s | — | 12-07 | 2.9.32 | "stutters", estimate only (30 vs 60 ms in two files) | — | a measured hitch | `artifacts/audit-2026-12-09/gonogo/VERDICTS.md` 1c |
| <a id="w-24-no-exact-vram-lever"></a>W-24 | "No exact VRAM lever" | (branch `perf/f9-vram-keys`) | — | — | premise superseded | — | the VRAM census on 2.9.33 | `artifacts/audit-2026-12-10/reopen/PLAN.md` §1 |
| <a id="w-25-one-image-per-slot-instead-of-copies-a3-vra"></a>W-25 | One image per slot instead of copies (A3 VRAM) | — | 12-08 | 2.9.32 | swept under the A3 copy NO-GO | −310 MB | its own verdict | `artifacts/audit-2026-12-09/gonogo/VERDICTS.md` 1a |
| <a id="w-26-terrain-out-of-pass-chain-n7-w4-no-own-func"></a>W-26 | Terrain out-of-pass chain (N7 / W4); "no own function ≥ 0.3 ms" (A3) | — | 12-06 | 2.9.32 | the profile prints only rows > 0.45 %: 7.4 % of the payload unnamed | N7 ceiling 3.5 ms (probably ~0); payload 2.0 ms unnamed | a full symbolized profile (branch `diag/rt-measure`, `[Profile] Payload=1`) | `artifacts/nogo-audit-2026-12-06/NOGO_AUDIT.md` §9.1 |

## Not resolved / parked / invalid

No verdict yet, or the run did not count.

| Lever | ini key | State | Date | DCS | Numbers so far | Evidence |
|---|---|---|---|---|---|---|
| <a id="split-filter-net-effect-w3"></a>Split filter, net effect (W3) | `[D3D] SplitFilter` | NOT RESOLVED (r12 12-11, valid run: A/A 20.68/20.79, CPU share 0.99, 12/12 clean pairs): FI ON−OFF +0.076 ms, one-sided 95 % [−0.046, +0.198] (PASS needs upper < +0.15, KILL lower > 0); RT +0.05 [−0.08, +0.18]; DCS GPU use −9.64 points [−10.08, −9.19]. FG regime (REPORT, 4 pairs): GPU busy −1.88 ms/frame, ft p95 −6.30 ms, cadence 3X both arms | 12-11 | 2.9.33 | own cost 0.33 ms; +3.3 % RT in a dense ATMOSX scene (11-23); earlier INVALID ×3 (12-10) | `artifacts/motion-study/fg-diag/runs/20261211-0405/readout-reopen-sfilt.md`; earlier `-20261210-1319/`, `-1502/`, `-1624/` |
| <a id="cum-heavy-pack-prefilter"></a>cum_heavy (pack + prefilter) | set | NOT RESOLVED: "exact, not slower" | 12-10 | 2.9.33 | FI −0.006 [−0.108, +0.095]; RT +0.002; 12/12 pairs; DCS GPU use −3.297 points [−3.625, −2.968], GPU busy −0.667 ms/frame | `artifacts/motion-study/fg-diag/runs/20261210-1426/readout-block5.md` |
| <a id="vbgate-trees-vb-hook-by-limiter-gate"></a>vbgate (trees / VB hook by limiter gate) | `[D3D] TreesByLimit` gate | NOT RESOLVED (r12 refly 12-11): vg_cpu 5 judged pairs < 6 (4 windows dropped: user input at 03:26 / 03:31), gate engaged 6/6 ON blocks; vg_dlss PASS non-inferior (gate never engaged, as expected); vg_fg not flown (DCS render-thread stall at the first frames, rig abort). r10 12-10: vg_cpu PASS non-inferior with 0/8 engaged, vg_dlss PASS | 12-11 | 2.9.33 | vg_cpu FI −0.440 ms, one-sided 95 % [−0.685, −0.195] (5 pairs; RT −0.42, DCS GPU use +4.97 points, GPU busy +0.66 ms/frame); vg_dlss FI −0.107 [−0.242, +0.029] (8 pairs) | heavy, FG off | `artifacts/motion-study/fg-diag/runs/20261211-0312/readout-vbgate.md`; r10: `-20261210-0900/` |
| <a id="l1-lock-probe-mtlock"></a>L1 lock probe (mtlock) | `[D3D] MtLockBench` | NO CHANGE (report only; cannot close the lever, see W-2) | 12-10 | 2.9.33 | cold pair median 20 ns = FG-off reference; ceiling 0.00 ms/frame | `artifacts/motion-study/fg-diag/runs/20261210-1403/readout-reopen-mtlock.md` |
| <a id="cum-move-set-v2-moving-fg-on"></a>cum_move (set v2, moving, FG on) | set | NOT RESOLVED | 12-10 | 2.9.33 | FI −0.118 [−0.302, +0.066]; RT −0.280 [−0.641, +0.081]; 12 pairs, sd 0.90 | `artifacts/motion-study/fg-diag/runs/20261210-1132/` |
| <a id="cum-ramp-0810"></a>cum_ramp 0810 | set | INVALID (submit window engaged) | 12-10 | 2.9.33 | — | `artifacts/audit-2026-12-10/cum-0810/FINDINGS.md` |
| <a id="submit-0731"></a>Submit 0731 | `[D3D] SubmitThread` | INVALID (A/A −1.07 ms: agents' test load on the PC) | 12-10 | 2.9.33 | — | `artifacts/motion-study/fg-diag/runs/20261210-0731/readout-block5.md` |
| <a id="a2scout"></a>a2scout | — | STOP ×2 (pinned at 2X) | 12-10 | 2.9.33 | model +11.7 / +15.4 % | `artifacts/motion-study/fg-diag/runs/20261210-0700/`, `-1003/` |
| <a id="trim2-far-depth-a2slots-block-3-0700-1003"></a>trim2, far depth, a2slots (block 3, 0700 / 1003) | — | NO DATA | 12-10 | 2.9.33 | far depth fdpair: PILOT CHECK (0631) | `artifacts/motion-study/fg-diag/runs/20261210-0631/readout-refly-fardepth-fdpair.md` |
| <a id="stereo-nr-in-place-block-4-repeat"></a>Stereo NR in place (block 4 repeat) | stereonr | NO DATA | 12-10 | 2.9.33 | GO stands from 12-09 | `artifacts/motion-study/fg-diag/runs/20261210-0641/readout-block4.md` |
| <a id="2-9-33-verify-terrain-proof"></a>2.9.33 verify / terrain proof | — | verify FAIL ×2 then PASS (0710); terrproof FAIL ×2 then PASS (1031). Compatibility, not levers | 12-10 | 2.9.33 | — | `artifacts/motion-study/fg-diag/runs/20261210-0608/` … `-1031/` |
| <a id="r12-verify-2-9-33"></a>r12 verify on 2.9.33 | trial-r12 (bc02bccf) | PASS (both arms; first try 0201 not flown: the rig refused an unlegged restart schedule, fixed in fly-r12-lib) | 12-11 | 2.9.33 | resolver 9 modules verified, 0 refused; S6 scene layout and OverlayCpu by content; Prefilter cache written; Cheeky worker 289 lines with evaluations (max 90/s); OFXR sharp_composition=0, free_cadence unset; CPU Opt `sound=on(by=content)` (vsound arm); a mission restart re-creates only ~19 % of the billboard VBs (29 of 155: VB pin cannot be A/B'd across restart legs) | — | `artifacts/motion-study/fg-diag/runs/20261211-0206/readout-verifyr12.md` |
| <a id="r12-rc-robustness-smoke"></a>r12 RC robustness smoke (rcsmoke) | trial-r12 | NOT RESOLVED: INVALID ×2, rig cause, not DCS: the F10 map visit of the mission writes no perf line and trips the rig's frozen rule (3 × PerfIntervalSec); the second try's 20 s interval around the visit tripped it again when switched back to 2 s | 12-11 | 2.9.33 | in the leg flown each time: flying, perf, Cheeky worker evaluations, no refusal, no fault; no restart reached; A1 worker across starts stays open | — | `artifacts/motion-study/fg-diag/runs/20261211-0224/`, `-0231/readout-rcsmoke.md` |
| <a id="r12-stock-vs-all"></a>r12 stock vs all (engine as shipped vs its kill switch) | trial-r12, `[Hotkeys] Toggle` | REPORT (valid: A/A 19.73 / 19.71, CPU share 1.00, 8/8 clean pairs, engine state confirmed per block; first try 0450 INVALID: the rig skipped key steps without -AllowInput, fixed in fly-r12-lib) | 12-11 | 2.9.33 | heavy, FG off, DLSS 5 off: frame interval ON−OFF −6.766 ms, 95 % CI [−7.010, −6.522] (about 26.0 → 19.3 ms, +35 % fps); DCS GPU busy −2.988 ms/frame [−3.032, −2.944]; DCS GPU use +8.83 points [+8.30, +9.36]. Not in the kill switch: CPU Opt, Cheeky, OFXR, Quad Views | `artifacts/motion-study/fg-diag/runs/20261211-0500/readout-stockall.md` |
| <a id="r12-startup-stall"></a>r12 start-up stall (DCS stops at the first frames) | trial-r12 | NOT RESOLVED (5 of 17 r12 starts on 12-11; 0 in 244 earlier rounds; 2 of 2 a2engage starts, 1 of 2 soak starts): DCS stops after 2-3 frames (render thread 6.8 s per frame then nothing), the autostart never reaches FLY. Pimax server: "wait rendering complete event failed: 258" every 500 ms (the app's GPU work never completes, GPU 5 %). Two dumps (0440, 0555) with the same stacks: the OFXR presenter thread inside the Pimax runtime's xrEndFrame (libPVRClient64 → d3d11 → nvwgf2umx) right after presenter_transition 412 (the steady-2X re-present of the held copy, patch 0138; the third dump, soak 0603, after a 406 instead, so the re-present path is not required); the DCS render thread inside nvwgf2umx through d3d11 at the same offsets in both; the main thread on a condition variable in OFXR (app_wait_frame). vbgate vg_fg hung with the same 412 → end_frame log. Hypothesis for the developer (not tested): the 412 re-present at start-up, when DCS's first frames take seconds, submits through the runtime while the render thread is inside the same D3D11 device; common to all three dumps: the presenter's submission into the Pimax runtime (libPVRClient64 → d3d11 → nvwgf2umx) never returns while the DCS render thread is in the driver during DCS's multi-second first frames. vg_cpu 0306 (FG off, DLSS 5 off, no OFXR flight log) also stalled, with no dump, so OFXR is not shown to be the only path | 12-11 | 2.9.33 | — | `artifacts/fable-audit-2026-12-07/live/dumps/` (3 dumps, stacks-0440.txt, stacks-0555.txt, stacks-0603.txt), runs `20261211-0305`, `-0312` (vg_fg), `-0440`, `-0555`, `-0603` |
| <a id="r12-vbpin-packed"></a>vbpin with Packed distant trees (r12) | `[D3D] BillboardPinAtCreation=1` + `BillboardPack` | NOT RESOLVED, not flown: the pre-registered in-start ABBA (restart legs) cannot work, the pin acts only at VB creation and a mission restart re-creates 29 of the 155 billboard VBs (r12 verify 0206 pin_legs); an across-start design with 12 pairs needs about 24 DCS starts | 12-11 | 2.9.33 | 2.9.32 pin with packing off: GO, FI −0.498 ms | `artifacts/motion-study/fg-diag/runs/20261211-0206/readout-verifyr12.md` (pin_legs) |
| <a id="r12-sharp-hud-f16"></a>r12 Sharp HUD on 2.9.33 (F-16) | `[Perception] SymbologyExport`, OFXR `hud_symbology=1` | SMOKE PASS: render point hooked, 11862 commits with views present 44208, no symbology fault, no refusal, 114 perf lines (fps median 45.0, min 42.8, FG on), clean exit | 12-11 | 2.9.33 | overflow 0; alpha valid 0 (alpha unused, as known from R96) | `artifacts/motion-study/fg-diag/runs/20261211-0521/readout-sharphud.md` |
| <a id="r12-night-rc-kola"></a>r12 night / low-light RC start (Kola F-14B night) | pilot profile: FG, DLSS 5 + transport worker, EdgeRepair, auto exposure, colour mode 2 | SMOKE PASS (refly 0543): repair parts running, 16 "applied" lines (last 67041 applied, 0 skipped), worker 375 lines 0 failures, 157 perf lines fps median 45.0 min 38.9, no refusal, no fault, clean exit. First try 0529 INVALID (instrument): the reader's applied line needs [DLSS] Instrument=1, not set; that start's own summary showed applied=66997, faults=0 | 12-11 | 2.9.33 | low light gate open all flight (scene level about 0.0005) | `artifacts/motion-study/fg-diag/runs/20261211-0543/readout-nightrc.md`; `-0529/` |
| <a id="r12-ofxr-0219-free-cadence"></a>OFXR 0219 free cadence (engage check, then A/B vs adaptive 2X) | OFXR `free_cadence_slots` B config, patch 0219 | NOT RESOLVED: INVALID ×2 (0440, 0555), both the r12 start-up stall before FLY (no window flown, so no engage verdict and the A/B was not flown). Both: OFXR presenter_transition 412 (steady-2X re-present, patch 0138) then the presenter's internal_end_frame never returns | 12-11 | 2.9.33 | — | `artifacts/motion-study/fg-diag/runs/20261211-0440/`, `-0555/`; dumps in `artifacts/fable-audit-2026-12-07/live/dumps/` |
| <a id="r12-ofxr-0219-engage-1025"></a>OFXR 0219 engage (a2engage, clean start 11:06) and the cause of its lock | OFXR `free_cadence=1`, `free_cadence_slots=1`, patch 0219 | LOCKED (readout_a2engage: fps 30.17, 3X share 0.99, 0 fall-backs in clean windows; the 12:06 arm is the start-up stall). Offline cause: the planner paired each xrEndFrame with an xrWaitFrame in call order, and DCS's first wait is for a frame it never ends (own wait second outstanding at every xrEndFrame, on this start and on the 12-10 1040 B and C arms), so every sample spanned a frame more: need 76.1 ms logged (record 40 a=7) against 56.6 ms of the frames' own spans; with the trim floor the told time sat 95 ms past the wait and two one-ahead frames took 95 - 31 (release) = 65 ms, N = 3 every frame. Fix OFXR 0222 (Planner::own_wait, branch `fix/ofxr-0219-lock`): offline open loop on the start's own calls gives the logged need as flown (median diff 0.07 ms) and the frames' own with 0222 (0.00 ms); closed-loop replay 35.5-42.1 fps, 3X 0.14-0.50 depending on the display offset it assumes (the replay never reproduces the lock fully). 2X fits: adaptive 2X C arm 43.3 fps (12-10), this start GPU load 0.53-0.56 and render thread p50 15.5 ms at 30 fps. Not flown with 0222 | 12-11 | 2.9.33 | — | `artifacts/motion-study/fg-diag/runs/20261211-1025/` (readout-a2engage.md, arm `a2engage_a2e_b_1211-1106_off`); `tools/fgpace/test_callreplay_own_wait.py`, fixture `tools/fgpace/fixtures/a2engage-20261211-1106.calls` |
| <a id="r12-rc-soak"></a>r12 RC soak (45-60 min, 3 legs) | trial-r12, pilot profile | NOT RESOLVED: INVALID ×2. 0603: the r12 start-up stall (dump 0603). 0609: DCS left the run at the main menu right after the OpenXR session reached READY (dcs.log ends there, no Windows application error event, no module log yet); cause not found | 12-11 | 2.9.33 | — | `artifacts/motion-study/fg-diag/runs/20261211-0603/`, `-0609/` |
| <a id="lrp-ceiling-periphery-one-pass-culling"></a>lrp ceiling (periphery one pass, culling) | `[Views] LrPeriphery=2` | GO-TO-BUILD (a ceiling, not exact); the pairing that would realise it is NO-GO | 12-09 | 2.9.32 | FI −1.440 [−1.589, −1.290], 8 pairs; world only −1.464 (4 pairs) | `artifacts/motion-study/fg-diag/runs/20261209-1307/` |
| <a id="lrp-objects-only-lrp-o"></a>lrp objects only (LRP-O) | — | never flown | — | — | −0.65..−0.75 predicted | `artifacts/audit-2026-12-10/reopen/PLAN.md` §2 |
| <a id="lrp-exit-check"></a>lrp exit check | — | NOT RESOLVED ×2, then lrp-exit3 PASS | 12-09 | 2.9.32 | — | `artifacts/motion-study/fg-diag/runs/20261209-1444/`, `-1729/`, `-1834/` |
| <a id="skip-hidden-water-mode-3-spatial-guard"></a>Skip hidden water, mode 3 (spatial guard) | `[Water] SkipHiddenWater=3` | correctness PASS; off by default; usefulness never measured with a real head | 12-06 | 2.9.32 | saves 50-75 % of water work (replay promised 96-97 %); GPU −0.26..−0.31 inland, RT +0.45 (11-18) | `artifacts/final-audit-2026-12-06/D_VERDICTS.md` §6 |
| <a id="flat-spread-address-lottery"></a>Flat-spread "address lottery" | — | hypothesis; 3 starts per payload never flown | — | — | 0..0.57 ms | `artifacts/final-audit-2026-12-06/D_VERDICTS.md` D2 |
| <a id="ofxr-0145-0146-diagnostic-keys-0"></a>OFXR 0145 / 0146 diagnostic (keys 0) | — | never flown | — | — | — | `artifacts/final-audit-2026-12-06/U_MISSED_WINS.md` R7 |
| <a id="cascade-cache-near-repair"></a>Cascade cache near repair | — | pilot choice; histogram never taken | — | — | est. −0.3..−0.65 GPU, −0.2..−0.6 RT | `artifacts/nogo-audit-2026-12-06/NOGO_AUDIT.md` §4 |
| <a id="ed-get-time-phase-split-g6"></a>ED_get_time phase split (G6) | — | REPORT 0.000 ms (instrument failure) | 12-08 | 2.9.32 | — | `artifacts/audit-2026-12-09/gonogo/VERDICTS.md` 1a |
| <a id="cadence-pass-table-g13"></a>Cadence pass table (G13) | — | REPORT (two pairs agree) | 12-09 | 2.9.32 | — | `artifacts/motion-study/fg-diag/runs/20261209-1207/` |
| <a id="a-a-launch-variance-g11"></a>A/A launch variance (G11) | — | "KILL" on an instrument rule; 2 degrees of freedom | 12-08 | 2.9.32 | sd 0.118 / 0.132, MDE 0.43 | `artifacts/audit-2026-12-09/gonogo/VERDICTS.md` 1a |
| <a id="emptyskip2"></a>EmptySkip2 | `EmptySkip2` | INVALID (inert: 0 skips in 6,141 frames) | 12-08 | 2.9.32 | — | same |
| <a id="a1-worker-across-starts"></a>A1 worker across starts | — | NOT RESOLVED (superseded by the a1live GO); a 610.8 ms RT wait defect is open | 12-08 | 2.9.32 | — | same |
| <a id="lazy-evict-c"></a>Lazy evict (C) | — | PASS "no gross hitch" only | 12-08 | 2.9.32 | — | same |
| <a id="issue-34-maxfps-85-vs-300"></a>Issue 34 (maxFPS 85 vs 300) | — | INVALID / NO DATA ×3 | 12-09 | 2.9.32 | — | `artifacts/motion-study/fg-diag/runs/20261209-1458/`, `-1825/`, `-1849/` |
| <a id="dlss-5-cost"></a>DLSS 5 cost | — | indication only | 12-07 | 2.9.32 | ~0.4 GB, 3-6 fps, 1.5-2 ms RT; 2 pairs, no CI | `artifacts/audit-2026-12-09/gonogo/VERDICTS.md` 1c |
| <a id="frame-a-b-tool"></a>Frame A/B tool | `[Bench] FrameAb` | A/A PASS ×2 (a tool, not a lever) | 12-07 | 2.9.32 | MDE 0.35-0.5 ms per 2-min run | same |
| <a id="ae-off-cheeky-exposure"></a>AE-off Cheeky exposure | — | verified offline and live (ExposureTexture passed); perf metric too coarse | 12-07 | 2.9.32 | — | same |
| <a id="sharper-fg-composition-catmull-rom-two-band"></a>Sharper FG composition (Catmull-Rom + two-band) | OFXR 0141 `sharp_composition` | rig PASS ×2; waits for the pilot's blind headset test (branch `exp/sharp-composition`) | 12-07 | 2.9.32 | +0.2-0.4 ms cost; detail 70-75 → 78-85 % | `artifacts/fable-audit-2026-12-07/PLAN.md` |
| <a id="ofxr-real-frame-written-in-the-synthesis-pass"></a>OFXR real frame written in the synthesis pass | — | deferred after a flight | 10 | 2.9.30 | ~0.07 ms per eye | [PERFORMANCE.md](PERFORMANCE.md) |
| <a id="cheeky-sr-through-dcs-s-dx11-dlss"></a>Cheeky SR through DCS's DX11 DLSS | — | pending VRAM_STAGE lines | 10 | 2.9.30 | maybe ~1 GB | [PERFORMANCE.md](PERFORMANCE.md) |
| <a id="three-views"></a>Three views | `[Views] ThreeViews` | closed by the pilot (artefacts) | 12-03 | ~2.9.32 | −0.7..−1.4 GPU (ATMOSX low −1.30, stock −0.63) | [DEVELOPING.md](DEVELOPING.md#parked-features) |
| <a id="audio-device-x5-vs-pimax-peer"></a>Audio device (X5 vs Pimax, peer) | — | pending a user test | 10 | 2.9.30 | +8 % fps after an X5 reconnect (uncontrolled) | engine research notes, candidates table |
| <a id="shadow-texture-sets-for-alpha-tested-casters-r10"></a>Shadow texture sets for alpha-tested casters (R10 C2, first form) | — | superseded by the revived form (shipped) | 10 | 2.9.30 | ~0.9 ms (rdtsc-inflated) | same |
| <a id="free-unused-dlss-memory"></a>Free unused DLSS memory | `[DLSS] ReleaseIdleSets` | PASS on 2.9.30 (R134); released nothing on 2.9.31 | 10-24 / 11 | 2.9.30 / 2.9.31 | restart growth +1425 → +57..186 MB on 2.9.30 | — | dev notes, R130-R134 |
| <a id="frame-contract-reader"></a>Frame contract reader | OFXR `frame_contract`, `[Contract] Enable` | diagnostic; its verdict was called weak | 12 | 2.9.32 | — | — | dev notes, R74 |
| <a id="copy-gpu-timers"></a>Copy GPU timers | OFXR `[diagnostics] copy_timers` | diagnostic reading (not a lever) | 12-08 | 2.9.32 | copy 0.221 ms normal, 0.077 ms foveated | — | `artifacts/audit-2026-12-09/gonogo/VERDICTS.md` 1a |

## Pre-registered rules, r12 night 2026-12-11

Written before any r12 flight (trial-r12 = r12/integ bc02bccf, DCS 2.9.33.31054). The readers live in
`artifacts/fable-audit-2026-12-07/live/` (not in git); their full rule is their docstring, and each one's sha256 prefix at
pre-registration is listed here so a later change is visible. Rules are never loosened after data; amendments are labelled.

| item | reader (sha256 prefix) | rule (short) |
|---|---|---|
| verify r12 | `readout_verify_r12.py` (98068dd8e0354285) | PASS = every required row in both arms (verify: resolver summary and per-lever lines, S6 scene layout and OverlayCpu by content, Prefilter cache ini, Cheeky DcsTransportWorker, OFXR sharp_composition=0 and free_cadence absent/0; vsound: CPU Opt `sound=on(by=content)`); Sharp HUD, FG HUD layer, far depth, colour, pupil shift, cockpit space, live reload, OFXR 0219 are REPORT rows |
| rcsmoke | `readout_rcsmoke.py` (d229215a57310535) | SMOKE PASS = flying, 2 restarts awake, >= 10 perf lines per leg, worker evaluations > 0 in every leg with failures 0, no refusal, no fault, clean exit; closes A1 worker across starts |
| vbpin (packed) | `readout_vbpinpack.py` (216a9647b43257e4) | pin ON - OFF frame interval per in-start ABBA pair (restart legs), >= 8 clean pairs: GO when the 95 % CI upper < 0, PASS when upper < +0.15 ms, KILL when lower > 0; INVALID on A/A > 0.50 ms, CPU share < 0.60, or a pin state not matching its leg |
| sfilt + tails | `readout_reopen.py` (1116b6d27e36a6c2) | as flown on r10 (A1/A2 amendments in its docstring); W-18 SRV span and W-19 join tail from the tail suite |
| OFXR 0219 engage | `readout_a2engage.py` (e8888b71af2f8e2b) | B alone 3 x 50 s: GO = 3X share < 0.50, fps >= 40, <= 1 fall-back in clean windows, record 41 a=3 present; LOCKED = 3X >= 0.90 and fps <= 36 (A/B not flown) |
| OFXR 0219 A/B | `readout_block3.py` a2slots (7f5a31913a59751e) | a2c as on r10, plus amendment a2d (pre-registered here, only with DCSC_A2D=1): exercised also when B's real-frame change <= -2.5 % or its cadence mix differs from C by >= 10 points; fall-backs counted inside clean windows only |
| stock vs all | `readout_stockall.py` (ca7aea30275caa5a) | REPORT: engine as shipped minus kill switch, 8 ABBA pairs, mean and 95 % t CI of frame interval, render thread, GPU busy, GPU use; INVALID on A/A > 0.50 ms, CPU share < 0.60, a block in the wrong engine state, < 6 clean pairs |
| Sharp HUD / night RC | `readout_rcextra.py` (8eb30954f6bd8e3f) | SMOKE PASS rows: sharphud = render point hooked, views present > 0, OFXR hud_symbology=1, no symbology fault; nightrc = repair parts running and applied > 0, worker; both + perf, no refusal, no fault, exit |
| soak | `readout_soak.py` (22d19eea1ba86315) | SOAK PASS = flying, 2 restarts, no refusal / fault, worker every leg, exit, VRAM slope <= +20 MB/min and handle slope <= +30/min in every leg (first 180 s dropped) |

## Thread census, cand-r12, 2026-12-11

Per-thread CPU from the census start blocks (one every 10 s, about 13 min each, heavy mission, DCS 2.9.33.31054). Reader and
tables: `artifacts/fable-audit-2026-12-07/live/census/` (not in git).

| start | fps | render thread | Main (DCS.exe entry thread) | NVIDIA driver thread | process total |
|---|---|---|---|---|---|
| FG off | 59.3 | 94 % (15.9 ms/frame) | 92 % (15.5 ms/frame) | 58 % | 409 % of a core |
| pilot profile, FG on | 29.9 | 61 % (20.4 ms/frame) | 95 % (31.9 ms/frame) | 33 % | 309 % of a core |

Main's census figure includes Visualizer's frame-pacer spin (4 PAUSE + clock read until the frame deadline, Visualizer+0xba95e
loop), which never leaves the CPU. In three earlier WPR traces with stacks (2.9.32) the spin was 39-66 % of Main's samples,
39 % even when the render thread was the limit. Main's real work is then about 9 ms/frame with FG off. The render thread stays
the CPU limit; logic-side levers would only lengthen Main's spin (consistent with LogicWait about 0.02 ms/frame). The
low-power pacer (row "Low-power pacer") swaps that spin for a wait and does not change this census figure; its last reading
was parked (2.9.30, fps -0.74 +-1.61). One WPR capture of this mission FG off would turn the spin share into a measurement.

## Never measured

| Idea | Expected (estimate) | Why not measured | Evidence |
|---|---|---|---|
| <a id="biased-context-lock-b-1"></a>Biased context lock (b.1) | 1-3.6 ms with FG | no code; the ring-2 third-mode bench comes first | `artifacts/audit-2026-12-10/reopen/PLAN.md` §2 |
| <a id="gpu-time-of-1-300-4-000-empty-draws-per-frame-w2"></a>GPU time of ~1,300-4,000 empty draws per frame (W2) | 0.1-0.5 GPU | no GPU ablation run | `artifacts/final-audit-2026-12-06/U_MISSED_WINS.md` §2 |
| <a id="chainfast-2-minor-kernels-lightsprepass-0-31-0-3"></a>ChainFast 2 minor kernels + LightsPrePass (0.31-0.35 ms compute, R5) | 0.2-0.3 GPU | never looked at alone | same R5 |
| <a id="gbobserver-atomics-two-locked-ops-per-item-n6"></a>GbObserver atomics, two locked ops per item (N6) | 0.08-0.15 RT | proposed 12-06; not stated whether Small RT 2 included it | `artifacts/final-audit-2026-12-06/I_LEVERS.md` N6 |
| <a id="phase-map-of-the-terrain-out-of-pass-chain-n7-w4"></a>Phase map of the terrain out-of-pass chain (N7 / W4; three children near the decoder, ~0.5 ms) | ceiling 3.5, probably ~0 | needs scopes or disassembly next to protection code (read only) | `artifacts/final-audit-2026-12-06/U_MISSED_WINS.md` §1.3 |
| <a id="the-8-kernel-only-rt-samples"></a>The 8 % kernel-only RT samples | — | WPR without DPC/ISR providers and kernel symbols | same §1.4 |
| <a id="nsight-per-pass-gpu-map-on-2-9-32-2-9-33-with-th"></a>Nsight per-pass GPU map on 2.9.32 / 2.9.33 with the 0.7.5 levers (T4 / T5) | decides 1.0-1.7 + 2.45 ms GPU | tool out of tree; last map 11-18 (paused, ATMOSX, cascade cache on) | same §4 |
| <a id="recorder-probe-on-the-f-16-and-f-a-18-r9"></a>Recorder probe on the F-16 and F/A-18 (R9) | unknown (−2.7 on the F-14B) | `RecorderDetail=1` never flown on them | same R9 |
| <a id="canopy-icing-droplets-g-effect-hot-air-passes-wh"></a>Canopy icing, droplets, G effect, hot-air passes while idle | 0.1-0.6 each | needs bind-time shader identification | dev notes, 0.7 plan |
| <a id="per-thread-slabs-for-the-ngmodel-model-data-allo"></a>Per-thread slabs for the NGModel model-data allocator | +4-8 % fps (2.9.30 estimate) | status not found (the edCore heap slabs shipped; this allocator did not) | engine research notes, summary |
| <a id="content-adaptive-vrs-flat-areas-only"></a>Content-adaptive VRS (flat areas only) | 0.2-0.6 | not requested | dev notes, R138 |
| <a id="d3d11on12-device-swap-r137-p0"></a>D3D11On12 device swap (R137 P0) | unknown | not requested | dev notes, R137 |
| <a id="quest-virtual-desktop-black-box-substitute-g12"></a>Quest / Virtual Desktop black-box substitute (G12) | — | no route after the G3 KILL | `artifacts/audit-2026-12-09/gonogo/VERDICTS.md` 1a |
| <a id="free-cadence-planner-v2-the-game-s-own-time-one"></a>Free-cadence planner v2 (the game's own time, one-ahead wait, N−1 pull) | the A2 model's +4..+12 % | must pass the offline replay first (`tools/fgpace`, patch 0219 held as WIP) | `artifacts/audit-2026-12-10/a2slots-1040/FINDINGS.md` |
| <a id="perceptual-bench-colorvideovdp-fovvideovdp"></a>Perceptual bench (ColorVideoVDP / FovVideoVDP) | enabler | pilot: "not now" (12-02) | dev notes, research 12-02 |
| <a id="free-vram-before-flight-freevram"></a>Free VRAM before flight (`freeVram`) | unknown | every rig and matrix flight runs with it off so the PC stays usable; the 10-07 flight showed the NVIDIA overlay ignores the close | dev notes, test flights without Free VRAM |

## Resolved conflicts

Where two sources disagreed, the code or the newer, narrower source decides.

- **Shipped or not.** The audits list the prefilter size cache, trees by limiter, VB pin at creation and the Cheeky
  transport worker as GO levers of the set. **The code wins**: each defaults to 0 (`config_load.inc`; Cheeky's
  `DcsTransportWorker`). Since r12 (`feat/ship-go-levers`, e4a4a41e) the app writes the prefilter size cache with Faster
  distant trees and the transport worker with DLSS 5, so those two are under [Shipped GO](#shipped-go); trees by limiter
  and VB pin at creation stay under [GO, not yet shipped](#go-not-yet-shipped).
  `[Prefetch] SpinCap` is the reverse: it defaults to 600 in the code, so it is shipped, not opt-in.

- **Skip hidden water, mode 3: on or off by default.** `I_LEVERS.md` lists it "on (mode 3)"; `D_VERDICTS.md` §6
  says off by default. **Off wins**, from the code: the engine reads `[Water] SkipHiddenWater` with default 0
  (`native/dcsqvcull/src/main/config_load.inc`); the app's `EngineWaterSkip` defaults to false and writes `=3` only
  when the pilot turns it on (`src/DcsVr.Core/Models.cs`, `ConfigurationWriters.cs`); the UI shows it as a
  switch, off (no EXPERIMENTAL tag since r12). `I_LEVERS.md` described the measurement build, whose test ini turns every engine key on
  (`native/dcsqvcull/test/app_ini/engine_all_on.ini`).
- **Cascade empty-draw skip: 0.12, 0.105, 0.72 or 2.07 ms.** No contradiction: four scopes. 2.07 ms (12-05,
  `live-round-2026-12-05-RESULTS.md`) is the render-thread time of all empty indirect draws, G-buffer included, from
  the gaps between draws: the ceiling of the whole L2 class. 0.72 ms (0.68-0.71, `empty-draws/REPORT.md`) is DCS's
  work on proven-empty cascade draws c0-c3 on the F-14B ramp. 0.105 ms is the same, counting only passes with enough
  occasions (c3). 0.12 ms (`W1_CASCADE_SKIP.md`, 12-07) is the in-flight ceiling for c0+c1 in low flight. **The
  in-flight 0.12 ms decides the cascade lever** (it is the pilot's regime and the newest read); it stays a weak NO-GO
  (W-5) because it rests on one low flight in which c0 was never seen.
- **Culling join tail: measured or not.** The peer table says it was read live (5 s, 0.022 ms mean); the reopen plan
  says "never read in flight". **Both hold.** The number is real but comes from a 5-second live sample on 2.9.30, not
  from a flight; the 12-10 attempt did not run. It is listed as weak (W-19), with the in-flight read as the missing
  evidence.
- **Where the runner plan lives.** The plan is `artifacts/audit-2026-12-08/live-ready/RUNNER_PLAN.md`. There is no
  `RUNNER_PLAN.md` under `artifacts/fable-audit-2026-12-07/live/`; that folder holds the generators, runners and readers
  the plan names.
