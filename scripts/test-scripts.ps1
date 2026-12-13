#Requires -Version 7
# Runs the script tests that have no other home, one after another, each in its own pwsh / Python process:
#   test-check-written-keys.ps1, test-check-personal-data.ps1, test-quiet-lock.ps1, test-release-gates.ps1 and test-adapter-patch.py (through
#   python.ps1, so the Python launcher is found as everywhere else). No build, no GPU; test-adapter-patch.py needs the
#   pinned external\cheeky checkout and stops with its own message when that is not here.
#   pwsh -NoProfile -File scripts\test-scripts.ps1
# Exit 0 when every test passed, 1 when one failed (the names are listed at the end).
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'python.ps1')
$tests = @(
    @{ Name = 'test-check-written-keys.ps1'; Python = $false },
    @{ Name = 'test-check-personal-data.ps1'; Python = $false },
    @{ Name = 'test-quiet-lock.ps1'; Python = $false },
    @{ Name = 'test-release-gates.ps1'; Python = $false },
    @{ Name = 'test-adapter-patch.py'; Python = $true }
)
$failed = @()
foreach ($test in $tests) {
    $path = Join-Path $PSScriptRoot $test.Name
    Write-Host "==== $($test.Name)"
    if ($test.Python) { Invoke-Python $path } else { & pwsh -NoProfile -File $path }
    $code = $LASTEXITCODE
    if ($code -ne 0) { $failed += $test.Name; Write-Host "FAILED $($test.Name) (exit $code)" } else { Write-Host "ok $($test.Name)" }
}
Write-Host ("script tests: {0} of {1} passed" -f ($tests.Count - $failed.Count), $tests.Count)
if ($failed.Count) { Write-Host ("failed: " + ($failed -join ', ')); exit 1 }
exit 0
