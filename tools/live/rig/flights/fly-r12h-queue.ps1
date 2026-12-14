#Requires -Version 7
# fly-r12h-queue.ps1 (2026-12-14): the session on the package with the lean mask replays, the parked fast reject and
# TreesByLimit=3: rcsmoke -> verify (fly-r12f-queue.ps1, its gates and log) -> defprofile (the app's own default engine-on
# profile, so the new tree default) -> smallex (fly-r12-fiq.ps1 -Item smallex, readout_smallex.py). Driver events between
# two parts are written to the log.
#   pwsh -NoProfile -File fly-r12h-queue.ps1 -Trial <package> -Commit <sha prefix> [-From rcsmoke|defprofile|smallex] [-ListOnly]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [ValidateSet('rcsmoke', 'defprofile', 'smallex')][string]$From = 'rcsmoke', [switch]$ListOnly)
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$Log = Join-Path $Live "session-$(Get-Date -Format 'yyyy-MM-dd')-r12h.log"
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8; Write-Host $m }
function Get-DriverEvents([datetime]$Since) { @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'nvlddmkm', 'Display'; StartTime = $Since } -ErrorAction SilentlyContinue | Where-Object Id -ne 4127).Count }
$all = @('rcsmoke', 'defprofile', 'smallex')
$base = @('-Trial', $Trial, '-Commit', $Commit); if ($ListOnly) { $base += '-ListOnly' }
$pre = @('-Trial', $Trial, '-Commit', $Commit); if ($ListOnly) { $pre += '-PreflightOnly' }
L "=== $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') r12h queue on $Trial ($Commit) from $From$(if ($ListOnly) { ' (LIST ONLY)' })"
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
  if ($p -eq 'rcsmoke' -and -not $ListOnly) {
    $v = $null; try { $j = Get-Content -LiteralPath (Join-Path $Live 'verifyr12\last-verifyr12.json') -Raw | ConvertFrom-Json; if ([datetime]$j.at -ge $t0) { $v = [string]$j.verdict } } catch { }
    if ($v -notmatch '^PASS') { L "=== r12h queue STOPPED: verify '$v'"; exit 1 }
  }
}
L "=== $(Get-Date -Format HH:mm:ss) R12H QUEUE DONE"
exit 0
