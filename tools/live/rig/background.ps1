# background.ps1 (2026-12-16): a round that flies while the pilot works at the PC. Dot-sourced by fly-r12-lib.ps1, go-fgdiag.ps1, the runner.
# The one hard rule: the foreground, the mouse and the keyboard stay the pilot's, at every moment. Windows itself holds it: the whole round (go-fgdiag,
# the runner, prep / finish, Pimax Play, DCS) runs on a Windows desktop of its own, which is never shown. A window there cannot come in front of the
# pilot's, SetCursorPos and key presses from there do not arrive, and the pilot's keys are not read there (the hotkeys of DCS and of ours neither).
# No setting is changed: the desktop is gone with its last process.
#   Start-OnOwnDesktop   on the pilot's desktop: starts the round over there, shows its log here, writes who is in front (ours, or just "pilot")
#   Assert-OwnDesktop    in go-fgdiag and the runner: refuses to go on anywhere else
#   Test-Room            RAM and GPU memory for DCS beside the pilot's programs
#   $MuteSampler         DCS's own sound off while it runs, and back as it was
# The pilot's stop: STOP-DCS-BACKGROUND.cmd (or any file artifacts\.lane\background-stop.flag): DCS is asked to leave, 15 s later it is ended.
$Script:OwnDesktop = 'DcscRigBackground'
$Script:BgSpare = @{ ramMb = 6144; ramLowMb = 4096; gpuMb = 3072; gpuLowMb = 1536; lowSec = 10 }
if (-not ('Rig.D' -as [type])) {
Add-Type -TypeDefinition @'
using System; using System.Collections.Generic; using System.Runtime.InteropServices; using System.Text;
namespace Rig {
public static class D {
  [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] struct SI { public int cb; public string r1, desktop, title; public int x, y, cx, cy, ccx, ccy, fill, flags; public short show, r2; public IntPtr r3, i, o, e; }
  [StructLayout(LayoutKind.Sequential)] struct PI { public IntPtr p, t; public int pid, tid; }
  [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateDesktopW(string n, IntPtr a, IntPtr b, int f, uint access, IntPtr sa);
  [DllImport("user32.dll")] static extern bool CloseDesktop(IntPtr h);
  [DllImport("user32.dll")] static extern IntPtr GetThreadDesktop(uint tid);
  [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern bool GetUserObjectInformationW(IntPtr h, int i, StringBuilder s, int n, out int need);
  [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern bool CreateProcessW(string app, StringBuilder cmd, IntPtr a, IntPtr b, bool inh, uint f, IntPtr env, string dir, ref SI si, out PI pi);
  [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
  [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  delegate bool EW(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] static extern bool EnumWindows(EW f, IntPtr l);
  public static string DesktopName() { var s = new StringBuilder(256); int n; GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), 2, s, 512, out n); return s.ToString(); }
  static IntPtr desk = IntPtr.Zero;
  // The desktop is created (or opened) here and stays open as long as this process lives: the one over there must find it.
  public static int Start(string desktop, string cmd, string dir) {
    if (desk == IntPtr.Zero) desk = CreateDesktopW(desktop, IntPtr.Zero, IntPtr.Zero, 0, 0x10000000, IntPtr.Zero);
    if (desk == IntPtr.Zero) throw new System.ComponentModel.Win32Exception();
    var si = new SI(); si.cb = Marshal.SizeOf(typeof(SI)); si.desktop = "WinSta0\\" + desktop; PI pi;
    if (!CreateProcessW(null, new StringBuilder(cmd), IntPtr.Zero, IntPtr.Zero, false, 0x08000000, IntPtr.Zero, dir, ref si, out pi)) throw new System.ComponentModel.Win32Exception();   // CREATE_NO_WINDOW
    CloseHandle(pi.t); CloseHandle(pi.p); return pi.pid;
  }
  [StructLayout(LayoutKind.Sequential)] struct MS { public uint len, load; public ulong totPhys, availPhys, totPage, availPage, totV, availV, ext; }
  [DllImport("kernel32.dll")] static extern bool GlobalMemoryStatusEx(ref MS m);
  public static long[] FreeMb() { var m = new MS(); m.len = (uint)Marshal.SizeOf(typeof(MS)); GlobalMemoryStatusEx(ref m); return new long[] { (long)(m.availPhys >> 20), (long)(m.availPage >> 20) }; }   // RAM, and what may still be committed
  public static int FrontPid() { uint p = 0; var h = GetForegroundWindow(); if (h != IntPtr.Zero) GetWindowThreadProcessId(h, out p); return (int)p; }
  // the processes that own a window, shown or not, on the desktop of the caller
  public static int[] WindowPids() { var s = new HashSet<int>(); EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p); s.Add((int)p); return true; }, IntPtr.Zero); var a = new int[s.Count]; s.CopyTo(a); return a; }
}}
'@
}
# DCS's sound in Windows' volume mixer (Core Audio, as validation-08\audio\dcs_session.ps1). Windows keeps a program's mute for its next start, so what was
# found is put back before DCS is asked to leave. Nothing else in the mixer is touched.
if (-not ('Rig.A' -as [type])) {
Add-Type -TypeDefinition @'
using System; using System.Collections.Generic; using System.Runtime.InteropServices;
namespace Rig {
[ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")] class DevEnumCo { }
[Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface IDevEnum { [PreserveSig] int EnumAudioEndpoints(int flow, int mask, out IDevColl c); }
[Guid("0BD7A1BE-7A1A-44DB-8397-CC5392387B5E"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface IDevColl { [PreserveSig] int GetCount(out uint n); [PreserveSig] int Item(uint i, out IDev d); }
[Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface IDev { [PreserveSig] int Activate(ref Guid iid, int ctx, IntPtr p, [MarshalAs(UnmanagedType.IUnknown)] out object o); }
[Guid("77AA99A0-1BD6-484F-8BC7-2C654C9A9B6F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface ISesMgr { [PreserveSig] int A(IntPtr g, int f, out IntPtr c); [PreserveSig] int B(IntPtr g, int f, out IntPtr v); [PreserveSig] int GetSessionEnumerator(out ISesEnum e); }
[Guid("E2F5BB11-0570-40CA-ACDD-3AA01277DEE8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface ISesEnum { [PreserveSig] int GetCount(out int n); [PreserveSig] int GetSession(int i, out ISes s); }
[Guid("bfb7ff88-7239-4fc9-8fa2-07c950be9c6d"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface ISes {
  [PreserveSig] int GetState(out int s); [PreserveSig] int a(IntPtr p); [PreserveSig] int b(IntPtr p, IntPtr q); [PreserveSig] int c(IntPtr p); [PreserveSig] int d(IntPtr p, IntPtr q); [PreserveSig] int e(IntPtr p); [PreserveSig] int f(IntPtr p, IntPtr q);
  [PreserveSig] int g(IntPtr p); [PreserveSig] int h(IntPtr p); [PreserveSig] int i(IntPtr p); [PreserveSig] int GetSessionInstanceIdentifier([MarshalAs(UnmanagedType.LPWStr)] out string s); [PreserveSig] int GetProcessId(out uint pid); }
[Guid("87CE5498-68D6-44E5-9215-6DA47EF883D8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] interface IVol { [PreserveSig] int a(float v, IntPtr c); [PreserveSig] int b(out float v); [PreserveSig] int SetMute(int m, IntPtr c); [PreserveSig] int GetMute(out int m); }
public class A {
  readonly Dictionary<string, KeyValuePair<IVol, int>> held = new Dictionary<string, KeyValuePair<IVol, int>>();
  public int Found, WasMuted;
  public bool Owed;   // a start before this one ended before its mute could be put back: what is found muted was not the pilot's
  // mutes every sound session of pid that is not yet held (a new one appears with each output DCS opens)
  public int Mute(int pid) {
    IDevColl c; uint n; int fresh = 0; var iid = typeof(ISesMgr).GUID;
    if (((IDevEnum)new DevEnumCo()).EnumAudioEndpoints(0, 1, out c) < 0) return -1; c.GetCount(out n);
    for (uint i = 0; i < n; i++) {
      IDev d; object o; ISesEnum se; int k; if (c.Item(i, out d) < 0 || d.Activate(ref iid, 0x17, IntPtr.Zero, out o) < 0 || ((ISesMgr)o).GetSessionEnumerator(out se) < 0) continue; se.GetCount(out k);
      for (int j = 0; j < k; j++) {
        ISes s; uint p; string id; if (se.GetSession(j, out s) < 0 || s == null || s.GetProcessId(out p) < 0 || p != pid || s.GetSessionInstanceIdentifier(out id) < 0 || held.ContainsKey(id)) continue;
        var v = (IVol)s; int m; if (v.GetMute(out m) < 0) continue;
        held[id] = new KeyValuePair<IVol, int>(v, Owed ? 0 : m); Found++; if (m != 0) WasMuted++; else if (v.SetMute(1, IntPtr.Zero) >= 0) fresh++;
      }
    }
    return fresh;
  }
  // how many of ours could not be put back. Only while the program lives: after its end Windows says yes and keeps the mute all the same (tried 2026-12-16)
  public int PutBack() { int bad = 0; foreach (var x in held.Values) { int m; if (x.Key.SetMute(x.Value, IntPtr.Zero) < 0 || x.Key.GetMute(out m) < 0 || m != x.Value) bad++; } held.Clear(); return bad; }
  public static string State(int pid) { var t = new List<string>(); IDevColl c; uint n; var iid = typeof(ISesMgr).GUID; ((IDevEnum)new DevEnumCo()).EnumAudioEndpoints(0, 1, out c); c.GetCount(out n);
    for (uint i = 0; i < n; i++) { IDev d; object o; ISesEnum se; int k; if (c.Item(i, out d) < 0 || d.Activate(ref iid, 0x17, IntPtr.Zero, out o) < 0 || ((ISesMgr)o).GetSessionEnumerator(out se) < 0) continue; se.GetCount(out k);
      for (int j = 0; j < k; j++) { ISes s; uint p; int m; if (se.GetSession(j, out s) < 0 || s == null || s.GetProcessId(out p) < 0 || p != pid) continue; ((IVol)s).GetMute(out m); t.Add(m != 0 ? "muted" : "on"); } } return string.Join(",", t); }
}}
'@
}

function Assert-OwnDesktop { $d = [Rig.D]::DesktopName(); if ($d -ne $Script:OwnDesktop) { throw "background: this runs on the desktop '$d', not on '$Script:OwnDesktop': started by hand? Only a fly script's -Background starts it" } }
# Pimax Play stands on the pilot's desktop. $Here: the caller is on that desktop; else it is the rig's own one.
function Test-PimaxSeen([switch]$Here) {
  $p = @(Get-Process PimaxClient -ErrorAction SilentlyContinue | ForEach-Object Id); if (-not $p.Count) { return $false }
  $w = [Rig.D]::WindowPids(); [bool]@($p | Where-Object { $_ -in $w }).Count -eq [bool]$Here
}
# MB. gpu: what all programs hold of the card's memory; 0 total = nvidia-smi could not be read or was not asked.
function Get-RoomNow([switch]$NoGpu) {
  $m = [Rig.D]::FreeMb(); $u = 0; $t = 0
  if (-not $NoGpu) { try { $q = ((& (Join-Path $env:WINDIR 'System32\nvidia-smi.exe') --query-gpu=memory.used,memory.total --format=csv,noheader,nounits 2>$null | Select-Object -First 1) -replace '\s') -split ','; $u = [int]$q[0]; $t = [int]$q[1] } catch { } }
  [pscustomobject]@{ ramMb = $m[0]; commitMb = $m[1]; gpuUsedMb = $u; gpuTotalMb = $t }
}
# Before a start: the most DCS ever took in this mission ($Need: privateMb, gpuMb) plus a reserve for the pilot. Empty = there is room.
function Test-Room($Need, $Now) {
  if (-not $Need -or -not $Need.privateMb -or -not $Need.gpuMb) { return 'the mission names no memory need (background.privateMb, gpuMb)' }
  $w = [int]$Need.privateMb + $Script:BgSpare.ramMb
  if ($Now.ramMb -lt $w) { "RAM: $($Now.ramMb) MB free, $w wanted (DCS $($Need.privateMb) + $($Script:BgSpare.ramMb) for the pilot)" }
  if ($Now.commitMb -lt $w) { "memory Windows may still hand out: $($Now.commitMb) MB, $w wanted" }
  $g = [int]$Need.gpuMb + $Script:BgSpare.gpuMb
  if (-not $Now.gpuTotalMb) { 'GPU memory: nvidia-smi cannot be read' } elseif ($Now.gpuTotalMb - $Now.gpuUsedMb -lt $g) { "GPU memory: $($Now.gpuTotalMb - $Now.gpuUsedMb) MB free, $g wanted (DCS $($Need.gpuMb) + $($Script:BgSpare.gpuMb) for the pilot)" }
}
# In flight: '' or why DCS has to go. Low for lowSec without a break; $State is the caller's, empty at first. A look without the GPU keeps its last word.
function Step-Room([hashtable]$State, $Now, [datetime]$At = (Get-Date)) {
  $low = @()
  if ($Now.ramMb -lt $Script:BgSpare.ramLowMb) { $low += "RAM: $($Now.ramMb) MB free" }
  if ($Now.commitMb -lt $Script:BgSpare.ramLowMb) { $low += "memory Windows may still hand out: $($Now.commitMb) MB" }
  if ($Now.gpuTotalMb) { $f = $Now.gpuTotalMb - $Now.gpuUsedMb; $State.gpu = $(if ($f -lt $Script:BgSpare.gpuLowMb) { "GPU memory: $f MB free" }) }
  if ($State.gpu) { $low += $State.gpu }
  if (-not $low.Count) { $State.since = $null; return '' }
  if (-not $State.since) { $State.since = $At }
  if (($At - $State.since).TotalSeconds -ge $Script:BgSpare.lowSec) { "memory low for $([int]($At - $State.since).TotalSeconds) s: $($low -join '; ')" } else { '' }
}
# Why a scenario may not fly in the background; empty = it may. The scenario itself says that its rule allows it: "background": { privateMb, gpuMb }.
function Get-BackgroundBar($Sc, [string[]]$Arms, [string[]]$InputSteps) {
  if (-not $Sc.background) { return 'this scenario is not for the background (its rule rests on timing, or nobody has looked: no "background" key)' }
  Test-Room $Sc.background ([pscustomobject]@{ ramMb = 1e9; commitMb = 1e9; gpuUsedMb = 0; gpuTotalMb = 1e9 })
  $st = @(foreach ($a in @($Sc.arms | Where-Object { $_ -and (-not $Arms -or $_.name -in $Arms) })) { $(if ($a.schedule) { $a.schedule } else { $Sc.schedule }) }) | Where-Object { $_ }
  foreach ($n in @($st | ForEach-Object { [string]$_.do } | Sort-Object -Unique)) {
    if ($n -in $InputSteps -or $n -eq 'audiofocus') { "the step '$n' takes the front, a key or the mouse" }
    if ($n -in 'loopback', 'audiotoggle') { "the step '$n' listens to DCS, which is mute in the background" }
    if ($n -in 'startcheck', 'sidescript', 'suite', 'waitsuite') { "the step '$n' belongs to a timing test" }
  }
}
# A thread of the runner. $Share: back = put it back now, done, said, found, bad. $Owed: a file as long as DCS stands muted through us.
$MuteSampler = {
  param([string]$Lib, $Share, [int]$ProcId, [string]$Owed)
  try {
    . $Lib; $a = [Rig.A]::new(); $a.Owed = Test-Path -LiteralPath $Owed; $n = 0
    while ($true) {
      $p = Get-Process -Id $ProcId -ErrorAction SilentlyContinue
      if (-not $p) { $Share.said = $(if ($a.Found -and -not $Share.done) { "DCS ENDED WHILE MUTED: Windows' volume mixer keeps it silent; unmute it there, or the next background flight does ($Owed)" } elseif (-not $a.Found) { 'it never opened a sound output' } else { $Share.said }); return }
      if ($Share.back -and -not $Share.done) {
        $null = $a.Mute($ProcId); $Share.bad = $a.PutBack(); $Share.said = "$($a.Found) output(s) muted for the flight, $(if ($Share.bad) { "$($Share.bad) NOT put back: unmute DCS in Windows' volume mixer" } else { "put back as found ($(if ($a.Owed) { 'on: the mute was an earlier flight''s' } else { "$($a.WasMuted) muted" }))" })"
        if (-not $Share.bad) { Remove-Item -LiteralPath $Owed -Force -Confirm:$false -ErrorAction SilentlyContinue }; $Share.done = $true
      }
      if (-not $Share.done -and $n++ % 5 -eq 0) {
        if ($a.Mute($ProcId) -gt 0) { [IO.File]::WriteAllText($Owed, "DCS stands muted in Windows' volume mixer since $((Get-Date).ToString('o')) (background flight)`n") }
        $Share.found = $a.Found; if ($a.Found) { $Share.said = "$($a.Found) output(s) muted" }
      }
      Start-Sleep -Milliseconds 100
    }
  } catch { $Share.said = "the mute helper failed: $($_.Exception.Message)"; $Share.bad = 1; $Share.done = $true }
}
function Wait-MuteBack($Share, [double]$MaxSec = 4) { if (-not $Share) { return }; $Share.back = $true; $sw = [Diagnostics.Stopwatch]::StartNew(); while (-not $Share.done -and $sw.Elapsed.TotalSeconds -lt $MaxSec) { Start-Sleep -Milliseconds 50 } }
# Who is in front of the pilot: 'ours: <process>', 'steam', else only 'pilot' (what he does is not written down).
function Get-FrontName([int]$ProcId, [int]$Root) {
  $p = Get-Process -Id $ProcId -ErrorAction SilentlyContinue; $n = [string]$p.ProcessName
  if ($n -match '^(DCS|DCS_\w+|PimaxClient|Pi(Service|Play|Platform)\w*|pi_\w+|DcsVr\.Cli|vramsnap|dpc_watch|consent)$') { return "ours: $n" }
  if ($n -match '^steam') { return 'steam' }
  for ($i = 0; $p -and $i -lt 8; $i++) { if ($p.Id -eq $Root) { return "ours: $n" }; $p = $p.Parent }
  'pilot'
}
# Runs `pwsh <Argv>` on the desktop of its own and returns { code, oursSec }. Its output shows here; <Front> gets one line for each change of who is in front.
function Start-OnOwnDesktop([string[]]$Argv, [string]$Log, [string]$Front) {
  $job = "$Log.json"; $ex = "$Log.exit"; Remove-Item -LiteralPath $ex, $Log -Force -ErrorAction SilentlyContinue
  [IO.File]::WriteAllText($job, ([ordered]@{ argv = $Argv; log = $Log; exit = $ex } | ConvertTo-Json))
  $id = [Rig.D]::Start($Script:OwnDesktop, "`"$((Get-Process -Id $PID).Path)`" -NoProfile -NonInteractive -File `"$(Join-Path $PSScriptRoot 'background-run.ps1')`" `"$job`"", $PSScriptRoot)
  [IO.File]::WriteAllText($Front, "time`tfront`n"); $was = ''; $wasPid = -1; $ours = 0.0; $sw = [Diagnostics.Stopwatch]::StartNew(); $last = 0.0; $pos = 0L; $alive = $true
  while ($alive) {
    $alive = [bool](Get-Process -Id $id -ErrorAction SilentlyContinue)
    $fp = [Rig.D]::FrontPid(); $now = $sw.Elapsed.TotalSeconds
    if ($was -like 'ours*') { $ours += $now - $last }; $last = $now
    if ($fp -ne $wasPid) { $wasPid = $fp; $f = Get-FrontName $fp $id; if ($f -ne $was) { $was = $f; [IO.File]::AppendAllText($Front, "$((Get-Date).ToString('o'))`t$f`n") } }
    if (Test-Path -LiteralPath $Log) { try { $fs = [IO.File]::Open($Log, 'Open', 'Read', 'ReadWrite,Delete'); try { if ($fs.Length -gt $pos) { $null = $fs.Seek($pos, 'Begin'); $b = [byte[]]::new($fs.Length - $pos); $k = $fs.Read($b, 0, $b.Length); $pos += $k; [Console]::Out.Write([Text.Encoding]::UTF8.GetString($b, 0, $k)) } } finally { $fs.Dispose() } } catch { } }
    Start-Sleep -Milliseconds 50
  }
  [IO.File]::AppendAllText($Front, "$((Get-Date).ToString('o'))`tend`n")
  $c = -1; try { $c = [int](Get-Content -LiteralPath $ex -TotalCount 1) } catch { }
  [pscustomobject]@{ code = $c; oursSec = [Math]::Round($ours, 1) }
}
