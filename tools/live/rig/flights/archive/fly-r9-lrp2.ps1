# 2026-12-09: lrp re-fly after the cap redesign (verdict arm FG off heavy + lrpfg report), queued after fly-r9-day.ps1.
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$R9 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r9'
$Heavy = 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\live\missions\heavy_germany_f4.miz'
$log = Join-Path $Live 'session-2026-12-09d.log'
while (-not (Select-String -LiteralPath $log -Pattern 'ALL PARTS DONE' -Quiet)) { Start-Sleep 30 }
Start-Sleep 20
Write-Host "=== $(Get-Date -Format HH:mm:ss) part L2 (lrp redesigned) start"
& pwsh -NoProfile -File (Join-Path $Live 'run-session.ps1') -TrialR9 $R9 -HeavyMission $Heavy -Part 'L' -NoSmoke
Write-Host "=== $(Get-Date -Format HH:mm:ss) part L2 exit $LASTEXITCODE"
Write-Host "LRP2 DONE"
