#Requires -Version 7
# scripts/layer-source.ps1 on a small made-up upstream checkout: the checkout becomes the pin plus our files, only what
# differs is written, a staged or stray state goes, and an edit made in the checkout by hand stops it.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'layer-source.ps1')
$failed = 0
function Check([string]$Name, [bool]$Ok) { if ($Ok) { Write-Host "ok   $Name" } else { Write-Host "FAIL $Name"; $script:failed++ } }
function Get-Error([scriptblock]$Run) { try { & $Run 6>$null | Out-Null; '' } catch { $_.Exception.Message } }
$scratch = Join-Path ([IO.Path]::GetTempPath()) "layer-source-$([guid]::NewGuid().ToString('N'))"
$checkout = Join-Path $scratch 'checkout'; $source = Join-Path $scratch 'source'
function Set-Text([string]$Path, [string]$Text) { [void](New-Item -ItemType Directory -Path (Split-Path -Parent $Path) -Force); [IO.File]::WriteAllText($Path, $Text) }
function Get-Text([string]$Path) { [IO.File]::ReadAllText((Join-Path $checkout $Path)) }
try {
    Set-Text "$checkout/.gitattributes" "* text=auto`n"; Set-Text "$checkout/.gitignore" "built/`n"
    Set-Text "$checkout/src/a.cpp" "one`ntwo`n"; Set-Text "$checkout/src/b.cpp" "left as upstream has it`n"
    & git -C $checkout init -q; & git -C $checkout add -A 2>$null
    & git -C $checkout -c user.name=test -c user.email=test@example.invalid -c commit.gpgsign=false -c core.hooksPath= commit -q -m pin
    Set-Text "$source/src/a.cpp" "one`n2`n"; Set-Text "$source/include/new.hpp" "ours`r`nmixed`n"
    # Left over: patched files, staged, with one of them edited again, and a file no source has.
    Set-Text "$checkout/src/a.cpp" "older`n"; Set-Text "$checkout/src/b.cpp" "older too`n"; Set-Text "$checkout/include/gone.hpp" "older`n"
    & git -C $checkout add -A 2>$null; Set-Text "$checkout/src/a.cpp" "older again`n"; Set-Text "$checkout/built/openvr.h" 'ignored'
    Sync-LayerSource $source $checkout 6>$null
    Check 'the pin plus our files, CRLF' ((Get-Text 'src/a.cpp') -ceq "one`r`n2`r`n" -and (Get-Text 'include/new.hpp') -ceq "ours`r`nmixed`r`n")
    Check 'a patched file no source has is upstream''s again' ((Get-Text 'src/b.cpp').TrimEnd() -ceq 'left as upstream has it')
    Check 'a stray file goes, an ignored one stays' (-not (Test-Path "$checkout/include/gone.hpp") -and (Test-Path "$checkout/built/openvr.h"))
    Check 'no drift' (-not @(Get-LayerSourceDrift $source $checkout).Count)
    $times = @{}; foreach ($file in 'src/a.cpp', 'include/new.hpp') { $times[$file] = [IO.File]::GetLastWriteTimeUtc("$checkout/$file") }
    Start-Sleep -Milliseconds 30; Set-Text "$source/src/a.cpp" "one`nthree`n"
    Sync-LayerSource $source $checkout 6>$null
    Check 'only the changed file is written' ((Get-Text 'src/a.cpp') -ceq "one`r`nthree`r`n" -and [IO.File]::GetLastWriteTimeUtc("$checkout/include/new.hpp") -eq $times['include/new.hpp'] -and [IO.File]::GetLastWriteTimeUtc("$checkout/src/a.cpp") -ne $times['src/a.cpp'])
    Set-Text "$checkout/src/b.cpp" "by hand`r`n"
    Check 'a hand edit of an upstream file is drift' (@(Get-LayerSourceDrift $source $checkout) -join ';' -eq 'not in the sources: src/b.cpp')
    Check 'and stops the sync, which leaves it there' ((Get-Error { Sync-LayerSource $source $checkout }) -match 'src/b\.cpp' -and (Get-Text 'src/b.cpp') -ceq "by hand`r`n")
    Sync-LayerSource $source $checkout -Force 6>$null
    Check '-Force puts it back' (-not @(Get-LayerSourceDrift $source $checkout).Count)
    Set-Text "$checkout/include/new.hpp" "by hand`r`n"
    Check 'so does an edit of one of our files' ((Get-Error { Sync-LayerSource $source $checkout }) -match 'include/new\.hpp')
    Check 'and it is drift' (@(Get-LayerSourceDrift $source $checkout) -contains 'different: include/new.hpp')
    Set-Text "$checkout/include/new.hpp" "ours`r`nmixed`r`n"
    Remove-Item -LiteralPath "$source/include/new.hpp"
    Sync-LayerSource $source $checkout 6>$null
    Check 'a file taken out of the sources goes from the checkout' (-not (Test-Path "$checkout/include/new.hpp"))
    Check 'an empty source folder stops it' ((Get-Error { Sync-LayerSource (Join-Path $scratch 'nothing') $checkout }) -match 'No layer sources')
} finally { Remove-Item -LiteralPath $scratch -Recurse -Force -ErrorAction SilentlyContinue }
if ($failed) { Write-Host "layer source: $failed check(s) failed"; exit 1 }
Write-Host 'layer source: all checks passed'
