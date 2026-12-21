#Requires -Version 7
# start-night.ps1 (2026-12-16): fly-night-1215.ps1 with tonight's two packages, and for this night only the recovery at the next sign-in (night-task.ps1, night-recover.ps1).
#   pwsh -NoProfile -File start-night.ps1 -ResCommit <sha of the research package> [the switches of fly-night-1215.ps1]
# -ListOnly: only the pre-flights and the minutes; nothing is registered. Another package in its place (minutes before the real one is built): -Res <dir> -ResCommit <sha>.
param([string]$Res = '', [Parameter(Mandatory)][string]$ResCommit, [string]$R12k = '', [string]$R12kCommit = '295b8ccb', [string]$TestRoot = '', [Parameter(ValueFromRemainingArguments)]$Rest)
$A = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07'; $Task = Join-Path $PSScriptRoot 'night-task.ps1'
if (-not $Res) { $Res = Join-Path $A 'cand-res3' }; if (-not $R12k) { $R12k = Join-Path $A 'cand-r12k' }
$t = @(if ($TestRoot) { '-TestLog', (Join-Path $TestRoot 'task.txt') }); $r = @($Rest | Where-Object { $null -ne $_ } | ForEach-Object { [string]$_ }); if ($TestRoot) { $r += '-TestRoot', $TestRoot }
$on = -not ($r -match '^-(ListOnly|Resume)$')
if ($on) { & pwsh -NoProfile -NonInteractive -File $Task -Register -Until (Get-Date).AddHours(12).ToString('o') @t; if ($LASTEXITCODE) { 'the night flies without the recovery after a crash' } }
try { & pwsh -NoProfile -File (Join-Path $PSScriptRoot 'fly-night-1215.ps1') -Res $Res -ResCommit $ResCommit -R12k $R12k -R12kCommit $R12kCommit @r; $c = $LASTEXITCODE }
finally { if ($on) { & pwsh -NoProfile -NonInteractive -File $Task -Remove @t } }
exit $c
