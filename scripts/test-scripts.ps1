#Requires -Version 7
# Runs every script test of the repository that no build runs, each in its own pwsh / Python process, a few at a time:
#   - scripts: test-check-written-keys, test-check-personal-data, test-quiet-lock, test-release-gates, test-keep-failed-tests, test-adapter-patch
#     (needs the pinned external\cheeky checkout and says so when it is not here);
#   - the tools: tools\release-matrix\tests, tools\live\readers, tools\rig, tools\abtest and tools\fgpace, every
#     test_* / test-* file there. A folder that yields none fails the run; a test that cannot run offline is in $excluded
#     with its reason.
# No DCS, no GPU. It takes a shared hold of the quiet lane (scripts/quiet-lock.ps1): it waits while a flight or a timing
# run holds the machine.
#   pwsh -NoProfile -File scripts\test-scripts.ps1 [-Cached] [-Only <wildcard>]
# -Cached: nothing runs when all of them passed at this commit and the tree is clean (release-preflight.ps1 calls it so).
# Exit 0 when every test passed, 1 when one failed (its output is printed).
param([switch]$Cached, [string]$Only)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'python.ps1')
. (Join-Path $PSScriptRoot 'quiet-lock.ps1')
# Tests that cannot pass in a clean checkout today. Each line is one to repair, then delete here.
$moved = 'reads its flight specs next to the readers; git has them under tools/live/rig/blocks, or not at all'
$excluded = [ordered]@{
    'tools/rig/test_runner_vram.ps1' = 'tests a runner kept outside git (artifacts\motion-study)'
    'tools/fgpace/test_callreplay_min_frames.py' = 'needs callreplay.exe built against the OFXR fork (argument 1)'
    'tools/fgpace/test_callreplay_own_wait.py' = 'needs callreplay.exe built against the OFXR fork (argument 1)'
    'tools/live/readers/test_readout_logcheck.py' = 'specs/prep-q34-census.json calls itself prep_q34_census (1 of its 27 tests fails)'
}
foreach ($name in 'a2v2', 'gen_cheekyini', 'readout_block3', 'readout_block4', 'readout_block5', 'readout_factorial', 'readout_water', 'stacks_xb') { $excluded["tools/live/readers/test_$name.py"] = $moved }
$folders = @('tools/release-matrix/tests', 'tools/live/readers', 'tools/rig', 'tools/abtest', 'tools/fgpace')
$tests = @('test-check-written-keys.ps1', 'test-check-personal-data.ps1', 'test-quiet-lock.ps1', 'test-release-gates.ps1', 'test-keep-failed-tests.ps1', 'test-adapter-patch.py' | ForEach-Object { "scripts/$_" })
foreach ($folder in $folders) {
    $here = @(Get-ChildItem -LiteralPath (Join-Path $root $folder) -File | Where-Object { $_.Name -match '^test[-_].*\.(py|ps1)$' } | ForEach-Object { "$folder/$($_.Name)" } | Sort-Object)
    if (-not $here.Count) { Write-Host "FAILED: no test found in $folder"; exit 1 }
    $tests += $here
}
foreach ($name in $excluded.Keys) {
    if ($name -notin $tests) { Write-Host "FAILED: `$excluded names $name, which is not there"; exit 1 }
    Write-Host "not run: $name ($($excluded[$name]))"
}
$tests = @($tests | Where-Object { -not $excluded.Contains($_) -and (-not $Only -or $_ -like $Only) })
if (-not $tests.Count) { Write-Host "FAILED: no test matches '$Only'"; exit 1 }

$record = Join-Path $root 'artifacts/script-tests-passed.txt'
function Get-CleanCommit { if (@(& git -C $root status --porcelain).Count) { '' } else { "$(& git -C $root rev-parse HEAD 2>$null)".Trim() } }
$commit = Get-CleanCommit
if ($Cached -and $commit -and -not $Only -and (Test-Path -LiteralPath $record) -and (Get-Content -LiteralPath $record -Raw).Trim() -eq $commit) {
    Write-Host "script tests: all passed at this commit already ($($commit.Substring(0, 8)))"; exit 0
}
$python = @(Get-PythonCommand)
$held = Enter-QuietShared 'script tests'
[Diagnostics.Process]::GetCurrentProcess().PriorityClass = 'BelowNormal'  # the tests' processes inherit it
# test-quiet-lock.ps1 starts processes and times their turns: alone first, the rest side by side.
$alone = @($tests | Where-Object { $_ -eq 'scripts/test-quiet-lock.ps1' }); $together = @($tests | Where-Object { $_ -notin $alone })
$jobs = [Math]::Max(2, [Math]::Min(6, [Environment]::ProcessorCount / 4))
try { $results = @(foreach ($group in @{ Tests = $alone; Jobs = 1 }, @{ Tests = $together; Jobs = $jobs }) { $group.Tests | ForEach-Object -ThrottleLimit $group.Jobs -Parallel {
    $test = $_; $path = Join-Path $using:root $test; $clock = [Diagnostics.Stopwatch]::StartNew()
    $command = if ($test -like '*.py') { @($using:python) + @('-I', $path) } else { @('pwsh', '-NoProfile', '-File', $path) }
    # A reader test that runs this repository's other tools is told which checkout (its default is a fixed folder).
    if ((Get-Content -LiteralPath $path -Raw).Contains("'--repo'")) { $command += @('--repo', $using:root) }
    $output = @(& $command[0] @($command | Select-Object -Skip 1) 2>&1 | ForEach-Object { "$_" })
    $result = [pscustomobject]@{ Name = $test; Exit = $LASTEXITCODE; Seconds = $clock.Elapsed.TotalSeconds; Output = $output }
    Write-Host ('{0} {1} ({2:0.0} s)' -f $(if ($result.Exit -eq 0) { 'ok    ' } else { 'FAILED' }), $test, $result.Seconds)
    $result
} }) } finally { if ($held) { [void](Exit-QuietShared) } }
$failed = @($results | Where-Object { $_.Exit -ne 0 })
foreach ($one in $failed) { Write-Host "==== $($one.Name) (exit $($one.Exit))"; @($one.Output | Where-Object { $_ -cmatch '\bFAIL' }) + @($one.Output | Select-Object -Last 25) | ForEach-Object { Write-Host "  $_" } }
$skips = @($results | ForEach-Object { $name = $_.Name; $_.Output | Where-Object { $_ -cmatch '^\s*SKIP\b' } | ForEach-Object { "$name`: $($_.Trim())" } })
if ($skips.Count) { Write-Host "skipped checks:`n  $($skips -join "`n  ")" }
$ok = -not $failed.Count -and $results.Count -eq $tests.Count
Write-Host ("script tests: {0} of {1} passed, {2} not run{3}" -f ($results.Count - $failed.Count), $tests.Count, $excluded.Count, $(if (-not $ok) { "; failed: $($failed.Name -join ', ')" }))
if (-not $ok) { exit 1 }
if ($commit -and -not $Only -and $commit -eq (Get-CleanCommit)) {
    New-Item -ItemType Directory -Path (Split-Path -Parent $record) -Force | Out-Null
    Set-Content -LiteralPath $record -Value $commit -Encoding ascii
}
exit 0
