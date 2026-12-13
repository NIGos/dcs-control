# The release gates that read records rather than build anything (opt-review 2026-12-13, COVERAGE gaps 1, 2, 3, 6):
#   . (Join-Path $PSScriptRoot 'release-gates.ps1')
#   Get-NativeSkipProblems   - DCS-dependent native checks that SKIPPED (no DCS install, no stock shaders), less the
#                              committed allowlist scripts/release-skip-allow.txt (build-release.ps1 -Sign refuses them)
#   Get-OpenReleaseBlockers  - Retest queue rows of docs/MEASUREMENTS.md with "Blocks release" yes and not closed
#                              (upload-release.ps1 refuses them)
#   Add-ReleaseWaiver        - an override that was used, written into DcsControl-<version>-build.json ("waivers"), so
#                              no gate is lifted without a trace
# Every override has a reason text; nothing here lifts a gate by itself.

# A SKIP line of a check that needed DCS's own files: the install (DCS_BIN, its DLLs), its shaders (fxo, the stock
# DXBC extracted from fxo.edcz, this PC's shader caches) or its sources. Checks that skip for other reasons (no WARP
# device, no hardware GPU, a live dump not taken yet) are not release gates here.
$DcsDependentSkipPattern = '(?i)(\bdcs(_bin|_root)?\b|\bDCS''s\b|ed_sound|edterrain|NGModel|GraphicsCore|dx11backend|shader cache|metashaders|metacache|\.fxo\b|fxo\.edcz|shader sources|QV_R34_STOCK_DIR|QV_R36_STOCK_DIR|QV_ASUB_DXBC|stock bytecode)'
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
# What a signed release refuses, from the native build logs and skip lists of this release:
#   - "NO DCS INSTALL FOUND" (scripts/test-cache.ps1) in the DcsQvCull or dcs-cpu-opt build log;
#   - "DcsQvCull tests: QV_... not set" (a stock kernel missing from fxo.edcz) in the DcsQvCull log;
#   - a DCS-dependent SKIP in the DcsQvCull skip list (both ctest runs, artifacts/native/dcsqvcull/test-skips.txt);
#   - any SKIP of the dcs-cpu-opt tests (every one of them is a DCS check: its skip log, test-skips.txt).
# Each is a problem unless an allowlist entry matches its text. Returns { Problems; Allowed; Missing }: Missing names a
# skip list that was not written (the tests did not run in this build, or an older build script).
function Get-NativeSkipProblems([string]$NativeRoot, [object[]]$Allow) {
    if ($null -eq $Allow) { $Allow = Read-ReleaseSkipAllowlist }
    $found = [Collections.Generic.List[string]]::new(); $missing = [Collections.Generic.List[string]]::new()
    foreach ($name in 'dcsqvcull', 'dcs-cpu-opt') {
        $log = Join-Path $NativeRoot "$name-release.log"
        if (Test-Path -LiteralPath $log) {
            foreach ($hit in @(Select-String -LiteralPath $log -Pattern 'NO DCS INSTALL FOUND', 'DcsQvCull tests: QV_\w+ not set' | ForEach-Object { $_.Line.Trim() } | Select-Object -Unique)) {
                $found.Add("$name log: $($hit -replace '^WARNING:\s*', '')")
            }
        }
    }
    $qvSkips = Join-Path $NativeRoot 'dcsqvcull/test-skips.txt'
    if (Test-Path -LiteralPath $qvSkips) {
        foreach ($line in @(Get-Content -LiteralPath $qvSkips | ForEach-Object { $_.Trim() } | Where-Object { $_ } | Select-Object -Unique)) {
            if ($line -match $DcsDependentSkipPattern) { $found.Add("dcsqvcull: $line") }
        }
    } else { $missing.Add('artifacts/native/dcsqvcull/test-skips.txt') }
    $cpuSkips = Join-Path $NativeRoot 'dcs-cpu-opt/test-skips.txt'
    if (Test-Path -LiteralPath $cpuSkips) {
        foreach ($line in @(Get-Content -LiteralPath $cpuSkips | ForEach-Object { $_.Trim() } | Where-Object { $_ } | Select-Object -Unique)) { $found.Add("dcs-cpu-opt: SKIP $line") }
    }
    $problems = [Collections.Generic.List[string]]::new(); $allowed = [Collections.Generic.List[string]]::new()
    foreach ($item in $found) {
        $entry = @($Allow | Where-Object { $item -match $_.Regex }) | Select-Object -First 1
        if ($entry) { $allowed.Add("$item (allowed: $($entry.Reason))") } else { $problems.Add($item) }
    }
    [pscustomobject]@{ Problems = @($problems); Allowed = @($allowed); Missing = @($missing) }
}

# The Retest queue (docs/MEASUREMENTS.md, "## Retest queue" up to the next "## " heading): every table row whose
# "Blocks release" cell starts with yes and whose State does not start with done, closed or PASS (markdown emphasis
# ignored: "**PASS 12-13**" is closed, "ready (pre-flight FAIL 0)" is open). Returns { Id; Item; State }.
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
    $header = $null; $sawTable = $false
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
        if ($cells.Count -le [Math]::Max($blocksAt, $stateAt)) { continue }
        if ($cells[$blocksAt] -notmatch '(?i)^\**\s*yes\b') { continue }
        $state = ($cells[$stateAt] -replace '[*_`]', '').Trim()
        if ($state -match '(?i)^(done|closed|pass)\b') { continue }
        $id = if ($idAt -ge 0 -and ($cells[$idAt] -replace '<[^>]*>', '') -match '(?i)\bQ(\d+|\?)') { $Matches[0].ToUpperInvariant() } else { "row at line $($i + 1)" }
        $item = if ($itemAt -ge 0) { ($cells[$itemAt] -replace '\[([^\]]*)\]\([^)]*\)', '$1') } else { '' }
        [pscustomobject]@{ Id = $id; Item = $item; State = $state }
    }
    if (-not $sawTable) { throw "$Path's Retest queue has no table with 'Blocks release' and 'State' columns: the gate cannot read it." }
    @($rows)
}
# "-AcceptOpenBlockers 'Q48, Q49'": the Q ids accepted, upper case.
function ConvertTo-QueueIds([string]$Text) { @([regex]::Matches("$Text", '(?i)\bQ(\d+|\?)') | ForEach-Object { $_.Value.ToUpperInvariant() } | Select-Object -Unique) }

# Writes an override into the build record (artifacts/release/DcsControl-<version>-build.json, "waivers"): what was
# lifted, why, by whom (git user.name), when, and at which step. The same kind and reason is written once.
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
