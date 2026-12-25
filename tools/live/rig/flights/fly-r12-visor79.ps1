#Requires -Version 7
# fly-r12-visor79.ps1 (2026-12-23, GitHub #79, written before any flight of it). Two questions in one round, F-4E hot on the ramp in Kola (it stays put: no unflown aircraft):
#   A. does the tinted visor itself go wrong in DCS's four views, without frame generation; B. is it frame generation, and does the fixed engine end it.
#   old     Quad Views, the engine of 0.8 without the fix (visor79\engine-old):   tint off then on; still and turning head; 2X and Native (generation paused, live)
#   new     the same with the fixed engine (visor79\engine-new)
#   stereo  the reference without Quad Views, fixed engine, Native: tint off then on
#   ah64    a helmet display's own symbols with the fixed engine, AH-64D on its pad, Best at 2X, 2 minutes: nothing taken for an overlay, the symbols still exported
# In each state: SymbologyTrace (all of DCS's views before and after its overlays, by DCS's own targets) and bursts of the composed picture. The visor and its tint are the F-4E's own commands
# (rig_visor79.lua): the DCS option (off for the owner) is not used; options.lua is hashed and put back in any case. Rules in read_visor79.py.
# Pimax's native Quad Views with nothing of ours CANNOT be captured by this rig: DCS then submits D3D11 images and the capture layer reads D3D12 only (OFXR's); without our module there is no trace
# and no autostart. By eye, 3 minutes: DCS Control closed, Stock DCS restored in it; Quad Views on in Pimax Play; DCS started from Steam with OpenXR and VR.openxr_quadView on; F-4E Kola Hot Start,
# Helmet Visor Tint Effect toggled with its key, visor down, head turns.
#   pwsh -NoProfile -File fly-r12-visor79.ps1 -Trial <package> -Commit <sha prefix> [-Arms old,new,stereo,ah64] [-PreflightOnly] [-DryRun]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Fixed = (Join-Path $PSScriptRoot 'visor79\engine-new\DcsQvCullPayload.dll'), [string]$Old = (Join-Path $PSScriptRoot 'visor79\engine-old\DcsQvCullPayload.dll'), [string[]]$Arms = @('old', 'new', 'stereo', 'ah64'), [switch]$PreflightOnly, [switch]$DryRun)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$Arms = @($Arms | ForEach-Object { $_ -split ',' }); $R12Commit = $Commit; $Item = 'visor79'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$V = Join-Path $Live 'visor79'; $Mis = Join-Path $V 'kola_f4e_hot.miz'; $Ext = Join-Path $V 'rig_visor79.lua'; $Tap = Join-Path $Live 'ihadss\tapbin'; $Reader = Join-Path $V 'read_visor79.py'
$yaw = [IO.Path]::GetFullPath((Join-Path $Out 'yaw-turn.csv')); if ($yaw -match '[^\x20-\x7e]|;') { throw 'Replay path must be ASCII without semicolons' }
[IO.File]::WriteAllLines($yaw, [string[]]@('0,0,0,1', '0.4,30,0,1', '0.8,0,0,1', '1.2,-30,0,1', '1.6,0,0,1'), [Text.Encoding]::ASCII)
$turn = "mode=replay;file=$yaw;loop=1"; $still = 'mode=fixed;x=0;y=0'
$script:frames = 1
function Visor([int]$On) { (Step 'orbit' @{ cmd = [ordered]@{ view = 'none'; mode = 'off'; visor = "$On"; tint = "$On" }; label = "visor $On" }), (Step 'wait' @{ seconds = 6 }) }
function Trace([string]$Tag, [int]$Views) {   # a session starts when the number of frames changes: 1, 2, 1, 2 ...
  $script:frames = 3 - $script:frames
  (Step 'mark' @{ label = "trace $Tag" }), (KeyStep 'Perception' @{ SymbologyTraceViews = $Views; SymbologyTrace = $script:frames }), (Step 'wait' @{ seconds = 6 })
}
function Burst([string]$Tag) { $w = '-0.6,0.6,0.55,-0.55'; $s = '-0.02,0.02,0.02,-0.02'
  (Step 'mark' @{ label = "burst $Tag" }), (Step 'capture' @{ frames = 24; tag = $Tag; window0 = $s; window1 = $w; budget_mb = 700 }), (Step 'wait' @{ seconds = 5 }) }
function Native([int]$On) { (Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ native_frame_gen = "$On" } }), (Step 'wait' @{ seconds = 4 }) }
function State([string]$P, [int]$Views, [bool]$Fg) {
  @(Step 'simhead' @{ program = $still }) + @(Step 'wait' @{ seconds = 3 }) + @(Trace "${P}_still" $Views) + @(Step 'simhead' @{ program = $turn }) + @(Step 'wait' @{ seconds = 3 }) + @(Trace "${P}_turn" $Views) +
  $(if ($Fg) { @(Burst "${P}_2x") + @(Native 1) + @(Burst "${P}_native") + @(Native 0) } else { @(Burst "${P}_native") }) + @(Step 'simhead' @{ program = $still })
}
function Flow([int]$Views, [bool]$Fg) {
  $script:frames = 1
  @(Lead) + @(Mark 'settle' 10) + $(if (-not $Fg) { @(Native 1) }) + @(Visor 0) + @(State 'off' $Views $Fg) + @(Visor 1) + @(State 'on' $Views $Fg) +
  @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\visor79\early_visor79.py' }) + @(Visor 0) + @(Step 'sidescript' @{ script = '@@LIVE@@\visor79\move-traces.ps1'; name = 'traces'; seconds = 20; args = [ordered]@{} }) + @(Mark 'end' 22)
}
$fg = @{ engineOptimizations = $true; frameGen = 'Nvidia'; frameGenFactor = 2; fpsLimit = 'Custom'; renderedFpsCap = 45; frameGenHelmetSymbols = 'Best'; quadViews = 'QuadViewsFoveated' }
$new = @{ engineDevPayloadPath = $Fixed }
$Ah = Join-Path $Main 'artifacts\dual-camera-review\live\missions\qvbench_dcam_ah64gnd.miz'
$ah64 = @(Lead) + @(Mark 'settle' 10) + @(Step 'simhead' @{ program = $turn }) + @(Step 'wait' @{ seconds = 5 }) + @(Burst 'hel_2x') + @(Native 1) + @(Burst 'hel_native') + @(Native 0) +
  @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\visor79\early_visor79.py' }) + @(Step 'wait' @{ seconds = 40 }) + @(Step 'simhead' @{ program = $still }) + @(Mark 'end' 8)
$all = [ordered]@{ old = New-Arm 'old' $Mis (Flow 15 $true) ($fg + @{ engineDevPayloadPath = $Old }) 10; new = New-Arm 'new' $Mis (Flow 15 $true) ($fg + $new) 10
  stereo = New-Arm 'stereo' $Mis (Flow 1 $false) (($fg + $new).Clone()) 10; ah64 = New-Arm 'ah64' $Ah $ah64 ($fg + $new) 10 }
$all.stereo.profileOverrides.quadViews = 'None'
$list = @(foreach ($n in $Arms) { if (-not $all.Contains($n)) { throw "no arm $n" }; $all[$n] })
foreach ($a in $list) {
  foreach ($k in 'simHead', 'simGaze') { $a | Add-Member -NotePropertyName $k -NotePropertyValue $still -Force }
  $a | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
  $a | Add-Member -NotePropertyName tapEnv -NotePropertyValue ([pscustomobject]@{ DCSC_RIG_EXT = $Ext; RIGTAP_CAPTURE_MIN_DPS = '0' }) -Force
}
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; StatsIntervalSec = '5' }; Perception = [ordered]@{ SymbologyTrace = '0'; SymbologyTraceViews = '0'; SymbologyTraceSegments = '0' } }
$s = New-Scenario $Item 'GitHub #79: the F-4E tinted visor in DCS''s views without frame generation, and through frame generation with the old and the fixed engine (read_visor79.py).' `
  'Pimax native Quad Views with nothing of ours; what the compositor shows; F-14.' $list $pre @("$($list.Count) DCS starts", 'profile copy: 2X, 45 fps', 'the module''s dev ini: SymbologyTrace')
$s.maxDiskMb = 9000
Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$has = (Test-Path -LiteralPath $Fixed) -and [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($Fixed)).Contains('a helmet indicator tints the view', [StringComparison]::Ordinal)
$oldHas = -not (Test-Path -LiteralPath $Old) -or [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($Old)).Contains('a helmet indicator tints the view', [StringComparison]::Ordinal)
Row 'fixed engine has the fix' $(if ($has) { 'OK' } else { 'FAIL' }) $Fixed
Row 'the old engine is there and has not' $(if ($oldHas) { 'FAIL' } else { 'OK' }) $Old
Row 'capture layer' $(if (Test-Path (Join-Path $Tap 'XR_APILAYER_RIG_capture.dll')) { 'OK' } else { 'FAIL' }) $Tap
Test-Tools @{ 'mission' = $Mis; 'AH-64D mission' = $Ah; 'rig extension' = $Ext; 'reader' = $Reader; 'early check' = (Join-Path $V 'early_visor79.py'); 'trace mover' = (Join-Path $V 'move-traces.ps1') } @('early_generic.py') @('simhead', 'capture', 'copyini', 'engineini', 'sidescript')
$self = & py -3 -I $Reader --selftest 2>&1 | Out-String; Row 'reader self-test' $(if ($LASTEXITCODE) { 'FAIL' } else { 'OK' }) $self.Trim()
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
$j = Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json; $j.items[0] | Add-Member -NotePropertyName tapDir -NotePropertyValue $Tap -Force; [IO.File]::WriteAllText($pl, ($j | ConvertTo-Json -Depth 6), $Utf8)
$opt = Join-Path $env:USERPROFILE 'Saved Games\DCS\Config\options.lua'; $tv = @(Select-String -LiteralPath $opt -Pattern '\["TINTED_VISOR"\]\s*=\s*(\w+)' | ForEach-Object { $_.Matches[0].Groups[1].Value })
Row 'the owner''s TINTED_VISOR' 'INFO' "$($tv -join ', ') (not used by this flight)"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
if ($DryRun) { exit (Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun) }
$left = Join-Path $Live 'engine-visor79\sym_trace'; if (Test-Path -LiteralPath $left) { Move-Item -LiteralPath $left -Destination (Join-Path $Out 'sym_trace-left-over') }
$keep = Join-Path $Out 'options.lua.before'; Copy-Item -LiteralPath $opt -Destination $keep
$rc = 1
try { $rc = Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--run', '@@ROUND@@') "readout-$Item.json" }
finally {
  if (-not (Get-Process DCS -ErrorAction SilentlyContinue)) {   # DCS writes its options at its end: only the visor's value is put back, nothing else of the owner's
    $was = @(Select-String -LiteralPath $keep -Pattern '\["TINTED_VISOR"\]\s*=\s*\w+' | ForEach-Object { $_.Matches[0].Value }); $k = 0
    $txt = [IO.File]::ReadAllText($opt); $n = [regex]::Replace($txt, '\["TINTED_VISOR"\]\s*=\s*\w+', { param($m) $r = $was[$script:k]; $script:k++; if ($r) { $r } else { $m.Value } }.GetNewClosure())
    if ($n -ne $txt) { [IO.File]::WriteAllText($opt, $n, $Utf8); Write-Host 'options.lua: TINTED_VISOR put back' } else { Write-Host 'options.lua: TINTED_VISOR as found' }
  } else { Write-Host "DCS still runs: compare TINTED_VISOR in options.lua with $keep afterwards" }
}
exit $rc
