# vram-tools (2026-12-07, tool/f7-vram-tools): scenario/arm "fgMode" (pilot | foveated | normal | option; default pilot,
#   option for an ON/OFF A/B), the VRAM guard on DCS budget - usage (vramguard.ps1 next to this file), vramsnap.exe
#   census before DCS and 1 s DCS samples during the flight (live-logs\vramsnap.jsonl), vram.tsv + 4 guard columns.
# validation-08 copy (2026-11-25) of artifacts\fovea-visibility\rig\tools\run-scenario-fv.ps1. Changes:
#   -Cli (required): the CLI of the package under test (apply / restore / live-apply / suite / audio toggle).
#   -RigTools: the dev/0.7 tools\rig folder (verdict.py, hudfind.py); default the consolidate-07 worktree's.
#   crash detection (from dev/0.7's runner): a dcs.*.crash written during a flight fails the flight (no further arms).
#   schedule actions 'capturex' (a capture timed to an AI crossing announced in dcs.log by the mission's V8 traffic
#   script), 'loopback' (the WASAPI loopback recorder in the background), 'audiotoggle' (the app's own 3D-audio kill
#   switch, DcsVr.Core Binaural.ToggleNow of the package's DcsVr.Core.dll: the app writes its flag, never this script).
#   module files kept also include audio_voices.csv (the LogVoices CSV) - the '.csv' rule already did.
#   round 2 (2026-11-25): capturex "retimeFromG" (the crossing's wall time re-read from the latest V8 G line ~2 s before
#   the capture); an arm's "keepForegroundSampler" (foreground.tsv for the whole flight) and "allowFocus" with the
#   action 'audiofocus' (DCS to the foreground once with the soft helper - no minimise, no click -, the loopback level
#   checked, one refocus when silent, audio_focus.json).
# fovea-visibility copy (2026-11-23) of live-07\short9\tools\run-scenario-sc.ps1. Added: schedule actions 'copyini'
# (one ini key of the FLOWN COPY, e.g. OFXR's live foveated_single_layer) and 'mark' (a QPC-stamped line in
# <run>\marks.tsv); scenario key "skipVerdict" (no verdict.py per capture: fovea_vis.py analyses them); after a
# 'liveapply' that copied PupilShift.ini into the copy, PimaxPvrGaze=0 is put back (simulated gaze).
# Scenario runner of the foveated frame-generation rig: one unattended DCS flight per scenario and arm. TEST-ONLY.
# Promoted from the scratch rig of 2026-11-15/16 (RIG.md is its record); README.md has the dependencies.
#
#   pwsh -File tools\rig\run-scenario.ps1 -Scenario hud [-Arm 2x] [-Both | -Twin] [-Prep] [-KeepPimax] [-Force] [-DryRun]
#
#   -Scenario   name of scenarios\<name>.json (or a path)
#   -Arm        one of the scenario's "arms" (profile overrides); default: the first
#   -Both       flies the option ON and then its twin with the option OFF (same scenario, same mission), one prep and
#               one restore around the two. -Twin flies only the twin. Default: only the option ON.
#   -Prep       quiet lock is always taken; -Prep also starts Pimax, sets the screen-off key to 0, restarts the headset
#   -KeepPimax  leaves PimaxClient running at the end even when this run started it
#   -Force      runs a scenario marked "blocked"
#   -DryRun     no profile is applied and nothing is started: prints the plan and the checks only
#
# Nothing of this machine is written in the script. Where things are comes from a parameter, else from an environment
# variable, else from the default given here:
#   -StateBackup   DCSC_RIG_STATE_BACKUP   a copy of the app's state files (draft.json, live.json, settings.json,
#                                          presets\active.txt, presets\Default.json) taken before any test: the profile
#                                          flown is that draft's. No default: required.
#   -MissionDir    DCSC_RIG_MISSIONS       the folder with the scenarios' .miz files. No default: required unless the
#                                          scenario names its mission by a full path.
#   -RunsDir       DCSC_RIG_RUNS           where runs go; default <repo>\artifacts\rig\runs (git-ignored)
#   -TapDir        DCSC_RIG_TAP_DIR        the built capture layer (XR_APILAYER_RIG_capture.dll and .json); default
#                                          <repo>\artifacts\rig\capture-layer\bin
#   -SavedGamesDcs DCSC_SAVED_GAMES_DCS    DCS's Saved Games folder; default %USERPROFILE%\Saved Games\DCS
#   -PimaxCtl      DCSC_PIMAX_CTL          pimax_ctl.exe (get / set / reboot); default <repo>\tools\runtime-probe\bin
#   -PimaxClient   DCSC_PIMAX_CLIENT       PimaxClient.exe; default under %ProgramFiles%
#   -PimaxReboot   DCSC_PIMAX_REBOOT       another program that restarts the headset; default: `pimax_ctl reboot`
#   -QuietLock     DCSC_QUIET_LOCK         the quiet-machine lock file; default <repo>\artifacts\.lane\quiet.lock. A second
#                                          checkout or worktree on the same machine names the first one's file here, so
#                                          that there is one lock for the machine
# The installed DCS Control (CLI and state) is found under %LOCALAPPDATA%, as the app itself does.
#
# What it does per flight: profile = the backup draft + overrides, applied with the INSTALLED CLI; a COPY of the
# applied profile folder under <runs>\<run>\live with the scenario's ini / settings.cfg edits and with the capture
# layer appended LAST to XR_ENABLE_API_LAYERS / XR_API_LAYER_PATH (the app's own files are never edited); DCS started
# from the copy's launch.json into the mission; FLY clicked and confirmed in dcs.log; the timed schedule; logs
# collected; verdict.py on every capture (after DCS has closed).
# In `finally`: DCS closed, cursor clip released, stock restored with the installed CLI's `restore`, the screen-off key
# put back to the value read before -Prep changed it, PimaxClient closed only when it was not open before the run,
# user state compared by hash with the backup and with the copy taken at the start of this run, quiet lock removed.
# Exit code 1 when a flight or the run failed (the cleanup above still runs), 0 otherwise.
param([Parameter(Mandatory)][string]$Scenario, [string]$Arm, [switch]$Both, [switch]$Twin, [switch]$Prep, [switch]$KeepPimax, [switch]$Force, [switch]$DryRun,
  # -OfxrDll: the frame-generation layer DLL flown in the option-ON flight instead of the installed one; -TwinOfxrDll: the same
  # for the twin. Only the COPY under rig\runs\<run>\live\ofxr is replaced; the installed app is never touched.
  [string]$OfxrDll, [string]$TwinOfxrDll,
  # -FlyArms: several arms flown one after the other in one run (one prep, one restore); each arm may carry its own ofxr /
  # diagnostics / quadviews / tapEnv keys, its own schedule and seconds (four-points round, 2026-11-16).
  [string[]]$FlyArms,
  # -QvDll: the Quad Views layer DLL flown instead of the installed one (both flights); only the COPY is changed.
  [string]$QvDll,
  [switch]$ClickFly, [switch]$AllowInput,   # the rig never takes the focus or sends input unless asked (user, 2026-11-22)
  [switch]$KeepDcsFront,   # pilot 2026-12-08: keep DCS in front during the flight (also the scenario / arm key "keepDcsFront"); see Keep-DcsFront
  [switch]$Background,     # 2026-12-16: the pilot works at the PC while this flies (background.ps1). Only go-fgdiag.ps1 -Background starts it, on the desktop of its own
  [switch]$MenuStart,      # 2026-12-16: DCS starts without --mission and the first mission is loaded from its main menu, as a pilot does (also the scenario / arm key "menuStart"); see Start-FromMenu
  # Where things are on this machine (see the head of the file): parameter, else environment variable, else default.
  [string]$StateBackup = $env:DCSC_RIG_STATE_BACKUP, [string]$MissionDir = $env:DCSC_RIG_MISSIONS, [string]$RunsDir = $env:DCSC_RIG_RUNS,
  [string]$TapDir = $env:DCSC_RIG_TAP_DIR, [string]$SavedGamesDcs = $env:DCSC_SAVED_GAMES_DCS, [string]$PimaxCtl = $env:DCSC_PIMAX_CTL,
  [string]$PimaxClient = $env:DCSC_PIMAX_CLIENT, [string]$PimaxReboot = $env:DCSC_PIMAX_REBOOT, [string]$QuietLock = $env:DCSC_QUIET_LOCK, [string]$IdleDeadline,
  # rig audit 2026-12-08 I5: the pilot's "I use the PC" flag, checked before each arm (default <repo>\artifacts\.lane\pilot-busy.flag)
  [string]$PilotBusyFlag = $env:DCSC_PILOT_BUSY_FLAG,
  [Parameter(Mandatory)][string]$Cli, [string]$RigTools = $(if ($env:DCSC_RIG_TOOLS) { $env:DCSC_RIG_TOOLS } else { 'E:\Storage\Code Projects\DCSControl\tools\rig' }))
$ErrorActionPreference = 'Stop'
if ($FlyArms) { $FlyArms = @($FlyArms | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ }) }      # pwsh -File hands a list over as one string
$Rig     = [IO.Path]::GetFullPath($RigTools)   # validation-08: -RigTools
$Repo    = [IO.Path]::GetFullPath((Join-Path $Rig '..\..'))
$RigData = Join-Path $Repo 'artifacts\rig'      # what a run leaves behind: git-ignored, never under tools\
$Runs    = if ($RunsDir) { [IO.Path]::GetFullPath($RunsDir) } else { Join-Path $RigData 'runs' }
$Backup  = if ($StateBackup) { [IO.Path]::GetFullPath($StateBackup) } else { $null }
$Cli     = [IO.Path]::GetFullPath($Cli)   # validation-08: the package under test (-Cli)
$State   = Join-Path $env:LOCALAPPDATA 'DcsControl'
if (-not $SavedGamesDcs) { $SavedGamesDcs = Join-Path $env:USERPROFILE 'Saved Games\DCS' }
$QvLog   = Join-Path $SavedGamesDcs 'Scripts\DcsQvCull\DcsQvCull.log'
$DcsLog  = Join-Path $SavedGamesDcs 'Logs\dcs.log'
$Ctl     = if ($PimaxCtl) { $PimaxCtl } else { Join-Path $Repo 'tools\runtime-probe\bin\pimax_ctl.exe' }
if (-not $PimaxClient) { $PimaxClient = Join-Path $env:ProgramFiles 'Pimax\PimaxClient\pimaxui\PimaxClient.exe' }
$Lock    = if ($QuietLock) { [IO.Path]::GetFullPath($QuietLock) } else { Join-Path $Repo 'artifacts\.lane\quiet.lock' }
$BusyFlag = if ($PilotBusyFlag) { [IO.Path]::GetFullPath($PilotBusyFlag) } else { Join-Path $Repo 'artifacts\.lane\pilot-busy.flag' }
if (-not $TapDir) { $TapDir = Join-Path $RigData 'capture-layer\bin' }
$TapDir  = [IO.Path]::GetFullPath($TapDir)
$TapDll  = Join-Path $TapDir 'XR_APILAYER_RIG_capture.dll'
$TapName = 'XR_APILAYER_RIG_capture'
$Script:Failed = [Collections.Generic.List[string]]::new()      # what failed in this run: the exit code at the end
$OfxrLayerOn = $OfxrDll; $OfxrLayerTwin = $TwinOfxrDll      # the -OfxrDll / -TwinOfxrDll files; $OfxrDll below is the layer's file name
$OfxrDll = 'XR_APILAYER_XRFrameBridge_diagnostic.dll'
$StateFiles = 'draft.json', 'live.json', 'settings.json', 'presets\active.txt', 'presets\Default.json'
New-Item -ItemType Directory -Force $Runs | Out-Null
$Steps = Join-Path $Runs 'steps.log'
. (Join-Path $PSScriptRoot 'd3d12core.ps1')   # 2026-12-16: where D3D12Core.dll was loaded, and what follows
$ModLib = Join-Path $PSScriptRoot 'dcs-modules.ps1'; if (Test-Path -LiteralPath $ModLib) { . $ModLib }      # listModules only
$Script:D3D12End = ''; $Script:D3D12Used = $false; $Script:StartBefore = $null; $Script:CleanEnd = $true
$MenuSrc = Join-Path $PSScriptRoot 'menu_start'; $MenuLib = Join-Path $MenuSrc 'menu-start.ps1'
if (Test-Path -LiteralPath $MenuLib) { . $MenuLib }      # menuStart only; without it a scenario that asks for it is a PROBLEM below

# ---- helpers (from a6.ps1 / a7.ps1 / win.ps1 / fly4.ps1) ----------------------------------------------------------
function Note([string]$s) { $l = "{0:yyyy-MM-dd HH:mm:ss} {1}" -f (Get-Date), $s; Add-Content -LiteralPath $Steps -Value $l; Write-Host $l }
function Read-Shared([string]$p) { try { $fs = [IO.File]::Open($p, 'Open', 'Read', 'ReadWrite,Delete'); try { $r = New-Object IO.StreamReader($fs); $r.ReadToEnd() } finally { $fs.Dispose() } } catch { '' } }
function Sha([string]$p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant() }
function Write-Utf8([string]$p, [string]$t) { [IO.File]::WriteAllText($p, $t, (New-Object Text.UTF8Encoding($false))) }
function Applied {
  $b = (Read-Shared (Join-Path $State 'originals\baseline.json')) | ConvertFrom-Json
  $r = [pscustomobject]@{ State = [string]$b.state; Id = $null; App = $null; Folder = $null }
  if ($b.state -eq 'applied' -and $b.current) {
    $r.Id = [string]$b.current.profileId; $r.App = [string]$b.current.appVersion
    $l = $b.current.entries | Where-Object { (Split-Path ([string]$_.path) -Leaf) -ieq 'launch.json' } | Select-Object -First 1
    if ($l) { $r.Folder = Split-Path ([string]$l.path) -Parent }
  }
  $r
}
function Cli-Version { (& $Cli help 2>&1 | Select-Object -First 1) }
function Apply-Profile([string]$Profile, [string]$Why = '') {
  if (Get-Process DCS -ErrorAction SilentlyContinue) { throw 'DCS is running: no apply' }
  $d = Get-Content (Join-Path $State 'draft.json') -Raw | ConvertFrom-Json
  $out = & $Cli apply --profile $Profile --dcs $d.dcs --options $d.options 2>&1 | Out-String
  $code = $LASTEXITCODE; $a = Applied
  Note "apply $(Split-Path $Profile -Leaf) [$Why] with $(Cli-Version): exit $code; applied = $($a.Id) by $($a.App)"
  if ($code -ne 0) { throw "apply failed ($code): $out" }
  $a
}
function Restore-Stock {
  if (Get-Process DCS -ErrorAction SilentlyContinue) { throw 'DCS running: no restore' }
  $o = & $Cli restore 2>&1 | Out-String; $c = $LASTEXITCODE
  $s = (& $Cli status 2>&1 | Out-String | ConvertFrom-Json)
  Note "restore exit $c; status state=$($s.state) count=$($s.count)"
  if ($s.state -ne 'clean') { Note "WARNING: the app's state is '$($s.state)' after restore: open DCS Control and use Restore" }
}
# Sets key=value in the LAST section of that name (Quad Views' settings.cfg: a later section of the same name wins).
function Set-IniKey([string]$Text, [string]$Section, [string]$Key, [string]$Value) {
  $nl = if ($Text.Contains("`r`n")) { "`r`n" } else { "`n" }
  $lines = [Collections.Generic.List[string]]($Text -split "`r?`n"); $start = -1
  for ($i = 0; $i -lt $lines.Count; $i++) { if ($lines[$i].Trim() -ieq "[$Section]") { $start = $i } }
  if ($start -lt 0) { $lines.Add("[$Section]"); $lines.Add("$Key=$Value"); return ($lines -join $nl) }
  $end = $lines.Count
  for ($i = $start + 1; $i -lt $lines.Count; $i++) { if ($lines[$i].TrimStart().StartsWith('[')) { $end = $i; break } }
  $rx = '^\s*' + [regex]::Escape($Key) + '\s*='; $found = -1
  for ($i = $start + 1; $i -lt $end; $i++) { if ($lines[$i] -match $rx) { $found = $i } }
  if ($found -ge 0) { $lines[$found] = "$Key=$Value" } else { $at = $end; while ($at -gt $start + 1 -and $lines[$at - 1].Trim() -eq '') { $at-- }; $lines.Insert($at, "$Key=$Value") }
  $lines -join $nl
}
function Edit-IniFile([string]$Path, [string]$Section, $Pairs) {
  if (-not $Pairs) { return }
  for ($try = 1; ; $try++) {
    try { $bytes = [IO.File]::ReadAllBytes($Path); $t = [IO.File]::ReadAllText($Path); break }
    catch [System.IO.IOException] { if ($try -ge 50) { throw }; Start-Sleep -Milliseconds 100 }
  }
  $utf16 = ($bytes.Length -ge 2 -and $bytes[0] -eq 0xFF -and $bytes[1] -eq 0xFE)
  foreach ($p in $Pairs.PSObject.Properties) { $t = Set-IniKey $t $Section $p.Name ([string]$p.Value) }
  # rig audit 2026-12-08 M9: atomic replace. The new text goes to a temp file in the same folder, then a rename over the
  # ini (MoveFileEx REPLACE_EXISTING): a live-reloading reader sees the old or the new file, never a half-written one.
  # 2026-12-03: the engine module may hold the ini open while it reads it (live reload): retry the rename.
  $tmp = Join-Path (Split-Path $Path -Parent) ('.' + (Split-Path $Path -Leaf) + ".rig-$PID.tmp")
  if ($utf16) { [IO.File]::WriteAllText($tmp, $t, [Text.Encoding]::Unicode) } else { Write-Utf8 $tmp $t }
  for ($try = 1; ; $try++) {
    try { [IO.File]::Move($tmp, $Path, $true); break }
    catch [System.IO.IOException] { if ($try -ge 50) { Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue; throw }; Start-Sleep -Milliseconds 100 }
    catch [System.UnauthorizedAccessException] { if ($try -ge 50) { Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue; throw }; Start-Sleep -Milliseconds 100 }
  }
  # rig audit C1: every ini write while DCS runs -> <arm>\live-writes.tsv (time, file, [section] key=value)
  if ($Script:LiveWrites) {
    try {
      if (-not (Test-Path -LiteralPath $Script:LiveWrites)) { [IO.File]::WriteAllText($Script:LiveWrites, "time`tfile`tsetting`n") }
      $now = (Get-Date).ToString('o')
      [IO.File]::AppendAllText($Script:LiveWrites, (($Pairs.PSObject.Properties | ForEach-Object { "$now`t$Path`t[$Section] $($_.Name)=$($_.Value)`n" }) -join ''))
    } catch { }
  }
}
function Pimax-Ready([int]$StableSec = 40, [int]$TimeoutSec = 240) {
  $t0 = Get-Date
  while ($true) {
    $why = ''
    if (-not (Get-Process pi_server -ErrorAction SilentlyContinue)) { throw 'pi_server is not running (start Pimax Play, or use -Prep)' }
    $log = Get-ChildItem (Join-Path $env:LOCALAPPDATA 'Pimax\runtime\pvr_srv_log_*.txt') | Sort-Object LastWriteTime -Descending | Select-Object -First 1
    $m = [regex]::Matches((Read-Shared $log.FullName), '\[(\d\d-\d\d-\d\d \d\d:\d\d:\d\d)\.\d+\]\[[^\]]*\]\[info\]\[PSRV\] global error code:(\d+)')
    if ($m.Count) {
      $last = $m[$m.Count - 1]; $code = [int]$last.Groups[2].Value
      $age = ((Get-Date) - [datetime]::ParseExact($last.Groups[1].Value, 'yy-MM-dd HH:mm:ss', [Globalization.CultureInfo]::InvariantCulture)).TotalSeconds
      if ($code -eq 0 -and $age -ge $StableSec) { return "Pimax ready (code 0 for $([int]$age) s)" }
      $why = "code $code, $([int]$age) s"
    } else { $why = 'no global error code' }
    if (((Get-Date) - $t0).TotalSeconds -gt $TimeoutSec) { throw "Pimax runtime not ready within $TimeoutSec s ($why)" }
    Start-Sleep 2
  }
}
function Slam { $srv = Get-ChildItem (Join-Path $env:LOCALAPPDATA 'Pimax\runtime\pvr_srv_log_*.txt') -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1; if ($srv) { ((Read-Shared $srv.FullName) -split "`n" | Select-String 'slam warning flags' | Select-Object -Last 1).Line } }
function Dcs-LogHead { if (Test-Path -LiteralPath $DcsLog) { ((Read-Shared $DcsLog) -split "`n" | Select-Object -First 1) } else { '' } }
function State-Check([string]$Snapshot) {
  $bad = 0
  foreach ($n in $StateFiles) {
    $live = Join-Path $State $n; $bak = Join-Path $Backup $n; $snap = Join-Path $Snapshot $n
    $vsBak = if ((Test-Path $live) -and (Test-Path $bak) -and (Sha $live) -eq (Sha $bak)) { 'same as backup' } else { 'DIFFERENT from backup' }
    $vsSnap = if ((Test-Path $live) -and (Test-Path $snap) -and (Sha $live) -eq (Sha $snap)) { 'same as at the start of this run' } else { $bad++; 'DIFFERENT from the start of this run' }
    Note "state ${n}: $vsBak; $vsSnap"
  }
  if ($bad) { Note "WARNING: $bad user state file(s) changed during this run. The copies taken at the start are in $Snapshot (nothing was written back)." }
}
Add-Type -AssemblyName System.Drawing
if (-not ('Rig.W' -as [type])) {
Add-Type -Namespace Rig -Name W -MemberDefinition @'
[StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
[StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
[DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
[DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
[DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
[DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
[DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
[DllImport("user32.dll")] public static extern bool GetCursorPos(out POINT p);
[DllImport("user32.dll")] public static extern bool ClipCursor(IntPtr rect);
[DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
[DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, UIntPtr e);
[DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint f, UIntPtr e);
[DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
[DllImport("user32.dll")] public static extern uint MapVirtualKeyW(uint code, uint type);
[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
[DllImport("user32.dll")] public static extern bool AttachThreadInput(uint a, uint b, bool attach);
[DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
[DllImport("user32.dll")] public static extern void SwitchToThisWindow(IntPtr h, bool altTab);
[DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, System.Text.StringBuilder s, int n);
[DllImport("user32.dll")] public static extern short GetKeyState(int vk);
[DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(POINT p);
[DllImport("user32.dll")] public static extern IntPtr GetAncestor(IntPtr h, uint f);
'@
[Rig.W]::SetProcessDPIAware() | Out-Null
}
if (-not ('Rig.S' -as [type])) {
Add-Type -Namespace Rig -Name S -MemberDefinition @"
[StructLayout(LayoutKind.Sequential)] struct LII { public uint cbSize; public uint dwTime; }
[DllImport("user32.dll")] static extern bool GetLastInputInfo(ref LII p);
[DllImport("user32.dll", EntryPoint="keybd_event")] static extern void kb(byte vk, byte scan, uint f, UIntPtr e);
[DllImport("user32.dll", EntryPoint="mouse_event")] static extern void me(uint f, int dx, int dy, uint d, UIntPtr e);
[DllImport("user32.dll", EntryPoint="SetCursorPos")] static extern bool scp(int x, int y);
[StructLayout(LayoutKind.Sequential)] public struct RC { public int L, T, R, B; }
[StructLayout(LayoutKind.Sequential)] struct MI { public int cbSize; public RC rcMonitor; public RC rcWork; public uint dwFlags; }
[DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
[DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RC r);
[DllImport("user32.dll")] static extern IntPtr MonitorFromWindow(IntPtr h, uint f);
[DllImport("user32.dll")] static extern bool GetMonitorInfo(IntPtr m, ref MI i);
[DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, System.Text.StringBuilder s, int n);
static uint lastSynth = 0, lastUser = 0; static bool init = false;
public static bool Off = false;   // a background flight: no key, no mouse, whoever asks
static uint LastInput() { LII l = new LII(); l.cbSize = 8; GetLastInputInfo(ref l); return l.dwTime; }
public static void Sample() { uint li = LastInput(); if (!init || (int)(li - lastSynth) > 400) { lastUser = li; } init = true; }
static void Done() { lastSynth = (uint)Environment.TickCount; }
public static double UserIdleSec() { Sample(); return ((uint)Environment.TickCount - lastUser) / 1000.0; }
public static void keybd_event(byte vk, byte scan, uint f, UIntPtr e) { if (Off) return; Sample(); kb(vk, scan, f, e); Done(); }
public static void mouse_event(uint f, int dx, int dy, uint d, UIntPtr e) { if (Off) return; Sample(); me(f, dx, dy, d, e); Done(); }
public static bool SetCursorPos(int x, int y) { if (Off) return false; Sample(); bool r = scp(x, y); Done(); return r; }
public static string FullScreen(int ignorePid) {
  IntPtr h = GetForegroundWindow(); if (h == IntPtr.Zero) return "";
  uint pid; GetWindowThreadProcessId(h, out pid); if ((int)pid == ignorePid) return "";
  var sb = new System.Text.StringBuilder(256); GetClassNameW(h, sb, 256); string c = sb.ToString();
  if (c == "Progman" || c == "WorkerW" || c == "Shell_TrayWnd") return "";
  RC r; GetWindowRect(h, out r); MI mi = new MI(); mi.cbSize = Marshal.SizeOf(typeof(MI)); GetMonitorInfo(MonitorFromWindow(h, 2), ref mi);
  if (r.L <= mi.rcMonitor.L && r.T <= mi.rcMonitor.T && r.R >= mi.rcMonitor.R && r.B >= mi.rcMonitor.B) return "pid " + pid + " class " + c;
  return "";
}
"@
}
$Script:IdleEnd = if ($IdleDeadline) { [datetime]::Parse($IdleDeadline) } else { (Get-Date).AddHours(3) }
# live-07b idle gate: the user's own last input (synthetic input of this script excluded) >= 5 min, no full-screen app in front, not locked
$Script:LockSec = 120   # TEST-METHOD #2: no longer wait inside a round
if ($Background) { . (Join-Path $PSScriptRoot 'background.ps1'); if (-not $DryRun) { Assert-OwnDesktop }; [Rig.S]::Off = $true; $env:DCSC_RIG_VRAMSNAP_ELEVATE = '0' }
function Wait-Idle([string]$What) {
  if ($Background) { return }   # the pilot is there, and may lock the screen too
  $tl = $null
  while ($true) {
    $dcsPid = [int]$(($p = Get-Process DCS -ErrorAction SilentlyContinue | Select-Object -First 1) | ForEach-Object { $_.Id }) 
    $idle = [Rig.S]::UserIdleSec(); $fs = [Rig.S]::FullScreen($dcsPid); $locked = [bool](Get-Process LogonUI -ErrorAction SilentlyContinue)
    if (-not $locked) { Note "gate ($What, round 3: idle and full-screen checks dropped at the user's word): user idle $([int]$idle) s, full screen '$fs', not locked: go"; return }
    if ($locked) { if (-not $tl) { $tl = Get-Date }; if (((Get-Date) - $tl).TotalSeconds -ge $Script:LockSec) { throw "idle gate ($What): the screen is locked (LogonUI) for $Script:LockSec s: the round ends" } }
    if ((Get-Date) -gt $Script:IdleEnd) { throw "idle gate ($What): no idle window before $($Script:IdleEnd.ToString('HH:mm'))" }
    $nap = [Math]::Min(15, $Script:LockSec)
    Note "idle gate ($What): waiting (user idle $([int]$idle) s; full screen '$fs'; locked $locked); next look in $([int]$nap) s"
    Start-Sleep ([int]$nap)
  }
}if (-not ('Rig.T' -as [type])) { Add-Type -Namespace Rig -Name T -MemberDefinition '[DllImport("winmm.dll")] public static extern uint timeBeginPeriod(uint ms); [DllImport("winmm.dll")] public static extern uint timeEndPeriod(uint ms);' }
# DCS key names -> virtual keys (the ones a binding of ours can meet). Events carry the scan code too: DCS reads those.
$DcsKeys = @{ 'Scroll' = 0x91; 'Pause' = 0x13; 'Num0' = 0x60; 'Num1' = 0x61; 'Num2' = 0x62; 'Num3' = 0x63; 'Num4' = 0x64; 'Num5' = 0x65; 'Num6' = 0x66; 'Num7' = 0x67; 'Num8' = 0x68; 'Num9' = 0x69
  'Home' = 0x24; 'End' = 0x23; 'Insert' = 0x2D; 'Delete' = 0x2E; 'PageUp' = 0x21; 'PageDown' = 0x22; 'Space' = 0x20; 'Enter' = 0x0D; 'Tab' = 0x09; 'Back' = 0x08
  'LCtrl' = 0xA2; 'RCtrl' = 0xA3; 'LShift' = 0xA0; 'RShift' = 0xA1; 'LAlt' = 0xA4; 'RAlt' = 0xA5; 'LWin' = 0x5B; 'RWin' = 0x5C }
1..12 | ForEach-Object { $DcsKeys["F$_"] = 0x6F + $_ }; 65..90 | ForEach-Object { $DcsKeys[[string][char]$_] = $_ }; 48..57 | ForEach-Object { $DcsKeys[[string][char]$_] = $_ }
function Send-Key([int]$Vk, [bool]$Up) { [Rig.S]::keybd_event([byte]$Vk, [byte]([Rig.W]::MapVirtualKeyW([uint32]$Vk, 0)), $(if ($Up) { 2 } else { 0 }), [UIntPtr]::Zero) }
# The keyboard binding of DCS's "recenter VR Headset" (iHeadTrackerPosReset, UiLayer). The installed DCS has NO default
# key for it (Config\Input\UiLayer\keyboard\default.lua lists the command without combos); the user's own binding is in
# <Saved Games DCS>\Config\Input\UiLayer\keyboard\Keyboard.diff.lua (read only here).
function Get-RecenterBinding {
  $f = Join-Path $SavedGamesDcs 'Config\Input\UiLayer\keyboard\Keyboard.diff.lua'
  if (-not (Test-Path -LiteralPath $f)) { return $null }
  $m = [regex]::Match((Get-Content -LiteralPath $f -Raw), '(?s)\["added"\]\s*=\s*\{(?<a>(?:(?!\["name"\]).)*?)\},\s*\["name"\]\s*=\s*"recenter VR Headset"')
  if (-not $m.Success) { return $null }
  $key = [regex]::Match($m.Groups['a'].Value, '\["key"\]\s*=\s*"([^"]+)"'); if (-not $key.Success) { return $null }
  $mods = @([regex]::Matches($m.Groups['a'].Value, '\[\d+\]\s*=\s*"([^"]+)"') | ForEach-Object { $_.Groups[1].Value })
  [pscustomobject]@{ Key = $key.Groups[1].Value; Mods = $mods; File = $f }
}
function Invoke-Recenter($Rec, $A) {
  $b = if ($A.key) { [pscustomobject]@{ Key = [string]$A.key; Mods = @($A.mods | Where-Object { $_ }); File = 'scenario' } } else { Get-RecenterBinding }
  if (-not $b) { throw "recenter: no keyboard binding of 'recenter VR Headset' found (DCS has none by default; bind a key in DCS: Options, Controls, UI Layer)" }
  $all = @($b.Mods) + $b.Key; foreach ($k in $all) { if (-not $DcsKeys.ContainsKey($k)) { throw "recenter: key '$k' of the binding is not in the runner's key table" } }
  $fg = Focus-Dcs; Start-Sleep -Milliseconds 200
  if (-not $fg) { Note "$($Rec.run) recenter: DCS is not in the foreground ($Script:FocusHow)" }
  $taps = if ($A.taps) { [int]$A.taps } elseif ($b.Key -in 'Scroll', 'CapsLock', 'NumLock') { 2 } else { 1 }      # a lock key is pressed twice so its lamp ends as it was (the second press recenters again: same pose)
  for ($i = 0; $i -lt $taps; $i++) {
    foreach ($k in $b.Mods) { Send-Key $DcsKeys[$k] $false }; Send-Key $DcsKeys[$b.Key] $false; Start-Sleep -Milliseconds 90; Send-Key $DcsKeys[$b.Key] $true; foreach ($k in $b.Mods) { Send-Key $DcsKeys[$k] $true }
    Start-Sleep -Milliseconds 350
  }
  Note "$($Rec.run) recenter VR: key $(($all) -join '+') sent $taps time(s), Scroll Lock state now $([Rig.W]::GetKeyState(0x91) -band 1) (binding from $($b.File); DCS in the foreground: $fg)"
}
if (-not ('Rig.P' -as [type])) { Add-Type -Namespace Rig -Name P -MemberDefinition @'
[StructLayout(LayoutKind.Sequential)] public struct PT { public int X, Y; }
[DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(PT p);
[DllImport("user32.dll")] public static extern IntPtr GetAncestor(IntPtr h, uint flags);
'@ }
# PASSIVE focus record (user, 2026-11-22: the rig never steals focus or puts anything on screen): every 0.5 s from the
# DCS start until the flight is confirmed, which window is in the foreground and which window is seen at the centre of
# DCS's client area (WindowFromPoint), written to <run>\foreground.tsv. Reads only; no input, no window changes.
$FgSampler = {
  param([string]$Out, [string]$StopFile)
  "time`tforeground`tforegroundTitle`tdcsForeground`tdcsCentre`tdcsIconic" | Set-Content -LiteralPath $Out
  $name = { param([IntPtr]$h) $procId = 0; [Rig.W]::GetWindowThreadProcessId($h, [ref]$procId) | Out-Null; $p = Get-Process -Id $procId -ErrorAction SilentlyContinue; if ($p) { $p.ProcessName } else { "pid $procId" } }
  $t0 = Get-Date
  while (-not (Test-Path -LiteralPath $StopFile) -and ((Get-Date) - $t0).TotalMinutes -lt 45) {   # rig-next: 20 -> 45 min (flights with restarts)
    try {
      $f = [Rig.W]::GetForegroundWindow(); $sb = New-Object Text.StringBuilder 200; [Rig.W]::GetWindowTextW($f, $sb, 200) | Out-Null
      $d = Get-Process DCS -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
      $centre = ''; $isFg = ''; $icon = ''
      if ($d) {
        $h = $d.MainWindowHandle; $isFg = [string]($f -eq $h); $icon = [string][Rig.W]::IsIconic($h)
        $r = New-Object Rig.W+RECT; [Rig.W]::GetClientRect($h, [ref]$r) | Out-Null; $p = New-Object Rig.W+POINT; [Rig.W]::ClientToScreen($h, [ref]$p) | Out-Null
        $pt = New-Object Rig.P+PT; $pt.X = $p.X + [int]($r.R / 2); $pt.Y = $p.Y + [int]($r.B / 2)
        $w = [Rig.P]::GetAncestor([Rig.P]::WindowFromPoint($pt), 2); $centre = & $name $w
      }
      "{0:o}`t{1}`t{2}`t{3}`t{4}`t{5}" -f (Get-Date), (& $name $f), ($sb.ToString() -replace '\t', ' '), $isFg, $centre, $icon | Add-Content -LiteralPath $Out
    } catch { }
    Start-Sleep -Milliseconds 500
  }
}
# BSOD safety (pilot 2026-12-06, after the 5th nvlddmkm 0x139 at the load -> 3D transition; bsod-2026-12-06
# BSOD_CORRELATION.md safe steps 2-4): from the DCS start to the end of the flight, every second one line of GPU memory
# and load (nvidia-smi) plus the phase seen in the logs, and every 5 s a copy of dcs.log, DcsQvCull.log and rigtap.log,
# all written through to disk (a bugcheck loses what sits in the file cache). Reads only.
$SafetySampler = {
  param([string]$RunDir, [string]$DcsLog, [string]$QvLog, [string]$StopFile, [string]$GuardLib, [string]$SnapFile, $Bg)   # $Bg: a background flight, { lib, stop, mute }
  . $GuardLib   # vram-tools (2026-12-07): the guard's decision (vramguard.ps1, a copy of tools\rig\vramguard.ps1 of tool/f7-vram-tools)
  $dir = Join-Path $RunDir 'live-logs'; New-Item -ItemType Directory -Path $dir -Force | Out-Null
  $tsv = Join-Path $dir 'vram.tsv'
  function WT([string]$p, [byte[]]$b, [bool]$append) {
    $fs = New-Object IO.FileStream($p, $(if ($append) { 'Append' } else { 'Create' }), 'Write', 'Read', 4096, [IO.FileOptions]::WriteThrough)
    try { $fs.Write($b, 0, $b.Length); $fs.Flush($true) } finally { $fs.Dispose() }
  }
  function RS([string]$p) { try { $fs = [IO.File]::Open($p, 'Open', 'Read', 'ReadWrite,Delete'); try { $m = New-Object IO.MemoryStream; $fs.CopyTo($m); $m.ToArray() } finally { $fs.Dispose() } } catch { $null } }
  WT $tsv ([Text.Encoding]::UTF8.GetBytes("time`tgpuMemUsedMiB`tgpuMemTotalMiB`tgpuUtil`tdcsPid`tphase`tdcsBudgetMiB`tdcsUsageMiB`tdcsHeadroomMiB`tguardSource`n")) $false
  $smi = Join-Path $env:WINDIR 'System32\nvidia-smi.exe'; $n = 0; $t0 = Get-Date; $guard = New-VramGuard; $guarded = $false
  # 2026-12-16: the same question once a second also asks for power, clocks and what holds the clock down: <run>\card.tsv (no second program; about 1 ms of CPU more).
  # Read only, the power limit is the pilot's. A card that does not answer all of it is asked for the memory alone, as before: the VRAM guard needs that.
  $card = Join-Path $RunDir 'card.tsv'; $ask = 'memory.used,memory.total,utilization.gpu'; $extra = 'power.draw.instant', 'power.draw.average', 'enforced.power.limit', 'clocks.gr', 'clocks.mem', 'temperature.gpu', 'clocks_event_reasons.active', 'clocks_event_reasons_counters.sw_power_cap'
  try { [IO.File]::WriteAllText($card, "time`tgpuUtil`t$($extra -join "`t")`n") } catch { }
  $qvAge = 70   # the payload's vram line: [Log] VramIntervalSec (60 by default) + 10; re-read from the log's own spacing below
  $roomLow = @{}; if ($Bg) { . $Bg.lib }
  $end = {   # DCS asked to leave, 15 s later ended
    param($p)
    if ($Bg) { Wait-MuteBack $Bg.mute }
    $mf = Join-Path $RunDir 'menu.flag'   # a start from the menu: its plugin ends DCS, a window close would only bring up a question
    try { if (Test-Path -LiteralPath $mf) { [IO.File]::WriteAllText("$mf.quit", "quit`n") } else { [void]$p.CloseMainWindow() } } catch { }
    if (-not $p.WaitForExit(15000)) { try { $p.Kill() } catch { } }
  }
  while (-not (Test-Path -LiteralPath $StopFile) -and ((Get-Date) - $t0).TotalMinutes -lt $(if ($Bg) { 100 } else { 45 })) {   # rig-next: 25 -> 45 min (flights with restarts)
    if ($Bg -and -not $guarded) {   # first, and without nvidia-smi: the pilot's stop and the memory of the PC
      try {
        $d = Get-Process DCS -ErrorAction SilentlyContinue | Select-Object -First 1
        $room = Get-RoomNow -NoGpu:($n % 3 -ne 0)
        $why = $(if (Test-Path -LiteralPath $Bg.stop) { 'stopped by the pilot' } else { Step-Room $roomLow $room })
        if ($n % 5 -eq 0) { WT (Join-Path $dir 'background.tsv') ([Text.Encoding]::UTF8.GetBytes("$($(if (-not $n) { "time`tramFreeMb`tcommitFreeMb`tdcsPrivateMb`tdcsCores`n" }))$((Get-Date).ToString('o'))`t$($room.ramMb)`t$($room.commitMb)`t$(if ($d) { [int]($d.PrivateMemorySize64 / 1MB) })`t$(if ($d) { [int]$d.TotalProcessorTime.TotalSeconds })`n")) $true }
        if ($why -and $d) {
          $guarded = $true; WT (Join-Path $dir 'background-stop.txt') ([Text.Encoding]::UTF8.GetBytes("$((Get-Date).ToString('o')) $why`n")) $true
          & $end $d; WT (Join-Path $dir 'background-stop.txt') ([Text.Encoding]::UTF8.GetBytes("$((Get-Date).ToString('o')) DCS gone: $($d.HasExited)`n")) $true
        }
      } catch { }
    }
    try {
      $q = (& $smi "--query-gpu=$((@($ask) + $extra) -join ',')" --format=csv,noheader,nounits 2>$null | Select-Object -First 1) -replace '\s', ''
      if ($extra -and @($q -split ',').Count -ne 3 + $extra.Count) { $extra = @(); $q = (& $smi "--query-gpu=$ask" --format=csv,noheader,nounits 2>$null | Select-Object -First 1) -replace '\s', '' }
      if ($extra) { try { [IO.File]::AppendAllText($card, "$((Get-Date).ToString('o'))`t$(@($q -split ',')[2..(2 + $extra.Count)] -join "`t")`n") } catch { } }
      $d = Get-Process DCS -ErrorAction SilentlyContinue | Select-Object -First 1
      $phase = 'start'
      # a log not written since the sampler started is the previous flight's: not read (no stale phase)
      $fresh = { param($f) (Test-Path -LiteralPath $f) -and (Get-Item -LiteralPath $f).LastWriteTime -ge $t0 }
      $dl = if (& $fresh $DcsLog) { RS $DcsLog } else { $null }; $ql = if (& $fresh $QvLog) { RS $QvLog } else { $null }
      $dt = if ($dl) { [Text.Encoding]::UTF8.GetString($dl) } else { '' }; $qt = if ($ql) { [Text.Encoding]::UTF8.GetString($ql) } else { '' }
      if ($dt -match 'loadMission Done') { $phase = 'briefing' }
      if ($qt -match 'dlss repair: first view') { $phase = 'first 3D frames' }
      if ($dt -match 'WWT \(Main\): (?!Wwt export|Export )\S') { $phase = 'flying' }
      $p = $q -split ','
      # VRAM guard (vram-tools, 2026-12-07; tools\rig\vramguard.ps1 has the rule and why): DCS's own budget minus its
      # usage (vramsnap.exe's 1 s focus samples, else the payload's "vram:" line), closing DCS after 20 s more than 512 MB
      # over its budget while flying past a 120 s grace (re-armed at each mission load); the old GPU-total rule (within
      # 1.6 GB of the total) is a secondary log line and the fallback when no DCS budget source is fresh. Replayed on
      # the 38 recorded flights it closes only 0937 (09:43:20; the old rule 09:43:19, the freeze about a minute later).
      $vl = [regex]::Matches($qt, '(?m)^(\d{2}):(\d{2}):(\d{2})\.\d{3} vram: DCS uses')
      if ($vl.Count -ge 2) { $a1 = $vl[$vl.Count - 2].Groups; $a2 = $vl[$vl.Count - 1].Groups; $gap = (([int]$a2[1].Value * 3600 + [int]$a2[2].Value * 60 + [int]$a2[3].Value) - ([int]$a1[1].Value * 3600 + [int]$a1[2].Value * 60 + [int]$a1[3].Value)); if ($gap -gt 0 -and $gap -lt 3600) { $qvAge = $gap + 10 } }
      $gs = @{ time = (Get-Date); phase = $phase; dcs = [bool]$d; loads = ([regex]::Matches($dt, 'loadMission Done')).Count
        snap = $(if ($SnapFile) { Read-SnapFocus $SnapFile }); qv = (Read-QvVram $qt); qvMaxAgeSec = $qvAge
        gpuUsedMb = $(if ($p.Count -ge 2) { [int]$p[0] } else { 0 }); gpuTotalMb = $(if ($p.Count -ge 2) { [int]$p[1] } else { 0 }) }
      $gr = Step-VramGuard $guard $gs
      WT $tsv ([Text.Encoding]::UTF8.GetBytes(("{0:o}`t{1}`t{2}`t{3}`t{4}`t{5}`t{6}`t{7}`t{8}`t{9}`n" -f $gs.time, $p[0], $p[1], $p[2], $(if ($d) { $d.Id } else { '' }), $phase,
        $(if ($gr.source) { [int]$gr.budgetMb }), $(if ($gr.source) { [int]$gr.usageMb }), $(if ($gr.source) { [int]$gr.headroomMb }), $(if ($gr.source) { $gr.source } else { 'none' })))) $true
      if ($gr.lines.Count) { WT (Join-Path $dir 'vram-guard.txt') ([Text.Encoding]::UTF8.GetBytes((($gr.lines | ForEach-Object { $_ + "`n" }) -join ''))) $true }
      if ($gr.action -eq 'close' -and $d -and -not $guarded) {
        $guarded = $true
        WT (Join-Path $dir 'vram-guard.txt') ([Text.Encoding]::UTF8.GetBytes(("{0:o} VRAM guard: DCS pid {1}: window close, ended after 15 s if still running`n" -f (Get-Date), $d.Id))) $true
        & $end $d
      }
      if ($n % 5 -eq 0) {
        if ($dl) { WT (Join-Path $dir 'dcs.log') $dl $false }
        if ($ql) { WT (Join-Path $dir 'DcsQvCull.log') $ql $false }
        $tl = RS (Join-Path $RunDir 'tap\rigtap.log'); if ($tl) { WT (Join-Path $dir 'rigtap.log') $tl $false }
      }
    } catch { }
    $n++; Start-Sleep -Milliseconds 1000
  }
}
# What every program takes (2026-12-16: TobiiGameHub.exe used 1.1 cores in two flights, a TeamViewer session 2.3 in one, and nobody knew). Every 10 s:
# <run>\load.tsv, each process above 0.05 cores; <run>\cpuperf.tsv, "% Processor Performance" per logical CPU. Measures only; about 0.1 s of one CPU a look.
$LoadSampler = {
  param([string]$RunDir, [string]$StopFile)
  $tsv = Join-Path $RunDir 'load.tsv'; $perf = Join-Path $RunDir 'cpuperf.tsv'; $prev = @{}; $t0 = [Diagnostics.Stopwatch]::StartNew(); $last = 0.0
  [IO.File]::WriteAllText($tsv, "time`tcores`tpid`tprocess`n"); $head = $false
  $inv = [Globalization.CultureInfo]::InvariantCulture
  while (-not (Test-Path -LiteralPath $StopFile) -and $t0.Elapsed.TotalMinutes -lt 90) {
    try {
      $now = $t0.Elapsed.TotalSeconds; $cur = @{}; $out = ''; $at = (Get-Date).ToString('o')
      foreach ($p in [Diagnostics.Process]::GetProcesses()) {
        try { $c = $p.TotalProcessorTime.TotalSeconds; $k = "$($p.Id) $($p.ProcessName)"; $cur[$k] = $c; if ($last -and $prev.ContainsKey($k)) { $u = ($c - $prev[$k]) / ($now - $last); if ($u -ge 0.05) { $out += "$at`t$($u.ToString('0.00', $inv))`t$($p.Id)`t$($p.ProcessName)`n" } } } catch { } finally { $p.Dispose() }
      }
      $prev = $cur; $last = $now; if ($out) { [IO.File]::AppendAllText($tsv, $out) }
      $s = @(Get-CimInstance Win32_PerfFormattedData_Counters_ProcessorInformation -Property Name, PercentProcessorPerformance -ErrorAction Stop | Where-Object Name -match '^\d+,\d+$' | Sort-Object { [int]($_.Name -split ',')[1] })
      if (-not $head) { $head = $true; [IO.File]::WriteAllText($perf, "time`t$(($s | ForEach-Object { "cpu$(($_.Name -split ',')[1])" }) -join "`t")`n") }
      [IO.File]::AppendAllText($perf, "$at`t$(($s | ForEach-Object PercentProcessorPerformance) -join "`t")`n")
    } catch { }
    for ($i = 0; $i -lt 20 -and -not (Test-Path -LiteralPath $StopFile); $i++) { Start-Sleep -Milliseconds 500 }
  }
}
function Start-LoadSampler([string]$RunDir, $Rec) {
  Stop-LoadSampler
  try {
    $o = Get-CimInstance Win32_OperatingSystem; $g = @(Get-CimInstance Win32_VideoController | Where-Object Name -match 'NVIDIA' | Select-Object -First 1)
    $Rec['pc'] = [ordered]@{ boot = $o.LastBootUpTime.ToString('o'); windows = "$($o.Version).$((Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion').UBR)"; driver = [string]$g.DriverVersion }
  } catch { Note "$($Rec.run) boot time, Windows build, driver not read: $($_.Exception.Message)" }
  $Script:LoadStop = Join-Path $RunDir 'load.stop'; Remove-Item -LiteralPath $Script:LoadStop -ErrorAction SilentlyContinue
  $Script:LoadJob = Start-ThreadJob -ScriptBlock $LoadSampler -ArgumentList $RunDir, $Script:LoadStop
}
# At every watchdog of a start (the first comes within its first minutes): the programs that have to be closed in test flights, and work of our own.
function Assert-PcFree {
  $d = @(Get-Process @($(if ($env:DCSC_DISTURBERS) { $env:DCSC_DISTURBERS -split ',' } else { 'TobiiGameHub', 'TeamViewer_Desktop' })) -ErrorAction SilentlyContinue | ForEach-Object ProcessName | Select-Object -Unique)
  if ($d.Count -and $Background) { Note "$($d -join ', ') is running (the pilot's; a background flight times nothing)"; $d = @() }
  if ($d.Count) { throw "watchdog ABORT (INVALID): start check: $($d -join ', ') is running: close it (no script does)" }
  $b = @(Get-Process cl, link, ninja, cmake, ctest, MSBuild, cargo, rustc, test_main, 'DcsQvCull*Tests*' -ErrorAction SilentlyContinue | ForEach-Object ProcessName | Select-Object -Unique)
  if ($b.Count) { throw "watchdog ABORT (INVALID): start check: our own work is running: $($b -join ', ')" }
}
# 2026-12-16: the stall recorder beside every start: <run>\dpc.log, the longest driver stall (DPC) per CPU, written through to the disk (dpc_watch.cpp of
# fix/vb-pin-safe c6bfb737, native\dcsqvcull\tools\vb_pin_stress). A report only: without it, or when it fails, the flight goes on. It ends with DCS.
function Start-StallWatch([string]$RunDir, [int]$DcsPid) {
  try {
    $exe = $(if ($env:DCSC_RIG_DPCWATCH) { $env:DCSC_RIG_DPCWATCH } else { Join-Path $PSScriptRoot 'dpc_watch.exe' }); if (-not (Test-Path -LiteralPath $exe)) { Note "stall recorder: $exe is missing, the flight goes on without it"; return }
    $Script:StallProc = Start-Process -FilePath $exe -ArgumentList '--out', "`"$(Join-Path $RunDir 'dpc.log')`"", '--pid', "$DcsPid", '--seconds', '14400' -WindowStyle Hidden -PassThru -ErrorAction Stop; [void]$Script:StallProc.Handle
  } catch { Note "stall recorder: not started ($($_.Exception.Message)), the flight goes on without it" }
}
function Stop-StallWatch {
  $p = $Script:StallProc; $Script:StallProc = $null; if (-not $p) { return }
  try { if (-not $p.WaitForExit(3000)) { $p.Kill(); [void]$p.WaitForExit(3000) } } catch { }
}
function Stop-LoadSampler { if ($Script:LoadJob) { Set-Content -LiteralPath $Script:LoadStop -Value 'stop'; $Script:LoadJob | Wait-Job -Timeout 15 | Out-Null; $Script:LoadJob | Remove-Job -Force -ErrorAction SilentlyContinue; $Script:LoadJob = $null } }
function Stop-SafetySampler { if ($Script:SafeJob) { Set-Content -LiteralPath $Script:SafeStop -Value 'stop'; $Script:SafeJob | Wait-Job -Timeout 10 | Out-Null; $Script:SafeJob | Remove-Job -Force -ErrorAction SilentlyContinue; $Script:SafeJob = $null } }
# BSOD safe step 6: GPU memory other processes hold before DCS starts (PDH per-process dedicated usage). Over 6 GB the
# start waits up to 2 min for it to drop, then goes on and says so (the validity gate judges the flight).
# vram-tools (2026-12-07, VRAM audit G1/G2): vramsnap.exe (tool/f7-vram-tools tools\vram, built by its build.ps1;
# DCSC_RIG_VRAMSNAP, default <artifacts>\bench-bin\vram\vramsnap.exe). Read only: D3DKMT statistics per process.
#   Snap-Census: one full sample of every process before DCS starts -> <run>\vramsnap-start.jsonl (who holds VRAM).
#   Start-VramSnap: during the flight, DCS.exe's budget/usage every 1 s and every process every 10 s ->
#   <run>\live-logs\vramsnap.jsonl; ends with the safety sampler's stop file or this runner. Both try elevated first
#   (silent UAC on this PC, like etwcap.ps1: dwm.exe and the services become readable), else run unelevated;
#   DCSC_RIG_VRAMSNAP_ELEVATE=0 never asks for elevation.
#   Read with: py -3 -I tools\vram\vramsnap.py <file> [--focus DCS.exe]
function VramSnap-Exe { $e = if ($env:DCSC_RIG_VRAMSNAP) { $env:DCSC_RIG_VRAMSNAP } else { Join-Path $PSScriptRoot '..\..\..\bench-bin\vram\vramsnap.exe' }; if (Test-Path -LiteralPath $e) { [IO.Path]::GetFullPath($e) } }
function Start-SnapProc([string[]]$a, [bool]$wait) {
  $exe = VramSnap-Exe; if (-not $exe) { return $null }
  $p = $null
  if ($env:DCSC_RIG_VRAMSNAP_ELEVATE -ne '0') { try { $p = Start-Process -FilePath $exe -ArgumentList $a -Verb RunAs -WindowStyle Hidden -PassThru -ErrorAction Stop } catch { $p = $null } }
  if (-not $p) { $p = Start-Process -FilePath $exe -ArgumentList $a -WindowStyle Hidden -PassThru }
  if ($wait -and $p) { [void]$p.WaitForExit(20000) }
  $p
}
function Snap-Census([string]$RunDir) {
  $f = Join-Path $RunDir 'vramsnap-start.jsonl'
  $p = Start-SnapProc @('--once', '--min-mb', '16', '--out', "`"$f`"") $true
  if (-not $p) { Note "vramsnap: not found ($(if ($env:DCSC_RIG_VRAMSNAP) { $env:DCSC_RIG_VRAMSNAP } else { 'bench-bin\vram\vramsnap.exe' })): no per-process VRAM census"; return }
  try { $j = Get-Content -LiteralPath $f -Raw | ConvertFrom-Json; $a = @($j.adapters | Sort-Object localLimit -Descending)[0]
    $top = @($a.procs | Select-Object -First 6 | ForEach-Object { '{0} {1:N0}' -f $_.name, ($_.local.usage / 1MB) }) -join ', '
    Note ("vramsnap before DCS ({0}): local resident {1:N0} MB, charged to processes {2:N0}, uncharged {3:N0}; top: {4} MB" -f $(if ($j.debugPrivilege) { 'elevated' } else { "not elevated, $($a.denied) processes unreadable" }), ($a.localResident / 1MB), ($a.chargedLocal / 1MB), ($a.uncharged / 1MB), $top)
  } catch { Note "vramsnap before DCS: no readable output ($f)" }
}
function Start-VramSnap([string]$RunDir) {
  $dir = Join-Path $RunDir 'live-logs'; New-Item -ItemType Directory -Path $dir -Force | Out-Null
  $f = Join-Path $dir 'vramsnap.jsonl'
  $p = Start-SnapProc @('--interval-ms', '1000', '--full-every', '10', '--focus', 'DCS.exe', '--duration-s', '2700', '--stop-file', "`"$Script:SafeStop`"", '--parent-pid', "$PID", '--out', "`"$f`"") $false
  if ($p) { $f } else { $null }
}
function Vram-Gate([string]$Run) {
  # final audit J (2026-12-06): PDH per-process 'Dedicated Usage' summed shared/committed allocations (17 GB "held"
  # while nvidia-smi read 3-4 GB used): the gate waited 2 min every flight. Before DCS starts, nvidia-smi's used memory
  # is what other processes and the desktop hold; over 8 GB the start waits up to 2 min, then the arm FAILS (2026-12-08).
  $smi = Join-Path $env:WINDIR 'System32\nvidia-smi.exe'
  $used = { try { [int]((& $smi --query-gpu=memory.used --format=csv,noheader,nounits 2>$null | Select-Object -First 1).Trim()) } catch { -1 } }
  $t0 = Get-Date
  do { $u = & $used; if ($u -ge 0 -and $u -le 8192) { break }; Start-Sleep 10 } while (((Get-Date) - $t0).TotalSeconds -lt 120)
  if ($u -lt 0) { Note "$Run VRAM gate: nvidia-smi not readable: starting" }
  elseif ($u -gt 8192) {
    # verdict audit (2026-12-08): no flight under foreign VRAM pressure (WSL's vmmem held ~21 GB and every arm started
    # anyway): the arm fails here, before DCS starts; run.json's error says "VRAM gate", the read-out says NO DATA (VRAM).
    $top = try { (& $smi --query-compute-apps=process_name,used_memory --format=csv,noheader 2>$null | Select-Object -First 4) -join '; ' } catch { '' }
    $vm = @(Get-Process vmmem, vmmemWSL, vmwp -ErrorAction SilentlyContinue | ForEach-Object ProcessName | Sort-Object -Unique)
    throw "VRAM gate: GPU memory used before DCS still $u MiB after 2 min (limit 8192)$(if ($vm) { "; WSL/VM running: $($vm -join ', ') (wsl --shutdown)" })$(if ($top) { "; compute apps: $top" }): arm not flown"
  }
  else { Note "$Run VRAM gate: GPU memory used before DCS $u MiB" }
}
# The hook's press (FLY or spawn-and-unpause) in dcs.log, as local time; $null without one.
function Get-HookPress([string]$LogText) {
  $m = [regex]::Match($LogText, '(?m)^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3}) \S+\s+DcsQvCull \(Main\): rig autostart: (FLY pressed \(try \d+\)|no briefing after \d+ s, paused: spawn and unpause \(try \d+\))')
  if (-not $m.Success) { return $null }
  [pscustomobject]@{ At = [DateTime]::SpecifyKind([DateTime]::ParseExact($m.Groups[1].Value, 'yyyy-MM-dd HH:mm:ss.fff', [Globalization.CultureInfo]::InvariantCulture), 'Utc').ToLocalTime(); What = $m.Groups[2].Value }
}
# The foreground sample nearest to a moment (within 1.5 s), from foreground.tsv; $null when none is that close.
function Get-FocusAt([string]$Tsv, [datetime]$At) {
  if (-not (Test-Path -LiteralPath $Tsv)) { return $null }
  $best = $null; $bd = 1.5
  foreach ($row in @(Import-Csv -LiteralPath $Tsv -Delimiter "`t")) {
    $d = [Math]::Abs(([datetime]::Parse($row.time, [Globalization.CultureInfo]::InvariantCulture, [Globalization.DateTimeStyles]::RoundtripKind) - $At).TotalSeconds)
    if ($d -le $bd) { $bd = $d; $best = $row }
  }
  if (-not $best) { return $null }
  $best | Add-Member -NotePropertyName offsetSec -NotePropertyValue ([Math]::Round($bd, 2)) -PassThru
}
function Get-DcsWin { $p = Get-Process DCS -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1; if ($p) { $p.MainWindowHandle } else { [IntPtr]::Zero } }
function Get-DcsClient { $h = Get-DcsWin; if ($h -eq [IntPtr]::Zero) { return $null }
  $r = New-Object Rig.W+RECT; [Rig.W]::GetClientRect($h, [ref]$r) | Out-Null; $p = New-Object Rig.W+POINT; [Rig.W]::ClientToScreen($h, [ref]$p) | Out-Null
  [pscustomobject]@{ H = $h; X = $p.X; Y = $p.Y; W = $r.R; Ht = $r.B; Fg = ([Rig.W]::GetForegroundWindow() -eq $h) } }
function Get-ForegroundInfo { $f = [Rig.W]::GetForegroundWindow(); $procId = 0; [Rig.W]::GetWindowThreadProcessId($f, [ref]$procId) | Out-Null; $sb = New-Object Text.StringBuilder 200; [Rig.W]::GetWindowTextW($f, $sb, 200) | Out-Null
  $p = Get-Process -Id $procId -ErrorAction SilentlyContinue; "'$($sb.ToString())' of $(if ($p) { $p.ProcessName } else { "pid $procId" })" }
# Brings a window to the foreground, by stronger means in turn; the DCS briefing ignores every click and key while
# its window is not the foreground one (flown 2026-11-15 18:26: six clicks on the FLY button did nothing).
# Returns the means that worked, or $null. $Script:FocusHow keeps it for the log.
function Focus-Window([IntPtr]$h, [switch]$Soft) {
  if ($Background) { return $null }
  # -Soft (validation-08 round 2, audiofocus): only the non-blocking calls (Alt tap + SetForegroundWindow, attached
  # input, SwitchToThisWindow); never minimise / restore DCS's window nor click its title bar
  if ($h -eq [IntPtr]::Zero) { return $null }
  $is = { [Rig.W]::GetForegroundWindow() -eq $h }
  if (& $is) { return 'already' }
  if ([Rig.W]::IsIconic($h)) { [Rig.W]::ShowWindow($h, 9) | Out-Null }
  [Rig.S]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero); [Rig.S]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)   # Alt tap: lets a background process take the foreground
  [Rig.W]::SetForegroundWindow($h) | Out-Null; Start-Sleep -Milliseconds 300; if (& $is) { return 'alt tap' }
  $fg = [Rig.W]::GetForegroundWindow(); $x = 0; $ft = [Rig.W]::GetWindowThreadProcessId($fg, [ref]$x); $me = [Rig.W]::GetCurrentThreadId()
  if ($ft -and $ft -ne $me) { [Rig.W]::AttachThreadInput($me, $ft, $true) | Out-Null; [Rig.W]::BringWindowToTop($h) | Out-Null; [Rig.W]::SetForegroundWindow($h) | Out-Null; [Rig.W]::AttachThreadInput($me, $ft, $false) | Out-Null; Start-Sleep -Milliseconds 300; if (& $is) { return 'attached input' } }
  [Rig.W]::SwitchToThisWindow($h, $true); Start-Sleep -Milliseconds 400; if (& $is) { return 'switch' }
  if ($Soft) { return $null }
  [Rig.W]::ShowWindow($h, 6) | Out-Null; Start-Sleep -Milliseconds 300; [Rig.W]::ShowWindow($h, 9) | Out-Null; [Rig.W]::SetForegroundWindow($h) | Out-Null; Start-Sleep -Milliseconds 600; if (& $is) { return 'minimise and restore' }
  # a click on the window's own title bar: the window manager activates what the user clicks
  $wr = New-Object Rig.W+RECT; [Rig.W]::GetWindowRect($h, [ref]$wr) | Out-Null
  [Rig.S]::SetCursorPos([int](($wr.L + $wr.R) / 2), $wr.T + 14) | Out-Null; Start-Sleep -Milliseconds 120; [Rig.S]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 80; [Rig.S]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 400
  if (& $is) { return 'title bar click' }
  $null
}
function Focus-Dcs { $how = Focus-Window (Get-DcsWin); $Script:FocusHow = $(if ($how) { $how } else { "FAILED, foreground is $(Get-ForegroundInfo)" }); [bool]$how }
# 2026-12-08 block 1: the screen copy caught the Pimax client and a Windows Security prompt over DCS's window (fg false), so
# the far depth shots showed no HUD. DCS is brought to the front first (non-blocking means only); fg= in the result says if it worked.
# rig audit 2026-12-08 I4: the focus is taken only with -AllowInput / -ClickFly or the arm's "allowFocus" (the user's rule:
# the rig never takes the focus unless asked); then the previous foreground window gets it back after the shot.
# Otherwise the shot is taken as the screen shows it (fg=False in the result): the OpenXR captures are the primary evidence.
# With keepDcsFront (pilot 2026-12-08) the shot only re-asserts that rule (Keep-DcsFront -Now): DCS stays in front, nothing given back.
function Shot-Dcs([string]$Out) { if ($Background) { return 'no picture in a background flight (the screen is the pilot''s)' }; $w = Get-DcsWin; $prev = [IntPtr]::Zero; $how = 'no focus taken'
  if ($w -ne [IntPtr]::Zero -and [Rig.W]::GetForegroundWindow() -ne $w) {
    if ($Script:KeepFront) { Keep-DcsFront -Now; $how = 'keepDcsFront'; Start-Sleep -Milliseconds 400 }
    elseif ($AllowInput -or $ClickFly -or $Script:AllowFocusArm) { $prev = [Rig.W]::GetForegroundWindow(); $f = Focus-Window $w -Soft; $how = "focus $(if ($f) { "taken ($f)" } else { 'NOT taken' })"; Start-Sleep -Milliseconds 400 }
  }
  $c = Get-DcsClient
  if (-not $c -or $c.W -le 0) { $r = 'no DCS window' }
  else {
    $bmp = New-Object Drawing.Bitmap $c.W, $c.Ht; $g = [Drawing.Graphics]::FromImage($bmp); try { $g.CopyFromScreen($c.X, $c.Y, 0, 0, $bmp.Size); $bmp.Save($Out, [Drawing.Imaging.ImageFormat]::Png) } finally { $g.Dispose(); $bmp.Dispose() }
    $r = "$Out $($c.W)x$($c.Ht) at $($c.X),$($c.Y) fg=$($c.Fg) ($how)"
  }
  if ($prev -ne [IntPtr]::Zero -and [Rig.W]::GetForegroundWindow() -ne $prev) { $b = Focus-Window $prev -Soft; $r += "; previous foreground $(if ($b) { 'given back' } else { 'NOT given back' })" }
  $r }
# keepDcsFront (pilot decision 2026-12-08; scenario / arm key or -KeepDcsFront): the pilot leaves the PC alone during the
# flight, so the rig may keep DCS in front. At FLY and after each mission restart (-Now), then at most every 5 s from the
# schedule's waits: another window in front -> DCS brought back with Focus-Window -Soft (Alt tap + SetForegroundWindow,
# attached input, SwitchToThisWindow; never a click, never minimise/restore) and "foreground restored from <process>".
# No other input. The share of foreground.tsv samples with DCS in front after FLY goes to run.json fgShare.
# 2026-12-15 (rounds 1647-1926, 0 % in front): an empty window of ShellExperienceHost ("New notification", left by a toast) holds the
# front and refuses every call above. Held for 5 s: that one process is stopped (Windows starts it again when it needs it) and DCS
# brought forward. Come back more than 3 times in a start: said once, not stopped again. No other process is ever stopped.
$Script:ShellHostRoot = Join-Path $env:windir 'SystemApps\ShellExperienceHost_'   # only the one of Windows, whatever else has its name
function Stop-ShellHost([Diagnostics.Process]$P) {   # $true: stopped
  $path = $(try { [string]$P.Path } catch { '' })
  if ($P.ProcessName -ne 'ShellExperienceHost' -or -not $path.StartsWith($Script:ShellHostRoot, [StringComparison]::OrdinalIgnoreCase)) { return $false }
  try { $P | Stop-Process -Force -Confirm:$false -ErrorAction Stop; [void]$P.WaitForExit(2000); $P.HasExited } catch { Note "$($Script:CurRun) ShellExperienceHost (pid $($P.Id)) could not be stopped: $_"; $false }
}
# DCSC_RIG_STOP_FILE (2026-12-18, helmet VIEW round): a starter's watcher writes the reason into that file; every wait that
# calls Keep-DcsFront (menu, schedule, tail) then throws, so the arm ends through its normal cleanup (DCS closed, state restored).
function Assert-RigNotStopped { $f = $env:DCSC_RIG_STOP_FILE; if ($f -and (Test-Path -LiteralPath $f)) { throw "stopped by the starter: $((Get-Content -LiteralPath $f -Raw).Trim())" } }
function Keep-DcsFront([switch]$Now) {
  Assert-RigNotStopped
  if (-not $Script:KeepFront) { return }
  if (-not $Now -and $Script:FrontCheckAt -and ((Get-Date) - $Script:FrontCheckAt).TotalSeconds -lt 5) { return }
  $Script:FrontCheckAt = Get-Date
  $w = Get-DcsWin; if ($w -eq [IntPtr]::Zero) { return }
  $f = [Rig.W]::GetForegroundWindow(); if ($f -eq $w) { $Script:ShellAt = $null; return }
  $procId = 0; [Rig.W]::GetWindowThreadProcessId($f, [ref]$procId) | Out-Null; $fp = Get-Process -Id $procId -ErrorAction SilentlyContinue
  $sb = New-Object Text.StringBuilder 200; [Rig.W]::GetWindowTextW($f, $sb, 200) | Out-Null
  $who = "$(if ($fp) { $fp.ProcessName } else { "pid $procId" }) '$($sb.ToString())'"
  if (-not $fp -or $fp.ProcessName -ne 'ShellExperienceHost') { $Script:ShellAt = $null }
  elseif (-not $Script:ShellAt) { $Script:ShellAt = Get-Date }
  elseif (((Get-Date) - $Script:ShellAt).TotalSeconds -ge 4.5) {   # looked at every 5 s: 4.5 so the second look counts
    if ($Script:ShellStops -le 3) {   # the first time and three more
      $ok = Stop-ShellHost $fp; $Script:ShellStops++; $Script:ShellAt = $null   # a try that fails counts too
      $who += ", process $procId $(if ($ok) { 'stopped' } else { 'NOT stopped' }) (time $($Script:ShellStops) in this start)"; Start-Sleep -Milliseconds 500
    } elseif (-not $Script:ShellSaid) { $Script:ShellSaid = $true; Note "$($Script:CurRun) ShellExperienceHost still takes the front after $($Script:ShellStops) tries: left alone for the rest of this start" }
  }
  $how = Focus-Window $w -Soft; $Script:FrontRestores++
  Note "$($Script:CurRun) foreground restored from $who ($(if ($how) { "by $how" } else { 'FAILED: DCS still not in front' }))"
}
# The gate before the schedule (2026-12-15, keepDcsFront starts only): DCS in front for 10 s without a break, waited for up to 60 s.
# '' = open, else why not, with the windows that held the front. A start without it costs its readers the windows one by one, minutes later.
function Wait-DcsFront([double]$HoldSec = 10, [double]$MaxSec = 60) {
  $all = [Diagnostics.Stopwatch]::StartNew(); $held = [Diagnostics.Stopwatch]::StartNew(); $by = @{}; $n = 0
  while ($true) {
    if (-not (Get-Process DCS -ErrorAction SilentlyContinue)) { throw 'DCS is gone while waiting for the foreground' }
    $w = Get-DcsWin; $n++
    if ($w -eq [IntPtr]::Zero -or [Rig.W]::GetForegroundWindow() -ne $w) { $who = Get-ForegroundInfo; $by[$who] = 1 + [int]$by[$who]; $held.Restart() }
    if ($held.Elapsed.TotalSeconds -ge $HoldSec) { Note "$($Script:CurRun) front gate open after $([Math]::Round($all.Elapsed.TotalSeconds, 1)) s$(if ($by.Count) { "; before it: $($by.Keys -join ', ')" })"; return '' }
    if ($all.Elapsed.TotalSeconds -ge $MaxSec) { break }
    Keep-DcsFront; Start-Sleep -Milliseconds 250
  }
  $top = @($by.GetEnumerator() | Sort-Object Value -Descending | Select-Object -First 3 | ForEach-Object { "$($_.Key) in $([Math]::Round(100.0 * $_.Value / $n)) % of the looks" }) -join ', '
  "DCS not in front for $HoldSec s without a break within $MaxSec s: $top$(if ($Script:ShellStops) { "; tried to stop ShellExperienceHost $($Script:ShellStops) time(s)" })"
}
function Get-FgShare([string]$Tsv, [datetime]$After) {
  if (-not (Test-Path -LiteralPath $Tsv)) { return $null }
  $rows = @(Import-Csv -LiteralPath $Tsv -Delimiter "`t" | Where-Object { $_.dcsForeground -in 'True', 'False' -and [datetime]::Parse($_.time, [Globalization.CultureInfo]::InvariantCulture, [Globalization.DateTimeStyles]::RoundtripKind) -ge $After })
  if (-not $rows.Count) { return $null }
  [Math]::Round(@($rows | Where-Object { $_.dcsForeground -eq 'True' }).Count / $rows.Count, 4)
}
function Click-Dcs([int]$Cx, [int]$Cy) { $c = Get-DcsClient; if (-not $c) { throw 'DCS has no window' }
  $pt = New-Object Rig.W+POINT; $pt.X = $c.X + $Cx; $pt.Y = $c.Y + $Cy; $top = [Rig.W]::GetAncestor([Rig.W]::WindowFromPoint($pt), 2)
  if ($top -ne $c.H) { Note "click at $Cx,$Cy SKIPPED: another window is on top of DCS there ($(Get-ForegroundInfo))"; return }   # flicker-live: never click into another program
  [Rig.S]::SetCursorPos($c.X + $Cx - 3, $c.Y + $Cy - 3) | Out-Null; Start-Sleep -Milliseconds 150
  [Rig.S]::mouse_event(1, 2, 2, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 150      # a nudge, so DCS sees motion
  [Rig.S]::SetCursorPos($c.X + $Cx, $c.Y + $Cy) | Out-Null; [Rig.S]::mouse_event(1, 1, 0, 0, [UIntPtr]::Zero)
  [Rig.S]::SetCursorPos($c.X + $Cx, $c.Y + $Cy) | Out-Null; Start-Sleep -Milliseconds 300
  [Rig.S]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 120; [Rig.S]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero) }
# 2026-12-14 (FGKEYS-FAIL.md): keys with a numpad twin go out with KEYEVENTF_EXTENDEDKEY; without it, NumLock on + Shift held made Windows
# inject a fake Shift-up around Home, so OFXR never saw Ctrl+Alt+Shift+Home. Other keys are sent as before.
$Script:ExtVk = [byte[]](33..40 + 45, 46, 91, 92, 93, 111, 163, 165)
function Key-Tap([byte]$Vk, [byte[]]$Mods = @()) { $x = [uint32]$(if ($Script:ExtVk -contains $Vk) { 1 } else { 0 }); foreach ($m in $Mods) { [Rig.S]::keybd_event($m, 0, 0, [UIntPtr]::Zero) }; [Rig.S]::keybd_event($Vk, 0, $x, [UIntPtr]::Zero); Start-Sleep -Milliseconds 80; [Rig.S]::keybd_event($Vk, 0, ($x -bor 2), [UIntPtr]::Zero); foreach ($m in $Mods) { [Rig.S]::keybd_event($m, 0, 2, [UIntPtr]::Zero) } }

# Copy of the applied profile folder under <run>\live with the scenario's edits and the capture layer appended LAST.
function New-RigCopy([string]$RunDir, $Sc, [string]$SwapDll, $Rec) {
  if (Get-Process DCS -ErrorAction SilentlyContinue) { throw 'DCS is running: no copy' }
  $a = Applied; if (-not $a.Folder) { throw 'no applied profile' }
  $src = [IO.Path]::GetFullPath($a.Folder).TrimEnd('\'); $dst = Join-Path $RunDir 'live'
  if (Test-Path -LiteralPath $dst) { Remove-Item -LiteralPath $dst -Recurse -Force -Confirm:$false }
  $skip = '^(ofxr-bridge-flight-.*\.log|cursor-capture-.*|hud-.*\.bmp|.*\.log|.*\.dmp|.*\.bmp|.*\.tmp)$'; $n = 0
  foreach ($f in Get-ChildItem -LiteralPath $src -Recurse -File -Force) {
    if ($f.Name -match $skip) { continue }
    $to = Join-Path $dst ($f.FullName.Substring($src.Length).TrimStart('\')); [IO.Directory]::CreateDirectory((Split-Path $to -Parent)) | Out-Null
    Copy-Item -LiteralPath $f.FullName -Destination $to -Force; $n++
  }
  $from = [regex]::Escape($src.Replace('\', '\\'))
  foreach ($j in @(Get-ChildItem -LiteralPath (Join-Path $dst 'layers') -Filter '*.json' -File -ErrorAction SilentlyContinue) + (Get-Item -LiteralPath (Join-Path $dst 'launch.json'))) {
    $t = [IO.File]::ReadAllText($j.FullName)
    Write-Utf8 $j.FullName ([regex]::Replace($t, $from + '(?=\\\\|")', { $dst.Replace('\', '\\') }, 'IgnoreCase'))
  }
  $layerDll = Join-Path $dst "ofxr\$OfxrDll"; $hasOfxr = Test-Path -LiteralPath $layerDll   # single-pass 2026-12-02: frame generation off = no OFXR in the applied profile
  $installedSha = $(if ($hasOfxr) { Sha $layerDll } else { 'none (frame generation off)' })
  if ($SwapDll -and $hasOfxr) {
    if (-not (Test-Path -LiteralPath $SwapDll -PathType Leaf)) { throw "OFXR DLL to fly not found: $SwapDll" }
    Copy-Item -LiteralPath $SwapDll -Destination $layerDll -Force
    if ((Sha $layerDll) -ne (Sha $SwapDll)) { throw 'the OFXR DLL in the copy is not the one given' }
    if ((Sha (Join-Path $src "ofxr\$OfxrDll")) -ne $installedSha) { throw 'the applied profile folder changed during the copy' }
  }
  $flownSha = $(if ($hasOfxr) { Sha $layerDll } else { 'none' })
  if ($QvDll) {
    $qvIn = Join-Path $dst 'quadviews\XR_APILAYER_MBUCCHIA_quad_views_foveated.dll'
    if (-not (Test-Path -LiteralPath $qvIn)) { throw "-QvDll given but the applied profile has no Quad Views layer ($qvIn missing: Quad Views off in the profile)" }   # noqv3
    $qvWas = Sha $qvIn
    if (-not (Test-Path -LiteralPath $QvDll -PathType Leaf)) { throw "Quad Views DLL to fly not found: $QvDll" }
    Copy-Item -LiteralPath $QvDll -Destination $qvIn -Force; if ((Sha $qvIn) -ne (Sha $QvDll)) { throw 'the Quad Views DLL in the copy is not the one given' }
    Note "Quad Views layer DLL: installed (applied profile) sha256 $qvWas; flown (the copy) sha256 $(Sha $qvIn) = $QvDll"
    if ($Rec) { $Rec['qvInstalledSha256'] = $qvWas; $Rec['qvFlownSha256'] = (Sha $qvIn) }
  }
  Note "OFXR layer DLL: installed (applied profile) sha256 $installedSha; flown (the copy) sha256 $flownSha$(if ($SwapDll) { " = $SwapDll" } else { ' (the installed one)' })"
  if ($Rec) { $Rec.ofxrInstalledSha256 = $installedSha; $Rec.ofxrFlownSha256 = $flownSha; $Rec.ofxrFlownFrom = $(if ($SwapDll) { $SwapDll } else { 'installed' }) }
  if ($hasOfxr) { Edit-IniFile (Join-Path $dst 'ofxr\ofxr_bridge.ini') 'ofxr' $Sc.ofxr
  Edit-IniFile (Join-Path $dst 'ofxr\ofxr_bridge.ini') 'diagnostics' $Sc.diagnostics }
  $hasQv = Test-Path -LiteralPath (Join-Path $dst 'quadviews\settings.cfg')   # 2026-12-09: stereo items fly with Quad Views off (no quadviews folder)
  if ($hasQv) { Edit-IniFile (Join-Path $dst 'quadviews\settings.cfg') 'exe:DCS' $Sc.quadviews }
  elseif ($Sc.quadviews -and @($Sc.quadviews.PSObject.Properties).Count) { throw 'the scenario edits Quad Views but the applied profile has no Quad Views (quadviews\settings.cfg missing)' }
  # the capture layer: LAST in the list = closest to the runtime, below the frame-generation layer
  $lp = Join-Path $dst 'launch.json'; $launch = [IO.File]::ReadAllText($lp) | ConvertFrom-Json
  $names = @(([string]$launch.environment.XR_ENABLE_API_LAYERS -split ';') | Where-Object { $_ -and $_ -ne $TapName })
  if ($names.Count -eq 0 -or $names[-1] -ne 'XR_APILAYER_XRFrameBridge_diagnostic') { Note "NOTE: the last layer of the applied chain is '$($names[-1])', not the frame-generation layer: the capture layer then sees what THAT layer submits" }
  $launch.environment.XR_ENABLE_API_LAYERS = (($names + $TapName) -join ';')
  $launch.environment.XR_API_LAYER_PATH = (@(([string]$launch.environment.XR_API_LAYER_PATH -split ';') | Where-Object { $_ -and $_ -ne $TapDir }) + $TapDir) -join ';'
  $tap = Join-Path $RunDir 'tap'; New-Item -ItemType Directory -Force $tap | Out-Null
  $launch.environment | Add-Member -NotePropertyName RIGTAP_DIR -NotePropertyValue $tap -Force
  $launch.environment | Add-Member -NotePropertyName RIGTAP_MAX_MB -NotePropertyValue ([string]$(if ($Sc.maxDiskMb) { $Sc.maxDiskMb } else { 6144 })) -Force
  if ($Sc.tapEnv) { foreach ($p in $Sc.tapEnv.PSObject.Properties) { $launch.environment | Add-Member -NotePropertyName $p.Name -NotePropertyValue ([string]$p.Value) -Force }; Note "capture layer environment: $(($Sc.tapEnv.PSObject.Properties | ForEach-Object { "$($_.Name)=$($_.Value)" }) -join ' ')" }
  # vxr-pivot (2026-12-03): "envRemove": [names] (scenario or arm) takes variables out of the COPY's launch environment,
  # e.g. DISABLE_XR_APILAYER_DIENERTECH_VECTORXR to fly what keepVectorXrHeadRotation does with an app that predates it.
  # A name the applied launch.json does not hold stops the flight (the emulation would prove nothing).
  foreach ($name in @($Sc.envRemove | Where-Object { $_ })) {
    if ($null -eq $launch.environment.PSObject.Properties[[string]$name]) { throw "envRemove: $name is not in the applied launch.json" }
    $launch.environment.PSObject.Properties.Remove([string]$name); Note "launch environment of the copy: $name removed (envRemove)"
  }
  # vxr-pivot (2026-12-03): "layerInsert": [{ manifest, before }] (scenario or arm) loads a layer registered in Windows
  # (an implicit one, its disable variable still set in the copy) EXPLICITLY at a chosen place of the copy's chain, as the
  # planner does with Ultraleap: an explicit copy of its manifest (disable/enable_environment dropped, library_path made
  # absolute) in <run>\extlayers, that folder appended to XR_API_LAYER_PATH, the name inserted before 'before'.
  foreach ($ins in @($Sc.layerInsert | Where-Object { $_ })) {
    $mf = [string]$ins.manifest; if (-not (Test-Path -LiteralPath $mf -PathType Leaf)) { throw "layerInsert: manifest not found: $mf" }
    $mj = [IO.File]::ReadAllText($mf) | ConvertFrom-Json; $lname = [string]$mj.api_layer.name
    $lib = [IO.Path]::GetFullPath([string]$mj.api_layer.library_path, (Split-Path $mf -Parent)); if (-not (Test-Path -LiteralPath $lib -PathType Leaf)) { throw "layerInsert: $lname library missing: $lib" }
    $mj.api_layer.library_path = $lib
    foreach ($k in 'disable_environment', 'enable_environment') { if ($null -ne $mj.api_layer.PSObject.Properties[$k]) { $mj.api_layer.PSObject.Properties.Remove($k) } }
    $xd = Join-Path $RunDir 'extlayers'; New-Item -ItemType Directory -Force $xd | Out-Null; Write-Utf8 (Join-Path $xd ([IO.Path]::GetFileName($mf))) ($mj | ConvertTo-Json -Depth 8)
    $chain = @(([string]$launch.environment.XR_ENABLE_API_LAYERS -split ';') | Where-Object { $_ -and $_ -ne $lname })
    $at = [Array]::IndexOf($chain, [string]$ins.before); if ($at -lt 0) { throw "layerInsert: '$($ins.before)' is not in the copy's chain ($($chain -join ';'))" }
    $chain = @($(if ($at -gt 0) { $chain[0..($at - 1)] })) + $lname + @($chain[$at..($chain.Count - 1)])
    $launch.environment.XR_ENABLE_API_LAYERS = $chain -join ';'
    $launch.environment.XR_API_LAYER_PATH = (@(([string]$launch.environment.XR_API_LAYER_PATH -split ';') | Where-Object { $_ -and $_ -ne $xd }) + $xd) -join ';'
    Note "layerInsert: $lname loaded explicitly before $($ins.before) ($lib); chain: $($launch.environment.XR_ENABLE_API_LAYERS)"
  }
  # simulated eye gaze (capture layer, TEST-ONLY): "simGaze": true or a program (tools\rig\capture-layer\simgaze.h syntax).
  # Pimax PVR's eye API is not OpenXR: Depth boost's PVR gaze is switched off in the flown copy so that it reads the same gaze.
  if ($Sc.simGaze) {
    $launch.environment | Add-Member -NotePropertyName RIGTAP_SIMGAZE -NotePropertyValue '1' -Force
    if ($Sc.simGaze -is [string]) { $launch.environment | Add-Member -NotePropertyName RIGTAP_SIMGAZE_PROGRAM -NotePropertyValue $Sc.simGaze -Force }
    $psIni = Join-Path $dst 'pupilshift\PupilShift.ini'
    if (Test-Path -LiteralPath $psIni) { Edit-IniFile $psIni 'DepthBoost' ([pscustomobject]@{ PimaxPvrGaze = '0' }) }
    Note "SIMULATED EYE GAZE in this flight (capture layer): $(if ($Sc.simGaze -is [string]) { $Sc.simGaze } else { 'mode=fixed;x=0;y=0' })$(if (Test-Path -LiteralPath $psIni) { '; PupilShift.ini PimaxPvrGaze=0 in the copy' })"
  }
  # simulated head (capture layer, TEST-ONLY): "simHead": true or a program (simgaze.h syntax: x = yaw right, y = pitch up),
  # "simHeadBase": "frozen" (default; also in a dark room), "live", or "origin" (validation-08 round 3: each base space's origin, the runtime's head ignored; needs the capture-layer copy of artifacts\validation-08\capture-layer). Everything above the capture layer then sees a tracked
  # head whatever the headset's own tracking says; the compositor gets the frames moved back onto the real head.
  if ($Sc.simHead) {
    $launch.environment | Add-Member -NotePropertyName RIGTAP_SIMHEAD -NotePropertyValue '1' -Force
    if ($Sc.simHead -is [string]) { $launch.environment | Add-Member -NotePropertyName RIGTAP_SIMHEAD_PROGRAM -NotePropertyValue $Sc.simHead -Force }
    if ($Sc.simHeadBase) { $launch.environment | Add-Member -NotePropertyName RIGTAP_SIMHEAD_BASE -NotePropertyValue ([string]$Sc.simHeadBase) -Force }
    Note "SIMULATED HEAD in this flight (capture layer): $(if ($Sc.simHead -is [string]) { $Sc.simHead } else { 'mode=fixed;x=0;y=0' }), base $(if ($Sc.simHeadBase) { $Sc.simHeadBase } else { 'frozen' })"
  }
  Write-Utf8 $lp ($launch | ConvertTo-Json -Depth 8)
  # checks: nothing points into the source; every layer library exists; the settings file is the copy's
  foreach ($p in $launch.environment.PSObject.Properties) { foreach ($part in ([string]$p.Value -split ';')) { if ($part -and $part.StartsWith($src + '\', [StringComparison]::OrdinalIgnoreCase)) { throw "launch.json $($p.Name) still points into the source: $part" } } }
  foreach ($m in Get-ChildItem -LiteralPath (Join-Path $dst 'layers') -Filter '*.json' -File -ErrorAction SilentlyContinue) {
    $lib = [string]([IO.File]::ReadAllText($m.FullName) | ConvertFrom-Json).api_layer.library_path
    # 2026-12-03: a third-party layer the app loads explicitly from its install folder (VectorXR, Ultraleap) is allowed
    # outside the copy, as long as it is not inside the applied (source) folder
    $extOk = (-not $lib.StartsWith($src + '\', [StringComparison]::OrdinalIgnoreCase)) -and ($lib -match '\\Program Files( \(x86\))?\\')
    if (-not $lib.StartsWith($dst + '\', [StringComparison]::OrdinalIgnoreCase) -and -not $extOk) { throw "$($m.Name): library outside the copy: $lib" }
    if ($extOk -and -not $lib.StartsWith($dst + '\', [StringComparison]::OrdinalIgnoreCase)) { Note "external layer kept at its install path: $($m.Name) -> $lib" }
    if (-not (Test-Path -LiteralPath $lib)) { throw "$($m.Name): library missing: $lib" }
  }
  if ($hasQv -and -not ([string]$launch.environment.DCSVR_QUAD_SETTINGS).StartsWith($dst + '\', [StringComparison]::OrdinalIgnoreCase)) { throw "DCSVR_QUAD_SETTINGS is not in the copy: $($launch.environment.DCSVR_QUAD_SETTINGS)" }
  $ini = $(if (-not $hasOfxr) { 'none (frame generation off)' } else { ([IO.File]::ReadAllText((Join-Path $dst 'ofxr\ofxr_bridge.ini')) -split "`r?`n" | Where-Object { $_ -match '^(foveated_\w+|deep_pipeline|pipelined_deep_hold|adaptive_frame_gen|adaptive_cadence|triple_frame_gen|smooth_cursor|hud_symbology|hud_capture|logging_enabled|frame_records)=' }) -join ' ' })
  $qv = if (-not $hasQv) { 'off (no quadviews folder)' } else { ([IO.File]::ReadAllText((Join-Path $dst 'quadviews\settings.cfg')) -split "`r?`n" | Where-Object { $_ -match '^(dcsvr_two_layers|debug_\w+|force_no_eye_tracking)=' }) -join ' ' }
  Note "copy of $($a.Id) ($n files) -> $dst; layers: $($launch.environment.XR_ENABLE_API_LAYERS); ofxr: $ini; quad views: $qv"
  $dst
}
# menuStart (2026-12-16): with --mission and a warm file cache DCS makes the trees before it has drawn anything (round 20261216-1031), and
# NVAPI starts inside the load. A pilot's start draws the menu first. The menu's Lua is reached with a small plugin folder in Saved Games that
# exists only while this DCS runs (menu_start\, its head has the rest). Here: wait until the menu stands free, then have it load the mission.
function Start-FromMenu([string]$RunDir, $Rec, $Proc, [string]$Flag) {
  try {
    # the safe pin: the ini and the payload this DCS reads (the deployed ini names a developer payload, else the package's own)
    $dep = Read-Shared (Join-Path $SavedGamesDcs 'Scripts\DcsQvCull\DcsQvCull.ini')
    $pay = [regex]::Match($dep, '(?m)^PayloadPath=(.*)$').Groups[1].Value.Trim(); if (-not $pay) { $pay = Join-Path (Split-Path $Cli -Parent) 'components\dcsqvcull\DcsQvCullPayload.dll' }
    $pin = Test-MenuPin $(if ($Script:EngineDevIni) { Read-Shared $Script:EngineDevIni } else { $dep }) $pay
    $free = { Wait-Menu $Flag { $Proc.HasExited } { Keep-DcsFront } { Read-Shared $DcsLog } { param($m) Note "$($Rec.run) $m" } }
    $s = & $free
    $Rec.menuUp = (Get-Date).ToString('o'); $Rec.menuState = Format-MenuState $s
    if ($Script:D3D12End) { throw $Script:D3D12End }      # only now: in the menu DCS can be asked to exit, nothing is loaded yet
    # 2026-12-23: without a sign-in DCS keeps its sign-in window open over the whole flight (round 20261223-1827: every picture covered, with the account name in it). Nothing is ever pressed there.
    if ($s.login -ne 'ok' -and @($Sc.schedule | Where-Object { $_.do -eq 'capture' }).Count) { throw "pictures refused: the sign-in window can be over the scene (sign-in $($s.login)): fly this arm without menuStart, or without its captures" }
    if ($pin) {
      $Rec.menuPin = Wait-MenuPin $Flag { if (Test-ModuleLog ([datetime]$Rec.started)) { Read-Shared $QvLog } else { '' } } { $Proc.HasExited } { Keep-DcsFront }
      $s = & $free; $Rec.menuState = Format-MenuState $s      # still free after that wait: 'ready' returns at once
    } else { $Rec.menuPin = 'not waited for: the safe pin is off or not in this payload' }
    Note "$($Rec.run) menu start: $($Rec.menuPin)"
    # menuHoldSec (scenario key, 2026-12-17; none: as before): so long in the free menu before the load, for frame generation to settle there (fly-r12-panels.ps1)
    $hold = [int]$Sc.menuHoldSec
    if ($hold -gt 0) {
      $until = (Get-Date).AddSeconds($hold)
      while ((Get-Date) -lt $until) { if ($Proc.HasExited) { throw 'DCS exited in the main menu' }; if ($Script:D3D12End) { throw $Script:D3D12End }; Keep-DcsFront; Start-Sleep 1 }
      $s = & $free; $Rec.menuState = Format-MenuState $s; $Rec.menuHoldSec = $hold; Note "$($Rec.run) menu start: $hold s in the menu"
    }
    Keep-DcsFront -Now
    $Rec.menuLoadSent = (Get-Date).ToString('o'); Send-MenuLoad $Flag { $Proc.HasExited }
    Note "$($Rec.run) menu start: the main menu was up, the mission is asked for from there"
  } catch {
    try { if (-not $Script:D3D12End -and -not $Proc.HasExited) { Note "$($Rec.run) the menu as it stood: $(Shot-Dcs (Join-Path $RunDir 'menu-failed.png'))" } } catch { }
    throw
  }
}
# Asks DCS to end. The caller waits as ever (90 s, then a kill as the last resort) and the exit is judged by the same rule. With --mission a window
# close ends DCS. A DCS that was started with its menu asks "are you sure" instead, unseen in the mission, and flies on (runs\20261216-1225): there the
# menu plugin makes the call of the game menu's "exit to desktop". Only when it does not answer, the window close.
function Request-DcsClose($Proc) {
  if ($Background) { Wait-MuteBack $Script:Mute; Note "DCS's sound: $($Script:Mute.said)" }   # first: after DCS's end Windows keeps the mute whatever one says
  $f = $Script:MenuFlag
  if ($f -and (Test-Path -LiteralPath $f)) {
    if (Send-MenuQuit $f { $Proc.HasExited }) { Note "menu start: DCS was asked to exit through its own menu call ($((Read-MenuState "$f.state").why))"; return }
    Note "WARNING: menu start: the menu plugin did not take the exit ($(Format-MenuState (Read-MenuState "$f.state"))): window close instead"
  }
  $Proc.CloseMainWindow() | Out-Null
}
# listModules (the smoke): which DLLs of other programs are in DCS now, into run.json and steps.log. Looks from outside, outside every measured stretch; nothing it meets stops a flight.
function Add-DcsModules($Rec, [string]$When) {
  if (-not $Sc.listModules -or -not (Get-Command Get-DcsModules -ErrorAction SilentlyContinue)) { return }
  try { $m = Get-DcsModules (Get-Process DCS -ErrorAction Stop | Select-Object -First 1) @((Split-Path (Split-Path $Cli)), $TapDir, $SavedGamesDcs, (Join-Path $env:LOCALAPPDATA 'DcsControl'), $Runs) } catch { $m = [pscustomobject]@{ error = [string]$_.Exception.Message } }
  $m | Add-Member -NotePropertyName when -NotePropertyValue $When -Force; $Rec['modules'] = @($Rec['modules'] | Where-Object { $_ }) + @($m)
  Note "$($Rec['run']) modules in DCS, ${When}: $(if ($m.error) { "not read ($($m.error))" } else { "$($m.count); GPU Tweak III: $(if ($m.gpuTweak.Count) { $m.gpuTweak -join ', ' } else { 'none' }); of other programs: $(if ($m.others.Count) { $m.others -join ', ' } else { 'none' })" })"
}
# After DCS has closed, whatever happened: our two files out of Saved Games, options.lua without our entry.
function Clear-MenuStart([string]$RunDir) {
  if (Get-Process DCS -ErrorAction SilentlyContinue) { Note 'menu start: DCS still runs, the menu plugin stays for now'; return }
  $w = Remove-MenuPlugin $SavedGamesDcs
  if ($w) { Note "WARNING: menu start: $w"; $Script:Failed.Add("menu plugin: $w") } else { Note "menu start: the menu plugin is out of $SavedGamesDcs" }
  if ($RunDir) { foreach ($m in @(Repair-MenuOptions (Join-Path $SavedGamesDcs 'Config\options.lua') (Join-Path $RunDir 'options-before.lua'))) { Note "menu start: $m" } }
}
# dcsAffinity (arm key, 2026-12-21; none: as before): DCS.exe alone is held to these logical processors, e.g. 0xFFF, from just after its process exists. DCS.exe is started
# here, not by Steam, so nothing else is touched; what DCS starts inherits it; it ends with DCS. Kept in run.json: what stood at the set, with the mission loaded and at the close.
function Set-DcsAffinity($Proc, [string]$Mask, $Rec) {
  if (-not $Mask) { return }
  $want = [Convert]::ToInt64($Mask, 16); $Proc.ProcessorAffinity = [IntPtr]$want; $Proc.Refresh(); $got = [long]$Proc.ProcessorAffinity
  $Rec['dcsAffinity'] = [ordered]@{ asked = $Mask; set = ('0x{0:X}' -f $got); atMission = $null; atClose = $null }
  if ($got -ne $want) { throw "dcsAffinity: asked $Mask, DCS has 0x$($got.ToString('X'))" }
  Note "$($Rec.run) DCS pid $($Proc.Id) held to processors $Mask"
}
function Read-DcsAffinity($Proc, [string]$When, $Rec) {
  if (-not $Rec['dcsAffinity']) { return }
  try { $Proc.Refresh(); $Rec['dcsAffinity'][$When] = '0x{0:X}' -f [long]$Proc.ProcessorAffinity } catch { $Rec['dcsAffinity'][$When] = "not read: $($_.Exception.Message)" }
  Note "$($Rec.run) DCS affinity ${When}: $($Rec['dcsAffinity'][$When])"
}
function Start-RigFlight([string]$RunDir, [string]$LaunchJson, [string]$Mission, $Rec) {
  if (Get-Process DCS -ErrorAction SilentlyContinue) { throw 'DCS already running' }
  if (Get-Process probe_run -ErrorAction SilentlyContinue) { throw 'probe_run is running (other session)' }
  Wait-Idle "$($Rec.run) DCS start"
  $launch = [IO.File]::ReadAllText($LaunchJson) | ConvertFrom-Json
  foreach ($part in ([string]$launch.environment.XR_API_LAYER_PATH -split ';')) { if ($part -and -not (Test-Path -LiteralPath $part -PathType Container)) { throw "XR_API_LAYER_PATH folder missing: $part" } }
  Note (Pimax-Ready)
  $oldHead = Dcs-LogHead
  $psi = New-Object Diagnostics.ProcessStartInfo
  $psi.FileName = $launch.executable; $psi.Arguments = $(if ($Rec.menuStart) { '' } else { "--mission `"$Mission`"" }); $psi.WorkingDirectory = Split-Path $launch.executable; $psi.UseShellExecute = $false
  foreach ($p in $launch.environment.PSObject.Properties) { $psi.EnvironmentVariables[$p.Name] = [string]$p.Value }
  $hz = Get-HeadsetHz (Get-PackageCommit $Cli) $Repo ([string]$launch.environment.DCSVR_HEADSET_HZ); $Rec.headsetHz = [ordered]@{ value = $hz.value; why = $hz.why }   # 2026-12-16
  if ($hz.set) { $psi.EnvironmentVariables['DCSVR_HEADSET_HZ'] = $hz.set }
  Note "$($Rec.run) DCSVR_HEADSET_HZ $(if ($hz.value) { $hz.value } else { 'not set' }): $($hz.why)"
  $Rec.autostartFlag = $null
  if (-not $ClickFly) { $flag = Join-Path $RunDir 'autostart.flag'; Set-Content -LiteralPath $flag -Value "rig run $($Rec.run)"; $psi.EnvironmentVariables['DCSC_RIG_AUTOSTART'] = $flag; $Rec.autostartFlag = $flag }   # rig autostart (dev/0.7-rigstart)
  Vram-Gate $Rec.run
  Snap-Census $RunDir
  if ($Rec.menuStart) {
    $menuFlag = Join-Path $RunDir 'menu.flag'; $psi.EnvironmentVariables['DCSC_RIG_MENU'] = $menuFlag
    Copy-Item -LiteralPath (Join-Path $SavedGamesDcs 'Config\options.lua') -Destination (Join-Path $RunDir 'options-before.lua') -Force
    $Script:MenuFlag = $menuFlag
    Note "$($Rec.run) menu start: no --mission; the menu plugin is in $(Install-MenuPlugin $MenuSrc $SavedGamesDcs $menuFlag $Mission) until DCS has closed"
  } else { $psi.EnvironmentVariables.Remove('DCSC_RIG_MENU') }
  if ($Background) {
    if (Test-Path -LiteralPath $BusyFlag) { throw 'background: stopped by the pilot before the start' }
    $no = @(Test-Room $Rec.background.need (Get-RoomNow)); if ($no.Count) { throw "background: no room for DCS: $($no -join '; ')" }
  }
  $Rec.started = (Get-Date).ToString('o')
  $proc = [Diagnostics.Process]::Start($psi); $Rec.pid = $proc.Id; Set-DcsAffinity $proc ([string]$Rec['dcsAffinityAsked']) $Rec; Start-StallWatch $RunDir $proc.Id
  $bg = $null
  if ($Background) {
    $Script:Mute = [hashtable]::Synchronized(@{ back = $false; done = $false; said = 'no word from the helper yet'; found = 0; bad = 0 }); $Rec.background.mute = $Script:Mute
    $Script:MuteJob = Start-ThreadJob -ScriptBlock $MuteSampler -ArgumentList (Join-Path $PSScriptRoot 'background.ps1'), $Script:Mute, $proc.Id, (Join-Path (Split-Path $BusyFlag) 'background-mute-owed.txt')
    $bg = @{ lib = (Join-Path $PSScriptRoot 'background.ps1'); stop = $BusyFlag; mute = $Script:Mute }
  }
  $Script:SafeStop = Join-Path $RunDir 'safety.stop'; Remove-Item -LiteralPath $Script:SafeStop -ErrorAction SilentlyContinue
  $snapFile = Start-VramSnap $RunDir
  Start-LoadSampler $RunDir $Rec
  $Script:SafeJob = Start-ThreadJob -ScriptBlock $SafetySampler -ArgumentList $RunDir, $DcsLog, $QvLog, $Script:SafeStop, (Join-Path $PSScriptRoot 'vramguard.ps1'), $snapFile, $bg
  if ($Rec.autostartFlag -and -not $Background) {   # the passive foreground record ($FgSampler); in the background it would look at the rig's own desktop: the one in front of the pilot is in background-front.tsv
    $Script:FgStop = Join-Path $RunDir 'foreground.stop'; Remove-Item -LiteralPath $Script:FgStop -ErrorAction SilentlyContinue
    $Script:FgJob = Start-ThreadJob -ScriptBlock $FgSampler -ArgumentList (Join-Path $RunDir 'foreground.tsv'), $Script:FgStop
  }
  Note "$($Rec.run) DCS started pid $($proc.Id), environment from $LaunchJson"
  $layers = -2; $t0 = Get-Date
  while (((Get-Date) - $t0).TotalSeconds -lt 150) {
    if ($proc.HasExited) { $layers = -1; break }
    if ((Dcs-LogHead) -ne $oldHead) { $m = [regex]::Match((Read-Shared $DcsLog), 'OpenXR: Available Layers: \((\d+)\)'); if ($m.Success) { $layers = [int]$m.Groups[1].Value; break } }
    Start-Sleep 2
  }
  $Rec.layers = $layers
  if ($layers -le 0) { throw "VR start failed (layers $layers)" }
  Note "$($Rec.run) OpenXR: $layers API layer(s) available"
  $dc = Get-D3D12Verdict (Wait-D3D12Core (Join-Path (Split-Path $launch.executable) 'CheekyFoveatedDLSS\CheekyFoveatedDLSS-Standalone.log') ([datetime]$Rec.started) { $proc.HasExited }) { Get-D3D12Fix (Get-PackageCommit $Cli) $Repo }
  $Rec.d3d12core = $dc.record; $Script:D3D12End = $dc.end
  Note "$($Rec.run) $(if ($dc.record.outside) { 'WARNING: ' })D3D12Core.dll base: $(if ($dc.record.base) { "$($dc.record.base)$(if ($dc.record.outside) { ", OUTSIDE 7FF...; package $($dc.record.commit): fix $($dc.record.fix) ($($dc.record.why)); $($dc.record.action)" })" } else { $dc.record.note })"
  $f = (Applied).Folder; $ap = Get-Content -LiteralPath (Join-Path $f 'profile.json') -Raw | ConvertFrom-Json
  if ($ap.usesBoostHelper -or $ap.cpuBoost) {      # what the app's own launch does for this profile (a2.ps1 / a6.ps1)
    $bp = New-Object Diagnostics.ProcessStartInfo $Cli; $bp.WorkingDirectory = Split-Path $Cli; $bp.UseShellExecute = $false; $bp.CreateNoWindow = $true
    foreach ($x in @('boost', '--state', $State, '--profile', (Join-Path $f 'profile.json'), '--dcs-pid', "$($proc.Id)", '--dcs-exe', $launch.executable, '--dcs-log', $DcsLog)) { $bp.ArgumentList.Add($x) }
    # boostAsProfile (scenario key, 2026-12-23; none: as before, never elevated): elevated when the profile has Administrator rights on, as the app does (ControlService.cs)
    $adm = [bool]($Sc.boostAsProfile -and $ap.cpuBoost -and $ap.boostElevated); $b = $null
    if ($adm) {
      $bp.CreateNoWindow = $false; $bp.UseShellExecute = $true; $bp.Verb = 'runas'; $bp.WindowStyle = 'Hidden'
      try { $b = [Diagnostics.Process]::Start($bp) } catch { Note "$($Rec.run) WARNING: the boost helper did not get administrator rights ($($_.Exception.Message)): started without"; $adm = $false; $bp.Verb = ''; $bp.UseShellExecute = $false; $bp.CreateNoWindow = $true }
    }
    if (-not $b) { $b = [Diagnostics.Process]::Start($bp) }
    Note "$($Rec.run) boost helper pid $($b.Id) for DCS pid $($proc.Id)$(if ($Sc.boostAsProfile) { ", administrator $adm" })"
  }
  if ($Rec.menuStart) { Start-FromMenu $RunDir $Rec $proc $menuFlag }
  $t0 = Get-Date; $passed = $false      # from here: a menu start has just sent its mission, so the wait in the menu is not part of the 400 s
  while (((Get-Date) - $t0).TotalSeconds -lt 400) {
    if ($proc.HasExited) { throw 'DCS exited during the mission load' }
    $dl = Read-Shared $DcsLog
    if ($dl -match 'loadMission Done: Control passed to the player') { $passed = $true; break }
    if ($Rec.menuStart) { $mw = Get-MenuLoadFailure $menuFlag $dl; if ($mw) { throw $mw }; Keep-DcsFront }
    Start-Sleep 3
  }
  if (-not $passed) { throw 'mission did not load within 400 s' }
  Read-DcsAffinity $proc 'atMission' $Rec
  $Rec.briefing = (Get-Date).ToString('o'); Note "$($Rec.run) mission loaded (briefing)"
  if ($Script:D3D12End) { throw $Script:D3D12End }        # a start with --mission: a window close in the middle of the load is not a clean exit
  $tapLog = Read-Shared (Join-Path $RunDir 'tap\rigtap.log')
  if ($tapLog -notmatch $(if (Test-Path -LiteralPath (Join-Path (Split-Path $LaunchJson) 'ofxr')) { 'graphics binding D3D12' } else { 'graphics binding D3D1[12]' })) { throw "the capture layer did not see a D3D12 session (rigtap.log: $(($tapLog -split "`n" | Select-Object -Last 2) -join ' | ')): no flight" }
  Note "$($Rec.run) capture layer loaded: $((($tapLog -split "`n") | Select-String 'graphics binding' | Select-Object -Last 1).Line)"
  Add-DcsModules $Rec 'mission loaded'
}
function Get-FlyLine([datetime]$After = [datetime]::MinValue, [string]$LogPath = $DcsLog) {
  # rig-next (final audit H 1.4b, 2026-12-07): -After = the first FLY strictly after that local time (a mission restart's
  # new FLY); without it the first FLY of the log, as before. -LogPath for the offline test on a saved dcs.log.
  $log = Read-Shared $LogPath
  $utc = { param([string]$s) [DateTime]::SpecifyKind([DateTime]::ParseExact($s, 'yyyy-MM-dd HH:mm:ss.fff', [Globalization.CultureInfo]::InvariantCulture), 'Utc').ToLocalTime() }
  foreach ($m in [regex]::Matches($log, '(?m)^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3}) \S+\s+WWT \(Main\): (?!Wwt export|Export )(\S+)')) {
    $at = & $utc $m.Groups[1].Value
    if ($at -gt $After) { return [pscustomobject]@{ At = $at; Aircraft = $m.Groups[2].Value; By = 'aircraft line' } }
  }
  # The aircraft line comes from a third-party export script (WWT): with Scripts\Export.lua broken or without that tool
  # it never appears (2026-11-22 12:18: Export.lua line 7 corrupted by another tool, the mission ran without it). The
  # engine hook's own proof: the model time measured running after its FLY; the start = that line's time minus the run.
  foreach ($h in [regex]::Matches($log, '(?m)^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3}) \S+\s+DcsQvCull \(Main\): rig autostart: flying \(model time ([\d.]+) s, \+([\d.]+) s in')) {
    $at = (& $utc $h.Groups[1].Value).AddSeconds(-[double]$h.Groups[3].Value)
    if ($at -gt $After) { return [pscustomobject]@{ At = $at; Aircraft = "(model time $($h.Groups[2].Value) s)"; By = 'model time (rig autostart)' } }
  }
  # 2026-12-09 (review 1, item 21): without WWT and without the module, DCS's own first model-time line marks the start.
  # Only the FIRST ANTIFREEZE after a "loadMission Done" counts (review 2, item 11: DCS logs it again on every pause / unpause).
  $loads = @([regex]::Matches($log, '(?m)^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3}) \S+\s+Dispatcher \(Main\): loadMission Done') | ForEach-Object { & $utc $_.Groups[1].Value })
  $afs = @([regex]::Matches($log, '(?m)^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3}) \S+\s+WORLD \(Main\): ModelTimeQuantizer: ANTIFREEZE ENABLED') | ForEach-Object { & $utc $_.Groups[1].Value })
  foreach ($ld in $loads) {
    $at = $afs | Where-Object { $_ -gt $ld } | Select-Object -First 1
    if ($at -and $at -gt $After) { return [pscustomobject]@{ At = $at; Aircraft = '(model time started)'; By = 'ANTIFREEZE line' } }
  }
  $null
}
# validation-08 round 4: the headset awake and the session FOCUSED (round 3: display asleep, session VISIBLE, DCS at
# 6.4 fps for a whole arm). Display = the newest Pimax log's latest "m_screen_state"; focus = the engine module's last
# "xr: session FOCUSED" / "left FOCUSED" line since the DCS start (none = FOCUSED from the start); fps = its perf lines
# after $Since. -> @{ ok; screen; focused; fps; why }
# rig audit 2026-12-08 M5: the module log's "HH:mm:ss.fff" stamps as full local times, in file order: the first one is put
# on the day that brings it within 12 h of -Anchor (the DCS start); after that a step back of more than one hour is midnight.
function ConvertTo-LogTimes([string[]]$Stamps, [datetime]$Anchor) {
  $ci = [Globalization.CultureInfo]::InvariantCulture; $day = $Anchor.Date; $prev = $null
  foreach ($s in $Stamps) {
    $tod = [datetime]::ParseExact($s, 'HH:mm:ss.fff', $ci).TimeOfDay; $t = $day + $tod
    if ($null -eq $prev) {
      if ($t -lt $Anchor.AddHours(-12)) { $day = $day.AddDays(1) } elseif ($t -gt $Anchor.AddHours(12)) { $day = $day.AddDays(-1) }
      $t = $day + $tod
    } elseif ($t -lt $prev.AddHours(-1)) { $day = $day.AddDays(1); $t = $day + $tod }
    $prev = $t; $t
  }
}
# rig audit 2026-12-08 I3: a frozen DCS. Frozen = the module's newest perf line older than 3 x [Log] PerfIntervalSec
# ($Script:PerfSec, set per arm), or DCS.exe not responding (Process.Responding false) for 10 s in a row. -> reason or $null.
# The perf age is read at most every 2 s (the log's last 1 MB); no perf line yet = not judged here (the awake check owns it).
function Test-DcsFrozen {
  $p = Get-Process DCS -ErrorAction SilentlyContinue | Select-Object -First 1
  if ($p) { try { $null = $p.Handle } catch {} }   # 2026-12-09: open the handle before the exit, else ExitCode is empty
  if (-not $p) { return $null }
  if ($p.Responding) { $Script:NotRespSince = $null }
  elseif (-not $Script:NotRespSince) { $Script:NotRespSince = Get-Date }
  elseif (((Get-Date) - $Script:NotRespSince).TotalSeconds -ge 10) { return "DCS not responding for $([int]((Get-Date) - $Script:NotRespSince).TotalSeconds) s" }
  if ($Script:FrozenCheckAt -and ((Get-Date) - $Script:FrozenCheckAt).TotalSeconds -lt 2) { return $null }
  $Script:FrozenCheckAt = Get-Date
  if ($Script:DcsStartAt -and -not (Test-ModuleLog $Script:DcsStartAt)) {
    # noqv3b: no module in this flight: its log holds an OLDER flight's perf lines (a false "frozen"). The capture layer's
    # per-second simulated-head line is the heartbeat instead (when the scenario has simHead).
    $tf = @(Get-TapFps $Script:TapLog $Script:DcsStartAt $Script:DcsStartAt)
    if (-not $tf.Count) { return $null }
    $age = ((Get-Date) - $tf[-1].t).TotalSeconds
    if ($age -gt 15) { return "no module; newest capture-layer views-located line $([int]$age) s old (> 15 s)" }
    return $null
  }
  $tail = ''
  try { $fs = [IO.File]::Open($QvLog, 'Open', 'Read', 'ReadWrite,Delete'); try { $n = [Math]::Min($fs.Length, 1MB); $fs.Seek(-$n, 'End') | Out-Null; $buf = New-Object byte[] $n; [void]$fs.Read($buf, 0, $n); $tail = [Text.Encoding]::UTF8.GetString($buf) } finally { $fs.Dispose() } } catch { return $null }
  $mm = [regex]::Matches($tail, '(?m)^(\d\d:\d\d:\d\d\.\d{3}) perf: fps=')
  if (-not $mm.Count) { return $null }
  $now = Get-Date; $t = $now.Date + [datetime]::ParseExact($mm[$mm.Count - 1].Groups[1].Value, 'HH:mm:ss.fff', [Globalization.CultureInfo]::InvariantCulture).TimeOfDay
  if ($t -gt $now.AddMinutes(5)) { $t = $t.AddDays(-1) }     # written before midnight, read after it
  $lim = 3 * [double]$(if ($Script:PerfSec) { $Script:PerfSec } else { 10 }); $age = ($now - $t).TotalSeconds
  if ($Script:PerfSecOldUntil -and $now -lt $Script:PerfSecOldUntil) { $lim = [Math]::Max($lim, 3 * [double]$Script:PerfSecOld) }
  if ($age -gt $lim) { return "newest perf line $([int]$age) s old (more than 3 x PerfIntervalSec = $lim s)" }
  $null
}
# 2026-12-16: a stand-still of some seconds is no hang. Night round 20261216-0202: the USB sound card went away, DCS stood for 13.5 s and went
# on; the arm had been aborted after 7 s. So the schedule now waits here: frames again = a hitch, kept in run.json (hitches) and
# in steps.log; none for $Script:HangSec after the first look (a hang: the module's worker threads may go on writing, so a growing log proves
# nothing), or DCS gone = as before.
# 2026-12-23: a crash is no freeze. Round 20261223-0357: DCS crashed in our payload, wrote its dump within a second and stayed on the screen; the arm said "DCS frozen" 30 s later.
# So every stand-still and every failed arm first asks dcs.log. DCS packs its .crash and .dmp into dcs.log-<stamp>.zip and removes them, so the .crash file proves nothing.
# -> { what; module; offset; at; stamp } of the first crash since $Since, $null = none. module + offset: the first line of its stack.
function Get-DcsCrash([datetime]$Since, [string]$LogPath = $DcsLog) {
  for ($n = 0; $n -lt 3; $n++) {   # the stack may still be on its way into the log
    try { $fs = [IO.File]::Open($LogPath, 'Open', 'Read', 'ReadWrite,Delete'); try { [void]$fs.Seek([Math]::Max(0, $fs.Length - 4MB), 'Begin'); $x = [IO.StreamReader]::new($fs).ReadToEnd() } finally { $fs.Dispose() } } catch { return $null }
    $hit = $null
    foreach ($m in [regex]::Matches($x, '(?m)^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3}) \w+ +EDCORE \(\d+\): # (C[0-9A-F]{7} \w+) at ')) {
      $t = [datetime]::ParseExact($m.Groups[1].Value, 'yyyy-MM-dd HH:mm:ss.fff', [Globalization.CultureInfo]::InvariantCulture, [Globalization.DateTimeStyles]::AssumeUniversal)   # dcs.log is UTC, $t local
      if ($t -gt $Since) { $hit = $m; break }
    }
    if (-not $hit) { return $null }
    $f = [regex]::new('EDCORE \(\d+\): 0x([0-9a-fA-F]+) \(([^)]+)\):').Match($x, $hit.Index)
    if ($f.Success) { break }
    Start-Sleep -Milliseconds 700
  }
  $s = @([regex]::Matches($x.Substring(0, $hit.Index), '# -+ (\d{8}-\d{6}) -+'))[-1]
  $o = $(if ($f.Success) { $f.Groups[1].Value.TrimStart('0').ToLowerInvariant() } else { '' })
  [pscustomobject][ordered]@{ what = $hit.Groups[2].Value; module = $(if ($f.Success) { $f.Groups[2].Value } else { 'module not in the log' }); offset = "0x$o"; at = $t.ToString('o'); stamp = $(if ($s) { $s.Groups[1].Value } else { '' }) }
}
function Format-DcsCrash($C) { "CRASH: $($C.module)+$($C.offset)$(if ($C.module -like 'active_*') { ' (our payload)' }), $($C.what) at $(([datetime]$C.at).ToString('HH:mm:ss'))" }
function Assert-NoCrash($Rec) {
  $c = Get-DcsCrash ([datetime]$Rec.started); if (-not $c) { return }
  $Rec['crashAt'] = $c; throw "$(Format-DcsCrash $c): arm aborted"
}
function Assert-NotFrozen($Rec) {
  $why = Test-DcsFrozen; if (-not $why) { return }
  Assert-NoCrash $Rec
  $t0 = Get-Date; $lim = $(if ($Script:HangSec) { $Script:HangSec } else { 60 }); $first = $why; $last = $why
  Note "$($Rec.run) DCS stands still ($why): waiting up to $lim s for its next frames"
  while ($why) {
    if (((Get-Date) - $t0).TotalSeconds -ge $lim) { $Rec.awakeAbort = 'frozen'; $Rec.frozenWhy = $last; throw "DCS frozen ($last): arm aborted" }
    Start-Sleep -Milliseconds 500; Assert-NoCrash $Rec
    $Script:FrozenCheckAt = $null; $why = Test-DcsFrozen; if ($why) { $last = $why }
  }
  if (-not (Get-Process DCS -ErrorAction SilentlyContinue)) { throw "DCS is gone after it stood still ($last)" }
  $sec = [Math]::Round(((Get-Date) - $t0).TotalSeconds, 1)
  $Rec.hitches = @($Rec.hitches | Where-Object { $_ }) + @([ordered]@{ seen = $t0.ToString('o'); goesOnAfterSec = $sec; why = $first; longest = $last })
  Note "$($Rec.run) HITCH: DCS goes on $sec s after it was seen to stand still ($last)"
}
# ---- the view (2026-12-16). Missions press a view key themselves (a_set_command in the .miz: heavy and the ramp missions F2 at 15 s of mission time, the
# low F-16 one at 80 s), and after a restart that came after the rig's own F1: whole blocks flew outside. So the cockpit is asked for 5 s after
# the mission's last view trigger, the answer is read from the camera log (<run>\orbit.tsv, rig_orbit.lua), asked once more when it is wrong, and
# looked at again every 5 s and at every mark. Wrong for 5 s = the arm ends as INVALID. Camera to aircraft, 492 logs: cockpit 1-9 m, F2 24 m and more.
# Not judged: F10 (2 km and more), a view the mission itself takes back later (qvbench_i23_f16_ap_map.miz), any other view, a start without the log.
$Script:ViewWant = ''; $Script:ViewPlan = @(); $Script:ViewFile = ''; $Script:ViewLookAt = $null
function Get-MissionViews([string]$Miz) {   # { at; view }, by time
  Add-Type -AssemblyName System.IO.Compression.FileSystem
  $z = [IO.Compression.ZipFile]::OpenRead($Miz); try { $r = [IO.StreamReader]::new($z.GetEntry('mission').Open()); $t = $r.ReadToEnd(); $r.Dispose() } finally { $z.Dispose() }
  $act = @{}; $when = @{}; $names = @{ '7' = 'cockpit'; '8' = 'air' }
  foreach ($m in [regex]::Matches($t, '\[(\d+)\] = "[^"\n]*a_set_command\((\d+)\)')) { $act[$m.Groups[1].Value] = $m.Groups[2].Value }
  foreach ($m in [regex]::Matches($t, '\[(\d+)\] = "return\([^"\n]*c_time_after\((\d+)\)')) { $when[$m.Groups[1].Value] = [int]$m.Groups[2].Value }
  @($act.Keys | Where-Object { $when.ContainsKey($_) } | ForEach-Object { [pscustomobject]@{ at = $when[$_]; view = [string]$(if ($names[$act[$_]]) { $names[$act[$_]] } else { "command $($act[$_])" }) } } | Sort-Object at)
}
# What the camera shows over the last $Sec s of mission time: { model; dist; view }, view 'cockpit', 'air', 'map', 'mixed'; $null = no rows.
function Get-ViewSeen([double]$Sec = 5) {
  if (-not $Script:ViewFile -or -not (Test-Path -LiteralPath $Script:ViewFile)) { return $null }
  $fs = [IO.File]::Open($Script:ViewFile, 'Open', 'Read', 'ReadWrite,Delete')
  try { [void]$fs.Seek([Math]::Max(0, $fs.Length - 262144), 'Begin'); $x = [IO.StreamReader]::new($fs).ReadToEnd() } finally { $fs.Dispose() }
  $inv = [Globalization.CultureInfo]::InvariantCulture; $f = [Globalization.NumberStyles]::Float; $rows = [Collections.Generic.List[object]]::new()
  $l = $x -split "`n"
  for ($i = $l.Count - 2; $i -ge 1; $i--) {   # the last piece may be half a line
    $c = $l[$i].TrimEnd("`r") -split "`t"; $m = 0.0; $d = 0.0
    if ($c.Count -lt 8 -or -not [double]::TryParse($c[1], $f, $inv, [ref]$m) -or -not [double]::TryParse($c[7], $f, $inv, [ref]$d)) { continue }
    if ($rows.Count -and ($rows[0].m - $m -gt $Sec -or $m -gt $rows[$rows.Count - 1].m)) { break }   # older, or of the mission before
    $rows.Add([pscustomobject]@{ m = $m; d = $d })
  }
  if (-not $rows.Count) { return $null }
  $v = @($rows | ForEach-Object { if ($_.d -lt 15) { 'cockpit' } elseif ($_.d -lt 2000) { 'air' } else { 'map' } } | Select-Object -Unique)
  [pscustomobject]@{ model = $rows[0].m; dist = [Math]::Round($rows[0].d, 1); view = $(if ($v.Count -eq 1) { $v[0] } else { 'mixed' }); span = $rows[0].m - $rows[$rows.Count - 1].m }
}
function Test-ViewByMission([double]$Model) {   # the mission shows something else now and takes it back by itself
  $now = @($Script:ViewPlan | Where-Object { $_.at -le $Model })[-1]
  if ($now -and $now.view -eq $Script:ViewWant) { return $Model - $now.at -lt 8 }   # just taken back
  [bool]($now -and @($Script:ViewPlan | Where-Object { $_.at -gt $now.at -and $_.view -eq $Script:ViewWant }).Count)
}
function Stop-ForView($Rec, $Seen, [string]$When) { $Rec['viewWrong'] = "$When`: $($Seen.dist) m"; throw "watchdog ABORT (INVALID): view: $($Script:ViewWant) was asked for, the camera is $($Seen.dist) m from the aircraft at $([int]$Seen.model) s of the mission ($When)" }
function Assert-View($Rec, [switch]$Now) {
  if (-not $Script:ViewWant -or (-not $Now -and $Script:ViewLookAt -and ((Get-Date) - $Script:ViewLookAt).TotalSeconds -lt 5)) { return }
  $Script:ViewLookAt = Get-Date; $s = Get-ViewSeen 5
  if (-not $s -or $s.span -lt 3 -or $s.view -in 'mixed', 'map', $Script:ViewWant -or (Test-ViewByMission $s.model)) { return }
  Stop-ForView $Rec $s 'during the schedule'
}
# 2026-12-23: DCS drew nothing for 18 s at the first change of the view (round 20261223-0131): both tries were over just as the camera came. So a view that is still wrong is not
# judged while the module's newest perf line says "no frames": up to 30 s for the next frames, kept in run.json (hitches, standsSec from the last line with frames), then 15 s for the camera.
# -> $true: DCS stood still and goes on. None after 30 s: frozen, as Assert-NotFrozen.
function Get-LastPerf {
  try { $fs = [IO.File]::Open($QvLog, 'Open', 'Read', 'ReadWrite,Delete'); try { $n = [Math]::Min($fs.Length, 1MB); [void]$fs.Seek(-$n, 'End'); $x = [IO.StreamReader]::new($fs).ReadToEnd() } finally { $fs.Dispose() } } catch { return $null }
  $m = [regex]::Matches($x, '(?m)^(\d\d:\d\d:\d\d\.\d{3}) perf: (fps=|no frames in the last)'); if (-not $m.Count) { return $null }
  $f = @($m | Where-Object { $_.Groups[2].Value -eq 'fps=' })[-1]
  @{ none = $m[$m.Count - 1].Groups[2].Value -ne 'fps='; at = $m[$m.Count - 1].Groups[1].Value; frames = $(if ($f) { $f.Groups[1].Value } else { '' }) }
}
function Wait-Frames($Rec) {
  if (-not (Test-ModuleLog $Script:DcsStartAt)) { return $false }
  $p = Get-LastPerf; if (-not $p -or -not $p.none) { return $false }
  $from = $p.frames; $t0 = Get-Date; Note "$($Rec.run) DCS draws nothing since $from (its log: no frames): up to 30 s for the next frames before the view is judged"
  while ($p.none) {
    Assert-NoCrash $Rec
    if (-not (Get-Process DCS -ErrorAction SilentlyContinue)) { throw 'DCS is gone during a standstill' }
    if (((Get-Date) - $t0).TotalSeconds -ge 30) { $Rec.awakeAbort = 'frozen'; $Rec.frozenWhy = "no frames since $from"; throw "DCS frozen (no frames since $from): arm aborted" }
    Start-Sleep -Milliseconds 500; $q = Get-LastPerf; if ($q) { $p = $q }
  }
  $sec = -1.0; if ($from) { $sec = ([timespan]::Parse($p.at) - [timespan]::Parse($from)).TotalSeconds; if ($sec -lt 0) { $sec += 86400 } }
  $Rec.hitches = @($Rec.hitches | Where-Object { $_ }) + @([ordered]@{ seen = $t0.ToString('o'); goesOnAfterSec = [Math]::Round(((Get-Date) - $t0).TotalSeconds, 1); standsSec = [Math]::Round($sec, 1); why = 'no frames at a change of the view' })
  Note "$($Rec.run) HITCH: DCS draws again, at most $([Math]::Round($sec, 1)) s without frames"; $true
}
# The view command of an 'orbit' action: not before the mission's own last one, then looked at. $Send writes the command.
function Set-ViewChecked($Rec, $Cmd, [scriptblock]$Send) {
  $v = [string]$Cmd.view; $other = [bool]($Cmd.restart -or [string]$Cmd.once -match 'View|Mission')
  if ($v -notin 'cockpit', 'air' -or $other) { if ($other -or $v -notin '', 'none') { $Script:ViewWant = '' }; & $Send; return }
  $last = $Script:ViewPlan | Select-Object -Last 1
  if ($v -eq 'cockpit' -and $last -and $last.view -ne 'cockpit') {
    $t = Get-Date; $said = $false
    while ($true) {
      $s = Get-ViewSeen 1; if (-not $s -and ((Get-Date) - $t).TotalSeconds -gt 8) { break }
      if ($s -and $s.model -ge $last.at + 5) { break }
      if (((Get-Date) - $t).TotalSeconds -gt $last.at + 60) { throw "view: the mission did not reach $($last.at + 5) s in $([int]((Get-Date) - $t).TotalSeconds) s" }
      if (-not $said) { $said = $true; Note "$($Rec.run) the mission itself sets the view '$($last.view)' at $($last.at) s: the cockpit is asked for 5 s after it" }
      if (-not (Get-Process DCS -ErrorAction SilentlyContinue)) { throw 'DCS is gone during a wait' }; Assert-NotFrozen $Rec; Start-Sleep -Milliseconds 500
    }
  }
  $Script:ViewWant = $v; $s = $null
  foreach ($try in 1, 2) {
    & $Send; $t = Get-Date
    do { Start-Sleep -Milliseconds 500; $s = Get-ViewSeen 1 } while (((Get-Date) - $t).TotalSeconds -lt 2 -or ((-not $s -or $s.view -ne $v) -and ((Get-Date) - $t).TotalSeconds -lt 7))
    if ((-not $s -or $s.view -ne $v) -and (Wait-Frames $Rec)) { $t = Get-Date; do { Start-Sleep -Milliseconds 500; $s = Get-ViewSeen 1 } while ((-not $s -or $s.view -ne $v) -and ((Get-Date) - $t).TotalSeconds -lt 15) }
    if (-not $s) { Note "$($Rec.run) view '$v' not checked: no camera log"; $Script:ViewWant = ''; return }
    if ($s.view -eq $v -or (Test-ViewByMission $s.model)) { break }
    Note "$($Rec.run) view '$v' asked for, the camera is $($s.dist) m from the aircraft (try $try)"
  }
  $Rec['views'] = @(@($Rec['views']).Where({ $_ })) + @([ordered]@{ leg = $Script:Leg; want = $v; model = [Math]::Round($s.model, 1); dist = $s.dist; tries = $try })
  if ($s.view -notin $v, 'map' -and -not (Test-ViewByMission $s.model)) { Stop-ForView $Rec $s 'after two tries' }
  $Script:ViewLookAt = Get-Date
}
# noqv3b (2026-12-09, issue34 r5 "no module" arm): a flight without the DcsQvCull module writes no "perf:" / "xr: session"
# line. Test-ModuleLog: the module log was written since this DCS start. Without it the awake check reads the session state
# from dcs.log (OpenXR XrEventDataSessionStateChanged, DCS's own bracket time) and the fps from the capture layer: its
# per-second "SIMULATED HEAD ACTIVE ... views located N" lines (one xrLocateViews per app frame; checked on
# runs\20261209-1307 lrp_lrpfg: 29.4-30.4 views/s against perf fps 29.3-30.1; needs the scenario's simHead).
function Test-ModuleLog([datetime]$DcsStart) { (Test-Path -LiteralPath $QvLog) -and (Get-Item -LiteralPath $QvLog).LastWriteTime -ge $DcsStart }
function Get-TapFps([string]$TapLog, [datetime]$Anchor, [datetime]$Since) {
  if (-not $TapLog -or -not (Test-Path -LiteralPath $TapLog)) { return @() }
  $hits = [regex]::Matches((Read-Shared $TapLog), '(?m)^(\d\d:\d\d:\d\d\.\d{3}) SIMULATED HEAD ACTIVE:[^\r\n]*?views located (\d+),')
  if ($hits.Count -lt 2) { return @() }
  $times = @(ConvertTo-LogTimes @($hits | ForEach-Object { $_.Groups[1].Value }) $Anchor)
  $out = @()
  for ($i = 1; $i -lt $hits.Count; $i++) {
    $dt = ($times[$i] - $times[$i - 1]).TotalSeconds; if ($dt -le 0.2 -or $times[$i] -lt $Since) { continue }
    $dv = [long]$hits[$i].Groups[2].Value - [long]$hits[$i - 1].Groups[2].Value; if ($dv -lt 0) { continue }   # a new session restarts the counter
    $out += [pscustomobject]@{ t = $times[$i]; fps = [Math]::Round($dv / $dt, 1) }
  }
  $out
}
function Get-DcsLogFocus([datetime]$DcsStart) {
  # $true / $false from the last OpenXR session state change in dcs.log since the DCS start; $null when there is none
  $st = [regex]::Matches((Read-Shared $DcsLog), '\[(\d\d:\d\d:\d\d\.\d{3})\]\[\w+\s*\] OpenXR: XrEventDataSessionStateChanged: state (\w+)->(\w+)')
  if (-not $st.Count) { return $null }
  $times = @(ConvertTo-LogTimes @($st | ForEach-Object { $_.Groups[1].Value }) $DcsStart)
  $foc = $null; for ($i = 0; $i -lt $st.Count; $i++) { if ($times[$i] -ge $DcsStart.AddSeconds(-5)) { $foc = $st[$i].Groups[3].Value -eq 'XR_SESSION_STATE_FOCUSED' } }
  $foc
}
# On the F10 map the module counts no flight frames: the lines that hold the map or the way back (1.7 and 12.6 fps in round 20261223-1804, aborted as
# asleep with the display on and the session FOCUSED) say nothing about the headset. From the 'orbit' step labelled F10 to 6 s after the next one.
function Test-InMap([datetime]$t) { $Script:MapFrom -and $t -ge $Script:MapFrom -and (-not $Script:MapTo -or $t -le $Script:MapTo.AddSeconds(6)) }
function Get-AwakeState([datetime]$DcsStart, [datetime]$Since, [int]$PerfLines = 1, [string]$TapLog = $Script:TapLog) {
  $lf = Get-ChildItem (Join-Path $env:LOCALAPPDATA 'Pimax\runtime\pvr_srv_log_*.txt') -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
  # the Pimax log can be tens of MB: only its last 4 MB are read; with no screen line there the last known state stands
  $scr = $Script:LastScreen
  if ($lf) { try { $fs = [IO.File]::Open($lf.FullName, 'Open', 'Read', 'ReadWrite,Delete'); try { $n = [Math]::Min($fs.Length, 4MB); $fs.Seek(-$n, 'End') | Out-Null; $buf = New-Object byte[] $n; [void]$fs.Read($buf, 0, $n); $tail = [Text.Encoding]::UTF8.GetString($buf) } finally { $fs.Dispose() }
      $mm = [regex]::Matches($tail, 'm_screen_state: (\d)'); if ($mm.Count) { $scr = [int]$mm[$mm.Count - 1].Groups[1].Value } elseif ($null -eq $scr) { $m2 = [regex]::Matches((Read-Shared $lf.FullName), 'm_screen_state: (\d)'); if ($m2.Count) { $scr = [int]$m2[$m2.Count - 1].Groups[1].Value } }
      $Script:LastScreen = $scr } catch { } }
  # rig audit 2026-12-08 M5: full timestamps. The module's lines carry the time of day only: each gets a date from the
  # DCS start (ConvertTo-LogTimes: in file order, a step back of more than an hour is the next day), so a flight across
  # midnight compares correctly with $DcsStart and $Since.
  $foc = $true; $fps = @()
  $module = Test-ModuleLog $DcsStart
  if ($module) {
    $source = 'module perf lines'
    $hits = @(foreach ($line in ((Read-Shared $QvLog) -split "`n")) { $m = [regex]::Match($line, '^(\d\d:\d\d:\d\d\.\d{3}) (?:xr: session (FOCUSED|left FOCUSED|not FOCUSED yet)|perf: fps=([\d.]+))'); if ($m.Success) { $m } })
    $times = @(ConvertTo-LogTimes @($hits | ForEach-Object { $_.Groups[1].Value }) $DcsStart)
    for ($i = 0; $i -lt $hits.Count; $i++) {
      $m = $hits[$i]; $t = $times[$i]; if ($t -lt $DcsStart) { continue }
      if ($m.Groups[2].Success) { $foc = $m.Groups[2].Value -eq 'FOCUSED' } elseif ($t -ge $Since -and -not (Test-InMap $t)) { $fps += [double]$m.Groups[3].Value }
    }
  } else {   # noqv3b: no module in this flight
    $source = 'no module: dcs.log session state + capture layer views located/s'
    $f = Get-DcsLogFocus $DcsStart; $foc = [bool]$f
    $fps = @(Get-TapFps $TapLog $DcsStart $Since | ForEach-Object { $_.fps })
  }
  $last = @($fps | Select-Object -Last $PerfLines)
  # In the background the frame rate says nothing about the headset: DCS's frame thread stands 20 ms after every xrEndFrame while its window is hidden (about 25 fps; 0.4 ms with the window shown, in front or not),
  # and the 20 s the mission spends on the map pulled two 20 s means to 9.7 and 9.4 (round 20261216-1618, aborted as asleep with the display on and the
  # session FOCUSED). There the display and the session decide; a DCS that stands still is Assert-NotFrozen's.
  $minFps = $(if ($Background) { 0 } elseif ($Script:MinFps) { $Script:MinFps } else { 20 })   # scenario key minFps (2026-11-30: dark room, single-frame traces)
  $fpsOk = $last.Count -ge 1 -and @($last | Where-Object { $_ -ge $minFps }).Count -ge 1      # at least one of the last N lines >= minFps
  $why = @(); if ($scr -ne 1) { $why += "display m_screen_state $scr" }
  if (-not $foc) { $why += $(if ($module) { 'session left FOCUSED' } elseif ($null -eq $f) { 'no OpenXR session state line in dcs.log' } else { 'session not FOCUSED (dcs.log)' }) }
  if (-not $fpsOk) { $why += "fps $(if ($last.Count) { $last -join '/' } elseif ($module) { 'no perf line yet' } else { 'no capture-layer views-located count yet (simHead off?)' })" }
  [pscustomobject]@{ ok = ($scr -eq 1 -and $foc -and $fpsOk); screen = $scr; focused = $foc; fps = $(if ($fps.Count) { $fps[-1] }); perfLines = $fps.Count; why = ($why -join ', '); source = $source }
}
function Stop-FgSampler { if ($Script:FgJob) { Set-Content -LiteralPath $Script:FgStop -Value 'stop'; $Script:FgJob | Wait-Job -Timeout 5 | Out-Null; $Script:FgJob | Remove-Job -Force -ErrorAction SilentlyContinue; $Script:FgJob = $null } }
# FLY without a click: the engine hook presses the briefing's FLY in DCS's GUI state (rig autostart, DcsQvCull.lua), so
# neither the window focus nor windows on top of DCS matter. Confirmed by the aircraft line or the hook's model-time
# line within 45 s; otherwise the flight fails: the rig never clicks or types into DCS unless -ClickFly asks for it
# (user, 2026-11-22). The proof of focus independence is passive: the foreground window and the window seen at DCS's
# centre at the hook's press, from foreground.tsv (run.json focusAtFly; steps.log "at the hook's press").
function Start-Fly([string]$RunDir, $Rec, [bool]$AtOrigin) {
  if ($ClickFly) { $Rec.flyMethod = 'click (-ClickFly)'; return (Click-Fly $RunDir $Rec $AtOrigin) }
  $Rec.flyMethod = 'autostart'
  if ((Read-Shared $DcsLog) -notmatch 'rig autostart: on \(') { throw "no 'rig autostart: on' line in dcs.log: the deployed engine hook has no rig autostart, or the engine is off (fly with -ClickFly to click instead)" }
  $t0 = Get-Date; $fl = $null
  while (((Get-Date) - $t0).TotalSeconds -lt 45) { $fl = Get-FlyLine; if ($fl) { break }; Start-Sleep -Milliseconds 500 }
  Start-Sleep 1   # final audit D4 (2026-12-06): the foreground record runs the whole flight (stopped in Stop-RigFlight)   # validation-08 round 2: an arm with keepForegroundSampler records the foreground the whole flight
  $log = Read-Shared $DcsLog
  $said = @(($log -split "`n") | Select-String 'DcsQvCull \(Main\): rig autostart: ' | ForEach-Object { ($_.Line -replace '^.*rig autostart: ', '').Trim() })
  $Rec.autostartLog = $said
  $press = Get-HookPress $log
  if ($press) {
    $s = Get-FocusAt (Join-Path $RunDir 'foreground.tsv') $press.At
    if ($s) {
      $Rec.focusAtFly = [ordered]@{ press = $press.At.ToString('o'); what = $press.What; sampleOffsetSec = $s.offsetSec; foreground = $s.foreground; foregroundTitle = $s.foregroundTitle; dcsForeground = $s.dcsForeground; dcsCentre = $s.dcsCentre; dcsIconic = $s.dcsIconic
        focusIndependent = ($s.dcsForeground -eq 'False') }
      Note "$($Rec.run) at the hook's press ($($press.What), $($press.At.ToString('HH:mm:ss.fff'))): foreground '$($s.foregroundTitle)' of $($s.foreground) (DCS in the foreground: $($s.dcsForeground)); window at DCS's centre: $($s.dcsCentre) (sample $($s.offsetSec) s away)"
    } else { Note "$($Rec.run) at the hook's press ($($press.At.ToString('HH:mm:ss.fff'))): no foreground sample within 1.5 s" }
  }
  if (-not $fl) { throw "rig autostart did not start the flight in 45 s (hook: $($said -join ' | '))" }
  $now = Get-Date; $flyAt = $(if ($fl.At -le $now -and $fl.At -ge [datetime]$Rec.started) { $fl.At } else { $now })
  $Rec.flyConfirmedBy = $fl.By; Note "$($Rec.run) FLY by the rig autostart: confirmed in dcs.log by the $($fl.By) ($($fl.Aircraft) at $($flyAt.ToString('HH:mm:ss.fff'))); hook: $($said -join ' | ')"
  if ($AtOrigin -and $AllowInput) {   # debug_simulate_tracking confines the mouse to the desktop's top-left 1000 x 1000 px: the window has to be there
    $t1 = Get-Date; $c = $null; while (((Get-Date) - $t1).TotalSeconds -lt 40) { $c = Get-DcsClient; if ($c -and $c.W -ge 800) { break }; Start-Sleep 2 }
    if ($c) { $wr = New-Object Rig.W+RECT; [Rig.W]::GetWindowRect($c.H, [ref]$wr) | Out-Null; [Rig.W]::SetWindowPos($c.H, [IntPtr]::Zero, $wr.L - $c.X, $wr.T - $c.Y, 0, 0, 0x0001 -bor 0x0004 -bor 0x0010) | Out-Null; Start-Sleep 1; $c = Get-DcsClient; Note "$($Rec.run) DCS window moved: client origin now $($c.X),$($c.Y)" }
  }
  $c = Get-DcsClient; if ($c) { $Rec.window = "$($c.W)x$($c.Ht)" }
  $Rec.poseAtBriefing = 'not looked at (rig autostart)'
  $Rec.fly = $flyAt.ToString('o'); $Rec.flyConfirmed = $true
  $flyAt
}
# FLY: the real start is the line "WWT (Main): <aircraft>" in dcs.log (fly4.ps1; Pause/Break does not start these missions).
function Click-Fly([string]$RunDir, $Rec, [bool]$AtOrigin) {
  Wait-Idle "$($Rec.run) FLY click"
  $t0 = Get-Date; $c = $null
  while (((Get-Date) - $t0).TotalSeconds -lt 40) { $c = Get-DcsClient; if ($c -and $c.W -ge 800) { break }; Start-Sleep 2 }
  Start-Sleep 4
  if (-not $c) { throw 'DCS has no window' }
  if ($AtOrigin) {   # debug_simulate_tracking confines the mouse to the desktop's top-left 1000 x 1000 px: the window has to be there
    $wr = New-Object Rig.W+RECT; [Rig.W]::GetWindowRect($c.H, [ref]$wr) | Out-Null
    [Rig.W]::SetWindowPos($c.H, [IntPtr]::Zero, $wr.L - $c.X, $wr.T - $c.Y, 0, 0, 0x0001 -bor 0x0004 -bor 0x0010) | Out-Null   # NOSIZE | NOZORDER | NOACTIVATE
    Start-Sleep 1; $c = Get-DcsClient; Note "$($Rec.run) DCS window moved: client origin now $($c.X),$($c.Y)"
  }
  $Rec.window = "$($c.W)x$($c.Ht)"; Note "$($Rec.run) DCS client window $($Rec.window) at $($c.X),$($c.Y)"
  Shot-Dcs (Join-Path $RunDir 'briefing.png') | Out-Null
  $flyPattern = 'WWT \(Main\): (?!Wwt export|Export )\S|WORLD \(Main\): ModelTimeQuantizer: ANTIFREEZE ENABLED'; $ok = $false; $flyAt = $null   # 2026-12-09: the WWT line comes from a third-party export (absent at 17:46: FLY happened, the rig paused it); ANTIFREEZE is DCS's own first model-time line; $flyAt = $null
  # Which pose: the briefing's FLY button is seen in DCS's window only with the eye in the cockpit (flown 18:25 and
  # 18:29, untracked headset: at 929,700); with the tracked headset on its stand the panel is out of the picture.
  # The click that starts the mission is the SAME in both poses: 892,895 of 1076x1060. The mouse drives DCS's own
  # interface cursor in interface coordinates, not the place where the picture shows the button.
  $seen = (& py (Join-Path $Rig 'hudfind.py') --png (Join-Path $RunDir 'briefing.png') --fly 2>&1 | Out-String).Trim(); $Rec.flyButtonSeen = $seen
  $Rec.poseAtBriefing = $(if ($seen -match '\[\[') { 'eye in the cockpit (FLY button in the picture)' } else { 'eye not in the cockpit (no FLY button in the picture)' })
  Note "$($Rec.run) pose at the briefing: $($Rec.poseAtBriefing); tracking: $(Slam)"
  $tries = @(@(892, 895), @(896, 905), @(928, 700))
  if ($Rec.window -ne '1076x1060') { $tries = @(@([int](892 * $c.W / 1076), [int](895 * $c.Ht / 1060)), @([int](896 * $c.W / 1076), [int](905 * $c.Ht / 1060))) }
  $confirm = { param([int]$Sec) $tw = Get-Date; while (((Get-Date) - $tw).TotalSeconds -lt $Sec) { if ((Read-Shared $DcsLog) -match $flyPattern) { return $true }; Start-Sleep -Milliseconds 500 }; $false }
  for ($round = 1; $round -le 2 -and -not $ok; $round++) {
    try { Invoke-Recenter $Rec ([pscustomobject]@{}); Start-Sleep 2 } catch { Note "$($Rec.run) briefing recenter failed: $_" }   # flicker-live: the briefing panel back in view
    foreach ($xy in $tries) {
      $fg = Focus-Dcs
      if (-not $fg) { Note "$($Rec.run) DCS is NOT in the foreground ($Script:FocusHow): a click would do nothing"; Start-Sleep 2; $fg = Focus-Dcs; if (-not $fg) { continue } }
      Click-Dcs $xy[0] $xy[1]; $flyAt = Get-Date; Note "$($Rec.run) click at $($xy[0]),$($xy[1]) (DCS in the foreground: $fg, by $Script:FocusHow)"
      if (& $confirm 8) { $ok = $true; Note "$($Rec.run) FLY clicked at $($xy[0]),$($xy[1]): confirmed in dcs.log"; break }
    }
    if (-not $ok -and (Focus-Dcs)) {      # the briefing's own key: Pause/Break, sent with its scan code (0x45 extended = DirectInput's PAUSE)
      [Rig.S]::keybd_event(0x13, 0x45, 1, [UIntPtr]::Zero); Start-Sleep -Milliseconds 120; [Rig.S]::keybd_event(0x13, 0x45, 3, [UIntPtr]::Zero); $flyAt = Get-Date
      Note "$($Rec.run) Pause/Break sent (DCS in the foreground by $Script:FocusHow)"
      if (& $confirm 8) { $ok = $true; Note "$($Rec.run) started with Pause/Break: confirmed in dcs.log" }
    }
  }
  if (-not $ok) { Note "$($Rec.run) FLY not confirmed; foreground now: $(Get-ForegroundInfo)" }
  if (-not $ok) { Shot-Dcs (Join-Path $RunDir 'after-fly.png') | Out-Null; throw 'FLY not confirmed in dcs.log (picture: after-fly.png)' }
  $Rec.fly = $flyAt.ToString('o'); $Rec.flyConfirmed = $true
  $flyAt
}
# ---- schedule actions --------------------------------------------------------------------------------------------
# The twin's capture plan from the option-on capture of the same tag: the same tangent window as the ON arm's focus
# layer plus a margin at full resolution (stream 1), and the whole image at the scale that brings it to the ON
# periphery's pixel size (stream 2). Without a reference: the whole image, the layer's budget picks the scale.
function Get-TwinPlan([string]$Scenario, [string]$ArmName, [string]$Tag, [double]$Margin = 0.15) {
  foreach ($d in @(Get-ChildItem -LiteralPath $Runs -Directory -Filter "${Scenario}_${ArmName}_*_on" -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending)) {
    $cap = Get-ChildItem -LiteralPath (Join-Path $d.FullName 'tap') -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match "^cap\d+_$([regex]::Escape($Tag))$" } | Select-Object -First 1
    if (-not $cap -or -not (Test-Path -LiteralPath (Join-Path $cap.FullName 'capture.jsonl'))) { continue }
    foreach ($line in (Get-Content -LiteralPath (Join-Path $cap.FullName 'capture.jsonl') -TotalCount 12 | Select-Object -Skip 1)) {
      $s = $line | ConvertFrom-Json; $proj = @($s.layers | Where-Object { $_.type -eq 'projection' }); if ($proj.Count -lt 2) { continue }
      $width = { param($l) [Math]::Tan($l.views[0].fov[1]) - [Math]::Tan($l.views[0].fov[0]) }
      $per = $proj | Sort-Object { & $width $_ } -Descending | Select-Object -First 1; $foc = $proj | Sort-Object { & $width $_ } | Select-Object -First 1
      $plan = [ordered]@{ from = $cap.FullName; peripheryWidth = [int]$per.views[0].rect[2] }
      for ($e = 0; $e -lt 2; $e++) { $t = @($foc.views[$e].fov | ForEach-Object { [Math]::Tan($_) }); $mx = ($t[1] - $t[0]) * $Margin; $my = ($t[2] - $t[3]) * $Margin
        $plan["window$e"] = ('{0:F6},{1:F6},{2:F6},{3:F6}' -f ($t[0] - $mx), ($t[1] + $mx), ($t[2] + $my), ($t[3] - $my)) }
      return [pscustomobject]$plan
    }
  }
  $null
}
# Where the focus image is in DCS's window, as fractions of the client area (centre and half sizes), ASSUMING the
# window shows the left eye's whole image: from the newest two-layer capture under rig\runs (the left eye's periphery
# and focus fields of view), else the values flown 2026-11-15 (fixed foveation, box centred on the eye's axis).
function Get-FocusBox {
  foreach ($cap in @(Get-ChildItem -LiteralPath $Runs -Recurse -Filter 'capture.jsonl' -ErrorAction SilentlyContinue | Where-Object { $_.FullName -match '_on\\tap\\' -and $_.FullName -notmatch '\\gaze_' } | Sort-Object LastWriteTime -Descending | Select-Object -First 6)) {
    foreach ($line in (Get-Content -LiteralPath $cap.FullName -TotalCount 4 | Select-Object -Skip 1)) {
      $s = $line | ConvertFrom-Json; $proj = @($s.layers | Where-Object { $_.type -eq 'projection' }); if ($proj.Count -lt 2) { continue }
      $tan = { param($v) @($v.fov | ForEach-Object { [Math]::Tan($_) }) }
      $per = $proj | Sort-Object { $t = & $tan $_.views[0]; $t[1] - $t[0] } -Descending | Select-Object -First 1; $foc = $proj | Sort-Object { $t = & $tan $_.views[0]; $t[1] - $t[0] } | Select-Object -First 1
      $p = & $tan $per.views[0]; $f = & $tan $foc.views[0]
      return [pscustomobject]@{ cx = (($f[0] + $f[1]) / 2 - $p[0]) / ($p[1] - $p[0]); cy = ($p[2] - ($f[2] + $f[3]) / 2) / ($p[2] - $p[3]); hw = ($f[1] - $f[0]) / 2 / ($p[1] - $p[0]); hh = ($f[2] - $f[3]) / 2 / ($p[2] - $p[3]); from = $cap.Directory.Name }
    }
  }
  [pscustomobject]@{ cx = 0.581; cy = 0.5; hw = 0.150; hh = 0.150; from = 'flown 2026-11-15' }
}
# Mouse log of a run (mouse.csv): time, QPC (the capture's clock: capture.jsonl "qpc"), label, screen x,y, window fraction x,y.
function Log-Mouse([string]$RunDir, [string]$Label, $c) {
  $pp = New-Object Rig.W+POINT; [Rig.W]::GetCursorPos([ref]$pp) | Out-Null; $f = Join-Path $RunDir 'mouse.csv'
  if (-not (Test-Path -LiteralPath $f)) { [IO.File]::WriteAllText($f, "time,qpc,label,screenX,screenY,windowFx,windowFy`n") }
  [IO.File]::AppendAllText($f, ("{0},{1},{2},{3},{4},{5:F5},{6:F5}`n" -f (Get-Date).ToString('o'), [Diagnostics.Stopwatch]::GetTimestamp(), $Label, $pp.X, $pp.Y, (($pp.X - $c.X) / $c.W), (($pp.Y - $c.Y) / $c.Ht)))
}
# Moves the mouse to a screen point at a given speed (pixels per second), in small steps with relative motion too
# (DCS reads raw input): never a jump.
function Move-MouseSlow([string]$RunDir, [string]$Label, [double]$Tx, [double]$Ty, [double]$Speed, $c) {
  $pp = New-Object Rig.W+POINT; [Rig.W]::GetCursorPos([ref]$pp) | Out-Null
  if ($pp.X -lt $c.X -or $pp.X -gt $c.X + $c.W -or $pp.Y -lt $c.Y -or $pp.Y -gt $c.Y + $c.Ht) { [Rig.S]::SetCursorPos([int]($c.X + $c.W / 2), [int]($c.Y + $c.Ht / 2)) | Out-Null; [Rig.W]::GetCursorPos([ref]$pp) | Out-Null }   # from outside the window: start at its centre
  $x = [double]$pp.X; $y = [double]$pp.Y; $sw = [Diagnostics.Stopwatch]::StartNew(); $last = 0.0
  while ($true) {
    $dx = $Tx - $x; $dy = $Ty - $y; $dist = [Math]::Sqrt($dx * $dx + $dy * $dy); if ($dist -lt 0.75) { break }
    $now = $sw.Elapsed.TotalSeconds; $step = [Math]::Min($dist, [Math]::Max(1.0, $Speed * ($now - $last))); $last = $now
    $nx = $x + $dx / $dist * $step; $ny = $y + $dy / $dist * $step
    [Rig.S]::mouse_event(1, ([int]$nx - [int]$x), ([int]$ny - [int]$y), 0, [UIntPtr]::Zero); [Rig.S]::SetCursorPos([int]$nx, [int]$ny) | Out-Null
    $x = $nx; $y = $ny; Log-Mouse $RunDir $Label $c; Start-Sleep -Milliseconds 8
  }
}
# artifacts\rig\cursor-calibration.json (made from a cursor-calib flight; it belongs to one headset and window size,
# so it is not tracked): the left eye's tangent of DCS's cockpit cursor = a * (window fraction x, y) + b.
function Get-CursorCalibration {
  $f = Join-Path $RigData 'cursor-calibration.json'; if (-not (Test-Path -LiteralPath $f)) { throw "no ${f}: fly -Scenario cursor-calib, then py tools\rig\cursor_calib.py <its run folder> --write" }
  Get-Content -LiteralPath $f -Raw | ConvertFrom-Json
}
function Arm-Capture([string]$Tap, $A, $Twin) {
  $lines = @("frames=$(if ($A.frames) { $A.frames } else { 40 })", "budget_mb=$(if ($A.budget_mb) { $A.budget_mb } else { 2048 })")
  if ($Twin) {      # like with like: the ON arm's focus window at full resolution + the whole image near the ON periphery's size
    $lines += "window0=$($Twin.window0)"; $lines += "window1=$($Twin.window1)"; $lines += "scale2=$($Twin.scale2)"
    foreach ($k in 'tag', 'delay_ms') { if ($null -ne $A.$k) { $lines += "$k=$($A.$k)" } }
    $tmp = Join-Path $Tap 'arm.tmp'; [IO.File]::WriteAllText($tmp, ($lines -join "`n") + "`n", [Text.Encoding]::ASCII); Move-Item -LiteralPath $tmp -Destination (Join-Path $Tap 'arm.txt') -Force; return
  }
  foreach ($k in 'scale', 'crop', 'tag', 'delay_ms', 'scale2', 'crop2', 'window0', 'window1') { if ($null -ne $A.$k) { $lines += "$k=$($A.$k)" } }
  $tmp = Join-Path $Tap 'arm.tmp'; [IO.File]::WriteAllText($tmp, ($lines -join "`n") + "`n", [Text.Encoding]::ASCII)
  Move-Item -LiteralPath $tmp -Destination (Join-Path $Tap 'arm.txt') -Force
}
# Schedule actions that take the focus or send keys / mouse input: only with -AllowInput or -ClickFly.
$InputActions = 'recenter', 'mouse-path', 'cursor-stretch', 'cursor-fast', 'mouse-zone', 'focus', 'key', 'mouse-move', 'mouse-circle', 'gaze-alternate'
function Do-Action([string]$RunDir, $Rec, $A) {
  if ([string]$A.do -in $InputActions -and -not ($AllowInput -or $ClickFly)) { Note "$($Rec.run) skipped '$($A.do)': it sends input to DCS or takes the focus (fly with -AllowInput to run it)"; return }
  switch ([string]$A.do) {
    'capture' {
      $twin = $null
      if (-not $Rec.option -and -not $A.crop -and -not $A.scale -and -not $A.window0) {      # a scenario's own crop / scale is kept as it is
        $twin = Get-TwinPlan $Rec.scenario $Rec.arm ([string]$A.tag)
        if ($twin) { $twin | Add-Member -NotePropertyName scale2 -NotePropertyValue ([Math]::Max(1, [int][Math]::Round($Rec.composedWidth / [double]$twin.peripheryWidth))) -Force
          Note "$($Rec.run) twin capture '$($A.tag)': windows $($twin.window0) | $($twin.window1) at full resolution + whole image at scale $($twin.scale2) (from $($twin.from))" }
        else { Note "$($Rec.run) twin capture '$($A.tag)': no option-on capture of this scenario, arm and tag to take the window from: whole image, the layer's budget picks the scale (fly the ON arm first, or -Both)" }
      }
      Arm-Capture (Join-Path $RunDir 'tap') $A $twin
    }
    'recenter' { Invoke-Recenter $Rec $A }
    'simgaze' {   # a new simulated-gaze program (needs the scenario's simGaze): { program: "mode=targets;targets=0,0|10,0;dwell_ms=700" }
      $tap = Join-Path $RunDir 'tap'; $tmp = Join-Path $tap 'gaze.tmp'
      [IO.File]::WriteAllText($tmp, (([string]$A.program) -replace ';', "`n") + "`n", [Text.Encoding]::ASCII); Move-Item -LiteralPath $tmp -Destination (Join-Path $tap 'gaze.txt') -Force
      Note "$($Rec.run) simulated gaze program: $($A.program)"
    }
    'simhead' {   # a new simulated-head program (needs the scenario's simHead): { program: "mode=targets;targets=-15,0|15,0;move_ms=350;dwell_ms=600" }
      $tap = Join-Path $RunDir 'tap'; $tmp = Join-Path $tap 'head.tmp'
      [IO.File]::WriteAllText($tmp, (([string]$A.program) -replace ';', "`n") + "`n", [Text.Encoding]::ASCII); Move-Item -LiteralPath $tmp -Destination (Join-Path $tap 'head.txt') -Force
      Note "$($Rec.run) simulated head program: $($A.program)"
    }
    'mouse-path' {   # slow, logged mouse path through window fractions: { label, points: [[fx,fy],...], speedPx, settleMs }
      Focus-Dcs | Out-Null; $c = Get-DcsClient
      $plist = @($A.points); if ($plist.Count -eq 2 -and $plist[0] -isnot [array]) { $plist = @(, $plist) }      # one point given flat
      foreach ($pt in $plist) { Move-MouseSlow $RunDir ([string]$A.label) ($c.X + $c.W * [double]$pt[0]) ($c.Y + $c.Ht * [double]$pt[1]) ([double]$(if ($A.speedPx) { $A.speedPx } else { 120 })) $c }
      if ($A.settleMs) { Start-Sleep -Milliseconds ([int]$A.settleMs) }
    }
    'cursor-stretch' {   # one stretch of the cursor scenario, in the left eye's tangents (needs rig\cursor-calibration.json):
      # slow approach (or a marked jump) to the path's start, a capture window around the whole path in both layers, then the path
      Focus-Dcs | Out-Null; $c = Get-DcsClient; $cal = Get-CursorCalibration
      $toWin = { param($tx, $ty) $u = [double]$tx - $cal.b[0]; $v = [double]$ty - $cal.b[1]; $det = $cal.a[0][0] * $cal.a[1][1] - $cal.a[0][1] * $cal.a[1][0]
        @((($cal.a[1][1] * $u - $cal.a[0][1] * $v) / $det), ((-$cal.a[1][0] * $u + $cal.a[0][0] * $v) / $det)) }      # tangent -> window fraction
      $ctr = @([double]$A.centreTan[0], [double]$A.centreTan[1]); $rx = [double]$(if ($A.radiusTan) { $A.radiusTan[0] } else { 0 }); $ry = [double]$(if ($A.radiusTan) { $A.radiusTan[1] } else { 0 })
      $at = { param($ph) if ($A.shape -eq 'line') { @(($ctr[0] + $rx * [Math]::Sin($ph)), ($ctr[1] + $ry * [Math]::Sin($ph))) } else { @(($ctr[0] + $rx * [Math]::Cos($ph)), ($ctr[1] + $ry * [Math]::Sin($ph))) } }
      $speed = [double]$(if ($A.speedPx) { $A.speedPx } else { 60 })
      $p0 = & $at 0; $w0 = & $toWin $p0[0] $p0[1]
      foreach ($w in @($w0)) { if ($w -lt 0.03 -or $w -gt 0.97) { throw "cursor-stretch '$($A.label)': the path starts outside DCS's window (fraction $([Math]::Round($w, 3))): calibration or stretch wrong" } }
      if ($A.approach -eq 'jump') { [Rig.S]::SetCursorPos([int]($c.X + $c.W * $w0[0]), [int]($c.Y + $c.Ht * $w0[1])) | Out-Null; [Rig.S]::mouse_event(1, 1, 0, 0, [UIntPtr]::Zero); Log-Mouse $RunDir "$($A.label):jump" $c }
      else { Move-MouseSlow $RunDir "$($A.label):approach" ($c.X + $c.W * $w0[0]) ($c.Y + $c.Ht * $w0[1]) ([double]$(if ($A.approachSpeedPx) { $A.approachSpeedPx } else { 120 })) $c }
      Start-Sleep -Milliseconds 500
      # the capture window: the path's box plus a margin (the right eye sees a near cursor up to about 0.1 of a tangent to the left)
      $mx = [double]$(if ($A.marginTan) { $A.marginTan[0] } else { 0.13 }); $my = [double]$(if ($A.marginTan) { $A.marginTan[1] } else { 0.09 })
      $win = ('{0:F5},{1:F5},{2:F5},{3:F5}' -f ($ctr[0] - [Math]::Abs($rx) - $mx), ($ctr[0] + [Math]::Abs($rx) + $mx), ($ctr[1] + [Math]::Abs($ry) + $my), ($ctr[1] - [Math]::Abs($ry) - $my))
      $cap = [pscustomobject]@{ frames = $(if ($A.frames) { $A.frames } else { 56 }); window0 = $win; window1 = $win; tag = [string]$A.label; delay_ms = $(if ($null -ne $A.captureDelayMs) { $A.captureDelayMs } else { 2500 }) }
      Arm-Capture (Join-Path $RunDir 'tap') $cap $null
      $start = Get-Date; $sw = [Diagnostics.Stopwatch]::StartNew(); $rpx = [Math]::Abs($rx / $cal.a[0][0]) * $c.W; $rpy = [Math]::Abs($ry / $cal.a[1][1]) * $c.Ht      # the path's half sizes in window pixels
      $per = $(if ($A.shape -eq 'line') { 4 * [Math]::Sqrt($rpx * $rpx + $rpy * $rpy) } else { 2 * [Math]::PI * ($rpx + $rpy) / 2 }) / $speed      # seconds per turn at that speed
      if ($per -lt 2) { $per = 2 }
      while ($sw.Elapsed.TotalSeconds -lt [double]$A.seconds) {
        $pt = & $at (2 * [Math]::PI * $sw.Elapsed.TotalSeconds / $per); $w = & $toWin $pt[0] $pt[1]
        $x = [int]($c.X + $c.W * $w[0]); $y = [int]($c.Y + $c.Ht * $w[1]); $pp = New-Object Rig.W+POINT; [Rig.W]::GetCursorPos([ref]$pp) | Out-Null
        [Rig.S]::SetCursorPos($x, $y) | Out-Null; if ($x -ne $pp.X -or $y -ne $pp.Y) { [Rig.S]::mouse_event(1, ($x - $pp.X), ($y - $pp.Y), 0, [UIntPtr]::Zero); [Rig.S]::SetCursorPos($x, $y) | Out-Null }
        Log-Mouse $RunDir ([string]$A.label) $c; Start-Sleep -Milliseconds 8
      }
      $Rec.stretches += [ordered]@{ zone = [string]$A.label; start = $start.ToString('o'); end = (Get-Date).ToString('o'); box = "tangents centre $($ctr -join ','), radius $rx,$ry, $($A.shape), approach $(if ($A.approach) { $A.approach } else { 'slow' }), capture window $win, turn $([Math]::Round($per, 1)) s" }
    }
    'cursor-fast' {   # four-points round: the mouse on a circle (or to and fro on a line) at a set speed in WINDOW px/s, stepped on a clock
      # (tickHz, default 45 = one step per real frame at 2X on 90 Hz; the position of step k is the path at k / tickHz, so the
      # steps are speedPx / tickHz window px each, not 1 px). Same calibration, capture window and mouse.csv as cursor-stretch.
      Focus-Dcs | Out-Null; $c = Get-DcsClient; $cal = Get-CursorCalibration
      $toWin = { param($tx, $ty) $u = [double]$tx - $cal.b[0]; $v = [double]$ty - $cal.b[1]; $det = $cal.a[0][0] * $cal.a[1][1] - $cal.a[0][1] * $cal.a[1][0]
        @((($cal.a[1][1] * $u - $cal.a[0][1] * $v) / $det), ((-$cal.a[1][0] * $u + $cal.a[0][0] * $v) / $det)) }
      $ctr = @([double]$A.centreTan[0], [double]$A.centreTan[1]); $rx = [double]$A.radiusTan[0]; $ry = [double]$A.radiusTan[1]
      $speed = [double]$A.speedPx; $hz = [double]$(if ($A.tickHz) { $A.tickHz } else { 45 })
      $rpx = [Math]::Abs($rx / $cal.a[0][0]) * $c.W; $rpy = [Math]::Abs($ry / $cal.a[1][1]) * $c.Ht
      $line = ($A.shape -eq 'line'); $len = $(if ($line) { 4 * [Math]::Sqrt($rpx * $rpx + $rpy * $rpy) } else { 2 * [Math]::PI * ($rpx + $rpy) / 2 }); $per = $len / $speed      # seconds per turn, NOT clamped
      $at = { param($t) $u = ($t / $per) % 1.0
        if ($line) { $w = $(if ($u -lt 0.25) { 4 * $u } elseif ($u -lt 0.75) { 2 - 4 * $u } else { 4 * $u - 4 }); @(($ctr[0] + $rx * $w), ($ctr[1] + $ry * $w)) }      # triangle wave: constant speed
        else { @(($ctr[0] + $rx * [Math]::Cos(2 * [Math]::PI * $u)), ($ctr[1] + $ry * [Math]::Sin(2 * [Math]::PI * $u))) } }
      $p0 = & $at 0; $w0 = & $toWin $p0[0] $p0[1]
      foreach ($w in @($w0)) { if ($w -lt 0.02 -or $w -gt 0.985) { throw "cursor-fast '$($A.label)': the path starts outside DCS's window (fraction $([Math]::Round($w, 3)))" } }
      Move-MouseSlow $RunDir "$($A.label):approach" ($c.X + $c.W * $w0[0]) ($c.Y + $c.Ht * $w0[1]) ([double]$(if ($A.approachSpeedPx) { $A.approachSpeedPx } else { 160 })) $c
      Start-Sleep -Milliseconds 500
      $mx = [double]$(if ($A.marginTan) { $A.marginTan[0] } else { 0.13 }); $my = [double]$(if ($A.marginTan) { $A.marginTan[1] } else { 0.09 })
      $win = ('{0:F5},{1:F5},{2:F5},{3:F5}' -f ($ctr[0] - [Math]::Abs($rx) - $mx), ($ctr[0] + [Math]::Abs($rx) + $mx), ($ctr[1] + [Math]::Abs($ry) + $my), ($ctr[1] - [Math]::Abs($ry) - $my))
      $cap = [pscustomobject]@{ frames = $(if ($A.frames) { $A.frames } else { 56 }); window0 = $win; window1 = $win; tag = [string]$A.label; delay_ms = $(if ($null -ne $A.captureDelayMs) { $A.captureDelayMs } else { 2000 }) }
      Arm-Capture (Join-Path $RunDir 'tap') $cap $null
      $start = Get-Date; $sw = [Diagnostics.Stopwatch]::StartNew(); $k = 0; $late = 0; $f = Join-Path $RunDir 'mouse.csv'; $rows = New-Object Text.StringBuilder
      [Rig.T]::timeBeginPeriod(1) | Out-Null
      try {
        while ($true) {
          $tk = $k / $hz; if ($tk -ge [double]$A.seconds) { break }
          while ($sw.Elapsed.TotalSeconds -lt $tk) { [Threading.Thread]::SpinWait(20) }      # spin only: Sleep(1) lasts 15.6 ms in a process without a foreground window (first flight: steps 16 / 31 ms apart)
          if ($sw.Elapsed.TotalSeconds - $tk -gt 0.004) { $late++ }
          $pt = & $at $tk; $w = & $toWin $pt[0] $pt[1]
          $x = [int][Math]::Round($c.X + $c.W * $w[0]); $y = [int][Math]::Round($c.Y + $c.Ht * $w[1]); $pp = New-Object Rig.W+POINT; [Rig.W]::GetCursorPos([ref]$pp) | Out-Null
          [Rig.S]::SetCursorPos($x, $y) | Out-Null; if ($x -ne $pp.X -or $y -ne $pp.Y) { [Rig.S]::mouse_event(1, ($x - $pp.X), ($y - $pp.Y), 0, [UIntPtr]::Zero); [Rig.S]::SetCursorPos($x, $y) | Out-Null }
          [void]$rows.Append(("{0},{1},{2},{3},{4},{5:F5},{6:F5}`n" -f (Get-Date).ToString('o'), [Diagnostics.Stopwatch]::GetTimestamp(), [string]$A.label, $x, $y, (($x - $c.X) / $c.W), (($y - $c.Y) / $c.Ht)))
          $k++
        }
      } finally { [Rig.T]::timeEndPeriod(1) | Out-Null }
      if (-not (Test-Path -LiteralPath $f)) { [IO.File]::WriteAllText($f, "time,qpc,label,screenX,screenY,windowFx,windowFy`n") }
      [IO.File]::AppendAllText($f, $rows.ToString())
      Note "$($Rec.run) cursor-fast '$($A.label)': $k steps at $hz Hz, $([Math]::Round($speed / $hz, 2)) window px a step ($speed px/s), turn $([Math]::Round($per, 2)) s of $([Math]::Round($len)) px, $late steps more than 4 ms late"
      $Rec.stretches += [ordered]@{ zone = [string]$A.label; start = $start.ToString('o'); end = (Get-Date).ToString('o'); box = "tangents centre $($ctr -join ','), radius $rx,$ry, $(if ($line) { 'line' } else { 'circle' }), $speed window px/s in steps at $hz Hz, capture window $win, turn $([Math]::Round($per, 2)) s" }
    }
    'mouse-zone' {   # the mouse for N seconds in one zone: inside the focus image, in the periphery, or across the focus border
      Focus-Dcs | Out-Null; $c = Get-DcsClient; $fb = Get-FocusBox
      $cx = $c.X + $c.W * $fb.cx; $cy = $c.Y + $c.Ht * $fb.cy; $hw = $c.W * $fb.hw; $hh = $c.Ht * $fb.hh; $per = [double]$(if ($A.periodMs) { $A.periodMs } else { 3000 })
      $start = Get-Date; $sw = [Diagnostics.Stopwatch]::StartNew(); $px = $null
      while ($sw.Elapsed.TotalSeconds -lt [double]$A.seconds) {
        $ang = 2 * [Math]::PI * $sw.Elapsed.TotalMilliseconds / $per
        switch ([string]$A.zone) {
          'inside'    { $x = $cx + 0.4 * $hw * [Math]::Cos($ang); $y = $cy + 0.4 * $hh * [Math]::Sin($ang) }                    # a circle well inside the box
          'periphery' { $ox = if ($cx - 2.3 * $hw -gt $c.X + 0.08 * $c.W) { $cx - 2.3 * $hw } else { $cx + 2.3 * $hw }               # a circle beside the box, on the wider side
                        $x = $ox + 0.4 * $hw * [Math]::Cos($ang); $y = $cy + 0.4 * $hh * [Math]::Sin($ang) }
          'border'    { $x = $cx + $hw + 0.6 * $hw * [Math]::Sin($ang); $y = $cy + 0.3 * $hh * [Math]::Sin($ang / 3) }           # to and fro across the box's right edge
          default     { throw "mouse-zone: zone '$($A.zone)' (inside, periphery, border)" }
        }
        $x = [int]$x; $y = [int]$y; [Rig.S]::SetCursorPos($x, $y) | Out-Null
        if ($null -ne $px) { [Rig.S]::mouse_event(1, ($x - $px), ($y - $py), 0, [UIntPtr]::Zero); [Rig.S]::SetCursorPos($x, $y) | Out-Null }
        $px = $x; $py = $y; Start-Sleep -Milliseconds 8
      }
      $Rec.stretches += [ordered]@{ zone = [string]$A.zone; start = $start.ToString('o'); end = (Get-Date).ToString('o'); box = "centre $([Math]::Round($fb.cx, 3)),$([Math]::Round($fb.cy, 3)) half $([Math]::Round($fb.hw, 3)),$([Math]::Round($fb.hh, 3)) of DCS's window ($($fb.from))" }
    }
    'focus' { Focus-Dcs | Out-Null }
    'mirror' {   # live-07: Pimax compositor mirror grabs in the background (pvrmirror2.exe next to this script), { seconds, interval_ms, tag }
      $exe = Join-Path $PSScriptRoot 'flmirror.exe'; $md = Join-Path $RunDir 'mirror'; New-Item -ItemType Directory -Force $md | Out-Null
      $mp = Start-Process -FilePath $exe -ArgumentList @([string]$A.seconds, ('"' + (Join-Path $md ([string]$A.tag)) + '"'), '45') -WindowStyle Hidden -PassThru
      try { $mp.PriorityClass = 'BelowNormal' } catch {}
      Note "$($Rec.run) mirror grabs '$($A.tag)' started pid $($mp.Id) for $($A.seconds) s"
    }
    'liveapply' {   # live-07: the app's own live-apply (what the Engine page does with DCS open): { set: { engineThreeViews: true } }
      $pj = Get-Content -LiteralPath (Join-Path $RunDir 'profile-live.json') -Raw -ErrorAction SilentlyContinue | ConvertFrom-Json
      if (-not $pj) { $pj = Get-Content -LiteralPath (Join-Path $RunDir 'profile.json') -Raw | ConvertFrom-Json }
      foreach ($p in $A.set.PSObject.Properties) { $pj | Add-Member -NotePropertyName $p.Name -NotePropertyValue $p.Value -Force }
      $lf = Join-Path $RunDir 'profile-live.json'; Write-Utf8 $lf ($pj | ConvertTo-Json -Depth 8)
      $d = Get-Content (Join-Path $State 'draft.json') -Raw | ConvertFrom-Json
      # final-flights: the component files live-apply writes in the applied profile folder; DCS flies the rig's COPY of that
      # folder, so each file the app changed is copied into the copy and the scenario's own ini edits are put on top again.
      $ap = Applied; $liveRel = 'quadviews\settings.cfg', 'ofxr\ofxr_bridge.ini', 'pupilshift\PupilShift.ini', 'cheeky\CheekyFoveatedDLSS.ini'
      $srcFiles = @{}; foreach ($r in $liveRel) { $sp = Join-Path $ap.Folder $r; if (Test-Path -LiteralPath $sp) { $srcFiles[$r] = Sha $sp } }
      $engIni = Join-Path $SavedGamesDcs 'Scripts\DcsQvCull\DcsQvCull.ini'; $engWas = if (Test-Path $engIni) { Sha $engIni } else { '' }
      $sw = [Diagnostics.Stopwatch]::StartNew(); $o = & $Cli live-apply --profile $lf --dcs $d.dcs --options $d.options 2>&1 | Out-String; $c = $LASTEXITCODE
      $copyDir = Join-Path $RunDir 'live'; $moved = @()
      foreach ($r in @($srcFiles.Keys)) {
        $sp = Join-Path $ap.Folder $r
        if (-not (Test-Path -LiteralPath $sp)) { Note "$($Rec.run) live-apply removed $r from the applied profile: the flown copy keeps its own (DCS reads the copy)"; continue }   # noqv3: e.g. Quad Views switched off live
        if ((Sha $sp) -eq $srcFiles[$r]) { continue }
        $dp = Join-Path $copyDir $r; Copy-Item -LiteralPath $sp -Destination $dp -Force
        if ($r -eq 'ofxr\ofxr_bridge.ini') { Edit-IniFile $dp 'ofxr' $Rec.scOfxr; Edit-IniFile $dp 'diagnostics' $Rec.scDiag }
        if ($r -eq 'quadviews\settings.cfg') { Edit-IniFile $dp 'exe:DCS' $Rec.scQuad }
        if ($r -eq 'pupilshift\PupilShift.ini' -and $Rec.simGaze) { Edit-IniFile $dp 'DepthBoost' ([pscustomobject]@{ PimaxPvrGaze = '0' }) }   # fv: keep reading the simulated gaze
        if ($Script:LiveWrites) { try { [IO.File]::AppendAllText($Script:LiveWrites, "$((Get-Date).ToString('o'))`t$dp`t(whole file from live-apply $(($A.set | ConvertTo-Json -Compress)))`n") } catch { } }   # C1
        $moved += $r
      }
      $engNow = if (Test-Path $engIni) { Sha $engIni } else { '' }
      Set-Content -LiteralPath (Join-Path $RunDir ("liveapply_{0:HHmmss}.txt" -f (Get-Date))) -Value $o
      Note "$($Rec.run) live-apply $(($A.set | ConvertTo-Json -Compress)): exit $c in $([int]$sw.ElapsedMilliseconds) ms; engine ini $(if ($engNow -ne $engWas) { 'CHANGED' } else { 'unchanged' }); profile files changed and put into the flown copy: $(if ($moved) { $moved -join ', ' } else { 'none' }); $(($o.Trim() -split "`n" | Select-Object -Last 1))"
    }
    'suite' {   # final-flights: the app's own "Run test suite" (EngineOptimizations.StartSuite of the 0.7 package's DcsVr.Core.dll)
      $core = Join-Path (Split-Path $Cli -Parent) 'DcsVr.Core.dll'; $d = Get-Content (Join-Path $State 'draft.json') -Raw | ConvertFrom-Json
      $cmd = "Add-Type -Path '$core'; [DcsVr.Core.EngineOptimizations]::StartSuite('$($d.options)', `$true)"
      $o = & pwsh -NoProfile -Command $cmd 2>&1 | Out-String
      Note "$($Rec.run) test suite requested through the app's StartSuite: $($o.Trim())"
    }
    'waitsuite' {   # short2: wait until the module logs the suite's end (or { seconds } pass), then go on
      $tw = Get-Date; $max = [double]$(if ($A.seconds) { $A.seconds } else { 900 }); $done = $false
      $want = [int]$(if ($A.count) { $A.count } else { 1 })   # short3: the Nth suite end of this DCS session
      while (((Get-Date) - $tw).TotalSeconds -lt $max) { if ([regex]::Matches((Read-Shared $QvLog), '==== suite (finished|aborted)').Count -ge $want) { $done = $true; break }; if (-not (Get-Process DCS -ErrorAction SilentlyContinue)) { throw 'DCS is gone while the suite runs' }; Start-Sleep 5 }
      Note "$($Rec.run) suite $(if ($done) { 'ended' } else { 'NOT ended' }) after $([int]((Get-Date) - $tw).TotalSeconds) s"
    }
    'copyini' {   # fv: keys of one file of the FLOWN COPY (<run>\live\<file>), e.g. { file: "ofxr\\ofxr_bridge.ini", section: "ofxr", set: { foveated_single_layer: "0" } }.
      # The app's files are not touched. ofxr / quadviews keys are also kept for a later liveapply's re-application.
      $dp = Join-Path (Join-Path $RunDir 'live') ([string]$A.file)
      if (-not (Test-Path -LiteralPath $dp)) { throw "copyini: $dp not found" }
      Edit-IniFile $dp ([string]$A.section) $A.set
      $keep = $(if ($A.file -ieq 'ofxr\ofxr_bridge.ini' -and $A.section -ieq 'ofxr') { 'scOfxr' } elseif ($A.file -ieq 'quadviews\settings.cfg' -and $A.section -ieq 'exe:DCS') { 'scQuad' })
      if ($keep) { if (-not $Rec[$keep]) { $Rec[$keep] = [pscustomobject]@{} }; foreach ($p in $A.set.PSObject.Properties) { $Rec[$keep] | Add-Member -NotePropertyName $p.Name -NotePropertyValue ([string]$p.Value) -Force } }
      Note "$($Rec.run) flown copy $($A.file) [$($A.section)] $(($A.set | ConvertTo-Json -Compress)) written"
    }
    'cheekyini' {   # block 3 (2026-12-08): [CheekyFoveatedDLSS] keys of the DEPLOYED Cheeky ini during the flight, { set: { DcsTransportWorker: "1" } }.
      # Cheeky's live reload (dcs_live_reload.hpp) applies its live keys (e.g. DcsTransportWorker) within ~1 s and logs
      # "DCS Control live reload: applied ..."; other keys are staged for the next start. Needs the arm's "cheekyIni" (the
      # apply's bytes are kept and written back after the flight).
      if (-not $Script:CheekyIniRestore) { throw "cheekyini $(($A.set | ConvertTo-Json -Compress)): the arm has no cheekyIni (nothing kept to write back)" }   # review 9: never skip silently
      Edit-IniFile ([string]$Script:CheekyIniRestore[0]) 'CheekyFoveatedDLSS' $A.set
      Note "$($Rec.run) deployed Cheeky ini [CheekyFoveatedDLSS] $(($A.set | ConvertTo-Json -Compress)) written (live reload)"
    }
    'engineini' {   # fg-ghosting: keys of the engine module's developer ini, live ({ section: "DLSS", set: { CockpitBias: "1" } })
      # rig audit 2026-12-08 M1: a switch that cannot be written fails the arm (before: skipped, and the A/B blocks read as if switched)
      if (-not $Script:EngineDevIni) { throw "engineini [$($A.section)] $(($A.set | ConvertTo-Json -Compress)): no developer ini (the scenario has no engineDevIni)" }
      Edit-IniFile $Script:EngineDevIni ([string]$A.section) $A.set
      if ([string]$A.section -ieq 'Log' -and $null -ne $A.set.PerfIntervalSec) { $new = [double]$A.set.PerfIntervalSec; if ($Script:PerfSec -and $new -lt $Script:PerfSec) { $Script:PerfSecOld = $Script:PerfSec; $Script:PerfSecOldUntil = (Get-Date).AddSeconds(3 * $Script:PerfSec) }; $Script:PerfSec = $new }   # I3: the frozen rule follows a live change; 2026-12-13: after a decrease the old interval holds for 3 x old (rcsmoke 20261213-1409 false freeze: 20 -> 2 s, newest line 11 s old)
      Note "$($Rec.run) developer ini [$($A.section)] $(($A.set | ConvertTo-Json -Compress)) written"
    }
    'enginedump' {   # fg-diag: [Perception] CockpitMotionDump=<dump> in the developer ini (a new value starts a dump)
      if (-not $Script:EngineDevIni) { Note "$($Rec.run) enginedump skipped: no developer ini"; return }
      # a new request empties the module's dump folder (R91): an earlier request's files go to the run folder first
      # fg-cover: the module writes its dumps next to the developer ini (its dump folder), not next to its log
      foreach ($cm in @(@((Split-Path $QvLog -Parent), (Split-Path $Script:EngineDevIni -Parent)) | ForEach-Object { Get-ChildItem -LiteralPath $_ -Directory -Recurse -Filter 'cockpit_motion' -ErrorAction SilentlyContinue })) {
        $files = @(Get-ChildItem -LiteralPath $cm.FullName -File -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt [datetime]$Rec.started })
        # vxr-pivot (2026-12-03): the module may still be writing the earlier dump (DCS.exe holds the file open; a slow
        # dump of large frames overran the next request and failed the flight): per file, a few retries, then left for
        # the next request or the end of the flight instead of stopping the flight
        if ($files.Count) { $ed = Join-Path $RunDir 'engine-dump'; New-Item -ItemType Directory -Force $ed | Out-Null; $moved = 0; $busy = @()
          foreach ($fi in $files) {
            for ($try = 1; ; $try++) {
              try { Move-Item -LiteralPath $fi.FullName -Destination $ed -Force -ErrorAction Stop; $moved++; break }
              catch [System.IO.IOException] { if ($try -ge 5) { $busy += $fi.Name; break }; Start-Sleep -Milliseconds 100 }
            }
          }
          Note "$($Rec.run) engine motion dump: $moved earlier files moved from $($cm.FullName) to $ed$(if ($busy.Count) { "; $($busy.Count) still in use by the module (left: $($busy[0])$(if ($busy.Count -gt 1) { ' ...' }))" })" }
      }
      Edit-IniFile $Script:EngineDevIni 'Perception' ([pscustomobject]@{ CockpitMotionDump = [string]$A.dump })
      Note "$($Rec.run) engine motion dump requested: CockpitMotionDump=$($A.dump) in $Script:EngineDevIni"
    }
    'capturex' {   # validation-08: a capture timed to an AI crossing. { ai, offset_s, frames, budget_mb, window0, window1, tag, timeout }
      # waits for the mission script's "V8 X ai=<k> spawned t=<model s> cross=<model s>" line in dcs.log, then arms the capture
      # with delay_ms so that it starts offset_s after the crossing's wall-clock time (dcs.log times are UTC).
      $rx = 'V8 X ai=' + [int]$A.ai + ' spawned t=([\d.]+) cross=([\d.]+)'; $tw = Get-Date; $m = $null
      while (((Get-Date) - $tw).TotalSeconds -lt [double]$(if ($A.timeout) { $A.timeout } else { 40 })) {
        $txt = Read-Shared $DcsLog; $mm = [regex]::Match($txt, '(?m)^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3}) [^\n]*' + $rx)
        if ($mm.Success) { $m = $mm; break }
        if (-not (Get-Process DCS -ErrorAction SilentlyContinue)) { throw 'DCS is gone while waiting for a crossing' }
        Start-Sleep -Milliseconds 200
      }
      if (-not $m) { Note "$($Rec.run) capturex ai=$($A.ai): no spawn line in dcs.log: capture armed now instead"; $A | Add-Member -NotePropertyName delay_ms -NotePropertyValue 0 -Force }
      else {
        $lineAt = [DateTime]::SpecifyKind([DateTime]::ParseExact($m.Groups[1].Value, 'yyyy-MM-dd HH:mm:ss.fff', [Globalization.CultureInfo]::InvariantCulture), 'Utc').ToLocalTime()
        $cross = [double]$m.Groups[3].Value
        $crossAt = $lineAt.AddSeconds($cross - [double]$m.Groups[2].Value)
        $off = [double]$(if ($null -ne $A.offset_s) { $A.offset_s } else { -0.4 })
        $startAt = $crossAt.AddSeconds($off)
        $lead = ($startAt - (Get-Date)).TotalSeconds
        if ($lead -gt 3) { Start-Sleep -Milliseconds ([int](($lead - 2) * 1000)); $lead = ($startAt - (Get-Date)).TotalSeconds }
        # validation-08 round 2 (retimeFromG): the model clock drifts from the wall clock when DCS hitches between the spawn
        # and the crossing (round 1: a toggle inside that span); the latest "V8 G t=<model s> ai=<k>" line (every 0.1 s
        # from crossing - 4 s) maps model time to wall time again, ~2 s before the capture
        $how = 'spawn line'
        if ($A.retimeFromG) {
          $gm = [regex]::Matches((Read-Shared $DcsLog), '(?m)^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3}) [^\n]*V8 G t=([\d.]+) ai=' + [int]$A.ai + ' ')
          if ($gm.Count) {
            $g = $gm[$gm.Count - 1]; $gAt = [DateTime]::SpecifyKind([DateTime]::ParseExact($g.Groups[1].Value, 'yyyy-MM-dd HH:mm:ss.fff', [Globalization.CultureInfo]::InvariantCulture), 'Utc').ToLocalTime()
            $cross2 = $gAt.AddSeconds($cross - [double]$g.Groups[2].Value)
            $drift = ($cross2 - $crossAt).TotalSeconds
            if ([Math]::Abs($drift) -lt 5 -and ((Get-Date) - $gAt).TotalSeconds -lt 3) { $crossAt = $cross2; $startAt = $crossAt.AddSeconds($off); $lead = ($startAt - (Get-Date)).TotalSeconds; $how = "V8 G line t=$($g.Groups[2].Value) (drift $([Math]::Round($drift, 3)) s from the spawn line)" }
            else { $how = "spawn line (V8 G line not used: drift $([Math]::Round($drift, 2)) s, age $([Math]::Round(((Get-Date) - $gAt).TotalSeconds, 1)) s)" }
          } else { $how = 'spawn line (no V8 G line yet)' }
        }
        $A | Add-Member -NotePropertyName delay_ms -NotePropertyValue ([Math]::Max(0, [int](($lead - 0.125) * 1000))) -Force
        Note "$($Rec.run) capturex ai=$($A.ai): crossing at $($crossAt.ToString('HH:mm:ss.fff')) from the $how (spawn line $($lineAt.ToString('HH:mm:ss.fff'))), capture '$($A.tag)' from $($startAt.ToString('HH:mm:ss.fff')) (delay $($A.delay_ms) ms)"
      }
      if ($A.fgdiag) {   # fg-diag (2026-11-26): OFXR 0129's diagnosis dump, armed with the capture's own delay
        $fl = @("delay_ms=$($A.delay_ms)", "tag=$($A.tag)"); foreach ($p in $A.fgdiag.PSObject.Properties) { $fl += "$($p.Name)=$($p.Value)" }
        $tapd = Join-Path $RunDir 'tap'; $tmp = Join-Path $tapd 'fgdiag.tmp'
        [IO.File]::WriteAllText($tmp, ($fl -join "`n") + "`n", [Text.Encoding]::ASCII); Move-Item -LiteralPath $tmp -Destination (Join-Path $tapd 'fgdiag.txt') -Force
        Note "$($Rec.run) fgdiag armed: $($fl -join ' ')"
      }
      Arm-Capture (Join-Path $RunDir 'tap') $A $null
    }
    'fgdiag' {   # fg-cover (2026-11-26): OFXR 0129's diagnosis dump on its own (no capture): { tag, delay_ms, pairs, every, seconds, window, eye }
      $fl = @(); foreach ($p in $A.PSObject.Properties) { if ($p.Name -notin 'at', 'do') { $fl += "$($p.Name)=$($p.Value)" } }
      $tapd = Join-Path $RunDir 'tap'; $tmp = Join-Path $tapd 'fgdiag.tmp'
      [IO.File]::WriteAllText($tmp, ($fl -join "`n") + "`n", [Text.Encoding]::ASCII); Move-Item -LiteralPath $tmp -Destination (Join-Path $tapd 'fgdiag.txt') -Force
      Note "$($Rec.run) fgdiag armed: $($fl -join ' ')"
    }
    'loopback' {   # validation-08: { seconds, name } the WASAPI loopback recorder (audio\loopback.ps1) in the background: <run>\<name>.wav + .packets.csv + .json
      $ps = Join-Path (Split-Path $PSScriptRoot -Parent) 'audio\loopback.ps1'; $out = Join-Path $RunDir ([string]$(if ($A.name) { $A.name } else { 'loopback' }))
      $Script:LoopJob = Start-Job -ArgumentList $ps, $out, ([double]$A.seconds) -ScriptBlock { param($ps, $out, $sec) & pwsh -NoProfile -File $ps -Out $out -Seconds $sec 2>&1 }
      Note "$($Rec.run) loopback recorder started for $($A.seconds) s -> $out.wav"
    }
    'audiofocus' {   # validation-08 round 2: { loopback, wait_s, silent_db } DCS to the foreground (round 1's loopback was silent:
      # DCS mutes in the background), the level checked wait_s later, one refocus when silent; <run>\audio_focus.json.
      # Only in an arm with "allowFocus": true (the pilot is away; accepted for this session only); the soft helper: no
      # minimise / restore, no click
      if (-not $Script:AllowFocusArm -and -not ($AllowInput -or $ClickFly)) { Note "$($Rec.run) skipped 'audiofocus': the arm does not allow a foreground request"; return }
      $lv = Join-Path $RunDir ("$(if ($A.loopback) { $A.loopback } else { 'loopback' }).level")
      $sil = [double]$(if ($null -ne $A.silent_db) { $A.silent_db } else { -90 }); $wait = [double]$(if ($A.wait_s) { $A.wait_s } else { 3 })
      # round 4: the recorder replaces the file with File.Copy every 0.5 s, so a read can catch it half written (NUL bytes):
      # strip NULs, parse in try, retry up to 5 x 150 ms, never throw (no reading = $null, as for a missing file)
      $readLv = { for ($try = 0; $try -lt 5; $try++) { try { $l = ((Read-Shared $lv) -replace "`0", '').Trim(); if ($l) { $p = $l -split '\s+'; if ($p.Count -ge 5) { return [pscustomobject]@{ sec = [double]$p[0]; packets = [long]$p[1]; nonSilent = [long]$p[2]; last1sDb = [double]$p[3]; allDb = [double]$p[4] } } } } catch { }; Start-Sleep -Milliseconds 150 }; $null }
      $fr = [ordered]@{ at = (Get-Date).ToString('o'); before = (Get-ForegroundInfo) }
      # step 1 (coordinator, 2026-11-25): round 1's silence was DCS.exe MUTED per app in the volume mixer. DCS's audio
      # sessions on every active render endpoint (audio\dcs_session.ps1, Core Audio COM): volume and mute logged, a muted
      # one unmuted and LEFT unmuted (the pilot asked so). No session yet = one retry 2 s later.
      $ds = Join-Path (Split-Path $PSScriptRoot -Parent) 'audio\dcs_session.ps1'; $dj = Join-Path $RunDir 'dcs_audio_session.json'
      $so = & pwsh -NoProfile -File $ds -Unmute -Out $dj 2>&1 | Out-String; $sc = $LASTEXITCODE
      if ($sc -eq 2) { Start-Sleep 2; $so = & pwsh -NoProfile -File $ds -Unmute -Out $dj 2>&1 | Out-String; $sc = $LASTEXITCODE }
      $sj = $(try { Get-Content -LiteralPath $dj -Raw | ConvertFrom-Json } catch { $null })
      $fr.session = [ordered]@{ exit = $sc; sessions = $(if ($sj) { @($sj.sessions) } else { @() }); note = $(if ($sj) { $sj.note } else { $so.Trim() }) }
      Note "$($Rec.run) DCS audio sessions (exit $sc): $(if ($sj -and @($sj.sessions).Count) { (@($sj.sessions) | ForEach-Object { "$($_.endpoint) pid $($_.pid) state $($_.state) volume $($_.volume) muted $($_.mutedBefore)$(if ($_.action -ne 'none') { " -> $($_.action), muted now $($_.mutedAfter)" })" }) -join ' | ' } elseif ($sj) { $sj.note } else { $so.Trim() })"
      Start-Sleep -Milliseconds ([int]($wait * 1000))
      $l0 = & $readLv; $fr.levelAfterSessionDb = $(if ($l0) { $l0.last1sDb })
      $silent = (-not $l0) -or $l0.last1sDb -le $sil
      $fr.focus = 'not needed (heard after the session step)'; $l1 = $l0
      if ($silent) {      # step 2, the secondary fallback: DCS to the foreground (it may mute itself in the background)
        $h = Get-DcsWin; $how = Focus-Window $h -Soft; $fr.focus = $(if ($how) { $how } else { "FAILED, foreground is $(Get-ForegroundInfo)" })
        Start-Sleep -Milliseconds ([int]($wait * 1000))
        $l1 = & $readLv
      }
      $fr.levelDb = $(if ($l1) { $l1.last1sDb }); $fr.nonSilentPackets = $(if ($l1) { $l1.nonSilent }); $fr.levelFile = [bool]$l1
      $silent = (-not $l1) -or $l1.last1sDb -le $sil
      if ($silent) {
        $how2 = Focus-Window (Get-DcsWin) -Soft; $fr.refocus = $(if ($how2) { $how2 } else { "FAILED, foreground is $(Get-ForegroundInfo)" })
        Note "$($Rec.run) audiofocus: loopback silent $wait s after the focus ($(if ($l1) { "$($l1.last1sDb) dBFS, $($l1.nonSilent) of $($l1.packets) packets with sound" } else { 'no level file' })): refocus once ($($fr.refocus))"
        Start-Sleep -Milliseconds ([int]($wait * 1000))
        $l2 = & $readLv; $fr.levelAfterDb = $(if ($l2) { $l2.last1sDb }); $fr.silentAfter = (-not $l2) -or $l2.last1sDb -le $sil
      } else { $fr.refocus = $null; $fr.silentAfter = $false }
      $fr.foregroundAfter = (Get-ForegroundInfo)
      Write-Utf8 (Join-Path $RunDir 'audio_focus.json') ($fr | ConvertTo-Json)
      $Rec.audioFocus = $fr
      Note "$($Rec.run) audiofocus: focus $($fr.focus); level $($fr.levelDb) dBFS$(if ($silent) { "; after the refocus $($fr.levelAfterDb) dBFS$(if ($fr.silentAfter) { ': STILL SILENT (the HRTF items will be NOT JUDGED)' })" }); foreground now $($fr.foregroundAfter)"
    }
    'audiotoggle' {   # validation-08: the app's own 3D-audio kill switch (what the Audio page's button does): DcsVr.Core Binaural.ToggleNow
      $core = Join-Path (Split-Path $Cli -Parent) 'DcsVr.Core.dll'; $d = Get-Content (Join-Path $State 'draft.json') -Raw | ConvertFrom-Json
      $cmd = "Add-Type -Path '$($core.Replace("'", "''"))'; [DcsVr.Core.Binaural]::ToggleNow('$(([string]$d.options).Replace("'", "''"))', `$true)"
      $o = & pwsh -NoProfile -Command $cmd 2>&1 | Out-String
      $f = Join-Path $RunDir 'marks.tsv'; if (-not (Test-Path -LiteralPath $f)) { [IO.File]::WriteAllText($f, "time`tqpc`tlabel`n") }
      [IO.File]::AppendAllText($f, ("{0}`t{1}`t{2}`n" -f (Get-Date).ToString('o'), [Diagnostics.Stopwatch]::GetTimestamp(), "audiotoggle $($A.label)"))
      Note "$($Rec.run) audio kill switch through the app (${core}): $($o.Trim())"
    }
    'orbit' {   # validation-08 orbit (2026-11-25): a command for the rig extension orbit\rig_orbit.lua (loaded by the engine hook,
      # DCSC_RIG_EXT): <run>\orbit_cmd.txt written whole (tmp + move), seq counted per flight; DCS reads it every 0.1 s and
      # drives its own camera (no input, no focus). { cmd: { view, mode, az0, rate, el, dist, axis, axisEl }, label }
      Set-ViewChecked $Rec $A.cmd {
        $seq = 1 + [int]$(if ($Rec['orbitSeq']) { $Rec['orbitSeq'] } else { 0 }); $Rec['orbitSeq'] = $seq
        $lines = @("seq=$seq") + @($A.cmd.PSObject.Properties | ForEach-Object { "$($_.Name)=$($_.Value)" })
        $tmp = Join-Path $RunDir 'orbit_cmd.tmp'; [IO.File]::WriteAllText($tmp, ($lines -join "`n") + "`n", [Text.Encoding]::ASCII)
        Move-Item -LiteralPath $tmp -Destination (Join-Path $RunDir 'orbit_cmd.txt') -Force
        $f = Join-Path $RunDir 'marks.tsv'; if (-not (Test-Path -LiteralPath $f)) { [IO.File]::WriteAllText($f, "time`tqpc`tlabel`n") }
        [IO.File]::AppendAllText($f, ("{0}`t{1}`t{2}`n" -f (Get-Date).ToString('o'), [Diagnostics.Stopwatch]::GetTimestamp(), "orbit seq $seq $($A.label)"))
        Note "$($Rec.run) orbit seq ${seq}: $($lines[1..($lines.Count - 1)] -join ' ') ($($A.label))"
      }
    }
    'restart' {   # rig-next (final audit H 1.4b, 2026-12-07): the mission restarts in the same DCS session and the next
      # "leg" begins. { label, timeoutSec (90), view ('cockpit'; 'none' = no view command), awakeSec (30) }
      # The rig extension's restart=1 (rig_orbit.next.lua: the mission's programs cleared, iCommandMissionRestart = the
      # user's LShift+R); an extension without that key gets once=iCommandMissionRestart (the command flown twice on
      # 2026-12-04 and once on 12-06). The engine hook's rig autostart presses FLY again. The new FLY = the first FLY line
      # in dcs.log after the command (Get-FlyLine -After); from then on "at" and FLY+N count from it ($Script:LegFly),
      # marks.tsv gets "leg N FLY (<label>)" with the dcs.log time and its QPC, run.json legs[]. At most 3 per flight
      # (DCS creates 8 DLSS features per load and never releases them: +57..+186 MB of VRAM per restart, R134).
      if (-not $Rec.autostartFlag) { throw 'restart: needs the rig autostart (not with -ClickFly)' }
      $done = @($Rec['legs']).Where({ $_ }).Count
      if ($done -ge 3) { throw 'restart: at most 3 mission restarts per flight (VRAM grows with each load)' }
      $ext = [string]$Rec.rigExt
      $hasKey = $ext -and (Test-Path -LiteralPath $ext) -and (Select-String -LiteralPath $ext -Pattern "c.restart == '1'" -SimpleMatch -Quiet)
      $cmd = $(if ($hasKey) { [pscustomobject]@{ view = 'none'; mode = 'off'; restart = '1' } } else { [pscustomobject]@{ view = 'none'; mode = 'off'; hold = ''; once = 'iCommandMissionRestart' } })
      $sent = Get-Date
      if ($A.mission) {   # 2026-12-23: another mission instead (needs menuStart): DCS's main menu, then the load as at the start; the rest of the leg as after a restart
        if (-not $Script:MenuFlag) { throw 'restart with a mission: needs menuStart' }
        # 2026-12-24: the view plan of the NEW mission. Round 20261224-0521 kept the first one's (F2 at 15 s), asked census_germany_low for the cockpit before its own F2 at 80 s and ended as INVALID.
        $Script:ViewWant = ''; $Script:ViewPlan = @($(try { Get-MissionViews ([string]$A.mission) } catch { Note "$($Rec.run) the new mission's own view changes could not be read: $($_.Exception.Message)" }))
        Keep-DcsFront -Now; Note "$($Rec.run) mission change: leaving for $($A.mission)"
        Send-MenuNext $Script:MenuFlag ([string]$A.mission) { -not (Get-Process DCS -ErrorAction SilentlyContinue) } { Keep-DcsFront }
        Note "$($Rec.run) mission change: the main menu was up after $(((Get-Date) - $sent).TotalSeconds.ToString('0.0')) s, the new mission is asked for"
      } else { Do-Action $RunDir $Rec ([pscustomobject]@{ do = 'orbit'; label = "restart $($A.label)$(if (-not $hasKey) { ' (once=, the extension has no restart key)' })"; cmd = $cmd }) }
      $limit = $(if ($A.timeoutSec) { [double]$A.timeoutSec } else { 90 }); $fl = $null
      while (((Get-Date) - $sent).TotalSeconds -lt $limit) {
        if (-not (Get-Process DCS -ErrorAction SilentlyContinue)) { throw 'DCS is gone during the restart' }
        $fl = Get-FlyLine -After $sent; if ($fl) { break }; Start-Sleep -Milliseconds 500
      }
      $said = @(((Read-Shared $DcsLog) -split "`n") | Select-String 'rig autostart: ' | Select-Object -Last 3 | ForEach-Object { ($_.Line -replace '^.*rig autostart: ', '').Trim() })
      if (-not $fl) { throw "restart: no new FLY within $limit s (hook: $($said -join ' | '))" }
      # awake and FOCUSED as after the first FLY, judged on the perf lines written AFTER the new FLY
      $tg = Get-Date; $aw = $null; $awLimit = $(if ($A.awakeSec) { [double]$A.awakeSec } else { 30 })
      while (((Get-Date) - $tg).TotalSeconds -lt $awLimit) { $aw = Get-AwakeState ([datetime]$Rec.started) $fl.At; if ($aw.ok) { break }; Start-Sleep 2 }
      $leg = $done + 2
      $Rec['legs'] = @(@($Rec['legs']).Where({ $_ })) + @([ordered]@{ leg = $leg; label = [string]$A.label; sent = $sent.ToString('o'); fly = $fl.At.ToString('o'); by = $fl.By; gapSec = [Math]::Round(($fl.At - $sent).TotalSeconds, 1); awake = $aw.ok; awakeWhy = $aw.why; via = $(if ($A.mission) { "mission $(Split-Path $A.mission -Leaf)" } elseif ($hasKey) { 'restart=1' } else { 'once=iCommandMissionRestart' }) })
      if (-not $aw.ok) { throw "restart: not awake / FOCUSED $awLimit s after the new FLY ($($aw.why); source: $($aw.source))" }
      $Script:LegFly = $fl.At; $Script:Leg = $leg
      $f = Join-Path $RunDir 'marks.tsv'; if (-not (Test-Path -LiteralPath $f)) { [IO.File]::WriteAllText($f, "time`tqpc`tlabel`n") }
      $qpcFly = [Diagnostics.Stopwatch]::GetTimestamp() - [long](((Get-Date) - $fl.At).TotalSeconds * [Diagnostics.Stopwatch]::Frequency)
      [IO.File]::AppendAllText($f, ("{0}`t{1}`t{2}`n" -f $fl.At.ToString('o'), $qpcFly, "leg $leg FLY ($($A.label))"))
      Note "$($Rec.run) restart: leg $leg flying since $($fl.At.ToString('HH:mm:ss.fff')) ($($fl.By)), gap $(($fl.At - $sent).TotalSeconds.ToString('0.0')) s; awake $($aw.fps) fps; hook: $($said -join ' | ')"
      if ($A.view -ne 'none') { Do-Action $RunDir $Rec ([pscustomobject]@{ do = 'orbit'; label = "leg $leg view"; cmd = [pscustomobject]@{ view = $(if ($A.view) { [string]$A.view } else { 'cockpit' }); mode = 'off' } }) }
      Keep-DcsFront -Now   # keepDcsFront: after each mission restart
    }
    'wait' {   # ground (2026-12-03): { seconds } a pause inside a sequential schedule (block durations that survive a
      # suite running longer than planned: the next actions keep their spacing instead of firing at once)
      $tw = [Diagnostics.Stopwatch]::StartNew()
      while ($tw.Elapsed.TotalSeconds -lt [double]$A.seconds) { if (-not (Get-Process DCS -ErrorAction SilentlyContinue)) { throw 'DCS is gone during a wait' }; Assert-NotFrozen $Rec; Assert-View $Rec; Keep-DcsFront; Start-Sleep -Milliseconds 500 }   # I3; keepDcsFront every 5 s
    }
    'sidescript' {   # ground (2026-12-03): a measure-only script in the background (pwsh, below normal, hidden), output in the
      # run folder: { script, name, seconds, args: { Key: value } } -> pwsh -File <script> -Out <run>\<name> -Seconds <s> -Key value
      # (perf-ground-2026-12-03\session	ools\gpu-engine-sampler.ps1: PDH 'GPU Engine' per process). Not waited for.
      $out = Join-Path $RunDir ([string]$A.name)
      $al = @('-NoProfile', '-File', ('"' + [string]$A.script + '"'), '-Out', ('"' + $out + '"'), '-Seconds', [string][int]$A.seconds)
      if ($A.args) { foreach ($p in $A.args.PSObject.Properties) { $al += @("-$($p.Name)", ('"' + [string]$p.Value + '"')) } }
      $sp = Start-Process pwsh -ArgumentList $al -WindowStyle Hidden -PassThru
      try { $sp.PriorityClass = 'BelowNormal' } catch {}
      Note "$($Rec.run) side script $($A.name) started pid $($sp.Id) for $($A.seconds) s: $($A.script) -> $out"
    }
    'mark' {   # fv: a line in <run>\marks.tsv with the local time and the QPC (the capture layer's clock)
      Assert-View $Rec -Now   # no window starts on a wrong view
      $f = Join-Path $RunDir 'marks.tsv'; if (-not (Test-Path -LiteralPath $f)) { [IO.File]::WriteAllText($f, "time`tqpc`tlabel`n") }
      [IO.File]::AppendAllText($f, ("{0}`t{1}`t{2}`n" -f (Get-Date).ToString('o'), [Diagnostics.Stopwatch]::GetTimestamp(), [string]$A.label))
      Note "$($Rec.run) mark: $($A.label)"
    }
    'startcheck' {   # TEST-METHOD #5: { item } at the end of two marks of 20 s ('check 1', 'check 2'), 2-3 min into the start: nobody at the PC, none
      # of our compilers or tests running, then the 'watchdog' with start_check.py (DCS in front, the regime, each instrument read, the A/A). Wrong =
      # the arm ends here, INVALID; fly-night-1215.ps1 flies it once more, then the next question.
      $ui = [Rig.S]::UserIdleSec(); if ($ui -lt 40) { throw "watchdog ABORT (INVALID): start check: user input $([int]$ui) s ago" }
      Do-Action $RunDir $Rec ([pscustomobject]@{ do = 'watchdog'; item = $A.item; reader = $A.reader; minFps = $A.minFps })
    }
    'watchdog' {   # r9c (pilot 2026-12-09: no long flight that ends with no result): the item's reader in --early mode on a
      # snapshot of the start so far: { reader: <readout_*.py>, item: <name>, minFps: <n>, plan: <path>, exportEtw: <etwcap.ps1> }.
      # <run>\early = the live DcsQvCull.log / dcs.log / OFXR flight logs / Cheeky logs / Quad Views logs + the run folder's
      # small files + a mark "early-now" (closes the running block). Reader exit 3 = ABORT: the arm stops here (the cleanup
      # closes DCS), run.json error "watchdog ABORT (INVALID): <reason>", the read-out says INVALID (watchdog: ...). Any other
      # exit (0 OK, 4 a reader error, a missing python) lets the start go on, with a note. Measurement-only: nothing switched.
      Assert-PcFree
      $ed = Join-Path $RunDir 'early'
      if (Test-Path -LiteralPath $ed) { Remove-Item -LiteralPath $ed -Recurse -Force -ErrorAction SilentlyContinue }
      New-Item -ItemType Directory -Force $ed | Out-Null
      $cpS = { param($src, $dst) try { $fs = [IO.File]::Open($src, 'Open', 'Read', 'ReadWrite,Delete'); try { $o = [IO.File]::Create($dst); try { $fs.CopyTo($o) } finally { $o.Dispose() } } finally { $fs.Dispose() } } catch { } }
      if ($A.exportEtw) {   # issue34: the ETW captures of this start, exported now (both are taken; the start's measurements are over)
        foreach ($d in @(Get-ChildItem -LiteralPath $RunDir -Directory -Filter 'etw-*' -ErrorAction SilentlyContinue)) {
          if (-not (Test-Path -LiteralPath (Join-Path $d.FullName 'dump.txt'))) { & pwsh -NoProfile -File ([string]$A.exportEtw) -ExportOnly $d.FullName *>&1 | Out-Null; Note "$($Rec.run) watchdog: exported $($d.Name) (exit $LASTEXITCODE)" }
        }
      }
      Get-ChildItem -LiteralPath $RunDir -File -ErrorAction SilentlyContinue | Where-Object { $_.Length -lt 64MB } | ForEach-Object { & $cpS $_.FullName (Join-Path $ed $_.Name) }
      $t0 = [datetime]$Rec.started
      if ((Test-Path -LiteralPath $QvLog) -and (Get-Item -LiteralPath $QvLog).LastWriteTime -gt $t0) { & $cpS $QvLog (Join-Path $ed 'DcsQvCull.log') }   # 2026-12-09 (review 1, item 22): an older flight's module log is not this start's
      & $cpS $DcsLog (Join-Path $ed 'dcs.log')
      foreach ($x in @(Get-ChildItem -LiteralPath (Join-Path $copy 'ofxr') -Filter 'ofxr-bridge-flight-*.log' -File -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $t0 })) { & $cpS $x.FullName (Join-Path $ed $x.Name) }
      $ck = @()
      $cl = [regex]::Match((Read-Shared $DcsLog), 'Command line: "([^"]+)\\DCS\.exe"')
      if ($cl.Success) { $bin = $cl.Groups[1].Value; $ck += @(Get-ChildItem -LiteralPath (Join-Path $bin 'CheekyFoveatedDLSS') -Filter 'CheekyFoveatedDLSS*.log' -File -ErrorAction SilentlyContinue) }
      $ck += @(Get-ChildItem -LiteralPath $env:TEMP -Filter 'CheekyOpenXR-*.log' -File -ErrorAction SilentlyContinue)
      $ck = @($ck | Where-Object { $_ -and ($_.LastWriteTime -gt $t0 -or $_.Name -like 'CheekyFoveatedDLSS-*') })   # 2026-12-09: an appended, still-open log keeps an old LastWriteTime; readers cut Cheeky lines to the start by time
      if ($ck.Count) { New-Item -ItemType Directory -Force (Join-Path $ed 'cheeky') | Out-Null; foreach ($x in $ck) { & $cpS $x.FullName (Join-Path $ed "cheeky\$($x.Name)") } }
      foreach ($q in @(Get-ChildItem $env:LOCALAPPDATA -Filter '*quad*views*' -Directory -ErrorAction SilentlyContinue)) { Get-ChildItem $q.FullName -Filter *.log -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $t0 } | ForEach-Object { & $cpS $_.FullName (Join-Path $ed ('qv_' + $_.Name)) } }
      $mf = Join-Path $ed 'marks.tsv'; if (-not (Test-Path -LiteralPath $mf)) { [IO.File]::WriteAllText($mf, "time`tqpc`tlabel`n") }
      [IO.File]::AppendAllText($mf, ("{0}`t{1}`t{2}`n" -f (Get-Date).ToString('o'), [Diagnostics.Stopwatch]::GetTimestamp(), 'early-now'))
      $pa = @('-3', '-I', [string]$A.reader, '--early', '--arm', $ed, '--item', [string]$A.item, '--arm-name', [string]$Rec.arm)
      if ($A.minFps) { $pa += @('--min-fps', [string]$A.minFps) }
      if ($A.plan) { $pa += @('--plan', [string]$A.plan) }
      # below normal (DCS keeps the CPU); the watchdog step sits in the settle of the window it follows (dropped by every reader)
      $of = Join-Path $ed 'early-out.txt'; $oe = Join-Path $ed 'early-err.txt'
      $pp = Start-Process py -ArgumentList ($pa | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }) -NoNewWindow -PassThru -RedirectStandardOutput $of -RedirectStandardError $oe
      $null = $pp.Handle; try { $pp.PriorityClass = 'BelowNormal' } catch { }
      if (-not $pp.WaitForExit(120000)) { try { $pp.Kill() } catch { }; Note "$($Rec.run) watchdog: the reader did not finish in 120 s (no abort)" }
      $code = $(try { $pp.ExitCode } catch { -1 }); if ($null -eq $code) { $code = -1 }
      $o = ((Get-Content -LiteralPath $of -Raw -ErrorAction SilentlyContinue) + (Get-Content -LiteralPath $oe -Raw -ErrorAction SilentlyContinue)).Trim()
      Write-Utf8 (Join-Path $ed 'early.txt') "exit $code`n$o`n"
      $Rec['watchdog'] = [ordered]@{ at = (Get-Date).ToString('o'); exit = $code; out = $o.Substring(0, [Math]::Min(600, $o.Length)) }
      Note "$($Rec.run) watchdog ($($A.item)): exit $code $o"
      if ($code -eq 3) {
        $why = [string](($o -replace '(?s)^.*?EARLY ABORT:\s*', '') -split "`n" | Select-Object -First 1)
        # 2026-12-16 (starthold): "endOn" = how a reason begins that is an answer, not a fault: the schedule ends here and DCS is closed the normal
        # way (Stop-RigFlight), so the exit can be judged; run.json endedBy = the reason, no error. Without endOn, or for any other reason, as before.
        if ($A.endOn -and $why.StartsWith([string]$A.endOn, [StringComparison]::Ordinal)) { $Rec['endedBy'] = $why.Trim(); Note "$($Rec.run) the schedule ends here, as planned: $why" }
        else { throw "watchdog ABORT (INVALID): $why" }
      }
    }
    'devini' {   # short3: one key of the developer ini (outside Saved Games; the module hot-reloads it): { path, section, key, value }
      Edit-IniFile ([string]$A.path) ([string]$A.section) ([pscustomobject]@{ ([string]$A.key) = [string]$A.value })
      Note "$($Rec.run) developer ini: [$($A.section)] $($A.key)=$($A.value) written"
      if ($A.settle) { Start-Sleep ([int]$A.settle) }
    }
    'key' { Focus-Dcs | Out-Null; Key-Tap ([byte]$A.vk) ([byte[]]@($A.mods | Where-Object { $_ })) }
    'shot' {
      $png = Join-Path $RunDir "$($A.name).png"; $so = Shot-Dcs $png; Note "$($Rec.run) shot: $so"
      if ($A.require -eq 'hud') {      # the bright-symbology test on DCS's own window: no HUD in view = no point in flying on
        $o = & py (Join-Path $Rig 'hudfind.py') --png $png --out (Join-Path $RunDir "$($A.name)-hud.png") 2>&1 | Out-String; $code = $LASTEXITCODE
        Note "$($Rec.run) HUD in view ($($A.name).png): exit $code $($o.Trim())"; $Rec.hudInView = ($code -eq 0)
        if ($code -ne 0) { throw "HUD not in view (picture: $png). Tracking: $(Slam)" }
      }
    }
    'mouse-move' { Focus-Dcs | Out-Null; $c = Get-DcsClient; [Rig.S]::SetCursorPos($c.X + [int]($A.x * $c.W), $c.Y + [int]($A.y * $c.Ht)) | Out-Null; [Rig.S]::mouse_event(1, 1, 0, 0, [UIntPtr]::Zero) }
    'mouse-circle' {   # a circle inside DCS's window (fractions of the client area), so the cursor stays inside the focus image
      Focus-Dcs | Out-Null; $c = Get-DcsClient; $cx = $c.X + $c.W * $(if ($null -ne $A.cx) { $A.cx } else { 0.5 }); $cy = $c.Y + $c.Ht * $(if ($null -ne $A.cy) { $A.cy } else { 0.5 }); $rad = [double]$(if ($A.radiusPx) { $A.radiusPx } else { 100 }); $per = [double]$(if ($A.periodMs) { $A.periodMs } else { 4000 })
      $sw = [Diagnostics.Stopwatch]::StartNew(); $px = $null
      while ($sw.Elapsed.TotalSeconds -lt [double]$A.seconds) {
        $ang = 2 * [Math]::PI * $sw.Elapsed.TotalMilliseconds / $per; $x = [int]($cx + $rad * [Math]::Cos($ang)); $y = [int]($cy + $rad * [Math]::Sin($ang))
        [Rig.S]::SetCursorPos($x, $y) | Out-Null
        if ($null -ne $px) { [Rig.S]::mouse_event(1, ($x - $px), ($y - $py), 0, [UIntPtr]::Zero); [Rig.S]::SetCursorPos($x, $y) | Out-Null }   # relative motion too: DCS reads raw input
        $px = $x; $py = $y; Start-Sleep -Milliseconds 8
      }
    }
    'gaze-alternate' {   # debug_simulate_tracking: gaze = normalize(cx/1000 - 0.5, 0.5 - cy/1000, -0.35) of the OS cursor (desktop pixels)
      $t = [Math]::Tan([double]$A.deg * [Math]::PI / 180); $xa = [int](500 - 350 * $t); $xb = [int](500 + 350 * $t); $y = [int](500 - 350 * [Math]::Tan([double]$(if ($A.pitchDeg) { $A.pitchDeg } else { 0 }) * [Math]::PI / 180))
      $steps = [int]$(if ($A.steps) { $A.steps } else { 3 }); $per = [int]$(if ($A.periodMs) { $A.periodMs } else { 700 }); $sw = [Diagnostics.Stopwatch]::StartNew(); $side = $false; $at = $xa
      [Rig.S]::SetCursorPos($xa, $y) | Out-Null
      while ($sw.Elapsed.TotalSeconds -lt [double]$A.seconds) {
        Start-Sleep -Milliseconds $per; $to = if ($side) { $xa } else { $xb }; $side = -not $side
        for ($i = 1; $i -le $steps; $i++) { [Rig.S]::SetCursorPos([int]($at + ($to - $at) * $i / $steps), $y) | Out-Null; if ($i -lt $steps) { Start-Sleep -Milliseconds 10 } }
        $at = $to
      }
      [Rig.S]::SetCursorPos(500, 500) | Out-Null
    }
    default { Note "$($Rec.run) unknown action '$($A.do)' skipped" }
  }
}
# 2026-12-10 (cpu-opt): CPU Opt writes DcsCpuOpt.log next to dcs_cpu_opt.dll (cpu-opt\) at its init and every 30 s. The app
# lists it as a runtime log of that file, so the restore after the arm deletes it: copied (read only) into the arm folder,
# with DcsCpuOpt.copy.json (the fields readout_verify2933.py reads). Absent = CPU Opt never started in this DCS.
# cpuopt2 (2026-12-10, terrproof 0956 / 1013 aborts): called by Stop-RigFlight AND by every arm's cleanup (an aborted arm
# skips Stop-RigFlight; the cleanup calls it only when this arm has no DcsCpuOpt.copy.json yet), so every arm end keeps it.
function Save-CpuOptLog([string]$RunDir, $Rec, [string]$By) {
  $t0 = [datetime]$Rec.started
  $cpuLog = Join-Path (Split-Path $QvLog -Parent) 'cpu-opt\DcsCpuOpt.log'
  $cpuMeta = [ordered]@{ source = $cpuLog; started = $t0.ToString('s'); by = $By }
  if (Test-Path -LiteralPath $cpuLog) {
    $ci = Get-Item -LiteralPath $cpuLog
    $dst = Join-Path $RunDir 'DcsCpuOpt.log'
    try { Copy-Item -LiteralPath $cpuLog -Destination $dst -Force -ErrorAction Stop } catch { try { Write-Utf8 $dst (Read-Shared $cpuLog) } catch { $cpuMeta.why = "copy failed: $($_.Exception.Message)" } }   # still open: a shared read
    $cpuMeta.lastWrite = $ci.LastWriteTime.ToString('s'); $cpuMeta.sizeAfter = $ci.Length; $cpuMeta.writtenThisStart = $ci.LastWriteTime -gt $t0
    $initN = @(Select-String -LiteralPath $cpuLog -Pattern '^event=init ' -ErrorAction SilentlyContinue).Count
    Note "$($Rec.run) CPU Opt log kept ($By): DcsCpuOpt.log $($ci.Length) bytes, last write $($cpuMeta.lastWrite) (written this start: $($cpuMeta.writtenThisStart); init lines $initN)"
  } else {
    $cpuMeta.why = "$cpuLog absent at the arm end ($By): CPU Opt did not start in this DCS (not deployed, or never loaded)"; $cpuMeta.writtenThisStart = $false
    Note "$($Rec.run) CPU Opt log ABSENT at the arm end ($By): $cpuLog (cpu-opt\ holds: $(@(Get-ChildItem -LiteralPath (Split-Path $cpuLog -Parent) -File -ErrorAction SilentlyContinue | ForEach-Object Name) -join ', '))"
  }
  $Rec['cpuOptLog'] = [pscustomobject]$cpuMeta
  [IO.File]::WriteAllText((Join-Path $RunDir 'DcsCpuOpt.copy.json'), ([pscustomobject]$cpuMeta | ConvertTo-Json), (New-Object Text.UTF8Encoding($false)))
}
function Stop-RigFlight([string]$RunDir, $Rec, [string]$CopyDir) {
  Stop-FgSampler; Stop-SafetySampler; Stop-LoadSampler
  if ($Rec.autostartFlag) { Remove-Item -LiteralPath $Rec.autostartFlag -Force -ErrorAction SilentlyContinue }
  $t0 = [datetime]$Rec.started
  $p = Get-Process DCS -ErrorAction SilentlyContinue | Select-Object -First 1
  if ($p) { try { $null = $p.Handle } catch {} }   # 2026-12-09: open the handle before the exit, else ExitCode is empty
  if ($p) { Read-DcsAffinity $p 'atClose' $Rec }
  if ($p) { $Rec['closeStarted'] = (Get-Date).ToString('o'); Note "$($Rec.run) closing DCS (rig close starts)" }   # 2026-12-09 (review 1, item 3): exitrule measures the hang from here, not from the last mark
  if ($p) { Request-DcsClose $p; if (-not $p.WaitForExit(90000)) { Note "$($Rec.run) DCS did not close in 90 s: killed"; $Rec['exitKilled'] = $true; $p | Stop-Process -Force -Confirm:$false; try { $p.WaitForExit(15000) | Out-Null } catch { } } else { $Rec['exitKilled'] = $false; Note "$($Rec.run) DCS closed normally" }
  Stop-StallWatch   # only now: it also covers DCS's end
    # block 3 (2026-12-08): the exit code and the "killed" flag in run.json (exitcheck reads them)
    try { $Rec['exitCode'] = $p.ExitCode; Note "$($Rec.run) DCS exit code $($p.ExitCode)$(if ($Rec['exitKilled']) { ' (killed by the rig)' })" } catch { $Rec['exitCode'] = $null; Note "$($Rec.run) DCS exit code not readable ($($_.Exception.Message))" }
  } else { Note "$($Rec.run) DCS was not running at stop"; $Rec['stopError'] = 'not running at stop' }   # rig audit M2
  Start-Sleep 8
  Copy-Item -LiteralPath $QvLog -Destination (Join-Path $RunDir 'DcsQvCull.log') -Force -ErrorAction SilentlyContinue
  $modDir = Split-Path $QvLog -Parent; $md = Join-Path $RunDir 'module'; New-Item -ItemType Directory -Force $md | Out-Null   # final-flights: reports and side files before the restore removes them
  Get-ChildItem -LiteralPath $modDir -File -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^(report_.*|profile_.*|.*\.csv|.*\.prev\.log|DcsQvCullPrefetch\.log|three_views.*|water_.*|early_.*)$' -and $_.LastWriteTime -gt $t0 } | Copy-Item -Destination $md -Force
  Get-ChildItem -LiteralPath $md -File | ForEach-Object { Note "$($Rec.run) module file kept: $($_.Name) $($_.Length) bytes" }
  Save-CpuOptLog $RunDir $Rec 'rig before the restore'
  # fg-diag: the module's motion dumps of this flight (written by the module for this test) moved into the run folder
  foreach ($cm in @(Get-ChildItem -LiteralPath $modDir -Directory -Recurse -Filter 'cockpit_motion' -ErrorAction SilentlyContinue)) {
    $files = @(Get-ChildItem -LiteralPath $cm.FullName -File -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $t0 })
    if ($files.Count) { $ed = Join-Path $RunDir 'engine-dump'; New-Item -ItemType Directory -Force $ed | Out-Null; $files | Move-Item -Destination $ed -Force
      Note "$($Rec.run) engine motion dump: $($files.Count) files moved from $($cm.FullName) to $ed" }
  }
  $crash = @(Get-ChildItem -LiteralPath (Join-Path $SavedGamesDcs 'Logs') -Filter 'dcs.*.crash' -File -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $t0 })   # validation-08 (dev/0.7)
  if ($crash.Count) { $Rec['crash'] = $crash[0].Name; Note "$($Rec.run) DCS CRASH file written during this flight: $($crash[0].Name)" }
  if ($Script:LoopJob) { $Script:LoopJob | Wait-Job -Timeout 20 | Out-Null; Receive-Job $Script:LoopJob -ErrorAction SilentlyContinue | ForEach-Object { Note "$($Rec.run) loopback: $_" }; Remove-Job $Script:LoopJob -Force -ErrorAction SilentlyContinue; $Script:LoopJob = $null }
  Copy-Item -LiteralPath $DcsLog -Destination (Join-Path $RunDir 'dcs.log') -Force -ErrorAction SilentlyContinue
  # 2026-12-08: DCS can crash on exit after the window closed (NGX shutdown); WaitForExit alone said 'closed normally'.
  # A clean exit ends dcs.log with '=== Log closed.'; anything else is an exit crash (the dcs.log-*.zip is written on every exit).
  $dlTail = @(Get-Content -LiteralPath (Join-Path $RunDir 'dcs.log') -Tail 3 -ErrorAction SilentlyContinue | Where-Object { $_.Trim() })
  if ($dlTail.Count -and $dlTail[-1] -notmatch '=== Log closed') { $Rec['exitCrash'] = $true; Note "$($Rec.run) DCS EXIT NOT CLEAN: dcs.log ends without '=== Log closed.' (last line: $($dlTail[-1].Substring(0, [Math]::Min(140, $dlTail[-1].Length))))" }
  elseif ($dlTail.Count) { $Rec['exitCrash'] = $false; Note "$($Rec.run) DCS exit clean (dcs.log closed)" }
  # app/rig hygiene (2026-12-07): Cheeky's own logs of this flight (prewarm, exposure lines), copied before the restore
  # removes the bin ones: bin\CheekyFoveatedDLSS-Loader.log, bin\CheekyFoveatedDLSS\CheekyFoveatedDLSS*.log (-Standalone,
  # -Host, their .prev, the trace log when present), %TEMP%\CheekyOpenXR-<pid>-*.log, %TEMP%\CheekyFoveatedDLSS_crash*.log.
  # Only files Cheeky already writes and that changed during this flight; no logging is switched on. -> <run>\cheeky\
  try {
    $ck = @()
    $cl = Select-String -LiteralPath (Join-Path $RunDir 'dcs.log') -Pattern 'Command line: "([^"]+)\\DCS\.exe"' -List -ErrorAction SilentlyContinue
    if ($cl) {
      $bin = $cl.Matches[0].Groups[1].Value
      $ck += @(Get-Item -LiteralPath (Join-Path $bin 'CheekyFoveatedDLSS-Loader.log') -ErrorAction SilentlyContinue)
      $ck += @(Get-ChildItem -LiteralPath (Join-Path $bin 'CheekyFoveatedDLSS') -Filter 'CheekyFoveatedDLSS*.log' -File -ErrorAction SilentlyContinue)
    } else { Note "$($Rec.run) Cheeky logs: no DCS command line in dcs.log, bin logs not looked for" }
    $ck += @(Get-ChildItem -LiteralPath $env:TEMP -Filter 'CheekyOpenXR-*.log' -File -ErrorAction SilentlyContinue)
    $ck += @(Get-ChildItem -LiteralPath $env:TEMP -Filter 'CheekyFoveatedDLSS_crash*.log' -File -ErrorAction SilentlyContinue)
    $ck = @($ck | Where-Object { $_ -and ($_.LastWriteTime -gt $t0 -or $_.Name -like 'CheekyFoveatedDLSS-*') })   # 2026-12-09: an appended, still-open log keeps an old LastWriteTime; readers cut Cheeky lines to the start by time
    if ($ck.Count) {
      $cd = Join-Path $RunDir 'cheeky'; New-Item -ItemType Directory -Force $cd | Out-Null
      foreach ($x in $ck) { Copy-Item -LiteralPath $x.FullName -Destination (Join-Path $cd $x.Name) -Force }
      Note "$($Rec.run) Cheeky logs copied to cheeky\: $(($ck | ForEach-Object { "$($_.Name) $($_.Length)" }) -join ', ')"
    } else { Note "$($Rec.run) Cheeky logs: none written during this flight" }
  } catch { Note "$($Rec.run) Cheeky logs: copy failed ($($_.Exception.Message))" }
  # noqv3 (2026-12-09): only Quad Views logs written during this flight (Quad Views off: an older flight's log is not this arm's)
  foreach ($q in @(Get-ChildItem $env:LOCALAPPDATA -Filter '*quad*views*' -Directory -ErrorAction SilentlyContinue)) { Get-ChildItem $q.FullName -Filter *.log -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $t0 } | ForEach-Object { Copy-Item $_.FullName (Join-Path $RunDir ('qv_' + $_.Name)) -Force } }
  Get-ChildItem (Join-Path $env:LOCALAPPDATA 'Pimax\runtime\pvr_srv_log_*.txt') -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1 | ForEach-Object { Copy-Item $_.FullName (Join-Path $RunDir 'pvr_srv_log.txt') -Force }
  $ofxr = Join-Path $CopyDir 'ofxr'
  foreach ($x in @(Get-ChildItem -LiteralPath $ofxr -Filter 'ofxr-bridge-flight-*.log' -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $t0 })) { Move-Item -LiteralPath $x.FullName -Destination (Join-Path $RunDir $x.Name) -Force; Note "$($Rec.run) flight log $($x.Name) $($x.Length) bytes moved to the run folder" }
  $extra = @(Get-ChildItem -LiteralPath $ofxr -File -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^(cursor-capture-|hud-).*\.(bmp|txt)$' })
  if ($extra.Count) { $d = Join-Path $RunDir 'ofxr-captures'; New-Item -ItemType Directory -Force $d | Out-Null; $extra | Move-Item -Destination $d -Force; Note "$($Rec.run) $($extra.Count) OFXR capture files moved to ofxr-captures" }
}
function Flight([string]$RunName, $ScBase, $ArmDef, [bool]$Option) {
  # the arm's own ofxr / diagnostics / quadviews keys go on top of the scenario's
  $Sc = $ScBase | ConvertTo-Json -Depth 10 | ConvertFrom-Json
  foreach ($sec in 'ofxr', 'diagnostics', 'quadviews', 'tapEnv', 'cheekyIni') { if ($ArmDef.$sec) { if (-not $Sc.$sec) { $Sc | Add-Member -NotePropertyName $sec -NotePropertyValue ([pscustomobject]@{}) -Force }; foreach ($p in $ArmDef.$sec.PSObject.Properties) { $Sc.$sec | Add-Member -NotePropertyName $p.Name -NotePropertyValue $p.Value -Force } } }
  if ($ArmDef.schedule) { $Sc.schedule = $ArmDef.schedule }; if ($null -ne $ArmDef.seconds) { $Sc.seconds = $ArmDef.seconds }
  if ($ArmDef.mission) { $Sc.mission = $ArmDef.mission }   # final-flights: a mission per arm
  if ($null -ne $ArmDef.envRemove) { $Sc | Add-Member -NotePropertyName envRemove -NotePropertyValue @($ArmDef.envRemove) -Force }   # vxr-pivot: the arm's list replaces the scenario's
  if ($ArmDef.engineIniPre) {   # ground (2026-12-03): the arm's creation-time developer-ini keys on top of the scenario's
    if (-not $Sc.engineIniPre) { $Sc | Add-Member -NotePropertyName engineIniPre -NotePropertyValue ([pscustomobject]@{}) -Force }
    foreach ($sec in $ArmDef.engineIniPre.PSObject.Properties) {
      if (-not $Sc.engineIniPre.($sec.Name)) { $Sc.engineIniPre | Add-Member -NotePropertyName $sec.Name -NotePropertyValue ([pscustomobject]@{}) -Force }
      foreach ($p in $sec.Value.PSObject.Properties) { $Sc.engineIniPre.($sec.Name) | Add-Member -NotePropertyName $p.Name -NotePropertyValue $p.Value -Force }
    }
  }
  if ($null -ne $ArmDef.layerInsert) { $Sc | Add-Member -NotePropertyName layerInsert -NotePropertyValue @($ArmDef.layerInsert) -Force }   # vxr-pivot: likewise
  # an arm's "tracked" block (schedule, quadviews, ofxr) replaces / tops the above when the headset is tracked at this moment
  # (slam warning flags 0: pose pitched on the stand, the cockpit lower in the view) (B2 round, 2026-11-16)
  $trackedNow = -not ((Slam) -match 'slam warning flags: 1')
  if ($trackedNow -and $ArmDef.tracked) {
    if ($ArmDef.tracked.schedule) { $Sc.schedule = $ArmDef.tracked.schedule }
    foreach ($sec in 'ofxr', 'quadviews') { if ($ArmDef.tracked.$sec) { if (-not $Sc.$sec) { $Sc | Add-Member -NotePropertyName $sec -NotePropertyValue ([pscustomobject]@{}) -Force }; foreach ($p in $ArmDef.tracked.$sec.PSObject.Properties) { $Sc.$sec | Add-Member -NotePropertyName $p.Name -NotePropertyValue $p.Value -Force } } }
  }
  Note "$RunName pose before the launch: $(if ($trackedNow) { 'tracked' } else { 'untracked' })$(if ($ArmDef.tracked) { ' (the arm has a tracked variant)' })"
  $run = Join-Path $Runs $RunName; New-Item -ItemType Directory -Force $run | Out-Null
  $rec = [ordered]@{ run = $RunName; scenario = $Sc.name; arm = $ArmDef.name; option = $Option; composedWidth = 5424; hudInView = $null; poseAtBriefing = $null; flyButtonSeen = $null; ofxrInstalledSha256 = $null; ofxrFlownSha256 = $null; ofxrFlownFrom = $null; stretches = @(); pid = $null; started = $null; layers = $null; briefing = $null; fly = $null; flyConfirmed = $false; window = $null; captures = @(); applied = $null }
  $rec.scOfxr = $Sc.ofxr; $rec.scDiag = $Sc.diagnostics; $rec.scQuad = $Sc.quadviews   # final-flights: liveapply re-applies them in the copy
  $rec.simGaze = [bool]$Sc.simGaze   # fv
  $rec['dcsAffinityAsked'] = [string]$ArmDef.dcsAffinity
  # validation-08 round 2: per arm, the foreground sampler for the whole flight and the one allowed foreground request
  $Script:KeepFg = [bool]$ArmDef.keepForegroundSampler; $Script:AllowFocusArm = [bool]$ArmDef.allowFocus
  $rec.keepForegroundSampler = $Script:KeepFg; $rec.allowFocus = $Script:AllowFocusArm
  # keepDcsFront: arm key, else scenario key, else -KeepDcsFront
  $Script:KeepFront = [bool]$(if ($null -ne $ArmDef.keepDcsFront) { $ArmDef.keepDcsFront } elseif ($null -ne $Sc.keepDcsFront) { $Sc.keepDcsFront } else { $KeepDcsFront })
  # menuStart: arm key, else scenario key, else -MenuStart. menuUp: the menu stood free; menuLoadSent: the mission asked for (early.py, menu_start, reads them)
  $rec.menuStart = [bool]$(if ($null -ne $ArmDef.menuStart) { $ArmDef.menuStart } elseif ($null -ne $Sc.menuStart) { $Sc.menuStart } else { $MenuStart })
  $Script:D3D12End = ''; $Script:CleanEnd = $true; $rec.d3d12core = $null; $rec.startBefore = $Script:StartBefore
  $Script:MenuFlag = $null; $rec.menuUp = $null; $rec.menuState = $null; $rec.menuPin = $null; $rec.menuLoadSent = $null
  $Script:FrontRestores = 0; $Script:FrontCheckAt = $null; $Script:CurRun = $RunName
  $Script:ShellAt = $null; $Script:ShellStops = 0; $Script:ShellSaid = $false
  $rec.keepDcsFront = $Script:KeepFront; $rec.fgShare = $null; $rec.frontRestores = 0; $rec.frontGate = $null; $rec.shellHostStops = 0
  if ($Background) { $Script:KeepFront = $false; $rec.keepDcsFront = $false; $rec.background = [ordered]@{ desktop = [Rig.D]::DesktopName(); need = $Sc.background; mute = $null } }
  $rec.rigExt = [string]$(if ($Sc.tapEnv) { $Sc.tapEnv.DCSC_RIG_EXT })   # rig-next: the restart action asks it for the restart key
  $Script:Leg = 1; $Script:LegFly = $null
  $Script:ViewWant = ''; $Script:ViewFile = Join-Path $run 'orbit.tsv'; $Script:ViewLookAt = $null
  $save = { Write-Utf8 (Join-Path $run 'run.json') ($rec | ConvertTo-Json -Depth 6) }
  try {
    # profile = the user's backup draft + scenario overrides + arm overrides + the option
    $prof = (Get-Content -LiteralPath (Join-Path $Backup 'draft.json') -Raw | ConvertFrom-Json).profile
    foreach ($set in @($Sc.profileOverrides, $ArmDef.profileOverrides)) { if ($set) { foreach ($p in $set.PSObject.Properties) { $prof | Add-Member -NotePropertyName $p.Name -NotePropertyValue $p.Value -Force } } }
    # vram-tools (2026-12-07, VRAM audit item A): the frame-generation mode. Before, frameGenFoveated was always the
    # flight's option, and most scenarios fly only the "off" twin: rig flights ran normal FG (+2-2.5 GB of VRAM) while
    # the pilot flies foveated FG. Now "fgMode" (arm, else scenario): "pilot" = the backup draft's own value (the
    # pilot's), "foveated", "normal", or "option" = the old rule (option ON = foveated, the twin = normal). Default:
    # "option" when this run flies both an ON and an OFF flight of the arm (an A/B of the option), else "pilot".
    # A profileOverrides.frameGenFoveated in the scenario or arm wins over every mode.
    $fgMode = [string]$(if ($ArmDef.fgMode) { $ArmDef.fgMode } elseif ($Sc.fgMode) { $Sc.fgMode } elseif ($Script:OptionAB) { 'option' } else { 'pilot' })
    $fixed = @($Sc.profileOverrides, $ArmDef.profileOverrides | Where-Object { $_ -and $null -ne $_.frameGenFoveated })
    $fov = switch ($fgMode) { 'option' { $Option } 'foveated' { $true } 'normal' { $false } 'pilot' { [bool]$prof.frameGenFoveated } default { throw "fgMode '$fgMode': pilot, foveated, normal or option" } }
    if ($fixed.Count) { $fov = [bool]$fixed[-1].frameGenFoveated; $fgMode = 'profileOverrides' }
    $prof | Add-Member -NotePropertyName frameGenFoveated -NotePropertyValue $fov -Force
    $rec.fgMode = $fgMode; $rec.frameGenFoveated = $fov
    Note "$RunName frame generation: $([string]$prof.frameGen), foveated $fov (fgMode $fgMode)"
    $pf = Join-Path $run 'profile.json'; Write-Utf8 $pf ($prof | ConvertTo-Json -Depth 8)
    $t0 = Get-Date; while ((Get-Process DcsVr.Cli -ErrorAction SilentlyContinue) -and ((Get-Date) - $t0).TotalSeconds -lt 90) { Start-Sleep 2 }   # the boost helper of a flight before ends by itself
    $a = Apply-Profile $pf "$($Sc.name) / $RunName"; $rec.applied = "$($a.Id) by $($a.App)"
    $copy = New-RigCopy $run $Sc $(if ($Option) { $OfxrLayerOn } else { $OfxrLayerTwin }) $rec
    $Script:EngineDevIni = $null
    if ($Sc.engineDevIni) {   # fg-diag: the developer ini = the deployed one as this apply wrote it, [Dev] paths emptied, no dump
      $dep = Join-Path $SavedGamesDcs 'Scripts\DcsQvCull\DcsQvCull.ini'; $ei = [string]$Sc.engineDevIni
      $depText = [IO.File]::ReadAllText($dep)
      $named = [regex]::Match($depText, '(?m)^IniPath=(.*)$').Groups[1].Value.Trim()
      # rig audit 2026-12-08 M1: a mismatch fails the arm (before: a warning, and every engineini switch went nowhere)
      if ($named -ine $ei) { throw "the deployed ini's [Dev] IniPath is '$named', not $($ei): the developer ini would not be read (engine keys not switched)" }
      else {
        $bytes = [IO.File]::ReadAllBytes($dep); $utf16 = ($bytes.Length -ge 2 -and $bytes[0] -eq 0xFF -and $bytes[1] -eq 0xFE)
        $t = [regex]::Replace($depText, '(?m)^(PayloadPath|IniPath)=.*$', '$1=')
        [IO.Directory]::CreateDirectory((Split-Path $ei -Parent)) | Out-Null
        if ($utf16) { [IO.File]::WriteAllText($ei, $t, [Text.Encoding]::Unicode) } else { Write-Utf8 $ei $t }
        Edit-IniFile $ei 'Perception' ([pscustomobject]@{ CockpitMotionDump = '0' })
        if ($Sc.engineIniPre) { foreach ($sec in $Sc.engineIniPre.PSObject.Properties) { Edit-IniFile $ei $sec.Name $sec.Value; Note "$RunName developer ini before the start: [$($sec.Name)] $(($sec.Value.PSObject.Properties | ForEach-Object { "$($_.Name)=$($_.Value)" }) -join ', ')" } }   # fg-ghosting: creation-time keys (presets, ForceAutoExposure)
        $Script:EngineDevIni = $ei
        $fm = [regex]::Match($t, '(?m)^CockpitMotionFocus=(\d)').Groups[1].Value
        Note "$RunName developer ini $ei from the deployed one ($($t.Length) chars, CockpitMotionFocus=$(if ($fm) { $fm } else { 'absent' }), dump 0)"
        Copy-Item -LiteralPath $ei -Destination (Join-Path $run 'engine-ini-flown.ini') -Force   # rig audit C1: the developer ini as the flight starts with it
      }
    }
    # I3: the perf interval the frozen rule uses: the scenario's [Log] PerfIntervalSec, else the developer ini's, else the module's default 10 s
    $Script:PerfSec = 10
    $pis = $(if ($Script:EngineDevIni -and $Sc.engineIniPre -and $Sc.engineIniPre.Log) { $Sc.engineIniPre.Log.PerfIntervalSec })
    $iniRead = $(if ($Script:EngineDevIni) { $Script:EngineDevIni } else { Join-Path $SavedGamesDcs 'Scripts\DcsQvCull\DcsQvCull.ini' })
    if (-not $pis -and (Test-Path -LiteralPath $iniRead)) { $pis = [regex]::Match((Read-Shared $iniRead), '(?m)^\s*PerfIntervalSec\s*=\s*(\d+)').Groups[1].Value }
    if ($pis -and [double]$pis -gt 0) { $Script:PerfSec = [double]$pis }
    $rec.perfIntervalSec = $Script:PerfSec
    # block 2 (2026-12-08): "cheekyIni" (scenario or arm): [CheekyFoveatedDLSS] keys of the Cheeky ini this apply deployed
    # (DCS bin\CheekyFoveatedDLSS\CheekyFoveatedDLSS.ini; Cheeky reads it there, once at its init: e.g. DcsTransportWorker,
    # a key the app never writes). The bytes before the edit are written back in this arm's cleanup; a copy of the flown
    # ini is kept in the arm folder. No deployed ini (Cheeky off in the profile) stops the arm.
    # 2026-12-09 review 9: a live cheekyini step needs the arm's cheekyIni (the kept bytes it writes into); without it every
    # step was skipped and the lever never switched (cum_ramp / cum_move). Refuse before DCS starts, as engineini does.
    if (@($Sc.schedule | Where-Object { $_.do -eq 'cheekyini' }).Count -and -not ($Sc.cheekyIni -and @($Sc.cheekyIni.PSObject.Properties).Count)) { throw 'the schedule has cheekyini steps but the arm has no cheekyIni: the Cheeky key could not be switched' }
    if ($Sc.cheekyIni -and @($Sc.cheekyIni.PSObject.Properties).Count) {
      $ce = @(((Read-Shared (Join-Path $State 'originals\baseline.json')) | ConvertFrom-Json).current.entries | Where-Object { (Split-Path ([string]$_.path) -Leaf) -ieq 'CheekyFoveatedDLSS.ini' }) | Select-Object -First 1
      if (-not $ce -or -not (Test-Path -LiteralPath ([string]$ce.path))) { throw 'cheekyIni: the applied profile deployed no CheekyFoveatedDLSS.ini (Cheeky off?)' }
      $Script:CheekyIniRestore = @([string]$ce.path, [IO.File]::ReadAllBytes([string]$ce.path))
      Edit-IniFile ([string]$ce.path) 'CheekyFoveatedDLSS' $Sc.cheekyIni
      Copy-Item -LiteralPath ([string]$ce.path) -Destination (Join-Path $run 'cheeky-ini-flown.ini') -Force
      $rec.cheekyIni = $Sc.cheekyIni
      Note "$RunName deployed Cheeky ini $($ce.path): [CheekyFoveatedDLSS] $(($Sc.cheekyIni.PSObject.Properties | ForEach-Object { "$($_.Name)=$($_.Value)" }) -join ', ') (written back after the flight)"
    }
    $qvc = Join-Path $copy 'quadviews\settings.cfg'; $hasQvCopy = Test-Path -LiteralPath $qvc; $two = $(if ($hasQvCopy) { ((Get-Content $qvc) | Select-String '^dcsvr_two_layers=(\d)' | Select-Object -Last 1) })   # 2026-12-09: no Quad Views folder in stereo items
    # noqv3 (2026-12-09): foveated frame generation is drawn by Quad Views' two layers; with Quad Views off in the profile
    # (stereo items: no quadviews folder) the pilot draft's frameGenFoveated cannot apply: noted, not a stop (the stop is
    # kept for an applied Quad Views that did not write the mode)
    if ($fov -and [string]$prof.frameGen -eq 'Nvidia' -and -not $hasQvCopy) { $rec['foveatedWithoutQv'] = $true; Note "$RunName frame generation foveated in the profile, but the applied profile has no Quad Views (quadviews folder absent): no two layers, the frame-generation layer runs without foveation" }
    elseif ($fov -and [string]$prof.frameGen -eq 'Nvidia' -and (-not $two -or $two.Matches[0].Groups[1].Value -eq '0')) { throw 'the option is on in the profile but the applied settings.cfg has no dcsvr_two_layers: the installed app did not write the mode (wrong version?)' }
    if (-not [IO.Path]::IsPathRooted([string]$Sc.mission) -and -not $MissionDir) { throw "mission '$($Sc.mission)': no mission folder (-MissionDir or DCSC_RIG_MISSIONS)" }
    $mission = if ([IO.Path]::IsPathRooted([string]$Sc.mission)) { [string]$Sc.mission } else { Join-Path $MissionDir ([string]$Sc.mission) }
    $Script:ViewPlan = @($(try { Get-MissionViews $mission } catch { Note "$RunName the mission's own view changes could not be read: $($_.Exception.Message)" }))
    if (-not (Test-Path -LiteralPath $mission)) { throw "mission not found: $mission" }
    # claims audit 2026-12-08: the DCS visibility preset the numbers belong to (Saved Games\DCS\Config\options.lua, read only)
    $ol = Join-Path $SavedGamesDcs 'Config\options.lua'
    $vr = [regex]::Match((Read-Shared $ol), '\[\s*"visibRange"\s*\]\s*=\s*"([^"]*)"').Groups[1].Value
    $rec.visibRange = $(if ($vr) { $vr } else { $null }); $rec.visibRangeFrom = $(if ($vr) { $ol } else { "not found in $ol" })
    Note "$RunName DCS visibRange: $(if ($vr) { $vr } else { "not found in $ol" })"
    # rig audit C1: every ini write from the DCS start to the stop -> live-writes.tsv
    $Script:LiveWrites = Join-Path $run 'live-writes.tsv'; [IO.File]::WriteAllText($Script:LiveWrites, "time`tfile`tsetting`n")
    $Script:NotRespSince = $null; $Script:FrozenCheckAt = $null
    $Script:TapLog = Join-Path $run 'tap\rigtap.log'; $Script:DcsStartAt = $null   # noqv3b: the awake / frozen checks of a flight without the module
    Start-RigFlight $run (Join-Path $copy 'launch.json') $mission $rec; & $save
    if ([string]$Sc.simHeadBase -eq 'origin') {      # validation-08 round 3: a capture layer without the origin mode would put the eye where the headset is
      $tl = Read-Shared (Join-Path $run 'tap\rigtap.log')
      if ($tl -notmatch 'SIMULATED HEAD ON[^\n]*base origin') { throw "the capture layer in $TapDir has no simulated-head base 'origin' (rigtap.log: $((($tl -split "`n") | Select-String 'SIMULATED HEAD ON' | Select-Object -Last 1).Line)): build artifacts\validation-08\capture-layer\build-origin.ps1 and fly with -TapDir its tapbin-origin" }
      Note "$RunName simulated head base: origin (the runtime's head ignored)"
    }
    $flyAt = Start-Fly $run $rec ([bool]$Sc.windowAtOrigin); $Script:LegFly = $flyAt; & $save
    Keep-DcsFront -Now   # keepDcsFront: DCS in front from FLY on
    Note "$RunName flying since $($flyAt.ToString('HH:mm:ss')); tracking $(Slam)"
    # the composed image's width of this flight (the twin's capture plan needs it): the widest swapchain the capture layer logged
    $ws = @([regex]::Matches((Read-Shared (Join-Path $run 'tap\rigtap.log')), 'swapchain #\d+ \S+ (\d+)x(\d+) ') | ForEach-Object { [int]$_.Groups[1].Value }); if ($ws.Count) { $rec.composedWidth = ($ws | Measure-Object -Maximum).Maximum }
    if ($Sc.requireCockpit) { foreach ($act in @($Sc.schedule)) { if ($act.do -eq 'shot' -and $act.name -eq 'cockpit') { $act | Add-Member -NotePropertyName require -NotePropertyValue 'hud' -Force } } }   # no cockpit (HUD) in the picture after the recenter = the flight ends there
    # round 4: before the measurements, the display awake, the session FOCUSED and a perf line >= 20 fps (up to 30 s
    # after FLY); else the arm is aborted. During the schedule: a focus loss, a sleeping display or the last two perf
    # lines under 20 fps abort it too (run.json awake / awakeAbort).
    $Script:MinFps = $(if ($Sc.minFps) { [double]$Sc.minFps } else { 20 })
    $dcsStart = [datetime]$rec.started; $tg = Get-Date; $aw = $null; $Script:DcsStartAt = $dcsStart
    while (((Get-Date) - $tg).TotalSeconds -lt 30) { $aw = Get-AwakeState $dcsStart $flyAt; if ($aw.ok) { break }; Start-Sleep 2 }
    $rec.awake = [ordered]@{ ok = $aw.ok; screen = $aw.screen; focused = $aw.focused; fps = $aw.fps; why = $aw.why; source = $aw.source; afterSec = [Math]::Round(((Get-Date) - $flyAt).TotalSeconds, 1) }; & $save
    if (-not $aw.ok) { throw "headset not awake / session not FOCUSED $([Math]::Round(((Get-Date) - $flyAt).TotalSeconds)) s after FLY ($($aw.why); source: $($aw.source)): arm aborted before its measurements" }
    Note "$RunName awake: display on, session FOCUSED, $($aw.fps) fps (FLY+$($rec.awake.afterSec) s; source: $($aw.source))"
    if ($Script:KeepFront) {
      $fw = Wait-DcsFront; $rec.frontGate = $(if ($fw) { $fw } else { 'open' }); & $save
      if ($fw) { throw "${fw}: arm aborted before its measurements" }
    }
    # rig-next (final audit H 1.4b): the schedule in order of leg (default 1), then "at"; "at" counts from the FLY of
    # the action's leg ($Script:LegFly, moved by each 'restart'). Without restarts this is the old order and timing.
    foreach ($act in @($Sc.schedule | Sort-Object { [int]$(if ($_.leg) { $_.leg } else { 1 }) }, { [double]$_.at })) {
      $aLeg = [int]$(if ($act.leg) { $act.leg } else { 1 })
      if ($aLeg -gt $Script:Leg) { throw "schedule: an action of leg $aLeg but the flight is in leg $($Script:Leg) (no 'restart' before it)" }
      $wait = [double]$act.at - ((Get-Date) - $Script:LegFly).TotalSeconds; while ($wait -gt 0) { Assert-RigNotStopped; Start-Sleep -Milliseconds ([int]([Math]::Min($wait, 1) * 1000)); $wait = [double]$act.at - ((Get-Date) - $Script:LegFly).TotalSeconds }
      if (-not (Get-Process DCS -ErrorAction SilentlyContinue)) { throw 'DCS is gone during the schedule' }
      if ($act.do -eq 'orbit') { if ($act.label -eq 'F10') { $Script:MapFrom = Get-Date; $Script:MapTo = $null } elseif ($Script:MapFrom -and -not $Script:MapTo) { $Script:MapTo = Get-Date } }
      $aw = Get-AwakeState $dcsStart $Script:LegFly 2
      if (-not $aw.ok) { $rec.awakeAbort = $aw.why; throw "headset fell asleep / session left FOCUSED at leg $($Script:Leg) FLY+$([Math]::Round(((Get-Date) - $Script:LegFly).TotalSeconds)) s ($($aw.why); source: $($aw.source)): arm aborted" }
      $Script:FrozenCheckAt = $null; Assert-NotFrozen $rec   # I3: a frozen DCS writes no perf line, so the fps rule above never fires
      Keep-DcsFront
      Note "$RunName $(if ($Script:Leg -gt 1) { "leg $($Script:Leg) " })FLY+$([Math]::Round(((Get-Date) - $Script:LegFly).TotalSeconds, 1)) s: $($act.do) $(($act | ConvertTo-Json -Compress))"
      $ui = $(if ($Background) { 1e9 } else { [Rig.S]::UserIdleSec() }); if ($ui -lt 120) { Note "$RunName note: the user was active $([int]$ui) s ago (the arm goes on)" }
      Do-Action $run $rec $act
      if ($rec['endedBy']) { break }
    }
    # rig-next: "seconds" = the LAST leg's length (= the flight's without restarts). Rig audit I3: watched for a frozen or gone DCS.
    # tailSec (TEST-METHOD #3, 2026-12-16): the schedule waits by itself, so nothing is flown for after its last step but this; "seconds" still
    # bounds it. Without it (older scenarios) as before: starts with a restart flew on for minutes.
    $tEnd = Get-Date; $tail = $(if ($null -ne $ArmDef.tailSec) { [double]$ArmDef.tailSec } else { 1e9 })
    while (-not $rec['endedBy'] -and [double]$Sc.seconds - ((Get-Date) - $Script:LegFly).TotalSeconds -gt 0 -and ((Get-Date) - $tEnd).TotalSeconds -lt $tail) {
      if (-not (Get-Process DCS -ErrorAction SilentlyContinue)) { break }   # Stop-RigFlight records 'not running at stop'
      Assert-NotFrozen $rec; Keep-DcsFront; Start-Sleep -Milliseconds 500
    }
    Note ("$RunName perf lines: " + ((((Read-Shared $QvLog) -split "`n" | Select-String ' perf: fps' | Select-Object -Last 8 | ForEach-Object { ($_.Line -replace ' ft .*verdict=', ' ' -replace ' \(.*', '') }) -join ' | ')))
    if ($Script:EngineDevIni) { Copy-Item -LiteralPath $Script:EngineDevIni -Destination (Join-Path $run 'engine-ini-end.ini') -Force -ErrorAction SilentlyContinue }   # C1: as the flight left it
    if ($Script:CheekyIniRestore) { Copy-Item -LiteralPath ([string]$Script:CheekyIniRestore[0]) -Destination (Join-Path $run 'cheeky-ini-end.ini') -Force -ErrorAction SilentlyContinue }   # 2026-12-09 review 3: the Cheeky ini as the flight left it (live cheekyini writes), before it is written back
    $Script:LiveWrites = $null
    Add-DcsModules $rec 'end of the flight'
    Stop-RigFlight $run $rec $copy
    if ($rec['crash']) { throw "DCS crashed during the flight ($($rec['crash']))" }   # validation-08: a crash = stop
    if ($rec['stopError']) { throw "DCS $($rec['stopError']) (the flight did not end with DCS running)" }   # rig audit M2
    # after DCS has closed: every capture must be complete, then the verdicts
    $flight = Get-ChildItem -LiteralPath $run -Filter 'ofxr-bridge-flight-*.log' | Sort-Object Length -Descending | Select-Object -First 1
    foreach ($cap in @(Get-ChildItem -LiteralPath (Join-Path $run 'tap') -Directory -Filter 'cap*' -ErrorAction SilentlyContinue)) {
      $done = Test-Path -LiteralPath (Join-Path $cap.FullName 'done.txt'); $mb = [Math]::Round(((Get-ChildItem -LiteralPath $cap.FullName -File | Measure-Object Length -Sum).Sum) / 1MB)
      $rec.captures += [ordered]@{ name = $cap.Name; complete = $done; megabytes = $mb }
      Note "$RunName capture $($cap.Name): $(if ($done) { (Get-Content (Join-Path $cap.FullName 'done.txt') -TotalCount 1) } else { 'NOT complete' }), $mb MB"
      if ($Sc.skipVerdict) { continue }   # fv: fovea_vis.py analyses the captures after the run
      $args2 = @((Join-Path $Rig 'verdict.py'), $cap.FullName, '--quiet'); if ($flight) { $args2 += @('--flight-log', $flight.FullName) }
      foreach ($c in @($Sc.verdict.crops | Where-Object { $_ })) { $args2 += @('--crop', [string]$c) }
      if (-not $Option) { $ref = Get-ChildItem -LiteralPath $Runs -Directory -Filter "$($Sc.name)_*_on" -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | ForEach-Object { Get-ChildItem (Join-Path $_.FullName 'tap') -Directory -Filter $cap.Name -ErrorAction SilentlyContinue } | Select-Object -First 1; if ($ref) { $args2 += @('--like', $ref.FullName) } }
      $o = & py @args2 2>&1 | Out-String; if ($LASTEXITCODE -ne 0) { Note "$RunName verdict.py on $($cap.Name) failed: $($o.Trim())" } elseif (Test-Path (Join-Path $cap.FullName 'verdict.txt')) { Get-Content (Join-Path $cap.FullName 'verdict.txt') | Write-Host }
    }
    if ($Sc.verdict.cursorLog -and $flight -and -not (Test-Path -LiteralPath (Join-Path $Rig 'cursor_verdict.py'))) { Note "$RunName cursor counters of the flight log not judged: cursor_verdict.py is missing from tools\rig" }
    elseif ($Sc.verdict.cursorLog -and $flight) {      # the smooth-cursor records of the flight log, per second and per mouse stretch
      $cv = @((Join-Path $Rig 'cursor_verdict.py'), $run); if (-not $Option) { $on = Get-ChildItem -LiteralPath $Runs -Directory -Filter "$($Sc.name)_$($ArmDef.name)_*_on" -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1; if ($on) { $cv += @('--on', $on.FullName) } }
      & $save; $o = & py @cv 2>&1 | Out-String; Write-Host $o
    }
    Note "$RunName rigtap.log tail: $(((Read-Shared (Join-Path $run 'tap\rigtap.log')) -split "`n" | Where-Object { $_ } | Select-Object -Last 3) -join ' | ')"
  } catch {
    $e = "$_"; $rec['failedAt'] = (Get-Date).ToString('o')
    if ($rec.started -and -not $rec['crashAt']) {   # whatever the arm noticed first (DCS is gone, asleep, no picture): a crash says why
      $c = $null; try { $c = Get-DcsCrash ([datetime]$rec.started) } catch { }
      if ($c) { $rec['crashAt'] = $c; $e = "$(Format-DcsCrash $c); first seen as: $e" }
    }
    Note "$RunName FAILED: $e"; $rec['error'] = $e; $Script:Failed.Add("${RunName}: $e")
  }   # rev11 (2026-12-10): failedAt, sub-second (the FAILED line has whole seconds)
  finally {
    $Script:LiveWrites = $null
    if ($Script:CheekyIniRestore -and -not (Test-Path -LiteralPath (Join-Path $run 'cheeky-ini-end.ini'))) { Copy-Item -LiteralPath ([string]$Script:CheekyIniRestore[0]) -Destination (Join-Path $run 'cheeky-ini-end.ini') -Force -ErrorAction SilentlyContinue }
    if ($Script:EngineDevIni -and -not (Test-Path -LiteralPath (Join-Path $run 'engine-ini-end.ini'))) { Copy-Item -LiteralPath $Script:EngineDevIni -Destination (Join-Path $run 'engine-ini-end.ini') -Force -ErrorAction SilentlyContinue }
    $p = Get-Process DCS -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($p -and -not $rec['closeStarted']) { $rec['closeStarted'] = (Get-Date).ToString('o') }   # rev11 (2026-12-10): the cleanup close start too (readers: rig_close_start), unless Stop-RigFlight stamped it
    $closeMs = 90000
    if ($p -and $rec['crashAt']) {   # a crashed DCS does not close by itself: its zip first (at most 30 s), then 5 s for the close
      $z = Join-Path $SavedGamesDcs "Logs\dcs.log-$($rec['crashAt'].stamp).zip"; $tz = Get-Date
      while (-not $p.HasExited -and -not (Test-Path -LiteralPath $z) -and ((Get-Date) - $tz).TotalSeconds -lt 30) { Start-Sleep -Milliseconds 500 }
      Start-Sleep 2; $closeMs = 5000
    }
    if ($p) { Request-DcsClose $p; if (-not $p.WaitForExit($closeMs)) { $p | Stop-Process -Force -Confirm:$false; $rec['cleanupKilled'] = $true; $Script:CleanEnd = $false }; Start-Sleep 8; Note "$RunName DCS closed in the cleanup" }
    # rig audit M2: the safety sampler's VRAM guard closed DCS (live-logs\vram-guard.txt): an error field in run.json
    $vg = Join-Path $run 'live-logs\vram-guard.txt'
    if ((Test-Path -LiteralPath $vg) -and (Select-String -LiteralPath $vg -Pattern 'VRAM guard: DCS pid \d+: window close' -Quiet)) {
      $rec['stopError'] = 'vram guard closed'; Note "$RunName DCS was closed by the VRAM guard ($vg)"
      if (-not $rec['error']) { $rec['error'] = 'DCS closed by the VRAM guard'; $Script:Failed.Add("${RunName}: DCS closed by the VRAM guard") }
    }
    $bs = Join-Path $run 'live-logs\background-stop.txt'
    if ($Background -and (Test-Path -LiteralPath $bs)) {
      $was = $rec['error']; $rec['error'] = "background: $((Get-Content -LiteralPath $bs -TotalCount 1) -replace '^\S+ ')"; $rec['stopError'] = $rec['error']; if ($was) { $rec['errorAfterStop'] = $was }
      Note "$RunName $($rec['error']) ($bs)"; $Script:Failed.Add("${RunName}: $($rec['error'])")
    }
    if ($Background -and $Script:MuteJob) { $Script:MuteJob | Wait-Job -Timeout 10 | Out-Null; $Script:MuteJob | Remove-Job -Force -ErrorAction SilentlyContinue; $Script:MuteJob = $null; Note "$RunName DCS's sound: $($Script:Mute.said)" }
    if ($rec.menuStart -and $rec.started) { try { Clear-MenuStart $run } catch { Note "${RunName} WARNING: menu start not cleared: $_"; $Script:Failed.Add("${RunName}: menu start not cleared: $_") } }   # before the next start and the restore
    # abort-log (2026-12-03): an aborted arm skips Stop-RigFlight, so its module log was never copied and the next
    # flight overwrote it. Kept here when this arm started DCS and the logs were written after that start.
    try {
      if ($rec.started -and -not (Test-Path -LiteralPath (Join-Path $run 'DcsQvCull.log'))) {
        $t0 = [datetime]$rec.started
        foreach ($pair in @(@($QvLog, 'DcsQvCull.log'), @($DcsLog, 'dcs.log'))) {
          $dst = Join-Path $run $pair[1]
          if ((Test-Path -LiteralPath $dst) -or -not (Test-Path -LiteralPath $pair[0])) { continue }
          if ((Get-Item -LiteralPath $pair[0]).LastWriteTime -lt $t0) { Note "$RunName $($pair[1]) not kept: older than this arm's DCS start"; continue }
          try { Copy-Item -LiteralPath $pair[0] -Destination $dst -Force -ErrorAction Stop } catch { Write-Utf8 $dst (Read-Shared $pair[0]) }   # still open: a shared read
          Note "$RunName aborted arm: $($pair[1]) kept in the run folder"
        }
      }
      # noqv3b (2026-12-09): Cheeky's logs of an aborted arm too (as Stop-RigFlight: bin CheekyFoveatedDLSS-Loader.log and
      # CheekyFoveatedDLSS\CheekyFoveatedDLSS*.log, %TEMP%\CheekyOpenXR-*.log, %TEMP%\CheekyFoveatedDLSS_crash*.log), only those
      # written since this arm's DCS start; before the restore removes the bin ones
      if ($rec.started -and -not (Test-Path -LiteralPath (Join-Path $run 'cheeky'))) {
        $t0 = [datetime]$rec.started; $ck = @()
        $dl = $(if (Test-Path -LiteralPath (Join-Path $run 'dcs.log')) { Join-Path $run 'dcs.log' } else { $DcsLog })
        $cl = [regex]::Match((Read-Shared $dl), 'Command line: "([^"]+)\\DCS\.exe"')
        if ($cl.Success) {
          $bin = $cl.Groups[1].Value
          $ck += @(Get-Item -LiteralPath (Join-Path $bin 'CheekyFoveatedDLSS-Loader.log') -ErrorAction SilentlyContinue)
          $ck += @(Get-ChildItem -LiteralPath (Join-Path $bin 'CheekyFoveatedDLSS') -Filter 'CheekyFoveatedDLSS*.log' -File -ErrorAction SilentlyContinue)
        }
        $ck += @(Get-ChildItem -LiteralPath $env:TEMP -Filter 'CheekyOpenXR-*.log' -File -ErrorAction SilentlyContinue)
        $ck += @(Get-ChildItem -LiteralPath $env:TEMP -Filter 'CheekyFoveatedDLSS_crash*.log' -File -ErrorAction SilentlyContinue)
        $ck = @($ck | Where-Object { $_ -and ($_.LastWriteTime -gt $t0 -or $_.Name -like 'CheekyFoveatedDLSS-*') })   # 2026-12-09: an appended, still-open log keeps an old LastWriteTime; readers cut Cheeky lines to the start by time
        if ($ck.Count) {
          $cd = Join-Path $run 'cheeky'; New-Item -ItemType Directory -Force $cd | Out-Null
          foreach ($x in $ck) { try { Copy-Item -LiteralPath $x.FullName -Destination (Join-Path $cd $x.Name) -Force -ErrorAction Stop } catch { Write-Utf8 (Join-Path $cd $x.Name) (Read-Shared $x.FullName) } }
          Note "$RunName aborted arm: Cheeky logs kept in cheeky\: $(($ck | ForEach-Object { "$($_.Name) $($_.Length)" }) -join ', ')"
        }
      }
    } catch { Note "$RunName aborted arm: logs not kept: $_" }
    # cpuopt2 (2026-12-10): CPU Opt's log on every arm end, aborts included (Stop-RigFlight did not run when the json is missing)
    try { if ($rec.started -and -not (Test-Path -LiteralPath (Join-Path $run 'DcsCpuOpt.copy.json'))) { Save-CpuOptLog $run $rec 'rig cleanup (arm ended without Stop-RigFlight)' } } catch { Note "$RunName CPU Opt log not kept in the cleanup: $_" }
    if ($Script:CheekyIniRestore) {   # block 2: the deployed Cheeky ini as the apply wrote it
      try { [IO.File]::WriteAllBytes($Script:CheekyIniRestore[0], [byte[]]$Script:CheekyIniRestore[1]); Note "$RunName deployed Cheeky ini written back" } catch { Note "$RunName WARNING: deployed Cheeky ini not written back: $_ (the next apply rewrites it)" }
      $Script:CheekyIniRestore = $null
    }
    if (-not $Background) { [Rig.W]::ClipCursor([IntPtr]::Zero) | Out-Null }
    Stop-FgSampler; Stop-SafetySampler; Stop-LoadSampler; Stop-StallWatch
    # keepDcsFront / I4: the share of foreground samples after FLY with DCS in front (every arm, the option on or off)
    try { if ($rec.fly) { $rec.fgShare = Get-FgShare (Join-Path $run 'foreground.tsv') ([datetime]$rec.fly); Note "$RunName DCS in front for $(if ($null -ne $rec.fgShare) { "$([Math]::Round(100 * $rec.fgShare, 1)) %" } else { 'n/a' }) of the flight's foreground samples$(if ($Script:KeepFront) { "; foreground restored $($Script:FrontRestores) time(s)" })" } } catch { Note "$RunName fgShare not computed: $_" }
    $rec.frontRestores = $Script:FrontRestores; $rec.shellHostStops = $Script:ShellStops; $Script:KeepFront = $false
    & $save
  }
}

# ---- main --------------------------------------------------------------------------------------------------------
$scPath = if (Test-Path -LiteralPath $Scenario -PathType Leaf) { $Scenario } else { Join-Path $Rig "scenarios\$Scenario.json" }
if (-not (Test-Path -LiteralPath $scPath)) { throw "scenario not found: $scPath (have: $((Get-ChildItem (Join-Path $Rig 'scenarios') -Filter *.json).BaseName -join ', '))" }
$sc = Get-Content -LiteralPath $scPath -Raw | ConvertFrom-Json
$arms = @($sc.arms | Where-Object { $_ }); if (-not $arms.Count) { $arms = @([pscustomobject]@{ name = 'default'; profileOverrides = $null }) }
$armDef = if ($Arm) { $arms | Where-Object { $_.name -eq $Arm } | Select-Object -First 1 } else { $arms[0] }
if (-not $armDef) { throw "arm '$Arm' not in the scenario (have: $($arms.name -join ', '))" }
$options = if ($Both) { @($true, $false) } elseif ($Twin) { @($false) } else { @($true) }
$stamp = Get-Date -Format 'MMdd-HHmm'
$caps = @($sc.schedule | Where-Object { $_.do -eq 'capture' })
Write-Host "scenario $($sc.name): $($sc.measures)"
Write-Host "status: $($sc.status)$(if ($sc.blockedWhy) { ' - ' + $sc.blockedWhy })"
Write-Host "mission $($sc.mission), $($sc.seconds) s after FLY, arm $(if ($FlyArms) { $FlyArms -join ', ' } else { $armDef.name }), flights: $(($options | ForEach-Object { if ($_) { 'option ON' } else { 'twin OFF' } }) -join ' then ')"
# rig-next: the plan of every arm flown (an arm's own schedule replaces the scenario's), in the runner's order (leg, at)
foreach ($pa in @(@($arms | Where-Object { (-not $FlyArms -and $_.name -eq $armDef.name) -or ($FlyArms -and $_.name -in $FlyArms) }))) {
  $psched = @($(if ($pa.schedule) { $pa.schedule } else { $sc.schedule }) | Where-Object { $_ }); Write-Host "plan of arm $($pa.name) ($(if ($null -ne $pa.seconds) { $pa.seconds } else { $sc.seconds }) s after the last FLY):"
  foreach ($x in @($psched | Sort-Object { [int]$(if ($_.leg) { $_.leg } else { 1 }) }, { [double]$_.at })) { Write-Host ("  leg {0} FLY+{1,5} s  {2}" -f $(if ($x.leg) { $x.leg } else { 1 }), $x.at, ($x | ConvertTo-Json -Compress)) }
}
foreach ($x in @($sc.sideEffects | Where-Object { $_ })) { Write-Host "  side effect: $x" }
# checks that need nothing running
$problems = @()
if (-not (Test-Path -LiteralPath $Cli)) { $problems += "installed CLI missing: $Cli" }
if (-not (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'vramguard.ps1'))) { $problems += "VRAM guard missing: $(Join-Path $PSScriptRoot 'vramguard.ps1') (copy tools\rig\vramguard.ps1 next to this runner)" }
if (-not (VramSnap-Exe)) { Write-Host 'note: vramsnap.exe not found (DCSC_RIG_VRAMSNAP, default bench-bin\vram): the VRAM guard uses the payload''s vram line, no per-process census' }
if (-not (Test-Path -LiteralPath $TapDll) -or -not (Test-Path -LiteralPath (Join-Path $TapDir "$TapName.json"))) { $problems += "capture layer not found in $TapDir (-TapDir or DCSC_RIG_TAP_DIR; build it with tools\rig\build-capture-layer.ps1)" }
elseif ([string]((Get-Content (Join-Path $TapDir "$TapName.json") -Raw | ConvertFrom-Json).api_layer.library_path) -ne $TapDll) { $problems += 'capture layer manifest points elsewhere: rebuild' }
if (-not $Backup) { $problems += 'no user-state backup folder given (-StateBackup or DCSC_RIG_STATE_BACKUP)' }
else { foreach ($n in $StateFiles) { if (-not (Test-Path -LiteralPath (Join-Path $Backup $n))) { $problems += "user-state backup file missing: $n" } } }
if (Get-Process DCS -ErrorAction SilentlyContinue) { $problems += 'DCS is running' }
$installedRoot = Join-Path $env:LOCALAPPDATA 'Programs\DcsControl'
$dcOpen = @(Get-Process DcsControl -ErrorAction SilentlyContinue); $dcOurs = @($dcOpen | Where-Object { -not $_.Path -or $_.Path.StartsWith($installedRoot, [StringComparison]::OrdinalIgnoreCase) })
if ($dcOurs.Count) { $problems += 'DCS Control is open (close it: it holds the profile state)' } elseif ($dcOpen.Count) { Write-Host "note: a DCS Control from another folder is open (not the installed one, it does not hold the installed profile state): $(($dcOpen | ForEach-Object Path | Select-Object -Unique) -join '; ')" }
if ($sc.status -ne 'ready' -and -not $Force) { $problems += "scenario is '$($sc.status)': $($sc.blockedWhy) (-Force to run anyway)" }
$perSub = 39232128; $need = 0; foreach ($c in $caps) { $s = [double]$(if ($c.scale) { $c.scale } else { 1 }); $n = [Math]::Min(120, [int]$(if ($c.frames) { $c.frames } else { 40 })); $need += $n * $perSub / ($s * $s) }
$need *= $options.Count; $free = (Get-PSDrive -Name ($Runs.Substring(0, 1))).Free
Write-Host ("disk: about {0:N1} GB of captures at the flown sizes (39.2 MB per submission at scale 1, before any crop; up to 65.4 MB with the user's 3480x2048 focus), {1:N0} GB free" -f ($need / 1GB), ($free / 1GB))
if ($free -lt 2 * $need + 4GB) { $problems += 'not enough free disk for the captures (twice the estimate + 4 GB wanted)' }
# validation-08 orbit: an arm with 'orbit' actions needs its rig extension (tapEnv DCSC_RIG_EXT) and a package whose
# engine hook loads it (dev/rig-orbit: DCSC_RIG_EXT in components\dcsqvcull\DcsQvCull.lua)
foreach ($ad in @($sc.arms | Where-Object { $_ -and (-not $FlyArms -or $_.name -in $FlyArms) -and @($_.schedule | Where-Object { $_.do -eq 'orbit' }).Count })) {
  $ext = [string]$(if ($ad.tapEnv) { $ad.tapEnv.DCSC_RIG_EXT } elseif ($sc.tapEnv) { $sc.tapEnv.DCSC_RIG_EXT })
  if (-not $ext -or -not (Test-Path -LiteralPath $ext -PathType Leaf)) { $problems += "arm $($ad.name): orbit actions but no rig extension file (tapEnv DCSC_RIG_EXT '$ext')" }
  $hookFile = Join-Path (Split-Path $Cli -Parent) 'components\dcsqvcull\DcsQvCull.lua'
  if (-not (Test-Path -LiteralPath $hookFile) -or -not (Select-String -LiteralPath $hookFile -Pattern 'DCSC_RIG_EXT' -SimpleMatch -Quiet)) { $problems += "arm $($ad.name): the package's engine hook has no rig extension (DCSC_RIG_EXT): fly the dev/rig-orbit test package" }
  else { Write-Host "arm $($ad.name): orbit through the rig extension $ext (the package's hook loads DCSC_RIG_EXT)" }
}
# rig-next (final audit H 1.4c): legs. Every leg N > 1 needs a 'restart' in leg N-1; at most 3 restarts per flight; a
# restart needs the rig autostart (not -ClickFly) and the rig extension (tapEnv DCSC_RIG_EXT), like 'orbit'.
foreach ($ad in @($sc.arms | Where-Object { $_ -and (-not $FlyArms -or $_.name -in $FlyArms) }) + @($(if (-not @($sc.arms | Where-Object { $_ }).Count) { [pscustomobject]@{ name = 'default' } }))) {
  $sched = @($(if ($ad.schedule) { $ad.schedule } else { $sc.schedule }) | Where-Object { $_ })
  $rs = @($sched | Where-Object { $_.do -eq 'restart' })
  $maxLeg = [int](@($sched | ForEach-Object { [int]$(if ($_.leg) { $_.leg } else { 1 }) }) + 1 | Measure-Object -Maximum).Maximum
  if (-not $rs.Count -and $maxLeg -le 1) { continue }
  if ($rs.Count -gt 3) { $problems += "arm $($ad.name): $($rs.Count) restarts (at most 3 per flight)" }
  if ($ClickFly) { $problems += "arm $($ad.name): 'restart' needs the rig autostart, not -ClickFly" }
  for ($l = 2; $l -le $maxLeg; $l++) { if (-not @($rs | Where-Object { [int]$(if ($_.leg) { $_.leg } else { 1 }) -eq $l - 1 }).Count) { $problems += "arm $($ad.name): actions in leg $l but no 'restart' in leg $($l - 1)" } }
  foreach ($r in @($rs | Where-Object mission)) {
    if (-not (Test-Path -LiteralPath $r.mission -PathType Leaf)) { $problems += "arm $($ad.name): mission change to a file that is not there: $($r.mission)" }
    if (-not [bool]$(if ($null -ne $ad.menuStart) { $ad.menuStart } elseif ($null -ne $sc.menuStart) { $sc.menuStart } else { $MenuStart })) { $problems += "arm $($ad.name): a mission change needs menuStart" }
  }
  foreach ($r in $rs) { $rl = [int]$(if ($r.leg) { $r.leg } else { 1 }); if (@($sched | Where-Object { [int]$(if ($_.leg) { $_.leg } else { 1 }) -eq $rl -and [double]$_.at -gt [double]$r.at }).Count) { $problems += "arm $($ad.name): actions of leg $rl after its restart (at $($r.at)): put them in leg $($rl + 1)" } }
  $ext = [string]$(if ($ad.tapEnv) { $ad.tapEnv.DCSC_RIG_EXT } elseif ($sc.tapEnv) { $sc.tapEnv.DCSC_RIG_EXT })
  if (-not $ext -or -not (Test-Path -LiteralPath $ext -PathType Leaf)) { $problems += "arm $($ad.name): 'restart' but no rig extension file (tapEnv DCSC_RIG_EXT '$ext')" }
  elseif (-not (Select-String -LiteralPath $ext -Pattern "c.restart == '1'" -SimpleMatch -Quiet)) { Write-Host "arm $($ad.name): the rig extension $ext has no restart key: the restart goes through once=iCommandMissionRestart (use rig_orbit.next.lua for the cleared state and the leg column)" }
  Write-Host "arm $($ad.name): $($rs.Count) mission restart(s), $maxLeg legs; about +25 s per restart; 'seconds' = the last leg's length"
}
# menuStart: the arms that fly and start from the main menu
$menuArms = @($(if (@($sc.arms | Where-Object { $_ }).Count) { $sc.arms | Where-Object { $_ -and $(if ($FlyArms) { $_.name -in $FlyArms } else { $_.name -eq $armDef.name }) } } else { $armDef }) | Where-Object { [bool]$(if ($null -ne $_.menuStart) { $_.menuStart } elseif ($null -ne $sc.menuStart) { $sc.menuStart } else { $MenuStart }) })
if ($menuArms.Count) {
  $miss = @($(if (Test-Path -LiteralPath $MenuLib) { Test-MenuFiles $MenuSrc } else { 'menu-start.ps1' }))
  if ($miss.Count) { $problems += "menuStart: missing in ${MenuSrc}: $($miss -join ', ') (copy tools\live\rig\menu_start next to this runner)" }
  if ($ClickFly) { $problems += 'menuStart needs the rig autostart, not -ClickFly' }
  if (-not (Test-Path -LiteralPath (Join-Path $SavedGamesDcs 'Config\options.lua'))) { $problems += "menuStart: no Config\options.lua in $SavedGamesDcs" }
  Write-Host "start from DCS's main menu (no --mission): arm $($menuArms.name -join ', '); about +1 min each; a small plugin folder in $SavedGamesDcs\Mods\tech while DCS runs"
  foreach ($a in $menuArms) { if (@($(if ($a.schedule) { $a.schedule } else { $sc.schedule }) | Where-Object { $_ -and $_.do -eq 'capture' }).Count) { Write-Host "arm $($a.name): captures after a start from the menu: refused in the menu unless DCS is signed in there (its sign-in window lies over the scene)" } }
}
if ($Background) {
  foreach ($w in @(Get-BackgroundBar $sc $FlyArms $InputActions)) { $problems += "background: $w" }
  if ($AllowInput -or $ClickFly -or $Prep) { $problems += 'background: not with -AllowInput, -ClickFly or -Prep' }
  Write-Host "background flight: on the desktop $OwnDesktop, no key, no mouse, no picture; stop file $BusyFlag"
}
if ($problems.Count) { $problems | ForEach-Object { Write-Host "PROBLEM: $_" }; if (-not $DryRun) { throw 'not started' } }
if ($DryRun) { Write-Host 'dry run: nothing applied, nothing started'; return }

$snapshot = Join-Path $Runs "state-before-$stamp"; $lockMine = $false
# The machine's state as it is before this run touches it: both are put back as found, not to fixed values.
$pimaxWasOpen = [bool](Get-Process PimaxClient -ErrorAction SilentlyContinue)
$screenOffBefore = $null      # read under -Prep, just before the key is set to 0
try {
  # quiet lock (artifacts\.lane\README.md): wait while another holds it, then take it
  $t0 = Get-Date; while (Test-Path -LiteralPath $Lock) { if (((Get-Date) - $t0).TotalMinutes -gt 60) { throw "quiet.lock still held after 60 min: $(Get-Content -LiteralPath $Lock -TotalCount 1)" }; Write-Host "quiet.lock held ($(Get-Content -LiteralPath $Lock -TotalCount 1)): waiting"; Start-Sleep 20 }
  # rig audit 2026-12-08 M11: at most 90 min, and dotnet builds / tests count (dotnet.exe with build, test, msbuild,
  # publish, pack or vstest on its command line; a resident dotnet such as a language server does not)
  $tb = Get-Date
  while ($true) {
    $bz = @(Get-Process cl, link, MSBuild, ninja, ctest -ErrorAction SilentlyContinue | ForEach-Object ProcessName)
    $bz += @(Get-CimInstance Win32_Process -Filter "Name = 'dotnet.exe'" -ErrorAction SilentlyContinue | Where-Object { $_.CommandLine -match '(?i)(\s|\\|/)(build|test|msbuild|publish|pack|vstest)(\s|$)|MSBuild\.dll|vstest\.console|testhost' } | ForEach-Object { 'dotnet' })
    if (-not $bz.Count) { break }
    if (((Get-Date) - $tb).TotalMinutes -gt 90) { throw "a build or test still runs after 90 min ($(($bz | Sort-Object -Unique) -join ' ')): not flying" }
    Write-Host "a build or test is running ($(($bz | Sort-Object -Unique) -join ' ')): waiting"; Start-Sleep 20
  }
  [IO.Directory]::CreateDirectory((Split-Path $Lock -Parent)) | Out-Null      # a fresh clone or a worktree has no artifacts\.lane yet
Set-Content -LiteralPath $Lock -Value "rig scenario $($sc.name) (live flight, run-scenario.ps1), started $(Get-Date -Format HH:mm), expected $([int](($options.Count * $(if ($FlyArms) { $FlyArms.Count } else { 1 }) * ([double]$sc.seconds + 150 + 25 * @($sc.schedule | Where-Object { $_.do -eq 'restart' }).Count) + 240) / 60) + 1 + $menuArms.Count) minutes"; $lockMine = $true
  Note "==== scenario $($sc.name), arm $($armDef.name), flights $($options.Count); quiet lock held"
  foreach ($n in $StateFiles) { $to = Join-Path $snapshot $n; [IO.Directory]::CreateDirectory((Split-Path $to -Parent)) | Out-Null; Copy-Item -LiteralPath (Join-Path $State $n) -Destination $to -Force }
  foreach ($n in $StateFiles) { if ((Sha (Join-Path $State $n)) -ne (Sha (Join-Path $Backup $n))) { Note "note: $n already differs from user-state-backup before this run (the profile used is the BACKUP draft)" } }
  $st = (& $Cli status 2>&1 | Out-String | ConvertFrom-Json); if ($st.state -ne 'clean') { Note "note: the app's state is '$($st.state)' before the run (profile $($st.profileId)); the run ends with stock restored" }
  if ($Prep) {
    if (-not (Get-Process PimaxClient -ErrorAction SilentlyContinue)) {
      if (-not (Test-Path -LiteralPath $PimaxClient)) { throw "PimaxClient not found: $PimaxClient (-PimaxClient or DCSC_PIMAX_CLIENT)" }
      Start-Process $PimaxClient; Note 'PimaxClient started'; Start-Sleep 30
    }
    # The value to put back at the end. A value that cannot be read is not changed: there would be nothing to restore.
    $s = (& $Ctl get runtime_screen_off_timeout_second 2>&1 | Select-Object -Last 1 | Out-String).Trim(); Note "screen-off key before: $s"
    if ($s -notmatch '^\d+$') { throw "the screen-off key could not be read ('$s'): not changing it" }
    $screenOffBefore = [int]$s
    $s = & $Ctl set runtime_screen_off_timeout_second 0 2>&1 | Out-String; Note "screen-off key set 0: $($s.Trim())"
    # flicker-live: NO headset restart (fovreplay 2026-11-22: a fresh power-on tracks within seconds; a restart left it untracked)
    Note (Pimax-Ready 20 300)
    $tt = Get-Date; while (((Get-Date) - $tt).TotalSeconds -lt 180 -and -not ((Slam) -match 'slam warning flags: 0')) { Start-Sleep 3 }
    Note "tracking after power-on: $(Slam)"
    if (-not ((Slam) -match 'slam warning flags: 0')) { throw 'headset not tracked within 180 s of power-on (the mirror would be black): no flights' }
  }
  $armList = @($armDef); if ($FlyArms) { $armList = @(foreach ($n in $FlyArms) { $d = $arms | Where-Object { $_.name -eq $n } | Select-Object -First 1; if (-not $d) { throw "arm '$n' not in the scenario (have: $($arms.name -join ', '))" }; $d }) }
  # an arm may name its own flights ("options": [true, false] = option ON then its twin; [true] = ON only) (B2 round, 2026-11-16)
  foreach ($ad in $armList) { if ($Script:Failed.Count) { Note "short check: an arm failed ($($Script:Failed[0])): no further arms"; break }
    # rig audit 2026-12-08 I5: the pilot's flag before each arm; the cleanup below runs as after any stop
    if (Test-Path -LiteralPath $BusyFlag) { Note "stopped: pilot busy ($BusyFlag) before arm $($ad.name)"; $Script:Failed.Add("pilot busy: arm $($ad.name) and later not flown"); break }
    $opts = @($(if ($null -ne $ad.options) { @($ad.options | ForEach-Object { [bool]$_ }) } else { $options }))
    $Script:OptionAB = [bool]$Both -or [bool]$Twin -or (($opts -contains $true) -and ($opts -contains $false))   # vram-tools: fgMode default 'option' only for an A/B of the option
    foreach ($opt in $opts) {
      $nf = $Script:Failed.Count; $nm = "{0}_{1}_{2}_{3}" -f $sc.name, $ad.name, $stamp, $(if ($opt) { 'on' } else { 'off' }); Flight $nm $sc $ad $opt
      if (Test-D3D12Again $Script:D3D12End $Script:D3D12Used $nf $Script:Failed ($Script:CleanEnd -and -not (Get-Process DCS -ErrorAction SilentlyContinue)) -and -not (Test-Path -LiteralPath $BusyFlag)) {
        $Script:D3D12Used = $true; $Script:StartBefore = [ordered]@{ run = $nm; error = $Script:D3D12End }
        $Script:Failed.RemoveAt($Script:Failed.Count - 1)
        Note "START REPEATED (the one time this run may): $nm was an $($Script:D3D12End). Its folder stays as it is."
        while ((Get-Date -Format 'MMdd-HHmm') -eq $stamp) { Start-Sleep 1 }      # a folder of its own, the newer one for the readers
        Flight ("{0}_{1}_{2}_{3}" -f $sc.name, $ad.name, (Get-Date -Format 'MMdd-HHmm'), $(if ($opt) { 'on' } else { 'off' })) $sc $ad $opt
        $Script:StartBefore = $null
      }
    } }
} catch { Note "run FAILED: $_"; $Script:Failed.Add("run: $_") }
finally {
  $p = Get-Process DCS -ErrorAction SilentlyContinue | Select-Object -First 1
  if ($p) { try { $null = $p.Handle } catch {} }   # 2026-12-09: open the handle before the exit, else ExitCode is empty
  if ($p) { Request-DcsClose $p; if (-not $p.WaitForExit(90000)) { $p | Stop-Process -Force -Confirm:$false }; Start-Sleep 8; Note 'DCS closed in the final cleanup' }
  if (-not $Background) { [Rig.W]::ClipCursor([IntPtr]::Zero) | Out-Null }
  if ((Get-Command Get-MenuDir -ErrorAction SilentlyContinue) -and (Test-Path -LiteralPath (Get-MenuDir $SavedGamesDcs))) { try { Clear-MenuStart '' } catch { Note "menu start not cleared: $_"; $Script:Failed.Add("menu start not cleared: $_") } }   # also one left by a run that was killed
  $t0 = Get-Date; while ((Get-Process DcsVr.Cli -ErrorAction SilentlyContinue) -and ((Get-Date) - $t0).TotalSeconds -lt 90) { Start-Sleep 2 }
  try { Restore-Stock } catch { Note "restore FAILED: $_ (open DCS Control and use Restore)"; $Script:Failed.Add("restore: $_") }
  # The screen-off key goes back to what it was before -Prep set it to 0 (not to a fixed value); a run that did not
  # change it leaves it alone.
  if ($null -ne $screenOffBefore) {
    $byHand = "set runtime_screen_off_timeout_second to $screenOffBefore with pimax_ctl"
    if (Get-Process pi_server -ErrorAction SilentlyContinue) {
      try { $s = & $Ctl set runtime_screen_off_timeout_second $screenOffBefore 2>&1 | Out-String; Note "screen-off key restored to ${screenOffBefore}: $($s.Trim() -replace '\s+', ' ')" }
      catch { Note "screen-off key NOT restored: $_ ($byHand)"; $Script:Failed.Add("screen-off key not restored: $_") }
    } else { Note "screen-off key NOT restored: the Pimax service is not running ($byHand)"; $Script:Failed.Add('screen-off key not restored: the Pimax service is not running') }
  }
  # PimaxClient is closed only when this run found it closed: a client the user had open stays open.
  if ($KeepPimax -or $pimaxWasOpen) { Note "PimaxClient left as it is ($(if ($pimaxWasOpen) { 'it was open before the run' } else { '-KeepPimax' }))" }
  else { for ($i = 0; $i -lt 3; $i++) { Get-Process PimaxClient -ErrorAction SilentlyContinue | Stop-Process -Force -Confirm:$false; Start-Sleep 3 }; Note "PimaxClient closed (left: $(@(Get-Process PimaxClient -ErrorAction SilentlyContinue).Count))" }
  if (Test-Path -LiteralPath $snapshot) { State-Check $snapshot }
  try { $instVer = (Get-Content (Join-Path $env:LOCALAPPDATA 'Programs\DcsControl\installation.json') -Raw | ConvertFrom-Json).version } catch { $instVer = "unreadable ($_)" }
  Note "installed: $instVer; baseline: $((Applied).State); processes: $((Get-Process DCS, PimaxClient, DcsVr.Cli -ErrorAction SilentlyContinue | ForEach-Object Name) -join ' ')"
  if ($lockMine -and (Test-Path -LiteralPath $Lock)) { Remove-Item -LiteralPath $Lock -Force -Confirm:$false; Note 'quiet lock removed' }
}
if ($Script:D3D12Used) { Write-Host 'START REPEATED once in this run: D3D12Core.dll outside 7FF... (see steps.log)' }
# A failed flight or run is not swallowed: everything above was still cleaned up, and the caller gets the result.
if ($Script:Failed.Count) { Write-Host "RUN FAILED ($($Script:Failed.Count)):"; $Script:Failed | ForEach-Object { Write-Host "  $_" }; exit 1 }
exit 0

