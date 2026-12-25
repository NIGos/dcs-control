#Requires -Version 7
# fly-r12-monocle.ps1 (2026-12-24, flown once: 20261224-1037, whose 16-image bursts held too little turn in 5 of 7): the AH-64D's monocle rim (black, fixed to the head) in generated images while the head turns: the mend off and on in one start.
# Bursts of 48 images (0.53 s at 90 Hz) of what is handed to the headset (rig capture layer): 2X at 75 deg/s off, on, off; 2X at 20 deg/s off, on; 3X at 75 deg/s off, on, off; then frame generation paused (no generated images), as the reference
#   and to see whether the rim is see-through or coarse without it too. Judged by the reader given with -Reader, limits in its header.
# The head turns back every 0.8 s, so wherever a burst starts it holds 20 degrees or more of one turn: no timing against the head is needed.
# -Background: on the rig's own hidden desktop while the pilot works. Allowed: pictures against pictures of the same start, no milliseconds. DCS runs at about 25 fps there, so the turn between two images is larger than in front.
#   pwsh -NoProfile -File fly-r12-monocle.ps1 -Trial <package> -Commit <sha prefix> -Key <ini key> [-Where ofxr|engine/<Section>] -Reader <py> [-Background] [-PreflightOnly] [-DryRun]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [Parameter(Mandatory)][string]$Key, [string]$Where = 'ofxr', [Parameter(Mandatory)][string]$Reader, [switch]$Background, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$BackgroundNeed = @{ privateMb = 31500; gpuMb = 19200 }
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = 'monocle'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$V = Join-Path $Live 'visor79'; $Ext = Join-Path $V 'rig_visor79.lua'; $Tap = Join-Path $Live 'ihadss\tapbin'
$Ah = Join-Path $Main 'artifacts\dual-camera-review\live\missions\qvbench_dcam_ah64gnd.miz'; $Load = Join-Path $Live 'close080-load-0841.json'
Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
# The profile: 0841's (the load), every engine* setting as this package's default has it, and what the app would write for it.
$core = Join-Path $Trial 'files\DcsVr.Core.dll'; $dump = Join-Path $Out 'profile.json'; $eng = Join-Path $Out 'as-written-DcsQvCull.ini'; $fg = Join-Path $Out 'as-written-ofxr.ini'
$on = [ordered]@{ engineOptimizations = $true; cpuBoost = $false; boostElevated = $false; frameGen = 'Nvidia'; frameGenFactor = 2; frameGenAdaptiveCadence = $false; frameGenFoveated = $true; frameGenHelmetSymbols = 'Best'
  quadViews = 'QuadViewsFoveated'; neuralRendering = $true; diagnosticRecorder = $true; diagnosticFrameRecords = $true; freeVram = $false; lowerMonitor = $false }
$ps = @"
`$ErrorActionPreference = 'Stop'; Add-Type -Path '$core'
`$n = [DcsVr.Core.JsonData]::ProfileNode([DcsVr.Core.VrProfile]::new()).ToJsonString() | ConvertFrom-Json
`$l = Get-Content -LiteralPath '$Load' -Raw | ConvertFrom-Json; if (`$l.profile) { `$l = `$l.profile }
foreach (`$x in `$l.PSObject.Properties) { if (`$x.Name -notmatch '^(engine|uses|id$|name$|schemaVersion$|developerOptions$)' -and `$n.PSObject.Properties[`$x.Name]) { `$n.(`$x.Name) = `$x.Value } }
foreach (`$x in ('$($on | ConvertTo-Json -Compress)' | ConvertFrom-Json).PSObject.Properties) { `$n.(`$x.Name) = `$x.Value }
`$j = `$n | ConvertTo-Json -Depth 20; [IO.File]::WriteAllText('$dump', `$j)
`$p = [DcsVr.Core.JsonData]::Deserialize[DcsVr.Core.VrProfile](`$j)
[IO.File]::WriteAllText('$eng', [DcsVr.Core.ConfigurationWriters]::DcsQvCull(`$p, `$null, `$false, `$null))
[IO.File]::WriteAllText('$fg', [DcsVr.Core.ConfigurationWriters]::Ofxr(`$p, `$null))
"@
$said = (& pwsh -NoProfile -Command $ps 2>&1 | Out-String).Trim()
$def = $(try { Get-Content -LiteralPath $dump -Raw | ConvertFrom-Json } catch { $null })
Row 'profile: load of 0841, levers of the package' $(if ($def -and (Test-Path -LiteralPath $fg)) { 'OK' } else { 'FAIL' }) $(if ($def) { "$(@($def.PSObject.Properties).Count) settings" } else { $said })
$prof = @{}; if ($def) { foreach ($p in $def.PSObject.Properties) { if ($p.Name -notin 'id', 'name', 'schemaVersion', 'developerOptions', 'engineDevMode', 'engineDevPayloadPath', 'engineDevIniPath' -and $p.Name -notlike 'uses*') { $prof[$p.Name] = $p.Value } } }
if ($prof.foveaSource -eq 'PimaxPlay') { foreach ($k in 'quadFocusScale', 'peripheralScale', 'foveaWidth', 'foveaHeight') { $prof.Remove($k) } }   # no effect then (New-Arm refuses them)

# head turns: a triangle of +-30 deg, 75 deg/s and 20 deg/s
function Turn([string]$Name, [double]$Quarter) {
  $f = [IO.Path]::GetFullPath((Join-Path $Out "$Name.csv")); if ($f -match '[^\x20-\x7e]|;') { throw 'Replay path must be ASCII without semicolons' }
  [IO.File]::WriteAllLines($f, [string[]]@(0..4 | ForEach-Object { "$(($_ * $Quarter).ToString([cultureinfo]::InvariantCulture)),$((0, 30, 0, -30, 0)[$_]),0,1" }), [Text.Encoding]::ASCII); "mode=replay;file=$f;loop=1" }
$fast = Turn 'yaw-fast' 0.4; $slow = Turn 'yaw-slow' 1.5; $still = 'mode=fixed;x=0;y=0'
function View([string]$W, [string]$L, [hashtable]$More = @{}) { $c = [ordered]@{ view = $W; mode = 'off' }; foreach ($k in $More.Keys) { $c[$k] = $More[$k] }; Step 'orbit' @{ cmd = $c; label = $L } }
function Head([string]$P) { Step 'simhead' @{ program = $P } }
function Wait([int]$S) { Step 'wait' @{ seconds = $S } }
function Fg([hashtable]$Set) { $o = [ordered]@{}; foreach ($k in $Set.Keys) { $o[$k] = [string]$Set[$k] }; Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = $o } }
function Burst([string]$Tag, [int]$N = 48) { (Step 'mark' @{ label = "burst $Tag" }), (Step 'capture' @{ frames = $N; tag = $Tag; window0 = '-0.6,0.6,0.55,-0.55'; window1 = '-0.6,0.6,0.55,-0.55'; budget_mb = 2048 }), (Wait 9) }
function Mend([int]$V) { if ($Where -eq 'ofxr') { Fg @{ $Key = $V } } else { KeyStep ($Where -split '/')[1] @{ $Key = "$V" } }; Wait 3 }
$look = Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_close080.py' }   # it only stops a flight without our engine module
$st = @(View 'cockpit' 'F1') + @(Fg @{ adaptive_frame_gen = 0; triple_frame_gen = 0 }) + @(Mark 'settle' 30) + @($look) + @(Head $fast) + @(Mark 'symbols' 20)
$st += @(Mend 0) + @(Burst 'mon_2x_fast_off1') + @(Mend 1) + @(Burst 'mon_2x_fast_on') + @(Mend 0) + @(Burst 'mon_2x_fast_off2')
$st += @(Head $slow) + @(Wait 3) + @(Burst 'mon_2x_slow_off') + @(Mend 1) + @(Burst 'mon_2x_slow_on')
$st += @(Head $fast) + @(Fg @{ triple_frame_gen = 1 }) + @(Wait 5) + @(Mend 0) + @(Burst 'mon_3x_fast_off1') + @(Mend 1) + @(Burst 'mon_3x_fast_on') + @(Mend 0) + @(Burst 'mon_3x_fast_off2') + @(Fg @{ triple_frame_gen = 0 })
$st += @(Fg @{ native_frame_gen = 1 }) + @(Wait 5) + @(Burst 'mon_native_fast') + @(Fg @{ native_frame_gen = 0 }) + @(Head $still) + @(Step 'mark' @{ label = 'end' })
$arm = New-Arm 'ah64' $Ah $st $prof 60
foreach ($k in 'simHead', 'simGaze') { $arm | Add-Member -NotePropertyName $k -NotePropertyValue $still -Force }
$arm | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
$arm | Add-Member -NotePropertyName tapEnv -NotePropertyValue ([pscustomobject]@{ DCSC_RIG_EXT = $Ext; RIGTAP_CAPTURE_MIN_DPS = '0' }) -Force
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '5' } }
$s = New-Scenario $Item 'The AH-64D monocle rim in generated images of a turning head: whole with the mend, broken without, symbols as they were.' 'Any gain; how it looks to the pilot; other aircraft.' @($arm) $pre @('1 DCS start with its mission; pictures of the headset image, kept on this PC') 'pilot'
foreach ($k in $prof.Keys) { if ($k -notlike 'engineDev*') { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force } }
$s | Add-Member -NotePropertyName maxDiskMb -NotePropertyValue 9000 -Force
$has = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter '*.dll' | Where-Object { $x = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)); $x.Contains($Key, [StringComparison]::Ordinal) -or $x.Contains((@($Key.ToCharArray()) -join "`0") + "`0", [StringComparison]::Ordinal) })
Row "the package knows $Key" $(if ($has.Count) { 'OK' } else { 'FAIL' }) (@($has | ForEach-Object Name) -join ', ')
Row 'capture layer' $(if (Test-Path (Join-Path $Tap 'XR_APILAYER_RIG_capture.dll')) { 'OK' } else { 'FAIL' }) $Tap
Test-Tools @{ 'AH-64D mission' = $Ah; 'rig extension' = $Ext; 'load profile' = $Load; 'rim reader' = $Reader } @('readout_close080.py') @('orbit', 'copyini', 'watchdog', 'simhead', 'capture')
$self = & py -3 -I -X utf8 $Reader --selftest 2>&1 | Out-String; Row 'reader self-test' $(if ($LASTEXITCODE) { 'FAIL' } else { 'OK' }) $self.Trim()
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
$sec = 104 + 15 + [int](@($st | Where-Object do -eq 'wait') | Measure-Object seconds -Sum).Sum + 2 * @($st | Where-Object do -ne 'mark').Count + 15 + 80 + 25
$min = [Math]::Round($sec / 60, 1); $j = Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json; $j.items[0].minutes = $min; $j.items[0] | Add-Member -NotePropertyName tapDir -NotePropertyValue $Tap -Force
[IO.File]::WriteAllText($pl, ($j | ConvertTo-Json -Depth 6), $Utf8)
Row 'length from start to end' $(if ($min -le 13) { 'OK' } else { 'FAIL' }) "about $min min"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
