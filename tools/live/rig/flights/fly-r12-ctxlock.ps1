#Requires -Version 7
# fly-r12-ctxlock.ps1 (2026-12-12, written before any flight): queue Q20, W-2 b.1 step 1, the in-frame context-lock probe
# [D3D] CtxLockWait=1 (perf/ctx-lock-measure built on r12/integ). Rules pre-registered in ctxlock_readout.py's docstring
# (2026-12-11, copied unchanged from the branch next to this script; readout_ctxlock_round.py only finds the log).
# ONE start: heavy_germany_f4.miz (F-4E Germany ramp), F1, frame generation ON in the pilot's regime (what turns d3d11's
# multithread protection on), nothing else measure-only on (no SubmitThread). Lead, settle 30 s, 240 s "probe", "end":
# >= 150 s after "ctx lock: MEASURING" plus the 2 warm-up lines. ~9 min with load and exit. A watchdog (early_generic.py)
# stops a start that did not fly or whose module log is not written.
#   pwsh -NoProfile -File fly-r12-ctxlock.ps1 -Trial <package> -Commit <sha prefix> -Payload <DcsQvCullPayload.dll> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [Parameter(Mandatory)][string]$Payload,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'ctxlock'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })

$st = @(Lead) + @(Mark 'settle' 30)
$st += Step 'mark' @{ label = 'probe' }
$st += Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' }
$st += Step 'wait' @{ seconds = 240 }
$st += Step 'mark' @{ label = 'end' }
$arm = New-Arm 'ctxfg' $Heavy $st @{ frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; neuralRendering = $true } 240   # FG on explicitly (the pilot profile had it on too: both 12-12 rounds flew FG on, protection stayed off)
$suite = [ordered]@{ HoldPose = '1'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'; SrvSpanCount = '0'
  BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = $suite; D3D = [ordered]@{ CtxLockWait = '1'; SubmitThread = '0'; MtLockBench = '0' } }
$s = New-Scenario $Item 'Q20 W-2 probe (ctxlock_readout.py, pre-registered 2026-12-11): [D3D] CtxLockWait=1, heavy ramp F1, the pilot FG regime, 240 s; L = waits + lock cost per frame; NO-GO if p90 L < 0.3 ms.' `
  'The biased lock itself (not wired); FG off (protection off: nothing to time).' @($arm) $pre `
  @('1 DCS start (~9 min)', 'research payload (perf/ctx-lock-measure) for this start only', '[D3D] CtxLockWait=1 (measure only) for this start') 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit, payload $Payload)"
Test-Machine $soft
$t = Test-Trial $Trial @()
Row 'branch payload' $(if (Test-Path -LiteralPath $Payload) { 'OK' } else { 'FAIL' }) "$Payload (sha $(if (Test-Path -LiteralPath $Payload) { (Sha $Payload).Substring(0, 12) }))"
$hay = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($Payload))
Row "payload string 'ctx lock: MEASURING'" $(if ($hay.Contains('ctx lock: MEASURING', [StringComparison]::Ordinal)) { 'OK' } else { 'WARN' }) 'format strings may be split'
Test-Tools @{ 'heavy mission' = $Heavy; 'ctxlock_readout.py' = (Join-Path $Live 'ctxlock_readout.py') } @('early_generic.py', 'readout_ctxlock_round.py') @('orbit')
$pl = Write-Filled $Item $s $Out $Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live 'readout_ctxlock_round.py'), '--run', '@@ROUND@@') "readout-ctxlock.json" -DryRun:$DryRun
exit $rc
