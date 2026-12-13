#Requires -Version 7
# lrpexit (exit1, 2026-12-09): the EXIT CHECK of the lrp lever ([Views] LrPeriphery, research payload of perf/f9-lr-periphery).
# Why: run 20261209-1307 passed GO-TO-BUILD on timing but its dcs.log ends without "=== Log closed."; the key was 0 at that exit
# and the same open log happens without any lever on this mission (factorial_1209-0959), so the exit rule was changed after
# seeing the data (exitrule.py, RUNNER_PLAN.md "exit1") and the lrp verdict is PROVISIONAL until an exit WITH the lever engaged
# has been flown. Writes JSON only; starts nothing; no DCS, no GPU. Same shapes as gen-lrp.ps1.
#   pwsh -NoProfile -File gen-lrpexit.ps1
# Output (next to this script): lrpexit\lrpexit.json, lrpexit\playlist.json, planLRPEXIT.json. Runner: run-lrpexit.ps1. Reader:
#   readout_lrp.py --exit-check (rules in its "exit check" section, written before the flight).
# Three DCS starts (arms), each its own close; heavy mission (@@HEAVY_MISSION@@), FG OFF, DLSS as in the pilot profile (as the
# lrp verdict arm); per start: F1 (cockpit) 5 s, "settle" 5 s, key 2, "engaged", 35 s, then
#   x2a, x2b  "end" with LrPeriphery 2 still on: the lever ENGAGED at the close;
#   x0        key 0, "released", 10 s, "end": the same history, the lever OFF at the close (the control).
# Fly order x2a, x0, x2b. No WPR, no captures, no watchdog (nothing timed is judged; the arms are short).
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$tplPath = Join-Path $Live 'template.json'
if (-not (Test-Path -LiteralPath $tplPath)) { throw "missing: $tplPath" }
$Utf8 = New-Object Text.UTF8Encoding($false)
$StartSec = 270           # the rig formula per DCS start (launch, prep, close), as gen-lrp
$RunnerMin = 4
$Sec = 'Views'; $Key = 'LrPeriphery'; $OnSec = 35; $RelSec = 10
$LrpBranch = 'perf/f9-lr-periphery'; $LrpCommit = '4fe7723b'

function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in $More.Keys) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function KeyStep([string]$V) { Step 'engineini' @{ section = $Sec; set = [ordered]@{ $Key = $V } } }
function Set-Schedule($Arm, [object[]]$Steps, [int]$Extra = 0) {
  $i = 0; $w = 0
  foreach ($s in $Steps) { $i++; $s | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force; if ($s.do -eq 'wait') { $w += [int]$s.seconds } }
  $Arm.schedule = @($Steps)
  $Arm.seconds = [int](15 + $w + 5)
  $Arm | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int](5 + 15 + $w + $Extra)) -Force
}
function Set-TestFlags($s) {   # the user's rule for test flights: no Free VRAM, no monitor mode switch; DCS kept in front
  $s.profileOverrides | Add-Member -NotePropertyName freeVram -NotePropertyValue $false -Force
  $s.profileOverrides | Add-Member -NotePropertyName lowerMonitor -NotePropertyValue $false -Force
  foreach ($a in @($s.arms)) { if ($a.profileOverrides) { $a.profileOverrides | Add-Member -NotePropertyName freeVram -NotePropertyValue $false -Force; $a.profileOverrides | Add-Member -NotePropertyName lowerMonitor -NotePropertyValue $false -Force } }
  $s | Add-Member -NotePropertyName keepDcsFront -NotePropertyValue $true -Force
}
function Arm-Steps([bool]$Release) {
  $o = @((Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 5 }))
  $o += Step 'mark' @{ label = 'settle' }; $o += Step 'wait' @{ seconds = 5 }
  $o += KeyStep '2'; $o += Step 'mark' @{ label = 'engaged' }; $o += Step 'wait' @{ seconds = $OnSec }
  if ($Release) { $o += KeyStep '0'; $o += Step 'mark' @{ label = 'released' }; $o += Step 'wait' @{ seconds = $RelSec } }
  $o += Step 'mark' @{ label = 'end' }      # x2: NO key step after this: LrPeriphery 2 stays on through the close
  $o
}
$profV = [ordered]@{ frameGen = 'Off'; neuralRendering = $true }    # as the lrp verdict arm (gen-lrp.ps1)
$arms = foreach ($n in 'x2a', 'x0', 'x2b') {
  $a = [pscustomobject][ordered]@{ name = $n; options = @($false); mission = '@@HEAVY_MISSION@@'; seconds = 0; schedule = @(); fgMode = 'normal'; profileOverrides = [pscustomobject]$profV }
  Set-Schedule $a (Arm-Steps ($n -eq 'x0')) 10
  $a
}

$s = Get-Content -LiteralPath $tplPath -Raw | ConvertFrom-Json
$measures = ('lrpexit (exit1, 2026-12-09): the EXIT CHECK of [Views] LrPeriphery (research payload). Three DCS starts on the heavy mission, FG off: x2a and x2b close DCS ' +
  'with LrPeriphery 2 ENGAGED (key 2 from "engaged" to the close), x0 (the control, flown between them) has the same 35 s engaged and then key 0 ("released") ' +
  'before the close. Read by readout_lrp.py --exit-check: KILL = exit evidence (crash file / dump, WER / Application Error event for DCS.exe, killed, exit hang) ' +
  'in an engaged arm, or both engaged arms with dcs.log open while the control closes it; PASS = both engaged exits closed with no evidence (confirms the ' +
  'provisional lrp GO-TO-BUILD of 20261209-1307); else NOT RESOLVED; INVALID when an arm did not hold the key as designed.')
$s.name = 'lrpexit'; $s.measures = $measures; $s.mission = '@@HEAVY_MISSION@@'
$s.cannotJudge = 'Timing (no blocks); the picture (wrong on purpose while the key is on); exits on other missions or with frame generation on.'
$pre = [ordered]@{
  General = [ordered]@{ Beeps = '0' }
  Log     = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }
  Suite   = [ordered]@{ HoldPose = '1' }
  D3D     = [ordered]@{ SmallExactLogSec = '2' }
  Views   = [ordered]@{ LrPeriphery = '0'; ThreeViews = '0' }
}
$s.engineIniPre = [pscustomobject]$pre
$s.sideEffects = @('DCS kept in front from FLY on (keepDcsFront), no other input; simulated head and gaze',
  'pilot profile copy (freeVram off, lowerMonitor off); frame generation OFF, DLSS 5 on', 'the pilot profile re-applied after',
  "3 DCS starts on the heavy mission: x2a, x0, x2b (about $($OnSec + 20) s of flight each)", "key: [engine] [$Sec] $Key (2 at the close in x2a / x2b, 0 in x0)",
  'research payload (DCSQV_DEV_RESEARCH) from run-lrpexit.ps1 -Payload, deployed as the engine developer payload',
  'the right periphery is drawn WRONG on purpose while the key is on (and DCS closes with it on in x2a / x2b)')
$s.profileOverrides.PSObject.Properties.Remove('frameGen'); $s.profileOverrides.PSObject.Properties.Remove('neuralRendering')
$s | Add-Member -NotePropertyName fgMode -NotePropertyValue 'normal' -Force
$s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
$s | Add-Member -NotePropertyName arms -NotePropertyValue @($arms) -Force
$s | Add-Member -NotePropertyName flyOrder -NotePropertyValue @('x2a', 'x0', 'x2b') -Force
$s.seconds = $arms[0].seconds
Set-TestFlags $s
$s | Add-Member -NotePropertyName exitCheck -NotePropertyValue ([pscustomobject][ordered]@{ engaged = @('x2a', 'x2b'); control = 'x0'; onSec = $OnSec; releaseSec = $RelSec
    key = [ordered]@{ section = $Sec; key = $Key; off = '0'; on = '2' } }) -Force

$dir = Join-Path $Live 'lrpexit'
New-Item -ItemType Directory -Force $dir | Out-Null
$f = Join-Path $dir 'lrpexit.json'; [IO.File]::WriteAllText($f, ($s | ConvertTo-Json -Depth 20), $Utf8)
$fl = ($arms | Measure-Object -Property estSeconds -Sum).Sum
$min1 = ($fl + 3 * $StartSec) / 60.0
$total = $min1 + $RunnerMin
$req = @(
  [ordered]@{ branch = $LrpBranch; commit = $LrpCommit; what = "live key [$Sec] $Key (research payload, -Payload)"; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = $Key; payloadArg = $true }
  [ordered]@{ branch = $LrpBranch; commit = $LrpCommit; what = 'the engagement line of the lever'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'lr periphery: ENGAGED'; payloadArg = $true }
)
$armRows = @($arms | ForEach-Object { [pscustomobject]@{ name = $_.name; seconds = [int]$_.seconds; flightSeconds = [int]$_.estSeconds; fgMode = 'normal'
      regime = $(if ($_.name -eq 'x0') { 'FG off, heavy: key 2 then 0 before the close (control)' } else { 'FG off, heavy: key 2 at the close' }) } })
$item = [ordered]@{ name = 'lrpexit'; file = 'lrpexit\lrpexit.json'; arms = $armRows; starts = 3; minutes = [Math]::Round($min1, 1); optional = $false
  keys = @('lrp'); placeholderKeys = @(); requires = $req; measures = $measures }
[IO.File]::WriteAllText((Join-Path $dir 'playlist.json'), ([ordered]@{ items = @([ordered]@{ scenario = $f; arms = 'x2a,x0,x2b'; label = 'lrpexit' }); pauseSec = 60; readyMinSec = 15; keepGoing = $true } | ConvertTo-Json -Depth 6), $Utf8)
$plan = [ordered]@{ generated = (Get-Date).ToString('s'); generator = 'gen-lrpexit.ps1'; placeholders = @('@@PAYLOAD@@', '@@ENGINE_INI@@', '@@REPO@@', '@@LIVE@@', '@@HEAVY_MISSION@@')
  keys = [ordered]@{ lrp = [ordered]@{ kind = 'engine'; section = $Sec; key = $Key; off = '0'; on = '2'; placeholder = $false; what = '0 off, 2 world and cockpit of the right periphery culled to its outer strip' } }
  blocks = [ordered]@{ lrpexit = [ordered]@{ items = @($item); starts = 3; minutes = [Math]::Round($total); startsWithOptional = 3; minutesWithOptional = [Math]::Round($total) } } }
[IO.File]::WriteAllText((Join-Path $Live 'planLRPEXIT.json'), ($plan | ConvertTo-Json -Depth 8), $Utf8)
foreach ($a in $arms) { Write-Host ("  {0,-4} flight {1} s + {2} s start (rig formula)" -f $a.name, $a.estSeconds, $StartSec) }
Write-Host ("lrpexit: 3 starts, about {0} min by the rig formula ({1} min with the round's {2}); measured overhead on 2026-12-09 (launch ~105 s, close + copy + apply ~60 s) gives ~{3} min -> {4}" -f `
    [Math]::Round($min1), [Math]::Round($total), $RunnerMin, [Math]::Round(($fl + 3 * 165) / 60.0), (Join-Path $Live 'planLRPEXIT.json'))
