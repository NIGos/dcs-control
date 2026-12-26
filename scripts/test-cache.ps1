# Skips a native test run whose inputs have not changed since it last passed: the built test programs and libraries
# (Ninja relinks nothing when no source changed), the files under the given source folders, the environment the tests
# read (Test-NativeTestEnvironmentName), this script and its caller, and DCS's own files they read (a DCS update runs
# them again). DCSC_FORCE_TESTS=1 always runs. A signed release counts these records too, so a record must say no more
# than what ran:
#   - tests-passed.stamp is written only after the functional AND the timing tests passed, and goes when a run starts
#     (Clear-NativeTestsPassed): a run that fails, is stopped or leaves the timing tests out has none;
#   - functional-passed.stamp says that the functional tests passed, no more (Save-FunctionalTestsPassed): the timing tests
#     still have to run. So a timing test that fails does not cost the functional run again;
#   - a pass that is good enough here but not for a release is marked so, and a signed build (DCSC_BUILD_KIND=release)
#     does not count it: every pass of a local-only build (DCSC_BUILD_KIND=local-only), and -NotForRelease.
#   . (Join-Path $PSScriptRoot 'test-cache.ps1')
#   $fingerprint = Get-NativeTestFingerprint $build @($testSource)   # before the run: an edit made during it runs them again
#   if (-not (Test-NativeTestsCurrent $build $fingerprint)) { Clear-NativeTestsPassed $build; ...ctest...; Save-NativeTestsPassed $build $fingerprint }
# -Exclude: a regular expression of paths below $Build whose programs and libraries a test run leaves there itself
# (copies in per-process folders), not built ones: they would change the fingerprint on every run.
# -NoDcs: the suite reads none of DCS's files, so DCS's DLLs are neither hashed nor part of the fingerprint.
# -Machine: Windows' build and the graphics driver count too (the GPU, WARP and wall-clock tests ran on those).
function Get-NativeTestFingerprint([string]$Build, [string[]]$Sources, [string]$Exclude, [switch]$NoDcs, [switch]$Machine) {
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
    # Its program and its list of installed files say the version of what else they read (shaders, map caches).
    foreach ($bin in @(if (-not $NoDcs) { Get-DcsBinsForTests })) {
        $dcsFiles = @(Get-ChildItem -LiteralPath $bin -File -Filter '*.dll' -ErrorAction SilentlyContinue | Sort-Object Name)
        foreach ($name in 'DCS.exe', '../manifest.bin') { $dcsFiles += @(Get-Item -LiteralPath (Join-Path $bin $name) -ErrorAction SilentlyContinue) }
        $lines += @($dcsFiles | ForEach-Object {
            $stream = [IO.File]::Open($_.FullName, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
            try { "dcs $($_.Name) $([Convert]::ToHexString($sha.ComputeHash($stream)))" } finally { $stream.Dispose() }
        })
    }
    if ($Machine) { $lines += "machine $(Get-TestMachine)" }
    return [Convert]::ToHexString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes(($lines -join "`n"))))
}
# "Windows 26300.10253; NVIDIA GeForce RTX 5090 32.0.16.2147"
function Get-TestMachine {
    $windows = Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
    $displays = @(Get-CimInstance -ClassName Win32_VideoController -Property Name, DriverVersion -ErrorAction SilentlyContinue | ForEach-Object { "$($_.Name) $($_.DriverVersion)" } | Sort-Object)
    "Windows $($windows.CurrentBuildNumber).$($windows.UBR); $($displays -join ', ')"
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
    if ($Name -in 'DCS_ROOT', 'DCS_BIN', 'XR_API_LAYER_PATH', 'USERPROFILE', 'LOCALAPPDATA', 'BINAURAL_RT_STRICT') { return $true }
    foreach ($pattern in 'QV_*', 'DCSVR_*', 'DCSQV_*', 'D3DSUB_*', 'PUPIL_*', '*_ONLY') { if ($Name -like $pattern) { return $true } }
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
# What a record starts with: the inputs, and whether the pass counts for a release (DCSC_BUILD_KIND is set by
# build-release.ps1: "release" with -Sign, "local-only" with -LocalOnly).
function Get-TestRecordKey([string]$Fingerprint, [switch]$NotForRelease) { $Fingerprint + $(if ($NotForRelease -or $env:DCSC_BUILD_KIND -eq 'local-only') { ' not-for-release' }) }
function Test-RecordKeyCounts([string]$Recorded, [string]$Fingerprint) {
    $Recorded -ceq $Fingerprint -or ($env:DCSC_BUILD_KIND -ne 'release' -and $Recorded -ceq "$Fingerprint not-for-release")
}
function Test-NativeTestsCurrent([string]$Build, [string]$Fingerprint) {
    if ($env:DCSC_FORCE_TESTS -eq '1') { return $false }
    $stamp = Join-Path $Build 'tests-passed.stamp'
    if (-not (Test-Path -LiteralPath $stamp)) { return $false }
    if (-not (Test-RecordKeyCounts "$(Get-Content -LiteralPath $stamp -Raw)".Trim() $Fingerprint)) { return $false }  # an empty file is no pass
    Write-Host "Tests unchanged since they last passed in $Build ($((Get-Item -LiteralPath $stamp).LastWriteTime.ToString('yyyy-MM-dd HH:mm'))); skipped (DCSC_FORCE_TESTS=1 runs them)."
    return $true
}
# $Fingerprint is the one taken before the run (Get-NativeTestFingerprint): what the tests actually ran against.
function Save-NativeTestsPassed([string]$Build, [string]$Fingerprint, [switch]$NotForRelease) {
    Set-Content -LiteralPath (Join-Path $Build 'tests-passed.stamp') -Value (Get-TestRecordKey $Fingerprint -NotForRelease:$NotForRelease) -Encoding ascii
}
function Clear-NativeTestsPassed([string]$Build) { Remove-Item -LiteralPath (Join-Path $Build 'tests-passed.stamp') -Force -ErrorAction SilentlyContinue }
# The functional tests of a suite passed: the inputs, the run id of the build that ran them, what it left out ("no-gpu"),
# then the SKIP lines it printed (so the list of the whole suite is right also when only the timing tests run again).
# Get-FunctionalTestsPassed: that list as { Skips; NotForRelease }, or nothing when the functional tests have to run.
# NotForRelease: they passed in a local-only build, so the full pass made with them is marked so too. With
# DCSC_FORCE_TESTS=1 only a pass of the same run id counts: the first of a release's two calls, never an older one. A pass
# that left something out counts only for a call that would leave out the same ($Without).
function Save-FunctionalTestsPassed([string]$Build, [string]$Fingerprint, [string]$RunId, [string]$Without, [string[]]$Skips) {
    [IO.File]::WriteAllLines((Join-Path $Build 'functional-passed.stamp'), [string[]](@((Get-TestRecordKey $Fingerprint), "run $RunId", "without $Without") + @($Skips | Where-Object { $_ })))
}
function Get-FunctionalTestsPassed([string]$Build, [string]$Fingerprint, [string]$RunId, [string]$Without) {
    $stamp = Join-Path $Build 'functional-passed.stamp'
    if (-not (Test-Path -LiteralPath $stamp)) { return }
    $lines = @([IO.File]::ReadAllLines($stamp))
    if ($lines.Count -lt 3 -or -not (Test-RecordKeyCounts $lines[0] $Fingerprint)) { return }
    if ($env:DCSC_FORCE_TESTS -eq '1' -and (-not $RunId -or $lines[1] -cne "run $RunId")) { return }
    if ($lines[2] -cne 'without ' -and $lines[2] -cne "without $Without") { return }
    [pscustomobject]@{ Skips = [string[]]@($lines | Select-Object -Skip 3); NotForRelease = $lines[0] -cne $Fingerprint }
}
function Clear-FunctionalTestsPassed([string]$Build) { Remove-Item -LiteralPath (Join-Path $Build 'functional-passed.stamp') -Force -ErrorAction SilentlyContinue }
