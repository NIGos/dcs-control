#Requires -Version 7
# Brings the live-test scripts git has here up to date from their working copies under artifacts\ (git-ignored), and says
# what else is new there. It refreshes only files git already has and adds none by itself: a new script comes in with -Add,
# a removed one stays away.
#   pwsh -NoProfile -File tools\live\sync-from-artifacts.ps1 [-Check] [-Add a.ps1,b.py] [-Take c.py] [-Artifacts <dir>]
# -Check  copies nothing; exit 3 when a working copy and git differ or a script of the last 14 days is not in git.
# -Add    takes these new scripts (names or wildcards).
# -Take   takes these working copies although git's file has changes of its own, which are lost: look at git diff after it.
# -Artifacts: the folder with the working copies; default the main checkout's (DCSC_ARTIFACTS overrides it). A worktree has none.
#
# Both sides are worked on: a flight's script under artifacts, a mend found by a test in git. So a file that differs is judged
# by its history in git: the working copy is an earlier version of git's file = git is newer, left alone; it is closest to
# git's version = new work, copied; it is as close to an earlier one = both sides changed, left alone for a merge by hand.
# Personal data is replaced in the COPY only, then scripts\check-personal-data.ps1 -Paths reads every copied file; exit 1 if
# anything is left. Nothing is staged or committed.
param([string]$Artifacts, [switch]$Check, [string]$Add = '', [string]$Take = '')
$ErrorActionPreference = 'Stop'
$live = $PSScriptRoot
$repo = (Resolve-Path (Join-Path $live '..\..')).Path
if (-not $Artifacts) { $Artifacts = $(if ($env:DCSC_ARTIFACTS) { $env:DCSC_ARTIFACTS } else { 'E:\Storage\Code Projects\DCSControl\artifacts' }) }
if (-not (Test-Path -LiteralPath $Artifacts)) {
    if ($Check) { Write-Host "live tools: no working copies on this PC ($Artifacts)"; exit 0 }
    throw "artifacts folder not found: $Artifacts"
}
$recentDays = 14

$audit = Join-Path $Artifacts 'fable-audit-2026-12-07\live'
$fg = Join-Path $Artifacts 'motion-study\fg-diag'
# Folder under tools\live -> where its working copies are (the first folder that has the name).
$places = [ordered]@{
    'readers' = @($audit); 'readers/specs' = @("$audit\specs"); 'readers/visor79' = @("$audit\visor79")
    'rig' = @($fg, "$fg\tools"); 'rig/flights' = @($audit); 'rig/flights/archive' = @($audit)
    'rig/missions' = @("$audit\viewfix", "$fg\missions")
    'rig/blocks' = @($audit); 'rig/blocks/block1' = @("$audit\block1"); 'rig/blocks/block2' = @("$audit\block2")
    'rig/blocks/block3' = @("$audit\block3"); 'rig/blocks/night' = @("$audit\night"); 'validation' = @("$Artifacts\validation-08\tools")
}
# Where new scripts are looked for, and where -Add puts them: [folder, name patterns, folder under tools\live].
$new = @(
    , @($audit, @('*.py'), 'readers')
    , @("$audit\specs", @('*.json'), 'readers/specs')
    , @("$audit\visor79", @('*.py', '*.ps1'), 'readers/visor79')
    , @($audit, @('*.ps1', '*.cmd', '*.json'), 'rig/flights')
    , @("$fg\tools", @('*.ps1'), 'rig')
    , @("$audit\viewfix", @('*.py'), 'rig/missions')
)
$noScript = '\.(bak|next)|^backup-|\.timing-\d'   # copies the rig and its nights leave beside the scripts

# Personal data in the copies: [regex, replacement]. The user's temp folder becomes $env:TEMP; the DCS folder is asked for.
$scrub = @(
    , @("'[A-Za-z]:\\Users\\[^\\']+\\AppData\\Local\\Temp\\([^']*)'", '(Join-Path $env:TEMP ''$1'')')
    , @("'[A-Za-z]:\\SteamLibrary\\steamapps\\common\\DCSWorld'", '$env:DCS_ROOT')
)

# One byte = one character, so text and bytes are the same thing here; line ends do not count, as in git.
$latin = [Text.Encoding]::Latin1
function Read-Script([string]$Path) { $latin.GetString([IO.File]::ReadAllBytes($Path)).Replace("`r`n", "`n") }
function Read-Working([string]$Path) {
    $text = Read-Script $Path
    foreach ($rule in $scrub) { $text = [regex]::Replace($text, $rule[0], $rule[1]) }
    $text
}
# git's name for a content.
function Get-Blob([string]$Text) {
    [Convert]::ToHexString([Security.Cryptography.SHA1]::HashData($latin.GetBytes("blob $($Text.Length)`0$Text"))).ToLowerInvariant()
}
# How many different lines are in only one of the two.
function Get-Distance([string]$A, [string]$B) {
    $lines = [Collections.Generic.HashSet[string]]::new([string[]]$A.Split("`n")); $lines.SymmetricExceptWith([string[]]$B.Split("`n")); $lines.Count
}
function Split-Names([string]$Names) { @($Names -split ',' | ForEach-Object Trim | Where-Object { $_ }) }
function Test-Named([string]$Name, [string[]]$Patterns) { [bool]@($Patterns | Where-Object { $Name -like $_ }).Count }

# Every version of every file here, newest first: path -> [blob, commit], and the names git ever had.
$history = @{}; $known = @{}; $commit = ''
$console = [Console]::OutputEncoding; [Console]::OutputEncoding = $latin
try {
    foreach ($line in & git -C $repo -c core.quotePath=off log --full-history -m --raw --no-abbrev --no-renames --format='@%H' HEAD -- tools/live) {
        if ($line.StartsWith('@')) { $commit = $line.Substring(1, 8); continue }
        if ($line -notmatch '^:\d+ \d+ [0-9a-f]+ ([0-9a-f]+) [A-Z]\d*\t(.+)$') { continue }
        $blob = $Matches[1]; $path = $Matches[2]; $name = Split-Path $path -Leaf
        if (-not $known.ContainsKey($name)) { $known[$name] = [Collections.Generic.HashSet[string]]::new() }
        if ($blob -match '^0+$') { continue }
        [void]$known[$name].Add($blob)
        if (-not $history.ContainsKey($path)) { $history[$path] = [Collections.Generic.List[object]]::new() }
        if (-not $history[$path].Where({ $_[0] -eq $blob }).Count) { $history[$path].Add(@($blob, $commit)) }
    }
    if ($LASTEXITCODE -ne 0) { throw 'git log failed' }
    $tracked = @(& git -C $repo -c core.quotePath=off ls-files tools/live | Where-Object { Test-Path -LiteralPath (Join-Path $repo $_) })
    if ($LASTEXITCODE -ne 0) { throw 'git ls-files failed' }

    $toTake = @(Split-Names $Take); $toAdd = @(Split-Names $Add); $copied = [Collections.Generic.List[string]]::new()
    $changed = @(); $older = @(); $both = @(); $alone = 0; $same = 0
    function Copy-Working([string]$From, [string]$To) {
        $crlf = $latin.GetString([IO.File]::ReadAllBytes($From)).Contains("`r`n"); $text = Read-Working $From
        New-Item -ItemType Directory -Force -Path (Split-Path $To) | Out-Null
        [IO.File]::WriteAllBytes($To, $latin.GetBytes($(if ($crlf) { $text.Replace("`n", "`r`n") } else { $text })))
        $copied.Add($To)
    }
    foreach ($path in $tracked) {
        $name = Split-Path $path -Leaf; $folder = (Split-Path $path.Substring('tools/live/'.Length)).Replace('\', '/')
        $source = @($places[$folder] | Where-Object { $_ } | ForEach-Object { Join-Path $_ $name } | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf })[0]
        if (-not $source) { $alone++; continue }
        $here = Join-Path $repo $path; $work = Read-Working $source; $text = Read-Script $here
        if ($work -ceq $text) { $same++; continue }
        $versions = @($history[$path]); $blob = Get-Blob $work; $now = Get-Blob $text; $base = $versions | Where-Object { $_[0] -eq $now } | Select-Object -First 1
        if (Test-Named $name $toTake) { $kind = 'changed' }
        elseif ($versions | Where-Object { $_[0] -eq $blob }) { $kind = 'older' }
        elseif (-not $base) { $kind = 'both' }   # edited here and not committed
        else {
            $least = Get-Distance $work $text; $kind = 'changed'
            foreach ($version in $versions) {
                if ($version[0] -eq $now) { continue }
                $distance = Get-Distance $work ((& git -C $repo cat-file blob $version[0]) -join "`n").Replace("`r", '')
                if ($distance -le $least) { $least = $distance; $base = $version; $kind = 'both' }
            }
        }
        switch ($kind) {
            'changed' { $changed += $name; if (-not $Check) { Copy-Working $source $here } }
            'older' { $older += $name }
            'both' { $both += $(if ($base) { "$name (last common version: $($base[1]))" } else { "$name (not committed here)" }) }
        }
    }
    $fresh = @(); $aged = 0; $added = @(); $limit = (Get-Date).AddDays(-$recentDays)
    foreach ($entry in $new) {
        $from, $patterns, $to = $entry
        foreach ($file in Get-ChildItem -LiteralPath $from -File -ErrorAction SilentlyContinue | Sort-Object Name) {
            if ($file.Name -match $noScript -or -not (Test-Named $file.Name $patterns)) { continue }
            # A name git had and removed is closed work, unless the working copy was changed since.
            if ($known.ContainsKey($file.Name) -and (@($tracked | Where-Object { (Split-Path $_ -Leaf) -eq $file.Name }).Count -or $known[$file.Name].Contains((Get-Blob (Read-Working $file.FullName))))) {
                if (-not (Test-Named $file.Name $toAdd) -or @($tracked | Where-Object { (Split-Path $_ -Leaf) -eq $file.Name }).Count) { continue }
            }
            if (Test-Named $file.Name $toAdd) { $added += $file.Name; if (-not $Check) { Copy-Working $file.FullName (Join-Path $live "$to/$($file.Name)") } }
            elseif ($file.LastWriteTime -ge $limit) { $fresh += $file.Name } else { $aged++ }
        }
    }
} finally { [Console]::OutputEncoding = $console }

function Show([string]$What, [string[]]$Names) { if ($Names.Count) { Write-Host "$What ($($Names.Count)):`n  $($Names -join "`n  ")" } }
Show $(if ($Check) { 'newer in the working folder' } else { 'refreshed' }) $changed
Show $(if ($Check) { 'would be added' } else { 'added' }) $added
Show 'git is newer: copy it to the working folder before the next flight with it' $older
Show 'changed on both sides, left alone: merge by hand, or -Take <names>' $both
Show "not in git, of the last $recentDays days: -Add <names>" $fresh
foreach ($name in $toAdd) { if (-not ($added | Where-Object { $_ -like $name })) { Write-Host "nothing new is named $name"; $missing = $true } }
if ($copied.Count) {
    # In-process: pwsh -File would bind only the first path of the array.
    & (Join-Path $repo 'scripts\check-personal-data.ps1') -Paths $copied.ToArray()
    if ($LASTEXITCODE -ne 0) { Write-Host 'Personal data left in the copies: add a rule to $scrub, do not commit.'; exit 1 }
}
Write-Host ("live tools: {0} as in the working folder, {1} {2}, {3} older there, {4} changed on both sides, {5} new and not in git ({6} older ones), {7} only in git" -f
    $same, $changed.Count, $(if ($Check) { 'newer there' } else { 'refreshed' }), $older.Count, $both.Count, $fresh.Count, $aged, $alone)
if ($missing) { exit 1 }
if ($Check -and ($changed.Count + $older.Count + $both.Count + $fresh.Count)) { exit 3 }
exit 0
