#Requires -Version 7
# night-1221.ps1 (2026-12-21): tonight's session, unattended, from ONE package, most valuable first; modelled on night-1216.ps1 and fly-chain-1216.ps1.
#   First the benches, DCS closed: dynsrv, cube (cockpit cube filter), sps (single-pass stereo), bench (compute cull observer), cullhw (the cull's images on this GPU), w10, flowin (OFXR 0260 / 0261 on captures). Each
#   has a time limit; one that fails or hangs is named and never stops the queue. Then eifflight, nightgains (with the TerrainHold census), ah64hud (GitHub #64), one start per
#   scene of night-1221-levers.json (stereo only behind a sound sps), gpumap (the F-16C glass cockpit: CPU trace and GPU map), fgoffset, ccull-low, ccull-heavy (behind bench's
#   ratio), ccull-lever (behind a PASS of both and cullhw without a difference), sixcores (the recorders with DCS held to six cores), fgpace (OFXR pacing, then stutters, one
#   start), and last fgring (OFXR private_ring_textures; the start at 0 is fgoffset's). fgoffset also carries the blocks of presenter_priority. The whole plan is printed first, with the line at which -StopAt cuts.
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
$Art = Split-Path -Parent $Lane   # <main checkout>\artifacts: where the benches' exes and scenes are
$Stop = Get-StopTime $StopAt; $Pay = Join-Path $Trial 'files\components\dcsqvcull\DcsQvCullPayload.dll'

# --- the parts. min: the pre-flight's own estimate (their playlists); item: the receipt's name
$Parts = [ordered]@{
  dynsrv = @{ file = ''; item = ''; min = 3; limit = 8; more = @() }
  cube = @{ file = ''; item = ''; min = 4; limit = 10; more = @() }
  sps = @{ file = ''; item = ''; min = 12; limit = 15; more = @() }
  cullhw = @{ file = ''; item = ''; min = 3; limit = 10; more = @() }
  w10 = @{ file = ''; item = ''; min = 1; limit = 5; more = @() }
  flowin = @{ file = ''; item = ''; min = 4; limit = 5; more = @() }
  eifflight = @{ file = 'fly-r12-eifflight.ps1'; item = 'eifflight'; min = 31.8; more = @('-Repo', $Repo) }
  nightgains = @{ file = 'fly-r12-nightgains.ps1'; item = 'nightgains'; min = 27; more = @('-Census', 'TerrainHold/WithSkip=1') }
  ah64hud = @{ file = 'fly-r12-ah64hud.ps1'; item = 'ah64hud'; min = 11; more = @() }
  fgoffset = @{ file = 'fly-r12-fgoffset.ps1'; item = 'fgoffset'; min = 21; more = @('-Starts', 'fgn') }
  bench = @{ file = ''; item = ''; min = 7; limit = 12; more = @() }
  'ccull-low' = @{ file = 'fly-r12-ccull.ps1'; item = 'ccull-low'; min = 10; more = @('-Mission', 'low', '-Repo', $Repo) }
  'ccull-heavy' = @{ file = 'fly-r12-ccull.ps1'; item = 'ccull-heavy'; min = 10; more = @('-Mission', 'heavy', '-Repo', $Repo) }
  'ccull-lever' = @{ file = 'fly-r12-ccull.ps1'; item = 'ccull-lever-low'; min = 10; more = @('-Mission', 'low', '-Lever', '-Repo', $Repo) }
  fgpace = @{ file = 'fly-r12-fgpace.ps1'; item = 'fgpace'; min = 61; more = @() }
  fgring = @{ file = 'fly-r12-fgring.ps1'; item = 'fgring'; min = 12; more = @() }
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
# the benches first; then by value: what decides a lever or a bug first; the compute cull, the question about other PCs and the three OFXR questions last
$q = [ordered]@{}; foreach ($p in 'dynsrv', 'cube', 'sps', 'bench', 'cullhw', 'w10', 'flowin', 'eifflight', 'nightgains', 'ah64hud', 'levers-heavy', 'levers-ramp', 'levers-low', 'gpumap', 'fgoffset', 'ccull-low', 'ccull-heavy', 'ccull-lever', 'sixcores', 'fgpace', 'fgring') { if ($Parts.Contains($p)) { $q[$p] = $Parts[$p] } }
$Parts = $q
$want = @($Parts.Keys); if ($Only) { $want = @($Only -split ',' | ForEach-Object Trim | Where-Object { $_ }) }
$bad = @($want | Where-Object { $_ -notin $Parts.Keys }); if ($bad.Count) { Say "not started: no part $($bad -join ', ') (there are $($Parts.Keys -join ', '))"; exit 3 }
if ('fgoffset' -notin $want -and 'fgring' -in $want) { $Parts['fgring'].min = 23 }   # no start of tonight to stand for its 0: both are flown
foreach ($p in $Parts.Keys) { $rows[$p] = @{ flown = 'no'; min = '-'; plan = $Parts[$p].min; text = $(if ($p -in $want) { 'NOT FLOWN: not reached' } else { 'NOT FLOWN: left out by -Only' }); done = $false } }

# The plan: minutes per part and added up; with -StopAt the line behind which a part would end too late (a shorter one below it still flies when it fits).
function Show-Plan([string]$Head) {
  Say "$Head"; Say ('  {0,-13} {1,6} {2,8}  {3}' -f 'part', 'min', 'in all', 'over at'); $t = Get-Date; $all = 0.0; $cut = $false
  foreach ($p in $want) {
    $m = [double]$rows[$p].plan; $fits = -not $Stop -or $t.AddMinutes($m) -le $Stop; $all += $m
    if (-not $fits -and -not $cut) { $cut = $true; Say "  ------------- -StopAt $($Stop.ToString('HH:mm')) cuts here" }
    if ($fits) { $t = $t.AddMinutes($m) }
    Say ('  {0,-13} {1,6:0.0} {2,8:0}  {3}' -f $p, $m, $all, $(if (-not $fits) { "cut$(if ($p -eq 'fgpace') { ' (pacing alone, 28 min, if that fits)' })" } elseif ($cut) { "$($t.ToString('HH:mm')), still fits" } else { $t.ToString('HH:mm') }))
  }
  Say "  $([Math]::Round($all)) min in all ($([int][Math]::Floor($all / 60)) h $([int]($all % 60)) min), without second tries$(if (-not $Stop) { '; no -StopAt: nothing is cut' })"
}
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
  if ($P -like 'levers-*') {   # the stereo prototype is judged by DCS's GPU time (line set before the flight), and only when it merged what it was to merge
    $inv = [Globalization.CultureInfo]::InvariantCulture; $g = $null
    foreach ($r in $Rounds) { $x = $(try { @((Get-Content -LiteralPath (Join-Path $r.FullName 'readout-levers.json') -Raw -ErrorAction Stop | ConvertFrom-Json).levers | Where-Object name -eq 'stereo')[0] } catch { $null }); if ($x) { $g = $x.gpu } }
    if ($g) {
      $fr = 0.0; $me = 0.0; $dead = 0
      foreach ($l in @($logs | ForEach-Object { Get-Content -LiteralPath $_.FullName })) { if ($l -match 'stereo terrain: TIMING ONLY.* frames=(\d+) merged=(\d+) .*dead=(\d+)') { $fr += [double]$Matches[1]; $me += [double]$Matches[2]; $dead = [Math]::Max($dead, [int]$Matches[3]) } }
      $w = $(if (-not $fr -or $me -lt 0.95 * $fr -or $dead) { "DOES NOT COUNT, merged in $me of $fr frames, dead=$dead" } elseif ($null -eq $g.mean -or $null -eq $g.up) { 'NO DATA' } elseif ($g.mean -le -0.25 -and $g.up -lt -0.10) { 'GO' } elseif ($g.mean -ge -0.10) { 'NO-GO' } else { 'OPEN' })
      $notes.Add([string]::Format($inv, 'stereo (timing only, DCS GPU rough, on minus off): {0}; {1:+0.00;-0.00} ms ({2:+0.00;-0.00} to {3:+0.00;-0.00}); GO at -0.25 or less with the upper end below -0.10, NO-GO at -0.10 or more', $w, $g.mean, $g.dn, $g.up))
    }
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
    foreach ($r in $Rounds) { $o = @(& py -3 -I (Join-Path $Live 'readout_fgprio.py') --run $r.FullName 2>&1 | ForEach-Object { "$_" }); $notes.Add("presenter_priority 2 against 0: $([string]($o -match '^VERDICT fgprio' | Select-Object -Last 1) -replace '^VERDICT fgprio: ', ''), $(if ($o.Count -gt 1) { $o[-2] } else { "$o" })") }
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
$script:ccull = 'the bench has not run'; $script:stereo = 'sps_bench has not run'; $script:hw = 'the image test on this GPU has not run'; $script:low = ''; $script:heavy = ''; $script:over = ''; $flownRound = @{}
# One program with a time limit; behind it its own processes (this child and what it started) are ended. Returns its lines, exit code, late.
function Invoke-Tool([string]$Name, [string]$Exe, [string[]]$A, [double]$Limit, [hashtable]$Env = @{}) {
  $f = Join-Path $Live "night-1221-$stamp-$Name"; $was = @{}; $late = $false; $c = -1
  foreach ($k in $Env.Keys) { $was[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $Env[$k]) }
  try {
    $p = Start-Process -FilePath $Exe -ArgumentList @($A | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -WorkingDirectory $Live -NoNewWindow -PassThru -RedirectStandardOutput "$f.out" -RedirectStandardError "$f.err"; $null = $p.Handle
    if (-not $p.WaitForExit([int]($Limit * 60000))) { $late = $true; & taskkill /PID $p.Id /T /F *> $null; [void]$p.WaitForExit(10000) } else { $c = $p.ExitCode }
  } finally { foreach ($k in $Env.Keys) { [Environment]::SetEnvironmentVariable($k, $was[$k]) } }
  $o = @(foreach ($x in 'out', 'err') { Get-Content -LiteralPath "$f.$x" -ErrorAction SilentlyContinue }); [IO.File]::AppendAllLines("$f.log", [string[]]$o); Remove-Item -LiteralPath "$f.out", "$f.err" -Force -ErrorAction SilentlyContinue
  @{ lines = $o; code = $c; late = $late; log = "$f.log"; bad = $(if ($late) { "ENDED after its limit of $([Math]::Round($Limit, 1)) min" } elseif ($c) { "exit ${c}: $($o | Where-Object { $_ } | Select-Object -Last 1)" } else { '' }) }
}
# sps_bench's tables -> does any arm that decides come within two thirds of its line in both low scenes (README.md)? Only then do the ramp scenes decide anything.
function Test-SpsRamp([string[]]$Lines) {
  $line = @{ 'lr/X' = 0.30; 'lr/X0' = 0.30; 'lr/CX' = 0.15; 'lr/CX0' = 0.15; 'pf/X' = 0.15; 'pf/Xp' = 0.15 }; $got = @{}; $at = ''
  foreach ($l in $Lines) {
    if ($l -match '^== (\w+), pair (\w+)') { $at = "$($Matches[2])/"; continue }
    if ($at -and $l -match '^(\w+)\s+[\d.]+\s+[\d.]+\s+([+-][\d.]+) \[') { $k = $at + $Matches[1]; if ($line[$k]) { $got[$k] = @($got[$k]) + @([double]::Parse($Matches[2], [Globalization.CultureInfo]::InvariantCulture)) | Where-Object { $null -ne $_ } } }
  }
  if (@($got.Keys | Where-Object { $_ -like 'lr/X' -or $_ -like 'pf/X' }).Count -lt 2) { return $true }   # a table is missing: nothing is left out on a guess
  [bool]@($got.Keys | Where-Object { @($got[$_]).Count -lt 2 -or ($got[$_] | Measure-Object -Minimum).Minimum -ge 2 * $line[$_] / 3 }).Count
}
# OFXR 0260 (NVIDIA) and 0261 (FidelityFX) on real frames of flights that are over: turns and a still head, OH-58D by night, three aircraft by day.
$FlowExe = Join-Path $Repo 'artifacts\native\ofxr-djules75\xrfg_flow_input_tests.exe'; $FlowRuns = Join-Path $Art 'motion-study\fg-diag\runs'
$FlowCap = [ordered]@{
  night = @(foreach ($x in 'cap01_oh58_still', 'cap02_oh58_yaw1', 'cap03_oh58_yaw2') { Join-Path $FlowRuns "20261220-1937\rig\latehelm_oh58best_1220-1938_off\tap\$x" })
  day = @(foreach ($x in '20261220-1859\rig\latehelm_stereo_1220-1900_off\tap\cap01_st_yaw1', '20261220-1859\rig\latehelm_stereo_1220-1900_off\tap\cap02_st_yaw2', '20261220-1546\rig\latehelm_oh58best_1220-1548_off\tap\cap01_oh58_yaw1', '20261220-1546\rig\latehelm_a10best_1220-1548_off\tap\cap00_a10_still') { Join-Path $FlowRuns $x })
}
# The score's mean lines -> @{ '<key>' = @{ image = @(mean, n); edge = @(mean, n) } }
function Read-FlowScore([string[]]$Lines) {
  $o = @{}; $inv = [Globalization.CultureInfo]::InvariantCulture
  foreach ($l in $Lines) { if ($l -match '^1/1\s+key (\d+)\s+mean of') { $k = $Matches[1]; $o[$k] = @{}; foreach ($m in [regex]::Matches($l, '(image|edge)\s+([\d.]+) \(better in \d+/(\d+)\)')) { $o[$k][$m.Groups[1].Value] = @([double]::Parse($m.Groups[2].Value, $inv), [int]$m.Groups[3].Value) } } }
  $o
}
# The line of MEASUREMENTS.md: 0260 (key 64) edge falls, 0261 (key 128) image at night falls; and the image by day does not rise.
function Get-FlowVerdict([string]$Key, $Night, $Day) {
  $inv = [Globalization.CultureInfo]::InvariantCulture; $e = { param($S, $K) $n = 0; $t = 0.0; foreach ($x in $S) { if ($x[$K].edge) { $t += $x[$K].edge[0] * $x[$K].edge[1]; $n += $x[$K].edge[1] } }; $(if ($n) { $t / $n } else { $null }) }
  if (-not ($Night['0'].image -and $Night[$Key].image -and $Day['0'].image -and $Day[$Key].image)) { return 'NO DATA (a score is missing)' }
  $ni = $Night[$Key].image[0] - $Night['0'].image[0]; $da = $Day[$Key].image[0] - $Day['0'].image[0]; $e0 = & $e @($Night, $Day) '0'; $e1 = & $e @($Night, $Day) $Key
  if ($Key -eq '64' -and ($null -eq $e0 -or $null -eq $e1)) { return 'NO DATA (no edge)' }
  $w = $(if ($Key -eq '64') { $e1 - $e0 } else { $ni })
  [string]::Format($inv, '{0}: image night {1:+0.000;-0.000;0.000}, day {2:+0.000;-0.000;0.000}, edge {3:+0.000;-0.000;0.000} (8-bit codes, on minus off)', $(if ($w -lt 0 -and $da -le 0) { 'GO' } else { 'NO-GO' }), $ni, $da, ($e1 - $e0))
}
function Invoke-Bench([string]$P, $Row) {
  $inv = [Globalization.CultureInfo]::InvariantCulture; $limit = $Parts[$P].limit; $pw = (Get-Process -Id $PID).Path; $head = @('-NoProfile', '-NonInteractive', '-File')
  $s = Join-Path $Repo @{ dynsrv = 'tools\bench\dynsrv\run.ps1'; cube = 'native\dcsqvcull\tools\cockpit_cube_bench\run.ps1'; sps = 'native\dcsqvcull\tools\sps_bench\run.ps1'; bench = 'native\dcsqvcull\tools\compute_cull_bench\run-observer-perf.ps1'; cullhw = ''; w10 = ''; flowin = 'tools\bench\fg_flow_input.py' }[$P]
  $need = @(switch ($P) { 'cube' { Join-Path $Art 'cockpit-cube-bench\cockpit_cube_bench.exe' } 'sps' { foreach ($x in 'sps_bench.exe', 'low_f2.sps', 'low_f1.sps', 'ramp_f2.sps', 'ramp_f1.sps') { Join-Path $Art "sps-bench\$x" } } { $_ -in 'bench', 'cullhw', 'w10' } { $TestExe } 'flowin' { $FlowExe; foreach ($x in $FlowCap.Values) { $x } } })
  $no = @(@($(if ($P -notin 'cullhw', 'w10') { $s })) + $need | Where-Object { $_ -and -not (Test-Path -LiteralPath $_) })
  if ($P -eq 'cube' -and -not $DcsDir) { $no += 'the DCS folder (draft.json names none)' }
  if ($no.Count) { $Row.text = "NOT RUN: $($no -join ', ') is not there"; if ($P -eq 'bench') { $script:ccull = 'the bench could not run' }; if ($P -eq 'sps') { $script:stereo = 'sps_bench could not run' }; if ($P -eq 'cullhw') { $script:hw = 'the image test on this GPU could not run' }; return }
  if ($Dry) { $Row.text = 'files there; runs on the GPU only in the night'; $Row.done = $true; return }
  $Row.flown = 'bench'
  switch ($P) {
    'dynsrv' {
      $r = Invoke-Tool $P $pw ($head + $s) $limit; $u = ''; $n = @{}
      foreach ($l in $r.lines) { if ($l -match '^used ([\d.]+) MB') { $u = $Matches[1] } elseif ($l -match 'RESULT copied - dynamic ([+-][\d.]+) us, floor - dynamic ([+-][\d.]+) us') { $n[$u] = @([double]::Parse($Matches[1], $inv), [double]::Parse($Matches[2], $inv)) } }
      $k = @($n.Keys | Where-Object { [Math]::Abs([double]::Parse($_, $inv) - 4) -lt 0.6 })[0]
      if ($r.bad -or -not $k) { $Row.text = "NO DATA ($(if ($r.bad) { $r.bad } else { 'no line for 4 MB' }))" }
      else { $Row.done = $true; $Row.text = [string]::Format($inv, 'at 4 MB: copied - dynamic {0:+0.0;-0.0} us, floor {1:+0.0;-0.0} us (line -100): {2}', $n[$k][0], $n[$k][1], $(if ($n[$k][0] -le -100) { 'BUILD the lever' } elseif ($n[$k][1] -gt -100) { 'CLOSED, not even the floor reaches it' } else { 'not reached by the copy, the floor would' })) }
    }
    'cube' {   # -Seconds 120, not 420: the verdict is the median of tens of thousands of interleaved triples, the byte check in front of it is a count of its own
      $r = Invoke-Tool $P $pw ($head + @($s, '-Gpu', '-Seconds', '120', '-WaitSec', '60', '-Dcs', $DcsDir, '-Out', (Join-Path $Art 'cockpit-cube-bench'))) $limit; $x = @($r.lines | Where-Object { $_ -match '^RESULT' })
      if ($r.late -or $r.code -notin 0, 1, 3 -or -not $x.Count) { $Row.text = "NO DATA ($(if ($r.bad) { $r.bad } else { 'no RESULT' }))" } else { $Row.done = $true; $Row.text = $x -join '; ' }
    }
    'sps' {
      $t = Get-Date; $a = $head + @($s, '-Dir', (Join-Path $Art 'sps-bench'), '-WaitSec', '60', '-Scenes')
      $r = Invoke-Tool $P $pw ($a + 'low_f2,low_f1') $limit; if (-not $r.bad -and -not @($r.lines -match '^X\s+[\d.]').Count) { $r.bad = 'no table'; $r.code = -1 }; $ramp = 'the ramp scenes left out: no arm comes near its line in both low scenes, so they decide nothing'
      if (-not $r.bad -and (Test-SpsRamp $r.lines)) { $r2 = Invoke-Tool "$P-ramp" $pw ($a + 'ramp_f2,ramp_f1') ([Math]::Max(1, $limit - ((Get-Date) - $t).TotalMinutes)); $ramp = $(if ($r2.bad) { "the ramp scenes: $($r2.bad)" } else { 'the ramp scenes too' }); if ($r2.bad) { $r.bad = "ramp: $($r2.bad)"; $r.code = $r2.code; $r.late = $r2.late } }
      # 10: an arm's picture differs, 9: too many disjoint clocks: no crash; anything else (a refusal, a lost device, a crash, the limit) is no word for the lever
      $script:stereo = $(if ($r.late -or $r.code -notin 0, 9, 10) { "sps_bench did not end soundly ($($r.bad))" } else { '' }); $Row.done = -not $r.bad
      $Row.text = "$(if ($r.bad) { "NOT SOUND: $($r.bad)" } else { "ran, no crash, no lost device; read against its README.md" }); $ramp; tables in $($r.log); the lever stereo $(if ($script:stereo) { 'does not fly' } else { 'may fly' })"
    }
    'bench' {
      $r = Invoke-Tool $P $pw ($head + @($s, '-Exe', $TestExe, '-Log', (Join-Path $Live "night-1221-$stamp-bench-exe.log"), '-WaitSec', '60')) $limit; $q = $(if ($r.bad) { $null } else { Get-CcullRatio $r.lines })
      if ($null -eq $q) { $Row.text = "NO DATA ($(if ($r.bad) { $r.bad } else { 'no ratio' }))"; $script:ccull = "the bench gave no ratio ($($r.bad))"; return }
      $Row.done = $true; $t = $q.ToString('0.000', $inv)
      $Row.text = "median skip / as flown $t (0.75 or less: fly)"; $script:ccull = $(if ($q -le 0.75) { '' } else { "the bench's ratio is $t, above 0.75: parked again" })
    }
    'cullhw' {
      $r = Invoke-Tool $P $TestExe @() $limit @{ QV_CCULL_ONLY = '1'; QV_CCULL_HW = '1'; QV_CCULL_CAMS = '200'; QV_CCULL_PERF = $null }
      $d = @($r.lines | Where-Object { $_ -match ' differ' } | ForEach-Object { ([string]$_).Trim() }); $f = @($r.lines | Where-Object { $_ -match '^FAIL ' })
      $sound = -not $r.bad -and -not $f.Count -and @($r.lines | Where-Object { $_ -match '^0 failure\(s\)' }).Count
      $script:hw = $(if ($sound) { '' } else { "the cull's image test on this GPU failed ($(if ($f.Count) { $f[0] } elseif ($r.bad) { $r.bad } else { 'no summary line' }))" })
      $Row.done = [bool]$sound; $Row.text = "$(if ($sound) { 'PASS, the same bits on this GPU' } else { "FAIL: $($script:hw); ccull-lever does not fly" })$(if ($d.Count) { ": $(@($d | Select-Object -First 3) -join '; ')" })"
    }
    'flowin' {
      $end = (Get-Date).AddMinutes($limit); $w = Join-Path $Live "night-1221-$stamp-flowin"; $py = (Get-Command py).Source; $say = @(); $Row.done = $true
      try {
        foreach ($b in @(@('0260', 'nvidia', '64'), @('0261', 'fidelityfx-gpu', '128'))) {
          $sc = @{}; $bad = ''
          foreach ($t in $FlowCap.Keys) {
            $d = Join-Path $w "$($b[0])-$t"
            foreach ($step in @(@($py, (@('-3', '-I', $s, 'prepare', $d, '--backend', $b[1], '--keys', "0,$($b[2])") + $FlowCap[$t])), @($FlowExe, @((Join-Path $d 'list.txt'))), @($py, @('-3', '-I', $s, 'score', $d)))) {
              $m = ($end - (Get-Date)).TotalMinutes; if ($m -le 0.05) { $bad = "the limit of $limit min was reached"; break }
              $r = Invoke-Tool "flowin-$($b[0])-$t" $step[0] $step[1] $m; if ($r.bad) { $bad = "$t`: $($r.bad)"; break }
            }
            if ($bad) { break }; $sc[$t] = Read-FlowScore $r.lines
            Remove-Item -Path (Join-Path $d '*.rgba') -Force -ErrorAction SilentlyContinue
          }
          $v = $(if ($bad) { "NO DATA ($bad)" } else { Get-FlowVerdict $b[2] $sc.night $sc.day }); if ($v -match '^NO DATA') { $Row.done = $false }; $say += "$($b[0]) $($b[1]) $v"
        }
      } finally { Remove-Item -Path (Join-Path $w '*\*.rgba') -Force -ErrorAction SilentlyContinue }
      $Row.text = $say -join '; '
    }
    'w10' {
      $r = Invoke-Tool $P $TestExe @() $limit @{ QV_DLSS_VALIDATE_HW = '1'; QV_DLSS_VALIDATE_ONLY = '1' }
      $x = @($r.lines | Where-Object { $_ -match 'OM target unbound in \d+ of \d+' }); $w = @($r.lines | Where-Object { $_ -match 'dlss rig: hardware device' }); $f = @($r.lines | Where-Object { $_ -match '^FAIL ' })
      $Row.done = $x.Count -and $w.Count
      $Row.text = $(if (-not $x.Count) { "NO DATA ($(if ($r.bad) { $r.bad } else { 'no line' }))" } else { "$([regex]::Match($x[0], 'OM target unbound in \d+ of \d+').Value)$(if ($w.Count) { ' on the real GPU' } else { ', but NOT on the real GPU' }); $(if ($f.Count) { "$($f.Count) checks failed, first: $($f[0])" } else { 'no check failed' })" })
    }
  }
}
function Invoke-Part([string]$P, [int]$Try = 1) {
  $q = $Parts[$P]; $r = $rows[$P]
  # -StopAt before the end of fgpace: its first question alone, when that fits
  if ($P -eq 'fgpace' -and $Stop -and (Get-Date).AddMinutes($q.min) -gt $Stop -and (Get-Date).AddMinutes(28) -le $Stop) { $q = @{ file = $q.file; item = $q.item; min = 28; more = @('-Part', 'pacing') }; $notes.Add('fgpace: pacing alone; stutter NOT FLOWN, it would end after -StopAt'); Say $notes[-1] }
  if ($P -eq 'fgring') {   # tonight's fgoffset stands for its start at 0 when it held 2x and the registry wrote
    $z = $flownRound['fgoffset']; $use = $Dry -and 'fgoffset' -in $want
    if ($z) { $o = @(& py -3 -I (Join-Path $Live 'readout_fgring.py') --usable --run $z 2>&1 | ForEach-Object { "$_" }); $use = -not $LASTEXITCODE; if (-not $use) { $notes.Add("fgring: the fgoffset start cannot stand for its 0 ($($o | Select-Object -Last 1)): both are flown") } }
    $q = @{ file = $q.file; item = $q.item; min = $(if ($use) { 12 } else { 23 }); more = $(if ($use) { @('-First', $(if ($z) { $z } else { '(tonight)' })) } else { @() }) }
  }
  if ($P -like 'levers-*' -and $script:stereo -and -not $Dry) {   # the single-pass prototype only behind a sound bench: a list without it
    $j = Get-Content -LiteralPath $List -Raw | ConvertFrom-Json; $has = { param($e) @(@($e.on.PSObject.Properties.Name) -like 'D3D/StereoTerrain*').Count }; $out = @($j.levers | Where-Object { $_.scene -eq $P.Substring(7) -and (& $has $_) })
    if ($out.Count) {
      $notes.Add("LEVER NOT FLOWN $($out.name -join ', '): $($script:stereo)"); Say "    $($notes[-1])"; $f = Join-Path $Live "night-1221-$stamp-$P-list.json"
      $j.levers = @($j.levers | Where-Object { -not (& $has $_) }); [IO.File]::WriteAllText($f, ($j | ConvertTo-Json -Depth 8), [Text.UTF8Encoding]::new($false))
      $x = @(Read-Levers $f $Pay | Where-Object { -not $_.why -and $_.scene -eq $P.Substring(7) }); if (-not $x.Count) { $r.text = "NOT FLOWN: no lever left for this scene ($($script:stereo))"; Say "=== $P $($r.text)"; return }
      $q = @{ file = $q.file; item = $q.item; min = [Math]::Round((($x | ForEach-Object { 8 + $_.cycles * (80 + $_.warmSec) } | Measure-Object -Sum).Sum + 380) / 60, 1); more = @('-Scene', $P.Substring(7), '-List', $f) }
    }
  }
  $file = $(if ($q.file) { Join-Path $Live $q.file } else { '' })
  if ($Stop -and (Get-Date).AddMinutes($q.min) -gt $Stop) { $r.text = "NOT FLOWN: over at $((Get-Date).AddMinutes($q.min).ToString('HH:mm')), after -StopAt $($Stop.ToString('HH:mm'))"; Say "=== $P $($r.text)"; return }
  if ($file -and -not (Test-Path -LiteralPath $file)) { $r.text = "NOT FLOWN: $file is not there"; Say "=== $P $($r.text)"; return }
  if ($P -like 'ccull-*' -and -not $Dry) {
    $no = $(if ($script:ccull) { $script:ccull } elseif ($P -eq 'ccull-heavy' -and $script:low -match '^FAIL') { "the low start said '$($script:low)' and both must pass" } elseif ($P -eq 'ccull-lever' -and ($script:low -notmatch '^PASS' -or $script:heavy -notmatch '^PASS')) { "the observer's starts said '$($script:low)' (low) and '$($script:heavy)' (heavy): both must PASS before the lever flies" } elseif ($P -eq 'ccull-lever' -and $script:hw) { $script:hw } else { '' })
    if ($no) { $r.text = "NOT FLOWN: $no"; Say "=== $P $($r.text)"; return }
  }
  $t0 = Get-Date; Say "=== $P $(if ($Dry) { 'dry' } else { "START, over at about $($t0.AddMinutes($q.min).ToString('HH:mm'))" })$(if ($Try -gt 1) { ', second and last try' })"
  if ($q.limit) {
    try { Invoke-Bench $P $r } catch { $r.text = "NOT SOUND: $($_.Exception.Message)" }
    if (-not $Dry) {
      $r.min = [Math]::Round(((Get-Date) - $t0).TotalMinutes, 1); $x = Get-PcStop "after the bench $P"
      if ($x -match 'driver event') {   # named, and the queue goes on: a bench never stops it (a blue screen would have ended this script)
        $notes.Add("${P}: $x"); $r.text += "; ATTENTION: $x"; $r.done = $false; $script:since = Get-Date; Set-EventLook $Live $script:since
        if ($P -eq 'sps') { $script:stereo = "sps_bench: $x"; $r.text = $r.text -replace 'the lever stereo may fly', 'the lever stereo does not fly' }; if ($P -eq 'cullhw') { $script:hw = "the image test: $x" }
      } elseif ($x) { $script:over = $x }
    }
    Say "    $($r.text)"; return
  }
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
  $rounds = @(Get-Rounds $t0); if ($rounds.Count) { $flownRound[$P] = $rounds[-1].FullName }; $min = [Math]::Round(((Get-Date) - $t0).TotalMinutes, 1); $r.min = $(if ($Try -gt 1) { "$($r.min) + $min" } else { "$min" })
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
$DcsDir = ''; try { $x = [string](Get-Content -LiteralPath (Join-Path $env:LOCALAPPDATA 'DcsControl\draft.json') -Raw | ConvertFrom-Json).dcs; if ($x) { $DcsDir = Split-Path (Split-Path $x) } } catch { }
$total = [Math]::Round(($want | ForEach-Object { $Parts[$_].min } | Measure-Object -Sum).Sum)
Say "=== NIGHT $(if ($ListOnly) { 'LIST ONLY' } elseif ($DryRun) { 'DRY RUN' } else { 'START' }): $($want -join ', '); about $total min"
Show-Plan 'the plan (minutes estimated):'
if ($Dry) {
  foreach ($p in $want) { Invoke-Part $p; Save 'dry' }
  $total = [Math]::Round(($want | ForEach-Object { [double]$rows[$_].plan } | Measure-Object -Sum).Sum); $badN = @($want | Where-Object { -not $rows[$_].done })
  Save "$(if ($ListOnly) { 'list only' } else { 'dry run' }), planned $total min in all"; foreach ($p in $want) { Say ("{0,-12} {1,5} min  {2}" -f $p, $rows[$p].plan, $rows[$p].text) }
  Show-Plan 'the plan (minutes from the pre-flights):'; Say "planned in all: $total min. Summary: $Sum"; exit $(if ($badN.Count) { 1 } else { 0 })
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
