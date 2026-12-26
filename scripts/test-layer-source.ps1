#Requires -Version 7
# scripts/layer-source.ps1 on a small made-up upstream checkout: the checkout becomes the pin plus our files, only what
# differs is written, a staged or stray state goes, and no edit made in the checkout by hand is lost without a word.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'layer-source.ps1')
$failed = 0
function Check([string]$Name, [bool]$Ok, [string]$Said) { if ($Ok) { Write-Host "ok   $Name" } else { Write-Host "FAIL $Name$(if ($Said) { " ($Said)" })"; $script:failed++ } }
function Get-Error([scriptblock]$Run) { try { & $Run 6>$null 3>$null | Out-Null; '' } catch { $_.Exception.Message } }
$scratch = Join-Path ([IO.Path]::GetTempPath()) "layer-source-$([guid]::NewGuid().ToString('N'))"
$ours = Join-Path $scratch 'ours'; $source = "$ours/native/made/source"; $checkout = "$ours/external/made"
function Set-Text([string]$Path, [string]$Text) { [void](New-Item -ItemType Directory -Path (Split-Path -Parent $Path) -Force); [IO.File]::WriteAllText($Path, $Text) }
function Get-Text([string]$Path) { [IO.File]::ReadAllText((Join-Path $checkout $Path)) }
function Save-Commit([string]$Repository, [string]$Message) {
    & git -C $Repository add -A 2>$null
    & git -C $Repository -c user.name=test -c user.email=test@example.invalid -c commit.gpgsign=false -c core.hooksPath= commit -q -m $Message
}
function New-Checkout {
    if (Test-Path -LiteralPath $checkout) { Remove-Item -LiteralPath $checkout -Recurse -Force }
    Set-Text "$checkout/.gitattributes" "* text=auto`n"; Set-Text "$checkout/.gitignore" "built/`n"
    Set-Text "$checkout/src/a.cpp" "one`ntwo`n"; Set-Text "$checkout/src/b.cpp" "left as upstream has it`n"; Set-Text "$checkout/src/made.hpp" "upstream's bytecode`n"
    & git -C $checkout init -q; Save-Commit $checkout 'pin'
    $layer.Pin = "$(& git -C $checkout rev-parse HEAD)".Trim()
}
try {
    $layer = [pscustomobject]@{ Name = 'Made'; Function = 'Get-MadeLayer'; Pin = ''; Source = $source; Checkout = $checkout; Own = [ordered]@{ 'src/own.h' = "$ours/native/made/own.h" }
        Scope = '.'; Ignore = @('src/made.hpp'); LineEnd = "`r`n" }
    # Our repository: an older state of the sources, then today's.
    & git init -q $ours; Set-Text "$ours/.gitignore" "external/`n"
    Set-Text "$source/src/a.cpp" "older`n"; Set-Text "$source/src/b.cpp" "older too`n"; Set-Text "$source/include/gone.hpp" "older`n"; Set-Text "$ours/native/made/own.h" "own, older`n"
    Save-Commit $ours 'older'
    Remove-Item -LiteralPath "$source/src/b.cpp", "$source/include/gone.hpp"
    Set-Text "$source/src/a.cpp" "one`n2`n"; Set-Text "$source/include/new.hpp" "ours`r`nmixed`n"; Set-Text "$ours/native/made/own.h" "own`n"
    Save-Commit $ours 'today'

    # ---- A worktree of before the record: patched files of an older state, staged, one of them with other line ends -------
    New-Checkout
    Set-Text "$checkout/src/a.cpp" "older`r`n"; Set-Text "$checkout/src/b.cpp" "older too`n"; Set-Text "$checkout/include/gone.hpp" "older`n"; Set-Text "$checkout/src/own.h" "own, older`n"
    & git -C $checkout add -A 2>$null; Set-Text "$checkout/built/openvr.h" 'ignored'
    Sync-LayerSource $layer 6>$null
    Check 'an older state of our sources gives way without -Force' ((Get-Text 'src/a.cpp') -ceq "one`r`n2`r`n")
    Check 'the pin plus our files, CRLF' ((Get-Text 'include/new.hpp') -ceq "ours`r`nmixed`r`n" -and (Get-Text 'src/own.h') -ceq "own`r`n")
    Check 'a patched file no source has is upstream''s again' ((Get-Text 'src/b.cpp').TrimEnd() -ceq 'left as upstream has it')
    Check 'a stray file goes, an ignored one stays' (-not (Test-Path "$checkout/include/gone.hpp") -and (Test-Path "$checkout/built/openvr.h"))
    Check 'no drift' (-not @(Get-LayerSourceDrift $layer).Count)
    Check 'a script of before starts from the pin again' ((Get-Content -LiteralPath "$checkout/.git/dcs-control-patches" -Raw).Trim() -eq 'native-source synced')

    # ---- The same first sync, with edits by hand: each stops it, and nothing at all was changed ------------------------------
    foreach ($case in @(@{ What = 'one of our files'; Path = 'src/a.cpp' }, @{ What = 'an upstream file'; Path = 'src/b.cpp' }, @{ What = 'a new file of ours'; Path = 'include/new.hpp' },
            @{ What = 'a file kept flat in native'; Path = 'src/own.h' }, @{ What = 'a file nobody else has'; Path = 'src/mine.cpp' })) {
        New-Checkout
        Set-Text "$checkout/src/a.cpp" "older`n"; Set-Text "$checkout/$($case.Path)" "by hand`n"
        & git -C $checkout add -A 2>$null
        $said = Get-Error { Sync-LayerSource $layer }
        Check "first sync: an edit of $($case.What) stops it, by name" ($said.Contains($case.Path) -and (Get-Text $case.Path) -ceq "by hand`n") $said
        Check "first sync: and nothing was touched ($($case.Path))" (($case.Path -eq 'src/a.cpp' -or (Get-Text 'src/a.cpp') -ceq "older`n") -and -not (Test-Path "$checkout/.git/dcs-control-source") -and @(& git -C $checkout diff --cached --name-only).Count -gt 0)
        $warned = @(Sync-LayerSource $layer -Force 6>$null 3>&1) -join ' '
        Check "first sync: -Force goes on and names it ($($case.Path))" ($warned.Contains($case.Path) -and -not @(Get-LayerSourceDrift $layer).Count) $warned
    }
    Check 'the message says how to see, keep and drop it' ($said.Contains('git diff --no-index') -and $said.Contains('Keep it:') -and $said.Contains('Sync-LayerSource (Get-MadeLayer) -Force'))

    # ---- Later syncs ---------------------------------------------------------------------------------------------------------------
    $times = @{}; foreach ($file in 'src/a.cpp', 'include/new.hpp') { $times[$file] = [IO.File]::GetLastWriteTimeUtc("$checkout/$file") }
    $hashBefore = Get-LayerSourceHash $layer
    Start-Sleep -Milliseconds 30; Set-Text "$source/src/a.cpp" "one`nthree`n"
    Sync-LayerSource $layer 6>$null
    Check 'only the changed file is written' ((Get-Text 'src/a.cpp') -ceq "one`r`nthree`r`n" -and [IO.File]::GetLastWriteTimeUtc("$checkout/include/new.hpp") -eq $times['include/new.hpp'] -and [IO.File]::GetLastWriteTimeUtc("$checkout/src/a.cpp") -ne $times['src/a.cpp'])
    Check 'the hash of the sources moved with it' ((Get-LayerSourceHash $layer) -ne $hashBefore)
    Set-Text "$source/src/a.cpp" "one`nfour`n"
    Sync-LayerSource $layer 6>$null
    Check 'what the last sync wrote is no edit, committed or not' ((Get-Text 'src/a.cpp') -ceq "one`r`nfour`r`n")
    Set-Text "$checkout/src/b.cpp" "by hand`r`n"
    Check 'a hand edit of an upstream file is drift' (@(Get-LayerSourceDrift $layer) -join ';' -eq 'not in the sources: src/b.cpp')
    Check 'and stops the sync, which leaves it there' ((Get-Error { Sync-LayerSource $layer }) -match 'src/b\.cpp' -and (Get-Text 'src/b.cpp') -ceq "by hand`r`n")
    Sync-LayerSource $layer -Force 6>$null 3>$null
    Check '-Force puts it back' (-not @(Get-LayerSourceDrift $layer).Count)
    Set-Text "$checkout/include/new.hpp" "by hand`r`n"
    Check 'so does an edit of one of our files' ((Get-Error { Sync-LayerSource $layer }) -match 'include/new\.hpp')
    Check 'and it is drift' (@(Get-LayerSourceDrift $layer) -contains 'different: include/new.hpp')
    Remove-Item -LiteralPath "$source/include/new.hpp"
    Check 'also when the file was taken out of the sources' ((Get-Error { Sync-LayerSource $layer }) -match 'include/new\.hpp' -and (Get-Text 'include/new.hpp') -ceq "by hand`r`n")
    Set-Text "$checkout/include/new.hpp" "ours`r`nmixed`r`n"
    Sync-LayerSource $layer 6>$null
    Check 'a file taken out of the sources goes from the checkout' (-not (Test-Path "$checkout/include/new.hpp"))
    Remove-Item -LiteralPath "$checkout/src/own.h", "$checkout/src/b.cpp"
    Check 'a missing file is drift' ((@(Get-LayerSourceDrift $layer) -join ';') -eq 'missing: src/own.h;not in the sources: src/b.cpp') (@(Get-LayerSourceDrift $layer) -join ';')
    Sync-LayerSource $layer 6>$null
    Check 'and comes back' (-not @(Get-LayerSourceDrift $layer).Count)

    # ---- A sync killed half-way: some files new, some old, the record of before the end; then another source edit ----------------
    Set-Text "$source/src/a.cpp" "one`nfive`n"; Set-Text "$ours/native/made/own.h" "own five`n"
    $locked = [IO.File]::Open("$checkout/src/own.h", 'Open', 'Read', 'Read')
    try { $said = Get-Error { Sync-LayerSource $layer } } finally { $locked.Dispose() }
    Check 'killed: one file new, one old' ($said -and (Get-Text 'src/a.cpp') -ceq "one`r`nfive`r`n" -and (Get-Text 'src/own.h') -ceq "own`r`n") $said
    Set-Text "$source/src/a.cpp" "one`nsix`n"; Set-Text "$ours/native/made/own.h" "own six`n"
    $said = Get-Error { Sync-LayerSource $layer }
    Check 'killed: the next sync takes neither for an edit' (-not $said -and (Get-Text 'src/a.cpp') -ceq "one`r`nsix`r`n" -and (Get-Text 'src/own.h') -ceq "own six`r`n") $said

    # ---- Files the build makes, line ends, the pin ------------------------------------------------------------------------------------
    Set-Text "$checkout/src/made.hpp" "made here`n"
    Sync-LayerSource $layer 6>$null
    Check 'a file the build makes is left alone and is no drift' ((Get-Text 'src/made.hpp') -ceq "made here`n" -and -not @(Get-LayerSourceDrift $layer).Count)
    Set-Text "$source/src/made.hpp" "ours`n"
    Check 'and cannot be a source file too' ((Get-Error { Sync-LayerSource $layer }) -match 'made by the build')
    Remove-Item -LiteralPath "$source/src/made.hpp"
    Set-Text "$source/src/own.h" "twice`n"
    Check 'a file in both places of ours stops it' ((Get-Error { Sync-LayerSource $layer }) -match 'there twice')
    Remove-Item -LiteralPath "$source/src/own.h"
    [IO.File]::WriteAllBytes("$source/src/icon.bin", [byte[]](10, 0, 10, 13))
    $layer.LineEnd = "`n"; Sync-LayerSource $layer 6>$null
    Check 'a layer with LF files (Cheeky)' ((Get-Text 'src/a.cpp') -ceq "one`nsix`n" -and -not @(Get-LayerSourceDrift $layer).Count)
    Check 'a binary file keeps its bytes' (([IO.File]::ReadAllBytes("$checkout/src/icon.bin") -join ',') -eq '10,0,10,13')
    $pin = $layer.Pin; $layer.Pin = '0123456789abcdef0123456789abcdef01234567'
    Check 'another commit than the pin stops it and is drift' ((Get-Error { Sync-LayerSource $layer }) -match 'not at the pinned' -and "$(Get-LayerSourceDrift $layer)" -match 'not at the pinned')
    $layer.Pin = $pin; $layer.Checkout = "$ours/external/nothing"; [void](New-Item -ItemType Directory -Path $layer.Checkout)
    Set-Text "$ours/staged.txt" 'staged'; & git -C $ours add staged.txt 2>$null
    Check 'a folder without a checkout: our own repository is not taken for it' ((Get-Error { Sync-LayerSource $layer }) -match 'no Made checkout' -and "$(Get-LayerSourceDrift $layer)" -match 'no Made checkout' -and @(& git -C $ours diff --cached --name-only) -contains 'staged.txt')
    $layer.Source = Join-Path $scratch 'nothing'
    Check 'an empty source folder stops it' ((Get-Error { Sync-LayerSource $layer }) -match 'No layer sources')

    # ---- The real layers ---------------------------------------------------------------------------------------------------------------
    foreach ($real in Get-SourceLayers) {
        $files = Get-LayerFiles $real
        Check "$($real.Name): a full pin, sources, and the function its message names" ($real.Pin -match '^[0-9a-f]{40}$' -and $files.Count -gt 10 -and (& $real.Function).Name -eq $real.Name)
    }
    $flat = @(Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot '../native/quadviews') -File -Filter 'dcsvr_*' | ForEach-Object { "openxr-api-layer/$($_.Name)" } | Sort-Object)
    Check 'every layer answers for its whole checkout' (-not @(Get-SourceLayers | Where-Object Scope -ne '.').Count)
    Check 'Quad Views: every file of ours in native/quadviews goes into the checkout' (($flat -join ',') -eq (@((Get-QuadViewsLayer).Own.Keys | Sort-Object) -join ','))
} finally { Remove-Item -LiteralPath $scratch -Recurse -Force -ErrorAction SilentlyContinue }
if ($failed) { Write-Host "layer source: $failed check(s) failed"; exit 1 }
Write-Host 'layer source: all checks passed'
