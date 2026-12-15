# Builds compute_cull_bench.exe (x64, /O2) at BelowNormal priority under a shared hold of the lane. No GPU use.
#   .\build.ps1 -Out <folder>
param([Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
. (Join-Path $PSScriptRoot '..\..\..\..\scripts\quiet-lock.ps1')
$vs = & (Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe') -latest -products * -property installationPath
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
New-Item -ItemType Directory -Force $Out | Out-Null
$lock = (Get-QuietLane).Lock
$took = Enter-QuietShared -What 'compute cull bench build' -Owner 'cull-bench' -TimeoutSec 7200 -LockPath $lock
try {
  cmd /c "`"$vcvars`" >nul && cd /d `"$Out`" && cl /nologo /O2 /EHsc /std:c++17 /W3 /MT /D_CRT_SECURE_NO_WARNINGS `"$PSScriptRoot\compute_cull_bench.cpp`" /Fe:compute_cull_bench.exe"
  if ($LASTEXITCODE) { throw "build failed ($LASTEXITCODE)" }
} finally { if ($took) { [void](Exit-QuietShared -LockPath $lock) } }
