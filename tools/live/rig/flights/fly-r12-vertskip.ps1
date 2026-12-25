#Requires -Version 7
# fly-r12-vertskip.ps1 (2026-12-23, before any flight; research H\TONIGHT.md, second half): what leaving out the third class of empty terrain items gains (-What vert, two starts: F-4E parked in heavy
# Germany, F-16C low over Germany), or what the cheaper look at the items gains (-What lean, one start, heavy). FG off, governor off, users' defaults (EmptyItemSkip and its view part on).
#   Each start: the key is on when DCS starts (parked, a list takes the third class in only when it is made); 90 s, then the gate; 330 s with the engine's own split (32 frames with, 32 without);
#   then without the split 60 s with, 60 without, 60 without, the lists made again (75 s), 60 with: for the slow 2 s windows only.
#   GO (readout_vertskip.py, per scene): lower 95 % bound of the mean net above 0, no KILLED or "off for this session" line, slow windows not proven more. NO-GO: upper bound at or below 0. Else OPEN.
#   In flight the lists need EmptyItemSkipFlight=1 (on in 0.8 since levers-low), so it is on in both items.
#   pwsh -NoProfile -File fly-r12-vertskip.ps1 -Trial <package> -Commit <sha prefix> [-What vert|lean] [-PreflightOnly] [-DryRun]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [ValidateSet('vert', 'lean')][string]$What = 'vert', [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$MenuStart = $true   # read by fly-r12-lib.ps1 New-Scenario
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = "$($What)skip"; $Reader = 'readout_vertskip.py'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Key = @{ vert = 'EmptyItemSkipVert'; lean = 'EmptyItemSkipLean' }[$What]; $Low = Join-Path $Missions 'census_germany_low.miz'
function Plan {
  @(Lead) + @(Mark 'settle' 25) + @(Mark 'lists' 90) + @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" })
  @(Mark 'vs split' 330) + @(KeyStep 'RtMeasure' @{ "${Key}Split" = '0' }) + @(Mark 'vs warm' 8) + @(Mark 'vs with' 60)
  @(KeyStep 'D3D' @{ $Key = '0' }) + @(Mark 'vs warm' 8) + @(Mark 'vs without' 60) + @(Mark 'vs without' 60)
  if ($What -eq 'vert') { @(KeyStep 'D3D' @{ EmptyItemSkip = '0' }) + @(Mark 'vs warm' 4) + @(KeyStep 'D3D' @{ EmptyItemSkip = '1'; $Key = '1' }) + @(Mark 'vs warm' 75) } else { @(KeyStep 'D3D' @{ $Key = '1' }) + @(Mark 'vs warm' 8) }
  @(Mark 'vs with' 60) + @(Mark 'end' 5)
}
$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false; colorMode = 'Off' }
foreach ($k in 'engineCpuOptInflate', 'engineCpuOptTerrain', 'engineCpuOptGroundRoutes', 'engineCpuOptLowPowerPacer', 'cpuBoost', 'gazeDof', 'gVision', 'binauralAudio', 'depthBoost', 'farDepth', 'peripheryStability', 'dlssImprovements') { $prof[$k] = $false }
$arms = @(New-Arm 'heavy' $Heavy (Plan) $prof 60); if ($What -eq 'vert') { $arms += New-Arm 'low' $Low (Plan) $prof 60 }
foreach ($a in $arms) { $a | Add-Member -NotePropertyName simHead -NotePropertyValue 'mode=fixed;x=0;y=0' -Force; $a | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force }
$d3d = [ordered]@{ EmptyItemSkip = '1'; EmptyItemSkipView = '1'; EmptyItemSkipFlight = '1'; EmptyItemSkipLogSec = '5'; EmptyItemSkipVert = '0'; EmptyItemSkipLean = '0'; SmallExactLogSec = '2'; ComputeCull = '0' }; $d3d[$Key] = '1'
# 2026-12-23: EmptyItemSkipFlight=1 in both items: 0.8 has it on, so the cheaper look is judged on the lists users get (it was 0 for lean)
$rtm = [ordered]@{ EmptyItemSkipSplit = '0'; EmptyItemSkipVertSplit = '0'; EmptyItemSkipLeanSplit = '0' }; $rtm["${Key}Split"] = '1'
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Water = [ordered]@{ SkipHiddenWater = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Texture = [ordered]@{ StreamDedupe = '1' }; D3D = $d3d; RtMeasure = $rtm
  Suite = [ordered]@{ HoldPose = '1' }; Governor = [ordered]@{ Enabled = '0' }; Diag = [ordered]@{ VertItems = '0'; TerrainItems = '0'; TerrainItemsScope = '0' } }
$s = New-Scenario $Item "The render thread's terrain item loop with $Key and without, from the engine's own pairs of 32 frames (readout_vertskip.py)." 'The picture beyond the lever''s own bit-for-bit checks; frame generation; a gain where the GPU is the limit; the lists'' own cost outside the loop.' $arms $pre @("$($arms.Count) DCS start(s)", 'keys rewritten live in the developer ini', 'FG off, DLSS 5 off') 'normal'
foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }
Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('%s split frames=', 'third class: records=', 'lean frames=')
Test-Tools @{ 'heavy mission' = $Heavy; 'low mission' = $Low } @($Reader, 'early_generic.py') @('engineini', 'simhead')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
