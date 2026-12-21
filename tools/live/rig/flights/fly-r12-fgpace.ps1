#Requires -Version 7
# fly-r12-fgpace.ps1 (2026-12-21, written before any flight): two OFXR questions in ONE start, F-16C on autopilot, the pilot's profile (Auto, foveated, DLSS 5) with the
# Smoothness buffer on, read by readout_fgpace.py (its header has the pass lines; everything is cut out by the layer's own records of the key writes).
#   pacing   fixed 3X (triple_frame_gen=1, adaptive_frame_gen=0, live), 10 min with triple_depth_keep=0, mission restart, 10 min with 1; the last 3 min of each count
#   stutter  Auto again, mission restart, 15 min with cold_busy_wait_us and prime_busy_wait_us at 10000, mission restart, 15 min with both at 0
# One start serves both: every key is live, the scene holds 90 frames a second by itself (so 30 at 3X), a mission restart starts the layer's pacing over (scene change), and
# triple_depth_keep is back at 0 before the second question. pacing flies first, so an early end costs the second question only. -Part flies one alone.
# A round has at most 3 mission restarts (the rig's limit): the two together need exactly 3.
#   pwsh -NoProfile -File fly-r12-fgpace.ps1 -Trial <package> -Commit <sha prefix> [-Part both|pacing|stutter] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [ValidateSet('both', 'pacing', 'stutter')][string]$Part = 'both',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'fgpace'
$Mission = Join-Path $Live 'missions\qvbench_i23_f16_ap_nomap.miz'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_fgpace.py'
function Ofxr($Set) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = $Set } }
function Again([string]$L) { Step 'restart' @{ label = $L; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 } }

$st = @(Lead) + @(StartCheck 'rampfg')
if ($Part -ne 'stutter') {
  $st += Step 'mark' @{ label = 'pacing 0' }
  $st += Ofxr ([ordered]@{ triple_depth_keep = '0'; triple_frame_gen = '1'; adaptive_frame_gen = '0' })
  if ($Part -eq 'pacing') { $st += Step 'wait' @{ seconds = 60 }; $st += Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_fgpace.py' }; $st += Step 'wait' @{ seconds = 540 } } else { $st += Step 'wait' @{ seconds = 600 } }
  $st += Ofxr ([ordered]@{ triple_depth_keep = '1' })            # its record ends the part at 0; the restart behind it is the scene reload
  $st += Mark 'keep 1' 3
  $st += Again 'pacing 1'
  $st += Mark 'pacing 1' 600
  $st += Ofxr ([ordered]@{ triple_depth_keep = '0'; triple_frame_gen = '0'; adaptive_frame_gen = '1' })
  $st += Mark 'auto again' 3
}
if ($Part -ne 'pacing') {
  if ($Part -eq 'both') { $st += Again 'stutter 1' }
  $st += Mark 'stutter 1' 20
  $st += Ofxr ([ordered]@{ cold_busy_wait_us = '10000'; prime_busy_wait_us = '10000' })
  $st += Step 'wait' @{ seconds = 900 }
  $st += Ofxr ([ordered]@{ cold_busy_wait_us = '0'; prime_busy_wait_us = '0' })
  $st += Step 'wait' @{ seconds = 3 }                             # the layer looks at the file about once a second
  $st += Again 'stutter 2'
  $st += Mark 'stutter 2' 920
  $st += Ofxr ([ordered]@{ cold_busy_wait_us = '1' })             # one microsecond: only its record, the end mark of the last leg
  $st += Step 'wait' @{ seconds = 3 }
  $st += Ofxr ([ordered]@{ cold_busy_wait_us = '0' })
}
$st += Step 'mark' @{ label = 'end' }
$arm = New-Arm 'f16' $Mission $st @{ frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; frameGenDeepPipeline = $true; frameGenPipelinedDeepHold = $true; neuralRendering = $true; diagnosticRecorder = $true; diagnosticFrameRecords = $true } 30
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' } }
$n = @($st | Where-Object { $_.do -eq 'restart' }).Count
$s = New-Scenario $Item "fgpace ($Part): OFXR 0257 triple_depth_keep 0 / 1 at fixed 3X; 0256 cold_busy_wait_us and prime_busy_wait_us 10000 / 0 under Auto (readout_fgpace.py, from the OFXR flight log)." `
  'How it looks; other scenes; a PC whose GPU is the limit.' @($arm) $pre @("1 DCS start, F-16C on autopilot, $n mission restart(s)", 'the flown copy''s ofxr_bridge.ini written live: the mode, triple_depth_keep, cold_busy_wait_us, prime_busy_wait_us') 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit, part $Part)"
Test-Machine $soft
$t = Test-Trial $Trial @('rig autostart')
$dll = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter 'XR_APILAYER_XRFrameBridge*.dll' -ErrorAction SilentlyContinue | ForEach-Object { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)) })
$keys = @(if ($Part -ne 'stutter') { 'triple_depth_keep' }; if ($Part -ne 'pacing') { 'cold_busy_wait_us'; 'prime_busy_wait_us' })
foreach ($k in $keys) {
  $w = (@($k.ToCharArray()) -join "`0") + "`0"; $has = @($dll | Where-Object { $_.Contains($w, [StringComparison]::Ordinal) }).Count
  Row "OFXR knows $k" $(if ($has) { 'OK' } else { 'FAIL' }) $(if ($has) { "$has DLL(s)" } else { "PACKAGE TOO OLD: not in its $($dll.Count) OFXR DLL(s)" })
}
Test-Tools @{ "mission $(Split-Path $Mission -Leaf)" = $Mission } @('readout_fgpace.py', 'readout_fgoffset.py', 'start_check.py') @('startcheck', 'copyini', 'restart')
Row 'mission restarts' $(if ($n -le 3) { 'OK' } else { 'FAIL' }) "$n (3 at most)"
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
