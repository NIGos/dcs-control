#Requires -Version 7
<#
README: gen-smoke.ps1 (r9c, 2026-12-09, pilot: "no long flights that end with no result; catch problems in the first minutes")

What it makes: the SMOKE start of the r9 package: ONE DCS start (~4 min of schedule after FLY, ~8.5 min with the start) that
switches every live key the READY items of parts A, B and C use once on and once off, takes one pass table and one OpenXR
capture. readout_smoke.py then checks from the logs that each one engaged (the same proofs the readers use) and run-session.ps1
stops the whole session on any FAIL, with the list. Writes JSON only; starts nothing.
  pwsh -NoProfile -File gen-smoke.ps1         -> smoke\smoke.json, planSMOKE.json
Profile: the pilot profile with FG Nvidia 2X fixed (so the triple_frame_gen switch shows in the cadence), DLSS 5 on (Cheeky
loaded: DcsTransportWorker, FEATURE_VRAM), F-4E Germany ramp (k2trees' / lrp's scene), DCS in front, freeVram / lowerMonitor off.
At start: [D3D] SubmitThread=1 (start-only), SubmitThreadPause=1 (paused), MtLockBench=1, TreesByLimit=0, BillboardPinAtCreation=0,
BillboardVbSpread=0, BillboardPack=0, BillboardVbSpreadLogSec=10; [Suite] GpuPassTiming=1, GpuPassStats=1; Cheeky DcsTransportWorker=0.
Marks (each one after its key step): smoke aa, submit on, submit off, trees on, trees off, factorial on, factorial off, cheeky on,
cheeky off, tfg on, tfg off, suite, capture, end.
Not covered here (other packages or profiles): lrp (research payload: its own watchdog at ~3.5 min is its smoke), issue34 (r5
trial, stereo: the watchdog at the end of its first 70 s start), stereonr / fsr (stereo profile: their watchdog after the 3
captures, ~2.5 min), water (not READY).
#>
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$A = Split-Path (Split-Path $Live -Parent) -Parent
$tplPath = Join-Path $Live 'template.json'
$Ramp = Join-Path $A 'gpu-review\live\missions\census_f4_germany_f2.miz'
foreach ($f in $tplPath, $Ramp) { if (-not (Test-Path -LiteralPath $f)) { throw "missing: $f" } }
$Utf8 = New-Object Text.UTF8Encoding($false)
$StartSec = 270
function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in $More.Keys) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function Eng([string]$Sec, [hashtable]$Set) { $o = [ordered]@{}; foreach ($k in $Set.Keys) { $o[$k] = [string]$Set[$k] }; Step 'engineini' @{ section = $Sec; set = $o } }
function Mark([string]$L, [int]$Sec) { (Step 'mark' @{ label = $L }), (Step 'wait' @{ seconds = $Sec }) }
function Tfg([string]$V) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ triple_frame_gen = $V; adaptive_frame_gen = '0' } } }

$st = @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
  (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 }))
$st += Mark 'smoke aa' 20                                                        # 2X reference, every key off / paused
$st += Eng 'D3D' @{ SubmitThreadPause = '0' }; $st += Mark 'smoke submit on' 15   # INVERTED key: 0 = engaged
$st += Eng 'D3D' @{ SubmitThreadPause = '1' }; $st += Mark 'smoke submit off' 15  # paused: the MtLockBench probe line comes now
$st += Eng 'D3D' @{ BillboardVbSpread = '256'; BillboardPack = '272' }; $st += Mark 'smoke trees on' 22
$st += Eng 'D3D' @{ BillboardVbSpread = '0'; BillboardPack = '0' }; $st += Mark 'smoke trees off' 12
$st += Eng 'RtMeasure' @{ EmptySkip2 = '1' }; $st += Eng 'D3D' @{ BillboardPrefilterCache = '1' }; $st += Mark 'smoke factorial on' 12
$st += Eng 'RtMeasure' @{ EmptySkip2 = '0' }; $st += Eng 'D3D' @{ BillboardPrefilterCache = '0' }; $st += Mark 'smoke factorial off' 10
$st += Step 'cheekyini' @{ set = [ordered]@{ DcsTransportWorker = '1' } }; $st += Mark 'smoke cheeky on' 10
$st += Step 'cheekyini' @{ set = [ordered]@{ DcsTransportWorker = '0' } }; $st += Mark 'smoke cheeky off' 8
$st += Tfg '1'; $st += Mark 'smoke tfg on' 20
$st += Tfg '0'; $st += Mark 'smoke tfg off' 10
$st += Step 'mark' @{ label = 'smoke suite' }; $st += Step 'suite' @{}; $st += Step 'wait' @{ seconds = 25 }
$st += Step 'mark' @{ label = 'smoke capture' }; $st += Step 'shot' @{ name = 'smoke' }; $st += Step 'capture' @{ frames = 2; budget_mb = 400; tag = 'smoke' }; $st += Step 'wait' @{ seconds = 12 }
$st += Step 'mark' @{ label = 'end' }
$i = 0; $w = 0
foreach ($s in $st) { $i++; $s | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force; if ($s.do -eq 'wait') { $w += [int]$s.seconds } }
$arm = [pscustomobject][ordered]@{ name = 'smoke'; options = @($false); mission = $Ramp; seconds = [int](15 + $w + 5); schedule = @($st)
  cheekyIni = [pscustomobject]@{ DcsTransportWorker = '0' } }
$arm | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int](5 + 15 + $w + 20)) -Force

$s = Get-Content -LiteralPath $tplPath -Raw | ConvertFrom-Json
$s.name = 'smoke'; $s.mission = $Ramp
$s.measures = 'SMOKE start of the r9 package (r9c): every live key of the READY items of parts A, B, C switched once on and off; readout_smoke.py checks each engagement proof from the logs (ini reloaded lines, d3d submit ENGAGED / SWITCH / mtlock probe, vb spread with packed draws, Cheeky live reload + FEATURE_VRAM, the 3X cadence, the GPU pass table, the OpenXR capture), FLY reached, fps and cadence sane, logs written. Any FAIL stops the session.'
$s.cannotJudge = 'Any effect size; the stereo profile items (stereonr, fsr) and the other packages (lrp, issue34): their watchdogs check them in their first minutes.'
foreach ($kv in ([ordered]@{ frameGen = 'Nvidia'; frameGenFactor = 2; neuralRendering = $true; freeVram = $false; lowerMonitor = $false }).GetEnumerator()) { $s.profileOverrides | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }
$s.engineIniPre = [pscustomobject][ordered]@{
  General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1'; GpuPassTiming = '1'; GpuPassStats = '1' }
  D3D = [ordered]@{ SmallExactLogSec = '2'; SubmitThread = '1'; SubmitThreadPause = '1'; MtLockBench = '1'; TreesByLimit = '0'; BillboardPinAtCreation = '0'; BillboardVbSpread = '0'; BillboardPack = '0'; BillboardVbSpreadLogSec = '10'; BillboardPrefilterCache = '0' }
  RtMeasure = [ordered]@{ LogSec = '5'; EmptySkip2 = '0' } }
$s.sideEffects = @('1 DCS start (~4 min after FLY), DCS kept in front, no other input; simulated head and gaze; HoldPose', 'pilot profile copy (freeVram off, lowerMonitor off), FG 2X, DLSS 5 on', 'live ini switches (engineini / cheekyini / copyini), one test-suite pass table, one shot + one OpenXR capture', 'the pilot profile re-applied after')
$s | Add-Member -NotePropertyName fgMode -NotePropertyValue 'normal' -Force
$s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
$s | Add-Member -NotePropertyName arms -NotePropertyValue @($arm) -Force
$s | Add-Member -NotePropertyName flyOrder -NotePropertyValue @('smoke') -Force
$s.seconds = $arm.seconds
$s | Add-Member -NotePropertyName keepDcsFront -NotePropertyValue $true -Force
$d = Join-Path $Live 'smoke'; New-Item -ItemType Directory -Force $d | Out-Null
$f = Join-Path $d 'smoke.json'; [IO.File]::WriteAllText($f, ($s | ConvertTo-Json -Depth 20), $Utf8)
$min = [Math]::Round(($arm.estSeconds + $StartSec) / 60.0, 1)
$req = @(
  [ordered]@{ commit = '4b177d7c'; what = 'live key [D3D] SubmitThreadPause + MtLockBench (perf/f9-live-keys)'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'SubmitThreadPause' }
  [ordered]@{ commit = '16130ba3'; what = 'd3d11 submission thread ([D3D] SubmitThread)'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'SubmitThread' }
  [ordered]@{ commit = '58cb459e'; what = 'Cheeky live key DcsTransportWorker'; dll = 'cheeky'; string = 'DcsTransportWorker' })
$items = @([ordered]@{ name = 'smoke'; file = 'smoke\smoke.json'; arms = @([pscustomobject]@{ name = 'smoke'; seconds = [int]$arm.seconds; flightSeconds = [int]$arm.estSeconds; fgMode = 'normal' })
    starts = 1; minutes = $min; requires = $req; measures = $s.measures })
$plan = [ordered]@{ generated = (Get-Date).ToString('s'); generator = 'gen-smoke.ps1'; placeholders = @('@@PAYLOAD@@', '@@ENGINE_INI@@', '@@REPO@@', '@@HEAVY_MISSION@@', '@@LIVE@@')
  blocks = [ordered]@{ smoke = [ordered]@{ items = $items; starts = 1; minutes = [Math]::Round($min + 4) } } }
[IO.File]::WriteAllText((Join-Path $Live 'planSMOKE.json'), ($plan | ConvertTo-Json -Depth 8), $Utf8)
Write-Host ("smoke: 1 start, ~{0} min ({1} s after FLY) -> {2}" -f $min, ($w + 15), $f)
