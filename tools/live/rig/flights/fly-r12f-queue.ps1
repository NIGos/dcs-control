#Requires -Version 7
# fly-r12f-queue.ps1 (2026-12-13): the 0.7.7 round, one session on ONE package (-Trial / -Commit, passed to every part; nothing
# hard-wired to a package), in the coordinator's order:
#   rcsmoke -> verify -> stock (Q48's second half: stock vs all, readout_stockall.py) -> srvnight (INTERACTIONS F2 + Q48/Q49 kill switch) -> defprofile (the app's default engine-on profile)
#   -> i34mon (GitHub #34 monitor starts) -> q14 (parts 1+2, verify dumps) -> fgkeys (Q50 #68 FG key + Q52 #73 module side)
#   -> q41gain -> govfg (Q35) -> q13 -> q6heavy -> soak (last)
# 2026-12-13 evening (r12f prep): srvnight, defprofile, fgkeys added (readout_r12f.py + live\specs\<item>.json, pre-registered);
# q14 now sets GBufferRecVerifyDump=4 and copies the dump folders. A part whose package is too old for it (srvnight: the SRV trim
# stand-in; fgkeys: no OFXR 0228 / OffParts) fails its own pre-flight and does not fly; the queue goes on to the next part.
# 2026-12-13 late: part 'stock' (fly-r12-stock.ps1, item stockall) added after verify, same gates; its rule = readout_stockall.py
# sha16 fdc48bdef3f34ea9 since 2026-12-14 (checked by its pre-flight).
# Pilot-only checks (Q53 helmet head lock, the panel image of Q50/Q52, joystick button #71, Q51 #65 route) are on the pilot list
# of PREP-r12f-release.md, not in this queue.
# Gates: a smoke FAIL stops the queue; every part after verify needs a verify PASS written TODAY (verifyr12\last-verifyr12.json);
# soak flies only after a smoke PASS in this session (-LegWaitSec 240). Each part holds the quiet lock itself; between parts DCS
# is closed by the rig. Log: per part start / end / exit, the part's verdict (live\<item>\last-<item>.json written by this part,
# else its "VERDICT" line), and the session's total minutes.
#   pwsh -NoProfile -File fly-r12f-queue.ps1 -Trial <package> -Commit <sha prefix> [-From <part>] [-Only <part,...>]
#        [-MenuStart] [-ListOnly] [-Log <file>]
# 2026-12-14 (test audit A5): the smoke and verify verdicts count only for this package (commit and payload hash, candidate.ps1);
# the queue ends 1 and names the parts when a part failed, did not fly or left no verdict.
# -ListOnly: every part's pre-flight only (-PreflightOnly), no gates, nothing flies.
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [ValidateSet('rcsmoke', 'verify', 'stock', 'srvnight', 'defprofile', 'i34mon', 'q14', 'fgkeys', 'q41gain', 'govfg', 'q13', 'q6heavy', 'soak')][string]$From = 'rcsmoke',
  [string]$Only, [switch]$ListOnly, [string]$Log, [switch]$MenuStart, [switch]$Background)   # -Background: rcsmoke and soak only. -MenuStart: rcsmoke, verify and soak load their first mission from DCS's main menu
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
. (Join-Path $Live 'candidate.ps1')
if (-not $Log) { $Log = Join-Path $Live "session-$(Get-Date -Format 'yyyy-MM-dd')-r12f.log" }
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8; Write-Host $m }
$all = @('rcsmoke', 'verify', 'stock', 'srvnight', 'defprofile', 'i34mon', 'q14', 'fgkeys', 'q41gain', 'govfg', 'q13', 'q6heavy', 'soak')
$item = @{ rcsmoke = 'rcsmoke'; verify = 'verifyr12'; stock = 'stockall'; srvnight = 'srvnight'; defprofile = 'defprofile'; fgkeys = 'fgkeys'; i34mon = 'i34mon'; q14 = 'q14'; q41gain = 'q41gain'; govfg = 'govfg'; q13 = 'q13'; q6heavy = 'q6heavy'; soak = 'soak' }
$parts = @($all | Select-Object -Skip ([Math]::Max(0, [Array]::IndexOf($all, $From))))
if ($Only) { $want = $Only -split ','; $bad = @($want | Where-Object { $_ -notin $all }); if ($bad.Count) { Write-Host "unknown part(s): $($bad -join ', ')"; exit 2 }; $parts = @($all | Where-Object { $_ -in $want }) }
if (-not (Test-Path -LiteralPath (Join-Path $Trial 'files\DcsVr.Cli.exe'))) { Write-Host "no package at $Trial (files\DcsVr.Cli.exe)"; exit 2 }
$cand = Get-Candidate $Trial
function Get-Last([string]$p, [datetime]$since) { Get-Receipt $Live $item[$p] $since $cand -Background:$Background }
$began = Get-Date; $smoke = $null; $res = [ordered]@{}; $done = @(); $owed = @()
# 2026-12-14: a queue started after rcsmoke takes today's smoke verdict from last-rcsmoke.json (a run -From verify skipped the soak)
if ($From -ne 'rcsmoke') { $sj = Get-Last 'rcsmoke' (Get-Date).Date; if ($sj) { $smoke = [string]$sj.verdict } }
L "=== $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') r12f queue on $Trial (commit $Commit): $($parts -join ', ')$(if ($ListOnly) { ' (LIST ONLY)' })"
foreach ($p in $parts) {
  if (-not $ListOnly -and $p -notin 'rcsmoke', 'verify') {
    $stop = Get-VerifyStop $Live $cand
    if ($stop) { L "=== r12f queue STOPPED before $p`: $stop"; break }
  }
  if (-not $ListOnly -and $p -eq 'soak' -and $smoke -notmatch '^SMOKE PASS') { L "=== r12f queue: soak NOT flown (no smoke PASS in this session: '$smoke')"; break }
  # 2026-12-13: #68 (FG key) and the module side of #73 (OffParts) are the part fgkeys; the #73 panel image and #65 (own Quad
  # Views route) need the pilot (PREP-r12f-release.md pilot list).
  $a = @('-NoProfile', '-NonInteractive', '-File', (Join-Path $Live "fly-r12-$p.ps1"), '-Trial', $Trial, '-Commit', $Commit)
  if ($p -eq 'soak') { $a += @('-LegWaitSec', '240') }
  if ($MenuStart -and $p -in 'rcsmoke', 'verify', 'soak') { $a += '-MenuStart' }
  if ($Background) { if ($p -notin 'rcsmoke', 'soak') { L "=== r12f queue: $p does not fly in the background"; break }; $a += '-Background' }
  if ($ListOnly) { $a += '-PreflightOnly' }
  $t0 = Get-Date
  L "=== $(Get-Date -Format HH:mm:ss) part $p start: pwsh $($a -join ' ')"
  $vline = $null
  & pwsh @a *>&1 | ForEach-Object { $s = [string]$_; if ($s -match '^VERDICT ') { $vline = $s }; if ($s -match '^pre-flight: FAIL') { $vline = $s }; $s | Out-File -LiteralPath $Log -Append -Encoding utf8 }
  $rc = $LASTEXITCODE
  $j = $(if (-not $ListOnly) { Get-Last $p $t0 })
  $verdict = $(if ($j) { [string]$j.verdict } elseif ($vline) { $vline -replace '^VERDICT [^:]+:\s*', '' } else { 'none' })
  if ($p -in 'rcsmoke', 'verify', 'soak' -and -not $j -and -not $ListOnly) { $verdict = "none (no receipt of this package; $vline)" }
  $res[$p] = "$verdict (exit $rc, $([int]((Get-Date) - $t0).TotalMinutes) min)"
  L "=== $(Get-Date -Format HH:mm:ss) part $p end: exit $rc, $([math]::Round(((Get-Date) - $t0).TotalMinutes, 1)) min; verdict: $verdict"
  if ($ListOnly) { if (-not $rc) { $done += $p }; continue }
  if (Test-PartDone $p $rc $verdict) { $done += $p } elseif (Test-BackgroundReport $rc $verdict) { $owed += $p }
  if ($p -eq 'rcsmoke') { $smoke = $verdict; if ($verdict -notmatch '^SMOKE PASS') { L "=== r12f queue STOPPED after rcsmoke: $verdict"; break } }
  if ($p -eq 'verify' -and $verdict -notmatch '^PASS') { L "=== r12f queue STOPPED after verify: $verdict"; break }
}
L "=== $(Get-Date -Format HH:mm:ss) r12f queue summary:"
foreach ($k in $res.Keys) { L "    $k`: $($res[$k])" }
$open = @($parts | Where-Object { $_ -notin ($done + $owed) })
if ($owed.Count) { L "=== r12f queue: flown in the background, a report only; still owed in front for the release: $($owed -join ', ')" }
if ($open.Count) { L "=== r12f queue: failed or not flown: $($open -join ', ')" }
L "=== $(Get-Date -Format HH:mm:ss) R12F QUEUE DONE ($([int]((Get-Date) - $began).TotalMinutes) min total)"
exit $(if ($open.Count) { 1 } elseif ($owed.Count) { 4 } else { 0 })   # 4: only background reports, the parts stay owed
