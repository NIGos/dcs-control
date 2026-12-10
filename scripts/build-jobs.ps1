# How many compile jobs a native build runs at once, and the quiet-lock hold the build runs under.
#   . (Join-Path $PSScriptRoot 'build-jobs.ps1')
#   cmake --build $build --parallel (Get-BuildJobs)
# Jobs: the logical processors less two (at least 1); while several shared holds run (other builds and functional
# tests, scripts/quiet-lock.ps1), that divided by their number, at least 4; DCSC_BUILD_JOBS=<n> sets it. The job count
# changes how fast a build is, never what it produces. Builds that share the PC with someone are started at
# BelowNormal priority (docs/DEVELOPING.md): every compiler and test inherits it and yields to the user's programs.
# Hold: every call makes sure the build holds the quiet lane: a SHARED hold (compiles and functional tests; up to
# DCSC_SHARED_MAX at once, none while someone holds the exclusive lock or waits for it), or the EXCLUSIVE lock when the
# build is a timing run (a *_PERF / *_BENCH switch set). -Mode Shared|Exclusive, a $QuietMode variable of the calling
# script or DCSC_QUIET_MODE overrides the choice. Inside the caller's own exclusive lock (its token, or a hand-written
# lock under -LockOwner of the calling script / DCSC_LOCK_OWNER) nothing is taken. The hold lasts until the process
# ends (or Exit-QuietAuto); a gap left by an upgrade to exclusive (Test-TimingAllowed) is filled again at the next call.
# Waits like Wait-QuietLock (DCSC_QUIET_WAIT_SEC) and throws when the wait ends: nothing is built then.
. (Join-Path $PSScriptRoot 'quiet-lock.ps1')
function Get-BuildJobs {
    param([string]$Mode)
    $owner = Get-Variable -Name LockOwner -ValueOnly -ErrorAction SilentlyContinue
    if (-not $Mode) { $Mode = Get-Variable -Name QuietMode -ValueOnly -ErrorAction SilentlyContinue }
    $caller = (Get-PSCallStack | Where-Object { $_.ScriptName } | Select-Object -Last 1).ScriptName
    $what = if ($caller) { Split-Path -Leaf $caller } else { 'build' }
    $lane = Get-QuietLane
    $mode = Get-QuietMode $Mode
    $inExclusive = Test-QuietLockMine $owner $lane.Lock
    if (-not $inExclusive) {
        if ($mode -eq 'Exclusive') {
            $name = Get-QuietWord (Get-CallerLockOwner $owner) ([IO.Path]::GetFileNameWithoutExtension($what))
            if (Enter-QuietLock -What "$what (timing build)" -Owner $name -LockPath $lane.Lock) { Add-QuietAutoHold 'Exclusive' $lane.Lock $name }
            $inExclusive = $true
        } elseif (Enter-QuietShared -What $what -LockOwner $owner -LockPath $lane.Lock) {
            Add-QuietAutoHold 'Shared' $lane.Lock ''
        }
    }
    $override = $env:DCSC_BUILD_JOBS
    if ($override) {
        $jobs = 0
        if (-not [int]::TryParse($override.Trim(), [ref]$jobs) -or $jobs -lt 1) { throw "DCSC_BUILD_JOBS='$override' is not a whole number of 1 or more." }
        return $jobs
    }
    $holds = if ($inExclusive) { 1 } else { [Math]::Max(1, @(Get-QuietSharedHolds $lane.Lock -AliveOnly).Count) }
    $jobs = Get-QuietJobCount ([Environment]::ProcessorCount) $holds
    if ($holds -gt 1) { Write-Host "$what`: $holds shared holds on the PC, $jobs compile jobs." }
    return $jobs
}
