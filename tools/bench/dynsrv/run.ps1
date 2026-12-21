#Requires -Version 7
<#
  Per-object model data in a DYNAMIC buffer against a video-memory copy of it (dynsrv.cpp; GPU-EMPTY-TIME.md candidate 1).
  pwsh -File tools\bench\dynsrv\run.ps1 [-Rounds 40]     GPU: byte check, then timing (about 2 min)
  pwsh -File tools\bench\dynsrv\run.ps1 -Warp            byte check on the software adapter only
  pwsh -File tools\bench\dynsrv\run.ps1 -BuildOnly
  The exe goes to <main checkout>\artifacts\bench-bin\dynsrv (not in git); the output to its run-<time>.txt.
  The GPU run refuses while pilot-busy.flag exists, while DCS.exe runs, or while another holds quiet.lock; it takes the
  lock itself and releases it. Built and run below normal.
#>
param([int]$Rounds = 40, [switch]$Warp, [switch]$BuildOnly)
$ErrorActionPreference = 'Stop'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
$common = (& git -C $PSScriptRoot rev-parse --path-format=absolute --git-common-dir 2>$null)
$main = if ($common) { Split-Path -Parent $common } else { (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path }
$lane = Join-Path $main 'artifacts\.lane'
$bin = Join-Path $main 'artifacts\bench-bin\dynsrv'; New-Item -ItemType Directory -Force $bin | Out-Null
$exe = Join-Path $bin 'dynsrv.exe'
$src = Join-Path $PSScriptRoot 'dynsrv.cpp'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
if (-not (Test-Path $exe) -or (Get-Item $src).LastWriteTime -gt (Get-Item $exe).LastWriteTime) {
  $line = "`"$repo\scripts\msvc.cmd`" cl /nologo /O2 /EHsc /std:c++20 /W4 /D_CRT_SECURE_NO_WARNINGS `"/Fe:$exe`" `"/Fo:$bin\dynsrv.obj`" `"$src`""
  $p = Start-Process cmd -ArgumentList "/s /c `"$line`"" -NoNewWindow -PassThru
  try { $p.PriorityClass = 'BelowNormal' } catch {}
  $p.WaitForExit(); if ($p.ExitCode -ne 0) { throw "build failed ($($p.ExitCode))" }
}
if ($BuildOnly) { Write-Host "built $exe"; exit 0 }
$out = Join-Path $bin ("run-{0}.txt" -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
function Invoke-Bench([string[]]$a) {
  $p = Start-Process $exe -ArgumentList $a -NoNewWindow -PassThru -RedirectStandardOutput $out
  try { $p.PriorityClass = 'BelowNormal' } catch {}
  $p.WaitForExit(); Get-Content $out | Out-Host; $p.ExitCode
}
if ($Warp) { exit (Invoke-Bench @('--warp', '--verify', '--draws', '300', '--grid', '12', '--size', '256')) }
if (Test-Path -LiteralPath (Join-Path $lane 'pilot-busy.flag')) { Write-Host 'refused: pilot-busy.flag exists (the pilot is using the PC)'; exit 2 }
if (Get-Process DCS -ErrorAction SilentlyContinue) { Write-Host 'refused: DCS.exe is running'; exit 2 }
. (Join-Path $repo 'scripts\quiet-lock.ps1')
$lock = Join-Path $lane 'quiet.lock'
try { $took = Enter-QuietLock -What 'model data placement bench (tools\bench\dynsrv\run.ps1)' -Owner 'dynsrv' -ExpectedMinutes 3 -TimeoutSec 0 -LockPath $lock }
catch { Write-Host "refused: quiet.lock held: $(Get-Content $lock -Raw)"; exit 2 }
try { exit (Invoke-Bench @('--verify', '--rounds', $Rounds)) }
finally { if ($took) { [void](Exit-QuietLock -Owner 'dynsrv' -LockPath $lock) } }
