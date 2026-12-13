#Requires -Version 7
# water (2026-12-09): F9 water sample merge ([Water] MergeWaterSample, branch perf/f9-water-merge, normal payload: the keys
# are in the shipped build, default 0). ONE DCS start on the F-14B Afghanistan ground scene (the STUDY's scene: 4 water
# samples = 16 of ~49.5 terrain walks per frame, views dry). Writes JSON only; starts nothing; no DCS, no GPU. Same shapes as
# gen-lrp.ps1.
#   pwsh -NoProfile -File gen-water.ps1
# Output (next to this script): water\water.json, water\playlist.json, planWATER.json. Reader: readout_water.py (its
# docstring holds the criterion, written before the flight). Runner: run-lrp.ps1's pattern with this item's files (the
# payload of perf/f9-water-merge as the engine developer payload; nothing research-only).
# The keys (engine developer ini, live): [Water] MergeWaterSample 0 off / 1 merge if contained / 3 observe; [Water]
#   FrustumLogEvery 90 and [Log] LogicWait 1 for the whole start (the exactness instrument and the logic-wait read, measure
#   only); [Water] MergeLogSec 2 (window lines inside every block).
# The start: Lead (F2 15 s, F1 10 s), settle 20 s, "exact" 30 s with MergeWaterSample 3 (observe: the hook decides on the
#   walk's own cameras, DCS untouched: the exactness segment, read FIRST), key 0, A/A "aa 1" / "aa 2" (2 x 45 s), 16 blocks x
#   45 s off on on off on off off on (x2) with on = MergeWaterSample 1 (marks "block k off|on": the VERDICT segment), then
#   the image triple with the pose held: key 0 "img a1", key 1 "img b", key 0 "img a2" (each: wait 8, shot + OpenXR capture
#   of 2 frames, wait 4), "end".
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$A = Split-Path (Split-Path $Live -Parent) -Parent        # ...\artifacts
$tplPath = Join-Path $Live 'template.json'
$Afg = Join-Path $A 'motion-study\fg-diag\missions\dayground\fgday_afgh_f14bu_cold.miz'
foreach ($f in $tplPath, $Afg) { if (-not (Test-Path -LiteralPath $f)) { throw "missing: $f" } }
$Utf8 = New-Object Text.UTF8Encoding($false)
$StartSec = 270           # the rig formula per DCS start (launch, prep, close), as gen-lrp
$RunnerMin = 4            # the round's own minutes (backup, prep, finish), as gen-lrp
$BlockSec = 45; $Settle = 20; $ExactSec = 30
$Pat = @('off', 'on', 'on', 'off', 'on', 'off', 'off', 'on')
$Sec = 'Water'; $Key = 'MergeWaterSample'
$Branch = 'perf/f9-water-merge'; $Commit = '(the branch tip at flight time)'

function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in $More.Keys) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function Lead { @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
    (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 })) }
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

# ---- the schedule ------------------------------------------------------------------------------------------------------
$st = @(Lead) + @(Step 'mark' @{ label = 'settle' }) + @(Step 'wait' @{ seconds = $Settle })
$st += KeyStep '3'; $st += Step 'mark' @{ label = 'exact' }; $st += Step 'wait' @{ seconds = $ExactSec }   # exactness first (observe)
$st += KeyStep '0'
foreach ($k in 1, 2) { $st += Step 'mark' @{ label = "aa $k" }; $st += Step 'wait' @{ seconds = $BlockSec } }
$cur = '0'
for ($i = 1; $i -le 16; $i++) {
  $w = $Pat[($i - 1) % $Pat.Count]; $v = $(if ($w -eq 'on') { '1' } else { '0' })
  if ($v -ne $cur) { $st += KeyStep $v; $cur = $v }
  $st += Step 'mark' @{ label = "block $i $w" }; $st += Step 'wait' @{ seconds = $BlockSec }
}
foreach ($p in @(@('a1', '0'), @('b', '1'), @('a2', '0'))) {   # the image triple (pose held by [Suite] HoldPose)
  if ($p[1] -ne $cur) { $st += KeyStep $p[1]; $cur = $p[1] }
  $st += Step 'mark' @{ label = "img $($p[0])" }; $st += Step 'wait' @{ seconds = 8 }
  $st += Step 'shot' @{ name = "water_img_$($p[0])" }; $st += Step 'capture' @{ frames = 2; budget_mb = 400; tag = "water_img_$($p[0])" }; $st += Step 'wait' @{ seconds = 4 }
}
if ($cur -ne '0') { $st += KeyStep '0' }
$st += Step 'mark' @{ label = 'end' }

$arm = [pscustomobject][ordered]@{ name = 'water'; options = @($false); mission = $Afg; seconds = 0; schedule = @() }
Set-Schedule $arm $st 20

# ---- the scenario (template.json + the standard developer ini; cap1: FG OFF, DLSS as the pilot has it) --------------------------------------
$s = Get-Content -LiteralPath $tplPath -Raw | ConvertFrom-Json
$measures = ('water: F9 water sample merge ([Water] MergeWaterSample live; normal payload of perf/f9-water-merge). One start on the F-14B Afghanistan ' +
  'ground scene, FG OFF with DLSS as in the pilot profile (cap1 2026-12-09: uncapped, so the frame interval can move; the pilot FG regime paces the app at 90/3 or 90/2 there, 2026-12-02 F-14B ground start 42 % of its perf lines capped). FIRST the exactness: the instrument ([Water] FrustumLogEvery) and 30 s of mode 3 (observe) must show every view''s ' +
  'water frustum inside its main one (water merge lines: outside 0, decode 0, fault 0, engaged > 0). Then in-start ABBA 16 x 45 s (on = 1) after a 90 s ' +
  'A/A (not capped: <= 50 % of its perf lines capped, else INVALID / watchdog ABORT "capped: frame interval cannot move", capcheck.py). GO: frame interval B - A one-sided 95 % upper bound < 0, the image triple identical within its noise (b vs a1 and a2 not above a1 vs a2), ' +
  '0 protection-path changes (the only code patch of the lever is Visualizer+0xcb6e0, outside edterrainGraphics41 and every excluded range), ' +
  'merged in every B block and in no A block, clean exit. NO-GO: the two-sided interval lies entirely above 0, or the image differs.')
$s.name = 'water'; $s.measures = $measures; $s.mission = $Afg
$s.cannotJudge = 'Sea maps (views with water: mode 1 still merges when contained, mode 2 is not flown); other water quality settings; the instancer chains beyond the image triple.'
$prof = [ordered]@{ frameGen = 'Off'; neuralRendering = $true }    # cap1 (2026-12-09): FG off = uncapped frame interval (the endpoint); DLSS 5 on as the pilot has it
foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }
$pre = [ordered]@{
  General = [ordered]@{ Beeps = '0' }
  Log     = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; LogicWait = '1' }
  Suite   = [ordered]@{ HoldPose = '1' }
  D3D     = [ordered]@{ SmallExactLogSec = '2' }
  Water   = [ordered]@{ MergeWaterSample = '0'; FrustumLogEvery = '90'; MergeLogSec = '2' }
}
$s.engineIniPre = [pscustomobject]$pre
$s.sideEffects = @('DCS kept in front from FLY on (keepDcsFront, pilot 2026-12-08), no other input; simulated head and gaze, pose held for the images',
  'pilot profile copy (freeVram off, lowerMonitor off), frame generation OFF (cap1: uncapped), DLSS 5 on', 'the pilot profile re-applied after',
  "1 DCS start, 30 s observe + in-start ABBA (16 blocks x $BlockSec s), DCS kept in front", "key: [engine] [$Sec] $Key (3 exact, 0 / 1 in blocks)",
  'payload of perf/f9-water-merge deployed as the engine developer payload (normal build, keys default 0)',
  '3 shots + 3 OpenXR captures (img a1 / b / a2)')
$s | Add-Member -NotePropertyName fgMode -NotePropertyValue 'normal' -Force
$s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
$s | Add-Member -NotePropertyName arms -NotePropertyValue @($arm) -Force
$s | Add-Member -NotePropertyName flyOrder -NotePropertyValue @('water') -Force
$s.seconds = $arm.seconds
Set-TestFlags $s
$s | Add-Member -NotePropertyName abba -NotePropertyValue ([pscustomobject][ordered]@{ keys = @('water'); blocks = 16; blockSec = $BlockSec; preambleSec = 90; exactSec = $ExactSec
    key = [ordered]@{ section = $Sec; key = $Key; off = '0'; on = '1'; exact = '3' } }) -Force

# ---- write -------------------------------------------------------------------------------------------------------------------
$dir = Join-Path $Live 'water'
New-Item -ItemType Directory -Force $dir | Out-Null
$f = Join-Path $dir 'water.json'; [IO.File]::WriteAllText($f, ($s | ConvertTo-Json -Depth 20), $Utf8)
$min1 = ($arm.estSeconds + $StartSec) / 60.0
$total = $min1 + $RunnerMin
$req = @(
  [ordered]@{ branch = $Branch; commit = $Commit; what = "live key [$Sec] $Key"; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = $Key; payloadArg = $true }
  [ordered]@{ branch = $Branch; commit = $Commit; what = 'the window line of the lever'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'water merge: mode='; payloadArg = $true }
  [ordered]@{ branch = $Branch; commit = $Commit; what = 'the exactness instrument'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'water frustum: f='; payloadArg = $true }
)
$item = [ordered]@{ name = 'water'; file = 'water\water.json'; arms = @([pscustomobject]@{ name = 'water'; seconds = [int]$arm.seconds; flightSeconds = [int]$arm.estSeconds; fgMode = 'normal' })
  starts = 1; minutes = [Math]::Round($min1, 1); optional = $false; keys = @('water'); blocks = 16; blockSec = $BlockSec
  placeholderKeys = @(); requires = $req; measures = $measures }
[IO.File]::WriteAllText((Join-Path $dir 'playlist.json'), ([ordered]@{ items = @([ordered]@{ scenario = $f; arms = 'water'; label = 'water' }); pauseSec = 60; readyMinSec = 15; keepGoing = $true } | ConvertTo-Json -Depth 6), $Utf8)
$plan = [ordered]@{ generated = (Get-Date).ToString('s'); generator = 'gen-water.ps1'; placeholders = @('@@PAYLOAD@@', '@@ENGINE_INI@@', '@@REPO@@', '@@LIVE@@')
  keys = [ordered]@{ water = [ordered]@{ kind = 'engine'; section = $Sec; key = $Key; off = '0'; on = '1'; exact = '3'; placeholder = $false; what = '0 off, 1 merge a view''s water sample into its main sample when contained, 3 observe' } }
  blocks = [ordered]@{ water = [ordered]@{ items = @($item); starts = 1; minutes = [Math]::Round($total); startsWithOptional = 1; minutesWithOptional = [Math]::Round($total) } } }
[IO.File]::WriteAllText((Join-Path $Live 'planWATER.json'), ($plan | ConvertTo-Json -Depth 8), $Utf8)
Write-Host ("  water     1 start, ~{0:N1} min (flight {1} s + {2} s start), {3} s observe + 16 x {4} s after a 90 s A/A + the image triple" -f $min1, $arm.estSeconds, $StartSec, $ExactSec, $BlockSec)
Write-Host ("water: 1 start, about {0} min with the round's {1} min -> {2}" -f [Math]::Round($total), $RunnerMin, (Join-Path $Live 'planWATER.json'))
