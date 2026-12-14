#Requires -Version 7
# fly-r12g-queue.ps1 (2026-12-14): the follow-up session on ONE package: rcsmoke -> verify -> fastrej (fly-r12-fiq.ps1 -Item
# fastrej, with Q27's second WPR capture at its end) -> fdmask (fly-r12-fdmask.ps1) -> backlog parts sgf (with its rung ladder)
# and q7 (fly-backlog-queue.ps1). rcsmoke and verify through fly-r12f-queue.ps1 (its gates and log). A new GPU driver event
# (nvlddmkm / Display) between two parts is written to the log; a bugcheck ends everything by itself.
#   pwsh -NoProfile -File fly-r12g-queue.ps1 -Trial <package> -Commit <sha prefix> [-From rcsmoke|fastrej|fdmask|backlog] [-ListOnly]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [ValidateSet('rcsmoke', 'fastrej', 'fdmask', 'backlog')][string]$From = 'rcsmoke', [switch]$ListOnly)
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$Log = Join-Path $Live "session-$(Get-Date -Format 'yyyy-MM-dd')-r12g.log"
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8; Write-Host $m }
function Get-DriverEvents([datetime]$Since) { @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'nvlddmkm', 'Display'; StartTime = $Since } -ErrorAction SilentlyContinue | Where-Object Id -ne 4127).Count }
$all = @('rcsmoke', 'fastrej', 'fdmask', 'backlog')
$base = @('-Trial', $Trial, '-Commit', $Commit); if ($ListOnly) { $base += '-ListOnly' }
$pre = @('-Trial', $Trial, '-Commit', $Commit); if ($ListOnly) { $pre += '-PreflightOnly' }
L "=== $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') r12g queue on $Trial ($Commit) from $From$(if ($ListOnly) { ' (LIST ONLY)' })"
foreach ($p in @($all | Select-Object -Skip ([Array]::IndexOf($all, $From)))) {
  $t0 = Get-Date
  L "=== $($t0.ToString('HH:mm:ss')) $p start"
  $a = switch ($p) {
    'rcsmoke' { @('-File', (Join-Path $Live 'fly-r12f-queue.ps1')) + $base + @('-Only', 'rcsmoke,verify', '-Log', $Log) }
    'fastrej' { @('-File', (Join-Path $Live 'fly-r12-fiq.ps1'), '-Item', 'fastrej') + $pre }
    'fdmask' { @('-File', (Join-Path $Live 'fly-r12-fdmask.ps1')) + $pre }
    'backlog' { @('-File', (Join-Path $Live 'fly-backlog-queue.ps1')) + $base + @('-Only', 'sgf,q7', '-Log', $Log) }
  }
  & pwsh -NoProfile -NonInteractive @a *>&1 | ForEach-Object { $s = [string]$_; if ($p -in 'fastrej', 'fdmask') { $s | Out-File -LiteralPath $Log -Append -Encoding utf8 }; if ($s -match '^(VERDICT|REPORT|pre-flight|===)') { Write-Host $s } }
  $rc = $LASTEXITCODE
  L "=== $(Get-Date -Format HH:mm:ss) $p end: exit $rc, $([int]((Get-Date) - $t0).TotalMinutes) min, new driver events: $(Get-DriverEvents $t0)"
  if ($p -eq 'rcsmoke' -and -not $ListOnly) {
    $v = $null; try { $j = Get-Content -LiteralPath (Join-Path $Live 'verifyr12\last-verifyr12.json') -Raw | ConvertFrom-Json; if ([datetime]$j.at -ge $t0) { $v = [string]$j.verdict } } catch { }
    if ($v -notmatch '^PASS') { L "=== r12g queue STOPPED: verify '$v'"; exit 1 }
  }
}
L "=== $(Get-Date -Format HH:mm:ss) R12G QUEUE DONE"
exit 0
