#Requires -Version 7
# fly-r12-fgfence.ps1 (2026-12-23, written before any flight): J1, OFXR 0276 [ofxr] flow_fence_per_eye 0 / 1 at fixed 2X, foveated frame generation, DLSS 5 on, F-4E ramp: there the GPU is at its
# limit and the real frames stay under 45 a second (rounds 20261222-0513, -0530), the only place where the second eye's optical flow meets DCS's next frame. The key is read once a session,
# so every value is a DCS start: 1 0 0 1 (-Starts 2: 1 0). Only after the bench STEREO_LAYERS gave equal bytes on the card. Read by readout_fgfence.py (rules in its header).
#   pwsh -NoProfile -File fly-r12-fgfence.ps1 -Trial <package> -Commit <sha prefix> [-Starts 4|2] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [ValidateSet(2, 4)][int]$Starts = 4, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'fgfence'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_fgfence.py'
function Unfit([int]$V) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ release_offset_unfit = "$V" } } }
$arms = @(foreach ($x in @(@(@{ n = 'f1a'; v = 1 }, @{ n = 'f0a'; v = 0 }, @{ n = 'f0b'; v = 0 }, @{ n = 'f1b'; v = 1 }) | Select-Object -First $Starts)) {
  $st = @(Lead) + @(Unfit 0) + @(Mark 'settle' 15) + @(StartCheck 'rampfg') + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_fgfence.py' }) + @(Mark 'at 2x' 110)
  $st += Unfit 1                                                   # only its record: it ends the part
  $st += Mark 'end' 3
  $st += Unfit 0
  $a = New-Arm $x.n $Ramp $st @{ frameGen = 'Nvidia'; frameGenFactor = 2; frameGenFoveated = $true; neuralRendering = $true; diagnosticRecorder = $true; diagnosticFrameRecords = $true } 10
  $a | Add-Member -NotePropertyName ofxr -NotePropertyValue ([pscustomobject]@{ flow_fence_per_eye = "$($x.v)" }) -Force
  $a
})
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Water = [ordered]@{ SkipHiddenWater = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' } }
$s = New-Scenario $Item 'J1: OFXR 0276 flow_fence_per_eye 0 / 1 at fixed 2X, GPU at its limit: frames handed over unwritten, flow wait, late images (readout_fgfence.py).' `
  'How it looks; the bytes (the bench); 3X; a GPU with room.' $arms $pre @("$Starts DCS starts, F-4E ramp, no key pressed", 'the flown copy''s ofxr_bridge.ini: flow_fence_per_eye from the start') 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$w = (@('flow_fence_per_eye'.ToCharArray()) -join "`0") + "`0"
$dll = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter 'XR_APILAYER_XRFrameBridge*.dll' -ErrorAction SilentlyContinue)
$has = @($dll | Where-Object { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)).Contains($w, [StringComparison]::Ordinal) }).Count
Row 'OFXR knows flow_fence_per_eye (0276)' $(if ($has) { 'OK' } else { 'FAIL' }) "$has of $($dll.Count) DLL(s)"
Test-Tools @{ 'census mission' = $Ramp } @('readout_fgfence.py', 'start_check.py') @('startcheck', 'copyini')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
