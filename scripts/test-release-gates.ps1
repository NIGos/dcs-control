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
    foreach ($name in 'build-release.ps1', 'upload-release.ps1', 'release-preflight.ps1', 'build-stamp.ps1', 'build-ofxr-djules75.ps1', 'build-dcsqvcull.ps1', 'release-gates.ps1', 'test-cache.ps1', 'ctest-record.ps1', 'build-binaural.ps1', 'build-pupil-shift.ps1', 'build-dcs-cpu-opt.ps1', 'build-quadviews.ps1', 'test-release.ps1', 'test-scripts.ps1', 'known-components.ps1', 'native-builds.ps1', 'source-commit.ps1', 'script-tests-key.ps1') {
        $errors = $null; [void][Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot $name), [ref]$null, [ref]$errors)
        Check "$name parses" (-not $errors.Count) ($errors | Select-Object -First 1 | Out-String)
    }

    # ---- The release test updates from the newest published version ----------------------------------------------------
    . (Join-Path $PSScriptRoot 'release-fixtures.ps1')
    $tagged = Join-Path $scratch 'tagged'
    & git init -q $tagged; & git -C $tagged -c user.name=test -c user.email=test@localhost commit -q --allow-empty -m x
    foreach ($tag in 'v1.2.0-preview', 'v1.2.0-preview.2', 'v1.3.0-preview', 'not-a-version') { & git -C $tagged tag $tag }
    $real = $LatestPublishedRelease
    $LatestPublishedRelease = @{ Version = '1.2.0-preview'; ZipSha256 = '' }
    Check 'fixture older than the newest tag below the version: refused, the tag named' (Throws { Assert-LatestPublishedFixture $tagged '1.3.0-preview' } 'v1.2.0-preview.2')
    $LatestPublishedRelease = @{ Version = '1.2.0-preview.2'; ZipSha256 = '' }
    Check 'fixture of the newest tag below the version: taken' (-not (Throws { Assert-LatestPublishedFixture $tagged '1.3.0-preview' }))
    $LatestPublishedRelease = $real
    Check 'the real fixture is the newest tag below this version' (-not (Throws { Assert-LatestPublishedFixture $checkout (& (Join-Path $PSScriptRoot 'version.ps1')) }))
    Check 'a missing fixture is named with its file' ((Get-ReleaseFixtureHelp @($scratch)).Contains("DcsControl-$($real.Version)-win-x64.zip"))

    # ---- The release times of the one-time profile updates ------------------------------------------------------------
    $dated = Join-Path $scratch 'dated'; $dates = Join-Path $dated 'src/DcsVr.Core/ProfileMigrations.cs'
    & git init -q $dated
    function Add-DatedTag([string]$Tag, [string]$At) {
        $env:GIT_COMMITTER_DATE = $At; $env:GIT_AUTHOR_DATE = $At
        try { & git -C $dated -c user.name=test -c user.email=test@localhost commit -q --allow-empty -m $Tag; & git -C $dated tag $Tag } finally { Remove-Item env:GIT_COMMITTER_DATE, env:GIT_AUTHOR_DATE }
    }
    function Get-DateProblems([string]$Line, [string]$Version, [string]$Now, [switch]$Building) {
        Write-File $dates "private static readonly DateTime $Line;"
        ,@(Get-MigrationDateProblems $dated $Version ([DateTime]::Parse($Now, [Globalization.CultureInfo]::InvariantCulture, 'AdjustToUniversal, AssumeUniversal')) -Building:$Building)
    }
    Add-DatedTag 'v0.8.0-preview' '2026-12-20T10:00:00+01:00'; Add-DatedTag 'v0.8.1-preview' '2026-12-23T21:45:11+01:00'
    $after = 'Released080 = new(2026, 12, 20, 9, 0, 0, DateTimeKind.Utc), ReleasedAfter081 = new(2026, 12, 25, 0, 0, 0, DateTimeKind.Utc)'
    Check 'update dates: a tag time and one for the version being made: taken on the day' (-not (Get-DateProblems $after '0.8.2-preview' '2026-12-25T20:00:00Z' -Building).Count)
    $late = Get-DateProblems $after '0.8.2-preview' '2027-01-05T18:30:00Z' -Building
    Check 'update dates: a placeholder left behind stops the build and gets the date to write' ($late.Count -eq 1 -and $late[0].Contains('ReleasedAfter081') -and $late[0].Contains('new(2027, 1, 5, 18, 30, 0, DateTimeKind.Utc)')) "$late"
    Check 'update dates: after the build the clock no longer counts' (-not (Get-DateProblems $after '0.8.2-preview' '2027-01-05T18:30:00Z').Count)
    Check 'update dates: one not after the last tag' ("$(Get-DateProblems 'ReleasedAfter081 = new(2026, 12, 23, 20, 45, 11, DateTimeKind.Utc)' '0.8.2-preview' '2026-12-23T21:00:00Z' -Building)".Contains('is not after the tag v0.8.1-preview'))
    Check 'update dates: the version was not raised' ("$(Get-DateProblems $after '0.8.1-preview' '2026-12-25T00:00:00Z')".Contains('raise the version'))
    Check 'update dates: a released time that is not its tag''s' ("$(Get-DateProblems 'Released080 = new(2026, 12, 20, 10, 0, 0, DateTimeKind.Utc)' '0.8.2-preview' '2026-12-25T00:00:00Z')".Contains('new(2026, 12, 20, 9, 0, 0, DateTimeKind.Utc)'))
    Check 'update dates: a version without a tag' ("$(Get-DateProblems 'Released079 = new(2026, 12, 20, 9, 0, 0, DateTimeKind.Utc)' '0.8.2-preview' '2026-12-25T00:00:00Z')".Contains('v0.7.9-preview, which is no tag'))
    Check 'update dates: one that cannot be read is not passed over' ("$(Get-DateProblems 'Released080 = new(2026, 12, 20)' '0.8.2-preview' '2026-12-25T00:00:00Z')".Contains('can be read'))
    Add-DatedTag 'v0.8.2-preview' '2026-12-26T12:00:00Z'
    Check 'update dates: the release after it renames the time and takes the tag''s' ("$(Get-DateProblems $after '0.9.0-preview' '2027-02-01T00:00:00Z')".Contains('rename it Released082 and set it to new(2026, 12, 26, 12, 0, 0, DateTimeKind.Utc)'))
    Check 'update dates: this checkout''s are read, and right for the version after the last release' (-not @(Get-MigrationDateProblems $checkout '99.0.0-preview' | Where-Object { $_ -notmatch 'was released with' }).Count) "$(Get-MigrationDateProblems $checkout '99.0.0-preview')"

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
    # A slip in the table (a cell forgotten, a bare | in a cell): the row is named, not passed over.
    $rows = [IO.File]::ReadAllText($queue)
    foreach ($slip in @{ What = 'a cell too few'; Row = '| 46 | yes |'; Now = '| yes |'; Cells = 9 }, @{ What = 'a cell too many'; Row = 'a \| b'; Now = 'a | b'; Cells = 11 }) {
        Write-File (Join-Path $scratch 'slip.md') $rows.Replace($slip.Row, $slip.Now)
        Check "queue: $($slip.What) is an error that names the row" (Throws { Get-OpenReleaseBlockers (Join-Path $scratch 'slip.md') } "line 9 (Q48) has $($slip.Cells) cells, its table 10")
    }
    # The last of them in the preflight: it warns before a build for this PC, and stops one to publish.
    $slipped = Join-Path $scratch 'slipped'
    Write-File (Join-Path $slipped 'scripts/release-gates.ps1') ([IO.File]::ReadAllText((Join-Path $PSScriptRoot 'release-gates.ps1')))
    Write-File (Join-Path $slipped 'docs/MEASUREMENTS.md') ([IO.File]::ReadAllText((Join-Path $scratch 'slip.md')))
    foreach ($build in @{ What = 'warns before a build without -Sign'; Switches = @('-Developer'); State = 'WARN' }, @{ What = 'fails before a release to publish'; Switches = @(); State = 'FAIL' }) {
        $said = @(& pwsh -NoProfile -File (Join-Path $PSScriptRoot 'release-preflight.ps1') -Checkout $slipped -Stage Build -Offline -NoScriptTests @($build.Switches) 2>&1 | ForEach-Object { "$_" } | Where-Object { $_ -match '^\w+\s+queue\s' })
        Check "preflight: such a row $($build.What)" ($said.Count -eq 1 -and $said[0] -cmatch "^$($build.State) .*line 9 \(Q48\)") "$said"
    }
    Check 'queue: accepted ids' (((ConvertTo-QueueIds 'q48, Q49;Q48') -join ',') -eq 'Q48,Q49')

    # ---- Native checks that did not run ----------------------------------------------------------------------------------------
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
    Write-File (Join-Path $native 'pupil-shift/test-skips.txt') "SKIP drs_filter (ctest: skipped)`n"
    Write-File (Join-Path $native 'binaural/test-skips.txt') ''
    $gate = Get-NativeSkipProblems $native $allow
    $expected = @('pupil-shift: SKIP drs_filter', 'dcsqvcull: SKIP empty oracle fixtures', 'dcsqvcull: SKIP DLSS bench: no WARP device', 'dcsqvcull log: NO DCS INSTALL FOUND', 'dcsqvcull log: DcsQvCull tests: QV_R34_STOCK_DIR not set', 'dcsqvcull: SKIP dcs: DCS_BIN not set', 'dcsqvcull: SKIP chain fast', 'dcsqvcull: SKIP gbuffer inst', 'dcsqvcull: SKIP bbflat', 'dcs-cpu-opt: SKIP transport_route')
    foreach ($e in $expected) { Check "skips: refused '$e'" (@($gate.Problems | Where-Object { $_.StartsWith($e) }).Count -eq 1) ($gate.Problems -join ' | ') }
    Check 'skips: nothing else refused' ($gate.Problems.Count -eq $expected.Count) ($gate.Problems -join ' | ')
    Check 'skips: the allowlisted one is listed as allowed, with its reason' ($gate.Allowed.Count -eq 1 -and $gate.Allowed[0] -like '*drawShadow*(allowed: only on 2.9.32)') ($gate.Allowed -join ' | ')
    Check 'skips: every list present, none missing' ($gate.Missing.Count -eq 0)
    $clean = Join-Path $scratch 'native-clean'
    Write-File (Join-Path $clean 'dcsqvcull-release.log') "DcsQvCull tests: nothing skipped.`n"
    foreach ($name in $NativeSkipLists) { Write-File (Join-Path $clean "$name/test-skips.txt") '' }
    $cleanGate = Get-NativeSkipProblems $clean @()
    Check 'skips: a clean run has no problem' ($cleanGate.Problems.Count -eq 0 -and $cleanGate.Missing.Count -eq 0)
    $none = Get-NativeSkipProblems (Join-Path $scratch 'native-none') @()
    Check 'skips: every missing skip list is reported' ($none.Missing.Count -eq 4) ($none.Missing -join ', ')
    Write-File (Join-Path $clean 'dcsqvcull/test-skips.txt') "SKIP empty oracle fixtures: QV_EOR_FIXTURES not set (no live chain dumped yet)`n"
    Write-File (Join-Path $clean 'pupil-shift/test-skips.txt') "SKIP layer_chain_old_dlls: no pair of DLLs from before PR #46 given`n"
    $real = Get-NativeSkipProblems $clean
    Check 'skips: what a full build on the release PC prints is on the committed allowlist' ($real.Problems.Count -eq 0 -and $real.Allowed.Count -eq 2) ($real.Problems -join ' | ')
    $stamps = Get-StampSkipProblems ([ordered]@{ ofxr = 'SKIP xrfg_tray_lifecycle_tests (excluded); SKIP xrfg_nvof_cuda_smoke_tests (ctest: skipped)'; quadviews = 'none' })
    Check 'stamps: an OFXR GPU test that skipped is refused, the tray one is allowed' ($stamps.Problems.Count -eq 1 -and $stamps.Problems[0] -like 'ofxr: SKIP xrfg_nvof_cuda*' -and $stamps.Allowed.Count -eq 1 -and -not $stamps.Missing.Count) ($stamps | ConvertTo-Json -Compress)
    $stamps = Get-StampSkipProblems ([ordered]@{ ofxr = $null; quadviews = 'SKIP far depth real layer: no DLL' })
    Check 'stamps: a stamp that does not say what skipped is not a pass' ($stamps.Missing.Count -eq 1 -and $stamps.Problems.Count -eq 1)
    $suiteGate = Get-SuiteSkipProblems ('{"skipped":["Lua actual DCS parse and patch without writing: reads the real options","DLSS 5 runtime: not here"]}' | ConvertFrom-Json)
    Check 'suite: a skip outside the allowlist is a problem' ($suiteGate.Problems.Count -eq 1 -and $suiteGate.Problems[0] -like 'suite: SKIP DLSS 5 runtime*' -and $suiteGate.Allowed.Count -eq 1)

    # ---- The gate as build-release.ps1 runs it: its own lines, with -Sign, on skip lists and stamps made here --------------
    & {
        $source = (Get-Content -LiteralPath (Join-Path $PSScriptRoot 'build-release.ps1') -Raw).Replace("`r`n", "`n")
        $from = $source.IndexOf("`$buildStep = 'every native check ran'"); $to = $source.IndexOf("`n# The engine DLLs are the ones whose tests passed", [Math]::Max($from, 0))
        Check 'sign gate: its lines are found in build-release.ps1' ($from -gt 0 -and $to -gt $from)
        $block = [scriptblock]::Create($source.Substring($from, $to - $from))
        $skipText = @{}
        function Get-BuildStamp([string]$Name) { [pscustomobject]@{ Skipped = $skipText[$Name] } }
        $workspaceRoot = Join-Path $scratch 'signgate'; $lists = Join-Path $workspaceRoot 'artifacts/native'
        $Sign = $true; $AcceptDcsSkips = ''; $releaseWaivers = [Collections.Generic.List[object]]::new()
        function Reset-Lists { Remove-Item -LiteralPath $workspaceRoot -Recurse -Force -ErrorAction SilentlyContinue; foreach ($n in $NativeSkipLists) { Write-File (Join-Path $lists "$n/test-skips.txt") '' }; $skipText.ofxr = 'none'; $skipText.quadviews = 'none'; $skipText.cheeky = 'none' }
        function Get-Refusal { try { . $block 3>$null 6>$null | Out-Null; '' } catch { $_.Exception.Message } }
        Reset-Lists
        Check 'sign gate: nothing skipped, nothing missing: passes' ((Get-Refusal) -ceq '') (Get-Refusal)
        Write-File (Join-Path $lists 'pupil-shift/test-skips.txt') "SKIP layer_chain_old_dlls: no pair of DLLs from before PR #46 given`n"; $skipText.ofxr = 'SKIP xrfg_tray_lifecycle_tests (excluded)'
        Check 'sign gate: only skips of the committed allowlist: passes' ((Get-Refusal) -ceq '') (Get-Refusal)
        $cases = @(
            @{ Name = 'a component with no skip list'; Do = { Remove-Item -LiteralPath (Join-Path $lists 'binaural/test-skips.txt') }; Says = '1 native check(s) did not run:', 'not recorded: artifacts/native/binaural/test-skips.txt' }
            @{ Name = 'no skip list at all'; Do = { Remove-Item -LiteralPath $lists -Recurse -Force }; Says = , '4 native check(s) did not run:' }
            @{ Name = 'a stamp that does not say what skipped'; Do = { $skipText.quadviews = $null }; Says = '1 native check(s) did not run:', 'not recorded: the skipped tests in the quadviews build stamp' }
            @{ Name = 'a native skip that is not on the list'; Do = { Write-File (Join-Path $lists 'dcsqvcull/test-skips.txt') "SKIP made up check: no reason`n" }; Says = '1 native check(s) did not run:', 'dcsqvcull: SKIP made up check' }
            @{ Name = 'a stamp skip that is not on the list'; Do = { $skipText.ofxr = 'SKIP xrfg_made_up_tests (ctest: skipped)' }; Says = '1 native check(s) did not run:', 'ofxr: SKIP xrfg_made_up_tests' }
            @{ Name = 'no DCS install'; Do = { Write-File (Join-Path $lists 'dcsqvcull-release.log') "WARNING: NO DCS INSTALL FOUND: x`n" }; Says = '1 native check(s) did not run:', 'NO DCS INSTALL FOUND' }
        )
        foreach ($case in $cases) {
            Reset-Lists; . $case.Do; $said = Get-Refusal
            Check "sign gate: $($case.Name): refused, named and counted" (-not @($case.Says | Where-Object { -not $said.Contains($_) }).Count) $said
        }
        Check 'sign gate: a gate without a result is an error, not a pass' ((Throws { Join-SkipProblems @($null, $cleanGate) } 'no result') -and (Throws { Join-SkipProblems @() } 'no result'))
        # The same sum on ONE result (release-preflight.ps1, upload-release.ps1) has no empty entry: nothing to change there.
        $one = Get-StampSkipProblems ([ordered]@{ ofxr = 'none'; quadviews = 'none' })
        Check 'sign gate: one empty result has no problem, as the preflight and the upload add it up' ((@($one.Problems) + @($one.Missing | ForEach-Object { "not recorded: $_" })).Count -eq 0)
    }

    # An engine test that leaves a check out says so with QvSkip (a SKIP line, which the gate reads), never in words of its own.
    $quiet = @(Get-ChildItem -Path (Join-Path $checkout 'native/dcsqvcull/test/*') -Include '*.h', 'test_main.cpp' -File | Select-String -CaseSensitive -Pattern 'printf\("[^"]*(skipped|not checked|no [A-Za-z0-9 ]*device)\)?\\n"' |
        Where-Object { $_.Line -cnotmatch 'SKIP|%[a-z]*[dux]' } | ForEach-Object { "$($_.Filename):$($_.LineNumber)" })
    Check 'engine tests: every skipped check prints a SKIP line' (-not $quiet.Count) ($quiet -join ', ')

    # ---- test-cache.ps1: skips read from a test run, partial runs refused ----------------------------------------------
    & {
        . (Join-Path $PSScriptRoot 'test-cache.ps1')
        $lines = @('      Start  5: drs_filter', ' 5/12 Test  #5: drs_filter .......................***Skipped   0.01 sec', ' 6/12 Test  #6: smoke ..........   Passed    0.30 sec', '7: SKIP: the bundled set is not generated yet', '8:     SKIPPED (PC busy: 40 % load): p99', '9: SKIP x: y', '9: SKIP x: y')
        $got = @(Get-TestSkips $lines)
        Check 'test skips: ctest''s and the programs'' lines, once each, not the busy-PC retries' (($got -join '|') -ceq 'SKIP drs_filter (ctest: skipped)|SKIP: the bundled set is not generated yet|SKIP x: y') ($got -join '|')
        $lists = Join-Path $scratch 'lists'; New-Item -ItemType Directory -Path $lists | Out-Null
        Save-TestSkips $lists @('ok')
        Check 'test skips: an empty list says the tests ran' ((Test-Path -LiteralPath (Join-Path $lists 'test-skips.txt')) -and -not (Get-Content -LiteralPath (Join-Path $lists 'test-skips.txt') -Raw))
        Save-TestSkips $lists @('SKIP a') 3>$null; Save-TestSkips $lists @('SKIP b') -Append 3>$null
        Check 'test skips: -Append keeps the first phase''s' (((Get-Content -LiteralPath (Join-Path $lists 'test-skips.txt')) -join '|') -eq 'SKIP a|SKIP b')
        $saved = @{}; foreach ($name in 'QV_SHARD', 'QV_DLSS_ONLY', 'PUPIL_X_ONLY', 'QV_SF_STRESS', 'QV_ML_PERF') { $saved[$name] = [Environment]::GetEnvironmentVariable($name); Remove-Item "env:$name" -ErrorAction SilentlyContinue }
        try {
            Check 'partial run: a clean shell passes' (-not (Throws { Assert-FullTestRun 'X' -Timing })) (@(Get-TestSubsetVariables -Timing) -join ', ')
            foreach ($name in 'QV_SHARD', 'QV_DLSS_ONLY', 'PUPIL_X_ONLY', 'QV_SF_STRESS') {
                [Environment]::SetEnvironmentVariable($name, '1')
                Check "partial run: $name is refused" (Throws { Assert-FullTestRun 'X' } $name)
                Remove-Item "env:$name"
            }
            $env:QV_ML_PERF = '1'
            Check 'partial run: a timing switch stops a release, not a timing build' ((Throws { Assert-FullTestRun 'X' -Timing } 'QV_ML_PERF') -and -not (Throws { Assert-FullTestRun 'X' }))
            Remove-Item env:QV_ML_PERF
            # The real build scripts, with a subset variable set: each stops before it compiles or tests anything.
            $env:QV_DLSS_ONLY = '1'
            foreach ($name in 'build-dcsqvcull.ps1', 'build-pupil-shift.ps1', 'build-binaural.ps1') {
                $said = (& pwsh -NoProfile -File (Join-Path $PSScriptRoot $name) *>&1 | Out-String)
                Check "partial run: $name refuses it" ($LASTEXITCODE -ne 0 -and $said.Contains('QV_DLSS_ONLY')) $said
            }
        } finally { foreach ($name in $saved.Keys) { if ($null -ne $saved[$name]) { Set-Item "env:$name" $saved[$name] } else { Remove-Item "env:$name" -ErrorAction SilentlyContinue } } }
    }
    # A suite whose tests were not registered must not pass: ctest exits 0 on "No tests were found" without the switch.
    $bare = @(foreach ($file in Get-ChildItem -LiteralPath $PSScriptRoot -Filter 'build-*.ps1' -File) {
        Select-String -LiteralPath $file.FullName -Pattern '^\s*[^#\s].*\bctest --test-dir' | Where-Object { $_.Line -notmatch '--no-tests=error|--show-only' } | ForEach-Object { "$($file.Name):$($_.LineNumber)" } })
    Check 'ctest: every call has --no-tests=error' ($bare.Count -eq 0) ($bare -join ', ')

    # ---- Binaural: which program's timing is measured again --------------------------------------------------------------
    $binauralText = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'build-binaural.ps1') -Raw
    $binauralAst = [Management.Automation.Language.Parser]::ParseInput($binauralText, [ref]$null, [ref]$null)
    . ([scriptblock]::Create(($binauralAst.FindAll({ param($n) $n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'Get-BusySkippedTests' }, $true) | Select-Object -First 1).Extent.Text))
    $skipMark = 'SKIPPED (PC busy'
    $busyLines = @('    Start 2: binaural_core', '2: A12 ok', '    Start 4: binaural_room', '4:     SKIPPED (PC busy: 61 % load from other programs): room, 48 voices over its time limit')
    Check 'binaural: a busy skip of the room test names the room test, not the core one' ((@(Get-BusySkippedTests $busyLines) -join ',') -eq 'binaural_room') (@(Get-BusySkippedTests $busyLines) -join ',')
    Check 'binaural: a busy skip of no known test is not a pass' ((@(Get-BusySkippedTests @('SKIPPED (PC busy: 61 %)')) -join ',') -eq '?')
    Check 'binaural: each has its own re-run' ($binauralText.Contains("binaural_core = @('binaural_core_test.exe', '--real-time')") -and $binauralText.Contains("binaural_room = @('binaural_room_test.exe', '--cpu')"))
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
    Write-File (Join-Path $ws 'native/ofxr/source/a.cpp') 'fake'
    $dll = Join-Path $ws 'artifacts/native/ofxr-djules75/XR_APILAYER_XRFrameBridge_diagnostic.dll'
    Write-File $dll 'dll one'
    . (Join-Path $ws 'scripts/build-stamp.ps1')
    function Get-BuildToolset { 'test toolset' }  # no compiler in the scratch checkout
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'layer-source.ps1') -Destination (Join-Path $ws 'scripts')
    Check 'stamp: none without Start-BuildStamp' (Throws { Save-BuildStamp 'ofxr' -Retries 'none' } 'did not call Start-BuildStamp')
    Start-BuildStamp 'ofxr'
    Check 'stamp: no full one without the pinned checkout' (Throws { Save-BuildStamp 'ofxr' -Retries 'none' } 'no OFXR checkout')
    $drift = @(); function Get-BuildStampDrift { $drift }  # from here on the checkout says what the test wants
    $drift = @('different: src/a.cpp')
    Check 'stamp: no full one when the checkout differs from the sources' ((Throws { Save-BuildStamp 'ofxr' -Retries 'none' } 'different: src/a.cpp') -and -not (Test-Path -LiteralPath (Get-BuildStampPath 'ofxr')))
    Save-BuildStamp 'ofxr' -LocalOnly 'a try' 6>$null
    Check 'stamp: a local-only one says so and is written' ((Get-BuildStamp 'ofxr').LocalOnly -like '*a try')
    $drift = @()
    Write-File (Join-Path $ws 'native/ofxr/source/a.cpp') 'changed while the build ran'
    Save-BuildStamp 'ofxr' -Retries 'none'
    Check 'stamp: a source changed during the build leaves an old stamp' (Throws { Assert-BuildStampCurrent 'ofxr' } 'older than its sources')
    Start-BuildStamp 'ofxr'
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
    Check 'stamp: without -Skipped the stamp does not say (the release refuses it)' ($null -eq (Get-BuildStamp 'ofxr').Skipped)
    Save-BuildStamp 'ofxr' -Retries 'none' -Skipped 'SKIP a (ctest: skipped); SKIP b'
    Check 'stamp: the skipped tests are listed, and the stamp stays readable' ((Get-BuildStamp 'ofxr').Skipped -eq 'SKIP a (ctest: skipped); SKIP b' -and -not (Get-BuildStamp 'ofxr').LocalOnly)
    # Cheeky: what its tests skipped is asked for as for the other two.
    foreach ($one in $BuildStampInputs.cheeky) { Write-File (Join-Path $ws $(if ($one -match '\.\w+$') { $one } else { "$one/a.cpp" })) 'fake' }
    Start-BuildStamp 'cheeky'; Save-BuildStamp 'cheeky' 3>$null
    $cheekySkips = { Join-SkipProblems @(Get-StampSkipProblems ([ordered]@{ cheeky = (Get-BuildStamp 'cheeky').Skipped })) }
    Check 'cheeky: a stamp that does not say what was skipped is a problem' (@(& $cheekySkips).Count -eq 1 -and "$(& $cheekySkips)" -match 'not recorded')
    Save-BuildStamp 'cheeky' -Skipped 'SKIP DcsObserver-near-block-low (ctest: skipped); SKIP CheekyOverlay-dx12-hdr10 (excluded)' 3>$null
    Check 'cheeky: a skipped test is a problem, the overlay tests are allowed' ((@(& $cheekySkips) -join '|') -eq 'cheeky: SKIP DcsObserver-near-block-low (ctest: skipped)') (@(& $cheekySkips) -join '|')
    foreach ($asks in 'build-release.ps1', 'release-preflight.ps1') {
        $asked = [regex]::Match((Get-Content -LiteralPath (Join-Path $PSScriptRoot $asks) -Raw), 'Get-StampSkipProblems \(\[ordered\]@\{([^}]*)\}').Groups[1].Value
        Check "${asks}: asks for the skips of every component built from a checkout" (-not @($BuildStampLayers.Keys | Where-Object { $asked -notmatch "$_ = \(Get-BuildStamp '$_'\)\.Skipped" }).Count) $asked
    }
    $cheekyText = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'build-upstream.ps1') -Raw
    Check 'cheeky: the build stamps its skips, a cached pass those of that pass' ($cheekyText.Contains("Save-BuildStamp 'cheeky' -Skipped `$notRun") -and $cheekyText.Contains("Save-BuildStamp 'cheeky' -Skipped (Get-Content -LiteralPath `$skipRecord -Raw).Trim()") -and ([regex]::Matches($cheekyText, "Save-BuildStamp 'cheeky'")).Count -eq 2)
    foreach ($builds in $BuildStampScripts.Values) {
        $buildText = Get-Content -LiteralPath (Join-Path (Split-Path $PSScriptRoot) ($builds -split ' ')[0]) -Raw
        Check "${builds}: takes the fingerprint before it compiles" ($buildText.IndexOf('Start-BuildStamp ') -gt 0 -and $buildText.IndexOf('Start-BuildStamp ') -lt [regex]::Match($buildText, 'cmake --build \$(nativeBuild|forkBuild|build)|\) msbuild ').Index)
    }
    # Quad Views: a test added after the build makes its stamp old.
    foreach ($one in $BuildStampInputs.quadviews) { if ($one -like '*.ps1') { Write-File (Join-Path $ws $one) '# fake' } else { Write-File (Join-Path $ws "$one/a.cpp") 'fake' } }
    $quadBefore = Get-BuildInputsFingerprint 'quadviews'
    Write-File (Join-Path $ws 'tests/quadviews-live/b.cpp') 'a new test'
    Check 'stamp: a new Quad Views test is an input of its stamp' ((Get-BuildInputsFingerprint 'quadviews') -ne $quadBefore)
    $quadBefore = Get-BuildInputsFingerprint 'quadviews'
    Write-File (Join-Path $ws 'native/quadviews/HISTORY.md') 'a new wording'
    Check 'stamp: a document is no input' ((Get-BuildInputsFingerprint 'quadviews') -eq $quadBefore)
    # Every test folder build-quadviews.ps1 compiles is one of those inputs.
    $quadTests = @([regex]::Matches((Get-Content -LiteralPath (Join-Path $PSScriptRoot 'build-quadviews.ps1') -Raw), "Source = '(tests/[\w-]+)'") | ForEach-Object { $_.Groups[1].Value } | Select-Object -Unique)
    $unstamped = @($quadTests | Where-Object { $BuildStampInputs.quadviews -notcontains $_ })
    Check 'stamp: every test build-quadviews.ps1 runs is an input of its stamp' ($quadTests.Count -ge 8 -and -not $unstamped.Count) "$($quadTests.Count) found, not in the stamp: $($unstamped -join ', ')"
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
    Start-BuildStamp 'ofxr'; Save-BuildStamp 'ofxr' -Retries 'none' 3>$null
    Check 'stamp: a DLL missing at stamp time is not vouched for' (Throws { Assert-BuildStampCurrent 'ofxr' -RequireOutputHashes } 'rebuild needed')
    Check 'stamp: the real Cheeky inputs line is unchanged' ((Get-Content -LiteralPath (Join-Path $PSScriptRoot 'build-stamp.ps1') -Raw).Contains("cheeky    = @('scripts/build-upstream.ps1', 'scripts/cheeky-source.ps1', 'scripts/layer-source.ps1', 'scripts/cheeky-stereo-runtime.py', 'native/cheeky/source')"))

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
    Check 'ofxr: the pass stamp and outcome carry the retries' ($ofxrText.Contains("Save-BuildStamp 'ofxr' -Retries `$pacingRetries") -and $ofxrText.Contains('Save-OfxrTestOutcome "passed; retries: $pacingRetries; skipped: $notRun"'))
    Check 'ofxr: a cache hit re-stamps the recorded retries and skips; any older record runs the tests' ($ofxrText.Contains("Save-BuildStamp 'ofxr' -Retries `$recordedRetries -Skipped `$recordedSkips") -and $ofxrText.Contains("-match '^passed; retries: (.+); skipped: (.+)$'"))
    Check 'ofxr: both phases run what has no recorded pass; DCSC_FORCE_TESTS=1 forgets the record' (([regex]::Matches($ofxrText, "= Invoke-OwedTests '(first|second) phase'")).Count -eq 2 -and $ofxrText.Contains("if (`$env:DCSC_FORCE_TESTS -eq '1') { Clear-CtestRecord `$testRecord }"))
    $unprovenAt = $ofxrText.IndexOf('if ($unproven.Count) { throw')
    Check 'ofxr: no full stamp while a test has no recorded pass; the retries are those of the record' ($unprovenAt -gt 0 -and $unprovenAt -lt $ofxrText.LastIndexOf("Save-BuildStamp 'ofxr' -Retries `$pacingRetries") -and $ofxrText.Contains('$pacingRetries = Format-PacingRetries @(Get-CtestLatePasses $testInputs $recorded)'))

    # ---- build-release.ps1: the gates are wired, each with its recorded override ---------------------------------------
    $release = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'build-release.ps1') -Raw
    Check 'build-release: stamps need DLL hashes with -Sign' ($release.Contains('Assert-BuildStampCurrent $component -AllowLocalOnly:$LocalOnly -RequireOutputHashes:$Sign'))
    Check 'build-release: every stamped DLL is copied through Copy-StampedOutput' (([regex]::Matches($release, 'Copy-StampedOutput ''(cheeky|ofxr|quadviews|dcsqvcull)''')).Count -eq 5)
    Check 'build-release: retries refused with -Sign unless -AcceptOfxrRetries, which is recorded' ($release.Contains("New-ReleaseWaiver 'ofxr-retries' `$AcceptOfxrRetries") -and $release.Contains('elseif ($Sign) { throw "$retryWhy'))
    Check 'build-release: skips refused with -Sign unless -AcceptDcsSkips, which is recorded' ($release.Contains("New-ReleaseWaiver 'dcs-skips' `$AcceptDcsSkips") -and $release.Contains('elseif ($Sign) { throw "$skipWhy'))
    Check 'build-release: the waivers go into the build record' ($release.Contains('waivers = @($releaseWaivers)'))
    $gateAt = $release.IndexOf('Get-NativeSkipProblems'); $waitAt = $release.LastIndexOf('Complete-NativeSuites $nativeBuilds'); $zipAt = $release.IndexOf('[IO.Compression.ZipFile]::CreateFromDirectory')
    Check 'build-release: the skip gate runs after every native build and before packaging' ($waitAt -gt 0 -and $gateAt -gt $waitAt -and $gateAt -lt $zipAt)
    # The start of a signed build, run in a small checkout with stand-ins for the steps: the known components, the script
    # tests, and only then the last package is deleted and the builds start (the steps themselves: test-known-components.ps1,
    # test-native-suites.ps1). The launcher's stand-in ends it there.
    $signed = Join-Path $scratch 'signed'; $noted = Join-Path $scratch 'signed.txt'
    foreach ($name in 'build-release.ps1', 'source-commit.ps1', 'release-gates.ps1', 'native-builds.ps1', 'release-version.ps1', 'version.ps1') { Write-File (Join-Path $signed "scripts/$name") ([IO.File]::ReadAllText((Join-Path $PSScriptRoot $name))) }
    foreach ($name in 'release-preflight', 'known-components', 'test-scripts', 'build-dcsqvcull', 'build-dcs-cpu-opt', 'build-pupil-shift', 'build-launcher', 'check-contracts') {
        Write-File (Join-Path $signed "scripts/$name.ps1") "for (`$i = 0; `$i -lt 50; `$i++) { try { [IO.File]::AppendAllText('$noted', `"$name `$args kind=`$(`$env:DCSC_BUILD_KIND) force=`$(`$env:DCSC_FORCE_TESTS)``n`"); break } catch { Start-Sleep -Milliseconds 20 } }`n`$told = '$scratch/signed-$name.exit'; if (Test-Path -LiteralPath `$told) { exit [int](Get-Content -LiteralPath `$told) }`n$(if ($name -eq 'build-launcher') { "while (@(Get-Content -LiteralPath '$noted' | Where-Object { `$_ -match '^build-(dcs|pupil)' }).Count -lt 3) { Start-Sleep -Milliseconds 100 }; throw 'the test ends here'" } else { '$global:LASTEXITCODE = 0' })"
    }
    Write-File (Join-Path $signed 'Directory.Build.props') '<Project><PropertyGroup><VersionPrefix>9.9.9</VersionPrefix></PropertyGroup></Project>'
    Write-File (Join-Path $signed '.gitignore') "artifacts/`n"
    foreach ($name in 'sadie2_ku100.dcshrtf', 'SADIE_II_LICENSE.txt', 'NOTICE') { Write-File (Join-Path $signed "native/binaural/data/$name") 'x' }
    & git init -q $signed; & git -C $signed config core.autocrlf false; & git -C $signed add -A; & git -C $signed -c user.name=test -c user.email=test@localhost commit -q -m x
    $lastPackage = Join-Path $signed 'artifacts/release/DcsControl-9.9.9-win-x64/old.txt'
    $signedBuild = { param([string[]]$Arguments)
        Remove-Item -LiteralPath $noted -Force -ErrorAction SilentlyContinue; Write-File $lastPackage 'x'
        $home0 = $env:USERPROFILE; $skip0 = $env:DCSC_SKIP_TIMING_TESTS; $env:USERPROFILE = $scratch; Remove-Item env:DCSC_SKIP_TIMING_TESTS -ErrorAction SilentlyContinue  # reads no DCS settings of this PC
        try { $script:said = @(& pwsh -NoProfile -File (Join-Path $signed 'scripts/build-release.ps1') @Arguments 2>&1 | ForEach-Object { "$_" }) -join "`n" } finally { $env:USERPROFILE = $home0; if ($skip0) { $env:DCSC_SKIP_TIMING_TESTS = $skip0 } }
        $script:calls = @(Get-Content -LiteralPath $noted); ($calls | ForEach-Object { ($_ -split ' ')[0] }) -join ' '
    }
    $kept = { Test-Path -LiteralPath $lastPackage }
    [IO.File]::WriteAllText("$scratch/signed-known-components.exit", '3')
    Check 'signed build: new known components stop it before the script tests, the last package stays' ((& $signedBuild @('-Sign')) -eq 'release-preflight known-components' -and (& $kept) -and $said.Contains('RELEASE BUILD: FAIL (KnownComponents.txt)') -and $said.Contains('Commit that file')) "$calls $said"
    [IO.File]::WriteAllText("$scratch/signed-known-components.exit", '1')
    Check 'signed build: files that do not compile stop it too, and it does not say "commit"' ((& $signedBuild @('-Sign')) -eq 'release-preflight known-components' -and (& $kept) -and $said.Contains('RELEASE BUILD: FAIL (KnownComponents.txt)') -and -not $said.Contains('Commit that file')) "$calls $said"
    Check 'signed build: the lines it asks for are labelled with the version' ($calls[1] -match '^known-components .*-Label 9\.9\.9( |$)') "$calls"
    Remove-Item -LiteralPath "$scratch/signed-known-components.exit"; [IO.File]::WriteAllText("$scratch/signed-test-scripts.exit", '1')
    Check 'signed build: a failed script test stops it, the last package stays' ((& $signedBuild @('-Sign')) -eq 'release-preflight known-components test-scripts' -and (& $kept) -and $said.Contains('RELEASE BUILD: FAIL (script tests)')) "$calls $said"
    Remove-Item -LiteralPath "$scratch/signed-test-scripts.exit"
    $order = & $signedBuild @('-Sign'); $native = @($calls | Where-Object { $_ -match '^build-(dcs|pupil)' })
    Check 'signed build: then the old package goes and the three builds start' ($order.StartsWith('release-preflight known-components test-scripts check-contracts ') -and $native.Count -eq 3 -and -not (& $kept) -and $said.Contains('the test ends here')) "$calls $said"
    Check 'signed build: they know it is a release and are not forced' (-not @($native | Where-Object { $_ -notmatch 'kind=release force=$' }).Count) ($native -join ' | ')
    [void](& $signedBuild @('-Sign', '-ForceTests'))
    Check 'signed build: -ForceTests forces them' (-not @($calls | Where-Object { $_ -match '^build-(dcs|pupil)' -and $_ -notmatch 'kind=release force=1$' }).Count) ($calls -join ' | ')
    $order = & $signedBuild @('-LocalOnly')
    Check 'local-only build: neither step, and its builds know it' ($order -notmatch 'known-components|test-scripts' -and @($calls | Where-Object { $_ -match '^build-(dcs|pupil).* kind=local-only force=$' }).Count -eq 3) ($calls -join ' | ')
    $order = @(foreach ($call in 'Start-NativeSuites $nativeRun', '& $dotnet publish', 'Complete-NativeSuites $nativeBuilds') { $release.IndexOf($call) })
    Check 'build-release: the app is published beside the first builds, before the timing tests' ($order[0] -gt 0 -and $order[1] -gt $order[0] -and $order[2] -gt $order[1]) ($order -join ' ')
    # On the packaged files it writes what is new and returns it.
    $knownList = Join-Path $scratch 'KnownComponents.txt'
    Write-File $knownList ("$('1' * 64) dcsqvcull/DcsQvCull.dll (9.9.8)`n")
    Check 'known components: nothing new, nothing written' (-not @(Add-KnownComponents $knownList @(@{ Name = 'dcsqvcull/DcsQvCull.dll'; Hash = '1' * 64 }) '9.9.9').Count -and @(Get-Content -LiteralPath $knownList).Count -eq 1)
    $added = @(Add-KnownComponents $knownList @(@{ Name = 'dcsqvcull/DcsQvCull.dll'; Hash = '2' * 64 }, @{ Name = 'ofxr/x.dll'; Hash = '3' * 64 }, @{ Name = 'cheeky/dxgi.dll'; Hash = '4' * 64 }, @{ Name = 'cheeky-focus/dxgi.dll'; Hash = '4' * 64 }) '9.9.9')
    Check 'known components: a new hash is written once and returned; a component of another folder is not' (($added -join '|') -eq "$('2' * 64) dcsqvcull/DcsQvCull.dll (9.9.9)|$('4' * 64) cheeky/dxgi.dll (9.9.9)" -and ((Get-Content -LiteralPath $knownList)[1..2] -join '|') -eq ($added -join '|')) ($added -join '|')
    # The same step on the packaged files, as build-release.ps1 has it: a file the early step does not name is written, and a
    # signed build stops there, before the ZIP and the signatures. Its own lines, on a small package.
    & {
        $source = $release.Replace("`r`n", "`n")
        $from = $source.IndexOf("`n# Again on the packaged files"); $to = $source.IndexOf("`n`$buildStep = 'ZIP, setup and signatures'"); $zip = $source.IndexOf('[IO.Compression.ZipFile]::CreateFromDirectory($releaseRoot'); $sign = $source.IndexOf("'sign-release.ps1') -Files")
        Check 'known components, packaged files: the step comes before the ZIP and the signing' ($from -gt 0 -and $to -gt $from -and $zip -gt $to -and $sign -gt $zip) "$from $to $zip $sign"
        $step = [scriptblock]::Create($source.Substring($from, $to - $from))
        $payloadRoot = Join-Path $scratch 'packaged'; $knownList = Join-Path $scratch 'KnownPackaged.txt'
        Write-File (Join-Path $payloadRoot 'components/dcsqvcull/DcsQvCull.dll.sha256') "$('5' * 64)`n"; Write-File (Join-Path $payloadRoot 'components/cheeky/dxgi.dll.sha256') "$('6' * 64)`n"
        $labelLine = @($source -split "`n" | Where-Object { $_.StartsWith('$knownLabel = ') })
        function Get-DeveloperLabel { 'dev 0123abc' }
        function Invoke-Step([bool]$Sign) {
            Write-File $knownList "$('5' * 64) dcsqvcull/DcsQvCull.dll (9.9.8)`n"
            . ([scriptblock]::Create($labelLine[0].Replace('$PSScriptRoot', "'$(Join-Path $signed 'scripts')'")))
            try { . $step 3>$null | Out-Null; '' } catch { $_.Exception.Message }
        }
        $said = Invoke-Step $true; $line = @(Get-Content -LiteralPath $knownList)
        Check 'known components, packaged files: a signed build writes the new line with its version, then stops' ($said.Contains('1 new component hash(es) were added') -and $said.Contains('nothing was signed') -and $line.Count -eq 2 -and $line[1] -eq "$('6' * 64) cheeky/dxgi.dll (9.9.9)") "$said / $($line -join '|')"
        $said = Invoke-Step $false; $line = @(Get-Content -LiteralPath $knownList)
        Check 'known components, packaged files: any other build writes it as a developer build and goes on' ($said -eq '' -and $line.Count -eq 2 -and $line[1] -eq "$('6' * 64) cheeky/dxgi.dll (dev 0123abc)") "$said / $($line -join '|')"
    }
    $testRelease = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'test-release.ps1') -Raw
    Check 'test-release: the DLSS 5 cases run with -Publish alone and are recorded' ($testRelease.Contains('if($neuralFile){@{id=$presetId;neural=$true}}') -and $testRelease.Contains("'DcsControl/runtimes/nvngx_dlssnr.dll'") -and $testRelease.Contains('-NeuralCases $result.neuralDeploymentCases'))
    $preflight = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'release-preflight.ps1') -Raw
    Check 'preflight: it runs the script tests, but for a developer build and for build-release.ps1, which runs them itself' ($preflight.Contains("if (`$forBuild -and -not `$Developer -and -not `$NoScriptTests) {") -and $preflight.Contains("'test-scripts.ps1') -Cached") -and
        [regex]::Matches($release, '-NoScriptTests').Count -eq 1)

    # ---- upload-release.ps1: the Retest queue and the waiver record, on a fixture release -----------------------------
    $version = & (Join-Path $PSScriptRoot 'version.ps1')
    $folder = Join-Path $scratch 'release'
    foreach ($name in "DcsControl-$version-Setup.exe", "DcsControl-$version-win-x64.zip") { foreach ($side in '', '.sha256', '.sig') { Write-File (Join-Path $folder ($name + $side)) "fixture $name$side" } }
    foreach ($side in '', '.sha256') { Write-File (Join-Path $folder "DcsControl-$version-sources.zip$side") "fixture sources$side" }
    # The ZIP has the two files the flight matrix is tied to; no unpacked folder next to it.
    $inner = Join-Path $scratch "zip/DcsControl-$version-win-x64"
    Write-File (Join-Path $inner 'files/DcsVr.Core.dll') 'core'; Write-File (Join-Path $inner 'files/components/dcsqvcull/DcsQvCullPayload.dll') 'payload'
    $releaseZip = Join-Path $folder "DcsControl-$version-win-x64.zip"; Remove-Item -LiteralPath $releaseZip
    [IO.Compression.ZipFile]::CreateFromDirectory($inner, $releaseZip, [IO.Compression.CompressionLevel]::Fastest, $true)
    $coreSha = (Get-FileHash -LiteralPath (Join-Path $inner 'files/DcsVr.Core.dll')).Hash.ToLowerInvariant(); $payloadSha = (Get-FileHash -LiteralPath (Join-Path $inner 'files/components/dcsqvcull/DcsQvCullPayload.dll')).Hash.ToLowerInvariant()
    $sha = { param($n) (Get-FileHash -LiteralPath (Join-Path $folder $n) -Algorithm SHA256).Hash.ToLowerInvariant() }
    $buildRecord = Join-Path $folder "DcsControl-$version-build.json"
    $writeBuilt = { [ordered]@{ version = $version; signedRelease = $true; interfaceNeural = $InterfaceNeural; zipSha256 = (& $sha "DcsControl-$version-win-x64.zip"); setupSha256 = (& $sha "DcsControl-$version-Setup.exe")
        waivers = @([ordered]@{ kind = 'dcs-skips'; reason = 'fixture build waiver'; detail = 'x'; stage = 'build'; by = 'test'; date = '2026-12-13 10:00:00 +01:00' }) } | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $buildRecord -Encoding utf8 }
    $InterfaceNeural = $true; & $writeBuilt
    $commit = 'a' * 40
    $suite = Join-Path $scratch 'suite.json'; Write-File $suite '{"total":2,"passed":2,"failed":[],"requireAll":false,"skipped":[]}'
    $notes = Join-Path $scratch 'notes.md'; Write-File $notes "# $($version -replace '-', ' ')`n"
    $scenes = @((Get-Content -LiteralPath (Join-Path $checkout 'tools/release-matrix/matrix.json') -Raw | ConvertFrom-Json).scenes | ForEach-Object { [string]$_.id })
    # One matrix run: what the gate reads of results.json and GATE.json, all good unless -Run or -Gate change it.
    function New-MatrixRun([string]$Name, [hashtable]$Run = @{}, [hashtable]$Gate = @{}) {
        $package = [ordered]@{ cliVersion = "DCS Control $version"; coreSha256 = $coreSha; payloadSha256 = $payloadSha; payloadFrom = 'installed by the package' }
        $flown = $scenes
        foreach ($key in $Run.Keys) { if ($key -eq 'scenes') { $flown = $Run.scenes } else { $package[$key] = $Run[$key] } }
        $results = [ordered]@{ schema = 1; partial = $false; created = '2026-12-13T10:00:00'; package = $package; scenes = @($flown | ForEach-Object { @{ id = $_; status = 'ok' } }) }
        $baseline = [ordered]@{ label = 'previous'; partial = $false; scenes = $scenes }; $verdict = 'pass'
        foreach ($key in $Gate.Keys) { if ($key -eq 'verdict') { $verdict = $Gate.verdict } elseif ($null -eq $Gate[$key]) { $baseline.Remove($key) } else { $baseline[$key] = $Gate[$key] } }
        $path = Join-Path $scratch "matrix/$Name/results.json"
        Write-File $path ($results | ConvertTo-Json -Depth 5); Write-File (Join-Path $scratch "matrix/$Name/GATE.json") ([ordered]@{ verdict = $verdict; flags = 0; baseline = $baseline } | ConvertTo-Json -Depth 5)
        $path
    }
    $passRun = New-MatrixRun 'pass'
    $github = { param($n, $q) $p = Join-Path $scratch $n; ([ordered]@{ releases = @(@{ tagName = "v$version"; isDraft = $true }); assets = @{}; localTags = @{ "v$version" = $commit }; remoteTags = @{ "v$version" = $commit } } + $(if ($q) { @{ retestQueue = $q } } else { @{} })) | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $p -Encoding utf8; $p }
    $ghQueue = & $github 'gh-queue.json' $queue
    $ghNoQueue = & $github 'gh-noqueue.json' $null
    $upload = Join-Path $PSScriptRoot 'upload-release.ps1'
    function Invoke-Upload([string[]]$UploadArgs, [string]$Matrix = $passRun) {
        $out = & pwsh -NoProfile -File $upload -ReleaseFolder $folder -ReleaseNotes $notes -MatrixResults $Matrix @UploadArgs *>&1 | ForEach-Object { "$_" }
        $exit = $LASTEXITCODE  # an error is printed wrapped, coloured and with a margin: read as one line
        [pscustomobject]@{ Exit = $exit; Output = (($out -join "`n") -replace "\e\[[\d;]*m", '' -replace '\s*\n\s*\|\s*', ' ') }
    }
    function Save-Tested([string]$SuiteFile, [int]$Cases) { & pwsh -NoProfile -File $upload -ReleaseFolder $folder -RecordTested -Commit $commit -ManifestCommit $commit -SuiteResult $SuiteFile -NeuralCases $Cases *> $null }
    # What the flight matrix must have flown and measured; each was a pass, or a warning.
    Save-Tested $suite 2
    $r = Invoke-Upload @('-CheckOnly')
    Check 'matrix: the published files flown over every scene pass' ($r.Exit -eq 0 -and $r.Output.Contains('Release flight matrix passed')) $r.Output
    foreach ($case in @(
        @{ Name = 'three-scenes'; Run = @{ scenes = @($scenes | Select-Object -First 3) }; Says = "did not measure $($scenes[-1])" }
        @{ Name = 'another-core'; Run = @{ coreSha256 = 'e' * 64 }; Says = 'flew another build' }
        @{ Name = 'another-payload'; Run = @{ payloadSha256 = 'e' * 64 }; Says = 'flew another engine payload' }
        @{ Name = 'no-core-hash'; Run = @{ coreSha256 = $null }; Says = 'names no DcsVr.Core.dll hash' }
        @{ Name = 'no-payload-hash'; Run = @{ payloadSha256 = $null }; Says = 'names no DcsQvCullPayload.dll hash' }
        @{ Name = 'payload-origin-unknown'; Run = @{ payloadFrom = $null }; Says = 'did not install' }
        @{ Name = 'baseline-one-scene'; Gate = @{ scenes = @($scenes[0]); partial = $true }; Says = 'is incomplete (missing: ' }
        @{ Name = 'baseline-scenes-unknown'; Gate = @{ scenes = $null; partial = $null }; Says = 'an older GATE.json' })) {
        $path = New-MatrixRun $case.Name $(if ($case.Run) { $case.Run } else { @{} }) $(if ($case.Gate) { $case.Gate } else { @{} })
        $r = Invoke-Upload @('-CheckOnly') $path
        Check "matrix: $($case.Name) stops the upload" ($r.Exit -ne 0 -and $r.Output.Contains($case.Says)) $r.Output
        $r = Invoke-Upload @('-CheckOnly', '-MatrixWaiver', 'fixture') $path
        Check "matrix: $($case.Name) passes with -MatrixWaiver, said" ($r.Exit -eq 0 -and $r.Output.Contains('Waived (fixture)')) $r.Output
    }
    # What the release test must have run.
    $skipSuite = Join-Path $scratch 'suite-skip.json'
    Write-File $skipSuite '{"total":2,"passed":1,"failed":[],"requireAll":false,"skipped":[{"test":"DLSS 5 deployment","reason":"no runtime"}]}'
    foreach ($case in @(@{ Name = 'a C# test skipped'; Suite = $skipSuite; Cases = 2; Says = 'suite: SKIP DLSS 5 deployment' }, @{ Name = 'no DLSS 5 case'; Suite = $suite; Cases = 0; Says = 'DLSS 5 deployment cases did not run' })) {
        Save-Tested $case.Suite $case.Cases
        $r = Invoke-Upload @('-CheckOnly')
        Check "release test: $($case.Name) stops the upload" ($r.Exit -ne 0 -and $r.Output.Contains($case.Says)) $r.Output
        $r = Invoke-Upload @('-CheckOnly', '-TestWaiver', 'fixture: no runtime', '-Tag', "v$version", '-GitHubFixture', $ghNoQueue)
        Check "release test: $($case.Name) passes with -TestWaiver, recorded" ($r.Exit -eq 0 -and $r.Output.Contains('WAIVED (the upload records it): release-test')) $r.Output
    }
    Save-Tested $suite 2; $InterfaceNeural = $false; & $writeBuilt
    $r = Invoke-Upload @('-CheckOnly')
    Check 'release build: an interface check without a DLSS 5 file stops the upload' ($r.Exit -ne 0 -and $r.Output.Contains('the interface check did not deploy a DLSS 5 file')) $r.Output
    $r = Invoke-Upload @('-CheckOnly', '-TestWaiver', 'fixture: no runtime', '-Tag', "v$version", '-GitHubFixture', $ghNoQueue)
    Check 'release build: it passes with -TestWaiver, recorded' ($r.Exit -eq 0 -and $r.Output.Contains('WAIVED (the upload records it): release-test')) $r.Output
    $InterfaceNeural = $true; & $writeBuilt
    Write-File $skipSuite '{"total":2,"passed":1,"failed":[],"requireAll":false,"skipped":[{"test":"Lua actual DCS parse and patch without writing","reason":"reads the real Saved Games options.lua (set DCSVR_TEST_REAL_OPTIONS=1)"}]}'
    Save-Tested $skipSuite 2
    $r = Invoke-Upload @('-CheckOnly')
    Check 'release test: the one skip of a normal release (0.7.6) needs no waiver' ($r.Exit -eq 0 -and $r.Output.Contains('SKIP Lua actual DCS')) $r.Output
    Save-Tested $suite 2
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
    $failedRun = New-MatrixRun 'fail' @{} @{ verdict = 'fail' }
    & $writeBuilt
    $out = & pwsh -NoProfile -File $upload -ReleaseFolder $folder -ReleaseNotes $notes -MatrixResults $failedRun -Tag "v$version" -GitHubFixture $ghNoQueue -MatrixWaiver 'fixture: gate failed on purpose' *>&1 | ForEach-Object { "$_" }
    $after = Get-Content -LiteralPath $buildRecord -Raw | ConvertFrom-Json -AsHashtable
    $matrixWaiver = @($after.waivers | Where-Object kind -eq 'matrix')[0]
    Check 'upload: a waived failing matrix records the failure it lifted' ($LASTEXITCODE -eq 0 -and $matrixWaiver.detail -like '*did not pass*') "$($matrixWaiver.detail) / $($out -join ' ')"
} finally {
    Remove-Item -LiteralPath $scratch -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host ("release gate tests: {0} passed, {1} failed" -f $script:pass, $script:fail)
exit $(if ($script:fail) { 1 } else { 0 })
