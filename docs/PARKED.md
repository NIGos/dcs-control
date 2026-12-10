# Parked work

Work that exists only outside the integration branch: local branches with commits that `r11/integ` (9e07e4ed) does
not hold, and the tooling that lives on them. State: 2026-12-10.

How it was checked: `git rev-list r11/integ..<branch>` plus `git cherry r11/integ <branch>` (a patch-equivalent or
rebased copy counts as merged), then a search of the `r11/integ` tree and log for each lever's keys. `main` and
`v0.7.5-preview` are ancestors of `r11/integ`: nothing shipped in 0.7.5 is missing from it.

The verdicts behind each row are in [MEASUREMENTS.md](MEASUREMENTS.md); the keys in [LEVERS.md](LEVERS.md). Paths
under `artifacts/` are in the developer's local evidence folder, which git ignores.

## Merged into r12/integ

`r12/integ` starts at `r11/integ` (9e07e4ed). The rows below left the tables further down when their branch was merged
there; the census above them still counts against `r11/integ`.

| Branch | Head | Merged as |
|---|---|---|
| `docs/census` | b78ffac7 | this registry (LEVERS, MEASUREMENTS, ROBUSTNESS, PARKED, docs/README, `tools/check_levers_doc.py`) |
| `fix/ui-text-census` | 5d2aa432 | UI text census, including the follow-up (hidden water without the EXPERIMENTAL tag) |
| `tool/live-rig` | aaf2c1a7 | `tools/live` (history copy of the rig and verdict readers; the working copies stay in `artifacts\`) |
| `video/075` | 9283bd3e | 0.7.5 video stills (v075-*) and the two documentation views in `WebVerification.cs` |
| `diag/rt-measure` (part) | 7c0c37df | re-applied by hand: `[Profile] Payload` (profiler.h, config, its tests) and the LightDiag ULP / size buckets and light steps (cascade_cache.h, its tests). Not applied: QuadtreeWalk v2 (zone-check rule) |
| `exp/sharp-composition` | b50fc5cf | OFXR 0141 `[ofxr] sharp_composition` as 0141 (no clash: 0141 was free; the whole series 0001-0218 applies in order on the pinned fork), app field `frameGenSharpComposition`, written 0. Stays off until the pilot's blind headset test |
| `r10/integ` (OFXR 0219) | b41177f7 | `patches/ofxr-djules75/0219-free-cadence-own-time.patch` (was held as WIP in `tools/fgpace/wip`) and the `tools/fgpace` replay's trim_floor; no new ini key. The series with 0141 and 0219 applies in order |
| `feat/ship-go-levers` | e4a4a41e | ships `[D3D] BillboardPrefilterCache` with Faster distant trees and Cheeky `DcsTransportWorker` with DLSS 5 (profile field `neuralTransportWorker`); VB pin at creation and trees by limit stay dev-only |
| `robust/cpuopt-sound` | ffe45931 | dcs-cpu-opt sound cull resolved by content (no ed_sound build allowlist); UI texts for sound, terrain lookup and ground routes |

## Branches with unmerged work

"Unique" counts the commits `git cherry` reports as not in `r11/integ`.

| Branch | Head | Unique | What | Last verdict | What it needs | Recommendation |
|---|---|---|---|---|---|---|
| `perf/f9-water-merge` | 258b8653 | 1 | `[Water] MergeWaterSample` 1/2/3: merges each view's 50 km water sample into its main terrain sample through DCS's own merge path (Visualizer +0xcb6e0). Adds the measure-only `[Water] FrustumLogEvery` and `[Log] LogicWait`. Default off | None. The terrain-visits study rates it the best upstream lever; never flown. Allowed under the zone-check rule (it reduces visits upstream and never touches the visitor) | Port to DCS 2.9.33 (it is locked to 2.9.32.30490, so it never engages now), then the flight in `artifacts/audit-2026-12-08/live-ready/RUNNER_PLAN.md` §8: exactness first, then 16 × 45 s ABBA, FG regime | Keep. Port and fly it |
| `perf/f9-vram-keys` | ad06e48b | 1 | `[Dev] VramCensus*`, `TexturesGcAtFlySec`, `TexturesGcNow`: calls DCS's resource list, render-graph dump and texture GC. Measure only, default off, locked to 2.9.32. Not the app's `VramCensus.cs`, which is in r11 | None (VRAM X2 / X3 "re-read offline", outside the ranking) | A 2.9.33 port when the VRAM question returns (weak W-24) | Keep parked |
| `perf/f9-fg-keys` | 44ea34dc | 1 (WIP) | OFXR 0220 (free cadence live switch) and 0221 (frame contract rev 2, raw model time), plus the DcsQvCull side | None. The commit says WIP and unverified; the live-switch test fails intermittently | Fix the live-switch test, then decide together with the free-cadence planner v2 (A2 as built is harmful) | Keep parked; finish or drop explicitly, with the planner v2 |
| `claude/perf-terrain-recorder-696cbf` | b46b76f2 | 25 | `[TerrainRec]` Observe / Replay / Verify and `[TerrainCensus]`: the terrain shadow recorder (about 7k lines, 4 tests) | NO-GO on a modelled floor at FG off; reopened as weak W-3 (maybe −0.5..−1 ms under FG) | Trim, port to 2.9.33, measure the per-item stock cost on accepted items, one FG-on read | Keep parked (reopen candidate) |
| `lrp/integ` | dc0eb30d | 12 | `[Views] LrPeriphery` ceiling plus the S1-S8 left/right periphery pairing (VS clone, RT slices, capture, GPU exactness, cull, passes, PS, guard, terrain per eye). Superset of every `lrp/*` branch | Pairing NO-GO after the S9 verify (eye order blocks decal, forward and water; ~0-0.07 ms net). Ceiling GO-TO-BUILD (−1.44 ms) is not reachable exactly. The objects-only variant (LRP-O, −0.65..−0.75 predicted) was never flown | Nothing, unless LRP-O is wanted | Keep as the one lrp archive |
| `diag/rt-measure` | 7c0c37df | 1 (partly applied) | What is left of rt-measure v2: `[RtMeasure] QuadtreeWalk` v2 (`rt_measure.h` and the quadtree tests). Profile Payload and the LightDiag buckets / light steps of the same commit are in r12/integ | Instrument, no verdict | Nothing | **Never merge: QuadtreeWalk times the terrain visitor, which the zone-check rule forbids** (r11 removed v1 in 317b8297). Delete candidate once r12 is accepted |
| `dlss/day-artifact` | 7247f253 | 6 | `[DLSS] EdgeRepairFlatMode` (kAccChroma: chroma from an accumulation of the world), the kAccUnjit sweep, the day-artifact harness, KnownComponents of the A/B build | Discarded 12-02: kAccChroma gave no live gain and costs two textures per view | Nothing; the harness copy is in the artifacts | Delete candidate |
| `exp/dlss-exposure` | 56950d1b | 2 | `[DLSS] HistoryFix` prototype; `dlss_history_harness` A1 exposure mode | Offline verdict: not worth shipping (`HISTORY-FIX-PROTOTYPE.md`) | Nothing | Keep as research, or delete (the verdict is written down) |
| `archive/wip-chainfast2`, `archive/wip-threeviews`, `archive/wip-vbspread` | 2ca79987, f382859d, 2a811308 | 1 each | Uncommitted worktree state saved in the 12-05 cleanup (patch copies in `artifacts/repo-cleanup-2026-12-05/wip`). The levers are merged (ChainFast 2, spread) or closed (three views) | — | Nothing | Keep as archives (cheap) |
| `archive/wip-ground`, `archive/wip-dlss-parts` | 842bb2b9, ebfe548a | 1 each | The same, for the ground-levers and DLSS parts-cost research instruments. Not in r11 | — | Nothing unless those instruments are needed | Keep as archives |

### Superseded branches (delete candidates)

Their unique commits are in r11 under another form, or were replaced.

| Branch | Head | Why |
|---|---|---|
| `lrp/s1-clone`, `lrp/s2-targets`, `lrp/s3-capture`, `lrp/s4-exact`, `lrp/s5-cull`, `lrp/s6-passes`, `lrp/s7-ps`, `lrp/s8-guard`, `lrp/wave1` | 8341ca79, d9cc00d9, cd9470e6, 223eb7af, a8e82434, 2a7ea174, 1e70e41e, e379e1a2, 4bd3300a | all in `lrp/integ` |
| `perf/f9-lr-periphery`, `r10-lrp-pairing` | 9460ba51 | in `lrp/integ` |
| `dlss/day-aclf-live`, `archive/wip-dlss-aclf` | cf1a7783, 2f20a0ae | subset of `dlss/day-artifact`, discarded |
| `exp/edgerepair-lists` | 694290dc | tile lists are in r11 (DREP_TILE_LIST, rebased); the other commit is WIP instrumentation |
| `perf/f7-a2-best` | 13533458 | r11 has a newer OFXR 0210 plus 0212-0218 |
| `perf/f9-submit-chain` | 6d0ff1f6 | replaced in r11 by the chain behind the submit wrapper (604223dd) |
| `feat/ofxr-submit-offthread` | 635f9a42 | in r11 as 35339b27 |
| `feat/migrations-075` | 00bb1adb | equivalent or superseded in r11 (33657527, c75244d3, b1b20fef) |
| `foveated-fg` | 6dce9d59 | its last two commits are in r11 (7052d46c, bb9ba58c); it is the main checkout's current branch, so switch that checkout first |

## Fully merged branches (delete candidates)

These have no commit that `r11/integ` lacks (`git cherry` reports none). Nothing is deleted now. Several still have a
worktree: remove the worktree first, after listing its links (see [DEVELOPING.md](DEVELOPING.md#working-in-parallel-people-agents-scripts)).
`main`, `r11/integ` and the branch in work are not candidates.

- Fixes: `fix/app-issues-2026-12-03`, `fix/cheeky-exposure`, `fix/day-gate`, `fix/dcs-2933`, `fix/dcs-2933-f9`,
  `fix/dcs-2933-rest`, `fix/dlss-repair-test-flake`, `fix/f7-a2slots-rt`, `fix/f7-audit-app`,
  `fix/f7-audit-components`, `fix/f7-audit-native`, `fix/f7-cheeky-exit-crash`, `fix/f7-emptyskip2-watch`,
  `fix/f7-fardepth-d`, `fix/f7-misc`, `fix/f7-review3`, `fix/f7-round7-app`, `fix/f7-round7-cheeky`,
  `fix/feature-health`, `fix/issue-64`, `fix/issue65-own-quadviews`, `fix/native-issues-2026-12-03`, `fix/ofxr-drops`,
  `fix/review-r1`, `fix/review-r3`, `fix/review-r4`, `fix/review-r5`, `fix/review-r7`, `fix/ui-text-census`,
  `fix/water-mode3-margin`.
- Features: `feat/billboard-vb-spread`, `feat/cockpit-recorder`, `feat/f7-frame-contract`, `feat/fardepth-r8`,
  `feat/ground-exact`, `feat/home-b`, `feat/small-exact`, `feat/small-exact-2`, `feat/stereo-fsr-presets`,
  `feat/vectorxr-compat`, `feat/vram-fixes`, `feat/vram-preflight-line`, `ux/075-options`.
- Performance: `perf/app-hygiene`, `perf/billboard-vb-spread`, `perf/chainfast2-asub`, `perf/efficiency-build`,
  `perf/efficiency-gpu`, `perf/efficiency-rt`, `perf/f7-a2-judder`, `perf/f7-cadence`, `perf/f7-cheeky-a1`,
  `perf/f7-cheeky-reuse`, `perf/f7-d3d11-submit`, `perf/f7-empty`, `perf/f7-emptyskip-v2`, `perf/f7-ofxr`,
  `perf/f7-payload-levers`, `perf/f7-shaders`, `perf/f7-vbpin`, `perf/f7-vram-engine`, `perf/f7-vram-engine-2`,
  `perf/f7-vram-ofxr`, `perf/f9-live-keys`, `perf/flat-spread`, `perf/k16-flat`, `perf/mask-replay`, `perf/ofxr-eff`,
  `perf/ofxr-hygiene`, `perf/overhead-app`, `perf/overhead-layers`, `perf/overhead-native`, `perf/payload-hygiene`,
  `perf/prefilter-size-cache`, `perf/recorder-probe`, `perf/small-rt`, `perf/small-rt2`, `perf/three-views-retest`,
  `r10-submit-batch`, `r10-vbpin-gate`, `claude/perf-empty-indirect-8d88ed`.
- Research and diagnostics: `diag/f7-instruments`, `diag/f7-instruments-g1`, `dlss/flat0`, `exp/dlss-parts-cost`,
  `exp/edgerepair-cost`, `exp/ground-levers`.
- Robustness: `robust/cpuopt-sound`, `robust/integ`, `robust/s1-ngmodel`, `robust/s2-visualizer`, `robust/s3-gcore`,
  `robust/s45-scene-dx11`, `robust/s6-layout`, `robust/wave0`.
- Integration, release and consolidation: `integ/f7-offline`, `integ/f9-offline`, `integ/frameab-test`,
  `integ/perf-2026-12-03`, `r10/integ`, `rc/post-074`, `release/0.7.4` (tagged), `review/overnight-2026-12-01`,
  `cons/f7-native`, `cons/f8-techdebt`, `docs/0.7.5`.
- Tooling: `tool/f7-live-prep`, `tool/f7-symbols`, `tool/f7-tooling`, `tool/f7-vram-tools`, `tool/frame-ab`.
- Agent and scratch branches: `hermes/workspace`, `worktree-agent-a39384851f150ea35`,
  `worktree-agent-a7b20930832060f3d`, `worktree-agent-ab0080b4de5369928`, `worktree-agent-acc9b0d683b199b3e`,
  `worktree-agent-afacc8fc4dd296b56`.
