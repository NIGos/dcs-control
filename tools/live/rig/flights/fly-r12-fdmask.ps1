#Requires -Version 7
# fly-r12-fdmask.ps1 (2026-12-14, written before any flight; not run): queue Q? ("Far depth overlay mask, GPU A/B", numbered at
# merge), audit 2026-12-14 PART2 F1, exactly as pre-registered in readout_fdmask.py's docstring. ONE start:
# census_germany_low.miz (the F-16 HUD scene of the 12-05 / 12-09 Far depth starts), the pilot's FG regime (OFXR adaptive, the
# pilot's DLSS / foveated DLSS: no profile override but freeVram / lowerMonitor false), Far depth on, simulated head and gaze
# fixed at the centre, HoldPose, F2 15 s / F1 10 s lead, the start keys of block5\cum_heavy.json, [Governor] Enabled 0,
# [Perception] FarDepthOverlayMask 0 at load (OFF = the HDR pair). Settle 20 s; A/A 2 x 45 s in OFF; 24 x 40 s ABBA (off on
# on off on off off on, x3), the key in one engineini step at every switch (ON = 1); OFF; "end". 12 pairs, ~25 min with load
# and exit. The package must carry Quad Views patch 0043 (dev/fardepth-savings or later); the payload is the package's own.
#   pwsh -NoProfile -File fly-r12-fdmask.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force,
  [switch]$FgOff)   # 2026-12-14: the re-flight regime (readout_fdmask.py amendment): frame generation off, uncapped
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'fdmask'; $Arm = 'fdm'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = 'readout_fdmask.py'
$Census = Join-Path $Missions 'census_germany_low.miz'

function Keys([string]$W) { KeyStep 'Perception' @{ FarDepthOverlayMask = $(if ($W -eq 'on') { '1' } else { '0' }) } }
$st = @(Lead) + @(Mark 'settle' 20) + @(Mark 'aa 1' 45) + @(Mark 'aa 2' 45)
$pat = @('off', 'on', 'on', 'off', 'on', 'off', 'off', 'on')
$prev = 'off'; $k = 0
for ($r = 0; $r -lt 3; $r++) {
  foreach ($s in $pat) {
    $k++
    if ($s -ne $prev) { $st += Keys $s }
    $st += Step 'mark' @{ label = "block $k $s" }
    if ($k -eq 3) { $st += Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" } }
    $st += Step 'wait' @{ seconds = 40 }
    $prev = $s
  }
}
if ($prev -ne 'off') { $st += Keys 'off' }
$st += Step 'mark' @{ label = 'end' }
$armObj = New-Arm $Arm $Census $st $(if ($FgOff) { @{ farDepth = $true; frameGen = 'Off' } } else { @{ farDepth = $true } }) 60
$armObj | Add-Member -NotePropertyName simGaze -NotePropertyValue 'mode=fixed;x=0;y=0' -Force
$armObj | Add-Member -NotePropertyName simHead -NotePropertyValue 'mode=fixed;x=0;y=0' -Force
$armObj | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = [ordered]@{ HoldPose = '1' }; Governor = [ordered]@{ Enabled = '0' }
  Perception = [ordered]@{ FarDepthOverlayMask = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure }
$s = New-Scenario $Item ('Far depth overlay mask GPU A/B (readout_fdmask.py): [Perception] FarDepthOverlayMask 0 / 1 live, pilot FG regime, ' +
  'Far depth on, F-16 HUD in the focus views, HoldPose, A/A 2 x 45 s + 24 x 40 s ABBA = 12 pairs; DCS GPU busy ms per frame, VRAM REPORT, ' +
  'Quad Views coverage veto; pre-registered in the reader''s docstring.') `
  'A frame-interval gain (FG caps the frame); the HUD''s look in the headset (the pilot, Q18); other aircraft''s HUDs.' @($armObj) $pre `
  @('1 DCS start (~25 min)', 'keys rewritten live in the developer ini', '[Governor] Enabled 0 for this start', 'FG on (the pilot regime)',
    'simulated head and gaze fixed at the centre') 'normal'
$s | Add-Member -NotePropertyName tapEnv -NotePropertyValue ([pscustomobject]@{ DCSC_RIG_EXT = (Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua') }) -Force

if ($FgOff) { $s.profileOverrides | Add-Member -NotePropertyName frameGen -NotePropertyValue 'Off' -Force }
Write-Host "== pre-flight $Item$(if ($FgOff) { ' FG off' }) (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('overlay mask on', 'far depth:')
Test-Tools @{ 'census_germany_low mission' = $Census; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json') } @($Reader, 'readout_refly.py', 'capcheck.py') @('engineini')
Row 'start keys = cum_heavy D3D + RtMeasure' $(if ($cum.engineIniPre.D3D.SubmitThread -eq '0' -and $cum.engineIniPre.D3D.TreesByLimit -eq '0') { 'OK' } else { 'FAIL' }) ($cum.engineIniPre.D3D | ConvertTo-Json -Compress)
Row 'cum_heavy does not set Perception / Governor' $(if ($null -eq $cum.engineIniPre.Perception -and $null -eq $cum.engineIniPre.Governor) { 'OK' } else { 'WARN' }) 'the start writes them itself'
$nb = @($st | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ (on|off)$' }).Count
Row 'ABBA blocks' $(if ($nb -eq 24) { 'OK' } else { 'FAIL' }) "$nb blocks of 40 s"
$qv = Join-Path $Trial 'files\components\quadviews'
$qvDll = @(Get-ChildItem -LiteralPath $qv -Recurse -Filter '*.dll' -ErrorAction SilentlyContinue | Where-Object Name -match 'Quad|XR_APILAYER' | Select-Object -First 1)
if ($qvDll) {
  $hay = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($qvDll[0].FullName))
  Row 'Quad Views carries patch 0043' $(if ($hay.Contains('focus views wanted', [StringComparison]::Ordinal)) { 'OK' } else { 'WARN' }) "$($qvDll[0].Name): without 0043 Far depth stays on all start anyway (this A/B does not use the key)"
} else { Row 'Quad Views DLL in the package' 'WARN' "not found under $qv" }
Row 'OFXR cadence log' 'INFO' 'the reader needs OFXR adaptive_throughput result=6 records (V1); NO DATA without them'
Row 'Q18 is separate' 'INFO' 'the pilot''s headset look at the HUD stays in Q18; this start judges cost only'
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @((Join-Path $Live $Reader), '--run', '@@ROUND@@', '--engine-dir', $Live, '--heavy-mission', (Split-Path $Census -Leaf))
if ($FgOff) { $ra += @('--regime', 'fgoff') }
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -DryRun:$DryRun
exit $rc
