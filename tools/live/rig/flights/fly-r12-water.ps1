#Requires -Version 7
# fly-r12-water.ps1 (2026-12-11, a copy of fly-r11-water.ps1, not changed): the same item flown on trial-r12 (r12/integ bc02bccf,
# which contains robust/water-merge dbd82a79): the payload is the TRIAL's own (files\components\dcsqvcull), not a branch build;
# the pre-registered rule (readout_water_heavy.py docstring) is unchanged. Original header:
# fly-r11-water.ps1 (2026-12-10): the F9 water sample merge ([Water] MergeWaterSample, robust/water-merge: Visualizer code found
# by content through the resolver, no PE-stamp lock) on DCS 2.9.33, RUNNER_PLAN §8 adapted: pre-registered rule
# (readout_water_heavy.py docstring, written before any flight), FG off, DLSS 5 off, the CPU-bound heavy scene of cum_heavy
# (heavy_germany_f4.miz, block5\cum_heavy.json's start keys: CPU share 1.00 in 20261210-1426), the A/A in the shipped state
# (MergeWaterSample 0 with the cum_heavy set ON).
# ONE DCS start: lead (F2 15 s, F1 10 s), settle 20 s, "exact" 30 s MergeWaterSample 3 (observe), key 0, A/A 2 x 45 s,
# 24 x 45 s ABBA (on = 1; 12 pairs), the image triple a1 (0) / b (1) / a2 (0) with the pose held, "end". About 31 min of
# flight plus the start (~4.5 min) and the pre-flight.
# Standalone like fly-r10-reopen.ps1: the scenario is written here (template.json); the CLI comes from the trial package, the
# payload is the robust/water-merge worktree's build (artifacts\native\dcsqvcull\DcsQvCullPayload.dll), copied to
# live\engine-water\payload\ (not in -PreflightOnly); the developer ini is live\engine-water\DcsQvCull.ini; the rig's round is
# fg-diag\runs\<stamp>.
#   pwsh -NoProfile -File fly-r11-water.ps1 [-Trial <package>] [-Repo <robust/water-merge checkout>] [-PreflightOnly] [-DryRun] [-Force]
# LANE: refuses (pre-flight FAIL) while artifacts\.lane\quiet.lock or pilot-busy.flag exists or DCS / DCS Control runs; the
# python checks are skipped while any of them holds. Never touches the lock.
# Exit 0 ok (read-out written), 2 pre-flight FAIL, 3 the rig made no round, other = the rig's code.
param([string]$Trial = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r12',
  [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ',
  [string]$HeavyMission = 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\live\missions\heavy_germany_f4.miz',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$ErrorActionPreference = 'Stop'
$Item = 'wmheavy'; $ArmName = 'wmh'
$Live = $PSScriptRoot
$Main = 'E:\Storage\Code Projects\DCSControl'
$FgDiag = Join-Path $Main 'artifacts\motion-study\fg-diag'
$Lane = Join-Path $Main 'artifacts\.lane'
$Branch = 'r12/integ'; $WantCommit = 'bc02bccf'
$Utf8 = New-Object Text.UTF8Encoding($false)
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$Out = $null
for ($k = 1; $k -le 50 -and -not $Out; $k++) {
  $cand = Join-Path $Live "filled-water-$stamp$(if ($k -gt 1) { "-$k" })$(if ($PreflightOnly) { '-pre' } elseif ($DryRun) { '-dry' })"
  try { New-Item -ItemType Directory -Path $cand -ErrorAction Stop | Out-Null; $Out = $cand } catch { if (-not (Test-Path -LiteralPath $cand)) { throw } }
}
if (-not $Out) { throw "no free folder filled-water-$stamp[-2..-50]" }
function Find-Round([datetime]$Since, [string]$PlaylistPath, [string]$Filled) {   # as fly-r10-reopen.ps1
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

# ---- the schedule (gen-water.ps1's shape; 24 blocks as cum_heavy) ------------------------------------------------------------
$BlockSec = 45; $AaSec = 45; $Settle = 20; $ExactSec = 30; $Blocks = 24
$Pat = @('off', 'on', 'on', 'off', 'on', 'off', 'off', 'on')
$Reader = '@@LIVE@@\readout_water_heavy.py'
function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in $More.Keys) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function Lead { @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
    (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 })) }
function KeyStep([string]$V) { Step 'engineini' @{ section = 'Water'; set = [ordered]@{ MergeWaterSample = $V } } }
$st = @(Lead) + @(Step 'mark' @{ label = 'settle' }) + @(Step 'wait' @{ seconds = $Settle })
$st += KeyStep '3'; $st += Step 'mark' @{ label = 'exact' }; $st += Step 'wait' @{ seconds = $ExactSec }
$st += KeyStep '0'
foreach ($k in 1, 2) { $st += Step 'mark' @{ label = "aa $k" }; $st += Step 'wait' @{ seconds = $AaSec } }
$cur = '0'
for ($i = 1; $i -le $Blocks; $i++) {
  $w = $Pat[($i - 1) % $Pat.Count]; $v = $(if ($w -eq 'on') { '1' } else { '0' })
  if ($v -ne $cur) { $st += KeyStep $v; $cur = $v }
  $st += Step 'mark' @{ label = "block $i $w" }
  if ($i -eq 3) { $st += Step 'watchdog' @{ reader = $Reader; item = $Item } }
  $st += Step 'wait' @{ seconds = $BlockSec }
}
foreach ($p in @(@('a1', '0'), @('b', '1'), @('a2', '0'))) {
  if ($p[1] -ne $cur) { $st += KeyStep $p[1]; $cur = $p[1] }
  $st += Step 'mark' @{ label = "img $($p[0])" }; $st += Step 'wait' @{ seconds = 8 }
  $st += Step 'shot' @{ name = "water_img_$($p[0])" }; $st += Step 'capture' @{ frames = 2; budget_mb = 400; tag = "water_img_$($p[0])" }; $st += Step 'wait' @{ seconds = 4 }
}
if ($cur -ne '0') { $st += KeyStep '0' }
$st += Step 'mark' @{ label = 'end' }
$i = 0; $wsum = 0
foreach ($s1 in $st) { $i++; $s1 | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force; if ($s1.do -eq 'wait') { $wsum += [int]$s1.seconds } }
$prof = [pscustomobject]@{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false; freeVram = $false; lowerMonitor = $false }
$arm = [pscustomobject][ordered]@{ name = $ArmName; options = @($false); mission = '@@HEAVY_MISSION@@'; seconds = [int](15 + $wsum + 40 + 5); schedule = @($st)
  fgMode = 'normal'; profileOverrides = $prof; estSeconds = [int](5 + 15 + $wsum + 40 + 20) }

# ---- the developer ini at the start: cum_heavy's keys + the water instrument ----------------------------------------------
$pre = [ordered]@{
  General   = [ordered]@{ Beeps = '0' }
  Log       = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; LogicWait = '1' }
  Suite     = [ordered]@{ HoldPose = '1' }
  D3D       = [ordered]@{ SmallExactLogSec = '2'; BillboardPack = '272'; BillboardPinAtCreation = '1'; BillboardPrefilterCache = '1'
    BillboardVbSpread = '256'; BillboardVbSpreadLogSec = '5'; BillboardVbSpreadTiming = '0'; SubmitThread = '0'; TreesByLimit = '0'
    TreesByLimitDwellSec = '60'; TreesByLimitGpuMs = '2.0'; TreesByLimitMarginMs = '1.0'; TreesByLimitPinnedGpuMs = '1.0'
    TreesByLimitPinnedMarginMs = '0.5'; TreesByLimitPinnedRtMs = '0.5'; TreesByLimitRenderPct = '85'; TreesByLimitRtMs = '1.0'; TreesByLimitSec = '10' }
  RtMeasure = [ordered]@{ EmptySkip2 = '0'; LogSec = '5' }
  Water     = [ordered]@{ MergeWaterSample = '0'; FrustumLogEvery = '90'; MergeLogSec = '2' }
}
# the guard: the start keys are cum_heavy's (block5\cum_heavy.json), the scene the CPU-bound gate was read in
$ch = Join-Path $Live 'block5\cum_heavy.json'
if (Test-Path -LiteralPath $ch) {
  $cj = Get-Content -LiteralPath $ch -Raw | ConvertFrom-Json
  $diff = @()
  foreach ($sec in 'D3D', 'RtMeasure') { foreach ($p in $cj.engineIniPre.$sec.PSObject.Properties) { if ([string]$pre[$sec][$p.Name] -ne [string]$p.Value) { $diff += "$sec.$($p.Name) $($p.Value) vs $($pre[$sec][$p.Name])" } } }
  Row 'start keys = cum_heavy.json' $(if ($diff.Count) { 'FAIL' } else { 'OK' }) $(if ($diff.Count) { $diff -join ', ' } else { 'D3D / RtMeasure identical' })
} else { Row 'start keys = cum_heavy.json' 'FAIL' "missing: $ch" }

$s = Get-Content -LiteralPath (Join-Path $Live 'template.json') -Raw | ConvertFrom-Json
$s.name = $Item; $s.mission = '@@HEAVY_MISSION@@'
$s.measures = ('wmheavy: F9 water sample merge ([Water] MergeWaterSample live) on DCS 2.9.33, robust/water-merge payload (Visualizer found by content). One start on ' +
  'heavy_germany_f4, FG OFF, DLSS 5 OFF, cum_heavy''s start keys (CPU-bound). Exactness first (30 s observe + the frustum instrument), A/A 2 x 45 s in the shipped state ' +
  '(MergeWaterSample 0), 24 x 45 s ABBA = 12 pairs (on = 1), the image triple. GO: exact, protection untouched (only Visualizer+0xcb6e0, found by content), merged in every B ' +
  'block and no A block, CPU share of the A/A >= 0.60, image identical, frame interval B - A one-sided 95 % upper bound < 0, clean exit. Criteria: readout_water_heavy.py docstring.')
$s.cannotJudge = 'Sea maps; the pilot FG regime (margin only, not flown); other water quality settings; scenes that are not CPU-bound.'
foreach ($n in 'frameGen', 'neuralRendering') { $s.profileOverrides.PSObject.Properties.Remove($n) }
$s.profileOverrides | Add-Member -NotePropertyName lowerMonitor -NotePropertyValue $false -Force
$s.profileOverrides | Add-Member -NotePropertyName freeVram -NotePropertyValue $false -Force
$s.engineIniPre = [pscustomobject]$pre
$s.sideEffects = @('DCS kept in front from FLY on (keepDcsFront), no other input; simulated head and gaze; HoldPose', 'pilot profile copy (freeVram off, lowerMonitor off)',
  'the pilot profile re-applied after', '1 DCS start (heavy_germany_f4), DLSS 5 off, frame generation off', '[Water] MergeWaterSample rewritten live in the developer ini (3 exact, 0 / 1 blocks, 0 at the end)',
  "payload of trial-r12 ($Branch $WantCommit) deployed as the engine developer payload (keys default 0)", '3 shots + 3 OpenXR captures (img a1 / b / a2)')
$s | Add-Member -NotePropertyName fgMode -NotePropertyValue 'normal' -Force
$s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
$s | Add-Member -NotePropertyName arms -NotePropertyValue @($arm) -Force
$s | Add-Member -NotePropertyName flyOrder -NotePropertyValue @($ArmName) -Force
$s.seconds = $arm.seconds
$s | Add-Member -NotePropertyName keepDcsFront -NotePropertyValue $true -Force
$s | Add-Member -NotePropertyName abba -NotePropertyValue ([pscustomobject][ordered]@{ keys = @('water'); blocks = $Blocks; blockSec = $BlockSec; preambleSec = 2 * $AaSec; exactSec = $ExactSec
    key = [ordered]@{ section = 'Water'; key = 'MergeWaterSample'; off = '0'; on = '1'; exact = '3' } }) -Force
$minutes = [Math]::Round(($arm.estSeconds + 270) / 60.0, 1)
Write-Host "== pre-flight water heavy (1 start, ~$minutes min; trial $Trial, payload $Repo)"

# ---- machine state and the lane -------------------------------------------------------------------------------------
$quiet = $false
foreach ($p in 'DCS', 'DcsControl') { if (Get-Process $p -ErrorAction SilentlyContinue) { $quiet = $true; Row "$p closed" $soft "$p is running" } else { Row "$p closed" 'OK' } }
$busy = Join-Path $Lane 'pilot-busy.flag'; $lock = Join-Path $Lane 'quiet.lock'
if (Test-Path -LiteralPath $busy) { $quiet = $true; Row 'pilot-busy.flag absent' $soft 'the pilot uses the PC: no flight' } else { Row 'pilot-busy.flag absent' 'OK' }
if (Test-Path -LiteralPath $lock) { $quiet = $true; Row 'quiet.lock absent' $soft "held: $((Get-Content -LiteralPath $lock -TotalCount 1))" } else { Row 'quiet.lock absent' 'OK' }
$free = [Math]::Round((Get-PSDrive E).Free / 1GB)
Row 'free disk on E:' $(if ($free -ge 10) { 'OK' } else { 'FAIL' }) "$free GB (10 GB wanted)"

# ---- the CLI (trial) and the payload (robust/water-merge build) ------------------------------------------------------
$Trial = (Resolve-Path -LiteralPath $Trial).Path
$cli = Join-Path $Trial 'files\DcsVr.Cli.exe'
Row 'trial CLI' $(if (Test-Path -LiteralPath $cli) { 'OK' } else { 'FAIL' }) $cli
$head = $Branch
$man = Join-Path $Trial 'release-manifest.json'; $commit = ''
if (Test-Path -LiteralPath $man) { $commit = [string](Get-Content -LiteralPath $man -Raw | ConvertFrom-Json).commit }
Row 'trial commit' $(if ($commit.StartsWith($WantCommit)) { 'OK' } else { 'FAIL' }) "release manifest commit '$commit' (want $Branch $WantCommit)"
$null = & git -C $Repo merge-base --is-ancestor dbd82a79 $WantCommit 2>$null; $okA = $LASTEXITCODE -eq 0
Row 'water merge dbd82a79 in the trial commit' $(if ($okA) { 'OK' } else { 'FAIL' }) $Repo
$payloadSrc = Join-Path $Trial 'files\components\dcsqvcull\DcsQvCullPayload.dll'
$payOk = Test-Path -LiteralPath $payloadSrc -PathType Leaf
Row 'payload' $(if ($payOk) { 'OK' } else { 'FAIL' }) $(if ($payOk) { "$payloadSrc (sha $((Sha $payloadSrc).Substring(0, 12)); the trial's own, no rebuild)" } else { "missing: $payloadSrc" })
if ($payOk) {
  $bytes = [IO.File]::ReadAllBytes($payloadSrc)
  foreach ($r in @('MergeWaterSample', 'FrustumLogEvery', 'water merge: hook in at Visualizer', 'found by content', 'vis.terrainParser.sampleAdd', 'water frustum: f=')) {
    Row "payload string '$r'" $(if (Has-String $bytes $r) { 'OK' } else { 'WARN' }) 'format strings may be split; the early check decides'
  }
}
$tools = [ordered]@{ 'rig go-fgdiag.ps1' = Join-Path $FgDiag 'go-fgdiag.ps1'; 'rig runner' = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
  'live\readout_water_heavy.py' = Join-Path $Live 'readout_water_heavy.py'; 'live\readout_water.py' = Join-Path $Live 'readout_water.py'
  'live\readout_block5.py' = Join-Path $Live 'readout_block5.py'; 'live\early.py' = Join-Path $Live 'early.py'; 'live\exitrule.py' = Join-Path $Live 'exitrule.py'
  "heavy mission $(Split-Path $HeavyMission -Leaf)" = $HeavyMission }
foreach ($k in $tools.Keys) { Row $k $(if (Test-Path -LiteralPath $tools[$k]) { 'OK' } else { 'FAIL' }) $tools[$k] }
foreach ($n in @("'watchdog'", "'mark'", "'orbit'", "'engineini'", "'shot'", "'capture'", 'function Keep-DcsFront')) {
  Row "rig runner has $n" $(if (Select-String -LiteralPath $tools['rig runner'] -SimpleMatch $n -Quiet) { 'OK' } else { 'FAIL' }) ''
}
if ($quiet) { Row 'reader imports / unit tests' 'INFO' 'skipped: lane busy (quiet.lock, pilot flag or DCS): no python now' }
else {
  $py = & py -3 -I -c "import sys; sys.path.insert(0, r'$Live'); import readout_water_heavy, readout_block5, early, exitrule, capcheck; print('ok')" 2>&1 | Out-String
  Row 'reader imports' $(if ($py.Trim() -eq 'ok') { 'OK' } else { 'FAIL' }) $py.Trim()
  Push-Location $Live; try { $ut = & py -3 -I (Join-Path $Live 'test_readout_water_heavy.py') 2>&1 | Out-String; $okU = $LASTEXITCODE -eq 0 } finally { Pop-Location }
  Row 'test_readout_water_heavy' $(if ($okU) { 'OK' } else { 'FAIL' }) (($ut -split "`n" | Select-Object -Last 3) -join ' ').Trim()
}

# ---- fill --------------------------------------------------------------------------------------------------------------
$eng = Join-Path $Live 'engine-water'
$payDst = Join-Path $eng 'payload\DcsQvCullPayload.dll'; $engIni = Join-Path $eng 'DcsQvCull.ini'
if ($PreflightOnly) { Row 'payload copy' 'INFO' '-PreflightOnly: not copied' }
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
$po = $f.arms[0].profileOverrides
$okFlags = $f.keepDcsFront -eq $true -and $po.freeVram -eq $false -and $po.lowerMonitor -eq $false -and $po.frameGen -eq 'Off' -and $po.neuralRendering -eq $false
Row 'test flags' $(if ($okFlags) { 'OK' } else { 'FAIL' }) 'freeVram=false, lowerMonitor=false, keepDcsFront=true, frameGen Off, neuralRendering false'
$wd = @($f.arms[0].schedule | Where-Object { $_.do -eq 'watchdog' })
Row 'watchdog' $(if ($wd.Count -eq 1 -and (Test-Path -LiteralPath ([string]$wd[0].reader))) { 'OK' } else { 'FAIL' }) "$($wd.Count) step(s)"
$marks = @($f.arms[0].schedule | Where-Object { $_.do -eq 'mark' } | ForEach-Object label)
$nb = @($marks | Where-Object { $_ -match '^block \d+ (on|off)$' }).Count
Row 'schedule' $(if ($nb -eq $Blocks -and ($marks -contains 'exact') -and ($marks -contains 'aa 2') -and ($marks -contains 'img a2')) { 'OK' } else { 'FAIL' }) "$nb blocks, marks $($marks.Count)"
$pl = Join-Path $Out 'playlist.json'
[IO.File]::WriteAllText($pl, ([ordered]@{ items = @([ordered]@{ scenario = $fp; arms = $ArmName; label = $Item; minutes = $minutes }); pauseSec = 60; readyMinSec = 15; keepGoing = $true; expectedMinutes = [Math]::Ceiling($minutes) } | ConvertTo-Json -Depth 6), $Utf8)
Row 'estimate' 'INFO' "1 DCS start, about $minutes min ($($arm.estSeconds) s + 270 s)"
$md = @("# Pre-flight water heavy $stamp", '', "trial: $Trial", "repo: $Repo ($head $commit)", '', '| check | state | detail |', '|---|---|---|') + $report + @('', "FAIL $fails, WARN $warns")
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
& py -3 -I (Join-Path $Live 'readout_water_heavy.py') --run $round.FullName
$rr = $LASTEXITCODE
$vj = Join-Path $round.FullName 'readout-water-heavy.json'
$verdict = $(if (Test-Path -LiteralPath $vj) { [string](Get-Content -LiteralPath $vj -Raw | ConvertFrom-Json).verdict } else { 'NO READ-OUT' })
Write-Host "VERDICT $Item`: $verdict"
exit $(if ($rc) { $rc } else { $rr })
