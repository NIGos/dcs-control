#Requires -Version 7
# fly-r12-sfiltgpu.ps1 (2026-12-11, written before any flight): queue Q43, "Split filter in the GPU-limited regime and by op
# family", exactly as pre-registered in readout_sfiltgpu.py's docstring (and MEASUREMENTS.md, "GPU-limited regime"). ONE start
# per call, heavy_germany_f4.miz, F2 15 s / F1 10 s lead, HoldPose, the start keys of block5\cum_heavy.json, [Governor]
# Enabled 0, [D3D] SplitFilter 1 / SplitFilterOps 0x4ff at load. Keys are written live in the developer ini (one engineini
# step per switch, both split filter keys in it).
#   -Arm sgx   exactness on 2.9.33 + per-op counters (~10 min): the pilot's FG regime and resolution (the capture layer has
#              pixels only in a D3D12 bridge session); [Suite] SplitFilterVerify 1; verify suite 1 (0x4ff); Pause; captures
#              F, F, C, F, OFF; unpause; ops 0x7ff and verify suite 2 (blend / depth, REPORT); ops 0x4ff; "end".
#   -Arm sgv   the verdict (~24 min): FG off, DLSS 5 off, foveated DLSS off, uncapped, the resolution rung; A/A 2 x 45 s at F;
#              24 x 40 s ABBA (off on on off on off off on, x3) [D3D] SplitFilter 0 / 1 (ops stay 0x4ff); 1; "end".
#   -Arm sgf   couplings vs filtering (~28 min): as sgv, 32 x 40 s "off c c f f c c off" x4 (C = 0x480, F = 0x4ff).
#   -Arm sgs   families (~28 min, only when sgf's read-out says "sgs OWED"): 32 x 40 s "c s s c c t t c" x4 (S = 0x48f,
#              T = 0x4f0).
#   -Rung 1|2|3  the resolution ladder (sgv / sgf / sgs): Quad Views focus scale 1.50 / 1.75 / 1.75 + peripheral 0.30. Start
#              at 1; only a start INVALID by "not GPU-limited" moves the next start of the same arm one rung up.
#   -Payload <dll> (2026-12-12 evening): a payload in place of the package's, e.g. r12/integ's build with the context table
#              guard (Q45 PASS) on a package built before it (cand-r12d): without the guard SplitFilter=0 also drops the
#              ChainFast / ShaderFast re-arm, and F vs OFF mixes them in.
#   -Scene census|heavy (2026-12-12 evening, after rounds 0816 / 0825 / 0840 and before any flight with it; the verdict
#              rule is unchanged): the mission. heavy_germany_f4 stayed CPU-bound (at "rungs 1 and 2", which changed nothing: see $rungs; render thread 97 % busy,
#              GPU share 0.00-0.01 of the A/A seconds), so the regime gate could never pass there; census_f4_germany_f2
#              (the 12-06 flat A/B's mission) gave GPU-limited perf lines at focus 1.125 already (round 20261212-0628:
#              46 GPU, 94 mixed, 16 CPU). Default census; the regime gate still decides each start.
#   pwsh -NoProfile -File fly-r12-sfiltgpu.ps1 -Arm sgx|sgv|sgf|sgs [-Rung 1] -Trial <package> -Commit <sha prefix>
#        [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][ValidateSet('sgx', 'sgv', 'sgf', 'sgs')][string]$Arm, [ValidateSet(1, 2, 3)][int]$Rung = 1, [ValidateSet('heavy', 'census')][string]$Scene = 'census', [string]$Payload = '',
  [Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$Scene_ = $(if ($Scene -eq 'heavy') { $Heavy } else { $Ramp })
$R12Commit = $Commit
$Item = 'sfiltgpu'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = 'readout_sfiltgpu.py'

# the arm words (readout_sfiltgpu.py MASK); OFF writes SplitFilter 0 and keeps the ops it had
$Mask = @{ f = '0x4ff'; c = '0x480'; s = '0x48f'; t = '0x4f0'; on = '0x4ff' }
$script:key = '1'; $script:ops = '0x4ff'
function Sw([string]$W) {
  $nk = $(if ($W -eq 'off') { '0' } else { '1' }); $no = $(if ($W -eq 'off') { $script:ops } else { $Mask[$W] })
  $set = @{}
  if ($nk -ne $script:key) { $set['SplitFilter'] = $nk }
  if ($no -ne $script:ops) { $set['SplitFilterOps'] = $no }
  $script:key = $nk; $script:ops = $no
  if ($set.Count) { KeyStep 'D3D' $set }
}
# 2026-12-16: the rungs were profile keys (quadFocusScale, peripheralScale), which do nothing while the profile takes its focus area from Pimax Play: every start
# before this date flew the pilot's own resolution. Now they are written into the run's own copy of Quad Views' settings.cfg.
$rungs = @{ 1 = [ordered]@{ focus_multiplier = '1.5' }; 2 = [ordered]@{ focus_multiplier = '1.75' }; 3 = [ordered]@{ focus_multiplier = '1.75'; peripheral_multiplier = '0.30' } }

$st = @(Lead) + @(Mark 'settle' 20)
if ($Arm -eq 'sgx') {
  $cap = { param($tag) (Step 'mark' @{ label = $tag }), (Step 'capture' @{ frames = 4; budget_mb = 800; scale = 2; tag = $tag }), (Step 'wait' @{ seconds = 10 }) }
  $st += Step 'mark' @{ label = 'verify suite 1' }
  $st += Step 'suite' @{}
  $st += Step 'waitsuite' @{ seconds = 180 }
  $st += Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" }
  $st += Step 'mark' @{ label = 'pause' }
  $st += Step 'key' @{ vk = 19 }                    # VK_PAUSE: DCS pauses the simulation, rendering goes on
  $st += Step 'wait' @{ seconds = 10 }
  $st += & $cap 'img_f_a'
  $st += & $cap 'img_f_b'
  $st += @(Sw 'c') + @(Step 'wait' @{ seconds = 10 }); $st += & $cap 'img_c'
  $st += @(Sw 'f') + @(Step 'wait' @{ seconds = 10 }); $st += & $cap 'img_f_c'
  $st += @(Sw 'off') + @(Step 'wait' @{ seconds = 10 }); $st += & $cap 'img_off'
  $st += @(Sw 'f') + @(Step 'wait' @{ seconds = 5 })
  $st += Step 'key' @{ vk = 19 }
  $st += @(Mark 'unpause' 10)
  $st += KeyStep 'D3D' @{ SplitFilterOps = '0x7ff' }; $st += Step 'wait' @{ seconds = 5 }
  $st += Step 'mark' @{ label = 'verify suite 2' }
  $st += Step 'suite' @{}
  $st += Step 'waitsuite' @{ seconds = 180 }
  $st += KeyStep 'D3D' @{ SplitFilterOps = '0x4ff' }
  $st += Step 'mark' @{ label = 'end' }
  $prof = @{}
} else {
  $st += @(Mark 'aa 1' 45) + @(Mark 'aa 2' 45)
  $pat = @{ sgv = @('off', 'on', 'on', 'off', 'on', 'off', 'off', 'on'); sgf = @('off', 'c', 'c', 'f', 'f', 'c', 'c', 'off'); sgs = @('c', 's', 's', 'c', 'c', 't', 't', 'c') }[$Arm]
  $nrep = $(if ($Arm -eq 'sgv') { 3 } else { 4 })
  $k = 0
  for ($r = 0; $r -lt $nrep; $r++) {
    foreach ($w in $pat) {
      $k++
      $st += @(Sw $w)
      $st += Step 'mark' @{ label = "block $k $w" }
      if ($k -eq 3) { $st += Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" } }
      $st += Step 'wait' @{ seconds = 40 }
    }
  }
  $st += @(Sw 'f') + @(Step 'mark' @{ label = 'end' })
  $prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false }
}
$armObj = New-Arm $Arm $Scene_ $st $prof $(if ($Arm -eq 'sgx') { 400 } else { 60 })
if ($Arm -ne 'sgx') { $armObj | Add-Member -NotePropertyName quadviews -NotePropertyValue ([pscustomobject]$rungs[[int]$Rung]) -Force }
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$d3d['SplitFilter'] = '1'; $d3d['SplitFilterOps'] = '0x4ff'
$suite = [ordered]@{ HoldPose = '1'; BenchEngine = '0'; GpuPassTiming = '0'; FrameStartGap = '0'; SrvSpanCount = '0'; BenchSplitFilter = '0'
  SplitFilterVerify = $(if ($Arm -eq 'sgx') { '1' } else { '0' }) }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = $suite; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure }
$what = @{ sgx = 'Q43 sgx: SplitFilterVerify 0x4ff (0 mismatches) + GPU image byte compare F / F / C / F / OFF paused + verify 0x7ff (REPORT); pilot FG regime'
  sgv = "Q43 sgv: GPU-limited (rung $Rung), FG off, A/A 2 x 45 s at F + 24 x 40 s ABBA [D3D] SplitFilter 0 / 1 = 12 pairs; frame interval"
  sgf = "Q43 sgf: GPU-limited (rung $Rung), FG off, A/A + 32 x 40 s, contrasts C-OFF and F-C (SplitFilterOps 0x480 / 0x4ff); frame interval and DCS GPU busy"
  sgs = "Q43 sgs: GPU-limited (rung $Rung), FG off, A/A + 32 x 40 s, contrasts S-C and T-C (SplitFilterOps 0x48f / 0x4f0 / 0x480)" }[$Arm]
$mins = @{ sgx = 10; sgv = 24; sgf = 28; sgs = 28 }[$Arm]
$side = @("1 DCS start (~$mins min)", 'keys rewritten live in the developer ini', '[Governor] Enabled 0 for this start')
if ($Arm -eq 'sgx') { $side += @('two test-suite runs (split filter verify)', 'DCS paused (Pause key) for the captures', 'pixel captures in the rig tap folder') }
else { $side += @('FG off, DLSS 5 off', "Quad Views focus scale raised (rung $Rung) for this start only") }
$s = New-Scenario $Item "$what; pre-registered in readout_sfiltgpu.py's docstring." `
  $(if ($Arm -eq 'sgx') { 'Frame time (not measured here); the regime of the verdict.' } else { "The pilot's resolution and FG regime (resolution forced up to make the GPU the limit)." }) @($armObj) $pre $side 'normal'
if ($Arm -ne 'sgx') {
  foreach ($kv in $prof.GetEnumerator()) { $s.profileOverrides | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }
}

Write-Host "== pre-flight $Item arm $Arm$(if ($Arm -ne 'sgx') { " rung $Rung" }) (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('split filter', 'filtered ops')
$steps = @('engineini') + $(if ($Arm -eq 'sgx') { @('suite', 'waitsuite', 'capture', 'key') } else { @() })
Test-Tools @{ 'mission' = $Scene_; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json') } @($Reader, 'readout_refly.py', 'capcheck.py') $steps
Row 'start keys = cum_heavy D3D + RtMeasure' $(if ($cum.engineIniPre.D3D.BillboardPack -eq '272' -and $cum.engineIniPre.D3D.SubmitThread -eq '0' -and $cum.engineIniPre.D3D.TreesByLimit -eq '0' -and $cum.engineIniPre.RtMeasure.EmptySkip2 -eq '0') { 'OK' } else { 'FAIL' }) ($cum.engineIniPre.D3D | ConvertTo-Json -Compress)
Row 'cum_heavy does not set the split filter' $(if ($null -eq $cum.engineIniPre.D3D.SplitFilter -and $null -eq $cum.engineIniPre.D3D.SplitFilterOps) { 'OK' } else { 'WARN' }) 'the start writes SplitFilter 1 / SplitFilterOps 0x4ff itself'
if ($Arm -eq 'sgx') {
  $nc = @($st | Where-Object { $_.do -eq 'capture' }).Count; $nv = @($st | Where-Object { $_.do -eq 'suite' }).Count
  Row 'captures and suite runs' $(if ($nc -eq 5 -and $nv -eq 2) { 'OK' } else { 'FAIL' }) "$nc captures, $nv suite runs"
} else {
  $want = $(if ($Arm -eq 'sgv') { 24 } else { 32 })
  $nb = @($st | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ (on|off|c|f|s|t)$' }).Count
  Row 'blocks' $(if ($nb -eq $want) { 'OK' } else { 'FAIL' }) "$nb blocks of 40 s (want $want)"
  Row 'resolution rung' 'INFO' (($rungs[[int]$Rung].GetEnumerator() | ForEach-Object { "$($_.Key) $($_.Value)" }) -join ', ')
}
$pay = $(if ($Payload) { $Payload } else { $t.Payload })
Row 'payload used' $(if (Test-Path -LiteralPath $pay) { 'OK' } else { 'FAIL' }) "$pay (sha $(if (Test-Path -LiteralPath $pay) { (Sha $pay).Substring(0, 12) }))"
$hay = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($pay))
Row "payload string 'context table guard'" $(if ($hay.Contains('context table guard', [StringComparison]::Ordinal)) { 'OK' } else { 'WARN' }) 'F vs OFF is the filter alone only with the guard (Q45): pass -Payload <r12/integ build> on a pre-guard package'
$pl = Write-Filled $Item $s $Out $pay -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @((Join-Path $Live $Reader), '--run', '@@ROUND@@', '--arm', $Arm, '--engine-dir', $Live, '--heavy-mission', (Split-Path $Scene_ -Leaf))
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -DryRun:$DryRun
exit $rc
