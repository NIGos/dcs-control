#Requires -Version 7
# Builds the DCS engine optimizations (native/dcsqvcull: loader and payload DLLs) and runs their offline tests.
# -Research / -SrvTrim: a developer build with the shelved research code (native/dcsqvcull/src/build_flags.h:
# DCSQV_DEV_RESEARCH, DCSQV_DEV_SRVTRIM) and its tests, in artifacts/native/dcsqvcull-dev. Never packaged: the release
# takes artifacts/native/dcsqvcull, which this script without either switch always builds with both flags off.
param([switch]$Research, [switch]$SrvTrim)
$ErrorActionPreference = 'Stop'
$workspaceRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'build-jobs.ps1')  # Get-BuildJobs: the compile jobs at once
$wrapper = Join-Path $PSScriptRoot 'msvc.cmd'
# The shared-memory contract headers this module shares with the pupil shift layer must match (the OFXR copies are
# checked by the OFXR build).
& (Join-Path $PSScriptRoot 'check-contracts.ps1') -Only 'native/'
# Every [Perception] key the module reads must reach it with Engine Optimizations off too (PerceptionOnlyConfig).
& (Join-Path $PSScriptRoot 'check-perception-only-keys.ps1')
if ($LASTEXITCODE -ne 0) { throw 'A [Perception] key is dead with Engine Optimizations off (check-perception-only-keys.ps1).' }
# Every key the app writes for this component must be read by it (scripts/written-keys.txt).
& (Join-Path $PSScriptRoot 'check-written-keys.ps1')
if ($LASTEXITCODE -ne 0) { throw 'The app writes a key this component never reads (check-written-keys.ps1).' }
$dev = $Research -or $SrvTrim
$build = Join-Path $workspaceRoot ($dev ? 'artifacts/native/dcsqvcull-dev' : 'artifacts/native/dcsqvcull')
# Both flags passed every time: CMake keeps an option's last value in the cache.
$flags = @("-DDCSQV_DEV_RESEARCH=$($Research ? 'ON' : 'OFF')", "-DDCSQV_DEV_SRVTRIM=$($SrvTrim ? 'ON' : 'OFF')")
if ($dev) { Write-Host "DcsQvCull developer build ($($flags -join ' ')) in $build" }
# Binaural audio: the payload compiles BinauralCore from native/binaural/src (its own harness: scripts/build-binaural.ps1).
& $wrapper cmake -S (Join-Path $workspaceRoot 'native/dcsqvcull') -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release @flags
if ($LASTEXITCODE -ne 0) { throw 'DcsQvCull configuration failed.' }
& $wrapper cmake --build $build --parallel (Get-BuildJobs)
if ($LASTEXITCODE -ne 0) { throw 'DcsQvCull build failed.' }
# The tests write reports and bench files into their working folder and read back the newest: they start from an
# empty one, so a report left by an earlier run is never read instead of this run's.
. (Join-Path $PSScriptRoot 'test-cache.ps1')
# The tests' inputs from this repository, unless the caller names others: the far-depth test loads this Quad Views
# build, and the shared-memory layout test compares the module's copy of the header with the pupil shift layer's.
# Set for this script only, so a later build in the same session (another checkout, the pupil shift tests' cache) never
# inherits them.
$testEnvironment = [ordered]@{
    DCSVR_QV_DLL = Join-Path $workspaceRoot 'external/quadviews/bin/x64/Release/XR_APILAYER_MBUCCHIA_quad_views_foveated.dll'
    QV_PERCEPTION_SHM_H = Join-Path $workspaceRoot 'native/pupil_shift/perception_shm.h'
    DCSQV_MODULE_SHM_H = Join-Path $workspaceRoot 'native/dcsqvcull/src/dcsvr_perception_shm.h'
}
# The DCS install the tests against DCS's binaries read (reloc dcs, the hook signatures, shaders): passed explicitly, so
# none of them passes without running; none on this PC is said loudly (they SKIP).
# The sigscan / reloc runner reads DCS_BIN only (test/sigscan_test.h, test/reloc_test.h): a caller's DCS_ROOT names it too.
if (-not $env:DCS_BIN -and -not $env:DCS_ROOT -and ($dcsInstall = Get-DcsInstallForTests 'DcsQvCull')) { $testEnvironment['DCS_BIN'] = Join-Path $dcsInstall 'bin' }
elseif (-not $env:DCS_BIN -and $env:DCS_ROOT -and $env:DCS_ROOT -ne 'none') { $testEnvironment['DCS_BIN'] = Join-Path $env:DCS_ROOT 'bin' }
$callerEnvironment = @{}
foreach ($name in @($testEnvironment.Keys)) {
    $callerEnvironment[$name] = [Environment]::GetEnvironmentVariable($name)
    if (-not $callerEnvironment[$name] -and ($name -ne 'DCSVR_QV_DLL' -or (Test-Path -LiteralPath $testEnvironment[$name]))) { Set-Item "env:$name" $testEnvironment[$name] }
}
try {
    $testSources = @((Join-Path $workspaceRoot 'native/dcsqvcull/test'), (Join-Path $workspaceRoot 'native/dcsqvcull/lua'), (Join-Path $workspaceRoot 'native/dcsqvcull/CMakeLists.txt'),
        (Join-Path $workspaceRoot 'native/binaural/src'), (Join-Path $workspaceRoot 'native/binaural/include'), (Join-Path $workspaceRoot 'native/binaural/test'))
    foreach ($name in @($testEnvironment.Keys)) { if ($name -ne 'DCS_BIN' -and [Environment]::GetEnvironmentVariable($name)) { $testSources += [Environment]::GetEnvironmentVariable($name) } }  # DCS's DLLs: hashed by the fingerprint itself
    $testFingerprint = Get-NativeTestFingerprint $build $testSources
    if (-not (Test-NativeTestsCurrent $build $testFingerprint)) {
        $testRun = Join-Path $build 'test-run'
        if (Test-Path -LiteralPath $testRun) { Get-ChildItem -LiteralPath $testRun -Force | Remove-Item -Recurse -Force }
        # The whole run is kept next to the build, so an intermittent failure can be read afterwards.
        $testLog = Join-Path $build 'ctest-last.log'
        # Two runs: the tests without wall-clock verdicts beside other builds (a shared quiet-lock hold), then the
        # timing ones (label alone: DcsQvCullTests, its Submit variant, the audio end-to-end test) with the machine to
        # themselves (msvc.cmd's gate takes the exclusive lock). While the pilot uses the PC the timing run is left
        # out: the build passes unrecorded, as OFXR's pacing phase.
        $timingSkip = Get-TimingSkipReason
        & $wrapper ctest --test-dir $build --output-on-failure -LE alone 2>&1 | Tee-Object -FilePath $testLog
        $testExit = $LASTEXITCODE
        if ($testExit -eq 0 -and -not $timingSkip) {
            & $wrapper ctest --test-dir $build --output-on-failure -L alone 2>&1 | Tee-Object -FilePath $testLog -Append
            $testExit = $LASTEXITCODE
        }
        if ($testExit -ne 0) {
            Copy-Item -LiteralPath $testLog -Destination (Join-Path $build ('ctest-failed-' + (Get-Date -Format 'yyyyMMdd-HHmmss') + '.log')) -Force
            throw "DcsQvCull tests failed (full output: $testLog)."
        }
        if ($timingSkip) { Write-TimingTestsSkipped 'DcsQvCull' $timingSkip }
        else { Save-NativeTestsPassed $build $testFingerprint }
        # The checks that could not run here (no DCS, no GPU, ...): counted and listed, never counted as passes.
        $lastTest = Join-Path $build 'Testing/Temporary/LastTest.log'  # every test's full output, also the passing ones'
        $skips = @(Get-Content -LiteralPath $lastTest -ErrorAction SilentlyContinue | Where-Object { $_ -match '^\s*SKIP ' } | ForEach-Object { $_.Trim() } | Select-Object -Unique)
        if ($skips.Count) { Write-Warning "DcsQvCull tests: $($skips.Count) check(s) SKIPPED (not run, not passed):`n  $($skips -join "`n  ")" }
        else { Write-Host 'DcsQvCull tests: nothing skipped.' }
    }
} finally {
    foreach ($name in @($testEnvironment.Keys)) { [Environment]::SetEnvironmentVariable($name, $callerEnvironment[$name]) }
}
