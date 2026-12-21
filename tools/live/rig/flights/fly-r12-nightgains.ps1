#Requires -Version 7
# fly-r12-nightgains.ps1 (2026-12-21): what two built levers save, in ONE start with frame generation off (readout_nightgains.py has the reading).
# heavy_germany_f4.miz in the cockpit, DLSS 5 off, uncapped, the start keys of block5\cum_heavy.json, HoldPose. One lever at a time, the other at 0; 20 s blocks,
# off on on off:
#   ws  16 blocks  [Water] SkipHiddenWater 0 / 3, the view still
#   wt  12 blocks  the same while the simulated head goes 20 degrees to each side, 40 degrees in 4 s and 1 s of rest (10 degrees a second on average, 19 at
#                  most). The culling cameras follow this head (round 20261217-0219: the lever's direction guard drew nearly every view while it turned);
#                  [Suite] PoseRotateDps turns nothing here (mix.ps1). That round saw water far to a side (its sweep was 60 degrees): hence 20.
#   es  12 blocks  [D3D] EmptyItemSkip 0 / 1, the view still. Switching it off drops its list, so before each two ON blocks 50 s pass while it makes and
#                  checks a new one (about 38 s expected: 5 to begin, 3-8 to record, 23 for the first check in round 20261221-1400). Flown last: DCS loads
#                  far blocks for about two minutes, and a cascade that lists a new one is refused.
#   'thold census' 120 s, both levers 0: free. -Census 'TerrainHold/On=1;Section/Key=value' writes keys at its start; keys named On go back to 0 at its end.
#                  -Census 'TerrainHold/WithSkip=1' (2026-12-21, Q67): that census counts only while EmptyItemSkip leaves items out, so the lever goes on again
#                  behind the last block, 'thold warm' gives it 60 s for its list, and the census runs with it for 120 s; then both go back to 0. TerrainHold On stays 0.
#   'cpu trace'    behind the census (2026-12-21): EmptyItemSkip on, WithSkip 0; one 30 s capture of waits and CPU samples with stacks by tools\etw\etwcap.ps1
#                  mainstacks, the instrument of the 12-14 rounds. Only kept: <arm folder>\etw-cpu\trace.etl (1 to 2 GB, addresses, no names). No capture: the
#                  flight goes on, status.json has the reason.
# About 21 min in the mission, 26 with load and exit.
#   pwsh -NoProfile -File fly-r12-nightgains.ps1 -Trial <package> -Commit <sha prefix> [-Census <keys>] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Census = '',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'nightgains'; $Arm = 'ng'; $Reader = 'readout_nightgains.py'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })

$cx = [ordered]@{}
foreach ($c in @($Census -split ';' | Where-Object { $_.Trim() })) {
  if ($c.Trim() -notmatch '^(\w+)/(\w+)=(.*)$') { throw "-Census: '$c' is not Section/Key=value" }
  if (-not $cx[$Matches[1]]) { $cx[$Matches[1]] = @{} }
  $cx[$Matches[1]][$Matches[2]] = $Matches[3]
}
function Water([string]$V) { KeyStep 'Water' @{ SkipHiddenWater = $V } }
function Empties([string]$V) { KeyStep 'D3D' @{ EmptyItemSkip = $V } }
function Leg([string]$L, [int]$Cycles, [scriptblock]$On, [scriptblock]$Off, [int]$Warm = 0) {   # off on on off, $Cycles times
  $x = @(); $k = 0
  for ($c = 0; $c -lt $Cycles; $c++) {
    $x += Mark "$L $((++$k)) off" 20
    $x += & $On
    if ($Warm) { $x += Mark "$L warm" $Warm }
    $x += Mark "$L $((++$k)) on" 20
    $x += Mark "$L $((++$k)) on" 20
    $x += & $Off
    $x += Mark "$L $((++$k)) off" 20
  }
  $x
}
$Turn = 'mode=targets;targets=-20,0|20,0;move_ms=4000;dwell_ms=1000'
$st = @(Lead) + @(Mark 'settle' 25) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' })
$st += @(Mark 'ws start' 1) + @(Leg 'ws' 4 { Water '3' } { Water '0' })
$st += @(Step 'simhead' @{ program = $Turn }) + @(Mark 'wt start' 8) + @(Leg 'wt' 3 { Water '3' } { Water '0' })
$st += @(Step 'simhead' @{ program = 'mode=fixed;x=0;y=0' }) + @(Mark 'es start' 8) + @(Leg 'es' 3 { Empties '1' } { Empties '0' } 50)
$ride = $cx['TerrainHold'] -and $cx['TerrainHold']['WithSkip'] -eq '1'
if ($ride) { $st += @(Empties '1') + @(Mark 'thold warm' 60) }
$st += Step 'mark' @{ label = 'thold census' }
foreach ($sec in $cx.Keys) { $st += KeyStep $sec $cx[$sec] }
$st += Step 'wait' @{ seconds = 120 }
foreach ($sec in $cx.Keys) { if ($cx[$sec].ContainsKey('On')) { $st += KeyStep $sec @{ On = '0' } } }
if ($ride) { $st += @(KeyStep 'TerrainHold' @{ WithSkip = '0' }) + @(Mark 'trace warm' 3) } else { $st += @(Empties '1') + @(Mark 'trace warm' 60) }
$st += Step 'mark' @{ label = 'cpu trace' }
$st += Step 'sidescript' @{ script = '@@REPO@@\tools\etw\etwcap.ps1'; name = 'etw-cpu'; seconds = 30; args = [ordered]@{ Profile = 'mainstacks'; Export = 'later' } }
$st += @(Step 'wait' @{ seconds = 48 }) + @(Empties '0')
$st += @(Mark 'end' 5)

$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false }
$armObj = New-Arm $Arm $Heavy $st $prof 60
$armObj | Add-Member -NotePropertyName simHead -NotePropertyValue 'mode=fixed;x=0;y=0' -Force
$armObj | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
foreach ($n in 'TreesByLimit', 'TerrainPrefetch', 'TerrainPrefetchSpanSec', 'TreeCull', 'ComputeCull', 'EmptyItemSkip', 'EmptyItemSkipFlight') { $d3d[$n] = '0' }
$d3d['EmptyItemSkipLogSec'] = '5'; $d3d['SmallExactLogSec'] = '2'; $d3d['ShaderFast'] = '3'; $d3d['ChainFast'] = '7'
$rtm = [ordered]@{}; foreach ($p in $cum.engineIniPre.RtMeasure.PSObject.Properties) { $rtm[$p.Name] = [string]$p.Value }
foreach ($n in 'EmptyOracle', 'EmptyOracleDump', 'EmptyItemsCount', 'EmptyItemsSkip', 'EmptySkip', 'EmptySkip2') { $rtm[$n] = '0' }   # each refuses the lever
# As fly-r12-emptyskip.ps1: the keys that may hold a slot of the lever's write watch stay 0, in both arms.
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Effects = [ordered]@{ SkipSameConstantUpload = '0' }; Model = [ordered]@{ ParallelUpload = '0'; DirectUpload = '0'; PeripheralLodScale = '0' }; Texture = [ordered]@{ StreamDedupe = '1' }
  Suite = [ordered]@{ HoldPose = '1'; PoseRotateDps = '0'; BenchParallelUpload = '0'; BenchDirectUpload = '0'; DirectUploadVerify = '0'; DirectUploadCount = '0'; CbShareCount = '0' }
  Governor = [ordered]@{ Enabled = '0' }; Water = [ordered]@{ SkipHiddenWater = '0'; NoSubmitProbe = '4' }; D3D = $d3d; RtMeasure = $rtm
  Diag = [ordered]@{ TerrainItems = '0'; TerrainItemsScope = '0'; ShaderCatalog = '0' }; TerrainHold = [ordered]@{ On = '0'; WithSkip = '0'; LogSec = '10' }; OwnCensus = [ordered]@{ On = '0' } }
$s = New-Scenario $Item 'Gain of [Water] SkipHiddenWater=3 (view still, then turning) and [D3D] EmptyItemSkip=1 (still), 20 s blocks off on on off, one lever at a time (readout_nightgains.py); then 2 min for a census.' `
  'Frame generation and DLSS 5; an aircraft that moves; a view of water; other scenes.' @($armObj) $pre @('1 DCS start (~25 min)', 'keys rewritten live in the developer ini', 'FG off, DLSS 5 off', 'the simulated head turns 20 degrees to each side for 4 minutes', 'a 30 s ETW capture at the end (elevated, kept as trace.etl)') 'normal'
foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$bytes = $(if (Test-Path -LiteralPath $t.Payload) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)) } else { '' })
foreach ($n in 'empty items lever: on, move=', 'water skip: [Water] SkipHiddenWater=') { Row "payload holds '$n'" $(if ($bytes.Contains($n, [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) '' }
if ($ride) { $n = 'terrain hold beside the skip:'; Row "payload holds '$n'" $(if ($bytes.Contains($n, [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) 'the census of -Census TerrainHold/WithSkip=1' }
Test-Tools @{ 'heavy mission' = $Heavy; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json') } @($Reader, 'early_generic.py') @('engineini', 'simhead', 'sidescript')
$etw = Join-Path $R12Repo 'tools\etw\etwcap.ps1'; $xp = Join-Path $(if ($env:DCSC_WPT) { $env:DCSC_WPT } else { Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\Windows Performance Toolkit' }) 'xperf.exe'
$no = @($etw, $xp | Where-Object { -not (Test-Path -LiteralPath $_) }); Row 'cpu trace: etwcap.ps1 and xperf.exe' $(if ($no.Count) { 'WARN' } else { 'OK' }) $(if ($no.Count) { "no trace, the flight goes on: $($no -join ', ') not there" } else { '' })
# Followed through the plan: never both levers, each block in its own state, and both 0 for the census.
$w = '0'; $e = '0'; $h = '0'; $on = '0'; $bad = @(); $prev = ''; $traces = 0
foreach ($x in $armObj.schedule) {
  if ($x.do -eq 'engineini') { if ($null -ne $x.set.SkipHiddenWater) { $w = $x.set.SkipHiddenWater }; if ($null -ne $x.set.EmptyItemSkip) { $e = $x.set.EmptyItemSkip }
    if ($x.section -eq 'TerrainHold') { if ($null -ne $x.set.WithSkip) { $h = $x.set.WithSkip }; if ($null -ne $x.set.On) { $on = $x.set.On } } }
  if ($w -ne '0' -and $e -ne '0') { $bad += "both on at $($x.label)" }
  if ($x.do -eq 'mark' -and $x.label -match '^(w|e)[st] \d+ (on|off)$') {
    $want = $(if ($Matches[2] -eq 'off') { '0/0' } elseif ($Matches[1] -eq 'w') { '3/0' } else { '0/1' })
    if ("$w/$e" -ne $want) { $bad += "$($x.label): water/empties $w/$e" }
    if ($h -ne '0' -or $on -ne '0') { $bad += "$($x.label): a TerrainHold census is on in a block" }
  }
  if ($x.do -eq 'sidescript') { $traces++; if ("$w/$e/$h/$on" -ne '0/1/0/0' -or $prev -ne 'cpu trace') { $bad += "the trace starts with $w/$e/$h/$on behind '$prev'" } }
  if ($x.do -eq 'mark') { $prev = $x.label }
  if ($x.do -eq 'mark' -and $x.label -eq 'thold census' -and "$w/$e" -ne $(if ($ride) { '0/1' } else { '0/0' })) { $bad += "the census starts with water/empties $w/$e" }
}
if ($traces -ne 1) { $bad += "$traces traces, one wanted" }
if ($ride -and $on -ne '0') { $bad += 'TerrainHold On beside WithSkip' }
if ("$w/$e/$h/$on" -ne '0/0/0/0') { $bad += "left on at the end: water/empties/WithSkip/On $w/$e/$h/$on" }
Row 'one lever at a time, each block in its state' $(if ($bad.Count) { 'FAIL' } else { 'OK' }) ($bad -join '; ')
Row 'census slot' 'INFO' $(if ($Census) { $Census } else { 'free (no keys)' })
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun
exit $rc
