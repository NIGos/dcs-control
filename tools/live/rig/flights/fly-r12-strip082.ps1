#Requires -Version 7
# fly-r12-strip082.ps1 (2026-12-26, written before any flight of it): the new option against the black strip at the edge in fast head turns, on and off in ONE start, about 10 min. Rules: readout_strip082.py.
# It flies only when the option exists: its key is read from strip082.json beside this file (-Keys):
#   { "file": "ofxr\\ofxr_bridge.ini", "section": "ofxr", "off": { "<key>": "0" }, "on": { "<key>": "1" }, "in": "*XRFrameBridge*.dll", "text": "<key>" }
#   "profile": { "<setting>": value } (may be left out): settings of the profile DCS starts with
#   file: a settings file of the flown copy that its layer reads again while DCS runs (ofxr\ofxr_bridge.ini, quadviews\settings.cfg with section "exe:DCS", pupilshift\PupilShift.ini), or "engine" for the engine module.
#   in / text: the package's file that must hold the key, so that a package without the option is refused. An option that only a new start of DCS takes over needs two starts: not made here.
# The rig turns the head (a sine of 40 degrees to each side in 1.6 s, up to 157 degrees a second); the capture layer below the frame generation writes pose, field of view and display time of every image that goes to
# the headset. No one wears it: the strip is worked out from those, not looked at. Four small captures at 2X (off on off on), two at 3X, one with the head still, and one with whole pictures each for the pilot's eye.
#   pwsh -NoProfile -File fly-r12-strip082.ps1 -Trial <package> -Commit <sha prefix> [-Keys <json>] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Keys = (Join-Path $PSScriptRoot 'strip082.json'), [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
if (-not (Test-Path -LiteralPath $Keys)) { Write-Host "FAIL  the option: NOT READY, no $Keys (the head of this file says its form)"; exit 2 }
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = 'strip082'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun; $Reader = 'readout_strip082.py'
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$K = Get-Content -LiteralPath $Keys -Raw | ConvertFrom-Json
$Ext = Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua'; $Tap = Join-Path $Live 'ihadss\tapbin'
Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$f = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files') -Recurse -File -Filter ([string]$K.in) -ErrorAction SilentlyContinue)
$w = (@(([string]$K.text).ToCharArray()) -join "`0")
$hit = @($f | Where-Object { $b = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)); $b.Contains([string]$K.text, [StringComparison]::Ordinal) -or $b.Contains($w, [StringComparison]::Ordinal) })
Row 'the package has the option' $(if ($K.text -and $hit.Count) { 'OK' } else { 'FAIL' }) "'$($K.text)' in $($K.in)"
Row 'its keys' $(if (@($K.on.PSObject.Properties).Count -and (Compare-Object @($K.on.PSObject.Properties.Name) @($K.off.PSObject.Properties.Name)) -eq $null) { 'OK' } else { 'FAIL' }) "$($K.file) [$($K.section)] $($K.off | ConvertTo-Json -Compress) / $($K.on | ConvertTo-Json -Compress)"

$sine = [IO.Path]::GetFullPath((Join-Path $Out 'sine.csv')); if ($sine -match '[^\x20-\x7e]|;') { throw 'Replay path must be ASCII without semicolons' }
[IO.File]::WriteAllLines($sine, [string[]]@(0..160 | ForEach-Object { "$(($_ / 100).ToString('0.00', [Globalization.CultureInfo]::InvariantCulture)),$((40 * [Math]::Sin(2 * [Math]::PI * $_ / 160)).ToString('0.000', [Globalization.CultureInfo]::InvariantCulture)),0,1" }), [Text.Encoding]::ASCII)
$turn = "mode=replay;file=$sine;loop=1"; $still = 'mode=fixed;x=0;y=0'
function Head([string]$P) { Step 'simhead' @{ program = $P } }
function Wait([int]$S) { Step 'wait' @{ seconds = $S } }
function Option([string]$V) { $o = [ordered]@{}; foreach ($p in $K.$V.PSObject.Properties) { $o[$p.Name] = [string]$p.Value }; if ($K.file -eq 'engine') { Step 'engineini' @{ section = [string]$K.section; set = $o } } else { Step 'copyini' @{ file = [string]$K.file; section = [string]$K.section; set = $o } } }
function Fg([int]$Triple) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ adaptive_frame_gen = '0'; triple_frame_gen = "$Triple" } } }
function Cap([string]$Tag) { Step 'capture' @{ frames = 120; tag = $Tag; window0 = '-0.02,0.02,0.02,-0.02'; window1 = '-0.02,0.02,0.02,-0.02'; budget_mb = 200 } }
function Part([string]$X, [string]$V, [int]$N) { @(Option $V) + @(Mark "strip $X $V$N" 12) + @(Cap "strip_${X}_$V$N") + @(Wait 5) }
$st = @(Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }) + @(Option 'off') + @(Fg 0) + @(Mark 'settle' 35) + @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" }) + @(Head $turn) + @(Wait 3)
$st += @(Part '2x' 'off' 1) + @(Part '2x' 'on' 1) + @(Part '2x' 'off' 2) + @(Part '2x' 'on' 2)
foreach ($v in 'off', 'on') { $st += @(Option $v) + @(Wait 3) + @(Step 'capture' @{ frames = 12; tag = "look_$v"; scale = 2; budget_mb = 700 }) + @(Wait 6) }
$st += @(Fg 1) + @(Wait 6) + @(Part '3x' 'off' 1) + @(Part '3x' 'on' 1) + @(Fg 0) + @(Head $still) + @(Wait 3) + @(Part 'still' 'on' 1) + @(Option 'off') + @(Mark 'end' 2)
$prof = @{ frameGen = 'Nvidia'; frameGenFactor = 2; frameGenAdaptiveCadence = $false; frameGenFoveated = $true; neuralRendering = $true; quadViews = 'QuadViewsFoveated'; foveatedDlss = $false; diagnosticRecorder = $true; diagnosticFrameRecords = $true }
if ($K.PSObject.Properties['profile']) { foreach ($p in $K.profile.PSObject.Properties) { $prof[$p.Name] = $p.Value } }   # what DCS has to start with, as the app writes it (the soft edge gets its images at the start)
$arm = New-Arm 'strip' $Ramp $st $prof 60
foreach ($x in @{ simHead = $still; simGaze = $still; simHeadBase = 'origin'; tapEnv = [pscustomobject]@{ DCSC_RIG_EXT = $Ext; RIGTAP_CAPTURE_MIN_DPS = '0' } }.GetEnumerator()) { $arm | Add-Member -NotePropertyName $x.Key -NotePropertyValue $x.Value -Force }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' } }
$s = New-Scenario $Item 'Degrees missing at the edge of the view in a fast scripted turn, the new option off and on, at 2X and 3X (readout_strip082.py).' 'How it looks in a headset that is worn; the light behind the display time; ordinary head movement.' @($arm) $pre `
  @('1 DCS start with its mission', 'the poses of the images for the headset, and 24 whole pictures, kept on this PC')
foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }
Row 'capture layer' $(if (Test-Path (Join-Path $Tap 'XR_APILAYER_RIG_capture.dll')) { 'OK' } else { 'FAIL' }) $Tap
Test-Tools @{ 'mission' = $Ramp; 'rig extension' = $Ext } @($Reader) @('copyini', 'engineini', 'simhead', 'capture', 'watchdog')
$self = & py -3 -I -X utf8 (Join-Path $Live $Reader) --selftest 2>&1 | Out-String; Row 'reader self-test' $(if ($LASTEXITCODE) { 'FAIL' } else { 'OK' }) $self.Trim()
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
$sec = 104 + 15 + [int](@($st | Where-Object do -eq 'wait') | Measure-Object seconds -Sum).Sum + 1.5 * @($st | Where-Object { $_.do -notin 'mark', 'wait' }).Count + 15 + 80 + 25; $min = [Math]::Round($sec / 60, 1)
$j = Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json; $j.items[0].minutes = $min; $j.items[0] | Add-Member -NotePropertyName tapDir -NotePropertyValue $Tap -Force; [IO.File]::WriteAllText($pl, ($j | ConvertTo-Json -Depth 6), $Utf8)
Row 'length from start to end' $(if ($min -le 12) { 'OK' } else { 'FAIL' }) "about $min min"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @('-X', 'utf8', (Join-Path $Live $Reader), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
