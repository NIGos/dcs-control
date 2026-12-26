#Requires -Version 7
# fly-r12-viewfix.ps1 (2026-12-24, written before any flight): before and after of four picture fixes with Quad Views, periphery and focus of each eye as pictures: [Color] StarSize, [Views] LampLight, FarGroundShade,
# SunGlare. Rules: readout_viewfix.py. The pilot decides the look from its PNGs. The fifth (our own glare and night blur over 2560 px) matters without Quad Views only: not flown here.
# Two DCS starts with --mission (a start from the menu can leave the sign-in window over the picture), head and gaze fixed at 0; the camera holds a fixed place over Germany (rig_orbit.lua mode follow with a unit that
# does not exist), so off, on, off show the same picture.
#   night   19 Sep 1990 23:00, new moon: 1000 m up, 7.5 km west of Hannover's middle, looking at it: stars over the horizon, the city's lamps under it, both on both sides of the focus's edge
#   day     9 May 1990 17:51: 'shade' 1000 m over the flat land south-east of Hannover, looking away from the sun; 'glare' the same place, looking under the sun (about 26 deg high, the focus ends at 20.8)
#   Each: keys on 70 s (the log's counters come every 60 s; the watchdog reads them), then pictures off, on, off (4 s behind each switch, 6 whole frames of all four views), then the engine's GPU map, 2 a state.
# Pictures: the capture layer (live\ihadss\tapbin) copies what is handed to the headset. That needs the frame generation layer loaded but PAUSED (native_frame_gen=1): with 'Off' the session is D3D11 and the layer
#   stores nothing, with 2X or 3X the views are one composed image. Paused gives periphery and focus apart (round 20261223-1827, cap03_hel_native: 24 of 24 frames).
# Colour modes, DLSS 5 and DLSS changes are off: the pilot flies Enhanced colours, there the same ratios look different.
# Package: any package of this commit for the app, frame generation and Quad Views; the engine is package-views' (feat/view-angles), named with -Payload. FLIGHTS\package.ps1 -EngineTree builds it.
#   pwsh -NoProfile -File fly-r12-viewfix.ps1 -Trial <package> -Commit <sha prefix> -Payload <package-views' DcsQvCullPayload.dll> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Payload = '', [switch]$NightOnly, [switch]$EngineOff, [switch]$Native, [switch]$Background, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
# -EngineOff (2026-12-24): [General] PerceptionOnly=1, as the app writes with Engine Optimizations off: stars, lamps and glare alone (FarGroundShade is not in that mode), pictures only. -Native: Pimax's own Quad Views.
$BackgroundNeed = @{ privateMb = 31500; gpuMb = 19200 }   # -Background (2026-12-24): pictures alone, the GPU maps are left out: no word on the cost

. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = 'viewfix'; $Reader = 'readout_viewfix.py'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Ext = Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua'; $Tap = Join-Path $Live 'ihadss\tapbin'
$Miz = @{ night = (Join-Path $Live 'viewfix\viewfix_night.miz'); day = (Join-Path $Live 'viewfix\viewfix_day.miz') }
$Where = @{   # x north, y up, z east (m), heading on the map's grid (true + 8.8 deg here; the sun's azimuth is about 265 true, 269 lies between both readings)
  night = @{ fx = '-197900'; fy = '1055'; fz = '-737423'; fh = '97' }
  shade = @{ fx = '-215917'; fy = '1090'; fz = '-715781'; fh = '90' }
  glare = @{ fx = '-215917'; fy = '1090'; fz = '-715781'; fh = '269' } }
$Keys = @{ S = 'Color/StarSize'; L = 'Views/LampLight'; G = 'Views/FarGroundShade'; U = 'Views/SunGlare' }
function Wait([int]$S) { Step 'wait' @{ seconds = $S } }
function Cam([string]$W) { $c = [ordered]@{ view = 'free'; mode = 'follow'; unit = 'VIEWFIX-NONE' }; foreach ($k in 'fx', 'fy', 'fz', 'fh') { $c[$k] = $Where[$W][$k] }; Step 'orbit' @{ cmd = $c; label = $W } }
$script:now = $null
function Set-Keys([string]$On, [string]$All) {   # only the keys that change are written, one step a section
  $new = @{}; foreach ($k in $All.ToCharArray()) { $new["$k"] = $(if ($On.Contains($k)) { '1' } else { '0' }) }
  foreach ($sec in 'Color', 'Views') { $set = @{}; foreach ($k in $new.Keys) { $s, $n = $Keys[$k] -split '/'; if ($s -eq $sec -and $script:now[$k] -ne $new[$k]) { $set[$n] = $new[$k]; $script:now[$k] = $new[$k] } }; if ($set.Count) { KeyStep $sec $set } }
}
function Shots([string]$Scene, [string]$On, [string]$All) {
  foreach ($x in 'off1', 'on', 'off2') {
    Set-Keys $(if ($x -eq 'on') { $On } else { '' }) $All; Wait 4; Step 'mark' @{ label = "vf $Scene $x" }; Step 'capture' @{ frames = 6; tag = "${Scene}_$x"; scale = 1; budget_mb = 500 }; Wait 5
  }
}
function Maps([string[]]$Order, [string]$All) {
  $n = 0; foreach ($x in $Order) { $n++; Set-Keys $x.Replace('O', '') $All; Wait 2; Step 'mark' @{ label = "vf map $x" }; Step 'suite' @{}; Step 'waitsuite' @{ seconds = 60; count = $n } }
}
$look = { Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" } }
$script:now = @{ S = '0'; L = '0'; G = '0'; U = '0' }
$night = @(Cam 'night') + @(Set-Keys 'SL' 'SL') + @(Mark 'vf settle' 70) + @(& $look) + @(Shots 'night' 'SL' 'SL') + @(if (-not $Background) { Maps @('O', 'S', 'L', 'L', 'S', 'O') 'SL' } else { Set-Keys 'SL' 'SL'; Mark 'vf last' 65 }) + @(Mark 'end' 2)
$script:now = @{ S = '0'; L = '0'; G = '0'; U = '0' }
$day = @(Cam 'shade') + @(Set-Keys 'G' 'GU') + @(Mark 'vf settle' 70) + @(& $look) + @(Shots 'shade' 'G' 'GU') + @(Cam 'glare') + @(Set-Keys 'U' 'GU') + @(Mark 'vf turn' 8) + @(Shots 'glare' 'U' 'GU') + @(if (-not $Background) { Maps @('O', 'GU', 'GU', 'O') 'GU' })
# counters come 60 s apart: both keys stay on behind the last map until one is sure
$gu = $(if ($EngineOff) { 'U' } else { 'GU' })
if ($EngineOff) { if (-not $Background) { throw '-EngineOff has no GPU maps: give -Background' }; $script:now = @{ S = '0'; L = '0'; G = '0'; U = '0' }; $day = @(Cam 'glare') + @(Set-Keys 'U' 'U') + @(Mark 'vf settle' 70) + @(& $look) + @(Shots 'glare' 'U' 'U') }
$day += @(Set-Keys $gu $gu) + @(Mark 'vf last' $(if ($Background) { 65 } else { 20 })) + @(Mark 'end' 2)

$qv = $(if ($Native) { 'PimaxNative' } else { 'QuadViewsFoveated' })
$prof = @{ frameGen = 'Nvidia'; frameGenFactor = 2; frameGenAdaptiveCadence = $false; frameGenFoveated = $true; quadViews = $qv; neuralRendering = $false; foveatedDlss = $false; colorMode = 'Off' }
foreach ($k in 'cpuBoost', 'gazeDof', 'gVision', 'binauralAudio', 'depthBoost', 'farDepth', 'peripheryStability', 'dlssImprovements') { $prof[$k] = $false }
$arms = foreach ($n in $(if ($NightOnly) { , 'night' } else { 'night', 'day' })) {   # -NightOnly (2026-12-24): stars and lamps alone; round 0621 answered the day's two
  $st = $(if ($n -eq 'night') { $night } else { $day }); $a = New-Arm $n $Miz[$n] $st $prof (10 * @($st | Where-Object do -eq 'suite').Count + 30)
  foreach ($x in @{ simHead = 'mode=fixed;x=0;y=0'; simGaze = 'mode=fixed;x=0;y=0'; simHeadBase = 'origin'; ofxr = [pscustomobject]@{ native_frame_gen = '1' }; tapEnv = [pscustomobject]@{ DCSC_RIG_EXT = $Ext; RIGTAP_CAPTURE_MIN_DPS = '0' } }.GetEnumerator()) { $a | Add-Member -NotePropertyName $x.Key -NotePropertyValue $x.Value -Force }
  $a
}
# TreeCull and ComputeCull off: the GPU map may not run beside them (mix.ps1)
$gen = [ordered]@{ Beeps = '0' }; if ($EngineOff) { $gen.PerceptionOnly = '1' }
$pre = [ordered]@{ General = $gen; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Governor = [ordered]@{ Enabled = '0' }; D3D = [ordered]@{ ComputeCull = '0'; TreeCull = '0'; Meter = '0' }
  Color = [ordered]@{ StarSize = '0' }; Views = [ordered]@{ LampLight = '0'; FarGroundShade = '0'; SunGlare = '0' }
  Suite = [ordered]@{ HoldPose = '1'; Quick = '1'; BenchEngine = '0'; GpuPassTiming = '1'; GpuPassTimingMode = 'timestamps'; GpuPassStats = '0'; GapAttrib = '0'; FrameStartGap = '0'; SrvSpanCount = '0'; BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' } }
$s = New-Scenario $Item 'Stars, lamps, far ground and sun glare in the periphery against the focus, each fix off, on, off in the same start with the head still: pictures and GPU cost (readout_viewfix.py).' `
  'How it looks to the pilot; Enhanced colours, DLSS 5 or generated frames; other maps, heights and times; a turning head.' @($arms) $pre @($(if ($NightOnly) { '1 DCS start with its mission' } else { '2 DCS starts with their missions' }), 'pictures of the headset image, kept on this PC', 'keys rewritten live in the developer ini', 'frame generation loaded and paused, DLSS 5 off') 'normal'
foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }
$s | Add-Member -NotePropertyName maxDiskMb -NotePropertyValue 6000 -Force

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
Row 'payload of the view fixes given' $(if ($Payload -and (Test-Path -LiteralPath $Payload)) { 'OK' } else { 'FAIL' }) $(if ($Payload) { $Payload } else { '-Payload is missing' })
$pay = $(if ($Payload) { $Payload } else { $t.Payload })
$hay = $(if (Test-Path -LiteralPath $pay) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($pay)) } else { '' })
foreach ($x in 'stars: draws by angle so far: periphery', 'view fixes: lamps: blocks changed periphery', "view fixes: far ground's shade: draws changed", 'view fixes: sun glare: values kept', 'gpu passes: ') { Row "the payload writes '$x'" $(if ($hay.Contains($x, [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) '' }
foreach ($k in 'StarSize', 'LampLight', 'FarGroundShade', 'SunGlare') { Row "the payload knows $k" $(if ($hay.Contains((@($k.ToCharArray()) -join "`0") + "`0", [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) '' }
$fgd = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter 'XR_APILAYER_XRFrameBridge*.dll' -ErrorAction SilentlyContinue); $w = (@('native_frame_gen'.ToCharArray()) -join "`0") + "`0"
Row 'frame generation can be paused (native_frame_gen)' $(if (@($fgd | Where-Object { $b = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)); $b.Contains($w, [StringComparison]::Ordinal) -or $b.Contains('native_frame_gen', [StringComparison]::Ordinal) }).Count) { 'OK' } else { 'FAIL' }) "$($fgd.Count) DLL(s)"
Row 'capture layer' $(if (Test-Path (Join-Path $Tap 'XR_APILAYER_RIG_capture.dll')) { 'OK' } else { 'FAIL' }) $Tap
Row 'the camera can hold a place' $(if ((Test-Path -LiteralPath $Ext) -and (Select-String -LiteralPath $Ext -SimpleMatch "c.mode == 'follow'" -Quiet)) { 'OK' } else { 'FAIL' }) $Ext
Test-Tools @{ 'night mission' = $Miz.night; 'day mission' = $Miz.day } @($Reader) @('engineini', 'suite', 'waitsuite', 'capture', 'simhead')
# The plan followed step by step: every picture and map in its own state of the keys, each taken once, and no mark the reader does not know.
$bad = @(); $seen = @()
foreach ($a in $arms) {
  $v = @{ StarSize = '0'; LampLight = '0'; FarGroundShade = '0'; SunGlare = '0' }; $cam = ''; $sc = @{ night = @('StarSize', 'LampLight'); shade = , 'FarGroundShade'; glare = , 'SunGlare' }
  foreach ($x in $a.schedule) {
    if ($x.do -eq 'engineini') { foreach ($k in $x.set.Keys) { $v[$k] = [string]$x.set[$k] } }
    if ($x.do -eq 'orbit') { $cam = $x.label }
    $on = @($v.Keys | Where-Object { $v[$_] -eq '1' } | Sort-Object) -join ' '
    if ($x.do -eq 'capture') { $n, $z = $x.tag -split '_'; $seen += $x.tag; $want = $(if ($z -eq 'on') { @($sc[$n] | Sort-Object) -join ' ' } else { '' }); if ($on -ne $want -or $cam -ne $n) { $bad += "$($x.tag): keys on '$on', want '$want', camera $cam" } }
    if ($x.do -eq 'mark' -and $x.label -match '^vf map (\w+)$') { $want = @($Matches[1].ToCharArray() | Where-Object { "$_" -ne 'O' } | ForEach-Object { ($Keys["$_"] -split '/')[1] } | Sort-Object) -join ' '; $seen += "map $($Matches[1])"; if ($on -ne $want) { $bad += "$($x.label): keys on '$on'" } }
  }
}
$want = @('night', 'shade', 'glare' | ForEach-Object { "${_}_off1"; "${_}_on"; "${_}_off2" }) + 'map O', 'map S', 'map L', 'map L', 'map S', 'map O', 'map O', 'map GU', 'map GU', 'map O'
if ($NightOnly) { $want = 'night_off1', 'night_on', 'night_off2', 'map O', 'map S', 'map L', 'map L', 'map S', 'map O' }
if ($Background) { $want = @($want | Where-Object { $_ -notlike 'map *' }) }
if ($EngineOff) { $want = @($want | Where-Object { $_ -notlike 'shade_*' }) }
if (Compare-Object $want $seen) { $bad += "the plan has $($seen -join ', ')" }
Row 'every picture and map in its own state' $(if ($bad.Count) { 'FAIL' } else { 'OK' }) $(if ($bad.Count) { $bad -join '; ' } else { '9 captures, 10 maps' })
$self = & py -3 -I -X utf8 (Join-Path $Live $Reader) --selftest 2>&1 | Select-Object -Last 1 | Out-String; Row 'reader self-test' $(if ($LASTEXITCODE) { 'FAIL' } else { 'OK' }) $self.Trim()
$pl = Write-Filled $Item $s $Out $pay -PreflightOnly:$PreflightOnly
# measured: 104 s from a start with --mission to FLY, 80 s from DCS's close to the end; 15 s to the first step, 15 s behind the last; a map 10 s, another step about 1.5 s
$sec = 25; $said = @()
foreach ($a in $arms) {
  $st = @($a.schedule); $m = @($st | Where-Object do -eq 'suite').Count; $w = [int](@($st | Where-Object do -eq 'wait') | Measure-Object seconds -Sum).Sum
  $f = 15 + $w + 10 * $m + 1.5 * @($st | Where-Object { $_.do -notin 'mark', 'wait', 'suite', 'waitsuite' }).Count + 15; $sec += 104 + $f + 80; $said += "$($a.name) $([Math]::Round($f)) s flown"
}
$min = [Math]::Round($sec / 60, 1); $j = Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json; $j.items[0].minutes = $min; $j.items[0] | Add-Member -NotePropertyName tapDir -NotePropertyValue $Tap -Force
[IO.File]::WriteAllText($pl, ($j | ConvertTo-Json -Depth 6), $Utf8)
Row 'length from start to end' $(if ($min -le 15) { 'OK' } else { 'FAIL' }) "about $min min, 2 starts: $($said -join ', ')"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
