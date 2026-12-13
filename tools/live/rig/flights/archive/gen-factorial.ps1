#Requires -Version 7
<#
README: gen-factorial.ps1 (factorial live start, audit 2026-12-09 method.md items 2, 9, 10)

What it makes: the plan for ONE DCS start that cycles a balanced two-level factorial of N live keys. Every lever is on in half
of the cells, so each lever's effect is read from all cells (standard error ~0.034 ms per lever with 48 cells and a block sd of
0.118 ms), the all-on / all-off cells give the cumulative A/B of the lab regime, and the fitted terms give the leave-one-out.
Writes JSON only; starts nothing; no DCS, no GPU.

Usage
  pwsh -NoProfile -File gen-factorial.ps1 [-LeversFile levers.json] [-Reps 3] [-CellSec 40] [-SettleSec 8] [-AaSec 45]
                                          [-Generators 'E=ABC,F=BCD'] [-OutDir <dir>] [-Name factorial]
  -LeversFile  keys and levels (JSON, see factorial\levers.json after one run: "profile", "pre", "levers"). Default: built in.
               Each lever: name, enabled, kind (engine = a [Section] Key of DcsQvCull.ini written by the rig's 'engineini'
               step; cheeky = a key of the deployed Cheeky ini, rig step 'cheekyini'), section, key, off, on, confirm
               (engine = "config: ini reloaded ... Section.Key a->b" in DcsQvCull.log; cheeky = Cheeky's "DCS Control live
               reload: applied ... Key"), placeholder (true = the key does not exist yet: the generator refuses it while enabled).
  -Reps        replicates of the whole table (default 3). Odd replicates run forward, even ones mirrored, so with an even
               number every lever is orthogonal to a linear drift; with 3 the reader fits the drift (it prints the cost).
  -CellSec     seconds per cell (default 40); -SettleSec of it (default 8) are dropped by the reader after each ini switch
               (the engine re-reads its ini ~1 s, the mark follows the write; confirmation window mark-2 .. mark+10 s).
  -AaSec       the A/A preamble: two windows of this many seconds (default 45 = 90 s) before the first switch, all levers off.
  -Generators  only for more than 4 enabled levers: the added columns of a fractional table (default for 5: E=ABCD (res. V),
               6: E=ABC,F=BCD, 7: E=ABC,F=BCD,G=ACD (res. IV: main effects clear of two-lever interactions, those aliased)).
  Up to 4 levers: full 2^k table, 16 cells in Gray-code order (one key changes per step).
Output (in -OutDir, default factorial\ next to this script):
  <Name>.json     the scenario (placeholders kept: @@PAYLOAD@@ @@ENGINE_INI@@ @@REPO@@ @@HEAVY_MISSION@@) with a "factorial"
                  property: levers, cells (k, rep, bits), cellSec, settleSec, aaSec: the reader's input
  levers.json     the levers file used
  ..\planF.json   (only with the default -OutDir) items / minutes in the plan4.json shape
Marks written: "aa 1", "aa 2", then "cell <k> r<rep> <bits>" (bits in lever order, 1 = on), then "end".
Read it with:  py -3 -I readout_factorial.py --arm <the start's folder> --plan <factorial\<Name>.json>
Default: 4 levers x 16 cells x 3 reps x 40 s + 90 s A/A = 2010 s flight, +270 s start = ~38 min (one start).

Which keys hot-reload (read in the sources, branch integ/f9-offline, native\dcsqvcull\src\main\config_load.inc / worker.inc):
  [D3D] BillboardPack            live (config_load.inc:274 "live"); acts with the spread on and BillboardPinAtCreation=1 from the start
  [RtMeasure] EmptySkip2         live (config_load.inc:311 "all live"; worker.inc:567 reads it each tick)
  [D3D] BillboardPrefilterCache  live (worker.inc:105 stores it into the spread's want flag every worker tick)
  Cheeky DcsTransportWorker      live (Cheeky's own ini reload, per evaluation; block 3 a1live)
  [D3D] SubmitThread             NOT switchable both ways: read at start, a live 1 -> 0 kills it for the session (worker.inc:310).
                                 Lever "submitthread" = the live [D3D] SubmitThreadPause (perf/f9-live-keys 4b177d7c; INVERTED: 0 = the
                                 window open / engaged, 1 = paused, direct calls), disabled here: block 5 'submit' flies it alone.
  DLSS 5 (neuralRendering) is ON in this lab profile (2026-12-09 r9c): Cheeky only loads with it, and a1live's key is Cheeky's;
                                 with it off the a1live switch is never confirmed and the whole start reads INVALID.
#>
param([string]$LeversFile, [int]$Reps = 3, [int]$CellSec = 40, [int]$SettleSec = 8, [int]$AaSec = 45, [string]$Generators, [string]$OutDir, [string]$Name = 'factorial')
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$tplPath = Join-Path $Live 'template.json'
if (-not (Test-Path -LiteralPath $tplPath)) { throw "missing $tplPath" }
$defaultOut = -not $OutDir
if (-not $OutDir) { $OutDir = Join-Path $Live 'factorial' }
$Utf8 = New-Object Text.UTF8Encoding($false)
$StartSec = 270
if ($SettleSec -ge $CellSec - 10) { throw 'SettleSec leaves under 10 s of data per cell' }
if ($Reps -lt 2) { throw 'Reps >= 2 (a replicate is the drift block)' }

# ---- the levers: default set, or the file ---------------------------------------------------------------------------------
$defaults = [ordered]@{
  note = 'Lab regime: FG off, DLSS 5 on (Cheeky must load: a1live is a Cheeky key), heavy mission. lever "on" = the candidate state. vbpin: on = BillboardPack 0 (every billboard VB pinned, the spread hook out), off = 272 (packing over pinned sources, the vbpin CP arm).'
  profile = [ordered]@{ frameGen = 'Off'; neuralRendering = $true }
  pre = [ordered]@{ D3D = [ordered]@{ BillboardPinAtCreation = '1'; BillboardVbSpread = '256'; BillboardVbSpreadTiming = '0'; BillboardVbSpreadLogSec = '5'; SmallExactLogSec = '2' }; RtMeasure = [ordered]@{ LogSec = '5' } }
  levers = @(
    [ordered]@{ name = 'vbpin'; enabled = $true; kind = 'engine'; section = 'D3D'; key = 'BillboardPack'; off = '272'; on = '0'; confirm = 'engine'; placeholder = $false; liveNote = 'config_load.inc:274 live' }
    [ordered]@{ name = 'emptyskip2'; enabled = $true; kind = 'engine'; section = 'RtMeasure'; key = 'EmptySkip2'; off = '0'; on = '1'; confirm = 'engine'; placeholder = $false; liveNote = 'config_load.inc:311 all live' }
    [ordered]@{ name = 'prefilter'; enabled = $true; kind = 'engine'; section = 'D3D'; key = 'BillboardPrefilterCache'; off = '0'; on = '1'; confirm = 'engine'; placeholder = $false; liveNote = 'worker.inc:105 per tick' }
    [ordered]@{ name = 'a1live'; enabled = $true; kind = 'cheeky'; section = ''; key = 'DcsTransportWorker'; off = '0'; on = '1'; confirm = 'cheeky'; placeholder = $false; liveNote = 'Cheeky live ini reload (block 3 a1live)' }
    [ordered]@{ name = 'submitthread'; enabled = $false; kind = 'engine'; section = 'D3D'; key = 'SubmitThreadPause'; off = '1'; on = '0'; confirm = 'engine'; placeholder = $false; liveNote = 'live (perf/f9-live-keys 4b177d7c), INVERTED: 0 = engaged, 1 = paused; needs SubmitThread=1 at start; flown alone in block 5 submit' }
  )
}
$cfg = if ($LeversFile) { Get-Content -LiteralPath $LeversFile -Raw | ConvertFrom-Json -AsHashtable } else { $defaults | ConvertTo-Json -Depth 8 | ConvertFrom-Json -AsHashtable }
$Levers = @($cfg.levers | Where-Object { $_.enabled })
foreach ($lv in $Levers) { if ($lv.placeholder) { throw "lever '$($lv.name)' is a placeholder (key $($lv.key) does not exist yet): set enabled=false or put in the real key and placeholder=false" } }
$NL = $Levers.Count
if ($NL -lt 2) { throw 'at least 2 enabled levers' }
if ($NL -gt 7) { throw 'more than 7 levers: not a one-start design' }

# ---- the table: Gray order over the base columns, added columns by generators ----------------------------------------------
$baseN = [Math]::Min($NL, 4)
$gen = @{}
if ($NL -gt 4) {
  $g = $Generators
  if (-not $g) { $g = switch ($NL) { 5 { 'E=ABCD' } 6 { 'E=ABC,F=BCD' } 7 { 'E=ABC,F=BCD,G=ACD' } } }
  foreach ($p in $g -split ',') { $m = [regex]::Match($p.Trim(), '^([A-G])=([A-D]+)$'); if (-not $m.Success) { throw "bad generator '$p'" }; $gen[$m.Groups[1].Value] = $m.Groups[2].Value }
  foreach ($j in $baseN..($NL - 1)) { if (-not $gen.ContainsKey([string][char](65 + $j))) { throw "no generator for column $([char](65 + $j))" } }
}
$table = @()
foreach ($i in 0..([Math]::Pow(2, $baseN) - 1)) {
  $gr = $i -bxor ($i -shr 1)
  $bits = @(foreach ($j in 0..($baseN - 1)) { ($gr -shr $j) -band 1 })
  if ($NL -gt $baseN) { foreach ($j in $baseN..($NL - 1)) { $x = 0; foreach ($c in $gen[[string][char](65 + $j)].ToCharArray()) { $x = $x -bxor $bits[[int]$c - 65] }; $bits += $x } }
  $table += , ($bits -join '')
}
$cells = @(); $cn = 0
foreach ($r in 1..$Reps) {
  $seq = if ($r % 2 -eq 1) { $table } else { @($table[($table.Count - 1)..0]) }
  foreach ($b in $seq) { $cn++; $cells += [ordered]@{ k = $cn; rep = $r; bits = $b } }
}

# ---- the schedule ----------------------------------------------------------------------------------------------------------
function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($q in $More.Keys) { $h[$q] = $More[$q] }; [pscustomobject]$h }
$steps = @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
  (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 }))
foreach ($w in 1, 2) { $steps += Step 'mark' @{ label = "aa $w" }; $steps += Step 'wait' @{ seconds = $AaSec } }
$state = '0' * $NL
foreach ($c in $cells) {
  $bySec = [ordered]@{}; $cheeky = [ordered]@{}
  foreach ($j in 0..($NL - 1)) {
    if ($c.bits[$j] -ne $state[$j]) {
      $lv = $Levers[$j]; $val = if ($c.bits[$j] -eq '1') { [string]$lv.on } else { [string]$lv.off }
      if ($lv.kind -eq 'cheeky') { $cheeky[$lv.key] = $val } else { if (-not $bySec.Contains($lv.section)) { $bySec[$lv.section] = [ordered]@{} }; $bySec[$lv.section][$lv.key] = $val }
    }
  }
  foreach ($sec in $bySec.Keys) { $steps += Step 'engineini' @{ section = $sec; set = $bySec[$sec] } }
  if ($cheeky.Count) { $steps += Step 'cheekyini' @{ set = $cheeky } }
  $steps += Step 'mark' @{ label = "cell $($c.k) r$($c.rep) $($c.bits)" }; $steps += Step 'wait' @{ seconds = $CellSec }
  $state = $c.bits
}
$steps += Step 'mark' @{ label = 'end' }
$i = 0; $wsum = 0
foreach ($s in $steps) { $i++; $s | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force; if ($s.do -eq 'wait') { $wsum += [int]$s.seconds } }

# ---- the scenario ----------------------------------------------------------------------------------------------------------
$arm = [ordered]@{ name = $Name; options = @($false); mission = '@@HEAVY_MISSION@@'; seconds = [int](15 + $wsum + 5); schedule = @($steps) }
$offCheeky = [ordered]@{}; foreach ($lv in $Levers) { if ($lv.kind -eq 'cheeky') { $offCheeky[$lv.key] = [string]$lv.off } }
if ($offCheeky.Count) { $arm.cheekyIni = [pscustomobject]$offCheeky }
$arm = [pscustomobject]$arm
$arm | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int](5 + 15 + $wsum)) -Force
$s = Get-Content -LiteralPath $tplPath -Raw | ConvertFrom-Json
$s.name = $Name; $s.mission = '@@HEAVY_MISSION@@'
$s.measures = "Factorial live start (method.md items 2, 9, 10): $NL live levers ($(($Levers | ForEach-Object name) -join ', ')), $($table.Count) cells x $Reps replicates x $CellSec s after a $($AaSec * 2) s A/A preamble, FG off, DLSS 5 on (Cheeky loaded for a1live), heavy mission. Per lever: effect on the render thread's own work time per frame and on the frame interval, non-inferior when the one-sided 95 % upper bound is under +0.15 ms; the cumulative (all on vs all off) must be faster (upper bound under 0) on both; leave-one-out per lever. Reader: readout_factorial.py."
$s.cannotJudge = 'The pilot regime (FG on: multithread protection makes d3d11 calls 3x dearer); other scenes; GPU time (separate GPU blocks); image equality.'
foreach ($kv in $cfg.profile.GetEnumerator()) { $s.profileOverrides | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }
$s.profileOverrides | Add-Member -NotePropertyName freeVram -NotePropertyValue $false -Force
$s.profileOverrides | Add-Member -NotePropertyName lowerMonitor -NotePropertyValue $false -Force
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' } }
function AddPre([string]$Sec, [string]$Key, [string]$Val) { if (-not $pre.Contains($Sec)) { $pre[$Sec] = [ordered]@{} }; $pre[$Sec][$Key] = $Val }
foreach ($sec in $cfg.pre.Keys) { foreach ($q in $cfg.pre[$sec].Keys) { AddPre $sec $q ([string]$cfg.pre[$sec][$q]) } }
foreach ($lv in $Levers) { if ($lv.kind -eq 'engine') { AddPre $lv.section $lv.key ([string]$lv.off) } }   # every lever starts off
$s.engineIniPre = [pscustomobject]$pre
$s.sideEffects = @('DCS kept in front from FLY on (keepDcsFront), no other input; simulated head and gaze; HoldPose', 'pilot profile copy (freeVram off, lowerMonitor off), frame generation off, DLSS 5 on', 'the pilot profile re-applied after', '1 DCS start; ini keys switched live (engineini / cheekyini steps)')
$s | Add-Member -NotePropertyName fgMode -NotePropertyValue 'normal' -Force
$s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
$s | Add-Member -NotePropertyName arms -NotePropertyValue @($arm) -Force
$s | Add-Member -NotePropertyName flyOrder -NotePropertyValue @($Name) -Force
$s.seconds = $arm.seconds
$s | Add-Member -NotePropertyName keepDcsFront -NotePropertyValue $true -Force
$meta = [ordered]@{ version = 1; design = $(if ($NL -le 4) { "full 2^$NL" } else { "fractional 2^($NL-$($NL - 4)) $(($gen.GetEnumerator() | Sort-Object Name | ForEach-Object { "$($_.Name)=$($_.Value)" }) -join ',')" })
  levers = @($Levers | ForEach-Object { [ordered]@{ name = $_.name; kind = $_.kind; section = $_.section; key = $_.key; off = [string]$_.off; on = [string]$_.on; confirm = $_.confirm } })
  reps = $Reps; cellSec = $CellSec; settleSec = $SettleSec; aaSec = $AaSec; cells = @($cells)
  # fact2 (2026-12-09): validity gates per metric (readout_factorial.py GATES_R2); the primary decides, the secondary only labels
  gates = [ordered]@{ rules = 'r2'; changed = '2026-12-09 (fact2, after run 20261209-0958)'
    why = 'the primary frame interval decides validity; the secondary rt_us/f (incl. barrier spin) only labels its own table'
    primary = [ordered]@{ metric = 'frame interval (mean of 1000/fps)'; aaDriftMaxMs = 0.5; cellSdMaxMs = $null; role = 'validity' }
    secondary = [ordered]@{ metric = 'rt_us/f (render-thread cycles incl. barrier spin)'; aaDriftMaxMs = 0.3; cellSdMaxMs = 0.25; role = 'label' }
    engagement = 'per lever per cell from the logs (readout_factorial.py ENGAGE): INERT / PARTIAL / LEAK levers are not judged (INVALID for the lever, never KILL / NO-GO); the cumulative only when every lever engaged; --early aborts on INERT / LEAK' } }
$s | Add-Member -NotePropertyName factorial -NotePropertyValue ([pscustomobject]$meta) -Force

New-Item -ItemType Directory -Force $OutDir | Out-Null
$f = Join-Path $OutDir "$Name.json"
[IO.File]::WriteAllText($f, ($s | ConvertTo-Json -Depth 20), $Utf8)
[IO.File]::WriteAllText((Join-Path $OutDir 'levers.json'), ([ordered]@{ note = $cfg.note; profile = $cfg.profile; pre = $cfg.pre; levers = $cfg.levers } | ConvertTo-Json -Depth 8), $Utf8)
$minutes = [Math]::Round(($arm.estSeconds + $StartSec) / 60.0, 1)
if ($defaultOut) {
  $plan = [ordered]@{ generated = (Get-Date).ToString('s'); generator = 'gen-factorial.ps1'; placeholders = @('@@PAYLOAD@@', '@@ENGINE_INI@@', '@@REPO@@', '@@HEAVY_MISSION@@')
    blocks = [ordered]@{ factorial = [ordered]@{ items = @([ordered]@{ name = $Name; file = "factorial\$Name.json"; arms = @([ordered]@{ name = $Name; seconds = $arm.seconds; flightSeconds = $arm.estSeconds; fgMode = 'normal'; optional = $false })
      starts = 1; startsWithOptional = 1; minutes = $minutes; minutesWithOptional = $minutes; optional = $false; clickFly = $false; requires = @(); measures = $s.measures }); starts = 1; minutes = $minutes } } }
  [IO.File]::WriteAllText((Join-Path $Live 'planF.json'), ($plan | ConvertTo-Json -Depth 10), $Utf8)
}
Write-Host ("factorial: {0} levers ({1}), {2}, {3} cells x {4} reps x {5} s (settle {6} s) + A/A {7} s; flight {8} s, ~{9} min with the start -> {10}" -f $NL, (($Levers | ForEach-Object name) -join ' '), $meta.design, $table.Count, $Reps, $CellSec, $SettleSec, ($AaSec * 2), $arm.estSeconds, $minutes, $f)
