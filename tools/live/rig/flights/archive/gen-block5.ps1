#Requires -Version 7
# Block 5 (2026-12-09, method audit): IN-START ABBA items on live keys. One DCS start per item; the lever is switched
# live between 40-45 s blocks (off on on off on off off on ...), so there is no launch-to-launch noise in the verdict
# (the cross-launch design of D3D11-SUBMIT-DESIGN.md section 8 is dropped: block 1 G11 killed it). Writes JSON only;
# starts nothing; no DCS, no GPU.
#   pwsh -NoProfile -File gen-block5.ps1 [-Repo <checkout>]
# Output (next to this script): block5\<item>.json, block5\playlist.json, plan5.json (items, arms, starts, minutes, "requires",
#   "keys", "endpoint", "criterion"); the reader is readout_block5.py, the runner run-block5.ps1 (run-block1.ps1 -Block block5).
# KEY NAMES: the live keys the dev agents add (perf/f9-live-keys, perf/f9-vram-keys, perf/f9-fg-keys) are PLACEHOLDERS until
#   the coordinator forwards the real names. Edit them in block5-keys.json (section, key, off, on), run gen-block5.ps1 again.
#   run-block1.ps1 refuses (FAIL) an item whose key name is not a string of the deployed payload DLL, so a wrong or missing
#   key cannot be flown silently. Keys that exist today: [D3D] SubmitThread (start only), TreesByLimit, [Suite] SrvSpanCount,
#   [RtMeasure] EmptySkip2, [D3D] BillboardPack, [D3D] BillboardPrefilterCache, Cheeky DcsTransportWorker, [ofxr] triple_frame_gen.
# Every start begins with a 90 s A/A preamble (two 45 s blocks, no key change: the read-out needs them to agree), ends with
#   two 20 s symbolised WPR captures (one per state, outside the verdict windows; etwcap-sym.ps1) and, where the lever must be
#   exact, 3 shots + 3 OpenXR captures per state. Every verdict window is rejected when DCS is not in front (rb.dcs_not_front).
# Items (the schedule is in LIVE_READY.md / RUNNER_PLAN.md):
#   submit    L2  d3d11 submission thread: [D3D] SubmitThread=1 at start, the live pause key switches drain (B) / direct calls (A);
#                 lab profile (FG off, d3d11 multithread protection forced on if the key exists). Endpoint: frame interval.
#   mtlock    L1  DROPPED 2026-12-09 (r9c): no key may switch d3d11's protection off (unsafe, perf/f9-live-keys); L1 is read instead
#                 from [D3D] MtLockBench=1 inside 'submit' (measure only: the "d3d submit: mtlock probe:" lines of its paused A blocks).
#   k2trees   L3  "Faster distant trees" hot-switched: [D3D] BillboardVbSpread 0 / 256 + BillboardPack 0 / 272 (cpu.md L3: spread +
#                 pack, FG on, Germany ramp F1). TreesByLimit stays 0 (2 = observe = log only: switching it measured nothing).
#                 Endpoint: the hook's render-thread cost B - A (L3 criterion); engagement read from the "vb spread:" lines.
#   srvspan   L4  [Suite] SrvSpanCount 0 / on. REPORT (GPU pass time through the interval).
#   cum_ramp  L5  every live lever on / off, pilot profile (FG on), the ramp. cum_move: the low flight (moving).
#                 cumv2 (2026-12-10, pre-registered before the cum2 flight; see the comment above $cumKeys): the set is bpack,
#                 prefilter, worker with SubmitThread=0 and EmptySkip2=0 at start, 24 x 45 s (12 pairs) per start.
#   g13b      L6  triple_frame_gen 0 1 1 0 (2X / 3X) live, FG 2X base, DCS in front, 4 x 90 s. REPORT.
param([string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ')
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$A = Split-Path (Split-Path $Live -Parent) -Parent        # ...\artifacts
$tplPath = Join-Path $Live 'template.json'
$Ramp = Join-Path $A 'gpu-review\live\missions\census_f4_germany_f2.miz'
$Low = Join-Path $A 'gpu-review\live\missions\census_germany_low.miz'
foreach ($f in $tplPath, $Ramp, $Low) { if (-not (Test-Path -LiteralPath $f)) { throw "missing: $f" } }
$Utf8 = New-Object Text.UTF8Encoding($false)
$StartSec = 270           # the rig formula per DCS start (launch, prep, close), as blocks 1-3
$ClickSec = 30            # -ClickFly: finding and clicking FLY by image, focus (estimate)

# rev11 (review 10 #5): a plain @{} hashtable enumerates its keys in hash order, and .NET randomises string hashes per process,
# so that order can change from one run to the next; SKeys writes them sorted (an [ordered] dictionary keeps its own order):
# regenerating gives the same bytes, except the plan's "generated" time stamp
function SKeys($H) { if ($null -eq $H) { return @() }; if ($H -is [System.Collections.Specialized.OrderedDictionary]) { return @($H.Keys) }; @($H.Keys | Sort-Object { [string]$_ } -CaseSensitive) }
function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in (SKeys $More)) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function Lead { @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
    (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 })) }
function Win([int]$N, [string]$Words, [int]$Sec, [int]$From = 1) { foreach ($k in $From..($From + $N - 1)) { Step 'mark' @{ label = "win $k $Words" }; Step 'wait' @{ seconds = $Sec } } }
function Eng([string]$Sec, [hashtable]$Set) { $o = [ordered]@{}; foreach ($k in (SKeys $Set)) { $o[$k] = [string]$Set[$k] }; Step 'engineini' @{ section = $Sec; set = $o } }
function Set-Schedule($Arm, [object[]]$Steps, [int]$Extra = 0) {
  $i = 0; $w = 0
  foreach ($s in $Steps) { $i++; $s | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force; if ($s.do -eq 'wait') { $w += [int]$s.seconds } }
  $Arm.schedule = @($Steps)
  $Arm.seconds = [int](15 + $w + 5)
  $Arm | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int](5 + 15 + $w + $Extra)) -Force
}
function New-Arm([string]$Name, [hashtable]$More) {
  $a = [ordered]@{ name = $Name; options = @($false); mission = ''; seconds = 0; schedule = @() }
  foreach ($k in (SKeys $More)) { $a[$k] = $More[$k] }
  [pscustomobject]$a
}
function Set-TestFlags($s) {   # the user's rule for test flights: no Free VRAM, no monitor mode switch; DCS kept in front
  $s.profileOverrides | Add-Member -NotePropertyName freeVram -NotePropertyValue $false -Force
  $s.profileOverrides | Add-Member -NotePropertyName lowerMonitor -NotePropertyValue $false -Force
  foreach ($a in @($s.arms)) { if ($a.profileOverrides) { $a.profileOverrides | Add-Member -NotePropertyName freeVram -NotePropertyValue $false -Force; $a.profileOverrides | Add-Member -NotePropertyName lowerMonitor -NotePropertyValue $false -Force } }
  $s | Add-Member -NotePropertyName keepDcsFront -NotePropertyValue $true -Force
}
# $Prof: profile keys written into the scenario's profileOverrides (the rig applies them on top of the pilot profile); $Pre:
# engine developer-ini sections, written as engineIniPre ($null = no developer ini and no developer payload: engineDevIni,
# engineIniPre and the profile's engineDevPayloadPath / engineDevIniPath are removed)
function New-Scenario([string]$Name, [string]$Measures, [string]$CannotJudge, [hashtable]$Prof, $Pre, [object[]]$Arms, [string[]]$Side, [string]$Mission, [string]$FgMode = 'normal') {
  $s = Get-Content -LiteralPath $tplPath -Raw | ConvertFrom-Json
  $s.name = $Name; $s.measures = $Measures; $s.cannotJudge = $CannotJudge; $s.mission = $Mission
  foreach ($a in $Arms) { $a.mission = $Mission }
  foreach ($k in (SKeys $Prof)) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $Prof[$k] -Force }
  if ($null -eq $Pre) {
    $s.PSObject.Properties.Remove('engineDevIni'); $s.PSObject.Properties.Remove('engineIniPre')
    foreach ($k in 'engineDevPayloadPath', 'engineDevIniPath') { $s.profileOverrides.PSObject.Properties.Remove($k) }
  } else {
    $o = [ordered]@{}; foreach ($sec in (SKeys $Pre)) { $o[$sec] = [ordered]@{}; foreach ($k in (SKeys $Pre[$sec])) { $o[$sec][$k] = [string]$Pre[$sec][$k] } }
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
function Pre([hashtable]$More) { $p = [ordered]@{}; foreach ($k in $PreStd.Keys) { $p[$k] = @{} + $PreStd[$k] }; foreach ($k in (SKeys $More)) { if (-not $p.Contains($k)) { $p[$k] = @{} }; foreach ($q in (SKeys $More[$k])) { $p[$k][$q] = $More[$k][$q] } }; $p }
# 3 x (shot + OpenXR capture) 10 s apart: the same FLY offsets in every arm of an item
function Images([string]$Prefix, [string]$Tag) { foreach ($k in 1..3) { Step 'mark' @{ label = "img $k" }; Step 'shot' @{ name = "$($Prefix)_$k" }; Step 'capture' @{ frames = 2; budget_mb = 400; tag = "$($Tag)_$k" }; Step 'wait' @{ seconds = 10 } } }

# ---- keys (placeholders until the dev agents' names are forwarded: block5-keys.json overrides these) ------------------------
# kind: engine = [section] key of the engine developer ini (live, 'engineini'); cheeky = [CheekyFoveatedDLSS] ('cheekyini');
# ofxr = [ofxr] in the flown copy's ofxr_bridge.ini ('copyini'). off / on: the value in state A (lever off) / B (lever on).
$KT = [ordered]@{
  # SubmitThreadPause (perf/f9-live-keys 4b177d7c) is INVERTED: 0 = the window open (calls drained by the submission thread,
  # the lever ON), 1 = paused (direct calls, the lever OFF). So off = '1', on = '0'.
  submit_pause = [ordered]@{ kind = 'engine'; section = 'D3D'; key = 'SubmitThreadPause'; off = '1'; on = '0'; placeholder = $false; commit = '4b177d7c'; what = 'live pause of the d3d11 submission window (INVERTED: 0 = engaged, 1 = paused / direct calls; SubmitThread=1 at start)' }
  tspread      = [ordered]@{ kind = 'engine'; section = 'D3D'; key = 'BillboardVbSpread'; off = '0'; on = '256'; placeholder = $false; what = 'Faster distant trees: the billboard VB spread (live via the worker tick, vb_spread.h Configure)' }
  tpack        = [ordered]@{ kind = 'engine'; section = 'D3D'; key = 'BillboardPack'; off = '0'; on = '272'; placeholder = $false; what = 'Faster distant trees: billboard packing K16 + flat shadows (applied only with the spread on)' }
  srvspan      = [ordered]@{ kind = 'engine'; section = 'Suite'; key = 'SrvSpanCount'; off = '0'; on = '1'; placeholder = $true; what = 'SRV span count (the value of the lever is to be confirmed: dev agent)' }
  esk          = [ordered]@{ kind = 'engine'; section = 'RtMeasure'; key = 'EmptySkip2'; off = '0'; on = '1'; placeholder = $false; what = 'EmptySkip2 live' }
  bpack        = [ordered]@{ kind = 'engine'; section = 'D3D'; key = 'BillboardPack'; off = '0'; on = '272'; placeholder = $false; what = 'BillboardPack (pin=1 from the start)' }
  prefilter    = [ordered]@{ kind = 'engine'; section = 'D3D'; key = 'BillboardPrefilterCache'; off = '0'; on = '1'; placeholder = $false; what = 'billboard prefilter cache' }
  worker       = [ordered]@{ kind = 'cheeky'; key = 'DcsTransportWorker'; off = '0'; on = '1'; placeholder = $false; what = 'Cheeky DCS transport worker (live reload)' }
  tfg          = [ordered]@{ kind = 'ofxr'; key = 'triple_frame_gen'; off = '0'; on = '1'; placeholder = $false; what = 'OFXR triple_frame_gen (live since 0157)' }
}
$kf = Join-Path $Live 'block5-keys.json'
if (Test-Path -LiteralPath $kf) {
  $ov = Get-Content -LiteralPath $kf -Raw | ConvertFrom-Json
  foreach ($p in $ov.PSObject.Properties) {
    if (-not $KT.Contains($p.Name)) { throw "block5-keys.json: unknown key id '$($p.Name)' (known: $($KT.Keys -join ', '))" }
    foreach ($q in $p.Value.PSObject.Properties) { $KT[$p.Name][$q.Name] = $q.Value }
    $KT[$p.Name].placeholder = $false
  }
}
function Key-Steps([string[]]$Ids, [string]$State) {   # the steps that put every key of $Ids in state 'off' / 'on'
  $eng = [ordered]@{}; $out = @()
  foreach ($id in $Ids) {
    $kd = $KT[$id]; $v = [string]$kd[$State]
    if ($kd.kind -eq 'engine') { if (-not $eng.Contains($kd.section)) { $eng[$kd.section] = [ordered]@{} }; $eng[$kd.section][$kd.key] = $v }
    elseif ($kd.kind -eq 'cheeky') { $out += Step 'cheekyini' @{ set = [ordered]@{ ($kd.key) = $v } } }
    else { $out += Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ ($kd.key) = $v; adaptive_frame_gen = '0' } } }
  }
  foreach ($sec in $eng.Keys) { $out += Eng $sec @{} | ForEach-Object { $_.set = $eng[$sec]; $_ } }
  $out
}

# ---- one in-start ABBA item -----------------------------------------------------------------------------------------------
$b5 = Join-Path $Live 'block5'
if (Test-Path -LiteralPath $b5) { Get-ChildItem -LiteralPath $b5 -Filter *.json | Remove-Item -Force }
New-Item -ItemType Directory -Force $b5 | Out-Null
$sc = [ordered]@{}; $meta = [ordered]@{}
$Pat = @('off', 'on', 'on', 'off', 'on', 'off', 'off', 'on')     # repeated: every 4 consecutive blocks hold 2 off + 2 on, drift cancels in the quad contrast
function Abba-Item([string]$Name, [string[]]$Ids, [int]$Blocks, [int]$BlockSec, [string]$Mission, [string]$Fg, [string]$Measures, [string]$Cannot,
    [hashtable]$PreExtra, [hashtable]$Extra, [bool]$Images = $false, [string[]]$Order = $null, [int]$Settle = 20, [string]$AaState = 'off') {
  # rev10 (review 9): an item with a Cheeky key gets an arm cheekyIni holding every Cheeky key at its 'off' value (as refly
  # a1live / smoke: DcsTransportWorker='0'). The rig applies 'cheekyini' steps only to the flown Cheeky ini that cheekyIni
  # sets up; without it the steps were skipped and the worker never switched (cum_ramp / cum_move before rev10).
  $ck = [ordered]@{}; foreach ($id in $Ids) { if ($KT[$id].kind -eq 'cheeky') { $ck[[string]$KT[$id].key] = [string]$KT[$id].off } }
  $a = if ($ck.Count) { New-Arm $Name @{ cheekyIni = [pscustomobject]$ck } } else { New-Arm $Name @{} }
  $st = @(Lead) + @(Step 'mark' @{ label = 'settle' }) + @(Step 'wait' @{ seconds = $Settle }) + @(Key-Steps $Ids $AaState)
  # the A/A preamble: 90 s, two 45 s blocks, no key change (the read-out: they must agree, else the start is INVALID: drift).
  # cumheavy (2026-12-10): $AaState 'on' runs the A/A with the set ON as shipped (cum_heavy: the state that keeps the scene CPU-bound)
  foreach ($k in 1, 2) { $st += Step 'mark' @{ label = "aa $k" }; $st += Step 'wait' @{ seconds = 45 } }
  $seq = if ($Order) { $Order } else { 1..$Blocks | ForEach-Object { $Pat[($_ - 1) % $Pat.Count] } }
  $cur = $AaState; $i = 0
  foreach ($w in $seq) { $i++; if ($w -ne $cur) { $st += Key-Steps $Ids $w; $cur = $w }; $st += Step 'mark' @{ label = "block $i $w" }; $st += Step 'wait' @{ seconds = $BlockSec } }
  foreach ($w in 'off', 'on') {      # outside the verdict windows: pictures (exact levers) and the symbolised WPR capture of the state
    $st += Key-Steps $Ids $w
    $st += Step 'mark' @{ label = "post $w" }; $st += Step 'wait' @{ seconds = 8 }
    if ($Images) { $st += Step 'shot' @{ name = "img_$w" }; $st += Step 'capture' @{ frames = 2; budget_mb = 400; tag = "img_$w" }; $st += Step 'wait' @{ seconds = 4 } }
    $st += Step 'sidescript' @{ script = '@@LIVE@@\etwcap-sym.ps1'; name = "etw-wpr-$w"; seconds = 20; args = [ordered]@{ Profile = 'mainstacks' } }
    $st += Step 'wait' @{ seconds = 30 }
  }
  $st += Step 'mark' @{ label = 'end' }
  Set-Schedule $a $st 20
  $mrg = @{ D3D = @{ SmallExactLogSec = '2' } }
  foreach ($sec in (SKeys $PreExtra)) { if (-not $mrg.Contains($sec)) { $mrg[$sec] = @{} }; foreach ($q in (SKeys $PreExtra[$sec])) { $mrg[$sec][$q] = $PreExtra[$sec][$q] } }
  $dev = Pre $mrg
  $prof = [ordered]@{}
  # pilot: auto factor with adaptive cadence (as a2slots) AND DLSS 5 on (neuralRendering: Cheeky loaded, so the Cheeky lever
  # DcsTransportWorker of cum_* acts; r9c 2026-12-09: the template's neuralRendering=false left it inert)
  switch ($Fg) { 'off' { $prof.frameGen = 'Off' } '2x' { $prof.frameGen = 'Nvidia'; $prof.frameGenFactor = 2 } 'pilot' { $prof.frameGen = 'Nvidia'; $prof.frameGenFactor = 0; $prof.frameGenAdaptiveCadence = $true; $prof.neuralRendering = $true } }
  if ($Extra -and $Extra.prof) { foreach ($k in (SKeys $Extra.prof)) { $prof[$k] = $Extra.prof[$k] } }
  $s = New-Scenario $Name $Measures $Cannot $prof $dev @($a) @("1 DCS start, in-start ABBA ($($seq.Count) blocks x $BlockSec s), DCS kept in front", 'keys: ' + (($Ids | ForEach-Object { "[$($KT[$_].kind)] $($KT[$_].key)" }) -join ', '), '2 x 20 s WPR captures with symbols (etwcap-sym.ps1, elevated, silent UAC)') $Mission $(if ($Fg -eq 'pilot') { 'normal' } else { 'normal' })
  $s | Add-Member -NotePropertyName abba -NotePropertyValue ([pscustomobject]@{ keys = $Ids; blocks = $seq.Count; blockSec = $BlockSec; preambleSec = 90 }) -Force
  $sc[$Name] = $s
}
$pend = 'SubmitThread=1 and MtLockBench=1 at start (SubmitThread is read at start only); the live pause key SubmitThreadPause switches in the start (1 = paused). '
Abba-Item 'submit' @('submit_pause') 24 40 '@@HEAVY_MISSION@@' 'off' `
  ("L2 d3d11 submission thread, in-start ABBA 24 x 40 s on the heavy mission, lab profile (FG off, DLSS 5 off), SubmitThread=1 and MtLockBench=1 (measure only) at start; B = SubmitThreadPause 0 (engaged), A = 1 (paused: direct calls; INVERTED key), after a 90 s A/A. Every switch must show its d3d submit SWITCH line (state=ENGAGED or PAUSED) (else INVALID). Endpoint: the frame interval (render-thread CPU falls by construction, reported only). GO: one-sided 95 % upper bound of B - A interval below 0 AND mean <= -0.5 ms, fps not lower, engaged in every B block and paused in every A block by the SWITCH lines (no KILLED / not installed line), 0 image bytes differing (3 shots + 3 captures per state, A against A is the control), 0 crash. NO-GO: two-sided 95 % interval entirely above -0.2 ms, or a KILLED event, or an image difference. Else NOT RESOLVED. Bound: holds when the render thread bounds the frame (render-thread busy >= 90 % of the interval); under a logic or GPU bound the item says so and stays NOT RESOLVED.") `
  'Frame generation (the lab profile has it off: the cumulative item covers the pilot regime); launch-to-launch effects (one start). L1 (the lock cost) is REPORTED from MtLockBench=1: its probe lines come from the paused A blocks.' `
  @{ D3D = @{ SubmitThread = '1'; MtLockBench = '1' } } $null $true
$sc['submit'].sideEffects += $pend
Abba-Item 'k2trees' @('tspread', 'tpack') 20 40 $Ramp 'pilot' `
  'L3 K2 (cpu.md L3): the render-thread cost of "Faster distant trees" (BillboardVbSpread 256 + BillboardPack 272 on (B) / both 0 (A), hot-switched), pilot regime (FG on, DLSS 5 on), F-4E Germany ramp F1, in-start ABBA 20 x 40 s (10 pairs; 8 or more clean needed) after a 90 s A/A. Engagement from the log: every clean B block has a "vb spread:" window line with stride > 0, spread draws > 0 and packed > 0; no A block has one with stride > 0; no "OFF for this session" / "refused" / "not applied" line: else INVALID (the lever was inert). GO (TreesByLimit default on): B - A render thread mean >= +0.5 ms with the one-sided 95 % lower bound above 0. NO-GO (close N4): the one-sided upper bound <= +0.2 ms. Else NOT RESOLVED. Frame interval, fps and GPU p95 printed.' `
  'Which thread limits in other scenes (TreesByLimit decides that per second); the look (spread and pack are exact).' @{ D3D = @{ TreesByLimit = '0'; BillboardPinAtCreation = '0'; BillboardVbSpreadLogSec = '10' } } $null $false
Abba-Item 'srvspan' @('srvspan') 16 40 '@@HEAVY_MISSION@@' 'off' `
  'L4 SRV span ([Suite] SrvSpanCount off / on): in-start ABBA 16 x 40 s, lab profile. REPORT: B - A frame interval, render-thread ms and GPU share; valid when the A/A agrees and >= 6 clean pairs. The lever value is a placeholder until the dev agent forwards it.' `
  'A GPU pass table (the X1 suite phase reads that).' @{} $null $false
# cumv2 (2026-12-10, PRE-REGISTERED before the cum2 flight fly-r10-cum2.ps1; no cum v2 start has flown). Findings of the cum round
# runs\20261210-0810: (a) the submission window was KILLED before FLY in cum_ramp (our own cockpit mask hooked xrEndFrame on top
# of the submit wrapper when the payload started during the mission load; XrStillOurs demands pointer equality on 12 OpenXR
# dispatch entries; the product fix is on r10/integ, not in this trial); (b) the set still held submit (NO-GO 2026-12-09, its r10
# drain batching not done: 1244 drains/frame vs the < 100 target) and EmptySkip2 (never engaged: asked=0 skipped=0). So the cum
# v2 set = bpack, prefilter, worker (BillboardPack 272, BillboardPrefilterCache 1, DcsTransportWorker 1 vs all 0) with
# [D3D] SubmitThread=0 and [RtMeasure] EmptySkip2=0 held at start (the submission thread not installed, EmptySkip2 off), 12 pairs
# per start: A/A 90 s + 24 x 45 s ABBA. [D3D] BillboardVbSpreadLogSec=5 + BillboardVbSpreadTiming=0 (as refly / factorial): the
# "vb spread:" / prefilter lines every 5 s, so every 45 s block carries its own engagement evidence (readout_block5 cum_engagement /
# lever_proofs; 0810 logged them about once a minute). Read: cum_ramp expected UNCAPPED on 2.9.33 (0810: 26 % of its A/A perf
# lines capped) -> the frame interval; cum_move expected CAPPED (0810: 95 % at 90/2) -> the cap1 headroom rule; the A/A cap share
# decides (cap1), a difference from the expectation is printed (readout_block5 CUM_EXPECT). Verdict rules otherwise unchanged.
$cumKeys = @('bpack', 'prefilter', 'worker')
$cumPre = @{ D3D = @{ SubmitThread = '0'; BillboardPinAtCreation = '1'; BillboardVbSpread = '256'; BillboardVbSpreadTiming = '0'; BillboardVbSpreadLogSec = '5' }; RtMeasure = @{ EmptySkip2 = '0' } }
$cumRule = 'GO for the SET: B - A frame interval AND render-thread ms below 0 (one-sided 95 % upper bound) and the FG cadence not lower (subs per app frame B >= A - 3 %). KILL: lower bound of the interval above 0 (slower). NOT RESOLVED: otherwise, the levers stay "exact, not slower". The reader prints the sum, its CI and the FG cadence shift; the A/A must agree (else INVALID). cap1 (2026-12-09): with the A/A capped (> 50 % of its perf lines, capcheck.py) the set is read on the HEADROOM: GO (headroom under the FG cap) = render-thread cycles upper bound < 0, DCS GPU busy per app frame upper bound < +0.25 ms, 3X share not higher (+3 points), FG cadence not lower, interval not slower; KILL = interval or render-thread lower bound > 0; A/A on the render thread (0.30 ms). Engagement (cumv2): required for the set''s levers only (BillboardPack: packed draws in every clean B block, none in A; BillboardPrefilterCache: size cache 4-way with size-cache hits in B, not in A; DcsTransportWorker: the rev10-rev13 checks), else INVALID; a submission thread seen (SubmitThread=0) is a note.'
Abba-Item 'cum_ramp' $cumKeys 24 45 $Ramp 'pilot' `
  ('L5 cum v2 (pre-registered 2026-12-10): cumulative A/B in the pilot regime (FG on, the pilot profile) on the F-4E ramp: BillboardPack 272 + BillboardPrefilterCache 1 + DcsTransportWorker 1 (B) against all 0 (A), SubmitThread=0 and EmptySkip2=0 held at start (submit NO-GO 2026-12-09 and KILLED before FLY in 0810; EmptySkip2 never engaged), in-start ABBA 24 x 45 s (12 pairs) after a 90 s A/A. Expected UNCAPPED on 2.9.33 (0810: 26 % of the A/A capped): read on the frame interval. ' + $cumRule) `
  'The share of each lever (the factorial start); scenes other than the ramp; the submission thread and EmptySkip2 (not in the set).' $cumPre $null $false
Abba-Item 'cum_move' $cumKeys 24 45 $Low 'pilot' `
  ('L5 cum v2 (pre-registered 2026-12-10), second scene: the low flight (moving, GPU-bound first), the set and schedule of cum_ramp. Expected CAPPED on 2.9.33 (0810: 95 % of the A/A at 90/2): the cap1 headroom rule; ft p95 (application frame time) is printed. ' + $cumRule) `
  'As cum_ramp.' $cumPre $null $false
# cumheavy (2026-12-10, PRE-REGISTERED before any cum_heavy flight; coordinator + pilot decision: the GAIN verdict of the cum set
# comes from this FG-off start, FG turns a gain into margin; it is the decisive cum item and flies first). The CPU-bound scene of
# vbgate vg_cpu (runs\20261210-0900: A/A CPU share 1.00): heavy_germany_f4.miz, FG OFF, DLSS 5 OFF (neuralRendering false, as
# gen-vbgate $ProfCpu), vg_cpu's developer keys (spread 256, pin at creation 1, spread timing 0, log 5 s, TreesByLimit 0 with its
# pinned cost keys, [RtMeasure] LogSec 5), HoldPose, the same F2 / F1 lead. The set = bpack, prefilter (the Cheeky worker cannot
# act here: Cheeky is deployed only with DLSS 5 / foveated DLSS on; with DLSS 5 on, vbgate vg_dlss's A/A CPU share was 0.50, under
# the gate), SubmitThread=0, EmptySkip2=0. The A/A runs with the set ON as shipped ($AaState 'on', the sfilt lesson), then 24 x 45 s
# ABBA = 12 pairs. Read: readout_block5.py (cum_heavy: frame interval GO / KILL / NOT RESOLVED, A/A 0.5 ms, CPU share >= 0.60 of the
# A/A, engagement as cum v2 plus both levers acting in the A/A); pre-flight: preflight-cum2.ps1 Test-CumHeavyKeys.
$heavyKeys = @('bpack', 'prefilter')
$heavyPre = @{ D3D = @{ SubmitThread = '0'; BillboardPack = '272'; BillboardPrefilterCache = '1'; BillboardPinAtCreation = '1'; BillboardVbSpread = '256'; BillboardVbSpreadTiming = '0'; BillboardVbSpreadLogSec = '5'
    TreesByLimit = '0'; TreesByLimitGpuMs = '2.0'; TreesByLimitRtMs = '1.0'; TreesByLimitMarginMs = '1.0'; TreesByLimitPinnedGpuMs = '1.0'
    TreesByLimitPinnedRtMs = '0.5'; TreesByLimitPinnedMarginMs = '0.5'; TreesByLimitSec = '10'; TreesByLimitDwellSec = '60'; TreesByLimitRenderPct = '85' }
  RtMeasure = @{ EmptySkip2 = '0'; LogSec = '5' } }
Abba-Item 'cum_heavy' $heavyKeys 24 45 '@@HEAVY_MISSION@@' 'off' `
  ('L5 cum heavy (pre-registered 2026-12-10): the GAIN verdict of the cum set in the CPU-bound scene of vbgate vg_cpu (heavy_germany_f4, FG OFF, DLSS 5 OFF, vg_cpu''s keys, pose and camera). Set: BillboardPack 272 + BillboardPrefilterCache 1 (B) vs both 0 (A); SubmitThread=0, EmptySkip2=0 at start; the Cheeky worker not in the set (Cheeky not loaded with DLSS 5 off). 90 s A/A with the set ON as shipped (the state that keeps the scene CPU-bound), then 24 x 45 s ABBA (12 pairs). Primary: frame interval B - A: GO one-sided 95 % upper bound < 0, KILL lower bound > 0, else NOT RESOLVED. INVALID: A/A frame interval differs by more than 0.50 ms, the A/A capped, CPU share of the A/A perf verdict seconds under 0.60, a lever not acting in the A/A, a switch not confirmed (B acting, A not, per block). A bad exit is a KILL. REPORT: render-thread ms, DCS GPU use and busy ms, CPU share per state.') `
  'The pilot regime with FG and DLSS 5 (FG turns the gain into margin: cum_ramp / cum_move, not needed for the verdict); the Cheeky transport worker (needs DLSS 5); scenes other than the heavy mission.' `
  $heavyPre @{ prof = @{ neuralRendering = $false; foveatedDlss = $false } } $false $null 20 'on'   # foveatedDlss false: vg_cpu's flown profile (pinned, not left to the pilot draft)
Abba-Item 'g13b' @('tfg') 4 90 $Ramp '2x' `
  'L6 G13 redo with DCS in front: FG 2X base, [ofxr] triple_frame_gen 0 1 1 0 live, 4 x 90 s after a 90 s A/A. REPORT: per block frame interval, render-thread ms and the cadence-3 share (confirms the live switch); every 2 -> 3 pair must agree in sign. The pass table per block comes from the suite phase (GpuPassTiming) read by the existing pass-table tool.' `
  'The work of each pass (the pass table tool).' @{ Suite = @{ GpuPassTiming = '1'; GpuPassStats = '1' } } $null $false @('off', 'on', 'on', 'off')

# ---- write, playlist, plan5.json ---------------------------------------------------------------------------------------------
# cumheavy (2026-12-10): cum_heavy first (the decisive cum item, pilot decision)
$order = @('cum_heavy','submit', 'k2trees', 'srvspan', 'cum_ramp', 'cum_move', 'g13b')
$base = '58cb459e'   # integ/f9-offline after the round 9 merges (the d3d11 submit commit 16130ba3 is inside)
$optionalItems = @('srvspan')   # report-only items, not in the default session (run-block5.ps1 -WithOptional)
$items = @(); $pi = @(); $total = 0.0; $totalAll = 0.0
foreach ($n in $order) {
  $s = $sc[$n]
  $f = Join-Path $b5 "$n.json"; [IO.File]::WriteAllText($f, ($s | ConvertTo-Json -Depth 20), $Utf8)
  $arm = $s.arms[0]; $min = ($arm.estSeconds + $StartSec) / 60.0; $totalAll += $min; if ($n -notin $optionalItems) { $total += $min }
  $req = @()
  foreach ($id in $s.abba.keys) {
    $kd = $KT[$id]
    if ($kd.kind -eq 'engine') { $req += [ordered]@{ commit = $(if ($kd.commit) { $kd.commit } else { $base }); what = "live key [$($kd.section)] $($kd.key): $($kd.what)$(if ($kd.placeholder) { ' (PLACEHOLDER NAME: confirm in block5-keys.json)' })"; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = [string]$kd.key } }
    elseif ($kd.kind -eq 'cheeky') { $req += [ordered]@{ commit = $base; what = "live key $($kd.key): $($kd.what)"; dll = 'cheeky'; string = [string]$kd.key } }
  }
  if ($n -eq 'submit') { $req += [ordered]@{ commit = '16130ba3'; what = 'd3d11 submission thread ([D3D] SubmitThread)'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'SubmitThread' } }
  # r10 (2026-12-10): the submit items fly only on r10 code. cac9e778 = the handoff counters ("d3d submit: handoffs: drains
  # X/frame, worker wakes Y/frame ...", read by readout_block5 handoff_report); 60d8227a = DCS 2.9.33 takes the 2.9.32 layouts
  # (frame_start VisBuildOf maps Visualizer 0x6b127d20: the submit wire refuses an unanalysed Visualizer without it). trial-r9
  # (e5403202) has neither: its pre-flight FAILs these rows, so r9 cannot fly submit / cum_* by mistake.
  # cumv2 (2026-12-10): cum v2 holds SubmitThread=0, so 16130ba3 / cac9e778 are submit-only rows; 60d8227a (DCS 2.9.33 layouts) stays
  # for every r10 item (trial-r9 still cannot fly cum_* by mistake)
  if ($n -eq 'submit') { $req += [ordered]@{ commit = 'cac9e778'; what = 'd3d11 submit handoff counters (r10)'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'd3d submit: handoffs' } }
  if ($n -in 'submit', 'cum_ramp', 'cum_move', 'cum_heavy') {
    $req += [ordered]@{ commit = '60d8227a'; what = 'DCS 2.9.33 takes the 2.9.32 layouts (Visualizer 0x6b127d20; the submit wire needs it)' }
  }
  $items += [ordered]@{ name = $n; file = "block5\$n.json"; arms = @([pscustomobject]@{ name = $arm.name; seconds = [int]$arm.seconds; flightSeconds = [int]$arm.estSeconds; fgMode = $s.fgMode })
    starts = 1; minutes = [Math]::Round($min, 1); optional = ($n -in $optionalItems); keys = @($s.abba.keys); blocks = $s.abba.blocks; blockSec = $s.abba.blockSec
    placeholderKeys = @($s.abba.keys | Where-Object { $KT[$_].placeholder } | ForEach-Object { $KT[$_].key }); requires = $req; measures = $s.measures }
  $pi += [ordered]@{ scenario = $f; arms = $arm.name; label = $n }
}
$nDef = @($items | Where-Object { -not $_.optional }).Count
$total += ($nDef - 1) * 0.5 + 4; $totalAll += ($order.Count - 1) * 0.5 + 4
[IO.File]::WriteAllText((Join-Path $b5 'playlist.json'), ([ordered]@{ items = $pi; pauseSec = 60; readyMinSec = 15; keepGoing = $true } | ConvertTo-Json -Depth 6), $Utf8)
$plan = [ordered]@{ generated = (Get-Date).ToString('s'); generator = 'gen-block5.ps1'; placeholders = @('@@PAYLOAD@@', '@@ENGINE_INI@@', '@@REPO@@', '@@HEAVY_MISSION@@', '@@LIVE@@')
  keys = $KT; blocks = [ordered]@{ block5 = [ordered]@{ items = $items; starts = $nDef; minutes = [Math]::Round($total); startsWithOptional = $items.Count; minutesWithOptional = [Math]::Round($totalAll) } } }
[IO.File]::WriteAllText((Join-Path $Live 'plan5.json'), ($plan | ConvertTo-Json -Depth 8), $Utf8)
foreach ($it in $items) { Write-Host ("  {0,-9} 1 start, ~{1} min, {2} x {3} s{4}" -f $it.name, $it.minutes, $it.blocks, $it.blockSec, $(if ($it.placeholderKeys.Count) { "  PLACEHOLDER keys: $($it.placeholderKeys -join ', ')" })) }
Write-Host ("block5: {0} start(s), about {1} min; with the optional items {2} starts, about {3} min -> {4}" -f $nDef, [Math]::Round($total), $items.Count, [Math]::Round($totalAll), (Join-Path $Live 'plan5.json'))
