#Requires -Version 7
# test-background.ps1 (2026-12-16): background.ps1 and its places in the runner, with stubs. No DCS, no Pimax, no input. The sound part mutes pythonw.exe for seconds
# and puts it back; it plays silence.   pwsh -NoProfile -File test-background.ps1 [-Python <pythonw.exe>]
param([string]$Python = (Join-Path $env:LOCALAPPDATA 'Programs\Python\Python312\pythonw.exe'))
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'background.ps1')
$bad = 0; function Check([string]$N, [bool]$Ok, $D = '') { if (-not $Ok) { $script:bad++ }; Write-Host "$(if ($Ok) { 'ok  ' } else { 'FAIL' }) $N$(if (-not $Ok) { ": $D" })" }
$T = Join-Path ([IO.Path]::GetTempPath()) "bgtest-$PID"; New-Item -ItemType Directory $T | Out-Null
try {
  # ---- the desktop
  $e = ''; try { Assert-OwnDesktop } catch { $e = "$_" }; Check 'refuses on the pilot''s desktop' ($e -match "not on '$OwnDesktop'") $e
  [IO.File]::WriteAllText("$T\win.py", @'
import ctypes as C, ctypes.wintypes as W, json, sys, time
u = C.windll.user32; u.CreateWindowExW.restype = W.HWND; u.GetForegroundWindow.restype = W.HWND
h = u.CreateWindowExW(0, 'Static', 'stub', 0x10CF0000, 50, 50, 800, 600, None, None, None, None); H = W.HWND(h)
r = {'front': bool(u.SetForegroundWindow(H))}; u.ShowWindow(H, 9); u.BringWindowToTop(H); p = W.POINT(); r['cursor'] = bool(u.GetCursorPos(C.byref(p)))
m = W.MSG(); t = time.time(); r['keys'] = 0; r['isfront'] = 0
while time.time() - t < 5:
    while u.PeekMessageW(C.byref(m), None, 0, 0, 1): u.DispatchMessageW(C.byref(m))
    r['keys'] += any(u.GetAsyncKeyState(v) & 0x8000 for v in (1, 2, 16, 17)); r['isfront'] += u.GetForegroundWindow() == h; time.sleep(0.02)
json.dump(r, open(sys.argv[1], 'w'))
'@)
  [IO.File]::WriteAllText("$T\round.ps1", ". '$(Join-Path $PSScriptRoot 'background.ps1')'; Assert-OwnDesktop; 'round speaks'; `$p = Start-Process '$Python' -ArgumentList '-I', '$T\win.py', '$T\win.json' -PassThru; Start-Sleep 2; `$p.Refresh(); Set-Content '$T\seen.txt' ([string](`$p.MainWindowHandle -ne 0) + ' ' + ((`$p.Id) -in [Rig.D]::WindowPids())); `$p.WaitForExit(); exit 7")
  $o = Start-OnOwnDesktop @('-NoProfile', '-File', "$T\round.ps1") "$T\round.log" "$T\front.tsv"
  Check 'the round ran over there, its exit code came back' ($o.code -eq 7) ($o | Out-String); Check 'nothing of ours was in front' ($o.oursSec -eq 0 -and (Get-Content "$T\front.tsv" -Raw) -notmatch 'ours') (Get-Content "$T\front.tsv" -Raw)
  Check 'its words are in the log' ((Get-Content "$T\round.log" -Raw) -match 'round speaks')
  $w = Get-Content "$T\win.json" -Raw | ConvertFrom-Json; Check 'a window there gets no front, no mouse place and no keys' (-not $w.front -and -not $w.isfront -and -not $w.cursor -and -not $w.keys) ($w | Out-String)
  Check 'the rig over there sees that window (so it can close DCS)' ((Get-Content "$T\seen.txt") -eq 'True True') (Get-Content "$T\seen.txt")
  Check 'who is in front: ours by descent' ((Get-FrontName $PID $PID) -like 'ours*'); Check 'who is in front: the pilot unnamed' ((Get-FrontName (Get-Process explorer)[0].Id 1) -eq 'pilot')
  # ---- room
  $need = @{ privateMb = 29400; gpuMb = 18400 }; $now = [pscustomobject]@{ ramMb = 48600; commitMb = 60000; gpuUsedMb = 4000; gpuTotalMb = 32607 }
  Check 'room: as on 2026-12-16 15:50' (-not @(Test-Room $need $now).Count); Check 'room: heavy Germany refused' (@(Test-Room @{ privateMb = 48500; gpuMb = 21000 } $now).Count -eq 1)
  $now.gpuUsedMb = 12000; Check 'room: GPU full' ("$(Test-Room $need $now)" -match '^GPU memory'); Check 'room: no need named' ("$(Test-Room $null $now)" -match 'no memory need')
  $s = @{}; $at = Get-Date; $low = [pscustomobject]@{ ramMb = 3000; commitMb = 9000; gpuUsedMb = 0; gpuTotalMb = 0 }; $fine = [pscustomobject]@{ ramMb = 9000; commitMb = 9000; gpuUsedMb = 0; gpuTotalMb = 0 }
  Check 'low: not at once' ((Step-Room $s $low $at) -eq ''); Check 'low: a better look starts again' ((Step-Room $s $fine $at.AddSeconds(9)) -eq '' -and (Step-Room $s $low $at.AddSeconds(11)) -eq ''); Check 'low for 10 s: out' ((Step-Room $s $low $at.AddSeconds(21)) -match '^memory low for 10 s: RAM')
  $s = @{}; $g = [pscustomobject]@{ ramMb = 9000; commitMb = 9000; gpuUsedMb = 32000; gpuTotalMb = 32607 }; $null = Step-Room $s $g $at; Check 'low GPU memory stays known between two looks' ((Step-Room $s $fine $at.AddSeconds(10)) -match 'GPU memory: 607')
  # ---- which scenario
  $sc = [pscustomobject]@{ background = [pscustomobject]$need; arms = @([pscustomobject]@{ name = 'a'; schedule = @([pscustomobject]@{ do = 'wait' }, [pscustomobject]@{ do = 'restart' }) }) }
  Check 'scenario: smoke steps pass' (-not @(Get-BackgroundBar $sc $null @('key')).Count) (Get-BackgroundBar $sc $null @('key'))
  $sc.arms[0].schedule += [pscustomobject]@{ do = 'key' }, [pscustomobject]@{ do = 'startcheck' }; Check 'scenario: a key and a timing step barred' (@(Get-BackgroundBar $sc $null @('key')).Count -eq 2)
  Check 'scenario: silent one barred' ("$(Get-BackgroundBar ([pscustomobject]@{ arms = @() }) $null @())" -match 'not for the background')
  # ---- sound
  [IO.File]::WriteAllText("$T\quiet.py", "import wave, winsound`np = r'$T\quiet.wav'`nw = wave.open(p, 'wb'); w.setnchannels(2); w.setsampwidth(2); w.setframerate(48000); w.writeframes(bytes(48000 * 4 * 6)); w.close()`nwinsound.PlaySound(p, winsound.SND_FILENAME)`n")
  function Play { $p = Start-Process $Python -ArgumentList '-I', "$T\quiet.py" -PassThru; Start-Sleep -Milliseconds 1500; $p }
  $owed = "$T\owed.txt"; $lib = Join-Path $PSScriptRoot 'background.ps1'
  function Helper([int]$Id) { $sh = [hashtable]::Synchronized(@{ back = $false; done = $false; said = ''; found = 0; bad = 0 }); [pscustomobject]@{ share = $sh; job = (Start-ThreadJob -ScriptBlock $MuteSampler -ArgumentList $lib, $sh, $Id, $owed) } }
  $p = Play; $was = [Rig.A]::State($p.Id)
  if ($was -ne 'on') { Check 'sound: this PC plays the stub unmuted' $false "state '$was': sound part not run" } else {
    $h = Helper $p.Id; Start-Sleep 1; Check 'sound: muted, debt noted' ([Rig.A]::State($p.Id) -eq 'muted' -and (Test-Path $owed)) ([Rig.A]::State($p.Id))
    Wait-MuteBack $h.share; Check 'sound: back before the end, debt gone' ([Rig.A]::State($p.Id) -eq 'on' -and -not (Test-Path $owed) -and $h.share.done -and -not $h.share.bad) $h.share.said
    $p.Kill(); $null = $h.job | Wait-Job -Timeout 5; $p = Play; Check 'sound: on at the next start' ([Rig.A]::State($p.Id) -eq 'on')
    $h = Helper $p.Id; Start-Sleep 1; $p.Kill(); $null = $h.job | Wait-Job -Timeout 5; Check 'sound: died while muted: said, debt stays' ($h.share.said -match 'ENDED WHILE MUTED' -and (Test-Path $owed)) $h.share.said
    $p = Play; $h = Helper $p.Id; Start-Sleep 1; Wait-MuteBack $h.share; $p.Kill(); $p = Play; Check 'sound: the next flight pays the debt' ([Rig.A]::State($p.Id) -eq 'on' -and -not (Test-Path $owed)) $h.share.said; $p.Kill()
  }
  # ---- the runner's own thread ends DCS on the pilot's stop (its block as it is, only the program's name is a stub's)
  $src = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'run-scenario-fgdiag.ps1'))
  $ast = [Management.Automation.Language.Parser]::ParseInput($src, [ref]$null, [ref]$null)
  $blk = $ast.Find({ param($n) $n -is [Management.Automation.Language.AssignmentStatementAst] -and $n.Left.Extent.Text -eq '$SafetySampler' }, $true).Right.Extent.Text
  $txt = $blk.Substring(1, $blk.LastIndexOf('}') - 1).Replace('Get-Process DCS ', 'Get-Process DcscStub ')
  Copy-Item "$env:WINDIR\System32\ping.exe" "$T\DcscStub.exe"
  foreach ($case in 'takes the menu''s way out', 'does not answer') {
    $r = Join-Path $T ("run-$($case.Length)"); New-Item -ItemType Directory $r | Out-Null; [IO.File]::WriteAllText("$r\menu.flag", 'x')
    $stub = Start-Process "$T\DcscStub.exe" -ArgumentList '-n', '60', '127.0.0.1' -WindowStyle Hidden -PassThru
    $bg = @{ lib = $lib; stop = "$r\stop.flag"; mute = [hashtable]::Synchronized(@{ back = $false; done = $true }) }
    $j = Start-ThreadJob -ScriptBlock ([scriptblock]::Create($txt)) -ArgumentList $r, "$r\none.log", "$r\none2.log", "$r\end.flag", (Join-Path $PSScriptRoot 'vramguard.ps1'), '', $bg
    Start-Sleep 4; $alive = -not $stub.HasExited; $sw = [Diagnostics.Stopwatch]::StartNew(); [IO.File]::WriteAllText("$r\stop.flag", 'stop')
    while (-not (Test-Path "$r\menu.flag.quit") -and $sw.Elapsed.TotalSeconds -lt 10) { Start-Sleep -Milliseconds 50 }; $asked = $sw.Elapsed.TotalSeconds
    if ($case -like 'takes*') { $stub.Kill() }; $null = $stub.WaitForExit(25000); $gone = $sw.Elapsed.TotalSeconds; Start-Sleep 1; [IO.File]::WriteAllText("$r\end.flag", ''); $null = $j | Wait-Job -Timeout 10
    $said = Get-Content "$r\live-logs\background-stop.txt" -Raw -ErrorAction SilentlyContinue
    Check "stop, DCS $case`: asked after $($asked.ToString('0.0')) s, gone after $($gone.ToString('0.0')) s" ($alive -and $asked -lt 5 -and $gone -lt 22 -and $said -match 'stopped by the pilot' -and $said -match 'gone: True' -and (Test-Path "$r\live-logs\background.tsv")) "$said $(Receive-Job $j 2>&1 | Out-String)"
    if ($case -like 'does*') { Check 'stop: not ended before its 15 s' ($gone -gt 14) $gone }
  }
  # ---- asleep or not: the runner's own function on the two lines that ended the first trial (20261216-1618)
  $old = $env:LOCALAPPDATA
  try {
    $env:LOCALAPPDATA = "$T\app"; New-Item -ItemType Directory "$T\app\Pimax\runtime" | Out-Null; $QvLog = "$T\qv.log"; $DcsLog = "$T\none.log"; $d0 = (Get-Date).Date.AddHours(10)
    foreach ($n in 'Read-Shared', 'ConvertTo-LogTimes', 'Test-ModuleLog', 'Get-AwakeState') { . ([scriptblock]::Create($ast.Find({ $args[0] -is [Management.Automation.Language.FunctionDefinitionAst] -and $args[0].Name -eq $n }, $true).Extent.Text)) }
    function Look([bool]$Back, [int]$Screen, [string]$Lines) {
      $Background = $Back; $Script:MinFps = 15; $Script:LastScreen = $null
      [IO.File]::WriteAllText("$T\app\Pimax\runtime\pvr_srv_log_1.txt", "[x] m_screen_state: $Screen`n"); [IO.File]::WriteAllText($QvLog, $Lines); (Get-Item $QvLog).LastWriteTime = $d0.AddHours(1)
      Get-AwakeState $d0 $d0 2
    }
    $two = "10:02:49.362 perf: fps=9.7 ft`n10:03:09.597 perf: fps=9.4 ft`n"
    $r = Look $true 1 $two; Check 'awake: the map visit does not end a background flight' ($r.ok) $r.why
    $r = Look $false 1 $two; Check 'awake: in front it still does' (-not $r.ok -and $r.why -eq 'fps 9.7/9.4') $r.why
    $r = Look $true 0 $two; Check 'awake: the display off ends it' (-not $r.ok -and $r.why -match 'm_screen_state 0') $r.why
    $r = Look $true 1 ($two + "10:03:10.000 xr: session left FOCUSED`n"); Check 'awake: the session lost ends it' (-not $r.ok -and $r.why -eq 'session left FOCUSED') $r.why
    $r = Look $true 1 "10:00:01.000 x`n"; Check 'awake: no frame yet is not awake' (-not $r.ok) $r.why
  } finally { $env:LOCALAPPDATA = $old }
  # ---- nothing in the runner reaches the pilot's keys, mouse or windows around the block
  $raw = @($src -split "`n" | Where-Object { $_ -match '\[Rig\.W\]::(keybd_event|mouse_event|SetCursorPos|SetForegroundWindow|SwitchToThisWindow)' })
  $inFocus = [regex]::Match($src, '(?ms)^function Focus-Window.*?^}').Value
  Check 'keys and mouse only through Rig.S' (-not @($raw | Where-Object { $_ -match 'keybd|mouse_event|SetCursorPos' }).Count) ($raw -join '|'); Check 'the front only in Focus-Window, which is shut' (-not @($raw | Where-Object { -not $inFocus.Contains($_.Trim()) }).Count -and $inFocus -match '^[^\n]*\n\s*if \(\$Background\) \{ return \$null \}') ($raw -join '|')
  Check 'Rig.S is shut in all three' (([regex]::Matches($src, 'if \(Off\) return')).Count -eq 3)
} finally { Get-Process DcscStub -ErrorAction SilentlyContinue | Stop-Process -Force; Start-Sleep 1; Remove-Item -LiteralPath $T -Recurse -Force -ErrorAction SilentlyContinue }
Write-Host "$bad failed"; exit $(if ($bad) { 1 } else { 0 })
