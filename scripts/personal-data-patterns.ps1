# Dot-sourced by scripts/check-personal-data.ps1 (before a commit) and scripts/verify-release-archives.ps1 (the files
# that get published): one definition of the personal-data patterns and their allow list.
#   Get-PersonalDataPatterns -> @{ Patterns = [ordered]@{ name = regex }; Allow = @(@{ Name; Glob }); LocalFile; HasLocal }
#   Test-PersonalDataAllowed $set $name $path -> whether an allow entry covers that pattern at that path.
# The generic patterns live here; the values that identify one person live OUTSIDE the repository, in a local file
# (DCSC_PERSONAL_PATTERNS, else %USERPROFILE%\.dcs-control\personal-data.txt), see scripts/check-personal-data.ps1.

function Get-PersonalDataPatterns {
    $patterns = [ordered]@{
        # Any Windows user folder written as a path is fine (docs use %USERPROFILE%); an e-mail address is not.
        'email'          = '\b[\w.+-]+@(gmail|outlook|hotmail|live|yahoo|icloud|proton)\.\w+\b'
        'steam-library'  = '\b[A-Z]:[\\/]+SteamLibrary\b'
        # Any Steam ID (SteamID64): Steam's API prints the pilot's into DCS's output, which the rig runs capture.
        'steam-id'       = '(?<!\d)7656119\d{10}(?!\d)'
    }
    $allow = @()
    $allowFile = Join-Path $PSScriptRoot 'personal-data-allow.txt'
    if (Test-Path -LiteralPath $allowFile) {
        $allow = @(Get-Content -LiteralPath $allowFile | ForEach-Object { $_.Trim() } | Where-Object { $_ -and -not $_.StartsWith('#') } | ForEach-Object {
            $name, $glob = $_ -split '\s+', 2
            [pscustomobject]@{ Name = $name; Glob = $glob.Replace('\', '/') }
        })
    }
    $localFile = if ($env:DCSC_PERSONAL_PATTERNS) { $env:DCSC_PERSONAL_PATTERNS } else { Join-Path $env:USERPROFILE '.dcs-control\personal-data.txt' }
    $hasLocal = Test-Path -LiteralPath $localFile
    if ($hasLocal) {
        foreach ($line in Get-Content -LiteralPath $localFile) {
            $line = $line.Trim(); if (-not $line -or $line.StartsWith('#')) { continue }
            $kind, $name, $value = $line -split '\s+', 3
            if (-not $value) { throw "personal-data patterns: bad line in the local file: $line" }
            if ($kind -eq 'pattern') { $patterns[$name] = $value }
            elseif ($kind -eq 'allow') { $allow += [pscustomobject]@{ Name = $name; Glob = $value.Replace('\', '/') } }
            else { throw "personal-data patterns: unknown entry '$kind' in the local file (pattern or allow)" }
        }
    }
    # The checker, this file and the allow list name only generic patterns; the local file is not in the repository.
    $allow += [pscustomobject]@{ Name = '*'; Glob = 'scripts/check-personal-data.ps1' }
    $allow += [pscustomobject]@{ Name = '*'; Glob = 'scripts/personal-data-patterns.ps1' }
    @{ Patterns = $patterns; Allow = $allow; LocalFile = $localFile; HasLocal = $hasLocal }
}

function Test-PersonalDataAllowed($set, [string]$name, [string]$path) {
    foreach ($entry in $set.Allow) { if (($entry.Name -eq '*' -or $entry.Name -eq $name) -and $path -like $entry.Glob) { return $true } }
    return $false
}
