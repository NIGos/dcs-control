#Requires -Version 7
# Tests for the release gates of 2026-12-13 (scripts/release-gates.ps1, the stamp hashes and retries of
# scripts/build-stamp.ps1, the retry list of scripts/build-ofxr-djules75.ps1, the Retest queue and waiver record of
# scripts/upload-release.ps1), all in a scratch folder in TEMP: nothing is built, signed or uploaded, and the stamps,
# records and docs of this checkout are only read (the real docs/MEASUREMENTS.md, to see that it still parses).
#   pwsh -NoProfile -File scripts\test-release-gates.ps1
$ErrorActionPreference = 'Stop'
$checkout = Split-Path -Parent $PSScriptRoot
$scratch = Join-Path ([IO.Path]::GetTempPath()) ("dcsc-gates-test-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $scratch | Out-Null
$script:fail = 0; $script:pass = 0
function Check([string]$Name, [bool]$Ok, [string]$Detail) { if ($Ok) { $script:pass++ } else { $script:fail++; Write-Host "FAIL $Name$(if ($Detail) { ": $Detail" })" } }
function Write-File([string]$Path, [string]$Text) { New-Item -ItemType Directory -Path (Split-Path -Parent $Path) -Force | Out-Null; [IO.File]::WriteAllText($Path, $Text) }
function Throws([scriptblock]$Body, [string]$Says) { try { & $Body 3>$null | Out-Null; return $false } catch { return (-not $Says) -or $_.Exception.Message.Contains($Says) } }
try {
    . (Join-Path $PSScriptRoot 'release-gates.ps1')

    # ---- Every gate script still parses ------------------------------------------------------------------------------
    foreach ($name in 'build-release.ps1', 'upload-release.ps1', 'release-preflight.ps1', 'build-stamp.ps1', 'build-ofxr-djules75.ps1', 'build-dcsqvcull.ps1', 'release-gates.ps1') {
        $errors = $null; [void][Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot $name), [ref]$null, [ref]$errors)
        Check "$name parses" (-not $errors.Count) ($errors | Select-Object -First 1 | Out-String)
    }

    # ---- Retest queue ---------------------------------------------------------------------------------------------
    $queue = Join-Path $scratch 'MEASUREMENTS.md'
    Write-File $queue @'
# Ledger
## Retest queue
Intro text | not a table.
### Release
| Q# | Item | Why open | What gives a verdict (reader, sha) | Build / package | Needs | Est. | Blocks release | Added | State |
|---|---|---|---|---|---|---|---|---|---|
| <a id="q1"></a>Q1 | start check | x | y \| z | b | n | done | yes | 12-11 | done: [PASS](#x) |
| <a id="q47"></a>Q47 | smoke | x | y | b | n | 15 | yes | 12-13 | **PASS 12-13** (round) |
| <a id="q48"></a>Q48 | [verify](#v) and stock | x | a \| b | b | n | 46 | yes | 12-13 | ready (pre-flight FAIL 0) |
| <a id="q49"></a>Q49 | soak | x | y | b | n | 55 | **yes** | 12-13 | ready; after Q47 PASS |
| <a id="q-new-fix"></a>Q? | branch entry | x | y | b | n | 5 | yes | 12-13 | closed 12-13 |
### Backlog
| Q# | Item | Why open | What gives a verdict | Build | Needs | Est. | Blocks release | Added | State |
|---|---|---|---|---|---|---|---|---|---|
| <a id="q12"></a>Q12 | backlog | x | y | b | n | 5 | no | 12-01 | open |
| <a id="q13"></a>Q13 | misfiled blocker | x | y | b | n | 5 | yes | 12-01 | waiting |
## Shipped GO
| Q# | Item | Blocks release | State |
|---|---|---|---|
| Q99 | after the section | yes | open |
'@
    $open = @(Get-OpenReleaseBlockers $queue)
    Check 'queue: open blockers are Q48, Q49, Q13' ((($open | ForEach-Object Id) -join ',') -eq 'Q48,Q49,Q13') (($open | ForEach-Object Id) -join ',')
    Check 'queue: item links read as text' ((@($open | Where-Object Id -eq 'Q48')[0].Item) -eq 'verify and stock')
    Check 'queue: an escaped pipe does not shift the columns' ((@($open | Where-Object Id -eq 'Q48')[0].State) -eq 'ready (pre-flight FAIL 0)')
    Check 'queue: the real docs/MEASUREMENTS.md parses' (-not (Throws { Get-OpenReleaseBlockers (Join-Path $checkout 'docs/MEASUREMENTS.md') }))
    Write-File (Join-Path $scratch 'no-queue.md') "# Ledger`n## Other`n"
    Check 'queue: a file without the section is an error' (Throws { Get-OpenReleaseBlockers (Join-Path $scratch 'no-queue.md') } 'no ''## Retest queue''')
    Write-File (Join-Path $scratch 'no-columns.md') "## Retest queue`n| a | b |`n|---|---|`n| 1 | 2 |`n"
    Check 'queue: a table without Blocks release / State is an error, not an empty queue' (Throws { Get-OpenReleaseBlockers (Join-Path $scratch 'no-columns.md') } 'cannot read')
    Check 'queue: accepted ids' (((ConvertTo-QueueIds 'q48, Q49;Q48') -join ',') -eq 'Q48,Q49')

    # ---- DCS-dependent skips ----------------------------------------------------------------------------------------
    $allowFile = Join-Path $scratch 'allow.txt'
    Write-File $allowFile "# comment`n`ndcsqvcull: SKIP dcs 2\.9\.33: installed NGModel layout # only on 2.9.32`n"
    $allow = @(Read-ReleaseSkipAllowlist $allowFile)
    Check 'allowlist: one entry with its reason' ($allow.Count -eq 1 -and $allow[0].Reason -eq 'only on 2.9.32')
    Write-File (Join-Path $scratch 'allow-noreason.txt') "dcsqvcull: SKIP x`n"
    Check 'allowlist: an entry without a reason is refused' (Throws { Read-ReleaseSkipAllowlist (Join-Path $scratch 'allow-noreason.txt') } 'no reason')
    Write-File (Join-Path $scratch 'allow-badregex.txt') "dcsqvcull: SKIP ( # broken`n"
    Check 'allowlist: a broken regular expression is refused' (Throws { Read-ReleaseSkipAllowlist (Join-Path $scratch 'allow-badregex.txt') } 'not a regular expression')
    Check 'allowlist: the committed file reads' (-not (Throws { Read-ReleaseSkipAllowlist }))
    $native = Join-Path $scratch 'native'
    Write-File (Join-Path $native 'dcsqvcull-release.log') "WARNING: NO DCS INSTALL FOUND: DcsQvCull's tests against DCS's own binaries do not run`nWARNING: DcsQvCull tests: QV_R34_STOCK_DIR not set: DCS's fxo.edcz lacks x`nok`n"
    Write-File (Join-Path $native 'dcs-cpu-opt-release.log') "DCS CPU Opt tests: nothing skipped`n"
    Write-File (Join-Path $native 'dcsqvcull/test-skips.txt') (@(
        'SKIP dcs: DCS_BIN not set', 'SKIP chain fast: DCS''s stock bytecode (set QV_R34_STOCK_DIR to a folder of extracted .dxbc)',
        'SKIP empty oracle fixtures: QV_EOR_FIXTURES not set (no live chain dumped yet: [RtMeasure] EmptyOracleDump)',
        'SKIP DLSS bench: no WARP device', 'SKIP gbuffer inst: NGModel.dll not found', 'SKIP dcs 2.9.33: installed NGModel layout: no installed NGModel.dll with 2.9.32''s drawShadow',
        'SKIP bbflat: DCS''s flat-pass VS / PS (a7697f1f / 92b45e18) not in this PC''s shader cache') -join "`n")
    Write-File (Join-Path $native 'dcs-cpu-opt/test-skips.txt') "transport_route_fast_matches_dcs_bit_for_bit: Transport.dll not found`n"
    $gate = Get-NativeSkipProblems $native $allow
    $expected = @('dcsqvcull log: NO DCS INSTALL FOUND', 'dcsqvcull log: DcsQvCull tests: QV_R34_STOCK_DIR not set', 'dcsqvcull: SKIP dcs: DCS_BIN not set', 'dcsqvcull: SKIP chain fast', 'dcsqvcull: SKIP gbuffer inst', 'dcsqvcull: SKIP bbflat', 'dcs-cpu-opt: SKIP transport_route')
    foreach ($e in $expected) { Check "skips: refused '$e'" (@($gate.Problems | Where-Object { $_.StartsWith($e) }).Count -eq 1) ($gate.Problems -join ' | ') }
    Check 'skips: nothing else refused (no WARP, no live dump are not DCS checks)' ($gate.Problems.Count -eq $expected.Count) ($gate.Problems -join ' | ')
    Check 'skips: the allowlisted one is listed as allowed, with its reason' ($gate.Allowed.Count -eq 1 -and $gate.Allowed[0] -like '*drawShadow*(allowed: only on 2.9.32)') ($gate.Allowed -join ' | ')
    Check 'skips: both lists present, none missing' ($gate.Missing.Count -eq 0)
    $clean = Join-Path $scratch 'native-clean'
    Write-File (Join-Path $clean 'dcsqvcull-release.log') "DcsQvCull tests: nothing skipped.`n"
    Write-File (Join-Path $clean 'dcsqvcull/test-skips.txt') ''
    $cleanGate = Get-NativeSkipProblems $clean @()
    Check 'skips: a clean run has no problem' ($cleanGate.Problems.Count -eq 0 -and $cleanGate.Missing.Count -eq 0)
    $none = Get-NativeSkipProblems (Join-Path $scratch 'native-none') @()
    Check 'skips: a missing DcsQvCull skip list is reported' ($none.Missing.Count -eq 1)
    # The DcsQvCull build reads ctest's LastTest.log after each of its two runs (ctest rewrites it per run).
    $qvBuild = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'build-dcsqvcull.ps1') -Raw
    Check 'build-dcsqvcull: the skip list is read after both ctest runs' (([regex]::Matches($qvBuild, '& \$readSkips')).Count -eq 2 -and $qvBuild.Contains("Set-Content -LiteralPath `$skipList"))

    # ---- Waiver record ------------------------------------------------------------------------------------------------
    $record = Join-Path $scratch 'build.json'
    Write-File $record '{"version":"9.9.9","signedRelease":true,"zipSha256":"ab"}'
    $w = New-ReleaseWaiver 'matrix' 'no headset this week' 'upload' 'No release flight matrix run'
    Add-ReleaseWaiver $record $w; Add-ReleaseWaiver $record $w
    Add-ReleaseWaiver $record (New-ReleaseWaiver 'open-blockers' 'Q48' 'upload' 'Q48 verify')
    $data = Get-Content -LiteralPath $record -Raw | ConvertFrom-Json -AsHashtable
    Check 'waivers: written once each, the record kept' (@($data.waivers).Count -eq 2 -and $data.zipSha256 -eq 'ab' -and $data.signedRelease -eq $true)
    Check 'waivers: kind, reason, detail, stage, who and when' ($data.waivers[0].kind -eq 'matrix' -and $data.waivers[0].reason -eq 'no headset this week' -and $data.waivers[0].detail -and $data.waivers[0].stage -eq 'upload' -and $data.waivers[0].by -and $data.waivers[0].date -match '^\d{4}-\d\d-\d\d ')

    # ---- Build stamps: DLL hashes and retries (a copy of build-stamp.ps1 in a scratch checkout) ------------------------
    $ws = Join-Path $scratch 'ws'
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'build-stamp.ps1') -Destination (New-Item -ItemType Directory -Path (Join-Path $ws 'scripts') -Force)
    Write-File (Join-Path $ws 'scripts/build-ofxr-djules75.ps1') '# fake'
    Write-File (Join-Path $ws 'patches/ofxr-djules75/0001.patch') 'fake'
    $dll = Join-Path $ws 'artifacts/native/ofxr-djules75/XR_APILAYER_XRFrameBridge_diagnostic.dll'
    Write-File $dll 'dll one'
    . (Join-Path $ws 'scripts/build-stamp.ps1')
    function Get-BuildToolset { 'test toolset' }  # no compiler in the scratch checkout
    Save-BuildStamp 'ofxr' -Retries 'none'
    $stamp = Get-BuildStamp 'ofxr'
    Check 'stamp: the DLL hash is recorded' ($stamp.Outputs['artifacts/native/ofxr-djules75/XR_APILAYER_XRFrameBridge_diagnostic.dll'] -eq (Get-FileHash -LiteralPath $dll -Algorithm SHA256).Hash.ToLowerInvariant())
    Check 'stamp: retries none, readable, not local-only' ($stamp.Retries -eq 'none' -and -not $stamp.LocalOnly)
    Check 'stamp: current with its DLL, also -RequireOutputHashes' (-not (Throws { Assert-BuildStampCurrent 'ofxr' -RequireOutputHashes }))
    $packaged = Join-Path $scratch 'packaged.dll'
    Copy-Item -LiteralPath $dll -Destination $packaged
    Check 'stamp: the packaged copy matches' ((Assert-StampedOutput 'ofxr' 'artifacts/native/ofxr-djules75/XR_APILAYER_XRFrameBridge_diagnostic.dll' $packaged) -eq $true)
    Write-File $packaged 'another dll'
    Check 'stamp: another packaged DLL is refused' (Throws { Assert-StampedOutput 'ofxr' 'artifacts/native/ofxr-djules75/XR_APILAYER_XRFrameBridge_diagnostic.dll' $packaged } 'is not the DLL')
    Write-File $dll 'dll two (rebuilt, tests failed)'
    Check 'stamp: a rebuilt DLL under the old stamp is refused' (Throws { Assert-BuildStampCurrent 'ofxr' } 'is not the DLL')
    Check 'stamp: -AllowLocalOnly only warns about it' (-not (Throws { Assert-BuildStampCurrent 'ofxr' -AllowLocalOnly }))
    Save-BuildStamp 'ofxr' -Retries 'xrfg_layer_a=1, xrfg_layer_b=2'
    Check 'stamp: retries listed' ((Get-BuildStamp 'ofxr').Retries -eq 'xrfg_layer_a=1, xrfg_layer_b=2')
    # A stamp written before hashes existed: fingerprint and toolset only.
    $stampPath = Get-BuildStampPath 'ofxr'
    Set-Content -LiteralPath $stampPath -Value @((Get-BuildInputsFingerprint 'ofxr'), 'toolset old') -Encoding ascii
    Check 'stamp: an old stamp is "rebuild needed" with -RequireOutputHashes' (Throws { Assert-BuildStampCurrent 'ofxr' -RequireOutputHashes } 'rebuild needed')
    Check 'stamp: an old stamp only warns without it' (-not (Throws { Assert-BuildStampCurrent 'ofxr' }))
    Check 'stamp: an old stamp has no retries line' ($null -eq (Get-BuildStamp 'ofxr').Retries)
    Check 'stamp: the packaged copy is not judged by a stamp without a hash' ((Assert-StampedOutput 'ofxr' 'artifacts/native/ofxr-djules75/XR_APILAYER_XRFrameBridge_diagnostic.dll' $packaged) -eq $false)
    Add-Content -LiteralPath $stampPath -Value 'something else' -Encoding ascii
    Check 'stamp: an unknown line still makes it unreadable (local-only)' ((Get-BuildStamp 'ofxr').LocalOnly -eq 'unreadable line in the stamp')
    Remove-Item -LiteralPath $dll
    Save-BuildStamp 'ofxr' -Retries 'none' 3>$null
    Check 'stamp: a DLL missing at stamp time is not vouched for' (Throws { Assert-BuildStampCurrent 'ofxr' -RequireOutputHashes } 'rebuild needed')
    Check 'stamp: the real Cheeky inputs line is unchanged' ((Get-Content -LiteralPath (Join-Path $PSScriptRoot 'build-stamp.ps1') -Raw).Contains("cheeky    = @('scripts/build-upstream.ps1', 'scripts/patch-cheeky.py', 'patches/cheeky')"))

    # ---- OFXR: the retry list the stamp gets ----------------------------------------------------------------------------
    $ofxrAst = [Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot 'build-ofxr-djules75.ps1'), [ref]$null, [ref]$null)
    $format = $ofxrAst.FindAll({ param($n) $n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'Format-PacingRetries' }, $true) | Select-Object -First 1
    Check 'ofxr: Format-PacingRetries exists' ([bool]$format)
    if ($format) {
        . ([scriptblock]::Create($format.Extent.Text))
        Check 'ofxr: no failed test, retries none' ((Format-PacingRetries @()) -eq 'none')
        $retried = @([pscustomobject]@{ Name = 'xrfg_a'; Retryable = $true; PassedAt = 2; Attempts = 2 }, [pscustomobject]@{ Name = 'xrfg_b'; Retryable = $true; PassedAt = 3; Attempts = 3 })
        Check 'ofxr: each test with the retries it needed' ((Format-PacingRetries $retried) -eq 'xrfg_a=1, xrfg_b=2') (Format-PacingRetries $retried)
    }
    $ofxrText = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'build-ofxr-djules75.ps1') -Raw
    Check 'ofxr: the pass stamp and outcome carry the retries' ($ofxrText.Contains("Save-BuildStamp 'ofxr' -Retries `$pacingRetries") -and $ofxrText.Contains('Save-OfxrTestOutcome "passed; retries: $pacingRetries"'))
    Check 'ofxr: a cache hit re-stamps the recorded retries, an old pass as unknown' ($ofxrText.Contains("Save-BuildStamp 'ofxr' -Retries `$recordedRetries") -and $ofxrText.Contains("'unknown (passed before retries were recorded"))

    # ---- build-release.ps1: the gates are wired, each with its recorded override ---------------------------------------
    $release = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'build-release.ps1') -Raw
    Check 'build-release: stamps need DLL hashes with -Sign' ($release.Contains('Assert-BuildStampCurrent $component -AllowLocalOnly:$LocalOnly -RequireOutputHashes:$Sign'))
    Check 'build-release: every stamped DLL is copied through Copy-StampedOutput' (([regex]::Matches($release, 'Copy-StampedOutput ''(cheeky|ofxr|quadviews|dcsqvcull)''')).Count -eq 5)
    Check 'build-release: retries refused with -Sign unless -AcceptOfxrRetries, which is recorded' ($release.Contains("New-ReleaseWaiver 'ofxr-retries' `$AcceptOfxrRetries") -and $release.Contains('elseif ($Sign) { throw "$retryWhy'))
    Check 'build-release: DCS skips refused with -Sign unless -AcceptDcsSkips, which is recorded' ($release.Contains("New-ReleaseWaiver 'dcs-skips' `$AcceptDcsSkips") -and $release.Contains('elseif ($Sign) { throw "$skipWhy'))
    Check 'build-release: the waivers go into the build record' ($release.Contains('waivers = @($releaseWaivers)'))
    $gateAt = $release.IndexOf('Get-NativeSkipProblems'); $waitAt = $release.LastIndexOf('Wait-NativeBuilds $nativeBuilds'); $zipAt = $release.IndexOf('[IO.Compression.ZipFile]::CreateFromDirectory')
    Check 'build-release: the skip gate runs after every native build and before packaging' ($gateAt -gt $waitAt -and $gateAt -lt $zipAt)

    # ---- upload-release.ps1: the Retest queue and the waiver record, on a fixture release -----------------------------
    $version = & (Join-Path $PSScriptRoot 'version.ps1')
    $folder = Join-Path $scratch 'release'
    foreach ($name in "DcsControl-$version-Setup.exe", "DcsControl-$version-win-x64.zip") { foreach ($side in '', '.sha256', '.sig') { Write-File (Join-Path $folder ($name + $side)) "fixture $name$side" } }
    foreach ($side in '', '.sha256') { Write-File (Join-Path $folder "DcsControl-$version-sources.zip$side") "fixture sources$side" }
    $sha = { param($n) (Get-FileHash -LiteralPath (Join-Path $folder $n) -Algorithm SHA256).Hash.ToLowerInvariant() }
    $buildRecord = Join-Path $folder "DcsControl-$version-build.json"
    $writeBuilt = { [ordered]@{ version = $version; signedRelease = $true; zipSha256 = (& $sha "DcsControl-$version-win-x64.zip"); setupSha256 = (& $sha "DcsControl-$version-Setup.exe")
        waivers = @([ordered]@{ kind = 'dcs-skips'; reason = 'fixture build waiver'; detail = 'x'; stage = 'build'; by = 'test'; date = '2026-12-13 10:00:00 +01:00' }) } | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $buildRecord -Encoding utf8 }
    & $writeBuilt
    $commit = 'a' * 40
    $suite = Join-Path $scratch 'suite.json'; Write-File $suite '{"total":2,"passed":2,"failed":[],"requireAll":false,"skipped":[]}'
    $notes = Join-Path $scratch 'notes.md'; Write-File $notes "# $($version -replace '-', ' ')`n"
    $run = Join-Path $scratch 'matrix/pass'
    Write-File (Join-Path $run 'results.json') "{`"schema`":1,`"partial`":false,`"created`":`"2026-12-13T10:00:00`",`"package`":{`"cliVersion`":`"DCS Control $version`"}}"
    Write-File (Join-Path $run 'GATE.json') '{"verdict":"pass","flags":0,"baseline":{"label":"previous"}}'
    $github = { param($n, $q) $p = Join-Path $scratch $n; ([ordered]@{ releases = @(@{ tagName = "v$version"; isDraft = $true }); assets = @{}; localTags = @{ "v$version" = $commit }; remoteTags = @{ "v$version" = $commit } } + $(if ($q) { @{ retestQueue = $q } } else { @{} })) | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $p -Encoding utf8; $p }
    $ghQueue = & $github 'gh-queue.json' $queue
    $ghNoQueue = & $github 'gh-noqueue.json' $null
    $upload = Join-Path $PSScriptRoot 'upload-release.ps1'
    function Invoke-Upload([string[]]$UploadArgs) {
        $out = & pwsh -NoProfile -File $upload -ReleaseFolder $folder -ReleaseNotes $notes -MatrixResults (Join-Path $run 'results.json') @UploadArgs *>&1 | ForEach-Object { "$_" }
        [pscustomobject]@{ Exit = $LASTEXITCODE; Output = ($out -join "`n") }
    }
    & pwsh -NoProfile -File $upload -ReleaseFolder $folder -RecordTested -Commit $commit -ManifestCommit $commit -SuiteResult $suite *> $null
    $r = Invoke-Upload @('-CheckOnly', '-Tag', "v$version", '-GitHubFixture', $ghQueue)
    Check 'upload: open blockers stop it' ($r.Exit -ne 0 -and $r.Output.Contains('open release blockers') -and $r.Output.Contains('Q48') -and $r.Output.Contains('Q49') -and $r.Output.Contains('Q13') -and -not $r.Output.Contains('Q47 [') -and -not $r.Output.Contains('Q1 [')) $r.Output
    $r = Invoke-Upload @('-CheckOnly', '-Tag', "v$version", '-GitHubFixture', $ghQueue, '-AcceptOpenBlockers', 'Q48, Q49')
    Check 'upload: a blocker the switch does not name still stops it' ($r.Exit -ne 0 -and $r.Output.Contains('Q13 [waiting]') -and $r.Output.Contains('-AcceptOpenBlockers "Q13"')) $r.Output
    $r = Invoke-Upload @('-CheckOnly', '-Tag', "v$version", '-GitHubFixture', $ghQueue, '-AcceptOpenBlockers', 'Q48 Q49 Q13')
    Check 'upload: all accepted, it passes and says the waivers' ($r.Exit -eq 0 -and $r.Output.Contains('accepted by -AcceptOpenBlockers') -and $r.Output.Contains('WAIVED at build: dcs-skips') -and $r.Output.Contains('WAIVED (the upload records it): open-blockers')) $r.Output
    $before = Get-Content -LiteralPath $buildRecord -Raw
    Check 'upload: -CheckOnly writes no waiver' ((Get-Content -LiteralPath $buildRecord -Raw) -eq $before)
    $r = Invoke-Upload @('-CheckOnly')
    Check 'upload: -CheckOnly without -Tag only lists the blockers (real queue: warnings, exit 0)' ($r.Exit -eq 0) $r.Output
    $r = Invoke-Upload @('-CheckOnly', '-Tag', "v$version", '-GitHubFixture', $ghNoQueue)
    Check 'upload: a fixture without a queue says it was not checked' ($r.Exit -eq 0 -and $r.Output.Contains('Retest queue not checked')) $r.Output
    $r = Invoke-Upload @('-CheckOnly', '-Tag', "v$version", '-GitHubFixture', $ghNoQueue, '-RetestQueue', $queue)
    Check 'upload: -RetestQueue names the queue file' ($r.Exit -ne 0 -and $r.Output.Contains('Q48')) $r.Output
    # A real (fixture) upload: the gh commands are only printed, the waivers are written into the build record first.
    $r = Invoke-Upload @('-Tag', "v$version", '-GitHubFixture', $ghQueue, '-AcceptOpenBlockers', 'Q48,Q49,Q13', '-MatrixWaiver', 'fixture: no headset')
    $after = Get-Content -LiteralPath $buildRecord -Raw | ConvertFrom-Json -AsHashtable
    $kinds = @($after.waivers | ForEach-Object { $_.kind })
    Check 'upload: the upload records its waivers next to the build''s' ($r.Exit -eq 0 -and ($kinds -join ',') -eq 'dcs-skips,matrix,open-blockers') "$($kinds -join ',') / $($r.Output)"
    Check 'upload: the matrix waiver says what it lifted' (@($after.waivers | Where-Object kind -eq 'matrix')[0].detail -eq 'nothing (the matrix passed)' -and @($after.waivers | Where-Object kind -eq 'matrix')[0].reason -eq 'fixture: no headset')
    Check 'upload: the waivers are printed before the upload' ($r.Output.IndexOf('WAIVED: matrix') -ge 0 -and $r.Output.IndexOf('WAIVED: matrix') -lt $r.Output.IndexOf('gh (fixture, not run): release upload')) $r.Output
    $failedRun = Join-Path $scratch 'matrix/fail'
    Write-File (Join-Path $failedRun 'results.json') "{`"schema`":1,`"partial`":false,`"created`":`"2026-12-13T11:00:00`",`"package`":{`"cliVersion`":`"DCS Control $version`"}}"
    Write-File (Join-Path $failedRun 'GATE.json') '{"verdict":"fail","flags":1,"baseline":{"label":"previous"}}'
    & $writeBuilt
    $out = & pwsh -NoProfile -File $upload -ReleaseFolder $folder -ReleaseNotes $notes -MatrixResults (Join-Path $failedRun 'results.json') -Tag "v$version" -GitHubFixture $ghNoQueue -MatrixWaiver 'fixture: gate failed on purpose' *>&1 | ForEach-Object { "$_" }
    $after = Get-Content -LiteralPath $buildRecord -Raw | ConvertFrom-Json -AsHashtable
    $matrixWaiver = @($after.waivers | Where-Object kind -eq 'matrix')[0]
    Check 'upload: a waived failing matrix records the failure it lifted' ($LASTEXITCODE -eq 0 -and $matrixWaiver.detail -like '*did not pass*') "$($matrixWaiver.detail) / $($out -join ' ')"
} finally {
    Remove-Item -LiteralPath $scratch -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host ("release gate tests: {0} passed, {1} failed" -f $script:pass, $script:fail)
exit $(if ($script:fail) { 1 } else { 0 })
