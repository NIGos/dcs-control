#Requires -Version 7
# The whole live session in order (method audit 2026-12-09; RUNNER_PLAN.md has the reasons, minutes and criteria).
#   pwsh -NoProfile -File run-session.ps1 -TrialR9 <trial-r9 folder> -TrialR5 <round 5 'trial' folder> -HeavyMission <heavy .miz>
#        [-Part A|L|B|C|D|All] [-LrpPayload <research DcsQvCullPayload.dll>] [-PreflightOnly] [-DryRun] [-WithOptional] [-Force] [-NoPimax]
# Parts (each about an hour; the order is the method audit's: the lab start and the cumulative A/B first, the cheap items last):
#   A  factorial (lab) + block 5 submit + k2trees                  r9   ~38.8 + 24.8 + 22 min
#   L  lrp: left+right periphery one-pass ceiling ([Views] LrPeriphery, research payload of perf/f9-lr-periphery)  r9 ~31 min
#   B  block 5 cum_ramp + cum_move + g13b                          r9   ~56 min
#   C  block 3 a2slots (C B B C), fardepth, trim2                  r9   ~73 min
#   D  block 4 stereonr + fsr (r9), then issue34 cap first (r5)    ~41 + ~30 min
# r9c (2026-12-09, pilot: no long flight that ends with no result):
#   SMOKE first: one ~9 min DCS start of the r9 package (gen-smoke.ps1 / readout_smoke.py) switches every live key of the READY
#   items of parts A, B, C once and checks each engagement proof, FLY, fps, cadence, logs, pass table, capture. SMOKE FAIL stops the
#   session with the list (-NoSmoke skips it when it passed earlier today on the same trial). Parts L (research payload) and D
#   (stereo profile; r5 trial) are covered by their watchdogs in their first minutes.
#   WATCHDOG in every start (add-watchdog.ps1 at fill time; the rig's 'watchdog' action): after the A/A or the first ABBA pair the
#   item's reader runs with --early on the logs so far; ABORT closes DCS, marks the start INVALID (watchdog: reason) and the
#   playlist / session goes on with the next item. A read-out verdict never stops the session; a pre-flight FAIL skips its item
#   (block 5) or part, a rig failure (no round, machine not restored) stops it.
# Between parts: wpr-readout.ps1 on the newest round (DCS closed). Pimax: screen saver Off before, 180 after, client closed at the end.
# Every runner does its own pre-flight (ancestry of each fix, key strings in the payload, mission, rig features): a FAIL stops that part.
# Placeholders: block5-keys.json (live key names from the dev agents) -> gen-block5.ps1 -> then run. An unknown key FAILs the pre-flight.
param([Parameter(Mandatory)][string]$TrialR9, [string]$TrialR5 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial', [Parameter(Mandatory)][string]$HeavyMission,
  [ValidateSet('A', 'L', 'B', 'C', 'D', 'All')][string]$Part = 'All', [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-integ',
  [string]$LrpPayload = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-lr-periphery\artifacts\native\dcsqvcull-dev\DcsQvCullPayload.dll',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$WithOptional, [switch]$Force, [switch]$NoPimax, [switch]$NoSmoke)
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot; $Main = 'E:\Storage\Code Projects\DCSControl'
$runs = Join-Path $Main 'artifacts\motion-study\fg-diag\runs'
$common = @(); foreach ($s in 'PreflightOnly', 'DryRun', 'Force') { if ((Get-Variable $s).Value) { $common += "-$s" } }
$ctl = Join-Path $Main 'tools\runtime-probe\bin\pimax_ctl.exe'
# smoke 2026-12-09: rounds of one minute are <stamp>, <stamp>-2 ... (go-fgdiag.ps1): newest = the last written steps-agent.log,
# not the name (a dry round never counts for a real session)
function Newest-Round {
  Get-ChildItem $runs -Directory | Where-Object { $_.Name -match '^\d{8}-\d{4}' -and ($DryRun -or $_.Name -notmatch '-dry$') } |
    Sort-Object { $l = Join-Path $_.FullName 'steps-agent.log'; if (Test-Path -LiteralPath $l) { (Get-Item -LiteralPath $l).LastWriteTime } else { $_.CreationTime } } -Descending |
    Select-Object -First 1
}
function Step-Run([string]$What, [scriptblock]$Do) {
  Write-Host "`n=== $What ($(Get-Date -Format HH:mm)) ===" -ForegroundColor Cyan
  & $Do
  if ($LASTEXITCODE -and $LASTEXITCODE -ne 0) { Write-Host "$What exited ${LASTEXITCODE}: part stops" -ForegroundColor Red; throw "$What failed ($LASTEXITCODE)" }
  if (-not ($PreflightOnly -or $DryRun)) { $r = Newest-Round; if ($r -and (Get-ChildItem -LiteralPath $r.FullName -Recurse -Directory -Filter 'etw-wpr-*' -ErrorAction SilentlyContinue)) { & pwsh -NoProfile -File (Join-Path $Live 'wpr-readout.ps1') -Run $r.FullName -Repo $Repo } }
}
if (-not $NoPimax -and -not ($PreflightOnly -or $DryRun) -and (Test-Path -LiteralPath $ctl)) { & $ctl set runtime_screen_off_timeout_second 0 | Out-Host }
try {
  if (-not $NoSmoke -and $Part -in 'A', 'B', 'C', 'D', 'All') {
    Write-Host "`n=== SMOKE r9 package ($(Get-Date -Format HH:mm)) ===" -ForegroundColor Cyan
    $smokeStart = Get-Date      # rev4 (review 3 item 6): only a readout-smoke.md written after this moment is this smoke's
    & pwsh -NoProfile -File (Join-Path $Live 'run-block1.ps1') -Trial $TrialR9 -Block smoke -Repo $Repo @common
    $sc = $LASTEXITCODE
    if ($sc) {
      $r = Newest-Round; $md = $(if ($r) { Join-Path $r.FullName 'readout-smoke.md' })
      # rev3 (review 2 item 6): the FAIL and NOT RESOLVED rows, and the verdict line of the .md (SMOKE FAIL / SMOKE NOT RESOLVED)
      $verdict = 'SMOKE FAIL'; $why = '(no readout-smoke.md: pre-flight FAIL or no round; see above)'
      if ($md -and (Test-Path -LiteralPath $md) -and (Get-Item -LiteralPath $md).LastWriteTime -lt $smokeStart) {
        $why = "(the newest readout-smoke.md, $md, was written $((Get-Item -LiteralPath $md).LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss')), before this smoke step started at $($smokeStart.ToString('HH:mm:ss')): not this smoke's read-out; pre-flight FAIL or no round, see above)"
      } elseif ($md -and (Test-Path -LiteralPath $md)) {
        $lines = Get-Content -LiteralPath $md
        $v = $lines | Where-Object { $_ -match '^\*\*SMOKE ' } | Select-Object -First 1
        if ($v) { $verdict = ($v -replace '^\*\*(SMOKE [A-Z ]+?)\*\*.*$', '$1') }
        $why = (@($v) + @($lines | Where-Object { $_ -match '^\| \w+ \| (FAIL|NOT RESOLVED) \|' })) -join "`n"
        if ($verdict -eq 'SMOKE PASS') { $verdict = 'SMOKE FAIL'; $why = "rig exit $sc (the read-out $md says SMOKE PASS; the rig's nonzero exit stops the session)" }
      }
      Write-Host "$verdict (exit $sc): the session stops before any measurement`n$why" -ForegroundColor Red
      throw "smoke failed ($sc)"
    }
    Write-Host 'SMOKE PASS' -ForegroundColor Green
  }
  if ($Part -in 'A', 'All') {
    Step-Run 'A1 factorial (lab, one start)' { & pwsh -NoProfile -File (Join-Path $Live 'run-block1.ps1') -Trial $TrialR9 -Block factorial -Repo $Repo -HeavyMission $HeavyMission @common }
    Step-Run 'A2 block 5 submit, k2trees' { & pwsh -NoProfile -File (Join-Path $Live 'run-block5.ps1') -Trial $TrialR9 -Repo $Repo -HeavyMission $HeavyMission -Only 'submit,k2trees' @common }
  }
  if ($Part -in 'L', 'All') { Step-Run 'L lrp (left+right periphery ceiling, research payload)' { & pwsh -NoProfile -File (Join-Path $Live 'run-lrp.ps1') -Trial $TrialR9 -Payload $LrpPayload -Repo $Repo @common } }
  if ($Part -in 'B', 'All') { Step-Run 'B block 5 cum_ramp, cum_move, g13b' { & pwsh -NoProfile -File (Join-Path $Live 'run-block5.ps1') -Trial $TrialR9 -Repo $Repo -HeavyMission $HeavyMission -Only 'cum_ramp,cum_move,g13b' @common } }
  if ($Part -in 'C', 'All') { Step-Run 'C block 3 a2slots, fardepth, trim2' { & pwsh -NoProfile -File (Join-Path $Live 'run-block3.ps1') -Trial $TrialR9 -Repo $Repo -HeavyMission $HeavyMission @common } }
  if ($Part -in 'D', 'All') {
    $o4 = @(); if ($WithOptional) { $o4 += '-WithOptional' }
    Step-Run 'D1 block 4 stereonr, fsr (r9)' { & pwsh -NoProfile -File (Join-Path $Live 'run-block4.ps1') -Trial $TrialR9 -Repo $Repo -Only 'stereonr,fsr' @o4 @common }
    Step-Run 'D2 block 4 issue34 (r5: no fix A)' { & pwsh -NoProfile -File (Join-Path $Live 'run-block4.ps1') -Trial $TrialR5 -Repo $Repo -Only issue34 @o4 @common }
  }
} finally {
  if (-not $NoPimax -and -not ($PreflightOnly -or $DryRun)) {
    if (Test-Path -LiteralPath $ctl) { & $ctl set runtime_screen_off_timeout_second 180 | Out-Host }
    Get-Process PimaxClient -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue   # headset off when idle
  }
}
Write-Host "`nread-outs: <round>\readout-<block>.md (readout_block*.py), <round>\readout\wpr-summary.md. Verdicts: RUNNER_PLAN.md." -ForegroundColor Green
