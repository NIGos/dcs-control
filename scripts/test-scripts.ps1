#Requires -Version 7
# Runs every script test of the repository that no build runs, each in its own pwsh / Python process, a few at a time:
# every test-* / test_* file (.ps1, .py) git knows, wherever it lies, except those in $excluded, each with its reason. So
# a new test is run from the day it is added. A signed build runs them once per commit (the preflight); a build without
# -Sign never does.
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
# Not run here. The ones that cannot pass in a clean checkout today are each one to repair, then delete here.
$moved = 'reads its flight specs next to the readers; git has them under tools/live/rig/blocks, or not at all'
$live = 'needs the live folder with its templates or rounds (artifacts, outside git)'
$excluded = [ordered]@{
    'scripts/test-cache.ps1' = 'a library, no test'
    'scripts/test-scripts.ps1' = 'this script'
    'scripts/test-release.ps1' = 'the release test, a step of its own'
    'scripts/test-combined-gpu.ps1' = 'uses the GPU'
    'scripts/test-loader.ps1' = 'builds and runs the native loader tests'
    'scripts/test-helmet-view.ps1' = 'needs the OFXR checkout (its OpenXR headers), a compiler and pictures of a flight'
    'native/dcsqvcull/tools/test_patch_check.py' = 'needs one of DCS''s DLLs'
    'tools/rig/test_runner_vram.ps1' = 'tests a runner kept outside git (artifacts\motion-study)'
    'tools/fgpace/test_callreplay_min_frames.py' = 'needs callreplay.exe built against the OFXR fork (argument 1)'
    'tools/fgpace/test_callreplay_own_wait.py' = 'needs callreplay.exe built against the OFXR fork (argument 1)'
    'tools/vram/test_vramhog.ps1' = 'needs vramhog.exe and the GPU'
    'tools/live/rig/test-background.ps1' = 'mutes a program in Windows'' sound mixer and opens a second desktop: by hand'
    'tools/live/rig/flights/test-night-1215.ps1' = 'plays whole nights in real time, a quarter of an hour: by hand after a change to its script'
    'tools/live/rig/flights/test-night-1221.ps1' = 'its queue needs the night-lib.ps1 the rig flies with; git''s is older: tools\live\sync-from-artifacts.ps1 brings it, then delete this line'
    'tools/live/rig/flights/archive/test_preflight_cum2.ps1' = 'archived with its flight'
}
foreach ($name in 'a2v2', 'gen_cheekyini', 'readout_block3', 'readout_block4', 'readout_block5', 'readout_factorial', 'readout_water', 'stacks_xb') { $excluded["tools/live/readers/test_$name.py"] = $moved }
foreach ($name in 'test-d3d12core', 'flights/test-emptyitems', 'flights/test-emptyskip', 'flights/test-scope', 'flights/test-smoke', 'flights/test-watchdog-action') { $excluded["tools/live/rig/$name.ps1"] = $live }
$arguments = @{
    'tools/live/rig/flights/test-clickfly-passthrough.ps1' = @('-GoFgdiag', (Join-Path $root 'tools/live/rig/go-fgdiag.ps1'))
    'tools/symbols/test_symbols.py' = @('--no-dcs')
}
$tests = @(& git -C $root ls-files --cached --others --exclude-standard | Where-Object { $_ -match '(^|/)test[-_][^/]*\.(py|ps1)$' -and (Test-Path -LiteralPath (Join-Path $root $_)) } | Sort-Object -Unique)
if (-not $tests.Count) { Write-Host 'FAILED: git names no test here'; exit 1 }
foreach ($name in @($excluded.Keys) + @($arguments.Keys)) { if ($name -notin $tests) { Write-Host "FAILED: $name is named in this script, but is not there"; exit 1 } }
foreach ($name in $excluded.Keys) { Write-Host "not run: $name ($($excluded[$name]))" }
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
    $more = ($using:arguments)[$test]; if ($more) { $command += $more }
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
