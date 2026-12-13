#Requires -Version 7
# fly-r12-w11.ps1 (2026-12-12, written before any flight): queue Q21, W-11 "prefilter from notes" ([D3D]
# BillboardPrefilterNotes, perf/w11-prefilter-notes built on r12/integ). Rules pre-registered in readout_w11notes.py's
# docstring (2026-12-11), unchanged. TWO starts, heavy_germany_f4.miz, FG off, DLSS 5 off, HoldPose, the shipped trees
# (block5\cum_heavy.json D3D keys) plus BillboardVbSpreadLogSec 15:
#   w11v  BillboardPrefilterNotes=2 from the start; Lead, settle 20 s, "win 1..4 verify" 90 s each.
#   w11ab BillboardPrefilterNotes=0 at the start; Lead, settle 20 s, "aa 1" / "aa 2" 45 s (key 0), then 24 x 60 s blocks in
#         ABBA order on off off on (x6), the key written live before each switch; back to 0, "end".
#   pwsh -NoProfile -File fly-r12-w11.ps1 -Trial <package> -Commit <sha prefix> -Payload <DcsQvCullPayload.dll> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [Parameter(Mandatory)][string]$Payload,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'w11notes'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_w11notes.py'
$Wd = Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_w11notes.py' }
function NotesKey([string]$V) { KeyStep 'D3D' @{ BillboardPrefilterNotes = $V } }

$v = @(Lead) + @(Mark 'settle' 20)
for ($k = 1; $k -le 4; $k++) { $v += Step 'mark' @{ label = "win $k verify" }; if ($k -eq 2) { $v += $Wd }; $v += Step 'wait' @{ seconds = 90 } }
$v += Step 'mark' @{ label = 'end' }
$armV = New-Arm 'w11v' $Heavy $v @{ frameGen = 'Off'; neuralRendering = $false } 120

$pat = @('on', 'off', 'off', 'on')
$b = @(Lead) + @(Mark 'settle' 20) + @(NotesKey '0')
foreach ($q in 1, 2) { $b += Mark "aa $q" 45 }
$cur = '0'
for ($i = 1; $i -le 24; $i++) {
  $w = $pat[($i - 1) % 4]; $val = $(if ($w -eq 'on') { '1' } else { '0' })
  if ($val -ne $cur) { $b += NotesKey $val; $cur = $val }
  $b += Step 'mark' @{ label = "block $i $w" }
  if ($i -eq 3) { $b += $Wd }
  $b += Step 'wait' @{ seconds = 60 }
}
$b += NotesKey '0'; $b += Step 'mark' @{ label = 'end' }
$armB = New-Arm 'w11ab' $Heavy $b @{ frameGen = 'Off'; neuralRendering = $false } 120

$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$d3d['BillboardVbSpreadLogSec'] = '15'; $d3d['BillboardPrefilterNotes'] = '2'
$suite = [ordered]@{ HoldPose = '1'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'; SrvSpanCount = '0'
  BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = $suite; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure }
$s = New-Scenario $Item 'Q21 W-11 (readout_w11notes.py, pre-registered 2026-12-11): w11v verify BillboardPrefilterNotes=2, 4 x 90 s; w11ab A/A 2 x 45 s + 24 x 60 s ABBA key 1/0, heavy, FG off, DLSS 5 off, HoldPose.' `
  'The pilot regime (FG / DLSS 5); other scenes.' @($armV, $armB) $pre `
  @('2 DCS starts (~45 min)', 'research payload (perf/w11-prefilter-notes) for these starts only', '[Governor] Enabled 0 for these starts') 'normal'
# each arm's start value as an arm-level ini override (the rig merges it on the scenario's)
$armV | Add-Member -NotePropertyName engineIniPre -NotePropertyValue ([pscustomobject]@{ D3D = [pscustomobject]@{ BillboardPrefilterNotes = '2' } }) -Force
$armB | Add-Member -NotePropertyName engineIniPre -NotePropertyValue ([pscustomobject]@{ D3D = [pscustomobject]@{ BillboardPrefilterNotes = '0' } }) -Force

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit, payload $Payload)"
Test-Machine $soft
$t = Test-Trial $Trial @()
Row 'branch payload' $(if (Test-Path -LiteralPath $Payload) { 'OK' } else { 'FAIL' }) "$Payload (sha $(if (Test-Path -LiteralPath $Payload) { (Sha $Payload).Substring(0, 12) }))"
$hay = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($Payload))
Row "payload string 'prefilter notes'" $(if ($hay.Contains('prefilter notes', [StringComparison]::Ordinal)) { 'OK' } else { 'WARN' }) 'format strings may be split'
Test-Tools @{ 'heavy mission' = $Heavy; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json') } @('readout_w11notes.py', 'readout_refly.py', 'capcheck.py') @('orbit', 'engineini')
$pl = Write-Filled $Item $s $Out $Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun
exit $rc
