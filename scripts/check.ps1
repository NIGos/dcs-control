#Requires -Version 7
# Every check that needs no build, in one command: what the commit hook runs (-Staged, 2 to 4 seconds), what runs before a
# merge, in the release preflight and on GitHub. Each check is a program of its own; this only picks them, runs them side by
# side and says which failed and how to go on.
#   pwsh -NoProfile -File scripts\check.ps1            everything, the whole tree (about 6 s)
#   pwsh -NoProfile -File scripts\check.ps1 -Staged    only what the staged files can break (the pre-commit hook)
#   -Build             also the app and its tests compiled with the style rules of .editorconfig (under a minute)
#   -Tests             also the script tests (about 6 minutes; the ones of one tool: scripts\test-scripts.ps1 -Only <path>)
#   -Only <wildcard>   the checks of that name
# Exit 0 = all passed; 1 = one failed. A new check is one line in $checks: a check that never found anything, or that
# nobody can act on, is one to take out again.
param([switch]$Staged, [switch]$Build, [switch]$Tests, [string]$Only = '*')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'python.ps1')
$python = @(Get-PythonCommand) + '-I'
$sdk = Join-Path $root '.tools/dotnet/dotnet.exe'
$dotnet = if (Test-Path -LiteralPath $sdk) { $sdk } else { 'dotnet' }
$env:NO_COLOR = '1'  # the output of the checks is read and printed again here
$engine = '^(native|patches|src/DcsVr\.Core|scripts)/'
$docsHelp = 'Give the new key its row in docs/LEVERS.md, or mend the line it names (tools/check_levers_doc.py explains each check at its top).'
$keysHelp = 'A key the app writes and nothing reads does nothing for the pilot: take it out, or mend its name. A key only the module reads is a line in scripts/module-only-keys.txt.'
$trackingDocs = '^docs/(LEVERS|MEASUREMENTS|PARKED)\.md$'
$files = @(); if ($Staged) { $files = @(& git -C $root diff --cached --name-only --no-renames); if (-not $files.Count) { Write-Host 'check: nothing staged'; exit 0 } }
# Name; When: the paths that can break it (-Staged; NotRemoved: not by going away); Run: the program, from the root; Next: how to go on when it fails.
$checks = @(
    @{ Name = 'personal data'; When = '.'; Run = @('scripts/check-personal-data.ps1') + $(if (-not $Staged) { '-All' })
       Next = 'Take it out of the file: git history is public and stays.' }
    @{ Name = 'text'; When = '.'; Run = @('tools/check_text.py') + $(if ($Staged) { '--staged' })
       Next = 'Mend the line it names. A page or file that moved: git grep its name.' }
    @{ Name = 'ratchet'; When = '\.(h|hpp|inc|cpp|c|cs|js|css|py|ps1|rs|hlsl)$|^docs/LEVERS\.md$'; Run = @('tools/ratchet.py') + $(if ($Staged) { '--staged' })
       Next = 'Do what the line under it says, or allow it with your reason: a good one is enough.' }
    # Staged code can only lose a key's row; the rules of the tracking pages are for a commit that changes one of them.
    @{ Name = 'levers'; When = "$engine|$trackingDocs"; Run = @('tools/check_levers_doc.py') + $(if ($Staged -and -not @($files -match $trackingDocs).Count) { '--only', 'keys,links' })
       Next = $docsHelp }
    @{ Name = 'written keys'; When = $engine; Run = @('scripts/check-written-keys.ps1'); Next = $keysHelp }
    @{ Name = 'perception keys'; When = $engine; Run = @('scripts/check-perception-only-keys.ps1')
       Next = 'Copy the key in PerceptionOnlyConfig (native/dcsqvcull/src/main/config.inc), or it does nothing with Engine Optimizations off.' }
    @{ Name = 'contracts'; When = $engine; Run = @('scripts/check-contracts.ps1', '-Only', 'native/')
       Next = 'Change every copy of the header alike, then scripts/check-contracts.ps1 -Update.' }
    # Comes with the layers as whole files (native/<layer>/source); until then there are patch folders, and no such script.
    if (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'test-no-patch-folders.ps1')) {
        @{ Name = 'patch folders'; When = '^patches/'; NotRemoved = $true; Run = @('scripts/test-no-patch-folders.ps1'); Next = 'docs/DEVELOPING.md, "The three patched layers".' }
    }
    if ($Build) {
        @{ Name = 'app build'; When = '.'; Run = @($dotnet, 'build', 'DcsControl.slnx', '-c', 'Release', '-v', 'q', '-nologo', '-p:EnforceCodeStyleInBuild=true')
           Next = 'Mend it; silence one only with the reason beside it.' }
    }
    if ($Tests) { @{ Name = 'script tests'; When = '.'; Run = @('scripts/test-scripts.ps1'); Next = 'Run the one test alone: scripts/test-scripts.ps1 -Only <path>.' } }
) | Where-Object { $_.Name -like $Only }
if ($Staged) {
    $left = @(& git -C $root diff --cached --name-only --no-renames --diff-filter=d)
    $checks = @($checks | Where-Object { $check = $_; @($(if ($check.NotRemoved) { $left } else { $files }) | Where-Object { $_ -match $check.When }).Count })
}
if (-not @($checks).Count) { Write-Host "check: no check matches '$Only'"; exit 1 }

$results = @($checks | ForEach-Object -ThrottleLimit 8 -Parallel {
    $clock = [Diagnostics.Stopwatch]::StartNew(); $check = $_
    $command = @(switch -Wildcard ($check.Run[0]) {
        '*.py' { $using:python }
        '*.ps1' { 'pwsh', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File' }
    }) + $check.Run
    Set-Location -LiteralPath $using:root
    $global:LASTEXITCODE = 1  # a program that cannot start has failed
    $output = @(try { & $command[0] @($command | Select-Object -Skip 1) 2>&1 | ForEach-Object { "$_" } } catch { "$_" })
    [pscustomobject]@{ Name = $check.Name; Next = $check.Next; Exit = $LASTEXITCODE; Seconds = $clock.Elapsed.TotalSeconds; Output = $output; Command = $check.Run -join ' ' }
})
$failed = @($results | Where-Object Exit -NE 0)
if (-not $Staged) {
    foreach ($r in $results) { Write-Host ('{0} {1} ({2:0.0} s)' -f $(if ($r.Exit) { 'FAILED' } else { 'ok    ' }), $r.Name, $r.Seconds) }
}
foreach ($r in $failed) {
    Write-Host "==== $($r.Name): $($r.Command)"
    $lines = @($r.Output | Where-Object { $_ -notmatch '^\s*(\S+\s+)?(ok|WARN)\b|^\s*\.\.\. \d+ more' })
    if ($lines.Count -gt 40) { $lines = @($lines | Where-Object { $_ -match 'FAIL|PROBLEM|WORSE|error' }) + @($lines | Select-Object -Last 10) }
    $lines | Select-Object -First 40 | ForEach-Object { Write-Host "  $_" }
    if ($lines.Count -gt 40) { Write-Host "  ... $($lines.Count - 40) more lines: run it alone" }
    Write-Host "  -> $($r.Next)"
}
if ($failed.Count) { exit 1 }
if ($Staged) { Write-Host "check: $($results.Count) passed" }
exit 0
