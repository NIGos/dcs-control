# tools/live: live-test rig and verdict readers (history copy)

These are the scripts that fly the unattended DCS live tests and turn the runs into GO / NO-GO verdicts. Their working
copies live under `artifacts\` (git-ignored); this folder keeps them under version control so they have a history.

**The originals in `artifacts\` are still the working copies the rig uses today.** The absolute paths inside the
scripts (`E:\Storage\Code Projects\DCSControl\artifacts\...`, worktree paths, playlists naming
`artifacts\fable-audit-2026-12-07\live\...`) are NOT rewritten in this step, so most scripts do not run from here as is.
The only changes against the originals: a user temp folder is `$env:TEMP`, the DCS folder `$env:DCS_ROOT`.

**Closed work is not here.** On 2026-12-25 the flights of closed queue rows left this folder, with their readers, specs and
plans (123 files). All of them are in commit bf66fd50 (tag `archive/2026-12-25/live-closed`):
`git show bf66fd50:tools/live/readers/readout_treefull.py`. A flight script or reader that
[MEASUREMENTS](../../docs/MEASUREMENTS.md) names and that is not here is there. One name was used twice: `readout_water.py`
reads `[Water] SkipHiddenWater` since 2026-12-23, the one of 2026-12-09 (`MergeWaterSample`) is in 58dc5e5c.

## readers/ (from artifacts\fable-audit-2026-12-07\live)

| File | What it is |
|---|---|
| `readout_block1.py` | Reads a filled block-1 (and night) round and writes the verdict table (GO / KILL / NO DATA per lever). |
| `readout_block2.py` | Same for block 2 (A1 worker, A2 slots, EmptySkip2, VB pin); imports `readout_block1`. |
| `readout_block3.py` | Same for block 3 (a1live, exit check, trim2, far depth...); imports blocks 1 and 2. |
| `test_readout_block1..3.py` | Self-contained tests with synthetic runs in a temp folder: `py -3 -I test_readout_block3.py`. |
| `readout_logcheck.py` | Not a copy: written here (2026-12-11). Generic log-assertion reader for engagement and smoke checks that claim no gain; the rule of each check is a spec in `specs\` and its sha16 is what gets pre-registered (`--sha <spec>` prints it). Usage and spec format in its docstring. |
| `specs\*.json` | The checks `readout_logcheck.py` reads (one per Retest queue entry, e.g. `q41_bbpack_shipped.json`). |
| `test_readout_logcheck.py` | Its tests, synthetic arm folders and the shipped specs: `py -3 -I test_readout_logcheck.py`. |
| `readout_srvtrim.py` | W-18 `[Model] SrvTailTrim`: verify + ABBA rules pre-registered in its docstring (written here first, 2026-12-11; copy it next to `readout_refly.py` in the round's live folder, or pass `--engine-dir`). |
| `test_readout_srvtrim.py` | Its own rules (verify, engagement, verdict) on synthetic lines; needs no engine: `py -3 -I test_readout_srvtrim.py`. |
| `readout_thold.py` | [TerrainHold] (terrain items across the views of one frame, measure only): share, runs and net of two levers, still and in motion; strict / unknown words / at most; pre-registered in its docstring, INVALID when any row or count is missing. Rewritten 2026-12-15 after a review; its rig is `fly-r12-thold.ps1`. |
| `test_readout_thold.py` | Its tests on synthetic lines; needs no engine: `py -3 -I test_readout_thold.py`. |
| `readout_scope.py` | [Diag] TerrainItemsScope and the freed items of [OwnCensus], the long flight: empty items, distant trees, draw order, freed items; rules from `native/dcsqvcull/notes/scope-counters.md`, the rest fixed in its docstring before any flight. |
| `test_readout_scope.py` | Its tests with planted faults; needs no engine: `py -3 -I test_readout_scope.py`. |
| `test_readout_levers.py` | Tests of `readout_levers.py` on synthetic starts: lost frames, the frame cap, a KILLED line, an error of the rig: `py -3 -I test_readout_levers.py`. |
| `test_proof_gates.py` | Negative cases of the readers in use: log missing, feature off, the reader's own defect; none may read PASS or GO (2026-12-14). |

`run-reader-tests.ps1` runs every reader, fgpace and queue test.

## readers/: every reader (2026-12-13)

Every `readout_*.py` of `artifacts\fable-audit-2026-12-07\live` that gives an open Retest queue row its verdict, or that a
test or a flight here uses (its rule is pre-registered in its docstring; MEASUREMENTS names it with a sha256 prefix of the
working copy), the helper modules they import (`early.py`, `early_generic.py`, `cheeky_lines.py`, `exitrule.py`,
`capcheck.py` and the others) and their `test_*.py`. `visor79/` holds the readers of the visor and monocle pictures (GitHub
#79). A reader amended before a flight (a labelled amendment in the file) shows here as a diff in the next sync commit, so
the amendment has a date and a commit.

## rig/flights/ and rig/flights/archive/ (from artifacts\fable-audit-2026-12-07\live)

| Folder | What it is |
|---|---|
| `rig/flights/fly-r12-*.ps1`, `fly-cand-*`, `fly-prep-*` | One script per flight of the current round: fills the scenario from `fly-r12-lib.ps1`, runs the pre-flight, flies through `go-fgdiag.ps1` and calls its reader. `-PreflightOnly` and `-DryRun` start nothing. |
| `rig/flights/` other scripts | Helpers of those flights: watchdog, hang dump, ETW symbols, WPR readout, their tests. |
| `rig/flights/candidate.ps1`, `test-queue.ps1` | Binds a flight result to its package (commit and payload hash) and decides when a queue part is done; its test with stub runners. |
| `rig/flights/mix.ps1`, `test-mix.ps1` | Which research keys exclude each other (the table is in `mix.ps1` itself; its "Research censuses" text in MEASUREMENTS is on `integ/research-2026-12-20` only); every filled flight is checked against it. |
| `rig/flights/fly-r12-smoke.ps1`, `readers/readout_keysmoke.py`, `test-smoke.ps1` | Does a research key install, read and uninstall in DCS? Before any long part with it: `fly-res1-queue.ps1` refuses a key without WORKS for the same payload |
| `rig/flights/stop-round.ps1`, `test-stop-round.ps1` | The pilot takes the PC during a rig flight or a night of flights: one command closes the DCS that the rig's runner started, waits until the rig has put the PC back, and ends a rig that hangs (taking its deployment out itself). It does not touch a DCS that the runner did not start. After a crash or a restart: `-Open`, the one command that puts the PC back for the last open round and clears the lane and the flag; a night runs it at its start. |
| `rig/flights/fly-night-1215.ps1`, `start-night.ps1`, `night-lib.ps1`, `test-night-1215.ps1` | One unattended night: the timings as one block, the research flights, the release block (`-Release last`, `first`, `after:<part>`, `none`), one second try each, under one quiet lock. Does not start while a game or full-screen program, TobiiGameHub or a TeamViewer session runs or within 10 minutes of user input; input during a flight ends it as INVALID. A start that fails its first three minutes, loses the view or comes up in 2D is flown once more at once. `-ListOnly` runs every pre-flight and gives the minutes. A new driver event or blue screen stops it; `-Acknowledge` once somebody has looked. |
| `rig/flights/night-task.ps1`, `night-recover.ps1` | After a crash in a night: `start-night.ps1` registers one Windows task for that night only (this user's next sign-in, his own session, no password; gone with the night, at the latest after 12 hours). It saves the dump and the logs to `artifacts/bsod-<date>`, puts the PC back and lets the night go on once. Second crash, somebody at the PC, sign-in by hand, more than 60 minutes: it only cleans up. |
| `rig/flights/headset-back.ps1` | The headset stays awake between the rounds of a night; this puts it back as it was, at the night's end and after a part that failed. |
| `rig/flights/fly-r12-owncockpit.ps1`, `fly-r12-rampfg.ps1` | The own renderer's census in the cockpit only, with its bench before and after (`readout_owncockpit.py`); the tree cull observer and fgoffset in one ramp start. |
| `rig/flights/list-waiting.ps1` | Who holds or waits for the lane, and which scripts of other agents run; exit 1 when there is one. Reads only. The rule (`Get-OurWork` in `night-lib.ps1`) is the one the night uses: our lane, compilers and our scripts count, the pilot's idle apps do not. |
| `rig/flights/fly-r12-scope.ps1`, `test-scope.ps1` | The long flight of [Diag] TerrainItemsScope, read by `readout_scope.py`; its test runs the plan to the verdict with a made-up round. |
| `rig/flights/night-1221.ps1`, `test-night-1221.ps1` | The unattended session of 2026-12-21 from one package: first the benches with DCS closed, each with a time limit (dynsrv, cockpit cube, compute cull observer, the cull's images on this GPU, the DLSS validation, OFXR's flow input on captures), then empty items in flight, the levers of the heavy scene, the AH-64D of GitHub #64, the compute cull lever and its GPU time in the low scene (both only behind its two benches), the water lever's counts with the TerrainHold census, and fgpace: the core. Behind it the ramp's lever, the F-16C glass cockpit (CPU trace and GPU map, `missions/make_low_clouds_miz.py`), fgoffset, the recorders with DCS held to six cores (`night-1221-sixcores.json`), fgring and the single-pass stereo bench. The plan is printed with the core's end and the line at which `-StopAt` cuts. `-ListOnly` and `-DryRun` start nothing, `-RestoreOnly` puts back what a crash left. Its test needs the live copies of `night-lib.ps1` and `candidate.ps1` beside it. |
| `rig/flights/fly-r12-levers.ps1`, `levers-list.ps1`, `night-1221-levers.json`, `readers/readout_levers.py` | Any live keys as 20 s off / on blocks, frame generation off, all levers of a scene in one start, judged by the render thread or by the G-buffer passes' GPU time; the list file says its own form. `-Cores 6` holds DCS.exe alone to six physical cores from its start (the runner's arm key `dcsAffinity`). |
| `rig/flights/fly-r12-ah64hud.ps1`, `autoexec-line.ps1`, `readers/readout_ah64hud.py` | Helmet symbols of the AH-64D without `HUD_MFD_after_DLSS`; the one line of autoexec.cfg is commented out only while DCS starts and put back byte for byte. |
| `rig/flights/fly-r12-fgpace.ps1`, `readers/readout_fgpace.py` | OFXR `triple_depth_keep` 0 / 1 at fixed 3X, then `cold_busy_wait_us` and `prime_busy_wait_us` 10000 / 0, in one start; `-Part pacing` or `stutter` flies one alone. |
| `readers/readout_fgprio.py` | OFXR `presenter_priority` 0 / 2, the blocks behind fly-r12-fgoffset.ps1's own. |
| `rig/flights/fly-r12-fgring.ps1`, `readers/readout_fgring.py` | OFXR `private_ring_textures` 0 / 1, read at session start: two starts, or `-First <round>` with an fgoffset round as the 0. |
| `rig/flights/night-1223.ps1`, `day-1224.ps1`, `day-1224b.ps1`, `day-1224g.ps1` | The sessions of 2026-12-23 and 24, each from one package: the parts by name (`-Only`), what is held back (`-Reserve`), `-ListOnly` and `-DryRun`. MEASUREMENTS names the part of each row still to fly. |
| `rig/flights/fly-pcfree-1216.ps1`, `test-pcfree.ps1` | Everything that waits for a PC without the pilot, one after the other, with one log; its test. |
| `rig/flights/archive/` | Generators and runners of earlier rounds that `run-block1.ps1` or a reader's test still reads (blocks 4 and 5, factorial, smoke, LR periphery); not maintained. |

## rig/ (from artifacts\motion-study\fg-diag and its tools\)

| File | What it is |
|---|---|
| `go-fgdiag.ps1` | Round driver: quiet lock, backup, prep, one or more flight items or a playlist, finish. Since 2026-12-16 it waits at most two minutes for builds, a held lane or a locked screen, then ends and names the holder. |
| `run-scenario-fgdiag.ps1` | The flight runner: starts DCS, flies the scenario arms, captures, writes run.json. Since 2026-12-15 nothing is measured before DCS was in front for 10 s without a break (60 s at most, then the start ends and names the window), and an empty ShellExperienceHost window that holds the front for 5 s is stopped, four tries a start at most. No other program is touched. Since 2026-12-16 a stand-still of DCS is waited for up to 60 s: it goes on = a hitch (kept in run.json and named beside the verdict), else the start ends as frozen. |
| `swap-next.ps1` | Swaps the `.next` runner/driver in, keeping a dated backup. The `.next` copies live only under artifacts (dropped here 2026-12-14: they were byte-equal). |
| `test-front.ps1` | Tests that front rule with planted windows (no DCS). Takes the desktop front for about 2 minutes: only with the pilot away. |
| `test-hitch.ps1` | Tests that a stand-still and a hang are told apart (stand-in process, no DCS). |
| `test-view.ps1`, `flights/test-arm.ps1` | The view is read back from the camera log after the mission's own view trigger, and a wrong one ends the arm; the length of a start with restarts (both without DCS). |
| `readers/start_check.py` | The check of a start's first three minutes: view, programs, the log lines the flight's reader needs; a failure ends the start. |
| `vramguard.ps1` | VRAM guard dot-sourced by the runner (closes DCS on VRAM exhaustion). |
| `make_runner.py` | Built the first fg-diag runner from validation-08's `run-scenario-v8.ps1` (historical). |

## rig/blocks/ (from artifacts\fable-audit-2026-12-07\live)

| File | What it is |
|---|---|
| `gen-block1..3.ps1` | Generate the block scenario files and `plan*.json` from `template.json`. |
| `run-block1..3.ps1` | Fly a block (dry run or live) via `go-fgdiag.ps1`, then read it out. |
| `readout-block1.ps1` | Wrapper that runs the block-1 reader on a filled round. |
| `plan.json`, `plan2.json`, `plan3.json`, `template.json` | Block plans and the scenario template. |
| `block1\`, `block2\`, `block3\`, `night\` | Scenario files and playlists of each block. |

## validation/ (from artifacts\validation-08\tools)

| File | What it is |
|---|---|
| `backup.ps1` | Saves the pilot's state (profile, Saved Games files, installed app, Pimax) before a round, without caches, old logs and downloads. |
| `prep.ps1` | Headset awake / screen-saver / tracking preparation before each flight. |
| `finish.ps1` | Restores everything `backup.ps1` saved and releases the quiet lock. |
| `deploy-hashes.ps1` | Hashes deployed and Saved Games files; called by `backup.ps1` and `finish.ps1`. |

## Refreshing the copy

```
pwsh -NoProfile -File tools\live\sync-from-artifacts.ps1 [-Check] [-Add <names>] [-Take <names>] [-Artifacts <artifacts folder>]
```

It refreshes the files git has here from their working copies and adds none by itself:

- **A new script** of the last 14 days is listed; `-Add fly-r12-new.ps1,readout_new.py` brings it in (wildcards work).
- **A removed script** stays away, unless somebody worked on it since: then it is listed as new.
- **Both sides are worked on**: a flight's script under `artifacts\`, a mend that a test asked for in git. git's history
  tells which side is newer. "git is newer" means the rig still flies the old file: copy it to the working folder before the
  next flight with it. "Changed on both sides" is left alone: merge by hand, or `-Take <names>` for the working copy.
- `-Check` copies nothing and exits 3 when the two sides differ; the release preflight warns then.

Personal data is replaced in the copies only, and `scripts\check-personal-data.ps1 -Paths` reads every copied file. It
stages nothing; review `git diff` and commit by hand. The default source is the main checkout's `artifacts\`
(`DCSC_ARTIFACTS` overrides). Its test is `test-sync-from-artifacts.ps1`.
