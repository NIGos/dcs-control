#Requires -Version 7
# f7 shader variants: the GPU checks that cannot run while the pilot uses the PC (pending until a quiet window).
#   -Compare : QV_SHCAT_HW=1, the WARP depth comparisons repeated on the real GPU (driver code generation, FMA fusion).
#   -Bench   : QV_SHCAT_BENCH=1, GPU time of DCS's forest shadow PS vs the dither-first variant (needs the quiet lock).
# Both use DCS's blob from the local catalog (never in the repo) when -StockDir has it, else the stock-order build.
# Refuses while DCS.exe runs. Takes the quiet lock for the bench through scripts\quiet-lock.ps1's rules.
#   pwsh -File tools\shaders\gpu-checks.ps1 -Compare -Bench [-Build <build dir>] [-StockDir <folder with <id>.dxbc>]
param(
    [switch]$Compare,
    [switch]$Bench,
    [string]$Build = '',
    [string]$StockDir = ''
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
. (Join-Path $root 'scripts\quiet-lock.ps1')
if (-not $Compare -and -not $Bench) { $Compare = $true }
if (Get-Process DCS -ErrorAction SilentlyContinue) { Write-Host 'DCS.exe is running: no GPU checks now.'; exit 3 }
if (-not $Build) { $Build = Join-Path $root 'artifacts\native\dcsqvcull-shvar' }
$exe = Join-Path $Build 'test\test_main.exe'
if (-not (Test-Path $exe)) { Write-Host "No test build at $exe (scripts\msvc.cmd cmake --build <dir> --target DcsQvCullTests)."; exit 2 }
if (-not $StockDir) {
    $main = (git -C $root rev-parse --path-format=absolute --git-common-dir) -replace '[\\/]\.git$', ''
    $StockDir = Join-Path $main '.cache\shaders\catalog\blobs'
}
if ($Bench -and -not (Test-TimingAllowed 'f7 shader variants bench')) { exit 3 }
$env:QV_SHCAT_ONLY = '1'
$env:QV_SHCAT_STOCK_DIR = $StockDir
$env:QV_SHCAT_HW = if ($Compare) { '1' } else { '0' }
$env:QV_SHCAT_BENCH = if ($Bench) { '1' } else { '0' }
Push-Location (Split-Path $exe)
try {
    & $exe 2>&1 | Select-String 'shader variants|failure'
    exit $LASTEXITCODE
} finally {
    Pop-Location
    'QV_SHCAT_ONLY', 'QV_SHCAT_STOCK_DIR', 'QV_SHCAT_HW', 'QV_SHCAT_BENCH' | ForEach-Object { Remove-Item "env:$_" -ErrorAction SilentlyContinue }
}
