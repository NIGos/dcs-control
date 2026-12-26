#Requires -Version 7
# fly-chain-1216.ps1 (2026-12-16): the flights still owed, one after the other, with one log.
#   rcsmoke     release package, fly-r12l-queue.ps1 -Only rcsmoke                                      ~15 min
#   verify      release package, fly-r12l-queue.ps1 -Only verify: its first start                      ~10 min
#   pinblock2   release package, fly-r12-pinblock2.ps1                                          ~22 min (6-8 if one of its looks ends it)
#   soak        release package, fly-r12l-queue.ps1 -Only soak (it asks for this package's own smoke and verify PASS)      ~51 min
#   stock       release package, fly-r12-stock.ps1 -FewerPixels: the engine against its kill switch where the render thread limits (its note of 2026-12-16)     ~22 min
#   emptyitems  research package, fly-r12-emptyitems.ps1, with -Counter EmptyItemsCount.exe             ~10 min
#   hold        research package, not cand-res4 ($NotWith), -HoldScript / -HoldItem (default fly-r12-starthold.ps1 / starthold)                ~16 min
# Not in it: fgoffset (Q69). In its round 20261216-1055 the old guard left 0.47 ms of offset to remove where the rule asks for 0.8, and in 4 of 8 pairs none: another flight of that
# scene reads IDLE or INVALID.
# Said before the first flight, and nothing starts then (exit 2): the pilot's flag, a locked screen, no headset on USB, a program that has to be closed, a last round that did not put
# the PC back (Get-NotReady). The chain keeps the PC awake while it runs.
# Second pass, once: a part that ended without data for the rig's own reason (Get-RigCause: the headset slept, the lane, the memory gate), and a part that only waited for that one's
# PASS. A read verdict, a FAIL, an INVALID of the reader or a crash is never flown again.
# -StopAt <HH:mm | date and time>: no part starts that would end after it, by its minutes below; default none. A shorter one behind it may still start.
# Each part stands alone: a part that fails, is refused or is INVALID is listed and the next one starts; only a smoke flown here that does not
# pass keeps the other release parts on the ground. The chain stops only when the PC is in a bad
# state: a new driver event or blue screen, an event log that cannot be read, DCS still running after a part. Nothing is closed or repaired here.
# Without -ResTrial (and -Counter for emptyitems) the research parts are listed as waiting; they can fly later with -Only.
#   pwsh -NoProfile -File fly-chain-1216.ps1 -Trial <cand-r12o> -Commit d82cb7bf [-ResTrial <cand-res4> -ResCommit <sha prefix> -Counter <exe>]
#       [-Only <part,part>] [-StopAt <time>] [-ListOnly] [-Acknowledge] [-NoMenuStart] [-Background]
# Log: session-<date>-chain.log (milestones); everything a part prints: session-<date>-chain-<part>.log.
# -Background: rcsmoke and soak only, as a report (REPORT in the list); both stay owed in front for the release, so the chain then ends 1.
# Exit 0 every part done, 1 a part open, failed or waiting, 2 stopped by the PC's state.
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$ResTrial = '', [string]$ResCommit = '', [string]$Counter = '',
  [string]$HoldScript = 'fly-r12-starthold.ps1', [string]$HoldItem = 'starthold', [string]$Only = '', [string]$StopAt = '', [switch]$ListOnly, [switch]$Acknowledge, [switch]$NoMenuStart, [switch]$Background,
  [int]$LockWaitMin = 30, [string]$Lane = 'E:\Storage\Code Projects\DCSControl\artifacts\.lane', [string]$TestEvents = '', [string]$DcsName = 'DCS', [int]$DcsWaitSec = 90,
  [string]$Runs = 'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs', [string]$TestReady = '')   # -Runs, -TestReady, -TestEvents, -DcsName, -DcsWaitSec, -Lane: test-chain.ps1
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
. (Join-Path $Live 'candidate.ps1')
. (Join-Path $Live 'night-lib.ps1')
$day = Get-Date -Format 'yyyy-MM-dd'; $Log = Join-Path $Live "session-$day-chain.log"
function L([string]$m) { $x = "$(Get-Date -Format HH:mm:ss) $m"; $x | Out-File -LiteralPath $Log -Append -Encoding utf8; Write-Host $x }
# part -> script, receipt, package, commit, further arguments, what is still missing
$Parts = [ordered]@{
  rcsmoke    = @{ file = 'fly-r12l-queue.ps1'; item = 'rcsmoke'; trial = $Trial; commit = $Commit; more = @('-Only', 'rcsmoke'); min = 15; queue = $true }
  verify     = @{ file = 'fly-r12l-queue.ps1'; item = 'verifyr12'; trial = $Trial; commit = $Commit; more = @('-Only', 'verify'); min = 11; queue = $true }
  pinblock2  = @{ file = 'fly-r12-pinblock2.ps1'; item = 'pinblock2'; trial = $Trial; commit = $Commit; more = @(); min = 22 }
  soak       = @{ file = 'fly-r12l-queue.ps1'; item = 'soak'; trial = $Trial; commit = $Commit; more = @('-Only', 'soak'); min = 52; queue = $true }
  stock      = @{ file = 'fly-r12-stock.ps1'; item = 'stockall'; trial = $Trial; commit = $Commit; more = @('-FewerPixels'); min = 22 }
  emptyitems = @{ file = 'fly-r12-emptyitems.ps1'; item = 'emptyitems'; trial = $ResTrial; commit = $ResCommit; more = @('-Counter', $Counter); min = 10; need = $Counter }
  hold       = @{ file = $HoldScript; item = $HoldItem; trial = $ResTrial; commit = $ResCommit; more = @(); min = 16 }
}
# a part that must not fly with a package, whatever the command line says: commit -> part, reason (the coordinator, 2026-12-16)
$NotWith = @{ '33243b3c' = @{ part = 'hold'; why = 'cand-res4 does not keep the hold rule at fixed 2X after a lost slot, and its reader can give a false KILL or a false pass (Codex review 2026-12-16); it waits for cand-res5' } }
try { $Stop = Get-StopTime $StopAt } catch { Write-Host "-StopAt '$StopAt' is no time"; exit 1 }
$want = @($Parts.Keys); if ($Only) { $want = @($Only -split ',' | ForEach-Object Trim | Where-Object { $_ }) }
$bad = @($want | Where-Object { $_ -notin $Parts.Keys }); if ($bad.Count -or -not $want.Count) { Write-Host "unknown part: $($bad -join ', ') (one of $($Parts.Keys -join ', '))"; exit 1 }
function Get-Missing([string]$p) {   # '' = it can fly
  $q = $Parts[$p]
  if ($Background -and $p -notin 'rcsmoke', 'soak') { return 'not in the background: its verdict rests on milliseconds or on DCS in front, or it needs more memory than is free beside the pilot' }   # 2026-12-16
  if ($Background -and (Test-Path -LiteralPath (Join-Path $Lane 'background-stop.flag'))) { return 'the pilot stopped the background flights (background-stop.flag)' }
  if (-not $q.trial -or -not $q.commit) { return 'waits for the research package (-ResTrial, -ResCommit)' }
  if ($q.ContainsKey('need') -and (-not $q.need -or -not (Test-Path -LiteralPath $q.need))) { return "waits for -Counter ('$($q.need)')" }
  if (-not (Test-Path -LiteralPath (Join-Path $Live $q.file))) { return "waits for $($q.file) in the live folder" }
  $c = Get-Candidate $q.trial
  if (-not $c.payload -or -not $c.commit.StartsWith($q.commit)) { return "the package $($q.trial) is commit '$($c.commit)', not $($q.commit), or has no payload" }
  foreach ($k in $NotWith.Keys) { $w = $NotWith[$k]; if ($w.part -eq $p -and $c.commit.StartsWith($k)) { return "refused with $k`: $($w.why)" } }
  ''
}
function Get-PcStop([string]$When) {   # '' = go on. The look at the events moves on only when nothing is new, so a restart finds the event again.
  $now = Get-Date; $end = $now.AddSeconds($DcsWaitSec)
  while ((Get-Process $DcsName -ErrorAction SilentlyContinue) -and (Get-Date) -lt $end) { Start-Sleep -Milliseconds 500 }
  if (Get-Process $DcsName -ErrorAction SilentlyContinue) { return "DCS still runs $When" }
  try { $e = @(Get-BadEvents $script:since $TestEvents | Where-Object { $_ }) } catch { return "the event log cannot be read $When ($($_.Exception.Message))" }
  foreach ($x in $e) { L "    $x" }
  if ($e.Count) { return "$($e.Count) new driver event(s) or blue screen(s) $When; look first, then -Acknowledge and -Only" }
  $x = Get-PowerCut $script:since $TestEvents; if ($x) { L "    $x" }
  Set-EventLook $Live $now; $script:since = $now; ''
}
function Wait-Lane {   # a part's pre-flight fails while somebody holds the lock: wait for it here
  $f = Join-Path $Lane 'quiet.lock'; $end = (Get-Date).AddMinutes($LockWaitMin); $said = $false
  while ((Test-Path -LiteralPath $f) -and (Get-Date) -lt $end) {
    if (-not $said) { $said = $true; L "    waits for the quiet lock: $(Get-Content -LiteralPath $f -TotalCount 1 -ErrorAction SilentlyContinue)" }; Start-Sleep 5
  }
}
$res = [ordered]@{}; $script:since = $begun = Get-Date
function Close-Chain([string]$Stop, [int]$Code) {
  if ($Stop) { L "=== CHAIN STOPPED: $Stop" }
  foreach ($p in $want) { L "    $p`: $(if ($res.Contains($p)) { $res[$p] } else { 'not started' })" }
  if (-not $ListOnly) {   # the GPU's limits from round to round, with the last round before this night
    $all = @(Get-ChildItem -LiteralPath $Runs -Directory -ErrorAction SilentlyContinue | Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'gpu.json') } | Sort-Object CreationTime)
    $new = @($all | Where-Object CreationTime -ge $begun); if ($new.Count) { foreach ($x in @(Get-GpuBetween @(@($all | Where-Object CreationTime -lt $begun | Select-Object -Last 1) + $new | ForEach-Object FullName))) { L "    $x" } }
  }
  L "=== CHAIN $(if ($Stop) { 'STOPPED' } else { 'DONE' }), exit $Code"; exit $Code
}
$sum = 0; foreach ($p in $want) { if (-not (Get-Missing $p)) { $sum += $Parts[$p].min } }
L "=== CHAIN $(if ($ListOnly) { 'LIST ONLY' } else { 'START' }): $($want -join ', '); about $sum min for the parts that can fly$(if ($Stop) { "; no part that would end after $($Stop.ToString('yyyy-MM-dd HH:mm'))" })"
L "    $(Get-LimitNow)"
$no = @($(if (-not $Background) { Get-NotReady $Lane $Runs $TestReady }))
if ($ListOnly) {
  foreach ($x in $no) { L "    a start now would stop: $x" }
  try { $s0 = Get-EventLook $Live; foreach ($x in @(Get-BadEvents $s0 $TestEvents | Where-Object { $_ })) { L "    a start now would stop: $x" }; $x = Get-PowerCut $s0 $TestEvents; if ($x) { L "    a start now would name: $x" } } catch { L "    the event log cannot be read: $($_.Exception.Message)" }
}
else {
  if (-not (Start-KeepAwake)) { $no += 'Windows refused to keep the PC awake' }
  if ($no.Count) { Close-Chain "not ready: $($no -join '; ')" 2 }
  if ($Acknowledge) { Set-EventLook $Live $script:since } else { $script:since = Get-EventLook $Live }
  $s = Get-PcStop 'before the first part'; if ($s) { Close-Chain $s 2 }
}
$script:smokeBad = $false; $script:clock = Get-Date; $done = @{}; $again = @{}   # part -> done; part -> why it may fly once more
# One part, flown or not: its line in $res. $Head: "1/7" or "again".
function Invoke-Part([string]$p, [string]$Head) {
  $q = $Parts[$p]; $miss = Get-Missing $p; $done[$p] = $false
  if (-not $miss -and $p -ne 'rcsmoke' -and $script:smokeBad -and $q.trial -eq $Trial) { $miss = 'the smoke of this package did not pass'; $again[$p] = 'waited for the smoke' }
  if (-not $miss -and -not $ListOnly) { Wait-Lane; $script:clock = Get-Date }
  if (-not $miss -and $Stop -and $script:clock.AddMinutes($q.min) -gt $Stop) { $miss = "no time: over at about $($script:clock.AddMinutes($q.min).ToString('HH:mm')), after -StopAt $($Stop.ToString('HH:mm'))" }
  if ($miss) { $res[$p] = "$(if ($res.Contains($p)) { "$($res[$p]); again " })NOT FLOWN: $miss"; L "=== [$Head] $p NOT FLOWN: $miss"; return }
  $t0 = Get-Date; L "=== [$Head] $p $(if ($ListOnly) { 'PRE-FLIGHT' } else { 'START' }), about $($q.min) min$(if (-not $ListOnly) { ", over at about $($t0.AddMinutes($q.min).ToString('HH:mm'))" })"
  $script:clock = $script:clock.AddMinutes($q.min)
  $src = Join-Path $Live $q.file
  $a = @('-File', $src, '-Trial', $q.trial, '-Commit', $q.commit) + $q.more
  if (-not $NoMenuStart -and (Get-Content -LiteralPath $src -Raw) -match '\[switch\]\$MenuStart') { $a += '-MenuStart' }
  if ($Background) { $a += '-Background' }
  if ($ListOnly) { $a += $(if ($q.queue) { '-ListOnly' } else { '-PreflightOnly' }) }
  $full = Join-Path $Live "session-$day-chain-$p.log"
  & pwsh -NoProfile -NonInteractive @a *>&1 | ForEach-Object {
    $s = [string]$_; $s | Out-File -LiteralPath $full -Append -Encoding utf8
    if ($s -match '^(VERDICT|FAIL|WARN|pre-flight|round:|driver stalls|STARTS WITH|GPU |modules in DCS)|^\d\d:\d\d:\d\d (round folder|items|FLIGHT DONE)|^=== .*(flight over|STOPPED)|\bFLY\b|watchdog (ABORT|OK)|EARLY (ABORT|OK)') { L "    $s" }
  }
  $rc = $LASTEXITCODE; $min = [Math]::Round(((Get-Date) - $t0).TotalMinutes, 1)
  if ($ListOnly) { $done[$p] = -not $rc; $res[$p] = $(if ($rc) { "pre-flight FAIL (exit $rc)" } else { 'pre-flight FAIL 0' }); L "=== [$Head] $p $($res[$p])"; return }
  $v = [string](Get-Receipt $Live $q.item $t0 (Get-Candidate $q.trial) -Background:$Background).verdict
  # pinblock2's NO ANSWER and NOT RESOLVED are answers that leave the question open; the soak must pass (Test-PartDone)
  $done[$p] = (Test-PartDone $p $rc $v) -and $v -notmatch '^(NO ANSWER|READ LATER)'
  $rep = $Background -and (Test-BackgroundReport $rc $v)
  if ($p -eq 'rcsmoke') { $script:smokeBad = -not $done[$p] -and -not $rep }
  $rounds = @(Get-ChildItem -LiteralPath $Runs -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{8}-\d{4}(-\d+)?$' -and $_.CreationTime -ge $t0.AddSeconds(-1) })
  $again.Remove($p)
  if (-not $done[$p] -and -not $Background) {
    # the rig ended it before the reader had anything: a word of a reader that is fixed by its hash may then be INVALID (readout_stockall.py), it is no data all the same
    $why = $(if ($v -cmatch '^($|NO DATA|NO READ-OUT|INVALID)' -and $v -cnotmatch 'watchdog') { Get-RigCause $rounds } else { '' })
    if ($why) { $again[$p] = $why } elseif ($p -eq 'soak' -and -not $rounds.Count -and $again.ContainsKey('verify')) { $again[$p] = 'waited for the verify' }
  }
  $one = "$(if ($done[$p]) { 'DONE' } elseif ($rep) { 'REPORT, still owed in front' } else { 'OPEN' }): $(if ($v) { $v } else { 'no verdict' }) (exit $rc, $min min)$(if ($again[$p]) { "; no data: $($again[$p])" })"
  $res[$p] = "$(if ($res.Contains($p)) { "$($res[$p]); again " })$one"
  L "=== [$Head] $p END $one"
  $s = Get-PcStop "after $p"; if ($s) { Close-Chain $s 2 }
}
$n = 0; foreach ($p in $want) { $n++; Invoke-Part $p "$n/$($want.Count)" }
$second = @($want | Where-Object { $again.ContainsKey($_) })
if ($second.Count -and -not $ListOnly) {
  L "=== second pass, once: $($second -join ', ')"
  foreach ($p in $second) {
    if ($again[$p] -eq 'waited for the verify' -and -not $done['verify']) { continue }   # its queue would refuse it again
    if ($again[$p] -eq 'waited for the smoke' -and $script:smokeBad) { continue }
    Invoke-Part $p 'again'
  }
}
Close-Chain '' $(if (@($want | Where-Object { -not $done[$_] }).Count) { 1 } else { 0 })
