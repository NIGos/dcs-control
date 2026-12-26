#Requires -Version 7
# Tests for scripts/release.ps1, in a scratch checkout in TEMP: the real command among stand-ins for the scripts it
# runs, with a folder as origin and a gh that keeps the release in a folder. Nothing is built or signed, and nothing
# reaches GitHub or this checkout.
#   pwsh -NoProfile -File scripts\test-release-command.ps1
$ErrorActionPreference = 'Stop'
$scratch = Join-Path ([IO.Path]::GetTempPath()) ("dcsc-release-test-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$repo = Join-Path $scratch 'repo'; $scripts = Join-Path $repo 'scripts'; $release = Join-Path $repo 'artifacts/release'
$origin = Join-Path $scratch 'origin.git'; $github = Join-Path $scratch 'github'; $calls = Join-Path $scratch 'calls.txt'
$script:fail = 0; $script:pass = 0
function Check([string]$Name, [bool]$Ok, [string]$Detail) { if ($Ok) { $script:pass++ } else { $script:fail++; Write-Host "FAIL $Name$(if ($Detail) { ": $Detail" })" } }
function Write-File([string]$Path, [string]$Text) { New-Item -ItemType Directory -Path (Split-Path -Parent $Path) -Force | Out-Null; [IO.File]::WriteAllText($Path, $Text) }
function Set-Git { & git -C $repo -c user.name=test -c user.email=test@localhost @args 2>&1 | Out-Null; if ($LASTEXITCODE) { throw "git $args failed" } }
# One run of the command: its exit code, its output, and what the stand-ins were called with since the last run.
function Run {
    Remove-Item -LiteralPath $calls -ErrorAction SilentlyContinue
    $output = @(& pwsh -NoProfile -File (Join-Path $scripts 'release.ps1') @args 2>&1 | ForEach-Object { "$_" })
    [pscustomobject]@{ Exit = $LASTEXITCODE; Text = $output -join "`n"; Calls = @(if (Test-Path -LiteralPath $calls) { Get-Content -LiteralPath $calls }) }
}
# A stand-in fails while the file fail-<name> is there.
function Set-Failing([string]$Name) { Get-ChildItem -LiteralPath $scratch -Filter 'fail-*' | Remove-Item; if ($Name) { Write-File (Join-Path $scratch "fail-$Name") '' } }
function Get-State { Get-Content -LiteralPath (Join-Path $release 'release-state.json') -Raw | ConvertFrom-Json -AsHashtable }
function Same([object[]]$Calls, [string[]]$Want) { $Calls.Count -eq $Want.Count -and -not @(0..($Want.Count - 1) | Where-Object { $Calls[$_] -notlike $Want[$_] }).Count }

$head = @'
$scratch = Split-Path -Parent (Split-Path -Parent $PSScriptRoot); $name = Split-Path -Leaf $PSCommandPath
$root = Split-Path -Parent $PSScriptRoot; $release = Join-Path $root 'artifacts/release'; $package = "DcsControl-1.2.3-preview"
Add-Content -LiteralPath "$scratch/calls.txt" -Value "$name $args".Trim()
if (Test-Path -LiteralPath "$scratch/fail-$name") { Write-Host "FAIL  the stand-in $name says no"; 1..5 | ForEach-Object { Write-Host "more $_" }; throw 'its last words' }

'@
$stand = @{
    'release-preflight.ps1' = ''
    'test-scripts.ps1' = 'if (Test-Path "$scratch/commit-now") { Remove-Item "$scratch/commit-now"; & git -C $root -c user.name=test -c user.email=test@localhost commit -q --allow-empty -m other }'
    'check-personal-data.ps1' = ''
    'known-components.ps1' = @'
if (Test-Path "$scratch/new-lines") { Remove-Item "$scratch/new-lines"; Add-Content "$root/src/DcsVr.Core/KnownComponents.txt" 'new line'; exit 3 }
'@
    'build-release.ps1' = @'
foreach ($file in "$package-Setup.exe", "$package-win-x64.zip") { foreach ($side in '', '.sha256', '.sig') { Set-Content "$release/$file$side" "$file$side $([Guid]::NewGuid())" } }
Set-Content "$release/$package-build.json" '{ "waivers": [] }'
'@
    'test-release.ps1' = @'
$files = [ordered]@{}; Get-ChildItem $release -File -Filter "$package-*" | Where-Object Name -notlike '*.json' | ForEach-Object { $files[$_.Name] = 'x' }
@{ files = $files } | ConvertTo-Json | Set-Content "$release/$package-release-test.json"
'@
    'upload-release.ps1' = @'
if ($args -contains '-CheckOnly') { exit 0 }
Set-Content "$release/$package-build.json" '{ "waivers": [ { "kind": "matrix", "reason": "flown by hand", "by": "test", "date": "today", "stage": "upload" } ] }'
$files = @(Get-ChildItem $release -File -Filter "$package-*" | Where-Object Name -notlike '*.json' | ForEach-Object FullName)
& gh release upload v1.2.3-preview @files; exit $LASTEXITCODE
'@
}
$fakeGh = @'
$scratch = Split-Path -Parent $PSScriptRoot; $here = "$scratch/github/$($args[2])"
Add-Content -LiteralPath "$scratch/calls.txt" -Value "gh $args"
if ($args[1] -eq 'view') {
    if (-not (Test-Path $here)) { Write-Error 'release not found' -ErrorAction Continue; exit 1 }
    Write-Error 'a notice that is not JSON' -ErrorAction Continue
    $assets = @(Get-ChildItem $here -File | ForEach-Object { @{ name = $_.Name; size = $_.Length; digest = 'sha256:' + (Get-FileHash $_.FullName).Hash.ToLowerInvariant() } })
    @{ isDraft = -not (Test-Path "$scratch/published"); url = 'https://example.invalid/draft'; assets = $assets } | ConvertTo-Json -Depth 4 -Compress; exit 0
}
if (Test-Path "$scratch/fail-gh-$($args[1])") { 'FAILED: no network'; exit 1 }
if ($args[1] -eq 'create') { New-Item -ItemType Directory $here -Force | Out-Null }
if ($args[1] -eq 'upload') { $args | Select-Object -Skip 3 | Where-Object { $_ -ne '--clobber' } | ForEach-Object { Copy-Item -LiteralPath $_ -Destination $here -Force } }
exit 0
'@
$oldPath = $env:PATH
try {
    foreach ($name in 'release.ps1', 'python.ps1', 'release-gates.ps1', 'source-commit.ps1', 'version.ps1') { Write-File (Join-Path $scripts $name) ([IO.File]::ReadAllText((Join-Path $PSScriptRoot $name))) }
    foreach ($name in $stand.Keys) { Write-File (Join-Path $scripts $name) ($head + $stand[$name]) }
    Write-File (Join-Path $scripts 'package-sources.py') @'
import pathlib, sys
root = pathlib.Path(__file__).resolve().parent.parent
with open(root.parent / 'calls.txt', 'a') as calls: calls.write('package-sources.py\n')
if (root.parent / 'fail-package-sources.py').exists(): sys.exit('FAILED: the stand-in says no')
for side in ('', '.sha256'): (root / f'artifacts/release/DcsControl-1.2.3-preview-sources.zip{side}').write_text('sources' + side)
'@
    Write-File (Join-Path $repo 'Directory.Build.props') '<Project><PropertyGroup><VersionPrefix>1.2.3</VersionPrefix><VersionSuffix>preview</VersionSuffix></PropertyGroup></Project>'
    Write-File (Join-Path $repo '.gitignore') "artifacts/`n"
    Write-File (Join-Path $repo 'src/DcsVr.Core/KnownComponents.txt') "a line`n"
    Write-File (Join-Path $repo 'src/DcsVr.App/ui/manual/pages.json') '{ "version": "1.2.3" }'
    Write-File (Join-Path $repo 'src/DcsVr.App/ui/manual/User-Manual.pdf') 'the manual'
    Write-File (Join-Path $scratch 'bin/gh.ps1') $fakeGh
    & git init -q --bare $origin; & git init -q $repo; Set-Git remote add origin $origin; Set-Git add -A; Set-Git commit -q -m one
    # The stand-in gh comes first, and a real one could reach nothing: no such host, and origin is a folder.
    $env:PATH = "$(Join-Path $scratch 'bin');$env:PATH"; $env:GH_HOST = 'example.invalid'; $env:GH_TOKEN = 'none'
    if ((Get-Command gh | Select-Object -First 1).Source -ne (Join-Path $scratch 'bin/gh.ps1').Replace('/', '\')) { throw 'the stand-in gh is not the first one found' }

    # ---- -WhatIf and -Status do nothing ------------------------------------------------------------------------------
    $run = Run -WhatIf
    Check 'what-if: names every step and its command, runs none' ($run.Exit -eq 0 -and -not $run.Calls.Count -and @('release-preflight.ps1 -NoScriptTests', 'known-components.ps1', 'test-scripts.ps1 -Cached', 'build-release.ps1 -Sign', 'package-sources.py', 'test-release.ps1 -Publish', 'git tag v1.2.3-preview', 'gh release create', 'upload-release.ps1 -Tag', 'compare the SHA-256' | Where-Object { -not $run.Text.Contains($_) }).Count -eq 0) $run.Text
    # The stand-ins take any switch, so the real scripts are asked whether they know the ones they get.
    $run = Run -WhatIf -Sign -Draft -ForceTests -Priority Normal -AcceptDcsSkips why -AcceptOfxrRetries why -NeuralRuntime file -AcceptOpenBlockers Q1 -MatrixResults file -MatrixWaiver why -TestWaiver why
    $asked = 0; $unknown = @(foreach ($line in $run.Text -split "`n") {
            if ($line -notmatch 'would run: pwsh -NoProfile -File scripts\\(\S+)(.*)') { continue }
            $script = $Matches[1]; $known = (Get-Command (Join-Path $PSScriptRoot $script)).Parameters.Keys
            foreach ($switch in [regex]::Matches($Matches[2], '(?<=\s-)[A-Za-z]+').Value) { $asked++; if ($switch -notin $known) { "$script -$switch" } }
        })
    Check 'every switch it gives is one of the real script' ($run.Exit -eq 0 -and $asked -ge 20 -and -not $unknown.Count) "$asked asked, unknown: $unknown"
    $status = Run -Status
    Check 'status before the first run: the first step and the command' ($status.Exit -eq 0 -and $status.Text -match 'Next step: Preflight' -and -not $status.Calls.Count) $status.Text
    Check 'neither wrote anything' (-not (Test-Path -LiteralPath (Join-Path $repo 'artifacts')))

    # ---- A failure in each step, up to the signature: the next run goes on there ------------------------------------------
    Set-Failing 'release-preflight.ps1'
    $run = Run -Sign
    Check 'a failed step ends the run' ($run.Exit -eq 1 -and $run.Calls.Count -eq 1 -and $run.Text.Contains('RELEASE: FAIL (Preflight)')) $run.Text
    $status = Run -Status
    Check 'status says what failed, in the script''s words, and where to read on' ($status.Text -match 'failed\s+Preflight' -and $status.Text.Contains('the stand-in release-preflight.ps1 says no') -and $status.Text.Contains('its last words') -and -not $status.Text.Contains([char]27) -and $status.Text.Contains('artifacts/release/release-preflight.log')) $status.Text
    Set-Failing 'known-components.ps1'
    $run = Run
    Check 'it goes on with the preflight, then the list fails' ($run.Exit -eq 1 -and (Same $run.Calls 'release-preflight.ps1 -NoScriptTests', 'known-components.ps1')) "$($run.Calls)"
    Set-Failing 'test-scripts.ps1'
    $run = Run
    Check 'it goes on with the list, then the script tests fail' ($run.Exit -eq 1 -and (Same $run.Calls 'known-components.ps1', 'test-scripts.ps1 -Cached')) "$($run.Calls)"
    Set-Failing ''; Write-File (Join-Path $scratch 'commit-now') ''
    $run = Run
    Check 'a commit made while a step runs: the step does not count' ($run.Exit -eq 1 -and $run.Text.Contains('changed while the step ran')) $run.Text
    & git -C $repo reset -q --soft 'HEAD~1'
    $run = Run
    Check 'without -Sign it stops before the signed build' ($run.Exit -eq 2 -and (Same $run.Calls 'test-scripts.ps1 -Cached') -and $run.Text.Contains('scripts\release.ps1 -Sign')) $run.Text
    Check 'and leaves no signature' (-not (Get-ChildItem -LiteralPath $release -Filter '*.sig'))
    $status = Run -Status
    Check 'status: it needs a word for the signature' ($status.Text.Contains('signs it with the release key') -and $status.Text.Contains('Type: pwsh -NoProfile -File scripts\release.ps1 -Sign')) $status.Text

    # ---- New lines of the known components: a commit, and everything anew ---------------------------------------------------
    Write-File (Join-Path $repo 'src/other.txt') 'x'; Set-Git add -A; Set-Git commit -q -m two; Write-File (Join-Path $scratch 'new-lines') ''
    $run = Run -Sign
    Check 'another commit starts anew' ($run.Text.Contains('this one starts anew') -and $run.Calls[0] -eq 'release-preflight.ps1 -NoScriptTests') $run.Text
    Check 'new lines stop for the commit, before the tests and the build' ($run.Exit -eq 2 -and $run.Calls.Count -eq 2 -and $run.Text.Contains('Type: git commit -m "Known components of 1.2.3-preview" -- src/DcsVr.Core/KnownComponents.txt')) $run.Text
    $status = Run -Status
    Check 'status says the same' ($status.Text.Contains('commit it, then run this again')) $status.Text
    Check 'uncommitted changes: nothing runs' ((Run -Sign).Calls.Count -eq 0)
    Set-Git commit -q -m 'known components' -- src/DcsVr.Core/KnownComponents.txt

    # ---- The signed build, the sources and the release test ---------------------------------------------------------------------
    Set-Failing 'build-release.ps1'
    $run = Run -Sign -ForceTests -AcceptOfxrRetries 'one retry, looked at' -Priority BelowNormal
    Check 'the switches of the scripts reach them' (Same $run.Calls 'release-preflight.ps1 -NoScriptTests -AcceptOfxrRetries one retry, looked at', 'known-components.ps1', 'test-scripts.ps1 -Cached', 'build-release.ps1 -Sign -ForceTests -Priority BelowNormal -AcceptOfxrRetries one retry, looked at') "$($run.Calls -join ' | ')"
    $run = Run
    Check 'a failed build does not keep the word: the next run asks again' ($run.Exit -eq 2 -and -not $run.Calls.Count) $run.Text
    Set-Failing 'package-sources.py'
    Check 'the sources fail' ((Same (Run -Sign).Calls 'build-release.ps1 -Sign', 'package-sources.py'))
    Set-Failing 'test-release.ps1'
    Check 'it goes on with the sources, without a new signature' ((Same (Run).Calls 'package-sources.py', 'release-preflight.ps1 -Stage Test', 'test-release.ps1 -Publish'))
    Set-Failing ''
    $run = Run
    Check 'it goes on with the test, then stops before anything leaves the PC' ($run.Exit -eq 2 -and (Same $run.Calls 'release-preflight.ps1 -Stage Test', 'test-release.ps1 -Publish') -and $run.Text.Contains('scripts\release.ps1 -Draft') -and -not "$(& git -C $origin tag)") $run.Text
    Check 'the state holds the commit and the hash of each file' ((Get-State).commit -eq "$(& git -C $repo rev-parse HEAD)" -and (Get-State).steps.build.files.Count -eq 6 -and (Get-State).steps.sources.files.Count -eq 2)

    # ---- A changed file ----------------------------------------------------------------------------------------------------------
    Add-Content -LiteralPath (Join-Path $release 'DcsControl-1.2.3-preview-sources.zip') 'x'
    $status = Run -Status
    Check 'status: a changed file opens its step again, and the ones after it' ($status.Text -match 'again\s+Sources ZIP \(DcsControl-1.2.3-preview-sources.zip was changed since\)' -and $status.Text -match 'to do\s+Release test') $status.Text
    Check 'the step that made it runs again, and the test after it' ((Same (Run).Calls 'package-sources.py', 'release-preflight.ps1 -Stage Test', 'test-release.ps1 -Publish'))
    Remove-Item -LiteralPath (Join-Path $release 'DcsControl-1.2.3-preview-sources.zip.sha256')
    $status = Run -Status
    Check 'status: a file that is gone opens its step again' ($status.Exit -eq 0 -and $status.Text -match 'again\s+Sources ZIP \(DcsControl-1.2.3-preview-sources.zip.sha256 is gone\)') $status.Text
    Add-Content -LiteralPath (Join-Path $release 'DcsControl-1.2.3-preview-Setup.exe') 'x'
    $run = Run
    Check 'a changed setup needs a new signature, so the word for it' ($run.Exit -eq 2 -and -not $run.Calls.Count -and $run.Text.Contains('Setup.exe was changed since')) $run.Text
    Check 'and with it the build, the sources and the test run' ((Run -Sign).Calls.Count -eq 4)

    # ---- The draft --------------------------------------------------------------------------------------------------------------------
    $run = Run -Draft
    Check 'without the text of the release nothing starts' ($run.Exit -eq 2 -and -not $run.Calls.Count -and $run.Text.Contains('1.2.3-release-body.md')) $run.Text
    Write-File (Join-Path $release '1.2.3-release-body.md') 'text'
    Set-Failing 'upload-release.ps1'
    $run = Run -Draft -MatrixWaiver 'flown by hand' -AcceptOpenBlockers 'Q1, Q2'
    Check 'a refused upload is known before the tag exists' ($run.Exit -eq 1 -and (Same $run.Calls 'check-personal-data.ps1 -Paths *', 'release-preflight.ps1 -Stage Upload -AcceptOpenBlockers Q1, Q2', 'upload-release.ps1 -CheckOnly -AcceptOpenBlockers Q1, Q2 -MatrixWaiver flown by hand') -and -not "$(& git -C $repo tag)") "$($run.Calls -join ' | ')"
    Set-Failing 'gh-create'
    $run = Run -Draft
    Check 'the draft fails after the tag was pushed' ($run.Exit -eq 1 -and "$(& git -C $origin tag)" -eq 'v1.2.3-preview' -and -not (Test-Path $github)) $run.Text
    Check 'the pushed tag is the commit, and no branch was pushed' ("$(& git -C $origin rev-parse v1.2.3-preview)" -eq "$(& git -C $repo rev-parse HEAD)" -and -not "$(& git -C $origin branch)")
    Set-Failing 'gh-upload'
    $run = Run -Draft
    Check 'it goes on with the draft, then the upload fails' ($run.Exit -eq 1 -and $run.Text.Contains('RELEASE: FAIL (Files on the draft)') -and @($run.Calls -like 'gh release create v1.2.3-preview --draft --verify-tag --title DCS Control 1.2.3 preview --notes-file * --prerelease').Count -eq 1) "$($run.Calls -join ' | ')"
    Check 'the first upload replaces nothing' (-not @($run.Calls -like '*-Replace*').Count)
    Set-Failing ''
    $run = Run
    Check 'without -Draft the upload does not go on' ($run.Exit -eq 2 -and -not $run.Calls.Count)
    $run = Run -Draft
    Check 'the upload goes on, replacing what the last one left, and the draft is compared' ($run.Exit -eq 0 -and $run.Calls[0] -eq 'upload-release.ps1 -Tag v1.2.3-preview -Replace' -and $run.Text.Contains('9 files are on GitHub, each the same as here')) $run.Text
    Check 'the manual goes with it' ((Test-Path "$github/v1.2.3-preview/DcsControl-1.2.3-User-Manual.pdf"))
    Check 'what is left is said, with the waiver the text must name' ($run.Text.Contains('Publish it there') -and $run.Text.Contains('Microsoft') -and $run.Text.Contains('flown by hand')) $run.Text
    Check 'nothing was published' (-not @($run.Calls -match '--draft=false|release edit').Count)

    # ---- After it ----------------------------------------------------------------------------------------------------------------------
    $run = Run
    Check 'once more: only the comparison' ($run.Exit -eq 0 -and (Same $run.Calls 'gh release view v1.2.3-preview --json isDraft,url,assets')) "$($run.Calls -join ' | ')"
    Add-Content -LiteralPath "$github/v1.2.3-preview/DcsControl-1.2.3-preview-win-x64.zip" 'x'
    Remove-Item -LiteralPath "$github/v1.2.3-preview/DcsControl-1.2.3-User-Manual.pdf"
    $run = Run
    Check 'a file that differs on GitHub is found, and a missing one' ($run.Exit -eq 1 -and $run.Text.Contains('DIFFERENT DcsControl-1.2.3-preview-win-x64.zip') -and $run.Text.Contains('MISSING DcsControl-1.2.3-User-Manual.pdf')) $run.Text
    Check 'the files go up again, then all is well' ((Run -Draft).Exit -eq 0)
    Add-Content -LiteralPath (Join-Path $release 'DcsControl-1.2.3-preview-sources.zip') 'x'
    $run = Run
    Check 'a file changed after the upload: made and tested again, and what rests on it is open' ($run.Exit -eq 2 -and (Same $run.Calls 'package-sources.py', 'release-preflight.ps1 -Stage Test', 'test-release.ps1 -Publish') -and -not @('draft', 'upload', 'compare' | Where-Object { (Get-State).steps.Contains($_) }).Count) "$($run.Calls -join ' | ')"
    $run = Run -Draft
    Check 'and put on the same draft again' ($run.Exit -eq 0 -and $run.Calls -contains 'upload-release.ps1 -Tag v1.2.3-preview -Replace' -and -not @($run.Calls -like 'gh release create*').Count) "$($run.Calls -join ' | ')"
    Write-File (Join-Path $scratch 'published') ''
    $run = Run
    Check 'after a person published it, the rest of the list is left' ($run.Exit -eq 0 -and $run.Text.Contains('The release is published') -and -not $run.Text.Contains('Publish it there')) $run.Text

    # ---- A run that was cut off, and two at once ----------------------------------------------------------------------------------------------
    $state = Get-State; $state.steps.test.result = 'running'; $state | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $release 'release-state.json')
    Check 'status: a run that was cut off' ((Run -Status).Text -match 'interrupted\s+Release test')
    $lock = [IO.File]::Open((Join-Path $release 'release.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
    try { Check 'two runs at once: the second one refuses' ((Run).Text.Contains('Another run')); Check 'status: a run is going on' ((Run -Status).Text -match 'running now\s+Release test') } finally { $lock.Dispose() }
    Set-Content -LiteralPath (Join-Path $release 'release-state.json') '{ broken'
    $run = Run
    Check 'a record that cannot be read: every step again' ($run.Text.Contains('cannot be read') -and $run.Calls[0] -eq 'release-preflight.ps1 -NoScriptTests') $run.Text
    Write-File (Join-Path $repo 'src/DcsVr.App/ui/manual/pages.json') '{ "version": "1.2.2" }'; Set-Git commit -q -a -m 'older manual'
    Check 'a manual of another version does not go with it' ((Run -WhatIf).Text.Contains('No manual goes with it: the one in the app is of 1.2.2'))
}
finally { $env:PATH = $oldPath; Remove-Item -LiteralPath $scratch -Recurse -Force -ErrorAction SilentlyContinue }
Write-Host "release command: $script:pass passed, $script:fail failed"
exit $(if ($script:fail) { 1 } else { 0 })
