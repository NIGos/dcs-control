# 2026-12-09: lrp exit check v3 (n0, x2, n0b: research payload loaded, the controls never engaged) on the ramp mission, FG off, after the issue34 queue (I34D).
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$log = Join-Path $Live 'session-2026-12-09e.log'
$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-integ'
function L([string]$m) { $m | Out-File -LiteralPath $log -Append -Encoding utf8 }
while (-not (Select-String -LiteralPath $log -Pattern 'I34D DONE' -Quiet)) { Start-Sleep 60 }
Start-Sleep 20
L "=== $(Get-Date -Format HH:mm:ss) part LX3 lrp exit check v3 start"
& pwsh -NoProfile -File (Join-Path $Live 'run-lrpexit3.ps1') -Trial 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r9' -Payload 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-lr-periphery\artifacts\native\dcsqvcull-dev\DcsQvCullPayload.dll' -Repo $Repo -HeavyMission 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\live\missions\census_f4_germany_f2.miz' *>&1 | ForEach-Object { L ([string]$_) }
L "=== $(Get-Date -Format HH:mm:ss) part LX3 exit $LASTEXITCODE"
L "LX3 DONE"
