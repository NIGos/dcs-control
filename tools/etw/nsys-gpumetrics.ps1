#Requires -Version 7
<#
.SYNOPSIS
  G2 / G4: NVIDIA hardware counters (Nsight Systems GPU metrics, gb20x) for a few seconds, elevated, for the rig.

.DESCRIPTION
  pwsh -File tools\etw\nsys-gpumetrics.ps1 -Out <folder> -Seconds <s> [-Set gb20x] [-Hz 10000] [-NoExport | -Export later]
  pwsh -File tools\etw\nsys-gpumetrics.ps1 -ExportOnly <folder>

  The recipe of R26 9.3: nsys profile --trace=none --gpu-metrics-devices=all --gpu-metrics-set=gb20x
  --gpu-metrics-frequency=10000 around a dummy process that lives -Seconds (the counters are system-wide; DCS is not
  started or attached). The counters need an elevated process on this PC (without it nsys answers
  ERR_NVGPUCTRPERM); no driver setting is changed: the script relaunches itself elevated with no window, like
  etwcap.ps1, and works as the rig's "sidescript" step ({ script, name, seconds }).
  Pair it with the payload's pass intervals on the QPC clock ([Suite] GapAttrib + GapAttribDump, gap_passes.csv,
  or the instr agent's port of it) and read both with nsys_passes.py.

  Output in <Out>: gpumetrics.nsys-rep, gpumetrics.sqlite (export, not elevated, below normal), nsys.log, status.json.
  Locations: -Nsys (DCSC_NSYS, default the newest %ProgramFiles%\NVIDIA Corporation\Nsight Systems *\target-windows-x64\nsys.exe).
  Exit: 0 ok, 1 failed (status.json says why).
#>
param([string]$Out = '', [int]$Seconds = 8, [string]$Set = 'gb20x', [int]$Hz = 10000, [switch]$NoExport, [string]$Export = '',
  [string]$ExportOnly = '', [string]$Nsys = '', [switch]$Elevated)
$ErrorActionPreference = 'Stop'
if ($Export -eq 'later') { $NoExport = [switch]::Present }   # the rig's sidescript passes -Key value pairs only
# the pilot uses the PC (artifacts\.lane\pilot-busy.flag, DCSC_PILOT_BUSY): no capture (it would record his programs)
function Get-BusyFlag {
  if ($env:DCSC_PILOT_BUSY) { return $env:DCSC_PILOT_BUSY }
  $common = (& git -C $PSScriptRoot rev-parse --path-format=absolute --git-common-dir 2>$null)
  $top = if ($common) { Split-Path -Parent $common } else { Split-Path -Parent (Split-Path -Parent $PSScriptRoot) }
  Join-Path $top 'artifacts\.lane\pilot-busy.flag'
}
if (-not $ExportOnly -and (Test-Path -LiteralPath (Get-BusyFlag))) { Write-Host "pilot busy ($(Get-BusyFlag) exists): no capture"; exit 2 }
if (-not $Nsys) {
  $Nsys = $env:DCSC_NSYS
  if (-not $Nsys) {
    $Nsys = Get-ChildItem -Path (Join-Path $env:ProgramFiles 'NVIDIA Corporation') -Filter 'Nsight Systems *' -Directory -ErrorAction SilentlyContinue |
      Sort-Object Name -Descending | ForEach-Object { Join-Path $_.FullName 'target-windows-x64\nsys.exe' } | Where-Object { Test-Path $_ } | Select-Object -First 1
  }
}
function Write-Status([string]$dir, [hashtable]$s) { $s | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $dir 'status.json') -Encoding utf8 }
function Invoke-Export([string]$dir) {
  try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch {}
  $rep = Join-Path $dir 'gpumetrics.nsys-rep'
  if (-not (Test-Path -LiteralPath $rep)) { throw "no gpumetrics.nsys-rep in $dir" }
  & $Nsys export --type sqlite --force-overwrite true --output (Join-Path $dir 'gpumetrics.sqlite') $rep 2>&1 | Add-Content -LiteralPath (Join-Path $dir 'nsys.log')
  if ($LASTEXITCODE -ne 0) { throw "nsys export failed ($LASTEXITCODE)" }
  Write-Host "exported $dir\gpumetrics.sqlite"
}
if (-not $Nsys -or -not (Test-Path -LiteralPath $Nsys)) { Write-Host 'nsys.exe not found (Nsight Systems; -Nsys or DCSC_NSYS)'; exit 1 }
if ($ExportOnly) { Invoke-Export $ExportOnly; exit 0 }
if (-not $Out) { Write-Host 'usage: -Out <folder> [-Seconds s]'; exit 1 }
New-Item -ItemType Directory -Force -Path $Out | Out-Null
$Out = (Resolve-Path -LiteralPath $Out).Path
$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
  if ($Elevated) { Write-Status $Out @{ ok = $false; why = 'elevation refused' }; exit 1 }
  Remove-Item -LiteralPath (Join-Path $Out 'status.json') -ErrorAction SilentlyContinue
  $al = @('-NoProfile', '-File', "`"$PSCommandPath`"", '-Out', "`"$Out`"", '-Seconds', $Seconds, '-Set', $Set, '-Hz', $Hz, '-Nsys', "`"$Nsys`"", '-Elevated', '-NoExport')
  try { Start-Process -FilePath (Get-Process -Id $PID).Path -ArgumentList $al -Verb RunAs -WindowStyle Hidden -Wait }
  catch { Write-Status $Out @{ ok = $false; why = "elevation failed: $($_.Exception.Message)" }; exit 1 }
  $st = Get-Content -LiteralPath (Join-Path $Out 'status.json') -Raw -ErrorAction SilentlyContinue | ConvertFrom-Json
  if (-not $st -or -not $st.ok) { Write-Host "nsys capture FAILED: $(if ($st) { $st.why } else { 'no status' })"; exit 1 }
  Write-Host "nsys capture ok ($($st.seconds) s, set $($st.set))"
  if (-not $NoExport) { Invoke-Export $Out }
  exit 0
}
$st = @{ ok = $false; seconds = $Seconds; set = $Set; hz = $Hz; why = ''; qpcStart = 0; qpcEnd = 0 }
$log = Join-Path $Out 'nsys.log'
try {
  $st.qpcStart = [Diagnostics.Stopwatch]::GetTimestamp()
  # dummy target: a ping that lasts -Seconds (one echo per second)
  $o = & $Nsys profile --trace=none --sample=none --cpuctxsw=none --gpu-metrics-devices=all "--gpu-metrics-set=$Set" "--gpu-metrics-frequency=$Hz" --force-overwrite true --output (Join-Path $Out 'gpumetrics') cmd /c ping -n ($Seconds + 1) 127.0.0.1 2>&1 | Out-String
  $st.qpcEnd = [Diagnostics.Stopwatch]::GetTimestamp()
  Add-Content -LiteralPath $log -Value $o
  if ($o -match 'ERR_NVGPUCTRPERM|Insufficient privilege') { throw 'GPU counters refused (ERR_NVGPUCTRPERM) even elevated' }
  if (-not (Test-Path -LiteralPath (Join-Path $Out 'gpumetrics.nsys-rep'))) { throw "no report written: $($o.Trim() -split "`n" | Select-Object -Last 3)" }
  $st.ok = $true
}
catch { $st.why = $_.Exception.Message }
finally { Write-Status $Out $st }
exit $(if ($st.ok) { 0 } else { 1 })
