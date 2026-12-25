#Requires -Version 7
# Every check that needs no build, in one command: what the commit hook runs (-Staged, a few seconds), what runs before a
# merge, and what GitHub runs on a push or pull request. Each check is a program of its own; this only picks, runs them
# side by side and says which failed.
#   pwsh -NoProfile -File scripts\check.ps1            everything, the whole tree (about 10 s)
#   pwsh -NoProfile -File scripts\check.ps1 -Staged    only what the staged files can break (the pre-commit hook)
#   pwsh -NoProfile -File scripts\check.ps1 -Tests     also the script tests, about a minute (before a merge)
#   -Only <wildcard>   the checks of that name
# Exit 0 = all passed; 1 = one failed (its output is printed). To add a check: one line in $checks.
param([switch]$Staged, [switch]$Tests, [string]$Only = '*')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'python.ps1')
$python = @(Get-PythonCommand) + '-I'
$engine = '^(native|patches|src/DcsVr\.Core|scripts)/'
# name, the paths that can break it (-Staged), the command from the root. {personal}: the staged files, or all of them.
$checks = @(
    @{ Name = 'personal data'; When = '.'; Run = @('scripts/check-personal-data.ps1') + $(if (-not $Staged) { '-All' }) }
    @{ Name = 'text'; When = '\.(md|json|py|ps1|js)$'; Run = @('tools/check_text.py') + $(if ($Staged) { '--staged' }) }
    @{ Name = 'ratchet'; When = '\.(h|hpp|inc|cpp|c|cs|js|css|py|ps1|rs|hlsl|patch)$|^docs/LEVERS\.md$|^tools/ratchet\.txt$'; Run = @('tools/ratchet.py') }
    @{ Name = 'levers'; When = "$engine|^docs/(LEVERS|MEASUREMENTS|PARKED)\.md$"; Run = @('tools/check_levers_doc.py', '--only', $(if ($Staged) { 'keys,links,E16' } else { 'keys,links,E2,E4,E5,E9,E11,E12,E13,E16' })) }
    @{ Name = 'written keys'; When = $engine; Run = @('scripts/check-written-keys.ps1') }
    @{ Name = 'perception keys'; When = $engine; Run = @('scripts/check-perception-only-keys.ps1') }
    @{ Name = 'contracts'; When = $engine; Run = @('scripts/check-contracts.ps1', '-Only', 'native/') }
    if ($Tests) { @{ Name = 'script tests'; When = '.'; Run = @('scripts/test-scripts.ps1') } }
) | Where-Object { $_.Name -like $Only }
if ($Staged) {
    $files = @(& git -C $root diff --cached --name-only --no-renames)
    $checks = @($checks | Where-Object { $when = $_.When; @($files | Where-Object { $_ -match $when }).Count })
    if (-not $files.Count) { Write-Host 'check: nothing staged'; exit 0 }
}
if (-not @($checks).Count) { Write-Host "check: no check matches '$Only'"; exit 1 }
$results = @($checks | ForEach-Object -ThrottleLimit 8 -Parallel {
    $clock = [Diagnostics.Stopwatch]::StartNew(); $run = $_.Run
    $command = if ($run[0] -like '*.py') { $using:python } else { @('pwsh', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File') }
    Set-Location -LiteralPath $using:root
    $output = @(& $command[0] @($command | Select-Object -Skip 1) @run 2>&1 | ForEach-Object { "$_" })
    [pscustomobject]@{ Name = $_.Name; Exit = $LASTEXITCODE; Seconds = $clock.Elapsed.TotalSeconds; Output = $output; Command = $run -join ' ' }
})
foreach ($r in $results | Sort-Object Name) { if (-not $Staged -or $r.Exit) { Write-Host ('{0} {1} ({2:0.0} s)' -f $(if ($r.Exit) { 'FAILED' } else { 'ok    ' }), $r.Name, $r.Seconds) } }
$failed = @($results | Where-Object { $_.Exit })
foreach ($r in $failed) { Write-Host "==== $($r.Name): $($r.Command)"; @($r.Output | Where-Object { $_ -match 'FAIL|WORSE|PROBLEM|MISSING|\[' }; if (-not @($r.Output -match 'FAIL|WORSE|PROBLEM|MISSING|\[').Count) { $r.Output | Select-Object -Last 15 }) | Select-Object -First 40 | ForEach-Object { Write-Host "  $_" } }
if ($failed.Count) { exit 1 }
if ($Staged) { Write-Host "check: $($results.Count) passed" }
exit 0
