# Builds item_price_bench.exe (x64, /O2) with scripts\msvc.cmd under a shared hold of the quiet lane, at BelowNormal priority.
param([string]$Out = (Join-Path ([IO.Path]::GetTempPath()) 'dcsc-item-price-bench'))
$ErrorActionPreference = 'Stop'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
$scripts = Join-Path $PSScriptRoot '..\..\..\..\scripts' | Resolve-Path
. (Join-Path $scripts 'build-jobs.ps1')
[void](Get-BuildJobs)
New-Item -ItemType Directory -Force $Out | Out-Null
Push-Location $Out
try { & (Join-Path $scripts 'msvc.cmd') cl /nologo /O2 /EHsc /std:c++17 /W4 /MT (Join-Path $PSScriptRoot 'item_price_bench.cpp') /Fe:item_price_bench.exe }
finally { Pop-Location }
if ($LASTEXITCODE -ne 0) { throw "build failed ($LASTEXITCODE)" }
Write-Host "OK: $Out\item_price_bench.exe"
