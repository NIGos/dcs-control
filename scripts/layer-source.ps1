#Requires -Version 7
# OFXR, Quad Views and Cheeky are built from pinned upstream checkouts in external\. The files DCS Control changes in them, or
# adds, are whole files under native\<layer>\source, at the paths they have upstream: that folder is the source, the
# checkout a product of it. (Until 2026-12 they were patch sets, patches\*; native\<layer>\HISTORY.md finds an old number.)
#   . (Join-Path $PSScriptRoot 'layer-source.ps1')
#   $layer = Get-OfxrLayer           # what the layer is made of; Get-QuadViewsLayer, Get-CheekyLayer
#   Sync-LayerSource $layer          # the build scripts: the checkout becomes the pin plus the source files
#   Get-LayerSourceDrift $layer      # what differs from that, one line each; nothing when it is exact
# Only files that differ are written, so a build after a change of one file compiles that file, not the whole layer.

# One function per layer; the build, scripts/assert-components-current.ps1 and the preflight all ask it.
#   Pin       the upstream commit                          Source   our whole files, at upstream's paths
#   Own       more of our files, <path in the checkout> = <file>: the ones other code here reads flat in native\<layer>
#   Scope     the part of the checkout we answer for       LineEnd  what the files get in the checkout
#   Ignore    files the build makes itself after the sync: never written, put back or reported
function Get-OfxrLayer {
    $root = Split-Path -Parent $PSScriptRoot
    [pscustomobject]@{
        Name = 'OFXR'; Function = 'Get-OfxrLayer'; Pin = '8cdee48ec97afc41cff0a48c68a44566643c9943'  # tag 0.2.9.1
        Source = Join-Path $root 'native/ofxr/source'; Checkout = Join-Path $root 'external/ofxr-djules75'
        Own = [ordered]@{}; Scope = '.'; Ignore = @(); LineEnd = "`r`n"
    }
}
function Get-QuadViewsLayer {
    $root = Split-Path -Parent $PSScriptRoot
    $own = [ordered]@{}
    foreach ($name in 'dcsvr_gaze.h', 'dcsvr_focus_area.h', 'dcsvr_headtrack.h', 'dcsvr_perception.h', 'dcsvr_temporal_cs.hlsl', 'dcsvr_depthwarp.h', 'dcsvr_depthwarp_cs.hlsl', 'dcsvr_coverage_cs.hlsl',
        'dcsvr_depthwarp_ps.hlsli', 'dcsvr_depth_import.h', 'dcsvr_depth_export.h', 'dcsvr_framegen.h', 'dcsvr_live.h', 'dcsvr_keys.h', 'dcsvr_twolayer_ps.hlsl', 'dcsvr_threeviews.h', 'dcsvr_bandmatch.h', 'dcsvr_bandmatch_cs.hlsl', 'dcsvr_paths.h') {
        $own["openxr-api-layer/$name"] = Join-Path $root "native/quadviews/$name"
    }
    foreach ($name in 'dcsvr_edge_lead.h', 'dcsvr_edge_gaze.h', 'dcsvr_edge_rim.h', 'dcsvr_edge_rim_ps.hlsl') { $own["openxr-api-layer/$name"] = Join-Path $root "native/quadviews/$name" }
    [pscustomobject]@{
        Name = 'Quad Views'; Function = 'Get-QuadViewsLayer'; Pin = '957ff0327185ea29acc41fc86c4cdc3caf428fb9'  # tag 1.1.3
        Source = Join-Path $root 'native/quadviews/source'; Checkout = Join-Path $root 'external/quadviews'
        # The project's pre-build step rewrites version.h and resource.rc with the same text: no change, nothing to ignore.
        # The whole checkout: settings.cfg and the licence texts beside the layer's folder ship too.
        Own = $own; Scope = '.'; Ignore = @(); LineEnd = "`r`n"
    }
}
function Get-CheekyLayer {
    $root = Split-Path -Parent $PSScriptRoot
    [pscustomobject]@{
        Name = 'Cheeky'; Function = 'Get-CheekyLayer'; Pin = 'd6c18b23d31f7339735114c621bc3f9066e1a32d'  # tag v0.5.4
        Source = Join-Path $root 'native/cheeky/source'; Checkout = Join-Path $root 'external/cheeky'
        # The bytecode of the shaders: its generator (scripts/build-d3d-shaders.py there) runs after the sync and checks it.
        Own = [ordered]@{}; Scope = '.'; Ignore = @('src/d3d_shaders.hpp'); LineEnd = "`n"
    }
}
# The layers whose checkout must be exact before a release (scripts/assert-components-current.ps1, the preflight).
function Get-SourceLayers { Get-OfxrLayer; Get-QuadViewsLayer; Get-CheekyLayer }

# In the checkout's .git folder: "<sha256> <path>" for every file a sync wrote.
$LayerSourceRecord = 'dcs-control-source'
# <path in the checkout> -> <our file>, in order.
function Get-LayerFiles($Layer) {
    $files = [ordered]@{}
    if (Test-Path -LiteralPath $Layer.Source -PathType Container) {
        $root = (Resolve-Path -LiteralPath $Layer.Source).ProviderPath.TrimEnd('\')
        foreach ($file in Get-ChildItem -LiteralPath $root -Recurse -File | Sort-Object FullName) { $files[$file.FullName.Substring($root.Length + 1).Replace('\', '/')] = $file.FullName }
    }
    if (-not $files.Count) { throw "No layer sources in $($Layer.Source): the build would ship the layer without DCS Control's changes." }
    foreach ($path in $Layer.Own.Keys) {
        if ($files.Contains($path)) { throw "$path of $($Layer.Name) is there twice: $($files[$path]) and $($Layer.Own[$path])." }
        if (-not (Test-Path -LiteralPath $Layer.Own[$path] -PathType Leaf)) { throw "$($Layer.Own[$path]) is missing ($($Layer.Name))." }
        $files[$path] = $Layer.Own[$path]
    }
    foreach ($path in $Layer.Ignore) { if ($files.Contains($path)) { throw "$path of $($Layer.Name) is made by the build and cannot be a source file too ($($files[$path]))." } }
    return $files
}
# The bytes with one kind of line end, however the file was edited. A file with a zero byte is not text and stays as it is.
function Convert-LayerLineEnds([byte[]]$Bytes, [string]$LineEnd) {
    if ([Array]::IndexOf($Bytes, [byte]0) -ge 0) { return , $Bytes }
    $latin = [Text.Encoding]::Latin1  # one byte, one character: nothing but the line ends can change
    return , $latin.GetBytes($latin.GetString($Bytes).Replace("`r`n", "`n").Replace("`n", $LineEnd))
}
function Get-LayerSourceBytes($Layer, [string]$File) { return , (Convert-LayerLineEnds ([IO.File]::ReadAllBytes($File)) $Layer.LineEnd) }
function Get-LayerBytesHash([byte[]]$Bytes) { [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($Bytes)) }
# All the layer's files as one hash: what a build was made from.
function Get-LayerSourceHash($Layer) {
    $files = Get-LayerFiles $Layer
    $lines = foreach ($path in $files.Keys) { "$(Get-LayerBytesHash (Get-LayerSourceBytes $Layer $files[$path])) $path" }
    return Get-LayerBytesHash ([Text.Encoding]::UTF8.GetBytes(($lines -join "`n")))
}
function Invoke-LayerGit($Layer, [string[]]$Arguments) {
    $lines = @(& git -C $Layer.Checkout -c core.quotepath=false -c core.safecrlf=false @Arguments)
    if ($LASTEXITCODE -ne 0) { throw "git $($Arguments[0]) failed in $($Layer.Checkout)." }
    return $lines
}
# Null when the checkout is at the pinned commit. Without a .git of its own, git would answer for (and change) this repository.
function Get-LayerPinProblem($Layer) {
    if (-not (Test-Path -LiteralPath (Join-Path $Layer.Checkout '.git'))) { return "no $($Layer.Name) checkout in $($Layer.Checkout)" }
    $head = "$(Invoke-LayerGit $Layer @('rev-parse', 'HEAD'))".Trim()
    if (-not $head.StartsWith($Layer.Pin)) { return "$($Layer.Checkout) is at $head, not at the pinned $($Layer.Name) commit $($Layer.Pin)" }
}
# Every path of the checkout that is not as the pinned commit has it (staged or not, untracked files too).
function Get-LayerChangedPaths($Layer) {
    $paths = @(Invoke-LayerGit $Layer @('diff', '--name-only', '--no-renames', 'HEAD', '--', $Layer.Scope)) + @(Invoke-LayerGit $Layer @('ls-files', '--others', '--exclude-standard', '--', $Layer.Scope))
    return @($paths | Where-Object { $_ } | Sort-Object -Unique)
}
function Get-LayerSourceDrift($Layer) {
    $problem = Get-LayerPinProblem $Layer
    if ($problem) { return $problem }
    $files = Get-LayerFiles $Layer
    foreach ($path in $files.Keys) {
        $target = Join-Path $Layer.Checkout $path
        if (-not (Test-Path -LiteralPath $target -PathType Leaf)) { "missing: $path" }
        elseif ((Get-LayerBytesHash ([IO.File]::ReadAllBytes($target))) -ne (Get-LayerBytesHash (Get-LayerSourceBytes $Layer $files[$path]))) { "different: $path" }
    }
    foreach ($path in Get-LayerChangedPaths $Layer) { if (-not $files.Contains($path) -and $path -notin $Layer.Ignore) { "not in the sources: $path" } }
}
# Which of these files of the checkout hold something the sources never had: not what any commit of this repository has
# in them. A checkout from before the last sync's record, or of an older state, is so told from an edit made by hand.
function Select-LayerHandEdits($Layer, $Files, [string[]]$Paths) {
    if (-not $Paths.Count) { return }
    $known = [Collections.Generic.HashSet[string]]::new()
    $history = @(& git -C $Layer.Source log -m --format= --raw --no-abbrev --no-renames -- . @($Layer.Own.Values) 2>$null)  # nothing in a sources ZIP
    foreach ($line in $history) { if ($line -match '^:\d+ \d+ ([0-9a-f]{40}) ([0-9a-f]{40}) ') { [void]$known.Add($Matches[1]); [void]$known.Add($Matches[2]) } }
    foreach ($path in $Paths) {
        $bytes = Convert-LayerLineEnds ([IO.File]::ReadAllBytes((Join-Path $Layer.Checkout $path))) "`n"
        $blob = [Convert]::ToHexString([Security.Cryptography.SHA1]::HashData([byte[]]([Text.Encoding]::ASCII.GetBytes("blob $($bytes.Length)`0") + $bytes))).ToLowerInvariant()
        if (-not $known.Contains($blob)) { $path }
    }
}
# Stops, with nothing changed, when a file it would overwrite or remove was edited by hand in the checkout: the edit
# belongs in native\. -Force names such files and goes on.
function Sync-LayerSource($Layer, [switch]$Force) {
    $files = Get-LayerFiles $Layer
    $problem = Get-LayerPinProblem $Layer
    if ($problem) { throw "The $($Layer.Name) sources cannot be written: $problem." }
    $checkout = $Layer.Checkout
    $gitFolder = "$(Invoke-LayerGit $Layer @('rev-parse', '--absolute-git-dir'))".Trim()
    $record = Join-Path $gitFolder $LayerSourceRecord
    $written = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    if (Test-Path -LiteralPath $record) { foreach ($line in Get-Content -LiteralPath $record) { [void]$written.Add($line) } }
    $pinned = [Collections.Generic.HashSet[string]]::new([string[]]@(Invoke-LayerGit $Layer @('ls-tree', '-r', '--name-only', 'HEAD')), [StringComparer]::OrdinalIgnoreCase)
    $changed = [Collections.Generic.HashSet[string]]::new([string[]]@(Get-LayerChangedPaths $Layer), [StringComparer]::OrdinalIgnoreCase)
    $stale = @($changed | Where-Object { -not $files.Contains($_) -and $_ -notin $Layer.Ignore } | Sort-Object)
    # Neither upstream's text nor what a sync wrote: perhaps edited.
    $getHash = { param($path) $target = Join-Path $checkout $path; if (Test-Path -LiteralPath $target -PathType Leaf) { Get-LayerBytesHash ([IO.File]::ReadAllBytes($target)) } }
    $isOurs = { param($path, $now) -not $now -or ($pinned.Contains($path) -and -not $changed.Contains($path)) -or $written.Contains("$now $path") }
    $lines = [Collections.Generic.List[string]]::new(); $wanted = [ordered]@{}; $doubtful = [Collections.Generic.List[string]]::new()
    foreach ($path in $files.Keys) {
        $bytes = Get-LayerSourceBytes $Layer $files[$path]
        $hash = Get-LayerBytesHash $bytes; $lines.Add("$hash $path")
        $now = & $getHash $path
        if ($now -eq $hash) { continue }
        $wanted[$path] = $bytes
        if (-not (& $isOurs $path $now)) { $doubtful.Add($path) }
    }
    foreach ($path in $stale) { if (-not (& $isOurs $path (& $getHash $path))) { $doubtful.Add($path) } }
    $edited = @(Select-LayerHandEdits $Layer $files $doubtful)
    if ($edited.Count -and -not $Force) {
        $first = $edited[0]; $place = if ($files.Contains($first)) { $files[$first] } else { Join-Path $Layer.Source $first }
        throw (@("$($Layer.Name): $($edited.Count) file(s) in $checkout hold text that is in no version of our sources: $($edited -join ', '). The build would overwrite it, so it stopped; nothing was changed.",
            "  See it:  git diff --no-index `"$(if (Test-Path -LiteralPath $place) { $place } else { 'NUL' })`" `"$(Join-Path $checkout $first)`"",
            "  Keep it: make the change in $place (never in external\), then build again.",
            "  Drop it: pwsh -NoProfile -Command `". '$PSScriptRoot\layer-source.ps1'; Sync-LayerSource ($($Layer.Function)) -Force`"",
            '  Not an edit of yours? A build that was stopped half-way, or one of a branch never committed, can leave such a file: drop it.') -join "`n")
    }
    if ($edited.Count) { Write-Warning "$($Layer.Name): edits by hand overwritten in ${checkout}: $($edited -join ', ')" }
    # From here on files change. The record first names both the old and the new text, so that a sync killed in between is no edit.
    foreach ($line in $lines) { [void]$written.Add($line) }
    Set-Content -LiteralPath $record -Encoding utf8NoBOM -Value @($written)
    # What the scripts of before 2026-12 kept there: with this in it they start from the pin again instead of trusting the tree.
    Set-Content -LiteralPath (Join-Path $gitFolder 'dcs-control-patches') -Encoding ascii -Value 'native-source synced'
    [void](Invoke-LayerGit $Layer @('reset', '--quiet'))  # a staged state would be what git restores below
    foreach ($path in $stale) {
        if ($pinned.Contains($path)) { [void](Invoke-LayerGit $Layer @('checkout', '--quiet', 'HEAD', '--', $path)) }
        else { Remove-Item -LiteralPath (Join-Path $checkout $path) -Force -ErrorAction SilentlyContinue }
    }
    $temporary = "$record.tmp"
    foreach ($path in $wanted.Keys) {
        $target = Join-Path $checkout $path
        [void](New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force)
        [IO.File]::WriteAllBytes($temporary, $wanted[$path])
        [IO.File]::Move($temporary, $target, $true)  # whole or not at all
    }
    $drift = @(Get-LayerSourceDrift $Layer)
    if ($drift.Count) { throw "$checkout is not the pinned commit plus $($Layer.Source): $($drift -join '; ')" }
    Set-Content -LiteralPath $record -Encoding utf8NoBOM -Value $lines
    $global:LASTEXITCODE = 0
    Write-Host "$($Layer.Name) sources: $($files.Count) files in $checkout, $($wanted.Count) written, $($stale.Count) put back to the pinned commit."
}
