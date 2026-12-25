#Requires -Version 7
# fly-r12-leverson.ps1 (2026-12-21, written before any flight of integ/levers-079): the last item of the levers battery, the GO levers
# on together, report-only / safety. Rule: tools\live\readers\specs\leverson_soak_20261221.json, read by readout_logcheck.py (no gain).
# ONE start on qvbench_i23_f16_ap_map.miz (F-16 on autopilot; the mission opens the F10 map at mission time 60-87 s and closes it, every
# leg), the pilot profile (frame generation as he flies it, DLSS 5 on as fly-r12-rcsmoke.ps1), three legs of about 6.5 min joined by
# two mission restarts: a smoke (the first minutes) and a soak of about 20 min in all. The app's real combination throughout:
# [D3D] TreeCull=2 with TreesByLimit=3 (ConfigurationWriters TreeCullOn / TreesByLimitOn), BillboardPack 272, BillboardVbSpread 256.
# In every leg one window of 30 s with TreeCull=3 and TreeCullCheck=1 (culled batches compared bit for bit), then back to 2 / 0.
# -FgOffset: OFXR 0237 release_offset_unfit=1 in the flown copy's ofxr_bridge.ini for the whole start (only once Q69 has its GO).
# Measure-only keys (EmptyItemsSkip, OwnCensus, ComputeCull) stay 0: they are no levers. -EmptyItems (2026-12-21, dev/empty-items-lever): the
# lever [D3D] EmptyItemSkip=1 on for the whole start too, read by its own rule specs\leverson_soak_emptyitems_20261221.json (the registered
# leverson_soak_20261221.json, without it, is unchanged). An outside sampler (reads only) writes the DCS
# process handle count and private bytes every 30 s to <out>\soak-proc.tsv (a report beside the rule).
#   pwsh -NoProfile -File fly-r12-leverson.ps1 -Trial <package> -Commit <sha prefix> [-Repo <checkout>] [-FgOffset] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Repo = '', [switch]$FgOffset, [switch]$EmptyItems,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
if (-not $Repo) { $Repo = Join-Path $Main '.claude\worktrees\integ-levers' }
$Item = 'leverson'; $Arm = 'soak'
$Mission = Join-Path $Main 'artifacts\release-matrix\missions\qvbench_i23_f16_ap_map.miz'
$Reader = Join-Path $Repo 'tools\live\readers\readout_logcheck.py'
$SpecName = $(if ($EmptyItems) { 'leverson_soak_emptyitems_20261221' } else { 'leverson_soak_20261221' })
$Spec = Join-Path $Repo "tools\live\readers\specs\$SpecName.json"
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })

# The F10 visit writes no perf line: around it [Log] PerfIntervalSec 20, else the rig's frozen rule ends the arm (fly-r12-rcsmoke.ps1).
function Slow { KeyStep 'Log' @{ PerfIntervalSec = '20' } }
function Fast { KeyStep 'Log' @{ PerfIntervalSec = '2' } }
function Real { KeyStep 'D3D' @{ TreeCull = '2'; TreeCullCheck = '0' } }
function Ident { KeyStep 'D3D' @{ TreeCull = '3'; TreeCullCheck = '1' } }
function View([string]$V, [string]$L) { Step 'orbit' @{ cmd = [ordered]@{ view = $(if ($V -eq 'F2') { 'air' } else { 'cockpit' }); mode = 'off' }; label = $L } }
function Leg([int]$N) {
  $x = @(Slow) + @(Mark "leg $N" 95) + @(Fast)
  $x += @(Ident) + @(Mark "ident leg $N" 30) + @(Real)
  $x += @(View 'F2' "F2 leg $N") + @(Step 'wait' @{ seconds = 30 }) + @(View 'F1' "F1 leg $N")
  $x += @(Mark "soak leg $N" 230)
  $x
}
$st = @(Lead) + @(Slow) + @(Mark 'smoke' 20) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' }) + @(Step 'wait' @{ seconds = 75 }) + @(Fast)
$st += @(Ident) + @(Mark 'ident leg 1' 30) + @(Real) + @(View 'F2' 'F2 leg 1') + @(Step 'wait' @{ seconds = 30 }) + @(View 'F1' 'F1 leg 1') + @(Mark 'soak leg 1' 230)
$st += Step 'restart' @{ label = 'r1'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
$st += Leg 2
$st += Step 'restart' @{ label = 'r2'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
$st += Leg 3
$st += @(View 'F2' 'F2 end') + @(Step 'wait' @{ seconds = 10 }) + @(View 'F1' 'F1 end') + @(Step 'wait' @{ seconds = 10 })
$st += Step 'mark' @{ label = 'end' }
if ($FgOffset) { $st = @(Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'ofxr'; set = [ordered]@{ release_offset_unfit = '1' } }) + @($st) }
$armObj = New-Arm $Arm $Mission $st @{ neuralRendering = $true } 180     # + 2 mission loads
$d3d = [ordered]@{ TreeCull = '2'; TreeCullCheck = '0'; TreeCullLogSec = '10'; TreesByLimit = '3'; BillboardPack = '272'; BillboardVbSpread = '256'; BillboardVbSpreadLogSec = '10'
  ComputeCull = '0'; TerrainPrefetch = '0' }
if ($EmptyItems) { $d3d.EmptyItemSkip = '1'; $d3d.EmptyItemSkipLogSec = '10' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; D3D = $d3d }
$s = New-Scenario $Item "The GO levers together (specs\$SpecName.json, report-only / safety): TreeCull=2 with TreesByLimit=3, identity windows, F10 in every leg, 2 restarts$(if ($EmptyItems) { ', EmptyItemSkip=1' })$(if ($FgOffset) { ', release_offset_unfit=1' })." `
  'Any gain; frame times; image quality beyond the identity checks.' @($armObj) $pre @('1 DCS start of ~26 min, 2 mission restarts', 'pilot profile copy (freeVram off, lowerMonitor off)', 'keys rewritten live in the developer ini', 'outside sampler of the DCS process handle count / private bytes (reads only)')

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit$(if ($FgOffset) { ', release_offset_unfit=1' }))"
Test-Machine $soft
$t = Test-Trial $Trial @(@('tree cull lever %s: v=1 ', 'the only one left of') + $(if ($EmptyItems) { @('empty items lever: on, move=') } else { @() }))
Row 'rule and reader' $(if ((Test-Path -LiteralPath $Spec) -and (Test-Path -LiteralPath $Reader)) { 'OK' } else { 'FAIL' }) "$Spec; $Reader"
if ($FgOffset) {
  $ofxr = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter 'XR_APILAYER_XRFrameBridge*.dll' -ErrorAction SilentlyContinue)
  $has = @($ofxr | Where-Object { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)).Contains('release_offset_unfit', [StringComparison]::Ordinal) })
  Row 'OFXR knows release_offset_unfit (0237)' $(if ($has.Count) { 'OK' } else { 'FAIL' }) "$($has.Count) of $($ofxr.Count) OFXR DLL(s)"
}
$keys = @($armObj.schedule | Where-Object { $_.do -eq 'engineini' -and $_.section -eq 'D3D' } | ForEach-Object { "$($_.set.TreeCull)$($_.set.TreeCullCheck)" }) -join ' '
Row 'the lever''s keys, in flown order' $(if ($keys -eq '31 20 31 20 31 20') { 'OK' } else { 'FAIL' }) "$keys (start 20 from the ini)"
Row 'two restarts' $(if (@($armObj.schedule | Where-Object do -eq 'restart').Count -eq 2) { 'OK' } else { 'FAIL' }) ''
Test-Tools @{ "mission $(Split-Path $Mission -Leaf)" = $Mission; 'rig ext rig_orbit.lua' = (Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua') } @('early_generic.py', 'capcheck.py') @('restart', 'orbit', 'engineini')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
$min = [double](Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json).items[0].minutes
Row 'about 20 min of soak, no longer than 32 min in all' $(if ($min -le 32) { 'OK' } else { 'FAIL' }) "$min min"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$procTsv = Join-Path $Out 'soak-proc.tsv'; $stop = Join-Path $Out 'soak-proc.stop'
$job = $null
if (-not $DryRun) {
  $job = Start-Job -ArgumentList $procTsv, $stop -ScriptBlock {
    param($Tsv, $Stop)
    "time`thandles`tprivate_mb`tws_mb" | Set-Content -LiteralPath $Tsv -Encoding utf8
    $end = (Get-Date).AddMinutes(60)
    while (-not (Test-Path -LiteralPath $Stop) -and (Get-Date) -lt $end) {
      $p = Get-Process -Name DCS -ErrorAction SilentlyContinue | Select-Object -First 1
      if ($p) { "$((Get-Date).ToString('yyyy-MM-ddTHH:mm:ss'))`t$($p.HandleCount)`t$([int]($p.PrivateMemorySize64 / 1MB))`t$([int]($p.WorkingSet64 / 1MB))" | Add-Content -LiteralPath $Tsv -Encoding utf8 }
      Start-Sleep -Seconds 30
    }
  }
}
try {
  $rc = Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--spec', $Spec, '--run', '@@ROUND@@') "readout-logcheck-$SpecName.json" -DryRun:$DryRun -AfterRig { param($Round) if (Test-Path -LiteralPath $procTsv) { Copy-Item -LiteralPath $procTsv -Destination $Round -Force } }
} finally {
  New-Item -ItemType File -Force $stop | Out-Null
  if ($job) { $job | Wait-Job -Timeout 60 | Out-Null; $job | Remove-Job -Force }
}
exit $rc
