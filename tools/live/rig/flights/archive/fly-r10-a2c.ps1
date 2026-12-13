#Requires -Version 7
# fly-r10-a2c.ps1 (2026-12-10, from fly-r10-a2b.ps1; that one is not changed): a2slots ALONE (C1 B1 B2 C2) on the v2 scene of the
# scout 20261210-1003 (gen-a2v2.ps1: F-16 low flight held in the F1 cockpit, simulated head sweeping cockpit <-> sky), under the
# a2c amendment (RUNNER_PLAN section 17; readout_block3.py docstring "a2c"), written before any a2slots start flew.
# ~1 min gate re-read + ~49 min a2slots (4 starts of 448 s after FLY, plus launch / load / close per start). No scout is flown.
# Trial: trial-r10 (r10/integ c1ab305e, DCS 2.9.33.31054), Repo = the r10-integ worktree (tools\fgpace\step0.py for the gate).
#   pwsh -NoProfile -File fly-r10-a2c.ps1 [-ListOnly] [-Log <file>] [-ScoutRun <round>]
# Steps:
#   1. Lane: refuses (exit 3, nothing run) while DCS.exe runs or artifacts\.lane\quiet.lock exists (never touches the lock).
#   2. Gate (the a2c rule, not the rev14 one): readout_block3.py re-reads the scout round under the amended rule into a NEW folder
#      <scout round>\a2c-<stamp>\ (the round's own readout-block3.md and readout\ are not touched: the recorded STOP stands).
#      a2slots flies only when that re-read's a2scout row says **GO; otherwise exit 2, nothing flown. Expected on 1003: GO
#      (model +15.4 % / +10.8 %, second cadence 0.15 / 0.10 of the time, against +5 % and 0.05).
#   3. block3\a2slots.json is replaced by block3\a2slots_v2.json for the run (same item / arm names, marks and keys, so the
#      pre-flight key rows, add-watchdog.ps1 and readout_block3.py read it unchanged), the original copied to block3.bak-a2c\ first
#      and put back in finally (byte compare logged). a2scout.json is not touched.
#   4. run-block3.ps1 -Only a2slots -ScoutRun <scout round>: no scout start, no scout gate there; the read-out's pre-registered
#      model check (rev14) reads the scout start of that round, and its engagement rule (a2c) needs B >= +2.5 % real frames over C
#      in a pair, else NOT RESOLVED.
# Why v2 and not v1: the gate's evidence is the v2 start (1003), and a2slots must fly the scene its scout judged (the model check
# compares B's gain with that scene's prediction); v2 holds the F1 cockpit (the pilot's view) through every window, while v1's
# windows sat in the external view the mission switches to at ~FLY+85 s (0700, gen-a2v2.ps1 header).
# -ListOnly: log the commands and the swap, run and change nothing. Every line goes to the log with Out-File -Append.
param([switch]$ListOnly, [string]$Log,
  [string]$ScoutRun = 'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs\20261210-1003')
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$Art = Split-Path (Split-Path $Live -Parent) -Parent
$R10 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r10'
$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r10-integ'
if (-not $Log) { $Log = Join-Path $Live 'session-2026-12-10-r10.log' }
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8 }
# .NET hash (fly-r10-a2b.ps1's Get-FileHash helper logged empty hashes on 2026-12-10 10:03 / 10:13; its restore was right, cmp)
function H([string]$p) { if (Test-Path -LiteralPath $p) { [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([IO.File]::ReadAllBytes($p))).Substring(0, 12) } else { 'missing' } }
function Fly([string]$Part, [string]$File, [string[]]$A) {
  $cmd = @('-NoProfile', '-File', (Join-Path $Live $File)) + $A
  L "=== $(Get-Date -Format HH:mm:ss) part $Part start: pwsh $($cmd -join ' ')"
  if ($ListOnly) { L "=== $(Get-Date -Format HH:mm:ss) part $Part listed only"; return 0 }
  & pwsh @cmd *>&1 | ForEach-Object { L ([string]$_) }
  $rc = $LASTEXITCODE
  L "=== $(Get-Date -Format HH:mm:ss) part $Part exit $rc"
  return $rc
}
L "=== $(Get-Date -Format HH:mm:ss) A2C a2slots alone on the 1003 v2 scene (a2c amendment), scout round $ScoutRun$(if ($ListOnly) { ' (listed only)' })"
# 1. lane
$lock = Join-Path $Art '.lane\quiet.lock'
$dcs = @(Get-Process -Name DCS -ErrorAction SilentlyContinue)
if (-not $ListOnly -and ($dcs.Count -or (Test-Path -LiteralPath $lock))) {
  L "A2C: lane busy ($(if ($dcs.Count) { 'DCS.exe runs' } else { '' })$(if ($dcs.Count -and (Test-Path -LiteralPath $lock)) { ', ' })$(if (Test-Path -LiteralPath $lock) { 'quiet.lock exists' })): nothing run"
  exit 3
}
if (-not (Test-Path -LiteralPath (Join-Path $ScoutRun 'rig'))) { L "A2C: $ScoutRun\rig missing: nothing run"; exit 2 }
# 2. gate: the amended rule on the flown scout, into a new folder
$gd = Join-Path $ScoutRun ("a2c-" + (Get-Date -Format 'yyyyMMdd-HHmm'))
$gmd = Join-Path $gd 'readout-block3.md'
$gargs = @('-3', '-I', (Join-Path $Live 'readout_block3.py'), '--run', $ScoutRun, '--repo', $Repo, '--out', $gmd)
L "=== $(Get-Date -Format HH:mm:ss) A2C gate: py $($gargs -join ' ')"
if ($ListOnly) {
  L "=== A2C gate listed only (expected on 1003: GO (model scout ...), a2c rule)"
} else {
  New-Item -ItemType Directory -Force $gd | Out-Null
  & py @gargs *>&1 | ForEach-Object { L ([string]$_) }
  $row = if (Test-Path -LiteralPath $gmd) { Get-Content -LiteralPath $gmd | Where-Object { $_ -match '^\| a2scout \|' } | Select-Object -First 1 }
  $go = $row -and $row -match '\*\*GO\b' -and (Get-Content -LiteralPath $gmd -Raw) -match 'amended a2c'
  L "A2C gate (a2c rule on $([IO.Path]::GetFileName($ScoutRun))): $(if ($row) { $row } else { 'no read-out row' }) -> $(if ($go) { 'a2slots flies' } else { 'a2slots NOT flown' })"
  if (-not $go) { L 'A2C DONE (gate: no GO)'; exit 2 }
}
# 3. swap a2slots.json for the v2 one, 4. fly
$b3 = Join-Path $Live 'block3'; $bak = Join-Path $Live 'block3.bak-a2c'
$cur = Join-Path $b3 'a2slots.json'; $v2 = Join-Path $b3 'a2slots_v2.json'
if (-not (Test-Path -LiteralPath $v2)) { L 'A2C: block3\a2slots_v2.json missing (run gen-a2v2.ps1): nothing flown'; exit 2 }
$orig = H $cur
L "=== $(Get-Date -Format HH:mm:ss) A2C v2 scene: block3 a2slots.json $orig <- a2slots_v2.json $(H $v2)$(if ($ListOnly) { ' (listed only: no swap)' })"
$fa = @('-Trial', $R10, '-Repo', $Repo, '-Only', 'a2slots', '-ScoutRun', $ScoutRun)
$rc = 0
if ($ListOnly) {
  $rc = Fly 'R10-A2C a2slots v2 (r10, a2c)' 'run-block3.ps1' $fa
} else {
  New-Item -ItemType Directory -Force $bak | Out-Null
  Copy-Item -LiteralPath $cur -Destination (Join-Path $bak 'a2slots.json') -Force
  try {
    Copy-Item -LiteralPath $v2 -Destination $cur -Force
    $rc = Fly 'R10-A2C a2slots v2 (r10, a2c)' 'run-block3.ps1' $fa
  } finally {
    Copy-Item -LiteralPath (Join-Path $bak 'a2slots.json') -Destination $cur -Force
    $full = { param($p) [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([IO.File]::ReadAllBytes($p))) }
    $same = (& $full $cur) -eq (& $full (Join-Path $bak 'a2slots.json'))
    L "=== $(Get-Date -Format HH:mm:ss) A2C block3 a2slots.json restored: $(H $cur) (was $orig)$(if (-not $same -or (H $cur) -ne $orig) { ' MISMATCH' })"
  }
}
L 'A2C DONE'
exit $rc
