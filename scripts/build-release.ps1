#Requires -Version 7
# -Sign: a release for publishing; it fails when the release signing key is missing. Without -Sign the setup and the
# ZIP are never signed, also when the key is here (a developer build skips the -Sign gates: forced native tests, clean
# tree), and DcsControl-<version>-build.json says so: scripts/upload-release.ps1 refuses a build without -Sign.
# -LocalOnly: a package for this machine only. It accepts Quad Views and OFXR builds that carry a local-only build stamp
# (scripts/build-stamp.ps1: built with -LocalOnly, a test failed or was skipped), which a build without it refuses. The
# setup and the ZIP are then left unsigned, also when the signing key is here, so DCS Control's updater never installs
# them and they cannot be published by mistake. It cannot be combined with -Sign.
# -AllowDirty: with -Sign, build although the working tree has uncommitted changes or untracked files (see below).
# -NoRestore: kept for old command lines; it does nothing (the ReadyToRun publish needs its own restore, see below).
# -Priority BelowNormal: the script lowers itself (compilers and tests inherit it), so no wrapper is needed to share the
# PC; the timing tests still measure at Normal (Enter-TimingPriority, scripts/quiet-lock.ps1).
# The result, on every path: the exit code (0 passed, 1 failed; run it with pwsh -File), the last line
# "RELEASE BUILD: PASS" or "RELEASE BUILD: FAIL (<step>)", and artifacts/release/build-status.json
# { result: RUNNING | PASS | FAIL, step, message, version, commit, signed, pid, started, ended }, written at the start
# (so an earlier build's result is never read as this one's) and at the end. A wrapper that loses the exit code reads
# the file.
# The gates of 2026-12-13 (scripts/release-gates.ps1; docs/DEVELOPING.md, "Releases"), each hard with -Sign and a
# warning in any other build, each with an override that takes a reason and is written into the build record
# (DcsControl-<version>-build.json, "waivers") and printed at the end:
#   - every native check must have run: "NO DCS INSTALL FOUND", a stock kernel missing from fxo.edcz, or a SKIP of any
#     component (the four built here; OFXR and Quad Views in their stamps) stops the build unless
#     scripts/release-skip-allow.txt lists it; -AcceptDcsSkips "<why>" builds anyway;
#   - the OFXR stamp says no pacing test needed a retry ("retries none"); -AcceptOfxrRetries "<why>" builds anyway;
#   - every component stamp (Quad Views, OFXR, Cheeky, DcsQvCull) carries the SHA-256 of its DLL, and the packaged copy
#     must have it (no override: a stamp without one means rebuild the component).
param([switch]$NoRestore, [switch]$Sign, [switch]$LocalOnly, [ValidateSet('', 'Normal', 'BelowNormal')][string]$Priority = '',
    [string]$AcceptDcsSkips, [string]$AcceptOfxrRetries, [switch]$AllowDirty)
$ErrorActionPreference = 'Stop'
$releaseWaivers = [Collections.Generic.List[object]]::new()
$workspaceRoot = Split-Path -Parent $PSScriptRoot
$buildStatusFile = Join-Path $workspaceRoot 'artifacts/release/build-status.json'
$buildStarted = Get-Date; $buildStep = 'first checks'
function Write-BuildStatus([string]$Result, [string]$Message) {
    try {
        New-Item -ItemType Directory -Path (Split-Path -Parent $buildStatusFile) -Force | Out-Null
        [ordered]@{ result = $Result; step = $script:buildStep; message = $Message; version = $script:version; commit = $script:sourceCommit
            signed = [bool]$Sign; localOnly = [bool]$LocalOnly; pid = $PID; started = $script:buildStarted.ToString('o')
            ended = $(if ($Result -eq 'RUNNING') { $null } else { (Get-Date).ToString('o') }) } |
            ConvertTo-Json | Set-Content -LiteralPath $buildStatusFile -Encoding utf8
    } catch { Write-Warning "The build status file could not be written ($buildStatusFile): $($_.Exception.Message)" }
}
# Every failure ends here: the native builds still running are stopped, the status file and the last line say what
# failed, and the exit code is 1 whatever started the script.
trap {
    if ($nativeBuilds) { $nativeBuilds.Job | Where-Object State -eq 'Running' | Stop-Job -ErrorAction SilentlyContinue }
    Write-BuildStatus 'FAIL' "$_"
    Write-Host ($_ | Out-String).TrimEnd() -ForegroundColor Red
    if ($_.ScriptStackTrace) { Write-Host $_.ScriptStackTrace -ForegroundColor Red }
    Write-Host "RELEASE BUILD: FAIL ($buildStep)"
    exit 1
}
Write-BuildStatus 'RUNNING' ''
if ($Priority) { (Get-Process -Id $PID).PriorityClass = $Priority }
if ($LocalOnly -and $Sign) { throw '-LocalOnly and -Sign cannot be used together: a local-only package is never signed or published.' }
if ($NoRestore) { Write-Warning '-NoRestore does nothing: the ReadyToRun publish restores its own packs (from .cache/nuget).' }
# A release to publish is built from a clean tree, at the commit that is then tagged: the committed sources are the
# sources of the binaries, and the sources ZIP can be made from them. With -Sign, uncommitted changes or untracked
# files stop the build here, before anything is checked, built or deleted; -AllowDirty builds anyway. The commit goes
# into release-manifest.json ("commit"), with "-dirty" after it when the tree was not clean; a build outside a git
# checkout has none.
$sourceCommit = $null; $sourceChanges = @()
$sourceHead = try { "$(& git -C $workspaceRoot rev-parse HEAD 2>$null)".Trim() } catch { '' }
if ($sourceHead -match '^[0-9a-f]{40,64}$') {
    $sourceChanges = @(& git -C $workspaceRoot status --porcelain)
    if ($LASTEXITCODE -ne 0) { throw 'git status failed: the state of the working tree could not be read.' }
    $sourceCommit = if ($sourceChanges.Count) { "$sourceHead-dirty" } else { $sourceHead }
}
if ($Sign -and -not $AllowDirty) {
    if (-not $sourceCommit) { throw 'A signed release is built from a git checkout, and the commit of this folder could not be read. -AllowDirty builds anyway.' }
    if ($sourceChanges.Count) {
        throw ("A signed release is built from a clean tree, and this one has $($sourceChanges.Count) uncommitted or untracked path(s):`n" +
            (($sourceChanges | Select-Object -First 10) -join "`n") + "`nCommit them or move them out of the tree, then build again. -AllowDirty builds anyway and the manifest says so.")
    }
}
# 3D headphone audio's generic HRTF set (native/binaural/data, made by scripts/fetch-hrtf.ps1) is what pilots without a
# SOFA file of their own hear: a release without it would offer 3D audio that cannot run. Its Apache-2.0 licence and
# NOTICE go with it (section 4). A -LocalOnly package may lack it (the app then greys 3D audio out and says why).
$hrtfData = Join-Path $workspaceRoot 'native/binaural/data'
$hrtfMissing = @('sadie2_ku100.dcshrtf', 'SADIE_II_LICENSE.txt', 'NOTICE') | Where-Object { -not (Test-Path -LiteralPath (Join-Path $hrtfData $_)) }
if ($hrtfMissing) {
    $hrtfWhy = "native/binaural/data lacks $($hrtfMissing -join ', ') (scripts/fetch-hrtf.ps1 makes the generic HRTF set)"
    if (-not $LocalOnly) { throw "$hrtfWhy`: a release needs the generic HRTF set and its licence. -LocalOnly builds without 3D audio's set." }
    Write-Warning "$hrtfWhy`: this local package has no generic HRTF set; 3D audio is greyed out in it."
}
# The cheap checks, all of them, before anything long runs or the previous package is deleted
# (scripts/release-preflight.ps1, stage Build, a few seconds): the version in every file that carries it (Cargo.toml and
# Cargo.lock included), the prebuilt components' stamps, the pinned archives, every file the package copies, and for a
# release to publish (-Sign) also the signing key, the pilot-busy flag, the docs of this version and DCS not running.
# Each of these used to stop the build where it was first needed, up to 20 minutes in. A build without -Sign gets the
# release-only ones as warnings. No network: GitHub and the tag are checked by the preflight run by hand.
$buildStep = 'preflight'
& (Join-Path $PSScriptRoot 'release-preflight.ps1') -Stage Build -Offline -Developer:(-not $Sign) -LocalOnly:$LocalOnly -AllowDirty:$AllowDirty -AcceptOfxrRetries $AcceptOfxrRetries -AcceptDcsSkips $AcceptDcsSkips
if ($LASTEXITCODE -ne 0) { throw 'The release preflight found problems (the FAIL lines above): nothing was built or deleted. Fix them and build again.' }
$buildStep = 'publish (launcher, app and CLI)'
$env:DOTNET_CLI_TELEMETRY_OPTOUT='1'
$env:DOTNET_SKIP_FIRST_TIME_EXPERIENCE='1'
$env:DOTNET_GENERATE_ASPNET_CERTIFICATE='false'
$env:NUGET_PACKAGES=Join-Path $workspaceRoot '.cache/nuget'
# DcsQvCull, dcs-cpu-opt, pupil shift and BinauralCore are built and tested by every release (DcsQvCull's and pupil
# shift's functional tests and dcs-cpu-opt side by side; then DcsQvCull's and pupil shift's timing tests and BinauralCore,
# one after the other, alone), each in a PowerShell process of its own
# (they set and read environment variables, so not two threads of this one), while the app is published here. Their
# outputs, build folders and checks are separate; each one's whole output goes to artifacts/native/<name>-release.log and
# is printed below once both have ended, one after the other. Either failing fails the release.
# A release to publish (-Sign) never trusts the native test cache (scripts/test-cache.ps1): DCSC_FORCE_TESTS=1 for those
# two builds' own runs only, the caller's session keeps its value. A build without -Sign skips a suite whose programs,
# sources and environment are exactly those of its last full pass, as a developer build does.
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
# A file's SHA-256 next to it as <file>.sha256 (lower case, one line): the components' own hashes, the ZIP's and the setup's.
function Write-Sha256Sidecar([string]$Path) {
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() | Set-Content -LiteralPath ($Path + '.sha256') -Encoding ascii
}
# Every copy of the shared-memory contract headers, the OFXR tree's included, must match before anything is built.
& (Join-Path $PSScriptRoot 'check-contracts.ps1')
$dotnet = Join-Path $workspaceRoot '.tools/dotnet/dotnet.exe'
$version = & (Join-Path $PSScriptRoot 'version.ps1')
# A version the app parses (ReleaseVersion): one it does not is never offered by the updater, and the installed app
# would then take every listed release, older ones included, for an update.
. (Join-Path $PSScriptRoot 'release-version.ps1')
if (-not (ConvertTo-ReleaseVersion $version)) { throw "The version $version (Directory.Build.props) is not one DCS Control's updater reads: major.minor.patch, then -suffix of letters and digits in dot-separated parts (0.7.4-preview, 0.7.4-preview.2)." }
# Every component of this release that can land in DCS's own folders joins src/DcsVr.Core/KnownComponents.txt, so later
# versions recognize its files in DCS even when the record of originals that listed them is gone (Leftovers.cs). New
# lines are for the next build and go into the release commit.
# Only cheeky/, cheeky-focus/ and dcsqvcull/ are recorded (Leftovers.RecordedComponentFolders, the tests compare the two
# lists). OFXR, Quad Views, pupil shift and CheekyOpenXRLayer.dll are installed only under DCS Control's own profile
# folder, where nothing consults this list: recording them added lines on every branch for no effect (and on every
# build, while their builds were not yet reproducible). Their earlier lines stay in the file (harmless).
$recordedComponents = @('cheeky/', 'cheeky-focus/', 'dcsqvcull/')
$knownList = Join-Path $workspaceRoot 'src/DcsVr.Core/KnownComponents.txt'
# Each line names the build it came from: the version for a signed release, "dev <commit>" for any other build (an
# integration or a test build is not that release; Back to stock DCS recognises its files all the same).
$knownLabel = if ($Sign) { $version } elseif ($sourceHead -match '^[0-9a-f]{40,64}$') { 'dev ' + $sourceHead.Substring(0, 8) + $(if ($sourceChanges.Count) { '-dirty' } else { '' }) } else { 'dev' }
function Add-KnownComponents([object[]]$Components) {
    $knownText = [IO.File]::ReadAllText($knownList)
    $known = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($line in $knownText -split "`n") { $token = ($line -split ' ', 2)[0].Trim(); if ($token -match '^[0-9a-fA-F]{64}$') { [void]$known.Add($token) } }
    $added = foreach ($item in $Components) {
        $component = $item.Name; $hash = $item.Hash
        if (-not ($recordedComponents | Where-Object { $component.StartsWith($_, [StringComparison]::OrdinalIgnoreCase) })) { continue }
        if ($hash -match '^[0-9a-f]{64}$' -and $known.Add($hash)) { "$hash $component ($knownLabel)" }
    }
    if (-not $added) { return }
    [IO.File]::WriteAllText($knownList, $knownText.TrimEnd("`r", "`n") + "`n" + (($added) -join "`n") + "`n")
    # A release to publish is built at the commit that is tagged, and these lines belong in it: written now (the record
    # step), a signed build stops here, before the ZIP, the setup and the signatures. Commit the file, then build with
    # -Sign again; that build finds every hash known and goes on. A build without -Sign records them and goes on.
    if ($Sign) {
        throw "$(@($added).Count) new component hash(es) were added to src/DcsVr.Core/KnownComponents.txt. Commit that file, then build with -Sign again (nothing was packaged or signed)."
    }
    Write-Warning "$(@($added).Count) new component hash(es) added to src/DcsVr.Core/KnownComponents.txt: commit them before the signed build (build-release.ps1 -Sign refuses until they are committed)."
}
$releaseRoot = Join-Path $workspaceRoot "artifacts/release/DcsControl-$version-win-x64"
# The pilot's real DCS settings are hashed before the pipeline; test-release.ps1 reports a difference at its end (and
# fails on a change during its own run). A profile applied since, or a flight, changes them too.
$actualDcs = @{}; foreach ($name in 'options.lua','autoexec.cfg') { $file = Join-Path $env:USERPROFILE "Saved Games/DCS/Config/$name"; if (Test-Path -LiteralPath $file) { $actualDcs[$file] = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash } }
New-Item -ItemType Directory -Path (Join-Path $workspaceRoot 'artifacts/release') -Force | Out-Null
$actualDcs | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $workspaceRoot 'artifacts/fps-actual-before.json') -Encoding utf8
# An earlier build's signatures and build record go first: a build that stops half way never leaves one next to new
# files. So does the sources ZIP of an earlier build of this version: it is made after this build and before the
# release test (py -3 scripts/package-sources.py), and an old one next to the new files would fail test-release.ps1 at
# its end (verify-release-archives.ps1 compares it with this checkout) or, worse, be published with them.
foreach ($stale in "artifacts/release/DcsControl-$version-win-x64.zip.sig", "artifacts/release/DcsControl-$version-Setup.exe.sig", "artifacts/release/DcsControl-$version-build.json",
    "artifacts/release/DcsControl-$version-sources.zip", "artifacts/release/DcsControl-$version-sources.zip.sha256") {
    Remove-Item -LiteralPath (Join-Path $workspaceRoot $stale) -Force -ErrorAction SilentlyContinue
}
if (Test-Path -LiteralPath $releaseRoot) {
    $resolvedRelease = (Resolve-Path -LiteralPath $releaseRoot).Path
    $allowedRelease = [IO.Path]::GetFullPath((Join-Path $workspaceRoot "artifacts/release/DcsControl-$version-win-x64"))
    if ($resolvedRelease -ne $allowedRelease -or -not $resolvedRelease.StartsWith([IO.Path]::GetFullPath($workspaceRoot) + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) { throw 'Refusing to clean an unexpected release destination.' }
    Remove-Item -LiteralPath $resolvedRelease -Recurse -Force
}
New-Item -ItemType Directory -Path $releaseRoot -Force | Out-Null
$payloadRoot = Join-Path $releaseRoot 'files'
New-Item -ItemType Directory -Path $payloadRoot -Force | Out-Null
# DCS engine optimizations (scripts/build-dcsqvcull.ps1), installed in Saved Games\DCS\Scripts when the profile enables
# them (the terrain prefetch fix included), and the pupil shift OpenXR layer (scripts/build-pupil-shift.ps1), deployed in
# the profile folder when the profile enables it. Built on every release so a stale DLL can never ship; collected below.
# BinauralCore (scripts/build-binaural.ps1), the HRTF renderer the engine payload links, is built and tested after them,
# alone: its harness (A1-A14 of docs/BINAURAL_AUDIO.md) runs only here, the payload build compiles the same sources, and
# its real-time test (A12) measures CPU time per block, which the builds and test suites beside it would inflate
# (REVIEW_R2 #7: the p50 limit failed with DcsQvCull's tests running alongside).
if ($env:DCSC_SKIP_TIMING_TESTS -eq '1') { throw 'DCSC_SKIP_TIMING_TESTS=1 is set: a release runs every test. Remove it and build again.' }
. (Join-Path $PSScriptRoot 'release-gates.ps1')
if ($Sign) {
    # New component hashes stop a signed build (Add-KnownComponents), so they are read before the long forced tests: the
    # engine DLLs are compiled alone first. The builds below find them up to date and run the tests.
    $nativeBuilds = @((Start-NativeBuild 'dcsqvcull-compile' 'build-dcsqvcull.ps1' @{ BuildOnly = $true }), (Start-NativeBuild 'dcs-cpu-opt-compile' 'build-dcs-cpu-opt.ps1' @{ BuildOnly = $true }))
    Wait-NativeBuilds $nativeBuilds
    $buildStep = 'KnownComponents.txt'
    Add-KnownComponents @(foreach ($file in $RecordedComponentFiles) { @{ Name = $file.Name; Hash = (Get-FileHash -LiteralPath (Join-Path $workspaceRoot $file.Path) -Algorithm SHA256).Hash.ToLowerInvariant() } })
}
# DcsQvCull's and pupil shift's builds and functional tests run side by side; their timing tests come later, each under
# its first call's run id. The exclusive quiet lock DcsQvCull's timing run takes waits for other builds' tests, not for
# this script's publish or dcs-cpu-opt's cargo, which hold no part of the lane: its timing verdicts failed with them
# beside it (the room's p99, the slow-core back-off; 2026-12-20/21) and passed again alone.
$dcsqvRun = [guid]::NewGuid().ToString('N')
$pupilRun = [guid]::NewGuid().ToString('N')
$nativeBuilds = @((Start-NativeBuild 'dcsqvcull-functional' 'build-dcsqvcull.ps1' @{ FunctionalOnly = $true; RunId = $dcsqvRun }), (Start-NativeBuild 'dcs-cpu-opt' 'build-dcs-cpu-opt.ps1'),
    (Start-NativeBuild 'pupil-shift-functional' 'build-pupil-shift.ps1' @{ FunctionalOnly = $true; RunId = $pupilRun }))
# A release that stops before collecting them stops them too (the trap at the top of the script).
# The launcher at the top of the release folder (starts files\DcsControl.exe); the interface render below uses it too.
$launcher = & (Join-Path $PSScriptRoot 'build-launcher.ps1') | Select-Object -Last 1
Copy-Item -LiteralPath $launcher -Destination (Join-Path $releaseRoot 'DcsControl.exe') -Force
foreach ($project in @('src/DcsVr.App','src/DcsVr.Cli')) {
    # ReadyToRun: the app's own assemblies are precompiled too (the runtime's already are), so the app and the CPU Boost
    # helper start without JIT-compiling them; about 4 MB more (checked 2026-11-29: 137 -> 141 MB for both projects).
    # The publish always restores: ReadyToRun needs the win-x64 runtime and crossgen packs in the assets file, and a
    # --no-restore publish after a plain restore fails with NETSDK1094 (-NoRestore is accepted and does nothing; with
    # every package in .cache/nuget the restore needs no network).
    $publishOptions = @('-c','Release','-r','win-x64','--self-contained','true','-o',$payloadRoot,'-p:DebugType=None','-p:DebugSymbols=false','-p:PublishReadyToRun=true','--nologo')
    & $dotnet publish (Join-Path $workspaceRoot $project) @publishOptions
    if ($LASTEXITCODE -ne 0) { throw 'Publish failed.' }
}
foreach ($dir in @('packages','components/quadviews','components/cheeky-focus/CheekyFoveatedDLSS','licenses','scripts','profiles','docs')) { New-Item -ItemType Directory -Path (Join-Path $payloadRoot $dir) -Force | Out-Null }
# Quad Views, OFXR and Cheeky are copied as built: each must have been built from the sources and patches here now
# (the source package carries those, so they must match what ships).
. (Join-Path $PSScriptRoot 'build-stamp.ps1')
# -RequireOutputHashes: a release to publish refuses a stamp without its DLL's SHA-256 (rebuild the component).
foreach ($component in @('quadviews','ofxr','cheeky')) { Assert-BuildStampCurrent $component -AllowLocalOnly:$LocalOnly -RequireOutputHashes:$Sign }
# OFXR pacing tests that passed only on a retry (the stamp's "retries" line; COVERAGE gap 6): a flaky regression passes
# a retry often, so a release to publish stops unless -AcceptOfxrRetries says why they are accepted.
$ofxrRetries = (Get-BuildStamp 'ofxr').Retries
if ($ofxrRetries -ne 'none') {
    $retryWhy = "the OFXR build stamp records pacing retries: $(if ($ofxrRetries) { $ofxrRetries } else { 'not recorded (stamp written before retries were)' }) (artifacts/native/ofxr-djules75-retries.log). Run scripts/build-ofxr-djules75.ps1 with DCSC_FORCE_TESTS=1 on a quiet PC until no retry is needed"
    if ($AcceptOfxrRetries) { $releaseWaivers.Add((New-ReleaseWaiver 'ofxr-retries' $AcceptOfxrRetries 'build' "retries $ofxrRetries")); Write-Warning "OFXR pacing retries accepted (-AcceptOfxrRetries '$AcceptOfxrRetries'): $ofxrRetries" }
    elseif ($Sign) { throw "$retryWhy, or build with -AcceptOfxrRetries `"<why>`" (recorded in the build record)." }
    else { Write-Warning "$retryWhy. A -Sign build refuses this without -AcceptOfxrRetries." }
}
# The packaged copy of a stamped DLL must be the one its stamp vouches for.
# -WarnOnly: a mismatch only warns (DcsQvCull in a build without -Sign, which also accepts its timing tests skipped).
function Copy-StampedOutput([string]$Component, [string]$Output, [string]$Target, [switch]$WarnOnly) {
    Copy-Item -LiteralPath (Join-Path $workspaceRoot $Output) -Destination $Target -Force
    [void](Assert-StampedOutput $Component $Output $Target -AllowLocalOnly:($LocalOnly -or $WarnOnly))
}
# The loader (bin\dxgi.dll) is DCS Control's build of Cheeky's (GitHub #80: no fail-fast for a DXGI call made while it
# loads Windows' DXGI, every failure in CheekyFoveatedDLSS-Loader.log), pinned by the Cheeky build stamp; both Cheeky
# routes ship it. Up to 0.7.8 it was the pinned archive's own dxgi.dll.
$cheekyLoader = 'artifacts/native/cheeky/bin/Release/standalone-loader/dxgi.dll'
foreach ($filename in @('dxgi.dll','CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll','CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll')) {
    $target = Join-Path $payloadRoot "components/cheeky-focus/$filename"
    Copy-StampedOutput 'cheeky' $(if ($filename -eq 'dxgi.dll') { $cheekyLoader } else { "artifacts/native/cheeky/bin/Release/$filename" }) $target
    Write-Sha256Sidecar $target
}
# Cheeky stereo routes ship the upstream host, taken from the pinned archive, that archive's runtime with one shader
# corrected (scripts/cheeky-stereo-runtime.py: the DLSS 5 decode, colours above paper white), and the loader built here
# (above). The archive itself, its dxgi.dll and its version.dll fallback loader (flagged by Microsoft Defender) are not
# distributed.
$cheekyArchive = Join-Path $workspaceRoot '.cache/packages/CheekyFoveatedDLSS-0.5.4-Standalone-release.zip'
if ((Get-FileHash -Algorithm SHA256 -LiteralPath $cheekyArchive).Hash -ne 'D119A8EDAACF0924FA748F6B7A2D13486BAA39313E965A3EED6E385234F5116C') { throw 'Cheeky archive digest mismatch.' }
$cheekyZip = [IO.Compression.ZipFile]::OpenRead($cheekyArchive)
try {
    foreach ($entryName in @('CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll')) {
        $entry = $cheekyZip.Entries | Where-Object { $_.FullName.Replace('\','/') -eq $entryName } | Select-Object -First 1
        if (-not $entry) { throw "Cheeky archive is missing $entryName." }
        $target = Join-Path $payloadRoot "components/cheeky/$entryName"
        New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
        [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $target, $true)
        Write-Sha256Sidecar $target
    }
} finally { $cheekyZip.Dispose() }
$target = Join-Path $payloadRoot 'components/cheeky/CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll'
Copy-StampedOutput 'cheeky' 'artifacts/native/cheeky/bin/Release/stereo/CheekyFoveatedDLSSRuntime.dll' $target
Write-Sha256Sidecar $target
$target = Join-Path $payloadRoot 'components/cheeky/dxgi.dll'
Copy-StampedOutput 'cheeky' $cheekyLoader $target
Write-Sha256Sidecar $target
# The upstream OFXR 0.2.1 archive is not shipped: it deadlocks DCS, and the app imports it only in a development
# distribution (ControlService.DevelopmentMarker) whose fork DLL is missing. fetch-integrations.ps1 still fetches it into
# .cache/packages for the test fixtures.
# OFXR layer built from the djules75 fork 0.2.9.1 (scripts/build-ofxr-djules75.ps1): the DCS-compatible build, used for every framegen profile.
New-Item -ItemType Directory -Path (Join-Path $payloadRoot 'components/ofxr') -Force | Out-Null
$deferredOfxr = Join-Path $payloadRoot 'components/ofxr/XR_APILAYER_XRFrameBridge_diagnostic.dll'
Copy-StampedOutput 'ofxr' 'artifacts/native/ofxr-djules75/XR_APILAYER_XRFrameBridge_diagnostic.dll' $deferredOfxr
Write-Sha256Sidecar $deferredOfxr
# DcsQvCull's and pupil shift's functional parts and dcs-cpu-opt, started at the top; then DcsQvCull alone, pupil shift
# alone (their timing tests; the functional ones again only if the first call did not pass them), then BinauralCore
# alone: their timing tests (ctest label alone: DcsQvCull's timing groups and audio clock, the harness's head_pose_cost
# p99 < 20 us, A12 real time) on a PC this release no longer loads.
Wait-NativeBuilds $nativeBuilds
$nativeBuilds = @(Start-NativeBuild 'dcsqvcull' 'build-dcsqvcull.ps1' @{ RunId = $dcsqvRun })
Wait-NativeBuilds $nativeBuilds
$nativeBuilds = @(Start-NativeBuild 'pupil-shift' 'build-pupil-shift.ps1' @{ RunId = $pupilRun })
Wait-NativeBuilds $nativeBuilds
$nativeBuilds = @(Start-NativeBuild 'binaural' 'build-binaural.ps1')
Wait-NativeBuilds $nativeBuilds
$buildStep = 'timing tests verified'
# Timing tests (ctest label alone) left out because the pilot used the PC: the build printed "TIMING TESTS NOT
# VERIFIED" (Write-TimingTestsSkipped, scripts/quiet-lock.ps1) and recorded no test pass. A release to publish (-Sign)
# stops; any other build warns, here and again at its end.
$timingUnverified = @(foreach ($name in 'dcsqvcull', 'pupil-shift', 'binaural', 'dcs-cpu-opt') {
    $log = Join-Path $workspaceRoot "artifacts/native/$name-release.log"
    if ((Test-Path -LiteralPath $log) -and (Select-String -LiteralPath $log -SimpleMatch 'TIMING TESTS NOT VERIFIED' -Quiet)) { $name }
})
if ($timingUnverified.Count) {
    $timingWhy = "the timing tests (ctest label alone) of $($timingUnverified -join ', ') did not run (pilot-busy.flag; artifacts/native/<name>-release.log): build again when the PC is free."
    if ($Sign) { throw "TIMING TESTS NOT VERIFIED: $timingWhy" }
    Write-Warning "TIMING TESTS NOT VERIFIED: $timingWhy"
}
# REVIEW_R3 #5: A12 SKIPPED on a busy PC in its run and in every serial re-run (build-binaural.ps1 prints "A12 NOT
# VERIFIED") is no pass: a release to publish (-Sign) stops; any other build warns, here and again at its end.
$binauralLog = Join-Path $workspaceRoot 'artifacts/native/binaural-release.log'
$a12Unverified = (Test-Path -LiteralPath $binauralLog) -and [bool](Select-String -LiteralPath $binauralLog -SimpleMatch 'A12 NOT VERIFIED' -Quiet)
if ($a12Unverified) {
    $a12Why = "BinauralCore's real-time test (A12) was SKIPPED on a busy PC in every run (artifacts/native/binaural-release.log): close DCS and other heavy programs and build again, or run binaural_core_test --real-time on a quiet PC."
    if ($Sign) { throw $a12Why }
    Write-Warning "A12 NOT VERIFIED. $a12Why"
}
# A check that cannot run (no DCS install, no stock DXBC from fxo.edcz, no GPU, a component not built) SKIPs, and a skip
# never fails a suite. A release to publish stops on any SKIP of any component that scripts/release-skip-allow.txt does
# not list; -AcceptDcsSkips "<why>" builds anyway (recorded).
$buildStep = 'every native check ran'
$skipGates = @((Get-NativeSkipProblems (Join-Path $workspaceRoot 'artifacts/native')), (Get-StampSkipProblems ([ordered]@{ ofxr = (Get-BuildStamp 'ofxr').Skipped; quadviews = (Get-BuildStamp 'quadviews').Skipped })))
foreach ($line in $skipGates.Allowed) { Write-Host "SKIP allowed by scripts/release-skip-allow.txt: $line" }
$skipGateProblems = @(Join-SkipProblems $skipGates)
if ($skipGateProblems.Count) {
    $skipWhy = "$($skipGateProblems.Count) native check(s) did not run:`n  $($skipGateProblems -join "`n  ")`nInstall what is missing (DCS, or set DCS_ROOT; py with zstandard for fxo.edcz; the component named), or list a check in scripts/release-skip-allow.txt with its reason"
    if ($AcceptDcsSkips) { $releaseWaivers.Add((New-ReleaseWaiver 'dcs-skips' $AcceptDcsSkips 'build' ($skipGateProblems -join '; '))); Write-Warning "SKIPs accepted (-AcceptDcsSkips '$AcceptDcsSkips'):`n  $($skipGateProblems -join "`n  ")" }
    elseif ($Sign) { throw "$skipWhy, or build with -AcceptDcsSkips `"<why>`" (recorded in the build record)." }
    else { Write-Warning "$skipWhy. A -Sign build refuses this without -AcceptDcsSkips." }
} else { Write-Host 'Native checks: none skipped outside scripts/release-skip-allow.txt.' }
# The engine DLLs are the ones whose tests passed with the timing run (the dcsqvcull stamp, written by
# build-dcsqvcull.ps1 then): a release to publish refuses anything else; any other build warns.
try { Assert-BuildStampCurrent 'dcsqvcull' -RequireOutputHashes }
catch { if ($Sign) { throw } else { Write-Warning "DcsQvCull: $($_.Exception.Message)" } }
$buildStep = 'package (components, licences, interface render, installer check)'
New-Item -ItemType Directory -Path (Join-Path $payloadRoot 'components/dcsqvcull') -Force | Out-Null
foreach ($source in @('artifacts/native/dcsqvcull/DcsQvCull.dll','artifacts/native/dcsqvcull/DcsQvCullPayload.dll','native/dcsqvcull/lua/DcsQvCull.lua')) {
    $target = Join-Path $payloadRoot ('components/dcsqvcull/' + (Split-Path -Leaf $source))
    if ($source -like '*.dll') { Copy-StampedOutput 'dcsqvcull' $source $target -WarnOnly:(-not $Sign) }
    else { Copy-Item -LiteralPath (Join-Path $workspaceRoot $source) -Destination $target -Force }
    Write-Sha256Sidecar $target
}
$cpuOpt = Join-Path $workspaceRoot 'artifacts/native/dcs-cpu-opt/x86_64-pc-windows-msvc/release/dcs_cpu_opt.dll'
$cpuOptTarget = Join-Path $payloadRoot 'components/dcsqvcull/dcs_cpu_opt.dll'
Copy-Item -LiteralPath $cpuOpt -Destination $cpuOptTarget -Force
Write-Sha256Sidecar $cpuOptTarget
Copy-Item -LiteralPath (Join-Path $workspaceRoot 'native/dcs-cpu-opt/THIRD_PARTY_NOTICES.txt') -Destination (Join-Path $payloadRoot 'licenses/DcsCpuOpt-THIRD-PARTY.txt') -Force
# The engine payload carries the generic HRTF set itself, as the RCDATA resource HRTF_DEFAULT. Checked the way the app
# reads it (DcsVr.Core PeResource: the resource directory's first language of type / name), and byte for byte against
# native/binaural/data: a payload built before the set was made, or from another one, would leave 3D audio greyed out or
# play another set. Read here by Find-PeResource (the same walk in PowerShell): loading the net10.0 DcsVr.Core.dll into
# this pwsh would need pwsh on .NET 10 or later, which the script does not require.
function Find-PeResource([byte[]]$image, [int]$type, [string]$name) {
    function U32([int]$o) { [BitConverter]::ToUInt32($image, $o) }
    function U16([int]$o) { [BitConverter]::ToUInt16($image, $o) }
    $high = [uint32]2147483648; $low = [uint32]2147483647  # a directory entry's "name is a string" / "points to a directory" bit
    try {
        if ($image.Length -lt 0x40 -or (U16 0) -ne 0x5a4d) { return $null }
        $pe = [int](U32 0x3c)
        if ($pe -lt 0 -or $pe + 24 -gt $image.Length -or (U32 $pe) -ne 0x4550) { return $null }
        $sections = U16 ($pe + 6); $optSize = U16 ($pe + 20); $opt = $pe + 24
        $magic = U16 $opt
        if ($magic -eq 0x20b) { $dirs = $opt + 112 } elseif ($magic -eq 0x10b) { $dirs = $opt + 96 } else { return $null }
        $rsrcRva = U32 ($dirs + 16)
        if ($rsrcRva -eq 0) { return $null }
        $table = $opt + $optSize
        $offset = {
            param([uint32]$rva)
            for ($i = 0; $i -lt $sections; $i++) {
                $sh = $table + 40 * $i
                $va = U32 ($sh + 12); $size = [Math]::Max((U32 ($sh + 8)), (U32 ($sh + 16))); $raw = U32 ($sh + 20)
                if ($rva -ge $va -and $rva -lt $va + $size) { return [int64]$raw + ($rva - $va) }
            }
            return -1
        }
        $root = & $offset $rsrcRva
        if ($root -lt 0) { return $null }
        # A directory's entry matching an id ($id) or a string name ($text); returns its offset field, or $null.
        $entry = {
            param([int64]$dir, $id, $text)
            $count = (U16 ($dir + 12)) + (U16 ($dir + 14))
            for ($i = 0; $i -lt $count; $i++) {
                $e = $dir + 16 + 8 * $i
                $n = U32 $e
                if ($n -band $high) {
                    if ($null -eq $text) { continue }
                    $at = $root + ($n -band $low)
                    $len = U16 $at
                    if ([string]::Equals([Text.Encoding]::Unicode.GetString($image, $at + 2, $len * 2), $text, [StringComparison]::OrdinalIgnoreCase)) { return U32 ($e + 4) }
                } elseif ($null -ne $id -and $n -eq $id) { return U32 ($e + 4) }
            }
            return $null
        }
        $t = & $entry $root $type $null
        if ($null -eq $t -or -not ($t -band $high)) { return $null }
        $nm = & $entry ($root + ($t -band $low)) $null $name
        if ($null -eq $nm -or -not ($nm -band $high)) { return $null }
        $nameDir = $root + ($nm -band $low)
        if ((U16 ($nameDir + 12)) + (U16 ($nameDir + 14)) -eq 0) { return $null }
        $lang = U32 ($nameDir + 16 + 4)
        if ($lang -band $high) { return $null }
        $data = $root + $lang
        $at2 = & $offset (U32 $data)
        $dataSize = [int](U32 ($data + 4))
        if ($at2 -lt 0 -or $at2 + $dataSize -gt $image.Length) { return $null }
        $bytes = [byte[]]::new($dataSize)
        [Array]::Copy($image, $at2, $bytes, 0, $dataSize)
        return , $bytes
    } catch { return $null }  # a malformed image (an offset past its end): no resource
}
if (Test-Path -LiteralPath (Join-Path $hrtfData 'sadie2_ku100.dcshrtf')) {
    $payloadImage = [IO.File]::ReadAllBytes((Join-Path $payloadRoot 'components/dcsqvcull/DcsQvCullPayload.dll'))
    $embeddedHrtf = Find-PeResource $payloadImage 10 'HRTF_DEFAULT'
    $expectedHrtf = [IO.File]::ReadAllBytes((Join-Path $hrtfData 'sadie2_ku100.dcshrtf'))
    if ($null -eq $embeddedHrtf) { throw 'DcsQvCullPayload.dll has no HRTF_DEFAULT resource: rebuild the engine module (scripts/build-dcsqvcull.ps1) now that native/binaural/data has the generic set.' }
    if (-not [System.Linq.Enumerable]::SequenceEqual([byte[]]$embeddedHrtf, $expectedHrtf)) { throw "DcsQvCullPayload.dll embeds another HRTF set ($($embeddedHrtf.Length) bytes) than native/binaural/data/sadie2_ku100.dcshrtf: rebuild the engine module." }
    Write-Output "DcsQvCullPayload.dll embeds the generic HRTF set ($($expectedHrtf.Length) bytes, as native/binaural/data)."
}
# 2026-12-13: a lever the app turns on by default must be in the payload, not its stand-in (the SRV tail trim shipped as
# the stand-in: review of 4c7af9b9..7e02de74). The stand-ins log "not in this build" with the lever's name.
# Outside the HRTF check above, so a -LocalOnly build without the HRTF set runs it too.
$payloadText = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes((Join-Path $payloadRoot 'components/dcsqvcull/DcsQvCullPayload.dll')))
if ($payloadText.Contains('srv tail trim: not in this build')) { throw 'DcsQvCullPayload.dll has the SRV tail trim stand-in, but the app turns SrvTailTrim on with State filter: build it with DCSQV_DEV_SRVTRIM=ON (scripts/build-dcsqvcull.ps1).' }
Write-Output 'DcsQvCullPayload.dll has the SRV tail trim (not its stand-in).'
New-Item -ItemType Directory -Path (Join-Path $payloadRoot 'components/pupilshift') -Force | Out-Null
$pupilShift = Join-Path $payloadRoot 'components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll'
Copy-Item -LiteralPath (Join-Path $workspaceRoot 'artifacts/native/pupil-shift/XR_APILAYER_DCSVR_pupil_shift.dll') -Destination $pupilShift -Force
Write-Sha256Sidecar $pupilShift
$cheekyDll = Join-Path $payloadRoot 'components/CheekyOpenXRLayer.dll'
Copy-StampedOutput 'cheeky' 'artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll' $cheekyDll
Write-Sha256Sidecar $cheekyDll
foreach ($filename in @('XR_APILAYER_MBUCCHIA_quad_views_foveated.dll','openxr-api-layer.json','settings.cfg')) {
    $target = Join-Path $payloadRoot "components/quadviews/$filename"
    if ($filename -like '*.dll') { Copy-StampedOutput 'quadviews' "external/quadviews/bin/x64/Release/$filename" $target }
    else { Copy-Item -LiteralPath (Join-Path $workspaceRoot "external/quadviews/bin/x64/Release/$filename") -Destination $target -Force }
    Write-Sha256Sidecar $target
}
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'installer.ps1') -Destination (Join-Path $payloadRoot 'scripts/installer.ps1') -Force
Copy-Item -LiteralPath (Join-Path $workspaceRoot 'README.md') -Destination (Join-Path $payloadRoot 'README.md') -Force
# The policy's version and corresponding-source name always match this build (GPL source offer).
$policy = Get-Content -LiteralPath (Join-Path $workspaceRoot 'distribution-policy.json') -Raw | ConvertFrom-Json
$policy.version = $version; $policy.correspondingSource = "DcsControl-$version-sources.zip"
$policy | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $payloadRoot 'distribution-policy.json') -Encoding utf8
Get-ChildItem -LiteralPath (Join-Path $workspaceRoot 'docs') -File | Where-Object { $_.Extension -in '.md', '.json', '.png' } |
    ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $payloadRoot 'docs') -Force }
Copy-Item -LiteralPath (Join-Path $workspaceRoot 'docs/screenshots') -Destination (Join-Path $payloadRoot 'docs') -Recurse -Force
$renderStart = [Diagnostics.ProcessStartInfo]::new((Join-Path $releaseRoot 'DcsControl.exe'))
$renderStart.UseShellExecute = $false; $renderStart.CreateNoWindow = $true
$renderRoot = Join-Path $workspaceRoot ('artifacts/web-ui/' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $renderRoot -Force | Out-Null
# The shipped interface previews are rendered from a neutral demo layout, so no path shows the build machine's user.
$demoRoot = Join-Path ([IO.Path]::GetPathRoot($workspaceRoot)) 'DcsVrDemo'
if (Test-Path -LiteralPath $demoRoot) { Remove-Item -LiteralPath $demoRoot -Recurse -Force }
New-Item -ItemType Directory -Path $demoRoot -Force | Out-Null
$renderStart.Environment['DCSVR_SMOKE_DEMO_ROOT'] = $demoRoot
$renderStart.ArgumentList.Add('--web-smoke'); $renderStart.ArgumentList.Add((Join-Path $renderRoot 'interface'))
# The demo folder at the drive root goes in every case; a failed render keeps its folder (interface-checks.json says why).
try {
    $renderProcess = [Diagnostics.Process]::Start($renderStart)
    if (-not $renderProcess.WaitForExit(120000)) { $renderProcess.Kill($true); throw "Release interface render timed out (see $renderRoot)." }
    if ($renderProcess.ExitCode -ne 0) { throw "Release interface render failed (see $renderRoot)." }
    $renderProcess.Dispose()
} finally { Remove-Item -LiteralPath $demoRoot -Recurse -Force -ErrorAction SilentlyContinue }
# The checks and the render list ship (support reads them); the preview images themselves (about 100 PNGs, 12 MB, read
# by nothing at runtime) stay next to the release in artifacts/release/DcsControl-<version>-interface.
$previewRoot = Join-Path $workspaceRoot "artifacts/release/DcsControl-$version-interface"
if (Test-Path -LiteralPath $previewRoot) { Remove-Item -LiteralPath $previewRoot -Recurse -Force }
New-Item -ItemType Directory -Path $previewRoot -Force | Out-Null
Get-ChildItem -LiteralPath $renderRoot -File | Where-Object { $_.Name -like 'interface-*.png' } | Copy-Item -Destination $previewRoot -Force
Get-ChildItem -LiteralPath $renderRoot -File | Where-Object { $_.Name -eq 'interface-checks.json' -or $_.Name -eq 'interface-renders.json' } | Copy-Item -Destination (Join-Path $payloadRoot 'docs') -Force
Remove-Item -LiteralPath $renderRoot -Recurse -Force -ErrorAction SilentlyContinue # copied out; nothing else reads it
# The render list names each image by its file name only: the build folder (and the build machine's user name) never ships.
$rendersFile = Join-Path $payloadRoot 'docs/interface-renders.json'
$renders = @(Get-Content -LiteralPath $rendersFile -Raw | ConvertFrom-Json)
foreach ($render in $renders) { if ($render.PSObject.Properties['path']) { $render.path = Split-Path -Leaf $render.path } }
ConvertTo-Json -InputObject $renders -Depth 8 | Set-Content -LiteralPath $rendersFile -Encoding utf8
Copy-Item -LiteralPath $rendersFile -Destination $previewRoot -Force
if ($renders.Count -eq 0 -or @($renders | Where-Object { -not (Test-Path -LiteralPath (Join-Path $previewRoot $_.path)) }).Count) { throw 'Release interface preview is incomplete.' }
Copy-Item -LiteralPath (Join-Path $workspaceRoot 'LICENSE') -Destination (Join-Path $payloadRoot 'licenses/Manager-GPL-3.0.txt') -Force
# The WebView2 SDK's licence files come from the package version the app references (one place: DcsVr.App.csproj).
$webView2 = ([xml](Get-Content -LiteralPath (Join-Path $workspaceRoot 'src/DcsVr.App/DcsVr.App.csproj') -Raw)).SelectSingleNode("//PackageReference[@Include='Microsoft.Web.WebView2']").Version
if (-not $webView2) { throw 'DcsVr.App.csproj does not reference Microsoft.Web.WebView2.' }
Copy-Item -LiteralPath (Join-Path $workspaceRoot ".cache/nuget/microsoft.web.webview2/$webView2/LICENSE.txt") -Destination (Join-Path $payloadRoot 'licenses/WebView2-SDK.txt') -Force
Copy-Item -LiteralPath (Join-Path $workspaceRoot ".cache/nuget/microsoft.web.webview2/$webView2/NOTICE.txt") -Destination (Join-Path $payloadRoot 'licenses/WebView2-NOTICE.txt') -Force
# PureHDF (MIT), the SOFA reader DcsVr.Core references (one place: DcsVr.Core.csproj). Its package carries no licence
# file, so the pinned version's repository texts are kept in src/DcsVr.Core/ThirdParty/PureHDF: its MIT licence and the
# BSD licence of the C-Blosc2 code it includes.
$pureHdf = ([xml](Get-Content -LiteralPath (Join-Path $workspaceRoot 'src/DcsVr.Core/DcsVr.Core.csproj') -Raw)).SelectSingleNode("//PackageReference[@Include='PureHDF']").Version
if ($pureHdf -ne '[2.2.0]') { throw "DcsVr.Core.csproj references PureHDF $pureHdf; src/DcsVr.Core/ThirdParty/PureHDF and docs/THIRD_PARTY.md record 2.2.0." }
if (-not (Test-Path -LiteralPath (Join-Path $payloadRoot 'PureHDF.dll'))) { throw 'The published application lacks PureHDF.dll (the SOFA import).' }
$pureHdfLicences = Join-Path $workspaceRoot 'src/DcsVr.Core/ThirdParty/PureHDF'
Copy-Item -LiteralPath (Join-Path $pureHdfLicences 'LICENSE.md') -Destination (Join-Path $payloadRoot 'licenses/PureHDF-MIT.txt') -Force
Copy-Item -LiteralPath (Join-Path $pureHdfLicences '3rd-party-licenses.md') -Destination (Join-Path $payloadRoot 'licenses/PureHDF-third-party.md') -Force
Copy-Item -LiteralPath (Join-Path $pureHdfLicences 'C-Blosc2-LICENSE.txt') -Destination (Join-Path $payloadRoot 'licenses/PureHDF-C-Blosc2-BSD-3-Clause.txt') -Force
Copy-Item -LiteralPath (Join-Path $workspaceRoot 'external/cheeky/LICENSE') -Destination (Join-Path $payloadRoot 'licenses/Cheeky-GPL-3.0.txt') -Force
Copy-Item -LiteralPath (Join-Path $workspaceRoot '.cache/packages/ofxr/LICENSE') -Destination (Join-Path $payloadRoot 'licenses/OFXR-LGPL-3.0.txt') -Force
Copy-Item -LiteralPath (Join-Path $workspaceRoot 'external/ofxr-djules75/LICENSE') -Destination (Join-Path $payloadRoot 'licenses/OFXR-djules75-LGPL-3.0.txt') -Force
Copy-Item -LiteralPath (Join-Path $workspaceRoot 'external/ofxr-djules75/THIRD_PARTY.md') -Destination (Join-Path $payloadRoot 'licenses/OFXR-djules75-THIRD_PARTY.md') -Force
Copy-Item -LiteralPath (Join-Path $workspaceRoot 'external/quadviews/LICENSE') -Destination (Join-Path $payloadRoot 'licenses/QuadViews-MIT.txt') -Force
Copy-Item -LiteralPath (Join-Path $workspaceRoot 'external/quadviews/THIRD_PARTY') -Destination (Join-Path $payloadRoot 'licenses/QuadViews-THIRD-PARTY.txt') -Force
Copy-Item -LiteralPath (Join-Path $workspaceRoot 'external/quadviews/external/OpenXR-MixedReality/NOTICE') -Destination (Join-Path $payloadRoot 'licenses/OpenXR-MixedReality-NOTICE.txt') -Force
Copy-Item -LiteralPath (Join-Path $workspaceRoot 'external/quadviews/packages/Microsoft.Windows.ImplementationLibrary.1.0.220201.1/LICENSE') -Destination (Join-Path $payloadRoot 'licenses/WIL-MIT.txt') -Force
Copy-Item -LiteralPath (Join-Path $workspaceRoot 'external/quadviews/packages/Microsoft.Windows.ImplementationLibrary.1.0.220201.1/ThirdPartyNotices.txt') -Destination (Join-Path $payloadRoot 'licenses/WIL-ThirdPartyNotices.txt') -Force
Copy-Item -LiteralPath (Join-Path $workspaceRoot '.cache/packages/cheeky/licenses') -Destination (Join-Path $payloadRoot 'licenses/Cheeky-dependencies') -Recurse -Force
Copy-Item -LiteralPath (Join-Path $workspaceRoot 'external/sboys/LICENCE.md') -Destination (Join-Path $payloadRoot 'licenses/Sboys-GPL-2.0.md') -Force
# The generic HRTF set embedded in the engine payload (SADIE II, Apache-2.0): its licence and its NOTICE (attribution and
# the changes made), checked present above.
if (Test-Path -LiteralPath (Join-Path $hrtfData 'sadie2_ku100.dcshrtf')) {
    Copy-Item -LiteralPath (Join-Path $hrtfData 'SADIE_II_LICENSE.txt') -Destination (Join-Path $payloadRoot 'licenses/SADIE-II-Apache-2.0.txt') -Force
    Copy-Item -LiteralPath (Join-Path $hrtfData 'NOTICE') -Destination (Join-Path $payloadRoot 'licenses/SADIE-II-NOTICE.txt') -Force
}
$presets = & $dotnet (Join-Path $payloadRoot 'DcsVr.Cli.dll') presets
if ($LASTEXITCODE -ne 0 -or -not $presets) { throw 'Preset export failed.' }
$presets | Set-Content -LiteralPath (Join-Path $payloadRoot 'profiles/presets.json') -Encoding utf8
@'
@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0files\scripts\installer.ps1" -Action Install -InstallPrerequisites
pause
'@ | Set-Content -LiteralPath (Join-Path $releaseRoot 'Install DCS Control.cmd') -Encoding ascii
# One line ending in exit: the uninstaller removes this file, and cmd must not read it again afterwards.
@'
@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\installer.ps1" -Action Uninstall -RestoreDcs & pause & exit /b
'@ | Set-Content -LiteralPath (Join-Path $payloadRoot 'Uninstall.cmd') -Encoding ascii
# The top of the release folder also holds a short README next to the launcher and the installer command.
@"
DCS Control $version
====================

Start: double-click DcsControl.exe (it can stay in this folder, anywhere you like).
Install with a Start menu entry: double-click "Install DCS Control.cmd".
(DcsControl-$version-Setup.exe on the Releases page installs it in one step, with Start menu and desktop shortcuts.)

The files folder holds the rest of the app: leave it next to DcsControl.exe.

Guide: https://github.com/NIGos/dcs-control/blob/main/docs/USER_GUIDE.md
Problems and results: https://github.com/NIGos/dcs-control/issues
"@ | Set-Content -LiteralPath (Join-Path $releaseRoot 'README.txt') -Encoding utf8
$files = Get-ChildItem -LiteralPath $releaseRoot -Recurse -File | Where-Object { $_.Name -ne 'release-manifest.json' } | ForEach-Object {
    @{ path=[IO.Path]::GetRelativePath($releaseRoot,$_.FullName); sha256=(Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant(); bytes=$_.Length }
}
$manifest = @{ schemaVersion=1; product='DcsControl'; version=$version; files=@($files) }
if ($sourceCommit) { $manifest.commit = $sourceCommit }
$manifest | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $releaseRoot 'release-manifest.json') -Encoding utf8
& (Join-Path $payloadRoot 'scripts/installer.ps1') -Action Verify -Destination (Join-Path $workspaceRoot 'artifacts/installer-verify') -NoShortcut
if ($LASTEXITCODE -ne 0) { throw 'Release integrity check failed.' }
# Again on the packaged files: what Add-KnownComponents found before the tests, and any file that check does not name.
$buildStep = 'KnownComponents.txt'
$componentsRoot = Join-Path $payloadRoot 'components'
Add-KnownComponents @(foreach ($sha in Get-ChildItem -LiteralPath $componentsRoot -Recurse -File -Filter '*.sha256' | Sort-Object FullName) {
    @{ Name = [IO.Path]::GetRelativePath($componentsRoot, $sha.FullName).Replace('\', '/') -replace '\.sha256$', ''; Hash = (Get-Content -LiteralPath $sha.FullName -Raw).Trim().Split(' ')[0].ToLowerInvariant() }
})
$buildStep = 'ZIP, setup and signatures'
$releaseZip = $releaseRoot + '.zip'
if (Test-Path -LiteralPath $releaseZip) { Remove-Item -LiteralPath $releaseZip }
[IO.Compression.ZipFile]::CreateFromDirectory($releaseRoot, $releaseZip, [IO.Compression.CompressionLevel]::Optimal, $true)
Write-Sha256Sidecar $releaseZip
# The setup a pilot downloads: native/setup with this ZIP appended (scripts/build-setup.ps1). It and the ZIP are signed
# with the release key (scripts/sign-release.ps1); DCS Control's updater installs only a setup whose signature verifies.
$setup = Join-Path $workspaceRoot "artifacts/release/DcsControl-$version-Setup.exe"
& (Join-Path $PSScriptRoot 'build-setup.ps1') -Package $releaseZip -Output $setup | Out-Null
Write-Sha256Sidecar $setup
if ($LocalOnly) {
    # Signatures of an earlier build were removed at the start; none is made.
    Write-Warning 'LOCAL-ONLY package: the setup and the ZIP are not signed. Not for publishing.'
} elseif (-not $Sign) {
    # Only a -Sign build passed the release gates (forced native tests, clean tree): a developer build is not signed.
    Write-Warning 'Unsigned developer build: not for publishing.'
} else {
    & (Join-Path $PSScriptRoot 'sign-release.ps1') -Files $setup, $releaseZip -Required:$Sign
}
# What this build was, for scripts/upload-release.ps1: it uploads only a -Sign build of exactly these files (a developer
# build signed by hand afterwards is refused). Next to the files, never in the ZIP or the setup.
# "waivers": every gate this build lifted (-AcceptDcsSkips, -AcceptOfxrRetries), with its reason, who and when;
# upload-release.ps1 adds its own (-MatrixWaiver, -AcceptOpenBlockers) and prints them all.
[ordered]@{ version = $version; signedRelease = [bool]$Sign; localOnly = [bool]$LocalOnly; commit = $sourceCommit
    zipSha256 = (Get-FileHash -LiteralPath $releaseZip -Algorithm SHA256).Hash.ToLowerInvariant()
    setupSha256 = (Get-FileHash -LiteralPath $setup -Algorithm SHA256).Hash.ToLowerInvariant()
    waivers = @($releaseWaivers) } |
    ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $workspaceRoot "artifacts/release/DcsControl-$version-build.json") -Encoding utf8
if ($a12Unverified) { Write-Warning "A12 NOT VERIFIED (see above): BinauralCore's real-time limits were not checked in this build." }
if ($timingUnverified.Count) { Write-Warning "TIMING TESTS NOT VERIFIED (see above): $($timingUnverified -join ', ')." }
foreach ($waiver in $releaseWaivers) { Write-Warning "WAIVED (in DcsControl-$version-build.json): $(Format-ReleaseWaiver $waiver)" }
Write-Output $setup
Write-Output $releaseZip
$buildStep = 'done'
Write-BuildStatus 'PASS' "$(if ($Sign) { 'signed release' } elseif ($LocalOnly) { 'local-only package, not signed' } else { 'developer build, not signed' })"
Write-Host 'RELEASE BUILD: PASS'
exit 0
