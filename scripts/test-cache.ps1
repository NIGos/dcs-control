# Skips a native test run whose inputs have not changed since it last passed: the built test programs and libraries
# (Ninja relinks nothing when no source changed), the files under the given source folders, the environment the tests
# read (Test-NativeTestEnvironmentName), this script and its caller, and DCS's own files they read (a DCS update runs
# them again). A failed run leaves no stamp, so it runs again; DCSC_FORCE_TESTS=1 always runs.
#   . (Join-Path $PSScriptRoot 'test-cache.ps1')
#   $fingerprint = Get-NativeTestFingerprint $build @($testSource)   # before the run: an edit made during it runs them again
#   if (-not (Test-NativeTestsCurrent $build $fingerprint)) { ...ctest...; Save-NativeTestsPassed $build $fingerprint }
# -Exclude: a regular expression of paths below $Build whose programs and libraries a test run leaves there itself
# (copies in per-process folders), not built ones: they would change the fingerprint on every run.
# -NoDcs: the suite reads none of DCS's files, so DCS's DLLs are neither hashed nor part of the fingerprint.
function Get-NativeTestFingerprint([string]$Build, [string[]]$Sources, [string]$Exclude, [switch]$NoDcs) {
    $sha = [Security.Cryptography.SHA256]::Create()
    $files = @(Get-ChildItem -LiteralPath $Build -Recurse -File -Include '*.exe', '*.dll' -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -notmatch '\\(test-run|harness_out)\\' -and -not ($Exclude -and $_.FullName.Substring($Build.Length) -match $Exclude) })
    foreach ($source in $Sources) { if (Test-Path -LiteralPath $source) { $files += @(Get-ChildItem -LiteralPath $source -Recurse -File) } }
    # This script and the build script that called it: a change to how the tests are run runs them again.
    $caller = Get-PSCallStack | Where-Object { $_.ScriptName -and $_.ScriptName -ne $PSCommandPath } | Select-Object -First 1
    foreach ($script in @($PSCommandPath, $caller.ScriptName)) {
        if ($script -and (Test-Path -LiteralPath $script)) { $files += Get-Item -LiteralPath $script }
    }
    $lines = @(foreach ($file in ($files | Sort-Object FullName -Unique)) {
        $stream = [IO.File]::OpenRead($file.FullName)
        try { $file.FullName.Substring($file.FullName.IndexOf('\', 3)) + ' ' + [Convert]::ToHexString($sha.ComputeHash($stream)) } finally { $stream.Dispose() }
    })
    $lines += @(Get-ChildItem env: | Where-Object { Test-NativeTestEnvironmentName $_.Name } | Sort-Object Name | ForEach-Object { "env $($_.Name)=$($_.Value)" })
    # DCS's DLLs by content (about 0.5 GB, a second or two): a DCS update runs the tests again even when Steam or the
    # updater kept the files' sizes and times.
    foreach ($bin in @(if (-not $NoDcs) { Get-DcsBinsForTests })) {
        $lines += @(Get-ChildItem -LiteralPath $bin -File -Filter '*.dll' -ErrorAction SilentlyContinue | Sort-Object Name | ForEach-Object {
            $stream = [IO.File]::Open($_.FullName, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
            try { "dcs $($_.Name) $([Convert]::ToHexString($sha.ComputeHash($stream)))" } finally { $stream.Dispose() }
        })
    }
    return [Convert]::ToHexString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes(($lines -join "`n"))))
}
# The switches that leave part of a native suite out (QV_*_ONLY, PUPIL_*_ONLY, QV_SHARD, QV_SF_STRESS) and, with -Timing,
# those that turn on benches (*_PERF, *_BENCH): set in this shell, they make a build "pass" on a few groups. A run of
# one group starts the test program itself.
function Get-TestSubsetVariables([switch]$Timing) {
    $pattern = '^(QV|PUPIL|DCSVR|DCSQV|XRFG|BINAURAL|CHEEKY)_(\w+_)?(ONLY|SHARD|SF_STRESS' + $(if ($Timing) { '|PERF|BENCH' }) + ')$'
    @(Get-ChildItem env: | Where-Object { $_.Name -match $pattern } | ForEach-Object { "$($_.Name)=$($_.Value)" } | Sort-Object)
}
function Assert-FullTestRun([string]$Component, [switch]$Timing) {
    $set = @(Get-TestSubsetVariables -Timing:$Timing)
    if ($set.Count) { throw "$($set -join ', ') set in this shell: $Component would pass on part of its tests. Remove it (Remove-Item env:<name>) and build again." }
}
# The tests ctest reports as skipped ("Test #5: drs_filter ....***Skipped"), and the SKIP lines the programs print (with
# ctest -V each starts with "<number>: "). A build writes them to test-skips.txt next to its outputs; an empty file says
# the tests ran and skipped nothing. scripts/release-gates.ps1 reads every list.
function Get-TestSkips([string[]]$Output) {
    @(foreach ($line in $Output) {
        if ($line -cmatch 'Test\s+#\d+:\s+(\S+)\s.*\*\*\*Skipped') { "SKIP $($Matches[1]) (ctest: skipped)" }
        elseif ($line -cmatch '^\s*(?:\d+:\s+)?(SKIP\b.*)$') { $Matches[1].Trim() }
    }) | Select-Object -Unique
}
function Save-TestSkips([string]$Build, [string[]]$Output, [switch]$Append) {
    $list = Join-Path $Build 'test-skips.txt'
    $skips = @(Get-TestSkips $Output)
    if ($skips.Count) { Write-Warning "$($skips.Count) check(s) SKIPPED (not run, not passed):`n  $($skips -join "`n  ")" }
    if ($Append) { $skips = @(@(Get-Content -LiteralPath $list -ErrorAction SilentlyContinue) + $skips | Where-Object { $_ } | Select-Object -Unique) }
    [IO.File]::WriteAllLines($list, [string[]]$skips)
}
# The environment the native tests read (grep getenv/GetEnvironmentVariable in native/*/test and the harnesses): DCS's
# location, the module's and layers' own switches (*_ONLY picks a subset), the OpenXR layer path one test inspects, and
# the profile folders the shadow-instance test and the module's settings lookup use.
function Test-NativeTestEnvironmentName([string]$Name) {
    if ($Name -in 'DCS_ROOT', 'DCS_BIN', 'XR_API_LAYER_PATH', 'USERPROFILE', 'LOCALAPPDATA') { return $true }
    foreach ($pattern in 'QV_*', 'DCSVR_*', 'DCSQV_*', 'PUPIL_*', '*_ONLY') { if ($Name -like $pattern) { return $true } }
    return $false
}
# Where the tests find DCS (native/dcsqvcull/test/dcs_install.h): DCS_BIN or DCS_ROOT, the DCS the app is set to
# (its draft.json), Steam libraries, the registry.
function Get-DcsBinsForTests {
    $bins = @()
    if ($env:DCS_BIN) { $bins += $env:DCS_BIN }
    if ($env:DCS_ROOT) { $bins += (Join-Path $env:DCS_ROOT 'bin') }
    $draft = Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) 'DcsControl/draft.json'
    if (Test-Path -LiteralPath $draft) {
        try { $exe = (Get-Content -LiteralPath $draft -Raw | ConvertFrom-Json).dcs } catch { $exe = $null }
        if ($exe -is [string] -and $exe) { $bins += (Split-Path -Parent $exe) }
    }
    $steam = (Get-ItemProperty -LiteralPath 'HKCU:\Software\Valve\Steam' -ErrorAction SilentlyContinue).SteamPath
    if ($steam -and (Test-Path -LiteralPath (Join-Path $steam 'steamapps/libraryfolders.vdf'))) {
        foreach ($match in [regex]::Matches((Get-Content -LiteralPath (Join-Path $steam 'steamapps/libraryfolders.vdf') -Raw), '"path"\s+"([^"]+)"')) {
            $bins += (Join-Path ($match.Groups[1].Value -replace '\\\\', '\') 'steamapps/common/DCSWorld/bin')
        }
    }
    foreach ($key in 'HKCU:\Software\Eagle Dynamics\DCS World', 'HKCU:\Software\Eagle Dynamics\DCS World OpenBeta') {
        $path = (Get-ItemProperty -LiteralPath $key -ErrorAction SilentlyContinue).Path
        if ($path) { $bins += (Join-Path $path 'bin') }
    }
    return @($bins | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -Unique)
}
# The DCS install the tests against DCS's own files read (a folder with bin\NGModel.dll), or $null with a loud warning:
# those tests then SKIP, and a release built on a PC without DCS says so. The DCS_BIN / DCS_ROOT the caller set win.
function Get-DcsInstallForTests([string]$Component) {
    foreach ($bin in (Get-DcsBinsForTests)) {
        if (Test-Path -LiteralPath (Join-Path $bin 'NGModel.dll')) { return (Split-Path -Parent ([IO.Path]::TrimEndingDirectorySeparator($bin))) }
    }
    Write-Warning "NO DCS INSTALL FOUND: $Component's tests against DCS's own binaries do not run on this PC (they report SKIP). Set DCS_ROOT to test against them."
    return $null
}
function Test-NativeTestsCurrent([string]$Build, [string]$Fingerprint) {
    if ($env:DCSC_FORCE_TESTS -eq '1') { return $false }
    $stamp = Join-Path $Build 'tests-passed.stamp'
    if (-not (Test-Path -LiteralPath $stamp)) { return $false }
    if ((Get-Content -LiteralPath $stamp -Raw).Trim() -ne $Fingerprint) { return $false }
    Write-Host "Tests unchanged since they last passed in $Build; skipped (DCSC_FORCE_TESTS=1 runs them)."
    return $true
}
# $Fingerprint is the one taken before the run (Get-NativeTestFingerprint): what the tests actually ran against.
function Save-NativeTestsPassed([string]$Build, [string]$Fingerprint) {
    Set-Content -LiteralPath (Join-Path $Build 'tests-passed.stamp') -Value $Fingerprint -Encoding ascii
}
