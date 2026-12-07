#Requires -Version 7
<#
  REVIEW-2 1.5: build and run the d3d11 call vs ring-write bench (d3d11ring.cpp). CPU-side, one process, ABAB rounds.
  pwsh -File tools\bench\d3d11ring\run.ps1 [-Rounds 6] [-Repeat 2] [-Core 2] [-Calls 200000] [-BuildOnly]
  The exe goes to <main checkout>\artifacts\bench-bin\d3d11ring (not in git); the output to its run-<time>.txt.
  Refuses while artifacts\.lane\pilot-busy.flag exists (DCSC_PILOT_BUSY) or DCS.exe runs. Built and run below normal.
#>
param([int]$Rounds = 6, [int]$Repeat = 2, [int]$Core = 2, [long]$Calls = 200000, [switch]$BuildOnly)
$ErrorActionPreference = 'Stop'
$common = (& git -C $PSScriptRoot rev-parse --path-format=absolute --git-common-dir 2>$null)
$main = if ($common) { Split-Path -Parent $common } else { (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path }
$flag = if ($env:DCSC_PILOT_BUSY) { $env:DCSC_PILOT_BUSY } else { Join-Path $main 'artifacts\.lane\pilot-busy.flag' }
$bin = Join-Path $main 'artifacts\bench-bin\d3d11ring'; New-Item -ItemType Directory -Force $bin | Out-Null
$exe = Join-Path $bin 'd3d11ring.exe'
$src = Join-Path $PSScriptRoot 'd3d11ring.cpp'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
if (-not (Test-Path $exe) -or (Get-Item $src).LastWriteTime -gt (Get-Item $exe).LastWriteTime) {
  $line = "`"$repo\scripts\msvc.cmd`" cl /nologo /O2 /EHsc /std:c++17 `"/Fe:$exe`" `"/Fo:$bin\d3d11ring.obj`" `"$src`" d3d11.lib"
  $p = Start-Process cmd -ArgumentList "/s /c `"$line`"" -NoNewWindow -PassThru
  try { $p.PriorityClass = 'BelowNormal' } catch {}
  $p.WaitForExit(); if ($p.ExitCode -ne 0) { throw "build failed ($($p.ExitCode))" }
}
if ($BuildOnly) { Write-Host "built $exe"; exit 0 }
if (Test-Path -LiteralPath $flag) { Write-Host "refused: $flag exists (the pilot is using the PC)"; exit 2 }
if (Get-Process DCS -ErrorAction SilentlyContinue) { Write-Host 'refused: DCS.exe is running'; exit 2 }
$out = Join-Path $bin ("run-{0}.txt" -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
$p = Start-Process $exe -ArgumentList '--rounds', $Rounds, '--repeat', $Repeat, '--core', $Core, '--calls', $Calls, '--busy-flag', "`"$flag`"" -NoNewWindow -PassThru -RedirectStandardOutput $out
try { $p.PriorityClass = 'BelowNormal' } catch {}
$p.WaitForExit(); Get-Content $out; exit $p.ExitCode
