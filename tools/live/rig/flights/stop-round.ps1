#Requires -Version 7
# stop-round.ps1 (2026-12-15): the pilot takes the PC while a rig flight is running: ends that flight cleanly, at any moment of it.
# It sets artifacts\.lane\pilot-busy.flag (no further start), closes the DCS that the rig started (asks its window to close, ends it after 60 s),
# then waits while the rig sees DCS gone, keeps its logs and puts the PC back as it was (finish.ps1: profile, headset, quiet.lock). A read-out
# that is still running 60 s later is ended: it changes nothing on the PC. The flag is removed at the end, or stays with -KeepFlag.
# A DCS the pilot started is never touched: a rig that still waits for the lane has changed nothing and is just ended, and in a round only a DCS
# whose process id the runner noted is closed. Without a rig flight it does nothing. (The rig's own cleanup closes any DCS: the pilot starts his only
# after this command says that it is done.)
#   pwsh -NoProfile -File stop-round.ps1 [-KeepFlag]
# Exit 0: no flight running, or stopped and put back; 1: not put back, what to do is printed.
# -Night: fly-night-1215.ps1 itself calls it (input, time); that script goes on. Without it the night ends too: it sees the flag, 60 s for it.
# A rig that is still there after 12 minutes hangs: it and its DCS are ended and finish.ps1 is run from here.
# -Round <folder>: only that, for a round whose rig is gone without its FINISH DONE.
# -Open: after a crash or a restart, the one command that cleans up: that for the last round if it is open, then the locks and waiting files whose
# process is gone, then a flag this script left behind (one set with -KeepFlag stays). Changes nothing while a rig, a night or DCS runs.
# Exit 0: nothing open any more; 1: not cleaned up, with the reason. fly-night-1215.ps1 runs it at its start.
param([switch]$KeepFlag, [switch]$Night, [switch]$Open, [int]$GraceSec = 60, [double]$HangMin = 12, [string]$Round = '', [string]$TestRoot = '', [string]$TestDcs = '')   # the last two: tests only
$ErrorActionPreference = 'Stop'
$Root = 'E:\Storage\Code Projects\DCSControl\artifacts'
$Runs = $(if ($TestRoot) { Join-Path $TestRoot 'go\runs' } else { Join-Path $Root 'motion-study\fg-diag\runs' }); $Lane = $(if ($TestRoot) { Join-Path $TestRoot 'lane' } else { Join-Path $Root '.lane' })
$Flag = Join-Path $Lane 'pilot-busy.flag'; $Dcs = $(if ($TestDcs) { $TestDcs } else { 'DCS' })
$GoDir = Split-Path $Runs; $FlyDir = $(if ($TestRoot) { $TestRoot } else { Join-Path $Root 'fable-audit-2026-12-07\live' })
# By the script that the process runs (what follows -File) and its folder, never by a name somewhere in a command line: a test of the rig is none.
function Rig([switch]$All) {
  @(Get-CimInstance Win32_Process -Filter "Name = 'pwsh.exe'" | Where-Object { $_.ProcessId -ne $PID -and $_.CommandLine -match '\s-File\s+(?:"([^"]+)"|(\S+))' -and $_.CommandLine -notmatch '\s-(PreflightOnly|ListOnly|DryRun)\b' -and $(
    $f = ([string]$Matches[1] + [string]$Matches[2]) -replace '/', '\'; $d = Split-Path $f; $n = Split-Path $f -Leaf
    ($d -eq $GoDir -and $n -match '^go-fgdiag(\.next)?\.ps1$') -or ($All -and $d -eq $FlyDir -and $n -match '^fly-[\w-]+\.ps1$' -and $n -notmatch '^fly-night-')) } | Sort-Object CreationDate)
}
# the night script, when the pilot stops the night
function NightRun { @($(if (-not $Night) { Get-CimInstance Win32_Process -Filter "Name = 'pwsh.exe'" | Where-Object { $_.CommandLine -match '\s-File\s+(?:"([^"]+)"|(\S+))' -and $_.CommandLine -notmatch '\s-ListOnly\b' -and (([string]$Matches[1] + [string]$Matches[2]) -replace '/', '\') -like "$FlyDir\fly-night-*.ps1" } })) }
# The DCS that this round's runner started, by the process ids it noted.
function RigDcs($R) {
  $ids = @(Get-ChildItem -LiteralPath (Join-Path $R.FullName 'rig') -Recurse -Filter 'steps.log' -File -ErrorAction SilentlyContinue | ForEach-Object { Select-String -LiteralPath $_.FullName -Pattern 'DCS started pid (\d+)' } | ForEach-Object { [int]$_.Matches[0].Groups[1].Value })
  @(Get-Process $Dcs -ErrorAction SilentlyContinue | Where-Object { $_.Id -in $ids -and $_.StartTime -gt $R.CreationTime })
}
function Restore-Round($R) {
  foreach ($p in RigDcs $R) { $asked[$p.Id] = Get-Date; try { $p | Stop-Process -Force -Confirm:$false; [void]$p.WaitForExit(15000) } catch { } }
  $steps = Join-Path $R.FullName 'steps-agent.log'
  if ((Test-Path -LiteralPath (Join-Path $R.FullName 'as-found.json')) -and (Get-Content -LiteralPath $steps -Raw) -notmatch 'FINISH DONE') {
    # the runner that was ended did not take its own deployment out (finish.ps1 counts on that): the same CLI does it here
    $cli = $(if ((Get-Content -LiteralPath $steps -Raw) -match 'fg-diag round .*\(([A-Z]:\\[^\r\n]+?\.(?:exe|cmd))\)') { $Matches[1] })
    if ($cli -and -not (Get-Process $Dcs -ErrorAction SilentlyContinue)) {
      try {   # whatever happens here, finish.ps1 runs
      $cp = Start-Process $cli -ArgumentList 'restore' -WindowStyle Hidden -PassThru; [void]$cp.Handle
      if ($cp.WaitForExit(120000)) { "the flight's deployment taken out (restore exit $($cp.ExitCode))" } else { 'restore did not end in 2 minutes: ended'; try { $cp.Kill($true) } catch { } }
      } catch { "the flight's deployment is NOT taken out: $($_.Exception.Message)" }
    } else { "the flight's deployment is NOT taken out: $(if ($cli) { 'DCS is running' } else { 'its CLI is not in the log' })" }
    $fin = $(if ($TestRoot) { Join-Path $TestRoot 'v8\tools\finish.ps1' } else { Join-Path $Root 'validation-08\tools\finish.ps1' })
    $fp = Start-Process pwsh -ArgumentList '-NoProfile', '-File', "`"$fin`"", '-RunRoot', "`"$($R.FullName)`"" -WindowStyle Hidden -PassThru; [void]$fp.Handle
    if (-not $fp.WaitForExit(300000)) { 'finish.ps1 did not end in 5 minutes: ended'; try { $fp.Kill($true) } catch { } }
    $ql = Join-Path $Lane 'quiet.lock'; if ((Get-Content -LiteralPath $ql -TotalCount 1 -ErrorAction SilentlyContinue) -match '^fg-diag' -and (Get-Content -LiteralPath $steps -Raw) -match 'FINISH DONE') { Remove-Item -LiteralPath $ql -Force }
  }
}
# The headset as before a night's first round, when no night is left to put it back.
function Restore-Headset {
  $f = Join-Path $FlyDir 'night-headset.json'; if (-not (Test-Path -LiteralPath $f)) { return }
  & pwsh -NoProfile -NonInteractive -File (Join-Path $FlyDir 'headset-back.ps1') -File $f -Dcs $Dcs @(if ($TestRoot) { '-TestLog', (Join-Path $TestRoot 'headset.txt') })
}
$asked = @{}
if ($Round) {
  $rd = Get-Item -LiteralPath $Round; if ((Rig).Count) { 'a rig is running: not without it'; exit 1 }
  Restore-Round $rd; $ok = (Get-Content -LiteralPath (Join-Path $rd.FullName 'steps-agent.log') -Raw) -match 'FINISH DONE'
  "round $($rd.Name): $(if ($ok) { 'put back' } else { 'NOT put back' })"; exit $(if ($ok) { 0 } else { 1 })
}
if ($Open) {
  . (@($env:DCSC_QUIET_LOCK_SCRIPT, "$(Split-Path $Root)\.claude\worktrees\r12-research\scripts\quiet-lock.ps1", "$(Split-Path $Root)\scripts\quiet-lock.ps1") | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -First 1)
  $ql = Join-Path $Lane 'quiet.lock'; $h = Get-QuietLockHolder $ql
  $no = $(if ((Rig -All).Count -or (NightRun).Count) { 'a rig flight or a night is running' } elseif ($h -and (Test-QuietLockHolderAlive $h)) { "the lane is held: $(Get-Content -LiteralPath $ql -TotalCount 1)" })
  if ($no) { "$no`: nothing cleaned up"; exit 1 }
  $rd = Get-ChildItem -LiteralPath $Runs -Directory -ErrorAction SilentlyContinue | Where-Object Name -notmatch '-dry$' | Sort-Object CreationTime | Select-Object -Last 1
  $isOpen = { $rd -and (Test-Path -LiteralPath (Join-Path $rd.FullName 'as-found.json')) -and (Get-Content -LiteralPath (Join-Path $rd.FullName 'steps-agent.log') -Raw -ErrorAction SilentlyContinue) -notmatch 'FINISH DONE' }
  if (& $isOpen) {
    if (@(Get-Process (@($Dcs) + @(if (-not $TestRoot) { 'DcsControl' })) -ErrorAction SilentlyContinue).Count) { "round $($rd.Name) was cut and the PC is not as it was: close DCS and DCS Control first"; exit 1 }
    "round $($rd.Name) was cut: putting the PC back"; Restore-Round $rd
    if (& $isOpen) { "round $($rd.Name): NOT put back, see its steps-agent.log"; exit 1 }; "round $($rd.Name): put back"
  }
  if (-not (Get-Process $Dcs -ErrorAction SilentlyContinue)) { Restore-Headset }
  $had = @(Get-ChildItem -LiteralPath $Lane, (Join-Path $Lane 'shared') -File -ErrorAction SilentlyContinue | Where-Object Name -match '^quiet\.lock|\.(lock|wait)$' | ForEach-Object FullName)
  Invoke-QuietLaneLocked $Lane { [void](Clear-QuietLaneStale $ql) }
  if ((Get-Content -LiteralPath $ql -Raw -ErrorAction SilentlyContinue) -match '^fg-diag|round interrupted') { Remove-Item -LiteralPath $ql -Force }   # a round's own, now put back
  $n = @($had | Where-Object { -not (Test-Path -LiteralPath $_) }).Count; if ($n) { "$n file(s) of dead processes taken out of the lane" }
  if ((Get-Content -LiteralPath $Flag -Raw -ErrorAction SilentlyContinue) -match '^pilot takes the PC \(stop-round(?!.*kept)') { Remove-Item -LiteralPath $Flag -Force; "$Flag of an earlier stop removed" }
  'nothing is open'; exit 0
}
if (-not (Rig -All).Count -and -not (NightRun).Count) { 'no rig flight is running: nothing to stop'; exit 0 }
$had = Test-Path -LiteralPath $Flag; if (-not $had) { Set-Content -LiteralPath $Flag -Value "pilot takes the PC (stop-round.ps1), $(Get-Date -Format 'HH:mm')$(if ($KeepFlag) { ', kept' })" }
$since = Get-Date; $flying = $null
do {
  $said = ''
  while (($go = Rig).Count) {
    $r = Get-ChildItem -LiteralPath $Runs -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -notmatch '-dry$' -and $_.CreationTime -ge $go[0].CreationDate.AddSeconds(-5) } | Sort-Object CreationTime | Select-Object -Last 1
    $asFound = $(if ($r) { Get-Item -LiteralPath (Join-Path $r.FullName 'as-found.json') -ErrorAction SilentlyContinue })
    $taken = $r -and (Get-Content -LiteralPath (Join-Path $r.FullName 'steps-agent.log') -Raw -ErrorAction SilentlyContinue) -match 'quiet: no build or test'
    if ($asFound -or $taken) {
      $flying = $r; if ($said -ne $r.Name) { $said = $r.Name; "stopping round $said" }
      foreach ($p in RigDcs $r) {
        if (-not $asked[$p.Id]) { $asked[$p.Id] = Get-Date; "closing DCS (pid $($p.Id))" }
        if (((Get-Date) - $asked[$p.Id]).TotalSeconds -gt 60) { 'DCS did not close in 60 s: ended'; $asked[$p.Id] = Get-Date; try { $p | Stop-Process -Force -Confirm:$false } catch { } } else { try { [void]$p.CloseMainWindow() } catch { } }
      }
    } elseif (((Get-Date) - $go[0].CreationDate).TotalSeconds -gt 20) {
      'the rig still waits for the lane, nothing is changed yet: ended'; foreach ($g in $go) { Stop-Process -Id $g.ProcessId -Force -Confirm:$false -ErrorAction SilentlyContinue }
    }
    if (((Get-Date) - $since).TotalMinutes -gt $HangMin) {
      "the rig is still running after $HangMin minutes (pid $($go.ProcessId -join ', ')): it hangs, ended"
      foreach ($g in $go) { try { (Get-Process -Id $g.ProcessId -ErrorAction Stop).Kill($true) } catch { } }
      Restore-Round $flying
      if ((Rig).Count) { "the rig could not be ended; $Flag stays"; exit 1 }
    }
    Start-Sleep -Seconds 2
  }
  # its scripts end by themselves, or go on with a read-out; a next round of theirs ends by the flag and is waited for
  $t = Get-Date; while ((Rig -All).Count -and -not (Rig).Count -and ((Get-Date) - $t).TotalSeconds -lt $GraceSec) { Start-Sleep -Seconds 2 }
} while ((Rig).Count)
foreach ($p in Rig -All) {   # what is left is a read-out; the outermost script first, so that it starts nothing more
  $kids = @(Get-CimInstance Win32_Process -Filter "ParentProcessId = $($p.ProcessId)" | Where-Object Name -match '^(py|python)\.exe$')
  foreach ($k in @($p) + $kids + @($kids | ForEach-Object { Get-CimInstance Win32_Process -Filter "ParentProcessId = $($_.ProcessId)" })) { Stop-Process -Id $k.ProcessId -Force -Confirm:$false -ErrorAction SilentlyContinue }
  "read-out ended (pid $($p.ProcessId))"
}
$t = Get-Date; while ((NightRun).Count -and ((Get-Date) - $t).TotalSeconds -lt 60) { Start-Sleep -Seconds 2 }
foreach ($p in NightRun) { Stop-Process -Id $p.ProcessId -Force -Confirm:$false; "the night script did not end by itself: ended (pid $($p.ProcessId)); its quiet.lock is stale, the next script that wants the lane takes it" }
if (-not $Night) { Restore-Headset; $st = Join-Path $FlyDir 'night-state.json'; if (Test-Path -LiteralPath $st) { $j = Get-Content -LiteralPath $st -Raw | ConvertFrom-Json; $j.over = $true; [IO.File]::WriteAllText($st, ($j | ConvertTo-Json -Depth 5)) }   # the pilot took the PC: nothing goes on at a logon
  if (Test-Path -LiteralPath (Join-Path $FlyDir 'night-task.ps1')) { & pwsh -NoProfile -NonInteractive -File (Join-Path $FlyDir 'night-task.ps1') -Remove @(if ($TestRoot) { '-TestLog', (Join-Path $TestRoot 'task.txt') }) } }
$log = $(if ($flying) { Get-Content -LiteralPath (Join-Path $flying.FullName 'steps-agent.log') -Raw -ErrorAction SilentlyContinue } else { '' }); $lock = Join-Path $Lane 'quiet.lock'
$bad = @()
if ($log -match 'quiet: no build or test' -and $log -notmatch 'FINISH DONE') { $bad += "the PC is not as it was: pwsh -NoProfile -File `"$Root\validation-08\tools\finish.ps1`" -RunRoot `"$($flying.FullName)`"" }
if ($flying -and @(Get-Process $Dcs -ErrorAction SilentlyContinue | Where-Object { $asked[$_.Id] }).Count) { $bad += 'DCS is still running' }
if ((Test-Path -LiteralPath $lock) -and (Get-Content -LiteralPath $lock -Raw) -match 'round interrupted') { $bad += "$lock says: $((Get-Content -LiteralPath $lock) -join ' / ')" }
if ($bad.Count) { $bad; "$Flag stays"; exit 1 }
if (-not $KeepFlag -and -not $had) { Remove-Item -LiteralPath $Flag -Force }
"stopped in $([int]((Get-Date) - $since).TotalSeconds) s: $(if ($flying) { 'DCS closed, ' })the PC as it was$(if (Test-Path -LiteralPath $Flag) { "; $Flag stays (no flight until it is removed)" })"
exit 0
