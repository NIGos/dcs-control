# The native build scripts of a release as jobs side by side (scripts/build-release.ps1 and known-components.ps1
# dot-source this; tested by scripts/test-native-suites.ps1).
#   $builds = @((Start-NativeBuild 'dcsqvcull-functional' 'build-dcsqvcull.ps1' @{ FunctionalOnly = $true; RunId = $id }), ...)
#   $failed = @(Wait-NativeBuilds $builds)                 # waits for all of them; nothing when all passed
#   if ($failed.Count) { throw (Get-NativeFailureReport $failed) }
# Each one runs in a PowerShell process of its own (they set and read environment variables, so not two threads of one)
# and writes its whole output to artifacts/native/<name>-release.log.
# -Environment: variables of that process alone, for example @{ DCSC_FORCE_TESTS = '1' }.
function Start-NativeBuild([string]$Name, [string]$Script, [hashtable]$Arguments = @{}, [hashtable]$Environment = @{}) {
    $log = Join-Path (Split-Path -Parent $PSScriptRoot) "artifacts/native/$Name-release.log"
    New-Item -ItemType Directory -Path (Split-Path -Parent $log) -Force | Out-Null
    $previous = @{}
    foreach ($key in $Environment.Keys) { $previous[$key] = [Environment]::GetEnvironmentVariable($key); [Environment]::SetEnvironmentVariable($key, $Environment[$key]) }
    try {
        $job = Start-Job -Name $Name -ArgumentList (Join-Path $PSScriptRoot $Script), $log, $Arguments -ScriptBlock {
            param([string]$Script, [string]$Log, [hashtable]$Arguments)
            $ErrorActionPreference = 'Stop'
            try { & $Script @Arguments *>&1 | ForEach-Object { "$_" } | Out-File -LiteralPath $Log -Encoding utf8 }
            catch { "FAILED: $($_.Exception.Message)" | Out-File -LiteralPath $Log -Append -Encoding utf8; throw }
        }
    } finally { foreach ($key in $previous.Keys) { [Environment]::SetEnvironmentVariable($key, $previous[$key] ?? [NullString]::Value) } }
    [pscustomobject]@{ Name = $Name; Job = $job; Log = $log }
}
# Waits until every one has ended, prints each one's log when it does (a failure at once, in red) and returns those that
# failed as { Name; Why }. One failure does not stop the others: their tests go on, and what passes is recorded
# (scripts/test-cache.ps1), so the next build repeats only what failed. While they run, a line every 30 s says which are
# still going and the last line of each log.
function Wait-NativeBuilds([object[]]$Builds) {
    $pending = [Collections.Generic.List[object]]::new(); foreach ($build in $Builds) { $pending.Add($build) }
    $waited = [Diagnostics.Stopwatch]::StartNew()
    while ($pending.Count) {
        if (-not (Wait-Job -Job @($pending.Job) -Any -Timeout 30)) {
            foreach ($build in $pending) {
                $last = try { @(Get-Content -LiteralPath $build.Log -Tail 5 -ErrorAction Stop | Where-Object { "$_".Trim() })[-1] } catch { $null }
                Write-Host ("[{0:hh\:mm\:ss}] {1} running: {2}" -f $waited.Elapsed, $build.Name, $(if ($last) { "$last".Trim() } else { '(no output yet)' }))
            }
            continue
        }
        foreach ($build in @($pending | Where-Object { $_.Job.State -notin 'Running', 'NotStarted' })) {
            [void]$pending.Remove($build)
            Write-Host "----- $($build.Name) ($($build.Log)) -----"
            $lines = @(Get-Content -LiteralPath $build.Log -ErrorAction SilentlyContinue)
            $lines | ForEach-Object { Write-Host $_ }
            if ($build.Job.State -ne 'Completed') {
                $why = "$($lines | Where-Object { $_ -clike 'FAILED: *' } | Select-Object -Last 1)" -replace '^FAILED: ', ''
                if (-not $why) { $why = "it ended without a result ($($build.Job.State))" }
                Write-Host "NATIVE BUILD FAILED: $($build.Name): $why$(if ($pending.Count) { " (still running: $($pending.Name -join ', '))" })" -ForegroundColor Red
                [pscustomobject]@{ Name = $build.Name; Why = $why }
            }
            Remove-Job -Job $build.Job -Force
        }
    }
}
function Get-NativeFailureReport([object[]]$Failed) {
    "$($Failed.Count) native build(s) failed; what the others passed is recorded and not run again:" +
        (-join ($Failed | ForEach-Object { "`n  $($_.Name): $($_.Why) (full output in artifacts/native/$($_.Name)-release.log)" }))
}
# The native suites of a release, in two parts, both under one run id. First, beside the app's publish: DcsQvCull's and
# pupil shift's builds with their functional tests, and dcs-cpu-opt. Then, when those have all ended: DcsQvCull, pupil
# shift and BinauralCore one after the other, alone, for their timing tests (ctest label alone: DcsQvCull's timing groups
# and audio clock, the harness's head_pose_cost p99, A12 real time). The exclusive quiet lock keeps other builds' tests
# away from a timing run, but not the publish or dcs-cpu-opt's cargo, which hold no part of the lane: DcsQvCull's timing
# verdicts failed with them beside it (2026-12-20/21) and passed again alone.
# -Environment: as Start-NativeBuild's, for all of them.
function Start-NativeSuites([string]$RunId, [hashtable]$Environment = @{}) {
    Start-NativeBuild 'dcsqvcull-functional' 'build-dcsqvcull.ps1' @{ FunctionalOnly = $true; RunId = $RunId } $Environment
    Start-NativeBuild 'dcs-cpu-opt' 'build-dcs-cpu-opt.ps1' @{} $Environment
    Start-NativeBuild 'pupil-shift-functional' 'build-pupil-shift.ps1' @{ FunctionalOnly = $true; RunId = $RunId } $Environment
}
# $Started: what Start-NativeSuites gave. Returns all that failed, as Wait-NativeBuilds. A component whose functional part
# failed gets no timing run. $nativeBuilds of the calling script always holds the ones running (its trap stops them).
function Complete-NativeSuites([object[]]$Started, [string]$RunId, [hashtable]$Environment = @{}) {
    $failed = @(Wait-NativeBuilds $Started)
    foreach ($next in @{ Name = 'dcsqvcull'; Arguments = @{ RunId = $RunId } }, @{ Name = 'pupil-shift'; Arguments = @{ RunId = $RunId } }, @{ Name = 'binaural'; Arguments = @{} }) {
        if ($failed.Name -contains "$($next.Name)-functional") { Write-Host "$($next.Name): no timing tests, its functional tests did not pass."; continue }
        $script:nativeBuilds = @(Start-NativeBuild $next.Name "build-$($next.Name).ps1" $next.Arguments $Environment)
        $failed += @(Wait-NativeBuilds $script:nativeBuilds)
    }
    $failed
}
