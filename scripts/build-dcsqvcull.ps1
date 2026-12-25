#Requires -Version 7
# Builds the DCS engine optimizations (native/dcsqvcull: loader and payload DLLs) and runs their offline tests.
# -Research: a developer build with the shelved research code (native/dcsqvcull/src/build_flags.h: DCSQV_DEV_RESEARCH)
# and its tests, in artifacts/native/dcsqvcull-dev. Never packaged: the release takes artifacts/native/dcsqvcull, which
# this script without -Research always builds with the research flag off. The SRV tail trim (DCSQV_DEV_SRVTRIM, W-18)
# is in every build since 2026-12-13: it shipped on by default with State filter (97c5d53f) but the release payload
# still had the stand-in (review of 4c7af9b9..7e02de74). -SrvTrim is kept as a no-op for old command lines.
# -BuildOnly: the two DLLs only, no tests and no stamp (build-release.ps1 -Sign reads their hashes before the long tests).
# -FunctionalOnly -RunId <id>, then -RunId <id>: the same work in two calls, as build-pupil-shift.ps1 (build-release.ps1
# runs the first beside its other builds and the app's publish, the second once they have all ended): the first builds
# and runs the functional tests; the second runs the timing tests (label alone) and records a pass. The exclusive quiet
# lock keeps other builds' tests away from the timing run, but not work outside the lane (the app's publish, cargo): the
# timing verdicts failed with those beside them (2026-12-20/21).
# In every call the functional tests are left out when they passed with the same inputs, the GPU groups included
# (scripts/test-cache.ps1, functional-passed.stamp; with DCSC_FORCE_TESTS=1 only when they did under the same -RunId): a
# timing test that failed is tried again without them.
param([switch]$Research, [switch]$SrvTrim, [switch]$BuildOnly, [switch]$FunctionalOnly, [string]$RunId)
$ErrorActionPreference = 'Stop'
if ($FunctionalOnly -and -not $RunId) { throw '-FunctionalOnly needs -RunId: the second call names the same one.' }
$workspaceRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'build-jobs.ps1')  # Get-BuildJobs: the compile jobs at once
$wrapper = Join-Path $PSScriptRoot 'msvc.cmd'
. (Join-Path $PSScriptRoot 'test-cache.ps1')
Assert-FullTestRun 'DcsQvCull'
# The shared-memory contract headers this module shares with the pupil shift layer must match (the OFXR copies are
# checked by the OFXR build).
& (Join-Path $PSScriptRoot 'check-contracts.ps1') -Only 'native/'
# Every [Perception] key the module reads must reach it with Engine Optimizations off too (PerceptionOnlyConfig).
& (Join-Path $PSScriptRoot 'check-perception-only-keys.ps1')
if ($LASTEXITCODE -ne 0) { throw 'A [Perception] key is dead with Engine Optimizations off (check-perception-only-keys.ps1).' }
# Every key the app writes for this component must be read by it (scripts/written-keys.txt).
& (Join-Path $PSScriptRoot 'check-written-keys.ps1')
if ($LASTEXITCODE -ne 0) { throw 'The app writes a key this component never reads (check-written-keys.ps1).' }
$dev = [bool]$Research
$build = Join-Path $workspaceRoot ($dev ? 'artifacts/native/dcsqvcull-dev' : 'artifacts/native/dcsqvcull')
# Every flag passed every time: CMake keeps an option's last value in the cache. The linker maps stay beside the build (they are not part of the
# package): a crash in the module can be read with our function names (round 20261223-0357 had none).
$flags = @("-DDCSQV_DEV_RESEARCH=$($Research ? 'ON' : 'OFF')", '-DDCSQV_DEV_SRVTRIM=ON', '-DDCSQV_LINK_MAP=ON')
if ($dev) { Write-Host "DcsQvCull developer build ($($flags -join ' ')) in $build" }
# Binaural audio: the payload compiles BinauralCore from native/binaural/src (its own harness: scripts/build-binaural.ps1).
& $wrapper cmake -S (Join-Path $workspaceRoot 'native/dcsqvcull') -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release @flags
if ($LASTEXITCODE -ne 0) { throw 'DcsQvCull configuration failed.' }
if ($BuildOnly) {
    & $wrapper cmake --build $build --parallel (Get-BuildJobs) --target DcsQvCull DcsQvCullPayload
    if ($LASTEXITCODE -ne 0) { throw 'DcsQvCull build failed.' }
    Write-Host 'DcsQvCull built (-BuildOnly): no test was run and no build stamp written.'
    return
}
& $wrapper cmake --build $build --parallel (Get-BuildJobs)
if ($LASTEXITCODE -ne 0) { throw 'DcsQvCull build failed.' }
# The tests write reports and bench files into their working folder and read back the newest: they start from an
# empty one, so a report left by an earlier run is never read instead of this run's.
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
# The sigscan runner reads DCS_BIN only (test/sigscan_test.h): a caller's DCS_ROOT names it too.
if (-not $env:DCS_BIN -and -not $env:DCS_ROOT -and ($dcsInstall = Get-DcsInstallForTests 'DcsQvCull')) { $testEnvironment['DCS_BIN'] = Join-Path $dcsInstall 'bin' }
elseif (-not $env:DCS_BIN -and $env:DCS_ROOT -and $env:DCS_ROOT -ne 'none') { $testEnvironment['DCS_BIN'] = Join-Path $env:DCS_ROOT 'bin' }
$callerEnvironment = @{}
foreach ($name in @($testEnvironment.Keys)) {
    $callerEnvironment[$name] = [Environment]::GetEnvironmentVariable($name)
    if (-not $callerEnvironment[$name] -and ($name -ne 'DCSVR_QV_DLL' -or (Test-Path -LiteralPath $testEnvironment[$name]))) { Set-Item "env:$name" $testEnvironment[$name] }
}
# DCS's own stock kernels for the chain fast, shader fast and asub grid checks (without them those checks SKIP): copied
# out of the install's Bazar\shaders\fxo\fxo.edcz (read only) by tools\extract_stock_dxbc.py into the build folder,
# named by MD5 as the tests read them. ED's bytecode stays under artifacts\ (ignored by git). Each variable is set only
# when all of its kernels were found; one the install no longer ships is said loudly (its lever would not engage).
$stockDcsBin = [Environment]::GetEnvironmentVariable('DCS_BIN')
$stockFxo = if ($stockDcsBin) { Join-Path (Split-Path -Parent $stockDcsBin) 'Bazar/shaders/fxo/fxo.edcz' }
if ($stockFxo -and (Test-Path -LiteralPath $stockFxo) -and (Get-Command py -ErrorAction SilentlyContinue)) {
    $stockDir = Join-Path $build 'stock-dxbc'
    # Emptied first: a kernel the install no longer ships must be missing, not yesterday's.
    if (Test-Path -LiteralPath $stockDir) { Remove-Item -LiteralPath $stockDir -Recurse -Force }
    & py -3 -I (Join-Path $workspaceRoot 'native/dcsqvcull/tools/extract_stock_dxbc.py') --fxo $stockFxo --out $stockDir
    if ($LASTEXITCODE -ne 0) { Write-Warning "DcsQvCull tests: the stock kernels were not all extracted (exit $LASTEXITCODE): what is missing is named below." }
    $stockSets = [ordered]@{
        QV_R34_STOCK_DIR = @('7fa44bc571591d74ca45a2e8eb14de88', 'e04d8a271d158223394c66f6bb4ad4f5', 'e492c7c173036520cf5b41c1021bd63d')
        QV_R36_STOCK_DIR = @('e837e87ef7fd45cada7f58d459f1d775', '8d918e57ed41b3c3389fee74bb5de7ce')
        QV_ASUB_DXBC     = @('e24f7d0ae3df0fe759992e53fb2351c3')
    }
    foreach ($name in @($stockSets.Keys)) {
        if ([Environment]::GetEnvironmentVariable($name)) { continue }  # the caller's own
        $files = @($stockSets[$name] | ForEach-Object { Join-Path $stockDir "$_.dxbc" })
        if (@($files | Where-Object { -not (Test-Path -LiteralPath $_) }).Count) {
            Write-Warning "DcsQvCull tests: $name not set: DCS's fxo.edcz lacks $($stockSets[$name] -join ', ') (a DCS update changed a stock kernel, or zstandard is missing)."
            continue
        }
        $testEnvironment[$name] = $name -eq 'QV_ASUB_DXBC' ? $files[0] : $stockDir
        $callerEnvironment[$name] = $null
        Set-Item "env:$name" $testEnvironment[$name]
    }
}
try {
    # src: some tests read the sources as text (invariants, log phrases), and an edit of a comment changes no DLL.
    $testSources = @((Join-Path $workspaceRoot 'native/dcsqvcull/test'), (Join-Path $workspaceRoot 'native/dcsqvcull/src'), (Join-Path $workspaceRoot 'native/dcsqvcull/lua'), (Join-Path $workspaceRoot 'native/dcsqvcull/CMakeLists.txt'),
        (Join-Path $workspaceRoot 'native/binaural/src'), (Join-Path $workspaceRoot 'native/binaural/include'), (Join-Path $workspaceRoot 'native/binaural/test'))
    foreach ($name in @($testEnvironment.Keys)) { if ($name -ne 'DCS_BIN' -and [Environment]::GetEnvironmentVariable($name)) { $testSources += [Environment]::GetEnvironmentVariable($name) } }  # DCS's DLLs: hashed by the fingerprint itself
    $testFingerprint = Get-NativeTestFingerprint $build $testSources -Machine
    if (-not (Test-NativeTestsCurrent $build $testFingerprint)) {
        Clear-NativeTestsPassed $build
        # A pass without the GPU groups counts only while the pilot still uses the PC (they would be left out again, and
        # no pass is recorded); otherwise everything runs.
        $functionalPassed = Get-FunctionalTestsPassed $build $testFingerprint $RunId $(if ((Get-TimingSkipReason) -match '^pilot-busy') { 'no-gpu' })
        $testRun = Join-Path $build 'test-run'
        # The second call keeps the folder as the first left it: the timing run starts from the state it has in one call. When
        # only a failed timing run is repeated, what that run left is there too; no timing test reads a file it did not write
        # itself, and an empty folder would be a state no release has tested.
        if (-not $functionalPassed -and (Test-Path -LiteralPath $testRun)) { Get-ChildItem -LiteralPath $testRun -Force | Remove-Item -Recurse -Force }
        # The whole run is kept next to the build, so an intermittent failure can be read afterwards.
        $testLog = Join-Path $build 'ctest-last.log'
        # Two runs: the tests without wall-clock verdicts beside other builds (a shared quiet-lock hold), then the
        # timing ones (label alone: DcsQvCullTests and its Submit variant, i.e. the suite's timing groups, the audio
        # end-to-end test's CPU time, the d3d11 submission thread's hardware check) with the machine to themselves (msvc.cmd's gate takes the exclusive lock). The suite's other
        # groups are in the first run (DcsQvCullTests_s<k>, _gpu, _sources and their Submit variants). While the pilot uses the PC
        # the timing run is left out: the build passes unrecorded, as OFXR's pacing phase.
        $timingSkip = Get-TimingSkipReason
        # The checks that could not run here (no DCS, no GPU, ...) are read from ctest's LastTest.log (every test's full
        # output, also the passing ones'). ctest rewrites that file on each run, so it is read after each of the two
        # runs (2026-12-13: read once after the second, it lost the first run's SKIPs, the sigscan "SKIP dcs:" lines
        # among them). The list goes to test-skips.txt next to the build: build-release.ps1 -Sign refuses DCS-dependent
        # SKIPs in it (scripts/release-gates.ps1).
        $lastTest = Join-Path $build 'Testing/Temporary/LastTest.log'
        $skipList = Join-Path $build 'test-skips.txt'
        $skips = [Collections.Generic.List[string]]::new()
        # When the functional tests are left out, the list starts with the SKIPs of their recorded run.
        if ($functionalPassed) { foreach ($line in $functionalPassed.Skips) { $skips.Add($line) } }
        Remove-Item -LiteralPath $skipList -Force -ErrorAction SilentlyContinue
        $readSkips = { foreach ($line in @(Get-Content -LiteralPath $lastTest -ErrorAction SilentlyContinue | Where-Object { $_ -match '^\s*SKIP |: no device, .*skipped$' })) { $skips.Add($line.Trim()) } }
        Remove-Item -LiteralPath $lastTest -Force -ErrorAction SilentlyContinue
        # Side by side (at most 8 programs, one of them on the GPU): the DcsQvCullTests
        # shards (test/qv_shard.h) and the small programs; LastTest.log still holds every test's whole output, one after the other.
        # While the pilot uses the PC nothing runs on the real GPU either (a driver reset then is his screen): the tests named
        # *_gpu are left out with the timing ones, and the build passes unrecorded.
        if ($functionalPassed) {
            Write-Host 'DcsQvCull functional tests passed with these inputs already: only the timing tests are left.'
            $testExit = 0
        } else {
            Clear-FunctionalTestsPassed $build
            $gpuSkip = @(if ($timingSkip -match '^pilot-busy') { '-E', '_gpu$' })
            if ($gpuSkip) { Write-Warning 'DcsQvCull GPU TESTS NOT RUN (pilot-busy.flag): DcsQvCullTests_gpu, DcsQvCullTestsSubmit_gpu. They are owed.' }
            & $wrapper ctest --test-dir $build --output-on-failure --no-tests=error -LE alone @gpuSkip --parallel ([Math]::Min(8, (Get-BuildJobs))) 2>&1 | Tee-Object -FilePath $testLog
            $testExit = $LASTEXITCODE
            & $readSkips
            if ($testExit -eq 0) { Save-FunctionalTestsPassed $build $testFingerprint $RunId $(if ($gpuSkip) { 'no-gpu' }) $skips }
        }
        if ($FunctionalOnly) {
            if ($testExit -ne 0) {
                Copy-Item -LiteralPath $testLog -Destination (Join-Path $build ('ctest-failed-' + (Get-Date -Format 'yyyyMMdd-HHmmss') + '.log')) -Force
                throw "DcsQvCull tests failed (full output: $testLog)."
            }
            Set-Content -LiteralPath $skipList -Value @($skips | Select-Object -Unique) -Encoding utf8
            Write-Host "DcsQvCull functional tests passed ($RunId); the timing tests are the second call's."
            return
        }
        if ($testExit -eq 0 -and -not $timingSkip) {
            $timingPriority = Enter-TimingPriority  # Normal priority for the timing run, also in a BelowNormal build
            try {
                Remove-Item -LiteralPath $lastTest -Force -ErrorAction SilentlyContinue
                & $wrapper ctest --test-dir $build --output-on-failure --no-tests=error -L alone 2>&1 | Tee-Object -FilePath $testLog -Append
                $testExit = $LASTEXITCODE
            } finally { Exit-TimingPriority $timingPriority }
            & $readSkips
        }
        if ($testExit -ne 0) {
            Copy-Item -LiteralPath $testLog -Destination (Join-Path $build ('ctest-failed-' + (Get-Date -Format 'yyyyMMdd-HHmmss') + '.log')) -Force
            throw "DcsQvCull tests failed (full output: $testLog)."
        }
        . (Join-Path $PSScriptRoot 'build-stamp.ps1')
        if ($timingSkip) {
            Write-TimingTestsSkipped 'DcsQvCull' $timingSkip
            if (-not $dev) { Remove-Item -LiteralPath (Get-BuildStampPath 'dcsqvcull') -Force -ErrorAction SilentlyContinue }
        } else {
            Save-NativeTestsPassed $build $testFingerprint
            # The DLLs these tests ran (their SHA-256): build-release.ps1 packages only these bytes.
            if (-not $dev) { Save-BuildStamp 'dcsqvcull' }
        }
        $skips = @($skips | Select-Object -Unique)
        Set-Content -LiteralPath $skipList -Value $skips -Encoding utf8
        if ($skips.Count) { Write-Warning "DcsQvCull tests: $($skips.Count) check(s) SKIPPED (not run, not passed):`n  $($skips -join "`n  ")" }
        else { Write-Host 'DcsQvCull tests: nothing skipped.' }
    } elseif (-not $dev) {
        # Unchanged since a full pass of these programs: the stamp names the DLLs that pass ran (a stamp of another
        # checkout state, or none, is replaced).
        . (Join-Path $PSScriptRoot 'build-stamp.ps1')
        Save-BuildStamp 'dcsqvcull'
    }
} finally {
    foreach ($name in @($testEnvironment.Keys)) { [Environment]::SetEnvironmentVariable($name, $callerEnvironment[$name]) }
}
