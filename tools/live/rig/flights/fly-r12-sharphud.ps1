#Requires -Version 7
# fly-r12-sharphud.ps1 (2026-12-11): coordinator addition D, Sharp HUD (FrameGenHudSymbology) on DCS 2.9.33, F-16 (the
# tools\rig\scenarios\hud.json intent, on the fg-diag rig and trial-r12): ONE start on qvbench_i23_f16_ap_map.miz (F-16 on
# autopilot; its own F10 map visit at mission time 60-87 s, the windows avoid it), the pilot profile + Sharp HUD, HoldPose (head
# forward: HUD in view), windows 'hud a' (25 s before the map), 'hud b' / 'hud c' (60 s each after it), 1 OpenXR capture between.
# readout_rcextra.py --item sharphud (pre-registered in its docstring): SMOKE PASS / FAIL. ~5 min of flight + the start.
#   pwsh -NoProfile -File fly-r12-sharphud.ps1 [-Trial <package>] [-PreflightOnly] [-DryRun] [-Force]
param([string]$Trial = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r12',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$Item = 'sharphud'
$Mission = Join-Path $Live 'missions\qvbench_i23_f16_ap_nomap.miz'   # no F10 map visit (the rig's frozen rule, rcsmoke 0224 / 0231)
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = '@@LIVE@@\readout_rcextra.py'

function F1 { Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1 again' } }
# the mission's F10 map visit writes no perf line: [Log] PerfIntervalSec 20 around it (the rig's frozen rule, 20261211-0224)
$st = @(Lead) + @(Mark 'hud a' 30) + @(Step 'wait' @{ seconds = 37 }) + @(F1) + @(Step 'wait' @{ seconds = 5 })
$st += Step 'watchdog' @{ item = $Item; reader = $Reader }
$st += Mark 'hud b' 60
$st += Step 'capture' @{ budget_mb = 800; frames = 8; tag = 'shud_1' }; $st += Step 'wait' @{ seconds = 10 }
$st += @(F1) + @(Mark 'hud c' 60)
$st += Step 'mark' @{ label = 'end' }
$arm = New-Arm 'shud' $Mission $st @{ frameGenHudSymbology = $true } 30
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' } }
$s = New-Scenario $Item 'sharphud (D): Sharp HUD on DCS 2.9.33, F-16 AP mission, pilot FG + DLSS 5, HoldPose; readout_rcextra.py --item sharphud: render point hooked, views present > 0, OFXR hud_symbology=1, no symbology fault, perf, no refusal, no fault, exit.' `
  'Legibility at the eye; HUD smear numbers (no smear analysis in this smoke).' @($arm) $pre @('1 DCS start, F-16 AP mission (its own F10 map visit)', 'Sharp HUD on in the profile copy (freeVram off, lowerMonitor off)', '1 OpenXR capture (pacing void for ~1 s)')

Write-Host "== pre-flight $Item (trial $Trial)"
Test-Machine $soft
$t = Test-Trial $Trial @('symbology: record render point hooked')
Test-Tools @{ "mission $(Split-Path $Mission -Leaf)" = $Mission; 'rig ext rig_orbit.lua' = (Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua') } @('readout_rcextra.py', 'readout_rcsmoke.py', 'readout_verify2933.py') @('capture')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live 'readout_rcextra.py'), '--item', $Item, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun
exit $rc
