#Requires -Version 7
# Tests for scripts/quiet-lock.ps1, scripts/quiet-lock-gate.ps1 and msvc.cmd's ctest gate, on a private lane in TEMP
# (DCSC_QUIET_LOCK / DCSC_PILOT_BUSY): the machine's real lock and flag are never read or written. No build, no GPU.
#   pwsh -NoProfile -File scripts\test-quiet-lock.ps1
$ErrorActionPreference = 'Stop'
$lane = Join-Path ([IO.Path]::GetTempPath()) ("dcsc-quietlock-test-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $lane | Out-Null
$saved = @{}
foreach ($n in 'DCSC_QUIET_LOCK', 'DCSC_PILOT_BUSY', 'DCSC_LOCK_OWNER', 'DCSC_QUIET_WAIT_SEC', 'DCSC_QUIET_POLL_SEC', 'DCSC_QUIET_LOCK_TOKEN', 'DCSC_QUIET_SHARED_TOKEN', 'DCSC_SHARED_MAX', 'DCSC_QUIET_MODE', 'DCSC_BUILD_JOBS') { $saved[$n] = [Environment]::GetEnvironmentVariable($n) }
# The caller's own settings (its jobs, tokens, limits, mode) must not decide a check: all go for the test and come back at its end.
foreach ($n in $saved.Keys) { Remove-Item "Env:$n" -ErrorAction SilentlyContinue }
$env:DCSC_QUIET_LOCK = Join-Path $lane 'quiet.lock'
$env:DCSC_PILOT_BUSY = Join-Path $lane 'pilot-busy.flag'
$script:fail = 0; $script:pass = 0
function Check([string]$Name, [bool]$Ok) {
    if ($Ok) { $script:pass++ } else { $script:fail++; Write-Host "FAIL $Name" }
}
function Set-Lock([string]$Text) { Set-Content -LiteralPath $env:DCSC_QUIET_LOCK -Value $Text -Encoding utf8 }
function Clear-Lane { Remove-Item -LiteralPath $env:DCSC_QUIET_LOCK, $env:DCSC_PILOT_BUSY, ($env:DCSC_QUIET_LOCK + '.pending'), (Join-Path $lane 'shared') -Recurse -Force -ErrorAction SilentlyContinue }
$gate = Join-Path $PSScriptRoot 'quiet-lock-gate.ps1'
function Invoke-Gate([string[]]$GateArgs) {
    & pwsh -NoProfile -File $gate @GateArgs *> $null
    return $LASTEXITCODE
}
try {
    . (Join-Path $PSScriptRoot 'quiet-lock.ps1')
    . $gate   # functions only (Test-TimingCtest)

    $l = Get-QuietLane
    Check 'lane from DCSC_QUIET_LOCK' ($l.Lock -eq [IO.Path]::GetFullPath($env:DCSC_QUIET_LOCK))
    Check 'busy flag from DCSC_PILOT_BUSY' ($l.Busy -eq [IO.Path]::GetFullPath($env:DCSC_PILOT_BUSY))
    $b = $env:DCSC_PILOT_BUSY; Remove-Item Env:DCSC_PILOT_BUSY
    Check 'busy flag next to the lock by default' ((Get-QuietLane).Busy -eq (Join-Path $lane 'pilot-busy.flag'))
    $env:DCSC_PILOT_BUSY = $b

    # Owner parsing
    Clear-Lane
    Check 'no lock: owner null' ($null -eq (Get-QuietLockOwner))
    Check 'no lock: not foreign' (-not (Test-QuietLockForeign))
    Set-Lock 'bench-runner, OFXR pacing, started 19:40, 30 min'
    Check 'owner = first comma field' ((Get-QuietLockOwner) -eq 'bench-runner')
    Set-Lock 'live-prep block1 started 21:00 90'
    Check 'owner = first word without comma' ((Get-QuietLockOwner) -eq 'live-prep')
    Set-Lock 'release matrix (tools\release-matrix\run-matrix.ps1, pid 1), started 10:00, expected 40 minutes'
    Check 'matrix text: owner release' ((Get-QuietLockOwner) -eq 'release')
    Set-Lock ''
    Check 'empty lock: owner empty' ((Get-QuietLockOwner) -eq '')
    Check 'empty lock: foreign even with an owner' (Test-QuietLockForeign 'x')

    # Foreign or own
    Set-Lock 'bench-runner, OFXR pacing, started 19:40, 30 min'
    Check 'other owner: foreign' (Test-QuietLockForeign)
    Check 'param owner matches: own' (-not (Test-QuietLockForeign 'bench-runner'))
    Check 'case-insensitive owner' (-not (Test-QuietLockForeign 'Bench-Runner'))
    Check 'prefix is not the owner' (Test-QuietLockForeign 'bench')
    $env:DCSC_LOCK_OWNER = 'bench-runner'
    Check 'env owner matches: own' (-not (Test-QuietLockForeign))
    Check 'param wins over env' (Test-QuietLockForeign 'someone-else')
    Remove-Item Env:DCSC_LOCK_OWNER

    # Wait-QuietLock
    Clear-Lane
    Check 'no lock: no wait' ((Wait-QuietLock -What 't' -TimeoutSec 5 -PollSec 1) -eq 0)
    Set-Lock 'bench-runner, x'
    $threw = $false; try { [void](Wait-QuietLock -What 't' -TimeoutSec 0) } catch { $threw = $_.Exception.Message -match 'not started' }
    Check 'foreign lock, timeout 0: throws' $threw
    $env:DCSC_QUIET_WAIT_SEC = '0'
    $threw = $false; try { [void](Wait-QuietLock -What 't') } catch { $threw = $true }
    Check 'DCSC_QUIET_WAIT_SEC=0: throws' $threw
    Remove-Item Env:DCSC_QUIET_WAIT_SEC
    Check 'own lock: no wait' ((Wait-QuietLock -What 't' -LockOwner 'bench-runner' -TimeoutSec 0) -eq 0)
    $job = Start-ThreadJob -ScriptBlock { param($p) Start-Sleep -Seconds 2; Remove-Item -LiteralPath $p -Force } -ArgumentList $env:DCSC_QUIET_LOCK
    $w = Wait-QuietLock -What 't' -TimeoutSec 30 -PollSec 1
    $job | Wait-Job | Remove-Job
    Check 'waits until the lock is released' ($w -ge 1 -and $w -le 10 -and -not (Test-Path -LiteralPath $env:DCSC_QUIET_LOCK))

    # Enter-QuietLock / Exit-QuietLock
    Clear-Lane
    Check 'enter: free lane creates the lock' ((Enter-QuietLock -What 'bench x' -Owner 'alpha' -ExpectedMinutes 7 -TimeoutSec 0) -eq $true)
    $line = (Get-Content -LiteralPath $env:DCSC_QUIET_LOCK -TotalCount 1)
    Check 'enter: one line "<owner>, <what>, started HH:mm, expected N min"' ($line -match '^alpha, bench x, started \d\d:\d\d, expected 7 min$')
    Check 'enter: owner parses back' ((Get-QuietLockOwner) -eq 'alpha')
    Check 'enter: own lock is not taken again (false), file unchanged' ((Enter-QuietLock -What 'other' -Owner 'alpha' -TimeoutSec 0) -eq $false -and (Get-Content -LiteralPath $env:DCSC_QUIET_LOCK -TotalCount 1) -eq $line)
    $threw = $false; try { [void](Enter-QuietLock -What 'bench y' -Owner 'beta' -TimeoutSec 0) } catch { $threw = $_.Exception.Message -match 'not started' }
    Check 'enter: someone else''s lock, timeout 0: throws and leaves it' ($threw -and (Get-QuietLockOwner) -eq 'alpha')
    $env:DCSC_LOCK_OWNER = 'alpha'
    Check 'enter: DCSC_LOCK_OWNER wins over -Owner (own lock, false)' ((Enter-QuietLock -What 'z' -Owner 'beta' -TimeoutSec 0) -eq $false)
    Remove-Item Env:DCSC_LOCK_OWNER
    Check 'exit: another owner does not remove it' ((Exit-QuietLock -Owner 'beta') -eq $false -and (Test-Path -LiteralPath $env:DCSC_QUIET_LOCK))
    Check 'exit: a prefix of the owner does not remove it' ((Exit-QuietLock -Owner 'alph') -eq $false -and (Test-Path -LiteralPath $env:DCSC_QUIET_LOCK))
    Check 'exit: the owner removes it' ((Exit-QuietLock -Owner 'alpha') -eq $true -and -not (Test-Path -LiteralPath $env:DCSC_QUIET_LOCK))
    Check 'exit: no lock is a no-op' ((Exit-QuietLock -Owner 'alpha') -eq $false)
    Set-Lock 'release matrix (x), started 10:00, expected 40 minutes'
    Check 'exit: a hand-written lock of the same first word is removed by that owner only' ((Exit-QuietLock -Owner 'other') -eq $false -and (Exit-QuietLock -Owner 'release') -eq $true)
    Set-Lock ''
    Check 'exit: an empty lock is nobody''s' ((Exit-QuietLock -Owner 'alpha') -eq $false -and (Test-Path -LiteralPath $env:DCSC_QUIET_LOCK))
    Clear-Lane
    $env:DCSC_LOCK_OWNER = 'gamma'
    [void](Enter-QuietLock -What 'w' -Owner 'alpha' -TimeoutSec 0)
    Check 'enter: DCSC_LOCK_OWNER names the lock' ((Get-QuietLockOwner) -eq 'gamma')
    Check 'exit: DCSC_LOCK_OWNER is the owner it checks' ((Exit-QuietLock -Owner 'alpha') -eq $true)
    Remove-Item Env:DCSC_LOCK_OWNER
    $threw = $false; try { [void](Enter-QuietLock -What 'w' -Owner 'two words' -TimeoutSec 0) } catch { $threw = $true }
    Check 'enter: an owner with a space is refused' ($threw -and -not (Test-Path -LiteralPath $env:DCSC_QUIET_LOCK))
    Clear-Lane
    Check 'enter: creates the lane folder' ((Enter-QuietLock -What 'w' -Owner 'alpha' -TimeoutSec 0 -LockPath (Join-Path $lane 'sub\dir\q.lock')) -eq $true -and (Test-Path -LiteralPath (Join-Path $lane 'sub\dir\q.lock')))
    # Atomic: eight jobs race for a free lock, exactly one creates it.
    Clear-Lane
    $racers = 1..8 | ForEach-Object {
        Start-ThreadJob -ArgumentList $_, (Join-Path $PSScriptRoot 'quiet-lock.ps1'), $env:DCSC_QUIET_LOCK -ScriptBlock {
            param($n, $script, $path)
            . $script
            try { Enter-QuietLock -What 'race' -Owner "racer$n" -TimeoutSec 0 -LockPath $path } catch { $false }
        }
    }
    $won = @($racers | Wait-Job | Receive-Job | Where-Object { $_ -eq $true }).Count
    $racers | Remove-Job
    Check 'enter: of eight racers exactly one takes a free lock' ($won -eq 1)
    Clear-Lane
    # Holding is per token (holder line), not per owner name
    Clear-Lane
    Remove-Item Env:DCSC_QUIET_LOCK_TOKEN -ErrorAction SilentlyContinue; $global:DcscQuietLockHeld = @{}
    $qlScript = Join-Path $PSScriptRoot 'quiet-lock.ps1'
    $hold = {
        param($script, $path, $sig, $owner)
        . $script
        $t = Enter-QuietLock -What 'job' -Owner $owner -TimeoutSec 0 -LockPath $path
        "took=$t"
        $n = 0; while (-not (Test-Path -LiteralPath $sig) -and $n -lt 600) { Start-Sleep -Milliseconds 100; $n++ }
        "exit=$(Exit-QuietLock -Owner $owner -LockPath $path)"
    }
    function Wait-Holder { for ($i = 0; $i -lt 300 -and -not (Get-QuietLockHolder); $i++) { Start-Sleep -Milliseconds 100 }; Get-QuietLockHolder }
    Check 'enter: free lane, same runspace' ((Enter-QuietLock -What 'w' -Owner 'alpha' -TimeoutSec 0) -eq $true)
    $lines = @(Get-Content -LiteralPath $env:DCSC_QUIET_LOCK)
    $h = Get-QuietLockHolder
    Check 'enter: two lines, the first unchanged for readers, the second the holder' ($lines.Count -eq 2 -and $lines[0] -match '^alpha, w, started \d\d:\d\d, expected 10 min$' -and $lines[1] -match '^holder pid \d+, process started \S+, token [0-9a-f]{32}$')
    Check 'enter: holder line = this process and the runspace token' ($h.Pid -eq $PID -and $h.Token -eq (Get-QuietLockHeldToken) -and $env:DCSC_QUIET_LOCK_TOKEN -eq $h.Token)
    Check 'enter: same runspace re-entry = false, file unchanged' ((Enter-QuietLock -What 'again' -Owner 'alpha' -TimeoutSec 0) -eq $false -and (Get-QuietLockHolder).Token -eq $h.Token)
    Check 'own tokened lock: not foreign (no name needed)' (-not (Test-QuietLockForeign))
    $threw = $false; try { [void](Enter-QuietLock -What 'x' -Owner 'beta' -TimeoutSec 0) } catch { $threw = $true }
    Check 'enter: another name in the holder runspace still throws' $threw
    Check 'exit: same name, another token does not remove it' ((Exit-QuietLock -Owner 'alpha' -LockToken ([Guid]::NewGuid().ToString('N'))) -eq $false -and (Test-Path -LiteralPath $env:DCSC_QUIET_LOCK))
    Check 'exit: another name with the right token does not remove it' ((Exit-QuietLock -Owner 'beta' -LockToken $h.Token) -eq $false -and (Test-Path -LiteralPath $env:DCSC_QUIET_LOCK))
    # A child process of the holder inherits the token: its builds and gates count as the holder; it never releases it.
    $child = & pwsh -NoProfile -Command ". '$qlScript'; Test-QuietLockForeign; Enter-QuietLock -What c -Owner alpha -TimeoutSec 0; Exit-QuietLock -Owner alpha"
    Check 'child of the holder: not foreign, re-entry false, cannot release' ((@($child) -join ',') -eq 'False,False,False' -and (Get-QuietLockHolder).Token -eq $h.Token)
    Check 'gate: child of the holder, no DCSC_LOCK_OWNER = 0' ((Invoke-Gate @('--test-dir', 'x', '-L', 'alone')) -eq 0)
    $saveTok = $env:DCSC_QUIET_LOCK_TOKEN; $env:DCSC_LOCK_OWNER = 'alpha'; Remove-Item Env:DCSC_QUIET_LOCK_TOKEN
    $other = & pwsh -NoProfile -Command ". '$qlScript'; Test-QuietLockForeign; try { Enter-QuietLock -What c -Owner alpha -TimeoutSec 0 } catch { 'THREW' }; Exit-QuietLock -Owner alpha"
    Check 'another process, same DCSC_LOCK_OWNER, no token: foreign, enter throws, exit false' ((@($other) | Where-Object { $_ -notmatch 'waits' }) -join ',' -eq 'True,THREW,False' -and (Get-QuietLockHolder).Token -eq $h.Token)
    $env:DCSC_QUIET_WAIT_SEC = '0'
    Check 'gate: same DCSC_LOCK_OWNER without the token = 4' ((Invoke-Gate @('--test-dir', 'x')) -eq 4)
    Remove-Item Env:DCSC_QUIET_WAIT_SEC, Env:DCSC_LOCK_OWNER; $env:DCSC_QUIET_LOCK_TOKEN = $saveTok
    # explicit token: another runspace that was given it re-enters
    $tj = Start-ThreadJob -ArgumentList $qlScript, $env:DCSC_QUIET_LOCK, $h.Token -ScriptBlock { param($s, $p, $t) . $s; Enter-QuietLock -What 'x' -Owner 'alpha' -TimeoutSec 0 -LockPath $p -LockToken $t }
    Check 'enter: explicit -LockToken in another runspace = re-entry (false)' (($tj | Wait-Job | Receive-Job) -eq $false)
    $tj | Remove-Job
    Check 'exit: the holder runspace removes it and restores the token variable' ((Exit-QuietLock -Owner 'alpha') -eq $true -and -not (Test-Path -LiteralPath $env:DCSC_QUIET_LOCK) -and -not $env:DCSC_QUIET_LOCK_TOKEN -and -not (Get-QuietLockHeldToken))
    # Two background jobs (separate processes) under the same owner name: only the first holds it.
    Clear-Lane
    $sig = Join-Path $lane 'release.sig'
    $j1 = Start-Job -ScriptBlock $hold -ArgumentList $qlScript, $env:DCSC_QUIET_LOCK, $sig, 'agentx'
    $h1 = Wait-Holder
    $j2 = Start-Job -ArgumentList $qlScript, $env:DCSC_QUIET_LOCK -ScriptBlock { param($s, $p) . $s; Test-QuietLockForeign 'agentx' $p; try { Enter-QuietLock -What 'job2' -Owner 'agentx' -TimeoutSec 0 -LockPath $p } catch { 'THREW' }; Exit-QuietLock -Owner 'agentx' -LockPath $p }
    $r2 = @($j2 | Wait-Job -Timeout 120 | Receive-Job 6> $null) -join ','
    $j2 | Remove-Job -Force
    Check 'two processes, same owner name: the second is foreign, cannot enter, cannot release' ($h1 -and $h1.Pid -ne $PID -and $r2 -eq 'True,THREW,False' -and (Get-QuietLockHolder).Token -eq $h1.Token)
    $env:DCSC_LOCK_OWNER = 'agentx'
    Check 'same name in this process: foreign while another process holds it' (Test-QuietLockForeign)
    Remove-Item Env:DCSC_LOCK_OWNER
    New-Item -ItemType File -Path $sig | Out-Null
    $r1 = @($j1 | Wait-Job -Timeout 120 | Receive-Job) -join ','
    $j1 | Remove-Job -Force
    Check 'two processes: the first took it and released it' ($r1 -eq 'took=True,exit=True' -and -not (Test-Path -LiteralPath $env:DCSC_QUIET_LOCK))
    Remove-Item -LiteralPath $sig -Force
    # Two thread jobs (one process, sibling runspaces; the token variable is shared): only the first holds it.
    $t1 = Start-ThreadJob -ScriptBlock $hold -ArgumentList $qlScript, $env:DCSC_QUIET_LOCK, $sig, 'agentx'
    $h1 = Wait-Holder
    $t2 = Start-ThreadJob -ArgumentList $qlScript, $env:DCSC_QUIET_LOCK -ScriptBlock { param($s, $p) . $s; Test-QuietLockForeign 'agentx' $p; try { Enter-QuietLock -What 'job2' -Owner 'agentx' -TimeoutSec 0 -LockPath $p } catch { 'THREW' }; Exit-QuietLock -Owner 'agentx' -LockPath $p }
    $r2 = @($t2 | Wait-Job -Timeout 60 | Receive-Job 6> $null) -join ','
    $t2 | Remove-Job -Force
    Check 'two thread jobs, same owner name: the second is foreign, cannot enter, cannot release' ($h1 -and $h1.Pid -eq $PID -and $env:DCSC_QUIET_LOCK_TOKEN -eq $h1.Token -and $r2 -eq 'True,THREW,False' -and (Get-QuietLockHolder).Token -eq $h1.Token)
    Check 'thread jobs: exit from this runspace (same name, shared token variable) does not remove it' ((Exit-QuietLock -Owner 'agentx') -eq $false -and (Test-Path -LiteralPath $env:DCSC_QUIET_LOCK))
    New-Item -ItemType File -Path $sig | Out-Null
    $r1 = @($t1 | Wait-Job -Timeout 60 | Receive-Job) -join ','
    $t1 | Remove-Job -Force
    Check 'thread jobs: the first took it and released it' ($r1 -eq 'took=True,exit=True' -and -not (Test-Path -LiteralPath $env:DCSC_QUIET_LOCK))
    Remove-Item -LiteralPath $sig -Force; Remove-Item Env:DCSC_QUIET_LOCK_TOKEN -ErrorAction SilentlyContinue
    # Stale: the holder process is gone, or its PID was reused by a process started at another time
    Clear-Lane
    $dead = Start-Process -FilePath (Get-Process -Id $PID).Path -ArgumentList '-NoProfile', '-Command', 'exit' -PassThru -WindowStyle Hidden
    $dead.WaitForExit()
    $now = [DateTime]::UtcNow.ToString('o')
    Set-Lock "ghost, dead job, started 01:00, expected 5 min`nholder pid $($dead.Id), process started $now, token $([Guid]::NewGuid().ToString('N'))"
    Check 'stale (holder gone): not foreign, no wait' (-not (Test-QuietLockForeign 'someone') -and (Wait-QuietLock -What 't' -TimeoutSec 0) -eq 0)
    Check 'stale (holder gone): enter removes it and takes it' ((Enter-QuietLock -What 'w' -Owner 'beta' -TimeoutSec 0 6> $null) -eq $true -and (Get-QuietLockOwner) -eq 'beta' -and (Get-QuietLockHolder).Pid -eq $PID)
    [void](Exit-QuietLock -Owner 'beta')
    Set-Lock "ghost, reused pid, started 01:00, expected 5 min`nholder pid $PID, process started 2001-01-01T00:00:00.0000000Z, token $([Guid]::NewGuid().ToString('N'))"
    Check 'stale (PID reused): enter takes it' ((Enter-QuietLock -What 'w' -Owner 'beta' -TimeoutSec 0 6> $null) -eq $true -and (Get-QuietLockOwner) -eq 'beta')
    [void](Exit-QuietLock -Owner 'beta')
    $alive = (Get-Process -Id $PID).StartTime.ToUniversalTime().ToString('o')
    Set-Lock "ghost, live, started 01:00, expected 5 min`nholder pid $PID, process started $alive, token $([Guid]::NewGuid().ToString('N'))"
    $threw = $false; try { [void](Enter-QuietLock -What 'w' -Owner 'ghost' -TimeoutSec 0) } catch { $threw = $true }
    Check 'live holder, another token, same name: foreign, enter throws, exit false, lock kept' ((Test-QuietLockForeign 'ghost') -and $threw -and (Exit-QuietLock -Owner 'ghost') -eq $false -and (Get-QuietLockOwner) -eq 'ghost')
    Check 'remove-stale: a live holder''s lock is never removed' ((Remove-StaleQuietLock $env:DCSC_QUIET_LOCK (Get-QuietLockHolder).Token) -eq $false -and (Test-Path -LiteralPath $env:DCSC_QUIET_LOCK))
    Clear-Lane
    # Enter waits like Wait-QuietLock: a foreign lock released within the timeout is then taken.
    Set-Lock 'bench-runner, x'
    $job = Start-ThreadJob -ScriptBlock { param($p) Start-Sleep -Seconds 2; Remove-Item -LiteralPath $p -Force } -ArgumentList $env:DCSC_QUIET_LOCK
    $took = Enter-QuietLock -What 'waiter' -Owner 'alpha' -TimeoutSec 30 -PollSec 1
    $job | Wait-Job | Remove-Job
    Check 'enter: waits for a foreign lock, then takes it' ($took -eq $true -and (Get-QuietLockOwner) -eq 'alpha')
    Clear-Lane
    # The scripts that take the lock use these (no hand-rolled take or release left in them)
    $root = Split-Path -Parent $PSScriptRoot
    foreach ($s in 'scripts\cheeky-a1-gpu-gate.ps1', 'tools\bench\copybench\run.ps1', 'tools\bench\evictshare\run.ps1', 'tools\rig\bf.ps1', 'tools\rig\bfloop.ps1', 'tools\rig\run-scenario.ps1', 'native\dcsqvcull\tools\cb_upload_bench\run.ps1', 'native\dcsqvcull\tools\cb_share_bench\run.ps1') {
        $text = Get-Content -LiteralPath (Join-Path $root $s) -Raw
        Check "$s takes the lock with Enter-QuietLock and releases it with Exit-QuietLock" ($text -match 'Enter-QuietLock' -and $text -match 'Exit-QuietLock' -and $text -notmatch 'Set-Content[^\r\n]*\$lock\b' -and $text -notmatch 'Remove-Item[^\r\n]*\$lock\b' -and $text -notmatch 'Remove-Item[^\r\n]*\$Lock\b')
    }
    Check 'cb_upload_bench: no hard-coded drive path' ((Get-Content -LiteralPath (Join-Path $root 'native\dcsqvcull\tools\cb_upload_bench\run.ps1') -Raw) -notmatch '[A-Za-z]:\\')

    # Test-TimingAllowed
    Clear-Lane
    Check 'quiet lane: timing allowed, and it takes the exclusive lock' ((Test-TimingAllowed 't') -and (Get-QuietLockOwner) -eq 'timing' -and (Get-QuietLockHolder).Pid -eq $PID)
    Check 'timing allowed: a second call in the holder needs nothing new' ((Test-TimingAllowed 't') -and (Get-QuietLockHolder).Token -eq (Get-QuietLockHeldToken))
    Exit-QuietAuto
    Check 'Exit-QuietAuto: the timing lock is released' (-not (Test-Path -LiteralPath $env:DCSC_QUIET_LOCK))
    New-Item -ItemType File -Path $env:DCSC_PILOT_BUSY | Out-Null
    Check 'pilot busy: timing refused' (-not (Test-TimingAllowed 't'))
    Check 'pilot busy: refused even for the lock owner' (-not (Test-TimingAllowed 't' 'bench-runner'))
    Clear-Lane

    # Which ctest runs are timing runs
    Check 'plain ctest: not timing' (-not (Test-TimingCtest @('--test-dir', 'x', '--output-on-failure')))
    Check '-LE bench (exclusion): not timing' (-not (Test-TimingCtest @('-LE', 'bench|^alone$')))
    Check '-L ^alone$: timing' (Test-TimingCtest @('-L', '"^alone$"'))
    Check '-L bench: timing' (Test-TimingCtest @('--test-dir', 'x', '-L', 'bench'))
    Check '--label-regex=pacing: timing' (Test-TimingCtest @('--label-regex=pacing'))
    $env:QV_BBOX_PERF = '1'
    Check 'QV_BBOX_PERF=1: timing' (Test-TimingCtest @('--test-dir', 'x'))
    $env:QV_BBOX_PERF = '0'
    Check 'QV_BBOX_PERF=0: not timing' (-not (Test-TimingCtest @('--test-dir', 'x')))
    Remove-Item Env:QV_BBOX_PERF

    # A plain ctest run is a timing run when a test it would start carries a timing label (CTestTestfile.cmake)
    $td = Join-Path $lane 'ctest-dir'; New-Item -ItemType Directory -Path (Join-Path $td 'sub') -Force | Out-Null
    Set-Content -LiteralPath (Join-Path $td 'CTestTestfile.cmake') -Encoding utf8 -Value @(
        '# CMake generated Testfile', 'add_test("fast" "a.exe")', 'set_tests_properties("fast" PROPERTIES  _BACKTRACE_TRIPLES "x;1;add_test")',
        'add_test([=[timed one]=] "b.exe")', 'set_tests_properties([=[timed one]=] PROPERTIES  LABELS "gpu;alone" TIMEOUT "120" _BACKTRACE_TRIPLES "x")',
        'subdirs("sub")')
    Set-Content -LiteralPath (Join-Path $td 'sub\CTestTestfile.cmake') -Encoding utf8 -Value @(
        'add_test("paced" "c.exe")', 'set_tests_properties("paced" PROPERTIES  LABELS "pacing;alone" _BACKTRACE_TRIPLES "x")',
        'add_test("warp" "d.exe")', 'set_tests_properties("warp" PROPERTIES  LABELS "warp" _BACKTRACE_TRIPLES "x")')
    Check 'labels: plain run lists both timing tests (bracket name, subdirs)' ((@(Get-CtestTimingTests @('--test-dir', $td)) -join ',') -eq 'timed one,paced')
    Check 'labels: plain run is timing' (Test-TimingCtest @('--test-dir', $td, '--output-on-failure'))
    Check 'labels: --test-dir=<dir> form' (Test-TimingCtest @("--test-dir=$td"))
    Check 'labels: -LE alone leaves none' (-not (Test-TimingCtest @('--test-dir', $td, '-LE', 'alone')))
    Check 'labels: -LE "bench|^alone$" (quoted) leaves none' (-not (Test-TimingCtest @('--test-dir', $td, '-LE', '"bench|^alone$"')))
    Check 'labels: -R fast selects no timing test' (-not (Test-TimingCtest @('--test-dir', $td, '-R', 'fast')))
    Check 'labels: -R paced is timing' ((@(Get-CtestTimingTests @('--test-dir', $td, '-R', 'paced')) -join ',') -eq 'paced')
    Check 'labels: -E "timed|paced" leaves none' (-not (Test-TimingCtest @('--test-dir', $td, '-E', 'timed|paced')))
    Check 'labels: -L warp selects no timing test' (-not (Test-TimingCtest @('--test-dir', $td, '-L', 'warp')))
    Check 'labels: -L gpu selects the timed one' ((@(Get-CtestTimingTests @('--test-dir', $td, '-L', 'gpu')) -join ',') -eq 'timed one')
    Check 'labels: -N (list only) is not timing' (-not (Test-TimingCtest @('--test-dir', $td, '-N')))
    Check 'labels: no test file (nothing built) is not timing' (-not (Test-TimingCtest @('--test-dir', (Join-Path $lane 'none'))))
    Check 'labels: mode Exclusive for the plain run, Shared with -LE alone' ((Get-CtestQuietMode @('--test-dir', $td)) -eq 'Exclusive' -and (Get-CtestQuietMode @('--test-dir', $td, '-LE', 'alone')) -eq 'Shared')
    Push-Location $td
    try { Check 'labels: no --test-dir reads the current folder' (Test-TimingCtest @('--output-on-failure')) } finally { Pop-Location }

    # A build's timing tests are left out while the pilot uses the PC or DCSC_SKIP_TIMING_TESTS=1
    $skipSaved = $env:DCSC_SKIP_TIMING_TESTS; Remove-Item Env:DCSC_SKIP_TIMING_TESTS -ErrorAction SilentlyContinue
    try {
        Check 'timing skip: quiet lane runs them' ($null -eq (Get-TimingSkipReason))
        Set-Content -LiteralPath $env:DCSC_PILOT_BUSY -Value 'x'
        Check 'timing skip: pilot-busy.flag' ((Get-TimingSkipReason) -match 'pilot-busy')
        Remove-Item -LiteralPath $env:DCSC_PILOT_BUSY
        $env:DCSC_SKIP_TIMING_TESTS = '1'
        Check 'timing skip: DCSC_SKIP_TIMING_TESTS=1' ((Get-TimingSkipReason) -eq 'DCSC_SKIP_TIMING_TESTS=1')
        $line = (Write-TimingTestsSkipped 'Pupil shift' 'r' 6>&1 | Out-String)
        Check 'timing skip: the line names the suite and TIMING TESTS NOT VERIFIED' ($line -match '^Pupil shift timing tests .*SKIPPED \(r\).*TIMING TESTS NOT VERIFIED')
    } finally { if ($null -eq $skipSaved) { Remove-Item Env:DCSC_SKIP_TIMING_TESTS -ErrorAction SilentlyContinue } else { $env:DCSC_SKIP_TIMING_TESTS = $skipSaved } }
    Clear-Lane

    # Pilot busy: a plain ctest over alone-labelled tests is refused by the gate (3), -LE alone runs (0)
    Set-Content -LiteralPath $env:DCSC_PILOT_BUSY -Value 'x'
    Check 'gate: pilot busy, plain run over alone tests = 3' ((Invoke-Gate @('--test-dir', $td)) -eq 3)
    Check 'gate: pilot busy, -LE alone = 0' ((Invoke-Gate @('--test-dir', $td, '-LE', 'alone')) -eq 0)
    Clear-Lane

    # The gate script and msvc.cmd (exit codes; msvc.cmd stops before the toolset when the gate says no)
    Clear-Lane
    Check 'gate: quiet lane, plain ctest = 0' ((Invoke-Gate @('--test-dir', 'x')) -eq 0)
    New-Item -ItemType File -Path $env:DCSC_PILOT_BUSY | Out-Null
    Check 'gate: pilot busy, plain ctest = 0' ((Invoke-Gate @('--test-dir', 'x')) -eq 0)
    Check 'gate: pilot busy, -L alone = 3' ((Invoke-Gate @('--test-dir', 'x', '-L', '^alone$')) -eq 3)
    Remove-Item -LiteralPath $env:DCSC_PILOT_BUSY
    Set-Lock 'bench-runner, x'
    $env:DCSC_QUIET_WAIT_SEC = '0'
    Check 'gate: foreign lock, no wait = 4' ((Invoke-Gate @('--test-dir', 'x')) -eq 4)
    $env:DCSC_LOCK_OWNER = 'bench-runner'
    Check 'gate: own lock = 0' ((Invoke-Gate @('--test-dir', 'x', '-L', 'alone')) -eq 0)
    Remove-Item Env:DCSC_LOCK_OWNER
    & cmd /d /c "`"$(Join-Path $PSScriptRoot 'msvc.cmd')`" ctest --test-dir x" *> $null
    Check 'msvc.cmd ctest: foreign lock stops it (4)' ($LASTEXITCODE -eq 4)
    Remove-Item Env:DCSC_QUIET_WAIT_SEC
    Clear-Lane
    New-Item -ItemType File -Path $env:DCSC_PILOT_BUSY | Out-Null
    & cmd /d /c "`"$(Join-Path $PSScriptRoot 'msvc.cmd')`" ctest --test-dir x -L bench" *> $null
    Check 'msvc.cmd ctest -L bench: pilot busy stops it (3)' ($LASTEXITCODE -eq 3)
    Clear-Lane

    # Get-CtestGateCode (dot-sourced, as build-upstream.ps1 uses it before its direct ctest): same verdicts
    Clear-Lane
    Check 'gate fn: quiet lane = 0' ((Get-CtestGateCode @('--test-dir', 'x', '-E', '(a|b)')) -eq 0)
    New-Item -ItemType File -Path $env:DCSC_PILOT_BUSY | Out-Null
    Check 'gate fn: pilot busy, -L bench = 3' ((Get-CtestGateCode @('--test-dir', 'x', '-L', 'bench') 6> $null) -eq 3)
    Remove-Item -LiteralPath $env:DCSC_PILOT_BUSY
    Set-Lock 'bench-runner, x'
    $env:DCSC_QUIET_WAIT_SEC = '0'
    Check 'gate fn: foreign lock, no wait = 4' ((Get-CtestGateCode @('--test-dir', 'x') 6> $null) -eq 4)
    $env:DCSC_LOCK_OWNER = 'bench-runner'
    Check 'gate fn: own lock = 0' ((Get-CtestGateCode @('--test-dir', 'x')) -eq 0)
    Remove-Item Env:DCSC_LOCK_OWNER, Env:DCSC_QUIET_WAIT_SEC
    $env:DCSC_QUIET_WAIT_SEC = '3'; $env:DCSC_QUIET_POLL_SEC = '1'
    $job = Start-ThreadJob -ScriptBlock { param($p) Start-Sleep -Milliseconds 1200; Remove-Item -LiteralPath $p } -ArgumentList $env:DCSC_QUIET_LOCK
    Check 'gate fn: waits for a lock released within the timeout = 0' ((Get-CtestGateCode @('--test-dir', 'x') 6> $null) -eq 0)
    $job | Wait-Job | Remove-Job
    Remove-Item Env:DCSC_QUIET_WAIT_SEC, Env:DCSC_QUIET_POLL_SEC
    Clear-Lane
    # build-upstream.ps1: its direct ctest call is gated right before it runs (not only at the build start)
    $bu = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'build-upstream.ps1') -Raw
    $gateAt = $bu.IndexOf('Get-CtestGateCode $runOptions -Hold'); $runAt = $bu.IndexOf('& $ctest @runOptions')
    Check 'build-upstream.ps1: gate right before the direct ctest' ($gateAt -gt 0 -and $runAt -gt $gateAt)
    Check 'build-upstream.ps1: no other direct ctest call' (([regex]::Matches($bu, '&\s*\$ctest\b')).Count -eq 1)
    # The builds that run alone-labelled tests: -LE alone first, the -L alone run left out on a skip reason, no record then
    foreach ($b in 'build-pupil-shift.ps1', 'build-dcsqvcull.ps1', 'build-binaural.ps1', 'build-upstream.ps1') {
        $src = Get-Content -LiteralPath (Join-Path $PSScriptRoot $b) -Raw
        Check "${b}: functional run (-LE alone), then timing run (-L alone) unless Get-TimingSkipReason" (($src.Contains("'-LE', 'alone'") -or $src.Contains('-LE alone')) -and ($src.Contains("'-L', 'alone'") -or $src.Contains('-L alone')) -and $src.Contains('Get-TimingSkipReason') -and $src.Contains('Write-TimingTestsSkipped'))
    }

    # Pupil shift in two calls (build-release.ps1): the functional tests are left out of the second only under the first's
    # run id and inputs, and only the timing run records a pass
    $pupil = (Get-Content -LiteralPath (Join-Path $PSScriptRoot 'build-pupil-shift.ps1') -Raw).Replace("`r`n", "`n")
    $r = & pwsh -NoProfile -Command "try { & '$(Join-Path $PSScriptRoot 'build-pupil-shift.ps1')' -FunctionalOnly; 'NOTHROW' } catch { `$_.Exception.Message }"
    Check 'build-pupil-shift.ps1: -FunctionalOnly without -RunId stops before building' (($r | Select-Object -Last 1) -match '-FunctionalOnly needs -RunId')
    Check 'build-pupil-shift.ps1: the functional stamp holds the run id and the inputs, and is cleared before a run' ($pupil.Contains('$functionalRun = "$RunId $testFingerprint"') -and
        $pupil.Contains('if ($RunId -and -not $FunctionalOnly -and (Test-Path -LiteralPath $functionalStamp) -and (Get-Content -LiteralPath $functionalStamp -Raw).Trim() -eq $functionalRun)') -and
        $pupil.IndexOf('Remove-Item -LiteralPath $functionalStamp') -lt $pupil.IndexOf('-LE alone --parallel'))
    Check 'build-pupil-shift.ps1: the functional call returns before the timing run and the record of a pass' ($pupil.IndexOf('if ($FunctionalOnly) { Write-Host') -gt 0 -and
        $pupil.IndexOf('if ($FunctionalOnly) { Write-Host') -lt $pupil.IndexOf('--no-tests=error -L alone') -and $pupil.IndexOf('if ($FunctionalOnly) { Write-Host') -lt $pupil.IndexOf('Save-NativeTestsPassed'))
    $rel = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'build-release.ps1') -Raw
    Check 'build-release.ps1: both pupil shift calls, one new run id, the second after the first has ended' (([regex]::Matches($rel, 'RunId = \$pupilRun')).Count -eq 2 -and $rel.Contains('$pupilRun = [guid]::NewGuid()') -and
        $rel.IndexOf("'pupil-shift-functional' 'build-pupil-shift.ps1' @{ FunctionalOnly = `$true") -lt $rel.IndexOf("'pupil-shift' 'build-pupil-shift.ps1' @{ RunId"))

    # DcsQvCull in two calls as well (build-release.ps1): its timing run only after the publish and cargo beside the first
    # have ended (they hold no part of the lane, so the exclusive lock does not keep them away)
    $dq = (Get-Content -LiteralPath (Join-Path $PSScriptRoot 'build-dcsqvcull.ps1') -Raw).Replace("`r`n", "`n")
    $r = & pwsh -NoProfile -Command "try { & '$(Join-Path $PSScriptRoot 'build-dcsqvcull.ps1')' -FunctionalOnly; 'NOTHROW' } catch { `$_.Exception.Message }"
    Check 'build-dcsqvcull.ps1: -FunctionalOnly without -RunId stops before building' (($r | Select-Object -Last 1) -match '-FunctionalOnly needs -RunId')
    Check 'build-dcsqvcull.ps1: the functional stamp holds the run id and the inputs, is cleared before a run and written only with the GPU groups run' ($dq.Contains('$functionalRun = "$RunId $testFingerprint"') -and
        $dq.Contains('$functionalPassed = $RunId -and -not $FunctionalOnly -and (Test-Path -LiteralPath $functionalStamp) -and (Get-Content -LiteralPath $functionalStamp -Raw).Trim() -eq $functionalRun') -and
        $dq.IndexOf('Remove-Item -LiteralPath $functionalStamp') -gt 0 -and $dq.IndexOf('Remove-Item -LiteralPath $functionalStamp') -lt $dq.IndexOf('-LE alone @gpuSkip') -and
        $dq.Contains('if ($testExit -eq 0 -and $RunId -and -not $gpuSkip) { Set-Content -LiteralPath $functionalStamp'))
    $dqReturn = $dq.IndexOf('Write-Host "DcsQvCull functional tests passed ($RunId); the timing tests are the second call''s."')
    Check 'build-dcsqvcull.ps1: the functional call returns before the timing run and the record of a pass' ($dqReturn -gt 0 -and
        $dqReturn -lt $dq.IndexOf('--no-tests=error -L alone') -and $dqReturn -lt $dq.IndexOf('Save-NativeTestsPassed') -and $dqReturn -lt $dq.IndexOf("Save-BuildStamp 'dcsqvcull'"))
    $relN = $rel.Replace("`r`n", "`n")
    $dqFirst = $relN.IndexOf("Start-NativeBuild 'dcsqvcull-functional' 'build-dcsqvcull.ps1' @{ FunctionalOnly = `$true; RunId = `$dcsqvRun }")
    $dqSecond = $relN.IndexOf("Start-NativeBuild 'dcsqvcull' 'build-dcsqvcull.ps1' @{ RunId = `$dcsqvRun }")
    $dqWait = if ($dqFirst -ge 0) { $relN.IndexOf('Wait-NativeBuilds $nativeBuilds', $dqFirst) } else { -1 }
    Check 'build-release.ps1: both DcsQvCull calls, one new run id, the second alone after the first and its neighbours have ended' (([regex]::Matches($relN, 'RunId = \$dcsqvRun')).Count -eq 2 -and
        $relN.Contains('$dcsqvRun = [guid]::NewGuid()') -and $dqFirst -gt 0 -and $dqWait -gt $dqFirst -and $dqSecond -gt $dqWait -and
        $relN.IndexOf('Wait-NativeBuilds $nativeBuilds', $dqSecond) -lt $relN.IndexOf("'pupil-shift' 'build-pupil-shift.ps1' @{ RunId", $dqSecond) -and
        -not $relN.Contains("Start-NativeBuild 'dcsqvcull' 'build-dcsqvcull.ps1')"))

    # build-jobs.ps1: Get-BuildJobs waits once for a foreign lock, then counts as usual
    Set-Lock 'bench-runner, x'
    $env:DCSC_QUIET_WAIT_SEC = '0'
    $r = & pwsh -NoProfile -Command ". '$(Join-Path $PSScriptRoot 'build-jobs.ps1')'; try { Get-BuildJobs; 'NOTHROW' } catch { 'THREW' }"
    Check 'Get-BuildJobs: foreign lock, no wait = throws' (($r | Select-Object -Last 1) -eq 'THREW')
    $r = & pwsh -NoProfile -Command "`$LockOwner = 'bench-runner'; . '$(Join-Path $PSScriptRoot 'build-jobs.ps1')'; Get-BuildJobs"
    Check 'Get-BuildJobs: caller owns the lock (-LockOwner) = job count' (($r | Select-Object -Last 1) -match '^\d+$')
    Remove-Item Env:DCSC_QUIET_WAIT_SEC
    Clear-Lane
    $r = & pwsh -NoProfile -Command ". '$(Join-Path $PSScriptRoot 'build-jobs.ps1')'; Get-BuildJobs"
    Check 'Get-BuildJobs: no lock = job count' (($r | Select-Object -Last 1) -match '^\d+$')

    # ---- Two levels: shared holds (compiles, functional tests) and the exclusive lock (timing) -----------------------
    Clear-Lane
    Remove-Item Env:DCSC_QUIET_LOCK_TOKEN, Env:DCSC_QUIET_SHARED_TOKEN, Env:DCSC_LOCK_OWNER, Env:DCSC_SHARED_MAX, Env:DCSC_QUIET_MODE -ErrorAction SilentlyContinue
    $global:DcscQuietLockHeld = @{}; $global:DcscQuietSharedHeld = @{}
    $L = $env:DCSC_QUIET_LOCK
    $sdir = Join-Path $lane 'shared'; $pend = $L + '.pending'
    function Wait-Until([scriptblock]$Cond, [int]$Sec = 30) { for ($i = 0; $i -lt $Sec * 10; $i++) { if (& $Cond) { return $true }; Start-Sleep -Milliseconds 100 }; return [bool](& $Cond) }
    function Wait-Sleep([int]$Sec) { Start-Sleep -Seconds $Sec; $true }
    function Clear-TokenEnv { Remove-Item Env:DCSC_QUIET_LOCK_TOKEN, Env:DCSC_QUIET_SHARED_TOKEN -ErrorAction SilentlyContinue }
    function Get-Live { @(Get-QuietSharedHolds $L -AliveOnly).Count }
    # A holder in its own runspace (a thread job: same PID, its own token) until its signal file appears.
    $sharedJob = {
        param($script, $path, $sig, $timeout)
        . $script
        try { $t = Enter-QuietShared -What "job $(Split-Path -Leaf $sig)" -LockPath $path -TimeoutSec $timeout -PollSec 1 6> $null; "took=$t" } catch { 'THREW'; return }
        "at=$([DateTime]::UtcNow.Ticks)"
        $n = 0; while (-not (Test-Path -LiteralPath $sig) -and $n -lt 1200) { Start-Sleep -Milliseconds 100; $n++ }
        "exit=$(Exit-QuietShared -LockPath $path)"
    }
    $exclJob = {
        param($script, $path, $sig, $owner, $timeout)
        . $script
        try { $t = Enter-QuietLock -What 'timing job' -Owner $owner -LockPath $path -TimeoutSec $timeout -PollSec 1 6> $null; "took=$t" } catch { 'THREW'; return }
        "at=$([DateTime]::UtcNow.Ticks)"
        $n = 0; while (-not (Test-Path -LiteralPath $sig) -and $n -lt 1200) { Start-Sleep -Milliseconds 100; $n++ }
        "exit=$(Exit-QuietLock -Owner $owner -LockPath $path)"
    }
    function Start-Holder([string]$Kind, [string]$Name, [int]$Timeout = 60) {
        $sig = Join-Path $lane "$Name.sig"
        if ($Kind -eq 'shared') { Start-ThreadJob -ScriptBlock $sharedJob -ArgumentList $qlScript, $L, $sig, $Timeout }
        else { Start-ThreadJob -ScriptBlock $exclJob -ArgumentList $qlScript, $L, $sig, $Name, $Timeout }
    }
    function Stop-Holder([string]$Name) { New-Item -ItemType File -Path (Join-Path $lane "$Name.sig") -Force | Out-Null }
    function Get-Out($Job) { @($Job | Wait-Job -Timeout 90 | Receive-Job) }

    # three shared holds at once; the fourth waits
    $s1 = Start-Holder shared s1; $s2 = Start-Holder shared s2; $s3 = Start-Holder shared s3
    Check 'shared: three holds at once (default DCSC_SHARED_MAX 3)' (Wait-Until { (Get-Live) -eq 3 })
    Check 'shared: each hold is its own file with a holder line' (@(Get-ChildItem -LiteralPath $sdir -Filter '*.lock').Count -eq 3 -and @(Get-QuietSharedHolds $L | Where-Object { $_.Line -match '^build, job s\d\.sig \(shared\), started \d\d:\d\d$' }).Count -eq 3)
    Check 'shared: no exclusive file, so the rig readers see a free lock' (-not (Test-Path -LiteralPath $L))
    $threw = $false; try { [void](Enter-QuietShared -What 'fourth' -TimeoutSec 0) } catch { $threw = $_.Exception.Message -match 'shared slot' }
    Check 'shared: the fourth waits (timeout 0: throws, names the slots)' ($threw -and (Get-Live) -eq 3)
    Check 'shared: a wait that ended leaves no waiting file' (@(Get-ChildItem -LiteralPath $sdir -Filter '*.wait').Count -eq 0)
    $s4 = Start-Holder shared s4
    Check 'shared: the fourth registers as waiting' (Wait-Until { @(Get-ChildItem -LiteralPath $sdir -Filter '*.wait').Count -eq 1 })
    Stop-Holder s1
    Check 'shared: a slot freed lets the fourth in' (Wait-Until { (Get-Live) -eq 3 -and @(Get-ChildItem -LiteralPath $sdir -Filter '*.wait').Count -eq 0 -and $s4.State -eq 'Running' -and (@($s4 | Receive-Job -Keep) -contains 'took=True') })
    Check 'shared: the first released its own file' ((Get-Out $s1)[-1] -eq 'exit=True')
    $env:DCSC_SHARED_MAX = '4'
    Check 'DCSC_SHARED_MAX=4: a fourth starts now' ((Enter-QuietShared -What 'fourth' -TimeoutSec 0) -eq $true -and (Get-Live) -eq 4)
    Check 'shared: this runspace again = no second hold (false)' ((Enter-QuietShared -What 'again' -TimeoutSec 0) -eq $false -and (Get-Live) -eq 4)
    Check 'shared: DCSC_QUIET_SHARED_TOKEN set for children' ($env:DCSC_QUIET_SHARED_TOKEN -eq $global:DcscQuietSharedHeld[(Get-QuietLockKey $L)].Token)
    $child = & pwsh -NoProfile -Command ". '$qlScript'; Enter-QuietShared -What child -TimeoutSec 0; @(Get-QuietSharedHolds -AliveOnly).Count"
    Check 'shared: a child process of a holder is inside its hold (false, no fifth file)' ((@($child) -join ',') -eq 'False,4')
    $myShared = $global:DcscQuietSharedHeld[(Get-QuietLockKey $L)].Token
    Check 'shared: exit releases this runspace''s hold and its token variable' ((Exit-QuietShared) -eq $true -and (Get-Live) -eq 3 -and $env:DCSC_QUIET_SHARED_TOKEN -ne $myShared -and -not $global:DcscQuietSharedHeld[(Get-QuietLockKey $L)])
    Remove-Item Env:DCSC_SHARED_MAX
    # Job division: (logical - 2) / active shared holds, at least 4, never above the undivided count
    Check 'jobs: one hold = logical - 2' ((Get-QuietJobCount 16 1) -eq 14 -and (Get-QuietJobCount 16 0) -eq 14 -and (Get-QuietJobCount 2 1) -eq 1)
    Check 'jobs: divided by the holds' ((Get-QuietJobCount 16 2) -eq 7 -and (Get-QuietJobCount 32 3) -eq 10)
    Check 'jobs: at least 4' ((Get-QuietJobCount 16 3) -eq 4 -and (Get-QuietJobCount 16 5) -eq 4)
    Check 'jobs: never above logical - 2 on a small PC' ((Get-QuietJobCount 4 3) -eq 2)
    Stop-Holder s2
    [void](Wait-Until { (Get-Live) -eq 2 })
    Clear-TokenEnv
    $r = & pwsh -NoProfile -Command ". '$(Join-Path $PSScriptRoot 'build-jobs.ps1')'; Get-BuildJobs 6> `$null; @(Get-QuietSharedHolds -AliveOnly).Count"
    Check 'Get-BuildJobs: takes a shared hold and divides the jobs by the holds (2 others + its own)' ((@($r) -join ',') -eq "$(Get-QuietJobCount ([Environment]::ProcessorCount) 3),3")
    Check 'Get-BuildJobs: its hold ends with its process' (Wait-Until { (Get-Live) -eq 2 } 10)
    $env:DCSC_BUILD_JOBS = '5'
    $r = & pwsh -NoProfile -Command ". '$(Join-Path $PSScriptRoot 'build-jobs.ps1')'; Get-BuildJobs"
    Check 'Get-BuildJobs: DCSC_BUILD_JOBS still wins' (($r | Select-Object -Last 1) -eq '5')
    Remove-Item Env:DCSC_BUILD_JOBS

    # Writers first: an exclusive request stops new shared holds and waits for the running ones (s3, s4)
    $e1 = Start-Holder exclusive ex1
    Check 'exclusive request: pending file while shared holds run, no lock yet' ((Wait-Until { Test-Path -LiteralPath $pend }) -and -not (Test-Path -LiteralPath $L))
    $threw = $false; try { [void](Enter-QuietShared -What 'late build' -TimeoutSec 0) } catch { $threw = $_.Exception.Message -match 'exclusive request' }
    Check 'exclusive request pending: a new shared hold does not start' ($threw -and (Get-Live) -eq 2)
    Stop-Holder s3
    Check 'exclusive request: still waits for the last shared hold' ((Wait-Until { (Get-Live) -eq 1 }) -and (Wait-Sleep 2) -and -not (Test-Path -LiteralPath $L))
    Stop-Holder s4
    Check 'exclusive request: takes the lock once the shared holds ended, pending gone' ((Wait-Until { Test-Path -LiteralPath $L }) -and (Get-QuietLockOwner) -eq 'ex1' -and -not (Test-Path -LiteralPath $pend))
    Check 'shared holders released their files' ((Get-Out $s2)[-1] -eq 'exit=True' -and (Get-Out $s3)[-1] -eq 'exit=True' -and (Get-Out $s4)[-1] -eq 'exit=True')
    $threw = $false; try { [void](Enter-QuietShared -What 'build' -TimeoutSec 0) } catch { $threw = $true }
    $threw2 = $false; try { [void](Enter-QuietLock -What 'other timing' -Owner 'other' -TimeoutSec 0) } catch { $threw2 = $true }
    Check 'exclusive held: no shared hold and no other exclusive lock' ($threw -and $threw2 -and (Get-Live) -eq 0 -and (Get-QuietLockOwner) -eq 'ex1' -and -not (Test-Path -LiteralPath $pend))
    $env:DCSC_QUIET_WAIT_SEC = '0'; Clear-TokenEnv
    Check 'exclusive held: the msvc.cmd gate refuses a plain ctest (4)' ((Invoke-Gate @('--dcsc-hold', '--test-dir', 'x')) -eq 4)
    Remove-Item Env:DCSC_QUIET_WAIT_SEC
    Stop-Holder ex1
    Check 'exclusive: released by its holder' ((Get-Out $e1)[-1] -eq 'exit=True' -and -not (Test-Path -LiteralPath $L))
    Clear-Lane; Clear-TokenEnv
    # Inside the exclusive lock: shared requests need nothing (own token, a child with the token, a hand-written lock by name)
    [void](Enter-QuietLock -What 'timing' -Owner 'alpha' -TimeoutSec 0)
    Check 'own exclusive: Enter-QuietShared = false, no shared file' ((Enter-QuietShared -What 'b' -TimeoutSec 0) -eq $false -and @(Get-ChildItem -LiteralPath $sdir -ErrorAction SilentlyContinue).Count -eq 0)
    $child = & pwsh -NoProfile -Command ". '$qlScript'; Enter-QuietShared -What child -TimeoutSec 0; @(Get-QuietSharedHolds).Count"
    Check 'own exclusive: a child process (token) needs no shared hold' ((@($child) -join ',') -eq 'False,0')
    Check 'own exclusive: gate --dcsc-hold for the holder''s child = 0, nothing taken' ((Invoke-Gate @('--dcsc-hold', '--test-dir', 'x', '-L', 'alone')) -eq 0 -and (Get-Live) -eq 0 -and (Get-QuietLockHolder).Pid -eq $PID)
    [void](Exit-QuietLock -Owner 'alpha')
    Set-Lock 'bench-runner, OFXR pacing, started 19:40, 30 min'
    $threw = $false; try { [void](Enter-QuietShared -What 'b' -TimeoutSec 0) } catch { $threw = $true }
    Check 'hand-written exclusive lock: shared waits' $threw
    Check 'hand-written exclusive lock, DCSC_LOCK_OWNER / -LockOwner of its owner: inside it (false)' ((Enter-QuietShared -What 'b' -TimeoutSec 0 -LockOwner 'bench-runner') -eq $false -and (Get-Live) -eq 0)
    $r = & pwsh -NoProfile -Command "`$LockOwner = 'bench-runner'; . '$(Join-Path $PSScriptRoot 'build-jobs.ps1')'; Get-BuildJobs; @(Get-QuietSharedHolds).Count"
    Check 'Get-BuildJobs under a hand-written lock of its -LockOwner: full job count, no shared hold' ((@($r) -join ',') -eq "$(Get-QuietJobCount ([Environment]::ProcessorCount) 1),0")
    Clear-Lane
    # Upgrade: a shared holder that asks for the exclusive lock gives its shared hold up first (no self-deadlock)
    [void](Enter-QuietShared -What 'build' -TimeoutSec 0)
    Check 'upgrade: shared hold -> exclusive lock at once, shared file gone' ((Enter-QuietLock -What 'pacing' -Owner 'up' -TimeoutSec 0 6> $null) -eq $true -and (Get-Live) -eq 0 -and -not $global:DcscQuietSharedHeld[(Get-QuietLockKey $L)])
    [void](Exit-QuietLock -Owner 'up')
    [void](Enter-QuietShared -What 'build' -TimeoutSec 0)
    $child = & pwsh -NoProfile -Command ". '$qlScript'; Enter-QuietLock -What c -Owner kid -TimeoutSec 0 6> `$null; @(Get-QuietSharedHolds).Count; Exit-QuietLock -Owner kid"
    Check 'upgrade from a child process: the inherited shared hold is given up, the child takes exclusive' ((@($child) -join ',') -eq 'True,0,True')
    Check 'upgrade: the parent''s next shared request takes a new hold' ((Enter-QuietShared -What 'build again' -TimeoutSec 0) -eq $true -and (Get-Live) -eq 1)
    [void](Exit-QuietShared)
    Clear-Lane
    # No starvation the other way: a shared requester already waiting goes before a later exclusive request
    Clear-TokenEnv; Set-Lock 'bench-runner, x'
    $w = Start-Holder shared w1
    [void](Wait-Until { @(Get-ChildItem -LiteralPath $sdir -Filter '*.wait' -ErrorAction SilentlyContinue).Count -eq 1 })
    Start-Sleep -Milliseconds 200
    $e2 = Start-Holder exclusive ex2
    Start-Sleep -Seconds 2
    Check 'fairness: a later exclusive request does not jump the waiting build (no pending file)' (-not (Test-Path -LiteralPath $pend))
    Remove-Item -LiteralPath $L
    Check 'fairness: the waiting build gets in, then the exclusive request is pending' ((Wait-Until { (Get-Live) -eq 1 }) -and (Wait-Until { Test-Path -LiteralPath $pend }) -and -not (Test-Path -LiteralPath $L))
    Stop-Holder w1
    Check 'fairness: then the exclusive request takes the lock' (Wait-Until { (Get-QuietLockOwner) -eq 'ex2' })
    $ow = Get-Out $w; Stop-Holder ex2; $oe = Get-Out $e2
    $tw = [long](($ow | Where-Object { $_ -like 'at=*' }) -replace 'at=', ''); $te = [long](($oe | Where-Object { $_ -like 'at=*' }) -replace 'at=', '')
    Check 'fairness: order build then timing, both released' ($tw -gt 0 -and $te -gt $tw -and $ow[-1] -eq 'exit=True' -and $oe[-1] -eq 'exit=True' -and -not (Test-Path -LiteralPath $L))
    Clear-Lane
    # Stale files: a dead holder's shared hold, pending request or waiting file never blocks anyone
    $dead = Start-Process -FilePath (Get-Process -Id $PID).Path -ArgumentList '-NoProfile', '-Command', 'exit' -PassThru -WindowStyle Hidden
    $dead.WaitForExit()
    New-Item -ItemType Directory -Path $sdir -Force | Out-Null
    $deadLine = "holder pid $($dead.Id), process started $([DateTime]::UtcNow.ToString('o')), token "
    Set-Content -LiteralPath (Join-Path $sdir 'a.lock') -Value "ghost, build (shared)`n$deadLine$([Guid]::NewGuid().ToString('N'))"
    Check 'stale shared hold: not counted' ((Get-Live) -eq 0 -and @(Get-QuietSharedHolds $L).Count -eq 1)
    Check 'stale shared hold: exclusive does not wait for it and removes it' ((Enter-QuietLock -What 't' -Owner 'alpha' -TimeoutSec 0) -eq $true -and -not (Test-Path -LiteralPath (Join-Path $sdir 'a.lock')))
    [void](Exit-QuietLock -Owner 'alpha')
    Set-Content -LiteralPath $pend -Value "ghost, timing (waiting)`n$deadLine$([Guid]::NewGuid().ToString('N'))`npoll 20 s"
    Check 'stale pending request: shared starts and removes it' ((Enter-QuietShared -What 'b' -TimeoutSec 0) -eq $true -and -not (Test-Path -LiteralPath $pend))
    [void](Exit-QuietShared)
    $alive = (Get-Process -Id $PID).StartTime.ToUniversalTime().ToString('o')
    Set-Content -LiteralPath $pend -Value "ghost, timing (waiting)`nholder pid $PID, process started $alive, token $([Guid]::NewGuid().ToString('N'))`npoll 1 s"
    $threw = $false; try { [void](Enter-QuietShared -What 'b' -TimeoutSec 0) } catch { $threw = $true }
    Check 'current pending request (live, touched): shared waits' $threw
    [IO.File]::SetLastWriteTimeUtc($pend, [DateTime]::UtcNow.AddMinutes(-5))
    Check 'pending request not touched for 3 polls + 30 s (stuck requester): shared starts' ((Enter-QuietShared -What 'b' -TimeoutSec 0) -eq $true -and -not (Test-Path -LiteralPath $pend))
    [void](Exit-QuietShared)
    $wf = Join-Path $sdir 'w.wait'
    Set-Content -LiteralPath $wf -Value "ghost, build (waiting)`nholder pid $PID, process started $alive, token $([Guid]::NewGuid().ToString('N'))`npoll 1 s"
    [IO.File]::SetLastWriteTimeUtc($wf, [DateTime]::UtcNow.AddMinutes(-5))
    Check 'stale waiting file: an exclusive request does not wait for it' ((Enter-QuietLock -What 't' -Owner 'alpha' -TimeoutSec 0) -eq $true -and -not (Test-Path -LiteralPath $wf))
    [void](Exit-QuietLock -Owner 'alpha')
    $j = Start-ThreadJob -ArgumentList $qlScript, $L -ScriptBlock { param($s, $p) . $s; $null = Enter-QuietShared -What 'x' -LockPath $p -TimeoutSec 0; 'held' }
    [void]($j | Wait-Job | Receive-Job); $j | Remove-Job
    Check 'a shared hold of a live process stays counted' ((Get-Live) -eq 1)
    Remove-Item -LiteralPath $sdir -Recurse -Force
    Clear-Lane

    Clear-TokenEnv
    # Classification (msvc.cmd's gate and build-jobs.ps1)
    Check 'mode: plain ctest = Shared' ((Get-CtestQuietMode @('--test-dir', 'x', '--output-on-failure')) -eq 'Shared')
    Check 'mode: -LE bench|^alone$ (exclusion) = Shared' ((Get-CtestQuietMode @('-LE', '"bench|^alone$"', '-E', 'tray')) -eq 'Shared')
    Check 'mode: -L bench / ^alone$ / --label-regex=pacing = Exclusive' ((Get-CtestQuietMode @('-L', 'bench')) -eq 'Exclusive' -and (Get-CtestQuietMode @('-L', '"^alone$"')) -eq 'Exclusive' -and (Get-CtestQuietMode @('--label-regex=pacing')) -eq 'Exclusive')
    $env:PUPIL_SHIFT_BENCH = '1'
    Check 'mode: a *_BENCH switch = Exclusive (ctest and build)' ((Get-CtestQuietMode @('--test-dir', 'x')) -eq 'Exclusive' -and (Get-QuietMode '') -eq 'Exclusive')
    Check 'mode: an explicit Shared wins over the switch' ((Get-QuietMode 'Shared') -eq 'Shared')
    Remove-Item Env:PUPIL_SHIFT_BENCH
    $env:DCSC_QUIET_MODE = 'exclusive'
    Check 'mode: DCSC_QUIET_MODE=exclusive makes a plain ctest Exclusive' ((Get-CtestQuietMode @('--test-dir', 'x')) -eq 'Exclusive')
    $env:DCSC_QUIET_MODE = 'Shared'
    Check 'mode: DCSC_QUIET_MODE=Shared makes -L alone Shared' ((Get-CtestQuietMode @('-L', 'alone')) -eq 'Shared')
    $env:DCSC_QUIET_MODE = 'quiet'
    $threw = $false; try { [void](Get-QuietMode '') } catch { $threw = $true }
    Check 'mode: an unknown DCSC_QUIET_MODE is refused' $threw
    Remove-Item Env:DCSC_QUIET_MODE
    Check 'mode: plain build = Shared' ((Get-QuietMode '') -eq 'Shared')
    $r = & pwsh -NoProfile -Command "`$QuietMode = 'Exclusive'; . '$(Join-Path $PSScriptRoot 'build-jobs.ps1')'; Get-BuildJobs 6> `$null; (Get-QuietLockHolder).Pid -eq `$PID; @(Get-QuietSharedHolds).Count"
    Check 'Get-BuildJobs, $QuietMode Exclusive: takes the exclusive lock, full job count, no shared hold' ((@($r) -join ',') -eq "$(Get-QuietJobCount ([Environment]::ProcessorCount) 1),True,0")
    Clear-Lane

    # msvc.cmd's gate with a hold: shared or exclusive for its parent (cmd.exe), released by --dcsc-release
    Check 'gate --dcsc-hold plain ctest: 0, a shared hold for the parent' ((Invoke-Gate @('--dcsc-hold', '--test-dir', 'x')) -eq 0 -and @(Get-QuietSharedHolds $L -AliveOnly | Where-Object { $_.Pid -eq $PID }).Count -eq 1 -and -not (Test-Path -LiteralPath $L))
    Check 'gate --dcsc-release: the parent''s hold is gone' ((Invoke-Gate @('--dcsc-release')) -eq 0 -and (Get-Live) -eq 0)
    Check 'gate --dcsc-hold -L alone: 0, the exclusive lock for the parent' ((Invoke-Gate @('--dcsc-hold', '--test-dir', 'x', '-L', 'alone')) -eq 0 -and (Get-QuietLockHolder).Pid -eq $PID -and (Get-QuietLockOwner) -eq 'ctest' -and (Get-Live) -eq 0)
    Check 'gate --dcsc-release: the parent''s exclusive lock is gone' ((Invoke-Gate @('--dcsc-release')) -eq 0 -and -not (Test-Path -LiteralPath $L))
    New-Item -ItemType File -Path $env:DCSC_PILOT_BUSY | Out-Null
    Check 'gate --dcsc-hold -L bench, pilot busy: 3, nothing taken' ((Invoke-Gate @('--dcsc-hold', '-L', 'bench')) -eq 3 -and -not (Test-Path -LiteralPath $L))
    Check 'gate --dcsc-hold plain ctest, pilot busy: 0 (functional tests run)' ((Invoke-Gate @('--dcsc-hold', '--test-dir', 'x')) -eq 0)
    [void](Invoke-Gate @('--dcsc-release'))
    Remove-Item -LiteralPath $env:DCSC_PILOT_BUSY
    $env:DCSC_SHARED_MAX = '1'; $env:DCSC_QUIET_WAIT_SEC = '0'
    $j = Start-Holder shared full1
    [void](Wait-Until { (Get-Live) -eq 1 }); Clear-TokenEnv
    Check 'gate --dcsc-hold, shared slots full, no wait: 4' ((Invoke-Gate @('--dcsc-hold', '--test-dir', 'x')) -eq 4)
    Stop-Holder full1; [void](Get-Out $j)
    Remove-Item Env:DCSC_SHARED_MAX, Env:DCSC_QUIET_WAIT_SEC
    Clear-Lane
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    Clear-TokenEnv
    if (Test-Path -LiteralPath $vswhere) {
        & cmd /d /c "`"$(Join-Path $PSScriptRoot 'msvc.cmd')`" ctest --version" *> $null
        Check 'msvc.cmd ctest --version: runs, and its hold is released after the run' ($LASTEXITCODE -eq 0 -and (Get-Live) -eq 0 -and @(Get-ChildItem -LiteralPath $sdir -ErrorAction SilentlyContinue).Count -eq 0 -and -not (Test-Path -LiteralPath $L))
    } else { Write-Host 'SKIP msvc.cmd ctest --version (no Visual Studio Installer)' }
    Get-Job | Remove-Job -Force
    Clear-Lane
} finally {
    foreach ($n in $saved.Keys) { [Environment]::SetEnvironmentVariable($n, $saved[$n]) }
    Remove-Item -LiteralPath $lane -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host "quiet-lock tests: $script:pass passed, $script:fail failed"
if ($script:fail) { exit 1 }
