#Requires -Version 7
# fly-r12-tworkers.ps1 (2026-12-14): the terrain worker observer ([TerrainRec] Workers, measure only), exactly as pre-registered
# in readout_tworkers.py. ONE start: heavy_germany_f4.miz, FG off, DLSS 5 off, foveated DLSS off, uncapped, HoldPose, F2 15 s /
# F1 10 s lead, the start keys of block5\cum_heavy.json; settle 20 s; 8 blocks of 40 s off on on off on off off on (on =
# Workers 1 with the block's number in Block, off = Workers 0: hooks and threads out); then Workers 0 and "end". ~6 min in the
# mission, ~11 min with load and exit. Nothing here changes what DCS draws.
# The package must come from dev/terrain-workers (or an integration that has it): its payload holds the observer.
#   pwsh -NoProfile -File fly-r12-tworkers.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
throw 'withdrawn 2026-12-14 after the review: the worker observer does not fly; see fly-r12-thold.ps1'
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'tworkers'; $Arm = 'tw'; $Reader = "readout_$Item.py"
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })

$st = @(Lead) + @(Mark 'settle' 20)
$pat = @('off', 'on', 'on', 'off', 'on', 'off', 'off', 'on')
$prev = 'off'; $k = 0
foreach ($s in $pat) {
  $k++
  if ($s -eq 'on') { $st += KeyStep 'TerrainRec' @{ Workers = '1'; Block = "$k" } }
  elseif ($prev -eq 'on') { $st += KeyStep 'TerrainRec' @{ Workers = '0' } }
  $st += Step 'mark' @{ label = "block $k $s" }
  if ($k -eq 4) { $st += Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" } }     # two ON blocks are closed
  $st += Step 'wait' @{ seconds = 40 }
  $prev = $s
}
$st += KeyStep 'TerrainRec' @{ Workers = '0' }
$st += @(Mark 'end' 3)
$armObj = New-Arm $Arm $Heavy $st @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false } 60
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = [ordered]@{ HoldPose = '1' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure
  TerrainRec = [ordered]@{ Workers = '0'; WorkersThreads = '3'; WorkersSample = '1024'; WorkersDry = '1'; LogSec = '10'; Block = '0' } }
$s = New-Scenario $Item "terrain worker observer (readout_tworkers.py): [TerrainRec] Workers 0 / 1, 8 x 40 s; heavy, FG off, DLSS 5 off, HoldPose; per family wrong / ready / projected net, pre-registered in the reader's docstring." `
  'Any gain: nothing is replayed, the net is a projection from measured stock time and older prices; a moving head; the pilot regime.' @($armObj) $pre @('1 DCS start (~11 min)', 'keys rewritten live in the developer ini', 'FG off, DLSS 5 off') 'normal'
foreach ($kv in ([ordered]@{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false }).GetEnumerator()) { $s.profileOverrides | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('terrain workers projection: block=', 'dcsqv terrain observer')
# without the observer in the payload the flight has no data: a FAIL here, not the library's WARN
$has = (Test-Path -LiteralPath $t.Payload) -and [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)).Contains('terrain workers: not installed', [StringComparison]::Ordinal)
Row 'payload holds the observer' $(if ($has) { 'OK' } else { 'FAIL' }) 'string "terrain workers: not installed"'
Test-Tools @{ 'heavy mission' = $Heavy; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json') } @($Reader, 'readout_refly.py') @('engineini')
$nb = @($st | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ (on|off)$' }).Count
Row 'blocks' $(if ($nb -eq 8) { 'OK' } else { 'FAIL' }) "$nb blocks of 40 s"
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@', '--engine-dir', $Live) "readout-$Item.json" -DryRun:$DryRun
exit $rc
