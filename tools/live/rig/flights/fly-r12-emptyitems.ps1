#Requires -Version 7
# fly-r12-emptyitems.ps1 (2026-12-16, written before any flight): how many whole terrain items that draw nothing a proof could leave out ([RtMeasure]
# EmptyItemsCount, measure only), exactly as pre-registered in readout_emptyitems.py and native\dcsqvcull\notes\empty-items.md step 0. ONE start,
# heavy_germany_f4.miz as the scope flight 20261216-1251: cockpit, HoldPose, FG off, DLSS 5 off, foveated DLSS off, uncapped, the start keys of
# block5\cum_heavy.json:
#   lead 25 s, then 'empties parked' 40 s: 4 recordings of every culling chain of a frame (14 s in 20261216-2201); 35 s in, the rig's
#   watchdog reads them: not complete, or not the scope flight's scene, and the start ends there (INVALID). Then the head turns, 60 degrees to each side, 8 deg/s on average, and 'empties turn' 45 s: 6 more;
#   20 s in the watchdog asks whether DCS's own camera turned. ~2.5 min in the mission, ~7 min with load and exit. The recordings (some 100 MB) go to <filled folder>\count; they hold DCS's scene tables: never in git.
# No rule needs a CPU limit or a frame time: items are counted, so a GPU-limited scene is as good.
# DCS draws every item itself. The low pass is not here (another start): it is left to the shadow mode, which a GO leads to.
# The count runs after the landing, on the CPU, with EmptyItemsCount.exe from the same commit:
#   cmake --build <build> --target EmptyItemsCount
#   pwsh -NoProfile -File fly-r12-emptyitems.ps1 -Trial <package> -Commit <sha prefix> -Counter <EmptyItemsCount.exe> [-PreflightOnly] [-DryRun] [-Force]
# 2026-12-16, 21:50, after the start 20261216-2105 (INVALID, not judged): the engine module is not the package's but this one, cand-res5's source (6566a19f) with two
# fixes: the ground details' list recorded whole (it was cut at 1 MiB of 7.1 MB, so nothing could be proven in the views) and the place of DCS's draw arguments in
# [Diag] TerrainItems (off here). Everything else, the app and the counter, is the package's. Its hash and commit go into the scenario (payloadBuild). Reader: amended, see its header.
# 2026-12-16, 22:20, after the start 20261216-2201 (OPEN: parked 2,534 items, no turn at all): the turn came from [Suite] PoseRotateDps, whose hook refuses the installed
# Quad-Views-Foveated. Now a head program of the capture layer; it allows 60 degrees to a side, so not all round as first written. The turning rule (20 proofs, 60 degrees) is as it was. Legs cut
# to what 2105 and 2201 needed.
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [Parameter(Mandatory)][string]$Counter,
  [string]$Payload = (Join-Path $PSScriptRoot 'payload-emptycount\DcsQvCullPayload.dll'), [string]$PayloadSha = 'ea1249d56b723f6666eff52dede31e12e6cb19d6e06f846c6f05d2eff1f7f5f5', [string]$PayloadCommit = '98b5eaa0ae7c4af15ef0b295dff2c2810b794e5c',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Looks = 2                                                           # parked, and in the turn
$Item = 'emptyitems'; $Arm = 'ei'; $Reader = 'readout_emptyitems.py'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })

$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
foreach ($n in 'TreesByLimit', 'TerrainPrefetch', 'TerrainPrefetchSpanSec', 'BillboardVbSpreadTiming') { $d3d[$n] = '0' }
$rtm = [ordered]@{}; foreach ($p in $cum.engineIniPre.RtMeasure.PSObject.Properties) { $rtm[$p.Name] = [string]$p.Value }
$count = Join-Path $Out 'count'
foreach ($kv in ([ordered]@{ EmptyOracle = '0'; EmptyOracleEvery = '15'; EmptyOracleDump = '0'; EmptyItemsCount = '0'; EmptyItemsCountDir = $count; EmptySkip = '0'; EmptySkip2 = '0' }).GetEnumerator()) { $rtm[$kv.Key] = $kv.Value }

$st = @(Lead) + @(Step 'mark' @{ label = 'empties parked on' }) + @(KeyStep 'RtMeasure' @{ EmptyOracle = '1'; EmptyItemsCount = '4' }) +
  @(Step 'wait' @{ seconds = 35 }) + @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader"; plan = $count }) + @(Step 'wait' @{ seconds = 5 }) + @(Step 'mark' @{ label = 'empties parked off' }) +
  @(Step 'simhead' @{ program = 'mode=targets;targets=-60,0|60,0;move_ms=15000;dwell_ms=0' }) + @(Step 'wait' @{ seconds = 5 }) +
  @(Step 'mark' @{ label = 'empties turn on' }) + @(KeyStep 'RtMeasure' @{ EmptyItemsCount = '6' }) +
  @(Step 'wait' @{ seconds = 20 }) + @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader"; plan = $count }) + @(Step 'wait' @{ seconds = 25 }) + @(Step 'mark' @{ label = 'empties turn off' }) +
  @(KeyStep 'RtMeasure' @{ EmptyOracle = '0'; EmptyItemsCount = '0' }) + @(Step 'simhead' @{ program = 'mode=fixed;x=0;y=0' }) + @(Mark 'end' 5)

$prof = [ordered]@{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false }
$armObj = New-Arm $Arm $Heavy $st @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false } 60
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = [ordered]@{ HoldPose = '1'; PoseRotateDps = '0'; CbShareCount = '0' }; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d; RtMeasure = $rtm
  Diag = [ordered]@{ TerrainItems = '0'; TerrainItemsScope = '0'; ShaderCatalog = '0' }; TerrainHold = [ordered]@{ On = '0' }; OwnCensus = [ordered]@{ On = '0' } }
$s = New-Scenario $Item 'Whole empty terrain items that a proof for a cell of 25 m could leave out (readout_emptyitems.py): 4 recordings of every culling chain parked, 6 while the view turns; heavy, FG off, DLSS 5 off.' `
  'Any gain: nothing is left out; how often a proof would die in flight; a low pass; another scene; frame time while recording.' @($armObj) $pre @('1 DCS start (~10 min)', 'keys rewritten live in the developer ini', 'FG off, DLSS 5 off', 'culling tables written to the filled folder (some 100 MB)') 'normal'
foreach ($kv in $prof.GetEnumerator()) { $s.profileOverrides | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }

$s | Add-Member -NotePropertyName payloadBuild -NotePropertyValue ([pscustomobject]@{ sha256 = $PayloadSha; commit = $PayloadCommit; base = "package $Commit" }) -Force

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit, engine module $($PayloadCommit.Substring(0, 8)))"
Test-Machine $soft
$t = Test-Trial $Trial @()
$have = Test-Path -LiteralPath $Payload
$sha = $(if ($have) { (Get-FileHash -LiteralPath $Payload -Algorithm SHA256).Hash } else { 'missing' })
Row 'engine module of this flight' $(if ($sha -eq $PayloadSha) { 'OK' } else { 'FAIL' }) "$Payload, sha256 $($sha.ToLower()), want $PayloadSha (commit $PayloadCommit)"
$bytes = $(if ($have) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($Payload)) } else { '' })
Row 'its commit stamp' $(if ($bytes.Contains($PayloadCommit.Substring(0, 10)) -and -not $bytes.Contains("$($PayloadCommit.Substring(0, 10))-dirty")) { 'OK' } else { 'FAIL' }) $PayloadCommit.Substring(0, 10)
Row 'payload holds the recorder' $(if ($bytes.Contains('empty items count: on, measure only', [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) "string 'empty items count: on, measure only'"
Test-Tools @{ 'heavy mission' = $Heavy; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json'); 'the offline counter' = $Counter } @($Reader, 'readout_scope.py', 'readout_towncensus.py', 'readout_block1.py', 'readout_block2.py') @('engineini', 'simhead')
Row 'recording folder' $(if ($count.Length -lt 190) { 'OK' } else { 'FAIL' }) $count
$pl = Write-Filled $Item $s $Out $Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@', '--count', $count, '--counter', $Counter) "readout-$Item.json" -DryRun:$DryRun
exit $rc
