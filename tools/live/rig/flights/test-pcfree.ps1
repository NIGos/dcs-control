#Requires -Version 7
# test-pcfree.ps1 (2026-12-16): fly-pcfree-1216.ps1 with stub build scripts, price run and chain in a temporary folder. No build, no flight, no DCS.   pwsh -NoProfile -File test-pcfree.ps1
$ErrorActionPreference = 'Stop'; $script:fails = 0
function Check([bool]$Ok, [string]$What, $Detail = '') { if ($Ok) { "PASS $What" } else { $script:fails++; "FAIL $What | $Detail" } }
$tmp = Join-Path ([IO.Path]::GetTempPath()) "pc free-$(New-Guid)"; $live = Join-Path $tmp 'live'; $lane = Join-Path $tmp 'lane'; $tree = Join-Path $tmp 'tree'; $flag = Join-Path $lane 'pilot-busy.flag'; $ev = Join-Path $tmp 'events.txt'; $ran = Join-Path $tmp 'ran.txt'; $rdy = Join-Path $tmp 'ready.txt'
New-Item -ItemType Directory -Force $live, $lane, "$tree\scripts" | Out-Null
foreach ($f in 'fly-pcfree-1216.ps1', 'night-lib.ps1', 'candidate.ps1') { Copy-Item (Join-Path $PSScriptRoot $f) $live }
$file = @{ engine = "$tree\scripts\build-dcsqvcull.ps1"; cheeky = "$tree\scripts\build-upstream.ps1"; ofxr = "$tree\scripts\build-ofxr-djules75.ps1"; price = "$live\price.ps1"; chain = "$live\fly-chain-1216.ps1" }
function Stub([string]$n, [string]$Body) { "Add-Content '$ran' ('$n ' + (`$args -join ' '))`n$Body" | Set-Content $file[$n] }
function Good { foreach ($n in 'engine', 'cheeky') { Stub $n "'100% tests passed, 0 tests failed out of 3'" }; Stub 'ofxr' "'OFXR fork tests unchanged since they all passed; skipped'"
  Stub 'price' "'logs: here'; 'TREE PRICE: VALID F2 -0.12 ms identical'"; Stub 'chain' "'10:00:00     soak: DONE: SOAK PASS'; '10:00:00 === CHAIN DONE, exit 0'" }
function Commit { & git -C $tree add -A; & git -C $tree -c user.name=t -c user.email=t@t -c commit.gpgsign=false commit -qm x --allow-empty; $script:sha = (& git -C $tree rev-parse HEAD) }
function Run([string[]]$More = @(), [string]$Sha_ = '', [string]$Dcs = 'no-such-dcs') {
  Remove-Item $ran, (Join-Path $live 'session-*') -ErrorAction SilentlyContinue
  & pwsh -NoProfile -NonInteractive -File (Join-Path $live 'fly-pcfree-1216.ps1') -Trial 'C:\some where\p' -Commit $(if ($Sha_) { $Sha_ } else { $sha.Substring(0, 8) }) -Tree $tree -PriceScript $file.price -Lane $lane -TestEvents $ev -DcsName $Dcs -DcsWaitSec 1 -TestMinute 0.012 -TestReady $rdy @More *>&1 | Out-Null
  $script:rc = $LASTEXITCODE; $script:lines = @(Get-Content $ran -ErrorAction SilentlyContinue); $script:did = @($lines | ForEach-Object { ($_ -split ' ')[0] }) -join ','; $script:log = [string](Get-Content (Join-Path $live "session-$(Get-Date -Format 'yyyy-MM-dd')-pcfree.log") -Raw) }
$all = 'engine,cheeky,ofxr,price,chain'
try {
  $pn = "PcfreeTestDcs$PID"; Copy-Item "$env:windir\System32\PING.EXE" "$tmp\$pn.exe"   # a name of this run's own: other tests on the PC use ping too
  Set-Content $ev ''; Set-Content $rdy ''; & git init -q $tree; Good; Commit
  Run; Check ($rc -eq 0 -and $did -eq $all -and $log -match 'ofxr: PASSED BEFORE' -and $log -match 'price: TREE PRICE: VALID F2 -0.12 ms identical \| logs: here' -and $log -match 'chain: soak: DONE') 'every step in order, its result named: 0' "$rc $did $log"
  Check ($lines[1] -match '-Component cheeky' -and $lines[3] -match '-WaitMinutes 15' -and $lines[4] -match '-Trial C:\\some where\\p -Commit') 'each with its arguments, a path with a space whole' ($lines -join ' | ')
  Good; Stub 'engine' "'99% tests passed, 1 tests failed out of 3'; throw 'DcsQvCull tests failed (full output: x).'"; Stub 'cheeky' "'Cheeky timing tests (ctest label alone) SKIPPED (x): TIMING TESTS NOT VERIFIED.'"; Stub 'price' "'TREE PRICE: INVALID input seen'; exit 2"; Commit
  Run; Check ($rc -eq 1 -and $did -eq $all -and $log -match 'engine: FAILED \(exit 1\): .*DcsQvCull tests failed' -and $log -match 'cheeky: TIMING TESTS NOT RUN' -and $log -match 'price: FAILED \(exit 2\): TREE PRICE: INVALID input') 'three steps fail, each with its reason; the rest runs: 1' "$rc $did $log"
  Good; Stub 'engine' "'x'; Start-Process '$tmp\$pn.exe' -ArgumentList '-n 120 127.0.0.1' -WindowStyle Hidden -Wait"; Stub 'price' "'nothing said'"; Commit; $t0 = Get-Date
  Run; Check ($rc -eq 1 -and $did -eq $all -and $log -match 'engine: ENDED at its limit of 45 min' -and $log -match 'price: FAILED \(exit 0\): no TREE PRICE line' -and ((Get-Date) - $t0).TotalSeconds -lt 115) 'a limit ends a step; a price run without its line counts for nothing' "$rc $did $log"
  Start-Sleep 1; Check (-not (Get-Process $pn -ErrorAction SilentlyContinue)) 'and its children are gone' ''
  Good; Commit; Run -Sha_ 'abcd1234'; Check ($rc -eq 1 -and $did -eq 'price,chain' -and $log -match "engine: NOT RUN: .* not at abcd1234") 'a tree at another commit: its tests do not run' "$rc $did $log"
  Add-Content $file.engine '# changed'; Run; Check ($did -eq 'price,chain' -and $log -match 'engine: NOT RUN: .*1 changed file') 'a changed tree: the same' "$did $log"; Good; Commit
  Set-Content $flag 'x'; Run; Check ($rc -eq 1 -and -not $did -and ([regex]::Matches($log, 'NOT RUN: the pilot is at the PC')).Count -eq 10 -and (Test-Path $flag)) 'the pilot at the PC: nothing runs, the flag stays' "$rc $did $log"
  Run @('-ListOnly'); Check ($rc -eq 0 -and $did -eq 'chain' -and $lines[0] -match '-ListOnly' -and $log -match 'engine: ready; not built yet' -and $log -match 'price: ready') '-ListOnly with the flag set: all ready, only the chain''s own list runs' "$rc $did $log"
  Remove-Item $file.price; Run @('-ListOnly'); Check ($rc -eq 1 -and $log -match 'price: NOT RUN: not there') '-ListOnly names what is missing: 1' "$rc $log"; Remove-Item $flag; Good; Commit
  Stub 'cheeky' "Set-Content '$flag' 'x'; '100% tests passed'"; Commit; Run; Check ($rc -eq 1 -and $did -eq 'engine,cheeky' -and $log -match 'ofxr: NOT RUN: the pilot' -and $log -match 'SEQUENCE DONE') 'the pilot comes back in between: no further step' "$rc $did $log"; Remove-Item $flag
  Good; Stub 'cheeky' "Add-Content '$ev' '$((Get-Date).AddMinutes(5).ToString('s')) driver event, nvlddmkm 153'; '100% tests passed'"; Commit; Run; Check ($rc -eq 2 -and $did -eq 'engine,cheeky' -and $log -match 'SEQUENCE STOPPED: 1 new driver event' -and $log -match 'chain: not started') 'a driver event: stopped, 2' "$rc $did $log"; Set-Content $ev ''
  Set-Content (Join-Path $live 'events-looked-at.txt') (Get-Date).AddMinutes(-60).ToString('o'); Set-Content $ev "$((Get-Date).AddMinutes(-30).ToString('s')) restart without a shutdown, a power cut (bug check 0, no dump), x 41"; Good; Commit; Run; Check ($rc -eq 0 -and $did -eq $all -and $log -match 'a power cut .*: looked at once, going on' -and ([regex]::Matches($log, 'a power cut')).Count -eq 1) 'a plain power cut: named once, the sequence goes on' "$rc $did $log"; Set-Content $ev ''
  Good; Stub 'ofxr' "Start-Process '$tmp\$pn.exe' -ArgumentList '-n 90 127.0.0.1' -WindowStyle Hidden; '100% tests passed'"; Commit; Run -Dcs $pn; Check ($rc -eq 2 -and $did -eq 'engine,cheeky,ofxr' -and $log -match 'STOPPED: DCS still runs after ofxr') 'DCS left running: stopped, 2' "$rc $did $log"; Get-Process $pn -ErrorAction SilentlyContinue | Stop-Process -Force
  Good; Stub 'engine' "Start-Process '$tmp\$pn.exe' -ArgumentList '-n 12 127.0.0.1' -NoNewWindow; '100% tests passed'"; Commit; $screen = (Run *>&1 | Out-String); Check ($rc -eq 0 -and $did -eq $all -and $log -match 'engine: PASSED' -and $log -match 'its log stays raw' -and $screen -notmatch 'being used by another process') 'a helper left with the log open: no error, said, the step passed' "$rc $did $log $screen"; Get-Process $pn -ErrorAction SilentlyContinue | Stop-Process -Force
  Good; Stub 'chain' "'10:00:00 === CHAIN STOPPED, exit 2'; exit 2"; Commit; Run; Check ($rc -eq 2 -and $log -match 'the chain was stopped by the PC') 'the chain stopped by the PC: 2' "$rc $log"
  Stub 'chain' "'10:00:00     soak: OPEN: SOAK FAIL'; '10:00:00 === CHAIN DONE, exit 1'; exit 1"; Run @('-Only', 'chain,price'); Check ($rc -eq 1 -and $did -eq 'price,chain' -and $log -match 'chain: OPEN PARTS \(exit 1\)') '-Only, in the fixed order; open parts: 1' "$rc $did $log"
  Good; Set-Content $rdy 'the screen is locked'; Run; Check ($rc -eq 2 -and -not $did -and $log -match 'STOPPED: not ready: the screen is locked') 'a locked screen: said before the first step, 2' "$rc $did $log"
  Run @('-ListOnly'); Check ($rc -eq 0 -and $log -match 'a start now would not fly: the screen is locked') '-ListOnly says it too: 0' "$rc $log"; Set-Content $rdy ''
  Run @('-StopAt', (Get-Date).AddMinutes(30).ToString('s')); Check ($rc -eq 1 -and $did -eq 'price,chain' -and $log -match 'engine: NOT RUN: no time' -and $lines[1] -match '-StopAt \d{4}-') '-StopAt: steps whose limit does not fit stay out, the chain gets the time' "$rc $did $log"
} catch { $script:fails++; "FAIL stopped by an error | $($_.Exception.Message) | $($_.ScriptStackTrace)" }
finally { Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue }
"$script:fails failed"; exit $(if ($script:fails) { 1 } else { 0 })
