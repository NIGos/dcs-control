#Requires -Version 7
# fly-r12-arc.ps1 (2026-12-24, written before any flight of it): GO or NO-GO for the turn ("arc") prediction of [D3D] EmptyItemSkipFlight, commit e408b92a. One DCS start from the main menu, about 15.5 min.
# Rounds 20261223-1815 and -1827, a circle at 2,400 m, 250 m/s, 6 deg/s, 30 real fps: the straight way left nothing out and cost 0.2 to 0.4 ms. Offline with the arc: about 2,300 items a frame in every frame.
# NO KEY SWITCHES THE ARC ALONE OFF (eiway::WayAhead has it always on; EmptyItemSkipAhead only shortens it). So the lever with the arc is compared with DCS's own calls by the engine's split
# ([RtMeasure] EmptyItemSkipSplit: 32 frames with, 32 without), which holds under a frame cap. What the arc adds to the straight way is read against the two rounds above, and does not decide.
#   settle 55, parked 45   F-4E in heavy Germany, the same place on the ramp as in the two rounds; the scene and state of round 20261223-0427 (parked 1.18 ms), limited by the render thread (55 fps)
#   GATE 1                 before 'parked' (2 min behind FLY at most): lever on, a list made, and the list's line names a turn, else the package lacks the arc
#   turn30   45 + 150 s    the circle at 30 real fps. Frame generation runs here at a fixed 3X (90 / 3), as in the two rounds: it is the only way to hold 30 and let go of it in one start, and it is the
#                          same on both sides of the split. GATE 2 behind the 45 s: a list for 4 to 8 deg/s and 200 items or more left out, else the flight ends (about 5 min behind the rig's start)
#   free     10 + 90 s     the same circle with frame generation paused (native_frame_gen, live, flown in 1827): no cap, 50 to 60 fps
#   without  6 + 60, 10 + 60 s   EmptyItemSkip=0, one whole circle free and one at 30 fps: slow 2 s windows and frame time against the stretches with it, paired by place on the circle
#   low      65 + 35 + 60 s   mission change through the main menu (flown in 1827) to the F-16C in low, fast, straight flight: the scene of round 20261223-0230 (0.25 ms), 90 fps, frame generation paused.
#                          Last on purpose: if the change fails, everything before it stands
# Seconds: the split's 15 s averages scatter by sd 0.18 to 0.23 ms in this scene at 55 fps (0427), so about 0.15 in 30 s, and about 0.19 at 30 fps with its fewer frames. One-sided 95 %:
#   turn30, 5 averages: more than 0.18 ms is proven; the forecast is 0.30 to 0.39 with this scene's 2,400 items, and -0.09 to 0.00 where only 1,100 are left out (that would stay OPEN or be a NO-GO)
#   free, 3 averages: more than 0.25 ms; forecast between 0.35 and 0.63
#   NOT RESOLVED, and no flight of this length can: the arc's own gain over the straight way at 90 fps (0.06 to 0.10 ms), which has no key and would need two packages
# RULES, written before any flight, in full in readout_arc.py:
#   GO     lower one-sided 95 % bound of the net gain above 0 in both turns (watch, Apply hook and checks taken off), every compare exact, no more slow 2 s windows with it than without (Fisher p < 0.05 or
#          more than 10 points) and frame time not proven worse, parked and low not proven worse than in 0427 and 0230
#   NO-GO  a compare that differed or KILLED; or a turn in which the lever engaged and the upper bound is at or below 0
#   OPEN   else; INVALID when it did not engage at 30 fps
# CHANGED 2026-12-24 after round 20261224-0521, no rule: census_germany_low presses F2 itself at 80 s of mission time, the rig asked for the cockpit before that and ended the start (low leg NO DATA). The rig
#          (run-scenario-fgdiag.ps1) now reads the new mission's own view keys and waits: about 65 s more, so 28 s to settle instead of 35 (that mission wakes another group at 180 s), and 17 min allowed.
# -Free    item 'arcfree' (part arcfree of night-1223.ps1), added 2026-12-24 before any flight of it: the turn without a cap alone, lever off and on over the same whole circles, four pairs. Why: 0521 had one
#          stretch each way (no repeat), with the engine's split on (half the saving, the whole watch and checks), beside a drift as large as the effect, and the card was the limit in 22 of 76 windows.
#   settle 20              cockpit on the ramp, lever off: what it records on the ramp is not used in the air (0521: it kept the turn at 30 fps from engaging)
#   circle 10, lap 1 off   60 s = one circle
#   lever on, 45 + 30 s    a lever switched on compares its first list in four rounds: about 30 s until it is at work. The last 30 s with the split: the inner accounting. GATE: at work in the turn, processor limits
#   laps 2 3 on, 4 5 off, 6 7 on, 8 off   60 s each, split off; 6 s behind a switch to off, 45 s behind one to on. Pairs 1-2, 4-3, 5-6, 8-7: a steady drift cancels
#   Frame generation Off; focus_multiplier 0.8 instead of the pilot's 1.2 on both sides, so that the render thread limits: what a flight limited by the card would gain is less, and is not measured
#   About 15 min from start to end, 8 of them in paired circles. The rules: readout_arc.py, 'FREE'
#   pwsh -NoProfile -File fly-r12-arc.ps1 -Trial <package> -Commit <sha prefix> [-Free] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$Free, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$MenuStart = $true   # read by fly-r12-lib.ps1 New-Scenario; the mission change needs it
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = $(if ($Free) { 'arcfree' } else { 'arc' }); $Reader = 'readout_arc.py'; $Looks = $(if ($Free) { 1 } else { 2 }); $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Ext = Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua'; $Low = Join-Path $Missions 'census_germany_low.miz'
$Dist = 2400; $El = 3; $Mps = 250; $Rate = [Math]::Round($Mps / ($Dist * [Math]::Cos($El * [Math]::PI / 180)) * 180 / [Math]::PI, 4)   # close080's circle
function Fg([string]$Native) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ native_frame_gen = $Native } } }   # 0: 3X, 30 real fps; 1: paused, no cap
function Lever([string]$V) { KeyStep 'D3D' @{ EmptyItemSkip = $V } }
$look = { Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" } }
$st = @(Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }) + @(Mark 'arc settle' 55) + @(& $look) + @(Mark 'arc parked on' 45)
$st += @(Fg '0') + @(Step 'orbit' @{ cmd = [ordered]@{ view = 'free'; mode = 'setpos'; az0 = 0; rate = $Rate; el = $El; dist = $Dist }; label = 'circle' }) + @(Mark 'arc warm' 45) + @(& $look) + @(Mark 'arc turn30 on' 150)
$st += @(Fg '1') + @(Mark 'arc warm' 10) + @(Mark 'arc free on' 90) + @(Lever '0') + @(Mark 'arc warm' 6) + @(Mark 'arc free off' 60)
$st += @(Fg '0') + @(Mark 'arc warm' 10) + @(Mark 'arc turn30 off' 60) + @(Step 'mark' @{ label = 'mission change' }) + @(Fg '1') + @(Lever '1')
$st += @(Step 'restart' @{ label = 'low'; mission = $Low; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }) + @(Mark 'arc warm' 28) + @(Mark 'arc low on' 60) + @(Mark 'end' 3)
if ($Free) {
  $st = @(Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }) + @(Mark 'arcfree settle' 20)
  $st += @(Step 'orbit' @{ cmd = [ordered]@{ view = 'free'; mode = 'setpos'; az0 = 0; rate = $Rate; el = $El; dist = $Dist }; label = 'circle' }) + @(Mark 'arcfree warm' 10) + @(Mark 'arcfree 1 off' 60)
  $st += @(KeyStep 'RtMeasure' @{ EmptyItemSkipSplit = '1' }) + @(Lever '1') + @(Mark 'arcfree warm' 45) + @(Mark 'arcfree split on' 30) + @(& $look) + @(KeyStep 'RtMeasure' @{ EmptyItemSkipSplit = '0' }) + @(Mark 'arcfree warm' 4)
  $st += @(Mark 'arcfree 2 on' 60) + @(Mark 'arcfree 3 on' 60) + @(Lever '0') + @(Mark 'arcfree warm' 6) + @(Mark 'arcfree 4 off' 60) + @(Mark 'arcfree 5 off' 60)
  $st += @(Lever '1') + @(Mark 'arcfree warm' 45) + @(Mark 'arcfree 6 on' 60) + @(Mark 'arcfree 7 on' 60) + @(Lever '0') + @(Mark 'arcfree warm' 6) + @(Mark 'arcfree 8 off' 60) + @(Mark 'end' 3)
}
$prof = @{ frameGen = 'Nvidia'; frameGenFactor = 3; frameGenAdaptiveCadence = $false; frameGenFoveated = $true; fpsLimit = 'RuntimeHeadroom'; neuralRendering = $false; foveatedDlss = $false; colorMode = 'Off' }
if ($Free) { $prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false; colorMode = 'Off' } }
foreach ($k in 'engineCpuOptInflate', 'engineCpuOptTerrain', 'engineCpuOptGroundRoutes', 'engineCpuOptLowPowerPacer', 'cpuBoost', 'gazeDof', 'gVision', 'binauralAudio', 'depthBoost', 'farDepth', 'peripheryStability', 'dlssImprovements') { $prof[$k] = $false }
$arm = New-Arm $(if ($Free) { 'turn' } else { 'arc' }) $Heavy $st $prof 30
$own = $(if ($Free) { @{ quadviews = [pscustomobject]@{ focus_multiplier = '0.8' } } } else { @{ ofxr = [pscustomobject]@{ native_frame_gen = '1' } } })
foreach ($x in (@{ simHead = 'mode=fixed;x=0;y=0'; simHeadBase = 'origin' } + $own).GetEnumerator()) { $arm | Add-Member -NotePropertyName $x.Key -NotePropertyValue $x.Value -Force }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Water = [ordered]@{ SkipHiddenWater = '3' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10' }; Texture = [ordered]@{ StreamDedupe = '1' }
  D3D = [ordered]@{ EmptyItemSkip = '1'; EmptyItemSkipView = '1'; EmptyItemSkipFlight = '1'; EmptyItemSkipVert = '0'; EmptyItemSkipCascade = '0'; EmptyItemSkipLean = '0'; EmptyItemSkipLogSec = '5'; SmallExactLogSec = '2'; ComputeCull = '0' }
  RtMeasure = [ordered]@{ EmptyItemSkipSplit = '1'; EmptyItemSkipVertSplit = '0'; EmptyItemSkipCascadeSplit = '0'; EmptyItemSkipLeanSplit = '0' }
  Suite = [ordered]@{ HoldPose = '1' }; Governor = [ordered]@{ Enabled = '0' }; Diag = [ordered]@{ VertItems = '0'; TerrainItems = '0'; TerrainItemsScope = '0' } }
if ($Free) { $pre.D3D.EmptyItemSkip = '0'; $pre.RtMeasure.EmptyItemSkipSplit = '0' }
$s = New-Scenario $Item 'Does EmptyItemSkipFlight leave items out in a lasting turn of 6 deg/s, at 30 real fps and without a cap, and what is it worth in render thread, by the engine''s own pairs of 32 frames (readout_arc.py).' `
  'The arc alone against the straight way; other rates of turn, speeds and maps; an aircraft that flies itself in the turn (the camera moves); how it looks beyond the lever''s own bit-for-bit checks; worker threads.' @($arm) $pre `
  @('1 DCS start from the main menu, 1 mission change through it', 'keys rewritten live in the developer ini and in the flown copy of ofxr_bridge.ini', 'DLSS 5 off, frame generation 3X or paused') 'normal'
if ($Free) {
  $s.measures = 'Is a frame shorter with EmptyItemSkipFlight in a lasting turn of 6 deg/s without a cap: frame time and render thread over four pairs of whole circles, lever off and on (readout_arc.py, FREE).'
  $s.cannotJudge = 'A flight limited by the card; 30 fps with frame generation; other rates of turn, speeds and maps; an aircraft that flies itself in the turn; worker threads.'
  $s.sideEffects = @('1 DCS start from the main menu', 'keys rewritten live in the developer ini', 'focus views smaller in the flown copy of Quad Views'' settings', 'DLSS 5 off, frame generation off')
}
foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('empty items lever: on, move=%.0f m flight=%d ahead=', 'split frames=%llu', 'check cost list=')
$hay = $(if (Test-Path -LiteralPath $t.Payload) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)) } else { '' })
foreach ($x in 'turn=%.1f deg/s', 'the camera has left the way of list', 'lists one after another held for no call') { Row "the package has the arc: '$x'" $(if ($hay.Contains($x, [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) 'only e408b92a and later write it' }
& git -C $Main merge-base --is-ancestor e408b92a $Commit 2>$null; Row 'the package''s commit holds e408b92a' $(if ($LASTEXITCODE) { 'FAIL' } else { 'OK' }) $Commit
foreach ($k in 'EmptyItemSkipFlight', 'EmptyItemSkipSplit') { Row "the package knows $k" $(if ($hay.Contains((@($k.ToCharArray()) -join "`0") + "`0", [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) '' }
if (-not $Free) {
$w = (@('native_frame_gen'.ToCharArray()) -join "`0") + "`0"; $fgd = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter 'XR_APILAYER_XRFrameBridge*.dll' -ErrorAction SilentlyContinue)
Row 'frame generation can be paused live (native_frame_gen)' $(if (@($fgd | Where-Object { $b = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)); $b.Contains($w, [StringComparison]::Ordinal) -or $b.Contains('native_frame_gen', [StringComparison]::Ordinal) }).Count) { 'OK' } else { 'FAIL' }) "$($fgd.Count) DLL(s)"
}
$rig = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
Row 'the rig can move the camera' $(if ((Test-Path -LiteralPath $Ext) -and (Select-String -LiteralPath $Ext -SimpleMatch "st.mode == 'setpos'" -Quiet)) { 'OK' } else { 'FAIL' }) $Ext
if (-not $Free) { Row 'the rig can change the mission' $(if ((Select-String -LiteralPath $rig -SimpleMatch 'Send-MenuNext' -Quiet) -and (Select-String -LiteralPath (Join-Path $FgDiag 'tools\menu_start\Options\optionsDb.lua') -SimpleMatch "'.next'" -Quiet)) { 'OK' } else { 'FAIL' }) 'Send-MenuNext' }
Row 'the turn is one the arc is for' $(if ([Math]::Abs($Rate) -gt 4 -and [Math]::Abs($Rate) -lt 8) { 'OK' } else { 'FAIL' }) "$Rate deg/s, $Dist m, $Mps m/s, $([Math]::Round($Dist * [Math]::Sin($El * [Math]::PI / 180))) m up"
# The plan followed step by step: each mark that counts in its own state of lever, split, frame generation and camera, and every one of them flown once.
$k = @{ lever = $pre.D3D.EmptyItemSkip; split = $pre.RtMeasure.EmptyItemSkipSplit; flight = $pre.D3D.EmptyItemSkipFlight; native = $(if ($Free) { 'off' } else { $arm.ofxr.native_frame_gen }); cam = ''; leg = 1 }; $bad = @(); $seen = @()
$want = @{ parked = @{ native = '1'; cam = 'cockpit'; leg = 1 }; turn30 = @{ native = '0'; cam = 'circle'; leg = 1 }; free = @{ native = '1'; cam = 'circle'; leg = 1 }; low = @{ native = '1'; cam = 'cockpit'; leg = 2 } }
if ($Free) { $want = @{}; foreach ($n in @('split') + 1..8) { $want["$n"] = @{ native = 'off'; cam = 'circle'; leg = 1 } } }
foreach ($x in $st) {
  if ($x.do -eq 'engineini') { foreach ($p in $x.set.Keys) { $n = @{ EmptyItemSkip = 'lever'; EmptyItemSkipSplit = 'split'; EmptyItemSkipFlight = 'flight' }[$p]; if ($n) { $k[$n] = $x.set[$p] } } }
  if ($x.do -eq 'copyini') { $k.native = $x.set.native_frame_gen }
  if ($x.do -eq 'orbit') { $k.cam = $(if ($x.cmd.mode -eq 'setpos') { 'circle' } else { $x.cmd.view }) }
  if ($x.do -eq 'restart') { $k.leg++; $k.cam = $x.view }
  if ($x.do -eq 'mark' -and $x.label -match '^arc(?:free)? (\w+) (on|off)$') {
    $seen += "$($Matches[1]) $($Matches[2])"; $q = $want[$Matches[1]]; $q.lever = $(if ($Matches[2] -eq 'on') { '1' } else { '0' }); $q.split = $(if ($Free -and $Matches[1] -ne 'split') { '0' } else { '1' }); $q.flight = '1'
    foreach ($n in $q.Keys) { if ([string]$k[$n] -ne [string]$q[$n]) { $bad += "$($x.label): $n is $($k[$n]), want $($q[$n])" } }
  }
}
$all = 'parked on', 'turn30 on', 'free on', 'free off', 'turn30 off', 'low on'; if ($Free) { $all = '1 off', 'split on', '2 on', '3 on', '4 off', '5 off', '6 on', '7 on', '8 off' }; if (Compare-Object $all $seen -SyncWindow 0) { $bad += "marks: $($seen -join ', ')" }
Row 'plan: every mark in its key state' $(if ($bad.Count) { 'FAIL' } else { 'OK' }) $(if ($bad.Count) { $bad -join '; ' } else { "$($seen.Count) marks" })
Test-Tools $(if ($Free) { @{ 'mission' = $Heavy } } else { @{ 'mission' = $Heavy; 'second mission' = $Low } }) @($Reader, 'readout_cascskip.py', 'early_generic.py') $(if ($Free) { @('engineini', 'orbit', 'simhead') } else { @('engineini', 'orbit', 'copyini', 'restart', 'simhead') })
$self = & py -3 -I -X utf8 (Join-Path $Live $Reader) --selftest 2>&1 | Out-String; Row 'reader self-test' $(if ($LASTEXITCODE) { 'FAIL' } else { 'OK' }) (($self.Trim() -split "`n")[-1]).Trim()
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
# as fly-r12-close080.ps1 measured it: 117 s to FLY by the menu, 15 to the first step, 65 for the mission change and 65 more until census_germany_low's own F2 is over, 15 behind the last step, 80 from DCS's close to the profile put back; about 1 s a step
$sec = 117 + 15 + [int](@($st | Where-Object do -eq 'wait') | Measure-Object seconds -Sum).Sum + $(if ($Free) { 0 } else { 65 + 65 }) + 15 + 80 + @($st | Where-Object do -notin 'mark', 'wait').Count
$min = [Math]::Round($sec / 60, 1); $j = Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json; $j.items[0].minutes = $min; $j.expectedMinutes = [Math]::Ceiling($min); [IO.File]::WriteAllText($pl, ($j | ConvertTo-Json -Depth 6), $Utf8)
Row 'length from start to end' $(if ($min -le 17) { 'OK' } else { 'FAIL' }) "about $min min"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@', '--item', $Item) "readout-$Item.json" -DryRun:$DryRun)
