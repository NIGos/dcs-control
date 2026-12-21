# Runs restore_bench.exe under the EXCLUSIVE quiet lock at BelowNormal priority: 3 processes each for 5, 10 and 20 % of stock items, caches warm and
# cold, then 5 % on a second trace.   .\run_restore.ps1 -Exe <exe> -Trace <a.txt> -Trace2 <b.txt> -Out <result.txt>
# Refuses while DCS.exe runs or the GPU is busy (over 20 % in any of 5 samples).
param([Parameter(Mandatory)][string]$Exe, [Parameter(Mandatory)][string]$Trace, [Parameter(Mandatory)][string]$Trace2, [Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\..\scripts\quiet-lock.ps1')
$lock = (Get-QuietLane).Lock
$took = Enter-QuietLock -What 'timing, own renderer restore bench' -Owner 'own-restore-bench' -ExpectedMinutes 12 -LimitMinutes 24 -TimeoutSec 14400 -LockPath $lock
try {
    if (Get-Process -Name DCS -ErrorAction SilentlyContinue) { throw 'REFUSED: DCS.exe is running.' }
    $busy = 1..5 | ForEach-Object { [int]((& nvidia-smi --query-gpu=utilization.gpu --format=csv,noheader,nounits | Select-Object -First 1).Trim()); Start-Sleep 1 }
    if (($busy | Measure-Object -Maximum).Maximum -gt 20) { throw "REFUSED: GPU busy ($($busy -join ' ') %)." }
    $log = @("GPU before: $($busy -join ' ') %; CPU load $([int](Get-CimInstance Win32_Processor | Measure-Object LoadPercentage -Average).Average) %")
    foreach ($c in @($Trace, 5), @($Trace, 10), @($Trace, 20), @($Trace2, 5)) {
        foreach ($cold in 0, 128) {
            foreach ($i in 1..3) {
                $log += "== $(Split-Path $c[0] -Leaf), stock $($c[1]) %, cold $cold MB, process $i =="
                $p = [Diagnostics.ProcessStartInfo]::new($Exe); $p.UseShellExecute = $false; $p.RedirectStandardOutput = $true
                foreach ($a in $c[0], $(if ($cold) { '100' } else { '300' }), "$($c[1])", "$cold") { $p.ArgumentList.Add($a) }
                $x = [Diagnostics.Process]::Start($p); $x.PriorityClass = 'BelowNormal'
                $log += $x.StandardOutput.ReadToEnd().TrimEnd() -split "`r?`n"; $x.WaitForExit()
                if ($x.ExitCode) { throw "the bench failed ($($x.ExitCode))" }
            }
        }
    }
} finally {
    if ($took) { [void](Exit-QuietLock -Owner 'own-restore-bench' -LockPath $lock) }
    if ($log) { $log | Out-File $Out -Encoding utf8 }
}
"done: $Out"
