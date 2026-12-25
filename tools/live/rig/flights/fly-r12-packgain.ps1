#Requires -Version 7
# fly-r12-packgain.ps1 (2026-12-17): fly-r12-q41gain.ps1 with BillboardPackShippedOnly 0 (the shader caches a pilot has); same blocks, reader and limits.
# It answers whether the gain is still there after fix/pack-tie (Q82), not Q41; the item keeps its name, the reader looks for it. Original header:
# fly-r12-q41gain.ps1 (2026-12-12 evening, written before any flight): queue Q41, the K16 packing GAIN on the maps' shipped
# caches, read by readout_q41gain.py (rule pre-registered in its docstring). ONE start: census_f4_germany_f2.miz (the 12-06
# flat A/B's mission), FG off, DLSS 5 off, HoldPose, [Governor] Enabled 0, the start keys of block5\cum_heavy.json plus
# BillboardPackShippedOnly 1, BillboardVbSpread 256, passes 5, BillboardVbSpreadTiming 1, LogSec 2. Lead, prime 15 s at
# BillboardPack 272, 16 x 20 s ABBA "off on on off" x4 (OFF 0, ON 272, BillboardVbSpreadBlock = k in the same step), "end".
# ~11 min with load and exit. Payload: the package's own (identification passed on it 12-12) unless -Payload is given.
#   pwsh -NoProfile -File fly-r12-q41gain.ps1 -Trial <package> -Commit <sha prefix> [-Payload <dll>] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Payload = '',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'q41gain'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_q41gain.py'

function PackKey([string]$V, [string]$Blk) { KeyStep 'D3D' @{ BillboardPack = $V; BillboardVbSpreadBlock = $Blk } }
$pat = @('off', 'on', 'on', 'off')
$st = @(Lead) + @(PackKey '272' '0') + @(Mark 'prime' 15)
for ($k = 1; $k -le 16; $k++) {
  $w = $pat[($k - 1) % 4]
  $st += PackKey $(if ($w -eq 'on') { '272' } else { '0' }) "$k"
  $st += Step 'mark' @{ label = "block $k $w" }
  if ($k -eq 2) { $st += Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' } }
  $st += Step 'wait' @{ seconds = 20 }
}
$st += PackKey '272' '99'; $st += Step 'mark' @{ label = 'end' }; $st += Step 'wait' @{ seconds = 4 }
$arm = New-Arm 'gain' $Ramp $st @{ frameGen = 'Off'; neuralRendering = $false } 180

$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
foreach ($kv in ([ordered]@{ BillboardPackShippedOnly = '0'; BillboardVbSpread = '256'; BillboardVbSpreadPasses = '5'
      BillboardVbSpreadTiming = '1'; BillboardVbSpreadLogSec = '2'; BillboardVbSpreadTimePasses = '0'; BillboardPack = '272'
      BillboardVbSpreadBlock = '0' }).GetEnumerator()) { $d3d[$kv.Key] = $kv.Value }
$suite = [ordered]@{ HoldPose = '1'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'; SrvSpanCount = '0'
  BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = $suite; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure }
$s = New-Scenario $Item 'Q82 gain after fix/pack-tie (readout_q41gain.py, pre-registered 12-12): BillboardPackShippedOnly 0, 16 x 20 s ABBA BillboardPack 0 / 272, G-buffer + flat GPU ms/frame ON - OFF; GO upper < 0 and mean <= -0.05, PASS upper < +0.05, KILL lower > 0.' `
  'FG on; the CPU side of packing (render thread); other maps.' @($arm) $pre `
  @('1 DCS start (~11 min)', '[D3D] spread timing for this start', '[Governor] Enabled 0 for this start') 'normal'
# the arm writes its own ShippedOnly the same: identical keys across blocks except BillboardPack / Block

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('the only one left of')
$pay = $(if ($Payload) { $Payload } else { $t.Payload })
Row 'payload' $(if (Test-Path -LiteralPath $pay) { 'OK' } else { 'FAIL' }) $pay
Test-Tools @{ 'census mission' = $Ramp; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json'); 'readout_q41gain.py' = $Reader } @('early_generic.py', 'capcheck.py') @('orbit', 'engineini')
$pl = Write-Filled $Item $s $Out $pay -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--run', '@@ROUND@@') "readout-q41gain.json" -DryRun:$DryRun
exit $rc
