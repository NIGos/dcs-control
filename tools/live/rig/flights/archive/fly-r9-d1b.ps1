# 2026-12-09: stereonr + fsr re-fly after the rig fix for Quad Views off (quadviews\settings.cfg missing), queued after the lrp re-fly.
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$R9 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r9'
$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-integ'
$log = Join-Path $Live 'session-2026-12-09d.log'
while (-not (Select-String -LiteralPath $log -Pattern 'LRP2 DONE' -Quiet)) { Start-Sleep 30 }
Start-Sleep 20
Write-Host "=== $(Get-Date -Format HH:mm:ss) part D1b (stereonr, fsr re-fly) start"
& pwsh -NoProfile -File (Join-Path $Live 'run-block4.ps1') -Trial $R9 -Repo $Repo -Only 'stereonr,fsr'
Write-Host "=== $(Get-Date -Format HH:mm:ss) part D1b exit $LASTEXITCODE"
Write-Host "D1B DONE"
