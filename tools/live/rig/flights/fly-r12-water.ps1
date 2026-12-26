#Requires -Version 7
# fly-r12-water.ps1 (2026-12-23, before any flight): [Water] SkipHiddenWater 0 against 3 where the GPU is the limit and no water is in view, EmptyItemSkip with its view and flight parts on in both. It decides
# whether that option can be on by default again. One start, FG and DLSS 5 off, governor off, users' defaults (the app's own ini).
#   Scene: F-4E on the Germany ramp, cockpit (census_f4_germany_f2.miz): 55 fps with the GPU at 99 % and verdict GPU in round 20261222-0455, no water seen in any view in the ramp rounds of 12-15 and 12-17.
#   The glass scene will not do: water is in its views, the option stands aside there (rounds 20261223-0137, -0243). Gate behind the settling (early_water.py): the GPU limits, all four views are
#   skipped, EmptyItemSkip leaves items out; else the start ends. -Focus 1.5 makes the focus views larger in the whole start, for a second try when the render thread limits.
#   16 blocks 0 3 3 0 ... = 8 pairs. Block: 6 s behind the switch, 20 s measured without a probe, then the engine's GPU map (5 s, time stamps at the pass edges only: no hooks in DCS's context, beside which
#   EmptyItemSkip might stand aside). Rule and bounds: readout_water.py.
# 2026-12-23, reserve form, -Pairs 10 -NoMap: without the engine's GPU map the interval alone decides and a pair takes 52 s. Pairs on this ramp scatter by sd 0.151 ms (round 20261222-0455, 8 pairs):
#   10 pairs prove a gain above 0.09 ms. About 0.1 is expected, so GO and OPEN are both likely; 14 pairs (12 min of blocks) would find 0.1 ms in 4 of 5 tries.
#   pwsh -NoProfile -File fly-r12-water.ps1 -Trial <package> -Commit <sha prefix> [-Focus 1.5] [-PreflightOnly] [-DryRun]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [ValidatePattern('^([12]\.\d+)?$')][string]$Focus = '', [ValidateSet(6, 8, 10, 12, 14)][int]$Pairs = 8, [switch]$NoMap, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = 'water'; $Reader = 'readout_water.py'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$st = @(Lead) + @(Mark 'settle' 70) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_water.py' }); $now = '3'; $k = 0
foreach ($v in @(1..7 | ForEach-Object { '0', '3', '3', '0' })[0..(2 * $Pairs - 1)]) {
  $k++; $w = $(if ($v -eq '3') { 'on' } else { 'off' })
  if ($v -ne $now) { $st += KeyStep 'Water' @{ SkipHiddenWater = $v }; $now = $v }
  $st += @(Mark 'water warm' 6) + @(Mark "water $k $w" 20) + $(if (-not $NoMap) { @(Step 'wait' @{ seconds = 5 }) + @(Step 'mark' @{ label = "map $k $w" }) + @(Step 'suite' @{}) + @(Step 'waitsuite' @{ seconds = 60; count = $k }) + @(Step 'mark' @{ label = 'map over' }) })
}
$st += @(Mark 'end' 5)
$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false; colorMode = 'Off' }
foreach ($n in 'engineCpuOptInflate', 'engineCpuOptTerrain', 'engineCpuOptGroundRoutes', 'engineCpuOptLowPowerPacer', 'cpuBoost', 'gazeDof', 'gVision', 'binauralAudio', 'depthBoost', 'farDepth', 'peripheryStability', 'dlssImprovements') { $prof[$n] = $false }
$arm = New-Arm 'w' $Ramp $st $prof $(if ($NoMap) { 30 } else { 220 })
if ($Focus) { $arm | Add-Member -NotePropertyName quadviews -NotePropertyValue ([pscustomobject]@{ focus_multiplier = $Focus }) -Force }
$arm | Add-Member -NotePropertyName simHead -NotePropertyValue 'mode=fixed;x=0;y=0' -Force; $arm | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '5' }; Governor = [ordered]@{ Enabled = '0' }; Water = [ordered]@{ SkipHiddenWater = '3' }
  Suite = [ordered]@{ HoldPose = '1'; BenchEngine = '0'; GpuPassTiming = '1'; GpuPassTimingMode = 'timestamps'; GpuPassStats = '0'; GapAttrib = '0'; FrameStartGap = '0'; SrvSpanCount = '0'; BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
  D3D = [ordered]@{ EmptyItemSkip = '1'; EmptyItemSkipView = '1'; EmptyItemSkipFlight = '1'; EmptyItemSkipLogSec = '5'; SmallExactLogSec = '2' } }
$s = New-Scenario $Item 'SkipHiddenWater 3 minus 0 on the F-4E Germany ramp, the GPU the limit: frame interval, render-thread loop, GPU time of the G-buffer and water passes, $Pairs pairs (readout_water.py).' 'The picture; a view of water; a head that turns; frame generation; other scenes.' @($arm) $pre @('1 DCS start', '[Water] SkipHiddenWater rewritten live in the developer ini', 'FG off, DLSS 5 off', '16 short runs of the engine''s own test suite (GPU time stamps)') 'normal'
foreach ($n in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $n -NotePropertyValue $prof[$n] -Force }
Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('empty items lever: on, move=', 'water skip: [Water] SkipHiddenWater=', 'gpu passes: ')
Test-Tools @{ 'ramp mission' = $Ramp } @($Reader, 'early_water.py', 'early_limit.py', 'readout_levers.py') @('engineini', 'suite', 'waitsuite')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out (@((Join-Path $Live $Reader), '--run', '@@ROUND@@') + @(if ($NoMap) { '--no-map' })) 'readout-water.json' -DryRun:$DryRun)
