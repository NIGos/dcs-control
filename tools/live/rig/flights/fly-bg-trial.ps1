#Requires -Version 7
# fly-bg-trial.ps1 (2026-12-16): the first flight while the pilot works at the PC, as short as it can be: DCS from its main menu on the desktop of the rig
# (background.ps1), the smoke mission for two minutes with its F10 map visit, the menu's own exit. It judges the mode, not the package; readout_bgtrial.py
# lists what it has to show. It always flies in the background. SAVE OPEN WORK FIRST: the blue screens of this PC came while DCS was loading.
#   pwsh -NoProfile -File fly-bg-trial.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun]
# A second one to try the stop: double-click STOP-DCS-BACKGROUND.cmd while it flies; the read-out then says how long DCS took to go.
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun)
$Background = $true; $MenuStart = $true
$BackgroundNeed = @{ privateMb = 29400; gpuMb = 18400 }   # as the smoke
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = 'bgtrial'
$Mission = Join-Path $Main 'artifacts\release-matrix\missions\qvbench_i23_f16_ap_map.miz'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
# the map visit writes no perf line for half a minute: the interval goes up around it, as in the smoke
$st = @(KeyStep 'Log' @{ PerfIntervalSec = '20' }) + @(Mark 'leg 1' 20) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_bgtrial.py' }) + @(Step 'wait' @{ seconds = 60 })
$st += @(KeyStep 'Log' @{ PerfIntervalSec = '2' }) + @(Step 'wait' @{ seconds = 30 }) + @(Step 'mark' @{ label = 'end' })
$arm = New-Arm 'bg' $Mission $st @{ neuralRendering = $true }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' } }
$s = New-Scenario $Item 'bgtrial: does DCS fly on a desktop the pilot never sees, without taking his front, mouse, keyboard or ears.' 'The package; any frame time.' @($arm) $pre @('1 DCS start while the pilot works')
Write-Host "== pre-flight $Item (trial $Trial)"
Test-Machine $soft
$t = Test-Trial $Trial @('rig autostart')
Test-Tools @{ "mission $(Split-Path $Mission -Leaf)" = $Mission; 'the pilot''s stop' = (Join-Path $Live 'STOP-DCS-BACKGROUND.cmd') } @('readout_bgtrial.py', 'readout_verify2933.py') @()
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live 'readout_bgtrial.py'), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
