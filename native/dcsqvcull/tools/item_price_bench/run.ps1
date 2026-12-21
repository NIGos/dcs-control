# Runs item_price_bench.exe several times under the EXCLUSIVE quiet lock, at BelowNormal priority.
#   .\run.ps1 -Exe <exe> -Trace <trace.txt> -Out <result.txt> [-Runs 5] [-Rounds 300] [-Smoke]
# Refuses while DCS.exe runs or the GPU is busy (over 20 % in any of 5 samples). -Smoke: one short run, the figures mean nothing.
param([Parameter(Mandatory)][string]$Exe, [Parameter(Mandatory)][string]$Trace, [Parameter(Mandatory)][string]$Out, [int]$Runs = 5, [int]$Rounds = 300, [switch]$Smoke)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\..\scripts\quiet-lock.ps1')
$lock = (Get-QuietLane).Lock
if (Get-Process -Name DCS -ErrorAction SilentlyContinue) { Write-Host 'REFUSED: DCS.exe is running.'; exit 1 }
if ($Smoke) { $Runs = 1; $Rounds = 10 }
$took = Enter-QuietLock -What 'terrain item price bench' -Owner 'item-price-bench' -ExpectedMinutes 5 -LimitMinutes 10 -TimeoutSec 3600 -LockPath $lock
try {
    $busy = 1..5 | ForEach-Object { [int]((& nvidia-smi --query-gpu=utilization.gpu --format=csv,noheader,nounits | Select-Object -First 1).Trim()); Start-Sleep 1 }
    if (($busy | Measure-Object -Maximum).Maximum -gt 20) { Write-Host "REFUSED: GPU busy ($($busy -join ' ') %)."; exit 1 }
    $log = @("GPU before: $($busy -join ' ') %; CPU load $([int](Get-CimInstance Win32_Processor | Measure-Object LoadPercentage -Average).Average) %")
    foreach ($cold in 0, 128) {
        foreach ($i in 1..$Runs) {
            $log += "== run $i, cold $cold MB =="
            $p = [Diagnostics.ProcessStartInfo]::new($Exe); $p.UseShellExecute = $false; $p.RedirectStandardOutput = $true
            foreach ($a in $Trace, "$Rounds", '64', "$cold") { $p.ArgumentList.Add($a) }
            $x = [Diagnostics.Process]::Start($p); $x.PriorityClass = 'BelowNormal'
            $log += $x.StandardOutput.ReadToEnd().TrimEnd() -split "`r?`n"; $x.WaitForExit()
            if ($x.ExitCode) { $log += "exit $($x.ExitCode)"; throw "the bench failed ($($x.ExitCode))" }
        }
    }
} finally {
    if ($took) { [void](Exit-QuietLock -Owner 'item-price-bench' -LockPath $lock) }
    if ($log) { $log | Out-File $Out -Encoding utf8; $log }
}
