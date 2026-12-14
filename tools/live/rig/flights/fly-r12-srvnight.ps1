#Requires -Version 7
# fly-r12-srvnight.ps1 (2026-12-13 evening, written before any flight; not run): r12f part 'srvnight', INTERACTIONS F2 (SRV
# tail trim exact with FG / exports / night EdgeRepair) + the Q48 / Q49 kill-switch gap ("SrvTailTrim + kill switch
# mid-flight: never"). ONE start on the Kola F-14B night copy (qvbench_v8_kolanight2.miz, as fly-r12-night.ps1), the pilot
# profile with frame generation on and FOVEATED (fgMode foveated), DLSS 5 + transport worker (neuralRendering on, as every
# r12f copy), DLSS improvements as the pilot has them, the test flags, HoldPose, [DLSS] Instrument=1; [Suite]
# SrvTailTrimVerify=1, SrvTailTrimVerifySec=10, every other suite item 0. Lead, 'night 1' 30 s, suite run 1 (cockpit),
# 'pre kill' 20 s, Alt+Shift+F11 -> 'engine off' 45 s, Alt+Shift+F11 -> 'engine on' 45 s, suite run 2 (cockpit, after the
# re-arm), F2, suite run 3, F1, 'night end' 20 s. Read by readout_r12f.py --item srvnight with live\specs\srvnight.json
# (both pre-registered: rule in the reader's docstring and the spec). ~7 min of flight + the start (~13 min).
# The key steps need the rig's -AllowInput (Write-Filled sets allowInput in the playlist when key steps exist).
#   pwsh -NoProfile -File fly-r12-srvnight.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'srvnight'; $Arm = 'srn'
$Mission = Join-Path $Main 'artifacts\motion-study\fg-diag\missions\qvbench_v8_kolanight2.miz'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_r12f.py'
$Spec = Join-Path $Live 'specs\srvnight.json'
$App = Join-Path $env:LOCALAPPDATA 'DcsControl'

function Send-KillSwitch { (Step 'key' @{ vk = 122; mods = @(18, 16) }), (Step 'wait' @{ seconds = 2 }) }   # Alt+Shift+F11, the engine kill switch
# waitsuite counts all completed suites since DCS started (as fly-r12-q14.ps1)
$suiteRun = { param($lab, $n) (Step 'mark' @{ label = $lab }), (Step 'suite' @{}), (Step 'waitsuite' @{ seconds = 120; count = $n }), (Step 'wait' @{ seconds = 10 }) }
$st = @(Lead) + @(Mark 'night 1' 30) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' })
$st += & $suiteRun 'verify 1' 1
$st += Mark 'pre kill' 20
$st += Step 'mark' @{ label = 'kill off' }; $st += Send-KillSwitch; $st += Mark 'engine off' 45
$st += Step 'mark' @{ label = 'kill on' }; $st += Send-KillSwitch; $st += Mark 'engine on' 45
$st += & $suiteRun 'verify 2' 2
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2 ext' }; $st += Step 'wait' @{ seconds = 10 }
$st += & $suiteRun 'verify 3 ext' 3
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1 back' }; $st += Step 'wait' @{ seconds = 5 }
$st += Mark 'night end' 20
$st += Step 'mark' @{ label = 'end' }
$armObj = New-Arm $Arm $Mission $st @{ neuralRendering = $true } 120     # + 3 suite runs of ~10 s plus their config read
$suite = [ordered]@{ HoldPose = '1'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'; SrvSpanCount = '0'
  BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0'; BenchSrvTailTrim = '0'; SrvTailTrimVerify = '1'; SrvTailTrimVerifySec = '10' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }
  Suite = $suite; DLSS = [ordered]@{ Instrument = '1' } }   # [DLSS] Instrument=1: the 30-s "dlss repair: applied" line (fly-r12-night.ps1)
$s = New-Scenario $Item 'srvnight (r12f; INTERACTIONS F2, Q48/Q49 kill-switch gap): Kola night, FG on foveated, DLSS 5 + worker, pilot DLSS improvements; [Suite] SrvTailTrimVerify x3 (cockpit, cockpit after the kill-switch re-arm, F2) + one kill-switch off/on; readout_r12f.py --item srvnight (specs\srvnight.json): 0 mismatches, trim off at the kill and re-armed, parts back, FG generating in every window, no latch / fault, clean exit.' `
  'Performance numbers; image quality; ReShade (not on this PC).' @($armObj) $pre `
  @('1 DCS start (~13 min), Kola night mission', 'Alt+Shift+F11 pressed twice into DCS (kept in front): the engine ends ON', 'three test-suite runs (SRV trim verify, 10 s each)', 'pilot profile copy (freeVram off, lowerMonitor off), FG foveated, DLSS 5 on') 'foveated'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('srv tail trim: setShaderResources and its 2 call sites checked', 'hotkey: engine optimizations')
# The real trim (not the stand-in) is the item's subject: a package without it is too old for this part (FAIL, not WARN).
if (Test-Path -LiteralPath $t.Payload) {
  $hay = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload))
  $real = $hay.Contains('srv tail trim: setShaderResources and its 2 call sites checked', [StringComparison]::Ordinal)
  Row 'payload has the real SRV tail trim' $(if ($real) { 'OK' } else { 'FAIL' }) $(if ($real) { 'built in (4fec9bad and later)' } else { 'PACKAGE TOO OLD for this part: the payload has the stand-in ("srv tail trim: not in this build")' })
}
Test-Tools @{ "mission $(Split-Path $Mission -Leaf)" = $Mission; 'rig ext rig_orbit.lua' = (Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua'); 'readout_r12f.py' = $Reader; 'srvnight spec' = $Spec
  'readout_logcheck.py (r12/integ)' = (Join-Path $R12Repo 'tools\live\readers\readout_logcheck.py') } @('readout_r12f.py', 'early_generic.py', 'readout_verify2933.py', 'readout_block1.py') @('suite', 'waitsuite', 'orbit', 'key')
$d = $null; try { $d = (Get-Content -LiteralPath (Join-Path $App 'draft.json') -Raw | ConvertFrom-Json).profile } catch { }
if ($d) {
  Row 'pilot profile: frame generation on' $(if ([string]$d.frameGen -and [string]$d.frameGen -ne 'Off') { 'OK' } else { 'FAIL' }) "frameGen=$($d.frameGen) (the part needs FG on; the copy forces foveated)"
  Row 'pilot profile: DLSS improvements on' $(if ($d.dlssImprovements -eq $true) { 'OK' } else { 'WARN' }) "dlssImprovements=$($d.dlssImprovements) (EdgeRepair at night is part of F2; off = repair rows FAIL)"
  Row 'pilot profile: Engine Optimizations on' $(if ($d.engineOptimizations -ne $false) { 'OK' } else { 'FAIL' }) "engineOptimizations=$($d.engineOptimizations)"
} else { Row 'pilot profile (draft.json)' 'WARN' "not readable here: $(Join-Path $App 'draft.json') (the rig reads its own backup draft)" }
$presses = @($st | Where-Object do -eq 'key').Count
Row 'kill-switch presses' $(if ($presses -eq 2) { 'OK' } else { 'FAIL' }) "$presses presses (off, on: the engine ends ON)"
$py = & py -3 -I $Reader --sha 2>&1 | Out-String
Row 'reader / spec sha16' $(if ($py -match 'srvnight\.json' -and $py -notmatch 'BAD SPEC') { 'OK' } else { 'FAIL' }) (($py -split "`n" | Where-Object { $_ -match 'readout_r12f|srvnight' } | ForEach-Object { ($_ -split '\s+')[0] }) -join ' / ')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--item', $Item, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun
exit $rc
