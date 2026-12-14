# Census, then the bench, for constant-buffer bytes shared between the eyes.
#   .\run.ps1 -Capture <folder with gdd_*.csv> [-Frame 1] [-Restore N] [-Smoke] [-Out <folder>]
# The census and its tests need no quiet PC (pass -CensusOnly). The bench refuses while DCS.exe runs, the quiet lock is
# held, or the GPU is busy (> 20 % in any of 5 samples), and takes the quiet lock for the timed run.
param([string]$Capture = '', [int]$Frame = 1, [int]$Restore = 0, [switch]$Smoke, [switch]$CensusOnly, [string]$Out = '')
$ErrorActionPreference = 'Stop'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
if (-not $Out) { $Out = Join-Path ([IO.Path]::GetTempPath()) 'dcsc-cb-share-bench' }
New-Item -ItemType Directory -Force $Out | Out-Null
$exe = Join-Path $(if ($env:CB_BENCH_OUT) { $env:CB_BENCH_OUT } else { Join-Path ([IO.Path]::GetTempPath()) 'dcsc-cb-share-bench' }) 'cb_share_bench.exe'
$trace = Join-Path $Out "trace_f$Frame.txt"
if ($Capture) {
  & py -3 -I (Join-Path $PSScriptRoot 'cb_share_census.py') $Capture --trace-frame $Frame --trace $trace | Tee-Object (Join-Path $Out 'census.txt')
  if ($LASTEXITCODE) { throw "census failed ($LASTEXITCODE)" }
}
if ($CensusOnly) { exit 0 }
if (-not (Test-Path -LiteralPath $exe)) { throw 'bench missing: run build.ps1 first' }
$a = @(); if ($Smoke) { $a += '--smoke' } else { $a += "`"$trace`"" }
if ($Restore) { $a += '--restore'; $a += "$Restore" }
. (Join-Path $PSScriptRoot '..\..\..\..\scripts\quiet-lock.ps1')
$lock = (Get-QuietLane).Lock
if (Get-Process -Name DCS -ErrorAction SilentlyContinue) { Write-Host 'REFUSED: DCS.exe is running.'; exit 1 }
$busy = 0
for ($i = 0; $i -lt 5; $i++) {
  $busy = [Math]::Max($busy, [int]((& nvidia-smi --query-gpu=utilization.gpu --format=csv,noheader,nounits | Select-Object -First 1).Trim()))
  Start-Sleep 1
}
if ($busy -gt 20) { Write-Host "REFUSED: GPU busy ($busy %)."; exit 1 }
try { $took = Enter-QuietLock -What 'cb share bench' -Owner 'cb-share-bench' -ExpectedMinutes 10 -TimeoutSec 0 -LockPath $lock }
catch { Write-Host "REFUSED: quiet lock held: $(Get-Content -LiteralPath $lock -Raw)"; exit 1 }
try {
  $log = Join-Path $Out ('bench_{0}.txt' -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
  $p = Start-Process -FilePath $exe -ArgumentList $a -NoNewWindow -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
  $null = $p.Handle  # keeps the exit code readable
  $p.WaitForExit()
  Get-Content -LiteralPath $log, "$log.err"
  Write-Host "exit $($p.ExitCode); log $log"
  exit $p.ExitCode
} finally { if ($took) { [void](Exit-QuietLock -Owner 'cb-share-bench' -LockPath $lock) } }
