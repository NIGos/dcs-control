#Requires -Version 7
<#
README: gen-lrprow.ps1 (lrp stream S7, 2026-12-10): ONE short DCS start that captures which constant-buffer rows differ
between the LEFT and the RIGHT periphery, for the pixel-shader clone's row lists (native/dcsqvcull/src/lrp_ps.h:
kPvRowsLrPs for cPerView b7, pep::kTcViewRowsLr for the TerrainContext b11, and b10, which has no list yet: every PS that
declares b10 is refused until this capture names its rows).

Measure only. The module's existing research capture [Suite] PerEyeC5=N (native/dcsqvcull/src/per_eye_live.h) snapshots
at the end of every top-level G-buffer pass the pixel stage's b7 / b10 (first 4096 B) and the TerrainContext; S7 added the
LEFT-against-RIGHT periphery comparison of the same snapshots ("pep C5 lr rows: b7 / b10 / b11 ..." lines). The capture runs
on the suite thread when the rig's 'suite' step starts the test suite ([Suite] Quick=1: no long phases).

Needs the RESEARCH payload (DCSQV_DEV_RESEARCH) of branch lrp/s7-ps or later: scripts\build-dcsqvcull.ps1 -Research in that
worktree -> artifacts\native\dcsqvcull-dev\DcsQvCullPayload.dll. Never the trial package's payload (it has no capture).

  pwsh -NoProfile -File gen-lrprow.ps1                       write lrprow\lrprow.json + planLRPROW.json (no DCS, nothing started)
  pwsh -NoProfile -File gen-lrprow.ps1 -Trial <package> -Payload <research DcsQvCullPayload.dll> [-DryRun] [-PreflightOnly] [-Force]
                                                             + fill, pre-flight, fly (rig go-fgdiag.ps1, one start), read out

Schedule (one start, F-4E Germany ramp, FG off, DCS in front, HoldPose): F2 15 s, F1 10 s, settle 20 s, suite in F1 (C5 30 s:
cockpit + outside world), wait 75 s, F2, wait 10 s, suite in F2 (external view: the aircraft model's b7), wait 75 s, end.
~3.5 min after FLY, ~8 min with the start. The picture is stock all the time (measure only).
Read-out: readout_lrprow.py --run <round> -> <round>\readout-lrprow.md + lrprow.json (row lists, list check, C++ lines).
#>
param([string]$Trial, [string]$Payload, [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\lrp-s7-ps',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$A = Split-Path (Split-Path $Live -Parent) -Parent        # ...\artifacts
$Main = Split-Path $A -Parent
$tplPath = Join-Path $Live 'template.json'
$Ramp = Join-Path $A 'gpu-review\live\missions\census_f4_germany_f2.miz'
foreach ($f in $tplPath, $Ramp) { if (-not (Test-Path -LiteralPath $f)) { throw "missing: $f" } }
$Utf8 = New-Object Text.UTF8Encoding($false)
$StartSec = 270; $C5Sec = 30; $SuiteWait = 75

function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in $More.Keys) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function View([string]$V, [string]$L) { Step 'orbit' @{ cmd = [ordered]@{ view = $V; mode = 'off' }; label = $L } }

$st = @((View 'air' 'F2'), (Step 'wait' @{ seconds = 15 }), (View 'cockpit' 'F1'), (Step 'wait' @{ seconds = 10 }))
$st += Step 'mark' @{ label = 'settle' }; $st += Step 'wait' @{ seconds = 20 }
$st += Step 'mark' @{ label = 'lrprow suite F1' }; $st += Step 'suite' @{ label = 'lrprow F1' }; $st += Step 'wait' @{ seconds = $SuiteWait }
$st += View 'air' 'F2'; $st += Step 'wait' @{ seconds = 10 }
$st += Step 'mark' @{ label = 'lrprow suite F2' }; $st += Step 'suite' @{ label = 'lrprow F2' }; $st += Step 'wait' @{ seconds = $SuiteWait }
$st += Step 'mark' @{ label = 'end' }
$i = 0; $w = 0
foreach ($s in $st) { $i++; $s | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force; if ($s.do -eq 'wait') { $w += [int]$s.seconds } }
$arm = [pscustomobject][ordered]@{ name = 'lrprow'; options = @($false); mission = $Ramp; seconds = [int](15 + $w + 5); schedule = @($st) }
$arm | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int](5 + 15 + $w + 20)) -Force

$s = Get-Content -LiteralPath $tplPath -Raw | ConvertFrom-Json
$s.name = 'lrprow'; $s.mission = $Ramp
$s.measures = ("lrp S7: the constant-buffer rows that differ between the LEFT and the RIGHT periphery's main G-buffer pass (pixel stage b7 / b10, " +
  "first 4096 B; TerrainContext b11), [Suite] PerEyeC5=$C5Sec (research payload) in two suite runs (F1 cockpit, F2 external), F-4E Germany ramp, FG off. " +
  'Result: the row:component lists for lrp_ps.h (b7 = kPvRowsLrPs, b11 = pep::kTcViewRowsLr, b10 = new). Measure only, picture stock.')
$s.cannotJudge = 'Rows that differ only in other scenes (flight at speed: gPrevFrame* rows move with the aircraft, not with the eye; night; other aircraft): a row that never differed here is not proven shared. Any timing.'
foreach ($kv in ([ordered]@{ frameGen = 'Off'; freeVram = $false; lowerMonitor = $false; engineGBufferRecorder = $true }).GetEnumerator()) { $s.profileOverrides | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }
$s.engineIniPre = [pscustomobject][ordered]@{
  General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2' }
  Model = [ordered]@{ GBufferRecorder = '1' }
  Suite = [ordered]@{ HoldPose = '1'; Quick = '1'; BenchEngine = '0'; PassTimelineSec = '0'; PerEyeC2 = '0'; PerEyeC4 = '0'; PerEyeC5 = [string]$C5Sec; PerEyeC7 = '0'; PerEyePassCensus = '0'; Label = 'lrprow' }
  Views = [ordered]@{ LrPeriphery = '0'; ThreeViews = '0' } }
$s.sideEffects = @('1 DCS start (~3.5 min after FLY), DCS kept in front, no other input; simulated head and gaze; HoldPose',
  'pilot profile copy (freeVram off, lowerMonitor off), frame generation off, G-buffer recorder on', "2 test-suite runs with the measure-only C5 capture ($C5Sec s each)",
  'research payload (DCSQV_DEV_RESEARCH) deployed as the engine developer payload', 'the pilot profile re-applied after')
$s | Add-Member -NotePropertyName fgMode -NotePropertyValue 'normal' -Force
$s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
$s | Add-Member -NotePropertyName arms -NotePropertyValue @($arm) -Force
$s | Add-Member -NotePropertyName flyOrder -NotePropertyValue @('lrprow') -Force
$s.seconds = $arm.seconds
$s | Add-Member -NotePropertyName keepDcsFront -NotePropertyValue $true -Force
$d = Join-Path $Live 'lrprow'; New-Item -ItemType Directory -Force $d | Out-Null
$f = Join-Path $d 'lrprow.json'; [IO.File]::WriteAllText($f, ($s | ConvertTo-Json -Depth 20), $Utf8)
$min = [Math]::Round(($arm.estSeconds + $StartSec) / 60.0, 1)
$req = @([ordered]@{ branch = 'lrp/s7-ps'; what = 'the L/R row lines of the C5 capture (research payload, -Payload)'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'pep C5 lr rows'; payloadArg = $true })
$items = @([ordered]@{ name = 'lrprow'; file = 'lrprow\lrprow.json'; arms = @([pscustomobject]@{ name = 'lrprow'; seconds = [int]$arm.seconds; flightSeconds = [int]$arm.estSeconds; fgMode = 'normal' })
    starts = 1; minutes = $min; requires = $req; measures = $s.measures })
$plan = [ordered]@{ generated = (Get-Date).ToString('s'); generator = 'gen-lrprow.ps1'; placeholders = @('@@PAYLOAD@@', '@@ENGINE_INI@@', '@@REPO@@', '@@LIVE@@')
  blocks = [ordered]@{ lrprow = [ordered]@{ items = $items; starts = 1; minutes = [Math]::Round($min + 4) } } }
[IO.File]::WriteAllText((Join-Path $Live 'planLRPROW.json'), ($plan | ConvertTo-Json -Depth 8), $Utf8)
Write-Host ("lrprow: 1 start, ~{0} min ({1} s after FLY) -> {2}" -f $min, ($w + 15), $f)
if (-not $Trial) { exit 0 }

# ==== fill, pre-flight, fly, read out (as run-lrp.ps1, one start) ==========================================================
if (-not $Payload) { throw '-Payload <research DcsQvCullPayload.dll> is needed with -Trial' }
$FgDiag = Join-Path $Main 'artifacts\motion-study\fg-diag'
$Lane = Join-Path $Main 'artifacts\.lane'
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$Out = $null
for ($k = 1; $k -le 50 -and -not $Out; $k++) {
  $cand = Join-Path $Live "filled-lrprow-$stamp$(if ($k -gt 1) { "-$k" })$(if ($DryRun) { '-dry' })"
  try { New-Item -ItemType Directory -Path $cand -ErrorAction Stop | Out-Null; $Out = $cand } catch { if (-not (Test-Path -LiteralPath $cand)) { throw } }
}
$report = [Collections.Generic.List[string]]::new(); $fails = 0
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
function Row([string]$What, [string]$State, [string]$Detail = '') {
  if ($State -eq 'FAIL') { $script:fails++ }
  $script:report.Add("| $What | $State | $($Detail -replace '\|', '/') |")
  Write-Host ("{0,-5} {1}{2}" -f $State, $What, $(if ($Detail) { ": $Detail" })) -ForegroundColor (@{ OK = 'Green'; WARN = 'Yellow'; FAIL = 'Red'; INFO = 'Gray' }[$State])
}
function Has-String([byte[]]$Bytes, [string]$t) {
  $hay = [Text.Encoding]::Latin1.GetString($Bytes)
  foreach ($e in @([Text.Encoding]::ASCII, [Text.Encoding]::Unicode)) { if ($hay.Contains([Text.Encoding]::Latin1.GetString($e.GetBytes($t)), [StringComparison]::Ordinal)) { return $true } }
  $false
}
$Trial = (Resolve-Path -LiteralPath $Trial).Path
$cli = Join-Path $Trial 'files\DcsVr.Cli.exe'
foreach ($p in 'DCS', 'DcsControl') { if (Get-Process $p -ErrorAction SilentlyContinue) { Row "$p closed" $soft "$p is running" } else { Row "$p closed" 'OK' } }
foreach ($fl in 'pilot-busy.flag', 'quiet.lock') { $p = Join-Path $Lane $fl; if (Test-Path -LiteralPath $p) { Row "$fl absent" $soft "present: $((Get-Content -LiteralPath $p -TotalCount 1))" } else { Row "$fl absent" 'OK' } }
Row 'trial CLI' $(if (Test-Path -LiteralPath $cli) { 'OK' } else { 'FAIL' }) $cli
$payOk = Test-Path -LiteralPath $Payload -PathType Leaf
if ($payOk) {
  $Payload = (Resolve-Path -LiteralPath $Payload).Path
  $hit = Has-String ([IO.File]::ReadAllBytes($Payload)) 'pep C5 lr rows'
  Row "payload string 'pep C5 lr rows'" $(if ($hit) { 'OK' } else { 'FAIL' }) $(if ($hit) { $Payload } else { "not the research build of lrp/s7-ps: $Payload" })
} else { Row 'research payload' 'FAIL' "missing: $Payload" }
foreach ($t in (Join-Path $FgDiag 'go-fgdiag.ps1'), (Join-Path $Live 'readout_lrprow.py')) { Row (Split-Path $t -Leaf) $(if (Test-Path -LiteralPath $t) { 'OK' } else { 'FAIL' }) $t }
$eng = Join-Path $Live 'engine-lrprow'; New-Item -ItemType Directory -Force (Join-Path $eng 'payload') | Out-Null
$payDst = Join-Path $eng 'payload\DcsQvCullPayload.dll'; $engIni = Join-Path $eng 'DcsQvCull.ini'
if ($payOk) { Copy-Item -LiteralPath $Payload -Destination $payDst -Force }
$j = { param($x) ($x | ConvertTo-Json).Trim('"') }
$map = [ordered]@{ '@@PAYLOAD@@' = (& $j $payDst); '@@ENGINE_INI@@' = (& $j $engIni); '@@REPO@@' = (& $j $Repo); '@@LIVE@@' = (& $j $Live) }
$txt = [IO.File]::ReadAllText($f); foreach ($k in $map.Keys) { $txt = $txt.Replace($k, $map[$k]) }
$fp = Join-Path $Out 'lrprow.json'; [IO.File]::WriteAllText($fp, $txt, $Utf8)
$left = @(Select-String -LiteralPath $fp -Pattern '@@[A-Z_]+@@' -AllMatches | ForEach-Object { $_.Matches.Value } | Sort-Object -Unique)
Row 'placeholders filled' $(if ($left.Count) { 'FAIL' } else { 'OK' }) $(if ($left.Count) { "left: $($left -join ', ')" } else { $fp })
$sf = Get-Content -LiteralPath $fp -Raw | ConvertFrom-Json
$nSuite = @($sf.arms[0].schedule | Where-Object { $_.do -eq 'suite' }).Count
Row 'scenario' $(if ($nSuite -eq 2 -and [string]$sf.engineIniPre.Suite.PerEyeC5 -eq [string]$C5Sec -and $sf.keepDcsFront -eq $true -and $sf.profileOverrides.freeVram -eq $false) { 'OK' } else { 'FAIL' }) "suite steps $nSuite (2), PerEyeC5 $($sf.engineIniPre.Suite.PerEyeC5), keepDcsFront, freeVram off"
$pl = Join-Path $Out 'playlist.json'
[IO.File]::WriteAllText($pl, ([ordered]@{ items = @([ordered]@{ scenario = $fp; arms = 'lrprow'; label = 'lrprow'; minutes = $min }); pauseSec = 60; readyMinSec = 15; keepGoing = $true; expectedMinutes = [Math]::Round($min + 4) } | ConvertTo-Json -Depth 6), $Utf8)
[IO.File]::WriteAllLines((Join-Path $Out 'preflight.md'), @("# Pre-flight lrprow $stamp", '', "payload: $Payload -> $payDst", '', '| check | state | detail |', '|---|---|---|') + $report + @('', "FAIL $fails"))
Write-Host "pre-flight: FAIL $fails -> $(Join-Path $Out 'preflight.md')"
if ($PreflightOnly) { exit $(if ($fails) { 2 } else { 0 }) }
if ($fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL; -Force to fly anyway)'; exit 2 }
try { (Get-Process -Id $PID).PriorityClass = 'Normal' } catch { }
$rigStart = (Get-Date).AddSeconds(-2)
$ga = @('-NoProfile', '-File', (Join-Path $FgDiag 'go-fgdiag.ps1'), '-Cli', $cli, '-Playlist', $pl); if ($DryRun) { $ga += '-DryRun' }
Write-Host "pwsh $($ga -join ' ')"
& pwsh @ga
$rc = $LASTEXITCODE
$round = @(Get-ChildItem -LiteralPath (Join-Path $FgDiag 'runs') -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{8}-\d{4}' } | Where-Object {
    $log = Join-Path $_.FullName 'steps-agent.log'; (Test-Path -LiteralPath $log) -and (Get-Item -LiteralPath $log).LastWriteTime -ge $rigStart -and (Select-String -LiteralPath $log -SimpleMatch -Quiet -Pattern @("(playlist $pl)", "$Out\")) } |
  Sort-Object { (Get-Item -LiteralPath (Join-Path $_.FullName 'steps-agent.log')).LastWriteTime } -Descending | Select-Object -First 1)[0]
if (-not $round) { Write-Host "the rig made no round folder for $pl (exit $rc)"; exit $(if ($rc) { $rc } elseif ($DryRun) { 0 } else { 3 }) }
Copy-Item -LiteralPath (Join-Path $Out 'preflight.md') -Destination $round.FullName -Force
if ($DryRun) { Write-Host "dry run: $($round.FullName), no read-out"; exit $rc }
try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch { }
& py -3 -I (Join-Path $Live 'readout_lrprow.py') --run $round.FullName
$rr = $LASTEXITCODE
exit $(if ($rc) { $rc } else { $rr })
