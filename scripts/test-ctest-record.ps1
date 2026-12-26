#Requires -Version 7
# Tests scripts/ctest-record.ps1 on a small build folder in the temporary folder, with real ctest runs of tests that are
# one-line CMake scripts: which tests are owed, what a pass counts for, and what a failure or a stopped run leaves.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'test-cache.ps1')
. (Join-Path $PSScriptRoot 'ctest-record.ps1')
$bad = 0
function Check([bool]$Ok, [string]$What, [string]$Seen) { if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What $Seen"; $script:bad++ } }
$ctest = Get-Command ctest.exe -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $ctest) { $ctest = Get-Item -LiteralPath (Join-Path $env:ProgramFiles 'CMake/bin/ctest.exe') -ErrorAction SilentlyContinue }
if (-not $ctest) { Write-Host 'SKIP: no ctest.exe on this PC'; exit 0 }
$ctest = if ($ctest.Source) { $ctest.Source } else { $ctest.FullName }
$base = Join-Path ([IO.Path]::GetTempPath()) "dcsc-ctest-record-$PID"
$build = Join-Path $base 'build folder'
$record = Join-Path $build 'tests-passed.jsonl'
$slashed = $build.Replace('\', '/')
$cmake = (Join-Path (Split-Path -Parent $ctest) 'cmake.exe').Replace('\', '/')
function Write-File([string]$Name, [string]$Text) { [IO.File]::WriteAllText((Join-Path $build $Name), $Text) }
function Get-Inputs { @(Get-CtestInputs @((& $ctest --test-dir $build --show-only=json-v1 | Out-String | ConvertFrom-Json).tests) $build @()) }
function Get-Owed($Inputs) { ,[string[]]@((Get-CtestOwed $Inputs (Read-CtestRecord $record)).Name | Where-Object { $_ }) }
function Invoke-Owed($Inputs) {
    $owed = @(Get-CtestOwed $Inputs (Read-CtestRecord $record))
    Invoke-RecordedCtest $owed $record { param($list) & $ctest --test-dir $build --output-on-failure --parallel 4 --tests-from-file $list } 6>$null
}
function Same($Names, [string]$Expected) { ((@($Names) | Sort-Object) -join ' ') -ceq $Expected }
try {
    New-Item -ItemType Directory -Path (Join-Path $build 'work'), (Join-Path $build 'data') -Force | Out-Null
    foreach ($name in 'good', 'other', 'broken', 'skipped') { Write-File "$name.cmake" $(@{ good = ''; other = ''; broken = 'message(FATAL_ERROR "broken")'; skipped = 'message("not here")' }[$name]) }
    Write-File 'layer.dll' 'layer 1'; Write-File 'bridge.ini' 'key=1'; Write-File 'named.ini' 'own=1'; Write-File 'helper.exe' 'helper'; Write-File 'data/table.txt' '1'
    # As CMake writes it. 'good' also names an ini and a folder; its WORK_DIR and log are outputs.
    Write-File 'CTestTestfile.cmake' @"
add_test([=[good]=] "$cmake" "-DINI=$slashed/named.ini" "-DDATA=$slashed/data" "-DWORK_DIR=$slashed/work" "-P" "$slashed/good.cmake" "$slashed/good.log")
add_test([=[other]=] "$cmake" "-P" "$slashed/other.cmake")
set_tests_properties([=[other]=] PROPERTIES LABELS "alone" COST "5")
add_test([=[broken]=] "$cmake" "-P" "$slashed/broken.cmake")
add_test([=[skipped]=] "$cmake" "-P" "$slashed/skipped.cmake")
set_tests_properties([=[skipped]=] PROPERTIES SKIP_REGULAR_EXPRESSION "not here")
"@
    $inputs = Get-Inputs
    Check (Same (Get-Owed $inputs) 'broken good other skipped') 'without a record every test is owed'
    Check (Same ($inputs | Where-Object { $_.Labels -contains 'alone' }).Name 'other') 'the labels come with the tests'
    $run = Invoke-Owed $inputs
    Check ($run.ExitCode -ne 0 -and (Same $run.Passed 'good other') -and (Same $run.Failed 'broken') -and (Same $run.Skipped 'skipped') -and -not $run.Missing.Count -and -not $run.Changed.Count) 'a run says what passed, failed and was skipped' ($run | ConvertTo-Json -Compress)
    Check (Same (Get-Owed (Get-Inputs)) 'broken skipped') 'after a failure only it and the skipped test are owed' "$(Get-Owed (Get-Inputs))"
    Check ((Invoke-Owed (Get-Inputs)).Passed.Count -eq 0) 'the tests that passed do not run again'

    Write-File 'broken.cmake' '# repaired'
    $inputs = Get-Inputs
    $run = Invoke-Owed $inputs
    Check ((Same $run.Passed 'broken') -and (Same (Get-Owed $inputs) 'skipped')) 'the repaired test runs alone and passes'
    Check (-not @(Get-CtestLatePasses $inputs (Read-CtestRecord $record)).Count) 'its failures were those of another program: no retry'
    # The same files, first failing, then passing: a retry, and the stamp has to name it.
    $broken = $inputs | Where-Object Name -EQ 'broken'
    Add-CtestRecord $record $broken 'failed' '1.0'
    Check (Same (Get-Owed $inputs) 'broken skipped') 'a failure after a pass makes the test owed again'
    $null = Invoke-Owed $inputs
    $late = @(Get-CtestLatePasses $inputs (Read-CtestRecord $record))
    Check ($late.Count -eq 1 -and $late[0].Name -ceq 'broken' -and $late[0].PassedAt -eq 2) 'a pass after a failure with the same files is told as a late one' ($late | ConvertTo-Json -Compress)

    foreach ($case in @(
            @{ File = 'named.ini'; Text = 'own=2'; Owed = 'good skipped'; What = 'an ini one test names: that test' },
            @{ File = 'data/table.txt'; Text = '2'; Owed = 'good skipped'; What = 'a file in a folder it names: that test' },
            @{ File = 'other.cmake'; Text = '# changed'; Owed = 'other skipped'; What = "a test's own script: that test" },
            @{ File = 'layer.dll'; Text = 'layer 2'; Owed = 'broken good other skipped'; What = 'a library beside the programs: every test' },
            @{ File = 'bridge.ini'; Text = 'key=2'; Owed = 'broken good other skipped'; What = 'the ini no test names: every test' },
            @{ File = 'helper.exe'; Text = 'helper 2'; Owed = 'broken good other skipped'; What = 'a program no test names: every test' })) {
        $path = Join-Path $build $case.File; $before = [IO.File]::ReadAllText($path)
        [IO.File]::WriteAllText($path, $case.Text)
        $owed = Get-Owed (Get-Inputs)
        Check (Same $owed $case.Owed) "changed, $($case.What)" "$owed"
        [IO.File]::WriteAllText($path, $before)
    }
    Check (Same (Get-Owed (Get-Inputs)) 'skipped') 'the old contents back: the old passes count, whatever the time of the files'
    Write-File 'good.log' 'x'; Write-File 'work/left.txt' 'x'
    Check (Same (Get-Owed (Get-Inputs)) 'skipped') "what a test writes (its log, its WORK_DIR) is no input"
    $env:XRFG_TEST_RECORD_CHECK = '1'
    try { Check (Same (Get-Owed (Get-Inputs)) 'broken good other skipped') 'a variable the tests read: every test' } finally { Remove-Item env:XRFG_TEST_RECORD_CHECK }
    $testFile = Join-Path $build 'CTestTestfile.cmake'; $text = [IO.File]::ReadAllText($testFile)
    [IO.File]::WriteAllText($testFile, $text.Replace('COST "5"', 'COST "9"'))
    Check (Same (Get-Owed (Get-Inputs)) 'skipped') 'the order of the tests is no input'
    [IO.File]::WriteAllText($testFile, $text.Replace('LABELS "alone"', 'LABELS "alone;pacing"'))
    Check (Same (Get-Owed (Get-Inputs)) 'other skipped') 'a property: that test'
    [IO.File]::WriteAllText($testFile, $text)

    # A file that changes while the tests run: they passed with something nobody hashed.
    $inputs = Get-Inputs; Clear-CtestRecord $record
    Check (Same (Get-Owed $inputs) 'broken good other skipped') 'a cleared record: every test is owed'
    Write-File 'layer.dll' 'layer 3'
    $run = Invoke-Owed $inputs
    Check ((Same $run.Changed 'broken good other') -and -not $run.Passed.Count -and (Same (Get-Owed $inputs) 'broken good other skipped')) 'a pass is not recorded when a file has changed since it was hashed'
    Write-File 'layer.dll' 'layer 1'

    # A run that stops half way, and an entry cut off by a crash.
    $inputs = Get-Inputs
    $run = Invoke-RecordedCtest $inputs $record { '1/4 Test #1: good .............................   Passed    0.03 sec'; '2/4 Test  #3: broken ...***Timeout 300.01 sec'; '    Start 2: other' } 6>$null
    Check ((Same $run.Passed 'good') -and (Same $run.Failed 'broken') -and (Same $run.Missing 'other skipped')) 'a stopped run keeps what passed; what it did not come to is missing'
    Check (Same (Get-Owed $inputs) 'broken other skipped') 'and still owed'
    [IO.File]::AppendAllText($record, '{"test":"other","key":"' + ($inputs | Where-Object Name -EQ 'other').Key)
    Check (Same (Get-Owed $inputs) 'broken other skipped') 'an entry cut off by a crash counts for nothing'
    $null = Invoke-Owed $inputs
    Check (Same (Get-Owed $inputs) 'skipped') 'and does not spoil the next one'
    foreach ($line in 'good .... Passed 0.03 sec', '    1/4 Test #1: good', '1/4 Test #1: good ....   Passed    0.03 sec and more') { Check ($null -eq (Get-CtestResultLine $line)) "no result line: $line" }
} finally { Remove-Item -LiteralPath $base -Recurse -Force -ErrorAction SilentlyContinue }
if ($bad) { exit 1 }
exit 0
