# The quiet lock and the pilot-busy flag, for the build and test scripts (docs/DEVELOPING.md, "The quiet lock").
#   . (Join-Path $PSScriptRoot 'quiet-lock.ps1')
#   Enter-QuietShared 'DcsQvCull build'       # a compile or a functional test (build-jobs.ps1 does it)
#   Enter-QuietLock 'OFXR pacing' 'me'        # a timing run: the machine to itself (exclusive)
#   Test-TimingAllowed 'OFXR pacing phase'    # $false (with a message) while the pilot uses the PC; else takes exclusive
#
# Two levels, one lane folder per machine (<main checkout>\artifacts\.lane, or the folder of DCSC_QUIET_LOCK's file):
#   EXCLUSIVE  quiet.lock                     timing suites and measurement flights. While it exists nothing else builds
#                                             or tests. Its first line is what every reader prints and checks.
#   SHARED     shared\<token>.lock            compiles and functional tests (WARP and GPU-correctness included), one file
#                                             per holder, up to DCSC_SHARED_MAX at once (default 3).
#   pending    quiet.lock.pending             an exclusive requester waiting for the shared holds to finish: no new shared
#                                             hold starts while it exists (writers first).
#   waiting    shared\<token>.wait            a shared requester waiting: an exclusive requester that came later lets it
#                                             in first (no starvation either way).
# Every change of the lane happens under one machine-wide mutex per lane folder (the exclusive file is still created
# with FileMode.CreateNew, so a hand-written taker cannot take it at the same moment either).
# The flag pilot-busy.flag lives next to the lock, or at DCSC_PILOT_BUSY.
#
# The exclusive lock's owner is the name the file starts with: its first line up to the first comma, or its first word
# ("bench-runner, OFXR pacing, started 19:40, 30 min" is owned by "bench-runner"). A lock holder runs its own builds and
# tests by saying who it is: -LockOwner <name> on the build script that has it, or DCSC_LOCK_OWNER=<name> in the
# environment. That name rule is for locks written by hand. A lock taken by Enter-QuietLock also carries a second line
# with the holder's PID and a token new for every take: it is held per token, not per name (two jobs under the same
# owner name never both hold it), the holder's child processes get the token through DCSC_QUIET_LOCK_TOKEN, and a lock
# whose holder process is gone is stale (removed by the next Enter-QuietLock, ignored by Wait-QuietLock). Shared hold,
# pending and waiting files carry the same two lines; DCSC_QUIET_SHARED_TOKEN passes a shared hold to child processes.
# Inside your own exclusive lock every build and test runs without another hold; inside your own shared hold a child
# needs no second one. Asking for exclusive while holding shared gives the shared hold up first (no self-deadlock).
# DCSC_QUIET_WAIT_SEC: how long a build waits (default 3600 s; 0 = do not wait, fail at once).
# DCSC_QUIET_POLL_SEC: how often it looks (default 20 s). DCSC_SHARED_MAX: shared holds at once (default 3).
# DCSC_QUIET_MODE=Shared|Exclusive: overrides the automatic choice of build-jobs.ps1 and the ctest gate.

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
    [pscustomobject]@{ Lock = $lock; Busy = $busy; Shared = (Get-QuietSharedDir $lock); Pending = (Get-QuietPendingPath $lock) }
}
function Get-QuietSharedDir([string]$LockPath) { Join-Path (Split-Path -Parent ([IO.Path]::GetFullPath($LockPath))) 'shared' }
function Get-QuietPendingPath([string]$LockPath) { [IO.Path]::GetFullPath($LockPath) + '.pending' }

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

# The holder line Enter-QuietLock (and every shared, pending or waiting file) writes under the first line:
#   holder pid <pid>, process started <UTC, round-trip format>, token <32 hex digits>
# Returns @{ Pid; Start (UTC DateTime or $null); Token } or $null (no file, or a lock written by hand: no holder line).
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

# $true when the exclusive lock exists and is the caller's (by token, or for a lock written by hand by name). A stale
# lock is nobody's.
function Test-QuietLockMine([string]$LockOwner, [string]$LockPath = (Get-QuietLane).Lock, [string]$LockToken) {
    $owner = Get-QuietLockOwner $LockPath
    if (-not $owner) { return $false }
    $holder = Get-QuietLockHolder $LockPath
    if ($holder) { return [bool](Test-QuietLockTokenMine $holder $LockToken $LockPath) }
    $me = Get-CallerLockOwner $LockOwner
    return [bool]($me -and [string]::Equals($owner, $me, [StringComparison]::OrdinalIgnoreCase))
}

function Get-QuietHash([string]$Text) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try { return ([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($Text))) -replace '-', '').Substring(0, 32) } finally { $sha.Dispose() }
}

# Removes a lock whose holder process is gone, only if it still carries that holder's token, under a machine-wide mutex
# per lock path: two callers that both saw the stale lock cannot remove the fresh lock one of them took after it.
function Remove-StaleQuietLock([string]$LockPath, [string]$Token) {
    $mutex = [Threading.Mutex]::new($false, "DCSC_QuietLockStale_$(Get-QuietHash (Get-QuietLockKey $LockPath))")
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

# Runs $Body under the lane's machine-wide mutex (one per lane folder) and returns what it outputs.
function Invoke-QuietLaneLocked([string]$LanePath, [scriptblock]$Body) {
    $dir = (Split-Path -Parent ([IO.Path]::GetFullPath($LanePath))).ToLowerInvariant()
    $mutex = [Threading.Mutex]::new($false, "DCSC_QuietLane_$(Get-QuietHash $dir)")
    $owned = $false
    try {
        try { $owned = $mutex.WaitOne(30000) } catch [Threading.AbandonedMutexException] { $owned = $true }
        if (-not $owned) { throw "The quiet lane's mutex was not free within 30 s ($dir)." }
        & $Body
    } finally {
        if ($owned) { $mutex.ReleaseMutex() }
        $mutex.Dispose()
    }
}

function Get-QuietProcessStart([int]$ProcessId) {
    try { return (Get-Process -Id $ProcessId -ErrorAction Stop).StartTime.ToUniversalTime().ToString('o', [Globalization.CultureInfo]::InvariantCulture) } catch { return 'unknown' }
}
function Get-QuietPollSec([int]$PollSec) {
    if ($PollSec -ge 1) { return $PollSec }
    if ($env:DCSC_QUIET_POLL_SEC -match '^\d+$' -and [int]$env:DCSC_QUIET_POLL_SEC -ge 1) { return [int]$env:DCSC_QUIET_POLL_SEC }
    return 20
}
function Get-QuietWaitSec([int]$TimeoutSec) {
    if ($TimeoutSec -ge 0) { return $TimeoutSec }
    if ($env:DCSC_QUIET_WAIT_SEC -match '^\d+$') { return [int]$env:DCSC_QUIET_WAIT_SEC }
    return 3600
}
function Get-QuietSharedMax([int]$MaxShared) {
    if ($MaxShared -ge 1) { return $MaxShared }
    if ($env:DCSC_SHARED_MAX -match '^\d+$' -and [int]$env:DCSC_SHARED_MAX -ge 1) { return [int]$env:DCSC_SHARED_MAX }
    return 3
}
# One word for a first line: spaces and commas become '-'.
function Get-QuietWord([string]$Text, [string]$Default = 'build') {
    $t = ($Text -replace '[\s,]+', '-').Trim('-')
    if ($t) { return $t } else { return $Default }
}

# Creates a lane file with FileMode.CreateNew: "<first line>`nholder pid ..., token ...[`npoll N s]". $false when it exists.
function New-QuietRecord([string]$Path, [string]$FirstLine, [int]$HolderPid, [string]$Token, [int]$PollSec = 0) {
    $text = "$FirstLine`nholder pid $HolderPid, process started $(Get-QuietProcessStart $HolderPid), token $Token`n"
    if ($PollSec -gt 0) { $text += "poll $PollSec s`n" }
    [void][IO.Directory]::CreateDirectory((Split-Path -Parent $Path))
    try {
        $stream = [IO.File]::Open($Path, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read)
        try { $bytes = [Text.UTF8Encoding]::new($false).GetBytes($text); $stream.Write($bytes, 0, $bytes.Length) } finally { $stream.Dispose() }
        return $true
    } catch [IO.IOException] { return $false }
}

# A waiting or pending file is current while its holder lives and it was touched within three of its polls (+30 s):
# a waiter touches it at every poll, so one left behind by a stuck or stopped runspace stops counting.
function Test-QuietWaitFresh([string]$Path, $Holder) {
    if (-not (Test-QuietLockHolderAlive $Holder)) { return $false }
    $poll = 20
    try { $m = [regex]::Match((Get-Content -LiteralPath $Path -Raw -ErrorAction Stop), '(?m)^poll (\d+) s'); if ($m.Success) { $poll = [int]$m.Groups[1].Value } } catch { return $false }
    try { $age = ([DateTime]::UtcNow - [IO.File]::GetLastWriteTimeUtc($Path)).TotalSeconds } catch { return $false }
    return $age -le (3 * $poll + 30)
}
function Update-QuietWaitTouch([string]$Path) { try { [IO.File]::SetLastWriteTimeUtc($Path, [DateTime]::UtcNow) } catch { } }

# The shared holds (shared\*.lock) of a lane: @{ Path; Pid; Token; Line; Alive }. Files without a holder line (being
# written, or by hand) are left out.
function Get-QuietSharedHolds([string]$LockPath = (Get-QuietLane).Lock, [switch]$AliveOnly) {
    $dir = Get-QuietSharedDir $LockPath
    if (-not (Test-Path -LiteralPath $dir)) { return @() }
    @(foreach ($f in Get-ChildItem -LiteralPath $dir -Filter '*.lock' -File -ErrorAction SilentlyContinue) {
        $h = Get-QuietLockHolder $f.FullName
        if (-not $h) { continue }
        $alive = Test-QuietLockHolderAlive $h
        if ($AliveOnly -and -not $alive) { continue }
        $line = ''; try { $line = ([string](Get-Content -LiteralPath $f.FullName -TotalCount 1 -ErrorAction Stop)).Trim() } catch { }
        [pscustomobject]@{ Path = $f.FullName; Pid = $h.Pid; Token = $h.Token; Line = $line; Alive = $alive }
    })
}
# Shared requesters waiting now (shared\*.wait, current only): @{ Path; Pid; Token; Since (UTC) }.
function Get-QuietSharedWaiters([string]$LockPath) {
    $dir = Get-QuietSharedDir $LockPath
    if (-not (Test-Path -LiteralPath $dir)) { return @() }
    @(foreach ($f in Get-ChildItem -LiteralPath $dir -Filter '*.wait' -File -ErrorAction SilentlyContinue) {
        $h = Get-QuietLockHolder $f.FullName
        if (-not $h -or -not (Test-QuietWaitFresh $f.FullName $h)) { continue }
        [pscustomobject]@{ Path = $f.FullName; Pid = $h.Pid; Token = $h.Token; Since = $f.CreationTimeUtc }
    })
}

# Under the lane mutex: removes shared holds whose holder is gone, waiting and pending files no longer current, and a
# stale exclusive lock (Remove-StaleQuietLock). Returns a message per stale exclusive lock removed.
function Clear-QuietLaneStale([string]$LockPath) {
    $dir = Get-QuietSharedDir $LockPath
    if (Test-Path -LiteralPath $dir) {
        foreach ($f in Get-ChildItem -LiteralPath $dir -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -in '.lock', '.wait' }) {
            $h = Get-QuietLockHolder $f.FullName
            if (-not $h) {
                if ($f.LastWriteTimeUtc -lt [DateTime]::UtcNow.AddMinutes(-1)) { Remove-Item -LiteralPath $f.FullName -Force -ErrorAction SilentlyContinue }   # empty or broken, not being written
                continue
            }
            $gone = if ($f.Extension -eq '.lock') { -not (Test-QuietLockHolderAlive $h) } else { -not (Test-QuietWaitFresh $f.FullName $h) }
            if ($gone) { Remove-Item -LiteralPath $f.FullName -Force -ErrorAction SilentlyContinue }
        }
    }
    $pending = Get-QuietPendingPath $LockPath
    if (Test-Path -LiteralPath $pending) {
        $h = Get-QuietLockHolder $pending
        $file = Get-Item -LiteralPath $pending -ErrorAction SilentlyContinue   # its owner may take it away at any moment
        if (($h -and -not (Test-QuietWaitFresh $pending $h)) -or (-not $h -and $file -and $file.LastWriteTimeUtc -lt [DateTime]::UtcNow.AddMinutes(-1))) {
            Remove-Item -LiteralPath $pending -Force -ErrorAction SilentlyContinue
        }
    }
    $h = Get-QuietLockHolder $LockPath
    if ($h -and -not (Test-QuietLockHolderAlive $h)) {
        if (Remove-StaleQuietLock $LockPath $h.Token) { "removed a stale quiet lock (holder pid $($h.Pid) is gone)" }
    }
}

# The shared hold the caller is inside, or $null: an explicit -SharedToken; else the one this runspace took; else
# DCSC_QUIET_SHARED_TOKEN inherited from the holder, only in another process than the holder's. Only a live hold counts.
function Get-QuietSharedMine([string]$LockPath = (Get-QuietLane).Lock, [string]$SharedToken) {
    $dir = Get-QuietSharedDir $LockPath
    $cands = @()
    if ($SharedToken) { $cands += @{ T = $SharedToken.Trim(); Any = $true } }
    else {
        if ($global:DcscQuietSharedHeld -and $global:DcscQuietSharedHeld[(Get-QuietLockKey $LockPath)]) { $cands += @{ T = $global:DcscQuietSharedHeld[(Get-QuietLockKey $LockPath)].Token; Any = $true } }
        if ($env:DCSC_QUIET_SHARED_TOKEN) { $cands += @{ T = $env:DCSC_QUIET_SHARED_TOKEN.Trim(); Any = $false } }
    }
    foreach ($c in $cands) {
        if ($c.T -notmatch '^[0-9a-fA-F]{32}$') { continue }
        $p = Join-Path $dir "$($c.T.ToLowerInvariant()).lock"
        $h = Get-QuietLockHolder $p
        if (-not $h -or -not [string]::Equals($h.Token, $c.T, [StringComparison]::OrdinalIgnoreCase)) { continue }
        if (-not $c.Any -and $h.Pid -eq $PID) { continue }
        if (-not (Test-QuietLockHolderAlive $h)) { continue }
        return [pscustomobject]@{ Path = $p; Token = $h.Token; Pid = $h.Pid }
    }
    return $null
}

# Waits while someone else holds the exclusive quiet lock, with one message when it starts waiting and one per poll.
# Throws after the timeout (the build stops; nothing was built). Returns the seconds waited. Takes nothing: builds and
# tests take a shared hold (Enter-QuietShared), timing runs the exclusive lock (Enter-QuietLock).
function Wait-QuietLock {
    param([string]$What = 'build', [string]$LockOwner, [int]$TimeoutSec = -1, [int]$PollSec = -1, [string]$LockPath = (Get-QuietLane).Lock, [string]$LockToken)
    $TimeoutSec = Get-QuietWaitSec $TimeoutSec; $PollSec = Get-QuietPollSec $PollSec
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

# Takes the EXCLUSIVE quiet lock for a run that needs a quiet machine (a timing suite, a measurement flight). It holds
# two lines:
#   <owner>, <what>, started HH:mm, expected N min          (the line every reader prints; Get-QuietLockOwner reads it)
#   holder pid <pid>, process started <UTC>, token <hex>    (who exactly holds it)
# Writers first: while the lock is someone else's or shared holds run, the requester keeps a pending file
# (quiet.lock.pending) so no new shared hold starts; it takes the lock once the running shared holds have ended. A
# shared requester that was already waiting when this request came goes first (no starvation either way). A shared
# hold of the caller itself (this runspace's, or inherited) is given up first: a build that reaches its timing phase
# does not wait for itself.
# -Owner is the one-word name this script runs under; DCSC_LOCK_OWNER in the environment wins over it. The token is
# new for every lock taken: it is kept for this runspace (Get-QuietLockHeldToken) and put in DCSC_QUIET_LOCK_TOKEN, so
# the processes this holder starts (builds, ctest through msvc.cmd) count as the holder. Holding is per token, not
# per name: another process or thread job with the same owner name waits like anyone else. -HolderPid: the process the
# lock lives as long as (default this one; msvc.cmd's ctest gate gives its cmd.exe).
# Returns $true when this call created the lock (its caller removes it with Exit-QuietLock) and $false when the caller
# already holds it (same owner name and its token: this runspace, -LockToken, or inherited from the holder process;
# for a lock written by hand, the same owner name), so nothing was created and the caller leaves it alone. A lock whose
# holder process is gone is removed and taken. Throws when the wait ends (-TimeoutSec 0: at once; the default is
# DCSC_QUIET_WAIT_SEC or 3600 s).
function Enter-QuietLock {
    param(
        [Parameter(Mandatory)][string]$What, [Parameter(Mandatory)][string]$Owner, [int]$ExpectedMinutes = 10,
        [int]$TimeoutSec = -1, [int]$PollSec = -1, [string]$LockPath = (Get-QuietLane).Lock, [string]$LockToken,
        [int]$HolderPid = $PID
    )
    $me = if ($env:DCSC_LOCK_OWNER) { $env:DCSC_LOCK_OWNER.Trim() } else { $Owner.Trim() }
    if ($me -notmatch '^[^\s,]+$') { throw "Quiet lock owner '$me' must be one word without a comma." }
    $TimeoutSec = Get-QuietWaitSec $TimeoutSec; $PollSec = Get-QuietPollSec $PollSec
    $LockPath = [IO.Path]::GetFullPath($LockPath)
    [void][IO.Directory]::CreateDirectory((Split-Path -Parent $LockPath))
    $pending = Get-QuietPendingPath $LockPath
    $token = [Guid]::NewGuid().ToString('N')
    $first = "$me, $What, started $(Get-Date -Format 'HH:mm'), expected $ExpectedMinutes min"
    $requestUtc = [DateTime]::UtcNow
    $waited = 0; $st = @{ GaveUp = $false }
    try {
        while ($true) {
            $r = Invoke-QuietLaneLocked $LockPath {
                foreach ($msg in @(Clear-QuietLaneStale $LockPath)) { Write-Host "$What $msg." }
                $owner = Get-QuietLockOwner $LockPath
                if ($null -ne $owner) {
                    $holder = Get-QuietLockHolder $LockPath
                    if ($holder) {
                        if ([string]::Equals($owner, $me, [StringComparison]::OrdinalIgnoreCase) -and (Test-QuietLockTokenMine $holder $LockToken $LockPath)) { return 'mine' }
                    } elseif (-not (Test-QuietLockForeign $me $LockPath)) { return 'mine' }
                }
                if (-not $st.GaveUp) {
                    # An upgrade: the caller's own shared hold ends here, before it waits for shared holds to end.
                    $own = Get-QuietSharedMine $LockPath
                    if ($own) { Remove-Item -LiteralPath $own.Path -Force -ErrorAction SilentlyContinue; Write-Host "$What gives up its shared hold for the exclusive lock." }
                    $key = Get-QuietLockKey $LockPath
                    if ($global:DcscQuietSharedHeld -and $global:DcscQuietSharedHeld.ContainsKey($key)) {
                        $e = $global:DcscQuietSharedHeld[$key]
                        if ($env:DCSC_QUIET_SHARED_TOKEN -eq $e.Token) { $env:DCSC_QUIET_SHARED_TOKEN = $e.PriorEnvToken }
                        $global:DcscQuietSharedHeld.Remove($key)
                    }
                    $st.GaveUp = $true
                }
                # The pending request: ours, someone else's, or none yet (then ours unless a shared requester waits
                # since before this request).
                $ph = Get-QuietLockHolder $pending
                $pendingMine = $ph -and $ph.Token -eq $token
                if (-not $pendingMine) {
                    if (Test-Path -LiteralPath $pending) { return 'pending' }
                    if (@(Get-QuietSharedWaiters $LockPath | Where-Object { $_.Since -lt $requestUtc }).Count) { return 'waiters' }
                    if (-not (New-QuietRecord $pending "$me, $What (waiting for the exclusive quiet lock), requested $(Get-Date -Format 'HH:mm')" $HolderPid $token $PollSec)) { return 'pending' }
                }
                Update-QuietWaitTouch $pending
                if ($null -ne $owner) { return 'exclusive' }
                $n = @(Get-QuietSharedHolds $LockPath -AliveOnly).Count
                if ($n) { return "drain:$n" }
                if (-not (New-QuietRecord $LockPath $first $HolderPid $token)) { return 'exclusive' }   # a hand-written taker was first
                Remove-Item -LiteralPath $pending -Force -ErrorAction SilentlyContinue
                return 'taken'
            }
            if ($r -eq 'mine') { return $false }
            if ($r -eq 'taken') {
                if (-not $global:DcscQuietLockHeld) { $global:DcscQuietLockHeld = @{} }
                $global:DcscQuietLockHeld[(Get-QuietLockKey $LockPath)] = @{ Token = $token; PriorEnvToken = $env:DCSC_QUIET_LOCK_TOKEN }
                $env:DCSC_QUIET_LOCK_TOKEN = $token
                return $true
            }
            $line = ''
            try { $line = ([string](Get-Content -LiteralPath $LockPath -TotalCount 1 -ErrorAction Stop)).Trim() } catch { }
            $why = switch -Wildcard ($r) {
                'drain:*' { "$($r.Substring(6)) shared hold(s) to finish: $((Get-QuietSharedHolds $LockPath -AliveOnly | ForEach-Object { $_.Line }) -join '; ')" }
                'pending' { "another exclusive request first ('$(([string](Get-Content -LiteralPath $pending -TotalCount 1 -ErrorAction SilentlyContinue)).Trim())')" }
                'waiters' { 'builds that were waiting before this request' }
                default { "the quiet lock ('$line')" }
            }
            if ($waited -ge $TimeoutSec) {
                throw "$What not started: waited for $why ($LockPath) and it did not end within $TimeoutSec s (DCSC_QUIET_WAIT_SEC). The quiet lock is held by someone else or still busy. Holding is per process (token), not per owner name."
            }
            Write-Host ("{0} waits for {1}: {2} s of {3} s" -f $What, $why, $waited, $TimeoutSec)
            $step = [Math]::Min($PollSec, [Math]::Max(1, $TimeoutSec - $waited))
            Start-Sleep -Seconds $step
            $waited += $step
        }
    } finally {
        # A request that ends without the lock (timeout, Ctrl+C) takes its pending file away.
        $ph = Get-QuietLockHolder $pending
        if ($ph -and $ph.Token -eq $token) { Remove-Item -LiteralPath $pending -Force -ErrorAction SilentlyContinue }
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

# Takes a SHARED hold for a compile or a functional test: shared\<token>.lock, up to DCSC_SHARED_MAX (default 3) at
# once. It starts only while there is no exclusive lock of someone else and no exclusive request pending; else it
# waits (a shared\<token>.wait file says since when, so a later exclusive request lets it in first) and throws when
# the wait ends (DCSC_QUIET_WAIT_SEC, as Wait-QuietLock).
# Returns $true when this call created a hold (Exit-QuietShared, or the end of -HolderPid's process, ends it) and $false
# when the caller needs none: it holds the exclusive lock (by token, or by name for a lock written by hand: -LockOwner /
# DCSC_LOCK_OWNER), or it is inside a shared hold already (this runspace's, or DCSC_QUIET_SHARED_TOKEN inherited).
# The hold's token is kept for this runspace and put in DCSC_QUIET_SHARED_TOKEN for the processes it starts.
function Enter-QuietShared {
    param(
        [Parameter(Mandatory)][string]$What, [string]$Owner, [int]$TimeoutSec = -1, [int]$PollSec = -1,
        [string]$LockPath = (Get-QuietLane).Lock, [string]$LockOwner, [string]$LockToken, [int]$MaxShared = -1,
        [int]$HolderPid = $PID
    )
    $TimeoutSec = Get-QuietWaitSec $TimeoutSec; $PollSec = Get-QuietPollSec $PollSec; $MaxShared = Get-QuietSharedMax $MaxShared
    $LockPath = [IO.Path]::GetFullPath($LockPath)
    $dir = Get-QuietSharedDir $LockPath
    $pending = Get-QuietPendingPath $LockPath
    $name = Get-QuietWord $(if ($Owner) { $Owner } elseif ($env:DCSC_LOCK_OWNER) { $env:DCSC_LOCK_OWNER } else { 'build' })
    $token = [Guid]::NewGuid().ToString('N')
    $holdPath = Join-Path $dir "$token.lock"; $waitPath = Join-Path $dir "$token.wait"
    $first = "$name, $What (shared), started $(Get-Date -Format 'HH:mm')"
    $waited = 0
    try {
        while ($true) {
            $r = Invoke-QuietLaneLocked $LockPath {
                [void](Clear-QuietLaneStale $LockPath)
                if (Test-QuietLockMine $LockOwner $LockPath $LockToken) { return 'covered' }
                if (Get-QuietSharedMine $LockPath) { return 'covered' }
                $state = $null
                if ($null -ne (Get-QuietLockOwner $LockPath)) { $state = 'exclusive' }
                elseif (Test-Path -LiteralPath $pending) { $state = 'pending' }
                else {
                    $n = @(Get-QuietSharedHolds $LockPath -AliveOnly).Count
                    if ($n -ge $MaxShared) { $state = "full:$n" }
                }
                if (-not $state) {
                    if (New-QuietRecord $holdPath $first $HolderPid $token) {
                        Remove-Item -LiteralPath $waitPath -Force -ErrorAction SilentlyContinue
                        return 'taken'
                    }
                    $state = 'retry'
                }
                if (Test-Path -LiteralPath $waitPath) { Update-QuietWaitTouch $waitPath }
                else { [void](New-QuietRecord $waitPath "$name, $What (waiting for a shared hold)" $HolderPid $token $PollSec) }
                return $state
            }
            if ($r -eq 'covered') { return $false }
            if ($r -eq 'taken') {
                $key = Get-QuietLockKey $LockPath
                if (-not $global:DcscQuietSharedHeld) { $global:DcscQuietSharedHeld = @{} }
                $global:DcscQuietSharedHeld[$key] = @{ Token = $token; PriorEnvToken = $env:DCSC_QUIET_SHARED_TOKEN }
                $env:DCSC_QUIET_SHARED_TOKEN = $token
                return $true
            }
            if ($r -eq 'retry') { continue }
            $why = switch -Wildcard ($r) {
                'full:*' { "a free shared slot ($($r.Substring(5)) of $MaxShared busy: $((Get-QuietSharedHolds $LockPath -AliveOnly | ForEach-Object { $_.Line }) -join '; '))" }
                'pending' { "an exclusive request ('$(([string](Get-Content -LiteralPath $pending -TotalCount 1 -ErrorAction SilentlyContinue)).Trim())')" }
                default { "the quiet lock ('$(([string](Get-Content -LiteralPath $LockPath -TotalCount 1 -ErrorAction SilentlyContinue)).Trim())')" }
            }
            if ($waited -ge $TimeoutSec) {
                throw "$What not started: waited for $why ($LockPath) and it did not end within $TimeoutSec s (DCSC_QUIET_WAIT_SEC). The quiet lock is held by someone else or the shared slots are busy. A lock holder sets DCSC_LOCK_OWNER or -LockOwner to its own name."
            }
            Write-Host ("{0} waits for {1}: {2} s of {3} s" -f $What, $why, $waited, $TimeoutSec)
            $step = [Math]::Min($PollSec, [Math]::Max(1, $TimeoutSec - $waited))
            Start-Sleep -Seconds $step
            $waited += $step
        }
    } finally {
        Remove-Item -LiteralPath $waitPath -Force -ErrorAction SilentlyContinue
    }
}

# Ends this runspace's shared hold (or the one -SharedToken names). $true when a file was removed.
function Exit-QuietShared {
    param([string]$LockPath = (Get-QuietLane).Lock, [string]$SharedToken)
    $key = Get-QuietLockKey $LockPath
    $e = if ($global:DcscQuietSharedHeld) { $global:DcscQuietSharedHeld[$key] } else { $null }
    $t = if ($SharedToken) { $SharedToken.Trim() } elseif ($e) { $e.Token } else { $null }
    if (-not $t -or $t -notmatch '^[0-9a-fA-F]{32}$') { return $false }
    $p = Join-Path (Get-QuietSharedDir $LockPath) "$($t.ToLowerInvariant()).lock"
    $h = Get-QuietLockHolder $p
    $removed = $false
    if ($h -and [string]::Equals($h.Token, $t, [StringComparison]::OrdinalIgnoreCase)) {
        Remove-Item -LiteralPath $p -Force -ErrorAction SilentlyContinue
        $removed = -not (Test-Path -LiteralPath $p)
    }
    if ($e -and [string]::Equals($e.Token, $t, [StringComparison]::OrdinalIgnoreCase)) {
        if ($env:DCSC_QUIET_SHARED_TOKEN -eq $e.Token) { $env:DCSC_QUIET_SHARED_TOKEN = $e.PriorEnvToken }
        $global:DcscQuietSharedHeld.Remove($key)
    }
    return $removed
}

# Removes every hold (shared, exclusive, pending) whose holder is process -HolderPid started at its recorded time:
# msvc.cmd's ctest gate after the run (the holds it took for its cmd.exe). Returns the number removed.
function Exit-QuietHoldsOf {
    param([Parameter(Mandatory)][int]$HolderPid, [string]$LockPath = (Get-QuietLane).Lock)
    $start = Get-QuietProcessStart $HolderPid
    Invoke-QuietLaneLocked $LockPath {
        $n = 0
        $files = @($LockPath, (Get-QuietPendingPath $LockPath))
        $dir = Get-QuietSharedDir $LockPath
        if (Test-Path -LiteralPath $dir) { $files += @(Get-ChildItem -LiteralPath $dir -File -ErrorAction SilentlyContinue | ForEach-Object FullName) }
        foreach ($f in $files) {
            $h = Get-QuietLockHolder $f
            if (-not $h -or $h.Pid -ne $HolderPid) { continue }
            if ($start -ne 'unknown' -and $h.Start -and [Math]::Abs(([DateTime]::Parse($start, [Globalization.CultureInfo]::InvariantCulture, [Globalization.DateTimeStyles]::RoundtripKind).ToUniversalTime() - $h.Start).TotalSeconds) -ge 1) { continue }
            Remove-Item -LiteralPath $f -Force -ErrorAction SilentlyContinue
            $n++
        }
        $n
    }
}

# Holds taken for this runspace by Get-BuildJobs and Test-TimingAllowed end with the process (its exit removes them;
# a killed process leaves them stale, and stale holds count for nobody). Exit-QuietAuto ends them earlier.
function Add-QuietAutoHold([string]$Kind, [string]$LockPath, [string]$Owner) {
    if (-not $global:DcscQuietAutoHolds) { $global:DcscQuietAutoHolds = [Collections.Generic.List[object]]::new() }
    $global:DcscQuietAutoHolds.Add(@{ Kind = $Kind; LockPath = $LockPath; Owner = $Owner })
    if (-not $global:DcscQuietAutoExit) {
        $global:DcscQuietAutoExit = $true
        # At the runspace's end: remove each of this runspace's files whose token is still the one it took.
        [void](Register-EngineEvent -SourceIdentifier PowerShell.Exiting -SupportEvent -Action { try {
            foreach ($h in @($global:DcscQuietAutoHolds)) {
                $key = [IO.Path]::GetFullPath($h.LockPath).ToLowerInvariant()
                $e = if ($h.Kind -eq 'Shared') { $global:DcscQuietSharedHeld[$key] } else { $global:DcscQuietLockHeld[$key] }
                if (-not $e) { continue }
                $p = if ($h.Kind -eq 'Shared') { Join-Path (Join-Path (Split-Path -Parent $h.LockPath) 'shared') "$($e.Token).lock" } else { $h.LockPath }
                try { if ((Get-Content -LiteralPath $p -Raw -ErrorAction Stop) -match "token $($e.Token)") { Remove-Item -LiteralPath $p -Force -ErrorAction SilentlyContinue } } catch { }
            }
        } catch { } })
    }
}
function Exit-QuietAuto {
    if (-not $global:DcscQuietAutoHolds) { return }
    foreach ($h in @($global:DcscQuietAutoHolds)) {
        if ($h.Kind -eq 'Shared') { [void](Exit-QuietShared -LockPath $h.LockPath) }
        else { [void](Exit-QuietLock -Owner $h.Owner -LockPath $h.LockPath) }
    }
    $global:DcscQuietAutoHolds.Clear()
}

# Shared or Exclusive for a build or test run: -Mode; else DCSC_QUIET_MODE; else Exclusive when it is a timing run
# ($Timing: ctest labels bench|alone|pacing, a pacing phase) or a *_PERF / *_BENCH switch is set; else Shared.
function Test-QuietTimingSwitch {
    foreach ($e in Get-ChildItem env:) {
        if ($e.Name -match '(?i)_(PERF|BENCH)$' -and $e.Value -and $e.Value -ne '0') { return $true }
    }
    return $false
}
function Get-QuietMode([string]$Mode, [bool]$Timing = $false) {
    foreach ($m in $Mode, $env:DCSC_QUIET_MODE) {
        if ($m -and $m.Trim() -match '^(?i)(shared|exclusive)$') { return (Get-Culture).TextInfo.ToTitleCase($m.Trim().ToLowerInvariant()) }
        if ($m -and $m.Trim()) { throw "Quiet mode '$m' is not Shared or Exclusive." }
    }
    if ($Timing -or (Test-QuietTimingSwitch)) { return 'Exclusive' }
    return 'Shared'
}

# Compile jobs for a build: the logical processors less two (at least 1); when more than one shared hold runs, that
# divided by their number, at least 4 (never more than the undivided count).
function Get-QuietJobCount([int]$Logical = [Environment]::ProcessorCount, [int]$SharedHolds = 1) {
    $base = [Math]::Max(1, $Logical - 2)
    if ($SharedHolds -le 1) { return $base }
    return [Math]::Min($base, [Math]::Max(4, [int][Math]::Floor($base / $SharedHolds)))
}

# Why a build leaves its timing tests (ctest label alone) out now, or $null to run them: the pilot uses the PC
# (pilot-busy.flag) or DCSC_SKIP_TIMING_TESTS=1. The build then runs `ctest -LE alone` only, prints
# Write-TimingTestsSkipped's line and saves no test pass or stamp, as OFXR's pacing phase does.
function Get-TimingSkipReason {
    if (Test-Path -LiteralPath (Get-QuietLane).Busy) { return 'pilot-busy.flag: the pilot is using the PC' }
    if ($env:DCSC_SKIP_TIMING_TESTS -eq '1') { return 'DCSC_SKIP_TIMING_TESTS=1' }
    return $null
}
# A timing run (ctest label alone, A12's re-runs) measures at Normal priority, also in a build started at BelowNormal to
# share the PC (docs/DEVELOPING.md, "Build speed"): the code under test runs inside DCS at Normal or above, and one
# preemption burst at BelowNormal moves a p99 by hundreds of microseconds. Windows hands Idle and BelowNormal down to
# child processes and starts the children of a Normal process at Normal, so raising this pwsh for the length of the run
# is enough for msvc.cmd, ctest and the test programs. The compiles and the other tests keep the caller's priority.
#   $was = Enter-TimingPriority; try { <the timing run> } finally { Exit-TimingPriority $was }
function Enter-TimingPriority {
    try {
        $me = Get-Process -Id $PID; $was = "$($me.PriorityClass)"
        if ($was -in 'Idle', 'BelowNormal') {
            $me.PriorityClass = 'Normal'
            Write-Host "Timing run at Normal priority (this build runs at $was; put back after the run)."
            return $was
        }
    } catch { Write-Host "Timing run: the priority could not be raised ($($_.Exception.Message)); measuring as started." }
    return $null
}
function Exit-TimingPriority([string]$Was) { if ($Was) { try { (Get-Process -Id $PID).PriorityClass = $Was } catch { } } }
# The line every build prints for skipped timing tests; build-release.ps1 refuses a release to publish (-Sign) on it.
function Write-TimingTestsSkipped([string]$Component, [string]$Reason) {
    Write-Host "$Component timing tests (ctest label alone) SKIPPED ($Reason): TIMING TESTS NOT VERIFIED. The other tests ran; no test pass is recorded, so the next build runs them all."
}

# Timing and pacing suites: refused (returns $false with the reason on the host) while the pilot uses the PC; else takes
# the exclusive lock for this process (Enter-QuietLock as -LockOwner / DCSC_LOCK_OWNER, or 'timing'; nothing when the
# caller holds it already) and returns $true. The lock ends with the process (or Exit-QuietAuto). -CheckOnly: only
# waits for someone else's exclusive lock, takes nothing (the old rule; msvc.cmd's gate without a hold uses it).
function Test-TimingAllowed {
    param([string]$What = 'timing suite', [string]$LockOwner, [switch]$CheckOnly)
    $lane = Get-QuietLane
    if (Test-Path -LiteralPath $lane.Busy) {
        Write-Host "$What REFUSED: the pilot is using the PC ($($lane.Busy) exists). Run it once the flag is gone."
        return $false
    }
    if ($CheckOnly) { [void](Wait-QuietLock -What $What -LockOwner $LockOwner -LockPath $lane.Lock) }
    else {
        $owner = Get-QuietWord (Get-CallerLockOwner $LockOwner) 'timing'
        if (-not (Test-QuietLockMine $owner $lane.Lock)) {
            $took = Enter-QuietLock -What $What -Owner $owner -LockPath $lane.Lock
            if ($took) { Add-QuietAutoHold 'Exclusive' $lane.Lock $owner }
        }
    }
    if (Test-Path -LiteralPath $lane.Busy) {
        Write-Host "$What REFUSED: the pilot is using the PC ($($lane.Busy) exists). Run it once the flag is gone."
        if (-not $CheckOnly) { Exit-QuietAuto }
        return $false
    }
    return $true
}
