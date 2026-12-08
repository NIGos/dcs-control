#Requires -Version 7
# Block 3 (2026-12-08): the refly block (vbpin, a2slots A B C C B A, a1worker + a1live, far depth with OpenXR captures, trim2,
# exitcheck x3; optional emptyskip2) with the block 1 runner: run-block1.ps1 -Block block3 (pre-flight, filled
# scenarios, go-fgdiag, exports, readout_block3.py). Regenerate the scenarios with gen-block3.ps1 (plan3.json, block3\).
#   pwsh -NoProfile -File run-block3.ps1 -Trial <package folder> -HeavyMission <heavy Germany .miz> [-Block2Run <round>]
#        [-Block1Run <round>] [-Repo <checkout>] [-Only item[,item]] [-WithEmptySkip2] [-WithA2C] [-PreflightOnly] [-DryRun] [-Force]
# Without -Only every item of plan3.json flies except the optional one: emptyskip2 (only after the watch fix is in the
#   trial: -WithEmptySkip2). -Only overrides the switch. -WithA2C is a no-op since the claims audit (2026-12-08): C
#   (free_cadence 0) flies inside a2slots (A B C C B A), the a2c item is gone.
# -Block2Run: block 2's round (its a1worker arms are pooled into A1's cross-start comparison; default the 10:19 round).
# -Block1Run: block 1's round (G11 MDE for vbpin's cross-launch note only).
param([Parameter(Mandatory)][string]$Trial, [string]$HeavyMission, [string]$Block1Run,
  [string]$Block2Run = 'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs\20261208-1019',
  [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ', [string]$Only,
  [switch]$WithEmptySkip2, [switch]$WithA2C, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$plan = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'plan3.json') -Raw | ConvertFrom-Json
if (-not $Only) {
  $want = @($plan.blocks.block3.items | Where-Object { -not $_.optional -or ($_.name -eq 'emptyskip2' -and $WithEmptySkip2) } | ForEach-Object name)
  $Only = $want -join ','
}
if ($WithA2C) { Write-Host '-WithA2C: no-op (C flies inside a2slots since 2026-12-08)' }
Write-Host "block 3 items: $Only"
$a = @('-NoProfile', '-File', (Join-Path $PSScriptRoot 'run-block1.ps1'), '-Trial', $Trial, '-Block', 'block3', '-Repo', $Repo, '-Only', $Only)
if ($HeavyMission) { $a += @('-HeavyMission', $HeavyMission) }
if ($Block1Run) { $a += @('-Block1Run', $Block1Run) }
if ($Block2Run) { $a += @('-Block2Run', $Block2Run) }
foreach ($s in 'PreflightOnly', 'DryRun', 'Force') { if ((Get-Variable $s).Value) { $a += "-$s" } }
& pwsh @a
exit $LASTEXITCODE
