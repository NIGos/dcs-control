#Requires -Version 7
# validation-08: Pimax on (service elevated + client minimised), screen-saver key 0, wait for tracking up to -TrackSec.
# Round 4: then the headset is restarted with Pimax Play's own 'restart headset' (pimax_reboot.exe; never pimax_ctl reboot)
# and the display must be awake (exit 4 otherwise). Exit 0 tracked, 2 not
# tracked in time (the FG and audio flights fly anyway: the capture layer's simulated head does not need tracking),
# 1 the runtime did not come up.
param([Parameter(Mandatory)][string]$RunRoot, [int]$TrackSec = 240, [int]$StableSec = 60)
function N($s) { $l = "{0:HH:mm:ss} {1}" -f (Get-Date), $s; Add-Content (Join-Path $RunRoot 'steps-agent.log') $l; $l }
$c = 'E:\Storage\Code Projects\DCSControl\tools\runtime-probe\bin\pimax_ctl.exe'
if ((Get-Service PiServiceLauncher).Status -ne 'Running') {
  $f = Join-Path $env:TEMP 'pimax-on-v8.ps1'; Set-Content $f 'Start-Service PiServiceLauncher'
  Start-Process pwsh -Verb RunAs -ArgumentList '-NoProfile', '-WindowStyle', 'Hidden', '-File', $f -Wait -WindowStyle Hidden
}
N "PiServiceLauncher $((Get-Service PiServiceLauncher).Status) $((Get-Service PiServiceLauncher).StartType)"
$t0 = Get-Date
# rig audit 2026-12-08 M4: prep-started-pimaxclient.txt says prep started the client (finish.ps1 closes it only then)
if (-not (Get-Process PimaxClient -ErrorAction SilentlyContinue)) { Start-Process 'C:\Program Files\Pimax\PimaxClient\pimaxui\PimaxClient.exe' -WindowStyle Minimized; Set-Content -LiteralPath (Join-Path $RunRoot 'prep-started-pimaxclient.txt') -Value ((Get-Date).ToString('o')); N 'PimaxClient started (minimized)' }
while (-not (Get-Process pi_server -ErrorAction SilentlyContinue)) { if (((Get-Date) - $t0).TotalSeconds -gt 180) { N 'pi_server did not start'; exit 1 }; Start-Sleep 3 }
Start-Sleep 10
$v = (& $c get runtime_screen_off_timeout_second 2>&1 | Select-Object -Last 1 | Out-String).Trim(); N "saver key as found after power-on: $v"
& $c set runtime_screen_off_timeout_second 0 2>&1 | Out-Null; N "saver key now: $((& $c get runtime_screen_off_timeout_second 2>&1 | Select-Object -Last 1 | Out-String).Trim())"
# round 4 (round 3: the display slept at 11:55:08, 1 s BEFORE the saver key went to 0, and a sleeping display does not
# wake for the new timeout: the session stayed VISIBLE, DCS at 6.4 fps): restart the headset (Pimax Play's "restart
# headset", artifacts\overnight\pimax_reboot.exe = PiService_RebootHmd; memory unattended-vr-headset-awake), wait 90 s,
# one more restart when the call answers 106 or the display is not awake; awake = the Pimax log's latest
# "m_screen_state: 1" written after the restart. Exit 4 when it stays asleep (FG and audio flights need FOCUSED).
$rbExe = 'E:\Storage\Code Projects\DCSControl\artifacts\overnight\pimax_reboot.exe'
function Get-ScreenState([datetime]$After) {
  $lf = Get-ChildItem "$env:LOCALAPPDATA\Pimax\runtime\pvr_srv_log_*.txt" -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
  if (-not $lf) { return $null }
  $fs = [IO.File]::Open($lf.FullName, 'Open', 'Read', 'ReadWrite,Delete'); $txt = (New-Object IO.StreamReader($fs)).ReadToEnd(); $fs.Dispose()
  $last = $null
  foreach ($m in [regex]::Matches($txt, '(?m)^\[(\d\d-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3})\][^\n]*m_screen_state: (\d)')) {
    $t = [datetime]::ParseExact($m.Groups[1].Value, 'yy-MM-dd HH:mm:ss.fff', [Globalization.CultureInfo]::InvariantCulture)
    if ($t -ge $After) { $last = [pscustomobject]@{ t = $t; state = [int]$m.Groups[2].Value } }
  }
  $last
}
function Restart-Headset {
  $o = (& $rbExe 2>&1 | Out-String).Trim(); $code = [regex]::Match($o, 'RebootHmd -> (-?\d+)').Groups[1].Value
  N "headset restart (pimax_reboot.exe): $($o -replace "`r?`n", ' | ')"; $code
}
$awake = $false
# 2026-12-06: no restart when the display is already awake (its latest m_screen_state line, any time, is 1) and the saver
# key is 0 now: the next flight of a round finds the headset as the last one left it. Then no fixed 90 s: poll from
# 20 s after the restart (awake came 20-49 s after it in the December rounds) up to the old 150 s.
$now = Get-ScreenState ([datetime]::MinValue); $key = (& $c get runtime_screen_off_timeout_second 2>&1 | Select-Object -Last 1 | Out-String).Trim()
if ($now -and $now.state -eq 1 -and $key -eq '0') { $awake = $true; $s = $now; N "display already awake (m_screen_state 1 at $($now.t.ToString('HH:mm:ss')), saver key 0): no headset restart" }
for ($try = 1; $try -le 2 -and -not $awake; $try++) {
  $rbAt = Get-Date; $code = Restart-Headset
  if ($code -eq '106') { Start-Sleep 10; $rbAt = Get-Date; $code = Restart-Headset }
  Start-Sleep 20
  $tw = Get-Date
  while (((Get-Date) - $tw).TotalSeconds -lt 130) { $s = Get-ScreenState $rbAt; if ($s -and $s.state -eq 1) { $awake = $true; break }; Start-Sleep 3 }
  N "display after restart $try`: $(if ($awake) { "awake (m_screen_state 1 at $($s.t.ToString('HH:mm:ss')))" } else { "NOT awake ($(if ($s) { "m_screen_state $($s.state) at $($s.t.ToString('HH:mm:ss'))" } else { 'no m_screen_state line since the restart' }))" })"
}
if (-not $awake) { N 'headset display asleep after two restarts: no FG / audio flight (they need the session FOCUSED)'; exit 4 }
Set-Content (Join-Path $RunRoot 'display-awake.txt') ((Get-Date).ToString('o'))
$t0 = Get-Date

# round 3: "tracked" = tracking.ps1 stable over the prep window (round 2 read a line written before the round and the
# headset went untracked 2 min later): the state at the window's start and every line inside it say flags 0 for at
# least -StableSec; the first moment is written to <RunRoot>\tracking-prep.json for go-v8's regression choice
$tr = Join-Path $PSScriptRoot 'tracking.ps1'; $since = Get-Date; $j = $null
while (((Get-Date) - $t0).TotalSeconds -lt $TrackSec) {
  $o = & pwsh -NoProfile -File $tr -Since $since.ToString('o') -MinSec $StableSec 2>&1 | Out-String; $rc = $LASTEXITCODE
  $j = $(try { $o | ConvertFrom-Json } catch { $null })
  if ($rc -eq 0) { Set-Content (Join-Path $RunRoot 'tracking-prep.json') $o.Trim(); N "TRACKED and stable for $($j.trackedSeconds) s since $($since.ToString('HH:mm:ss'))"; exit 0 }
  if ($j -and $j.lostEvents) { $since = Get-Date }      # lost inside the window: start the window again
  Start-Sleep 5
}
if ($j) { Set-Content (Join-Path $RunRoot 'tracking-prep.json') ($j | ConvertTo-Json -Compress) }
N "NOT tracked stably within $TrackSec s ($(if ($j) { "start flags $($j.startFlags), last $($j.lastFlags), lost $($j.lostEvents), tracked $($j.trackedSeconds) s" } else { 'no slam line' }))"; exit 2