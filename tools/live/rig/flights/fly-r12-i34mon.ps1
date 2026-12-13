#Requires -Version 7
# fly-r12-i34mon.ps1 (2026-12-13, written before any flight): GitHub #34, the 2D / monitor "castle wall" (fps stepping in a
# regular square wave ~65 / 80 / 100 under an outside 100 fps cap with Engine Optimizations on, flat 100 with it off). Tests,
# does not assume, that a periodic controller of the module fights the cap. THREE monitor starts (desktop profile, no headset),
# the pilot's profile copy with desktop=true, freeVram / lowerMonitor false, Engine Optimizations on; DCS maxFPS = -MaxFps
# (100) written into options.lua for the session and put back byte for byte after it (KNOWN DIFFERENCE from the user: his cap
# is the NVIDIA panel's, which is not changed on this PC; DCS's own limiter sits in DCS, not in the driver); the deployed
# DcsQvCull.ini gets [Log] PerfIntervalSec=1; a steady mission (F-4E Iraq ramp, the 0.7.4 monitor check's), F1 (autostart),
# -ArmSec (180) of flight after FLY per arm:
#   eng   engine on, governor as shipped           gov0  engine on, [Governor] Enabled=0
#   off   engine on at load, kill switch Alt+Shift+F11 at FLY + 20 s (module loaded, engine off; confirmed from the log)
# DCS in front is sampled every 2 s (foreground.tsv). Read-out: readout_i34mon.py (rule pre-registered in its docstring).
# State: validation-08 backup.ps1 / finish.ps1 (the pilot's profile re-applied with the CLI that had applied it), as
# rel074\fly-monitor.ps1 (Steam DCS: the launch.json environment, SteamAppId). Takes artifacts\.lane\quiet.lock itself.
# ~19 min. Output: live\i34mon\<stamp>\{eng,gov0,off}\ + readout-i34mon.md / .json, live\i34mon\last-i34mon.json.
#   pwsh -NoProfile -File fly-r12-i34mon.ps1 -Trial <package> -Commit <sha prefix> [-MaxFps 100] [-ArmSec 180]
#        [-Only eng,gov0,off] [-Mission <miz>] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [int]$MaxFps = 85, [int]$ArmSec = 180,   # 2026-12-13 before any flight: 85, under this PC's 90 fps outside cap (earlier monitor starts ran 90/1 at maxFPS 300); the user caps 100 under a natural 110-115
  [string]$Only = 'eng,gov0,off',
  [string]$Mission = 'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\missions\iraq_dusk\F-4_IA_Iraq_Takeoff_1730.miz',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'i34mon'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_i34mon.py'
$ReaderSha = 'b2037257998e9ea0'      # readout_i34mon.py as pre-registered 2026-12-13 (tests test_readout_i34mon.py 78884db4353fe115)
$V8 = Join-Path $Main 'artifacts\validation-08\tools'
$SG = Join-Path ([Environment]::GetFolderPath('UserProfile')) 'Saved Games\DCS'
$DcsLog = Join-Path $SG 'Logs\dcs.log'; $QvLog = Join-Path $SG 'Scripts\DcsQvCull\DcsQvCull.log'; $QvIni = Join-Path $SG 'Scripts\DcsQvCull\DcsQvCull.ini'
$App = Join-Path $env:LOCALAPPDATA 'DcsControl'
$arms = @($Only -split ',' | Where-Object { $_ -in 'eng', 'gov0', 'off' })
function Read-Shared([string]$p) { try { $fs = [IO.File]::Open($p, 'Open', 'Read', 'ReadWrite,Delete'); try { (New-Object IO.StreamReader($fs)).ReadToEnd() } finally { $fs.Dispose() } } catch { '' } }
function Set-IniKey([string]$Path, [string]$Sec, [string]$Key, [string]$Val) {
  $ls = [Collections.Generic.List[string]]::new(); if (Test-Path -LiteralPath $Path) { $ls.AddRange([string[]](Get-Content -LiteralPath $Path)) }
  $i = $ls.FindIndex([Predicate[string]] { param($l) $l.Trim() -ieq "[$Sec]" })
  if ($i -lt 0) { $ls.Add("[$Sec]"); $ls.Add("$Key=$Val") }
  else {
    $j = $i + 1; $done = $false
    while ($j -lt $ls.Count -and -not $ls[$j].Trim().StartsWith('[')) { if ($ls[$j] -match "^\s*$([regex]::Escape($Key))\s*=") { $ls[$j] = "$Key=$Val"; $done = $true; break }; $j++ }
    if (-not $done) { $ls.Insert($i + 1, "$Key=$Val") }
  }
  [IO.File]::WriteAllLines($Path, $ls)
}

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit, arms $($arms -join ','), maxFPS $MaxFps, $ArmSec s per arm)"
Test-Machine $soft
$t = Test-Trial $Trial @('hotkey: engine optimizations', 'governor: off')
$need = [ordered]@{ 'mission (steady, monitor-proven 12-02)' = $Mission; 'validation-08 backup.ps1' = (Join-Path $V8 'backup.ps1'); 'validation-08 finish.ps1' = (Join-Path $V8 'finish.ps1')
    'readout_i34mon.py' = $Reader; 'test_readout_i34mon.py' = (Join-Path $Live 'test_readout_i34mon.py'); 'draft.json (pilot profile)' = (Join-Path $App 'draft.json')
    'baseline.json' = (Join-Path $App 'originals\baseline.json') }
foreach ($k in $need.GetEnumerator()) { Row $k.Key $(if (Test-Path -LiteralPath $k.Value) { 'OK' } else { 'FAIL' }) $k.Value }
$rs = $(if (Test-Path -LiteralPath $Reader) { Sha $Reader } else { '' })
Row 'reader readout_i34mon.py' $(if ($rs.StartsWith($ReaderSha)) { 'OK' } else { 'WARN' }) "sha $(if ($rs) { $rs.Substring(0, 16) }) (pre-registered: $ReaderSha)"
if (-not (Test-Path -LiteralPath (Join-Path $Lane 'quiet.lock')) -and -not (Get-Process DCS -ErrorAction SilentlyContinue)) {
  $py = & py -3 -I -c "import sys; sys.path.insert(0, r'$Live'); import readout_i34mon; print('ok')" 2>&1 | Out-String
  Row 'reader import' $(if ($py.Trim() -eq 'ok') { 'OK' } else { 'FAIL' }) $py.Trim()
} else { Row 'reader import' 'INFO' 'skipped: lane busy (no python now)' }
$d = $null
try { $d = Get-Content -LiteralPath (Join-Path $App 'draft.json') -Raw | ConvertFrom-Json } catch { }
if ($d) {
  Row 'DCS executable' $(if (Test-Path -LiteralPath ([string]$d.dcs)) { 'OK' } else { 'FAIL' }) ([string]$d.dcs)
  Row 'options.lua' $(if (Test-Path -LiteralPath ([string]$d.options)) { 'OK' } else { 'FAIL' }) ([string]$d.options)
  Row 'pilot profile: Engine Optimizations' $(if ($d.profile.engineOptimizations -ne $false) { 'OK' } else { 'INFO' }) "engineOptimizations=$($d.profile.engineOptimizations) (the copy sets true)"
  if (Test-Path -LiteralPath ([string]$d.options)) {
    $ol = Get-Content -LiteralPath ([string]$d.options) -Raw
    $mf = [regex]::Match($ol, '\["maxFPS"\]\s*=\s*(\d+)'); $sy = [regex]::Match($ol, '\["sync"\]\s*=\s*(true|false)')
    Row 'options.lua maxFPS line' $(if ($mf.Success) { 'OK' } else { 'FAIL' }) "now $($mf.Groups[1].Value); the session writes $MaxFps and puts the file back byte for byte"
    Row 'options.lua vsync off' $(if ($sy.Success -and $sy.Groups[1].Value -eq 'false') { 'OK' } else { 'WARN' }) "sync=$($sy.Groups[1].Value) (vsync would be a second cap)"
  }
  $steam = [string]$d.dcs -match '\\steamapps\\'
  $bl = $null; try { $bl = Get-Content -LiteralPath (Join-Path $App 'originals\baseline.json') -Raw | ConvertFrom-Json } catch { }
  $lj = $(if ($bl) { $bl.current.entries | Where-Object { (Split-Path ([string]$_.path) -Leaf) -ieq 'launch.json' } | Select-Object -First 1 })
  $env0 = $(if ($lj -and (Test-Path -LiteralPath ([string]$lj.path))) { (Get-Content -LiteralPath ([string]$lj.path) -Raw | ConvertFrom-Json).environment })
  Row 'launch environment (Steam DCS needs SteamAppId)' $(if (-not $steam -or ($env0 -and $env0.SteamAppId)) { 'OK' } else { 'WARN' }) $(if ($env0) { "launch.json: $(($env0.PSObject.Properties | ForEach-Object Name) -join ' ')" } else { "no launch.json$(if ($steam) { ': SteamAppId 223750 set by the script' })" })
  Row 'engine hotkey binding' 'INFO' "DCSVR_ENGINE_HOTKEY=$(if ($env0) { $env0.DCSVR_ENGINE_HOTKEY } else { '(none)' }); the off arm presses Alt+Shift+F11 and needs the 'hotkey: engine optimizations OFF' line"
}
$hz = (Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue | Where-Object { $_.CurrentRefreshRate } | Select-Object -First 1).CurrentRefreshRate
Row 'monitor refresh' $(if ($hz -and $hz -gt $MaxFps) { 'OK' } else { 'WARN' }) "$hz Hz (the cap $MaxFps must sit under it; the module's cap list is 90 / 72 / 80 / 120 / 144 Hz / N: $MaxFps fps is $(if (@(90, 72, 80, 120, 144 | ForEach-Object { $h = $_; 1..4 | ForEach-Object { [Math]::Abs($h / $_ - $MaxFps) / ($h / $_) -le 0.015 } }) -contains $true) { '' } else { 'not ' })one of them)"
# earlier monitor starts on this PC (0.7.4 check): an outside 90 fps cap with maxFPS 300
$prev = @(Get-ChildItem -LiteralPath (Join-Path $Main 'artifacts\overnight\2026-12-02\rel074') -Directory -Filter 'monitor-*' -ErrorAction SilentlyContinue | ForEach-Object { Join-Path $_.FullName 'DcsQvCull.log' } | Where-Object { Test-Path -LiteralPath $_ })
$cap90 = @($prev | Where-Object { Select-String -LiteralPath $_ -SimpleMatch 'capped 90.0 fps = 90/1' -Quiet })
Row 'outside cap seen in earlier monitor starts' $(if ($cap90.Count -and $MaxFps -gt 90) { 'WARN' } else { 'OK' }) $(if ($cap90.Count) { "$($cap90.Count) of $($prev.Count) earlier monitor starts ran capped at 90 fps (90/1) with maxFPS 300: if that cap is still on, maxFPS $MaxFps does not bind and the reader says NOT RESOLVED (cap); -MaxFps 85 would sit under it" } else { 'none found' })
Row 'arms' $(if ($arms.Count) { 'OK' } else { 'FAIL' }) "$($arms -join ', '): $($arms.Count) DCS start(s), about $([Math]::Round($arms.Count * ($ArmSec + 160) / 60.0 + 2, 1)) min"
$md = @("# Pre-flight $Item $(Get-Date -Format 'yyyyMMdd-HHmm')", '', "trial: $Trial", '', '| check | state | detail |', '|---|---|---|') + $script:report + @('', "FAIL $($script:fails), WARN $($script:warns)")
[IO.File]::WriteAllLines((Join-Path $Out 'preflight.md'), $md)
Write-Host "pre-flight: FAIL $($script:fails), WARN $($script:warns) -> $(Join-Path $Out 'preflight.md')"
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($DryRun) { Write-Host "dry run: would fly $($arms -join ', ') ($ArmSec s each) with maxFPS $MaxFps; nothing started"; exit 0 }
if ($script:fails -and -not $Force) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }

# ---- the flight -------------------------------------------------------------------------------------------------------
Add-Type -Namespace I34 -Name W -MemberDefinition @'
[DllImport("user32.dll")] public static extern System.IntPtr GetForegroundWindow();
[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(System.IntPtr h, out uint pid);
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(System.IntPtr h);
[DllImport("user32.dll")] public static extern bool ShowWindow(System.IntPtr h, int cmd);
[DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, System.UIntPtr extra);
[DllImport("user32.dll")] public static extern uint MapVirtualKeyW(uint code, uint type);
'@
function Key([int]$Vk, [bool]$Up) { [I34.W]::keybd_event([byte]$Vk, [byte]([I34.W]::MapVirtualKeyW([uint32]$Vk, 0)), $(if ($Up) { 2 } else { 0 }), [UIntPtr]::Zero) }
function Front-Dcs($P) { $P.Refresh(); $h = $P.MainWindowHandle; if ($h -eq [IntPtr]::Zero) { return $false }; Key 0x12 $false; Key 0x12 $true; [I34.W]::ShowWindow($h, 9) | Out-Null; [I34.W]::SetForegroundWindow($h) | Out-Null; Start-Sleep -Milliseconds 300; $fp = 0; [I34.W]::GetWindowThreadProcessId([I34.W]::GetForegroundWindow(), [ref]$fp) | Out-Null; $fp -eq $P.Id }
$Root = Join-Path $Live "i34mon\$(Get-Date -Format 'yyyyMMdd-HHmm')"; New-Item -ItemType Directory -Force $Root | Out-Null
Copy-Item -LiteralPath (Join-Path $Out 'preflight.md') -Destination $Root -Force
$Script:Log = Join-Path $Root 'steps-agent.log'
function N($s) { $l = "{0:HH:mm:ss} {1}" -f (Get-Date), $s; Add-Content -LiteralPath $Script:Log $l; Write-Host $l }
$Lock = Join-Path $Lane 'quiet.lock'
if (Test-Path -LiteralPath $Lock) { N "quiet.lock held: $(Get-Content -LiteralPath $Lock -TotalCount 1): not flying"; exit 3 }
Set-Content -LiteralPath $Lock -Value "GitHub #34 monitor starts (fly-r12-i34mon.ps1) started $(Get-Date -Format HH:mm), expected $([int]($arms.Count * ($ArmSec + 160) / 60 + 3)) minutes"
$lockText = Get-Content -LiteralPath $Lock -Raw
$optBytes = $null; $optPath = $null
try { (Get-Process -Id $PID).PriorityClass = 'Normal' } catch { }
try {
  & (Join-Path $V8 'backup.ps1') -RunRoot $Root | ForEach-Object { N $_ }
  $d = Get-Content -LiteralPath (Join-Path $Root 'rig-state\draft.json') -Raw | ConvertFrom-Json
  $prof = $d.profile
  foreach ($kv in ([ordered]@{ desktop = $true; freeVram = $false; lowerMonitor = $false; engineOptimizations = $true }).GetEnumerator()) { $prof | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }
  $pf = Join-Path $Root 'profile.json'; [IO.File]::WriteAllText($pf, ($prof | ConvertTo-Json -Depth 10), $Utf8)
  $ao = & $t.Cli apply --profile $pf --dcs $d.dcs --options $d.options 2>&1 | Out-String; $code = $LASTEXITCODE
  Set-Content -LiteralPath (Join-Path $Root 'apply.txt') $ao
  N "apply (desktop=true, freeVram=false, lowerMonitor=false, engineOptimizations=true) with $($t.Cli): exit $code"
  if ($code -ne 0) { throw "apply failed: $(($ao.Trim() -split "`n" | Select-Object -Last 3) -join ' | ')" }
  if (-not (Test-Path -LiteralPath $QvIni)) { throw "no deployed DcsQvCull.ini at $QvIni after the apply (Engine Optimizations not installed?)" }
  $iniApplied = [IO.File]::ReadAllBytes($QvIni)
  $optPath = [string]$d.options; $optBytes = [IO.File]::ReadAllBytes($optPath)
  $ol = [IO.File]::ReadAllText($optPath)
  [IO.File]::WriteAllText($optPath, [regex]::Replace($ol, '(\["maxFPS"\]\s*=\s*)\d+', "`${1}$MaxFps"), $Utf8)
  N "options.lua maxFPS -> $MaxFps (bytes kept, put back after the session)"
  $env0 = $null
  $bl = Get-Content -LiteralPath (Join-Path $env:LOCALAPPDATA 'DcsControl\originals\baseline.json') -Raw | ConvertFrom-Json
  $lj = $bl.current.entries | Where-Object { (Split-Path ([string]$_.path) -Leaf) -ieq 'launch.json' } | Select-Object -First 1
  if ($lj -and (Test-Path -LiteralPath ([string]$lj.path))) { $env0 = (Get-Content -LiteralPath ([string]$lj.path) -Raw | ConvertFrom-Json).environment }
  foreach ($arm in $arms) {
    $ad = Join-Path $Root $arm; New-Item -ItemType Directory -Force $ad | Out-Null
    [IO.File]::WriteAllBytes($QvIni, $iniApplied)
    Set-IniKey $QvIni 'Log' 'PerfIntervalSec' '1'
    if ($arm -eq 'gov0') { Set-IniKey $QvIni 'Governor' 'Enabled' '0' }
    Copy-Item -LiteralPath $QvIni -Destination (Join-Path $ad 'DcsQvCull.flown.ini') -Force
    $rec = [ordered]@{ arm = $arm; cap = $MaxFps; monitorHz = $hz; mission = $Mission; trial = $Trial; commit = $Commit }
    $oldHead = (Read-Shared $DcsLog) -split "`n" | Select-Object -First 1
    $flag = Join-Path $ad 'autostart.flag'; Set-Content -LiteralPath $flag -Value "i34mon $arm"
    $psi = New-Object Diagnostics.ProcessStartInfo $d.dcs
    $psi.Arguments = "--force_disable_VR --mission `"$Mission`""; $psi.WorkingDirectory = Split-Path $d.dcs; $psi.UseShellExecute = $false
    if ($env0) { foreach ($p in $env0.PSObject.Properties) { $psi.EnvironmentVariables[$p.Name] = [string]$p.Value } }
    elseif ($d.dcs -match '\\steamapps\\') { $psi.EnvironmentVariables['SteamAppId'] = '223750'; $psi.EnvironmentVariables['SteamGameId'] = '223750' }
    $psi.EnvironmentVariables['DCSC_RIG_AUTOSTART'] = $flag
    $stopFg = Join-Path $ad 'foreground.stop'
    $proc = [Diagnostics.Process]::Start($psi); $rec.started = (Get-Date).ToString('s'); N "$arm`: DCS started pid $($proc.Id)"
    $fg = Start-Job -ArgumentList (Join-Path $ad 'foreground.tsv'), $stopFg, $proc.Id -ScriptBlock {
      param($Tsv, $Stop, $DcsPid)
      Add-Type -Namespace I34J -Name W -MemberDefinition '[DllImport("user32.dll")] public static extern System.IntPtr GetForegroundWindow(); [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(System.IntPtr h, out uint pid);'
      "time`tfront" | Set-Content -LiteralPath $Tsv -Encoding utf8
      $end = (Get-Date).AddMinutes(20)
      while (-not (Test-Path -LiteralPath $Stop) -and (Get-Date) -lt $end) {
        $fp = 0; [I34J.W]::GetWindowThreadProcessId([I34J.W]::GetForegroundWindow(), [ref]$fp) | Out-Null
        "$((Get-Date).ToString('yyyy-MM-ddTHH:mm:ss'))`t$(if ($fp -eq $DcsPid) { 1 } else { 0 })" | Add-Content -LiteralPath $Tsv -Encoding utf8
        Start-Sleep -Seconds 2
      }
    }
    try {
      $t0 = Get-Date; $fly = $null
      while (((Get-Date) - $t0).TotalSeconds -lt 480) {
        if ($proc.HasExited) { throw "DCS exited (code $($proc.ExitCode)) before flying" }
        $l = Read-Shared $DcsLog
        if (($l -split "`n" | Select-Object -First 1) -ne $oldHead -and $l -match 'rig autostart: flying') { $fly = Get-Date; break }
        Start-Sleep 3
      }
      if (-not $fly) { throw 'no "rig autostart: flying" within 480 s' }
      $rec.fly = $fly.ToString('s'); N "$arm`: FLY after $([int]($fly - $t0).TotalSeconds) s; DCS in front: $(Front-Dcs $proc)"
      $flyFor = $ArmSec
      if ($arm -eq 'off') {
        Start-Sleep 20
        foreach ($try in 1, 2) {
          $front = Front-Dcs $proc
          Key 0x12 $false; Key 0x10 $false; Key 0x7A $false; Start-Sleep -Milliseconds 80; Key 0x7A $true; Key 0x10 $true; Key 0x12 $true
          $rec["kill$try"] = (Get-Date).ToString('s'); N "$arm`: Alt+Shift+F11 sent (try $try, DCS in front $front)"
          $ok = $false; $tk = Get-Date
          while (((Get-Date) - $tk).TotalSeconds -lt 10) { if ((Read-Shared $QvLog) -match 'hotkey: engine optimizations OFF') { $ok = $true; break }; Start-Sleep 1 }
          if ($ok) { break }
        }
        $rec.killConfirmed = $ok; N "$arm`: kill switch $(if ($ok) { 'confirmed (engine optimizations OFF)' } else { 'NOT confirmed: the reader marks the arm INVALID' })"
      }
      Start-Sleep $flyFor
      $rec.closeAt = (Get-Date).ToString('s')
    } catch { $rec.error = "$_"; N "$arm`: FAILED: $_" }
    finally {
      Remove-Item -LiteralPath $flag -Force -ErrorAction SilentlyContinue
      if (-not $proc.HasExited) { $proc.CloseMainWindow() | Out-Null; if (-not $proc.WaitForExit(90000)) { N "$arm`: DCS did not close in 90 s: killed"; $proc | Stop-Process -Force -Confirm:$false; $rec.killedAtClose = $true } else { N "$arm`: DCS closed normally" } }
      New-Item -ItemType File -Force $stopFg | Out-Null; $fg | Wait-Job -Timeout 10 | Out-Null; $fg | Remove-Job -Force
      Start-Sleep 8
      Copy-Item -LiteralPath $DcsLog -Destination (Join-Path $ad 'dcs.log') -Force -ErrorAction SilentlyContinue
      Copy-Item -LiteralPath $QvLog -Destination (Join-Path $ad 'DcsQvCull.log') -Force -ErrorAction SilentlyContinue
      $crash = @(Get-ChildItem -LiteralPath (Join-Path $SG 'Logs') -Filter 'dcs.*.crash' -File -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $t0 })
      if ($crash.Count) { $rec.crash = $crash[0].Name; N "$arm`: DCS CRASH file $($crash[0].Name)" }
      [IO.File]::WriteAllText((Join-Path $ad 'run.json'), ($rec | ConvertTo-Json), $Utf8)
    }
  }
} catch { N "i34mon FAILED: $_"; Get-Process DCS -ErrorAction SilentlyContinue | ForEach-Object { $_.CloseMainWindow() | Out-Null; if (-not $_.WaitForExit(60000)) { $_ | Stop-Process -Force -Confirm:$false } } }
finally {
  if ($optBytes) { [IO.File]::WriteAllBytes($optPath, $optBytes); N "options.lua put back ($((Get-FileHash -LiteralPath $optPath -Algorithm SHA256).Hash.Substring(0, 12)))" }
  & pwsh -NoProfile -File (Join-Path $V8 'finish.ps1') -RunRoot $Root | ForEach-Object { N $_ }
  if ((Test-Path -LiteralPath $Lock) -and (Get-Content -LiteralPath $Lock -Raw) -eq $lockText) { Remove-Item -LiteralPath $Lock -Force -Confirm:$false; N 'quiet.lock removed' }
  N "I34MON DONE: DCS can be used again ($Root)"
}
try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch { }
& py -3 -I $Reader --run $Root --cap $MaxFps | Out-Host
$rr = $LASTEXITCODE
$vj = Join-Path $Root 'readout-i34mon.json'
$verdict = $(if (Test-Path -LiteralPath $vj) { [string](Get-Content -LiteralPath $vj -Raw | ConvertFrom-Json).verdict } else { 'NO READ-OUT' })
New-Item -ItemType Directory -Force (Join-Path $Live $Item) | Out-Null
[IO.File]::WriteAllText((Join-Path $Live "$Item\last-$Item.json"), ([ordered]@{ item = $Item; round = $Root; verdict = $verdict; at = (Get-Date).ToString('s') } | ConvertTo-Json), $Utf8)
Write-Host "VERDICT $Item`: $verdict"
exit $rr
