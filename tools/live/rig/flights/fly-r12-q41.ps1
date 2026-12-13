#Requires -Version 7
# fly-r12-q41.ps1 (2026-12-12, written before any flight): queue Q41, packed trees from the maps' shipped caches only
# ([D3D] BillboardPackShippedOnly=1, fix/bbpack-shipped-caches), read by tools\live\readers\readout_logcheck.py
# --spec specs\q41_bbpack_shipped.json (pre-registered in the spec: identification and engagement; the K16 gain re-read is
# a separate, non-blocking item). ONE start: heavy_germany_f4.miz (trees in view), FG off (profile override), HoldPose,
# [Governor] Enabled 0, the start keys of block5\cum_heavy.json ([D3D] BillboardPack 272 ...) plus BillboardPackShippedOnly 1.
# Lead, 90 s F1, F2 45 s, F1 45 s, "end". ~8 min with load and exit. A watchdog (early_generic.py) stops a start that
# did not fly or whose module log is not written.
#   pwsh -NoProfile -File fly-r12-q41.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'q41'; $Arm = 'bbship'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Repo = $R12Repo   # the reader and its specs are in r12/integ
$Reader = Join-Path $Repo 'tools\live\readers\readout_logcheck.py'
$Spec = Join-Path $Repo 'tools\live\readers\specs\q41_bbpack_shipped.json'

$st = @(Lead) + @(Mark 'trees f1' 30)
$st += Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' }
$st += Step 'wait' @{ seconds = 60 }
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }
$st += Mark 'trees f2' 45
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }
$st += Mark 'trees f1 again' 45
$st += Step 'mark' @{ label = 'end' }
$armObj = New-Arm $Arm $Heavy $st @{ frameGen = 'Off' } 240
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$d3d['BillboardPackShippedOnly'] = '1'
$suite = [ordered]@{ HoldPose = '1'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'; SrvSpanCount = '0'
  BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = $suite; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure }
$s = New-Scenario $Item 'Q41 (specs\q41_bbpack_shipped.json): [D3D] BillboardPackShippedOnly=1, heavy, FG off: shipped-cache scan, K build, packed draws, status on, no latch.' `
  'The K16 frame-time gain (separate item); FG on.' @($armObj) $pre `
  @('1 DCS start (~8 min)', '[D3D] BillboardPackShippedOnly=1 (developer key) for this start', '[Governor] Enabled 0 for this start') 'normal'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('BillboardPackShippedOnly', 'shipped caches')
Test-Tools @{ 'heavy mission' = $Heavy; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json'); 'readout_logcheck.py' = $Reader; 'q41 spec' = $Spec } @('capcheck.py', 'early_generic.py') @('orbit')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @($Reader, '--spec', $Spec, '--run', '@@ROUND@@')
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-logcheck-q41_bbpack_shipped.json" -DryRun:$DryRun
exit $rc
