# Times sps_bench on every scene under the exclusive quiet lock; -VerifyOnly checks the images under a shared hold (with -Warp: no GPU).
#   .\run.ps1 -Dir <folder with sps_bench.exe and *.sps> [-VerifyOnly] [-Warp] [-Scenes a,b] [-Pairs lr,pf] [-Off 1,5] [-Reps 200] [-Log file]
param([Parameter(Mandatory)][string]$Dir, [string]$Scenes = 'low_f2,low_f1,ramp_f2,ramp_f1', [string]$Pairs = 'lr,pf', [string]$Off = '1', [int]$Reps = 200, [int]$WaitSec = 7200, [string]$Log = '', [switch]$VerifyOnly, [switch]$Warp)
$ErrorActionPreference = 'Stop'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
. (Join-Path $PSScriptRoot '..\..\..\..\scripts\quiet-lock.ps1')
if ($Warp -and -not $VerifyOnly) { Write-Host 'REFUSED: -Warp only with -VerifyOnly (times of a software device say nothing).'; exit 1 }
$lane = Get-QuietLane; $exe = Join-Path $Dir 'sps_bench.exe'; $code = 0
function Say([string]$m) { Write-Host $m; if ($Log) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8 } }
if ($VerifyOnly) { $took = Enter-QuietShared -What 'sps bench images' -Owner 'sps-bench' -TimeoutSec $WaitSec -LockPath $lane.Lock }
else {
  if (Test-Path -LiteralPath $lane.Busy) { Say 'REFUSED: the pilot is using the PC.'; exit 3 }
  $took = Enter-QuietLock -What 'sps bench' -Owner 'sps-bench' -ExpectedMinutes 12 -TimeoutSec $WaitSec -LockPath $lane.Lock
}
try {
  if (Get-Process -Name DCS -ErrorAction SilentlyContinue) { Say 'REFUSED: DCS.exe is running.'; exit 1 }
  if (-not $VerifyOnly) {
    $busy = 0
    1..5 | ForEach-Object { $busy = [Math]::Max($busy, [int]((& nvidia-smi --query-gpu=utilization.gpu --format=csv,noheader,nounits | Select-Object -First 1).Trim())); Start-Sleep 1 }
    Say "$(Get-Date -Format o) GPU use before: $busy %"
    if ($busy -gt 20) { Say 'REFUSED: GPU busy.'; exit 1 }
    (Get-Process -Id $PID).PriorityClass = 'Normal'
  }
  foreach ($o in $Off -split ',') { foreach ($p in $Pairs -split ',') { foreach ($s in $Scenes -split ',') {
    Say "== $s, pair $p, offset $o"
    $a = @("$s.sps", '--pair', $p, '--off', $o, '--reps', "$Reps"); if ($VerifyOnly) { $a += '--verify-only' }; if ($Warp) { $a += '--warp' }
    Push-Location $Dir
    try { & $exe @a 2>&1 | ForEach-Object { Say "$_" } } finally { Pop-Location }
    if ($LASTEXITCODE) { Say "exit $LASTEXITCODE"; $code = $LASTEXITCODE }
  } } }
} finally {
  if ($took) { if ($VerifyOnly) { [void](Exit-QuietShared -LockPath $lane.Lock) } else { [void](Exit-QuietLock -Owner 'sps-bench' -LockPath $lane.Lock) } }
}
exit $code
