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
# -GpuQueue (2026-12-14, two legs since 2026-12-15, not flown). Leg 1, DLSS 5 off (this start): a rider in the fixed-2X stretch after the first key: 10 s of GPU queue trace (etwcap.ps1
# gpuqueue, elevated without a prompt; it hooks nothing in DCS) once the 'k1' stretch is over and before the second key, +24 s
# of flight. The checks of this item read OFXR's and the module's lines, not times, so it changes none of them. Leg 2, DLSS 5 on: a
# second start 'fgd' (about 8 min): the key that turns DLSS 5 off in flight leaves Cheeky's D3D12 transport running, which a profile
# without DLSS 5 does not have, so one start cannot hold both. Lead, Auto 15 s, the key once (2x), 25 s, the same 10 s trace; then, only with -CopyBind,
# [Suite] CopyBind 8 in a suite run of its own (copies left in compute slots, 2.9.33: the capture owed since 2026-12-15; the traces are
# over by then). After landing this script exports and reads both traces, each leg by the reader's rules alone, and the capture:
#   pwsh -NoProfile -File <repo>\tools\etw\etwcap.ps1 -ExportOnly <arm folder>\etw-gpuqueue2x
#   py -3 -I <repo>\tools\etw\fgqueue.py <arm folder>\etw-gpuqueue2x --dlss5 off|on      (rules in its header; REPORT / NO DATA / INVALID)
#   py -3 -I <audit-2026-12-14>\depth-copy\stale_copy_pattern.py <round>\copybind
#   py -3 -I <repo>\tools\etw\gpuqueue.py <arm folder>\etw-gpuqueue2x\dump.txt --queues      (every queue)
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Repo = '',   # -Repo: the worktree with etwcap and fgqueue (default r12-integ)
  [switch]$GpuQueue, [switch]$CopyBind, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; if ($Repo) { $R12Repo = $Repo }   # Write-Filled reads it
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
$armObj = New-Arm $Arm $Ramp $st $(if ($GpuQueue) { @{ frameGenModeKey = $FgKey; neuralRendering = $false } } else { @{ frameGenModeKey = $FgKey } }) 30
$arms = @($armObj)
if ($GpuQueue) {
  $s2 = @(Lead) + @(Mark 'auto' 15) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' })
  $s2 += Step 'mark' @{ label = 'key 1' }; $s2 += FgKey; $s2 += Mark 'k1' 25; $s2 += GpuQueueRider
  if ($CopyBind) {
    $s2 += KeyStep 'Suite' @{ CopyBind = '8'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0' }
    $s2 += Mark 'copy bind' 5; $s2 += Step 'suite' @{}; $s2 += Step 'waitsuite' @{ seconds = 90 }
    $s2 += KeyStep 'Suite' @{ CopyBind = '0' }
  }
  $s2 += Mark 'end' 3
  $arms += New-Arm 'fgd' $Ramp $s2 @{ frameGenModeKey = $FgKey; neuralRendering = $true } 60
}
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' }
  Dev = [ordered]@{ OffPartsTest = '0' } }
$s = New-Scenario $Item 'fgkeys (r12f; Q50 / Q52 rig parts): F-4E ramp, pilot FG (Auto), frameGenModeKey Ctrl+Alt+Shift+Home pressed 3x (2x, Native, Auto), [Dev] OffPartsTest 16384 / 2097152 / 0, live native_frame_gen 1 / 0; readout_r12f.py --item fgkeys (specs\fgkeys.json): OFXR result=228 records in order, Native paused / resumed, adaptive back, parts off lines, no stall / fault, clean exit.' `
  'The panel image (flash line, amber Turned off message); the joystick button (#71); performance.' @($arms) $pre `
  @("$($arms.Count) DCS start(s), F-4E ramp", 'Ctrl+Alt+Shift+Home pressed 3 times into DCS (kept in front); frame generation ends in Auto', '[Dev] OffPartsTest written live (panel test bits only; nothing is switched off)', 'the flown copy''s ofxr_bridge.ini native_frame_gen 1 then 0') 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial (@('parts off: 0x%llx', 'OffPartsTest') + @(if ($CopyBind) { 'copy bind: %s' }))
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
Test-Tools @{ 'census mission' = $Ramp; 'readout_r12f.py' = $Reader; 'fgkeys spec' = $Spec; 'readout_logcheck.py (r12/integ)' = (Join-Path $R12Repo 'tools\live\readers\readout_logcheck.py') } @('readout_r12f.py', 'early_generic.py', 'readout_verify2933.py') (@('key', 'copyini', 'engineini', 'orbit') + @(if ($GpuQueue) { 'sidescript' }) + @(if ($CopyBind) { 'suite', 'waitsuite' }))
$d = $null; try { $d = (Get-Content -LiteralPath (Join-Path $App 'draft.json') -Raw | ConvertFrom-Json).profile } catch { }
if ($d) {
  Row 'pilot profile: frame generation on, adaptive' $(if ([string]$d.frameGen -and [string]$d.frameGen -ne 'Off' -and $d.frameGenAdaptiveCadence -ne $false) { 'OK' } else { 'FAIL' }) "frameGen=$($d.frameGen), frameGenAdaptiveCadence=$($d.frameGenAdaptiveCadence) (the key starts from Auto)"
  Row 'pilot profile: not desktop' $(if ($d.desktop -ne $true) { 'OK' } else { 'FAIL' }) "desktop=$($d.desktop) (UsesFrameGenModeKey needs VR)"
} else { Row 'pilot profile (draft.json)' 'WARN' "not readable here: $(Join-Path $App 'draft.json')" }
$py = & py -3 -I $Reader --sha 2>&1 | Out-String
Row 'reader / spec sha16' $(if ($py -match 'fgkeys\.json' -and $py -notmatch 'BAD SPEC') { 'OK' } else { 'FAIL' }) (($py -split "`n" | Where-Object { $_ -match 'readout_r12f|fgkeys' } | ForEach-Object { ($_ -split '\s+')[0] }) -join ' / ')
$presses = @($st | Where-Object do -eq 'key').Count
Row 'FG key presses' $(if ($presses -eq 3) { 'OK' } else { 'FAIL' }) "$presses (Auto -> 2x -> Native -> Auto: ends in Auto)"
if ($GpuQueue) {
  $Pattern = Join-Path $Main 'artifacts\fable-audit-2026-12-07\audit-2026-12-14\depth-copy\stale_copy_pattern.py'
  $Fgq = Join-Path $R12Repo 'tools\etw\fgqueue.py'
  Row 'fgqueue.py knows the two legs' $(if ((Test-Path -LiteralPath $Fgq) -and (Select-String -LiteralPath $Fgq -SimpleMatch "'--dlss5'" -Quiet)) { 'OK' } else { 'FAIL' }) $Fgq
  Row 'stale_copy_pattern.py' $(if (Test-Path -LiteralPath $Pattern) { 'OK' } else { 'FAIL' }) $Pattern
  $k2 = @($s2 | Where-Object do -eq 'key').Count; $q = @($st + $s2 | Where-Object do -eq 'sidescript').Count
  Row 'two legs at fixed 2x' $(if ($k2 -eq 1 -and $q -eq 2 -and $arms[0].profileOverrides.neuralRendering -eq $false -and $arms[1].profileOverrides.neuralRendering -eq $true) { 'OK' } else { 'FAIL' }) "DLSS 5 off '$Arm', on 'fgd'; $q traces; leg 2 adds about $([Math]::Round(($arms[1].estSeconds + 270) / 60.0, 1)) min"
}
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$EngDir = Join-Path $Live "engine-$Item"
if ($GpuQueue -and -not $DryRun) { Get-ChildItem -LiteralPath $EngDir -Filter 'gdd_*.csv' -ErrorAction SilentlyContinue | Remove-Item -Force }
$t0 = Get-Date
$rc = Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--item', $Item, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun
if ($GpuQueue -and -not $DryRun) {   # the two legs and the capture, each on its own; none of them changes the verdict of the keys
  $last = Join-Path $Live "$Item\last-$Item.json"
  $round = $(try { $l = Get-Content -LiteralPath $last -Raw | ConvertFrom-Json; if ([datetime]$l.at -ge $t0.AddSeconds(-1)) { [string]$l.round } } catch { })
  if ($round) {
    foreach ($leg in @(@($Arm, 'off'), @('fgd', 'on'))) {
      $f = @(Get-ChildItem -LiteralPath (Join-Path $round 'rig') -Directory -Filter "${Item}_$($leg[0])_*" -ErrorAction SilentlyContinue | Sort-Object Name | Select-Object -Last 1)[0]
      $e = $(if ($f) { Join-Path $f.FullName 'etw-gpuqueue2x' })
      if (-not $e -or -not (Test-Path -LiteralPath $e)) { Write-Host "REPORT fgqueue, DLSS 5 $($leg[1]): NO DATA, no trace"; continue }
      & pwsh -NoProfile -File (Join-Path $R12Repo 'tools\etw\etwcap.ps1') -ExportOnly $e | Out-Host
      $o = & py -3 -I $Fgq $e --dlss5 $leg[1] 2>&1 | Out-String
      [IO.File]::WriteAllText((Join-Path $round "fgqueue-dlss5-$($leg[1]).txt"), $o)
      Write-Host "REPORT fgqueue, DLSS 5 $($leg[1]):"; Write-Host $o
    }
    $g = @(Get-ChildItem -LiteralPath $EngDir -Filter 'gdd_*.csv' -ErrorAction SilentlyContinue)
    if ($CopyBind -and $g.Count -eq 4) {
      $cb = Join-Path $round 'copybind'; New-Item -ItemType Directory -Force $cb | Out-Null; $g | Move-Item -Destination $cb -Force
      $o = & py -3 -I $Pattern $cb 2>&1 | Out-String
      [IO.File]::WriteAllText((Join-Path $cb 'stale_copy_pattern.txt'), $o); Write-Host "REPORT copy bind (2.9.33):"; Write-Host $o
    } elseif ($CopyBind) { Write-Host "REPORT copy bind: NO DATA, $($g.Count) of 4 files (the module's 'copy bind:' line says why)" }
  } else { Write-Host 'REPORT fgqueue, copy bind: no round of this run' }
}
exit $rc
