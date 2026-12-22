# Runs the cockpit cube bench. Default: WARP, bytes only. -Gpu: the real card (any vendor), under the quiet lock, about 10 minutes.
#   .\run.ps1 -Dcs <DCS folder> [-Gpu] [-Seconds 420] [-Rounds N] [-Checks N] [-WaitSec 0] [-Out <folder>]
# DCS's seven kernels are copied from its shader archive (read only) into the output folder, never into the tree.
param([switch]$Gpu, [int]$Seconds = 420, [int]$Rounds = 0, [int]$Checks = 0, [int]$WaitSec = 0,
  [Parameter(Mandatory)][string]$Dcs, [string]$Out = (Join-Path ([IO.Path]::GetTempPath()) 'dcsc-cockpit-cube-bench'))
$ErrorActionPreference = 'Stop'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
$exe = Join-Path $Out 'cockpit_cube_bench.exe'
if (-not (Test-Path -LiteralPath $exe)) { & (Join-Path $PSScriptRoot 'build.ps1') -Out $Out }
$stock = Join-Path $Out 'stock'
$md5 = '0b171506fc6acff21acaf12123407fec', 'abd432248c79cb842bf8c3097505ffce', '2eb687325541e68a74ea2fe4f7d63aeb',
  '640720609c54807fb73d100f150fff49', 'c0a4ed2da7a095cd1d18f37ebb91b62e', '07df65e4e3ac94045ff9a0ad1b1a0bba'
& py -3 -I (Join-Path $PSScriptRoot '..\extract_stock_dxbc.py') --fxo (Join-Path $Dcs 'Bazar\shaders\fxo\fxo.edcz') --out $stock --md5 @md5
if ($LASTEXITCODE) { Write-Host 'REFUSED: DCS ships other kernels now, or the archive cannot be read.'; exit 2 }
$a = @('--stock', "`"$stock`""); if ($Rounds) { $a += '--rounds', "$Rounds" }
if ($Checks) { $a += '--checks', "$Checks" }
$took = $false
if ($Gpu) {
  $a += '--gpu', '--seconds', "$Seconds"
  . (Join-Path $PSScriptRoot '..\..\..\..\scripts\quiet-lock.ps1')
  $lock = (Get-QuietLane).Lock
  try { $took = Enter-QuietLock -What 'cockpit cube bench' -Owner 'cockpit-cube-bench' -ExpectedMinutes 10 -TimeoutSec $WaitSec -LockPath $lock }
  catch { Write-Host "REFUSED: $_"; exit 2 }
}
try {
  if ($Gpu) {
    if (Get-Process -Name DCS -ErrorAction SilentlyContinue) { Write-Host 'REFUSED: DCS.exe is running.'; exit 2 }
    $busy = 0
    if (-not (Get-Command nvidia-smi -ErrorAction SilentlyContinue)) { Write-Host 'No nvidia-smi: nothing else may use the GPU now.' }
    else { for ($i = 0; $i -lt 5; $i++) {
      $busy = [Math]::Max($busy, [int]((& nvidia-smi --query-gpu=utilization.gpu --format=csv,noheader,nounits | Select-Object -First 1).Trim()))
      Start-Sleep 1
    } }
    if ($busy -gt 20) { Write-Host "REFUSED: GPU busy ($busy %)."; exit 2 }
  }
  $log = Join-Path $Out ('bench_{0}.txt' -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
  $p = Start-Process -FilePath $exe -ArgumentList $a -NoNewWindow -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
  $null = $p.Handle  # keeps the exit code readable
  $p.PriorityClass = 'BelowNormal'
  $p.WaitForExit()
  Get-Content -LiteralPath $log, "$log.err"
  Write-Host "exit $($p.ExitCode); log $log"
  exit $p.ExitCode
} finally { if ($took) { [void](Exit-QuietLock -Owner 'cockpit-cube-bench' -LockPath $lock) } }
