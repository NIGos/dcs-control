#Requires -Version 7
# fly-r12-fgkeys.ps1 (2026-12-13 evening, written before any flight; not run): r12f part 'fgkeys', the parts of Q50 (GitHub
# #68 frame generation key, OFXR 0228 / 0232) and Q52 (GitHub #73 panel "Turned off", DcsQvCull_OffParts) that a rig can read
# WITHOUT the pilot. ONE start on census_f4_germany_f2.miz (F-4E ramp, day), the pilot profile (frame generation on, Auto) with
# the test flags and frameGenModeKey '36:7' (Ctrl+Alt+Shift+Home; the app writes DCSVR_FG_HOTKEY into launch.json), HoldPose:
# lead, 'auto' 30 s, three presses of the key ('k1' 2x, 'k2' Native, 'k3' Auto: the rig's key step, SendInput with DCS in
# front), [Dev] OffPartsTest 16384 / 2097152 / 0 (15 / 15 / 10 s), then the flown copy's [ofxr] native_frame_gen=1 / 0
# (copyini, a Live-mode write; 20 s each). Read by readout_r12f.py --item fgkeys with live\specs\fgkeys.json (pre-registered).
# NOT read here (pilot list): the panel's flash and the amber "Turned off" line (no compositor capture on the rig), the
# joystick button (#71; a rig cannot press one), Alt+Shift+F12 clearing a message. ~5 min of flight + the start (~11 min).
#   pwsh -NoProfile -File fly-r12-fgkeys.ps1 -Trial <package> -Commit <sha prefix> [-GpuQueue] [-PreflightOnly] [-DryRun] [-Force]
# -GpuQueue (2026-12-14, not flown): a rider in the fixed-2X stretch after the first key: 10 s of GPU queue trace (etwcap.ps1
# gpuqueue, elevated without a prompt; it hooks nothing in DCS) once the 'k1' stretch is over and before the second key, +24 s
# of flight. The checks of this item read OFXR's and the module's lines, not times, so it changes none of them. After landing:
#   pwsh -NoProfile -File <repo>\tools\etw\etwcap.ps1 -ExportOnly <arm folder>\etw-gpuqueue2x
#   py -3 -I <repo>\tools\etw\fgqueue.py <arm folder>\etw-gpuqueue2x      (rules in its header; REPORT / NO DATA / INVALID)
#   py -3 -I <repo>\tools\etw\gpuqueue.py <arm folder>\etw-gpuqueue2x\dump.txt --queues      (every queue)
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [switch]$GpuQueue, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'fgkeys'; $Arm = 'fgk'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_r12f.py'
$Spec = Join-Path $Live 'specs\fgkeys.json'
$App = Join-Path $env:LOCALAPPDATA 'DcsControl'
$FgKey = '36:7'                                                     # Ctrl+Alt+Shift+Home (NeuralHotkeys legacy label)
function FgKey { (Step 'key' @{ vk = 36; mods = @(17, 18, 16) }), (Step 'wait' @{ seconds = 1 }) }   # VK_HOME + Ctrl, Alt, Shift
function OffTest([string]$V) { KeyStep 'Dev' @{ OffPartsTest = $V } }
function Native([string]$V) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ native_frame_gen = $V } } }

$st = @(Lead) + @(Mark 'auto' 30) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' })
$st += Step 'mark' @{ label = 'key 1' }; $st += FgKey; $st += Mark 'k1' 25
if ($GpuQueue) { $st += GpuQueueRider }
$st += Step 'mark' @{ label = 'key 2' }; $st += FgKey; $st += Mark 'k2' 25
$st += Step 'mark' @{ label = 'key 3' }; $st += FgKey; $st += Mark 'k3' 30
$st += OffTest '16384'; $st += Mark 'offparts 14' 15
$st += OffTest '2097152'; $st += Mark 'offparts 21' 15
$st += OffTest '0'; $st += Mark 'offparts 0' 10
$st += Native '1'; $st += Mark 'live native' 20
$st += Native '0'; $st += Mark 'live auto' 20
$st += Step 'mark' @{ label = 'end' }
$armObj = New-Arm $Arm $Ramp $st @{ frameGenModeKey = $FgKey } 30
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' }
  Dev = [ordered]@{ OffPartsTest = '0' } }
$s = New-Scenario $Item 'fgkeys (r12f; Q50 / Q52 rig parts): F-4E ramp, pilot FG (Auto), frameGenModeKey Ctrl+Alt+Shift+Home pressed 3x (2x, Native, Auto), [Dev] OffPartsTest 16384 / 2097152 / 0, live native_frame_gen 1 / 0; readout_r12f.py --item fgkeys (specs\fgkeys.json): OFXR result=228 records in order, Native paused / resumed, adaptive back, parts off lines, no stall / fault, clean exit.' `
  'The panel image (flash line, amber Turned off message); the joystick button (#71); performance.' @($armObj) $pre `
  @('1 DCS start (~11 min), F-4E ramp', 'Ctrl+Alt+Shift+Home pressed 3 times into DCS (kept in front); frame generation ends in Auto', '[Dev] OffPartsTest written live (panel test bits only; nothing is switched off)', 'the flown copy''s ofxr_bridge.ini native_frame_gen 1 then 0') 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('parts off: 0x%llx', 'OffPartsTest')
# OFXR 0228 (the key) and the module's OffParts word (#73) are the subject: a package without them is too old for this part.
$ofxr = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter 'XR_APILAYER_XRFrameBridge*.dll' -ErrorAction SilentlyContinue)
$has228 = @($ofxr | Where-Object { $b = [IO.File]::ReadAllBytes($_.FullName); $h = [Text.Encoding]::Latin1.GetString($b); $h.Contains('DCSVR_FG_HOTKEY', [StringComparison]::Ordinal) -or $h.Contains([Text.Encoding]::Latin1.GetString([Text.Encoding]::Unicode.GetBytes('DCSVR_FG_HOTKEY')), [StringComparison]::Ordinal) })
Row 'OFXR has the frame generation key (0228)' $(if ($has228.Count) { 'OK' } else { 'FAIL' }) $(if ($has228.Count) { ($has228 | ForEach-Object Name) -join ', ' } else { "PACKAGE TOO OLD for this part: no DCSVR_FG_HOTKEY in $($ofxr.Count) OFXR DLL(s)" })
if (Test-Path -LiteralPath $t.Payload) {
  $hay = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload))
  $op = $hay.Contains('[Dev] OffPartsTest set', [StringComparison]::Ordinal)
  Row 'payload has the OffParts word (#73)' $(if ($op) { 'OK' } else { 'FAIL' }) $(if ($op) { '"[Dev] OffPartsTest set" found' } else { 'PACKAGE TOO OLD for this part (no OffParts / OffPartsTest)' })
}
$cliDll = Join-Path $Trial 'files\DcsVr.Core.dll'
$okKey = $false
if (Test-Path -LiteralPath $cliDll) {
  $o = & pwsh -NoProfile -Command "Add-Type -Path '$cliDll'; `$k = [DcsVr.Core.Hotkey]::new(0, 0); [DcsVr.Core.NeuralHotkeys]::TryParse('$FgKey', [ref]`$k) -and -not [DcsVr.Core.NeuralHotkeys]::EngineModuleKey(`$k)" 2>&1 | Out-String
  $okKey = $o.Trim() -eq 'True'
  Row "frameGenModeKey $FgKey valid in the package" $(if ($okKey) { 'OK' } else { 'FAIL' }) "TryParse and not an engine-module key: $($o.Trim())"
}
Test-Tools @{ 'census mission' = $Ramp; 'readout_r12f.py' = $Reader; 'fgkeys spec' = $Spec; 'readout_logcheck.py (r12/integ)' = (Join-Path $R12Repo 'tools\live\readers\readout_logcheck.py') } @('readout_r12f.py', 'early_generic.py', 'readout_verify2933.py') (@('key', 'copyini', 'engineini', 'orbit') + @(if ($GpuQueue) { 'sidescript' }))
$d = $null; try { $d = (Get-Content -LiteralPath (Join-Path $App 'draft.json') -Raw | ConvertFrom-Json).profile } catch { }
if ($d) {
  Row 'pilot profile: frame generation on, adaptive' $(if ([string]$d.frameGen -and [string]$d.frameGen -ne 'Off' -and $d.frameGenAdaptiveCadence -ne $false) { 'OK' } else { 'FAIL' }) "frameGen=$($d.frameGen), frameGenAdaptiveCadence=$($d.frameGenAdaptiveCadence) (the key starts from Auto)"
  Row 'pilot profile: not desktop' $(if ($d.desktop -ne $true) { 'OK' } else { 'FAIL' }) "desktop=$($d.desktop) (UsesFrameGenModeKey needs VR)"
} else { Row 'pilot profile (draft.json)' 'WARN' "not readable here: $(Join-Path $App 'draft.json')" }
$py = & py -3 -I $Reader --sha 2>&1 | Out-String
Row 'reader / spec sha16' $(if ($py -match 'fgkeys\.json' -and $py -notmatch 'BAD SPEC') { 'OK' } else { 'FAIL' }) (($py -split "`n" | Where-Object { $_ -match 'readout_r12f|fgkeys' } | ForEach-Object { ($_ -split '\s+')[0] }) -join ' / ')
$presses = @($st | Where-Object do -eq 'key').Count
Row 'FG key presses' $(if ($presses -eq 3) { 'OK' } else { 'FAIL' }) "$presses (Auto -> 2x -> Native -> Auto: ends in Auto)"
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--item', $Item, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun
exit $rc
