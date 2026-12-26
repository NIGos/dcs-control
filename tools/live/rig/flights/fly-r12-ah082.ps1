#Requires -Version 7
# fly-r12-ah082.ps1 (2026-12-26, written before any flight of it): three short starts for what was mended behind beta 3, two in the AH-64D, one in the F-4E. Rules and the numbers before the mend: readout_ah082.py.
#   -Kind fg2x      Quad Views and foveated frame generation fixed at 2X, DLSS 5, the head turning for 65 s: images refused at the graphics card's limit (S1), focus views without Far depth (F3). About 5.5 min
#   -Kind native4   Pimax's own Quad Views, 2X, the head turning: which eye's data the right focus image takes (BFE-1, BFE-2), by the log and by pictures of generated images. About 5.5 min
#   -Kind fsr       Foveated Super Resolution alone (stereo, no DLSS 5, no Quad Views, frame generation off) with the package's own Cheeky, and one mission restart: does it run, and is the finished mission's private DLSS
#                   memory given back (e34b4c13, c732f972)? F-4E ramp, the head still. 3.5 min in the cockpit, about 7 from start to end
# Scene, profile and head program are those of the stored starts that show the first two (fly-r12-close080.ps1 -Part ah64, round 20261224-0422); close082's F-4E does not reach the card's limit at 2X.
# 65 s of turning hold one whole interval of the engine's Far depth lines (30.4 s) wherever they fall. Start with --mission: pictures are taken.
#   pwsh -NoProfile -File fly-r12-ah082.ps1 -Kind fg2x|native4|fsr -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][ValidateSet('fg2x', 'native4', 'fsr')][string]$Kind, [Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = $Kind; $native = $Kind -eq 'native4'; $fsr = $Kind -eq 'fsr'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_ah082.py'; $Ext = Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua'; $Tap = Join-Path $Live 'ihadss\tapbin'
$Ah = Join-Path $Main 'artifacts\dual-camera-review\live\missions\qvbench_dcam_ah64gnd.miz'; $Load = Join-Path $Live 'close080-load-0841.json'
Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial $(if ($fsr) { @('vram: DCS uses ') } else { @('far depth: skipped: ') })
# The profile: 0841's (the load), every engine* setting as this package's default has it, and what the app would write for it (as fly-r12-close080.ps1).
$core = Join-Path $Trial 'files\DcsVr.Core.dll'; $dump = Join-Path $Out 'profile.json'; $fg = Join-Path $Out $(if ($fsr) { 'as-written-cheeky.ini' } else { 'as-written-ofxr.ini' })
$on = [ordered]@{ engineOptimizations = $true; cpuBoost = $false; boostElevated = $false; frameGen = 'Nvidia'; frameGenFactor = 2; frameGenAdaptiveCadence = $false; frameGenFoveated = -not $native; frameGenHelmetSymbols = 'Best'
  quadViews = $(if ($native) { 'PimaxNative' } else { 'QuadViewsFoveated' }); neuralRendering = -not $native; diagnosticRecorder = $true; diagnosticFrameRecords = $true; freeVram = $false; lowerMonitor = $false }
if ($fsr) { foreach ($x in @{ frameGen = 'Off'; frameGenFoveated = $false; quadViews = 'None'; quadFocusAdapter = $false; neuralRendering = $false; foveatedDlss = $true; diagnosticRecorder = $false; diagnosticFrameRecords = $false }.GetEnumerator()) { $on[$x.Key] = $x.Value } }
$ps = @"
`$ErrorActionPreference = 'Stop'; Add-Type -Path '$core'
`$n = [DcsVr.Core.JsonData]::ProfileNode([DcsVr.Core.VrProfile]::new()).ToJsonString() | ConvertFrom-Json
`$l = Get-Content -LiteralPath '$Load' -Raw | ConvertFrom-Json; if (`$l.profile) { `$l = `$l.profile }
foreach (`$x in `$l.PSObject.Properties) { if (`$x.Name -notmatch '^(engine|uses|id$|name$|schemaVersion$|developerOptions$)' -and `$n.PSObject.Properties[`$x.Name]) { `$n.(`$x.Name) = `$x.Value } }
foreach (`$x in ('$($on | ConvertTo-Json -Compress)' | ConvertFrom-Json).PSObject.Properties) { `$n.(`$x.Name) = `$x.Value }
`$j = `$n | ConvertTo-Json -Depth 20; [IO.File]::WriteAllText('$dump', `$j)
`$p = [DcsVr.Core.JsonData]::Deserialize[DcsVr.Core.VrProfile](`$j)
$(if ($fsr) { "[IO.File]::WriteAllText('$fg', [DcsVr.Core.ConfigurationWriters]::Cheeky(`$p))
`$r = [DcsVr.Core.ProfileValidation]::ResolveFeatures(`$p); `$e = @([DcsVr.Core.ProfileValidation]::Validate(`$r, `$null, `$false) | Where-Object { `$_.Severity -eq 'Error' } | ForEach-Object Code)
[IO.File]::WriteAllText('$dump.allowed', ((@(`$r.UsesFoveatedDlss, `$r.NeuralRendering, `$r.QuadViews, `$r.FrameGen) -join ' ') + ' ' + (`$e -join ',')).Trim())" } else { "[IO.File]::WriteAllText('$fg', [DcsVr.Core.ConfigurationWriters]::Ofxr(`$p, `$null))" })
"@
$said = (& pwsh -NoProfile -Command $ps 2>&1 | Out-String).Trim()
$def = $(try { Get-Content -LiteralPath $dump -Raw | ConvertFrom-Json } catch { $null })
Row 'profile: load of 0841, levers of the package' $(if ($def -and (Test-Path -LiteralPath $fg)) { 'OK' } else { 'FAIL' }) $(if ($def) { "$(@($def.PSObject.Properties).Count) settings" } else { $said })
$prof = @{}; if ($def) { foreach ($p in $def.PSObject.Properties) { if ($p.Name -notin 'id', 'name', 'schemaVersion', 'developerOptions', 'engineDevMode', 'engineDevPayloadPath', 'engineDevIniPath' -and $p.Name -notlike 'uses*') { $prof[$p.Name] = $p.Value } } }
if ($prof.foveaSource -eq 'PimaxPlay') { foreach ($k in 'quadFocusScale', 'peripheralScale', 'foveaWidth', 'foveaHeight') { $prof.Remove($k) } }   # no effect then (New-Arm refuses them)
$ini = $(if (Test-Path -LiteralPath $fg) { Get-Content -LiteralPath $fg -Raw } else { '' })
$keys = $(if ($fsr) { [ordered]@{ Enabled = '1'; NrEnabled = '0'; D3D11D3D12Transport = '0'; PeripheralDlaa = '1' } } else { [ordered]@{ cockpit_mask = '1'; hud_symbology = '1'; triple_frame_gen = '0'; adaptive_frame_gen = '0'; foveated_layers = $(if ($native) { '0' } else { '1' }) } }); if ($Kind -eq 'fg2x') { $keys.flow_fence_per_eye = '1' }
foreach ($x in $keys.Keys) {
  $m = [regex]::Match($ini, "(?m)^\s*$x=(.*?)\s*$"); $v = $(if ($m.Success) { $m.Groups[1].Value } else { 'not written' }); Row "the app writes $x" $(if ($v -eq $keys[$x] -or ($keys[$x] -eq '0' -and -not $m.Success)) { 'OK' } else { $soft }) "$v, want $($keys[$x])" }
if ($fsr) {
  $a = $(try { (Get-Content -LiteralPath "$dump.allowed" -Raw).Trim() } catch { "not asked: $said" }); Row 'the app allows this profile and keeps it' $(if ($a -eq 'True False None Off') { 'OK' } else { 'FAIL' }) "Foveated Super Resolution, DLSS 5, Quad Views, frame generation: $a"
  # Until 0.8.1 this profile got Cheeky's released files, and our own build kept the focus DLSS on this path. No line of a log names either, only the package's commit does
  foreach ($x in @(@('e34b4c13', 'this profile gets our build of Cheeky'), @('c732f972', 'the private focus DLSS is given back'))) { & git -C $Main merge-base --is-ancestor $x[0] $Commit 2>$null; Row $x[1] $(if ($LASTEXITCODE) { $soft } else { 'OK' }) "$($x[0]) $(if ($LASTEXITCODE) { 'is NOT in' } else { 'is in' }) $Commit" }
  $rt = Join-Path $Trial 'files\components\cheeky-focus\CheekyFoveatedDLSS\CheekyFoveatedDLSSRuntime.dll'
  Row 'our Cheeky writes what the reader reads' $(if ((Test-Path -LiteralPath $rt) -and [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($rt)).Contains('FEATURE_IDLE released private resources', [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) $rt
}
if ($Kind -eq 'fg2x') { Row 'Far depth on' $(if ($prof.farDepth) { 'OK' } else { 'FAIL' }) 'the load''s farDepth' }
$dll = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter 'XR_APILAYER_XRFrameBridge*.dll' -ErrorAction SilentlyContinue)
if ($native) { $w = (@('hud_capture'.ToCharArray()) -join "`0") + "`0"; Row 'frame generation can name the eye (hud_capture)' $(if (@($dll | Where-Object { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)).Contains($w, [StringComparison]::Ordinal) }).Count) { 'OK' } else { 'FAIL' }) "$($dll.Count) DLL(s)" }

# head turns: a triangle of +-30 deg, 75 deg/s and 20 deg/s (as 0422 and fly-r12-monocle.ps1)
function Turn([string]$Name, [double]$Quarter) {
  $f = [IO.Path]::GetFullPath((Join-Path $Out "$Name.csv")); if ($f -match '[^\x20-\x7e]|;') { throw 'Replay path must be ASCII without semicolons' }
  [IO.File]::WriteAllLines($f, [string[]]@(0..4 | ForEach-Object { "$(($_ * $Quarter).ToString([cultureinfo]::InvariantCulture)),$((0, 30, 0, -30, 0)[$_]),0,1" }), [Text.Encoding]::ASCII); "mode=replay;file=$f;loop=1" }
$fast = Turn 'yaw-fast' 0.4; $slow = Turn 'yaw-slow' 1.5; $still = 'mode=fixed;x=0;y=0'
function Head([string]$P) { Step 'simhead' @{ program = $P } }
# The focus images almost whole at half size (views 2 and 3 take 'crop'); of the wide ones a stamp: 0.6 GB for 24 images
function Burst([string]$Tag) { (Step 'capture' @{ frames = 24; tag = $Tag; scale = 2; crop = '0.12,0.12,0.88,0.88'; window0 = '-0.01,0.01,0.01,-0.01'; window1 = '-0.01,0.01,0.01,-0.01'; budget_mb = 1500 }), (Step 'wait' @{ seconds = 9 }) }
# George's menu (default LCtrl+V; the pilot has no bindings of his own for the AH-64D), 2026-12-26: round 1714 pressed it with the rig's 'key' step, which sends scan code 0. DCS reads the scan code: no menu, no line of the
# engine about one (20261212-0742 the same: its Pause key did not stop the model time). The 'recenter' step presses any key by name with its scan code, 90 ms (0.5 s and more is another command); the rig's log calls it a recenter.
# One press only: a second would close the menu. First the head still (one clean picture), then turning slowly: Pimax's own focus area does not follow the simulated gaze (the runtime asks its own eye tracker), but in 1714
# it kept its place in the world while the simulated head turned, so it moves over the head-fixed menu. The menu stays open 40 s and more: the engine counts it every 30 s.
function George { (Mark 'george menu' 1), (Step 'recenter' @{ key = 'V'; mods = @('LCtrl'); taps = 1 }), (Step 'simgaze' @{ program = 'mode=targets;targets=0,0|12,3|-10,-4|4,-8|-14,2|8,6;dwell_ms=700' }), (Step 'wait' @{ seconds = 6 }), (Burst 'native_george'),
  (Head $slow), (Step 'wait' @{ seconds = 3 }), (Burst 'native_georgeturn'), (Step 'wait' @{ seconds = 8 }), (Step 'simgaze' @{ program = $still }) | ForEach-Object { $_ } }
$st = @(Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }) + @(Mark 'settle' $(if ($fsr) { 20 } else { 25 })) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_ah082.py' })
if ($fsr) { $st += @(Mark 'mission 1' 40) + @(Step 'mark' @{ label = 'restart' }) + @(Step 'restart' @{ label = 'again'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }) + @(Mark 'settle 2' 20) + @(Mark 'mission 2' 40) }
else { $st += @(Head $fast) + $(if ($native) { @(Mark 'turn native' 25) + @(Burst 'native_fast') + @(Head $slow) + @(Step 'wait' @{ seconds = 3 }) + @(Burst 'native_slow') + @(Head $still) + @(George) } else { Mark 'turn 2x' 65 }) }
$st += @(Step 'mark' @{ label = 'end' }) + @(if (-not $fsr) { Head $still })
$arm = $(if ($fsr) { New-Arm 'f4' $Ramp $st $prof 60 } else { New-Arm 'ah64' $Ah $st $prof 20 })
foreach ($x in @{ simHead = $still; simGaze = $still; simHeadBase = 'origin'; tapEnv = [pscustomobject]@{ DCSC_RIG_EXT = $Ext; RIGTAP_CAPTURE_MIN_DPS = '0' } }.GetEnumerator()) { $arm | Add-Member -NotePropertyName $x.Key -NotePropertyValue $x.Value -Force }
if ($fsr) { $arm | Add-Member -NotePropertyName cheekyIni -NotePropertyValue ([pscustomobject]@{ NrEnabled = '0' }) -Force }   # as the app writes it: only then does the rig keep a copy of Cheeky's settings as flown
if ($native) { $arm | Add-Member -NotePropertyName diagnostics -NotePropertyValue ([pscustomobject]@{ hud_capture = '400' }) -Force }   # at most two sets a second and eye; 40 of them were 1 MB (20261204-0632)
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = $(if ($fsr) { '5' } else { '10' }); StatsIntervalSec = '5' } }
$s = $(if ($native) { New-Scenario $Item 'Pimax''s own Quad Views with generated images: the right focus image takes the right eye''s data, the helmet symbols are whole (readout_ah082.py).' 'Any gain; how it looks to the pilot; the bundled Quad Views; other aircraft.' @($arm) $pre @('1 DCS start with its mission', 'pictures of the headset image, kept on this PC') 'normal' }
  elseif ($fsr) { New-Scenario $Item 'Foveated Super Resolution alone runs on the package''s own Cheeky, and the finished mission''s private DLSS memory is given back at a mission restart (readout_ah082.py).' 'Any gain; how it looks; the total of the video memory from one mission to the next (it moves by GB by itself).' @($arm) $pre @('1 DCS start with its mission, 1 mission restart') 'normal' }
  else { New-Scenario $Item 'Foveated frame generation at 2X at the graphics card''s limit: images refused as busy; focus views without Far depth while the head turns (readout_ah082.py).' 'Any gain; how it looks; 3X and Auto; other scenes.' @($arm) $pre @('1 DCS start with its mission') 'normal' })
foreach ($k in $prof.Keys) { if ($k -notlike 'engineDev*') { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force } }
$s | Add-Member -NotePropertyName maxDiskMb -NotePropertyValue 9000 -Force
if ($native) { Row 'the rig passes a crop on' $(if (Select-String -LiteralPath (Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1') -SimpleMatch "'crop'" -Quiet) { 'OK' } else { 'FAIL' }) '' }
Row 'capture layer' $(if (Test-Path (Join-Path $Tap 'XR_APILAYER_RIG_capture.dll')) { 'OK' } else { 'FAIL' }) $Tap
Test-Tools @{ 'mission' = $arm.mission; 'rig extension' = $Ext; 'load profile' = $Load; 'known warnings' = (Join-Path $Live 'close082-known.json') } @('readout_ah082.py', 'readout_close082.py', 'readout_close080.py', 'readout_fgfence2.py', 'readout_block2.py') $(if ($fsr) { @('orbit', 'watchdog', 'restart') } else { @('orbit', 'watchdog', 'simhead', 'capture') })
$self = & py -3 -I -X utf8 $Reader --selftest 2>&1 | Out-String; Row 'reader self-test' $(if ($LASTEXITCODE) { 'FAIL' } else { 'OK' }) $self.Trim()
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
$j = Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json; $j.items[0] | Add-Member -NotePropertyName tapDir -NotePropertyValue $Tap -Force
# the library allows input for 'key' steps only; without it the rig skips 'recenter'
if ($native) { $j.items[0].allowInput = $true; Row 'George''s menu key' $(if (@($st | Where-Object { $_.do -eq 'recenter' -and $_.key -eq 'V' }).Count -eq 1 -and (Select-String -LiteralPath (Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1') -SimpleMatch 'Key = [string]$A.key; Mods' -Quiet)) { 'OK' } else { 'FAIL' }) 'LCtrl+V with its scan code, by the rig''s recenter step; allowInput on' }
# as fly-r12-close082.ps1: 104 s to FLY, 15 s to the first step, about 2 s a step, a restart 57 s, 15 s behind the last, 80 s and 25 s to the end
$sec = 104 + 15 + [int](@($st | Where-Object do -eq 'wait') | Measure-Object seconds -Sum).Sum + 2 * @($st | Where-Object { $_.do -notin 'mark', 'wait' }).Count + 57 * @($st | Where-Object do -eq 'restart').Count + 15 + 80 + 25
$min = [Math]::Round($sec / 60, 1); $j.items[0].minutes = $min; [IO.File]::WriteAllText($pl, ($j | ConvertTo-Json -Depth 6), $Utf8)
Row 'length from start to end' $(if ($min -le $(if ($fsr) { 7.5 } else { 7 })) { 'OK' } else { 'FAIL' }) "about $min min"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @('-X', 'utf8', $Reader, '--kind', $Kind, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
