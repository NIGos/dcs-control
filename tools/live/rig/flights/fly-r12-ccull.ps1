#Requires -Version 7
# fly-r12-ccull.ps1 (2026-12-15, written before any flight; not run): queue Q65, the observer of
# the periphery terrain's compute cull ([D3D] ComputeCull=1: nothing is drawn differently). Read by readout_ccull.py
# with specs\ccull_observer.json (UNDECIDED: once more with -First <round folder of that start>; the rule: at most 0.032 ms of the render thread per heavy frame, at least 80 % of the
# surface triangles recognised). ONE start per -Mission: low (census_germany_low.miz, F-16C at 450 m, the scene of the
# bench's 0.32 / 0.58 ms) or heavy (heavy_germany_f4.miz, limited by the CPU). Both must PASS.
# Pilot's regime as flown, HoldPose, [Governor] Enabled 0, the start keys of block5\cum_heavy.json. Lead 25 s, 'f1' 60 s, 'turn'
# 40 s (the head turns 20 degrees a second: patches come and go), 'f1 again' 10 s, F2 'f2' 60 s. ~4 min of flight, ~9 min a
# start. No A/B: no gain is claimed.
#   pwsh -NoProfile -File fly-r12-ccull.ps1 -Trial <package> -Commit <sha prefix> -Mission low|heavy
#        [-Repo <worktree with the readers and the spec>] [-First <round of an UNDECIDED start>] [-PreflightOnly] [-DryRun] [-Force]
# r12/integ is frozen for 0.7.7 and has no spec for this: -Repo is the worktree the package was built from (default r12-research-res3).
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [ValidateSet('low', 'heavy')][string]$Mission = 'low',
  [string]$Repo = '', [string]$First = '',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
if ((Test-Path (Join-Path $PSScriptRoot 'skip-ccull.flag')) -and -not $PreflightOnly -and -not $DryRun) { 'ccull put off 2026-12-16: the smoke 20261216-1002 forecasts its cost over the limit; observer to be made cheaper first (skip-ccull.flag)'; exit 1 }
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $R12Repo = $(if ($Repo) { $Repo } else { Join-Path $Main '.claude\worktrees\r12-research-res3' })   # Test-Trial / Write-Filled read these
$Item = "ccull-$Mission"; $Arm = 'ccull'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $R12Repo 'tools\live\readers\readout_ccull.py'
$Spec = Join-Path $R12Repo 'tools\live\readers\specs\ccull_observer.json'
$Mis = $(if ($Mission -eq 'low') { Join-Path $Missions 'census_germany_low.miz' } else { $Heavy })

$st = @(Lead) + @(StartCheck $Item)
$st += Mark 'f1' 60
$st += KeyStep 'Suite' @{ PoseRotateDps = '20' }
$st += Mark 'turn' 40
$st += KeyStep 'Suite' @{ PoseRotateDps = '0' }
$st += Mark 'f1 again' 10
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }
$st += Mark 'f2' 60
$st += Step 'mark' @{ label = 'end' }
$armObj = New-Arm $Arm $Mis $st @{} 0
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$d3d['ComputeCull'] = '1'; $d3d['ComputeCullLogSec'] = '10'
$suite = [ordered]@{ HoldPose = '1'; PoseRotateDps = '0'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'
  SrvSpanCount = '0'; BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }
  Suite = $suite; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure }
$s = New-Scenario $Item "Compute cull observer ($Mission): its render-thread cost per heavy frame and the share of the surface's triangles it recognises (specs\ccull_observer.json)." `
  'Any gain (nothing is drawn differently); the cost of the GPU replacement.' @($armObj) $pre `
  @('1 DCS start (~9 min)', 'the head turns 20 degrees a second for 40 s', '[Governor] Enabled 0 for this start') 'normal'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
# A package without the observer cannot answer.
if (Test-Path -LiteralPath $t.Payload) {
  $has = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)).Contains('compute cull: observer on', [StringComparison]::Ordinal)
  Row 'payload has the observer' $(if ($has) { 'OK' } else { 'FAIL' }) $(if ($has) { '' } else { 'package older than dev/compute-cull-proto' })
}
Test-Tools @{ 'mission' = $Mis; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json'); 'readout_ccull.py' = $Reader; 'ccull_observer.json' = $Spec } @('start_check.py') @('orbit', 'engineini', 'startcheck')
if ($First) { Row 'first start' $(if (Test-Path -LiteralPath $First -PathType Container) { 'OK' } else { 'FAIL' }) $First }
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @($Reader, '--spec', $Spec, '--run', '@@ROUND@@') + $(if ($First) { @('--first', $First) } else { @() })
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra 'readout-logcheck-ccull_observer.json' -DryRun:$DryRun
exit $rc
