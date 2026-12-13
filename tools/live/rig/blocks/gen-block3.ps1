#Requires -Version 7
# Block 3 (2026-12-08): the refly block after block 2 (PLAN.md "Block 2 flown", refly list, and the review of blocks 1-2).
# Writes JSON only; starts nothing; no DCS, no GPU. Same rig, runner and template as blocks 1-2.
#   pwsh -NoProfile -File gen-block3.ps1 [-Repo <checkout with tools\bench\rigplan.py>]
# Output (next to this script):
#   block3\<item>.json      the scenarios (placeholders kept)
#   block3\playlist.json    every item in the flown order (run-block3.ps1 flies a subset with -Only)
#   plan3.json              items, arms, starts, estimated minutes; "optional" items (a1worker since 2026-12-09) are left out by
#                           run-block3.ps1 unless asked for (-WithA1Worker)
# Placeholders as blocks 1-2: @@PAYLOAD@@, @@ENGINE_INI@@, @@REPO@@, @@HEAVY_MISSION@@ (the heavy Germany mission).
# Missions: vbpin, emptyskip2, a1worker, a1live fly the heavy mission (as block 2). a2slots flies the F-16 low
#   flight (census_germany_low.miz): the only scene seen between the 2X and 3X caps (block 1 fardepth: 2X 91 %, 3X 9 %,
#   44.9 fps; the ramp and the heavy mission sit at the 3X cap in every arm, so A2 cannot show a cadence gain there).
#   fardepth flies the low flight (F-16 HUD, rigplan --mission2); trim2 and exitcheck the F-4E ramp (block 1's trim scene).
# Items, in the flown order:
#   vbpin       2 starts, as block 2 but 8 ABBA pairs (16 x 45 s) of render thread per start (review (f)).
#   a2slots     6 starts A B C C B A (a2_a1, a2_b1, a2_c1, a2_c2, a2_b2, a2_a2): matched pairs against the clock-time
#               drift, today's behaviour C (free_cadence 0) inside the design (claims audit 2026-12-08; a2c removed).
#   a1worker    OPTIONAL since 2026-12-09 (-WithA1Worker; cannot reach its criterion, MDE ~2.3 ms): 2 starts ON then OFF (a1_on3, a1_off3): with block 2's OFF ON ON OFF the pooled order is balanced.
#   a1live      1 start, DcsTransportWorker switched LIVE (Cheeky's live INI reload: dcs_live_reload.hpp lists it as a
#               live key, "read per evaluation"): 12 x 40 s ABBA in one start, through the rig's new 'cheekyini' step.
#   emptyskip2  flies since 2026-12-09 (was optional; the watch fix 677ace1a is in trial r9): as block 2.
#   fardepth    rigplan.py's plan_fardepth (f7-integ: a window shot AND an OpenXR capture after each of 3 shots).
#   trim2       2 starts: control (no trim) then trim at FLY +180 s (DCS frees ~2.4-2.8 GB itself at FLY +50..80 s).
#   exitcheck   3 starts (exit_1..3), the ramp, nothing switched, then the rig's normal exit (CloseMainWindow).
# Every scenario: keepDcsFront true (pilot 2026-12-08: the rig keeps DCS in front; no other input).
# plan3.json items carry "requires": the commits (and a DLL string) the verdict needs (rig audit I1, run-block1.ps1).
# Every scenario: profileOverrides freeVram=false and lowerMonitor=false (the user's rule for test flights).
param([string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ')
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$A = Split-Path (Split-Path $Live -Parent) -Parent        # ...\artifacts
$tplPath = Join-Path $Live 'template.json'
$rigplan = Join-Path $Repo 'tools\bench\rigplan.py'
$Ramp = Join-Path $A 'gpu-review\live\missions\census_f4_germany_f2.miz'
$Low = Join-Path $A 'gpu-review\live\missions\census_germany_low.miz'
foreach ($f in $tplPath, $rigplan, $Ramp, $Low) { if (-not (Test-Path -LiteralPath $f)) { throw "missing: $f" } }
$Utf8 = New-Object Text.UTF8Encoding($false)
$RestartSec = 60          # estimate of one mission restart: the load, the new FLY, awake
$StartSec = 270           # the rig formula per DCS start (launch, prep, close), as blocks 1-2

function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in $More.Keys) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function Lead { @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
    (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 })) }
function Win([int]$N, [string]$Words, [int]$Sec, [int]$From = 1) { foreach ($k in $From..($From + $N - 1)) { Step 'mark' @{ label = "win $k $Words" }; Step 'wait' @{ seconds = $Sec } } }
function Eng([string]$Sec, [hashtable]$Set) { $o = [ordered]@{}; foreach ($k in $Set.Keys) { $o[$k] = [string]$Set[$k] }; Step 'engineini' @{ section = $Sec; set = $o } }
# as gen-block2.ps1: sequential "at" per leg, seconds = the last leg's length, estSeconds = every leg + restarts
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
function Set-TestFlags($s) {   # the user's rule for test flights: no Free VRAM, no monitor mode switch
  $s.profileOverrides | Add-Member -NotePropertyName freeVram -NotePropertyValue $false -Force
  $s.profileOverrides | Add-Member -NotePropertyName lowerMonitor -NotePropertyValue $false -Force
  foreach ($a in @($s.arms)) { if ($a.profileOverrides) { $a.profileOverrides | Add-Member -NotePropertyName freeVram -NotePropertyValue $false -Force; $a.profileOverrides | Add-Member -NotePropertyName lowerMonitor -NotePropertyValue $false -Force } }
  # pilot decision 2026-12-08: in block 3 the rig keeps DCS in front during the flight (the pilot leaves the PC alone)
  $s | Add-Member -NotePropertyName keepDcsFront -NotePropertyValue $true -Force
}
function New-Scenario([string]$Name, [string]$Measures, [string]$CannotJudge, [hashtable]$Extra, [object[]]$Arms, [string[]]$Side, [string]$Mission = '@@HEAVY_MISSION@@') {
  $s = Get-Content -LiteralPath $tplPath -Raw | ConvertFrom-Json
  $s.name = $Name; $s.measures = $Measures; $s.cannotJudge = $CannotJudge; $s.mission = $Mission
  foreach ($a in $Arms) { $a.mission = $Mission }
  # the pilot profile as is (FG foveated by the rig's fgMode, DLSS 5 as the pilot has it), developer payload and ini
  $s.profileOverrides.PSObject.Properties.Remove('frameGen'); $s.profileOverrides.PSObject.Properties.Remove('neuralRendering')
  $pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' }; D3D = [ordered]@{ SmallExactLogSec = '2' } }
  foreach ($sec in $Extra.Keys) { if (-not $pre.Contains($sec)) { $pre[$sec] = [ordered]@{} }; foreach ($k in $Extra[$sec].Keys) { $pre[$sec][$k] = [string]$Extra[$sec][$k] } }
  $s.engineIniPre = [pscustomobject]$pre
  $s.sideEffects = @('DCS kept in front from FLY on (keepDcsFront, pilot 2026-12-08), no other input; rig autostart; simulated head and gaze; HoldPose; F2 then F1', 'pilot profile copy (freeVram off, lowerMonitor off), frame generation foveated', 'the pilot profile re-applied after') + $Side
  $s | Add-Member -NotePropertyName fgMode -NotePropertyValue 'foveated' -Force
  $s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
  $s | Add-Member -NotePropertyName arms -NotePropertyValue @($Arms) -Force
  $s | Add-Member -NotePropertyName flyOrder -NotePropertyValue @($Arms | ForEach-Object name) -Force
  $s.seconds = ($Arms | Measure-Object -Property seconds -Maximum).Maximum
  Set-TestFlags $s
  $s
}

$b3 = Join-Path $Live 'block3'
if (Test-Path -LiteralPath $b3) { Get-ChildItem -LiteralPath $b3 -Filter *.json | Remove-Item -Force }
New-Item -ItemType Directory -Force $b3 | Out-Null
$sc = [ordered]@{}; $optional = @('a1worker', 'vbpin', 'a1live', 'emptyskip2', 'exitcheck')   # method audit 2026-12-09: the first four are inside the factorial start (gen-factorial.ps1), exitcheck is folded into reading every start's exit state; they stay as FALLBACK items (run-block3.ps1 -WithFallback). Older: decided 2026-12-09: a1worker is left out (it cannot reach its criterion); emptyskip2 flies (was optional); a2c is gone (C is inside a2slots)

# ---- 1 vbpin: 2 DCS starts, 8 ABBA pairs each (review (f): exact lever, only "slower" kills) ------------------------------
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
$rtC = @(1..4 | ForEach-Object { 'c', 'a', 'a', 'c' }); $rtB = @(1..4 | ForEach-Object { 'b', 'cp', 'cp', 'b' })
$s1 = VbArm 'vbpin_c' 2 '272' $rtC @('c', 'a', 'a', 'c', 'c', 'a') @{ c = '272'; a = '0' }
$s2 = VbArm 'vbpin_b' 1 '0' $rtB @('b', 'cp', 'cp', 'b', 'b', 'cp') @{ b = '0'; cp = '272' }
$sc['vbpin'] = New-Scenario 'vbpin' `
  'VB pin (refly of block 2, which lost 2 of 4 pairs to the user being active on the PC). S1 (pin observe=2): render-thread ABBA C (spread 256 + BillboardPack 272) / A (BillboardPack 0), 16 x 45 s, then GPU blocks; S2 (pin=1 from the start): ABBA B (BillboardPack 0) / CP (BillboardPack 272 over pinned sources), 16 x 45 s, then GPU blocks. Exact lever (the pilot''s rule): kill only when B is slower than CP (CI above 0) or GPU per pass over +0.03 ms (CI above); faster with the CI below 0 passes.' `
  'Per-view GPU is the mean per timed pass execution; loads other than this mission.' `
  @{ RtMeasure = @{ EmptySkip2 = '0' } } @($s1, $s2) @('2 DCS starts', '[D3D] BillboardPinAtCreation 2 / 1 per start, BillboardPack switched live')

# ---- 2 a2slots: 6 DCS starts A B C C B A on the low flight ---------------------------------------------------------------
# fable strategy audit 2026-12-09 (fg.md c1 problem 2, sharpness): after the windows, 3 OpenXR captures of A2_CAP_FRAMES consecutive
# submissions (real and generated, as the eye gets them) 10 s apart on the held pose (HoldPose), the same FLY offsets in every
# start, tag "a2_<b|c>_<k>": the reader's fine-detail-retained check (B against C).
$A2CapFrames = 8
function A2Caps([string]$Word) { foreach ($k in 1..3) { Step 'mark' @{ label = "img $k" }; Step 'capture' @{ frames = $A2CapFrames; budget_mb = 800; tag = "a2_$($Word)_$k" }; Step 'wait' @{ seconds = 10 } } }
function A2Arm([string]$Name, [string]$Fc, [string]$Slots, [string]$Word) {
  $a = New-Arm $Name @{ ofxr = [pscustomobject]@{ free_cadence = $Fc; free_cadence_slots = $Slots } }
  Set-Schedule $a (@(Lead) + @(Win 6 "a2 $Word" 50) + @(A2Caps $Word) + @(Step 'mark' @{ label = 'end' })); $a
}
function Set-A2Keys($s) {
  $s.ofxr = [pscustomobject]@{ adaptive_frame_gen = '1'; adaptive_cadence = '1'; frame_contract = '1' }
  $s.profileOverrides | Add-Member -NotePropertyName frameGen -NotePropertyValue 'Nvidia' -Force
  $s.profileOverrides | Add-Member -NotePropertyName frameGenFactor -NotePropertyValue 0 -Force
  $s.profileOverrides | Add-Member -NotePropertyName frameGenAdaptiveCadence -NotePropertyValue $true -Force
  $s.profileOverrides | Add-Member -NotePropertyName neuralRendering -NotePropertyValue $true -Force
}
# claims audit (2026-12-08): today's behaviour C (free_cadence=0) inside the balanced design, A B C C B A, 6 starts; the
# optional a2c item is gone (run-block3.ps1 -WithA2C is a no-op). Mark labels: "win <k> a2 a" / "win <k> a2 b" /
# "win <k> a2 c" (k = 1..6 per start), then "end".
# method audit 2026-12-09 (c) item 5: C B B C, four starts (arm A dropped: the pilot chose "only the best implementation", PLAN.md:350)
$a2 = @((A2Arm 'a2_c1' '0' '0' 'c'), (A2Arm 'a2_b1' '1' '1' 'b'), (A2Arm 'a2_b2' '1' '1' 'b'), (A2Arm 'a2_c2' '0' '0' 'c'))
$sc['a2slots'] = New-Scenario 'a2slots' `
  'A2 free cadence slots, 4 DCS starts C B B C (B free_cadence=1 + free_cadence_slots=1; C free_cadence=0 = today''s behaviour; arm A dropped 2026-12-09) on the F-16 low flight (between the 2X and 3X caps), Auto factor with adaptive cadence, [Contract] Enable=1 + [ofxr] frame_contract=1, 6 x 50 s windows each. Judged per adjacent pair (C1/B1, B2/C2; the guards use C as the reference too); a criterion passes or kills only when both pairs agree. Pass: B fps within 2 % of A, B late and repeats <= 1.1 x A (count floor 20), B render thread <= A + 0.5 ms. Kill: fps < A - 3 %, repeats > 1.25 x A, render thread > A + 0.5 ms (both pairs). NO DATA without record 41 a=3 in B. Step sd: judder.py on C1/C2 gives the reference for B (B <= 0.9 x C passes, >= C kills). PILOT CHECK separate.' `
  'Judder the pilot sees (separate PILOT CHECK); scenes at a cadence cap.' `
  @{ Contract = @{ Enable = '1' } } $a2 @('4 DCS starts C B B C', 'OFXR keys per start in the flown copy') $Low
Set-A2Keys $sc['a2slots']
# a2scout (fg.md c1 problem 4): 3 minutes of arm C alone, same mission, pose and keys, flown BEFORE the four starts.
# run-block3.ps1 reads it and flies a2slots only when 2X and 3X each hold 15-85 % of the clean seconds (else the scene
# sits at a cadence cap: re-pick the scene, the 41 minutes would show nothing).
$scoutArm = New-Arm 'a2_scout' @{ ofxr = [pscustomobject]@{ free_cadence = '0'; free_cadence_slots = '0' } }
Set-Schedule $scoutArm (@(Lead) + @(Win 3 'a2 scout' 60) + @(Step 'mark' @{ label = 'end' }))
$sc['a2scout'] = New-Scenario 'a2scout' `
  'A2 scout: arm C (free_cadence=0, today''s adaptive cadence) alone for 3 x 60 s on the a2slots mission and pose. GO (fly a2slots) when 2X and 3X each hold 15-85 % of the clean seconds (OFXR cadence records); else STOP: the scene is pinned at a cadence, re-pick the scene.' `
  'Anything but the cadence mix.' `
  @{ Contract = @{ Enable = '1' } } @($scoutArm) @('1 DCS start (C keys)') $Low
Set-A2Keys $sc['a2scout']

# ---- 3 a1worker: 2 more cross-start arms (ON then OFF); a1live: ABBA inside one start --------------------------------------
$a1 = @()
foreach ($x in @(@('a1_on3', '1'), @('a1_off3', '0'))) {
  $w = $(if ($x[1] -eq '1') { 'on' } else { 'off' })
  $a = New-Arm $x[0] @{ cheekyIni = [pscustomobject]@{ DcsTransportWorker = $x[1] } }
  $st = @(Lead) + @(Win 5 "a1 $w" 40) + @(Step 'mark' @{ label = "reload a1 $w" }) + @(Step 'restart' @{ label = "a1 $w"; timeoutSec = 120 })
  $st += Step 'wait' @{ seconds = 10 }; $st += @(Win 2 "a1 $w" 40 6); $st += Step 'mark' @{ label = 'end' }
  Set-Schedule $a $st; $a1 += $a
}
$sc['a1worker'] = New-Scenario 'a1worker' `
  'A1 Cheeky DcsTransportWorker across starts: 2 more starts ON then OFF (block 2 flew OFF ON ON OFF), 5 x 40 s windows, a mission restart, 2 x 40 s windows; pooled with block 2''s arms (--block2-run). Window 1 of each start is dropped (warm-up). The launch-to-launch sd comes from the pooled starts (floor 1 ms while fewer than 5 starts per arm), not from G11''s lab variance. FG-cadence guard: an arm > 3 % off the median submissions per app frame is left out. The in-start ABBA (a1live) decides; this is the cross-check.' `
  'The DLSS 5 toggle (the pilot does it); a visible difference in the focus view (PILOT CHECK).' `
  @{} $a1 @('2 DCS starts, 1 mission restart each', 'Cheeky DcsTransportWorker in the deployed Cheeky ini per start (written back after each flight)')
$al = New-Arm 'a1live' @{ cheekyIni = [pscustomobject]@{ DcsTransportWorker = '0' } }
$st = @(Lead); $k = 0
foreach ($w in 'off', 'on', 'on', 'off', 'off', 'on', 'on', 'off', 'off', 'on', 'on', 'off', 'off', 'on', 'on', 'off') {   # review I6: 8 pairs (was 6)
  $k++; $st += Step 'cheekyini' @{ set = [ordered]@{ DcsTransportWorker = $(if ($w -eq 'on') { '1' } else { '0' }) } }
  $st += Step 'mark' @{ label = "block $k a1live $w" }; $st += Step 'wait' @{ seconds = 40 }
}
$st += Step 'mark' @{ label = 'end' }
Set-Schedule $al $st
$sc['a1live'] = New-Scenario 'a1live' `
  'A1 in one start: Cheeky DcsTransportWorker switched live (deployed Cheeky ini, Cheeky''s live reload applies it per evaluation), ABBA 12 x 40 s off on on off ... Confirmed per switch by Cheeky''s "DCS Control live reload: applied ... DcsTransportWorker" line and the "engaged" route line. Exact lever: kill when slower (CI above 0), GPU p90 over +0.2 ms, more hitches, a deferred done waiter gave up, or a watchdog "wait ended after >= 100 ms (worker idle)" (a defect); pass when faster with the CI below 0.' `
  'The DLSS 5 toggle; a visible difference in the focus view (PILOT CHECK); a switch Cheeky does not apply live in this build (then NO DATA).' `
  @{} @($al) @('1 DCS start', 'the deployed Cheeky ini rewritten during the flight (rig step cheekyini), written back after it')

# live-ready review I6 (2026-12-08): vbpin and a1live are exact levers read as non-inferiority (+0.3 ms, one-sided 95 % t,
# margin stated before the flight). With FG on (pair sd 0.52 ms, block 2) 8 pairs pass a true 0 only ~40 % of the time;
# with FG off (pair sd ~0.17 ms, G11 lab) ~99 %. Neither lever needs FG (vbpin: billboard VBs on the render thread;
# a1live: Cheeky's focus DLSS transport, run per rendered frame), so both fly with frame generation off.
foreach ($n in 'vbpin', 'a1live') {
  $sc[$n].profileOverrides | Add-Member -NotePropertyName frameGen -NotePropertyValue 'Off' -Force
  $sc[$n].fgMode = 'normal'
  $sc[$n].sideEffects = @($sc[$n].sideEffects | ForEach-Object { $_ -replace 'frame generation foveated', 'frame generation OFF (review I6: the lab noise)' })
}

# ---- 4 emptyskip2: as block 2 (flies since 2026-12-09; the watch fix 677ace1a is in trial r9) -----------------------------------------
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
  'EmptySkip v2 refly after the watch fix ([RtMeasure] EmptySkip2, live): render-thread ABBA 12 x 45 s, GPU blocks 8 x 30 s, one shot + one headset capture per state (PILOT CHECK), a mission restart with the skip on. INVALID while the watch still shows covered=0 (the lever is inert). Exact lever: kill on a latch, slower render thread (CI above 0), GPU read-back over 0.05 ms or an image difference.' `
  'Scenes without terrain shadow cascades in view; the image check is the pilot''s.' `
  @{ RtMeasure = @{ EmptySkip2 = '0'; LogSec = '5' }; D3D = @{ BillboardVbSpreadTiming = '0'; BillboardVbSpreadLogSec = '5' } } @($es) @('1 DCS start, 1 mission restart', '[RtMeasure] EmptySkip2 switched live')

# ---- 5 fardepth: rigplan.py's plan_fardepth (shots + OpenXR captures) -------------------------------------------------------
$tmp = Join-Path $b3 '_rigplan'; New-Item -ItemType Directory -Force $tmp | Out-Null
$o = & py -3 -I $rigplan fardepth --template $tplPath --out $tmp --repo '@@REPO@@' --profile pilot --holdpose --mission2 $Low 2>&1
if ($LASTEXITCODE -ne 0) { throw "rigplan fardepth failed: $o" }
$fd = Get-Content -LiteralPath (Join-Path $tmp 'fardepth.json') -Raw | ConvertFrom-Json
Remove-Item -LiteralPath $tmp -Recurse -Force
$caps = @($fd.arms[0].schedule | Where-Object { $_.do -eq 'capture' }).Count
if ($caps -ne 3) { throw "rigplan fardepth: $caps capture steps (3 expected: the f7-integ rigplan.py)" }
foreach ($ar in $fd.arms) {   # the estimate as the other items (rigplan's "seconds" = the flight)
  $ar | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int]$ar.seconds) -Force
}
Set-TestFlags $fd
$sc['fardepth'] = $fd

# ---- 6 trim2: control start then trim at FLY +180 s ------------------------------------------------------------------------
# Block 1's trim fired at FLY +70 s, on top of DCS's own release of ~2.4-2.8 GB at FLY +50..80 s (every control flight):
# a false PASS. Here the trim is at +180 s, where the controls are flat, and a no-trim start of the same schedule and
# mission gives the matched window (FLY + N .. + N + 10 s). The +2 s line must already show the drop.
$t2 = @()
foreach ($x in @(@('trim2_ctl', '0'), @('trim2_on', '180'))) {
  $a = New-Arm $x[0] @{ engineIniPre = [pscustomobject]@{ Dev = [pscustomobject]@{ TrimAfterFlySec = $x[1] } } }
  Set-Schedule $a (@(Lead) + @(Win 12 'trim2' 20) + @(Step 'mark' @{ label = 'end' })); $t2 += $a
}
$sc['trim2'] = New-Scenario 'trim2' `
  'H refly: one IDXGIDevice3::Trim on DCS''s device at FLY +180 s ([Dev] TrimAfterFlySec=180), after DCS''s own release at FLY +50..80 s; a control start without the trim, same mission and schedule (vram lines every 10 s). Pass: the +2 s line <= -100 MB and the +10 s drop minus the control''s change over the matched window <= -100 MB, no hitch. Kill: a hitch, or neither the +2 s line nor the net drop below -50 MB.' `
  'Whether the memory stays freed past +10 s under load; other scenes.' `
  @{} $t2 @('2 DCS starts (control, then trim)') $Ramp

# ---- 7 exitcheck: one start, the ramp, nothing switched, the normal exit ----------------------------------------------------
# claims audit (2026-12-08): 3 starts (block 2 crashed on 9 of 10 exits: one clean exit proves little), arms exit_1..3,
# mark labels "win <k> exit" (k = 1..4) then "end" in each
$exArms = @(foreach ($k in 1..3) { $ex = New-Arm "exit_$k" @{}; Set-Schedule $ex (@(Lead) + @(Win 4 'exit' 20) + @(Step 'mark' @{ label = 'end' })); $ex })
$sc['exitcheck'] = New-Scenario 'exitcheck' `
  'DCS exit check (Cheeky Shutdown1 fix): three starts on the F-4E ramp (exit_1..3), nothing switched, 80 s in F1 each, then the rig''s normal exit (CloseMainWindow, 90 s). PASS: in every start dcs.log ends with "=== Log closed.", no dcs.*.crash / .dmp in Saved Games\DCS\Logs between the start and the end + 3 min, and the rig did not kill DCS. The dcs.log-*.zip is written on every exit (not evidence).' `
  'Exits after other missions or after a mission restart; crashes outside DCS.exe.' `
  @{} $exArms @('3 DCS starts') $Ramp

# ---- write, playlist, plan3.json --------------------------------------------------------------------------------------
$order = @('a2scout', 'a2slots', 'fardepth', 'trim2', 'vbpin', 'a1worker', 'a1live', 'emptyskip2', 'exitcheck')   # default items first; the fallbacks last
# rig audit 2026-12-08 I1: the commits each verdict depends on. run-block1.ps1 FAILs a real run (WARN for -DryRun)
# unless each commit is an ancestor of the trial's manifest commit (git merge-base --is-ancestor, -Repo), and checks
# "string" in the deployed DLL ("dll": a path under files\components, or "cheeky" = the Cheeky variant the profile deploys).
# An item lists its own; later items add theirs here.
$cheekyFix = [ordered]@{ commit = '01e798a5'; what = 'Cheeky exit fix (NGX hooks pass every register argument, 5ded3d24) + A1 watchdog wording'; dll = 'cheeky'; string = 'the worker finished its queued work' }
$requires = @{
  exitcheck  = @($cheekyFix)
  a1live     = @($cheekyFix)
  a2scout    = @()
  a2slots    = @([ordered]@{ commit = '48af4407'; what = 'OFXR free cadence slots place every free pair (48af4407 lineage; 0211 is folded into 0210 in integ/f9-offline; no new string in the layer)' })
  emptyskip2 = @([ordered]@{ commit = '677ace1a'; what = 'EmptySkip2 write watch reaches coverage under the split filter'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'no covered check for' })
}
$items = @(); $pi = @(); $total = 0.0; $totalAll = 0.0; $nDef = 0
foreach ($n in $order) {
  $s = $sc[$n]
  $f = Join-Path $b3 "$n.json"; [IO.File]::WriteAllText($f, ($s | ConvertTo-Json -Depth 20), $Utf8)
  $arms = @($s.arms | ForEach-Object { [pscustomobject]@{ name = $_.name; seconds = [int]$_.seconds; flightSeconds = [int]$_.estSeconds; fgMode = $(if ($_.fgMode) { $_.fgMode } else { $s.fgMode }) } })
  $min = 0.0; foreach ($a in $arms) { $min += ($a.flightSeconds + $StartSec) / 60.0 }
  $opt = $n -in $optional
  $totalAll += $min; if (-not $opt) { $total += $min; $nDef++ }
  $items += [ordered]@{ name = $n; file = "block3\$n.json"; arms = @($arms); starts = $arms.Count; minutes = [Math]::Round($min, 1); optional = $opt; requires = @($(if ($requires.ContainsKey($n)) { $requires[$n] })); measures = $s.measures }
  $pi += [ordered]@{ scenario = $f; arms = ($s.flyOrder -join ','); label = $n }
}
$total += ($nDef - 1) * 0.5 + 4; $totalAll += ($order.Count - 1) * 0.5 + 4    # ready check between items + backup, prep, finish
$startsDef = ($items | Where-Object { -not $_.optional } | ForEach-Object { $_.starts } | Measure-Object -Sum).Sum
$startsAll = ($items | ForEach-Object { $_.starts } | Measure-Object -Sum).Sum
[IO.File]::WriteAllText((Join-Path $b3 'playlist.json'), ([ordered]@{ items = $pi; pauseSec = 60; readyMinSec = 15; keepGoing = $true } | ConvertTo-Json -Depth 6), $Utf8)
$plan = [ordered]@{ generated = (Get-Date).ToString('s'); generator = 'gen-block3.ps1'; rigplan = $rigplan; placeholders = @('@@PAYLOAD@@', '@@ENGINE_INI@@', '@@REPO@@', '@@HEAVY_MISSION@@')
  blocks = [ordered]@{ block3 = [ordered]@{ items = $items; starts = $startsDef; minutes = [Math]::Round($total); startsWithOptional = $startsAll; minutesWithOptional = [Math]::Round($totalAll) } } }
[IO.File]::WriteAllText((Join-Path $Live 'plan3.json'), ($plan | ConvertTo-Json -Depth 8), $Utf8)
foreach ($it in $items) { Write-Host ("  {0,-11} {1} start(s), ~{2} min{3}" -f $it.name, $it.starts, $it.minutes, $(if ($it.optional) { ' (optional)' })) }
Write-Host ("block3: {0} start(s), about {1} min without the optional items; {2} starts, about {3} min with them -> {4}" -f $startsDef, [Math]::Round($total), $startsAll, [Math]::Round($totalAll), (Join-Path $Live 'plan3.json'))
