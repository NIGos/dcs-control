#Requires -Version 7
# fly-r12-verify.ps1 (2026-12-11, a copy of fly-r10-verify.ps1, which is not changed): the r12 VERIFY on DCS 2.9.33.31054.
# TWO short DCS starts on census_f4_germany_f2 (F-4E ramp) with trial-r12's own payload (r12/integ bc02bccf, no rebuild):
#   verify  the pilot profile with the test flags (freeVram=false, lowerMonitor=false, keepDcsFront=true), FG / DLSS / 3D audio
#           as the pilot has them (fgMode pilot), the r10 verify schedule (suite step) -> every r10 row + the r12 rows (resolver,
#           S6 SceneLayout / OverlayCpu, Prefilter cache in the written ini, Cheeky DcsTransportWorker running).
#   vsound  the same profile with binauralAudio=false + engineCpuOptSoundCull=true (the app writes CPU Opt SoundCull only with
#           3D audio off), ~1.5 min after FLY: CPU Opt's init line must say sound=on(by=content).
# readout_verify_r12.py (criteria pre-registered in its docstring) gives PASS only when every required row of both arms holds.
# Standalone (as run-refly.ps1; does not call run-block1.ps1, never touches live\engine\): the scenario is written here
# (template.json), the payload goes to live\engine-verify\payload\ (NOT in -PreflightOnly), the developer ini is
# live\engine-verify\DcsQvCull.ini. On top of the pilot profile, only so each checked line can appear:
#   [Shadows] CascadeCache=1      the pilot has it off; "cascade cache: ready" needs it
#   [Suite] FrameStartGap=1, GpuPassTiming=1 + one suite step   "frame start: OpenXR dispatch hooked" (frame_start.h
#                                 InstallXr) and the GPU pass timing OpenXR check run only inside their suite phases
#   [Suite] HoldPose=1            the suite's held view (as every rig start)
# CPU Opt's DcsCpuOpt.log (Saved Games\DCS\Scripts\DcsQvCull\cpu-opt, next to dcs_cpu_opt.dll) is READ only: its size and
# time are noted before the flight; the rig copies it into the arm folder before its restore deletes it (DcsCpuOpt.log +
# DcsCpuOpt.copy.json, run-scenario-fgdiag.ps1 Stop-RigFlight); copied here after the rig only with an older rig.
#   pwsh -NoProfile -File fly-r12-verify.ps1 [-Trial <package>] [-Repo <checkout>] [-PreflightOnly] [-DryRun] [-Force]
# Output: live\filled-verify2933-<stamp>[-pre|-dry]\ (verify2933.json, playlist.json, preflight.md), the rig's round
#   fg-diag\runs\<yyyyMMdd-HHmm>, <round>\readout-verifyr12.md / .json, live\verifyr12\last-verifyr12.json
#   ({ item, round, verdict, at }: fly-r12-queue.ps1 flies nothing else unless it says PASS).
# Exit 0 ok (read-out written; the verdict is in the json), 2 pre-flight FAIL, 3 the rig made no round, other = the rig's code.
param([string]$Trial = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r12',
  [string]$Repo = 'E:\Storage\Code Projects\DCSControl',   # any checkout of the repository: the source is read from the package's commit
  [string]$Commit = '', [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force, [switch]$FirstStartOnly, [switch]$MenuStart)
# 2026-12-16: -MenuStart: DCS starts as a pilot starts it, the mission is loaded from the main menu (the rig's menuStart).
# 2026-12-16: -FirstStartOnly (cand-r12l's short round, the amendment of readout_verify_r12.py): the verify start alone, no vsound. Only with the
# dcs_cpu_opt.dll whose vsound start passed (20261214-2245); another one is a pre-flight FAIL.
$CpuOptFlown = '7324c68d8125117cf8ba9f6f65fa759ef1657a95fd58aad636a9695bb5cd4c33'
# 2026-12-11 night: -Commit <sha prefix> (optional) = the package's release-manifest commit (cand-r12d and later), as fly-r12-soak.ps1; default unchanged.
if ([Environment]::GetCommandLineArgs() -contains '-Background') { throw '-Background: the verify is not for the background (Germany at noon needs 48 GB of memory, and its start check wants DCS in front)' }
$ErrorActionPreference = 'Stop'
$Item = 'verifyr12'
$Live = $PSScriptRoot
$Main = 'E:\Storage\Code Projects\DCSControl'
$FgDiag = Join-Path $Main 'artifacts\motion-study\fg-diag'
$Lane = Join-Path $Main 'artifacts\.lane'
$Ramp = Join-Path $Main 'artifacts\gpu-review\live\missions\census_f4_germany_f2.miz'
$CpuLog = Join-Path ([Environment]::GetFolderPath('UserProfile')) 'Saved Games\DCS\Scripts\DcsQvCull\cpu-opt\DcsCpuOpt.log'
$WantCommit = 'bc02bccf'
if ($Commit) { $WantCommit = $Commit }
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
$st += Mark 'verify start' 35                                                        # CPU Opt's first 30 s interval line falls here
$st += Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_verify_r12.py' }     # the start-up rows: ABORT on 2.9.32, a refused hook...
$st += Step 'wait' @{ seconds = 5 }
$st += Step 'mark' @{ label = 'verify suite' }; $st += Step 'suite' @{}; $st += Step 'waitsuite' @{ seconds = 300 }
$st += Mark 'verify after' 45                                                        # one more CPU Opt interval line, the suite's logs flushed
$st += Step 'mark' @{ label = 'end' }
$i = 0; $w = 0
foreach ($s in $st) { $i++; $s | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force; if ($s.do -eq 'wait') { $w += [int]$s.seconds } }
$suiteS = 150      # the default suite on the ramp: configuration, GPU passes 5 s, frame start 10 s, the A/B bench ~2 min (stereonr 12-09: 127 s)
$arm = [pscustomobject][ordered]@{ name = 'verify'; options = @($false); mission = $Ramp; seconds = [int](15 + $w + $suiteS + 5); tailSec = 15; schedule = @($st) }
$arm | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int](5 + 15 + $w + $suiteS + 20)) -Force
# vsound: 3D audio off + CPU Opt sound culling on (UsesCpuOptSoundCull = soundCull && !binaural), no suite
$st2 = @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
  (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 }))
$st2 += Mark 'sound start' 20
$st2 += Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_verify_r12.py' }
$st2 += Step 'wait' @{ seconds = 40 }
# vbpin feasibility (REPORT, for fly-r12-vbpin.ps1's in-start design): BillboardPinAtCreation=1 from the start, one mission
# restart: does each mission load log its own "vb pin: load total" line (the billboard VBs re-created at the restart)?
$st2 += Step 'restart' @{ label = 'pin leg'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
$st2 += Mark 'leg 2' 30
$st2 += Step 'mark' @{ label = 'end' }
$i = 0; $w2 = 0
$leg2 = 1
foreach ($s2 in $st2) { $i++; $s2 | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force; if ($leg2 -gt 1) { $s2 | Add-Member -NotePropertyName leg -NotePropertyValue $leg2 -Force }; if ($s2.do -eq 'wait') { $w2 += [int]$s2.seconds }; if ($s2.do -eq 'restart') { $leg2++; $i = 0 } }
$arm2 = [pscustomobject][ordered]@{ name = 'vsound'; options = @($false); mission = $Ramp; seconds = [int](15 + $w2 + 5); tailSec = 15; schedule = @($st2)
  profileOverrides = [pscustomobject]@{ binauralAudio = $false; engineCpuOptSoundCull = $true; freeVram = $false; lowerMonitor = $false }
  engineIniPre = [pscustomobject]@{ D3D = [pscustomobject]@{ BillboardPinAtCreation = '1' } } }
$arm2 | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int](5 + 15 + $w2 + 90 + 20)) -Force
$s = Get-Content -LiteralPath (Join-Path $Live 'template.json') -Raw | ConvertFrom-Json
$s.name = $Item; $s.mission = $Ramp
$s.measures = 'r12 VERIFY (fly-r12-verify.ps1; + vsound arm: CPU Opt sound=on(by=content); r12 rows: resolver, S6 SceneLayout / OverlayCpu, prefilter cache ini, Cheeky transport worker) on DCS 2.9.34.31370: dcs.log version / mission / FLY lines; DcsQvCull.log OpenXR hooks (frame start, cockpit mask), no "not an analysed build" / "not this build''s analysed RVA", cascade cache, G-buffer recorder, shadow batching, gbuffer inst, shadow texture skip with texture sets read, ed_sound 0x6b127b3f audio hooks, reloc resolved; CPU Opt terrain / route by content, terr_calls > 0; a clean exit. readout_verify2933.py: PASS only when every required row is PASS.'
$s.cannotJudge = 'Any performance number; pass flush''s OpenXR hook (pilot PassFlush=0, not exercised); the cockpit / HUD image.'
$po = $s.profileOverrides
foreach ($n in 'frameGen', 'neuralRendering') { $po.PSObject.Properties.Remove($n) }      # the pilot's own FG / DLSS
# 2026-12-13 (before the cand-r12f flights): the pilot's live profile no longer has DLSS 5; the copy flies neuralRendering on,
# as the scenario was registered (DLSS 5 + Cheeky transport worker). The pilot's own profile is untouched.
$po | Add-Member -NotePropertyName neuralRendering -NotePropertyValue $true -Force
foreach ($kv in ([ordered]@{ freeVram = $false; lowerMonitor = $false }).GetEnumerator()) { $po | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }
$s.engineIniPre = [pscustomobject][ordered]@{
  General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }
  Suite = [ordered]@{ HoldPose = '1'; FrameStartGap = '1'; GpuPassTiming = '1' }; Shadows = [ordered]@{ CascadeCache = '1' } }
$s.sideEffects = @('1 DCS start (~5 min after FLY), DCS kept in front, no other input; simulated head and gaze; HoldPose during the suite',
  'pilot profile copy (freeVram off, lowerMonitor off), FG / DLSS as the pilot has them', 'developer ini: [Shadows] CascadeCache=1, [Suite] FrameStartGap=1 GpuPassTiming=1; one test-suite run (A/B bench ~2 min)',
  'DcsCpuOpt.log read (never written); the pilot profile re-applied after')
$s | Add-Member -NotePropertyName fgMode -NotePropertyValue 'pilot' -Force
$s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
$arms = @($arm; if (-not $FirstStartOnly) { $arm2 }); $armNames = @($arms | ForEach-Object name)
$s | Add-Member -NotePropertyName arms -NotePropertyValue $arms -Force
$s | Add-Member -NotePropertyName flyOrder -NotePropertyValue $armNames -Force
$s.seconds = $arm.seconds
$s | Add-Member -NotePropertyName keepDcsFront -NotePropertyValue $true -Force
if ($MenuStart) { $s | Add-Member -NotePropertyName menuStart -NotePropertyValue $true -Force }
$startSec = $(if ($MenuStart) { 330 } else { 270 })
$minutes = [Math]::Round((($arms | Measure-Object estSeconds -Sum).Sum + $arms.Count * $startSec) / 60.0, 1)
Write-Host "== pre-flight $Item ($($arms.Count) start(s), ~$minutes min; trial $Trial)"

# ---- machine state ------------------------------------------------------------------------------------------------
foreach ($p in 'DCS', 'DcsControl') { if (Get-Process $p -ErrorAction SilentlyContinue) { Row "$p closed" $soft "$p is running" } else { Row "$p closed" 'OK' } }
$busy = Join-Path $Lane 'pilot-busy.flag'; $lock = Join-Path $Lane 'quiet.lock'
if (Test-Path -LiteralPath $busy) { Row 'pilot-busy.flag absent' $soft 'the pilot uses the PC: no flight' } else { Row 'pilot-busy.flag absent' 'OK' }
if ((Test-Path -LiteralPath $lock) -and $env:DCSC_QUIET_LOCK_TOKEN -and (Get-Content -LiteralPath $lock -Raw) -match "token $([regex]::Escape($env:DCSC_QUIET_LOCK_TOKEN))") { Row 'quiet.lock absent' 'OK' 'held by the queue that started this' }   # 2026-12-15, as Test-Machine in fly-r12-lib.ps1
elseif (Test-Path -LiteralPath $lock) { Row 'quiet.lock absent' $soft "held: $((Get-Content -LiteralPath $lock -TotalCount 1))" } else { Row 'quiet.lock absent' 'OK' }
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
if (Test-Path -LiteralPath $man) { $m = Get-Content -LiteralPath $man -Raw | ConvertFrom-Json; $mc = [string]$m.commit; Row 'release manifest' $(if ($mc.StartsWith($WantCommit)) { 'OK' } else { 'FAIL' }) "version $($m.version), commit $mc (want r12/integ $WantCommit)" } else { Row 'release manifest' 'FAIL' "missing: $man" }
$payloadSrc = Join-Path $comp 'dcsqvcull\DcsQvCullPayload.dll'
$payOk = Test-Path -LiteralPath $payloadSrc -PathType Leaf
Row 'trial payload' $(if ($payOk) { 'OK' } else { 'FAIL' }) $(if ($payOk) { "$payloadSrc (sha $((Sha $payloadSrc).Substring(0, 12)); no rebuild: the package as it is)" } else { "missing: $payloadSrc" })
$cpuDll = Join-Path $comp 'dcsqvcull\dcs_cpu_opt.dll'
Row 'trial CPU Opt' $(if (Test-Path -LiteralPath $cpuDll) { 'OK' } else { 'FAIL' }) $(if (Test-Path -LiteralPath $cpuDll) { "$cpuDll (sha $((Sha $cpuDll).Substring(0, 12)); the app installs it at the profile apply)" } else { "missing: $cpuDll" })
if ($FirstStartOnly) { $ch = $(if (Test-Path -LiteralPath $cpuDll) { Sha $cpuDll } else { 'missing' }); Row 'CPU Opt = the one whose sound start passed' $(if ($ch -eq $CpuOptFlown) { 'OK' } else { 'FAIL' }) "sha $($ch.Substring(0, [Math]::Min(12, $ch.Length))), flown in 20261214-2245: $($CpuOptFlown.Substring(0, 12))" }
$req = @(
  @{ dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'cockpit mask: xrEndFrame hooked'; what = 'cockpit mask OpenXR hook' }
  @{ dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'frame start: OpenXR dispatch hooked'; what = 'frame start OpenXR hook' }
  @{ dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'shadow texture skip: installed'; what = 'shadow texture skip' }
  @{ dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'audio: hooks in (ed_sound.dll 0x'; what = 'audio hooks' }
  @{ dll = 'dcsqvcull\dcs_cpu_opt.dll'; string = 'event=terrain_init'; what = 'CPU Opt deferred terrain init' }
  @{ dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = "CollectionInfo and ClippingVolume layout verified"; what = 'S6 scene layout' }
  @{ dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'found by content: replay CockpitBase'; what = 'S6 overlay cpu by content' }
  @{ dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'water merge'; what = 'water merge lever (r12 dbd82a79)' }
  @{ dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'srv tail trim: setShaderResources and its 2 call sites checked'; what = 'SRV tail trim built in, not its stand-in (W-18 ships on, 2026-12-13)' })
foreach ($rq in $req) {
  $dp = Join-Path $comp $rq.dll
  $okS = (Test-Path -LiteralPath $dp) -and (Has-String ([IO.File]::ReadAllBytes($dp)) $rq.string)
  Row "string '$($rq.string)'" $(if ($okS) { 'OK' } else { 'WARN' }) "$($rq.what) in $($rq.dll)$(if (-not $okS) { ': not found as a plain string (format strings may be split); the reader decides' })"
}
if ((Test-Path -LiteralPath $Repo) -and $mc) {
  $anc = & git -C $Repo merge-base --is-ancestor 60d8227a ($mc -replace '-dirty$', '') 2>$null; $okA = $LASTEXITCODE -eq 0   # 2026-12-12: a dev build's manifest says <sha>-dirty
  Row 'commit 60d8227a (2.9.33 takes 2.9.32 layouts)' $(if ($okA) { 'OK' } else { 'FAIL' }) "in $mc ($Repo)"
} else { Row 'commit 60d8227a' 'WARN' "repo or manifest commit missing: $Repo" }

# ---- DCS, the reader, the rig ------------------------------------------------------------------------------------------
$dl = Join-Path ([Environment]::GetFolderPath('UserProfile')) 'Saved Games\DCS\Logs\dcs.log'
$ver = $(if (Test-Path -LiteralPath $dl) { (Select-String -LiteralPath $dl -Pattern 'APP \(Main\): DCS/(\S+)' | Select-Object -First 1 | ForEach-Object { $_.Matches[0].Groups[1].Value }) })
Row 'DCS of the last start' $(if ($ver -eq '2.9.34.31370') { 'OK' } elseif ($ver) { 'WARN' } else { 'INFO' }) $(if ($ver) { "dcs.log: DCS/$ver (the read-out wants 2.9.34.31370)" } else { 'no dcs.log version line' })
$tools = [ordered]@{
  'rig go-fgdiag.ps1' = Join-Path $FgDiag 'go-fgdiag.ps1'
  'rig runner' = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
  'live\readout_verify2933.py' = Join-Path $Live 'readout_verify2933.py'
  'live\readout_verify_r12.py' = Join-Path $Live 'readout_verify_r12.py'
  'live\early.py' = Join-Path $Live 'early.py'
  'live\exitrule.py' = Join-Path $Live 'exitrule.py'
  "mission $(Split-Path $Ramp -Leaf)" = $Ramp
  'trial DcsVr.Core.dll (the rig''s suite step)' = Join-Path $Trial 'files\DcsVr.Core.dll'
}
foreach ($k in $tools.Keys) { Row $k $(if (Test-Path -LiteralPath $tools[$k]) { 'OK' } else { 'FAIL' }) $tools[$k] }
$rs = $tools['rig runner']
if (Test-Path -LiteralPath $rs) { foreach ($n in @("'watchdog'", "'mark'", "'orbit'", "'suite'", "'waitsuite'", 'function Keep-DcsFront')) { $has = Select-String -LiteralPath $rs -SimpleMatch $n -Quiet; Row "rig runner has $n" $(if ($has) { 'OK' } else { 'FAIL' }) $rs } }
if ($MenuStart) {   # as Test-MenuStart in fly-r12-lib.ps1
  $miss = @('menu-start.ps1', 'entry.lua', 'Options\optionsDb.lua' | Where-Object { -not (Test-Path -LiteralPath (Join-Path $FgDiag "tools\menu_start\$_")) })
  if (-not (Select-String -LiteralPath $rs -SimpleMatch 'function Start-FromMenu' -Quiet)) { $miss += 'the runner in use does not know menuStart' }
  Row 'start from the main menu' $(if ($miss.Count) { 'FAIL' } else { 'OK' }) $(if ($miss.Count) { $miss -join ', ' } else { 'no --mission; the menu loads the mission' })
}
$gn = Join-Path $FgDiag 'go-fgdiag.next.ps1'
if ((Test-Path -LiteralPath $gn) -and (Sha $gn) -ne (Sha $tools['rig go-fgdiag.ps1'])) { Row 'go-fgdiag == .next' 'WARN' 'swap-next.ps1 has not run since the last .next edit' } else { Row 'go-fgdiag == .next' 'OK' }
$rn = Join-Path $FgDiag 'tools\run-scenario-fgdiag.next.ps1'
if ((Test-Path -LiteralPath $rn) -and (Sha $rn) -ne (Sha $rs)) { Row 'rig runner == .next' 'WARN' 'run-scenario-fgdiag.ps1 and its .next twin differ' } else { Row 'rig runner == .next' 'OK' }
$py = & py -3 -I -c "import sys; sys.path.insert(0, r'$Live'); import readout_verify2933, readout_verify_r12, early, exitrule; print('ok')" 2>&1 | Out-String
Row 'reader imports' $(if ($py.Trim() -eq 'ok') { 'OK' } else { 'FAIL' }) $py.Trim()
$src = ($mc -replace '-dirty$', '')   # without a commit the reader would judge the files on disk, which are another version's
$cs = $(if ($src) { & py -3 -I (Join-Path $Live 'readout_verify_r12.py') --check-source --repo $Repo --commit $src 2>&1 | Out-String } else { 'MISS every literal: the package names no commit' })
$miss = @($cs -split "`n" | Where-Object { $_ -match '^MISS' -and $_ -notmatch "^MISS analysed_rva: .not this build's analysed RVA." })
Row 'reader literals in the source' $(if (-not $miss.Count) { 'OK' } else { 'FAIL' }) (($cs -split "`n" | Where-Object { $_ -match '^MISS|literals found' }) -join '; ').Trim()
$cpuBefore = $(if (Test-Path -LiteralPath $CpuLog) { Get-Item -LiteralPath $CpuLog })
Row 'DcsCpuOpt.log (read only)' 'INFO' $(if ($cpuBefore) { "$CpuLog, $($cpuBefore.Length) bytes, last write $($cpuBefore.LastWriteTime.ToString('s'))" } else { "$CpuLog absent now (CPU Opt writes it at its init)" })

# ---- fill ---------------------------------------------------------------------------------------------------------
$eng = Join-Path $Live 'engine-verify'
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
$okFlags = $fpo.freeVram -eq $false -and $fpo.lowerMonitor -eq $false -and $f.keepDcsFront -eq $true -and $null -eq $fpo.frameGen -and $fpo.neuralRendering -eq $true -and $f.fgMode -eq 'pilot'
Row 'test flags' $(if ($okFlags) { 'OK' } else { 'FAIL' }) 'freeVram=false, lowerMonitor=false, keepDcsFront=true; FG / foveated: the pilot''s; DLSS 5 on (12-13)'
Row 'developer payload / ini' $(if ([string]$fpo.engineDevPayloadPath -eq $payDst -and [string]$fpo.engineDevIniPath -eq $engIni -and [string]$f.engineDevIni -eq $engIni -and $fpo.engineDevMode -eq $true) { 'OK' } else { 'FAIL' }) "$($fpo.engineDevPayloadPath); $($f.engineDevIni)"
$ei = $f.engineIniPre
$a2 = @($f.arms | Where-Object name -eq 'vsound')[0]
$okSnd = $FirstStartOnly -or ($a2 -and $a2.profileOverrides.binauralAudio -eq $false -and $a2.profileOverrides.engineCpuOptSoundCull -eq $true -and $a2.profileOverrides.freeVram -eq $false -and $a2.profileOverrides.lowerMonitor -eq $false)
Row 'vsound arm' $(if ($okSnd) { 'OK' } else { 'FAIL' }) $(if ($FirstStartOnly) { 'not flown: -FirstStartOnly' } else { 'binauralAudio=false, engineCpuOptSoundCull=true, test flags' })
$okKeys = $ei.Shadows.CascadeCache -eq '1' -and $ei.Suite.FrameStartGap -eq '1' -and $ei.Suite.GpuPassTiming -eq '1' -and $ei.Suite.HoldPose -eq '1'
$sch = @($f.arms[0].schedule)
$okSch = @($sch | Where-Object do -eq 'suite').Count -eq 1 -and @($sch | Where-Object do -eq 'waitsuite').Count -eq 1 -and @($sch | Where-Object { $_.do -eq 'watchdog' -and $_.item -eq $Item -and (Test-Path -LiteralPath $_.reader) }).Count -eq 1 -and $f.arms[0].mission -eq $Ramp
Row 'keys / schedule as designed' $(if ($okKeys -and $okSch) { 'OK' } else { 'FAIL' }) "[Shadows] CascadeCache=1, [Suite] FrameStartGap=1 GpuPassTiming=1 HoldPose=1; watchdog + suite + waitsuite; $(Split-Path $Ramp -Leaf)"
$pl = Join-Path $Out 'playlist.json'
[IO.File]::WriteAllText($pl, ([ordered]@{ items = @([ordered]@{ scenario = $fp; arms = ($armNames -join ','); label = $Item; minutes = $minutes }); pauseSec = 60; readyMinSec = 15; keepGoing = $true; expectedMinutes = [Math]::Ceiling($minutes) } | ConvertTo-Json -Depth 6), $Utf8)
Row 'estimate' 'INFO' "$($arms.Count) DCS start(s), about $minutes min (verify ~$($arm.estSeconds) s incl. the suite ~$suiteS s$(if (-not $FirstStartOnly) { ", vsound ~$($arm2.estSeconds) s" }), + $startSec s for each start)"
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
foreach ($an in $armNames) {
$armDir = @(Get-ChildItem -LiteralPath (Join-Path $round.FullName 'rig') -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match "^$Item`_$an`_\d{4}-\d{4}_(on|off)$" } | Sort-Object Name -Descending)[0]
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
} else { Write-Host "no arm folder $Item`_$an`_* in $($round.FullName)\rig: DcsCpuOpt.log not copied" }
}
& py -3 -I (Join-Path $Live 'readout_verify_r12.py') --run $round.FullName --repo $Repo @(if ($FirstStartOnly) { '--first-start-only' })
$rr = $LASTEXITCODE
$vj = Join-Path $round.FullName "readout-$Item.json"
$verdict = $(if (Test-Path -LiteralPath $vj) { [string](Get-Content -LiteralPath $vj -Raw | ConvertFrom-Json).verdict } else { 'NO READ-OUT' })
. (Join-Path $Live 'candidate.ps1')
Write-Last (Join-Path $Live "$Item\last-$Item.json") $Item $round.FullName $verdict $Trial $payDst; $dn = Get-StartNote $round.FullName; if ($dn) { Write-Host $dn }; $gn = Get-GpuNote $round.FullName; if ($gn) { Write-Host $gn }
Write-Host "VERDICT $Item`: $verdict"
exit $(if ($rc) { $rc } else { $rr })
