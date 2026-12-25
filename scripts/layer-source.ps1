#Requires -Version 7
# OFXR and Quad Views are built from pinned upstream checkouts in external\. The files DCS Control changes in them, or
# adds, are whole files under native\<layer>\source, at the paths they have upstream: that folder is the source, the
# checkout a product of it. (Until 2026-12 they were patch sets, patches\*; native\<layer>\HISTORY.md finds an old number.)
#   . (Join-Path $PSScriptRoot 'layer-source.ps1')
#   Sync-LayerSource $source $checkout            # the build scripts: the checkout becomes the pin plus the source files
#   Get-LayerSourceDrift $source $checkout        # what differs from that, one line each; nothing when it is exact
# Only files that differ are written, so a build after a change of one file compiles that file, not the whole layer.
$LayerSourceRecord = 'dcs-control-source'  # in the checkout's .git folder: "<sha256> <path>" of what the last sync wrote
function Get-LayerSourcePaths([string]$Source) {
    if (-not (Test-Path -LiteralPath $Source)) { throw "No layer sources in ${Source}: the build would ship the layer without DCS Control's changes." }
    $root = (Resolve-Path -LiteralPath $Source).ProviderPath.TrimEnd('\')
    $paths = @(Get-ChildItem -LiteralPath $root -Recurse -File | ForEach-Object { $_.FullName.Substring($root.Length + 1).Replace('\', '/') } | Sort-Object)
    if (-not $paths.Count) { throw "No layer sources in ${Source}: the build would ship the layer without DCS Control's changes." }
    return $paths
}
# The bytes the file has in the checkout: CRLF, what git writes there (upstream's .gitattributes says text=auto), however
# this repository's copy was edited. A file with a zero byte is not text and stays as it is.
function Get-LayerSourceBytes([string]$Path) {
    $bytes = [IO.File]::ReadAllBytes($Path)
    if ([Array]::IndexOf($bytes, [byte]0) -ge 0) { return , $bytes }
    $latin = [Text.Encoding]::Latin1  # one byte, one character: nothing but the line ends can change
    return , $latin.GetBytes($latin.GetString($bytes).Replace("`r`n", "`n").Replace("`n", "`r`n"))
}
function Get-LayerBytesHash([byte[]]$Bytes) { [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($Bytes)) }
function Invoke-LayerGit([string]$Checkout, [string[]]$Arguments) {
    $lines = @(& git -C $Checkout -c core.quotepath=false @Arguments)
    if ($LASTEXITCODE -ne 0) { throw "git $($Arguments[0]) failed in $Checkout." }
    return $lines
}
# Every path of the checkout that is not as the pinned commit has it (staged or not, untracked files too).
function Get-LayerChangedPaths([string]$Checkout, [string]$Scope = '.') {
    @(Invoke-LayerGit $Checkout @('diff', '--name-only', '--no-renames', 'HEAD', '--', $Scope)) + @(Invoke-LayerGit $Checkout @('ls-files', '--others', '--exclude-standard', '--', $Scope)) | Where-Object { $_ } | Sort-Object -Unique
}
function Get-LayerSourceDrift([string]$Source, [string]$Checkout, [string]$Scope = '.', [string[]]$Ignore = @()) {
    $paths = Get-LayerSourcePaths $Source
    foreach ($path in $paths) {
        $target = Join-Path $Checkout $path
        if (-not (Test-Path -LiteralPath $target -PathType Leaf)) { "missing: $path" }
        elseif ((Get-LayerBytesHash ([IO.File]::ReadAllBytes($target))) -ne (Get-LayerBytesHash (Get-LayerSourceBytes (Join-Path $Source $path)))) { "different: $path" }
    }
    foreach ($path in Get-LayerChangedPaths $Checkout $Scope) { if ($path -notin $paths -and $path -notin $Ignore) { "not in the sources: $path" } }
}
# -Force: also over a file edited by hand in the checkout since the last sync. Without it that stops the build, because
# the edit belongs in native\ and would be lost here.
function Sync-LayerSource([string]$Source, [string]$Checkout, [string]$Scope = '.', [string[]]$Ignore = @(), [switch]$Force) {
    $paths = Get-LayerSourcePaths $Source
    $record = Join-Path "$(Invoke-LayerGit $Checkout @('rev-parse', '--absolute-git-dir'))".Trim() $LayerSourceRecord
    $last = @{}
    if (Test-Path -LiteralPath $record) { foreach ($line in Get-Content -LiteralPath $record) { $last[$line.Substring(65)] = $line.Substring(0, 64) } }
    [void](Invoke-LayerGit $Checkout @('reset', '--quiet'))  # a staged state would be what git restores below
    $stale = @(Get-LayerChangedPaths $Checkout $Scope | Where-Object { $_ -notin $paths -and $_ -notin $Ignore })
    $hashes = [ordered]@{}; $wanted = [ordered]@{}; $edited = [Collections.Generic.List[string]]::new()
    foreach ($path in $paths) {
        $bytes = Get-LayerSourceBytes (Join-Path $Source $path)
        $hashes[$path] = Get-LayerBytesHash $bytes
        $target = Join-Path $Checkout $path
        $now = if (Test-Path -LiteralPath $target -PathType Leaf) { Get-LayerBytesHash ([IO.File]::ReadAllBytes($target)) } else { $null }
        if ($now -eq $hashes[$path]) { continue }
        $wanted[$path] = $bytes
        if ($now -and $last.Contains($path) -and $last[$path] -ne $now) { $edited.Add($path) }
    }
    if ($last.Count) { foreach ($path in $stale) { if (-not $last.Contains($path)) { $edited.Add($path) } } }
    if ($edited.Count -and -not $Force) { throw "Edited in $Checkout since the last build: $($edited -join ', '). Make the change in $Source instead, or restore the file; the build would overwrite it." }
    foreach ($path in $stale) {
        & git -C $Checkout cat-file -e "HEAD:$path" 2>$null
        if ($LASTEXITCODE -eq 0) { [void](Invoke-LayerGit $Checkout @('checkout', '--quiet', 'HEAD', '--', $path)) }
        else { Remove-Item -LiteralPath (Join-Path $Checkout $path) -Force }
    }
    foreach ($path in $wanted.Keys) {
        $target = Join-Path $Checkout $path
        [void](New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force)
        [IO.File]::WriteAllBytes($target, $wanted[$path])
    }
    Set-Content -LiteralPath $record -Encoding utf8NoBOM -Value @($hashes.Keys | ForEach-Object { "$($hashes[$_]) $_" })
    $global:LASTEXITCODE = 0
    $drift = @(Get-LayerSourceDrift $Source $Checkout $Scope $Ignore)
    if ($drift.Count) { throw "$Checkout is not the pinned commit plus ${Source}: $($drift -join '; ')" }
    Write-Host "Layer sources: $($paths.Count) files in $Checkout, $($wanted.Count) written, $($stale.Count) put back to the pinned commit."
}
