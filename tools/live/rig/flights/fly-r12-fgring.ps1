#Requires -Version 7
# fly-r12-fgring.ps1 (2026-12-21, written before any flight): OFXR 0258, `[ofxr] private_ring_textures` 0 / 1, read at session start: video memory of the private rings, and that
# neither the refused pairs nor the late images nor the GPU time go up. Fixed 2X on the F-4E ramp, the pilot's profile with DLSS 5, `[diagnostics] vram_registry=1`; read by
# readout_fgring.py (its header has the lines). The start at 0 is the 'fgn' start of fly-r12-fgoffset.ps1 of the same night (-First <its round>): one start is saved. Without -First
# both are flown. Each: Auto 15 s, the start check, the frame generation key once (Auto -> 2x), 3 min (2026-12-22, was 5: the memory is still after seconds); the first minute at 2X does not count.
#   pwsh -NoProfile -File fly-r12-fgring.ps1 -Trial <package> -Commit <sha prefix> [-First <round of fgoffset>] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$First = '', [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'fgring'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_fgring.py'
$FgKey = '36:7'                                                     # Ctrl+Alt+Shift+Home, as fly-r12-fgoffset.ps1
function Unfit([int]$V) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ release_offset_unfit = "$V" } } }
$arms = @(foreach ($v in $(if ($First) { @(1) } else { @(0, 1) })) {
  $st = @(Lead) + @(Unfit 0) + @(Mark 'auto' 15) + @(StartCheck 'rampfg') + @(Step 'mark' @{ label = 'key 1' }) + @(Step 'key' @{ vk = 36; mods = @(17, 18, 16) }) + @(Mark 'at 2X' 180)
  $st += Unfit 1                                                    # its record ends the part, as in fgoffset
  $st += Mark 'end' 3
  $st += Unfit 0
  $a = New-Arm "ring$v" $Ramp $st @{ frameGenModeKey = $FgKey; neuralRendering = $true; diagnosticRecorder = $true; diagnosticFrameRecords = $true } 30
  $a | Add-Member -NotePropertyName ofxr -NotePropertyValue ([pscustomobject]@{ private_ring_textures = "$v" }) -Force
  $a | Add-Member -NotePropertyName diagnostics -NotePropertyValue ([pscustomobject]@{ vram_registry = '1' }) -Force
  $a
})
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' } }
$s = New-Scenario $Item 'fgring: OFXR 0258 private_ring_textures 0 / 1 at fixed 2X, F-4E ramp: video memory, refused pairs, late images, synthesis GPU time (readout_fgring.py).' `
  'How it looks; Native, Auto, 3X; the peak right after the start.' @($arms) $pre @("$($arms.Count) DCS start(s), F-4E ramp", 'Ctrl+Alt+Shift+Home pressed once per start into DCS (kept in front)', 'the flown copy''s ofxr_bridge.ini: private_ring_textures from the start, vram_registry') 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$w = (@('private_ring_textures'.ToCharArray()) -join "`0") + "`0"
$dll = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter 'XR_APILAYER_XRFrameBridge*.dll' -ErrorAction SilentlyContinue)
$has = @($dll | Where-Object { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)).Contains($w, [StringComparison]::Ordinal) }).Count
Row 'OFXR knows private_ring_textures (0258)' $(if ($has) { 'OK' } else { 'FAIL' }) $(if ($has) { "$has DLL(s)" } else { "PACKAGE TOO OLD: not in its $($dll.Count) OFXR DLL(s)" })
Test-Tools @{ 'census mission' = $Ramp } @('readout_fgring.py', 'readout_fgoffset.py', 'start_check.py') @('startcheck', 'key', 'copyini')
if ($First) { Row 'the start at 0' $(if (Test-Path -LiteralPath (Join-Path $First 'rig')) { 'OK' } else { $soft }) $First }
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out (@($Reader, '--run', '@@ROUND@@') + $(if ($First) { @('--first', $First) } else { @() })) "readout-$Item.json" -DryRun:$DryRun)
