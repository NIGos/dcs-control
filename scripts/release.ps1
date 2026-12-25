#Requires -Version 7
# One command for a release: from a clean commit to a signed, tested draft on GitHub whose files are compared with the
# ones here. It runs the release scripts in their order and remembers what passed. It has no check of its own: every gate
# is in the script it runs, and each of them still works by hand (docs/DEVELOPING.md, "Releases").
#   pwsh -NoProfile -File scripts\release.ps1            # what needs nobody's word; stops before anything is signed
#   pwsh -NoProfile -File scripts\release.ps1 -Sign      # also the signed build, the sources ZIP and the release test
#   pwsh -NoProfile -File scripts\release.ps1 -Draft     # also the tag, the draft on GitHub and its files
#   pwsh -NoProfile -File scripts\release.ps1 -Status    # where it stands and what to do next; runs nothing
# Run it again after a stop: it goes on at the step that is open. artifacts/release/release-state.json holds the commit
# and, for each step, the result and the SHA-256 of the files it made. A step is left out only when it passed at this
# commit and its files are still those; another commit starts anew (what the scripts themselves remember still counts).
# -Sign: your word for a signature in this run, and only in this one.
# -Draft: your word for what leaves this PC: the tag v<version>, the draft and its files. It never publishes the draft
#   and never pushes a branch.
# -Notes <file>: the text of the GitHub release (default artifacts/release/<number>-release-body.md).
# -WhatIf: prints every step still open and what it would run. Nothing runs and nothing is written.
# The other switches go to the scripts as they are: -Priority, -ForceTests, -AcceptDcsSkips and -AcceptOfxrRetries
#   (build-release.ps1), -NeuralRuntime (test-release.ps1), -AcceptOpenBlockers, -MatrixResults, -MatrixWaiver and
#   -TestWaiver (upload-release.ps1). They count for this run and are not remembered.
# Exit code: 0 the draft is complete, 1 a step failed, 2 it waits for a person. The output of each step is also in
# artifacts/release/release-<step>.log. Tests: scripts/test-release-command.ps1.
param([switch]$Status, [switch]$WhatIf, [switch]$Sign, [switch]$Draft, [string]$Notes,
    [ValidateSet('', 'Normal', 'BelowNormal')][string]$Priority = '', [switch]$ForceTests, [string]$AcceptDcsSkips,
    [string]$AcceptOfxrRetries, [string]$NeuralRuntime, [string]$AcceptOpenBlockers, [string]$MatrixResults, [string]$MatrixWaiver, [string]$TestWaiver)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'python.ps1')         # Get-PythonCommand
. (Join-Path $PSScriptRoot 'release-gates.ps1')  # Format-ReleaseWaiver
$version = & (Join-Path $PSScriptRoot 'version.ps1')
$number = $version -replace '-.*$', ''; $tag = "v$version"
$folder = Join-Path $root 'artifacts/release'
$text = if ($Notes) { [IO.Path]::GetFullPath($Notes, $PWD.Path) } else { Join-Path $folder "$number-release-body.md" }
$stateFile = Join-Path $folder 'release-state.json'; $lockFile = Join-Path $folder 'release.lock'
$knownList = 'src/DcsVr.Core/KnownComponents.txt'
$command = 'pwsh -NoProfile -File scripts\release.ps1'
$script:log = $null

# ---- The scripts it runs ------------------------------------------------------------------------------------------------
# -Name value for each switch that was given, as arguments of a script.
function Get-Given([string[]]$Names) { foreach ($name in $Names) { $value = Get-Variable $name -ValueOnly; if ($value) { "-$name"; $value } } }
function Format-Command([string[]]$Words) { ($Words | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -join ' ' }
# One program in a process of its own, its output shown and kept in the step's log; a failure stops the step.
function Invoke-Program([string]$Program, [string[]]$Arguments, [string]$Shown = (Format-Command (@($Program) + $Arguments))) {
    if ($WhatIf) { Write-Host "  would run: $Shown"; return }
    Write-Host "> $Shown"
    $lines = [Collections.Generic.List[string]]::new()
    $writer = [IO.StreamWriter]::new((Join-Path $root $script:log), $true); $writer.AutoFlush = $true; $writer.WriteLine("> $Shown")
    try { & $Program @Arguments 2>&1 | ForEach-Object { $line = "$_" -replace "`e\[[\d;]*m", ''; $lines.Add($line); Write-Host $line; $writer.WriteLine($line) } } finally { $writer.Dispose() }
    if ($LASTEXITCODE -eq 0) { return }
    # Its last words, and the lines that say FAIL before them.
    $spoken = @($lines | Where-Object { $_.Trim() }); $end = @($spoken | Select-Object -Last 4)
    $said = @($spoken | Select-Object -SkipLast 4 | Where-Object { $_ -cmatch '\bFAIL(ED)?\b' } | Select-Object -Last 12) + $end
    throw "$Shown ended with exit code $LASTEXITCODE.`n  $(($said | ForEach-Object { $_.Trim() }) -join "`n  ")"
}
function Write-Line([string]$Line) { Write-Host $Line; Add-Content -LiteralPath (Join-Path $root $script:log) -Value $Line -Encoding utf8 }
function Invoke-Script([string]$Name, [string[]]$Arguments) {
    $path = Join-Path $PSScriptRoot $Name
    $Arguments = @($Arguments | Where-Object { $_ })
    $shown = Format-Command (@("scripts\$Name") + $Arguments)
    if ($Name -like '*.py') { $python = @(Get-PythonCommand); Invoke-Program $python[0] (@($python | Select-Object -Skip 1) + @('-u', $path) + $Arguments) "py -3 $shown" }
    else { Invoke-Program 'pwsh' (@('-NoProfile', '-File', $path) + $Arguments) "pwsh -NoProfile -File $shown" }
}
# The release of this version on GitHub; $null when there is none.
function Get-GitHubRelease {
    $seen = @(& gh release view $tag --json 'isDraft,url,assets' 2>&1)
    if ($LASTEXITCODE -eq 0) { return ("$($seen | Where-Object { $_ -is [string] })" | ConvertFrom-Json) }
    if ("$seen" -match 'not found') { return $null }
    throw "The release $tag could not be read (gh release view: $seen)."
}

# ---- The steps ----------------------------------------------------------------------------------------------------------
# Run: what the step does. Files: the names below artifacts/release it made, asked after it passed. Word: the switch
# without which it does not start, and Why, said then.
$package = @(foreach ($name in "DcsControl-$version-Setup.exe", "DcsControl-$version-win-x64.zip") { $name; "$name.sha256"; "$name.sig" })
$steps = [ordered]@{
    # The quick ones first: what has to be mended or committed is known before the first long step.
    preflight = @{ Title = 'Preflight'; Run = { Invoke-Script 'release-preflight.ps1' (@('-NoScriptTests') + @(Get-Given 'AcceptDcsSkips', 'AcceptOfxrRetries', 'AcceptOpenBlockers')) } }
    known = @{ Title = 'List of known components'; Run = { Invoke-Script 'known-components.ps1' } }
    scripts = @{ Title = 'Script tests'; Run = { Invoke-Script 'test-scripts.ps1' @('-Cached') } }
    # Not DcsControl-<version>-build.json: the upload writes its waivers into it.
    build = @{ Title = 'Signed build'; Files = { $package }; Word = 'Sign'; Why = 'The next step builds the release and signs it with the release key.'
        Run = { Invoke-Script 'build-release.ps1' (@('-Sign') + @(if ($ForceTests) { '-ForceTests' }) + @(Get-Given 'Priority', 'AcceptDcsSkips', 'AcceptOfxrRetries')) } }
    sources = @{ Title = 'Sources ZIP'; Files = { "DcsControl-$version-sources.zip", "DcsControl-$version-sources.zip.sha256" }; Run = { Invoke-Script 'package-sources.py' } }
    test = @{ Title = 'Release test'; Files = { "DcsControl-$version-release-test.json" }
        Run = { Invoke-Script 'release-preflight.ps1' @('-Stage', 'Test'); Invoke-Script 'test-release.ps1' (@('-Publish') + @(Get-Given 'NeuralRuntime')) } }
    draft = @{ Title = 'Tag and draft'; Word = 'Draft'; Why = "The release is built, signed and tested. The next steps leave this PC: they push the tag $tag and make a draft with the files on GitHub, its text from $text. Nothing is published."
        Run = {
            Invoke-Script 'check-personal-data.ps1' @('-Paths', $text)
            # Every check of the upload that needs no tag, before the tag leaves this PC.
            Invoke-Script 'release-preflight.ps1' (@('-Stage', 'Upload') + @(Get-Given 'AcceptOpenBlockers'))
            Invoke-Script 'upload-release.ps1' (@('-CheckOnly') + $waivers)
            if ($WhatIf -or -not "$(& git -C $root rev-parse --verify --quiet "refs/tags/$tag" 2>$null)") { Invoke-Program 'git' @('tag', $tag, $commit) }
            Invoke-Program 'git' @('push', 'origin', "refs/tags/$tag")
            if (-not $WhatIf -and (Get-GitHubRelease)) { Write-Host "The release $tag is on GitHub already."; return }
            Invoke-Program 'gh' (@('release', 'create', $tag, '--draft', '--verify-tag', '--title', "DCS Control $($version -replace '-', ' ')", '--notes-file', $text) + @(if ($version -ne $number) { '--prerelease' }))
        } }
    upload = @{ Title = 'Files on the draft'; Word = 'Draft'; Why = "The next step uploads the files into the draft $tag on GitHub. Nothing is published."
        Files = { @((Get-Content -LiteralPath (Join-Path $folder "DcsControl-$version-release-test.json") -Raw | ConvertFrom-Json -AsHashtable).files.Keys) + @(if ($manual) { $manual }) }
        Run = {
            # Files an earlier upload of this commit left on the draft are replaced, also one that was cut off.
            $again = $state.uploadBegun; $state.uploadBegun = $true; Save-State
            Invoke-Script 'upload-release.ps1' (@('-Tag', $tag) + $waivers + @(if ($again) { '-Replace' }))
            if (-not $manual) { Write-Host "  No manual goes with it: the one in the app is of $manualVersion."; return }
            $copy = Join-Path $folder $manual
            if (-not $WhatIf) { Copy-Item -LiteralPath (Join-Path $root 'src/DcsVr.App/ui/manual/User-Manual.pdf') -Destination $copy -Force }
            Invoke-Program 'gh' @('release', 'upload', $tag, $copy, '--clobber')
        } }
    # Looked at in every run: what it reads is not on this PC.
    compare = @{ Title = 'Files on GitHub against the ones here'; Run = {
            if ($WhatIf) { Write-Host "  would read the draft $tag and compare the SHA-256 of each file with the one here"; return }
            $there = Get-GitHubRelease; $here = $state.steps.upload.files; $wrong = [Collections.Generic.List[string]]::new()
            if (-not $there) { $state.steps.upload.result = 'failed'; throw "There is no release $tag on GitHub any more." }
            foreach ($asset in $there.assets) {
                $verdict = if (-not $here.Contains($asset.name)) { 'NOT OURS' } elseif (-not $asset.digest) { 'NO DIGEST' } elseif ($asset.digest -eq "sha256:$($here[$asset.name])") { 'same' } else { 'DIFFERENT' }
                if ($verdict -ne 'same') { $wrong.Add("$verdict $($asset.name)") }
                Write-Line ('  {0,-10} {1}  {2:n0} bytes' -f $verdict, $asset.name, $asset.size)
            }
            foreach ($name in $here.Keys) { if ($name -notin @($there.assets.name)) { $wrong.Add("MISSING $name"); Write-Line "  MISSING    $name" } }
            $state.steps.compare.url = $there.url; $state.steps.compare.isDraft = $there.isDraft
            if (@($wrong | Where-Object { $_ -notlike 'NO DIGEST*' }).Count) { $state.steps.upload.result = 'failed'; $state.steps.upload.message = "Not as here: $($wrong -join ', ')" }
            if ($wrong.Count) { throw "The release $tag on GitHub is not what is here: $($wrong -join ', ').$(if ($there.isDraft) { ' It is still a draft.' } else { ' IT IS PUBLISHED: pilots can download these files.' })" }
        } }
}
$waivers = @(Get-Given 'AcceptOpenBlockers', 'MatrixResults', 'MatrixWaiver', 'TestWaiver')
# The manual in the app goes with the release under its public name, when it is of this version.
$manualPages = Join-Path $root 'src/DcsVr.App/ui/manual/pages.json'
$manualVersion = if (Test-Path -LiteralPath $manualPages) { (Get-Content -LiteralPath $manualPages -Raw | ConvertFrom-Json).version } else { 'no version' }
$manual = if ($manualVersion -eq $number) { "DcsControl-$number-User-Manual.pdf" } else { $null }

# ---- What it remembers --------------------------------------------------------------------------------------------------
$commit = "$(& git -C $root rev-parse HEAD 2>$null)".Trim()
if ($commit -notmatch '^[0-9a-f]{40,64}$') { throw 'A release is made in a git checkout, and the commit of this folder could not be read.' }
function Get-Changes { $changes = @(& git -C $root status --porcelain); if ($LASTEXITCODE -ne 0) { throw 'git status failed.' }; $changes }
$state = $null; $other = ''
if (Test-Path -LiteralPath $stateFile) {
    $state = try { Get-Content -LiteralPath $stateFile -Raw | ConvertFrom-Json -AsHashtable } catch { $null }
    if (-not $state -or -not $state.steps) { $state = $null; $other = 'The record of the last run cannot be read: every step runs again.' }
    elseif ($state.commit -ne $commit) { $other = "The last run was of commit $($state.commit.Substring(0, 8)) ($($state.version)): this one starts anew."; $state = $null }
}
if (-not $state) { $state = @{ commit = $commit; version = $version; uploadBegun = $false; steps = @{} } }
function Save-State {
    if ($WhatIf) { return }
    $all = [ordered]@{ commit = $commit; version = $version; uploadBegun = [bool]$state.uploadBegun; steps = [ordered]@{} }
    foreach ($id in $steps.Keys) { if ($state.steps[$id]) { $all.steps[$id] = $state.steps[$id] } }
    # In one move: a run that is ended here leaves the old file or the new one, never half of one.
    $all | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath "$stateFile.new" -Encoding utf8
    Move-Item -LiteralPath "$stateFile.new" -Destination $stateFile -Force
}
function Get-Sha256([string]$Name) { (Get-FileHash -LiteralPath (Join-Path $folder $Name) -Algorithm SHA256).Hash.ToLowerInvariant() }
# Why a step is still open: '' when it passed at this commit and left the files that are there now.
function Get-OpenReason([string]$Id) {
    $record = $state.steps[$Id]
    if (-not $record) { return 'to do' }
    if ($record.result -eq 'running') { return $(if (Test-Running) { 'running now' } else { 'interrupted' }) }
    if ($record.result -ne 'passed') { return $record.result }
    foreach ($name in $record.files.Keys) {
        if (-not (Test-Path -LiteralPath (Join-Path $folder $name))) { return "again: $name is gone" }
        if ((Get-Sha256 $name) -ne $record.files[$name]) { return "again: $name was changed since" }
    }
    ''
}
# The first open step ('' when all passed) and why it is open. The ones after it rest on it, whatever they left.
function Get-OpenStep { foreach ($id in $steps.Keys) { $reason = Get-OpenReason $id; if ($reason) { return @{ Id = $id; Reason = $reason } } }; @{ Id = ''; Reason = '' } }
# One run at a time: it holds the lock file open, so Windows frees it when the run ends in any way.
function Enter-Run { try { [IO.File]::Open($lockFile, 'OpenOrCreate', 'ReadWrite', 'None') } catch [IO.IOException] { $null } }
function Test-Running {
    if (-not (Test-Path -LiteralPath $lockFile)) { return $false }
    try { [IO.File]::Open($lockFile, 'Open', 'Read', 'ReadWrite').Dispose(); $false } catch [IO.IOException] { $true }
}

# ---- What a person has to do --------------------------------------------------------------------------------------------
function Write-Next([string]$Message, [string]$Type) {
    Write-Host "`n$Message" -ForegroundColor Yellow
    if ($Type) { Write-Host "Type: $Type" -ForegroundColor Yellow }
}
# The command that goes on at a step, with the word it needs.
function Get-NextCommand([string]$Id) { "$command$(if ($steps[$Id].Word) { " -$($steps[$Id].Word)" })" }
function Stop-ForPerson([string]$Message, [string]$Type) {
    if ($WhatIf) { Write-Host "  would stop here for you: $Message"; return }
    if ($id) { $state.steps[$id] = @{ result = 'waits for you'; message = $Message; started = Get-Date }; Save-State }
    Write-Next $Message $Type
    Write-Host 'RELEASE: WAITS FOR YOU'
    exit 2
}
function Get-WordNeeded([string]$Id) { "$($steps[$Id].Why) It needs your word." }
function Get-Failure([string]$Id) { "$($steps[$Id].Title) failed: $($state.steps[$Id].message)`nMend it, then run this again: it goes on at this step. The whole output: $($state.steps[$Id].log)" }
# What to do about uncommitted changes; the new lines of the known components are the usual ones.
function Get-CommitAdvice([string[]]$Changes) {
    if ($Changes.Count -eq 1 -and $Changes[0].EndsWith($knownList)) {
        return @{ Message = "This version's files are new in $knownList. The list belongs to the release: commit it, then run this again."; Type = "git commit -m `"Known components of $version`" -- $knownList" }
    }
    @{ Message = "A release is made from a commit, and this checkout has $($Changes.Count) uncommitted or untracked path(s):`n  $((@($Changes | Select-Object -First 10) | ForEach-Object { $_.Trim() }) -join "`n  ")`nCommit them or move them out, then run this again."; Type = '' }
}
function Write-Done {
    $seen = $state.steps.compare
    $record = Join-Path $folder "DcsControl-$version-build.json"
    $waived = @(if (Test-Path -LiteralPath $record) { (Get-Content -LiteralPath $record -Raw | ConvertFrom-Json).waivers | Where-Object { $_ } | ForEach-Object { "     - $(Format-ReleaseWaiver $_)" } })
    $todo = @(if ($seen.isDraft) {
            "Read the draft: $($seen.url)$(if ($waived.Count) { "`n     Its text has to say what was waived:`n$($waived -join "`n")" })"
            "Publish it there. Nobody can download it before." }
        'Submit the setup and the ZIP to Microsoft (docs/DEVELOPING.md, "Releases").'
        "Bring the tagged commit to main."
        'For the next release: the line in scripts/release-fixtures.ps1.')
    Write-Next "$($state.steps.upload.files.Count) files are on GitHub, each the same as here. $(if ($seen.isDraft) { 'The release is a draft.' } else { 'The release is published.' }) Left for you:`n$((1..$todo.Count | ForEach-Object { "  $_. $($todo[$_ - 1])" }) -join "`n")"
}

if ($Status) {
    Write-Host "Release $version at commit $($commit.Substring(0, 8))"
    if ($other) { Write-Host $other }
    $open = Get-OpenStep; $after = $false
    foreach ($id in $steps.Keys) {
        $record = $state.steps[$id]
        if ($id -eq $open.Id) { $what, $why = $open.Reason -split ': ', 2; $after = $true }
        elseif ($after) { $what = 'to do'; $why = '' }
        else { $what = 'passed'; $why = '{0:yyyy-MM-dd HH:mm}, {1:n0} s' -f $record.started, $record.seconds }
        Write-Host ('  {0,-14} {1}{2}' -f $what, $steps[$id].Title, $(if ($why) { " ($why)" }))
    }
    $changes = @(Get-Changes)
    if (Test-Running) { Write-Next 'A run is going on. Nothing to do now.' }
    elseif ($changes.Count) { $advice = Get-CommitAdvice $changes; Write-Next $advice.Message $advice.Type }
    elseif (-not $open.Id) { Write-Done }
    elseif ($open.Reason -eq 'failed') { Write-Next (Get-Failure $open.Id) (Get-NextCommand $open.Id) }
    elseif ($open.Reason -eq 'waits for you') { Write-Next $state.steps[$open.Id].message (Get-NextCommand $open.Id) }
    elseif ($steps[$open.Id].Word) { Write-Next (Get-WordNeeded $open.Id) (Get-NextCommand $open.Id) }
    else { Write-Next "Next step: $($steps[$open.Id].Title)." $command }
    exit 0
}

# ---- The run ------------------------------------------------------------------------------------------------------------
$id = $null; $lock = $null
Push-Location -LiteralPath $root  # git and gh take the repository from the folder they are started in
try {
    if (-not $WhatIf) {
        New-Item -ItemType Directory -Path $folder -Force | Out-Null
        $lock = Enter-Run
        if (-not $lock) { Write-Host 'Another run of this command is going on in this checkout.'; exit 1 }
    }
    Write-Host "Release $version at commit $($commit.Substring(0, 8))$(if ($WhatIf) { ' (-WhatIf: nothing runs)' })"
    if ($other) { Write-Host $other }
    $changes = @(Get-Changes)
    if ($changes.Count) { $advice = Get-CommitAdvice $changes; Stop-ForPerson $advice.Message $advice.Type }
    $open = Get-OpenStep; if (-not $open.Id) { $open.Id = 'compare' }
    $ids = @($steps.Keys); $first = $ids.IndexOf($open.Id)
    # Told now, not after the build.
    if ($Draft -and $first -le $ids.IndexOf('draft') -and -not (Test-Path -LiteralPath $text -PathType Leaf)) { Stop-ForPerson "The text of the release is missing. Write it to $text, or name it with -Notes <file>." (Get-NextCommand 'draft') }
    foreach ($id in $ids | Select-Object -First $first) { Write-Host "passed before: $($steps[$id].Title)" }
    foreach ($id in $ids | Select-Object -Skip $first) {
        $step = $steps[$id]
        Write-Host "`n== $($step.Title)$(if ($id -eq $open.Id -and $open.Reason -notin '', 'to do') { " ($($open.Reason))" })"
        # The switch of this very run: no word is remembered, and what the step did before stays until it starts.
        if ($step.Word -and -not (Get-Variable $step.Word -ValueOnly)) {
            if ($WhatIf) { Write-Host "  would stop here for you: it needs -$($step.Word)" }
            else { Write-Next (Get-WordNeeded $id) (Get-NextCommand $id); Write-Host 'RELEASE: WAITS FOR YOU'; exit 2 }
        }
        if ($WhatIf) { & $step.Run; continue }
        foreach ($later in $ids | Select-Object -Skip $ids.IndexOf($id)) { $state.steps.Remove($later) }
        $script:log = "artifacts/release/release-$id.log"
        $record = $state.steps[$id] = @{ result = 'running'; started = Get-Date; seconds = 0; message = ''; log = $script:log; files = [ordered]@{} }
        Set-Content -LiteralPath (Join-Path $root $script:log) -Value "$($step.Title), $version at $commit" -Encoding utf8
        Save-State
        $clock = [Diagnostics.Stopwatch]::StartNew()
        try {
            & $step.Run
            if ($step.Files) { foreach ($name in @(& $step.Files)) { $record.files[$name] = Get-Sha256 $name } }
            $record.result = 'passed'
        } catch { $record.result = 'failed'; $record.message = "$($_.Exception.Message)" }
        $record.seconds = [Math]::Round($clock.Elapsed.TotalSeconds)
        # A step counts only for the clean commit it started at.
        $changes = @(Get-Changes)
        if ("$(& git -C $root rev-parse HEAD)".Trim() -ne $commit) { $record.result = 'failed'; $record.message = "The commit of this checkout changed while the step ran. $($record.message)" }
        elseif ($changes.Count -and ($record.result -eq 'passed' -or $changes[0].EndsWith($knownList))) { $advice = Get-CommitAdvice $changes; Stop-ForPerson $advice.Message $advice.Type }
        Save-State
        if ($record.result -ne 'passed') { Write-Next (Get-Failure $id) (Get-NextCommand $id); Write-Host "RELEASE: FAIL ($($step.Title))"; exit 1 }
        Write-Host "passed: $($step.Title) ($($record.seconds) s)"
    }
    if ($WhatIf) { exit 0 }
    Write-Done
    Write-Host 'RELEASE: THE FILES ON GITHUB ARE THE ONES HERE'
    exit 0
} finally { if ($lock) { $lock.Dispose() }; Pop-Location }
