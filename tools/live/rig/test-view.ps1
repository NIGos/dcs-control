#Requires -Version 7
# test-view.ps1 (2026-12-16): the view helper as it stands in the runner, against a stand-in for DCS that writes orbit.tsv as rig_orbit.lua does, obeys
# orbit_cmd.txt and has a mission that presses F2 by itself; then the mission files the flights use. No DCS, no window.
#   pwsh -NoProfile -File test-view.ps1 [-Runner <run-scenario-fgdiag.ps1 or its .next>]
param([string]$Runner = (Join-Path $PSScriptRoot 'run-scenario-fgdiag.ps1'))
$ErrorActionPreference = 'Stop'; $script:fails = 0
function Check([bool]$Ok, [string]$What, $Detail = '') { if ($Ok) { "PASS $What" } else { $script:fails++; "FAIL $What | $Detail" } }
$ast = [Management.Automation.Language.Parser]::ParseFile($Runner, [ref]$null, [ref]$null)
foreach ($n in 'Get-MissionViews', 'Get-ViewSeen', 'Test-ViewByMission', 'Stop-ForView', 'Assert-View', 'Set-ViewChecked') {
  $f = $ast.Find({ $args[0] -is [Management.Automation.Language.FunctionDefinitionAst] -and $args[0].Name -eq $n }, $true)
  . ([scriptblock]::Create($f.Extent.Text.Replace('Get-Process DCS ', "Get-Process -Id $PID ")))
}
$tmp = Join-Path ([IO.Path]::GetTempPath()) "view-$PID"; New-Item -ItemType Directory -Force $tmp | Out-Null
function Note([string]$m) { $script:notes += "$m`n" }
function Assert-NotFrozen($r) { }
function Wait-Frames($r) { $false }   # DCS draws all the time here
# The stand-in: 10 rows a second. $Own "15:air,20:cockpit" = the mission's own views by its time; $Deaf: so many commands it does not obey.
$dcs = {
  param($Dir, $From, $Own, $Deaf)
  $tsv = "$Dir\orbit.tsv"; $cmd = "$Dir\orbit_cmd.txt"; $view = 'cockpit'; $sw = [Diagnostics.Stopwatch]::StartNew(); $seen = ''; $own = @($Own -split ',' | Where-Object { $_ }); $buf = ''
  [IO.File]::WriteAllText($tsv, "real`tmodel`tseq`tmode`tcmdAz`tcamAz`tcamEl`tcamDist`tlookAz`townHdg`townAlt`townSpeed`tleg`n"); $flush = 0.0
  while (-not (Test-Path "$Dir\stop")) {
    $m = $From + $sw.Elapsed.TotalSeconds
    while ($own.Count -and $m -ge [double]($own[0] -split ':')[0]) { $view = ($own[0] -split ':')[1]; $own = @($own | Select-Object -Skip 1) }
    $c = $(if (Test-Path $cmd) { try { [IO.File]::ReadAllText($cmd) } catch { $seen } } else { '' }); if ($c -and $c -ne $seen) { $seen = $c; if ($Deaf -gt 0) { $Deaf-- } else { $view = $c.Trim() } }
    $d = @{ cockpit = '5.263'; air = '81.900'; map = '22029.000' }[$view]; $buf += [string]::Format([Globalization.CultureInfo]::InvariantCulture, "{0:0.000}`t{0:0.000}`t1`toff`t0`t0`t0`t{1}`t0`t0`t0`t0`t1`n", $m, $d)
    if ($sw.Elapsed.TotalSeconds -ge $flush) { [IO.File]::AppendAllText($tsv, $buf + '7.0'); $buf = ''; $flush += 1 ; $fs = [IO.File]::Open($tsv, 'Open', 'ReadWrite', 'ReadWrite'); $fs.SetLength($fs.Length - 3); $fs.Dispose() }
    Start-Sleep -Milliseconds 100
  }
}
function Scene([double]$From, [string]$Own, [int]$Deaf, $Plan, [scriptblock]$Do) {
  Remove-Item "$tmp\*" -Force -ErrorAction SilentlyContinue; $script:notes = ''; $Script:ViewWant = ''; $Script:ViewLookAt = $null; $Script:Leg = 1; $Script:ViewFile = "$tmp\orbit.tsv"; $Script:ViewPlan = @($Plan); $script:rec = [ordered]@{ run = 'test' }; $script:n = 0
  $j = Start-ThreadJob $dcs -ArgumentList $tmp, $From, $Own, $Deaf; Start-Sleep 2; $t = Get-Date
  $e = $(try { & $Do; '' } catch { "$_" }); Set-Content "$tmp\stop" 1; [void]($j | Wait-Job -Timeout 5); $j | Remove-Job -Force
  [pscustomobject]@{ err = $e; sec = ((Get-Date) - $t).TotalSeconds }
}
function Ask([string]$v) { Set-ViewChecked $rec ([pscustomobject]@{ view = $v; mode = 'off' }) { $script:n++; [IO.File]::WriteAllText("$tmp\orbit_cmd.txt", "$v" + (' ' * $script:n)) } }
function Fly([double]$Sec) { $t = Get-Date; while (((Get-Date) - $t).TotalSeconds -lt $Sec) { Assert-View $rec; Start-Sleep -Milliseconds 300 } }
function At($a, $v) { [pscustomobject]@{ at = $a; view = $v } }
try {
  $r = Scene 8 '15:air' 0 @(At 15 'air') { Ask 'cockpit'; Assert-View $rec -Now; Fly 7 }
  Check ($r.err -eq '' -and $n -eq 1 -and $rec.views[0].model -ge 20 -and $rec.views[0].want -eq 'cockpit' -and $notes -match 'itself sets the view .air. at 15 s') 'the cockpit is asked for after the mission''s own F2, once, and stays' "$($r.err) $n $($rec.views | ConvertTo-Json -Compress) $notes"
  $r = Scene 8 '15:air' 0 @() { Ask 'cockpit'; Fly 25 }
  Check ($r.err -match '^watchdog ABORT \(INVALID\): view: cockpit was asked for, the camera is 81.9 m' -and $r.sec -lt 20 -and $rec.viewWrong) 'a mission that goes outside later (not known before): the arm ends seconds after it' "$($r.err) $($r.sec)"
  $r = Scene 100 '' 1 @(At 15 'air') { Ask 'air' }; Check ($r.err -eq '' -and $n -eq 2 -and $rec.views[0].tries -eq 2) 'the first command is lost: asked once more' "$($r.err) $n"
  $r = Scene 100 '' 9 @() { Ask 'air' }; Check ($r.err -match 'INVALID\): view: air was asked for, the camera is 5.3 m.*after two tries' -and $n -eq 2 -and $r.sec -lt 25) 'wrong after two tries: the arm ends' "$($r.err) $n $($r.sec)"
  $r = Scene 100 '106:air,109:cockpit' 0 @() { Ask 'cockpit'; Fly 12 }; Check ($r.err -eq '') 'outside for 3 s: no end' $r.err
  $r = Scene 50 '60:map,70:air,80:cockpit' 0 @((At 60 'command 10'), (At 70 'air'), (At 80 'cockpit')) { Ask 'cockpit'; Fly 33 }; Check ($r.err -eq '' -and $n -eq 1 -and $r.sec -lt 37) 'a mission that shows the map and the outside and comes back by itself: left alone, not waited for' "$($r.err) $($r.sec)"
  $r = Scene 100 '104:air' 0 @() { Ask 'cockpit'; Set-ViewChecked $rec ([pscustomobject]@{ view = 'free'; mode = 'setpos' }) { }; Fly 10 }; Check ($r.err -eq '') 'a schedule that leaves the cockpit on purpose: not judged' $r.err
  $r = Scene 100 '' 0 @() { $Script:ViewFile = "$tmp\none.tsv"; Ask 'cockpit'; Assert-View $rec -Now }; Check ($r.err -eq '' -and $notes -match 'not checked: no camera log') 'no camera log: said, the flight goes on' "$($r.err) $notes"
  $A = 'E:\Storage\Code Projects\DCSControl\artifacts'; $M = "$A\gpu-review\live\missions"; $got = @()
  foreach ($x in @("$M\heavy_germany_f4.miz", '15 air'), @("$M\census_f4_germany_f2.miz", '15 air'), @("$M\census_f4_germany_f2_terrproof.miz", '15 air'), @("$M\census_germany_low.miz", '80 air'), @("$M\census_f4_germany.miz", '210 air'), @("$A\release-matrix\missions\qvbench_i23_f16_ap_map.miz", '60 command 15, 85 air, 87 cockpit')) {
    if (Test-Path $x[0]) { $g = (Get-MissionViews $x[0] | ForEach-Object { "$($_.at) $($_.view)" }) -join ', '; if ($g -ne $x[1]) { $got += "$(Split-Path $x[0] -Leaf): $g" } } else { "SKIP no $($x[0])" } }
  Check ($got.Count -eq 0) 'the view changes of the missions we fly are read from their files' ($got -join '; ')
} finally { Set-Content "$tmp\stop" 1; Get-Job | Remove-Job -Force; Start-Sleep 1; Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue }
"$script:fails failed"
exit $(if ($script:fails) { 1 } else { 0 })
