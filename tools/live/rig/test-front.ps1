#Requires -Version 7
# test-front.ps1 (2026-12-15): how the rig keeps DCS in front: Keep-DcsFront, Stop-ShellHost, Wait-DcsFront and Focus-Window are taken out of the
# runner as they stand there and work on stand-in processes built here (none is called DCS). Which window is in front is simulated: a
# stand-in of ShellExperienceHost refuses the front to all others while its process lives, as the real one did. So the pilot's desktop is not
# touched, and the test says nothing about Windows itself: that stopping the real process frees the front was seen live on 2026-12-15 (19:46).
# -Desktop: the same checks with real windows instead; takes the front of the desktop for about two minutes, PC free; ends at once (exit 2)
# when the real ShellExperienceHost holds the front, since the stand-ins then never get it. No DCS, no flight. Shared lane.
#   pwsh -NoProfile -File test-front.ps1 [-Runner <run-scenario-fgdiag.ps1 or its .next>] [-Desktop]
param([string]$Runner = (Join-Path $PSScriptRoot 'run-scenario-fgdiag.ps1'), [switch]$Desktop)
$ErrorActionPreference = 'Stop'
$script:fails = 0; $dn = "FrontTestDcs$PID"   # a name of this run's own
function Check([bool]$Ok, [string]$What, $Detail = '') { if ($Ok) { "PASS $What" } else { $script:fails++; "FAIL $What | $Detail" } }
$ast = [Management.Automation.Language.Parser]::ParseFile($Runner, [ref]$null, [ref]$null)
Add-Type -AssemblyName System.Drawing
foreach ($i in $ast.FindAll({ $args[0] -is [Management.Automation.Language.IfStatementAst] }, $false)) { if ($i.Extent.Text -match "^if \(-not \('Rig\.\w+' -as \[type\]\)\)") { . ([scriptblock]::Create($i.Extent.Text)) } }
foreach ($n in 'Get-DcsWin', 'Assert-RigNotStopped', 'Get-ForegroundInfo', 'Focus-Window', 'Stop-ShellHost', 'Keep-DcsFront', 'Wait-DcsFront') {
  $f = $ast.Find({ $args[0] -is [Management.Automation.Language.FunctionDefinitionAst] -and $args[0].Name -eq $n }, $true)
  if (-not $f) { "FAIL the runner has no $n"; exit 1 }
  $text = $f.Extent.Text.Replace('Get-Process DCS ', "Get-Process $dn ")
  if (-not $Desktop) { $text = $text.Replace('[Rig.W]::', '[Sim.W]::').Replace('[Rig.S]::keybd_event', '[void][Sim.W]::Key') }
  . ([scriptblock]::Create($text))
}
if ($Desktop) {
  if ((Get-ForegroundInfo) -match 'ShellExperienceHost') { "the real ShellExperienceHost holds the front ($(Get-ForegroundInfo)): the planted windows cannot get it"; exit 2 }
} else {
  # A window's handle is its process id here. GrabExe: while a process runs from it, that one has the front.
  Add-Type -Language CSharp @'
using System; using System.Diagnostics; using System.Text;
namespace Sim { public static class W {
  public static string GrabExe = "", Title = ""; static IntPtr front; public static int Refused;
  static int Grab() { if (GrabExe == "") return 0; foreach (var p in Process.GetProcessesByName(System.IO.Path.GetFileNameWithoutExtension(GrabExe))) try { if (!p.HasExited && string.Equals(p.MainModule.FileName, GrabExe, StringComparison.OrdinalIgnoreCase)) return p.Id; } catch { } return 0; }
  public static IntPtr GetForegroundWindow() { int g = Grab(); return g != 0 ? (IntPtr)g : front; }
  public static bool SetForegroundWindow(IntPtr h) { if (Grab() != 0) { Refused++; return false; } front = h; return true; }
  public static uint GetWindowThreadProcessId(IntPtr h, ref int p) { p = (int)h; return (uint)(int)h; }
  public static int GetWindowTextW(IntPtr h, StringBuilder s, int n) { s.Append(Grab() == (int)h ? Title : "stand-in"); return s.Length; }
  public static uint GetCurrentThreadId() { return 1; } public static bool IsIconic(IntPtr h) { return false; } public static bool ShowWindow(IntPtr h, int n) { return true; }
  public static bool AttachThreadInput(uint a, uint b, bool c) { return true; } public static bool BringWindowToTop(IntPtr h) { return true; }
  public static void SwitchToThisWindow(IntPtr h, bool a) { SetForegroundWindow(h); } public static int Key(int a, int b, int c, UIntPtr d) { return 0; }
} }
'@
  function Get-DcsWin { $p = Get-Process $dn -ErrorAction SilentlyContinue | Select-Object -First 1; if ($p) { [IntPtr]$p.Id } else { [IntPtr]::Zero } }
}
function Get-Front { if ($Desktop) { [Rig.W]::GetForegroundWindow() } else { [Sim.W]::GetForegroundWindow() } }
$tmp = Join-Path ([IO.Path]::GetTempPath()) "front-$PID"; $shellDir = Join-Path $tmp 'ShellExperienceHost_test'; $else = Join-Path $tmp 'elsewhere'
New-Item -ItemType Directory -Force $shellDir, $else | Out-Null
@'
using System; using System.Drawing; using System.Windows.Forms; using System.Runtime.InteropServices;
class F : Form {
  [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll")] static extern bool AttachThreadInput(uint a, uint b, bool c);
  [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
  [STAThread] static void Main(string[] a) {
    if (a[1] == "none") { System.Threading.Thread.Sleep(600000); return; }
    var f = new F(); f.Text = a[0]; f.Size = new Size(260, 90); f.StartPosition = FormStartPosition.Manual; f.Location = new Point(a[1] == "grab" ? 300 : 20, 20);
    if (a[1] == "grab") { f.TopMost = true; var t = new Timer(); t.Interval = 25; t.Tick += delegate {
      IntPtr g = GetForegroundWindow(); if (g == f.Handle) return; uint p; uint o = GetWindowThreadProcessId(g, out p), me = GetCurrentThreadId();
      if (o != 0) AttachThreadInput(me, o, true); SetForegroundWindow(f.Handle); if (o != 0) AttachThreadInput(me, o, false); }; t.Start(); }
    Application.Run(f); } }
'@ | Set-Content (Join-Path $tmp 'w.cs')
$csc = Join-Path $env:windir 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
& $csc /nologo /target:winexe "/out:$(Join-Path $tmp "$dn.exe")" (Join-Path $tmp 'w.cs') | Out-Null
$shell = Join-Path $shellDir 'ShellExperienceHost.exe'; $fake = Join-Path $else 'ShellExperienceHost.exe'; $app = Join-Path $tmp 'FrontTestApp.exe'
foreach ($x in $shell, $fake, $app) { Copy-Item (Join-Path $tmp "$dn.exe") $x }
$planted = [IO.Path]::GetTempPath() + '*'
$windows = @(Get-Process ShellExperienceHost -ErrorAction SilentlyContinue | Where-Object { $_.Path -notlike $planted } | ForEach-Object Id)   # the real one, if it runs; not one planted by another run of this test
$mine = [Collections.Generic.List[object]]::new()
$how = $(if ($Desktop) { 'grab' } else { 'none' })
function Open-Grab([string]$Exe, [string]$Title) { if (-not $Desktop) { [Sim.W]::GrabExe = $Exe; [Sim.W]::Title = $Title }; $p = Start-Process $Exe -ArgumentList "`"$Title`"", $how -PassThru; $mine.Add($p); Start-Sleep -Milliseconds 1500; $p }
function Note([string]$m) { $script:notes += $m }
function Reset-Front { $Script:KeepFront = $true; $Script:FrontRestores = 0; $Script:FrontCheckAt = $null; $Script:CurRun = 'test'; $Script:ShellAt = $null; $Script:ShellStops = 0; $Script:ShellSaid = $false; $Script:notes = @() }
$job = $null
try {
  $Script:ShellHostRoot = Join-Path $tmp 'ShellExperienceHost_'
  $dcs = Start-Process (Join-Path $tmp "$dn.exe") -ArgumentList 'stand-in', $(if ($Desktop) { 'stay' } else { 'none' }) -PassThru; $mine.Add($dcs); Start-Sleep 2
  Reset-Front; Keep-DcsFront -Now; $sw = [Diagnostics.Stopwatch]::StartNew(); $r = Wait-DcsFront 3 20
  Check ($r -eq '' -and $sw.Elapsed.TotalSeconds -lt 6) 'nothing in the way: open after the hold time' "$r $($sw.Elapsed.TotalSeconds) $notes"

  $g = Open-Grab $shell 'New notification'; Reset-Front; Keep-DcsFront -Now
  $held = (Get-Front) -eq $(if ($Desktop) { $g.MainWindowHandle } else { [IntPtr]$g.Id }) -and ($Desktop -or [Sim.W]::Refused -ge 3)
  $r = Wait-DcsFront 3 30
  Check ($held) 'the planted window refuses the calls the rig had' "$notes"
  Check ($r -eq '' -and $g.HasExited -and $Script:ShellStops -eq 1 -and (Get-Front) -eq (Get-DcsWin)) 'its process is stopped once and DCS comes forward' "$r $notes"
  Check (($notes -join "`n") -match "ShellExperienceHost 'New notification', process $($g.Id) stopped \(time 1 in this start\)") 'and the log says so' "$notes"

  $job = Start-ThreadJob { param($exe, $ids, $how) while ($true) { if (-not (Get-Process ShellExperienceHost -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe })) { $ids.Add((Start-Process $exe -ArgumentList '"New notification"', $how -PassThru)) }; Start-Sleep -Milliseconds 300 } } -ArgumentList $shell, $mine, $how
  Start-Sleep 2; Reset-Front; Keep-DcsFront -Now
  foreach ($i in 1..5) { $r = Wait-DcsFront 8 60; if ($notes -match 'left alone for the rest') { break } }   # one round on a quiet PC; under full load 60 s hold only two or three tries
  Check ($Script:ShellStops -eq 4 -and @($notes -match 'left alone for the rest').Count -eq 1) 'back each time: four tries, then left alone, said once' "$($Script:ShellStops) $($notes -join "`n")"
  Check ($r -match "^DCS not in front for 8 s .*'New notification' of ShellExperienceHost in \d+ %.*4 time\(s\)") 'and the gate names it' $r
  Stop-Job $job; Get-Process ShellExperienceHost -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $shell } | Stop-Process -Force; Start-Sleep 1

  $g = Open-Grab $fake 'other'; Reset-Front; Keep-DcsFront -Now; $r = Wait-DcsFront 3 14
  Check (-not $g.HasExited -and $r -match "'other' of ShellExperienceHost") 'the same name from another folder is never stopped' "$r $notes"
  $g | Stop-Process -Force; Start-Sleep 1
  $g = Open-Grab $app 'pilot app'; Reset-Front; Keep-DcsFront -Now; $r = Wait-DcsFront 3 14
  Check (-not $g.HasExited -and $Script:ShellStops -eq 0 -and $r -match "'pilot app' of FrontTestApp") 'another program is never stopped, and is named' "$r $notes"
  $g | Stop-Process -Force; Start-Sleep 1

  $dcs | Stop-Process -Force; Start-Sleep 1
  $r = $(try { Wait-DcsFront 3 5 } catch { "$_" }); Check ($r -match 'DCS is gone') 'DCS gone: no waiting' $r
  Check (@($windows | Where-Object { -not (Get-Process -Id $_ -ErrorAction SilentlyContinue) }).Count -eq 0) 'the real ShellExperienceHost was not touched'
} finally {
  if ($job) { Stop-Job $job -ErrorAction SilentlyContinue }
  foreach ($p in $mine) { try { if (-not $p.HasExited) { $p | Stop-Process -Force } } catch { } }
  Start-Sleep 1; Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
"$script:fails failed"
exit $(if ($script:fails) { 1 } else { 0 })
