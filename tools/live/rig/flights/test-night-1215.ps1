#Requires -Version 7
# test-night-1215.ps1 (2026-12-15): fly-night-1215.ps1 with the real queues, stop-round.ps1 and lock functions on a lane of its own, stub flights,
# planted input, events, packages and faults; then go-fgdiag.ps1 (-Go) as whole fake rounds inside and outside a caller's lock. No flight, no DCS, no window.
#   pwsh -NoProfile -File test-night-1215.ps1 [-Go <go-fgdiag.ps1>] [-Match <regex of the cases>]
param([string]$Go = (Join-Path $PSScriptRoot '..\go-fgdiag.ps1'), [string]$Match = '.')
$ErrorActionPreference = 'Stop'; $script:fails = 0
function Check([bool]$Ok, [string]$What, $Detail = '') { if ($Ok) { "PASS $What" } else { $script:fails++; "FAIL $What | $Detail" } }
$QuietPs1 = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..\..\scripts\quiet-lock.ps1')).Path
$names = 'DCSC_QUIET_LOCK_SCRIPT', 'DCSC_QUIET_WAIT_SEC', 'DCSC_QUIET_POLL_SEC', 'DCSC_QUIET_LOCK_TOKEN', 'DCSC_LOCK_OWNER', 'DCSC_QUIET_SHARED_TOKEN', 'DCSC_PILOT_BUSY', 'NIGHT_PLAN', 'DCSC_DISTURBERS'
$was = @{}; foreach ($n in $names) { $was[$n] = [Environment]::GetEnvironmentVariable($n); [Environment]::SetEnvironmentVariable($n, $null) }
$env:DCSC_DISTURBERS = 'no-such-hub'   # never the pilot's own programs: with one of them open, or a locked screen, the fake rounds did not start (2026-12-16)
$live = Join-Path ([IO.Path]::GetTempPath()) "night-$(New-Guid)"; $lane = Join-Path $live 'lane'; $lock = Join-Path $lane 'quiet.lock'; $flag = Join-Path $lane 'pilot-busy.flag'
$ran = Join-Path $live 'ran.txt'; $ev = Join-Path $live 'events.txt'; $inputFile = Join-Path $live 'input.txt'; $appdata = Join-Path $live 'appdata'; $module = Join-Path $live 'module'; $runs = Join-Path $live 'go\runs'; $slotFile = Join-Path $live 'slot.txt'
$res = 'smoke-ramp', 'owncockpit', 'rampfg', 'scope', 'fgcpu', 'ccull-heavy', 'ccull-low', 'fgoffset-nodlss', 'tcull-low'; $opt = 'smoke-census', 'towncensus', 'tprefetch', 'plean', 'thold', 'fgoffset'; $rel = 'rcsmoke', 'verify', 'defprofile', 'stock', 'soak'; $all = $res + $opt + $rel
$dirOf = @{ 'rcsmoke' = 'rel'; 'verify' = 'rel'; 'defprofile' = 'rel'; 'stock' = 'rel'; 'soak' = 'rel' }
function Full([string[]]$Parts) { ($Parts | ForEach-Object { "$_@$(if ($dirOf[$_]) { $dirOf[$_] } else { 'two' })" }) -join ' ' }
function New-Package([string]$Dir, [string]$Commit) {
  $pay = 'files\components\dcsqvcull\DcsQvCullPayload.dll'; New-Item -ItemType Directory -Force (Split-Path (Join-Path $Dir $pay)) | Out-Null
  Set-Content (Join-Path $Dir $pay) "payload $Commit"; Set-Content (Join-Path $Dir 'files\DcsVr.Cli.exe') "cli $Commit"
  @{ commit = $Commit; files = @($pay, 'files\DcsVr.Cli.exe' | ForEach-Object { @{ path = $_; sha256 = (Get-FileHash (Join-Path $Dir $_)).Hash.ToLower() } }) } | ConvertTo-Json -Depth 4 | Set-Content (Join-Path $Dir 'release-manifest.json')
}
# A stub flight (one that is ended in flight has its FINISH DONE already: the real rig writes it while it is stopped). plan.json says per part what each try does; need.json its minutes.
$stub = @'
param([string]$Trial, [string]$Commit, [string]$Part, [string]$Item, [string]$Mission, [string]$Repo, [string]$Starts, [string]$First, [int]$LegWaitSec, [switch]$PreflightOnly)
. (Join-Path $PSScriptRoot 'candidate.ps1')
$i = $(if ($Item) { $Item } elseif ($Mission) { "@@-$Mission" } else { '@@' }); $n = $(if ($Part) { "smoke-$Part" } elseif ($Starts) { 'fgoffset-nodlss' } else { @{ verifyr12 = 'verify'; stockall = 'stock' }[$i] ?? $i }); if ($i -eq 'rampfg') { $i = 'fgoffset' }; $lock = Join-Path $PSScriptRoot 'lane\quiet.lock'
if ($PreflightOnly) {
  $need = (Get-Content (Join-Path $PSScriptRoot 'need.json') -Raw | ConvertFrom-Json).$n; if (-not $need) { $need = 10 }
  $d = Join-Path $PSScriptRoot "pre-$n"; New-Item -ItemType Directory -Force $d | Out-Null; Set-Content "$d\playlist.json" "{`"expectedMinutes`": $need}"
  $f = $(if ($env:NIGHT_PLAN -eq "prefail $n") { 1 } else { 0 }); Write-Host "pre-flight: FAIL $f, WARN 0 -> $d\preflight.md"; exit $(if ($f) { 2 } else { 0 })
}
$mine = [bool]($env:DCSC_QUIET_LOCK_TOKEN -and (Test-Path $lock) -and (Get-Content $lock -Raw) -match "token $env:DCSC_QUIET_LOCK_TOKEN")
Add-Content (Join-Path $PSScriptRoot 'ran.txt') "$n@$(Split-Path $Trial -Leaf)$(if (-not $mine) { '!' })"
$try = @(Get-Content (Join-Path $PSScriptRoot 'ran.txt') | Where-Object { $_ -like "$n@*" }).Count
$do = @((Get-Content (Join-Path $PSScriptRoot 'plan.json') -Raw | ConvertFrom-Json).$n)[$try - 1]; if (-not $do) { $do = 'ok' }
$round = Join-Path $PSScriptRoot "go\runs\$n-$try"; New-Item -ItemType Directory -Force "$round\rig\x" | Out-Null; $steps = "$round\steps-agent.log"
$pay = Join-Path $Trial 'files\components\dcsqvcull\DcsQvCullPayload.dll'; if ($do -eq 'payload') { $pay = Join-Path $PSScriptRoot 'one\files\components\dcsqvcull\DcsQvCullPayload.dll' }
Set-Content $steps "==== fg-diag round (single session), build x ($(Join-Path $(if ($do -eq 'cli') { 'C:\other' } else { $Trial }) 'files\DcsVr.Cli.exe'))`nquiet: no build or test"
Set-Content "$round\rig\x\DcsQvCull.log" "21:00:00 loader: payload source $pay"
$v = $(switch ($i) { 'rcsmoke' { 'SMOKE PASS' } 'verifyr12' { 'PASS' } 'defprofile' { 'PASS' } 'soak' { 'SOAK PASS' } { $_ -like 'ccull-*' } { 'PASS' } default { 'REPORT' } }); $rc = 0; $key = 'WORKS'; $input1 = Join-Path $PSScriptRoot 'input.txt'
function Receipt { if ($do -eq 'go') { Write-Last (Join-Path $PSScriptRoot 'tcull-ramp\last-tcull-ramp.json') 'tcull-ramp' $round 'PASS' $Trial }; if ($Part -eq 'ramp' -and $key) { foreach ($k in 'tcull', 'scope') { Add-Smoke $PSScriptRoot $k $key (Get-Candidate $Trial).payload $round } }; Write-Last (Join-Path $PSScriptRoot "$i\last-$i.json") $i $round $v $Trial; if ($Part -and $key) { Add-Smoke $PSScriptRoot $(if ($Part -eq 'census') { 'own' } else { 'ccull' }) $key (Get-Candidate $Trial).payload $round } }
switch ($do) {
  'aa' { $v = 'INVALID (watchdog: A/A disagrees: A/A frame interval 23.92 / 25.44 ms)' }
  'front' { $v = 'NO DATA: no start in the round'; $rc = 5; $key = ''; Set-Content "$round\runner-1.txt" "FAILED: DCS not in front for 10 s without a break within 60 s: 'x' of y in 100 % of the looks: arm aborted before its measurements" }
  'go' { $v = 'NOT RESOLVED (GO with DLSS 5 on, no valid start with it off)' }
  'undecided' { $v = 'UNDECIDED (0.4)' }
  'check' { $v = 'INVALID (start check: user input)'; $rc = 1; Set-Content "$round\runner-1.txt" 'arm x: watchdog ABORT (INVALID): start check: user input' }
  'crash' {   # a blue screen: the night and what started it are gone at once, nothing is put back
    Set-Content "$round\as-found.json" '{}'; Set-Content (Join-Path $PSScriptRoot 'appdata\draft.json') '{"TerrainPrefetch":"two"}'; Set-Content (Join-Path $PSScriptRoot 'night-headset.json') '{"screenSaverKey":"180","piServiceLauncher":"Stopped","pimaxClient":false}'
    $night = [int](Get-Content (Join-Path $PSScriptRoot 'night-state.json') -Raw | ConvertFrom-Json).pid; $up = [int](Get-CimInstance Win32_Process -Filter "ProcessId = $night").ParentProcessId; $u = Get-CimInstance Win32_Process -Filter "ProcessId = $up"
    if ($u.CommandLine -match 'night-recover') { Stop-Process -Id $up -Force }; Stop-Process -Id $night -Force; $me = $PID; while ($me -and $me -ne $night) { $q = [int](Get-CimInstance Win32_Process -Filter "ProcessId = $me").ParentProcessId; $kill = $me; $me = $q; if ($kill -ne $PID) { Stop-Process -Id $kill -Force -ErrorAction SilentlyContinue } }; Stop-Process -Id $PID -Force }
  'other' { $v = 'INVALID (8 clean pairs)' }
  'stall' { Set-Content "$round\rig\x\dpc.log" @('21:00:00.000 dpc_watch: start, bursts of at least 45 ms', '21:00:40.100 dpc_watch: RUNNING for 47 ms now on CPU 0, 40.1 s after the start', '21:00:40.200 dpc_watch: RUNNING for 109 ms now on CPU 0, 40.2 s after the start', '21:00:40.340 dpc_watch: RUNNING for 250 ms now on CPU 0, 40.3 s after the start') }
  'nostall' { Set-Content "$round\rig\x\dpc.log" '21:00:10.000 dpc_watch: end after 300 s: longest burst 31 ms (CPU 4), 0 of at least 45 ms, 0 of at least 100 ms, DPC time 900 ms on all CPUs' }
  'kill' { $v = 'KILL (the gain is under 0.05 ms: at most 0.037)' }
  'killcrash' { $v = 'KILL (fault=1)'; $rc = 1; Set-Content "$round\items.json" '{"item":1,"exit":1,"crash":"c0000005"}' }
  'hitch' { Set-Content "$round\rig\x\run.json" '{"run":"x","hitches":[{"why":"a","longest":"newest perf line 13 s old"}]}' }
  'fail' { $v = $v -replace 'PASS', 'FAIL'; $rc = 1 }
  'noread' { $rc = 1; $key = 'DOES NOT READ' }
  'badtrees' { Set-Content "$round\badtrees" 1 }
  'event' { Start-Sleep -Milliseconds 50; Add-Content (Join-Path $PSScriptRoot 'events.txt') "$((Get-Date).ToString('o')) driver event, nvlddmkm 153" }
  'broken' { $rc = 4; $v = 'NO READ-OUT'; Set-Content $lock -Value @((Get-Content $lock -TotalCount 1), 'round interrupted: run finish.ps1') }
  'pilot' { Set-Content (Join-Path $PSScriptRoot 'lane\pilot-busy.flag') '1' }
  'state' { Set-Content (Join-Path $PSScriptRoot 'appdata\draft.json') '{"changed":1}' }
  'key' { Add-Content (Join-Path $PSScriptRoot 'module\DcsQvCull.ini') "[OwnCensus]`nOn=1" }
  'package' { Set-Content (Join-Path $PSScriptRoot 'rel\files\DcsVr.Cli.exe') 'changed' }
  'dcs' { Start-Process (Join-Path $PSScriptRoot 'NightTestDcs.exe') '-n 60 127.0.0.1' -WindowStyle Hidden }
  'input' { Receipt; Add-Content $steps 'FINISH DONE'; Set-Content $input1 (Get-Date).AddSeconds(6).ToString('o'); Start-Sleep 120 }        # in flight, the receipt already there
  'early' { Remove-Item $round -Recurse; Set-Content $input1 (Get-Date).ToString('o'); Start-Sleep 120 }   # before the round
  'hang' { Add-Content $steps 'FINISH DONE'; Start-Sleep 120 }
  'runnerfail' { Set-Content "$round\items.json" '{"item":1,"exit":1,"crash":null}' }
  'died' { Set-Content "$round\as-found.json" '{}'; $rc = 1; $v = 'NO READ-OUT' }
  'swapped' { $m = Get-Content (Join-Path $PSScriptRoot 'rel\release-manifest.json') -Raw | ConvertFrom-Json; $m.commit = 'cccc4444'; $m | ConvertTo-Json -Depth 4 | Set-Content (Join-Path $PSScriptRoot 'rel\release-manifest.json') }
}
if ($env:DCSC_HEADSET_FILE -and -not (Test-Path $env:DCSC_HEADSET_FILE)) { Set-Content $env:DCSC_HEADSET_FILE '{"screenSaverKey":"180","piServiceLauncher":"Stopped","pimaxClient":false}' }   # as go-fgdiag.ps1
if ($do -notin 'broken', 'died') { Add-Content $steps "FINISH DONE`nFLIGHT DONE: DCS can be used again" }
if ($do -eq 'readinput') { Start-Sleep -Milliseconds 400; Set-Content $input1 (Get-Date).ToString('o'); Start-Sleep 1 }   # only the read-out runs
Receipt
exit $rc
'@
try {
  $env:DCSC_QUIET_LOCK_SCRIPT = $QuietPs1; $env:DCSC_QUIET_WAIT_SEC = '3'; $env:DCSC_QUIET_POLL_SEC = '1'
  New-Item -ItemType Directory -Force $lane, $runs | Out-Null
  foreach ($f in 'fly-night-1215', 'fly-res1-queue', 'fly-r12f-queue', 'candidate', 'night-lib', 'stop-round', 'headset-back', 'night-task', 'night-recover', 'start-night') { Copy-Item (Join-Path $PSScriptRoot "$f.ps1") $live }
  Copy-Item (Join-Path $env:WINDIR 'System32\PING.EXE') (Join-Path $live 'NightTestDcs.exe')
  Set-Content (Join-Path $live 'check_treeswait.py') "import sys, os`nsys.exit(1 if '--run' in sys.argv and os.path.exists(os.path.join(sys.argv[-1], 'badtrees')) else 0)"
  . (Join-Path $live 'candidate.ps1'); . (Join-Path $live 'night-lib.ps1')
  foreach ($f in @('tprefetch', 'tprefetch'), @('fiq', 'fiq'), @('smoke', 'keysmoke'), @('towncensus', 'towncensus'), @('fgoffset', 'fgoffset'), @('fgcpu', 'fgcpu'), @('thold', 'thold'), @('owncockpit', 'owncockpit'), @('rampfg', 'rampfg'), @('scope', 'scope'), @('ccull', 'ccull'), @('tcull', 'tcull'), @('rcsmoke', 'rcsmoke'), @('verify', 'verifyr12'), @('defprofile', 'defprofile'), @('stock', 'stockall'), @('soak', 'soak')) {
    $stub.Replace('@@', $f[1]) | Set-Content (Join-Path $live "fly-r12-$($f[0]).ps1") }
  # One night. -Parts: the ones to fly (the others by -Skip). Returns its exit code and what flew, in order.
  function Night([hashtable]$Plan = @{}, [string[]]$Parts = $all, [string[]]$More = @(), [hashtable]$Need = @{}, [string]$C12 = 'cccc', [double]$UntilSec = 3000, [string[]]$End = @('-TestUntilSec', $UntilSec), [scriptblock]$Before) {
    Get-Process NightTestDcs -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$live\*" } | Stop-Process -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $ran, (Join-Path $live 'events-looked-at.txt'), $lock, $flag, (Get-SmokeFile $live), $inputFile, $slotFile, (Join-Path $live 'games.txt'), (Join-Path $live 'night-state.json'), (Join-Path $live 'night-headset.json'), (Join-Path $live 'headset.txt'), (Join-Path $live 'task.txt'), $runs, $appdata, $module -Recurse -Force -ErrorAction SilentlyContinue
    Get-ChildItem $live -Directory | Where-Object { Test-Path "$($_.FullName)\last-*.json" } | Remove-Item -Recurse; Get-ChildItem $live -Filter 'night-1215-*' | Remove-Item
    foreach ($k in @('one', 'aaaa1111'), @('two', 'bbbb2222'), @('rel', 'cccc3333')) { New-Package (Join-Path $live $k[0]) $k[1] }
    New-Item -ItemType Directory -Force $runs, (Join-Path $appdata 'presets'), $module | Out-Null
    foreach ($f in 'draft.json', 'live.json', 'settings.json', 'presets\Default.json') { Set-Content (Join-Path $appdata $f) '{}' }; Set-Content (Join-Path $module 'DcsQvCull.ini') "[D3D]`nTreesByLimit=3`n[OwnCensus]`nOn=0`n[Dev]`nPayloadPath="; Set-Content (Join-Path $module 'DcsQvCull.dll') 'm'
    Set-Content $ran ''; Set-Content $ev "$((Get-Date).AddHours(-1).ToString('o')) blue screen, old"; ConvertTo-Json $Plan -Depth 4 | Set-Content (Join-Path $live 'plan.json'); ConvertTo-Json $Need | Set-Content (Join-Path $live 'need.json')
    foreach ($k in 'tprefetch', 'plean', 'thold', 'ccull', 'tcull', 'scope') { Add-Smoke $live $k 'WORKS' (Get-Candidate (Join-Path $live 'two')).payload 'r' }; Get-ChildItem $live -Directory -Filter 'bsod-*' | Remove-Item -Recurse
    if ($Before) { & $Before }
    $a = @('-Res', (Join-Path $live 'two'), '-ResCommit', 'bbbb', '-With', ($opt -join ','), '-R12k', (Join-Path $live 'rel'), '-R12kCommit', $C12, '-TestRoot', $live, '-TestMinute', '0.3', '-Timings', $slotFile) + $End
    $out = @($all | Where-Object { $_ -notin $Parts -and -not ($More -contains 'none' -and $_ -in $rel) }); if ($out.Count) { $a += '-Skip', ($out -join ',') }
    $script:text = (& pwsh -NoProfile -NonInteractive -File (Join-Path $live 'fly-night-1215.ps1') @a @More *>&1 | Out-String)
    $rc = $LASTEXITCODE; $script:sum = @(Get-ChildItem $live -Filter 'night-1215-*.md' | ForEach-Object { Get-Content $_.FullName -Raw }) -join ''
    "$rc $(@(Get-Content $ran | Where-Object { $_ }) -join ' ')"
  }
  # 2026-12-16: an error inside a case ended the run with exit 1 and no FAIL line. It is now a FAIL with its place, and the other cases still run.
  function Case([string]$Name, [scriptblock]$Do) {
    if ($Name -notmatch $Match) { return }
    try { & $Do } catch { $script:fails++; "FAIL case $Name stopped by an error | $($_.Exception.Message) | $($_.ScriptStackTrace -replace "\r?\n", " < ")" }
  }
  function SumRow([string]$Part, [string]$What) { $script:sum -match "\| $([regex]::Escape($Part)) \|[^\n]*$What" }

  Case 'good' { $r = Night; Check ($r -eq "0 $(Full ($all | Where-Object { $_ -notin 'fgoffset-nodlss', 'tcull-low' }))" -and -not (Test-Path $lock) -and $sum -match '\*\*ended, every part done\*\*') 'every part in order, each from its own package, inside the lock; the lock given back' "$r $text $sum" }
  Case 'retry' {
    $p = 'smoke-ramp', 'tprefetch', 'plean', 'rcsmoke', 'verify', 'stock'
    $r = Night @{ plean = @('aa', 'aa', 'aa'); tprefetch = @('front'); verify = @('front') } $p; Check ($r -eq "1 $(Full 'smoke-ramp', 'tprefetch', 'plean', 'rcsmoke', 'verify', 'verify', 'stock', 'tprefetch', 'plean')") 'A/A and front: once more and only once, after the release block; the stock part flies when the second verify passes' "$r $sum"
    Check ($sum -match 'not done: plean\*\*') 'what is left is named' $sum
    $r = Night @{ plean = @('other') } 'plean'; Check ($r -eq "1 $(Full 'plean')") 'INVALID for another reason: not flown again' "$r $sum" }
  Case 'verdict' {   # 2026-12-16: tprefetch's KILL was listed as not done
    $r = Night @{ tprefetch = @('kill'); plean = @('killcrash'); thold = @('hitch') } 'tprefetch', 'plean', 'thold'
    Check ($r -eq "0 $(Full 'tprefetch', 'plean', 'thold')" -and (SumRow 'tprefetch' 'done \| KILL') -and (SumRow 'plean' 'done \| KILL \(fault=1\)') -and $sum -match 'every part done') 'a research KILL ends its part, also the one of a runner that failed' "$r $sum"
    Check (SumRow 'thold' 'stood still 1 time\(s\): newest perf line 13 s old') 'a stand-still of DCS is named beside the verdict' $sum
    $r = Night @{ stock = @('kill') } 'rcsmoke', 'verify', 'stock'; Check ($r -eq "1 $(Full 'rcsmoke', 'verify', 'stock')" -and $sum -match 'not done: stock') 'a release part with a KILL is not done' "$r $sum" }
  Case 'cleanup' {   # 2026-12-16: the blue screen of 04:18 left an open round, a dead lock and no one to finish
    New-Item -ItemType Directory -Force (Join-Path $live 'v8\tools') | Out-Null; $fin = Join-Path $live 'v8\tools\finish.ps1'; Set-Content $fin "param(`$RunRoot) Set-Content '$(Join-Path $appdata 'draft.json')' '{}'; Add-Content (Join-Path `$RunRoot 'steps-agent.log') 'FINISH DONE'"
    $cut = { New-Item -ItemType Directory -Force "$runs\cut" | Out-Null; Set-Content "$runs\cut\as-found.json" '{}'; Set-Content "$runs\cut\steps-agent.log" 'quiet: no build or test'; Set-Content (Join-Path $appdata 'draft.json') '{"TerrainPrefetch":"cand-res1"}'
      Set-Content $lock "night, flights, the whole night, started 01:56`nholder pid 999999, process started 2026-12-16T00:56:00.0000000Z, token $('b' * 32)"; Set-Content $flag 'pilot takes the PC (stop-round.ps1), 04:18' }
    $r = Night -Parts 'plean' -Before $cut; Check ($r -eq "0 $(Full 'plean')" -and $text -match 'round cut was cut: putting the PC back[^\n]*round cut: put back[^\n]*taken out of the lane[^\n]*nothing is open' -and $text -match 'FLYING since') 'a round cut by a blue screen, its lock and its flag: cleaned up at the start, then it flies' "$r $text $sum"
    $r = Night -Parts 'plean' -More '-ListOnly' -Before { & $cut; Set-Content (Join-Path $appdata 'draft.json') '{}' }; Check ($r -eq '0 ' -and (Get-Content "$runs\cut\steps-agent.log" -Raw) -notmatch 'FINISH DONE' -and (Test-Path $lock)) '-ListOnly cleans up nothing' "$r $text"
    $r = Night -Parts 'plean' -Before { Set-Content $flag 'pilot takes the PC (stop-round.ps1), 04:18, kept' }; Check ($r -eq '3 ' -and (Test-Path $flag)) 'a flag set with -KeepFlag stays: no start' "$r $sum"
    Set-Content $fin 'exit 1'; $r = Night -Parts 'plean' -Before $cut; Check ($r -eq '3 ' -and $sum -match 'NOT STARTED: not cleaned up: round cut: NOT put back' -and (Test-Path $flag)) 'it cannot be put back: no start, and why' "$r $text $sum"
    $bad = { Add-Content $ev "$((Get-Date).AddSeconds(-5).ToString('o')) blue screen, new"; Set-Content (Join-Path $live 'events-looked-at.txt') (Get-Date).AddMinutes(-5).ToString('o') }
    $r = Night -Parts 'plean' -Before $bad; $r2 = Night -Parts 'plean' -Before $bad -More '-Acknowledge'; Check ($r -eq '3 ' -and $r2 -eq "0 $(Full 'plean')") 'a blue screen since the last look: no start until somebody acknowledges it' "$r $r2 $sum" }
  Case 'busy' {   # the rule itself, on a planted list of processes: 2026-12-16 the pilot's idle Codex app held up the start
    $n = 0; $mk = { param($id, $parent, $name, $cmd) [pscustomobject]@{ ProcessId = $id; ParentProcessId = $parent; Name = $name; CommandLine = $cmd; CreationDate = $null } }
    $idle = @((& $mk 10 1 'codex.exe' 'codex.exe app'), (& $mk 11 10 'pwsh.exe' 'pwsh -c cd E:\x\DCSControl'), (& $mk 12 11 'python.exe' 'python E:\x\DCSControl\a.py'), (& $mk 13 1 'claude.exe' 'claude E:\x\DCSControl'), (& $mk 14 13 'node.exe' 'node mcp-server DCSControl'), (& $mk 15 1 'steam.exe' ''), (& $mk 16 1 'bash.exe' 'bash -c "tail -f /e/DCSControl/night.log"'),
      (& $mk 20 13 'pwsh.exe' 'pwsh -File E:\DCSControl\live\start-night.ps1'), (& $mk 21 20 'pwsh.exe' 'pwsh -File E:\DCSControl\live\fly-night-1215.ps1'))
    $none = Join-Path $live 'no-lane'; $a = @(Get-OurWork $none $idle 21); $b = @(Get-OurWork $none ($idle + (& $mk 30 11 'cl.exe' 'cl /c x.cpp') + (& $mk 31 13 'pwsh.exe' 'pwsh -File E:\DCSControl\tests\test-x.ps1')) 21)
    Check ($a.Count -eq 0 -and $b.Count -eq 2 -and "$b" -match 'cl\.exe' -and "$b" -match 'test-x') 'the pilot''s idle apps and the night''s own start do not count; a compiler and a script of ours do' "$a / $b" }
  Case 'census' {
    $p = 'smoke-ramp', 'smoke-census', 'towncensus'
    $r = Night @{ 'smoke-ramp' = @('noread'); 'smoke-census' = @('noread') } $p; Check ($r -eq "1 $(Full 'smoke-ramp', 'smoke-census')" -and (SumRow 'towncensus' 'refused') -and (SumRow 'smoke-ramp' 'not every key WORKS')) 'the census does not read: towncensus refused, nothing flown again' "$r $sum"
    $r = Night @{ 'smoke-census' = @('front') } $p; Check ($r -eq "0 $(Full 'smoke-ramp', 'smoke-census', 'smoke-census', 'towncensus')") 'its smoke works the second time: towncensus then flies' "$r $sum" }
  Case 'input' {
    $r = Night @{ 'smoke-census' = @('input', 'input') } 'smoke-census', 'towncensus', 'plean'
    Check ($r -eq "1 $(Full 'smoke-census', 'plean', 'smoke-census')" -and (SumRow 'smoke-census' 'INVALID \(user input') -and (SumRow 'towncensus' 'refused')) 'input in flight: the part is ended and INVALID, its WORKS does not count, one second try' "$r $text $sum"
    Check ($text -match 'user input, 20 minutes' -and -not (Test-Path $flag)) 'then 20 minutes without input are waited for; no flag is left' $text
    Check (Test-Path (Join-Path $runs 'smoke-census-1\INVALID.txt')) 'the round is marked' ''
    $r = Night @{ verify = @('input') } 'rcsmoke', 'verify', 'defprofile'; Check ($r -eq "0 $(Full 'rcsmoke', 'verify', 'verify', 'defprofile')") 'a PASS receipt of a disturbed verify opens no gate; the second one does' "$r $text $sum"
    $r = Night @{ plean = @('early') } 'plean'; Check ($r -eq "0 $(Full 'plean', 'plean')") 'input before the round exists: ended too' "$r $text $sum"
    $r = Night @{ plean = @('readinput') } 'plean', 'fgoffset'; Check ($r -eq "0 $(Full 'plean', 'fgoffset')" -and $text -match 'waiting before fgoffset: user input, 20 minutes') 'input while only the read-out runs: the part counts, the next one waits' "$r $text $sum"
    $r = Night -Parts 'plean' -Before { Set-Content $inputFile (Get-Date).AddSeconds(5).ToString('o') }; Check ($r -eq '3 ' -and $sum -match '10 minutes without it are needed') 'input just before: no start' "$r $sum" }
  Case 'release' {
    $p = 'rcsmoke', 'verify', 'defprofile', 'stock', 'soak'
    $r = Night @{ rcsmoke = @('fail') } $p; Check ($r -eq "1 $(Full 'rcsmoke')" -and (SumRow 'rcsmoke' 'SMOKE FAIL') -and (SumRow 'soak' 'refused')) 'smoke FAIL: reported, nothing that needs it flies, no second try' "$r $sum"
    $r = Night @{ rcsmoke = @('badtrees') } $p; Check ($r -eq "1 $(Full 'rcsmoke')") 'the trees check of the smoke fails: the same' "$r $sum"
    $r = Night @{ verify = @('fail') } $p; Check ($r -eq "1 $(Full 'rcsmoke', 'verify')") 'verify FAIL: the other three stay on the ground' "$r $sum"
    $r = Night @{ defprofile = @('fail') } $p; Check ($r -eq "1 $(Full $p)" -and $sum -match 'not done: defprofile\*\*') 'default profile FAIL: stock and soak fly' "$r $sum" }
  Case 'time' {
    $r = Night -Parts 'plean', 'fgoffset', 'thold' -Need @{ fgoffset = 5000 } -UntilSec 1000; Check ($r -eq "1 $(Full 'plean', 'thold')" -and (SumRow 'fgoffset' 'no time')) 'a part that does not fit before the end is left out and named, a shorter one flies' "$r $sum"
    $r = Night @{ plean = @('hang') } 'plean', 'thold'; Check ($r -eq "1 $(Full 'plean', 'thold')" -and (SumRow 'plean' 'twice its time')) 'a part that hangs is ended, the next one flies' "$r $text $sum"
    $r = Night @{ plean = @('hang') } 'plean', 'thold' -Need @{ plean = 1 } -UntilSec 22; Check ($r -eq "1 $(Full 'plean')" -and (SumRow 'plean' 'end of the night|twice its time')) 'the end of the night ends what still flies' "$r $text $sum" }
  Case 'bound' {
    $r = Night -Parts 'plean', 'fgoffset' -Need @{ fgoffset = 715 } -End @(); $u = [datetime]::ParseExact([regex]::Match($sum, 'until ([\d.]+ \d\d:\d\d) at the latest').Groups[1].Value, 'dd.MM. HH:mm', $null)
    Check ($r -eq "1 $(Full 'plean')" -and (SumRow 'fgoffset' 'no time') -and [Math]::Abs(($u - (Get-Date)).TotalSeconds) -lt 300) 'without -Until: 12 h after the start (216 s here), a longer part is left out' "$r $u $sum"
    $late = (Get-Date).AddHours(3); $r = Night -Parts 'plean' -End @('-Until', $late.ToString('HH:mm')) -More '-ListOnly'; $u2 = [regex]::Match($sum, 'until ([\d.]+ \d\d:\d\d) at').Groups[1].Value; Check ($r -eq '0 ' -and $u2 -and $u2 -ne $late.ToString('dd.MM. HH:mm')) '-Until never goes past the 12 h' "$r $u2"
    $r = Night -Parts 'plean', 'fgoffset' -Plan @{ plean = @('readinput') } -Before { $script:j = Start-Process pwsh -WindowStyle Hidden -PassThru -ArgumentList '-NoProfile', '-Command', "while (-not (Select-String -Path '$runs\*\steps-agent.log' -Pattern 'FLIGHT DONE' -Quiet -ErrorAction SilentlyContinue)) { Start-Sleep -Milliseconds 300 }; Start-Sleep 1; 1..90 | ForEach-Object { Set-Content '$inputFile' (Get-Date).ToString('o') -ErrorAction SilentlyContinue; Start-Sleep 1 }" }; $j | Stop-Process -Force -ErrorAction SilentlyContinue
    Check ($r -eq "2 $(Full 'plean')" -and $sum -match 'STOPPED waited 3 h in all[^\n]*Not done: fgoffset' -and -not (Test-Path $lock)) 'somebody stays at the PC between two parts: after 3 h the night ends, summary written, lock given back' "$r $text $sum" }
  Case 'stop' {
    $r = Night @{ plean = @('event'); tprefetch = @('aa') } 'tprefetch', 'plean', 'thold'; Check ($r -eq "2 $(Full 'tprefetch', 'plean')" -and $sum -match 'STOPPED after plean: a new driver event' -and -not (Test-Path $lock)) 'a driver event in a research part: the night stops, no second tries' "$r $sum"
    $r = Night @{ rcsmoke = @('event') } 'rcsmoke', 'verify'; Check ($r -eq "2 $(Full 'rcsmoke')" -and $sum -match 'STOPPED after rcsmoke: a new driver event') 'and in a release part' "$r $sum"
    $r = Night @{ plean = @('broken') } 'plean', 'thold'; Check ($r -eq "2 $(Full 'plean')" -and $sum -match 'could not put the PC back' -and (Get-Content $lock -Raw) -match 'round interrupted') 'a round that could not put the PC back: stopped, its lock stays' "$r $sum"
    $r = Night @{ plean = @('pilot') } 'plean', 'thold'; Check ($r -eq "2 $(Full 'plean')" -and $sum -match 'the pilot uses the PC') 'pilot-busy.flag: stopped' "$r $sum"
    $r = Night @{ plean = @('state') } 'plean', 'thold'; Check ($r -eq "2 $(Full 'plean')" -and $sum -match 'not as at the start of the night: [^\n]*draft\.json') 'the pilot''s settings changed by a round: stopped before the next' "$r $sum"
    $r = Night @{ plean = @('key') } 'plean', 'rcsmoke'; Check ($r -eq "2 $(Full 'plean')") 'a research key left in the module''s ini: the release block does not start' "$r $sum"
    $r = Night @{ plean = @('package') } 'plean', 'rcsmoke'; Check ($r -eq "2 $(Full 'plean')" -and $sum -match 'not the file of its manifest') 'a changed file in the package: not flown' "$r $sum"
    $r = Night @{ plean = @('dcs') } 'plean', 'thold'; Check ($r -eq "2 $(Full 'plean')" -and $sum -match 'NightTestDcs is running') 'DCS left open: nothing more flies' "$r $sum" }
  Case 'flown' {
    $r = Night @{ thold = @('payload'); rcsmoke = @('cli') } 'thold', 'rcsmoke', 'verify'; Check ($r -eq "1 $(Full 'thold', 'rcsmoke')" -and (SumRow 'thold' 'INVALID \([^\n]*another payload') -and (SumRow 'rcsmoke' 'INVALID \([^\n]*not flown with the CLI')) 'another payload or CLI flew: INVALID' "$r $sum" }
  Case 'codex' {   # the review of 2026-12-15
    $r = Night @{ rcsmoke = @('runnerfail') } 'rcsmoke', 'verify'; Check ($r -eq "1 $(Full 'rcsmoke')" -and (SumRow 'rcsmoke' 'INVALID \(the runner failed: exit 1')) 'a failed runner with a PASS read-out opens no gate' "$r $sum"
    $r = Night @{ plean = @('swapped') } 'plean', 'rcsmoke'; Check ($r -eq "2 $(Full 'plean')" -and $sum -match 'another package than at the start') 'the package exchanged for one with the same commit prefix: stopped' "$r $sum"
    New-Item -ItemType Directory -Force (Join-Path $live 'v8\tools') | Out-Null; Set-Content (Join-Path $live 'v8\tools\finish.ps1') 'param($RunRoot) Add-Content (Join-Path $RunRoot "steps-agent.log") "FINISH DONE"'
    $r = Night @{ plean = @('died') } 'plean', 'thold'; Check ($r -eq "2 $(Full 'plean')" -and $sum -match 'its rig died; the PC was put back') 'a rig that died in its round: the PC is put back from here, the night stops' "$r $text $sum" }
  Case 'game' {
    $g = Join-Path $live 'games.txt'
    $no = @(Get-Games @{ [uint32]$PID = $false } 0); $vr = @(Get-Games @{} 250820); $fs = @(Get-Games @{ [uint32]$PID = $true } 0); $st = @(Get-Games @{} 440); $now = @(Get-Games)
    Check ($no.Count -eq 0 -and $vr.Count -eq 0 -and "$fs" -eq 'pwsh (full screen)' -and "$st" -match 'app 440' -and -not @($now | Where-Object { $_ -isnot [string] }).Count) 'the real look: nothing is nothing, a full-screen program and a Steam game are named' "$($no.Count) $($vr.Count) $fs $st / $now"
    $r = Night -Parts 'plean' -Before { Set-Content $g 'Testgame (a game)' }; Check ($r -eq '3 ' -and $sum -match 'NOT STARTED: Testgame \(a game\) is running' -and -not (Test-Path $lock)) 'a game is running: no start, named' "$r $sum"
    $r = Night -Parts 'plean' -More '-ListOnly' -Before { Set-Content $g 'Testgame (a game)' }; Check ($r -eq '0 ') '-ListOnly runs beside a game' "$r $sum"
    $r = Night -Parts 'plean' -Before { Copy-Item (Join-Path $env:WINDIR 'System32\PING.EXE') (Join-Path $live 'NightTestDcs.exe') -ErrorAction SilentlyContinue; $script:d = Start-Process (Join-Path $live 'NightTestDcs.exe') '-n 120 127.0.0.1' -WindowStyle Hidden -PassThru }; Check ($r -eq '3 ' -and $sum -match 'NOT STARTED: DCS is running' -and -not $d.HasExited) 'DCS is open: no start, and it stays open' "$r $sum"; $d | Stop-Process -Force
    $r = Night -Parts 'plean' -Before { Set-Content $slotFile "20 | opens a game | Set-Content '$g' 'Testgame (full screen)'; Start-Process pwsh -WindowStyle Hidden -ArgumentList '-NoProfile','-Command','Start-Sleep 6; Remove-Item ''$g'''`n" }
    Check ($r -eq "0 $(Full 'plean')" -and $text -match 'waiting before plean: Testgame \(full screen\) is running') 'a game opened during the night: waited for, then 20 minutes more' "$r $text $sum" }
  Case 'order' {
    $p = 'owncockpit', 'scope', 'rcsmoke', 'verify'
    $a = Night -Parts $p -More '-Release', 'first'; $b = Night -Parts $p -More '-Release', 'after:owncockpit'; $c = Night -Parts 'owncockpit', 'scope' -More '-Release', 'none'; $d = Night -Parts $p -More '-Release', 'after:nothing'
    Check ($a -eq "0 $(Full 'rcsmoke', 'verify', 'owncockpit', 'scope')" -and $b -eq "0 $(Full 'owncockpit', 'rcsmoke', 'verify', 'scope')" -and $d -eq '3 ') 'the release block first, or after a named part' "$a / $b / $d"
    Check ($c -eq "0 $(Full 'owncockpit', 'scope')") 'or not at all' "$c $text" }
  Case 'gate' {
    $p = 'rampfg', 'ccull-heavy', 'ccull-low', 'fgoffset-nodlss', 'tcull-low'
    $r = Night @{ rampfg = @('go') } $p; Check ($r -eq "0 $(Full $p)") 'GO with DLSS 5 and a pass of the trees: both second questions fly' "$r $sum"
    $r = Night @{ 'ccull-heavy' = @('undecided') } $p; Check ($r -eq "1 $(Full 'rampfg', 'ccull-heavy')" -and (SumRow 'ccull-low' 'refused') -and $sum -match 'not done: ccull-heavy, ccull-low\*\*') 'the heavy start decides nothing: low stays on the ground; a question that nobody asks any more is not "not done"' "$r $sum" }
  Case 'check' {
    $r = Night @{ scope = @('check') } 'scope', 'fgcpu'; Check ($r -eq "0 $(Full 'scope', 'scope', 'fgcpu')") 'the first three minutes failed: once more at once, then the next question' "$r $sum"
    $r = Night @{ scope = @('check', 'check', 'check') } 'scope', 'fgcpu'; Check ($r -eq "1 $(Full 'scope', 'scope', 'fgcpu')") 'and only once' "$r $sum" }
  Case 'stall' {
    $r = Night @{ plean = @('stall'); thold = @('nostall') } 'plean', 'thold'; Check ($r -match '^0' -and (SumRow 'plean' 'done \| REPORT; driver stalls: 1 OF 100 ms OR MORE, longest 250 ms \(21:00:40 CPU 0\), 1 start') -and (SumRow 'thold' 'none of 100 ms or more, longest 31 ms')) 'the stall recorder''s word stands beside the verdict and changes nothing' "$r $sum" }
  Case 'headset' {
    $h = Join-Path $live 'headset.txt'; $r = Night -Parts 'scope', 'fgcpu'; $n = @(Get-Content $h -ErrorAction SilentlyContinue); Check ($r -match '^0' -and $n.Count -eq 1 -and $n[0] -match '^key 180, Pimax off' -and -not (Test-Path (Join-Path $live 'night-headset.json'))) 'the headset is put back once, at the end' "$r $n"
    $r = Night @{ scope = @('other') } 'scope', 'fgcpu'; $n = @(Get-Content $h -ErrorAction SilentlyContinue); Check ($n.Count -eq 2) 'and after a part that failed' "$r $n" }
  Case 'disturber' {
    $x = Join-Path $live 'NightTestHub.exe'; Copy-Item (Join-Path $env:WINDIR 'System32\PING.EXE') $x -Force; $env:DCSC_DISTURBERS = 'NightTestHub'
    $h = Start-Process $x '-n 300 127.0.0.1' -WindowStyle Hidden -PassThru; $r = Night -Parts 'plean'; Check ($r -eq '3 ' -and $sum -match 'NOT STARTED: NightTestHub is running' -and -not $h.HasExited) 'a program that has to be closed runs: no start, named, not closed' "$r $sum"; $h | Stop-Process -Force -ErrorAction SilentlyContinue
    $r = Night -Parts 'plean', 'thold' -Before { Set-Content $slotFile "20 | opens it | Start-Process '$x' '-n 300 127.0.0.1' -WindowStyle Hidden" }; Check ($r -eq '1 ' -and (SumRow 'plean' 'not started \| NightTestHub is running') -and (Get-Process NightTestHub -ErrorAction SilentlyContinue)) 'opened during the night: the part does not start, and says why' "$r $sum"
    Get-Process NightTestHub -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$live\*" } | Stop-Process -Force -ErrorAction SilentlyContinue; $env:DCSC_DISTURBERS = 'no-such-hub' }
  Case 'recover' {
    New-Item -ItemType Directory -Force (Join-Path $live 'v8\tools'), (Join-Path $live 'Minidump'), (Join-Path $live 'saved\Logs') | Out-Null; $task = Join-Path $live 'task.txt'; $state = Join-Path $live 'night-state.json'
    Set-Content (Join-Path $live 'v8\tools\finish.ps1') "param(`$RunRoot) Set-Content '$(Join-Path $appdata 'draft.json')' '{}'; Add-Content (Join-Path `$RunRoot 'steps-agent.log') 'FINISH DONE'"; Set-Content (Join-Path $live 'saved\Logs\dcs.log') 'log'
    # a night whose part is cut by a blue screen; then Windows as $Facts says
    function Crash([hashtable]$Plan, [string[]]$Parts, [hashtable]$Facts = @{}, [string]$Event_ = 'blue screen, x') {
      $script:first = Night $Plan $Parts; Start-Sleep 1; $f = @{ boot = (Get-Date).ToString('o'); lastLife = (Get-Date).AddSeconds(-1).ToString('o'); autoSignIn = $true }; foreach ($k in $Facts.Keys) { $f[$k] = $Facts[$k] }
      $f | ConvertTo-Json | Set-Content (Join-Path $live 'facts.json'); if ($Event_) { Add-Content $ev "$((Get-Date).ToString('o')) $Event_" }; Set-Content (Join-Path $live 'Minidump\a.dmp') 'dump' }
    function Recover { $script:text = (& pwsh -NoProfile -NonInteractive -File (Join-Path $live 'night-recover.ps1') -TestRoot $live -TestMinute 0.3 *>&1 | Out-String); $rc = $LASTEXITCODE; $script:sum = @(Get-ChildItem $live -Filter 'night-1215-*.md' | ForEach-Object { Get-Content $_.FullName -Raw }) -join ''; "$rc $(@(Get-Content $ran | Where-Object { $_ }) -join ' ')" }
    function Is-Over { [bool](Get-Content $state -Raw | ConvertFrom-Json).over }
    $p = 'smoke-ramp', 'scope', 'fgcpu', 'rcsmoke'
    Crash @{ scope = @('crash') } $p; $cutLock = Test-Path $lock; $r = Recover; $n = @(Get-ChildItem $live -Directory -Filter 'bsod-*' | Get-ChildItem -Recurse -File | ForEach-Object Name)
    Check ($first -match "$(Full 'smoke-ramp', 'scope')$" -and $cutLock -and $r -eq "0 $(Full 'smoke-ramp', 'scope', 'fgcpu', 'rcsmoke', 'scope')") 'a blue screen in a part: the night goes on with the rest, what was cut comes last, what was done does not fly again' "$first / $r $text $sum"
    Check ($sum -match '## Recovery' -and $sum -match 'round scope-1 was cut' -and $sum -match 'goes on after a crash' -and (Get-Content (Join-Path $appdata 'draft.json')) -eq '{}' -and -not (Test-Path $lock) -and (Is-Over)) 'the PC put back, the lock gone, the summary says what happened' "$text $sum"
    Check ('a.dmp' -in $n -and 'dcs.log' -in $n -and 'as-found.json' -in $n -and 'night-state.json' -in $n) 'the dump and the logs are saved' "$n"
    Check ((Get-Content $task -Raw) -match "^remove 'DCS Control night recovery'\s+$") 'the task is removed at the end' (Get-Content $task -Raw)
    Crash @{ scope = @('crash', 'crash') } 'scope', 'fgcpu'; $null = Recover; $two = @(Get-Content $ran | Where-Object { $_ }) -join ' '; Add-Content $ev "$((Get-Date).ToString('o')) blue screen, y"; Remove-Item $task -ErrorAction SilentlyContinue; $f = Get-Content (Join-Path $live 'facts.json') -Raw | ConvertFrom-Json; Start-Sleep 1; $f.boot = (Get-Date).ToString('o'); $f.lastLife = (Get-Date).AddSeconds(-1).ToString('o'); $f | ConvertTo-Json | Set-Content (Join-Path $live 'facts.json')
    $r = Recover; Check ($two -eq (Full 'scope', 'fgcpu', 'scope') -and $r -eq "2 $two" -and $text -match 'second crash' -and (Is-Over) -and (Test-Path $task) -and -not (Test-Path $lock)) 'a second crash: cleaned up, no DCS, the task gone' "$two / $r $text"
    foreach ($c in @('power', @{}, 'restart without a shutdown, 41', '', ''), @('by-hand', @{ autoSignIn = $false }, 'blue screen, x', 'by hand', ''), @('late', @{ lastLife = (Get-Date).AddMinutes(-90).ToString('o') }, 'blue screen, x', 'more than 60', ''), @('restart', @{}, '', 'somebody restarted', ''), @('no-restart', @{ boot = (Get-Date).AddHours(-5).ToString('o') }, '', 'was not restarted', ''), @('input', @{}, 'blue screen, x', 'somebody is at the PC', 'input'), @('hub', @{}, 'blue screen, x', 'NightTestHub is running', 'hub')) {
      Crash @{ scope = @('crash') } 'scope' $c[1] $c[2]
      if ($c[0] -eq 'late') { $j = Get-Content $state -Raw | ConvertFrom-Json; $j.at = (Get-Date).AddMinutes(-95).ToString('o'); [IO.File]::WriteAllText($state, ($j | ConvertTo-Json -Depth 5)) }
      if ($c[4] -eq 'input') { Set-Content $inputFile (Get-Date).AddSeconds(60).ToString('o') }
      if ($c[4] -eq 'hub') { $x = Join-Path $live 'NightTestHub.exe'; Copy-Item (Join-Path $env:WINDIR 'System32\PING.EXE') $x -Force -ErrorAction SilentlyContinue; $env:DCSC_DISTURBERS = 'NightTestHub'; $hub = Start-Process $x '-n 300 127.0.0.1' -WindowStyle Hidden -PassThru }
      $r = Recover; $want = $(if ($c[3]) { "2 $(Full 'scope')" } else { "0 $(Full 'scope', 'scope')" })
      Check ($r -eq $want -and $text -match $c[3] -and (Is-Over) -and (Test-Path $task) -and (Get-Content (Join-Path $appdata 'draft.json')) -eq '{}') "recovery, $($c[0]): $(if ($c[3]) { "recover only ($($c[3]))" } else { 'it goes on' })" "$r $text"
      if ($c[4] -eq 'hub') { Check (-not $hub.HasExited) 'and it is not closed' ''; $hub | Stop-Process -Force -ErrorAction SilentlyContinue; $env:DCSC_DISTURBERS = 'no-such-hub' } }
    Remove-Item $task; $r = Recover; Check ($text -match 'no open night' -and (Get-Content $task -Raw) -match '^remove') 'no open night: only the task is removed' "$r $text" }
  Case 'startnight' {
    $null = Night -Parts 'plean'; $task = Join-Path $live 'task.txt'; Remove-Item $task -ErrorAction SilentlyContinue; Set-Content $ran ''; $skip = ((@($res) | Where-Object { $_ -ne 'fgcpu' }) -join ',')
    $go = { param($x) & pwsh -NoProfile -NonInteractive -File (Join-Path $live 'start-night.ps1') -Res (Join-Path $live 'two') -ResCommit bbbb -R12k (Join-Path $live 'rel') -R12kCommit cccc -TestRoot $live -TestMinute 0.3 -Timings $slotFile -Release none -Skip $skip @x *>&1 | Out-String }
    $o = & $go @('-ListOnly'); Check ($LASTEXITCODE -eq 0 -and -not (Test-Path $task)) 'start-night -ListOnly registers nothing' $o
    $o = & $go @(); $l = @(Get-Content $task -ErrorAction SilentlyContinue); Check ($LASTEXITCODE -eq 0 -and (Get-Content $ran -Raw) -match 'fgcpu@two' -and $l.Count -eq 2 -and $l[0] -match '^register .* until .*night-recover\.ps1' -and $l[1] -match '^remove') 'start-night registers the recovery before the night and removes it after' "$o $l" }
  Case 'start' {
    $r = Night -C12 'dddd'; Check ($r -eq '3 ' -and $sum -match 'wrong package') 'another commit: no start' "$r $sum"
    $r = Night -Before { Add-Content (Join-Path $module 'DcsQvCull.ini') "[D3D]`nTerrainPrefetch=1" }; Check ($r -eq '3 ' -and $sum -match 'already hold') 'a research key in the pilot''s settings: no start' "$r $sum"
    . $QuietPs1
    $r = Night -Before { [void](New-QuietRecord (Join-Path $lane "shared\$('a' * 32).lock") 'build, test (shared), started 00:00' $PID ('a' * 32)) }; Check ($r -eq '3 ' -and $sum -match 'our own work is running[^\n]*build, test') 'somebody in the lane: no start, named' "$r $sum"; Remove-Item (Join-Path $lane "shared\$('a' * 32).lock") -ErrorAction SilentlyContinue
    $env:NIGHT_PLAN = 'prefail soak'; $r = Night; $env:NIGHT_PLAN = $null; Check ($r -eq '3 ' -and $sum -match '1 pre-flight\(s\) with a FAIL') 'a pre-flight FAIL: nothing flies' "$r $sum"
    $r = Night -More '-ListOnly'; Check ($r -eq '0 ' -and -not (Test-Path $lock) -and ([regex]::Matches($sum, '\| FAIL 0 \|')).Count -eq 20 -and $sum -match 'All together 5 h 43 min') '-ListOnly: twenty pre-flights, the time added up, nothing flown' "$r $sum"
    $env:NIGHT_PLAN = 'prefail thold'; $r = Night -More '-ListOnly'; $env:NIGHT_PLAN = $null; Check ($r -eq '1 ' -and $sum -match '1 pre-flight') '-ListOnly: a FAIL is a FAIL' "$r $sum" }
  Case 'slot' {
    $r = Night -Parts 'plean' -Before { Set-Content $slotFile "# comment`n20 | first | Add-Content '$ran' `"slot`$([int](Test-Path '$lock'))`"; exit 7`n5 | long one | Start-Sleep 60`n" }
    Check ($r -eq "0 slot0 $(Full 'plean')" -and (SumRow 'timing: first' 'exit 7') -and (SumRow 'timing: long one' 'ended \(limit\)')) 'the timing slot: first, outside the lock; a failure and a limit stop nothing' "$r $sum" }
  Case 'slotlock' {   # a timing takes the exclusive lock itself. NIGHT_SLOT_CMD: another command to try in its place (it finds the lane in NIGHT_SLOT_LOCK)
    $env:NIGHT_SLOT_LOCK = $lock; $env:NIGHT_SLOT_RAN = $ran; $own = Join-Path $live 'own-timing.ps1'
    Set-Content $own ". '$QuietPs1'; if (Enter-QuietLock -What 'a timing' -Owner 'own-timing' -ExpectedMinutes 1 -TimeoutSec 30 -LockPath '$lock') { Add-Content '$ran' ('held:' + ((Get-Content '$lock' -TotalCount 1) -split ' ')[0]); [void](Exit-QuietLock -Owner 'own-timing' -LockPath '$lock') }"
    $cmd = $(if ($env:NIGHT_SLOT_CMD) { $env:NIGHT_SLOT_CMD } else { "& pwsh -NoProfile -File '$own'" })
    $r = Night -Parts 'plean' -Before { Set-Content $slotFile "100 | takes the lock | $cmd" }; $env:NIGHT_SLOT_LOCK = $env:NIGHT_SLOT_RAN = $null
    Check ($r -match "^0 held:[\w-]+,? $([regex]::Escape((Full 'plean')))$" -and -not (Test-Path $lock)) 'a timing takes the exclusive lock in the slot and gives it back before the flights' "$r $text $sum"; if ($env:NIGHT_SLOT_CMD) { $text } }
  Case 'listener' {   # the rule of the real listener, without a key pressed
    $t = [Environment]::TickCount64 + 100000
    [NightInput]::Real = 0; [NightInput]::Seen(1, $false, 0, 0, 0, $t); $a = [NightInput]::Real; [NightInput]::Seen(0, $true, 0, 3, 2, $t); $b = [NightInput]::Real; [NightInput]::Seen(0, $true, 0, 4, 3, $t + 10); $c = [NightInput]::Real; [NightInput]::Seen(1, $true, 0, 0, 0, $t + 20); $d = [NightInput]::Real
    Check ($a -eq 0 -and $b -eq 0 -and $c -eq $t + 10 -and $d -eq $t + 20) 'injected keys and a resting mouse are nobody; a moved mouse and a key are' "$a $b $c $d"
    Check ([NightInput]::Start()) 'the listener starts' ([NightInput]::State) }
  Case 'rig' {
    $me = Join-Path $live 'rig'; $t = Join-Path $live 'v8\tools'; New-Item -ItemType Directory -Force $me, $t | Out-Null
    $src = Get-Content -LiteralPath $Go -Raw
    foreach ($x in @("'E:\Storage\Code Projects\DCSControl\artifacts\validation-08'", "'$(Split-Path $t)'"), @("'E:\Storage\Code Projects\DCSControl\artifacts\.lane\quiet.lock'", "'$lock'"), @("'cl', 'link', 'ninja', 'cmake', 'ctest', 'MSBuild'", "'no such process'"), @("'xrfg*'", "'no such either*'"), @('Get-Process LogonUI ', 'Get-Process no-such-logon ')) {
      if (-not $src.Contains($x[0])) { throw "go-fgdiag has no $($x[0])" }; $src = $src.Replace($x[0], $x[1]) }
    Set-Content (Join-Path $me 'go.ps1') $src; foreach ($n in 'backup', 'prep') { Set-Content (Join-Path $t "$n.ps1") 'exit 0' }
    Set-Content (Join-Path $t 'finish.ps1') 'param($RunRoot, $RestoreCli) Add-Content (Join-Path $RunRoot "steps-agent.log") "FINISH DONE"; exit [int]$env:NIGHT_PLAN'
    Set-Content (Join-Path $me 'runner.ps1') "Copy-Item -LiteralPath '$lock' -Destination '$(Join-Path $live 'seen.txt')' -Force; exit 0"
    Set-Content (Join-Path $me 's.json') '{"seconds":1,"arms":[]}'; Set-Content (Join-Path $me 'cli.cmd') '@echo stub'
    function Round { $o = & pwsh -NoProfile -NonInteractive -File (Join-Path $me 'go.ps1') -Cli (Join-Path $me 'cli.cmd') -Scenario (Join-Path $me 's.json') -NoSteam -IgnoreUnfinished -RunnerPath (Join-Path $me 'runner.ps1') *>&1 | Out-String; "$LASTEXITCODE`n$o" }
    . $QuietPs1; Remove-Item $lock, $flag -ErrorAction SilentlyContinue
    $o = Round; $seen = Get-Content (Join-Path $live 'seen.txt') -Raw -ErrorAction SilentlyContinue
    Check ($o -match '^0\b' -and $seen -match '^fg-diag agent' -and -not (Test-Path $lock)) 'rig alone: takes the lock, writes its line, removes it' "$o $seen"
    $smi = Join-Path $live 'smi.cmd'; Set-Content $smi '@echo 617.42, 480.00, 600.00, 3090, 14001'; $env:DCSC_TEST_SMI = $smi; $o = Round; $q = [regex]::Match($o, 'round folder: ([^\r\n(]+)').Groups[1].Value.Trim(); . (Join-Path $live 'candidate.ps1')
    Check ($o -match '^0\b' -and (Get-GpuNote $q) -match '480\.00 W, as expected .*the same at its start and its end') 'the round writes the GPU''s limits at its start and end' "$o $(Get-GpuNote $q)"
    Set-Content $smi '@exit 9'; $o = Round; $env:DCSC_TEST_SMI = $null; Check ($o -match '^0\b' -and $o -match 'GPU, end: not known') 'a card that does not answer stops nothing' $o
    $env:DCSC_LOCK_OWNER = 'night'; [void](Enter-QuietLock -What 'test' -Owner 'night' -LockPath $lock); $before = Get-Content $lock -Raw
    $o = Round; $seen = Get-Content (Join-Path $live 'seen.txt') -Raw -ErrorAction SilentlyContinue
    Check ($o -match '^0\b' -and $seen -eq $before -and (Test-Path $lock) -and (Get-Content $lock -Raw) -eq $before) 'rig inside the night''s lock: flies, leaves it as it is' "$o $seen"
    $env:NIGHT_PLAN = '1'; $o = Round; $env:NIGHT_PLAN = $null
    Check ($o -match '^4\b' -and (Get-Content $lock -Raw) -match 'round interrupted' -and (Get-Content $lock -Raw) -notmatch 'token') 'a finish that fails: its line is in the lock, the token gone' $o
    # 2026-12-16: no waiting inside a round; programs that have to be closed; the headset between the rounds of a night
    $seenAt = Join-Path $live 'seen.txt'; Remove-Item $lock, $seenAt -Force -ErrorAction SilentlyContinue; $env:DCSC_QUIET_LOCK_TOKEN = $null; $env:DCSC_LOCK_OWNER = $null; $env:DCSC_TEST_WAIT_SEC = '3'
    $j = Start-Process pwsh -WindowStyle Hidden -PassThru -ArgumentList '-NoProfile', '-Command', "`$env:DCSC_QUIET_LOCK_TOKEN = `$null; . '$QuietPs1'; [void](Enter-QuietLock -What 'a long timing' -Owner 'other' -LockPath '$lock'); Start-Sleep 60"; for ($i = 0; $i -lt 100 -and -not (Test-Path $lock); $i++) { Start-Sleep -Milliseconds 200 }
    $t0 = Get-Date; $o = Round; $sec = ((Get-Date) - $t0).TotalSeconds; Check ($o -match '^3\b' -and $o -match 'the lane is held by: [^\n]*a long timing' -and $sec -lt 25 -and -not (Test-Path $seenAt)) 'a held lane ends the round at its limit, the holder named, nothing touched' "$sec $o"
    $j | Stop-Process -Force -ErrorAction SilentlyContinue; $env:DCSC_TEST_WAIT_SEC = $null; Start-Sleep 1; Remove-Item $lock -Force -ErrorAction SilentlyContinue
    $x = Join-Path $live 'NightTestHub.exe'; Copy-Item (Join-Path $env:WINDIR 'System32\PING.EXE') $x -Force -ErrorAction SilentlyContinue; $env:DCSC_DISTURBERS = 'NightTestHub'; $h = Start-Process $x '-n 300 127.0.0.1' -WindowStyle Hidden -PassThru
    $o = Round; Check ($o -match '^3\b' -and $o -match 'NightTestHub is running: not flying' -and -not $h.HasExited -and -not (Test-Path $seenAt)) 'a program that has to be closed: no round, named, not closed' $o; $h | Stop-Process -Force -ErrorAction SilentlyContinue; $env:DCSC_DISTURBERS = 'no-such-hub'
    Set-Content (Join-Path $t 'backup.ps1') 'param($RunRoot) Set-Content (Join-Path $RunRoot "as-found.json") $env:NIGHT_PLAN; exit 0'; $env:DCSC_HEADSET_FILE = Join-Path $live 'rig-headset.json'
    $env:NIGHT_PLAN = '{"screenSaverKey":"180","piServiceLauncher":"Stopped","pimaxClient":false}'; Set-Content (Join-Path $t 'finish.ps1') "param(`$RunRoot, `$RestoreCli) Copy-Item (Join-Path `$RunRoot 'as-found.json') '$(Join-Path $live 'found.json')' -Force; Add-Content (Join-Path `$RunRoot 'steps-agent.log') 'FINISH DONE'; exit 0"
    $o = Round; $f = Get-Content (Join-Path $live 'found.json') -Raw | ConvertFrom-Json; $env:NIGHT_PLAN = '{"screenSaverKey":"0","piServiceLauncher":"Running","pimaxClient":true}'; $o2 = Round; $k = Get-Content $env:DCSC_HEADSET_FILE -Raw | ConvertFrom-Json; $env:NIGHT_PLAN = $env:DCSC_HEADSET_FILE = $null
    Check ($o -match '^0\b' -and $o2 -match '^0\b' -and $f.screenSaverKey -eq '0' -and $f.piServiceLauncher -eq 'Running' -and $f.pimaxClient -and $k.screenSaverKey -eq '180' -and $k.piServiceLauncher -eq 'Stopped' -and -not $k.pimaxClient) 'in a night the headset stays awake after a round, and the first round''s true state is kept' "$o $o2 $f $k" }
} finally {
  Get-Process NightTestDcs -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$live\*" } | Stop-Process -Force -ErrorAction SilentlyContinue
  foreach ($n in $names) { [Environment]::SetEnvironmentVariable($n, $was[$n]) }
  Start-Sleep 1; Remove-Item -LiteralPath $live -Recurse -Force -ErrorAction SilentlyContinue
}
"$script:fails failed"
exit $(if ($script:fails) { 1 } else { 0 })
