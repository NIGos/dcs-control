#Requires -Version 7
# Fails unless the upstream trees in external\ are the ones the checked-out scripts and sources produce: Quad Views, OFXR
# and Cheeky were each built from them (scripts/build-stamp.ps1), and the checkouts are exactly the pinned commit plus
# our files of today (scripts/layer-source.ps1): an edit made by hand there would be packed, and may have been built in.
# scripts/package-sources.py runs it before it packs external\*: the sources archive must match what ships, and
# external\ holds whatever was built last, on any branch.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'build-stamp.ps1')
. (Join-Path $PSScriptRoot 'layer-source.ps1')
foreach ($component in @('quadviews', 'ofxr', 'cheeky')) { Assert-BuildStampCurrent $component }
foreach ($layer in Get-SourceLayers) {
    $drift = @(Get-LayerSourceDrift $layer)
    if ($drift.Count) { throw "The $($layer.Name) checkout is not the pinned commit plus our sources ($($drift -join '; ')). Run its build script, then try again." }
}
Write-Output 'Components current: Quad Views, OFXR and Cheeky were built from this checkout.'
