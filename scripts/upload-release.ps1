#Requires -Version 7
# Uploads this version's published files (the setup, the release ZIP, the sources ZIP, which is required, and their
# .sha256 / .sig files) to the GitHub release -Tag with gh. It refuses unless scripts/test-release.ps1 -Publish passed
# for exactly these files: that run records their hashes in DcsControl-<version>-release-test.json next to them
# (-RecordTested, called by test-release.ps1 only), and a file built, signed or changed since then stops the upload.
# The record also names the commit that was tested and the C# suite's result: a dirty commit, a commit other than the
# package's own (release-manifest.json), or a suite with a failed test stops the upload too.
# Before anything is uploaded it also checks:
#   - the setup and the ZIP are those of a build-release.ps1 -Sign build (DcsControl-<version>-build.json): a
#     developer build signed by hand afterwards is refused;
#   - -Tag is v<version> (the repository's tags: v0.7.2-preview). The tag exists here or on origin (git ls-remote,
#     read only), and wherever it exists it points at the tested commit;
#   - docs/RELEASE_NOTES.md starts with this version's heading ("# 0.7.2 preview");
#   - the C# suite skipped nothing outside scripts/release-skip-allow.txt and the DLSS 5 deployment cases ran;
#     -TestWaiver "<why>" uploads without (recorded like -MatrixWaiver);
#   - the newest complete release flight matrix run of this version passed (tools/release-matrix: results.json of a run
#     whose CLI is this version, with every scene of matrix.json measured, and its gate PASS against a -Baseline that has
#     them all too), and it flew the DcsVr.Core.dll (coreSha256) and the engine payload (payloadSha256, installed by the
#     package) inside the ZIP published here. -MatrixResults
#     names the results.json, or a folder of runs; without it the runs under
#     artifacts/release-matrix/runs are used. -MatrixWaiver "<why>" uploads without a passing one: every matrix problem
#     is then a warning that names the reason, and the upload writes the waiver (reason, the problems it lifted, who,
#     when) into DcsControl-<version>-build.json ("waivers") before anything goes to GitHub;
#   - the Retest queue (docs/MEASUREMENTS.md, or -RetestQueue <file>) has no row with "Blocks release" yes that is not
#     closed (State done / closed / PASS). -AcceptOpenBlockers "Q48, Q49" uploads with exactly those open (recorded the
#     same way); an open blocker it does not name still stops the upload. Checked with -Tag (an upload always has one);
#     -CheckOnly without -Tag only lists them. With -GitHubFixture the queue is the fixture's "retestQueue" file, and
#     unchecked (said) when the fixture names none;
#   - the version is one the updater reads, and newer than every published GitHub release other than -Tag (gh release
#     list, read only), by the updater's rules (scripts/release-version.ps1);
#   - the release -Tag has no assets yet. -Replace replaces them (gh --clobber) and deletes its assets that are not
#     among the files published here; on a release that is already published (not a draft) it also needs
#     -ReplacePublished, since pilots may be downloading those files. Without -Replace existing assets stop the upload.
# The script never publishes a release: create it on GitHub as a draft, upload into it, check it, then publish it there.
# Uploading into a release that is already published is allowed (the first upload of a release made public too early)
# and warned about: its files appear one by one.
# -CheckOnly: only the checks, nothing is uploaded (the GitHub checks run when -Tag is given). -ReleaseFolder: where
# the files are (default artifacts/release). -GitHubFixture: a JSON file used instead of asking GitHub and origin (tests
# only; with it the gh commands that would change GitHub are only printed, never run):
# { "releases": [ { "tagName": "...", "isDraft": false } ], "assets": { "<tag>": [ "name", ... ] },
#   "remoteTags": { "<tag>": "<commit>" }, "localTags": { "<tag>": "<commit>" } }. Without "localTags" the local tag is
#   read from git as always; a tag missing from "remoteTags" is missing on origin.
param([string]$Tag, [string]$ReleaseFolder, [switch]$RecordTested, [switch]$CheckOnly, [switch]$Replace, [switch]$ReplacePublished,
    [string]$Commit, [string]$SuiteResult, [string]$ManifestCommit, [string]$ReleaseNotes, [string]$MatrixResults,
    [string]$MatrixWaiver, [int]$NeuralCases, [string]$TestWaiver, [string]$GitHubFixture, [string]$AcceptOpenBlockers, [string]$RetestQueue)
$ErrorActionPreference = 'Stop'
$workspaceRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'release-gates.ps1')  # Get-OpenReleaseBlockers, New-ReleaseWaiver, Add-ReleaseWaiver
$uploadWaivers = [Collections.Generic.List[object]]::new()
$version = & (Join-Path $PSScriptRoot 'version.ps1')
if (-not $ReleaseFolder) { $ReleaseFolder = Join-Path $workspaceRoot 'artifacts/release' }
$stamp = Join-Path $ReleaseFolder "DcsControl-$version-release-test.json"
# The files that get published: one list for the stamp and the upload, so they cannot drift apart.
$published = foreach ($name in "DcsControl-$version-Setup.exe", "DcsControl-$version-win-x64.zip", "DcsControl-$version-sources.zip") {
    $file = Join-Path $ReleaseFolder $name
    if (Test-Path -LiteralPath $file) { $file; foreach ($side in '.sha256', '.sig') { if (Test-Path -LiteralPath ($file + $side)) { $file + $side } } }
}
function Get-Hashes { $map = [ordered]@{}; foreach ($file in $published) { $map[(Split-Path -Leaf $file)] = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant() }; $map }
# The checkout's commit, "-dirty" after it when the tree has uncommitted or untracked paths; null outside git.
function Get-SourceCommit {
    $head = try { "$(& git -C $workspaceRoot rev-parse HEAD 2>$null)".Trim() } catch { '' }
    if ($head -notmatch '^[0-9a-f]{40,64}$') { return $null }
    $changes = @(& git -C $workspaceRoot status --porcelain 2>$null)
    if ($changes.Count) { "$head-dirty" } else { $head }
}
# The updater's version rules (ReleaseVersion): a tag the app ignores is never uploaded, and "newer" is what it means
# by newer (0.7.4-preview.2 above 0.7.4-preview.1, a release above its previews).
. (Join-Path $PSScriptRoot 'release-version.ps1')
function Test-Newer([string]$a, [string]$b) { (Compare-ReleaseVersion $a $b) -gt 0 }

if ($RecordTested) {
    if (-not $Commit) { $Commit = Get-SourceCommit }
    $suite = if ($SuiteResult -and (Test-Path -LiteralPath $SuiteResult)) { Get-Content -LiteralPath $SuiteResult -Raw | ConvertFrom-Json -AsHashtable } else { $null }
    if (-not $ManifestCommit) {
        $manifestPath = Join-Path $ReleaseFolder "DcsControl-$version-win-x64/release-manifest.json"
        if (Test-Path -LiteralPath $manifestPath) { $ManifestCommit = (Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json).commit }
    }
    $record = [ordered]@{ version = $version; publish = $true; testedAt = (Get-Date).ToUniversalTime().ToString('o'); commit = $Commit; manifestCommit = $ManifestCommit
        suite = $(if ($suite) { [ordered]@{ total = $suite.total; passed = $suite.passed; failed = @($suite.failed); requireAll = [bool]$suite.requireAll; only = $suite.only; skipped = @($suite.skipped | ForEach-Object { "$($_.test): $($_.reason)" }) } } else { $null })
        neuralDeploymentCases = $NeuralCases
        files = Get-Hashes }
    $record | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $stamp -Encoding utf8
    Write-Output "Recorded the tested release files: $stamp"
    return
}
if (-not (ConvertTo-ReleaseVersion $version)) { throw "The version $version (Directory.Build.props) is not one DCS Control's updater reads: it would never offer this release." }
foreach ($name in "DcsControl-$version-Setup.exe", "DcsControl-$version-Setup.exe.sig", "DcsControl-$version-win-x64.zip", "DcsControl-$version-win-x64.zip.sig") {
    if (-not (Test-Path -LiteralPath (Join-Path $ReleaseFolder $name))) { throw "Missing release file: $name. A release is uploaded signed (build-release.ps1 -Sign)." }
}
# The corresponding source goes with every release (distribution-policy.json names it): made after the build, before
# test-release.ps1 -Publish (py -3 scripts/package-sources.py).
foreach ($name in "DcsControl-$version-sources.zip", "DcsControl-$version-sources.zip.sha256") {
    if (-not (Test-Path -LiteralPath (Join-Path $ReleaseFolder $name))) { throw "Missing release file: $name. Make it after the build and before test-release.ps1 -Publish (py -3 scripts/package-sources.py)." }
}
if (-not (Test-Path -LiteralPath $stamp)) { throw "No passing scripts/test-release.ps1 -Publish run for $version ($stamp is missing). Run it first." }
$tested = Get-Content -LiteralPath $stamp -Raw | ConvertFrom-Json -AsHashtable
if ($tested.version -ne $version -or $tested.publish -ne $true) { throw "$stamp is not a test-release.ps1 -Publish run of $version." }
$now = Get-Hashes
$changed = @($now.Keys | Where-Object { $tested.files[$_] -ne $now[$_] }) + @($tested.files.Keys | Where-Object { -not $now.Contains($_) })
if ($changed.Count) { throw "Changed since test-release.ps1 -Publish passed (run it again): $($changed -join ', ')" }
Write-Output "The release files are the ones test-release.ps1 -Publish passed ($($tested.testedAt))."
# Built with -Sign (forced native tests, clean tree), and these are that build's files: a developer build signed by
# hand afterwards carries valid signatures but skipped those gates.
$buildRecord = Join-Path $ReleaseFolder "DcsControl-$version-build.json"
if (-not (Test-Path -LiteralPath $buildRecord)) { throw "No build record ($buildRecord): build the release with build-release.ps1 -Sign." }
$built = Get-Content -LiteralPath $buildRecord -Raw | ConvertFrom-Json -AsHashtable
if ($built.version -ne $version -or $built.signedRelease -ne $true) { throw "The package was not built with build-release.ps1 -Sign ($buildRecord): a developer build is never published, also when signed afterwards." }
$builtZip = Join-Path $ReleaseFolder "DcsControl-$version-win-x64.zip"; $builtSetup = Join-Path $ReleaseFolder "DcsControl-$version-Setup.exe"
if ([string]$built.zipSha256 -ne (Get-FileHash -LiteralPath $builtZip -Algorithm SHA256).Hash.ToLowerInvariant() -or
    [string]$built.setupSha256 -ne (Get-FileHash -LiteralPath $builtSetup -Algorithm SHA256).Hash.ToLowerInvariant()) {
    throw "The setup or the ZIP is not the one build-release.ps1 -Sign made ($buildRecord): build the release with -Sign again."
}

# The commit tested, and the package's own: one clean commit.
if (-not $tested.commit) { throw "$stamp names no commit: test this release again with this version of test-release.ps1." }
if ($tested.commit -like '*-dirty') { throw "The release was tested from a tree with uncommitted changes ($($tested.commit)). Commit, build with -Sign and test again." }
if ($tested.manifestCommit -and $tested.manifestCommit -ne $tested.commit) { throw "The package was built from $($tested.manifestCommit) (release-manifest.json) but tested at $($tested.commit)." }
if (-not $tested.manifestCommit) { Write-Warning 'The package names no commit (release-manifest.json): it was built outside a git checkout.' }
# The C# suite: run by every -Publish test, no failed test.
if (-not $tested.suite) { throw "$stamp has no C# suite result: test-release.ps1 -Publish runs DcsVr.Tests; test again." }
if (@($tested.suite.failed).Count) { throw "The C# suite failed in the release test: $(@($tested.suite.failed) -join ', ')" }
if ($tested.suite.only) { throw "The C# suite ran only part of its tests (--only '$($tested.suite.only)'): test again with the whole suite." }
Write-Output "Commit $($tested.commit); C# suite $($tested.suite.passed) of $($tested.suite.total) passed$(if (@($tested.suite.skipped).Count) { ", $(@($tested.suite.skipped).Count) skipped" })$(if ($tested.suite.requireAll) { ' (--require-all)' })."
foreach ($skip in @($tested.suite.skipped)) { Write-Output "  SKIP $skip" }
# What that test left out: a C# test skipped outside release-skip-allow.txt, or no DLSS 5 deployment case.
$suiteSkips = Get-SuiteSkipProblems $tested.suite
$untested = @($suiteSkips.Problems) + @(if (-not ([int]$tested.neuralDeploymentCases -gt 0)) { 'the DLSS 5 deployment cases did not run (test-release.ps1 -Publish found no nvngx_dlssnr.dll, or is an older one)' })
if ($untested.Count -and $TestWaiver) {
    Write-Warning "Not tested, waived ($TestWaiver): $($untested -join '; ')"
    $uploadWaivers.Add((New-ReleaseWaiver 'release-test' $TestWaiver 'upload' ($untested -join '; ')))
}
elseif ($untested.Count) { throw "The release test did not run everything:`n  $($untested -join "`n  ")`nRun test-release.ps1 -Publish where they run, list a test in scripts/release-skip-allow.txt with its reason, or upload with -TestWaiver `"<why>`" (recorded in the build record)." }

# The release notes start with this version.
if (-not $ReleaseNotes) { $ReleaseNotes = Join-Path $workspaceRoot 'docs/RELEASE_NOTES.md' }
$heading = if (Test-Path -LiteralPath $ReleaseNotes) { @(Get-Content -LiteralPath $ReleaseNotes | Where-Object { $_ -match '^#\s' } | Select-Object -First 1)[0] } else { $null }
$headingVersion = if ($heading) { ($heading -replace '^#\s+', '').Trim() -replace '\s+', '-' } else { $null }
if ($headingVersion -ne $version) { throw "The release notes ($ReleaseNotes) start with '$heading', not this version ($version, written '# $($version -replace '-', ' ')')." }

# The release flight matrix of this version.
function Get-MatrixVerdict([string]$results) {
    $r = Get-Content -LiteralPath $results -Raw | ConvertFrom-Json
    $folder = Split-Path -Parent $results
    $gateJson = Join-Path $folder 'GATE.json'
    $gate = if (Test-Path -LiteralPath $gateJson) { Get-Content -LiteralPath $gateJson -Raw | ConvertFrom-Json } else { $null }
    $verdict = if ($gate) { $gate.verdict } else { $null }
    # ConvertFrom-Json reads an ISO time as a DateTime: kept in ISO form, so the newest run sorts first.
    $created = if ($r.created -is [datetime] -or $r.created -is [datetimeoffset]) { $r.created.ToString('o') } else { [string]$r.created }
    [pscustomobject]@{ Path = $results; Version = [string]$r.package.cliVersion; Partial = [bool]$r.partial; Verdict = $verdict; Created = $created; CoreSha256 = [string]$r.package.coreSha256
        PayloadSha256 = [string]$r.package.payloadSha256; PayloadFrom = [string]$r.package.payloadFrom; Baseline = $gate.baseline
        Scenes = @($r.scenes | Where-Object { $_.status -eq 'ok' } | ForEach-Object { [string]$_.id }) }
}
# The SHA-256 of one file inside the published ZIP; an entry that is not there stops the check.
function Get-ReleaseZipHash([string]$Entry) {
    $zip = try { [IO.Compression.ZipFile]::OpenRead($builtZip) } catch { throw "The release ZIP cannot be read: $builtZip ($($_.Exception.Message))" }
    try {
        $found = @($zip.Entries | Where-Object { $_.FullName.Replace('\', '/') -eq $Entry })
        if ($found.Count -ne 1) { throw "The release ZIP has no $Entry." }
        $stream = $found[0].Open()
        try { [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($stream)).ToLowerInvariant() } finally { $stream.Dispose() }
    } finally { $zip.Dispose() }
}
$matrixPattern = '(^|\s)' + [regex]::Escape($version) + '(\+[0-9A-Za-z.]+)?$'
# The run that decides is the newest complete one of this version: an older pass does not outvote a newer failure. A
# partial run decides nothing (it is listed when no complete run exists).
function Test-Matrix {
    # -MatrixResults may name a run's results.json, a run folder (results.json inside it) or a folder of runs.
    if ($MatrixResults -and (Test-Path -LiteralPath (Join-Path $MatrixResults 'results.json') -PathType Leaf)) { $MatrixResults = Join-Path $MatrixResults 'results.json' }
    $runFolders = if ($MatrixResults -and (Test-Path -LiteralPath $MatrixResults -PathType Container)) { @($MatrixResults) }
        elseif ($MatrixResults) { @() }
        else {
            $common = try { "$(& git -C $workspaceRoot rev-parse --path-format=absolute --git-common-dir 2>$null)".Trim() } catch { '' }
            $roots = @($workspaceRoot) + @(if ($common) { Split-Path -Parent $common }) | Select-Object -Unique
            @(foreach ($r in $roots) { Join-Path $r 'artifacts/release-matrix/runs' })
        }
    $candidates = if ($MatrixResults -and -not $runFolders.Count) { @($MatrixResults) } else {
        @(foreach ($runs in $runFolders) { if (Test-Path -LiteralPath $runs) { Get-ChildItem -LiteralPath $runs -Directory | Where-Object { $_.Name -notlike '*-dry' } | ForEach-Object { Join-Path $_.FullName 'results.json' } | Where-Object { Test-Path -LiteralPath $_ } } })
    }
    $runs = @(foreach ($c in $candidates) { if (-not (Test-Path -LiteralPath $c)) { throw "No matrix results at $c." }; try { Get-MatrixVerdict $c } catch { Write-Warning "Unreadable matrix results: $c ($_)" } })
    $mine = @($runs | Where-Object { $_.Version -match $matrixPattern } | Sort-Object Created -Descending)
    if (-not $mine.Count) { throw "No release flight matrix run of $version (tools/release-matrix/run-matrix.ps1 with this package's CLI). -MatrixResults names one; -MatrixWaiver `"<why>`" uploads without." }
    $describe = { param($run) "$($run.Path) ($(if ($run.Partial) { 'partial, ' })gate $(if ($run.Verdict) { $run.Verdict } else { 'not run' }), $($run.Created))" }
    $newest = @($mine | Where-Object { -not $_.Partial }) | Select-Object -First 1
    if (-not $newest) { throw "The release flight matrix of $version did not pass: no complete run, only $(($mine | ForEach-Object { & $describe $_ }) -join '; ')" }
    if ($newest.Verdict -ne 'pass') { throw "The release flight matrix of $version did not pass: its newest complete run is $(& $describe $newest)." }
    $want = @((Get-Content -LiteralPath (Join-Path $workspaceRoot 'tools/release-matrix/matrix.json') -Raw | ConvertFrom-Json).scenes | ForEach-Object { [string]$_.id })
    $notFlown = @($want | Where-Object { $_ -notin $newest.Scenes })
    if ($notFlown.Count) { throw "The release flight matrix run $($newest.Path) did not measure $($notFlown -join ', ') (tools/release-matrix/matrix.json): fly the whole matrix, or -MatrixWaiver `"<why>`"." }
    # What flew, against the files inside the ZIP that is published (an unpacked folder next to it can be another build's).
    if ($newest.PayloadFrom -ne 'installed by the package') {
        throw "The release flight matrix of $version flew an engine payload the package did not install ($(if ($newest.PayloadFrom) { $newest.PayloadFrom } else { 'not said' })): fly it with this package, or -MatrixWaiver `"<why>`"."
    }
    foreach ($flown in @(@{ Name = 'DcsVr.Core.dll'; Entry = 'DcsVr.Core.dll'; Hash = $newest.CoreSha256; What = 'another build' }, @{ Name = 'DcsQvCullPayload.dll'; Entry = 'components/dcsqvcull/DcsQvCullPayload.dll'; Hash = $newest.PayloadSha256; What = 'another engine payload' })) {
        if (-not $flown.Hash) { throw "The matrix run $($newest.Path) names no $($flown.Name) hash: whether it flew this release is not known. Fly the matrix again, or -MatrixWaiver `"<why>`"." }
        if ((Get-ReleaseZipHash "DcsControl-$version-win-x64/files/$($flown.Entry)") -ne $flown.Hash.ToLowerInvariant()) {
            throw "The release flight matrix flew $($flown.What) than this release's: the $($flown.Name) of $($newest.Path) differs from the one in the ZIP. Fly the matrix with this package, or -MatrixWaiver `"<why>`"."
        }
    }
    # A run without -Baseline judged only the cost rule: a regression against the last release went unchecked.
    if (-not $newest.Baseline) { throw "The release flight matrix run $($newest.Path) was flown without -Baseline (cost rule only): fly it with -Baseline set to the previous release's results.json, or -MatrixWaiver `"<why>`"." }
    $uncompared = @($want | Where-Object { $_ -notin @($newest.Baseline.scenes) })
    if ($newest.Baseline.partial -or $uncompared.Count) {
        throw "The baseline of the release flight matrix run $($newest.Path) $(if (-not $newest.Baseline.PSObject.Properties['scenes']) { 'does not say which scenes it measured (an older GATE.json: run tools/release-matrix/compare-matrix.ps1 again)' } else { "is incomplete (missing: $(if ($uncompared.Count) { $uncompared -join ', ' } else { 'parts' }))" }): compare with a complete run, or -MatrixWaiver `"<why>`"."
    }
    Write-Output "Release flight matrix passed: $($newest.Path) ($($newest.Created))."
}
if ($MatrixWaiver) {
    Write-Warning "Release flight matrix waived: $MatrixWaiver"
    $lifted = try { Test-Matrix | Out-Null; 'nothing (the matrix passed)' } catch { Write-Warning "Waived ($MatrixWaiver): $($_.Exception.Message)"; $_.Exception.Message }
    $uploadWaivers.Add((New-ReleaseWaiver 'matrix' $MatrixWaiver 'upload' $lifted))
}
else { Test-Matrix }

# The Retest queue's open release blockers (docs/MEASUREMENTS.md, "### Release": "the next release is not built until
# each is closed"). Read before the GitHub checks; refused only with -Tag (below), listed here in any case.
$fixture = if ($GitHubFixture) { Get-Content -LiteralPath $GitHubFixture -Raw | ConvertFrom-Json -AsHashtable } else { $null }
$queueFile = if ($RetestQueue) { $RetestQueue } elseif ($fixture) { if ($fixture.Contains('retestQueue')) { [string]$fixture.retestQueue } else { $null } } else { Join-Path $workspaceRoot 'docs/MEASUREMENTS.md' }
$acceptedBlockers = @(ConvertTo-QueueIds $AcceptOpenBlockers)
$openBlockers = @(); $refusedBlockers = @()
if ($queueFile) {
    $openBlockers = @(Get-OpenReleaseBlockers $queueFile)
    $refusedBlockers = @($openBlockers | Where-Object { $acceptedBlockers -notcontains $_.Id })
    $describeBlockers = { param($rows) ($rows | ForEach-Object { "$($_.Id) $($_.Item) [$($_.State)]" }) -join '; ' }
    if (-not $openBlockers.Count) { Write-Output "Retest queue: no open release blocker ($queueFile)." }
    elseif (-not $refusedBlockers.Count) {
        Write-Warning "Retest queue: open release blockers accepted by -AcceptOpenBlockers: $(& $describeBlockers $openBlockers)"
        $uploadWaivers.Add((New-ReleaseWaiver 'open-blockers' $AcceptOpenBlockers 'upload' (& $describeBlockers $openBlockers)))
    }
    elseif ($CheckOnly -and -not $Tag) { Write-Warning "Retest queue: the upload refuses these open release blockers: $(& $describeBlockers $refusedBlockers) (close them, or -AcceptOpenBlockers `"$(($refusedBlockers | ForEach-Object Id) -join ', ')`")." }
    $unknownAccepted = @($acceptedBlockers | Where-Object { $_ -notin @($openBlockers | ForEach-Object Id) })
    if ($unknownAccepted.Count) { Write-Warning "-AcceptOpenBlockers names $($unknownAccepted -join ', '), which are not open release blockers of the Retest queue." }
} else { Write-Warning 'Retest queue not checked: the GitHub fixture names no "retestQueue" file (tests only).' }

if ($CheckOnly -and -not $Tag) { return }
if ($refusedBlockers.Count) {
    throw "The Retest queue has open release blockers: $(($refusedBlockers | ForEach-Object { "$($_.Id) [$($_.State)]" }) -join '; ') (docs/MEASUREMENTS.md, Retest queue, Release). Close them, or upload with -AcceptOpenBlockers `"$(($refusedBlockers | ForEach-Object Id) -join ', ')`" (recorded in the build record)."
}
if (-not $Tag) { throw "Name the GitHub release: -Tag v$version." }
if ($Tag -ne "v$version") { throw "The tag $Tag is not this version's: v$version (scripts/version.ps1)." }
# The tag here and on origin (read only). An annotated tag is followed to its commit (ls-remote's ^{} line).
function Get-LocalTagCommit {
    if ($fixture -and $fixture.Contains('localTags')) { return [string]$fixture.localTags[$Tag] }
    try { "$(& git -C $workspaceRoot rev-parse --verify --quiet "refs/tags/$Tag^{commit}" 2>$null)".Trim() } catch { '' }
}
function Get-RemoteTagCommit {
    if ($fixture) { return [string]$(if ($fixture.remoteTags) { $fixture.remoteTags[$Tag] }) }
    $lines = @(& git -C $workspaceRoot ls-remote origin "refs/tags/$Tag" "refs/tags/$Tag^{}" 2>$null)
    if ($LASTEXITCODE -ne 0) { throw "git ls-remote origin failed ($LASTEXITCODE): the tag $Tag on origin could not be read." }
    $refs = @{}; foreach ($line in $lines) { $sha, $ref = "$line" -split '\s+', 2; if ($ref) { $refs[$ref.Trim()] = $sha.Trim() } }
    if ($refs.Contains("refs/tags/$Tag^{}")) { $refs["refs/tags/$Tag^{}"] } elseif ($refs.Contains("refs/tags/$Tag")) { $refs["refs/tags/$Tag"] } else { '' }
}
$tagCommit = Get-LocalTagCommit; $remoteTagCommit = Get-RemoteTagCommit
if ($tagCommit -and $tagCommit -ne $tested.commit) { throw "The local tag $Tag points at $tagCommit, not at the tested commit $($tested.commit)." }
if ($remoteTagCommit -and $remoteTagCommit -ne $tested.commit) { throw "The tag $Tag on origin points at $remoteTagCommit, not at the tested commit $($tested.commit)." }
if (-not $tagCommit -and -not $remoteTagCommit) { throw "There is no tag $Tag, here or on origin: tag the tested commit $($tested.commit) and push the tag." }
if (-not $tagCommit) { Write-Warning "No local tag $Tag (origin has it at the tested commit)." }
if (-not $remoteTagCommit) { Write-Warning "The tag $Tag is not on origin yet: push it (git push origin $Tag) before publishing the release." }

# GitHub: the releases (read only) and the assets of this one.
$releases = if ($fixture) { @($fixture.releases) } else {
    $listed = & gh release list --limit 200 --json tagName,isDraft,isPrerelease,publishedAt
    if ($LASTEXITCODE -ne 0) { throw "gh release list failed ($LASTEXITCODE)." }
    @($listed | ConvertFrom-Json -AsHashtable)
}
$newer = @($releases | Where-Object { -not $_.isDraft -and $_.tagName -ne $Tag -and (ConvertTo-ReleaseVersion $_.tagName) -and -not (Test-Newer $version ($_.tagName -replace '^v', '')) })
if ($newer.Count) { throw "$version is not newer than the published release$(if ($newer.Count -gt 1) { 's' }) $(($newer | ForEach-Object { $_.tagName }) -join ', '). Raise the version in Directory.Build.props." }
# This release's files and whether it is still a draft, through the same seam (the fixture's release entry, or gh).
if ($fixture) {
    $assets = @(@($fixture.assets[$Tag]) | Where-Object { $_ })
    $entry = @($releases | Where-Object { $_.tagName -eq $Tag }) | Select-Object -First 1
    if (-not $entry) { throw "The GitHub release $Tag was not found (fixture). Create it first." }
    $isDraft = [bool]$entry.isDraft
} else {
    $view = & gh release view $Tag --json assets,isDraft 2>&1
    if ($LASTEXITCODE -ne 0) { throw "The GitHub release $Tag was not found (gh release view: $view). Create it first." }
    $viewed = $view | ConvertFrom-Json
    $assets = @($viewed.assets | ForEach-Object { $_.name })
    $isDraft = [bool]$viewed.isDraft
}
$publishedNames = @($published | ForEach-Object { Split-Path -Leaf $_ })
$stale = @($assets | Where-Object { $publishedNames -notcontains $_ })
if ($assets.Count -and -not $Replace) { throw "The release $Tag already has $($assets.Count) file(s) ($($assets -join ', ')). -Replace replaces them." }
if ($assets.Count -and -not $isDraft -and -not $ReplacePublished) {
    throw "The release $Tag is already published and has $($assets.Count) file(s): pilots may be downloading them. -Replace -ReplacePublished replaces them anyway; a draft release is safer."
}
if (-not $isDraft) { Write-Warning "The release $Tag is already published: its files appear one by one while they upload. Upload into a draft and publish it last." }
Write-Output "GitHub: $Tag is newer than every published release ($(if ($isDraft) { 'draft' } else { 'published' }))$(if ($assets.Count) { "; its $($assets.Count) file(s) will be replaced (-Replace)$(if ($stale.Count) { ", $($stale.Count) not published here deleted: $($stale -join ', ')" })" } else { ' and has no files yet' })."
# Every gate lifted for this release, the build's and this upload's: the upload's are written into the build record
# first (a waiver is never silent), then all are printed for the release text.
$buildWaivers = @($built['waivers'] | Where-Object { $_ })
if ($CheckOnly) {
    foreach ($w in $buildWaivers) { Write-Warning "WAIVED at build: $(Format-ReleaseWaiver $w)" }
    foreach ($w in $uploadWaivers) { Write-Warning "WAIVED (the upload records it): $(Format-ReleaseWaiver $w)" }
    return
}
foreach ($w in $uploadWaivers) { Add-ReleaseWaiver $buildRecord $w }
$allWaivers = @($buildWaivers) + @($uploadWaivers)
if ($allWaivers.Count) {
    Write-Warning "This release lifts $($allWaivers.Count) gate(s), recorded in $buildRecord; say so in the release text:"
    foreach ($w in $allWaivers) { Write-Warning "  WAIVED: $(Format-ReleaseWaiver $w)" }
}
# The commands that change GitHub. With the fixture they are only printed (tests).
function Invoke-GitHub([string[]]$arguments) {
    if ($fixture) { Write-Output "gh (fixture, not run): $($arguments -join ' ')"; return }
    & gh @arguments
    if ($LASTEXITCODE -ne 0) { throw "gh $($arguments[0..2] -join ' ') failed ($LASTEXITCODE)." }
}
$clobber = if ($Replace) { @('--clobber') } else { @() }
Invoke-GitHub (@('release', 'upload', $Tag) + $published + $clobber)
# Only after the new files are up: what this release had that is not published here goes (an asset of an earlier build).
foreach ($name in $stale) { Invoke-GitHub @('release', 'delete-asset', $Tag, $name, '--yes') }
Write-Output "Uploaded to $Tag`: $($publishedNames -join ', ')$(if ($stale.Count) { "; deleted: $($stale -join ', ')" })"
if ($isDraft) { Write-Output "The release $Tag is still a draft: check it on GitHub, then publish it there." }
