#Requires -Version 7
# fly-pcfree-1216.ps1 (2026-12-16): everything that waits for a PC without the pilot, one after the other, with one log.
#   engine   scripts\build-dcsqvcull.ps1 of -Tree: the engine's tests with the timing ones       (a build script runs only what has not passed yet for these sources;
#   cheeky   scripts\build-upstream.ps1 -Component cheeky                                         each takes the lane itself)
#   ofxr     scripts\build-ofxr-djules75.ps1, with its pacing phase
#   price    -PriceScript, the tree cull price run (it takes the exclusive lock itself)           ~2 min, at most 20
#   chain    fly-chain-1216.ps1 with -Trial, -Commit, -ResTrial, -ResCommit, -Counter, -StopAt    the flights
# A step that fails, is refused or runs into its limit is listed and the next one starts. Only a PC in a bad state stops the sequence: a new driver event or blue screen, an
# event log that cannot be read, DCS still running after a step. What would keep the flights down (no headset, a locked screen, a program to be closed: Get-NotReady) is said before the first
# step, and nothing starts then (exit 2). The PC is kept awake. -StopAt <time>: no step or flight starts that would end after it (a step by its limit); default none. While pilot-busy.flag exists no step runs (each is listed so); this script never removes the flag.
#   pwsh -NoProfile -File fly-pcfree-1216.ps1 -Trial <cand-r12p> -Commit 2cbc15bd [-ResTrial <cand-res4> -ResCommit <sha> -Counter <exe>] [-Only engine,cheeky,ofxr,price,chain]
#       [-Tree <worktree the package was built from>] [-StopAt <HH:mm>] [-ListOnly] [-Acknowledge]
# -ListOnly: is everything there, the chain's pre-flights; runs nothing, also with the pilot at the PC. Log: session-<date>-pcfree.log; a step's words: session-<date>-pcfree-<step>.log.
# Exit 0 every step done, 1 a step failed, open or not run, 2 stopped by the PC's state.
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$ResTrial = '', [string]$ResCommit = '', [string]$Counter = '',
  [string]$Tree = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ',
  [string]$PriceScript = "$env:LOCALAPPDATA\Temp\claude\s\527540913100\scratchpad\cull-wide\pcfree\tree-price.ps1",
  [string]$Only = '', [string]$StopAt = '', [switch]$ListOnly, [switch]$Acknowledge,
  [string]$Lane = 'E:\Storage\Code Projects\DCSControl\artifacts\.lane', [string]$TestEvents = '', [string]$DcsName = 'DCS', [int]$DcsWaitSec = 90, [double]$TestMinute = 1,
  [string]$Runs = 'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs', [string]$TestReady = '')   # the last two lines: test-pcfree.ps1
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
. (Join-Path $Live 'candidate.ps1'); . (Join-Path $Live 'night-lib.ps1')
$day = Get-Date -Format 'yyyy-MM-dd'; $Log = Join-Path $Live "session-$day-pcfree.log"; $Busy = Join-Path $Lane 'pilot-busy.flag'
function L([string]$m) { $x = "$(Get-Date -Format HH:mm:ss) $m"; $x | Out-File -LiteralPath $Log -Append -Encoding utf8; Write-Host $x }
$S = Join-Path $Tree 'scripts'
$Steps = [ordered]@{
  engine = @{ file = Join-Path $S 'build-dcsqvcull.ps1'; args = @(); limit = 45; tree = $true; tests = 'dcsqvcull' }
  cheeky = @{ file = Join-Path $S 'build-upstream.ps1'; args = @('-Component', 'cheeky'); limit = 60; tree = $true; tests = 'cheeky' }
  ofxr   = @{ file = Join-Path $S 'build-ofxr-djules75.ps1'; args = @(); limit = 60; tree = $true; tests = 'ofxr-djules75' }
  price  = @{ file = $PriceScript; args = @('-WaitMinutes', '15'); limit = 20 }
  chain  = @{ file = Join-Path $Live 'fly-chain-1216.ps1'; limit = 0 }   # no limit: the chain knows its flights, and a cut would leave DCS up
}
$more = @('-Trial', $Trial, '-Commit', $Commit, '-Lane', $Lane, '-DcsName', $DcsName, '-DcsWaitSec', "$DcsWaitSec")
try { $Stop = Get-StopTime $StopAt } catch { Write-Host "-StopAt '$StopAt' is no time"; exit 1 }
if ($Stop) { $StopAt = $Stop.ToString('s') }
foreach ($n in 'ResTrial', 'ResCommit', 'Counter', 'TestEvents', 'TestReady', 'StopAt') { $v = (Get-Variable $n).Value; if ($v) { $more += "-$n", $v } }
$Steps.chain.args = $more
$want = @($Steps.Keys); if ($Only) { $want = @($Only -split ',' | ForEach-Object Trim | Where-Object { $_ }) }
$bad = @($want | Where-Object { $_ -notin $Steps.Keys }); if ($bad.Count -or -not $want.Count) { Write-Host "unknown step: $($bad -join ', ') (one of $($Steps.Keys -join ', '))"; exit 1 }
$want = @($Steps.Keys | Where-Object { $_ -in $want })   # always in this order: the price run refuses while DCS runs
function Get-Missing([string]$n) {   # '' = it can run
  $q = $Steps[$n]
  if (-not (Test-Path -LiteralPath $q.file)) { return "not there: $($q.file)" }
  if ($q.tree) { $h = [string](& git -C $Tree rev-parse HEAD 2>$null); if (-not $h.StartsWith($Commit)) { return "$Tree is at '$($h.Substring(0, [Math]::Min(8, $h.Length)))', not at $Commit" }
    $d = @(& git -C $Tree status --porcelain --untracked-files=no --ignore-submodules=dirty 2>$null); if ($d.Count) { return "$Tree has $($d.Count) changed file(s): its tests would not be the package's" } }
  ''
}
function Get-PcStop([string]$When) {   # as fly-chain-1216.ps1: the look at the events moves on only when nothing is new
  $now = Get-Date; $end = $now.AddSeconds($DcsWaitSec)
  while ((Get-Process $DcsName -ErrorAction SilentlyContinue) -and (Get-Date) -lt $end) { Start-Sleep -Milliseconds 500 }
  if (Get-Process $DcsName -ErrorAction SilentlyContinue) { return "DCS still runs $When" }
  try { $e = @(Get-BadEvents $script:since $TestEvents | Where-Object { $_ }) } catch { return "the event log cannot be read $When ($($_.Exception.Message))" }
  foreach ($x in $e) { L "    $x" }
  if ($e.Count) { return "$($e.Count) new driver event(s) or blue screen(s) $When; look first, then -Acknowledge and -Only" }
  $x = Get-PowerCut $script:since $TestEvents; if ($x) { L "    $x" }
  Set-EventLook $Live $now; $script:since = $now; ''
}
# One step as a process of its own, its words in $Out; ended with its children at the limit (minutes, 0 = none).
function Invoke-Step($q, [string[]]$Extra, [string]$Out) {
  $err = "$Out.err"; $a = @('-NoProfile', '-NonInteractive', '-File', $q.file) + $q.args + $Extra | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }
  $p = Start-Process (Get-Process -Id $PID).Path -ArgumentList $a -WindowStyle Hidden -PassThru -RedirectStandardOutput $Out -RedirectStandardError $err; $null = $p.Handle
  $cut = $false; if ($q.limit) { if (-not $p.WaitForExit([int]($q.limit * $TestMinute * 60000))) { $cut = $true; $p.Kill($true); $null = $p.WaitForExit(15000) } } else { $p.WaitForExit() }
  $t = @(Get-Content -LiteralPath $Out -ErrorAction SilentlyContinue) + @(Get-Content -LiteralPath $err -ErrorAction SilentlyContinue) | ForEach-Object { [string]$_ -replace "`e\[[0-9;]*m" } | Where-Object { $_.Trim() }
  # A compiler's helper process that outlives the step can keep both files open: then both stay as written.
  $written = $false; foreach ($i in 1..10) { try { [IO.File]::WriteAllLines($Out, [string[]]@($t)); $written = $true; break } catch { if ($i -eq 10) { L '    its log stays raw: another process still has the file open' } else { Start-Sleep -Milliseconds 300 } } }
  if ($written) { Remove-Item -LiteralPath $err -ErrorAction SilentlyContinue }
  [pscustomobject]@{ code = $(if ($cut) { -1 } else { $p.ExitCode }); cut = $cut; text = @($t) }
}
# What a step's end means: done or not, and the sentence for the list.
function Get-StepResult([string]$n, $r, [double]$limit) {
  $last = [string]($r.text | Select-Object -Last 1); $no = { param($w) [pscustomobject]@{ ok = $false; say = $w } }; $yes = { param($w) [pscustomobject]@{ ok = $true; say = $w } }
  if ($r.cut) { return & $no "ENDED at its limit of $limit min; last words: $last" }
  if ($n -eq 'price') {
    $v = [string]($r.text | Where-Object { $_ -match '^TREE PRICE: ' } | Select-Object -Last 1); $g = [string]($r.text | Where-Object { $_ -match '^\s*logs:' } | Select-Object -Last 1)
    if ($r.code -eq 0 -and $v -match '^TREE PRICE: VALID') { return & $yes "$v$(if ($g) { " | $($g.Trim())" })" }
    return & $no "FAILED (exit $($r.code)): $(if ($v) { $v } else { "no TREE PRICE line; last words: $last" })"
  }
  if ($n -eq 'chain') { return [pscustomobject]@{ ok = $r.code -eq 0; say = "$(if ($r.code -eq 0) { 'DONE' } elseif ($r.code -eq 1) { 'OPEN PARTS' } elseif ($r.code -eq 2) { 'STOPPED by the PC''s state' } else { 'FAILED' }) (exit $($r.code))" } }
  # a build script ends with 0 also when its timing tests were left out
  $left = [string]($r.text | Where-Object { $_ -match 'TIMING TESTS NOT VERIFIED|Pacing tests skipped|REFUSED:' } | Select-Object -First 1)
  if ($r.code -ne 0) { $why = [string]($r.text | Where-Object { $_ -match 'failed|error|not started' } | Select-Object -Last 1); return & $no "FAILED (exit $($r.code)): $(if ($why) { $why.Trim() } else { $last })" }
  if ($left) { return & $no "TIMING TESTS NOT RUN: $($left.Trim())" }
  if ($r.text -match 'tests passed|Total Test time') { return & $yes 'PASSED' }
  & $yes 'PASSED BEFORE for these sources, not run again'
}
$res = [ordered]@{}; $script:since = Get-Date; $open = 0
function Close-Run([string]$Stop, [int]$Code) {
  if ($Stop) { L "=== PC-FREE SEQUENCE STOPPED: $Stop" }
  foreach ($n in $want) { L "    $n`: $(if ($res.Contains($n)) { $res[$n] } else { 'not started' })" }
  L "=== PC-FREE SEQUENCE $(if ($Stop) { 'STOPPED' } else { 'DONE' }), exit $Code"; exit $Code
}
L "=== PC-FREE SEQUENCE $(if ($ListOnly) { 'LIST ONLY' } else { 'START' }): $($want -join ', ')$(if (Test-Path -LiteralPath $Busy) { '; pilot-busy.flag is there' })"
L "    $(Get-LimitNow)"
$no = @(Get-NotReady $Lane $Runs $TestReady | Where-Object { $_ -notmatch '^pilot-busy' -or $ListOnly })   # with the flag every step is listed as not run, below
if ($ListOnly) {
  foreach ($x in $no) { L "    a start now would not fly: $x" }
  try { $s0 = Get-EventLook $Live; foreach ($x in @(Get-BadEvents $s0 $TestEvents | Where-Object { $_ })) { L "    a start now would stop: $x" }; $x = Get-PowerCut $s0 $TestEvents; if ($x) { L "    a start now would name: $x" } } catch { L "    the event log cannot be read: $($_.Exception.Message)" }
}
else {
  if (-not (Start-KeepAwake)) { $no += 'Windows refused to keep the PC awake' }
  if ($no.Count) { Close-Run "not ready: $($no -join '; ')" 2 }
  if ($Acknowledge) { Set-EventLook $Live $script:since } else { $script:since = Get-EventLook $Live }
  $x = Get-PcStop 'before the first step'; if ($x) { Close-Run $x 2 }
}
$i = 0
foreach ($n in $want) {
  $i++; $q = $Steps[$n]; $head = "=== [$i/$($want.Count)] $n"; $miss = Get-Missing $n
  if (-not $miss -and -not $ListOnly -and (Test-Path -LiteralPath $Busy)) { $miss = 'the pilot is at the PC (pilot-busy.flag)' }
  if (-not $miss -and $Stop -and $q.limit -and (Get-Date).AddMinutes($q.limit) -gt $Stop) { $miss = "no time: it may take until $((Get-Date).AddMinutes($q.limit).ToString('HH:mm')), after -StopAt $($Stop.ToString('HH:mm'))" }
  if ($miss) { $open++; $res[$n] = "NOT RUN: $miss"; L "$head $($res[$n])"; continue }
  $out = Join-Path $Live "session-$day-pcfree-$n.log"
  if ($ListOnly -and $n -ne 'chain') {
    $tests = ''; if ($q.tests) { $f = Join-Path $Tree "artifacts\native\$($q.tests)\CTestTestfile.cmake"; $tests = $(if (Test-Path -LiteralPath $f) { '; built' } else { '; not built yet: it compiles first' }) }
    $res[$n] = "ready$tests, at most $($q.limit) min"; L "$head $($res[$n])"; continue
  }
  $t0 = Get-Date; L "$head START$(if ($q.limit) { ", at most $($q.limit) min" }); its words: $out"
  $r = Invoke-Step $q $(if ($ListOnly) { @('-ListOnly') } elseif ($n -eq 'chain' -and $Acknowledge) { @('-Acknowledge') } else { @() }) $out
  if ($n -eq 'chain') { $tail = @($r.text | Where-Object { $_ -match '^\d\d:\d\d:\d\d     \w+: |=== CHAIN (STOPPED|DONE)' }); foreach ($x in $tail) { L "    chain: $($x.Substring([Math]::Min(9, $x.Length)).Trim())" } }
  $v = Get-StepResult $n $r $q.limit; $res[$n] = "$($v.say), $([Math]::Round(((Get-Date) - $t0).TotalMinutes, 1)) min"; if (-not $v.ok) { $open++ }
  L "$head END $($res[$n])"
  if ($ListOnly) { continue }
  if ($n -eq 'chain' -and $r.code -eq 2) { Close-Run 'the chain was stopped by the PC''s state' 2 }
  $x = Get-PcStop "after $n"; if ($x) { Close-Run $x 2 }
}
Close-Run '' $(if ($open) { 1 } else { 0 })
