#Requires -Version 7
# The release preflight: every fact a release needs that can be checked in seconds, before the long steps. It reads
# only (no build, GitHub by read-only gh / git ls-remote calls; before a signed build it also runs the script tests once
# per commit, scripts/test-scripts.ps1, which waits for the quiet lane), runs every check instead of stopping
# at the first failure, prints one line per check (PASS / WARN / FAIL, with what to do) and exits 1 when any FAIL
# exists, 0 otherwise.
#   pwsh -NoProfile -File scripts\release-preflight.ps1                 # everything, before a release
#   pwsh -NoProfile -File scripts\release-preflight.ps1 -Stage Test     # right before test-release.ps1 -Publish
# -Stage Build|Test|Upload|All: the checks of one phase (build-release.ps1 -Sign, test-release.ps1 -Publish,
#   upload-release.ps1), or all that can be made before anything is built (All, the default). -Stage Test and
#   -Stage Upload also ask for the files the earlier phases leave (the signed package, the sources ZIP, the test record).
# -Offline: no GitHub and no origin (gh, git ls-remote); the tags of this checkout stand in.
# -Tag: the release tag (default v<version>).
# -FixtureRoot: one more folder to look for the upgrade fixtures in (scripts/release-fixtures.ps1 has the list).
# -Developer: the build is not for publishing (build-release.ps1 without -Sign calls it so): what only a release to
#   publish needs (clean tree, signing key, docs of this version, quiet PC) warns instead of failing.
# -LocalOnly / -AllowDirty: as build-release.ps1's.
# -Checkout: another checkout to check (default: the one this script is in), for example the worktree that will sign.
# -AcceptOfxrRetries "<why>": as build-release.ps1's (OFXR pacing retries in its stamp warn instead of failing).
# -AcceptDcsSkips "<why>": as build-release.ps1's (the tests the OFXR and Quad Views stamps name as not run).
# -AcceptOpenBlockers "Q48, Q49": as upload-release.ps1's (those open Retest queue blockers warn instead of failing).
# build-release.ps1 runs the Build stage itself as its first step; the others are run by hand (docs/DEVELOPING.md,
# "Releases").
param(
    [ValidateSet('Build', 'Test', 'Upload', 'All')][string]$Stage = 'All',
    [string]$Tag, [switch]$Offline, [string]$FixtureRoot, [switch]$Developer, [switch]$LocalOnly, [switch]$AllowDirty, [string]$Checkout,
    [string]$AcceptOfxrRetries, [string]$AcceptDcsSkips, [string]$AcceptOpenBlockers,
    [string]$KeyFile = (Join-Path $env:USERPROFILE '.dcs-control-signing\release-signing-key.pem')  # as scripts/sign-release.ps1
)
$ErrorActionPreference = 'Stop'
$started = [Diagnostics.Stopwatch]::StartNew()
$root = if ($Checkout) { (Resolve-Path -LiteralPath $Checkout).Path } else { Split-Path -Parent $PSScriptRoot }
$checkoutScripts = Join-Path $root 'scripts'  # that checkout's own version, build stamps and quiet lane
$forBuild = $Stage -in 'Build', 'All'; $forTest = $Stage -in 'Test', 'All'; $forUpload = $Stage -in 'Upload', 'All'
$results = [Collections.Generic.List[object]]::new()
$script:checkId = ''
function Add-Result([string]$State, [string]$Message) { $results.Add([pscustomobject]@{ State = $State; Id = $script:checkId; Message = $Message }) }
function Pass([string]$Message) { Add-Result 'PASS' $Message }
function Warn([string]$Message) { Add-Result 'WARN' $Message }
function Fail([string]$Message) { Add-Result 'FAIL' $Message }
# What only a release to publish needs: a failure there, a warning in a developer build.
function FailRelease([string]$Message) { if ($Developer) { Add-Result 'WARN' $Message } else { Add-Result 'FAIL' $Message } }
# One check: its body calls Pass / Warn / Fail (any number of times); an error inside it is that check's failure.
function Check([string]$Id, [scriptblock]$Body) {
    $script:checkId = $Id
    try { & $Body } catch { Add-Result 'FAIL' "the check itself failed: $($_.Exception.Message)" }
}
function Read-Text([string]$Relative) { [IO.File]::ReadAllText((Join-Path $root $Relative)) }
function Get-Sha256([string]$Path) { (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }
function Test-Tool([string]$Name) { [bool](Get-Command $Name -CommandType Application -ErrorAction SilentlyContinue) }

. (Join-Path $PSScriptRoot 'release-version.ps1')   # ConvertTo-ReleaseVersion, Compare-ReleaseVersion
. (Join-Path $PSScriptRoot 'release-fixtures.ps1')  # $LatestPublishedRelease, Find-*Fixture

# ---- Version: Directory.Build.props is the source; these files carry it by hand -------------------------------------
$version = $null; $prefix = $null; $suffix = $null
Check 'version' {
    $script:version = & (Join-Path $checkoutScripts 'version.ps1')
    if (-not (ConvertTo-ReleaseVersion $version)) { Fail "Directory.Build.props says $version, which DCS Control's updater does not read (major.minor.patch, then -suffix)."; return }
    $script:prefix, $script:suffix = $version -split '-', 2
    Pass "the product is $version (Directory.Build.props)"
}
if (-not $prefix) { $prefix = "$version" -replace '-.*$', '' }
if (-not $Tag) { $Tag = "v$version" }
Check 'cargo' {
    $crate = if ((Read-Text 'native/dcs-cpu-opt/Cargo.toml') -match '(?ms)^\[package\][^\[]*?^version\s*=\s*"([^"]+)"') { $Matches[1] } else { 'none' }
    $lock = if ((Read-Text 'native/dcs-cpu-opt/Cargo.lock') -match '(?m)^name = "dcs-cpu-opt"\r?\nversion = "([^"]+)"') { $Matches[1] } else { 'none' }
    if ($crate -eq $prefix -and $lock -eq $prefix) { Pass "native/dcs-cpu-opt Cargo.toml and Cargo.lock say $prefix" }
    else { Fail "native/dcs-cpu-opt says $crate (Cargo.toml) / $lock (Cargo.lock), the product $prefix`: set both to $prefix" }
}
Check 'notes' {
    $heading = @((Read-Text 'docs/RELEASE_NOTES.md') -split "`n" | Where-Object { $_ -match '^#\s' } | Select-Object -First 1)[0]
    $expected = '# ' + ($version -replace '-', ' ')
    if ("$heading".Trim() -replace '\s+', ' ' -ceq $expected) { Pass "docs/RELEASE_NOTES.md starts with '$expected'" }
    else { FailRelease "docs/RELEASE_NOTES.md starts with '$("$heading".Trim())', not '$expected'" }
}
Check 'docs' {
    $guide = Read-Text 'docs/USER_GUIDE.md'; $readme = Read-Text 'README.md'; $bad = 0
    $line = [regex]::Match($guide, '\*\*Version ([0-9][^ ]*)')
    if (-not $line.Success -or $line.Groups[1].Value -ne $version) { $bad++; FailRelease "docs/USER_GUIDE.md says Version $($line.Groups[1].Value), the product is $version (its version line near the top)" }
    $newest = [regex]::Match($readme, '\*\*New in ([0-9.]+):\*\*')
    if (-not $newest.Success -or $newest.Groups[1].Value -ne $prefix) { $bad++; FailRelease "README.md's first 'New in' is $($newest.Groups[1].Value), the product is $prefix`: add a **New in $prefix`:** paragraph above it" }
    foreach ($file in @(@{ Name = 'docs/USER_GUIDE.md'; Text = $guide }, @{ Name = 'README.md'; Text = $readme })) {
        $downloads = @([regex]::Matches($file.Text, '`DcsControl-([0-9][^`]*?)-(Setup\.exe|win-x64\.zip)`') | ForEach-Object { $_.Groups[1].Value } | Where-Object { $_ -notmatch '<' })
        if ($downloads.Count -lt 2 -or @($downloads | Where-Object { $_ -ne $version }).Count) {
            $bad++; FailRelease "$($file.Name) names the downloads of $(($downloads | Select-Object -Unique) -join ', '), the product is $version (DcsControl-$version-Setup.exe and -win-x64.zip)"
        }
    }
    $anchor = 'new-in-' + ($prefix -replace '\.', '')
    if ($guide -notmatch "(?m)^## New in $([regex]::Escape($prefix))\s*$" -or -not $guide.Contains("(#$anchor)")) {
        $bad++; FailRelease "docs/USER_GUIDE.md lacks a '## New in $prefix' section or its link (#$anchor) in the contents"
    }
    $manuals = @([regex]::Matches($guide + $readme, 'releases/download/v[^/]+/DcsControl-[0-9.]+-User-Manual\.pdf') | ForEach-Object { $_.Value } | Select-Object -Unique)
    if ($manuals.Count -ne 1) { $bad++; FailRelease "the User Guide and the README link $($manuals.Count) different User Manual PDFs: $($manuals -join ', ')" }
    if (-not $bad) { Pass "User Guide and README name $version (version line, New in $prefix, downloads, one manual link)" }
}

# The tracking docs (2026-12-13, COVERAGE gap 3): tools/check_levers_doc.py exits 1 on a hard failure (a lever key
# missing from LEVERS.md, an open row without a Retest queue entry, a stale patch range, ...). Its warnings stay
# warnings here; its FAIL lines are printed.
Check 'leversdoc' {
    $checker = Join-Path $root 'tools/check_levers_doc.py'
    if (-not (Test-Path -LiteralPath $checker)) { FailRelease 'tools/check_levers_doc.py is missing'; return }
    if (-not (Test-Tool 'py')) { FailRelease 'the Python launcher (py) is missing: tools/check_levers_doc.py cannot run'; return }
    $output = @(& py -3 -I $checker --root $root 2>&1 | ForEach-Object { "$_" })
    $code = $LASTEXITCODE
    $fails = @($output | Where-Object { $_ -match '^\s*FAIL\b' } | ForEach-Object { $_.Trim() })
    if ($code -eq 0) { Pass "tools/check_levers_doc.py passed$(if (@($output | Where-Object { $_ -match '\bWARN\b' }).Count) { ' (with warnings: run it to read them)' })" }
    else { FailRelease "tools/check_levers_doc.py failed (exit $code)$(if ($fails.Count) { ": $(($fails | Select-Object -First 4) -join ' | ')$(if ($fails.Count -gt 4) { " | ... ($($fails.Count) FAIL lines)" })" }): fix the docs, run py -3 -I tools/check_levers_doc.py" }
}
# Every check that needs no build, over the whole tree (scripts/check.ps1). The commit hook sees only staged files, and a
# fast-forward, a cherry-pick or a clone without the hook nothing. What the ratchet says is about the code, not about the
# package: it warns.
Check 'checks' {
    $output = @(& pwsh -NoProfile -File (Join-Path $checkoutScripts 'check.ps1') 2>&1 | ForEach-Object { "$_" })
    $code = $LASTEXITCODE
    $failed = @($output | Where-Object { $_ -match '^FAILED (.+) \([\d.,]+ s\)$' } | ForEach-Object { $_ -replace '^FAILED (.+) \([\d.,]+ s\)$', '$1' })
    $say = "scripts/check.ps1 failed$(if ($failed.Count) { " ($($failed -join ', '))" }): run pwsh -NoProfile -File scripts\check.ps1, it says how to go on"
    if ($code -eq 0) { Pass 'scripts/check.ps1 passed (personal data, syntax, links, ini keys, contracts, ratchet)' }
    elseif ("$failed" -eq 'ratchet') { Warn $say }
    else { FailRelease $say }
}
# The script and tool tests no build runs (release gates, flight matrix, flight readers, the rig): a release reads its
# verdicts through them. They run once per commit (scripts/test-scripts.ps1 -Cached), a few minutes.
if ($forBuild -and -not $Developer) {
    Check 'scripttests' {
        $output = @(& pwsh -NoProfile -File (Join-Path $checkoutScripts 'test-scripts.ps1') -Cached 2>&1 | ForEach-Object { "$_" })
        if ($LASTEXITCODE -eq 0) { Pass "$($output | Select-Object -Last 1)" }
        else { Fail "script tests failed ($($output | Select-Object -Last 1)): run pwsh -NoProfile -File scripts\test-scripts.ps1" }
    }
}
# The Retest queue (docs/MEASUREMENTS.md): rows with "Blocks release" yes that are not closed. upload-release.ps1 refuses
# them unless -AcceptOpenBlockers names them; here they fail the Upload stage and warn in the others (a candidate is
# built before its flights close them).
Check 'queue' {
    . (Join-Path $checkoutScripts 'release-gates.ps1')
    $open = @(Get-OpenReleaseBlockers (Join-Path $root 'docs/MEASUREMENTS.md'))
    $accepted = @(ConvertTo-QueueIds $AcceptOpenBlockers)
    $refused = @($open | Where-Object { $accepted -notcontains $_.Id })
    $list = { param($rows) ($rows | ForEach-Object { "$($_.Id) ($($_.State))" }) -join '; ' }
    if (-not $open.Count) { Pass 'the Retest queue has no open release blocker' }
    elseif (-not $refused.Count) { Warn "open release blockers accepted by -AcceptOpenBlockers: $(& $list $open)" }
    elseif ($Stage -eq 'Upload') { FailRelease "the Retest queue has open release blockers: $(& $list $refused). Close them (docs/MEASUREMENTS.md) or upload with -AcceptOpenBlockers `"$(($refused | ForEach-Object Id) -join ', ')`"" }
    else { Warn "the Retest queue has open release blockers (the upload refuses them): $(& $list $refused)" }
}

# ---- Tree and signing key ---------------------------------------------------------------------------------------------
$head = ''
Check 'tree' {
    $script:head = "$(& git -C $root rev-parse HEAD 2>$null)".Trim()
    if ($head -notmatch '^[0-9a-f]{40,64}$') { FailRelease 'this folder is not a git checkout: a release to publish is built from a commit'; return }
    $changes = @(& git -C $root status --porcelain)
    if ($LASTEXITCODE -ne 0) { Fail 'git status failed'; return }
    if (-not $changes.Count) { Pass "clean tree at $($head.Substring(0, 8))" }
    elseif ($AllowDirty) { Warn "$($changes.Count) uncommitted or untracked path(s), accepted by -AllowDirty (the manifest will say -dirty)" }
    else { FailRelease "$($changes.Count) uncommitted or untracked path(s) ($(($changes | Select-Object -First 3 | ForEach-Object { $_.Trim() }) -join '; ')$(if ($changes.Count -gt 3) { '; ...' })): commit them or move them out" }
}
if ($forBuild) {
    Check 'key' {
        if ($Developer -or $LocalOnly) { Pass 'signing key not needed (a developer or local-only build is not signed)'; return }
        if (-not (Test-Path -LiteralPath $KeyFile)) { Fail "the release signing key is not on this PC ($KeyFile): a -Sign build would stop at its last step"; return }
        # As scripts/sign-release.ps1: P-256, and a signature the public key embedded in the app accepts.
        $publicPem = [regex]::Match((Read-Text 'src/DcsVr.Core/Updates.cs'), '-----BEGIN PUBLIC KEY-----[\s\S]+?-----END PUBLIC KEY-----').Value -replace '(?m)^[ \t]+', ''
        $key = [Security.Cryptography.ECDsa]::Create(); $verifier = [Security.Cryptography.ECDsa]::Create()
        try {
            $key.ImportFromPem([IO.File]::ReadAllText($KeyFile)); $verifier.ImportFromPem($publicPem)
            $probe = [Text.Encoding]::ASCII.GetBytes('release-preflight')
            $sha256 = [Security.Cryptography.HashAlgorithmName]::SHA256; $p1363 = [Security.Cryptography.DSASignatureFormat]::IeeeP1363FixedFieldConcatenation
            if ($key.KeySize -ne 256) { Fail 'the release key is not an ECDSA P-256 key' }
            elseif (-not $verifier.VerifyData($probe, $key.SignData($probe, $sha256, $p1363), $sha256, $p1363)) { Fail 'the signing key does not belong to the public key embedded in DCS Control (src/DcsVr.Core/Updates.cs)' }
            else { Pass 'signing key present, P-256, matches the public key in the app' }
        } finally { $key.Dispose(); $verifier.Dispose() }
    }
}

# ---- What the build copies or runs: missing in a fresh worktree -------------------------------------------------------
if ($forBuild) {
    Check 'tools' {
        $missing = @()
        if (-not (Test-Path -LiteralPath (Join-Path $root '.tools/dotnet/dotnet.exe'))) { $missing += '.tools/dotnet/dotnet.exe (scripts/bootstrap-sdk.ps1 or seed-toolchain.ps1)' }
        if (-not (Test-Path -LiteralPath (Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'))) { $missing += 'vswhere.exe (Visual Studio Build Tools, C++ x64)' }
        if (-not (Test-Tool 'cargo')) { $missing += 'cargo (Rust, target x86_64-pc-windows-msvc)' }
        if ($missing) { Fail "missing build tools: $($missing -join ', ')" } else { Pass '.NET SDK, vswhere and cargo found' }
        if (-not (Test-Tool 'py')) { FailRelease 'the Python launcher (py) is missing: the sources ZIP (scripts/package-sources.py) needs it' }
    }
    Check 'hrtf' {
        $missing = @('sadie2_ku100.dcshrtf', 'SADIE_II_LICENSE.txt', 'NOTICE') | Where-Object { -not (Test-Path -LiteralPath (Join-Path $root "native/binaural/data/$_")) }
        if (-not $missing) { Pass 'generic HRTF set and its licence present' }
        elseif ($LocalOnly) { Warn "native/binaural/data lacks $($missing -join ', '): this local package has no 3D audio set" }
        else { Fail "native/binaural/data lacks $($missing -join ', '): run scripts/fetch-hrtf.ps1" }
    }
    Check 'stamps' {
        . (Join-Path $checkoutScripts 'build-stamp.ps1')
        $stale = 0
        foreach ($name in 'quadviews', 'ofxr', 'cheeky') {
            try { Assert-BuildStampCurrent $name -AllowLocalOnly:$LocalOnly 3>$null } catch { $stale++; Fail $_.Exception.Message; continue }
            # The DLL's SHA-256 in the stamp (2026-12-13): a stamp without it is "rebuild needed" for a release to publish.
            $recorded = Get-BuildStamp $name
            $unvouched = @($BuildStampOutputs[$name] | Where-Object { -not $recorded.Outputs.Contains($_) })
            if ($unvouched.Count) { $stale++; FailRelease "the $name build stamp has no SHA-256 of $($unvouched -join ', '): rebuild needed ($($BuildStampScripts[$name]))" }
            if ($name -eq 'ofxr' -and $recorded.Retries -ne 'none') {
                $retries = if ($recorded.Retries) { $recorded.Retries } else { 'not recorded (stamp written before retries were)' }
                if ($AcceptOfxrRetries) { Warn "OFXR pacing retries in the stamp ($retries), accepted by -AcceptOfxrRetries '$AcceptOfxrRetries' (recorded in the build record)" }
                else { $stale++; FailRelease "the OFXR build stamp records pacing retries: $retries. Rebuild with DCSC_FORCE_TESTS=1 on a quiet PC, or build with -AcceptOfxrRetries `"<why>`"" }
            }
        }
        . (Join-Path $checkoutScripts 'release-gates.ps1')
        $skips = Get-StampSkipProblems ([ordered]@{ ofxr = (Get-BuildStamp 'ofxr').Skipped; quadviews = (Get-BuildStamp 'quadviews').Skipped })
        $notRun = @($skips.Problems) + @($skips.Missing | ForEach-Object { "not recorded: $_" })
        if ($notRun.Count -and $AcceptDcsSkips) { Warn "tests that did not run, accepted by -AcceptDcsSkips '$AcceptDcsSkips': $($notRun -join '; ')" }
        elseif ($notRun.Count) { $stale++; FailRelease "tests that did not run for a prebuilt component: $($notRun -join '; '). Run its build script where they can run, list them in scripts/release-skip-allow.txt, or build with -AcceptDcsSkips `"<why>`"" }
        # The sources ZIP needs the OFXR fork to carry exactly the patches checked out here (scripts/assert-components-current.ps1).
        $fork = Join-Path $root 'external/ofxr-djules75'
        $marker = try { Get-OfxrPatchMarkerPath $fork 2>$null } catch { $null }
        $recorded = if ($marker -and (Test-Path -LiteralPath $marker)) { (Get-Content -LiteralPath $marker -Raw).Trim() } else { $null }
        if ($recorded -ne (Get-OfxrPatchSetHash)) { $stale++; FailRelease 'external/ofxr-djules75 does not carry the patches checked out here: run scripts/build-ofxr-djules75.ps1' }
        if (-not $stale) { Pass 'Quad Views, OFXR and Cheeky were built from the sources and patches here; their stamps name the DLLs there now; OFXR pacing retries: none, or accepted above' }
    }
    Check 'pins' {
        # The loader is no longer the archive's dxgi.dll but the one built here (GitHub #80), pinned by the Cheeky build
        # stamp (the 'stamps' check): only the archive the host and runtime come from is pinned here.
        $archive = Join-Path $root '.cache/packages/CheekyFoveatedDLSS-0.5.4-Standalone-release.zip'
        $bad = 0
        if (-not (Test-Path -LiteralPath $archive)) { $bad++; Fail '.cache/packages lacks the pinned Cheeky archive (scripts/fetch-integrations.ps1)' }
        elseif ((Get-Sha256 $archive) -ne 'd119a8edaacf0924fa748f6b7a2d13486baa39313e965a3eed6e385234f5116c') { $bad++; Fail 'the Cheeky archive in .cache/packages is not the pinned one (digest mismatch)' }
        $pureHdf = ([xml](Read-Text 'src/DcsVr.Core/DcsVr.Core.csproj')).SelectSingleNode("//PackageReference[@Include='PureHDF']").Version
        if ($pureHdf -ne '[2.2.0]') { $bad++; Fail "DcsVr.Core.csproj references PureHDF $pureHdf; the licence texts shipped are those of 2.2.0" }
        if (-not $bad) { Pass 'Cheeky archive and the PureHDF version are the pinned ones' }
    }
    Check 'inputs' {
        # Every file build-release.ps1 copies as it is (components built earlier, licence texts): a missing one stops the
        # build at its Copy-Item, most of them after the native builds.
        $webView2 = ([xml](Read-Text 'src/DcsVr.App/DcsVr.App.csproj')).SelectSingleNode("//PackageReference[@Include='Microsoft.Web.WebView2']").Version
        $inputs = @(
            'artifacts/native/cheeky/bin/Release/CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll', 'artifacts/native/cheeky/bin/Release/CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll',
            'artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll', 'artifacts/native/cheeky/bin/Release/standalone-loader/dxgi.dll',
            'artifacts/native/cheeky/bin/Release/stereo/CheekyFoveatedDLSSRuntime.dll',
            'artifacts/native/ofxr-djules75/XR_APILAYER_XRFrameBridge_diagnostic.dll',
            'external/quadviews/bin/x64/Release/XR_APILAYER_MBUCCHIA_quad_views_foveated.dll', 'external/quadviews/bin/x64/Release/openxr-api-layer.json', 'external/quadviews/bin/x64/Release/settings.cfg',
            'native/dcs-cpu-opt/THIRD_PARTY_NOTICES.txt', 'LICENSE', 'distribution-policy.json',
            ".cache/nuget/microsoft.web.webview2/$webView2/LICENSE.txt", ".cache/nuget/microsoft.web.webview2/$webView2/NOTICE.txt",
            'src/DcsVr.Core/ThirdParty/PureHDF/LICENSE.md', 'src/DcsVr.Core/ThirdParty/PureHDF/3rd-party-licenses.md', 'src/DcsVr.Core/ThirdParty/PureHDF/C-Blosc2-LICENSE.txt',
            'external/cheeky/LICENSE', '.cache/packages/ofxr/LICENSE', 'external/ofxr-djules75/LICENSE', 'external/ofxr-djules75/THIRD_PARTY.md',
            'external/quadviews/LICENSE', 'external/quadviews/THIRD_PARTY', 'external/quadviews/external/OpenXR-MixedReality/NOTICE',
            'external/quadviews/packages/Microsoft.Windows.ImplementationLibrary.1.0.220201.1/LICENSE', 'external/quadviews/packages/Microsoft.Windows.ImplementationLibrary.1.0.220201.1/ThirdPartyNotices.txt',
            '.cache/packages/cheeky/licenses', 'external/sboys/LICENCE.md')
        $missing = @($inputs | Where-Object { -not (Test-Path -LiteralPath (Join-Path $root $_)) })
        if (-not $missing.Count) { Pass "all $($inputs.Count) prebuilt components and licence files the package copies are here" }
        else { Fail "$($missing.Count) of $($inputs.Count) files the package copies are missing (components not built or not fetched in this checkout): $(($missing | Select-Object -First 4) -join ', ')$(if ($missing.Count -gt 4) { ', ...' })" }
    }
    Check 'disk' {
        $drive = [IO.DriveInfo]::new([IO.Path]::GetPathRoot($root)); $freeGb = [Math]::Round($drive.AvailableFreeSpace / 1GB, 1)
        if ($freeGb -lt 15) { Warn "$freeGb GB free on $($drive.Name): a build, its package and the test fixtures take several GB" } else { Pass "$freeGb GB free on $($drive.Name)" }
    }
}

# ---- The release times of the one-time profile updates (release-gates.ps1) --------------------------------------------------
Check 'migration-dates' {
    . (Join-Path $PSScriptRoot 'release-gates.ps1')
    # The clock counts only before the build: afterwards the commit is fixed.
    $wrong = @(Get-MigrationDateProblems $root $version -Building:$forBuild)
    foreach ($problem in $wrong) { FailRelease $problem }
    if (-not $wrong.Count) { Pass 'the profile updates carry the right release times (ProfileMigrations.cs)' }
}

# ---- Upgrade fixtures of the release test ------------------------------------------------------------------------------
if ($forTest) {
    Check 'fixtures' {
        $roots = Get-ReleaseFixtureRoots $root $FixtureRoot; $bad = 0
        $oldest = Find-OldestUpgradeFixture $roots
        if (-not $oldest) { $bad++; Fail "the 0.3.0 upgrade fixture ($OldestUpgradeFixture) is missing. $(Get-ReleaseFixtureHelp $roots)" }
        $latest = Find-LatestPublishedFixture $roots; $published = $LatestPublishedRelease.Version
        if (-not $latest) { $bad++; Fail "the upgrade fixture of $published (published-$published) is missing. $(Get-ReleaseFixtureHelp $roots)" }
        elseif ($latest.Zip) {
            # The ZIP is hashed by the release test itself; here only its .sha256 is read (a 90 MB hash would cost seconds).
            $sidecar = if (Test-Path -LiteralPath "$($latest.Zip).sha256") { ((Get-Content -LiteralPath "$($latest.Zip).sha256" -Raw).Trim() -split '\s+')[0].ToLowerInvariant() } else { '' }
            if ($sidecar -ne $LatestPublishedRelease.ZipSha256) { $bad++; Fail "$($latest.Zip).sha256 says '$sidecar', the published $published ZIP is $($LatestPublishedRelease.ZipSha256): not the published asset, or its .sha256 is missing" }
        }
        if (-not $bad) { Pass "upgrade fixtures found: 0.3.0 in $(Split-Path -Parent $oldest), $published in $(if ($latest.Folder) { Split-Path -Parent (Split-Path -Parent $latest.Folder) } else { "$(Split-Path -Parent (Split-Path -Parent $latest.Zip)) (ZIP)" })" }
    }
    Check 'latest' {
        # The release test updates from the latest published release: the newest one older than this version.
        $published = $LatestPublishedRelease.Version
        $older = @(& git -C $root tag --list 'v*' | ForEach-Object { "$_".Trim() -replace '^v', '' } | Where-Object { (ConvertTo-ReleaseVersion $_) -and (Compare-ReleaseVersion $_ $version) -lt 0 })
        $newestTag = $null; foreach ($candidate in $older) { if (-not $newestTag -or (Compare-ReleaseVersion $candidate $newestTag) -gt 0) { $newestTag = $candidate } }
        if (-not $newestTag) { Warn "no tag older than $version in this checkout: cannot tell whether $published is the latest published release (scripts/release-fixtures.ps1)" }
        elseif ($newestTag -ne $published) { Fail "the release test updates from $published, but the newest tag older than $version is v$newestTag`: change the one line in scripts/release-fixtures.ps1 (version and ZIP digest)" }
        else { Pass "the release test updates from $published, the newest tag older than $version" }
    }
}

# ---- The PC ---------------------------------------------------------------------------------------------------------------
Check 'app' {
    $app = @(Get-Process -Name DcsControl, DcsVrControl -ErrorAction SilentlyContinue)
    if (-not $app.Count) { Pass 'DCS Control is not running' }
    elseif ($forTest) { Fail "DCS Control is running (PID $($app.Id -join ', ')): close it before test-release.ps1, the installer tests refuse to run beside it" }
    else { Warn "DCS Control is running (PID $($app.Id -join ', ')): close it before test-release.ps1" }
    $helper = @(Get-Process -Name DcsVr.Cli -ErrorAction SilentlyContinue)
    if ($helper.Count) { Warn "a DcsVr.Cli process is running (PID $($helper.Id -join ', ')): the CPU Boost helper of an installation, or a test still going" }
}
Check 'dcs' {
    $dcs = @(Get-Process -Name DCS -ErrorAction SilentlyContinue)
    if (-not $dcs.Count) { Pass 'DCS is not running' }
    else { FailRelease "DCS.exe is running (PID $($dcs.Id -join ', ')): no release build or test suite beside it (timing tests fail or are skipped)" }
}
if ($forBuild) {
    Check 'pilot' {
        . (Join-Path $checkoutScripts 'quiet-lock.ps1')
        $lane = Get-QuietLane; $bad = 0
        if (Test-Path -LiteralPath $lane.Busy) { $bad++; FailRelease "the pilot-busy flag is set ($($lane.Busy)): the timing tests would be skipped and a -Sign build refused after the native builds" }
        . (Join-Path $checkoutScripts 'test-cache.ps1')
        $subset = @(Get-TestSubsetVariables -Timing)
        if ($subset.Count) { $bad++; Fail "$($subset -join ', ') set in this shell: the native tests would run in part, or as benches. Remove it (Remove-Item env:<name>)" }
        if ($env:DCSC_SKIP_TIMING_TESTS -eq '1') { $bad++; Fail 'DCSC_SKIP_TIMING_TESTS=1 is set: a release runs every test' }
        if (Test-Path -LiteralPath $lane.Lock) { $bad++; Warn "the quiet lock is held ($("$(Get-Content -LiteralPath $lane.Lock -TotalCount 1 -ErrorAction SilentlyContinue)".Trim())): the build waits for it, up to DCSC_QUIET_WAIT_SEC (an hour by default)" }
        if ($env:DCSC_BUILD_JOBS -and $env:DCSC_BUILD_JOBS.Trim() -notmatch '^[1-9][0-9]*$') { $bad++; Fail "DCSC_BUILD_JOBS='$env:DCSC_BUILD_JOBS' is not a whole number of 1 or more" }
        if ($env:BINAURAL_RT_RETRIES -eq '0') { $bad++; Warn 'BINAURAL_RT_RETRIES=0: a busy moment during the 3D audio real-time test is not measured again' }
        foreach ($name in 'DCSC_QUIET_MODE', 'DCSC_LOCK_OWNER') { if ([Environment]::GetEnvironmentVariable($name)) { $bad++; Warn "$name is set in this shell ($([Environment]::GetEnvironmentVariable($name))): left over from another run?" } }
        if (-not $bad) { Pass 'no pilot-busy flag, quiet lock free, no test-skipping environment variable' }
    }
}

# ---- KnownComponents: will the signed build stop to record new lines? -------------------------------------------------
if ($forBuild) {
    Check 'known' {
        # The nine files build-release.ps1 records ($recordedComponents there: cheeky/, cheeky-focus/, dcsqvcull/), hashed
        # where they are now. The engine DLLs are rebuilt by the release: what is in artifacts/native tells the result
        # only when it was built from the sources as they are (compared by file time here, so "may be stale" is a guess).
        $known = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
        $knownText = Read-Text 'src/DcsVr.Core/KnownComponents.txt'
        foreach ($line in $knownText -split "`n") { $token = ($line -split ' ', 2)[0].Trim(); if ($token -match '^[0-9a-fA-F]{64}$') { [void]$known.Add($token) } }
        $new = @(); $unknown = @(); $stale = @(); $count = 0
        $sha = [Security.Cryptography.SHA256]::Create()
        $archive = Join-Path $root '.cache/packages/CheekyFoveatedDLSS-0.5.4-Standalone-release.zip'
        $entries = 'dxgi.dll', 'CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll'
        if (Test-Path -LiteralPath $archive) {
            Add-Type -AssemblyName System.IO.Compression.FileSystem
            $zip = [IO.Compression.ZipFile]::OpenRead($archive)
            try {
                foreach ($name in $entries) {
                    $entry = $zip.Entries | Where-Object { $_.FullName.Replace('\', '/') -eq $name } | Select-Object -First 1
                    if (-not $entry) { $unknown += "cheeky/$name"; continue }
                    $stream = $entry.Open(); try { $hash = [Convert]::ToHexString($sha.ComputeHash($stream)) } finally { $stream.Dispose() }
                    $count++; if (-not $known.Contains($hash)) { $new += "cheeky/$name" }
                }
            } finally { $zip.Dispose() }
        } else { $unknown += $entries | ForEach-Object { "cheeky/$_" } }
        # Sources newer than a built engine file: the release will build another one.
        $newestSource = { param([string[]]$Folders) (@($Folders | ForEach-Object { Join-Path $root $_ } | Where-Object { Test-Path -LiteralPath $_ } | ForEach-Object { Get-ChildItem -LiteralPath $_ -Recurse -File }) | Measure-Object -Property LastWriteTimeUtc -Maximum).Maximum }
        . (Join-Path $checkoutScripts 'release-gates.ps1')  # $RecordedComponentFiles
        $files = @($RecordedComponentFiles | ForEach-Object { @{ Name = $_.Name; Path = $_.Path; Sources = $(if ($_.Sources) { & $newestSource $_.Sources }) } })
        foreach ($file in $files) {
            $path = Join-Path $root $file.Path
            if (-not (Test-Path -LiteralPath $path)) { $unknown += $file.Name; continue }
            $count++
            if (-not $known.Contains((Get-Sha256 $path))) { $new += $file.Name }
            elseif ($file.Sources -and (Get-Item -LiteralPath $path).LastWriteTimeUtc -lt $file.Sources) { $stale += $file.Name }
        }
        # A version bump always gives a new dcs_cpu_opt.dll (the crate carries the version).
        $versionLine = $knownText -match "(?m)^[0-9a-fA-F]{64} dcsqvcull/dcs_cpu_opt\.dll \($([regex]::Escape($version))\)"
        if (-not $versionLine -and 'dcsqvcull/dcs_cpu_opt.dll' -notin $new) { $new += "dcsqvcull/dcs_cpu_opt.dll (no line of $version yet: a new version always gives a new one)" }
        $advice = 'the -Sign build compiles the engine, writes the line(s) and stops before the tests: commit src/DcsVr.Core/KnownComponents.txt, then build with -Sign again (docs/DEVELOPING.md, "Releases")'
        if ($new.Count) { Warn "KnownComponents.txt will gain $($new.Count) line(s): $($new -join ', '). $advice" }
        if ($unknown.Count -or $stale.Count) {
            $which = @($unknown | ForEach-Object { "$_ not built here" }) + @($stale | ForEach-Object { "$_ older than its sources" })
            Warn "cannot tell for $($which.Count) of 10 recorded component(s) ($(($which | Select-Object -First 3) -join ', ')$(if ($which.Count -gt 3) { ', ...' })): if the build gives new bytes, $advice"
        }
        if (-not $new.Count -and -not $unknown.Count -and -not $stale.Count) { Pass "all $count recorded components are in KnownComponents.txt as built here: no new line expected" }
    }
}

# ---- Files the earlier phases leave, when one later phase is asked for ---------------------------------------------------
$releaseFolder = Join-Path $root 'artifacts/release'
if ($Stage -in 'Test', 'Upload') {
    Check 'package' {
        $missing = @("DcsControl-$version-win-x64/release-manifest.json", "DcsControl-$version-win-x64.zip.sig", "DcsControl-$version-Setup.exe.sig", "DcsControl-$version-sources.zip", "DcsControl-$version-sources.zip.sha256") |
            Where-Object { -not (Test-Path -LiteralPath (Join-Path $releaseFolder $_)) }
        $buildRecord = Join-Path $releaseFolder "DcsControl-$version-build.json"
        $built = if (Test-Path -LiteralPath $buildRecord) { Get-Content -LiteralPath $buildRecord -Raw | ConvertFrom-Json } else { $null }
        if ($missing) { Fail "artifacts/release lacks $($missing -join ', '): build with build-release.ps1 -Sign, then py -3 scripts/package-sources.py" }
        elseif (-not $built -or $built.signedRelease -ne $true) { Fail "the package of $version was not built with build-release.ps1 -Sign (DcsControl-$version-build.json)" }
        elseif ($head -and $built.commit -ne $head) { Fail "the package was built at $("$($built.commit)".Substring(0, [Math]::Min(8, "$($built.commit)".Length))), this checkout is at $($head.Substring(0, 8)): build again" }
        else { Pass "signed package of $version and its sources ZIP are here, built at this commit" }
    }
}
if ($Stage -eq 'Upload') {
    Check 'tested' {
        $record = Join-Path $releaseFolder "DcsControl-$version-release-test.json"
        $tested = if (Test-Path -LiteralPath $record) { Get-Content -LiteralPath $record -Raw | ConvertFrom-Json } else { $null }
        if (-not $tested) { Fail "no passing test-release.ps1 -Publish run of $version (DcsControl-$version-release-test.json is missing)" }
        elseif ($head -and $tested.commit -ne $head) { Fail "the release was tested at another commit ($($tested.commit)): test again" }
        else { Pass "test-release.ps1 -Publish passed at this commit ($($tested.testedAt))" }
    }
}

# ---- Tag and GitHub (read only) ----------------------------------------------------------------------------------------------
if ($forUpload) {
    Check 'tag' {
        if ($Tag -ne "v$version") { Fail "the tag $Tag is not this version's: v$version"; return }
        $local = "$(& git -C $root rev-parse --verify --quiet "refs/tags/$Tag^{commit}" 2>$null)".Trim()
        if ($local -and $local -ne $head) { Fail "the local tag $Tag points at $($local.Substring(0, 8)), not at this commit $($head.Substring(0, [Math]::Min(8, $head.Length))): this version is already tagged (raise the version, or move the tag if it was never pushed)" }
        elseif ($local) { Pass "the local tag $Tag is at this commit" }
        else { Pass "no local tag $Tag yet: tag the tested commit before the upload" }
        if ($Offline) { Warn "origin's tag $Tag not checked (-Offline)"; return }
        $lines = @(& git -C $root ls-remote origin "refs/tags/$Tag" "refs/tags/$Tag^{}" 2>$null)
        if ($LASTEXITCODE -ne 0) { Warn "origin's tag $Tag could not be read (git ls-remote failed)"; return }
        $refs = @{}; foreach ($line in $lines) { $sha, $ref = "$line" -split '\s+', 2; if ($ref) { $refs[$ref.Trim()] = $sha.Trim() } }
        $remote = if ($refs.Contains("refs/tags/$Tag^{}")) { $refs["refs/tags/$Tag^{}"] } elseif ($refs.Contains("refs/tags/$Tag")) { $refs["refs/tags/$Tag"] } else { '' }
        if ($remote -and $remote -ne $head) { Fail "the tag $Tag on origin points at $($remote.Substring(0, 8)), not at this commit: this version is already tagged there" }
        elseif ($remote) { Pass "the tag $Tag on origin is at this commit" }
        else { Pass "no tag $Tag on origin yet" }
    }
}
if (($forUpload -or $forTest) -and $Offline) {
    Check 'github' {
        Warn 'GitHub not checked (-Offline): the draft release, the published versions and the latest published ZIP digest'
        if ($forUpload) {
            $notOlder = @(& git -C $root tag --list 'v*' | ForEach-Object { "$_".Trim() } | Where-Object { $_ -ne $Tag -and (ConvertTo-ReleaseVersion $_) -and (Compare-ReleaseVersion $version ($_ -replace '^v', '')) -le 0 })
            if ($notOlder.Count) { Fail "$version is not newer than the tag(s) $($notOlder -join ', ') of this checkout: raise the version in Directory.Build.props" }
        }
    }
} elseif ($forUpload -or $forTest) {
    Check 'github' {
        if (-not (Test-Tool 'gh')) { Warn 'GitHub not checked: gh (the GitHub CLI) is not installed or not on PATH. The upload needs it'; return }
        # The repository of origin, named to gh so the answer does not depend on the folder this runs from.
        $origin = "$(& git -C $root remote get-url origin 2>$null)".Trim()
        $repo = if ($origin -match 'github\.com[:/]+([^/]+)/([^/]+?)(?:\.git)?/?$') { "$($Matches[1])/$($Matches[2])" } else { $null }
        if (-not $repo) { Warn "GitHub not checked: origin ($origin) is not a GitHub repository"; return }
        $listed = & gh release list --repo $repo --limit 200 --json tagName,isDraft,publishedAt 2>&1
        if ($LASTEXITCODE -ne 0) { Warn "GitHub not checked: gh release list failed ($("$listed".Trim())). Is gh signed in (gh auth status)?"; return }
        $releases = @($listed | ConvertFrom-Json)
        $published = @($releases | Where-Object { -not $_.isDraft -and (ConvertTo-ReleaseVersion $_.tagName) })
        if ($forUpload) {
            $notOlder = @($published | Where-Object { $_.tagName -ne $Tag -and (Compare-ReleaseVersion $version ($_.tagName -replace '^v', '')) -le 0 })
            if ($notOlder.Count) { Fail "$version is not newer than the published $(($notOlder | ForEach-Object { $_.tagName }) -join ', '): raise the version in Directory.Build.props" }
            else { Pass "$version is newer than every other published release on $repo" }
            $mine = @($releases | Where-Object { $_.tagName -eq $Tag }) | Select-Object -First 1
            # A draft has no tag on GitHub until it is published: gh lists it under the tag name it was created with.
            if (-not $mine) { Warn "no GitHub release $Tag yet: create it as a draft before the upload (gh release create $Tag --draft --prerelease --notes-file docs/RELEASE_NOTES.md --repo $repo)" }
            else {
                $view = & gh release view $Tag --repo $repo --json assets,isDraft 2>&1
                if ($LASTEXITCODE -ne 0) { Warn "the GitHub release $Tag could not be read (gh release view: $("$view".Trim()))" }
                else {
                    $viewed = $view | ConvertFrom-Json; $assets = @($viewed.assets)
                    if (-not $viewed.isDraft) { Fail "the GitHub release $Tag is already published$(if ($assets.Count) { " with $($assets.Count) file(s)" }): this version is out, raise the version in Directory.Build.props" }
                    elseif ($assets.Count) { Warn "the draft release $Tag already has $($assets.Count) file(s): the upload needs -Replace" }
                    else { Pass "the GitHub release $Tag is an empty draft" }
                }
            }
        }
        if ($forTest) {
            # The fixture constant against GitHub: the newest published release older than this version, and its ZIP's digest.
            $newest = $null
            foreach ($entry in $published) {
                $candidate = $entry.tagName -replace '^v', ''
                if ((Compare-ReleaseVersion $candidate $version) -lt 0 -and (-not $newest -or (Compare-ReleaseVersion $candidate $newest) -gt 0)) { $newest = $candidate }
            }
            $fixture = $LatestPublishedRelease.Version
            if ($newest -and $newest -ne $fixture) { Fail "the release test updates from $fixture, but the latest published release before $version is $newest`: change the one line in scripts/release-fixtures.ps1" }
            elseif ($newest) {
                $assetsJson = & gh release view "v$fixture" --repo $repo --json assets 2>&1
                if ($LASTEXITCODE -ne 0) { Warn "the published assets of v$fixture could not be read (gh release view)"; return }
                $zip = @(($assetsJson | ConvertFrom-Json).assets | Where-Object { $_.name -eq "DcsControl-$fixture-win-x64.zip" }) | Select-Object -First 1
                $digest = "$($zip.digest)" -replace '^sha256:', ''
                if (-not $digest) { Warn "GitHub gives no digest for DcsControl-$fixture-win-x64.zip" }
                elseif ($digest -ne $LatestPublishedRelease.ZipSha256) { Fail "scripts/release-fixtures.ps1 has another ZIP digest for $fixture than GitHub ($digest)" }
                else { Pass "$fixture is the latest published release before $version, and its ZIP digest is GitHub's" }
            }
        }
    }
}

# ---- The table ---------------------------------------------------------------------------------------------------------------
$width = [Math]::Max(4, ($results | ForEach-Object { $_.Id.Length } | Measure-Object -Maximum).Maximum)
foreach ($result in $results) {
    $color = switch ($result.State) { 'PASS' { 'Green' } 'WARN' { 'Yellow' } default { 'Red' } }
    Write-Host ('{0}  {1}  {2}' -f $result.State, $result.Id.PadRight($width), $result.Message) -ForegroundColor $color
}
$failed = @($results | Where-Object State -eq 'FAIL').Count; $warned = @($results | Where-Object State -eq 'WARN').Count
$what = "$(if ($Developer) { 'developer build, ' })stage $Stage$(if ($Offline) { ', offline' })"
Write-Host ("RELEASE PREFLIGHT ($what): {0} - {1} failed, {2} warning(s), {3} passed, {4:0.0} s" -f $(if ($failed) { 'FAIL' } else { 'PASS' }), $failed, $warned, @($results | Where-Object State -eq 'PASS').Count, $started.Elapsed.TotalSeconds)
exit $(if ($failed) { 1 } else { 0 })
