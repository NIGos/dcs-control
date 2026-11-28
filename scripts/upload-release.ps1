#Requires -Version 7
# Uploads this version's published files (the setup, the release ZIP, the sources ZIP when there is one, and their
# .sha256 / .sig files) to the GitHub release -Tag with gh. It refuses unless scripts/test-release.ps1 -Publish passed
# for exactly these files: that run records their hashes in DcsControl-<version>-release-test.json next to them
# (-RecordTested, called by test-release.ps1 only), and a file built, signed or changed since then stops the upload.
# -CheckOnly: only the check, nothing is uploaded. -ReleaseFolder: where the files are (default artifacts/release).
param([string]$Tag, [string]$ReleaseFolder, [switch]$RecordTested, [switch]$CheckOnly)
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
if ($RecordTested) {
    @{ version = $version; publish = $true; testedAt = (Get-Date).ToUniversalTime().ToString('o'); files = Get-Hashes } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $stamp -Encoding utf8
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
if ($CheckOnly) { return }
if (-not $Tag) { throw 'Name the GitHub release: -Tag v<version>.' }
& gh release upload $Tag @published --clobber
if ($LASTEXITCODE -ne 0) { throw "gh release upload failed ($LASTEXITCODE)." }
Write-Output "Uploaded to $Tag`: $(($published | ForEach-Object { Split-Path -Leaf $_ }) -join ', ')"
