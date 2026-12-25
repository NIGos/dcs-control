#Requires -Version 7
# fly-r12-fgoffset3.ps1 (2026-12-22, written before its flight): fly-r12-fgoffset2.ps1 with both recorders off in all blocks alike, about 3 ms more a frame (round 20261222-0519).
# Why: in round 20261222-0739 DCS made its own frames in 20.4 ms, close to the 22.2 of 45 a second, and the rule went on and off (offset 1.19 ms with the key at 1). Here a frame does
# not fit at all. Rules, blocks and reader unchanged. [D3D] CubeOverlap=2 rides along (every second frame, both sides alike): broken + lost must stay few, never OFF.
# fly-r12-fgoffset2.ps1 (2026-12-22, written before any flight): OFXR 0237 release_offset_unfit and, behind it, 0262 presenter_priority, in ONE start where the CPU keeps DCS under
# 45 frames a second at fixed 2X. In place of fly-r12-fgoffset.ps1 -Starts fgn, whose scene (the ramp, DLSS 5 on) is now limited by the GPU: pairs refused as busy in 4-11 % of the frames.
# Heavy mission, DLSS 5 off, DCS.exe held to six cores (fly-r12-levers.ps1 -Cores 6: 48.6 fps, render thread 97 %, GPU 81 % with frame generation off, round 20261222-0519). Both
# keys are live. The blocks and values are fly-r12-fgoffset.ps1's; its trees' rider is not here. Read by readout_fgoffset2.py (its header has the rules). The early check behind the
# settle at 2X ends the start after about 4 minutes when DCS makes 45, or when pairs are refused.
#   pwsh -NoProfile -File fly-r12-fgoffset2.ps1 -Trial <package> -Commit <sha prefix> [-Cores 6|0] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [ValidateSet(0, 6)][int]$Cores = 6, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'fgoffset2'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_fgoffset2.py'
$Mask = $(if ($Cores) { '0x{0:X}' -f ((1L -shl (2 * $Cores)) - 1) } else { '' })
function Ofxr([string]$K, [int]$V) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ $K = "$V" } } }
$Plan = @(1, 0, 0, 1, 0, 1, 1, 0) * 2                              # readout_fgoffset.py PLAN
$PrioPlan = @(2, 0, 0, 2, 0, 2, 2, 0, 2, 0, 0, 2)                  # readout_fgprio.py PLAN

$st = @(Lead) + @(Ofxr 'release_offset_unfit' 0) + @(Mark 'auto' 15) + @(StartCheck 'rampfg')
$st += Step 'mark' @{ label = 'key 1' }
$st += Step 'key' @{ vk = 36; mods = @(17, 18, 16) }               # Ctrl+Alt+Shift+Home: Auto -> 2x
$st += Mark 'settle' 20
$st += Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_fgoffset2.py' }
$k = 0; $prev = 0
foreach ($v in $Plan) { $k++; if ($v -ne $prev) { $st += Ofxr 'release_offset_unfit' $v }; $st += Mark "block $k $v" 20; $prev = $v }
$st += Ofxr 'release_offset_unfit' 1; $st += Mark 'end' 3
$st += Ofxr 'release_offset_unfit' 0; $st += Mark 'back to 0' 2
$st += KeyStep 'D3D' @{ SmallExactLogSec = '2' }
$st += Mark 'prio settle' 5
$k = 0; $prev = 0
foreach ($v in $PrioPlan) { $k++; if ($v -ne $prev) { $st += Ofxr 'presenter_priority' $v }; $st += Mark "prio $k $(if ($v) { 'on' } else { 'off' })" 20; $prev = $v }
$st += Ofxr 'presenter_priority' 0; $st += Mark 'prio end' 3
$st += KeyStep 'D3D' @{ SmallExactLogSec = '0' }

$arm = New-Arm 'cpu' $Heavy $st @{ frameGenModeKey = '36:7'; neuralRendering = $false; diagnosticRecorder = $true; diagnosticFrameRecords = $true } 30
if ($Mask) { $arm | Add-Member -NotePropertyName dcsAffinity -NotePropertyValue $Mask -Force }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' }; Model = [ordered]@{ ShadowRecorder = '0'; GBufferRecorder = '0' }; D3D = [ordered]@{ CubeOverlap = '2' } }
$s = New-Scenario $Item 'fgoffset2: OFXR 0237 release_offset_unfit 0 / 1, then 0262 presenter_priority 0 / 2, fixed 2X, DCS limited by the CPU (readout_fgoffset2.py).' `
  'How it looks; a DCS limited by the GPU; DLSS 5 on; a real six-core processor.' @($arm) $pre @('1 DCS start, heavy mission', 'Ctrl+Alt+Shift+Home pressed once into DCS (kept in front)', 'the flown copy''s ofxr_bridge.ini release_offset_unfit and presenter_priority written live', "DCS.exe held to $(if ($Mask) { $Mask } else { 'nothing: all cores' })") 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit, cores $Cores)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$dll = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter 'XR_APILAYER_XRFrameBridge*.dll' -ErrorAction SilentlyContinue | ForEach-Object { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)) })
$wide = (@('presenter_priority'.ToCharArray()) -join "`0") + "`0"
foreach ($n in @(@{ n = 'takes release_offset_unfit live (0237)'; s = 'OFXR_LiveReleaseOffsetUnfitV1' }, @{ n = 'knows presenter_priority (0262)'; s = $wide })) {
  $has = @($dll | Where-Object { $_.Contains($n.s, [StringComparison]::Ordinal) }).Count
  Row "OFXR $($n.n)" $(if ($has) { 'OK' } else { 'FAIL' }) "$has of $($dll.Count) DLL(s)"
}
Test-Tools @{ 'heavy mission' = $Heavy } @('readout_fgoffset2.py', 'readout_fgoffset.py', 'readout_fgprio.py', 'start_check.py', 'readout_verify2933.py') @('startcheck', 'key', 'copyini', 'engineini')
if ($Mask) {
  $cpu = @(Get-CimInstance Win32_Processor); $two = $cpu.Count -eq 1 -and $cpu[0].NumberOfLogicalProcessors -eq 2 * $cpu[0].NumberOfCores -and $cpu[0].NumberOfCores -gt $Cores
  Row "six of this processor's cores" $(if ($two) { 'OK' } else { 'FAIL' }) "$Mask of $($cpu[0].NumberOfCores) cores, $($cpu[0].NumberOfLogicalProcessors) threads"
  Row 'the runner holds DCS to them' $(if (Select-String -LiteralPath (Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1') -SimpleMatch 'function Set-DcsAffinity' -Quiet) { 'OK' } else { 'FAIL' }) ''
}
$w = @($st | Where-Object { $_.do -eq 'copyini' -and $_.set.Contains('release_offset_unfit') }).Count; $p = @($st | Where-Object { $_.do -eq 'copyini' -and $_.set.Contains('presenter_priority') })
$b = @($st | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ [01]$' }).Count; $pb = @($st | Where-Object { $_.do -eq 'mark' -and $_.label -match '^prio \d+ (on|off)$' }).Count
Row 'blocks' $(if ($b -eq 16 -and $w -eq 15 -and $pb -eq 12 -and $p[-1].set['presenter_priority'] -eq '0') { 'OK' } else { 'FAIL' }) "$b of release_offset_unfit ($w writes), $pb of presenter_priority ($($p.Count) writes, the last a $($p[-1].set['presenter_priority']))"
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
