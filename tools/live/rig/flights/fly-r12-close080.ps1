#Requires -Version 7
# fly-r12-close080.ps1 (2026-12-23, written before any flight of it): the one closing flight of 0.8 on its final package, about 11 min from start to end, with two short starts beside it (-Part visor, -Part ah64). Together they take the place of soak080, fgfence2 and visor79 for 0.8.
# Since round 20261223-1827: a start from the menu leaves DCS's sign-in window over the whole flight when nobody is signed in. So -Part all (it needs the menu for the mission change) takes no pictures;
# -Part visor and -Part ah64 start with --mission, where no stored picture shows that window, and take them. The rig never presses anything in it.
# One DCS start from the main menu. Every scene's length comes from what it tests (0841 = round 20261223-0841, the same mission):
#   settle 35 s, parked 30 s   F-4E on the Germany ramp, frame generation Auto. In 0841 the last lever was at work 37 s after FLY (empty items' check over at 29); trees were culled 21 s after FLY (20261221-1330).
#                              30 s = three of the 10 s lines of empty items. New here: empty items, tree cull and compute cull in one start (no stored round has all three).
#   low 60 s                   the camera 125 m up at 250 m/s round the aircraft: empty items' list is made again every 250 m and along the way, beside the tree cull
#   F10 20 s                   the map and back
#   2X 60 s                    the flow fence per eye (key 1, as shipped). 30 s for the cockpit and the 2X cadence (1827: the GPU was full only from 30 s on), 30 s counted: in 0841's 10 s blocks refused pairs were 6.5 to 12.7 per 100 real frames without
#                              the fence and at most 0.51 with it, in 30 s blocks 8.8 to 10.8 and at most 0.17. The load is 0841's: its flown profile, but every engine* setting is the package's default
#   -Part visor (6 min)        the F-4E's tinted visor by the aircraft's own commands (no DCS option), 2X: visor up, visor and tint down, then the tint's toggle (in 1827 the tint did not draw by its command alone,
#                              with the option off). For each a few pictures with the head still (is it darker?) and a burst with the head turning (is there a ghost?)
#   mission change             to the AH-64D on its pad, by DCS's main menu as a pilot does it (rig: Send-MenuNext, flown in 1827: 42 s). It is the harder form of a mission restart
#   symbols 40 s               helmet symbols at 2X with the head turning, from the logs; -Part ah64 (6 min) flies them alone, with bursts at 2X and Native. The helmet views are given up only after 600 frames without symbols (15 s), an overlay is asked again every 300
# The parts are judged apart (readout_close080.py, rules in its header): a part without its data never voids another. The visor and the symbols are decided by their own parts.
#   pwsh -NoProfile -File fly-r12-close080.ps1 -Trial <final package> -Commit <sha prefix> [-Part all|visor|ah64] [-Rights pilot|new] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [ValidateSet('all', 'visor', 'ah64')][string]$Part = 'all', [ValidateSet('pilot', 'new')][string]$Rights = 'pilot', [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$MenuStart = $Part -eq 'all'   # only the mission change needs the menu; no pictures then
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = 'close080'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_close080.py'; $V = Join-Path $Live 'visor79'; $Ext = Join-Path $V 'rig_visor79.lua'; $Tap = Join-Path $Live 'ihadss\tapbin'
$Ah = Join-Path $Main 'artifacts\dual-camera-review\live\missions\qvbench_dcam_ah64gnd.miz'; $Load = Join-Path $Live 'close080-load-0841.json'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit, part $Part)"
Test-Machine $soft
$t = Test-Trial $Trial @('tree cull status: %s', 'empty items lever: on, move=%.0f m flight=%d ahead=')
if ($MenuStart) { Test-MenuStart }
$pay = $(if ($t.Payload -and (Test-Path -LiteralPath $t.Payload)) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)) } else { '' })
Row 'the package has the visor fix (177f5ed1)' $(if ($pay.Contains('a helmet indicator tints the view', [StringComparison]::Ordinal)) { 'OK' } else { $soft }) 'its own engine module flies'
# The profile: 0841's (the load), every engine* setting as this package's default has it, and what the app would write for it.
$core = Join-Path $Trial 'files\DcsVr.Core.dll'; $dump = Join-Path $Out 'profile.json'; $eng = Join-Path $Out 'as-written-DcsQvCull.ini'; $fg = Join-Path $Out 'as-written-ofxr.ini'
$mine = $(try { $d = Get-Content -LiteralPath (Join-Path $env:LOCALAPPDATA 'DcsControl\draft.json') -Raw | ConvertFrom-Json; if ($d.profile) { $d.profile } else { $d } } catch { $null })
$adm = $Rights -eq 'pilot' -and $mine -and [bool]$mine.boostElevated
Row 'administrator rights of CPU Boost' $(if ($Rights -eq 'pilot' -and -not $mine) { 'FAIL' } else { 'OK' }) "$adm (-Rights $Rights)"
$on = [ordered]@{ engineOptimizations = $true; cpuBoost = $true; boostElevated = [bool]$adm; frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; frameGenFoveated = $true; frameGenHelmetSymbols = 'Best'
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
function Test-Written([string]$What, [string]$File, [string]$Key, [string]$Want) {
  $m = [regex]::Match($(if (Test-Path -LiteralPath $File) { Get-Content -LiteralPath $File -Raw } else { '' }), "(?m)^\s*$Key=(.*?)\s*$"); $x = $(if ($m.Success) { $m.Groups[1].Value } else { 'not written' })
  Row $What $(if ($x -eq $Want) { 'OK' } else { $soft }) "$Key=$x, want $Want"
}
Test-Written 'tree cull on by default' $eng 'TreeCull' '2'
Test-Written 'empty items on by default' $eng 'EmptyItemSkip' '1'
Test-Written 'empty items in flight' $eng 'EmptyItemSkipFlight' '1'
Test-Written 'a flow fence per eye' $fg 'flow_fence_per_eye' '1'
$word = [Text.Encoding]::Latin1.GetString([Text.Encoding]::Unicode.GetBytes("Moved to DCS's common cores"))
Row 'CPU Boost moves Razer and SimHaptic (6800680d)' $(if ((Test-Path -LiteralPath $core) -and [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($core)).Contains($word, [StringComparison]::Ordinal)) { 'OK' } else { $soft }) ''
Row 'no earlier CPU-set move left open' $(if (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'l1-cpusets.json')) { 'FAIL' } else { 'OK' }) 'l1-cpusets.json'

$yaw = [IO.Path]::GetFullPath((Join-Path $Out 'yaw-turn.csv')); if ($yaw -match '[^\x20-\x7e]|;') { throw 'Replay path must be ASCII without semicolons' }
[IO.File]::WriteAllLines($yaw, [string[]]@('0,0,0,1', '0.4,30,0,1', '0.8,0,0,1', '1.2,-30,0,1', '1.6,0,0,1'), [Text.Encoding]::ASCII)
$turn = "mode=replay;file=$yaw;loop=1"; $still = 'mode=fixed;x=0;y=0'
function View([string]$W, [string]$L, [hashtable]$More = @{}) { $c = [ordered]@{ view = $W; mode = 'off' }; foreach ($k in $More.Keys) { $c[$k] = $More[$k] }; Step 'orbit' @{ cmd = $c; label = $L } }
function Head([string]$P) { Step 'simhead' @{ program = $P } }
function Wait([int]$S) { Step 'wait' @{ seconds = $S } }
function Fg([hashtable]$Set) { $o = [ordered]@{}; foreach ($k in $Set.Keys) { $o[$k] = [string]$Set[$k] }; Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = $o } }
function Burst([string]$Tag, [int]$N = 24) { (Step 'mark' @{ label = "burst $Tag" }), (Step 'capture' @{ frames = $N; tag = $Tag; window0 = '-0.02,0.02,0.02,-0.02'; window1 = '-0.6,0.6,0.55,-0.55'; budget_mb = 700 }), (Wait 5) }
$dist = 2400; $el = 3; $rate = [Math]::Round(250 / ($dist * [Math]::Cos($el * [Math]::PI / 180)) * 180 / [Math]::PI, 4)
$sym = @(Head $turn) + @(Mark 'symbols' 40)
if ($Part -ne 'all') { $sym += @(Burst 'hel_2x') + @(Fg @{ native_frame_gen = 1 }) + @(Wait 4) + @(Burst 'hel_native') + @(Fg @{ native_frame_gen = 0 }) }
$sym += @(Head $still)
function Look([string]$Tag) { @(Burst "lum_$Tag" 6) + @(Head $turn) + @(Wait 3) + @(Burst "${Tag}_2x") + @(Head $still) + @(Wait 2) }
$look = Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_close080.py' }   # it only stops a flight without our engine module
if ($Part -eq 'all') {
  $st = @(View 'cockpit' 'F1') + @(Mark 'settle' 35) + @($look) + @(Mark 'parked' 30)
  $st += @(Step 'orbit' @{ cmd = [ordered]@{ view = 'free'; mode = 'setpos'; az0 = 0; rate = $rate; el = $el; dist = $dist }; label = 'low and fast' }) + @(Mark 'low' 60)
  # F10 writes no perf line: the longer interval keeps the rig's own watch from taking that for a hang (as eifflight)
  $st += @(KeyStep 'Log' @{ PerfIntervalSec = '20' }) + @(View 'none' 'F10' @{ once = '15' }) + @(Mark 'map' 20) + @(KeyStep 'Log' @{ PerfIntervalSec = '2' }) + @(View 'cockpit' 'F1')
  $st += @(Fg @{ adaptive_frame_gen = 0; triple_frame_gen = 0 }) + @(Mark 'at 2x' 60)
  $st += @(Step 'mark' @{ label = 'mission change' }) + @(Step 'restart' @{ label = 'ah64'; mission = $Ah; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 })
  $first = $Ramp
} elseif ($Part -eq 'visor') {
  $st = @(View 'cockpit' 'F1') + @(Fg @{ adaptive_frame_gen = 0; triple_frame_gen = 0 }) + @(Mark 'settle' 25) + @($look) + @(Step 'mark' @{ label = 'visor' }) + @(Look 'off')
  $st += @(View 'none' 'visor 1' @{ visor = '1'; tint = '1' }) + @(Wait 8) + @(Look 'on') + @(View 'none' 'tint key' @{ tintkey = '1' }) + @(Wait 6) + @(Look 'tog')
  $st += @(View 'none' 'visor 0' @{ visor = '0'; tint = '0' }) + @(Wait 3); $first = $Ramp; $sym = @()
} else {
  $st = @(View 'cockpit' 'F1') + @(Fg @{ adaptive_frame_gen = 0; triple_frame_gen = 0 }) + @(Mark 'settle' 25) + @($look); $first = $Ah
}
$st += $sym + @(Step 'mark' @{ label = 'end' })
$arm = New-Arm $Part $first $st $prof 60
foreach ($k in 'simHead', 'simGaze') { $arm | Add-Member -NotePropertyName $k -NotePropertyValue $still -Force }
$arm | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
$arm | Add-Member -NotePropertyName tapEnv -NotePropertyValue ([pscustomobject]@{ DCSC_RIG_EXT = $Ext; RIGTAP_CAPTURE_MIN_DPS = '0' }) -Force
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '5' } }
$s = New-Scenario $Item 'The closing flight of 0.8: no crash, no lever off, tree cull and empty items at work, the flow fence at 2X, the tinted visor, CPU Boost, a mission change and the AH-64D''s symbols (readout_close080.py).' `
  'Any gain; how it looks; long sessions; other maps and aircraft.' @($arm) $pre @($(if ($Part -eq 'all') { '1 DCS start from the main menu, 1 F10 visit, 1 mission change through the main menu' } else { '1 DCS start with its mission; pictures of the headset image, kept on this PC' }), 'CPU Boost of the package moves Razer and SimHaptic by CPU sets while DCS runs and puts them back', "0841's settings with the package's levers for this flight, the pilot's profile put back by the rig") 'pilot'
foreach ($k in $prof.Keys) { if ($k -notlike 'engineDev*') { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force } }
$s | Add-Member -NotePropertyName boostAsProfile -NotePropertyValue $true -Force
$s | Add-Member -NotePropertyName maxDiskMb -NotePropertyValue 9000 -Force
$rig = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
Row 'the rig can start the helper as the profile says' $(if (Select-String -LiteralPath $rig -SimpleMatch '$Sc.boostAsProfile' -Quiet) { 'OK' } else { 'FAIL' }) 'boostAsProfile'
Row 'the rig can change the mission' $(if ((Select-String -LiteralPath $rig -SimpleMatch 'Send-MenuNext' -Quiet) -and (Select-String -LiteralPath (Join-Path $FgDiag 'tools\menu_start\Options\optionsDb.lua') -SimpleMatch "'.next'" -Quiet)) { 'OK' } else { 'FAIL' }) 'Send-MenuNext'
Row 'capture layer' $(if (Test-Path (Join-Path $Tap 'XR_APILAYER_RIG_capture.dll')) { 'OK' } else { 'FAIL' }) $Tap
Test-Tools @{ 'F-4E mission' = $Ramp; 'AH-64D mission' = $Ah; 'rig extension' = $Ext; 'load profile' = $Load; 'visor reader' = (Join-Path $V 'read_visor79.py'); 'boost-watch.ps1' = (Join-Path $Live 'boost-watch.ps1') } @('readout_close080.py', 'readout_soak080.py', 'readout_fgfence2.py') @('restart', 'orbit', 'engineini', 'copyini', 'watchdog', 'simhead', 'capture')
$self = & py -3 -I $Reader --selftest 2>&1 | Out-String; Row 'reader self-test' $(if ($LASTEXITCODE) { 'FAIL' } else { 'OK' }) $self.Trim()
Row 'no pictures after a start from the menu' $(if ($MenuStart -and @($st | Where-Object do -eq 'capture').Count) { 'FAIL' } else { 'OK' }) 'the sign-in window can lie over them'
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
$j = Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json; $j.items[0] | Add-Member -NotePropertyName tapDir -NotePropertyValue $Tap -Force
# measured: 117 s from the rig's start to FLY by the menu (20261223-0142), 104 s with --mission (0841), 80 s from DCS's close to the profile put back; 15 s to the first step, about 2 s a step, 15 s behind the last
$sec = $(if ($MenuStart) { 117 } else { 104 }) + 15 + [int](@($st | Where-Object do -eq 'wait') | Measure-Object seconds -Sum).Sum + 2 * @($st | Where-Object do -ne 'mark').Count + $(if ($Part -eq 'all') { 85 + 15 }) + 15 + 80 + 25
$min = [Math]::Round($sec / 60, 1); $j.items[0].minutes = $min; [IO.File]::WriteAllText($pl, ($j | ConvertTo-Json -Depth 6), $Utf8)
Row 'length from start to end' $(if ($min -le 13) { 'OK' } else { 'FAIL' }) "about $min min"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @($Reader, '--run', '@@ROUND@@') + $(if ($adm) { '--elevated' })
if ($DryRun) { exit (Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -DryRun) }
$opt = Join-Path $env:USERPROFILE 'Saved Games\DCS\Config\options.lua'; $keep = Join-Path $Out 'options.lua.before'; Copy-Item -LiteralPath $opt -Destination $keep
$tsv = Join-Path $Out 'boost-watch.tsv'; $stop = Join-Path $Out 'boost-watch.stop'; $log = Join-Path $env:LOCALAPPDATA 'DcsControl\boost\boost.log'
$w = Start-Process pwsh -WindowStyle Hidden -PassThru -ArgumentList '-NoProfile', '-NonInteractive', '-File', "`"$(Join-Path $Live 'boost-watch.ps1')`"", '-Out', "`"$tsv`"", '-Stop', "`"$stop`""
$rc = 1
try {
  $rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -AfterRig {
    param($Round) Start-Sleep -Seconds 25                    # two looks more, with DCS and the helper gone
    Copy-Item -LiteralPath $tsv -Destination $Round; Get-Content -LiteralPath $log -Tail 400 | Set-Content -LiteralPath (Join-Path $Round 'boost.log') -Encoding utf8
  }
} finally {
  New-Item -ItemType File -Force $stop | Out-Null; [void]$w.WaitForExit(30000)
  if (Get-Process DCS -ErrorAction SilentlyContinue) { Write-Host "DCS still runs: compare TINTED_VISOR in options.lua with $keep afterwards" }
  else {   # DCS writes its options at its end: only the visor's value is put back, as fly-r12-visor79.ps1 does
    $was = @(Select-String -LiteralPath $keep -Pattern '\["TINTED_VISOR"\]\s*=\s*\w+' | ForEach-Object { $_.Matches[0].Value }); $txt = [IO.File]::ReadAllText($opt); $n = $txt; $hit = @([regex]::Matches($txt, '\["TINTED_VISOR"\]\s*=\s*\w+'))
    if ($hit.Count -eq $was.Count) { for ($i = $hit.Count - 1; $i -ge 0; $i--) { $n = $n.Remove($hit[$i].Index, $hit[$i].Length).Insert($hit[$i].Index, $was[$i]) } }
    if ($n -ne $txt) { [IO.File]::WriteAllText($opt, $n, $Utf8); Write-Host 'options.lua: TINTED_VISOR put back' } else { Write-Host 'options.lua: TINTED_VISOR as found' }
  }
}
exit $rc
