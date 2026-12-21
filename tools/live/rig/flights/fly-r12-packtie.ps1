#Requires -Version 7
# fly-r12-packtie.ps1 (2026-12-17, written before any flight of fix/pack-tie): queue Q82, DCS's own shader picked for the grass
# of Iraq. Read by tools\live\readers\readout_logcheck.py --spec specs\packtie_iraq.json (pre-registered in the spec). ONE start:
# the F-4E Iraq take-off (green-fodder grass), the pilot profile as it is (frame generation, shader caches), BillboardPack 272 as
# the app writes it, TreesByLimit 0 so that packing stays on whatever limits. F2 15 s, F1 100 s, F2 45 s, F1 45 s. ~8 min.
# 2026-12-21 (integ/levers-079, Q82 grass settle on fix/q82-grass-settle): into the repo, with -Repo for the checkout that holds the reader and the
# spec (r12-next is gone). Rule unchanged: readout_logcheck.py 73435877b8b63a71 with specs\packtie_iraq.json fadaae3a812a2ce2, as registered 12-17.
#   pwsh -NoProfile -File fly-r12-packtie.ps1 -Trial <package> -Commit <sha prefix> [-Repo <checkout>] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Repo = '',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'packtie'; $Arm = 'iraq'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
if (-not $Repo) { $Repo = Join-Path $Main '.claude\worktrees\integ-levers' }
$Iraq = Join-Path $FgDiag 'missions\iraq_dusk\F-4_IA_Iraq_Takeoff_1730.miz'
$Reader = Join-Path $Repo 'tools\live\readers\readout_logcheck.py'
$Spec = Join-Path $Repo 'tools\live\readers\specs\packtie_iraq.json'

$st = @(Lead) + @(Mark 'trees f1' 30)
$st += Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' }
$st += Step 'wait' @{ seconds = 60 }
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }
$st += Mark 'trees f2' 45
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }
$st += Mark 'trees f1 again' 45
$st += Step 'mark' @{ label = 'end' }
$armObj = New-Arm $Arm $Iraq $st @{} 240
$d3d = [ordered]@{ BillboardPack = '272'; BillboardVbSpread = '256'; TreesByLimit = '0'; BillboardVbSpreadLogSec = '10' }
$suite = [ordered]@{ HoldPose = '1'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'; SrvSpanCount = '0'
  BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = $suite; D3D = $d3d }
$s = New-Scenario $Item 'Q82 (specs\packtie_iraq.json): the grass of Iraq takes the tree shader variant with motion, as the only one left; packing as before.' `
  'The look of the grass; any frame time.' @($armObj) $pre @('1 DCS start (~8 min)', '[D3D] TreesByLimit=0 for this start')

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('the only one left of')
Test-Tools @{ 'Iraq mission' = $Iraq; 'readout_logcheck.py' = $Reader; 'packtie spec' = $Spec } @('capcheck.py', 'early_generic.py') @('orbit')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @($Reader, '--spec', $Spec, '--run', '@@ROUND@@')
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-logcheck-packtie_iraq.json" -DryRun:$DryRun
exit $rc
