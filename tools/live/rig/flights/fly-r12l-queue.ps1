#Requires -Version 7
# fly-r12l-queue.ps1 (2026-12-16): the short release round of cand-r12l = 6f633760 + the test-folder fix + the safe tree pin.
#   rcsmoke   (fly-r12f-queue.ps1 -Only rcsmoke), then check_pinsafe.py on its log                       ~15 min
#   pinblock  fly-r12-pinblock.ps1: heavy, FG off, TreesByLimit 3 / 0 live, six pairs of 60 s              ~22 min
#   verify    fly-r12-verify.ps1 -FirstStartOnly: the first start of the verify, no sound start            ~10 min
# Dropped by the pilot's order for a quick round (docs/MEASUREMENTS.md, the freeze note): stockall's blocks, verify's sound start, defprofile.
# The soak is flown once, later: -Only soak (it needs this package's own smoke and verify PASS of the last two days).
# The queue stops when the smoke, its log check or the verify does not pass, when the pin itself FAILS or the block reads KILL, and on a new
# driver event (exit 2). An INVALID or unresolved gain does not stop it: verify flies, the block is listed as open (exit 1).
#   pwsh -NoProfile -File fly-r12l-queue.ps1 -Trial <package> -Commit <sha prefix> [-From rcsmoke|pinblock|verify] [-Only <part,...>] [-ListOnly]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [ValidateSet('rcsmoke', 'pinblock', 'verify')][string]$From = 'rcsmoke', [string]$Only, [switch]$ListOnly)
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
. (Join-Path $Live 'candidate.ps1')
$cand = Get-Candidate $Trial; $open = @()
if (-not $cand.payload) { Write-Host "no package at $Trial"; exit 2 }
$Check = Join-Path $Live 'check_pinsafe.py'; $Py = Join-Path $env:LOCALAPPDATA 'Programs\Python\Python312\python.exe'
$Log = Join-Path $Live "session-$(Get-Date -Format 'yyyy-MM-dd')-r12l.log"
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8; Write-Host $m }
function Get-DriverEvents([datetime]$Since) { @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'nvlddmkm', 'Display'; StartTime = $Since } -ErrorAction SilentlyContinue | Where-Object { $_.ProviderName -ne 'Display' -or $_.Level -in 1, 2, 3 }).Count }
function Get-SmokePass([datetime]$Since) { $j = Get-Receipt $Live 'rcsmoke' $Since $cand; if ($j -and [string]$j.verdict -match '^SMOKE PASS') { $j } }
function Test-SmokeLog([string]$Round) { $c = [string](& $Py -I $Check --run $Round 2>&1 | Select-Object -Last 1); $ok = $LASTEXITCODE -eq 0; L $c; $ok }
$all = @('rcsmoke', 'pinblock', 'verify')
$parts = @($all | Select-Object -Skip ([Array]::IndexOf($all, $From)))
if ($Only) { $want = $Only -split ','; if (@($want | Where-Object { $_ -notin ($all + 'soak') }).Count) { Write-Host "unknown part in '$Only'"; exit 2 }; $parts = @(($all + 'soak') | Where-Object { $_ -in $want }) }
elseif ($ListOnly) { $parts += 'soak' }
$pre = @('-Trial', $Trial, '-Commit', $Commit); if ($ListOnly) { $pre += '-PreflightOnly' }
L "=== $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') r12l queue on $Trial ($Commit): $($parts -join ', ')$(if ($ListOnly) { ' (LIST ONLY)' })"
$two = (Get-Date).Date.AddDays(-1)
if (-not $ListOnly -and $parts[0] -ne 'rcsmoke') {
  $sj = Get-SmokePass $two
  if (-not $sj) { L '=== r12l queue STOPPED: no smoke PASS of this package'; exit 1 }
  if (-not (Test-SmokeLog ([string]$sj.round))) { L "=== r12l queue STOPPED: the smoke's log check failed"; exit 1 }
}
foreach ($p in $parts) {
  if ($p -eq 'soak' -and -not $ListOnly) {
    $v = Get-Receipt $Live 'verifyr12' $two $cand
    if (-not $v -or [string]$v.verdict -notmatch '^PASS') { L "=== r12l queue STOPPED before soak: no verify PASS of this package ('$($v.verdict)')"; exit 1 }
  }
  $t0 = Get-Date
  L "=== $($t0.ToString('HH:mm:ss')) $p start"
  $a = switch ($p) {
    'rcsmoke' { @('-File', (Join-Path $Live 'fly-r12f-queue.ps1'), '-Trial', $Trial, '-Commit', $Commit, '-Only', 'rcsmoke', '-Log', $Log) + @(if ($ListOnly) { '-ListOnly' }) }
    'pinblock' { @('-File', (Join-Path $Live 'fly-r12-pinblock.ps1')) + $pre }
    'verify' { @('-File', (Join-Path $Live 'fly-r12-verify.ps1')) + $pre + @('-FirstStartOnly') }
    'soak' { @('-File', (Join-Path $Live 'fly-r12-soak.ps1')) + $pre + @('-LegWaitSec', '240') }
  }
  & pwsh -NoProfile -NonInteractive @a *>&1 | ForEach-Object { $s = [string]$_; if ($p -ne 'rcsmoke') { $s | Out-File -LiteralPath $Log -Append -Encoding utf8 }; if ($s -match '^(VERDICT|REPORT|FAIL|pre-flight|driver stalls|===)') { Write-Host $s } }
  $rc = $LASTEXITCODE; $ev = Get-DriverEvents $t0
  L "=== $(Get-Date -Format HH:mm:ss) $p end: exit $rc, $([int]((Get-Date) - $t0).TotalMinutes) min, new driver events: $ev"
  if ($ListOnly) {
    if ($p -eq 'rcsmoke') { $c = [string](& $Py -I $Check --selftest 2>&1 | Select-Object -Last 1); if ($LASTEXITCODE) { $rc = 1 }; L "pre-flight check_pinsafe.py: $c" }
    if ($p -eq 'pinblock') { $c = [string](& $Py -I (Join-Path $Live 'test_readout_pinblock.py') 2>&1 | Select-Object -Last 1); if ($LASTEXITCODE) { $rc = 1 }; L "pre-flight test_readout_pinblock.py: $c" }
    if ($rc) { $open += $p }; continue
  }
  if ($ev) { L "=== r12l queue STOPPED after $p`: $ev new driver event(s). Look first, then -From"; exit 2 }
  $item = @{ rcsmoke = 'rcsmoke'; pinblock = 'pinblock'; verify = 'verifyr12'; soak = 'soak' }[$p]
  $j = Get-Receipt $Live $item $t0 $cand; $v = [string]$j.verdict
  L "=== $p verdict: $(if ($v) { $v } else { 'none' })"
  switch ($p) {
    'rcsmoke' {
      if ($rc -or $v -notmatch '^SMOKE PASS') { L "=== r12l queue STOPPED after rcsmoke: '$v' (exit $rc)"; exit 1 }
      if (-not (Test-SmokeLog ([string]$j.round))) { L "=== r12l queue STOPPED: the smoke's log check failed (check_pinsafe.py)"; exit 1 }
    }
    'pinblock' { if ($v -match '^(FAIL|KILL)') { L "=== r12l queue STOPPED after pinblock: $v"; exit 1 }; if ($rc -or $v -notmatch '^(GO|PASS)' -or $v -match 'LOOK') { $open += $p } }
    'verify' { if ($rc -or $v -notmatch '^PASS') { L "=== r12l queue STOPPED after verify: '$v' (exit $rc)"; exit 1 } }
    'soak' { if (-not (Test-PartDone 'soak' $rc $v)) { $open += $p } }
  }
}
if ($open.Count) { L "=== r12l queue: failed or open: $($open -join ', ')" }
L "=== $(Get-Date -Format HH:mm:ss) R12L QUEUE DONE"
exit $(if ($open.Count) { 1 } else { 0 })
