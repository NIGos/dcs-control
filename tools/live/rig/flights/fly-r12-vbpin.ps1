#Requires -Version 7
# fly-r12-vbpin.ps1 (2026-12-11): VB pin at creation with Packed distant trees ON (shipped) vs pin off, FG off, DLSS 5 off,
# heavy_germany_f4 (CPU-bound). The pin acts at the mission load, so every block is a mission leg (rig 'restart'): 6 DCS starts
# (arms vp1..vp6) x 4 legs in ABBA order (odd: off on on off, even: on off off on) = 12 pairs. Pre-registered rule:
# readout_vbpinpack.py docstring (the vbpin criterion of readout_refly.py). ~90 min. Needs the verify vsound arm's pin_legs to
# show that a restart re-creates the billboard VBs (else the design cannot engage: do not fly).
#   pwsh -NoProfile -File fly-r12-vbpin.ps1 [-Trial <package>] [-Starts 6] [-PreflightOnly] [-DryRun] [-Force]
param([string]$Trial = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r12', [int]$Starts = 6,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$Item = 'vbpinpack'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = '@@LIVE@@\readout_vbpinpack.py'
function PinKey([string]$V) { KeyStep 'D3D' @{ BillboardPinAtCreation = $V } }
$arms = @()
for ($n = 1; $n -le $Starts; $n++) {
  $ord = $(if ($n % 2) { @('off', 'on', 'on', 'off') } else { @('on', 'off', 'off', 'on') })
  $st = @(Lead) + @(Step 'wait' @{ seconds = 20 })
  for ($k = 1; $k -le 4; $k++) {
    if ($k -gt 1) {
      $st += PinKey $(if ($ord[$k - 1] -eq 'on') { '1' } else { '0' }); $st += Step 'wait' @{ seconds = 5 }
      $st += Step 'restart' @{ label = "leg $k $($ord[$k - 1])"; timeoutSec = 180; view = 'cockpit'; awakeSec = 45 }
      $st += Step 'wait' @{ seconds = 20 }
    }
    $st += Step 'mark' @{ label = "block $k $($ord[$k - 1])" }
    $st += Step 'wait' @{ seconds = 60 }
    $st += Step 'mark' @{ label = "load $k" }
    if ($k -eq 1) { $st += Step 'watchdog' @{ item = $Item; reader = $Reader } }   # after block 1 (its window closed): engagement of leg 1
  }
  $st += PinKey '0'; $st += Step 'mark' @{ label = 'end' }
  $a = New-Arm "vp$n" '@@HEAVY@@' $st @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false } 270
  $a | Add-Member -NotePropertyName engineIniPre -NotePropertyValue ([pscustomobject]@{ D3D = [pscustomobject]@{ BillboardPinAtCreation = $(if ($ord[0] -eq 'on') { '1' } else { '0' }) } }) -Force
  $a | Add-Member -NotePropertyName fgMode -NotePropertyValue 'normal' -Force
  $arms += $a
}
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' } }
$s = New-Scenario $Item ('vbpinpack: [D3D] BillboardPinAtCreation 1 vs 0 with the shipped Packed distant trees (BillboardPack / BillboardVbSpread / BillboardPrefilterCache as the app writes them), ' +
  'FG off, DLSS 5 off, heavy_germany_f4, each block a mission leg (pin acts at the load), 6 starts x ABBA legs = 12 pairs. readout_vbpinpack.py: GO upper < 0, PASS upper < +0.15, KILL lower > 0; INVALID A/A > 0.50 / CPU share < 0.60 / engagement.') `
  'Other scenes; the FG regime; packing off (the 12-09 GO).' $arms $pre @('6 DCS starts, 3 mission restarts each (VRAM grows per load)', 'pilot profile copy (freeVram off, lowerMonitor off), FG off, DLSS 5 off', '[D3D] BillboardPinAtCreation written per leg in the developer ini')
$s.mission = '@@HEAVY@@'
$s | Add-Member -NotePropertyName fgMode -NotePropertyValue 'normal' -Force

Write-Host "== pre-flight $Item (trial $Trial)"
Test-Machine $soft
$t = Test-Trial $Trial @('vb pin: load total', 'BillboardPinAtCreation')
Test-Tools @{ "heavy mission" = $Heavy } @('readout_vbpinpack.py', 'readout_refly.py', 'readout_block2.py', 'capcheck.py', 'readout_verify2933.py') @('restart', 'engineini')
$txt = ($s | ConvertTo-Json -Depth 20).Replace('@@HEAVY@@', ($Heavy | ConvertTo-Json).Trim('"'))
$s = $txt | ConvertFrom-Json
$okOrd = $true
foreach ($a in $s.arms) {
  $marks = @($a.schedule | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d (on|off)$' } | ForEach-Object { $_.label.Split(' ')[2] })
  $cur = [string]$a.engineIniPre.D3D.BillboardPinAtCreation; $want = @()
  foreach ($x in $a.schedule) { if ($x.do -eq 'engineini') { $cur = [string]$x.set.BillboardPinAtCreation }; if ($x.do -eq 'mark' -and $x.label -match '^block \d (on|off)$') { $want += $(if ($cur -eq '1') { 'on' } else { 'off' }) } }
  if (($marks -join ',') -ne ($want -join ',') -or $marks.Count -ne 4 -or @($a.schedule | Where-Object do -eq 'restart').Count -ne 3) { $okOrd = $false }
}
Row 'pin key at every block mark, 3 restarts per start' $(if ($okOrd) { 'OK' } else { 'FAIL' }) "$($s.arms.Count) starts"
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live 'readout_vbpinpack.py'), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun
exit $rc
