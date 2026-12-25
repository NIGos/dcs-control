# The native build scripts of a release as jobs side by side (scripts/build-release.ps1 dot-sources this).
function Start-NativeBuild([string]$Name, [string]$Script, [hashtable]$Arguments = @{}) {
    $log = Join-Path $workspaceRoot "artifacts/native/$Name-release.log"
    New-Item -ItemType Directory -Path (Split-Path -Parent $log) -Force | Out-Null
    $previous = $env:DCSC_FORCE_TESTS
    if ($Sign) { $env:DCSC_FORCE_TESTS = '1' }
    try {
        $job = Start-Job -Name $Name -ArgumentList (Join-Path $PSScriptRoot $Script), $log, $Arguments -ScriptBlock {
            param([string]$Script, [string]$Log, [hashtable]$Arguments)
            $ErrorActionPreference = 'Stop'
            try { & $Script @Arguments *>&1 | ForEach-Object { "$_" } | Out-File -LiteralPath $Log -Encoding utf8 }
            catch { "FAILED: $($_.Exception.Message)" | Out-File -LiteralPath $Log -Append -Encoding utf8; throw }
        }
    } finally { $env:DCSC_FORCE_TESTS = $previous }
    [pscustomobject]@{ Name = $Name; Job = $job; Log = $log }
}
# Waits for the builds and prints each one's log when it ends. The first one that fails stops the wait: the others are
# stopped and the release fails at once (a build that failed in its first second used to surface only after the other
# had run all its tests). While they run, a line every 30 s says which are still going and the last line of each log.
function Wait-NativeBuilds([object[]]$Builds) {
    $script:buildStep = "native builds: $($Builds.Name -join ', ')"
    $pending = [Collections.Generic.List[object]]::new(); foreach ($build in $Builds) { $pending.Add($build) }
    $failed = $null; $waited = [Diagnostics.Stopwatch]::StartNew()
    while ($pending.Count -and -not $failed) {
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
            if (Test-Path -LiteralPath $build.Log) { Get-Content -LiteralPath $build.Log | ForEach-Object { Write-Host $_ } }
            if ($build.Job.State -ne 'Completed' -and -not $failed) { $failed = $build.Name }
            Remove-Job -Job $build.Job -Force
        }
    }
    if ($failed) {
        $stopped = @(foreach ($build in $pending) { Stop-Job -Job $build.Job -ErrorAction SilentlyContinue; Remove-Job -Job $build.Job -Force -ErrorAction SilentlyContinue; $build.Name })
        throw "Native build failed: $failed (full output in artifacts/native/$failed-release.log)$(if ($stopped.Count) { "; stopped without waiting: $($stopped -join ', ')" })."
    }
}
