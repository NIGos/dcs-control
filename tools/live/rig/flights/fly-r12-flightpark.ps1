#Requires -Version 7
# fly-r12-flightpark.ps1 (2026-12-23, before any flight): [D3D] EmptyItemSkipFlight 0 against 1 where 1 could lose: parked, and at 8 and 16 m/s; and does the out-of-view part come back after fast flight (1 only). EmptyItemSkip=1 and EmptyItemSkipView=1 in both.
# Up to 72badb45 the out-of-view part worked with Flight=1 only to about 7 m/s; the 0.8 package behind it keeps it to about 20 m/s and renews a fast list once the aircraft is slow: this flies on that one only.
# All parked figures were flown with Flight=0. One start, FG off, governor off, users' defaults.
#   Scene: F-4E parked in heavy Germany (round 20261222-0352, where View gave -0.53 ms; 53 fps there, limited by the CPU, the headset has 90).
#   Slow: the same scene; the rig's camera (F11) goes round the parked aircraft, 800 m away and 84 m above it, as a slow low helicopter would (rig_orbit.lua, mode setpos): the lever knows the camera only.
#   Each change of the value goes through EmptyItemSkip 0 -> 1: the engine keeps the old list when Flight alone changes, so that would compare nothing. 65 s for the new list and its check.
#   parked   4 blocks 0 11 0 of 32 s;  slow: 4 stretches 1 0 0 1, each with a list of its own made while the camera stands, then 8 m/s (20 s to settle, 32 s) and 16 m/s (12 s, 32 s), the same arc every time
#   stop     behind the last stretch (1): 35 s at 100 m/s round a wider circle, then the camera stands for 25 s: the out-of-view part must be back within 15 s, by the log
#   The engine's split is on all the time (32 frames with items left out, 32 of DCS's) and decides, minus watch and checks; the loop is a guard only against something grossly worse. The rule: readout_flightpark.py.
#   2026-12-23, behind round 20261223-0322 (INVALID, no list: SkipHiddenWater=3 wrote DCS's uploads again and the guard of EmptyItemSkip ended): it flies on the package with the fix, SkipHiddenWater=3 in all
#   of the above, as users have it. Gate before the first block: a list within 60 s of the cockpit and no log line "past DCS's buffer classes", else the start ends. At the very end
#   water    F1 parked, value 1, a fresh list; SkipHiddenWater 0 3 3 0, 32 s each: loop and the engine's own lines, reported. In the whole start the water skip's upload line must say 0 not kept, 0 put back old.
#   -Places: a place that stays OPEN is flown again alone.
#   pwsh -NoProfile -File fly-r12-flightpark.ps1 -Trial <package> -Commit <sha prefix> [-Places parked,v8,v16,stop,water] [-PreflightOnly] [-DryRun]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [ValidatePattern('^(parked|v8|v16|stop|water)(,(parked|v8|v16|stop|water))*$')][string]$Places = 'parked,v8,v16,stop,water', [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$Fly = $Places -split ','; $Looks = 2; $R12Commit = $Commit; $Item = 'flightpark'; $Reader = 'readout_flightpark.py'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Ext = Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua'
$Dist = 800; $El = 6; $Warm = 65; $Word = @{ '0' = 'off'; '1' = 'on' }
function Fresh([string]$V) { @(KeyStep 'D3D' @{ EmptyItemSkip = '0' }) + @(Step 'wait' @{ seconds = 6 }) + @(KeyStep 'D3D' @{ EmptyItemSkip = '1'; EmptyItemSkipFlight = $V }) }
function Rate([double]$Mps) { $Mps / ($Dist * [Math]::Cos($El * [Math]::PI / 180)) * 180 / [Math]::PI }   # degrees a second round the aircraft
function Go([double]$Mps, [double]$Az, [switch]$View) {   # 0 m/s: it stands
  $c = [ordered]@{}; if ($View) { $c.view = 'free' }; $c.mode = 'setpos'; $c.az0 = [Math]::Round($Az, 3); $c.rate = [Math]::Round((Rate $Mps), 4); $c.el = $El; $c.dist = $Dist
  Step 'orbit' @{ cmd = $c; label = "$Mps m/s" }
}
$st = @(Lead) + @(Mark 'settle' 50) + @(Step 'mark' @{ label = 'gate' }) + @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" }); $k = 0; $slowArc = 0; $look = { $script:st += Step 'mark' @{ label = 'look' }; $script:st += Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" } }; $looked = $false
if ('parked' -in $Fly) {
  foreach ($run in '0', '11', '0') {   # the lever is on with 0 since DCS started: its first list was made and checked in the lead
    $v = $run.Substring(0, 1); if ($k) { $st += @(Step 'mark' @{ label = 'fp warm' }) + @(Fresh $v) + @(Step 'wait' @{ seconds = $Warm }) }
    foreach ($x in $run.ToCharArray()) { $k++; $st += @(Mark "fp $k $($Word[$v])" 32) }
    if ($k -eq 3) { . $look; $looked = $true }   # both values have run
  }
}
$speeds = @(foreach ($m in 8, 16) { if ("v$m" -in $Fly) { $m } }); $k = 0; $first = $true
foreach ($v in @(if ($speeds.Count) { '1', '0', '0', '1' } elseif ('stop' -in $Fly) { '1' })) {
  $k++; $az = 0.0; $st += Step 'mark' @{ label = 'slow warm' }; $st += Go 0 $az -View:$first; $first = $false; $st += @(Fresh $v) + @(Step 'wait' @{ seconds = $Warm })   # the first list and its check while the camera stands, as before a taxi
  foreach ($m in $speeds) { $settle = $(if ($m -eq 8) { 20 } else { 12 }); $st += Go $m $az; $st += @(Mark 'slow settle' $settle) + @(Mark "v$m $k $($Word[$v])" 32); $az += (Rate $m) * ($settle + 32) }
  $slowArc = $az; if ($k -eq 2 -and -not $looked) { . $look; $looked = $true }
}
if ('stop' -in $Fly) { $Dist = 1800; $st += Go 100 0; $st += @(Mark 'fast' 35) + @(Step 'mark' @{ label = 'stop' }) + @(Go 0 ((Rate 100) * 35)) + @(Mark 'stand' 25 | Select-Object -Last 1) + @(Step 'mark' @{ label = 'stop over' }) }
if ('water' -in $Fly) {
  $st += @(Step 'mark' @{ label = 'water warm' }) + @(Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }) + @(Fresh '1') + @(Step 'wait' @{ seconds = $Warm })
  $n = 0; $st += KeyStep 'Water' @{ SkipHiddenWater = '0' }
  foreach ($w in '0', '3', '3', '0') { $n++; if ($n -in 2, 4) { $st += KeyStep 'Water' @{ SkipHiddenWater = $w } }; $st += Mark "water $n $(if ($w -eq '3') { 'on' } else { 'off' })" 32 }
}
$st += @(Mark 'end' 5)
$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false; colorMode = 'Off' }
foreach ($n in 'engineCpuOptInflate', 'engineCpuOptTerrain', 'engineCpuOptGroundRoutes', 'engineCpuOptLowPowerPacer', 'cpuBoost', 'gazeDof', 'gVision', 'binauralAudio', 'depthBoost', 'farDepth', 'peripheryStability', 'dlssImprovements') { $prof[$n] = $false }
$arm = New-Arm 'fp' $Heavy $st $prof 60
$arm | Add-Member -NotePropertyName simHead -NotePropertyValue 'mode=fixed;x=0;y=0' -Force; $arm | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' }; Governor = [ordered]@{ Enabled = '0' }; Water = [ordered]@{ SkipHiddenWater = '3' }
  D3D = [ordered]@{ EmptyItemSkip = '1'; EmptyItemSkipView = '1'; EmptyItemSkipFlight = '0'; EmptyItemSkipLogSec = '5'; SmallExactLogSec = '2' }; RtMeasure = [ordered]@{ EmptyItemSkipSplit = '1' } }
$s = New-Scenario $Item 'EmptyItemSkipFlight 1 minus 0, EmptyItemSkip and its view part on: the engine''s own split minus watch and checks, the loop as a guard, parked and at 8 and 16 m/s, and the out-of-view part after a stop (readout_flightpark.py).' 'The picture; frame generation; an aircraft that taxies itself (the camera moves, not the aircraft); speeds above 16 m/s; what the worker threads take.' @($arm) $pre @('1 DCS start', 'keys rewritten live in the developer ini', 'FG off, DLSS 5 off', 'the rig moves the outside camera') 'normal'
foreach ($n in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $n -NotePropertyValue $prof[$n] -Force }
Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('empty items lever: on, move=%.0f m flight=%d ahead=', 'split frames=%llu')
$new = (Test-Path -LiteralPath $t.Payload) -and [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)).Contains('put back old', [StringComparison]::Ordinal)
Row 'the package has the upload fix' $(if ($new) { 'OK' } else { $soft }) 'its water skip counts uploads kept, not kept, put back old (an older one is good for a dry look only)'
Row 'the rig can move the camera' $(if ((Test-Path -LiteralPath $Ext) -and (Select-String -LiteralPath $Ext -SimpleMatch "st.mode == 'setpos'" -Quiet)) { 'OK' } else { 'FAIL' }) $Ext
Row 'the slow arcs do not close' $(if ($slowArc -lt 350) { 'OK' } else { 'FAIL' }) "$([Math]::Round($slowArc)) degrees a stretch, 800 m from the aircraft"
Test-Tools @{ 'heavy mission' = $Heavy } @($Reader) @('engineini', 'orbit')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@') 'readout-flightpark.json' -DryRun:$DryRun)
