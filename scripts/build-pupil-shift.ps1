#Requires -Version 7
# Builds the pupil shift OpenXR layer (native/pupil_shift) and runs its tests: the geometry and Depth boost unit tests
# (pupil_shift_tests) and the end-to-end harness (pupil_shift_harness: the built DLL under a fake runtime, synthetic
# gaze traces; CSV and SVG traces in artifacts/native/pupil-shift/harness_out).
# -OpenXrInclude: the OpenXR headers when external/cheeky is not checked out next to this script (a separate worktree).
# -FunctionalOnly -RunId <id>, then -RunId <id>: the same work in two calls (build-release.ps1 runs the first beside its
# other builds): the first builds and runs the functional tests, the second the timing tests. In every call the functional
# tests are left out when they passed with the same inputs (scripts/test-cache.ps1, functional-passed.stamp; with
# DCSC_FORCE_TESTS=1 only when they did under the same -RunId).
param([string]$OpenXrInclude, [switch]$FunctionalOnly, [string]$RunId)
$ErrorActionPreference = 'Stop'
if ($FunctionalOnly -and -not $RunId) { throw '-FunctionalOnly needs -RunId: the second call names the same one.' }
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
# The Fast head-turn compensation chain test (edge_chain) runs against that one and the OFXR DLL this checkout built.
$ofxrDll = Join-Path $workspaceRoot 'artifacts/native/ofxr-djules75/XR_APILAYER_XRFrameBridge_diagnostic.dll'
if (Test-Path -LiteralPath $ofxrDll) { $testSources += $ofxrDll }
$testFingerprint = Get-NativeTestFingerprint $build $testSources -NoDcs -Machine
if (-not (Test-NativeTestsCurrent $build $testFingerprint)) {
    Clear-NativeTestsPassed $build
    # Two runs: the functional tests beside other builds (a shared quiet-lock hold; the harness's scripted scenarios are
    # pupil_shift_harness_p<k>, side by side), then the timing ones (label alone: pupil_shift, head_pose,
    # pupil_shift_harness with the scenarios the wall clock judges) with the machine to themselves (msvc.cmd's gate takes the exclusive
    # lock). While the pilot uses the PC the timing run is left out: the build passes unrecorded, as OFXR's pacing phase.
    if ($functionalPassed = Get-FunctionalTestsPassed $build $testFingerprint $RunId) {
        Write-Host 'Pupil shift functional tests passed with these inputs already: only the timing tests are left.'
        Save-TestSkips $build $functionalPassed.Skips  # that run's; the timing run adds to it
    } else {
        Clear-FunctionalTestsPassed $build
        & $wrapper ctest --test-dir $build --output-on-failure --no-tests=error -LE alone --parallel ([Math]::Min(8, (Get-BuildJobs))) | Tee-Object -Variable functionalOutput
        if ($LASTEXITCODE -ne 0) { throw 'Pupil shift tests failed.' }
        # layer_chain_old_dlls is registered only when CMake is given the old pair of DLLs, which no script has.
        $oldChain = if (-not (Select-String -LiteralPath (Join-Path $build 'CTestTestfile.cmake') -SimpleMatch 'layer_chain_old_dlls' -Quiet)) { 'SKIP layer_chain_old_dlls: no pair of DLLs from before PR #46 given' }
        Save-TestSkips $build (@($functionalOutput) + $oldChain)
        Save-FunctionalTestsPassed $build $testFingerprint $RunId '' @(Get-Content -LiteralPath (Join-Path $build 'test-skips.txt'))
    }
    if ($FunctionalOnly) { Write-Host "Pupil shift functional tests passed ($RunId); the timing tests are the second call's."; return }
    $timingSkip = Get-TimingSkipReason
    if ($timingSkip) { Write-TimingTestsSkipped 'Pupil shift' $timingSkip }
    else {
        $timingPriority = Enter-TimingPriority  # Normal priority for the timing run, also in a BelowNormal build
        try { & $wrapper ctest --test-dir $build --output-on-failure --no-tests=error -L alone | Tee-Object -Variable timingOutput } finally { Exit-TimingPriority $timingPriority }
        if ($LASTEXITCODE -ne 0) { throw 'Pupil shift timing tests failed.' }
        Save-TestSkips $build $timingOutput -Append
        Save-NativeTestsPassed $build $testFingerprint -NotForRelease:([bool]$functionalPassed.NotForRelease)
    }
}
