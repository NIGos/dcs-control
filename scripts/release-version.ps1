# Dot-sourced by the release scripts: the updater's version rules (ReleaseVersion in src/DcsVr.Core/Updates.cs), so a
# version the scripts accept is one the app parses, and "newer" means what the updater means by it.
#   ConvertTo-ReleaseVersion '0.7.4-preview.2' -> @{ Numbers = 0,7,4; Suffix = 'preview.2' }, null when it is not one.
#   Compare-ReleaseVersion $a $b -> -1, 0 or 1 (throws when either is not a version).
#   Select-NotOlder $version $tag $tags -> the release tags among $tags that $version is not newer than, $tag itself and
#     names that are no version left out: a release may go out only when there is none.

function ConvertTo-ReleaseVersion([string]$text) {
    if ($null -eq $text -or $text.Length -gt 80) { return $null }
    # ASCII digits only, as the app's pattern.
    $match = [regex]::Match($text.Trim(), '^v?([0-9]{1,6})\.([0-9]{1,6})\.([0-9]{1,6})(?:-([0-9A-Za-z]+(?:\.[0-9A-Za-z]+)*))?$', [Text.RegularExpressions.RegexOptions]::CultureInvariant)
    if (-not $match.Success) { return $null }
    [pscustomobject]@{ Numbers = @([int]$match.Groups[1].Value, [int]$match.Groups[2].Value, [int]$match.Groups[3].Value); Suffix = $match.Groups[4].Value }
}

function Select-NotOlder([string]$Version, [string]$Tag, [string[]]$Tags) {
    $Tags | ForEach-Object { "$_".Trim() } | Where-Object { $_ -and $_ -ne $Tag -and (ConvertTo-ReleaseVersion $_) -and (Compare-ReleaseVersion $Version $_) -le 0 }
}
function Compare-ReleaseVersion([string]$a, [string]$b) {
    $x = ConvertTo-ReleaseVersion $a; $y = ConvertTo-ReleaseVersion $b
    if (-not $x -or -not $y) { throw "Not a version: $(if (-not $x) { $a } else { $b })" }
    for ($i = 0; $i -lt 3; $i++) { if ($x.Numbers[$i] -ne $y.Numbers[$i]) { return [Math]::Sign($x.Numbers[$i] - $y.Numbers[$i]) } }
    # A release without a suffix is above its pre-releases.
    if ($x.Suffix.Length -eq 0 -or $y.Suffix.Length -eq 0) { return ([int]($x.Suffix.Length -eq 0)) - ([int]($y.Suffix.Length -eq 0)) }
    $mine = $x.Suffix.Split('.'); $theirs = $y.Suffix.Split('.')
    for ($i = 0; $i -lt [Math]::Min($mine.Length, $theirs.Length); $i++) {
        $p = $mine[$i]; $q = $theirs[$i]
        $pNumber = $p -match '^[0-9]+$'; $qNumber = $q -match '^[0-9]+$'
        if ($pNumber -and $qNumber) {
            $pt = $p.TrimStart('0'); $qt = $q.TrimStart('0')
            $order = if ($pt.Length -ne $qt.Length) { $pt.Length.CompareTo($qt.Length) } else { [string]::CompareOrdinal($pt, $qt) }
        }
        elseif ($pNumber -ne $qNumber) { $order = if ($pNumber) { -1 } else { 1 } }
        else { $order = [string]::Compare($p, $q, [StringComparison]::OrdinalIgnoreCase) }
        if ($order -ne 0) { return [Math]::Sign($order) }
    }
    return [Math]::Sign($mine.Length.CompareTo($theirs.Length))
}
