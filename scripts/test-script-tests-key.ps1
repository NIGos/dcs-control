#Requires -Version 7
# Tests what test-scripts.ps1 -Cached remembers (scripts/script-tests-key.ps1): in a small git repository in TEMP with one
# file in every folder this checkout has, the real runner and two tests of its own. A change in any folder makes the
# tests run again, but for the few files no script test reads; a failure keeps the passes of the others. The flight tools'
# tests run in a copy of what they read, and only a change in that runs them again.
#   pwsh -NoProfile -File scripts\test-script-tests-key.ps1
$ErrorActionPreference = 'Stop'
$checkout = Split-Path -Parent $PSScriptRoot
$scratch = Join-Path ([IO.Path]::GetTempPath()) ("dcsc-script-tests-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$repo = Join-Path $scratch 'repo'
$script:fail = 0; $script:pass = 0
function Check([string]$Name, [bool]$Ok, [string]$Detail) { if ($Ok) { $script:pass++ } else { $script:fail++; Write-Host "FAIL $Name$(if ($Detail) { ": $Detail" })" } }
function Write-File([string]$Relative, [string]$Text) { $path = Join-Path $repo $Relative; New-Item -ItemType Directory -Path (Split-Path -Parent $path) -Force | Out-Null; [IO.File]::WriteAllText($path, $Text) }
$saved = @{}; foreach ($name in 'DCSC_QUIET_LOCK', 'DCSC_PILOT_BUSY') { $saved[$name] = [Environment]::GetEnvironmentVariable($name) }
try {
    New-Item -ItemType Directory -Path $repo -Force | Out-Null
    $env:DCSC_QUIET_LOCK = Join-Path $scratch 'quiet.lock'; $env:DCSC_PILOT_BUSY = Join-Path $scratch 'pilot-busy.flag'  # a lane of its own
    & git init -q $repo
    & git -C $repo config core.autocrlf false
    # One file for every folder of this checkout, two levels deep.
    $folders = @(& git -C $checkout ls-files | Where-Object { $_.Contains('/') } | ForEach-Object { ($_ -split '/' | Select-Object -SkipLast 1 | Select-Object -First 2) -join '/' } | Sort-Object -Unique)
    foreach ($folder in $folders) { Write-File "$folder/one.txt" 'one' }
    . (Join-Path $PSScriptRoot 'script-tests-key.ps1')
    foreach ($one in $ScriptTestsUnread) { Write-File $(if ($one.EndsWith('/')) { "${one}one.txt" } else { $one }) 'one' }
    foreach ($name in 'test-scripts.ps1', 'script-tests-key.ps1', 'python.ps1', 'quiet-lock.ps1') { Copy-Item -LiteralPath (Join-Path $PSScriptRoot $name) -Destination (Join-Path $repo 'scripts') }
    Write-File '.gitignore' "artifacts/`n"
    # Two tests that count their runs outside the repository's files; the second fails while its switch says so.
    Write-File 'scripts/test-a.ps1' "Add-Content -LiteralPath '$scratch/a.txt' -Value 'run'; exit 0"
    Write-File 'tools/etw/test_b.py' "import os, sys`nopen(r'$scratch/b.txt', 'a').write('run\n')`nsys.exit(1 if os.path.exists(r'$scratch/fail') else 0)`n"
    $runs = { foreach ($name in 'a', 'b') { $file = "$scratch/$name.txt"; if (Test-Path -LiteralPath $file) { @(Get-Content -LiteralPath $file).Count } else { 0 } } }
    $run = { param([string[]]$More) $script:output = @(& pwsh -NoProfile -File (Join-Path $repo 'scripts/test-scripts.ps1') @More 2>&1 | ForEach-Object { "$_" }); $script:code = $LASTEXITCODE; (& $runs) -join ' ' }
    # The runner wants every test it leaves out by name to be there.
    [void](& $run @('-Cached')); $gone = "$($output -match '^FAILED: named in this script, but not there: ')" -replace '^FAILED: [^:]*: ', ''
    Check 'the runner names the tests it lists that are gone' ($code -eq 1 -and $gone)
    foreach ($name in $gone -split ', ' | Where-Object { $_ }) { if (-not [IO.File]::Exists((Join-Path $repo $name))) { Write-File $name '# passes' } }
    & git -C $repo add -A; & git -C $repo -c user.name=test -c user.email=test@localhost commit -q -m one

    # In this checkout: none of the unread files is named by a test, so an edit of them really keeps the passes.
    $here = @(Get-ScriptTestFiles $checkout @(& pwsh -NoProfile -File (Join-Path $PSScriptRoot 'test-scripts.ps1') -List))
    $counted = @($ScriptTestsUnread | Where-Object { $one = $_; @($here | Where-Object { $_ -ceq $one -or ($one.EndsWith('/') -and $_.StartsWith($one)) }).Count })
    Check 'the files said to be unread are left out here, and the others are not' (-not $counted.Count -and $here -contains 'docs/MEASUREMENTS.md' -and $here -contains 'scripts/build-release.ps1') "counted: $($counted -join ', '), $($here.Count) files"

    # ---- The runner -------------------------------------------------------------------------------------------------------
    [IO.File]::WriteAllText("$scratch/fail", '')
    Check 'first run: both tests run, one fails' ((& $run @('-Cached')) -eq '1 1' -and $code -eq 1 -and "$($output[-1])".Contains('failed: tools/etw/test_b.py')) "$($output[-1])"
    Remove-Item -LiteralPath "$scratch/fail"
    Check 'after a failure only the failed test runs again' ((& $run @('-Cached')) -eq '1 2' -and $code -eq 0) "$($output[-1])"
    Check 'all passed: nothing runs' ((& $run @('-Cached')) -eq '1 2' -and $code -eq 0 -and "$($output[-1])".Contains('passed already')) "$($output[-1])"
    Check 'without -Cached both run' ((& $run @()) -eq '2 3' -and $code -eq 0) "$($output[-1])"
    & git -C $repo -c user.name=test -c user.email=test@localhost commit -q --allow-empty -m two
    Check 'a new commit of the same files: nothing runs' ((& $run @('-Cached')) -eq '2 3')
    Write-File 'src/DcsVr.Core/KnownComponents.txt' 'new line'
    Check 'a new line in KnownComponents.txt: nothing runs' ((& $run @('-Cached')) -eq '2 3')
    Write-File 'tools/etw/one.txt' 'two'
    Check 'a changed file: both run' ((& $run @('-Cached')) -eq '3 4' -and $code -eq 0) "$($output[-1])"
    [IO.File]::WriteAllText("$scratch/fail", '')
    Check 'a failure without -Cached takes the pass away' ((& $run @()) -eq '4 5' -and $code -eq 1 -and (& $run @('-Cached')) -eq '4 6')
    Remove-Item -LiteralPath "$scratch/fail"
    Write-File 'scripts/test-a.ps1' "Add-Content -LiteralPath '$scratch/a.txt' -Value 'run'; Add-Content -LiteralPath '$repo/tools/etw/one.txt' -Value 'x'; exit 0"
    Check 'files that change during the run: no pass is recorded' ((& $run @('-Cached')) -eq '5 7' -and $code -eq 0 -and "$output".Contains('nothing is recorded') -and (& $run @('-Cached')) -eq '6 8') "$($output[-1])"
    Write-File 'scripts/test-a.ps1' "Add-Content -LiteralPath '$scratch/a.txt' -Value 'run'; 'SKIP no checkout here'; exit 0"
    Check 'a test that only skipped is no pass: it runs again, and its skip is shown again' ((& $run @('-Cached')) -eq '7 9' -and (& $run @('-Cached')) -eq '8 9' -and $code -eq 0 -and "$output".Contains('test-a.ps1: SKIP no checkout here')) "$($output[-1])"
    Write-File 'scripts/test-a.ps1' "Add-Content -LiteralPath '$scratch/a.txt' -Value 'run'; 'SKIP one check'; 'test-a: 3 passed'; exit 0"
    Check 'one that skipped a part and tested the rest is' ((& $run @('-Cached')) -eq '9 10' -and (& $run @('-Cached')) -eq '9 10' -and $code -eq 0) "$($output[-1])"
    Check '-Only takes a Windows path too' ((& $run @('-Only', 'tools\etw\*')) -eq '9 11' -and $code -eq 0) "$($output[-1])"

    # ---- The flight tools' tests -----------------------------------------------------------------------------------------
    # It passes only where the rest of the checkout is not, and says where it ran.
    Write-File 'tools/live/rig/test-c.ps1' "Add-Content -LiteralPath '$scratch/c.txt' -Value `$PSScriptRoot; `$top = Resolve-Path `"`$PSScriptRoot/../../..`"; exit `$(if ((Test-Path `"`$top/src`") -or (Test-Path `"`$top/docs`") -or -not (Test-Path `"`$top/scripts/quiet-lock.ps1`") -or -not (Test-Path `"`$top/tools/etw/one.txt`")) { 1 } else { 0 })"
    $flown = { @(Get-Content -LiteralPath "$scratch/c.txt" -ErrorAction Ignore).Count }
    [void](& $run @('-Cached'))
    Check 'a flight tool''s test runs in a copy with the tools alone, and the copy goes' ($code -eq 0 -and (& $flown) -eq 1 -and -not (Test-Path -LiteralPath (Get-Content -LiteralPath "$scratch/c.txt"))) "$($output[-1])"
    $others = & $run @('-Cached')
    Write-File 'native/dcsqvcull/one.txt' 'two'; $after = & $run @('-Cached')
    Check 'a change in the sources runs the others again, not that one' ((& $flown) -eq 1 -and $after -ne $others -and $code -eq 0) "$($output[-1])"
    Write-File 'scripts/quiet-lock.ps1' ([IO.File]::ReadAllText((Join-Path $PSScriptRoot 'quiet-lock.ps1')) + "`n"); [void](& $run @('-Cached'))
    Check 'a change in a script it starts does' ((& $flown) -eq 2 -and $code -eq 0) "$($output[-1])"
    Write-File 'tools/live/rig/one.txt' 'two'; [void](& $run @('-Cached')); [void](& $run @('-Cached'))
    Check 'and so does one in the tools, once' ((& $flown) -eq 3 -and $code -eq 0) "$($output[-1])"
    Remove-Item -LiteralPath (Join-Path $repo 'tools/live/rig/test-c.ps1'); foreach ($one in 'native/dcsqvcull', 'tools/live/rig') { Write-File "$one/one.txt" 'one' }

    # ---- The key: a change in every folder -----------------------------------------------------------------------------------
    $tests = 'scripts/test-a.ps1', 'tools/etw/test_b.py'
    $key = { Get-ScriptTestKey $repo $tests 'programs' }
    Write-File 'tools/etw/one.txt' 'one'
    $before = & $key
    Check 'the same files give the same key' ((& $key) -ceq $before)
    $missed = [Collections.Generic.List[string]]::new(); $needless = [Collections.Generic.List[string]]::new()
    foreach ($folder in $folders) {
        $file = "$folder/one.txt"; $unread = [bool]@($ScriptTestsUnread | Where-Object { $_.EndsWith('/') -and $file.StartsWith($_) }).Count
        Write-File $file 'changed'; $same = (& $key) -ceq $before; Write-File $file 'one'
        if ($same -and -not $unread) { $missed.Add($folder) } elseif (-not $same -and $unread) { $needless.Add($folder) }
    }
    Check "a change in each of the $($folders.Count) folders makes the tests run again" (-not $missed.Count) ($missed -join ', ')
    Check 'but not in the folders no script test reads' (-not $needless.Count) ($needless -join ', ')
    foreach ($one in $ScriptTestsUnread | Where-Object { -not $_.EndsWith('/') }) { Write-File $one 'changed' }
    Check 'nor in the files no script test reads' ((& $key) -ceq $before)
    Write-File 'docs/new.md' 'not committed'; Check 'a new file that git does not have yet counts' ((& $key) -cne $before)
    Remove-Item -LiteralPath (Join-Path $repo 'docs/new.md'); Check 'and it is gone with it' ((& $key) -ceq $before)
    Write-File 'artifacts/x.txt' 'x'; Check 'a file git ignores does not count' ((& $key) -ceq $before)
    Remove-Item -LiteralPath (Join-Path $repo 'tools/etw/one.txt'); Check 'a deleted file counts' ((& $key) -cne $before); Write-File 'tools/etw/one.txt' 'one'
    Write-File 'docs/two.md' "a`n"; $lf = & $key; Write-File 'docs/two.md' "a`r`n"; Check 'the bytes count, line endings too' ((& $key) -cne $lf); Remove-Item -LiteralPath (Join-Path $repo 'docs/two.md')
    Check 'another PowerShell or Python counts' ((Get-ScriptTestKey $repo $tests 'other programs') -cne $before)
    & git -C $repo tag v9.9.9; Check 'a new release tag counts' ((& $key) -cne $before); $before = & $key
    Write-File 'src/DcsVr.App/one.txt' 'changed again'; Check 'the interface does not count' ((& $key) -ceq $before)
    Write-File 'tools/etw/test_b.py' "open('src/DcsVr.App/one.txt')"; $named = & $key
    Write-File 'src/DcsVr.App/one.txt' 'and again'; Check 'it does as soon as a script test names it' ((& $key) -cne $named)
} finally {
    foreach ($name in $saved.Keys) { [Environment]::SetEnvironmentVariable($name, $saved[$name] ?? [NullString]::Value) }
    Remove-Item -LiteralPath $scratch -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host "test-script-tests-key: $($script:pass) passed, $($script:fail) failed"
exit $(if ($script:fail) { 1 } else { 0 })
