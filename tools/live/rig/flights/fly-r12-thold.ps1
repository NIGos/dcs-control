#Requires -Version 7
# fly-r12-thold.ps1 (2026-12-15): terrain items across the views of one frame ([TerrainHold] On, measure only), exactly as pre-registered in
# readout_thold.py. It replaces fly-r12-tworkers.ps1 (the worker observer, withdrawn after the review). ONE start:
# heavy_germany_f4.miz, FG off, DLSS 5 off, foveated DLSS off, uncapped, HoldPose, F2 15 s / F1 10 s lead, the start keys of
# block5\cum_heavy.json; settle 20 s; the census on 15 s before block 1 and through 8 blocks of 40 s: still motion motion still
# motion still still motion (motion = [Suite] PoseRotateDps 18, a constant synthetic head turn from straight ahead); then off, and 60 s
# of the constant upload count ([Suite] CbShareCount, Q62, its own rule: notes/cb-share.md; it needs the same slot, so never together).
# ~7.5 min in the mission, ~13 min with load and exit. DCS draws every item itself: nothing here changes what it draws.
# After the own-renderer census (fly-r12-towncensus.ps1): its answer can make this one needless.
# The package must come from r12/research (or dev/terrain-workers): its payload holds the census.
#   pwsh -NoProfile -File fly-r12-thold.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'thold'; $Arm = 'th'; $Reader = "readout_$Item.py"
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })

$st = @(Lead) + @(Mark 'settle' 20)
$st += KeyStep 'TerrainHold' @{ On = '1'; Block = '0' }
$st += Step 'wait' @{ seconds = 15 }
$plan = @('still', 'motion', 'motion', 'still', 'motion', 'still', 'still', 'motion')   # readout_thold.py PLAN
$k = 0
foreach ($s in $plan) {
  $k++
  # 0 first: a motion block always starts its turn from straight ahead, also after another motion block
  $st += KeyStep 'Suite' @{ PoseRotateDps = '0' }
  if ($s -eq 'motion') { $st += Step 'wait' @{ seconds = 3 }; $st += KeyStep 'Suite' @{ PoseRotateDps = '18' } }
  $st += KeyStep 'TerrainHold' @{ Block = "$k" }
  $st += Step 'mark' @{ label = "block $k $s" }
  if ($k -eq 4) { $st += Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" } }     # three blocks are closed
  $st += Step 'wait' @{ seconds = 40 }
}
$st += Step 'mark' @{ label = 'blocks done' }
$st += KeyStep 'Suite' @{ PoseRotateDps = '0' }
$st += KeyStep 'TerrainHold' @{ On = '0' }
$st += Step 'wait' @{ seconds = 5 }                    # the census has given FX Apply's slot back
$st += KeyStep 'Suite' @{ CbShareCount = '1' }
$st += @(Mark 'cb share' 60)
$st += KeyStep 'Suite' @{ CbShareCount = '0' }
$st += @(Mark 'end' 3)
$armObj = New-Arm $Arm $Heavy $st @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false } 60
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$d3d['TerrainPrefetch'] = '0'; $d3d['TerrainPrefetchSpanSec'] = '0'   # the same three slots; the reader says INVALID with either on
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = [ordered]@{ HoldPose = '1'; PoseRotateDps = '0'; CbShareCount = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure
  TerrainHold = [ordered]@{ On = '0'; Sample = '64'; LogSec = '5'; Block = '0' } }
$s = New-Scenario $Item "terrain items across the views of a frame, census (readout_thold.py): [TerrainHold] On, 8 x 40 s still / synthetic head turn; heavy, FG off, DLSS 5 off, HoldPose; share, runs and net, pre-registered in the reader's docstring. Then 60 s of CbShareCount (Q62)." `
  'Any gain: nothing is replayed, the net is a projection and an upper bound; where unknown constant words come from; what DCS runs between the views; a real head; the pilot regime.' @($armObj) $pre @('1 DCS start (~13 min)', 'keys rewritten live in the developer ini', 'FG off, DLSS 5 off', 'the view turns by itself in half of the blocks') 'normal'
foreach ($kv in ([ordered]@{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false }).GetEnumerator()) { $s.profileOverrides | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('terrain hold shot: block=', 'pose sweep: synthetic yaw turn at', 'cb share: on')
# without the census in the payload the flight has no data: a FAIL here, not the library's WARN. And the parts the review
# refused must not be in it: the worker observer, the archived recorder's hooks.
$bytes = $(if (Test-Path -LiteralPath $t.Payload) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)) } else { '' })
$has = $bytes.Contains('terrain hold: not installed', [StringComparison]::Ordinal)
Row 'payload holds the census' $(if ($has) { 'OK' } else { 'FAIL' }) 'string "terrain hold: not installed"'
$six = $bytes.Contains('terrain hold: on, measure only, same frame, six slots', [StringComparison]::Ordinal) -and $bytes.Contains('terrain hold end: block=', [StringComparison]::Ordinal)
Row 'payload holds the cut census' $(if ($six) { 'OK' } else { 'FAIL' }) 'strings "same frame, six slots", "terrain hold end: block=" (2026-12-15)'
$wide = $bytes.Contains('terrain hold check: block=', [StringComparison]::Ordinal) -or $bytes.Contains('terrain hold upload: block=', [StringComparison]::Ordinal)
Row 'payload without the first census' $(if ($wide -or -not $bytes) { 'FAIL' } else { 'OK' }) 'strings "terrain hold check:", "terrain hold upload:" absent (refused by SO5-THOLD-CODEX63.md)'
$old = $bytes.Contains('terrain workers: ', [StringComparison]::Ordinal)
Row 'payload without the worker observer' $(if ($old -or -not $bytes) { 'FAIL' } else { 'OK' }) 'string "terrain workers: " absent'
$rec = $bytes.Contains('terrain rec observe: ', [StringComparison]::Ordinal) -or $bytes.Contains('terrain census: ', [StringComparison]::Ordinal)
Row 'payload without the recorder' $(if ($rec -or -not $bytes) { 'FAIL' } else { 'OK' }) 'strings "terrain rec observe: ", "terrain census: " absent (its code is only at the tag archive/2026-12-25/before-cleanup)'
Test-Tools @{ 'heavy mission' = $Heavy; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json') } @($Reader, 'readout_block1.py', 'early.py') @('engineini')
$nb = @($st | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ (still|motion)$' }).Count
Row 'blocks' $(if ($nb -eq 8) { 'OK' } else { 'FAIL' }) "$nb blocks of 40 s"
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@', '--engine-dir', $Live) "readout-$Item.json" -DryRun:$DryRun
exit $rc
