#Requires -Version 7
# vbgate (r10, 2026-12-09): the decisive flight of the bottleneck-gated "vb pin" switch. Writes JSON only; starts nothing.
#   pwsh -NoProfile -File gen-vbgate.ps1
# Output (next to this script): vbgate\vbgate.json, planVBGATE.json. Reader: readout_vbgate.py (criteria pre-registered in its
# docstring). Runner: none yet (run-refly.ps1 is hard-wired to planREFLY.json / readout_refly.py; see readout_vbgate.py's
# docstring for the runner a vbgate start needs).
#
# Product under test (worktree r10-vbpin-gate, patch artifacts\audit-2026-12-08\live-ready\r10-vbpin-gate.patch): N4
# ([D3D] TreesByLimit, trees_by_limit.h) judges with a PINNED cost set while every billboard VB is pinned at creation
# ([D3D] BillboardPinAtCreation=1, vb_pin.h CoversNow): stock = the pinned VB without the spread's per-draw hook (what
# vbpin_p's ON blocks flew: frame -0.50 ms CPU-bound, DCS GPU +1.0 ms per frame). The pin itself stays at creation (start-only,
# exact, no per-frame cost); the gate switches only the hook, per second, by the render-thread / GPU gap with hysteresis.
# NEEDS A BUILD of that worktree (the trial-r9 payload has no pinned cost set): the payload must contain the strings
# "TreesByLimitPinnedMarginMs" and "trees by limit: cost set" (planVBGATE.json requires).
#
# Every arm: BillboardVbSpread 256, BillboardPack 272 (the app's defaults with both options on), BillboardPinAtCreation 1, the
# rule's keys written explicitly at their pre-registered values (pinned 1.0 / 0.5 / 0.5 ms, 10 s, dwell 60 s, 85 %).
#   vg_cpu   VERDICT (a): CPU-bound regime of vbpin_p (heavy_germany_f4, FG off, DLSS 5 off). Lever [D3D] TreesByLimit 0 (off) /
#            1 (on) live. Lead, "settle" + 20 s, A/A 2 x 55 s (TreesByLimit 0), then 16 blocks x 60 s in the pattern off on on
#            off on off off on (8 pairs, 8 switches). The rule needs 10 judged seconds after each switch to 1 (replay of vbpin_p:
#            10-20 s in 11 of 12 blocks), so the reader drops the first 25 s of every window.
#   vg_dlss  VERDICT (b): the pilot's DLSS regime without the FG cap (heavy, FG off, DLSS 5 on: the factorial 20261209-0958
#            regime, mixed / GPU-bound, frame interval measurable). Same ABBA. Non-inferiority of the gate.
#   vg_fg    GATE CHECK (b'): the pilot regime itself (F-4E ramp, FG Nvidia auto factor, adaptive cadence, DLSS 5 on):
#            TreesByLimit=1 from the start, 6 x 60 s windows "gate k"; the gate must stay off (no "-> distant trees stock"
#            line). Under the FG cap the frame interval is the cadence, so no ABBA: while the gate stays off the code path
#            is the one TreesByLimit=0 runs (g_treesStock false), non-inferior by identity.
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$A = Split-Path (Split-Path $Live -Parent) -Parent        # ...\artifacts
$tplPath = Join-Path $Live 'template.json'
$Ramp = Join-Path $A 'gpu-review\live\missions\census_f4_germany_f2.miz'
foreach ($f in $tplPath, $Ramp) { if (-not (Test-Path -LiteralPath $f)) { throw "missing: $f" } }
$Utf8 = New-Object Text.UTF8Encoding($false)
$StartSec = 270; $RunnerMin = 4; $PauseMin = 1
$BlockSec = 60; $AaSec = 55; $SettleLead = 20; $Blocks = 16; $GateWin = 6
$Pat = @('off', 'on', 'on', 'off', 'on', 'off', 'off', 'on')
$Reader = '@@LIVE@@\readout_vbgate.py'

function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in $More.Keys) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function Lead { @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
    (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 })) }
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
function KeyStep($K, [string]$V) { Step 'engineini' @{ section = $K.section; set = [ordered]@{ $K.key = $V } } }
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
function Arm([string]$Name, [string]$Mission, [hashtable]$Prof, [hashtable]$More) {
  $a = [ordered]@{ name = $Name; options = @($false); mission = $Mission; seconds = 0; schedule = @(); fgMode = 'normal'; profileOverrides = [pscustomobject]$Prof }
  foreach ($k in $More.Keys) { $a[$k] = $More[$k] }
  [pscustomobject]$a
}

$ProfCpu = @{ frameGen = 'Off'; neuralRendering = $false }        # vg_cpu: FG off, DLSS 5 OFF (CPU-bound, as vbpin_p)
$ProfDlss = @{ frameGen = 'Off'; neuralRendering = $true }        # vg_dlss: FG off, DLSS 5 on (the factorial regime)
$ProfFg = @{ frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; neuralRendering = $true }   # the pilot FG regime
$kGate = [pscustomobject]@{ kind = 'engine'; section = 'D3D'; key = 'TreesByLimit'; off = '0'; on = '1' }
$pre = [ordered]@{
  General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' }
  D3D = [ordered]@{ SmallExactLogSec = '2'; BillboardVbSpread = '256'; BillboardPack = '272'; BillboardPinAtCreation = '1'; BillboardVbSpreadTiming = '0'
    BillboardVbSpreadLogSec = '5'; TreesByLimit = '0'; TreesByLimitGpuMs = '2.0'; TreesByLimitRtMs = '1.0'; TreesByLimitMarginMs = '1.0'
    TreesByLimitPinnedGpuMs = '1.0'; TreesByLimitPinnedRtMs = '0.5'; TreesByLimitPinnedMarginMs = '0.5'; TreesByLimitSec = '10'
    TreesByLimitDwellSec = '60'; TreesByLimitRenderPct = '85' }
  RtMeasure = [ordered]@{ EmptySkip2 = '0'; LogSec = '5' } }

$cpu = Arm 'vg_cpu' '@@HEAVY_MISSION@@' $ProfCpu @{}
Set-Schedule $cpu (@(Abba $kGate $Blocks 'vbgate') + @(Step 'mark' @{ label = 'end' }))
$dls = Arm 'vg_dlss' '@@HEAVY_MISSION@@' $ProfDlss @{}
Set-Schedule $dls (@(Abba $kGate $Blocks 'vbgate') + @(Step 'mark' @{ label = 'end' }))
$fg = Arm 'vg_fg' $Ramp $ProfFg @{ engineIniPre = [pscustomobject]@{ D3D = [pscustomobject]@{ TreesByLimit = '1' } } }
$st = @(Lead) + @(Step 'mark' @{ label = 'settle' }) + @(Step 'wait' @{ seconds = $SettleLead })
foreach ($k in 1..$GateWin) { $st += Step 'mark' @{ label = "gate $k" }; if ($k -eq 3) { $st += Watchdog 'vbgate' }; $st += Step 'wait' @{ seconds = 60 } }
$st += Step 'mark' @{ label = 'end' }
Set-Schedule $fg $st

$s = Get-Content -LiteralPath $tplPath -Raw | ConvertFrom-Json
$s.name = 'vbgate'
$s.measures = 'vbgate (r10): the bottleneck-gated vb pin switch (N4 TreesByLimit with the pinned cost set, BillboardPinAtCreation=1 at load). vg_cpu (VERDICT a): heavy, FG off, DLSS 5 off, TreesByLimit 0/1 live, A/A 2 x 55 s, 16 x 60 s = 8 pairs, 25 s settle: every clean pair judged (rev14: not only the gate-engaged ones), one-sided 95 % bounds of ON - OFF frame interval: fewer than 6 clean pairs NOT RESOLVED, KILL lower > 0, GO upper < 0, PASS upper < +0.15 ms, else NOT RESOLVED; the gate-engaged-only subset is a secondary report (no verdict). vg_dlss (VERDICT b): heavy, FG off, DLSS 5 on, same ABBA, same rule: PASS when upper < +0.15 ms. vg_fg (GATE CHECK b''): ramp, pilot FG + DLSS 5, TreesByLimit=1 for 6 x 60 s: stays off (no switch to stock). Rules: readout_vbgate.py.'
$s.cannotJudge = 'Scenes other than the heavy mission and the ramp; the image (spread, pack and pin are exact, the switch draws the same image); the gate''s rare paths (coverage lost while stock: unit-tested only).'
$s.mission = '@@HEAVY_MISSION@@'
$s.profileOverrides.PSObject.Properties.Remove('frameGen'); $s.profileOverrides.PSObject.Properties.Remove('neuralRendering')   # per arm
$s.engineIniPre = [pscustomobject]($pre | ConvertTo-Json -Depth 5 | ConvertFrom-Json -AsHashtable)
$s.sideEffects = @('DCS kept in front from FLY on (keepDcsFront), no other input; simulated head and gaze; HoldPose', 'pilot profile copy (freeVram off, lowerMonitor off)', 'the pilot profile re-applied after',
  '3 DCS starts (vg_cpu heavy, vg_dlss heavy, vg_fg ramp)', '[D3D] BillboardPinAtCreation 1 at load; TreesByLimit switched live (0 / 1) in vg_cpu / vg_dlss, 1 fixed in vg_fg',
  'vg_cpu: DLSS 5 off, FG off; vg_dlss: DLSS 5 on, FG off; vg_fg: pilot FG (Nvidia auto, adaptive cadence) + DLSS 5')
$s | Add-Member -NotePropertyName fgMode -NotePropertyValue 'normal' -Force
$s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
$s | Add-Member -NotePropertyName arms -NotePropertyValue @($cpu, $dls, $fg) -Force
$s | Add-Member -NotePropertyName flyOrder -NotePropertyValue @('vg_cpu', 'vg_dlss', 'vg_fg') -Force
$s.seconds = (@($cpu, $dls, $fg) | Measure-Object -Property seconds -Maximum).Maximum
Set-TestFlags $s

$dir = Join-Path $Live 'vbgate'
New-Item -ItemType Directory -Force $dir | Out-Null
[IO.File]::WriteAllText((Join-Path $dir 'vbgate.json'), ($s | ConvertTo-Json -Depth 20), $Utf8)
$regime = [ordered]@{ vg_cpu = 'heavy, FG off, DLSS 5 off: ABBA TreesByLimit 0/1 (verdict a, 8 pairs)'; vg_dlss = 'heavy, FG off, DLSS 5 on: ABBA TreesByLimit 0/1 (verdict b, 8 pairs)'; vg_fg = 'ramp, pilot FG + DLSS 5: TreesByLimit 1 fixed (gate check b'')' }
$arms = @(foreach ($a in @($cpu, $dls, $fg)) { [ordered]@{ name = $a.name; seconds = [int]$a.seconds; flightSeconds = [int]$a.estSeconds; regime = $regime[$a.name] } })
$min = (($arms | ForEach-Object { $_.flightSeconds + $StartSec }) | Measure-Object -Sum).Sum / 60.0 + $PauseMin * ($arms.Count - 1) + $RunnerMin
$item = [ordered]@{ name = 'vbgate'; file = 'vbgate\vbgate.json'; arms = $arms; starts = $arms.Count; minutes = [Math]::Round($min, 1)
  key = [ordered]@{ kind = 'engine'; section = 'D3D'; key = 'TreesByLimit'; off = '0'; on = '1' }
  requires = @(@{ what = 'the pinned cost set (r10 build)'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'TreesByLimitPinnedMarginMs' },
    @{ what = 'the cost-set line'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'trees by limit: cost set' },
    @{ what = 'pin at creation key'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'BillboardPinAtCreation' })
  maxStartMinutes = [Math]::Round((($arms | ForEach-Object { $_.flightSeconds } | Measure-Object -Maximum).Maximum + $StartSec) / 60.0, 1) }
$plan = [ordered]@{ generated = (Get-Date).ToString('s'); generator = 'gen-vbgate.ps1'; placeholders = @('@@PAYLOAD@@', '@@ENGINE_INI@@', '@@REPO@@', '@@LIVE@@', '@@HEAVY_MISSION@@')
  blockSec = $BlockSec; aaSec = $AaSec; order = @('vbgate'); blocks = [ordered]@{ vbgate = [ordered]@{ items = @($item); minutes = [Math]::Round($min) } } }
[IO.File]::WriteAllText((Join-Path $Live 'planVBGATE.json'), ($plan | ConvertTo-Json -Depth 10), $Utf8)
Write-Host ("vbgate: {0} starts ({1}), ~{2:N1} min with the round, longest start {3} min -> {4}" -f $arms.Count,
  (($arms | ForEach-Object { "$($_.name) $($_.flightSeconds) s" }) -join ', '), $min, $item.maxStartMinutes, (Join-Path $Live 'planVBGATE.json'))
