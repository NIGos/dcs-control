#Requires -Version 7
# Block 4 (2026-12-08, live-ready round): the items today's audits added, kept apart from block 3 (block 3 is already
# ~191 min). Writes JSON only; starts nothing; no DCS, no GPU. Same rig, runner and template as blocks 1-3.
#   pwsh -NoProfile -File gen-block4.ps1
# Output (next to this script):
#   block4\<item>.json      the scenarios (placeholders kept)
#   block4\playlist.json    every item in the flown order (run-block4.ps1 flies a subset with -Only)
#   plan4.json              items, arms, starts, estimated minutes, "requires", "optional", "clickFly"
# Plan entries: artifacts\audit-2026-12-08\live-ready\LIVE_READY.md (criteria, power, order); reader readout_block4.py.
# Items, in the flown order:
#   stereonr    integ-review m2: stereo DLSS 5 (no Quad Views, Foveated SR off, NR before upscaling on). Two starts on the
#               F-4E ramp, FG off: snr_new (Cheeky PeripheralDlaa=0, what the app writes now = the nr_in_place path) and
#               snr_old (PeripheralDlaa=1, the old hidden DLAA). 3 window shots + 3 OpenXR captures per start at the same
#               FLY offsets (byte / tile compare, the within-start pairs give the noise floor), 4 x 30 s windows (cost and
#               VRAM: report). snr_new carries the EdgeRepair parking check at its end (below).
#   edgepark    rides on snr_new: [DLSS] EdgeRepairLowLightLevel 1000 -> 100000 (the day scene, level ~0.03-0.2, counts
#               as low light: the gate opens, parked views unpark) -> 1000 (closes, re-park after 600 evaluations), twice.
#               Verdict from the "dlss repair: view N parked / unparked" lines (no flight of its own).
#   fsr         Foveated SR presets + Periphery 0.75: two starts on the low flight (GPU-bound), FG off, stereo + Foveated
#               SR (eye-tracked, gaze held at the centre): fsr_075 (the new default 0.75, presets centre DCS's / periphery
#               E) and fsr_020 (0.2, the old effective value). 3 shots + 3 captures (the pilot's look), 6 x 30 s windows
#               (cost: report). Optional third start fsr_mk (centre M, periphery K: presets created and running).
#   issue34     GitHub #34, redesigned 2026-12-09 (coordinator, after artifacts\audit-2026-12-08\issue34\FINDINGS.md item 1: the
#               user's ON medians are 11.8-12.0 ms = 1000/85, so his headset ran ABOVE 85 Hz; OFF had maxFPS 300): a 2 x 2,
#               engine module (ni = not installed, ao = installed with every part off, Developer mode OFF, the trial's own
#               payload) x DCS maxFPS (85 = the user's ON, 300 = his OFF), at the headset's own 90 Hz (no refresh switch).
#               8 starts, each factor balanced against drift: ao85 ni85 ni300 ao300 | ao300 ni300 ni85 ao85 (module ao at
#               positions 1 4 5 8, ni 2 3 6 7; cap 85 at 1 2 7 8, 300 at 3 4 5 6: both contrasts orthogonal to a linear trend).
#               Stereo (Quad Views off, review m6), FG off, DLSS 5 off. i34_ao as the user has it (review I4): Engine
#               Optimizations on, every part off, Developer mode OFF. That deploys the module only on a trial WITHOUT fix A
#               (21cee710): run-block1.ps1 refuses issue34 on a trial that has it (the round 5 `trial` package). Frame times
#               from ETW (DxgKrnl present packets of DCS.exe, two 15 s captures per start: PresentMon is not installed; the
#               source matched the perf lines in block 1's heavy flight, median 33.47 vs 33.3-33.5 ms). FLY by click
#               (-ClickFly): with the module absent there is no rig autostart, no orbit and no HoldPose, so both arms fly
#               the same way (no orbit, simulated head held by the capture layer).
#               Power: ~2700 intervals per start, so the sd of a 5 % share is ~0.4 points. Launch sd 0.132 ms (FG off, G11), so a
#               4-vs-4 contrast has sd 0.093 ms against the limits (module 0.5 / 0.3 ms, cap 0.4 / 0.2 ms); 4 starts (2 vs 2, sd
#               0.132) could not balance both factors against drift and would put the 0.2 / 0.3 ms limits at 1.5-2 sd.# Every scenario: keepDcsFront true; profileOverrides freeVram=false and lowerMonitor=false (the user's rule).
param([string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ',
  # fable 2026-12-09: issue34 on this PC. Stereo (the default, the scenario as flown) runs at ~71 fps with DCS maxFPS 300
  # (20261209-1849; stereo at 4556 x 4500 per eye is GPU-bound here), so the 85 cap never binds: INVALID by the reader's own
  # rule. Quad = the same starts with the app's bundled Quad Views (the pilot's values) instead of stereo, the only in-app
  # setting that lowers the GPU load without the module; the cap-300 start flies FIRST, so the watchdog's "under 0.9 x 90 Hz"
  # check ends an untestable round after one start. The cap-against-refresh mechanism is the runtime's, not the view count's.
  [ValidateSet('Stereo', 'Quad')][string]$I34Views = 'Stereo')
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$A = Split-Path (Split-Path $Live -Parent) -Parent        # ...\artifacts
$tplPath = Join-Path $Live 'template.json'
$Ramp = Join-Path $A 'gpu-review\live\missions\census_f4_germany_f2.miz'
$Low = Join-Path $A 'gpu-review\live\missions\census_germany_low.miz'
$Light = Join-Path $A 'dual-camera-review\live\missions\qvbench_pf_hamburg_fl270.miz'   # method audit 2026-12-09 (e): a LIGHT scene (high altitude) where stock DCS can hold 85+ fps, so the 85 cap can bind. UNVERIFIED: the reader's "too slow" INVALID rule protects (cap-300 starts under 0.9 x refresh)
foreach ($f in $tplPath, $Ramp, $Low, $Light) { if (-not (Test-Path -LiteralPath $f)) { throw "missing: $f" } }
$Utf8 = New-Object Text.UTF8Encoding($false)
$StartSec = 270           # the rig formula per DCS start (launch, prep, close), as blocks 1-3
$ClickSec = 30            # -ClickFly: finding and clicking FLY by image, focus (estimate)

function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in $More.Keys) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function Lead { @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
    (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 })) }
function Win([int]$N, [string]$Words, [int]$Sec, [int]$From = 1) { foreach ($k in $From..($From + $N - 1)) { Step 'mark' @{ label = "win $k $Words" }; Step 'wait' @{ seconds = $Sec } } }
# fable strategy audit 2026-12-09 (gpu-vram.md 3): the cost of a DLSS change is the DLSS pass's own GPU time. Each window asks for
# one suite run (the rig's 'suite' step = the app's StartSuite; [Suite] Quick=1 by default, so only the GpuPassTiming phase runs,
# 5 s) $SuiteAt (8) s after the mark (past the reader's 6 s settle): one "gpu passes:" table with the DLSSPass row per window.
# Only stereonr and fsr (their Pre adds [Suite] GpuPassTiming=1; NOT in $PreStd: issue34 has no developer ini).
$SuiteAt = 8
function WinSuite([int]$N, [string]$Words, [int]$Sec) { foreach ($k in 1..$N) { Step 'mark' @{ label = "win $k $Words" }; Step 'wait' @{ seconds = $SuiteAt }; Step 'suite' @{ label = "passes $k" }; Step 'wait' @{ seconds = $Sec - $SuiteAt } } }
# fable 2026-12-09 night (run 20261209-1750): [Suite] Quick=1 still runs "A/B: all engine optimizations" ([Suite] BenchEngine,
# default 1): ~2 min of the module's parts switched off / on INSIDE the cost windows, and the next suite requests are dropped
# while it runs (2 pass tables per start instead of 6). BenchEngine=0 leaves the configuration check + the 5 s pass timing.
$PassTiming = @{ GpuPassTiming = '1'; BenchEngine = '0' }
function Eng([string]$Sec, [hashtable]$Set) { $o = [ordered]@{}; foreach ($k in $Set.Keys) { $o[$k] = [string]$Set[$k] }; Step 'engineini' @{ section = $Sec; set = $o } }
function Set-Schedule($Arm, [object[]]$Steps, [int]$Extra = 0) {
  $i = 0; $w = 0
  foreach ($s in $Steps) { $i++; $s | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force; if ($s.do -eq 'wait') { $w += [int]$s.seconds } }
  $Arm.schedule = @($Steps)
  $Arm.seconds = [int](15 + $w + 5)
  $Arm | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int](5 + 15 + $w + $Extra)) -Force
}
function New-Arm([string]$Name, [hashtable]$More) {
  $a = [ordered]@{ name = $Name; options = @($false); mission = ''; seconds = 0; schedule = @() }
  foreach ($k in $More.Keys) { $a[$k] = $More[$k] }
  [pscustomobject]$a
}
function Set-TestFlags($s) {   # the user's rule for test flights: no Free VRAM, no monitor mode switch; DCS kept in front
  $s.profileOverrides | Add-Member -NotePropertyName freeVram -NotePropertyValue $false -Force
  $s.profileOverrides | Add-Member -NotePropertyName lowerMonitor -NotePropertyValue $false -Force
  foreach ($a in @($s.arms)) { if ($a.profileOverrides) { $a.profileOverrides | Add-Member -NotePropertyName freeVram -NotePropertyValue $false -Force; $a.profileOverrides | Add-Member -NotePropertyName lowerMonitor -NotePropertyValue $false -Force } }
  $s | Add-Member -NotePropertyName keepDcsFront -NotePropertyValue $true -Force
}
# $Prof: profile keys on top of the pilot profile; $Pre: engine developer-ini sections ($null = no developer ini at all)
function New-Scenario([string]$Name, [string]$Measures, [string]$CannotJudge, [hashtable]$Prof, $Pre, [object[]]$Arms, [string[]]$Side, [string]$Mission, [string]$FgMode = 'normal') {
  $s = Get-Content -LiteralPath $tplPath -Raw | ConvertFrom-Json
  $s.name = $Name; $s.measures = $Measures; $s.cannotJudge = $CannotJudge; $s.mission = $Mission
  foreach ($a in $Arms) { $a.mission = $Mission }
  foreach ($k in $Prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $Prof[$k] -Force }
  if ($null -eq $Pre) {
    $s.PSObject.Properties.Remove('engineDevIni'); $s.PSObject.Properties.Remove('engineIniPre')
    foreach ($k in 'engineDevPayloadPath', 'engineDevIniPath') { $s.profileOverrides.PSObject.Properties.Remove($k) }
  } else {
    $o = [ordered]@{}; foreach ($sec in $Pre.Keys) { $o[$sec] = [ordered]@{}; foreach ($k in $Pre[$sec].Keys) { $o[$sec][$k] = [string]$Pre[$sec][$k] } }
    $s.engineIniPre = [pscustomobject]$o
  }
  $s.sideEffects = @('DCS kept in front from FLY on (keepDcsFront, pilot 2026-12-08), no other input; simulated head and gaze', 'pilot profile copy (freeVram off, lowerMonitor off), frame generation off', 'the pilot profile re-applied after') + $Side
  $s | Add-Member -NotePropertyName fgMode -NotePropertyValue $FgMode -Force
  $s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
  $s | Add-Member -NotePropertyName arms -NotePropertyValue @($Arms) -Force
  $s | Add-Member -NotePropertyName flyOrder -NotePropertyValue @($Arms | ForEach-Object name) -Force
  $s.seconds = ($Arms | Measure-Object -Property seconds -Maximum).Maximum
  Set-TestFlags $s
  $s
}
# the developer ini as blocks 1-3 (perf every 2 s, vram every 10 s, the pose held)
$PreStd = [ordered]@{ General = @{ Beeps = '0' }; Log = @{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = @{ HoldPose = '1' } }
function Pre([hashtable]$More) { $p = [ordered]@{}; foreach ($k in $PreStd.Keys) { $p[$k] = @{} + $PreStd[$k] }; foreach ($k in $More.Keys) { if (-not $p.Contains($k)) { $p[$k] = @{} }; foreach ($q in $More[$k].Keys) { $p[$k][$q] = $More[$k][$q] } }; $p }
# 3 x (shot + OpenXR capture) 10 s apart: the same FLY offsets in every arm of an item
function Images([string]$Prefix, [string]$Tag) { foreach ($k in 1..3) { Step 'mark' @{ label = "img $k" }; Step 'shot' @{ name = "$($Prefix)_$k" }; Step 'capture' @{ frames = 2; budget_mb = 400; tag = "$($Tag)_$k" }; Step 'wait' @{ seconds = 10 } } }

$b4 = Join-Path $Live 'block4'
if (Test-Path -LiteralPath $b4) { Get-ChildItem -LiteralPath $b4 -Filter *.json | Remove-Item -Force }
New-Item -ItemType Directory -Force $b4 | Out-Null
$sc = [ordered]@{}

# ---- 1 stereonr (+ edgepark on snr_new) ------------------------------------------------------------------------------------
# Stereo DLSS 5 as integ writes it: QV off, Foveated SR off, NR before upscaling on -> PeripheralDlaa=0 -> Cheeky's
# nr_in_place (d3d11_d3d12_transport.cpp:1885). snr_old forces PeripheralDlaa=1 through the deployed Cheeky ini (the old
# behaviour: a hidden DLAA per eye whose output is never sampled). FG off: the captures hold only real frames.
$StereoNr = [ordered]@{ frameGen = 'Off'; quadViews = 'None'; quadFocusAdapter = $false; foveatedDlss = $false; neuralRendering = $true
  neuralBeforeUpscaling = $true; dlssImprovements = $true; dlssEdgeRepair = $true }
$snr = @()
foreach ($x in @(@('snr_new', '0'), @('snr_old', '1'))) {
  $w = $x[0].Substring(4)
  $a = New-Arm $x[0] @{ cheekyIni = [pscustomobject]@{ PeripheralDlaa = $x[1] } }
  $st = @(Lead) + @(Step 'mark' @{ label = 'settle' }) + @(Step 'wait' @{ seconds = 20 }) + @(Images "snr_$w" "snr") + @(WinSuite 4 "snr $w" 30)
  if ($w -eq 'new') {
    # EdgeRepair parking (PLAN round 2: EdgeRepairParkAfter=600 ON in the trial, ships ON only after a day park/unpark
    # check). By day every view parks ~600 evaluations after the gate closed; the level switch opens the gate (unpark),
    # the switch back closes it (re-park). Two cycles.
    $st += Step 'mark' @{ label = 'park check' }; $st += Step 'wait' @{ seconds = 20 }
    foreach ($c in 1, 2) {
      $st += Eng 'DLSS' @{ EdgeRepairLowLightLevel = '100000' }; $st += Step 'mark' @{ label = "park open $c" }; $st += Step 'wait' @{ seconds = 20 }
      $st += Eng 'DLSS' @{ EdgeRepairLowLightLevel = '1000' }; $st += Step 'mark' @{ label = "park close $c" }; $st += Step 'wait' @{ seconds = 40 }
    }
  }
  $st += Step 'mark' @{ label = 'end' }
  Set-Schedule $a $st; $snr += $a
}
$sc['stereonr'] = New-Scenario 'stereonr' `
  'integ-review m2 + EdgeRepair parking. Stereo DLSS 5 (QV off, Foveated SR off, NR before upscaling on, FG off) on the F-4E ramp, 2 starts: snr_new (Cheeky PeripheralDlaa=0 as the app writes it: nr_in_place) and snr_old (PeripheralDlaa=1: the old hidden DLAA). 3 shots + 3 OpenXR captures per start at the same FLY offsets: GO when snr_new''s image equals snr_old''s within the within-start noise (luma MAD and 8x8 tiles), DLSS 5 ran in both (DLSS-NR feature created), stereo (perf views=2), no Cheeky transport failure; NO-GO on a transport failure / fallback in snr_new only or an image difference above the noise (structural tile). Cost and VRAM: report. snr_new then switches [DLSS] EdgeRepairLowLightLevel 1000 -> 100000 -> 1000 twice: edgepark GO when every open unparks (no "could not be made again"), every close re-parks, and no hitch at the unpark.' `
  'Scenes other than the ramp by day; Foveated SR on (its own item); QV routes (flown in blocks 1-3).' `
  $StereoNr (Pre @{ DLSS = @{ EdgeRepairParkAfter = '600'; EdgeRepairLowLightLevel = '1000' }; Suite = $PassTiming }) $snr @('2 DCS starts', 'Cheeky PeripheralDlaa per start in the deployed Cheeky ini (written back after each flight)', '[DLSS] EdgeRepairLowLightLevel switched live in snr_new') $Ramp

# ---- 2 fsr: Foveated SR presets + periphery 0.75 ------------------------------------------------------------------------------
# The cheekyIni DcsTransportWorker=0 is Cheeky's default (no change): it makes the rig keep cheeky-ini-flown.ini, the
# reader's proof of the flown PeripheralDlaaScale / presets.
$Fsr = [ordered]@{ frameGen = 'Off'; quadViews = 'None'; quadFocusAdapter = $false; foveatedDlss = $true; neuralRendering = $false; gaze = 'EyeTracked' }
$fsrArms = @()
# fsr_050 (pilot 2026-12-09): CONDITIONAL, flown only with run-block4.ps1 -WithFsr050 when the fsr read-out says "FLY 0.5 ARM"
# (DLSSPass 0.75 - 0.2 over 0.5 ms and the pilot finds 0.2 worse); the default stays 0.75 until then.
foreach ($x in @(@('fsr_075', 0.75, 0, 5), @('fsr_020', 0.2, 0, 5), @('fsr_mk', 0.75, 13, 11), @('fsr_050', 0.5, 0, 5))) {
  $w = $x[0].Substring(4)
  $a = New-Arm $x[0] @{ profileOverrides = [pscustomobject]@{ foveatedDlssPeripheralScale = $x[1]; foveatedDlssCenterPreset = $x[2]; foveatedDlssPeripheryPreset = $x[3] }
    cheekyIni = [pscustomobject]@{ DcsTransportWorker = '0' } }
  $st = @(Lead) + @(Step 'mark' @{ label = 'settle' }) + @(Step 'wait' @{ seconds = 15 }) + @(Images "fsr_$w" "fsr") + @(WinSuite 6 "fsr $w" 30) + @(Step 'mark' @{ label = 'end' })
  if ($x[0] -eq 'fsr_075') {
    # fable 2026-12-09 night: edgepark gets its data HERE. On the F-4E ramp (snr_new) the scene level is 0.006-0.013, under the
    # gate's 0.01 / 0.02: the low-light gate is open the whole start, no view ever parks (20261209-1750, -1717, -1307: NO DATA
    # by the scene, not by chance). On this low flight the gate is closed (level 0.05-0.2) and every view parks ~13 s after
    # the first evaluations (1750 fsr_075 18:10:45, 1708 fardepth 17:12:07). Same two cycles as snr_new, after the cost windows.
    $st = @($st | Where-Object { $_.label -ne 'end' })
    $st += Step 'mark' @{ label = 'park check' }; $st += Step 'wait' @{ seconds = 5 }
    foreach ($c in 1, 2) {
      $st += Eng 'DLSS' @{ EdgeRepairLowLightLevel = '100000' }; $st += Step 'mark' @{ label = "park open $c" }; $st += Step 'wait' @{ seconds = 20 }
      $st += Eng 'DLSS' @{ EdgeRepairLowLightLevel = '1000' }; $st += Step 'mark' @{ label = "park close $c" }; $st += Step 'wait' @{ seconds = 40 }
    }
    $st += Step 'mark' @{ label = 'end' }
  }
  Set-Schedule $a $st; $fsrArms += $a
}
$sc['fsr'] = New-Scenario 'fsr' `
  'Foveated SR presets + Periphery 0.75 (stereo, eye-tracked with the gaze held at the centre, FG off, DLSS 5 off) on the F-16 low flight (GPU-bound), 2 starts: fsr_075 (0.75, centre DCS''s preset, periphery E) and fsr_020 (0.2 = the old effective value); optional fsr_mk (0.75, centre M, periphery K). 3 shots + 3 OpenXR captures per start (the pilot''s look), 6 x 30 s windows. GO (function) when cheeky-ini-flown.ini holds the arm''s PeripheralDlaa=1 / scale / periphery preset, Cheeky created its features, stereo (views=2), no transport failure or fallback to DCS''s own feature; NO-GO on a failure or fallback. Cost 0.75 - 0.2 (frame time, GPU util, VRAM): REPORT with the cross-launch MDE. The look: PILOT CHECK (captures side by side).' `
  'Whether 0.75 looks better (the pilot); the cost in his FG flights; QV routes (FSR is stereo only).' `
  $Fsr (Pre @{ Suite = $PassTiming; Governor = @{ Enabled = '0' }; DLSS = @{ EdgeRepairParkAfter = '600'; EdgeRepairLowLightLevel = '1000' } }) $fsrArms @('2-3 DCS starts', 'Foveated SR periphery scale and presets per start (profile)') $Low

# ---- 3 issue34: module (not installed / every part off) x DCS maxFPS (85 / 300), 90 Hz ----------------------------------------------------------------------
# No developer ini (the not-installed arm has no deployed ini; the rig would throw on it), no HoldPose / orbit (module
# features), FLY by click. Both arms: no feature that needs the module (VrProfile.EngineModuleRequired: depth boost,
# visual realism, far depth, 3D audio, DLSS options, DLSS view presets, CPU optimizations) and no frame generation.
# i34_ao: Engine Optimizations on with every part off, Developer mode off (review I4: the user's condition; before fix A
# 21cee710 the app deploys the module for "0 of 0 on", as the user's 0.7.4 / 0.7.5 did). i34_ni: Engine Optimizations off:
# nothing installed.
$Off = [ordered]@{ frameGen = 'Off'; quadViews = 'None'; quadFocusAdapter = $false; neuralRendering = $false; foveatedDlss = $false; dlssImprovements = $false; depthBoost = $false; farDepth = $false
  binauralAudio = $false; colorMode = 'Off'; gazeDof = $false; gVision = $false; peripheryDlssPreset = 'Off'; focusDlssPreset = 0
  engineCpuOptInflate = $false; engineCpuOptTerrain = $false; engineCpuOptGroundRoutes = $false; engineCpuOptLowPowerPacer = $false; engineCpuOptSoundCull = $false
  fpsLimit = 'Custom'; headsetRefreshHz = 90 }   # the headset's own rate: nothing is switched (2026-12-09)
# Every part off, read from the app's own rule (round 8, round 7 review C1): VrProfile.EnginePartsOn in -Repo's
# src\DcsVr.Core\Models.cs (since 7ff19b29 the bridge's engine facts decide "nothing to run" from it). Each "EngineX" term
# is written engineX = false, "BoostPrefetch != PrefetchFix.Off" boostPrefetch = 'Off'; EngineDevMode is set per arm
# (I34Arm). The parts that count only with another (round 7 M2: Packed distant trees, the task-queue clock) are not in
# the rule; they are written off as well, so the arm holds no part at all. A rule this script cannot read stops it.
$models = Join-Path $Repo 'src\DcsVr.Core\Models.cs'
if (-not (Test-Path -LiteralPath $models)) { throw "missing: $models (the app's EnginePartsOn rule)" }
$rule = [regex]::Match((Get-Content -LiteralPath $models -Raw), 'public bool EnginePartsOn\s*=>(?<e>[^;]+);')
if (-not $rule.Success) { throw "EnginePartsOn not found in $models" }
$terms = @($rule.Groups['e'].Value -split '\|\|' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
$Parts = @(); $prefetch = $false; $devMode = $false
foreach ($t in $terms) {
  if ($t -match '^BoostPrefetch\s*!=\s*PrefetchFix\.Off$') { $prefetch = $true }
  elseif ($t -eq 'EngineDevMode') { $devMode = $true }
  elseif ($t -match '^Engine[A-Za-z0-9]+$') { $Parts += 'e' + $t.Substring(1) }
  else { throw "EnginePartsOn term not understood: '$t' ($models): teach gen-block4.ps1 how to turn it off" }
}
if (-not $prefetch -or -not $devMode -or $Parts -notcontains 'engineDiagnosticHooks' -or $Parts.Count -lt 19) {
  throw "EnginePartsOn in $models no longer has the expected shape (parts $($Parts.Count), prefetch $prefetch, Developer mode $devMode)"
}
$PartsDependent = @('engineBillboardPack', 'engineTaskQueueClock')
foreach ($p in $Parts + $PartsDependent) { $Off[$p] = $false }
$Off['boostPrefetch'] = 'Off'
if ($I34Views -eq 'Quad') { $Off['quadViews'] = 'QuadViewsFoveated' }   # fable 2026-12-09: see the -I34Views note at param
function I34Arm([string]$Name, [bool]$Module, [int]$Cap) {
  $po = [ordered]@{ renderedFpsCap = $Cap; engineOptimizations = $Module; engineDevMode = $false }
  $a = New-Arm $Name @{ profileOverrides = [pscustomobject]$po }
  $st = @(Step 'mark' @{ label = 'settle' }) + @(Step 'wait' @{ seconds = 20 })
  foreach ($k in 1, 2) {
    $st += Step 'mark' @{ label = "etw $k" }
    $st += Step 'sidescript' @{ script = '@@REPO@@\tools\etw\etwcap.ps1'; name = "etw-present$k"; seconds = 15; args = [ordered]@{ Profile = 'gpuqueue'; Export = 'later' } }
    $st += Step 'wait' @{ seconds = 25 }
  }
  $st += Step 'mark' @{ label = 'end' }
  Set-Schedule $a $st $ClickSec; $a
}
# method audit 2026-12-09 (c) item 6: cap factor FIRST, without the module: ni85 ni300 ni300 ni85 (the 85 cap against 300, drift-balanced);
# the module at the binding cap (ao85 x2) flies only when the cap alone does not reproduce the user's doubled frames (-WithOptional).
$i34 = @((I34Arm 'i34_ni85_1' $false 85), (I34Arm 'i34_ni300_1' $false 300), (I34Arm 'i34_ni300_2' $false 300), (I34Arm 'i34_ni85_2' $false 85),
  (I34Arm 'i34_ao85_1' $true 85), (I34Arm 'i34_ao85_2' $true 85))
if ($I34Views -eq 'Quad') {   # fable 2026-12-09: cap 300 first (the watchdog's testability check), still drift-balanced: 300 85 85 300
  $i34 = @((I34Arm 'i34_ni300_1' $false 300), (I34Arm 'i34_ni85_1' $false 85), (I34Arm 'i34_ni85_2' $false 85), (I34Arm 'i34_ni300_2' $false 300),
    (I34Arm 'i34_ao85_1' $true 85), (I34Arm 'i34_ao85_2' $true 85))
}
# rev14 (2026-12-10): the description and the side list follow -I34Views (Stereo: the text as flown, byte for byte; Quad: the
# order 300 85 85 300 and the app's bundled Quad Views; readout_block4.py then expects perf views 4 from profile.json quadViews).
$i34Order = $(if ($I34Views -eq 'Quad') { 'ni300 ni85 ni85 ni300' } else { 'ni85 ni300 ni300 ni85' })
$i34ViewText = $(if ($I34Views -eq 'Quad') { 'Quad Views (the app''s bundled Quad Views with the pilot''s values, not stereo: stereo is GPU-bound here at ~71 fps, 20261209-1849; perf views 4 expected)' } else { 'stereo (Quad Views off)' })
$sc['issue34'] = New-Scenario 'issue34' `
  "GitHub #34 (90 Hz, LIGHT scene, cap first): does DCS maxFPS 85 below a 90 Hz refresh cost doubled frames (the user's ON had 85, his OFF 300), and is the engine module merely loaded (every part off) a frame-time cost? 4 starts $i34Order (the cap alone, no module), then the optional ao85 ao85 (the module at the binding cap, only if the cap alone does not reproduce) (i34_<module><cap>_<n>): ao = installed as the user has it (Engine Optimizations on, every part off, Developer mode off, the trial's payload; trial without fix A 21cee710), ni = not installed. Headset at its own 90 Hz, $i34ViewText, FG off, DLSS 5 off, no module feature. Frame times: DxgKrnl present packets of DCS.exe, 2 x 15 s ETW captures per start; doubled = interval > 1.5 x the 90 Hz period (16.67 ms). Module effect = ao - ni inside each cap, cap effect = 85 - 300 inside each module state, reported separately. Reader: readout_block4.py issue34." `
  'Quest 3 / Virtual Desktop itself (the user''s runtime); costs below ~0.3 ms (the offline collect microbench covers them).' `
  $Off $null $i34 @("4 DCS starts $i34Order (+ 2 optional ao85), FLY by click (-ClickFly)", 'DCS graphics.maxFPS per start through the profile (fpsLimit Custom), restored with the profile', 'ETW captures (elevated xperf, silent UAC) 2 x 15 s per start') $Light
$sc['issue34'] | Add-Member -NotePropertyName clickFly -NotePropertyValue $true -Force

# ---- write, playlist, plan4.json --------------------------------------------------------------------------------------
$order = @('stereonr', 'fsr', 'issue34')
$optionalArms = @{ fsr = @('fsr_mk', 'fsr_050'); issue34 = @('i34_ao85_1', 'i34_ao85_2') }
$conditionalArms = @('fsr_050')   # never with -WithOptional: run-block4.ps1 -WithFsr050
# the commits each verdict needs (run-block1.ps1: each must be an ancestor of the trial's manifest commit)
$requires = @{
  stereonr = @([ordered]@{ commit = 'dee9d3ad'; what = 'PeripheralDlaa=1 only with Foveated SR or NR after upscaling (the m2 change itself)' },
    [ordered]@{ commit = '57095819'; what = 'EdgeRepair parking ([DLSS] EdgeRepairParkAfter)'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'EdgeRepairParkAfter' })
  fsr      = @([ordered]@{ commit = 'c662d89f'; what = 'stereo Foveated SR presets and its own periphery scale' })
  # issue34: none. Its question (module loaded with every part off vs not installed) does not depend on fix A
  # (21cee710): i34_ao keeps the module through Developer mode on trials with and without it.
}
$items = @(); $pi = @(); $total = 0.0; $totalAll = 0.0
foreach ($n in $order) {
  $s = $sc[$n]
  $f = Join-Path $b4 "$n.json"; [IO.File]::WriteAllText($f, ($s | ConvertTo-Json -Depth 20), $Utf8)
  $opt = @($(if ($optionalArms.ContainsKey($n)) { $optionalArms[$n] }))
  $arms = @($s.arms | ForEach-Object { [pscustomobject]@{ name = $_.name; seconds = [int]$_.seconds; flightSeconds = [int]$_.estSeconds; fgMode = $s.fgMode; optional = ($_.name -in $opt); conditional = ($_.name -in $conditionalArms) } })
  $min = 0.0; $minAll = 0.0; foreach ($a in $arms) { $m = ($a.flightSeconds + $StartSec) / 60.0; if (-not $a.conditional) { $minAll += $m }; if (-not $a.optional) { $min += $m } }
  $total += $min; $totalAll += $minAll
  $items += [ordered]@{ name = $n; file = "block4\$n.json"; arms = @($arms); starts = @($arms | Where-Object { -not $_.optional }).Count; startsWithOptional = @($arms | Where-Object { -not $_.conditional }).Count; conditionalArms = @($arms | Where-Object { $_.conditional } | ForEach-Object { [ordered]@{ name = $_.name; minutes = [Math]::Round(($_.flightSeconds + $StartSec) / 60.0, 1) } })
    minutes = [Math]::Round($min, 1); minutesWithOptional = [Math]::Round($minAll, 1); optional = $false; clickFly = [bool]$s.clickFly
    requires = @($(if ($requires.ContainsKey($n)) { $requires[$n] })); measures = $s.measures }
  if ($n -eq 'issue34') {   # the headset's own refresh (the reader's period; INVALID above 90 x 1.05 fps); a trial with fix A cannot fly i34_ao as the user has it
    $items[-1].refreshHz = 90
    $items[-1].requiresNot = @([ordered]@{ commit = '21cee710'; what = '#34 fix A: "0 of 0 on" deploys nothing, so i34_ao (Developer mode off) would fly without the module' })
  }
  $pi += [ordered]@{ scenario = $f; arms = (@($arms | Where-Object { -not $_.optional } | ForEach-Object name) -join ','); label = $n; clickFly = [bool]$s.clickFly }
}
$total += ($order.Count - 1) * 0.5 + 4; $totalAll += ($order.Count - 1) * 0.5 + 4
$startsDef = ($items | ForEach-Object { $_.starts } | Measure-Object -Sum).Sum
$startsAll = ($items | ForEach-Object { $_.startsWithOptional } | Measure-Object -Sum).Sum
[IO.File]::WriteAllText((Join-Path $b4 'playlist.json'), ([ordered]@{ items = $pi; pauseSec = 60; readyMinSec = 15; keepGoing = $true } | ConvertTo-Json -Depth 6), $Utf8)
$plan = [ordered]@{ generated = (Get-Date).ToString('s'); generator = 'gen-block4.ps1'; placeholders = @('@@PAYLOAD@@', '@@ENGINE_INI@@', '@@REPO@@', '@@HEAVY_MISSION@@')
  blocks = [ordered]@{ block4 = [ordered]@{ items = $items; starts = $startsDef; minutes = [Math]::Round($total); startsWithOptional = $startsAll; minutesWithOptional = [Math]::Round($totalAll) } } }
[IO.File]::WriteAllText((Join-Path $Live 'plan4.json'), ($plan | ConvertTo-Json -Depth 8), $Utf8)
foreach ($it in $items) { Write-Host ("  {0,-9} {1} start(s), ~{2} min (with optional arms {3} / ~{4} min){5}" -f $it.name, $it.starts, $it.minutes, $it.startsWithOptional, $it.minutesWithOptional, $(if ($it.clickFly) { ', FLY by click' })) }
Write-Host ("block4: {0} start(s), about {1} min; with the optional arms {2} starts, about {3} min -> {4}" -f $startsDef, [Math]::Round($total), $startsAll, [Math]::Round($totalAll), (Join-Path $Live 'plan4.json'))
