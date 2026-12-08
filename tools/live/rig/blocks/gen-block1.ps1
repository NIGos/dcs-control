#Requires -Version 7
# live-prep (2026-12-07): generates the scenario files and playlists of LIVE_PLAN's first live block and night run with
# tools\bench\rigplan.py. Writes JSON only; starts nothing; no DCS, no GPU.
#   pwsh -NoProfile -File gen-block1.ps1 [-Repo <checkout with tools\bench\rigplan.py>]
# Output (next to this script):
#   template.json                 frameab.json (final-audit 2026-12-06) with placeholders instead of machine paths
#   block1\*.json, night\*.json   rigplan's scenario files (placeholders kept)
#   block1\playlist.json, night\playlist.json   the order flown, one item per scenario (each arm = one DCS start)
#   night\levers.json, night\night-plan.json    the night levers (nightrun.py report reads night-plan.json)
#   plan.json                     items, arms, estimated minutes (run-block1.ps1 and readout-block1.ps1 read it)
# Placeholders, filled by run-block1.ps1 from -Trial (and -Repo / -HeavyMission):
#   @@PAYLOAD@@ the engine payload DLL, @@ENGINE_INI@@ the developer ini the runner writes per flight,
#   @@REPO@@ the checkout whose tools\etw and tools\vram the rig runs, @@HEAVY_MISSION@@ the heavy pilot-like mission.
# Verdict audit (2026-12-08): rigplan's block-1 files are post-processed here (Patch-Block1, below): instr gets 6 A/A
# windows before its first toggle and 6 ABBA blocks, live1_cad is one DCS start with x2 x3 x3 x2 blocks (OFXR's live
# triple_frame_gen), g9copy flies 6 windows per arm. -PatchOnly: only that post-processing on the existing block1\*.json
# (no rigplan run) and plan.json / playlists rewritten.
param([string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-live-prep', [switch]$PatchOnly)
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$A = Split-Path (Split-Path $Live -Parent) -Parent        # ...\artifacts
$rigplan = Join-Path $Repo 'tools\bench\rigplan.py'
if (-not $PatchOnly -and -not (Test-Path -LiteralPath $rigplan)) { throw "rigplan.py not found: $rigplan" }
$src = Join-Path $A 'final-audit-2026-12-06\frameab\scenarios\frameab.json'
$ramp = Join-Path $A 'gpu-review\live\missions\census_f4_germany_f2.miz'      # scene 1: F-4E Germany ramp, F1 cockpit
$low = Join-Path $A 'gpu-review\live\missions\census_germany_low.miz'         # scene 2: F-16C autopilot, 500 m, HUD in view
foreach ($f in $src, $ramp, $low) { if (-not (Test-Path -LiteralPath $f)) { throw "missing: $f" } }
$Utf8 = New-Object Text.UTF8Encoding($false)

# ---- post-processing of rigplan's block-1 scenarios (verdict audit 2026-12-08) ---------------------------------------
function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in $More.Keys) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function Lead { @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
    (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 })) }
function Win([int]$N, [string]$Word, [int]$Sec = 20) { foreach ($k in 1..$N) { Step 'mark' @{ label = "win $k $Word" }; Step 'wait' @{ seconds = $Sec } } }
# a sequential schedule: "at" = 15.01, 15.02 ... in order (the runner sorts by leg, then at); seconds = 15 + waits + 5
function Set-Schedule($Arm, [object[]]$Steps) {
  $i = 0; foreach ($s in $Steps) { $i++; $s | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force }
  $Arm.schedule = @($Steps)
  $Arm.seconds = [int](15 + (($Steps | Where-Object { $_.do -eq 'wait' } | Measure-Object -Property seconds -Sum).Sum) + 5)
}
function Patch-Block1([string]$Dir) {
  # instr. G11: 6 A/A windows ("win k aa", 20 s) before the first toggle: same lab profile, mission, pose and [Diag] all 0
  # as live1_aa, nothing toggled yet, so instr is a 3rd A/A launch and G11 gets a verdict in block 1 (+2 min).
  # G3: ABBA 8 -> 6 blocks (off on on off off on). G3 is decided by the black box's own cost (self_us, diag_report),
  # the ABBA is only a gross no-regression guard. Arithmetic: the frame A/B's pair sd is 0.17-0.25 ms (final-audit
  # 2026-12-06: MDE 0.35-0.5 ms per 2-min run ~ 2 sd). MDE = (t.975 + t.80)(df = k-1) x sd / sqrt(k):
  #   k = 4 pairs: (3.182 + 0.978) / 2     = 2.08 sd = 0.35-0.52 ms
  #   k = 3 pairs: (4.303 + 1.061) / 1.732 = 3.10 sd = 0.53-0.78 ms   <- kept: ab_verdict's floor (--min-pairs 3)
  #   k = 2 pairs: (12.71 + 1.376) / 1.414 = 9.96 sd: no guard at all
  # Either way far above 0.02 ms, so the extra pair buys nothing for the decision: -2 min, net 0 with the A/A windows.
  # self_us: 3 ON blocks x ~5 blackbox windows (10 s) after the 6 s settle = ~15 windows, a near-deterministic mean.
  $f = Join-Path $Dir 'instr.json'; $s = Get-Content -LiteralPath $f -Raw | ConvertFrom-Json; $arm = $s.arms[0]
  $old = @($arm.schedule); $tail = @($old | Select-Object -Skip ([Array]::FindIndex($old, [Predicate[object]] { param($x) $x.do -eq 'mark' -and $x.label -eq 'instr all on' }) - 1))
  if ($tail[0].do -ne 'engineini') { throw 'instr: the "instr all on" step is not where expected (rigplan changed?)' }
  $st = @(Lead) + @(Win 6 'aa'); $k = 0
  foreach ($w in 'off', 'on', 'on', 'off', 'off', 'on') {
    $k++; $st += Step 'engineini' @{ section = 'Diag'; set = [ordered]@{ BlackBox = $(if ($w -eq 'on') { '1' } else { '0' }) } }
    $st += Step 'mark' @{ label = "block $k bbox $w" }; $st += Step 'wait' @{ seconds = 60 }
  }
  foreach ($x in $tail) { $x.PSObject.Properties.Remove('at'); $st += $x }
  Set-Schedule $arm $st; $s.seconds = $arm.seconds
  $s.measures = 'G11 3rd A/A launch (6 x 20 s windows before any toggle), then G3 black box: its own cost self_us in the BlackBox ON blocks (diag_report) decides ON at <= 0.02 ms/frame; ABBA 60 s blocks off on on off off on (ab_verdict --metric rt --group bbox) only guards against a gross regression; then B1 terrain items, G6 terrain phases and G8b frame marks on together.'
  [IO.File]::WriteAllText($f, ($s | ConvertTo-Json -Depth 20), $Utf8)
  # live1_cad (G13): one DCS start, 60 s blocks x2 x3 x3 x2 (2 ABBA pairs inside one launch: no launch-to-launch noise in
  # the pass deltas). The profile fixes 2X (frameGenFactor 2: triple_frame_gen 0, adaptive_frame_gen 0, no adaptive
  # cadence); each block writes [ofxr] triple_frame_gen in the flown copy's ofxr_bridge.ini (copyini). OFXR reads it live:
  # the session's 250 ms poll in apply_live_frame_multiplier, since 0157 through the live ini watcher (patch 0157 header).
  # The read-out confirms it from the flight log (cadence-3 share per block) and uses only tables >= 10 s after a switch.
  # Was 2 launches x (165 + 270) s = 14.5 min; now 285 + 270 s = 9.3 min.
  $f = Join-Path $Dir 'live1_cad.json'; $s = Get-Content -LiteralPath $f -Raw | ConvertFrom-Json; $a0 = $s.arms[0]
  $a0.name = 'live1_cad_abba'; $a0.profileOverrides = [pscustomobject]@{ frameGenFactor = 2 }
  $st = @(Lead); $k = 0
  foreach ($w in 'x2', 'x3', 'x3', 'x2') {
    $k++; $st += Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ triple_frame_gen = $(if ($w -eq 'x3') { '1' } else { '0' }); adaptive_frame_gen = '0' } }
    $st += Step 'mark' @{ label = "block $k cad $w" }; $st += Step 'wait' @{ seconds = 60 }
  }
  $st += Step 'mark' @{ label = 'end' }
  Set-Schedule $a0 $st; $s.seconds = $a0.seconds; $s.arms = @($a0); $s.flyOrder = @('live1_cad_abba')
  $s.measures = 'G13: one DCS start, OFXR fixed at 2X by the profile, [ofxr] triple_frame_gen written live (60 s blocks x2 x3 x3 x2, 10 s settle), GPU pass timing on. Read-out: the cadence-3 share per block confirms the live switch; per pass x3 - x2 per block pair (passtab tables).'
  $s.sideEffects = @($s.sideEffects | Where-Object { $_ -notmatch 'DCS starts' } | ForEach-Object { $_ -replace 'OFXR fixed at 2X / 3X', 'OFXR 2X / 3X switched live' })
  [IO.File]::WriteAllText($f, ($s | ConvertTo-Json -Depth 20), $Utf8)
  # g9copy: 9 -> 6 windows per arm (225 -> 165 s). The number is copy GPU ms per FG-on frame over the window (first win
  # mark + 6 s .. end = 114 s). Arithmetic: ~45 app fps x 114 s ~ 5100 frames (>= 80 % FG ~ 4100) per arm; with a per-
  # second sd of the copy cost of <= 0.1 ms (fixed-size copies; upper bound), the mean's 95 % CI is +-1.96 x 0.1 /
  # sqrt(114) = +-0.018 ms against the 0.4 ms A3 decision (4 windows / 74 s: +-0.023 ms, also enough; 6 kept so that
  # T3's seconds table still has ~110 s). -2 min.
  $f = Join-Path $Dir 'g9copy.json'; $s = Get-Content -LiteralPath $f -Raw | ConvertFrom-Json
  foreach ($a in $s.arms) { $word = ($a.name -replace '^g9copy_', ''); Set-Schedule $a (@(Lead) + @(Win 6 "g9 $word") + @(Step 'mark' @{ label = 'end' })) }
  $s.seconds = ($s.arms | Measure-Object -Property seconds -Maximum).Maximum
  [IO.File]::WriteAllText($f, ($s | ConvertTo-Json -Depth 20), $Utf8)
  # live1_aa: the text says what it now gives
  $f = Join-Path $Dir 'live1_aa.json'; $s = Get-Content -LiteralPath $f -Raw | ConvertFrom-Json
  $s.measures = 'G11: 2 launches of the same scene (A/A between DCS starts), 2.0 min in F1 each, a mark every 20 s; with instr''s 6 A/A windows = 3 launches. Verdict: launchvar.py, MDE of a launch-vs-launch A/B with 3 launches per arm <= 0.1 ms, else A/B inside one launch only.'
  [IO.File]::WriteAllText($f, ($s | ConvertTo-Json -Depth 20), $Utf8)
}

$b1 = Join-Path $Live 'block1'; $nt = Join-Path $Live 'night'
if (-not $PatchOnly) {
# ---- template with placeholders
$t = Get-Content -LiteralPath $src -Raw | ConvertFrom-Json
$t.name = 'tpl'
$t.mission = $ramp
$t.engineDevIni = '@@ENGINE_INI@@'
$t.profileOverrides.engineDevPayloadPath = '@@PAYLOAD@@'
$t.profileOverrides.engineDevIniPath = '@@ENGINE_INI@@'
$t.measures = 'live-prep template'; $t.sideEffects = @()
foreach ($k in 'arms', 'schedule', 'flyOrder') { $t.PSObject.Properties.Remove($k) }
$tpl = Join-Path $Live 'template.json'
[IO.File]::WriteAllText($tpl, ($t | ConvertTo-Json -Depth 20), (New-Object Text.UTF8Encoding($false)))

function Invoke-RigPlan([string]$Plan, [string]$Out, [string[]]$More) {
  $a = @($Plan, '--template', $tpl, '--out', $Out, '--repo', '@@REPO@@') + $More
  $o = & py -3 -I $rigplan @a 2>&1
  if ($LASTEXITCODE -ne 0) { throw "rigplan $Plan failed: $o" }
  $o | ForEach-Object { Write-Host "  $_" }
}
foreach ($d in $b1, $nt) { if (Test-Path -LiteralPath $d) { Get-ChildItem -LiteralPath $d -Filter *.json | Remove-Item -Force }; New-Item -ItemType Directory -Force $d | Out-Null }

Write-Host '== block 1'
Invoke-RigPlan 'live1' $b1 @('--holdpose')                                   # live1_aa (lab, 2 launches), live1_cad (pilot, x2/x3), live1_heavy (dropped below)
Remove-Item -LiteralPath (Join-Path $b1 'live1_heavy.json') -Force
Invoke-RigPlan 'g9copy' $b1 @('--profile', 'pilot', '--holdpose', '--minutes', '3')
Invoke-RigPlan 'instr' $b1 @('--holdpose', '--minutes', '3')
Invoke-RigPlan 'vramreg' $b1 @('--profile', 'pilot', '--holdpose', '--minutes', '2')
Invoke-RigPlan 'lazyevict' $b1 @('--profile', 'pilot', '--holdpose', '--minutes', '2')
Invoke-RigPlan 'trim' $b1 @('--profile', 'pilot', '--holdpose', '--minutes', '2.5')
Invoke-RigPlan 'fardepth' $b1 @('--profile', 'pilot', '--holdpose', '--mission2', $low)
Invoke-RigPlan 'heavy' $b1 @('--profile', 'pilot', '--mission', '@@HEAVY_MISSION@@')
Invoke-RigPlan 'vramhog' $b1 @('--profile', 'pilot', '--holdpose')

Write-Host '== night'
$levers = @(@{ name = 'r2'; kind = 'ini'; section = 'D3D'; key = 'BillboardPrefilterCache'; a = '0'; b = '1'; block = 60 })
$lv = Join-Path $nt 'levers.json'
[IO.File]::WriteAllText($lv, (ConvertTo-Json @($levers) -Depth 5), (New-Object Text.UTF8Encoding($false)))
Invoke-RigPlan 'aa5' $nt @('--holdpose')
Invoke-RigPlan 'night' $nt @('--holdpose', '--levers', $lv)
Invoke-RigPlan 'dfr' $nt @('--holdpose', '--mission2', $low)
}
Write-Host '== block 1 post-processing (verdict audit)'
Patch-Block1 $b1

# ---- playlists in the flown order, plan.json with the estimates (runner: seconds + ~270 s per DCS start; ready check between items)
$order = [ordered]@{
  block1 = @('live1_aa', 'live1_cad', 'g9copy', 'instr', 'vramreg', 'lazyevict', 'trim', 'fardepth', 'heavy', 'vramhog')
  night  = @('aa5', 'night1', 'dfr')
}
$plan = [ordered]@{ generated = (Get-Date).ToString('s'); rigplan = $rigplan; placeholders = @('@@PAYLOAD@@', '@@ENGINE_INI@@', '@@REPO@@', '@@HEAVY_MISSION@@'); blocks = [ordered]@{} }
foreach ($blk in $order.Keys) {
  $dir = if ($blk -eq 'block1') { $b1 } else { $nt }
  $items = @(); $pi = @(); $total = 0.0
  foreach ($n in $order[$blk]) {
    $f = Join-Path $dir "$n.json"; if (-not (Test-Path -LiteralPath $f)) { throw "not generated: $f" }
    $sc = Get-Content -LiteralPath $f -Raw | ConvertFrom-Json
    $arms = @($sc.arms | ForEach-Object { [pscustomobject]@{ name = $_.name; seconds = [int]$_.seconds; fgMode = $(if ($_.fgMode) { $_.fgMode } else { $sc.fgMode }) } })
    $min = 0.0; foreach ($a in $arms) { $min += ($a.seconds + 270) / 60.0 }
    $total += $min
    $items += [ordered]@{ name = $sc.name; file = "$blk\$n.json"; arms = @($arms); starts = $arms.Count; minutes = [Math]::Round($min, 1); measures = $sc.measures }
    $pi += [ordered]@{ scenario = $f; arms = ($sc.flyOrder -join ','); label = $sc.name }
  }
  # between items: go-fgdiag's ready check (DCS and its helper gone, GPU memory back under the rig's 8 GB gate) after a
  # 15 s minimum, 60 s at most (was a fixed 60 s): ~0.5 min each in the estimate
  $pause = ($order[$blk].Count - 1) * 0.5
  $total += $pause + 4    # + backup, prep, finish
  $plan.blocks[$blk] = [ordered]@{ items = $items; starts = ($items | ForEach-Object { $_.starts } | Measure-Object -Sum).Sum; minutes = [Math]::Round($total) }
  [IO.File]::WriteAllText((Join-Path $dir 'playlist.json'), ([ordered]@{ items = $pi; pauseSec = 60; readyMinSec = 15; keepGoing = $true } | ConvertTo-Json -Depth 6), (New-Object Text.UTF8Encoding($false)))
  Write-Host ("{0}: {1} items, {2} DCS starts, about {3} min" -f $blk, $items.Count, $plan.blocks[$blk].starts, $plan.blocks[$blk].minutes)
}
[IO.File]::WriteAllText((Join-Path $Live 'plan.json'), ($plan | ConvertTo-Json -Depth 8), (New-Object Text.UTF8Encoding($false)))
Write-Host "wrote $(Join-Path $Live 'plan.json')"
