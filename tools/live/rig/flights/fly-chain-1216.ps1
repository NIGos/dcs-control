#Requires -Version 7
# fly-chain-1216.ps1 (2026-12-16): the flights still owed, one after the other, with one log.
#   rcsmoke     release package, fly-r12l-queue.ps1 -Only rcsmoke                                      ~15 min
#   verify      release package, fly-r12l-queue.ps1 -Only verify: its first start                      ~10 min
#   pinblock2   release package, fly-r12-pinblock2.ps1                                          ~22 min (6-8 if one of its looks ends it)
#   soak        release package, fly-r12l-queue.ps1 -Only soak (it asks for this package's own smoke and verify PASS)      ~51 min
#   emptyitems  research package, fly-r12-emptyitems.ps1, with -Counter EmptyItemsCount.exe             ~10 min
#   hold        research package, -HoldScript / -HoldItem (default fly-r12-starthold.ps1 / starthold)                ~16 min
# Each part stands alone: a part that fails, is refused or is INVALID is listed and the next one starts; only a smoke flown here that does not
# pass keeps the other release parts on the ground. The chain stops only when the PC is in a bad
# state: a new driver event or blue screen, an event log that cannot be read, DCS still running after a part. Nothing is closed or repaired here.
# Without -ResTrial (and -Counter for emptyitems) the research parts are listed as waiting; they can fly later with -Only.
#   pwsh -NoProfile -File fly-chain-1216.ps1 -Trial <cand-r12o> -Commit d82cb7bf [-ResTrial <cand-res4> -ResCommit <sha prefix> -Counter <exe>]
#       [-Only <part,part>] [-ListOnly] [-Acknowledge] [-NoMenuStart] [-Background]
# Log: session-<date>-chain.log (milestones); everything a part prints: session-<date>-chain-<part>.log.
# -Background: rcsmoke and soak only, as a report (REPORT in the list); both stay owed in front for the release, so the chain then ends 1.
# Exit 0 every part done, 1 a part open, failed or waiting, 2 stopped by the PC's state.
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$ResTrial = '', [string]$ResCommit = '', [string]$Counter = '',
  [string]$HoldScript = 'fly-r12-starthold.ps1', [string]$HoldItem = 'starthold', [string]$Only = '', [switch]$ListOnly, [switch]$Acknowledge, [switch]$NoMenuStart, [switch]$Background,
  [int]$LockWaitMin = 30, [string]$Lane = 'E:\Storage\Code Projects\DCSControl\artifacts\.lane', [string]$TestEvents = '', [string]$DcsName = 'DCS', [int]$DcsWaitSec = 90)   # -TestEvents, -DcsName, -DcsWaitSec, -Lane: test-chain.ps1
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
. (Join-Path $Live 'candidate.ps1')
. (Join-Path $Live 'night-lib.ps1')
$day = Get-Date -Format 'yyyy-MM-dd'; $Log = Join-Path $Live "session-$day-chain.log"
function L([string]$m) { $x = "$(Get-Date -Format HH:mm:ss) $m"; $x | Out-File -LiteralPath $Log -Append -Encoding utf8; Write-Host $x }
# part -> script, receipt, package, commit, further arguments, what is still missing
$Parts = [ordered]@{
  rcsmoke    = @{ file = 'fly-r12l-queue.ps1'; item = 'rcsmoke'; trial = $Trial; commit = $Commit; more = @('-Only', 'rcsmoke'); min = 15; queue = $true }
  verify     = @{ file = 'fly-r12l-queue.ps1'; item = 'verifyr12'; trial = $Trial; commit = $Commit; more = @('-Only', 'verify'); min = 10; queue = $true }
  pinblock2  = @{ file = 'fly-r12-pinblock2.ps1'; item = 'pinblock2'; trial = $Trial; commit = $Commit; more = @(); min = 22 }
  soak       = @{ file = 'fly-r12l-queue.ps1'; item = 'soak'; trial = $Trial; commit = $Commit; more = @('-Only', 'soak'); min = 51; queue = $true }
  emptyitems = @{ file = 'fly-r12-emptyitems.ps1'; item = 'emptyitems'; trial = $ResTrial; commit = $ResCommit; more = @('-Counter', $Counter); min = 10; need = $Counter }
  hold       = @{ file = $HoldScript; item = $HoldItem; trial = $ResTrial; commit = $ResCommit; more = @(); min = 16 }
}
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
  ''
}
function Get-PcStop([string]$When) {   # '' = go on. The look at the events moves on only when nothing is new, so a restart finds the event again.
  $now = Get-Date; $end = $now.AddSeconds($DcsWaitSec)
  while ((Get-Process $DcsName -ErrorAction SilentlyContinue) -and (Get-Date) -lt $end) { Start-Sleep -Milliseconds 500 }
  if (Get-Process $DcsName -ErrorAction SilentlyContinue) { return "DCS still runs $When" }
  try { $e = @(Get-BadEvents $script:since $TestEvents | Where-Object { $_ }) } catch { return "the event log cannot be read $When ($($_.Exception.Message))" }
  foreach ($x in $e) { L "    $x" }
  if ($e.Count) { return "$($e.Count) new driver event(s) or blue screen(s) $When; look first, then -Acknowledge and -Only" }
  Set-EventLook $Live $now; $script:since = $now; ''
}
function Wait-Lane {   # a part's pre-flight fails while somebody holds the lock: wait for it here
  $f = Join-Path $Lane 'quiet.lock'; $end = (Get-Date).AddMinutes($LockWaitMin); $said = $false
  while ((Test-Path -LiteralPath $f) -and (Get-Date) -lt $end) {
    if (-not $said) { $said = $true; L "    waits for the quiet lock: $(Get-Content -LiteralPath $f -TotalCount 1 -ErrorAction SilentlyContinue)" }; Start-Sleep 5
  }
}
$res = [ordered]@{}; $script:since = Get-Date; $left = @($want)
function Close-Chain([string]$Stop, [int]$Code) {
  if ($Stop) { L "=== CHAIN STOPPED: $Stop" }
  foreach ($p in $want) { L "    $p`: $(if ($res.Contains($p)) { $res[$p] } else { 'not started' })" }
  L "=== CHAIN $(if ($Stop) { 'STOPPED' } else { 'DONE' }), exit $Code"; exit $Code
}
$sum = 0; foreach ($p in $want) { if (-not (Get-Missing $p)) { $sum += $Parts[$p].min } }
L "=== CHAIN $(if ($ListOnly) { 'LIST ONLY' } else { 'START' }): $($want -join ', '); about $sum min for the parts that can fly"
if (-not $ListOnly) {
  if ($Acknowledge) { Set-EventLook $Live $script:since } else { $script:since = Get-EventLook $Live }
  $s = Get-PcStop 'before the first part'; if ($s) { Close-Chain $s 2 }
}
$open = 0; $n = 0; $smokeBad = $false
foreach ($p in $want) {
  $n++; $q = $Parts[$p]; $miss = Get-Missing $p
  if (-not $miss -and $smokeBad -and $q.trial -eq $Trial) { $miss = "the smoke of this package did not pass" }
  if ($miss) { $open++; $res[$p] = "NOT FLOWN: $miss"; L "=== [$n/$($want.Count)] $p NOT FLOWN: $miss"; continue }
  if (-not $ListOnly) { Wait-Lane }
  $t0 = Get-Date; L "=== [$n/$($want.Count)] $p START, about $($q.min) min, over at about $($t0.AddMinutes($q.min).ToString('HH:mm'))"
  $src = Join-Path $Live $q.file
  $a = @('-File', $src, '-Trial', $q.trial, '-Commit', $q.commit) + $q.more
  if (-not $NoMenuStart -and (Get-Content -LiteralPath $src -Raw) -match '\[switch\]\$MenuStart') { $a += '-MenuStart' }
  if ($Background) { $a += '-Background' }
  if ($ListOnly) { $a += $(if ($q.queue) { '-ListOnly' } else { '-PreflightOnly' }) }
  $full = Join-Path $Live "session-$day-chain-$p.log"
  & pwsh -NoProfile -NonInteractive @a *>&1 | ForEach-Object {
    $s = [string]$_; $s | Out-File -LiteralPath $full -Append -Encoding utf8
    if ($s -match '^(VERDICT|FAIL|WARN|pre-flight|round:|driver stalls|STARTS WITH)|^\d\d:\d\d:\d\d (round folder|items|FLIGHT DONE)|^=== .*(flight over|STOPPED)|\bFLY\b|watchdog (ABORT|OK)|EARLY (ABORT|OK)') { L "    $s" }
  }
  $rc = $LASTEXITCODE; $min = [Math]::Round(((Get-Date) - $t0).TotalMinutes, 1)
  if ($ListOnly) { $res[$p] = $(if ($rc) { $open++; "pre-flight FAIL (exit $rc)" } else { 'pre-flight FAIL 0' }); L "=== [$n/$($want.Count)] $p $($res[$p])"; continue }
  $v = [string](Get-Receipt $Live $q.item $t0 (Get-Candidate $q.trial) -Background:$Background).verdict
  # pinblock2's NO ANSWER and NOT RESOLVED are answers that leave the question open; the soak must pass (Test-PartDone)
  $done = (Test-PartDone $p $rc $v) -and $v -notmatch '^(NO ANSWER|READ LATER)'
  $rep = $Background -and (Test-BackgroundReport $rc $v)
  if (-not $done) { $open++; if ($p -eq 'rcsmoke' -and -not $rep) { $smokeBad = $true } }
  $res[$p] = "$(if ($done) { 'DONE' } elseif ($rep) { 'REPORT, still owed in front' } else { 'OPEN' }): $(if ($v) { $v } else { 'no verdict' }) (exit $rc, $min min)"
  L "=== [$n/$($want.Count)] $p END $($res[$p])"
  $s = Get-PcStop "after $p"; if ($s) { Close-Chain $s 2 }
}
Close-Chain '' $(if ($open) { 1 } else { 0 })
