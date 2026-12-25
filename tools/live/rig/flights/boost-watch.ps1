#Requires -Version 7
# boost-watch.ps1 (2026-12-23, for fly-r12-soak080.ps1): every 10 s the CPU sets, priority and affinity of the Razer and SimHaptic processes, and whether DCS runs. Reads only, writes one table.
#   pwsh -NoProfile -File boost-watch.ps1 -Out <tsv> -Stop <file: its appearance ends this> [-Minutes 60]
param([Parameter(Mandatory)][string]$Out, [Parameter(Mandatory)][string]$Stop, [double]$Minutes = 60)
try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch { }
. (Join-Path $PSScriptRoot 'l1-cpusets.ps1')
$L1Programs['RazerCortex'] = '\Razer\'                       # the fifth name CPU Boost knows (OtherPrograms.cs)
$ids = 0..63 | ForEach-Object { $x = [L1.Cpu]::Ids([int[]]@($_)) -join '/'; if ($x) { "$_=$x" } }   # not ProcessorCount: it counts this process's own affinity
"# cpusets`t$($ids -join ' ')`ntime`tdcs`tpid`tstart`tname`tsets`tpriority`taffinity" | Set-Content -LiteralPath $Out -Encoding utf8
$end = (Get-Date).AddMinutes($Minutes)
while (-not (Test-Path -LiteralPath $Stop) -and (Get-Date) -lt $end) {
  $dcs = [int][bool](Get-Process -Name DCS -ErrorAction SilentlyContinue); $now = (Get-Date).ToString('yyyy-MM-ddTHH:mm:ss')
  $rows = @("$now`t$dcs`t0`t0`t-`t`t`t")                     # a line of its own: the table says when it looked, also with none of them running
  foreach ($p in @(Get-Process -Name @($L1Programs.Keys) -ErrorAction SilentlyContinue)) {
    $h = Open-L1 $p.Id; if ($h -eq [IntPtr]::Zero) { $rows += "$now`t$dcs`t$($p.Id)`t0`t$($p.ProcessName)`tcannot be read`t`t"; continue }
    try {
      $r = Read-L1 $h; if (-not $r -or $r.path -notlike "*$($L1Programs[$p.ProcessName])*") { continue }
      $pr = $(try { [string]$p.PriorityClass } catch { '' })
      $rows += "$now`t$dcs`t$($p.Id)`t$($r.start)`t$($p.ProcessName)`t$(($r.sets | Sort-Object) -join ',')`t$pr`t$($r.affinity)"
    } catch { $rows += "$now`t$dcs`t$($p.Id)`t0`t$($p.ProcessName)`tcannot be read`t`t" } finally { [void][L1.Cpu]::CloseHandle($h) }
  }
  $rows | Add-Content -LiteralPath $Out -Encoding utf8
  Start-Sleep -Seconds 10
}
