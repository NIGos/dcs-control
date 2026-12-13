#Requires -Version 7
# fly-r10-queue.ps1 (2026-12-10, from fly-r9-refly.ps1; that one is not changed): the remaining r10 flights on DCS 2.9.33.31054,
# one after the other, trial-r10 (r10/integ c1ab305e) and Repo = the r10-integ worktree:
#   1 verify   fly-r10-verify.ps1   ~9.5 min  r10 hooks live on 2.9.33 (readout_verify2933.py). NOT PASS -> the queue stops.
#   2 fdref    fly-r10-fdref.ps1    ~9 min    the Far depth mask-off reference (fdpair against runs\20261209-1708)
#   3 fsr      fly-r10-fsr.ps1      ~20 min   fsr + edgepark (block 4 -Only fsr)
#   4 a2       fly-r10-a2.ps1       ~8 + 43   a2scout, a2slots only on its GO (run-block3's gate)
#   5 i34q     fly-r10-i34q.ps1     ~26 min   OPTIONAL (-WithIssue34): issue34 Quad on the r5 trial
#   6 vbgate   fly-r10-vbgate.ps1   ~65 min   run-vbgate.ps1 (3 starts)
#   7 submit   fly-r10-submit.ps1   ~25 min   block 5 submit
#   8 cum      fly-r10-cum.ps1      ~41 min   block 5 cum_ramp, cum_move
#   pwsh -NoProfile -File fly-r10-queue.ps1 [-WithIssue34] [-From <part>] [-ListOnly] [-Log <file>]
# -From <part> starts at that part (verify is still required: an earlier PASS of today's verify, verify2933\last-verify2933.json,
# is accepted when -From skips it). Every line goes to the log with Out-File -Append; nothing to stdout.
param([switch]$WithIssue34, [ValidateSet('verify', 'fdref', 'fsr', 'a2', 'i34q', 'vbgate', 'submit', 'cum')][string]$From = 'verify',
  [switch]$ListOnly, [string]$Log)
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
if (-not $Log) { $Log = Join-Path $Live 'session-2026-12-10-r10.log' }
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8 }
$began = Get-Date
$parts = @('verify', 'fdref', 'fsr', 'a2') + $(if ($WithIssue34) { @('i34q') }) + @('vbgate', 'submit', 'cum')
$parts = @($parts | Select-Object -Skip ([Array]::IndexOf($parts, $From)))
L "=== $(Get-Date -Format HH:mm:ss) r10 queue start: $($parts -join ', ')$(if ($ListOnly) { ' (LIST ONLY: nothing flies)' })"
foreach ($p in $parts) {
  if ($p -ne 'verify' -and -not $ListOnly) {
    # every flight after verify needs a verify PASS: of this queue, or (with -From) of today
    $lj = Join-Path $Live 'verify2933\last-verify2933.json'
    $v = $null; $at = $null
    if (Test-Path -LiteralPath $lj) { try { $j = Get-Content -LiteralPath $lj -Raw | ConvertFrom-Json; $v = [string]$j.verdict; $at = [datetime]$j.at } catch { } }
    $since = $(if ($From -eq 'verify') { $began } else { (Get-Date).Date })
    if ($v -ne 'PASS' -or -not $at -or $at -lt $since) {
      L "=== $(Get-Date -Format HH:mm:ss) r10 queue STOPPED before $p`: verify verdict '$(if ($v) { $v } else { 'none' })'$(if ($at) { " at $($at.ToString('s'))" }) (needs PASS since $($since.ToString('s')))"
      L 'R10 QUEUE STOPPED'
      exit 2
    }
  }
  $f = Join-Path $Live "fly-r10-$p.ps1"
  $a = @('-NoProfile', '-File', $f)
  if ($p -in 'verify', 'fdref') {
    # the runners themselves: their output goes to the log here; -ListOnly = their pre-flight only (copies nothing)
    if ($ListOnly) { $a += '-PreflightOnly' }
    L "=== $(Get-Date -Format HH:mm:ss) part $p start: pwsh $($a -join ' ')"
    & pwsh @a *>&1 | ForEach-Object { L ([string]$_) }
    L "=== $(Get-Date -Format HH:mm:ss) part $p exit $LASTEXITCODE"
  } else {
    $a += @('-Log', $Log); if ($ListOnly) { $a += '-ListOnly' }
    L "=== $(Get-Date -Format HH:mm:ss) part $p via $f"
    & pwsh @a *>&1 | ForEach-Object { L ([string]$_) }
  }
}
L 'R10 QUEUE DONE'
exit 0
