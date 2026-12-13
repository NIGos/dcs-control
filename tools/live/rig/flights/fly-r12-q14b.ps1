#Requires -Version 7
# fly-r12-q14.ps1 (2026-12-12, written before any flight; not run): queue Q14 part 1, the multi-threaded G-buffer
# recorder's exactness on DCS 2.9.33 (its fixed addresses are found by content since r12 S7d), read by
# tools\live\readers\readout_logcheck.py --spec specs\q14_gbrec_verify.json (pre-registered in the spec). ONE start:
# heavy_germany_f4.miz, the pilot's regime as flown (no profile override; freeVram / lowerMonitor false), HoldPose,
# fly-r12-q14b (2026-12-12): Q14 part 1 again with [Suite] GBufferRecVerifyDump=4 (diagnostic: the runs A, C1, B, C2 of the first 4 failing compares; same rule).
# [Governor] Enabled 0, the start keys of block5\cum_heavy.json; [Suite] GBufferRecVerify 1, every other suite item 0.
# Lead, settle 20 s; "verify f1" suite; F2; "verify f2" suite; F1; "end". ~10 min with load and exit. The dual camera
# image compare and the Sharp HUD E check of Q14 are not in this start (their method is not written yet).
#   pwsh -NoProfile -File fly-r12-q14.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'q14'; $Arm = 'gbv'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Repo = $R12Repo   # 2026-12-12: the readers and specs are in r12/integ, not in the main checkout
$Reader = Join-Path $Repo 'tools\live\readers\readout_logcheck.py'
$Spec = Join-Path $Repo 'tools\live\readers\specs\q14_gbrec_verify.json'

$suiteRun = { param($lab) (Step 'mark' @{ label = $lab }), (Step 'suite' @{}), (Step 'waitsuite' @{ seconds = 120 }), (Step 'wait' @{ seconds = 10 }) }
$st = @(Lead) + @(Mark 'settle' 20) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' })   # 2026-12-12: the rig asks for one watchdog per arm
$st += & $suiteRun 'verify f1'
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }
$st += Step 'wait' @{ seconds = 15 }
$st += & $suiteRun 'verify f2'
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }
$st += Step 'mark' @{ label = 'end' }
$armObj = New-Arm $Arm $Heavy $st @{} 240
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$suite = [ordered]@{ HoldPose = '1'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'; SrvSpanCount = '0'
  BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '1'; GBufferRecVerifyDump = '4' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = $suite; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure }
$s = New-Scenario $Item 'Q14 part 1b, dumps (specs\q14_gbrec_verify.json): [Suite] GBufferRecVerify x2 (F1, F2), heavy, pilot regime; stock vs recorded 0 differ, state after Execute 0, no latch.' `
  'Frame time; the dual camera image and the Sharp HUD (Q14 parts 2 and 3).' @($armObj) $pre `
  @('1 DCS start (~10 min)', 'two test-suite runs (G-buffer recorder verify)', '[Governor] Enabled 0 for this start') 'normal'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('gbuffer recorder', 'stock vs recorded')
Test-Tools @{ 'heavy mission' = $Heavy; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json'); 'readout_logcheck.py' = $Reader; 'q14 spec' = $Spec } @('capcheck.py', 'early_generic.py') @('suite', 'waitsuite', 'orbit')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @($Reader, '--spec', $Spec, '--run', '@@ROUND@@')
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-logcheck-q14_gbrec_verify.json" -DryRun:$DryRun
exit $rc
