#Requires -Version 7
# fly-r12-night.ps1 (2026-12-11): coordinator addition E, the night / low-light release-candidate start: ONE start on the
# Kola F-14B night copy (motion-study\fg-diag\missions\qvbench_v8_kolanight2.miz: the pilot's Night Intercept, moonlight), the pilot
# profile (FG on, DLSS 5 + transport worker, DLSS improvements with EdgeRepair, auto exposure as the pilot set it), HoldPose;
# windows 'night 1' / 'night 2' (90 s, F1), 'night ext' (45 s, F2), 'night 3' (60 s, F1). readout_rcextra.py --item nightrc
# (pre-registered in its docstring): SMOKE PASS / FAIL. ~6 min of flight + the start (~12 min).
#   pwsh -NoProfile -File fly-r12-night.ps1 [-Trial <package>] [-PreflightOnly] [-DryRun] [-Force]
param([string]$Trial = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r12',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$Item = 'nightrc'
$Mission = Join-Path $Main 'artifacts\motion-study\fg-diag\missions\qvbench_v8_kolanight2.miz'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = '@@LIVE@@\readout_rcextra.py'

$st = @(Lead) + @(Mark 'night 1' 90)
$st += Step 'watchdog' @{ item = $Item; reader = $Reader }
$st += Mark 'night 2' 90
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2 ext' }; $st += Mark 'night ext' 45
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1 back' }; $st += Step 'wait' @{ seconds = 5 }
$st += Mark 'night 3' 60
$st += Step 'mark' @{ label = 'end' }
$arm = New-Arm 'night' $Mission $st @{} 30
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' }; DLSS = [ordered]@{ Instrument = '1' } }   # [DLSS] Instrument=1: the 30-s "dlss repair: applied" line repair_ran reads is written only with it (20261211-0529 INVALID: instrument off)
$s = New-Scenario $Item 'nightrc (E): night / low-light RC start, Kola F-14B night copy, pilot profile (FG, DLSS 5 + worker, DLSS improvements); readout_rcextra.py --item nightrc: repair running and applied, worker, perf, no refusal, no fault, exit; REPORT gate, auto exposure, night colour.' `
  'Image quality at the eye; the low-light trail itself (no image analysis in this smoke).' @($arm) $pre @('1 DCS start, Kola night mission', 'pilot profile copy (freeVram off, lowerMonitor off)')

Write-Host "== pre-flight $Item (trial $Trial)"
Test-Machine $soft
$t = Test-Trial $Trial @('dlss repair: parts running')
Test-Tools @{ "mission $(Split-Path $Mission -Leaf)" = $Mission; 'rig ext rig_orbit.lua' = (Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua') } @('readout_rcextra.py', 'readout_rcsmoke.py', 'readout_verify2933.py') @('orbit')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live 'readout_rcextra.py'), '--item', $Item, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun
exit $rc
