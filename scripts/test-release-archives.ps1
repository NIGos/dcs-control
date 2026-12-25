#Requires -Version 7
# Tests what scripts/verify-release-archives.ps1 finds in the bytes of the published archives, on small ones made in TEMP:
# a key, the user profile path and the personal-data patterns, as UTF-8 and UTF-16, in a file, in a binary and in a ZIP
# inside the ZIP, and what it lets through. (The names it refuses, and the allow list: the app's own tests.)
#   pwsh -NoProfile -File scripts\test-release-archives.ps1 [-Script <another copy of the check>]
param([string]$Script = (Join-Path $PSScriptRoot 'verify-release-archives.ps1'))
$ErrorActionPreference = 'Stop'
$scratch = Join-Path ([IO.Path]::GetTempPath()) ("dcsc-archives-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$script:fail = 0; $script:pass = 0
function Check([string]$Name, [bool]$Ok, [string]$Detail) { if ($Ok) { $script:pass++ } else { $script:fail++; Write-Host "FAIL $Name$(if ($Detail) { ": $Detail" })" } }
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$utf8 = [Text.Encoding]::UTF8; $utf16 = [Text.Encoding]::Unicode
# Put together here: these files are in the sources ZIP and in the hook's reach themselves.
$key = '-----BEGIN PRIVATE' + ' KEY-----'; $mail = 'someone' + '@' + 'gmail.com'; $steam = '7656119' + '8000000001'
$home1 = [Environment]::GetFolderPath('UserProfile'); $word = 'xyzzy' + 'fixture'
function New-Zip([hashtable]$Entries) {
    $buffer = [IO.MemoryStream]::new(); $zip = [IO.Compression.ZipArchive]::new($buffer, 'Create', $true)
    foreach ($name in $Entries.Keys) { $stream = $zip.CreateEntry($name).Open(); [byte[]]$bytes = $Entries[$name] -is [string] ? $utf8.GetBytes($Entries[$name]) : $Entries[$name]; $stream.Write($bytes, 0, $bytes.Length); $stream.Dispose() }
    $zip.Dispose(); , $buffer.ToArray()
}
try {
    New-Item -ItemType Directory -Path $scratch -Force | Out-Null
    $version = & (Join-Path $PSScriptRoot 'version.ps1'); $top = "DcsControl-$version-win-x64/files"
    # The local patterns: one plain word, listed after the generic ones, and one that needs the whole list to be walked.
    [IO.File]::WriteAllText("$scratch/patterns.txt", "pattern fixture-word \b$word\b`nallow fixture-word docs/ALLOWED.md`n")
    $binary = [byte[]](0, 1, 2, 0, 255, 254) + $utf8.GetBytes("text $word text") + [byte[]](0, 0)
    # UTF-16 behind an even number of bytes, as in a resource or a .reg file.
    $wide = [byte[]](0xFF, 0xFE) + $utf16.GetBytes("a line with $word in it")
    $cases = @(
        @{ Name = 'nothing in it'; Release = @{ 'readme.txt' = 'plain' }; Says = '' }
        @{ Name = 'a word, UTF-8'; Release = @{ 'a.txt' = "a $word b" }; Says = 'personal data (fixture-word' }
        @{ Name = 'a word, UTF-16'; Release = @{ 'a.reg' = $wide }; Says = 'personal data (fixture-word' }
        @{ Name = 'a word in a binary'; Release = @{ 'a.dll' = $binary }; Says = 'personal data (fixture-word' }
        @{ Name = 'a word in a ZIP inside'; Release = @{ 'inner.zip' = New-Zip @{ 'deep/a.txt' = "a $word b" } }; Says = 'inner.zip/deep/a.txt holds personal data (fixture-word' }
        @{ Name = 'an e-mail, UTF-8'; Release = @{ 'a.txt' = "by $mail" }; Says = 'personal data (email' }
        @{ Name = 'an e-mail, UTF-16'; Release = @{ 'a.txt' = $utf16.GetBytes("by $mail ") }; Says = 'personal data (email' }
        @{ Name = 'a Steam ID'; Release = @{ 'a.lua' = "id = $steam" }; Says = 'personal data (steam' }
        @{ Name = 'a key'; Release = @{ 'a.pem' = "$key`nx" }; Says = 'a.pem holds a private key' }
        @{ Name = 'a key in a ZIP inside'; Release = @{ 'inner.zip' = New-Zip @{ 'a.pem' = $key } }; Says = 'inner.zip/a.pem holds a private key' }
        @{ Name = 'the profile path'; Release = @{ 'a.pdb' = "x $($home1.ToUpperInvariant())\src" }; Says = 'user profile path.' }
        @{ Name = 'the profile path, / and UTF-16'; Release = @{ 'a.pdb' = $utf16.GetBytes("x $($home1.Replace('\', '/'))/src") }; Says = 'user profile path (UTF-16)' }
        @{ Name = 'an allowed file'; Release = @{ 'docs/ALLOWED.md' = "a $word b" }; Says = '' }
        @{ Name = 'an allowed file with something else'; Release = @{ 'docs/ALLOWED.md' = "a $word $mail" }; Says = 'personal data (email' }
        @{ Name = 'sources: an author''s e-mail in an upstream tree'; Release = @{ 'a.txt' = 'x' }; Sources = @{ 'upstream/lib/AUTHORS' = "by $mail" }; Says = '' }
        @{ Name = 'sources: another word in an upstream tree'; Release = @{ 'a.txt' = 'x' }; Sources = @{ 'upstream/lib/AUTHORS' = "by $mail, $word" }; Says = 'personal data (fixture-word' }
        @{ Name = 'sources: an e-mail beside it'; Release = @{ 'a.txt' = 'x' }; Sources = @{ 'manager/x/AUTHORS' = "by $mail" }; Says = 'personal data (email' }
    )
    for ($i = 0; $i -lt $cases.Count; $i++) {
        $case = $cases[$i]; $case.Folder = "$scratch/$i"; New-Item -ItemType Directory -Path $case.Folder | Out-Null
        $entries = @{}; foreach ($name in $case.Release.Keys) { $entries["$top/$name"] = $case.Release[$name] }
        $files = @{ "DcsControl-$version-win-x64.zip" = New-Zip $entries }; if ($case.Sources) { $files["DcsControl-$version-sources.zip"] = New-Zip $case.Sources }
        foreach ($name in $files.Keys) { [IO.File]::WriteAllBytes("$($case.Folder)/$name", $files[$name]); (Get-FileHash -LiteralPath "$($case.Folder)/$name").Hash.ToLowerInvariant() | Set-Content -LiteralPath "$($case.Folder)/$name.sha256" }
        Set-Content -LiteralPath "$($case.Folder)/DcsControl-$version-Setup.exe" -Value 'no setup'
    }
    $env0 = $env:DCSC_PERSONAL_PATTERNS; $env:DCSC_PERSONAL_PATTERNS = "$scratch/patterns.txt"
    try { $results = $cases | ForEach-Object -ThrottleLimit 6 -Parallel { [pscustomobject]@{ Name = $_.Name; Text = @(& pwsh -NoProfile -Command "try { & '$using:Script' -ReleaseFolder '$($_.Folder)' } catch { `$_.Exception.Message; exit 1 }" 2>&1 | ForEach-Object { "$_" }) -join ' '; Exit = $LASTEXITCODE } } }
    finally { if ($null -eq $env0) { Remove-Item env:DCSC_PERSONAL_PATTERNS } else { $env:DCSC_PERSONAL_PATTERNS = $env0 } }
    foreach ($case in $cases) {
        $one = $results | Where-Object Name -EQ $case.Name
        # One with nothing to find goes on to the next check, which these small archives do not pass.
        if ($case.Says) { Check $case.Name ($one.Exit -ne 0 -and $one.Text.Contains($case.Says)) $one.Text }
        else { Check $case.Name ($one.Exit -ne 0 -and $one.Text -notmatch 'holds (personal data|a private key|the build machine)' -and $one.Text.Contains($(if ($case.Sources) { 'The sources ZIP does not have' } else { 'DcsControl-' + $version + '-Setup.exe.sha256 is missing' }))) $one.Text }
    }
} finally { Remove-Item -LiteralPath $scratch -Recurse -Force -ErrorAction SilentlyContinue }
Write-Host "test-release-archives: $($script:pass) passed, $($script:fail) failed"
exit $(if ($script:fail) { 1 } else { 0 })
