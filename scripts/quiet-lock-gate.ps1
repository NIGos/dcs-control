#Requires -Version 7
# The gate msvc.cmd runs before every `ctest` it starts (scripts/quiet-lock.ps1 has the rules):
#   - a timing run (ctest with a label bench, alone or pacing (-L), or a *_PERF=1 / *_BENCH=1 switch in the
#     environment: QV_BBOX_PERF=1, QV_GAP_W2_PERF=1, ...) is refused while the pilot uses the PC (pilot-busy.flag) and
#     otherwise needs the EXCLUSIVE quiet lock; any other ctest (functional, WARP, GPU correctness) a SHARED hold.
#     DCSC_QUIET_MODE=Shared|Exclusive overrides the choice. Inside the caller's own exclusive lock (its token, or
#     DCSC_LOCK_OWNER for a lock written by hand) or shared hold nothing more is taken.
#   - --dcsc-hold (msvc.cmd): takes that hold for the cmd.exe that runs msvc.cmd (the gate's parent), so it lasts the
#     ctest run; msvc.cmd ends it after the run with --dcsc-release (and a killed cmd leaves only a stale hold).
#     Without --dcsc-hold the gate only waits for someone else's exclusive lock and takes nothing.
# Exit 0 = go, 3 = refused (pilot busy), 4 = the lock was not released in time.
#   pwsh -NoProfile -File scripts\quiet-lock-gate.ps1 [--dcsc-hold] <ctest arguments...>
#   pwsh -NoProfile -File scripts\quiet-lock-gate.ps1 --dcsc-release
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'quiet-lock.ps1')

# The value of a ctest option in these arguments ('-R x', '--tests-regex x' or '--tests-regex=x'), quotes removed, or $null.
function Get-CtestOption([string[]]$Arguments, [string[]]$Names) {
    for ($i = 0; $i -lt $Arguments.Count; $i++) {
        $a = $Arguments[$i]
        foreach ($n in $Names) {
            if ($a -ceq $n -and $i + 1 -lt $Arguments.Count) { return $Arguments[$i + 1].Trim('"') }
            if ($n.StartsWith('--') -and $a.StartsWith("$n=")) { return $a.Substring($n.Length + 1).Trim('"') }
        }
    }
    return $null
}

# The tests a ctest run would start that carry a timing label (bench, alone or pacing): read from the test folder's
# CTestTestfile.cmake files (--test-dir, else the current folder, and their subdirs), filtered by the run's -R, -E, -L
# and -LE. Empty when the folder has no test file yet (nothing built) or the run only lists tests (-N).
function Get-CtestTimingTests([string[]]$Arguments) {
    if ($Arguments | Where-Object { $_ -in '-N', '--show-only' -or $_ -like '--show-only=*' }) { return @() }
    $dir = Get-CtestOption $Arguments @('--test-dir')
    if (-not $dir) { $dir = (Get-Location).Path }
    $labels = @{}; $names = [Collections.Generic.List[string]]::new()
    $name = '(?:\[=\[(?<n>.*?)\]=\]|"(?<n>[^"]*)"|(?<n>[^\s")]+))'
    $todo = [Collections.Generic.Queue[string]]::new(); $todo.Enqueue([IO.Path]::GetFullPath($dir))
    $seen = 0
    while ($todo.Count -and $seen -lt 500) {
        $d = $todo.Dequeue(); $seen++
        $file = Join-Path $d 'CTestTestfile.cmake'
        if (-not (Test-Path -LiteralPath $file)) { continue }
        foreach ($line in [IO.File]::ReadLines($file)) {
            if ($line -match "^\s*add_test\(\s*$name") { $names.Add($Matches.n) }
            elseif ($line -match "^\s*set_tests_properties\(\s*$name\s+PROPERTIES\b.*?\sLABELS\s+`"(?<l>[^`"]*)`"") { $labels[$Matches.n] = @($Matches.l -split ';') }
            elseif ($line -match '^\s*subdirs\(\s*"?(?<s>[^")]+)"?\s*\)') { $todo.Enqueue([IO.Path]::GetFullPath((Join-Path $d $Matches.s))) }
        }
    }
    $include = Get-CtestOption $Arguments @('-R', '--tests-regex'); $exclude = Get-CtestOption $Arguments @('-E', '--exclude-regex')
    $labelIn = Get-CtestOption $Arguments @('-L', '--label-regex'); $labelOut = Get-CtestOption $Arguments @('-LE', '--label-exclude')
    @(foreach ($n in @($names | Select-Object -Unique)) {   # multi-config generators list a test once per configuration
        $l = @($labels[$n] | Where-Object { $_ })
        if (-not @($l | Where-Object { $_ -match '^(bench|alone|pacing)$' }).Count) { continue }
        if ($include -and $n -notmatch $include) { continue }
        if ($exclude -and $n -match $exclude) { continue }
        if ($labelIn -and -not @($l | Where-Object { $_ -match $labelIn }).Count) { continue }
        if ($labelOut -and @($l | Where-Object { $_ -match $labelOut }).Count) { continue }
        $n
    })
}

# $true when this ctest run is a timing run: a label bench, alone or pacing asked for (-L), a test it would start
# carries one of those labels (Get-CtestTimingTests), or a *_PERF / *_BENCH switch is set in the environment.
function Test-TimingCtest([string[]]$Arguments) {
    $label = Get-CtestOption $Arguments @('-L', '--label-regex')
    if ($label -and $label -match '(?i)bench|alone|pacing') { return $true }
    if (@(Get-CtestTimingTests $Arguments).Count) { return $true }
    return (Test-QuietTimingSwitch)
}

# Shared or Exclusive for one ctest run (DCSC_QUIET_MODE wins, then Test-TimingCtest).
function Get-CtestQuietMode([string[]]$Arguments) { Get-QuietMode '' (Test-TimingCtest @($Arguments)) }

# The gate's verdict for one ctest run: 0 = go, 3 = refused (pilot busy), 4 = the lock was not released in time.
# -Hold takes the run's hold for -HolderPid (default this process): scripts that start ctest themselves
# (build-upstream.ps1, which cannot go through msvc.cmd) dot-source this file and call it with -Hold right before each
# ctest, so the run holds the lane for as long as their process does.
function Get-CtestGateCode([string[]]$CtestArguments, [switch]$Hold, [int]$HolderPid = $PID) {
    $what = 'ctest ' + (($CtestArguments | Select-Object -First 6) -join ' ')
    $lane = Get-QuietLane
    if ((Get-CtestQuietMode @($CtestArguments)) -eq 'Exclusive') {
        if (-not $Hold) {
            try { if (-not (Test-TimingAllowed $what -CheckOnly)) { return 3 } } catch { Write-Host $_.Exception.Message; return 4 }
            return 0
        }
        if (Test-Path -LiteralPath $lane.Busy) { Write-Host "$what REFUSED: the pilot is using the PC ($($lane.Busy) exists). Run it once the flag is gone."; return 3 }
        if (Test-QuietLockMine '' $lane.Lock) { return 0 }   # inside the caller's own exclusive lock
        $owner = Get-QuietWord (Get-CallerLockOwner '') 'ctest'
        $took = $false
        try { $took = Enter-QuietLock -What $what -Owner $owner -LockPath $lane.Lock -HolderPid $HolderPid } catch { Write-Host $_.Exception.Message; return 4 }
        if (Test-Path -LiteralPath $lane.Busy) {
            Write-Host "$what REFUSED: the pilot is using the PC ($($lane.Busy) exists). Run it once the flag is gone."
            if ($took) { [void](Exit-QuietLock -Owner $owner -LockPath $lane.Lock) }
            return 3
        }
        if ($took -and $HolderPid -eq $PID) { Add-QuietAutoHold 'Exclusive' $lane.Lock $owner }
    } elseif ($Hold) {
        try { $took = Enter-QuietShared -What $what -LockPath $lane.Lock -HolderPid $HolderPid } catch { Write-Host $_.Exception.Message; return 4 }
        if ($took -and $HolderPid -eq $PID) { Add-QuietAutoHold 'Shared' $lane.Lock '' }
    } else {
        try { [void](Wait-QuietLock -What $what) } catch { Write-Host $_.Exception.Message; return 4 }
    }
    return 0
}

if ($MyInvocation.InvocationName -eq '.') { return }   # dot-sourced: functions only
$gateArgs = @($args)
$parent = (Get-Process -Id $PID).Parent
$parentPid = if ($parent) { $parent.Id } else { $PID }
if ($gateArgs.Count -and $gateArgs[0] -eq '--dcsc-release') {
    try { [void](Exit-QuietHoldsOf -HolderPid $parentPid) } catch { Write-Host $_.Exception.Message }
    exit 0
}
if ($gateArgs.Count -and $gateArgs[0] -eq '--dcsc-hold') {
    exit (Get-CtestGateCode @($gateArgs | Select-Object -Skip 1) -Hold -HolderPid $parentPid)
}
exit (Get-CtestGateCode $gateArgs)
