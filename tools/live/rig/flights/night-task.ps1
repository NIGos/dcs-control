#Requires -Version 7
# night-task.ps1 (2026-12-16): the one Windows task of a night: at this user's next sign-in it runs night-recover.ps1. Only start-night.ps1 registers it; the night's
# end, stop-round.ps1 and a recovery that does not fly on remove it, and Windows deletes it by itself once -Until is over. The user's own session, no stored
# password, no service, no higher rights. The pilot's yes: 2026-12-16 (through the coordinator).
#   pwsh -NoProfile -File night-task.ps1 -Register -Until <ISO time> | -Remove      exit 0: done (or nothing to remove), 1: not
param([switch]$Register, [switch]$Remove, [string]$Until = '', [string]$Name = 'DCS Control night recovery', [string]$TestLog = '')   # -TestLog: what it would do goes there, Windows is not asked
$ErrorActionPreference = 'Stop'
try {
  if ($Register) {
    $end = [datetime]::Parse($Until, $null, 'RoundtripKind'); if ($end -le (Get-Date) -or $end -gt (Get-Date).AddHours(14)) { throw "-Until $Until is not within the next 14 hours" }
    $script = Join-Path $PSScriptRoot 'night-recover.ps1'; if (-not (Test-Path -LiteralPath $script)) { throw "$script is missing" }
    $me = [Security.Principal.WindowsIdentity]::GetCurrent().Name; $pwsh = (Get-Process -Id $PID).Path
    $arg = "-NoProfile -NonInteractive -WindowStyle Hidden -File `"$script`""
    if ($TestLog) { Add-Content -LiteralPath $TestLog "register '$Name' until $($end.ToString('o')): $arg"; 'the recovery at the next sign-in is registered'; exit 0 }
    $t = New-ScheduledTaskTrigger -AtLogOn -User $me; $t.EndBoundary = $end.ToString('s')
    # priority 4: the default of a task (7) would pass a low one on to DCS
    $set = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit (New-TimeSpan -Hours 14) -MultipleInstances IgnoreNew -DeleteExpiredTaskAfter (New-TimeSpan -Minutes 1) -Priority 4
    $task = New-ScheduledTask -Action (New-ScheduledTaskAction -Execute $pwsh -Argument $arg) -Trigger $t -Settings $set -Principal (New-ScheduledTaskPrincipal -UserId $me -LogonType Interactive -RunLevel Limited) -Description 'One night of DCS Control test flights: cleans up after a crash. Deletes itself.'
    [void](Register-ScheduledTask -TaskName $Name -InputObject $task -Force); if (-not (Get-ScheduledTask -TaskName $Name -ErrorAction SilentlyContinue)) { throw 'it is not there after registering' }
    "the recovery at the next sign-in is registered until $($end.ToString('dd.MM. HH:mm'))"; exit 0
  }
  if ($Remove) {
    if ($TestLog) { Add-Content -LiteralPath $TestLog "remove '$Name'"; exit 0 }
    if (Get-ScheduledTask -TaskName $Name -ErrorAction SilentlyContinue) { Unregister-ScheduledTask -TaskName $Name -Confirm:$false; 'the recovery task is removed' }; exit 0
  }
  throw 'either -Register or -Remove'
} catch { "night-task: $($_.Exception.Message)"; exit 1 }
