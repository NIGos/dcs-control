#Requires -Version 7
# fly-r12-cascskip.ps1 (2026-12-23, before any flight; research H\TONIGHT.md, "Empty items outside a cascade"): what leaving out the cascades' items outside their own box gains ([D3D] EmptyItemSkipCascade).
# One DCS start, F-4E parked in heavy Germany, FG off, governor off, users' defaults (EmptyItemSkip, its view part and its flight mode on, SkipHiddenWater=3). The key is on when DCS starts.
#   parked   90 s for the lists, then the gate; 240 s with the engine's own split (32 frames with, 32 without); then whole stretches of 60 s: with, without, without, with
#   slow     the rig's camera (F11) goes round the parked aircraft at 16 m/s, 1600 m away and 167 m above it, as a slow low helicopter would; a list of its own made while it stands (65 s), then the
#            same: 210 s with the split, stretches with, without, without, with. The camera moves, not the aircraft: the lever knows the camera only
#   Rule: readout_cascskip.py. GO per scene: lower 95 % bound of the split's net above 0 and its mean 0.05 ms or more, nothing switched off, and in the whole stretches neither the frame time nor its slow
#   end (p95, slow 2 s windows: what loses frames) proven worse. The key ships on only with GO parked and slow not NO-GO.
#   pwsh -NoProfile -File fly-r12-cascskip.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$MenuStart = $true   # read by fly-r12-lib.ps1 New-Scenario
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = 'cascskip'; $Reader = 'readout_cascskip.py'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Ext = Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua'
$Dist = 1600; $El = 6; $Mps = 16
$Rate = $Mps / ($Dist * [Math]::Cos($El * [Math]::PI / 180)) * 180 / [Math]::PI   # degrees a second round the aircraft
function Go([double]$R, [switch]$View) { $c = [ordered]@{}; if ($View) { $c.view = 'free' }; $c.mode = 'setpos'; $c.az0 = 0; $c.rate = [Math]::Round($R, 4); $c.el = $El; $c.dist = $Dist; Step 'orbit' @{ cmd = $c; label = $(if ($R) { "$Mps m/s" } else { '0 m/s' }) } }
function Stretches([string]$P, [int]$Split) {
  @(Mark "cs $P split" $Split) + @(KeyStep 'RtMeasure' @{ EmptyItemSkipCascadeSplit = '0' }) + @(Mark 'cs warm' 6) + @(Mark "cs $P with" 60)
  @(KeyStep 'D3D' @{ EmptyItemSkipCascade = '0' }) + @(Mark 'cs warm' 8) + @(Mark "cs $P without" 60) + @(Mark "cs $P without" 60)
  @(KeyStep 'D3D' @{ EmptyItemSkipCascade = '1' }) + @(Mark 'cs warm' 75) + @(Mark "cs $P with" 60)   # 75 s: a list made meanwhile has no cascade part and is made again
}
$Moving = 20 + 210 + 6 + 60 + 8 + 120 + 75 + 60
$st = @(Lead) + @(Mark 'settle' 25) + @(Mark 'lists' 90) + @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" }) + @(Stretches 'parked' 240)
$st += @(Step 'mark' @{ label = 'cs warm' }) + @(Go 0 -View) + @(KeyStep 'D3D' @{ EmptyItemSkip = '0' }) + @(Step 'wait' @{ seconds = 6 }) + @(KeyStep 'RtMeasure' @{ EmptyItemSkipCascadeSplit = '1' }) + @(KeyStep 'D3D' @{ EmptyItemSkip = '1' }) + @(Step 'wait' @{ seconds = 65 })
$st += @(Go $Rate) + @(Mark 'cs warm' 20) + @(Stretches 'slow' 210) + @(Mark 'end' 5)
$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false; colorMode = 'Off' }
foreach ($k in 'engineCpuOptInflate', 'engineCpuOptTerrain', 'engineCpuOptGroundRoutes', 'engineCpuOptLowPowerPacer', 'cpuBoost', 'gazeDof', 'gVision', 'binauralAudio', 'depthBoost', 'farDepth', 'peripheryStability', 'dlssImprovements') { $prof[$k] = $false }
$arm = New-Arm 'casc' $Heavy $st $prof 60
$arm | Add-Member -NotePropertyName simHead -NotePropertyValue 'mode=fixed;x=0;y=0' -Force; $arm | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Water = [ordered]@{ SkipHiddenWater = '3' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Texture = [ordered]@{ StreamDedupe = '1' }
  D3D = [ordered]@{ EmptyItemSkip = '1'; EmptyItemSkipView = '1'; EmptyItemSkipFlight = '1'; EmptyItemSkipCascade = '1'; EmptyItemSkipVert = '0'; EmptyItemSkipLean = '0'; EmptyItemSkipLogSec = '5'; SmallExactLogSec = '2' }
  RtMeasure = [ordered]@{ EmptyItemSkipSplit = '0'; EmptyItemSkipVertSplit = '0'; EmptyItemSkipLeanSplit = '0'; EmptyItemSkipCascadeSplit = '1' }
  Suite = [ordered]@{ HoldPose = '1' }; Governor = [ordered]@{ Enabled = '0' }; Diag = [ordered]@{ VertItems = '0'; TerrainItems = '0'; TerrainItemsScope = '0' } }
$s = New-Scenario $Item 'EmptyItemSkipCascade with and without, parked and at 16 m/s: the engine''s own pairs of 32 frames, then whole stretches for the frame time and its slow end (readout_cascskip.py).' 'The picture beyond the lever''s own bit-for-bit checks; frame generation; an aircraft that flies itself (the camera moves); speeds above 16 m/s; a gain where the GPU is the limit.' @($arm) $pre @('1 DCS start', 'keys rewritten live in the developer ini', 'FG off, DLSS 5 off', 'the rig moves the outside camera') 'normal'
foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }
Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('cascade split frames=', 'cascade frames=')
$has = (Test-Path -LiteralPath $t.Payload) -and [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)).Contains('cascade split frames=', [StringComparison]::Ordinal)
Row 'the package has the cascade part' $(if ($has) { 'OK' } else { $soft }) 'research/r1222-H 85d2d027 or a branch that holds it'
Row 'the rig can move the camera' $(if ((Test-Path -LiteralPath $Ext) -and (Select-String -LiteralPath $Ext -SimpleMatch "st.mode == 'setpos'" -Quiet)) { 'OK' } else { 'FAIL' }) $Ext
Row 'the slow arc does not close' $(if ($Rate * ($Moving + 15) -lt 350) { 'OK' } else { 'FAIL' }) "$([Math]::Round($Rate * $Moving)) degrees, $Dist m from the aircraft"
Test-Tools @{ 'heavy mission' = $Heavy } @($Reader, 'early_generic.py') @('engineini', 'orbit', 'simhead')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@') 'readout-cascskip.json' -DryRun:$DryRun)
