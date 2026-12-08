#Requires -Version 7
# Tests for scripts/quiet-lock.ps1, scripts/quiet-lock-gate.ps1 and msvc.cmd's ctest gate, on a private lane in TEMP
# (DCSC_QUIET_LOCK / DCSC_PILOT_BUSY): the machine's real lock and flag are never read or written. No build, no GPU.
#   pwsh -NoProfile -File scripts\test-quiet-lock.ps1
$ErrorActionPreference = 'Stop'
$lane = Join-Path ([IO.Path]::GetTempPath()) ("dcsc-quietlock-test-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $lane | Out-Null
$saved = @{}
foreach ($n in 'DCSC_QUIET_LOCK', 'DCSC_PILOT_BUSY', 'DCSC_LOCK_OWNER', 'DCSC_QUIET_WAIT_SEC', 'DCSC_QUIET_POLL_SEC') { $saved[$n] = [Environment]::GetEnvironmentVariable($n) }
$env:DCSC_QUIET_LOCK = Join-Path $lane 'quiet.lock'
$env:DCSC_PILOT_BUSY = Join-Path $lane 'pilot-busy.flag'
Remove-Item Env:DCSC_LOCK_OWNER -ErrorAction SilentlyContinue
$script:fail = 0; $script:pass = 0
function Check([string]$Name, [bool]$Ok) {
    if ($Ok) { $script:pass++ } else { $script:fail++; Write-Host "FAIL $Name" }
}
function Set-Lock([string]$Text) { Set-Content -LiteralPath $env:DCSC_QUIET_LOCK -Value $Text -Encoding utf8 }
function Clear-Lane { Remove-Item -LiteralPath $env:DCSC_QUIET_LOCK, $env:DCSC_PILOT_BUSY -Force -ErrorAction SilentlyContinue }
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
    # Enter waits like Wait-QuietLock: a foreign lock released within the timeout is then taken.
    Set-Lock 'bench-runner, x'
    $job = Start-ThreadJob -ScriptBlock { param($p) Start-Sleep -Seconds 2; Remove-Item -LiteralPath $p -Force } -ArgumentList $env:DCSC_QUIET_LOCK
    $took = Enter-QuietLock -What 'waiter' -Owner 'alpha' -TimeoutSec 30 -PollSec 1
    $job | Wait-Job | Remove-Job
    Check 'enter: waits for a foreign lock, then takes it' ($took -eq $true -and (Get-QuietLockOwner) -eq 'alpha')
    Clear-Lane
    # The scripts that take the lock use these (no hand-rolled take or release left in them)
    $root = Split-Path -Parent $PSScriptRoot
    foreach ($s in 'scripts\cheeky-a1-gpu-gate.ps1', 'tools\bench\copybench\run.ps1', 'tools\bench\evictshare\run.ps1', 'tools\rig\bf.ps1', 'tools\rig\bfloop.ps1', 'tools\rig\run-scenario.ps1', 'native\dcsqvcull\tools\cb_upload_bench\run.ps1') {
        $text = Get-Content -LiteralPath (Join-Path $root $s) -Raw
        Check "$s takes the lock with Enter-QuietLock and releases it with Exit-QuietLock" ($text -match 'Enter-QuietLock' -and $text -match 'Exit-QuietLock' -and $text -notmatch 'Set-Content[^\r\n]*\$lock\b' -and $text -notmatch 'Remove-Item[^\r\n]*\$lock\b' -and $text -notmatch 'Remove-Item[^\r\n]*\$Lock\b')
    }
    Check 'cb_upload_bench: no hard-coded drive path' ((Get-Content -LiteralPath (Join-Path $root 'native\dcsqvcull\tools\cb_upload_bench\run.ps1') -Raw) -notmatch '[A-Za-z]:\\')

    # Test-TimingAllowed
    Clear-Lane
    Check 'quiet lane: timing allowed' (Test-TimingAllowed 't')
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
    $gateAt = $bu.IndexOf('Get-CtestGateCode $testOptions'); $runAt = $bu.IndexOf('& $ctest @testOptions')
    Check 'build-upstream.ps1: gate right before the direct ctest' ($gateAt -gt 0 -and $runAt -gt $gateAt)
    Check 'build-upstream.ps1: no other direct ctest call' (([regex]::Matches($bu, '&\s*\$ctest\b')).Count -eq 1)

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
} finally {
    foreach ($n in $saved.Keys) { [Environment]::SetEnvironmentVariable($n, $saved[$n]) }
    Remove-Item -LiteralPath $lane -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host "quiet-lock tests: $script:pass passed, $script:fail failed"
if ($script:fail) { exit 1 }
