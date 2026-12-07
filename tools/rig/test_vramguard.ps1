#Requires -Version 7
# Tests of vramguard.ps1 on synthetic per-second series. pwsh -File tools\rig\test_vramguard.ps1   (exit 0 = all pass)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'vramguard.ps1')
$fails = 0; $n = 0
function Check([string]$what, [bool]$ok, [string]$detail = '') { $script:n++; if ($ok) { Write-Host "PASS $what" } else { Write-Host "FAIL $what $detail"; $script:fails++ } }
$T0 = [datetime]'2026-12-07T10:00:00'
# one flight: $f(sec) -> @{ phase; snap budget/usage or $null; qv or $null; gpuUsedMb }
function Run($g, [int]$secs, [scriptblock]$f) {
  $out = @{ closeAt = $null; lines = @() }
  for ($i = 0; $i -lt $secs; $i++) {
    $t = $T0.AddSeconds($i); $x = & $f $i $t
    $s = @{ time = $t; phase = $(if ($x.phase) { $x.phase } else { 'flying' }); dcs = $true; loads = $(if ($null -ne $x.loads) { $x.loads } else { 1 }); snap = $x.snap; qv = $x.qv; gpuUsedMb = $(if ($x.gpu) { $x.gpu } else { 20000 }); gpuTotalMb = 32607 }
    $r = Step-VramGuard $g $s
    $out.lines += $r.lines
    if ($r.action -eq 'close' -and $null -eq $out.closeAt) { $out.closeAt = $i }
  }
  $out
}
function Snap($t, $b, $u) { @{ budgetMb = $b; usageMb = $u; time = $t } }

# 1. healthy flight, GPU total near full all along (memory not charged to DCS): no close, secondary lines only
$r = Run (New-VramGuard) 200 { param($i, $t) @{ snap = (Snap $t 28400 26200); gpu = 31500 } }
Check 'healthy DCS, board near full: no close' ($null -eq $r.closeAt)
Check 'healthy: the secondary metric is logged' (@($r.lines | Where-Object { $_ -match 'secondary, GPU total\): 31500 of 32607' }).Count -eq 1)
Check 'healthy: the secondary repeats every 30 s' (@($r.lines | Where-Object { $_ -match 'secondary, GPU total\): still' }).Count -eq 6)
Check 'healthy: the source line names vramsnap' (@($r.lines | Where-Object { $_ -match 'source vramsnap' }).Count -eq 1)
Check 'healthy: no near line at 2200 MB' (-not ($r.lines -match 'near the budget'))

# 2. over the budget by 600 MB from second 150: close at the 20th second over (150 + 19)
$r = Run (New-VramGuard) 250 { param($i, $t) @{ snap = (Snap $t 28400 $(if ($i -ge 150) { 29000 } else { 27000 })) } }
Check 'over budget 20 s while flying: close' ($r.closeAt -eq 169) "closeAt $($r.closeAt)"
Check 'close line says over its budget' (@($r.lines | Where-Object { $_ -match 'DCS usage 29000 MB over its budget 28400 MB \(headroom -600 MB, vramsnap\) for 20 s while flying: DCS closed' }).Count -eq 1)
Check 'no near line at 1400 MB, an OVER line at -600' ((-not ($r.lines -match 'headroom 1400')) -and @($r.lines | Where-Object { $_ -match 'headroom -600 MB .* OVER the budget' }).Count -ge 1)
$r = Run (New-VramGuard) 250 { param($i, $t) @{ snap = (Snap $t 28400 28800) } }
Check 'over by 400 MB only (under OverMb 512): no close, but an OVER line' ($null -eq $r.closeAt -and @($r.lines | Where-Object { $_ -match 'headroom -400 MB .* OVER' }).Count -ge 1)

# 3. over for 19 s then back: no close
$r = Run (New-VramGuard) 250 { param($i, $t) @{ snap = (Snap $t 28400 $(if ($i -ge 150 -and $i -lt 169) { 29000 } else { 27000 })) } }
Check 'over budget 19 s: no close' ($null -eq $r.closeAt)

# 4. over budget during the load and the first 120 s of flying: no close; still over after the grace: close
$r = Run (New-VramGuard) 200 { param($i, $t) @{ phase = $(if ($i -lt 20) { 'first 3D frames' } else { 'flying' }); snap = (Snap $t 28400 29000) } }
Check 'over during load + grace, then 20 s: close at 20+120+20' ($r.closeAt -eq 160) "closeAt $($r.closeAt)"
$r = Run (New-VramGuard) 140 { param($i, $t) @{ phase = $(if ($i -lt 20) { 'briefing' } else { 'flying' }); snap = (Snap $t 28400 29000) } }
Check 'over only inside the grace: no close' ($null -eq $r.closeAt)
# a mission restart at 200 s (loads 1 -> 2) re-arms the grace: over from 210 to 320 closes at 200+121+19
$r = Run (New-VramGuard) 400 { param($i, $t) @{ loads = $(if ($i -ge 200) { 2 } else { 1 }); snap = (Snap $t 28400 $(if ($i -ge 210 -and $i -lt 400) { 29000 } else { 27000 })) } }
Check 'restart: grace again, close at 340' ($r.closeAt -eq 340) "closeAt $($r.closeAt)"
Check 'restart line' (@($r.lines | Where-Object { $_ -match 'mission load 2 seen: grace of 120 s again' }).Count -eq 1)

# 5. no primary source: the old rule is the fallback (close after the 120 s grace + 15 s)
$r = Run (New-VramGuard) 160 { param($i, $t) @{ gpu = 31200 } }
Check 'no source, board within 1.6 GB: fallback close at 135' ($r.closeAt -eq 135) "closeAt $($r.closeAt)"
Check 'fallback close line' (@($r.lines | Where-Object { $_ -match 'fallback, no DCS budget source' }).Count -eq 1)
Check 'source none line' (@($r.lines | Where-Object { $_ -match 'source none fresh' }).Count -eq 1)

# 6. primary present and fine while the board is full: the old rule does NOT close
$r = Run (New-VramGuard) 250 { param($i, $t) @{ snap = (Snap $t 28400 25000); gpu = 31400 } }
Check 'board full but DCS fine: no close (old rule demoted)' ($null -eq $r.closeAt)

# 7. stale vramsnap (6 s old) -> the payload line is used; a 75 s old payload line -> no source
$r = Run (New-VramGuard) 3 { param($i, $t) @{ snap = (Snap $t.AddSeconds(-6) 28400 29999); qv = (Snap $t.AddSeconds(-30) 28400 20000) } }
Check 'stale vramsnap: payload log source' (@($r.lines | Where-Object { $_ -match 'source payload log' }).Count -eq 1)
$r = Run (New-VramGuard) 3 { param($i, $t) @{ qv = (Snap $t.AddSeconds(-75) 28400 20000) } }
Check 'payload line older than 70 s: no source' (@($r.lines | Where-Object { $_ -match 'source none fresh' }).Count -eq 1)

# 8. one close only
$r = Run (New-VramGuard) 300 { param($i, $t) @{ snap = (Snap $t 28400 29500) } }
Check 'one close line only' (@($r.lines | Where-Object { $_ -match 'DCS closed' }).Count -eq 1)

# 9. readers
$log = "09:40:56.000 vram: DCS uses 24504 of 26208 MB local budget (94%), non-local 333 MB   <-- near`r`n09:41:00.000 other`r`n09:42:57.904 vram: DCS uses 23786 of 22629 MB local budget (105%), non-local 328 MB`r`n"
$q = Read-QvVram $log -Day ([datetime]'2026-12-07') -Now ([datetime]'2026-12-07T09:45:00')
Check 'Read-QvVram: last line' ($q.usageMb -eq 23786 -and $q.budgetMb -eq 22629 -and $q.time -eq [datetime]'2026-12-07T09:42:57.904')
$q = Read-QvVram $log -Day ([datetime]'2026-12-08') -Now ([datetime]'2026-12-08T00:10:00')
Check 'Read-QvVram: a time after now is yesterday' ($q.time -eq [datetime]'2026-12-07T09:42:57.904')
Check 'Read-QvVram: none' ($null -eq (Read-QvVram 'no lines'))
$tmp = [IO.Path]::GetTempFileName()
try {
  $mk = { param($u, $sfx) '{"format":"vramsnap/1","t":"2026-12-07T10:00:0' + $sfx + '.000+01:00","kind":"focus","adapters":[{"procs":[{"pid":7,"name":"DCS.exe","local":{"budget":' + (28400 * 1MB) + ',"usage":' + ($u * 1MB) + '}},{"pid":8,"name":"DCS.exe","local":{"budget":1,"usage":5}}]}]}' }
  [IO.File]::WriteAllText($tmp, (& $mk 25000 1) + "`n" + (& $mk 26000 2) + "`n" + '{"format":"vramsnap/1","t":"2026-12-07T10:00:03')
  $s = Read-SnapFocus $tmp
  Check 'Read-SnapFocus: last complete line, largest pid' ($s.usageMb -eq 26000 -and $s.budgetMb -eq 28400) "$($s | ConvertTo-Json -Compress)"
  Check 'Read-SnapFocus: no DCS -> null' ($null -eq (Read-SnapFocus $tmp -Name 'other.exe'))
} finally { Remove-Item $tmp -ErrorAction SilentlyContinue }
Check 'Read-SnapFocus: missing file -> null' ($null -eq (Read-SnapFocus 'Z:\nope\none.jsonl'))

Write-Host $(if ($fails) { "$fails of $n FAILED" } else { "all $n passed" })
exit $(if ($fails) { 1 } else { 0 })
