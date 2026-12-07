#Requires -Version 7
<#
  Replays the rig VRAM guard (vramguard.ps1) on recorded flights: every <flight>\live-logs\ with vram.tsv (the safety
  sampler's per-second GPU total and phase) and DcsQvCull.log (the payload's "vram:" lines). Read only.
  pwsh -File tools\rig\replay_vramguard.ps1 -Runs <folder with run folders> [-Filter <regex>]
  Per flight: when the new rule (DCS budget - usage from the payload line; vramsnap did not exist yet) and the old rule
  (GPU total within 1.6 GB, 15 s, flying > 60 s, as flown until 2026-12-07) would have closed DCS, the minimum DCS headroom, and the source used.
  The payload line's freshness window is its own interval in that log + 10 s.
#>
param([Parameter(Mandatory)][string]$Runs, [string]$Filter = '.')
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'vramguard.ps1')
$rows = @()
foreach ($tsv in Get-ChildItem -LiteralPath $Runs -Recurse -Filter vram.tsv -File | Where-Object { $_.FullName -match $Filter -and $_.Directory.Name -eq 'live-logs' }) {
  $dir = $tsv.Directory.FullName; $qlog = Join-Path $dir 'DcsQvCull.log'
  $text = if (Test-Path $qlog) { [IO.File]::ReadAllText($qlog) } else { '' }
  $recs = @(Import-Csv -LiteralPath $tsv.FullName -Delimiter "`t")
  if (-not $recs.Count) { continue }
  $day = ([datetime]$recs[0].time).Date
  $qv = @([regex]::Matches($text, '(?m)^(\d{2}):(\d{2}):(\d{2})\.(\d{3}) vram: DCS uses (\d+) of (\d+) MB local budget') | ForEach-Object {
      $g = $_.Groups; @{ time = $day.AddHours([int]$g[1].Value).AddMinutes([int]$g[2].Value).AddSeconds([int]$g[3].Value).AddMilliseconds([int]$g[4].Value); usageMb = [double]$g[5].Value; budgetMb = [double]$g[6].Value } })
  # mission loads: dcs.log "loadMission Done" lines (dcs.log time is UTC)
  $dlog = Join-Path $dir 'dcs.log'; $dtext = if (Test-Path $dlog) { [IO.File]::ReadAllText($dlog) } else { '' }
  $loadsAt = @([regex]::Matches($dtext, '(?m)^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\.\d{3}) \S+\s+Dispatcher \(Main\): loadMission Done') | ForEach-Object {
      [datetime]::SpecifyKind([datetime]::ParseExact($_.Groups[1].Value, 'yyyy-MM-dd HH:mm:ss.fff', $null), 'Utc').ToLocalTime() })
  $gaps = @(for ($i = 1; $i -lt $qv.Count; $i++) { ($qv[$i].time - $qv[$i - 1].time).TotalSeconds }) | Sort-Object
  $maxAge = if ($gaps.Count) { [Math]::Ceiling($gaps[[int]($gaps.Count / 2)]) + 10 } else { 70 }
  $gNew = New-VramGuard; $gOld = New-VramGuard -GraceSec 60   # the old rule as it was flown
  $newAt = $null; $oldAt = $null; $minHr = $null; $k = -1; $srcSeen = @{}
  foreach ($r in $recs) {
    $t = [datetime]$r.time
    while ($k + 1 -lt $qv.Count -and $qv[$k + 1].time -le $t) { $k++ }
    $q = if ($k -ge 0) { $qv[$k] } else { $null }
    $used = 0; $tot = 0; [void][int]::TryParse($r.gpuMemUsedMiB, [ref]$used); [void][int]::TryParse($r.gpuMemTotalMiB, [ref]$tot)
    $s = @{ time = $t; phase = $r.phase; dcs = [bool]$r.dcsPid; loads = @($loadsAt | Where-Object { $_ -le $t }).Count; snap = $null; qv = $q; qvMaxAgeSec = $maxAge; gpuUsedMb = $used; gpuTotalMb = $tot }
    $a = Step-VramGuard $gNew $s
    if ($a.source) { $srcSeen[$a.source] = 1; if ($null -eq $minHr -or $a.headroomMb -lt $minHr) { $minHr = $a.headroomMb } }
    if ($a.action -eq 'close' -and -not $newAt) { $newAt = $t }
    $s2 = $s.Clone(); $s2.qv = $null      # the old rule alone
    $b = Step-VramGuard $gOld $s2
    if ($b.action -eq 'close' -and -not $oldAt) { $oldAt = $t }
  }
  $rows += [pscustomobject]@{ flight = (Split-Path (Split-Path $dir -Parent) -Leaf); seconds = $recs.Count; vramLines = $qv.Count; maxAgeSec = $maxAge
    minHeadroomMb = $(if ($null -ne $minHr) { [int]$minHr }); newClose = $(if ($newAt) { $newAt.ToString('HH:mm:ss') }); oldClose = $(if ($oldAt) { $oldAt.ToString('HH:mm:ss') }); source = ($srcSeen.Keys -join ',') }
}
$rows | Format-Table -AutoSize | Out-String -Width 220
"flights {0}; new rule closes {1}; old rule closes {2}; flights with a DCS budget source {3}" -f $rows.Count, @($rows | Where-Object newClose).Count, @($rows | Where-Object oldClose).Count, @($rows | Where-Object source).Count
