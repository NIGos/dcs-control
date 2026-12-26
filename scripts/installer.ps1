param(
    [ValidateSet('Install','Uninstall','Verify')][string]$Action = 'Install',
    [string]$Destination = (Join-Path $env:LOCALAPPDATA 'Programs/DcsControl'),
    [switch]$NoShortcut,
    [switch]$InstallPrerequisites,
    # The setup (DcsControl-<version>-Setup.exe) also puts DCS Control on the desktop, or with -NoDesktopShortcut removes
    # this installation's desktop shortcut; -NoStartMenuShortcut leaves it out of the Start menu (the pilot's choices).
    [switch]$DesktopShortcut,
    [switch]$NoDesktopShortcut,
    [switch]$NoStartMenuShortcut,
    # files\Uninstall.cmd (a ZIP installation): put DCS back to stock first, as the setup's uninstaller does. The setup
    # runs that step itself (the pilot can untick it), and the release tests uninstall without it.
    [switch]$RestoreDcs,
    # Where the shortcuts and the Apps & features entry go; the release tests point them at scratch folders and a scratch key.
    [string]$StartMenuFolder = [Environment]::GetFolderPath('Programs'),
    [string]$DesktopFolder = [Environment]::GetFolderPath('Desktop'),
    [string]$UninstallKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\DcsControl'
)
$ErrorActionPreference = 'Stop'
# Started below PowerShell 7 (its window, or an app opened from it), Windows PowerShell finds that one's modules first and
# cannot load them: the signature check of a downloaded runtime then fails. Its own modules go first.
$env:PSModulePath = (Join-Path $PSHOME 'Modules') + ';' + $env:PSModulePath
# A failure ends with its cause as one plain line. The setup shows the last line of this script's output on its failure
# page, and Windows PowerShell's own error report ends with "+ FullyQualifiedErrorId ..." instead of the cause.
trap { [Console]::Error.WriteLine($_.Exception.Message); exit 1 }
# This script is files\scripts\installer.ps1; the release (with release-manifest.json) is the folder above files\.
$filesRoot = Split-Path -Parent $PSScriptRoot
$payloadRoot = Split-Path -Parent $filesRoot
$command = switch ($Action) { 'Install' {'app-install'} 'Uninstall' {'app-uninstall'} 'Verify' {'app-verify'} }
# files\Uninstall.cmd of an installation removes that installation, wherever it is.
if ($Action -eq 'Uninstall' -and -not $PSBoundParameters.ContainsKey('Destination') -and (Test-Path -LiteralPath (Join-Path $payloadRoot 'installation.json'))) { $Destination = $payloadRoot }
$installRoot = [IO.Path]::GetFullPath($Destination).TrimEnd('\','/')
function Get-WebViewVersion {
    foreach ($key in @('HKLM:\SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}','HKCU:\Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}')) {
        # Not Get-ItemPropertyValue: in Windows PowerShell it stops the script when the key has no pv value.
        $item = Get-ItemProperty -LiteralPath $key -ErrorAction SilentlyContinue
        $value = if ($item) { $item.pv } else { $null }
        $parsedVersion = $null
        if ([Version]::TryParse($value,[ref]$parsedVersion) -and $parsedVersion -gt [Version]'0.0.0.0') { return $value }
    }
    return $null
}
function Install-MicrosoftPrerequisite([string]$Name,[string]$Url,[string]$Arguments) {
    $downloadRoot = Join-Path $installRoot '.prerequisite-downloads'
    New-Item -ItemType Directory -Path $downloadRoot -Force | Out-Null
    $installer = Join-Path $downloadRoot ($Name + '.exe')
    # The download folder goes in every case, also when the download or the installer fails.
    try {
        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
        Write-Output "Downloading missing prerequisite from Microsoft: $Name"
        Invoke-WebRequest -Uri $Url -OutFile $installer -UseBasicParsing -TimeoutSec 120
        $signature = Get-AuthenticodeSignature -LiteralPath $installer
        if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'O=Microsoft Corporation,') { throw "Prerequisite signature rejected: $Name. Nothing was executed." }
        $process = Start-Process -FilePath $installer -ArgumentList $Arguments -WindowStyle Hidden -Wait -PassThru
        if ($process.ExitCode -notin @(0,3010,1641)) { throw "Microsoft prerequisite installer failed: $Name ($($process.ExitCode))." }
    } finally { Remove-Item -LiteralPath $downloadRoot -Recurse -Force -ErrorAction SilentlyContinue }
    if ($process.ExitCode -in @(3010,1641)) { Write-Output 'Windows restart requested. Restart before the headset test.' }
}
$webViewVersion = Get-WebViewVersion
$cppLibraries = @('vcruntime140.dll','vcruntime140_1.dll','msvcp140.dll')
$missingCpp = @($cppLibraries | Where-Object { -not (Test-Path -LiteralPath (Join-Path $env:SystemRoot "System32/$_")) })
$vcFile = Join-Path $env:SystemRoot 'System32/vcruntime140.dll'
# The numeric parts, not FileVersion: older runtimes report "14.29.30139.0 built by: vcwrkspc", which [Version] rejects.
$vcVersion = if (Test-Path -LiteralPath $vcFile) { $vcInfo = (Get-Item -LiteralPath $vcFile).VersionInfo; [Version]::new($vcInfo.FileMajorPart, $vcInfo.FileMinorPart, $vcInfo.FileBuildPart, $vcInfo.FilePrivatePart) } else { [Version]'0.0' }
$needsCpp = $missingCpp.Count -gt 0 -or $vcVersion -lt [Version]'14.50'
# DCS that an update or Back to stock DCS has to wait for. A DCS.exe that has exited stays listed while another program
# holds a handle to it (GitHub #49): there is nothing to close then. One started as a dedicated server (--server or
# --norender, GitHub #62) uses nothing of this installation, so only -Servers (Back to stock DCS) counts it. As in the setup
# and the app (DcsProcess.ParseCommandLine); one that cannot be read (it runs as administrator) counts.
function Test-DcsRunning([switch]$Servers) {
    foreach ($dcs in @(Get-Process -Name DCS -ErrorAction SilentlyContinue)) {
        $ignored = $false
        try {
            $ignored = $dcs.HasExited -eq $true
            if (-not $ignored -and -not $Servers) {
                $line = [string](Get-CimInstance -ClassName Win32_Process -Filter "ProcessId=$($dcs.Id)" -ErrorAction Stop).CommandLine
                $isFolder = $false
                foreach ($token in [regex]::Matches($line, '(?:[^\s"]|"[^"]*"?)+')) {
                    $word = $token.Value.Replace('"', '')
                    # The word after -w is the name of the Saved Games folder.
                    if ($isFolder) { $isFolder = $false } elseif ($word -in '-w', '--w') { $isFolder = $true }
                    elseif ($word -in '--server', '-server', '--norender', '-norender') { $ignored = $true }
                }
            }
        } catch { }
        if (-not $ignored) { return $true }
    }
    return $false
}
if ($Action -eq 'Install') {
    # DCS keeps the CPU Boost helper and the engine optimizations of the installed version in use while it runs.
    if (Test-DcsRunning) { throw 'Close DCS before installing or updating DCS Control.' }
    & (Join-Path $filesRoot 'DcsVr.Cli.exe') app-verify --source $payloadRoot
    # The program has just said why, and that stays the last line. Nothing was installed, no prerequisite either.
    if ($LASTEXITCODE -ne 0) { exit 1 }
}
if ($Action -eq 'Install' -and $InstallPrerequisites) {
    # A prerequisite that cannot be installed (a declined administrator prompt, no network) never stops the install or an
    # update: the app checks for both when it starts and says what is missing.
    foreach ($prerequisite in @(
        @{ Needed = -not $webViewVersion; Name = 'WebView2'; Url = 'https://go.microsoft.com/fwlink/p/?LinkId=2124703'; Arguments = '/silent /install' },
        @{ Needed = $needsCpp; Name = 'VisualCpp-x64'; Url = 'https://aka.ms/vc14/vc_redist.x64.exe'; Arguments = '/install /passive /norestart' })) {
        if (-not $prerequisite.Needed) { continue }
        try { Install-MicrosoftPrerequisite $prerequisite.Name $prerequisite.Url $prerequisite.Arguments }
        catch { Write-Output ("$($prerequisite.Name) was not installed: " + $_.Exception.Message) }
    }
}
if ($Action -eq 'Install') {
    Write-Output $(if (Get-WebViewVersion) { 'WebView2 Runtime detected.' } else { 'WebView2 Runtime missing. Install the Evergreen Runtime from https://developer.microsoft.com/microsoft-edge/webview2/ before opening the GUI.' })
    if ($needsCpp -and -not $InstallPrerequisites) { Write-Output 'Visual C++ x64 runtime 14.50 or newer is missing. Get it from Microsoft: https://aka.ms/vc14/vc_redist.x64.exe' }
}
if ($Action -eq 'Uninstall' -and $RestoreDcs) {
    # Without this, the engine hook in Saved Games\DCS\Scripts\Hooks and the DLSS 5 loader in DCS's bin stay active after
    # the app is gone. Run from the installation itself: Back to stock DCS needs its components to know its own files.
    if (Test-DcsRunning -Servers) { throw 'DCS is running. Close DCS, then uninstall again. Nothing was removed.' }
    Write-Output 'Putting DCS back to stock...'
    $restored = & (Join-Path $filesRoot 'DcsVr.Cli.exe') restore | Out-String
    if ($LASTEXITCODE -ne 0) {
        Write-Output $restored.Trim()
        throw 'DCS could not be put back to stock, so nothing was uninstalled. Open DCS Control and press Back to stock DCS to see why.'
    }
    Write-Output 'DCS is back to stock.'
}
# Uninstalling from the installation itself: its own program files are open while it runs, so the uninstaller runs
# from a temporary copy of the program (the files\ root, without components or documents).
$cliRoot = $filesRoot
$temporaryCli = $null
if ($Action -eq 'Uninstall' -and ([IO.Path]::GetFullPath($filesRoot).TrimEnd('\','/') + '\').StartsWith($installRoot + '\', [StringComparison]::OrdinalIgnoreCase)) {
    $temporaryCli = Join-Path ([IO.Path]::GetTempPath()) ('DcsControl-uninstall-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $temporaryCli -Force | Out-Null
    Get-ChildItem -LiteralPath $filesRoot -File | Copy-Item -Destination $temporaryCli
    $cliRoot = $temporaryCli
}
$realUninstallKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\DcsControl'
$applicationRoots = @($installRoot)
try {
    $cliArguments = @($command, '--source', $payloadRoot, '--destination', $installRoot)
    if ($Action -eq 'Uninstall') {
        $uninstallResult = & (Join-Path $cliRoot 'DcsVr.Cli.exe') @cliArguments --details
        $cliExit = $LASTEXITCODE
        $uninstallResult | Write-Output
        if ($cliExit -ne 0) { exit 1 }

        # Only the installer can prove a journal belongs to the former location. The Apps entry must still point there.
        $formerRoot = ($uninstallResult -join "`n" | ConvertFrom-Json).previousRoot
        if ($formerRoot -and (Test-Path -LiteralPath $UninstallKey)) {
            $registered = (Get-ItemProperty -LiteralPath $UninstallKey -Name InstallLocation -ErrorAction SilentlyContinue).InstallLocation
            if ($registered -and [IO.Path]::GetFullPath($registered).TrimEnd('\','/') -eq $formerRoot -and
                -not (Test-Path -LiteralPath $formerRoot)) { $applicationRoots += $formerRoot }
        }
    } else {
        if ($UninstallKey -ne $realUninstallKey) { $cliArguments += '--no-registered-state' }
        & (Join-Path $cliRoot 'DcsVr.Cli.exe') @cliArguments
        # The program has just said why, and that stays the last line (it rolls back what it had started).
        if ($LASTEXITCODE -ne 0) { exit 1 }
    }
} finally {
    if ($temporaryCli) { Remove-Item -LiteralPath $temporaryCli -Recurse -Force -ErrorAction SilentlyContinue }
}
if ($Action -eq 'Uninstall') {
    # The signed setups kept for Go back (state\setups, 90-180 MB) go with the installation; the rest of the state stays.
    # Only for the pilot's own installation (the standard folder, or the one the real Apps entry names): a test
    # installation in a scratch folder or with a scratch Apps key leaves the pilot's state alone. Also with -NoShortcut.
    $standard = [IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'Programs/DcsControl')).TrimEnd('\','/')
    $registered = if ($UninstallKey -eq $realUninstallKey -and (Test-Path -LiteralPath $UninstallKey)) { (Get-ItemProperty -LiteralPath $UninstallKey -Name InstallLocation -ErrorAction SilentlyContinue).InstallLocation }
    $ownInstall = $UninstallKey -eq $realUninstallKey -and ($installRoot -eq $standard -or ($registered -and $applicationRoots -contains [IO.Path]::GetFullPath($registered).TrimEnd('\','/')))
    # The state folder the app uses (ControlService.StateRootIn): the pre-rename DcsVrControl one while DcsControl is absent
    # or holds nothing but the engine module's resolve folder.
    $currentState = Join-Path $env:LOCALAPPDATA 'DcsControl'; $legacyState = Join-Path $env:LOCALAPPDATA 'DcsVrControl'
    $holdsState = @(Get-ChildItem -LiteralPath $currentState -Force -ErrorAction SilentlyContinue | Where-Object { $_.Name -ne 'resolve' }).Count -gt 0
    $stateRoot = if (-not $holdsState -and (Test-Path -LiteralPath $legacyState)) { $legacyState } else { $currentState }
    $setups = Join-Path $stateRoot 'setups'
    if ($ownInstall -and (Test-Path -LiteralPath $setups)) { Remove-Item -LiteralPath $setups -Recurse -Force -ErrorAction SilentlyContinue }
}
if ($NoShortcut -or $Action -eq 'Verify') { exit 0 }
$appPath = Join-Path $installRoot 'DcsControl.exe'
$shortcutPath = Join-Path $StartMenuFolder 'DCS Control.lnk'
$desktopPath = Join-Path $DesktopFolder 'DCS Control.lnk'
# Shortcuts go through Explorer's link object (IShellLinkW). WScript.Shell writes in the PC's ANSI code page: a folder with
# other letters is refused, or written with similar ones, and the shortcut then points nowhere.
function Get-ShellLink([string]$Path) {
    (New-Object -ComObject Shell.Application).Namespace([string](Split-Path -Parent $Path)).ParseName([string](Split-Path -Leaf $Path)).GetLink
}
# What a shortcut opens; nothing when there is none or it cannot be read.
function Get-ShortcutTarget([string]$Path) {
    if (Test-Path -LiteralPath $Path) { try { (Get-ShellLink $Path).Path } catch { } }
}
# A shortcut file with these bytes (none: a new one) that opens the app, read back.
function Set-AppLink([string]$Path, [byte[]]$Bytes) {
    [IO.File]::WriteAllBytes($Path, $Bytes)
    $link = Get-ShellLink $Path
    $link.Path = $appPath
    $link.WorkingDirectory = $installRoot
    $link.SetIconLocation($appPath, 0)
    $link.Save()
    if (-not [string]::Equals((Get-ShortcutTarget $Path), $appPath, [StringComparison]::OrdinalIgnoreCase)) { throw "Windows did not keep the path $appPath." }
}
# Made in the temporary folder, then put into place: one that does not open the app never replaces one that does. A
# shortcut that is there keeps what the pilot set on it (Run as administrator, a shortcut key, arguments); one that cannot
# be read is made new.
function New-AppShortcut([string]$Path) {
    if ($appPath.Length -gt 259) { throw "the installation folder's path is too long for a Windows shortcut." }
    $draft = Join-Path ([IO.Path]::GetTempPath()) ('DcsControl-' + [Guid]::NewGuid().ToString('N') + '.lnk')
    try {
        $kept = $false
        if (Test-Path -LiteralPath $Path) { try { Set-AppLink $draft ([IO.File]::ReadAllBytes($Path)); $kept = $true } catch { } }
        if (-not $kept) { Set-AppLink $draft @() }
        [IO.Directory]::CreateDirectory((Split-Path -Parent $Path)) | Out-Null
        [IO.File]::Copy($draft, $Path, $true)
    } finally { Remove-Item -LiteralPath $draft -Force -ErrorAction SilentlyContinue }
}
# The app itself is in place, or gone, by now: a shortcut that fails is said in the log and stops nothing.
function Invoke-ForShortcut([string]$Path, [string]$Done, [scriptblock]$Step) {
    try { & $Step } catch { Write-Output "The $(if ($Path -eq $desktopPath) { 'desktop' } else { 'Start menu' }) shortcut could not be ${Done}: $($_.Exception.GetBaseException().Message)" }
}
if ($Action -eq 'Install') {
    # The Apps & features entry (per user), before the shortcuts: Windows has no other way to uninstall the app. Uninstall
    # runs the installation's own files\Uninstall.cmd, which removes the owned files, the shortcuts and this entry. The
    # setup then points it at its own uninstaller (Uninstall DCS Control.exe).
    $manifest = Get-Content -LiteralPath (Join-Path $payloadRoot 'release-manifest.json') -Raw | ConvertFrom-Json
    $bytes = [long](($manifest.files | Measure-Object -Property bytes -Sum).Sum)
    New-Item -Path $UninstallKey -Force | Out-Null
    $entry = [ordered]@{
        DisplayName = 'DCS Control'; DisplayVersion = [string]$manifest.version; Publisher = 'NIGos'; InstallLocation = $installRoot
        DisplayIcon = $appPath + ',0'; UninstallString = '"' + (Join-Path $env:SystemRoot 'System32\cmd.exe') + '" /c ""' + (Join-Path $installRoot 'files\Uninstall.cmd') + '""'
        URLInfoAbout = 'https://github.com/NIGos/dcs-control'; HelpLink = 'https://github.com/NIGos/dcs-control/issues'
    }
    foreach ($name in $entry.Keys) { New-ItemProperty -Path $UninstallKey -Name $name -Value $entry[$name] -PropertyType String -Force | Out-Null }
    foreach ($name in 'NoModify','NoRepair') { New-ItemProperty -Path $UninstallKey -Name $name -Value 1 -PropertyType DWord -Force | Out-Null }
    New-ItemProperty -Path $UninstallKey -Name EstimatedSize -Value ([int][Math]::Ceiling($bytes / 1KB)) -PropertyType DWord -Force | Out-Null
    $wanted = @(); $unwanted = @()
    if ($NoStartMenuShortcut) { $unwanted += $shortcutPath } else { $wanted += $shortcutPath }
    if ($DesktopShortcut) { $wanted += $desktopPath } elseif ($NoDesktopShortcut) { $unwanted += $desktopPath }
    foreach ($path in $wanted) { Invoke-ForShortcut $path 'made' { New-AppShortcut $path } }
    # Shortcuts the pilot no longer wants: only ones that open this installation.
    foreach ($path in $unwanted) {
        if ((Get-ShortcutTarget $path) -eq $appPath) { Invoke-ForShortcut $path 'removed' { Remove-Item -LiteralPath $path } }
    }
    Write-Output "Installed DCS Control in $installRoot. No game or VR driver settings changed."
    # DCS Control was called DCS VR Control before 0.5.0: its default install and Start menu entry are replaced by this
    # one when this one goes to the default folder. Only that app's own files go (its uninstaller checks each one); your
    # DCS backups and profiles are kept.
    $earlierRoot = Join-Path $env:LOCALAPPDATA 'Programs/DcsVrControl'
    $earlierRemoved = $false
    $defaultRoot = [IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'Programs/DcsControl')).TrimEnd('\','/')
    if ($installRoot -eq $defaultRoot -and (Test-Path -LiteralPath (Join-Path $earlierRoot 'installation.json'))) {
        & (Join-Path $filesRoot 'DcsVr.Cli.exe') app-uninstall --destination $earlierRoot
        $earlierRemoved = $LASTEXITCODE -eq 0
        if ($earlierRemoved) { Write-Output "Removed the earlier DCS VR Control installation from $earlierRoot." } else { Write-Output "The earlier DCS VR Control installation in $earlierRoot was left in place; remove it from there if you no longer need it." }
    }
    # Its Start menu entry goes only with it: when that install was removed, or when the entry points nowhere.
    $earlierShortcut = Join-Path $StartMenuFolder 'DCS VR Control.lnk'
    if (Test-Path -LiteralPath $earlierShortcut) {
        $earlierTarget = Get-ShortcutTarget $earlierShortcut
        if ($earlierRemoved -or -not $earlierTarget -or -not (Test-Path -LiteralPath $earlierTarget)) { Remove-Item -LiteralPath $earlierShortcut -ErrorAction SilentlyContinue }
    }
} else {
    # Only shortcuts and an Apps & features entry that belong to this installation.
    $applicationPaths = @($applicationRoots | ForEach-Object { Join-Path $_ 'DcsControl.exe' })
    foreach ($path in $shortcutPath, $desktopPath) {
        if ($applicationPaths -contains (Get-ShortcutTarget $path)) { Invoke-ForShortcut $path 'removed' { Remove-Item -LiteralPath $path } }
    }
    $location = if (Test-Path -LiteralPath $UninstallKey) { (Get-ItemProperty -LiteralPath $UninstallKey -Name InstallLocation -ErrorAction SilentlyContinue).InstallLocation }
    if ($location -and $applicationRoots -contains [IO.Path]::GetFullPath($location).TrimEnd('\','/')) { Remove-Item -LiteralPath $UninstallKey -Recurse }
    Write-Output 'Owned application files removed. Game-mod backup state is retained.'
}
