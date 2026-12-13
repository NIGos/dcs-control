#Requires -Version 7
# fly-r10-cumheavy.ps1 (2026-12-10, from fly-r10-cum2.ps1; that one is not changed): cum_heavy, PRE-REGISTERED 2026-12-10 before this
# flight (gen-block5.ps1 "cumheavy", readout_block5.py "cumheavy", preflight-cum2.ps1 Test-CumHeavyKeys). The pilot's decision: the
# GAIN verdict of the cum set comes from this FG-off start (FG only turns a gain into margin). One start on heavy_germany_f4.miz in
# the CPU-bound scene of vbgate vg_cpu (runs\20261210-0900, A/A CPU share 1.00): FG off, DLSS 5 off, vg_cpu's keys / pose / camera.
# Set = BillboardPack 272 + BillboardPrefilterCache 1 (B) vs both 0 (A); SubmitThread=0, EmptySkip2=0 at start; the A/A (90 s)
# runs with the set ON as shipped, then 24 x 45 s ABBA = 12 pairs. The Cheeky worker is not in the set (Cheeky is not loaded with
# DLSS 5 off). About 27 min of flight (plan5.json) plus the pre-flight (~2 min).
# Trial: trial-r10, Repo = the r10-integ worktree (as fly-r10-cum2.ps1).
#   pwsh -NoProfile -File fly-r10-cumheavy.ps1 [-ListOnly] [-Log <file>]
# Every line goes to the log with Out-File -Append. -ListOnly: log the command, fly nothing.
# Refuses to fly (exit 2) when plan5.json / block5\cum_heavy.json do not hold the pre-registered item (regenerate: pwsh -File gen-block5.ps1).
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
# the guard: the plan and the scenario hold the pre-registered item
$bad = @()
$plan = Get-Content -LiteralPath (Join-Path $Live 'plan5.json') -Raw | ConvertFrom-Json
$it = @($plan.blocks.block5.items | Where-Object name -EQ 'cum_heavy')[0]
if (-not $it -or (@($it.keys) -join ',') -ne 'bpack,prefilter' -or [int]$it.blocks -ne 24) { $bad += "plan5.json cum_heavy: keys $(@($it.keys) -join ',') blocks $($it.blocks)" }
$scf = Join-Path $Live 'block5\cum_heavy.json'
if (-not (Test-Path -LiteralPath $scf)) { $bad += 'block5\cum_heavy.json missing' } else {
  $sc = Get-Content -LiteralPath $scf -Raw | ConvertFrom-Json
  $d3d = $sc.engineIniPre.D3D; $rtm = $sc.engineIniPre.RtMeasure; $p = $sc.profileOverrides
  if ((@($sc.abba.keys) -join ',') -ne 'bpack,prefilter' -or [int]$sc.abba.blocks -ne 24 -or [string]$d3d.SubmitThread -ne '0' -or -not $rtm -or [string]$rtm.EmptySkip2 -ne '0' -or
      $p.frameGen -ne 'Off' -or $p.neuralRendering -ne $false) {
    $bad += "block5\cum_heavy.json: keys $(@($sc.abba.keys) -join ',') blocks $($sc.abba.blocks) SubmitThread $($d3d.SubmitThread) EmptySkip2 $(if ($rtm) { $rtm.EmptySkip2 } else { '-' }) frameGen $($p.frameGen) neuralRendering $($p.neuralRendering)"
  }
}
if ($bad.Count) {
  L "=== $(Get-Date -Format HH:mm:ss) CUMHEAVY REFUSED: not the pre-registered item ($($bad -join ' | ')); run gen-block5.ps1 first"
  Write-Host "CUMHEAVY REFUSED: $($bad -join ' | ')"
  exit 2
}
$rc = Fly 'R10-CUMHEAVY cum_heavy (r10)' 'run-block5.ps1' @('-Trial', $R10, '-Repo', $Repo, '-HeavyMission', $Heavy, '-Only', 'cum_heavy')
L 'CUMHEAVY DONE'
exit $rc
