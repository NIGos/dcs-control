# 2026-12-09: r9 READY flights after the smoke start (smoke 20261209-0932: 11 PASS, submit KILLED by the cockpit-mask
# xrEndFrame hook = product fix for r10). cum_ramp / cum_move wait for r10 (FG on + SubmitThread would be killed).
# Order: A (factorial, submit FG off, k2trees), L (lrp), B g13b only, C (block 3), D (block 4 + issue34 on r5).
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$R9 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r9'
$Heavy = 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\live\missions\heavy_germany_f4.miz'
$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-integ'
function Stamp([string]$m) { Write-Host "=== $(Get-Date -Format HH:mm:ss) $m" }
foreach ($p in 'A', 'L') {
  Stamp "part $p start"
  & pwsh -NoProfile -File (Join-Path $Live 'run-session.ps1') -TrialR9 $R9 -HeavyMission $Heavy -Part $p -NoSmoke
  Stamp "part $p exit $LASTEXITCODE"
}
Stamp 'part B (g13b only) start'
& pwsh -NoProfile -File (Join-Path $Live 'run-block5.ps1') -Trial $R9 -Repo $Repo -HeavyMission $Heavy -Only 'g13b'
Stamp "part B (g13b only) exit $LASTEXITCODE"
foreach ($p in 'C', 'D') {
  Stamp "part $p start"
  & pwsh -NoProfile -File (Join-Path $Live 'run-session.ps1') -TrialR9 $R9 -HeavyMission $Heavy -Part $p -NoSmoke
  Stamp "part $p exit $LASTEXITCODE"
}
Stamp 'ALL PARTS DONE'
