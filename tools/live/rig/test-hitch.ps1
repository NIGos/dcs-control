#Requires -Version 7
# test-hitch.ps1 (2026-12-16): a stand-still of DCS against a hang: Test-DcsFrozen and Assert-NotFrozen as they stand in the runner, on a stand-in
# process and a module log written here. No DCS, no window.   pwsh -NoProfile -File test-hitch.ps1 [-Runner <run-scenario-fgdiag.ps1 or its .next>]
param([string]$Runner = (Join-Path $PSScriptRoot 'run-scenario-fgdiag.ps1'))
$ErrorActionPreference = 'Stop'; $script:fails = 0; $dn = "HitchTestDcs$PID"; $hn = "HitchTestHub$PID"   # names of this run's own
function Check([bool]$Ok, [string]$What, $Detail = '') { if ($Ok) { "PASS $What" } else { $script:fails++; "FAIL $What | $Detail" } }
$ast = [Management.Automation.Language.Parser]::ParseFile($Runner, [ref]$null, [ref]$null)
foreach ($n in 'Test-DcsFrozen', 'Assert-NotFrozen', 'Start-StallWatch', 'Stop-StallWatch', 'Assert-PcFree') {
  $f = $ast.Find({ $args[0] -is [Management.Automation.Language.FunctionDefinitionAst] -and $args[0].Name -eq $n }, $true)
  . ([scriptblock]::Create($f.Extent.Text.Replace('Get-Process DCS ', "Get-Process $dn ")))
}
$tmp = Join-Path ([IO.Path]::GetTempPath()) "hitch-$PID"; New-Item -ItemType Directory -Force $tmp | Out-Null
$exe = Join-Path $tmp "$dn.exe"; Copy-Item (Join-Path $env:WINDIR 'System32\PING.EXE') $exe
$QvLog = Join-Path $tmp 'DcsQvCull.log'; $Script:PerfSec = 2.0; $Script:HangSec = 8; $Script:DcsStartAt = Get-Date; $dcs = $null; $w = $null
function Note([string]$m) { $script:notes += "$m`n" }
function Test-ModuleLog($a) { $true }
function Assert-NoCrash($r) { }   # no crash log here
# The log as a flight leaves it: the newest perf line $Age s old. $Then: a writer that adds a line of the kind after so many seconds, then each second.
function Flight([double]$Age, [string]$Kind = '', [double]$After = 0) {
  $script:notes = ''; $Script:FrozenCheckAt = $null; $Script:NotRespSince = $null; $script:w = $null; $rec = [ordered]@{ run = 'test' }
  Set-Content $QvLog "$((Get-Date).AddSeconds(-$Age).ToString('HH:mm:ss.fff')) perf: fps=40.7 ft p50/p95=23.4/27.1 ms"
  if ($Kind) { $script:w = Start-Process pwsh -WindowStyle Hidden -PassThru -ArgumentList '-NoProfile', '-Command', "Start-Sleep -Milliseconds $([int]($After * 1000)); 1..20 | ForEach-Object { Add-Content '$QvLog' ((Get-Date).ToString('HH:mm:ss.fff') + ' $Kind'); Start-Sleep 1 }" }
  $t = Get-Date; $err = $(try { Assert-NotFrozen $rec; '' } catch { "$_" }); if ($script:w -and -not $script:w.HasExited) { $script:w.Kill($true) }
  [pscustomobject]@{ err = $err; rec = $rec; sec = ((Get-Date) - $t).TotalSeconds }
}
try {
  $dcs = Start-Process $exe '-n 300 127.0.0.1' -WindowStyle Hidden -PassThru; Start-Sleep 1
  $r = Flight 1; Check ($r.err -eq '' -and $r.sec -lt 1 -and -not $r.rec.hitches -and -not $notes) 'frames: nothing said, no waiting' "$($r.err) $($r.sec) $notes"
  $r = Flight 7 'perf: fps=40' 3; Check ($r.err -eq '' -and @($r.rec.hitches).Count -eq 1 -and $r.rec.hitches[0].why -match 'newest perf line 7 s old' -and $notes -match 'HITCH: DCS goes on' -and -not $r.rec.awakeAbort) 'the night of 2026-12-16: 7 s without a perf line, then frames again: a hitch, the arm goes on' "$($r.err) $notes"
  $r = Flight 7 'audio: idle, blocks 0' 0; Check ($r.err -match '^DCS frozen \(newest perf line 1[4-9] s old.*\): arm aborted$' -and $r.rec.awakeAbort -eq 'frozen' -and $r.sec -ge 8) 'only the worker threads go on writing: a hang, after the whole wait' "$($r.err) $($r.sec)"
  $k = Start-ThreadJob { param($id) Start-Sleep 3; Stop-Process -Id $id -Force } -ArgumentList $dcs.Id
  $r = Flight 7; Check ($r.err -match '^DCS is gone' -and $r.sec -lt 7 -and -not $r.rec.hitches) 'DCS ends while it stands still: gone, no hitch' "$($r.err) $($r.sec)"
  # every watchdog looks at the programs that have to be closed
  $x = Join-Path $tmp "$hn.exe"; Copy-Item (Join-Path $env:WINDIR 'System32\PING.EXE') $x; $env:DCSC_DISTURBERS = $hn; $busy = [bool](Get-Process cl, link, ninja, cmake, ctest, MSBuild, cargo, rustc, test_main, 'DcsQvCull*Tests*' -ErrorAction SilentlyContinue)
  $e0 = $(try { Assert-PcFree; '' } catch { "$_" }); $h = Start-Process $x '-n 300 127.0.0.1' -WindowStyle Hidden -PassThru; $e1 = $(try { Assert-PcFree; '' } catch { "$_" })
  Check (($e0 -eq '' -or ($busy -and $e0 -match 'our own work')) -and $e1 -match "^watchdog ABORT \(INVALID\): start check: $hn is running" -and -not $h.HasExited) 'a program that has to be closed ends the start, named, not closed' "$e0 / $e1"; $h.Kill(); $env:DCSC_DISTURBERS = $null
  # the stall recorder: never stops a flight, ends with it
  $script:notes = ''; $env:DCSC_RIG_DPCWATCH = Join-Path $tmp 'none.exe'; Start-StallWatch $tmp 1; Stop-StallWatch; Check ($script:notes -match 'is missing, the flight goes on') 'no recorder: said, and nothing else' $script:notes
  $env:DCSC_RIG_DPCWATCH = Join-Path $tmp 'broken.exe'; Set-Content $env:DCSC_RIG_DPCWATCH 'x'; $script:notes = ''; Start-StallWatch $tmp 1; Stop-StallWatch; Check ($script:notes -match 'not started .* goes on') 'a broken one: the same' $script:notes
  $env:DCSC_RIG_DPCWATCH = $exe; Start-StallWatch $tmp 1; $sp = $Script:StallProc; Stop-StallWatch; Check ($sp -and $sp.HasExited) 'it does not outlive the start' ''; $env:DCSC_RIG_DPCWATCH = $null
} finally {
  if ($w -and -not $w.HasExited) { $w.Kill($true) }; if ($dcs -and -not $dcs.HasExited) { $dcs.Kill() }
  Start-Sleep 1; Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
"$script:fails failed"
exit $(if ($script:fails) { 1 } else { 0 })
