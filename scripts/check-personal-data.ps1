#Requires -Version 7
# Refuses personal data in what is about to be committed. The repository holds only generic patterns (e-mail
# addresses, Steam IDs, a Steam library drive path); the values that identify one person (their user name, machine
# name, device serials, local folder names) live OUTSIDE the repository, in a local file, so the checker never
# publishes what it protects. By default it scans the staged content of the staged files (what the commit will hold,
# not the working copy) and their names; -All scans every tracked and untracked, non-ignored file as it is on disk, and
# its name; -Paths scans the given files on disk; -MessageFile scans a commit message (the commit-msg hook). Text in
# UTF-16 (with its byte order mark) is read as UTF-16, as verify-release-archives.ps1 does: git grep sees it as binary.
# Exit 1 on a hit, printing file:line.
#
# The local file: DCSC_PERSONAL_PATTERNS, else %USERPROFILE%\.dcs-control\personal-data.txt. One entry per line
# (# comments):
#     pattern <name> <regex>        a value to refuse (PCRE, case-insensitive, as git grep -P -i reads it)
#     allow <name> <path glob>      a false positive of that pattern ("*" = every pattern)
# Without the file the check fails: the generic patterns alone would pass a commit holding your user or PC name. Create
# it on every PC you commit from (an empty file is accepted, for a machine with nothing of its own to protect).
# scripts/personal-data-allow.txt lists allowed hits of the generic patterns, same "<name> <path glob>" form.
# The hooks in .githooks run it (pre-commit: the staged files; commit-msg: the message); CONTRIBUTING.md enables them.
param([switch]$All, [string[]]$Paths, [string]$MessageFile)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
# The patterns and the allow list: scripts/personal-data-patterns.ps1 (verify-release-archives.ps1 reads the same).
. (Join-Path $PSScriptRoot 'personal-data-patterns.ps1')
$personal = Get-PersonalDataPatterns
$patterns = $personal.Patterns
if (-not $personal.HasLocal) {
    Write-Host "No local personal-data patterns: $($personal.LocalFile) is missing. Create it with one 'pattern <name> <regex>' line per value that identifies you (user name, PC name, device serials), or point DCSC_PERSONAL_PATTERNS at it. Nothing was checked."
    exit 1
}
function Test-Allowed([string]$name, [string]$path) { Test-PersonalDataAllowed $personal $name $path }
$hits = [Collections.Generic.List[string]]::new()

# Every pattern over one text, line by line (the same case-insensitive reading as git grep -i -P).
function Find-InText([string]$shown, [string]$text, [bool]$checkAllow = $true) {
    $lines = $text -split "`r?`n"
    foreach ($name in $patterns.Keys) {
        if ($checkAllow -and (Test-Allowed $name $shown)) { continue }
        $regex = [regex]::new($patterns[$name], [Text.RegularExpressions.RegexOptions]::IgnoreCase)
        for ($i = 0; $i -lt $lines.Count; $i++) { if ($regex.IsMatch($lines[$i])) { $hits.Add("${shown}:$($i + 1): [$name]") } }
    }
}
# A file's name is committed too: every pattern over the path (the allow list applies as to its content).
function Find-InName([string]$path) {
    foreach ($name in $patterns.Keys) {
        if (Test-Allowed $name $path) { continue }
        if ([regex]::IsMatch($path, $patterns[$name], [Text.RegularExpressions.RegexOptions]::IgnoreCase)) { $hits.Add("${path}: [$name] (in the file name)") }
    }
}
# UTF-16 text by its byte order mark (LE or BE); null for anything else.
function ConvertFrom-Utf16([byte[]]$bytes) {
    if ($bytes.Length -ge 2 -and $bytes[0] -eq 0xFF -and $bytes[1] -eq 0xFE) { return [Text.Encoding]::Unicode.GetString($bytes, 2, $bytes.Length - 2) }
    if ($bytes.Length -ge 2 -and $bytes[0] -eq 0xFE -and $bytes[1] -eq 0xFF) { return [Text.Encoding]::BigEndianUnicode.GetString($bytes, 2, $bytes.Length - 2) }
    return $null
}
function Test-Utf16Mark([string]$full) {
    $stream = [IO.File]::OpenRead($full)
    try { $head = [byte[]]::new([Math]::Min(2, $stream.Length)); [void]$stream.Read($head, 0, $head.Length) } finally { $stream.Dispose() }
    return $head.Length -eq 2 -and (($head[0] -eq 0xFF -and $head[1] -eq 0xFE) -or ($head[0] -eq 0xFE -and $head[1] -eq 0xFF))
}
# A staged file's bytes (the index, not the working copy), unchanged by PowerShell's pipeline.
function Get-StagedBytes([string]$path) {
    $start = [Diagnostics.ProcessStartInfo]::new('git')
    foreach ($argument in '-C', $root, 'cat-file', 'blob', ":$path") { $start.ArgumentList.Add($argument) }
    $start.RedirectStandardOutput = $true; $start.UseShellExecute = $false
    $process = [Diagnostics.Process]::Start($start)
    $buffer = [IO.MemoryStream]::new()
    $process.StandardOutput.BaseStream.CopyTo($buffer)
    $process.WaitForExit()
    if ($process.ExitCode -ne 0) { throw "git cat-file failed for $path." }
    return $buffer.ToArray()
}
function Write-Result([string]$what) {
    if ($hits.Count) {
        foreach ($hit in $hits) { Write-Host $hit }
        $next = if ($MessageFile) { 'Reword the message; for a co-author take the address GitHub gives them (...@users.noreply.github.com).' } else { 'Remove it, or allow a false positive in scripts/personal-data-allow.txt.' }
        Write-Host "Personal data found ($($hits.Count) line(s)); git history is public and stays. $next"
        exit 1
    }
    Write-Host "No personal data found ($what)."
    exit 0
}

if ($MessageFile) {
    # The commit message: git's own comment lines (# ...) are not part of it.
    $message = (Get-Content -LiteralPath $MessageFile -Raw -Encoding utf8) -split "`r?`n" | Where-Object { -not $_.StartsWith('#') }
    Find-InText 'commit message' ($message -join "`n") $false
    Write-Result 'commit message'
}

if ($Paths) {
    # Files on disk, possibly outside the repository (a peer's tree before vendoring): scanned here, not by git grep.
    foreach ($path in $Paths) {
        $full = (Resolve-Path -LiteralPath $path).Path
        $shown = [IO.Path]::GetRelativePath($root, $full).Replace('\', '/')
        Find-InName $shown
        $bytes = [IO.File]::ReadAllBytes($full)
        if ((ConvertFrom-Utf16 $bytes) -is [string]) { Find-InText $shown (ConvertFrom-Utf16 $bytes); continue }
        if ([Array]::IndexOf($bytes, [byte]0, 0, [Math]::Min(8000, $bytes.Length)) -ge 0) { continue }  # binary
        foreach ($name in $patterns.Keys) {
            if (Test-Allowed $name $shown) { continue }
            foreach ($match in (Select-String -LiteralPath $full -Pattern $patterns[$name])) { $hits.Add("${shown}:$($match.LineNumber): [$name]") }
        }
    }
    Write-Result "$(@($Paths).Count) file(s)"
}

$mode = @('--cached')
if ($All) {
    $files = @(); $mode = @('--untracked')
    $listed = @(git -C $root -c core.quotepath=off ls-files --cached --others --exclude-standard)
    if ($LASTEXITCODE -ne 0) { throw 'git ls-files failed.' }
    foreach ($file in $listed) {
        Find-InName $file
        $full = Join-Path $root $file
        if ((Test-Path -LiteralPath $full -PathType Leaf) -and (Test-Utf16Mark $full)) { Find-InText $file (ConvertFrom-Utf16 ([IO.File]::ReadAllBytes($full))) }
    }
}
else {
    $files = @(git -C $root -c core.quotepath=off diff --cached --name-only --diff-filter=ACMR)
    if ($LASTEXITCODE -ne 0) { throw 'git diff --cached failed.' }
    if (-not $files.Count) { Write-Host 'No staged files to check for personal data.'; exit 0 }
    foreach ($file in $files) { Find-InName $file }
    # git grep -I skips what git takes for binary, UTF-16 text included ("-" in numstat): those are read here.
    $numstat = @(git -C $root -c core.quotepath=off diff --cached --numstat --diff-filter=ACMR)
    if ($LASTEXITCODE -ne 0) { throw 'git diff --cached --numstat failed.' }
    foreach ($line in $numstat) {
        if ($line -notmatch '^-\t-\t(?<path>.+)$') { continue }
        $path = $Matches.path
        if ($path -match '^(?<from>.*)\{(?<a>.*) => (?<b>.*)\}(?<to>.*)$') { $path = $Matches.from + $Matches.b + $Matches.to }
        elseif ($path -match ' => (?<b>.+)$') { $path = $Matches.b }
        $text = ConvertFrom-Utf16 (Get-StagedBytes $path)
        if ($text -is [string]) { Find-InText $path $text }
    }
}

# The pathspec list is split so a large commit never exceeds the command line; -All passes none (every file).
$batches = [Collections.Generic.List[object]]::new()
if ($files.Count) { for ($i = 0; $i -lt $files.Count; $i += 200) { $batches.Add(@($files[$i..([Math]::Min($i + 199, $files.Count - 1))])) } }
else { $batches.Add(@()) }
foreach ($name in $patterns.Keys) {
    foreach ($batch in $batches) {
        # -I skips binary files; -P for \b.
        $arguments = @('-C', $root, '-c', 'core.quotepath=off', 'grep', '-n', '-I', '-i', '-P') + $mode + @('-e', $patterns[$name], '--')
        $arguments += @($batch | ForEach-Object { ":(literal)$_" })
        $output = @(& git @arguments)
        if ($LASTEXITCODE -gt 1) { throw "git grep failed ($LASTEXITCODE) for $name." }
        foreach ($line in $output) {
            if ($line -notmatch '^(?<path>[^:]+):(?<line>\d+):') { continue }
            if (Test-Allowed $name $Matches.path) { continue }
            $hits.Add("$($Matches.path):$($Matches.line): [$name]")
        }
    }
}
Write-Result $(if ($All) { 'all files' } else { "$($files.Count) staged file(s)" })
