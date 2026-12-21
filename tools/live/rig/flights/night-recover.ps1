#Requires -Version 7
# night-recover.ps1 (2026-12-16): what the task of night-task.ps1 runs at the sign-in after a crash in a night of flights. No Claude is needed for any of it. In this order:
#   1. nothing to do (no open night in night-state.json, or the night still runs): removes the task, or leaves the running night alone
#   2. waits for the desktop; saves the dump, the logs of the cut round, DCS, the module and the night, and the events to artifacts\bsod-<date>
#   3. stop-round.ps1 -Open: the cut round, the headset, the locks, the flag
#   4. ten minutes of watching: the Pimax runtime (if it starts with Windows: it has to be up 2 minutes, or DCS comes up in 2D; if not, prep.ps1 of the next round
#      starts it and waits until the headset is tracked), the pilot's input, his programs
#   5. the night goes on ONCE (fly-night-1215.ps1 -Resume -Acknowledge): the parts not done, the cut one last, the same end. Or it is over, with the reason:
#      a second crash; no blue screen and no power cut in the event log (somebody restarted the PC); more than 60 minutes since the crash; a sign-in by hand or input
#      since (somebody is here); DCS, a game, TobiiGameHub or a TeamViewer session runs; the clean-up failed; the night's end is less than 30 minutes away
# What happened stands at the end of the night's own .md. No setting of Windows is changed; whether sign-in is automatic is only read.
#   pwsh -NoProfile -File night-recover.ps1
param([string]$TestRoot = '', [double]$TestMinute = 60)   # tests only: facts.json holds what Windows would say
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot; $Art = 'E:\Storage\Code Projects\DCSControl\artifacts'
. (Join-Path $Live 'candidate.ps1'); . (Join-Path $Live 'night-lib.ps1')
$At = { param($n, $real) if ($TestRoot) { Join-Path $TestRoot $n } else { $real } }
$State = Join-Path $Live 'night-state.json'; $Flag = & $At 'lane\pilot-busy.flag' (Join-Path $Art '.lane\pilot-busy.flag'); $Runs = & $At 'go\runs' (Join-Path $Art 'motion-study\fg-diag\runs')
$Dcs = $(if ($TestRoot) { 'NightTestDcs' } else { 'DCS' }); $Facts = $(if ($TestRoot) { Get-Content -LiteralPath (Join-Path $TestRoot 'facts.json') -Raw | ConvertFrom-Json })
function Task-Off { $a = @('-Remove'); if ($TestRoot) { $a += '-TestLog', (Join-Path $TestRoot 'task.txt') }; & pwsh -NoProfile -NonInteractive -File (Join-Path $Live 'night-task.ps1') @a }
$s = $(try { Get-Content -LiteralPath $State -Raw | ConvertFrom-Json } catch { })
if (-not $s -or $s.over) { 'no open night'; Task-Off; exit 0 }
$p = Get-Process -Id ([int]$s.pid) -ErrorAction SilentlyContinue; if ($p -and [Math]::Abs(($p.StartTime - [datetime]$s.started).TotalSeconds) -lt 2) { 'the night is running'; exit 0 }
$said = [Collections.Generic.List[string]]::new()
function Say([string]$T) {
  $said.Add($T); Write-Host $T; if (-not $s.summary) { return }
  if ($said.Count -eq 1) { Add-Content -LiteralPath $s.summary "`n## Recovery, $((Get-Date).ToString('yyyy-MM-dd HH:mm'))`n" -Encoding utf8 }; Add-Content -LiteralPath $s.summary "- $((Get-Date).ToString('HH:mm:ss')) $T" -Encoding utf8
}
function Save-State { $b = [Text.Encoding]::UTF8.GetBytes(($s | ConvertTo-Json -Depth 5)); $fs = [IO.FileStream]::new("$State.tmp", 'Create', 'Write', 'None', 4096, [IO.FileOptions]::WriteThrough); try { $fs.Write($b, 0, $b.Length); $fs.Flush($true) } finally { $fs.Dispose() }; [IO.File]::Move("$State.tmp", $State, $true) }
function Over([string]$Why) { $s.over = $true; Save-State; Say "The night does not go on: $Why."; Task-Off; exit 2 }

$s.crashes = [int]$s.crashes + 1; Save-State   # first of all: whatever happens from here on, the next sign-in is the second one
try {
  $boot = $(if ($Facts) { [datetime]$Facts.boot } else { (Get-CimInstance Win32_OperatingSystem).LastBootUpTime })
  if (-not $TestRoot) { for ($i = 0; $i -lt 60 -and -not (Get-Process explorer -ErrorAction SilentlyContinue); $i++) { Start-Sleep 5 }; Start-Sleep 20 }
  $ev = @(); try { $ev = @(Get-BadEvents ([datetime]$s.at) $(if ($TestRoot) { Join-Path $TestRoot 'events.txt' } else { '' }) | Where-Object { $_ }) } catch { Say "the event log cannot be read: $($_.Exception.Message)" }
  $crash = @($ev | Where-Object { $_ -match 'blue screen|restart without a shutdown' })
  # the last sign of life before the restart: the night's files, the cut round, the last event before the boot
  $rd = Get-ChildItem -LiteralPath $Runs -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -notmatch '-dry$' -and $_.CreationTime -ge [datetime]$s.begin } | Sort-Object CreationTime | Select-Object -Last 1
  $life = @([datetime]$s.at)
  if ($Facts) { $life += [datetime]$Facts.lastLife } else {
    $life += @(Get-ChildItem -LiteralPath $Live -Filter "$([IO.Path]::GetFileNameWithoutExtension([string]$s.summary)).*" -File | ForEach-Object LastWriteTime) + @(if ($rd) { Get-ChildItem -LiteralPath $rd.FullName -Recurse -File | ForEach-Object LastWriteTime })
    try { $life += (Get-WinEvent -FilterHashtable @{ LogName = 'System'; EndTime = $boot.AddSeconds(-1) } -MaxEvents 1 -ErrorAction Stop).TimeCreated } catch { } }
  $last = @($life | Where-Object { $_ -lt $boot } | Sort-Object | Select-Object -Last 1)[0]; if (-not $last) { $last = [datetime]$s.at }
  Say "Last sign of life $($last.ToString('dd.MM. HH:mm:ss')), Windows started $($boot.ToString('dd.MM. HH:mm:ss')), during $(if ($s.flying) { $s.flying } else { 'no flight' }). Events: $(if ($ev.Count) { $ev -join '; ' } else { 'none' })."

  # ---- the dump and the logs
  $dir = Join-Path (& $At '' $Art) "bsod-$($last.ToString('yyyy-MM-dd'))"; $dir = Join-Path $dir "night-$($last.ToString('HHmm'))"; New-Item -ItemType Directory -Force $dir | Out-Null; $miss = [Collections.Generic.List[string]]::new()
  function Keep([string]$From, [string]$To) { try { $t = Join-Path $dir $To; New-Item -ItemType Directory -Force (Split-Path $t) | Out-Null; Copy-Item -LiteralPath $From -Destination $t -Force -ErrorAction Stop } catch { $miss.Add("$(Split-Path $From -Leaf): $($_.Exception.Message)") } }
  function Keep-Dump {
    $md = & $At 'Minidump' (Join-Path $env:SystemRoot 'Minidump')
    try { foreach ($f in Get-ChildItem -LiteralPath $md -Filter '*.dmp' -File -ErrorAction Stop | Where-Object LastWriteTime -gt $last.AddMinutes(-5)) { if (-not (Test-Path -LiteralPath (Join-Path $dir $f.Name))) { Keep $f.FullName $f.Name } } } catch { $miss.Add("$md cannot be read without higher rights: copy the dump by hand") }
  }
  Keep-Dump; $full = Join-Path $env:SystemRoot 'MEMORY.DMP'; if (-not $TestRoot -and (Test-Path -LiteralPath $full)) { Set-Content -LiteralPath (Join-Path $dir 'memory-dmp.txt') "$full, left where it is" }
  foreach ($f in Get-ChildItem -LiteralPath $Live -Filter "$([IO.Path]::GetFileNameWithoutExtension([string]$s.summary)).*" -File) { Keep $f.FullName "night\$($f.Name)" }; Keep $State 'night\night-state.json'
  if ($rd) { foreach ($f in Get-ChildItem -LiteralPath $rd.FullName -Recurse -File | Where-Object Length -lt 20MB) { Keep $f.FullName "round\$($f.FullName.Substring($rd.FullName.Length + 1))" } }
  $sg = & $At 'saved' (Join-Path $env:USERPROFILE 'Saved Games\DCS')
  foreach ($f in @('Logs\dcs.log', 'Logs\dcs.log.old', 'Scripts\DcsQvCull\DcsQvCull.log')) { $x = Join-Path $sg $f; if ((Test-Path -LiteralPath $x) -and (Get-Item -LiteralPath $x).Length -lt 200MB) { Keep $x (Split-Path $f -Leaf) } }
  if (-not $TestRoot) { try { Get-WinEvent -FilterHashtable @{ LogName = 'System'; StartTime = $last.AddMinutes(-30) } -ErrorAction Stop | Sort-Object TimeCreated | ForEach-Object { "$($_.TimeCreated.ToString('o')) $($_.LevelDisplayName) $($_.ProviderName) $($_.Id) $(([string]$_.Message) -replace '\s+', ' ')" } | Set-Content -LiteralPath (Join-Path $dir 'system-events.txt') } catch { $miss.Add('system events') } }

  # ---- the PC as it was
  $a = @('-NoProfile', '-NonInteractive', '-File', (Join-Path $Live 'stop-round.ps1'), '-Open'); if ($TestRoot) { $a += '-TestRoot', $TestRoot, '-TestDcs', $Dcs }
  $o = @(& pwsh @a 2>&1 | ForEach-Object { "$_" } | Where-Object { $_.Trim() }); $clean = -not $LASTEXITCODE; Say "Cleaned up: $($o -join ' / ')."
  $dumps = { Keep-Dump; $n = @(Get-ChildItem -LiteralPath $dir -Filter '*.dmp' -File).Count; "Saved to ${dir}: $n dump(s) and the logs$(if ($miss.Count) { "; not saved: $(@($miss | Sort-Object -Unique) -join '; ')" })." }

  # ---- on or not
  $auto = $(if ($Facts) { [bool]$Facts.autoSignIn } else { [string](Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon' -Name AutoAdminLogon -ErrorAction SilentlyContinue).AutoAdminLogon -eq '1' })
  $here = { $d = @(Get-Disturbers); $g = @(if ($TestRoot) { Get-Content -LiteralPath (Join-Path $TestRoot 'games.txt') -ErrorAction SilentlyContinue } else { Get-Games }); $d + $g + @(if (Get-Process $Dcs -ErrorAction SilentlyContinue) { 'DCS' }) }
  $why = $(if ([int]$s.crashes -gt 1) { 'it is the second crash of this night' } elseif ($boot -le [datetime]$s.at) { 'the PC was not restarted, the night''s script ended by itself' }
    elseif (-not $crash.Count) { 'the event log has no blue screen and no power cut: somebody restarted the PC' } elseif (-not $clean) { "not cleaned up: $($o[-1])" }
    elseif (((Get-Date) - $last).TotalMinutes -gt 60) { "$([int]((Get-Date) - $last).TotalMinutes) minutes since the crash, more than 60" } elseif (-not $auto) { 'the sign-in was by hand: somebody is at the PC' }
    elseif (([datetime]$s.end - (Get-Date)).TotalMinutes -lt 30) { "its end ($(([datetime]$s.end).ToString('HH:mm'))) is too near" })
  if ($why) { Say (& $dumps); Over $why }
  $pi = $(if ($TestRoot) { 'off' } elseif ((Get-Service PiServiceLauncher -ErrorAction SilentlyContinue).StartType -eq 'Automatic') { 'auto' } else { 'off' })
  if (-not $TestRoot -and -not [NightInput]::Start()) { Say (& $dumps); Over 'user input cannot be listened to' }
  $t0 = Get-Date; $up = $null; $inputAt = { if ($TestRoot) { $x = Get-Content -LiteralPath (Join-Path $TestRoot 'input.txt') -Raw -ErrorAction SilentlyContinue; if ($x) { [datetime]$x.Trim() } else { [datetime]::MinValue } } else { (Get-Date).AddMilliseconds([NightInput]::LastReal() - [Environment]::TickCount64) } }
  while ($true) {
    $min = ((Get-Date) - $t0).TotalSeconds / $TestMinute
    $b = @(& $here); if ($b.Count) { Say (& $dumps); Over "$(@($b | Sort-Object -Unique) -join ', ') is running (no script closes it)" }
    if ((& $inputAt) -gt $t0.AddSeconds(1)) { Say (& $dumps); Over 'somebody is at the PC (input)' }
    if (Test-Path -LiteralPath $Flag) { Say (& $dumps); Over 'pilot-busy.flag: the pilot uses the PC' }
    if ($pi -eq 'auto') { if (-not (Get-Process pi_server -ErrorAction SilentlyContinue)) { $up = $null } elseif (-not $up) { $up = Get-Date } }
    if ($min -ge 10.2 -and ($pi -eq 'off' -or ($up -and ((Get-Date) - $up).TotalMinutes -ge 2))) { break }
    if ($min -ge 20) { Say (& $dumps); Over 'the Pimax runtime does not stay up' }
    Start-Sleep -Milliseconds ([int](1000 * [Math]::Min(5, $TestMinute / 10)))
  }
  Say (& $dumps)
  Say "The first crash of this night counts as seen. Pimax: $(if ($pi -eq 'auto') { 'the runtime is up' } else { 'off, the next round starts it and waits for the headset' }). The night goes on once, until $(([datetime]$s.end).ToString('HH:mm')), what was cut last. Its own summary: night-1215-<now>.md."
} catch { $e = "$($_.Exception.Message) at line $($_.InvocationInfo.ScriptLineNumber)"; $s.over = $true; Save-State; Say "The night does not go on: the recovery failed: $e."; Task-Off; exit 1 }
$a = @('-NoProfile', '-NonInteractive', '-File', (Join-Path $Live 'fly-night-1215.ps1'), '-Res', $s.res, '-ResCommit', $s.resCommit, '-R12k', $s.r12k, '-R12kCommit', $s.r12kCommit, '-Resume', '-Acknowledge'); if ($TestRoot) { $a += '-TestRoot', $TestRoot, '-TestMinute', "$TestMinute" }
& pwsh @a; $c = $LASTEXITCODE
$n = $(try { Get-Content -LiteralPath $State -Raw | ConvertFrom-Json } catch { }); if ($n -and -not $n.over) { $n.over = $true; $s = $n; Save-State }   # it did not start
Say "The night that went on ended with exit $c."; Task-Off
exit $c
