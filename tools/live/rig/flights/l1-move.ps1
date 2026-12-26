#Requires -Version 7
# l1-move.ps1 (2026-12-23, lead L1; from L\move-side.ps1): rig 'sidescript'. Moves Razer and SimHaptic (l1-cpusets.ps1 names them, nothing else) off the render thread's core and its sibling, by
# CPU sets, while the rig's last mark is "rc <n> move"; at every other mark they have what they had. Ends at "rc done", with DCS, or after -Seconds.
#   -Admin     starts itself elevated (hidden): SimHaptic runs elevated. Without it, SimHaptic is left alone and logged.
#   A second process of this file (-Watch) puts everything back when the mover has gone, DCS has ended or the time is over. It runs before the first move, or nothing is moved.
# Files in -Out: move.csv (one row a second: mark, moved, processes, CPU seconds), move.log. The last line of move.log is RESTORED or what is not.
param([Parameter(Mandatory)][string]$Out, [int]$Seconds = 900, [string]$Admin = '0', [string]$Record = (Join-Path $PSScriptRoot 'l1-cpusets.json'), [string]$Process = 'DCS', [string]$DcsLog = '',
  [string]$Marks = '', [string]$TestNames = '', [string]$TestPath = '', [switch]$Elevated, [switch]$Watch, [int]$Mover = 0)
$ErrorActionPreference = 'Stop'; . (Join-Path $PSScriptRoot 'l1-cpusets.ps1'); $Out = $Out.TrimEnd('\', '/'); [void](New-Item -ItemType Directory -Force $Out)   # a backslash before a closing quote would swallow the next arguments
$log = Join-Path $Out 'move.log'; $csv = Join-Path $Out 'move.csv'; $stopF = Join-Path $Out 'stop'; $ready = Join-Path $Out 'watch.ready'; if (-not $Marks) { $Marks = Join-Path (Split-Path $Out) 'marks.tsv' }
function Note([string]$t) { "$(Get-Date -Format 'HH:mm:ss.fff') $t" | Out-File -LiteralPath $log -Append -Encoding utf8 }
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
function Get-Args([string[]]$More) {
  $a = @('-NoProfile', '-NonInteractive', '-File', "`"$PSCommandPath`"", '-Out', "`"$Out`"", '-Seconds', "$Seconds", '-Record', "`"$Record`"", '-Process', "`"$Process`"", '-Marks', "`"$Marks`"")
  foreach ($k in 'DcsLog', 'TestNames', 'TestPath') { $v = ([string](Get-Variable $k -ValueOnly)).TrimEnd('\'); if ($v) { $a += "-$k", "`"$v`"" } }; $a + $More
}
$pw = (Get-Process -Id $PID).Path
if ($Watch) {
  $end = (Get-Date).AddSeconds($Seconds + 60); $why = 'the time is over'; 'ready' | Set-Content -LiteralPath $ready
  while ((Get-Date) -lt $end) {
    if (-not (Get-Process -Id $Mover -ErrorAction SilentlyContinue)) { $why = 'the mover has ended'; break }
    if (-not (Get-Process -Name $Process -ErrorAction SilentlyContinue)) { $why = "$Process has ended"; break }
    Start-Sleep -Milliseconds 500
  }
  'stop' | Set-Content -LiteralPath $stopF; for ($i = 0; $i -lt 5; $i++) { $r = Restore-L1 $Record; if ($r.ok) { break }; Start-Sleep 2 }
  Note "watchdog ($why): $($r.text)"; exit $(if ($r.ok) { 0 } else { 1 })
}
if ($Admin -eq '1' -and -not $Elevated) {
  try { $p = Start-Process $pw -Verb RunAs -WindowStyle Hidden -PassThru -ArgumentList (Get-Args @('-Elevated')); $p.WaitForExit(); exit 0 } catch { Note "no elevation ($($_.Exception.Message)): goes on without it" }
}
if (Test-Path -LiteralPath $Record) { Note "an earlier change is still open ($Record): nothing moved"; exit 2 }
if (-not (Get-Process -Name $Process -ErrorAction SilentlyContinue)) { Note "$Process does not run: nothing moved"; exit 2 }
# DCS's own words in this start: the render thread's core stands first in "render cores"
if (-not $DcsLog) { $DcsLog = Join-Path $env:USERPROFILE 'Saved Games\DCS\Logs\dcs.log' }
$fs = [IO.FileStream]::new($DcsLog, 'Open', 'Read', 'ReadWrite,Delete'); try { $t = [IO.StreamReader]::new($fs).ReadToEnd() } finally { $fs.Dispose() }
function Get-Set([string]$n) { $m = [regex]::Match($t, "(?<!\w)$n cores: \{([\d, ]*)\}"); [int[]]@($m.Groups[1].Value -split ',' | ForEach-Object Trim | Where-Object { $_ }) }
$common = Get-Set 'common'; $render = Get-Set 'render'; $pair = @($render | Select-Object -First 2)
if (-not $common.Count -or $pair.Count -lt 2 -or @($pair | Where-Object { $_ -in $common }).Count -or ($pair[0] -bxor 1) -ne $pair[1]) { Note "dcs.log does not name a render core apart from the common ones (common $($common -join ','), render $($render -join ',')): nothing moved"; exit 2 }
$ids = [L1.Cpu]::Ids($common); if ($ids.Count -ne $common.Count) { Note 'the CPU sets of the common cores cannot be read: nothing moved'; exit 2 }
$key = $ids -join ','; Note "render core $($pair -join '/'); moved to $($common -join ',') (CPU sets $key)"
$prog = if ($TestNames) { $h = [ordered]@{}; foreach ($n in $TestNames -split ',') { $h[$n] = $TestPath }; $h } else { $L1Programs }
$w = Start-Process $pw -WindowStyle Hidden -PassThru -ArgumentList (Get-Args @('-Watch', '-Mover', "$PID"))
$e = (Get-Date).AddSeconds(20); while (-not (Test-Path -LiteralPath $ready) -and (Get-Date) -lt $e -and -not $w.HasExited) { Start-Sleep -Milliseconds 100 }
if (-not (Test-Path -LiteralPath $ready) -or $w.HasExited) { Note 'the watchdog did not start: nothing moved'; exit 2 }
$rows = [Collections.Generic.List[object]]::new(); $known = @{}; $refused = @{}; $script:n = 0; $script:cpu = 0.0
function Sync-Programs([bool]$On) {   # one pass: finds, records, moves or puts back, reads back
  $script:n = 0; $script:cpu = 0.0; $hs = @()
  try {
    $new = $false
    foreach ($p in @(Get-Process -Name @($prog.Keys) -ErrorAction SilentlyContinue)) {
      $h = Open-L1 $p.Id -Write; if ($h -eq [IntPtr]::Zero) { if (-not $refused[$p.Id]) { $refused[$p.Id] = 1; Note "left alone, no right: $($p.ProcessName) ($($p.Id)), error $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }; continue }
      $hs += $h; $i = Read-L1 $h; if (-not $i) { continue }
      if ($i.path.IndexOf($prog[$p.ProcessName], [StringComparison]::OrdinalIgnoreCase) -lt 0) { if (-not $refused[$p.Id]) { $refused[$p.Id] = 1; Note "left alone, not the program meant: $($p.ProcessName) ($($p.Id)) $($i.path)" }; continue }
      $k = "$($p.Id)|$($i.start)"
      if (-not $known.ContainsKey($k)) {   # one born while we hold the others may have our set from its parent: then what it had is none
        $known[$k] = [ordered]@{ id = $p.Id; start = $i.start; name = $p.ProcessName; affinity = $i.affinity; sets = [uint[]]@($(if ($rows.Count -and ($i.sets -join ',') -eq $key) { } else { $i.sets })) }; $rows.Add($known[$k]); $new = $true
      }
      $hs[-1] = @{ h = $h; k = $k; i = $i }
    }
    if ($new) { Save-L1 $Record $rows }   # on disk before anything is written
    foreach ($x in $hs) { if ($x -isnot [hashtable]) { continue }
      $want = [uint[]]@($(if ($On) { $ids } else { $known[$x.k].sets })); if (($x.i.sets -join ',') -ne ($want -join ',')) { if (-not [L1.Cpu]::Set($x.h, $want)) { Note "not written: $($known[$x.k].name) ($($known[$x.k].id)), error $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" } }
      $b = Read-L1 $x.h; if ($b) { $script:cpu += $b.cpu; if ($On -and ($b.sets -join ',') -eq $key) { $script:n++ } elseif (-not $On -and ($b.sets -join ',') -ne ($want -join ',')) { $script:n++ } } }
  } finally { foreach ($x in $hs) { [void][L1.Cpu]::CloseHandle($(if ($x -is [hashtable]) { $x.h } else { $x })) } }
}
'local_time,label,want,moved,known,cpu_s' | Set-Content -LiteralPath $csv; $end = (Get-Date).AddSeconds($Seconds); $was = $null; $next = Get-Date
try {
  while ((Get-Date) -lt $end -and -not (Test-Path -LiteralPath $stopF) -and (Get-Process -Name $Process -ErrorAction SilentlyContinue)) {
    $l = ''; try { $f = [IO.FileStream]::new($Marks, 'Open', 'Read', 'ReadWrite,Delete'); try { $l = [string](@([IO.StreamReader]::new($f).ReadToEnd() -split '\r?\n' | Where-Object { $_ })[-1] -split "`t")[2] } finally { $f.Dispose() } } catch { }
    if ($l -eq 'rc done') { break }
    $on = $l -match '^rc \d+ move$'
    if ($on -ne $was -or (Get-Date) -ge $next) {
      Lock-L1 { if (-not (Test-Path -LiteralPath $stopF)) { Sync-Programs $on } }
      "$(Get-Date -Format 'HH:mm:ss.fff'),$l,$([int]$on),$script:n,$($rows.Count),$($script:cpu.ToString('0.000', [Globalization.CultureInfo]::InvariantCulture))" | Add-Content -LiteralPath $csv
      $was = $on; $next = (Get-Date).AddSeconds(1)
    }
    Start-Sleep -Milliseconds 200
  }
} catch { Note "ERROR $($_.Exception.Message)" }
finally { $r = Restore-L1 $Record; Note $r.text }
exit $(if ($r.ok) { 0 } else { 1 })
