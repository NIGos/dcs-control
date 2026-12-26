# Test by test: which test of a ctest build passed with exactly which inputs, so a run that fails or is stopped is not
# lost: the next one runs only what is still owed. scripts/test-cache.ps1 says the same of a whole run.
#   . (Join-Path $PSScriptRoot 'test-cache.ps1'); . (Join-Path $PSScriptRoot 'ctest-record.ps1')
#   $tests = Get-CtestInputs $json.tests $build @($PSCommandPath)    # before the run: what each test would run with
#   $record = Read-CtestRecord $file
#   $owed = @(Get-CtestOwed $tests $record)
#   $run = Invoke-RecordedCtest $owed $file { param($list) ctest ... --tests-from-file $list }
# What a pass is worth:
#   - A test's key is a SHA-256 over its command line and properties (environment, labels, limits), the contents of every
#     file named on that command line (the program, the layer, its script, its ini), the libraries the build put beside its
#     programs, every program and ini there that no test names (a test may start or read it), the scripts that run the
#     tests, Windows' build, the graphics driver, and the shell's variables the tests read. Another key: it runs again.
#   - A pass is written the moment ctest reports it, and only while the files of its key are still the ones that were
#     hashed. So a run that is stopped keeps what had passed by then.
#   - The last entry of a test with a key counts: a test that passed once and failed later is owed.
#   - A skipped test is never a pass: it is owed again, and says so again.
#   - A test that passed only after it had failed with the same key keeps its failures: Get-CtestLatePasses, for the
#     build stamp. Clear-CtestRecord (DCSC_FORCE_TESTS=1) forgets them with everything else.
# The record is one JSON object per line ({"test","key","result","seconds","at"}); a line cut off by a crash is ignored.

# The files a test's command line names: as an argument of their own or as -DNAME=<path>. Its log and its WORK_DIR are
# what it writes, not what it reads.
function Get-CtestCommandFiles([string[]]$Command) {
    foreach ($argument in $Command) {
        if ($argument -match '^-DWORK_DIR=') { continue }
        $path = $argument -replace '^-D\w+=', ''
        if ($path -notmatch '^([A-Za-z]:[\\/]|\\\\)' -or $path -match '\.log$') { continue }
        if (Test-Path -LiteralPath $path -PathType Leaf) { [IO.Path]::GetFullPath($path) }
        elseif (Test-Path -LiteralPath $path -PathType Container) { (Get-ChildItem -LiteralPath $path -Recurse -File).FullName }
    }
}
# $Tests is the "tests" of `ctest --show-only=json-v1`. Returns { Name; Labels; Key; Files } per test, Files as they were
# when hashed: { Path; Length; Written; Hash }.
function Get-CtestInputs([object[]]$Tests, [string]$Build, [string[]]$Scripts) {
    $seen = @{}   # path -> { Path; Length; Written; Hash }, each file read once
    $commandFiles = @{}
    foreach ($test in $Tests) { $commandFiles[[string]$test.name] = @(Get-CtestCommandFiles @($test.command) | Where-Object { $_ } | Sort-Object -Unique) }
    $named = [Collections.Generic.HashSet[string]]::new([string[]]@($commandFiles.Values | ForEach-Object { $_ }), [StringComparer]::OrdinalIgnoreCase)
    $shared = @(Get-ChildItem -LiteralPath $Build -File | Where-Object { $_.Extension -eq '.dll' -or ($_.Extension -in '.exe', '.ini' -and -not $named.Contains($_.FullName)) } | ForEach-Object FullName)
    $shared += @($PSCommandPath) + @($Scripts) | Where-Object { $_ }
    $variables = @(Get-ChildItem env: | Where-Object { (Test-NativeTestEnvironmentName $_.Name) -or $_.Name -match '^(XRFG|OFXR|VK)_' } | Sort-Object Name | ForEach-Object { "env $($_.Name)=$($_.Value)" })
    $common = @("machine $(Get-TestMachine)") + $variables
    $sha = [Security.Cryptography.SHA256]::Create()
    foreach ($test in $Tests) {
        $name = [string]$test.name
        $files = @(@($commandFiles[$name]) + $shared | Sort-Object -Unique)
        foreach ($file in $files) {
            if ($seen.ContainsKey($file)) { continue }
            $item = [IO.FileInfo]::new($file)   # its time first: a change while it is read makes the time differ later
            $seen[$file] = [pscustomobject]@{ Path = $file; Length = $item.Length; Written = $item.LastWriteTimeUtc; Hash = '' }
            $seen[$file].Hash = (Get-FileHash -LiteralPath $file -Algorithm SHA256 -ErrorAction Stop).Hash
        }
        $lines = @($common) + @('command ' + (ConvertTo-Json @($test.command) -Compress))
        # COST only orders the tests of a run.
        $lines += @($test.properties | Where-Object { $_.name -ne 'COST' } | Sort-Object name | ForEach-Object { 'property ' + (ConvertTo-Json $_ -Compress -Depth 5) })
        $lines += @(foreach ($file in $files) { "file $file $($seen[$file].Hash)" })
        [pscustomobject]@{
            Name = $name
            Labels = @($test.properties | Where-Object { $_.name -eq 'LABELS' } | ForEach-Object { $_.value })
            Key = [Convert]::ToHexString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($lines -join "`n")))
            Files = @($files | ForEach-Object { $seen[$_] })
        }
    }
}
function Test-CtestInputsUnchanged([object]$Test) {
    foreach ($file in $Test.Files) {
        $now = [IO.FileInfo]::new($file.Path)
        if (-not $now.Exists -or $now.Length -ne $file.Length -or $now.LastWriteTimeUtc -ne $file.Written) { return $false }
    }
    return $true
}
# "<test> <key>" -> { Passed; Failures }: whether the last entry is a pass, and the failures before it.
function Read-CtestRecord([string]$Path) {
    $record = @{}
    if (-not (Test-Path -LiteralPath $Path)) { return $record }
    foreach ($line in [IO.File]::ReadAllLines($Path)) {
        if (-not $line.Trim()) { continue }
        try { $entry = $line | ConvertFrom-Json -ErrorAction Stop } catch { continue }
        if (-not $entry.test -or -not $entry.key -or $entry.result -notin 'passed', 'failed') { continue }
        $id = "$($entry.test) $($entry.key)"
        if (-not $record.ContainsKey($id)) { $record[$id] = [pscustomobject]@{ Passed = $false; Failures = 0 } }
        $record[$id].Passed = $entry.result -ceq 'passed'
        if (-not $record[$id].Passed) { $record[$id].Failures++ }
    }
    return $record
}
function Clear-CtestRecord([string]$Path) { Remove-Item -LiteralPath $Path -Force -ErrorAction SilentlyContinue }
function Add-CtestRecord([string]$Path, [object]$Test, [string]$Result, [string]$Seconds) {
    $line = [ordered]@{ test = $Test.Name; key = $Test.Key; result = $Result; seconds = $Seconds; at = (Get-Date -Format 'yyyy-MM-dd HH:mm:ss') } | ConvertTo-Json -Compress
    [IO.File]::AppendAllText($Path, "$line`n")
}
# The tests without a pass for their key.
function Get-CtestOwed([object[]]$Tests, [hashtable]$Record) { $Tests | Where-Object { $known = $Record["$($_.Name) $($_.Key)"]; -not ($known -and $known.Passed) } }
# The tests that passed only after a failure with the same key, as Format-PacingRetries takes them.
function Get-CtestLatePasses([object[]]$Tests, [hashtable]$Record) {
    foreach ($test in $Tests) {
        $known = $Record["$($test.Name) $($test.Key)"]
        if ($known -and $known.Passed -and $known.Failures) { [pscustomobject]@{ Name = $test.Name; PassedAt = $known.Failures + 1 } }
    }
}
# " 12/182 Test  #40: name .......   Passed   1.23 sec" -> { Name; Result; Seconds }; nothing for any other line.
function Get-CtestResultLine([string]$Line) {
    if ($Line -cmatch '^\s*\d+/\d+\s+Test\s+#\d+:\s+(\S+)\s+\.*\s*(\S.*?)\s+(\d+\.\d+)\s+sec\s*$') {
        $name = $Matches[1]; $state = $Matches[2]; $seconds = $Matches[3]
        $result = if ($state -ceq 'Passed') { 'passed' } elseif ($state -clike '`*`*`*Skipped*') { 'skipped' } else { 'failed' }
        [pscustomobject]@{ Name = $name; Result = $result; Seconds = $seconds }
    }
}
# Runs $Owed through $Run, a script block that is given a file with one test name per line and starts ctest with it
# (--tests-from-file). Every result line is recorded as it comes. Returns ExitCode, Output, and the names by result:
# Passed, Failed, Skipped, Missing (no result line: ctest was stopped, or did not know the test), Changed (passed, but a
# file of its key changed meanwhile, so nothing was recorded).
function Invoke-RecordedCtest([object[]]$Owed, [string]$RecordPath, [scriptblock]$Run) {
    $list = [IO.Path]::ChangeExtension($RecordPath, '.owed.txt')
    [IO.File]::WriteAllLines($list, [string[]]@($Owed.Name))
    # An entry cut off by a crash must not take the next one with it.
    if ((Test-Path -LiteralPath $RecordPath) -and -not [IO.File]::ReadAllText($RecordPath).EndsWith("`n")) { [IO.File]::AppendAllText($RecordPath, "`n") }
    $byName = @{}; foreach ($test in $Owed) { $byName[$test.Name] = $test }
    $results = @{}
    $output = @(& $Run $list | ForEach-Object {
        Write-Host $_
        $line = Get-CtestResultLine $_
        if ($line -and $byName.ContainsKey($line.Name)) {
            $result = $line.Result
            if ($result -ceq 'passed' -and -not (Test-CtestInputsUnchanged $byName[$line.Name])) { $result = 'changed' }
            if ($result -in 'passed', 'failed') { Add-CtestRecord $RecordPath $byName[$line.Name] $result $line.Seconds }
            $results[$line.Name] = $result
        }
        "$_"
    })
    $exit = $LASTEXITCODE
    $of = { param($Result) , [string[]]@($Owed.Name | Where-Object { $results[$_] -ceq $Result }) }
    [pscustomobject]@{
        ExitCode = $exit; Output = $output
        Passed = & $of 'passed'; Failed = & $of 'failed'; Skipped = & $of 'skipped'; Changed = & $of 'changed'
        Missing = [string[]]@($Owed.Name | Where-Object { -not $results.ContainsKey($_) })
    }
}
