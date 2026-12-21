#Requires -Version 7
# fly-r12-rampfg.ps1 (2026-12-16, written before any flight; not flown): two questions in ONE start on the Germany ramp (TEST-METHOD.md 4), DLSS 5 on, HoldPose:
#   1. Q66, the observer of the distant trees' cull, under Auto, exactly the schedule of fly-r12-tcull.ps1 -Mission ramp: its two switch-ons, F1 then F2, off at the end.
#      Read by readout_logcheck.py with specs\tcull_observer.json.
#   2. OFXR 0237 release_offset_unfit at fixed 2X, exactly the schedule of fly-r12-fgoffset.ps1 'fgn'. Read by readout_fgoffset.py (its amendment of 2026-12-16).
# In between: the observer off, the cockpit, 20 s. Before both the check of the first three minutes. ~15 min with load and exit. Two receipts: tcull-ramp and fgoffset.
#   pwsh -NoProfile -File fly-r12-rampfg.ps1 -Trial <package> -Commit <sha prefix> [-Repo <worktree with the readers>] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Repo = '', [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $R12Repo = $(if ($Repo) { $Repo } else { Join-Path $Main '.claude\worktrees\r12-research-res3' })
$Item = 'fgoffset'   # the readers look for fgoffset_fgn_*
$Out = New-OutDir 'rampfg' -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_fgoffset.py'
$LogCheck = Join-Path $R12Repo 'tools\live\readers\readout_logcheck.py'; $Spec = Join-Path $R12Repo 'tools\live\readers\specs\tcull_observer.json'
$FgKey = '36:7'                                                     # Ctrl+Alt+Shift+Home, as fly-r12-fgkeys.ps1
$Plan = @(1, 0, 0, 1, 0, 1, 1, 0) * 2                              # readout_fgoffset.py PLAN
function Unfit([int]$V) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ release_offset_unfit = "$V" } } }
$noTrees = $(if ($PreflightOnly) { '' } else { Get-SmokeStop $Live 'tcull' (Get-Candidate $Trial) })   # an observer that does not read is not flown; the second question is
function New-Schedule {
  $s = @(Lead) + @(Unfit 0) + @(StartCheck 'rampfg')
  # 1. fly-r12-tcull.ps1
  if (-not $noTrees) {
  $s += KeyStep 'D3D' @{ TreeCull = '1' }
  $s += Mark 'f1' 60
  $s += KeyStep 'Suite' @{ PoseRotateDps = '20' }
  $s += Mark 'turn' 40
  $s += KeyStep 'Suite' @{ PoseRotateDps = '0' }
  $s += Mark 'f1 again' 10
  $s += KeyStep 'D3D' @{ TreeCull = '0' }
  $s += Step 'wait' @{ seconds = 5 }
  $s += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }
  $s += Step 'wait' @{ seconds = 10 }
  $s += KeyStep 'D3D' @{ TreeCull = '1' }
  $s += Mark 'f2' 90
  $s += KeyStep 'D3D' @{ TreeCull = '0' }
  $s += Step 'wait' @{ seconds = 5 }
  }
  # 2. fly-r12-fgoffset.ps1
  $s += Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }
  $s += Mark 'auto' 20
  $s += Step 'mark' @{ label = 'key 1' }
  $s += Step 'key' @{ vk = 36; mods = @(17, 18, 16) }
  $s += Mark 'settle' 20
  $k = 0; $prev = 0
  foreach ($v in $Plan) {
    $k++
    if ($v -ne $prev) { $s += Unfit $v }
    $s += Mark "block $k $v" 20
    $prev = $v
  }
  $s += Unfit 1
  $s += Mark 'end' 3
  $s += Unfit 0
  $s += Mark 'back to 0' 2
  $s
}
$arm = New-Arm 'fgn' $Ramp (New-Schedule) @{ frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; frameGenModeKey = $FgKey; neuralRendering = $true; diagnosticRecorder = $true; diagnosticFrameRecords = $true } 60
$suite = [ordered]@{ HoldPose = '1'; PoseRotateDps = '0'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'
  SrvSpanCount = '0'; BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }
  Suite = $suite; Governor = [ordered]@{ Enabled = '0' }; D3D = [ordered]@{ TreeCull = '0'; TreeCullLogSec = '10' } }
$sc = New-Scenario $Item 'rampfg: the observer of the distant trees'' cull under Auto (specs\tcull_observer.json), then OFXR 0237 release_offset_unfit 0 / 1 at fixed 2X (readout_fgoffset.py).' `
  'Any gain of the cull (nothing is drawn differently); how the frames look; a scene that makes 45 frames a second.' @($arm) $pre `
  @('1 DCS start, F-4E ramp', 'the head turns 20 degrees a second for 40 s', 'Ctrl+Alt+Shift+Home pressed once into DCS (kept in front)', 'the flown copy''s ofxr_bridge.ini release_offset_unfit written live') 'pilot'

Write-Host "== pre-flight rampfg (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$bytes = $(if (Test-Path -LiteralPath $t.Payload) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)) } else { '' })
Row 'payload has the observer' $(if ($bytes.Contains('tree cull: observer on', [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) "string 'tree cull: observer on'"
$ofxr = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter 'XR_APILAYER_XRFrameBridge*.dll' -ErrorAction SilentlyContinue)
$has = @($ofxr | Where-Object { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)).Contains('OFXR_LiveReleaseOffsetUnfitV1', [StringComparison]::Ordinal) })
Row 'OFXR takes release_offset_unfit live (0237)' $(if ($has.Count) { 'OK' } else { 'FAIL' }) $(if ($has.Count) { ($has | ForEach-Object Name) -join ', ' } else { "PACKAGE TOO OLD: no OFXR_LiveReleaseOffsetUnfitV1 in $($ofxr.Count) OFXR DLL(s)" })
Test-Tools @{ 'census mission' = $Ramp; 'readout_logcheck.py' = $LogCheck; 'tcull_observer.json' = $Spec } @('readout_fgoffset.py', 'start_check.py', 'readout_verify2933.py') @('startcheck', 'key', 'copyini', 'orbit', 'engineini')
$w = @($arm.schedule | Where-Object do -eq 'copyini').Count; $b = @($arm.schedule | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ [01]$' }).Count
$on = @($arm.schedule | Where-Object { $_.do -eq 'engineini' -and $_.set.TreeCull }); $sets = @($on | ForEach-Object { $_.set.TreeCull }); $k1 = [Array]::IndexOf(@($arm.schedule | ForEach-Object { [string]$_.label }), 'key 1')   # an array's own .set is a method
if ($noTrees) { Row 'the trees'' half' 'WARN' "left out: $noTrees" }
Row 'the plan' $(if ($b -eq 16 -and $w -eq 15 -and $noTrees) { 'OK' } elseif ($b -eq 16 -and $w -eq 15 -and ($sets -join '') -eq '1010' -and [Array]::IndexOf(@($arm.schedule), $on[-1]) -lt $k1) { 'OK' } else { 'FAIL' }) "$b blocks, $w writes of release_offset_unfit; TreeCull $($sets -join ' '), off before the key"
$pl = Write-Filled $Item $sc $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight 'rampfg' $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$t0 = Get-Date
$rc = Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun
if ($DryRun) { exit $rc }
$j = Get-Receipt $Live $Item $t0 (Get-Candidate $Trial)
if ($j -and -not $noTrees) {   # the trees' answer stands whatever becomes of the second half
  & py -3 -I $LogCheck --spec $Spec --run $j.round | Out-Host
  $vj = Join-Path $j.round 'readout-logcheck-tcull_observer.json'
  $v = $(if (Test-Path -LiteralPath $vj) { [string](Get-Content -LiteralPath $vj -Raw | ConvertFrom-Json).verdict } else { 'NO READ-OUT' })
  Write-Last (Join-Path $Live 'tcull-ramp\last-tcull-ramp.json') 'tcull-ramp' $j.round $v $Trial ([string](Get-Content -LiteralPath (Join-Path $Out "$Item.json") -Raw | ConvertFrom-Json).profileOverrides.engineDevPayloadPath)
  Write-Host "VERDICT tcull-ramp: $v"
}
exit $rc
