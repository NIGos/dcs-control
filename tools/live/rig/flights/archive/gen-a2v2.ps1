#Requires -Version 7
# gen-a2v2.ps1 (2026-12-10): the a2 v2 scene. Writes block3\a2scout_v2.json and block3\a2slots_v2.json from block3\a2scout.json
# and block3\a2slots.json (read only; every key, profile override, ini value, arm, OFXR key and flyOrder is kept). Only the
# schedules, "seconds", "measures" and "sideEffects" change. JSON only; starts nothing; no DCS. fly-r10-a2b.ps1 flies them.
#   pwsh -NoProfile -File gen-a2v2.ps1
# Why (offline mining of every fg-diag arm, 2026-12-10, adaptive_throughput result=6 per second, judged = the controller's
# p90 of max(CPU, GPU); 2 -> 3 above 0.95 x 22.2 = 21.1 ms or on missed slots, 3 -> 2 at or below 0.85 x 22.2 = 18.9 ms):
#   - 20261209-1228 / 20261210-0700 (low flight, head fixed): F1 cockpit judged 17-20 ms (mixed for ~30 s), but the mission
#     switches DCS to an external view at ~FLY+85 s (F1 to 80 s, then F2) and there judged is 15-17 ms: windows 1-3 sat in
#     that view at 2X (0700: 2X 0.98). fdref 20261210-0631 (same mission, F1 re-asserted at +92 / +105 / +172): 18-19 ms in
#     the cockpit, 3X 1-9 %: the cockpit sits just under the 18.9 ms floor with the head still.
#   - 20261209-1717 (ramp, head forward / 35 deg up, 10 s dwell): forward 25-26 ms, up 21-23 ms: never under 18.9: 3X 1.00.
#   - the only head program flown on a 2X-baseline cockpit scene, lowlight3 20261206-2340 block 2 (cockpit 0,-30 <-> sky 0,25,
#     500 ms moves, 4 s dwell, poses 16 / 18 ms): every move gives a 1-3 s spike (late slots, judged 20-26 ms) and a 3X episode;
#     150 s pooled 2X 0.51 / 3X 0.49 of the frames (50 s thirds 0.14 / 0.56 / 0.86 3X: the controller's run doubling on
#     flaps lengthens the episodes).
# So v2 = the same low flight, F1 cockpit held (F1 re-asserted at FLY ~+90 and ~+103 as fdref, and before every window mark,
# inside the 6 s settle the readers drop), and lowlight3's head program from FLY ~+103 (5 s before window 1, as lowlight3's
# 150 s were measured from the sweep's start) to the end of the last window. Why that start: under balanced preference a 3X
# entered on missed slots within flap_window (5 s) of leaving 3 doubles min_run_three (10 -> 640 frames, latency_control.cpp
# CadenceController), so with a move every 4.5 s the 3X episodes grow with the sweep's age (lowlight3 thirds 0.14 / 0.56 / 0.86);
# started 68 s earlier the windows would sit near the 0.85 cap; started with window 1 they span the measured 0.14 -> 0.86. The
# a2slots sharpness captures stay on a held pose (head back to fixed 0,0, 5 s, then img 1-3). A 'hold' mark ends the last
# window before the head is fixed. Mission, keys, mark labels ("win <k> a2 <w>", "img <k>", "end") as v1: the pre-flight key
# checks, add-watchdog.ps1 (watchdog after the 3rd / 4th "win" mark), readout_block3.py and run-block3.ps1's gate are unchanged.
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$b3 = Join-Path $Live 'block3'
$Utf8 = New-Object Text.UTF8Encoding($false)
$HeadSweep = 'mode=targets;targets=0,-30|0,25;move_ms=500;dwell_ms=4000;loop=1'   # lowlight3 block 2, unchanged
$HeadFixed = 'mode=fixed;x=0;y=0'
$PreRollSec = 50          # head fixed; F1 again at FLY ~+90 (the mission's own switch to F2 is at ~+85)
$F1GapSec = 13            # second F1 again (fdref: +92 and +105)
$LeadInSec = 5            # the head sweep starts, then the first window's F1 and mark
$A2CapFrames = 8

# keys sorted: a plain hashtable's key order changes from process to process (.NET string hash randomisation), so the output
# would not be byte-stable (test_a2v2.py checks that a rerun writes the same bytes)
function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in ($More.Keys | Sort-Object)) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function Lead { @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
    (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 })) }
function F1([string]$Label) { Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = $Label } }
function PreRoll { @((Step 'wait' @{ seconds = $PreRollSec }), (F1 'F1 again'), (Step 'wait' @{ seconds = $F1GapSec }),
    (F1 'F1 again'), (Step 'simhead' @{ program = $HeadSweep }), (Step 'wait' @{ seconds = $LeadInSec })) }
function Win([int]$N, [string]$Words, [int]$Sec) { foreach ($k in 1..$N) { F1 'F1 again'; Step 'mark' @{ label = "win $k $Words" }; Step 'wait' @{ seconds = $Sec } } }
function A2Caps([string]$Word) { foreach ($k in 1..3) { Step 'mark' @{ label = "img $k" }; Step 'capture' @{ frames = $A2CapFrames; budget_mb = 800; tag = "a2_$($Word)_$k" }; Step 'wait' @{ seconds = 10 } } }
# as gen-block3.ps1 (one leg): "at" 15 + 0.01 x index, seconds = 15 + waits + 5, estSeconds = 5 + 15 + waits
function Set-Schedule($Arm, [object[]]$Steps) {
  $i = 0; $w = 0
  foreach ($s in $Steps) { $i++; $s | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force; if ($s.do -eq 'wait') { $w += [int]$s.seconds } }
  $Arm.schedule = @($Steps)
  $Arm.seconds = [int](15 + $w + 5)
  $Arm | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int](5 + 15 + $w)) -Force
}
$side = 'simulated head from FLY ~+103 s (5 s before window 1): cockpit <-> sky sweep (' + $HeadSweep + '), F1 re-asserted at FLY ~+90 / ~+103 and before every window (the mission switches to an external view at ~FLY+85 s)'

$sc = Get-Content -LiteralPath (Join-Path $b3 'a2scout.json') -Raw | ConvertFrom-Json
if ($sc.name -ne 'a2scout' -or @($sc.arms).Count -ne 1 -or $sc.arms[0].name -ne 'a2_scout') { throw 'block3\a2scout.json is not the a2scout item' }
foreach ($a in $sc.arms) { Set-Schedule $a (@(Lead) + @(PreRoll) + @(Win 3 'a2 scout' 60) + @(Step 'simhead' @{ program = $HeadFixed }) + @(Step 'mark' @{ label = 'end' })) }
$sc.seconds = ($sc.arms | Measure-Object -Property seconds -Maximum).Maximum
$sc.measures = "A2 scout v2: arm C (free_cadence=0, today's adaptive cadence) alone for 3 x 60 s on the F-16 low flight held in the F1 cockpit (F1 re-asserted after the mission's own switch to an external view at ~FLY+85 s) with the simulated head sweeping cockpit <-> sky ($HeadSweep, lowlight3's program: each move gives a 3X episode on a 2X-baseline cockpit). GO (fly a2slots) when 2X and 3X each hold 15-85 % of the clean seconds (OFXR cadence records); else STOP: the scene is pinned at a cadence, re-pick the scene."
$sc.sideEffects = @(@($sc.sideEffects) + $side)

$sl = Get-Content -LiteralPath (Join-Path $b3 'a2slots.json') -Raw | ConvertFrom-Json
if ($sl.name -ne 'a2slots' -or (@($sl.flyOrder) -join ',') -ne 'a2_c1,a2_b1,a2_b2,a2_c2') { throw 'block3\a2slots.json is not the C B B C a2slots item' }
foreach ($a in $sl.arms) {
  $w = $a.name.Substring(3, 1)
  $st = @(Lead) + @(PreRoll) + @(Win 6 "a2 $w" 50) + @(Step 'mark' @{ label = 'hold' }) + @(Step 'simhead' @{ program = $HeadFixed }) + @(Step 'wait' @{ seconds = 5 }) + @(A2Caps $w) + @(Step 'mark' @{ label = 'end' })
  Set-Schedule $a $st
}
$sl.seconds = ($sl.arms | Measure-Object -Property seconds -Maximum).Maximum
$sl.measures = ($sl.measures -replace 'on the F-16 low flight \(between the 2X and 3X caps\)', "on the F-16 low flight held in the F1 cockpit with the simulated head sweeping cockpit <-> sky ($HeadSweep) through the 6 x 50 s windows (the a2scout v2 scene), then the head held at 0,0 for the 3 sharpness captures")
if ($sl.measures -notmatch 'a2scout v2 scene') { throw 'a2slots measures text changed: update gen-a2v2.ps1' }
$sl.sideEffects = @(@($sl.sideEffects) + $side)

[IO.File]::WriteAllText((Join-Path $b3 'a2scout_v2.json'), ($sc | ConvertTo-Json -Depth 20), $Utf8)
[IO.File]::WriteAllText((Join-Path $b3 'a2slots_v2.json'), ($sl | ConvertTo-Json -Depth 20), $Utf8)
Write-Host "a2 v2: block3\a2scout_v2.json ($($sc.seconds) s after FLY), block3\a2slots_v2.json ($($sl.seconds) s per start, 4 starts)"
