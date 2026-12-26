#Requires -Version 7
# read-later.ps1 (2026-12-16): a long read-out as a job of its own behind a queue: fgcpu's export and read-out ran 43 minutes and held back the next flight.
# Invoke-Flight -ReadLater leaves <round>\read-later.json; fly-res1-queue.ps1 starts this, hidden, when its flights are over. It runs the reader at Idle
# priority, stops it in its tracks while a flight holds the quiet lock or DCS runs, writes <round>\read-later.log and then the receipt with the verdict.
#   pwsh -NoProfile -File read-later.ps1 -Round <round folder> [-Lock <quiet.lock>] [-PollMs 1000]
param([Parameter(Mandatory)][string]$Round, [string]$Lock = 'E:\Storage\Code Projects\DCSControl\artifacts\.lane\quiet.lock', [int]$PollMs = 1000)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'candidate.ps1')
$Log = Join-Path $Round 'read-later.log'
function L([string]$m) { "$(Get-Date -Format 'HH:mm:ss') $m" | Out-File -LiteralPath $Log -Append -Encoding utf8; Write-Host $m }
Add-Type -Namespace Rl -Name Nt -MemberDefinition '[DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr h); [DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr h);'
function Get-Tree([int]$Top) {   # our reader and what it started, nothing else
  $all = @(Get-CimInstance Win32_Process -Property ProcessId, ParentProcessId, CreationDate); $born = @{}; foreach ($x in $all) { $born[[int]$x.ProcessId] = $x.CreationDate }
  $ids = [Collections.Generic.List[int]]@($Top)
  for ($i = 0; $i -lt $ids.Count; $i++) { foreach ($x in $all) { if ([int]$x.ParentProcessId -eq $ids[$i] -and [int]$x.ProcessId -notin $ids -and $x.CreationDate -ge $born[$ids[$i]]) { $ids.Add([int]$x.ProcessId) } } }
  $ids
}
$j = Get-Content -LiteralPath (Join-Path $Round 'read-later.json') -Raw | ConvertFrom-Json
(Get-Process -Id $PID).PriorityClass = 'Idle'
L "read-out of $($j.item) starts: py $($j.args -join ' ')"
$p = Start-Process py -ArgumentList @($j.args | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -WindowStyle Hidden -PassThru -RedirectStandardOutput (Join-Path $Round 'read-later.out') -RedirectStandardError (Join-Path $Round 'read-later.err'); [void]$p.Handle
$held = @{}
try {
  while (-not $p.WaitForExit($PollMs)) {
    $flight = (Test-Path -LiteralPath $Lock) -or [bool](Get-Process DCS -ErrorAction SilentlyContinue)
    if ($flight) {
      foreach ($id in Get-Tree $p.Id) { if (-not $held[$id]) { $q = Get-Process -Id $id -ErrorAction SilentlyContinue; if ($q -and -not [Rl.Nt]::NtSuspendProcess($q.Handle)) { if (-not $held.Count) { L 'a flight: the read-out stands still' }; $held[$id] = $q } } }
    } elseif ($held.Count) { foreach ($q in $held.Values) { if (-not $q.HasExited) { [void][Rl.Nt]::NtResumeProcess($q.Handle) } }; $held = @{}; L 'no flight any more: the read-out goes on' }
  }
} finally { foreach ($q in $held.Values) { if (-not $q.HasExited) { [void][Rl.Nt]::NtResumeProcess($q.Handle) } } }
Get-Content -LiteralPath (Join-Path $Round 'read-later.out'), (Join-Path $Round 'read-later.err') | Out-File -LiteralPath $Log -Append -Encoding utf8
$vj = Join-Path $Round $j.verdictJson
$verdict = $(if (Test-Path -LiteralPath $vj) { [string](Get-Content -LiteralPath $vj -Raw | ConvertFrom-Json).verdict } else { 'NO READ-OUT' })
$last = Join-Path $PSScriptRoot "$($j.item)\last-$($j.item).json"
$now = $(try { (Get-Content -LiteralPath $last -Raw | ConvertFrom-Json).round } catch { '' })
if (-not $now -or $now -eq $Round) { Write-Last $last $j.item $Round $verdict $j.trial $j.payload } else { L 'a later flight of this part has its receipt already: left alone' }
$gn = Get-GpuNote $Round; if ($gn) { L $gn }; $verdict = Get-GpuVerdict $Round $j.item $verdict
L "VERDICT $($j.item): $verdict (reader exit $($p.ExitCode))"
exit $p.ExitCode
