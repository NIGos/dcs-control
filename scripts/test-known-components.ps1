#Requires -Version 7
# Tests the step that records this release's files in KnownComponents.txt (scripts/known-components.ps1), what the
# preflight says about it beforehand, and the facts of a checkout the release scripts share (scripts/source-commit.ps1):
# the real scripts on a small git checkout in TEMP, with stand-ins for the two build scripts. Nothing is compiled.
#   pwsh -NoProfile -File scripts\test-known-components.ps1
$ErrorActionPreference = 'Stop'
$scratch = Join-Path ([IO.Path]::GetTempPath()) ("dcsc-known-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$ws = Join-Path $scratch 'checkout'
$script:fail = 0; $script:pass = 0
function Check([string]$Name, [bool]$Ok, [string]$Detail) { if ($Ok) { $script:pass++ } else { $script:fail++; Write-Host "FAIL $Name$(if ($Detail) { ": $Detail" })" } }
function Write-File([string]$Relative, [string]$Text) { $path = Join-Path $ws $Relative; New-Item -ItemType Directory -Path (Split-Path -Parent $path) -Force | Out-Null; [IO.File]::WriteAllText($path, $Text) }
function Get-Text256([string]$Text) { [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes($Text))).ToLowerInvariant() }
function Save-Commit { & git -C $ws add -A; & git -C $ws -c user.name=test -c user.email=test@localhost commit -q --allow-empty -m x }
try {
    New-Item -ItemType Directory -Path $ws -Force | Out-Null
    & git init -q $ws; & git -C $ws config core.autocrlf false
    foreach ($name in 'known-components.ps1', 'release-gates.ps1', 'native-builds.ps1', 'build-stamp.ps1', 'source-commit.ps1', 'version.ps1', 'release-skip-allow.txt') { Write-File "scripts/$name" ([IO.File]::ReadAllText((Join-Path $PSScriptRoot $name))) }
    Write-File 'scripts/msvc.cmd' "@exit /b 0`r`n"
    Write-File 'Directory.Build.props' '<Project><PropertyGroup><VersionPrefix>9.9.9</VersionPrefix><VersionSuffix>preview</VersionSuffix></PropertyGroup></Project>'
    Write-File '.gitignore' "artifacts/`n.cache/`n"
    # The build scripts: they write what told/ says, fail when it says so, and note how they were called.
    $told = Join-Path $scratch 'told'; New-Item -ItemType Directory -Path $told | Out-Null
    foreach ($build in @{ Script = 'build-dcsqvcull'; Files = 'artifacts/native/dcsqvcull/DcsQvCull.dll', 'artifacts/native/dcsqvcull/DcsQvCullPayload.dll' }, @{ Script = 'build-dcs-cpu-opt'; Files = @('artifacts/native/dcs-cpu-opt/x86_64-pc-windows-msvc/release/dcs_cpu_opt.dll') }) {
        Write-File "scripts/$($build.Script).ps1" @"
param([switch]`$BuildOnly, [switch]`$FunctionalOnly, [string]`$RunId)
[IO.File]::WriteAllText('$told/$($build.Script).txt', "BuildOnly=`$BuildOnly")
if (Test-Path -LiteralPath '$told/$($build.Script).fail') { throw 'it does not compile.' }
foreach (`$file in '$($build.Files -join "', '")') { `$path = Join-Path '$ws' `$file; New-Item -ItemType Directory -Path (Split-Path -Parent `$path) -Force | Out-Null; [IO.File]::WriteAllText(`$path, (Split-Path -Leaf `$file) + [IO.File]::ReadAllText('$told/engine.txt')) }
"@
    }
    [IO.File]::WriteAllText("$told/engine.txt", ' 1')
    foreach ($name in 'sadie2_ku100.dcshrtf', 'SADIE_II_LICENSE.txt', 'NOTICE') { Write-File "native/binaural/data/$name" $name }
    Write-File 'native/dcsqvcull/lua/DcsQvCull.lua' 'lua'
    $cheeky = 'artifacts/native/cheeky/bin/Release'
    Write-File "$cheeky/standalone-loader/dxgi.dll" 'our loader'; Write-File "$cheeky/CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll" 'our host'; Write-File "$cheeky/CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll" 'our runtime'
    Write-File "$cheeky/stereo/CheekyFoveatedDLSSRuntime.dll" 'stereo runtime'; Write-File "$cheeky/CheekyOpenXRLayer.dll" 'layer'
    # The pinned archive has a loader of its own, which no package carries.
    Add-Type -AssemblyName System.IO.Compression
    . (Join-Path $ws 'scripts/release-gates.ps1')
    New-Item -ItemType Directory -Path (Split-Path -Parent (Join-Path $ws $CheekyArchive.Path)) -Force | Out-Null
    $zip = [IO.Compression.ZipFile]::Open((Join-Path $ws $CheekyArchive.Path), 'Create')
    try { foreach ($one in @{ Name = 'dxgi.dll'; Text = 'their loader' }, @{ Name = $CheekyArchive.Host; Text = 'their host' }) { $writer = [IO.StreamWriter]::new($zip.CreateEntry($one.Name).Open()); $writer.Write($one.Text); $writer.Dispose() } } finally { $zip.Dispose() }
    . (Join-Path $ws 'scripts/build-stamp.ps1')
    function Get-BuildStampDrift { }  # no checkout here
    Start-BuildStamp 'cheeky'; Save-BuildStamp 'cheeky' 3>$null 6>$null
    $list = 'src/DcsVr.Core/KnownComponents.txt'
    Write-File $list "# files`n$('1' * 64) dcsqvcull/DcsQvCull.dll (9.9.8)`n"
    Save-Commit
    $lines = { @(Get-Content -LiteralPath (Join-Path $ws $list)) }
    $step = { param([string[]]$Arguments) $script:output = @(& pwsh -NoProfile -File (Join-Path $ws 'scripts/known-components.ps1') @Arguments 2>&1 | ForEach-Object { "$_" }) -join "`n"; $LASTEXITCODE }

    # ---- The step ---------------------------------------------------------------------------------------------------------
    $code = & $step; $now = & $lines
    Check 'new files: exit 3, one line for each' ($code -eq 3 -and $now.Count -eq 2 + 9) "$code, $($now.Count) lines`n$output"
    Check 'a line has the hash, the component and the version' ($now -contains "$(Get-Text256 'our loader') cheeky/dxgi.dll (9.9.9-preview)") ($now -join "`n")
    Check 'the loader both routes share has one line' (@($now | Where-Object { $_ -match '/dxgi\.dll' }).Count -eq 1)
    Check 'the pinned archive gives its Host, not its loader' ($now -contains "$(Get-Text256 'their host') cheeky/$($CheekyArchive.Host) (9.9.9-preview)" -and "$now" -notmatch (Get-Text256 'their loader'))
    Check 'both builds only compile' ((Get-Content -LiteralPath "$told/build-dcsqvcull.txt") -eq 'BuildOnly=True' -and (Get-Content -LiteralPath "$told/build-dcs-cpu-opt.txt") -eq 'BuildOnly=True')
    $code = & $step
    Check 'again before the commit: still exit 3, no line twice' ($code -eq 3 -and (& $lines).Count -eq $now.Count) "$code $output"
    Check 'a build that accepts a changed tree goes on' ((& $step @('-AllowDirty')) -eq 0) $output
    Save-Commit
    Check 'committed: exit 0, nothing written' ((& $step) -eq 0 -and (& $lines).Count -eq $now.Count -and -not @(& git -C $ws status --porcelain).Count) $output
    [IO.File]::WriteAllText("$told/engine.txt", ' 2'); Write-File 'docs/new.md' 'not committed'
    $code = & $step; $last = (& $lines)[-1]
    Check 'a changed tree: its lines are labelled as a developer build' ($code -eq 3 -and $last -match '\(dev [0-9a-f]{8}-dirty\)$') $last
    & git -C $ws checkout -q -- $list; Remove-Item -LiteralPath (Join-Path $ws 'docs/new.md')
    Check 'unless the caller gives the label' ((& $step @('-Label', '9.9.9')) -eq 3 -and (& $lines)[-1].EndsWith('(9.9.9)')) (& $lines)[-1]
    & git -C $ws checkout -q -- $list

    # What it needs is asked before a line is written.
    $clean = { -not @(& git -C $ws status --porcelain).Count }
    [IO.File]::WriteAllText("$told/build-dcsqvcull.fail", ''); [IO.File]::WriteAllText("$told/build-dcs-cpu-opt.fail", '')
    Check 'neither compiles: exit 1, both named, nothing written' ((& $step) -eq 1 -and $output.Contains('dcsqvcull-compile: it does not compile.') -and $output.Contains('dcs-cpu-opt-compile: it does not compile.') -and (& $clean)) $output
    Remove-Item -Path "$told/*.fail"
    Move-Item -LiteralPath (Join-Path $ws $CheekyArchive.Path) -Destination "$scratch/archive.zip"
    Check 'no pinned archive: exit 1' ((& $step) -eq 1 -and $output.Contains("Not built or fetched here: cheeky/$($CheekyArchive.Host)") -and (& $clean)) $output
    Move-Item -LiteralPath "$scratch/archive.zip" -Destination (Join-Path $ws $CheekyArchive.Path)
    Remove-Item -LiteralPath (Join-Path $ws 'native/binaural/data/NOTICE')
    Check 'no HRTF set: exit 1' ((& $step) -eq 1 -and $output.Contains('native/binaural/data lacks NOTICE')) $output
    & git -C $ws checkout -q -- native
    Write-File "$cheeky/standalone-loader/dxgi.dll" 'another loader'
    Check 'a Cheeky file its stamp does not vouch for: exit 1' ((& $step) -eq 1 -and $output.Contains('build stamp') -and (& $clean)) $output
    Write-File "$cheeky/standalone-loader/dxgi.dll" 'our loader'

    # ---- What the preflight says beforehand ----------------------------------------------------------------------------------
    # The rest of its table is not judged here: the checkout has little more than these files.
    $preflight = { @(& pwsh -NoProfile -File (Join-Path $PSScriptRoot 'release-preflight.ps1') -Checkout $ws -Stage Build -Offline -Developer 2>&1 | ForEach-Object { "$_" -replace '\e\[[0-9;]*m', '' } | Where-Object { $_ -match '^\w+\s+known\s' }) -join "`n" }
    [IO.File]::WriteAllText("$told/engine.txt", ' 1'); [void](& $step)
    $says = & $preflight
    Check 'preflight: every file is listed; the archive''s own loader is not asked for' ($says -match '^PASS\s+known\s+all 10 recorded components') $says
    [IO.File]::WriteAllText("$told/engine.txt", ' 3'); [void](& $step @('-AllowDirty')); & git -C $ws checkout -q -- $list
    $says = & $preflight
    Check 'preflight: it names the lines the step will write' ($says -match '^WARN\s+known\s+KnownComponents\.txt will gain 3 line\(s\): dcsqvcull/DcsQvCull\.dll, dcsqvcull/DcsQvCullPayload\.dll, dcsqvcull/dcs_cpu_opt\.dll\.' -and $says.Contains('scripts/known-components.ps1')) $says
    Write-File "$cheeky/standalone-loader/dxgi.dll" 'a new loader'
    Check 'preflight: a loader both routes share is one new line' ((& $preflight) -match 'will gain 4 line\(s\): cheeky/dxgi\.dll, dcsqvcull/') (& $preflight)
    Remove-Item -LiteralPath (Join-Path $ws "$cheeky/standalone-loader/dxgi.dll")
    Check 'preflight: a file that is not built is named' ((& $preflight) -match 'cannot tell for \d of 10 recorded component\(s\) \(cheeky/dxgi\.dll not built here') (& $preflight)

    # ---- The facts of a checkout --------------------------------------------------------------------------------------------
    . (Join-Path $PSScriptRoot 'source-commit.ps1')
    . (Join-Path $PSScriptRoot 'release-version.ps1')
    $head = "$(& git -C $ws rev-parse HEAD)".Trim(); $seen = Read-SourceCommit $ws
    Check 'a clean tree: its commit' ($seen.Head -eq $head -and $seen.Commit -eq $head -and -not $seen.Changes.Count -and (Get-DeveloperLabel $seen) -eq "dev $($head.Substring(0, 8))")
    Write-File 'untracked.txt' 'x'; $seen = Read-SourceCommit $ws
    Check 'an untracked file: -dirty' ($seen.Commit -eq "$head-dirty" -and $seen.Changes.Count -eq 1 -and (Get-DeveloperLabel $seen) -eq "dev $($head.Substring(0, 8))-dirty")
    Remove-Item -LiteralPath (Join-Path $ws 'untracked.txt')
    $seen = Read-SourceCommit $scratch
    Check 'no git checkout: no commit' (-not $seen.Head -and $null -eq $seen.Commit -and (Get-DeveloperLabel $seen) -eq 'dev')
    $origin = Join-Path $scratch 'origin.git'; & git clone -q --bare $ws $origin; & git -C $ws remote add origin $origin
    Check 'no such tag on origin' ((Get-OriginTagCommit $ws 'v9.9.9') -eq '')
    & git -C $ws tag v9.9.9; & git -C $ws -c user.name=test -c user.email=test@localhost tag -a v9.9.8 -m x; & git -C $ws push -q origin v9.9.9 v9.9.8
    Check 'a plain tag and an annotated one: the commit' ((Get-OriginTagCommit $ws 'v9.9.9') -eq $head -and (Get-OriginTagCommit $ws 'v9.9.8') -eq $head)
    & git -C $ws remote set-url origin (Join-Path $scratch 'nowhere')
    $threw = try { [void](Get-OriginTagCommit $ws 'v9.9.9'); $false } catch { $_.Exception.Message.Contains('could not be read') }
    Check 'origin that cannot be read is an error, not "no tag"' $threw
    Check 'not older: the same or a newer version, not this tag, not a name that is no version' ((@(Select-NotOlder '1.2.0-preview' 'v1.2.0-preview' @('v1.1.0', 'v1.2.0-preview', ' v1.2.0-preview.2 ', 'v1.2.0', 'nightly', '', 'v1.10.0')) -join ' ') -eq 'v1.2.0-preview.2 v1.2.0 v1.10.0')
    Check 'not older: nothing published' (-not @(Select-NotOlder '1.2.0' 'v1.2.0' @()).Count)
} finally { Remove-Item -LiteralPath $scratch -Recurse -Force -ErrorAction SilentlyContinue }
Write-Host "test-known-components: $($script:pass) passed, $($script:fail) failed"
exit $(if ($script:fail) { 1 } else { 0 })
