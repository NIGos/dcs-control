#Requires -Version 7
# fly-night-1215.ps1 (2026-12-15): one unattended night of flights. Order:
#   slot    the timing commands in -Timings as one block (they take the lane themselves; each with its limit; a failure stops nothing)
#   res     smoke-ramp (every observer of this package), owncockpit, rampfg, scope, fgcpu, ccull-heavy, ccull-low (after a PASS of heavy), then, if their question is
#           open by then, fgoffset-nodlss and tcull-low. TEST-METHOD.md 4, 2026-12-16
#   rel     rcsmoke, verify, defprofile, stock, soak: the gates of fly-r12k-queue.ps1 (smoke PASS and check_treeswait, then verify PASS).
#           -Release last (default), first (before the research), after:<part>, none
#   only with -With: smoke-census, towncensus, tprefetch, plean, fgoffset, thold
#   second pass, one time only: a part that the A/A, a window in front of DCS or user input spoiled; then a part whose gate is open only now
# A start that fails its first three minutes or loses the view is flown once more at once, then the next question comes.
# Headset: it stays awake between the rounds (DCSC_HEADSET_FILE, go-fgdiag.ps1); headset-back.ps1 puts it back at the end and after a part that failed.
# Recovery: night-state.json says what is done and what flies, written through to the disk. -Resume goes on with it after a restart (night-recover.ps1 calls it):
# the same end as before, the parts not done, the one that was cut last.
# Research parts fly through fly-res1-queue.ps1, smoke and verify through fly-r12f-queue.ps1, the others by their own scripts.
# User input: no start with input in the last 10 minutes; before every part the same, and 20 minutes after input since the start; input during a flight ends it at once (stop-round.ps1),
# the part is INVALID, and it gets its one second try. Input while only a read-out runs spoils nothing. All these waits together: at most 3 h, then the night ends.
# Time: the end is -Until, or without it (and in any case) 12 h after the start. A part starts only if its estimate fits before the end less 10 minutes; what still flies then is stopped; left out parts are named.
# Before every part: DCS and DCS Control closed, the package is the commit and every file the one of its manifest, the pilot's settings and module
# equal to those at the start of the night and without a test path or research key. After it: the payload that flew is the package's.
# Stops for good: a new driver event, blue screen or unreadable event log; a round that could not put the PC back; pilot-busy.flag (stop-round.ps1).
# Quiet: quiet.lock is held from the first flight to the end, so no build runs in between; the rig flies inside it (go-fgdiag.ps1 of 2026-12-15).
# One summary, written again after every part: live\night-1215-<start>.md. Exit 0 all parts done, 1 some not, 2 stopped, 3 not started.
#   pwsh -NoProfile -File fly-night-1215.ps1 -Res <dir> -ResCommit <sha> -R12k <dir> -R12kCommit <sha>
#     [-Timings <file>] [-Until HH:mm] [-Skip <part,part>] [-With <part,part>] [-Release last|first|none|after:<part>] [-Resume] [-ListOnly] [-Acknowledge]
# At its start stop-round.ps1 -Open cleans up what a crash or a restart left. Then, within about a minute, it says that it flies or why not;
# who counts as busy: Get-OurWork and Get-Games in night-lib.ps1. -Acknowledge: somebody has looked at the driver events and blue screens so far.
# -Timings (default live\night-timings.txt), a line each:  <limit in minutes> | <name> | <PowerShell command>     # starts a comment
# -ListOnly: every pre-flight and the plan with its time; nothing flown, no lock; exit 0 with FAIL 0 in all. The real start does the same first.
param([Parameter(Mandatory)][string]$Res, [Parameter(Mandatory)][string]$ResCommit,
  [Parameter(Mandatory)][string]$R12k, [Parameter(Mandatory)][string]$R12kCommit, [string]$Timings = '', [string]$Until = '', [string]$Skip = '', [switch]$ListOnly, [switch]$Acknowledge,
  [string]$Release = 'last', [string]$With = '', [switch]$Resume,
  [string]$TestRoot = '', [double]$TestMinute = 60, [double]$TestUntilSec = 0)   # the last three: test-night-1215.ps1 only
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot; $Art = 'E:\Storage\Code Projects\DCSControl\artifacts'; $Minute = $TestMinute   # seconds in a minute
. (Join-Path $Live 'candidate.ps1'); . (Join-Path $Live 'night-lib.ps1')
if (-not $env:DCSC_QUIET_WAIT_SEC) { $env:DCSC_QUIET_WAIT_SEC = '5400' }
$LockPs1 = @($env:DCSC_QUIET_LOCK_SCRIPT, 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-research\scripts\quiet-lock.ps1', 'E:\Storage\Code Projects\DCSControl\scripts\quiet-lock.ps1') | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -First 1
$Lane = $(if ($TestRoot) { Join-Path $TestRoot 'lane' } else { Join-Path $Art '.lane' }); $Lock = Join-Path $Lane 'quiet.lock'; $Flag = Join-Path $Lane 'pilot-busy.flag'
$Runs = $(if ($TestRoot) { Join-Path $TestRoot 'go\runs' } else { Join-Path $Art 'motion-study\fg-diag\runs' })
$AppData = $(if ($TestRoot) { Join-Path $TestRoot 'appdata' } else { Join-Path $env:LOCALAPPDATA 'DcsControl' }); $Module = $(if ($TestRoot) { Join-Path $TestRoot 'module' } else { Join-Path $env:USERPROFILE 'Saved Games\DCS\Scripts\DcsQvCull' })
$DcsNames = @(if ($TestRoot) { 'NightTestDcs' } else { 'DCS', 'DcsControl' })
$TestEvents = $(if ($TestRoot) { Join-Path $TestRoot 'events.txt' } else { '' }); $TestInput = $(if ($TestRoot) { Join-Path $TestRoot 'input.txt' } else { '' })
$Py = Join-Path $env:LOCALAPPDATA 'Programs\Python\Python312\python.exe'
if (-not $Timings) { $Timings = Join-Path $Live 'night-timings.txt' }
function New-Part([string]$Name, [string]$Kind, [string]$Item, [double]$Extra) {   # $Extra: backup, headset, restore and read-out, beside the estimate of the playlist
  $c = @{ res = @($Res, $ResCommit); r12k = @($R12k, $R12kCommit) }[$Kind]
  [pscustomobject]@{ name = $Name; kind = $Kind; item = $Item; extra = $Extra; trial = $c[0]; commit = $c[1]; need = 0.0 }
}
$Research = @((New-Part 'smoke-ramp' 'res' 'keysmoke' 6), (New-Part 'owncockpit' 'res' 'owncockpit' 15), (New-Part 'rampfg' 'res' 'fgoffset' 6), (New-Part 'scope' 'res' 'scope' 6),
  (New-Part 'fgcpu' 'res' 'fgcpu' 16), (New-Part 'ccull-heavy' 'res' 'ccull-heavy' 6), (New-Part 'ccull-low' 'res' 'ccull-low' 6), (New-Part 'fgoffset-nodlss' 'res' 'fgoffset' 6), (New-Part 'tcull-low' 'res' 'tcull-low' 6))
$More = @((New-Part 'smoke-census' 'res' 'keysmoke' 6), (New-Part 'towncensus' 'res' 'towncensus' 8), (New-Part 'tprefetch' 'res' 'tprefetch' 6), (New-Part 'plean' 'res' 'plean' 6), (New-Part 'thold' 'res' 'thold' 6), (New-Part 'fgoffset' 'res' 'fgoffset' 6))
$Rel = @((New-Part 'rcsmoke' 'r12k' 'rcsmoke' 6), (New-Part 'verify' 'r12k' 'verifyr12' 8), (New-Part 'defprofile' 'r12k' 'defprofile' 6), (New-Part 'stock' 'r12k' 'stockall' 6), (New-Part 'soak' 'r12k' 'soak' 6))
$Needs = @{ towncensus = 'smoke-census'; scope = 'smoke-ramp'; 'ccull-heavy' = 'smoke-ramp'; 'ccull-low' = 'ccull-heavy'; 'fgoffset-nodlss' = 'rampfg'; 'tcull-low' = 'rampfg'; verify = 'rcsmoke'; defprofile = 'verify'; stock = 'verify'; soak = 'verify' }
$IfAsked = 'ccull-low', 'fgoffset-nodlss', 'tcull-low'   # another part's answer decides whether their question exists: not flown for that reason is not "not done"
$State = $(if ($TestRoot) { Join-Path $TestRoot 'night-state.json' } else { Join-Path $Live 'night-state.json' }); $old = $null
if ($Resume) { $old = $(try { Get-Content -LiteralPath $State -Raw | ConvertFrom-Json } catch { }); if (-not $old -or $old.over) { Write-Host '-Resume: no open night'; exit 3 }; $Release = [string]$old.release; $With = [string]$old.with; $Skip = [string]$old.skip }
$withs = @($With -split ',' | ForEach-Object Trim | Where-Object { $_ }); $bad = @($withs | Where-Object { $_ -notin $More.name }); if ($bad.Count) { Write-Host "unknown part in -With: $($bad -join ', ')"; exit 3 }
$Plan = @($Research) + @($More | Where-Object { $_.name -in $withs })
if ($Release -eq 'first') { $Plan = @($Rel) + $Plan } elseif ($Release -eq 'last') { $Plan += $Rel }
elseif ($Release -match '^after:([\w-]+)$' -and $Matches[1] -in $Plan.name) { $k = [Array]::IndexOf(@($Plan.name), $Matches[1]); $Plan = @($Plan[0..$k]) + $Rel + @($Plan | Select-Object -Skip ($k + 1)) }
elseif ($Release -ne 'none') { Write-Host "-Release '$Release': last, first, none or after:<part>"; exit 3 }
$skipped = @($Skip -split ',' | ForEach-Object Trim | Where-Object { $_ }); $bad = @($skipped | Where-Object { $_ -notin $Plan.name }); if ($bad.Count) { Write-Host "unknown part in -Skip: $($bad -join ', ')"; exit 3 }
$Plan = @($Plan | Where-Object { $_.name -notin $skipped })
if ($old) { $Plan = @($Plan | Where-Object { $_.name -notin @($old.rows | Where-Object done | ForEach-Object part) -and $_.name -ne $old.flying }) + @($Plan | Where-Object { $_.name -eq $old.flying -and $_.name -notin @($old.rows | Where-Object done | ForEach-Object part) }) }
$Began = Get-Date; $End = $Began.AddSeconds(720 * $Minute); if ($Until) { $u = [datetime]::ParseExact($Until, 'HH:mm', $null); if ($u -le $Began) { $u = $u.AddDays(1) }; if ($u -lt $End) { $End = $u } }; if ($TestUntilSec) { $End = $Began.AddSeconds($TestUntilSec) }; if ($old) { $End = [datetime]$old.end }
$Cut = $End.AddSeconds(-10 * $Minute)   # flights are over by then
$Sum = Join-Path $Live "night-1215-$($Began.ToString('yyyyMMdd-HHmmss')).md"; $Log = [IO.Path]::ChangeExtension($Sum, '.log'); $OutFile = [IO.Path]::ChangeExtension($Sum, '.part')
$rows = [Collections.Generic.List[object]]::new(); $script:stop = ''; $script:waited = 0.0; $script:rigEnd = $Began; $script:since = $Began; $script:state0 = @(); $script:pass2 = @(); $script:pins = @{}; $script:idleAt = $Began; $script:busyAt = [datetime]::MinValue
function Save([string]$State) {
  $m = @("# Night of $($Began.ToString('yyyy-MM-dd HH:mm'))$(if ($old) { ", goes on after a crash (began $([datetime]$old.begin))" })$(if ($ListOnly) { ' (LIST ONLY)' })", '', "State $((Get-Date).ToString('HH:mm:ss')): **$State**", '',
    "research $(Split-Path $Res -Leaf) $ResCommit, release $(Split-Path $R12k -Leaf) $R12kCommit; until $($End.ToString('dd.MM. HH:mm')) at the latest$(if ($skipped.Count) { "; left out by -Skip: $($skipped -join ', ')" }). Everything the parts said: $Log", '',
    '| part | try | from | min | result | verdict | round |', '|---|---|---|---|---|---|---|')
  $m += @($rows | ForEach-Object { "| $($_.part) | $($_.try) | $($_.at) | $($_.min) | $($_.result) | $(([string]$_.verdict) -replace '\|', '/' -replace '\r?\n', ' ') | $($_.round) |" })
  [IO.File]::WriteAllText($Sum, (($m -join "`n") + "`n"), [Text.UTF8Encoding]::new($false))
}
# What night-recover.ps1 needs after a blue screen: written through to the disk, whole or not at all. -Over: the night is over, nothing to recover.
$script:flying = ''; $script:crashes = $(if ($old) { [int]$old.crashes } else { 0 }); $script:slotDone = @(if ($old) { @($old.slotDone) })
function Save-State([switch]$Over) {
  if ($ListOnly) { return }
  $x = [ordered]@{ over = [bool]$Over; begin = $(if ($old) { ([datetime]$old.begin).ToString('o') } else { $Began.ToString('o') }); end = $End.ToString('o'); at = (Get-Date).ToString('o'); pid = $PID; started = (Get-Process -Id $PID).StartTime.ToString('o'); crashes = $script:crashes
    res = $Res; resCommit = $ResCommit; r12k = $R12k; r12kCommit = $R12kCommit; release = $Release; with = $With; skip = $Skip; timings = $Timings; slotDone = @($script:slotDone); flying = $script:flying; summary = $Sum
    rows = @($rows | Select-Object part, try, at, min, result, verdict, round, done, again, refused) }
  $b = [Text.Encoding]::UTF8.GetBytes(($x | ConvertTo-Json -Depth 5)); $tmp = "$State.tmp"
  $fs = [IO.FileStream]::new($tmp, 'Create', 'Write', 'None', 4096, [IO.FileOptions]::WriteThrough); try { $fs.Write($b, 0, $b.Length); $fs.Flush($true) } finally { $fs.Dispose() }
  [IO.File]::Move($tmp, $State, $true)
}
$HeadFile = $(if ($TestRoot) { Join-Path $TestRoot 'night-headset.json' } else { Join-Path $Live 'night-headset.json' })
function Restore-Headset {
  $a = @('-NoProfile', '-NonInteractive', '-File', (Join-Path $Live 'headset-back.ps1'), '-File', $HeadFile, '-Dcs', $DcsNames[0]); if ($TestRoot) { $a += '-TestLog', (Join-Path $TestRoot 'headset.txt') }
  if (Test-Path -LiteralPath $HeadFile) { $o = Invoke-Bounded 'pwsh' $a 180; Say "    $($o.out -join ' / ')" }
}
function Say([string]$T) { $T | Out-File -LiteralPath $Log -Append -Encoding utf8; Write-Host $T }
function New-Row([string]$Name, [int]$Try, [datetime]$At, [string]$Result, [string]$Verdict = '') {
  [pscustomobject]@{ part = $Name; try = $Try; at = $At.ToString('HH:mm'); min = [int](((Get-Date) - $At).TotalSeconds / $Minute); result = $Result; verdict = $Verdict; round = ''; code = 0; done = $false; again = $false; refused = $false }
}
function Read-Text([string]$File) { try { $s = [IO.File]::Open($File, 'Open', 'Read', 'ReadWrite, Delete'); try { [IO.StreamReader]::new($s).ReadToEnd() } finally { $s.Dispose() } } catch { '' } }
# When the person last touched the PC. Outside a flight ($Gate) also what a program injected counts, unless the rig just ended: a remote desktop injects.
function Get-LastInput([switch]$Gate) {
  if ($TestInput) { $t = (Read-Text $TestInput).Trim(); return $(if ($t) { [datetime]$t } else { $Began.AddDays(-1) }) }
  if ([NightInput]::State -ne 1) { return Get-Date }   # the listener died: as if somebody were here
  $now = Get-Date; $t = [Environment]::TickCount64; $a = $now.AddMilliseconds([NightInput]::LastReal() - $t)
  if ($Gate -and [NightInput]::Injected) { $b = $now.AddMilliseconds([NightInput]::Injected - $t); if ($b -gt $script:rigEnd.AddSeconds(10) -and $b -gt $a) { $a = $b } }
  $a
}
function Get-Rounds([datetime]$T0) { @(Get-ChildItem -LiteralPath $Runs -Directory -ErrorAction SilentlyContinue | Where-Object { $_.CreationTime -ge $T0 -and $_.Name -notmatch '-dry$' } | Sort-Object CreationTime) }
# Did the person touch the PC before this part's flights were over? Between its last round and the end of its script only a read-out runs.
function Test-Disturbed([datetime]$T0) {
  $last = Get-LastInput; if ($last -le $T0) { return $false }
  $r = Get-Rounds $T0; if (-not $r.Count) { return $true }
  $over = $T0
  foreach ($x in $r) { $f = Join-Path $x.FullName 'steps-agent.log'; if ((Read-Text $f) -match 'FLIGHT DONE|NOT restored') { $over = (Get-Item -LiteralPath $f).LastWriteTime } else { return $true } }
  $last -le $over
}
# A short command with a limit in seconds; .code -1 when it was ended.
function Invoke-Bounded([string]$Exe, [string[]]$A, [int]$Sec) {
  $f = "$OutFile.b"; $p = Start-Process $Exe -ArgumentList @($A | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -NoNewWindow -PassThru -RedirectStandardOutput $f -RedirectStandardError "$f.err"; [void]$p.Handle
  $c = $(if ($p.WaitForExit($Sec * 1000)) { $p.WaitForExit(); $p.ExitCode } else { $p.Kill($true); -1 })
  $o = @(((Read-Text $f) + "`n" + (Read-Text "$f.err")) -split "`r?`n" | Where-Object { $_.Trim() }); Remove-Item -LiteralPath $f, "$f.err" -ErrorAction SilentlyContinue
  [pscustomobject]@{ code = $c; out = $o }
}
# Runs a script and watches it. .why: '' ended by itself, 'input', 'time', 'limit', 'pilot'. .back: $false when the PC could not be put back.
# -Since: input counts from then on (the last look at the idle PC, not the start of the script). -Blind: the flag does not matter (pre-flights).
function Watch-Run([string[]]$A, [double]$LimitSec, [switch]$Flight, [datetime]$Since, [switch]$Blind) {
  Remove-Item -LiteralPath $OutFile, "$OutFile.err" -ErrorAction SilentlyContinue; $t0 = Get-Date; if (-not $Flight) { $Since = $t0 }
  $p = Start-Process pwsh -ArgumentList @($A | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -NoNewWindow -PassThru -RedirectStandardOutput $OutFile -RedirectStandardError "$OutFile.err"; [void]$p.Handle
  $why = ''; $back = $true; $tp = $t0
  while (-not $p.WaitForExit($(if ($TestRoot) { 200 } else { 2000 }))) {
    if (-not $Blind -and (Test-Path -LiteralPath $Flag)) {   # stop-round.ps1 of the pilot is at work: it ends the flight, this script only waits for it
      if (-not $why) { $why = 'pilot'; $tp = Get-Date; if (-not $Flight) { $p.Kill($true) } }
      if (((Get-Date) - $tp).TotalMinutes -gt 22) { $p.Kill($true); $back = $false }
      continue
    }
    $why = $(if (-not $Blind -and (Get-Date) -ge $Cut) { 'time' } elseif (((Get-Date) - $t0).TotalSeconds -gt $LimitSec) { 'limit' } elseif ($Flight -and (Test-Disturbed $Since)) { 'input' } else { '' })
    if (-not $why) { continue }
    Say "    $((Get-Date).ToString('HH:mm:ss')) ended: $why"
    if ($Flight) {
      $s = @('-NoProfile', '-NonInteractive', '-File', (Join-Path $Live 'stop-round.ps1'), '-Night'); if ($TestRoot) { $s += '-TestRoot', $TestRoot, '-TestDcs', 'NightTestDcs', '-GraceSec', '4' }
      $o = Invoke-Bounded 'pwsh' $s 1800; $back = $o.code -eq 0; Say "    stop-round: $($o.out -join ' / ')"
    }
    if (-not $p.WaitForExit($(if ($Flight) { 15000 } else { 1 }))) { $p.Kill($true); [void]$p.WaitForExit(10000) }
    break
  }
  if (-not $why -and $Flight -and (Test-Disturbed $Since)) { $why = 'input' }   # in its last two seconds
  $out = @((Read-Text $OutFile) -split "`r?`n") + @((Read-Text "$OutFile.err") -split "`r?`n" | Where-Object { $_ }); $out | Out-File -LiteralPath $Log -Append -Encoding utf8
  [pscustomobject]@{ code = $(if ($p.HasExited) { $p.ExitCode } else { -1 }); why = $why; back = $back; out = $out }
}
function Get-PartArgs($Part, [switch]$List) {
  $a = @('-NoProfile', '-NonInteractive', '-File'); $t = @('-Trial', $Part.trial, '-Commit', $Part.commit)
  if ($Part.kind -ne 'r12k') { $a += @((Join-Path $Live 'fly-res1-queue.ps1')) + $t + @('-Only', $Part.name); if ($List) { $a += '-ListOnly' }; if ($TestEvents) { $a += '-TestEvents', $TestEvents } }
  elseif ($Part.name -in 'rcsmoke', 'verify') { $a += @((Join-Path $Live 'fly-r12f-queue.ps1')) + $t + @('-Only', $Part.name); if ($List) { $a += '-ListOnly' } }
  else { $a += @((Join-Path $Live "fly-r12-$($Part.name).ps1")) + $t; if ($Part.name -eq 'soak') { $a += '-LegWaitSec', '240' }; if ($List) { $a += '-PreflightOnly' } }
  $a
}
# The pre-flight of a part: its row, and the minutes it needs.
function Get-Preflight($Part) {
  $t0 = Get-Date; $out = (Watch-Run (Get-PartArgs $Part -List) 300 -Blind).out
  $m = @($out | ForEach-Object { [regex]::Match($_, 'pre-flight: FAIL (\d+), WARN \d+ -> (.+?preflight\.md)') } | Where-Object Success)
  $r = New-Row $Part.name 0 $t0 $(if ($m.Count) { "FAIL $(($m | ForEach-Object { [int]$_.Groups[1].Value } | Measure-Object -Maximum).Maximum)" } else { 'FAIL: no pre-flight' })
  if ($m.Count) {
    $est = 0.0; foreach ($f in Get-ChildItem -LiteralPath (Split-Path $m[0].Groups[2].Value) -Filter 'playlist*.json' -ErrorAction SilentlyContinue) { $est += [double](Get-Content -LiteralPath $f.FullName -Raw | ConvertFrom-Json).expectedMinutes }
    if ($est -le 0) { $r.result = 'FAIL: no estimate in its playlist' } else { $Part.need = $est + $Part.extra }
  }
  if ($Part.name -eq 'rcsmoke') { $c = Invoke-Bounded $Py @('-I', (Join-Path $Live 'check_treeswait.py'), '--selftest') 120; if ($c.code) { $r.result = "FAIL: check_treeswait.py: $($c.out[-1])" } }
  $r.verdict = "$([Math]::Round($Part.need)) min$(@($out | Where-Object { $_ -match 'REFUSED: ' } | Select-Object -First 1 | ForEach-Object { "; now: $($_ -replace '^.*REFUSED: ', '')" }))"
  $r
}
function Test-Held { [bool]($env:DCSC_QUIET_LOCK_TOKEN -and (Read-Text $Lock) -match "token $env:DCSC_QUIET_LOCK_TOKEN") }
# '' = the machine is as it was and the right package is there; else what is wrong.
function Test-Between($Part) {
  foreach ($n in $DcsNames) { if (Get-Process $n -ErrorAction SilentlyContinue) { return "$n is running" } }
  $w = Test-Package $Part.trial $Part.commit; if ($w) { return $w }
  $c = Get-Candidate $Part.trial; if ("$($c.commit) $($c.payload)" -ne $script:pins[$Part.trial]) { return "$($Part.trial) is another package than at the start of the night" }
  $free = [IO.DriveInfo]::new('E').AvailableFreeSpace / 1GB; if ($free -lt 40) { return "only $([int]$free) GB free on E:" }
  $s = @(Get-PilotState $AppData $Module); $d = @(Compare-Object $script:state0 $s | Where-Object SideIndicator -eq '=>' | ForEach-Object { $_.InputObject -replace '^\S+ ', '' }); if ($d.Count) { return "not as at the start of the night: $($d -join ', ')" }
  $x = @(Get-Leftovers $s); if ($x.Count) { return "a test path or research key is left: $($x[0])" }
  ''
}
# The payload each module log of these rounds names, against the package's. A part on the app's own deployment (defprofile) names none: its round names the package's CLI.
function Test-Flown($Part, $Rounds) {
  $want = (Get-Candidate $Part.trial).payload
  foreach ($r in $Rounds) {
    if ((Read-Text (Join-Path $r.FullName 'steps-agent.log')) -notmatch [regex]::Escape((Join-Path $Part.trial 'files\DcsVr.Cli.exe'))) { return "round $($r.Name) was not flown with the CLI of $($Part.trial)" }
    foreach ($l in Get-ChildItem -LiteralPath (Join-Path $r.FullName 'rig') -Recurse -Filter 'DcsQvCull.log' -File -ErrorAction SilentlyContinue) {
      foreach ($m in [regex]::Matches((Read-Text $l.FullName), 'loader: payload source (.+?\.dll)')) {
        $f = $m.Groups[1].Value
        if (-not (Test-Path -LiteralPath $f) -or (Get-FileHash -LiteralPath $f -Algorithm SHA256).Hash -ne $want) { return "round $($r.Name) flew another payload ($f)" }
      }
    }
  }
  ''
}
# Games and full-screen programs, named; the tests have a file for them.
function Get-Busy { if ($TestRoot) { @((Read-Text (Join-Path $TestRoot 'games.txt')) -split "`r?`n" | Where-Object { $_ }) } else { @(Get-Games) } }
# Waits until nobody has touched the PC for 10 minutes, 20 when it was touched since the start, and no game or full-screen program has run in that time (it is never closed).
# '' or why it goes on no more.
function Wait-Idle([string]$What) {
  $said = $false; $w0 = Get-Date
  while ($true) {
    $script:idleAt = Get-Date
    if (Test-Path -LiteralPath $Flag) { return 'pilot-busy.flag: the pilot uses the PC' }
    if ((Get-Date) -ge $Cut) { return '' }
    $b = @(Get-Busy); if ($b.Count) { $script:busyAt = Get-Date }
    $in = Get-LastInput -Gate; if ($script:busyAt -gt $in) { $in = $script:busyAt }; $idle = $(if ($in -gt $Began) { 20 } else { 10 }); $all = $script:waited + ((Get-Date) - $w0).TotalSeconds
    if (-not $b.Count -and ((Get-Date) - $in).TotalSeconds -ge $idle * $Minute) { $script:waited = $all; return '' }
    if ($all -ge 180 * $Minute) { return 'waited 3 h in all for a PC that nobody uses' }
    if (-not $said) { $said = $true; Say "    $((Get-Date).ToString('HH:mm:ss')) waiting before ${What}: $(if ($b.Count) { "$($b -join ', ') is running" } else { 'user input' }), $idle minutes without it are needed"; Save "waiting before ${What}: $(if ($b.Count) { "$($b -join ', ') is running" } else { 'somebody used the PC' })" }
    Start-Sleep -Seconds ([Math]::Max(1, [Math]::Min(15, $Minute / 4)))
  }
}
function Test-Events([string]$When) {   # '' or why to stop
  $now = Get-Date; try { $e = @((Get-BadEvents $script:since $TestEvents) | Where-Object { $_ }) } catch { return "${When}: the event log cannot be read ($($_.Exception.Message))" }
  if ($e.Count) { return "${When}: a new driver event or blue screen ($($e -join '; '))" }; $x = Get-PowerCut $script:since $TestEvents; if ($x) { Say "    $x" }; $script:since = $now; ''
}
function Test-Done([string]$Name) { @($rows | Where-Object { $_.part -eq $Name -and $_.done }).Count -gt 0 }
# The gates of the release parts, as in fly-r12k-queue.ps1; the research gates are the queue's.
function Get-Gate($Part) {
  if ($Part.kind -ne 'r12k') { return Get-PartStop $Live $Part.name (Get-Candidate $Part.trial) }
  if ($Part.kind -ne 'r12k' -or $Part.name -eq 'rcsmoke') { return '' }
  if (-not (Test-Done 'rcsmoke')) { return 'the smoke of this package did not pass' }
  if ($Part.name -eq 'verify') { return '' }
  if (-not (Test-Done 'verify')) { return 'the verify of this package did not pass' }
  Get-VerifyStop $Live (Get-Candidate $Part.trial)
}
function Invoke-Part($Part, [int]$Try) {
  $r = New-Row $Part.name $Try (Get-Date) ''
  $g = Get-Gate $Part; if ($g) { $r.result = 'refused'; $r.verdict = $g; $r.refused = $true; return $r }
  foreach ($look in 1, 2) {   # before and after the wait for an idle PC
    if ((Get-Date).AddSeconds($Part.need * $Minute) -gt $Cut) { $r.result = 'left out: no time'; $r.verdict = "needs $([Math]::Round($Part.need)) min, flights end at $($Cut.ToString('HH:mm'))"; return $r }
    $d = @(Get-Disturbers); if ($d.Count) { $r.result = 'not started'; $r.again = $Try -eq 1; $r.verdict = "$($d -join ', ') is running: it has to be closed in test flights (no script does it)"; return $r }
    if ($look -eq 1) { $w = Wait-Idle $Part.name; if ($w) { $script:stop = $w; return $null } }
  }
  $w = Test-Between $Part; if ($w) { $script:stop = "before $($Part.name): $w"; return $null }
  $t0 = Get-Date; $r.at = $t0.ToString('HH:mm'); Say "=== $($t0.ToString('HH:mm:ss')) $($Part.name), try $Try"; Save "flying $($Part.name)$(if ($Try -gt 1) { ' once more' })"
  $script:flying = $Part.name; Save-State
  $smokes = @(Get-Content -LiteralPath (Get-SmokeFile $Live) -ErrorAction SilentlyContinue).Count
  $x = Watch-Run (Get-PartArgs $Part) ((2 * $Part.need + 30) * $Minute) -Flight -Since $script:idleAt; $script:rigEnd = Get-Date
  $r.code = $x.code; $r.min = [int](((Get-Date) - $t0).TotalSeconds / $Minute); $rounds = @(Get-Rounds $t0); if ($rounds.Count) { $r.round = $rounds[-1].FullName }
  $cand = Get-Candidate $Part.trial; $j = Get-Receipt $Live $Part.item $t0 $cand
  $refused = @($x.out | Where-Object { $_ -match 'REFUSED: ' } | ForEach-Object { $_ -replace '^.*REFUSED: ', '' })[0]
  $r.verdict = $(if ($j) { [string]$j.verdict } elseif ($refused) { $refused } else { 'no receipt' })
  # a disturbed part, or one with another payload: its receipt and its smoke words must not count later either
  $flown = $(if ($rounds.Count) { Test-Flown $Part $rounds } else { '' })
  $inv = $(if ($x.why) { @{ input = 'user input during the flight'; time = 'stopped at the end of the night'; limit = 'took more than twice its time'; pilot = 'the pilot took the PC' }[$x.why] } else { $flown })
  # a runner that failed spoils a read verdict; one that is INVALID or NO DATA already says why
  $bad = @($rounds | ForEach-Object { try { @(Read-Text (Join-Path $_.FullName 'items.json') | ConvertFrom-Json) } catch { } } | Where-Object { $_.exit -or $_.crash })
  $said = '^(INVALID|NO DATA|NO READ-OUT)|FAIL'; if ($Part.kind -ne 'r12k') { $said += '|^KILL\b' }   # a research KILL is the reader's word on that very end
  if (-not $inv -and $bad.Count -and $r.verdict -cnotmatch $said) { $inv = "the runner failed: exit $($bad[0].exit) $($bad[0].crash); it was read as '$($r.verdict)'" }
  if ($inv) {
    $r.verdict = "INVALID ($inv)"; foreach ($q in $rounds) { Set-Content -LiteralPath (Join-Path $q.FullName 'INVALID.txt') -Value "$((Get-Date).ToString('s')) $inv" }
    if ($j) { $j.verdict = $r.verdict; [IO.File]::WriteAllText((Join-Path $Live "$($Part.item)\last-$($Part.item).json"), ($j | ConvertTo-Json), [Text.UTF8Encoding]::new($false)) }
    foreach ($l in @(Get-Content -LiteralPath (Get-SmokeFile $Live) -ErrorAction SilentlyContinue | Select-Object -Skip $smokes)) { $k = $l | ConvertFrom-Json; Add-Smoke $Live $k.key "INVALID ($inv)" $k.payload $k.round }
  }
  if ($refused -and -not $inv) { $r.refused = $true; $r.result = 'refused' }
  else {
    $ok = -not $inv -and $j -and (Test-PartDone $(if ($Part.kind -eq 'r12k') { $Part.name } else { '' }) $x.code $r.verdict)
    if ($ok -and $Part.name -eq 'rcsmoke') { $c = Invoke-Bounded $Py @('-I', (Join-Path $Live 'check_treeswait.py'), '--run', [string]$j.round) 300; if ($c.code -or $r.verdict -cnotmatch '^SMOKE PASS') { $ok = $false }; $r.verdict += "; trees check: $(if ($c.out) { $c.out[-1] } else { "exit $($c.code)" })" }
    if ($ok -and $Part.name -eq 'verify') { $v = Get-VerifyStop $Live $cand; if ($v) { $ok = $false; $r.verdict += "; $v" } }
    # a research smoke that was read is done: a key that does not read is its answer (the gate keeps that key's part out)
    $read = -not $inv -and $Part.item -eq 'keysmoke' -and $j -and $x.code -in 0, 1 -and $r.verdict -cnotmatch '^(NO READ-OUT|NOT FLOWN|NO DATA|INVALID)'
    $r.done = [bool]($ok -or $read); $r.result = $(if ($ok) { 'done' } elseif ($read) { 'flown, not every key WORKS' } else { 'not done' })
    $steps = ($rounds | ForEach-Object { Read-Text (Join-Path $_.FullName 'steps-agent.log'); Read-Text (Join-Path $_.FullName 'rig\steps.log'); Get-ChildItem -LiteralPath $_.FullName -Filter 'runner-*.txt' -File | ForEach-Object { Read-Text $_.FullName } }) -join "`n"
    $r.again = -not $ok -and $Try -eq 1 -and ($x.why -eq 'input' -or (-not $inv -and ($r.verdict -cmatch 'INVALID|NO DATA' -and $r.verdict -match 'A/A|not in front' -or $steps -match 'DCS not in front for \d+ s without a break')))
    # the first three minutes failed, the view, or a start in 2D (the headset was not ready): once more at once
    if (-not $ok -and $Try -eq 1 -and -not $inv -and $steps -match 'watchdog ABORT \(INVALID\): (start check|view):|EARLY ABORT: start check:|VR start failed \(layers 0\)') { $r.again = $true; $r | Add-Member -NotePropertyName now -NotePropertyValue $true -Force }
    if ($r.again) { $r.done = $false; $r.result = 'not done' }
  }
  # stand-stills of DCS that the flight went on after (run-scenario-fgdiag.ps1): named, the reader's own checks judge them
  $hit = @($rounds | ForEach-Object { Get-ChildItem -LiteralPath (Join-Path $_.FullName 'rig') -Recurse -Filter 'run.json' -File -ErrorAction SilentlyContinue } | ForEach-Object { try { (Read-Text $_.FullName | ConvertFrom-Json).hitches } catch { } } | Where-Object { $_ })
  if ($hit.Count) { $r.verdict += "; DCS stood still $($hit.Count) time(s): $(($hit | ForEach-Object { $_.longest }) -join '; ')" }
  $sn = $(if ($rounds.Count) { Get-StallNote @($rounds.FullName) } else { '' }); if ($sn) { $r.verdict += "; $sn" }; $dn = $(if ($rounds.Count) { Get-StartNote @($rounds.FullName) } else { '' }); if ($dn) { $r.verdict += "; $dn" }; $gn = $(if ($rounds.Count) { Get-GpuNote @($rounds.FullName) } else { '' }); if ($gn) { $r.verdict += "; $gn" }   # a report only
  # a rig that died in its round left the PC as the flight had it
  foreach ($q in $rounds) { $q1 = Read-Text (Join-Path $q.FullName 'steps-agent.log')
    if ($q1 -match 'quiet: no build or test' -and $q1 -notmatch 'FINISH DONE' -and (Test-Held)) { $x.back = $false
      $s = @('-NoProfile', '-NonInteractive', '-File', (Join-Path $Live 'stop-round.ps1'), '-Night', '-Round', $q.FullName); if ($TestRoot) { $s += '-TestRoot', $TestRoot, '-TestDcs', 'NightTestDcs' }
      $o = Invoke-Bounded 'pwsh' $s 600; Say "    stop-round: $($o.out -join ' / ')"; if (-not $o.code) { $script:stop = "after $($Part.name): its rig died; the PC was put back by stop-round.ps1" } } }
  if (-not $r.done -and -not $r.refused) { Restore-Headset }   # after a part that failed
  # why the night ends here
  if ($script:stop) { }
  elseif (-not $x.back) { $script:stop = "after $($Part.name): the PC could not be put back as it was; see $Log" }
  elseif (-not (Test-Held)) { $script:stop = "after $($Part.name): quiet.lock is no longer this night's: a round could not put the PC back as it was (its line: $((Read-Text $Lock) -replace '\r?\n', ' / '))" }
  elseif ($x.why -eq 'pilot' -or (Test-Path -LiteralPath $Flag)) { $script:stop = 'pilot-busy.flag: the pilot uses the PC' }
  elseif ($Part.kind -ne 'r12k' -and $x.code -eq 2 -and -not $x.why) { $script:stop = "after $($Part.name): a new driver event, a blue screen or an unreadable event log" }
  else { $script:stop = Test-Events "after $($Part.name)" }
  $r
}
function Fly($Part, [int]$Try) {
  $r = Invoke-Part $Part $Try; $script:flying = ''
  if ($r) { $rows.Add($r); Say "    $($r.part): $($r.result); $($r.verdict)"; Save "after $($r.part)" }; Save-State
  if ($r -and $r.now -and -not $script:stop) { Fly $Part 2 }
}

# ---- before anything: who is here, the packages, the machine, every pre-flight
$no = ''; $fails = 0; $slot = @()
if (-not $LockPs1) { $no = 'quiet-lock.ps1 not found' } else { . $LockPs1 }
foreach ($k in @(, @($Res, $ResCommit)) + @(, @($R12k, $R12kCommit))) { if (-not $no) { $no = Test-Package $k[0] $k[1]; if ($no) { $no = "wrong package: $no" } } }
if (-not $no) { foreach ($k in $Res, $R12k) { $c = Get-Candidate $k; $script:pins[$k] = "$($c.commit) $($c.payload)" } }
if (-not $no -and -not $ListOnly) {   # games and DCS first: nothing is cleaned up beside them
  if (($b = @(Get-Busy) + @(Get-Disturbers) + @(if (Get-Process $DcsNames[0] -ErrorAction SilentlyContinue) { 'DCS' })).Count) { $no = "$($b -join ', ') is running: close it first (this script closes nothing of yours)" }
  else {
    $a = @('-NoProfile', '-NonInteractive', '-File', (Join-Path $Live 'stop-round.ps1'), '-Night', '-Open'); if ($TestRoot) { $a += '-TestRoot', $TestRoot, '-TestDcs', 'NightTestDcs' }
    $o = Invoke-Bounded 'pwsh' $a 900; Say "what a crash may have left: $($o.out -join ' / ')"; if ($o.code) { $no = "not cleaned up: $($o.out[-1])" }
  }
}
if (-not $no) { $script:state0 = @(Get-PilotState $AppData $Module); $x = @(Get-Leftovers $script:state0); if ($x.Count) { $no = "the pilot's settings already hold a test path or research key: $($x[0])" } }
if (-not $no -and $old) { $Timings = [string]$old.timings }
if (-not $no -and (Test-Path -LiteralPath $Timings)) {
  foreach ($l in Get-Content -LiteralPath $Timings) {
    if ($l -match '^\s*(#|$)') { continue }
    if ($l -match '^\s*(\d+(?:\.\d+)?)\s*\|\s*([^|]+?)\s*\|\s*(.+?)\s*$') { $slot += [pscustomobject]@{ min = [double]$Matches[1]; name = $Matches[2]; cmd = $Matches[3] } } else { $no = "cannot read this line of ${Timings}: $l"; break }
  }
}
if (-not $no -and -not $ListOnly) {
  if (-not $TestInput -and -not [NightInput]::Start()) { $no = 'user input cannot be listened to' }
  elseif (Test-Path -LiteralPath $Flag) { $no = "$Flag is there" }
  elseif (($i = ((Get-Date) - (Get-LastInput -Gate)).TotalSeconds) -lt 10 * $Minute) { $no = "user input $([int]$i) s ago: 10 minutes without it are needed" }
  elseif (($q = @(if ($TestRoot) { Get-OurWork $Lane @() } else { Get-OurWork $Lane })).Count) { $no = "our own work is running ($($q.Count)): $(($q | Select-Object -First 3) -join '; ')" }
  else {
    $script:since = Get-EventLook $Live
    if ($Acknowledge) { $script:since = Get-Date; Set-EventLook $Live $script:since }
    $no = Test-Events 'before the night'; if ($no) { $no += '. Look first; then -Acknowledge' }
  }
}
$slot = @($slot | Where-Object { $_.name -notin $script:slotDone })
if (-not $no) {
  foreach ($p in $Plan) { $r = Get-Preflight $p; $rows.Add($r); Say "    $($r.part): $($r.result); $($r.verdict)" }
  $fails = @($rows | Where-Object result -ne 'FAIL 0').Count; if ($fails) { $no = "$fails pre-flight(s) with a FAIL" }
}
if ($no) { Say "not started: $no"; Save "NOT STARTED: $no"; exit $(if ($ListOnly -and $fails) { 1 } else { 3 }) }
if ($ListOnly) {
  $total = [Math]::Round(($Plan | Measure-Object need -Sum).Sum + ($slot | Measure-Object min -Sum).Sum)
  $dis = @(Get-Disturbers); $now = @($Plan | Where-Object name -in $IfAsked)
  $t = "FAIL 0 in all $($Plan.Count) pre-flights.$(if ($dis.Count) { " NO START as long as $($dis -join ', ') is running." }) Timing slot: $(if ($slot.Count) { ($slot | ForEach-Object { "$($_.name) (at most $($_.min) min)" }) -join ', ' } else { 'empty' }). All together $([int][Math]::Floor($total / 60)) h $($total % 60) min without second tries$(if ($now.Count) { " ($($now.name -join ', ') of it, $([Math]::Round(($now | Measure-Object need -Sum).Sum)) min, only if the part before asks for it)" }); started now it would end at $((Get-Date).AddMinutes($total).ToString('HH:mm'))"
  Save "list only: $t"; Say "${t}: $Sum"; exit 0
}
Say "FLYING since $((Get-Date).ToString('HH:mm:ss')): $($slot.Count) timing(s), then $($Plan.name -join ', ')"
$rows.Clear(); if ($old) { foreach ($r in $old.rows) { $rows.Add($r) }; if ($old.flying) { $c = New-Row $old.flying 1 $Began 'cut' 'a crash of the PC'; $c.again = $true; $rows.Add($c) } }
$env:DCSC_HEADSET_FILE = $HeadFile; Save-State
try { (Get-Process -Id $PID).PriorityClass = 'Normal' } catch { }   # DCS inherits it
$code = 1
try {
  $n = 0
  foreach ($s in $slot) {
    $script:stop = Wait-Idle "the timing $($s.name)"; if ($script:stop) { break }
    $n++; $t0 = Get-Date; $f = [IO.Path]::ChangeExtension($Sum, ".timing-$n.ps1"); Set-Content -LiteralPath $f -Value "$($s.cmd)`nexit `$LASTEXITCODE"
    Say "=== $($t0.ToString('HH:mm:ss')) timing $($s.name), at most $($s.min) min: $($s.cmd)"; Save "timing $($s.name)"; $script:slotDone += $s.name; Save-State   # before it runs: one that a crash cut is not run again
    $x = Watch-Run @('-NoProfile', '-NonInteractive', '-File', $f) ($s.min * $Minute)
    $r = New-Row "timing: $($s.name)" 1 $t0 $(if ($x.why) { "ended ($($x.why))" } else { "exit $($x.code)" }) (@($x.out | Where-Object { $_ }) | Select-Object -Last 1); $rows.Add($r); Say "    $($r.part): $($r.result)"; Save "after $($r.part)"
    if ($x.why -eq 'pilot') { $script:stop = 'pilot-busy.flag: the pilot uses the PC'; break }
  }
  if (-not $script:stop) {
    $env:DCSC_LOCK_OWNER = 'night'; Save 'waiting for the lane'
    if (-not (Enter-QuietLock -What 'flights, the whole night' -Owner 'night' -ExpectedMinutes ([int][Math]::Max(1, ($End - (Get-Date)).TotalMinutes)) -LockPath $Lock)) { throw 'the lock is already held under the name "night"' }
    # after a crash: only what has not flown at all; what the crash cut comes last, in the second pass
    foreach ($p in $Plan) { if ($script:stop) { break }; if ($old -and @($rows | Where-Object part -eq $p.name).Count) { continue }; Fly $p 1 }
    # second pass: the release parts first, each part at most once more; a refused part only when what it needs was done in this pass
    $second = @($Plan | Where-Object kind -eq 'r12k') + @($Plan | Where-Object kind -ne 'r12k'); if ($old) { $second = @($second | Where-Object name -ne $old.flying) + @($second | Where-Object name -eq $old.flying) }
    foreach ($p in $second + $second) {   # twice: what waits for a part that comes later in the list
      if ($script:stop) { break }
      $mine = @($rows | Where-Object part -eq $p.name); if (-not $mine.Count) { continue }
      if ($mine[-1].again -and -not $mine[-1].now) { Fly $p 2 }
      elseif ($mine[-1].refused -and $Needs[$p.name] -and $script:pass2 -contains $Needs[$p.name]) { Fly $p 1 }
      if ($rows[-1].part -eq $p.name -and $rows[-1].done -and $script:pass2 -notcontains $p.name) { $script:pass2 += @($p.name) }
    }
  }
  $left = @($Plan.name | Where-Object { $n1 = $_; -not (Test-Done $n1) -and -not ($n1 -in $IfAsked -and @($rows | Where-Object { $_.part -eq $n1 -and $_.refused }).Count -and (Test-Done $Needs[$n1])) })
  if ($script:stop) { $code = 2; Save "STOPPED $($script:stop). Not done: $(if ($left) { $left -join ', ' } else { 'nothing' })" }
  else { $code = $(if ($left) { 1 } else { 0 }); Save "ended$(if ($left) { "; not done: $($left -join ', ')" } else { ', every part done' })" }
} catch { $code = 2; Say "ERROR $_ at $($_.ScriptStackTrace)"; Save "ENDED BY AN ERROR: $_" }
finally {
  if (Get-Process $DcsNames[0] -ErrorAction SilentlyContinue) { Say 'ATTENTION: DCS is running at the end of the night' }
  Restore-Headset; $env:DCSC_HEADSET_FILE = $null; $script:flying = ''; Save-State -Over
  if (Test-Held) { [void](Exit-QuietLock 'night' $Lock) }
  Remove-Item -LiteralPath $OutFile, "$OutFile.err" -ErrorAction SilentlyContinue
}
Say "=== $((Get-Date).ToString('HH:mm:ss')) night over (exit $code): $Sum"
exit $code
