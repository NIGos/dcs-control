#Requires -Version 7
# fly-r12-govfg.ps1 (2026-12-12, written before any flight; not run): queue Q35, "Governor stage 2 under FG", exactly as
# pre-registered in readout_govfg.py's docstring. ONE start: heavy_germany_f4.miz, the pilot's FG regime (OFXR adaptive,
# the pilot's DLSS 5 and foveated DLSS: no profile override but freeVram / lowerMonitor false), HoldPose, F2 15 s / F1 10 s
# lead, the start keys of block5\cum_heavy.json, [Governor] Enabled 0 (the stage is forced, never governed), [Model]
# ShadowRecorderSplit 0xf / GBufferRecorderHelpers 2 at load (OFF = stage 0). Settle 20 s; A/A 2 x 45 s in OFF; 24 x 40 s
# ABBA (off on on off on off off on, x3), both keys in one engineini step at every switch (ON = stage 2: 0 / 0); OFF; "end".
# 12 pairs, ~24 min with load and exit. The package's own payload (cand-r12d or later).
#   pwsh -NoProfile -File fly-r12-govfg.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'govfg'; $Arm = 'gs2'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = 'readout_govfg.py'

function Keys([string]$W) {
  if ($W -eq 'on') { KeyStep 'Model' @{ ShadowRecorderSplit = '0'; GBufferRecorderHelpers = '0' } }
  else { KeyStep 'Model' @{ ShadowRecorderSplit = '0xf'; GBufferRecorderHelpers = '2' } }
}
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
# 2026-12-13 (before the cand-r12f flights): the pilot's live profile no longer has DLSS 5; the copy flies neuralRendering on,
# as the scenario was registered (DLSS 5 + Cheeky transport worker). The pilot's own profile is untouched.
$armObj = New-Arm $Arm $Heavy $st @{ neuralRendering = $true } 60
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = [ordered]@{ HoldPose = '1' }; Governor = [ordered]@{ Enabled = '0' }
  Model = [ordered]@{ ShadowRecorderSplit = '0xf'; GBufferRecorderHelpers = '2' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure }
$s = New-Scenario $Item ('Q35 govfg (readout_govfg.py): governor stage 2 forced live ([Model] ShadowRecorderSplit 0xf / 0 + GBufferRecorderHelpers 2 / 0), ' +
  'pilot FG regime, HoldPose, A/A 2 x 45 s + 24 x 40 s ABBA = 12 pairs; DCS GPU busy ms per frame, pre-registered in the reader''s docstring.') `
  'A frame-interval gain (FG caps the frame); the governor''s own switching (stage forced, Enabled 0).' @($armObj) $pre `
  @('1 DCS start (~24 min)', 'keys rewritten live in the developer ini', '[Governor] Enabled 0 for this start', 'FG on (the pilot regime)') 'normal'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('governor:', 'gbuffer recorder')
Test-Tools @{ 'heavy mission' = $Heavy; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json') } @($Reader, 'readout_refly.py', 'capcheck.py') @('engineini')
Row 'start keys = cum_heavy D3D + RtMeasure' $(if ($cum.engineIniPre.D3D.BillboardPack -eq '272' -and $cum.engineIniPre.D3D.SubmitThread -eq '0' -and $cum.engineIniPre.D3D.TreesByLimit -eq '0' -and $cum.engineIniPre.RtMeasure.EmptySkip2 -eq '0') { 'OK' } else { 'FAIL' }) ($cum.engineIniPre.D3D | ConvertTo-Json -Compress)
Row 'cum_heavy does not set Model / Governor' $(if ($null -eq $cum.engineIniPre.Model -and $null -eq $cum.engineIniPre.Governor) { 'OK' } else { 'WARN' }) 'the start writes them itself'
$nb = @($st | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ (on|off)$' }).Count
Row 'ABBA blocks' $(if ($nb -eq 24) { 'OK' } else { 'FAIL' }) "$nb blocks of 40 s"
Row 'OFXR cadence log' 'INFO' 'the reader needs OFXR adaptive_throughput result=6 records (V1); NO DATA without them'
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @((Join-Path $Live $Reader), '--run', '@@ROUND@@', '--engine-dir', $Live, '--heavy-mission', (Split-Path $Heavy -Leaf))
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -DryRun:$DryRun
exit $rc
