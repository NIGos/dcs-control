#Requires -Version 7
# fly-cand-stall.ps1 (2026-12-11): the release candidate's 12 starts (stall-bisect-plan.md, amendments 07:50, 08:15, 08:35).
# Any stall = NO-GO (readout_stall.py --candidate, rule unchanged). One playlist item per start. Kinds:
#   std     qvbench_i23_f16_ap_nomap.miz, pilot profile: FLY, 30 s, 2 restarts x 30 s
#   f10     qvbench_i23_f16_ap_map.miz (the mission opens / closes F10 at mission time 60-87 s each leg): PerfIntervalSec 20
#           around each visit (rcsmoke), F2 (8) then F1 (7) after it, 2 legs + a short third, clean exit
#   cfgoff  heavy_germany_f4.miz, FG off / DLSS 5 off, [Threads] Census=1 CensusSec=10, 180 s + 2 restarts x 30 s
#   cpilot  the same, pilot profile
#   a2e     the a2engage arm (block3\a2slots_v2.json arm a2_b1, free_cadence=1 / slots=1, 3 x 50 s), scenario 'a2engage'
#           so readout_a2engage.py finds it (each start read on its own afterwards)
#   pwsh -NoProfile -File fly-cand-stall.ps1 -Trial <package> -Commit <sha prefix> [-Order std,f10,...] [-PreflightOnly] [-DryRun]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [string]$Order = 'std,f10,cfgoff,std,a2e,f10,std,cpilot,std,a2e,f10,std',
  [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ',
  [string]$ArmPrefix = 'K', [string]$ReaderOut = 'stall\readout-stall-candidate.json', [int]$FirstN = 1,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $R12Repo = $Repo     # Test-Trial / Write-Filled read these
$Item = 'cand'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = '@@LIVE@@\readout_stall.py'
$Std = Join-Path $Live 'missions\qvbench_i23_f16_ap_nomap.miz'
$Map = Join-Path $Main 'artifacts\release-matrix\missions\qvbench_i23_f16_ap_map.miz'
$seq = @($Order -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
foreach ($k in $seq) { if ($k -notin 'std', 'f10', 'cfgoff', 'cpilot', 'a2e') { throw "unknown start kind '$k'" } }

function Wd { Step 'watchdog' @{ item = $Item; reader = $Reader } }
function Restarts { $x = @(); foreach ($r in 'r1', 'r2') { $x += Step 'restart' @{ label = $r; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }; $x += Mark "hold $r" 30 }; $x }
function Slow { KeyStep 'Log' @{ PerfIntervalSec = '20' } }
function Fast { KeyStep 'Log' @{ PerfIntervalSec = '2' } }
function F2F1([string]$L) { (Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = "F2 $L" }), (Step 'wait' @{ seconds = 10 }), (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = "F1 $L" }), (Step 'wait' @{ seconds = 10 }) }
$census = [pscustomobject][ordered]@{ Threads = [pscustomobject][ordered]@{ Census = '1'; CensusSec = '10' } }
$fgOff = @{ frameGen = 'Off'; neuralRendering = $false }

$arms = @(); $a2eN = 0
for ($i = 0; $i -lt $seq.Count; $i++) {
  $k = $seq[$i]; $n = '{0:d2}' -f ($i + $FirstN)
  switch ($k) {
    'std' { $a = New-Arm "${ArmPrefix}_std$n" $Std (@(Mark 'hold 1' 30) + @(Wd) + @(Restarts) + @(Step 'mark' @{ label = 'end' })) @{} 180 }
    'f10' {
      # PerfIntervalSec 20 for the whole start (arm engineIniPre): a switch back to 2 trips the rig's frozen rule on the
      # 20 s-old line at once (20261211-1025 K_f1002, as rcsmoke 0224 / 0231): no Fast step
      $st = @(Lead) + @(Mark 'leg 1' 0) + @(Step 'wait' @{ seconds = 20 }) + @(Wd) + @(Step 'wait' @{ seconds = 75 }) + @(F2F1 'leg 1')
      $st += Step 'restart' @{ label = 'r1'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
      $st += @(Mark 'leg 2' 110) + @(F2F1 'leg 2')
      $st += Step 'restart' @{ label = 'r2'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
      $st += @(Mark 'leg 3' 30) + @(Step 'mark' @{ label = 'end' })
      $a = New-Arm "${ArmPrefix}_f10$n" $Map $st @{} 180
      $a | Add-Member -NotePropertyName engineIniPre -NotePropertyValue ([pscustomobject]@{ Log = [pscustomobject]@{ PerfIntervalSec = '20' } }) -Force
    }
    { $_ -in 'cfgoff', 'cpilot' } {
      $st = @(Lead) + @(Mark 'census' 30) + @(Wd) + @(Step 'wait' @{ seconds = 150 }) + @(Restarts) + @(Step 'mark' @{ label = 'end' })
      $a = New-Arm "${ArmPrefix}_$k$n" $Heavy $st $(if ($k -eq 'cfgoff') { $fgOff } else { @{} }) 180
      $a | Add-Member -NotePropertyName engineIniPre -NotePropertyValue $census -Force
    }
    'a2e' { $a2eN++; $a = $null }
  }
  if ($a) { $a | Add-Member -NotePropertyName kind -NotePropertyValue $k -Force; $arms += $a }
}
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' } }
$s = New-Scenario $Item "candidate start-up (stall rule, readout_stall.py --candidate) + RC smoke: $($seq -join ' ')" 'Performance numbers (census: CPU share only); image quality.' $arms $pre @("$($seq.Count) DCS starts", 'pilot profile copy (freeVram off, lowerMonitor off)', 'census starts: [Threads] Census=1 (read-only)')

# the a2engage scenario, as fly-r12-ofxr.ps1 builds it (not changed)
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
$b.name = 'a2e_b'; $b.schedule = @($st); $b.seconds = [int](15 + $w + 5); $b.estSeconds = [int](5 + 15 + $w + 20)
$s2.name = 'a2engage'; $s2.arms = @($b); $s2.flyOrder = @('a2e_b'); $s2.seconds = $b.seconds; $s2.keepDcsFront = $true
$s2.measures = 'a2engage on the candidate: OFXR 0219 free cadence engage check (readout_a2engage.py, pre-registered).'

Write-Host "== pre-flight $Item ($($seq -join ' ')) trial $Trial commit $Commit"
Test-Machine $soft
$t = Test-Trial $Trial @('rig autostart')
Test-Tools @{ 'std mission' = $Std; 'map mission' = $Map; 'heavy mission' = $Heavy; 'a2slots v2 scene' = $v2; 'rig ext rig_orbit.lua' = (Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua') } @('readout_stall.py', 'readout_a2engage.py') @('restart')
Row 'a2engage B keys' $(if ([string]$b.ofxr.free_cadence -eq '1' -and [string]$b.ofxr.free_cadence_slots -eq '1') { 'OK' } else { 'FAIL' }) ($b.ofxr | ConvertTo-Json -Compress)
$hd = @(Get-CimInstance Win32_Process -Filter "Name = 'pwsh.exe'" -ErrorAction SilentlyContinue | Where-Object { $_.CommandLine -match 'hangdump\.ps1' })
Row 'hangdump watcher running' $(if ($hd.Count) { 'OK' } else { $soft }) "$($hd.Count) process(es)"
$pl1 = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
$f1 = Get-Content -LiteralPath $pl1 -Raw | ConvertFrom-Json; $it1 = $f1.items[0]
$sub = Join-Path $Out 'a2engage'; New-Item -ItemType Directory -Force $sub | Out-Null
$pl2 = $(if ($a2eN) { Write-Filled 'a2engage' $s2 $sub $t.Payload -PreflightOnly:$PreflightOnly } else { $null })
$it2 = $(if ($pl2) { (Get-Content -LiteralPath $pl2 -Raw | ConvertFrom-Json).items[0] } else { $null })
$items = @(); $j = 0
$perK = [Math]::Round($it1.minutes / [Math]::Max(1, $arms.Count), 1)
foreach ($k in $seq) {
  if ($k -eq 'a2e') { $items += [ordered]@{ scenario = $it2.scenario; arms = 'a2e_b'; label = 'cand a2e_b'; minutes = $it2.minutes; allowInput = $false } }
  else { $a = $arms[$j++]; $items += [ordered]@{ scenario = $it1.scenario; arms = $a.name; label = "cand $($a.name)"; minutes = $perK; allowInput = $false } }
}
$f1.items = $items
$f1.expectedMinutes = [Math]::Ceiling((($items | ForEach-Object { [double]$_.minutes }) | Measure-Object -Sum).Sum + $items.Count * $f1.pauseSec / 60)
[IO.File]::WriteAllText($pl1, ($f1 | ConvertTo-Json -Depth 6), $Utf8)
Row 'playlist' 'INFO' "$($items.Count) items of one start each, ~$($f1.expectedMinutes) min"
$sc = Get-Content -LiteralPath $it1.scenario -Raw | ConvertFrom-Json
foreach ($a in @($sc.arms | Where-Object { $_.name -match '^K_c' })) { Row "census keys ($($a.name))" $(if ([string]$a.engineIniPre.Threads.Census -eq '1') { 'OK' } else { 'FAIL' }) ($a.engineIniPre | ConvertTo-Json -Compress) }
foreach ($a in @($sc.arms | Where-Object { $_.name -match '^K_cfgoff' })) { Row "FG off ($($a.name))" $(if ($a.profileOverrides.frameGen -eq 'Off' -and $a.profileOverrides.neuralRendering -eq $false) { 'OK' } else { 'FAIL' }) '' }
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
New-Item -ItemType Directory -Force (Join-Path $Live 'stall') | Out-Null
$rc = Invoke-Flight $Item $t.Cli $pl1 $Out @((Join-Path $Live 'readout_stall.py'), '--candidate', '--run', '@@ROUND@@', '--out', (Join-Path $Live $ReaderOut)) "readout-stall.json" -DryRun:$DryRun
exit $rc
