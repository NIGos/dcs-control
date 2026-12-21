#Requires -Version 7
# night-lib.ps1 (2026-12-15): what fly-night-1215.ps1 and fly-res1-queue.ps1 share. Dot-sourced.

# New driver events (the GPU driver and Windows' display driver resets) and blue screens since a moment, as lines; throws when the log is unreadable.
function Get-BadEvents([datetime]$Since, [string]$TestEvents = '') {
  if ($TestEvents) { return @(Get-Content -LiteralPath $TestEvents -ErrorAction Stop | Where-Object { $_ -and [datetime]($_ -split ' ', 2)[0] -gt $Since }) }
  $out = @()
  foreach ($f in @(@('driver event', @('nvlddmkm', 'Display'), $null), @('blue screen', @('Microsoft-Windows-WER-SystemErrorReporting'), 1001), @('restart without a shutdown', @('Microsoft-Windows-Kernel-Power'), 41))) {
    $h = @{ LogName = 'System'; ProviderName = $f[1]; StartTime = $Since }; if ($f[2]) { $h.Id = $f[2] }
    try { $ev = @(Get-WinEvent -FilterHashtable $h -ErrorAction Stop | Where-Object { $_.TimeCreated -gt $Since }) }
    catch { if ($_.FullyQualifiedErrorId -match 'NoMatchingEventsFound|NoMatchingProvidersFound|ProviderNotFound') { continue }; throw }
    # 'Display' also writes notes (4107 a display mode call, 4127 an Auto HDR tip: level Information); only its warnings and errors count
    $out += @($ev | Where-Object { $_.ProviderName -ne 'Display' -or $_.Level -in 1, 2, 3 } | ForEach-Object { "$($_.TimeCreated.ToString('s')) $($f[0]), $($_.ProviderName) $($_.Id)" })
  }
  , @($out)
}

# Up to when somebody, or a queue that found nothing new, has looked at those events: ONE moment for the night and every queue that stops on them (2026-12-16: a blue
# screen already looked at stopped the next queue, which kept a look of its own). Without a look yet: now. It only moves forward.
function Get-EventLook([string]$Live) {
  $f = Join-Path $Live 'events-looked-at.txt'
  if (Test-Path -LiteralPath $f) { [datetime]::Parse((Get-Content -LiteralPath $f -Raw).Trim(), $null, 'RoundtripKind') } else { Get-Date }
}
function Set-EventLook([string]$Live, [datetime]$At) {
  $f = Join-Path $Live 'events-looked-at.txt'
  if (-not (Test-Path -LiteralPath $f) -or (Get-EventLook $Live) -lt $At) { [IO.File]::WriteAllText($f, $At.ToString('o')) }
}

# '' = open; else what another flight of this payload has to say first. The gates of TEST-METHOD.md 4.
function Get-PartStop([string]$Live, [string]$Part, $Cand) {
  $of, $want, $why = $(switch ($Part) {
      'ccull-low' { 'ccull-heavy', '^PASS', 'the heavy start comes first' }
      'tcull-low' { 'tcull-ramp', '^PASS', 'a report beside a pass on the ramp' }
      'fgoffset-nodlss' { 'fgoffset', '^NOT RESOLVED \(GO with DLSS 5 on, no valid start', 'judged only after a GO with DLSS 5 on' }
    }); if (-not $of) { return '' }
  $j = Get-Receipt $Live $of ([datetime]'2026-01-01') $Cand
  if ($j -and [string]$j.verdict -cmatch $want) { return '' }
  "${Part}: $why; $of is $(if ($j) { "'$($j.verdict)'" } else { 'not flown with this payload' })"
}

# '' = the package at $Trial is $Commit and each of its files is the one of its manifest; else what is wrong.
function Test-Package([string]$Trial, [string]$Commit) {
  try { $m = Get-Content -LiteralPath (Join-Path $Trial 'release-manifest.json') -Raw | ConvertFrom-Json } catch { return "$Trial has no readable release-manifest.json" }
  if (-not $Commit -or -not ([string]$m.commit).StartsWith($Commit)) { return "$Trial is commit '$($m.commit)', not '$Commit'" }
  if (-not @($m.files).Count) { return "$Trial has a manifest without files" }
  foreach ($f in $m.files) {
    $p = Join-Path $Trial $f.path
    if (-not (Test-Path -LiteralPath $p)) { return "$Trial lacks $($f.path)" }
    if ((Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash -ne $f.sha256) { return "$($f.path) in $Trial is not the file of its manifest" }
  }
  ''
}
# The pilot's settings and the module deployed for him, as one line per file: equal before and after a round.
function Get-PilotState([string]$AppData, [string]$Module) {
  $f = @('draft.json', 'live.json', 'settings.json' | ForEach-Object { Join-Path $AppData $_ }) + @(Get-ChildItem -LiteralPath (Join-Path $AppData 'presets') -File -ErrorAction SilentlyContinue | ForEach-Object FullName) +
    @('DcsQvCull.dll', 'DcsQvCull.ini' | ForEach-Object { Join-Path $Module $_ })
  @($f | Sort-Object -Unique | ForEach-Object { "$(if (Test-Path -LiteralPath $_) { (Get-FileHash -LiteralPath $_ -Algorithm SHA256).Hash } else { 'absent' }) $_" })
}
# A file of a test package or a research key that is on, in those same files.
function Get-Leftovers([string[]]$State) {
  foreach ($l in $State) {
    $p = $l -replace '^\S+ ', ''; if (-not (Test-Path -LiteralPath $p) -or $p -match '\.dll$') { continue }
    $sec = ''
    foreach ($x in Get-Content -LiteralPath $p) {
      if ($x -match '^\s*\[(\w+)\]') { $sec = $Matches[1] }
      if ($x -match 'cand-r|fable-audit|\\live\\engine-' -or $x -match '^\s*(TerrainPrefetch|PayloadLean|ComputeCull|TreeCull|TerrainItems|TerrainItemsScope)\s*=\s*[1-9]' -or ($sec -in 'OwnCensus', 'TerrainHold', 'TerrainCensus', 'TerrainRec' -and $x -match '^\s*On\s*=\s*[1-9]') -or $x -match '^\s*release_offset_unfit\s*[=:]\s*1') { "$p`: $($x.Trim())" }
    }
  }
}

# Who is busy with our own work: the one rule, for start-night.ps1 (through fly-night-1215.ps1) and list-waiting.ps1. One line each:
#   the files in the lane (the exclusive lock, its pending file, shared holds and waiters), and
#   compilers and test programs, and shells, python and node that run a script of ours.
# Not busy: this process and what started it; the pilot's own apps, whether idle or not (Codex with all it starts that is no compiler, Claude, MCP
# servers; his games: Get-Games); a command that only follows a log.
function Get-OurWork([string]$Lane, $Procs = $null, [int]$Me = $PID) {   # $Procs: tests only
  foreach ($f in @(Get-ChildItem -LiteralPath $Lane -Filter 'quiet.lock*' -File -ErrorAction SilentlyContinue) + @(Get-ChildItem -LiteralPath (Join-Path $Lane 'shared') -File -ErrorAction SilentlyContinue)) { "lane: $(Get-Content -LiteralPath $f.FullName -TotalCount 1 -ErrorAction SilentlyContinue)" }
  if ($null -eq $Procs) { $Procs = @(Get-CimInstance Win32_Process) }
  $by = @{}; foreach ($p in $Procs) { $by[[int]$p.ProcessId] = $p }
  $mine = @{}; $i = $Me; while ($i -and -not $mine[$i]) { $mine[$i] = $true; $i = [int]$by[$i].ParentProcessId }
  foreach ($p in $Procs | Where-Object { -not $mine[[int]$_.ProcessId] }) {
    $c = ([string]$p.CommandLine) -replace '\s+', ' '
    $tool = $p.Name -match '^(cl|link|ninja|cmake|ctest|MSBuild|cargo|rustc|test_main|xrfg.*|DcsQvCullTests.*)\.exe$'
    if (-not $tool) {
      if ($p.Name -notmatch '^(pwsh|powershell|bash|sh|python|py|node)\.exe$' -or $c -notmatch 'DCSControl|scratchpad|quiet-lock|\.lane' -or $c -match 'mcp|claude-code|\\claude\.exe|\btail (-\w+ )*-[fF]|Get-Content .*-Wait') { continue }
      $q = $p; $seen = @{}; while ($q -and -not $seen[[int]$q.ProcessId] -and $q.Name -notmatch '^codex' -and $q.CommandLine -notmatch 'read-later\.ps1') { $seen[[int]$q.ProcessId] = $true; $q = $by[[int]$q.ParentProcessId] }
      if ($q -and ($q.Name -match '^codex' -or $q.CommandLine -match 'read-later\.ps1')) { continue }   # read-later.ps1 stands still by itself in a flight
    }
    "process $($p.ProcessId) $($p.Name)$(if ($p.CreationDate) { " since $($p.CreationDate.ToString('HH:mm'))" }): $($c.Substring(0, [Math]::Min(170, $c.Length)))"
  }
}
# Games and other full-screen programs that run now, one line each; only looked at, never touched. A game: a program with a window from a game
# library's folder, or the one Steam says is running (a game played with a controller is no keyboard or mouse input). Full screen: a window that
# covers its whole monitor, seen and able to take clicks (no overlay, not the desktop, not a maximized window).
function Get-Games($W = $null, $App = $null) {   # the two: tests only (process id -> full screen; Steam's app)
  if (-not ('NightScreen' -as [type])) {
Add-Type -TypeDefinition @'
using System; using System.Collections.Generic; using System.Runtime.InteropServices; using System.Text;
public static class NightScreen {
  [StructLayout(LayoutKind.Sequential)] struct R { public int l, t, r, b; }
  [StructLayout(LayoutKind.Sequential)] struct MI { public int size; public R mon, work; public uint flags; }
  delegate bool CB(IntPtr h, IntPtr p);
  [DllImport("user32.dll")] static extern bool EnumWindows(CB c, IntPtr p);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] static extern bool IsIconic(IntPtr h);
  [DllImport("user32.dll")] static extern bool IsZoomed(IntPtr h);
  [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out R r);
  [DllImport("user32.dll")] static extern int GetWindowLongW(IntPtr h, int i);
  [DllImport("user32.dll")] static extern IntPtr MonitorFromWindow(IntPtr h, uint f);
  [DllImport("user32.dll")] static extern bool GetMonitorInfoW(IntPtr m, ref MI i);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr h, int a, out int v, int n);
  [DllImport("kernel32.dll")] static extern IntPtr OpenProcess(uint a, bool i, uint pid);
  [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
  [DllImport("kernel32.dll", CharSet=CharSet.Unicode)] static extern bool QueryFullProcessImageNameW(IntPtr h, uint f, StringBuilder s, ref uint n);
  // also for a game with a guard, whose path Get-Process cannot read
  public static string PathOf(uint pid) { var h = OpenProcess(0x1000, false, pid); if (h == IntPtr.Zero) return ""; var s = new StringBuilder(1024); uint n = 1024; var ok = QueryFullProcessImageNameW(h, 0, s, ref n); CloseHandle(h); return ok ? s.ToString() : ""; }
  // every seen window's process -> does one of its windows cover a monitor
  public static Dictionary<uint, bool> Windows() {
    var d = new Dictionary<uint, bool>();
    EnumWindows((h, x) => {
      if (!IsWindowVisible(h)) return true; uint pid; GetWindowThreadProcessId(h, out pid); if (!d.ContainsKey(pid)) d[pid] = false;
      int c = 0; DwmGetWindowAttribute(h, 14, out c, 4); int ex = GetWindowLongW(h, -20), st = GetWindowLongW(h, -16);
      if (IsIconic(h) || c != 0 || (ex & 0x080000A0) != 0 || (IsZoomed(h) && (st & 0xC00000) == 0xC00000)) return true;   // NOACTIVATE, TOOLWINDOW, TRANSPARENT
      var k = new StringBuilder(64); GetClassNameW(h, k, 64); var cls = k.ToString(); if (cls == "Progman" || cls == "WorkerW") return true;
      R r; var m = new MI(); m.size = 40; if (!GetWindowRect(h, out r) || !GetMonitorInfoW(MonitorFromWindow(h, 2), ref m)) return true;
      if (r.l <= m.mon.l && r.t <= m.mon.t && r.r >= m.mon.r && r.b >= m.mon.b) d[pid] = true;
      return true; }, IntPtr.Zero);
    return d;
  }
}
'@
  }
  if ($null -eq $W) { $W = [NightScreen]::Windows() }; $out = @()
  foreach ($id in $w.Keys) {
    $f = [NightScreen]::PathOf($id); $n = $(if ($f) { [IO.Path]::GetFileNameWithoutExtension($f) } else { "process $id" })
    if ($f -match '\\steamapps\\common\\(?!SteamVR\\|wallpaper_engine\\)|\\Epic Games\\(?!Launcher\\)|\\XboxGames\\|\\GOG Games\\|\\GOG Galaxy\\Games\\|\\Ubisoft Game Launcher\\games\\|\\EA Games\\|\\Origin Games\\|\\Riot Games\\(?!Riot Client\\)') { $out += "$n (a game)" }
    elseif ($w[$id]) { $out += "$n (full screen)" }
  }
  $a = $(if ($null -ne $App) { $App } else { [int](Get-ItemProperty 'HKCU:\Software\Valve\Steam' -ErrorAction SilentlyContinue).RunningAppID })
  if ($a -and $a -ne 250820 -and -not ($out -match 'a game')) { $out += "Steam says that app $a is running" }   # 250820 = SteamVR
  $out | Sort-Object -Unique
}

# The person's own input. Raw input carries the device it came from; what a program injects (the rig's keys, the runner's ALT) carries none, and
# a cursor placed by a program is no input at all (tried 2026-12-15). Input that Windows counted and this listener did not see counts as the person's.
if (-not ('NightInput' -as [type])) {
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using System.Threading;
public static class NightInput {
  [StructLayout(LayoutKind.Sequential)] struct RID { public ushort page, usage; public uint flags; public IntPtr hwnd; }
  [StructLayout(LayoutKind.Sequential)] struct MSG { public IntPtr hwnd; public uint message; public IntPtr w, l; public uint time; public int x, y; public uint p; }
  [StructLayout(LayoutKind.Sequential)] struct LII { public uint size, time; }
  [DllImport("user32.dll", SetLastError=true)] static extern bool RegisterRawInputDevices(RID[] r, uint n, uint size);
  [DllImport("user32.dll")] static extern uint GetRawInputData(IntPtr h, uint cmd, byte[] data, ref uint size, uint header);
  [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)] static extern IntPtr CreateWindowExW(uint ex, string cls, string name, uint style, int x, int y, int w, int h, IntPtr parent, IntPtr menu, IntPtr inst, IntPtr p);
  [DllImport("user32.dll")] static extern int GetMessageW(out MSG m, IntPtr h, uint a, uint b);
  [DllImport("user32.dll")] static extern IntPtr DispatchMessageW(ref MSG m);
  [DllImport("user32.dll")] static extern bool GetLastInputInfo(ref LII l);
  [DllImport("kernel32.dll")] static extern uint SetThreadExecutionState(uint f);
  public static long Real, Injected, Any; public static volatile int State; public static int Unseen;   // times: Environment.TickCount64
  static long moveAt; static int moved;
  public static double SystemIdle() { var l = new LII(); l.size = 8; GetLastInputInfo(ref l); return (uint)((uint)Environment.TickCount - l.time) / 1000.0; }
  // keeps the PC awake while this process lives, and listens
  public static bool Start() {
    Real = Any = Environment.TickCount64 - (long)(SystemIdle() * 1000);
    var t = new Thread(Run); t.IsBackground = true; t.Start(); for (int i = 0; i < 100 && State == 0; i++) Thread.Sleep(50); return State == 1;
  }
  static void Run() {
    SetThreadExecutionState(0x80000001);
    IntPtr h = CreateWindowExW(0, "STATIC", "night-input", 0, 0, 0, 0, 0, new IntPtr(-3), IntPtr.Zero, IntPtr.Zero, IntPtr.Zero);
    var r = new RID[] { new RID { page = 1, usage = 2, flags = 0x100, hwnd = h }, new RID { page = 1, usage = 6, flags = 0x100, hwnd = h } };
    if (h == IntPtr.Zero || !RegisterRawInputDevices(r, 2, (uint)Marshal.SizeOf(typeof(RID)))) { State = -1; return; }
    State = 1; MSG m; var b = new byte[256];
    while (GetMessageW(out m, IntPtr.Zero, 0, 0) > 0) {
      if (m.message == 0xFF) {
        uint n = 256; uint got = GetRawInputData(m.l, 0x10000003, b, ref n, 24);
        if (got != uint.MaxValue && got >= 24) Seen(BitConverter.ToInt32(b, 0), BitConverter.ToInt64(b, 8) != 0, BitConverter.ToUInt32(b, 28), BitConverter.ToInt32(b, 36), BitConverter.ToInt32(b, 40), Environment.TickCount64);
      }
      DispatchMessageW(ref m);
    }
    State = -1;
  }
  // type 0 mouse, 1 keyboard. A resting mouse may report single counts: movement counts from 10 within a second on; keys, buttons and the wheel at once.
  public static void Seen(int type, bool device, uint buttons, int dx, int dy, long now) {
    Any = now;
    if (!device) { Injected = now; return; }
    if (type == 0 && buttons == 0) { if (now - moveAt > 1000) { moveAt = now; moved = 0; } moved += Math.Abs(dx) + Math.Abs(dy); if (moved < 10) return; }
    Real = now;
  }
  public static long LastReal() {
    long sys = Environment.TickCount64 - (long)(SystemIdle() * 1000);
    if (sys > Any + 1500) {   // its message may still be on the way (the rig's own keys): look again
      Thread.Sleep(400); sys = Environment.TickCount64 - (long)(SystemIdle() * 1000);
      if (sys > Any + 1500) { Any = sys; Real = sys; Unseen++; }
    }
    return Real;
  }
}
'@
}
