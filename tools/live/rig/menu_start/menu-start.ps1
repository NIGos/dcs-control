# menu-start.ps1 (2026-12-16): the runner's side of a start from DCS's main menu (scenario / arm key "menuStart"). Dot-sourced by
# run-scenario-fgdiag.ps1, which holds DCS itself: nothing here starts, stops or clicks anything, so test-menu-start.ps1 runs it on planted files.
#   Install-MenuPlugin   entry.lua + Options\optionsDb.lua into <Saved Games>\DCS\Mods\tech\DcscRigMenu (the place of SRS and Tacview), the flag file
#   Wait-Menu            until the menu stands free; every way it can go wrong has a name ("menu start: ...")
#   Test-MenuPin, Wait-MenuPin   with the safe tree pin on: until the module says that its places are prepared
#   Send-MenuLoad        asks the menu for the mission and waits until it takes it
#   Send-MenuQuit        asks DCS to end itself, from the mission or the menu (a window close only brings up a question there)
#   Remove-MenuPlugin    our two files out again, DCS closed
#   Repair-MenuOptions   what such a start can leave in Config\options.lua: our empty entry goes; a changed autologin is only named
$Script:MenuId = 'DcscRigMenu'
$Script:MenuFiles = 'entry.lua', 'Options\optionsDb.lua'
function Get-MenuDir([string]$Dcs) { Join-Path $Dcs "Mods\tech\$Script:MenuId" }
function Test-MenuFiles([string]$From) { @($Script:MenuFiles | Where-Object { -not (Test-Path -LiteralPath (Join-Path $From $_) -PathType Leaf) }) }   # the missing ones

function Install-MenuPlugin([string]$From, [string]$Dcs, [string]$Flag, [string]$Mission, [double]$StableSec = 10, [string]$Via = 'run') {
  $dir = Get-MenuDir $Dcs
  foreach ($f in $Script:MenuFiles) {
    $to = Join-Path $dir $f; [IO.Directory]::CreateDirectory((Split-Path $to)) | Out-Null
    Copy-Item -LiteralPath (Join-Path $From $f) -Destination $to -Force
  }
  foreach ($x in '.state', '.go', '.quit') { Remove-Item -LiteralPath "$Flag$x" -Force -ErrorAction SilentlyContinue }
  [IO.File]::WriteAllText($Flag, "mission=$Mission`nstable=$($StableSec.ToString([Globalization.CultureInfo]::InvariantCulture))`nvia=$Via`n", (New-Object Text.UTF8Encoding($false)))   # no BOM: Lua reads it
  $dir
}
# '' = gone (or never there), else why not. Only our own two files and the folders they leave empty.
function Remove-MenuPlugin([string]$Dcs) {
  $dir = Get-MenuDir $Dcs
  if (-not (Test-Path -LiteralPath $dir)) { return '' }
  if ((Get-Item -LiteralPath $dir -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) { return "$dir is a link: left alone" }
  try {
    foreach ($f in $Script:MenuFiles) { $p = Join-Path $dir $f; if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force -Confirm:$false -ErrorAction Stop } }
    foreach ($d in (Join-Path $dir 'Options'), $dir) { if ((Test-Path -LiteralPath $d) -and -not @(Get-ChildItem -LiteralPath $d -Force).Count) { Remove-Item -LiteralPath $d -Force -Confirm:$false -ErrorAction Stop } }
  } catch { return "$dir not removed: $($_.Exception.Message)" }
  if (Test-Path -LiteralPath $dir) { "$dir holds files that are not ours: left there" } else { '' }
}
# What was done or seen, one text each. $Before: the copy taken before DCS started. The sign-in is the pilot's: never written.
function Repair-MenuOptions([string]$Options, [string]$Before) {
  if (-not (Test-Path -LiteralPath $Options)) { return "no $Options" }
  $e = [Text.Encoding]::Latin1; $t = $e.GetString([IO.File]::ReadAllBytes($Options))   # byte for byte, whatever its encoding
  $x = [regex]::Replace($t, "(?m)^[ \t]*\[`"$Script:MenuId`"\][ \t]*=[ \t]*\{\s*\},?[ \t]*(\r?\n|\z)", '')
  if ($x -ne $t) { [IO.File]::WriteAllBytes($Options, $e.GetBytes($x)); "our empty entry taken out of options.lua" }
  if ($x.Contains("`"$Script:MenuId`"")) { "options.lua still names $Script:MenuId and the entry is not empty: look at it" }
  if (Test-Path -LiteralPath $Before) {
    $rx = '\["autologin"\]\s*=\s*(\w+)'; $was = [regex]::Match($e.GetString([IO.File]::ReadAllBytes($Before)), $rx).Groups[1].Value; $is = [regex]::Match($x, $rx).Groups[1].Value
    if ($was -ne $is) { "DCS changed its own automatic sign-in (autologin) from '$was' to '$is' in this start: not put back, the pilot has to know" }
  }
}

# The state file as the menu script writes it, whole ("end=1"), else $null.
function Read-MenuState([string]$Path) {
  try { $fs = [IO.File]::Open($Path, 'Open', 'Read', 'ReadWrite,Delete'); try { $t = (New-Object IO.StreamReader($fs)).ReadToEnd() } finally { $fs.Dispose() } } catch { return $null }
  $h = @{}; foreach ($l in $t -split "`r?`n") { $k, $v = $l -split '=', 2; if ($null -ne $v) { $h[$k] = $v } }
  if ($h['end'] -eq '1' -and $h['phase']) { [pscustomobject]@{ phase = $h['phase']; ticks = [string]$h['ticks']; login = [string]$h['login']; note = [string]$h['note']; why = [string]$h['why'] } }
}
function Format-MenuState($S) { if (-not $S) { 'nothing heard from the menu' } else { "menu '$($S.phase)'$(if ($S.why) { ": $($S.why)" }), sign-in $($S.login)$(if ($S.note) { ", $($S.note)" })" } }

# -> the state 'ready'. $Gone: DCS is no longer there; $Look: on every turn (DCS in front); $Log: dcs.log's text; $Say: a line for the round's log.
# Limits in seconds: First = nothing heard at all; Up = the menu not free; Blocked = the same kind of obstacle without a break; Still = the state no
# longer moves while the menu is there (a window that holds the menu stops its clock); StillLoad = the same before the menu, when DCS is loading.
function Wait-Menu([string]$Flag, [scriptblock]$Gone, [scriptblock]$Look, [scriptblock]$Log, [scriptblock]$Say, [hashtable]$Limits = @{}) {
  $lim = @{ First = 120; Up = 240; Blocked = 15; Still = 20; StillLoad = 90; PollMs = 500 }; foreach ($k in $Limits.Keys) { $lim[$k] = $Limits[$k] }
  $all = [Diagnostics.Stopwatch]::StartNew(); $moved = [Diagnostics.Stopwatch]::StartNew(); $blocked = $null; $s = $null; $said = ''
  while ($true) {
    $n = Read-MenuState "$Flag.state"
    if ($n) { if (-not $s -or $n.ticks -ne $s.ticks -or $n.phase -ne $s.phase) { $moved.Restart() }; $s = $n }
    $txt = Format-MenuState $s
    if ($s -and $txt -ne $said) { $said = $txt; & $Say "menu start: $txt ($([int]$all.Elapsed.TotalSeconds) s)" }
    if (& $Gone) { throw "DCS is gone while the rig waited for the main menu ($txt)" }
    if (-not $s) {
      if ($all.Elapsed.TotalSeconds -gt $lim.First) {
        $on = [string](& $Log) -match 'rig menu: on \('
        throw "menu start: nothing heard from the menu in $($lim.First) s: $(if ($on) { 'DCS loaded the menu script but never ran its clock' } else { "DCS did not load the menu script (no 'rig menu: on' in dcs.log)" })"
      }
    } else {
      if ($s.phase -eq 'ready') { return $s }
      if ($s.phase -eq 'failed') { throw "menu start: $($s.why)" }
      if ($s.phase -ne 'blocked') { $blocked = $null } elseif (-not $blocked) { $blocked = [Diagnostics.Stopwatch]::StartNew() }
      elseif ($blocked.Elapsed.TotalSeconds -gt $lim.Blocked) { throw "menu start: the main menu is not free, $($s.why)" }
      $still = $(if ($s.phase -eq 'wait') { $lim.StillLoad } else { $lim.Still })
      if ($moved.Elapsed.TotalSeconds -gt $still) { throw "menu start: the menu stands still for $still s, perhaps a window that wants an answer (last: $txt)" }
    }
    if ($all.Elapsed.TotalSeconds -gt $lim.Up) { throw "menu start: the main menu was not free within $($lim.Up) s (last: $txt)" }
    & $Look; Start-Sleep -Milliseconds $lim.PollMs
  }
}
# The safe tree pin prepares its places at a draw in the menu: a load sent before that is not a pilot's start. True when the ini this DCS reads has
# [D3D] BillboardPinAtCreation=1 and the payload it loads is one that says so (an older pin has no such line).
$Script:PinLine = 'vb pin: places prepared outside a mission load: 8192'
function Test-MenuPin([string]$IniText, [string]$Payload) {
  $sec = [regex]::Match($IniText, '(?ims)^\[D3D\][ \t]*\r?$(.*?)(?=^\[|\z)').Groups[1].Value
  if ([regex]::Match($sec, '(?im)^[ \t]*BillboardPinAtCreation[ \t]*=[ \t]*(\d+)').Groups[1].Value -ne '1') { return $false }
  if (-not $Payload -or -not (Test-Path -LiteralPath $Payload -PathType Leaf)) { throw "menu start: the safe pin's key is on and its payload is not there: '$Payload'" }
  [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($Payload)).Contains('vb pin: places prepared ', [StringComparison]::Ordinal)
}
# -> the line. $Log: the text of THIS start's module log ('' while there is none).
function Wait-MenuPin([string]$Flag, [scriptblock]$Log, [scriptblock]$Gone, [scriptblock]$Look, [double]$MaxSec = 120, [int]$PollMs = 500) {
  $sw = [Diagnostics.Stopwatch]::StartNew()
  while ($true) {
    $t = [string](& $Log); $m = [regex]::Match($t, '(?m)^.*' + [regex]::Escape($Script:PinLine) + '\b.*$'); if ($m.Success) { return $m.Value.Trim() }
    if (& $Gone) { throw 'DCS is gone while the rig waited in the main menu for the safe pin''s places' }
    $s = Read-MenuState "$Flag.state"; if ($s -and $s.phase -eq 'failed') { throw "menu start: $($s.why)" }
    if ($sw.Elapsed.TotalSeconds -gt $MaxSec) {
      $last = @([regex]::Matches($t, '(?m)^.*vb pin: .*$')) | Select-Object -Last 1
      throw "menu start: no `"$Script:PinLine`" in the module's log within $MaxSec s of the free menu ($(if ($last) { "its last line about the pin: $($last.Value.Trim())" } else { 'no line about the pin at all' }))"
    }
    & $Look; Start-Sleep -Milliseconds $PollMs
  }
}
function Send-MenuLoad([string]$Flag,[scriptblock]$Gone, [double]$MaxSec = 20) {
  [IO.File]::WriteAllText("$Flag.go", "load`n"); $sw = [Diagnostics.Stopwatch]::StartNew()
  while ($true) {
    $s = Read-MenuState "$Flag.state"
    if ($s -and $s.phase -eq 'loading') { return }
    if ($s -and $s.phase -eq 'failed') { throw "menu start: $($s.why)" }
    if (& $Gone) { throw "DCS is gone while the menu was asked for the mission ($(Format-MenuState $s))" }
    if ($sw.Elapsed.TotalSeconds -gt $MaxSec) { throw "menu start: the menu did not take the mission within $MaxSec s ($(Format-MenuState $s))" }
    Start-Sleep -Milliseconds 250
  }
}
# $true: DCS heard it (or is gone), the way out has begun. $false: nothing answered within $MaxSec, or its call failed.
function Send-MenuQuit([string]$Flag, [scriptblock]$Gone, [double]$MaxSec = 20) {
  [IO.File]::WriteAllText("$Flag.quit", "quit`n"); $sw = [Diagnostics.Stopwatch]::StartNew()
  while ($true) {
    if (& $Gone) { return $true }
    $s = Read-MenuState "$Flag.state"
    if ($s -and $s.phase -eq 'leaving') { return $true }
    if ($sw.Elapsed.TotalSeconds -gt $MaxSec -or ($s -and $s.phase -eq 'failed' -and $s.why -like 'the exit call*')) { return $false }
    Start-Sleep -Milliseconds 250
  }
}
# '' or why the load that was asked for will never end (for the wait on "loadMission Done").
function Get-MenuLoadFailure([string]$Flag, [string]$LogText) {
  $s = Read-MenuState "$Flag.state"
  if ($s -and $s.phase -eq 'failed') { return "menu start: $($s.why)" }
  $m = [regex]::Match($LogText, '(?m)^.*MISSION LOAD FAILURE.*$'); if ($m.Success) { return "menu start: DCS could not load the mission: $($m.Value.Trim())" }
  ''
}
