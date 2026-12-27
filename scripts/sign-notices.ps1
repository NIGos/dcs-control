# Checks docs/notices/notices.json and signs it: notices.json.sig next to it, the same ECDSA P-256 / SHA-256 / P1363 base64
# signature as a release's files (scripts/sign-release.ps1 does the signing, with the private key from
# %USERPROFILE%\.dcs-control-signing, and checks the result against the public key embedded in the app). DCS Control reads
# the pair from GitHub's main branch (src/DcsVr.Core/Notices.cs) and drops a feed whose signature does not verify.
#   pwsh -File scripts/sign-notices.ps1                 # check and sign docs/notices/notices.json
#   pwsh -File scripts/sign-notices.ps1 -CheckOnly      # check only (no key needed)
#   pwsh -File scripts/sign-notices.ps1 -StampOnly      # write the issue time, no signature (to look at the result)
# The checks are the app's own rules: a notice the app would leave out is an error here.
# Signing writes the feed's issue time first ("issued", UTC, always later than the one in the file): it is inside the
# signed bytes, and the app drops a feed older than the newest one it has kept, so an earlier signed pair cannot be put
# back. Never sign a feed with an "issued" typed by hand or copied from an older file.
param([string]$File = (Join-Path (Split-Path -Parent $PSScriptRoot) 'docs/notices/notices.json'), [switch]$CheckOnly, [switch]$StampOnly,
    [string]$KeyFile = (Join-Path $env:USERPROFILE '.dcs-control-signing\release-signing-key.pem'))
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $File)) { throw "No notice feed at $File." }
$bytes = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $File).Path)
if ($bytes.Length -gt 256KB) { throw 'The feed is larger than 256 KB: the app refuses it.' }
if ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF) { throw 'Save the feed as UTF-8 without a BOM.' }
$text = [Text.UTF8Encoding]::new($false, $true).GetString($bytes)
# Dates stay text (PowerShell 7.5 and later); an older one turns them into DateTime values, accepted below as dates.
$dateKind = if ((Get-Command ConvertFrom-Json).Parameters.ContainsKey('DateKind')) { @{ DateKind = 'String' } } else { @{} }
try { $feed = $text | ConvertFrom-Json -Depth 16 -AsHashtable @dateKind } catch { throw "The feed is not valid JSON: $($_.Exception.Message)" }
if ($feed -isnot [System.Collections.IDictionary]) { throw 'The feed is not a JSON object.' }

$errors = [System.Collections.Generic.List[string]]::new()
$appVersion = '^v?(\d+)\.(\d+)\.(\d+)(?:-[0-9A-Za-z.-]+)?$'
$dcsVersion = '^\d{1,6}(\.\d{1,6}){0,3}$'
function Test-Range($range, [string]$pattern, [string]$where) {
    if ($range -isnot [System.Collections.IDictionary]) { $errors.Add("${where}: a range is {""min"": ..., ""max"": ...}."); return }
    foreach ($end in 'min', 'max') { if ($range.Contains($end) -and ($range[$end] -isnot [string] -or $range[$end] -notmatch $pattern)) { $errors.Add("${where}: $end '$($range[$end])' is not a version.") } }
}
$issued = $null
if ($feed.Contains('issued')) {
    $parsed = [DateTimeOffset]::MinValue
    if ($feed['issued'] -is [datetime]) { $issued = [DateTimeOffset]$feed['issued'] }
    elseif ($feed['issued'] -is [string] -and [DateTimeOffset]::TryParse($feed['issued'], [Globalization.CultureInfo]::InvariantCulture, [Globalization.DateTimeStyles]::AssumeUniversal, [ref]$parsed)) { $issued = $parsed }
    else { $errors.Add("issued is not a date (signing writes it; 2026-12-10T00:00:00Z).") }
    if ($issued -and $issued -gt [DateTimeOffset]::UtcNow.AddMinutes(5)) { Write-Warning "issued ($($feed['issued'])) is in the future: the next signing goes one second past it." }
}
elseif ($CheckOnly) { Write-Warning 'The feed has no issue time yet ("issued"): signing adds it.' }
$ids = @{}
foreach ($n in @($feed['notices'])) {
    if ($null -eq $n) { continue }
    if ($n -is [System.Collections.IDictionary] -and $n.Contains('issued')) { $errors.Add("notice '$($n['id'])': only the feed itself has ""issued"".") }
    $id = $n['id']; $where = "notice '$id'"
    if ($id -isnot [string] -or $id -cnotmatch '^[a-z0-9][a-z0-9._-]{0,63}$') { $errors.Add("${where}: the id must be lower-case letters, digits, '.', '_' or '-' (at most 64).") }
    elseif ($ids.ContainsKey($id)) { $errors.Add("${where}: the id is used twice.") } else { $ids[$id] = $true }
    if ($n['severity'] -notin 'info', 'warning', 'important') { $errors.Add("${where}: severity is info, warning or important.") }
    if ([string]::IsNullOrWhiteSpace($n['title'])) { $errors.Add("${where}: it needs a title.") }
    elseif ($n['title'].Length -gt 120) { $errors.Add("${where}: the title is longer than 120 characters.") }
    if ($n['body'] -and $n['body'].Length -gt 1200) { $errors.Add("${where}: the body is longer than 1200 characters.") }
    if ($n['body'] -match '<[a-zA-Z/]') { Write-Warning "${where}: the body is shown as plain text; markup appears as typed." }
    if ($n.Contains('link') -and ($n['link'] -isnot [string] -or -not $n['link'].StartsWith('https://github.com/NIGos/dcs-control/') -or $n['link'] -match '\.\.|@|\\')) { $errors.Add("${where}: a link must be a page under https://github.com/NIGos/dcs-control/.") }
    $dates = @{}
    foreach ($when in 'start', 'end') {
        if (-not $n.Contains($when)) { continue }
        $parsed = [DateTimeOffset]::MinValue
        if ($n[$when] -is [datetime]) { $dates[$when] = [DateTimeOffset]$n[$when]; continue }
        if ($n[$when] -isnot [string] -or -not [DateTimeOffset]::TryParse($n[$when], [Globalization.CultureInfo]::InvariantCulture, [Globalization.DateTimeStyles]::AssumeUniversal, [ref]$parsed)) { $errors.Add("${where}: $when is not a date (use 2026-12-10T00:00:00Z).") }
        else { $dates[$when] = $parsed }
    }
    if ($dates.Count -eq 2 -and $dates['end'] -le $dates['start']) { $errors.Add("${where}: it ends before it starts.") }
    if ($dates['end'] -and $dates['end'] -lt [DateTimeOffset]::UtcNow) { Write-Warning "${where}: it has already ended." }
    $filters = $n['filters']
    if ($null -ne $filters) {
        if ($filters.Contains('app')) { Test-Range $filters['app'] $appVersion "$where app" }
        if ($filters.Contains('dcs')) { Test-Range $filters['dcs'] $dcsVersion "$where dcs" }
        foreach ($route in @($filters['routes'])) { if ($null -ne $route -and $route -notin 'pimax', 'steamvr', 'virtualdesktop', 'metalink', 'desktop') { $errors.Add("${where}: unknown route '$route' (pimax, steamvr, virtualdesktop, metalink, desktop).") } }
        foreach ($feature in @($filters['features'])) { if ($null -ne $feature -and $feature -cnotin 'engine', 'cpuOpt', 'frameGeneration', 'dlss5', 'quadViews', 'depthBoost', 'pupilShift', 'audio', 'cpuBoost') { $errors.Add("${where}: unknown feature '$feature'.") } }
    }
}
foreach ($v in @($feed['verifiedDcsBuilds'])) {
    if ($null -eq $v) { continue }
    Test-Range $v['app'] $appVersion 'verifiedDcsBuilds app'
    foreach ($build in @($v['builds'])) { if ($build -isnot [string] -or $build -notmatch $dcsVersion) { $errors.Add("verifiedDcsBuilds: '$build' is not a DCS build.") } }
}
if ($errors.Count) { $errors | ForEach-Object { Write-Error $_ -ErrorAction Continue }; throw "$($errors.Count) problem(s) in ${File}: nothing signed." }
Write-Output "$File`: $($ids.Count) notice(s), $(@($feed['verifiedDcsBuilds'] | Where-Object { $_ }).Count) verified-build range(s): OK."
if ($CheckOnly) { return }

# The issue time: now, to the second, and always later than the one the file has. Only that value changes in the file
# (the rest stays byte for byte); a feed without it gets it as its first key.
$now = [DateTimeOffset]::UtcNow
$next = [DateTimeOffset]::new($now.Year, $now.Month, $now.Day, $now.Hour, $now.Minute, $now.Second, [TimeSpan]::Zero)
if ($issued -and $next -le $issued) { $u = $issued.ToUniversalTime(); $next = [DateTimeOffset]::new($u.Year, $u.Month, $u.Day, $u.Hour, $u.Minute, $u.Second, [TimeSpan]::Zero).AddSeconds(1) }
$stamp = $next.ToString("yyyy-MM-dd'T'HH:mm:ss'Z'", [Globalization.CultureInfo]::InvariantCulture)
$entry = """issued"": ""$stamp"""
$key = [regex]'(?<!\\)"issued"\s*:\s*"[^"\\]*"'
if ($feed.Contains('issued')) {
    if ($key.Matches($text).Count -ne 1) { throw 'Could not find the feed''s "issued" line to update: write it as "issued": "2026-12-10T00:00:00Z" at the top of the file.' }
    $stamped = $key.Replace($text, $entry, 1)
}
else {
    $open = $text.IndexOf('{'); $newline = if ($text.Contains("`r`n")) { "`r`n" } else { "`n" }
    $stamped = $text.Substring(0, $open + 1) + $newline + '  ' + $entry + ',' + $text.Substring($open + 1)
}
try { $check = $stamped | ConvertFrom-Json -Depth 16 -AsHashtable @dateKind } catch { throw "Writing the issue time broke the feed's JSON: nothing signed. $($_.Exception.Message)" }
$written = if ($check['issued'] -is [datetime]) { [DateTimeOffset]$check['issued'].ToUniversalTime() } else { [DateTimeOffset]::Parse($check['issued'], [Globalization.CultureInfo]::InvariantCulture, [Globalization.DateTimeStyles]::AssumeUniversal) }
if ($written -ne $next -or @($check['notices']).Count -ne @($feed['notices']).Count) { throw 'Writing the issue time changed something else in the feed: nothing signed.' }
$path = (Resolve-Path -LiteralPath $File).Path
[IO.File]::WriteAllBytes($path, [Text.UTF8Encoding]::new($false).GetBytes($stamped))
Write-Output "$File`: issued $stamp."
if ($StampOnly) { Write-Warning 'Not signed: the app drops this feed until sign-notices.ps1 runs without -StampOnly.'; return }
# Not signed after all (no key, a signature that does not check): the file goes back to what it was.
try { & (Join-Path $PSScriptRoot 'sign-release.ps1') -Files $path -Required -KeyFile $KeyFile }
catch { [IO.File]::WriteAllBytes($path, $bytes); throw }
