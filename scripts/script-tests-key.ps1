# What the script tests are remembered by (scripts/test-scripts.ps1 -Cached; tested by scripts/test-script-tests-key.ps1).
# They read scripts, tools, docs and sources of any folder, and nobody keeps a list of what each one reads. So the key is
# the content of every file git knows here, new ones that are not committed included, less the few below; with the
# release tags (the fixtures are checked against them) and the versions of PowerShell and Python.
# The flight tools' tests are remembered apart, by the files of the copy they run in (New-FlightToolCheckout).
# Not in it, as before: files outside git a test uses when they are there (recorded flights under artifacts\).

# Files no script test reads, so an edit of them keeps the passes: the texts and the list a release changes last, the
# interface and the app's own tests. A path ending in / is a folder. One that a script test names counts all the same
# (Get-ScriptTestFiles). Before you add one: run the tests in a copy of the checkout without it.
# $ScriptTestsOwnCopy: tests that name one, but of a small checkout they make themselves.
$ScriptTestsUnread = @('src/DcsVr.Core/KnownComponents.txt', 'docs/RELEASE_NOTES.md', 'docs/USER_GUIDE.md', 'docs/screenshots/', 'src/DcsVr.App/', 'tests/DcsVr.Tests/')
$ScriptTestsOwnCopy = @('scripts/test-known-components.ps1', 'scripts/test-release-command.ps1', 'scripts/test-script-tests-key.ps1')

# The tests of the flight tools, and what they get to see: tools\ and the scripts they start. A test that needs more of the
# checkout is named in $FlightToolTestsWide and runs in the checkout itself, with the others.
$FlightToolScripts = @('scripts/check-personal-data.ps1', 'scripts/personal-data-allow.txt', 'scripts/personal-data-patterns.ps1', 'scripts/quiet-lock.ps1')
$FlightToolTestsWide = @('tools/live/readers/test_readout_verify2933.py', 'tools/live/rig/flights/test-night-1221.ps1')  # both look things up in the engine's sources
function Test-FlightToolTest([string]$Test) { $Test.StartsWith('tools/live/', [StringComparison]::Ordinal) -and $Test -notin $FlightToolTestsWide }
# A checkout of its own in TEMP with those files as they lie here.
function New-FlightToolCheckout([string]$Root, [string[]]$Tests) {
    $copy = Join-Path ([IO.Path]::GetTempPath()) "dcsc-flight-tools-$([Guid]::NewGuid().ToString('N').Substring(0, 8))"
    foreach ($file in Get-ScriptTestFiles $Root $Tests -FlightTools) {
        $target = Join-Path $copy $file; [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target)); [IO.File]::Copy((Join-Path $Root $file), $target)
    }
    & git init -q $copy; & git -C $copy config core.autocrlf false; & git -C $copy add -A
    & git -C $copy -c user.name=test -c user.email=test@localhost -c commit.gpgsign=false commit -q -m copy
    if ($LASTEXITCODE -ne 0) { throw 'The copy for the flight tools'' tests was not made.' }
    $copy
}

# The files that count, relative to $Root.
function Get-ScriptTestFiles([string]$Root, [string[]]$Tests, [switch]$FlightTools) {
    $text = -join @(foreach ($test in $Tests | Where-Object { $_ -notin $ScriptTestsOwnCopy }) { [IO.File]::ReadAllText((Join-Path $Root $test)) })
    $unread = @($ScriptTestsUnread | Where-Object { $text -notmatch ([regex]::Escape($_.TrimEnd('/')) -replace '/', '[\\/]+') })
    $files = @(& git -C $Root -c core.quotepath=off ls-files --cached --others --exclude-standard)
    if ($LASTEXITCODE -ne 0) { throw 'git ls-files failed: what the script tests read is not known.' }
    foreach ($file in $files | Sort-Object -Unique) {
        if (-not [IO.File]::Exists((Join-Path $Root $file))) { continue }  # deleted here
        if ($FlightTools -and -not $file.StartsWith('tools/', [StringComparison]::Ordinal) -and $file -notin $FlightToolScripts) { continue }
        $left = $false; foreach ($one in $unread) { if ($file -ceq $one -or ($one.EndsWith('/') -and $file.StartsWith($one, [StringComparison]::Ordinal))) { $left = $true; break } }
        if (-not $left) { $file }
    }
}
# The key: the bytes as they lie here, which is what a test reads (another line ending is another key).
function Get-ScriptTestKey([string]$Root, [string[]]$Tests, [string]$Programs, [switch]$FlightTools) {
    $files = @(Get-ScriptTestFiles $Root $Tests -FlightTools:$FlightTools)
    $hashes = @($files | & git -C $Root hash-object --no-filters --stdin-paths)
    if ($LASTEXITCODE -ne 0 -or $hashes.Count -ne $files.Count) { throw 'git hash-object failed: what the script tests read could not be hashed.' }
    $lines = [Collections.Generic.List[string]]::new()
    for ($i = 0; $i -lt $files.Count; $i++) { $lines.Add("$($hashes[$i]) $($files[$i])") }
    if (-not $FlightTools) { foreach ($tag in & git -C $Root tag --list 'v*' --format '%(objectname) %(refname)') { $lines.Add($tag) } }
    $lines.Add($Programs)
    [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes($lines -join "`n"))).ToLowerInvariant()
}
# The tests that passed under this key, as a table name -> when; empty when the record is of another one.
function Read-ScriptTestPasses([string]$Record, [string]$Key) {
    if (Test-Path -LiteralPath $Record) {
        try { $saved = Get-Content -LiteralPath $Record -Raw | ConvertFrom-Json -AsHashtable } catch { $saved = $null }
        if ($saved -and $saved.key -ceq $Key -and $saved.passed) { return $saved.passed }
    }
    @{}
}
function Save-ScriptTestPasses([string]$Record, [string]$Key, [hashtable]$Passed) {
    New-Item -ItemType Directory -Path (Split-Path -Parent $Record) -Force | Out-Null
    [ordered]@{ key = $Key; passed = $Passed } | ConvertTo-Json | Set-Content -LiteralPath "$Record.new" -Encoding utf8
    Move-Item -LiteralPath "$Record.new" -Destination $Record -Force  # in one move: never half a record
}
