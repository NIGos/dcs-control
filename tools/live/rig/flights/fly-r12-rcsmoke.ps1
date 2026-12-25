#Requires -Version 7
# fly-r12-rcsmoke.ps1 (2026-12-11): the r12 release-candidate robustness smoke (coordinator addition C). ONE DCS start on
# qvbench_i23_f16_ap_map.miz (F-16 on autopilot; the mission opens the F10 map at mission time 60-87 s and closes it, every leg),
# the pilot profile (FG on, DLSS 5 on -> Cheeky transport worker written by the app, 3D audio) with the test flags, three legs:
# leg 1, mission restart (rig 'restart' step), leg 2, restart, leg 3; F2 / F1 at the start and at the end; clean close.
# readout_rcsmoke.py (pre-registered in its docstring): SMOKE PASS only when every required row holds. Closes "A1 worker across
# starts" (worker evaluations in every leg, failures 0). ~9 min of flight + the start.
#   pwsh -NoProfile -File fly-r12-rcsmoke.ps1 [-Trial <package>] [-MenuStart] [-Background] [-PreflightOnly] [-DryRun] [-Force]
# -MenuStart (2026-12-16): DCS starts as a pilot starts it, leg 1 is loaded from the main menu (the rig's menuStart).
param([string]$Trial = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r12',
  [string]$Commit = '', [switch]$MenuStart, [switch]$Background, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
# 2026-12-13: -Commit <sha prefix> = the package's release-manifest commit (cand-r12e and later), as fly-r12-stock.ps1.
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$BackgroundNeed = @{ privateMb = 29400; gpuMb = 18400 }   # -Background (2026-12-16): the rule judges lines, legs and the exit, not milliseconds; the most seen: 29,326 and 18,386 MB
if ($Commit) { $R12Commit = $Commit }
$Item = 'rcsmoke'
$Mission = Join-Path $Main 'artifacts\release-matrix\missions\qvbench_i23_f16_ap_map.miz'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = '@@LIVE@@\readout_rcsmoke.py'

# The mission's F10 map visit (mission time 60-87 s, ~FLY+57..84 s) writes no perf line: the rig's frozen rule (3 x
# PerfIntervalSec) would abort the arm (20261211-0224, INVALID). Around each visit [Log] PerfIntervalSec goes to 20 (limit 60 s; the
# rig follows a live change) and back to 2 after it.
function Slow { KeyStep 'Log' @{ PerfIntervalSec = '20' } }
function Fast { KeyStep 'Log' @{ PerfIntervalSec = '2' } }
$st = @(Lead) + @(Mark 'leg 1' 0) + @(Slow) + @(Step 'wait' @{ seconds = 20 }) + @(Step 'watchdog' @{ item = $Item; reader = $Reader }) + @(Step 'wait' @{ seconds = 45 }) + @(Fast) + @(Step 'wait' @{ seconds = 40 })
$st += Step 'restart' @{ label = 'r1'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
$st += @(Slow) + @(Mark 'leg 2' 90) + @(Fast) + @(Step 'wait' @{ seconds = 30 })
$st += Step 'restart' @{ label = 'r2'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
$st += @(Slow) + @(Mark 'leg 3' 90) + @(Fast) + @(Step 'wait' @{ seconds = 20 })
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2 end' }; $st += Step 'wait' @{ seconds = 10 }
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1 end' }; $st += Step 'wait' @{ seconds = 10 }
$st += Step 'mark' @{ label = 'end' }
# 2026-12-13 (before the cand-r12e re-fly): the pilot's live profile no longer has DLSS 5, so the copy flies with
# neuralRendering on: the scenario as registered (DLSS 5 -> Cheeky transport worker). The pilot's own profile is untouched.
$arm = New-Arm 'rcs' $Mission $st @{ neuralRendering = $true } 180     # + 2 mission loads
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' } }
$s = New-Scenario $Item 'rcsmoke (r12 RC robustness): pilot profile (FG on, DLSS 5 + transport worker, 3D audio), F-16 AP map mission, 2 mission restarts, the mission''s F10 map visit in every leg, F2/F1, clean exit. readout_rcsmoke.py: flying, legs, perf, worker in every leg, no refusal, no fault, exit.' `
  'Performance numbers; image quality.' @($arm) $pre @('1 DCS start, 2 mission restarts (VRAM grows per load, at most 3 per flight)', 'pilot profile copy (freeVram off, lowerMonitor off)', 'DCS kept in front; the pilot profile re-applied after')

$s | Add-Member -NotePropertyName listModules -NotePropertyValue $true -Force   # 2026-12-16: which programs put a DLL of theirs into DCS (GPU Tweak III's overlay); a report beside the verdict

Write-Host "== pre-flight $Item (trial $Trial)"
Test-Machine $soft
$t = Test-Trial $Trial @('rig autostart')
Test-Tools @{ "mission $(Split-Path $Mission -Leaf)" = $Mission; 'rig ext rig_orbit.lua' = (Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua'); 'rig dcs-modules.ps1' = (Join-Path $FgDiag 'tools\dcs-modules.ps1') } @('readout_rcsmoke.py', 'readout_verify2933.py') @('restart')
$okExt = Select-String -LiteralPath (Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua') -SimpleMatch "c.restart == '1'" -Quiet
Row 'rig ext has restart=1' $(if ($okExt) { 'OK' } else { 'WARN' }) 'else the rig sends once=iCommandMissionRestart'
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live 'readout_rcsmoke.py'), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun
exit $rc
