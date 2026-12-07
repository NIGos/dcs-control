# Runs the A6 constant-buffer upload bench on the NVIDIA GPU.
#   .\run.ps1 [-Smoke] [-Exe <path>] [-Out <folder>]
# Refuses while DCS.exe runs, while the quiet lock is held by someone else, or while the GPU is busy (> 20 % in any
# of 5 samples). Takes the quiet lock (artifacts\.lane\quiet.lock of the main checkout, or $env:DCSC_QUIET_LOCK)
# for the timed run and releases it, also on failure. The bench runs at BelowNormal; -Normal runs it at Normal and
# -Pin N pins its thread to logical core N (CPU-side A/B while builds run: read the paired map/us ratio, not ns).
param([switch]$Smoke, [string]$Exe = '', [string]$Out = '', [int]$Pin = -1, [switch]$Normal)
$ErrorActionPreference = 'Stop'
if (-not $Exe) { $Exe = Join-Path (Join-Path ([IO.Path]::GetTempPath()) 'dcsc-cb-upload-bench') 'cb_upload_bench.exe' }
if (-not (Test-Path $Exe)) { throw "bench missing: run build.ps1 first" }
$lock = $env:DCSC_QUIET_LOCK
if (-not $lock) { $lock = 'E:\Storage\Code Projects\DCSControl\artifacts\.lane\quiet.lock' }
if (Get-Process -Name DCS -ErrorAction SilentlyContinue) { Write-Host 'REFUSED: DCS.exe is running.'; exit 1 }
if (Test-Path $lock) { Write-Host "REFUSED: quiet lock held: $(Get-Content $lock -Raw)"; exit 1 }
$samples = @(); for ($i = 0; $i -lt 5; $i++) { $samples += [int]((& nvidia-smi --query-gpu=utilization.gpu --format=csv,noheader,nounits | Select-Object -First 1).Trim()); Start-Sleep 1 }
Write-Host ("GPU utilization samples: {0}" -f ($samples -join ' '))
if (($samples | Measure-Object -Maximum).Maximum -gt 20) { Write-Host 'REFUSED: GPU busy.'; exit 1 }
New-Item -ItemType Directory -Force (Split-Path $lock) | Out-Null
Set-Content $lock "levers agent (f7): A6 cb upload bench, started $(Get-Date -Format HH:mm), expected 15 min"
try {
  if (-not $Out) { $Out = Join-Path $PSScriptRoot 'results' }
  New-Item -ItemType Directory -Force $Out | Out-Null
  $log = Join-Path $Out ("cb_upload_{0}{1}.txt" -f ($(if ($Smoke) { 'smoke_' } else { '' })), (Get-Date -Format 'yyyyMMdd-HHmmss'))
  & nvidia-smi --query-gpu=name,driver_version,clocks.max.sm,temperature.gpu --format=csv | Out-File $log
  $a = @(); if ($Smoke) { $a += '--smoke' }; if ($Pin -ge 0) { $a += '--pin'; $a += "$Pin" }
  $p = Start-Process -FilePath $Exe -ArgumentList $a -NoNewWindow -PassThru -RedirectStandardOutput "$log.out" -RedirectStandardError "$log.err"
  if (-not $Normal) { try { $p.PriorityClass = 'BelowNormal' } catch {} }
  $p.WaitForExit()
  Get-Content "$log.out" | Add-Content $log; Remove-Item "$log.out"
  Get-Content $log
  $e = Get-Content "$log.err" -ErrorAction SilentlyContinue; if ($e) { Write-Host $e }
  Write-Host "exit $($p.ExitCode); log $log"
  exit $p.ExitCode
} finally { Remove-Item $lock -ErrorAction SilentlyContinue }
