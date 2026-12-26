#Requires -Version 7
# Tests for the hooks in .githooks and scripts/check.ps1 -Staged: real commits and merges in a scratch clone of this
# checkout (its own files, committed or not) in TEMP. No build, no DCS.
#   pwsh -NoProfile -File scripts\test-commit-hooks.ps1
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'python.ps1')
$scratch = Join-Path ([IO.Path]::GetTempPath()) "dcsc-hooks-$PID"
$clone = Join-Path $scratch 'clone'
$pass = 0; $fail = 0
function Check([string]$name, [bool]$ok, $output) {
    if ($ok) { $script:pass++; Write-Host "ok   $name" } else { $script:fail++; Write-Host "FAIL $name"; $output | Select-Object -Last 15 | ForEach-Object { Write-Host "     $_" } }
}
# git in the clone: what it printed, in $said; true when it worked.
function Invoke-InClone {
    $script:said = @(& git -C $clone -c user.name=test -c user.email=test -c commit.gpgsign=false @args 2>&1 | ForEach-Object { "$_" })
    return $LASTEXITCODE -eq 0
}
function Put([string]$path, [string]$text) {
    $full = Join-Path $clone $path
    [void](New-Item -ItemType Directory -Path (Split-Path -Parent $full) -Force)
    [IO.File]::WriteAllText($full, $text)
}
$before = $env:DCSC_PERSONAL_PATTERNS
try {
    [void](New-Item -ItemType Directory -Path $scratch -Force)
    $env:DCSC_PERSONAL_PATTERNS = Join-Path $scratch 'patterns.txt'; Set-Content -LiteralPath $env:DCSC_PERSONAL_PATTERNS -Value ''
    & git clone -q --shared --no-tags $root $clone 2>&1 | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'git clone failed' }
    foreach ($file in @(& git -C $root -c core.safecrlf=false diff --name-only HEAD) + @(& git -C $root ls-files --others --exclude-standard)) {
        $to = Join-Path $clone $file; $from = Join-Path $root $file
        if (Test-Path -LiteralPath $from) { [void](New-Item -ItemType Directory -Path (Split-Path -Parent $to) -Force); Copy-Item -LiteralPath $from -Destination $to -Force }
        elseif (Test-Path -LiteralPath $to) { Remove-Item -LiteralPath $to }
    }
    [void](Invoke-InClone config core.autocrlf false)
    [void](Invoke-InClone add -A); [void](Invoke-InClone commit -q --allow-empty -m 'this checkout')  # no hook yet
    [void](Invoke-InClone config core.hooksPath .githooks)

    Put 'src/Good.cs' "// fine`n"; [void](Invoke-InClone add -A)
    $ok = Invoke-InClone commit -q -m 'good'; Check 'a clean change is committed' $ok $said
    $start = (& git -C $clone rev-parse HEAD)

    $mine = "mine$PID.ps1"  # a name no file has, this one included
    Put "tools/$mine" "if (1) { 'x'`n"; Put 'src/Good.cs' "// still fine`n"; [void](Invoke-InClone add 'src/Good.cs')
    $ok = Invoke-InClone commit -q -m 'good'; Check 'a new file that is not staged stops nobody' $ok $said

    [void](Invoke-InClone add "tools/$mine")
    $ok = Invoke-InClone commit -q -m 'bad'
    Check 'a script that does not parse is refused, with its line' (-not $ok -and ($said -match "PROBLEM tools/${mine}:1:")) $said
    Check 'and the tool nobody names, with the way to allow it' (($said -match "WORSE unused\s+tools/$mine") -and ($said -match '--accept unused')) $said
    Check 'each failed check says how to go on' (@($said -match '^\s+-> ').Count -eq @($said -match '^==== ').Count -and ($said -match '^==== ')) $said

    [void](Invoke-InClone reset -q --hard $start); [void](Invoke-InClone checkout -q -b topic)
    Put 'src/Big.cs' ("// x`n" * 3000); [void](Invoke-InClone add -A); [void](Invoke-InClone commit -q --no-verify -m 'big'); [void](Invoke-InClone checkout -q -)
    Put 'src/Good.cs' "// other`n"; [void](Invoke-InClone add -A); [void](Invoke-InClone commit -q --no-verify -m 'other')
    $ok = Invoke-InClone merge -q --no-edit topic
    Check 'a merge without conflicts is checked too' (-not $ok -and ($said -match 'WORSE size\s+src/Big\.cs')) $said
    Invoke-Python -I (Join-Path $clone 'tools/ratchet.py') --accept size 'src/Big.cs' 'a test' | Out-Null
    [void](Invoke-InClone add 'tools/ratchet.txt')
    $ok = Invoke-InClone commit -q --no-edit
    Check 'with its reason the merge goes on, as a merge' ($ok -and @(& git -C $clone rev-list --parents -n 1 HEAD).Split(' ').Count -eq 3) $said

    $ok = Invoke-InClone commit -q --allow-empty -m ('reported by someone@' + 'gmail.com')
    Check 'personal data in the message is refused' (-not $ok) $said
}
finally {
    $env:DCSC_PERSONAL_PATTERNS = $before
    if (Test-Path -LiteralPath $scratch) { Remove-Item -LiteralPath $scratch -Recurse -Force }
}
Write-Host "commit hooks: $pass passed, $fail failed"
exit [int]($fail -gt 0)
