#Requires -Version 7
# fly-r12-close082.ps1 (2026-12-26, written before any flight of it): the one closing flight of 0.8.2 on its final package, one DCS start with its mission, about 15 min from start to end. Rules: readout_close082.py.
# The question is the clean-up's: 34,000 lines of the engine module are gone, headers split, three layers built from whole files. Offline tests show that what is left is the same code; only DCS shows that the
# hooks still find its functions, that the levers come on, and that the picture is the same. Built from fly-r12-close080.ps1 (round 20261223-1827), fly-r12-beta3.ps1 (pictures) and fly-r12-panels.ps1.
# One start, because a start costs 5 min and a block 30 s:
#   F2 15, F1 10               the rig's usual beginning: before the mend 9 of 10 starts with it told DCS a wrong display time for 4 s and more (row told)
#   settle 25, parked 40 s     F-4E on the Germany ramp, frame generation Auto, DLSS 5, Quad Views. 1827: every lever at work 38 s after F1, but no line of empty items in parked: they are written every 5 s here
#   low 45 s, F10 15 s, F1     the camera at 250 m/s (empty items' list made again), the map and back
#   2X 35 s, + panels 45 s     2X by the app's own live change; then two quads of the rig's layer beside the Smoothness buffer (OFXR 0291: changed since Q81's GO, never flown)
#   3X 35 s, colour, Auto      3X and Auto by the app's live change; the colour mode to Fix and back
#   DLSS 5 off and on          with pictures (frame generation paused, head still)
#   mission restart, 20 s      by the rig's restart key (42 s in 1827)
#   module change              -NoSwap leaves it out: this package's module, beta 3's, this package's again under the running DCS, a picture of each: the same picture? and a hot reload with its clean stop
# No picture is taken after a start from the menu (DCS's sign-in window), hence --mission.
#   pwsh -NoProfile -File fly-r12-close082.ps1 -Trial <final package> -Commit <sha prefix> [-Reference <beta 3 package>] [-NoSwap] [-NrOnly] [-Rights pilot|new] [-PreflightOnly] [-DryRun] [-Force]
# -NrOnly: the DLSS 5 rows and the exit alone, one start of about 6 min.
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Reference = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\view-fixes\artifacts\release\DcsControl-0.8.2-beta3-win-x64',
  [switch]$NoSwap, [switch]$NrOnly, [ValidateSet('pilot', 'new')][string]$Rights = 'pilot', [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = 'close082'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_close082.py'; $Ext = Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua'; $Tap = Join-Path $Live 'ihadss\tapbin'
$Load = Join-Path $Live 'close080-load-0841.json'; $Panel = Join-Path $Live 'panels\layer\XR_APILAYER_RIG_panel.json'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit$(if ($NoSwap) { ', without the module change' }))"
Test-Machine $soft
$t = Test-Trial $Trial @('tree cull status: %s', 'empty items lever: on, move=%.0f m flight=%d ahead=', 'is a retired key')
$refPay = Join-Path $Reference 'files\components\dcsqvcull\DcsQvCullPayload.dll'
if (-not $NoSwap) { Row 'beta 3''s module for the comparison' $(if (Test-Path -LiteralPath $refPay) { 'OK' } else { 'FAIL' }) $refPay }
$has = { param([string]$Filter, [string]$Word) $w = (@($Word.ToCharArray()) -join "`0") + "`0"; [bool]@(Get-ChildItem -LiteralPath (Join-Path $Trial 'files') -Recurse -File -Filter $Filter -ErrorAction SilentlyContinue | Where-Object { $b = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)); $b.Contains($Word, [StringComparison]::Ordinal) -or $b.Contains($w, [StringComparison]::Ordinal) }).Count }
Row 'Quad Views says whose focus area it gets' $(if (& $has '*quad_views_foveated.dll' 'DCSVR focus views: DCS handed back') { 'OK' } else { 'FAIL' }) ''
Row 'DLSS 5 takes the game''s exposure' $(if (& $has 'CheekyFoveatedDLSSRuntime.dll' 'DLSS-NR exposure view=') { 'OK' } else { 'FAIL' }) ''
Row 'frame generation can be paused' $(if (& $has '*XRFrameBridge*.dll' 'native_frame_gen') { 'OK' } else { 'FAIL' }) ''
Row 'the buffer beside panels has its switch' $(if (& $has '*XRFrameBridge*.dll' 'pipelined_deep_hold_panels') { 'OK' } else { $soft }) 'OFXR 0291'
# The profile: 0841's (the load), every engine* setting as this package's default has it, and what the app would write for it (as fly-r12-close080.ps1).
$core = Join-Path $Trial 'files\DcsVr.Core.dll'; $dump = Join-Path $Out 'profile.json'; $eng = Join-Path $Out 'as-written-DcsQvCull.ini'; $fg = Join-Path $Out 'as-written-ofxr.ini'
$mine = $(try { $d = Get-Content -LiteralPath (Join-Path $env:LOCALAPPDATA 'DcsControl\draft.json') -Raw | ConvertFrom-Json; if ($d.profile) { $d.profile } else { $d } } catch { $null })
$adm = $Rights -eq 'pilot' -and $mine -and [bool]$mine.boostElevated
Row 'administrator rights of CPU Boost' $(if ($Rights -eq 'pilot' -and -not $mine) { 'FAIL' } else { 'OK' }) "$adm (-Rights $Rights)"
$on = [ordered]@{ engineOptimizations = $true; cpuBoost = $true; boostElevated = [bool]$adm; frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; frameGenFoveated = $true; frameGenDeepPipeline = $true; frameGenPipelinedDeepHold = $true
  quadViews = 'QuadViewsFoveated'; neuralRendering = $true; diagnosticRecorder = $true; diagnosticFrameRecords = $true; freeVram = $false; lowerMonitor = $false
  engineCpuOptInflate = $true; engineCpuOptTerrain = $true; engineCpuOptGroundRoutes = $true; engineCpuOptLowPowerPacer = $true; engineWaterSkip = $true; pupilShift = $true }   # on in the pilot's own beta 3 flight of 12-25 (pilot-beta3-20261225-1939), the reference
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
Row 'the colours of the module' $(if ((Get-Content -LiteralPath $eng -Raw -ErrorAction SilentlyContinue) -match '(?ms)^\[Color\][^\[]*?^\s*Mode=2\s*$') { 'OK' } else { $soft }) '[Color] Mode=2 (Enhanced)'
Test-Written 'hidden water skipped, as in the reference' $eng 'SkipHiddenWater' '3'
Test-Written 'a flow fence per eye' $fg 'flow_fence_per_eye' '1'
Test-Written 'the Smoothness buffer' $fg 'pipelined_deep_hold' '1'
Row 'no earlier CPU-set move left open' $(if (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'l1-cpusets.json')) { 'FAIL' } else { 'OK' }) 'l1-cpusets.json'

$still = 'mode=fixed;x=0;y=0'
function View([string]$W, [string]$L, [hashtable]$More = @{}) { $c = [ordered]@{ view = $W; mode = 'off' }; foreach ($k in $More.Keys) { $c[$k] = $More[$k] }; Step 'orbit' @{ cmd = $c; label = $L } }
function Wait([int]$S) { Step 'wait' @{ seconds = $S } }
function Ini([string]$Sec, [hashtable]$Set) { $o = [ordered]@{}; foreach ($k in $Set.Keys) { $o[$k] = [string]$Set[$k] }; Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = $Sec; set = $o } }
function Factor([int]$N) { Step 'liveapply' @{ set = [ordered]@{ frameGenFactor = $N } } }   # the app's own live change; 0 = Auto
function Shot([string]$Tag) { (Step 'mark' @{ label = "shot $Tag" }), (Step 'capture' @{ frames = 6; tag = $Tag; scale = 2; budget_mb = 700 }), (Wait 5) }
# The pilot's own key (Ctrl+Shift+F12, DCSVR_NR_HOTKEY=123:5 in launch.json). NrEnabled in the ini is a value for the next start, by design (round 20261226-0800).
function Nr([string]$V) { (Step 'mark' @{ label = "DLSS 5 $V" }), (Step 'key' @{ vk = 123; mods = @(17, 16) }), (Wait 8) }
$mod = Join-Path $Live "engine-$Item\payload\DcsQvCullPayload.dll"
function Swap([string]$L, [string]$Src) { (Step 'mark' @{ label = $L }), (Step 'sidescript' @{ script = '@@LIVE@@\swap-payload.ps1'; name = "$($L -replace ' ', '-').txt"; seconds = 10; args = [pscustomobject]@{ Source = $Src; Target = $mod } }), (Wait 45) }
$paused = @(Step 'mark' @{ label = 'paused' }) + @(Ini 'ofxr' @{ native_frame_gen = 1 }) + @(Wait 5) + @(Shot 'nr_on1') + @(Nr '0') + @(Shot 'nr_off') + @(Nr '1') + @(Shot 'nr_on2') + @(Ini 'ofxr' @{ native_frame_gen = 0 })
$dist = 2400; $el = 3; $rate = [Math]::Round(250 / ($dist * [Math]::Cos($el * [Math]::PI / 180)) * 180 / [Math]::PI, 4)
$st = @(Lead) + @(Mark 'settle' 25) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_close082.py' }) + @(Mark 'parked' 40)
$st += @(Step 'orbit' @{ cmd = [ordered]@{ view = 'free'; mode = 'setpos'; az0 = 0; rate = $rate; el = $el; dist = $dist }; label = 'low and fast' }) + @(Mark 'low' 45)
$st += @(KeyStep 'Log' @{ PerfIntervalSec = '20' }) + @(View 'none' 'F10' @{ once = '15' }) + @(Mark 'map' 15) + @(KeyStep 'Log' @{ PerfIntervalSec = '2' }) + @(View 'cockpit' 'F1')   # F10 writes no perf line (as close080)
$st += @(Factor 2) + @(Mark 'at 2x' 35) + @(Ini 'rig' @{ panels = 1 }) + @(Mark 'panels' 45) + @(Ini 'rig' @{ panels = 0 })
$st += @(Factor 3) + @(Mark 'at 3x' 35)
$st += @(Step 'mark' @{ label = 'colour live' }) + @(KeyStep 'Color' @{ Mode = 1 }) + @(Wait 6) + @(KeyStep 'Color' @{ Mode = 2 }) + @(Wait 6) + @(Factor 0)
$st += $paused
$st += @(Step 'mark' @{ label = 'restart' }) + @(Step 'restart' @{ label = 'again'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }) + @(Mark 'settle 2' 30) + @(Mark 'second' 20)
if (-not $NoSwap) { $st += @(Ini 'ofxr' @{ native_frame_gen = 1 }) + @(Wait 5) + @(Shot 'pay_a1') + @(Swap 'swap to beta 3' $refPay) + @(Shot 'pay_b') + @(Swap 'swap back' $t.Payload) + @(Shot 'pay_a2') }
if ($NrOnly) { $NoSwap = $true; $st = @(Lead) + @(Mark 'settle' 25) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_close082.py' }) + @(Mark 'parked' 20) + $paused }
$st += @(Step 'mark' @{ label = 'end' })
$arm = New-Arm 'all' $Ramp $st $prof 60
foreach ($x in @{ simHead = $still; simGaze = $still; simHeadBase = 'origin'; cheekyIni = [pscustomobject]@{ NrEnabled = '1' }; tapEnv = [pscustomobject]@{ DCSC_RIG_EXT = $Ext; RIGTAP_CAPTURE_MIN_DPS = '0' } }.GetEnumerator()) { $arm | Add-Member -NotePropertyName $x.Key -NotePropertyValue $x.Value -Force }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '5' }; D3D = [ordered]@{ EmptyItemSkipLogSec = '5' } }
$s = New-Scenario $Item 'The closing flight of 0.8.2: the cleaned-up package behaves as beta 3 does: hooks, levers, colours, DLSS 5, 2X, 3X, Auto, Quad Views, views, a mission restart, live changes, a module change, the exit and the picture (readout_close082.py).' `
  'Any gain; how it looks in a headset that is worn; long sessions; other maps and aircraft.' @($arm) $pre @('1 DCS start with its mission, 1 F10 visit, 1 mission restart', 'pictures of the headset image, kept on this PC', "the DLSS 5 key (Ctrl+Shift+F12) pressed twice, with DCS in front", $(if (-not $NoSwap) { "the engine module changed twice while DCS runs (this flight's own copy)" } else { 'no module change' }), "0841's settings with the package")
foreach ($k in $prof.Keys) { if ($k -notlike 'engineDev*') { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force } }
$s | Add-Member -NotePropertyName boostAsProfile -NotePropertyValue $true -Force
$s | Add-Member -NotePropertyName maxDiskMb -NotePropertyValue 9000 -Force
$s | Add-Member -NotePropertyName layerInsert -NotePropertyValue @([pscustomobject]@{ manifest = $Panel; before = 'XR_APILAYER_DCSVR_pupil_shift' }) -Force
$rig = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
Row 'the rig can start the helper as the profile says' $(if (Select-String -LiteralPath $rig -SimpleMatch '$Sc.boostAsProfile' -Quiet) { 'OK' } else { 'FAIL' }) 'boostAsProfile'
Row 'the rig can add the panel layer' $(if (Select-String -LiteralPath $rig -SimpleMatch '$Sc.layerInsert' -Quiet) { 'OK' } else { 'FAIL' }) 'layerInsert'
Row 'capture layer' $(if (Test-Path (Join-Path $Tap 'XR_APILAYER_RIG_capture.dll')) { 'OK' } else { 'FAIL' }) $Tap
Test-Tools @{ 'F-4E mission' = $Ramp; 'rig extension' = $Ext; 'load profile' = $Load; 'panel layer' = $Panel; 'swap-payload.ps1' = (Join-Path $Live 'swap-payload.ps1'); 'boost-watch.ps1' = (Join-Path $Live 'boost-watch.ps1'); 'known warnings' = (Join-Path $Live 'close082-known.json') } `
  @('readout_close082.py', 'readout_close080.py', 'readout_soak080.py', 'readout_fgfence2.py', 'readout_beta3.py', 'told_time.py') @('restart', 'orbit', 'engineini', 'copyini', 'key', 'liveapply', 'sidescript', 'watchdog', 'capture')
$self = & py -3 -I -X utf8 $Reader --selftest 2>&1 | Out-String; Row 'reader self-test' $(if ($LASTEXITCODE) { 'FAIL' } else { 'OK' }) $self.Trim()
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
$j = Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json; $j.items[0] | Add-Member -NotePropertyName tapDir -NotePropertyValue $Tap -Force
# measured (fly-r12-close080.ps1): 104 s from the rig's start to FLY with --mission, 80 s from DCS's close to the profile put back; 15 s to the first step, about 2 s a step, 15 s behind the last; a restart 42 s and 15 s more
$sec = 104 + 15 + [int](@($st | Where-Object do -eq 'wait') | Measure-Object seconds -Sum).Sum + 2 * @($st | Where-Object do -ne 'mark').Count + 57 + 15 + 80 + 25
$min = [Math]::Round($sec / 60, 1); $j.items[0].minutes = $min; [IO.File]::WriteAllText($pl, ($j | ConvertTo-Json -Depth 6), $Utf8)
Row 'length from start to end' $(if ($min -le 17) { 'OK' } else { 'FAIL' }) "about $min min"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @('-X', 'utf8', $Reader, '--run', '@@ROUND@@') + $(if ($adm) { '--elevated' }) + $(if ($NrOnly) { '--rows', 'crash,checks,dlss5' })
if ($DryRun) { exit (Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -DryRun) }
$tsv = Join-Path $Out 'boost-watch.tsv'; $stop = Join-Path $Out 'boost-watch.stop'; $log = Join-Path $env:LOCALAPPDATA 'DcsControl\boost\boost.log'
$w = Start-Process pwsh -WindowStyle Hidden -PassThru -ArgumentList '-NoProfile', '-NonInteractive', '-File', "`"$(Join-Path $Live 'boost-watch.ps1')`"", '-Out', "`"$tsv`"", '-Stop', "`"$stop`""
$rc = 1
try {
  $rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -AfterRig {
    param($Round) Start-Sleep -Seconds 25                    # two looks more, with DCS and the helper gone
    Copy-Item -LiteralPath $t.Payload -Destination $mod -Force   # the receipt names the module that flew: this package's, whatever was changed last
    Copy-Item -LiteralPath $tsv -Destination $Round; Get-Content -LiteralPath $log -Tail 400 | Set-Content -LiteralPath (Join-Path $Round 'boost.log') -Encoding utf8
  }
} finally {
  New-Item -ItemType File -Force $stop | Out-Null; [void]$w.WaitForExit(30000)
  if (-not (Get-Process DCS -ErrorAction SilentlyContinue)) { Copy-Item -LiteralPath $t.Payload -Destination $mod -Force -ErrorAction SilentlyContinue }   # whatever a broken-off flight left there
}
exit $rc
