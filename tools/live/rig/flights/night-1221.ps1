#Requires -Version 7
# night-1221.ps1 (2026-12-21): tonight's session, unattended, from ONE package, most valuable first; modelled on night-1216.ps1 and fly-chain-1216.ps1.
#   eifflight, nightgains (with the TerrainHold census), ah64hud (GitHub #64), one start per scene of night-1221-levers.json, gpumap (the F-16C glass cockpit: CPU trace and GPU
#   map), fgoffset, bench (compute cull observer), ccull-low, ccull-heavy, ccull-lever (after a PASS of both), and last sixcores (the recorders with DCS held to six cores).
# It does not start, and says why, while DCS, DCS Control, Unreal, a game, Tobii GameHub or a TeamViewer session runs, the pilot's flag is there, the screen is locked or a driver
# event or blue screen is new (-Acknowledge: looked at). It never closes a program of the pilot. Between the parts it looks again: something of that kind for 5 minutes ends it.
# A failed flight does not stop it; a new driver event or blue screen, DCS that does not close or a round that did not put the PC back does. A part flies a second time only
# when its start never reached the cockpit. Every part not flown is named with its reason in the summary.
#   pwsh -NoProfile -File night-1221.ps1 -Trial <package> -Commit <sha prefix> [-Repo <worktree of the package>] [-TestExe <test_main.exe>] [-List <levers.json>] [-Only a,b]
#        [-StopAt HH:mm] [-Acknowledge] | -ListOnly (pre-flights and minutes) | -DryRun (the rig's dry run) | -RestoreOnly (what a crash may have left)
# Summary: night-1221-<time>.md, log beside it. Exit 0 every part done, 1 a part open, 2 stopped by the PC's state, 3 not started.
param([string]$Trial = '', [string]$Commit = '', [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\integ-levers', [string]$TestExe = '', [string]$List = '',
  [string]$Only = '', [string]$StopAt = '', [switch]$Acknowledge, [switch]$ListOnly, [switch]$DryRun, [switch]$RestoreOnly,
  [string]$Live = $PSScriptRoot, [string]$Lane = 'E:\Storage\Code Projects\DCSControl\artifacts\.lane', [string]$Runs = 'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs',
  [string]$TestReady = '', [string]$TestEvents = '', [string]$DcsName = 'DCS', [int]$WaitClearSec = 300, [int]$DcsWaitSec = 90)   # this line: test-night-1221.ps1
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'candidate.ps1'); . (Join-Path $PSScriptRoot 'night-lib.ps1'); . (Join-Path $PSScriptRoot 'autoexec-line.ps1'); . (Join-Path $PSScriptRoot 'levers-list.ps1')
$Dry = $ListOnly -or $DryRun
$stamp = "$(Get-Date -Format 'yyyyMMdd-HHmmss')$(if ($ListOnly) { '-list' } elseif ($DryRun) { '-dry' })"; $Sum = Join-Path $Live "night-1221-$stamp.md"; $Log = Join-Path $Live "night-1221-$stamp.log"
$AxRecord = Join-Path $Live 'autoexec-night.json'; $Head = Join-Path $Live 'night-headset.json'; $Flag = Join-Path $Live 'skip-ccull.flag'; $FlagAside = "$Flag.night-1221"
function Say([string]$m) { $x = "$(Get-Date -Format 'HH:mm:ss') $m"; $x | Out-File -LiteralPath $Log -Append -Encoding utf8; Write-Host $x }
$notes = [Collections.Generic.List[string]]::new(); $rows = [ordered]@{}; $begun = Get-Date
function Save([string]$State) {
  $o = @("# Night of 2026-12-21: $State", '', "Package $Trial, commit $Commit. Begun $($begun.ToString('yyyy-MM-dd HH:mm')), this page $(Get-Date -Format 'HH:mm').", '', '| part | flown | minutes (planned) | result |', '|---|---|---|---|')
  foreach ($k in $rows.Keys) { $r = $rows[$k]; $o += "| $k | $($r.flown) | $($r.min) ($($r.plan)) | $(([string]$r.text) -replace '\|', '/' -replace '\r?\n', ' ') |" }
  if ($notes.Count) { $o += @('') + @($notes | ForEach-Object { "- $_" }) }
  [IO.File]::WriteAllLines($Sum, [string[]]$o, [Text.UTF8Encoding]::new($false))
}
# --- what a crash of an earlier start may have left, before anything else
function Repair {
  if ((Test-Path -LiteralPath $FlagAside) -and -not (Test-Path -LiteralPath $Flag)) { Move-Item -LiteralPath $FlagAside -Destination $Flag; Say 'skip-ccull.flag is back' }
  $script:ax = Restore-Ax $AxRecord; if (-not $script:ax.ok -or $script:ax.text -notmatch 'nothing to put back') { Say $script:ax.text; $notes.Add($script:ax.text) }
}
if ($Dry) { if (Test-Path -LiteralPath $AxRecord) { Say "a change of autoexec.cfg is still open ($AxRecord): -RestoreOnly puts it back" } } else { Repair }
if ($RestoreOnly) { Say "restore only: $($script:ax.text)"; exit $(if ($script:ax.ok) { 0 } else { 1 }) }
if (-not $Trial -or -not $Commit) { Say 'not started: -Trial and -Commit are needed'; exit 3 }
if (-not $TestExe) { $TestExe = Join-Path $Repo 'artifacts\native\dcsqvcull\test\test_main.exe' }; if (-not $List) { $List = Join-Path $PSScriptRoot 'night-1221-levers.json' }
$Stop = Get-StopTime $StopAt; $Pay = Join-Path $Trial 'files\components\dcsqvcull\DcsQvCullPayload.dll'

# --- the parts. min: the pre-flight's own estimate (their playlists); item: the receipt's name
$Parts = [ordered]@{
  eifflight = @{ file = 'fly-r12-eifflight.ps1'; item = 'eifflight'; min = 31.8; more = @('-Repo', $Repo) }
  nightgains = @{ file = 'fly-r12-nightgains.ps1'; item = 'nightgains'; min = 27; more = @('-Census', 'TerrainHold/WithSkip=1') }
  ah64hud = @{ file = 'fly-r12-ah64hud.ps1'; item = 'ah64hud'; min = 11; more = @() }
  fgoffset = @{ file = 'fly-r12-fgoffset.ps1'; item = 'fgoffset'; min = 16; more = @('-Starts', 'fgn') }
  bench = @{ file = ''; item = ''; min = 7; more = @() }
  'ccull-low' = @{ file = 'fly-r12-ccull.ps1'; item = 'ccull-low'; min = 10; more = @('-Mission', 'low', '-Repo', $Repo) }
  'ccull-heavy' = @{ file = 'fly-r12-ccull.ps1'; item = 'ccull-heavy'; min = 10; more = @('-Mission', 'heavy', '-Repo', $Repo) }
  'ccull-lever' = @{ file = 'fly-r12-ccull.ps1'; item = 'ccull-lever-low'; min = 10; more = @('-Mission', 'low', '-Lever', '-Repo', $Repo) }
  gpumap = @{ file = 'fly-r12-gpumap.ps1'; item = 'gpumap'; min = 14; more = @('-Mission', 'glass') }
  sixcores = @{ file = 'fly-r12-levers.ps1'; item = 'levers-heavy-6cores'; min = 16; more = @('-Scene', 'heavy', '-List', (Join-Path $PSScriptRoot 'night-1221-sixcores.json'), '-Cores', '6') }
}
$lev = @(Read-Levers $List $Pay)
foreach ($l in $lev | Where-Object { $_.why }) { $notes.Add("LEVER NOT FLOWN $($l.name): $($l.why)"); Say $notes[-1] }
if (-not $lev.Count) { $notes.Add("lever slots: the list $List is empty") ; Say $notes[-1] }
foreach ($s in 'heavy', 'ramp', 'low') {
  $x = @($lev | Where-Object { -not $_.why -and $_.scene -eq $s }); if (-not $x.Count) { continue }
  $sec = ($x | ForEach-Object { 8 + $_.cycles * (80 + $_.warmSec) } | Measure-Object -Sum).Sum
  $Parts["levers-$s"] = @{ file = 'fly-r12-levers.ps1'; item = "levers-$s"; min = [Math]::Round(($sec + 380) / 60, 1); more = @('-Scene', $s, '-List', $List) }
}
# by value: what decides a lever or a bug first; the parked compute cull and the question about other PCs last
$q = [ordered]@{}; foreach ($p in 'eifflight', 'nightgains', 'ah64hud', 'levers-heavy', 'levers-ramp', 'levers-low', 'gpumap', 'fgoffset', 'bench', 'ccull-low', 'ccull-heavy', 'ccull-lever', 'sixcores') { if ($Parts.Contains($p)) { $q[$p] = $Parts[$p] } }
$Parts = $q
$want = @($Parts.Keys); if ($Only) { $want = @($Only -split ',' | ForEach-Object Trim | Where-Object { $_ }) }
$bad = @($want | Where-Object { $_ -notin $Parts.Keys }); if ($bad.Count) { Say "not started: no part $($bad -join ', ') (there are $($Parts.Keys -join ', '))"; exit 3 }
foreach ($p in $Parts.Keys) { $rows[$p] = @{ flown = 'no'; min = '-'; plan = $Parts[$p].min; text = $(if ($p -in $want) { 'NOT FLOWN: not reached' } else { 'NOT FLOWN: left out by -Only' }); done = $false } }

function Get-InTheWay {   # one line each; looks only
  Get-NotReady $Lane $Runs $TestReady
  if (-not $TestReady) {
    foreach ($n in @(Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -match '^(UnrealEditor|UE4Editor|UE5Editor|CrashReportClientEditor)' } | ForEach-Object ProcessName | Sort-Object -Unique)) { "$n is running: Unreal is open" }
    foreach ($g in @(Get-Games)) { "$g is running" }
  }
}
function Get-PcStop([string]$When) {   # '' = go on
  $end = (Get-Date).AddSeconds($DcsWaitSec); while ((Get-Process $DcsName -ErrorAction SilentlyContinue) -and (Get-Date) -lt $end) { Start-Sleep -Milliseconds 500 }
  if (Get-Process $DcsName -ErrorAction SilentlyContinue) { return "DCS still runs $When" }
  $now = Get-Date
  try { $e = @(Get-BadEvents $script:since $TestEvents | Where-Object { $_ }); $cut = Get-PowerCut $script:since $TestEvents } catch { return "the event log cannot be read $When ($($_.Exception.Message))" }
  foreach ($x in $e) { $notes.Add($x); Say "    $x" }
  if ($e.Count) { return "$($e.Count) new driver event(s) or blue screen(s) $When" }
  if ($cut) { $notes.Add($cut); Say "    $cut" }
  Set-EventLook $Live $now; $script:since = $now; ''
}
function Get-Rounds([datetime]$Since) { @(Get-ChildItem -LiteralPath $Runs -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{8}-\d{4}(-\d+)?$' -and $_.CreationTime -ge $Since.AddSeconds(-1) } | Sort-Object CreationTime) }
# Did any start of these rounds reach the cockpit? The rig writes its first mark only behind DCS's own word that the mission runs.
function Test-Cockpit($Rounds) { foreach ($r in $Rounds) { foreach ($f in @(Get-ChildItem -Path (Join-Path $r.FullName 'rig\*\marks.tsv') -File -ErrorAction SilentlyContinue)) { if (@(Get-Content -LiteralPath $f.FullName).Count -gt 1) { return $true } } }; $false }
function Get-Unfinished($Rounds) { foreach ($r in $Rounds) { if ((Test-Path -LiteralPath (Join-Path $r.FullName 'as-found.json')) -and -not (Select-String -LiteralPath (Join-Path $r.FullName 'steps-agent.log') -SimpleMatch 'FINISH DONE' -Quiet -ErrorAction SilentlyContinue)) { return $r.Name } }; '' }
function Get-Why($Rounds, $Lines) {   # the rig's or the pre-flight's own words
  foreach ($r in $Rounds) { foreach ($f in @(Get-ChildItem -Path (Join-Path $r.FullName 'rig\*\run.json') -File -ErrorAction SilentlyContinue)) { try { $j = Get-Content -LiteralPath $f.FullName -Raw | ConvertFrom-Json; if ($j.error) { return [string]$j.error } } catch { } }
    $m = @(Select-String -LiteralPath (Join-Path $r.FullName 'steps-agent.log') -Pattern 'not flying.*|not taken: .*|round FAILED: .*' -ErrorAction SilentlyContinue); if ($m.Count) { return $m[-1].Matches[0].Value } }
  $x = @($Lines | Where-Object { $_ -match '^FAIL |not flying|put off' } | Select-Object -First 4); $(if ($x.Count) { $x -join '; ' } else { [string]($Lines | Where-Object { $_ } | Select-Object -Last 1) })
}
# What the readers do not say in their verdict.
function Add-Extra([string]$P, $Rounds, $Lines) {
  $logs = @($Rounds | ForEach-Object { Get-ChildItem -Path (Join-Path $_.FullName 'rig\*\DcsQvCull.log') -File -ErrorAction SilentlyContinue })
  if ($P -eq 'eifflight') {
    $f = @($Rounds | ForEach-Object { Get-ChildItem -Path (Join-Path $_.FullName 'rig\*\cheeky\CheekyFoveatedDLSS-Loader.log') -File -ErrorAction SilentlyContinue })
    $v = @($f | ForEach-Object { [regex]::Matches((Get-Content -LiteralPath $_.FullName -Raw), '\d+\.\d+\.\d+-dcsc\.\d+') | ForEach-Object Value } | Sort-Object -Unique)
    $notes.Add("Cheeky loader: $(if (-not $f.Count) { 'NO CheekyFoveatedDLSS-Loader.log in the round' } elseif ($v -contains '0.5.4-dcsc.1') { '0.5.4-dcsc.1, as wanted' } elseif ($v.Count) { "$($v -join ', '), WANTED 0.5.4-dcsc.1" } else { 'the log names no version, WANTED 0.5.4-dcsc.1' })")
    foreach ($r in $Rounds) { $j = Join-Path $r.FullName 'readout-emptyskip-flight.json'; if (Test-Path -LiteralPath $j) { $x = Get-Content -LiteralPath $j -Raw | ConvertFrom-Json; $notes.Add("empty items, phases of the flight: $($x.verdict), $($x.why) ($(Join-Path $r.FullName 'readout-emptyskip-flight.md'))") } }
  }
  if ($P -eq 'nightgains') {
    $c = @($logs | ForEach-Object { Get-Content -LiteralPath $_.FullName } | Where-Object { $_ -match 'terrain hold beside the skip: ' })
    $a = [string]($c -match ' left: ' | Select-Object -Last 1); $b = [string]($c -match ' repeat: ' | Select-Object -Last 1)
    if ($b -match 'worth_ms least=([\d.-]+) most=([\d.-]+).*line=([\d.]+) (.*)$') { $w = $Matches[1..4]; $notes.Add("TerrainHold beside the skip: worth $($w[0]) to $($w[1]) ms a frame, line $($w[2]): $($w[3])$(if ($a -match 'judged=(\d+)') { ", $($Matches[1]) frames judged" })$(if ($a -match 'loop_ms=([\d.]+)') { ", terrain loop left $($Matches[1]) ms" })") }
    else { $notes.Add("TerrainHold beside the skip: NO DATA$(if ($c.Count) { ", last line: $(([string]$c[-1]).Substring(0, [Math]::Min(180, ([string]$c[-1]).Length)))" } else { ', no line in the log' })") }
    foreach ($r in $Rounds) { foreach ($l in @(Get-Content -LiteralPath (Join-Path $r.FullName 'readout-nightgains.md') -ErrorAction SilentlyContinue | Where-Object { $_ -match '^- \*\*' })) { $notes.Add(($l -replace '^- ', '')) } }
  }
  if ($P -in 'nightgains', 'gpumap') {
    foreach ($r in $Rounds) { foreach ($d in @(Get-ChildItem -Path (Join-Path $r.FullName 'rig\*') -Directory -ErrorAction SilentlyContinue)) {
      $e = Join-Path $d.FullName 'etw-cpu'; $j = $(try { Get-Content -LiteralPath (Join-Path $e 'status.json') -Raw -ErrorAction Stop | ConvertFrom-Json } catch { $null }); $f = Join-Path $e 'trace.etl'
      $notes.Add($(if ($j.ok -and (Test-Path -LiteralPath $f)) { "CPU trace ($P): kept, not read, $($j.seconds) s, $($j.sizeMb) MB, $f; to be read only with tools\etw and the symbol maps, which leave out the functions of protected.json" } else { "CPU trace ($P): NOT CAPTURED, $(if ($j.why) { $j.why } elseif ($j) { 'no trace.etl' } else { 'the tool left no status.json (not started, or the flight ended before it)' })" }))
    } }
  }
  if ($P -eq 'gpumap') { foreach ($r in $Rounds) { foreach ($l in @(Get-Content -LiteralPath (Join-Path $r.FullName 'readout-gpumap.md') -ErrorAction SilentlyContinue | Where-Object { $_ -match '^\*\*Map: ' })) { $notes.Add("F-16C low, frame generation off: $l") } } }
  if ($P -eq 'sixcores') {
    $inv = [Globalization.CultureInfo]::InvariantCulture; $g = $null; $held = $null
    foreach ($r in $Rounds) {
      $g = $(try { @((Get-Content -LiteralPath (Join-Path $r.FullName 'readout-levers.json') -Raw -ErrorAction Stop | ConvertFrom-Json).levers)[0] } catch { $null })
      $held = $(try { (Get-Content -LiteralPath @(Get-ChildItem -Path (Join-Path $r.FullName 'rig\*\run.json') -File)[0].FullName -Raw | ConvertFrom-Json).dcsAffinity } catch { $null })
    }
    $ok = $held -and $held.asked -and $held.atMission -eq $held.asked -and $held.atClose -eq $held.asked
    $notes.Add("six cores: $(if ($ok) { "DCS held to $($held.asked) from start to close" } else { "NOT HELD ($($held | ConvertTo-Json -Compress)): what follows says nothing about six cores" })")
    $f = $g.ft
    $notes.Add($(if (-not $f -or $null -eq $f.dn -or $null -eq $f.up) { "recorders on six cores: NO DATA$(if ($g.why) { ", $($g.why)" })" } else {
      [string]::Format($inv, 'recorders on six cores: {0}; frame interval on minus off {1:+0.00;-0.00} ms ({2:+0.00;-0.00} to {3:+0.00;-0.00}, {4} pairs){5}', $(if ($f.dn -gt 0) { 'they COST fps' } elseif ($f.up -lt 0) { 'they gain fps; no proof for a real six-core processor (large cache, two free cores for the rest)' } else { 'not resolved' }), [double]$f.mean, [double]$f.dn, [double]$f.up, $f.n, $(if (@($g.faults).Count) { "; FAULT: $(@($g.faults)[0])" } else { '' })) }))
    $c = @($logs | ForEach-Object { Get-Content -LiteralPath $_.FullName } | Where-Object { $_ -match 'threads: worker placement' } | Select-Object -First 1)
    $notes.Add("our worker placement there: $(if ($c.Count) { ([string]$c[0]).Substring(0, [Math]::Min(230, ([string]$c[0]).Length)) } else { 'no line in the log' })")
  }
  if ($P -eq 'fgoffset') {
    # the trees' rider behind the blocks: block tag 911 = F1, 912 = F2, the mean over the timed frames
    $c = @($logs | ForEach-Object { Get-Content -LiteralPath $_.FullName } | Where-Object { $_ -match 'vb spread: .*timing=35 ' }); $inv = [Globalization.CultureInfo]::InvariantCulture
    $o = @($Rounds | ForEach-Object { Get-ChildItem -Path (Join-Path $_.FullName 'rig\*\ofxr-bridge-flight-*.log') -File -ErrorAction SilentlyContinue } | ForEach-Object { Select-String -LiteralPath $_.FullName -Pattern 'op=live_settings result=228 .*?\ba=(\d+)' } | Where-Object { [int]$_.Matches[0].Groups[1].Value -band 4 })
    foreach ($b in @(@('911', 'F1'), @('912', 'F2'))) {
      $fr = 0; $sum = 0.0; $seen = 0.0; $pk = 0.0
      foreach ($l in $c) { if ($l -match " block=$($b[0]) .*?gpu frames=(\d+) .*?flat_billboard_ms=([\d.]+) \(([\d.]+) draws/f\)(?: packed=\d+ \(([\d.]+)/f\))?") { $m = $Matches; $g = [int]$m[1]; $fr += $g; $sum += $g * [double]::Parse($m[2], $inv); $seen += $g * [double]::Parse($m[3], $inv); if ($m[4]) { $pk += $g * [double]::Parse($m[4], $inv) } } }
      if ($fr -lt 300 -or -not $seen) { $notes.Add("distant-tree shadows $($b[1]): NO DATA ($fr timed frames)"); continue }
      $v = $sum / $fr; $notes.Add([string]::Format($inv, 'distant-tree shadows {0}: flat_billboard_ms {1:0.000} ({2} timed frames, {3:0.0} draws a frame, {4:0.0} packed){5}; {6}, DLSS 5 on', $b[1], $v, $fr, ($seen / $fr), ($pk / $fr), $(if ($b[1] -eq 'F1') { ", the line is 0.26: $(if ($v -lt 0.26) { 'under it' } else { 'not under it' })" } else { '' }), $(if ($o.Count) { 'frame generation paused' } else { 'frame generation NOT confirmed as paused' })))
    }
  }
  foreach ($l in @($Lines | Where-Object { $_ -match '^(AUTOEXEC|LEVER NOT FLOWN|driver stalls: \d|STARTS WITH|GPU LIMITS)' })) { $notes.Add("${P}: $l") }
  if ($P -like 'levers-*') { foreach ($r in $Rounds) { $j = Join-Path $r.FullName 'readout-levers.json'; if (Test-Path -LiteralPath $j) { foreach ($g in (Get-Content -LiteralPath $j -Raw | ConvertFrom-Json).levers) { $notes.Add("$($g.name): $($g.verdict), $($g.why)") } } } }
}
# The median of skip / as flown over the bench's pairs (cold and warm, 3 each), or $null.
function Get-CcullRatio([string[]]$Lines) {
  $v = @{}
  foreach ($l in $Lines) { if ($l -match '^ccull perf: DCS mix.*?, (as flown 12-16|small-draw skip) (cold|warm) run (\d+): own clock ([\d.]+) ms') { $v["$($Matches[2])$($Matches[3])/$($Matches[1])"] = [double]::Parse($Matches[4], [Globalization.CultureInfo]::InvariantCulture) } }
  $q = @(foreach ($t in 'cold', 'warm') { foreach ($n in 1..3) { $a = $v["$t$n/as flown 12-16"]; $b = $v["$t$n/small-draw skip"]; if ($a -and $null -ne $b) { $b / $a } } }) | Sort-Object
  if (@($q).Count -ne 6) { return $null }; ($q[2] + $q[3]) / 2
}
$script:ccull = 'the bench has not run'; $script:low = ''; $script:heavy = ''; $script:over = ''
function Invoke-Bench($Row) {
  $s = Join-Path $Repo 'native\dcsqvcull\tools\compute_cull_bench\run-observer-perf.ps1'
  foreach ($f in $s, $TestExe) { if (-not (Test-Path -LiteralPath $f)) { $Row.text = "NOT RUN: $f is not there"; $script:ccull = 'the bench could not run'; return } }
  if ($Dry) { $Row.text = 'files there; runs on the GPU only in the night'; $Row.done = $true; return }
  $o = @(& pwsh -NoProfile -NonInteractive -File $s -Exe $TestExe -Log (Join-Path $Live "night-1221-$stamp-bench.log") -WaitSec 60 *>&1 | ForEach-Object { "$_" }); $c = $LASTEXITCODE
  $o | Out-File -LiteralPath $Log -Append -Encoding utf8; $q = $(if ($c) { $null } else { Get-CcullRatio $o })
  if ($null -eq $q) { $Row.text = "NO DATA (exit $c): $($o | Where-Object { $_ } | Select-Object -Last 1)"; $script:ccull = "the bench gave no ratio (exit $c)"; return }
  $Row.flown = 'bench'; $Row.done = $true; $t = $q.ToString('0.000', [Globalization.CultureInfo]::InvariantCulture)
  $Row.text = "median skip / as flown $t (0.75 or less: fly)"; $script:ccull = $(if ($q -le 0.75) { '' } else { "the bench's ratio is $t, above 0.75: parked again" })
}
function Invoke-Part([string]$P, [int]$Try = 1) {
  $q = $Parts[$P]; $r = $rows[$P]
  $file = $(if ($q.file) { Join-Path $Live $q.file } else { '' })
  if ($Stop -and (Get-Date).AddMinutes($q.min) -gt $Stop) { $r.text = "NOT FLOWN: over at $((Get-Date).AddMinutes($q.min).ToString('HH:mm')), after -StopAt $($Stop.ToString('HH:mm'))"; Say "=== $P $($r.text)"; return }
  if ($file -and -not (Test-Path -LiteralPath $file)) { $r.text = "NOT FLOWN: $file is not there"; Say "=== $P $($r.text)"; return }
  if ($P -like 'ccull-*' -and -not $Dry) {
    $no = $(if ($script:ccull) { $script:ccull } elseif ($P -eq 'ccull-heavy' -and $script:low -match '^FAIL') { "the low start said '$($script:low)' and both must pass" } elseif ($P -eq 'ccull-lever' -and ($script:low -notmatch '^PASS' -or $script:heavy -notmatch '^PASS')) { "the observer's starts said '$($script:low)' (low) and '$($script:heavy)' (heavy): both must PASS before the lever flies" } else { '' })
    if ($no) { $r.text = "NOT FLOWN: $no"; Say "=== $P $($r.text)"; return }
  }
  $t0 = Get-Date; Say "=== $P $(if ($Dry) { 'dry' } else { "START, over at about $($t0.AddMinutes($q.min).ToString('HH:mm'))" })$(if ($Try -gt 1) { ', second and last try' })"
  if ($P -eq 'bench') { Invoke-Bench $r; $r.min = [Math]::Round(((Get-Date) - $t0).TotalMinutes, 1); Say "    $($r.text)"; return }
  $aside = $P -like 'ccull-*' -and -not $Dry -and (Test-Path -LiteralPath $Flag)
  $lines = [Collections.Generic.List[string]]::new()
  try {
    if ($aside) { Move-Item -LiteralPath $Flag -Destination $FlagAside -Force; Say '    skip-ccull.flag aside for this flight: the bench gave its word' }
    $a = @('-NoProfile', '-NonInteractive', '-File', $file, '-Trial', $Trial, '-Commit', $Commit) + $q.more + $(if ($ListOnly) { '-PreflightOnly' } elseif ($DryRun) { '-DryRun' })
    & pwsh @a *>&1 | ForEach-Object { $s = "$_"; $lines.Add($s); $s | Out-File -LiteralPath (Join-Path $Live "night-1221-$stamp-$P.log") -Append -Encoding utf8
      if ($s -match '^(VERDICT|FAIL|pre-flight|round:|AUTOEXEC|LEVER NOT|driver stalls|STARTS WITH)|watchdog (ABORT|OK)|EARLY (ABORT|OK)|runner dry run|estimate') { Say "    $s" } }
    $c = $LASTEXITCODE
  } finally { if ($aside -and (Test-Path -LiteralPath $FlagAside)) { Move-Item -LiteralPath $FlagAside -Destination $Flag -Force } }
  $est = @($lines | Where-Object { $_ -match 'estimate: .*about ([\d.,]+) min' }); if ($est.Count -and $est[-1] -match 'about ([\d.,]+) min') { $r.plan = [double]::Parse($Matches[1].Replace(',', '.'), [Globalization.CultureInfo]::InvariantCulture) }
  if ($Dry) { $r.done = -not $c; $r.text = $(if ($c) { "exit ${c}: $(Get-Why @() $lines)" } else { 'dry check clean' }); return }
  $rounds = @(Get-Rounds $t0); $min = [Math]::Round(((Get-Date) - $t0).TotalMinutes, 1); $r.min = $(if ($Try -gt 1) { "$($r.min) + $min" } else { "$min" })
  $j = Get-Receipt $Live $q.item $t0 (Get-Candidate $Trial); $v = [string]$j.verdict; $in = Test-Cockpit $rounds
  $r.flown = $(if ($in) { 'yes' } else { 'no' }); $r.done = $in -and -not $c -and $v -and $v -notmatch '^(NO DATA|NO READ-OUT|INVALID)'
  $r.text = $(if ($in) { "$(if ($v) { $v } else { 'NO VERDICT' })$(if ($c) { " (exit ${c}: $(Get-Why $rounds $lines))" })" } else { "NOT FLOWN: the start did not reach the cockpit$(if ($Try -gt 1) { ' twice' }) (exit ${c}): $(Get-Why $rounds $lines)" }) + $(if ($rounds.Count) { "; round $($rounds[-1].Name)" })
  if ($P -eq 'ccull-low') { $script:low = $v }; if ($P -eq 'ccull-heavy') { $script:heavy = $v }
  if ($in) { try { Add-Extra $P $rounds $lines } catch { $notes.Add("${P}: its extra lines could not be read ($($_.Exception.Message))") } }
  elseif ($P -eq 'ah64hud') { foreach ($l in @($lines -match '^AUTOEXEC')) { $notes.Add("${P}: $l") } }
  Say "    $($r.text)"
  if (Test-Path -LiteralPath $AxRecord) { $x = Restore-Ax $AxRecord; Say "    $($x.text)"; $notes.Add($x.text) }
  $u = Get-Unfinished $rounds; if ($u) { $script:over = "round $u did not put the PC back (no FINISH DONE): validation-08\tools\finish.ps1 -RunRoot $(Join-Path $Runs $u) first"; return }
  $script:over = Get-PcStop "after $P"; if ($script:over) { return }
  # exit 2: refused by its own pre-flight, nothing started and nothing would be different a minute later
  if (-not $in -and $Try -eq 1 -and $c -ne 2) { Say "    $P never reached the cockpit: once more"; Invoke-Part $P 2 }
}

$no = @($(if (-not $TestReady) { $x = Test-Package $Trial $Commit; if ($x) { $x } })) + @(Get-InTheWay)
if (-not $Dry) {
  if ($no.Count) { foreach ($x in $no) { Say "not started: $x"; $notes.Add($x) }; Save 'NOT STARTED'; exit 3 }
  if (-not (Start-KeepAwake)) { Say 'not started: Windows refused to keep the PC awake'; Save 'NOT STARTED: Windows refused to keep the PC awake'; exit 3 }
  $script:since = $(if ($Acknowledge) { Get-Date } else { Get-EventLook $Live })
  $x = Get-PcStop 'since the last look'; if ($x) { Say "not started: $x. Look at them, then -Acknowledge"; Save "NOT STARTED: $x. Look at them, then -Acknowledge"; exit 3 }
} else { foreach ($x in $no) { Say "a start now would be refused: $x"; $notes.Add("a start now would be refused: $x") } }
$total = [Math]::Round(($want | ForEach-Object { $Parts[$_].min } | Measure-Object -Sum).Sum)
Say "=== NIGHT $(if ($ListOnly) { 'LIST ONLY' } elseif ($DryRun) { 'DRY RUN' } else { 'START' }): $($want -join ', '); about $total min"
if ($Dry) {
  foreach ($p in $want) { Invoke-Part $p; Save 'dry' }
  $total = [Math]::Round(($want | ForEach-Object { [double]$rows[$_].plan } | Measure-Object -Sum).Sum); $badN = @($want | Where-Object { -not $rows[$_].done })
  Save "$(if ($ListOnly) { 'list only' } else { 'dry run' }), planned $total min in all"; foreach ($p in $want) { Say ("{0,-12} {1,5} min  {2}" -f $p, $rows[$p].plan, $rows[$p].text) }
  Say "planned in all: $total min ($([int][Math]::Floor($total / 60)) h $($total % 60) min), without second tries. Summary: $Sum"; exit $(if ($badN.Count) { 1 } else { 0 })
}
$AxFile = Join-Path $env:USERPROFILE 'Saved Games\DCS\Config\autoexec.cfg'; $axWas = $(if (-not $TestReady -and (Test-Path -LiteralPath $AxFile)) { Get-AxSha $AxFile } else { '' })
$Lock = Join-Path $Lane 'quiet.lock'; $held = $false; $code = 2; $env:DCSC_HEADSET_FILE = $Head; $env:DCSC_LOCK_OWNER = 'night'
try {
  try { (Get-Process -Id $PID).PriorityClass = 'Normal' } catch { }   # DCS inherits it
  if (-not $TestReady) {   # one lock for the whole night: no agent builds between the flights, and each round flies inside it
    . (Join-Path $Repo 'scripts\quiet-lock.ps1'); Save 'waiting for the lane'
    $held = Enter-QuietLock -What 'flights, the whole night' -Owner 'night' -ExpectedMinutes ([int]$total + 20) -TimeoutSec 1800 -LockPath $Lock
    if (-not $held) { throw 'the lock is already held under the name "night"' }
  }
  foreach ($p in $want) {
    $end = (Get-Date).AddSeconds($WaitClearSec); $said = $false
    while (($w = @(Get-InTheWay)).Count -and (Get-Date) -lt $end) { if (-not $said) { $said = $true; Say "    waits: $($w -join '; ')" }; Start-Sleep ([Math]::Min(10, $WaitClearSec)) }
    if ($w.Count) { $script:over = "the PC is in use: $($w -join '; ')"; break }
    if ($held -and -not (Test-Path -LiteralPath $Lock)) { $script:over = 'the quiet lock is gone'; break }
    Invoke-Part $p; if ($script:over) { break }; Save "running, after $p"
  }
  if ($script:over) { foreach ($p in $want) { if ($rows[$p].text -eq 'NOT FLOWN: not reached') { $rows[$p].text = "NOT FLOWN: the night was stopped before it" } }; $code = 2 }
  else { $code = $(if (@($want | Where-Object { -not $rows[$_].done }).Count) { 1 } else { 0 }) }
} catch { $script:over = "an error: $($_.Exception.Message)"; Say "ERROR $_ at $($_.ScriptStackTrace)"; $code = 2 }
finally {
  $x = Restore-Ax $AxRecord; if ($x.text -notmatch 'nothing to put back') { Say $x.text; $notes.Add($x.text) }
  if ((Test-Path -LiteralPath $FlagAside) -and -not (Test-Path -LiteralPath $Flag)) { Move-Item -LiteralPath $FlagAside -Destination $Flag }
  if ($axWas) { $now = $(if (Test-Path -LiteralPath $AxFile) { Get-AxSha $AxFile } else { 'gone' }); $notes.Add($(if ($now -eq $axWas) { "autoexec.cfg: as at the start (SHA-256 $now)" } else { "ATTENTION: autoexec.cfg is NOT as at the start (SHA-256 $now, was $axWas)" })) }
  $d = [bool](Get-Process $DcsName -ErrorAction SilentlyContinue); $notes.Add($(if ($d) { 'ATTENTION: DCS is still running' } else { 'DCS is closed' }))
  if (Test-Path -LiteralPath $Head) { $o = @(& pwsh -NoProfile -NonInteractive -File (Join-Path $PSScriptRoot 'headset-back.ps1') -File $Head -Dcs $DcsName *>&1 | ForEach-Object { "$_" }); $notes.Add("$(if ($LASTEXITCODE) { 'ATTENTION: ' })$($o[-1])") } else { $notes.Add('the headset: no round changed it') }
  if ($held -and (Test-Path -LiteralPath $Lock)) { if (-not (Exit-QuietLock -Owner 'night' -LockPath $Lock)) { $notes.Add("ATTENTION: $Lock is not ours any more: $(Get-Content -LiteralPath $Lock -TotalCount 2 -ErrorAction SilentlyContinue)") } }
  $env:DCSC_HEADSET_FILE = $null; $env:DCSC_LOCK_OWNER = $null
  Save "$(if ($script:over) { "STOPPED: $($script:over)" } elseif ($code) { 'ended, not every part has a result' } else { 'ended, every part done' })"
}
Say "=== NIGHT OVER, exit $code. Summary: $Sum"
exit $code
