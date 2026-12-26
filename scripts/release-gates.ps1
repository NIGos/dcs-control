# The release gates that read records rather than build anything (opt-review 2026-12-13, COVERAGE gaps 1, 2, 3, 6):
#   . (Join-Path $PSScriptRoot 'release-gates.ps1')
#   Get-NativeSkipProblems   - every native check that did not run (SKIP lists of the builds), less the committed
#                              allowlist scripts/release-skip-allow.txt (build-release.ps1 -Sign refuses them)
#   Get-StampSkipProblems    - the same for the prebuilt OFXR, Quad Views and Cheeky (the "skipped" line of their stamps)
#   Get-SuiteSkipProblems    - the same for the C# suite of the release test (upload-release.ps1 refuses them)
#   Get-OpenReleaseBlockers  - Retest queue rows of docs/MEASUREMENTS.md with "Blocks release" yes and not closed
#                              (upload-release.ps1 refuses them)
#   Add-ReleaseWaiver        - an override that was used, written into DcsControl-<version>-build.json ("waivers"), so
#                              no gate is lifted without a trace
#   Get-NewKnownComponents   - the lines src/DcsVr.Core/KnownComponents.txt lacks for this release's files
# Every override has a reason text; nothing here lifts a gate by itself.

# The allowlist: one entry per line, "<regular expression> # <reason>" (the reason is required); # lines and blank
# lines are comments. A SKIP line matching an entry is allowed. Keep it small: each entry is a check a release
# accepts not running on the release PC.
function Read-ReleaseSkipAllowlist([string]$Path) {
    if (-not $Path) { $Path = Join-Path $PSScriptRoot 'release-skip-allow.txt' }
    if (-not (Test-Path -LiteralPath $Path)) { return @() }
    $n = 0
    @(foreach ($line in Get-Content -LiteralPath $Path) {
        $n++
        $text = $line.Trim()
        if (-not $text -or $text.StartsWith('#')) { continue }
        $at = $text.LastIndexOf(' # ')
        if ($at -lt 1 -or -not $text.Substring($at + 3).Trim()) { throw "$Path line ${n}: an entry is '<regular expression> # <reason>', and this one has no reason." }
        $regex = $text.Substring(0, $at).Trim()
        try { [void][regex]::new($regex) } catch { throw "$Path line ${n}: '$regex' is not a regular expression ($($_.Exception.Message))." }
        [pscustomobject]@{ Regex = $regex; Reason = $text.Substring($at + 3).Trim(); Line = $n }
    })
}
# Splits what did not run into the entries the allowlist names (with their reason) and the rest, the problems.
function Split-AllowedSkips([string[]]$Found, [object[]]$Allow) {
    $problems = [Collections.Generic.List[string]]::new(); $allowed = [Collections.Generic.List[string]]::new()
    foreach ($item in $Found) {
        $entry = @($Allow | Where-Object { $item -match $_.Regex }) | Select-Object -First 1
        if ($entry) { $allowed.Add("$item (allowed: $($entry.Reason))") } else { $problems.Add($item) }
    }
    [pscustomobject]@{ Problems = @($problems); Allowed = @($allowed); Missing = @() }
}
# What a signed release refuses, from the native build logs and skip lists of this release:
#   - "NO DCS INSTALL FOUND" (scripts/test-cache.ps1) in the DcsQvCull or dcs-cpu-opt build log;
#   - "DcsQvCull tests: QV_... not set" (a stock kernel missing from fxo.edcz) in the DcsQvCull log;
#   - any line of a test-skips.txt: each build writes one when its tests run, empty when nothing skipped.
# Each is a problem unless an allowlist entry matches its text. Returns { Problems; Allowed; Missing }: Missing names a
# skip list that was not written (the tests did not run, so whether they skip is not known).
$NativeSkipLists = @('dcsqvcull', 'dcs-cpu-opt', 'pupil-shift', 'binaural')
function Get-NativeSkipProblems([string]$NativeRoot, [object[]]$Allow) {
    if ($null -eq $Allow) { $Allow = Read-ReleaseSkipAllowlist }
    $found = [Collections.Generic.List[string]]::new(); $missing = [Collections.Generic.List[string]]::new()
    foreach ($name in $NativeSkipLists) {
        $log = Join-Path $NativeRoot "$name-release.log"
        if (Test-Path -LiteralPath $log) {
            foreach ($hit in @(Select-String -LiteralPath $log -Pattern 'NO DCS INSTALL FOUND', 'DcsQvCull tests: QV_\w+ not set' | ForEach-Object { $_.Line.Trim() } | Select-Object -Unique)) {
                $found.Add("$name log: $($hit -replace '^WARNING:\s*', '')")
            }
        }
        $list = Join-Path $NativeRoot "$name/test-skips.txt"
        if (-not (Test-Path -LiteralPath $list)) { $missing.Add("artifacts/native/$name/test-skips.txt"); continue }
        foreach ($line in @(Get-Content -LiteralPath $list | ForEach-Object { $_.Trim() } | Where-Object { $_ } | Select-Object -Unique)) { $found.Add("${name}: SKIP $($line -creplace '^SKIP:?\s*', '')") }
    }
    $result = Split-AllowedSkips $found $Allow
    $result.Missing = @($missing)
    return $result
}
# $Stamps: component name -> its stamp's "skipped" text (Get-BuildStamp's Skipped): "none", "SKIP a; SKIP b", or nothing
# (a stamp from before the line existed: not known, so refused).
function Get-StampSkipProblems([Collections.IDictionary]$Stamps, [object[]]$Allow) {
    if ($null -eq $Allow) { $Allow = Read-ReleaseSkipAllowlist }
    $found = @(foreach ($name in $Stamps.Keys) {
        if ($Stamps[$name] -eq 'none') { continue }
        foreach ($one in @("$($Stamps[$name])" -split ';' | ForEach-Object { $_.Trim() } | Where-Object { $_ })) { "${name}: SKIP $($one -creplace '^SKIP:?\s*', '')" }
    })
    $result = Split-AllowedSkips $found $Allow
    $result.Missing = @($Stamps.Keys | Where-Object { -not $Stamps[$_] } | ForEach-Object { "the skipped tests in the $_ build stamp" })
    return $result
}
# The problems of several of those results as one list of texts, each missing list named. Result by result: $several.Missing
# on an array of results with nothing in them gives one empty entry per result, which read as "2 check(s) did not run" (and
# stopped a -Sign build) with every check run. No result at all is an error, never an empty list.
function Join-SkipProblems([object[]]$Gates) {
    if (-not $Gates -or $Gates -contains $null) { throw 'Join-SkipProblems: a skip gate gave no result.' }
    foreach ($gate in $Gates) {
        foreach ($problem in $gate.Problems) { $problem }
        foreach ($list in $gate.Missing) { "not recorded: $list (run that component's build script again)" }
    }
}
# $Suite: the release test's record of the C# suite (skipped: "<test>: <reason>" strings).
function Get-SuiteSkipProblems($Suite, [object[]]$Allow) {
    if ($null -eq $Allow) { $Allow = Read-ReleaseSkipAllowlist }
    Split-AllowedSkips @($Suite.skipped | Where-Object { $_ } | ForEach-Object { "suite: SKIP $_" }) $Allow
}

# Every component of a release that can land in DCS's own folders is in src/DcsVr.Core/KnownComponents.txt, so later
# versions recognize its files in DCS even when the record of originals that listed them is gone (Leftovers.cs). New
# lines are written by scripts/known-components.ps1 (its own step, before a signed build) or by a build without -Sign,
# and go into the release commit.
# Only these folders are recorded (Leftovers.RecordedComponentFolders, the app's tests compare the two lists). OFXR,
# Quad Views, pupil shift and CheekyOpenXRLayer.dll are installed only under DCS Control's own profile folder, where
# nothing consults this list. Their earlier lines stay in the file (harmless).
$RecordedComponentFolders = @('cheeky/', 'cheeky-focus/', 'dcsqvcull/')
# Their files that are built here, all but the pinned Cheeky archive's Host: name in the list, path in the checkout,
# sources that make it. Both Cheeky routes ship the loader built here.
$RecordedComponentFiles = @(
    @{ Name = 'cheeky/dxgi.dll'; Path = 'artifacts/native/cheeky/bin/Release/standalone-loader/dxgi.dll' }
    @{ Name = 'cheeky-focus/dxgi.dll'; Path = 'artifacts/native/cheeky/bin/Release/standalone-loader/dxgi.dll' }
    @{ Name = 'cheeky-focus/CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll'; Path = 'artifacts/native/cheeky/bin/Release/CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll' }
    @{ Name = 'cheeky-focus/CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll'; Path = 'artifacts/native/cheeky/bin/Release/CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll' }
    @{ Name = 'cheeky/CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll'; Path = 'artifacts/native/cheeky/bin/Release/stereo/CheekyFoveatedDLSSRuntime.dll' }
    @{ Name = 'dcsqvcull/DcsQvCull.lua'; Path = 'native/dcsqvcull/lua/DcsQvCull.lua' }
    @{ Name = 'dcsqvcull/DcsQvCull.dll'; Path = 'artifacts/native/dcsqvcull/DcsQvCull.dll'; Sources = @('native/dcsqvcull/src/loader.cpp', 'native/dcsqvcull/CMakeLists.txt') }
    @{ Name = 'dcsqvcull/DcsQvCullPayload.dll'; Path = 'artifacts/native/dcsqvcull/DcsQvCullPayload.dll'; Sources = @('native/dcsqvcull/src', 'native/dcsqvcull/CMakeLists.txt', 'native/binaural/src', 'native/binaural/include', 'native/binaural/data') }
    @{ Name = 'dcsqvcull/dcs_cpu_opt.dll'; Path = 'artifacts/native/dcs-cpu-opt/x86_64-pc-windows-msvc/release/dcs_cpu_opt.dll'; Sources = @('native/dcs-cpu-opt/src', 'native/dcs-cpu-opt/Cargo.toml', 'native/dcs-cpu-opt/Cargo.lock') })
# The Cheeky archive the stereo routes' Host comes from (scripts/fetch-integrations.ps1 fetches it).
$CheekyArchive = @{ Path = '.cache/packages/CheekyFoveatedDLSS-0.5.4-Standalone-release.zip'; Sha256 = 'd119a8edaacf0924fa748f6b7a2d13486baa39313e965a3eed6e385234f5116c'; Host = 'CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll' }
# Reads one file of a ZIP: & $Read <its stream>, and returns what that gives; nothing when the ZIP has no such file.
function Read-ZipEntry([string]$Zip, [string]$Name, [scriptblock]$Read) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [IO.Compression.ZipFile]::OpenRead($Zip)
    try {
        $entry = $archive.Entries | Where-Object { $_.FullName.Replace('\', '/') -eq $Name } | Select-Object -First 1
        if (-not $entry) { return }
        $stream = $entry.Open(); try { & $Read $stream } finally { $stream.Dispose() }
    } finally { $archive.Dispose() }
}
# The recorded components of a checkout as { Name; Path; Sources; Hash }: Hash is empty where the file is not there.
function Get-RecordedComponents([string]$Root) {
    foreach ($file in $RecordedComponentFiles) {
        $path = Join-Path $Root $file.Path
        [pscustomobject]@{ Name = $file.Name; Path = $path; Sources = $file.Sources
            Hash = $(if (Test-Path -LiteralPath $path) { (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant() } else { '' }) }
    }
    $zip = Join-Path $Root $CheekyArchive.Path
    [pscustomobject]@{ Name = "cheeky/$($CheekyArchive.Host)"; Path = $zip; Sources = $null
        Hash = "$(if (Test-Path -LiteralPath $zip) { Read-ZipEntry $zip $CheekyArchive.Host { param($stream) (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash.ToLowerInvariant() } })" }
}
# The lines $List lacks for these components ({ Name; Hash }), "<sha256> <component> (<label>)": each hash once, and
# only those of $RecordedComponentFolders.
function Get-NewKnownComponents([string]$List, [object[]]$Components, [string]$Label) {
    $known = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($line in [IO.File]::ReadAllText($List) -split "`n") { $token = ($line -split ' ', 2)[0].Trim(); if ($token -match '^[0-9a-fA-F]{64}$') { [void]$known.Add($token) } }
    foreach ($item in $Components) {
        if (-not ($RecordedComponentFolders | Where-Object { $item.Name.StartsWith($_, [StringComparison]::OrdinalIgnoreCase) })) { continue }
        if ($item.Hash -match '^[0-9a-f]{64}$' -and $known.Add($item.Hash)) { "$($item.Hash) $($item.Name) ($Label)" }
    }
}
# Adds those lines to $List and returns them.
function Add-KnownComponents([string]$List, [object[]]$Components, [string]$Label) {
    $added = @(Get-NewKnownComponents $List $Components $Label)
    if ($added.Count) { [IO.File]::WriteAllText($List, [IO.File]::ReadAllText($List).TrimEnd("`r", "`n") + "`n" + ($added -join "`n") + "`n") }
    $added
}
# The Retest queue (docs/MEASUREMENTS.md, "## Retest queue" up to the next "## " heading): every table row whose
# "Blocks release" cell starts with yes and whose State does not start with done, closed or PASS (markdown emphasis
# ignored: "**PASS 12-13**" is closed, "ready (pre-flight FAIL 0)" is open). Returns { Id; Item; State }. A row with
# another number of cells than its table (one forgotten, a bare | inside one) is an error: its columns cannot be told.
function Split-MarkdownRow([string]$Line) {
    $body = $Line.Trim()
    if ($body.StartsWith('|')) { $body = $body.Substring(1) }
    if ($body.EndsWith('|') -and -not $body.EndsWith('\|')) { $body = $body.Substring(0, $body.Length - 1) }
    @([regex]::Split($body, '(?<!\\)\|') | ForEach-Object { $_.Trim() })
}
function Get-OpenReleaseBlockers([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { throw "The Retest queue file $Path is missing." }
    $lines = @(Get-Content -LiteralPath $Path)
    $start = -1
    for ($i = 0; $i -lt $lines.Count; $i++) { if ($lines[$i] -match '^##\s+Retest queue\s*$') { $start = $i; break } }
    if ($start -lt 0) { throw "$Path has no '## Retest queue' section." }
    $header = $null; $sawTable = $false; $slips = [Collections.Generic.List[string]]::new()
    $rows = for ($i = $start + 1; $i -lt $lines.Count; $i++) {
        $line = $lines[$i]
        if ($line -match '^##\s') { break }
        if (-not $line.TrimStart().StartsWith('|')) { $header = $null; continue }
        $cells = Split-MarkdownRow $line
        if (-not $header) { $header = $cells; continue }
        if (@($cells | Where-Object { $_ -notmatch '^:?-{3,}:?$' }).Count -eq 0) { continue }  # the |---| line
        $col = { param($name) for ($c = 0; $c -lt $header.Count; $c++) { if ($header[$c] -match "(?i)^$([regex]::Escape($name))") { return $c } }; return -1 }
        $blocksAt = & $col 'Blocks release'; $stateAt = & $col 'State'; $idAt = & $col 'Q#'; $itemAt = & $col 'Item'
        if ($blocksAt -lt 0 -or $stateAt -lt 0) { continue }
        $sawTable = $true
        $id = if ($idAt -ge 0 -and ($cells[$idAt] -replace '<[^>]*>', '') -match '(?i)\bQ(\d+|\?)') { $Matches[0].ToUpperInvariant() } else { "row at line $($i + 1)" }
        if ($cells.Count -ne $header.Count) { $slips.Add("line $($i + 1) ($id) has $($cells.Count) cells, its table $($header.Count)"); continue }
        if ($cells[$blocksAt] -notmatch '(?i)^\**\s*yes\b') { continue }
        $state = ($cells[$stateAt] -replace '[*_`]', '').Trim()
        if ($state -match '(?i)^(done|closed|pass)\b') { continue }
        $item = if ($itemAt -ge 0) { ($cells[$itemAt] -replace '\[([^\]]*)\]\([^)]*\)', '$1') } else { '' }
        [pscustomobject]@{ Id = $id; Item = $item; State = $state }
    }
    if ($slips.Count) { throw "$Path's Retest queue: $($slips -join '; '). Add the missing cell, or write a | inside a cell as \|: until then nobody can tell whether the row blocks the release." }
    if (-not $sawTable) { throw "$Path's Retest queue has no table with 'Blocks release' and 'State' columns: the gate cannot read it." }
    @($rows)
}
# "-AcceptOpenBlockers 'Q48, Q49'": the Q ids accepted, upper case.
function ConvertTo-QueueIds([string]$Text) { @([regex]::Matches("$Text", '(?i)\bQ(\d+|\?)') | ForEach-Object { $_.Value.ToUpperInvariant() } | Select-Object -Unique) }

# Writes an override into the build record (artifacts/release/DcsControl-<version>-build.json, "waivers"): what was
# lifted, why, by whom (git user.name), when, and at which step. The same kind and reason is written once.
# ---- The dates of the one-time profile updates -------------------------------------------------------------------------
# An imported profile file gets an update when it was last written before the update's release (ProfileMigrations.cs), so
# each release time there must be right. In that file ReleasedNNN is the time of the tag v<N.N.N>-preview, to the second;
# ReleasedAfterNNN is for the version being made after N.N.N, whose tag does not exist yet. The names carry the version
# (Released082, Released0_10_0), so a time that was left behind is found here instead of being remembered by hand:
#   - ReleasedNNN differs from its tag, or has no tag;
#   - ReleasedAfterNNN, but another version was released since: it was that one, and gets its name and its tag's time;
#   - ReleasedAfterNNN is not after N.N.N's tag, or (-Building: a build to publish) more than a day from now.
# -Now: UTC. Returns one text per problem, none when all are right.
function Get-MigrationDateProblems([string]$Root, [string]$Version, [datetime]$Now = [DateTime]::UtcNow, [switch]$Building) {
    . (Join-Path $PSScriptRoot 'release-version.ps1')
    $file = 'src/DcsVr.Core/ProfileMigrations.cs'
    $text = [IO.File]::ReadAllText((Join-Path $Root $file))
    $tagTime = {
        param([string]$Name)
        $seconds = "$(& git -C $Root for-each-ref '--format=%(creatordate:unix)' "refs/tags/v$Name")".Trim()
        if ($seconds) { [DateTimeOffset]::FromUnixTimeSeconds([long]$seconds).UtcDateTime }
    }
    $code = { param([datetime]$At) 'new(' + $At.ToString('yyyy, M, d, H, m, s', [Globalization.CultureInfo]::InvariantCulture) + ', DateTimeKind.Utc)' }
    $older = @(& git -C $Root tag --list 'v*' | ForEach-Object { "$_".Trim() -replace '^v', '' } | Where-Object { (ConvertTo-ReleaseVersion $_) -and (Compare-ReleaseVersion $_ $Version) -lt 0 })
    $newest = $null; foreach ($candidate in $older) { if (-not $newest -or (Compare-ReleaseVersion $candidate $newest) -gt 0) { $newest = $candidate } }
    $names = @([regex]::Matches($text, '\bReleased(?:After)?\d\w*(?=\s*=\s*new\()') | ForEach-Object Value)
    $dates = @([regex]::Matches($text, '\b(Released(After)?(\d+(?:_\d+_\d+)?))\s*=\s*new\((\d+), (\d+), (\d+), (\d+), (\d+), (\d+), DateTimeKind\.Utc\)'))
    if (-not $names.Count -or $names.Count -ne $dates.Count) { return "$file`: $($names.Count) release times, of which $($dates.Count) can be read (Released082 = new(year, month, day, hour, minute, second, DateTimeKind.Utc))" }
    foreach ($date in $dates) {
        $name = $date.Groups[1].Value; $digits = $date.Groups[3].Value
        $of = if ($digits -match '^\d{3}$') { $digits.ToCharArray() -join '.' } elseif ($digits -match '_') { $digits.Replace('_', '.') } else { $null }
        if (-not $of) { "$file`: $name does not say its version (Released082, or Released0_10_0)"; continue }
        $of += '-preview'
        $n = @(4..9 | ForEach-Object { [int]$date.Groups[$_].Value })
        $at = [DateTime]::new($n[0], $n[1], $n[2], $n[3], $n[4], $n[5], [DateTimeKind]::Utc)
        $tagged = & $tagTime $of
        if (-not $tagged) { "$file`: $name names v$of, which is no tag of this checkout (git fetch --tags, or the wrong name)"; continue }
        if (-not $date.Groups[2].Success) {
            if ($at -ne $tagged) { "$file`: $name is not the time of the tag v$of`: set it to $(& $code $tagged)" }
            continue
        }
        if ((Compare-ReleaseVersion $of $Version) -ge 0) { "$file`: $name is for a version after $of, and this is $Version`: raise the version in Directory.Build.props"; continue }
        if ($newest -ne $of) { "$file`: $name was released with $newest`: rename it Released$(($newest -replace '-.*$') -replace '^(\d)\.(\d)\.(\d)$', '$1$2$3' -replace '\.', '_') and set it to $(& $code (& $tagTime $newest)), its tag's time"; continue }
        if ($at -le $tagged) { "$file`: $name is not after the tag v$of`: set it to the hour of this release, $(& $code $Now)"; continue }
        if ($Building -and [Math]::Abs(($at - $Now).TotalHours) -gt 24) { "$file`: $name is more than a day from now: set it to the hour of this release, $(& $code $Now), and commit" }
    }
}

function New-ReleaseWaiver([string]$Kind, [string]$Reason, [string]$Stage, [string]$Detail) {
    $by = try { "$(& git config user.name 2>$null)".Trim() } catch { '' }
    [ordered]@{ kind = $Kind; reason = $Reason; detail = $Detail; stage = $Stage; by = $(if ($by) { $by } else { 'unknown' }); date = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss zzz') }
}
function Add-ReleaseWaiver([string]$Record, [Collections.IDictionary]$Waiver) {
    $data = if (Test-Path -LiteralPath $Record) { Get-Content -LiteralPath $Record -Raw | ConvertFrom-Json -AsHashtable } else { [ordered]@{} }
    $list = [Collections.Generic.List[object]]::new()
    if ($data.Contains('waivers')) { foreach ($w in @($data['waivers'])) { if ($w) { $list.Add($w) } } }
    if (-not @($list | Where-Object { $_.kind -eq $Waiver.kind -and $_.reason -eq $Waiver.reason -and $_.detail -eq $Waiver.detail }).Count) { $list.Add($Waiver) }
    $data['waivers'] = @($list)
    $data | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $Record -Encoding utf8
}
function Format-ReleaseWaiver($Waiver) { "$($Waiver.kind) waived by $($Waiver.by) on $($Waiver.date) at $($Waiver.stage): $($Waiver.reason)$(if ($Waiver.detail) { " [$($Waiver.detail)]" })" }
