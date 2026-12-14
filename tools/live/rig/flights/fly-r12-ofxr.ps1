#Requires -Version 7
# fly-r12-ofxr.ps1 (2026-12-11): OFXR 0219 free cadence on trial-r12 (r12/integ bc02bccf contains b41177f7, patch 0219).
#   phase 1  the 3-minute engage check: arm B alone (free_cadence=1, free_cadence_slots=1) on the a2slots v2 scene
#            (block3\a2slots_v2.json: census_germany_low, F1, simulated head), 3 x 50 s windows; readout_a2engage.py
#            (pre-registered: GO / LOCKED / NOT RESOLVED / NO DATA). ~9 min with the start.
#   phase 2  only on GO: the pre-registered A/B vs today's adaptive 2X: a2slots C B B C (run-block3.ps1 -Only a2slots, the v2 scene
#            swapped in as fly-r10-a2c.ps1 did, restored in finally), read by readout_block3.py under a2c + a2d (DCSC_A2D=1;
#            a2d pre-registered 2026-12-11 02:00 in its docstring). ~50 min.
#   pwsh -NoProfile -File fly-r12-ofxr.ps1 [-PreflightOnly] [-DryRun] [-EngageOnly] [-SkipEngage]
param([string]$Trial = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r12',
  [string]$ScoutRun = 'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs\20261210-1003',
  [string]$Commit = '', [switch]$PreflightOnly, [switch]$DryRun, [switch]$EngageOnly, [switch]$SkipEngage, [switch]$Force)
# 2026-12-11 night: -Commit <sha prefix> (optional) = the package's release-manifest commit (cand-r12d and later), as fly-r12-soak.ps1; default unchanged.
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
if ($Commit) { $R12Commit = $Commit }
$Item = 'a2engage'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$v2 = Join-Path $Live 'block3\a2slots_v2.json'
$s = Get-Content -LiteralPath $v2 -Raw | ConvertFrom-Json
$b = @($s.arms | Where-Object name -eq 'a2_b1')[0]
$st = @(); $win = 0
foreach ($x in $b.schedule) {
  if ($x.do -eq 'mark' -and $x.label -eq 'hold') { break }
  if ($x.do -eq 'mark' -and $x.label -match '^win (\d+) a2 b$') { $win = [int]$Matches[1]; if ($win -gt 3) { break } }
  $st += $x
  if ($x.do -eq 'mark' -and $x.label -eq 'win 1 a2 b') { $st += Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_a2engage.py' } }
}
$st += Step 'mark' @{ label = 'end' }
$w = Stamp-At $st
$b.name = 'a2e_b'; $b.schedule = @($st); $b.seconds = [int](15 + $w + 5); $b.estSeconds = [int](5 + 15 + $w + 20)
$s.name = $Item; $s.arms = @($b); $s.flyOrder = @('a2e_b'); $s.seconds = $b.seconds
$s.measures = 'a2engage: OFXR 0219 free cadence engage check, arm B alone 3 x 50 s on the a2slots v2 scene (readout_a2engage.py, pre-registered).'
$s.keepDcsFront = $true
Write-Host "== pre-flight $Item (trial $Trial)"
Test-Machine $soft
$t = Test-Trial $Trial @()
Test-Tools @{ 'a2slots v2 scene' = $v2; 'scene mission' = [string]$s.mission; 'scout round' = $ScoutRun; 'run-block3.ps1' = (Join-Path $Live 'run-block3.ps1'); 'run-block1.ps1' = (Join-Path $Live 'run-block1.ps1') } @('readout_a2engage.py', 'readout_block3.py', 'readout_block2.py') @('simhead')
$ofxrKeys = $b.ofxr
Row 'B keys' $(if ([string]$ofxrKeys.free_cadence -eq '1' -and [string]$ofxrKeys.free_cadence_slots -eq '1') { 'OK' } else { 'FAIL' }) ($ofxrKeys | ConvertTo-Json -Compress)
$anc = & git -C $R12Repo merge-base --is-ancestor b41177f7 $R12Commit 2>$null; Row '0219 in the build' $(if ($LASTEXITCODE -eq 0) { 'OK' } else { 'FAIL' }) "b41177f7 ancestor of $R12Commit"
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
$b3a = @('-NoProfile', '-File', (Join-Path $Live 'run-block3.ps1'), '-Trial', $Trial, '-Repo', $R12Repo, '-Only', 'a2slots', '-ScoutRun', $ScoutRun)
if ($PreflightOnly) {
  & pwsh @($b3a + '-PreflightOnly') | Out-Host     # the A/B's own pre-flight on the CURRENT a2slots.json (the swap happens at flight time)
  exit $(if ($script:fails) { 2 } else { 0 })
}
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
if (-not $SkipEngage) {
  $flyAt = (Get-Date).AddSeconds(-2)
  $rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live 'readout_a2engage.py'), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun
  $last = Join-Path $Live "$Item\last-$Item.json"
  $v = $(if (Test-Path -LiteralPath $last) { $lr = Get-Content -LiteralPath $last -Raw | ConvertFrom-Json; if ([datetime]$lr.at -ge $flyAt) { [string]$lr.verdict } })   # this flight's receipt only
  if ($DryRun) { Write-Host "dry run: engage exit $rc"; exit $rc }
  if ($v -notmatch '^GO') { Write-Host "engage: $v -> the A/B is not flown"; exit $(if ($rc) { $rc } else { 2 }) }
  if ($EngageOnly) { exit 0 }
}
# phase 2: the v2 scene in, a2slots alone, a2c + a2d
$cur = Join-Path $Live 'block3\a2slots.json'; $bak = Join-Path $Live 'block3.bak-r12ofxr'
New-Item -ItemType Directory -Force $bak | Out-Null
Copy-Item -LiteralPath $cur -Destination (Join-Path $bak 'a2slots.json') -Force
$env:DCSC_A2D = '1'
try {
  Copy-Item -LiteralPath $v2 -Destination $cur -Force
  & pwsh $b3a | Out-Host
  $rc = $LASTEXITCODE
} finally {
  Copy-Item -LiteralPath (Join-Path $bak 'a2slots.json') -Destination $cur -Force
  Remove-Item Env:DCSC_A2D -ErrorAction SilentlyContinue
  Write-Host "a2slots.json restored: $((Sha $cur).Substring(0, 12)) (backup $((Sha (Join-Path $bak 'a2slots.json')).Substring(0, 12)))"
}
exit $rc
