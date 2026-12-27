#Requires -Version 7
# -Publish: the package is to be published (built with build-release.ps1 -Sign): an unsigned setup or ZIP fails the run.
# Without it (a local or -LocalOnly package) an unsigned one passes with a warning.
param([string]$NeuralRuntime, [switch]$Publish)
$ErrorActionPreference='Stop'
$workspaceRoot=Split-Path -Parent $PSScriptRoot
$version = & (Join-Path $PSScriptRoot 'version.ps1')
$releaseRoot=Join-Path $workspaceRoot "artifacts/release/DcsControl-$version-win-x64"
# The record scripts/upload-release.ps1 needs (written last, only by a -Publish run that passed): a run that starts
# takes back the previous one's, so a run that fails leaves none.
$testedStamp=Join-Path $workspaceRoot "artifacts/release/DcsControl-$version-release-test.json"
Remove-Item -LiteralPath $testedStamp -ErrorAction SilentlyContinue
# A release to publish is made in this order: build-release.ps1 -Sign, py -3 scripts/package-sources.py, this test with
# -Publish, upload-release.ps1. Checked before the long run: the signatures and the sources ZIP must already be there
# (the final archive check below still compares the sources ZIP with the checkout).
if($Publish){
    $publishFolder=Join-Path $workspaceRoot 'artifacts/release'
    $sourcesZip=Join-Path $publishFolder "DcsControl-$version-sources.zip"
    if(-not (Test-Path -LiteralPath $sourcesZip) -or -not (Test-Path -LiteralPath "$sourcesZip.sha256")){throw "No sources ZIP next to the release: make it now (py -3 scripts/package-sources.py), then run test-release.ps1 -Publish again."}
    foreach($signed in "DcsControl-$version-Setup.exe","DcsControl-$version-win-x64.zip"){
        if(-not (Test-Path -LiteralPath (Join-Path $publishFolder "$signed.sig"))){throw "$signed.sig is missing: a release to publish is built with build-release.ps1 -Sign."}
    }
}
# Also checked before the long run (each of these used to fail only after the C# suite, or inside it as dozens of
# failed tests): the app and DCS are closed, and the upgrade fixtures are here. scripts/release-preflight.ps1 -Stage Test
# reports the same in a second.
$appRunning=@(Get-Process -Name DcsControl,DcsVrControl -ErrorAction SilentlyContinue)
if($appRunning.Count){throw "DCS Control is running (PID $($appRunning.Id -join ', ')): close it, then run test-release.ps1 again. The installer refuses to work while the app is open, so the install tests and fixtures would all fail."}
$dcsRunning=@(Get-Process -Name DCS -ErrorAction SilentlyContinue)
if($dcsRunning.Count){
    if($Publish){throw "DCS.exe is running (PID $($dcsRunning.Id -join ', ')): close DCS, then run test-release.ps1 -Publish again. No test suite runs beside DCS."}
    Write-Warning "DCS.exe is running (PID $($dcsRunning.Id -join ', ')): tests that measure time can fail beside it."
}
# The published packages the upgrades start from (scripts/release-fixtures.ps1: which ones, and the folders searched).
. (Join-Path $PSScriptRoot 'release-fixtures.ps1')
$fixtureRoots=Get-ReleaseFixtureRoots $workspaceRoot
# Without the published 0.3.0 folder the upgrade would not be tested at all: that is a failure, not a quieter run.
$publishedPrevious=Find-OldestUpgradeFixture $fixtureRoots
if(-not $publishedPrevious){throw "The 0.3.0 upgrade fixture is missing. $(Get-ReleaseFixtureHelp $fixtureRoots)"}
$latestPublished=$LatestPublishedRelease.Version; $latestPublishedZipSha256=$LatestPublishedRelease.ZipSha256  # GitHub's digest of the release asset
if($Publish){Assert-LatestPublishedFixture $workspaceRoot $version}
$latestFixture=Find-LatestPublishedFixture $fixtureRoots
if(-not $latestFixture){throw "The upgrade fixture of $latestPublished is missing. $(Get-ReleaseFixtureHelp $fixtureRoots)"}
if($latestFixture.Zip){
    $latestZip=$latestFixture.Zip
    $zipHash=(Get-FileHash -LiteralPath $latestZip -Algorithm SHA256).Hash.ToLowerInvariant()
    $sidecar=if(Test-Path -LiteralPath "$latestZip.sha256"){((Get-Content -LiteralPath "$latestZip.sha256" -Raw).Trim() -split '\s+')[0].ToLowerInvariant()}else{''}
    if($zipHash -ne $sidecar -or $zipHash -ne $latestPublishedZipSha256){throw "$latestZip is not the published $latestPublished asset (SHA-256 $zipHash, .sha256 '$sidecar', published $latestPublishedZipSha256)."}
}
# One fixture folder, emptied at the start of each run (a new folder per run once filled the disk).
$fixtureRoot=Join-Path $workspaceRoot 'artifacts/release-tests/latest'
if(Test-Path -LiteralPath $fixtureRoot){Remove-Item -LiteralPath $fixtureRoot -Recurse -Force}
$installRoot=Join-Path $fixtureRoot 'installed-app'
New-Item -ItemType Directory -Path $fixtureRoot -Force | Out-Null
# The pilot's own DCS settings on this PC: hashed now and compared at the end. Nothing in a release test may change them.
$pilotState=Join-Path $fixtureRoot 'pilot-settings.json'; & (Join-Path $PSScriptRoot 'pilot-settings.ps1') -Action Record -State $pilotState
# The C# suite (DcsVr.Tests) runs first. A release to publish (-Publish) always runs it, and so does -NeuralRuntime.
# With the signed DLSS 5 runtime at hand this is the full release run: --require-all, so a test that cannot run here
# (the runtime, this PC's options.lua, a missing tool) fails instead of being skipped. Without -NeuralRuntime a failed
# test fails the run and each skip is listed with its reason. The result goes into result.json and, with -Publish, into
# the record scripts/upload-release.ps1 checks. A run with neither switch leaves the suite out, as before.
$suiteResult=Join-Path $fixtureRoot 'csharp-suite.json'; $suite=$null
# The DLSS 5 deployment cases run in every -Publish test, with -NeuralRuntime's file or the copy DCS Control saved on this
# PC (NeuralRuntimeStore); upload-release.ps1 refuses a release tested without them. The interface's own DLSS 5 check ran
# in build-release.ps1, whose build record says so; the upload asks for that too.
$neuralFile=if($NeuralRuntime){$NeuralRuntime}elseif($Publish){ Join-Path $env:LOCALAPPDATA 'DcsControl/runtimes/nvngx_dlssnr.dll' }else{$null}
if($neuralFile -and -not (Test-Path -LiteralPath $neuralFile -PathType Leaf)){
    if($NeuralRuntime){throw "No DLSS 5 runtime at $NeuralRuntime."}
    Write-Warning "No DLSS 5 runtime saved on this PC ($neuralFile): its deployment is not tested, and upload-release.ps1 refuses this release without -TestWaiver. Name one with -NeuralRuntime."
    $neuralFile=$null
}
if($Publish -or $NeuralRuntime){
    $previousNeural=$env:DCSVR_TEST_NEURAL_PATH; $previousOptions=$env:DCSVR_TEST_REAL_OPTIONS
    if($neuralFile){ $env:DCSVR_TEST_NEURAL_PATH=$neuralFile }; if($NeuralRuntime){ $env:DCSVR_TEST_REAL_OPTIONS='1' }
    try{
        $suiteArgs=@($workspaceRoot,'--result',$suiteResult); if($NeuralRuntime){ $suiteArgs+='--require-all' }
        & (Join-Path $workspaceRoot '.tools/dotnet/dotnet.exe') run --project (Join-Path $workspaceRoot 'tests/DcsVr.Tests') -c Release -- @suiteArgs
        $suiteExit=$LASTEXITCODE
        $suite=if(Test-Path -LiteralPath $suiteResult){ Get-Content -LiteralPath $suiteResult -Raw | ConvertFrom-Json }else{ $null }
        foreach($skip in @($suite.skipped)){ if($skip){ Write-Warning "C# suite SKIP $($skip.test): $($skip.reason)" } }
        if($suiteExit -ne 0 -or -not $suite){ throw $(if($NeuralRuntime){'The C# tests failed, or one of them could not run here (--require-all).'}else{"The C# tests failed$(if($suite){': ' + (@($suite.failed) -join ', ')})."}) }
        Write-Output "C# suite: $($suite.passed) of $($suite.total) passed, $(@($suite.skipped | Where-Object { $_ } | ForEach-Object { $_.test } | Select-Object -Unique).Count) skipped$(if($NeuralRuntime){' (--require-all)'})."
    } finally { $env:DCSVR_TEST_NEURAL_PATH=$previousNeural; $env:DCSVR_TEST_REAL_OPTIONS=$previousOptions }
}
$cli=Join-Path $releaseRoot 'files/DcsVr.Cli.exe'
& $cli app-verify --source $releaseRoot
if($LASTEXITCODE -ne 0){throw 'Payload verification failed.'}
& "$env:SystemRoot/System32/WindowsPowerShell/v1.0/powershell.exe" -NoProfile -ExecutionPolicy Bypass -File (Join-Path $releaseRoot 'files/scripts/installer.ps1') -Action Verify -Destination $installRoot -NoShortcut
if($LASTEXITCODE -ne 0){throw 'Windows PowerShell installer frontend failed.'}
# The update from 0.3.0 ($publishedPrevious, found before the suite: the published DcsVrControl-0.3.0-preview-win-x64).
# Earlier releases shipped Cheeky's version.dll fallback, which Microsoft Defender blocks. The upgrade fixture is a
# copy of 0.3.0 without that file and with a consistent manifest, so upgrading still removes obsolete owned files.
$previousRelease=Join-Path $fixtureRoot 'previous-0.3.0'
$blocked=@('components/cheeky-focus/version.dll','components\cheeky-focus\version.dll')
$manifest=Get-Content -LiteralPath (Join-Path $publishedPrevious 'release-manifest.json') -Raw | ConvertFrom-Json
$manifest.files=@($manifest.files | Where-Object { $blocked -notcontains $_.path })
foreach($file in $manifest.files){
    $target=Join-Path $previousRelease $file.path
    New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $publishedPrevious $file.path) -Destination $target
}
$manifest | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $previousRelease 'release-manifest.json') -Encoding utf8
$upgradeChecked=$true
& $cli app-install --source $previousRelease --destination $installRoot
if($LASTEXITCODE -ne 0){throw 'Previous release installation fixture failed.'}
& $cli app-install --source $releaseRoot --destination $installRoot
if($LASTEXITCODE -ne 0){throw 'Application install/update fixture failed.'}
if(Test-Path -LiteralPath (Join-Path $installRoot 'files/packages/CustomHeadset-1.3.0-Pimax-UI.zip')){throw 'Upgrade retained the obsolete bundled Sboys archive.'}
# The upgrade from the latest published release ($latestPublished: the one line in scripts/release-fixtures.ps1, changed
# after each release is published), with the state it leaves: a profile applied by its own CLI (its record of originals,
# its applied profile and managed files), its draft, its app settings and a saved preset, all written by that version's
# own programs (src/DcsVr.Core DraftStore, AppSettingsStore and PresetStore as they were at its tag). This package is
# installed over it; the state must come through unchanged, still read as applied, and Back to stock must put the game
# back, right after the update and after this version applied again. The package is the published asset itself:
# published-<version>/DcsControl-<version>-win-x64 (unpacked) in one of the fixture folders, or the ZIP next to it, whose
# .sha256 and GitHub digest were checked before the suite; it is unpacked into this run's folder (the fixture folders
# are only read). The script never downloads it; scripts/release-fixtures.ps1 says how to get the official asset.
$latestRelease=$latestFixture.Folder
if(-not $latestRelease){
    $latestFolder=Join-Path $fixtureRoot "published-$latestPublished"
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::ExtractToDirectory($latestZip, $latestFolder)
    $latestRelease=Join-Path $latestFolder "DcsControl-$latestPublished-win-x64"
    if(-not (Test-Path -LiteralPath (Join-Path $latestRelease 'release-manifest.json'))){throw "$latestZip did not unpack into $latestRelease."}
}
$latestManifest=Get-Content -LiteralPath (Join-Path $latestRelease 'release-manifest.json') -Raw | ConvertFrom-Json
if($latestManifest.version -ne $latestPublished){throw "$latestRelease is $($latestManifest.version), not $latestPublished."}
$latestRoot=Join-Path $fixtureRoot "upgrade-$latestPublished"; $latestInstall=Join-Path $latestRoot 'installed-app'
$latestCli=Join-Path $latestInstall 'files/DcsVr.Cli.exe'
& $cli app-verify --source $latestRelease
if($LASTEXITCODE -ne 0){throw "The published $latestPublished package does not verify."}
# Its own installer, as a pilot of that version has it.
& (Join-Path $latestRelease 'files/DcsVr.Cli.exe') app-install --source $latestRelease --destination $latestInstall --no-registered-state
if($LASTEXITCODE -ne 0){throw "Installing the published $latestPublished failed."}
$latestPresets=& $latestCli presets | ConvertFrom-Json
if($LASTEXITCODE -ne 0){throw "The $latestPublished CLI did not export its presets."}
$latestRuntimeDll=Join-Path $latestRoot 'fixture-runtime.dll'; $latestRuntime=Join-Path $latestRoot 'fixture-runtime.json'
New-Item -ItemType Directory -Path $latestRoot -Force | Out-Null
[IO.File]::WriteAllText($latestRuntimeDll,'Offline manifest target; never loaded.')
@{runtime=@{library_path=$latestRuntimeDll}} | ConvertTo-Json | Set-Content -LiteralPath $latestRuntime -Encoding utf8
# Two states made by the latest published version: A goes Back to stock right after the update, B is applied again by this version first.
$latestCases=foreach($name in 'restore-after-update','apply-then-restore'){
    # Each case its own Saved Games folder (the engine files go next to options.lua's folder): the two never share one.
    $game=Join-Path $latestRoot "$name/game"; $state=Join-Path $game 'state'
    New-Item -ItemType Directory -Path (Join-Path $game 'bin') -Force | Out-Null
    $exe=Join-Path $game 'bin/DCS.exe'; $lua=Join-Path $game 'options.lua'; $profileFile=Join-Path $game 'profile.json'
    [IO.File]::WriteAllText($exe,'Offline DCS placeholder; never executed.')
    [IO.File]::WriteAllText($lua,'options={graphics={Upscaling="DLSS",maxFPS=120},VR={enable=false}}')
    $luaHash=(Get-FileHash -LiteralPath $lua).Hash
    $profile=($latestPresets | Where-Object id -eq 'pimax-combined' | ConvertTo-Json -Depth 8) | ConvertFrom-Json
    if(-not $profile){throw "The $latestPublished presets have no pimax-combined."}
    # As in the cases below: no signed DLSS 5 runtime here, so the focus area gets Foveated SR.
    $profile.neuralRendering=$false; $profile.foveatedDlss=$true
    $profile.runtimeManifestPath=$latestRuntime; $profile.quadFocusScale=1.3
    $profile | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $profileFile -Encoding utf8
    $options=@('--profile',$profileFile,'--state',$state,'--dcs',$exe,'--options',$lua)
    & $latestCli apply @options | Set-Content -LiteralPath (Join-Path $game "apply-$latestPublished.txt") -Encoding utf8
    if($LASTEXITCODE -ne 0){throw "The $latestPublished CLI could not apply its own preset ($name)."}
    # The app's own files of that version: the draft on screen, its settings and a saved preset.
    $savedAt=(Get-Date).ToUniversalTime().ToString('o')
    [ordered]@{profile=$profile; dcs=$exe; options=$lua; savedAt=$savedAt} | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $state 'draft.json') -Encoding utf8
    [ordered]@{checkForUpdates=$false; lastSeenVersion=$latestPublished; supportDue=$null; supportOff=$true; skippedVersion=$null} | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $state 'settings.json') -Encoding utf8
    New-Item -ItemType Directory -Path (Join-Path $state 'presets') -Force | Out-Null
    $profile | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $state 'presets/My Pimax.json') -Encoding utf8
    $status=& $latestCli status --state $state | ConvertFrom-Json
    if($LASTEXITCODE -ne 0 -or $status.state -ne 'applied' -or $status.count -lt 5){throw "The $latestPublished apply did not record its originals ($name)."}
    $kept=@{}; foreach($file in 'draft.json','settings.json','presets/My Pimax.json'){ $kept[$file]=(Get-FileHash -LiteralPath (Join-Path $state $file) -Algorithm SHA256).Hash }
    [pscustomobject]@{Name=$name; Game=$game; State=$state; Exe=$exe; Lua=$lua; Profile=$profileFile; Options=$options; LuaHash=$luaHash; Count=$status.count; Files=@($status.files | ForEach-Object { $_.path } | Sort-Object); Kept=$kept}
}
# This package over it, as the updater installs it (with the pilot's state named), twice.
foreach($attempt in 1..2){
    & $cli app-install --source $releaseRoot --destination $latestInstall --state $latestCases[0].State
    if($LASTEXITCODE -ne 0){throw "Updating $latestPublished to $version failed."}
}
$upgradedCli=Join-Path $latestInstall 'files/DcsVr.Cli.exe'
$upgradedLedger=Get-Content -LiteralPath (Join-Path $latestInstall 'installation.json') -Raw | ConvertFrom-Json
if($upgradedLedger.version -ne $version){throw "The update from $latestPublished did not install $version."}
foreach($case in $latestCases){
    foreach($file in $case.Kept.Keys){ if((Get-FileHash -LiteralPath (Join-Path $case.State $file) -Algorithm SHA256).Hash -ne $case.Kept[$file]){throw "The update from $latestPublished changed $file ($($case.Name))."} }
    & $upgradedCli validate --profile (Join-Path $case.State 'presets/My Pimax.json') | Out-Null
    if($LASTEXITCODE -ne 0){throw "$version does not read a preset saved by $latestPublished ($($case.Name))."}
    $after=& $upgradedCli status --state $case.State | ConvertFrom-Json
    if($LASTEXITCODE -ne 0 -or $after.state -ne 'applied' -or $after.count -ne $case.Count -or (@($after.files | ForEach-Object { $_.path } | Sort-Object) -join "`n") -ne ($case.Files -join "`n")){throw "$version does not read the record of originals of $latestPublished as it was ($($case.Name))."}
    if($case.Name -eq 'apply-then-restore'){
        & $upgradedCli apply @($case.Options) | Set-Content -LiteralPath (Join-Path $case.Game "apply-$version.txt") -Encoding utf8
        if($LASTEXITCODE -ne 0){throw "$version could not apply over the $latestPublished profile."}
        $reapplied=& $upgradedCli status --state $case.State | ConvertFrom-Json
        if($reapplied.state -ne 'applied' -or $reapplied.count -lt 5){throw "$version's apply over $latestPublished left no applied record."}
    }
    & $upgradedCli restore --state $case.State --dcs $case.Exe --options $case.Lua | Set-Content -LiteralPath (Join-Path $case.Game 'restore.txt') -Encoding utf8
    if($LASTEXITCODE -ne 0){throw "Back to stock DCS after the update from $latestPublished failed ($($case.Name))."}
    if((& $upgradedCli status --state $case.State | ConvertFrom-Json).count -ne 0){throw "Back to stock DCS after the update from $latestPublished left recorded files ($($case.Name))."}
    if((Get-FileHash -LiteralPath $case.Lua).Hash -ne $case.LuaHash){throw "options.lua did not come back after the update from $latestPublished ($($case.Name))."}
    if(@(Get-ChildItem -LiteralPath (Join-Path $case.Game 'bin') -Recurse -File).Count -ne 1){throw "DCS's bin folder kept DCS Control's files after the update from $latestPublished ($($case.Name))."}
    if(Test-Path -LiteralPath (Join-Path (Split-Path -Parent $case.Game) 'Scripts/DcsQvCull/DcsQvCull.dll')){throw "Back to stock DCS left the engine files of $latestPublished in Saved Games ($($case.Name))."}
    foreach($file in 'draft.json','settings.json','presets/My Pimax.json'){ if(-not (Test-Path -LiteralPath (Join-Path $case.State $file))){throw "Back to stock DCS removed $file ($($case.Name))."} }
}
# A newer version keeps the replaced version's profile files for Go back (Rollback.Snapshot): only when it is newer.
$isNewer=$version -ne $latestPublished
if($isNewer -and -not @(Get-ChildItem -LiteralPath (Join-Path $latestCases[0].State 'versions') -Recurse -File -Filter 'draft.json' -ErrorAction SilentlyContinue).Count){throw "The update from $latestPublished kept no copy of its profile files for Go back."}
& $cli app-uninstall --destination $latestInstall | Out-Null
$latestUpgradeChecked=$true
$installedCli=Join-Path $installRoot 'files/DcsVr.Cli.exe'
& $installedCli inventory | Set-Content -LiteralPath (Join-Path $fixtureRoot 'inventory.json') -Encoding utf8
if($LASTEXITCODE -ne 0){throw 'Installed self-contained CLI failed.'}
$start=[Diagnostics.ProcessStartInfo]::new((Join-Path $installRoot 'DcsControl.exe'))
$start.UseShellExecute=$false; $start.CreateNoWindow=$true
# The installed app: its pages, pictures and manual, without a window. The whole check ran on this package when
# build-release.ps1 made it (its interface-checks.json); the installer's copies are the package's files by their hashes.
$start.ArgumentList.Add('--web-smoke');$start.ArgumentList.Add((Join-Path $fixtureRoot 'gui')); $start.Environment['DCSVR_SMOKE_INSTALLED']='1'
$gui=[Diagnostics.Process]::Start($start)
if(-not $gui.WaitForExit(120000)){$gui.Kill($true);throw 'Offscreen GUI smoke timed out.'}
if($gui.ExitCode -ne 0){throw 'Installed GUI offscreen smoke failed.'}
$gui.Dispose()
$guiChecks=Get-Content -LiteralPath (Join-Path $fixtureRoot 'gui-checks.json') -Raw | ConvertFrom-Json
if(-not $guiChecks.passed -or $guiChecks.count -le 0){throw 'Installed WebView2 control and bridge verification failed.'}
# Exercise the actual packaged service against isolated game/runtime fixtures.
# Optional real user-supplied NR deployment is tested only in these game fixtures.
$presets = & $installedCli presets | ConvertFrom-Json
if($LASTEXITCODE -ne 0){throw 'Installed preset export failed.'}
$runtimeDll=Join-Path $fixtureRoot 'fixture-runtime.dll'
[IO.File]::WriteAllText($runtimeDll,'Offline manifest target; never loaded.')
$runtimeManifest=Join-Path $fixtureRoot 'fixture-runtime.json'
@{runtime=@{library_path=$runtimeDll}} | ConvertTo-Json | Set-Content -LiteralPath $runtimeManifest -Encoding utf8
$cases=foreach($presetId in @('pimax-combined','sboys-combined')) {
    @{id=$presetId;neural=$false}
    if($neuralFile){@{id=$presetId;neural=$true}}
}
foreach($case in $cases){
    $presetId=$case.id
    $gameRoot=Join-Path $fixtureRoot ($presetId+$(if($case.neural){'-neural'}else{''}))
    New-Item -ItemType Directory -Path (Join-Path $gameRoot 'bin') -Force | Out-Null
    $dcsExe=Join-Path $gameRoot 'bin/DCS.exe'
    $options=Join-Path $gameRoot 'options.lua'
    $profileFile=Join-Path $gameRoot 'profile.json'
    $stateRoot=Join-Path $gameRoot 'state'
    [IO.File]::WriteAllText($dcsExe,'Offline DCS placeholder; never executed.')
    [IO.File]::WriteAllText($options,'options={graphics={Upscaling="DLSS"},VR={enable=false}}')
    $beforeOptions=(Get-FileHash -LiteralPath $options).Hash
    $profile=($presets | Where-Object id -eq $presetId | ConvertTo-Json -Depth 8) | ConvertFrom-Json
    $profile.neuralRendering=$case.neural; $profile.foveatedDlss=-not $case.neural
    $profile.foveaSource='Profile'; $profile.quadFocusScale=1.25; $profile.quadSharpening=.45; $profile.quadEdgeBlend=.15
    $profile.flowPreset='Slow'; $profile.bidirectionalFlow=$true; $profile.nvidiaFlowScale=100
    $profile.fpsLimit='MatchRefresh'; $profile.headsetRefreshHz=90; $profile | Add-Member -Force refreshFromHeadset $false; $profile.disableDcsVSync=$true
    if($case.neural){$profile.neuralRuntimePath=$neuralFile; $profile.neuralLocalTone=1.1; $profile.neuralColorStrength=.8; $profile.neuralUiCorrection=$true}
    $profile.runtimeManifestPath=$runtimeManifest
    $profile | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $profileFile -Encoding utf8
    $cliOptions=@('--profile',$profileFile,'--state',$stateRoot,'--dcs',$dcsExe,'--options',$options)
    & $installedCli preview @cliOptions | Set-Content -LiteralPath (Join-Path $gameRoot 'preview.txt') -Encoding utf8
    if($LASTEXITCODE -ne 0){throw 'Packaged combined preview failed.'}
    & $installedCli apply @cliOptions | Set-Content -LiteralPath (Join-Path $gameRoot 'apply.txt') -Encoding utf8
    if($LASTEXITCODE -ne 0){throw 'Packaged combined apply failed.'}
    if($case.neural){
        $copiedNeural=Join-Path $gameRoot 'bin/CheekyFoveatedDLSS/nvngx_dlssnr.dll'
        if((Get-FileHash -LiteralPath $copiedNeural).Hash -ne (Get-FileHash -LiteralPath $neuralFile).Hash){throw 'Neural runtime deployment hash differs.'}
        $tuning=Get-Content -LiteralPath (Join-Path $gameRoot 'bin/CheekyFoveatedDLSS/CheekyFoveatedDLSS.ini') -Raw
        foreach($value in @('NrEnabled=1','NrLocalToneStrength=1.1','NrColorStrength=0.8','NrUiCorrection=1')){if(!$tuning.Contains($value)){throw "Neural configuration missing: $value"}}
    }
    $status=& $installedCli status --state $stateRoot | ConvertFrom-Json
    if($LASTEXITCODE -ne 0){throw 'Packaged originals status failed.'}
    if($status.state -ne 'applied' -or $status.count -lt 5 -or -not ($status.files | Where-Object { $_.path -eq $options -and $_.action -eq 'settings' })){throw 'Packaged apply did not record the original files.'}
    $journal=$status.current
    $luaEntry=$journal.entries | Where-Object { $_.path -eq $options }
    # Match refresh at 90 Hz: the full 90 with frame generation only when needed (0.6.2's default, FramePacing.CapDivider),
    # 45 with a pinned 2x (90 / 3 = 30 with 3x).
    $adaptive=$profile.frameGen -ne 'Off' -and -not $profile.desktop -and $profile.frameGenAdaptiveCadence -and $profile.frameGenFactor -eq 0
    $expectedCap=[string][Math]::Max(30, [int](90 / $(if($adaptive -or $profile.frameGen -eq 'Off'){1}elseif($profile.frameGenFactor -eq 3){3}else{2})))
    if(-not ($luaEntry.luaChanges | Where-Object { $_.path -eq 'graphics.maxFPS' -and $_.installedRaw -eq $expectedCap })){throw "Combined pipeline did not apply the matched rendered cap ($expectedCap)."}
    if(-not ($luaEntry.luaChanges | Where-Object { $_.path -eq 'graphics.sync' -and $_.installedRaw -eq 'false' })){throw 'Combined pipeline did not apply the explicit desktop VSync setting.'}
    $quadEntry=$journal.entries | Where-Object { $_.path.EndsWith([IO.Path]::Combine('quadviews','settings.cfg')) }
    if(-not $quadEntry){throw 'Managed Quad Views settings not found.'}
    $quadQuality=Get-Content -LiteralPath $quadEntry.path -Raw
    foreach($value in @('focus_multiplier=1.25','sharpen_focus_view=0.45','smoothen_focus_view_edges=0.15')){if(!$quadQuality.Contains($value)){throw "Custom Quad Views quality configuration missing: $value"}}
    $flowEntry=$journal.entries | Where-Object { $_.path.EndsWith('ofxr_bridge.ini') }
    if(-not $flowEntry){throw 'Managed optical flow settings not found.'}
    $flowQuality=Get-Content -LiteralPath $flowEntry.path -Raw
    foreach($value in @('nvidia_preset=slow','nvidia_input_scale=100','nvidia_bidirectional=1')){if(!$flowQuality.Contains($value)){throw "Custom optical flow quality configuration missing: $value"}}
    $launchEntry=$journal.entries | Where-Object { $_.path.EndsWith('launch.json') }
    $launch=Get-Content -LiteralPath $launchEntry.path -Raw | ConvertFrom-Json
    if($launch.environment.DCSVR_QUAD_FOCUS -ne $(if($case.neural){'1'}else{'0'})){throw 'Packaged adapter environment mismatch (Foveated SR alone is stereo-only, so Quad Views profiles without DLSS 5 run no adapter).'}
    & $installedCli launch-check --state $stateRoot
    if($LASTEXITCODE -ne 0){throw 'Packaged launch contract verification failed.'}
    [IO.File]::WriteAllText($runtimeDll,'Changed runtime fixture; never loaded.')
    $rejectedLaunch=& $installedCli launch-check --state $stateRoot 2>&1
    if($LASTEXITCODE -eq 0 -or ($rejectedLaunch -join "`n") -notmatch 'runtime, provider or pacing configuration changed'){throw 'Changed runtime was not rejected before launch.'}
    [IO.File]::WriteAllText($runtimeDll,'Offline manifest target; never loaded.')
    # Applying again over the applied profile overwrites it: no restore step, no conflict, same originals.
    & $installedCli apply @cliOptions | Set-Content -LiteralPath (Join-Path $gameRoot 'apply-again.txt') -Encoding utf8
    if($LASTEXITCODE -ne 0){throw 'Packaged apply over the applied profile failed.'}
    if((& $installedCli status --state $stateRoot | ConvertFrom-Json).count -ne $status.count){throw 'Applying again changed the recorded originals.'}
    & $installedCli restore --state $stateRoot
    if($LASTEXITCODE -ne 0){throw 'Packaged combined restoration failed.'}
    if((& $installedCli status --state $stateRoot | ConvertFrom-Json).count -ne 0){throw 'Back to stock DCS left recorded files.'}
    if((Get-FileHash -LiteralPath $options).Hash -ne $beforeOptions){throw 'Fixture DCS options did not restore.'}
    if(@(Get-ChildItem -LiteralPath (Join-Path $gameRoot 'bin') -Recurse -File).Count -ne 1){throw 'Fixture game mods were not removed.'}
    # The focus adapter only deploys with DLSS 5 (Foveated SR alone is stereo-only), so the tamper check needs the neural case.
    if($presetId -eq 'pimax-combined' -and $case.neural){
        $focusDll=Join-Path $installRoot 'files/components/cheeky-focus/CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll'
        $original=[IO.File]::ReadAllBytes($focusDll)
        try{
            $changed=$original.Clone(); $changed[0]=$changed[0] -bxor 1
            [IO.File]::WriteAllBytes($focusDll,$changed)
            $rejected=& $installedCli preview @cliOptions 2>&1
            if($LASTEXITCODE -eq 0 -or ($rejected -join "`n") -notmatch 'The DLSS 5 and Foveated Super Resolution components are modified'){
                throw 'Tampered packaged focus adapter was not rejected.'
            }
        } finally {[IO.File]::WriteAllBytes($focusDll,$original)}
    }
}
$notes=Join-Path $installRoot 'user-notes.txt'
[IO.File]::WriteAllText($notes,'Retain this unowned file.')
# Uninstall exactly as a user does: files\Uninstall.cmd's script inside the installation, with no destination given
# (it removes its own installation, running the uninstaller from a temporary copy of the program).
& "$env:SystemRoot/System32/WindowsPowerShell/v1.0/powershell.exe" -NoProfile -ExecutionPolicy Bypass -File (Join-Path $installRoot 'files/scripts/installer.ps1') -Action Uninstall -NoShortcut
if($LASTEXITCODE -ne 0){throw 'Application uninstall fixture failed.'}
if((Test-Path -LiteralPath (Join-Path $installRoot 'DcsControl.exe')) -or (Test-Path -LiteralPath (Join-Path $installRoot 'files/DcsControl.exe'))){throw 'Owned application executable was not removed.'}
if([IO.File]::ReadAllText($notes) -ne 'Retain this unowned file.'){throw 'User file was changed.'}
# The setup as a pilot's double-click or the app's updater runs it (--quiet: no window), into this fixture with scratch
# Start menu and desktop folders and a scratch Apps & features key: first where nothing is installed, as a new user has it,
# then over the latest published release. Each is uninstalled the way Apps & features does it. The pilot's own
# installation, shortcuts and registry entry are never touched.
$setupExe=Join-Path $workspaceRoot "artifacts/release/DcsControl-$version-Setup.exe"
$setupKeyRoot='HKCU:\Software\DcsControl-ReleaseTest'; $setupKey="$setupKeyRoot\Uninstall\DcsControl"
$setupTemps=@(Get-ChildItem -LiteralPath ([IO.Path]::GetTempPath()) -Directory -Filter 'DcsControl-Setup-*' -ErrorAction SilentlyContinue).Count
try{
    foreach($setupCase in 'first','update'){
        $setupRoot=Join-Path $fixtureRoot "setup-$setupCase"; $setupMenu="$setupRoot-start-menu"; $setupDesktop="$setupRoot-desktop"; $setupSwitches=@()
        # The published release is installed by its own installer, as its setup does; the setup then updates it as the app's updater asks.
        if($setupCase -eq 'update'){
            $setupSwitches=@('--update')
            & "$env:SystemRoot/System32/WindowsPowerShell/v1.0/powershell.exe" -NoProfile -ExecutionPolicy Bypass -File (Join-Path $latestRelease 'files/scripts/installer.ps1') -Action Install -Destination $setupRoot -DesktopShortcut -StartMenuFolder $setupMenu -DesktopFolder $setupDesktop -UninstallKey $setupKey
            if($LASTEXITCODE -ne 0 -or (Get-Content -LiteralPath (Join-Path $setupRoot 'installation.json') -Raw | ConvertFrom-Json).version -ne $latestPublished){throw "The installer of $latestPublished did not install it for the setup's update."}
        } elseif((Test-Path -LiteralPath $setupRoot) -or (Test-Path -LiteralPath $setupKey)){throw 'The first installation does not start from nothing.'}
        $setupStart=[Diagnostics.ProcessStartInfo]::new($setupExe); $setupStart.UseShellExecute=$false
        foreach($argument in $setupSwitches+@('--quiet','--no-launch','--skip-prerequisites','--destination',$setupRoot,'--start-menu',$setupMenu,'--desktop',$setupDesktop,'--uninstall-key',$setupKey)){$setupStart.ArgumentList.Add($argument)}
        $setupProcess=[Diagnostics.Process]::Start($setupStart)
        if(-not $setupProcess.WaitForExit(600000)){$setupProcess.Kill($true);throw "Setup timed out ($setupCase)."}
        if($setupProcess.ExitCode -ne 0){throw "Setup failed ($setupCase, $($setupProcess.ExitCode)): $(Get-Content -LiteralPath (Join-Path ([IO.Path]::GetTempPath()) 'DcsControl-Setup.log') -Raw)"}
        $setupProcess.Dispose()
        $setupFull=[IO.Path]::GetFullPath($setupRoot).TrimEnd('\')
        $ledger=Get-Content -LiteralPath (Join-Path $setupRoot 'installation.json') -Raw | ConvertFrom-Json
        if($ledger.version -ne $version -or -not (Test-Path -LiteralPath (Join-Path $setupRoot 'files/DcsControl.exe'))){throw 'The setup did not install this release.'}
        $shell=New-Object -ComObject WScript.Shell
        foreach($link in (Join-Path $setupMenu 'DCS Control.lnk'),(Join-Path $setupDesktop 'DCS Control.lnk')){
            if(-not (Test-Path -LiteralPath $link) -or $shell.CreateShortcut($link).TargetPath -ne (Join-Path $setupFull 'DcsControl.exe')){throw "Missing or wrong shortcut: $link"}
        }
        $entry=Get-ItemProperty -LiteralPath $setupKey
        if($entry.DisplayName -ne 'DCS Control' -or $entry.DisplayVersion -ne $version -or $entry.Publisher -ne 'NIGos' -or $entry.InstallLocation -ne $setupFull -or $entry.NoModify -ne 1 -or $entry.NoRepair -ne 1 -or $entry.EstimatedSize -le 0 `
            -or $entry.DisplayIcon -ne ((Join-Path $setupFull 'DcsControl.exe')+',0') -or $entry.UninstallString -ne ('"' + (Join-Path $setupFull 'Uninstall DCS Control.exe') + '" --uninstall')){throw 'Wrong Apps & features entry: ' + ($entry | Out-String)}
        if(@(Get-ChildItem -LiteralPath ([IO.Path]::GetTempPath()) -Directory -Filter 'DcsControl-Setup-*' -ErrorAction SilentlyContinue).Count -gt $setupTemps){throw 'The setup left its temporary folder behind.'}
        # The uninstaller the setup put into the installation is the setup without its package.
        $uninstaller=Join-Path $setupRoot 'Uninstall DCS Control.exe'
        if(-not (Test-Path -LiteralPath $uninstaller) -or (Get-Item -LiteralPath $uninstaller).Length -ge (Get-Item -LiteralPath $setupExe).Length/4){throw 'The setup did not write its uninstaller (or wrote it with the package).'}
        # Uninstall as Settings > Apps runs it, from a copy outside the installation (the one inside copies itself to %TEMP% first).
        $uninstallCopy=Join-Path $fixtureRoot 'setup-uninstaller.exe'; Copy-Item -LiteralPath $uninstaller -Destination $uninstallCopy -Force
        $uninstallStart=[Diagnostics.ProcessStartInfo]::new($uninstallCopy); $uninstallStart.UseShellExecute=$false
        foreach($argument in @('--uninstall','--quiet','--destination',$setupRoot,'--start-menu',$setupMenu,'--desktop',$setupDesktop,'--uninstall-key',$setupKey)){$uninstallStart.ArgumentList.Add($argument)}
        $uninstallProcess=[Diagnostics.Process]::Start($uninstallStart)
        if(-not $uninstallProcess.WaitForExit(300000)){$uninstallProcess.Kill($true);throw 'Uninstall timed out.'}
        if($uninstallProcess.ExitCode -ne 0){throw "Uninstalling the setup installation failed ($($uninstallProcess.ExitCode)): $(Get-Content -LiteralPath (Join-Path ([IO.Path]::GetTempPath()) 'DcsControl-Uninstall.log') -Raw)"}
        $uninstallProcess.Dispose(); Remove-Item -LiteralPath $uninstallCopy -Force
        if((Test-Path -LiteralPath $setupRoot) -or (Test-Path -LiteralPath (Join-Path $setupMenu 'DCS Control.lnk')) -or (Test-Path -LiteralPath (Join-Path $setupDesktop 'DCS Control.lnk')) -or (Test-Path -LiteralPath $setupKey)){throw 'Uninstall left the installation folder, a shortcut or the Apps & features entry.'}
    }
} finally { Remove-Item -LiteralPath $setupKeyRoot -Recurse -Force -ErrorAction SilentlyContinue }
# Last, the files that get published (scripts/verify-release-archives.ps1): no private key and no user profile path in
# the release ZIP or the sources ZIP, the setup carries exactly this ZIP, both signatures verify, and the sources ZIP
# (when there is one) is this checkout.
$archives=& (Join-Path $PSScriptRoot 'verify-release-archives.ps1') -Signed:$Publish
if(-not $Publish -and $archives.signedFiles -lt 2){Write-Warning 'UNSIGNED PACKAGE: not for publishing. A release to publish is tested with -Publish, which refuses it.'}
# A release to publish carries its corresponding source: made after the build, before this test (scripts/package-sources.py).
if($Publish -and -not $archives.sourcesChecked){throw "No sources ZIP next to the release: make it now (py -3 scripts/package-sources.py), then run test-release.ps1 -Publish again."}
# The pilot's own DCS settings are as they were when this run began (scripts/pilot-settings.ps1). DCS itself rewrites
# options.lua when it runs: with a DCS that ran during the run a difference is a warning, otherwise it fails.
$pilot=& (Join-Path $PSScriptRoot 'pilot-settings.ps1') -Action Compare -State $pilotState
# And against what build-release.ps1 recorded before it built: a difference is reported, not failed (a profile applied
# or a flight since the build changes them too).
$buildBaseline=Join-Path $workspaceRoot 'artifacts/fps-actual-before.json'
if(Test-Path -LiteralPath $buildBaseline){
    $recordedSettings=Get-Content -LiteralPath $buildBaseline -Raw | ConvertFrom-Json -AsHashtable
    foreach($file in $recordedSettings.Keys){ if(-not (Test-Path -LiteralPath $file) -or (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $recordedSettings[$file]){Write-Warning "Changed since build-release.ps1 ran (by you, by DCS, or by the build): $file"} }
}
$result=@{passed=$true;fixtureRoot=$fixtureRoot;csharpSuite=$suite;commit=$(try{"$(& git -C $workspaceRoot rev-parse HEAD 2>$null)".Trim()}catch{$null});previousReleaseUpgradeChecked=$upgradeChecked;latestPublishedUpgradeChecked=$latestUpgradeChecked;latestPublished=$latestPublished;setupChecked=$true;archives=$archives;pilotSettingsUnchanged=@($pilot.unchanged);pilotSettingsChangedWhileDcsRan=@($pilot.changed);webViewChecks=$guiChecks.count;neuralDeploymentCases=@($cases | Where-Object neural).Count;checks=@('release hashes','Windows PowerShell frontend','self-contained install','repeat install/update','update from the latest published release with its state, then back to stock DCS','installed CLI','every page and the manual of the installed copy','setup on an empty folder, and over the latest published release','Pimax and Sboys combined apply, apply over, back to stock DCS','optional signed NR hash and tuning deployment','installed launch contract without executing DCS','changed external runtime rejection','tampered focus adapter rejection','owned-file uninstall','unowned-file retention')}
$result | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $fixtureRoot 'result.json') -Encoding utf8
# Every check passed: with -Publish, the hashes of the files tested are recorded for scripts/upload-release.ps1.
if($Publish){ & (Join-Path $PSScriptRoot 'upload-release.ps1') -RecordTested -SuiteResult $suiteResult -NeuralCases $result.neuralDeploymentCases }
Write-Output "PASS release fixture: $fixtureRoot"
