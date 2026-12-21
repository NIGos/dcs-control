#Requires -Version 7
# fly-r12-busywait.ps1 (2026-12-16, written before any flight; not flown): OFXR 0145, `[ofxr] busy_wait_us` 0 / 2000 at fixed 2X on the F-4E ramp (Q24, W-21).
# Read by readout_busywait.py; the rules are in its header. One start 'bw2', the scene of round 20261216-1055 (DLSS 5 on, the frame generation key pressed
# once from Auto, HoldPose): lead, the check of the first three minutes, Auto 20 s, the key, 20 s to settle, then 16 blocks of 20 s, the key written into the
# flown copy's ofxr_bridge.ini (OFXR takes it in live, record live_settings 145) in the order 1 0 0 1 0 1 1 0, twice. About 13 min with load and exit.
# It does not fly unless this very reader has passed its check on 1055's log:
#   py -3 -I test_readout_busywait.py
#   py -3 -I readout_busywait.py --aa <runs>\20261216-1055\rig\fgoffset_fgn_1216-1056_off\ofxr-bridge-flight-20261216-105728-pid23036.log
#   pwsh -NoProfile -File fly-r12-busywait.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'busywait'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_busywait.py'
$FgKey = '36:7'                                                     # Ctrl+Alt+Shift+Home, as fly-r12-fgkeys.ps1
$Plan = @(1, 0, 0, 1, 0, 1, 1, 0) * 2                              # readout_busywait.py PLAN; 1 = 2000 us
function Wait-Key([int]$V) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ busy_wait_us = "$(2000 * $V)" } } }

function New-Schedule {
  # Written only where it changes: the layer records changes, and the reader halves a stretch of two blocks. After the last block, a 0, a write of 1
  # ends it and a last 0 leaves the key as it is by default.
  $s = @(Lead) + @(Wait-Key 0) + @(StartCheck 'rampfg')
  $s += Mark 'auto' 20
  $s += Step 'mark' @{ label = 'key 1' }
  $s += Step 'key' @{ vk = 36; mods = @(17, 18, 16) }
  $s += Mark 'settle' 20
  $k = 0; $prev = 0
  foreach ($v in $Plan) {
    $k++
    if ($v -ne $prev) { $s += Wait-Key $v }
    $s += Mark "block $k $v" 20
    $prev = $v
  }
  $s += Wait-Key 1
  $s += Mark 'end' 3
  $s += Wait-Key 0
  $s += Mark 'back to 0' 2
  $s
}
$arm = New-Arm 'bw2' $Ramp (New-Schedule) @{ frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; frameGenModeKey = $FgKey; neuralRendering = $true; diagnosticRecorder = $true; diagnosticFrameRecords = $true } 30
# as round 1055 flew it, without the trees' observer
$suite = [ordered]@{ HoldPose = '1'; PoseRotateDps = '0'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'
  SrvSpanCount = '0'; BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = $suite; Governor = [ordered]@{ Enabled = '0' } }
$sc = New-Scenario $Item 'busywait: OFXR 0145 busy_wait_us 0 / 2000, fixed 2X, F-4E ramp; readout_busywait.py (refused pairs, long holds, frame interval, latency, from the OFXR flight log).' `
  'How it looks; a scene where the GPU is in time (no pair is refused there).' @($arm) $pre `
  @('1 DCS start, F-4E ramp', 'Ctrl+Alt+Shift+Home pressed once into DCS (kept in front)', 'the flown copy''s ofxr_bridge.ini busy_wait_us written live') 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$wide = 'busy_wait_us'.ToCharArray() -join "`0"                      # the DLL holds the key's name in UTF-16
$ofxr = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter 'XR_APILAYER_XRFrameBridge*.dll' -ErrorAction SilentlyContinue)
$has = @($ofxr | Where-Object { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)).Contains($wide, [StringComparison]::Ordinal) })
Row 'OFXR takes busy_wait_us (0145)' $(if ($has.Count) { 'OK' } else { 'FAIL' }) $(if ($has.Count) { ($has | ForEach-Object Name) -join ', ' } else { "PACKAGE TOO OLD: no busy_wait_us in $($ofxr.Count) OFXR DLL(s)" })
Test-Tools @{ 'census mission' = $Ramp; 'readout_busywait.py' = $Reader } @('readout_busywait.py', 'start_check.py', 'readout_verify2933.py') @('startcheck', 'key', 'copyini', 'orbit')
# the check on 1055 of the very file that will judge: the sha is of the text with LF, as the reader's sha16()
$bytes = [Text.Encoding]::Latin1.GetBytes([Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($Reader)).Replace("`r`n", "`n"))
$sha = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes)).ToLowerInvariant().Substring(0, 16)
$aa = Join-Path $Live "$Item\aa-$sha.json"
$av = $(if (Test-Path -LiteralPath $aa) { [string](Get-Content -LiteralPath $aa -Raw | ConvertFrom-Json).verdict } else { 'not run' })
Row 'the reader passed its check on 1055' $(if ($av -eq 'PASS') { 'OK' } else { 'FAIL' }) "$av ($aa)"
$w = @($arm.schedule | Where-Object do -eq 'copyini'); $b = @($arm.schedule | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ [01]$' }).Count
$vals = @($w | ForEach-Object { $_.set['busy_wait_us'] }) -join ' '
Row 'the plan' $(if ($b -eq 16 -and $vals -eq '0 2000 0 2000 0 2000 0 2000 0 2000 0 2000 0 2000 0') { 'OK' } else { 'FAIL' }) "$b blocks, busy_wait_us $vals"
$pl = Write-Filled $Item $sc $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
