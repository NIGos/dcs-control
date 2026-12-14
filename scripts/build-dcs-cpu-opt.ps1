#Requires -Version 7
# -BuildOnly: the DLL only, no tests (build-release.ps1 -Sign reads its hash before the long tests).
param([switch]$BuildOnly)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$target = 'x86_64-pc-windows-msvc'
# The crate's version (logged by the DLL at each start: "event=init version=...") is the product's: Cargo.toml and
# Cargo.lock carry Directory.Build.props' VersionPrefix. Checked here, not rewritten, so a build never changes a tracked
# file (a signed release is built from a clean tree). GitHub #41: the log said 0.7.0 in 0.7.1.
$productVersion = (& (Join-Path $PSScriptRoot 'version.ps1')) -replace '-.*$', ''
$crate = Join-Path $root 'native/dcs-cpu-opt'
$crateVersion = if ((Get-Content -LiteralPath (Join-Path $crate 'Cargo.toml') -Raw) -match '(?ms)^\[package\][^\[]*?^version\s*=\s*"([^"]+)"') { $Matches[1] } else { $null }
$lockVersion = if ((Get-Content -LiteralPath (Join-Path $crate 'Cargo.lock') -Raw) -match '(?m)^name = "dcs-cpu-opt"\r?\nversion = "([^"]+)"') { $Matches[1] } else { $null }
if ($crateVersion -ne $productVersion -or $lockVersion -ne $productVersion) {
    throw "native/dcs-cpu-opt is version $crateVersion (Cargo.toml) / $lockVersion (Cargo.lock), the product $productVersion (Directory.Build.props): set both to $productVersion."
}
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
    if ($BuildOnly) {
        cargo build --release --locked --target $target
        if ($LASTEXITCODE -ne 0) { throw 'DCS CPU Opt build failed.' }
        return
    }
    cargo test --release --locked --target $target --lib
    if ($LASTEXITCODE -ne 0) { throw 'DCS CPU Opt tests failed.' }
    # Written also when nothing skipped: the release gate reads a missing list as "the tests did not run".
    if (-not (Test-Path -LiteralPath $skipLog)) { New-Item -ItemType File -Path $skipLog | Out-Null }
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
