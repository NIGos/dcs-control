#Requires -Version 7
# fly-r12-rtcore.ps1 (2026-12-22, branch B): who shares the render thread's core, and what does it cost? One start, heavy Germany parked in the cockpit, FG off, governor off.
#   Three arms in blocks of 30 s, five rounds, rotated:
#     off    [Threads] WorkerPlacement 2 (shipped), no guard
#     place  WorkerPlacement 1: our own workers off that core too
#     guard  WorkerPlacement 2, and rt_guard.exe holds the free half of that core (asleep in MWAITX)
#   Every block writes the key, also when it does not change, so all three carry the same reload. 5 s are dropped at each start of a block.
#   Then, outside the timing, a 15 s counter capture (etwcap rtmiss) in off and in guard; -PlaceCapture adds one in place.
#   Main reading: the render thread's cycles a frame, as time (rt_us/f). read_rtcore.py says GO / DEAD / OPEN / INVALID; read-pmc.ps1 reads the captures.
# 2026-12-23, copy of artifacts\research-2026-12-22\B\flight for the night (that file is unchanged): what a user of 0.8 has instead of the rig's old start keys (as "defaults": "shipped" of
# fly-r12-levers.ps1), the package's own payload, started from the menu with -MenuStart, and riders behind the last block, where nothing is timed any more:
#   -Tail a   120 s of [TerrainHold] WithSkip=1 (A1, 'one walk:' lines), then 130 s of [Log] CostTiming=1 (H3: requests the texture dedupe lets through)
#   -Tail b   30 s of CPU samples (H1: locks left on the uploads). The counters of C and F1 have a start of their own (fly-r12-f1.ps1): they cost frames
#   -Tail c   no rider: 15 more blocks
# -With <round;round>: the earlier starts are read together with this one. -Inflate: fast decompression on in this start (H4, load time only).
# FIRST the bench on the idle PC: guard\run-bench.ps1. Over x1.05: fly with -NoGuard (off / place only).
# Needs the payload of research/r1222-B ([Threads] PlaceKeepIdeal: mode 2 after mode 1 is again what ships).
#   pwsh -NoProfile -File fly-r12-rtcore.ps1 -Trial <package> -Commit <sha prefix> [-Payload <dll>] [-NoGuard] [-PlaceCapture] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [string]$Payload = '', [ValidateSet('', 'a', 'b', 'c')][string]$Tail = '', [string]$With = '', [switch]$MenuStart, [switch]$Inflate,
  [switch]$NoGuard, [switch]$RiderOnly, [switch]$PlaceCapture, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$Here = 'E:\Storage\Code Projects\DCSControl\artifacts\research-2026-12-22\B\flight'
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; if (-not $Payload) { $Payload = Join-Path $Trial 'files\components\dcsqvcull\DcsQvCullPayload.dll' }
$Item = "rtcore$Tail"; $Reader = Join-Path $Here 'read_rtcore.py'; $Side = Join-Path (Split-Path $Here) 'guard\guard-side.ps1'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })

$Rounds = @(@('off', 'place', 'guard'), @('place', 'guard', 'off'), @('guard', 'off', 'place'), @('guard', 'place', 'off'), @('off', 'guard', 'place'))
if ($NoGuard) { $Rounds = @(@('off', 'place'), @('place', 'off'), @('off', 'place'), @('place', 'off'), @('off', 'place'), @('place', 'off')) }
# -RiderOnly (2026-12-23): B1 is judged (round 0824, guard and place NO-GO); one off / place pair, no counter capture, then the tail.
if ($RiderOnly) { $NoGuard = $true; $Rounds = , @('off', 'place') }
function Place([string]$Arm) { KeyStep 'Threads' @{ WorkerPlacement = $(if ($Arm -eq 'place') { '1' } else { '2' }) } }
function Capture([string]$Arm) {
  @(Place $Arm) + @(Mark "warm $Arm" 6) + @(Step 'mark' @{ label = "pmc $Arm" }) +
  @(Step 'sidescript' @{ script = '@@REPO@@\tools\etw\etwcap.ps1'; name = "etw-$Arm"; seconds = 15; args = [ordered]@{ Profile = 'rtmiss'; Export = 'later' } }) + @(Step 'wait' @{ seconds = 36 })
}
$st = @(Lead) + @(Mark 'settle' 5)
if (-not $NoGuard) { $st += Step 'sidescript' @{ script = $Side; name = 'guard'; seconds = 1500; args = [ordered]@{ Process = 'DCS.exe' } } }
$st += @(Mark 'warm' 75)
$n = 0; $r = 0
foreach ($round in $Rounds) {
  $r++
  foreach ($a in $round) { $n++; $st += @(Place $a) + @(Mark "rc $n $a" 30) }
  if ($r -eq 1) { $st += @(Step 'mark' @{ label = 'gate' }) + @(Step 'watchdog' @{ item = $Item; reader = $Reader }) + @(Mark 'gate over' 5) }   # after one round: did either lever act at all?
}
if (-not $RiderOnly) { $st += Capture 'off' }
if (-not $NoGuard) { $st += Capture 'guard' }
if (-not $RiderOnly -and ($PlaceCapture -or $NoGuard)) { $st += Capture 'place' }
$st += @(Place 'off') + @(Mark 'rc done' 5)
if ($Tail -eq 'a') {
  $st += @(KeyStep 'TerrainHold' @{ WithSkip = '1' }) + @(Mark 'one walk' 120) + @(KeyStep 'TerrainHold' @{ WithSkip = '0' }) + @(Mark 'one walk over' 3)
  $st += @(KeyStep 'Log' @{ CostTiming = '1' }) + @(Mark 'dedupe count' 130) + @(KeyStep 'Log' @{ CostTiming = '0' }) + @(Mark 'end' 3)   # its line comes every 60 s: the second one holds only counted time
}
if ($Tail -eq 'b') {
  $st += @(Mark 'trace warm' 10) + @(Step 'mark' @{ label = 'cpu trace' })
  $st += @(Step 'sidescript' @{ script = '@@REPO@@\tools\etw\etwcap.ps1'; name = 'etw-cpu'; seconds = 30; args = [ordered]@{ Profile = 'mainstacks'; Export = 'later' } }) + @(Step 'wait' @{ seconds = 48 }) + @(Mark 'end' 3)
}

$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false; colorMode = 'Off'; engineCpuOptInflate = [bool]$Inflate }
foreach ($k in 'engineCpuOptTerrain', 'engineCpuOptGroundRoutes', 'engineCpuOptLowPowerPacer', 'cpuBoost', 'gazeDof', 'gVision', 'binauralAudio', 'depthBoost', 'farDepth', 'peripheryStability', 'dlssImprovements') { $prof[$k] = $false }
$armObj = New-Arm 'rc' $Heavy $st $prof 60
$armObj | Add-Member -NotePropertyName simHead -NotePropertyValue 'mode=fixed;x=0;y=0' -Force
$armObj | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
# The app's own engine ini, as a user of 0.8 gets it; on top only log intervals, the still pose, the governor off and the placement's own keys. ComputeCull 0: the terrain censuses of the tails
# may not share a start with it, and it acts only while the GPU limits.
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Water = [ordered]@{ SkipHiddenWater = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; CostTiming = '0' }
  Threads = [ordered]@{ WorkerPlacement = '2'; PlaceRecheckMode = '1'; PlaceKeepIdeal = '1'; Census = '0' }; D3D = [ordered]@{ EmptyItemSkip = '1'; EmptyItemSkipLogSec = '10'; SmallExactLogSec = '2'; ComputeCull = '0' }
  Suite = [ordered]@{ HoldPose = '1' }; Governor = [ordered]@{ Enabled = '0' }; TerrainHold = [ordered]@{ On = '0'; WithSkip = '0' }; Diag = [ordered]@{ TerrainItems = '0'; TerrainItemsScope = '0'; TerrainItemsMerge = '0'; TerrainItemsFar = '0'; TerrainItemsFarShots = '0' } }
$s = New-Scenario $Item 'Render-thread cycles a frame in three arms: shipped, our own workers off its core, the core''s free half held by a sleeping thread (read_rtcore.py).' `
  'Frame generation and DLSS 5; other scenes; other CPUs; a gain where the GPU is the limit.' @($armObj) $pre @('1 DCS start', '[Threads] WorkerPlacement rewritten live in the developer ini', 'FG off, DLSS 5 off', 'an own helper thread on the render thread''s core in a third of the blocks', 'two or three 15 s ETW counter captures at the end (elevated)') 'normal'
foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit, payload $Payload)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$bytes = $(if (Test-Path -LiteralPath $Payload) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($Payload)) } else { '' })
foreach ($x in 'ideal processors put back', 'small exact2: ', 'empty items lever: on, move=', 'one walk:') { Row "payload holds '$x'" $(if ($bytes.Contains($x, [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) $Payload }
Test-Tools @{ 'heavy mission' = $Heavy; 'read_rtcore.py' = $Reader; 'guard-side.ps1' = $Side; 'rt_guard.exe' = (Join-Path (Split-Path $Side) 'rt_guard.exe') } @('early_generic.py') @('engineini', 'sidescript')
$etw = Join-Path $R12Repo 'tools\etw\etwcap.ps1'
Row 'counter captures' $(if (Test-Path -LiteralPath $etw) { 'OK' } else { 'FAIL' }) $etw
$br = Join-Path (Split-Path $Side) 'bench-result.txt'; $bl = $(if (Test-Path -LiteralPath $br) { [string](Get-Content -LiteralPath $br -Tail 1) } else { '' })
$go = $NoGuard -or $bl -match '^BOTH RUNS: (FLIES|BETWEEN)'
# 2026-12-23: a bench that did not measure (refused, invalid, not run) orders nothing (NIGHT-PLAN.md): the flight counts the guard's cost itself. Only a measured loss stops.
Row 'guard bench' $(if ($go) { 'OK' } elseif (-not $bl -or $bl -match 'REFUSED|INVALID') { 'WARN' } else { $soft }) $(if ($NoGuard) { '-NoGuard: not needed' } elseif ($bl) { $bl } else { 'not run yet: guard\run-bench.ps1 on the idle PC' })
# The plan followed step by step: every block and capture in its own key state, the arms equally often, mode 2 at the end.
$wp = '2'; $bad = @(); $cnt = @{}; $wrote = $false
foreach ($x in $armObj.schedule) {
  if ($x.do -eq 'mark' -and $x.label -eq 'rc done') { break }   # the riders behind it write their own keys
  if ($x.do -eq 'engineini') { if ($x.section -ne 'Threads') { $bad += "writes $($x.section)" }; $wp = $x.set.WorkerPlacement; $wrote = $true }
  if ($x.do -eq 'mark' -and $x.label -match '^(?:rc \d+|pmc) (off|place|guard)$') {
    $a = $Matches[1]; if ($wp -ne $(if ($a -eq 'place') { '1' } else { '2' })) { $bad += "$($x.label): WorkerPlacement $wp" }
    if ($x.label -like 'rc *') { $cnt[$a]++; if (-not $wrote) { $bad += "$($x.label): key not written" }; $wrote = $false }
  }
}
if (@($cnt.Values | Sort-Object -Unique).Count -ne 1) { $bad += 'arms not equally often' }
if ($wp -ne '2') { $bad += "WorkerPlacement $wp at the end" }
Row 'plan: each block in its state' $(if ($bad.Count) { 'FAIL' } else { 'OK' }) $(if ($bad.Count) { $bad -join '; ' } else { "$n blocks: $(($Rounds | ForEach-Object { $_ -join '/' }) -join ', ')" })
$pl = Write-Filled $Item $s $Out $Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out (@($Reader, '--run', '@@ROUND@@') + $(foreach ($w in @($With -split ';' | Where-Object { $_ })) { '--with'; $w })) "readout-$Item.json" -DryRun:$DryRun)
