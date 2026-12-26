#Requires -Version 7
# test-stop-round.ps1 (2026-12-15): stop-round.ps1 against the real go-fgdiag.ps1 (-Go) with a stand-in for DCS, the runner and the tools around it.
# No flight, no DCS.   pwsh -NoProfile -File test-stop-round.ps1 [-Go <go-fgdiag.ps1 or its .next>]
param([string]$Go = (Join-Path $PSScriptRoot '..\go-fgdiag.ps1'))
$ErrorActionPreference = 'Stop'; $script:fails = 0
function Check([bool]$Ok, [string]$What, $Detail = '') { if ($Ok) { "PASS $What" } else { $script:fails++; "FAIL $What | $Detail" } }
$names = 'DCSC_QUIET_LOCK_SCRIPT', 'DCSC_QUIET_LOCK_TOKEN', 'DCSC_LOCK_OWNER', 'DCSC_QUIET_SHARED_TOKEN', 'STOP_TEST'
$was = @{}; foreach ($n in $names) { $was[$n] = [Environment]::GetEnvironmentVariable($n); [Environment]::SetEnvironmentVariable($n, $null) }
$dn = "StopTestDcs$PID"   # a name of this run's own: another copy of this test on the PC ends its programs by name
$x = Join-Path ([IO.Path]::GetTempPath()) "stop-$(New-Guid)"; $lane = Join-Path $x 'lane'; $lock = Join-Path $lane 'quiet.lock'; $flag = Join-Path $lane 'pilot-busy.flag'; $me = Join-Path $x 'go'; $t = Join-Path $x 'v8\tools'
$mine = [Collections.Generic.List[object]]::new()
try {
  New-Item -ItemType Directory -Force $lane, $me, $t | Out-Null
  $env:DCSC_QUIET_LOCK_SCRIPT = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..\..\scripts\quiet-lock.ps1')).Path
  # an unseen window that takes no focus and shows in no taskbar, but can be asked to close as DCS's
  $cs = 'using System;using System.Drawing;using System.Windows.Forms;class F:Form{protected override bool ShowWithoutActivation{get{return true;}}protected override CreateParams CreateParams{get{var c=base.CreateParams;c.ExStyle|=0x08000080;return c;}}[STAThread]static void Main(string[] a){var f=new F();f.StartPosition=FormStartPosition.Manual;f.Location=new Point(-30000,-30000);f.Opacity=0;if(a.Length>0)f.FormClosing+=delegate(object s,FormClosingEventArgs e){e.Cancel=true;};Application.Run(f);}}'
  Set-Content (Join-Path $x 'w.cs') $cs; & (Join-Path $env:windir 'Microsoft.NET\Framework64\v4.0.30319\csc.exe') /nologo /target:winexe "/out:$(Join-Path $x "$dn.exe")" (Join-Path $x 'w.cs') | Out-Null
  $src = Get-Content -LiteralPath $Go -Raw
  foreach ($r in @("'E:\Storage\Code Projects\DCSControl\artifacts\validation-08'", "'$(Split-Path $t)'"), @("'E:\Storage\Code Projects\DCSControl\artifacts\.lane\quiet.lock'", "'$lock'"), @("'cl', 'link', 'ninja', 'cmake', 'ctest', 'MSBuild'", "'no such process'"), @("'xrfg*'", "'no such either*'"), @('Get-Process DCS ', "Get-Process $dn "), @('Get-Process DcsControl ', 'Get-Process no-such-app ')) {
    if (-not $src.Contains($r[0])) { throw "go-fgdiag has no $($r[0])" }; $src = $src.Replace($r[0], $r[1]) }
  Set-Content (Join-Path $me 'go-fgdiag.ps1') $src; Set-Content (Join-Path $me 's.json') '{"seconds":1,"arms":[]}'; Set-Content (Join-Path $me 'cli.cmd') "@echo stub`r`n@echo %*>>`"%~dp0cli.log`""
  Set-Content (Join-Path $t 'backup.ps1') 'param($RunRoot) Set-Content (Join-Path $RunRoot "as-found.json") "{}"; exit 0'; Set-Content (Join-Path $t 'prep.ps1') 'exit 0'
  Set-Content (Join-Path $t 'finish.ps1') 'param($RunRoot, $RestoreCli) if ($env:STOP_TEST -eq "finish") { exit 1 }; Add-Content (Join-Path $RunRoot "steps-agent.log") "FINISH DONE"; exit 0'
  # the stand-in runner: DCS, then the runner's own rule (gone = the arm fails)
  Set-Content (Join-Path $me 'runner.ps1') @"
`$h = @{ FilePath = '$(Join-Path $x "$dn.exe")'; PassThru = `$true }; if (`$env:STOP_TEST -eq 'stuck') { `$h.ArgumentList = 'stuck' }
`$p = Start-Process @h; `$rd = Get-ChildItem '$(Join-Path $me 'runs')' -Directory | Sort-Object CreationTime | Select-Object -Last 1; New-Item -ItemType Directory -Force (Join-Path `$rd.FullName 'rig') | Out-Null; Add-Content (Join-Path `$rd.FullName 'rig\steps.log') "x DCS started pid `$(`$p.Id), environment"; Start-Sleep 1; Set-Content '$(Join-Path $x 'up.txt')' `$p.Id
while (-not `$p.HasExited) { Start-Sleep -Milliseconds 300 }
if (`$env:STOP_TEST -eq 'hang') { Start-Sleep 600 }
exit 1
"@
  # a part's script: the rig, then a read-out
  Set-Content (Join-Path $x 'fly-test.ps1') "& pwsh -NoProfile -File '$(Join-Path $me 'go-fgdiag.ps1')' -Cli '$(Join-Path $me 'cli.cmd')' -Scenario '$(Join-Path $me 's.json')' -NoSteam -RunnerPath '$(Join-Path $me 'runner.ps1')' *> '$(Join-Path $x 'go.txt')'; Set-Content '$(Join-Path $x 'rc.txt')' `$LASTEXITCODE; if (`$env:STOP_TEST -eq 'readout') { Start-Sleep 600 }"
  function Start-Part { Remove-Item (Join-Path $x 'up.txt'), (Join-Path $x 'rc.txt') -ErrorAction SilentlyContinue
    $p = Start-Process pwsh -ArgumentList '-NoProfile', '-File', "`"$(Join-Path $x 'fly-test.ps1')`"" -WindowStyle Hidden -PassThru; $mine.Add($p)
    foreach ($i in 1..240) { if (Test-Path (Join-Path $x 'up.txt')) { break }; Start-Sleep -Milliseconds 250 }; $p }
  function Stop-It([string[]]$More = @()) { $o = & pwsh -NoProfile -File (Join-Path $PSScriptRoot 'stop-round.ps1') -TestRoot $x -TestDcs $dn @More *>&1 | Out-String; $said = "$LASTEXITCODE`n$o"
    if ($o -match 'nothing to stop') { $said += "the rig's own last words: $(@(Get-Content (Join-Path $x 'go.txt') -ErrorAction SilentlyContinue | Select-Object -Last 3) -join ' / ')" }; $said }
  function Last { Get-ChildItem (Join-Path $me 'runs') -Directory | Sort-Object CreationTime | Select-Object -Last 1 }

  $own = Start-Process (Join-Path $x "$dn.exe") -PassThru; $mine.Add($own); Start-Sleep 1
  $o = Stop-It; Check ($o -match '^0\b' -and $o -match 'nothing to stop' -and -not $own.HasExited -and -not (Test-Path $flag)) 'no rig flight: the pilot''s own DCS is not touched, no flag' $o
  # 2026-12-15 21:42: a test that only names the rig's script was taken for a flight
  Set-Content (Join-Path $x 'other.ps1') 'Start-Sleep 120'
  $o1 = Start-Process pwsh -ArgumentList '-NoProfile', '-File', "`"$(Join-Path $x 'other.ps1')`"", '-Go', "`"$(Join-Path $me 'go-fgdiag.ps1')`"" -WindowStyle Hidden -PassThru; $mine.Add($o1); Start-Sleep 2
  $o = Stop-It; Check ($o -match 'nothing to stop' -and -not $o1.HasExited -and -not $own.HasExited -and -not (Test-Path $flag)) 'a command that only names the rig''s script is no flight' $o; $o1.Kill($true)
  $own | Stop-Process -Force; Start-Sleep 1
  # the rig waits for the lane, the pilot starts DCS
  Set-Content $lock 'somebody else'; $w = Start-Process pwsh -ArgumentList '-NoProfile', '-File', "`"$(Join-Path $x 'fly-test.ps1')`"" -WindowStyle Hidden -PassThru; $mine.Add($w)
  foreach ($i in 1..60) { if (Get-CimInstance Win32_Process -Filter "Name = 'pwsh.exe'" | Where-Object CommandLine -like "*$(Join-Path $me 'go-fgdiag.ps1')*") { break }; Start-Sleep 1 }; Start-Sleep 8   # a busy PC takes over 8 s to start it
  $own = Start-Process (Join-Path $x "$dn.exe") -PassThru; $mine.Add($own); $o = Stop-It
  Check ($o -match '^0\b' -and $o -match 'still waits for the lane' -and $w.WaitForExit(5000) -and -not $own.HasExited -and (Get-Content $lock) -eq 'somebody else' -and -not (Test-Path $flag)) 'a rig that still waits is ended; the pilot''s DCS and another''s lock are not touched' $o
  $own | Stop-Process -Force; Remove-Item $lock; Start-Sleep 1
  $p = Start-Part; $held = Test-Path $lock; $o = Stop-It
  Check ($held -and $o -match '^0\b' -and $p.WaitForExit(5000) -and $o -notmatch 'did not close' -and -not (Get-Process $dn -ErrorAction SilentlyContinue)) 'in mid-flight: DCS asked to close and closed, the rig and its part ended' $o
  Check ((Get-Content (Join-Path (Last).FullName 'steps-agent.log') -Raw) -match 'FINISH DONE' -and -not (Test-Path $lock) -and -not (Test-Path $flag)) 'the rig put the PC back, lock and flag are gone' $o
  $null = Start-Part; $own = Start-Process (Join-Path $x "$dn.exe") -PassThru; $mine.Add($own); $o = Stop-It; Check ($o -match '^0\b' -and ([regex]::Matches($o, 'closing DCS')).Count -eq 1 -and $o -notmatch "closing DCS \(pid $($own.Id)\)") 'a second DCS that the runner did not start is not closed by this command' $o; Remove-Item $flag -ErrorAction SilentlyContinue
  $null = Start-Part; $o = Stop-It '-KeepFlag'; Check ($o -match '^0\b' -and (Test-Path $flag)) '-KeepFlag: the flag stays' $o; Remove-Item $flag -ErrorAction SilentlyContinue
  $env:STOP_TEST = 'readout'; $p = Start-Part; $o = Stop-It; Check ($o -match '^0\b' -and $o -match 'read-out ended' -and $p.WaitForExit(5000)) 'a long read-out is ended' $o
  $env:STOP_TEST = 'stuck'; $null = Start-Part; $o = Stop-It; Check ($o -match '^0\b' -and $o -match 'did not close in 60 s') 'a DCS that does not close is ended after 60 s' $o
  $env:STOP_TEST = 'hang'; $null = Start-Part; $o = Stop-It '-HangMin', '0.2'; Check ($o -match '^0\b' -and $o -match 'it hangs, ended' -and $o -match 'deployment taken out \(restore exit 0\)' -and (Get-Content (Join-Path $me 'cli.log') -Raw) -match '(?m)^restore\s*$' -and (Get-Content (Join-Path (Last).FullName 'steps-agent.log') -Raw) -match 'FINISH DONE' -and -not (Test-Path $lock) -and -not (Test-Path $flag)) 'a rig that hangs after DCS is gone: ended, finish run from here, the PC put back' $o
  # the night script runs it: the night goes on; run by the pilot it ends too
  Set-Content (Join-Path $x 'fly-night-test.ps1') "while (-not (Test-Path '$flag')) { Start-Sleep -Milliseconds 200 }; if (`$env:STOP_TEST -eq 'deaf') { Start-Sleep 600 }"
  $env:STOP_TEST = ''; $nn = { $q = Start-Process pwsh -ArgumentList '-NoProfile', '-File', "`"$(Join-Path $x 'fly-night-test.ps1')`"" -WindowStyle Hidden -PassThru; $mine.Add($q); Start-Sleep 2; $q }
  $q = & $nn; $o = Stop-It '-Night'; Check ($o -match 'nothing to stop' -and -not $q.HasExited) 'called by the night: the night script is left alone' $o
  $o = Stop-It; Check ($o -match '^0\b' -and $q.HasExited -and $o -notmatch 'did not end by itself' -and -not (Test-Path $flag)) 'called by the pilot: the night script sees the flag and ends' $o
  $env:STOP_TEST = 'hang'; $p = Start-Part; $o = Stop-It '-Open'; Check ($o -match '^1\b' -and $o -match 'is running: nothing cleaned up' -and (Test-Path $lock)) '-Open beside a flight: nothing touched' $o
  Get-CimInstance Win32_Process -Filter "Name = 'pwsh.exe'" | Where-Object { $_.CommandLine -like "*$x*" } | ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }; $o = Stop-It '-Open'
  Check ($o -match '^1\b' -and $o -match 'close DCS and DCS Control first') 'a round cut with DCS still open: says what to close' $o
  Get-Process $dn -ErrorAction SilentlyContinue | Stop-Process -Force; Start-Sleep 1; $env:STOP_TEST = ''; $o = Stop-It '-Open'
  Check ($o -match '^0\b' -and $o -match 'put back' -and (Get-Content (Join-Path (Last).FullName 'steps-agent.log') -Raw) -match 'FINISH DONE' -and -not (Test-Path $lock)) 'a round cut off: -Open puts the PC back and frees the lane' $o
  $o = Stop-It '-Open'; Check ($o -match '^0\b' -and $o -notmatch 'was cut') 'and a second time has nothing to do' $o
  $env:STOP_TEST = 'finish'; $null = Start-Part; $o = Stop-It; Check ($o -match '^1\b' -and $o -match 'finish\.ps1' -and (Test-Path $flag)) 'a finish that fails: exit 1 and the command to run' $o
} finally {
  foreach ($p in $mine) { try { if (-not $p.HasExited) { $p.Kill($true) } } catch { } }
  Get-Process $dn -ErrorAction SilentlyContinue | Stop-Process -Force
  foreach ($n in $names) { [Environment]::SetEnvironmentVariable($n, $was[$n]) }
  Start-Sleep 1; Remove-Item -LiteralPath $x -Recurse -Force -ErrorAction SilentlyContinue
}
"$script:fails failed"
exit $(if ($script:fails) { 1 } else { 0 })
