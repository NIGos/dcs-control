#Requires -Version 7
# fg-diag (2026-11-26): unattended flights on validation-08's tools (backup, prep, finish unchanged; the runner is
# tools\run-scenario-fgdiag.ps1, made from validation-08's by tools\make_runner.py, then hand-edited).
#
# rig-next (final audit J 3 / J 7 #2, 2026-12-07): ONE session for several flights. Before, every Step of a live round
# called this script again: lock, backup, prep, flight, finish; finish put the headset's saver key back to 180, so the
# next flight's prep always restarted the headset. Now:
#   one quiet.lock, one backup, one prep (Pimax on, saver key 0, headset restart only when the display is not awake),
#   then the flights in order; between two flights the saver key stays 0, prep.ps1 runs again only as the awake check
#   (it restarts the headset only when the display is asleep or the key is not 0) and the machine waits -PauseSec after
#   the DCS close (J 5: no back-to-back loads); ONE finish at the end (saver 180, the pilot's profile, hashes, Pimax as found).
#
#   pwsh -NoProfile -File go-fgdiag.next.ps1 -Cli <DcsVr.Cli.exe> [-Scenario <json>] [-Arms <a[,b]>]          one flight item (as before)
#   pwsh -NoProfile -File go-fgdiag.next.ps1 -Cli <cli> -Scenario 'a.json;b.json' -Arms 'x,y;z'              items paired by position (';')
#   pwsh -NoProfile -File go-fgdiag.next.ps1 -Cli <cli> -Playlist round.json                                 a playlist file
# Playlist: { "items": [ { "scenario": "<json>", "arms": "x,y", "ofxrDll": "...", "tapDir": "...", "allowInput": false,
#            "label": "free text" }, ... ], "pauseSec": 60, "keepGoing": false }   (only "scenario" is required; arms
#            default 'fgdiag'; the other keys default to this script's parameters)
# A failed item stops the round (finish still runs) unless -KeepGoing / "keepGoing"; a DCS crash file always stops it.
# -DryRun: the runner's dry run of every item, nothing started. The newest earlier round without FINISH DONE stops the
# start (exit 3; run its finish.ps1 by hand, or -IgnoreUnfinished). -RunnerPath: another runner file (e.g. the .next copy).
param([Parameter(Mandatory)][string]$Cli, [string]$RestoreCli, [switch]$NoSteam, [switch]$DryRun, [string]$Scenario, [string]$Arms = 'fgdiag', [string]$TapDir, [string]$OfxrDll, [switch]$AllowInput,
  [string]$Playlist, [int]$PauseSec = -1, [switch]$KeepGoing, [switch]$IgnoreUnfinished, [string]$RunnerPath, [switch]$KeepDcsFront,
  [switch]$Background)   # 2026-12-16: while the pilot works at the PC (tools\background.ps1). It passes pilot-busy.flag, and only it; the pilot's stop file takes the flag's place
# rig audit 2026-12-08: playlist "expectedMinutes" (round) and per-item "minutes" (the plan's estimates; the lock states the
# larger of them and the rig formula, and is refreshed at each item: I2); "keepDcsFront" (round or item, or -KeepDcsFront:
# the runner keeps DCS in front during the flight, pilot 2026-12-08). pilot-busy.flag is checked before each item and the
# runner checks it before each arm (I5). The end: DCS closed if still running, finish.ps1; when finish fails the lock
# stays with "round interrupted: run finish.ps1" and NOT restored is printed instead of FLIGHT DONE (I6).
$ErrorActionPreference = 'Stop'
$Me = $PSScriptRoot
$V8 = 'E:\Storage\Code Projects\DCSControl\artifacts\validation-08'
$T = Join-Path $V8 'tools'
$Runner = $(if ($RunnerPath) { $RunnerPath } else { Join-Path $Me 'tools\run-scenario-fgdiag.ps1' })      # swap-next.ps1 puts the .next runner here; -RunnerPath to try another copy
# live-prep (2026-12-07): the review-overnight worktree is gone; the main checkout's tools\rig (hudfind.py, verdict.py,
# cursor_verdict.py; its ..\.. holds artifacts\rig and tools\runtime-probe\bin\pimax_ctl.exe). DCSC_RIG_TOOLS: another one.
$RigTools = $(if ($env:DCSC_RIG_TOOLS) { $env:DCSC_RIG_TOOLS } else { 'E:\Storage\Code Projects\DCSControl\tools\rig' })
$Lock = 'E:\Storage\Code Projects\DCSControl\artifacts\.lane\quiet.lock'
# quiet lock two levels (2026-12-09): the round takes the EXCLUSIVE lock with Enter-QuietLock (scripts\quiet-lock.ps1: it waits
# for the shared holds of builds and tests to end, and adds the holder line pid + token). DCSC_QUIET_LOCK_SCRIPT: another copy.
$QuietLockPs1 = @($env:DCSC_QUIET_LOCK_SCRIPT, 'E:\Storage\Code Projects\DCSControl\scripts\quiet-lock.ps1', 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ\scripts\quiet-lock.ps1') | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -First 1
# The lock's first line rewritten, its other lines (the holder line) kept.
function Set-LockText([string]$First) { $rest = @(Get-Content -LiteralPath $Lock | Select-Object -Skip 1); Set-Content -LiteralPath $Lock -Value (@($First) + $rest) }
$Busy = Join-Path (Split-Path $Lock) $(if ($Background) { 'background-stop.flag' } else { 'pilot-busy.flag' })
# a fly script without the parameter swallows the word: that would be a normal flight in front of the pilot
if (-not $Background -and (Get-Process -Id $PID).Parent.CommandLine -match ' -Background\b') { throw 'the script that asked for this round was given -Background and does not know it: not for the background, not flying' }
if ($Background) { . (Join-Path $Me 'tools\background.ps1'); if (-not $DryRun) { Assert-OwnDesktop } }
if ((Test-Path -LiteralPath $Busy) -and -not $DryRun) { throw "pilot busy ($Busy): no flight now" }   # a dry run starts nothing (live-prep)
$SavedLogs = Join-Path $env:USERPROFILE 'Saved Games\DCS\Logs'

# ---- the items -----------------------------------------------------------------------------------------------------
$items = @(); $plPause = $null; $plKeep = $false
if ($Playlist) {
  $pl = Get-Content -LiteralPath $Playlist -Raw | ConvertFrom-Json
  foreach ($it in @($pl.items | Where-Object { $_ })) {
    if (-not $it.scenario) { throw "playlist $($Playlist): an item without 'scenario'" }
    $items += [pscustomobject]@{ scenario = [string]$it.scenario; arms = [string]$(if ($it.arms) { $it.arms } else { 'fgdiag' }); ofxrDll = [string]$(if ($it.ofxrDll) { $it.ofxrDll } else { $OfxrDll })
      tapDir = [string]$(if ($it.tapDir) { $it.tapDir } else { $TapDir }); allowInput = [bool]$(if ($null -ne $it.allowInput) { $it.allowInput } else { $AllowInput }); label = [string]$it.label
      keepDcsFront = [bool]$(if ($null -ne $it.keepDcsFront) { $it.keepDcsFront } elseif ($null -ne $pl.keepDcsFront) { $pl.keepDcsFront } else { $KeepDcsFront })
      clickFly = [bool]$(if ($null -ne $it.clickFly) { $it.clickFly } else { $false })   # live-ready review B1: per-item clickFly reaches Runner-Args
      minutes = [double]$(if ($null -ne $it.minutes) { $it.minutes } else { 0 }) }   # rig audit I2: the plan's own minutes for the item (run-block1.ps1)
  }
  if ($null -ne $pl.pauseSec) { $plPause = [int]$pl.pauseSec }; if ($null -ne $pl.readyMinSec) { $plReadyMin = [int]$pl.readyMinSec }; $plKeep = [bool]$pl.keepGoing
  if ($null -ne $pl.expectedMinutes) { $plMinutes = [double]$pl.expectedMinutes }   # rig audit I2: the plan's total for the round
} else {
  $scs = @($(if ($Scenario) { $Scenario -split ';' } else { @(Join-Path $Me 'scenarios\fgdiag.json') }) | ForEach-Object { $_.Trim() } | Where-Object { $_ })
  $ars = @($Arms -split ';' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
  if ($ars.Count -ne $scs.Count) { throw "-Scenario has $($scs.Count) item(s) and -Arms $($ars.Count): pair them by position with ';' (e.g. -Scenario 'a.json;b.json' -Arms 'x,y;z')" }
  for ($i = 0; $i -lt $scs.Count; $i++) { $items += [pscustomobject]@{ scenario = $scs[$i]; arms = $ars[$i]; ofxrDll = $OfxrDll; tapDir = $TapDir; allowInput = [bool]$AllowInput; label = ''; keepDcsFront = [bool]$KeepDcsFront; minutes = 0 } }
}
if (-not $items.Count) { throw 'no flight item' }
foreach ($it in $items) { if (-not $it.tapDir) { $it.tapDir = Join-Path $V8 'tapbin-origin' }; if (-not (Test-Path -LiteralPath $it.scenario)) { throw "scenario not found: $($it.scenario)" } }
$Pause = $(if ($PauseSec -ge 0) { $PauseSec } elseif ($null -ne $plPause) { $plPause } else { 60 })
$Keep = [bool]$KeepGoing -or $plKeep

$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
# smoke 2026-12-09: two rounds started in the same minute shared runs\<stamp> (the second appended to the first's
# steps-agent.log and overwrote its state files; run-block1.ps1 then saw no new folder). The folder is now claimed
# atomically: New-Item without -Force fails on an existing one, and the next free <stamp>-2, -3 ... is taken.
$Root = $null
for ($k = 1; $k -le 50 -and -not $Root; $k++) {
  $cand = Join-Path $Me ("runs\$stamp$(if ($k -gt 1) { "-$k" })$(if ($DryRun) { '-dry' })")
  try { New-Item -ItemType Directory -Path $cand -ErrorAction Stop | Out-Null; $Root = $cand } catch { if (-not (Test-Path -LiteralPath $cand)) { throw } }
}
if (-not $Root) { throw "no free round folder runs\$stamp[-2..-50]" }
$Script:Log = Join-Path $Root 'steps-agent.log'
# 2026-12-16: driver, power limit, default limit and maximum clocks at the round's start, between its items and at its end, in <round>\gpu.json (candidate.ps1, Get-GpuNote, reads
# it). nvidia-smi is asked, never told. Written through at once: a blue screen keeps the start. A card that does not answer is written down as such and stops nothing.
$GpuAt = [Collections.Generic.List[object]]::new()
function Save-Gpu([string]$When) {
  $p = [ordered]@{ when = $When; at = (Get-Date).ToString('s') }
  try {
    $smi = $(if ($env:DCSC_TEST_SMI) { $env:DCSC_TEST_SMI } else { Join-Path $env:WINDIR 'System32\nvidia-smi.exe' })
    $v = @(([string](& $smi --query-gpu=driver_version,power.limit,power.default_limit,clocks.max.graphics,clocks.max.memory --format=csv,noheader,nounits 2>$null | Select-Object -First 1)) -split ',' | ForEach-Object Trim)
    if ($v.Count -ne 5 -or $v[1] -notmatch '^[\d.]+$') { throw "nvidia-smi said '$($v -join ', ')'" }
    $p.driver = $v[0]; $p.powerLimitW = $v[1]; $p.defaultLimitW = $v[2]; $p.maxGraphicsMhz = $v[3]; $p.maxMemoryMhz = $v[4]
    N "GPU, ${When}: driver $($v[0]), power limit $($v[1]) W (default $($v[2]) W), maximum clocks $($v[3]) / $($v[4]) MHz"
  } catch { $p.error = [string]$_.Exception.Message; N "GPU, ${When}: not known ($($p.error))" }
  $GpuAt.Add([pscustomobject]$p)
  try { $b = [Text.Encoding]::UTF8.GetBytes((ConvertTo-Json @($GpuAt))); $fs = [IO.FileStream]::new((Join-Path $Root 'gpu.json'), 'Create', 'Write', 'Read', 4096, [IO.FileOptions]::WriteThrough); try { $fs.Write($b, 0, $b.Length); $fs.Flush($true) } finally { $fs.Dispose() } } catch { N "gpu.json not written: $_" }
}
function N($s) { $l = "{0:HH:mm:ss} {1}" -f (Get-Date), $s; Add-Content $Script:Log $l; $l }
function Ensure-Steam([string]$Root) {
  $d = Get-Content (Join-Path $Root 'rig-state\draft.json') -Raw -ErrorAction SilentlyContinue | ConvertFrom-Json
  $dcsDir = [string]$(if ($d) { $d.dcs })
  $need = $dcsDir -match '\\steamapps\\'
  $running = [bool](Get-Process steam -ErrorAction SilentlyContinue)
  N "Steam: running $running; needed $need (DCS folder '$dcsDir')"
  if (-not $need -or $running) { return $true }
  if ($Background) { N 'Steam is not running: a background round does not start it (it would stand on a desktop the pilot never sees). Start Steam by hand'; return $false }
  $exe = (Get-ItemProperty 'HKCU:\Software\Valve\Steam' -ErrorAction SilentlyContinue).SteamExe
  if (-not $exe -or -not (Test-Path $exe)) { N 'Steam needed but steam.exe not found: start Steam by hand'; return $false }
  Start-Process $exe -ArgumentList '-silent' | Out-Null; $t1 = Get-Date
  while (((Get-Date) - $t1).TotalSeconds -lt 120) { if ((Get-Process steam -ErrorAction SilentlyContinue) -and (Get-Process steamwebhelper -ErrorAction SilentlyContinue)) { Start-Sleep 15; N "Steam started (-silent) in $([int]((Get-Date) - $t1).TotalSeconds) s"; return $true }; Start-Sleep 3 }
  N 'Steam did not come up in 120 s'; return $false
}
function Runner-Args($it, [string]$RunsDir, [string]$StateBk) {
  $a = @('-NoProfile', '-File', $Runner, '-Scenario', $it.scenario, '-FlyArms', $it.arms, '-StateBackup', $StateBk, '-RunsDir', $RunsDir, '-TapDir', $it.tapDir, '-Cli', $Cli, '-RigTools', $RigTools, '-KeepPimax', '-QuietLock', (Join-Path $Root 'runner.lock'))
  if ($it.ofxrDll) { $a += @('-OfxrDll', $it.ofxrDll) }; if ($it.allowInput) { $a += '-AllowInput' }   # vram-fixes 2026-12-03: schedule 'key' actions (off unless asked); fg-ghosting: an OFXR build flown in the profile copy only
  if ($Background) { $a += '-Background' } elseif ($it.keepDcsFront) { $a += '-KeepDcsFront' } if ($it.clickFly) { $a += '-ClickFly' }; $a += @('-PilotBusyFlag', $Busy)   # live-ready 2026-12-08: per-item clickFly (issue34 arms without the engine hook have no rig autostart)
  $a
}
function Scenario-Minutes($it) {
  # rig audit I2: the generators write estSeconds (gen-block2/3) or estimatedSec (older): both read, per arm, summed over
  # the arms flown (each arm is its own DCS start); the plan's own item minutes win when larger
  try { $s = Get-Content -LiteralPath $it.scenario -Raw | ConvertFrom-Json; $names = @($it.arms -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
    $tot = 0.0
    foreach ($n in $names) {
      $ad = @($s.arms | Where-Object { $_ -and $_.name -eq $n }) | Select-Object -First 1
      $sec = [double]$(if ($ad -and $null -ne $ad.seconds) { $ad.seconds } else { $s.seconds })
      foreach ($k in 'estSeconds', 'estimatedSec') { if ($ad -and $ad.$k) { $sec = [Math]::Max($sec, [double]$ad.$k) } }
      $tot += $sec + 270
    }
    [int][Math]::Max([Math]::Ceiling($tot / 60), [Math]::Ceiling([double]$it.minutes)) } catch { [int][Math]::Max(10, [Math]::Ceiling([double]$it.minutes)) }
}
# rig audit I2: the lock's text; rewritten (time refreshed) at each item so the stale-lock rule (expected minutes + 15 after
# the file's time) cannot fire while the round still flies. Expected = what is left of the round from this item on.
function Lock-Text([int]$From, [string]$Started) {
  $left = 4 + [int]($Pause * [Math]::Max(0, $items.Count - 1 - $From) / 60)
  for ($k = $From; $k -lt $items.Count; $k++) { $left += Scenario-Minutes $items[$k] }
  if ($From -eq 0 -and $null -ne $plMinutes) { $left = [Math]::Max($left, [int][Math]::Ceiling($plMinutes)) }
  "fg-diag agent (single-session round, $($items.Count) flight item(s), go-fgdiag.next.ps1) started $(Get-Date -Format HH:mm), expected $left minutes (round began $Started; item $($From + 1)/$($items.Count) next)"
}

# J 5 #7: a round that ended without FINISH DONE (a bugcheck) left the profile / saver key / lock as the flight had them.
# Checked once no other round holds the lock (a round still running has no FINISH DONE yet either).
function Test-Unfinished {
  $prev = Get-ChildItem (Join-Path $Me 'runs') -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{8}-\d{4}(-\d+)?$' -and $_.FullName -ne $Root } | Sort-Object CreationTime -Descending | Select-Object -First 1
  if ($prev -and (Test-Path (Join-Path $prev.FullName 'as-found.json')) -and -not (Select-String -LiteralPath (Join-Path $prev.FullName 'steps-agent.log') -Pattern 'FINISH DONE' -SimpleMatch -Quiet -ErrorAction SilentlyContinue)) {
    N "WARNING: the last round $($prev.Name) has no FINISH DONE (interrupted?): run validation-08\tools\finish.ps1 -RunRoot $($prev.FullName) before flying (not done automatically)" | Write-Host
    return $true
  }
  $false
}
N "==== fg-diag round (single session, $($items.Count) item(s)), build $(& $Cli help 2>&1 | Select-Object -First 1) ($Cli)$(if ($DryRun) { ' DRY RUN' })"
N "round folder: $Root$(if ($Playlist) { " (playlist $Playlist)" })"   # run-block1.ps1 / run-lrp.ps1 find their round by this line
for ($i = 0; $i -lt $items.Count; $i++) { N ("  item {0}: {1} arms {2}{3}{4}" -f ($i + 1), $items[$i].scenario, $items[$i].arms, $(if ($items[$i].ofxrDll) { " ofxr $($items[$i].ofxrDll)" }), $(if ($items[$i].label) { " ($($items[$i].label))" })) }
if ((Get-Process -Id $PID).PriorityClass -ne 'Normal') { N "NOTE: this shell runs at $((Get-Process -Id $PID).PriorityClass) priority: DCS would inherit it" }
if (Get-Process DCS -ErrorAction SilentlyContinue) { N 'DCS is running: not flying'; if (-not $DryRun) { exit 3 } }
if (Get-Process DcsControl -ErrorAction SilentlyContinue) { N 'DCS Control is open: not flying'; if (-not $DryRun) { exit 3 } }
if ($DryRun) {
  if (Test-Path $Lock) { N "quiet.lock held now ($(Get-Content $Lock -TotalCount 1)): the real round would wait for it" } else { Test-Unfinished | Out-Null }
  $bk = Join-Path $Root 'rig-state'; New-Item -ItemType Directory -Force (Join-Path $bk 'presets') | Out-Null
  foreach ($f in 'draft.json', 'live.json', 'settings.json') { Copy-Item (Join-Path $env:LOCALAPPDATA "DcsControl\$f") $bk }
  Copy-Item (Join-Path $env:LOCALAPPDATA 'DcsControl\presets\*') (Join-Path $bk 'presets')
  $worst = 0
  for ($i = 0; $i -lt $items.Count; $i++) {
    $o = & pwsh @(Runner-Args $items[$i] (Join-Path $Root 'rig') $bk) -DryRun 2>&1 | Out-String; $rc = $LASTEXITCODE; if ($rc -gt $worst) { $worst = $rc }
    Set-Content (Join-Path $Root "runner-dryrun-$($i + 1).txt") $o
    N "item $($i + 1) runner dry run exit ${rc}: $(($o.Trim() -split "`n" | Where-Object { $_ -match 'PROBLEM|dry run' }) -join ' | ')"
  }
  N "expected about $(($items | ForEach-Object { Scenario-Minutes $_ } | Measure-Object -Sum).Sum + 4 + $(if ($null -ne $plReadyMin) { ([Math]::Min($plReadyMin, $Pause) + $Pause) / 2 } else { $Pause }) * ($items.Count - 1) / 60) minutes for the round$(if ($null -ne $plReadyMin) { ' (ready check between items: the mean of its minimum and maximum pause counted)' })$(if ($null -ne $plMinutes) { "; the plan says $plMinutes" })"
  N "the quiet.lock would say: $(Lock-Text 0 (Get-Date -Format HH:mm))"
  if (Test-Path -LiteralPath $Busy) { N "pilot-busy.flag present: a real round would stop before item 1 (stopped: pilot busy)" }
  exit $worst
}
# night queue 2026-12-15: the caller holds quiet.lock itself for several rounds (its token is in the environment): this round then flies inside
# it and neither waits for it, rewrites it nor removes it. A finish that fails still replaces it, so the caller sees it is no longer its own.
$Nested = [bool]($env:DCSC_QUIET_LOCK_TOKEN -and (Test-Path -LiteralPath $Lock) -and (Get-Content -LiteralPath $Lock -Raw) -match "token $([regex]::Escape($env:DCSC_QUIET_LOCK_TOKEN))")
# 2026-12-16 (TEST-METHOD.md #2): no waiting inside a round. Builds, a held lane or a locked screen end it within two minutes, before anything on the PC is touched, and
# are named (waits of up to 90 minutes cost 68 minutes a day). Programs of the pilot that must be closed for a flight end it at once.
$names = 'cl', 'link', 'ninja', 'cmake', 'ctest', 'MSBuild'; $WaitSec = $(if ($env:DCSC_TEST_WAIT_SEC) { [int]$env:DCSC_TEST_WAIT_SEC } else { 120 })
function Get-Disturbers { @(Get-Process @($(if ($env:DCSC_DISTURBERS) { $env:DCSC_DISTURBERS -split ',' } else { 'TobiiGameHub', 'TeamViewer_Desktop' })) -ErrorAction SilentlyContinue | ForEach-Object ProcessName | Sort-Object -Unique) }
$dis = @(Get-Disturbers); if ($dis.Count -and $Background) { N "$($dis -join ', ') is running: the pilot's, a background round times nothing" } elseif ($dis.Count) { N "$($dis -join ', ') is running: not flying. Close it (no script does)"; exit 3 }
if ($Background -and (Test-PimaxSeen)) { N 'Pimax Play is open on the pilot''s desktop: it can put itself in front when the headset wakes. Close it; the round opens its own, unseen'; exit 3 }
$t0 = Get-Date
while ($true) {
  $busyProcs = @(Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -in $names -or $_.ProcessName -like 'xrfg*' } | Where-Object { $was = $_.CPU; Start-Sleep -Milliseconds 400; $_.Refresh(); -not $_.HasExited -and $_.CPU -gt $was } | ForEach-Object ProcessName | Sort-Object -Unique)
  $held = -not $Nested -and (Test-Path -LiteralPath $Lock); $screen = -not $Background -and [bool](Get-Process LogonUI -ErrorAction SilentlyContinue)
  if (-not $busyProcs -and -not $held -and -not $screen) { break }
  if (((Get-Date) - $t0).TotalSeconds -ge $WaitSec) {
    N "not flying: after $WaitSec s still $((@(if ($screen) { 'the screen is locked' }) + @(if ($held) { "the lane is held by: $(Get-Content -LiteralPath $Lock -TotalCount 1 -ErrorAction SilentlyContinue)" }) + @(if ($busyProcs) { "running: $($busyProcs -join ', ')" })) -join '; ')"; exit 3
  }
  Start-Sleep ([Math]::Min(5, $WaitSec))
}
if ((Test-Unfinished) -and -not $IgnoreUnfinished) { exit 3 }
$roundStart = Get-Date -Format HH:mm
if (-not $QuietLockPs1) { N 'scripts\quiet-lock.ps1 not found (DCSC_QUIET_LOCK_SCRIPT): not flying'; exit 3 }
. $QuietLockPs1
try { [void](Enter-QuietLock -What 'fg-diag round' -Owner 'fg-diag' -ExpectedMinutes 90 -TimeoutSec ([Math]::Max(0, $WaitSec - [int]((Get-Date) - $t0).TotalSeconds)) -PollSec 5 -LockPath $Lock) } catch { N "quiet lock not taken: $($_.Exception.Message)"; exit 3 }
if (-not $Nested) { Set-LockText (Lock-Text 0 $roundStart) }
$lockText = Get-Content -LiteralPath $Lock -Raw
N "quiet: no build or test (waited $([int]((Get-Date) - $t0).TotalSeconds) s); quiet.lock $(if ($Nested) { 'is the caller''s' } else { 'taken for the round' }): $($lockText.Trim())"
$free = (Get-PSDrive -Name 'E').Free / 1GB
$results = @(); $stoppedBusy = $false
Save-Gpu 'start'
try {
  if ($free -lt 30) { throw ("only {0:N0} GB free on E:" -f $free) }
  & (Join-Path $T 'backup.ps1') -RunRoot $Root
  # 2026-12-16 (TEST-METHOD.md #4): in a night the headset stays awake between the rounds. The night names a file: the first round writes there how the headset really was,
  # and finish.ps1 finds "awake and on" as its state to put back. headset-back.ps1 restores the real one, once, at the night's end or after a failure.
  if ($env:DCSC_HEADSET_FILE) {
    $af = Join-Path $Root 'as-found.json'; $f = Get-Content -LiteralPath $af -Raw | ConvertFrom-Json
    if (-not (Test-Path -LiteralPath $env:DCSC_HEADSET_FILE)) { [IO.File]::WriteAllText($env:DCSC_HEADSET_FILE, ([ordered]@{ round = $Root; screenSaverKey = [string]$f.screenSaverKey; piServiceLauncher = [string]$f.piServiceLauncher; pimaxClient = [bool]$f.pimaxClient } | ConvertTo-Json)) }
    $f.screenSaverKey = '0'; $f.piServiceLauncher = 'Running'; $f.pimaxClient = $true
    [IO.File]::WriteAllText($af, ($f | ConvertTo-Json), (New-Object Text.UTF8Encoding($false))); N "the headset stays awake after this round; how it was: $env:DCSC_HEADSET_FILE"
  }
  if (-not $NoSteam -and -not (Ensure-Steam $Root)) { throw 'Steam needed and not running' }
  $ei = Join-Path $Me 'engine\DcsQvCull.ini'
  if (-not (Test-Path -LiteralPath $ei)) { New-Item -ItemType Directory -Force (Split-Path $ei -Parent) | Out-Null; Set-Content -LiteralPath $ei -Value "[Perception]`r`nCockpitMotionDump=0" }
  # 2026-12-06: the rig poses the head itself, so the 240 s tracking wait of validation-08 is not needed: 10 s unless FG_TRACK_SEC says otherwise
  $trackArgs = @('-TrackSec', $(if ($env:FG_TRACK_SEC) { $env:FG_TRACK_SEC } else { '10' }))
  for ($i = 0; $i -lt $items.Count; $i++) {
    $it = $items[$i]; $tag = "item $($i + 1)/$($items.Count)"
    if ($i -gt 0) {
      Save-Gpu "before item $($i + 1)"
      # between flights: DCS gone, a pause after its close (J 5 #5), then prep again as the awake check. prep.ps1 sets the
      # saver key to 0 (already 0: finish has not run) and restarts the headset only when the display is not awake.
      $tc = Get-Date; while ((Get-Process DCS -ErrorAction SilentlyContinue) -and ((Get-Date) - $tc).TotalSeconds -lt 120) { Start-Sleep 3 }
      if (Get-Process DCS -ErrorAction SilentlyContinue) { throw "$tag`: DCS still running 120 s after the last flight" }
      # verdict audit (2026-12-08): a ready check instead of the fixed pause. With playlist "readyMinSec" (else the old
      # fixed pause): at least readyMinSec s after the DCS close (J 5: no back-to-back loads), then ready when DCS and
      # DcsVr.Cli are gone and nvidia-smi's used memory is under the runner's 8 GB VRAM gate and stable (two readings 3 s
      # apart within 256 MiB: DCS's memory released); at most $Pause s, then the runner's own VRAM gate decides.
      if ($null -ne $plReadyMin) {
        $tr = Get-Date; Start-Sleep ([Math]::Min($plReadyMin, $Pause)); $smi = Join-Path $env:WINDIR 'System32\nvidia-smi.exe'; $prev = -1; $why = 'max pause'
        $used = { try { [int]((& $smi --query-gpu=memory.used --format=csv,noheader,nounits 2>$null | Select-Object -First 1).Trim()) } catch { -1 } }
        while (((Get-Date) - $tr).TotalSeconds -lt $Pause) {
          $u = & $used
          if (-not (Get-Process DCS, DcsVr.Cli -ErrorAction SilentlyContinue) -and $u -ge 0 -and $u -le 8192 -and $prev -ge 0 -and [Math]::Abs($u - $prev) -le 256) { $why = "ready (GPU used $u MiB)"; break }
          $prev = $u; Start-Sleep 3
        }
        N "$tag`: $why $([int]((Get-Date) - $tr).TotalSeconds) s after the last DCS close"
      } else { N "$tag`: pause $Pause s after the last DCS close"; Start-Sleep $Pause }
    }
    # rig audit I5: the pilot's flag before each item (the runner checks it again before each arm)
    if (Test-Path -LiteralPath $Busy) { N "stopped: pilot busy ($Busy) before $tag"; $stoppedBusy = $true; break }
    $dis = @(Get-Disturbers); if ($dis.Count -and -not $Background) { throw "$($dis -join ', ') is running before $tag`: close it (no script does)" }
    # rig audit I2: the lock's time refreshed, its minutes = what is left of the round
    if (-not $Nested -and (Test-Path -LiteralPath $Lock) -and (Get-Content -LiteralPath $Lock -Raw) -eq $lockText) { Set-LockText (Lock-Text $i $roundStart); $lockText = Get-Content -LiteralPath $Lock -Raw }
    $since = Get-Date
    & pwsh -NoProfile -File (Join-Path $T 'prep.ps1') -RunRoot $Root @trackArgs; $pc = $LASTEXITCODE; N "$tag prep exit $pc"
    if ($pc -eq 1) { throw 'the Pimax runtime did not come up' }
    if ($pc -eq 4) { throw 'the headset display stayed asleep after two restarts (prep): no FG flight' }
    if ($pc -eq 2) { N "$tag headset not tracked: flying anyway (the capture layer simulates the head)" }
    $out = Join-Path $Root "runner-$($i + 1).txt"
    & pwsh @(Runner-Args $it (Join-Path $Root 'rig') (Join-Path $Root 'rig-state')) *> $out
    $rc = $LASTEXITCODE
    $crash = @(Get-ChildItem -LiteralPath $SavedLogs -Filter 'dcs.*.crash' -File -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $since })
    # 2026-12-23: DCS removes its .crash file once it is in dcs.log-<stamp>.zip; the runner reads the crash from dcs.log (run.json crashAt)
    $dead = @(Get-ChildItem -Path (Join-Path $Root 'rig\*\run.json') -File -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $since } | ForEach-Object { try { (Get-Content -LiteralPath $_.FullName -Raw | ConvertFrom-Json).crashAt } catch { } } | Where-Object { $_ })[0]
    if ($dead) {
      $z = Join-Path $SavedLogs "dcs.log-$($dead.stamp).zip"
      try { Copy-Item -LiteralPath $z -Destination $Root -Force -ErrorAction Stop; N "$tag`: the crash's $(Split-Path $z -Leaf) is in the round folder" } catch { N "$tag`: the crash's zip was not copied: $_" }
    }
    $results += [pscustomobject]@{ item = $i + 1; scenario = $it.scenario; arms = $it.arms; exit = $rc; crash = $(if ($dead) { "$($dead.module)+$($dead.offset)" } elseif ($crash.Count) { $crash[0].Name }) }
    N "$tag runner exit $rc$(if ($crash.Count) { "; DCS CRASH file $($crash[0].Name)" }) ($out)"
    if ($dead) { throw "CRASH: $($dead.module)+$($dead.offset), $($dead.what), in $tag`: the round stops" }
    if ($crash.Count) { throw "$tag`: DCS crashed: the round stops" }
    if ($rc -ne 0 -and -not $Keep) { throw "$tag failed (runner exit $rc): the round stops (-KeepGoing to go on)" }
  }
} catch { N "round FAILED: $_"; N "at: $($_.ScriptStackTrace -replace "`r?`n", " | ")"; $Script:RoundFailed = $true }
finally {
  if ($results.Count) { [IO.File]::WriteAllText((Join-Path $Root 'items.json'), ($results | ConvertTo-Json), (New-Object Text.UTF8Encoding($false))) }
  # rig audit I6: finish.ps1 stops (exit 1) while DCS runs, so a DCS left by an interrupted item is closed first:
  # CloseMainWindow, 90 s, then ended
  $p = Get-Process DCS -ErrorAction SilentlyContinue | Select-Object -First 1
  if ($p) {
    N "DCS still running at the round's end (pid $($p.Id)): closing it before finish"
    try { [void]$p.CloseMainWindow() } catch { }
    if (-not $p.WaitForExit(90000)) { N 'DCS did not close in 90 s: ended'; try { $p | Stop-Process -Force -Confirm:$false; [void]$p.WaitForExit(15000) } catch { } }
    Start-Sleep 8
  }
  Save-Gpu 'end'
  & pwsh -NoProfile -File (Join-Path $T 'finish.ps1') -RunRoot $Root -RestoreCli $RestoreCli; $fc = $LASTEXITCODE
  N "items: $(($results | ForEach-Object { "$($_.item) exit $($_.exit)" }) -join ', '); not flown: $($items.Count - $results.Count)$(if ($stoppedBusy) { ' (stopped: pilot busy)' })"
  if ($fc -ne 0) {
    # the machine is NOT as found: the lock stays (other agents keep off), with the line that says what to do
    # (without the holder line: a lock written by hand is never stale, so it outlives this process as before)
    if (Test-Path -LiteralPath $Lock) { Set-Content -LiteralPath $Lock -Value @(([string](Get-Content -LiteralPath $Lock -TotalCount 1)), "round interrupted: run finish.ps1 (validation-08\tools\finish.ps1 -RunRoot $Root)") }
    else { Set-Content -LiteralPath $Lock -Value "fg-diag round $Root round interrupted: run finish.ps1 (validation-08\tools\finish.ps1 -RunRoot $Root)" }
    $Script:FinishFailed = $true
    N "finish.ps1 exit ${fc}: NOT restored (the pilot's profile, saver key, Pimax may be as the flight left them); quiet.lock kept: run validation-08\tools\finish.ps1 -RunRoot $Root"
  } else {
    if (-not $Nested -and (Test-Path -LiteralPath $Lock) -and (Get-Content -LiteralPath $Lock -Raw) -eq $lockText) { Remove-Item -LiteralPath $Lock -Force -Confirm:$false; N 'quiet.lock removed' }
    N 'FLIGHT DONE: DCS can be used again'
  }
}
if ($Script:FinishFailed) { exit 4 }   # rig audit I6: the machine was not put back (the lock stays)
if ($Script:RoundFailed) { exit 5 }   # 2026-12-09: a failed round (nothing or not everything flown) is not exit 0
