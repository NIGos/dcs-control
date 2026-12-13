#Requires -Version 7
# fly-r12-q45.ps1 (2026-12-12, written before any flight): queue Q45, the context table guard (research/ctx-table-guard,
# merged into r12/integ), read by tools\live\readers\readout_logcheck.py --spec specs\q45_ctx_guard.json (pre-registered in
# the spec, sha 702a6a50f57b5120). ONE start: heavy_germany_f4.miz, FG off, HoldPose, [Governor] Enabled 0, the start keys
# of block5\cum_heavy.json plus [D3D] SplitFilter 0 (ChainFast / ShaderFast at the module defaults). Lead, 90 s F1, F2 45 s,
# F1 45 s, "end". ~8 min. Payload: r12/integ's own build (-Payload). Start 2 of Q45 (ReShade) is not flown here.
#   pwsh -NoProfile -File fly-r12-q45.ps1 -Trial <package> -Commit <sha prefix> -Payload <dll> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [Parameter(Mandatory)][string]$Payload,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'q45'; $Arm = 'guard'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $R12Repo 'tools\live\readers\readout_logcheck.py'
$Spec = Join-Path $R12Repo 'tools\live\readers\specs\q45_ctx_guard.json'

$st = @(Lead) + @(Mark 'guard f1' 30)
$st += Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' }
$st += Step 'wait' @{ seconds = 60 }
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }
$st += Mark 'guard f2' 45
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }
$st += Mark 'guard f1 again' 45
$st += Step 'mark' @{ label = 'end' }
$armObj = New-Arm $Arm $Heavy $st @{ frameGen = 'Off'; neuralRendering = $false } 240
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$d3d['SplitFilter'] = '0'
$suite = [ordered]@{ HoldPose = '1'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'; SrvSpanCount = '0'
  BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = $suite; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure }
$s = New-Scenario $Item 'Q45 (specs\q45_ctx_guard.json): [D3D] SplitFilter=0, ChainFast / ShaderFast defaults, heavy, FG off: guard on, both parts status on, calcoffsets substituted, no fault.' `
  'Timing; the ReShade start (start 2 of Q45).' @($armObj) $pre `
  @('1 DCS start (~8 min)', '[D3D] SplitFilter=0 for this start', '[Governor] Enabled 0 for this start') 'normal'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit, payload $Payload)"
Test-Machine $soft
$t = Test-Trial $Trial @()
Row 'r12 payload' $(if (Test-Path -LiteralPath $Payload) { 'OK' } else { 'FAIL' }) $Payload
$hay = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($Payload))
Row "payload string 'context table guard'" $(if ($hay.Contains('context table guard', [StringComparison]::Ordinal)) { 'OK' } else { 'WARN' }) 'format strings may be split'
Test-Tools @{ 'heavy mission' = $Heavy; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json'); 'readout_logcheck.py' = $Reader; 'q45 spec' = $Spec } @('capcheck.py', 'early_generic.py') @('orbit')
$pl = Write-Filled $Item $s $Out $Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @($Reader, '--spec', $Spec, '--run', '@@ROUND@@')
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-logcheck-q45_ctx_guard.json" -DryRun:$DryRun
exit $rc
