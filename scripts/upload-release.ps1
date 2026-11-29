#Requires -Version 7
# Uploads this version's published files (the setup, the release ZIP, the sources ZIP when there is one, and their
# .sha256 / .sig files) to the GitHub release -Tag with gh. It refuses unless scripts/test-release.ps1 -Publish passed
# for exactly these files: that run records their hashes in DcsControl-<version>-release-test.json next to them
# (-RecordTested, called by test-release.ps1 only), and a file built, signed or changed since then stops the upload.
# The record also names the commit that was tested and the C# suite's result: a dirty commit, a commit other than the
# package's own (release-manifest.json), or a suite with a failed test stops the upload too.
# Before anything is uploaded it also checks:
#   - -Tag is v<version> (the repository's tags: v0.7.2-preview), and a local tag of that name points at the tested commit;
#   - docs/RELEASE_NOTES.md starts with this version's heading ("# 0.7.2 preview");
#   - a release flight matrix run of this version passed (tools/release-matrix: results.json of a run whose CLI is
#     this version, not partial, and its gate PASS). -MatrixResults names the results.json; without it the newest
#     matching run under artifacts/release-matrix/runs is used. -MatrixWaiver "<why>" uploads without one, and says so;
#   - the version is newer than every published GitHub release other than -Tag (gh release list, read only);
#   - the release -Tag has no assets yet. -Replace replaces them (gh --clobber); without it existing assets stop the upload.
# -CheckOnly: only the checks, nothing is uploaded (the GitHub checks run when -Tag is given). -ReleaseFolder: where
# the files are (default artifacts/release). -GitHubFixture: a JSON file used instead of asking GitHub (tests only):
# { "releases": [ { "tagName": "...", "isDraft": false } ], "assets": { "<tag>": [ "name", ... ] } }.
param([string]$Tag, [string]$ReleaseFolder, [switch]$RecordTested, [switch]$CheckOnly, [switch]$Replace,
    [string]$Commit, [string]$SuiteResult, [string]$ManifestCommit, [string]$ReleaseNotes, [string]$MatrixResults,
    [string]$MatrixWaiver, [string]$GitHubFixture)
$ErrorActionPreference = 'Stop'
$workspaceRoot = Split-Path -Parent $PSScriptRoot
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
# 0.7.2-preview -> ([version]0.7.2, 'preview'); null when it is not a version.
function Split-Version([string]$text) {
    if ($text -notmatch '^v?(?<n>\d+(?:\.\d+){1,3})(?:-(?<s>[0-9A-Za-z.-]+))?$') { return $null }
    , @([version]$Matches.n, [string]$Matches.s)
}
# Whether $a is newer than $b: by number, and at the same number a final release is newer than its preview.
function Test-Newer([string]$a, [string]$b) {
    $x = Split-Version $a; $y = Split-Version $b
    if (-not $x -or -not $y) { throw "Not a version: $(if (-not $x) { $a } else { $b })" }
    if ($x[0] -ne $y[0]) { return $x[0] -gt $y[0] }
    return (-not $x[1]) -and [bool]$y[1]
}

if ($RecordTested) {
    if (-not $Commit) { $Commit = Get-SourceCommit }
    $suite = if ($SuiteResult -and (Test-Path -LiteralPath $SuiteResult)) { Get-Content -LiteralPath $SuiteResult -Raw | ConvertFrom-Json -AsHashtable } else { $null }
    if (-not $ManifestCommit) {
        $manifestPath = Join-Path $ReleaseFolder "DcsControl-$version-win-x64/release-manifest.json"
        if (Test-Path -LiteralPath $manifestPath) { $ManifestCommit = (Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json).commit }
    }
    $record = [ordered]@{ version = $version; publish = $true; testedAt = (Get-Date).ToUniversalTime().ToString('o'); commit = $Commit; manifestCommit = $ManifestCommit
        suite = $(if ($suite) { [ordered]@{ total = $suite.total; passed = $suite.passed; failed = @($suite.failed); requireAll = [bool]$suite.requireAll; only = $suite.only; skipped = @($suite.skipped | ForEach-Object { "$($_.test): $($_.reason)" }) } } else { $null })
        files = Get-Hashes }
    $record | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $stamp -Encoding utf8
    Write-Output "Recorded the tested release files: $stamp"
    return
}
foreach ($name in "DcsControl-$version-Setup.exe", "DcsControl-$version-Setup.exe.sig", "DcsControl-$version-win-x64.zip", "DcsControl-$version-win-x64.zip.sig") {
    if (-not (Test-Path -LiteralPath (Join-Path $ReleaseFolder $name))) { throw "Missing release file: $name. A release is uploaded signed (build-release.ps1 -Sign)." }
}
if (-not (Test-Path -LiteralPath $stamp)) { throw "No passing scripts/test-release.ps1 -Publish run for $version ($stamp is missing). Run it first." }
$tested = Get-Content -LiteralPath $stamp -Raw | ConvertFrom-Json -AsHashtable
if ($tested.version -ne $version -or $tested.publish -ne $true) { throw "$stamp is not a test-release.ps1 -Publish run of $version." }
$now = Get-Hashes
$changed = @($now.Keys | Where-Object { $tested.files[$_] -ne $now[$_] }) + @($tested.files.Keys | Where-Object { -not $now.Contains($_) })
if ($changed.Count) { throw "Changed since test-release.ps1 -Publish passed (run it again): $($changed -join ', ')" }
Write-Output "The release files are the ones test-release.ps1 -Publish passed ($($tested.testedAt))."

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

# The release notes start with this version.
if (-not $ReleaseNotes) { $ReleaseNotes = Join-Path $workspaceRoot 'docs/RELEASE_NOTES.md' }
$heading = if (Test-Path -LiteralPath $ReleaseNotes) { @(Get-Content -LiteralPath $ReleaseNotes | Where-Object { $_ -match '^#\s' } | Select-Object -First 1)[0] } else { $null }
$headingVersion = if ($heading) { ($heading -replace '^#\s+', '').Trim() -replace '\s+', '-' } else { $null }
if ($headingVersion -ne $version) { throw "The release notes ($ReleaseNotes) start with '$heading', not this version ($version, written '# $($version -replace '-', ' ')')." }

# The release flight matrix of this version.
function Get-MatrixVerdict([string]$results) {
    $r = Get-Content -LiteralPath $results -Raw | ConvertFrom-Json
    $folder = Split-Path -Parent $results
    $gateJson = Join-Path $folder 'GATE.json'; $gateMd = Join-Path $folder 'GATE.md'
    $verdict = if (Test-Path -LiteralPath $gateJson) { (Get-Content -LiteralPath $gateJson -Raw | ConvertFrom-Json).verdict }
        elseif (Test-Path -LiteralPath $gateMd) { if ((Get-Content -LiteralPath $gateMd -Raw) -match '\*\*Verdict: PASS\*\*') { 'pass' } else { 'fail' } } else { $null }
    [pscustomobject]@{ Path = $results; Version = [string]$r.package.cliVersion; Partial = [bool]$r.partial; Verdict = $verdict; Created = [string]$r.created; CoreSha256 = [string]$r.package.coreSha256 }
}
$matrixPattern = '(^|\s)' + [regex]::Escape($version) + '(\+[0-9A-Za-z.]+)?$'
if ($MatrixWaiver) { Write-Warning "No release flight matrix check: $MatrixWaiver" }
else {
    $candidates = if ($MatrixResults) { @($MatrixResults) } else {
        $common = try { "$(& git -C $workspaceRoot rev-parse --path-format=absolute --git-common-dir 2>$null)".Trim() } catch { '' }
        $roots = @($workspaceRoot) + @(if ($common) { Split-Path -Parent $common }) | Select-Object -Unique
        @(foreach ($r in $roots) { $runs = Join-Path $r 'artifacts/release-matrix/runs'; if (Test-Path -LiteralPath $runs) { Get-ChildItem -LiteralPath $runs -Directory | Where-Object { $_.Name -notlike '*-dry' } | ForEach-Object { Join-Path $_.FullName 'results.json' } | Where-Object { Test-Path -LiteralPath $_ } } })
    }
    $runs = @(foreach ($c in $candidates) { if (-not (Test-Path -LiteralPath $c)) { throw "No matrix results at $c." }; try { Get-MatrixVerdict $c } catch { Write-Warning "Unreadable matrix results: $c ($_)" } })
    $mine = @($runs | Where-Object { $_.Version -match $matrixPattern } | Sort-Object Created -Descending)
    if (-not $mine.Count) { throw "No release flight matrix run of $version (tools/release-matrix/run-matrix.ps1 with this package's CLI). -MatrixResults names one; -MatrixWaiver `"<why>`" uploads without." }
    $passed = @($mine | Where-Object { -not $_.Partial -and $_.Verdict -eq 'pass' }) | Select-Object -First 1
    if (-not $passed) { throw "The release flight matrix of $version did not pass: $(($mine | ForEach-Object { "$($_.Path) ($(if ($_.Partial) { 'partial, ' })gate $(if ($_.Verdict) { $_.Verdict } else { 'not run' }))" }) -join '; ')" }
    $core = Join-Path $ReleaseFolder "DcsControl-$version-win-x64/files/DcsVr.Core.dll"
    if ($passed.CoreSha256 -and (Test-Path -LiteralPath $core) -and (Get-FileHash -LiteralPath $core -Algorithm SHA256).Hash.ToLowerInvariant() -ne $passed.CoreSha256.ToLowerInvariant()) { Write-Warning "The matrix flew another build of $version (its DcsVr.Core.dll differs from this package's)." }
    Write-Output "Release flight matrix passed: $($passed.Path) ($($passed.Created))."
}

if ($CheckOnly -and -not $Tag) { return }
if (-not $Tag) { throw "Name the GitHub release: -Tag v$version." }
if ($Tag -ne "v$version") { throw "The tag $Tag is not this version's: v$version (scripts/version.ps1)." }
$tagCommit = try { "$(& git -C $workspaceRoot rev-parse --verify --quiet "refs/tags/$Tag^{commit}" 2>$null)".Trim() } catch { '' }
if ($tagCommit -and $tagCommit -ne $tested.commit) { throw "The local tag $Tag points at $tagCommit, not at the tested commit $($tested.commit)." }
if (-not $tagCommit) { Write-Warning "No local tag $Tag yet: tag the tested commit $($tested.commit)." }

# GitHub: the releases (read only) and the assets of this one.
$fixture = if ($GitHubFixture) { Get-Content -LiteralPath $GitHubFixture -Raw | ConvertFrom-Json -AsHashtable } else { $null }
$releases = if ($fixture) { @($fixture.releases) } else {
    $listed = & gh release list --limit 200 --json tagName,isDraft,isPrerelease,publishedAt
    if ($LASTEXITCODE -ne 0) { throw "gh release list failed ($LASTEXITCODE)." }
    @($listed | ConvertFrom-Json -AsHashtable)
}
$newer = @($releases | Where-Object { -not $_.isDraft -and $_.tagName -ne $Tag -and (Split-Version $_.tagName) -and -not (Test-Newer $version ($_.tagName -replace '^v', '')) })
if ($newer.Count) { throw "$version is not newer than the published release$(if ($newer.Count -gt 1) { 's' }) $(($newer | ForEach-Object { $_.tagName }) -join ', '). Raise the version in Directory.Build.props." }
$assets = if ($fixture) { @($fixture.assets[$Tag]) | Where-Object { $_ } } else {
    $view = & gh release view $Tag --json assets 2>&1
    if ($LASTEXITCODE -ne 0) { throw "The GitHub release $Tag was not found (gh release view: $view). Create it first." }
    @(($view | ConvertFrom-Json).assets | ForEach-Object { $_.name })
}
if (@($assets).Count -and -not $Replace) { throw "The release $Tag already has $(@($assets).Count) file(s) ($(@($assets) -join ', ')). -Replace replaces them." }
Write-Output "GitHub: $Tag is newer than every published release$(if (@($assets).Count) { "; its $(@($assets).Count) file(s) will be replaced (-Replace)" } else { ' and has no files yet' })."
if ($CheckOnly) { return }
$clobber = if ($Replace) { @('--clobber') } else { @() }
& gh release upload $Tag @published @clobber
if ($LASTEXITCODE -ne 0) { throw "gh release upload failed ($LASTEXITCODE)." }
Write-Output "Uploaded to $Tag`: $(($published | ForEach-Object { Split-Path -Leaf $_ }) -join ', ')"
