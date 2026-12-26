#Requires -Version 7
# fly-prep-q34.ps1 (2026-12-13, written before any flight; not run): queue Q34 parts 1-2, the VRAM census (X2 / W-24)
# and the texturesGC call (X3) on DCS 2.9.33, with the engine payload of branch prep/q34 (perf/f9-vram-keys ad06e48b
# ported onto r12/integ c42bbcf1, build guard extended to 2.9.33.31054; every key default 0). Read by
# tools\live\readers\readout_logcheck.py with live\specs\prep-q34-census.json (part 1, engagement + REPORT) and
# live\specs\prep-q34-x3gc.json (part 2, the X3 rule of RUNNER_PLAN line 202; mapping of its FAIL in PREP-builds.md).
# ONE start: heavy_germany_f4.miz, the pilot's regime as flown (no profile override; freeVram / lowerMonitor false),
# HoldPose, [Governor] Enabled 0, the start keys of block5\cum_heavy.json; [Dev] VramCensus 3, VramCensusAtFlySec
# 2,40,150, TexturesGcAtFlySec 5 from the start; then F2 and a live VramCensusNow 1. ~9 min with load and exit.
# Part 3 (X4 lazy evict under vramhog pressure) and the Cheeky VRAM_STAGE lines are not in this start (PREP-builds.md).
#   pwsh -NoProfile -File fly-prep-q34.ps1 -Trial <package> -Commit <its sha prefix> -Payload <prep/q34 DcsQvCullPayload.dll>
#        [-PreflightOnly] [-DryRun] [-Force]
# -Payload: the prep/q34 build's payload (default: that worktree's artifacts\native\dcsqvcull\DcsQvCullPayload.dll),
# flown as the developer payload over the package's app (the package's own payload is not used).
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Payload,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'pq34'; $Arm = 'vcen'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Repo = $R12Repo
$Reader = Join-Path $Repo 'tools\live\readers\readout_logcheck.py'
$Spec1 = Join-Path $Live 'specs\prep-q34-census.json'
$Spec2 = Join-Path $Live 'specs\prep-q34-x3gc.json'
if (-not $Payload) { $Payload = Join-Path $Main '.claude\worktrees\prep-q34\artifacts\native\dcsqvcull\DcsQvCullPayload.dll' }

# Start keys fire the censuses at fly+2 / +40 / +150 and texturesGC at fly+5 (flight clock = steady Quad Views frames);
# the follow-ups of texturesGC come at +2 / +10 / +30 s after the call.
$st = @(Lead) + @(Mark 'settle' 20) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' })
$st += Mark 'f1 censuses' 150   # past fly+150 and its full list
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }
$st += Step 'wait' @{ seconds = 15 }
$st += Step 'mark' @{ label = 'census now f2' }
$st += KeyStep 'Dev' @{ VramCensusNow = 1 }
$st += Step 'wait' @{ seconds = 20 }
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }
$st += Step 'mark' @{ label = 'end' }
$armObj = New-Arm $Arm $Heavy $st @{} 240
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$suite = [ordered]@{ HoldPose = '1'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'; SrvSpanCount = '0'
  BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$dev = [ordered]@{ VramCensus = '3'; VramCensusEverySec = '0'; VramCensusAtFlySec = '2,40,150'; VramCensusNow = '0'
  TexturesGcAtFlySec = '5'; TexturesGcNow = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = $suite; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure; Dev = $dev }
$s = New-Scenario $Item 'Q34 parts 1-2 (prep/q34): VRAM census x4 (X2 / W-24 composition, REPORT) and texturesGC at fly+5 (X3: PASS peak -500 MB, no hitch > 100 ms; KILL hitch or > -200 MB), heavy, pilot regime.' `
  'Frame time; X4 lazy evict under pressure (needs the vramhog arm); Cheeky VRAM_STAGE lines.' @($armObj) $pre `
  @('1 DCS start (~9 min)', 'DCS resource dumps (getResourcesList, RenderGraph::dumpResources) x4, one render::texturesGC()', '[Governor] Enabled 0 for this start') 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit, payload $Payload)"
Test-Machine $soft
$t = Test-Trial $Trial @()
Row 'prep/q34 payload' $(if (Test-Path -LiteralPath $Payload) { 'OK' } else { $soft }) $(if (Test-Path -LiteralPath $Payload) { "$Payload (sha $((Sha $Payload).Substring(0, 12)))" } else { "missing: $Payload (build prep/q34 first: scripts\build-dcsqvcull.ps1 in its worktree)" })
if (Test-Path -LiteralPath $Payload) {
  $bytes = [IO.File]::ReadAllBytes($Payload)
  $hay = [Text.Encoding]::Latin1.GetString($bytes)
  $hayW = [Text.Encoding]::Unicode.GetString($bytes) + [Text.Encoding]::Unicode.GetString($bytes, 1, $bytes.Length - 1)   # wide ini key names
  foreach ($s2 in @('vram census: on (DCS %s modules match', '2.9.33.31054')) {
    Row "payload string '$s2'" $(if ($hay.Contains($s2, [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) 'the prep/q34 port is in this payload'
  }
  foreach ($s2 in @('VramCensusAtFlySec', 'TexturesGcAtFlySec')) {
    Row "payload key L'$s2'" $(if ($hayW.Contains($s2, [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) 'the [Dev] key is read by this payload'
  }
}
Test-Tools @{ 'heavy mission' = $Heavy; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json'); 'readout_logcheck.py' = $Reader; 'spec census' = $Spec1; 'spec x3' = $Spec2 } @('capcheck.py', 'early_generic.py') @('orbit', 'engineini')
foreach ($sp in @($Spec1, $Spec2)) {
  if ((Test-Path -LiteralPath $sp) -and (Test-Path -LiteralPath $Reader) -and -not (Get-Process DCS -ErrorAction SilentlyContinue)) {
    $sha = (& py -3 -I $Reader --sha $sp 2>&1 | Out-String).Trim()
    Row "spec sha16 $(Split-Path $sp -Leaf)" $(if ($LASTEXITCODE -eq 0) { 'INFO' } else { 'FAIL' }) $sha
  }
}
$pl = Write-Filled $Item $s $Out $Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$start = (Get-Date).AddSeconds(-2)
$ra = @($Reader, '--spec', $Spec1, '--run', '@@ROUND@@')
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-logcheck-prep_q34_census.json" -DryRun:$DryRun
if (-not $DryRun) {
  $round = Find-Round $start $pl $Out
  if ($round) { & py -3 -I $Reader --spec $Spec2 --run $round.FullName | Out-Host }
}
exit $rc
