#Requires -Version 7
# Offline tests of the release matrix (no DCS, no headset): paired statistics, report parsing, the gate rules,
# compare-matrix.ps1's exit codes, the matrix definition, ini edits. Synthetic inputs only.
#   pwsh -File tools\release-matrix\tests\test-matrix.ps1        exit 0 = all passed
$ErrorActionPreference = 'Stop'
$T = Split-Path $PSScriptRoot -Parent
. (Join-Path $T 'matrix-lib.ps1')
$Script:pass = 0; $Script:fail = [Collections.Generic.List[string]]::new()
function Check([string]$Name, [bool]$Ok, [string]$Got = '') { if ($Ok) { $Script:pass++ } else { $Script:fail.Add("$Name$(if ($Got) { " (got: $Got)" })") } }
function Near($a, $b, $eps = 0.001) { $null -ne $a -and [Math]::Abs([double]$a - [double]$b) -le $eps }
$tmp = Join-Path ([IO.Path]::GetTempPath()) "release-matrix-test-$PID"; New-Item -ItemType Directory -Force $tmp | Out-Null

# ---- paired statistics (the module's bench.h method) ---------------------------------------------------------------
$rows = @(
  [pscustomobject]@{ on = 0; frames = 180; rt = 10.0; p = 23.0 }, [pscustomobject]@{ on = 1; frames = 180; rt = 11.0; p = 23.1 },
  [pscustomobject]@{ on = 0; frames = 180; rt = 10.0; p = 23.0 }, [pscustomobject]@{ on = 1; frames = 180; rt = 11.2; p = 23.0 },
  [pscustomobject]@{ on = 0; frames = 180; rt = 10.0; p = 23.0 }, [pscustomobject]@{ on = 1; frames = 180; rt = 10.8; p = 22.9 })
$st = Get-PairedStats $rows 'rt'
# ON blocks vs their OFF neighbours: +10 %, +12 %, +8 % (the last ON block has one neighbour) -> mean 10, sd 2, SE 2/sqrt 3
Check 'stats: change % = mean of the paired differences' (Near $st.changePct 10.0) $st.changePct
Check 'stats: SE = sd / sqrt n' (Near $st.sePct (2 / [Math]::Sqrt(3))) $st.sePct
Check 'stats: 95 % interval with t(2) = 4.30' (Near $st.ci95Pct (4.30 * 2 / [Math]::Sqrt(3)) 0.002) $st.ci95Pct
Check 'stats: means and n' ((Near $st.off 10) -and (Near $st.on 11) -and $st.nPairs -eq 3 -and $st.nBlocks -eq 6 -and (Near $st.deltaAbs 1)) "$($st.off) $($st.on) $($st.nPairs) $($st.nBlocks)"
$rows2 = @($rows | ForEach-Object { $_.PSObject.Copy() }); $rows2[2].rt = -1      # not measured: left out, its neighbours pair with one side
$st2 = Get-PairedStats $rows2 'rt'
Check 'stats: -1 values are left out' ($st2.nPairs -eq 3 -and (Near $st2.off 10)) "$($st2.nPairs) $($st2.off)"
$rows3 = @($rows | ForEach-Object { $_.PSObject.Copy() }); $rows3[1].frames = 0
Check 'stats: blocks with 0 frames are left out' ((Get-PairedStats $rows3 'rt').nPairs -eq 2)
Check 'stats: no ON blocks -> null' ($null -eq (Get-PairedStats @($rows | Where-Object { $_.on -eq 0 }) 'rt'))

# ---- report parsing -------------------------------------------------------------------------------------------------
$rep = @'
==== DcsQvCull test suite 2026-11-23 02:17 ====
suite label: release matrix v1 stock-sparse
-- W1 water skip: GPU frame period and render-thread time, OFF (key 0) / ON ([Water] SkipHiddenWater=3) blocks (w1_water.h, 8 pairs, 90 frames per block) --
  water skip timing: 8 pairs (ON = mode 3), 90 frames per block; ON minus neighbouring OFF (+- standard error): GPU frame period -0.001 +- 0.004 ms; blocks in water_timing_20261123_021812.csv
-- A/B: terrain prefetch fix (OFF = observe, every call to the kernel; ON = repeats skipped) --
bench: start, 16 blocks x 5 s (settle 1.0 s), alternating OFF/ON
==== BENCH RESULT: terrain prefetch fix (observe vs skip) (16 blocks, file bench_20261123_022054.csv) ====
NOTE: frame rate was locked at 45.0 fps (refresh 90 Hz / 2) in both OFF and ON blocks; fps cannot show CPU gains in this run.
  p95_frame_ms                 OFF    23.207  ON    23.178  change  -0.14% +/- 0.35% (within noise)
  render_thread_cpu_ms/frame   OFF     9.920  ON    11.221  change +13.37% +/- 1.71% (significant)
==== end of bench, optimisation restored to OFF ====
-- A/B: shadow recorder (OFF = DCS draws every caster) --
  prefetch fix unavailable this session: bench skipped
==== BENCH RESULT: all engine optimizations vs stock DCS (16 blocks, file bench_20261123_023000.csv) ====
  render_thread_cpu_ms/frame   OFF    10.000  ON    11.000  change +10.00% +/- 1.00% (significant)
==== end of bench, optimisation restored to OFF ====
==== suite finished ====
'@
$r = Read-SuiteReport $rep
Check 'report: label and end' ($r.label -eq 'release matrix v1 stock-sparse' -and $r.ended -eq 'finished') "$($r.label) / $($r.ended)"
Check 'report: two bench sections' ($r.benches.Count -eq 2) $r.benches.Count
Check 'report: bench name, blocks, csv, cap' ($r.benches[0].name -eq 'terrain prefetch fix (observe vs skip)' -and $r.benches[0].blocks -eq 16 -and $r.benches[0].csv -eq 'bench_20261123_022054.csv' -and $r.benches[0].capFps -eq 45.0) ($r.benches[0] | ConvertTo-Json -Compress -Depth 4)
Check 'report: module lines' ((Near $r.benches[0].module['render_thread_cpu_ms/frame'].changePct 13.37) -and (Near $r.benches[0].module['p95_frame_ms'].ci95Pct 0.35))
Check 'report: no cap note -> null' ($null -eq $r.benches[1].capFps)
Check 'report: water csv' ($r.water.csv -eq 'water_timing_20261123_021812.csv')
Check 'report: skipped bench noted' (@($r.skipped | Where-Object { $_ -match 'bench skipped' }).Count -eq 1) ($r.skipped -join '|')
# the report since #77: more notes, a row with too few values (no row for the reader), the pacing part, another last line
$rn = Read-SuiteReport (@'
==== BENCH RESULT: all engine optimizations vs parts off, module loaded (24 blocks, file bench_20261216_203141.csv) ====
NOTE: no frames counted in block 24 (ON) of 24: left out of every figure below (blocks count from 1 here, from 0 in the csv file)
NOTE: OFF and ON are means over all blocks; change is the mean of each ON block's own change against the OFF blocks next to it, which takes out slow drift. The two can differ, even in sign
  render_thread_cpu_ms/frame   OFF    10.000  ON     9.000  change -10.00% +/- 1.00% (significant)
  collect_thread_cpu_ms/frame  OFF     0.080  ON     0.086  change  too few values (pairs: 1)
  frame pacing, ms between DCS's frames; late = over 27.8 ms, half a refresh past the frame budget of 22.2 ms (the detected cap, 45.0 fps = 90 Hz / 2)
    all OFF    frames   3432  worst    61.5  p99    25.0  p99.9    33.0  late 3 (0.09 %)
    24 ON      frames    286  worst    20.0  p99    19.9  p99.9 too few  late 0 (0.00 %)
  pacing NOT MEANINGFUL for what you see: DCS runs at a fraction of the headset's rate (frame generation, reprojection or a cap); these are DCS's own frames, not the ones the headset shows
==== end of bench: the engine optimizations are ON again as configured ====
==== BENCH RESULT: shadow recorder (R17 S3) (4 blocks, file bench_20261216_203300.csv) ====
'@)
$bn = $rn.benches[0]
Check 'report (#77): rows with a figure as before, none from the rest' ($bn.module.Count -eq 1 -and (Near $bn.module['render_thread_cpu_ms/frame'].changePct -10)) ($bn.module.Keys -join ',')
Check 'report (#77): no cap read from the pacing part, nothing noted as skipped' ($null -eq $bn.capFps -and $rn.skipped.Count -eq 0) "$($bn.capFps) / $($rn.skipped -join '|')"
Check 'report (#77): the new last line ends the part' ($rn.benches.Count -eq 2 -and $rn.benches[1].module.Count -eq 0) $rn.benches.Count
Check 'report: aborted suite' ((Read-SuiteReport '==== suite aborted ====').ended -eq 'aborted')

# ---- scene parts from a flight folder (report + csv files) --------------------------------------------------------
$M = Get-Content -LiteralPath (Join-Path $T 'matrix.json') -Raw | ConvertFrom-Json
$fd = Join-Path $tmp 'flight'; $dev = Join-Path $tmp 'dev'; New-Item -ItemType Directory -Force (Join-Path $fd 'module'), $dev | Out-Null
Set-Content -LiteralPath (Join-Path $fd 'module\report_20261123_021711.txt') -Value $rep
$hdr = 'block,on,seconds,frames,fps,frame_ms,p95_ms,process_cpu_ms_per_frame,collect_thread_cpu_ms_per_frame,collect_ms,periph_renderables,focus_renderables,gpu_util,render_thread_cpu_ms_per_frame,render_thread_busy_pct,pass_ms_per_frame,gbuffer_pass_ms_per_frame'
$csv = @($hdr) + @(0..7 | ForEach-Object { $on = $_ % 2; "$_,$on,4.04,182,45.0,22.22,$(23.0 + 0.1 * $on),$(80 - 10 * $on),0.4,0.4,75,68,60,$(10 + $on),50,6,0.4" })
Set-Content -LiteralPath (Join-Path $fd 'module\bench_20261123_022054.csv') -Value $csv
Set-Content -LiteralPath (Join-Path $dev 'water_timing_20261123_021812.csv') -Value (@('block,on,mode,frames,gpu_period_ms,gpu_busy_ms,render_thread_cpu_ms,water_pass_ms,top_pass_ms') + @(0..4 | ForEach-Object { "$_,$($_ % 2),$(3 * ($_ % 2)),90,22.2,11.5,12.0,0.34,7.1" }))
$g = Get-SceneParts $M $fd $dev
Check 'scene: prefetch ok from the csv' ($g.parts.prefetch.status -eq 'ok' -and (Near $g.parts.prefetch.metrics.render_thread_ms.changePct 10.0) -and $g.parts.prefetch.nBlocks -eq 8) ($g.parts.prefetch | ConvertTo-Json -Compress -Depth 5)
Check 'scene: p95 from the csv' ($g.parts.prefetch.metrics.p95_ms -and $g.parts.prefetch.metrics.p95_ms.changePct -gt 0)
Check 'scene: water ok from the dev folder, engaged' ($g.parts.water.status -eq 'ok' -and $g.parts.water.engaged -and (Near $g.parts.water.metrics.render_thread_ms.changePct 0))
Check 'scene: engine csv not kept -> missing' ($g.parts.engine.status -eq 'missing' -and $g.parts.engine.why -match 'not kept') $g.parts.engine.why
Check 'scene: no split filter bench -> missing' ($g.parts.splitFilter.status -eq 'missing')
Check 'scene: fps cap' ($g.info.fpsCap -eq 45.0)

# ---- the gate ------------------------------------------------------------------------------------------------------
function New-Part([double]$Rt, [double]$RtSe, [double]$P95 = 0, [double]$P95Se = 0.2) {
  [ordered]@{ status = 'ok'; offArm = 'stock'; metrics = [ordered]@{ render_thread_ms = [ordered]@{ off = 10; on = 10 * (1 + $Rt / 100); changePct = $Rt; sePct = $RtSe; nPairs = 8 }; p95_ms = [ordered]@{ off = 23; on = 23; changePct = $P95; sePct = $P95Se; nPairs = 8 } } }
}
function New-Res($Parts, [string]$Id = 'stock-sparse', [string]$Status = 'ok') {
  [ordered]@{ schema = 1; matrixVersion = 1; label = 't'; package = @{ cliVersion = 'x'; payloadSha256 = 'ab' }; scenes = @([ordered]@{ id = $Id; status = $Status; fpsCap = 45; parts = $Parts }) } | ConvertTo-Json -Depth 8 | ConvertFrom-Json
}
$gate = $M.gate
function Get-Flags($Old, $New) { @(Compare-MatrixResults $Old $New $gate | Where-Object { $_.flag }) }
function Get-Texts($Items) { (@($Items) | ForEach-Object { $_.text }) -join ' | ' }
$base = New-Res ([ordered]@{ engine = (New-Part -10 0.5); prefetch = (New-Part 0.5 0.7) })
Check 'gate: identical -> no flag' ((Get-Flags $base $base).Count -eq 0) (Get-Texts (Get-Flags $base $base))
$cur = New-Res ([ordered]@{ engine = (New-Part -6.5 0.5); prefetch = (New-Part 0.5 0.7) })      # +3.5 pp, limit max(2 x 0.71, 3) = 3
$fl = Get-Flags $base $cur
Check 'gate: engine effect 3.5 pp worse -> regression flag' ($fl.Count -eq 1 -and $fl[0].rule -eq 'regression' -and $fl[0].part -eq 'engine' -and $fl[0].metric -eq 'render_thread_ms') (Get-Texts $fl)
$cur = New-Res ([ordered]@{ engine = (New-Part -7.1 0.5); prefetch = (New-Part 0.5 0.7) })      # +2.9 pp: under the 3 % floor
Check 'gate: 2.9 pp worse with a small SE -> no flag (3 % floor)' ((Get-Flags $base $cur).Count -eq 0)
$bw = New-Res ([ordered]@{ engine = (New-Part -10 2.0) }); $cur = New-Res ([ordered]@{ engine = (New-Part -5.5 2.0) })   # +4.5 pp, limit 2 x sqrt 8 = 5.66
Check 'gate: 4.5 pp worse with SE 2 each -> no flag (2 x combined SE)' ((Get-Flags $bw $cur).Count -eq 0)
$cur = New-Res ([ordered]@{ engine = (New-Part -4 2.0) })                                       # +6 pp > 5.66
Check 'gate: 6 pp worse with SE 2 each -> flag' ((Get-Flags $bw $cur).Count -eq 1)
$cur = New-Res ([ordered]@{ engine = (New-Part -10 0.5 4.0 0.3); prefetch = (New-Part 0.5 0.7) }) # p95 +4 pp
$fl = Get-Flags $base $cur
Check 'gate: p95 regression -> flag' ($fl.Count -eq 1 -and $fl[0].metric -eq 'p95_ms') (Get-Texts $fl)
$cur = New-Res ([ordered]@{ engine = (New-Part -12 0.5); prefetch = (New-Part 0.5 0.7) })
Check 'gate: improvement -> no flag' ((Get-Flags $base $cur).Count -eq 0)
# cost vs stock in the current run alone
$fl = Get-Flags $null (New-Res ([ordered]@{ prefetch = (New-Part 13.4 0.7) }))
Check 'gate: cost +13.4 % +- 0.7 -> flag without a baseline' ($fl.Count -eq 1 -and $fl[0].rule -eq 'cost') (Get-Texts $fl)
Check 'gate: cost +2.5 % +- 0.5 -> flag' ((Get-Flags $null (New-Res ([ordered]@{ x = (New-Part 2.5 0.5) }))).Count -eq 1)
Check 'gate: cost +2.5 % +- 2.0 -> no flag (within 2 SE)' ((Get-Flags $null (New-Res ([ordered]@{ x = (New-Part 2.5 2.0) }))).Count -eq 0)
Check 'gate: cost +1.9 % +- 0.1 -> no flag (under +2 %)' ((Get-Flags $null (New-Res ([ordered]@{ x = (New-Part 1.9 0.1) }))).Count -eq 0)
Check 'gate: gain -12 % -> no flag' ((Get-Flags $null (New-Res ([ordered]@{ x = (New-Part -12 0.5) }))).Count -eq 0)
# missing things
$fl = Get-Flags $base (New-Res ([ordered]@{ engine = (New-Part -10 0.5) }))
Check 'gate: part in the baseline missing now -> flag' ($fl.Count -eq 1 -and $fl[0].rule -eq 'missing' -and $fl[0].part -eq 'prefetch') (Get-Texts $fl)
$cur = New-Res ([ordered]@{ engine = (New-Part -10 0.5); prefetch = [ordered]@{ status = 'missing'; why = 'bench skipped' } })
Check 'gate: part measured as missing -> flag' ((Get-Flags $base $cur).Count -eq 1)
$fl = Get-Flags $base (New-Res ([ordered]@{ engine = (New-Part -10 0.5); prefetch = (New-Part 0.5 0.7) }) 'stock-dense')
Check 'gate: baseline scene not run -> flag' (@($fl | Where-Object { $_.scene -eq 'stock-sparse' -and $_.rule -eq 'missing' }).Count -eq 1) (Get-Texts $fl)
$fl = Get-Flags $base (New-Res ([ordered]@{ engine = (New-Part -10 0.5) }) 'stock-sparse' 'failed')
Check 'gate: failed scene -> flag' (@($fl | Where-Object { $_.part -eq '*' }).Count -eq 1) (Get-Texts $fl)
# a partial baseline: what it lacks is a note, not a flag
$pb = New-Res ([ordered]@{ engine = (New-Part -10 0.5) })
$all = Compare-MatrixResults $pb (New-Res ([ordered]@{ engine = (New-Part -10 0.5); water = (New-Part 0.1 0.2) })) $gate
Check 'gate: part absent from a partial baseline -> note only' (@($all | Where-Object { $_.flag }).Count -eq 0 -and @($all | Where-Object { $_.part -eq 'water' -and $_.rule -eq 'note' }).Count -eq 1)
$two = [ordered]@{ schema = 1; matrixVersion = 1; scenes = @((New-Res ([ordered]@{ engine = (New-Part -10 0.5) })).scenes[0], (New-Res ([ordered]@{ engine = (New-Part -10 0.5) }) 'atmosx-dense').scenes[0]) } | ConvertTo-Json -Depth 9 | ConvertFrom-Json
$all = Compare-MatrixResults $pb $two $gate
Check 'gate: scene absent from a partial baseline -> note only' (@($all | Where-Object { $_.flag }).Count -eq 0 -and @($all | Where-Object { $_.scene -eq 'atmosx-dense' -and $_.rule -eq 'note' }).Count -ge 1)

# A metric that cannot be judged refuses: it would pass by its own noise, or by its absence.
function Edit-Res([scriptblock]$Edit) { $x = New-Res ([ordered]@{ engine = (New-Part -10 0.5); prefetch = (New-Part 0.5 0.7) }); & $Edit $x.scenes[0].parts.engine | Out-Null; $x }
foreach ($case in @(
    @{ Name = 'SE 4658 % on 5 pairs'; Edit = { param($e) $e.metrics.render_thread_ms.changePct = 900; $e.metrics.render_thread_ms.sePct = 4658; $e.metrics.render_thread_ms.nPairs = 5 } }
    @{ Name = 'one pair'; Edit = { param($e) $e.metrics.render_thread_ms.nPairs = 1 } }
    @{ Name = 'no pair count'; Edit = { param($e) $e.metrics.render_thread_ms.PSObject.Properties.Remove('nPairs') } }
    @{ Name = 'no standard error'; Edit = { param($e) $e.metrics.render_thread_ms.sePct = $null } }
    @{ Name = 'no render-thread time'; Edit = { param($e) $e.metrics.PSObject.Properties.Remove('render_thread_ms') } }
    @{ Name = 'no p95'; Edit = { param($e) $e.metrics.PSObject.Properties.Remove('p95_ms') } }
    @{ Name = 'p95 on one pair'; Edit = { param($e) $e.metrics.p95_ms.nPairs = 1 } })) {
  $bad = Edit-Res $case.Edit
  foreach ($side in @(@{ Name = 'current'; Old = $base; New = $bad }, @{ Name = 'the baseline'; Old = $bad; New = $base })) {
    $fl = @(Get-Flags $side.Old $side.New)
    Check "gate: $($case.Name) in $($side.Name) -> missing flag" ($fl.Count -eq 1 -and $fl[0].rule -eq 'missing' -and $fl[0].part -eq 'engine') (Get-Texts $fl)
  }
}
$noP95 = Edit-Res { param($e) $e.metrics.PSObject.Properties.Remove('p95_ms') }
Check 'gate: a bench without p95 in both runs -> flag' (@(Get-Flags $noP95 $noP95).Count -eq 1)
$water = Edit-Res { param($e) $e.metrics.PSObject.Properties.Remove('p95_ms'); $e | Add-Member -NotePropertyName engaged -NotePropertyValue $true }
Check 'gate: the water part without p95 in both runs -> note only' (@(Get-Flags $water $water).Count -eq 0) (Get-Texts (Get-Flags $water $water))
$idle = Edit-Res { param($e) $e.metrics.PSObject.Properties.Remove('p95_ms'); $e | Add-Member -NotePropertyName engaged -NotePropertyValue $false }
Check 'gate: a part that never engaged -> flag' (@(Get-Flags $water $idle).Count -eq 1)

# ---- compare-matrix.ps1 exit codes ----------------------------------------------------------------------------------
$cmp = Join-Path $T 'compare-matrix.ps1'
$bf = Join-Path $tmp 'b.json'; $cf = Join-Path $tmp 'c.json'; $xf = Join-Path $tmp 'bad.json'
$base | ConvertTo-Json -Depth 9 | Set-Content $bf
New-Res ([ordered]@{ engine = (New-Part -10 0.5); prefetch = (New-Part 0.5 0.7) }) | ConvertTo-Json -Depth 9 | Set-Content $cf
& pwsh -NoProfile -File $cmp -Baseline $bf -Current $cf -Quiet; Check 'compare-matrix: pass -> exit 0' ($LASTEXITCODE -eq 0) $LASTEXITCODE
New-Res ([ordered]@{ engine = (New-Part -5 0.5); prefetch = (New-Part 0.5 0.7) }) | ConvertTo-Json -Depth 9 | Set-Content $cf
& pwsh -NoProfile -File $cmp -Baseline $bf -Current $cf -Quiet -Markdown (Join-Path $tmp 'g.md') -Json (Join-Path $tmp 'g.json'); Check 'compare-matrix: regression -> exit 1' ($LASTEXITCODE -eq 1) $LASTEXITCODE
$gi = (Get-Content (Join-Path $tmp 'g.json') -Raw | ConvertFrom-Json).baseline
Check 'compare-matrix: GATE.json names the baseline''s measured scenes and whether it was partial' ((@($gi.scenes) -join ',') -eq 'stock-sparse' -and $gi.partial -eq $false) ($gi | ConvertTo-Json -Compress)
Check 'compare-matrix: markdown and json written' ((Get-Content (Join-Path $tmp 'g.md') -Raw) -match 'FAIL, 1 flag' -and (Get-Content (Join-Path $tmp 'g.json') -Raw | ConvertFrom-Json).verdict -eq 'fail')
Set-Content $xf '{ not json'
& pwsh -NoProfile -File $cmp -Baseline $bf -Current $xf -Quiet *> $null; Check 'compare-matrix: unusable input -> exit 2' ($LASTEXITCODE -eq 2) $LASTEXITCODE
$pbf = Join-Path $T 'baselines\0.7.0-preview-cdf337d-partial.json'
if (Test-Path -LiteralPath $pbf) {
  & pwsh -NoProfile -File $cmp -Baseline $pbf -Current $pbf -Quiet -Json (Join-Path $tmp 'self.json')
  $j = Get-Content (Join-Path $tmp 'self.json') -Raw | ConvertFrom-Json
  $costParts = @($j.findings | Where-Object { $_.flag } | ForEach-Object { "$($_.rule):$($_.part)" } | Sort-Object)
  Check 'stored baseline against itself: only the known costs flag (prefetch skip, engine in sparse stock)' (($costParts -join ',') -eq 'cost:engine,cost:prefetch') ($costParts -join ',')
}

# ---- matrix definition and ini text ---------------------------------------------------------------------------------
Check 'matrix.json is valid' ((Test-MatrixDefinition $M).Count -eq 0) ((Test-MatrixDefinition $M) -join '; ')
$bad = $M | ConvertTo-Json -Depth 9 | ConvertFrom-Json; $bad.scenes[1].id = $bad.scenes[0].id; $bad.suite.ini.Suite.BenchEngine = '0'; $bad.missions.dense.file = 'x\y.miz'
$bp = Test-MatrixDefinition $bad
Check 'matrix: duplicate id, part without its bench key, mission path -> 3 problems' ($bp.Count -eq 3) ($bp -join '; ')
$t = "[Suite]`r`nQuick=0`r`n`r`n[Bench]`r`nBlocks=4`r`n"
$t = Set-IniText $t 'Suite' 'Quick' '1'; $t = Set-IniText $t 'Suite' 'BenchEngine' '1'; $t = Set-IniText $t 'Dev' 'IniPath' 'x'
Check 'ini: key replaced, key added in its section, new section at the end' ($t -match '(?s)\[Suite\]\r\nQuick=1\r\nBenchEngine=1\r\n\r\n\[Bench\]\r\nBlocks=4.*\[Dev\]\r\nIniPath=x') $t
Check 'relative paths never leave the root' ((Get-RelPath 'C:\a\b' 'C:\a\b\c\d.txt') -eq 'c/d.txt' -and (Get-RelPath 'C:\a\b' 'D:\x\y.txt') -eq 'y.txt' -and (Get-RelPath 'C:\a\b' 'C:\z\y.txt') -eq 'y.txt')

# ---- the CLI of the restore ------------------------------------------------------------------------------------------
$cands = @([pscustomobject]@{ Path = 'C:\inst\DcsVr.Cli.exe'; Version = 'DCS Control 0.7.2' }, [pscustomobject]@{ Path = 'C:\pkg\DcsVr.Cli.exe'; Version = 'DCS Control 0.7.3' })
Check 'restore CLI: applied by 0.7.2 -> the installed 0.7.2' ((Select-RestoreCli $cands '0.7.2').Path -eq 'C:\inst\DcsVr.Cli.exe')
Check 'restore CLI: applied by 0.7.3 -> the package of 0.7.3' ((Select-RestoreCli $cands '0.7.3').Path -eq 'C:\pkg\DcsVr.Cli.exe')
Check 'restore CLI: no CLI of 0.7.1 -> none (BY HAND)' ($null -eq (Select-RestoreCli $cands '0.7.1'))
Check 'restore CLI: version not recorded -> none' ($null -eq (Select-RestoreCli $cands '') -and $null -eq (Select-RestoreCli $cands $null))
$c2 = @([pscustomobject]@{ Path = 'a'; Version = 'DCS Control 0.7.2-preview' }, [pscustomobject]@{ Path = 'b'; Version = 'DCS Control 10.7.2' }, [pscustomobject]@{ Path = 'c'; Version = $null })
Check 'restore CLI: 0.7.2 matches neither 0.7.2-preview nor 10.7.2; a CLI that did not answer is skipped' ($null -eq (Select-RestoreCli $c2 '0.7.2'))
Check 'restore CLI: a preview version matches exactly' ((Select-RestoreCli $c2 '0.7.2-preview').Path -eq 'a')
Check 'restore CLI: the first match wins (installed before the package)' ((Select-RestoreCli @($cands[0], [pscustomobject]@{ Path = 'x'; Version = 'DCS Control 0.7.2' }) '0.7.2').Path -eq 'C:\inst\DcsVr.Cli.exe')

# ---- scene scenarios: simulated head -------------------------------------------------------------------------------
$s0 = $M.scenes[0]
$plain = New-SceneScenario $M $s0 'C:\m\x.miz' 'C:\d\DcsQvCull.ini' 'C:\d\DcsQvCullPayload.dll' $false | ConvertTo-Json -Depth 8 | ConvertFrom-Json
Check 'scene: tracked -> no simHead keys' (-not $plain.PSObject.Properties['simHead'] -and -not $plain.PSObject.Properties['simHeadBase'])
Check 'scene: name, suite schedule, developer files, Free VRAM off' ($plain.name -eq "rm_$($s0.id -replace '-', '_')" -and $plain.arms[0].schedule[0].do -eq 'suite' -and $plain.arms[0].schedule[1].do -eq 'waitsuite' -and $plain.arms[0].profileOverrides.engineDevIniPath -eq 'C:\d\DcsQvCull.ini' -and $plain.arms[0].profileOverrides.freeVram -eq $false) ($plain | ConvertTo-Json -Compress -Depth 6)
$sim = New-SceneScenario $M $s0 'C:\m\x.miz' 'C:\d\DcsQvCull.ini' 'C:\d\DcsQvCullPayload.dll' $true | ConvertTo-Json -Depth 8 | ConvertFrom-Json
Check 'scene: simulated head -> simHead program (a string, as the runner reads it) and frozen base' ($sim.simHead -is [string] -and $sim.simHead -eq 'mode=fixed;x=0;y=0' -and $sim.simHeadBase -eq 'frozen') "$($sim.simHead) / $($sim.simHeadBase)"
Check 'scene: simulated head named in the side effects' ($sim.sideEffects[0] -match 'SIMULATED HEAD')
Check 'scene: otherwise the same scenario' ((($sim | Select-Object -ExcludeProperty simHead, simHeadBase, sideEffects) | ConvertTo-Json -Depth 8 -Compress) -eq (($plain | Select-Object -ExcludeProperty sideEffects) | ConvertTo-Json -Depth 8 -Compress))
$pvr = "12:00:01 [pvr] m_screen_state: 0`r`n12:00:05 slam warning flags: 1`r`n12:01:10 [pvr] m_screen_state: 1`r`n"
Check 'pimax: display awake from the last m_screen_state line' ((Get-PimaxScreenState $pvr).Awake -and (Get-PimaxScreenState $pvr).Line -match '12:01:10')
Check 'pimax: display asleep when the last line says 0' (-not (Get-PimaxScreenState ($pvr + "12:02:00 m_screen_state: 0")).Awake)
Check 'pimax: no m_screen_state line -> null' ($null -eq (Get-PimaxScreenState "slam warning flags: 1`n"))

# ---- restore only: ATMOSX decision and the run-folder plan -------------------------------------------------------------
$recA = [ordered]@{ 'Bazar\a.lua' = 'aa'; 'options.lua' = 'oo' }
Check 'atmosx: as recorded -> none' ((Get-AtmosxRestoreAction $recA ([ordered]@{ 'Bazar\a.lua' = 'aa'; 'options.lua' = 'oo' }) $true).Action -eq 'none')
$ac = Get-AtmosxRestoreAction $recA ([ordered]@{ 'Bazar\a.lua' = 'stock'; 'options.lua' = 'oo' }) $true
Check 'atmosx: off and saved -> restore, the differing path named' ($ac.Action -eq 'restore' -and $ac.Different.Count -eq 1 -and $ac.Different[0] -eq 'Bazar\a.lua') ($ac | ConvertTo-Json -Compress)
Check 'atmosx: off and nothing saved -> by-hand' ((Get-AtmosxRestoreAction $recA ([ordered]@{ 'Bazar\a.lua' = 'absent'; 'options.lua' = 'x' }) $false).Action -eq 'by-hand')
Check 'atmosx: no record (not installed at the start) -> none' ((Get-AtmosxRestoreAction $null $null $false).Action -eq 'none' -and (Get-AtmosxRestoreAction ([ordered]@{}) $null $true).Action -eq 'none')
# a run that died in its second scene, made before run-record.json existed (the files every run writes)
$rd = Join-Path $tmp 'run-died'
New-Item -ItemType Directory -Force (Join-Path $rd 'rig-state'), (Join-Path $rd 'state-backup\DcsControl\originals'), (Join-Path $rd 'atmosx-mod\Bazar') | Out-Null
Set-Content -LiteralPath (Join-Path $rd 'rig-state\draft.json') -Value '{ "profile": { "id": "p1" }, "dcs": "C:\\DCS\\bin\\DCS.exe", "options": "C:\\o\\options.lua" }'
Set-Content -LiteralPath (Join-Path $rd 'state-backup\DcsControl\originals\baseline.json') -Value '{ "state": "applied", "current": { "profileId": "p1", "appVersion": "0.7.2" } }'
[IO.File]::WriteAllLines((Join-Path $rd 'atmosx-before.txt'), @("Bazar\a.lua`taa", "options.lua`too"))
Set-Content -LiteralPath (Join-Path $rd 'options-saved.lua') -Value 'options = {}'
$lockT = 'release matrix (tools\release-matrix\run-matrix.ps1, pid 4242), started 13:10, expected 95 minutes'
Set-Content -LiteralPath (Join-Path $rd 'steps.log') -Value @("2026-11-29 13:10:00 quiet machine after 0 s; quiet lock taken: $lockT", '2026-11-29 13:12:00 screen-saver key now: 0', '2026-11-29 13:20:00 ATMOSX off: 12 entries, 0 hash mismatches after the copy', '2026-11-29 13:40:00 scene stock-dense: suite at FLY+110 s')
$hr = Read-HashRecord (Join-Path $rd 'atmosx-before.txt')
Check 'hash record read back' ($hr.Count -eq 2 -and $hr['Bazar\a.lua'] -eq 'aa' -and $hr['options.lua'] -eq 'oo') ($hr | ConvertTo-Json -Compress)
$pl = Get-RestoreOnlyPlan $rd
Check 'restore plan (old run folder): no problems, not finished' ($pl.problems.Count -eq 0 -and -not $pl.finished -and -not $pl.fromRecord) ($pl.problems -join '; ')
Check 'restore plan: the run''s lock text and pid' ($pl.lockText -eq $lockT -and $pl.runPid -eq 4242) "$($pl.lockText) / $($pl.runPid)"
Check 'restore plan: app applied by 0.7.2, profile p1, draft from rig-state' ($pl.appState -eq 'applied' -and $pl.appliedBy -eq '0.7.2' -and $pl.profileId -eq 'p1' -and $pl.draftPath -like '*rig-state\draft.json') "$($pl.appState) $($pl.appliedBy) $($pl.profileId)"
Check 'restore plan: ATMOSX recorded, turned off, saved; saver key set' ($pl.atmosxRecorded -and $pl.atmosxTurnedOff -and $pl.atmosxSaved -and $pl.saverSet -and -not $pl.simHead)
Add-Content -LiteralPath (Join-Path $rd 'steps.log') -Value '2026-11-29 14:00:00 restore: quiet lock removed'
Check 'restore plan: restore lines in steps.log -> finished' ((Get-RestoreOnlyPlan $rd).finished)
# a run with run-record.json: the record wins
$rn = Join-Path $tmp 'run-new'; New-Item -ItemType Directory -Force (Join-Path $rn 'rig-state') | Out-Null
Copy-Item (Join-Path $rd 'rig-state\draft.json') (Join-Path $rn 'rig-state\draft.json')
[ordered]@{ schema = 1; lockText = 'release matrix (x, pid 77), started 01:00'; quietLock = 'C:\q\quiet.lock'; cli = 'C:\pkg\DcsVr.Cli.exe'; cliVersion = 'DCS Control 0.7.3'; appState = 'applied'; appliedBy = '0.7.2'; profileId = 'p1'; atmosxOff = $false; saverSet = $true; simHead = $true; finished = $false } | ConvertTo-Json | Set-Content (Join-Path $rn 'run-record.json')
$pn = Get-RestoreOnlyPlan $rn
Check 'restore plan (run-record.json): record values' ($pn.fromRecord -and $pn.runPid -eq 77 -and $pn.quietLock -eq 'C:\q\quiet.lock' -and $pn.cli -eq 'C:\pkg\DcsVr.Cli.exe' -and $pn.appliedBy -eq '0.7.2' -and $pn.saverSet -and $pn.simHead -and -not $pn.atmosxTurnedOff -and -not $pn.atmosxRecorded -and $pn.problems.Count -eq 0) ($pn | ConvertTo-Json -Compress -Depth 3)
Check 'restore plan: missing folder / not a run folder -> a problem' ((Get-RestoreOnlyPlan (Join-Path $tmp 'nope')).problems.Count -eq 1 -and (Get-RestoreOnlyPlan (Join-Path $tmp 'flight')).problems.Count -eq 1)
Remove-Item -LiteralPath (Join-Path $rn 'rig-state\draft.json')
Check 'restore plan: no draft -> a problem' (@((Get-RestoreOnlyPlan $rn).problems | Where-Object { $_ -match 'draft' }).Count -eq 1)
# run-matrix.ps1 -RestoreOnly stops before touching anything when the run already restored itself, or the folder is not there
$rm = Join-Path (Split-Path $PSScriptRoot -Parent) 'run-matrix.ps1'   # not $T: PowerShell names ignore case, $t above is ini text
$o = & pwsh -NoProfile -File $rm -RestoreOnly $rd -DryRun 2>&1 | Out-String
Check 'run-matrix -RestoreOnly on a finished run -> exit 2, nothing done' ($LASTEXITCODE -eq 2 -and $o -match 'already ran') "$LASTEXITCODE $($o.Trim())"
& pwsh -NoProfile -File $rm -RestoreOnly (Join-Path $tmp 'nope') *> $null
Check 'run-matrix -RestoreOnly on a missing folder -> exit 2' ($LASTEXITCODE -eq 2) $LASTEXITCODE

Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
Write-Host "release-matrix tests: $Script:pass passed, $($Script:fail.Count) failed"
$Script:fail | ForEach-Object { Write-Host "  FAIL $_" }
exit $(if ($Script:fail.Count) { 1 } else { 0 })
