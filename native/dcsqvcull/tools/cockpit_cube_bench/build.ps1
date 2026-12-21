# Builds cockpit_cube_bench.exe (x64, /O2) with the MSVC toolchain found by vswhere, at BelowNormal priority.
param([string]$Out = (Join-Path ([IO.Path]::GetTempPath()) 'dcsc-cockpit-cube-bench'))
$ErrorActionPreference = 'Stop'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { $vs = & $vswhere -latest -products * -property installationPath }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) { throw "vcvars64.bat not found under $vs" }
New-Item -ItemType Directory -Force $Out | Out-Null
cmd /c "`"$vcvars`" >nul && cd /d `"$Out`" && cl /nologo /O2 /EHsc /std:c++17 /W4 /MT `"$PSScriptRoot\cockpit_cube_bench.cpp`" /Fe:cockpit_cube_bench.exe"
if ($LASTEXITCODE -ne 0) { throw "build failed ($LASTEXITCODE)" }
Write-Host "OK: $Out\cockpit_cube_bench.exe"
