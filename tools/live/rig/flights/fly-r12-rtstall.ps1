#Requires -Version 7
# fly-r12-rtstall.ps1 (2026-12-24, written before any flight; not flown): GitHub issue 86. Does DCS's render thread stand still for 5 ms
# and more inside its own frame with frame generation on at 72 Hz, and what does it wait for? Read by readout_rtstall.py; its rule is in its header.
# ONE start, F-4E ramp, the reporter's frame generation settings (Auto, Smoothness buffer on, async arm off, flow Medium, motion vectors off,
# no DLSS), HoldPose: lead, Auto 20 s, capture 'auto1'; the key twice (2x, Native), 20 s, captures 'nat1' and 'nat2'; the key once (Auto),
# 20 s, capture 'auto2'. Each capture: etwcap.ps1 mainstacks (context switches and wake-ups with stacks), 30 s, 48 s of flight with its start
# and stop. About 5 min of flight, 10 min in all; the export and read-out after landing take about 40 min with DCS closed (-ReadLater leaves them).
# BEFORE IT: the pilot sets 72 Hz in Pimax Play (nothing here changes the headset); after it, back to his own rate. Another rate: INVALID.
#   pwsh -NoProfile -File fly-r12-rtstall.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force] [-ReadLater]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force, [switch]$ReadLater)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'rtstall'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$FgKey = '36:7'                                                     # Ctrl+Alt+Shift+Home, as fly-r12-fgkeys.ps1
function FgKey { (Step 'key' @{ vk = 36; mods = @(17, 18, 16) }), (Step 'wait' @{ seconds = 1 }) }
function Stacks([string]$Name) {
  (Step 'mark' @{ label = $Name }),
  (Step 'sidescript' @{ script = '@@REPO@@\tools\etw\etwcap.ps1'; name = "etw-$Name"; seconds = 30; args = [ordered]@{ Profile = 'mainstacks'; Export = 'later' } }),
  (Step 'wait' @{ seconds = 48 })
}
$s = @(Lead) + @(Mark 'auto' 20) + @(StartCheck 'fgcpu')            # start_check's own 'fgcpu' spec: no regime, no lines asked for
$s += Stacks 'auto1'
$s += FgKey; $s += FgKey; $s += Mark 'settle native' 20; $s += Stacks 'nat1'; $s += Stacks 'nat2'
$s += FgKey; $s += Mark 'settle auto' 20; $s += Stacks 'auto2'
$s += Mark 'end' 3
$prof = @{ frameGenModeKey = $FgKey; diagnosticRecorder = $true; frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; frameGenPassThrough = 'Balanced'
  frameGenDeepPipeline = $true; frameGenPipelinedDeepHold = $true; frameGenAsyncArm = $false; frameGenFoveated = $true; frameGenHudSymbology = $true; frameGenParallelEyes = $false
  flowPreset = 'Medium'; fgFocusMotionVectors = $false; neuralRendering = $false; dlssImprovements = $false; headsetRefreshHz = 72; refreshFromHeadset = $true }
$arm = New-Arm 'rts' $Ramp $s $prof 30
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' } }
$sc = New-Scenario $Item 'rtstall: what the render thread waits for with frame generation on (Auto) against Native, 72 Hz, F-4E ramp; readout_rtstall.py after the export.' `
  'Another PC: no stall here does not clear the reporter''s. Anything about fps or the image: the capture has a load of its own.' @($arm) $pre `
  @('1 DCS start, F-4E ramp', 'Ctrl+Alt+Shift+Home pressed 3 times into DCS (kept in front)', '4 CPU traces of 30 s, elevated', 'the headset has to stand at 72 Hz (the pilot sets it)') 'pilot'
$sc | Add-Member -NotePropertyName ofxr -NotePropertyValue ([pscustomobject]@{ motion_vectors = 'off' }) -Force

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$hzLog = Get-ChildItem (Join-Path $env:LOCALAPPDATA 'Pimax\runtime') -Filter 'pvr_srv_log_*.txt' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
$hz = $(if ($hzLog) { $m = Select-String -LiteralPath $hzLog.FullName -Pattern 'eyeSize h:.*\brefresh_rate:(\d+(\.\d+)?)' | Select-Object -Last 1; if ($m) { [double]::Parse($m.Matches[0].Groups[1].Value, [cultureinfo]::InvariantCulture) } })
Row 'headset at 72 Hz' $(if ($hz -and [Math]::Abs($hz - 72) -lt 1) { 'OK' } else { $soft }) "last rate in the Pimax log: $(if ($hz) { $hz.ToString('0.0') } else { 'none' }); set 72 Hz in Pimax Play, headset on"
$t = Test-Trial $Trial @()
Test-Tools @{ 'census mission' = $Ramp; 'etwcap.ps1' = (Join-Path $R12Repo 'tools\etw\etwcap.ps1'); 'xperf' = (Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\Windows Performance Toolkit\xperf.exe') } @('readout_rtstall.py', 'start_check.py') @('startcheck', 'key', 'orbit', 'sidescript')
$presses = @($s | Where-Object do -eq 'key').Count; $caps = @($s | Where-Object do -eq 'sidescript').Count
Row 'key presses and captures' $(if ($presses -eq 3 -and $caps -eq 4) { 'OK' } else { 'FAIL' }) "$presses presses (Auto -> 2x -> Native -> Auto), $caps captures"
$pl = Write-Filled $Item $sc $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live 'readout_rtstall.py'), '--run', '@@ROUND@@', '--etw', (Join-Path $R12Repo 'tools\etw')) "readout-$Item.json" -DryRun:$DryRun -ReadLater:$ReadLater)
