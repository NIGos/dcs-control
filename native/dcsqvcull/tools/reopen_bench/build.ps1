# Builds reopen_bench.exe (x64, /O2) at BelowNormal priority into %TEMP%\dcsc-reopen-bench. Take the shared lane around
# it, and the exclusive quiet lock around a timing run: reopen_bench.exe masks.txt
$ErrorActionPreference = 'Stop'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
$vs = & (Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe') -latest -products * -property installationPath
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
$out = Join-Path ([IO.Path]::GetTempPath()) 'dcsc-reopen-bench'
New-Item -ItemType Directory -Force $out | Out-Null
cmd /c "`"$vcvars`" >nul && cd /d `"$out`" && cl /nologo /O2 /EHsc /std:c++17 /W4 /MT `"$PSScriptRoot\reopen_bench.cpp`""
if ($LASTEXITCODE -ne 0) { throw "build failed ($LASTEXITCODE)" }
Write-Host "OK: $out\reopen_bench.exe"
