#Requires -Version 7
# fly-r12-scope.ps1 (2026-12-16, written before any flight): what an own terrain renderer could leave out or reorder ([Diag] TerrainItemsScope, measure
# only), exactly as pre-registered in readout_scope.py and native\dcsqvcull\notes\scope-counters.md. ONE start, heavy_germany_f4.miz, cockpit, HoldPose,
# FG off, DLSS 5 off, foveated DLSS off, uncapped, the start keys of block5\cum_heavy.json (TreesByLimit 0: the tree hook goes in and out only when we say so):
#   lead 25 s, the counters on, settle 20 s, then four blocks of 70 s, 6 s between them: in 1, out 1, in 2, out 2. in = the trees' draw hook as shipped
#   ([D3D] BillboardVbSpread 256 with its packing), out = BillboardVbSpread 0. The two of a kind are the A/A. ~6 min in the mission, ~11 min with load and exit.
#   [Diag] ShaderCatalog=1 for this start: every shader DCS makes is written to <filled folder>\shaders and the culling family compared with the dump of 2.9.31.
#   It touches only the making of a shader, none is timed. ED's bytecode: the folder stays in artifacts, never in git.
#   Without the terrain update's counter since the smoke flight 20261216-1002 (it refuses to install: a range our resolver refuses). The check of the first three minutes (start_check.py) stands before the first block.
# DCS draws every item itself: the counters change nothing. The picture is the app's own in both states of the tree hook.
# The freed items are not here: give the census round (fly-r12-towncensus.ps1, payload from cand-res3 on) with -CensusRun.
# Only after the smoke flight: scope must be WORKS for the same payload (fly-r12-smoke.ps1 -Keys scope).
#   pwsh -NoProfile -File fly-r12-scope.ps1 -Trial <package> -Commit <sha prefix> [-CensusRun <round>] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$CensusRun = '', [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'scope'; $Arm = 'sc'; $Reader = 'readout_scope.py'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })

$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
foreach ($n in 'TreesByLimit', 'TerrainPrefetch', 'TerrainPrefetchSpanSec', 'BillboardVbSpreadTiming') { $d3d[$n] = '0' }
$spread = [string]$d3d['BillboardVbSpread']

$st = @(Lead) + @(KeyStep 'Diag' @{ TerrainItems = '1'; TerrainItemsScope = '1' }) + @(Mark 'settle' 20) + @(StartCheck 'scope')
foreach ($b in 'in 1', 'out 1', 'in 2', 'out 2') {
  $st += @(KeyStep 'D3D' @{ BillboardVbSpread = $(if ($b -like 'in*') { $spread } else { '0' }) }) + @(Step 'wait' @{ seconds = 6 })
  $st += Step 'mark' @{ label = "scope $b on" }
  $st += @(Step 'wait' @{ seconds = 70 }) + @(Step 'mark' @{ label = "scope $b off" })
}
$st += @(KeyStep 'D3D' @{ BillboardVbSpread = $spread }) + @(KeyStep 'Diag' @{ TerrainItems = '0'; TerrainItemsScope = '0' }) + @(Mark 'end' 5)

$Shaders = Join-Path $Out 'shaders'
$prof = [ordered]@{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false }
$armObj = New-Arm $Arm $Heavy $st @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false } 60
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = [ordered]@{ HoldPose = '1'; PoseRotateDps = '0'; CbShareCount = '0' }; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure
  Diag = [ordered]@{ TerrainItems = '0'; TerrainItemsScope = '0'; TerrainItemsSec = '10'; TerrainItemsEmptyEvery = '64'; ShaderCatalog = '1'; ShaderCatalogDir = $Shaders }
  TerrainHold = [ordered]@{ On = '0' }; OwnCensus = [ordered]@{ On = '0' } }
$s = New-Scenario $Item 'Scope counters for an own terrain renderer (readout_scope.py): empty items and how often they fill again, distant trees as a class, draw order of the shadow passes; 4 x 70 s, tree hook in / out / in / out; heavy, FG off, DLSS 5 off. The shader catalog of this start.' `
  'Any gain: nothing is skipped or reordered; another scene; a moving view; what the trees cost with their packing in; the pilot regime.' @($armObj) $pre @('1 DCS start (~11 min)', 'keys rewritten live in the developer ini', 'FG off, DLSS 5 off', 'the shaders DCS makes are written to the filled folder') 'normal'
foreach ($kv in $prof.GetEnumerator()) { $s.profileOverrides | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$bytes = $(if (Test-Path -LiteralPath $t.Payload) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)) } else { '' })
foreach ($x in @('the counters', 'terrain scope: on, measure only'), @('the fixes of 12-16', ' blank=%llu breaks=%llu over=%llu'), @('the shader catalog', 'shader catalog: on (')) {
  Row "payload holds $($x[0])" $(if ($bytes.Contains($x[1], [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) "string '$($x[1])'"
}
$stop = Get-SmokeStop $Live 'scope' (Get-Candidate $Trial)
Row 'smoke flight, scope' $(if ($stop) { $soft } else { 'OK' }) $(if ($stop) { $stop } else { "scope WORKS with this payload" })
Test-Tools @{ 'heavy mission' = $Heavy; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json') } @($Reader, 'readout_towncensus.py', 'readout_block1.py', 'readout_keysmoke.py', 'start_check.py') @('engineini', 'startcheck')
$nb = @($st | Where-Object { $_.do -eq 'mark' -and $_.label -match '^scope (in|out) [12] on$' }).Count
Row 'blocks' $(if ($nb -eq 4) { 'OK' } else { 'FAIL' }) "$nb blocks of 70 s"
Row 'tree hook' $(if ($spread -match '^[1-9]\d*$') { 'OK' } else { 'FAIL' }) "BillboardVbSpread=$spread in the in blocks, 0 in the out blocks, TreesByLimit=0"
Row 'catalog folder' $(if ($Shaders.Length -lt 190) { 'OK' } else { 'FAIL' }) $Shaders
if ($CensusRun) { Row 'the census round' $(if (Test-Path -LiteralPath (Join-Path $CensusRun 'rig')) { 'OK' } else { 'FAIL' }) $CensusRun }
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @((Join-Path $Live $Reader), '--run', '@@ROUND@@', '--shaders', $Shaders) + $(if ($CensusRun) { @('--census-run', $CensusRun) } else { @() })
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -DryRun:$DryRun
exit $rc
