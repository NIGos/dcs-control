#Requires -Version 7
# -Force: scripts/cheeky-source.ps1 also writes over files edited by hand in external/cheeky, instead of stopping.
param([ValidateSet('ofxr-core','cheeky')][string]$Component = 'ofxr-core', [switch]$Force)
# Every key the app writes for this component must be read by it (scripts/written-keys.txt).
& (Join-Path $PSScriptRoot 'check-written-keys.ps1')
if ($LASTEXITCODE -ne 0) { throw 'The app writes a key this component never reads (check-written-keys.ps1).' }
$ErrorActionPreference = 'Stop'
$workspaceRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'build-jobs.ps1')  # Get-BuildJobs: the compile jobs at once
$nativeWrapper = Join-Path $PSScriptRoot 'msvc.cmd'
$nativeSource = Join-Path $workspaceRoot ('external/' + $(if ($Component -eq 'ofxr-core') {'ofxr'} else {'cheeky'}))
$nativeBuild = Join-Path $workspaceRoot ('artifacts/native/' + $Component)
$nativeOptions = @('-DCMAKE_BUILD_TYPE=Release')
if ($Component -eq 'cheeky') {
    & (Join-Path $PSScriptRoot 'cheeky-source.ps1') -Force:$Force
    . (Join-Path $PSScriptRoot 'build-stamp.ps1')
    Start-BuildStamp 'cheeky'
    # The Python launcher, not plain "python" (on a PC without Python on PATH that is the Store stub): scripts/python.ps1.
    . (Join-Path $PSScriptRoot 'python.ps1')
}
if ($Component -eq 'ofxr-core') { $nativeOptions += @('-DXRFG_BUILD_LAYER=OFF','-DXRFG_BUILD_STANDALONE=OFF') }
& $nativeWrapper cmake -S $nativeSource -B $nativeBuild -G Ninja @nativeOptions
if ($LASTEXITCODE -ne 0) { throw 'Native CMake configuration failed.' }
& $nativeWrapper cmake --build $nativeBuild --parallel (Get-BuildJobs)
if ($LASTEXITCODE -ne 0) { throw 'Native build failed.' }
if ($Component -eq 'cheeky') {
    # The runtime the tests compare the build with (DcsStereoParity, DcsStereoRuntimeTests): the pinned release's own, one
    # shader corrected. In the build folder, so they and their fingerprint see it.
    Invoke-Python (Join-Path $PSScriptRoot 'cheeky-stereo-runtime.py')
    if ($LASTEXITCODE -ne 0) { throw 'The runtime of the release, which the tests compare with, was not made.' }
}
$testOptions = @('--test-dir',$nativeBuild,'--no-tests=error','--output-on-failure')
# These upstream tests show windows and exercise input capture. The user has
# explicitly requested verification without desktop interaction.
if ($Component -eq 'cheeky') {
    # Mixed WARP calibration is slow under concurrent GPU tests on this host.
    $testOptions += @('-E','([Oo]verlay|MixedCalibration)')
    $testFile = Join-Path $nativeBuild 'CTestTestfile.cmake'
    # Our CMakeLists.txt already raises it to 300; this pins it whatever the generated value is, and
    # fails loudly when CMake's output no longer has the anchor (the old silent Replace never matched).
    # CMake quotes the test name as [=[...]=] or "..." depending on its version: both are taken.
    $timeoutAnchor = [regex]'(CheekyMixedCalibrationTests(?:\]=\]|")\s+PROPERTIES\s+TIMEOUT )"\d+"'
    $testText = [IO.File]::ReadAllText($testFile)
    if ($timeoutAnchor.Matches($testText).Count -ne 1) { throw "CTestTestfile.cmake: the MixedCalibration timeout anchor was not found exactly once ($timeoutAnchor)." }
    [IO.File]::WriteAllText($testFile, $timeoutAnchor.Replace($testText, '$1"300"'))
    # Each run's test data (captures, host-test output, per-process core discovery folders) is never read by a later
    # run and grew to gigabytes: start every test run from empty folders.
    $testBin = Join-Path $nativeBuild 'bin/Release'
    foreach ($folder in 'uevr-test-data', 'standalone-host-tests', 'runtime-host-test-data') {
        $path = Join-Path $testBin $folder
        if (Test-Path -LiteralPath $path) { Get-ChildItem -LiteralPath $path -Force | Remove-Item -Recurse -Force }
    }
    Get-ChildItem -LiteralPath $testBin -Directory -Filter 'core-discovery-*' -ErrorAction SilentlyContinue | Remove-Item -Recurse -Force
}
# The tests are skipped when nothing they read changed since they last all passed (scripts/test-cache.ps1): every
# program and library of the build (Ninja relinks nothing when no source changed; the test data folders above are empty
# by now), the checkout's tests and test assets, the test list ctest runs, this script. DCSC_FORCE_TESTS=1 runs them.
. (Join-Path $PSScriptRoot 'test-cache.ps1')
# Cheeky's tests leave copies of DLLs in per-process folders (<name>-<pid>-<ticks>) and in their data folders: not built,
# so not part of the fingerprint.
$testOutput = '(?i)\\(uevr-test-data|standalone-host-tests|runtime-host-test-data|core-discovery-[^\\]*|[^\\]*-\d+-\d+)\\'
$testFingerprint = Get-NativeTestFingerprint $nativeBuild @((Join-Path $nativeSource 'tests'), (Join-Path $nativeSource 'assets'), (Join-Path $nativeBuild 'CTestTestfile.cmake')) $testOutput
$skipRecord = Join-Path $nativeBuild 'tests-skipped.txt'  # what that pass did not run: the stamp's "skipped" line
if (($Component -ne 'cheeky' -or (Get-Content -LiteralPath $skipRecord -Raw -ErrorAction Ignore)) -and (Test-NativeTestsCurrent $nativeBuild $testFingerprint)) {
    if ($Component -eq 'cheeky') { Save-BuildStamp 'cheeky' -Skipped (Get-Content -LiteralPath $skipRecord -Raw).Trim() }
    return
}
# From here on there is no pass and no build stamp until this run has passed whole: one that fails, is stopped or leaves
# the timing tests out has none, whatever an older run left (DCSC_FORCE_TESTS=1 on unchanged files).
Clear-NativeTestsPassed $nativeBuild
if ($Component -eq 'cheeky') { Clear-BuildStamp 'cheeky' }
# ctest runs directly, not through msvc.cmd: cmd would split the exclusion pattern at its '|'. So it passes msvc.cmd's
# gate itself (scripts/quiet-lock-gate.ps1, with -Hold: the run's hold, shared or exclusive, for this process) right before the run, not only at
# the build start.
$ctest = (& $nativeWrapper where ctest | Select-Object -First 1)
if (-not $ctest) { throw 'ctest not found.' }
. (Join-Path $PSScriptRoot 'quiet-lock-gate.ps1')
# Two runs: the tests without wall-clock verdicts beside other builds (a shared quiet-lock hold), then the timing ones
# (label alone, native/cheeky/source) with the machine to themselves (the exclusive lock). While the pilot uses the PC the
# timing run is left out: the build passes unrecorded (no test pass, no build stamp), as OFXR's pacing phase.
$timingSkip = Get-TimingSkipReason
# The next build empties the test folders: a failed run's logs are copied out first (scripts/keep-failed-tests.ps1).
. (Join-Path $PSScriptRoot 'keep-failed-tests.ps1')
$testsStarted = [DateTime]::UtcNow
function Stop-FailedTests([string]$Message) {
    $data = @(foreach ($folder in 'uevr-test-data', 'standalone-host-tests', 'runtime-host-test-data') { Join-Path $nativeBuild "bin/Release/$folder" })
    $kept = Save-FailedTestLogs $Component $nativeBuild $data $testsStarted (Join-Path $workspaceRoot 'artifacts/test-failures')
    throw "$Message$(if ($kept) { " Logs kept in $kept" })"
}
$testLines = [Collections.Generic.List[string]]::new()
# The routes of other games (label other-games in Cheeky's CMakeLists.txt) keep their pass of their own while the Cheeky
# release, the hooks they share with DCS's route, their programs and fixtures and their names are the same.
$otherGames = @(if ($Component -eq 'cheeky') { & $ctest --test-dir $nativeBuild -N --no-tests=error -L other-games | ForEach-Object { if ($_ -match '^\s*Test\s+#\d+:\s+(\S+)') { $Matches[1] } } })
$otherRecord = Join-Path $nativeBuild 'other-games-passed.txt'; $otherKey = ''; $leaveOut = 'alone'
if ($otherGames.Count) {
    . (Join-Path $PSScriptRoot 'layer-source.ps1')
    $otherFiles = @(foreach ($name in 'src/hooks.cpp', 'src/graphics_observer.cpp', 'tests/uevr_tests.cpp', 'tests/late_attach_tests.cpp', 'tests/standalone_host_tests.cpp', 'tests/runtime_host_tests.cpp', 'tests/fake_*') { Get-Item -Path (Join-Path $nativeSource $name) })
    $otherText = @((Get-CheekyLayer).Pin, (Get-BuildToolset)) + $otherGames + @($otherFiles | ForEach-Object { "$($_.Name) $((Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash)" })
    $otherKey = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes($otherText -join "`n")))
    if ($env:DCSC_FORCE_TESTS -ne '1' -and (Test-RecordKeyCounts "$(Get-Content -LiteralPath $otherRecord -Raw -ErrorAction Ignore)".Trim() $otherKey)) {
        $leaveOut = '^(alone|other-games)$'
        Write-Host "The $($otherGames.Count) tests of other games' routes passed with this release of Cheeky and these hooks ($((Get-Item -LiteralPath $otherRecord).LastWriteTime.ToString('yyyy-MM-dd HH:mm'))): not run again."
    } else { Remove-Item -LiteralPath $otherRecord -Force -ErrorAction SilentlyContinue }
}
foreach ($phase in @(@('-LE', $leaveOut, '--parallel', "$([Math]::Max(2, [Math]::Min(6, (Get-BuildJobs))))"), @('-L', 'alone', '--parallel', '2'))) {
    $runOptions = $testOptions + $phase
    if ($phase[0] -eq '-L') {
        if (-not @(Get-CtestTimingTests $runOptions).Count) { break }   # no timing tests in this suite
        if ($timingSkip) { Write-TimingTestsSkipped $Component $timingSkip; break }
    }
    $gate = Get-CtestGateCode $runOptions -Hold
    if ($gate -ne 0) { throw "Native tests not started (quiet-lock gate ${gate}: $(if ($gate -eq 3) { 'the pilot is using the PC' } else { 'the quiet lock was not released in time' }))." }
    & $ctest @runOptions | ForEach-Object { Write-Host $_; $testLines.Add("$_") }
    if ($LASTEXITCODE -ne 0) { Stop-FailedTests 'Native tests failed.' }
    if ($otherKey -and $leaveOut -ceq 'alone' -and $phase[0] -eq '-LE') { Set-Content -LiteralPath $otherRecord -Value (Get-TestRecordKey $otherKey) -Encoding ascii }
}
if ($Component -eq 'cheeky') {
    # Through msvc.cmd: its gate waits again for a lock taken while the first run was going.
    & $nativeWrapper ctest --test-dir $nativeBuild --no-tests=error --output-on-failure --parallel 1 -R MixedCalibration | ForEach-Object { Write-Host $_; $testLines.Add("$_") }
    if ($LASTEXITCODE -ne 0) { Stop-FailedTests 'Mixed calibration tests failed.' }
}
if ($timingSkip -and @(Get-CtestTimingTests ($testOptions + @('-L', 'alone'))).Count) { return }   # timing tests not run: nothing recorded
if ($Component -ne 'cheeky') { Save-NativeTestsPassed $nativeBuild $testFingerprint; return }
# Not run: what ctest skipped, and the tests left out above (every overlay test shows a window). release-gates.ps1 asks for each.
$notRun = @(Get-TestSkips $testLines) + @(& $nativeWrapper ctest --test-dir $nativeBuild -N --no-tests=error -R '[Oo]verlay' | ForEach-Object { if ($_ -match '^\s*Test\s+#\d+:\s+(\S+)') { "SKIP $($Matches[1]) (excluded)" } })
if ($LASTEXITCODE -ne 0) { throw 'ctest did not list the tests left out.' }
$notRun = if ($notRun.Count) { $notRun -join '; ' } else { 'none' }
if ($notRun -ne 'none') { Write-Warning "Cheeky tests not run, recorded in the build stamp: $notRun" }
Set-Content -LiteralPath $skipRecord -Value $notRun -Encoding utf8
Save-NativeTestsPassed $nativeBuild $testFingerprint
# Built and tested: build-release.ps1 ships the Cheeky DLLs only while their sources match this stamp.
Save-BuildStamp 'cheeky' -Skipped $notRun
