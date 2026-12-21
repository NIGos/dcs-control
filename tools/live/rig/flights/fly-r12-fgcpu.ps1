#Requires -Version 7
# fly-r12-fgcpu.ps1 (2026-12-15, written before any flight; not flown): what the render thread does more at fixed 2X than in Native: CPU
# sampling with stacks. Read by readout_fgcpu.py; its rule is in its header. A report, no key depends on it.
# ONE start, F-4E ramp, the pilot profile without DLSS 5, HoldPose: lead, Auto 15 s, the frame generation key to 2x, 20 s, capture
# 'x2a'; the key to Native, 20 s, captures 'nat1' and 'nat2'; the key to Auto, 5 s (2026-12-16: two presses a second apart), the key to 2x, 20 s, capture 'x2b'. Each capture: etwcap.ps1 mainstacks,
# 30 s, 48 s of flight with its start and stop (elevated without a prompt; it hooks nothing in DCS). About 5.5 min of flight, 12 min in all.
# After landing the reader exports the four captures and reads them (43 min and more on 2026-12-16, DCS closed); -ReadLater leaves that to read-later.ps1.
#   pwsh -NoProfile -File fly-r12-fgcpu.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force, [switch]$ReadLater)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'fgcpu'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$FgKey = '36:7'                                                     # Ctrl+Alt+Shift+Home, as fly-r12-fgkeys.ps1
function FgKey { (Step 'key' @{ vk = 36; mods = @(17, 18, 16) }), (Step 'wait' @{ seconds = 1 }) }
function Stacks([string]$Name) {
  (Step 'mark' @{ label = $Name }),
  (Step 'sidescript' @{ script = '@@REPO@@\tools\etw\etwcap.ps1'; name = "etw-$Name"; seconds = 30; args = [ordered]@{ Profile = 'mainstacks'; Export = 'later' } }),
  (Step 'wait' @{ seconds = 48 })
}
$s = @(Lead) + @(Mark 'auto' 15) + @(StartCheck 'fgcpu')
$s += FgKey; $s += Mark 'settle 2x' 20; $s += Stacks 'x2a'
$s += FgKey; $s += Mark 'settle native' 20; $s += Stacks 'nat1'; $s += Stacks 'nat2'
$s += FgKey; $s += Mark 'auto again' 5; $s += FgKey; $s += Mark 'settle 2x again' 20; $s += Stacks 'x2b'
$s += Mark 'end' 3
$arm = New-Arm 'fgc' $Ramp $s @{ frameGenModeKey = $FgKey; neuralRendering = $false; diagnosticRecorder = $true } 30
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' } }
$sc = New-Scenario $Item 'fgcpu: render thread stacks at fixed 2X against Native, F-4E ramp; readout_fgcpu.py after the export.' `
  'Anything about fps or the image: the capture has a load of its own.' @($arm) $pre `
  @('1 DCS start, F-4E ramp', 'Ctrl+Alt+Shift+Home pressed 4 times into DCS (kept in front)', '4 CPU traces of 30 s, elevated') 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
Test-Tools @{ 'census mission' = $Ramp; 'readout_fgcpu.py' = (Join-Path $Live 'readout_fgcpu.py') } @('readout_fgcpu.py', 'start_check.py') @('startcheck', 'key', 'orbit', 'sidescript')
$presses = @($s | Where-Object do -eq 'key').Count; $caps = @($s | Where-Object do -eq 'sidescript').Count
Row 'key presses and captures' $(if ($presses -eq 4 -and $caps -eq 4) { 'OK' } else { 'FAIL' }) "$presses presses (Auto -> 2x -> Native -> Auto -> 2x), $caps captures"
$pl = Write-Filled $Item $sc $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live 'readout_fgcpu.py'), '--run', '@@ROUND@@', '--symbols', '--etw', (Join-Path $R12Repo 'tools\etw')) "readout-$Item.json" -DryRun:$DryRun -ReadLater:$ReadLater)
