#Requires -Version 7
# fly-r12-vbgate.ps1 (2026-12-11, from fly-r10-vbgate.ps1, not changed): the vbgate refly on trial-r12 (r12/integ bc02bccf, which
# has the gate fix 22534e87 "N4 TreesByLimit exit: back on only when the trees-on scene is GPU-limited"). run-vbgate.ps1 as it
# is (planVBGATE.json, vg_cpu + vg_dlss heavy ABBA TreesByLimit 0/1, vg_fg ramp; readout_vbgate.py pre-registered), ~65 min, 3 starts.
#   pwsh -NoProfile -File fly-r12-vbgate.ps1 [-ListOnly] [-Log <file>]
param([switch]$ListOnly, [string]$Log)
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$R12 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r12'
$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ'
$Heavy = 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\live\missions\heavy_germany_f4.miz'
if (-not $Log) { $Log = Join-Path $Live 'session-2026-12-11-r12.log' }
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8 }
$cmd = @('-NoProfile', '-File', (Join-Path $Live 'run-vbgate.ps1'), '-Trial', $R12, '-Repo', $Repo, '-HeavyMission', $Heavy)
if ($ListOnly) { $cmd += '-PreflightOnly' }
L "=== $(Get-Date -Format HH:mm:ss) part vbgate (r12) start: pwsh $($cmd -join ' ')"
& pwsh @cmd *>&1 | ForEach-Object { L ([string]$_) }
$rc = $LASTEXITCODE
L "=== $(Get-Date -Format HH:mm:ss) part vbgate (r12) exit $rc"
L 'VBGATE DONE'
exit $rc
