#Requires -Version 7
# fly-r12-fgoffset.ps1 (2026-12-15, written before any flight; not flown): OFXR 0237, `[ofxr] release_offset_unfit` 0 / 1 at fixed 2X on
# the F-4E ramp, where DCS does not make 45 frames a second. Read by readout_fgoffset.py; the rule is in its header.
# Two starts, the pilot profile with the frame generation key pressed once (Auto -> 2x), HoldPose: 'fgn' with DLSS 5 (the deciding one),
# 'fgf' without it. Each: lead, Auto 15 s, the key, 20 s to settle with the rule off, then 16 blocks of 20 s, the key written into the
# flown copy's ofxr_bridge.ini (OFXR takes it in live, record live_settings 237) in the order 1 0 0 1 0 1 1 0, twice. OFXR's per-frame
# records are on (the reader follows each frame to its refresh by its number). About 7.5 min of
# flight a start, 24 min in all with loading and closing.
# 2026-12-21 (readout_fgoffset.py's amendment of that day): 'fgn' flies alone (-Starts fgn); after the settle at 2X the reader's
# --early check ends the start when the frames lack their releases (pairs refused as busy, round 20261216-1055) or 2x is not held.
# 2026-12-21, a rider behind the last block (the queue night-1221.ps1 reads it; readout_fgoffset.py does not look there): the distant trees in the
# flat shadow pass. native_frame_gen=1 pauses frame generation (DLSS 5 stays as the start has it), [D3D] BillboardVbSpreadTiming=35 with a line
# every 5 s, 60 s in F1 (BillboardVbSpreadBlock 911) and 60 s in F2 (912), then the keys back to the defaults 0, 60, 0. About 3 min.
# 2026-12-22, in front of that rider, 'fgn' only: [ofxr] presenter_priority 2 0 0 2 0 2 2 0 2 0 0 2 in blocks of 20 s (0262), read by readout_fgprio.py. It begins
# behind the last write of release_offset_unfit, where readout_fgoffset.py's blocks and readout_fgring.py's window end: neither sees it. About 4.5 min.
#   pwsh -NoProfile -File fly-r12-fgoffset.ps1 -Trial <package> -Commit <sha prefix> [-Starts fgn | -Starts fgf -First <round of the other start>] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string[]]$Starts = @('fgn'), [string]$First = '',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'fgoffset'
$Starts = @($Starts | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
if (@($Starts | Where-Object { $_ -notin 'fgn', 'fgf' }).Count) { throw "unknown start: $($Starts -join ', ') (fgn, fgf)" }
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_fgoffset.py'
$FgKey = '36:7'                                                     # Ctrl+Alt+Shift+Home, as fly-r12-fgkeys.ps1
$Plan = @(1, 0, 0, 1, 0, 1, 1, 0) * 2                              # readout_fgoffset.py PLAN
function Unfit([int]$V) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ release_offset_unfit = "$V" } } }

function Native([int]$V) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ native_frame_gen = "$V" } } }

function Prio([int]$V) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ presenter_priority = "$V" } } }
$PrioPlan = @(2, 0, 0, 2, 0, 2, 2, 0, 2, 0, 0, 2)                # readout_fgprio.py PLAN

function New-Schedule([bool]$WithPrio) {
  # The key is 0 from Auto on, so that the offset is as before 0237 when the blocks start. It is written only where it changes: the layer
  # records changes, and the reader halves a stretch of two blocks. After the last block, a 0, a write of 1
  # ends it and a last 0 leaves the key as it is by default.
  $s = @(Lead) + @(Unfit 0) + @(Mark 'auto' 15) + @(StartCheck 'rampfg')
  $s += Step 'mark' @{ label = 'key 1' }
  $s += Step 'key' @{ vk = 36; mods = @(17, 18, 16) }
  $s += Mark 'settle' 20
  # readout_fgoffset.py, amendment of 2026-12-21: the settle at 2X must hold the key at 2x and a release for 95 % of its frames, or
  # the start ends here (round 20261216-1055: pairs refused as busy, 9 of 16 blocks under the rule's 90 %). Before any block.
  $s += Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_fgoffset.py' }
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
  if ($WithPrio) {
    $s += KeyStep 'D3D' @{ SmallExactLogSec = '2' }                 # the module's line with the render thread's own time
    $s += Mark 'prio settle' 5
    $k = 0; $prev = 0
    foreach ($v in $PrioPlan) { $k++; if ($v -ne $prev) { $s += Prio $v }; $s += Mark "prio $k $(if ($v) { 'on' } else { 'off' })" 20; $prev = $v }
    $s += Prio 0
    $s += Mark 'prio end' 3
    $s += KeyStep 'D3D' @{ SmallExactLogSec = '0' }
  }
  $s += Native 1
  $s += KeyStep 'D3D' @{ BillboardVbSpreadTiming = '35'; BillboardVbSpreadLogSec = '5' }
  $s += Mark 'trees settle' 15
  $s += KeyStep 'D3D' @{ BillboardVbSpreadBlock = '911' }
  $s += Mark 'trees f1' 60
  $s += KeyStep 'D3D' @{ BillboardVbSpreadBlock = '0' }
  $s += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }
  $s += Step 'wait' @{ seconds = 15 }
  $s += KeyStep 'D3D' @{ BillboardVbSpreadBlock = '912' }
  $s += Mark 'trees f2' 60
  $s += KeyStep 'D3D' @{ BillboardVbSpreadTiming = '0'; BillboardVbSpreadLogSec = '60'; BillboardVbSpreadBlock = '0' }
  $s += Native 0
  $s += Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }
  $s += Mark 'trees end' 5
  $s
}
$arms = @(foreach ($n in $Starts) { New-Arm $n $Ramp (New-Schedule ($n -eq 'fgn')) @{ frameGenModeKey = $FgKey; neuralRendering = ($n -eq 'fgn'); diagnosticRecorder = $true; diagnosticFrameRecords = $true } 30 })
# 2026-12-21: OFXR's memory registry runs with it, so that this start is also the one at 0 of fly-r12-fgring.ps1 (OFXR 0258); one line per category every 10 s, the same in every block
foreach ($a in $arms) { $a | Add-Member -NotePropertyName diagnostics -NotePropertyValue ([pscustomobject]@{ vram_registry = '1' }) -Force }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' } }
$sc = New-Scenario $Item 'fgoffset: OFXR 0237 release_offset_unfit 0 / 1, fixed 2X, F-4E ramp; readout_fgoffset.py (frame interval, offset, late and uneven images, latency, from the OFXR flight log).' `
  'How it looks; a scene that makes 45 frames a second (the rule does nothing there: replay and tests).' @($arms) $pre `
  @("$($arms.Count) DCS start(s), F-4E ramp", 'Ctrl+Alt+Shift+Home pressed once per start into DCS (kept in front)', 'the flown copy''s ofxr_bridge.ini release_offset_unfit written live, behind its blocks presenter_priority', 'behind the blocks: native_frame_gen and the trees'' GPU clock ([D3D] BillboardVbSpreadTiming) for 3 min, F1 and F2') 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$ofxr = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter 'XR_APILAYER_XRFrameBridge*.dll' -ErrorAction SilentlyContinue)
$has = @($ofxr | Where-Object { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)).Contains('OFXR_LiveReleaseOffsetUnfitV1', [StringComparison]::Ordinal) })
Row 'OFXR takes release_offset_unfit live (0237)' $(if ($has.Count) { 'OK' } else { 'FAIL' }) $(if ($has.Count) { ($has | ForEach-Object Name) -join ', ' } else { "PACKAGE TOO OLD: no OFXR_LiveReleaseOffsetUnfitV1 in $($ofxr.Count) OFXR DLL(s)" })
$k = (@('presenter_priority'.ToCharArray()) -join "`0") + "`0"; $has = @($ofxr | Where-Object { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)).Contains($k, [StringComparison]::Ordinal) }).Count
Row 'OFXR knows presenter_priority (0262, rider)' $(if ($has) { 'OK' } else { 'WARN' }) "$has of $($ofxr.Count) DLL(s); without it the blocks of release_offset_unfit still count"
Test-Tools @{ 'census mission' = $Ramp; 'readout_fgoffset.py' = $Reader } @('readout_fgoffset.py', 'start_check.py', 'readout_verify2933.py') @('startcheck', 'key', 'copyini', 'orbit', 'engineini')
Row 'payload has the trees'' clock (rider)' $(if ((Test-Path -LiteralPath $t.Payload) -and [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)).Contains('flat_billboard_ms=', [StringComparison]::Ordinal)) { 'OK' } else { 'WARN' }) 'flat_billboard_ms; without it the blocks still count'
$App = Join-Path $env:LOCALAPPDATA 'DcsControl'
$d = $null; try { $d = (Get-Content -LiteralPath (Join-Path $App 'draft.json') -Raw | ConvertFrom-Json).profile } catch { }
if ($d) { Row 'pilot profile: frame generation on, adaptive' $(if ([string]$d.frameGen -and [string]$d.frameGen -ne 'Off' -and $d.frameGenAdaptiveCadence -ne $false) { 'OK' } else { 'FAIL' }) "frameGen=$($d.frameGen), frameGenAdaptiveCadence=$($d.frameGenAdaptiveCadence) (the key starts from Auto)" }
else { Row 'pilot profile (draft.json)' 'WARN' "not readable here: $(Join-Path $App 'draft.json')" }
if ($First) { Row 'the other start' $(if (Test-Path -LiteralPath (Join-Path $First 'rig')) { 'OK' } else { 'FAIL' }) $First }
foreach ($a in $arms) {
  $w = @($a.schedule | Where-Object { $_.do -eq 'copyini' -and $null -ne $_.set.release_offset_unfit }).Count; $b = @($a.schedule | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ [01]$' }).Count
  Row "blocks ($($a.name))" $(if ($b -eq 16 -and $w -eq 15) { 'OK' } else { 'FAIL' }) "$b blocks, $w writes of the key, neuralRendering=$($a.profileOverrides.neuralRendering)"
  # the rider lies behind the blocks and leaves its four keys as they were
  $q = @{}; $early = $false; $seen = $false
  foreach ($x in $a.schedule) {
    if ($x.do -eq 'mark' -and $x.label -eq 'back to 0') { $seen = $true }
    if ($x.do -eq 'engineini' -or ($x.do -eq 'copyini' -and $null -ne $x.set.native_frame_gen)) { if (-not $seen) { $early = $true }; foreach ($y in $x.set.GetEnumerator()) { $q[$y.Key] = $y.Value } }
  }
  $z = "$($q.native_frame_gen)/$($q.BillboardVbSpreadTiming)/$($q.BillboardVbSpreadLogSec)/$($q.BillboardVbSpreadBlock)"
  Row "trees' rider ($($a.name))" $(if ($z -eq '0/0/60/0' -and -not $early) { 'OK' } else { 'FAIL' }) "behind the blocks: $(-not $early); native/timing/log/block at the end $z"
}
$pl = Write-Filled $Item $sc $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out (@($Reader, '--run', '@@ROUND@@') + $(if ($First) { @('--first', $First) } else { @() })) "readout-$Item.json" -DryRun:$DryRun)
