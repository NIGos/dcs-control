#Requires -Version 7
# 2026-12-09 refly: the fair re-flights, one after the other (RUNNER_PLAN.md section 11). Called by fly-r9-after.ps1 with
# -NoWait once its own parts are done; standalone (no -NoWait) it first waits for fly-r9-after's "part LX lrp exit check
# exit" line in session-2026-12-09e.log (polling, never holding the log open).
#   pwsh -NoProfile -File fly-r9-refly.ps1 [-NoWait] [-ListOnly] [-Log <file>]
# Order: issue34 on r5 (rig fix noqv3b: awake check without the module), stereonr + fsr on r9 (fsr reader: direct DX11
# path), then a1live, vbpin, prefilter, fardepth, a2scout (run-refly.ps1, trial-r9), and a2slots only when the a2scout
# read-out of THIS queue says GO. Every line goes to the log with Out-File -Append (no tee, nothing held open); nothing
# is written to stdout, so the caller's capture adds no duplicate. -ListOnly: log the plan and the commands, fly nothing.
param([switch]$NoWait, [switch]$ListOnly, [string]$Log)
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$R9 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r9'
$R5 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial'
$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-integ'
if (-not $Log) { $Log = Join-Path $Live 'session-2026-12-09e.log' }
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8 }
$began = Get-Date

if (-not $NoWait -and -not $ListOnly) {
  L "=== $(Get-Date -Format HH:mm:ss) refly: waiting for fly-r9-after's lrp exit check to end (session-2026-12-09e.log)"
  while (-not (Select-String -LiteralPath (Join-Path $Live 'session-2026-12-09e.log') -Pattern '^=== \S+ part LX lrp exit check exit' -Quiet -ErrorAction SilentlyContinue)) { Start-Sleep 30 }
}

$items = @(
  @{ name = 'issue34 (r5, no module: rig noqv3b)'; file = 'run-block4.ps1'; args = @('-Trial', $R5, '-Repo', $Repo, '-Only', 'issue34') }
  @{ name = 'stereonr,fsr (r9; fsr reader: direct DX11 path)'; file = 'run-block4.ps1'; args = @('-Trial', $R9, '-Repo', $Repo, '-Only', 'stereonr,fsr') }
  @{ name = 'a1live'; file = 'run-refly.ps1'; args = @('-Item', 'a1live', '-Trial', $R9, '-Repo', $Repo) }
  @{ name = 'vbpin'; file = 'run-refly.ps1'; args = @('-Item', 'vbpin', '-Trial', $R9, '-Repo', $Repo) }
  @{ name = 'prefilter'; file = 'run-refly.ps1'; args = @('-Item', 'prefilter', '-Trial', $R9, '-Repo', $Repo) }
  @{ name = 'fardepth'; file = 'run-refly.ps1'; args = @('-Item', 'fardepth', '-Trial', $R9, '-Repo', $Repo) }
  @{ name = 'a2scout'; file = 'run-refly.ps1'; args = @('-Item', 'a2scout', '-Trial', $R9, '-Repo', $Repo) }
  @{ name = 'a2slots'; file = 'run-refly.ps1'; args = @('-Item', 'a2slots', '-Trial', $R9, '-Repo', $Repo); gate = 'a2scout' }
)
L "=== $(Get-Date -Format HH:mm:ss) refly start: $(($items | ForEach-Object name) -join '; ')$(if ($ListOnly) { ' (LIST ONLY: nothing flies)' })"
foreach ($it in $items) {
  if ($it.gate) {
    # a2slots only after a GO of the a2scout flown by THIS queue (refly\last-a2scout.json written after $began)
    $lj = Join-Path $Live "refly\last-$($it.gate).json"
    $v = $null
    if (Test-Path -LiteralPath $lj) { try { $j = Get-Content -LiteralPath $lj -Raw | ConvertFrom-Json; if ([datetime]$j.at -ge $began) { $v = [string]$j.verdict } } catch { } }
    if (-not ($v -like 'GO*')) {
      L "=== $(Get-Date -Format HH:mm:ss) $($it.name) skipped: $($it.gate) verdict of this queue '$(if ($v) { $v } else { 'none' })' (needs GO)"
      if (-not $ListOnly) { continue }
    }
  }
  $cmd = @('-NoProfile', '-File', (Join-Path $Live $it.file)) + $it.args
  L "=== $(Get-Date -Format HH:mm:ss) part $($it.name) start: pwsh $($cmd -join ' ')"
  if ($ListOnly) { L "=== $(Get-Date -Format HH:mm:ss) part $($it.name) listed only"; continue }
  & pwsh @cmd *>&1 | ForEach-Object { L ([string]$_) }
  L "=== $(Get-Date -Format HH:mm:ss) part $($it.name) exit $LASTEXITCODE"
}
L "REFLY DONE"
exit 0
