#Requires -Version 7
# fly-r10-cum2.ps1 (2026-12-10, from fly-r10-cum.ps1; that one is not changed): the cum v2 set PRE-REGISTERED 2026-12-10 before this
# flight (gen-block5.ps1 cumKeys, readout_block5.py "cumv2"): cum_ramp + cum_move, set = BillboardPack 272 + BillboardPrefilterCache 1
# + DcsTransportWorker 1 (B) vs all 0 (A), SubmitThread=0 and EmptySkip2=0 held at start, 12 pairs per start (90 s A/A + 24 x 45 s
# ABBA), pilot FG regime; cum_ramp expected uncapped on 2.9.33 (read on the frame interval), cum_move capped (the headroom rule).
# About 54 min of flight (2 starts x 26.7 min, plan5.json) plus the per-item pre-flight (~2 min each).
# Trial: trial-r10 (r10/integ c1ab305e, DCS 2.9.33.31054), Repo = the r10-integ worktree. The submit wrapper's install-order fix
# (r10/integ, d3dsubw ChainBehind) is NOT in this trial and not needed here: SubmitThread=0 leaves the wrapper uninstalled.
#   pwsh -NoProfile -File fly-r10-cum2.ps1 [-ListOnly] [-Log <file>]
# Every line goes to the log with Out-File -Append (no tee, nothing held open). -ListOnly: log the command, fly nothing.
# Refuses to fly (exit 2) when block5\cum_ramp.json / cum_move.json are not the v2 scenarios (regenerate: pwsh -File gen-block5.ps1).
# Pre-flight: run-block5.ps1: per-item run-block1.ps1 -PreflightOnly (copies the payload into live\engine\payload), requires 58cb459e
# keys (BillboardPack, BillboardPrefilterCache) + Cheeky DcsTransportWorker, 60d8227a.
param([switch]$ListOnly, [string]$Log)
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$R10 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r10'
$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r10-integ'
$Heavy = 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\live\missions\heavy_germany_f4.miz'
if (-not $Log) { $Log = Join-Path $Live 'session-2026-12-10-r10.log' }
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8 }
function Fly([string]$Part, [string]$File, [string[]]$A) {
  $cmd = @('-NoProfile', '-File', (Join-Path $Live $File)) + $A
  L "=== $(Get-Date -Format HH:mm:ss) part $Part start: pwsh $($cmd -join ' ')"
  if ($ListOnly) { L "=== $(Get-Date -Format HH:mm:ss) part $Part listed only"; return 0 }
  & pwsh @cmd *>&1 | ForEach-Object { L ([string]$_) }
  $rc = $LASTEXITCODE
  L "=== $(Get-Date -Format HH:mm:ss) part $Part exit $rc"
  return $rc
}
# the v2 guard: the plan and both scenarios must hold the pre-registered set (a stale block5\ from before cumv2 would fly the old set)
$want = 'bpack,prefilter,worker'
$bad = @()
$plan = Get-Content -LiteralPath (Join-Path $Live 'plan5.json') -Raw | ConvertFrom-Json
foreach ($n in 'cum_ramp', 'cum_move') {
  $it = @($plan.blocks.block5.items | Where-Object name -EQ $n)[0]
  if (-not $it -or (@($it.keys) -join ',') -ne $want -or [int]$it.blocks -ne 24) { $bad += "plan5.json ${n}: keys $(@($it.keys) -join ',') blocks $($it.blocks)" }
  $sc = Get-Content -LiteralPath (Join-Path $Live "block5\$n.json") -Raw | ConvertFrom-Json
  $d3d = $sc.engineIniPre.D3D; $rtm = $sc.engineIniPre.RtMeasure
  if ((@($sc.abba.keys) -join ',') -ne $want -or [int]$sc.abba.blocks -ne 24 -or [string]$d3d.SubmitThread -ne '0' -or -not $rtm -or [string]$rtm.EmptySkip2 -ne '0') {
    $bad += "block5\$n.json: keys $(@($sc.abba.keys) -join ',') blocks $($sc.abba.blocks) SubmitThread $($d3d.SubmitThread) EmptySkip2 $(if ($rtm) { $rtm.EmptySkip2 } else { '-' })"
  }
}
if ($bad.Count) {
  L "=== $(Get-Date -Format HH:mm:ss) CUM2 REFUSED: not the pre-registered v2 set ($($bad -join ' | ')); run gen-block5.ps1 first"
  Write-Host "CUM2 REFUSED: $($bad -join ' | ')"
  exit 2
}
$rc = Fly 'R10-CUM2 cum_ramp,cum_move v2 (r10)' 'run-block5.ps1' @('-Trial', $R10, '-Repo', $Repo, '-HeavyMission', $Heavy, '-Only', 'cum_ramp,cum_move')
L 'CUM2 DONE'
exit $rc
