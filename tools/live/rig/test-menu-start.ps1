#Requires -Version 7
# test-menu-start.ps1 (2026-12-16): the runner's side of a start from DCS's main menu (menu_start\menu-start.ps1) on planted files: the plugin
# in and out, options.lua put right, and the wait for the menu with a background job in the part of the menu script. No DCS, nothing of the
# pilot's is read or written. It cannot say whether DCS takes the plugin: that is the first live try. About half a minute.
#   pwsh -NoProfile -File test-menu-start.ps1 [-Runner <run-scenario-fgdiag.ps1 or its .next>]
param([string]$Runner = (Join-Path $PSScriptRoot 'run-scenario-fgdiag.ps1'))
$ErrorActionPreference = 'Stop'
$script:fails = 0
function Check([bool]$Ok, [string]$What, $Detail = '') { if ($Ok) { "PASS $What" } else { $script:fails++; "FAIL $What | $Detail" } }
$From = Join-Path $PSScriptRoot 'menu_start'
. (Join-Path $From 'menu-start.ps1')
$tmp = Join-Path ([IO.Path]::GetTempPath()) "menustart-$PID"; $sg = Join-Path $tmp 'DCS'; $run = Join-Path $tmp 'run'
New-Item -ItemType Directory -Force (Join-Path $sg 'Mods\tech\Other'), (Join-Path $sg 'Config'), $run | Out-Null
$flag = Join-Path $run 'menu.flag'
function State([string]$Phase, [int]$Ticks, [string]$Why = '', [string]$End = '1') { "phase=$Phase`nt=1.0`nticks=$Ticks`nmenuSince=`nlogin=ok`nnote=`nwhy=$Why`nend=$End`n" }
# $Steps: @(@(<ms to wait>, <text of the state file>), ...). Returns 'ready' or what was thrown.
function Try-Wait($Steps, [scriptblock]$Gone = { $false }, [string]$LogText = '', [hashtable]$Lim = @{}) {
  Remove-Item "$flag.state" -Force -ErrorAction SilentlyContinue; $script:said = @()
  $l = @{ First = 2; Up = 8; Blocked = 1.5; Still = 2; StillLoad = 4; PollMs = 50 }; foreach ($k in $Lim.Keys) { $l[$k] = $Lim[$k] }
  $job = Start-ThreadJob { param($f, $st) foreach ($x in $st) { Start-Sleep -Milliseconds $x[0]; [IO.File]::WriteAllText($f, $x[1]) } } -ArgumentList "$flag.state", $Steps
  try { (Wait-Menu $flag $Gone { } { $LogText } { param($m) $script:said += $m } $l).phase } catch { "$_" } finally { $job | Remove-Job -Force }
}
try {
  foreach ($f in $Runner, (Join-Path $From 'menu-start.ps1')) { $e = $null; [void][Management.Automation.Language.Parser]::ParseFile($f, [ref]$null, [ref]$e); Check (-not $e.Count) "$(Split-Path $f -Leaf) parses" $(if ($e.Count) { "line $($e[0].Extent.StartLineNumber) $($e[0].Message)" }) }
  $rt = Get-Content -LiteralPath $Runner -Raw
  Check ($rt.Contains("if (`$Rec.menuStart) { '' } else { `"--mission ")) 'the runner leaves --mission out only for a menu start'
  Check ($rt -match '(?s)\{ Start-FromMenu \$RunDir \$Rec \$proc \$menuFlag \}\r?\n  \$t0 = Get-Date; \$passed = \$false[^\n]*\n  while \(\(\(Get-Date\) - \$t0\)\.TotalSeconds -lt 400\)') 'the 400 s of the load count from the sent mission'

  Check (-not @(Test-MenuFiles $From).Count -and @(Test-MenuFiles $tmp).Count -eq 2) 'the files are there, missing ones are named'
  $dir = Install-MenuPlugin $From $sg $flag 'E:\a b\c.miz'
  $b = [IO.File]::ReadAllBytes($flag)
  Check ((Test-Path (Join-Path $dir 'entry.lua')) -and (Test-Path (Join-Path $dir 'Options\optionsDb.lua'))) 'the plugin is in Mods\tech' $dir
  Check ($b[0] -eq [byte][char]'m' -and [IO.File]::ReadAllText($flag) -eq "mission=E:\a b\c.miz`nstable=10`nvia=run`n") 'the flag file, without a BOM' ([IO.File]::ReadAllText($flag))
  $w = Remove-MenuPlugin $sg; Check ($w -eq '' -and -not (Test-Path $dir) -and (Test-Path (Join-Path $sg 'Mods\tech\Other'))) 'and out again, the neighbours stay' $w
  Check ((Remove-MenuPlugin $sg) -eq '') 'nothing there: nothing to do'
  [void](Install-MenuPlugin $From $sg $flag 'x'); 'y' | Set-Content (Join-Path $dir 'own.txt'); $w = Remove-MenuPlugin $sg
  Check ($w -match 'not ours' -and (Test-Path (Join-Path $dir 'own.txt')) -and -not (Test-Path (Join-Path $dir 'entry.lua'))) 'a file that is not ours stays and is named' $w

  $opt = Join-Path $sg 'Config\options.lua'; $bef = Join-Path $run 'options-before.lua'
  $head = "options = {`r`n`t[`"miscellaneous`"] = {`r`n`t`t[`"autologin`"] = true,`r`n`t},`r`n`t[`"plugins`"] = {`r`n"; $tail = "`t`t[`"Tacview`"] = {`r`n`t`t`t[`"name`"] = `"\xe9`",`r`n`t`t},`r`n`t},`r`n}`r`n"
  $latin = [Text.Encoding]::Latin1; $plain = $latin.GetBytes($head + $tail.Replace('\xe9', [string][char]0xE9))
  [IO.File]::WriteAllBytes($bef, $plain); [IO.File]::WriteAllBytes($opt, $plain); $n = @(Repair-MenuOptions $opt $bef)
  Check ($n.Count -eq 0 -and [Linq.Enumerable]::SequenceEqual([byte[]]$plain, [IO.File]::ReadAllBytes($opt))) 'options.lua without our entry: not touched' $n
  foreach ($mine in "`t`t[`"DcscRigMenu`"] = {`r`n`t`t},`r`n", "`t`t[`"DcscRigMenu`"] = {},`r`n") {
    [IO.File]::WriteAllBytes($opt, $latin.GetBytes($head + $mine + $tail.Replace('\xe9', [string][char]0xE9))); $n = @(Repair-MenuOptions $opt $bef)
    Check ($n.Count -eq 1 -and [Linq.Enumerable]::SequenceEqual([byte[]]$plain, [IO.File]::ReadAllBytes($opt))) 'our empty entry goes, the rest byte for byte' $n
  }
  [IO.File]::WriteAllBytes($opt, $latin.GetBytes($head + "`t`t[`"DcscRigMenu`"] = {`r`n`t`t`t[`"a`"] = 1,`r`n`t`t},`r`n" + $tail)); $n = @(Repair-MenuOptions $opt $bef)
  Check ($n.Count -eq 1 -and $n[0] -match 'not empty') 'an entry that is not empty is only named' $n
  $off = $latin.GetString($plain).Replace('= true', '= false'); [IO.File]::WriteAllBytes($opt, $latin.GetBytes($off)); $n = @(Repair-MenuOptions $opt $bef)
  Check ($n.Count -eq 1 -and $n[0] -match "autologin\) from 'true' to 'false'" -and $latin.GetString([IO.File]::ReadAllBytes($opt)) -eq $off) 'a sign-in DCS switched off is named, never written' $n

  Check ($null -eq (Read-MenuState "$flag.none")) 'no state file: nothing heard'
  [IO.File]::WriteAllText("$flag.state", (State 'menu' 3 '' '')); Check ($null -eq (Read-MenuState "$flag.state")) 'half a state file does not count'

  $r = Try-Wait @(@(100, (State 'wait' 1)), @(200, (State 'menu' 2)), @(200, (State 'ready' 3))); Check ($r -eq 'ready' -and $said.Count -eq 3) 'wait, menu, ready' "$r $said"
  $r = Try-Wait @(, @(100, (State 'blocked' 1 'a message window is open: X: lost'))) -Lim @{ Still = 30 }; Check ($r -match '^menu start: the main menu is not free, a message window is open: X: lost') 'a message window is named' $r
  $r = Try-Wait @(@(100, (State 'blocked' 1 'the login page is open')), @(600, (State 'menu' 2)), @(300, (State 'ready' 3))); Check ($r -eq 'ready') 'one that goes by itself stops nothing' $r
  $r = Try-Wait @(, @(100, (State 'failed' 1 "the rig's menu script: x"))); Check ($r -match "^menu start: the rig's menu script: x") 'the script itself fails' $r
  $r = Try-Wait @(, @(100, (State 'menu' 5))); Check ($r -match 'stands still for 2 s') 'the menu stops' $r
  $r = Try-Wait @(@(100, (State 'wait' 5)), @(2600, (State 'ready' 6))); Check ($r -eq 'ready') 'DCS busy loading before the menu: waited for longer' $r
  $r = Try-Wait @(foreach ($k in 1..60) { , @(150, (State 'wait' $k)) }) -Lim @{ Up = 3 }; Check ($r -match 'not free within 3 s') 'the menu never comes' $r
  $r = Try-Wait @(); Check ($r -match "no 'rig menu: on' in dcs.log") 'DCS did not take the plugin' $r
  $r = Try-Wait @() -LogText 'x DcsQvCull (Main): rig menu: on (f)'; Check ($r -match 'never ran its clock') 'taken, but its clock never ran' $r
  $r = Try-Wait @() -Gone { $true }; Check ($r -match '^DCS is gone while ') 'DCS gone: in the words exitrule.py knows' $r

  # the safe tree pin: when it is waited for, and the wait
  $safe = Join-Path $tmp 'safe.dll'; $old = Join-Path $tmp 'old.dll'
  [IO.File]::WriteAllBytes($safe, $latin.GetBytes("`0vb pin: places prepared %s a mission load: %d`0")); [IO.File]::WriteAllBytes($old, $latin.GetBytes("`0vb pin: pinning from now on`0"))
  $ini = "[Log]`r`nBillboardPinAtCreation=0`r`n[D3D]`r`nX=2`r`nBillboardPinAtCreation=1`r`n[Suite]`r`nY=1`r`n"
  Check (Test-MenuPin $ini $safe) 'safe pin in the payload, its key on: waited for'
  Check (-not (Test-MenuPin $ini $old)) 'an older pin: not waited for'
  foreach ($x in $ini.Replace('Creation=1', 'Creation=0'), $ini.Replace('Creation=1', 'Creation=2'), "[Log]`r`nBillboardPinAtCreation=1`r`n[D3D]`r`nX=2`r`n", '') { Check (-not (Test-MenuPin $x $safe)) 'its key off, only observing, in another section or absent: not waited for' $x }
  $r = $(try { Test-MenuPin $ini (Join-Path $tmp 'none.dll') } catch { "$_" }); Check ("$r" -match 'its payload is not there') 'no payload: said' $r
  $head = "10:00:01.000 vb pin: CreateBuffer hook in at payload start, mode 1`r`n"
  $line = { param([string]$Where, [string]$N) "10:00:09.000 vb pin: places prepared $Where a mission load: $N fast ones free for DCS, 8011 slow ones parked`r`n" }
  function Try-Pin([scriptblock]$Log, [scriptblock]$Gone = { $false }) { try { Wait-MenuPin $flag $Log $Gone { } 1 50 } catch { "$_" } }
  [IO.File]::WriteAllText("$flag.state", (State 'ready' 3)); $script:turn = 0
  $r = Try-Pin { $script:turn++; if ($script:turn -lt 4) { $head } else { $head + (& $line 'outside' '8192') + "10:00:10.000 x`r`n" } }
  Check ($r -match '^10:00:09\.000 vb pin: places prepared outside a mission load: 8192 fast ones' -and $r -notmatch "[\r\n]" -and $script:turn -eq 4) 'the line comes after a while: taken at once' "$r ($($script:turn))"
  foreach ($c in @((& $line 'INSIDE' '8192'), 'INSIDE'), @((& $line 'outside' '819'), '819 fast'), @((& $line 'outside' '81920'), '81920 fast'), @('', 'CreateBuffer hook in')) {
    $script:pinText = $head + $c[0]; $r = Try-Pin { $script:pinText }
    Check ($r -match '^menu start: no "vb pin: places prepared outside a mission load: 8192" in the module''s log within 1 s' -and $r.Contains($c[1])) "not the line that is wanted ($($c[1])): ends with that reason" $r
  }
  $r = Try-Pin { '' }; Check ($r -match 'no line about the pin at all') 'no module log of this start' $r
  $r = Try-Pin { '' } { $true }; Check ($r -match '^DCS is gone while ') 'DCS gone in that wait' $r
  [IO.File]::WriteAllText("$flag.state", (State 'failed' 4 'q')); $r = Try-Pin { '' }; Check ($r -eq 'menu start: q') 'the menu script fails in that wait' $r

  [IO.File]::WriteAllText("$flag.state", (State 'ready' 3)); Remove-Item "$flag.go" -ErrorAction SilentlyContinue
  $job = Start-ThreadJob { param($f, $t) while (-not (Test-Path "$f.go")) { Start-Sleep -Milliseconds 50 }; [IO.File]::WriteAllText("$f.state", $t) } -ArgumentList $flag, (State 'loading' 4)
  $r = $(try { Send-MenuLoad $flag { $false } 5; 'taken' } catch { "$_" }); $job | Remove-Job -Force; Check ($r -eq 'taken') 'the mission is asked for and taken' $r
  [IO.File]::WriteAllText("$flag.state", (State 'ready' 3)); $r = $(try { Send-MenuLoad $flag { $false } 1; 'taken' } catch { "$_" }); Check ($r -match 'did not take the mission within 1 s') 'or not taken' $r
  # the way out
  Check ([regex]::Matches($rt, 'CloseMainWindow\(\)').Count -eq 2 -and [regex]::Matches($rt, 'Request-DcsClose \$p;').Count -eq 3) 'the runner asks for the end in one place, and in the memory guard'
  function Try-Quit([string]$After, [double]$Max = 3, [scriptblock]$Gone = { $false }) {
    Remove-Item "$flag.quit" -ErrorAction SilentlyContinue; [IO.File]::WriteAllText("$flag.state", (State 'loading' 4))
    $job = Start-ThreadJob { param($f, $t) if ($t) { while (-not (Test-Path "$f.quit")) { Start-Sleep -Milliseconds 50 }; [IO.File]::WriteAllText("$f.state", $t) } } -ArgumentList $flag, $After
    try { Send-MenuQuit $flag $Gone $Max } finally { $job | Remove-Job -Force }
  }
  $r = Try-Quit (State 'leaving' 5 'from the mission'); Check ($r -eq $true) 'DCS is asked to exit and takes it' $r
  $r = Try-Quit '' 1; Check ($r -eq $false) 'nobody answers: the caller closes the window' $r
  $r = Try-Quit (State 'failed' 5 'the exit call: x') 30; Check ($r -eq $false) 'the exit call fails: the same, at once' $r
  $r = Try-Quit '' 5 { $true }; Check ($r -eq $true) 'DCS is gone already' $r
  [void](Install-MenuPlugin $From $sg $flag 'x'); Check (-not (Test-Path "$flag.quit")) 'a new start finds no old request to exit'; [IO.File]::WriteAllText("$flag.state", (State 'loading' 4))
  Check ((Get-MenuLoadFailure $flag 'a') -eq '') 'a load under way'
  Check ((Get-MenuLoadFailure $flag "a`nx MISSION LOAD FAILURE y`nb") -match 'could not load the mission: x MISSION LOAD FAILURE y') 'a load DCS gives up'
  [IO.File]::WriteAllText("$flag.state", (State 'failed' 9 'the load call: z')); Check ((Get-MenuLoadFailure $flag '') -eq 'menu start: the load call: z') 'a load call that fails'
} finally { Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue }
"$script:fails failed"
exit $(if ($script:fails) { 1 } else { 0 })
