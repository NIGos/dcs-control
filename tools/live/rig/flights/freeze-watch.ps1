#Requires -Version 7
# freeze-watch.ps1 (2026-12-23): beside every flight of night-1223.ps1. DCS that loads its mission and draws no frame (2026-12-22, 20:24 to 20:46): dumps it before the rig closes it, some 90 s later.
# Frozen: 'mission loaded (briefing)' in the round's runner-1.txt is 20 s old, no FLY behind it, and no 'perf: fps=' line of 5 fps or more in the module's log since. First a small dump, then a FULL one
# (the small ones do not show who holds the driver's lock): some 20-40 GB on E:, once per night, only with 80 GB free. DCS stands still meanwhile; it was frozen anyway. Never sent anywhere, git-ignored.
#   pwsh -NoProfile -File freeze-watch.ps1 -Out <folder> -Since <ISO time> [-Full] [-Test <pid>]      ends with -Stop's file or after 60 min
param([Parameter(Mandatory)][string]$Out, [Parameter(Mandatory)][datetime]$Since, [string]$Stop = '', [switch]$Full, [int]$Test = 0, [int]$AfterSec = 20, [string]$Name = 'DCS',
  [string]$Runs = 'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs', [string]$Log = (Join-Path $env:USERPROFILE 'Saved Games\DCS\Scripts\DcsQvCull\DcsQvCull.log'))
Add-Type @'
using System;using System.IO;using System.Runtime.InteropServices;using System.Diagnostics;
public static class FreezeDump{[DllImport("dbghelp.dll",SetLastError=true)]static extern bool MiniDumpWriteDump(IntPtr h,int pid,Microsoft.Win32.SafeHandles.SafeFileHandle f,int t,IntPtr a,IntPtr b,IntPtr c);
public static string W(int pid,string o,int type){using(var p=Process.GetProcessById(pid))using(var f=File.Create(o)){return MiniDumpWriteDump(p.Handle,pid,f.SafeFileHandle,type,IntPtr.Zero,IntPtr.Zero,IntPtr.Zero)?"ok, "+(f.Length>>20)+" MB":"error "+Marshal.GetLastWin32Error();}}}
'@
[void](New-Item -ItemType Directory -Force $Out); $note = Join-Path $Out 'freeze.txt'
function Write-Dumps([int]$Id) {
  $s = Get-Date -Format 'MMdd-HHmmss'; "$s frozen, DCS pid $Id" | Add-Content $note
  "$s small: $(try { [FreezeDump]::W($Id, (Join-Path $Out "small-$s.dmp"), 0x1000) } catch { $_.Exception.Message })" | Add-Content $note
  if (-not $Full) { return }
  if (@(Get-ChildItem -LiteralPath $Out -Filter 'full-*.dmp').Count) { 'full: one is there already' | Add-Content $note; return }
  if ([IO.DriveInfo]::new((Split-Path -Qualifier $Out)).AvailableFreeSpace -lt 80GB) { 'full: NOT WRITTEN, under 80 GB free' | Add-Content $note; return }
  $t = Get-Date; "$s full: $(try { [FreezeDump]::W($Id, (Join-Path $Out "full-$s.dmp"), 0x1826) } catch { $_.Exception.Message }), $([int]((Get-Date) - $t).TotalSeconds) s" | Add-Content $note
}
if ($Test) { Write-Dumps $Test; exit 0 }
$end = (Get-Date).AddMinutes(60); $seen = @{}
while ((Get-Date) -lt $end -and -not ($Stop -and (Test-Path -LiteralPath $Stop))) {
  Start-Sleep 2
  $r = @(Get-ChildItem -LiteralPath $Runs -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{8}-\d{4}(-\d+)?$' -and $_.CreationTime -ge $Since } | Sort-Object CreationTime)[-1]; if (-not $r) { continue }
  foreach ($f in @(Get-ChildItem -LiteralPath $r.FullName -Filter 'runner-*.txt' -ErrorAction SilentlyContinue)) {
    $l = @(try { $fs = [IO.File]::Open($f.FullName, 'Open', 'Read', 'ReadWrite,Delete'); $sr = [IO.StreamReader]::new($fs); $sr.ReadToEnd() -split "`r?`n"; $sr.Dispose() } catch { })
    for ($i = $l.Count - 1; $i -ge 0 -and $l[$i] -notmatch 'mission loaded \(briefing\)'; $i--) { }
    if ($i -lt 0 -or $l[$i] -notmatch '^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d)' -or $seen["$($f.FullName)$i"]) { continue }
    $at = [datetime]$Matches[1]; if (((Get-Date) - $at).TotalSeconds -lt $AfterSec) { continue }
    if (@($l[$i..($l.Count - 1)] -match 'FLY by the rig|FLY at|cockpit').Count) { $seen["$($f.FullName)$i"] = $true; continue }
    $p = Get-Process $Name -ErrorAction SilentlyContinue | Select-Object -First 1; if (-not $p) { continue }
    $d = @(try { $fs = [IO.File]::Open($Log, 'Open', 'Read', 'ReadWrite,Delete'); [void]$fs.Seek(-[Math]::Min($fs.Length, 200000), 'End'); $sr = [IO.StreamReader]::new($fs); $sr.ReadToEnd() -split "`r?`n"; $sr.Dispose() } catch { })
    $alive = @($d | Where-Object { $_ -match '^(\d\d:\d\d:\d\d)\.\d+ perf: fps=([\d.]+)' -and [datetime]::Today.Add([timespan]$Matches[1]) -gt $at.AddSeconds(3) -and [double]::Parse($Matches[2], [cultureinfo]::InvariantCulture) -ge 5 }).Count
    $seen["$($f.FullName)$i"] = $true; if (-not $alive) { Write-Dumps $p.Id }
  }
}
