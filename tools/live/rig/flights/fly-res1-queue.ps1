#Requires -Version 7
# fly-res1-queue.ps1 (2026-12-15): the research flights of the developer packages cand-res1, cand-res2 (branch r12/research), in the
# order of their value; no part needs another one, so each can be started alone.
#   towncensus   [OwnCensus] (own renderer), two starts                                                         ~34 min
#   tcull        [D3D] TreeCull, ramp                                                                           ~10 min
#   plean        Q63, [D3D] PayloadLean                                                                         ~40 min
#   ccull-low    [D3D] ComputeCull, low mission                                                                  ~9 min
#   ccull-heavy  the same, heavy mission                                                                         ~9 min
#   tprefetch    [D3D] TerrainPrefetch                                                                          ~29 min
#   thold        [TerrainHold] with the Q62 rider                                                               ~13 min
#   fgoffset     OFXR 0237, [ofxr] release_offset_unfit, fixed 2X on the ramp (cand-res2 on)                ~24 min
#   fgcpu        what the render thread does more at 2X than in Native, a report (cand-res2 on)     ~12 min; its read-out (43 min and more) runs behind the queue
#   From cand-res3 on, only with -Only (fly-night-1215.ps1 flies them so); each has its minutes in -ListOnly:
#   owncockpit       own renderer, census in the cockpit only, with its bench before and after
#   rampfg           tree cull under Auto, then fgoffset with DLSS 5, one start
#   scope            [Diag] TerrainItemsScope, heavy
#   fgoffset-nodlss  fgoffset without DLSS 5, only after a GO with it
#   tcull-low, fgkeys, smoke-ramp, smoke-census   only with -Only (fgkeys: Q60, flown 2026-12-15; smoke: fly-r12-smoke.ps1 for fly-night-1215.ps1)
# First fly-r12-smoke.ps1 (~9 min): a part whose key has no WORKS from a smoke flight of the same payload is refused (2026-12-15: 54 minutes
# went to two observers that did not read). fgkeys, fgoffset and fgcpu have no such key. -ListOnly says which parts are open and which would be refused.
#   pwsh -NoProfile -File fly-res1-queue.ps1 -Trial <cand-res1> -Commit <sha prefix> [-From <part>] [-Only <part,part>] [-ListOnly]
# FLIGHTS OVER in the log = DCS is free and the next round may start. A read-out left for later (read-later.ps1) then runs as a job of its own: it stands
# still while a flight holds the lock. Its verdict: <round>\read-later.log and the receipt, 'READ LATER' until then.
# Driver events and blue screens: looked for before the first part and after each one, since the last look (night-lib.ps1, Get-EventLook: one for the night and every queue). A new one stops
# the queue, also a queue started again after the PC restarted; -Acknowledge goes on once somebody has looked at it. An event log
# that cannot be read stops it too. A part that fails, is refused or is INVALID does not stop the others; the queue then ends 1,
# and 2 when it was stopped by such an event or an unreadable log.
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$From = '', [string]$Only = '',
  [switch]$Acknowledge, [switch]$ListOnly, [string]$TestEvents = '')   # -TestEvents: test-res1-queue.ps1 only
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-research-res3'
. (Join-Path $Live 'candidate.ps1')
. (Join-Path $Live 'night-lib.ps1')   # Get-BadEvents
$Parts = [ordered]@{
  'towncensus'  = @('fly-r12-towncensus.ps1', 'towncensus', @(), 'own')
  'tcull'       = @('fly-r12-tcull.ps1', 'tcull-ramp', @('-Repo', $Repo, '-Mission', 'ramp'), 'tcull')
  'plean'       = @('fly-r12-fiq.ps1', 'plean', @('-Item', 'plean'), 'plean')
  'ccull-low'   = @('fly-r12-ccull.ps1', 'ccull-low', @('-Repo', $Repo, '-Mission', 'low'), 'ccull')
  'ccull-heavy' = @('fly-r12-ccull.ps1', 'ccull-heavy', @('-Repo', $Repo, '-Mission', 'heavy'), 'ccull')
  'tprefetch'   = @('fly-r12-tprefetch.ps1', 'tprefetch', @(), 'tprefetch')
  'thold'       = @('fly-r12-thold.ps1', 'thold', @(), 'thold')
  'fgoffset'    = @('fly-r12-fgoffset.ps1', 'fgoffset', @(), '')
  'fgcpu'       = @('fly-r12-fgcpu.ps1', 'fgcpu', @('-ReadLater'), '')
  'owncockpit'  = @('fly-r12-owncockpit.ps1', 'owncockpit', @('-Repo', $Repo), '')   # no smoke: the check of its first three minutes asks for the census' lines
  'rampfg'      = @('fly-r12-rampfg.ps1', 'fgoffset', @('-Repo', $Repo), '')
  'scope'       = @('fly-r12-scope.ps1', 'scope', @(), 'scope')
  'fgoffset-nodlss' = @('fly-r12-fgoffset.ps1', 'fgoffset', @('-Starts', 'fgf'), '')
  'tcull-low'   = @('fly-r12-tcull.ps1', 'tcull-low', @('-Repo', $Repo, '-Mission', 'low'), 'tcull')
  'fgkeys'      = @('fly-r12-fgkeys.ps1', 'fgkeys', @('-Repo', $Repo, '-GpuQueue'), '')
  'smoke-ramp'   = @('fly-r12-smoke.ps1', 'keysmoke', @('-Part', 'ramp'), '')
  'smoke-census' = @('fly-r12-smoke.ps1', 'keysmoke', @('-Part', 'census'), '')
}
$want = @($Parts.Keys | Where-Object { $_ -notin 'owncockpit', 'rampfg', 'scope', 'fgoffset-nodlss', 'tcull-low', 'fgkeys', 'smoke-ramp', 'smoke-census' })
if ($Only) { $want = @($Only -split ',' | ForEach-Object Trim | Where-Object { $_ }) }
$bad = @($want + @($From | Where-Object { $_ }) | Where-Object { $_ -notin $Parts.Keys })
if ($bad.Count) { Write-Host "unknown part: $($bad -join ', ') (one of $($Parts.Keys -join ', '))"; exit 1 }
if ($From) { if ($From -notin $want) { Write-Host "-From $From is not among the parts to fly"; exit 1 }; $want = @($want | Select-Object -Skip ([Array]::IndexOf($want, $From))) }
$Log = Join-Path $Live "session-$(Get-Date -Format 'yyyy-MM-dd')-res1.log"
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8; Write-Host $m }
function Stop-OnEvents([datetime]$Since, [string]$When) {   # $true: stop. The look is written only when nothing is new, so a restart finds it again.
  $now = Get-Date
  try { $e = @(Get-BadEvents $Since $TestEvents | Where-Object { $_ }) } catch { L "=== res1 queue STOPPED ${When}: the event log cannot be read ($($_.Exception.Message))"; return $true }
  foreach ($x in $e) { L "    $x" }
  if ($e.Count) { L "=== res1 queue STOPPED ${When}: $($e.Count) new driver event(s) or blue screen(s). Look first; then -Acknowledge and -From"; return $true }
  $x = Get-PowerCut $Since $TestEvents; if ($x) { L "    $x" }
  Set-EventLook $Live $now; $script:since = $now
  L "    no new driver event, no blue screen ($When)"
  $false
}
L "=== $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') res1 queue on $Trial ($Commit): $($want -join ', ')$(if ($ListOnly) { ' (LIST ONLY)' })"
$cand = Get-Candidate $Trial; $open = @(); $owed = @(); $script:since = Get-Date
if (-not $ListOnly) {
  if (-not $cand.commit.StartsWith($Commit) -or -not $cand.payload) { L "=== res1 queue STOPPED: the package is commit '$($cand.commit)', not $Commit, or has no payload"; exit 1 }
  if ($Acknowledge) { Set-EventLook $Live $script:since } else { $script:since = Get-EventLook $Live }
  if (Stop-OnEvents $script:since 'before the first part') { exit 2 }
}
foreach ($p in $want) {
  $file, $item, $more, $key = $Parts[$p]
  $stop = $(if ($key) { Get-SmokeStop $Live $key $cand } else { '' })
  if (-not $stop -and $Only) { $stop = Get-PartStop $Live $p $cand }
  if ($stop) { $open += $p; L "=== $p $(if ($ListOnly) { 'would be ' })REFUSED: $stop"; if (-not $ListOnly) { continue } }
  if ($p -eq 'fgoffset-nodlss' -and -not $ListOnly) { $more = @($more) + @('-First', (Get-Receipt $Live 'fgoffset' ([datetime]'2026-01-01') $cand).round) }
  $t0 = Get-Date; L "=== $($t0.ToString('HH:mm:ss')) $p start"
  $a = @('-File', (Join-Path $Live $file), '-Trial', $Trial, '-Commit', $Commit) + $more; if ($ListOnly) { $a += '-PreflightOnly' }
  & pwsh -NoProfile -NonInteractive @a *>&1 | ForEach-Object { $s = [string]$_; $s | Out-File -LiteralPath $Log -Append -Encoding utf8; if ($s -match '^(VERDICT|REPORT|pre-flight|FAIL|===)') { Write-Host $s } }
  $rc = $LASTEXITCODE
  L "=== $(Get-Date -Format HH:mm:ss) $p end: exit $rc, $([int]((Get-Date) - $t0).TotalMinutes) min"
  if ($ListOnly) { if ($rc -and $p -notin $open) { $open += $p }; continue }
  $j = Get-Receipt $Live $item $t0 $cand; if ([string]$j.verdict -ceq 'READ LATER') { $owed += [string]$j.round }
  if (-not (Test-PartDone $p $rc ([string]$j.verdict))) { $open += $p; L "=== $p`: failed or not flown ('$($j.verdict)')" }
  if (Stop-OnEvents $script:since "after $p") { if ($open.Count) { L "=== failed or not flown: $($open -join ', ')" }; foreach ($o in $owed) { L "=== owed: the read-out of $o (read-later.ps1 -Round)" }; exit 2 }
}
if ($open.Count) { L "=== res1 queue: failed or not flown: $($open -join ', ')" }
if (-not $ListOnly) { L "=== $(Get-Date -Format HH:mm:ss) FLIGHTS OVER" }
foreach ($o in $owed) {
  $q = Start-Process pwsh -ArgumentList '-NoProfile', '-NonInteractive', '-File', "`"$(Join-Path $Live 'read-later.ps1')`"", '-Round', "`"$o`"" -WindowStyle Hidden -PassThru
  L "=== read-out of $o runs behind the queue (pid $($q.Id)): $(Join-Path $o 'read-later.log')"
}
L "=== $(Get-Date -Format HH:mm:ss) RES1 QUEUE DONE"
exit $(if ($open.Count) { 1 } else { 0 })
