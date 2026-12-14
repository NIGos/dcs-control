# tools/live: live-test rig and verdict readers (history copy)

These are the scripts that fly the unattended DCS live tests and turn the runs into GO / NO-GO verdicts. Their working
copies live under `artifacts\` (git-ignored); this folder keeps them under version control so they have a history.

**The originals in `artifacts\` are still the working copies the rig uses today.** The absolute paths inside the
scripts (`E:\Storage\Code Projects\DCSControl\artifacts\...`, worktree paths, playlists naming
`artifacts\fable-audit-2026-12-07\live\...`) are NOT rewritten in this step, so most scripts do not run from here as is.
The only change against the originals: in `rig\blocks\a6-repeat.ps1` the user temp folder is `$env:TEMP`.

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
| `test_proof_gates.py` | Negative cases of the readers in use: log missing, feature off, the reader's own defect; none may read PASS or GO (2026-12-14). |

`run-reader-tests.ps1` runs every reader, fgpace and queue test.

## readers/: every reader (2026-12-13)

Since 2026-12-13 the sync copies every `*.py` of `artifacts\fable-audit-2026-12-07\live`: each `readout_*.py` that
gives a Retest queue verdict (its rule is pre-registered in its docstring; MEASUREMENTS names it with a sha256 prefix
of the working copy), the helper modules they import (`early.py`, `early_generic.py`, `cheeky_lines.py`, `exitrule.py`,
`capcheck.py` and the others) and their `test_*.py`. A reader amended before a flight (a labelled amendment in the
file) shows here as a diff in the next sync commit, so the amendment has a date and a commit.

## rig/flights/ and rig/flights/archive/ (from artifacts\fable-audit-2026-12-07\live)

| Folder | What it is |
|---|---|
| `rig/flights/fly-r12-*.ps1`, `fly-w18-*`, `fly-cand-*`, `fly-a2e-*` | One script per flight of the current round: fills the scenario from `fly-r12-lib.ps1`, runs the pre-flight, flies through `go-fgdiag.ps1` and calls its reader. `-PreflightOnly` and `-DryRun` start nothing. |
| `rig/flights/` other scripts | Helpers of those flights: watchdog, hang dump, ETW symbols, session runner, deploy check, WPR readout, their tests. |
| `rig/flights/candidate.ps1`, `test-queue.ps1` | Binds a flight result to its package (commit and payload hash) and decides when a queue part is done; its test with stub runners. |
| `rig/flights/archive/` | Flights and generators of earlier rounds (r9-r11, blocks 4-5, LR periphery, refly, vbgate): kept as the record of how their verdicts were taken; not maintained. |

## rig/ (from artifacts\motion-study\fg-diag and its tools\)

| File | What it is |
|---|---|
| `go-fgdiag.ps1` | Round driver: quiet lock, backup, prep, one or more flight items or a playlist, finish. |
| `run-scenario-fgdiag.ps1` | The flight runner: starts DCS, flies the scenario arms, captures, writes run.json. |
| `swap-next.ps1` | Swaps the `.next` runner/driver in, keeping a dated backup. The `.next` copies live only under artifacts (dropped here 2026-12-14: they were byte-equal). |
| `vramguard.ps1` | VRAM guard dot-sourced by the runner (closes DCS on VRAM exhaustion). |
| `make_runner.py` | Built the first fg-diag runner from validation-08's `run-scenario-v8.ps1` (historical). |

## rig/blocks/ (from artifacts\fable-audit-2026-12-07\live)

| File | What it is |
|---|---|
| `gen-block1..3.ps1` | Generate the block scenario files and `plan*.json` from `template.json`. |
| `run-block1..3.ps1` | Fly a block (dry run or live) via `go-fgdiag.ps1`, then read it out. |
| `readout-block1.ps1` | Wrapper that runs the block-1 reader on a filled round. |
| `pc-free-backlog.ps1` | Offline benches run while the PC is free (no DCS). |
| `a6-repeat.ps1` | The A6 cb_upload_bench repeat. |
| `plan.json`, `plan2.json`, `plan3.json`, `template.json` | Block plans and the scenario template. |
| `block1\`, `block2\`, `block3\`, `night\` | Scenario files and playlists of each block. |

## validation/ (from artifacts\validation-08\tools)

| File | What it is |
|---|---|
| `backup.ps1` | Saves the pilot's state (profile, Saved Games files, installed app, Pimax) before a round. |
| `prep.ps1` | Headset awake / screen-saver / tracking preparation before each flight. |
| `finish.ps1` | Restores everything `backup.ps1` saved and releases the quiet lock. |
| `deploy-hashes.ps1` | Hashes deployed and Saved Games files; called by `backup.ps1` and `finish.ps1`. |

## Refreshing the copy

```
pwsh -NoProfile -File tools\live\sync-from-artifacts.ps1 [-Artifacts <artifacts folder>]
```

It copies the same file set again (no run outputs, logs, `.bak*` files, images or run folders), replaces personal data
in the copies only, and runs `scripts\check-personal-data.ps1 -Paths` on every copied file. It stages nothing; review
`git diff` and commit by hand. The default source is the main checkout's `artifacts\` (`DCSC_ARTIFACTS` overrides).
