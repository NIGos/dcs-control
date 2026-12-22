# Dot-sourced by scripts/test-release.ps1 and scripts/release-preflight.ps1: the published packages the release test
# updates from, and where they are looked for.
#
# The latest published release: the version nearly every pilot updates from. After a release is published, this is the
# one line to change: its version and GitHub's SHA-256 digest of its ZIP asset, read (not downloaded) with
#   gh release view v<version> --repo <owner>/<name> --json assets --jq '.assets[] | select(.name | endswith("win-x64.zip")) | .digest'
# scripts/release-preflight.ps1 compares both with the tags and with GitHub.
$LatestPublishedRelease = @{ Version = '0.7.8-preview.2'; ZipSha256 = 'c4ae6fdfa591a4649e6f67dbf4cb0b2a613503c9d817b12d5f23a3a39acc7a0f' }
# The first release with an installer, kept as the oldest upgrade: its unpacked folder.
$OldestUpgradeFixture = 'DcsVrControl-0.3.0-preview-win-x64'

# Throws when a v* tag of this checkout is newer than the fixture and older than $Version: the update most pilots make
# would go untested.
. (Join-Path $PSScriptRoot 'release-version.ps1')
function Assert-LatestPublishedFixture([string]$WorkspaceRoot, [string]$Version) {
    $fixture = $LatestPublishedRelease.Version
    $newer = @(& git -C $WorkspaceRoot tag --list 'v*' | ForEach-Object { "$_".Trim() -replace '^v', '' } | Where-Object { (ConvertTo-ReleaseVersion $_) -and (Compare-ReleaseVersion $_ $Version) -lt 0 -and (Compare-ReleaseVersion $_ $fixture) -gt 0 })
    if ($newer.Count) { throw "The release test updates from $fixture, but v$($newer -join ', v') is newer: change the one line in scripts/release-fixtures.ps1 (version and ZIP digest)." }
}

# The folders searched, first hit wins: -FixtureRoot / DCSC_RELEASE_FIXTURES, this checkout's artifacts/release, the main
# checkout's artifacts/release (each worktree has its own artifacts folder, and the fixtures are read-only inputs).
function Get-ReleaseFixtureRoots([string]$WorkspaceRoot, [string]$FixtureRoot) {
    $roots = @()
    foreach ($named in $FixtureRoot, $env:DCSC_RELEASE_FIXTURES) { if ($named) { $roots += [IO.Path]::GetFullPath($named) } }
    $roots += [IO.Path]::GetFullPath((Join-Path $WorkspaceRoot 'artifacts/release'))
    $common = @(try { & git -C $WorkspaceRoot rev-parse --path-format=absolute --git-common-dir 2>$null } catch { })
    $gitFolder = if ($common.Count) { "$($common[-1])".Trim() } else { '' }
    if ($gitFolder) { $roots += [IO.Path]::GetFullPath((Join-Path (Split-Path -Parent $gitFolder) 'artifacts/release')) }
    $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    @($roots | Where-Object { $seen.Add($_) })
}
# The unpacked 0.3.0 package (the folder with its release-manifest.json), or $null.
function Find-OldestUpgradeFixture([string[]]$Roots) {
    foreach ($root in $Roots) {
        $folder = Join-Path $root $OldestUpgradeFixture
        if (Test-Path -LiteralPath (Join-Path $folder 'release-manifest.json')) { return $folder }
    }
    return $null
}
# The latest published package: Folder (unpacked, with its release-manifest.json) or Zip (the published asset, to be
# checked against its .sha256 and the digest above, then unpacked by the caller); $null when neither is anywhere.
function Find-LatestPublishedFixture([string[]]$Roots) {
    $version = $LatestPublishedRelease.Version
    foreach ($root in $Roots) {
        $folder = Join-Path $root "published-$version/DcsControl-$version-win-x64"
        if (Test-Path -LiteralPath (Join-Path $folder 'release-manifest.json')) { return [pscustomobject]@{ Folder = $folder; Zip = $null } }
        if (Test-Path -LiteralPath "$folder.zip") { return [pscustomobject]@{ Folder = $null; Zip = "$folder.zip" } }
    }
    return $null
}
# What to do when a fixture is missing, for the messages of both scripts.
function Get-ReleaseFixtureHelp([string[]]$Roots) {
    $version = $LatestPublishedRelease.Version
    "Looked in: $($Roots -join '; '). The 0.3.0 one is the unzipped published $OldestUpgradeFixture.zip in a folder of that name. " +
    "The $version one is the published asset: gh release download v$version --pattern 'DcsControl-$version-win-x64.zip*' --dir <a new empty folder>, " +
    "then move the ZIP and its .sha256 into <one of those folders>\published-$version."
}
