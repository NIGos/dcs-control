#Requires -Version 7
# Runs every script test of the repository that no build runs, each in its own pwsh / Python process, a few at a time:
# every test-* / test_* file (.ps1, .py) git knows, wherever it lies, except those in $excluded, each with its reason. So
# a new test is run from the day it is added. A signed build and the preflight by hand run them with -Cached; a build
# without -Sign never does.
# No DCS, no GPU. It takes a shared hold of the quiet lane (scripts/quiet-lock.ps1): it waits while a flight or a timing
# run holds the machine.
#   pwsh -NoProfile -File scripts\test-scripts.ps1 [-Cached] [-Only <wildcard>] [-List]
# -Cached: a test that passed with every file it may read as it is now is left out (scripts/script-tests-key.ps1 says
# which files). The pass of each test is recorded, so after one failure the others do not run again. A test that printed
# nothing but SKIP lines tested nothing: it is not recorded, and says so again the next time.
# -Only: the test's path as git names it, with / or \.
# -List: only the names of the tests it runs.
# Exit 0 when every test passed, 1 when one failed (its output is printed).
param([switch]$Cached, [string]$Only, [switch]$List)
$ErrorActionPreference = 'Stop'
$Only = $Only.Replace('\', '/')
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'python.ps1')
. (Join-Path $PSScriptRoot 'quiet-lock.ps1')
. (Join-Path $PSScriptRoot 'script-tests-key.ps1')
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
    'tools/runtime-probe/test-edge-probe.ps1' = 'needs the probe built (a compiler, the OFXR checkout''s OpenXR headers): by hand after a change to it'
    'tools/live/rig/test-background.ps1' = 'mutes a program in Windows'' sound mixer and opens a second desktop: by hand'
    'tools/live/rig/flights/test-night-1215.ps1' = 'plays whole nights in real time, a quarter of an hour: by hand after a change to its script'
    'tools/live/rig/flights/archive/test_preflight_cum2.ps1' = 'archived with its flight'
}
foreach ($name in 'readout_block3', 'readout_block4', 'readout_block5', 'readout_factorial', 'stacks_xb') { $excluded["tools/live/readers/test_$name.py"] = $moved }
foreach ($name in 'test-d3d12core', 'flights/test-emptyitems', 'flights/test-emptyskip', 'flights/test-scope', 'flights/test-smoke', 'flights/test-watchdog-action') { $excluded["tools/live/rig/$name.ps1"] = $live }
function Test-OnlySkipped([string[]]$Output) { $lines = @($Output | Where-Object { "$_".Trim() }); $lines.Count -and -not @($lines | Where-Object { $_ -cnotmatch '^\s*SKIP\b' }).Count }
$arguments = @{
    'tools/live/rig/flights/test-clickfly-passthrough.ps1' = @('-GoFgdiag', (Join-Path $root 'tools/live/rig/go-fgdiag.ps1'))
    'tools/symbols/test_symbols.py' = @('--no-dcs')
}
$tests = @(& git -C $root ls-files --cached --others --exclude-standard | Where-Object { $_ -match '(^|/)test[-_][^/]*\.(py|ps1)$' -and (Test-Path -LiteralPath (Join-Path $root $_)) } | Sort-Object -Unique)
if (-not $tests.Count) { Write-Host 'FAILED: git names no test here'; exit 1 }
$gone = @(@($excluded.Keys) + @($arguments.Keys) | Where-Object { $_ -notin $tests })
if ($gone.Count) { Write-Host "FAILED: named in this script, but not there: $($gone -join ', ')"; exit 1 }
$all = @($tests | Where-Object { -not $excluded.Contains($_) })
if ($List) { $all; exit 0 }
foreach ($name in $excluded.Keys) { Write-Host "not run: $name ($($excluded[$name]))" }
$tests = @($tests | Where-Object { -not $excluded.Contains($_) -and (-not $Only -or $_ -like $Only) })
if (-not $tests.Count) { Write-Host "FAILED: no test matches '$Only'"; exit 1 }

$python = @(Get-PythonCommand)
$programs = "PowerShell $($PSVersionTable.PSVersion), $(& $python[0] @($python | Select-Object -Skip 1) --version)"
$record = Join-Path $root 'artifacts/script-tests-passed.json'
$key = Get-ScriptTestKey $root $all $programs  # before the run: an edit made during it records nothing
$passed = Read-ScriptTestPasses $record $key
$known = @(if ($Cached) { $tests | Where-Object { $passed.ContainsKey($_) } })
if ($known.Count -eq $tests.Count) { Write-Host "script tests: all $($tests.Count) passed already with these files ($("$(@($known | ForEach-Object { $passed[$_] } | Sort-Object)[-1])"))"; exit 0 }
if ($known.Count) { Write-Host "passed already with these files: $($known.Count) of $($tests.Count)"; $tests = @($tests | Where-Object { $_ -notin $known }) }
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
if ((Get-ScriptTestKey $root $all $programs) -ceq $key) {
    foreach ($one in $results) { if ($one.Exit -eq 0 -and -not (Test-OnlySkipped $one.Output)) { $passed[$one.Name] = Get-Date -Format 'yyyy-MM-dd HH:mm' } else { $passed.Remove($one.Name) } }
    Save-ScriptTestPasses $record $key $passed
} else { Write-Host 'Files changed while the tests ran: nothing is recorded.' }
Write-Host ("script tests: {0} of {1} passed{2}, {3} not run{4}" -f ($results.Count - $failed.Count), $tests.Count, $(if ($known.Count) { " ($($known.Count) more had passed already)" }), $excluded.Count, $(if (-not $ok) { "; failed: $($failed.Name -join ', ')" }))
exit $(if ($ok) { 0 } else { 1 })
