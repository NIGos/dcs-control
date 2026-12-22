#Requires -Version 7
# fly-r12-eifflight.ps1 (2026-12-21, written before any flight of the flight mode): the flight test of [D3D] EmptyItemSkip=1 with
# EmptyItemSkipFlight=1 (native/dcsqvcull/notes/empty-items-flight.md §8), UNATTENDED: nobody flies. Rule:
# tools\live\readers\specs\emptyskip_flight_20261221.json (readout_logcheck.py; exactness and safety, no gain), then the per-phase
# numbers by readout_emptyskip_flight.py (lists made, items left out a frame, refusals, check time per phase).
# ONE start on eif_flight_senaki.miz (tools\live\rig\missions\make_eif_miz.py from qvbench_i23_f16_ap_nomap.miz): an AI F-16
# "EIF-1" (invisible, immortal, weapons hold) parked 60 s at Senaki, then taxi, take-off, a low pass at 120 m above ground and
# 257 m/s (500 kt), a climb to 6,000 m, back west, a descent, a 360 deg turn at 600 m (2 g), a second low pass with a 90 deg
# turn; its own script writes "EIFPHASE <phase>" in dcs.log at each phase. The rig's camera rides at its cockpit: rig_orbit.lua
# mode follow (F11, Export.LoSetCameraPosition every frame; artifacts\validation-08\orbit, test_rig_orbit_follow.py). The
# player's own F-16 flies on autopilot at 3,962 m as in the leverson soak and is not looked at, except by the F2 step.
# After the route the rig opens F10 (command 15, as qvbench_i23_f16_ap_map.miz does) for 20 s, F2 for 20 s, rides again,
# restarts the mission once and rides 90 s with the parked aircraft (a list again after the restart). Every view change is a
# mark "view f10" / "view f2" / "view follow" in marks.tsv (the readout's phases).
# Keys: [D3D] EmptyItemSkip=1, EmptyItemSkipFlight=1, EmptyItemSkipAhead=15, EmptyItemSkipLogSec=10; TreeCull=0 (first flight:
# the lever alone), ComputeCull=0, TerrainPrefetch=0; the pilot profile otherwise (it has StreamDedupe and ShaderFast/ChainFast,
# the lever's partners). DCS in front, freeVram off, lowerMonitor off (New-Arm). About 25 min, one start.
# Only the first start can check: the AI's taxi time and route over the terrain, LoGetWorldObjects / LoSetCameraPosition in the
# GUI state at speed, the bank sign of the follow camera, F10 by command 15 from the extension, and the follow after a restart.
#   pwsh -NoProfile -File fly-r12-eifflight.ps1 -Trial <package> -Commit <sha prefix> [-Repo <checkout>] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Repo = '', [int]$RouteSec = 1200,
  [switch]$Background, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$BackgroundNeed = @{ privateMb = 31500; gpuMb = 19200 }   # -Background (2026-12-22): the rule judges the lever's own compares and the exit, not milliseconds; the most seen: 30,720 and 18,827 MB
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
if (-not $Repo) { $Repo = Join-Path $Main '.claude\worktrees\integ-levers' }
$Item = 'eifflight'; $Arm = 'eifflight'
$Mission = Join-Path $Missions 'eif_flight_senaki.miz'
$Reader = Join-Path $Repo 'tools\live\readers\readout_logcheck.py'
$PhaseReader = Join-Path $Repo 'tools\live\readers\readout_emptyskip_flight.py'
$SpecName = 'emptyskip_flight_20261221'
$Spec = Join-Path $Repo "tools\live\readers\specs\$SpecName.json"
$Ext = Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })

# the camera at the cockpit of EIF-1; until it is found, at its stand at Senaki looking along its heading (179 deg)
$Follow = [ordered]@{ view = 'free'; mode = 'follow'; unit = 'EIF-1'; fwd = '5'; up = '1'; fx = '-281562'; fy = '16'; fz = '646425'; fh = '179' }
function Ride([string]$L) { (Step 'orbit' @{ cmd = $Follow; label = $L }), (Step 'mark' @{ label = 'view follow' }) }
function Slow { KeyStep 'Log' @{ PerfIntervalSec = '20' } }
function Fast { KeyStep 'Log' @{ PerfIntervalSec = '2' } }
$st = @(Ride 'follow EIF-1') + @(Mark 'parked' 20) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' }) + @(Step 'wait' @{ seconds = 40 })
# the route: parked to 60 s, taxi, take-off, the manoeuvres (~14 min after take-off at the commanded speeds); the phases come
# from the aircraft's own script, the marks only order the read-out
$n = [int][Math]::Ceiling($RouteSec / 200)
for ($i = 1; $i -le $n; $i++) { $st += Mark "route $i" ([int]($RouteSec / $n)) }
$st += @(Slow) + @(Step 'orbit' @{ cmd = [ordered]@{ view = 'none'; mode = 'off'; once = '15' }; label = 'F10' }) + @(Mark 'view f10' 20)
$st += @(Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }) + @(Mark 'view f2' 20) + @(Fast)
$st += @(Ride 'follow again') + @(Step 'wait' @{ seconds = 20 })
$st += Step 'restart' @{ label = 'r1'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
$st += @(Ride 'follow after restart') + @(Mark 'parked r1' 90)
# the lever off and on again while DCS runs (round 20261222-1436: the judge's thread told to stop read as a fault)
$st += @(KeyStep 'D3D' @{ EmptyItemSkip = '0' }) + @(Mark 'lever off' 15) + @(KeyStep 'D3D' @{ EmptyItemSkip = '1' }) + @(Mark 'lever on again' 60)
$st += Step 'mark' @{ label = 'end' }
$armObj = New-Arm $Arm $Mission $st @{ neuralRendering = $true } 120     # + 1 mission load
$d3d = [ordered]@{ EmptyItemSkip = '1'; EmptyItemSkipFlight = '1'; EmptyItemSkipAhead = '15'; EmptyItemSkipLogSec = '10'; TreeCull = '0'; ComputeCull = '0'; TerrainPrefetch = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; D3D = $d3d }
$s = New-Scenario $Item "Empty items in flight (specs\$SpecName.json, safety / exactness): EmptyItemSkip=1 + EmptyItemSkipFlight=1 along an AI F-16's route (low pass, climb, 360 at 600 m, low pass with a 90 deg turn), the camera at its cockpit; F10, F2, 1 restart." `
  'Any gain; frame times; image quality beyond the lever''s own checks.' @($armObj) $pre @('1 DCS start of ~25 min, 1 mission restart', 'pilot profile copy (freeVram off, lowerMonitor off)', 'keys rewritten live in the developer ini', 'unattended: an AI aircraft flies, the rig''s camera follows it (F11)')

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('empty items lever: on, move=%.0f m flight=%d ahead=', 'along the way made in')
Row 'rule and readers' $(if ((Test-Path -LiteralPath $Spec) -and (Test-Path -LiteralPath $Reader) -and (Test-Path -LiteralPath $PhaseReader)) { 'OK' } else { 'FAIL' }) "$Spec; $Reader; $PhaseReader"
function Test-EifMission([string]$Path) {   # the mission file holds the aircraft's script (make_eif_miz.py)
  if (-not (Test-Path -LiteralPath $Path)) { return $false }
  Add-Type -AssemblyName System.IO.Compression.FileSystem
  $z = [IO.Compression.ZipFile]::OpenRead($Path)
  try { $e = $z.Entries | Where-Object FullName -eq 'mission'; if (-not $e) { return $false }; $r = [IO.StreamReader]::new($e.Open()); try { $r.ReadToEnd().Contains('EIFPHASE') } finally { $r.Dispose() } } finally { $z.Dispose() }
}
Row 'mission made by make_eif_miz.py' $(if (Test-EifMission $Mission) { 'OK' } else { 'FAIL' }) "$Mission (py -3 -I tools\live\rig\missions\make_eif_miz.py <qvbench_i23_f16_ap_nomap.miz> <it>)"
Row 'rig extension has mode follow' $(if ((Test-Path -LiteralPath $Ext) -and (Select-String -LiteralPath $Ext -SimpleMatch "st.mode == 'follow'" -Quiet)) { 'OK' } else { 'FAIL' }) $Ext
$views = @($armObj.schedule | Where-Object do -eq 'orbit' | ForEach-Object { "$($_.cmd.view)/$($_.cmd.mode)" }) -join ' '
Row 'views in flown order' $(if ($views -eq 'free/follow none/off air/off free/follow free/follow') { 'OK' } else { 'FAIL' }) $views
Row 'one restart' $(if (@($armObj.schedule | Where-Object do -eq 'restart').Count -eq 1) { 'OK' } else { 'FAIL' }) ''
Test-Tools @{ "mission $(Split-Path $Mission -Leaf)" = $Mission; 'rig ext rig_orbit.lua' = $Ext } @('early_generic.py') @('restart', 'orbit', 'engineini')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
$min = [double](Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json).items[0].minutes
Row 'no longer than 34 min in all' $(if ($min -le 34) { 'OK' } else { 'FAIL' }) "$min min"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--spec', $Spec, '--run', '@@ROUND@@') "readout-logcheck-$SpecName.json" -DryRun:$DryRun -AfterRig {
  param($Round)
  & py -3 -I $PhaseReader --run $Round | Out-Host   # the per-phase numbers beside the rule (report)
}
exit $rc
