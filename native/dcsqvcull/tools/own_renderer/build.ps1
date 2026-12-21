# Builds walk_bench.exe and restore_bench.exe (x64, /O2) with the MSVC toolchain found by vswhere, at BelowNormal priority.
# Compiling does not use the GPU.
$ErrorActionPreference = 'Stop'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
$here = $PSScriptRoot
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { $vs = & $vswhere -latest -products * -property installationPath }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) { throw "vcvars64.bat not found under $vs" }
$out = Join-Path ([IO.Path]::GetTempPath()) 'dcsc-walk-bench'
if ($env:WALK_BENCH_OUT) { $out = $env:WALK_BENCH_OUT }
New-Item -ItemType Directory -Force $out | Out-Null
$cmd = "`"$vcvars`" >nul && cd /d `"$out`" && cl /nologo /O2 /EHsc /std:c++17 /W4 /MT `"$here\walk_bench.cpp`" /Fe:walk_bench.exe && cl /nologo /O2 /EHsc /std:c++17 /W4 /MT `"$here\restore_bench.cpp`" /Fe:restore_bench.exe"
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { throw "build failed ($LASTEXITCODE)" }
Write-Host "OK: $out"
