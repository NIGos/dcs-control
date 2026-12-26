#Requires -Version 7
# l1-cpusets.ps1 (2026-12-23, lead L1): the CPU sets of a few named programs, moved for a measurement and put back. Dot-sourced by l1-move.ps1 (mover and watchdog) and night-1223.ps1.
# Only a process's DEFAULT CPU SETS are written. Affinity and priority are read, never written; nothing is closed or restarted. $Record holds, per process, id + start time + what it had, and is
# on disk before that process is moved. A process is touched only when id AND start time agree, checked on the same handle that writes. A reboot clears CPU sets by itself.
if (-not ('L1.Cpu' -as [type])) { Add-Type -Namespace L1 -Name Cpu -MemberDefinition @'
[DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr OpenProcess(uint a, bool i, int id);
[DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
[DllImport("kernel32.dll", SetLastError=true)] public static extern bool GetProcessDefaultCpuSets(IntPtr h, uint[] ids, uint n, out uint need);
[DllImport("kernel32.dll", SetLastError=true)] public static extern bool SetProcessDefaultCpuSets(IntPtr h, uint[] ids, uint n);
[DllImport("kernel32.dll", SetLastError=true)] public static extern bool GetProcessAffinityMask(IntPtr h, out UIntPtr p, out UIntPtr s);
[DllImport("kernel32.dll", SetLastError=true)] public static extern bool GetProcessTimes(IntPtr h, out long c, out long e, out long k, out long u);
[DllImport("kernel32.dll", SetLastError=true)] public static extern bool GetExitCodeProcess(IntPtr h, out uint c);
[DllImport("kernel32.dll", SetLastError=true, CharSet=CharSet.Unicode)] public static extern bool QueryFullProcessImageName(IntPtr h, uint f, System.Text.StringBuilder b, ref uint n);
[DllImport("kernel32.dll", SetLastError=true)] public static extern bool GetSystemCpuSetInformation(IntPtr b, uint n, out uint len, IntPtr h, uint f);
public static uint[] Get(IntPtr h) { uint n; if (GetProcessDefaultCpuSets(h, null, 0, out n)) return new uint[0]; if (n == 0) throw new System.ComponentModel.Win32Exception(); var a = new uint[n]; if (!GetProcessDefaultCpuSets(h, a, n, out n)) throw new System.ComponentModel.Win32Exception(); return a; }
public static bool Set(IntPtr h, uint[] a) { return a == null || a.Length == 0 ? SetProcessDefaultCpuSets(h, null, 0) : SetProcessDefaultCpuSets(h, a, (uint)a.Length); }
public static uint[] Ids(int[] lps) {   // logical processors of group 0 -> CPU set ids
  uint n; GetSystemCpuSetInformation(IntPtr.Zero, 0, out n, IntPtr.Zero, 0); var b = Marshal.AllocHGlobal((int)n); var o = new System.Collections.Generic.List<uint>();
  try { if (!GetSystemCpuSetInformation(b, n, out n, IntPtr.Zero, 0)) throw new System.ComponentModel.Win32Exception();
    for (int p = 0; p < (int)n; p += Marshal.ReadInt32(b, p)) if (Marshal.ReadInt32(b, p + 4) == 0 && Marshal.ReadInt16(b, p + 12) == 0 && System.Array.IndexOf(lps, (int)Marshal.ReadByte(b, p + 14)) >= 0) o.Add((uint)Marshal.ReadInt32(b, p + 8));
  } finally { Marshal.FreeHGlobal(b); } return o.ToArray(); }
'@ }
# name -> what its path has to contain: another maker's CefSharp is not Razer's
$L1Programs = [ordered]@{ 'RazerAppEngine' = '\Razer\'; 'Razer Central' = '\Razer\'; 'CefSharp.BrowserSubprocess' = '\Razer\'; 'SimHaptic' = '\SimHaptic\' }
function Open-L1([int]$Id, [switch]$Write) { [L1.Cpu]::OpenProcess($(if ($Write) { 0x3000 } else { 0x1000 }), $false, $Id) }   # query limited (+ set limited), nothing more
function Read-L1([IntPtr]$H) {   # $null = has ended
  [long]$c = 0; [long]$e = 0; [long]$k = 0; [long]$u = 0; [uint]$x = 0; $a = [UIntPtr]::Zero; $s = [UIntPtr]::Zero
  if (-not [L1.Cpu]::GetProcessTimes($H, [ref]$c, [ref]$e, [ref]$k, [ref]$u) -or -not [L1.Cpu]::GetExitCodeProcess($H, [ref]$x) -or $x -ne 259) { return $null }
  [void][L1.Cpu]::GetProcessAffinityMask($H, [ref]$a, [ref]$s); $b = [Text.StringBuilder]::new(1024); [uint]$n = 1024; [void][L1.Cpu]::QueryFullProcessImageName($H, 0, $b, [ref]$n)
  @{ start = $c; cpu = ($k + $u) / 1e7; affinity = [string]$a.ToUInt64(); path = $b.ToString(); sets = [uint[]]@([L1.Cpu]::Get($H)) }
}
function Lock-L1([scriptblock]$Do) {   # mover, watchdog and -RestoreOnly never write at the same time
  $m = [Threading.Mutex]::new($false, 'Global\DcsControlRigL1'); $got = $false
  try { try { $got = $m.WaitOne(20000) } catch [Threading.AbandonedMutexException] { $got = $true }; if (-not $got) { throw 'the CPU-set lock is held for over 20 s' }; & $Do } finally { if ($got) { $m.ReleaseMutex() }; $m.Dispose() }
}
function Save-L1([string]$Record, $Rows) {
  $t = "$Record.new"; $f = [IO.FileStream]::new($t, 'Create'); try { $b = [Text.UTF8Encoding]::new($false).GetBytes((ConvertTo-Json -InputObject @($Rows) -Depth 4)); $f.Write($b, 0, $b.Length); $f.Flush($true) } finally { $f.Dispose() }
  [IO.File]::Move($t, $Record, $true)
}
function Read-Record([string]$Record) { @(Get-Content -LiteralPath $Record -Raw | ConvertFrom-Json) }
# Puts every process of the record back and reads it back. ok only when each is as found or has ended; then the record is renamed to *.done, else it stays for the next try.
function Restore-L1([string]$Record) {
  if (-not (Test-Path -LiteralPath $Record)) { return @{ ok = $true; text = 'CPU sets (L1): nothing to put back' } }
  Lock-L1 {
    if (-not (Test-Path -LiteralPath $Record)) { return @{ ok = $true; text = 'CPU sets (L1): nothing to put back' } }
    try { $rows = Read-Record $Record } catch { return @{ ok = $false; text = "CPU sets (L1): $Record cannot be read; a reboot clears them" } }
    $back = 0; $gone = 0; $bad = @()
    foreach ($r in $rows) {
      $h = Open-L1 $r.id; if ($h -eq [IntPtr]::Zero) { if (Get-Process -Id $r.id -ErrorAction SilentlyContinue) { $bad += "$($r.name) ($($r.id)): cannot be read" } else { $gone++ }; continue }
      try {
        $n = Read-L1 $h; if (-not $n -or $n.start -ne $r.start) { $gone++; continue }   # ended, or the id belongs to another program now
        $want = [uint[]]@($r.sets | Where-Object { $null -ne $_ })
        if (($n.sets -join ',') -ne ($want -join ',')) {
          $w = Open-L1 $r.id -Write; if ($w -eq [IntPtr]::Zero) { $bad += "$($r.name) ($($r.id)): no right to write"; continue }
          try { $m = Read-L1 $w; if ($m -and $m.start -eq $r.start) { [void][L1.Cpu]::Set($w, $want); $n = Read-L1 $w } else { $gone++; continue } } finally { [void][L1.Cpu]::CloseHandle($w) }
        }
        if (-not $n) { $gone++ } elseif (($n.sets -join ',') -ne ($want -join ',')) { $bad += "$($r.name) ($($r.id)): CPU sets '$($n.sets -join ',')', wanted '$($want -join ',')'" }
        elseif ($n.affinity -ne $r.affinity) { $bad += "$($r.name) ($($r.id)): affinity is $($n.affinity), was $($r.affinity) (not written by us)" } else { $back++ }
      } finally { [void][L1.Cpu]::CloseHandle($h) }
    }
    if ($bad.Count) { return @{ ok = $false; text = "CPU sets (L1): NOT RESTORED: $($bad -join '; ') ($back as found, $gone ended). $Record stays; a reboot clears CPU sets" } }
    [IO.File]::Move($Record, "$Record.done", $true); @{ ok = $true; text = "CPU sets (L1): RESTORED: $back as found, read back, affinity unchanged; $gone ended meanwhile" }
  }
}
