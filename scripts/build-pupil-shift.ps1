#Requires -Version 7
# Builds the pupil shift OpenXR layer (native/pupil_shift) and runs its tests: the geometry and Depth boost unit tests
# (pupil_shift_tests) and the end-to-end harness (pupil_shift_harness: the built DLL under a fake runtime, synthetic
# gaze traces; CSV and SVG traces in artifacts/native/pupil-shift/harness_out).
# -OpenXrInclude: the OpenXR headers when external/cheeky is not checked out next to this script (a separate worktree).
param([string]$OpenXrInclude)
$ErrorActionPreference = 'Stop'
$workspaceRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'build-jobs.ps1')  # Get-BuildJobs: the compile jobs at once
$wrapper = Join-Path $PSScriptRoot 'msvc.cmd'
. (Join-Path $PSScriptRoot 'test-cache.ps1')
Assert-FullTestRun 'Pupil shift'
# Every key the app writes for this component must be read by it (scripts/written-keys.txt).
& (Join-Path $PSScriptRoot 'check-written-keys.ps1')
if ($LASTEXITCODE -ne 0) { throw 'The app writes a key this component never reads (check-written-keys.ps1).' }
# The shared-memory contract headers this layer shares with the DCS engine module must match (the OFXR copies are
# checked by the OFXR build).
& (Join-Path $PSScriptRoot 'check-contracts.ps1') -Only 'native/'
$build = Join-Path $workspaceRoot 'artifacts/native/pupil-shift'
$configure = @('-S', (Join-Path $workspaceRoot 'native/pupil_shift'), '-B', $build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release')
if ($OpenXrInclude) { $configure += "-DOPENXR_INCLUDE=$($OpenXrInclude -replace '\\', '/')" }
& $wrapper cmake @configure
if ($LASTEXITCODE -ne 0) { throw 'Pupil shift configuration failed.' }
& $wrapper cmake --build $build --parallel (Get-BuildJobs)
if ($LASTEXITCODE -ne 0) { throw 'Pupil shift build failed.' }
$testSources = @((Join-Path $workspaceRoot 'native/pupil_shift'))  # its CMakeLists.txt included
# The layer chain test (GitHub #43) runs against the Quad Views DLL this checkout built: a new one runs the tests again.
$quadViewsDll = Join-Path $workspaceRoot 'external/quadviews/bin/x64/Release/XR_APILAYER_MBUCCHIA_quad_views_foveated.dll'
if (Test-Path -LiteralPath $quadViewsDll) { $testSources += $quadViewsDll }
$testFingerprint = Get-NativeTestFingerprint $build $testSources -NoDcs
if (-not (Test-NativeTestsCurrent $build $testFingerprint)) {
    # Two runs: the functional tests beside other builds (a shared quiet-lock hold), then the timing ones (label alone:
    # pupil_shift, head_pose, pupil_shift_harness) with the machine to themselves (msvc.cmd's gate takes the exclusive
    # lock). While the pilot uses the PC the timing run is left out: the build passes unrecorded, as OFXR's pacing phase.
    & $wrapper ctest --test-dir $build --output-on-failure --no-tests=error -LE alone | Tee-Object -Variable functionalOutput
    if ($LASTEXITCODE -ne 0) { throw 'Pupil shift tests failed.' }
    # layer_chain_old_dlls is registered only when CMake is given the old pair of DLLs, which no script has.
    $oldChain = if (-not (Select-String -LiteralPath (Join-Path $build 'CTestTestfile.cmake') -SimpleMatch 'layer_chain_old_dlls' -Quiet)) { 'SKIP layer_chain_old_dlls: no pair of DLLs from before PR #46 given' }
    Save-TestSkips $build (@($functionalOutput) + $oldChain)
    $timingSkip = Get-TimingSkipReason
    if ($timingSkip) { Write-TimingTestsSkipped 'Pupil shift' $timingSkip }
    else {
        $timingPriority = Enter-TimingPriority  # Normal priority for the timing run, also in a BelowNormal build
        try { & $wrapper ctest --test-dir $build --output-on-failure --no-tests=error -L alone | Tee-Object -Variable timingOutput } finally { Exit-TimingPriority $timingPriority }
        if ($LASTEXITCODE -ne 0) { throw 'Pupil shift timing tests failed.' }
        Save-TestSkips $build $timingOutput -Append
        Save-NativeTestsPassed $build $testFingerprint
    }
}
