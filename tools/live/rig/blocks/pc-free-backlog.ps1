#Requires -Version 7
# misc-fixes (2026-12-07): everything of PLAN.md that waits for a free PC, in order, each item under artifacts\.lane\
# quiet.lock with a concurrency check before it, and one SUMMARY.md with numbers and a verdict per item against PLAN's
# thresholds.
#   pwsh -NoProfile -File pc-free-backlog.ps1 [-DryRun | -SelfTest] [-Only id[,id]] [-Skip id[,id]] [-WaitMin 20] [-BenchDir <dir>]
#
# Refuses (exit 2, lists what it would run) while artifacts\.lane\pilot-busy.flag exists, with or without -DryRun.
# -SelfTest: every item's verdict parser on synthetic logs (nothing run, the pilot flag does not matter).
# -DryRun: lists the items, their commands, lock mode, thresholds and whether their binaries exist; runs nothing.
# Before every item: no DCS.exe, no pilot-busy.flag, no quiet.lock of someone else, no build/test/bench process running
# (cl, link, ninja, ctest, MSBuild, *_tests, *bench*, ...), and the CPU-load gate: total CPU over 5 s under 15 % with no
# python/pwsh process of another agent at >= 25 % of a core (both logged in the item log and SUMMARY.md). It waits up to
# -WaitMin minutes, else the item is NOT RUN with the reason.
# If the pilot-busy flag appears, the run stops (the remaining items are NOT RUN).
# Lock: items marked `own` run under a lock this script takes ("pc-free-backlog, <item>, started HH:mm, expected N min")
# with DCSC_LOCK_OWNER=pc-free-backlog, so the build scripts and msvc.cmd's ctest gate run under it; items marked `self`
# take the lock themselves (their runners refuse a lock that is held), so the script only checks the machine is free
# and leaves the lock to them. The lock is released after every item, also on failure.
# Output: live\backlog-<yyyyMMdd-HHmm>\<id>.log (+ item folders) and SUMMARY.md. Exit 0 = every item ran (whatever its
# verdict), 1 = some item NOT RUN / ERROR, 2 = refused.
# Verdicts: PASS / FAIL (a gate), GO / NO-GO (a lever decision), REPORT (numbers for the coordinator, no threshold in
# PLAN), NOT RUN (busy / refused), NO DATA (ran, nothing to read), ERROR (the runner broke).
# -MaxLoad / -LoadSec / -AgentCore: the CPU-load gate before every item (verdict audit B1): total CPU over LoadSec s under
# MaxLoad %, no python/pwsh process at >= AgentCore % of one core; else wait (up to -WaitMin), then NOT RUN with the reason.
param([switch]$DryRun, [switch]$SelfTest, [string[]]$Only, [string[]]$Skip, [int]$WaitMin = 20, [int]$GuardRuns = 5,
  [string]$BenchDir = (Join-Path $PSScriptRoot '..\..\bench-bin\f7-backlog'), [double]$MaxLoad = 15, [int]$LoadSec = 5,
  [double]$AgentCore = 25)
$ErrorActionPreference = 'Stop'
$Main = 'E:\Storage\Code Projects\DCSControl'
$W = Join-Path $Main '.claude\worktrees'
$Integ = Join-Path $W 'f7-integ'; $Cad = Join-Path $W 'f7-bench-cadence'; $VBase = Join-Path $W 'f7-vram-base'
$VEng = Join-Path $W 'f7-vram-engine'; $Shv = Join-Path $W 'f7-shaders'
$Lane = Join-Path $Main 'artifacts\.lane'
# DCSC_QUIET_LOCK / DCSC_PILOT_BUSY: the same overrides as scripts\quiet-lock.ps1 (tests use a private lane).
$Lock = if ($env:DCSC_QUIET_LOCK) { $env:DCSC_QUIET_LOCK } else { Join-Path $Lane 'quiet.lock' }
$Flag = if ($env:DCSC_PILOT_BUSY) { $env:DCSC_PILOT_BUSY } else { Join-Path (Split-Path -Parent $Lock) 'pilot-busy.flag' }
$Owner = 'pc-free-backlog'
# quiet lock two levels (2026-12-09): the exclusive lock is taken with Enter-QuietLock (scripts\quiet-lock.ps1: it waits
# for the shared holds of builds and tests to end and adds the holder line pid + token). DCSC_QUIET_LOCK_SCRIPT: another copy.
$QuietLockPs1 = @($env:DCSC_QUIET_LOCK_SCRIPT, 'E:\Storage\Code Projects\DCSControl\scripts\quiet-lock.ps1', 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-integ\scripts\quiet-lock.ps1') | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -First 1
if ($QuietLockPs1) { . $QuietLockPs1 }
$Msvc = Join-Path $Integ 'scripts\msvc.cmd'
$BusyRe = '^(cl|link|lib|msbuild|ninja|ctest|cmake|rustc|cargo|fxc|dxc|csc|vbcscompiler|testhost|vstest\.console|nsys|xrfg_.*|.*_tests?|.*bench.*|test_main|dcsqvcull.*test.*|cheeky.*test.*|guard_bench|b1item|d3d11ring|copybench|evictshare|vramhog)$'
if (-not $DryRun -and -not $SelfTest) { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' }

# ------------------------------------------------------------------ helpers
function Get-Busy {
  $p = Get-CimInstance Win32_Process | Where-Object { $_.ProcessId -ne $PID }
  $hits = @($p | Where-Object { ($_.Name -replace '\.exe$', '') -match $BusyRe })
  $hits += @($p | Where-Object { $_.Name -match '^(python|py|dotnet)\.exe$' -and $_.CommandLine -match 'pytest|unittest| build| test|msbuild|publish|step0' })
  $hits | ForEach-Object { '{0}({1})' -f $_.Name, $_.ProcessId }
}
function Get-LockLine { if (Test-Path -LiteralPath $Lock) { try { ([string](Get-Content -LiteralPath $Lock -TotalCount 1)).Trim() } catch { '?' } } }
# Why the machine is not free now (empty = free). The pilot flag is reported separately (it stops the run).
function Get-NotFree {
  $why = @()
  if (Get-Process DCS -ErrorAction SilentlyContinue) { $why += 'DCS.exe runs' }
  $l = Get-LockLine; if ($null -ne $l) { $why += "quiet.lock held ('$l')" }
  $b = @(Get-Busy); if ($b.Count) { $why += "busy: $($b -join ',')" }
  $why
}
# CPU-load gate (verdict audit B1, 2026-12-08): the first run's ofxr-pacing started at 66 % machine load (other agents'
# Python jobs; this PC's own idle load is low). Before every item: total CPU over $LoadSec s (GetSystemTimes: idle vs
# kernel + user of all cores) under $MaxLoad %, and no python / py / pwsh / powershell process (other agents) using
# >= $AgentCore % of one core in the same window. Both are logged per item and in SUMMARY.md.
if (-not ('PcfCpu' -as [type])) {
  Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
public static class PcfCpu {
  [DllImport("kernel32.dll")] static extern bool GetSystemTimes(out long idle, out long kernel, out long user);
  public static long[] Now() { long i, k, u; GetSystemTimes(out i, out k, out u); return new long[] { i, k, u }; }
}
'@
}
function Measure-Load([int]$Sec = $LoadSec) {
  $agentRe = '^(python\d*|pythonw|py|pwsh|powershell)$'
  $p0 = @{}; foreach ($p in Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.Id -ne $PID -and $_.ProcessName -match $agentRe }) { try { $p0[$p.Id] = $p.TotalProcessorTime.TotalMilliseconds } catch {} }
  $a = [PcfCpu]::Now(); Start-Sleep -Seconds $Sec; $b = [PcfCpu]::Now()
  $idle = $b[0] - $a[0]; $all = ($b[1] - $a[1]) + ($b[2] - $a[2])    # kernel time includes idle
  $load = if ($all -gt 0) { [Math]::Round(100.0 * (1.0 - $idle / $all), 1) } else { 0.0 }
  $agents = @()
  foreach ($p in Get-Process -ErrorAction SilentlyContinue | Where-Object { $p0.ContainsKey($_.Id) }) {
    try { $core = 100.0 * ($p.TotalProcessorTime.TotalMilliseconds - $p0[$p.Id]) / ($Sec * 1000.0) } catch { continue }
    if ($core -ge $AgentCore) { $agents += ('{0}({1}) {2:N0}% of a core' -f $p.ProcessName, $p.Id, $core) }
  }
  [pscustomobject]@{ Load = $load; Agents = $agents; Text = ('{0} % over {1} s{2}' -f $load, $Sec, $(if ($agents.Count) { "; agents: $($agents -join ', ')" } else { '' })) }
}
function Wait-Free([string]$What) {
  $deadline = (Get-Date).AddMinutes($WaitMin)
  while ($true) {
    if (Test-Path -LiteralPath $Flag) { return 'PILOT' }
    $why = @(Get-NotFree)
    if (-not $why.Count) {
      $script:LastLoad = Measure-Load
      if ($script:LastLoad.Load -lt $MaxLoad -and -not $script:LastLoad.Agents.Count) { return 'FREE' }
      $why = @("CPU load $($script:LastLoad.Text) (gate: < $MaxLoad %, no agent process >= $AgentCore % of a core)")
    }
    if ((Get-Date) -ge $deadline) { return "BUSY after $WaitMin min: $($why -join '; ')" }
    Write-Host ("{0} waits: {1}" -f $What, ($why -join '; '))
    Start-Sleep -Seconds 20
  }
}
# The exclusive lock (Enter-QuietLock): waits up to -WaitMin for shared holds (builds, tests) still running; $false when
# someone else holds it or it did not come free in time. Released with Exit-QuietLock (this run's token only).
function Lock-Take([string]$What, [int]$Minutes) {
  if (-not $QuietLockPs1) { throw 'scripts\quiet-lock.ps1 not found (DCSC_QUIET_LOCK_SCRIPT)' }
  try { return [bool](Enter-QuietLock -What $What -Owner $Owner -ExpectedMinutes $Minutes -TimeoutSec ([Math]::Max(60, $WaitMin * 60)) -PollSec 20 -LockPath $Lock) } catch { Write-Host $_.Exception.Message; return $false }
}
function Lock-Release { if ($QuietLockPs1) { [void](Exit-QuietLock -Owner $Owner -LockPath $Lock) } }
function Num([string]$Text, [string]$Re) { $m = [regex]::Match($Text, $Re); if ($m.Success) { [double]::Parse($m.Groups[1].Value, [Globalization.CultureInfo]::InvariantCulture) } else { $null } }
function Nums([string]$Text, [string]$Re) { @([regex]::Matches($Text, $Re) | ForEach-Object { [double]::Parse($_.Groups[1].Value, [Globalization.CultureInfo]::InvariantCulture) }) }
function Median([double[]]$x) { if (-not $x.Count) { return $null }; $s = @($x | Sort-Object); if ($s.Count % 2) { $s[[int][Math]::Floor($s.Count / 2)] } else { ($s[$s.Count / 2 - 1] + $s[$s.Count / 2]) / 2 } }
function New-Verdict([string]$Verdict, [string]$Numbers) { [pscustomobject]@{ Verdict = $Verdict; Numbers = $Numbers } }
# DcsQvCull's suite (DcsQvCullTests) of a build folder through msvc.cmd's ctest (gated; -V prints the suite's output),
# with the given switches in the environment for its run only.
function Invoke-QvSuite([string]$Build, [hashtable]$Env, [string]$Wrapper = $Msvc) {
  foreach ($k in $Env.Keys) { Set-Item "env:$k" $Env[$k] }
  $shard = $env:QV_SHARD; $env:QV_SHARD = 'all'   # since 2026-12-14 the ctest entry runs the timing groups only
  try { & $Wrapper ctest --test-dir $Build -R 'DcsQvCullTests$' -V --output-on-failure 2>&1 | ForEach-Object { "$_" } }
  finally { foreach ($k in $Env.Keys) { Remove-Item "env:$k" -ErrorAction SilentlyContinue }; $env:QV_SHARD = $shard }
  "__EXIT__ $LASTEXITCODE"
}
function Invoke-Exe([string]$Exe, [string[]]$ArgList, [string]$WorkDir) {
  $o = [IO.Path]::GetTempFileName(); $e = [IO.Path]::GetTempFileName()
  $p = Start-Process -FilePath $Exe -ArgumentList $ArgList -WorkingDirectory $WorkDir -NoNewWindow -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
  try { $p.PriorityClass = 'BelowNormal' } catch {}
  $p.WaitForExit()
  Get-Content $o, $e; Remove-Item $o, $e -ErrorAction SilentlyContinue
  "__EXIT__ $($p.ExitCode)"
}
function ExitOf([string]$Text) { $m = [regex]::Matches($Text, '__EXIT__ (-?\d+)'); if ($m.Count) { [int]$m[$m.Count - 1].Groups[1].Value } else { $null } }

$QvInteg = Join-Path $Integ 'artifacts\native\dcsqvcull'
$OfxrStamp = Join-Path $Integ 'artifacts\build-stamps\ofxr.txt'

# ------------------------------------------------------------------ the items, in PLAN order
# Lock: own = this script holds quiet.lock; self = the runner takes it. Min = expected minutes (lock line, wait budget).
$Items = @(
  @{ Id = 'ofxr-pacing'; Lock = 'own'; Min = 45; Name = 'OFXR pacing phase + full stamp (f7-integ, build-ofxr-djules75.ps1 without -LocalOnly)'
    Needs = @((Join-Path $Integ 'scripts\build-ofxr-djules75.ps1'))
    Cmd = "pwsh -File $Integ\scripts\build-ofxr-djules75.ps1 -LockOwner $Owner"
    Threshold = 'both phases pass; stamp full (no local-only line) -> the trial package can carry a publishable OFXR'
    Run = { param($dir) & pwsh -NoProfile -File (Join-Path $Integ 'scripts\build-ofxr-djules75.ps1') -LockOwner $Owner 2>&1 | ForEach-Object { "$_" }; "__EXIT__ $LASTEXITCODE" }
    Judge = { param($t, $code, $dir)
      $stamp = if (Test-Path $OfxrStamp) { Get-Content $OfxrStamp } else { @() }
      $local = @($stamp | Where-Object { $_ -like 'local-only*' })
      $retried = [regex]::Match($t, '(\d+) failed their first attempt').Groups[1].Value
      $nums = "exit $code; stamp $(if (-not $stamp) {'missing'} elseif ($local) {"LOCAL-ONLY ($($local[0]))"} else {'full'}); pacing retries $(if ($retried) {$retried} else {0})"
      if ($code -eq 0 -and $stamp -and -not $local) { New-Verdict 'PASS' $nums } else { New-Verdict 'FAIL' $nums } } }
  @{ Id = 'cadence-pacing'; Lock = 'own'; Min = 25; Name = 'Cadence / free-cadence pacing ctests (f7-bench-cadence rebuilt at HEAD, alone, up to 3 attempts)'
    Needs = @((Join-Path $Cad 'scripts\build-ofxr-djules75.ps1'))
    Cmd = "pwsh -File $Cad\scripts\build-ofxr-djules75.ps1 -BuildOnly; msvc.cmd ctest -R e_cadence (free_cadence + adaptive_cadence, no pipe through cmd) --parallel 1 --repeat until-pass:3 -V"
    Threshold = 'every free-cadence / adaptive-cadence test passes (pacing: up to 3 attempts, as the OFXR build retries); call chain: none early, no told-off standing'
    Run = { param($dir)
      & pwsh -NoProfile -File (Join-Path $Cad 'scripts\build-ofxr-djules75.ps1') -BuildOnly 2>&1 | ForEach-Object { "$_" }
      if ($LASTEXITCODE -ne 0) { "__EXIT__ $LASTEXITCODE"; return }
      $b = Join-Path $Cad 'artifacts\native\ofxr-djules75'
      # No '|' in the regex: msvc.cmd re-parses its arguments through cmd (%*), which took 'free_cadence|adaptive_cadence'
      # as a pipe ("'adaptive_cadence' is not recognized", exit 255, run 20261208-0157). 'e_cadence' selects the same 23
      # tests (xrfg_free_cadence_tests, xrfg_layer_adaptive_cadence*, xrfg_layer_adaptive_free_cadence_*) and not
      # ..._quiet_cadence / ..._frame_gen_cadence_off.
      & (Join-Path $Cad 'scripts\msvc.cmd') ctest --test-dir $b --output-on-failure -V --parallel 1 --timeout 300 --repeat until-pass:3 -R 'e_cadence' 2>&1 | ForEach-Object { "$_" }
      "__EXIT__ $LASTEXITCODE" }
    # B2 (verdict audit): the threshold's call-chain part is judged too, with the test's own limits (0160 judged(): early
    # 0 in every stretch; told off <= 1/5 of the pairs in the steady / quick stretches; the heavy stretch only early 0).
    Judge = { param($t, $code, $dir)
      # With --repeat until-pass and every test passing, ctest prints "100% tests passed out of 23" (no ", N tests
      # failed"): the failed count is optional (run 20261208-0314 judged NO DATA on a 23/23 pass).
      $sum = [regex]::Match($t, '(\d+)% tests passed(?:, (\d+) tests failed)? out of (\d+)')
      $told = Nums $t 'told off (\d+)'; $early = Nums $t '\bearly (\d+)'
      $st = @([regex]::Matches($t, '(\w+) \{pairs (\d+),[^}]*?told off (\d+),[^}]*?\bearly (\d+)') | ForEach-Object { [pscustomobject]@{ name = $_.Groups[1].Value; pairs = [int]$_.Groups[2].Value; told = [int]$_.Groups[3].Value; early = [int]$_.Groups[4].Value } })
      $standing = @($st | Where-Object { $_.name -ne 'heavy' -and $_.told * 5 -gt $_.pairs } | ForEach-Object { "$($_.name) told off $($_.told)/$($_.pairs) pairs" })
      $earlyMax = if ($early.Count) { ($early | Measure-Object -Maximum).Maximum } else { $null }
      $nums = "exit $code; $(if ($sum.Success) { "$($sum.Groups[3].Value) tests, $(if ($sum.Groups[2].Success) { $sum.Groups[2].Value } else { 0 }) failed" } else { 'no ctest summary' }); told off max $(if ($told.Count) {($told | Measure-Object -Maximum).Maximum} else {'-'}), early max $(if ($null -ne $earlyMax) {$earlyMax} else {'-'}); $($st.Count) stretches read$(if ($standing) { '; standing: ' + ($standing -join ', ') })"
      if (-not $sum.Success -or -not $told.Count) { New-Verdict 'NO DATA' "$nums$(if (-not $told.Count) { ' (no told off line: the call chain was not printed)' })" }
      elseif ($code -ne 0) { New-Verdict 'FAIL' $nums }
      elseif ($earlyMax -gt 0) { New-Verdict 'FAIL' "$nums -> real frames shown early" }
      elseif ($standing) { New-Verdict 'FAIL' "$nums -> told offsets left standing" }
      else { New-Verdict 'PASS' $nums } } }
  @{ Id = 'a1-gate'; Lock = 'self'; Min = 6; Name = 'Cheeky A1 GPU gate incl. -inline-late-ready (f7-integ Cheeky build)'
    Needs = @((Join-Path $Integ 'scripts\cheeky-a1-gpu-gate.ps1'), (Join-Path $Integ 'artifacts\native\cheeky\bin\Release\CheekyRuntimeHostTests.exe'))
    Cmd = "pwsh -File $Integ\scripts\cheeky-a1-gpu-gate.ps1 (takes the lock itself)"
    Threshold = 'GATE PASS (all 16 runs incl. -inline-late-ready, no hang) is the precondition to fly DcsTransportWorker=1'
    Run = { param($dir) & pwsh -NoProfile -File (Join-Path $Integ 'scripts\cheeky-a1-gpu-gate.ps1') 2>&1 | ForEach-Object { "$_" }; "__EXIT__ $LASTEXITCODE" }
    Judge = { param($t, $code, $dir)
      $late = if ($t -match '-inline-late-ready[^\r\n]*exit=0') { 'late-ready ok' } elseif ($t -match '-inline-late-ready') { 'late-ready FAILED' } else { 'late-ready not seen' }
      if ($t -match 'GATE PASS') { New-Verdict 'PASS' "exit $code; $late" }
      elseif ($code -eq 2) { New-Verdict 'NOT RUN' (($t -split "`n" | Where-Object { $_ -match 'NOT RUN' } | Select-Object -First 1)) }
      else { New-Verdict 'FAIL' "exit $code; $(([regex]::Match($t, 'GATE FAIL[^\r\n]*')).Value); $late" } } }
  # B3 (verdict audit): the bench is the CPU part only (diag_test.h Perf: GPU stamps off). The stamps' D3D11 End /
  # GetData run inside the callbacks that self_us times live (diag_kit.h OnBoundary -> OnTransition / OnFrame ->
  # TakeSelf), so the ship-ON decision is block 1 instr's live self_us (readout_block1.py r_instr). Here: over 0.02 ms on
  # the CPU part alone -> NO-GO (the total can only be higher); within -> REPORT (necessary, not sufficient). Run alone:
  # QV_DIAG_ONLY (test_main.cpp:607, the diag tests only), so the exit code belongs to this item.
  @{ Id = 'bbox'; Lock = 'own'; Min = 3; Name = 'G3 black box CPU cost (QV_BBOX_PERF=1 QV_DIAG_ONLY=1, f7-integ DcsQvCull)'
    Needs = @((Join-Path $QvInteg 'test\test_main.exe'))
    Cmd = "QV_DIAG_ONLY=1 QV_BBOX_PERF=1 msvc.cmd ctest --test-dir $QvInteg -R DcsQvCullTests$ -V"
    Threshold = 'CPU part > 0.02 ms/frame -> NO-GO (stays OFF); <= 0.02 -> REPORT: ship ON is decided by the live self_us (GPU stamps included), block 1 instr'
    Run = { param($dir) Invoke-QvSuite $QvInteg @{ QV_DIAG_ONLY = '1'; QV_BBOX_PERF = '1' } }
    Judge = { param($t, $code, $dir)
      $on = Num $t 'black box cost: .*?([\d.]+) ms per frame on'; $off = Num $t 'per frame on \(classifier \+ accounting\), ([\d.]+) ms'
      if ($null -eq $on) { return (New-Verdict 'NO DATA' "exit $code") }
      $nums = "CPU part (GPU stamps off) $on ms/frame, classifier only $off ms/frame (160 passes); diag tests exit $code"
      if ($code -ne 0) { New-Verdict 'FAIL' $nums }
      elseif ($on -gt 0.02) { New-Verdict 'NO-GO' "$nums -> stays OFF (the CPU part alone is over 0.02 ms)" }
      else { New-Verdict 'REPORT' "$nums -> CPU part within; ship ON decided by the live self_us (block 1 instr, GPU stamps included)" } } }
  @{ Id = 'b1item'; Lock = 'own'; Min = 5; Name = 'B1 per-item timer overhead bench (scratchpad bench\b1item)'
    Needs = @((Join-Path $BenchDir 'b1item\b1item.exe'))
    Cmd = "$BenchDir\b1item\b1item.exe 2400 400 15"
    Threshold = 'no PLAN threshold: the per-item overhead is subtracted before B1''s 3.0 ms verdict (REVIEW-3 fix) -> REPORT'
    Run = { param($dir) Invoke-Exe (Join-Path $BenchDir 'b1item\b1item.exe') @('2400', '400', '15') $dir }
    Judge = { param($t, $code, $dir)
      $ov = Num $t 'overhead timed median ([\d.]+) ns'; $d = Num $t 'median: direct ([\d.]+)'
      if ($null -eq $ov) { New-Verdict 'NO DATA' "exit $code" } else { New-Verdict 'REPORT' "timed overhead median $ov ns/item (direct $d ns/item); x 2400 items = $([Math]::Round($ov * 2400 / 1e6, 3)) ms/view-frame" } } }
  @{ Id = 'w2'; Lock = 'own'; Min = 3; Name = 'W2 GPU cost of empty draws (QV_GAP_W2_PERF=1 QV_GAP_ONLY=1, f7-integ DcsQvCull)'
    Needs = @((Join-Path $QvInteg 'test\test_main.exe'))
    Cmd = "QV_GAP_ONLY=1 QV_GAP_W2_PERF=1 msvc.cmd ctest --test-dir $QvInteg -R DcsQvCullTests$ -V"
    Threshold = 'no PLAN threshold: feeds the G1 GPU map (cost of an empty draw, with/without rebind) -> REPORT'
    Run = { param($dir) Invoke-QvSuite $QvInteg @{ QV_GAP_ONLY = '1'; QV_GAP_W2_PERF = '1' } }   # B4: the GPU-map tests only (test_main.cpp:557)
    Judge = { param($t, $code, $dir)
      $e = Num $t 'InstanceCount 0 .*?-> ([\d.]+) ns per draw'; $rb = Num $t 'VS SRV rebind .*?-> ([\d.]+) ns per draw'
      $f = Num $t 'at 4000 empty draws per frame: ([\d.]+) ms GPU'
      if ($null -eq $e) { New-Verdict 'NO DATA' "exit $code" } else { New-Verdict 'REPORT' "empty draw $e ns, with rebind $rb ns; 4000 empty draws/frame = $f ms GPU; suite exit $code" } } }
  @{ Id = 'ring'; Lock = 'own'; Min = 10; Name = 'd3d11 ns/call vs ring write (tools\bench\d3d11ring)'
    Needs = @((Join-Path $Main 'artifacts\bench-bin\d3d11ring\d3d11ring.exe'), (Join-Path $Integ 'tools\bench\d3d11ring\run.ps1'))
    Cmd = "pwsh -File $Integ\tools\bench\d3d11ring\run.ps1"
    Threshold = 'median real/ring >= 2x keeps the d3d11 submission thread open (GO to design); < 2x kills it (REVIEW-2 1.5)'
    Run = { param($dir) & pwsh -NoProfile -File (Join-Path $Integ 'tools\bench\d3d11ring\run.ps1') 2>&1 | ForEach-Object { "$_" }; "__EXIT__ $LASTEXITCODE" }
    Judge = { param($t, $code, $dir)
      $m = [regex]::Match($t, 'verdict: (KILL|keep) \(median real/ring ([\d.]+) over (\d+) rounds')
      if (-not $m.Success) { return (New-Verdict $(if ($code -eq 2) {'NOT RUN'} else {'NO DATA'}) "exit $code") }
      $a = Median (Nums $t 'A real ns/call=([\d.]+)'); $b = Median (Nums $t 'B ring ns/call=([\d.]+)')
      $nums = "median ratio $($m.Groups[2].Value)x over $($m.Groups[3].Value) rounds (real $a ns/call, ring $b ns/call)"
      if ($m.Groups[1].Value -eq 'keep') { New-Verdict 'GO' $nums } else { New-Verdict 'NO-GO' $nums } } }
  @{ Id = 'guard'; Lock = 'own'; Min = 12; Name = "Guard route A x$GuardRuns (scratchpad bench\guard\guard_bench.exe)"
    Needs = @((Join-Path $BenchDir 'guard\guard_bench.exe'))
    Cmd = "$BenchDir\guard\guard_bench.exe 192 400, $GuardRuns times"
    Threshold = 'route A (B) median <= 0.10 us/item (REVIEW-2 1.4 target) in every run with A calibrated near the live 0.29 us/item and guard checks ok -> GO (then 1 flight); else NO-GO'
    Run = { param($dir) for ($i = 1; $i -le $GuardRuns; $i++) { "=== run $i"; Invoke-Exe (Join-Path $BenchDir 'guard\guard_bench.exe') @('192', '400') $dir } }
    # B5 (verdict audit): the threshold's "A calibrated near the live 0.29 us/item" and the load are judged: median A
    # outside 0.29 us +-30 % (0.203..0.377) or any run's machine load over 10 % -> INVALID (the bench is not the live case).
    Judge = { param($t, $code, $dir)
      $a = Nums $t 'A  today [^\r\n]*?:\s+([\d.]+) us/item'; $b = Nums $t 'B  route A [^\r\n]*?:\s+([\d.]+) us/item'; $ratio = Nums $t 'B  route A .*?ratio to A ([\d.]+)'
      $load = Nums $t 'machine CPU load during the run: ([\d.]+) %'
      $checksOk = ([regex]::Matches($t, 'guard checks: ok')).Count; $fail = $t -match 'CHECK FAIL|guard checks: FAIL'
      if ($b.Count -lt $GuardRuns) { return (New-Verdict 'NO DATA' "$($b.Count) of $GuardRuns runs read") }
      $am = Median $a; $lmax = if ($load.Count) { ($load | Measure-Object -Maximum).Maximum } else { $null }
      $nums = "B median $(Median $b) us/item (runs $($b -join ', ')); A median $am us/item (live 0.29); B/A median $(Median $ratio); checks ok $checksOk/$GuardRuns; CPU load $(($load | ForEach-Object { "$_%" }) -join ' ')"
      $bmax = ($b | Measure-Object -Maximum).Maximum
      if ($fail -or $checksOk -lt $GuardRuns) { New-Verdict 'FAIL' $nums }
      elseif ($null -eq $am -or $am -lt 0.29 * 0.7 -or $am -gt 0.29 * 1.3) { New-Verdict 'INVALID' "$nums -> A not calibrated near 0.29 us/item (+-30 %)" }
      elseif ($null -eq $lmax -or $lmax -gt 10) { New-Verdict 'INVALID' "$nums -> machine load $(if ($null -eq $lmax) { 'not reported' } else { "$lmax %" }) (limit 10 %)" }
      elseif ((Median $b) -le 0.10 -and $bmax -le 0.13) { New-Verdict 'GO' $nums } else { New-Verdict 'NO-GO' $nums } } }
  @{ Id = 'vbpin'; Lock = 'own'; Min = 20; Name = 'VB pinned at creation: k1ppin (scratchpad bench\vbpin, fixed harness)'
    Needs = @((Join-Path $BenchDir 'vbpin\bench.exe'))
    Cmd = "$BenchDir\vbpin\bench.exe --suite k1ppin --out <item folder>"
    Threshold = 'GO when (1) lucky and unlucky VBs exist: slow - fast real-shader median >= 0.2 ms (K1P: 0.47 vs 0.84 per peripheral view), (2) they stay: >= 95 % of VBs keep their class over the 5 rounds (30 s, churn, 60 s, 30 s), (3) the cheap probe classifies like the real shader in >= 95 %, (4) 0 mismatching bytes'
    Run = { param($dir) Invoke-Exe (Join-Path $BenchDir 'vbpin\bench.exe') @('--suite', 'k1ppin', '--out', "`"$dir`"") $dir }
    Judge = { param($t, $code, $dir)
      $csv = Join-Path $dir 'k1ppin.csv'
      if (-not (Test-Path $csv)) { return (New-Verdict $(if ($code -eq 0) {'NO DATA'} else {'ERROR'}) "exit $code, no k1ppin.csv") }
      $rows = @(Import-Csv $csv); $inv = [Globalization.CultureInfo]::InvariantCulture
      $real = $rows | ForEach-Object { $r = $_; ,@(0..4 | ForEach-Object { [double]::Parse($r."real_r$_", $inv) }) }
      $probe = $rows | ForEach-Object { $r = $_; ,@(0..4 | ForEach-Object { [double]::Parse($r."probe_r$_", $inv) }) }
      # B6 (verdict audit): max - min let one outlier make the gap. Two classes by 1-D 2-means (the split of the sorted
      # values with the least within-class sum of squares); gap = median(slow) - median(fast); the cut is the midpoint of
      # the two class medians. The probe's cut is found the same way, once (it was recomputed inside the loop).
      $split = { param([double[]]$v)
        $s = @($v | Sort-Object); $best = [double]::MaxValue; $m = [Math]::Max(1, [int][Math]::Ceiling($s.Count / 10)); $k = $m
        for ($j = $m; $j -le $s.Count - $m; $j++) {   # each class >= 10 % of the VBs: one outlier is not a class
          $a = $s[0..($j - 1)]; $b = $s[$j..($s.Count - 1)]
          $ma = ($a | Measure-Object -Average).Average; $mb = ($b | Measure-Object -Average).Average
          $ss = 0.0; foreach ($x in $a) { $ss += ($x - $ma) * ($x - $ma) }; foreach ($x in $b) { $ss += ($x - $mb) * ($x - $mb) }
          if ($ss -lt $best) { $best = $ss; $k = $j } }
        $fast = Median @($s[0..($k - 1)]); $slow = Median @($s[$k..($s.Count - 1)])
        [pscustomobject]@{ Fast = $fast; Slow = $slow; Cut = ($fast + $slow) / 2; Gap = $slow - $fast } }
      if ($rows.Count -lt 4) { return (New-Verdict 'NO DATA' "exit $code, $($rows.Count) VBs in k1ppin.csv") }
      $r0 = @($real | ForEach-Object { $_[0] }); $rs = & $split $r0; $cut = $rs.Cut; $gap = $rs.Gap
      $ps = & $split @($probe | ForEach-Object { $_[0] }); $pcut = $ps.Cut
      $stable = 0; $agree = 0; $nfast = 0
      for ($i = 0; $i -lt $rows.Count; $i++) {
        $cls = @($real[$i] | ForEach-Object { $_ -lt $cut }); if ($cls[0]) { $nfast++ }
        if (@($cls | Select-Object -Unique).Count -eq 1) { $stable++ }
        if (($probe[$i][0] -lt $pcut) -eq $cls[0]) { $agree++ }
      }
      $mism = Num $t 'k1ppin byte compare: (\d+) mismatching bytes'
      $n = $rows.Count; $sp = [Math]::Round(100.0 * $stable / $n, 1); $ap = [Math]::Round(100.0 * $agree / $n, 1)
      $nums = "$n VBs: real r0 class medians fast $([Math]::Round($rs.Fast,3)) / slow $([Math]::Round($rs.Slow,3)) ms (gap $([Math]::Round($gap,3))), $nfast fast; class stable over 5 rounds $sp %; probe agrees $ap %; mismatching bytes $(if ($null -eq $mism) { 'not reported' } else { $mism })"
      if ($null -eq $mism) { New-Verdict 'NO DATA' "$nums (B7: no byte-compare line, the exactness was not checked)" }
      elseif ($mism -ne 0) { New-Verdict 'FAIL' $nums }
      elseif ($gap -ge 0.2 -and $sp -ge 95 -and $ap -ge 95) { New-Verdict 'GO' $nums } else { New-Verdict 'NO-GO' $nums } } }
  @{ Id = 'nsys-idle'; Lock = 'own'; Min = 4; Name = 'nsys GPU metrics idle capture (tools\etw\nsys-gpumetrics.ps1, elevated, DCS closed)'
    Needs = @((Join-Path $Integ 'tools\etw\nsys-gpumetrics.ps1'))
    Cmd = "pwsh -File $Integ\tools\etw\nsys-gpumetrics.ps1 -Out <item folder> -Seconds 8"
    Threshold = 'status ok and the sqlite export present: the G2/G4 counter pipeline works on this PC (idle baseline for nsys_passes.py) -> PASS'
    Run = { param($dir) & pwsh -NoProfile -File (Join-Path $Integ 'tools\etw\nsys-gpumetrics.ps1') -Out $dir -Seconds 8 2>&1 | ForEach-Object { "$_" }; "__EXIT__ $LASTEXITCODE" }
    Judge = { param($t, $code, $dir)
      $st = Join-Path $dir 'status.json'; $s = if (Test-Path $st) { Get-Content $st -Raw | ConvertFrom-Json } else { $null }
      $sq = Get-ChildItem $dir -Filter *.sqlite -ErrorAction SilentlyContinue | Select-Object -First 1
      $nums = "exit $code; status $(if ($s) { "ok=$($s.ok) $($s.why)" } else { 'missing' }); sqlite $(if ($sq) { "$([Math]::Round($sq.Length / 1MB, 1)) MB" } else { 'missing' })"
      if ($code -eq 0 -and $s -and $s.ok -and $sq) { New-Verdict 'PASS' $nums } else { New-Verdict 'FAIL' $nums } } }
  @{ Id = 'copy'; Lock = 'self'; Min = 5; Name = 'A3 GPU copy bench, written source + bandwidth check (tools\bench\copybench)'
    Needs = @((Join-Path $Main 'artifacts\bench-bin\copybench\copybench.exe'), (Join-Path $Integ 'tools\bench\copybench\run.ps1'))
    Cmd = "pwsh -File $Integ\tools\bench\copybench\run.ps1 (takes the lock itself)"
    Threshold = 'RESULT VALID required (INVALID = above the 5090''s bandwidth or wrong destination); the p50s decide A3''s copy part against REVIEW-3''s 0.6-0.8 ms/frame non-foveated estimate -> REPORT'
    Run = { param($dir) & pwsh -NoProfile -File (Join-Path $Integ 'tools\bench\copybench\run.ps1') 2>&1 | ForEach-Object { "$_" }; "__EXIT__ $LASTEXITCODE" }
    Judge = { param($t, $code, $dir)
      $lines = @($t -split "`n" | Where-Object { $_ -match 'p50\s+[\d.]+' } | ForEach-Object { ($_ -replace '\s+', ' ').Trim() })
      $short = @($lines | ForEach-Object { $m = [regex]::Match($_, '^(.*?) [\d.]+ MB .*?p50 ([\d.]+) .*?([\d.]+) GB/s'); if ($m.Success) { "$($m.Groups[1].Value): p50 $($m.Groups[2].Value) us, $($m.Groups[3].Value) GB/s" } })
      # A3 non-foveated: 4 full-eye copies per FG frame (REVIEW-2 A3, REPORT A3: 4 x 116 MB), costed at the written,
      # L2-flushed per-eye p50 (copybench marks only those rows INVALID when above DRAM bandwidth; hot rows of small
      # textures can be L2 hits, the control is informational). Threshold 0.4 ms/frame (LIVE_PLAN A3 decider).
      $eye = Num $t 'eye \d+x\d+[^\r\n]*?written, L2 flushed[^\r\n]*?p50\s+([\d.]+)'
      if ($null -ne $eye) { $short += "A3 non-foveated 4 x $eye us = $([Math]::Round(4 * $eye / 1000, 3)) ms/frame ($(if (4 * $eye / 1000 -ge 0.4) { '>= 0.4: build reference-instead-of-copy' } else { '< 0.4: VRAM motive only' }))" }
      if ($t -match 'RESULT VALID') { New-Verdict 'REPORT' ("VALID; " + ($short -join '; ')) }
      elseif ($t -match 'RESULT INVALID') { New-Verdict 'FAIL' ("INVALID; " + ($short -join '; ')) }
      elseif ($code -eq 2) { New-Verdict 'NOT RUN' (($t -split "`n" | Where-Object { $_ -match 'refused' } | Select-Object -First 1)) }
      else { New-Verdict 'NO DATA' "exit $code" } } }
  @{ Id = 'glare'; Lock = 'own'; Min = 8; Name = 'Glare 320 allocation on the 5090 (QV_GLARE_HW=1, full f7-integ DcsQvCull suite)'
    Needs = @((Join-Path $QvInteg 'test\test_main.exe'))
    Cmd = "QV_GLARE_HW=1 msvc.cmd ctest --test-dir $QvInteg -R DcsQvCullTests$ -V"
    # B8 (verdict audit): the verdict needs the hardware checks themselves ("GlareHalfAlloc rig (hardware)" and
    # "addressing (hardware)", color_mode_test.h:1750/1930) and the GPU they ran on: D3D11CreateDevice(nullptr, HARDWARE)
    # takes the default adapter, so every PCI display controller must be the NVIDIA one (no iGPU that could be adapter 0).
    # Judged on the GlareHalfAlloc lines only (no glare filter env exists in test_main.cpp; adding one needs a native
    # build); other suite failures are listed, not counted.
    Threshold = 'both GlareHalfAlloc hardware checks PASS on the NVIDIA adapter -> [Color] GlareHalfAlloc may default 1 (-16 MB); other suite failures reported apart'
    Run = { param($dir)
      $pci = @(Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue | Where-Object { "$($_.PNPDeviceID)" -like 'PCI\*' })
      "display adapters (PCI): $(($pci | ForEach-Object { "$($_.Name) [$(if ("$($_.PNPDeviceID)" -match 'VEN_([0-9A-F]{4})') { $Matches[1] })]" }) -join '; ')"
      Invoke-QvSuite $QvInteg @{ QV_GLARE_HW = '1' } }
    Judge = { param($t, $code, $dir)
      $f = [regex]::Match($t, '(?m)^(?:\d+: )?\s*(\d+) failure\(s\)')
      # Result lines only: a line that STARTS with PASS / FAIL (after ctest's "N: " prefix), case-sensitive, de-duplicated
      # (ctest -V echoes each line twice and the suite repeats its failures in the closing list). The run of
      # 20261208-0157 matched '\bFAIL\b' case-insensitively anywhere: 76 "other" were PASS lines containing "fail".
      $hw = @($t -split "`n" | Where-Object { $_ -cmatch '^\s*(\d+:\s*)?(PASS|FAIL) .*GlareHalfAlloc (rig|addressing) \(hardware\)' } | ForEach-Object { ($_ -replace '^\s*\d+:\s*', '').Trim() } | Sort-Object -Unique)
      $glFail = @($hw | Where-Object { $_ -cmatch '^FAIL ' })
      $other = @($t -split "`n" | Where-Object { $_ -cmatch '^\s*(\d+:\s*)?FAIL ' -and $_ -notmatch 'GlareHalf' } | ForEach-Object { ($_ -replace '^\s*\d+:\s*', '').Trim() } | Sort-Object -Unique)
      $ad = [regex]::Match($t, 'display adapters \(PCI\): ([^\r\n]*)')
      $vens = @([regex]::Matches($ad.Groups[1].Value, '\[([0-9A-F]{4})\]') | ForEach-Object { $_.Groups[1].Value })
      $nv = $ad.Success -and $vens.Count -ge 1 -and -not @($vens | Where-Object { $_ -ne '10DE' }).Count
      $nums = "adapters $(if ($ad.Success) { $ad.Groups[1].Value } else { 'not recorded' }); GlareHalfAlloc hardware checks $($hw.Count) read, $($glFail.Count) FAIL$(if ($glFail) { ': ' + $glFail[0] }); suite $(if ($f.Success) { $f.Groups[1].Value } else { '?' }) failure(s)$(if ($other) { ", other: $($other.Count) (first: $($other[0]))" })"
      if (-not $nv) { New-Verdict 'NO DATA' "$nums -> the default adapter is not proven to be the NVIDIA GPU" }
      elseif ($glFail.Count) { New-Verdict 'FAIL' $nums }
      elseif ($hw.Count -lt 2) { New-Verdict 'NO DATA' "$nums -> the hardware checks did not run (both rig and addressing needed)" }
      else { New-Verdict 'PASS' "$nums$(if ($other) { ' (other failures are not GlareHalfAlloc: see log)' })" } } }
  @{ Id = 'fardepth'; Lock = 'own'; Min = 10; Name = 'Far depth HW copy-point test: base a3f5e2e2 (f7-vram-base) vs a993353e (f7-vram-engine)'
    Needs = @((Join-Path $VBase 'artifacts\native\dcsqvcull\test\test_main.exe'), (Join-Path $VEng 'artifacts\native\dcsqvcull\test\test_main.exe'))
    Cmd = 'QV_FIXDEPTH_ONLY=1 QV_FAR_HW=1 ctest DcsQvCullTests in both builds'
    Threshold = 'the overlay-mode copy-point FAIL on the 5090 also on the base -> pre-existing (not the R8 mask); only on a993353e -> regression of D; neither -> PASS. Afterwards remove the temp worktree f7-vram-base by hand (no junctions)'
    # The base (a3f5e2e2) reads QV_FAR_HW (far_depth_test.h TestPipeline: D3D_DRIVER_TYPE_HARDWARE) but prints no marker:
    # the "far depth pipeline on the hardware device" printf came with a993353e. The run of 20261208-0157 judged NO DATA
    # on the missing base marker. Now each build's test source is checked to read QV_FAR_HW in TestPipeline, with the
    # exe newer than that source (a build of that code), and the line below counts as the hardware proof for it.
    Run = { param($dir)
      foreach ($wt in $VBase, $VEng) {
        $src = Join-Path $wt 'native\dcsqvcull\test\far_depth_test.h'; $exe = Join-Path $wt 'artifacts\native\dcsqvcull\test\test_main.exe'
        $reads = (Test-Path $src) -and (Select-String -LiteralPath $src -Pattern 'getenv\("QV_FAR_HW"\)' -Quiet)
        $fresh = (Test-Path $src) -and (Test-Path $exe) -and (Get-Item $exe).LastWriteTime -ge (Get-Item $src).LastWriteTime
        "hw source $(Split-Path -Leaf $wt): QV_FAR_HW read by the test source: $(if ($reads -and $fresh) { 'yes' } else { "no (reads $reads, exe newer than source $fresh)" })"
      }
      '=== base f7-vram-base'; Invoke-QvSuite (Join-Path $VBase 'artifacts\native\dcsqvcull') @{ QV_FIXDEPTH_ONLY = '1'; QV_FAR_HW = '1' } (Join-Path $VBase 'scripts\msvc.cmd')
      '=== engine f7-vram-engine'; Invoke-QvSuite (Join-Path $VEng 'artifacts\native\dcsqvcull') @{ QV_FIXDEPTH_ONLY = '1'; QV_FAR_HW = '1' } (Join-Path $VEng 'scripts\msvc.cmd') }
    Judge = { param($t, $code, $dir)
      $parts = $t -split '=== engine f7-vram-engine'
      if ($parts.Count -lt 2) { return (New-Verdict 'NO DATA' 'engine run missing') }
      $fl = { param($x) @($x -split "`n" | Where-Object { $_ -cmatch '^\s*(\d+:\s*)?FAIL ' } | ForEach-Object { ($_ -replace '^\s*\d+:\s*', '').Trim() } | Sort-Object -Unique) }
      $fb = & $fl $parts[0]; $fe = & $fl $parts[1]
      $hwOf = { param($x, $leaf) ($x -match 'far depth pipeline on the hardware device') -or ($t -match "hw source ${leaf}: QV_FAR_HW read by the test source: yes") }
      $hw = (& $hwOf $parts[0] 'f7-vram-base') -and (& $hwOf $parts[1] 'f7-vram-engine')
      $new = @($fe | Where-Object { $fb -notcontains $_ })
      $nums = "hardware path $(if ($hw) {'ran in both'} else {'NOT seen in both'}); base FAIL lines $($fb.Count), a993353e FAIL lines $($fe.Count), only in a993353e $($new.Count)$(if ($new) { ': ' + $new[0] })"
      if (-not $hw) { New-Verdict 'NO DATA' $nums }
      elseif ($new.Count) { New-Verdict 'FAIL' "$nums -> regression of D" }
      elseif ($fe.Count) { New-Verdict 'PASS' "$nums -> pre-existing on the base, not caused by D" }
      else { New-Verdict 'PASS' $nums } } }
  @{ Id = 'shadervar'; Lock = 'own'; Min = 8; Name = 'Shader variant GPU compare + bench (perf/f7-shaders, reference only, not merged)'
    Needs = @((Join-Path $Shv 'tools\shaders\gpu-checks.ps1'), (Join-Path $Shv 'artifacts\native\dcsqvcull-shvar\test\test_main.exe'))
    Cmd = "pwsh -File $Shv\tools\shaders\gpu-checks.ps1 -Compare -Bench"
    Threshold = 'reference only (variant not merged): depth byte-identical on the 5090 and its GPU time vs DCS''s PS -> REPORT'
    Run = { param($dir) & pwsh -NoProfile -File (Join-Path $Shv 'tools\shaders\gpu-checks.ps1') -Compare -Bench 2>&1 | ForEach-Object { "$_" }; "__EXIT__ $LASTEXITCODE" }
    Judge = { param($t, $code, $dir)
      $l = @($t -split "`n" | Where-Object { $_ -match 'shader variants|failure' } | ForEach-Object { $_.Trim() } | Select-Object -First 4)
      if (-not $l.Count) { New-Verdict $(if ($code -in 2, 3) {'NOT RUN'} else {'NO DATA'}) "exit $code" } else { New-Verdict 'REPORT' ("exit $code; " + ($l -join ' / ')) } } }
  @{ Id = 'contract'; Lock = 'own'; Min = 5; Name = 'Frame contract cost (QV_CONTRACT_PERF=1, f7-integ DcsQvCull)'
    Needs = @((Join-Path $QvInteg 'test\test_main.exe'))
    Cmd = "QV_CONTRACT_ONLY=1 QV_CONTRACT_PERF=1 msvc.cmd ctest --test-dir $QvInteg -R DcsQvCullTests$ -V"
    Threshold = '<= 2 us/frame -> [Contract] Enable default 1; above -> stays 0 (PLAN round 3)'
    Run = { param($dir) Invoke-QvSuite $QvInteg @{ QV_CONTRACT_ONLY = '1'; QV_CONTRACT_PERF = '1' } }   # B9: the contract tests only (test_main.cpp:612)
    Judge = { param($t, $code, $dir)
      $us = Num $t 'frame contract cost: ([\d.]+) us per frame'
      if ($null -eq $us) { return (New-Verdict 'NO DATA' "exit $code") }
      $nums = "$us us/frame; suite exit $code"
      if ($code -ne 0) { New-Verdict 'FAIL' $nums } elseif ($us -le 2.0) { New-Verdict 'GO' "$nums -> Enable default 1" } else { New-Verdict 'NO-GO' "$nums -> stays 0" } } }
  @{ Id = 'evictshare'; Lock = 'self'; Min = 3; Name = 'Evict of a texture shared with another process, re-run (tools\bench\evictshare)'
    Needs = @((Join-Path $Main 'artifacts\bench-bin\evictshare\evictshare.exe'), (Join-Path $Integ 'tools\bench\evictshare\run.ps1'))
    Cmd = "pwsh -File $Integ\tools\bench\evictshare\run.ps1 (takes the lock itself)"
    Threshold = 'confirms the probe behind [ofxr] lazy_runtime_evict_ms: done shared=1 private=1, and Evict takes the nominal MB off the layer''s budget in the shared case -> REPORT (PASS when both cases complete)'
    Run = { param($dir) & pwsh -NoProfile -File (Join-Path $Integ 'tools\bench\evictshare\run.ps1') 2>&1 | ForEach-Object { "$_" }; "__EXIT__ $LASTEXITCODE" }
    Judge = { param($t, $code, $dir)
      $done = [regex]::Match($t, 'done shared=(\d) private=(\d)'); $nom = Num $t 'nominal_mb=([\d.]+)'
      $ev = @($t -split "`n" | Where-Object { $_ -match '^step=evict' } | ForEach-Object { ($_ -replace '\s+', ' ').Trim() })
      if (-not $done.Success) { return (New-Verdict $(if ($code -eq 2) {'NOT RUN'} else {'NO DATA'}) "exit $code") }
      $nums = "shared=$($done.Groups[1].Value) private=$($done.Groups[2].Value), nominal $nom MB; $($ev -join ' / ')"
      if ($done.Groups[1].Value -eq '1' -and $done.Groups[2].Value -eq '1') { New-Verdict 'PASS' $nums } else { New-Verdict 'FAIL' $nums } } }
  @{ Id = 'vramhog'; Lock = 'own'; Min = 3; Name = 'VRAM hog protocol + vramsnap on the 5090 (tools\vram\test_vramhog.ps1)'
    Needs = @((Join-Path $Main 'artifacts\bench-bin\vram\vramhog.exe'), (Join-Path $Integ 'tools\vram\test_vramhog.ps1'))
    Cmd = "pwsh -File $Integ\tools\vram\test_vramhog.ps1"
    Threshold = 'every check PASS (WARP steps, 64 MB seen by vramsnap on the GPU, parent exit, bad command) -> G5 hog usable on the rig'
    Run = { param($dir) & pwsh -NoProfile -File (Join-Path $Integ 'tools\vram\test_vramhog.ps1') 2>&1 | ForEach-Object { "$_" }; "__EXIT__ $LASTEXITCODE" }
    Judge = { param($t, $code, $dir)
      $p = ([regex]::Matches($t, '(?m)^PASS ')).Count; $f = ([regex]::Matches($t, '(?m)^FAIL ')).Count
      if ($p + $f -eq 0) { return (New-Verdict 'NO DATA' "exit $code") }
      if ($code -eq 0 -and $f -eq 0) { New-Verdict 'PASS' "$p checks pass" } else { New-Verdict 'FAIL' "$p pass, $f fail, exit $code" } } }
)
$Only = @($Only | ForEach-Object { $_ -split ',' } | ForEach-Object Trim | Where-Object { $_ })   # -File passes "a,b" as one string
$Skip = @($Skip | ForEach-Object { $_ -split ',' } | ForEach-Object Trim | Where-Object { $_ })
$sel = @($Items | Where-Object { (-not $Only -or $Only -contains $_.Id) -and -not ($Skip -contains $_.Id) })
if ($Only) { $bad = @($Only | Where-Object { $_ -notin $Items.Id }); if ($bad) { throw "unknown item(s): $($bad -join ', '); known: $($Items.Id -join ', ')" } }

# ------------------------------------------------------------------ -SelfTest: every judge on synthetic logs (no run)
if ($SelfTest) {
  $tmp = Join-Path ([IO.Path]::GetTempPath()) ('pcfree-selftest-' + [guid]::NewGuid().ToString('n').Substring(0, 8)); New-Item -ItemType Directory $tmp | Out-Null
  $fails = 0
  function T([string]$Id, [string]$Text, [string]$Want, [string]$NumLike = '') {
    $it = $Items | Where-Object Id -eq $Id
    $r = & $it.Judge $Text (ExitOf $Text) $tmp
    $ok = $r.Verdict -eq $Want -and (-not $NumLike -or $r.Numbers -like "*$NumLike*")
    if (-not $ok) { $script:fails++ }
    Write-Host ("{0} {1,-15} -> {2,-8} {3}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $Id, $r.Verdict, $r.Numbers)
  }
  try {
    $stampBak = $OfxrStamp; $script:OfxrStamp = Join-Path $tmp 'ofxr.txt'
    Set-Content $OfxrStamp 'ABC', 'toolset x'; T 'ofxr-pacing' "x`n__EXIT__ 0" 'PASS' 'stamp full'
    Set-Content $OfxrStamp 'ABC', 'toolset x', 'local-only 2026 why'; T 'ofxr-pacing' "OFXR fork pacing tests, second phase: 2 failed their first attempt`n__EXIT__ 0" 'FAIL' 'LOCAL-ONLY'
    $script:OfxrStamp = $stampBak
    $cp = "steady {{pairs 40, 0/1/2 synthetics 0/40/0, mismatched 0, told off {0}, repeats 0, empty 0, early {1}, stuck 0}}`nheavy {{pairs 40, 0/1/2 synthetics 0/40/0, mismatched 0, told off {2}, repeats 0, empty 0, early 0, stuck 0}}`n100% tests passed, 0 tests failed out of 24`n__EXIT__ 0"
    T 'cadence-pacing' ($cp -f 2, 0, 30) 'PASS' '2 stretches read'
    T 'cadence-pacing' ($cp -f 9, 0, 0) 'FAIL' 'steady told off 9/40'
    T 'cadence-pacing' ($cp -f 0, 1, 0) 'FAIL' 'shown early'
    T 'cadence-pacing' "100% tests passed, 0 tests failed out of 24`n__EXIT__ 0" 'NO DATA' 'no told off line'
    T 'cadence-pacing' "steady {pairs 250, told off 2, early 0}`nheavy {pairs 7, told off 7, early 0}`nquick {pairs 198, told off 6, early 0}`n100% tests passed out of 23`n__EXIT__ 0" 'PASS' '23 tests, 0 failed'
    T 'cadence-pacing' "steady {pairs 40, told off 0, early 0}`n96% tests passed, 1 tests failed out of 24`n__EXIT__ 8" 'FAIL'
    T 'a1-gate' "  -inline-late-ready blocking exit=0`nGATE PASS: 16 runs on the GPU with blocking maps`n__EXIT__ 0" 'PASS' 'late-ready ok'
    T 'a1-gate' "NOT RUN: quiet.lock held: x`n__EXIT__ 2" 'NOT RUN'
    $bb = "1:   black box cost: 320 pass boundaries per frame: {0} ms per frame on (classifier + accounting), 0.0040 ms with only the classifier (frame marks / items); threshold 0.02 ms`n1: 0 failure(s)`n__EXIT__ 0"
    T 'bbox' ($bb -f '0.0123') 'REPORT' 'live self_us'; T 'bbox' ($bb -f '0.0310') 'NO-GO'
    T 'b1item' "median: direct 3.10, timed 9.50, sampled 12.00, off 3.20 ns/item; overhead timed median 6.40 ns (min 6.1 max 7.0)`n__EXIT__ 0" 'REPORT' '6.4 ns/item'
    T 'w2' "    InstanceCount 0     median 0.1 ms (min 0.1, max 0.1) -> 12.5 ns per draw`n    0 + VS SRV rebind   median 0.2 ms (min 0.2, max 0.2) -> 30.0 ns per draw`n    at 4000 empty draws per frame: 0.050 ms GPU (0.120 ms with a rebind before each)`n__EXIT__ 0" 'REPORT' '0.05 ms GPU'
    T 'ring' "round 0.0 A real ns/call=80.00 load=3%`nround 0.0 B ring ns/call=20.00 load=3%`nverdict: keep (median real/ring 4.00 over 12 rounds; kill below 2)`n__EXIT__ 0" 'GO' '4.00x'
    T 'ring' "verdict: KILL (median real/ring 1.40 over 12 rounds; kill below 2)`n__EXIT__ 0" 'NO-GO'
    $g = "guard checks: ok (8 input kinds change route A's guard)`nA  today (serial FNV, getters, dependent walk): 0.290 us/item  (0.7 ms/frame)`nB  route A (level prefetch per call + A2):       {0} us/item  (ratio to A 0.30; of which prefetch passes 0.02 us/item)`nmachine CPU load during the run: 4 % (all cores, GetSystemTimes)`n__EXIT__ 0`n"
    $saved = $GuardRuns; $script:GuardRuns = 5
    T 'guard' (($g -f '0.090') * 5) 'GO' 'checks ok 5/5'; T 'guard' (($g -f '0.180') * 5) 'NO-GO'
    T 'guard' (($g -f '0.090') * 3) 'NO DATA'
    T 'guard' ((($g -f '0.090') -replace '0\.290 us/item', '0.150 us/item') * 5) 'INVALID' 'not calibrated'
    T 'guard' ((($g -f '0.090') -replace 'during the run: 4 %', 'during the run: 22 %') * 5) 'INVALID' 'machine load 22 %'
    $script:GuardRuns = $saved
    $csv = @('vb,real_r0,real_r1,real_r2,real_r3,real_r4,probe_r0,probe_r1,probe_r2,probe_r3,probe_r4')
    for ($i = 0; $i -lt 64; $i++) { $f = $i % 2 -eq 0; $v = if ($f) { 0.47 } else { 0.84 }; $p = if ($f) { 0.010 } else { 0.030 }; $csv += ('vb{0:00},{1},{1},{1},{1},{1},{2},{2},{2},{2},{2}' -f $i, $v, $p) }
    $csv | Set-Content (Join-Path $tmp 'k1ppin.csv')
    T 'vbpin' "k1ppin byte compare: 0 mismatching bytes over the real-shader rows`n__EXIT__ 0" 'GO' 'stable over 5 rounds 100 %'
    $csv2 = $csv | ForEach-Object { $_ -replace '^(vb0[0-9]),0\.47,0\.47,0\.47', '$1,0.47,0.84,0.84' }; $csv2 | Set-Content (Join-Path $tmp 'k1ppin.csv')
    T 'vbpin' "k1ppin byte compare: 0 mismatching bytes over the real-shader rows`n__EXIT__ 0" 'NO-GO' 'stable over 5 rounds 92.2 %'
    T 'vbpin' "__EXIT__ 0" 'NO DATA' 'no byte-compare line'
    # one outlier VB at 1.50 ms among equal 0.47 ms ones: max - min made a 1.03 ms gap (GO); the class medians give 0
    $csv3 = @($csv[0]) + @(0..63 | ForEach-Object { '{0},{1},{1},{1},{1},{1},0.010,0.010,0.010,0.010,0.010' -f "vb$_", $(if ($_ -eq 5) { 1.50 } else { 0.47 }) })
    $csv3 | Set-Content (Join-Path $tmp 'k1ppin.csv')
    T 'vbpin' "k1ppin byte compare: 0 mismatching bytes over the real-shader rows`n__EXIT__ 0" 'NO-GO' '(gap 0)'
    Remove-Item (Join-Path $tmp 'k1ppin.csv'); T 'vbpin' "__EXIT__ 0" 'NO DATA'
    '{"ok": true, "why": ""}' | Set-Content (Join-Path $tmp 'status.json'); Set-Content (Join-Path $tmp 'gpumetrics.sqlite') 'x'
    T 'nsys-idle' "__EXIT__ 0" 'PASS'
    T 'copy' "copy fovea 1952x1928 RGBA16F   L2 flushed  28.7 MB  n=240  p10   20.0  p50   22.5  p90   25.0  max   30.0 us   2551 GB/s r+w at p50  `nRESULT VALID`n__EXIT__ 0" 'REPORT' 'p50 22.5 us'
    T 'copy' "RESULT INVALID (a result above the memory bandwidth or a wrong destination)`n__EXIT__ 4" 'FAIL'
    $ad = "display adapters (PCI): NVIDIA GeForce RTX 5090 [10DE]`n"
    $glr = "1: PASS f7 GlareHalfAlloc rig (hardware): objects at 640 / 20 / 10`n1: {0} f7 GlareHalfAlloc addressing (hardware): every sample of the 640 and 320 textures bit-identical`n"
    T 'glare' ($ad + ($glr -f 'PASS') + "1: 0 failure(s)`n__EXIT__ 0") 'PASS' '2 read, 0 FAIL'
    T 'glare' ($ad + ($glr -f 'FAIL') + "1: 1 failure(s)`n__EXIT__ 8") 'FAIL' '1 FAIL'
    T 'glare' ($ad + ($glr -f 'PASS') + "1: FAIL far depth: something else`n1: 1 failure(s)`n__EXIT__ 8") 'PASS' 'other: 1'
    # 20261208-0157: PASS lines with "fail" in them and the echoed failure list are not "other" failures
    T 'glare' ($ad + ($glr -f 'FAIL') + "1: PASS ovl cpu fail-safe: x`n1:      0 differ or fail`n1: 1 failure(s)`n1:   FAIL f7 GlareHalfAlloc addressing (hardware): every sample of the 640 and 320 textures bit-identical`n__EXIT__ 8") 'FAIL' '2 read, 1 FAIL'
    T 'glare' ($ad + "1: PASS f7 GlareHalfAlloc rig (WARP): objects at 640 / 20 / 10`n1: 0 failure(s)`n__EXIT__ 0") 'NO DATA' 'did not run'
    T 'glare' ("display adapters (PCI): Intel UHD [8086]; NVIDIA GeForce RTX 5090 [10DE]`n" + ($glr -f 'PASS') + "1: 0 failure(s)`n__EXIT__ 0") 'NO DATA' 'not proven'
    $fb = "=== base f7-vram-base`n1:      far depth pipeline on the hardware device (QV_FAR_HW)`n1: FAIL far depth: DCS's bindings identical across the hooked composite draw`n1: 1 failure(s)`n__EXIT__ 8`n"
    T 'fardepth' ($fb + ($fb -replace 'base f7-vram-base', 'engine f7-vram-engine')) 'PASS' 'pre-existing'
    T 'fardepth' (($fb -replace '1: FAIL.*', '1: 0 failure(s)') + ($fb -replace 'base f7-vram-base', 'engine f7-vram-engine')) 'FAIL' 'regression'
    # 20261208-0157: the base prints no hardware marker; its source line proves the path; lowercase "fail" is no FAIL line
    $fe = "=== engine f7-vram-engine`n1:      far depth pipeline on the hardware device (QV_FAR_HW)`n1: FAIL far depth copy point: x`n1:   FAIL far depth copy point: x`n__EXIT__ 8`n"
    T 'fardepth' ("hw source f7-vram-base: QV_FAR_HW read by the test source: yes`n=== base f7-vram-base`n1: PASS ovl cpu fail-safe: y`n1: 0 failure(s)`n__EXIT__ 0`n" + $fe) 'FAIL' 'base FAIL lines 0, a993353e FAIL lines 1'
    T 'fardepth' ("hw source f7-vram-base: QV_FAR_HW read by the test source: no (reads False, exe newer than source True)`n=== base f7-vram-base`n1: 0 failure(s)`n__EXIT__ 0`n" + $fe) 'NO DATA'
    T 'copy' "eye 5424x5356 RGBA8 sRGB (non-foveated, per eye) written, L2 flushed    116.5 MB  n=240  p10   143.9  p50   145.6  p90   150.2  max   153.0 us    1601 GB/s r+w at p50  ok`nRESULT VALID`n__EXIT__ 0" 'REPORT' '0.582 ms/frame (>= 0.4'
    T 'shadervar' "1: f7 shader variants: depth identical on the hardware device`n0 failure(s)`n__EXIT__ 0" 'REPORT'
    T 'contract' "  frame contract cost: 1.40 us per frame (on 1, off 1 TSC ticks; synthetic quad frame incl. the test's collect / locate); threshold for default on: 2 us`n__EXIT__ 0" 'GO' '1.4 us/frame'
    T 'contract' "  frame contract cost: 2.60 us per frame (x)`n__EXIT__ 0" 'NO-GO'
    T 'evictshare' "evictshare textures=3 1952x1928 array=2 opener=d3d11 nominal_mb=86.2`nstep=evict case=shared layer_mb=0.0 compositor_mb=86.2 board_mb=9000 layer_budget_mb=0.0 ms=0.300`ndone shared=1 private=1`n__EXIT__ 0" 'PASS' 'nominal 86.2 MB'
    T 'vramhog' "PASS warp 96`nPASS hw 64`n__EXIT__ 0" 'PASS' '2 checks'
    T 'vramhog' "PASS warp 96`nFAIL hw 64 seen 0`n__EXIT__ 1" 'FAIL'
  } finally { Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue }
  Write-Host "self-test: $fails failed"
  exit $(if ($fails) { 1 } else { 0 })
}

# ------------------------------------------------------------------ plan listing (dry run and refusal)
function Show-Plan {
  Write-Host ("{0} item(s), in order (lock own = this script holds quiet.lock as '{1}'; self = the runner takes it):" -f $sel.Count, $Owner)
  $i = 0
  foreach ($it in $sel) {
    $i++
    $missing = @($it.Needs | Where-Object { -not (Test-Path -LiteralPath $_) })
    Write-Host ("{0,2}. [{1}] {2}  (lock {3}, ~{4} min){5}" -f $i, $it.Id, $it.Name, $it.Lock, $it.Min, $(if ($missing) { "  MISSING: $($missing -join ', ')" } else { '' }))
    Write-Host ("      run: {0}" -f $it.Cmd)
    Write-Host ("      verdict: {0}" -f $it.Threshold)
  }
  Write-Host ("total ~{0} min of quiet PC (plus waits)" -f (($sel | Measure-Object -Property Min -Sum).Sum))
}
if (Test-Path -LiteralPath $Flag) {
  Write-Host "REFUSED: the pilot is using the PC ($Flag exists). Nothing run. It would run:"
  Show-Plan
  exit 2
}
if ($DryRun) {
  $why = @(Get-NotFree)
  Write-Host "DRY RUN (nothing started). Machine now: $(if ($why.Count) { $why -join '; ' } else { 'free' })."
  Show-Plan
  exit 0
}

# ------------------------------------------------------------------ run
$Out = Join-Path $PSScriptRoot ("backlog-{0}" -f (Get-Date -Format 'yyyyMMdd-HHmm'))
New-Item -ItemType Directory -Force $Out | Out-Null
$rows = [Collections.Generic.List[object]]::new()
$stopped = $null
$env:DCSC_LOCK_OWNER = $null
foreach ($it in $sel) {
  $log = Join-Path $Out "$($it.Id).log"; $dir = Join-Path $Out $it.Id; New-Item -ItemType Directory -Force $dir | Out-Null
  $t0 = Get-Date
  $row = [ordered]@{ Id = $it.Id; Name = $it.Name; Verdict = ''; Numbers = ''; Threshold = $it.Threshold; Minutes = 0; Log = $log; Load = '' }
  if ($stopped) { $row.Verdict = 'NOT RUN'; $row.Numbers = $stopped; $rows.Add([pscustomobject]$row); continue }
  $missing = @($it.Needs | Where-Object { -not (Test-Path -LiteralPath $_) })
  if ($missing) { $row.Verdict = 'NOT RUN'; $row.Numbers = "missing: $($missing -join ', ')"; $rows.Add([pscustomobject]$row); continue }
  $free = Wait-Free $it.Id
  if ($free -eq 'PILOT') { $stopped = 'the pilot-busy flag appeared: run stopped'; $row.Verdict = 'NOT RUN'; $row.Numbers = $stopped; $rows.Add([pscustomobject]$row); continue }
  if ($free -ne 'FREE') { $row.Verdict = 'NOT RUN'; $row.Numbers = $free; $rows.Add([pscustomobject]$row); continue }
  $locked = $false
  try {
    if ($it.Lock -eq 'own') {
      if (-not (Lock-Take $it.Id $it.Min)) { $row.Verdict = 'NOT RUN'; $row.Numbers = "lock taken by someone else: $(Get-LockLine)"; $rows.Add([pscustomobject]$row); continue }
      $locked = $true; $env:DCSC_LOCK_OWNER = $Owner
    }
    $row.Load = "$($script:LastLoad.Load)"
    "=== $($it.Id) start $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') lock=$($it.Lock) machine-load=$($script:LastLoad.Text) (gate < $MaxLoad %)" | Tee-Object -FilePath $log | Write-Host
    & $it.Run $dir 2>&1 | ForEach-Object { "$_" } | Tee-Object -FilePath $log -Append | Write-Host
    $after = Measure-Load
    $row.Load += " / $($after.Load)"
    "=== $($it.Id) end $(Get-Date -Format 'HH:mm:ss') load-after=$($after.Text) busy-after=[$((Get-Busy) -join ',')] pilotflag=$(Test-Path $Flag)" | Tee-Object -FilePath $log -Append | Write-Host
    $text = Get-Content -LiteralPath $log -Raw
    $code = ExitOf $text
    $res = & $it.Judge $text $code $dir
    $row.Verdict = $res.Verdict; $row.Numbers = $res.Numbers
  } catch {
    $row.Verdict = 'ERROR'; $row.Numbers = $_.Exception.Message
    "ERROR $($_.Exception.Message)" | Add-Content -LiteralPath $log
  } finally {
    if ($locked) { Lock-Release }
    $env:DCSC_LOCK_OWNER = $null
  }
  $row.Minutes = [Math]::Round(((Get-Date) - $t0).TotalMinutes, 1)
  $rows.Add([pscustomobject]$row)
  Write-Host ("{0,-8} {1}: {2}" -f $row.Verdict, $it.Id, $row.Numbers)
  if (Test-Path -LiteralPath $Flag) { $stopped = 'the pilot-busy flag appeared: run stopped' }
}

# ------------------------------------------------------------------ summary
$md = [Collections.Generic.List[string]]::new()
$md.Add("# PC-free backlog, $(Get-Date -Format 'yyyy-MM-dd HH:mm')")
$md.Add('')
$md.Add("Script: live\pc-free-backlog.ps1 (PLAN.md backlog). Folder: $Out. Machine checked free before every item (no DCS, no pilot flag, no foreign quiet.lock, no build/test/bench process, CPU load over $LoadSec s under $MaxLoad % and no python/pwsh process at >= $AgentCore % of a core).")
$md.Add('')
$md.Add('| # | Item | Verdict | Numbers | Threshold (PLAN / reviews) | CPU load % (start / after) | min |')
$md.Add('|---|---|---|---|---|---|---|')
$n = 0
foreach ($r in $rows) { $n++; $md.Add(("| {0} | {1} | **{2}** | {3} | {4} | {5} | {6} |" -f $n, $r.Name, $r.Verdict, ($r.Numbers -replace '\|', '/' -replace '\r?\n', ' '), ($r.Threshold -replace '\|', '/'), $(if ($r.Load) { $r.Load } else { '-' }), $r.Minutes)) }
$md.Add('')
$md.Add('Logs: one `<id>.log` per item in this folder; item outputs in `<id>\`.')
$md.Add('Follow-ups: when fardepth ran, remove the temp worktree .claude\worktrees\f7-vram-base by hand (git worktree remove; no junctions inside, check first).')
$summary = Join-Path $Out 'SUMMARY.md'
$md | Set-Content -LiteralPath $summary -Encoding utf8
Write-Host "summary: $summary"
$notRun = @($rows | Where-Object { $_.Verdict -in 'NOT RUN', 'ERROR' }).Count
exit $(if ($notRun) { 1 } else { 0 })
