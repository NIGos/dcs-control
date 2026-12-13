#Requires -Version 7
# fly-r10-terrproof.ps1 (2026-12-10): the r10 CPU Opt TERRAIN PROOF start on DCS 2.9.33.31054. One short DCS start (FLY +
# ~135 s, ~7.5 min with the start) on census_f4_germany_f2_terrproof.miz (census_f4_germany_f2 + one ONCE trigger at mission
# time 60 s: SCENERY DESTRUCTION ZONE 100 % (300 m) on Ramstein's north side 1.5 km from the player, SCENERY REMOVE OBJECTS
# ZONE ALL (300 m) over Ramstein-Miesenbach; artifacts\gpu-review\live\missions\make_terrproof_miz.py). Why: CPU Opt's terrain hook
# (edterrain4.dll 0x15870) is reached only by destroyed / removed map objects (ITerrainContextImpl4 slots 21 / 22 / 26), so
# the census verify start read terr_calls=0 by design (20261210-0710); this start shows the hook counting calls.
# Modelled on fly-r10-verify.ps1 (standalone; trial-r10's own payload, no rebuild; pilot profile with the test flags
# freeVram=false, lowerMonitor=false, keepDcsFront=true; FG / DLSS as the pilot has them). No suite: only [Suite]
# HoldPose=1 (the held view, as every rig start).
# r2 (2026-12-10): runs 20261210-0956 / -1013 aborted at the F2 leg (FLY+15 s, fps 6.9 / 7.9): the 8 s trigger with 1 km zones
# stalled DCS ~5 s. Now the trigger is at mission time 60 s, the zones 300 m, no rig action from FLY+45 to FLY+120 s,
# [Log] PerfIntervalSec=4 and scenario minFps 15. The rig keeps DcsCpuOpt.log on aborts too (run-scenario-fgdiag cpuopt2).
# The read-out is readout_verify2933.py --proof --item terrproof
# --arm-name proof (AMENDMENT in its docstring): PASS needs the start-up rows, CPU Opt terrain / route by content,
# terr_calls > 0 in an interval line, and a clean exit; the suite rows are REPORT.
# CPU Opt's DcsCpuOpt.log is READ only (the rig copies it into the arm folder before its restore).
#   pwsh -NoProfile -File fly-r10-terrproof.ps1 [-Trial <package>] [-Repo <checkout>] [-PreflightOnly] [-DryRun] [-Force]
# Output: live\filled-terrproof-<stamp>[-pre|-dry]\ (terrproof.json, playlist.json, preflight.md), the rig's round
#   fg-diag\runs\<yyyyMMdd-HHmm>, <round>\readout-terrproof.md / .json, live\terrproof\last-terrproof.json.
# Exit 0 ok (read-out written; the verdict is in the json), 2 pre-flight FAIL, 3 the rig made no round, other = the rig's code.
param([string]$Trial = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r10',
  [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r10-integ',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$ErrorActionPreference = 'Stop'
$Item = 'terrproof'
$ArmName = 'proof'
$Live = $PSScriptRoot
$Main = 'E:\Storage\Code Projects\DCSControl'
$FgDiag = Join-Path $Main 'artifacts\motion-study\fg-diag'
$Lane = Join-Path $Main 'artifacts\.lane'
$Ramp = Join-Path $Main 'artifacts\gpu-review\live\missions\census_f4_germany_f2_terrproof.miz'
$MakeMiz = Join-Path $Main 'artifacts\gpu-review\live\missions\make_terrproof_miz.py'
$CpuLog = Join-Path ([Environment]::GetFolderPath('UserProfile')) 'Saved Games\DCS\Scripts\DcsQvCull\cpu-opt\DcsCpuOpt.log'
$WantCommit = 'c1ab305e'
$Utf8 = New-Object Text.UTF8Encoding($false)
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$Out = $null
for ($k = 1; $k -le 50 -and -not $Out; $k++) {
  $cand = Join-Path $Live "filled-$Item-$stamp$(if ($k -gt 1) { "-$k" })$(if ($PreflightOnly) { '-pre' } elseif ($DryRun) { '-dry' })"
  try { New-Item -ItemType Directory -Path $cand -ErrorAction Stop | Out-Null; $Out = $cand } catch { if (-not (Test-Path -LiteralPath $cand)) { throw } }
}
if (-not $Out) { throw "no free folder filled-$Item-$stamp[-2..-50]" }
function Find-Round([datetime]$Since, [string]$PlaylistPath, [string]$Filled) {   # as run-refly.ps1
  $runsDir = Join-Path $FgDiag 'runs'
  $hits = foreach ($d in @(Get-ChildItem -LiteralPath $runsDir -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{8}-\d{4}' })) {
    $log = Join-Path $d.FullName 'steps-agent.log'
    if (-not (Test-Path -LiteralPath $log)) { continue }
    $lw = (Get-Item -LiteralPath $log).LastWriteTime
    if ($lw -lt $Since) { continue }
    if (Select-String -LiteralPath $log -SimpleMatch -Quiet -Pattern @("(playlist $PlaylistPath)", "$Filled\")) { [pscustomobject]@{ Dir = $d; At = $lw } }
  }
  @($hits | Sort-Object At -Descending | Select-Object -First 1 | ForEach-Object Dir)[0]
}
$report = [Collections.Generic.List[string]]::new()
$fails = 0; $warns = 0
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
function Row([string]$What, [string]$State, [string]$Detail = '') {
  if ($State -eq 'FAIL') { $script:fails++ } elseif ($State -eq 'WARN') { $script:warns++ }
  $script:report.Add("| $What | $State | $($Detail -replace '\|', '/') |")
  $c = @{ OK = 'Green'; WARN = 'Yellow'; FAIL = 'Red'; INFO = 'Gray' }[$State]
  Write-Host ("{0,-5} {1}{2}" -f $State, $What, $(if ($Detail) { ": $Detail" })) -ForegroundColor $c
}
function Sha([string]$p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant() }
function Has-String([byte[]]$Bytes, [string]$s) {   # ASCII or UTF-16LE, as run-block1.ps1
  $hay = [Text.Encoding]::Latin1.GetString($Bytes)
  foreach ($e in @([Text.Encoding]::ASCII, [Text.Encoding]::Unicode)) { if ($hay.Contains([Text.Encoding]::Latin1.GetString($e.GetBytes($s)), [StringComparison]::Ordinal)) { return $true } }
  $false
}
function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in $More.Keys) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function Mark([string]$L, [int]$Sec) { (Step 'mark' @{ label = $L }), (Step 'wait' @{ seconds = $Sec }) }

# ---- the scenario ---------------------------------------------------------------------------------------------------
$st = @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
  (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 }))
$st += Mark 'proof start' 5                                                          # FLY+~40 s: before the trigger (mission time 60 s, ~FLY+58 s)
$st += Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_verify2933.py' }     # the start-up rows: ABORT on 2.9.32, a refused hook...
$st += Mark 'proof trigger window' 75                                                # r2: NO rig action from ~FLY+45 to ~FLY+120 (the wait checks only
                                                                                     # for a frozen DCS: newest perf line older than 3 x PerfIntervalSec = 12 s)
$st += Mark 'proof after' 15                                                         # >= 60 s after the trigger: two CPU Opt 30 s interval lines
$st += Step 'mark' @{ label = 'end' }
$i = 0; $w = 0
foreach ($s in $st) { $i++; $s | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force; if ($s.do -eq 'wait') { $w += [int]$s.seconds } }
$suiteS = 0        # no suite in the proof start
$arm = [pscustomobject][ordered]@{ name = $ArmName; options = @($false); mission = $Ramp; seconds = [int](15 + $w + $suiteS + 5); schedule = @($st) }
$arm | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int](5 + 15 + $w + $suiteS + 20)) -Force
$s = Get-Content -LiteralPath (Join-Path $Live 'template.json') -Raw | ConvertFrom-Json
$s.name = $Item; $s.mission = $Ramp
$s.measures = 'r10 CPU Opt TERRAIN PROOF on DCS 2.9.33.31054 (fly-r10-terrproof.ps1): a trigger at mission time 8 s destroys / removes map objects (census_f4_germany_f2_terrproof.miz); CPU Opt terrain / route by content and terr_calls > 0 in an interval line; dcs.log version / mission / FLY; DcsQvCull.log start-up rows (cockpit mask, analysed Visualizer, ed_sound 0x6b127b3f audio, reloc resolved); a clean exit. readout_verify2933.py --proof: PASS only when every required row is PASS.'
$s.cannotJudge = 'Any performance number; pass flush''s OpenXR hook (pilot PassFlush=0, not exercised); the cockpit / HUD image.'
$po = $s.profileOverrides
foreach ($n in 'frameGen', 'neuralRendering') { $po.PSObject.Properties.Remove($n) }      # the pilot's own FG / DLSS
foreach ($kv in ([ordered]@{ freeVram = $false; lowerMonitor = $false }).GetEnumerator()) { $po | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }
$s.engineIniPre = [pscustomobject][ordered]@{
  General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '4'; VramIntervalSec = '10' }   # r2: 4 s (frozen limit 12 s; the 1 km zones stalled DCS ~5 s)
  Suite = [ordered]@{ HoldPose = '1' } }
$s.sideEffects = @('1 DCS start (~135 s after FLY), DCS kept in front, no other input; simulated head and gaze; held view',
  'the mission destroys the map objects within 1 km of a point 1.5 km west of the player and removes those around Ramstein-Miesenbach (mission only; nothing on disk changes)',
  'pilot profile copy (freeVram off, lowerMonitor off), FG / DLSS as the pilot has them', 'developer ini: [Suite] HoldPose=1 only; no test suite',
  'DcsCpuOpt.log read (never written); the pilot profile re-applied after')
$s | Add-Member -NotePropertyName fgMode -NotePropertyValue 'pilot' -Force
$s | Add-Member -NotePropertyName minFps -NotePropertyValue 15 -Force      # r2: the awake rule's fps floor (rig default 20); a sleeping headset runs DCS at 6-13 fps, the display state is checked too
$s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
$s | Add-Member -NotePropertyName arms -NotePropertyValue @($arm) -Force
$s | Add-Member -NotePropertyName flyOrder -NotePropertyValue @($ArmName) -Force
$s.seconds = $arm.seconds
$s | Add-Member -NotePropertyName keepDcsFront -NotePropertyValue $true -Force
$minutes = [Math]::Round(($arm.estSeconds + 270) / 60.0, 1)
Write-Host "== pre-flight $Item (1 start, ~$minutes min; trial $Trial)"

# ---- machine state ------------------------------------------------------------------------------------------------
foreach ($p in 'DCS', 'DcsControl') { if (Get-Process $p -ErrorAction SilentlyContinue) { Row "$p closed" $soft "$p is running" } else { Row "$p closed" 'OK' } }
$busy = Join-Path $Lane 'pilot-busy.flag'; $lock = Join-Path $Lane 'quiet.lock'
if (Test-Path -LiteralPath $busy) { Row 'pilot-busy.flag absent' $soft 'the pilot uses the PC: no flight' } else { Row 'pilot-busy.flag absent' 'OK' }
if (Test-Path -LiteralPath $lock) { Row 'quiet.lock absent' $soft "held: $((Get-Content -LiteralPath $lock -TotalCount 1))" } else { Row 'quiet.lock absent' 'OK' }
$prompts = @(Get-Process PickerHost, consent, CredentialUIBroker -ErrorAction SilentlyContinue | ForEach-Object { "$($_.ProcessName) pid $($_.Id)" })
Row 'no picker / consent window' $(if ($prompts.Count) { 'WARN' } else { 'OK' }) $(if ($prompts.Count) { "open: $($prompts -join '; ') - close it before the flight" } else { 'none open' })
$free = [Math]::Round((Get-PSDrive E).Free / 1GB)
Row 'free disk on E:' $(if ($free -ge 10) { 'OK' } else { 'FAIL' }) "$free GB (10 GB wanted)"

# ---- the trial package ----------------------------------------------------------------------------------------------
$Trial = (Resolve-Path -LiteralPath $Trial).Path
$cli = Join-Path $Trial 'files\DcsVr.Cli.exe'; $comp = Join-Path $Trial 'files\components'
if (Test-Path -LiteralPath $cli) { Row 'trial CLI' 'OK' "$cli ($((Get-Item -LiteralPath $cli).VersionInfo.FileVersion))" } else { Row 'trial CLI' 'FAIL' "missing: $cli" }
$man = Join-Path $Trial 'release-manifest.json'
$mc = ''
if (Test-Path -LiteralPath $man) { $m = Get-Content -LiteralPath $man -Raw | ConvertFrom-Json; $mc = [string]$m.commit; Row 'release manifest' $(if ($mc.StartsWith($WantCommit)) { 'OK' } else { 'FAIL' }) "version $($m.version), commit $mc (want r10/integ $WantCommit)" } else { Row 'release manifest' 'FAIL' "missing: $man" }
$payloadSrc = Join-Path $comp 'dcsqvcull\DcsQvCullPayload.dll'
$payOk = Test-Path -LiteralPath $payloadSrc -PathType Leaf
Row 'trial payload' $(if ($payOk) { 'OK' } else { 'FAIL' }) $(if ($payOk) { "$payloadSrc (sha $((Sha $payloadSrc).Substring(0, 12)); no rebuild: the package as it is)" } else { "missing: $payloadSrc" })
$cpuDll = Join-Path $comp 'dcsqvcull\dcs_cpu_opt.dll'
Row 'trial CPU Opt' $(if (Test-Path -LiteralPath $cpuDll) { 'OK' } else { 'FAIL' }) $(if (Test-Path -LiteralPath $cpuDll) { "$cpuDll (sha $((Sha $cpuDll).Substring(0, 12)); the app installs it at the profile apply)" } else { "missing: $cpuDll" })
$req = @(
  @{ dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'cockpit mask: xrEndFrame hooked'; what = 'cockpit mask OpenXR hook' }
  @{ dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'frame start: OpenXR dispatch hooked'; what = 'frame start OpenXR hook' }
  @{ dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'shadow texture skip: installed'; what = 'shadow texture skip' }
  @{ dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'audio: hooks in (ed_sound.dll 0x'; what = 'audio hooks' }
  @{ dll = 'dcsqvcull\dcs_cpu_opt.dll'; string = 'event=terrain_init'; what = 'CPU Opt deferred terrain init' })
foreach ($rq in $req) {
  $dp = Join-Path $comp $rq.dll
  $okS = (Test-Path -LiteralPath $dp) -and (Has-String ([IO.File]::ReadAllBytes($dp)) $rq.string)
  Row "string '$($rq.string)'" $(if ($okS) { 'OK' } else { 'WARN' }) "$($rq.what) in $($rq.dll)$(if (-not $okS) { ': not found as a plain string (format strings may be split); the reader decides' })"
}
if ((Test-Path -LiteralPath $Repo) -and $mc) {
  $anc = & git -C $Repo merge-base --is-ancestor 60d8227a $mc 2>$null; $okA = $LASTEXITCODE -eq 0
  Row 'commit 60d8227a (2.9.33 takes 2.9.32 layouts)' $(if ($okA) { 'OK' } else { 'FAIL' }) "in $mc ($Repo)"
} else { Row 'commit 60d8227a' 'WARN' "repo or manifest commit missing: $Repo" }

# ---- DCS, the reader, the rig ------------------------------------------------------------------------------------------
$dl = Join-Path ([Environment]::GetFolderPath('UserProfile')) 'Saved Games\DCS\Logs\dcs.log'
$ver = $(if (Test-Path -LiteralPath $dl) { (Select-String -LiteralPath $dl -Pattern 'APP \(Main\): DCS/(\S+)' | Select-Object -First 1 | ForEach-Object { $_.Matches[0].Groups[1].Value }) })
Row 'DCS of the last start' $(if ($ver -eq '2.9.33.31054') { 'OK' } elseif ($ver) { 'WARN' } else { 'INFO' }) $(if ($ver) { "dcs.log: DCS/$ver (the read-out wants 2.9.33.31054)" } else { 'no dcs.log version line' })
$tools = [ordered]@{
  'rig go-fgdiag.ps1' = Join-Path $FgDiag 'go-fgdiag.ps1'
  'rig runner' = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
  'live\readout_verify2933.py' = Join-Path $Live 'readout_verify2933.py'
  'live\early.py' = Join-Path $Live 'early.py'
  'live\exitrule.py' = Join-Path $Live 'exitrule.py'
  "mission $(Split-Path $Ramp -Leaf)" = $Ramp
  'mission builder make_terrproof_miz.py' = $MakeMiz
}
foreach ($k in $tools.Keys) { Row $k $(if (Test-Path -LiteralPath $tools[$k]) { 'OK' } else { 'FAIL' }) $tools[$k] }
$rs = $tools['rig runner']
if (Test-Path -LiteralPath $rs) { foreach ($n in @("'watchdog'", "'mark'", "'orbit'", 'function Keep-DcsFront')) { $has = Select-String -LiteralPath $rs -SimpleMatch $n -Quiet; Row "rig runner has $n" $(if ($has) { 'OK' } else { 'FAIL' }) $rs } }
$gn = Join-Path $FgDiag 'go-fgdiag.next.ps1'
if ((Test-Path -LiteralPath $gn) -and (Sha $gn) -ne (Sha $tools['rig go-fgdiag.ps1'])) { Row 'go-fgdiag == .next' 'WARN' 'swap-next.ps1 has not run since the last .next edit' } else { Row 'go-fgdiag == .next' 'OK' }
$rn = Join-Path $FgDiag 'tools\run-scenario-fgdiag.next.ps1'
if ((Test-Path -LiteralPath $rn) -and (Sha $rn) -ne (Sha $rs)) { Row 'rig runner == .next' 'WARN' 'run-scenario-fgdiag.ps1 and its .next twin differ' } else { Row 'rig runner == .next' 'OK' }
$py = & py -3 -I -c "import sys; sys.path.insert(0, r'$Live'); import readout_verify2933, early, exitrule; print('ok')" 2>&1 | Out-String
Row 'reader imports' $(if ($py.Trim() -eq 'ok') { 'OK' } else { 'FAIL' }) $py.Trim()
$cs = & py -3 -I (Join-Path $Live 'readout_verify2933.py') --check-source --repo $Repo 2>&1 | Out-String
Row 'reader literals in the source' $(if ($LASTEXITCODE -eq 0) { 'OK' } else { 'FAIL' }) (($cs -split "`n" | Where-Object { $_ -match '^MISS|literals found' }) -join '; ').Trim()
$mc2 = & py -3 -I $MakeMiz check 2>&1 | Out-String
Row 'proof mission check (make_terrproof_miz.py check)' $(if ($LASTEXITCODE -eq 0) { 'OK' } else { 'FAIL' }) (($mc2 -split "`n" | Where-Object { $_ -match '^(CHECK|DCS luae|zone )' }) -join '; ').Trim()
$cpuBefore = $(if (Test-Path -LiteralPath $CpuLog) { Get-Item -LiteralPath $CpuLog })
Row 'DcsCpuOpt.log (read only)' 'INFO' $(if ($cpuBefore) { "$CpuLog, $($cpuBefore.Length) bytes, last write $($cpuBefore.LastWriteTime.ToString('s'))" } else { "$CpuLog absent now (CPU Opt writes it at its init)" })

# ---- fill ---------------------------------------------------------------------------------------------------------
$eng = Join-Path $Live 'engine-terrproof'
$payDst = Join-Path $eng 'payload\DcsQvCullPayload.dll'; $engIni = Join-Path $eng 'DcsQvCull.ini'
if ($PreflightOnly) { Row 'payload copy' 'INFO' "-PreflightOnly: not copied ($payloadSrc -> $payDst at the flight)" }
elseif ($payOk) { New-Item -ItemType Directory -Force (Join-Path $eng 'payload') | Out-Null; Copy-Item -LiteralPath $payloadSrc -Destination $payDst -Force; Row 'payload copy' 'OK' $payDst }
$j = { param($v) ($v | ConvertTo-Json).Trim('"') }
$map = [ordered]@{ '@@PAYLOAD@@' = (& $j $payDst); '@@ENGINE_INI@@' = (& $j $engIni); '@@REPO@@' = (& $j $Repo); '@@LIVE@@' = (& $j $Live) }
$txt = $s | ConvertTo-Json -Depth 20
foreach ($k in $map.Keys) { $txt = $txt.Replace($k, $map[$k]) }
$fp = Join-Path $Out "$Item.json"
[IO.File]::WriteAllText($fp, $txt, $Utf8)
$left = @(Select-String -LiteralPath $fp -Pattern '@@[A-Z_]+@@' -AllMatches | ForEach-Object { $_.Matches.Value } | Sort-Object -Unique)
Row 'placeholders filled' $(if ($left.Count) { 'FAIL' } else { 'OK' }) $(if ($left.Count) { "left: $($left -join ', ')" } else { $fp })
$f = Get-Content -LiteralPath $fp -Raw | ConvertFrom-Json
$fpo = $f.profileOverrides
$okFlags = $fpo.freeVram -eq $false -and $fpo.lowerMonitor -eq $false -and $f.keepDcsFront -eq $true -and $null -eq $fpo.frameGen -and $null -eq $fpo.neuralRendering -and $f.fgMode -eq 'pilot'
Row 'test flags' $(if ($okFlags) { 'OK' } else { 'FAIL' }) 'freeVram=false, lowerMonitor=false, keepDcsFront=true; FG / DLSS / foveated: the pilot''s'
Row 'developer payload / ini' $(if ([string]$fpo.engineDevPayloadPath -eq $payDst -and [string]$fpo.engineDevIniPath -eq $engIni -and [string]$f.engineDevIni -eq $engIni -and $fpo.engineDevMode -eq $true) { 'OK' } else { 'FAIL' }) "$($fpo.engineDevPayloadPath); $($f.engineDevIni)"
$ei = $f.engineIniPre
$okKeys = $ei.Suite.HoldPose -eq '1' -and $null -eq $ei.Shadows -and $null -eq $ei.Suite.FrameStartGap
$sch = @($f.arms[0].schedule)
$okSch = @($sch | Where-Object { $_.do -in 'suite', 'waitsuite' }).Count -eq 0 -and @($sch | Where-Object { $_.do -eq 'watchdog' -and $_.item -eq $Item -and (Test-Path -LiteralPath $_.reader) }).Count -eq 1 -and $f.arms[0].mission -eq $Ramp
Row 'keys / schedule as designed' $(if ($okKeys -and $okSch) { 'OK' } else { 'FAIL' }) "[Suite] HoldPose=1; watchdog, no suite; $(Split-Path $Ramp -Leaf)"
$pl = Join-Path $Out 'playlist.json'
[IO.File]::WriteAllText($pl, ([ordered]@{ items = @([ordered]@{ scenario = $fp; arms = $ArmName; label = $Item; minutes = $minutes }); pauseSec = 60; readyMinSec = 15; keepGoing = $true; expectedMinutes = [Math]::Ceiling($minutes) } | ConvertTo-Json -Depth 6), $Utf8)
Row 'estimate' 'INFO' "1 DCS start, about $minutes min (flight ~$($arm.estSeconds) s no suite, + 270 s start)"
Row 'headset' 'INFO' 'awake recipe: headset on its stand facing the light, screen saver Off, Pimax Play running'
$md = @("# Pre-flight $Item $stamp", '', "trial: $Trial", "payload: $payloadSrc -> $payDst$(if ($PreflightOnly) { ' (not copied: -PreflightOnly)' })", "repo: $Repo", '', '| check | state | detail |', '|---|---|---|') + $report + @('', "FAIL $fails, WARN $warns")
[IO.File]::WriteAllLines((Join-Path $Out 'preflight.md'), $md)
Write-Host "pre-flight: FAIL $fails, WARN $warns -> $(Join-Path $Out 'preflight.md')"
if ($PreflightOnly) { exit $(if ($fails) { 2 } else { 0 }) }
if ($fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL; -Force to fly anyway)'; exit 2 }

# ---- the flight ---------------------------------------------------------------------------------------------------
try { (Get-Process -Id $PID).PriorityClass = 'Normal' } catch { }    # DCS inherits the rig's priority
$rigStart = (Get-Date).AddSeconds(-2)
$ga = @('-NoProfile', '-File', (Join-Path $FgDiag 'go-fgdiag.ps1'), '-Cli', $cli, '-Playlist', $pl)
if ($DryRun) { $ga += '-DryRun' }
Write-Host "pwsh $($ga -join ' ')"
& pwsh @ga
$rc = $LASTEXITCODE
$round = Find-Round $rigStart $pl $Out
if (-not $round) { Write-Host "the rig made no round folder for $pl (exit $rc)"; exit $(if ($rc) { $rc } elseif ($DryRun) { 0 } else { 3 }) }
Write-Host "round: $($round.FullName) (rig exit $rc)"
Copy-Item -LiteralPath (Join-Path $Out 'preflight.md') -Destination $round.FullName -Force
if ($DryRun) { Write-Host 'dry run: no read-out (nothing flown)'; exit $rc }
try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch { }
# CPU Opt's log: copied (read, never written) into the arm folder with when it was last written
$armDir = @(Get-ChildItem -LiteralPath (Join-Path $round.FullName 'rig') -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match "^$Item`_$ArmName`_\d{4}-\d{4}_(on|off)$" } | Sort-Object Name -Descending)[0]
if ($armDir -and (Test-Path -LiteralPath (Join-Path $armDir.FullName 'DcsCpuOpt.copy.json'))) {
  # 2026-12-10 (cpu-opt): the rig copies DcsCpuOpt.log before its restore (the restore deletes it as the app's runtime log;
  # read here, after the rig, it was always gone: 20261210-0620 cpu_* FAIL with no log). That copy is the one read.
  $rm = Get-Content -LiteralPath (Join-Path $armDir.FullName 'DcsCpuOpt.copy.json') -Raw | ConvertFrom-Json
  Write-Host "DcsCpuOpt.log copied by the rig before the restore -> $($armDir.FullName) (written this start: $($rm.writtenThisStart)$(if ($rm.why) { "; $($rm.why)" }))"
} elseif ($armDir) {
  $meta =[ordered]@{ source = $CpuLog; started = $rigStart.ToString('s'); sizeBefore = $(if ($cpuBefore) { $cpuBefore.Length } else { $null }) }
  if (Test-Path -LiteralPath $CpuLog) {
    $ci = Get-Item -LiteralPath $CpuLog
    try { $fs = [IO.File]::Open($CpuLog, 'Open', 'Read', 'ReadWrite,Delete'); try { $o = [IO.File]::Create((Join-Path $armDir.FullName 'DcsCpuOpt.log')); try { $fs.CopyTo($o) } finally { $o.Dispose() } } finally { $fs.Dispose() } }
    catch { $meta.why = "copy failed: $($_.Exception.Message)" }
    $meta.lastWrite = $ci.LastWriteTime.ToString('s'); $meta.sizeAfter = $ci.Length; $meta.writtenThisStart = $ci.LastWriteTime -gt $rigStart
  } else { $meta.why = "$CpuLog absent after the flight"; $meta.writtenThisStart = $false }
  [IO.File]::WriteAllText((Join-Path $armDir.FullName 'DcsCpuOpt.copy.json'), ($meta | ConvertTo-Json), $Utf8)
  Write-Host "DcsCpuOpt.log -> $($armDir.FullName) (written this start: $($meta.writtenThisStart))"
} else { Write-Host "no arm folder $Item`_$ArmName`_* in $($round.FullName)\rig: DcsCpuOpt.log not copied" }
& py -3 -I (Join-Path $Live 'readout_verify2933.py') --run $round.FullName --repo $Repo --proof --item $Item --arm-name $ArmName
$rr = $LASTEXITCODE
$vj = Join-Path $round.FullName "readout-$Item.json"
$verdict = $(if (Test-Path -LiteralPath $vj) { [string](Get-Content -LiteralPath $vj -Raw | ConvertFrom-Json).verdict } else { 'NO READ-OUT' })
New-Item -ItemType Directory -Force (Join-Path $Live $Item) | Out-Null
[IO.File]::WriteAllText((Join-Path $Live "$Item\last-$Item.json"), ([ordered]@{ item = $Item; round = $round.FullName; verdict = $verdict; at = (Get-Date).ToString('s') } | ConvertTo-Json), $Utf8)
Write-Host "VERDICT $Item`: $verdict"
exit $(if ($rc) { $rc } else { $rr })
