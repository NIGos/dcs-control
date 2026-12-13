#Requires -Version 7
# fly-r12-gpumap.ps1 (2026-12-12, written before any flight; not run): queue Q? q-new-gpu-map-2933, the per-pass and
# per-view GPU map on DCS 2.9.33 (handoff 12-11 section 1 / G1), read by tools\live\readers\readout_gpumap.py (REPORT, no
# gain verdict). ONE start: -Mission ramp (census_f4_germany_f2.miz, F-4E Germany ramp, the 2.9.31 map's scene) or heavy;
# the pilot's regime as flown (FG / DLSS 5 / foveated DLSS: no profile override; freeVram / lowerMonitor false), HoldPose,
# [Governor] Enabled 0, the start keys of block5\cum_heavy.json; [Suite] GpuPassTiming 1 + GpuPassStats 1, every other
# suite item 0. F2 15 s / F1 10 s lead, settle 20 s; marks "map f1" suite, "map f1" suite (repeatability: COMPLETE needs
# two same-name windows within 5 %), F2 + "map f2" suite; "end". ~12-15 min with load and exit. The probe costs the render
# thread ~0.6-1 ms while it runs: only GPU ms are read.
#   pwsh -NoProfile -File fly-r12-gpumap.ps1 -Trial <package> -Commit <sha prefix> [-Mission ramp|heavy]
#        [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [ValidateSet('ramp', 'heavy')][string]$Mission = 'ramp',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'gpumap'; $Arm = 'map'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Repo = $R12Repo   # 2026-12-12: the readers and specs are in r12/integ, not in the main checkout
$Reader = Join-Path $Repo 'tools\live\readers\readout_gpumap.py'
$Base = Join-Path $Repo 'artifacts\gpu-review\live\runs\s5c_cockpit_ramp'
$Mis = $(if ($Mission -eq 'ramp') { $Ramp } else { $Heavy })

$suiteRun = { param($lab) (Step 'mark' @{ label = $lab }), (Step 'suite' @{}), (Step 'waitsuite' @{ seconds = 120 }), (Step 'wait' @{ seconds = 10 }) }
$st = @(Lead) + @(Mark 'settle' 20) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' })   # 2026-12-12: the rig asks for one watchdog per arm
$st += & $suiteRun 'map f1'
$st += & $suiteRun 'map f1'
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }
$st += Step 'wait' @{ seconds = 15 }
$st += & $suiteRun 'map f2'
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }
$st += Step 'mark' @{ label = 'end' }
$armObj = New-Arm $Arm $Mis $st @{} 300
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$suite = [ordered]@{ HoldPose = '1'; BenchEngine = '0'; GpuPassTiming = '1'; GpuPassStats = '1'; GapAttrib = '0'; FrameStartGap = '0'
  SrvSpanCount = '0'; BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = $suite; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure }
$s = New-Scenario $Item "GPU map 2.9.33 (readout_gpumap.py): [Suite] GpuPassTiming + GpuPassStats x3 (F1, F1, F2), $Mission, pilot regime; per-pass and per-view GPU ms, REPORT." `
  'Any gain or loss (no A/B); render-thread time while the probe runs.' @($armObj) $pre `
  @('1 DCS start (~14 min)', 'three test-suite runs (GPU timestamps, ~1 ms render-thread probe cost while they run)', '[Governor] Enabled 0 for this start') 'normal'

Write-Host "== pre-flight $Item ($Mission, trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('gpu passes:', 'pipeline statistics')
Test-Tools @{ 'mission' = $Mis; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json'); 'readout_gpumap.py' = $Reader } @('capcheck.py', 'early_generic.py') @('suite', 'waitsuite', 'orbit')
Row 'base (2.9.31 map)' $(if (Test-Path -LiteralPath $Base) { 'OK' } else { 'WARN' }) "$Base (deltas only; the map stands without it)"
$nv = @($st | Where-Object { $_.do -eq 'suite' }).Count
Row 'suite runs' $(if ($nv -eq 3) { 'OK' } else { 'FAIL' }) "$nv runs"
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @($Reader, '--run', '@@ROUND@@')
if (Test-Path -LiteralPath $Base) { $ra += @('--base', $Base) }
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-gpumap.json" -DryRun:$DryRun
exit $rc
