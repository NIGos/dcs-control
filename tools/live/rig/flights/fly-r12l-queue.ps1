#Requires -Version 7
# fly-r12l-queue.ps1 (2026-12-16): the short release round of cand-r12l = 6f633760 + the test-folder fix + the safe tree pin.
#   rcsmoke   (fly-r12f-queue.ps1 -Only rcsmoke), then check_pinsafe.py on its log                       ~15 min
#   pinblock  fly-r12-pinblock.ps1: heavy, FG off, TreesByLimit 3 / 0 live, six pairs of 60 s              ~22 min
#   verify    fly-r12-verify.ps1 -FirstStartOnly: the first start of the verify, no sound start            ~10 min
# Dropped by the pilot's order for a quick round (docs/MEASUREMENTS.md, the freeze note): stockall's blocks, verify's sound start, defprofile.
# The soak is flown once, later: -Only soak (it needs this package's own smoke and verify PASS of the last two days).
# The queue stops when the smoke, its log check or the verify does not pass, when the pin itself FAILS or the block reads KILL, and on a new
# driver event or blue screen since the last look (exit 2; night-lib.ps1, Get-EventLook: one look for the night and every queue; -Acknowledge once
# somebody has looked at it). An INVALID or unresolved gain does not stop it: verify flies, the block is listed as open (exit 1).
#   pwsh -NoProfile -File fly-r12l-queue.ps1 -Trial <package> -Commit <sha prefix> [-From rcsmoke|pinblock|verify] [-Only <part,...>] [-MenuStart] [-Background] [-ListOnly] [-Acknowledge]
# -Background: while the pilot works at the PC; only -Only rcsmoke and -Only soak (the others need more memory or judge milliseconds). Both are reports
# (57 % of the frames, DCS never in front): the smoke and the soak in front stay owed for the release, and a foreground part never takes a background
# smoke for its gate. Exit 4: flown in the background and fine, still owed.
# -MenuStart: every part starts DCS without --mission and loads its first mission from the main menu, as a pilot does.
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [ValidateSet('rcsmoke', 'pinblock', 'verify')][string]$From = 'rcsmoke', [string]$Only, [switch]$MenuStart, [switch]$Background, [switch]$ListOnly, [switch]$Acknowledge, [string]$TestEvents = '')   # -TestEvents: test-res1-queue.ps1 only
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
. (Join-Path $Live 'candidate.ps1')
. (Join-Path $Live 'night-lib.ps1')   # Get-BadEvents, Get-EventLook
$cand = Get-Candidate $Trial; $open = @(); $owed = @()
if (-not $cand.payload) { Write-Host "no package at $Trial"; exit 2 }
$Check = Join-Path $Live 'check_pinsafe.py'; $Py = Join-Path $env:LOCALAPPDATA 'Programs\Python\Python312\python.exe'
$Log = Join-Path $Live "session-$(Get-Date -Format 'yyyy-MM-dd')-r12l.log"
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8; Write-Host $m }
function Get-SmokePass([datetime]$Since) { foreach ($b in @($false) + @(if ($Background) { $true })) { $j = Get-Receipt $Live 'rcsmoke' $Since $cand -Background:$b; if ($j -and [string]$j.verdict -match '^SMOKE PASS') { return $j } } }
function Test-SmokeLog([string]$Round) { $c = [string](& $Py -I $Check --run $Round 2>&1 | Select-Object -Last 1); $ok = $LASTEXITCODE -eq 0; L $c; $ok }
$all = @('rcsmoke', 'pinblock', 'verify')
$parts = @($all | Select-Object -Skip ([Array]::IndexOf($all, $From)))
if ($Only) { $want = $Only -split ','; if (@($want | Where-Object { $_ -notin ($all + 'soak') }).Count) { Write-Host "unknown part in '$Only'"; exit 2 }; $parts = @(($all + 'soak') | Where-Object { $_ -in $want }) }
elseif ($ListOnly) { $parts += 'soak' }
$no = @($parts | Where-Object { $Background -and $_ -notin 'rcsmoke', 'soak' }); if ($no.Count) { Write-Host "not in the background: $($no -join ', ') (more memory than is free beside the pilot, or a rule on milliseconds). Use -Only rcsmoke or -Only soak"; exit 2 }
$pre = @('-Trial', $Trial, '-Commit', $Commit) + @(if ($MenuStart) { '-MenuStart' }) + @(if ($Background) { '-Background' }); if ($ListOnly) { $pre += '-PreflightOnly' }
L "=== $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') r12l queue on $Trial ($Commit): $($parts -join ', ')$(if ($MenuStart) { ', from the main menu' })$(if ($ListOnly) { ' (LIST ONLY)' })"
function Stop-OnEvents([string]$When) {   # $true: stop. The look moves on only when nothing is new, so a restart finds the event again.
  $now = Get-Date
  try { $e = @(Get-BadEvents $script:since $TestEvents | Where-Object { $_ }) } catch { L "=== r12l queue STOPPED ${When}: the event log cannot be read ($($_.Exception.Message))"; return $true }
  foreach ($x in $e) { L "    $x" }
  if ($e.Count) { L "=== r12l queue STOPPED ${When}: $($e.Count) new driver event(s) or blue screen(s). Look first, then -Acknowledge and -From"; return $true }
  $x = Get-PowerCut $script:since $TestEvents; if ($x) { L "    $x" }
  Set-EventLook $Live $now; $script:since = $now; $false
}
$script:since = Get-Date
if (-not $ListOnly) {
  if ($Acknowledge) { Set-EventLook $Live $script:since } else { $script:since = Get-EventLook $Live }
  if (Stop-OnEvents 'before the first part') { exit 2 }
}
$two = (Get-Date).Date.AddDays(-1)
if (-not $ListOnly -and $parts[0] -ne 'rcsmoke') {
  $sj = Get-SmokePass $two
  if (-not $sj) { L "=== r12l queue STOPPED: no smoke PASS of this package$(if (-not $Background) { ' flown in front' })"; exit 1 }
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
    'rcsmoke' { @('-File', (Join-Path $Live 'fly-r12f-queue.ps1'), '-Trial', $Trial, '-Commit', $Commit, '-Only', 'rcsmoke', '-Log', $Log) + @(if ($MenuStart) { '-MenuStart' }) + @(if ($Background) { '-Background' }) + @(if ($ListOnly) { '-ListOnly' }) }
    'pinblock' { @('-File', (Join-Path $Live 'fly-r12-pinblock.ps1')) + $pre }
    'verify' { @('-File', (Join-Path $Live 'fly-r12-verify.ps1')) + $pre + @('-FirstStartOnly') }
    'soak' { @('-File', (Join-Path $Live 'fly-r12-soak.ps1')) + $pre + @('-LegWaitSec', '240') }
  }
  & pwsh -NoProfile -NonInteractive @a *>&1 | ForEach-Object { $s = [string]$_; if ($p -ne 'rcsmoke') { $s | Out-File -LiteralPath $Log -Append -Encoding utf8 }; if ($s -match '^(VERDICT|REPORT|FAIL|pre-flight|driver stalls|===)') { Write-Host $s } }
  $rc = $LASTEXITCODE
  L "=== $(Get-Date -Format HH:mm:ss) $p end: exit $rc, $([int]((Get-Date) - $t0).TotalMinutes) min"
  if ($ListOnly) {
    if ($p -eq 'rcsmoke') { $c = [string](& $Py -I $Check --selftest 2>&1 | Select-Object -Last 1); if ($LASTEXITCODE) { $rc = 1 }; L "pre-flight check_pinsafe.py: $c" }
    if ($p -eq 'pinblock') { $c = [string](& $Py -I (Join-Path $Live 'test_readout_pinblock.py') 2>&1 | Select-Object -Last 1); if ($LASTEXITCODE) { $rc = 1 }; L "pre-flight test_readout_pinblock.py: $c" }
    if ($rc) { $open += $p }; continue
  }
  if (Stop-OnEvents "after $p") { exit 2 }
  $item = @{ rcsmoke = 'rcsmoke'; pinblock = 'pinblock'; verify = 'verifyr12'; soak = 'soak' }[$p]
  $j = Get-Receipt $Live $item $t0 $cand -Background:$Background; $v = [string]$j.verdict
  L "=== $p verdict: $(if ($v) { $v } else { 'none' })"
  switch ($p) {
    'rcsmoke' {
      $rep = Test-BackgroundReport $rc $v
      if (($rc -and -not $rep) -or $v -notmatch '^SMOKE PASS') { L "=== r12l queue STOPPED after rcsmoke: '$v' (exit $rc)"; exit 1 }
      if (-not (Test-SmokeLog ([string]$j.round))) { L "=== r12l queue STOPPED: the smoke's log check failed (check_pinsafe.py)"; exit 1 }
      if ($rep) { $owed += $p }
    }
    'pinblock' { if ($v -match '^(FAIL|KILL)') { L "=== r12l queue STOPPED after pinblock: $v"; exit 1 }; if ($rc -or $v -notmatch '^(GO|PASS)' -or $v -match 'LOOK') { $open += $p } }
    'verify' { if ($rc -or $v -notmatch '^PASS') { L "=== r12l queue STOPPED after verify: '$v' (exit $rc)"; exit 1 } }
    'soak' { if (Test-BackgroundReport $rc $v) { $owed += $p } elseif (-not (Test-PartDone 'soak' $rc $v)) { $open += $p } }
  }
}
if ($owed.Count) { L "=== r12l queue: flown in the background, a report only; still owed in front for the release: $($owed -join ', ')" }
if ($open.Count) { L "=== r12l queue: failed or open: $($open -join ', ')" }
L "=== $(Get-Date -Format HH:mm:ss) R12L QUEUE DONE"
exit $(if ($open.Count) { 1 } elseif ($owed.Count) { 4 } else { 0 })
