# Times the bench on every scene under the exclusive quiet lock; -VerifyOnly checks the images under a shared hold.
#   .\run.ps1 -Dir <folder with compute_cull_bench.exe, surf_vs.dxbc, *.ccr> [-VerifyOnly] [-Warp] [-CpuOnly] [-Runs 2] [-WaitSec 7200]
param([Parameter(Mandatory)][string]$Dir, [string]$Scenes = 'low_f2,low_f1,ramp_f2,ramp_f1', [int]$Runs = 2, [int]$WaitSec = 7200, [switch]$VerifyOnly, [switch]$Warp, [switch]$CpuOnly)
$ErrorActionPreference = 'Stop'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
. (Join-Path $PSScriptRoot '..\..\..\..\scripts\quiet-lock.ps1')
$lane = Get-QuietLane; $exe = Join-Path $Dir 'compute_cull_bench.exe'; $code = 0
if ($VerifyOnly) { $took = Enter-QuietShared -What 'compute cull identity' -Owner 'cull-bench' -TimeoutSec $WaitSec -LockPath $lane.Lock }
else {
  if (Test-Path -LiteralPath $lane.Busy) { Write-Host 'REFUSED: the pilot is using the PC.'; exit 3 }
  $took = Enter-QuietLock -What 'compute cull bench' -Owner 'cull-bench' -ExpectedMinutes 5 -TimeoutSec $WaitSec -LockPath $lane.Lock
}
try {
  if (Get-Process -Name DCS -ErrorAction SilentlyContinue) { Write-Host 'REFUSED: DCS.exe is running.'; exit 1 }
  if ($VerifyOnly) { $Runs = 1 }
  else {
    if (Test-Path -LiteralPath $lane.Busy) { Write-Host 'REFUSED: the pilot is using the PC.'; exit 3 }
    $busy = 0
    1..5 | ForEach-Object { $busy = [Math]::Max($busy, [int]((& nvidia-smi --query-gpu=utilization.gpu --format=csv,noheader,nounits | Select-Object -First 1).Trim())); Start-Sleep 1 }
    Write-Host "$(Get-Date -Format o) GPU use before: $busy %"
    if ($busy -gt 20) { Write-Host 'REFUSED: GPU busy.'; exit 1 }
    (Get-Process -Id $PID).PriorityClass = 'Normal'
  }
  for ($r = 1; $r -le $Runs; $r++) {
    foreach ($s in $Scenes -split ',') {
      Write-Host "== run $r, $s"
      $a = @("$s.ccr", 'surf_vs.dxbc'); if (-not $VerifyOnly) { $a += '--cams', '0' }   # other cameras only in the identity run
      if ($VerifyOnly) { $a += '--verify-only' }
      if ($CpuOnly) { $a += '--reps', '0' }
      if ($Warp) { $a += '--warp' }
      Push-Location $Dir
      try { & $exe @a } finally { Pop-Location }
      if ($LASTEXITCODE) { Write-Host "exit $LASTEXITCODE"; $code = $LASTEXITCODE }
    }
  }
} finally {
  if ($took) { if ($VerifyOnly) { [void](Exit-QuietShared -LockPath $lane.Lock) } else { [void](Exit-QuietLock -Owner 'cull-bench' -LockPath $lane.Lock) } }
}
exit $code
