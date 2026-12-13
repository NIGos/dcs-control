# 2026-12-09: lrp exit check (3 starts, heavy, FG off) queued after the issue34 re-fly.
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$log = Join-Path $Live 'session-2026-12-09d.log'
function L([string]$m) { $m | Out-File -LiteralPath $log -Append -Encoding utf8; Write-Host $m }
while (-not (Select-String -LiteralPath $log -Pattern 'D2B DONE' -Quiet)) { Start-Sleep 30 }
Start-Sleep 20
L "=== $(Get-Date -Format HH:mm:ss) part LX (lrp exit check) start"
& pwsh -NoProfile -File (Join-Path $Live 'run-lrpexit.ps1') -Trial 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r9' -Payload 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-lr-periphery\artifacts\native\dcsqvcull-dev\DcsQvCullPayload.dll' -Repo 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-integ' *>&1 | Out-File -LiteralPath (Join-Path $Live 'session-2026-12-09-lrpexit.log') -Append -Encoding utf8
L "=== $(Get-Date -Format HH:mm:ss) part LX exit $LASTEXITCODE"
Get-ChildItem 'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs' -Directory | Sort-Object Name | Select-Object -Last 1 | ForEach-Object { $r = Join-Path $_.FullName 'readout-lrpexit.md'; if (Test-Path $r) { (Get-Content $r | Select-String '^\| ') | ForEach-Object { L $_.Line } } }
L "LRPEXIT DONE"
