# Parked work

Work that exists only outside the integration branch: local branches with commits that `r12/integ` does not hold, the
tooling that lives on them, and features that were planned but never built. State: `r12/integ` 93e9b705, 2026-12-13
(branch rows of 2026-12-11, updated where a flight closed them).

How it was checked: `git rev-list r12/integ..<branch>` plus `git cherry r12/integ <branch>` (a patch-equivalent or
rebased copy counts as merged), then a search of the `r12/integ` tree and log for each lever's keys. `main`,
`v0.7.5-preview` and `r11/integ` are ancestors of `r12/integ`: nothing shipped in 0.7.5 is missing from it.

The verdicts behind each row are in [MEASUREMENTS.md](MEASUREMENTS.md) (what is still owed: its
[Retest queue](MEASUREMENTS.md#retest-queue)); the keys in [LEVERS.md](LEVERS.md). Paths under `artifacts/` are in the
developer's local evidence folder, which git ignores.

## Merged into r12/integ

`r12/integ` starts at `r11/integ` (9e07e4ed). The rows below left the tables further down when their branch was merged
there.

| Branch | Head | Merged as |
|---|---|---|
| `docs/census` | b78ffac7 | this registry (LEVERS, MEASUREMENTS, ROBUSTNESS, PARKED, docs/README, `tools/check_levers_doc.py`) |
| `perf/w18-srv-tail-trim` | 370fd2f5 | merged 2026-12-12 (the raw_model_time.h build fix was already in r12; kept r12's). [Model] SrvTailTrim written with State filter, on by default (GO 2026-12-12) |
| `research/ctx-table-guard` | ee7116a5 | merged 2026-12-12: the context table guard in split_filter.h (ChainFast, ShaderFast, the heat-pass watch and fixation depth run fully with SplitFilter 0); WARP-tested, never run in DCS ([Q45](MEASUREMENTS.md#q45)) |
| `feat/turbo-visible` | 7ce12ce3 | Quad Views Turbo mode for every pilot while frame generation is off (GitHub #66); merged 2026-12-11 (interface smoke check runs in the release build) |
| `feat/refusal-reason` | b6904caa | the engine status names why a part turned itself off (GitHub #67), with tests; merged 2026-12-11 |
| `feat/fg-live-mode` | 6d8c4182 | frame generation Auto / 2X / 3X switchable in Live mode, flight summary names DCS's CPU frame time against the 1X limit (GitHub #68); merged 2026-12-11, flown 2026-12-12 on cand-r12d: PASS ([FG mode live switch](MEASUREMENTS.md#fg-mode-live-switch)) |
| `fix/bbpack-shipped-caches` | c3d920e3 | Packed distant trees read the maps' shipped shader caches too, so they work on a standard DCS install (found in the #67/#68 packages); merged 2026-12-11, flight check [Q41](MEASUREMENTS.md#q41) |
| `diag/hmd-pose-drift` | f506291d | OFXR 0224 `[diagnostics] pose_drift` (off by default) and `tools/rig/pose_drift.py`: per image of a pair, the angle between the submitted and the displayed head pose (GitHub #64); merged 2026-12-11, first compile in the next OFXR build, flight [Q42](MEASUREMENTS.md#q42) |
| `fix/review-2026-12-11-b` | 3b51125a | external review 04/13/14 (light Live plans, BelowNormal, ms + bytes on the `Live:` line), 07 (End DCS bound to the DCS it judged), 10 (Back to stock counters), 12 (Last Flight cache cap), D4 (Pimax offset label); merged 2026-12-11, smoke checks run in cand-r12d |
| `fix/gaze-ring-race` | 3f9af7d1 | pupil shift's gaze ring race-free (sequence counter per slot, `gaze_ring.hpp`, ctest `gaze_ring`, TSan clean), external review 01; merged 2026-12-11, first layer build in cand-r12d |
| `research/sfilt-gpu-regime` | 9dde1ec6 | Q43 split filter in the GPU-limited regime and by op family: protocol, arms, `readout_sfiltgpu.py` (docs only); merged 2026-12-11, flights in the Backlog |
| `research/backlog-prep` | 917b8872 | Backlog readiness: specs Q9 / Q14, GPU map reader (Q44), Q35 reader and rig scripts in the live folder, calendar windows (docs and tools only); merged 2026-12-12 |
| `fix/ofxr-0219-lock` | cdabc2ab | OFXR 0222 "free cadence own wait" (the 0219 3X lock), with its callreplay fixture test; merged 2026-12-11, engage NOT RESOLVED 20:20 ([Q6](MEASUREMENTS.md#q6)) |
| `fix/ofxr-free-cadence-trim` | 3052faf4 | OFXR 0223 "free cadence two periods" (a planned frame takes at least two periods: single 1X frames pinned the trim and alternated 2/3), with its replay test; merged 2026-12-11, not flown ([Q6](MEASUREMENTS.md#q6)) |
| `fix/ui-text-census` | 5d2aa432 | UI text census, including the follow-up (hidden water without the EXPERIMENTAL tag) |
| `tool/live-rig` | aaf2c1a7 | `tools/live` (history copy of the rig and verdict readers; the working copies stay in `artifacts\`) |
| `video/075` | 9283bd3e | 0.7.5 video stills (v075-*) and the two documentation views in `WebVerification.cs` |
| `diag/rt-measure` (part) | 7c0c37df | re-applied by hand: `[Profile] Payload` (profiler.h, config, its tests) and the LightDiag ULP / size buckets and light steps (cascade_cache.h, its tests). Not applied: QuadtreeWalk v2 (zone-check rule) |
| `exp/sharp-composition` | b50fc5cf | OFXR 0141 `[ofxr] sharp_composition` as 0141 (no clash: 0141 was free; the whole series 0001-0226 applies in order on the pinned fork), app field `frameGenSharpComposition`, written 0. Stays off until the pilot's blind headset test |
| `r10/integ` (OFXR 0219) | b41177f7 | `patches/ofxr-djules75/0219-free-cadence-own-time.patch` (was held as WIP in `tools/fgpace/wip`) and the `tools/fgpace` replay's trim_floor; no new ini key. The series with 0141 and 0219 applies in order. Flown 2026-12-11: still locked at 3X (MEASUREMENTS, [OFXR 0219](MEASUREMENTS.md#r12-ofxr-0219-free-cadence)) |
| `feat/ship-go-levers` | e4a4a41e | ships `[D3D] BillboardPrefilterCache` with Faster distant trees and Cheeky `DcsTransportWorker` with DLSS 5 (profile field `neuralTransportWorker`); VB pin at creation and trees by limit stay dev-only |
| `robust/cpuopt-sound` | ffe45931 | dcs-cpu-opt sound cull resolved by content (no ed_sound build allowlist); UI texts for sound, terrain lookup and ground routes |
| `robust/water-merge` (supersedes `perf/f9-water-merge` 258b8653) | dbd82a79 | `[Water] MergeWaterSample` (with MergeLogSec, FrustumLogEvery, `[Log] LogicWait`) found by content on 2.9.33; default 0. Live A/B 2026-12-11 (`20261211-0237`): NO-GO, not exact (6262a4d1) |
| `robust/s6-layout` | 52cb60f3 | SceneLayout and OverlayCpu levers learnt from DCS code (`scene_layout_check.h`; `ovl_cpu.h` tables removed); the dead SigScan path removed (retired key). Conflicts with robust/water-merge in `gen_resolve_manifest.py` and `test_main.cpp` kept both sides; `manifest_gen.h` regenerated by the generator (`--check` clean), not hand-merged |
| `feat/notices-banner` | 976fa82d | signed notices feed and Home cards, the DCS build line, app settings notices / dismissedNotices, `scripts/sign-notices.ps1`. One conflict: DEVELOPING.md (Keeping track of levers + Notices, both kept) |
| `robust/s7-dev` (with `robust/s7a` 9b2b3f1c, `robust/s7b` 04415c76, `robust/s7c` a3334116, `robust/s7d` 99f99e85) | 1073d668 | merged as 48387e98: dev levers and counters resolved by content (task timing, join tail, direct upload, FX Apply, forward counters, terrain counters, empty skip, oracle, motion probes, G-buffer recorders); zone-check guard in `gen_resolve_manifest.py`; FocusTwin retired. LEVERS conflict: S7 rows kept |
| `robust/ofxr-fg-keys` (supersedes `perf/f9-fg-keys` 44ea34dc) | 4d62c566 | merged as 54f36056: OFXR 0220 free cadence live switch and 0221 frame contract revision 2 (`[Contract] RawModelTime`), ported onto 0219, with the planner ready-pairing fix (live switch 3/3). The pacing suite (chunks 02-03 included) passed in the cand-r12d build on 2026-12-12 |
| `fix/transport-worker-start` | 0270d769 | merged as 74426874: transport worker start-up stall fixed by the warm-start gate (3639a84e), DLSS-NR create inline, fence and job-storage guards; the worker is on by default again since fff591cf, to be confirmed by 12 clean starts ([Q1](MEASUREMENTS.md#q1)) |

## Branches with unmerged work

"Unique" counts the commits `git cherry` reports as not in `r12/integ`.

| Branch | Head | Unique | What | Last verdict | What it needs | Recommendation |
|---|---|---|---|---|---|---|
| `perf/w11-prefilter-notes` | 9e9d2e2e | 1 (built 12-12, suites pass; flown 12-12 round 20261212-1855: closed, nothing to remove: no-note draws 0.0/f, unknown-size reads 0.5/f, 0 learned / 0 memory refusals) | W-11 N1: `[D3D] BillboardPrefilterNotes` (0 off, 1 on, 2 verify), billboard prefilter refusals remembered until DCS's next IA set, one-way exact, d3d11 only. Not built | [weak W-11](MEASUREMENTS.md#w-11-prefilter-from-notes-one-way-n1) | Build, W11Tests and WARP block, verify, ABBA FG off ([Q21](MEASUREMENTS.md#q21)) | Delete with the pilot's OK: the flight closed it (verdict in MEASUREMENTS) |
| `perf/ctx-lock-measure` | 1c4623c1 | 2 (built 12-12, suites pass; flown 12-12: closed, protection stays off with FG on (OFXR D3D11 bridge, no interop), no lock to bias; see Q20) | b.1 step 1: `[D3D] CtxLockWait` in-frame context-lock probe, `tools/ctxlock_readout.py` (rules pre-registered), `biased_lock.h` (design, not wired), `CtxLockTests --bench`. Not built | [never flown (W-2)](MEASUREMENTS.md#w-2-biased-d3d11-context-lock-b-1-l1-lock-cost-u) | Build, bench gate, probe flight (NO-GO if p90 L < 0.3 ms/frame) ([Q20](MEASUREMENTS.md#q20)) | Delete with the pilot's OK: the flight closed it (verdict in MEASUREMENTS) |
| `perf/f9-vram-keys` | ad06e48b | 1 | `[Dev] VramCensus, VramCensusEverySec, VramCensusAtFlySec, VramCensusNow, TexturesGcAtFlySec, TexturesGcNow`: calls DCS's resource list, render-graph dump and texture GC. Measure only, default off, locked to 2.9.32. Not the app's `VramCensus.cs`, which is in r12 | None (VRAM X2 / X3 "re-read offline", outside the ranking) | A 2.9.33 port when the VRAM question returns (weak W-24, [Q34](MEASUREMENTS.md#q34)) | Keep parked |
| `claude/perf-terrain-recorder-696cbf` | b46b76f2 | 25 | `[TerrainRec] Observe, Replay, Verify, VerifySec, Alternate, Block, LogSec` and `[TerrainCensus] On, Every, Block, Sec`: the terrain shadow recorder (about 7k lines, 4 tests) | NO-GO on a modelled floor at FG off; reopened as weak W-3 (maybe −0.5..−1 ms under FG) | Trim, port to 2.9.33, measure the per-item stock cost on accepted items, one FG-on read ([Q23](MEASUREMENTS.md#q23)) | Keep parked (reopen candidate) |
| `lrp/integ` | dc0eb30d | 12 | `[Views] LrPeriphery, LrPair, LrPairPasses, LrPairModels, LrPairTerrain`: the ceiling plus the S1-S8 left/right periphery pairing (VS clone, RT slices, capture, GPU exactness, cull, passes, PS, guard, terrain per eye). Superset of every `lrp/*` branch | Pairing NO-GO after the S9 verify (eye order blocks decal, forward and water; ~0-0.07 ms net). Ceiling GO-TO-BUILD (−1.44 ms) is not reachable exactly. The objects-only variant (LRP-O, −0.65..−0.75 predicted) was never flown | Nothing, unless LRP-O is wanted ([Q37](MEASUREMENTS.md#q37)) | Keep as the one lrp archive |
| `diag/rt-measure` | 7c0c37df | 1 (partly applied) | What is left of rt-measure v2: `[RtMeasure] QuadtreeWalk` v2 (`rt_measure.h` and the quadtree tests). Profile Payload and the LightDiag buckets / light steps of the same commit are in r12/integ | Instrument, no verdict | Nothing | **Never merge: QuadtreeWalk times the terrain visitor, which the zone-check rule forbids** (r11 removed v1 in 317b8297). Delete candidate once r12 is accepted |
| `dlss/day-artifact` | 7247f253 | 6 | `[DLSS] EdgeRepairFlatMode` (kAccChroma: chroma from an accumulation of the world), the kAccUnjit sweep, the day-artifact harness, KnownComponents of the A/B build | Discarded 12-02: kAccChroma gave no live gain and costs two textures per view | Nothing; the harness copy is in the artifacts | Delete candidate |
| `exp/dlss-exposure` | 56950d1b | 2 | `[DLSS] HistoryFix` prototype; `dlss_history_harness` A1 exposure mode | Offline verdict: not worth shipping (`HISTORY-FIX-PROTOTYPE.md`) | Nothing | Keep as research, or delete (the verdict is written down) |
| `archive/wip-chainfast2`, `archive/wip-threeviews`, `archive/wip-vbspread` | 2ca79987, f382859d, 2a811308 | 1 each | Uncommitted worktree state saved in the 12-05 cleanup (patch copies in `artifacts/repo-cleanup-2026-12-05/wip`). The levers are merged (ChainFast 2, spread) or closed (three views). Keys only here: `[Views] ThreeViewsBlock, ThreeViewsForce, ThreeViewsKeyBlind, ThreeViewsMonitorSec, ThreeViewsVoteOnKey, ThreeViewsVoteOffKey`, `[Log] ArchiveSessions` (wip-threeviews); `[D3D] InstancedCensusSec, InstancedCensusRun` (wip-vbspread) | — | Nothing | Keep as archives (cheap) |
| `archive/wip-ground`, `archive/wip-dlss-parts` | 842bb2b9, ebfe548a | 1 each | The same, for the ground-levers and DLSS parts-cost research instruments. Keys only here: `[Log] ThreadBusy` (wip-ground); `[DLSS] PartsCost, PartsCostBlock, PartsCostLogSec` (wip-dlss-parts, also on `exp/edgerepair-lists`) | — | Nothing unless those instruments are needed | Keep as archives |

### Superseded branches (delete candidates)

Their unique commits are in r12 under another form, or were replaced.

| Branch | Head | Why |
|---|---|---|
| `perf/f9-fg-keys` | 44ea34dc | in r12 as `robust/ofxr-fg-keys` (4d62c566, merge 54f36056), ported onto 0219 with the live-switch fix; `git cherry` still shows 1 commit only because the port is not patch-identical |
| `perf/f9-water-merge` | 258b8653 | in r12 as `robust/water-merge` (dbd82a79); the lever itself is NO-GO (not exact, 12-11) |
| `lrp/s1-clone`, `lrp/s2-targets`, `lrp/s3-capture`, `lrp/s4-exact`, `lrp/s5-cull`, `lrp/s6-passes`, `lrp/s7-ps`, `lrp/s8-guard`, `lrp/wave1` | 8341ca79, d9cc00d9, cd9470e6, 223eb7af, a8e82434, 2a7ea174, 1e70e41e, e379e1a2, 4bd3300a | all in `lrp/integ` |
| `perf/f9-lr-periphery`, `r10-lrp-pairing` | 9460ba51 | in `lrp/integ` |
| `dlss/day-aclf-live`, `archive/wip-dlss-aclf` | cf1a7783, 2f20a0ae | subset of `dlss/day-artifact`, discarded |
| `exp/edgerepair-lists` | 694290dc | tile lists are in r12 (DREP_TILE_LIST, rebased); the other commit is WIP instrumentation (`[DLSS] PartsCost*`, also on `archive/wip-dlss-parts`) |
| `perf/f7-a2-best` | 13533458 | r12 has a newer OFXR 0210 plus 0212-0221 |
| `perf/f9-submit-chain` | 6d0ff1f6 | replaced in r12 by the chain behind the submit wrapper (604223dd) |
| `feat/ofxr-submit-offthread` | 635f9a42 | in r12 as 35339b27 |
| `feat/migrations-075` | 00bb1adb | equivalent or superseded in r12 (33657527, c75244d3, b1b20fef) |
| `foveated-fg` | 6dce9d59 | its last two commits are in r12 (7052d46c, bb9ba58c); it is the main checkout's current branch, so switch that checkout first |

### In work elsewhere: not to touch

- `codex/building-packets`: Codex's experiment, in Codex's own worktree outside the repository folder, branched from
  `r12/integ` 93e9b705 on 2026-12-13. Its result comes back as a branch to review; nothing here changes it.
- The main checkout (`foveated-fg`) holds another agent's untracked research of 2026-12-12 / 13 (`docs/DCS_*_2026-12-1*.md`,
  `patches/` zips and patches, `scripts/*offline*`, `scripts/terrain-stream` and the rest of its `git status`):
  shadow order / retry, building, terrain and tree probes, water and SSAO. None reached a GO. It stays as it is until
  its owner commits it to a branch of its own; then `foveated-fg` can be switched and deleted.
- `hermes/workspace`: its own checkout (`DcsControl-hermes`), merged; left to its owner.

### Removing worktrees and branches

`scripts/prune-worktrees.ps1` lists (dry run) or removes (`-Apply`) the worktrees under `.claude/worktrees` whose branch
`r12/integ` holds (`git cherry`) or that are named superseded, and deletes merged branches (`git branch -d`). It skips
a worktree with uncommitted files or a link to outside itself, removes inner links one by one before the remove, and
never touches `main`, the integration branch, checkouts outside `.claude/worktrees`, `codex/*` or `hermes/*`.
Dry run 2026-12-13, with the superseded list below: 79 worktrees (about 71 GB, mostly `artifacts/native` builds and
old release folders) and 105 branches would go; 10 worktrees stay (unmerged work, uncommitted files). The few evidence
folders inside them (audits, a rig folder, patch reproductions) were copied first to
`artifacts/worktree-salvage-2026-12-13`. Waiting for the pilot's OK.

### Worktrees to check before removing

Most worktrees of merged or superseded branches hold nothing else. These hold uncommitted files; compare them before the
worktree goes:

- `r10-lrp-pairing`: `lrp_cull.h` and `lrp_cull_test.h` (staged) differ by hash from both `lrp/s5-cull` and `lrp/integ`,
  and `test_main.cpp` is modified. Probably an early draft; compare it with `lrp/integ` first.
- `f9-integ`: an uncommitted `KnownComponents.txt`, `tools/etw/etwcap.ps1` and an untracked `test_readout_block1.py`.
- `r10-integ`: an uncommitted `KnownComponents.txt` only.
- Folders in `.claude/worktrees` that git does not know as worktrees (`cockpitrec`, `dlss-day`, `fix64`,
  `stereo-fsr-base`) and the leftover build logs there: look before deleting.

## Fully merged branches (delete candidates)

These have no commit that `r12/integ` lacks (`git cherry` reports none). Nothing is deleted now. Several still have a
worktree: remove the worktree first, after listing its links (see [DEVELOPING.md](DEVELOPING.md#working-in-parallel-people-agents-scripts)).
`main`, `r12/integ` and the branches in work are not candidates.

- Fixes: `fix/app-issues-2026-12-03`, `fix/cheeky-exposure`, `fix/day-gate`, `fix/dcs-2933`, `fix/dcs-2933-f9`,
  `fix/dcs-2933-rest`, `fix/dlss-repair-test-flake`, `fix/f7-a2slots-rt`, `fix/f7-audit-app`,
  `fix/f7-audit-components`, `fix/f7-audit-native`, `fix/f7-cheeky-exit-crash`, `fix/f7-emptyskip2-watch`,
  `fix/f7-fardepth-d`, `fix/f7-misc`, `fix/f7-review3`, `fix/f7-round7-app`, `fix/f7-round7-cheeky`,
  `fix/feature-health`, `fix/issue-64`, `fix/issue65-own-quadviews`, `fix/native-issues-2026-12-03`, `fix/ofxr-drops`,
  `fix/review-r1`, `fix/review-r3`, `fix/review-r4`, `fix/review-r5`, `fix/review-r7`, `fix/ui-text-census`,
  `fix/water-mode3-margin`, `fix/transport-worker-start`.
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
  `robust/s45-scene-dx11`, `robust/s6-layout`, `robust/wave0`, `robust/s7-dev`, `robust/s7a`, `robust/s7b`,
  `robust/s7c`, `robust/s7d`, `robust/ofxr-fg-keys`, `robust/water-merge`.
- Integration, release and consolidation: `integ/f7-offline`, `integ/f9-offline`, `integ/frameab-test`,
  `integ/perf-2026-12-03`, `r10/integ`, `r11/integ`, `rc/post-074`, `release/0.7.4` (tagged),
  `review/overnight-2026-12-01`, `cons/f7-native`, `cons/f8-techdebt`, `docs/0.7.5`, `docs/census`,
  `feat/ship-go-levers`, `feat/notices-banner`, `exp/sharp-composition`, `tool/live-rig`, `video/075`.
- Tooling: `tool/f7-live-prep`, `tool/f7-symbols`, `tool/f7-tooling`, `tool/f7-vram-tools`, `tool/frame-ab`.
- Agent and scratch branches: `hermes/workspace`, `worktree-agent-a39384851f150ea35`,
  `worktree-agent-a7b20930832060f3d`, `worktree-agent-ab0080b4de5369928`, `worktree-agent-acc9b0d683b199b3e`,
  `worktree-agent-afacc8fc4dd296b56`.

## Planned, not built

Features and studies that were planned and never built, so they live on no branch. Each has its source and the next
step; measurement ideas that need only a flight are in MEASUREMENTS ([Never measured](MEASUREMENTS.md#never-measured),
[Retest queue](MEASUREMENTS.md#retest-queue)).

| Item | What it is | Source | State | Next step |
|---|---|---|---|---|
| Per-eye single pass | One geometry pass per eye instead of one per view (0.8-1.4 ms estimated) | `native/dcsqvcull/PER_EYE_PASS_DESIGN.md`; dev notes, 0.7 plan ("GPU gains go to 0.7: water skip first, then per-eye single pass") | Prototype parts only (`[Suite] PerEye*`); the all-families prototype was slower (+0.09 ms, 11-19); F1 form weak ([W-12](MEASUREMENTS.md#w-12-per-eye-single-pass-in-f1)) | An F1 measurement, then a decision to build ([Q37](MEASUREMENTS.md#q37)) |
| Perceptual bench (ColorVideoVDP / FovVideoVDP) | A pixel-aligned image-quality bench that would judge lossy levers and FG changes | dev notes, research 12-02; `artifacts/research-2026-12-02/SUMMARY.md` | Not started: the pilot said "not now" (12-02) | Start when the pilot asks (about a week) |
| Dynamic DLSS 5 area (L1) | The DLSS 5 area sized per frame | `artifacts/research-2026-12-02/SUMMARY.md` | Design only | After the perceptual bench |
| Mirrors under FG (GitHub #55) | Cockpit mirrors that stay right in generated frames | `artifacts/mirrors-study/STUDY.md` | Study only | A checks line, then mirror-aware FG, then an opt-in |
| Pimax prediction-horizon probe | Reads how far ahead the Pimax runtime predicts, to size the lead told to DCS | `artifacts/fg-ideas-2026-12-03/IDEAS.md` idea 2; `artifacts/fg-ideas-2026-12-03/predprobe/` | Built, never run | Run it with the headset worn ([Q30](MEASUREMENTS.md#q30)) |
| Avionics HMD as a separate layer | Quad Views' `allow_avionics_HMD_as_separate_layer` with our layers | `artifacts/audit-2026-12-08/live-ready/RUNNER_PLAN.md` §5 | Never flown | One start ([Q38](MEASUREMENTS.md#q38)) |
| VRAM X2 / X3 / X4 | Resource census, texture GC at FLY, lazy evict under pressure | RUNNER_PLAN §5; `perf/f9-vram-keys` (2.9.32 only) | Census keys on a parked branch; never flown | Port, then fly ([Q34](MEASUREMENTS.md#q34)) |
| A2 presenter variant "f" | Another free-cadence presenter design | `artifacts/fable-audit-2026-12-07/PLAN.md` "a2-judder" | Design only; OFXR 0200 dropped (the pilot wants the best implementation only) | None until OFXR 0222 has flown ([Q6](MEASUREMENTS.md#q6)) |
| Visual / Realism GUI group | Switches for the colour, night, glare, depth-of-field and G-vision options | dev notes, Visual / Realism group (10-16, 10-20) | Built: Color mode, Fine-tune, Night vision, Light glare, Eye-focus blur and G-force vision are app options (LEVERS, Colour and visual realism). Not built: a control for `[Night] NightTone` (research R37, dev-only) | None unless the pilot wants Night tone in the app |
| Options review leftovers | Seven EXPERIMENTAL labels and options without a measured value | dev notes, option review (12-02); `artifacts/options-review-2026-12-02/TODO.md` | Parked by the pilot until after 0.7.4; part applied in 0.7.5 | Offer the list again before the release ([Q39](MEASUREMENTS.md#q39)) |
| Drain batching for the submit thread | Batches the 1,244 drains per frame under FG | `artifacts/audit-2026-12-10/cum-0810/FINDINGS.md` | Not built | Build, then the FG-on read ([Q19](MEASUREMENTS.md#q19)) |
| Small ideas never measured | Shader candidates, FG at 1X input copies, Cheeky prewarm, load-to-3D cuts and others | MEASUREMENTS, [Small ideas, never measured](MEASUREMENTS.md#small-ideas-never-measured) | Not built | Pick one, build, measure |
| Helmet symbols pre-compensated for the compositor (GitHub #64) | Under FG every image of a pair carries the real frame's pose; the compositor's head correction then drags head-fixed symbols (IHADSS, JHMCS) with the world for N-1 refreshes (sawtooth at the sim rate; inferred from OFXR code, not measured). Option A: re-add the helmet symbols in every shown image shifted by submitted-to-display rotation; B (fallback): own VIEW-space layer; plus Quad Views sharpening on the symbol window for the jagged edges | issue #64 analysis 2026-12-11 (0.7.5 package 12-09: helmet path engaged, 720/720 views, 0 fallbacks; window cut on ~10 % of view-frames) | Diagnostic built: OFXR 0224 `[diagnostics] pose_drift` on `diag/hmd-pose-drift` (parser `tools\rig\pose_drift.py`), not flown; options A / B not built | One pilot flight with the key ([Q42](MEASUREMENTS.md#q42)), then option A (~1 week) if CONFIRMED |
| FG mode in flight and Auto thresholds (GitHub #68) | A "native" pin at 1X, a hotkey, and a "native below refresh" policy with user thresholds (each needs OFXR work). The live switch Auto / 2X / 3X and the summary's CPU p90 against its limit are merged into r12/integ (flight: Retest queue Q40) | issue #68 analysis 2026-12-11 (Auto stayed 2X: CPU p90 15-16 ms vs 13.2 ms limit; no-FG run 68 fps median, GPU-bound) | Live switch and summary built (`feat/fg-live-mode`); pin, hotkey, thresholds not built | the native pin and hotkey (medium): a new live OFXR key and a cadence-controller hold |
| Packed distant trees never engage on users' installs | Users' metashaders2 caches hold 0-2 speedtree files (pilot: 477), so the tree packing finds no tree shaders | issues #67 and #68 packages, 2026-12-11; cause found offline 2026-12-11: DCS loads its terrain shaders, trees included, from the caches each map ships (`<install>\Mods\terrains\<map>\misc\metacache\base\*.meta2`) and never writes them to Saved Games; the pilot's metashaders2 is full only because ATMOSX changes a dependency. The scan read only Saved Games | Fixed on `fix/bbpack-shipped-caches` (the scan also reads the maps' shipped caches and Saved Games map mods; dev key `[D3D] BillboardPackShippedOnly`); not merged, not flown | Merge, then [Q41](MEASUREMENTS.md#q41) |
| Gaze ring reader (code review 2026-12-11, 01) | `drain` copies ring slots the 500 Hz sampler (`poll_main`, `pupil_shift_layer.cpp`) can overwrite meanwhile: the copy is dropped afterwards, but the concurrent access is still a data race | `docs/CODE_REVIEW_2026-12-11.md` (the reviewer's file, not in git), 01 | Merged into r12/integ 2026-12-11: a sequence counter per slot (`gaze_ring.hpp`), fields as relaxed atomic words; `gaze_ring_tests` (writer at varying rates, reader stalled more than a ring, rings of 4 to 1024) passes. The layer DLL itself is only syntax-checked | Merge, then the next full pupil shift build and its ctests |
| End DCS bound to the DCS it warned about (code review 2026-12-11, 07) | The confirmation is not tied to the process that looked stuck: a new DCS still without a window could be ended in its place | `docs/CODE_REVIEW_2026-12-11.md`, 07 | Merged into r12/integ 2026-12-11 (not merged): the warning keeps each DCS's PID and start time, the page sends them with the confirmation, and End DCS ends only those, refusing with "DCS restarted meanwhile; nothing was ended." | Merge the branch |
| Back to stock DCS summary counters (code review 2026-12-11, 10) | "Restored N original files" also counts files left in place (destination gone, newer version kept) | `docs/CODE_REVIEW_2026-12-11.md`, 10 | Merged into r12/integ 2026-12-11 (not merged): restored, left as changed, folder gone and not restored are counted apart ("Restored 12 original files; 2 left as you changed them; 1 in a folder that no longer exists") | Merge the branch |
| Preset list and an odd file name (code review 2026-12-11, 09) | A preset file with a name no preset can have broke the list | `docs/CODE_REVIEW_2026-12-11.md`, 09 | Fixed by eb814726 (such files are left out of the list) | None |
| Light Live path (code review 2026-12-11, 04, 13, 14) | Warm Live edits are cheap (hash and runtime caches, 9662b3ae, b1a90100), but the first edit after the app restarts during a flight re-reads and re-verifies the 266 MB DLSS 5 runtime (about 1 s of a core, plus Defender), and a pending non-live change builds 2 + N plans per edit | `docs/CODE_REVIEW_2026-12-11.md`, 04 | Merged into r12/integ 2026-12-11 (not merged): a `live` flag on Preview / DeploymentPlanner takes the saved runtime's and the components' recorded hashes and re-verifies nothing (Launch and Apply keep the full check); Live work runs at BelowNormal; the `Live:` log line gives ms and bytes hashed; a cold-cache test (under 1 MB hashed, no private runtime copy) and a parity test against the full plans | Merge the branch |
| Last Flight cache cap (code review 2026-12-11, 12) | Each Pimax session's log has a new name, so the static cache keeps one entry per session (a few MB per app run) | `docs/CODE_REVIEW_2026-12-11.md`, 12 | Merged into r12/integ 2026-12-11 (not merged): the cache is cleared past 48 entries | Merge the branch |
| Pimax Vertical Offset shown but not used (code review 2026-12-11, D4) | With From Pimax Play and the bundled Quad Views the readout shows Pimax's offset (default −10), which is not applied | `docs/CODE_REVIEW_2026-12-11.md`, D4 | Merged into r12/integ 2026-12-11 (not merged): the row reads "Vertical Offset -10 (not used by bundled Quad Views)" with the bundled Quad Views | Merge the branch |
