#Requires -Version 7
# hangdump.ps1 (2026-12-11, rev 2 for the stall bisect, stall-bisect-plan.md): read-only watcher. Two jobs:
#  1. Dumps. When the newest fg-diag round's runner log reports an arm failure while DCS still runs ("rig autostart did not
#     start the flight" or "DCS frozen"), it writes a normal minidump of DCS.exe first (fast, thread stacks + modules), then a
#     FULL-memory dump (comsvcs.dll MiniDump "full"), both to live\dumps\. Read-only: the dump API only reads the process.
#  2. Logs of every start, healthy ones included (the rig keeps some of them only for completed or aborted arms). While a
#     DCS.exe runs, every 10 s the new bytes of its logs are appended to live\keep\<round>\pid<id>\: the Cheeky logs (DCS bin
#     CheekyFoveatedDLSS-Loader.log, bin\CheekyFoveatedDLSS\*.log, TEMP CheekyOpenXR-<pid>-*.log, TEMP CheekyFoveatedDLSS_crash*.log),
#     the OFXR flight log ofxr-bridge-flight-*-pid<pid>.log (rig copy dirs and managed profiles), and the Pimax server log
#     pvr_srv_log_*.txt from the moment the DCS start was seen. Source files are opened shared read-only; nothing is changed.
# Stops after -Minutes.
param([int]$Minutes = 600)
try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch { }
$Live = $PSScriptRoot
$Runs = 'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs'
$Local = Join-Path $env:USERPROFILE 'AppData\Local'   # the real AppData (an agent shell may see a virtualized LOCALAPPDATA)
$Temp = Join-Path $Local 'Temp'
$Out = Join-Path $Live 'dumps'; New-Item -ItemType Directory -Force $Out | Out-Null
$KeepRoot = Join-Path $Live 'keep'; New-Item -ItemType Directory -Force $KeepRoot | Out-Null
$log = Join-Path $Out 'hangdump.log'
$tmp = (Join-Path $env:TEMP 'claude\a3f7969d7e295d2c\0e4e5aca-1201-4d40-9429-de624fa8980a\scratchpad')   # rundll32 MiniDump: no spaces in the path
$seen = @{}
$early = @{}     # pid -> dumped by the early trigger (rev 5)
$off = @{}        # source path|pid -> bytes already copied
$cur = $null      # the DCS start being kept: @{ Pid; Dir; Seen; Bin }
$end = (Get-Date).AddMinutes($Minutes)
function L([string]$t) { "$(Get-Date -Format s) $t" | Add-Content $log }
function Newest-Round { Get-ChildItem $Runs -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{8}-\d{4}(-\d+)?$' } | Sort-Object Name -Descending | Select-Object -First 1 }
function Append-New([string]$Src, [string]$Dst, [long]$Start = 0) {
  $k = "$Src|$($cur.Pid)"
  if (-not $off.ContainsKey($k)) { $off[$k] = $Start }
  try {
    $fs = [IO.File]::Open($Src, 'Open', 'Read', 'ReadWrite,Delete')
    try {
      if ($fs.Length -lt $off[$k]) { $off[$k] = 0 }   # rotated / rewritten
      $n = $fs.Length - $off[$k]; if ($n -le 0) { return }
      [void]$fs.Seek($off[$k], 'Begin'); $buf = New-Object byte[] $n; $r = $fs.Read($buf, 0, $n)
      $o = [IO.File]::Open($Dst, 'Append', 'Write', 'Read'); try { $o.Write($buf, 0, $r) } finally { $o.Dispose() }
      $off[$k] += $r
    } finally { $fs.Dispose() }
  } catch { }
}
function Keep-Logs {
  $p = Get-Process DCS -ErrorAction SilentlyContinue | Select-Object -First 1
  if (-not $p) { if ($cur) { L "keep pid $($cur.Pid): DCS gone, logs in $($cur.Dir)"; $script:cur = $null }; return }
  if (-not $cur -or $cur.Pid -ne $p.Id) {
    $r = Newest-Round; $rn = $(if ($r) { $r.Name } else { 'no-round' })
    $d = Join-Path $KeepRoot "$rn\pid$($p.Id)"; New-Item -ItemType Directory -Force $d | Out-Null
    $bin = $null; try { $bin = Split-Path $p.Path } catch { }
    $pv = Get-ChildItem (Join-Path $Local 'Pimax\runtime\pvr_srv_log_*.txt') -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
    $script:cur = @{ Pid = $p.Id; Dir = $d; Seen = Get-Date; Started = $p.StartTime; Bin = $bin; Round = $r; Pvr = $pv; PvrStart = $(if ($pv) { $pv.Length } else { 0 }) }
    L "keep pid $($p.Id) started $($p.StartTime.ToString('s')) round $rn bin $bin pimax $(if ($pv) { "$($pv.Name)@$($pv.Length)" } else { 'none' })"
  }
  $src = @()
  if ($cur.Bin) {
    $src += @(Get-Item -LiteralPath (Join-Path $cur.Bin 'CheekyFoveatedDLSS-Loader.log') -ErrorAction SilentlyContinue)
    $src += @(Get-ChildItem -LiteralPath (Join-Path $cur.Bin 'CheekyFoveatedDLSS') -Filter '*.log' -File -ErrorAction SilentlyContinue)
  }
  $src += @(Get-ChildItem -LiteralPath $Temp -Filter "CheekyOpenXR-$($cur.Pid)-*.log" -File -ErrorAction SilentlyContinue)
  $src += @(Get-ChildItem -LiteralPath $Temp -Filter 'CheekyFoveatedDLSS_crash*.log' -File -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $cur.Started })
  if ($cur.Round) { $src += @(Get-ChildItem -LiteralPath (Join-Path $cur.Round.FullName 'rig') -Filter "ofxr-bridge-flight-*-pid$($cur.Pid).log" -File -Recurse -Depth 4 -ErrorAction SilentlyContinue) }
  $src += @(Get-ChildItem (Join-Path $Local 'DcsControl\managed\profiles\*\ofxr') -Filter "ofxr-bridge-flight-*-pid$($cur.Pid).log" -File -ErrorAction SilentlyContinue)
  foreach ($f in $src) {
    # bin Cheeky logs are appended across starts: the first copy starts at the file's length when the start was seen,
    # minus 256 KB (more than DCS writes in the <= 10 s before the start is seen)
    $st = $(if ($cur.Bin -and $f.FullName.StartsWith($cur.Bin)) { [Math]::Max(0, $f.Length - 256KB) } else { 0 })
    Append-New $f.FullName (Join-Path $cur.Dir $f.Name) $st
  }
  $pv = Get-ChildItem (Join-Path $Local 'Pimax\runtime\pvr_srv_log_*.txt') -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
  if ($pv) { Append-New $pv.FullName (Join-Path $cur.Dir $pv.Name) $(if ($cur.Pvr -and $pv.FullName -eq $cur.Pvr.FullName) { [Math]::Max(0, $cur.PvrStart - 64KB) } else { 0 }) }
}
function Early-Stall {
  # rev 5: dump at the stall itself, not 45 s later at the rig's autostart timeout (the rig closes DCS ~100 s after that
  # line; a full dump takes 60-200 s). Trigger: the Pimax server log has >= 2 consecutive frameIndex
  # "wait rendering complete event failed:258" lines for the running DCS pid since the start was seen, and DCS's window
  # is not responding >= 15 s after the last of them (healthy starts today: 0-1 such line, never 2 consecutive).
  if (-not $cur -or -not $cur.Pvr -or $early[$cur.Pid]) { return $null }
  $pv = $cur.Pvr.FullName
  try {
    $fs = [IO.File]::Open($pv, 'Open', 'Read', 'ReadWrite,Delete')
    try { $st = [Math]::Max(0, $cur.PvrStart - 64KB); [void]$fs.Seek($st, 'Begin'); $sr = New-Object IO.StreamReader($fs); $txt = $sr.ReadToEnd() } finally { $fs.Dispose() }
  } catch { return $null }
  $rx = [regex]"\[(\d\d-\d\d-\d\d \d\d:\d\d:\d\d\.\d+)\]\[\d+\]\[warn\]\[PSRV\] pid\[$($cur.Pid)\] event\[[0-9A-Fa-f]+\] frameIndex: (\d+) wait rendering complete event failed:258"
  $prev = -10; $run = 0; $best = 0; $lastT = $null
  foreach ($m in $rx.Matches($txt)) { $fi = [int]$m.Groups[2].Value; if ($fi -eq $prev + 1) { $run++ } else { $run = 1 }; $prev = $fi; if ($run -gt $best) { $best = $run }; $lastT = $m.Groups[1].Value }
  if ($best -lt 2) { return $null }
  $lt = [datetime]::ParseExact($lastT, 'yy-MM-dd HH:mm:ss.fff', $null)
  if (((Get-Date) - $lt).TotalSeconds -lt 15) { return $null }
  $p = Get-Process -Id $cur.Pid -ErrorAction SilentlyContinue
  if (-not $p -or $p.Responding) { return $null }
  $early[$cur.Pid] = $true
  return "early:pid$($cur.Pid):258x$best@$lastT"
}
function Dump($p, [string]$Key, [string]$Round, [string]$Kind) {
  $name = "DCS-{0}-{1}-{2}-{3}.dmp" -f $Round, $p.Id, (Get-Date -Format HHmmss), $Kind
  $t0 = Get-Date
  # rev 4: wait for rundll32 itself to exit (rev 3 waited for the file to stop growing for 6 s: a full dump pauses longer
  # than that, 20261211-1025 pid 38184 was copied at 10.8 of 48.2 GB)
  $rp = Start-Process -FilePath rundll32.exe -ArgumentList @('C:\Windows\System32\comsvcs.dll,', 'MiniDump', "$($p.Id)", "$tmp\$name", $Kind) -PassThru -WindowStyle Hidden
  if (-not $rp.WaitForExit(900000)) { L "$Key $Kind dump: rundll32 still running after 900 s" }
  $f = Join-Path $Out $name
  if (Test-Path "$tmp\$name") { & icacls.exe "$tmp\$name" /grant "${env:USERNAME}:R" | Out-Null; Copy-Item "$tmp\$name" $f -Force; Remove-Item "$tmp\$name" -Force -ErrorAction SilentlyContinue }   # comsvcs writes an admin/SYSTEM-only ACL
  L "$Key pid $($p.Id) $Kind dump in $([int]((Get-Date) - $t0).TotalSeconds) s, DCS alive after: $([bool](Get-Process -Id $p.Id -ErrorAction SilentlyContinue)): $f $(if (Test-Path $f) { (Get-Item $f).Length } else { 'not written' })"
}
L "watcher start (rev 5: early trigger on Pimax 258 x2 + not responding, mini + full dumps (wait for rundll32), every runner-N.txt, logs of every start in keep\)"
# failures already in the newest round at start are not dumped again (DCS may be another start by now)
$r0 = Newest-Round
if ($r0) { Get-ChildItem -LiteralPath $r0.FullName -Filter 'runner-*.txt' -ErrorAction SilentlyContinue | ForEach-Object {
  Select-String -LiteralPath $_.FullName -Pattern 'FAILED: (rig autostart did not start|DCS frozen)' -ErrorAction SilentlyContinue } | ForEach-Object {
  $seen["$($r0.Name):$([IO.Path]::GetFileNameWithoutExtension($_.Path)):$($_.LineNumber)"] = $true; L "seen at start: $($r0.Name) $([IO.Path]::GetFileName($_.Path)):$($_.LineNumber)" } }
while ((Get-Date) -lt $end) {
  Start-Sleep -Seconds 3
  if ((Get-Date).Second % 10 -lt 3) { Keep-Logs }
  $ek = Early-Stall
  if ($ek) {
    $p = Get-Process -Id $cur.Pid -ErrorAction SilentlyContinue
    if ($p) {
      $rn = $(if ($cur.Round) { $cur.Round.Name } else { 'no-round' })
      L "$ek pid $($p.Id) responding $($p.Responding): dumping (early trigger)"
      Keep-Logs; Dump $p $ek $rn 'mini'
      $p2 = Get-Process -Id $p.Id -ErrorAction SilentlyContinue
      if ($p2) { Dump $p2 $ek $rn 'full' } else { L "$ek DCS gone before the full dump" }
      Keep-Logs
    }
  }
  $r = Newest-Round
  if (-not $r) { continue }
  # rev 3: every runner-N.txt (one runner per playlist item), not only runner-1.txt
  $hits = @(Get-ChildItem -LiteralPath $r.FullName -Filter 'runner-*.txt' -ErrorAction SilentlyContinue | ForEach-Object {
    Select-String -LiteralPath $_.FullName -Pattern 'FAILED: (rig autostart did not start|DCS frozen)' -ErrorAction SilentlyContinue })
  foreach ($h in $hits) {
    $key = "$($r.Name):$([IO.Path]::GetFileNameWithoutExtension($h.Path)):$($h.LineNumber)"
    if ($seen[$key]) { continue }
    $seen[$key] = $true
    $p = Get-Process DCS -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $p) { L "$key DCS gone, no dump"; continue }
    if ($early[$p.Id]) { L "$key pid $($p.Id): already dumped by the early trigger"; continue }
    L "$key pid $($p.Id) responding $($p.Responding): dumping"
    Keep-Logs
    Dump $p $key $r.Name 'mini'
    $p2 = Get-Process -Id $p.Id -ErrorAction SilentlyContinue
    if ($p2) { Dump $p2 $key $r.Name 'full' } else { L "$key DCS gone before the full dump" }
    Keep-Logs
  }
}
L 'watcher end'
