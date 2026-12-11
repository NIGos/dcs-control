#Requires -Version 7
# Cheeky A1 (DcsTransportWorker) hardware gate: MUST PASS on the real GPU before any flight with DcsTransportWorker=1.
#
# Review 2026-12-07 (M2): on WARP a blocking D3D11 Map deadlocks against the worker's D3D12 command-allocator Reset,
# so the WARP fixtures poll instead of mapping. DCS's D3D11 progress now depends on a CPU thread (the worker submits
# "done"), so if the NVIDIA driver shares a lock between D3D11 and D3D12 the same way, any blocking D3D11 call on DCS's
# render thread (Map READ, GetData with flush, Present throttling, OFXR's bridge waits) could deadlock. This gate runs
# the transport-worker fixtures on the GPU (DCSC_TEST_HARDWARE=1) with blocking maps (DCSC_TEST_BLOCKING_MAP=1): the
# byte-exactness and 600-frame stress run three times, the no-Flush queue-failure runs (H1) and the inline one with DCS's ready 2.5 s late (review 3), the first-frame SR failure
# (H2), the DLSS 5 failures (L1/L2, also at a colour subrect offset: GPU arithmetic), the NGX shutdowns (M1) and the
# device removals, and the warm-start gate's own fixture (start-up stall 2026-12-11). Any failure or any run that does
# not end within its bound (a hang) fails the gate.
#
# It uses the GPU: it refuses to start while DCS runs, while artifacts\.lane\pilot-busy.flag exists, or while another
# agent holds artifacts\.lane\quiet.lock; it takes the quiet lock itself and always releases it. Low priority.
# Usage: pwsh -File scripts\cheeky-a1-gpu-gate.ps1 [-Bin <Cheeky bin\Release>]
# Exit code: 0 pass, 1 fail (count printed), 2 not run (busy).
param([string]$Bin = (Join-Path $PSScriptRoot '..\artifacts\native\cheeky\bin\Release'), [int]$TimeoutSec = 180)
$ErrorActionPreference = 'Stop'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
# The shared lane folder is in the main checkout (also when this runs from a worktree).
$common = git -C $PSScriptRoot rev-parse --path-format=absolute --git-common-dir
$lane = Join-Path (Split-Path $common) 'artifacts\.lane'
if (Get-Process DCS -ErrorAction SilentlyContinue) { 'NOT RUN: DCS is running (the gate uses the GPU).'; exit 2 }
if (Test-Path (Join-Path $lane 'pilot-busy.flag')) { 'NOT RUN: pilot-busy.flag exists (the gate uses the GPU); run it once the pilot is done.'; exit 2 }
. (Join-Path $PSScriptRoot 'quiet-lock.ps1')
$lock = Join-Path $lane 'quiet.lock'
if (Test-QuietLockForeign $null $lock) { "NOT RUN: quiet.lock held: $(Get-Content $lock -Raw)"; exit 2 }
$exe = Join-Path (Resolve-Path $Bin) 'CheekyRuntimeHostTests.exe'
if (-not (Test-Path $exe)) { throw "Not built: $exe" }
# Atomic take (DCSC_LOCK_OWNER wins over the script's name); $tookLock is false when the lock was already ours.
try { $tookLock = Enter-QuietLock -What 'Cheeky A1 GPU gate (cheeky-a1-gpu-gate.ps1)' -Owner 'cheeky-a1-gate' -ExpectedMinutes 5 -TimeoutSec 0 -LockPath $lock }
# Busy also when only shared holds (compiles, functional tests) are in: then there is no quiet.lock file to show.
catch { "NOT RUN: lane busy: $(if (Test-Path $lock) { Get-Content $lock -Raw } else { $_.Exception.Message })"; exit 2 }
$runs = @(
    @{ mode = ''; blocking = $true }, @{ mode = ''; blocking = $true }, @{ mode = ''; blocking = $true },
    @{ mode = ''; blocking = $false },
    @{ mode = '-no-flush'; blocking = $true }, @{ mode = '-inline-no-flush'; blocking = $true },
    @{ mode = '-inline-late-ready'; blocking = $true },
    @{ mode = '-sr-fail-new'; blocking = $true }, @{ mode = '-sr-fail'; blocking = $true },
    @{ mode = '-nr-fail'; blocking = $true }, @{ mode = '-nr-fail-subrect'; blocking = $true },
    @{ mode = '-shutdown'; blocking = $true }, @{ mode = '-shutdown1'; blocking = $true },
    @{ mode = '-device-removed'; blocking = $true }, @{ mode = '-device-removed-nr'; blocking = $true },
    @{ mode = '-inline'; blocking = $true }, @{ mode = '-warm-gate'; blocking = $true })
$failed = 0
$out = Join-Path ([IO.Path]::GetTempPath()) "cheeky-a1-gate-$PID"
New-Item -ItemType Directory -Force $out | Out-Null
try {
    $env:DCSC_TEST_HARDWARE = '1'
    foreach ($run in $runs) {
        if ($run.blocking) { $env:DCSC_TEST_BLOCKING_MAP = '1' } else { Remove-Item Env:DCSC_TEST_BLOCKING_MAP -ErrorAction SilentlyContinue }
        $arg = "--transport-dcs-worker$($run.mode)"
        $label = "$arg blockingMap=$([bool]$run.blocking)"
        $stdout = Join-Path $out 'run.out'; $stderr = Join-Path $out 'run.err'
        $p = Start-Process -FilePath $exe -ArgumentList $arg -WorkingDirectory (Split-Path $exe) -PassThru -NoNewWindow `
            -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        try { $p.PriorityClass = 'BelowNormal' } catch {}
        if (-not $p.WaitForExit($TimeoutSec * 1000)) {
            $p | Stop-Process -Force
            "HUNG ($TimeoutSec s): $label"
            $failed++
        } else {
            "$label exit=$($p.ExitCode)"
            if ($p.ExitCode -ne 0) { $failed++ }
        }
        Get-Content $stdout, $stderr -ErrorAction SilentlyContinue | Where-Object { $_ -match 'A1 |PASS|FAIL' } | ForEach-Object { "    $_" }
    }
} finally {
    if ($tookLock) { [void](Exit-QuietLock -Owner 'cheeky-a1-gate' -LockPath $lock) }
    Remove-Item Env:DCSC_TEST_HARDWARE, Env:DCSC_TEST_BLOCKING_MAP -ErrorAction SilentlyContinue
    Remove-Item $out -Recurse -Force -ErrorAction SilentlyContinue
}
if ($failed) { "GATE FAIL: $failed of $($runs.Count) runs failed or hung"; exit 1 }
"GATE PASS: $($runs.Count) runs on the GPU with blocking maps"
exit 0
