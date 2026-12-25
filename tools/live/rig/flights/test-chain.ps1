#Requires -Version 7
# test-chain.ps1 (2026-12-16): fly-chain-1216.ps1 with stub flights in a temporary folder. No flight, no DCS.   pwsh -NoProfile -File test-chain.ps1
$ErrorActionPreference = 'Stop'; $script:fails = 0
function Check([bool]$Ok, [string]$What, $Detail = '') { if ($Ok) { "PASS $What" } else { $script:fails++; "FAIL $What $Detail" } }
$tmp = Join-Path ([IO.Path]::GetTempPath()) "chain-$(New-Guid)"; $live = Join-Path $tmp 'live'; $lane = Join-Path $tmp 'lane'
New-Item -ItemType Directory -Force $live, $lane | Out-Null
$here = $PSScriptRoot; Copy-Item (Join-Path $here 'fly-chain-1216.ps1') $live
foreach ($f in 'candidate.ps1', 'night-lib.ps1') { Copy-Item $(if (Test-Path (Join-Path $here $f)) { Join-Path $here $f } else { Join-Path (Split-Path $here) $f }) $live }
function New-Package([string]$Name, [string]$Sha) {
  $d = Join-Path $tmp $Name; New-Item -ItemType Directory -Force (Join-Path $d 'files\components\dcsqvcull') | Out-Null
  @{ commit = $Sha } | ConvertTo-Json | Set-Content (Join-Path $d 'release-manifest.json'); Set-Content (Join-Path $d 'files\components\dcsqvcull\DcsQvCullPayload.dll') $Name; $d }
$a = New-Package 'a' 'aaaa1111'; $r = New-Package 'r' 'bbbb2222'; $cnt = Join-Path $tmp 'count.exe'; Set-Content $cnt 'x'
$ev = Join-Path $tmp 'events.txt'; $runs = Join-Path $tmp 'runs'; $rdy = Join-Path $tmp 'ready.txt'; New-Item -ItemType Directory $runs | Out-Null; Set-Content $rdy ''
function Stub([string]$File, [string]$Item, [string]$Verdict, [int]$Code = 0, [string]$Extra = '') {
  "param([string]`$Trial, [string]`$Commit, [string]`$Only, [string]`$Counter, [switch]`$FewerPixels, [switch]`$MenuStart, [switch]`$Background, [switch]`$PreflightOnly, [switch]`$ListOnly)
. (Join-Path `$PSScriptRoot 'candidate.ps1')
`$i = if (`$Only) { @{ soak = 'soak'; rcsmoke = 'rcsmoke'; verify = 'verifyr12' }[`$Only] } else { '$Item' }; `$v = if (`$Only -and `$Only -ne '$Item') { @{ rcsmoke = 'SMOKE PASS'; verify = 'PASS' }[`$Only] } else { '$Verdict' }
if (`$i -eq 'stockall' -and -not `$FewerPixels) { `$i = 'stockall without its pixels' }
Add-Content (Join-Path `$PSScriptRoot 'ran.txt') (`$i + `$(if (`$Background) { ' bg' })); $Extra
$(if ($Verdict) { 'if ($Background) { $v += " (background)" }; Write-Last (Join-Path $PSScriptRoot ($i + "\last-" + $i + $(if ($Background) { "-background" }) + ".json")) $i "r" $v $Trial; Write-Host ("VERDICT " + $i + ": " + $v)' })
exit $Code" | Set-Content (Join-Path $live $File) }
function Run([string[]]$More = @(), [switch]$NoRes, [string]$Dcs = 'no-such-dcs') {
  Remove-Item (Join-Path $live 'ran.txt'), (Join-Path $live 'session-*') -ErrorAction SilentlyContinue
  $x = @('-Trial', $a, '-Commit', 'aaaa', '-Lane', $lane, '-TestEvents', $ev, '-DcsName', $Dcs, '-DcsWaitSec', '1', '-Runs', $runs, '-TestReady', $rdy) + @(if (-not $NoRes) { '-ResTrial', $r, '-ResCommit', 'bbbb', '-Counter', $cnt })
  foreach ($m in $More) { $x += $m }
  & pwsh -NoProfile -NonInteractive -File (Join-Path $live 'fly-chain-1216.ps1') @x *>&1 | Out-Null; $script:rc = $LASTEXITCODE
  $script:ran = @(Get-Content (Join-Path $live 'ran.txt') -ErrorAction SilentlyContinue) -join ','; $f = @(Get-ChildItem $live -Filter 'session-*-chain.log'); $script:log = $(if ($f.Count) { [string](Get-Content $f[0].FullName -Raw) } else { '' }) }
function Good { Stub 'fly-r12-pinblock2.ps1' 'pinblock2' 'GO'; Stub 'fly-r12l-queue.ps1' 'soak' 'SOAK PASS'; Stub 'fly-r12-stock.ps1' 'stockall' 'REPORT'; Stub 'fly-r12-emptyitems.ps1' 'emptyitems' 'GO'; Stub 'fly-r12-starthold.ps1' 'starthold' 'NOT RESOLVED' }
try {
  Set-Content $ev ''; $all = 'rcsmoke,verifyr12,pinblock2,soak,stockall,emptyitems,starthold'
  Good; Run; Check ($rc -eq 0 -and $ran -eq $all) 'every part done: 0' "$rc $ran $log"
  Stub 'fly-r12-pinblock2.ps1' 'pinblock2' '' 3; Run; Check ($rc -eq 1 -and $ran -eq $all -and $log -match 'pinblock2: OPEN: no verdict \(exit 3') 'the first part fails: the others fly, 1' "$rc $ran"
  Stub 'fly-r12-pinblock2.ps1' 'pinblock2' 'NO ANSWER (x)'; Run; Check ($rc -eq 1 -and $ran -eq $all -and $log -match 'pinblock2: OPEN: NO ANSWER') 'NO ANSWER: listed as open, the others fly' "$rc $ran"
  Good; Stub 'fly-r12l-queue.ps1' 'soak' 'SOAK FAIL'; Run; Check ($rc -eq 1 -and $ran -eq $all -and $log -match 'soak: OPEN: SOAK FAIL') 'a soak FAIL: listed, the research parts fly' "$rc $ran"
  Good; Run -NoRes; Check ($rc -eq 1 -and $ran -eq 'rcsmoke,verifyr12,pinblock2,soak,stockall' -and $log -match 'hold: NOT FLOWN: waits for the research package') 'no research package: its parts wait' "$rc $ran"
  Good; Stub 'fly-r12l-queue.ps1' 'rcsmoke' 'SMOKE FAIL'; Run; Check ($rc -eq 1 -and $ran -eq 'rcsmoke,emptyitems,starthold' -and $log -match 'soak: NOT FLOWN: the smoke of this package did not pass') 'a smoke that fails: no other release part, the research parts fly' "$rc $ran"; Good
  $r4 = New-Package 'r4' '33243b3cffff'; Run @('-ResTrial', $r4, '-ResCommit', '33243b3c', '-Counter', $cnt) -NoRes; Check ($rc -eq 1 -and $ran -eq 'rcsmoke,verifyr12,pinblock2,soak,stockall,emptyitems' -and $log -match 'hold NOT FLOWN: refused with 33243b3c: cand-res4') 'cand-res4: everything but the hold, the reason in the log' "$rc $ran $log"
  Run @('-ResTrial', $r4, '-ResCommit', '33243b3c', '-Counter', $cnt, '-Only', 'hold') -NoRes; Check ($rc -eq 1 -and -not $ran) 'also when asked for by name' "$rc $ran"
  Run @('-Only', 'emptyitems,hold'); Check ($rc -eq 0 -and $ran -eq 'emptyitems,starthold') '-Only: the research parts alone' "$rc $ran"
  Run @('-ResCommit', 'cccc') -NoRes; Check ($ran -eq 'rcsmoke,verifyr12,pinblock2,soak,stockall') 'a commit without a package: not flown' $ran
  Good; $stamp = (Get-Date).AddMinutes(5).ToString('s'); Stub 'fly-r12-pinblock2.ps1' 'pinblock2' 'GO' 0 "Set-Content '$ev' '$stamp driver event, nvlddmkm 153'"
  Run; Check ($rc -eq 2 -and $ran -eq 'rcsmoke,verifyr12,pinblock2' -and $log -match 'CHAIN STOPPED: 1 new driver event' -and $log -match 'soak: not started') 'a driver event after a part: stopped, 2' "$rc $ran"
  $pn = "ChainTestDcs$PID"; Copy-Item "$env:windir\System32\PING.EXE" "$tmp\$pn.exe"   # a name of this run's own: other tests on the PC use ping too
  Set-Content $ev ''; Good; Stub 'fly-r12-pinblock2.ps1' 'pinblock2' 'GO' 0 "Start-Process '$tmp\$pn.exe' -ArgumentList '-n 90 127.0.0.1' -WindowStyle Hidden"
  Run -Dcs $pn; Check ($rc -eq 2 -and $ran -eq 'rcsmoke,verifyr12,pinblock2' -and $log -match 'CHAIN STOPPED: DCS still runs after pinblock2') 'DCS left running: the next part does not start, 2' "$rc $ran"
  Run -Dcs $pn; Check ($rc -eq 2 -and -not $ran -and $log -match 'DCS still runs before the first part') 'DCS running at the start: nothing starts, 2' "$rc $ran"
  Good; Run @('-Background'); Check ($rc -eq 1 -and $ran -eq 'rcsmoke bg,soak bg' -and $log -match 'rcsmoke: REPORT, still owed in front: SMOKE PASS \(background\)' -and $log -match 'soak: REPORT, still owed in front: SOAK PASS \(background\)' -and $log -match 'verify: NOT FLOWN: not in the background' -and $log -match 'pinblock2: NOT FLOWN: not in the background') '-Background: only the smoke and the soak, each with the switch' "$rc $ran"
  Stub 'fly-r12l-queue.ps1' 'rcsmoke' 'SMOKE FAIL'; Run @('-Background'); Check ($ran -eq 'rcsmoke bg' -and $log -match 'rcsmoke: OPEN: SMOKE FAIL') '-Background: a smoke that fails keeps the soak down' "$rc $ran"; Good
  Set-Content (Join-Path $lane 'background-stop.flag') 'x'; Run @('-Background'); Check ($rc -eq 1 -and -not $ran -and $log -match 'the pilot stopped') 'the pilot stopped the background flights: nothing starts' "$rc $ran"; Remove-Item (Join-Path $lane 'background-stop.flag')
  Good; Set-Content $rdy 'the headset is not seen on USB: plug it in'; Run @('-ListOnly'); Check ($rc -eq 0 -and $log -match 'LIST ONLY' -and $log -match 'a start now would stop: the headset') '-ListOnly: 0, and it says what a start would stop on' "$rc $log"
  Run; Check ($rc -eq 2 -and -not $ran -and $log -match 'CHAIN STOPPED: not ready: the headset is not seen') 'no headset: said before the first flight, nothing starts, 2' "$rc $ran"; Set-Content $rdy ''
  # a power cut without a bug check and without a dump: named once, the look at the events then lies behind it
  $look = Join-Path $live 'events-looked-at.txt'; $cut = { param($m) "$((Get-Date).AddMinutes($m).ToString('s')) restart without a shutdown, a power cut (bug check 0, no dump), Microsoft-Windows-Kernel-Power 41" }
  $back = { Set-Content $look (Get-Date).AddMinutes(-60).ToString('o') }; Good; & $back; Set-Content $ev (& $cut -30); Run @('-ListOnly'); Check ($log -match 'a start now would name: .*a power cut' -and $log -notmatch 'would stop') '-ListOnly names the power cut' $log
  Run @('-Only', 'stock'); Check ($rc -eq 0 -and $ran -eq 'stockall' -and $log -match 'a power cut .*: looked at once, going on') 'a power cut: named, the parts fly' "$rc $ran $log"
  Run @('-Only', 'stock'); Check ($rc -eq 0 -and $log -notmatch 'a power cut') 'and not again by the next start' "$rc $log"
  & $back; Set-Content $ev (& $cut -30), (& $cut -20); Run @('-Only', 'stock'); Check ($rc -eq 2 -and -not $ran -and $log -match 'STOPPED: 2 new') 'two of them since one look: stopped' "$rc $ran $log"
  foreach ($w in "bug check '313'", 'a dump, x.dmp', 'the power button was held') { & $back; Set-Content $ev "$((Get-Date).AddMinutes(-30).ToString('s')) restart without a shutdown ($w), Microsoft-Windows-Kernel-Power 41"; Run @('-Only', 'stock'); Check ($rc -eq 2 -and -not $ran -and $log -match 'STOPPED: 1 new') "a restart with $($w): stopped" "$rc $ran $log" }
  & $back; Set-Content $ev (& $cut -30), "$((Get-Date).AddMinutes(-40).ToString('s')) driver event, nvlddmkm 153"; Run @('-Only', 'stock'); Check ($rc -eq 2 -and -not $ran) 'a driver event beside the power cut: stopped' "$rc $ran"; Set-Content $ev ''
  . (Join-Path $live 'night-lib.ps1'); $d = Join-Path $tmp 'dumps'; New-Item -ItemType Directory $d | Out-Null; $ok = @{ BugcheckCode = '0'; PowerButtonTimestamp = '0'; LongPowerButtonPressDetected = 'false' }; $h = (Get-Date).AddHours(-1)
  Check ((Get-CutDoubt $ok $h $d, "$d\MEMORY.DMP") -eq '') 'bug check 0, nothing dumped: plain' ''
  foreach ($b in @{ BugcheckCode = '313' }, @{ BugcheckCode = $null }, @{ PowerButtonTimestamp = '1' }, @{ LongPowerButtonPressDetected = 'true' }) { $x = $ok.Clone(); foreach ($k in $b.Keys) { $x[$k] = $b[$k] }; Check ([bool](Get-CutDoubt $x $h $d)) "not plain: $($b.Keys) = $($b.Values)" '' }
  Check ([bool](Get-CutDoubt @{} $h $d)) 'an event without its fields: not plain' ''
  Set-Content "$d\MEMORY.DMP" 'x'; Check ((Get-CutDoubt $ok $h @("$d\MEMORY.DMP")) -match 'MEMORY' -and (Get-CutDoubt $ok $h $d) -match 'a dump') 'a fresh dump: not plain' ''
  (Get-Item "$d\MEMORY.DMP").LastWriteTime = $h.AddHours(-9); (Get-Item "$d\MEMORY.DMP").CreationTime = $h.AddHours(-9); Check ((Get-CutDoubt $ok $h $d) -eq '') 'an old dump does not count' ''
  # the GPU's limits
  . (Join-Path $live 'candidate.ps1'); $no = 0; $gpu = { param($Limits, $Driver = '617.42') $script:no++; $q = Join-Path $runs "20990101-00$('{0:00}' -f $script:no)"; New-Item -ItemType Directory $q | Out-Null; $i = 0
    ConvertTo-Json @(foreach ($w in $Limits) { $i++; $p = [ordered]@{ when = $(if ($i -eq 1) { 'start' } elseif ($i -eq $Limits.Count) { 'end' } else { "before item $i" }); at = (Get-Date).ToString('s') }; if ($w) { $p += [ordered]@{ driver = $Driver; powerLimitW = $w; defaultLimitW = '600.00'; maxGraphicsMhz = '3090'; maxMemoryMhz = '14001' } } else { $p.error = 'silent' }; $p }) | Set-Content (Join-Path $q 'gpu.json'); $q }
  $g1 = & $gpu @('480.00', '480.00'); $g2 = & $gpu @('480.00', '600.00'); $g3 = & $gpu @('600.00', '600.00'); $g4 = & $gpu @('480.00', '600.00', '480.00'); $g5 = & $gpu @('480.00', $null); $g6 = & $gpu @($null, $null)
  Check ((Get-GpuNote $g1) -match 'power limit 480\.00 W, as expected .*the same at its start and its end') 'the same limits: said' (Get-GpuNote $g1)
  Check ((Get-GpuNote $g3) -match 'NOT THE 480 W EXPECTED') 'another limit than the pilot''s: said' (Get-GpuNote $g3)
  foreach ($g in $g2, $g4) { Check ((Get-GpuNote $g) -match 'CHANGED WITHIN THE ROUND.*480\.00 -> 600\.00.*GPU FIGURES ARE INVALID' -and (Get-GpuVerdict $g 'stockall' 'REPORT x') -match '^INVALID \(the GPU.*the reader said: REPORT x' -and (Get-GpuVerdict $g 'rcsmoke' 'SMOKE PASS') -eq 'SMOKE PASS') 'a change in the round: no verdict of times, a smoke stands' (Get-GpuNote $g) }
  Check ((Get-GpuNote $g5) -match 'not read at both' -and (Get-GpuNote $g6) -match 'not known' -and (Get-GpuVerdict $g1 'stockall' 'REPORT') -eq 'REPORT' -and -not (Get-GpuNote $tmp)) 'one look missing, none, an older round' ''
  Check (((Get-GpuBetween @($g1, $g3)) -join '|') -match 'BETWEEN 20990101-0001 AND 20990101-0003: power limit \(W\) 480\.00 -> 600\.00' -and ((Get-GpuBetween @($g1, $g1)) -join '|') -match 'the same in all 2 round') 'from round to round' ''
  Get-ChildItem $runs | Remove-Item -Recurse; $null = & $gpu @('480.00', '480.00'); (Get-ChildItem $runs)[0].CreationTime = (Get-Date).AddHours(-2)
  $flown = { param($W, $Item) "`$d = '$runs\' + (Get-Date -Format 'yyyyMMdd-HHmm') + '-9' ; New-Item -ItemType Directory -Force `$d | Out-Null; Set-Content (`$d + '\gpu.json') '[{""when"":""start"",""at"":""2026-12-16T21:00:00"",""driver"":""617.42"",""powerLimitW"":""$W"",""defaultLimitW"":""600.00"",""maxGraphicsMhz"":""3090"",""maxMemoryMhz"":""14001""}]'" }
  Good; Stub 'fly-r12-stock.ps1' 'stockall' 'REPORT' 0 (& $flown '600.00'); Run @('-Only', 'stock'); Check ($log -match 'GPU LIMITS CHANGED BETWEEN 20990101-\d+ AND \d{8}-\d{4}-9: power limit \(W\) 480\.00 -> 600\.00') 'the chain''s summary names the change since the last round' $log; Get-ChildItem $runs | Remove-Item -Recurse
  $smi = Join-Path $tmp 'smi.cmd'; Set-Content $smi '@echo 480.00'; $was = Get-LimitNow $smi; Set-Content $smi '@echo 600.00'; Check ($was -match '480\.00 W, as expected' -and (Get-LimitNow $smi) -match '600\.00 W, NOT THE 480' -and (Get-LimitNow (Join-Path $tmp 'none.exe')) -match 'cannot be read') 'the limit before the first flight' $was
  Good; $env:DCSC_TEST_SMI = $smi; Run @('-Only', 'stock'); $env:DCSC_TEST_SMI = $null; Check ($rc -eq 0 -and $ran -eq 'stockall' -and $log.IndexOf('NOT THE 480 W') -gt 0 -and $log.IndexOf('NOT THE 480 W') -lt $log.IndexOf('[1/1] stock START')) 'the chain says it before the first part and flies' "$rc $log"
  # -StopAt: the parts by their minutes
  $at = (Get-Date).AddMinutes(17).ToString('s'); Run @('-StopAt', $at); Check ($rc -eq 1 -and $ran -eq 'rcsmoke,verifyr12,emptyitems,starthold' -and $log -match 'soak: NOT FLOWN: no time: over at about') '-StopAt: the parts too long stay down, the shorter ones behind them fly' "$rc $ran $log"
  Run @('-StopAt', 'soon'); Check ($rc -eq 1 -and -not $ran) '-StopAt without a time: refused' "$rc $ran"
  # a round of the rig, with the error its run.json carries; only the first time when $Once
  function Round([string]$Err, [string]$Item, [string]$First, [string]$Then, [string]$More = '', [string]$Agent = 'x') {
    $c = Join-Path $tmp 'tries.txt'; Remove-Item $c -ErrorAction SilentlyContinue
    "`$n = @(Get-Content '$c' -ErrorAction SilentlyContinue).Count; if (`$i -eq '$Item') { Add-Content '$c' 'x'; `$d = '$runs\' + (Get-Date -Format 'yyyyMMdd-HHmm') + '-' + (Get-Random -Maximum 99999); New-Item -ItemType Directory -Force (`$d + '\rig\a') | Out-Null
if (`$n) { `$v = '$Then' } else { `$v = '$First'; Set-Content (`$d + '\rig\a\run.json') '{ ""error"": ""$Err""$More }'; Set-Content (`$d + '\steps-agent.log') '$Agent' } }" }
  $slept = 'headset fell asleep / session left FOCUSED at leg 1 FLY+96 s (fps 9.7)'
  Good; Stub 'fly-r12-stock.ps1' 'stockall' 'x' 0 (Round $slept 'stockall' 'INVALID (exit: FAIL the rig reports)' 'REPORT'); Run
  Check ($rc -eq 0 -and $ran -eq "$all,stockall" -and $log -match 'second pass, once: stock' -and $log -match 'stock: OPEN: INVALID.*; no data: headset fell asleep.*; again DONE: REPORT') 'the headset slept: once more at the end' "$rc $ran $log"
  Good; Stub 'fly-r12-stock.ps1' 'stockall' 'x' 0 (Round $slept 'stockall' 'NO DATA' 'NO DATA'); Run; Check ($rc -eq 1 -and $ran -eq "$all,stockall") 'still no data: not a third time' "$rc $ran"
  foreach ($t in @('a crash', 'DCS crashed during the flight', 'NO DATA', ''), @('a frozen DCS', 'DCS frozen (x)', 'NO DATA', ''), @('a crash beside a sleeping headset', $slept, 'NO DATA', ', ""crash"": ""dcs.crash""'), @('the reader''s own check', 'watchdog ABORT (INVALID): start check: levers: x', 'INVALID (watchdog: x)', ''), @('a FAIL', $slept, 'SOAK FAIL', ''), @('a verdict', $slept, 'KILL', '')) {
    Good; Stub 'fly-r12-stock.ps1' 'stockall' 'x' 0 (Round $t[1] 'stockall' $t[2] 'REPORT' $t[3]); Run; Check ($ran -eq $all -and $log -notmatch 'second pass') "$($t[0]): not again" "$rc $ran" }
  Good; Stub 'fly-r12-stock.ps1' 'stockall' 'x' 0 (Round '' 'stockall' '' 'REPORT' '' 'round FAILED: the headset display stayed asleep after two restarts (prep): no FG flight'); Run; Check ($rc -eq 0 -and $ran -eq "$all,stockall") 'the headset never woke for it: once more' "$rc $ran $log"
  Good; Stub 'fly-r12l-queue.ps1' 'rcsmoke' 'x' 0 (Round $slept 'rcsmoke' 'NO DATA' 'SMOKE PASS'); Run; Check ($ran -eq 'rcsmoke,emptyitems,starthold,rcsmoke,verifyr12,pinblock2,soak,stockall') 'the smoke without data: again at the end, then the parts that waited for it' "$rc $ran $log"
  Good; Stub 'fly-r12-stock.ps1' 'stockall' 'x' 0 (Round $slept 'stockall' 'NO DATA' 'REPORT'); Run @('-StopAt', (Get-Date).AddMinutes(53).ToString('s'), '-Only', 'stock'); Check ($rc -eq 0 -and $ran -eq 'stockall,stockall') 'the second time also has to fit before -StopAt: it does' "$rc $ran"
  # what Get-NotReady sees here, and the keep-awake request
  . (Join-Path $live 'night-lib.ps1'); Set-Content (Join-Path $lane 'pilot-busy.flag') 'x'; $old = Join-Path $runs '20200101-0000'; Get-ChildItem $runs | Remove-Item -Recurse; New-Item -ItemType Directory $old | Out-Null; Set-Content (Join-Path $old 'as-found.json') '{}'; Set-Content (Join-Path $old 'steps-agent.log') 'x'
  $x = @(Get-NotReady $lane $runs '' @('explorer')) -join ' | '; Check ($x -match 'pilot-busy' -and $x -match 'explorer is running' -and $x -match 'the last round 20200101-0000 did not put the PC back') 'Get-NotReady: the flag, a program, an unfinished round' $x
  Set-Content (Join-Path $old 'steps-agent.log') 'FINISH DONE'; $x = @(Get-NotReady $lane $runs '' @('no-such')) -join ' | '; Check ($x -notmatch 'last round|no-such') 'and a finished one is no reason' $x
  Check (Start-KeepAwake) 'the PC can be kept awake'
  Check ((Get-StopTime '00:00') -gt (Get-Date) -and $null -eq (Get-StopTime '')) '-StopAt 00:00 is the next midnight; none by default' ''
} finally { Get-Process $pn -ErrorAction SilentlyContinue | Stop-Process -ErrorAction SilentlyContinue; Start-Sleep 1; Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue }
"$script:fails failed"; exit $(if ($script:fails) { 1 } else { 0 })
