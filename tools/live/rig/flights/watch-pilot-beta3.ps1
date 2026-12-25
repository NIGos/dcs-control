# The pilot flies beta3 himself (2026-12-25): copies the logs of each DCS start into a folder of its own, because the next start (and the
# app's restore) replaces them. Reads and copies only. Ends after -Starts finished starts, or -Hours without them.
param([int]$Starts = 2, [double]$Hours = 5, [string]$Out = "$PSScriptRoot\pilot-beta3-$(Get-Date -Format 'yyyyMMdd-HHmm')", [string]$Process = 'DCS')
$ErrorActionPreference = 'Continue'
try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch {}
$dcs = $env:DCS_ROOT
function Save([string]$To, [datetime]$Since) {
  $src = @(Get-ChildItem $dcs -Directory -Filter 'bin*' | ForEach-Object { Get-ChildItem $_.FullName -Recurse -Depth 2 -File -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^(Cheeky|ofxr|OFXR|xrfg).*\.(log|ini|json)$' } })
  $src += @(Get-ChildItem "$env:LOCALAPPDATA\Quad-Views-Foveated" -File -ErrorAction SilentlyContinue)
  $src += @(Get-ChildItem "$env:LOCALAPPDATA\DcsControl" -Recurse -Depth 3 -File -Filter '*.log' -ErrorAction SilentlyContinue)
  $src += @(Get-ChildItem "$env:USERPROFILE\Saved Games\DCS\Logs" -File -Filter 'dcs.log' -ErrorAction SilentlyContinue)
  $src += @(Get-ChildItem "$env:USERPROFILE\Saved Games\DCS\Scripts\DcsQvCull" -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -in '.log', '.ini', '.json' })
  $n = 0
  foreach ($f in $src) {
    # The date of a file that is still open lags behind in the folder's list: Cheeky's logs (appended start after start) are always taken.
    if ($f.LastWriteTime -lt $Since -and $f.Extension -eq '.log' -and $f.Name -notmatch '^Cheeky') { continue }
    $sub = if ($f.Name -match '^Cheeky') { 'cheeky' } elseif ($f.FullName -match 'Quad-Views') { 'qv' } else { 'other' }
    $d = New-Item -ItemType Directory -Force (Join-Path $To $sub)
    try { $i = [IO.File]::Open($f.FullName, 'Open', 'Read', 'ReadWrite, Delete'); $o = [IO.File]::Create((Join-Path $d.FullName $f.Name)); $i.CopyTo($o); $o.Dispose(); $i.Dispose(); $n++ } catch { if ($o) { $o.Dispose() }; if ($i) { $i.Dispose() } }
    $i = $o = $null
  }
  $n
}
New-Item -ItemType Directory -Force $Out | Out-Null
"waiting for DCS; copies go to $Out"
$end = (Get-Date).AddHours($Hours); $done = 0
while ((Get-Date) -lt $end -and $done -lt $Starts) {
  $p = Get-Process $Process -ErrorAction SilentlyContinue | Select-Object -First 1
  if (-not $p) { Start-Sleep 5; continue }
  $k = $done + 1; $t0 = $p.StartTime.AddMinutes(-2); $to = Join-Path $Out "start$k"
  "start $k at $($p.StartTime.ToString('HH:mm:ss'))"
  $lap = 0
  while (-not $p.HasExited) { Start-Sleep 5; if (++$lap % 6 -eq 0) { [void](Save $to $t0) } }
  $n = Save $to $t0
  "end of start $k at $(Get-Date -Format 'HH:mm:ss'), $n files copied"
  $done++
}
if ($done -lt $Starts) { "ended after $Hours h with $done start(s)" }
Get-ChildItem $Out -Recurse -File | ForEach-Object { "$($_.FullName.Substring($Out.Length + 1)) $($_.Length)" }
