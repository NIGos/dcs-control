#Requires -Version 7
# fly-bl-q7.ps1 (2026-12-13, written before any flight of it; not run): backlog queue Q7, vbgate vg_cpu (also the FG-off read
# of trees by limiter), as flown 12-12 on cand-r12d (round 20261212-0702, INVALID: 168 of 169 billboard VBs pinned, 1 fell
# back on the per-create time budget kBudgetMs, so the rule ran on the unpinned cost set and the watchdog stopped the arm at
# block 2, as pre-registered). Part of fly-backlog-queue.ps1. A thin wrapper (nothing changed in the runner): run-vbgate-cpu10.ps1
# -Trial <package> -Repo <r12-integ> (planVBGATE_cpu10.json, vbgate\vbgate_cpu10.json: heavy, FG off, DLSS 5 off, A/A 2 x 55 s,
# 20 x 60 s ABBA [D3D] TreesByLimit 0 / 1 = 10 pairs; readout_vbgate.py, rule af46518b939b4b9b, now c7b841737580af38 by the
# --repo default path only, r12 commit 7d268840). The 12-12 cause is load timing (the 2 ms budget per VB at creation), so a
# re-fly is a fresh draw; if the set comes out unpinned again the watchdog stops the start at block 2 (~10 min lost, INVALID,
# never a NO-GO). What this wrapper adds: the release manifest's commit must start with -Commit, and the reader's sha16 is checked.
#   pwsh -NoProfile -File fly-bl-q7.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ'
$fails = 0
$man = Join-Path $Trial 'release-manifest.json'; $mc = ''
if (Test-Path -LiteralPath $man) { $mc = [string](Get-Content -LiteralPath $man -Raw | ConvertFrom-Json).commit }
if ($mc.StartsWith($Commit)) { Write-Host "OK    release manifest: commit $mc (want $Commit)" } else { Write-Host "FAIL  release manifest: commit '$mc' (want $Commit)"; $fails++ }
$rs = (Get-FileHash -LiteralPath (Join-Path $Live 'readout_vbgate.py') -Algorithm SHA256).Hash.ToLowerInvariant().Substring(0, 16)
# amendment 2026-12-14 (Q7 VOID 20261214-0714, start-up race): 8dd012e4702bd4cd = the watchdog's vb pin start-hook check
# (INVALID at "settle" when the hook line says coverage is lost; no criterion or verdict change), plus a watchdog step after
# "settle" in vbgate\vbgate_cpu10.json (backup .bak-2026-12-14) and run-vbgate-cpu10.ps1 accepting two watchdog steps.
if ($rs -in 'af46518b939b4b9b', 'c7b841737580af38', '8dd012e4702bd4cd') { Write-Host "OK    reader sha16 readout_vbgate.py: $rs" } else { Write-Host "FAIL  reader sha16 readout_vbgate.py: $rs (registered af46518b939b4b9b / c7b841737580af38 / 8dd012e4702bd4cd)"; $fails++ }
$a = @('-NoProfile', '-File', (Join-Path $Live 'run-vbgate-cpu10.ps1'), '-Trial', $Trial, '-Repo', $Repo)
if ($PreflightOnly) { $a += '-PreflightOnly' } elseif ($DryRun) { $a += '-DryRun' }
if ($Force) { $a += '-Force' }
if ($fails -and -not $PreflightOnly -and -not $Force -and -not $DryRun) {
  & pwsh @($a + '-PreflightOnly') *>&1 | Out-Host
  Write-Host "pre-flight: FAIL $fails (wrapper checks) - not flying"; exit 2
}
$last = $null
& pwsh @a *>&1 | ForEach-Object { $s = [string]$_; if ($s -match '^pre-flight: FAIL (\d+)') { $last = $s }; Write-Host $s }
$rc = $LASTEXITCODE
if ($fails) { Write-Host "pre-flight: FAIL $fails more (wrapper checks: manifest / reader sha)"; if ($PreflightOnly) { exit 2 } }
exit $rc
