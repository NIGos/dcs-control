#Requires -Version 7
# fly-r12-ah64hud.ps1 (2026-12-21, written before any flight): GitHub #64, the helmet symbols of an AH-64D when DCS runs WITHOUT HUD_MFD_after_DLSS (Q84).
# ONE start from the main menu, as fly-ihadss.ps1: the helicopter stands on its pad (qvbench_dcam_ah64gnd.miz), nobody flies it, the view is still.
# The pilot's profile with frame generation pinned at 3X; 100 s, then 2X written into the flown copy's ofxr_bridge.ini (triple_frame_gen, live, as block5\g13b.json); 100 s (the module counts every 30 s).
# The line 'HUD_MFD_after_DLSS = true' of the pilot's autoexec.cfg is commented out only while DCS starts (autoexec-line.ps1): after the rig's own copies, back
# once DCS stands in the cockpit, and again in the finally here. Its log autoexec.tsv is the flight's evidence that DCS read the file without the line.
# Rule and reading: readout_ah64hud.py. Judges the log only; whether the symbols are single to the eye at 3X stays the pilot's.
#   pwsh -NoProfile -File fly-r12-ah64hud.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$MenuStart = $true   # read by fly-r12-lib.ps1 New-Scenario
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
. (Join-Path $PSScriptRoot 'autoexec-line.ps1')
$R12Commit = $Commit; $Item = 'ah64hud'; $Reader = 'readout_ah64hud.py'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Mission = Join-Path $Main 'artifacts\dual-camera-review\live\missions\qvbench_dcam_ah64gnd.miz'
$AxFile = Join-Path $env:USERPROFILE 'Saved Games\DCS\Config\autoexec.cfg'; $AxRecord = Join-Path $Live 'autoexec-night.json'; $AxLog = Join-Path $Out 'autoexec.tsv'

$st = @(Lead) + @(Mark 'settle' 40) + @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" })
$st += @(Mark '3X' 100) + @(Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ triple_frame_gen = '0' } }) + @(Mark '2X' 100) + @(Mark 'end' 5)
$arm = New-Arm 'ah64' $Mission $st @{ frameGen = 'Nvidia'; frameGenFactor = 3; fpsLimit = 'Custom'; renderedFpsCap = 45; frameGenHelmetSymbols = 'Best' } 10
foreach ($k in 'simHead', 'simGaze') { $arm | Add-Member -NotePropertyName $k -NotePropertyValue 'mode=fixed;x=0;y=0' -Force }
$arm | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
$arm | Add-Member -NotePropertyName ofxr -NotePropertyValue ([pscustomobject]@{ hud_symbology = '1' }) -Force
$arm | Add-Member -NotePropertyName diagnostics -NotePropertyValue ([pscustomobject]@{ logging_enabled = '1'; max_file_mb = '512' }) -Force
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '5' } }
$s = New-Scenario $Item 'Helmet symbols of the AH-64D without HUD_MFD_after_DLSS, at 3X and 2X: views present against window in DcsQvCull.log (readout_ah64hud.py).' `
  'What the eye sees: double symbols in head turns, at 3X above all.' @($arm) $pre @('1 DCS start (~9 min)', "one line of the pilot's autoexec.cfg commented out while DCS starts, put back in the flight", 'profile copy: 3X, then 2X, 45 fps')

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('views present')
Test-Tools @{ 'AH-64D mission' = $Mission } @($Reader, 'early_generic.py') @('copyini')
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
