#Requires -Version 7
# fly-r12-q40.ps1 (2026-12-12, written before any flight): queue Q40, Generated frames written live (GitHub #68, OFXR 0140/0157),
# read by tools\live\readers\readout_logcheck.py --spec specs\q40_fg_live_switch.json (pre-registered 2026-12-11 night).
# ONE start: heavy_germany_f4.miz, NVIDIA frame generation at Auto (frameGenFactor 0, adaptive cadence on) so the session
# can switch (LiveSettings.FgModeSwitchable); freeVram / lowerMonitor false. Lead, settle 60 s under Auto; the app's own
# live-apply (rig step 'liveapply', the same ControlService.ApplyLive the Engine page uses in Live mode) of 2X; 60 s;
# live-apply of Auto; 60 s; "end". ~8 min with load and exit. The live-apply JSON (Applied / Waiting / Held) is kept in
# the run folder (liveapply_*.txt): frameGenFactor must be in Applied, not Waiting, for the flight to count.
#   pwsh -NoProfile -File fly-r12-q40.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'q40'; $Arm = 'fgsw'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Repo = $R12Repo   # the reader and its specs are in r12/integ (tools\live\readers)
$Reader = Join-Path $Repo 'tools\live\readers\readout_logcheck.py'
$Spec = Join-Path $Repo 'tools\live\readers\specs\q40_fg_live_switch.json'

$st = @(Lead) + @(Mark 'auto settle' 60)
$st += Step 'mark' @{ label = 'write 2X' }
$st += Step 'liveapply' @{ set = [ordered]@{ frameGenFactor = 2 } }
$st += Step 'wait' @{ seconds = 15 }
$st += Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' }   # stops the start if frameGenFactor waited
$st += Mark 'at 2X' 45
$st += Step 'mark' @{ label = 'write Auto' }
$st += Step 'liveapply' @{ set = [ordered]@{ frameGenFactor = 0 } }
$st += Mark 'auto again' 60
$st += Step 'mark' @{ label = 'end' }
$armObj = New-Arm $Arm $Heavy $st @{ frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true } 240
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' } }
$s = New-Scenario $Item 'Q40 (specs\q40_fg_live_switch.json): Auto -> 2X -> Auto written live by the app; OFXR switch records, no flapping, no stall.' `
  'Frame time and image quality of the modes; Auto <-> 3X.' @($armObj) $pre `
  @('1 DCS start (~8 min)', 'two live writes of ofxr_bridge.ini (triple_frame_gen / adaptive_frame_gen) through the app') 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$ofxrDll = Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -Filter '*.dll' -ErrorAction SilentlyContinue | Where-Object { $_.FullName -like '*ofxr*' } |
  Where-Object { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)).Contains('OFXR_FrameMultiplierPollV1', [StringComparison]::Ordinal) } | Select-Object -First 1
Row 'OFXR layer with 0157 (OFXR_FrameMultiplierPollV1)' $(if ($ofxrDll) { 'OK' } else { 'FAIL' }) $(if ($ofxrDll) { $ofxrDll.FullName } else { 'no OFXR dll in the package carries the export' })
Test-Tools @{ 'heavy mission' = $Heavy; 'readout_logcheck.py' = $Reader; 'q40 spec' = $Spec } @('capcheck.py', 'early_generic.py') @('liveapply', 'orbit')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @($Reader, '--spec', $Spec, '--run', '@@ROUND@@')
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-logcheck-q40_fg_live_switch.json" -DryRun:$DryRun
exit $rc
