#Requires -Version 7
# Block 2 (2026-12-08): LIVE_PLAN's second live block (VB pin, EmptySkip v2, A2 slots, A1 transport worker) with the
# block 1 runner: run-block1.ps1 -Block block2 (pre-flight, filled scenarios, go-fgdiag, exports, readout_block2.py).
#   pwsh -NoProfile -File run-block2.ps1 -Trial <package folder> -HeavyMission <heavy Germany .miz> [-Block1Run <round>]
#        [-Repo <checkout>] [-Only item[,item]] [-PreflightOnly] [-DryRun] [-Force]
# -Block1Run: block 1's round folder (its readout\live1_aa-launchvar.txt gives G11's launch-to-launch MDE for the items
#   compared across DCS starts: A2, A1, VB pin's cross-launch check). Without it the read-out takes the newest block 1
#   round that has one. Regenerate the scenarios with gen-block2.ps1 (plan2.json, block2\).
param([Parameter(Mandatory)][string]$Trial, [string]$HeavyMission, [string]$Block1Run,
  [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ', [string]$Only,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$a = @('-NoProfile', '-File', (Join-Path $PSScriptRoot 'run-block1.ps1'), '-Trial', $Trial, '-Block', 'block2', '-Repo', $Repo)
if ($HeavyMission) { $a += @('-HeavyMission', $HeavyMission) }
if ($Block1Run) { $a += @('-Block1Run', $Block1Run) }
if ($Only) { $a += @('-Only', $Only) }
foreach ($s in 'PreflightOnly', 'DryRun', 'Force') { if ((Get-Variable $s).Value) { $a += "-$s" } }
& pwsh @a
exit $LASTEXITCODE
