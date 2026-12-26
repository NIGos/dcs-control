#Requires -Version 7
# Tests for scripts/check-personal-data.ps1 in a scratch git repository in TEMP, with its own local pattern file
# (DCSC_PERSONAL_PATTERNS): this checkout, its index and the real local file are never read or written.
#   pwsh -NoProfile -File scripts\test-check-personal-data.ps1
$ErrorActionPreference = 'Stop'
$repo = Join-Path ([IO.Path]::GetTempPath()) ("dcsc-personal-test-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path (Join-Path $repo 'scripts') | Out-Null
foreach ($file in 'check-personal-data.ps1', 'personal-data-patterns.ps1', 'personal-data-allow.txt') { Copy-Item -LiteralPath (Join-Path $PSScriptRoot $file) -Destination (Join-Path $repo 'scripts') }
$local = Join-Path $repo 'local-patterns.txt'
# A made-up value standing for a PC name: no real one is ever written here.
Set-Content -LiteralPath $local -Value 'pattern pcname ZEBRAHOST42' -Encoding utf8
# The local file stays out of the scanned files, as outside a real checkout.
Set-Content -LiteralPath (Join-Path $repo '.gitignore') -Value 'local-patterns.txt' -Encoding utf8
$saved = $env:DCSC_PERSONAL_PATTERNS
$env:DCSC_PERSONAL_PATTERNS = $local
$script:fail = 0; $script:pass = 0
function Check([string]$Name, [bool]$Ok) { if ($Ok) { $script:pass++ } else { $script:fail++; Write-Host "FAIL $Name" } }
function Invoke-Checker([string[]]$CheckerArgs) {
    $script:said = & pwsh -NoProfile -File (Join-Path $repo 'scripts/check-personal-data.ps1') @CheckerArgs 2>&1 | Out-String
    return $LASTEXITCODE
}
function Invoke-Git { & git.exe -C $repo @args *> $null; if ($LASTEXITCODE -ne 0) { throw "git $args failed" } }
function Reset-Index { Invoke-Git rm -r -q --cached --ignore-unmatch . ; Invoke-Git add scripts }
function Write-Bytes([string]$name, [Text.Encoding]$encoding, [string]$text) {
    [IO.File]::WriteAllBytes((Join-Path $repo $name), [byte[]]($encoding.GetPreamble() + $encoding.GetBytes($text)))
}
try {
    Invoke-Git init -q
    Invoke-Git config user.name test; Invoke-Git config user.email test@example.invalid
    Invoke-Git add scripts
    Check 'the checker itself is clean' ((Invoke-Checker @()) -eq 0)

    Set-Content -LiteralPath (Join-Path $repo 'clean.txt') -Value 'nothing here' -Encoding utf8
    Invoke-Git add clean.txt
    Check 'a clean staged file passes' ((Invoke-Checker @()) -eq 0)

    # (a) UTF-16 text: git grep -I takes it for binary.
    Write-Bytes 'le.txt' ([Text.Encoding]::Unicode) "line one`r`nbuilt on ZEBRAHOST42`r`n"
    Invoke-Git add le.txt
    Check 'UTF-16 LE staged: refused' ((Invoke-Checker @()) -eq 1)
    Reset-Index
    Write-Bytes 'be.txt' ([Text.Encoding]::BigEndianUnicode) "built on zebrahost42`n"
    Invoke-Git add be.txt
    Check 'UTF-16 BE staged: refused (case-insensitive)' ((Invoke-Checker @()) -eq 1)
    Reset-Index
    Write-Bytes 'clean16.txt' ([Text.Encoding]::Unicode) "nothing here`r`n"
    Invoke-Git add clean16.txt
    Check 'a clean UTF-16 file passes' ((Invoke-Checker @()) -eq 0)
    Reset-Index
    Check '-Paths reads UTF-16' ((Invoke-Checker @('-Paths', (Join-Path $repo 'le.txt'))) -eq 1)
    Check '-All reads UTF-16 on disk' ((Invoke-Checker @('-All')) -eq 1)
    Remove-Item -LiteralPath (Join-Path $repo 'le.txt'), (Join-Path $repo 'be.txt')

    # (b) A staged file's name, and the commit message.
    Set-Content -LiteralPath (Join-Path $repo 'notes-zebrahost42.txt') -Value 'nothing here' -Encoding utf8
    Invoke-Git add notes-zebrahost42.txt
    Check 'a staged file name: refused' ((Invoke-Checker @()) -eq 1)
    Reset-Index
    Check '-All checks file names' ((Invoke-Checker @('-All')) -eq 1)
    Check 'a refused file: the allow list is named' $script:said.Contains('personal-data-allow.txt')
    Remove-Item -LiteralPath (Join-Path $repo 'notes-zebrahost42.txt')
    Check '-All clean again' ((Invoke-Checker @('-All')) -eq 0)
    $message = Join-Path $repo 'COMMIT_EDITMSG'
    Set-Content -LiteralPath $message -Value "Fix the thing`n`nTested on ZEBRAHOST42" -Encoding utf8
    Check 'a commit message: refused' ((Invoke-Checker @('-MessageFile', $message)) -eq 1)
    Set-Content -LiteralPath $message -Value ("Fix the thing`n`nReported by someone@" + "gmail.com") -Encoding utf8  # built from parts: this file is checked too
    Check 'a commit message with an e-mail address: refused' ((Invoke-Checker @('-MessageFile', $message)) -eq 1)
    Check 'a refused message: how to go on, and not the allow list, which is for files' ($script:said.Contains('users.noreply.github.com') -and -not $script:said.Contains('personal-data-allow.txt'))
    Set-Content -LiteralPath $message -Value "Fix the thing`n`nCo-authored-by: someone <1+someone@users.noreply.github.com>" -Encoding utf8
    Check 'GitHub''s own noreply address passes' ((Invoke-Checker @('-MessageFile', $message)) -eq 0)
    Set-Content -LiteralPath $message -Value "Fix the thing`n# Please enter the commit message (ZEBRAHOST42 in a comment line)" -Encoding utf8
    Check 'git comment lines are not the message' ((Invoke-Checker @('-MessageFile', $message)) -eq 0)

    # (c) Without the local file the check fails.
    $env:DCSC_PERSONAL_PATTERNS = Join-Path $repo 'missing.txt'
    Check 'no local file: fails' ((Invoke-Checker @()) -eq 1)
    Set-Content -LiteralPath (Join-Path $repo 'empty.txt') -Value '' -Encoding utf8
    $env:DCSC_PERSONAL_PATTERNS = Join-Path $repo 'empty.txt'
    Check 'an empty local file is accepted' ((Invoke-Checker @()) -eq 0)
}
finally {
    $env:DCSC_PERSONAL_PATTERNS = $saved
    Remove-Item -LiteralPath $repo -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host "check-personal-data: $script:pass passed, $script:fail failed"
if ($script:fail) { exit 1 }
