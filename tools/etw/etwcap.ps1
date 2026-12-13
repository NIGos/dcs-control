#Requires -Version 7
<#
.SYNOPSIS
  One ETW capture with the Windows Performance Toolkit's xperf, for the rig (G2 / G5 / G7 / G8b). Measure only.

.DESCRIPTION
  pwsh -File tools\etw\etwcap.ps1 -Profile <name> -Out <folder> -Seconds <s> [-NoExport] [-Symbols]
  pwsh -File tools\etw\etwcap.ps1 -ExportOnly <folder> [-Symbols]
  pwsh -File tools\etw\etwcap.ps1 -List

  Profiles (xperf sessions; nothing else on the machine changes):
    gpuqueue    G2   kernel LOADER+PROC_THREAD+CSWITCH+DISPATCHER, Microsoft-Windows-DxgKrnl 0x826 level 5 (GPUView
                     "light": queue and DMA packets, VSync) with its scheduler-state rundown 0x04000000 at start and
                     stop (GPUView's SchedulingLog session), the DcsControl-Bench markers
    dpcisr      G5   kernel LOADER+PROC_THREAD+CSWITCH+DISPATCHER+PROFILE+DPC+INTERRUPT, stacks on Profile, CSwitch,
                     ReadyThread; markers
    mainstacks  G7   kernel LOADER+PROC_THREAD+CSWITCH+DISPATCHER+PROFILE, stacks on Profile, CSwitch, ReadyThread;
                     markers
    pmc         G8b  kernel LOADER+PROC_THREAD+CSWITCH, hardware counters InstructionRetired,TotalCycles on every
                     CSwitch (xperf -pmc ... CSWITCH strict); markers
    vidmm       G1   kernel LOADER+PROC_THREAD, Microsoft-Windows-DxgKrnl Base|Resource|Memory (0xC1) level 5, with a
                     rundown (-capturestate, same keywords) at start and stop: the allocations that exist and their
                     owners, eviction / residency traffic in between (VRAM audit G1). Parser: vidmm.py
    rtmiss      R1.4B kernel LOADER+PROC_THREAD+CSWITCH+PMC_PROFILE, samples with stacks on TotalCycles (every 5 M),
                     FRRetiredx86Instructions (5 M), DCAccess (2 M) and ICMiss (20 k); intervals set for the run, back
                     to 65536 / timer 10000 after. On this Ryzen 7 9800X3D DcacheMisses and CacheMisses give no
                     samples (checked 2026-12-07): memory-boundness is read as low IPC with many data-cache accesses
                     is the terrain item loop memory-bound (REVIEW-2 1.4 route B)

  The script works where the rig's "sidescript" step calls it ({ script, name, seconds, args }): a medium-integrity,
  hidden, below-normal pwsh with -Out and -Seconds. It relaunches itself elevated with no window (Start-Process -Verb
  RunAs -WindowStyle Hidden; this PC's UAC elevates silently) and waits for it. The elevated part only starts the
  sessions, waits, writes a Sync marker every second (QPC in the payload: the clock link to marks.tsv, the payload's
  frame-block TSV and gap_passes.csv), stops and merges. Its own log is <Out>\etwcap.log, its result
  <Out>\status.json (ok, profile, seconds, etl, sizeMb, eventsLost, why). In `finally` every session it started is
  stopped, whatever happened; at the start a session of ours left by a killed run is stopped, a kernel logger owned
  by anyone else makes the run refuse (status busy) instead of stopping theirs.

  Export (not elevated, below normal): xperf -a dumper -add_rawdata -add_fieldnames -> <Out>\dump.txt, the input of
  gpuqueue.py / dpcisr.py / mainstacks.py / pmcblocks.py. -Symbols adds -symbols with
  _NT_SYMBOL_PATH = srv*<repo>\.cache\symbols*https://msdl.microsoft.com/download/symbols (Microsoft symbol server:
  downloads PDBs on first use; approved for this round; cache DCSC_SYMBOL_CACHE, else the main checkout's .cache\symbols;
  NVIDIA's symbol server too). -NoExport skips it: use it inside a flight (the dumper is
  CPU-heavy), then -ExportOnly after the flight.

  Locations: -Wpt (DCSC_WPT, default %ProgramFiles(x86)%\Windows Kits\10\Windows Performance Toolkit).
  Exit codes: 0 ok, 1 failed (see status.json), 2 busy (a kernel logger of someone else), 3 bad arguments.
#>
param(
  [string]$Profile = '',
  [string]$Out = '',
  [int]$Seconds = 0,
  [switch]$NoExport,
  [string]$Export = '',   # 'later' = -NoExport (for the rig's sidescript step, which passes -Key value pairs only)
  [switch]$Symbols,
  [string]$ExportOnly = '',
  [switch]$List,
  [string]$Wpt = '',
  [switch]$Elevated,
  [int]$BufferMb = 0,
  [string]$DxgKeywords = '0x8801',
  [string]$PmcSources = ''
)
$ErrorActionPreference = 'Stop'
if ($Export -eq 'later') { $NoExport = [switch]::Present }
# the pilot uses the PC (artifacts\.lane\pilot-busy.flag, DCSC_PILOT_BUSY): no capture (it would record his programs)
function Get-BusyFlag {
  if ($env:DCSC_PILOT_BUSY) { return $env:DCSC_PILOT_BUSY }
  $common = (& git -C $PSScriptRoot rev-parse --path-format=absolute --git-common-dir 2>$null)
  $top = if ($common) { Split-Path -Parent $common } else { Split-Path -Parent (Split-Path -Parent $PSScriptRoot) }
  Join-Path $top 'artifacts\.lane\pilot-busy.flag'
}
if (-not $ExportOnly -and -not $List -and (Test-Path -LiteralPath (Get-BusyFlag))) {
  Write-Host "pilot busy ($(Get-BusyFlag) exists): no capture"
  if ($Out) { New-Item -ItemType Directory -Force -Path $Out | Out-Null; @{ ok = $false; busy = $true; why = 'pilot-busy.flag' } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $Out 'status.json') -Encoding utf8 }
  exit 2
}
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $Wpt) { $Wpt = if ($env:DCSC_WPT) { $env:DCSC_WPT } else { Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\Windows Performance Toolkit' } }
$xperf = Join-Path $Wpt 'xperf.exe'
$dxg = '802ec45a-1e99-4b83-9920-87c98277ba9d'   # Microsoft-Windows-DxgKrnl

# DcsControl-Bench: a self-describing EventSource. Its GUID is the EventSource/TraceLogging name hash of
# "DcsControl-Bench" (etwlib.provider_guid gives the same; the payload's TraceLogging provider uses the same name).
$benchSrc = @'
using System;
using System.Diagnostics.Tracing;
[EventSource(Name = "DcsControl-Bench")]
public sealed class DcsControlBench : EventSource {
  public DcsControlBench() : base(EventSourceSettings.EtwSelfDescribingEventFormat) {}
  public static readonly DcsControlBench Log = new DcsControlBench();
  [EventData] public struct SyncData { public long qpc { get; set; } public int seq { get; set; } }
  public void Sync(long qpc, int seq) { Write("Sync", new EventSourceOptions { Level = EventLevel.Informational }, new SyncData { qpc = qpc, seq = seq }); }
}
'@

$Profiles = [ordered]@{
  gpuqueue   = @{ g = 'G2';  kernel = 'LOADER+PROC_THREAD+CSWITCH+DISPATCHER'; stack = ''; pmc = ''; dxc = "${dxg}:KW:5"; sched = "${dxg}:0x04000000:5"; sec = 10 }
  dpcisr     = @{ g = 'G5';  kernel = 'LOADER+PROC_THREAD+CSWITCH+DISPATCHER+PROFILE+DPC+INTERRUPT'; stack = 'Profile+CSwitch+ReadyThread'; pmc = ''; dxc = ''; sched = ''; sec = 20 }
  mainstacks = @{ g = 'G7';  kernel = 'LOADER+PROC_THREAD+CSWITCH+DISPATCHER+PROFILE'; stack = 'Profile+CSwitch+ReadyThread'; pmc = ''; dxc = ''; sched = ''; sec = 30 }
  pmc        = @{ g = 'G8b'; kernel = 'LOADER+PROC_THREAD+CSWITCH'; stack = ''; pmc = 'InstructionRetired,TotalCycles'; dxc = ''; sched = ''; sec = 120 }
  vidmm      = @{ g = 'G1';  kernel = 'LOADER+PROC_THREAD'; stack = ''; pmc = ''; dxc = "${dxg}:0xC1:5"; sched = ''; rundown = "${dxg}:0xC1:5"; sec = 20 }
  rtmiss     = @{ g = 'R1.4B'; kernel = 'LOADER+PROC_THREAD+CSWITCH+PMC_PROFILE'; stack = 'PmcInterrupt'; pmc = ''; pmcprofile = 'TotalCycles,FRRetiredx86Instructions,DCAccess,ICMiss'; profint = @(@('TotalCycles', 5000000), @('FRRetiredx86Instructions', 5000000), @('DCAccess', 2000000), @('ICMiss', 20000)); dxc = ''; sched = ''; sec = 15 }
}
$Sessions = @('DcsCtlUser', 'DcsCtlSched')   # ours; the kernel one is "NT Kernel Logger"

if ($List) { foreach ($k in $Profiles.Keys) { $p = $Profiles[$k]; "{0,-11} {1,-4} kernel {2}{3}{4}{5} (default {6} s)" -f $k, $p.g, $p.kernel, $(if ($p.stack) { " stacks $($p.stack)" }), $(if ($p.pmc) { " pmc $($p.pmc)" }), $(if ($p.dxc) { ' + DxgKrnl' }), $p.sec }; exit 0 }

function Write-Status([string]$dir, [hashtable]$s) { $s | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $dir 'status.json') -Encoding utf8 }
function X([string[]]$a, [string]$log) {
  $o = & $xperf @a 2>&1 | Out-String
  if ($log) { Add-Content -LiteralPath $log -Value ("{0:o} xperf {1}`n{2}" -f (Get-Date), ($a -join ' '), $o.TrimEnd()) }
  return @{ code = $LASTEXITCODE; text = $o }
}

function Invoke-Export([string]$dir) {
  $etl = Join-Path $dir 'trace.etl'
  if (-not (Test-Path -LiteralPath $etl)) { throw "no trace.etl in $dir" }
  try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch {}
  $a = @('-i', $etl, '-o', (Join-Path $dir 'dump.txt'), '-tle', '-tti', '-quiet')
  if ($Symbols) {
    # one cache per machine: DCSC_SYMBOL_CACHE, else the main checkout's .cache\symbols (a worktree's would go with it)
    $cache = $env:DCSC_SYMBOL_CACHE
    if (-not $cache) {
      $common = (& git -C $repo rev-parse --path-format=absolute --git-common-dir 2>$null)
      $main = if ($common) { Split-Path -Parent $common } else { $repo }
      $cache = Join-Path $main '.cache\symbols'
    }
    New-Item -ItemType Directory -Force -Path $cache | Out-Null
    # Microsoft's and NVIDIA's public symbol servers (official; downloads approved 2026-12-07); DCS has none
    $env:_NT_SYMBOL_PATH = "srv*$cache*https://msdl.microsoft.com/download/symbols;srv*$cache*https://driver-symbols.nvidia.com/"
    $a += @('-symbols')
  }
  $a += @('-a', 'dumper', '-add_rawdata', '-add_fieldnames')
  if ($Symbols) { $a += '-stacktimeshifting' }
  $r = X $a (Join-Path $dir 'etwcap.log')
  if ($r.code -ne 0) { throw "xperf dumper failed ($($r.code)): $($r.text)" }
  $mb = [math]::Round((Get-Item -LiteralPath (Join-Path $dir 'dump.txt')).Length / 1MB, 1)
  Write-Host "exported $dir\dump.txt ($mb MB)"
}

if ($ExportOnly) { Invoke-Export $ExportOnly; exit 0 }
if (-not $Profiles.Contains($Profile) -or -not $Out) { Write-Host "usage: -Profile $($Profiles.Keys -join '|') -Out <folder> [-Seconds s]"; exit 3 }
if (-not (Test-Path -LiteralPath $xperf)) { Write-Host "xperf.exe not found in $Wpt (Windows Performance Toolkit; -Wpt or DCSC_WPT)"; exit 1 }
$P = $Profiles[$Profile]
if ($P.dxc) { $P.dxc = $P.dxc.Replace('KW', $DxgKeywords) }
if ($PmcSources -and $P.pmcprofile) {   # "Source=interval,Source=interval" (rtmiss only)
  $P.profint = @($PmcSources -split ',' | ForEach-Object { $k, $v = $_ -split '='; ,@($k.Trim(), [int]$v) })
  $P.pmcprofile = ($P.profint | ForEach-Object { $_[0] }) -join ','
}
if ($Seconds -le 0) { $Seconds = $P.sec }
New-Item -ItemType Directory -Force -Path $Out | Out-Null
$Out = (Resolve-Path -LiteralPath $Out).Path

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
  if ($Elevated) { Write-Status $Out @{ ok = $false; profile = $Profile; why = 'elevation refused' }; exit 1 }
  $al = @('-NoProfile', '-File', "`"$PSCommandPath`"", '-Profile', $Profile, '-Out', "`"$Out`"", '-Seconds', $Seconds, '-Wpt', "`"$Wpt`"", '-Elevated', '-NoExport', '-DxgKeywords', $DxgKeywords)
  if ($PmcSources) { $al += @('-PmcSources', $PmcSources) }
  if ($BufferMb) { $al += @('-BufferMb', $BufferMb) }
  Remove-Item -LiteralPath (Join-Path $Out 'status.json') -ErrorAction SilentlyContinue
  try { $p = Start-Process -FilePath (Get-Process -Id $PID).Path -ArgumentList $al -Verb RunAs -WindowStyle Hidden -PassThru -Wait }
  catch { Write-Status $Out @{ ok = $false; profile = $Profile; why = "elevation failed: $($_.Exception.Message)" }; exit 1 }
  $st = Get-Content -LiteralPath (Join-Path $Out 'status.json') -Raw -ErrorAction SilentlyContinue | ConvertFrom-Json
  if (-not $st) { Write-Host "no status.json from the elevated part (exit $($p.ExitCode))"; exit 1 }
  Write-Host ("capture {0}: {1}{2}" -f $Profile, $(if ($st.ok) { "ok, $($st.sizeMb) MB, events lost $($st.eventsLost)" } else { 'FAILED' }), $(if ($st.why) { " ($($st.why))" }))
  if (-not $st.ok) { exit $(if ($st.busy) { 2 } else { 1 }) }
  if (-not $NoExport) { Invoke-Export $Out }
  exit 0
}

# ---------------- elevated part ----------------
$log = Join-Path $Out 'etwcap.log'
$status = @{ ok = $false; profile = $Profile; g = $P.g; seconds = $Seconds; etl = ''; sizeMb = 0; eventsLost = $null; why = ''; busy = $false; syncs = 0; benchGuid = '' }
$started = @()
$kfile = Join-Path $Out 'k.etl'; $ufile = Join-Path $Out 'u.etl'; $sfile = Join-Path $Out 's.etl'; $etl = Join-Path $Out 'trace.etl'
try {
  Add-Type -TypeDefinition $benchSrc -Language CSharp
  $bench = [DcsControlBench]::Log
  $guid = [System.Diagnostics.Tracing.EventSource]::GetGuid([DcsControlBench]).ToString()
  $status.benchGuid = $guid
  # leftovers: ours are stopped; a kernel logger that is not ours means someone else is tracing
  $loggers = (X @('-loggers') $log).text
  foreach ($s in $Sessions) { if ($loggers -match "Logger Name\s*:\s*$s\b") { X @('-stop', $s) $log | Out-Null } }
  if ($loggers -match 'Logger Name\s*:\s*NT Kernel Logger') {
    $mark = Join-Path $env:TEMP 'dcsctl-etwcap.owner'
    if ((Test-Path -LiteralPath $mark) -and ((Get-Date) - (Get-Item -LiteralPath $mark).LastWriteTime).TotalHours -lt 12) { X @('-stop') $log | Out-Null }
    else { $status.busy = $true; throw 'the NT Kernel Logger is in use by another tool: not stopped, nothing captured' }
  }
  $buf = if ($BufferMb) { $BufferMb } else { 1024 }
  $bufs = @('-BufferSize', '1024', '-MinBuffers', '120', '-MaxBuffers', [string][math]::Max(120, $buf))
  $ka = @('-on', $P.kernel) + $bufs + @('-f', $kfile)
  if ($P.stack) { $ka += @('-stackwalk', $P.stack) }
  if ($P.pmc) { $ka += @('-pmc', $P.pmc, 'CSWITCH', 'strict') }
  if ($P.pmcprofile) {
    # the defaults (65536 events) give ~1 M samples/s with stacks (2.3 GB in 2 s on this PC): set larger intervals for
    # the run; the finally block puts every source back to 65536 and the timer to 10000 (xperf -pmcsources defaults)
    foreach ($pi in $P.profint) { $r = X @('-SetProfInt', $pi[0], [string]$pi[1]) $log; if ($r.code -ne 0) { throw "SetProfInt $($pi[0]): $($r.text.Trim())" } }
    $started += 'profint'
    $ka += @('-PmcProfile', $P.pmcprofile)
  }
  Set-Content -LiteralPath (Join-Path $env:TEMP 'dcsctl-etwcap.owner') -Value $Out
  $r = X $ka $log; if ($r.code -ne 0) { throw "kernel session: $($r.text.Trim())" }
  $started += 'kernel'
  $user = "${guid}::4"
  if ($P.dxc) { $user = "$($P.dxc)+$user" }
  $r = X (@('-start', 'DcsCtlUser', '-on', $user) + $bufs + @('-f', $ufile)) $log; if ($r.code -ne 0) { throw "user session: $($r.text.Trim())" }
  $started += 'DcsCtlUser'
  if ($P.sched) {
    $r = X (@('-start', 'DcsCtlSched', '-on', $P.sched) + $bufs + @('-f', $sfile)) $log; if ($r.code -ne 0) { throw "scheduler session: $($r.text.Trim())" }
    $started += 'DcsCtlSched'
    X @('-capturestate', 'DcsCtlSched', $P.sched) $log | Out-Null
    X @('-capturestate', 'DcsCtlUser', $P.dxc) $log | Out-Null
  }
  if ($P.rundown) { X @('-capturestate', 'DcsCtlUser', $P.rundown) $log | Out-Null }   # vidmm: allocations that exist now
  $sw = [Diagnostics.Stopwatch]::StartNew(); $seq = 0
  while ($sw.Elapsed.TotalSeconds -lt $Seconds) {
    $bench.Sync([Diagnostics.Stopwatch]::GetTimestamp(), $seq); $seq++
    Start-Sleep -Milliseconds 1000
  }
  $bench.Sync([Diagnostics.Stopwatch]::GetTimestamp(), $seq); $seq++
  $status.syncs = $seq
  if ($P.sched) { X @('-capturestate', 'DcsCtlSched', $P.sched) $log | Out-Null }
  if ($P.rundown) { X @('-capturestate', 'DcsCtlUser', $P.rundown) $log | Out-Null }   # vidmm: and at the end
  $files = @($kfile)
  foreach ($s in @('DcsCtlSched', 'DcsCtlUser')) { if ($started -contains $s) { X @('-stop', $s) $log | Out-Null; $started = $started | Where-Object { $_ -ne $s } } }
  $r = X @('-stop') $log; $started = $started | Where-Object { $_ -ne 'kernel' }
  if ($r.text -match 'Events Lost\s*:\s*(\d+)') { $status.eventsLost = [int]$Matches[1] }
  $parts = @($kfile, $ufile) + $(if ($P.sched) { @($sfile) } else { @() })
  $r = X (@('-merge') + $parts + @($etl)) $log
  if ($r.code -ne 0 -or -not (Test-Path -LiteralPath $etl)) { throw "merge failed: $($r.text.Trim())" }
  foreach ($f in $parts) { Remove-Item -LiteralPath $f -ErrorAction SilentlyContinue }
  $status.etl = $etl; $status.sizeMb = [math]::Round((Get-Item -LiteralPath $etl).Length / 1MB, 1); $status.ok = $true
}
catch { $status.why = $_.Exception.Message; Add-Content -LiteralPath $log -Value ("{0:o} ERROR {1}" -f (Get-Date), $status.why) }
finally {
  foreach ($s in @('DcsCtlSched', 'DcsCtlUser')) { if ($started -contains $s) { try { X @('-stop', $s) $log | Out-Null } catch {} } }
  if ($started -contains 'kernel') { try { X @('-stop') $log | Out-Null } catch {} }
  if ($P.profint) { foreach ($pi in $P.profint) { try { X @('-SetProfInt', $pi[0], '65536') $log | Out-Null } catch {} }; try { X @('-SetProfInt', '10000') $log | Out-Null } catch {} }
  Remove-Item -LiteralPath (Join-Path $env:TEMP 'dcsctl-etwcap.owner') -ErrorAction SilentlyContinue
  $left = (X @('-loggers') '').text
  $ours = @($Sessions | Where-Object { $left -match "Logger Name\s*:\s*$_\b" })
  # 2026-12-09: back-to-back captures reuse the session names; a session still listed here may be the NEXT capture's
  # (it started after our stop). Only a session that still writes into this capture's folder is ours.
  $ours = @($ours | Where-Object { $q = (& logman query $_ -ets 2>$null | Out-String); -not ($q -match '(?m)^[ \t]*Output Location:[ \t]*(\S[^\r\n]*?)[ \t]*\r?$') -or $Matches[1].StartsWith($Out.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase) })
  if ($ours) { $status.why += " (sessions still running after stop: $($ours -join ', '))"; $status.ok = $false }
  Write-Status $Out $status
}
exit $(if ($status.ok) { 0 } elseif ($status.busy) { 2 } else { 1 })
