#Requires -Version 7
# fly-r12-smoke.ps1 (2026-12-15): does each research instrument work in DCS at all? Before any long research part, because two of them flew
# 54 minutes for nothing (their observers met live conditions the test scenes did not have). Two parts, ONE start each, flown apart:
#  -Part ramp (default)   Germany ramp, census_f4_germany_f2.miz. Each key by itself, 6 s off, the next one:
#     ccull      [D3D] ComputeCull                              35 s   (an install that is refused is tried again after 10 s)
#     tprefetch  [D3D] TerrainPrefetch and its timer            35 s
#     thold      [TerrainHold] On                               40 s
#     plean      [D3D] PayloadLean                              15 s
#     tcull      [D3D] TreeCull                                 35 s
#     scope      [Diag] TerrainItems with TerrainItemsScope         45 s   from cand-res3 on (notes/scope-counters.md)
#     2026-12-16, before any flight of cand-res3: without -Keys it flies the observers whose long flights are still to come, thold, tcull, ccull and
#     scope; tprefetch (KILL) and plean (flown) only with -Keys. [Suite] TerrainUpdateCount flew once (20261216-1002), refused to install (the function lies in a
#     range our resolver refuses) and is flown no more.
#  -Part census           census_f4_germany_f2_terrproof.miz (it destroys buildings at 60 s), one key:
#     own        [OwnCensus] On   35 s, one mission restart (it freed 1,068 objects in round 20261215-1647), 25 s, then the camera 40 km away
#                and back twice, 25 s each. Does not read in cand-res1 (round 20261215-1647): fly it with the package that has the fix.
# FG off, DLSS 5 off, uncapped, HoldPose, the start keys of block5\cum_heavy.json; lead 25 s, settle 15 s (census 5 s). All keys switch live in the developer
# ini and are 0 at the start and at the end. Read by readout_keysmoke.py: WORKS / DOES NOT READ / FAULT per key, no timing, no GO.
# Each part under ten minutes with load and exit. The word on each key goes to live\keysmoke\keys.jsonl with the flown payload's hash;
# fly-res1-queue.ps1 flies a part only if its key WORKS there for the same payload.
#   pwsh -NoProfile -File fly-r12-smoke.ps1 -Trial <package> -Commit <sha prefix> [-Part ramp|census] [-Keys ccull,thold | all] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [ValidateSet('ramp', 'census')][string]$Part = 'ramp', [string]$Keys = '', [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'keysmoke'; $Arm = $(if ($Part -eq 'census') { 'kc' } else { 'ks' }); $Reader = 'readout_keysmoke.py'
# key: seconds on, section, what is written for on and for off, the text its payload must hold
$All = [ordered]@{
  ccull     = @(35, 'D3D', @{ ComputeCull = '1' }, @{ ComputeCull = '0' }, 'compute cull: observer on')
  tprefetch = @(35, 'D3D', @{ TerrainPrefetch = '1'; TerrainPrefetchSpanSec = '5' }, @{ TerrainPrefetch = '0'; TerrainPrefetchSpanSec = '0' }, 'terrain prefetch: on=')
  thold     = @(40, 'TerrainHold', @{ On = '1'; Block = '1' }, @{ On = '0'; Block = '0' }, 'terrain hold: on, measure only, same frame, six slots')
  plean     = @(15, 'D3D', @{ PayloadLean = '1' }, @{ PayloadLean = '0' }, 'payload lean: PayloadLean=')
  tcull     = @(35, 'D3D', @{ TreeCull = '1' }, @{ TreeCull = '0' }, 'tree cull: observer on')
  scope     = @(45, 'Diag', @{ TerrainItems = '1'; TerrainItemsScope = '1' }, @{ TerrainItems = '0'; TerrainItemsScope = '0' }, 'terrain scope: on, measure only')
  own       = @(35, 'OwnCensus', @{ On = '1'; Block = '1' }, @{ On = '0'; Block = '0' }, 'own census: on, measure only')
}
$of = @($All.Keys | Where-Object { ($_ -eq 'own') -eq ($Part -eq 'census') })
if (-not $Keys) { $Keys = $(if ($Part -eq 'census') { 'own' } else { 'thold,tcull,ccull,scope' }) }
$want = @($(if ($Keys -eq 'all') { $of } else { $Keys -split ',' | ForEach-Object Trim | Where-Object { $_ } | Select-Object -Unique }))
$bad = @($want | Where-Object { $_ -cnotin $of })
if ($bad.Count -or -not $want.Count) { Write-Host "unknown key: $($bad -join ', ') (part $Part has $($of -join ', '))"; exit 1 }
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })

function Cam([string]$Label, [double]$Az, [double]$El, [double]$Dist, [switch]$View) {   # as in fly-r12-towncensus.ps1
  $c = [ordered]@{}; if ($View) { $c.view = 'free' }; $c.mode = 'setpos'; $c.az0 = $Az; $c.rate = 0; $c.el = $El; $c.dist = $Dist
  (Step 'orbit' @{ cmd = $c; label = $Label }), (Step 'wait' @{ seconds = 25 })
}
$st = @(Lead) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' }) + @(Mark 'settle' $(if ($Part -eq 'census') { 5 } else { 15 }))
foreach ($k in $want) {   # the mark first: what the key logs is then inside its part
  $sec, $section, $on, $off, $null = $All[$k]
  $st += Step 'mark' @{ label = "smoke $k on" }; $st += KeyStep $section $on; $st += Step 'wait' @{ seconds = $sec }
  if ($k -eq 'own') {   # block 1 holds the restart, block 2 the camera's trips: the reader wants the freed objects in block 1
    $st += Step 'restart' @{ label = 'r1'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
    $st += @(Mark 'after the restart' 25) + @(KeyStep $section @{ Block = '2' })
    foreach ($i in 1, 2) { $st += @(Cam "away $i" (30 * $i) 1.5 40000 -View:($i -eq 1)) + @(Cam "back $i" 180 10 60) }
  }
  $st += Step 'mark' @{ label = "smoke $k off" }; $st += KeyStep $section $off; $st += Step 'wait' @{ seconds = 6 }
}
$st += @(Mark 'end' 3)
$Mis = $(if ($Part -eq 'census') { Join-Path $Missions 'census_f4_germany_f2_terrproof.miz' } else { $Ramp })
$Ext = Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua'
$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false }
$armObj = New-Arm $Arm $Mis $st $prof $(if ($Part -eq 'census') { 40 } else { 0 })   # the restart took 37 s
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
foreach ($n in 'ComputeCull', 'TreeCull', 'TerrainPrefetch', 'TerrainPrefetchSpanSec', 'PayloadLean') { $d3d[$n] = '0' }
$d3d['TerrainPrefetchAhead'] = '16'; $d3d['ComputeCullLogSec'] = '5'; $d3d['TreeCullLogSec'] = '5'
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }
  Suite = [ordered]@{ HoldPose = '1'; PoseRotateDps = '0'; CbShareCount = '0' }; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure
  Diag = [ordered]@{ TerrainItems = '0'; TerrainItemsScope = '0'; TerrainItemsSec = '10' }; TerrainHold = [ordered]@{ On = '0'; Sample = '64'; LogSec = '5'; Block = '0' }; OwnCensus = [ordered]@{ On = '0'; LogSec = '8'; Block = '0' } }
$s = New-Scenario $Item "Smoke flight of the research keys, one at a time ($($want -join ', ')): does each one install, read what it is meant to read and uninstall (readout_keysmoke.py)." `
  'Any time, any gain, any GO; another mission, the pilot regime.' @($armObj) $pre @('1 DCS start', 'keys switched live in the developer ini', 'FG off, DLSS 5 off', $(if ($Part -eq 'census') { 'one mission restart, the camera leaves the aircraft' } else { 'the view stays in the cockpit' })) 'normal'
foreach ($kv in $prof.GetEnumerator()) { $s.profileOverrides | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }

$s | Add-Member -NotePropertyName tapEnv -NotePropertyValue ([pscustomobject]@{ DCSC_RIG_EXT = $Ext }) -Force

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit): $Part, $($want -join ', ')"
Test-Machine $soft
$t = Test-Trial $Trial @()
$bytes = $(if (Test-Path -LiteralPath $t.Payload) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)) } else { '' })
foreach ($k in $want) { Row "payload holds $k" $(if ($bytes.Contains($All[$k][4], [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) "string '$($All[$k][4])'" }
Test-Tools @{ 'mission' = $Mis; 'rig extension' = $Ext; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json') } `
  @($Reader, 'readout_thold.py', 'readout_towncensus.py', 'readout_tprefetch.py', 'readout_block1.py', 'early_generic.py') @('engineini', 'orbit', 'restart')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
$min = [double](Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json).items[0].minutes
Row 'under ten minutes' $(if ($min -le 10) { 'OK' } else { 'WARN' }) "$min min"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$t0 = Get-Date
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@', '--keys', ($want -join ',')) "readout-$Item.json" -DryRun:$DryRun
if ($DryRun) { exit $rc }
# the receipt says which payload was flown; the read-out which keys work in it
$r = Get-Receipt $Live $Item $t0 (Get-Candidate $Trial)
$v = $(try { (Get-Content -LiteralPath (Join-Path $r.round "readout-$Item.json") -Raw -ErrorAction Stop | ConvertFrom-Json).keys } catch { })
if (-not $v) { Write-Host 'REPORT no read-out of this package: no key may fly its long part'; exit $(if ($rc) { $rc } else { 3 }) }
foreach ($k in $want) {   # NO DATA says nothing about the key: an earlier word on it stands
  if ($v.$k -and $v.$k -cne 'NO DATA') { Add-Smoke $Live $k ([string]$v.$k) $r.payload $r.round }
  Write-Host "REPORT $k`: $($v.$k)"
}
exit $(if ($rc) { $rc } elseif (@($want | Where-Object { $v.$_ -cne 'WORKS' }).Count) { 1 } else { 0 })
