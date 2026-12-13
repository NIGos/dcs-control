#Requires -Version 7
# fly-r12-fiq.ps1 (2026-12-11 night): the frame-interval reads of queue Q11 (readout_rtfi.py) and Q12 (readout_pboost.py),
# exactly as pre-registered in those readers' docstrings. ONE start per call: heavy_germany_f4.miz, FG off, DLSS 5 off,
# foveated DLSS off, uncapped, HoldPose, F2 15 s / F1 10 s lead, the start keys of block5\cum_heavy.json; settle 20 s; A/A
# 2 x 45 s in the OFF state; 24 x 40 s ABBA (off on on off on off off on, x3), keys written live; the OFF state; "end".
#   -Item rtfi -Arm set      Q11 stage 1: RtLeanOff 512 / 40959 + [Model] GBufferRecorderCockpit 1 / 0 (both at every switch)
#   -Item rtfi -Arm <lever>  Q11 stage 2 (only after a stage-1 KILL, or on the pilot's request): memo | lean | small | sr2 |
#                            iapf (RtLeanOff 512 / 512|bits) or b3 (GBufferRecorderCockpit 1 / 0)
#   -Item pboost             Q12: [Scene] PartitionBoost 0 / 1
# The package's own payload (cand-r12d or later) is deployed for the start through engineDevPayloadPath
# (live\engine-<item>\payload\). ~24 min per start with load and exit.
#   pwsh -NoProfile -File fly-r12-fiq.ps1 -Item rtfi|pboost [-Arm set] -Trial <package> -Commit <sha prefix>
#        [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][ValidateSet('rtfi', 'pboost')][string]$Item,
  [ValidateSet('set', 'memo', 'lean', 'small', 'sr2', 'iapf', 'b3', 'pb')][string]$Arm = 'set',
  [Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = $(if ($Item -eq 'rtfi') { 'readout_rtfi.py' } else { 'readout_pboost.py' })

# the arm's keys (readout_rtfi.py MASKS / SHIPPED, readout_pboost.py)
$masks = @{ memo = 28; lean = 3; small = 480; sr2 = 7168; iapf = 32768 }
$masks.set = 28 + 3 + 480 + 7168 + 32768
if ($Item -eq 'pboost') { $Arm = 'pb' }
$rtl = $Item -eq 'rtfi' -and $Arm -ne 'b3'
$ck = $Item -eq 'rtfi' -and $Arm -in 'set', 'b3'
$offRtl = $(if ($rtl) { [string](512 -bor $masks[$Arm]) } else { '512' })
function Keys([string]$W) {
  $o = @()
  if ($rtl) { $o += KeyStep 'D3D' @{ RtLeanOff = $(if ($W -eq 'on') { '512' } else { $offRtl }) } }
  if ($ck) { $o += KeyStep 'Model' @{ GBufferRecorderCockpit = $(if ($W -eq 'on') { '1' } else { '0' }) } }
  if ($Item -eq 'pboost') { $o += KeyStep 'Scene' @{ PartitionBoost = $(if ($W -eq 'on') { '1' } else { '0' }) } }
  $o
}
$st = @(Lead)
if ($ck) { $st += KeyStep 'Model' @{ GBufferRecorderCockpit = '0' } }     # loaded with 1 (pool shape), OFF before the A/A
$st += @(Mark 'settle' 20) + @(Mark 'aa 1' 45) + @(Mark 'aa 2' 45)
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
$armObj = New-Arm $Arm $Heavy $st @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false } 60
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = [ordered]@{ HoldPose = '1' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure }
if ($Item -eq 'rtfi') { $pre.D3D['RtLeanOff'] = $offRtl; $pre['Model'] = [ordered]@{ GBufferRecorderCockpit = '1' } }
else { $pre['Scene'] = [ordered]@{ PartitionBoost = '0' } }
$what = $(if ($Item -eq 'rtfi') { "Q11 rtfi arm $Arm (readout_rtfi.py): " + $(if ($rtl) { "[D3D] RtLeanOff 512 / $offRtl" } else { '' }) + $(if ($ck) { "$(if ($rtl) { ' + ' })[Model] GBufferRecorderCockpit 1 / 0" } else { '' }) }
  else { 'Q12 pboost (readout_pboost.py): [Scene] PartitionBoost 0 / 1' })
$s = New-Scenario $Item "$what; heavy, FG off, DLSS 5 off, HoldPose, A/A 2 x 45 s in the OFF state + 24 x 40 s ABBA = 12 pairs; frame interval, pre-registered in the reader's docstring." `
  'The pilot regime (FG / DLSS 5); GPU-bound scenes; a per-lever share (rtfi set).' @($armObj) $pre @('1 DCS start (~24 min)', 'keys rewritten live in the developer ini', 'FG off, DLSS 5 off') 'normal'
$s.profileOverrides | Add-Member -NotePropertyName frameGen -NotePropertyValue 'Off' -Force
$s.profileOverrides | Add-Member -NotePropertyName neuralRendering -NotePropertyValue $false -Force
$s.profileOverrides | Add-Member -NotePropertyName foveatedDlss -NotePropertyValue $false -Force

Write-Host "== pre-flight $Item arm $Arm (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial $(if ($Item -eq 'rtfi') { @('rt lean: RtLeanOff', 'cockpit items') } else { @('partition boost', 'boost=') })
Test-Tools @{ 'heavy mission' = $Heavy; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json') } @($Reader, 'readout_refly.py') @('engineini')
Row 'start keys = cum_heavy D3D + RtMeasure' $(if ($cum.engineIniPre.D3D.BillboardPack -eq '272' -and $cum.engineIniPre.D3D.SubmitThread -eq '0' -and $cum.engineIniPre.D3D.TreesByLimit -eq '0' -and $cum.engineIniPre.RtMeasure.EmptySkip2 -eq '0') { 'OK' } else { 'FAIL' }) ($cum.engineIniPre.D3D | ConvertTo-Json -Compress)
$nb = @($st | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ (on|off)$' }).Count
Row 'ABBA blocks' $(if ($nb -eq 24) { 'OK' } else { 'FAIL' }) "$nb blocks of 40 s"
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @((Join-Path $Live $Reader), '--run', '@@ROUND@@', '--engine-dir', $Live, '--heavy-mission', (Split-Path $Heavy -Leaf))
if ($Item -eq 'rtfi') { $ra += @('--arm', $Arm) }
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -DryRun:$DryRun
exit $rc
