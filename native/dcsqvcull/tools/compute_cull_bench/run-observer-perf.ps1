# The compute cull observer's own cost on the PC's GPU (2026-12-21, dev/ccull-078): the DCS mix (77 large surface draws,
# 18 with mutable indices, 81 small ones, the split filter on, 9 model draws and 12 command lists first), the observer as
# flown on 2026-12-16 and with the small-draw skip in turns, cold and warm, 3 reps each; then the parts (ns per note).
# Under the exclusive quiet lock; refuses while the pilot uses the PC, DCS runs or the GPU is busy. About 6 minutes.
#   pwsh -NoProfile -File run-observer-perf.ps1 -Exe <build>\test\DcsQvCullTests_cull.exe [-Log <file>] [-WaitSec 7200]
param([Parameter(Mandatory)][string]$Exe, [string]$Log = '', [int]$WaitSec = 7200)
$ErrorActionPreference = 'Stop'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
. (Join-Path $PSScriptRoot '..\..\..\..\scripts\quiet-lock.ps1')
$lane = Get-QuietLane
if (Test-Path -LiteralPath $lane.Busy) { Write-Host 'REFUSED: the pilot is using the PC.'; exit 3 }
if (-not $Log) { $Log = Join-Path (Split-Path -Parent $Exe) ("ccull-observer-perf-{0:yyyyMMdd-HHmm}.log" -f (Get-Date)) }
$took = Enter-QuietLock -What 'compute cull observer perf' -Owner 'ccull-perf' -ExpectedMinutes 8 -TimeoutSec $WaitSec -LockPath $lane.Lock
$code = 0
try {
  if (Get-Process -Name DCS -ErrorAction SilentlyContinue) { Write-Host 'REFUSED: DCS.exe is running.'; exit 1 }
  if (Test-Path -LiteralPath $lane.Busy) { Write-Host 'REFUSED: the pilot is using the PC.'; exit 3 }
  $busy = 0
  1..5 | ForEach-Object { $busy = [Math]::Max($busy, [int]((& nvidia-smi --query-gpu=utilization.gpu --format=csv,noheader,nounits | Select-Object -First 1).Trim())); Start-Sleep 1 }
  Write-Host "$(Get-Date -Format o) GPU use before: $busy %"
  if ($busy -gt 20) { Write-Host 'REFUSED: GPU busy.'; exit 1 }
  foreach ($k in 'QV_CCULL_PERF_WARP', 'QV_CCULL_PARTS', 'QV_CCULL_PERF_WARM', 'QV_CCULL_PERF_PAIRS', 'QV_CCULL_NOFAST') { Remove-Item "Env:$k" -ErrorAction SilentlyContinue }
  $env:QV_CCULL_ONLY = '1'; $env:QV_CCULL_PERF = '1'; $env:QV_CCULL_PERF_MIX = '1'
  $p = Start-Process -FilePath $Exe -RedirectStandardOutput $Log -RedirectStandardError "$Log.err" -NoNewWindow -PassThru
  $p.PriorityClass = 'Normal'
  $p.WaitForExit()
  $code = $p.ExitCode
  Get-Content -LiteralPath $Log | Where-Object { $_ -match '^ccull (perf|part)' }
  Write-Host "log: $Log (exit $code)"
} finally {
  if ($took) { [void](Exit-QuietLock -Owner 'ccull-perf' -LockPath $lane.Lock) }
}
exit $code
