#Requires -Version 7
# Gives this worktree its own .tools (the pinned .NET SDK) and .cache (the pinned upstream packages, WIL, the SADIE II
# HRTF archive, the SDK archive) as COPIES of another checkout's, then checks them with the usual scripts. No junction is
# ever made: a worktree that borrowed these folders through junctions once lost them for every checkout when it was
# removed (2026-12-05). The source is only read.
#   pwsh -File scripts/seed-toolchain.ps1 -From 'E:\path\to\main-checkout'
# Without -From (or when the source lacks something) bootstrap-sdk.ps1 and fetch-integrations.ps1 download the pinned
# files from their official sources and check their digests, as on a new PC.
# .cache\nuget (the release build's packages) is not copied: build-release.ps1 restores it in this worktree.
param([string]$From)
$ErrorActionPreference = 'Stop'
$workspaceRoot = Split-Path -Parent $PSScriptRoot
function Assert-NoLink([string]$Path) {
    $item = Get-Item -LiteralPath $Path -Force -ErrorAction SilentlyContinue
    if ($item -and ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "$Path is a junction or link ($($item.Target)). Remove the link itself (cmd /c rmdir `"$Path`"), never its target, then run this again."
    }
}
foreach ($folder in '.tools', '.cache', '.tools/dotnet', '.cache/packages', '.cache/hrtf') { Assert-NoLink (Join-Path $workspaceRoot $folder) }
if ($From) {
    $source = [IO.Path]::GetFullPath($From)
    if ($source.TrimEnd('\') -eq ([IO.Path]::GetFullPath($workspaceRoot)).TrimEnd('\')) { throw '-From is this worktree.' }
    # robocopy /E copies the tree, /XJ skips junctions in the source instead of following them; nothing is purged here.
    foreach ($folder in '.tools/dotnet', '.cache/packages', '.cache/hrtf') {
        $from = Join-Path $source $folder
        if (-not (Test-Path -LiteralPath $from)) { Write-Warning "$from is missing: left to the download below."; continue }
        & robocopy $from (Join-Path $workspaceRoot $folder) /E /XJ /NFL /NDL /NJH /NJS /NP /R:1 /W:1 | Out-Null
        if ($LASTEXITCODE -ge 8) { throw "Copying $folder from $source failed (robocopy $LASTEXITCODE)." }
    }
    New-Item -ItemType Directory -Path (Join-Path $workspaceRoot '.cache') -Force | Out-Null
    foreach ($file in Get-ChildItem -LiteralPath (Join-Path $source '.cache') -File -ErrorAction SilentlyContinue) {
        Copy-Item -LiteralPath $file.FullName -Destination (Join-Path $workspaceRoot '.cache') -Force
    }
}
# The same checks as on a new PC: the SDK in place (or downloaded and checked), every package archive's digest and the
# pinned upstream revisions (external\* is cloned here when missing, never copied).
$dotnet = & (Join-Path $PSScriptRoot 'bootstrap-sdk.ps1') -Workspace $workspaceRoot
$version = & $dotnet --version
if ($LASTEXITCODE -ne 0) { throw "$dotnet does not run: delete .tools\dotnet in this worktree and run this again." }
Write-Output ".NET SDK $version"
& (Join-Path $PSScriptRoot 'fetch-integrations.ps1') -Workspace $workspaceRoot
