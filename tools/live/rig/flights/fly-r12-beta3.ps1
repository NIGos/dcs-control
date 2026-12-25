#Requires -Version 7
# fly-r12-beta3.ps1 (2026-12-25, written before any flight): the closing look at the next version, three short DCS starts, about 16 min in all. Rules: readout_beta3.py.
#   quad    F-4E on the Germany ramp, Quad Views and DLSS 5, the gaze jumping between six places every 0.7 s for 75 s: does DCS hand back the focus area of its own frame ('DCSVR focus views', the line comes 30 s after the first frame), do the eyes' fields of view stay
#   day     the same place WITHOUT Quad Views, DLSS 5 on: exposure from the game in both eyes, DLSS 5 off and on again live, pictures on, off, on, then the mission once more
#   night   the same over Hannover at 23:00 (viewfix_night.miz)
# DLSS 5 without Quad Views (app commit 14399ee1) ships only when day and night both say SHIP; else that commit alone is taken back, with its two lines in the release notes.
# Pictures need the frame generation layer loaded but paused (native_frame_gen=1), as in fly-r12-viewfix.ps1. -Background: on the rig's hidden desktop while the pilot works; nothing here is judged by milliseconds.
#   pwsh -NoProfile -File fly-r12-beta3.ps1 -Trial <package> -Commit <sha prefix> [-Only quad,day,night] [-Background] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Only = '', [switch]$Background, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$BackgroundNeed = @{ privateMb = 31500; gpuMb = 19200 }
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = 'beta3'; $Reader = 'readout_beta3.py'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Ext = Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua'; $Tap = Join-Path $Live 'ihadss\tapbin'; $Night = Join-Path $Live 'viewfix\viewfix_night.miz'
$still = 'mode=fixed;x=0;y=0'; $jump = 'mode=targets;targets=0,0|12,3|-10,-4|4,-8|-14,2|8,6;dwell_ms=700'
function Wait([int]$S) { Step 'wait' @{ seconds = $S } }
function Shot([string]$Tag) { (Step 'mark' @{ label = "shot $Tag" }), (Step 'capture' @{ frames = 6; tag = $Tag; scale = 2; budget_mb = 700 }), (Wait 5) }
function Nr([string]$V) { (Step 'mark' @{ label = "DLSS 5 $V" }), (Step 'cheekyini' @{ set = [ordered]@{ NrEnabled = $V } }), (Wait 6) }
$look = { Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" } }
$cockpit = Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }
$city = Step 'orbit' @{ cmd = [ordered]@{ view = 'free'; mode = 'follow'; unit = 'VIEWFIX-NONE'; fx = '-197900'; fy = '1055'; fz = '-737423'; fh = '97' }; label = 'night' }
$again = Step 'restart' @{ label = 'again'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
$plans = [ordered]@{
  quad  = @{ miz = $Ramp; qv = 'QuadViewsFoveated'; st = @($cockpit) + @(Mark 'settle' 35) + @(& $look) + @(Step 'simgaze' @{ program = $jump }) + @(Mark 'gaze jumps' 75) + @(Step 'simgaze' @{ program = $still }) + @(Mark 'end' 2) }
  day   = @{ miz = $Ramp; qv = 'None'; st = @($cockpit) + @(Mark 'settle' 40) + @(& $look) + @(Shot 'day_on1') + @(Nr '0') + @(Shot 'day_off') + @(Nr '1') + @(Shot 'day_on2') + @($again) + @(Mark 'second load' 25) + @(Mark 'end' 2) }
  night = @{ miz = $Night; qv = 'None'; st = @($city) + @(Mark 'settle' 40) + @(& $look) + @(Shot 'night_on1') + @(Nr '0') + @(Shot 'night_off') + @(Nr '1') + @(Shot 'night_on2') + @($again) + @(Mark 'second load' 25) + @(Mark 'end' 2) }
}
$want = @($plans.Keys); if ($Only) { $want = @($Only -split ',' | ForEach-Object Trim); $x = @($want | Where-Object { $_ -notin $plans.Keys }); if ($x) { throw "no part $($x -join ', ')" } }
$prof = @{ frameGen = 'Nvidia'; frameGenFactor = 2; frameGenAdaptiveCadence = $false; frameGenFoveated = $true; neuralRendering = $true; foveatedDlss = $false; gaze = 'EyeTracked' }
foreach ($k in 'cpuBoost', 'gazeDof', 'gVision', 'binauralAudio', 'depthBoost', 'farDepth', 'peripheryStability') { $prof[$k] = $false }
$arms = foreach ($n in $want) {
  $p = @{} + $prof; $p.quadViews = $plans[$n].qv; $a = New-Arm $n $plans[$n].miz $plans[$n].st $p 30
  foreach ($x in @{ simHead = $still; simGaze = $still; simHeadBase = 'origin'; ofxr = [pscustomobject]@{ native_frame_gen = '1' }; cheekyIni = [pscustomobject]@{ NrEnabled = '1' }; tapEnv = [pscustomobject]@{ DCSC_RIG_EXT = $Ext; RIGTAP_CAPTURE_MIN_DPS = '0' } }.GetEnumerator()) { $a | Add-Member -NotePropertyName $x.Key -NotePropertyValue $x.Value -Force }
  $a
}
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Governor = [ordered]@{ Enabled = '0' }; Suite = [ordered]@{ HoldPose = '1' } }
$s = New-Scenario $Item 'The next version: whose focus area DCS hands back while the gaze jumps; DLSS 5 without Quad Views by day and night: exposure, live switch, second load, pictures on, off, on (readout_beta3.py).' `
  'Speed; how it looks to the pilot; the in-flight key (a hidden desktop gets no keys).' @($arms) $pre @("$($want.Count) DCS start(s) with their missions, two of them load it twice", 'pictures of the headset image, kept on this PC', "one key of Cheeky's settings switched live, put back afterwards", 'frame generation loaded and paused') 'normal'
foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }
$s | Add-Member -NotePropertyName maxDiskMb -NotePropertyValue 6000 -Force

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$has = { param([string]$Filter, [string]$Word) $w = (@($Word.ToCharArray()) -join "`0") + "`0"; [bool]@(Get-ChildItem -LiteralPath (Join-Path $Trial 'files') -Recurse -File -Filter $Filter -ErrorAction SilentlyContinue | Where-Object { $b = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)); $b.Contains($Word, [StringComparison]::Ordinal) -or $b.Contains($w, [StringComparison]::Ordinal) }).Count }
Row 'Quad Views says whose focus area it gets' $(if (& $has '*quad_views_foveated.dll' 'DCSVR focus views: DCS handed back') { 'OK' } else { 'FAIL' }) ''
Row 'Quad Views follows the eyes'' views' $(if (& $has '*quad_views_foveated.dll' 'DCSVR eye views: ') { 'OK' } else { 'FAIL' }) ''
Row 'DLSS 5 takes the game''s exposure' $(if (& $has 'CheekyFoveatedDLSSRuntime.dll' 'DLSS-NR exposure view=') { 'OK' } else { 'FAIL' }) ''
Row 'frame generation can be paused' $(if (& $has '*XRFrameBridge*.dll' 'native_frame_gen') { 'OK' } else { 'FAIL' }) ''
Row 'capture layer' $(if (Test-Path (Join-Path $Tap 'XR_APILAYER_RIG_capture.dll')) { 'OK' } else { 'FAIL' }) $Tap
Test-Tools @{ 'day mission' = $Ramp; 'night mission' = $Night; 'rig extension' = $Ext } @($Reader) @('restart', 'cheekyini', 'capture', 'simgaze', 'simhead')
$self = & py -3 -I -X utf8 (Join-Path $Live $Reader) --selftest 2>&1 | Select-Object -Last 1 | Out-String; Row 'reader self-test' $(if ($LASTEXITCODE) { 'FAIL' } else { 'OK' }) $self.Trim()
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
$sec = 25; $said = @()
foreach ($a in $arms) { $w = [int](@($a.schedule | Where-Object do -eq 'wait') | Measure-Object seconds -Sum).Sum; $f = 30 + $w + 1.5 * @($a.schedule | Where-Object { $_.do -notin 'mark', 'wait' }).Count + 57 * @($a.schedule | Where-Object do -eq 'restart').Count; $sec += 104 + $f + 80; $said += "$($a.name) $([Math]::Round($f)) s" }
$min = [Math]::Round($sec / 60, 1); $j = Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json; $j.items[0].minutes = $min; $j.items[0] | Add-Member -NotePropertyName tapDir -NotePropertyValue $Tap -Force
[IO.File]::WriteAllText($pl, ($j | ConvertTo-Json -Depth 6), $Utf8)
Row 'length from start to end' $(if ($min -le 20) { 'OK' } else { 'FAIL' }) "about $min min: $($said -join ', ')"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
