#Requires -Version 7
# A6 repeat (VERDICT-AUDIT: the 16:30 run overlapped builds). Run after pc-free-backlog, DCS closed, PC quiet.
# GO only if the median paired ratio map/us <= 0.70 at 304 B and 2176 B, K=1 and K=8, in both repeats; else stays NO-GO.
$ErrorActionPreference = 'Stop'
$lane = 'E:\Storage\Code Projects\DCSControl\artifacts\.lane'
$lock = Join-Path $lane 'quiet.lock'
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
Set-Content $lock ("a6-repeat, cb_upload_bench x2, started {0}, expected 30 min" -f (Get-Date -Format HH:mm))
try {
  foreach ($i in 1, 2) {
    $out = Join-Path $lane "a6_repeat_$i.txt"
    $p = Start-Process $exe -ArgumentList '--pin', '6' -NoNewWindow -PassThru -RedirectStandardOutput $out
    $p.WaitForExit(); "repeat $i exit $($p.ExitCode) (cpu before {0:N0} %)" -f $cpu
    Select-String $out -Pattern '=> size' | ForEach-Object Line
  }
} finally { Remove-Item $lock -Force -ErrorAction SilentlyContinue }
