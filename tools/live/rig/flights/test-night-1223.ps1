#Requires -Version 7
# test-night-1223.ps1 (2026-12-23): the queue of night-1223.ps1 -Phase 1 with made-up flights in a temporary folder: a normal night, a freeze whose control flies, a freeze whose control freezes, a second
# freeze, a tick left behind by a crash. No DCS, no rig, no file or setting of the pilot's (the tick is tested on a key of its own). pwsh -NoProfile -File test-night-1223.ps1
$here = $PSScriptRoot; $T = Join-Path ([IO.Path]::GetTempPath()) ('night1223-' + [guid]::NewGuid().ToString('N')); $script:bad = 0; $k = 0
function Ok([string]$W, $C) { if ($C) { "ok   $W" } else { $script:bad++; "FAIL $W" } }
$fake = @'
param([string]$Trial, [string]$Commit, [string]$Scene, [string]$List, [string]$Tag, [Parameter(ValueFromRemainingArguments)]$Rest)
$n = "$([IO.Path]::GetFileNameWithoutExtension($PSCommandPath))$Tag"; Add-Content "$PSScriptRoot\order.txt" "$n $Commit"; $plan = @(Get-Content "$PSScriptRoot\plan.txt"); $i = @(Get-Content "$PSScriptRoot\order.txt").Count - 1
Start-Sleep 2; $w = $(if ($i -lt $plan.Count) { $plan[$i] } else { 'fly' }); $r = "$PSScriptRoot\runs\20261223-01{0:00}" -f $i; mkdir "$r\rig\x_1" -Force | Out-Null; 'FINISH DONE' | Set-Content "$r\steps-agent.log"; '{}' | Set-Content "$r\as-found.json"
if ($w -eq 'freeze') { 'x FAILED: rig autostart did not start the flight in 45 s' | Set-Content "$r\runner-1.txt"; '{"error":"rig autostart did not start the flight in 45 s"}' | Set-Content "$r\rig\x_1\run.json"; exit 5 }
"a`tb`tc", "1`t2`tsettle" | Set-Content "$r\rig\x_1\marks.tsv"; '{}' | Set-Content "$r\rig\x_1\run.json"; 'VERDICT made up'; Start-Sleep 2; exit 0
'@
function Night([string[]]$Plan, [scriptblock]$Before = {}) {
  $script:k++; $L = Join-Path $T "n$script:k"; [void](New-Item -ItemType Directory "$L\runs" -Force); foreach ($f in 'fly-r12-levers.ps1', 'fly-r12-joint08.ps1', 'fly-r12-fso80.ps1') { $fake | Set-Content "$L\$f" }
  foreach ($f in 'readout_split.py') { Copy-Item (Join-Path $here $f) $L }
  $c = "$L\levers-plan-2026-12-21\package-38db8dab\p"; [void](New-Item -ItemType Directory $c -Force); '{}' | Set-Content "$c\release-manifest.json"
  $Plan | Set-Content "$L\plan.txt"; '' | Set-Content "$L\ready.txt"; '' | Set-Content "$L\events.json"; . $Before
  $o = @(& pwsh -NoProfile -File (Join-Path $here 'night-1223.ps1') -Phase 1 -Trial $T -Commit abcd1234 -Live $L -Lane "$L\lane" -Runs "$L\runs" -TestReady "$L\ready.txt" -TestEvents "$L\events.json" -DcsName NoSuchDcs -WaitClearSec 1 -Acknowledge *>&1 | ForEach-Object { "$_" })
  @{ code = $LASTEXITCODE; order = @(Get-Content "$L\order.txt" -ErrorAction Ignore); out = $o; dir = $L; sum = (Get-Content "$L\night-1223-*.md" -Raw -ErrorAction Ignore) }
}
try {
  $env:DCSC_TEST_FSO_KEY = "HKCU:\Software\DcsControlRigTest\N$PID"
  $n = Night @('fly', 'fly', 'fly', 'fly'); Ok "four parts, once each ($($n.order.Count)), exit $($n.code)" ($n.order.Count -eq 4 -and $n.code -in 0, 1); if ($n.order.Count -ne 4) { $n.out | Select-Object -Last 8 }
  $n = Night @('freeze', 'fly', 'fly'); Ok "freeze, the control flies, ours again and on ($($n.order -join ', '))" ($n.order.Count -eq 6 -and $n.order[1] -match 'control 38db8dab' -and $n.order[2] -match 'levers abcd1234' -and $n.sum -match 'CONTROL START: package-38db8dab flies')
  $n = Night @('freeze', 'freeze'); Ok "freeze, the control freezes: the night ends, restart ($($n.order.Count))" ($n.order.Count -eq 2 -and $n.code -eq 2 -and $n.sum -match 'RESTART THE PC')
  $n = Night @('freeze', 'fly', 'freeze');  if ($env:SHOW) { $n.out } Ok "freeze, control flies, ours freezes: ends, fault between the packages ($($n.order.Count))" ($n.order.Count -eq 3 -and $n.code -eq 2 -and $n.sum -match 'fault lies between')
  foreach ($g in 'GO', 'OPEN') {   # part l1: skipped when B1 is GO with the guard, else flown
    $k2 = "$T\l1$g"; [void](New-Item -ItemType Directory "$k2\rtcoreb", "$k2\runs", "$k2\p\files\components\dcsqvcull" -Force); $fake | Set-Content "$k2\fly-r12-l1.ps1"; 'fly' | Set-Content "$k2\plan.txt"; '' | Set-Content "$k2\ready.txt"; '' | Set-Content "$k2\events.json"
    '{"commit":"abcd1234ef"}' | Set-Content "$k2\p\release-manifest.json"; 'x' | Set-Content "$k2\p\files\components\dcsqvcull\DcsQvCullPayload.dll"; $h = (Get-FileHash "$k2\p\files\components\dcsqvcull\DcsQvCullPayload.dll").Hash.ToLowerInvariant()
    @{ at = (Get-Date -Format s); commit = 'abcd1234ef'; payload = $h; verdict = "place OPEN, guard $g" } | ConvertTo-Json | Set-Content "$k2\rtcoreb\last-rtcoreb.json"
    $o = @(& pwsh -NoProfile -File (Join-Path $here 'night-1223.ps1') -Phase 2 -Only l1 -Trial "$k2\p" -Live $k2 -Lane "$k2\lane" -Runs "$k2\runs" -TestReady "$k2\ready.txt" -TestEvents "$k2\events.json" -DcsName NoSuchDcs -WaitClearSec 1 -Acknowledge *>&1 | ForEach-Object { "$_" })
    $flew = Test-Path "$k2\order.txt"; Ok "l1 with B1's guard ${g}: $(if ($flew) { 'flown' } else { 'skipped' })" ($flew -eq ($g -ne 'GO') -and ($flew -or $o -match 'SKIPPED: B1 is GO'))
  }
  . (Join-Path $here 'fso-tick.ps1'); $n = Night @() { [void](Set-Fso 'E:\x\DCS.exe' "$L\fso-night.json") }; Ok 'a tick left by a crash is put back at the start' ($null -eq (Get-Fso 'E:\x\DCS.exe') -and -not (Test-Path "$($n.dir)\fso-night.json"))
} finally { Remove-Item "HKCU:\Software\DcsControlRigTest" -Recurse -ErrorAction Ignore; Remove-Item $T -Recurse -Force -ErrorAction Ignore }
"$script:bad failed"; exit $script:bad
