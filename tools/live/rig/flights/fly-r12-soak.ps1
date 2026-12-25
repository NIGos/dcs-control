#Requires -Version 7
# fly-r12-soak.ps1 (2026-12-11): coordinator addition F, the r12 release-candidate soak (R87-style), only if time remains. ONE
# start on qvbench_i23_f16_ap_map.miz, the pilot profile (FG, DLSS 5 + worker), three legs of ~15 min joined by two mission
# restarts (fuel / position reset; the mission's F10 map visit in every leg), F2 / F1 every 5 min. An outside sampler (a
# PowerShell job, reads only) writes the DCS process handle count and private bytes every 30 s to <out>soak-proc.tsv.
# readout_soak.py (pre-registered in its docstring): SOAK PASS / FAIL / NOT RESOLVED. ~50 min of flight + the start.
#   pwsh -NoProfile -File fly-r12-soak.ps1 [-Trial <package>] [-MenuStart] [-Background] [-PreflightOnly] [-DryRun] [-Force]
# -MenuStart (2026-12-16): DCS starts as a pilot starts it, leg 1 is loaded from the main menu (the rig's menuStart).
param([string]$Trial = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r12',
  [string]$Commit = '', [int]$LegWaitSec = 260,
  [switch]$MenuStart, [switch]$Background, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$BackgroundNeed = @{ privateMb = 29400; gpuMb = 18400 }   # -Background (2026-12-16): the rule judges DCS's own memory and handles, not milliseconds; the most seen: 29,326 and 18,386 MB
if ($Commit) { $R12Commit = $Commit }   # 2026-12-11 16:40: cand-r12b soak (-Commit 6dd215f7); -LegWaitSec 240 = the 45 min soak (calendar review)
$Item = 'soak'
$Mission = Join-Path $Live 'missions\qvbench_i23_f16_ap_nomap.miz'   # no F10 map visit (the rig's frozen rule, rcsmoke 0224 / 0231)
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = '@@LIVE@@\readout_soak.py'

function Leg15([string]$Name) {
  $x = @(Mark $Name 70)
  for ($m = 0; $m -lt 3; $m++) {
    $x += Step 'wait' @{ seconds = $LegWaitSec }
    $x += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = "F2 $Name $m" }; $x += Step 'wait' @{ seconds = 20 }
    $x += Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = "F1 $Name $m" }
  }
  $x
}
$st = @(Lead) + @(Mark 'leg 1' 10) + @(Leg15 'leg 1b') + @(Step 'watchdog' @{ item = $Item; reader = $Reader })
$st += Step 'restart' @{ label = 'r1'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
$st += Leg15 'leg 2'
$st += Step 'restart' @{ label = 'r2'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
$st += Leg15 'leg 3'
$st += Step 'mark' @{ label = 'end' }
# 2026-12-13 (before the cand-r12f flights): the pilot's live profile no longer has DLSS 5; the copy flies neuralRendering on,
# as the scenario was registered (DLSS 5 + Cheeky transport worker). The pilot's own profile is untouched.
$arm = New-Arm 'soak' $Mission $st @{ neuralRendering = $true } 180
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; RecorderDetail = '1' } }   # RecorderDetail (2026-12-16): for the REPORT row 'texture tables' only; the release default is 0
$s = New-Scenario $Item 'soak (F): r12 RC soak, pilot profile, F-16 AP map mission, 3 legs of ~15 min (2 restarts), F2/F1 every 5 min; readout_soak.py: VRAM and handle slopes per leg, worker, no fault / refusal, clean exit.' `
  'Performance; image quality.' @($arm) $pre @('1 DCS start of ~50 min, 2 mission restarts', 'pilot profile copy (freeVram off, lowerMonitor off)', 'outside sampler of the DCS process handle count / private bytes (reads only)')

Write-Host "== pre-flight $Item (trial $Trial)"
Test-Machine $soft
$t = Test-Trial $Trial @('rig autostart')
Test-Tools @{ "mission $(Split-Path $Mission -Leaf)" = $Mission; 'rig ext rig_orbit.lua' = (Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua') } @('readout_soak.py', 'readout_rcsmoke.py', 'readout_verify2933.py') @('restart')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$procTsv = Join-Path $Out 'soak-proc.tsv'; $stop = Join-Path $Out 'soak-proc.stop'
$job = $null
if (-not $DryRun) {
  $job = Start-Job -ArgumentList $procTsv, $stop -ScriptBlock {
    param($Tsv, $Stop)
    "time`thandles`tprivate_mb`tws_mb" | Set-Content -LiteralPath $Tsv -Encoding utf8
    $end = (Get-Date).AddMinutes(100)
    while (-not (Test-Path -LiteralPath $Stop) -and (Get-Date) -lt $end) {
      $p = Get-Process -Name DCS -ErrorAction SilentlyContinue | Select-Object -First 1
      if ($p) { "$((Get-Date).ToString('yyyy-MM-ddTHH:mm:ss'))`t$($p.HandleCount)`t$([int]($p.PrivateMemorySize64 / 1MB))`t$([int]($p.WorkingSet64 / 1MB))" | Add-Content -LiteralPath $Tsv -Encoding utf8 }
      Start-Sleep -Seconds 30
    }
  }
}
try {
  $rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live 'readout_soak.py'), '--run', '@@ROUND@@', '--proc', $procTsv) "readout-$Item.json" -DryRun:$DryRun
} finally {
  New-Item -ItemType File -Force $stop | Out-Null
  if ($job) { $job | Wait-Job -Timeout 60 | Out-Null; $job | Remove-Job -Force }
}
exit $rc
