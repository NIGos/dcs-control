#Requires -Version 7
# fly-r12-plainstereo.ps1 (2026-12-24, written before any flight): plain stereo with the same number of pixels as Quad Views, at the same DLSS preset. It prices the whole subject of warped images and
# two-view renderers (artifacts\research-2026-12-24\WARP\REPORT.md) before anything is built. Rules, margins and bounds: readout_plainstereo.py.
#   Gain under 1 ms a frame in the heavy mission AND in low flight: closed. 2 ms or more where the processor limits: worth following. Between: the second pair, then A1's count.
# One DCS start per value, from the main menu: heavy (F-4E parked, cockpit) 60 s, a mission change, census_germany_low 60 s. Each start is a round of the rig of its own, because options.lua differs.
#   A = Quad Views, B = stereo. A B, and B A only when A B leaves it open (-Pairs 1: never). About 10 min a start: 20 min, at most 41.
# Pixels   Quad Views today (round 20261223-0534): 1076x1060 + 1952x1928 = 4,904,016 a eye, DLSS from 624x616 + 1132x1120 = 1,652,224. Plain stereo at this headset setting: 5424x5356. DCS multiplies both sides by
#          options.lua ["VR"]["pixel_density"] and rounds up to 4 (Visualizer.dll, no lower limit there): 0.4105 -> 2228x2200 = 4,901,600 (-0.05 %); DLSS (0.58) from about 1292x1276 = 1,648,592 (-0.2 %).
#          Pimax's render quality and the DLSS mode stay: they would change Quad Views too, or the share DLSS adds. pixel_density would act on Quad Views as well, so it is written before a stereo round only.
#          DCS's own menu offers 0.5 to 2.5; whether it lets 0.4105 stand, the gate of the first stereo start says (over 3 % off = the start ends, INVALID).
#   -Fallback   inside the menu's range: stereo at 0.5 (2712x2680 = 7,268,160), Quad Views' focus_multiplier 1.531 instead of 1.2 for about the same. More work for the card than anyone flies.
# Both arms   frame generation, DLSS 5, governor off; DLSS preset C in all views ([DLSS] presets 0 = DCS's own; Quad Views would else fly E and M). The levers that need Quad Views' four views, or act differently
#          there, are off in both: EmptyItemSkip, ComputeCull, TreeCull, EarlyShaders, SkipHiddenWater. So it is the ceiling of the idea: what they save in Quad Views comes off a gain. Left in: Quad Views'
#          own composition (a real cost of it). Low flight sits on the headset's 90: there the limiting cost counts (render thread or card), not the interval.
# CHANGED 2026-12-24 after round 20261224-0636 (the first start was ended by its gate, DLSS preset 'not logged'), no rule: the preset is read from dcs.log (readout_plainstereo.py). And census_germany_low presses F2
#          itself at 80 s of mission time: the rig now waits for that before it asks for the cockpit (about 65 s more a start). So the scene has flown 85 s when 'ps warm' begins: 25 s instead of 45, and the
#          60 s that count end at about 175 s, before that mission wakes another group at 180 s.
# options.lua: only the value of pixel_density is written, and put back after each stereo round, whatever happens. A left-over value fails the next pre-flight.
#   pwsh -NoProfile -File fly-r12-plainstereo.ps1 -Trial <package> -Commit <sha prefix> [-Pairs 1|2] [-Fallback] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [ValidateSet(1, 2)][int]$Pairs = 2, [switch]$Fallback, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$MenuStart = $true   # read by fly-r12-lib.ps1 New-Scenario; the mission change needs it
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = $(if ($Fallback) { 'plainstereo05' } else { 'plainstereo' }); $Reader = 'readout_plainstereo.py'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Density = $(if ($Fallback) { '0.5' } else { '0.4105' }); $Focus = '1.531'
$Low = Join-Path $Missions 'census_germany_low.miz'
$Opt = Join-Path $env:USERPROFILE 'Saved Games\DCS\Config\options.lua'; $Rx = '(?<=\["pixel_density"\]\s*=\s*)[\d.]+'
function Get-Density { $m = [regex]::Matches([IO.File]::ReadAllText($Opt), $Rx); if ($m.Count -ne 1) { throw "options.lua: pixel_density found $($m.Count) times" }; $m[0].Value }
function Set-Density([string]$V) {
  [void](Get-Density); [IO.File]::WriteAllText($Opt, [regex]::Replace([IO.File]::ReadAllText($Opt), $Rx, $V), $Utf8)
  if ((Get-Density) -ne $V) { throw "options.lua: pixel_density is not $V after writing" }
}
function New-Round([string]$Kind) {   # the scenario of one start
  $st = @(Lead) + @(Mark 'ps warm' 40) + @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" }) + @(Mark 'ps heavy' 60) + @(Mark 'ps warm' 2)
  $st += @(Step 'restart' @{ label = 'low'; mission = $Low; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }) + @(Mark 'ps warm' 25) + @(Mark 'ps low' 60) + @(Mark 'end' 3)
  $prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false; colorMode = 'Off' }
  foreach ($k in 'engineCpuOptInflate', 'engineCpuOptTerrain', 'engineCpuOptGroundRoutes', 'engineCpuOptLowPowerPacer', 'cpuBoost', 'gazeDof', 'gVision', 'binauralAudio', 'depthBoost', 'farDepth', 'peripheryStability', 'dlssImprovements') { $prof[$k] = $false }
  if ($Kind -eq 'st') { $prof.quadViews = 'None' }
  $arm = New-Arm $Kind $Heavy $st $prof 30
  $arm | Add-Member -NotePropertyName simHead -NotePropertyValue 'mode=fixed;x=0;y=0' -Force; $arm | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
  if ($Kind -eq 'qv' -and $Fallback) { $arm | Add-Member -NotePropertyName quadviews -NotePropertyValue ([pscustomobject]@{ focus_multiplier = $Focus }) -Force }
  $pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Water = [ordered]@{ SkipHiddenWater = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; DLSS = [ordered]@{ PeripheryPreset = '0'; FocusPreset = '0' }
    D3D = [ordered]@{ EmptyItemSkip = '0'; ComputeCull = '0'; TreeCull = '0'; EarlyShaders = '0' }; Suite = [ordered]@{ HoldPose = '1' }; Governor = [ordered]@{ Enabled = '0' } }
  $s = New-Scenario $Item 'Plain stereo against Quad Views at the same number of pixels and the same DLSS preset: frame interval, or the limiting cost at the headset''s cap (readout_plainstereo.py).' `
    'The picture; what the levers that need four views would still save; a warped image''s own cost.' @($arm) $pre @('1 DCS start from the main menu', '1 mission change through the main menu', 'stereo rounds: pixel_density in options.lua, put back afterwards', 'FG off, DLSS 5 off') 'normal'
  foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }
  $s
}

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('quad views recognised', 'dlss views: create', 'pairs=')
Test-Tools @{ 'heavy mission' = $Heavy; 'low mission' = $Low } @($Reader, 'readout_cascskip.py', 'early_generic.py') @('restart', 'orbit', 'simhead')
$rig = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
Row 'the rig can change the mission' $(if ((Select-String -LiteralPath $rig -SimpleMatch 'Send-MenuNext' -Quiet) -and (Select-String -LiteralPath (Join-Path $FgDiag 'tools\menu_start\Options\optionsDb.lua') -SimpleMatch "'.next'" -Quiet)) { 'OK' } else { 'FAIL' }) 'Send-MenuNext'
$was = $(try { Get-Density } catch { "$_" })
Row 'options.lua: pixel_density is 1' $(if ($was -match '^1(\.0+)?$') { 'OK' } else { 'FAIL' }) "'$was'$(if ($was -in '0.4105', '0.5') { ': left by an earlier flight, put 1 back by hand' })"
$self = & py -3 -I -X utf8 (Join-Path $Live $Reader) --selftest 2>&1 | Select-Object -Last 1 | Out-String; Row 'reader self-test' $(if ($LASTEXITCODE) { 'FAIL' } else { 'OK' }) $self.Trim()
$plan = @('qv', 'st', 'st', 'qv')[0..(2 * $Pairs - 1)]; $Q = @(); $k = 0
foreach ($a in $plan) {
  $k++; $dir = Join-Path $Out "$k-$a"; New-Item -ItemType Directory -Path $dir | Out-Null; $s = New-Round $a
  $pl = Write-Filled $Item $s $dir $t.Payload -PreflightOnly:$PreflightOnly
  # measured: 117 s from the rig's start to FLY by the menu, 57 s for a mission change with its view and 65 more until census_germany_low's own F2 is over, 80 s from DCS's close to the profile put back
  $w = [int](@($s.arms[0].schedule | Where-Object do -eq 'wait') | Measure-Object seconds -Sum).Sum; $min = [Math]::Round((117 + 15 + $w + 2 * @($s.arms[0].schedule | Where-Object do -ne 'mark').Count + 57 + 65 + 15 + 80 + 25) / 60, 1)
  $j = Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json; $j.items[0].minutes = $min; [IO.File]::WriteAllText($pl, ($j | ConvertTo-Json -Depth 6), $Utf8)
  $Q += [pscustomobject]@{ arm = $a; dir = $dir; pl = $pl; min = $min }
}
Row 'length' 'INFO' "$(($Q | ForEach-Object { "$($_.arm) $($_.min)" }) -join ', ') min; the first pair about $([Math]::Round(($Q[0..1] | Measure-Object min -Sum).Sum)) min, all $([Math]::Round(($Q | Measure-Object min -Sum).Sum))"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
if ($was -notmatch '^1(\.0+)?$') { Write-Host 'not flying: pixel_density in options.lua is not 1 (-Force does not help here)'; exit 2 }
$script:Rounds = @(); $rc = 0
for ($i = 0; $i -lt $Q.Count; $i++) {
  $r = $Q[$i]; Copy-Item -LiteralPath (Join-Path $Out 'preflight.md') -Destination $r.dir
  $ra = @((Join-Path $Live $Reader), '--run', ((@($script:Rounds) + '@@ROUND@@') -join ';')); $before = $script:Rounds.Count
  $edit = $r.arm -eq 'st' -and -not $DryRun
  if ($edit -and (Get-Process DCS -ErrorAction SilentlyContinue)) { Write-Host 'DCS is running: options.lua is not touched, no flight'; exit 2 }
  if ($edit) { Copy-Item -LiteralPath $Opt -Destination (Join-Path $r.dir 'options.lua.before') }
  try {
    if ($edit) { Set-Density $Density; Write-Host "options.lua: pixel_density $was -> $Density for this round" }
    $rc = Invoke-Flight $Item $t.Cli $r.pl $r.dir $ra "readout-$Item.json" -DryRun:$DryRun -AfterRig { param($Round) $script:Rounds += $Round }
  } finally {
    if ($edit) {   # DCS writes its options when it ends: wait for that, then put back this one value
      for ($n = 0; $n -lt 90 -and (Get-Process DCS -ErrorAction SilentlyContinue); $n++) { Start-Sleep 2 }
      if (Get-Process DCS -ErrorAction SilentlyContinue) { Write-Host "DCS STILL RUNS: put pixel_density back to $was in $Opt when it has closed" }
      else {
        try { $now = Get-Density; Set-Density $was; Write-Host "options.lua: pixel_density $now -> $was; $(if ((Sha $Opt) -eq (Sha (Join-Path $r.dir 'options.lua.before'))) { 'the file is as before' } else { "other lines differ from $($r.dir)\options.lua.before (DCS or the profile wrote them)" })" }
        catch { Write-Host "OPTIONS.LUA NOT PUT BACK ($_): the copy is $($r.dir)\options.lua.before" }
      }
    }
  }
  if ($DryRun) { if ($rc) { exit $rc }; continue }
  if ($script:Rounds.Count -eq $before) { Write-Host 'no round: the flight ends here'; exit $(if ($rc) { $rc } else { 3 }) }
  $vj = Join-Path $script:Rounds[-1] "readout-$Item.json"; $word = $(try { [string](Get-Content -LiteralPath $vj -Raw | ConvertFrom-Json).word } catch { 'NO READ-OUT' })
  Write-Host "=== start $($i + 1) of at most $($Q.Count): $word"
  if (($i -eq 0 -and $word -ne 'WAITING') -or ($i -eq 1 -and $word -ne 'OPEN') -or ($i -eq 2 -and $word -in 'INVALID', 'NO READ-OUT')) { break }
}
exit $rc
