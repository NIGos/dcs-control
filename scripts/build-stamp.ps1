# Records which sources and patches a prebuilt component was built from, so build-release.ps1 refuses a DLL that is
# older than them (it copies Quad Views, OFXR and Cheeky as built, without rebuilding them).
#   . (Join-Path $PSScriptRoot 'build-stamp.ps1')
#   Save-BuildStamp 'quadviews'                       # at the end of a successful build
#   Assert-BuildStampCurrent 'quadviews'              # in build-release.ps1
#   Save-BuildStamp 'ofxr' -LocalOnly 'why'           # a build for this machine only (see below)
$BuildStampInputs = @{
    # Its tests too: a test added after the build means the DLL has not passed it (build-quadviews.ps1 then only tests).
    quadviews = @('scripts/build-quadviews.ps1', 'scripts/build-depthwarp-test.ps1', 'native/quadviews', 'patches/quadviews', 'tests/quadviews-composition',
        'tests/quadviews-gaze', 'tests/quadviews-locate', 'tests/quadviews-frame', 'tests/quadviews-turbo', 'tests/quadviews-live', 'tests/quadviews-paths', 'tests/perception', 'tests/threeviews', 'tests/depthwarp')
    ofxr      = @('scripts/build-ofxr-djules75.ps1', 'patches/ofxr-djules75')
    cheeky    = @('scripts/build-upstream.ps1', 'scripts/cheeky-source.ps1', 'scripts/layer-source.ps1', 'scripts/cheeky-stereo-runtime.py', 'native/cheeky/source')
}
$BuildStampInputs['dcsqvcull'] = @('scripts/build-dcsqvcull.ps1', 'native/dcsqvcull', 'native/binaural/src', 'native/binaural/include')
$BuildStampScripts = @{ quadviews = 'scripts/build-quadviews.ps1'; ofxr = 'scripts/build-ofxr-djules75.ps1'; cheeky = 'scripts/build-upstream.ps1 -Component cheeky'; dcsqvcull = 'scripts/build-dcsqvcull.ps1' }
# The DLLs each stamp vouches for (2026-12-13, COVERAGE gap 7): Save-BuildStamp records their SHA-256 ("output <path>
# <sha256>" lines), Assert-BuildStampCurrent compares them with the files there now and build-release.ps1 with the copies
# it packages (Assert-StampedOutput). A stale stamp can then no longer vouch for another DLL (a failed or untested
# rebuild, a cache hit over other bytes). DcsQvCull is rebuilt by every release; its stamp is written when its tests pass
# with the timing run, so the release packages the bytes the tests ran.
$BuildStampOutputs = @{
    quadviews = @('external/quadviews/bin/x64/Release/XR_APILAYER_MBUCCHIA_quad_views_foveated.dll')
    ofxr      = @('artifacts/native/ofxr-djules75/XR_APILAYER_XRFrameBridge_diagnostic.dll')
    cheeky    = @('artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll', 'artifacts/native/cheeky/bin/Release/CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll',
        'artifacts/native/cheeky/bin/Release/CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll',
        # The DLSS 5 loader DCS loads as bin\dxgi.dll: DCS Control's build of Cheeky's (GitHub #80, native/cheeky/source/bootstrap/dxgi_proxy.cpp).
        'artifacts/native/cheeky/bin/Release/standalone-loader/dxgi.dll',
        # The pinned release's runtime with one shader corrected, for the profiles without Quad Views (scripts/cheeky-stereo-runtime.py).
        'artifacts/native/cheeky/bin/Release/stereo/CheekyFoveatedDLSSRuntime.dll')
    dcsqvcull = @('artifacts/native/dcsqvcull/DcsQvCull.dll', 'artifacts/native/dcsqvcull/DcsQvCullPayload.dll')
}
function Get-StampFileSha256([string]$Path) { (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }
function Get-BuildInputsFingerprint([string]$Name) {
    $root = Split-Path -Parent $PSScriptRoot
    $sha = [Security.Cryptography.SHA256]::Create()
    $files = foreach ($item in $BuildStampInputs[$Name]) {
        $path = Join-Path $root $item
        if (Test-Path -LiteralPath $path -PathType Leaf) { Get-Item -LiteralPath $path }
        elseif (Test-Path -LiteralPath $path) { Get-ChildItem -LiteralPath $path -Recurse -File | Where-Object { $_.FullName -notmatch '\\__pycache__\\' } }
    }
    # Line endings do not count: a checkout with core.autocrlf builds the same component.
    $lines = foreach ($file in ($files | Sort-Object FullName)) {
        $bytes = [IO.File]::ReadAllBytes($file.FullName)
        $text = [Text.Encoding]::UTF8.GetString($bytes).Replace("`r`n", "`n")
        $file.FullName.Substring($root.Length).Replace('\', '/') + ' ' + [Convert]::ToHexString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($text)))
    }
    return [Convert]::ToHexString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes(($lines -join "`n"))))
}
function Get-BuildStampPath([string]$Name) { Join-Path (Split-Path -Parent $PSScriptRoot) "artifacts/build-stamps/$Name.txt" }
# A stamp is the inputs' fingerprint on its first line. A LOCAL-ONLY stamp also has a line, "local-only <date> <why>":
# the component was built from these inputs but did not pass everything a release asks (a pacing test that failed, tests
# skipped while a game was running). It is the marked form of what was otherwise done by editing the stamp by hand:
# Assert-BuildStampCurrent refuses it unless the caller says -AllowLocalOnly, which a build to publish never does.
# Every stamp also has a line "toolset <versions>": the compiler the component was built with (Get-BuildToolset). It is
# a record, not a condition: two builds of the same inputs give the same bytes only with the same toolset, and the line
# says which one a binary came from. Nothing compares it.
function Get-BuildToolset {
    $wrapper = Join-Path $PSScriptRoot 'msvc.cmd'
    $tools = (& $wrapper cmd /c 'echo %VCToolsVersion%;%WindowsSDKVersion%' 2>$null | Select-Object -Last 1)
    $banner = (& $wrapper cl 2>&1 | ForEach-Object { "$_" } | Where-Object { $_ -match 'Version\s+[\d.]+' } | Select-Object -First 1)
    $vc, $sdk = "$tools".Trim() -split ';', 2
    $cl = if ("$banner" -match 'Version\s+([\d.]+)') { $Matches[1] } else { 'unknown' }
    if (-not $vc -or $vc -match '%') { $vc = 'unknown' }
    $sdk = if ($sdk -and $sdk -notmatch '%') { $sdk.Trim().TrimEnd('\') } else { 'unknown' }
    return "MSVC $vc, cl $cl, Windows SDK $sdk"
}
# "output <path> <sha256>": one line per DLL of $BuildStampOutputs (a missing one is left out, so the stamp cannot vouch
# for it). "retries <text>" (OFXR, -Retries): which pacing tests needed a retry to pass, "none" when none did
# (scripts/build-ofxr-djules75.ps1); build-release.ps1 -Sign refuses any other value unless -AcceptOfxrRetries.
# "skipped <test; test>" (-Skipped, OFXR and Quad Views): the tests that did not run for this DLL, "none" when all did;
# scripts/release-gates.ps1 holds them against release-skip-allow.txt.
function Save-BuildStamp([string]$Name, [string]$LocalOnly, [string]$Retries, [string]$Skipped) {
    $stamp = Get-BuildStampPath $Name
    New-Item -ItemType Directory -Path (Split-Path -Parent $stamp) -Force | Out-Null
    $lines = @(Get-BuildInputsFingerprint $Name)
    $lines += 'toolset ' + (Get-BuildToolset)
    $root = Split-Path -Parent $PSScriptRoot
    foreach ($output in @($BuildStampOutputs[$Name])) {
        $path = Join-Path $root $output
        if (Test-Path -LiteralPath $path -PathType Leaf) { $lines += "output $output $(Get-StampFileSha256 $path)" }
        else { Write-Warning "Build stamp for ${Name}: $output is missing, so the stamp does not vouch for it." }
    }
    if ($Retries) { $lines += 'retries ' + (($Retries -replace '\s+', ' ').Trim()) }
    if ($Skipped) { $lines += 'skipped ' + (($Skipped -replace '\s+', ' ').Trim()) }
    if ($LocalOnly) {
        $why = ($LocalOnly -replace '\s+', ' ').Trim()
        $lines += 'local-only {0} {1}' -f (Get-Date -Format 'yyyy-MM-dd HH:mm'), $why
        Write-Host "LOCAL-ONLY build stamp for ${Name}: $why. build-release.ps1 refuses it; not for publishing."
    }
    Set-Content -LiteralPath $stamp -Value $lines -Encoding ascii
}
# Fingerprint = the first line (null without a stamp); LocalOnly = the text after "local-only " (null for a full stamp);
# Toolset = the text after "toolset " (null in a stamp written before the line existed). Any other line makes the stamp
# unreadable, which counts as local-only.
function Get-BuildStamp([string]$Name) {
    $stamp = Get-BuildStampPath $Name
    $lines = @(if (Test-Path -LiteralPath $stamp) { Get-Content -LiteralPath $stamp | ForEach-Object { $_.Trim() } | Where-Object { $_ } })
    $rest = @($lines | Select-Object -Skip 1)
    $local = @($rest | Where-Object { $_ -like 'local-only*' }) | Select-Object -First 1
    $toolset = @($rest | Where-Object { $_ -like 'toolset *' }) | Select-Object -First 1
    $retries = @($rest | Where-Object { $_ -like 'retries *' }) | Select-Object -First 1
    $skipped = @($rest | Where-Object { $_ -like 'skipped *' }) | Select-Object -First 1
    $outputs = [ordered]@{}
    foreach ($line in @($rest | Where-Object { $_ -like 'output *' })) { if ($line -match '^output (.+) ([0-9a-f]{64})$') { $outputs[$Matches[1]] = $Matches[2] } }
    $unknown = @($rest | Where-Object { $_ -notlike 'local-only*' -and $_ -notlike 'toolset *' -and $_ -notlike 'retries *' -and $_ -notlike 'skipped *' -and $_ -notmatch '^output .+ [0-9a-f]{64}$' })
    [pscustomobject]@{
        Fingerprint = if ($lines.Count) { $lines[0] } else { $null }
        LocalOnly   = if ($local) { ($local -replace '^local-only\s*', '') } elseif ($unknown.Count) { 'unreadable line in the stamp' } else { $null }
        Toolset     = if ($toolset) { ($toolset -replace '^toolset\s*', '') } else { $null }
        Retries     = if ($retries) { ($retries -replace '^retries\s*', '') } else { $null }
        Skipped     = if ($skipped) { ($skipped -replace '^skipped\s*', '') } else { $null }
        Outputs     = $outputs
    }
}
# -RequireOutputHashes (build-release.ps1 -Sign, the preflight of a release to publish): a stamp written before output
# hashes existed is refused ("rebuild needed": run the component's build script, which re-stamps from a test pass of
# the same programs without running anything else when nothing changed). Without it such a stamp only warns. A recorded
# hash that differs from the DLL there now is refused in every build except -AllowLocalOnly, where it warns.
function Assert-BuildStampCurrent([string]$Name, [switch]$AllowLocalOnly, [switch]$RequireOutputHashes) {
    $recorded = Get-BuildStamp $Name
    if ($recorded.Fingerprint -ne (Get-BuildInputsFingerprint $Name)) {
        throw "The prebuilt $Name component is older than its sources or patches (or was built before build stamps existed). Run $($BuildStampScripts[$Name]), then build the release again."
    }
    if ($recorded.LocalOnly) {
        if (-not $AllowLocalOnly) {
            throw "The prebuilt $Name component has a local-only build stamp ($($recorded.LocalOnly)): it did not pass everything a release asks. Run $($BuildStampScripts[$Name]) without -LocalOnly, then build the release again."
        }
        Write-Warning "The prebuilt $Name component has a LOCAL-ONLY build stamp ($($recorded.LocalOnly)): this package is not for publishing."
    }
    $root = Split-Path -Parent $PSScriptRoot
    $unvouched = @($BuildStampOutputs[$Name] | Where-Object { -not $recorded.Outputs.Contains($_) })
    if ($unvouched.Count) {
        $why = "The $Name build stamp has no SHA-256 of $($unvouched -join ', ') (written before stamps recorded their DLLs, or the DLL was missing when it was written): rebuild needed. Run $($BuildStampScripts[$Name]), then build the release again."
        if ($RequireOutputHashes) { throw $why }
        Write-Warning $why
    }
    foreach ($output in @($recorded.Outputs.Keys)) {
        $path = Join-Path $root $output
        $now = if (Test-Path -LiteralPath $path -PathType Leaf) { Get-StampFileSha256 $path } else { 'missing' }
        if ($now -ne $recorded.Outputs[$output]) {
            $why = "$output is not the DLL the $Name build stamp vouches for (stamp $($recorded.Outputs[$output].Substring(0, 12)), file $(if ($now -eq 'missing') { 'missing' } else { $now.Substring(0, 12) })): it was rebuilt or replaced after the stamp. Run $($BuildStampScripts[$Name]), then build the release again."
            if ($AllowLocalOnly) { Write-Warning $why } else { throw $why }
        }
    }
}
# The copy a release packages, against the stamp: $Output is the stamp's path (one of $BuildStampOutputs), $Packaged the
# copy. Throws when the stamp records another hash; returns $false when the stamp records none (Assert-BuildStampCurrent
# already refused or warned about that), $true when they match.
function Assert-StampedOutput([string]$Name, [string]$Output, [string]$Packaged, [switch]$AllowLocalOnly) {
    $recorded = (Get-BuildStamp $Name).Outputs
    if (-not $recorded.Contains($Output)) { return $false }
    $packagedHash = Get-StampFileSha256 $Packaged
    if ($packagedHash -ne $recorded[$Output]) {
        $why = "The packaged $(Split-Path -Leaf $Packaged) is not the DLL the $Name build stamp vouches for ($Output; stamp $($recorded[$Output].Substring(0, 12)), packaged $($packagedHash.Substring(0, 12)))."
        if ($AllowLocalOnly) { Write-Warning $why; return $false }
        throw $why
    }
    return $true
}
# The OFXR fork's patch set as one hash: every patch in patches/ofxr-djules75 by name, with LF line endings (a checkout
# with core.autocrlf gives the same hash). scripts/build-ofxr-djules75.ps1 records it in the fork's .git folder when it
# has applied the patches (Get-OfxrPatchMarkerPath); scripts/assert-components-current.ps1 compares the two before the
# sources are packed. One function, so the two can never disagree about what "this patch set" is.
function Get-OfxrPatchSetHash {
    $patches = @(Get-ChildItem -LiteralPath (Join-Path (Split-Path -Parent $PSScriptRoot) 'patches/ofxr-djules75') -Filter '*.patch' -File | Sort-Object Name)
    $text = ($patches | ForEach-Object { $_.Name + "`n" + [IO.File]::ReadAllText($_.FullName).Replace("`r`n", "`n") }) -join "`n"
    return [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes($text)))
}
# Where the applied patch set is recorded: a file in the fork checkout's .git folder (never in its work tree).
function Get-OfxrPatchMarkerPath([string]$ForkRoot) {
    $gitDir = & git -C $ForkRoot rev-parse --absolute-git-dir
    if ($LASTEXITCODE -ne 0 -or -not $gitDir) { throw "$ForkRoot is not a git checkout." }
    return Join-Path $gitDir 'dcs-control-patches'
}
