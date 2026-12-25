#Requires -Version 7
# fly-r12-f1.ps1 (2026-12-23, written before any flight): the counters of C1 / C2 (terrain items of the cascades merged) and of F1 (far world drawn once for both eyes, research F\TONIGHT.md), two DCS
# and of the third terrain item class (research H\TONIGHT.md), two DCS
# starts: the F-4E parked in the heavy scene, the F-16C low over Germany. In each: the third class alone 120 s, C's count alone 120 s, then F1's count 120 s, then its captures (24 frames of both peripheries): cockpit with the head
# turning in both, the outside view in the heavy one. EmptyItemSkip 0. Users' defaults. DCS draws everything itself; NO TIMING of these starts says anything about any lead.
#   pwsh -NoProfile -File fly-r12-f1.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$MenuStart = $true   # read by fly-r12-lib.ps1 New-Scenario
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
. (Join-Path $PSScriptRoot 'autoexec-line.ps1')
$R12Commit = $Commit; $Item = 'f1'; $Reader = 'readout_farshare.py'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
. (Join-Path $PSScriptRoot 'far-steps.ps1')
function FarStart([string]$Name) {
  @(Lead) + @(Mark 'settle' 25) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' })
  @(KeyStep 'Diag' @{ VertItems = '1' }) + @(Mark 'vert items' 120) + @(KeyStep 'Diag' @{ VertItems = '0' })   # the third class alone, first
  @(KeyStep 'Diag' @{ TerrainItems = '1'; TerrainItemsScope = '1'; TerrainItemsMerge = '1' }) + @(Mark 'cascade merge' 120) + @(FarCount)
  @(Step 'simhead' @{ program = $FarTurn }) + @(FarShots $Name) + @(Step 'simhead' @{ program = $FarStill })
  if ($Name -eq 'ramp') { @(Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }) + @(Step 'wait' @{ seconds = 12 }) + @(FarShots 'outside') }
  @(KeyStep 'Diag' @{ TerrainItems = '0'; TerrainItemsScope = '0'; TerrainItemsMerge = '0'; TerrainItemsFar = '0' }) + @(Mark 'end' 5)
}
$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false; colorMode = 'Off' }
foreach ($k in 'engineCpuOptInflate', 'engineCpuOptTerrain', 'engineCpuOptGroundRoutes', 'engineCpuOptLowPowerPacer', 'cpuBoost', 'gazeDof', 'gVision', 'binauralAudio', 'depthBoost', 'farDepth', 'peripheryStability', 'dlssImprovements') { $prof[$k] = $false }
$arms = @((New-Arm 'heavy' $Heavy (FarStart 'ramp') $prof 60), (New-Arm 'low' (Join-Path $Missions 'census_germany_low.miz') (FarStart 'low') $prof 60))
foreach ($a in $arms) { $a | Add-Member -NotePropertyName simHead -NotePropertyValue $FarStill -Force; $a | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Water = [ordered]@{ SkipHiddenWater = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; D3D = [ordered]@{ EmptyItemSkip = '0'; EmptyItemSkipView = '0'; ComputeCull = '0' }
  Suite = [ordered]@{ HoldPose = '1' }; Governor = [ordered]@{ Enabled = '0' }; Diag = [ordered]@{ VertItems = '0'; VertItemsSec = '10'; TerrainItems = '0'; TerrainItemsScope = '0'; TerrainItemsMerge = '0'; TerrainItemsFar = '0'; TerrainItemsFarShots = '0' } }
$s = New-Scenario $Item 'C1, C2, F1: what the counters say of merged cascade items and of far world drawn twice (readout_farshare.py), and three captures of 24 frames for the picture proof.' 'Any time; a GO (no live lever exists).' $arms $pre @('2 DCS starts', 'about 1.7 GB of captures in the round')

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('far share: ', 'cascade merge: ', 'vert items: on, measure only')
Test-Tools @{ 'readout_vert.py' = (Join-Path $Live 'readout_vert.py'); 'mission' = $Heavy; 'low mission' = (Join-Path $Missions 'census_germany_low.miz'); 'far-shots-move.ps1' = (Join-Path $Live 'far-shots-move.ps1') } @($Reader, 'early_generic.py') @('engineini', 'simhead', 'sidescript')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
