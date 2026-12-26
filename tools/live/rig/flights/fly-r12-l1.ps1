#Requires -Version 7
# fly-r12-l1.ps1 (2026-12-23, lead L1, before any flight): what Razer and SimHaptic cost the render thread. One start, heavy Germany parked in the cockpit, FG off, governor off: B1's scene, keys and
# reading (fly-r12-rtcore.ps1). Two arms in blocks of 30 s, eight pairs, ABBA: off (as found) / move (both programs' CPU sets on DCS's common cores: off the render core and its sibling).
#   GO: upper 95 % bound of the render thread's cycles below 0, slow windows, recorder waits and frame interval not worse.  NO-GO: lower bound at or above 0.  OPEN: else, with its number.
# l1-move.ps1 moves and puts back, its watchdog too, night-1223.ps1 -RestoreOnly as well. Nothing of DCS or of our module differs between the arms.
# -Admin: the mover runs elevated (SimHaptic does). Without it SimHaptic is left alone and the verdict is Razer's.
#   pwsh -NoProfile -File fly-r12-l1.ps1 -Trial <package> -Commit <sha prefix> [-Admin] [-MenuStart] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Payload = '', [switch]$Admin, [switch]$MenuStart, [switch]$Inflate, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$Here = 'E:\Storage\Code Projects\DCSControl\artifacts\research-2026-12-22\B\flight'
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1'); . (Join-Path $PSScriptRoot 'l1-cpusets.ps1')
$R12Commit = $Commit; if (-not $Payload) { $Payload = Join-Path $Trial 'files\components\dcsqvcull\DcsQvCullPayload.dll' }
$Item = 'l1'; $Reader = Join-Path $Here 'read_rtcore.py'; $Side = Join-Path $PSScriptRoot 'l1-move.ps1'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$st = @(Lead) + @(Mark 'settle' 5) + @(Step 'sidescript' @{ script = $Side; name = 'move'; seconds = 900; args = [ordered]@{ Admin = $(if ($Admin) { '1' } else { '0' }) } }) + @(Mark 'warm' 75)
$n = 0
foreach ($a in @('off', 'move', 'move', 'off') * 4) {
  $n++; $st += @(Mark "rc $n $a" 30)
  if ($n -eq 2) { $st += @(Step 'mark' @{ label = 'gate' }) + @(Step 'watchdog' @{ item = $Item; reader = $Reader }) + @(Mark 'gate over' 5) }
}
$st += @(Mark 'rc done' 10)

$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false; colorMode = 'Off'; engineCpuOptInflate = [bool]$Inflate }
foreach ($k in 'engineCpuOptTerrain', 'engineCpuOptGroundRoutes', 'engineCpuOptLowPowerPacer', 'cpuBoost', 'gazeDof', 'gVision', 'binauralAudio', 'depthBoost', 'farDepth', 'peripheryStability', 'dlssImprovements') { $prof[$k] = $false }
$armObj = New-Arm 'l1' $Heavy $st $prof 60
$armObj | Add-Member -NotePropertyName simHead -NotePropertyValue 'mode=fixed;x=0;y=0' -Force
$armObj | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
# The app's own engine ini, as a user of 0.8 gets it; on top only log intervals, the still pose, the governor off and the placement's own keys. ComputeCull 0: the terrain censuses of the tails
# may not share a start with it, and it acts only while the GPU limits.
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Water = [ordered]@{ SkipHiddenWater = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; CostTiming = '0' }
  Threads = [ordered]@{ WorkerPlacement = '2'; PlaceRecheckMode = '1'; PlaceKeepIdeal = '1'; Census = '0' }; D3D = [ordered]@{ EmptyItemSkip = '1'; EmptyItemSkipLogSec = '10'; SmallExactLogSec = '2'; ComputeCull = '0' }
  Suite = [ordered]@{ HoldPose = '1' }; Governor = [ordered]@{ Enabled = '0' }; TerrainHold = [ordered]@{ On = '0'; WithSkip = '0' }; Diag = [ordered]@{ TerrainItems = '0'; TerrainItemsScope = '0'; TerrainItemsMerge = '0'; TerrainItemsFar = '0'; TerrainItemsFarShots = '0' } }
$s = New-Scenario $Item 'Render-thread cycles a frame with Razer and SimHaptic as found, and with their CPU sets off the render core and its sibling (read_rtcore.py).' `
  'Other programs; other PCs; frame generation and DLSS 5; a gain where the GPU is the limit.' @($armObj) $pre @('1 DCS start', 'CPU sets of Razer and SimHaptic changed in half of the blocks and put back', 'FG off, DLSS 5 off') 'normal'
foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit, payload $Payload)"
Test-Machine $soft
$t = Test-Trial $Trial @()
Test-Tools @{ 'heavy mission' = $Heavy; 'read_rtcore.py' = $Reader; 'l1-move.ps1' = $Side; 'l1-cpusets.ps1' = (Join-Path $PSScriptRoot 'l1-cpusets.ps1') } @('early_generic.py') @('sidescript')
$there = @(Get-Process -Name @($L1Programs.Keys) -ErrorAction SilentlyContinue | Group-Object ProcessName | ForEach-Object { "$($_.Name) $($_.Count)" })   # looks only
Row 'programs to move' $(if ($there.Count) { 'OK' } else { $soft }) $(if ($there.Count) { $there -join ', ' } else { 'neither Razer nor SimHaptic runs: nothing to measure' })
if (-not ($there -match '^SimHaptic')) { Row 'SimHaptic' 'WARN' 'does not run: the verdict would be Razer alone' } elseif (-not $Admin) { Row 'SimHaptic' 'WARN' 'runs elevated and -Admin is not given: left alone, the verdict is Razer alone' }
Row 'no earlier move left open' $(if (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'l1-cpusets.json')) { 'FAIL' } else { 'OK' }) 'l1-cpusets.json'
$pl = Write-Filled $Item $s $Out $Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--run', '@@ROUND@@') "readout-rtcore.json" -DryRun:$DryRun)
