#Requires -Version 7
# fly-r12-towncensus.ps1 (2026-12-15): queue Q64, the own terrain renderer census ([OwnCensus] On, measure only), exactly as
# pre-registered in readout_towncensus.py. TWO starts, FG off, DLSS 5 off, foveated DLSS off, uncapped, LogSec 10:
#   heavy  heavy_germany_f4.miz, cockpit, HoldPose: settle 20 s; Block 1 150 s; the mission restarted; Block 2 150 s; the mission
#          restarted again (a restart is what frees items: 1,068 on 2026-12-15); 30 s more; then the census off and a 30 s stack capture. ~15 min.
#   move   census_f4_germany_f2_terrproof.miz (destroys and removes buildings at 60 s): settle 60 s; Block 3: the F11 camera 40 km away
#          for 25 s and back for 25 s, 12 times (terrain unloads and loads again, its items are freed), then 40 turns of 180 degrees,
#          8 s each (items out of sight and back). ~21 min.
# Nothing here is known to reload a shader in use: the reader says so in its verdict when none was seen.
# The package must hold the census with its self check (dev/own-census-fix, 2026-12-15). Never with [D3D] TerrainPrefetch or [TerrainHold] on: one observer at a time.
#   pwsh -NoProfile -File fly-r12-towncensus.ps1 -Trial <package> -Commit <sha prefix> [-First <earlier round>] [-PreflightOnly] [-DryRun] [-Force]
# -First: the round before, when that one had too few events; the reader adds up both.
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$First = '', [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'towncensus'; $Reader = "readout_$Item.py"
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Ext = Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua'
$Terrproof = Join-Path $Missions 'census_f4_germany_f2_terrproof.miz'
function Cam([string]$Label, [double]$Az, [double]$El, [double]$Dist, [int]$Sec, [switch]$View) {
  $c = [ordered]@{}; if ($View) { $c.view = 'free' }; $c.mode = 'setpos'; $c.az0 = $Az; $c.rate = 0; $c.el = $El; $c.dist = $Dist
  (Step 'orbit' @{ cmd = $c; label = $Label }), (Step 'wait' @{ seconds = $Sec })
}
$watch = { Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" } }

# The mission presses F2 by itself at 15 s of its time: round 20261216-0220 flew block 2 and the stack capture outside. The rig waits for that and looks (Set-ViewChecked).
$h = @(Lead) + @(Mark 'settle' 20) + @(KeyStep 'OwnCensus' @{ Block = '1' }) + @(Mark 'block 1' 75) + @(& $watch) + @(Step 'wait' @{ seconds = 75 })
$h += KeyStep 'OwnCensus' @{ Block = '0' }
$h += Step 'restart' @{ label = 'r1'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
$h += @(Mark 'settle 2' 20) + @(KeyStep 'OwnCensus' @{ Block = '2' }) + @(Mark 'block 2' 150) + @(KeyStep 'OwnCensus' @{ Block = '0' })
$h += Step 'restart' @{ label = 'r2'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
$h += @(Mark 'end' 30)
# Last, so no block and no freed item is touched: what our own hooks take inside an item call (readout_towncensus.py, "Stock price").
$h += @(KeyStep 'OwnCensus' @{ On = '0' }) + @(Mark 'etw mainstacks' 5)
$h += Step 'sidescript' @{ script = '@@LIVE@@\etwcap-sym.ps1'; name = 'etw-wpr-mainstacks'; seconds = 30; args = [ordered]@{ Profile = 'mainstacks'; Repo = '@@REPO@@' } }
$h += @(Step 'wait' @{ seconds = 55 }) + @(Mark 'etw end' 3)

$m = @(Lead) + @(Mark 'settle' 60) + @(KeyStep 'OwnCensus' @{ Block = '3' }) + @(Step 'mark' @{ label = 'block 3' })
foreach ($i in 1..12) {
  $m += @(Cam "away $i" (30 * $i) 1.5 40000 25 -View:($i -eq 1))      # 1.5 degrees up: about 1 km above the aircraft
  $m += @(Cam "back $i" 180 10 60 25)
  if ($i -eq 2) { $m += & $watch }
}
foreach ($i in 1..40) { $m += @(Cam "turn $i" $(if ($i % 2) { 0 } else { 180 }) 10 60 8) }
$m += @(KeyStep 'OwnCensus' @{ Block = '0' }) + @(Mark 'end' 13)

$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false }
$arms = @((New-Arm 'heavy' $Heavy $h $prof 120), (New-Arm 'move' $Terrproof $m $prof 60))
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
# The engine keys as the app ships them (2026-12-16, before the flight): cum_heavy.json pins TreesByLimit to 0, the app writes 3. Its costs and times
# are left to the module's defaults, as in the app's ini. The reader says for each window whether the tree packing was in.
foreach ($k in @($d3d.Keys | Where-Object { $_ -like 'TreesByLimit*' })) { $d3d.Remove($k) }
$d3d['TreesByLimit'] = '3'
$d3d['TerrainPrefetch'] = '0'; $d3d['TerrainPrefetchSpanSec'] = '0'
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = [ordered]@{ HoldPose = '1'; CbShareCount = '0' }; Diag = [ordered]@{ TerrainItems = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure
  TerrainHold = [ordered]@{ On = '0' }; OwnCensus = [ordered]@{ On = '1'; LogSec = '10'; Block = '0' } }
$s = New-Scenario $Item 'Q64: which terrain items our own code could draw from kept records, what those records rely on, DCS''s price per item; two starts; pre-registered in readout_towncensus.py''s docstring.' `
  'Any gain (nothing is drawn by us); a shader reload; flights far from the ramp; the pilot regime.' $arms $pre @('2 DCS starts (~37 min)', 'one WPR capture of 30 s at the end of heavy', 'keys rewritten live in the developer ini', 'FG off, DLSS 5 off', 'the camera leaves the aircraft') 'normal'
foreach ($kv in $prof.GetEnumerator()) { $s.profileOverrides | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }
$s | Add-Member -NotePropertyName tapEnv -NotePropertyValue ([pscustomobject]@{ DCSC_RIG_EXT = $Ext }) -Force

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$bytes = $(if (Test-Path -LiteralPath $t.Payload) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)) } else { '' })
$has = $bytes.Contains('own census end: block=', [StringComparison]::Ordinal) -and $bytes.Contains('own census: self check passed', [StringComparison]::Ordinal)
Row 'payload holds the census' $(if ($has) { 'OK' } else { 'FAIL' }) 'strings "own census: self check passed", "own census end: block="'
Test-Tools @{ 'heavy mission' = $Heavy; 'terrain proof mission' = $Terrproof; 'rig extension' = $Ext; 'live\etwcap-sym.ps1' = (Join-Path $Live 'etwcap-sym.ps1'); 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json') } @($Reader, 'early.py') @('engineini', 'orbit', 'restart', 'sidescript')
$ship = [ordered]@{ TreesByLimit = '3'; BillboardPack = '272'; BillboardVbSpread = '256'; BillboardPrefilterCache = '1'; BillboardPinAtCreation = '1' }
$off = @($ship.Keys | Where-Object { $d3d[$_] -ne $ship[$_] }) + @('ChainFast', 'ShaderFast', 'SplitFilter', 'BillboardFastReject', 'PassInfoCache', 'EarlyShaders' | Where-Object { $d3d.Contains($_) })
Row 'engine levers as the app ships them' $(if ($off.Count) { 'FAIL' } else { 'OK' }) $(if ($off.Count) { "not the shipped value, or set here: $($off -join ', ')" } else { 'TreesByLimit=3, tree packing and spread on; fast reject, fast shader paths and the state filter not touched' })
if ($First) { Row 'the first round' $(if (Test-Path -LiteralPath (Join-Path $First "readout-$Item.json")) { 'OK' } else { 'FAIL' }) $First }
$plan = ($m | Where-Object { $_.do -eq 'wait' } | Measure-Object seconds -Sum).Sum - 25 - 60 - 13
Row 'block 3' $(if ($plan -eq 920) { 'OK' } else { 'FAIL' }) "$plan s (the reader plans 920)"
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @((Join-Path $Live $Reader), '--run', '@@ROUND@@') + $(if ($First) { @('--first', $First) } else { @() })
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -DryRun:$DryRun
exit $rc
