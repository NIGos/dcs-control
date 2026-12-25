#Requires -Version 7
# fly-r12-fgring2b.ps1: the last two starts (0 1) of fly-r12-fgring2.ps1, whose round 20261222-0755 a blue screen cut; the reader takes the first two from there.
# fly-r12-fgring2.ps1 (2026-12-22, written before any flight): OFXR 0258 private_ring_textures 0 / 1 where the GPU has room: the F-4E ramp under Auto (3X at 30 frames a second, GPU 77 %,
# no pair refused in the minute before the key in 20261222-0513 and -0530), the pilot's profile with DLSS 5, no key pressed. The key is read once a session, so every value is a DCS
# start: 1 0 0 1. In place of fly-r12-fgring.ps1 (fixed 2X, GPU at its limit). Each start: lead, 15 s, the start check, the early check, 100 s. Read by readout_fgring2.py (rules in its header).
#   pwsh -NoProfile -File fly-r12-fgring2.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'fgring2'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_fgring2.py'
function Unfit([int]$V) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ release_offset_unfit = "$V" } } }
$arms = @(foreach ($x in @(@{ n = 'r0b'; v = 0 }, @{ n = 'r1b'; v = 1 })) {
  $st = @(Lead) + @(Unfit 0) + @(Mark 'auto' 15) + @(StartCheck 'rampfg') + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_fgring2.py' }) + @(Mark 'at auto' 100)
  $st += Unfit 1                                                   # only its record: it ends the part
  $st += Mark 'end' 3
  $st += Unfit 0
  $a = New-Arm $x.n $Ramp $st @{ neuralRendering = $true; diagnosticRecorder = $true; diagnosticFrameRecords = $true } 10
  $a | Add-Member -NotePropertyName ofxr -NotePropertyValue ([pscustomobject]@{ private_ring_textures = "$($x.v)" }) -Force
  $a | Add-Member -NotePropertyName diagnostics -NotePropertyValue ([pscustomobject]@{ vram_registry = '1' }) -Force
  $a
})
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' } }
$s = New-Scenario $Item 'fgring2: OFXR 0258 private_ring_textures 0 / 1 under Auto with room on the GPU: memory, refused pairs, late images, GPU time of the synthesis (readout_fgring2.py).' `
  'How it looks; a GPU at its limit; Native; the peak right after the start.' $arms $pre @('2 DCS starts, F-4E ramp, no key pressed', 'the flown copy''s ofxr_bridge.ini: private_ring_textures from the start, vram_registry') 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$w = (@('private_ring_textures'.ToCharArray()) -join "`0") + "`0"
$dll = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter 'XR_APILAYER_XRFrameBridge*.dll' -ErrorAction SilentlyContinue)
$has = @($dll | Where-Object { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)).Contains($w, [StringComparison]::Ordinal) }).Count
Row 'OFXR knows private_ring_textures (0258)' $(if ($has) { 'OK' } else { 'FAIL' }) "$has of $($dll.Count) DLL(s)"
Test-Tools @{ 'census mission' = $Ramp } @('readout_fgring2.py', 'readout_fgoffset.py', 'start_check.py') @('startcheck', 'copyini')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--first', 'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs\20261222-0755', '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
