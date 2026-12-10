#Requires -Version 7
# Block 2 (2026-12-08): generates the scenario files, the playlist and plan2.json of LIVE_PLAN's second live block for the
# round 5 trial. Writes JSON only; starts nothing; no DCS, no GPU. Same rig, runner and template as block 1.
#   pwsh -NoProfile -File gen-block2.ps1
# Output (next to this script):
#   block2\vbpin.json, emptyskip2.json, a2slots.json, a1worker.json   the scenarios (placeholders kept)
#   block2\playlist.json                                             the flown order, one item per scenario
#   plan2.json                                                       items, arms, starts, estimated minutes
# Placeholders as block 1 (run-block1.ps1 -Block block2 fills them): @@PAYLOAD@@, @@ENGINE_INI@@, @@REPO@@,
# @@HEAVY_MISSION@@ (the heavy Germany mission: every block 2 item flies it, pilot profile, HoldPose).
# Which keys are live decides the design (read in the sources, 2026-12-08):
#   [RtMeasure] EmptySkip2, [D3D] BillboardPack / BillboardVbSpread* / SmallExactLogSec: re-read every second (live)
#     -> ABBA blocks inside one DCS start.
#   [D3D] BillboardPinAtCreation: the CreateBuffer hook must be in before the first mission load (vb_pin.h: a load before
#     the hook = "the spread keeps its hook this session") -> its own DCS start, the key in the ini before the start.
#   [ofxr] free_cadence (0160), free_cadence_slots (0210), frame_contract (0190): read at each session's start -> one DCS
#     start per arm (3, the fewest).
#   Cheeky [CheekyFoveatedDLSS] DcsTransportWorker: read once at Cheeky's init, never written by the app -> one DCS start
#     per arm, the rig's "cheekyIni" edits the deployed Cheeky ini after the apply and writes it back after the flight.
# Measurement hooks that would bias a render-thread number (BillboardVbSpreadTiming arms the spread's draw hook even at
# stride 0) only run in separate GPU blocks after the render-thread blocks of the same start.
param()
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$tplPath = Join-Path $Live 'template.json'
if (-not (Test-Path -LiteralPath $tplPath)) { throw "missing $tplPath (gen-block1.ps1 writes it)" }
$Utf8 = New-Object Text.UTF8Encoding($false)
$RestartSec = 60          # estimate of one mission restart: the load, the new FLY, awake (the rig waits for them, no fixed sleep)
$StartSec = 270           # the rig formula per DCS start (launch, prep, close), as block 1

function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in $More.Keys) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function Lead { @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
    (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 })) }
function Win([int]$N, [string]$Words, [int]$Sec, [int]$From = 1) { foreach ($k in $From..($From + $N - 1)) { Step 'mark' @{ label = "win $k $Words" }; Step 'wait' @{ seconds = $Sec } } }
function Eng([string]$Sec, [hashtable]$Set) { $o = [ordered]@{}; foreach ($k in $Set.Keys) { $o[$k] = [string]$Set[$k] }; Step 'engineini' @{ section = $Sec; set = $o } }
# A sequential schedule with legs: "at" = 15.01, 15.02 ... in order inside each leg (the runner sorts by leg, then at;
# "at" counts from that leg's FLY); a 'restart' closes its leg. seconds = the LAST leg's length (the runner's rule);
# est = the arm's estimated flight time (every leg's waits + 15 s, + $RestartSec per restart, + 5 s).
function Set-Schedule($Arm, [object[]]$Steps) {
  $leg = 1; $i = 0; $waits = @{ 1 = 0 }; $restarts = 0
  foreach ($s in $Steps) {
    $i++
    $s | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force
    if ($leg -gt 1) { $s | Add-Member -NotePropertyName leg -NotePropertyValue $leg -Force }
    if ($s.do -eq 'wait') { $waits[$leg] += [int]$s.seconds }
    if ($s.do -eq 'restart') { $leg++; $i = 0; $waits[$leg] = 0; $restarts++ }
  }
  $Arm.schedule = @($Steps)
  $Arm.seconds = [int](15 + $waits[$leg] + 5)
  $est = 5 + $restarts * $RestartSec; foreach ($l in $waits.Keys) { $est += 15 + $waits[$l] }
  $Arm | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int]$est) -Force
}
function New-Arm([string]$Name, [hashtable]$More) {
  $a = [ordered]@{ name = $Name; options = @($false); mission = '@@HEAVY_MISSION@@'; seconds = 0; schedule = @() }
  foreach ($k in $More.Keys) { $a[$k] = $More[$k] }
  [pscustomobject]$a
}
function New-Scenario([string]$Name, [string]$Measures, [string]$CannotJudge, [hashtable]$Extra, [object[]]$Arms, [string[]]$Side) {
  $s = Get-Content -LiteralPath $tplPath -Raw | ConvertFrom-Json
  $s.name = $Name; $s.measures = $Measures; $s.cannotJudge = $CannotJudge; $s.mission = '@@HEAVY_MISSION@@'
  # the pilot profile as is (FG foveated by the rig's fgMode, DLSS 5 as the pilot has it), developer payload and ini
  $s.profileOverrides.PSObject.Properties.Remove('frameGen'); $s.profileOverrides.PSObject.Properties.Remove('neuralRendering')
  $pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' }; D3D = [ordered]@{ SmallExactLogSec = '2' } }
  foreach ($sec in $Extra.Keys) { if (-not $pre.Contains($sec)) { $pre[$sec] = [ordered]@{} }; foreach ($k in $Extra[$sec].Keys) { $pre[$sec][$k] = [string]$Extra[$sec][$k] } }
  $s.engineIniPre = [pscustomobject]$pre
  $s.sideEffects = @('no input, no focus; rig autostart; simulated head and gaze; HoldPose; F2 then F1', 'pilot profile copy (freeVram off), frame generation foveated', 'the pilot profile re-applied after') + $Side
  $s | Add-Member -NotePropertyName fgMode -NotePropertyValue 'foveated' -Force
  $s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
  $s | Add-Member -NotePropertyName arms -NotePropertyValue @($Arms) -Force
  $s | Add-Member -NotePropertyName flyOrder -NotePropertyValue @($Arms | ForEach-Object name) -Force
  $s.seconds = ($Arms | Measure-Object -Property seconds -Maximum).Maximum
  $s
}

$b2 = Join-Path $Live 'block2'
if (Test-Path -LiteralPath $b2) { Get-ChildItem -LiteralPath $b2 -Filter *.json | Remove-Item -Force }
New-Item -ItemType Directory -Force $b2 | Out-Null
$sc = [ordered]@{}

# ---- 1 vbpin: 2 DCS starts -------------------------------------------------------------------------------------------
# S1 vbpin_c: BillboardPinAtCreation=2 (observe: stock addresses classified, nothing pinned; the requested observe-mode
#   load), spread 256; render-thread ABBA C (BillboardPack 272 = today) / A (BillboardPack 0), 8 x 45 s; then GPU blocks
#   (BillboardVbSpreadTiming 1, TimePasses 2 = cascades timed too, the spread's G-buffer + flat passes timed as set)
#   6 x 30 s, BillboardVbSpreadBlock = k per block so every vb spread window starts inside its block.
# S2 vbpin_b: BillboardPinAtCreation=1 from the start (hook in before the first load), spread 256; ABBA B (BillboardPack
#   0: every billboard VB pinned -> the spread's per-draw hook out) / CP (BillboardPack 272: packing on again, the spread
#   back in over pinned sources = today's path in the pin build), 8 x 45 s; then the same GPU blocks.
# Verdict: B - CP inside S2 (one launch: no launch-to-launch noise); B against S1's C across launches as a check.
function VbArm([string]$Name, [int]$Pin, [string]$Pack0, [string[]]$RtWords, [string[]]$GpuWords, [hashtable]$PackOf) {
  $a = New-Arm $Name @{ engineIniPre = [pscustomobject]@{ D3D = [pscustomobject]@{ BillboardPinAtCreation = "$Pin"; BillboardVbSpread = '256'; BillboardPack = $Pack0; BillboardVbSpreadTiming = '0'; BillboardVbSpreadLogSec = '5' } } }
  $st = @(Lead); $k = 0
  foreach ($w in $RtWords) { $k++; $st += Eng 'D3D' @{ BillboardPack = $PackOf[$w] }; $st += Step 'mark' @{ label = "block $k vbrt $w" }; $st += Step 'wait' @{ seconds = 45 } }
  foreach ($w in $GpuWords) {
    $k++; $st += Eng 'D3D' @{ BillboardPack = $PackOf[$w]; BillboardVbSpreadBlock = "$k"; BillboardVbSpreadTiming = '1'; BillboardVbSpreadTimePasses = '2' }
    $st += Step 'mark' @{ label = "block $k vbgpu $w" }; $st += Step 'wait' @{ seconds = 30 }
  }
  $st += Step 'mark' @{ label = 'end' }
  Set-Schedule $a $st; $a
}
$s1 = VbArm 'vbpin_c' 2 '272' @('c', 'a', 'a', 'c', 'c', 'a', 'a', 'c') @('c', 'a', 'a', 'c', 'c', 'a') @{ c = '272'; a = '0' }
$s2 = VbArm 'vbpin_b' 1 '0' @('b', 'cp', 'cp', 'b', 'b', 'cp', 'cp', 'b') @('b', 'cp', 'cp', 'b', 'b', 'cp') @{ b = '0'; cp = '272' }
$sc['vbpin'] = New-Scenario 'vbpin' `
  'VB pin. S1 (pin observe=2): render-thread ABBA C (spread 256 + BillboardPack 272) / A (BillboardPack 0), then GPU blocks with vb spread pass timing; S2 (pin=1 from the start): ABBA B (BillboardPack 0, spread hook out) / CP (BillboardPack 272 over pinned sources), then GPU blocks. Preconditions from the log: CreateBuffer hook in with no mission before it, 0 fallbacks, spread per-draw hook out in B. Pass: B render thread < C by >= 0.3 ms, GPU per pass (G-buffer, flat shadows, cascades) within +0.03 ms.' `
  'Per-view GPU is the mean per timed pass execution (G-buffer passes of all views together); loads other than this mission.' `
  @{ RtMeasure = @{ EmptySkip2 = '0' } } @($s1, $s2) @('2 DCS starts', '[D3D] BillboardPinAtCreation 2 / 1 per start, BillboardPack switched live')

# ---- 2 emptyskip2: 1 DCS start -----------------------------------------------------------------------------------------
# RT ABBA 12 x 45 s (6 pairs), then GPU blocks 8 x 30 s with the spread's pass timing on cascades (cascade_ms; the
# skip's read-back copies are recorded in the cascade passes, right after DCS's vt[8]), then one shot per state for the
# pilot, then a mission restart with the skip ON and 50 s after the new FLY (state across a load: no latch, skips again).
$es = New-Arm 'emptyskip2' @{}
$st = @(Lead); $k = 0
foreach ($w in 'off', 'on', 'on', 'off', 'off', 'on', 'on', 'off', 'off', 'on', 'on', 'off') {
  $k++; $st += Eng 'RtMeasure' @{ EmptySkip2 = $(if ($w -eq 'on') { '1' } else { '0' }) }; $st += Step 'mark' @{ label = "block $k es2rt $w" }; $st += Step 'wait' @{ seconds = 45 }
}
foreach ($w in 'off', 'on', 'on', 'off', 'off', 'on', 'on', 'off') {
  $k++; $st += Eng 'D3D' @{ BillboardVbSpreadTiming = '1'; BillboardVbSpreadTimePasses = '2'; BillboardVbSpreadBlock = "$k" }
  $st += Eng 'RtMeasure' @{ EmptySkip2 = $(if ($w -eq 'on') { '1' } else { '0' }) }; $st += Step 'mark' @{ label = "block $k es2gpu $w" }; $st += Step 'wait' @{ seconds = 30 }
}
$st += Step 'mark' @{ label = 'shots' }
$st += Eng 'RtMeasure' @{ EmptySkip2 = '1' }; $st += Step 'wait' @{ seconds = 8 }; $st += Step 'shot' @{ name = 'pilot_es2_on' }; $st += Step 'capture' @{ frames = 2; budget_mb = 400; tag = 'pilot_es2_on' }
$st += Eng 'RtMeasure' @{ EmptySkip2 = '0' }; $st += Step 'wait' @{ seconds = 8 }; $st += Step 'shot' @{ name = 'pilot_es2_off' }; $st += Step 'capture' @{ frames = 2; budget_mb = 400; tag = 'pilot_es2_off' }
$st += Eng 'D3D' @{ BillboardVbSpreadTiming = '0' }; $st += Eng 'RtMeasure' @{ EmptySkip2 = '1' }; $st += Step 'wait' @{ seconds = 4 }
$st += Step 'mark' @{ label = 'reload es2 on' }
$st += Step 'restart' @{ label = 'es2 on'; timeoutSec = 120 }
$st += Step 'wait' @{ seconds = 10 }; $st += Step 'mark' @{ label = 'leg2 es2 on' }; $st += Step 'wait' @{ seconds = 50 }; $st += Step 'mark' @{ label = 'end' }
Set-Schedule $es $st
$sc['emptyskip2'] = New-Scenario 'emptyskip2' `
  'EmptySkip v2 ([RtMeasure] EmptySkip2, live): render-thread ABBA 12 x 45 s, GPU blocks 8 x 30 s (vb spread cascade_ms), one shot per state (PILOT CHECK), a mission restart with the skip on. Report: skips/frame, read-back copies/frame, watch gaps, latches. Pass: render-thread gain >= 0.2 ms, 0 latches, GPU read-back cost <= 0.05 ms. Kill: any latch (false empty) or image difference.' `
  'Scenes without terrain shadow cascades in view; the image check is the pilot''s (shots), not automatic.' `
  @{ RtMeasure = @{ EmptySkip2 = '0'; LogSec = '5' }; D3D = @{ BillboardVbSpreadTiming = '0'; BillboardVbSpreadLogSec = '5' } } @($es) @('1 DCS start, 1 mission restart', '[RtMeasure] EmptySkip2 switched live')

# ---- 3 a2slots: 3 DCS starts (A, B, C; B in the middle) ------------------------------------------------------------------
# OFXR's keys are read at the session's start: one start per arm. Auto factor + adaptive cadence (patch 0160 needs
# adaptive_frame_gen=1 and adaptive_cadence=1; the app writes adaptive_cadence only at Auto with adaptive cadence on),
# [Contract] Enable=1 and [ofxr] frame_contract=1 in every arm (the content-time records a=1 / a=3). 6 x 50 s windows.
$a2 = @()
foreach ($x in @(@('a2_a', '1', '0'), @('a2_b', '1', '1'), @('a2_c', '0', '0'))) {
  $a = New-Arm $x[0] @{ ofxr = [pscustomobject]@{ free_cadence = $x[1]; free_cadence_slots = $x[2] } }
  $w = $x[0].Substring(3)
  Set-Schedule $a (@(Lead) + @(Win 6 "a2 $w" 50) + @(Step 'mark' @{ label = 'end' })); $a2 += $a
}
$sc['a2slots'] = New-Scenario 'a2slots' `
  'A2 free cadence slots, 3 DCS starts (A free_cadence=1, B free_cadence=1 + free_cadence_slots=1, C today free_cadence=0), Auto factor with adaptive cadence, [Contract] Enable=1 + [ofxr] frame_contract=1, 6 x 50 s windows each. Pass: B fps within 2 % of A, B step sd (record 41 a=3) <= 0.9 x C, B late and repeats <= 1.1 x A. Kill: B step sd >= C, fps < A - 3 %, repeats > 1.25 x A. PILOT CHECK separate.' `
  'Judder the pilot sees (separate PILOT CHECK); C and A have no per-refresh record: C''s step sd is judder.py''s model of C''s own log (today variant).' `
  @{ Contract = @{ Enable = '1' } } $a2 @('3 DCS starts', 'OFXR keys per start in the flown copy')
$sc['a2slots'].ofxr = [pscustomobject]@{ adaptive_frame_gen = '1'; adaptive_cadence = '1'; frame_contract = '1' }
$sc['a2slots'].profileOverrides | Add-Member -NotePropertyName frameGen -NotePropertyValue 'Nvidia' -Force
$sc['a2slots'].profileOverrides | Add-Member -NotePropertyName frameGenFactor -NotePropertyValue 0 -Force
$sc['a2slots'].profileOverrides | Add-Member -NotePropertyName frameGenAdaptiveCadence -NotePropertyValue $true -Force
$sc['a2slots'].profileOverrides | Add-Member -NotePropertyName neuralRendering -NotePropertyValue $true -Force

# ---- 4 a1worker: 4 DCS starts (off, on, on, off) ---------------------------------------------------------------------------
# Cheeky reads DcsTransportWorker once at its init: one start per arm, ABBA across starts. Each: 5 x 40 s windows, a
# mission restart (the "mission switch": deferred done waiters across a load), 2 x 40 s windows after the new FLY.
$a1 = @()
foreach ($x in @(@('a1_off1', '0'), @('a1_on1', '1'), @('a1_on2', '1'), @('a1_off2', '0'))) {
  $w = $(if ($x[1] -eq '1') { 'on' } else { 'off' })
  $a = New-Arm $x[0] @{ cheekyIni = [pscustomobject]@{ DcsTransportWorker = $x[1] } }
  $st = @(Lead) + @(Win 5 "a1 $w" 40) + @(Step 'mark' @{ label = "reload a1 $w" }) + @(Step 'restart' @{ label = "a1 $w"; timeoutSec = 120 })
  $st += Step 'wait' @{ seconds = 10 }; $st += @(Win 2 "a1 $w" 40 6); $st += Step 'mark' @{ label = 'end' }
  Set-Schedule $a $st; $a1 += $a
}
$sc['a1worker'] = New-Scenario 'a1worker' `
  'A1 Cheeky DcsTransportWorker (read at Cheeky''s init): 4 DCS starts off on on off (ABBA across starts), 5 x 40 s windows, a mission restart, 2 x 40 s windows. Pass: engaged line, render thread -0.5 ms or better, GPU frame time (OFXR gpu p90) <= +0.2 ms, hitches <= baseline. Kill: a hang (deferred done waiter gave up), "stopped for this session", gain < 0.3 ms.' `
  'The DLSS 5 toggle LIVE_PLAN asks for (no verified scripted path: the pilot does it); a visible difference in the focus view (PILOT CHECK); forest scenes other than this mission.' `
  @{} $a1 @('4 DCS starts, 1 mission restart each', 'Cheeky DcsTransportWorker in the deployed Cheeky ini per start (written back after each flight)')

# ---- write, playlist, plan2.json --------------------------------------------------------------------------------------
$order = @('vbpin', 'emptyskip2', 'a2slots', 'a1worker')
$items = @(); $pi = @(); $total = 0.0
foreach ($n in $order) {
  $s = $sc[$n]
  $f = Join-Path $b2 "$n.json"; [IO.File]::WriteAllText($f, ($s | ConvertTo-Json -Depth 20), $Utf8)
  $arms = @($s.arms | ForEach-Object { [pscustomobject]@{ name = $_.name; seconds = [int]$_.seconds; flightSeconds = [int]$_.estSeconds; fgMode = $s.fgMode } })
  $min = 0.0; foreach ($a in $arms) { $min += ($a.flightSeconds + $StartSec) / 60.0 }
  $total += $min
  $items += [ordered]@{ name = $n; file = "block2\$n.json"; arms = @($arms); starts = $arms.Count; minutes = [Math]::Round($min, 1); measures = $s.measures }
  $pi += [ordered]@{ scenario = $f; arms = ($s.flyOrder -join ','); label = $n }
}
$total += ($order.Count - 1) * 0.5 + 4    # ready check between items (15-60 s, ~0.5 min) + backup, prep, finish
$starts = ($items | ForEach-Object { $_.starts } | Measure-Object -Sum).Sum
[IO.File]::WriteAllText((Join-Path $b2 'playlist.json'), ([ordered]@{ items = $pi; pauseSec = 60; readyMinSec = 15; keepGoing = $true } | ConvertTo-Json -Depth 6), $Utf8)
$plan = [ordered]@{ generated = (Get-Date).ToString('s'); generator = 'gen-block2.ps1'; placeholders = @('@@PAYLOAD@@', '@@ENGINE_INI@@', '@@REPO@@', '@@HEAVY_MISSION@@')
  blocks = [ordered]@{ block2 = [ordered]@{ items = $items; starts = $starts; minutes = [Math]::Round($total) } } }
[IO.File]::WriteAllText((Join-Path $Live 'plan2.json'), ($plan | ConvertTo-Json -Depth 8), $Utf8)
foreach ($it in $items) { Write-Host ("  {0,-11} {1} start(s), ~{2} min" -f $it.name, $it.starts, $it.minutes) }
Write-Host ("block2: {0} items, {1} DCS starts, about {2} min -> {3}" -f $items.Count, $starts, [Math]::Round($total), (Join-Path $Live 'plan2.json'))
