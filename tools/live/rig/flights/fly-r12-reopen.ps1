#Requires -Version 7
# fly-r12-reopen.ps1 (2026-12-11, a copy of fly-r10-reopen.ps1, not changed): defaults trial-r12 / r12-integ, release
# manifest commit bc02bccf (r12/integ); rules (readout_reopen.py, amendments A1 / A2) unchanged. Original header:
# fly-r10-reopen.ps1 (2026-12-10): the reopened weak closures that fly on trial-r10 AS IT IS (no rebuild), from
# audit-2026-12-10\reopen\PLAN.md. Criteria pre-registered in readout_reopen.py's docstring (written before any flight).
#   -Item sfilt   W3 split filter net saving + the R3 SRV span and R15 F3 join tail counters (suite tail). 2 starts:
#                 sfv  VERDICT  heavy_germany_f4, FG off, DLSS 5 off; [D3D] SplitFilter live 0/1, A/A + 24 x 40 s = 12 pairs,
#                               then the key back to 1 and one suite run (SrvSpanCount, JoinTailCount; no engine A/B)
#                 sffg REPORT   F-4E ramp F1, the pilot FG regime, 8 x 40 s, headroom only
#   -Item mtlock  cpu.md b.1 step L1 under FG (REPORT, can only RAISE the biased-lock item). 1 start: lkfg, F-4E ramp F1, pilot
#                 FG regime, [D3D] SubmitThread=1 (start only) SubmitThreadPause=1 MtLockBench=1, 120 s.
# Standalone like fly-r10-verify.ps1: the scenario is written here (template.json), the payload goes to live\engine-reopen\payload\
# (not in -PreflightOnly), the developer ini is live\engine-reopen\DcsQvCull.ini; the rig's round is fg-diag\runs\<stamp>.
#   pwsh -NoProfile -File fly-r10-reopen.ps1 -Item sfilt|mtlock [-Trial <package>] [-Repo <checkout>] [-Ref <FG-off mtlock arm>]
#        [-PreflightOnly] [-DryRun] [-Force]
# LANE: refuses (pre-flight FAIL) while artifacts\.lane\quiet.lock or pilot-busy.flag exists or DCS / DCS Control runs; the
# python checks are skipped while any of them holds (READ/EDIT only then). Never touches the lock.
# Exit 0 ok (read-out written), 2 pre-flight FAIL, 3 the rig made no round, other = the rig's code.
param([Parameter(Mandatory)][ValidateSet('sfilt', 'mtlock')][string]$Item,
  [string]$Trial = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r12',
  [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ',
  [string]$HeavyMission = 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\live\missions\heavy_germany_f4.miz',
  [string]$Ref = '', [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$Main = 'E:\Storage\Code Projects\DCSControl'
$FgDiag = Join-Path $Main 'artifacts\motion-study\fg-diag'
$Lane = Join-Path $Main 'artifacts\.lane'
$Ramp = Join-Path $Main 'artifacts\gpu-review\live\missions\census_f4_germany_f2.miz'
$WantCommit = 'bc02bccf'
$Utf8 = New-Object Text.UTF8Encoding($false)
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$Out = $null
for ($k = 1; $k -le 50 -and -not $Out; $k++) {
  $cand = Join-Path $Live "filled-reopen-$Item-$stamp$(if ($k -gt 1) { "-$k" })$(if ($PreflightOnly) { '-pre' } elseif ($DryRun) { '-dry' })"
  try { New-Item -ItemType Directory -Path $cand -ErrorAction Stop | Out-Null; $Out = $cand } catch { if (-not (Test-Path -LiteralPath $cand)) { throw } }
}
if (-not $Out) { throw "no free folder filled-reopen-$Item-$stamp[-2..-50]" }
function Find-Round([datetime]$Since, [string]$PlaylistPath, [string]$Filled) {   # as fly-r10-verify.ps1
  $hits = foreach ($d in @(Get-ChildItem -LiteralPath (Join-Path $FgDiag 'runs') -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{8}-\d{4}' })) {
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
function Has-String([byte[]]$Bytes, [string]$s) {
  $hay = [Text.Encoding]::Latin1.GetString($Bytes)
  foreach ($e in @([Text.Encoding]::ASCII, [Text.Encoding]::Unicode)) { if ($hay.Contains([Text.Encoding]::Latin1.GetString($e.GetBytes($s)), [StringComparison]::Ordinal)) { return $true } }
  $false
}

# ---- scenario building blocks (as gen-refly.ps1) ----------------------------------------------------------------------
$BlockSec = 40; $AaSec = 45; $SettleLead = 20
$Pat = @('off', 'on', 'on', 'off', 'on', 'off', 'off', 'on')
$Reader = '@@LIVE@@\readout_reopen.py'
function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in $More.Keys) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function Lead { @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
    (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 })) }   # F1 after model time 17 s (CLOSURES fact 1)
function Watchdog { Step 'watchdog' @{ reader = $Reader; item = $Item } }
function KeyStep($K, [string]$V) { Step 'engineini' @{ section = $K.section; set = [ordered]@{ $K.key = $V } } }
# $AaOn: the A/A runs with the key ON (amendment 2026-12-10 after round 20261210-1319: SplitFilter=0 itself moves the heavy
# scene from CPU-bound to GPU / mixed at the same fps, so an A/A at 0 measured the lever, not the scene; vg_cpu's CPU share
# 1.00 had the filter at its default 1). The CPU-bound gate rule is unchanged.
function Abba($K, [int]$N, [switch]$AaOn) {
  $aa = $(if ($AaOn) { $K.on } else { $K.off }); $cur = $aa
  $o = @(Lead) + @(Step 'mark' @{ label = 'settle' }) + @(Step 'wait' @{ seconds = $SettleLead }) + @(KeyStep $K $aa)
  foreach ($q in 1, 2) { $o += Step 'mark' @{ label = "aa $q" }; $o += Step 'wait' @{ seconds = $AaSec } }
  for ($i = 1; $i -le $N; $i++) {
    $w = $Pat[($i - 1) % $Pat.Count]; $v = $(if ($w -eq 'on') { $K.on } else { $K.off })
    if ($v -ne $cur) { $o += KeyStep $K $v; $cur = $v }
    $o += Step 'mark' @{ label = "block $i $w" }
    if ($i -eq 3) { $o += Watchdog }
    $o += Step 'wait' @{ seconds = $BlockSec }
  }
  $o
}
function Set-Schedule($Arm, [object[]]$Steps, [int]$Extra = 20) {
  $i = 0; $w = 0
  foreach ($s in $Steps) { $i++; $s | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force; if ($s.do -eq 'wait') { $w += [int]$s.seconds } }
  $Arm.schedule = @($Steps)
  $Arm.seconds = [int](15 + $w + $Extra + 5)
  $Arm | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int](5 + 15 + $w + $Extra + 20)) -Force
}
function Arm([string]$Name, [string]$Mission, [hashtable]$Prof) {
  $po = [pscustomobject]$Prof
  $po | Add-Member -NotePropertyName freeVram -NotePropertyValue $false -Force
  $po | Add-Member -NotePropertyName lowerMonitor -NotePropertyValue $false -Force
  [pscustomobject][ordered]@{ name = $Name; options = @($false); mission = $Mission; seconds = 0; schedule = @(); fgMode = 'normal'; profileOverrides = $po }
}
$ProfCpu = @{ frameGen = 'Off'; neuralRendering = $false }
$ProfFg = @{ frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; neuralRendering = $true }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' }; D3D = [ordered]@{ SmallExactLogSec = '2' } }

if ($Item -eq 'sfilt') {
  $K = [pscustomobject]@{ section = 'D3D'; key = 'SplitFilter'; off = '0'; on = '1' }
  foreach ($kv in ([ordered]@{ SrvSpanCount = '1'; JoinTailCount = '1'; BenchEngine = '0'; GpuPassTiming = '0'; FrameStartGap = '0' }).GetEnumerator()) { $pre.Suite[$kv.Key] = $kv.Value }
  # Amendment A2 (2026-12-10, after the INVALID re-fly 20261210-1502, CPU share 0.47 with the A/A at 1): the start keys are
  # block5\cum_heavy.json's (heavy_germany_f4, FG / DLSS 5 off, CPU share 1.00 of 78 s in 20261210-1426); mission, camera,
  # profile and the recorder load were already the same. The difference was the [D3D] billboard / trees / submit keys
  # below (sfv flew without them) and the [RtMeasure] lines. The gate rule is unchanged.
  foreach ($kv in ([ordered]@{ BillboardPack = '272'; BillboardPinAtCreation = '1'; BillboardPrefilterCache = '1'; BillboardVbSpread = '256'
        BillboardVbSpreadLogSec = '5'; BillboardVbSpreadTiming = '0'; SubmitThread = '0'; TreesByLimit = '0'; TreesByLimitDwellSec = '60'
        TreesByLimitGpuMs = '2.0'; TreesByLimitMarginMs = '1.0'; TreesByLimitPinnedGpuMs = '1.0'; TreesByLimitPinnedMarginMs = '0.5'
        TreesByLimitPinnedRtMs = '0.5'; TreesByLimitRenderPct = '85'; TreesByLimitRtMs = '1.0'; TreesByLimitSec = '10' }).GetEnumerator()) { $pre.D3D[$kv.Key] = $kv.Value }
  $pre['RtMeasure'] = [ordered]@{ EmptySkip2 = '0'; LogSec = '5' }
  $st = @(Abba $K 24 -AaOn) + @(KeyStep $K $K.on) + @(Step 'wait' @{ seconds = 5 })
  $st += Step 'mark' @{ label = 'tail suite' }; $st += Step 'suite' @{}; $st += Step 'waitsuite' @{ seconds = 180 }
  $st += Step 'wait' @{ seconds = 5 }; $st += Step 'mark' @{ label = 'end' }
  $a1 = Arm 'sfv' '@@HEAVY_MISSION@@' $ProfCpu; Set-Schedule $a1 $st 40
  $a2 = Arm 'sffg' $Ramp $ProfFg; Set-Schedule $a2 (@(Abba $K 8 -AaOn) + @(KeyStep $K $K.on) + @(Step 'mark' @{ label = 'end' }))
  $arms = @($a1, $a2)
  $measures = 'reopen sfilt (W3): [D3D] SplitFilter live 0 / 1. sfv VERDICT: heavy_germany_f4, FG off, DLSS 5 off, A/A 2 x 45 s + 24 x 40 s = 12 ABBA pairs, frame interval, CPU share >= 0.60; GO / PASS = the shipped filter stands; KILL = the filter is slower (default 0 candidate, confirm with sffg). Then the key back to 1 and one suite run: R3 SRV span share (open >= 0.30, closed < 0.10) and R15 F3 join tail (open >= 0.20 ms/frame, closed < 0.10). sffg REPORT: pilot FG on the ramp, 8 x 40 s, headroom only. Criteria: readout_reopen.py docstring.'
  $cannot = 'Scenes other than the heavy mission and the ramp; the per-op split (SplitFilterOps) of the filter; GPU time.'
  $side = @('2 DCS starts (sfv heavy, sffg ramp)', '[D3D] SplitFilter rewritten live in the developer ini (0 / 1), back to 1 at the end', 'sfv: one test-suite run (SRV span and join tail counters, 5 s each; no engine A/B)', 'sfv: DLSS 5 off, frame generation off')
  $reqStrings = @('SplitFilter', 'SrvSpanCount', 'JoinTailCount', 'split filter: DCS context')
} else {
  $pre.D3D['SubmitThread'] = '1'; $pre.D3D['SubmitThreadPause'] = '1'; $pre.D3D['MtLockBench'] = '1'
  $st = @(Lead) + @(Step 'mark' @{ label = 'lock fg' }) + @(Step 'wait' @{ seconds = 40 }) + @(Watchdog) + @(Step 'wait' @{ seconds = 80 }) + @(Step 'mark' @{ label = 'end' })
  $a1 = Arm 'lkfg' $Ramp $ProfFg; Set-Schedule $a1 $st
  $arms = @($a1)
  $measures = 'reopen mtlock (cpu.md b.1 L1 under FG): [D3D] SubmitThread=1, SubmitThreadPause=1 (window never opens), MtLockBench=1, pilot FG regime on the F-4E ramp F1, 120 s. REPORT: RAISE when the FG cold pair median >= the FG-off reference + 3 ns or the slowest single pair median >= 1000 ns; else NO CHANGE (cannot close). Criteria: readout_reopen.py docstring.'
  $cannot = 'Lock contention inside the frame (the probe runs at the frame boundary); the biased lock''s own cost; the split filter (refused while the submit proxy wraps the context).'
  $side = @('1 DCS start (ramp)', '[D3D] SubmitThread=1 at the start (the submission proxy installed, window paused)', 'pilot FG regime (DLSS 5 on)')
  $reqStrings = @('MtLockBench', 'SubmitThreadPause', 'mtlock probe')
}
$s = Get-Content -LiteralPath (Join-Path $Live 'template.json') -Raw | ConvertFrom-Json
$s.name = $Item; $s.mission = $arms[0].mission; $s.measures = $measures; $s.cannotJudge = $cannot
foreach ($n in 'frameGen', 'neuralRendering') { $s.profileOverrides.PSObject.Properties.Remove($n) }
$s.profileOverrides | Add-Member -NotePropertyName lowerMonitor -NotePropertyValue $false -Force
$s.engineIniPre = [pscustomobject]$pre
$s.sideEffects = @('DCS kept in front from FLY on (keepDcsFront), no other input; simulated head and gaze; HoldPose', 'pilot profile copy (freeVram off, lowerMonitor off)', 'the pilot profile re-applied after') + $side
$s | Add-Member -NotePropertyName fgMode -NotePropertyValue 'normal' -Force
$s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
$s | Add-Member -NotePropertyName arms -NotePropertyValue @($arms) -Force
$s | Add-Member -NotePropertyName flyOrder -NotePropertyValue @($arms | ForEach-Object name) -Force
$s.seconds = ($arms | Measure-Object -Property seconds -Maximum).Maximum
$s | Add-Member -NotePropertyName keepDcsFront -NotePropertyValue $true -Force
$minutes = [Math]::Round((($arms | ForEach-Object { $_.estSeconds + 270 }) | Measure-Object -Sum).Sum / 60.0 + ($arms.Count - 1), 1)
Write-Host "== pre-flight reopen $Item ($($arms.Count) start(s), ~$minutes min; trial $Trial)"

# ---- machine state and the lane -------------------------------------------------------------------------------------
$quiet = $false
foreach ($p in 'DCS', 'DcsControl') { if (Get-Process $p -ErrorAction SilentlyContinue) { $quiet = $true; Row "$p closed" $soft "$p is running" } else { Row "$p closed" 'OK' } }
$busy = Join-Path $Lane 'pilot-busy.flag'; $lock = Join-Path $Lane 'quiet.lock'
if (Test-Path -LiteralPath $busy) { $quiet = $true; Row 'pilot-busy.flag absent' $soft 'the pilot uses the PC: no flight' } else { Row 'pilot-busy.flag absent' 'OK' }
if (Test-Path -LiteralPath $lock) { $quiet = $true; Row 'quiet.lock absent' $soft "held: $((Get-Content -LiteralPath $lock -TotalCount 1))" } else { Row 'quiet.lock absent' 'OK' }
$free = [Math]::Round((Get-PSDrive E).Free / 1GB)
Row 'free disk on E:' $(if ($free -ge 10) { 'OK' } else { 'FAIL' }) "$free GB (10 GB wanted)"

# ---- the trial package ----------------------------------------------------------------------------------------------
$Trial = (Resolve-Path -LiteralPath $Trial).Path
$cli = Join-Path $Trial 'files\DcsVr.Cli.exe'; $comp = Join-Path $Trial 'files\components'
Row 'trial CLI' $(if (Test-Path -LiteralPath $cli) { 'OK' } else { 'FAIL' }) $cli
$man = Join-Path $Trial 'release-manifest.json'
if (Test-Path -LiteralPath $man) { $m = Get-Content -LiteralPath $man -Raw | ConvertFrom-Json; $mc = [string]$m.commit; Row 'release manifest' $(if ($mc.StartsWith($WantCommit)) { 'OK' } else { 'FAIL' }) "version $($m.version), commit $mc (want $WantCommit)" } else { Row 'release manifest' 'FAIL' "missing: $man" }
$payloadSrc = Join-Path $comp 'dcsqvcull\DcsQvCullPayload.dll'
$payOk = Test-Path -LiteralPath $payloadSrc -PathType Leaf
Row 'trial payload' $(if ($payOk) { 'OK' } else { 'FAIL' }) $(if ($payOk) { "$payloadSrc (sha $((Sha $payloadSrc).Substring(0, 12)))" } else { "missing: $payloadSrc" })
if ($payOk) { $bytes = [IO.File]::ReadAllBytes($payloadSrc); foreach ($r in $reqStrings) { Row "payload string '$r'" $(if (Has-String $bytes $r) { 'OK' } else { 'WARN' }) 'format strings may be split; the early check decides' } }
$tools = [ordered]@{ 'rig go-fgdiag.ps1' = Join-Path $FgDiag 'go-fgdiag.ps1'; 'rig runner' = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
  'live\readout_reopen.py' = Join-Path $Live 'readout_reopen.py'; 'live\readout_refly.py' = Join-Path $Live 'readout_refly.py'
  'live\early.py' = Join-Path $Live 'early.py'; 'live\exitrule.py' = Join-Path $Live 'exitrule.py'; "mission $(Split-Path $Ramp -Leaf)" = $Ramp }
if ($Item -eq 'sfilt') { $tools["heavy mission $(Split-Path $HeavyMission -Leaf)"] = $HeavyMission; $tools['trial DcsVr.Core.dll (suite step)'] = Join-Path $Trial 'files\DcsVr.Core.dll' }
foreach ($k in $tools.Keys) { Row $k $(if (Test-Path -LiteralPath $tools[$k]) { 'OK' } else { 'FAIL' }) $tools[$k] }
$need = @("'watchdog'", "'mark'", "'orbit'", "'engineini'", 'function Keep-DcsFront') + $(if ($Item -eq 'sfilt') { @("'suite'", "'waitsuite'") })
foreach ($n in $need) { Row "rig runner has $n" $(if (Select-String -LiteralPath $tools['rig runner'] -SimpleMatch $n -Quiet) { 'OK' } else { 'FAIL' }) '' }
if ($quiet) { Row 'reader imports / unit tests' 'INFO' 'skipped: lane busy (quiet.lock, pilot flag or DCS): no python now' }
else {
  $py = & py -3 -I -c "import sys; sys.path.insert(0, r'$Live'); import readout_reopen, early, exitrule, capcheck; print('ok')" 2>&1 | Out-String
  Row 'reader imports' $(if ($py.Trim() -eq 'ok') { 'OK' } else { 'FAIL' }) $py.Trim()
  Push-Location $Live; try { $ut = & py -3 -I (Join-Path $Live 'test_readout_reopen.py') 2>&1 | Out-String; $okU = $LASTEXITCODE -eq 0 } finally { Pop-Location }
  Row 'test_readout_reopen' $(if ($okU) { 'OK' } else { 'FAIL' }) (($ut -split "`n" | Select-Object -Last 3) -join ' ').Trim()
}

# ---- fill --------------------------------------------------------------------------------------------------------------
$eng = Join-Path $Live 'engine-reopen'
$payDst = Join-Path $eng 'payload\DcsQvCullPayload.dll'; $engIni = Join-Path $eng 'DcsQvCull.ini'
if ($PreflightOnly) { Row 'payload copy' 'INFO' "-PreflightOnly: not copied" }
elseif ($payOk) { New-Item -ItemType Directory -Force (Join-Path $eng 'payload') | Out-Null; Copy-Item -LiteralPath $payloadSrc -Destination $payDst -Force; Row 'payload copy' 'OK' $payDst }
$j = { param($v) ($v | ConvertTo-Json).Trim('"') }
$map = [ordered]@{ '@@PAYLOAD@@' = (& $j $payDst); '@@ENGINE_INI@@' = (& $j $engIni); '@@REPO@@' = (& $j $Repo); '@@LIVE@@' = (& $j $Live); '@@HEAVY_MISSION@@' = (& $j $HeavyMission) }
$txt = $s | ConvertTo-Json -Depth 20
foreach ($k in $map.Keys) { $txt = $txt.Replace($k, $map[$k]) }
$fp = Join-Path $Out "$Item.json"
[IO.File]::WriteAllText($fp, $txt, $Utf8)
$left = @(Select-String -LiteralPath $fp -Pattern '@@[A-Z_]+@@' -AllMatches | ForEach-Object { $_.Matches.Value } | Sort-Object -Unique)
Row 'placeholders filled' $(if ($left.Count) { 'FAIL' } else { 'OK' }) $(if ($left.Count) { "left: $($left -join ', ')" } else { $fp })
$f = Get-Content -LiteralPath $fp -Raw | ConvertFrom-Json
$okFlags = $f.keepDcsFront -eq $true -and @($f.arms | Where-Object { $_.profileOverrides.freeVram -ne $false -or $_.profileOverrides.lowerMonitor -ne $false }).Count -eq 0
Row 'test flags' $(if ($okFlags) { 'OK' } else { 'FAIL' }) 'freeVram=false, lowerMonitor=false (every arm), keepDcsFront=true'
foreach ($a in $f.arms) {
  $wd = @($a.schedule | Where-Object { $_.do -eq 'watchdog' })
  Row "watchdog ($($a.name))" $(if ($wd.Count -eq 1 -and (Test-Path -LiteralPath ([string]$wd[0].reader))) { 'OK' } else { 'FAIL' }) "$($wd.Count) step(s)"
}
$pl = Join-Path $Out 'playlist.json'
[IO.File]::WriteAllText($pl, ([ordered]@{ items = @([ordered]@{ scenario = $fp; arms = (@($arms | ForEach-Object name) -join ','); label = $Item; minutes = $minutes }); pauseSec = 60; readyMinSec = 15; keepGoing = $true; expectedMinutes = [Math]::Ceiling($minutes) } | ConvertTo-Json -Depth 6), $Utf8)
Row 'estimate' 'INFO' "$($arms.Count) DCS start(s), about $minutes min ($(($arms | ForEach-Object { "$($_.name) $($_.estSeconds) s" }) -join ', '), + 270 s per start)"
$md = @("# Pre-flight reopen $Item $stamp", '', "trial: $Trial", "repo: $Repo", '', '| check | state | detail |', '|---|---|---|') + $report + @('', "FAIL $fails, WARN $warns")
[IO.File]::WriteAllLines((Join-Path $Out 'preflight.md'), $md)
Write-Host "pre-flight: FAIL $fails, WARN $warns -> $(Join-Path $Out 'preflight.md')"
if ($PreflightOnly) { exit $(if ($fails) { 2 } else { 0 }) }
if ($quiet -and -not $DryRun) { Write-Host 'not flying: lane busy (quiet.lock / pilot flag / DCS running); -Force does not override this'; exit 2 }
if ($fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL; -Force to fly anyway)'; exit 2 }

# ---- the flight ---------------------------------------------------------------------------------------------------------
try { (Get-Process -Id $PID).PriorityClass = 'Normal' } catch { }    # DCS inherits the rig's priority
$rigStart = (Get-Date).AddSeconds(-2)
$ga = @('-NoProfile', '-File', (Join-Path $FgDiag 'go-fgdiag.ps1'), '-Cli', $cli, '-Playlist', $pl)
if ($DryRun) { $ga += '-DryRun' }
& pwsh @ga
$rc = $LASTEXITCODE
$round = Find-Round $rigStart $pl $Out
if (-not $round) { Write-Host "the rig made no round folder for $pl (exit $rc)"; exit $(if ($rc) { $rc } elseif ($DryRun) { 0 } else { 3 }) }
Copy-Item -LiteralPath (Join-Path $Out 'preflight.md') -Destination $round.FullName -Force
if ($DryRun) { Write-Host 'dry run: no read-out'; exit $rc }
try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch { }
$ra = @('-3', '-I', (Join-Path $Live 'readout_reopen.py'), '--run', $round.FullName, '--item', $Item, '--repo', $Repo)
if ($Item -eq 'sfilt') { $ra += @('--heavy-mission', (Split-Path $HeavyMission -Leaf)) }
if ($Ref) { $ra += @('--ref', $Ref) }
& py @ra
$rr = $LASTEXITCODE
$vj = Join-Path $round.FullName "readout-reopen-$Item.json"
$verdict = $(if (Test-Path -LiteralPath $vj) { [string](Get-Content -LiteralPath $vj -Raw | ConvertFrom-Json).verdict } else { 'NO READ-OUT' })
New-Item -ItemType Directory -Force (Join-Path $Live 'reopen') | Out-Null
[IO.File]::WriteAllText((Join-Path $Live "reopen\last-$Item.json"), ([ordered]@{ item = $Item; round = $round.FullName; verdict = $verdict; at = (Get-Date).ToString('s') } | ConvertTo-Json), $Utf8)
Write-Host "VERDICT $Item`: $verdict"
exit $(if ($rc) { $rc } else { $rr })
