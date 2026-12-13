#Requires -Version 7
# fly-r12-stall.ps1 (2026-12-11): the r12 start-up stall bisect, pre-registered in stall-bisect-plan.md. One round = up to 8
# DCS starts, ONE playlist item per start (the rig ends an item at its first failed arm; one start per item keeps the round
# going after a stall, and the rig's pilot-busy check before each item stops the round at the end of the current start).
# Unit: r12 with the pilot profile (FG, DLSS 5), qvbench_i23_f16_ap_nomap.miz, rig autostart, FLY, hold 30 s, two mission
# restarts with 30 s each, quit. Arms (stage 1):
#   W1  r12 as shipped (transport worker on)
#   W0  r12 + cheekyIni DcsTransportWorker=0 (the Cheeky log must say "transport worker not used: key off")
# Order: -Round 1 and 3: W1 W0 W0 W1 W1 W0 W0 W1; -Round 2: W0 W1 W1 W0 W0 W1 W1 W0; -Order overrides (comma list of arms).
# Read-out: readout_stall.py over this round and -Prior rounds (the stage so far). hangdump.ps1 (rev 2) runs beside it:
# mini + full dumps of a stalled DCS, logs of every start in live\keep\.
#   pwsh -NoProfile -File fly-r12-stall.ps1 -Round 1 [-Order W1,W0,...] [-Prior <round dir>,...] [-PreflightOnly] [-DryRun]
param([int]$Round = 1, [string]$Order = '', [string[]]$Prior = @(),
  [string]$Trial = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r12',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$Item = 'stall'
$Mission = Join-Path $Live 'missions\qvbench_i23_f16_ap_nomap.miz'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = '@@LIVE@@\readout_stall.py'
$ArmKeys = @{
  W1 = @{}
  W0 = @{ cheekyIni = [pscustomobject][ordered]@{ DcsTransportWorker = '0' } }
}
$seq = $(if ($Order) { @($Order -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ }) } elseif ($Round % 2 -eq 0) { @('W0', 'W1', 'W1', 'W0', 'W0', 'W1', 'W1', 'W0') } else { @('W1', 'W0', 'W0', 'W1', 'W1', 'W0', 'W0', 'W1') })
foreach ($g in $seq) { if (-not $ArmKeys.ContainsKey($g)) { throw "unknown arm '$g' (have: $($ArmKeys.Keys -join ', '))" } }

function Unit {
  $x = @(Mark 'hold 1' 30) + @(Step 'watchdog' @{ item = $Item; reader = $Reader })
  $x += Step 'restart' @{ label = 'r1'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
  $x += Mark 'hold 2' 30
  $x += Step 'restart' @{ label = 'r2'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
  $x += Mark 'hold 3' 30
  $x += Step 'mark' @{ label = 'end' }
  $x
}
$arms = @()
for ($i = 0; $i -lt $seq.Count; $i++) {
  $g = $seq[$i]
  $a = New-Arm ('{0}_r{1}_{2:d2}' -f $g, $Round, ($i + 1)) $Mission @(Unit) @{} 180
  foreach ($k in $ArmKeys[$g].Keys) { $a | Add-Member -NotePropertyName $k -NotePropertyValue $ArmKeys[$g][$k] -Force }
  $arms += $a
}
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2' } }
$s = New-Scenario $Item "stall bisect stage 1 round ${Round}: $($seq -join ' ') (W1 r12 as shipped, W0 + DcsTransportWorker=0); one start per item: autostart, FLY, 30 s, 2 restarts x 30 s; readout_stall.py (pre-registered in stall-bisect-plan.md)." `
  'Performance; image quality; anything after the third mission load.' $arms $pre @("$($seq.Count) DCS starts of ~4 min, 2 mission restarts each", 'pilot profile copy (freeVram off, lowerMonitor off)', 'Cheeky ini DcsTransportWorker=0 in W0 starts (restored by the rig)')

Write-Host "== pre-flight $Item round $Round ($($seq -join ' ')) (trial $Trial)"
Test-Machine $soft
$t = Test-Trial $Trial @('rig autostart')
Test-Tools @{ "mission $(Split-Path $Mission -Leaf)" = $Mission; 'rig ext rig_orbit.lua' = (Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua'); 'live\hangdump.ps1' = (Join-Path $Live 'hangdump.ps1') } @('readout_stall.py') @('restart')
$hd = @(Get-CimInstance Win32_Process -Filter "Name = 'pwsh.exe'" -ErrorAction SilentlyContinue | Where-Object { $_.CommandLine -match 'hangdump\.ps1' })
Row 'hangdump watcher running' $(if ($hd.Count) { 'OK' } else { $soft }) "$($hd.Count) process(es)"
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
# one playlist item per start
$f = Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json
$it0 = $f.items[0]
$per = [Math]::Round($it0.minutes / [Math]::Max(1, $seq.Count), 1)
$f.items = @(foreach ($a in $arms) { [ordered]@{ scenario = $it0.scenario; arms = $a.name; label = "$Item $($a.name)"; minutes = $per; allowInput = $false } })
$f.expectedMinutes = [Math]::Ceiling($per * $seq.Count + $seq.Count * $f.pauseSec / 60)
[IO.File]::WriteAllText($pl, ($f | ConvertTo-Json -Depth 6), $Utf8)
Row 'playlist' 'INFO' "$($seq.Count) items of one start each, ~$($f.expectedMinutes) min"
$w0 = @((Get-Content -LiteralPath $it0.scenario -Raw | ConvertFrom-Json).arms | Where-Object { $_.name -like 'W0_*' })
Row 'W0 arms carry DcsTransportWorker=0' $(if (@($w0 | Where-Object { [string]$_.cheekyIni.DcsTransportWorker -ne '0' }).Count) { 'FAIL' } else { 'OK' }) "$($w0.Count) W0 arm(s)"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @((Join-Path $Live 'readout_stall.py'))
foreach ($p in $Prior) { if ($p) { $ra += @('--run', $p) } }
$ra += @('--run', '@@ROUND@@', '--out', (Join-Path $Live "stall\readout-stall-round$Round.json"))
New-Item -ItemType Directory -Force (Join-Path $Live 'stall') | Out-Null
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -DryRun:$DryRun
exit $rc
