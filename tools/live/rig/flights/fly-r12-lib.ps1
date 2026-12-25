#Requires -Version 7
# fly-r12-lib.ps1 (2026-12-11): shared parts of the NEW r12 item runners (fly-r12-rcsmoke / -vbpin / -stock / -ofxr / -hud /
# -night / -soak / -submit). Dot-sourced. The same pre-flight / fill / fly / read-out steps as fly-r10-verify.ps1 (copied, not
# changed there): the scenario is written by the item script from template.json, the payload is trial-r12's own, copied to
# live\engine-<item>\payload\ (not in -PreflightOnly), the developer ini is live\engine-<item>\DcsQvCull.ini, the rig's round is
# fg-diag\runs\<stamp>. The rig (go-fgdiag.ps1) takes and releases the quiet lock itself and waits for builds / tests.
$ErrorActionPreference = 'Stop'
# -MenuStart of the item script that dot-sources this, and only that one: a script without the parameter starts with --mission, whatever its caller holds
$MenuStart = [bool](Get-Variable MenuStart -Scope 0 -ValueOnly -ErrorAction Ignore)
$Background = [bool](Get-Variable Background -Scope 0 -ValueOnly -ErrorAction Ignore)   # likewise: the pilot works at the PC while this flies (tools\background.ps1 of the rig)
# a script without the parameter would swallow the word and fly a normal flight in front of the pilot
if (-not $Background -and [Environment]::GetCommandLineArgs() -contains '-Background') { throw '-Background: this flight is not for the background (its rule rests on milliseconds, or it needs more memory than is free beside the pilot)' }
$Live = $PSScriptRoot
$Main = 'E:\Storage\Code Projects\DCSControl'
$FgDiag = Join-Path $Main 'artifacts\motion-study\fg-diag'
$Lane = Join-Path $Main 'artifacts\.lane'
$Missions = Join-Path $Main 'artifacts\gpu-review\live\missions'
$Ramp = Join-Path $Missions 'census_f4_germany_f2.miz'
$Heavy = Join-Path $Missions 'heavy_germany_f4.miz'
$R12Trial = Join-Path $Main 'artifacts\fable-audit-2026-12-07\trial-r12'
$R12Repo = Join-Path $Main '.claude\worktrees\r12-integ'
$R12Commit = 'bc02bccf'
$BgLib = Join-Path $FgDiag 'tools\background.ps1'
if ($Background) { if (-not (Test-Path -LiteralPath $BgLib)) { throw "-Background: the rig in use has no $BgLib" }; . $BgLib }
$Utf8 = New-Object Text.UTF8Encoding($false)
$script:report = [Collections.Generic.List[string]]::new()
$script:fails = 0; $script:warns = 0
. (Join-Path $PSScriptRoot 'mix.ps1')         # Test-Mix: research keys that exclude each other; Test-Turn: a turning leg that turns
. (Join-Path $PSScriptRoot 'candidate.ps1')   # Write-Last: the receipt carries the package's commit and the flown payload's hash

function New-OutDir([string]$Item, [switch]$Pre, [switch]$Dry) {
  $stamp = Get-Date -Format 'yyyyMMdd-HHmm'
  for ($k = 1; $k -le 50; $k++) {
    $cand = Join-Path $Live "filled-$Item-$stamp$(if ($k -gt 1) { "-$k" })$(if ($Pre) { '-pre' } elseif ($Dry) { '-dry' })"
    try { New-Item -ItemType Directory -Path $cand -ErrorAction Stop | Out-Null; return $cand } catch { if (-not (Test-Path -LiteralPath $cand)) { throw } }
  }
  throw "no free folder filled-$Item-$stamp[-2..-50]"
}
function Row([string]$What, [string]$State, [string]$Detail = '') {
  if ($State -eq 'FAIL') { $script:fails++ } elseif ($State -eq 'WARN') { $script:warns++ }
  $script:report.Add("| $What | $State | $($Detail -replace '\|', '/') |")
  $c = @{ OK = 'Green'; WARN = 'Yellow'; FAIL = 'Red'; INFO = 'Gray' }[$State]
  Write-Host ("{0,-5} {1}{2}" -f $State, $What, $(if ($Detail) { ": $Detail" })) -ForegroundColor $c
}
function Sha([string]$p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant() }
function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in $More.Keys) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function Mark([string]$L, [int]$Sec) { (Step 'mark' @{ label = $L }), (Step 'wait' @{ seconds = $Sec }) }
function Lead { @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
    (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 })) }
# The check of the first three minutes (TEST-METHOD.md #5): behind the settling, before the first block that counts. start_check.py knows what each item wants.
function StartCheck([string]$For) { @(Mark 'check 1' 20) + @(Mark 'check 2' 20) + @(Step 'startcheck' @{ item = $For; reader = '@@LIVE@@\start_check.py' }) }
function KeyStep([string]$Sec, [hashtable]$Set) { $o = [ordered]@{}; foreach ($k in $Set.Keys) { $o[$k] = [string]$Set[$k] }; Step 'engineini' @{ section = $Sec; set = $o } }
# A 10 s GPU queue trace as a rider on any frame-generation flight, at a moment when the step is fixed (2X for the open
# question; 2026-12-14, not flown). It hooks nothing in DCS; its own load is not priced, so never inside an A/B window. The
# 24 s cover the start and the stop of the sessions. After landing: etwcap.ps1 -ExportOnly <arm folder>\etw-<name>, then
# tools\etw\fgqueue.py <that folder> (--images 3 for a 3X window; its rules are in its header).
function GpuQueueRider([string]$Name = 'gpuqueue2x') {
  (Step 'mark' @{ label = $Name }),
  (Step 'sidescript' @{ script = '@@REPO@@\tools\etw\etwcap.ps1'; name = "etw-$Name"; seconds = 10; args = [ordered]@{ Profile = 'gpuqueue'; Export = 'later' } }),
  (Step 'wait' @{ seconds = 24 })
}
function Stamp-At($st) {   # the rig's sequential schedule: "at" only orders the steps
  # legs (the rig, final audit H 1.4c): every step after a 'restart' belongs to the next leg ("leg": N), "at" restarts per leg
  $i = 0; $w = 0; $leg = 1
  foreach ($s in $st) {
    $i++; $s | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force
    if ($leg -gt 1) { $s | Add-Member -NotePropertyName leg -NotePropertyValue $leg -Force } else { $s.PSObject.Properties.Remove('leg') }
    if ($s.do -eq 'wait') { $w += [int]$s.seconds }
    if ($s.do -eq 'restart') { $leg++; $i = 0 }
  }
  $w
}
# "seconds" is the rig's bound for the LAST leg, "tailSec" what is flown after the last step: 15 s, for the module's 10 s lines. Until 2026-12-16 "seconds"
# was the length of all legs, so a start with restarts flew on for 5 to 8 minutes. estSeconds: 55 s for each restart (load, awake, the mission's own view key).
$TailSec = 15
function New-Arm([string]$Name, [string]$Mission, $St, [hashtable]$Prof, [int]$Extra = 0) {
  # 2026-12-16 (Q43): with the focus area from Pimax Play these profile keys do nothing. Another resolution: the arm's 'quadviews' keys (focus_multiplier ...).
  $dead = @(@($Prof.Keys) | Where-Object { $_ -in 'quadFocusScale', 'peripheralScale', 'foveaWidth', 'foveaHeight' })
  if ($dead.Count -and $Prof.foveaSource -ne 'Profile') { throw "arm $Name sets $($dead -join ', '): no effect while the focus area comes from Pimax Play; use the arm's quadviews keys" }
  $w = Stamp-At $St; $n = @($St | Where-Object do -eq 'restart').Count
  $last = [int](@($St | Where-Object { $_.do -eq 'wait' -and [int]$(if ($_.leg) { $_.leg } else { 1 }) -eq $n + 1 }) | Measure-Object seconds -Sum).Sum
  $a = [pscustomobject][ordered]@{ name = $Name; options = @($false); mission = $Mission; seconds = [int](15 + $last + $Extra + $TailSec); tailSec = $TailSec; schedule = @($St) }
  if ($Prof) { $po = [ordered]@{ freeVram = $false; lowerMonitor = $false }; foreach ($k in $Prof.Keys) { $po[$k] = $Prof[$k] }; $a | Add-Member -NotePropertyName profileOverrides -NotePropertyValue ([pscustomobject]$po) -Force }
  $a | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int](5 + 15 + $w + 55 * $n + $TailSec + 20 + $(if (@($St | Where-Object do -match 'suite').Count) { $Extra } else { 0 }))) -Force
  $a
}
# The scenario from template.json: the pilot's FG / DLSS unless the arms override them; test flags always.
function New-Scenario([string]$Item, [string]$Measures, [string]$CannotJudge, $Arms, $Pre, [string[]]$Side, [string]$FgMode = 'pilot') {
  $s = Get-Content -LiteralPath (Join-Path $Live 'template.json') -Raw | ConvertFrom-Json
  $s.name = $Item; $s.mission = $Arms[0].mission; $s.measures = $Measures; $s.cannotJudge = $CannotJudge
  $po = $s.profileOverrides
  foreach ($n in 'frameGen', 'neuralRendering') { $po.PSObject.Properties.Remove($n) }
  foreach ($kv in ([ordered]@{ freeVram = $false; lowerMonitor = $false }).GetEnumerator()) { $po | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }
  $s.engineIniPre = [pscustomobject]$Pre
  $s.sideEffects = @($Side)
  $s | Add-Member -NotePropertyName fgMode -NotePropertyValue $FgMode -Force
  $s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
  $s | Add-Member -NotePropertyName arms -NotePropertyValue @($Arms) -Force
  $s | Add-Member -NotePropertyName flyOrder -NotePropertyValue @($Arms | ForEach-Object name) -Force
  $s.seconds = ($Arms | Measure-Object seconds -Maximum).Maximum
  $s | Add-Member -NotePropertyName keepDcsFront -NotePropertyValue (-not $Background) -Force
  if ($Background) {   # $BackgroundNeed: the item script's own word that its rule holds in the background, with the most DCS ever took there
    if (-not $BackgroundNeed) { throw "$Item has no `$BackgroundNeed: not for the background" }
    $s | Add-Member -NotePropertyName background -NotePropertyValue ([pscustomobject]$BackgroundNeed) -Force
    $po | Add-Member -NotePropertyName boostMoveBackgroundApps -NotePropertyValue $false -Force   # else the boost helper slows the pilot's browser
  }
  if ($MenuStart) { $s | Add-Member -NotePropertyName menuStart -NotePropertyValue $true -Force }   # the item script's own switch (2026-12-16): the first mission from DCS's main menu
  $s
}
# The rig in use can start from the main menu: the runner knows the key and its files are next to it (menu_start\, as in the runner's own check).
function Test-MenuStart {
  $t = Join-Path $FgDiag 'tools'; $rs = Join-Path $t 'run-scenario-fgdiag.ps1'
  $miss = @('menu-start.ps1', 'entry.lua', 'Options\optionsDb.lua' | Where-Object { -not (Test-Path -LiteralPath (Join-Path $t "menu_start\$_")) })
  if (-not (Select-String -LiteralPath $rs -SimpleMatch 'function Start-FromMenu' -Quiet)) { $miss += 'the runner in use does not know menuStart' }
  Row 'start from the main menu' $(if ($miss.Count) { 'FAIL' } else { 'OK' }) $(if ($miss.Count) { $miss -join ', ' } else { 'no --mission; the menu loads the first mission' })
}
function Test-Machine([string]$Soft) {
  foreach ($p in 'DCS', 'DcsControl') { if (Get-Process $p -ErrorAction SilentlyContinue) { Row "$p closed" $Soft "$p is running" } else { Row "$p closed" 'OK' } }
  $busy = Join-Path $Lane 'pilot-busy.flag'; $lock = Join-Path $Lane 'quiet.lock'
  if ($Background) { Test-BackgroundStart $Soft }
  elseif (Test-Path -LiteralPath $busy) { Row 'pilot-busy.flag absent' $Soft 'the pilot uses the PC: no flight' } else { Row 'pilot-busy.flag absent' 'OK' }
  if ((Test-Path -LiteralPath $lock) -and $env:DCSC_QUIET_LOCK_TOKEN -and (Get-Content -LiteralPath $lock -Raw) -match "token $([regex]::Escape($env:DCSC_QUIET_LOCK_TOKEN))") { Row 'quiet.lock absent' 'OK' 'held by the queue that started this' }
  elseif (Test-Path -LiteralPath $lock) { Row 'quiet.lock absent' $Soft "held: $((Get-Content -LiteralPath $lock -TotalCount 1))" } else { Row 'quiet.lock absent' 'OK' }
  $free = [Math]::Round((Get-PSDrive E).Free / 1GB)
  # 2026-12-16: the Tobii service and a TeamViewer session took up to 3.4 cores in flights and nobody knew. Named, never closed: that is the pilot's choice.
  $p0 = @{}; foreach ($p in Get-Process) { try { $p0["$($p.Id) $($p.ProcessName)"] = $p.TotalProcessorTime.TotalSeconds } catch { } }; $sw = [Diagnostics.Stopwatch]::StartNew(); Start-Sleep 2
  $hog = @(foreach ($p in Get-Process) { $k = "$($p.Id) $($p.ProcessName)"; if ($p.Id -ne $PID -and $p0.ContainsKey($k) -and $p.ProcessName -notmatch '^(DCS|System|dwm|csrss|audiodg|Memory Compression|pi_\w+|Pi(Service|Play|Platform)\w*|Pimax\w*)$') { try { $c = ($p.TotalProcessorTime.TotalSeconds - $p0[$k]) / $sw.Elapsed.TotalSeconds; if ($c -gt 0.3) { "$($p.ProcessName) $($c.ToString('0.0')) cores" } } catch { } } })
  $dis = @(Get-Disturbers); Row 'TobiiGameHub and a TeamViewer session closed' $(if ($dis.Count) { $(if ($Background) { 'WARN' } else { $Soft }) } else { 'OK' }) $(if ($dis.Count) { "$($dis -join ', ') is running: close it before a flight (no script closes it)" })
  Row 'other programs' $(if ($hog.Count) { 'WARN' } else { 'OK' }) $(if ($hog.Count) { $hog -join ', ' } else { 'none above 0.3 cores' })
  Row 'free disk on E:' $(if ($free -ge 20) { 'OK' } else { 'FAIL' }) "$free GB (20 GB wanted)"
}
# What a background flight asks of the PC, beside the rest of Test-Machine
function Test-BackgroundStart([string]$Soft) {
  Row 'pilot-busy.flag' 'INFO' '-Background: the pilot is at the PC and knows it'
  $st = Join-Path $Lane 'background-stop.flag'
  Row 'the pilot has not stopped it' $(if (Test-Path -LiteralPath $st) { $Soft } else { 'OK' }) $(if (Test-Path -LiteralPath $st) { "$st is there: ask him, then delete it" } else { 'STOP-DCS-BACKGROUND.cmd ends DCS at once' })
  $seen = Test-PimaxSeen -Here; Row 'Pimax Play not on the pilot''s desktop' $(if ($seen) { $Soft } else { 'OK' }) $(if ($seen) { 'close it: it can put itself in front' } else { 'the round opens its own, unseen' })
  Row 'Steam is running' $(if (Get-Process steam -ErrorAction SilentlyContinue) { 'OK' } else { $Soft }) ''
  $n = Get-RoomNow; $no = @(Test-Room $BackgroundNeed $n)
  Row 'room for DCS beside the pilot' $(if ($no.Count) { $Soft } else { 'OK' }) $(if ($no.Count) { $no -join '; ' } else { "RAM $($n.ramMb) MB free, GPU $($n.gpuTotalMb - $n.gpuUsedMb) MB free" })
  Row 'SAVE OPEN WORK FIRST' 'INFO' 'the blue screens of this PC came while DCS was loading'
}
function Test-Trial([string]$Trial, [string[]]$Strings) {
  $cli = Join-Path $Trial 'files\DcsVr.Cli.exe'
  Row 'trial CLI' $(if (Test-Path -LiteralPath $cli) { 'OK' } else { 'FAIL' }) $cli
  $man = Join-Path $Trial 'release-manifest.json'; $mc = ''
  if (Test-Path -LiteralPath $man) { $mc = [string](Get-Content -LiteralPath $man -Raw | ConvertFrom-Json).commit }
  Row 'release manifest' $(if ($mc.StartsWith($R12Commit)) { 'OK' } else { 'FAIL' }) "commit '$mc' (want r12/integ $R12Commit)"
  $pay = Join-Path $Trial 'files\components\dcsqvcull\DcsQvCullPayload.dll'
  Row 'trial payload' $(if (Test-Path -LiteralPath $pay) { 'OK' } else { 'FAIL' }) $(if (Test-Path -LiteralPath $pay) { "$pay (sha $((Sha $pay).Substring(0, 12)))" } else { "missing: $pay" })
  if ((Test-Path -LiteralPath $pay) -and $Strings) {
    $hay = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($pay))
    foreach ($s in $Strings) { Row "payload string '$s'" $(if ($hay.Contains($s, [StringComparison]::Ordinal)) { 'OK' } else { 'WARN' }) 'format strings may be split; the reader decides' }
  }
  @{ Cli = $cli; Payload = $pay }
}
function Test-Tools([hashtable]$Extra, [string[]]$Readers, [string[]]$Steps) {
  $tools = [ordered]@{ 'rig go-fgdiag.ps1' = Join-Path $FgDiag 'go-fgdiag.ps1'; 'rig runner' = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
    'live\early.py' = Join-Path $Live 'early.py'; 'live\exitrule.py' = Join-Path $Live 'exitrule.py' }
  foreach ($r in $Readers) { $tools["live\$r"] = Join-Path $Live $r }
  if ($Extra) { foreach ($k in $Extra.Keys) { $tools[$k] = $Extra[$k] } }
  foreach ($k in $tools.Keys) { Row $k $(if (Test-Path -LiteralPath $tools[$k]) { 'OK' } else { 'FAIL' }) $tools[$k] }
  $rs = $tools['rig runner']
  foreach ($n in @("'watchdog'", "'mark'", "'orbit'", 'function Keep-DcsFront') + @($Steps | ForEach-Object { "'$_'" })) {
    Row "rig runner has $n" $(if (Select-String -LiteralPath $rs -SimpleMatch $n -Quiet) { 'OK' } else { 'FAIL' }) ''
  }
  if ($MenuStart) { Test-MenuStart }
  if (-not (Test-Path -LiteralPath (Join-Path $Lane 'quiet.lock')) -and -not (Get-Process DCS -ErrorAction SilentlyContinue)) {
    $mods = ($Readers | ForEach-Object { [IO.Path]::GetFileNameWithoutExtension($_) }) -join ', '
    $py = & py -3 -I -c "import sys; sys.path.insert(0, r'$Live'); import early, exitrule, $mods; print('ok')" 2>&1 | Out-String
    Row 'reader imports' $(if ($py.Trim() -eq 'ok') { 'OK' } else { 'FAIL' }) $py.Trim()
  } else { Row 'reader imports' 'INFO' 'skipped: lane busy (no python now)' }
}
# Fill the placeholders, check the flags, write the playlist and preflight.md. Returns the playlist path.
# 2026-12-13 (r12f prep): -NoDevIni = the app's own deployment as it is (no developer payload / ini, no engine pre-keys;
# fly-r12-defprofile.ps1): no payload copy, and the check is the opposite one (engineDevMode false, no engineDevIni).
function Write-Filled([string]$Item, $S, [string]$Out, [string]$PaySrc, [switch]$PreflightOnly, [switch]$NoDevIni) {
  $eng = Join-Path $Live "engine-$Item"
  $payDst = Join-Path $eng 'payload\DcsQvCullPayload.dll'; $engIni = Join-Path $eng 'DcsQvCull.ini'
  if ($NoDevIni) { Row 'payload copy' 'INFO' "none: the app deploys the package's own payload ($PaySrc)" }
  elseif ($PreflightOnly) { Row 'payload copy' 'INFO' "-PreflightOnly: not copied ($PaySrc -> $payDst)" }
  else { New-Item -ItemType Directory -Force (Join-Path $eng 'payload') | Out-Null; Copy-Item -LiteralPath $PaySrc -Destination $payDst -Force; Row 'payload copy' 'OK' $payDst }
  $j = { param($v) ($v | ConvertTo-Json).Trim('"') }
  $map = [ordered]@{ '@@PAYLOAD@@' = (& $j $payDst); '@@ENGINE_INI@@' = (& $j $engIni); '@@REPO@@' = (& $j $R12Repo); '@@LIVE@@' = (& $j $Live) }
  $txt = $S | ConvertTo-Json -Depth 20
  foreach ($k in $map.Keys) { $txt = $txt.Replace($k, $map[$k]) }
  $fp = Join-Path $Out "$Item.json"
  [IO.File]::WriteAllText($fp, $txt, $Utf8)
  $left = @(Select-String -LiteralPath $fp -Pattern '@@[A-Z_]+@@' -AllMatches | ForEach-Object { $_.Matches.Value } | Sort-Object -Unique)
  Row 'placeholders filled' $(if ($left.Count) { 'FAIL' } else { 'OK' }) $(if ($left.Count) { "left: $($left -join ', ')" } else { $fp })
  $f = Get-Content -LiteralPath $fp -Raw | ConvertFrom-Json
  $mix = Test-Mix $f
  $turn = Test-Turn $f; Row 'the view turns where it should' $(if ($turn.Count) { 'FAIL' } else { 'OK' }) $($turn -join '; ')
  Row 'research keys' $(if ($mix.Count) { 'FAIL' } else { 'OK' }) $(if ($mix.Count) { $mix -join '; ' } else { 'one census at a time (mix.ps1)' })
  $bad = @(@($f.profileOverrides) + @($f.arms | ForEach-Object { $_.profileOverrides } | Where-Object { $_ }) | Where-Object { $_.freeVram -ne $false -or $_.lowerMonitor -ne $false })
  Row 'test flags' $(if ($bad.Count -or $f.keepDcsFront -eq $Background) { 'FAIL' } else { 'OK' }) "freeVram=false, lowerMonitor=false, keepDcsFront=$(-not $Background) (every arm)"
  if ($Background) { $bar = @(Get-BackgroundBar $f $null @('key')); Row 'may fly in the background' $(if ($bar.Count) { 'FAIL' } else { 'OK' }) ($bar -join '; ') }
  if ($NoDevIni) {
    $devOff = $f.profileOverrides.engineDevMode -eq $false -and -not [string]$f.profileOverrides.engineDevPayloadPath -and -not [string]$f.profileOverrides.engineDevIniPath -and -not [string]$f.engineDevIni -and -not @($f.arms | Where-Object { $_.engineIniPre -or ($_.profileOverrides -and $_.profileOverrides.engineDevMode) }).Count
    Row 'no developer payload / ini' $(if ($devOff) { 'OK' } else { 'FAIL' }) "engineDevMode=$($f.profileOverrides.engineDevMode), engineDevIni '$($f.engineDevIni)' (the app's own DcsQvCull.ini and payload fly)"
  } else {
    Row 'developer payload / ini' $(if ([string]$f.profileOverrides.engineDevPayloadPath -eq $payDst -and [string]$f.engineDevIni -eq $engIni) { 'OK' } else { 'FAIL' }) "$($f.profileOverrides.engineDevPayloadPath); $($f.engineDevIni)"
  }
  foreach ($a in $f.arms) {
    $wd = @($a.schedule | Where-Object { $_.do -in 'watchdog', 'startcheck' })
    Row "watchdog ($($a.name))" $(if ($wd.Count -and @($wd | Where-Object do -eq 'watchdog').Count -le $(if ($Looks) { $Looks } else { 1 }) -and @($wd | Where-Object do -eq 'startcheck').Count -le 1 -and -not @($wd | Where-Object { -not (Test-Path -LiteralPath ([string]$_.reader)) }).Count) { 'OK' } else { 'FAIL' }) "$(@($wd | ForEach-Object do) -join ', ')"
  }
  $minutes = [Math]::Round((($f.arms | Measure-Object estSeconds -Sum).Sum + $(if ($f.menuStart) { 330 } else { 270 }) * @($f.arms).Count) / 60.0, 1)   # 60 s more for the menu
  # 'key' steps run only with the rig's -AllowInput (stock vs all 20261211-0450 INVALID: the kill-switch press was skipped)
  $keys = [bool](@($f.arms | ForEach-Object { $_.schedule } | Where-Object { $_.do -eq 'key' }).Count)
  Row 'input steps' 'INFO' $(if ($keys) { "key steps present: allowInput on" } else { 'none' })
  $pl = Join-Path $Out 'playlist.json'
  [IO.File]::WriteAllText($pl, ([ordered]@{ items = @([ordered]@{ scenario = $fp; arms = (@($f.arms | ForEach-Object name) -join ','); label = $Item; minutes = $minutes; allowInput = $keys }); pauseSec = 60; readyMinSec = 15; keepGoing = $true; expectedMinutes = [Math]::Ceiling($minutes) } | ConvertTo-Json -Depth 6), $Utf8)
  Row 'estimate' 'INFO' "$(@($f.arms).Count) DCS start(s), about $minutes min"
  $pl
}
function Write-Preflight([string]$Item, [string]$Out, [string]$Trial) {
  $md = @("# Pre-flight $Item $(Get-Date -Format 'yyyyMMdd-HHmm')", '', "trial: $Trial", "repo: $R12Repo", '', '| check | state | detail |', '|---|---|---|') + $script:report + @('', "FAIL $($script:fails), WARN $($script:warns)")
  [IO.File]::WriteAllLines((Join-Path $Out 'preflight.md'), $md)
  Write-Host "pre-flight: FAIL $($script:fails), WARN $($script:warns) -> $(Join-Path $Out 'preflight.md')"
}
function Find-Round([datetime]$Since, [string]$PlaylistPath, [string]$Filled) {
  $hits = foreach ($d in @(Get-ChildItem -LiteralPath (Join-Path $FgDiag 'runs') -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{8}-\d{4}' })) {
    $log = Join-Path $d.FullName 'steps-agent.log'
    if (-not (Test-Path -LiteralPath $log)) { continue }
    $lw = (Get-Item -LiteralPath $log).LastWriteTime
    if ($lw -lt $Since) { continue }
    if (Select-String -LiteralPath $log -SimpleMatch -Quiet -Pattern @("(playlist $PlaylistPath)", "$Filled\")) { [pscustomobject]@{ Dir = $d; At = $lw } }
  }
  @($hits | Sort-Object At -Descending | Select-Object -First 1 | ForEach-Object Dir)[0]
}
# Fly the playlist with the rig, then the reader. Returns the exit code.
function Invoke-Flight([string]$Item, [string]$Cli, [string]$Pl, [string]$Out, [string[]]$ReaderArgs, [string]$VerdictJson, [switch]$DryRun, [scriptblock]$AfterRig, [switch]$ReadLater) {   # $AfterRig: with the round folder, DCS closed, before the read-out; -ReadLater: read-later.ps1 reads it, not here
  try { (Get-Process -Id $PID).PriorityClass = 'Normal' } catch { }
  $rigStart = (Get-Date).AddSeconds(-2)
  $ga = @('-NoProfile', '-File', (Join-Path $FgDiag 'go-fgdiag.ps1'), '-Cli', $Cli, '-Playlist', $Pl)
  if ($DryRun) { $ga += '-DryRun' }
  if ($Background) { $ga += '-Background' }
  Write-Host "pwsh $($ga -join ' ')"; $front = Join-Path $Out 'background-front.tsv'
  if ($Background -and -not $DryRun) {
    Write-Host "=== BACKGROUND FLIGHT: save your open work now (the blue screens came while DCS was loading). To end it at once: $(Join-Path $Live 'STOP-DCS-BACKGROUND.cmd')"
    $o = Start-OnOwnDesktop $ga (Join-Path $Out 'round.log') $front; $rc = $o.code
    Write-Host "=== in front of the pilot's windows: ours for $($o.oursSec) s"
  } else { & pwsh @ga | Out-Host; $rc = $LASTEXITCODE }
  $round = Find-Round $rigStart $Pl $Out
  if (-not $round) { Write-Host "the rig made no round folder for $Pl (exit $rc)"; return $(if ($rc) { $rc } elseif ($DryRun) { 0 } else { 3 }) }
  Write-Host "round: $($round.FullName) (rig exit $rc)"
  Copy-Item -LiteralPath (Join-Path $Out 'preflight.md') -Destination $round.FullName -Force
  if ($DryRun) { return $rc }
  if ($Background) { Copy-Item -LiteralPath $front -Destination $round.FullName -Force }
  if ($AfterRig) { & $AfterRig $round.FullName | Out-Host }
  try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch { }
  $ra = @('-3', '-I') + @($ReaderArgs | ForEach-Object { $_.Replace('@@ROUND@@', $round.FullName) })
  if ($ReadLater) {
    $flown = $(try { [string](Get-Content -LiteralPath ([string](Get-Content -LiteralPath $Pl -Raw | ConvertFrom-Json).items[0].scenario) -Raw | ConvertFrom-Json).profileOverrides.engineDevPayloadPath } catch { '' })
    [IO.File]::WriteAllText((Join-Path $round.FullName 'read-later.json'), ([ordered]@{ item = $Item; args = $ra; verdictJson = $VerdictJson; trial = (Split-Path (Split-Path $Cli)); payload = $flown } | ConvertTo-Json), [Text.UTF8Encoding]::new($false))
    Write-Last (Join-Path $Live "$Item\last-$Item.json") $Item $round.FullName 'READ LATER' (Split-Path (Split-Path $Cli)) $flown
    Write-Host "=== $(Get-Date -Format HH:mm:ss) $Item flight over; its read-out is owed: pwsh -NoProfile -File read-later.ps1 -Round `"$($round.FullName)`""
    return $rc
  }
  Write-Host "=== $(Get-Date -Format HH:mm:ss) $Item flight over, the read-out starts"
  & py @ra | Out-Host
  $rr = $LASTEXITCODE
  $vj = Join-Path $round.FullName $VerdictJson
  $verdict = $(if (Test-Path -LiteralPath $vj) { [string](Get-Content -LiteralPath $vj -Raw | ConvertFrom-Json).verdict } else { 'NO READ-OUT' })
  $scn = $(try { Get-Content -LiteralPath ([string](Get-Content -LiteralPath $Pl -Raw | ConvertFrom-Json).items[0].scenario) -Raw | ConvertFrom-Json } catch { })
  Write-Last (Join-Path $Live "$Item\last-$Item$(if ($Background) { '-background' }).json") $Item $round.FullName $verdict (Split-Path (Split-Path $Cli)) ([string]$scn.profileOverrides.engineDevPayloadPath)
  foreach ($x in (Get-GpuNote $round.FullName), (Get-ModuleNote $round.FullName)) { if ($x) { Write-Host $x } }
  Write-Host "VERDICT $Item`: $(Get-GpuVerdict $round.FullName $Item $verdict)"; $sn = Get-StallNote $round.FullName; if ($sn) { Write-Host $sn }; $dn = Get-StartNote $round.FullName; if ($dn) { Write-Host $dn; if (Test-Path -LiteralPath $vj) { try { $o = Get-Content -LiteralPath $vj -Raw | ConvertFrom-Json; $o | Add-Member -NotePropertyName startNote -NotePropertyValue $dn -Force; [IO.File]::WriteAllText($vj, ($o | ConvertTo-Json -Depth 50)) } catch { Write-Host "the note is not in $vj ($_)" } } }
  $(if ($rc) { $rc } else { $rr })
}
