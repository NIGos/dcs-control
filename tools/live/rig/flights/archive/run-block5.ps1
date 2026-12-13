#Requires -Version 7
# Block 5 (2026-12-09, method audit): in-start ABBA items on live keys (submit L2, k2trees L3, cum_ramp / cum_move L5, g13b L6;
# optional srvspan L4; mtlock L1 dropped in r9c: MtLockBench inside submit), with the block 1 runner: run-block1.ps1 -Block block5
# (pre-flight, filled scenarios, go-fgdiag, exports, readout_block5.py). Regenerate with gen-block5.ps1 (plan5.json, block5\;
# live key names in block5-keys.json).
#   pwsh -NoProfile -File run-block5.ps1 -Trial <package folder> -HeavyMission <heavy Germany .miz> [-Repo <checkout>]
#        [-Only item[,item]] [-WithOptional] [-PreflightOnly] [-DryRun] [-Force]
# Without -Only every non-optional item of plan5.json flies (-WithOptional adds srvspan). An item whose live key is not in the
# trial's payload FAILs the pre-flight (requires rows): it cannot fly by mistake.
# r9c (2026-12-09, coordinator): every item's pre-flight runs ALONE first (run-block1.ps1 -PreflightOnly -Only <item>). An item
# whose pre-flight FAILs is SKIPPED with a clear line (its preflight.md named); the items that passed fly together. Exit 0 when
# at least one item passed (and, for a real run, flew), 2 when none did.
# After the flights: wpr-readout.ps1 -Run <round>.
param([Parameter(Mandatory)][string]$Trial, [string]$HeavyMission, [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ', [string]$Only,
  [switch]$WithOptional, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$plan = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'plan5.json') -Raw | ConvertFrom-Json
if (-not $Only) { $Only = @($plan.blocks.block5.items | Where-Object { -not $_.optional -or $WithOptional } | ForEach-Object name) -join ',' }
Write-Host "block 5 items: $Only"
$base = @('-NoProfile', '-File', (Join-Path $PSScriptRoot 'run-block1.ps1'), '-Trial', $Trial, '-Block', 'block5', '-Repo', $Repo)
if ($HeavyMission) { $base += @('-HeavyMission', $HeavyMission) }
$ready = @(); $skipped = @()
foreach ($item in @($Only -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })) {
  $out = & pwsh @base -Only $item -PreflightOnly 2>&1 | ForEach-Object { "$_" }
  $code = $LASTEXITCODE
  $sum = $out | Where-Object { $_ -match '^pre-flight: FAIL' } | Select-Object -Last 1
  if ($code -eq 0) { $ready += $item; Write-Host "READY $item ($sum)" -ForegroundColor Green }
  else {
    $why = @($out | Where-Object { $_ -match '^FAIL ' } | ForEach-Object { $_ -replace '^FAIL\s+', '' })
    $skipped += [pscustomobject]@{ item = $item; why = $why; report = $sum }
    Write-Host "SKIP  ${item}: pre-flight failed (exit $code; $sum)" -ForegroundColor Red
    foreach ($w in $why) { Write-Host "        - $w" -ForegroundColor Red }
  }
}
Write-Host ("block 5 pre-flight: {0} ready ({1}), {2} skipped ({3})" -f $ready.Count, ($ready -join ', '), $skipped.Count, (($skipped | ForEach-Object item) -join ', '))
if (-not $ready.Count) { Write-Host 'block 5: no item passed its pre-flight: nothing flies' -ForegroundColor Red; exit 2 }
if ($PreflightOnly) { exit 0 }
$a = $base + @('-Only', ($ready -join ','))
foreach ($s in 'DryRun', 'Force') { if ((Get-Variable $s).Value) { $a += "-$s" } }
& pwsh @a
exit $LASTEXITCODE
