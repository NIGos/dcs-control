# 2026-12-09: issue34 fifth try (18:25 flew; the early reader still wanted the WWT line: early.py now takes ANTIFREEZE; replayed EARLY OK 71.6 fps), after LX3.
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$log = Join-Path $Live 'session-2026-12-09e.log'
$R5 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial'
$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-integ'
function L([string]$m) { $m | Out-File -LiteralPath $log -Append -Encoding utf8 }
while (-not (Select-String -LiteralPath $log -Pattern 'LX3 DONE' -Quiet)) { Start-Sleep 60 }
Start-Sleep 20
L "=== $(Get-Date -Format HH:mm:ss) part I34e issue34 (r5) start"
& pwsh -NoProfile -File (Join-Path $Live 'run-block4.ps1') -Trial $R5 -Repo $Repo -Only issue34 *>&1 | ForEach-Object { L ([string]$_) }
L "=== $(Get-Date -Format HH:mm:ss) part I34e exit $LASTEXITCODE"
L "I34E DONE"
