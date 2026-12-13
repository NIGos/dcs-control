#Requires -Version 7
# refly (2026-12-09): fair, SHORT re-flights of the items today's tests closed or left open for TEST-DESIGN reasons
# (audit-2026-12-09\live-day-audit\AUDIT.md findings 3, 4, 7 and "Re-flights"; fardepth / a2 from today's 1238 / 1228 starts).
# No product rebuild: every item flies the trial-r9 package as it is (payload, Cheeky, OFXR). Writes JSON only; starts nothing.
#   pwsh -NoProfile -File gen-refly.ps1
# Output (next to this script): refly\<item>.json, planREFLY.json. Runner: run-refly.ps1 -Item <item>. Reader: readout_refly.py.
# Queue: fly-r9-refly.ps1 (a1live, vbpin, prefilter, fardepth, a2scout, then a2slots only when the scout says GO).
#
# Every ABBA item: lead (F2 15 s, F1 10 s), mark "settle" + 20 s, A/A "aa 1" / "aa 2" (2 x 45 s, key off), then blocks of
#   BLOCK_SEC with marks "block k off|on" in the pattern off on on off on off off on (each adjacent pair (1,2) (3,4) ... holds
#   one off and one on: N blocks = N/2 pairs, N/2 switches of the key... at least 8 switches per lever). The in-flight
#   watchdog (rig 'watchdog' step, readout_refly.py --early) sits right after the mark "block 3" (in its settle): FLY, fps,
#   capcheck on the A/A (verdict arms), the CPU-bound gate (vbpin / prefilter), the A/A agreement, the switch confirmations and
#   the engagement of blocks 1-2 (on engaged, off not).
# Items:
#   a1live     Cheeky DcsTransportWorker (live, Cheeky's live reload). Arm a1v = THE VERDICT: FG off, DLSS 5 on (Cheeky only
#              loads with it), heavy mission, 24 x 40 s = 12 pairs; then the image / latency sanity: worker 0 and 1, the same
#              offsets (mark "post v", 8 s, shot + 2-frame OpenXR capture). Arm a1fg = REPORT in the pilot FG regime (Nvidia auto
#              factor, adaptive cadence, DLSS 5) on the ramp: 8 x 40 s, headroom only (as lrpfg).
#   vbpin      THREE states (the pin is set at VB creation = mission load: not live). Arm vbpin_p (BillboardPinAtCreation=1):
#              S2 = pinned + BillboardPack 272 (off) vs S3 = pinned + BillboardPack 0 = spread hook out (on), 12 pairs: THE VERDICT
#              of the lever "vbpin on" as the factorial defined it. Arm vbpin_u (PinAtCreation=2, observe = not pinned): S1 =
#              BillboardPack 272 (off) vs spread only (on), 8 pairs: REPORT; the pin's own effect = S2 - S1 across the two starts
#              (REPORT, launch variance caveat) and the difference of the two in-start effects. CPU-bound regime: FG off, DLSS 5
#              OFF, heavy mission; the reader also gives the DCS GPU use change.
#   prefilter  BillboardPrefilterCache 0 / 1 (live) with vbpin OFF fixed (PinAtCreation=1, BillboardPack 272: the spread
#              per-draw hook, where the prefilter runs, stays in), 12 pairs, the vbpin regime.
#   fardepth   re-capture. Cause of today's NO DATA (HUD not in focus): census_germany_low switches DCS to an external view by
#              itself at ~FLY + 85 s (orbit.tsv camDist ~36 m in 1238 and 1228; Quad Views overlay coverage 0.68-0.91 % before,
#              0.00-0.03 % after); the simulated head pose (fixed 0,0) was not the cause. Now: capture 1 at ~FLY + 50 s, the
#              watchdog ~40 s later aborts when Quad Views' line after capture 1 says < 0.25 % of the focus view drawn by
#              overlays (or there is no such line), then F1 is re-asserted twice before capture 2 and again 35 s before capture 3.
#   a2scout    3 x 60 s of arm C on the F-4E RAMP (native ~41 fps forward, under the 45 fps 2X floor) with a simulated-head
#              program that alternates forward and 35 deg up every 10 s (the lighter sky view crosses the floor): the
#              adaptive cadence must move between 2X and 3X. rb3.r_a2scout unchanged (GO when 2X and 3X each hold 15-85 %).
#   a2slots    C B B C as block 3, on the scout's scene and head program; the 3 sharpness captures after the windows on a held
#              pose (simhead back to fixed 0,0). Flown only after a scout GO.
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$A = Split-Path (Split-Path $Live -Parent) -Parent        # ...\artifacts
$tplPath = Join-Path $Live 'template.json'
$Ramp = Join-Path $A 'gpu-review\live\missions\census_f4_germany_f2.miz'
$Low = Join-Path $A 'gpu-review\live\missions\census_germany_low.miz'
foreach ($f in $tplPath, $Ramp, $Low, (Join-Path $Live 'block3\fardepth.json'), (Join-Path $Live 'block3\a2scout.json'), (Join-Path $Live 'block3\a2slots.json')) { if (-not (Test-Path -LiteralPath $f)) { throw "missing: $f" } }
$Utf8 = New-Object Text.UTF8Encoding($false)
$StartSec = 270; $RunnerMin = 4; $PauseMin = 1
$BlockSec = 40; $AaSec = 45; $SettleLead = 20
$Pat = @('off', 'on', 'on', 'off', 'on', 'off', 'off', 'on')
$HeadAlt = 'mode=targets;targets=0,0|0,35;dwell_ms=10000;move_ms=500'   # a2: forward (heavy) / 35 deg up (light), 10 s each
$HeadFixed = 'mode=fixed;x=0;y=0'
$Reader = '@@LIVE@@\readout_refly.py'

function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in $More.Keys) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function Lead { @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
    (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 })) }
function F1Again([string]$Label) { Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = $Label } }
function Watchdog([string]$Item) { Step 'watchdog' @{ reader = $Reader; item = $Item } }
function Set-Schedule($Arm, [object[]]$Steps, [int]$Extra = 20) {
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
# KeyStep: engine key ([section] key) or the Cheeky ini ('cheeky')
function KeyStep($K, [string]$V) {
  if ($K.kind -eq 'cheeky') { Step 'cheekyini' @{ set = [ordered]@{ $K.key = $V } } } else { Step 'engineini' @{ section = $K.section; set = [ordered]@{ $K.key = $V } } }
}
# the ABBA body: preamble, N blocks, the watchdog after the mark "block 3"
function Abba($K, [int]$N, [string]$Item) {
  $cur = $K.off
  $o = @(Lead) + @(Step 'mark' @{ label = 'settle' }) + @(Step 'wait' @{ seconds = $SettleLead }) + @(KeyStep $K $K.off)
  foreach ($q in 1, 2) { $o += Step 'mark' @{ label = "aa $q" }; $o += Step 'wait' @{ seconds = $AaSec } }
  for ($i = 1; $i -le $N; $i++) {
    $w = $Pat[($i - 1) % $Pat.Count]; $v = $(if ($w -eq 'on') { $K.on } else { $K.off })
    if ($v -ne $cur) { $o += KeyStep $K $v; $cur = $v }
    $o += Step 'mark' @{ label = "block $i $w" }
    if ($i -eq 3) { $o += Watchdog $Item }
    $o += Step 'wait' @{ seconds = $BlockSec }
  }
  if ($cur -ne $K.off) { $o += KeyStep $K $K.off }
  $o
}
$common = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' }; D3D = [ordered]@{ SmallExactLogSec = '2' } }
function New-Scenario([string]$Name, [string]$Measures, [string]$CannotJudge, [hashtable]$Pre, [object[]]$Arms, [string[]]$Side, [string]$Mission) {
  $s = Get-Content -LiteralPath $tplPath -Raw | ConvertFrom-Json
  $s.name = $Name; $s.measures = $Measures; $s.cannotJudge = $CannotJudge; $s.mission = $Mission
  $s.profileOverrides.PSObject.Properties.Remove('frameGen'); $s.profileOverrides.PSObject.Properties.Remove('neuralRendering')   # per arm
  $ini = $common | ConvertTo-Json -Depth 5 | ConvertFrom-Json -AsHashtable
  foreach ($sec in $Pre.Keys) { if (-not $ini.Contains($sec)) { $ini[$sec] = [ordered]@{} }; foreach ($kk in $Pre[$sec].Keys) { $ini[$sec][$kk] = [string]$Pre[$sec][$kk] } }
  $s.engineIniPre = [pscustomobject]$ini
  $s.sideEffects = @('DCS kept in front from FLY on (keepDcsFront), no other input; simulated head and gaze; HoldPose', 'pilot profile copy (freeVram off, lowerMonitor off)', 'the pilot profile re-applied after') + $Side
  $s | Add-Member -NotePropertyName fgMode -NotePropertyValue 'normal' -Force
  $s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
  $s | Add-Member -NotePropertyName arms -NotePropertyValue @($Arms) -Force
  $s | Add-Member -NotePropertyName flyOrder -NotePropertyValue @($Arms | ForEach-Object name) -Force
  $s.seconds = ($Arms | Measure-Object -Property seconds -Maximum).Maximum
  Set-TestFlags $s
  $s
}
function Arm([string]$Name, [string]$Mission, [hashtable]$Prof, [hashtable]$More) {
  $a = [ordered]@{ name = $Name; options = @($false); mission = $Mission; seconds = 0; schedule = @(); fgMode = 'normal'; profileOverrides = [pscustomobject]$Prof }
  foreach ($k in $More.Keys) { $a[$k] = $More[$k] }
  [pscustomobject]$a
}
$ProfCpu = @{ frameGen = 'Off'; neuralRendering = $false }                        # vbpin / prefilter: FG off, DLSS 5 OFF (CPU-bound)
$ProfA1 = @{ frameGen = 'Off'; neuralRendering = $true }                           # a1live verdict: FG off, DLSS 5 on (Cheeky loads)
$ProfFg = @{ frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; neuralRendering = $true }   # the pilot FG regime
$sc = [ordered]@{}; $info = [ordered]@{}

# ---- a1live ---------------------------------------------------------------------------------------------------------------
$kA1 = [pscustomobject]@{ kind = 'cheeky'; key = 'DcsTransportWorker'; off = '0'; on = '1' }
$st = @(Abba $kA1 24 'a1live')
foreach ($v in '0', '1') {   # the image / latency sanity: the same offsets after "post v" in both states
  $st += KeyStep $kA1 $v; $st += Step 'mark' @{ label = "post $v" }; $st += Step 'wait' @{ seconds = 8 }
  $st += Step 'shot' @{ name = "a1live_post_$v" }; $st += Step 'capture' @{ frames = 2; budget_mb = 400; tag = "a1live_post_$v" }; $st += Step 'wait' @{ seconds = 4 }
}
$st += KeyStep $kA1 '0'; $st += Step 'mark' @{ label = 'end' }
$a1v = Arm 'a1v' '@@HEAVY_MISSION@@' $ProfA1 @{ cheekyIni = [pscustomobject]@{ DcsTransportWorker = '0' } }; Set-Schedule $a1v $st
$a1f = Arm 'a1fg' $Ramp $ProfFg @{ cheekyIni = [pscustomobject]@{ DcsTransportWorker = '0' } }; Set-Schedule $a1f (@(Abba $kA1 8 'a1live') + @(Step 'mark' @{ label = 'end' }))
$sc['a1live'] = New-Scenario 'a1live' `
  'refly a1live (AUDIT F4: 3 switches were too few). Cheeky DcsTransportWorker switched live in one start. a1v (VERDICT): FG off, DLSS 5 on, heavy mission, A/A 2 x 45 s then 24 x 40 s = 12 ABBA pairs; endpoint the frame interval. GO: one-sided 95 % upper bound of ON - OFF < 0; PASS (non-inferior): upper < +0.15 ms; KILL: lower bound > 0 or a "deferred done waiter gave up" / worker stopped line; INVALID: A/A |diff| > 0.50 ms, A/A capped, a switch not confirmed (Cheeky "live reload: applied"), ON block without worker evaluations or OFF block with them. Then the image / latency sanity at the same offsets (worker 0 / 1): shots + captures for the pilot. a1fg (REPORT): pilot FG regime on the ramp, 8 x 40 s, headroom only.' `
  'The DLSS 5 toggle; scenes other than the heavy mission; the frame interval under the FG cap (a1fg reports headroom only).' `
  @{} @($a1v, $a1f) @('2 DCS starts (a1v heavy, a1fg ramp)', 'the deployed Cheeky ini rewritten during the flight (rig step cheekyini), written back after it', 'a1v: 2 shots + 2 OpenXR captures (worker 0 / 1)') '@@HEAVY_MISSION@@'
$info['a1live'] = @{ arms = @(@{ name = 'a1v'; regime = 'FG off, DLSS 5 on, heavy (verdict, 12 pairs)' }, @{ name = 'a1fg'; regime = 'pilot FG, ramp (headroom REPORT, 4 pairs)' }); key = $kA1
  requires = @(@{ what = 'Cheeky live key DcsTransportWorker'; dll = 'cheeky'; string = 'DcsTransportWorker' }, @{ what = 'the worker''s engagement line'; dll = 'cheeky'; string = 'focus evaluations off the render thread' }) }

# ---- vbpin: three states over two starts --------------------------------------------------------------------------------------
$kPack = [pscustomobject]@{ kind = 'engine'; section = 'D3D'; key = 'BillboardPack'; off = '272'; on = '0' }
$vbPre = @{ D3D = @{ BillboardVbSpread = '256'; BillboardPack = '272'; BillboardVbSpreadTiming = '0'; BillboardVbSpreadLogSec = '5'; BillboardPrefilterCache = '0' }; RtMeasure = @{ EmptySkip2 = '0'; LogSec = '5' } }
$vp = Arm 'vbpin_p' '@@HEAVY_MISSION@@' $ProfCpu @{ engineIniPre = [pscustomobject]@{ D3D = [pscustomobject]@{ BillboardPinAtCreation = '1' } } }
Set-Schedule $vp (@(Abba $kPack 24 'vbpin') + @(Step 'mark' @{ label = 'end' }))
$vu = Arm 'vbpin_u' '@@HEAVY_MISSION@@' $ProfCpu @{ engineIniPre = [pscustomobject]@{ D3D = [pscustomobject]@{ BillboardPinAtCreation = '2' } } }
Set-Schedule $vu (@(Abba $kPack 16 'vbpin') + @(Step 'mark' @{ label = 'end' }))
$sc['vbpin'] = New-Scenario 'vbpin' `
  'refly vbpin (AUDIT F3: the factorial was GPU-bound under DLSS 5, and "vbpin on" there = pack off). CPU-bound regime: FG off, DLSS 5 off, heavy mission; capcheck and the perf "verdict=" CPU share (>= 0.60 of the A/A seconds) gate it. Three states: vbpin_p (BillboardPinAtCreation=1) S2 pinned + BillboardPack 272 (off) vs S3 pinned + BillboardPack 0 = spread per-draw hook out (on), 24 x 40 s = 12 pairs: THE VERDICT. GO: one-sided 95 % upper bound of ON - OFF frame interval < 0; PASS: upper < +0.15 ms; KILL: lower bound > 0; INVALID: A/A |diff| > 0.50 ms, capped, not CPU-bound, a switch not confirmed ("ini reloaded"), an ON block with the hook in or an OFF block with it out. vbpin_u (PinAtCreation=2, observe) S1 BillboardPack 272 vs spread only, 16 x 40 s = 8 pairs: REPORT; the pin''s own effect S2 - S1 across the two starts (REPORT, launch variance). The DCS GPU use change is reported for both.' `
  'The pin alone inside one start (set at mission load); scenes other than the heavy mission; the pilot''s DLSS 5 regime (GPU-bound: AUDIT F3).' `
  $vbPre @($vp, $vu) @('2 DCS starts (vbpin_p, vbpin_u), heavy mission', '[D3D] BillboardPinAtCreation 1 / 2 per start, BillboardPack switched live (272 / 0)', 'DLSS 5 off (neuralRendering false), frame generation off') '@@HEAVY_MISSION@@'
$info['vbpin'] = @{ arms = @(@{ name = 'vbpin_p'; regime = 'FG off, DLSS 5 off, heavy, pinned: S3 vs S2 (verdict, 12 pairs)' }, @{ name = 'vbpin_u'; regime = 'FG off, DLSS 5 off, heavy, not pinned: spread-only vs S1 (REPORT, 8 pairs)' }); key = $kPack
  requires = @(@{ what = 'pin at creation key'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'BillboardPinAtCreation' }, @{ what = 'the hook state line'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'vb pin: spread per-draw hook' }) }

# ---- prefilter ---------------------------------------------------------------------------------------------------------------
$kPf = [pscustomobject]@{ kind = 'engine'; section = 'D3D'; key = 'BillboardPrefilterCache'; off = '0'; on = '1' }
$pf = Arm 'prefilter' '@@HEAVY_MISSION@@' $ProfCpu @{ engineIniPre = [pscustomobject]@{ D3D = [pscustomobject]@{ BillboardPinAtCreation = '1' } } }
Set-Schedule $pf (@(Abba $kPf 24 'prefilter') + @(Step 'mark' @{ label = 'end' }))
$sc['prefilter'] = New-Scenario 'prefilter' `
  'refly prefilter (AUDIT F7: engaged only with vbpin off). BillboardPrefilterCache 0 / 1 live with vbpin OFF fixed (PinAtCreation=1, BillboardPack 272: the spread per-draw hook stays in), the vbpin regime (FG off, DLSS 5 off, heavy, CPU-bound gate), A/A + 24 x 40 s = 12 pairs. Criteria as vbpin: GO upper < 0, PASS upper < +0.15 ms, KILL lower > 0, INVALID as vbpin with the engagement "size cache 4-way + size-cache hits" in ON and not in OFF.' `
  'Scenes other than the heavy mission; the pilot''s DLSS 5 regime.' `
  $vbPre @($pf) @('1 DCS start, heavy mission', '[D3D] BillboardPrefilterCache switched live (0 / 1), BillboardPack 272 fixed', 'DLSS 5 off (neuralRendering false), frame generation off') '@@HEAVY_MISSION@@'
$info['prefilter'] = @{ arms = @(@{ name = 'prefilter'; regime = 'FG off, DLSS 5 off, heavy, pack 272 (verdict, 12 pairs)' }); key = $kPf
  requires = @(@{ what = 'prefilter cache key'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'BillboardPrefilterCache' }, @{ what = 'the prefilter line'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'vb spread prefilter' }) }

# ---- fardepth -----------------------------------------------------------------------------------------------------------------
$fd = Get-Content -LiteralPath (Join-Path $Live 'block3\fardepth.json') -Raw | ConvertFrom-Json
$fa = $fd.arms[0]
$st = @(Lead) + @(Step 'mark' @{ label = 'fd on' }) + @(Step 'wait' @{ seconds = 10 })
$st += Step 'shot' @{ name = 'hud1' }; $st += Step 'capture' @{ frames = 2; budget_mb = 400; tag = 'hud1' }
$st += Step 'wait' @{ seconds = 40 }                       # Quad Views writes its overlay coverage every 30 s: one line after capture 1
$st += Step 'mark' @{ label = 'fdcheck 1' }; $st += Watchdog 'fardepth'
$st += F1Again 'F1 again'; $st += Step 'wait' @{ seconds = 13 }; $st += F1Again 'F1 again'; $st += Step 'wait' @{ seconds = 35 }
$st += Step 'shot' @{ name = 'hud2' }; $st += Step 'capture' @{ frames = 2; budget_mb = 400; tag = 'hud2' }
$st += Step 'wait' @{ seconds = 30 }; $st += F1Again 'F1 again'; $st += Step 'wait' @{ seconds = 35 }
$st += Step 'shot' @{ name = 'hud3' }; $st += Step 'capture' @{ frames = 2; budget_mb = 400; tag = 'hud3' }
$st += Step 'wait' @{ seconds = 40 }; $st += Step 'mark' @{ label = 'end' }
Set-Schedule $fa $st
$fd.seconds = $fa.seconds
$fd.measures = 'refly fardepth: Far depth overlay mask (FarDepthOverlayMask=1) on the F-16 low flight, 3 window shots + OpenXR captures with the HUD in a focus view. Today''s NO DATA: DCS switches to an external view by itself at ~FLY + 85 s on this mission (orbit.tsv), so captures 2-3 showed no HUD (Quad Views overlay coverage 0.00-0.03 %); the simulated head (fixed 0,0) was not the cause. Capture 1 at ~FLY + 50 s; the watchdog ABORTs when Quad Views'' coverage line after capture 1 is < 0.25 % (or missing); F1 re-asserted before captures 2 and 3. Verdict rb3.r_fardepth unchanged: PILOT CHECK when the HUD was in a focus view in >= 2 of 3 complete captures.'
Set-TestFlags $fd
$sc['fardepth'] = $fd
$info['fardepth'] = @{ arms = @(@{ name = 'fardepth'; regime = 'pilot FG foveated, DLSS as pilot, F-16 low flight' }); key = $null
  requires = @(@{ what = 'Far depth overlay mask key'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'FarDepthOverlayMask' }) }

# ---- a2scout / a2slots on the ramp with the alternating head ------------------------------------------------------------------
function Win([int]$N, [string]$Words, [int]$Sec, [string]$Item, [int]$WdAfter) {
  $o = @(); foreach ($k in 1..$N) { $o += Step 'mark' @{ label = "win $k $Words" }; if ($k -eq $WdAfter) { $o += Watchdog $Item }; $o += Step 'wait' @{ seconds = $Sec } }; $o
}
$s2 = Get-Content -LiteralPath (Join-Path $Live 'block3\a2scout.json') -Raw | ConvertFrom-Json
$s2.mission = $Ramp
foreach ($a in $s2.arms) { $a.mission = $Ramp; Set-Schedule $a (@(Lead) + @(Step 'simhead' @{ program = $HeadAlt }) + @(Win 3 'a2 scout' 60 'a2scout' 3) + @(Step 'simhead' @{ program = $HeadFixed }) + @(Step 'mark' @{ label = 'end' })) }
$s2.seconds = ($s2.arms | Measure-Object -Property seconds -Maximum).Maximum
$s2.measures = "refly a2scout: arm C (free_cadence 0) for 3 x 60 s on the F-4E RAMP with the simulated head alternating forward / 35 deg up every 10 s ($HeadAlt): today's low flight sat at 2X (native ~55-60 fps over the 45 fps floor) and the ramp forward at 3X (native ~41 fps). GO (fly a2slots) when 2X and 3X each hold 15-85 % of the clean seconds (rb3.r_a2scout, unchanged); else STOP."
Set-TestFlags $s2
$sc['a2scout'] = $s2
$s3 = Get-Content -LiteralPath (Join-Path $Live 'block3\a2slots.json') -Raw | ConvertFrom-Json
$s3.mission = $Ramp
foreach ($a in $s3.arms) {
  $w = $a.name.Substring(3, 1)
  $st = @(Lead) + @(Step 'simhead' @{ program = $HeadAlt }) + @(Win 6 "a2 $w" 50 'a2slots' 4) + @(Step 'simhead' @{ program = $HeadFixed }) + @(Step 'wait' @{ seconds = 5 })
  foreach ($k in 1..3) { $st += Step 'mark' @{ label = "img $k" }; $st += Step 'capture' @{ frames = 8; budget_mb = 800; tag = "a2_$($w)_$k" }; $st += Step 'wait' @{ seconds = 10 } }
  $st += Step 'mark' @{ label = 'end' }
  $a.mission = $Ramp; Set-Schedule $a $st
}
$s3.seconds = ($s3.arms | Measure-Object -Property seconds -Maximum).Maximum
$s3.measures = "refly a2slots: C B B C as block 3 (B free_cadence=1 + free_cadence_slots=1; C free_cadence=0), on the scout's scene: the F-4E ramp with the simulated head alternating forward / 35 deg up ($HeadAlt) through the 6 x 50 s windows, then the head held at 0,0 for the 3 sharpness captures (8 frames). Criteria rb3.r_a2 (unchanged)."
Set-TestFlags $s3
$sc['a2slots'] = $s3
$info['a2scout'] = @{ arms = @(@{ name = 'a2_scout'; regime = 'pilot FG adaptive, ramp, head alternating' }); key = $null; requires = @(@{ what = 'OFXR free cadence keys'; dll = 'ofxr\XR_APILAYER_XRFrameBridge_diagnostic.dll'; string = 'free_cadence' }) }
$info['a2slots'] = @{ arms = @($s3.arms | ForEach-Object { @{ name = $_.name; regime = 'pilot FG adaptive, ramp, head alternating' } }); key = $null; requires = @(@{ what = 'OFXR free cadence slots key'; dll = 'ofxr\XR_APILAYER_XRFrameBridge_diagnostic.dll'; string = 'free_cadence_slots' }) }

# ---- write ----------------------------------------------------------------------------------------------------------------------
$dir = Join-Path $Live 'refly'
New-Item -ItemType Directory -Force $dir | Out-Null
foreach ($n in $sc.Keys) { Remove-Item -LiteralPath (Join-Path $dir "$n.json") -Force -ErrorAction SilentlyContinue }   # the item files only (refly\last-<item>.json stays)
$items = @()
foreach ($n in $sc.Keys) {
  $s = $sc[$n]
  $f = Join-Path $dir "$n.json"; [IO.File]::WriteAllText($f, ($s | ConvertTo-Json -Depth 20), $Utf8)
  $arms = @(foreach ($x in $info[$n].arms) { $ar = @($s.arms | Where-Object { $_.name -eq $x.name })[0]; [ordered]@{ name = $x.name; seconds = [int]$ar.seconds; flightSeconds = [int]$ar.estSeconds; regime = $x.regime } })
  $min = (($arms | ForEach-Object { $_.flightSeconds + $StartSec }) | Measure-Object -Sum).Sum / 60.0 + $PauseMin * ($arms.Count - 1) + $RunnerMin
  $k = $info[$n].key
  $items += [ordered]@{ name = $n; file = "refly\$n.json"; arms = $arms; starts = $arms.Count; minutes = [Math]::Round($min, 1)
    key = $(if ($k) { [ordered]@{ kind = $k.kind; section = $k.section; key = $k.key; off = $k.off; on = $k.on } }); requires = @($info[$n].requires)
    maxStartMinutes = [Math]::Round((($arms | ForEach-Object { $_.flightSeconds } | Measure-Object -Maximum).Maximum + $StartSec) / 60.0, 1) }
  Write-Host ("  {0,-10} {1} start(s), ~{2:N1} min with the round ({3})" -f $n, $arms.Count, $min, (($arms | ForEach-Object { "$($_.name) $($_.flightSeconds) s" }) -join ', '))
}
$plan = [ordered]@{ generated = (Get-Date).ToString('s'); generator = 'gen-refly.ps1'; placeholders = @('@@PAYLOAD@@', '@@ENGINE_INI@@', '@@REPO@@', '@@LIVE@@', '@@HEAVY_MISSION@@')
  blockSec = $BlockSec; aaSec = $AaSec; order = @('a1live', 'vbpin', 'prefilter', 'fardepth', 'a2scout', 'a2slots')
  blocks = [ordered]@{ refly = [ordered]@{ items = $items; minutes = [Math]::Round((($items | ForEach-Object { $_.minutes }) | Measure-Object -Sum).Sum) } } }
[IO.File]::WriteAllText((Join-Path $Live 'planREFLY.json'), ($plan | ConvertTo-Json -Depth 10), $Utf8)
Write-Host "refly: $($items.Count) items, about $($plan.blocks.refly.minutes) min in all (a2slots only after a scout GO) -> $(Join-Path $Live 'planREFLY.json')"
