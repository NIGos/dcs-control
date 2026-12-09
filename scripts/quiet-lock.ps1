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
# That name rule is for locks written by hand. A lock taken by Enter-QuietLock also carries a second line with the
# holder's PID and a token new for every take: it is held per token, not per name (two jobs under the same owner name
# never both hold it), the holder's child processes get the token through DCSC_QUIET_LOCK_TOKEN, and a lock whose
# holder process is gone is stale (removed by the next Enter-QuietLock, ignored by Wait-QuietLock).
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

# The holder line Enter-QuietLock writes under the first line:
#   holder pid <pid>, process started <UTC, round-trip format>, token <32 hex digits>
# Returns @{ Pid; Start (UTC DateTime or $null); Token } or $null (no lock, or a lock written by hand: no holder line).
function Get-QuietLockHolder([string]$LockPath = (Get-QuietLane).Lock) {
    if (-not (Test-Path -LiteralPath $LockPath)) { return $null }
    $text = ''
    try { $text = [string](Get-Content -LiteralPath $LockPath -Raw -ErrorAction Stop) } catch { return $null }
    $m = [regex]::Match($text, '(?m)^holder pid (\d+), process started (\S+), token ([0-9a-fA-F]{32})\s*$')
    if (-not $m.Success) { return $null }
    $start = $null
    try { $start = [DateTime]::Parse($m.Groups[2].Value, [Globalization.CultureInfo]::InvariantCulture, [Globalization.DateTimeStyles]::RoundtripKind).ToUniversalTime() } catch { }
    [pscustomobject]@{ Pid = [int]$m.Groups[1].Value; Start = $start; Token = $m.Groups[3].Value.ToLowerInvariant() }
}

# $false when the holder's process is gone, or its PID now belongs to a process started at another time (reused).
# A process whose start time cannot be read (another user's) counts as alive.
function Test-QuietLockHolderAlive($Holder) {
    $p = Get-Process -Id $Holder.Pid -ErrorAction SilentlyContinue
    if (-not $p) { return $false }
    if ($null -eq $Holder.Start) { return $true }
    $started = $null
    try { $started = $p.StartTime.ToUniversalTime() } catch { return $true }
    if ($null -eq $started) { return $true }
    return [Math]::Abs(($started - $Holder.Start).TotalSeconds) -lt 1
}

function Get-QuietLockKey([string]$LockPath) { [IO.Path]::GetFullPath($LockPath).ToLowerInvariant() }

# The token of the lock this runspace took with Enter-QuietLock (and has not released), or $null. Thread jobs and
# other processes have their own: a token is never shared by name.
function Get-QuietLockHeldToken([string]$LockPath = (Get-QuietLane).Lock) {
    if (-not $global:DcscQuietLockHeld) { return $null }
    $e = $global:DcscQuietLockHeld[(Get-QuietLockKey $LockPath)]
    if ($e) { return $e.Token }
    return $null
}

# $true when the caller is the holder named by $Holder's token: an explicit -LockToken; else the token this runspace
# took; else DCSC_QUIET_LOCK_TOKEN inherited from the holder (Enter-QuietLock sets it for the processes the holder
# starts), and only in another process than the holder's own (in the holder's process the variable is shared by every
# runspace, so a sibling thread job does not get the lock through it).
function Test-QuietLockTokenMine($Holder, [string]$LockToken, [string]$LockPath) {
    if ($LockToken) { return [string]::Equals($LockToken.Trim(), $Holder.Token, [StringComparison]::OrdinalIgnoreCase) }
    $held = Get-QuietLockHeldToken $LockPath
    if ($held -and [string]::Equals($held, $Holder.Token, [StringComparison]::OrdinalIgnoreCase)) { return $true }
    $inherited = $env:DCSC_QUIET_LOCK_TOKEN
    return [bool]($inherited -and $Holder.Pid -ne $PID -and [string]::Equals($inherited.Trim(), $Holder.Token, [StringComparison]::OrdinalIgnoreCase))
}

# $true when the lock exists and is not the caller's. An empty or unreadable lock is someone else's.
# A lock taken by Enter-QuietLock (holder line) is the caller's only by its token (Test-QuietLockTokenMine), never by
# name; one whose holder process is gone is stale and nobody's. A lock written by hand (no holder line) is the caller's
# when its first word is the caller's name (-LockOwner, or DCSC_LOCK_OWNER).
function Test-QuietLockForeign([string]$LockOwner, [string]$LockPath = (Get-QuietLane).Lock, [string]$LockToken) {
    $owner = Get-QuietLockOwner $LockPath
    if ($null -eq $owner) { return $false }
    $holder = Get-QuietLockHolder $LockPath
    if ($holder) {
        if (Test-QuietLockTokenMine $holder $LockToken $LockPath) { return $false }
        return (Test-QuietLockHolderAlive $holder)
    }
    $me = Get-CallerLockOwner $LockOwner
    return -not ($me -and $owner -and [string]::Equals($owner, $me, [StringComparison]::OrdinalIgnoreCase))
}

# Removes a lock whose holder process is gone, only if it still carries that holder's token, under a machine-wide mutex
# per lock path: two callers that both saw the stale lock cannot remove the fresh lock one of them took after it.
function Remove-StaleQuietLock([string]$LockPath, [string]$Token) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try { $hash = ([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes((Get-QuietLockKey $LockPath)))) -replace '-', '').Substring(0, 32) } finally { $sha.Dispose() }
    $mutex = [Threading.Mutex]::new($false, "DCSC_QuietLockStale_$hash")
    $owned = $false
    try {
        try { $owned = $mutex.WaitOne(15000) } catch [Threading.AbandonedMutexException] { $owned = $true }
        if (-not $owned) { return $false }
        $h = Get-QuietLockHolder $LockPath
        if (-not $h -or -not [string]::Equals($h.Token, $Token, [StringComparison]::OrdinalIgnoreCase) -or (Test-QuietLockHolderAlive $h)) { return $false }
        Remove-Item -LiteralPath $LockPath -Force -ErrorAction SilentlyContinue
        return -not (Test-Path -LiteralPath $LockPath)
    } finally {
        if ($owned) { $mutex.ReleaseMutex() }
        $mutex.Dispose()
    }
}

# Waits while someone else holds the quiet lock, with one message when it starts waiting and one per poll. Throws after
# the timeout (the build stops; nothing was built). Returns the seconds waited.
function Wait-QuietLock {
    param([string]$What = 'build', [string]$LockOwner, [int]$TimeoutSec = -1, [int]$PollSec = -1, [string]$LockPath = (Get-QuietLane).Lock, [string]$LockToken)
    if ($TimeoutSec -lt 0) { $TimeoutSec = if ($env:DCSC_QUIET_WAIT_SEC -match '^\d+$') { [int]$env:DCSC_QUIET_WAIT_SEC } else { 3600 } }
    if ($PollSec -lt 1) { $PollSec = if ($env:DCSC_QUIET_POLL_SEC -match '^\d+$' -and [int]$env:DCSC_QUIET_POLL_SEC -ge 1) { [int]$env:DCSC_QUIET_POLL_SEC } else { 20 } }
    $waited = 0
    while (Test-QuietLockForeign $LockOwner $LockPath $LockToken) {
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

# Takes the quiet lock for a run (a bench or test that needs a quiet machine), atomically: the file is created with
# FileMode.CreateNew, so two agents cannot both take it. It holds two lines:
#   <owner>, <what>, started HH:mm, expected N min          (the line every reader prints; Get-QuietLockOwner reads it)
#   holder pid <pid>, process started <UTC>, token <hex>    (who exactly holds it)
# -Owner is the one-word name this script runs under; DCSC_LOCK_OWNER in the environment wins over it. The token is
# new for every lock taken: it is kept for this runspace (Get-QuietLockHeldToken) and put in DCSC_QUIET_LOCK_TOKEN, so
# the processes this holder starts (builds, ctest through msvc.cmd) count as the holder. Holding is per token, not
# per name: another process or thread job with the same owner name waits like anyone else.
# Returns $true when this call created the lock (its caller removes it with Exit-QuietLock) and $false when the caller
# already holds it (same owner name and its token: this runspace, -LockToken, or inherited from the holder process;
# for a lock written by hand, the same owner name), so nothing was created and the caller leaves it alone. A lock whose
# holder process is gone is removed and taken. Waits like Wait-QuietLock while someone else holds it and throws when
# the wait ends (-TimeoutSec 0: at once; the default is DCSC_QUIET_WAIT_SEC or 3600 s).
function Enter-QuietLock {
    param(
        [Parameter(Mandatory)][string]$What, [Parameter(Mandatory)][string]$Owner, [int]$ExpectedMinutes = 10,
        [int]$TimeoutSec = -1, [int]$PollSec = -1, [string]$LockPath = (Get-QuietLane).Lock, [string]$LockToken
    )
    $me = if ($env:DCSC_LOCK_OWNER) { $env:DCSC_LOCK_OWNER.Trim() } else { $Owner.Trim() }
    if ($me -notmatch '^[^\s,]+$') { throw "Quiet lock owner '$me' must be one word without a comma." }
    if ($TimeoutSec -lt 0) { $TimeoutSec = if ($env:DCSC_QUIET_WAIT_SEC -match '^\d+$') { [int]$env:DCSC_QUIET_WAIT_SEC } else { 3600 } }
    if ($PollSec -lt 1) { $PollSec = if ($env:DCSC_QUIET_POLL_SEC -match '^\d+$' -and [int]$env:DCSC_QUIET_POLL_SEC -ge 1) { [int]$env:DCSC_QUIET_POLL_SEC } else { 20 } }
    [void][IO.Directory]::CreateDirectory((Split-Path -Parent $LockPath))
    $token = [Guid]::NewGuid().ToString('N')
    $started = $null
    try { $started = (Get-Process -Id $PID).StartTime.ToUniversalTime().ToString('o', [Globalization.CultureInfo]::InvariantCulture) } catch { }
    if (-not $started) { $started = 'unknown' }
    $text = "$me, $What, started $(Get-Date -Format 'HH:mm'), expected $ExpectedMinutes min`nholder pid $PID, process started $started, token $token"
    $waited = 0
    while ($true) {
        try {
            $stream = [IO.File]::Open($LockPath, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read)
            try { $bytes = [Text.UTF8Encoding]::new($false).GetBytes($text + "`n"); $stream.Write($bytes, 0, $bytes.Length) } finally { $stream.Dispose() }
            if (-not $global:DcscQuietLockHeld) { $global:DcscQuietLockHeld = @{} }
            $global:DcscQuietLockHeld[(Get-QuietLockKey $LockPath)] = @{ Token = $token; PriorEnvToken = $env:DCSC_QUIET_LOCK_TOKEN }
            $env:DCSC_QUIET_LOCK_TOKEN = $token
            return $true
        } catch [IO.IOException] {
            if (-not (Test-Path -LiteralPath $LockPath)) { continue }   # removed between the attempt and the look: try again
        }
        $holder = Get-QuietLockHolder $LockPath
        if ($holder) {
            if ([string]::Equals((Get-QuietLockOwner $LockPath), $me, [StringComparison]::OrdinalIgnoreCase) -and (Test-QuietLockTokenMine $holder $LockToken $LockPath)) { return $false }
            if (-not (Test-QuietLockHolderAlive $holder)) {
                if (Remove-StaleQuietLock $LockPath $holder.Token) { Write-Host "$What removed a stale quiet lock (holder pid $($holder.Pid) is gone)." }
                continue
            }
        } elseif (-not (Test-QuietLockForeign $me $LockPath)) { return $false }
        $line = ''
        try { $line = ([string](Get-Content -LiteralPath $LockPath -TotalCount 1 -ErrorAction Stop)).Trim() } catch { }
        if ($waited -ge $TimeoutSec) {
            throw "$What not started: the quiet lock is held by someone else ('$line', $LockPath) and was not released within $TimeoutSec s (DCSC_QUIET_WAIT_SEC). Holding is per process (token), not per owner name."
        }
        Write-Host ("{0} waits for the quiet lock ('{1}'): {2} s of {3} s" -f $What, $line, $waited, $TimeoutSec)
        $step = [Math]::Min($PollSec, [Math]::Max(1, $TimeoutSec - $waited))
        Start-Sleep -Seconds $step
        $waited += $step
    }
}

# Removes the quiet lock only when it is this caller's: its owner (first word) is -Owner as given to Enter-QuietLock (or
# DCSC_LOCK_OWNER when that is set) and, for a lock taken by Enter-QuietLock, its token is the one this runspace took
# (or -LockToken). Returns $true when it removed the file. Someone else's lock, also one of the same name taken by
# another process or thread job, is never touched.
function Exit-QuietLock {
    param([Parameter(Mandatory)][string]$Owner, [string]$LockPath = (Get-QuietLane).Lock, [string]$LockToken)
    $me = if ($env:DCSC_LOCK_OWNER) { $env:DCSC_LOCK_OWNER.Trim() } else { $Owner.Trim() }
    $owner = Get-QuietLockOwner $LockPath
    if ($null -eq $owner -or -not $owner -or -not [string]::Equals($owner, $me, [StringComparison]::OrdinalIgnoreCase)) { return $false }
    $holder = Get-QuietLockHolder $LockPath
    $key = Get-QuietLockKey $LockPath
    if ($holder) {
        $mine = if ($LockToken) { $LockToken.Trim() } else { Get-QuietLockHeldToken $LockPath }
        if (-not $mine -or -not [string]::Equals($mine, $holder.Token, [StringComparison]::OrdinalIgnoreCase)) { return $false }
    }
    Remove-Item -LiteralPath $LockPath -Force -ErrorAction SilentlyContinue
    if ($holder -and $global:DcscQuietLockHeld -and $global:DcscQuietLockHeld.ContainsKey($key)) {
        $e = $global:DcscQuietLockHeld[$key]
        if ($e.Token -eq $holder.Token) {
            if ($env:DCSC_QUIET_LOCK_TOKEN -eq $e.Token) { $env:DCSC_QUIET_LOCK_TOKEN = $e.PriorEnvToken }
            $global:DcscQuietLockHeld.Remove($key)
        }
    }
    return $true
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
