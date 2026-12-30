# Parked work

Work that exists only outside the integration branch: local branches with commits that `integ/refactor-1225` does not hold,
the tooling that lives on them, and features that were planned but never built. State: `feat/glare-scale` 06478b36 (0.8.4 and
the notice published after it), 2026-12-27; the unmerged table was regenerated from git against it that day. The merged tables
below are the record of the earlier rounds.

How it was checked: `git rev-list integ/refactor-1225..<branch>` plus `git cherry integ/refactor-1225 <branch>` (a
patch-equivalent or rebased copy counts as merged). `main` and the tags up to `v0.8.4-preview` (f24bddb5) are ancestors of
`integ/refactor-1225`: nothing shipped is missing from it.

The verdicts behind each row are in [MEASUREMENTS.md](MEASUREMENTS.md) (what is still owed: its
[Retest queue](MEASUREMENTS.md#retest-queue)); the keys in [LEVERS.md](LEVERS.md). Paths under `artifacts/` are in the
developer's local evidence folder, which git ignores.

## Merged into integ/refactor-1225

`integ/refactor-1225` starts at `feat/view-angles` and became 0.8.2 (d84236b2) and 0.8.3 (d2526f19); `feat/glare-scale` goes on from it and became 0.8.4 (f24bddb5). It holds the code clean-up of 2026-12-25 (rejected
experiments out of the engine, the engine tests in parts, the three patched layers as plain sources), Fast head-turn
compensation ([EDGE_LEAD](EDGE_LEAD.md)) and the fixes of the review rounds. Its topic branches (`cons/*`, `fix/*`,
`feat/clear-edges*`) are all merged by commits that name them: `git log --merges f99a905f..d84236b2`.

## Merged into feat/view-angles

`feat/view-angles` starts at `integ/next`, which starts at 0.8.1 (f99a905f). Merged since 0.8.1:

| Branch | Head | Merged as |
|---|---|---|
| `integ/next` with `fix/third-class-end2` | 9715d43a | the engine, frame generation and Quad Views work after 0.8.1; an empty item is left out only when one behind it sets its vertex buffer slots |
| `feat/quadviews-one-sharpened` | 67f75949 | Quad Views 0046, one sharpened picture for both eyes ([K4](MEASUREMENTS.md#r1222-k4)) |
| `fix/layers-next` | 78be5afa | OFXR 0279 to 0281: a late composed image, a refused swapchain and a second generated slot are tried again |
| `research/r1222-H`, `research/r1222-a`, `research/r1223-trees` | 5c7b4468, 4c1601ee, 0dba724d | levers and counters, all off by default: `EmptyItemSkipCascade` [GO](MEASUREMENTS.md#r1223-cascade-empties), `EmptyItemSkipLean` [NO-GO](MEASUREMENTS.md#r1223-lean) (code removed 2026-12-25, tag `archive/2026-12-25/before-cleanup` (58dc5e5c)), `EmptyItemSkipVert` [NO-GO](MEASUREMENTS.md#r1223-vert), `BillboardSmallMeshes` [NO-GO](MEASUREMENTS.md#r1223-treemaps), A1's counter |
| `feat/flow-fence-default`, `feat/treecull-default`, `rc/080-cand` | e0f7edab, efdfd6b9, 04f56fdf | the defaults of 0.8.0; the cull's own gate on slower cards (4a5af025) came after 0.8.1 |
| `feat/star-size`, `feat/view-fixes` | 4cc6bed1, abab9b59 | Even lights ([lamps and glare](MEASUREMENTS.md#even-lights), [stars](MEASUREMENTS.md#stars-by-angle)); light glare and night blur in large views |
| `fix/monocle-rim` | f8f93004 | OFXR 0282 the AH-64D's monocle rim, 0283 options kept after a change in flight ([GO](MEASUREMENTS.md#q-new-fix-monocle-rim)) |
| `review/pr84` | 4dd39106 | Move focus with head angle (pull request 84) |
| `fix/pimax-fine-focus` | 6e23e9fa | Pimax Play's Fine mode at its real size (GitHub #85); a profile it would enlarge keeps its size. `fix/pimax-quick-focus` was taken out again: Quick 30 stays 30% |
| `feat/dlss-off-note` | 7fd4626f | the DLSS tab says when DLSS is off in DCS (GitHub #87) |
| `fix/stall-note` | 2eec438c | OFXR 0284, the stall note (GitHub #86) |
| `docs/github-refresh` | 820c5223 | README and guide for pilots, BUILDING.md |

## Merged into integ/0.8

`integ/0.8` contains `integ/levers-079` (571dd099), which starts at `main` (bc45c1d3) and holds the 0.7.8-preview.2 release (`v0.7.8-preview.2`). The rows below
left the unmerged table when their branch was merged there; the branches themselves are now archive tags
([Cleanup 2026-12-21](#cleanup-2026-12-21)).

| Branch | Head | Merged as |
|---|---|---|
| `research/r1222-k` | 9b442fbf | the finished mission's private DLSS 5 memory given back at a restart ([row](MEASUREMENTS.md#r1222-k1)) |
| `research/r1222-I`, `-j`, `-l`; H's locks | cdf0c153, b34ee390, d1d6859b, 95b3ae5b | compute cull floor and memory, trees by limit, OFXR 0275 and 0276, CPU Boost helper and Free VRAM figures, upload statistics without locks ([round](MEASUREMENTS.md#research-round-2026-12-22)) |
| `fix/r1222-*`, `fix/80-*`, `fix/64-3x`, `feat/ui-080`, `fix/ui-080-rest` | see git | the 0.8 fixes, GitHub #80 and #64, the new interface |
| `fix/64-helmet-3x` | 6f6fe512 | helmet symbols and Sharp HUD taken again when DCS runs an OverlayHDRPassDLSS before the OverlayHDRPass (GitHub #64); live check: [Q84](MEASUREMENTS.md#q84) |
| `docs/levers-079-records` | 06c4577f | merged 2026-12-21 (659c080a): the ledger of the 12-21 battery and its reader fixes |
| `fix/flaky-timing-tests` | 0c69517c | merged 2026-12-21 (6c42b6c0): DcsQvCull's timing tests run alone after the parallel builds; audio slow-core check waits for the back-off |
| `feat/diag-ofxr-summary` | c39714c3 | merged 2026-12-21 (f6dc2e49): the diagnostic package and "Copy text" name the session's FG mode, late frames, busy refusals, release offset and the #79 smearing risk |
| `fix/recover-archived` | 0beae0dd | merged 2026-12-21 (55196c73): VB pin GPU test comment, shadow slab-mask ledger rows, DEVELOPING build order, PayloadLean=2 (Q72) ported from the research line |

## Merged into r12/integ

`r12/integ` starts at `r11/integ` (9e07e4ed). The rows below left the tables further down when their branch was merged
there.

| Branch | Head | Merged as |
|---|---|---|
| `docs/census` | b78ffac7 | this registry (LEVERS, MEASUREMENTS, ROBUSTNESS, PARKED, docs/README, `tools/check_levers_doc.py`) |
| `perf/w18-srv-tail-trim` | 370fd2f5 | merged 2026-12-12 (the raw_model_time.h build fix was already in r12; kept r12's). [Model] SrvTailTrim written with State filter, on by default (GO 2026-12-12) |
| `research/ctx-table-guard` | ee7116a5 | merged 2026-12-12: the context table guard in split_filter.h (ChainFast, ShaderFast, the heat-pass watch and fixation depth run fully with SplitFilter 0); WARP-tested; flown 2026-12-12: PASS with SplitFilter 0 ([Q45](MEASUREMENTS.md#q45); the ReShade start not flown) |
| `feat/turbo-visible` | 7ce12ce3 | Quad Views Turbo mode for every pilot while frame generation is off (GitHub #66); merged 2026-12-11 (interface smoke check runs in the release build) |
| `feat/refusal-reason` | b6904caa | the engine status names why a part turned itself off (GitHub #67), with tests; merged 2026-12-11 |
| `feat/fg-live-mode` | 6d8c4182 | frame generation Auto / 2X / 3X switchable in Live mode, flight summary names DCS's CPU frame time against the 1X limit (GitHub #68); merged 2026-12-11, flown 2026-12-12 on cand-r12d: PASS ([FG mode live switch](MEASUREMENTS.md#fg-mode-live-switch)) |
| `fix/bbpack-shipped-caches` | c3d920e3 | Packed distant trees read the maps' shipped shader caches too, so they work on a standard DCS install (found in the #67/#68 packages); merged 2026-12-11, flight check [Q41](MEASUREMENTS.md#q41) |
| `diag/hmd-pose-drift` | f506291d | OFXR 0224 `[diagnostics] pose_drift` (off by default) and `tools/rig/pose_drift.py`: per image of a pair, the angle between the submitted and the displayed head pose (GitHub #64); merged 2026-12-11, first compile in the next OFXR build, flight [Q42](MEASUREMENTS.md#q42) |
| `fix/review-2026-12-11-b` | 3b51125a | external review 04/13/14 (light Live plans, BelowNormal, ms + bytes on the `Live:` line), 07 (End DCS bound to the DCS it judged), 10 (Back to stock counters), 12 (Last Flight cache cap), D4 (Pimax offset label); merged 2026-12-11, smoke checks run in cand-r12d |
| `fix/gaze-ring-race` | 3f9af7d1 | pupil shift's gaze ring race-free (sequence counter per slot, `gaze_ring.hpp`, ctest `gaze_ring`, TSan clean), external review 01; merged 2026-12-11, first layer build in cand-r12d |
| `research/sfilt-gpu-regime` | 9dde1ec6 | Q43 split filter in the GPU-limited regime and by op family: protocol, arms, `readout_sfiltgpu.py` (docs only); merged 2026-12-11, flown 2026-12-12 / 12-14, closed |
| `research/backlog-prep` | 917b8872 | Backlog readiness: specs Q9 / Q14, GPU map reader (Q44), Q35 reader and rig scripts in the live folder, calendar windows (docs and tools only); merged 2026-12-12 |
| `fix/ofxr-0219-lock` | cdabc2ab | OFXR 0222 "free cadence own wait" (the 0219 3X lock), with its callreplay fixture test; merged 2026-12-11, engage NOT RESOLVED 20:20 ([Q6](MEASUREMENTS.md#q6)) |
| `fix/ofxr-free-cadence-trim` | 3052faf4 | OFXR 0223 "free cadence two periods" (a planned frame takes at least two periods: single 1X frames pinned the trim and alternated 2/3), with its replay test; merged 2026-12-11; flown 2026-12-12: engage GO, the A/B NOT RESOLVED ([Q6](MEASUREMENTS.md#q6)) |
| `fix/ui-text-census` | 5d2aa432 | UI text census, including the follow-up (hidden water without the EXPERIMENTAL tag) |
| `tool/live-rig` | aaf2c1a7 | `tools/live` (history copy of the rig and verdict readers; the working copies stay in `artifacts\`) |
| `video/075` | 9283bd3e | 0.7.5 video stills (v075-*) and the two documentation views in `WebVerification.cs` |
| (none: commit eb814726 on r12/integ) | eb814726 | code review 2026-12-11, 09: a preset file with a name no preset can have no longer breaks the preset list (such files are left out) |
| `diag/rt-measure` (part) | 7c0c37df | re-applied by hand: `[Profile] Payload` (profiler.h, config, its tests) and the LightDiag ULP / size buckets and light steps (cascade_cache.h, its tests). Not applied: QuadtreeWalk v2 (zone-check rule) |
| `exp/sharp-composition` | b50fc5cf | OFXR 0141 `[ofxr] sharp_composition` as 0141 (no clash: 0141 was free; the whole series up to 0236 applies in order on the pinned fork), app field `frameGenSharpComposition`, written 0. Stays off until the pilot's blind headset test |
| `r10/integ` (OFXR 0219) | b41177f7 | OFXR 0219 (free cadence, its own time; was held as WIP in `tools/fgpace/wip`) and the `tools/fgpace` replay's trim_floor; no new ini key. The series with 0141 and 0219 applies in order. Flown 2026-12-11: still locked at 3X (MEASUREMENTS, [OFXR 0219](MEASUREMENTS.md#r12-ofxr-0219-free-cadence)) |
| `feat/ship-go-levers` | e4a4a41e | ships `[D3D] BillboardPrefilterCache` with Faster distant trees and Cheeky `DcsTransportWorker` with DLSS 5 (profile field `neuralTransportWorker`); VB pin at creation and trees by limit stay dev-only |
| `robust/cpuopt-sound` | ffe45931 | dcs-cpu-opt sound cull resolved by content (no ed_sound build allowlist); UI texts for sound, terrain lookup and ground routes |
| `robust/water-merge` (supersedes `perf/f9-water-merge` 258b8653) | dbd82a79 | `[Water] MergeWaterSample` (with MergeLogSec, FrustumLogEvery, `[Log] LogicWait`) found by content on 2.9.33; default 0. Live A/B 2026-12-11 (`20261211-0237`): NO-GO, not exact (6262a4d1). Merged code removed 2026-12-25, tag `archive/2026-12-25/before-cleanup` (58dc5e5c) |
| `robust/s6-layout` | 52cb60f3 | SceneLayout and OverlayCpu levers learnt from DCS code (`scene_layout_check.h`; `ovl_cpu.h` tables removed); the dead SigScan path removed (retired key). Conflicts with robust/water-merge in `gen_resolve_manifest.py` and `test_main.cpp` kept both sides; `manifest_gen.h` regenerated by the generator (`--check` clean), not hand-merged |
| `feat/notices-banner` | 976fa82d | signed notices feed and Home cards, the DCS build line, app settings notices / dismissedNotices, `scripts/sign-notices.ps1`. One conflict: DEVELOPING.md (Keeping track of levers + Notices, both kept) |
| `robust/s7-dev` (with `robust/s7a` 9b2b3f1c, `robust/s7b` 04415c76, `robust/s7c` a3334116, `robust/s7d` 99f99e85) | 1073d668 | merged as 48387e98: dev levers and counters resolved by content (task timing, join tail, direct upload, FX Apply, forward counters, terrain counters, empty skip, oracle, motion probes, G-buffer recorders); zone-check guard in `gen_resolve_manifest.py`; FocusTwin retired. LEVERS conflict: S7 rows kept |
| `robust/ofxr-fg-keys` (supersedes `perf/f9-fg-keys` 44ea34dc) | 4d62c566 | merged as 54f36056: OFXR 0220 free cadence live switch and 0221 frame contract revision 2 (`[Contract] RawModelTime`), ported onto 0219, with the planner ready-pairing fix (live switch 3/3). The pacing suite (chunks 02-03 included) passed in the cand-r12d build on 2026-12-12 |
| `fix/transport-worker-start` | 0270d769 | merged as 74426874: transport worker start-up stall fixed by the warm-start gate (3639a84e), DLSS-NR create inline, fence and job-storage guards; the worker is on by default again since fff591cf; start-up check PASS 2026-12-11, 4 of 4 starts clean by the amended rule ([Q1](MEASUREMENTS.md#q1)) |

## Branches with unmerged work

"Unique" counts the commits `git cherry` reports as not in `integ/refactor-1225`.

| Branch | Head | Unique | What | Last verdict | What it needs | Recommendation |
|---|---|---|---|---|---|---|
| `codex/building-packets` | 8092cb41 | 1 | Codex's experiment in its own worktree (outside this repository folder), branched from 93e9b705 | In work | Its owner decides | **Not to touch** (see "In work elsewhere") |
| `research/fable-2026-12-13` | c98d5dec | 1 | Another agent's research of 2026-12-12 / 13 (shadow order / retry, building, terrain and tree probes, water / SSAO, passive budgets; docs/DCS_*_2026-12-1*.md, scripts, patches against 686262a7) and the 2026-12-11 code review | No GO in any item | Nothing to merge | Keep as research; read there |
| `feat/far-depth-direct-read` | 95785e4a | 2 | Far depth reads DCS's own HDR picture instead of a second copy. Off by default | Built, not flown | A flight with the gain and the picture compared | Keep; not in a release before the flight |
| `feat/one-walk` | 3fec34bb | 7 | `[D3D] TerrainOneWalk`: a terrain item's parameters from a flat list. Off by default | Built and reviewed, not flown; a small gain estimated | The flight its documents describe | Keep; not in a release before the flight |
| `feat/pixel-count` | 54d565ba | 6 | How many pixels DCS renders, beside the Quad Views settings | Built, not merged | The pilot's look | Merge in the next version |
| `feat/preset-update` | 57341bc2 | 3 | Presets: Update puts the current settings into a preset you have (GitHub #89) | Built and reviewed, not merged | The pilot's look | Merge in the next version |
| `fix/crew-menu-ghost` | bbab185c | 3 | Tests and a log line for crew menus beside the IHADSS under frame generation | Built, not merged | A flight log from a user who sees the ghost | Merge its tests in the next version |
| `fix/foveated-busy-one-layer` | d46b383e | 1 | A frame refused as busy is composed into one layer too, instead of going out as two (GitHub #100) | Compiled only | Build and its four new tests; then a look with Foveated frame generation | Merge in the next version |
| `fix/hunt-native` | bf2ae422 | 1 | FidelityFX frame generation: the hidden Motion resolution no longer applies | Not merged | A look at whether the value can still reach the layer | Merge or drop in the next version |
| `fix/late-frame` | f18b8eaa | 1 | The two-layer colour test names the captures, slot and queue waits of a wrong image and keeps its folder | Diagnostic for a rare test failure | nothing | Merge in the next version |

## Archive tags (closed work)

Since the 2026-12-13 cleanup closed work is kept as tags (`git tag -l 'archive/*'`), not branches: the commits stay and
`git switch -c <name> <tag>` brings a branch back. Tags are named `archive/<date>/<branch with - for />`. "Unique" is the
count when the branch was archived.

| Branch | Head | Unique | What | Last verdict | What it needs | Recommendation |
|---|---|---|---|---|---|---|
| `perf/w11-prefilter-notes` (tag `archive/2026-12-13/perf-w11-prefilter-notes`) | 9e9d2e2e | 1 (built 12-12, suites pass; flown 12-12 round 20261212-1855: closed, nothing to remove: no-note draws 0.0/f, unknown-size reads 0.5/f, 0 learned / 0 memory refusals) | W-11 N1: `[D3D] BillboardPrefilterNotes` (0 off, 1 on, 2 verify), billboard prefilter refusals remembered until DCS's next IA set, one-way exact, d3d11 only | [closed 2026-12-12 (W-11, Q21): nothing to remove](MEASUREMENTS.md#w-11-prefilter-from-notes-one-way-n1) | Nothing | Archived 2026-12-13 (tag only) |
| `perf/ctx-lock-measure` (tag `archive/2026-12-13/perf-ctx-lock-measure`) | 1c4623c1 | 2 (built 12-12, suites pass; flown 12-12: closed, protection stays off with FG on (OFXR D3D11 bridge, no interop), no lock to bias; see Q20) | b.1 step 1: `[D3D] CtxLockWait` in-frame context-lock probe, `tools/ctxlock_readout.py` (rules pre-registered), `biased_lock.h` (design, not wired), `CtxLockTests --bench` | [closed 2026-12-12 (W-2, Q20): no lock to bias with FG on](MEASUREMENTS.md#w-2-biased-d3d11-context-lock-b-1-l1-lock-cost-u) | Nothing, unless d3d11's protection comes on in the pilot's regime | Archived 2026-12-13 (tag only) |
| `claude/perf-terrain-recorder-696cbf` (tag `archive/2026-12-13/claude-perf-terrain-recorder-696cbf`) | b46b76f2 | 25 | `[TerrainRec] Observe, Replay, Verify, VerifySec, Alternate, Block, LogSec` and `[TerrainCensus] On, Every, Block, Sec`: the terrain shadow recorder (about 7k lines, 4 tests) | NO-GO on a modelled floor at FG off, never measured; [W-3](MEASUREMENTS.md#w-3-terrain-shadow-recorder-trec) closed by decision 2026-12-25 | Nothing planned. A new try: the per-item stock cost on accepted items, one FG-on read | Archived 2026-12-13 (this tag, the 2.9.32 form); the 2.9.33 port at tag `archive/2026-12-25/before-cleanup` (58dc5e5c) |
| `lrp/integ` (tag `archive/2026-12-13/lrp-integ`) | dc0eb30d | 12 | `[Views] LrPeriphery, LrPair, LrPairPasses, LrPairModels, LrPairTerrain`: the ceiling plus the S1-S8 left/right periphery pairing (VS clone, RT slices, capture, GPU exactness, cull, passes, PS, guard, terrain per eye). Superset of every `lrp/*` branch | Pairing NO-GO after the S9 verify (eye order blocks decal, forward and water; ~0-0.07 ms net). Ceiling GO-TO-BUILD (−1.44 ms) is not reachable exactly. Objects-only variant (LRP-O): NO-GO 2026-12-21 (offline study): the −0.65..−0.75 ms was a ceiling-only mode that leaves out right-eye draws, not a lever. The exact part is the right view's recorder replay plus collect, 0.10–0.17 ms gross, about 0 net after the pairing's own cost (−0.15..+0.07); decal, forward, cockpit forward and depth extras are blocked by DCS's view order and shared lists/lights buffers (VERIFY-S9, R120b); 2.9.34 unchanged there. Sources: artifacts/audit-2026-12-09/lr-periphery/REACH.md, VERIFY-S9.md, artifacts/audit-2026-12-10/reopen/PLAN.md, artifacts/audit-2026-12-12/04-next-performance-levers.md, lrp_passes.h at archive/2026-12-13/lrp-integ. | Nothing ([LRP-O](MEASUREMENTS.md#lrp-objects-only-lrp-o)) | Archived 2026-12-13 (tag only) |
| `dlss/day-artifact` (tag `archive/2026-12-05/dlss-day-artifact`) | 7247f253 | 6 | `[DLSS] EdgeRepairFlatMode` (kAccChroma: chroma from an accumulation of the world), the kAccUnjit sweep, the day-artifact harness, KnownComponents of the A/B build | Discarded 12-02: kAccChroma gave no live gain and costs two textures per view | Nothing; the harness copy is in the artifacts | Archived 2026-12-13 (tag only) |
| `exp/dlss-exposure` (tag `archive/2026-12-05/exp-dlss-exposure`) | 56950d1b | 2 | `[DLSS] HistoryFix` prototype; `dlss_history_harness` A1 exposure mode | Offline verdict: not worth shipping (`HISTORY-FIX-PROTOTYPE.md`) | Nothing | Archived 2026-12-13 (tag only) |
| `archive/wip-chainfast2`, `archive/wip-threeviews`, `archive/wip-vbspread` (tag `archive/2026-12-05/archive-wip-chainfast2, -threeviews, -vbspread`) | 2ca79987, f382859d, 2a811308 | 1 each | Uncommitted worktree state saved in the 12-05 cleanup (patch copies in `artifacts/repo-cleanup-2026-12-05/wip`). The levers are merged (ChainFast 2, spread) or closed (three views). Keys only here: `[Views] ThreeViewsBlock, ThreeViewsForce, ThreeViewsKeyBlind, ThreeViewsMonitorSec, ThreeViewsVoteOnKey, ThreeViewsVoteOffKey`, `[Log] ArchiveSessions` (wip-threeviews); `[D3D] InstancedCensusSec, InstancedCensusRun` (wip-vbspread) | — | Nothing | Archived 2026-12-13 (tag only) |
| `archive/wip-ground`, `archive/wip-dlss-parts` (tag `archive/2026-12-05/archive-wip-ground, -dlss-parts`) | 842bb2b9, ebfe548a | 1 each | The same, for the ground-levers and DLSS parts-cost research instruments. Keys only here: `[Log] ThreadBusy` (wip-ground); `[DLSS] PartsCost, PartsCostBlock, PartsCostLogSec` (wip-dlss-parts, also on `exp/edgerepair-lists`) | — | Nothing unless those instruments are needed | Archived 2026-12-13 (tag only) |

### In work elsewhere: not to touch

- `codex/building-packets`: Codex's experiment, in Codex's own worktree outside the repository folder, branched from
  `r12/integ` 93e9b705 on 2026-12-13. Its result comes back as a branch to review; nothing here changes it.
- `research/fable-2026-12-13` (c98d5dec, from `r12/integ`): another agent's research of 2026-12-12 / 13, committed
  as found in the main checkout during the cleanup: shadow order / retry, building, terrain and tree probes, water and
  SSAO, passive budgets (`docs/DCS_*_2026-12-1*.md`, its scripts and patches), and the 2026-12-11 code review. None
  reached a GO. Read it there; nothing of it is in `r12/integ`. The main checkout is back on `main`; `foveated-fg` is
  the tag `archive/2026-12-13/foveated-fg`. The pilot's Patreon drafts (`docs/patreon/`) stay untracked in the main
  checkout.
- `hermes/workspace`: its own checkout (`DcsControl-hermes`), merged; left to its owner.

### Cleanup 2026-12-13

Done with the pilot's OK, by `scripts/prune-worktrees.ps1` (dry run first, then `-Apply`):
- 79 worktrees removed (about 71 GB: `artifacts/native` builds, old release folders, test leftovers), with their inner
  links removed one by one first; the main checkout's `.cache` and `.tools` were counted before and after (unchanged).
  The few evidence folders inside them had been copied to `artifacts/worktree-salvage-2026-12-13`.
- 166 local branches deleted: every branch `r12/integ` already holds (`git branch --merged` or `git cherry` empty) and
  the superseded ones (`perf/f9-fg-keys`, `perf/f9-water-merge`, `lrp/s1-clone` to `lrp/s8-guard`, `lrp/wave1`,
  `perf/f9-lr-periphery`, `dlss/day-aclf-live`, `archive/wip-dlss-aclf`, `exp/edgerepair-lists`, `perf/f7-a2-best`,
  `perf/f9-submit-chain`, `feat/ofxr-submit-offthread`, `feat/migrations-075`): their work is in `r12/integ` in another
  form or in `lrp/integ`. Every head before the cleanup is listed in
  `artifacts/worktree-salvage-2026-12-13/branches-before-prune.txt` (`git branch <name> <sha>` restores one while git
  still holds the commit). `release/0.7.4` survives as its tag.
- Folders in `.claude/worktrees` git did not know (`cockpitrec`, `dlss-day`, `fix64`, `stereo-fsr-base`: empty but for
  test links) and 13 old build logs there removed; the two full dumps of the 12-11 start-up stall (90 GB) deleted, their
  cdb analyses and minidumps kept.

Second pass the same day: the three worktrees with uncommitted files (`r10-integ`, `f9-integ`, `r10-lrp-pairing`) were
saved as patches in `artifacts/worktree-salvage-2026-12-13/uncommitted` and removed with their branches; f9-integ's
uncommitted `tools/etw/etwcap.ps1` fix (back-to-back capture sessions) went into `r12/integ` (e1f5880a). The branches
closed by flights or verdicts (W-11, W-2 probe, LR periphery, terrain recorder, DLSS day-artifact and exposure, the
`archive/wip-*` records) became archive tags, and every superseded branch deleted in the first pass that had commits of
its own got a tag too (`archive/2026-12-13/*`), so git keeps all of them.

Left: `main` (the main checkout), `r12/integ`, `perf/f9-vram-keys`, `diag/rt-measure`, `research/fable-2026-12-13`,
`codex/building-packets`, `hermes/workspace`.

### Cleanup 2026-12-21

Housekeeping round (`chore/housekeeping-1221`). Every branch below was fully merged into `integ/levers-079`; each got an
annotated tag `archive/2026-12-21/<branch with - for />` at its tip before `git branch -D`. Heads before the round:
`artifacts/worktree-reports/branches-before-2026-12-21.txt`.
- With their worktrees (clean, no directory links inside, idle for more than two hours; only git-ignored build output
  was lost): `dev/empty-skip-078`, `dev/fg-offset-078`, `dev/tree-cull-078`, `dev/ccull-078`, `fix/q82-grass-settle`
  (the five `agent-*` worktrees), `feat/diag-ofxr-summary`, `docs/hygiene-1221`, `fix/emptyskip-check-stall`,
  `fix/flaky-timing-tests`, `docs/levers-079-records`, `fix/recover-archived`.
- Without a worktree: `fix/cadence-deep-panels` and the five `worktree-agent-*` branches (all at the 0.7.8-preview.2
  tip).
- Left on purpose: the research line (`integ/research-2026-12-20`, `dev/terrain-d3d12`, `dev/tree-cull-res5`,
  `dev/empty-skip-measure`) and `research/dlss-cost` (unmerged, see the table above); `feat/late-helmet-symbols` (its
  worktree `fix-ihadss-trail` holds directory links); `dev/empty-items-lever`, `dev/empty-items-flight`,
  `dev/empty-items-flight-readout` (merged, but the empty-items flight is queued and their worktrees were in use that
  afternoon); `feat/video-ui` (merged; its worktree serves the presentation film work); `r12/cand-r12p` (`tools/live`
  points at its worktree `r12-integ`); `codex/building-packets`, `hermes/workspace`, `research/fable-2026-12-13`.

### Cleanup 2026-12-27

After 0.8.2, with the pilot's OK: 74 merged worktrees and their branches removed with `scripts/prune-worktrees.ps1 -Integ
integ/refactor-1225 -Apply`; heads before it: `artifacts/worktree-reports/branches-before-2026-12-27.txt`. In the flight runs'
`state-backup` folders each file that an earlier run holds byte for byte is kept once; what went and where the copy is:
`artifacts/motion-study/fg-diag/state-backup-dedup-2026-12-27.tsv`.

Branches, the same day: every unmerged branch was read against `integ/refactor-1225`. 23 that nothing waits for are now
tags `archive/2026-12-27/<branch with - for />`, and their worktrees are gone. One open idea was in none of the
tables, the held frame start; it is now under [Planned, not built](#planned-not-built). The rest:

- Already in the integration branch: K4, J3, J7, `HookLean`, `ComputeCullFocus` and `TerrainTilesWatch`, which came from
  `research/night-1223`, `research/r1222-B`, `-C`, `-F`, `research/r1223-F1` and `-m`, all inside `research/r1223-n`. Only
  on that tag: the merged-cascade bench and counters ([C1](MEASUREMENTS.md#r1222-c1)), the far-world prototype
  ([F1](MEASUREMENTS.md#r1222-f1), NO-GO) and the tile bench.
- NO-GO or closed: `research/r1222-D` (model LODs), `research/dlss-cost`, `dev/ofxr-stutters` (superseded).
- Records of the 12-20 research line: `integ/research-2026-12-20`, which holds `dev/empty-skip-measure`,
  `dev/terrain-d3d12` and `dev/tree-cull-res5`. Its finished parts were ported long ago.
- `research/r1222-E`: the video memory census, never flown.
- Built, and put aside by the pilot: `feat/sharp-mirror` (sharp window for recordings) and
  `fix/periphery-stability-fade`; `trial/look-1224` holds both and one more fix for the first.
- `dev/focus-corners`: 0.1-0.25 ms of GPU estimated, only with a round focus shape and without Far depth, frame
  generation or DLSS 5. Reopen with one flight of that setup.
- Old forms: `cons/rf-cheeky`, `cons/rf-engine-tests`, `trial/setup-082`, `integ/0.8`.

Three merged branches got a tag of the same kind: `feat/late-helmet-symbols`, `integ/levers-079`, `research/r1226-FG-2`.
What only their worktrees held (signed releases, helmet evidence, two small changes, a bench script) is in
`artifacts/worktree-reports/cleanup-2026-12-27`.

## Removed from the module on 2026-12-25

Closed levers, counters and benches of DcsQvCull whose verdict is in: the code went, the old state is tag `archive/2026-12-25/before-cleanup` (58dc5e5c).
Every lever with its keys and verdict: [LEVERS.md, Removed](LEVERS.md#removed). Closed by decision and not by a measurement: the submission
thread with frame generation on, the terrain shadow recorder and the per-eye single pass in F1. The offline benches at the tag:
`test/srv_update_bench.cpp`, `d3d12_wrapper_bench.cpp`, `d3d12_overlap_bench.cpp`, `d3d11_private_overlap_bench.cpp`,
`d3d_microbench.cpp` and, under `tools/`, `cb_upload_bench`, `guard_bench`, `reopen_bench` and `sps_bench`.

## Planned, not built

Features and studies that were planned and never built, so they live on no branch. Each has its source and the next
step; measurement ideas that need only a flight are in MEASUREMENTS ([Never measured](MEASUREMENTS.md#never-measured),
[Retest queue](MEASUREMENTS.md#retest-queue)).

| Item | What it is | Source | State | Next step |
|---|---|---|---|---|
| Per-eye single pass | One geometry pass per eye instead of one per view (0.8-1.4 ms estimated) | [archive/PER_EYE_PASS_DESIGN.md](archive/PER_EYE_PASS_DESIGN.md); dev notes, 0.7 plan ("GPU gains go to 0.7: water skip first, then per-eye single pass") | Closed by decision 2026-12-25, not measured in F1. Prototype parts only (`[Suite] PerEye*`), code removed 2026-12-25, tag `archive/2026-12-25/before-cleanup` (58dc5e5c); the all-families prototype was slower (+0.09 ms, 11-19); F1 form weak ([W-12](MEASUREMENTS.md#w-12-per-eye-single-pass-in-f1)) | None planned; a later decision starts from an F1 measurement |
| Perceptual bench (ColorVideoVDP / FovVideoVDP) | A pixel-aligned image-quality bench that would judge lossy levers and FG changes | dev notes, research 12-02; `artifacts/research-2026-12-02/SUMMARY.md` | Not started: the pilot said "not now" (12-02) | Start when the pilot asks (about a week) |
| Dynamic DLSS 5 area (L1) | The DLSS 5 area sized per frame | `artifacts/research-2026-12-02/SUMMARY.md` | Design only | After the perceptual bench |
| Mirrors under FG (GitHub #55) | Cockpit mirrors that stay right in generated frames | `artifacts/mirrors-study/STUDY.md` | Study only | A checks line, then mirror-aware FG, then an opt-in |
| Pimax prediction-horizon probe | Reads how far ahead the Pimax runtime predicts, to size the lead told to DCS | `artifacts/fg-ideas-2026-12-03/IDEAS.md` idea 2; `artifacts/fg-ideas-2026-12-03/predprobe/` | Built, never run | Run it with the headset worn ([Q30](MEASUREMENTS.md#q30)) |
| Avionics HMD as a separate layer | Quad Views' `allow_avionics_HMD_as_separate_layer` with our layers | `artifacts/audit-2026-12-08/live-ready/RUNNER_PLAN.md` §5 | Never flown | One start ([Q38](MEASUREMENTS.md#q38)) |
| VRAM X2 / X3 / X4 | Resource census, texture GC at FLY, lazy evict under pressure | RUNNER_PLAN §5; tags `archive/2026-12-20/perf-f9-vram-keys` (2.9.32), `archive/2026-12-20/prep-q34` (2.9.33 port) | Census keys on archive tags; never flown | Build with the port, then fly ([Q34](MEASUREMENTS.md#q34)) |
| A2 presenter variant "f" | Another free-cadence presenter design | `artifacts/fable-audit-2026-12-07/PLAN.md` "a2-judder" | Design only; OFXR 0200 dropped (the pilot wants the best implementation only) | None until OFXR 0222 has flown ([Q6](MEASUREMENTS.md#q6)) |
| Visual / Realism GUI group | Switches for the colour, night, glare, depth-of-field and G-vision options | dev notes, Visual / Realism group (10-16, 10-20) | Built: Color mode, Fine-tune, Night vision, Light glare, Eye-focus blur and G-force vision are app options (LEVERS, Colour and visual realism). Not built: a control for `[Night] NightTone` (research R37, dev-only) | None unless the pilot wants Night tone in the app |
| Options review leftovers | Seven EXPERIMENTAL labels and options without a measured value | dev notes, option review (12-02); `artifacts/options-review-2026-12-02/TODO.md` | Parked by the pilot until after 0.7.4; part applied in 0.7.5 | Offer the list again before the release ([Q39](MEASUREMENTS.md#q39)) |
| Drain batching for the submit thread | Batches the 1,244 drains per frame under FG | `artifacts/audit-2026-12-10/cum-0810/FINDINGS.md` | Not built; the thread itself went on 2026-12-25 (tag `archive/2026-12-25/before-cleanup` (58dc5e5c)). With FG on it was never validly measured | None planned; a new try starts from the tag ([Q19](MEASUREMENTS.md#q19)) |
| Frame start held at a steady 2X | `[ofxr] start_hold_us` (OFXR 0238 and 0239, files 0248 and 0249): xrWaitFrame returns up to 12 ms later, so DCS reads the head and the controls later and the image is younger; alone, and with `busy_wait_us` | tag `archive/2026-12-27/integ-research-2026-12-20`: patches, LEVERS row, queue row `q-new-fg-start-hold` | Built and tested offline 2026-12-16, never flown; missing here until 2026-12-27. DCS spins about 15 ms after its own 7.4 ms of work (measured) | Port to `native/ofxr/source` with its tests, then one start of 15 min: `fly-r12-starthold.ps1`, `readout_starthold.py` |
| Small ideas never measured | Shader candidates, FG at 1X input copies, Cheeky prewarm, load-to-3D cuts and others | MEASUREMENTS, [Small ideas, never measured](MEASUREMENTS.md#small-ideas-never-measured) | Not built | Pick one, build, measure |
| Helmet symbols pre-compensated for the compositor (GitHub #64) | Under FG every image of a pair carries the real frame's pose; the compositor's head correction then drags head-fixed symbols (IHADSS, JHMCS) with the world for N-1 refreshes (sawtooth at the sim rate; inferred from OFXR code, not measured). Option A: re-add the helmet symbols in every shown image shifted by submitted-to-display rotation; B (fallback): own VIEW-space layer; plus Quad Views sharpening on the symbol window for the jagged edges | issue #64 analysis 2026-12-11 (0.7.5 package 12-09: helmet path engaged, 720/720 views, 0 fallbacks; window cut on ~10 % of view-frames) | Diagnostic built: OFXR 0224 `[diagnostics] pose_drift` (parser `tools\rig\pose_drift.py`), not flown. Option A built 2026-12-13 on `fix/hmd-reticle-headlocked` and merged into r12/integ (71d44e45): OFXR 0230, `[ofxr] hud_helmet_head_lock` (default 1). The package's presenter log confirms the timing half of the hypothesis (synthetics shown 13.4-13.9 ms, in one stretch 8.3 ms, before their real frame's render time); offline tests and bench pass. Flown 2026-12-17 in the published 0.7.7: FAIL by the pilot's eye (2X, 45 fps, 90 Hz: the symbols still double in head turns, a copy stays behind; not compared with the key at 0). B not built | Find why option A is not enough, then [Q53](MEASUREMENTS.md#q53) again with the key at 1 and 0 (with `pose_drift=1` it also answers Q42) |
| FG mode in flight and Auto thresholds (GitHub #68) | A "native below refresh" policy with user thresholds (needs OFXR work). The live switch Auto / 2X / 3X and the summary's CPU p90 against its limit are merged into r12/integ and flown 2026-12-12: PASS ([FG mode live switch](MEASUREMENTS.md#fg-mode-live-switch)); the Native pin at 1X and the frame generation key (OFXR 0227, 0228) are merged too (flight: Q50) | issue #68 analysis 2026-12-11 (Auto stayed 2X: CPU p90 15-16 ms vs 13.2 ms limit; no-FG run 68 fps median, GPU-bound) | Live switch and summary merged and flown (PASS 2026-12-12); Native pin and key built and merged (`feat/fg-inflight-hotkeys`, [Q50](MEASUREMENTS.md#q50), not flown); thresholds not built | the "native below refresh" thresholds (medium): a cadence-controller policy with user thresholds |
