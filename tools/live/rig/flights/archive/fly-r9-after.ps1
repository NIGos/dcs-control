# 2026-12-09 afternoon: one sequential queue (replaces fly-r9-d1b / d2b / lrpexit, whose tee held the session log).
# Order: D1b stereonr+fsr (rig fix: Quad Views off), D2b issue34 on r5 (rig fix: no layers folder), LX lrp exit check,
# then the fair re-flights (fly-r9-refly.ps1) if that script exists. Log: session-2026-12-09e.log (Out-File -Append only).
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$R9 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r9'
$R5 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial'
$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-integ'
$LrpPayload = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-lr-periphery\artifacts\native\dcsqvcull-dev\DcsQvCullPayload.dll'
$log = Join-Path $Live 'session-2026-12-09e.log'
function L([string]$m) { $m | Out-File -LiteralPath $log -Append -Encoding utf8 }
function Run-Part([string]$name, [scriptblock]$cmd) {
  L "=== $(Get-Date -Format HH:mm:ss) part $name start"
  & $cmd *>&1 | ForEach-Object { L ([string]$_) }
  L "=== $(Get-Date -Format HH:mm:ss) part $name exit $LASTEXITCODE"
}
Run-Part 'D1b stereonr,fsr' { & pwsh -NoProfile -File (Join-Path $Live 'run-block4.ps1') -Trial $R9 -Repo $Repo -Only 'stereonr,fsr' }
Run-Part 'D2b issue34 (r5)' { & pwsh -NoProfile -File (Join-Path $Live 'run-block4.ps1') -Trial $R5 -Repo $Repo -Only issue34 }
Run-Part 'LX lrp exit check' { & pwsh -NoProfile -File (Join-Path $Live 'run-lrpexit.ps1') -Trial $R9 -Payload $LrpPayload -Repo $Repo }
$refly = Join-Path $Live 'fly-r9-refly.ps1'
if (Test-Path -LiteralPath $refly) { Run-Part 'RF fair re-flights' { & pwsh -NoProfile -File $refly -NoWait } } else { L "fly-r9-refly.ps1 not ready: re-flights not queued" }
L "AFTER DONE"
