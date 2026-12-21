#Requires -Version 7
# fly-r12-starthold.ps1 (2026-12-16, written before any flight; not flown): OFXR 0238, `[ofxr] start_hold_us` 0 / 8000 at fixed 2X on the F-4E ramp, alone
# (part A) and with busy_wait_us 2000 (part B). Read by readout_starthold.py; the rules are in its header. One start 'sh', the scene of 20261216-1239 but
# with the head not held by the rig: the pose record finds a frame's xrLocateViews by the orientation it got. Lead, the check of the first three minutes,
# Auto, the frame generation key, 24 s at 2X, a try of the hold, the gate, part A (8 blocks of 20 s), its check, part B (16 blocks). The gate ends a start
# that cannot answer about 4 minutes in, part A's check one whose answer is already no. About 15 min with load and exit.
# It does not fly unless this very reader has passed its check on the logs of 1055 and 1239:
#   py -3 -I test_readout_starthold.py
#   py -3 -I readout_starthold.py --check <1055's OFXR flight log> <1239's>
#   pwsh -NoProfile -File fly-r12-starthold.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'starthold'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Looks = 2                                                           # the gate after the try and part A's check (fly-r12-lib.ps1 allows one otherwise)
$Reader = Join-Path $Live 'readout_starthold.py'
$FgKey = '36:7'                                                     # Ctrl+Alt+Shift+Home, as fly-r12-fgkeys.ps1
$PlanA = @(1, 0, 0, 1, 0, 1, 1, 0); $PlanB = $PlanA * 2            # readout_starthold.py PLAN_A, PLAN_B
function Hold-Key([int]$V, [switch]$Busy) {                         # both keys in one write: the layer takes them in together
  $set = [ordered]@{ start_hold_us = "$(8000 * $V)" }; if ($Busy) { $set['busy_wait_us'] = "$(2000 * $V)" }
  Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = $set }
}
function Look([string]$Stage) {                                     # part A's "no" is an answer: the rig ends the schedule and closes DCS normally
  $w = @{ item = $Item; reader = '@@LIVE@@\readout_starthold.py'; plan = $Stage }; if ($Stage -eq 'partA') { $w['endOn'] = 'part A:' }
  Step 'watchdog' $w
}
function Blocks([string]$Part, $Plan, [switch]$Busy) {
  # Written only where it changes: the layer records changes, and the reader halves a stretch of two blocks. After the last block, a 0, a write of 1 ends
  # it and a last 0 leaves the keys as they are by default.
  $s = @(); $k = 0; $prev = 0
  foreach ($v in $Plan) {
    $k++
    if ($v -ne $prev) { $s += Hold-Key $v -Busy:$Busy }
    $s += Mark "$Part $k $v" 20
    $prev = $v
  }
  $s += Hold-Key 1 -Busy:$Busy
  $s += Mark "end $Part" 3
  $s += Hold-Key 0 -Busy:$Busy
  $s
}
function New-Schedule {
  $s = @(Lead) + @(Hold-Key 0 -Busy) + @(StartCheck 'rampfg')
  $s += Mark 'auto' 20
  $s += Step 'mark' @{ label = 'key 1' }
  $s += Step 'key' @{ vk = 36; mods = @(17, 18, 16) }
  $s += Mark 'settle' 24
  $s += Hold-Key 1
  $s += Mark 'try' 8
  $s += Hold-Key 0
  $s += Mark 'after the try' 3
  $s += Look 'gate'
  $s += Mark 'before A' 5
  $s += Blocks 'blockA' $PlanA
  $s += Mark 'after A' 3
  $s += Look 'partA'
  $s += Mark 'before B' 5
  $s += Blocks 'blockB' $PlanB -Busy
  $s += Mark 'back to 0' 2
  $s
}
$arm = New-Arm 'sh' $Ramp (New-Schedule) @{ frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; frameGenModeKey = $FgKey; neuralRendering = $true; diagnosticRecorder = $true; diagnosticFrameRecords = $true } 60
# as round 1239 flew it, the head free
$suite = [ordered]@{ HoldPose = '0'; PoseRotateDps = '0'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'
  SrvSpanCount = '0'; BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = $suite; Governor = [ordered]@{ Enabled = '0' } }
$sc = New-Scenario $Item 'starthold: OFXR 0238 start_hold_us 0 / 8000, alone and with busy_wait_us 2000, fixed 2X, F-4E ramp; readout_starthold.py (age of the head position in the image, refused pairs, frame interval, late images, from the OFXR flight log).' `
  'How the controls feel with the later read; scenes where DCS waits less in its frame.' @($arm) $pre `
  @('1 DCS start, F-4E ramp', 'Ctrl+Alt+Shift+Home pressed once into DCS (kept in front)', 'the flown copy''s ofxr_bridge.ini start_hold_us and busy_wait_us written live') 'pilot'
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
Test-Tools @{ 'census mission' = $Ramp; 'readout_starthold.py' = $Reader; 'readout_busywait.py' = (Join-Path $Live 'readout_busywait.py') } `
  @('readout_starthold.py', 'readout_busywait.py', 'start_check.py', 'readout_verify2933.py') @('startcheck', 'watchdog', 'endedBy', 'key', 'copyini', 'orbit')
# the check on 1055 and 1239 of the very files that will judge: the sha is of both texts with LF, as the reader's sha16()
$bytes = [byte[]]@($Reader, (Join-Path $Live 'readout_busywait.py') | ForEach-Object { [Text.Encoding]::Latin1.GetBytes([Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_)).Replace("`r`n", "`n")) })
$sha = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes)).ToLowerInvariant().Substring(0, 16)
$ck = Join-Path $Live "$Item\check-$sha.json"
$cv = $(if (Test-Path -LiteralPath $ck) { [string](Get-Content -LiteralPath $ck -Raw | ConvertFrom-Json).verdict } else { 'not run' })
Row 'the reader passed its check on 1055 and 1239' $(if ($cv -eq 'PASS') { 'OK' } else { 'FAIL' }) "$cv ($ck)"
$w = @($arm.schedule | Where-Object do -eq 'copyini')
$hold = @($w | ForEach-Object { $_.set['start_hold_us'] }) -join ' '
$busy = @($w | Where-Object { $_.set.Contains('busy_wait_us') } | ForEach-Object { $_.set['busy_wait_us'] }) -join ' '
$b = @('A', 'B' | ForEach-Object { $p = $_; @($arm.schedule | Where-Object { $_.do -eq 'mark' -and $_.label -match "^block$p \d+ [01]$" }).Count }) -join ' '
$quad = (@('8000 0') * 4) -join ' '                                  # a part of 8 blocks is 1 0 1 0 1 0 in runs, then the end's 1 0
$okPlan = $b -eq '8 16' -and $hold -eq "0 8000 0 $quad $(@('8000 0') * 7 -join ' ')" -and $busy -eq "0 $(@('2000 0') * 7 -join ' ')"
Row 'the plan' $(if ($okPlan) { 'OK' } else { 'FAIL' }) "$b blocks, start_hold_us $hold, busy_wait_us $busy"
$pl = Write-Filled $Item $sc $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
