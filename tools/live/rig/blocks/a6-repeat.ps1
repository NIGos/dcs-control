#Requires -Version 7
# A6 repeat (VERDICT-AUDIT: the 16:30 run overlapped builds). Run after pc-free-backlog, DCS closed, PC quiet.
# GO only if the median paired ratio map/us <= 0.70 at 304 B and 2176 B, K=1 and K=8, in both repeats; else stays NO-GO.
$ErrorActionPreference = 'Stop'
$lane = 'E:\Storage\Code Projects\DCSControl\artifacts\.lane'
$lock = Join-Path $lane 'quiet.lock'
# quiet lock two levels (2026-12-09): the exclusive lock is taken with Enter-QuietLock (scripts\quiet-lock.ps1: it waits
# for the shared holds of builds and tests to end and adds the holder line pid + token). DCSC_QUIET_LOCK_SCRIPT: another copy.
$QuietLockPs1 = @($env:DCSC_QUIET_LOCK_SCRIPT, 'E:\Storage\Code Projects\DCSControl\scripts\quiet-lock.ps1', 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-integ\scripts\quiet-lock.ps1') | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -First 1
if (-not $QuietLockPs1) { throw 'scripts\quiet-lock.ps1 not found (DCSC_QUIET_LOCK_SCRIPT)' }
. $QuietLockPs1
$exe = (Join-Path $env:TEMP 'dcsc-cb-upload-bench\cb_upload_bench.exe')
if (-not (Test-Path $exe)) { pwsh -File 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-levers\native\dcsqvcull\tools\cb_upload_bench\build.ps1' }
if (Get-Process DCS -ErrorAction SilentlyContinue) { throw 'DCS is running' }
if (Test-Path (Join-Path $lane 'pilot-busy.flag')) { throw 'pilot-busy.flag present' }
for ($t = 0; $t -lt 120; $t++) {
  $cpu = ((Get-Counter '\Processor(_Total)\% Processor Time' -SampleInterval 1 -MaxSamples 5).CounterSamples.CookedValue | Measure-Object -Average).Average
  if (-not (Test-Path $lock) -and $cpu -lt 15) { break }
  Start-Sleep 25
}
if (Test-Path $lock) { throw "quiet.lock held: $(Get-Content $lock -TotalCount 1)" }
$took = Enter-QuietLock -What 'cb_upload_bench x2' -Owner 'a6-repeat' -ExpectedMinutes 30 -LimitMinutes 60 -TimeoutSec 1800 -LockPath $lock
try {
  foreach ($i in 1, 2) {
    $out = Join-Path $lane "a6_repeat_$i.txt"
    $p = Start-Process $exe -ArgumentList '--pin', '6' -NoNewWindow -PassThru -RedirectStandardOutput $out
    $p.WaitForExit(); "repeat $i exit $($p.ExitCode) (cpu before {0:N0} %)" -f $cpu
    Select-String $out -Pattern '=> size' | ForEach-Object Line
  }
} finally { if ($took) { [void](Exit-QuietLock -Owner 'a6-repeat' -LockPath $lock) } }
