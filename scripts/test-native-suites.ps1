#Requires -Version 7
# Tests when a native suite runs again and when a recorded pass counts (scripts/test-cache.ps1, native-builds.ps1): the
# real build-dcsqvcull.ps1, build-pupil-shift.ps1 and build-binaural.ps1 in a scratch checkout in TEMP, with a stand-in for
# msvc.cmd that notes each ctest run and passes or fails as told. No compiler, no GPU, no DCS, a quiet lane of its own.
#   pwsh -NoProfile -File scripts\test-native-suites.ps1
$ErrorActionPreference = 'Stop'
$scratch = Join-Path ([IO.Path]::GetTempPath()) ("dcsc-native-suites-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$ws = Join-Path $scratch 'checkout'; $told = Join-Path $scratch 'told'
$script:fail = 0; $script:pass = 0
function Check([string]$Name, [bool]$Ok, [string]$Detail) { if ($Ok) { $script:pass++ } else { $script:fail++; Write-Host "FAIL $Name$(if ($Detail) { ": $Detail" })" } }
function Write-File([string]$Path, [string]$Text) { New-Item -ItemType Directory -Path (Split-Path -Parent $Path) -Force | Out-Null; [IO.File]::WriteAllText($Path, $Text) }
# The caller's own settings must not decide a check: all go for the test and come back at its end.
$saved = @{}
foreach ($name in @(Get-ChildItem env: | Where-Object { $_.Name -match '^(DCSC|QV|PUPIL|DCSVR|DCSQV|D3DSUB|BINAURAL|XRFG|CHEEKY|FAKE)_|^DCS_(ROOT|BIN)$' } | ForEach-Object Name) + 'DCSC_QUIET_LOCK', 'DCSC_PILOT_BUSY', 'DCS_ROOT', 'FAKE_TOLD', 'FAKE_MACHINE') {
    $saved[$name] = [Environment]::GetEnvironmentVariable($name); Remove-Item "env:$name" -ErrorAction SilentlyContinue
}
try {
    New-Item -ItemType Directory -Path $told -Force | Out-Null
    $env:DCSC_QUIET_LOCK = Join-Path $scratch 'lane/quiet.lock'; $env:DCSC_PILOT_BUSY = $busy = Join-Path $scratch 'lane/pilot-busy.flag'
    New-Item -ItemType Directory -Path (Split-Path -Parent $busy) | Out-Null
    $env:FAKE_TOLD = $told; $env:FAKE_MACHINE = 'one'; $env:DCS_ROOT = Join-Path $scratch 'dcs'
    Write-File (Join-Path $env:DCS_ROOT 'bin/NGModel.dll') 'dcs 1'; Write-File (Join-Path $env:DCS_ROOT 'manifest.bin') 'files 1'
    foreach ($name in 'build-dcsqvcull.ps1', 'build-pupil-shift.ps1', 'build-binaural.ps1', 'test-cache.ps1', 'quiet-lock.ps1', 'build-jobs.ps1', 'build-stamp.ps1') { Write-File (Join-Path $ws "scripts/$name") ([IO.File]::ReadAllText((Join-Path $PSScriptRoot $name))) }
    # The DCS of the test only, not the one of this PC; and a machine the test can change.
    [IO.File]::AppendAllText((Join-Path $ws 'scripts/test-cache.ps1'), "`nfunction Get-DcsBinsForTests { Join-Path `$env:DCS_ROOT 'bin' }`nfunction Get-TestMachine { `$env:FAKE_MACHINE }`n")
    # FAKE_LEAVES: the pilot's flag is there at the first question and gone at the next.
    [IO.File]::AppendAllText((Join-Path $ws 'scripts/quiet-lock.ps1'), "`nif (`$env:FAKE_LEAVES) { function Get-TimingSkipReason { if (Test-Path -LiteralPath `$env:DCSC_PILOT_BUSY) { Remove-Item -LiteralPath `$env:DCSC_PILOT_BUSY; 'pilot-busy.flag: the pilot is using the PC' } } }`n")
    foreach ($name in 'check-contracts.ps1', 'check-written-keys.ps1', 'check-perception-only-keys.ps1') { Write-File (Join-Path $ws "scripts/$name") '$global:LASTEXITCODE = 0' }
    # msvc.cmd: a ctest run is noted as "functional", "functional without gpu" or "timing"; it prints <component>-<kind>.out
    # and fails when <component>-<kind>.fail is there.
    Write-File (Join-Path $ws 'scripts/msvc.cmd') (@'
@echo off
if /i not "%~1"=="ctest" exit /b 0
set "LINE=%*"
set "KIND=functional"
if not "%LINE:-L alone=%"=="%LINE%" set "KIND=timing"
set "WHAT=dcsqvcull"
if not "%LINE:pupil-shift=%"=="%LINE%" set "WHAT=pupil-shift"
if not "%LINE:binaural=%"=="%LINE%" set "WHAT=binaural"
set "NOTE=%KIND%"
if not "%LINE:_gpu=%"=="%LINE%" set "NOTE=%KIND% without gpu"
echo %NOTE%>>"%FAKE_TOLD%\runs.txt"
if exist "%FAKE_TOLD%\%WHAT%-%KIND%.out" type "%FAKE_TOLD%\%WHAT%-%KIND%.out"
if exist "%FAKE_TOLD%\%WHAT%-%KIND%.out" type "%FAKE_TOLD%\%WHAT%-%KIND%.out" >"%~dp0..\artifacts\native\%WHAT%\Testing\Temporary\LastTest.log"
if exist "%FAKE_TOLD%\%WHAT%-%KIND%.fail" exit /b 8
exit /b 0
'@ -replace "`r?`n", "`r`n")
    foreach ($name in 'dcsqvcull', 'pupil-shift', 'binaural') {
        Write-File (Join-Path $ws "artifacts/native/$name/tests.exe") 'program 1'; Write-File (Join-Path $ws "artifacts/native/$name/CTestTestfile.cmake") 'layer_chain_old_dlls'
        New-Item -ItemType Directory -Path (Join-Path $ws "artifacts/native/$name/Testing/Temporary") -Force | Out-Null
    }
    foreach ($name in 'DcsQvCull.dll', 'DcsQvCullPayload.dll') { Write-File (Join-Path $ws "artifacts/native/dcsqvcull/$name") $name }
    foreach ($file in 'native/dcsqvcull/src/payload.cpp', 'native/dcsqvcull/test/part_base.cpp', 'native/dcsqvcull/lua/DcsQvCull.lua', 'native/dcsqvcull/CMakeLists.txt', 'native/binaural/src/core.cpp', 'native/binaural/include/core.h', 'native/binaural/test/core_test.cpp', 'native/pupil_shift/layer.cpp') { Write-File (Join-Path $ws $file) 'source 1' }

    # Runs a build script in a process of its own and says which ctest runs it made: "functional, timing".
    function Build([string]$Component, [string[]]$Arguments, [hashtable]$Environment = @{}) {
        Remove-Item -LiteralPath (Join-Path $told 'runs.txt') -Force -ErrorAction SilentlyContinue
        foreach ($name in $Environment.Keys) { [Environment]::SetEnvironmentVariable($name, $Environment[$name]) }
        try { $script:output = @(& pwsh -NoProfile -File (Join-Path $ws "scripts/build-$Component.ps1") @Arguments 2>&1 | ForEach-Object { "$_" }) -join "`n"; $script:code = $LASTEXITCODE }
        finally { foreach ($name in $Environment.Keys) { Remove-Item "env:$name" -ErrorAction SilentlyContinue } }
        $ran = if (Test-Path -LiteralPath (Join-Path $told 'runs.txt')) { @(Get-Content -LiteralPath (Join-Path $told 'runs.txt')) -join ', ' } else { 'nothing' }
        if ($code -eq 0) { $ran } else { "$ran, failed" }
    }
    function Is([string]$Name, [string]$Ran, [string]$Expected) { Check $Name ($Ran -ceq $Expected) "ran '$Ran', expected '$Expected'$(if ($Ran -cne $Expected) { "`n$($script:output)" })" }
    function Set-Failing([string]$Run) { Write-File (Join-Path $told "$Run.fail") '' }
    function Set-Passing { Get-ChildItem -LiteralPath $told -Filter '*.fail' | Remove-Item }
    $release = @{ DCSC_BUILD_KIND = 'release' }; $localOnly = @{ DCSC_BUILD_KIND = 'local-only' }; $force = @{ DCSC_FORCE_TESTS = '1' }
    $script:round = 1
    function Edit-Source([string]$File) { $script:round++; Write-File (Join-Path $ws $File) "source $($script:round)" }

    foreach ($c in @{ Name = 'dcsqvcull'; Source = 'native/dcsqvcull/test/part_base.cpp' }, @{ Name = 'pupil-shift'; Source = 'native/pupil_shift/layer.cpp' }) {
        $n = $c.Name
        Is "${n}: the functional tests, then the timing ones" (Build $n) 'functional, timing'
        Is "${n}: nothing changed since a full pass: nothing runs" (Build $n) 'nothing'
        Is "${n}: a signed release counts that pass" (Build $n @() $release) 'nothing'
        Is "${n}: in both its calls" (Build $n @('-FunctionalOnly', '-RunId', 'r0') $release) 'nothing'
        Is "${n}: DCSC_FORCE_TESTS=1 runs everything" (Build $n @() $force) 'functional, timing'

        # A failure costs only what failed.
        Edit-Source $c.Source; Set-Failing "$n-timing"
        Is "${n}: a changed source runs everything; a timing test fails" (Build $n) 'functional, timing, failed'
        Is "${n}: the next try runs only the timing tests" (Build $n) 'timing, failed'
        Set-Passing
        Is "${n}: also for a release" (Build $n @() $release) 'timing'
        Is "${n}: and that is a full pass" (Build $n) 'nothing'
        Edit-Source $c.Source; Set-Failing "$n-functional"
        Is "${n}: a functional test fails: no timing run" (Build $n) 'functional, failed'
        Set-Passing
        Is "${n}: a failed functional run is no pass" (Build $n) 'functional, timing'
        Set-Failing "$n-timing"; $forced = Build $n @() $force; Set-Passing
        Is "${n}: a forced run that fails takes the older pass away" $forced 'functional, timing, failed'
        Is "${n}: so its failed part runs again" (Build $n @() $release) 'timing'

        # Two calls of one release.
        Edit-Source $c.Source
        Is "${n}: the first call runs the functional tests" (Build $n @('-FunctionalOnly', '-RunId', 'r1') $release) 'functional'
        Is "${n}: the second the timing tests" (Build $n @('-RunId', 'r1') $release) 'timing'
        Is "${n}: forced, first call" (Build $n @('-FunctionalOnly', '-RunId', 'r2') $force) 'functional'
        Is "${n}: forced, second call" (Build $n @('-RunId', 'r2') $force) 'timing'
        Is "${n}: forced, a functional pass of another run does not count" (Build $n @('-RunId', 'r3') $force) 'functional, timing'

        # What never counts as a full pass.
        Edit-Source $c.Source
        Is "${n}: timing tests left out" (Build $n @() @{ DCSC_SKIP_TIMING_TESTS = '1' }) 'functional'
        Check "${n}: it says so" $output.Contains('TIMING TESTS NOT VERIFIED')
        Is "${n}: a run without the timing tests is no full pass" (Build $n @() $release) 'timing'
        Edit-Source $c.Source
        Is "${n}: a local-only build" (Build $n @() $localOnly) 'functional, timing'
        Is "${n}: its pass counts for another build here" (Build $n) 'nothing'
        Is "${n}: but not for a release" (Build $n @() $release) 'functional, timing'
        Is "${n}: the release's pass counts for all" (Build $n @() $localOnly) 'nothing'
        Edit-Source $c.Source; Set-Failing "$n-timing"; [void](Build $n @() $localOnly); Set-Passing
        Is "${n}: nor does the functional half of a local-only build" (Build $n @() $release) 'functional, timing'
        Edit-Source $c.Source; Set-Failing "$n-timing"; [void](Build $n @() $localOnly); Set-Passing
        Is "${n}: another build here repeats only its timing tests" (Build $n) 'timing'
        Is "${n}: and that is still no pass for a release" (Build $n @() $release) 'functional, timing'
        Write-File (Join-Path $ws "artifacts/native/$n/tests-passed.stamp") ''
        Is "${n}: an empty record is no pass" (Build $n) 'timing'
        Write-File (Join-Path $ws "artifacts/native/$n/tests.exe") "program $($script:round)"
        Is "${n}: another test program" (Build $n @() $release) 'functional, timing'
        $env:FAKE_MACHINE = "machine $($script:round)"
        Is "${n}: another Windows or graphics driver" (Build $n @() $release) 'functional, timing'
        $reads = if ($n -eq 'dcsqvcull') { 'functional, timing' } else { 'nothing' }  # pupil shift's tests read nothing of DCS
        Write-File (Join-Path $env:DCS_ROOT 'bin/NGModel.dll') "dcs $($script:round) $n"; Is "${n}: another DCS library" (Build $n @() $release) $reads
        Write-File (Join-Path $env:DCS_ROOT 'manifest.bin') "files $($script:round) $n"; Is "${n}: another DCS version with the same libraries" (Build $n @() $release) $reads
        Is "${n}: a switch that picks some of the tests is refused" (Build $n @() @{ QV_FOO_ONLY = '1' }) 'nothing, failed'

        # The SKIP list is the whole suite's, whichever part ran last.
        Edit-Source $c.Source; Write-File (Join-Path $told "$n-functional.out") "SKIP functional check`r`n"; Write-File (Join-Path $told "$n-timing.out") "SKIP timing check`r`n"; Set-Failing "$n-timing"
        [void](Build $n); Set-Passing
        Is "${n}: the timing tests alone" (Build $n) 'timing'
        $skips = @(Get-Content -LiteralPath (Join-Path $ws "artifacts/native/$n/test-skips.txt"))
        Check "${n}: the skip list names both parts" ($skips -contains 'SKIP functional check' -and $skips -contains 'SKIP timing check') ($skips -join '; ')
        Get-ChildItem -LiteralPath $told -Filter '*.out' | Remove-Item
        Check "${n}: -FunctionalOnly wants a run id" ((Build $n @('-FunctionalOnly')) -eq 'nothing, failed' -and $output.Contains('-FunctionalOnly needs -RunId'))
    }

    # ---- The engine alone: its sources are read as text, its stamp, and the GPU groups while the pilot uses the PC -------------
    $n = 'dcsqvcull'; $stamp = Join-Path $ws 'artifacts/build-stamps/dcsqvcull.txt'
    [void](Build $n)
    Edit-Source 'native/dcsqvcull/src/payload.cpp'
    Is 'dcsqvcull: a source its tests read as text, the programs the same' (Build $n @() $release) 'functional, timing'
    Check 'dcsqvcull: a full pass leaves the build stamp' (Test-Path -LiteralPath $stamp)
    Edit-Source 'native/dcsqvcull/src/payload.cpp'; Write-File $busy ''
    Is 'dcsqvcull: the pilot uses the PC: no GPU groups, no timing tests' (Build $n @('-FunctionalOnly', '-RunId', 'b1')) 'functional without gpu'
    Is 'dcsqvcull: the second call beside him has nothing left to run' (Build $n @('-RunId', 'b1')) 'nothing'
    Check 'dcsqvcull: and is no pass' ($output.Contains('TIMING TESTS NOT VERIFIED') -and -not (Test-Path -LiteralPath $stamp))
    Remove-Item -LiteralPath $busy
    Is 'dcsqvcull: once he has gone the pass without the GPU groups does not count' (Build $n @('-RunId', 'b1')) 'functional, timing'
    Edit-Source 'native/dcsqvcull/src/payload.cpp'
    Is 'dcsqvcull: the first call with the GPU groups' (Build $n @('-FunctionalOnly', '-RunId', 'b2')) 'functional'
    Write-File $busy ''; Is 'dcsqvcull: counts also when he starts before the second' (Build $n @('-RunId', 'b2')) 'nothing'; Remove-Item -LiteralPath $busy

    # The pilot leaves while the second call starts: it must not take his functional pass and then run the timing tests too.
    Edit-Source 'native/dcsqvcull/src/payload.cpp'; Write-File $busy ''
    [void](Build $n @('-FunctionalOnly', '-RunId', 'b3'))
    Is 'dcsqvcull: the pilot leaves in the middle: the pass without the GPU groups becomes no full one' (Build $n @('-RunId', 'b3') @{ FAKE_LEAVES = '1' }) 'nothing'
    Is 'dcsqvcull: so a release runs everything' (Build $n @() $release) 'functional, timing'

    # ---- BinauralCore: a real-time test skipped on a busy PC -------------------------------------------------------------------
    $n = 'binaural'; $quick = @{ BINAURAL_RT_RETRIES = '0' }
    Is 'binaural: the functional tests, then the timing ones' (Build $n @() $release) 'functional, timing'
    Is 'binaural: nothing changed: nothing runs' (Build $n @() $release) 'nothing'
    $env:FAKE_MACHINE = 'busy'; Write-File (Join-Path $told 'binaural-timing.out') "    Start 1: binaural_core`r`n1: A12 SKIPPED (PC busy)`r`n"
    Is 'binaural: a busy PC during a release' (Build $n @() ($release + $quick)) 'functional, timing'
    Check 'binaural: an earlier A12 pass does not stand in for it' $output.Contains('A12 NOT VERIFIED')
    Is 'binaural: a busy PC during another build' (Build $n @() $quick) 'functional, timing'
    Check 'binaural: there it does' (-not $output.Contains('A12 NOT VERIFIED'))
    Is 'binaural: recorded for such builds' (Build $n @() $quick) 'nothing'
    Remove-Item -LiteralPath (Join-Path $told 'binaural-timing.out')
    Is 'binaural: a release does not count it' (Build $n @() $release) 'functional, timing'
    Set-Failing 'binaural-timing'; [void](Build $n @() $force); Set-Passing
    Is 'binaural: a forced run that fails takes the older pass away' (Build $n) 'functional, timing'

    # ---- The order of a release's suites, with build scripts that only note when they run ---------------------------------------
    $suites = Join-Path $scratch 'suites'; $notes = Join-Path $scratch 'notes.txt'
    Write-File (Join-Path $suites 'scripts/native-builds.ps1') ([IO.File]::ReadAllText((Join-Path $PSScriptRoot 'native-builds.ps1')))
    foreach ($name in 'dcsqvcull', 'pupil-shift', 'binaural', 'dcs-cpu-opt') {
        Write-File (Join-Path $suites "scripts/build-$name.ps1") @"
param([switch]`$FunctionalOnly, [string]`$RunId)
`$me = '$name' + `$(if (`$FunctionalOnly) { '-functional' })
function Note([string]`$What) { for (`$i = 0; `$i -lt 50; `$i++) { try { [IO.File]::AppendAllText('$notes', "`$What `$me`$(if (`$What -eq 'start') { " run=`$RunId kind=`$(`$env:DCSC_BUILD_KIND) force=`$(`$env:DCSC_FORCE_TESTS)" })``n"); return } catch { Start-Sleep -Milliseconds 20 } } }
Note 'start'; Start-Sleep -Milliseconds `$(if (`$me -eq 'dcs-cpu-opt') { 1500 } else { 200 }); "working"
if (Test-Path -LiteralPath "$told/`$me.fail") { Note 'end'; throw "`$me tests failed." }
Note 'end'
"@
    }
    . (Join-Path $suites 'scripts/native-builds.ps1')
    function Invoke-Suites([hashtable]$Environment) {
        Remove-Item -LiteralPath $notes -Force -ErrorAction SilentlyContinue
        $started = @(Start-NativeSuites 'run7' $Environment)
        $script:failedSuites = @(Complete-NativeSuites $started 'run7' $Environment)
        $script:noted = @(Get-Content -LiteralPath $notes)
    }
    $first = 'dcsqvcull-functional', 'dcs-cpu-opt', 'pupil-shift-functional'
    Invoke-Suites @{ DCSC_BUILD_KIND = 'release' } 6>$null
    Check 'suites: all pass, nothing is reported' (-not $failedSuites.Count)
    Check 'suites: the functional parts and dcs-cpu-opt side by side first' (-not @(Compare-Object $first @($noted[0..5] | ForEach-Object { ($_ -split ' ')[1] } | Sort-Object -Unique)).Count) ($noted -join ' | ')
    Check 'suites: then one after the other, alone' ((@($noted[6..11] | ForEach-Object { ($_ -split ' ')[0..1] -join ' ' }) -join ', ') -ceq 'start dcsqvcull, end dcsqvcull, start pupil-shift, end pupil-shift, start binaural, end binaural') ($noted -join ' | ')
    Check 'suites: both calls of a suite have the same run id' (@($noted | Where-Object { $_ -match '^start (dcsqvcull|pupil-shift)' -and $_ -match ' run=run7 ' }).Count -eq 4) ($noted -join ' | ')
    Check 'suites: each one knows it is a release, and is not forced' (@($noted | Where-Object { $_ -match 'kind=release force=$' }).Count -eq 6) ($noted -join ' | ')
    Check 'suites: this process does not keep the setting' (-not (Test-Path env:DCSC_BUILD_KIND))
    Write-File (Join-Path $told 'dcsqvcull-functional.fail') ''; Write-File (Join-Path $told 'pupil-shift.fail') ''
    Invoke-Suites @{ DCSC_FORCE_TESTS = '1' } 6>$null
    Check 'suites: after a failure the others run to their end' (@($noted | Where-Object { $_ -match '^end (dcs-cpu-opt|pupil-shift-functional|pupil-shift|binaural)$' }).Count -eq 4) ($noted -join ' | ')
    Check 'suites: no timing run after a failed functional part' (-not @($noted | Where-Object { $_ -match '^start dcsqvcull ' }).Count)
    Check 'suites: -ForceTests reaches each one' (@($noted | Where-Object { $_ -match '^start ' }).Count -eq @($noted | Where-Object { $_ -match 'force=1$' }).Count)
    $report = Get-NativeFailureReport $failedSuites
    Check 'suites: all failures in one report, each with its reason and log' ($report.StartsWith('2 native build(s) failed') -and $report.Contains('dcsqvcull-functional: dcsqvcull-functional tests failed. (full output in artifacts/native/dcsqvcull-functional-release.log)') -and $report.Contains('pupil-shift: pupil-shift tests failed.')) $report
    Check 'suites: the log has the whole output' ((Get-Content -LiteralPath (Join-Path $suites 'artifacts/native/pupil-shift-release.log') -Raw) -match 'working')
} finally {
    foreach ($name in $saved.Keys) { [Environment]::SetEnvironmentVariable($name, $saved[$name] ?? [NullString]::Value) }
    Remove-Item -LiteralPath $scratch -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host "test-native-suites: $($script:pass) passed, $($script:fail) failed"
exit $(if ($script:fail) { 1 } else { 0 })
