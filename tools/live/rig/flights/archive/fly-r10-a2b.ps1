#Requires -Version 7
# fly-r10-a2b.ps1 (2026-12-10, from fly-r10-a2.ps1; that one is not changed): a2scout then a2slots on the v2 scene (gen-a2v2.ps1:
# F-16 low flight held in the F1 cockpit, simulated head sweeping cockpit <-> sky), with run-block3.ps1's existing scout-first
# gate (a2slots flies only when the a2scout read-out row says **GO). ~10 min scout + ~49 min a2slots (4 starts of 448 s + 270 s).
# Trial: trial-r10 (r10/integ c1ab305e, DCS 2.9.33.31054), Repo = the r10-integ worktree.
#   pwsh -NoProfile -File fly-r10-a2b.ps1 [-ListOnly] [-Log <file>]
# How the v2 files fly: run-block1.ps1 fills block3\<item>.json, so for this run block3\a2scout.json and block3\a2slots.json are
# replaced by block3\a2scout_v2.json / a2slots_v2.json (item names, arm names, marks and keys are the same, so the pre-flight key
# rows, add-watchdog.ps1, readout_block3.py and the gate read them unchanged) and put back afterwards (finally; sha256 checked and
# logged). The originals are also copied to block3.bak-a2v2\ before the swap. -ListOnly: log the command and the swap, fly nothing,
# change no file. Every line goes to the log with Out-File -Append (no tee, nothing held open).
# Pre-flight: run-block1.ps1 (via run-block3) -Block block3 -Only a2scout, then a2slots: copies the payload into
# live\engine\payload, requires 48af4407 (in r10) for a2slots.
param([switch]$ListOnly, [string]$Log)
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$R10 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r10'
$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r10-integ'
if (-not $Log) { $Log = Join-Path $Live 'session-2026-12-10-r10.log' }
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8 }
function H([string]$p) { if (Test-Path -LiteralPath $p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.Substring(0, 12) } else { 'missing' } }
function Fly([string]$Part, [string]$File, [string[]]$A) {
  $cmd = @('-NoProfile', '-File', (Join-Path $Live $File)) + $A
  L "=== $(Get-Date -Format HH:mm:ss) part $Part start: pwsh $($cmd -join ' ')"
  if ($ListOnly) { L "=== $(Get-Date -Format HH:mm:ss) part $Part listed only"; return 0 }
  & pwsh @cmd *>&1 | ForEach-Object { L ([string]$_) }
  $rc = $LASTEXITCODE
  L "=== $(Get-Date -Format HH:mm:ss) part $Part exit $rc"
  return $rc
}
$b3 = Join-Path $Live 'block3'; $bak = Join-Path $Live 'block3.bak-a2v2'
$pairs = @(@('a2scout.json', 'a2scout_v2.json'), @('a2slots.json', 'a2slots_v2.json'))
foreach ($p in $pairs) { if (-not (Test-Path -LiteralPath (Join-Path $b3 $p[1]))) { L "A2B: $($p[1]) missing (run gen-a2v2.ps1): nothing flown"; exit 2 } }
$orig = @{}; foreach ($p in $pairs) { $orig[$p[0]] = H (Join-Path $b3 $p[0]) }
L "=== $(Get-Date -Format HH:mm:ss) A2B v2 scene: block3 a2scout.json $($orig['a2scout.json']) / a2slots.json $($orig['a2slots.json']) <- a2scout_v2.json $(H (Join-Path $b3 'a2scout_v2.json')) / a2slots_v2.json $(H (Join-Path $b3 'a2slots_v2.json'))$(if ($ListOnly) { ' (listed only: no swap)' })"
$rc = 0
if ($ListOnly) {
  $rc = Fly 'R10-A2B a2scout v2 -> a2slots v2 (r10)' 'run-block3.ps1' @('-Trial', $R10, '-Repo', $Repo, '-Only', 'a2scout,a2slots')
} else {
  New-Item -ItemType Directory -Force $bak | Out-Null
  foreach ($p in $pairs) { Copy-Item -LiteralPath (Join-Path $b3 $p[0]) -Destination (Join-Path $bak $p[0]) -Force }
  try {
    foreach ($p in $pairs) { Copy-Item -LiteralPath (Join-Path $b3 $p[1]) -Destination (Join-Path $b3 $p[0]) -Force }
    $rc = Fly 'R10-A2B a2scout v2 -> a2slots v2 (r10)' 'run-block3.ps1' @('-Trial', $R10, '-Repo', $Repo, '-Only', 'a2scout,a2slots')
  } finally {
    foreach ($p in $pairs) { Copy-Item -LiteralPath (Join-Path $bak $p[0]) -Destination (Join-Path $b3 $p[0]) -Force }
    $back = @($pairs | ForEach-Object { "$($_[0]) $(H (Join-Path $b3 $_[0]))$(if ((H (Join-Path $b3 $_[0])) -ne $orig[$_[0]]) { ' MISMATCH' })" })
    L "=== $(Get-Date -Format HH:mm:ss) A2B block3 v1 files restored: $($back -join ', ')"
  }
}
L 'A2B DONE'
exit $rc
