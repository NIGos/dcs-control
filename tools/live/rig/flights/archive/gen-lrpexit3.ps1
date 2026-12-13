#Requires -Version 7
# lrpexit3 (lx3, 2026-12-09): EXIT CHECK v3 of the lrp lever ([Views] LrPeriphery, research payload of perf/f9-lr-periphery).
# Why: the exit check (gen-lrpexit.ps1) flew twice (20261209-1444 heavy_germany_f4, 20261209-1729 census_f4_germany_f2, FG off):
# every arm closed normally (~28 s after the last mark, no crash file / WER / kill / hang) but every dcs.log ended without
# "=== Log closed." - the control x0 too. x0 is not a real control: the lever was ENGAGED earlier in that start (key 2 for 35 s,
# then 0). The long-flight arms of the last two days on census_f4_germany_f2 all closed their log, so the open log could be
# (a) the research payload loaded / the lever ever engaged, (b) the short flight shape (60-70 s, then close), (c) FG off.
# v3 separates (a) from (b)+(c): the same short shape, the same mission and regime, the research payload loaded in every start,
# and two controls in which the lever is NEVER engaged (key 0 the whole start).
# Writes JSON only; starts nothing; no DCS, no GPU. Same shapes as gen-lrpexit.ps1.
#   pwsh -NoProfile -File gen-lrpexit3.ps1
# Output (next to this script): lrpexit3\lrpexit3.json, lrpexit3\playlist.json, planLRPEXIT3.json. Runner: run-lrpexit3.ps1.
# Reader: readout_lrp.py --exit-check3 (rules pre-registered 2026-12-09 in its "exit check v3" section, before the flight).
# Three DCS starts (arms), each its own close; mission @@HEAVY_MISSION@@ (run-lrpexit3.ps1 -HeavyMission, default the ramp
# census_f4_germany_f2.miz), FG OFF, DLSS as in the pilot profile (as the 1729 arms); per start: F1 (cockpit) 5 s, "settle" 5 s, then
#   x2         key 2, "engaged", 35 s, "end": LrPeriphery 2 still on at the close (as x2a of gen-lrpexit.ps1);
#   n0, n0b    key 0 (written, so live-writes.tsv shows it), "hold", 35 s, "end": the research payload loaded, the lever never on.
# Fly order n0, x2, n0b. No WPR, no captures, no watchdog (nothing timed is judged; the arms are short).
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$tplPath = Join-Path $Live 'template.json'
if (-not (Test-Path -LiteralPath $tplPath)) { throw "missing: $tplPath" }
$Utf8 = New-Object Text.UTF8Encoding($false)
$StartSec = 270           # the rig formula per DCS start (launch, prep, close), as gen-lrp
$RunnerMin = 4
$Sec = 'Views'; $Key = 'LrPeriphery'; $OnSec = 35
$LrpBranch = 'perf/f9-lr-periphery'; $LrpCommit = '4fe7723b'
$Order = @('n0', 'x2', 'n0b')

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
function Arm-Steps([string]$V) {   # V = '2' (x2: engaged at the close) or '0' (n0 / n0b: never engaged); the same shape as x2a of 1729
  $o = @((Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 5 }))
  $o += Step 'mark' @{ label = 'settle' }; $o += Step 'wait' @{ seconds = 5 }
  $o += KeyStep $V; $o += Step 'mark' @{ label = $(if ($V -eq '2') { 'engaged' } else { 'hold' }) }; $o += Step 'wait' @{ seconds = $OnSec }
  $o += Step 'mark' @{ label = 'end' }      # NO key step after this: the key of the arm stays through the close
  $o
}
$profV = [ordered]@{ frameGen = 'Off'; neuralRendering = $true }    # as the lrp verdict arm (gen-lrp.ps1) and the 1729 arms
$arms = foreach ($n in $Order) {
  $a = [pscustomobject][ordered]@{ name = $n; options = @($false); mission = '@@HEAVY_MISSION@@'; seconds = 0; schedule = @(); fgMode = 'normal'; profileOverrides = [pscustomobject]$profV }
  Set-Schedule $a (Arm-Steps $(if ($n -eq 'x2') { '2' } else { '0' })) 10
  $a
}

$s = Get-Content -LiteralPath $tplPath -Raw | ConvertFrom-Json
$measures = ('lrpexit3 (lx3, 2026-12-09): EXIT CHECK v3 of [Views] LrPeriphery (research payload). Three DCS starts, same mission, FG off, the research payload loaded ' +
  'in each: n0 and n0b (the real controls) keep LrPeriphery 0 the whole start (never engaged), x2 (flown between them) closes DCS with LrPeriphery 2 ENGAGED ' +
  '(key 2 from "engaged" to the close), all with the short shape of the 1729 arms. Read by readout_lrp.py --exit-check3: KILL = exit evidence (crash file / dump, ' +
  'WER / Application Error event for DCS.exe, killed, exit hang > 60 s) in x2; PASS = x2 closed with no evidence, or x2 open with no evidence while n0 and n0b ' +
  'leave theirs open too with no evidence (the open log is the shape / mission baseline, report only); NOT RESOLVED (investigate, no KILL without evidence) = x2 ' +
  'open while n0 and n0b close cleanly, or the controls split / have evidence; INVALID when an arm did not hold the key as designed or the research payload was not loaded.')
$s.name = 'lrpexit3'; $s.measures = $measures; $s.mission = '@@HEAVY_MISSION@@'
$s.cannotJudge = 'Timing (no blocks); the picture (wrong on purpose while the key is on); the flight shape (b) against FG off (c): both are the same in every arm here.'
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
  "3 DCS starts on the same mission: n0, x2, n0b (about $($OnSec + 10) s of flight each)", "key: [engine] [$Sec] $Key (2 at the close in x2, 0 the whole start in n0 / n0b)",
  'research payload (DCSQV_DEV_RESEARCH) from run-lrpexit3.ps1 -Payload, deployed as the engine developer payload (all three starts)',
  'the right periphery is drawn WRONG on purpose while the key is on (and DCS closes with it on in x2)')
$s.profileOverrides.PSObject.Properties.Remove('frameGen'); $s.profileOverrides.PSObject.Properties.Remove('neuralRendering')
$s | Add-Member -NotePropertyName fgMode -NotePropertyValue 'normal' -Force
$s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
$s | Add-Member -NotePropertyName arms -NotePropertyValue @($arms) -Force
$s | Add-Member -NotePropertyName flyOrder -NotePropertyValue $Order -Force
$s.seconds = $arms[0].seconds
Set-TestFlags $s
$s | Add-Member -NotePropertyName exitCheck -NotePropertyValue ([pscustomobject][ordered]@{ version = 3; engaged = @('x2'); controls = @('n0', 'n0b'); onSec = $OnSec
    key = [ordered]@{ section = $Sec; key = $Key; off = '0'; on = '2' } }) -Force

$dir = Join-Path $Live 'lrpexit3'
New-Item -ItemType Directory -Force $dir | Out-Null
$f = Join-Path $dir 'lrpexit3.json'; [IO.File]::WriteAllText($f, ($s | ConvertTo-Json -Depth 20), $Utf8)
$fl = ($arms | Measure-Object -Property estSeconds -Sum).Sum
$min1 = ($fl + 3 * $StartSec) / 60.0
$total = $min1 + $RunnerMin
$req = @(
  [ordered]@{ branch = $LrpBranch; commit = $LrpCommit; what = "live key [$Sec] $Key (research payload, -Payload)"; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = $Key; payloadArg = $true }
  [ordered]@{ branch = $LrpBranch; commit = $LrpCommit; what = 'the engagement line of the lever'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'lr periphery: ENGAGED'; payloadArg = $true }
)
$armRows = @($arms | ForEach-Object { [pscustomobject]@{ name = $_.name; seconds = [int]$_.seconds; flightSeconds = [int]$_.estSeconds; fgMode = 'normal'
      regime = $(if ($_.name -eq 'x2') { 'FG off: key 2 at the close' } else { 'FG off: research payload, key 0 the whole start (control, never engaged)' }) } })
$item = [ordered]@{ name = 'lrpexit3'; file = 'lrpexit3\lrpexit3.json'; arms = $armRows; starts = 3; minutes = [Math]::Round($min1, 1); optional = $false
  keys = @('lrp'); placeholderKeys = @(); requires = $req; measures = $measures }
[IO.File]::WriteAllText((Join-Path $dir 'playlist.json'), ([ordered]@{ items = @([ordered]@{ scenario = $f; arms = ($Order -join ','); label = 'lrpexit3' }); pauseSec = 60; readyMinSec = 15; keepGoing = $true } | ConvertTo-Json -Depth 6), $Utf8)
$plan = [ordered]@{ generated = (Get-Date).ToString('s'); generator = 'gen-lrpexit3.ps1'; placeholders = @('@@PAYLOAD@@', '@@ENGINE_INI@@', '@@REPO@@', '@@LIVE@@', '@@HEAVY_MISSION@@')
  keys = [ordered]@{ lrp = [ordered]@{ kind = 'engine'; section = $Sec; key = $Key; off = '0'; on = '2'; placeholder = $false; what = '0 off, 2 world and cockpit of the right periphery culled to its outer strip' } }
  blocks = [ordered]@{ lrpexit3 = [ordered]@{ items = @($item); starts = 3; minutes = [Math]::Round($total); startsWithOptional = 3; minutesWithOptional = [Math]::Round($total) } } }
[IO.File]::WriteAllText((Join-Path $Live 'planLRPEXIT3.json'), ($plan | ConvertTo-Json -Depth 8), $Utf8)
foreach ($a in $arms) { Write-Host ("  {0,-4} flight {1} s + {2} s start (rig formula)" -f $a.name, $a.estSeconds, $StartSec) }
Write-Host ("lrpexit3: 3 starts, about {0} min by the rig formula ({1} min with the round's {2}); measured overhead on 2026-12-09 (launch ~105 s, close + copy + apply ~60 s) gives ~{3} min -> {4}" -f `
    [Math]::Round($min1), [Math]::Round($total), $RunnerMin, [Math]::Round(($fl + 3 * 165) / 60.0), (Join-Path $Live 'planLRPEXIT3.json'))
