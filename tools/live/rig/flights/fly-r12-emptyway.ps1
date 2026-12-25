#Requires -Version 7
# fly-r12-emptyway.ps1 (2026-12-24, written before any flight of it): [D3D] EmptyItemSkip in flight mode: does it gain in straight flight, and does it change over to its rest in a lasting turn and back.
# One DCS start from the main menu, item 'ewflight', no frame generation, no DLSS 5, no cap, focus_multiplier 0.8 so that the render thread limits (as arcfree: 61 to 71 fps in this scene, 20261224-1237).
# CHANGED 2026-12-24 before any flight: one start for three (the pilot: too long); the turn's own flight is out, one course for two (head of the reader).
#   straight  The rig's camera flies the same 16 km line past the parked F-4E in heavy Germany, 250 m/s, 1,200 m beside it, 150 m over the highest ground of the line, looking at the aircraft (the scene of the circle; the
#             low F-16 mission of 20261223-0230 stands at the headset's 90 fps, where no frame can get shorter). Passes of 65 s: warm, 1 off, 40 s warm on, split on, 2 3 on, 4 5 off, 40 s warm on, split on, 6 7 on, 8 off;
#             order 0 1 1 0 0 1 1 0. GATE 1 behind pass 1: no cap, the render thread limits. GATE 2 behind the first split pass: at work
#   change    behind it, the lever on: straight 70 s, a turn of 60 s, straight 60, 7 s the other way, straight 20. By the log
# Not in it: parked. No check runs there (0 in 130 s of round 20261223-0427, 0 in 368 s of 20261224-1210), so its split has nothing hidden, and round 20261221-1400 saw it in the interval too (19.07 -> 18.22 ms).
# Not the engine of 0.8.1 itself: straight flight is made as there, but the last vertex buffer of a call stays DCS's (9715d43a, 12 to 18 ns an item left out). A gain here is one of 0.8.1 as well.
# RULES, fixed before any flight: the head of readout_emptyway.py.
#   pwsh -NoProfile -File fly-r12-emptyway.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$MenuStart = $true
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = 'ewflight'; $Reader = 'readout_emptyway.py'; $Looks = 2; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Ext = Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua'
$Mps = 250
function Lever([string]$V) { KeyStep 'D3D' @{ EmptyItemSkip = $V } }
function Split([string]$V) { KeyStep 'RtMeasure' @{ EmptyItemSkipSplit = $V } }
$look = { Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" } }
$script:n = 0
# A course from its start: F11 with the first one only
function Fly([string]$Segs, [int]$Lead, [int]$Off, [string]$Own) { $v = $(if ($script:n++) { 'none' } else { 'free' }); Step 'orbit' @{ cmd = [ordered]@{ view = $v; mode = 'path'; segs = $Segs; speed = $Mps; off = $Off; lead = $Lead; clear = 150; own = $Own }; label = "course $script:n" } }
function Pass([string]$L, [int]$Sec = 65) { @(Fly '65:0' 42 1200 '1') + @(Mark "ews $L" $Sec) }   # counted from 20 s on: 5.5 km before the aircraft to 5.75 km behind it
$st = @(Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }) + @(Mark 'ews settle' 20) + @(Pass 'warm') + @(Pass '1 off') + @(& $look)
$st += @(Lever '1') + @(Pass 'warm' 40) + @(Split '1') + @(Pass 'split on') + @(& $look) + @(Split '0') + @(Pass '2 on') + @(Pass '3 on') + @(Lever '0') + @(Pass '4 off') + @(Pass '5 off')
$st += @(Lever '1') + @(Pass 'warm' 40) + @(Split '1') + @(Pass 'split on') + @(Split '0') + @(Pass '6 on') + @(Pass '7 on') + @(Lever '0') + @(Pass '8 off')
$st += @(Lever '1') + @(Fly '70:0,60:6,60:0,7:-6,20:0' 45 2400 '0') + @(Mark 'ewc path 1 on' 217) + @(Mark 'end' 3)
$all = '1 off', 'split on', '2 on', '3 on', '4 off', '5 off', 'split on', '6 on', '7 on', '8 off', 'path 1 on'
$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false; colorMode = 'Off' }
foreach ($k in 'engineCpuOptInflate', 'engineCpuOptTerrain', 'engineCpuOptGroundRoutes', 'engineCpuOptLowPowerPacer', 'cpuBoost', 'gazeDof', 'gVision', 'binauralAudio', 'depthBoost', 'farDepth', 'peripheryStability', 'dlssImprovements') { $prof[$k] = $false }
$arm = New-Arm 'way' $Heavy $st $prof 30
foreach ($x in (@{ simHead = 'mode=fixed;x=0;y=0'; simHeadBase = 'origin'; quadviews = [pscustomobject]@{ focus_multiplier = '0.8' } }).GetEnumerator()) { $arm | Add-Member -NotePropertyName $x.Key -NotePropertyValue $x.Value -Force }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Water = [ordered]@{ SkipHiddenWater = '3' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10' }; Texture = [ordered]@{ StreamDedupe = '1' }
  D3D = [ordered]@{ EmptyItemSkip = '0'; EmptyItemSkipView = '1'; EmptyItemSkipFlight = '1'; EmptyItemSkipAhead = '15'; EmptyItemSkipVert = '0'; EmptyItemSkipCascade = '0'; EmptyItemSkipLean = '0'; EmptyItemSkipLogSec = '5'; SmallExactLogSec = '2'; ComputeCull = '0' }
  RtMeasure = [ordered]@{ EmptyItemSkipSplit = '0'; EmptyItemSkipVertSplit = '0'; EmptyItemSkipCascadeSplit = '0'; EmptyItemSkipLeanSplit = '0' }
  Suite = [ordered]@{ HoldPose = '1' }; Governor = [ordered]@{ Enabled = '0' }; Diag = [ordered]@{ VertItems = '0'; TerrainItems = '0'; TerrainItemsScope = '0' } }
$what = 'Is a frame shorter with EmptyItemSkip in straight flight at 250 m/s without a cap: frame time over four pairs of passes, and by its parts (the engine''s split, less what a running check costs in frame time). Then: does the lever rest in a turn of 60 s, not in one of 7 s, and is it back at work on the straight behind it.'
$s = New-Scenario $Item "$what (readout_emptyway.py)" 'A flight limited by the card or the headset; other speeds, heights and maps; an aircraft that flies itself (the camera moves); how it looks beyond the lever''s own bit-for-bit checks; which part of a check costs what.' @($arm) $pre `
  @('1 DCS start from the main menu', 'keys rewritten live in the developer ini', 'focus views smaller in the flown copy of Quad Views'' settings', 'DLSS 5 off, frame generation off') 'normal'
foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('empty items lever: on, move=%.0f m flight=%d ahead=', 'split frames=%llu', 'check cost list=')
$hay = $(if (Test-Path -LiteralPath $t.Payload) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)) } else { '' })
foreach ($x in 'quiet: in a lasting turn (', 'every hook out, DCS''s own calls', 'straight again', 'at rest in a turn') { Row "the package rests in a turn: '$x'" $(if ($hay.Contains($x, [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) 'only fix/empty-items-turn writes it' }
& git -C $Main merge-base --is-ancestor 256b1235 $Commit 2>$null; Row 'the package''s commit holds 256b1235' $(if ($LASTEXITCODE) { 'FAIL' } else { 'OK' }) $Commit
foreach ($k in 'EmptyItemSkipFlight', 'EmptyItemSkipSplit', 'EmptyItemSkipAhead') { Row "the package knows $k" $(if ($hay.Contains((@($k.ToCharArray()) -join "`0") + "`0", [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) '' }
Row 'the rig can fly a course' $(if ((Test-Path -LiteralPath $Ext) -and (Select-String -LiteralPath $Ext -SimpleMatch "st.mode == 'path'" -Quiet)) { 'OK' } else { 'FAIL' }) $Ext
$lt = & py -3 -X utf8 (Join-Path (Split-Path $Ext) 'test_rig_orbit_path.py') 2>&1 | Out-String; Row 'the course, offline (test_rig_orbit_path.py)' $(if ($LASTEXITCODE -or $lt -match 'FAIL') { 'FAIL' } else { 'OK' }) "$(([regex]::Matches($lt, 'PASS')).Count) checks"
# The plan followed step by step: each mark that counts in its own state of lever, split and camera, in the order the reader takes for granted.
$k = @{ lever = $pre.D3D.EmptyItemSkip; split = $pre.RtMeasure.EmptyItemSkipSplit; cam = '' }; $bad = @(); $seen = @(); $fresh = $false
foreach ($x in $st) {
  if ($x.do -eq 'engineini') { foreach ($p in $x.set.Keys) { $n = @{ EmptyItemSkip = 'lever'; EmptyItemSkipSplit = 'split' }[$p]; if ($n) { $k[$n] = $x.set[$p] } } }
  if ($x.do -eq 'orbit') { $k.cam = $(if ($x.cmd.mode -eq 'off') { $x.cmd.view } else { $x.cmd.mode }); $fresh = $true }
  if ($x.do -eq 'mark' -and $x.label -match '^ew[sc] (.+) (on|off)$') {
    $seen += "$($Matches[1]) $($Matches[2])"
    if ($k.lever -ne $(if ($Matches[2] -eq 'on') { '1' } else { '0' })) { $bad += "$($x.label): the lever is $($k.lever)" }
    if ($k.split -ne $(if ($Matches[1] -eq 'split') { '1' } else { '0' })) { $bad += "$($x.label): the split is $($k.split)" }
    if ($k.cam -ne 'path') { $bad += "$($x.label): the camera is $($k.cam)" }
    if (-not $fresh) { $bad += "$($x.label): not from the start of its course" }
    $fresh = $false
  }
}
if (Compare-Object $all $seen -SyncWindow 0) { $bad += "marks: $($seen -join ', ')" }
Row 'plan: every mark in its key state' $(if ($bad.Count) { 'FAIL' } else { 'OK' }) $(if ($bad.Count) { $bad -join '; ' } else { "$($seen.Count) marks" })
Test-Tools @{ 'mission' = $Heavy } @($Reader, 'readout_arc.py', 'readout_cascskip.py', 'early_generic.py') @('engineini', 'orbit', 'simhead')
$self = & py -3 -I -X utf8 (Join-Path $Live $Reader) --selftest 2>&1 | Out-String; Row 'reader self-test' $(if ($LASTEXITCODE) { 'FAIL' } else { 'OK' }) (($self.Trim() -split "`n")[-1]).Trim()
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
# as fly-r12-arc.ps1: 117 s to FLY by the menu, 15 to the first step, 15 behind the last, 80 to the profile put back, about 1 s a step
$sec = 117 + 15 + [int](@($st | Where-Object do -eq 'wait') | Measure-Object seconds -Sum).Sum + 15 + 80 + @($st | Where-Object do -notin 'mark', 'wait').Count
$min = [Math]::Round($sec / 60, 1); $j = Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json; $j.items[0].minutes = $min; $j.expectedMinutes = [Math]::Ceiling($min); [IO.File]::WriteAllText($pl, ($j | ConvertTo-Json -Depth 6), $Utf8)
Row 'length from start to end' $(if ($min -le 24) { 'OK' } else { 'FAIL' }) "about $min min"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@', '--item', $Item) "readout-$Item.json" -DryRun:$DryRun)
