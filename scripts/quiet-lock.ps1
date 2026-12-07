# The quiet lock and the pilot-busy flag, for the build and test scripts (docs/DEVELOPING.md, "The quiet lock").
#   . (Join-Path $PSScriptRoot 'quiet-lock.ps1')
#   Wait-QuietLock 'DcsQvCull build'          # waits while another agent holds the lock (build-jobs.ps1 does it once)
#   Test-TimingAllowed 'OFXR pacing phase'    # $false (with a message) while the pilot uses the PC or the lock is not ours
#
# One lock per machine: <main checkout>\artifacts\.lane\quiet.lock, or the file named by DCSC_QUIET_LOCK. The flag
# pilot-busy.flag lives next to it, or at DCSC_PILOT_BUSY.
# The lock's owner is the name the file starts with: its first line up to the first comma, or its first word ("bench-
# runner, OFXR pacing, started 19:40, 30 min" is owned by "bench-runner"). A lock holder runs its own builds and tests
# by saying who it is: -LockOwner <name> on the build script that has it, or DCSC_LOCK_OWNER=<name> in the environment.
# DCSC_QUIET_WAIT_SEC: how long a build waits for someone else's lock (default 3600 s; 0 = do not wait, fail at once).
# DCSC_QUIET_POLL_SEC: how often it looks (default 20 s).

function Get-QuietLane {
    $lock = $env:DCSC_QUIET_LOCK
    if (-not $lock) {
        $from = if ($PSScriptRoot) { $PSScriptRoot } else { (Get-Location).Path }
        $common = @(& git -C $from rev-parse --path-format=absolute --git-common-dir 2>$null)
        $main = if ($LASTEXITCODE -eq 0 -and $common.Count) { Split-Path -Parent ($common[-1].Trim()) } else { Split-Path -Parent $from }
        $lock = Join-Path $main 'artifacts\.lane\quiet.lock'
    }
    $lock = [IO.Path]::GetFullPath($lock)
    $busy = if ($env:DCSC_PILOT_BUSY) { [IO.Path]::GetFullPath($env:DCSC_PILOT_BUSY) } else { Join-Path (Split-Path -Parent $lock) 'pilot-busy.flag' }
    [pscustomobject]@{ Lock = $lock; Busy = $busy }
}

# The lock's owner as written in the file ('' when the file is empty), or $null when there is no lock.
function Get-QuietLockOwner([string]$LockPath = (Get-QuietLane).Lock) {
    if (-not (Test-Path -LiteralPath $LockPath)) { return $null }
    $text = ''
    try { $text = [string](Get-Content -LiteralPath $LockPath -TotalCount 1 -ErrorAction Stop) } catch { return '' }
    $text = $text.Trim()
    if (-not $text) { return '' }
    $first = ($text -split ',', 2)[0].Trim()
    return (($first -split '\s+', 2)[0]).Trim()
}

function Get-CallerLockOwner([string]$LockOwner) {
    if ($LockOwner) { return $LockOwner.Trim() }
    if ($env:DCSC_LOCK_OWNER) { return $env:DCSC_LOCK_OWNER.Trim() }
    return ''
}

# $true when the lock exists and is not the caller's. An empty or unreadable lock is someone else's.
function Test-QuietLockForeign([string]$LockOwner, [string]$LockPath = (Get-QuietLane).Lock) {
    $owner = Get-QuietLockOwner $LockPath
    if ($null -eq $owner) { return $false }
    $me = Get-CallerLockOwner $LockOwner
    return -not ($me -and $owner -and [string]::Equals($owner, $me, [StringComparison]::OrdinalIgnoreCase))
}

# Waits while someone else holds the quiet lock, with one message when it starts waiting and one per poll. Throws after
# the timeout (the build stops; nothing was built). Returns the seconds waited.
function Wait-QuietLock {
    param([string]$What = 'build', [string]$LockOwner, [int]$TimeoutSec = -1, [int]$PollSec = -1, [string]$LockPath = (Get-QuietLane).Lock)
    if ($TimeoutSec -lt 0) { $TimeoutSec = if ($env:DCSC_QUIET_WAIT_SEC -match '^\d+$') { [int]$env:DCSC_QUIET_WAIT_SEC } else { 3600 } }
    if ($PollSec -lt 1) { $PollSec = if ($env:DCSC_QUIET_POLL_SEC -match '^\d+$' -and [int]$env:DCSC_QUIET_POLL_SEC -ge 1) { [int]$env:DCSC_QUIET_POLL_SEC } else { 20 } }
    $waited = 0
    while (Test-QuietLockForeign $LockOwner $LockPath) {
        $line = ''
        try { $line = ([string](Get-Content -LiteralPath $LockPath -TotalCount 1 -ErrorAction Stop)).Trim() } catch { }
        if ($waited -ge $TimeoutSec) {
            throw "$What not started: the quiet lock is held by someone else ('$line', $LockPath) and was not released within $TimeoutSec s (DCSC_QUIET_WAIT_SEC). A lock holder sets DCSC_LOCK_OWNER or -LockOwner to its own name."
        }
        Write-Host ("{0} waits for the quiet lock ('{1}'): {2} s of {3} s" -f $What, $line, $waited, $TimeoutSec)
        $step = [Math]::Min($PollSec, [Math]::Max(1, $TimeoutSec - $waited))
        Start-Sleep -Seconds $step
        $waited += $step
    }
    return $waited
}

# Timing and pacing suites: refused (returns $false with the reason on the host) while the pilot uses the PC; waits
# for someone else's quiet lock first (Wait-QuietLock, may throw on its timeout).
function Test-TimingAllowed {
    param([string]$What = 'timing suite', [string]$LockOwner)
    $lane = Get-QuietLane
    if (Test-Path -LiteralPath $lane.Busy) {
        Write-Host "$What REFUSED: the pilot is using the PC ($($lane.Busy) exists). Run it once the flag is gone."
        return $false
    }
    [void](Wait-QuietLock -What $What -LockOwner $LockOwner -LockPath $lane.Lock)
    if (Test-Path -LiteralPath $lane.Busy) {
        Write-Host "$What REFUSED: the pilot is using the PC ($($lane.Busy) exists). Run it once the flag is gone."
        return $false
    }
    return $true
}
