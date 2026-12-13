#Requires -Version 7
# fly-r10-vbgate.ps1 (2026-12-10, from the fly-r9-*.ps1 queue scripts; those are not changed): vbgate (run-vbgate.ps1: planVBGATE.json, vg_cpu + vg_dlss heavy ABBA TreesByLimit 0/1, vg_fg ramp), ~65 min, 3 starts (longest ~24 min).
# Trial: trial-r10 (r10/integ c1ab305e, DCS 2.9.33.31054), Repo = the r10-integ worktree.
#   pwsh -NoProfile -File fly-r10-vbgate.ps1 [-ListOnly] [-Log <file>]
# Every line goes to the log with Out-File -Append (no tee, nothing held open). -ListOnly: log the command, fly nothing.
# Pre-flight: run-vbgate.ps1 own pre-flight (strings TreesByLimitPinnedMarginMs / "trees by limit: cost set" / BillboardPinAtCreation in the trial payload, heavy + ramp missions, keys at every mark); payload to live\engine-vbgate\payload.
param([switch]$ListOnly, [string]$Log)
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$R10 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r10'
$R5 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial'
$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r10-integ'
$Heavy = 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\live\missions\heavy_germany_f4.miz'
if (-not $Log) { $Log = Join-Path $Live 'session-2026-12-10-r10.log' }
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8 }
function Fly([string]$Part, [string]$File, [string[]]$A) {
  $cmd = @('-NoProfile', '-File', (Join-Path $Live $File)) + $A
  L "=== $(Get-Date -Format HH:mm:ss) part $Part start: pwsh $($cmd -join ' ')"
  if ($ListOnly) { L "=== $(Get-Date -Format HH:mm:ss) part $Part listed only"; return 0 }
  & pwsh @cmd *>&1 | ForEach-Object { L ([string]$_) }
  $rc = $LASTEXITCODE
  L "=== $(Get-Date -Format HH:mm:ss) part $Part exit $rc"
  return $rc
}
$rc = Fly 'R10-VBGATE vbgate (r10)' 'run-vbgate.ps1' @('-Trial', $R10, '-Repo', $Repo, '-HeavyMission', $Heavy)
L 'VBGATE DONE'
exit $rc
