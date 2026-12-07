#Requires -Version 7
<#
  Builds vramsnap.exe (G1/G2 sampler) and vramhog.exe (G5 memory holder) at below-normal priority.
  pwsh -File tools\vram\build.ps1 [-Out <folder>]
  Default output: <main checkout>\artifacts\bench-bin\vram (not in git). A source newer than its exe is rebuilt.
#>
param([string]$Out)
$ErrorActionPreference = 'Stop'
$common = (& git -C $PSScriptRoot rev-parse --path-format=absolute --git-common-dir 2>$null)
$main = if ($common) { Split-Path -Parent $common } else { (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path }
if (-not $Out) { $Out = Join-Path $main 'artifacts\bench-bin\vram' }
New-Item -ItemType Directory -Force $Out | Out-Null
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
foreach ($n in 'vramsnap', 'vramhog') {
  $src = Join-Path $PSScriptRoot "$n.cpp"; $exe = Join-Path $Out "$n.exe"
  if ((Test-Path $exe) -and (Get-Item $src).LastWriteTime -le (Get-Item $exe).LastWriteTime) { Write-Host "up to date: $exe"; continue }
  $line = "`"$repo\scripts\msvc.cmd`" cl /nologo /O2 /EHsc /W4 /std:c++17 /DUNICODE /D_UNICODE `"/Fe:$exe`" `"/Fo:$Out\$n.obj`" `"$src`""
  $p = Start-Process cmd -ArgumentList "/s /c `"$line`"" -NoNewWindow -PassThru
  try { $p.PriorityClass = 'BelowNormal' } catch {}
  $p.WaitForExit(); if ($p.ExitCode -ne 0) { throw "$n build failed ($($p.ExitCode))" }
  Write-Host "built $exe"
}
