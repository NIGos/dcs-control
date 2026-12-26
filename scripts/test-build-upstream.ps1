#Requires -Version 7
# scripts/build-upstream.ps1 -Component cheeky in a made-up checkout, with stand-ins for the compiler and ctest: the tests that
# did not run are in the build stamp, also when a later build reuses the pass; the tests of other games' routes keep their pass
# until the hooks change.   pwsh -NoProfile -File scripts/test-build-upstream.ps1
$ErrorActionPreference = 'Stop'; $script:failed = 0; $script:count = 0
function Check([string]$What, [bool]$Ok, [string]$Detail = '') { $script:count++; if ($Ok) { "  ok   $What" } else { $script:failed++; "  FAIL $What $Detail" } }
$ws = Join-Path ([IO.Path]::GetTempPath()) "dcsc-upstream-$([guid]::NewGuid().ToString('N').Substring(0, 8))"
function Write-File([string]$Path, [string]$Text) { $full = Join-Path $ws $Path; [void](New-Item -ItemType Directory -Path (Split-Path -Parent $full) -Force); [IO.File]::WriteAllText($full, $Text) }
function Build { $script:output = @(& pwsh -NoProfile -File (Join-Path $ws 'scripts/build-upstream.ps1') -Component cheeky 2>&1 | ForEach-Object { "$_" }) -join "`n"; $LASTEXITCODE }
function Stamp { $path = Join-Path $ws 'artifacts/build-stamps/cheeky.txt'; if (Test-Path -LiteralPath $path) { @(Get-Content -LiteralPath $path | Where-Object { $_ -like 'skipped *' }) -join '|' } else { 'no stamp' } }
function Runs { $path = Join-Path $ws 'runs.txt'; if (Test-Path -LiteralPath $path) { @(Get-Content -LiteralPath $path).Count } else { 0 } }
$force = $env:DCSC_FORCE_TESTS; $env:DCSC_FORCE_TESTS = $null
try {
    foreach ($name in 'build-upstream.ps1', 'python.ps1', 'test-cache.ps1', 'build-stamp.ps1', 'keep-failed-tests.ps1') { Write-File "scripts/$name" ([IO.File]::ReadAllText((Join-Path $PSScriptRoot $name))) }
    Write-File 'scripts/check-written-keys.ps1' 'exit 0'; Write-File 'scripts/build-jobs.ps1' 'function Get-BuildJobs { 1 }'
    Write-File 'scripts/cheeky-source.ps1' 'param([switch]$Force)'
    Write-File 'scripts/cheeky-stereo-runtime.py' ''
    Write-File 'scripts/layer-source.ps1' "function Get-CheekyLayer { 'cheeky' }`nfunction Get-LayerSourceDrift { if (Test-Path -LiteralPath '$ws/drift') { 'different: src/a.cpp' } }"
    Write-File 'scripts/quiet-lock-gate.ps1' "function Get-TimingSkipReason { }`nfunction Get-CtestTimingTests { }`nfunction Get-CtestGateCode { 0 }"
    Write-File 'scripts/msvc.cmd' "@echo off`r`nif `"%1`"==`"where`" echo $ws\ctest.ps1`r`nif `"%1`"==`"ctest`" pwsh -NoProfile -File $ws\ctest.ps1 %*`r`nexit /b %errorlevel%`r`n"
    Write-File 'ctest.ps1' @"
if (`$args -contains '-N' -and `$args -contains 'other-games') { 'Test project x', '  Test #90: CheekyRealVR-native', '', 'Total Tests: 1'; exit 0 }
if (`$args -contains '-N') { 'Test project x', '  Test #106: CheekyOverlay-UI', '  Test #107: CheekyOverlay-dx11-sdr', '', 'Total Tests: 2'; exit 0 }
if (`$args -contains 'MixedCalibration') { '1/1 Test  #11: CheekyMixedCalibrationTests ......   Passed    1.00 sec'; exit 0 }
Add-Content -LiteralPath '$ws/runs.txt' "run without `$(`$args[[array]::IndexOf(`$args, '-LE') + 1])"
' 1/3 Test   #1: CheekyConfigTests ................   Passed    0.02 sec', ' 2/3 Test   #7: DcsObserver-near-block-low .......***Skipped   0.05 sec', ' 3/3 Test   #8: CheekyLoader-race .......   Passed    0.05 sec'
if (Test-Path -LiteralPath '$ws/fail') { exit 8 }
exit 0
"@
    Write-File 'native/cheeky/source/a.cpp' 'fake'; Write-File 'external/cheeky/tests/a.cpp' 'fake'
    foreach ($name in 'src/hooks.cpp', 'src/graphics_observer.cpp', 'tests/uevr_tests.cpp', 'tests/late_attach_tests.cpp', 'tests/standalone_host_tests.cpp', 'tests/runtime_host_tests.cpp', 'tests/fake_ngx.cpp') { Write-File "external/cheeky/$name" 'fake' }
    Write-File 'artifacts/native/cheeky/CTestTestfile.cmake' "add_test([=[CheekyMixedCalibrationTests]=] `"x`")`nset_tests_properties([=[CheekyMixedCalibrationTests]=] PROPERTIES  TIMEOUT `"300`")"
    Write-File 'artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll' 'layer'
    $want = 'skipped SKIP DcsObserver-near-block-low (ctest: skipped); SKIP CheekyOverlay-UI (excluded); SKIP CheekyOverlay-dx11-sdr (excluded)'

    Write-File 'fail' ''
    Check 'a failed test: no stamp' ((Build) -ne 0 -and (Stamp) -eq 'no stamp' -and (Runs) -eq 1) "$(Stamp)`n$output"
    Remove-Item -LiteralPath (Join-Path $ws 'fail')
    Check 'a pass: the stamp names the skipped and the left-out tests' ((Build) -eq 0 -and (Stamp) -eq $want -and (Runs) -eq 2) "$(Stamp)`n$output"
    Remove-Item -LiteralPath (Join-Path $ws 'artifacts/build-stamps/cheeky.txt')
    Check 'nothing changed: the pass is reused, and its skips with it' ((Build) -eq 0 -and (Stamp) -eq $want -and (Runs) -eq 2) "$(Stamp), $(Runs) runs`n$output"
    Remove-Item -LiteralPath (Join-Path $ws 'artifacts/native/cheeky/tests-skipped.txt'), (Join-Path $ws 'artifacts/build-stamps/cheeky.txt')
    Check 'a pass that did not record its skips is not reused' ((Build) -eq 0 -and (Stamp) -eq $want -and (Runs) -eq 3) "$(Stamp), $(Runs) runs`n$output"
    $env:DCSC_FORCE_TESTS = '1'; Write-File 'fail' ''
    Check 'a forced run that fails takes the older pass and its build stamp away' ((Build) -ne 0 -and (Stamp) -eq 'no stamp' -and (Runs) -eq 4) "$(Stamp), $(Runs) runs`n$output"
    $env:DCSC_FORCE_TESTS = $null; Remove-Item -LiteralPath (Join-Path $ws 'fail')
    Check 'so the next build runs the tests again' ((Build) -eq 0 -and (Stamp) -eq $want -and (Runs) -eq 5) "$(Stamp), $(Runs) runs`n$output"
    Write-File 'artifacts/native/cheeky/tests-skipped.txt' ''
    Check 'an empty list of skips is no record' ((Build) -eq 0 -and (Stamp) -eq $want -and (Runs) -eq 6) "$(Stamp), $(Runs) runs`n$output"
    # The tests of other games' routes (label other-games): run with the first pass, then only when the hooks change.
    $last = { @(Get-Content -LiteralPath (Join-Path $ws 'runs.txt'))[-1] }
    Remove-Item -LiteralPath (Join-Path $ws 'artifacts/native/cheeky/other-games-passed.txt')
    Write-File 'external/cheeky/tests/a.cpp' 'one'; Check 'without a pass of their own the other games'' tests run' ((Build) -eq 0 -and (& $last) -eq 'run without alone') "$(& $last)`n$output"
    Write-File 'external/cheeky/tests/a.cpp' 'two'; Check 'a change that is not in the hooks leaves them out' ((Build) -eq 0 -and (& $last) -eq 'run without ^(alone|other-games)$' -and (Stamp) -eq $want) "$(& $last)`n$output"
    Write-File 'external/cheeky/src/hooks.cpp' 'changed'; Write-File 'artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll' 'with them'; Write-File 'fail' ''; Check 'a change in the hooks runs them again' ((Build) -ne 0 -and (& $last) -eq 'run without alone') "$(& $last)`n$output"
    Remove-Item -LiteralPath (Join-Path $ws 'fail'); Check 'and again after a failure' ((Build) -eq 0 -and (& $last) -eq 'run without alone') "$(& $last)`n$output"
    $env:DCSC_FORCE_TESTS = '1'; Check 'a forced run has them all' ((Build) -eq 0 -and (& $last) -eq 'run without alone') "$(& $last)`n$output"; $env:DCSC_FORCE_TESTS = $null
    Remove-Item -LiteralPath (Join-Path $ws 'artifacts/build-stamps/cheeky.txt'); Write-File 'drift' ''
    Check 'the checkout is no longer that of the sources: no stamp' ((Build) -ne 0 -and (Stamp) -eq 'no stamp' -and $output -match 'different: src/a\.cpp') "$(Stamp)`n$output"
} finally {
    $env:DCSC_FORCE_TESTS = $force
    Remove-Item -LiteralPath $ws -Recurse -Force -ErrorAction SilentlyContinue
}
"$count checks, $failed failed"
exit $(if ($failed) { 1 } else { 0 })
