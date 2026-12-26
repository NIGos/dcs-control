#Requires -Version 7
# fly-r12-joint08.ps1 (2026-12-23, written before any flight): the one joint start that closes 0.8, from fly-r12-ah64hud.ps1: an AH-64D on its pad, DCS started from the menu
# WITHOUT HUD_MFD_after_DLSS (the line of autoexec.cfg is out only while DCS starts, as there), DLSS 5 on, 3X for 130 s, then 2X for 130 s, focus resolution raised (focus_multiplier 1.5) so
# that the GPU is the limit. The app's own engine ini of the package as it is; on top only log intervals. Read by readout_joint08.py: helmet symbols, private_ring_textures at the GPU limit,
# CubeOverlap, AsubGpuGrid from waiting to on, audio, DLSS repair, faults, lost frames. What the eye sees stays the pilot's.
#   pwsh -NoProfile -File fly-r12-joint08.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$MenuStart = $true   # read by fly-r12-lib.ps1 New-Scenario
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
. (Join-Path $PSScriptRoot 'autoexec-line.ps1')
$R12Commit = $Commit; $Item = 'joint08'; $Reader = 'readout_joint08.py'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Mission = Join-Path $Main 'artifacts\dual-camera-review\live\missions\qvbench_dcam_ah64gnd.miz'
$AxFile = Join-Path $env:USERPROFILE 'Saved Games\DCS\Config\autoexec.cfg'; $AxRecord = Join-Path $Live 'autoexec-night.json'; $AxLog = Join-Path $Out 'autoexec.tsv'

$st = @(Lead) + @(Mark 'settle' 40) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_ah64hud.py' })
$st += @(Mark '3X' 130) + @(Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ triple_frame_gen = '0' } }) + @(Mark '2X' 130) + @(Mark 'end' 5)
$arm = New-Arm 'ah64' $Mission $st @{ frameGen = 'Nvidia'; frameGenFactor = 3; frameGenFoveated = $true; neuralRendering = $true; fpsLimit = 'Custom'; renderedFpsCap = 45; frameGenHelmetSymbols = 'Best' } 10
foreach ($k in 'simHead', 'simGaze') { $arm | Add-Member -NotePropertyName $k -NotePropertyValue 'mode=fixed;x=0;y=0' -Force }
$arm | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
$arm | Add-Member -NotePropertyName quadviews -NotePropertyValue ([pscustomobject]@{ focus_multiplier = '1.5' }) -Force
$arm | Add-Member -NotePropertyName ofxr -NotePropertyValue ([pscustomobject]@{ hud_symbology = '1' }) -Force
$arm | Add-Member -NotePropertyName diagnostics -NotePropertyValue ([pscustomobject]@{ logging_enabled = '1'; max_file_mb = '512' }) -Force
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '5' }; D3D = [ordered]@{ CubeOverlapLogSec = '10' } }
$s = New-Scenario $Item 'The joint start of 0.8: helmet symbols without the autoexec line, ring textures at the GPU limit, cube overlap, terrain grid, audio, DLSS repair, faults, lost frames (readout_joint08.py).' `
  'What the eye sees; any gain.' @($arm) $pre @('1 DCS start (~11 min)', "one line of the pilot's autoexec.cfg commented out while DCS starts, put back in the flight", 'profile copy: 3X, then 2X, 45 fps')

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('views present')
Test-Tools @{ 'AH-64D mission' = $Mission } @($Reader, 'readout_ah64hud.py', 'early_generic.py') @('copyini')
Row 'no change of autoexec.cfg is open' $(if (Test-Path -LiteralPath $AxRecord) { 'FAIL' } else { 'OK' }) $AxRecord
$txt = $(try { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($AxFile)) } catch { '' })
Row 'HUD_MFD_after_DLSS = true stands once in autoexec.cfg' $(if ([regex]::Matches($txt, $AxLine).Count -eq 1 -and -not $txt.Contains($AxMark)) { 'OK' } else { 'FAIL' }) $AxFile
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @((Join-Path $Live $Reader), '--run', '@@ROUND@@', '--autoexec', $AxLog)
if ($DryRun) { exit (Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -DryRun) }   # nothing of the pilot's is touched
$env:DCSC_AX_LOG = $AxLog   # the watchdog's look at it
$endFile = Join-Path $Out 'autoexec.end'; $rc = 1
$job = Start-ThreadJob -ArgumentList (Join-Path $Live 'autoexec-line.ps1'), $AxFile, $AxRecord, $Out, (Join-Path $FgDiag 'runs'), "$Out\", $AxLog, $endFile -ScriptBlock {
  param($Lib, $File, $Record, $Dir, $Runs, $Mine, $Log, $EndFile)
  . $Lib; Watch-AxRound $File $Record $Dir $Runs $Mine $Log $EndFile
}
try {
  $rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -AfterRig { param($Round) Copy-Item -LiteralPath $AxLog -Destination $Round -ErrorAction SilentlyContinue }
} finally {
  [IO.File]::WriteAllText($endFile, 'end'); [void]($job | Wait-Job -Timeout 40); $job | Remove-Job -Force -ErrorAction SilentlyContinue
  $late = Test-Path -LiteralPath $AxRecord; $x = Restore-Ax $AxRecord; Write-Host "AUTOEXEC $(if ($x.ok) { 'OK' } else { 'NOT BACK' }): $($x.text)"
  if ($late -and $x.ok) { Write-Host "AUTOEXEC NOTE: put back only after the round: the pilot's profile was applied with the changed file. DCS Control may refuse Launch until the profile is applied again." }
}
exit $(if (-not $x.ok) { 6 } else { $rc })
