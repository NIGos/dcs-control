#Requires -Version 7
# fly-prep-q22w6.ps1 (2026-12-13, written before any flight; not run): queue Q22 / W-6, the GPU cost of DCS's empty
# indirect draws, by the [GapDev] W2 ablation that is already in every payload since the GPU map (gap_run.h step
# "W2 empty-indirect", development only, default 0): no new build. Read by readout_prepq22_w6.py (rule pre-registered in
# its docstring: GO mean <= -0.30 ms and upper < -0.15 on the passes span; NO-GO lower > -0.15; INVALID if the step never
# engaged or wrong culls >= 1 %). ONE start: heavy_germany_f4.miz, FG off, DLSS 5 off, HoldPose, [Governor] Enabled 0,
# the start keys of block5\cum_heavy.json with BillboardVbSpread 0 and BillboardPack 0 (they own the indirect draw slot,
# gap_ablate.h), [GapDev] Enable 1. Lead, settle 20 s, plan in F1 (12 rounds of 300-frame OFF / ON blocks), F2 15 s,
# the same plan in F2, "end". ~21 min with load and exit. A GO is a ceiling for a product skip (the picture is wrong on
# purpose in ON blocks), never a lever by itself.
#   pwsh -NoProfile -File fly-prep-q22w6.ps1 -Trial <package> -Commit <sha prefix> [-Payload <dll>] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Payload = '',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'pq22w6'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_prepq22_w6.py'
$Drop = Join-Path $Live 'w6-plan-drop.ps1'
$PlanSec = 330   # 25 blocks x 300 frames at >= 25 fps + settles; the next view change waits for it

function Plan([string]$Scene) {
  (Step 'mark' @{ label = "w6 $Scene" }),
  (Step 'sidescript' @{ script = $Drop; name = "w6-$Scene"; seconds = $PlanSec; args = [ordered]@{ DevIni = '@@ENGINE_INI@@'; Rounds = '12' } }),
  (Step 'wait' @{ seconds = $PlanSec })
}
$st = @(Lead) + @(Mark 'settle' 20) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' })
$st += Plan 'f1'
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }
$st += Step 'wait' @{ seconds = 15 }
$st += Plan 'f2'
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }
$st += Step 'mark' @{ label = 'end' }
$arm = New-Arm 'w6' $Heavy $st @{ frameGen = 'Off'; neuralRendering = $false } 240

$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$d3d['BillboardVbSpread'] = '0'; $d3d['BillboardPack'] = '0'
$suite = [ordered]@{ HoldPose = '1'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'; SrvSpanCount = '0'
  BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = $suite; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure
  GapDev = [ordered]@{ Enable = '1' } }
$s = New-Scenario $Item 'Q22 / W-6 (readout_prepq22_w6.py, pre-registered 12-13): [GapDev] W2 empty-indirect ablation, 12 OFF / ON rounds in F1 and in F2, passes span GPU ms ON - OFF; GO mean <= -0.30 and upper < -0.15, NO-GO lower > -0.15.' `
  'The CPU side (render thread); a product skip (needs a proof at the D3D call); FG on.' @($arm) $pre `
  @('1 DCS start (~21 min)', '[GapDev] Enable=1: the picture is wrong on purpose in ON blocks (draws not issued)', 'BillboardVbSpread / BillboardPack 0 for this start', '[Governor] Enabled 0 for this start') 'normal'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('W2 empty-indirect', 'gap: plan line')
$pay = $(if ($Payload) { $Payload } else { $t.Payload })
Row 'payload' $(if (Test-Path -LiteralPath $pay) { 'OK' } else { 'FAIL' }) $pay
Test-Tools @{ 'heavy mission' = $Heavy; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json'); 'readout_prepq22_w6.py' = $Reader; 'w6-plan-drop.ps1' = $Drop } @('early_generic.py', 'capcheck.py') @('orbit', 'sidescript')
if (-not (Get-Process DCS -ErrorAction SilentlyContinue)) {
  $self = (& py -3 -I $Reader --selftest 2>&1 | Select-Object -Last 1 | Out-String).Trim()
  Row 'reader selftest' $(if ($self -eq 'selftest PASS') { 'OK' } else { 'FAIL' }) $self
}
$pl = Write-Filled $Item $s $Out $pay -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--run', '@@ROUND@@') "readout-prepq22-w6.json" -DryRun:$DryRun
exit $rc
