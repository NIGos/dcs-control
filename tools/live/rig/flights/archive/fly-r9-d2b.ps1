# 2026-12-09: issue34 re-fly on r5 after the rig fix for a profile with no OpenXR layers, queued after D1b.
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$R5 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial'
$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-integ'
$log = Join-Path $Live 'session-2026-12-09d.log'
while (-not (Select-String -LiteralPath $log -Pattern 'D1B DONE' -Quiet)) { Start-Sleep 30 }
Start-Sleep 20
Write-Host "=== $(Get-Date -Format HH:mm:ss) part D2b (issue34 re-fly, r5) start"
& pwsh -NoProfile -File (Join-Path $Live 'run-block4.ps1') -Trial $R5 -Repo $Repo -Only issue34
Write-Host "=== $(Get-Date -Format HH:mm:ss) part D2b exit $LASTEXITCODE"
Write-Host "D2B DONE"
