#Requires -Version 7
# fly-r12g-queue.ps1 (2026-12-14): the follow-up session on ONE package: rcsmoke -> verify -> fastrej (fly-r12-fiq.ps1 -Item
# fastrej, with Q27's second WPR capture at its end) -> fdmask (fly-r12-fdmask.ps1) -> backlog parts sgf (with its rung ladder)
# and q7 (fly-backlog-queue.ps1). rcsmoke and verify through fly-r12f-queue.ps1 (its gates and log). A new GPU driver event
# (nvlddmkm / Display) between two parts is written to the log; a bugcheck ends everything by itself.
#   pwsh -NoProfile -File fly-r12g-queue.ps1 -Trial <package> -Commit <sha prefix> [-From rcsmoke|fastrej|fdmask|backlog] [-ListOnly]
# 2026-12-14 (test audit A5): -From a later part needs this package's own verify PASS of today; a part that failed, did not fly
# or left no verdict makes the queue end 1.
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [ValidateSet('rcsmoke', 'fastrej', 'fdmask', 'backlog')][string]$From = 'rcsmoke', [switch]$ListOnly)
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
. (Join-Path $Live 'candidate.ps1')
$cand = Get-Candidate $Trial; $open = @()
$Log = Join-Path $Live "session-$(Get-Date -Format 'yyyy-MM-dd')-r12g.log"
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8; Write-Host $m }
function Get-DriverEvents([datetime]$Since) { @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'nvlddmkm', 'Display'; StartTime = $Since } -ErrorAction SilentlyContinue | Where-Object Id -ne 4127).Count }
$all = @('rcsmoke', 'fastrej', 'fdmask', 'backlog')
$base = @('-Trial', $Trial, '-Commit', $Commit); if ($ListOnly) { $base += '-ListOnly' }
$pre = @('-Trial', $Trial, '-Commit', $Commit); if ($ListOnly) { $pre += '-PreflightOnly' }
L "=== $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') r12g queue on $Trial ($Commit) from $From$(if ($ListOnly) { ' (LIST ONLY)' })"
if ($From -ne 'rcsmoke' -and -not $ListOnly) { $stop = Get-VerifyStop $Live $cand; if ($stop) { L "=== r12g queue STOPPED: $stop"; exit 1 } }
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
  if ($ListOnly) { if ($rc) { $open += $p }; continue }
  if ($p -eq 'rcsmoke') {
    $stop = $(if ($rc) { "exit $rc" } else { Get-VerifyStop $Live $cand })
    if ($stop) { L "=== r12g queue STOPPED after rcsmoke / verify: $stop"; exit 1 }
  } elseif ($p -eq 'backlog') { if ($rc) { $open += $p } }
  else {
    $j = Get-Receipt $Live $p $t0 $cand
    if (-not (Test-PartDone $p $rc ([string]$j.verdict))) { $open += $p; L "=== $p`: failed or not flown ('$($j.verdict)')" }
  }
}
if ($open.Count) { L "=== r12g queue: failed or not flown: $($open -join ', ')" }
L "=== $(Get-Date -Format HH:mm:ss) R12G QUEUE DONE"
exit $(if ($open.Count) { 1 } else { 0 })
