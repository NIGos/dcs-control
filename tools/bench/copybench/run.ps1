#Requires -Version 7
<#
  REVIEW-3 §5 (A3): build and run the GPU copy bench (copybench.cpp): full-texture copies of the sizes OFXR copies, the
  source written by a draw before every copy, L2 flushed or hot, an unwritten-source control, and a bandwidth sanity
  check (a written, L2-flushed result above the adapter's memory bandwidth is INVALID, exit 4; hot rows may exceed it
  from the L2 and are only labelled; the control is informational).
  pwsh -File tools\bench\copybench\run.ps1 [-Rounds 6] [-PerRound 40] [-MaxGbps <GB/s>] [-BuildOnly]
  The exe goes to <main checkout>\artifacts\bench-bin\copybench (not in git); the output to its run-<time>.txt.
  Running (not building) uses the GPU: it refuses while artifacts\.lane\pilot-busy.flag exists, while DCS.exe runs, or
  while another agent holds artifacts\.lane\quiet.lock; it takes the quiet lock itself and always releases it.
  Built and run below normal.
#>
param([int]$Rounds = 6, [int]$PerRound = 40, [double]$MaxGbps = 0, [switch]$BuildOnly)
$ErrorActionPreference = 'Stop'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
$common = (& git -C $PSScriptRoot rev-parse --path-format=absolute --git-common-dir 2>$null)
$main = if ($common) { Split-Path -Parent $common } else { (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path }
$lane = Join-Path $main 'artifacts\.lane'
$bin = Join-Path $main 'artifacts\bench-bin\copybench'; New-Item -ItemType Directory -Force $bin | Out-Null
$exe = Join-Path $bin 'copybench.exe'
$src = Join-Path $PSScriptRoot 'copybench.cpp'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
if (-not (Test-Path $exe) -or (Get-Item $src).LastWriteTime -gt (Get-Item $exe).LastWriteTime) {
  $line = "`"$repo\scripts\msvc.cmd`" cl /nologo /O2 /EHsc /std:c++17 /W4 `"/Fe:$exe`" `"/Fo:$bin\copybench.obj`" `"$src`""
  $p = Start-Process cmd -ArgumentList "/s /c `"$line`"" -NoNewWindow -PassThru
  try { $p.PriorityClass = 'BelowNormal' } catch {}
  $p.WaitForExit(); if ($p.ExitCode -ne 0) { throw "build failed ($($p.ExitCode))" }
}
if ($BuildOnly) { Write-Host "built $exe"; exit 0 }
if (Test-Path -LiteralPath (Join-Path $lane 'pilot-busy.flag')) { Write-Host 'refused: pilot-busy.flag exists (the pilot is using the PC)'; exit 2 }
if (Get-Process DCS -ErrorAction SilentlyContinue) { Write-Host 'refused: DCS.exe is running'; exit 2 }
. (Join-Path $repo 'scripts\quiet-lock.ps1')
$lock = Join-Path $lane 'quiet.lock'
# Atomic take (DCSC_LOCK_OWNER wins over the script's name); $tookLock is false when the lock was already ours.
try { $tookLock = Enter-QuietLock -What 'A3 copy bench (tools\bench\copybench\run.ps1)' -Owner 'copybench' -ExpectedMinutes 3 -TimeoutSec 0 -LockPath $lock }
catch { Write-Host "refused: quiet.lock held: $(Get-Content $lock -Raw)"; exit 2 }
try {
  $out = Join-Path $bin ("run-{0}.txt" -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
  $arguments = @('--rounds', $Rounds, '--per-round', $PerRound)
  if ($MaxGbps -gt 0) { $arguments += @('--max-gbps', $MaxGbps) }
  $p = Start-Process $exe -ArgumentList $arguments -NoNewWindow -PassThru -RedirectStandardOutput $out
  try { $p.PriorityClass = 'BelowNormal' } catch {}
  $p.WaitForExit(); Get-Content $out; exit $p.ExitCode
} finally { if ($tookLock) { [void](Exit-QuietLock -Owner 'copybench' -LockPath $lock) } }
