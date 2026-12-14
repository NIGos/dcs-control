#Requires -Version 7
# fly-backlog-queue.ps1 (2026-12-13, written before any flight; nothing here has flown): the non-blocking Retest-queue backlog
# items that a rig can close without the pilot, on ONE package (-Trial / -Commit, passed to every part; nothing hard-wired to a
# package). Plan, verdict classes and session split: PREP-backlog.md (same folder). Parts, in order:
#   sgv  Q43 split filter F vs OFF, GPU-limited regime (fly-r12-sfiltgpu.ps1 -Arm sgv -Scene census -Rung 1)       ~29 min
#   sgf  Q43 couplings vs filtering C-OFF / F-C (fly-r12-sfiltgpu.ps1 -Arm sgf -Scene census -Rung 1)              ~33 min
#   sgs  Q43 families S-C / T-C, ONLY when sgf's read-out says "sgs OWED" (-Arm sgs -Rung 1)                         ~33 min
#   q10  Q10 split filter net effect, CPU-bound heavy, 12 pairs read alone + Q27 WPR tail (fly-bl-q10.ps1)           ~36 min
#   q7   Q7 vbgate vg_cpu, 10 pairs (fly-bl-q7.ps1 -> run-vbgate-cpu10.ps1)                                         ~37 min
# Pre-registered rung rule (readout_sfiltgpu.py docstring, MEASUREMENTS "GPU-limited regime"): every Q43 arm starts at rung 1;
# a start INVALID ONLY by "not GPU-limited" re-flies that arm once at the next rung (1 -> 2 -> 3), nothing else changes; any
# (2026-12-14: an arm the readout reports as bare INVALID counts as 'not GPU-limited' when the runner's watchdog says so;
# sgf 20261214-0604 skipped its ladder.) Any other verdict (NO DATA, aborted, INVALID for another cause) does not move the rung and the queue goes on.
# Gates: every part needs a verify PASS of the r12 verify written today (verifyr12\last-verifyr12.json, as fly-r12f-queue.ps1;
# -NoVerifyGate skips it for a session started right after fly-r12f-queue.ps1's verify on another day's package: say so in the
# log). Each part holds the quiet lock itself (the rig's go-fgdiag.ps1); between parts DCS is closed by the rig. The fly-r12f
# queue and its parts are called by nobody here and not changed.
# Log: per part start / end / exit, the part's verdict (live\<item>\last-<item>.json written by this part, else its "VERDICT"
# line), and the session's total minutes.
#   pwsh -NoProfile -File fly-backlog-queue.ps1 -Trial <package> -Commit <sha prefix> [-From <part>] [-Only <part,...>]
#        [-NoVerifyGate] [-ListOnly] [-Log <file>]
# -ListOnly: every part's pre-flight only (-PreflightOnly), no gates, nothing flies (sgs included).
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [ValidateSet('sgv', 'sgf', 'sgs', 'q10', 'q7')][string]$From = 'sgv',
  [string]$Only, [ValidateSet(1, 2, 3)][int]$FirstRung = 1, [switch]$NoVerifyGate, [switch]$ListOnly, [string]$Log)
$ErrorActionPreference = 'Continue'
try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch { }   # the parts raise DCS's rig to Normal themselves
$Live = $PSScriptRoot
. (Join-Path $Live 'candidate.ps1')
if (-not $Log) { $Log = Join-Path $Live "session-$(Get-Date -Format 'yyyy-MM-dd')-backlog.log" }
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8; Write-Host $m }
$all = @('sgv', 'sgf', 'sgs', 'q10', 'q7')
$item = @{ sgv = 'sfiltgpu'; sgf = 'sfiltgpu'; sgs = 'sfiltgpu'; q10 = 'sfilt'; q7 = 'vbgate' }
$parts = @($all | Select-Object -Skip ([Math]::Max(0, [Array]::IndexOf($all, $From))))
if ($Only) { $want = $Only -split ','; $bad = @($want | Where-Object { $_ -notin $all }); if ($bad.Count) { Write-Host "unknown part(s): $($bad -join ', ')"; exit 2 }; $parts = @($all | Where-Object { $_ -in $want }) }
if (-not (Test-Path -LiteralPath (Join-Path $Trial 'files\DcsVr.Cli.exe'))) { Write-Host "no package at $Trial (files\DcsVr.Cli.exe)"; exit 2 }
if (-not $ListOnly -and (Get-Process DCS -ErrorAction SilentlyContinue)) { Write-Host 'DCS is running: the backlog queue does not start'; exit 2 }
$cand = Get-Candidate $Trial; $rungs = Join-Path $Live 'sfiltgpu\dead-rungs.jsonl'
function Get-Last([string]$p, [datetime]$since) { Get-Receipt $Live $item[$p] $since $cand }
# Q43: the arm's own verdict in the round's readout-sfiltgpu.json (arms.<arm>.engine / .verdict)
function Get-SgArm($j, [string]$arm) {
  if (-not $j -or -not $j.round) { return '' }
  $rj = Join-Path ([string]$j.round) 'readout-sfiltgpu.json'
  if (-not (Test-Path -LiteralPath $rj)) { return '' }
  try { $r = Get-Content -LiteralPath $rj -Raw | ConvertFrom-Json; $x = $r.arms.$arm; if ($x) { return "$($x.verdict) | $($x.engine)" } } catch { }
  ''
}
function Test-SgsOwed($j) {
  if (-not $j -or -not $j.round) { return $false }
  $md = Join-Path ([string]$j.round) 'readout-sfiltgpu.md'
  (Test-Path -LiteralPath $md) -and [bool](Select-String -LiteralPath $md -SimpleMatch -Quiet -Pattern 'sgs (families) OWED')
}
function Invoke-Part([string]$p, [int]$Rung = 1) {
  $script_ = switch ($p) { { $_ -in 'sgv', 'sgf', 'sgs' } { 'fly-r12-sfiltgpu.ps1' } 'q10' { 'fly-bl-q10.ps1' } 'q7' { 'fly-bl-q7.ps1' } }
  $a = @('-NoProfile', '-File', (Join-Path $Live $script_), '-Trial', $Trial, '-Commit', $Commit)
  if ($p -in 'sgv', 'sgf', 'sgs') { $a += @('-Arm', $p, '-Rung', [string]$Rung, '-Scene', 'census') }
  if ($ListOnly) { $a += '-PreflightOnly' }
  $t0 = Get-Date
  L "=== $(Get-Date -Format HH:mm:ss) part $p$(if ($p -like 'sg*') { " rung $Rung" }) start: pwsh $($a -join ' ')"
  $vline = $null; $noGpu = $false
  & pwsh @a *>&1 | ForEach-Object { $s = [string]$_; if ($s -match '^VERDICT ') { $vline = $s }; if ($s -match '^pre-flight: FAIL') { $vline = $s }; if ($s -match '^REPORT q27wpr') { L "    $s" }; if ($s -match 'watchdog ABORT \(INVALID\): not GPU-limited') { $noGpu = $true }; $s | Out-File -LiteralPath $Log -Append -Encoding utf8 }
  $rc = $LASTEXITCODE
  $j = $(if (-not $ListOnly) { Get-Last $p $t0 })
  $verdict = $(if ($j) { [string]$j.verdict } elseif ($vline) { $vline -replace '^VERDICT [^:]+:\s*', '' } else { 'none' })
  $arm = $(if ($p -like 'sg*' -and $j) { Get-SgArm $j $p } else { '' })
  # 2026-12-14 14:40: the runner's abort is in the round's read-out, not in this script's output (sgf 20261214-1425 stopped at rung 1)
  if ($p -like 'sg*' -and $j -and $j.round) {
    $md = Join-Path ([string]$j.round) 'readout-sfiltgpu.md'
    if ((Test-Path -LiteralPath $md) -and (Select-String -LiteralPath $md -SimpleMatch -Quiet -Pattern 'watchdog ABORT (INVALID): not GPU-limited')) { $noGpu = $true }
  }
  L "=== $(Get-Date -Format HH:mm:ss) part $p end: exit $rc, $([math]::Round(((Get-Date) - $t0).TotalMinutes, 1)) min; verdict: $verdict$(if ($arm) { "; arm $p`: $arm" })"
  [pscustomobject]@{ rc = $rc; verdict = $verdict; arm = $(if ($noGpu -and $arm -match '^INVALID' -and $arm -notmatch 'not GPU-limited') { "$arm (runner: watchdog not GPU-limited)" } else { $arm }); j = $j; min = [int]((Get-Date) - $t0).TotalMinutes }
}
$began = Get-Date; $res = [ordered]@{}; $sgsOwed = $false; $done = @()
L "=== $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') backlog queue on $Trial (commit $Commit): $($parts -join ', ')$(if ($ListOnly) { ' (LIST ONLY)' })$(if ($NoVerifyGate) { ' (verify gate skipped by -NoVerifyGate)' })"
foreach ($p in $parts) {
  if (-not $ListOnly -and -not $NoVerifyGate) {
    $stop = Get-VerifyStop $Live $cand
    if ($stop) { L "=== backlog queue STOPPED before $p`: $stop (or -NoVerifyGate)"; break }
  }
  if (-not $ListOnly -and $p -eq 'sgs' -and -not $sgsOwed) {
    $jf = Get-Last 'sgf' $began
    $sgsOwed = Test-SgsOwed $jf
    if (-not $sgsOwed) { $res['sgs'] = 'not flown (sgf did not say "sgs OWED" in this session)'; L "=== part sgs skipped: not owed by this session's sgf"; if ('sgf' -in $done) { $done += $p }; continue }
  }
  if ($p -like 'sg*' -and -not $ListOnly) {
    $r = $null
    $dead = @(Get-DeadRungs $rungs $p $cand)   # 2026-12-14 (audit B3): rungs this package already flew INVALID "not GPU-limited", whatever the session
    if ($dead.Count) { L "=== $p`: rung(s) $($dead -join ', ') already INVALID by 'not GPU-limited' on this package: not flown again" }
    foreach ($rung in @(1, 2, 3 | Where-Object { $_ -ge $FirstRung -and $_ -notin $dead })) {
      $r = Invoke-Part $p $rung
      $res["$p r$rung"] = "$($r.verdict)$(if ($r.arm) { " [arm: $($r.arm)]" }) (exit $($r.rc), $($r.min) min)"
      if ($r.arm -match '^INVALID' -and $r.arm -match 'not GPU-limited') { Add-DeadRung $rungs $p $rung $cand ([string]$r.j.round); if ($rung -lt 3) { L "=== $p INVALID by 'not GPU-limited' at rung $rung -> the next start of $p flies rung $($rung + 1) (pre-registered ladder)" }; continue }
      break
    }
    if ($r -and $r.arm -and (Test-PartDone $p $r.rc $r.arm)) { $done += $p }
    if (-not $r) { $res[$p] = 'not flown: every rung of the ladder is INVALID on this package'; L "=== $p $($res[$p])" }
    if ($p -eq 'sgf') { $sgsOwed = Test-SgsOwed $r.j; L "=== sgs owed after sgf: $sgsOwed" }
    continue
  }
  $r = Invoke-Part $p 1
  $res[$p] = "$($r.verdict) (exit $($r.rc), $($r.min) min)"
  if ($(if ($ListOnly) { -not $r.rc } else { Test-PartDone $p $r.rc $r.verdict })) { $done += $p }
}
L "=== $(Get-Date -Format HH:mm:ss) backlog queue summary:"
foreach ($k in $res.Keys) { L "    $k`: $($res[$k])" }
$open = @($parts | Where-Object { $_ -notin $done })
if ($open.Count) { L "=== backlog queue: failed or not flown: $($open -join ', ')" }
L "=== $(Get-Date -Format HH:mm:ss) BACKLOG QUEUE DONE ($([int]((Get-Date) - $began).TotalMinutes) min total)"
exit $(if ($open.Count) { 1 } else { 0 })
