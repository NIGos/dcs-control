#Requires -Version 7
# fly-r12-fiq.ps1 (2026-12-11 night): the frame-interval reads of queue Q11 (readout_rtfi.py) and Q12 (readout_pboost.py),
# exactly as pre-registered in those readers' docstrings. ONE start per call: heavy_germany_f4.miz, FG off, DLSS 5 off,
# foveated DLSS off, uncapped, HoldPose, F2 15 s / F1 10 s lead, the start keys of block5\cum_heavy.json; settle 20 s; A/A
# 2 x 45 s in the OFF state; 24 x 40 s ABBA (off on on off on off off on, x3), keys written live; the OFF state; "end".
#   -Item rtfi -Arm set      Q11 stage 1: RtLeanOff 512 / 40959 + [Model] GBufferRecorderCockpit 1 / 0 (both at every switch)
#   -Item rtfi -Arm <lever>  Q11 stage 2 (only after a stage-1 KILL, or on the pilot's request): memo | lean | small | sr2 |
#                            iapf (RtLeanOff 512 / 512|bits) or b3 (GBufferRecorderCockpit 1 / 0)
#   -Item pboost             Q12: [Scene] PartitionBoost 0 / 1
#   -Item fastrej            (2026-12-14, readout_fastrej.py) [D3D] BillboardFastReject 0 / 1, with [Log] MaskReplayCensus 1 and
#                            [DLSS] Instrument 1 and [Log] FrameBudget 1 without its guard for the whole start (REPORT)
#   -Item smallex            (2026-12-14, readout_smallex.py) [D3D] BillboardFastReject + [DLSS] ReplayLean 0 / 1 together, 48 blocks, no
#                            instrument during them; after "end" the mask replays' verify and census phases (~38 min)
#   -Item plean               (2026-12-15, readout_plean.py, queue Q63) [D3D] PayloadLean 0 / 1, 48 blocks; after "end" the two recorders' same-frame
#                            verify with the key at 1, then at 0 (~40 min)
# The package's own payload (cand-r12d or later) is deployed for the start through engineDevPayloadPath
# (live\engine-<item>\payload\). ~24 min per start with load and exit.
#   pwsh -NoProfile -File fly-r12-fiq.ps1 -Item rtfi|pboost|fastrej [-Arm set] -Trial <package> -Commit <sha prefix>
#        [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][ValidateSet('rtfi', 'pboost', 'fastrej', 'smallex', 'plean')][string]$Item,
  [ValidateSet('set', 'memo', 'lean', 'small', 'sr2', 'iapf', 'b3', 'pb', 'fr', 'sx', 'pl')][string]$Arm = 'set',
  [Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = "readout_$Item.py"

# the arm's keys (readout_rtfi.py MASKS / SHIPPED, readout_pboost.py)
$masks = @{ memo = 28; lean = 3; small = 480; sr2 = 7168; iapf = 32768 }
$masks.set = 28 + 3 + 480 + 7168 + 32768
if ($Item -eq 'pboost') { $Arm = 'pb' }
if ($Item -eq 'fastrej') { $Arm = 'fr' }
if ($Item -eq 'smallex') { $Arm = 'sx' }
if ($Item -eq 'plean') { $Arm = 'pl' }
$reps = $(if ($Item -in 'smallex', 'plean') { 6 } else { 3 })     # x 8 blocks
$rtl = $Item -eq 'rtfi' -and $Arm -ne 'b3'
$ck = $Item -eq 'rtfi' -and $Arm -in 'set', 'b3'
$offRtl = $(if ($rtl) { [string](512 -bor $masks[$Arm]) } else { '512' })
function Keys([string]$W) {
  $o = @()
  if ($rtl) { $o += KeyStep 'D3D' @{ RtLeanOff = $(if ($W -eq 'on') { '512' } else { $offRtl }) } }
  if ($ck) { $o += KeyStep 'Model' @{ GBufferRecorderCockpit = $(if ($W -eq 'on') { '1' } else { '0' }) } }
  if ($Item -eq 'pboost') { $o += KeyStep 'Scene' @{ PartitionBoost = $(if ($W -eq 'on') { '1' } else { '0' }) } }
  if ($Item -eq 'fastrej') { $o += KeyStep 'D3D' @{ BillboardFastReject = $(if ($W -eq 'on') { '1' } else { '0' }) } }
  if ($Item -eq 'smallex') { $v = $(if ($W -eq 'on') { '1' } else { '0' }); $o += KeyStep 'D3D' @{ BillboardFastReject = $v }; $o += KeyStep 'DLSS' @{ ReplayLean = $v } }
  if ($Item -eq 'plean') { $o += KeyStep 'D3D' @{ PayloadLean = $(if ($W -eq 'on') { '1' } else { '0' }) } }
  $o
}
$st = @(Lead)
if ($ck) { $st += KeyStep 'Model' @{ GBufferRecorderCockpit = '0' } }     # loaded with 1 (pool shape), OFF before the A/A
$st += @(Mark 'settle' 20) + @(Mark 'aa 1' 45) + @(Mark 'aa 2' 45)
$pat = @('off', 'on', 'on', 'off', 'on', 'off', 'off', 'on')
$prev = 'off'; $k = 0
for ($r = 0; $r -lt $reps; $r++) {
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
if ($Item -eq 'fastrej') {     # after "end", so no verdict block is touched: Q27's second WPR capture, as fly-bl-q10.ps1's tail
  foreach ($w in @(@('dpcisr', 20), @('mainstacks', 30))) {
    $st += Step 'mark' @{ label = "etw $($w[0])" }
    $st += Step 'sidescript' @{ script = '@@LIVE@@\etwcap-sym.ps1'; name = "etw-wpr-$($w[0])"; seconds = $w[1]; args = [ordered]@{ Profile = $w[0]; Repo = '@@REPO@@' } }
    $st += Step 'wait' @{ seconds = $w[1] + 25 }
  }
  $st += Step 'mark' @{ label = 'etw end' }
}
if ($Item -eq 'smallex') {     # after "end": the mask replays' exactness (M1), engagement (M2) and cost per replay
  $st += KeyStep 'Log' @{ MaskReplayCensus = '1' }
  $st += KeyStep 'DLSS' @{ Instrument = '1'; ReplayLean = '1'; ReplayVerify = '1' }
  $st += @(Mark 'lean verify' 90)
  $st += KeyStep 'DLSS' @{ ReplayVerify = '0' }
  $st += @(Mark 'lean on' 60)
  $st += KeyStep 'DLSS' @{ ReplayLean = '0' }
  $st += @(Mark 'lean off' 60)
  $st += Step 'mark' @{ label = 'lean end' }
}
if ($Item -eq 'plean') {     # after "end": exactness of the recorders, whose code the set touches
  $n = 0
  foreach ($v in @(@('verify lean', '1'), @('verify stock', '0'))) {
    $n++
    $st += KeyStep 'D3D' @{ PayloadLean = $v[1] }
    $st += KeyStep 'Suite' @{ BenchEngine = '0'; GBufferRecVerify = '1'; ShadowRecVerify = '1' }
    $st += @(Mark $v[0] 5)
    $st += Step 'suite' @{}
    $st += Step 'waitsuite' @{ seconds = 150; count = $n }
  }
  $st += Step 'mark' @{ label = 'verify end' }
}
$armObj = New-Arm $Arm $Heavy $st @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false } 60
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = [ordered]@{ HoldPose = '1' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure }
if ($Item -eq 'rtfi') { $pre.D3D['RtLeanOff'] = $offRtl; $pre['Model'] = [ordered]@{ GBufferRecorderCockpit = '1' } }
elseif ($Item -eq 'fastrej') { $pre.D3D['BillboardFastReject'] = '0'; $pre.Log['MaskReplayCensus'] = '1'; $pre.Log['FrameBudget'] = '1'; $pre.Log['FrameBudgetMaxUs'] = '0'; $pre['DLSS'] = [ordered]@{ Instrument = '1' } }
elseif ($Item -eq 'smallex') { $pre.D3D['BillboardFastReject'] = '0'; $pre['DLSS'] = [ordered]@{ ReplayLean = '0'; ReplayVerify = '0'; Instrument = '0' }; $pre.Log['MaskReplayCensus'] = '0' }
elseif ($Item -eq 'plean') { $pre.D3D['PayloadLean'] = '0'; foreach ($q in 'BenchEngine', 'GpuPassTiming', 'GapAttrib', 'FrameStartGap', 'SrvSpanCount', 'BenchSplitFilter', 'SplitFilterVerify') { $pre.Suite[$q] = '0' } }
else { $pre['Scene'] = [ordered]@{ PartitionBoost = '0' } }
$what = $(if ($Item -eq 'rtfi') { "Q11 rtfi arm $Arm (readout_rtfi.py): " + $(if ($rtl) { "[D3D] RtLeanOff 512 / $offRtl" } else { '' }) + $(if ($ck) { "$(if ($rtl) { ' + ' })[Model] GBufferRecorderCockpit 1 / 0" } else { '' }) }
  elseif ($Item -eq 'fastrej') { 'fastrej (readout_fastrej.py): [D3D] BillboardFastReject 0 / 1; MaskReplayCensus, DLSS Instrument, FrameBudget (no guard) on throughout' }
  elseif ($Item -eq 'smallex') { 'smallex (readout_smallex.py): [D3D] BillboardFastReject + [DLSS] ReplayLean 0 / 1 together; then the mask replay verify and census' }
  elseif ($Item -eq 'plean') { 'Q63 plean (readout_plean.py): [D3D] PayloadLean 0 / 1; then the recorders'' verify with the key at 1 and at 0' }
  else { 'Q12 pboost (readout_pboost.py): [Scene] PartitionBoost 0 / 1' })
$s = New-Scenario $Item "$what; heavy, FG off, DLSS 5 off, HoldPose, A/A 2 x 45 s in the OFF state + $(8 * $reps) x 40 s ABBA = $(4 * $reps) pairs; frame interval, pre-registered in the reader's docstring." `
  'The pilot regime (FG / DLSS 5); GPU-bound scenes; a per-lever share (rtfi set).' @($armObj) $pre @('1 DCS start (~24 min)', 'keys rewritten live in the developer ini', 'FG off, DLSS 5 off') 'normal'
$s.profileOverrides | Add-Member -NotePropertyName frameGen -NotePropertyValue 'Off' -Force
$s.profileOverrides | Add-Member -NotePropertyName neuralRendering -NotePropertyValue $false -Force
$s.profileOverrides | Add-Member -NotePropertyName foveatedDlss -NotePropertyValue $false -Force

Write-Host "== pre-flight $Item arm $Arm (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial $(if ($Item -eq 'rtfi') { @('rt lean: RtLeanOff', 'cockpit items') } elseif ($Item -eq 'fastrej') { @('vb spread fast reject:', 'dlss masks: replay census') } elseif ($Item -eq 'smallex') { @('vb spread fast reject:', 'kept targets checked') } elseif ($Item -eq 'plean') { @('payload lean: PayloadLean=', 'passes compared') } else { @('partition boost', 'boost=') })
Test-Tools @{ 'heavy mission' = $Heavy; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json') } @(@($Reader, 'readout_refly.py') + $(if ($Item -eq 'smallex') { @('readout_fastrej.py') } elseif ($Item -eq 'plean') { @('readout_pboost.py') })) @(@('engineini') + $(if ($Item -eq 'plean') { @('suite', 'waitsuite') }))
Row 'start keys = cum_heavy D3D + RtMeasure' $(if ($cum.engineIniPre.D3D.BillboardPack -eq '272' -and $cum.engineIniPre.D3D.SubmitThread -eq '0' -and $cum.engineIniPre.D3D.TreesByLimit -eq '0' -and $cum.engineIniPre.RtMeasure.EmptySkip2 -eq '0') { 'OK' } else { 'FAIL' }) ($cum.engineIniPre.D3D | ConvertTo-Json -Compress)
$nb = @($st | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ (on|off)$' }).Count
Row 'ABBA blocks' $(if ($nb -eq 8 * $reps) { 'OK' } else { 'FAIL' }) "$nb blocks of 40 s"
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @((Join-Path $Live $Reader), '--run', '@@ROUND@@', '--engine-dir', $Live, '--heavy-mission', (Split-Path $Heavy -Leaf))
if ($Item -eq 'rtfi') { $ra += @('--arm', $Arm) }
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -DryRun:$DryRun
if ($Item -eq 'fastrej' -and -not $DryRun) {
  $lj = Join-Path $Live "$Item\last-$Item.json"
  $round = $(if (Test-Path -LiteralPath $lj) { [string](Get-Content -LiteralPath $lj -Raw | ConvertFrom-Json).round })
  if ($round -and @(Get-ChildItem -LiteralPath $round -Recurse -Directory -Filter 'etw-wpr-*' -ErrorAction SilentlyContinue).Count) {
    # Not run here (2026-12-14): the export takes about 20 minutes and held the queue's next flight. Run it with the PC free.
    Write-Host "REPORT q27wpr: captured; read it later: pwsh -NoProfile -File $(Join-Path $Live 'wpr-readout.ps1') -Run $round -Repo $R12Repo"
  } else { Write-Host 'REPORT q27wpr: NO DATA (no etw-wpr-* folder)' }
}
exit $rc
