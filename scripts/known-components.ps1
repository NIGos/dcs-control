#Requires -Version 7
# Writes the SHA-256 of this release's files that can land in DCS's own folders into src/DcsVr.Core/KnownComponents.txt
# (scripts/release-gates.ps1 has the list and why). A step of its own, before a signed build: it compiles the DCS engine
# and dcs-cpu-opt, runs no test, deletes nothing and signs nothing. New lines belong into the commit the release is
# built at, and every later step is of that commit, so this comes first: before the script tests and the native tests.
#   pwsh -NoProfile -File scripts\known-components.ps1
# build-release.ps1 -Sign runs it too, after the preflight: with the lines committed it finds nothing new, and the
# compiled engine is used again.
# -Label: what a new line names after the component (default: the version; "dev <commit>-dirty" when the tree has other
# changes than the list itself).
# -AllowDirty: as build-release.ps1's; earlier lines that are not committed are no reason to stop.
# Exit code: 0 the list has every file; 3 the list has lines that are not committed (commit it, then go on); 1 it failed.
param([string]$Label, [switch]$AllowDirty)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'release-gates.ps1')
. (Join-Path $PSScriptRoot 'native-builds.ps1')
. (Join-Path $PSScriptRoot 'build-stamp.ps1')
. (Join-Path $PSScriptRoot 'source-commit.ps1')
$listName = 'src/DcsVr.Core/KnownComponents.txt'
$source = Read-SourceCommit $root
$others = @($source.Changes | Where-Object { -not $_.EndsWith($listName) })
if (-not $Label) { $Label = if ($others.Count) { Get-DeveloperLabel $source } else { & (Join-Path $PSScriptRoot 'version.ps1') } }
# The files of a release, not of an older state: Cheeky as built from the sources here, and an engine with the HRTF set.
Assert-BuildStampCurrent 'cheeky' -RequireOutputHashes
$hrtfMissing = @(Get-MissingHrtfFiles $root)
if ($hrtfMissing.Count) { throw "native/binaural/data lacks $($hrtfMissing -join ', ') (scripts/fetch-hrtf.ps1): the engine would be compiled without the set a release has in it." }
$builds = @((Start-NativeBuild 'dcsqvcull-compile' 'build-dcsqvcull.ps1' @{ BuildOnly = $true }), (Start-NativeBuild 'dcs-cpu-opt-compile' 'build-dcs-cpu-opt.ps1' @{ BuildOnly = $true }))
$failed = @(Wait-NativeBuilds $builds)
if ($failed.Count) { throw (Get-NativeFailureReport $failed) }
$components = @(Get-RecordedComponents $root)
$absent = @($components | Where-Object { -not $_.Hash })
if ($absent.Count) { throw "Not built or fetched here: $($absent.Name -join ', ')." }
$added = @(Add-KnownComponents (Join-Path $root $listName) $components $Label)
foreach ($line in $added) { Write-Host "new: $line" }
$open = -not $AllowDirty -and @($source.Changes | Where-Object { $_.EndsWith($listName) }).Count
if ($added.Count -or $open) {
    Write-Host "KNOWN COMPONENTS: $($added.Count) new line(s)$(if ($open) { ', and earlier ones that are not committed' }). Commit $listName, then go on."
    exit 3
}
Write-Host "KNOWN COMPONENTS: all $($components.Count) files are in $listName."
exit 0
