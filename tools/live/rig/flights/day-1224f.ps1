#Requires -Version 7
# day-1224f.ps1 (2026-12-24): the monocle rim first (package-f, in front), then the timing parts of day-1224b with the same package.
$pk = 'E:\Storage\Code Projects\DCSControl\artifacts\research-2026-12-24\FLIGHTS\package-f'
Set-Location $PSScriptRoot; "=== monocle $(Get-Date -Format HH:mm:ss)"
& pwsh -NoProfile -File fly-r12-monocle.ps1 -Trial $pk -Commit f8f93004 -Key cockpit_head_mesh -Where ofxr -Reader (Join-Path $PSScriptRoot 'visor79\read_monocle.py') 2>&1; "=== monocle exit $LASTEXITCODE $(Get-Date -Format HH:mm:ss)"
& pwsh -NoProfile -File day-1224b.ps1 -Trial $pk 2>&1
"=== ALL DONE $(Get-Date -Format HH:mm:ss)"
