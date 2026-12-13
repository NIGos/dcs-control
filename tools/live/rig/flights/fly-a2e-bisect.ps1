#Requires -Version 7
# fly-a2e-bisect.ps1 (2026-12-11): one start of the a2e repro / bisect round (stall-bisect-plan.md, amendment ~12:30).
# Arm A = the a2engage start exactly as flown in fly-cand-stall.ps1 (block3\a2slots_v2.json arm a2_b1, foveated FG,
#         [ofxr] free_cadence=1 free_cadence_slots=1, 3 x 50 s windows), on the candidate (worker off by default).
# Arm B = the same with [ofxr] free_cadence=0; everything else identical (free_cadence_slots stays 1: read only with
#         free cadence on).
# One DCS start per call (one round folder): run-a2e-bisect.sh alternates A B A B and stops an arm at its first stall.
#   pwsh -NoProfile -File fly-a2e-bisect.ps1 -Trial <package> -Commit <sha prefix> -Arm A|B -N <1..6> [-PreflightOnly] [-DryRun]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [Parameter(Mandatory)][ValidateSet('A', 'B')][string]$Arm, [Parameter(Mandatory)][int]$N,
  [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $R12Repo = $Repo
$Item = 'a2ebis'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$name = 'a2e{0}_{1:d2}' -f $Arm, $N      # readout_stall.py group = the part before '_': a2eA / a2eB

# the a2engage start, built exactly as fly-cand-stall.ps1 builds it
$v2 = Join-Path $Live 'block3\a2slots_v2.json'
$s2 = Get-Content -LiteralPath $v2 -Raw | ConvertFrom-Json
$b = @($s2.arms | Where-Object name -eq 'a2_b1')[0]
$st = @(); $win = 0
foreach ($x in $b.schedule) {
  if ($x.do -eq 'mark' -and $x.label -eq 'hold') { break }
  if ($x.do -eq 'mark' -and $x.label -match '^win (\d+) a2 b$') { $win = [int]$Matches[1]; if ($win -gt 3) { break } }
  $st += $x
  if ($x.do -eq 'mark' -and $x.label -eq 'win 1 a2 b') { $st += Step 'watchdog' @{ item = 'a2engage'; reader = '@@LIVE@@\readout_a2engage.py' } }
}
$st += Step 'mark' @{ label = 'end' }
$w = Stamp-At $st
if ($Arm -eq 'B') { $b.ofxr.free_cadence = '0' }
$b.name = $name; $b.schedule = @($st); $b.seconds = [int](15 + $w + 5); $b.estSeconds = [int](5 + 15 + $w + 20)
$s2.name = 'a2engage'; $s2.arms = @($b); $s2.flyOrder = @($name); $s2.seconds = $b.seconds; $s2.keepDcsFront = $true
$s2.measures = "a2e stall bisect arm $Arm start $N on the candidate (worker off): readout_stall.py, pre-registered (stall-bisect-plan.md ~12:30)."

Write-Host "== pre-flight $Item arm $Arm start $N ($name) trial $Trial commit $Commit"
Test-Machine $soft
$t = Test-Trial $Trial @('rig autostart')
Test-Tools @{ 'a2slots v2 scene' = $v2; 'rig ext rig_orbit.lua' = (Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua') } @('readout_stall.py', 'readout_a2engage.py') @()
$want = $(if ($Arm -eq 'A') { '1' } else { '0' })
Row "arm $Arm ofxr keys" $(if ([string]$b.ofxr.free_cadence -eq $want -and [string]$b.ofxr.free_cadence_slots -eq '1') { 'OK' } else { 'FAIL' }) ($b.ofxr | ConvertTo-Json -Compress)
$hd = @(Get-CimInstance Win32_Process -Filter "Name = 'pwsh.exe'" -ErrorAction SilentlyContinue | Where-Object { $_.CommandLine -match 'hangdump\.ps1' })
Row 'hangdump watcher running' $(if ($hd.Count -eq 1) { 'OK' } else { $soft }) "$($hd.Count) process(es)"
$hl = Join-Path $Live 'dumps\hangdump.log'
$ws = @(Get-Content -LiteralPath $hl -ErrorAction SilentlyContinue | Where-Object { $_ -match 'watcher start' })
Row 'hangdump rev 5 (early trigger, every runner-N.txt)' $(if ($ws.Count -and $ws[-1] -match 'watcher start \(rev 5') { 'OK' } else { $soft }) $(if ($ws.Count) { $ws[-1] } else { 'no watcher start line' })
$pl = Write-Filled 'a2engage' $s2 $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
New-Item -ItemType Directory -Force (Join-Path $Live 'stall') | Out-Null
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live 'readout_stall.py'), '--a2ebisect', '--run', '@@ROUND@@') "readout-stall.json" -DryRun:$DryRun
exit $rc
