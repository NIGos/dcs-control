#Requires -Version 7
# fly-bl-q10.ps1 (2026-12-13, written before any flight of it; not run): backlog queue Q10 (split filter, net effect, CPU-bound)
# plus, in the SAME start after the verdict blocks, Q27's two WPR captures (kernel-only samples, Main's pacer spin). Part of
# fly-backlog-queue.ps1. Built on fly-r12-lib.ps1 (called, not changed); the sfv arm is fly-r12-reopen.ps1's (r12 queue, 12-11)
# step for step: heavy_germany_f4.miz, FG off, DLSS 5 off, HoldPose, cum_heavy's [D3D] start keys (amendment A2), A/A 2 x 45 s
# at SplitFilter 1 (amendment A1), 24 x 40 s ABBA [D3D] SplitFilter 0 / 1 (off on on off on off off on, x3) = 12 pairs, the
# watchdog at block 3, key back to 1, tail suite (SrvSpanCount, JoinTailCount), "end". Read by readout_reopen.py --item sfilt
# (rule: its docstring, unchanged; registered 1116b6d27e36a6c2, now afcf83562b23c362 by the --repo default path only, r12
# commit 7d268840). Why a new script and not fly-r12-reopen.ps1: that one pins the release-manifest commit to bc02bccf
# (trial-r12) and also flies the sffg REPORT start, which Q10 does not need.
# PRE-FLIGHT NOTE (written 2026-12-13, before any flight; PREP-backlog.md, "Q10"): the package now has the context table guard
# (Q45, merged 12-12), so SplitFilter=0 keeps ChainFast / ShaderFast / the ECL watch and ON - OFF measures the filtering alone.
# This start is therefore read ON ITS OWN (its 12 pairs, the same rule); it is never pooled with the 12-11 pairs, which mixed
# those GPU levers in. No threshold, gate or window changes.
# Q27 tail (REPORT, after "end", so it cannot touch a verdict block): mark "etw dpcisr" + sidescript etwcap-sym.ps1 -Profile
# dpcisr 20 s, wait 45 s; mark "etw mainstacks" + etwcap-sym.ps1 -Profile mainstacks 30 s, wait 50 s (one kernel logger at a
# time, as block1\heavy.json). The shipped state (SplitFilter 1) is in effect. After DCS has closed: wpr-readout.ps1 -Run <round>
# -Repo <r12-integ> (kernel report = DPC / ISR ms per routine; main report = the render thread). Main's pacer spin share is
# read by hand: tools\etw\stacks.py main --tid <Main tid> (PREP-backlog.md, Q27). -NoWpr leaves the tail out.
#   pwsh -NoProfile -File fly-bl-q10.ps1 -Trial <package> -Commit <sha prefix> [-NoWpr] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$NoWpr,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'sfilt'                      # scenario name 'sfilt', arm 'sfv': readout_reopen.arm_dir looks for rig\sfilt_sfv_<stamp>_off
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = 'readout_reopen.py'
$ReaderSha = @('1116b6d27e36a6c2', 'afcf83562b23c362')   # registered; after the --repo default path change (7d268840)
$Etw = Join-Path $R12Repo 'tools\etw\etwcap.ps1'; $Stacks = Join-Path $R12Repo 'tools\etw\stacks.py'

# ---- the sfv arm (fly-r12-reopen.ps1 -Item sfilt, 12-11) --------------------------------------------------------------
$K = [pscustomobject]@{ section = 'D3D'; key = 'SplitFilter'; off = '0'; on = '1' }
$Pat = @('off', 'on', 'on', 'off', 'on', 'off', 'off', 'on')
function KS([string]$V) { Step 'engineini' @{ section = $K.section; set = [ordered]@{ $K.key = $V } } }
$st = @(Lead) + @(Step 'mark' @{ label = 'settle' }) + @(Step 'wait' @{ seconds = 20 }) + @(KS $K.on)
foreach ($q in 1, 2) { $st += Step 'mark' @{ label = "aa $q" }; $st += Step 'wait' @{ seconds = 45 } }
$cur = $K.on
for ($i = 1; $i -le 24; $i++) {
  $w = $Pat[($i - 1) % $Pat.Count]; $v = $(if ($w -eq 'on') { $K.on } else { $K.off })
  if ($v -ne $cur) { $st += KS $v; $cur = $v }
  $st += Step 'mark' @{ label = "block $i $w" }
  if ($i -eq 3) { $st += Step 'watchdog' @{ reader = "@@LIVE@@\$Reader"; item = $Item } }
  $st += Step 'wait' @{ seconds = 40 }
}
$st += KS $K.on; $st += Step 'wait' @{ seconds = 5 }
$st += Step 'mark' @{ label = 'tail suite' }; $st += Step 'suite' @{}; $st += Step 'waitsuite' @{ seconds = 180 }
$st += Step 'wait' @{ seconds = 5 }; $st += Step 'mark' @{ label = 'end' }
if (-not $NoWpr) {
  $st += Step 'mark' @{ label = 'etw dpcisr' }
  $st += Step 'sidescript' @{ script = '@@LIVE@@\etwcap-sym.ps1'; name = 'etw-wpr-dpcisr'; seconds = 20; args = [ordered]@{ Profile = 'dpcisr'; Repo = '@@REPO@@' } }
  $st += Step 'wait' @{ seconds = 45 }
  $st += Step 'mark' @{ label = 'etw mainstacks' }
  $st += Step 'sidescript' @{ script = '@@LIVE@@\etwcap-sym.ps1'; name = 'etw-wpr-mainstacks'; seconds = 30; args = [ordered]@{ Profile = 'mainstacks'; Repo = '@@REPO@@' } }
  $st += Step 'wait' @{ seconds = 50 }
  $st += Step 'mark' @{ label = 'etw end' }
}
$armObj = New-Arm 'sfv' $Heavy $st @{ frameGen = 'Off'; neuralRendering = $false } 40
$armObj | Add-Member -NotePropertyName fgMode -NotePropertyValue 'normal' -Force

$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }
  Suite = [ordered]@{ HoldPose = '1'; SrvSpanCount = '1'; JoinTailCount = '1'; BenchEngine = '0'; GpuPassTiming = '0'; FrameStartGap = '0' }
  D3D = [ordered]@{ SmallExactLogSec = '2' } }
foreach ($kv in ([ordered]@{ BillboardPack = '272'; BillboardPinAtCreation = '1'; BillboardPrefilterCache = '1'; BillboardVbSpread = '256'
      BillboardVbSpreadLogSec = '5'; BillboardVbSpreadTiming = '0'; SubmitThread = '0'; TreesByLimit = '0'; TreesByLimitDwellSec = '60'
      TreesByLimitGpuMs = '2.0'; TreesByLimitMarginMs = '1.0'; TreesByLimitPinnedGpuMs = '1.0'; TreesByLimitPinnedMarginMs = '0.5'
      TreesByLimitPinnedRtMs = '0.5'; TreesByLimitRenderPct = '85'; TreesByLimitRtMs = '1.0'; TreesByLimitSec = '10' }).GetEnumerator()) { $pre.D3D[$kv.Key] = $kv.Value }
$pre['RtMeasure'] = [ordered]@{ EmptySkip2 = '0'; LogSec = '5' }
$side = @('1 DCS start (sfv, heavy, ~28 min + the WPR tail ~2.5 min)', '[D3D] SplitFilter rewritten live in the developer ini (0 / 1), back to 1 at the end',
  'one test-suite run (SRV span and join tail counters, 5 s each; no engine A/B)', 'DLSS 5 off, frame generation off')
if (-not $NoWpr) { $side += 'after "end": two WPR captures (dpcisr 20 s, mainstacks 30 s; etwcap elevates itself), exported after DCS closes' }
$s = New-Scenario $Item ('Q10 split filter net effect (W3): [D3D] SplitFilter live 0 / 1, heavy_germany_f4, FG off, DLSS 5 off, A/A 2 x 45 s at 1 + 24 x 40 s = 12 ABBA pairs, frame interval, CPU share >= 0.60; GO / PASS / KILL as MEASUREMENTS line 25; the tail suite (R3 SRV span, R15 join tail) REPORT. Read alone (context table guard in the package: the filter alone), never pooled with 12-11. Criteria: readout_reopen.py docstring.' + $(if (-not $NoWpr) { ' Q27 tail after "end" (REPORT): WPR dpcisr + mainstacks.' } else { '' })) `
  'Scenes other than the heavy mission; the per-op split (SplitFilterOps) of the filter (Q43); GPU time.' @($armObj) $pre $side 'normal'

Write-Host "== pre-flight bl-q10 (sfv$(if (-not $NoWpr) { ' + Q27 WPR tail' }); trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('SplitFilter', 'context table guard')
# the suite keys are ini key names, stored UTF-16 in the payload (Test-Trial looks for Latin-1 only)
if (Test-Path -LiteralPath $t.Payload) {
  $pb = [IO.File]::ReadAllBytes($t.Payload); $hay = [Text.Encoding]::Latin1.GetString($pb)
  foreach ($k in 'SrvSpanCount', 'JoinTailCount') {
    $hit = $hay.Contains([Text.Encoding]::Latin1.GetString([Text.Encoding]::Unicode.GetBytes($k)), [StringComparison]::Ordinal) -or $hay.Contains($k, [StringComparison]::Ordinal)
    Row "payload key '$k' (UTF-16 or ASCII)" $(if ($hit) { 'OK' } else { 'FAIL' }) 'the tail suite key: without it the package is too old for this part'
  }
}
$extra = [ordered]@{ 'heavy mission' = $Heavy; 'trial DcsVr.Core.dll (suite step)' = (Join-Path $Trial 'files\DcsVr.Core.dll') }
if (-not $NoWpr) { $extra['live\etwcap-sym.ps1'] = (Join-Path $Live 'etwcap-sym.ps1'); $extra['r12 tools\etw\etwcap.ps1'] = $Etw; $extra['r12 tools\etw\stacks.py'] = $Stacks; $extra['live\wpr-readout.ps1'] = (Join-Path $Live 'wpr-readout.ps1'); $extra['live\stacks_xb.py'] = (Join-Path $Live 'stacks_xb.py') }
Test-Tools $extra @($Reader, 'readout_refly.py', 'capcheck.py') $(if ($NoWpr) { @('engineini', 'suite', 'waitsuite') } else { @('engineini', 'suite', 'waitsuite', 'sidescript') })
$rs = Sha (Join-Path $Live $Reader)
Row "reader sha16 ($Reader)" $(if ($rs.Substring(0, 16) -in $ReaderSha) { 'OK' } else { 'FAIL' }) "$($rs.Substring(0, 16)) (registered 1116b6d27e36a6c2; afcf83562b23c362 after the --repo default path, r12 7d268840)"
$nb = @($st | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ (on|off)$' }).Count
Row 'blocks' $(if ($nb -eq 24) { 'OK' } else { 'FAIL' }) "$nb blocks of 40 s (12 pairs)"
$endAt = [Array]::IndexOf(@($st | ForEach-Object { if ($_.do -eq 'mark') { $_.label } else { '' } }), 'end')
$firstSide = [Array]::IndexOf(@($st | ForEach-Object { $_.do }), 'sidescript')
Row 'WPR only after "end"' $(if ($NoWpr -or ($firstSide -gt $endAt -and $endAt -ge 0)) { 'OK' } else { 'FAIL' }) $(if ($NoWpr) { '-NoWpr' } else { "end at step $endAt, first sidescript at $firstSide" })
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @((Join-Path $Live $Reader), '--run', '@@ROUND@@', '--item', 'sfilt', '--repo', $R12Repo, '--heavy-mission', (Split-Path $Heavy -Leaf))
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra 'readout-reopen-sfilt.json' -DryRun:$DryRun
if (-not $DryRun -and -not $NoWpr) {
  $lj = Join-Path $Live "$Item\last-$Item.json"
  $round = $(if (Test-Path -LiteralPath $lj) { [string](Get-Content -LiteralPath $lj -Raw | ConvertFrom-Json).round })
  $w = 'NO DATA (no round)'
  if ($round -and (Test-Path -LiteralPath $round)) {
    $caps = @(Get-ChildItem -LiteralPath $round -Recurse -Directory -Filter 'etw-wpr-*' -ErrorAction SilentlyContinue)
    if ($caps.Count) {
      & pwsh -NoProfile -File (Join-Path $Live 'wpr-readout.ps1') -Run $round -Repo $R12Repo *>&1 | Out-Host
      $sum = Join-Path $round 'readout\wpr-summary.md'
      $w = $(if (Test-Path -LiteralPath $sum) { "CAPTURED ($($caps.Count) capture folder(s); $sum; Main pacer share by hand)" } else { "NO DATA (wpr-readout wrote no summary; $($caps.Count) capture folder(s))" })
    } else { $w = 'NO DATA (no etw-wpr-* folder: the tail did not run, e.g. the watchdog stopped the start)' }
  }
  New-Item -ItemType Directory -Force (Join-Path $Live 'q27wpr') | Out-Null
  [IO.File]::WriteAllText((Join-Path $Live 'q27wpr\last-q27wpr.json'), ([ordered]@{ item = 'q27wpr'; round = $round; verdict = $w; at = (Get-Date).ToString('s') } | ConvertTo-Json), $Utf8)
  Write-Host "REPORT q27wpr: $w"
}
exit $rc
