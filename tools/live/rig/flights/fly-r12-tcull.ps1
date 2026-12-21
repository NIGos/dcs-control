#Requires -Version 7
# fly-r12-tcull.ps1 (2026-12-15, written before any flight; not run): queue Q66, the observer of the distant
# trees' compute cull ([D3D] TreeCull=1: nothing is drawn differently). Read by readout_logcheck.py with
# specs\tcull_observer.json (-Mission ramp) or specs\tcull_low.json (-Mission low: report only). The rule stands in the spec, set before
# any flight: cost of its checks, share of the trees recognised, state at the batches, trees per view, each for F1 and for F2.
# ONE start per -Mission. ramp (census_f4_germany_f2.miz, F-4E on the Germany ramp) decides. low (census_germany_low.miz,
# F-16C at 450 m) only says how many trees and what cost the guard scene has.
# Frame generation (Auto) and DLSS 5 on, HoldPose, [Governor] Enabled 0. The observer is off at the start, on for F1 ('f1' 60 s, 'turn' 40 s, the head
# turns 20 degrees a second, 'f1 again' 10 s), off, on again for F2 ('f2' 90 s), off: it starts from nothing each time, so each view has its own
# totals. ~5 min of flight, ~10 min a start. No A/B: no gain is claimed.
#   pwsh -NoProfile -File fly-r12-tcull.ps1 -Trial <package> -Commit <sha prefix> -Mission ramp|low
#        [-Repo <worktree with the readers and the spec>] [-PreflightOnly] [-DryRun] [-Force]
# r12/integ is frozen for 0.7.7 and has no spec for this: -Repo is the worktree the package was built from (default r12-research).
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [ValidateSet('ramp', 'low')][string]$Mission = 'ramp',
  [string]$Repo = '',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $R12Repo = $(if ($Repo) { $Repo } else { Join-Path $Main '.claude\worktrees\r12-research' })   # Test-Trial / Write-Filled read these
$Item = "tcull-$Mission"; $Arm = 'tcull'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $R12Repo 'tools\live\readers\readout_logcheck.py'
$SpecName = $(if ($Mission -eq 'ramp') { 'tcull_observer' } else { 'tcull_low' })
$Spec = Join-Path $R12Repo "tools\live\readers\specs\$SpecName.json"
$Mis = $(if ($Mission -eq 'ramp') { $Ramp } else { Join-Path $Missions 'census_germany_low.miz' })

$st = @(Lead) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' })
$st += KeyStep 'D3D' @{ TreeCull = '1' }
$st += Mark 'f1' 60
$st += KeyStep 'Suite' @{ PoseRotateDps = '20' }
$st += Mark 'turn' 40
$st += KeyStep 'Suite' @{ PoseRotateDps = '0' }
$st += Mark 'f1 again' 10
$st += KeyStep 'D3D' @{ TreeCull = '0' }
$st += Step 'wait' @{ seconds = 5 }
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }
$st += Step 'wait' @{ seconds = 10 }
$st += KeyStep 'D3D' @{ TreeCull = '1' }
$st += Mark 'f2' 90
$st += KeyStep 'D3D' @{ TreeCull = '0' }
$st += Step 'wait' @{ seconds = 5 }
$st += Step 'mark' @{ label = 'end' }
$armObj = New-Arm $Arm $Mis $st @{ frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; neuralRendering = $true } 60
$suite = [ordered]@{ HoldPose = '1'; PoseRotateDps = '0'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'
  SrvSpanCount = '0'; BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }
  Suite = $suite; Governor = [ordered]@{ Enabled = '0' }; D3D = [ordered]@{ TreeCull = '0'; TreeCullLogSec = '10' } }
$s = New-Scenario $Item "Compute cull of the distant trees, observer ($Mission): the cost of its checks, the share of the trees it recognises, trees per view, the state at the draws (specs\$SpecName.json)." `
  'Any gain (nothing is drawn differently); the cost of the cull itself; the image.' @($armObj) $pre `
  @('1 DCS start (~10 min)', 'the head turns 20 degrees a second for 40 s', '[Governor] Enabled 0 for this start') 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
# A package without the observer cannot answer.
if (Test-Path -LiteralPath $t.Payload) {
  $has = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)).Contains('tree cull: observer on', [StringComparison]::Ordinal)
  Row 'payload has the observer' $(if ($has) { 'OK' } else { 'FAIL' }) $(if ($has) { '' } else { 'package older than dev/tree-cull' })
}
Test-Tools @{ 'mission' = $Mis; 'readout_logcheck.py' = $Reader; "$SpecName.json" = $Spec } @('early_generic.py') @('orbit', 'engineini')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--spec', $Spec, '--run', '@@ROUND@@') "readout-logcheck-$SpecName.json" -DryRun:$DryRun
exit $rc
