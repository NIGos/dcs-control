#Requires -Version 7
# Block 3 (2026-12-08): the refly block (vbpin, a2slots A B C C B A, a1live, emptyskip2, far depth with OpenXR captures, trim2,
# exitcheck x3; optional a1worker) with the block 1 runner: run-block1.ps1 -Block block3 (pre-flight, filled
# scenarios, go-fgdiag, exports, readout_block3.py). Regenerate the scenarios with gen-block3.ps1 (plan3.json, block3\).
#   pwsh -NoProfile -File run-block3.ps1 -Trial <package folder> -HeavyMission <heavy Germany .miz> [-Block2Run <round>]
#        [-Block1Run <round>] [-Repo <checkout>] [-Only item[,item]] [-WithA1Worker] [-PreflightOnly] [-DryRun] [-Force]
#        [-ScoutRun <round with the a2scout start>]
# Decided 2026-12-09 (autonomous run authorised by the pilot): a1worker is LEFT OUT (it cannot reach its criterion: pooled
#   cross-launch MDE ~2.3 ms; its defect check is in the cumulative A/B), emptyskip2 FLIES (was optional; the watch fix
#   677ace1a is in trial r9). Without -Only every non-optional item of plan3.json flies (-WithA1Worker adds a1worker).
#   -Only overrides the switches. -WithEmptySkip2 and -WithA2C are no-ops (kept so old command lines work).
# Method audit 2026-12-09: the default is a2slots (C B B C, 4 starts), fardepth, trim2. vbpin / a1live / emptyskip2 are decided in the
#   factorial start (gen-factorial.ps1) and exitcheck by reading every start's exit state; -WithFallback flies them here instead.
# Target: trial-r9 (artifacts\fable-audit-2026-12-07\trial-r9): a2slots 48af4407 lineage / OFXR 0210, a1live + exitcheck
#   01e798a5 + string, emptyskip2 677ace1a; the pre-flight checks each by ancestry against the trial's manifest commit.
# -Block2Run: block 2's round (only a1worker uses it: its arms are pooled into A1's cross-start comparison).
# -Block1Run: block 1's round (G11 MDE for vbpin's cross-launch note only).
# -ScoutRun (rev15): the round of an a2scout start flown earlier, for a2slots' model check when this run flies a2slots without
#   the scout (the scout-first flow below passes the scout's own round itself).
param([Parameter(Mandatory)][string]$Trial, [string]$HeavyMission, [string]$Block1Run,
  [string]$Block2Run = 'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs\20261208-1019',
  [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ', [string]$Only,
  [switch]$WithA1Worker, [switch]$WithFallback, [switch]$WithEmptySkip2, [switch]$WithA2C, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force,
  [string]$ScoutRun)
$plan = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'plan3.json') -Raw | ConvertFrom-Json
if (-not $Only) {
  $want = @($plan.blocks.block3.items | Where-Object { -not $_.optional -or ($_.name -eq 'a1worker' -and $WithA1Worker) -or ($WithFallback -and $_.name -ne 'a1worker') } | ForEach-Object name)
  $Only = $want -join ','
}
if ($WithA2C) { Write-Host '-WithA2C: no-op (C flies inside a2slots since 2026-12-08)' }
if ($WithEmptySkip2) { Write-Host '-WithEmptySkip2: no-op (emptyskip2 flies by default since 2026-12-09)' }
Write-Host "block 3 items: $Only"
function Invoke-Block3([string]$Items, [string]$Scout) {
  $a = @('-NoProfile', '-File', (Join-Path $PSScriptRoot 'run-block1.ps1'), '-Trial', $Trial, '-Block', 'block3', '-Repo', $Repo, '-Only', $Items)
  if ($HeavyMission) { $a += @('-HeavyMission', $HeavyMission) }
  if ($Block1Run) { $a += @('-Block1Run', $Block1Run) }
  if ($Block2Run) { $a += @('-Block2Run', $Block2Run) }
  if ($Scout) { $a += @('-ScoutRun', $Scout) }    # rev15: run-block1 -> readout-block1 -> readout_block3.py --scout-run
  foreach ($s in 'PreflightOnly', 'DryRun', 'Force') { if ((Get-Variable $s -Scope Script).Value) { $a += "-$s" } }
  & pwsh @a | Out-Host
  return $LASTEXITCODE
}
# a2c (AMENDMENT 2026-12-10, readout_block3.py docstring; RUNNER_PLAN section 17): the gate below is unchanged in code (it still
# matches '**GO' on the scout row); what changed is the reader's scout2 rule (model gain >= +5 % and second cadence >= 0.05 of
# the time, central and p90; was >= 0.15 of the time) and a2slots' engagement rule (B under +2.5 % real frames over C in both
# pairs: NOT RESOLVED). fly-r10-a2c.ps1 flies a2slots alone (-Only a2slots -ScoutRun <scout round>) after re-reading an already
# flown scout under the amended rule into a new folder; with -Only a2slots this script runs no scout and no gate.
# fable strategy audit 2026-12-09 (fg.md c1 problem 4): the 3-minute scout (a2scout, arm C alone) flies FIRST and alone; a2slots
# flies only when the scout's read-out row says GO: either the measured mix (2X and 3X each 15-85 % of the clean seconds) or the
# post-hoc scout2 rule (2026-12-09 night, changed after seeing data): a pinned C judged by the free-cadence model, row
# "GO (model scout, unvalidated: step0 free-cadence model, never checked against a flight)", its item headed "post-hoc rule:
# scout2". Both match '**GO'. Otherwise a2slots is dropped from this run (the scene sits at a cadence cap: re-pick it) and the
# other items fly. -PreflightOnly / -DryRun: no gate. The scout flies in its own round, so the a2slots read-out (another round)
# gets the scout's round as --scout-run (rev15: -ScoutRun through run-block1.ps1 and readout-block1.ps1; was: not passed, so
# the pre-registered model check found no scout start) and prints the scout model's gain next to B's.
$list = @($Only -split ',' | Where-Object { $_ })
if ('a2scout' -in $list -and 'a2slots' -in $list -and -not $PreflightOnly -and -not $DryRun) {
  $runs = Join-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) 'motion-study\fg-diag\runs'
  $before = @(Get-ChildItem $runs -Directory -ErrorAction SilentlyContinue | ForEach-Object Name)
  $rc = Invoke-Block3 'a2scout'
  $round = Get-ChildItem $runs -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -notin $before } | Sort-Object Name -Descending | Select-Object -First 1
  $md = if ($round) { Join-Path $round.FullName 'readout-block3.md' }
  $row = if ($md -and (Test-Path -LiteralPath $md)) { Get-Content -LiteralPath $md | Where-Object { $_ -match '^\| a2scout \|' } | Select-Object -First 1 }
  $go = $row -and $row -match '\*\*GO\b'
  Write-Host "a2scout (exit $rc): $(if ($row) { $row } else { 'no read-out row' }) -> $(if ($go) { 'a2slots flies' } else { 'a2slots DROPPED from this run (scene pinned or scout unreadable: re-pick the scene)' })"
  $list = @($list | Where-Object { $_ -ne 'a2scout' -and ($go -or $_ -ne 'a2slots') })
  if (-not $list.Count) { exit $rc }
  exit (Invoke-Block3 ($list -join ',') $(if ($round) { $round.FullName } else { $ScoutRun }))
}
exit (Invoke-Block3 $Only $ScoutRun)
