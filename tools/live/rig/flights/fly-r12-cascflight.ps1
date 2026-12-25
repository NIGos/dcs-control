#Requires -Version 7
# fly-r12-cascflight.ps1 (2026-12-22, written before any flight of it): [Shadows] CascadeCache=1 + CascadeCacheNear=1 with an aircraft that MOVES, in ONE start.
# census_germany_low.miz (F-16C, 450 m), cockpit, frame generation and DLSS 5 off, uncapped, HoldPose, the start keys of fly-r12-levers.ps1.
#   cs  the head still:            2 cycles of 20 s blocks off on on off
#   ct  the head turning 20 degrees to each side: the same
#   cv  the texel check (CascadeCacheVerify=31), 64 s still + 64 s turning, no time judged. It is skipped by the module while the shadow recorder or shadow batching works, so both
#       are off for it. 31 has no factor in common with the 6 reuse passes of a 4-frame cycle: both cascades and all ages come up (an even number sees one cascade only).
# What the check cannot see: the redraw uses the lever's own window (6 % wider than DCS's, not on DCS's texel grid) and the held sun, so it finds only casters of the terrain item that
# changed since the capture (wind, turning parts, level of detail). Shimmer of far shadow edges needs eyes. Rules: readout_cascflight.py.
#   pwsh -NoProfile -File fly-r12-cascflight.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = 'cascflight'; $Reader = 'readout_cascflight.py'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Mission = Join-Path $Missions 'census_germany_low.miz'

function Casc([string]$V, [string]$Verify = '0') { KeyStep 'Shadows' @{ CascadeCache = $V; CascadeCacheNear = $V; CascadeCacheVerify = $Verify } }
function Leg([string]$L) {
  $x = @(); $k = 0
  foreach ($c in 1, 2) {
    $x += Mark "$L $((++$k)) off" 20; $x += Casc '1'; $x += Mark "$L warm" 5
    $x += Mark "$L $((++$k)) on" 20; $x += Mark "$L $((++$k)) on" 20; $x += Casc '0'; $x += Mark "$L $((++$k)) off" 20
  }
  $x
}
$Turn = 'mode=targets;targets=-20,0|20,0;move_ms=4000;dwell_ms=1000'; $Still = 'mode=fixed;x=0;y=0'
$st = @(Lead) + @(Mark 'settle' 25) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' })
$st += @(Mark 'cs start' 8) + @(Leg 'cs')
$st += @(Step 'simhead' @{ program = $Turn }) + @(Mark 'ct start' 8) + @(Leg 'ct')
$st += @(Step 'simhead' @{ program = $Still }) + @(KeyStep 'Model' @{ ShadowRecorder = '0'; ShadowBatching = '0' }) + @(Mark 'cv start' 12)
$st += @(Casc '1' '31') + @(Mark 'cv still' 64) + @(Step 'simhead' @{ program = $Turn }) + @(Mark 'cv turning' 64)
$st += @(Casc '0') + @(Step 'simhead' @{ program = $Still }) + @(KeyStep 'Model' @{ ShadowRecorder = '1'; ShadowBatching = '1' }) + @(Mark 'end' 5)

$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false }
$arm = New-Arm 'cf' $Mission $st $prof 60
$arm | Add-Member -NotePropertyName simHead -NotePropertyValue $Still -Force; $arm | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
foreach ($n in 'TreesByLimit', 'TerrainPrefetch', 'TerrainPrefetchSpanSec', 'TreeCull', 'ComputeCull', 'EmptyItemSkip', 'EmptyItemSkipFlight') { $d3d[$n] = '0' }
$d3d['SmallExactLogSec'] = '2'; $d3d['EmptyItemSkipLogSec'] = '5'; $d3d['ShaderFast'] = '3'; $d3d['ChainFast'] = '7'
$d3d['BillboardVbSpreadTiming'] = '1'; $d3d['BillboardVbSpreadTimePasses'] = '2'; $d3d['BillboardVbSpreadLogSec'] = '2'   # GPU time of the cascade passes, in every block alike
$rtm = [ordered]@{}; foreach ($p in $cum.engineIniPre.RtMeasure.PSObject.Properties) { $rtm[$p.Name] = [string]$p.Value }
foreach ($n in 'EmptyOracle', 'EmptyOracleDump', 'EmptyItemsCount', 'EmptyItemsSkip', 'EmptySkip', 'EmptySkip2') { $rtm[$n] = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Effects = [ordered]@{ SkipSameConstantUpload = '0' }; Texture = [ordered]@{ StreamDedupe = '1' }
  Model = [ordered]@{ ParallelUpload = '0'; DirectUpload = '0'; PeripheralLodScale = '0'; ShadowRecorder = '1'; ShadowBatching = '1' }
  Shadows = [ordered]@{ CascadeCache = '0'; CascadeCacheNear = '0'; CascadeCacheVerify = '0' }
  Suite = [ordered]@{ HoldPose = '1'; PoseRotateDps = '0'; BenchParallelUpload = '0'; BenchDirectUpload = '0'; DirectUploadVerify = '0'; DirectUploadCount = '0'; CbShareCount = '0' }
  Governor = [ordered]@{ Enabled = '0' }; Water = [ordered]@{ SkipHiddenWater = '0' }; D3D = $d3d; RtMeasure = $rtm
  Diag = [ordered]@{ TerrainItems = '0'; TerrainItemsScope = '0'; ShaderCatalog = '0' }; TerrainHold = [ordered]@{ On = '0'; WithSkip = '0' }; OwnCensus = [ordered]@{ On = '0' } }
$s = New-Scenario $Item 'Near cascade cache in flight: share of reuse and GPU time of the cascades with the head still and turning, then stale texels (readout_cascflight.py).' `
  'How the shadows look (shimmer, the wider window); frame generation and DLSS 5; other scenes.' @($arm) $pre @('1 DCS start', 'keys rewritten live in the developer ini', 'FG off, DLSS 5 off', 'the simulated head turns 20 degrees to each side') 'normal'
foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('cascade cache: near form %s', 'reuse passes compared with a full redraw')
$hay = $(if (Test-Path -LiteralPath $t.Payload) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)) } else { '' })
foreach ($k in 'CascadeCacheNear', 'CascadeCacheVerify', 'ShadowRecorder', 'ShadowBatching', 'BillboardVbSpreadTimePasses') { Row "package knows $k" $(if ($hay.Contains(($k.ToCharArray() -join "`0") + "`0", [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) '' }
Test-Tools @{ 'mission' = $Mission; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json') } @($Reader, 'early_generic.py') @('engineini', 'simhead')
# Followed through the plan: each block in its state, no check inside a timed block, all back at the end.
$c = '0'; $v = '0'; $m = '1'; $bad = @()
foreach ($x in $arm.schedule) {
  if ($x.do -eq 'engineini' -and $x.section -eq 'Shadows') { if ($x.set.CascadeCache -ne $x.set.CascadeCacheNear) { $bad += 'the two keys differ' }; $c = $x.set.CascadeCache; $v = $x.set.CascadeCacheVerify }
  if ($x.do -eq 'engineini' -and $x.section -eq 'Model') { $m = $x.set.ShadowRecorder }
  if ($x.do -eq 'mark') { $want = switch -Regex ($x.label) { '^c[st] \d+ on$' { '1/0/1' } '^c[st] \d+ off$' { '0/0/1' } '^cv (still|turning)$' { '1/31/0' } '^end$' { '0/0/1' } }; if ($want -and "$c/$v/$m" -ne $want) { $bad += "$($x.label): cache/check/recorder $c/$v/$m" } }
}
Row 'each block in its state' $(if ($bad.Count) { 'FAIL' } else { 'OK' }) ($bad -join '; ')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
