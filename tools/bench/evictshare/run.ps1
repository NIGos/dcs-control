#Requires -Version 7
<#
  VRAM audit item C, step 0: does Evict of a texture shared with another process free memory? (evictshare.cpp)
  pwsh -File tools\bench\evictshare\run.ps1 [-Textures 3] [-Width 1952] [-Height 1928] [-Array 2] [-Opener d3d11|d3d12] [-BuildOnly]
  The exe goes to <main checkout>\artifacts\bench-bin\evictshare (not in git); the output to its run-<time>-<opener>.txt.
  A GPU test: refuses while artifacts\.lane\pilot-busy.flag exists (DCSC_PILOT_BUSY) or DCS.exe runs; takes
  artifacts\.lane\quiet.lock (DCSC_QUIET_LOCK) for its run and removes it after, waits while someone else holds it.
  Built and run below normal. About 15 s and ~0.7 GB of VRAM at the default sizes.
#>
param([int]$Textures = 3, [int]$Width = 1952, [int]$Height = 1928, [int]$Array = 2, [ValidateSet('d3d11', 'd3d12')][string]$Opener = 'd3d11', [switch]$BuildOnly)
$ErrorActionPreference = 'Stop'
$common = (& git -C $PSScriptRoot rev-parse --path-format=absolute --git-common-dir 2>$null)
$main = if ($common) { Split-Path -Parent $common } else { (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path }
$flag = if ($env:DCSC_PILOT_BUSY) { $env:DCSC_PILOT_BUSY } else { Join-Path $main 'artifacts\.lane\pilot-busy.flag' }
$lock = if ($env:DCSC_QUIET_LOCK) { $env:DCSC_QUIET_LOCK } else { Join-Path $main 'artifacts\.lane\quiet.lock' }
$bin = Join-Path $main 'artifacts\bench-bin\evictshare'; New-Item -ItemType Directory -Force $bin | Out-Null
$exe = Join-Path $bin 'evictshare.exe'
$src = Join-Path $PSScriptRoot 'evictshare.cpp'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
if (-not (Test-Path $exe) -or (Get-Item $src).LastWriteTime -gt (Get-Item $exe).LastWriteTime) {
  $line = "`"$repo\scripts\msvc.cmd`" cl /nologo /O2 /EHsc /std:c++17 /W4 `"/Fe:$exe`" `"/Fo:$bin\evictshare.obj`" `"$src`""
  $p = Start-Process cmd -ArgumentList "/s /c `"$line`"" -NoNewWindow -PassThru
  try { $p.PriorityClass = 'BelowNormal' } catch {}
  $p.WaitForExit(); if ($p.ExitCode -ne 0) { throw "build failed ($($p.ExitCode))" }
}
if ($BuildOnly) { Write-Host "built $exe"; exit 0 }
if (Test-Path -LiteralPath $flag) { Write-Host "refused: $flag exists (the pilot is using the PC)"; exit 2 }
if (Get-Process DCS -ErrorAction SilentlyContinue) { Write-Host 'refused: DCS.exe is running'; exit 2 }
. (Join-Path $repo 'scripts\quiet-lock.ps1')
# Waits for someone else's lock without a limit, as before (a week), then takes it atomically; DCSC_LOCK_OWNER wins over the name.
$tookLock = Enter-QuietLock -What 'evictshare two-process Evict test' -Owner 'evictshare' -ExpectedMinutes 2 -TimeoutSec 604800 -LockPath $lock
try {
  $out = Join-Path $bin ("run-{0}-{1}.txt" -f (Get-Date -Format 'yyyyMMdd-HHmmss'), $Opener)
  $p = Start-Process $exe -ArgumentList '--textures', $Textures, '--width', $Width, '--height', $Height, '--array', $Array, '--opener', $Opener, '--busy-flag', "`"$flag`"" -NoNewWindow -PassThru -RedirectStandardOutput $out
  try { $p.PriorityClass = 'BelowNormal' } catch {}
  $p.WaitForExit(); Get-Content $out; exit $p.ExitCode
} finally { if ($tookLock) { [void](Exit-QuietLock -Owner 'evictshare' -LockPath $lock) } }
