#Requires -Version 7
# fly-r12-f1b.ps1 (2026-12-23): F1 again with the corrected counter (research/r1223-F1, d811ab58 or later), one DCS start, about 10 minutes: heavy Germany, F-4E parked. C's and F1's counts together 120 s, then
# 24 frames of both peripheries with the head turning, cockpit and outside. It cannot give a GO: it says whether things beyond 1,000 m look the same from the left eye in DCS's own G-buffer (far_proof.py,
# FAR_D0=1000), and what C1 / C2's receivers are. EmptyItemSkip 0. DCS draws everything itself; NO TIMING of this start says anything about any lead. Not before the bench of the narrow form (REGISTER.md, F1).
#   pwsh -NoProfile -File fly-r12-f1b.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$MenuStart = $true   # read by fly-r12-lib.ps1 New-Scenario
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
. (Join-Path $PSScriptRoot 'autoexec-line.ps1')
$R12Commit = $Commit; $Item = 'f1b'; $Reader = 'readout_farshare.py'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
. (Join-Path $PSScriptRoot 'far-steps.ps1')
function FarStart([string]$Name) {
  @(Lead) + @(Mark 'settle' 25) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' })
  @(KeyStep 'Diag' @{ TerrainItems = '1'; TerrainItemsScope = '1'; TerrainItemsMerge = '1' }) + @(FarCount)
  @(Step 'simhead' @{ program = $FarTurn }) + @(FarShots $Name) + @(Step 'simhead' @{ program = $FarStill })
  if ($Name -eq 'ramp') { @(Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }) + @(Step 'wait' @{ seconds = 12 }) + @(FarShots 'outside') }
  @(KeyStep 'Diag' @{ TerrainItems = '0'; TerrainItemsScope = '0'; TerrainItemsMerge = '0'; TerrainItemsFar = '0' }) + @(Mark 'end' 5)
}
$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false; colorMode = 'Off' }
foreach ($k in 'engineCpuOptInflate', 'engineCpuOptTerrain', 'engineCpuOptGroundRoutes', 'engineCpuOptLowPowerPacer', 'cpuBoost', 'gazeDof', 'gVision', 'binauralAudio', 'depthBoost', 'farDepth', 'peripheryStability', 'dlssImprovements') { $prof[$k] = $false }
$arms = @((New-Arm 'heavy' $Heavy (FarStart 'ramp') $prof 60))
foreach ($a in $arms) { $a | Add-Member -NotePropertyName simHead -NotePropertyValue $FarStill -Force; $a | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Water = [ordered]@{ SkipHiddenWater = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; D3D = [ordered]@{ EmptyItemSkip = '0'; EmptyItemSkipView = '0'; ComputeCull = '0' }
  Suite = [ordered]@{ HoldPose = '1' }; Governor = [ordered]@{ Enabled = '0' }; Diag = [ordered]@{ VertItems = '0'; VertItemsSec = '10'; TerrainItems = '0'; TerrainItemsScope = '0'; TerrainItemsMerge = '0'; TerrainItemsFar = '0'; TerrainItemsFarShots = '0' } }
$s = New-Scenario $Item 'F1 with the corrected counter: far world drawn twice (readout_farshare.py), two captures of 24 frames for the picture proof.' 'Any time; a GO (no live lever exists).' $arms $pre @('1 DCS start', 'about 1.1 GB of captures in the round')

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('far share: ', 'cascade merge: ')
$fixed = (Test-Path -LiteralPath $t.Payload) -and [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)).Contains('nolit=%llu', [StringComparison]::Ordinal)
Row 'counter corrected' $(if ($fixed) { 'OK' } else { $soft }) 'the payload of 20261223-0534 finds no depth: not to be flown again'
Test-Tools @{ 'mission' = $Heavy; 'far-shots-move.ps1' = (Join-Path $Live 'far-shots-move.ps1') } @($Reader, 'early_generic.py') @('engineini', 'simhead', 'sidescript')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@') 'readout-f1.json' -DryRun:$DryRun)
