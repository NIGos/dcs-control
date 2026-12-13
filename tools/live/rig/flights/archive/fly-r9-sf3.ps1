# 2026-12-09: stereonr + fsr third try (fsr_075 passed at 15:19; fixes: rig Cheeky log copy of an open log, stereonr reader positive control), after I34c.
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$log = Join-Path $Live 'session-2026-12-09e.log'
$R5 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial'
$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-integ'
function L([string]$m) { $m | Out-File -LiteralPath $log -Append -Encoding utf8 }
while (-not (Select-String -LiteralPath $log -Pattern 'I34C DONE' -Quiet)) { Start-Sleep 60 }
Start-Sleep 20
L "=== $(Get-Date -Format HH:mm:ss) part SF3 stereonr,fsr (r9) start"
& pwsh -NoProfile -File (Join-Path $Live 'run-block4.ps1') -Trial 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r9' -Repo $Repo -Only 'stereonr,fsr' *>&1 | ForEach-Object { L ([string]$_) }
L "=== $(Get-Date -Format HH:mm:ss) part SF3 exit $LASTEXITCODE"
L "SF3 DONE"
