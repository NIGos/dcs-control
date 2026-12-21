#Requires -Version 7
# fly-r12-pinblock2.ps1 (2026-12-16): the pin block (fly-r12-pinblock.ps1) in a setting where it can answer: the same start, blocks and keys on fewer
# pixels, so that the render thread limits with room on the GPU, and two looks in flight that end a start which cannot answer (about 70 s and 3 min after
# FLY: "NO ANSWER"). Why, the sizes and the rule: readout_pinblock2.py (pre-registered in its docstring). ~22 min with the start, 6-8 if a look ends it.
#   pwsh -NoProfile -File fly-r12-pinblock2.ps1 -Trial <package> -Commit <sha prefix> [-MenuStart] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$MenuStart, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'pinblock2'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$val = @{ on = '3'; off = '0' }
$Reader = '@@LIVE@@\readout_pinblock2.py'
$st = @(Lead) + @(KeyStep 'D3D' @{ TreesByLimit = '0' }) + @(Mark 'settle' 10)
$st += @(KeyStep 'D3D' @{ TreesByLimit = '3' }) + @(Mark 'probe on' 35) + @(Step 'startcheck' @{ item = $Item; reader = $Reader })      # look 1
$st += @(KeyStep 'D3D' @{ TreesByLimit = '0' }) + @(Mark 'aa 1' 55) + @(Mark 'aa 2' 55) + @(Step 'watchdog' @{ item = $Item; reader = $Reader })      # look 2
$pat = @('off', 'on', 'on', 'off', 'on', 'off', 'off', 'on', 'off', 'on', 'on', 'off'); $cur = 'off'
for ($k = 1; $k -le $pat.Count; $k++) {
  $w = $pat[$k - 1]
  if ($w -ne $cur) { $st += KeyStep 'D3D' @{ TreesByLimit = $val[$w] }; $cur = $w }
  $st += Step 'mark' @{ label = "block $k $w" }
  $st += Step 'wait' @{ seconds = 60 }
}
$st += Step 'mark' @{ label = 'end' }
$st += KeyStep 'D3D' @{ TreesByLimit = '3' }; $st += Step 'wait' @{ seconds = 3 }
$arm = New-Arm 'pb2' $Heavy $st @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false }
$arm | Add-Member -NotePropertyName fgMode -NotePropertyValue 'normal' -Force
# fewer pixels, in the run's own copy of Quad Views' settings.cfg only
$arm | Add-Member -NotePropertyName quadviews -NotePropertyValue ([pscustomobject]@{ focus_multiplier = '0.5'; peripheral_multiplier = '0.10'; stereo_output_multiplier = '0.5' }) -Force
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' } }
$s = New-Scenario $Item 'pinblock2: the gain of the tree pin, TreesByLimit 3 / 0 live, 6 pairs of 60 s, heavy, FG off, DLSS 5 off, on fewer pixels so that the render thread limits (readout_pinblock2.py).' `
  "The gain at the pilot's own resolution, where the GPU can limit; the FG regime; DLSS 5; image quality$(if (-not $MenuStart) { '; a start from the menu (the rig loads the mission with DCS itself)' })." @($arm) $pre @('1 DCS start, heavy, FG off, DLSS 5 off', '[D3D] TreesByLimit switched live', 'Quad Views renders fewer pixels (this run only)', 'pilot profile copy (freeVram off, lowerMonitor off)') 'normal'

Write-Host "== pre-flight $Item (trial $Trial)"
Test-Machine $soft
$t = Test-Trial $Trial @('vb pin: places prepared', 'other buffers of 513-768 B', 'distant trees stock (spread and packing off')
Test-Tools @{ 'heavy mission' = $Heavy } @('readout_pinblock2.py', 'readout_pinblock.py', 'readout_vbgate.py', 'readout_refly.py', 'readout_block2.py', 'capcheck.py', 'readout_verify2933.py') @('engineini')
# the reader must know the words of the payload that flies: the old pin's load line has no "other buffers"
$hay = $(if (Test-Path -LiteralPath $t.Payload) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)) } else { '' })
$new = $hay.Contains('vb pin: places prepared', [StringComparison]::Ordinal) -and $hay.Contains('other buffers of 513-768 B', [StringComparison]::Ordinal)
Row 'the payload has the new pin' $(if ($new) { 'OK' } else { 'FAIL' }) 'its "places prepared" and "other buffers" lines, which the reader needs'
$sw = @($st | Where-Object do -eq 'engineini')
Row 'key switches' $(if ($sw.Count -eq 12 -and $sw[-1].set.TreesByLimit -eq '3') { 'OK' } else { 'FAIL' }) "$($sw.Count) writes of [D3D] TreesByLimit, the last to 3"
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live 'readout_pinblock2.py'), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun
exit $rc
