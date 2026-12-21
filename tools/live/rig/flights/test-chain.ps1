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
$ev = Join-Path $tmp 'events.txt'
function Stub([string]$File, [string]$Item, [string]$Verdict, [int]$Code = 0, [string]$Extra = '') {
  "param([string]`$Trial, [string]`$Commit, [string]`$Only, [string]`$Counter, [switch]`$MenuStart, [switch]`$Background, [switch]`$PreflightOnly, [switch]`$ListOnly)
. (Join-Path `$PSScriptRoot 'candidate.ps1')
`$i = if (`$Only) { @{ soak = 'soak'; rcsmoke = 'rcsmoke'; verify = 'verifyr12' }[`$Only] } else { '$Item' }; `$v = if (`$Only -and `$Only -ne '$Item') { @{ rcsmoke = 'SMOKE PASS'; verify = 'PASS' }[`$Only] } else { '$Verdict' }
Add-Content (Join-Path `$PSScriptRoot 'ran.txt') (`$i + `$(if (`$Background) { ' bg' })); $Extra
$(if ($Verdict) { 'if ($Background) { $v += " (background)" }; Write-Last (Join-Path $PSScriptRoot ($i + "\last-" + $i + $(if ($Background) { "-background" }) + ".json")) $i "r" $v $Trial; Write-Host ("VERDICT " + $i + ": " + $v)' })
exit $Code" | Set-Content (Join-Path $live $File) }
function Run([string[]]$More = @(), [switch]$NoRes, [string]$Dcs = 'no-such-dcs') {
  Remove-Item (Join-Path $live 'ran.txt'), (Join-Path $live 'session-*') -ErrorAction SilentlyContinue
  $x = @('-Trial', $a, '-Commit', 'aaaa', '-Lane', $lane, '-TestEvents', $ev, '-DcsName', $Dcs, '-DcsWaitSec', '1') + @(if (-not $NoRes) { '-ResTrial', $r, '-ResCommit', 'bbbb', '-Counter', $cnt })
  foreach ($m in $More) { $x += $m }
  & pwsh -NoProfile -NonInteractive -File (Join-Path $live 'fly-chain-1216.ps1') @x *>&1 | Out-Null; $script:rc = $LASTEXITCODE
  $script:ran = @(Get-Content (Join-Path $live 'ran.txt') -ErrorAction SilentlyContinue) -join ','; $script:log = [string](Get-Content (Get-ChildItem $live -Filter 'session-*-chain.log').FullName -Raw) }
function Good { Stub 'fly-r12-pinblock2.ps1' 'pinblock2' 'GO'; Stub 'fly-r12l-queue.ps1' 'soak' 'SOAK PASS'; Stub 'fly-r12-emptyitems.ps1' 'emptyitems' 'GO'; Stub 'fly-r12-starthold.ps1' 'starthold' 'NOT RESOLVED' }
try {
  Set-Content $ev ''; $all = 'rcsmoke,verifyr12,pinblock2,soak,emptyitems,starthold'
  Good; Run; Check ($rc -eq 0 -and $ran -eq $all) 'every part done: 0' "$rc $ran $log"
  Stub 'fly-r12-pinblock2.ps1' 'pinblock2' '' 3; Run; Check ($rc -eq 1 -and $ran -eq $all -and $log -match 'pinblock2: OPEN: no verdict \(exit 3') 'the first part fails: the others fly, 1' "$rc $ran"
  Stub 'fly-r12-pinblock2.ps1' 'pinblock2' 'NO ANSWER (x)'; Run; Check ($rc -eq 1 -and $ran -eq $all -and $log -match 'pinblock2: OPEN: NO ANSWER') 'NO ANSWER: listed as open, the others fly' "$rc $ran"
  Good; Stub 'fly-r12l-queue.ps1' 'soak' 'SOAK FAIL'; Run; Check ($rc -eq 1 -and $ran -eq $all -and $log -match 'soak: OPEN: SOAK FAIL') 'a soak FAIL: listed, the research parts fly' "$rc $ran"
  Good; Run -NoRes; Check ($rc -eq 1 -and $ran -eq 'rcsmoke,verifyr12,pinblock2,soak' -and $log -match 'hold: NOT FLOWN: waits for the research package') 'no research package: its parts wait' "$rc $ran"
  Good; Stub 'fly-r12l-queue.ps1' 'rcsmoke' 'SMOKE FAIL'; Run; Check ($rc -eq 1 -and $ran -eq 'rcsmoke,emptyitems,starthold' -and $log -match 'soak: NOT FLOWN: the smoke of this package did not pass') 'a smoke that fails: no other release part, the research parts fly' "$rc $ran"; Good
  Run @('-Only', 'emptyitems,hold'); Check ($rc -eq 0 -and $ran -eq 'emptyitems,starthold') '-Only: the research parts alone' "$rc $ran"
  Run @('-ResCommit', 'cccc') -NoRes; Check ($ran -eq 'rcsmoke,verifyr12,pinblock2,soak') 'a commit without a package: not flown' $ran
  Good; $stamp = (Get-Date).AddMinutes(5).ToString('s'); Stub 'fly-r12-pinblock2.ps1' 'pinblock2' 'GO' 0 "Set-Content '$ev' '$stamp driver event, nvlddmkm 153'"
  Run; Check ($rc -eq 2 -and $ran -eq 'rcsmoke,verifyr12,pinblock2' -and $log -match 'CHAIN STOPPED: 1 new driver event' -and $log -match 'soak: not started') 'a driver event after a part: stopped, 2' "$rc $ran"
  Set-Content $ev ''; Good; Stub 'fly-r12-pinblock2.ps1' 'pinblock2' 'GO' 0 "Start-Process ping -ArgumentList '-n 15 127.0.0.1' -WindowStyle Hidden"
  Run -Dcs 'PING'; Check ($rc -eq 2 -and $ran -eq 'rcsmoke,verifyr12,pinblock2' -and $log -match 'CHAIN STOPPED: DCS still runs after pinblock2') 'DCS left running: the next part does not start, 2' "$rc $ran"
  Run -Dcs 'PING'; Check ($rc -eq 2 -and -not $ran -and $log -match 'DCS still runs before the first part') 'DCS running at the start: nothing starts, 2' "$rc $ran"
  Good; Run @('-Background'); Check ($rc -eq 1 -and $ran -eq 'rcsmoke bg,soak bg' -and $log -match 'rcsmoke: REPORT, still owed in front: SMOKE PASS \(background\)' -and $log -match 'soak: REPORT, still owed in front: SOAK PASS \(background\)' -and $log -match 'verify: NOT FLOWN: not in the background' -and $log -match 'pinblock2: NOT FLOWN: not in the background') '-Background: only the smoke and the soak, each with the switch' "$rc $ran"
  Stub 'fly-r12l-queue.ps1' 'rcsmoke' 'SMOKE FAIL'; Run @('-Background'); Check ($ran -eq 'rcsmoke bg' -and $log -match 'rcsmoke: OPEN: SMOKE FAIL') '-Background: a smoke that fails keeps the soak down' "$rc $ran"; Good
  Set-Content (Join-Path $lane 'background-stop.flag') 'x'; Run @('-Background'); Check ($rc -eq 1 -and -not $ran -and $log -match 'the pilot stopped') 'the pilot stopped the background flights: nothing starts' "$rc $ran"; Remove-Item (Join-Path $lane 'background-stop.flag')
  Good; Run @('-ListOnly'); Check ($rc -eq 0 -and $log -match 'LIST ONLY') '-ListOnly: 0' "$rc"
} finally { Get-Process ping -ErrorAction SilentlyContinue | Where-Object { $_.StartTime -gt (Get-Date).AddMinutes(-1) } | Stop-Process -ErrorAction SilentlyContinue; Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue }
"$script:fails failed"; exit $(if ($script:fails) { 1 } else { 0 })
