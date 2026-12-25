#Requires -Version 7
# fly-r12-fgfence2.ps1 (2026-12-23, written before any flight of it): J1 confirmed. OFXR 0276 [ofxr] flow_fence_per_eye 0 / 1 by refused pairs and repeated slots (round 20261223-0841 showed both
# afterwards; its own rule stayed OPEN). F-4E ramp, foveated frame generation, DLSS 5 on. Each start as the app starts it by default: Auto with adaptive cadence, release_offset_unfit=1 (J1 had 0),
# then fixed 2X, then fixed 3X, by the ini keys the app's Live settings write; no key pressed. The key is read once a session, so every value is a DCS start: 0 1 1 0. About 37 min.
# Read by readout_fgfence2.py (the rule is in its header).
#   pwsh -NoProfile -File fly-r12-fgfence2.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'fgfence2'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_fgfence2.py'
function Mode([int]$Adaptive, [int]$Triple) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ triple_frame_gen = "$Triple"; adaptive_frame_gen = "$Adaptive" } } }
$arms = @(foreach ($x in @(@{ n = 'f0a'; v = 0 }, @{ n = 'f1a'; v = 1 }, @{ n = 'f1b'; v = 1 }, @{ n = 'f0b'; v = 0 })) {
  $st = @(Lead) + @(Mark 'auto' 15) + @(StartCheck 'rampfg') + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_fgfence2.py' })
  $st += @(Mode 0 0) + @(Mark 'at 2x' 90) + @(Mode 0 1) + @(Mark 'at 3x' 55) + @(Mode 1 0) + @(Mark 'end' 5)   # every write leaves a live_settings result=228: the reader's windows end there
  $a = New-Arm $x.n $Ramp $st @{ frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; frameGenFoveated = $true; neuralRendering = $true; diagnosticRecorder = $true; diagnosticFrameRecords = $true } 10
  $a | Add-Member -NotePropertyName ofxr -NotePropertyValue ([pscustomobject]@{ flow_fence_per_eye = "$($x.v)" }) -Force
  $a
})
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Water = [ordered]@{ SkipHiddenWater = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' } }
$s = New-Scenario $Item 'J1 confirmed: OFXR 0276 flow_fence_per_eye 0 / 1, refused pairs and repeated slots at 2X; Auto and 3X not worse (readout_fgfence2.py).' `
  'How it looks; the bytes (the bench); 1X of Auto; other scenes.' $arms $pre @("$($arms.Count) DCS starts, F-4E ramp, no key pressed", 'the flown copy''s ofxr_bridge.ini: flow_fence_per_eye from the start; triple_frame_gen and adaptive_frame_gen in flight') 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$w = (@('flow_fence_per_eye'.ToCharArray()) -join "`0") + "`0"
$dll = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter 'XR_APILAYER_XRFrameBridge*.dll' -ErrorAction SilentlyContinue)
$has = @($dll | Where-Object { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)).Contains($w, [StringComparison]::Ordinal) }).Count
Row 'OFXR knows flow_fence_per_eye (0276)' $(if ($has) { 'OK' } else { 'FAIL' }) "$has of $($dll.Count) DLL(s)"
Test-Tools @{ 'census mission' = $Ramp } @('readout_fgfence2.py', 'start_check.py') @('startcheck', 'copyini')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
