#Requires -Version 7
# headset-back.ps1 (2026-12-16): the headset as it was before a night's first round. go-fgdiag.ps1 left the true state in -File (DCSC_HEADSET_FILE) and keeps the headset awake
# between the rounds; this puts back the screen-off key (180 when none could be read, as finish.ps1), the Pimax client and the service, and removes the file.
# fly-night-1215.ps1 calls it at its end and after a part that failed, stop-round.ps1 when no night is left to do it. Exit 0: put back, or nothing to do; 1: DCS runs, or it did not work.
#   pwsh -NoProfile -File headset-back.ps1 [-File <json>]
param([string]$File = (Join-Path $PSScriptRoot 'night-headset.json'), [string]$Dcs = 'DCS', [string]$TestLog = '')   # -TestLog: what it would do goes there, nothing is touched
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $File)) { 'the headset: nothing to put back'; exit 0 }
if (Get-Process $Dcs -ErrorAction SilentlyContinue) { 'the headset: DCS is running, not touched'; exit 1 }
$h = Get-Content -LiteralPath $File -Raw | ConvertFrom-Json
$key = $(if ([string]$h.screenSaverKey -match '^\d+$') { [string]$h.screenSaverKey } else { '180' })
$off = $h.piServiceLauncher -ne 'Running' -and -not $h.pimaxClient
if ($TestLog) { Add-Content -LiteralPath $TestLog "key $key$(if ($off) { ', Pimax off' } elseif (-not $h.pimaxClient) { ', client closed' })" }
else {
  $c = 'E:\Storage\Code Projects\DCSControl\tools\runtime-probe\bin\pimax_ctl.exe'
  if (Get-Process pi_server -ErrorAction SilentlyContinue) {
    & $c set runtime_screen_off_timeout_second $key 2>&1 | Out-Null; $now = ((& $c get runtime_screen_off_timeout_second 2>&1 | Select-Object -Last 1) | Out-String).Trim()
    if ($now -ne $key) { "the headset: screen-off key is '$now', wanted $key"; exit 1 }
  }
  if ($off) {   # as finish.ps1 does it
    $f = Join-Path $env:TEMP 'pimax-off-v8.ps1'; Set-Content $f "Stop-Service PiServiceLauncher -Force`nGet-Process PiPlayService,PiPlatformService_64,pi_server,pi_overlay,pi_vst,PimaxClient -ErrorAction SilentlyContinue | Stop-Process -Force"
    $p = Start-Process pwsh -Verb RunAs -ArgumentList '-NoProfile', '-WindowStyle', 'Hidden', '-File', $f -PassThru -WindowStyle Hidden; [void]$p.WaitForExit(60000); Start-Sleep 3
    if ((Get-Service PiServiceLauncher).Status -eq 'Running') { 'the headset: the Pimax service did not stop'; exit 1 }
  } elseif (-not $h.pimaxClient) { Get-Process PimaxClient -ErrorAction SilentlyContinue | ForEach-Object { try { [void]$_.CloseMainWindow(); if (-not $_.WaitForExit(15000)) { $_ | Stop-Process -Force -Confirm:$false } } catch { } } }
}
Remove-Item -LiteralPath $File -Force
"the headset is as it was: screen-off key $key$(if ($off) { ', Pimax off' } elseif (-not $h.pimaxClient) { ', client closed' })"
exit 0
