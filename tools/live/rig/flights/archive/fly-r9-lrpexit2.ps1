# 2026-12-09: lrp exit check again on the ramp mission (census_f4_germany_f2.miz, FG off): on heavy_germany_f4 FG off even the
# control (lever 0) leaves dcs.log open, so the exit signal cannot separate the lever there (20261209-1444: NOT RESOLVED, no crash evidence in 3 exits).
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$log = Join-Path $Live 'session-2026-12-09e.log'
function L([string]$m) { $m | Out-File -LiteralPath $log -Append -Encoding utf8 }
while (-not (Select-String -LiteralPath $log -Pattern 'REFLY DONE' -Quiet)) { Start-Sleep 60 }
Start-Sleep 20
L "=== $(Get-Date -Format HH:mm:ss) part LX2 lrp exit check on the ramp start"
& pwsh -NoProfile -File (Join-Path $Live 'run-lrpexit.ps1') -Trial 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r9' -Payload 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-lr-periphery\artifacts\native\dcsqvcull-dev\DcsQvCullPayload.dll' -Repo 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-integ' -HeavyMission 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\live\missions\census_f4_germany_f2.miz' *>&1 | ForEach-Object { L ([string]$_) }
L "=== $(Get-Date -Format HH:mm:ss) part LX2 exit $LASTEXITCODE"
L "LRPEXIT2 DONE"
