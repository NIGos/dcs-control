#Requires -Version 7
# fly-r12h-queue.ps1 (2026-12-14): the session on the package with the lean mask replays, the parked fast reject and
# TreesByLimit=3: rcsmoke -> verify (fly-r12f-queue.ps1, its gates and log) -> defprofile (the app's own default engine-on
# profile, so the new tree default) -> smallex (fly-r12-fiq.ps1 -Item smallex, readout_smallex.py). Driver events between
# two parts are written to the log.
#   pwsh -NoProfile -File fly-r12h-queue.ps1 -Trial <package> -Commit <sha prefix> [-From rcsmoke|defprofile|smallex] [-ListOnly]
# 2026-12-14 (test audit A5): -From a later part needs this package's own verify PASS of today; a part that failed, did not fly
# or left no verdict makes the queue end 1.
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [ValidateSet('rcsmoke', 'defprofile', 'smallex')][string]$From = 'rcsmoke', [switch]$ListOnly)
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
. (Join-Path $Live 'candidate.ps1')
$cand = Get-Candidate $Trial; $open = @()
$Log = Join-Path $Live "session-$(Get-Date -Format 'yyyy-MM-dd')-r12h.log"
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8; Write-Host $m }
function Get-DriverEvents([datetime]$Since) { @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'nvlddmkm', 'Display'; StartTime = $Since } -ErrorAction SilentlyContinue | Where-Object Id -ne 4127).Count }
$all = @('rcsmoke', 'defprofile', 'smallex')
$base = @('-Trial', $Trial, '-Commit', $Commit); if ($ListOnly) { $base += '-ListOnly' }
$pre = @('-Trial', $Trial, '-Commit', $Commit); if ($ListOnly) { $pre += '-PreflightOnly' }
L "=== $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') r12h queue on $Trial ($Commit) from $From$(if ($ListOnly) { ' (LIST ONLY)' })"
if ($From -ne 'rcsmoke' -and -not $ListOnly) { $stop = Get-VerifyStop $Live $cand; if ($stop) { L "=== r12h queue STOPPED: $stop"; exit 1 } }
foreach ($p in @($all | Select-Object -Skip ([Array]::IndexOf($all, $From)))) {
  $t0 = Get-Date
  L "=== $($t0.ToString('HH:mm:ss')) $p start"
  $a = switch ($p) {
    'rcsmoke' { @('-File', (Join-Path $Live 'fly-r12f-queue.ps1')) + $base + @('-Only', 'rcsmoke,verify', '-Log', $Log) }
    'defprofile' { @('-File', (Join-Path $Live 'fly-r12-defprofile.ps1')) + $pre }
    'smallex' { @('-File', (Join-Path $Live 'fly-r12-fiq.ps1'), '-Item', 'smallex') + $pre }
  }
  & pwsh -NoProfile -NonInteractive @a *>&1 | ForEach-Object { $s = [string]$_; if ($p -in 'defprofile', 'smallex') { $s | Out-File -LiteralPath $Log -Append -Encoding utf8 }; if ($s -match '^(VERDICT|REPORT|pre-flight|===)') { Write-Host $s } }
  $rc = $LASTEXITCODE
  L "=== $(Get-Date -Format HH:mm:ss) $p end: exit $rc, $([int]((Get-Date) - $t0).TotalMinutes) min, new driver events: $(Get-DriverEvents $t0)"
  if ($ListOnly) { if ($rc) { $open += $p }; continue }
  if ($p -eq 'rcsmoke') {
    $stop = $(if ($rc) { "exit $rc" } else { Get-VerifyStop $Live $cand })
    if ($stop) { L "=== r12h queue STOPPED after rcsmoke / verify: $stop"; exit 1 }
  } elseif ($p -eq 'backlog') { if ($rc) { $open += $p } }
  else {
    $j = Get-Receipt $Live $p $t0 $cand
    if (-not (Test-PartDone $p $rc ([string]$j.verdict))) { $open += $p; L "=== $p`: failed or not flown ('$($j.verdict)')" }
  }
}
if ($open.Count) { L "=== r12h queue: failed or not flown: $($open -join ', ')" }
L "=== $(Get-Date -Format HH:mm:ss) R12H QUEUE DONE"
exit $(if ($open.Count) { 1 } else { 0 })
