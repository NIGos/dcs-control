#Requires -Version 7
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$target = 'x86_64-pc-windows-msvc'
. (Join-Path $PSScriptRoot 'test-cache.ps1')  # Get-DcsInstallForTests
$previous = $env:CARGO_TARGET_DIR
$previousDcs = $env:DCSC_CPU_OPT_DCS
$previousSkipLog = $env:DCSC_CPU_OPT_SKIP_LOG
$env:CARGO_TARGET_DIR = Join-Path $root 'artifacts/native/dcs-cpu-opt'
# The tests against DCS's own ed_sound.dll, Visualizer.dll, edterrain4.dll and Transport.dll read the DCS install the
# app is set to (or Steam's / the registry's): DCSC_CPU_OPT_DCS, unless the caller set it. Each test that cannot run
# (no DCS here, another DCS build) writes a line to the skip log, listed below as SKIP: never a silent pass.
if (-not $env:DCSC_CPU_OPT_DCS -and ($dcsInstall = Get-DcsInstallForTests 'DCS CPU Opt')) { $env:DCSC_CPU_OPT_DCS = $dcsInstall }
$skipLog = Join-Path $env:CARGO_TARGET_DIR 'test-skips.txt'
New-Item -ItemType Directory -Path $env:CARGO_TARGET_DIR -Force | Out-Null
Remove-Item -LiteralPath $skipLog -Force -ErrorAction SilentlyContinue
$env:DCSC_CPU_OPT_SKIP_LOG = $skipLog
Push-Location (Join-Path $root 'native/dcs-cpu-opt')
try {
    cargo test --release --locked --target $target --lib
    if ($LASTEXITCODE -ne 0) { throw 'DCS CPU Opt tests failed.' }
    $skips = @(if (Test-Path -LiteralPath $skipLog) { Get-Content -LiteralPath $skipLog | Select-Object -Unique })
    if ($skips.Count) { Write-Warning "DCS CPU Opt tests: $($skips.Count) test(s) SKIPPED (not run, not passed):`n  SKIP $($skips -join "`n  SKIP ")" }
    else { Write-Host "DCS CPU Opt tests: nothing skipped (DCS binaries from $env:DCSC_CPU_OPT_DCS)." }
    cargo build --release --locked --target $target
    if ($LASTEXITCODE -ne 0) { throw 'DCS CPU Opt build failed.' }
} finally {
    Pop-Location
    $env:CARGO_TARGET_DIR = $previous
    $env:DCSC_CPU_OPT_DCS = $previousDcs
    $env:DCSC_CPU_OPT_SKIP_LOG = $previousSkipLog
}
