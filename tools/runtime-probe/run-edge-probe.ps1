#Requires -Version 7
# Does the Pimax compositor take a picture that is wider than the display and handed over turned (EDGE.md)? Starts Pimax if
# it is not running, keeps the headset awake, runs probe_run --edge, reads its captures with probe_edge, prints PASS, FAIL
# or NO VERDICT for each point, and ALWAYS puts back what it changed: screen saver, mirror keys, Pimax closed if it was.
# Needs: the headset on its stand in a LIT room, DCS closed, tools\runtime-probe built (build.bat). About a minute, and one
# more where Pimax has to start first.
#   pwsh -NoProfile -File tools\runtime-probe\run-edge-probe.ps1 [-Wait <seconds>] [-KeepPimax] [-NoLock] [-OutRoot <dir>]
# -Wait: how long the headset may take to show the picture (default 60: Pimax shows notices of its own at first).
# -NoLock: does not ask for the machine's quiet lock (scripts\quiet-lock.ps1); the times may then meet a build.
# -StandIn: for test-edge-probe.ps1: the stand-in runtime of bin\fake, nothing of Pimax started, read or changed.
# Exit code: 0 every point passes, 1 one fails, 2 no verdict (the last lines say why).
param([int]$Wait = 60, [switch]$KeepPimax, [switch]$NoLock, [switch]$StandIn, [string]$OutRoot)
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$bin = Join-Path $PSScriptRoot 'bin'
if (-not $OutRoot) { $OutRoot = Join-Path $repo 'artifacts\runtime-probe\edge' }
$out = Join-Path $OutRoot (Get-Date -Format 'yyyyMMdd-HHmmss')
$ctl = Join-Path $bin 'pimax_ctl.exe'; $cfg = Join-Path $bin 'pvr_cfg.exe'; $saverKey = 'runtime_screen_off_timeout_second'
$probe = if ($StandIn) { Join-Path $bin 'fake\probe_run.exe' } else { Join-Path $bin 'probe_run.exe' }
foreach ($exe in $probe, $ctl, $cfg, (Join-Path $bin 'probe_edge.exe')) { if (-not (Test-Path -LiteralPath $exe)) { Write-Output "NO VERDICT: $exe is missing: run tools\runtime-probe\build.bat"; exit 2 } }
if (-not $StandIn -and (Get-Process DCS -ErrorAction SilentlyContinue)) { Write-Output 'NO VERDICT: DCS is running, the probe does not run beside it'; exit 2 }
New-Item -ItemType Directory -Force $out | Out-Null
function Say([string]$m) { $line = "$(Get-Date -Format 'HH:mm:ss') $m"; Add-Content -LiteralPath (Join-Path $out 'runner.log') $line; Write-Host $line }

function Invoke-Elevated([string]$Command) { # only an elevated shell may start and stop the service
  $p = Start-Process pwsh -Verb RunAs -WindowStyle Hidden -PassThru -ArgumentList '-NoProfile', '-Command', $Command
  $p.WaitForExit(60000) | Out-Null
}
function Get-Setting([string]$Key) { [int](& $ctl get $Key | Select-Object -Last 1) }
function Get-PimaxLog { Get-ChildItem "$env:LOCALAPPDATA\Pimax\runtime\pvr_srv_log_*.txt" -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1 }
# Whether the display is on, from the last line about it that Pimax wrote after a moment: $true, $false, or $null without one.
function Test-DisplayAwake([string]$LogPath, [datetime]$After) {
  $stream = [IO.File]::Open($LogPath, 'Open', 'Read', 'ReadWrite,Delete')
  try { $text = [IO.StreamReader]::new($stream).ReadToEnd() } finally { $stream.Dispose() }
  $awake = $null
  foreach ($m in [regex]::Matches($text, '(?m)^\[(\d\d-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3})\][^\n]*m_screen_state: (\d)')) {
    if ([datetime]::ParseExact($m.Groups[1].Value, 'yy-MM-dd HH:mm:ss.fff', [cultureinfo]::InvariantCulture) -ge $After) { $awake = $m.Groups[2].Value -eq '1' }
  }
  $awake
}
# A display that sleeps does not wake for the screen saver's new setting, only for Pimax Play's own "restart headset".
function Restart-Headset {
  $at = Get-Date; $said = "$(& $ctl reboot | Select-Object -Last 1)"; Say "the display sleeps: headset restart: $said"
  if ($said -match 'rc 106') { Start-Sleep 10; $at = Get-Date; Say "once more: $(& $ctl reboot | Select-Object -Last 1)" }
  Start-Sleep 20
  while (((Get-Date) - $at).TotalSeconds -lt 150) { $log = Get-PimaxLog; if ($log -and (Test-DisplayAwake $log.FullName $at)) { Say 'the display is on again'; return }; Start-Sleep 3 }
  Say 'no sign of the display within 150 s; trying all the same'
}
function Invoke-Probe {
  $list = @("`"$out`"", '--edge', '--wait', "$Wait"); if ($StandIn) { $list += '--quick', '--runtime', "`"$(Join-Path $bin 'fake\LibPVRClient64.dll')`"" }
  Get-ChildItem -LiteralPath $out | Where-Object Name -Match '^(case|timing_)' | Remove-Item -Confirm:$false
  $p = Start-Process -FilePath $probe -ArgumentList $list -WorkingDirectory $out -PassThru -WindowStyle Hidden
  if ($p.WaitForExit(300000)) { return $p.ExitCode }
  $p | Stop-Process -Force -Confirm:$false; 98
}
$why = @{
  2 = 'the session failed (probe_run.log says where)'; 3 = 'the headset is not tracked: light the room and leave its cameras a clear view'
  4 = 'the compositor''s mirror did not show the picture (not_our_picture.png is what it showed)'; 5 = 'the runtime refused every session'
  6 = 'the headset''s display sleeps, also after a restart'; 98 = 'the probe did not end within five minutes'
}

$programs = 'PimaxClient', 'pi_server', 'pi_overlay', 'pi_vst', 'PiPlayService', 'PiPlatformService_64'
$verdict = 2; $saver = $null; $started = $false; $locked = $false; $code = -1
try {
  if (-not $StandIn) {
    if (-not $NoLock) { . (Join-Path $repo 'scripts\quiet-lock.ps1'); $locked = Enter-QuietLock 'edge probe on the headset' 'edge-probe' -ExpectedMinutes 3 -TimeoutSec 900 }
    $started = -not (Get-Process pi_server -ErrorAction SilentlyContinue)
    if ((Get-Service PiServiceLauncher).Status -ne 'Running') { Say 'starting the PiServiceLauncher service'; Invoke-Elevated 'Start-Service PiServiceLauncher' }
    if (-not (Get-Process PimaxClient -ErrorAction SilentlyContinue)) { Say 'starting Pimax Client'; Start-Process 'C:\Program Files\Pimax\PimaxClient\pimaxui\PimaxClient.exe' -WindowStyle Minimized }
    $t0 = Get-Date
    while (-not (Get-Process pi_server -ErrorAction SilentlyContinue)) { if (((Get-Date) - $t0).TotalSeconds -gt 120) { throw 'pi_server did not start' }; Start-Sleep 2 }
    if ($started) { Start-Sleep 15 }
    $saver = Get-Setting $saverKey; & $ctl set $saverKey 0 | Out-Null
    Say "headset screen saver: $saver s, now $(Get-Setting $saverKey)"
  }
  $restarts = 0; $untracked = 0; $failed = 0; $pause = $StandIn ? 1 : 15
  for ($attempt = 1; $attempt -le ($StandIn ? 3 : 20); $attempt++) {
    Say "probe, attempt $attempt"
    $code = Invoke-Probe; Say "probe exit code $code"
    if ($code -eq 5) { Say "the runtime takes no session yet: again in $pause s"; Start-Sleep $pause; continue }
    if ($code -eq 3 -and $untracked++ -lt 1) { Say 'not tracked yet: once more'; continue }
    if ($code -eq 2 -and $failed++ -lt 1) { Start-Sleep $pause; continue }
    if ($code -eq 6 -and $restarts++ -lt 1 -and -not $StandIn) { Restart-Headset; continue }
    break
  }
  if ($code -eq 0) {
    Write-Host ''; & (Join-Path $bin 'probe_edge.exe') $out | Tee-Object -Variable lines | Write-Host; $verdict = $LASTEXITCODE
    $lines | Add-Content -LiteralPath (Join-Path $out 'runner.log')
  } else { Say "The soft rim: NO VERDICT: $($why[$code] ?? "the probe ended with code $code")" }
} catch { Say "The soft rim: NO VERDICT: $_" }
finally {
  if (-not $StandIn) {
    $log = Get-PimaxLog; if ($log -and $code -ge 0) { Copy-Item -LiteralPath $log.FullName (Join-Path $out 'pvr_srv_log.txt') }
    if ($null -ne $saver) {
      & $ctl set $saverKey $saver | Out-Null; Say "headset screen saver back to $(Get-Setting $saverKey) s"
      # The probe puts its mirror keys back itself; one that was stopped or crashed could not.
      if ($code -notin 0, 2, 3, 4, 5, 6) { foreach ($key in 'enable_undistorted_mirror', 'enable_screen_mirror') { & $cfg set $key -1 | Out-Null }; Say 'the compositor''s mirror keys set back to unset' }
    }
    if ($started -and -not $KeepPimax) {
      # The service starts the others again: it goes first. Its start type stays Automatic.
      Invoke-Elevated 'Stop-Service PiServiceLauncher -Force'
      for ($i = 0; $i -lt 3; $i++) { Get-Process -Name $programs -ErrorAction SilentlyContinue | Stop-Process -Force -Confirm:$false -ErrorAction SilentlyContinue; Start-Sleep 3 }
      Say "Pimax closed: service PiServiceLauncher $((Get-Service PiServiceLauncher).Status) until Windows starts again, still running: $(@(Get-Process -Name $programs -ErrorAction SilentlyContinue).Count)"
    } else { Say 'Pimax left running' }
    if ($locked) { Exit-QuietLock 'edge-probe' | Out-Null }
  }
  Say "captures and report: $out"
}
exit $verdict
