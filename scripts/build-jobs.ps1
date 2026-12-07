# How many compile jobs a native build runs at once: the logical processors less two (at least 1), or DCSC_BUILD_JOBS=<n>.
#   . (Join-Path $PSScriptRoot 'build-jobs.ps1')
#   cmake --build $build --parallel (Get-BuildJobs)
# The job count changes how fast a build is, never what it produces. Builds that share the PC with someone are started
# at BelowNormal priority (docs/DEVELOPING.md): every compiler and test inherits it and yields to the user's programs,
# however many jobs there are.
# The first call also waits while someone else holds the quiet lock (scripts/quiet-lock.ps1: DCSC_QUIET_WAIT_SEC, a
# -LockOwner parameter of the calling script or DCSC_LOCK_OWNER for the lock holder's own builds), so every build that
# asks for its job count starts only on a machine nobody has asked to keep quiet.
. (Join-Path $PSScriptRoot 'quiet-lock.ps1')
function Get-BuildJobs {
    if (-not $script:DcscQuietLockWaited) {
        $owner = Get-Variable -Name LockOwner -ValueOnly -ErrorAction SilentlyContinue
        $caller = (Get-PSCallStack | Where-Object { $_.ScriptName } | Select-Object -Last 1).ScriptName
        [void](Wait-QuietLock -What ($(if ($caller) { Split-Path -Leaf $caller } else { 'build' })) -LockOwner $owner)
        $script:DcscQuietLockWaited = $true
    }
    $override = $env:DCSC_BUILD_JOBS
    if ($override) {
        $jobs = 0
        if (-not [int]::TryParse($override.Trim(), [ref]$jobs) -or $jobs -lt 1) { throw "DCSC_BUILD_JOBS='$override' is not a whole number of 1 or more." }
        return $jobs
    }
    return [Math]::Max(1, [Environment]::ProcessorCount - 2)
}
