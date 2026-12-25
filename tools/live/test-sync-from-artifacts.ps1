#Requires -Version 7
# Test of sync-from-artifacts.ps1 on a repository and an artifacts folder of its own in TEMP: which side of a file wins, that
# a removed file stays away, -Check, -Add, -Take and the personal-data rule. No DCS; this checkout is only read.
#   pwsh -NoProfile -File tools\live\test-sync-from-artifacts.ps1
$ErrorActionPreference = 'Stop'
$scratch = Join-Path ([IO.Path]::GetTempPath()) "live-sync-$(New-Guid)"; $repo = Join-Path $scratch 'repo'; $artifacts = Join-Path $scratch 'artifacts'
$audit = 'fable-audit-2026-12-07\live'; $script:fails = 0; $script:passes = 0
function Check([bool]$Ok, [string]$What) { if ($Ok) { $script:passes++ } else { $script:fails++; Write-Host "FAIL $What`n$script:said" } }
function Set-File([string]$Path, [string]$Text) { New-Item -ItemType Directory -Force (Split-Path $Path) | Out-Null; [IO.File]::WriteAllText($Path, $Text) }
function Set-Here([string]$Path, [string]$Text) { Set-File (Join-Path $repo "tools\live\$Path") $Text }
function Set-Work([string]$Path, [string]$Text) { Set-File (Join-Path $artifacts $Path) $Text }
function Get-Here([string]$Path) { $file = Join-Path $repo "tools\live\$Path"; if (Test-Path -LiteralPath $file) { [IO.File]::ReadAllText($file).Replace("`r`n", "`n") } }
function Invoke-Git { & git -C $repo -c user.name=test -c user.email=test@localhost -c core.hooksPath= -c core.safecrlf=false @args | Out-Null; if ($LASTEXITCODE) { throw "git $args" } }
function Save-Commit { Invoke-Git add -A; Invoke-Git commit -q -m x }
# The output of one sync, and its exit code in $script:code.
function Invoke-Sync { $script:said = (& pwsh -NoProfile -NonInteractive -File (Join-Path $repo 'tools\live\sync-from-artifacts.ps1') -Artifacts $artifacts @args 2>&1 | Out-String); $script:code = $LASTEXITCODE }
# Whether a name stands in the list under that heading.
function Test-Listed([string]$Heading, [string]$Name) { [regex]::IsMatch($script:said, "(?m)^$Heading[^\n]*:\r?\n(  [^\n]*\n)*?  $([regex]::Escape($Name))") }

$text = "# a script`nfirst = 1`nsecond = 2`nthird = 3`n"
$was = $env:DCSC_PERSONAL_PATTERNS
try {
    & git init -q $repo; if ($LASTEXITCODE) { throw 'git init failed' }
    foreach ($name in 'check-personal-data.ps1', 'personal-data-patterns.ps1', 'personal-data-allow.txt') { Set-File (Join-Path $repo "scripts\$name") ([IO.File]::ReadAllText((Join-Path $PSScriptRoot "..\..\scripts\$name"))) }
    Set-File (Join-Path $repo 'tools\live\sync-from-artifacts.ps1') ([IO.File]::ReadAllText((Join-Path $PSScriptRoot 'sync-from-artifacts.ps1')))
    Set-File (Join-Path $scratch 'patterns.txt') "pattern tester planted-tester`n"; $env:DCSC_PERSONAL_PATTERNS = Join-Path $scratch 'patterns.txt'
    foreach ($name in 'same', 'worked', 'mended', 'mendedthenworked', 'both', 'edited', 'temp') { Set-Here "readers\$name.py" $text }
    foreach ($name in 'closed', 'reopened') { Set-Here "rig\flights\$name.ps1" $text }
    Set-Here 'rig\go-fgdiag.ps1' $text; Set-Here 'rig\run-scenario-fgdiag.ps1' $text; Set-Here 'validation\prep.ps1' $text; Set-Here 'readers\specs\one.json' $text
    Save-Commit
    foreach ($name in 'mended', 'mendedthenworked', 'both') { Set-Here "readers\$name.py" "$($text)mend = 1`n" }
    Remove-Item (Join-Path $repo 'tools\live\rig\flights\closed.ps1'), (Join-Path $repo 'tools\live\rig\flights\reopened.ps1')
    Save-Commit
    Set-Here 'readers\edited.py' "$($text)by hand = 1`n"

    Set-Work "$audit\same.py" $text.Replace("`n", "`r`n")            # line ends are no difference
    Set-Work "$audit\worked.py" "$($text)new = 1`n"
    Set-Work "$audit\mended.py" $text
    Set-Work "$audit\mendedthenworked.py" "$($text)mend = 1`nnew = 1`n"
    Set-Work "$audit\both.py" "$($text)new = 1`n"
    Set-Work "$audit\edited.py" "$($text)new = 1`n"
    Set-Work "$audit\temp.py" "$($text)path = '$('Q:\Us' + 'ers\planted-tester\AppData\Local\Temp\flight')'`n"
    Set-Work "$audit\closed.ps1" $text
    Set-Work "$audit\reopened.ps1" "$($text)new = 1`n"
    Set-Work "$audit\fly-new.ps1" $text; Set-Work "$audit\fly-old.ps1" $text; Set-Work "$audit\fly-new.ps1.bak-1.ps1" $text
    [IO.File]::SetLastWriteTime((Join-Path $artifacts "$audit\fly-old.ps1"), (Get-Date).AddDays(-30))
    Set-Work "$audit\specs\one.json" "$($text)new = 1`n"
    Set-Work 'motion-study\fg-diag\go-fgdiag.ps1' "$($text)new = 1`n"; Set-Work 'motion-study\fg-diag\tools\run-scenario-fgdiag.ps1' "$($text)new = 1`n"

    # -Check says all of it and writes nothing.
    $before = & git -C $repo status --porcelain | Out-String
    Invoke-Sync -Check
    Check ($code -eq 3 -and $before -ceq (& git -C $repo status --porcelain | Out-String)) '-Check: exit 3 and no file changed'
    foreach ($name in 'worked.py', 'mendedthenworked.py', 'temp.py', 'one.json', 'go-fgdiag.ps1', 'run-scenario-fgdiag.ps1') { Check (Test-Listed 'newer in the working folder' $name) "-Check: $name is newer in the working folder" }
    Check ((Test-Listed 'git is newer' 'mended.py') -and -not (Test-Listed 'newer in the working folder' 'mended.py')) '-Check: a mend made in git is newer than the working copy'
    Check (Test-Listed 'changed on both sides' "both.py (last common version: ") '-Check: both sides changed'
    Check (Test-Listed 'changed on both sides' 'edited.py (not committed here)') '-Check: edited here and not committed'
    Check ((Test-Listed 'not in git' 'fly-new.ps1') -and (Test-Listed 'not in git' 'reopened.ps1')) '-Check: a new script, and a removed one that was worked on again'
    Check ($said -notmatch 'closed\.ps1' -and $said -notmatch 'bak-1' -and $said -notmatch 'fly-old' -and $said -match '\(1 older ones\)') '-Check: a removed script, a backup and an old script are not named'

    # The sync itself: the working copy's changes come in, nothing else moves.
    Invoke-Sync
    Check ($code -eq 0) 'sync: exit 0'
    Check ((Get-Here 'readers\worked.py') -ceq "$($text)new = 1`n" -and (Get-Here 'rig\go-fgdiag.ps1') -ceq "$($text)new = 1`n" -and (Get-Here 'readers\mendedthenworked.py') -ceq "$($text)mend = 1`nnew = 1`n") 'sync: work done in the working folder is copied'
    Check ((Get-Here 'readers\mended.py') -ceq "$($text)mend = 1`n" -and (Get-Here 'readers\both.py') -ceq "$($text)mend = 1`n" -and (Get-Here 'readers\edited.py') -ceq "$($text)by hand = 1`n") 'sync: a mend made in git and an edit here stay'
    Check ((Get-Here 'readers\temp.py').EndsWith('path = (Join-Path $env:TEMP ''flight'')' + "`n")) 'sync: a temp folder in the copy is $env:TEMP'
    Check (-not (Get-Here 'rig\flights\closed.ps1') -and -not (Get-Here 'rig\flights\fly-new.ps1')) 'sync: nothing removed comes back, nothing new comes in by itself'
    Check ((Get-Here 'validation\prep.ps1') -ceq $text -and $said -match ', 2 only in git') 'sync: a file without a working copy stays (here the sync itself too)'

    Invoke-Sync -Add 'fly-*.ps1,reopened.ps1'
    Check ($code -eq 0 -and (Get-Here 'rig\flights\fly-new.ps1') -ceq $text -and (Get-Here 'rig\flights\fly-old.ps1') -ceq $text -and (Get-Here 'rig\flights\reopened.ps1') -ceq "$($text)new = 1`n") '-Add brings new scripts'
    Invoke-Sync -Take 'both.py'
    Check ($code -eq 0 -and (Get-Here 'readers\both.py') -ceq "$($text)new = 1`n" -and (Get-Here 'readers\mended.py') -ceq "$($text)mend = 1`n") '-Take brings the working copy named, no other'
    Invoke-Sync -Add 'nobody.ps1'
    Check ($code -eq 1 -and $said -match 'nothing new is named nobody\.ps1') '-Add of a name that is not there: exit 1'

    Save-Commit; Set-Work "$audit\mended.py" "$($text)mend = 1`n"; Set-Work "$audit\edited.py" "$($text)by hand = 1`n"
    Invoke-Sync -Check
    Check ($code -eq 0) '-Check with nothing left to do: exit 0'

    $real = $artifacts; $artifacts = Join-Path $scratch 'nowhere'
    Invoke-Sync -Check; Check ($code -eq 0 -and $said -match 'no working copies on this PC') '-Check on a PC without the working copies: exit 0'
    Invoke-Sync; Check ($code -eq 1 -and $said -match 'artifacts folder not found') 'sync without the working copies: exit 1'
    $artifacts = $real

    Set-Work "$audit\worked.py" "$($text)new = 1`nwho = 'planted-tester'`n"
    Invoke-Sync
    Check ($code -eq 1 -and $said -match 'worked\.py:6: \[tester\]') 'personal data in a copy: exit 1, with the line'
}
finally {
    $env:DCSC_PERSONAL_PATTERNS = $was
    Remove-Item -LiteralPath $scratch -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host "sync-from-artifacts: $script:passes passed, $script:fails failed"
exit $(if ($script:fails) { 1 } else { 0 })
