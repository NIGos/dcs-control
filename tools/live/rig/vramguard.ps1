# Rig VRAM guard: the decision, for the rig runner's per-second safety sampler (dot-source this file). TEST-ONLY.
#
# Why (VRAM audit 2026-12-07 §4): real pressure is DCS's own usage against DCS's own budget (DXGI / VidMm), not the
# GPU total. The first guard (run 20261207-0936) closed DCS when nvidia-smi's used memory stayed within 1.6 GB of the
# total for 15 s; that total also holds memory not charged to DCS (other processes, ex-DCS memory VidMm has not given
# back), so it can fire while DCS is fine and miss DCS over its budget while the board still has room.
#
# Now:
#   primary   headroom = DCS budget - DCS usage (MB), from, in order:
#               1. vramsnap.exe's focus samples (D3DKMT PROCESS_SEGMENT_GROUP of DCS.exe, 1 s) - <live-logs>\vramsnap.jsonl
#               2. the payload's "vram: DCS uses U of B MB local budget" line in DcsQvCull.log ([Log] VramIntervalSec)
#             a source counts while it is fresh: vramsnap <= 5 s old, the log line <= VramIntervalSec + 10 s (default 70).
#             Close DCS when the headroom is below -OverMb (default 512) for CloseSec (20) seconds in a row while flying
#             for more than GraceSec (120) since FLY or since the last mission load (a new "loadMission Done" in dcs.log
#             starts the grace again). A "near" line when the headroom is under NearMb (1024), at most every 30 s.
#             Why these numbers (replay on the 38 recorded flights of 2026-12-06/07, replay_vramguard.ps1): DCS's
#             post-load peak goes over its budget by up to 1.1 GB 50-60 s after FLY on flights that ended fine (srt2,
#             srt2c, prof: over for less than a minute, board never within 1.6 GB of full); run 0937 (frozen PC) was
#             1157 MB over at FLY + 173 s with the board full. Grace 120 s + 512 MB + 20 s closes only 0937, at
#             09:43:17 (the old rule: 09:43:19; the freeze came about a minute later).
#   secondary the old metric (GPU used within 1600 MB of the total, nvidia-smi): logged as its own line when it starts,
#             every 30 s while it holds, and when it ends; it closes DCS only when no primary source is fresh (the old
#             rule, kept as the fallback: 15 s, after the same grace).
#
#   $g = New-VramGuard [-OverMb 512] [-NearMb 1024] [-CloseSec 20] [-GraceSec 120] [-OldCloseSec 15] [-OldMarginMb 1600]
#   $r = Step-VramGuard $g $sample      # once per second
#        $sample: @{ time = [datetime]; phase = 'flying'|...; dcs = $true|$false; loads = <loadMission Done count>;
#                    snap = @{ budgetMb; usageMb; time = [datetime] } or $null;
#                    qv = @{ budgetMb; usageMb; time = [datetime] } or $null; qvMaxAgeSec = 70;
#                    gpuUsedMb; gpuTotalMb }
#        $r: @{ action = 'none'|'close'; lines = @(...text lines for vram-guard.txt...); headroomMb; source; budgetMb; usageMb }
#   Read-SnapFocus <jsonl> [-Name DCS.exe]   last complete vramsnap line's DCS budget/usage (or $null)
#   Read-QvVram <log text> [-Day <date>]       the last "vram: DCS uses" line of DcsQvCull.log (or $null)

function New-VramGuard([int]$OverMb = 512, [int]$NearMb = 1024, [int]$CloseSec = 20, [int]$GraceSec = 120, [int]$OldCloseSec = 15, [int]$OldMarginMb = 1600) {
  [pscustomobject]@{ OverMb = $OverMb; NearMb = $NearMb; CloseSec = $CloseSec; GraceSec = $GraceSec; OldCloseSec = $OldCloseSec; OldMarginMb = $OldMarginMb
    flySince = $null; loads = 0; over = 0; oldOver = 0; oldOn = $false; oldLastLine = $null; nearLastLine = $null; fired = $false; lastSource = '' }
}

function Step-VramGuard($g, $s) {
  $lines = @(); $t = [datetime]$s.time
  if ($s.loads -gt $g.loads) {   # a mission (re)load: its peak gets the grace again
    if ($g.loads -gt 0) { $lines += ('{0:o} VRAM guard: mission load {1} seen: grace of {2} s again' -f $t, $s.loads, $g.GraceSec) }
    $g.loads = [int]$s.loads; $g.flySince = $null
  }
  if ($s.phase -eq 'flying') { if (-not $g.flySince) { $g.flySince = $t } } else { $g.flySince = $null }
  $armed = $g.flySince -and ($t - $g.flySince).TotalSeconds -gt $g.GraceSec -and $s.dcs
  # primary source
  $src = $null; $b = $null; $u = $null
  if ($s.snap -and $s.snap.budgetMb -gt 0 -and ($t - [datetime]$s.snap.time).TotalSeconds -le 5) { $src = 'vramsnap'; $b = [double]$s.snap.budgetMb; $u = [double]$s.snap.usageMb }
  elseif ($s.qv -and $s.qv.budgetMb -gt 0 -and ($t - [datetime]$s.qv.time).TotalSeconds -le $(if ($s.qvMaxAgeSec) { $s.qvMaxAgeSec } else { 70 })) { $src = 'payload log'; $b = [double]$s.qv.budgetMb; $u = [double]$s.qv.usageMb }
  $hr = if ($src) { $b - $u } else { $null }
  if ($src -ne $g.lastSource) {
    $lines += ('{0:o} VRAM guard: source {1}' -f $t, $(if ($src) { "$src (DCS budget - DCS usage)" } else { 'none fresh: the GPU-total rule is the fallback' }))
    $g.lastSource = $src
  }
  # secondary: the old GPU-total metric, logged, and the fallback when no primary source is fresh
  $oldFull = $s.gpuTotalMb -gt 0 -and $s.gpuUsedMb -ge ($s.gpuTotalMb - $g.OldMarginMb)
  if ($oldFull -and -not $g.oldOn) { $lines += ('{0:o} VRAM guard (secondary, GPU total): {1} of {2} MiB used, within {3} MiB of the total{4}' -f $t, $s.gpuUsedMb, $s.gpuTotalMb, $g.OldMarginMb, $(if ($src) { " (DCS headroom $([int]$hr) MB by ${src}: no action from this metric)" })); $g.oldLastLine = $t }
  elseif ($oldFull -and ($t - $g.oldLastLine).TotalSeconds -ge 30) { $lines += ('{0:o} VRAM guard (secondary, GPU total): still {1} of {2} MiB' -f $t, $s.gpuUsedMb, $s.gpuTotalMb); $g.oldLastLine = $t }
  elseif (-not $oldFull -and $g.oldOn) { $lines += ('{0:o} VRAM guard (secondary, GPU total): back to {1} of {2} MiB' -f $t, $s.gpuUsedMb, $s.gpuTotalMb) }
  $g.oldOn = $oldFull
  $action = 'none'
  if ($src) {
    $g.oldOver = 0
    if ($hr -lt $g.NearMb -and (-not $g.nearLastLine -or ($t - $g.nearLastLine).TotalSeconds -ge 30)) {
      $lines += ('{0:o} VRAM guard: DCS headroom {1} MB (budget {2}, usage {3}, {4}){5}' -f $t, [int]$hr, [int]$b, [int]$u, $src, $(if ($hr -lt 0) { ' OVER the budget' } else { ' near the budget' }))
      $g.nearLastLine = $t
    }
    $g.over = if ($armed -and $hr -lt -$g.OverMb) { $g.over + 1 } else { 0 }
    if ($g.over -ge $g.CloseSec -and -not $g.fired) {
      $g.fired = $true; $action = 'close'
      $lines += ('{0:o} VRAM guard: DCS usage {1} MB over its budget {2} MB (headroom {3} MB, {4}) for {5} s while flying: DCS closed' -f $t, [int]$u, [int]$b, [int]$hr, $src, $g.over)
    }
  } else {
    $g.over = 0
    $g.oldOver = if ($armed -and $oldFull) { $g.oldOver + 1 } else { 0 }
    if ($g.oldOver -ge $g.OldCloseSec -and -not $g.fired) {
      $g.fired = $true; $action = 'close'
      $lines += ('{0:o} VRAM guard (fallback, no DCS budget source): {1} of {2} MiB used for {3} s while flying: DCS closed' -f $t, $s.gpuUsedMb, $s.gpuTotalMb, $g.oldOver)
    }
  }
  @{ action = $action; lines = $lines; headroomMb = $hr; source = $src; budgetMb = $b; usageMb = $u }
}

# The last complete vramsnap/1 line's focus process (largest usage among pids of that name): @{ budgetMb; usageMb; time }
function Read-SnapFocus([string]$Path, [string]$Name = 'DCS.exe') {
  try {
    $fs = [IO.File]::Open($Path, 'Open', 'Read', 'ReadWrite,Delete')
    try {
      $len = $fs.Length; $n = [int][Math]::Min($len, 65536); $fs.Seek($len - $n, 'Begin') | Out-Null
      $buf = New-Object byte[] $n; [void]$fs.Read($buf, 0, $n)
    } finally { $fs.Dispose() }
    $lines = [Text.Encoding]::UTF8.GetString($buf) -split "`n"
    for ($i = $lines.Count - 1; $i -ge 0; $i--) {
      $l = $lines[$i].Trim(); if (-not $l.StartsWith('{') -or -not $l.EndsWith('}')) { continue }
      try { $j = $l | ConvertFrom-Json } catch { continue }
      if ($j.format -ne 'vramsnap/1') { continue }
      $best = $null
      foreach ($a in @($j.adapters)) { foreach ($p in @($a.procs)) { if ($p.name -eq $Name -and $p.local -and (-not $best -or $p.local.usage -gt $best.local.usage)) { $best = $p } } }
      if (-not $best) { return $null }
      return @{ budgetMb = [double]$best.local.budget / 1MB; usageMb = [double]$best.local.usage / 1MB; time = [datetime]::Parse($j.t, [Globalization.CultureInfo]::InvariantCulture, [Globalization.DateTimeStyles]::RoundtripKind) }
    }
  } catch { }
  $null
}

# The last "vram: DCS uses U of B MB local budget" line of a DcsQvCull.log text: @{ budgetMb; usageMb; time } (the
# line's clock time on -Day, default today; a time after now means yesterday's).
function Read-QvVram([string]$Text, [datetime]$Day = (Get-Date).Date, [datetime]$Now = (Get-Date)) {
  if (-not $Text) { return $null }
  $m = [regex]::Matches($Text, '(?m)^(\d{2}):(\d{2}):(\d{2})\.(\d{3}) vram: DCS uses (\d+) of (\d+) MB local budget')
  if (-not $m.Count) { return $null }
  $x = $m[$m.Count - 1].Groups
  $t = $Day.AddHours([int]$x[1].Value).AddMinutes([int]$x[2].Value).AddSeconds([int]$x[3].Value).AddMilliseconds([int]$x[4].Value)
  if ($t -gt $Now.AddMinutes(1)) { $t = $t.AddDays(-1) }
  @{ budgetMb = [double]$x[6].Value; usageMb = [double]$x[5].Value; time = $t }
}
