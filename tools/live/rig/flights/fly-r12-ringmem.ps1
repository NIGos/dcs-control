#Requires -Version 7
# fly-r12-ringmem.ps1 (2026-12-23, written before any flight): research N, two memory items of the frame generation layer. Each key is read once a session, so a value is a DCS start.
# 2026-12-23, shortened before any flight: TWO starts, 1 then 0, and windows of 30 s (it was 1 0 0 1 and 90 s). The layer's own count of its bytes was the same to the byte in equal starts
# (round 20261222-0850: 1148.25 and 1148.25 MB against 667.5 and 667.5), so a second pair of starts adds nothing to it; the count is written every 2 s here.
# Every start: F-4E on the ramp, 30 frames a second by the app's own cap (the same work on both sides, room on the GPU), DLSS 5 off; 35 s at 3X, then 35 s at 2X.
#   -What j3    [ofxr] composed_ring_textures (0277). Frame generation NOT foveated: the key applies only there. Users with the foveated kind on have nothing to gain and are not flown.
#   -What j7    J7 alone (K4 rides along in fly-r12-parts.ps1): reserve, about 84 MB for 0.028 ms of GPU (card bench)
#   -What j7k4  the set J7 + K4: [ofxr] current_in_place (0278) and Quad Views' dcsvr_shared_sharpening (0046) together. Foveated frame generation, private_ring_textures 1, and
#               hud_symbology 0 on both sides: with the symbology layer J7 stays off by design. K2 is NOT in it: only its counter is built (fly-r12-memcount.ps1).
# Read by readout_ringmem.py (rules in its header). It cannot see the picture: the WARP tests judge every image; how it looks in flight is the pilot's.
#   pwsh -NoProfile -File fly-r12-ringmem.ps1 -What j3|j7|j7k4 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][ValidateSet('j3', 'j7', 'j7k4')][string]$What, [Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = "ringmem$What"
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Fov = $What -ne 'j3'
function Ofxr([string]$Key, [int]$V) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ $Key = "$V" } } }
$arms = @(foreach ($x in @(@{ n = 'r1a'; v = 1 }, @{ n = 'r0a'; v = 0 })) {
  # release_offset_unfit: only its record; each write of 1 ends a window (as in fly-r12-fgring2.ps1)
  $st = @(Lead) + @(Ofxr 'release_offset_unfit' 0) + @(Mark 'settle' 20) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' }) + @(Mark '3X' 35)
  $st += Ofxr 'release_offset_unfit' 1; $st += Step 'wait' @{ seconds = 3 }; $st += Ofxr 'release_offset_unfit' 0
  $st += Ofxr 'triple_frame_gen' 0; $st += Mark 'to 2X' 10; $st += Mark '2X' 35
  $st += Ofxr 'release_offset_unfit' 1; $st += Mark 'end' 3; $st += Ofxr 'release_offset_unfit' 0
  $a = New-Arm $x.n $Ramp $st @{ frameGen = 'Nvidia'; frameGenFactor = 3; frameGenFoveated = $Fov; neuralRendering = $false; fpsLimit = 'Custom'; renderedFpsCap = 30; diagnosticRecorder = $true; diagnosticFrameRecords = $true } 10
  $k = $(if ($Fov) { [ordered]@{ private_ring_textures = '1'; hud_symbology = '0'; current_in_place = "$($x.v)" } } else { [ordered]@{ composed_ring_textures = "$($x.v)" } })
  $a | Add-Member -NotePropertyName ofxr -NotePropertyValue ([pscustomobject]$k) -Force
  $a | Add-Member -NotePropertyName diagnostics -NotePropertyValue ([pscustomobject]@{ vram_registry = '1'; vram_registry_interval_s = '2' }) -Force
  if ($What -eq 'j7k4') { $a | Add-Member -NotePropertyName quadviews -NotePropertyValue ([pscustomobject]@{ dcsvr_shared_sharpening = "$($x.v)" }) -Force }
  $a
})
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' } }
$s = New-Scenario $Item "$Item`: $(if ($Fov) { "J7$(if ($What -eq 'j7k4') { ' + K4' }), the real frame read from the history" } else { 'J3, the full-size private images as textures behind one runtime swapchain' }), 0 / 1 at 3X and 2X: memory, refused pairs, late and unwritten images (readout_ringmem.py)." `
  'How it looks; a GPU at its limit; what the memory is worth in frames on a card that is short of it.' $arms $pre @('2 DCS starts, F-4E ramp, no key pressed', 'the flown copies of ofxr_bridge.ini and settings.cfg', 'vram_registry') 'normal'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
function Test-Key([string]$Filter, [string]$Key, [switch]$Wide) {
  $w = $(if ($Wide) { (@($Key.ToCharArray()) -join "`0") + "`0" } else { $Key })
  $dll = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter $Filter -ErrorAction SilentlyContinue)
  $has = @($dll | Where-Object { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)).Contains($w, [StringComparison]::Ordinal) }).Count
  Row "$Filter knows $Key" $(if ($has) { 'OK' } else { 'FAIL' }) "$has of $($dll.Count) DLL(s)"
}
if ($Fov) { Test-Key 'XR_APILAYER_XRFrameBridge*.dll' 'current_in_place' -Wide; if ($What -eq 'j7k4') { Test-Key 'XR_APILAYER_MBUCCHIA_quad_views_foveated.dll' 'dcsvr_shared_sharpening' } } else { Test-Key 'XR_APILAYER_XRFrameBridge*.dll' 'composed_ring_textures' -Wide }
Test-Tools @{ 'census mission' = $Ramp } @('readout_ringmem.py', 'readout_fgoffset.py', 'early_generic.py') @('copyini')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live 'readout_ringmem.py'), '--run', '@@ROUND@@', '--what', $What) "readout-$Item.json" -DryRun:$DryRun)
