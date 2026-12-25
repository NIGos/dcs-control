#Requires -Version 7
# fly-r12-holdalone.ps1 (2026-12-16, written before any flight; not flown): OFXR 0239, `[ofxr] start_hold_us` 0 / 8000 alone at fixed 2X, two starts: 'ramp'
# (F-4E Germany, the GPU limits) and 'air' (F-16 on autopilot, full 45 images a second). Read by readout_holdalone.py; the rules are in its header. Each
# start: lead, the check of the first three minutes, the frame generation key from Auto to 2X, 18 s, a try of the hold for 8 s, the gate, blocks of 11 s
# (24 on the ramp, 8 in the air). No rebuild: cand-res5. At most 20 min with both loads and exits.
#   py -3 -I test_readout_holdalone.py
#   py -3 -I readout_holdalone.py --check <1055's OFXR flight log> <1239's> <2113's>
#   pwsh -NoProfile -File fly-r12-holdalone.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'holdalone'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_holdalone.py'
$Air = Join-Path $Live 'missions\qvbench_i23_f16_ap_nomap.miz'   # no F10 map visit of its own
$FgKey = '36:7'                                                     # Ctrl+Alt+Shift+Home, as fly-r12-fgkeys.ps1
$PlanA = @(1, 0, 0, 1, 0, 1, 1, 0)
$Plans = [ordered]@{ ramp = $PlanA * 3; air = $PlanA }              # readout_holdalone.py PLANS
function Hold-Key([int]$V) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ start_hold_us = "$(8000 * $V)" } } }
function New-Schedule($Plan) {
  $s = @(Lead) + @(Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ start_hold_us = '0'; busy_wait_us = '0' } }) + @(StartCheck 'rampfg')
  $s += Mark 'auto' 1
  $s += Step 'mark' @{ label = 'key 1' }
  $s += Step 'key' @{ vk = 36; mods = @(17, 18, 16) }
  $s += Mark 'settle' 18
  $s += Hold-Key 1
  $s += Mark 'try' 8
  $s += Hold-Key 0
  $s += Mark 'after the try' 2
  $s += Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_holdalone.py'; plan = 'gate' }
  $s += Mark 'before the blocks' 1
  $k = 0; $prev = 0                                                 # written only where it changes: the reader halves a stretch of two blocks
  foreach ($v in $Plan) {
    $k++
    if ($v -ne $prev) { $s += Hold-Key $v }
    $s += Mark "block $k $v" 11
    $prev = $v
  }
  $s += Hold-Key 1                                                  # ends the last block, a 0
  $s += Mark 'end' 2
  $s += Hold-Key 0
  $s += Mark 'back to 0' 1
  $s
}
$prof = @{ frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; frameGenModeKey = $FgKey; neuralRendering = $true; diagnosticRecorder = $true; diagnosticFrameRecords = $true }
$arms = @((New-Arm 'ramp' $Ramp (New-Schedule $Plans.ramp) $prof 60), (New-Arm 'air' $Air (New-Schedule $Plans.air) $prof 60))
# as round 1239 flew it, the head free
$suite = [ordered]@{ HoldPose = '0'; PoseRotateDps = '0'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'
  SrvSpanCount = '0'; BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = $suite; Governor = [ordered]@{ Enabled = '0' } }
$sc = New-Scenario $Item 'holdalone: OFXR 0239 start_hold_us 0 / 8000 alone, fixed 2X, F-4E ramp and F-16 in the air; readout_holdalone.py (age of the head position in the image, frame interval, late images, refused pairs, judder, from the OFXR flight log).' `
  'How it looks and how the controls feel; whether DCS takes its world time and the stick there too.' $arms $pre `
  @('2 DCS starts, F-4E ramp and F-16 on autopilot', 'Ctrl+Alt+Shift+Home pressed once into DCS in each (kept in front)', 'the flown copy''s ofxr_bridge.ini start_hold_us written live') 'pilot'
$sc | Add-Member -NotePropertyName diagnostics -NotePropertyValue ([pscustomobject]@{ pose_records = '1' }) -Force

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$ofxr = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter 'XR_APILAYER_XRFrameBridge*.dll' -ErrorAction SilentlyContinue)
foreach ($key in 'start_hold_us', 'pose_records', 'busy_wait_us') {   # the DLL holds a key's name in UTF-16
  $wide = $key.ToCharArray() -join "`0"
  $has = @($ofxr | Where-Object { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)).Contains($wide, [StringComparison]::Ordinal) })
  Row "OFXR knows $key" $(if ($ofxr.Count -and $has.Count -eq $ofxr.Count) { 'OK' } else { 'FAIL' }) $(if ($has.Count) { ($has | ForEach-Object Name) -join ', ' } else { "PACKAGE TOO OLD: no $key in $($ofxr.Count) OFXR DLL(s)" })
}
Test-Tools @{ 'census mission' = $Ramp; 'air mission' = $Air } `
  @('readout_holdalone.py', 'readout_starthold.py', 'readout_busywait.py', 'start_check.py', 'readout_verify2933.py') @('startcheck', 'watchdog', 'key', 'copyini', 'orbit')
# the check on 1055, 1239 and 2113 of the very files that will judge: the sha is of the three texts with LF, as the reader's sha16()
$bytes = [byte[]]@($Reader, (Join-Path $Live 'readout_starthold.py'), (Join-Path $Live 'readout_busywait.py') | ForEach-Object { [Text.Encoding]::Latin1.GetBytes([Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_)).Replace("`r`n", "`n")) })
$sha = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes)).ToLowerInvariant().Substring(0, 16)
$ck = Join-Path $Live "$Item\check-$sha.json"
$cv = $(if (Test-Path -LiteralPath $ck) { [string](Get-Content -LiteralPath $ck -Raw | ConvertFrom-Json).verdict } else { 'not run' })
Row 'the reader passed its check on 1055, 1239 and 2113' $(if ($cv -eq 'PASS') { 'OK' } else { 'FAIL' }) "$cv ($ck)"
# 1 0 0 1 0 1 1 0 in runs is 1 0 1 0 1 0; the try before it and the end behind it are 1 0 each
foreach ($a in $arms) {
  $n = $Plans[$a.name].Count; $w = @($a.schedule | Where-Object do -eq 'copyini')
  $hold = @($w | ForEach-Object { $_.set['start_hold_us'] }) -join ' '
  $busy = @($w | Where-Object { $_.set.Contains('busy_wait_us') } | ForEach-Object { $_.set['busy_wait_us'] }) -join ' '
  $b = @($a.schedule | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ [01]$' } | ForEach-Object { $_.label.Split(' ')[2] }) -join ' '
  $want = "0 $((@('8000 0') * (2 + 3 * $n / 8)) -join ' ')"
  Row "the plan ($($a.name))" $(if ($b -eq ($Plans[$a.name] -join ' ') -and $hold -eq $want -and $busy -eq '0') { 'OK' } else { 'FAIL' }) "$n blocks, start_hold_us $hold, busy_wait_us $busy"
}
$min = (($arms | Measure-Object estSeconds -Sum).Sum + 270 * $arms.Count) / 60
Row 'at most 20 min' $(if ($min -le 20) { 'OK' } else { 'FAIL' }) ('{0:N1} min' -f $min)
$pl = Write-Filled $Item $sc $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($cv -ne 'PASS') { Write-Host 'not flying: the reader has not passed its check (-Force does not help)'; exit 2 }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
