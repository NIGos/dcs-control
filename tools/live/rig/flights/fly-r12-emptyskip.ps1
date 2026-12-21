#Requires -Version 7
# fly-r12-emptyskip.ps1 (2026-12-16, written before any flight): what leaving out the proven empty terrain items saves, net ([RtMeasure] EmptyItemsSkip, measure only),
# exactly as pre-registered in readout_emptyskip.py and native\dcsqvcull\notes\empty-items.md, "The saving, measured". ONE start, the scene and start keys of
# fly-r12-emptyitems.ps1 (heavy_germany_f4.miz, cockpit, HoldPose, FG off, DLSS 5 off, uncapped), the aircraft parked and the view still:
#   lead 25 s and 110 s of rest: in round 20261216-2201 DCS loaded its last far block 109 s after it was flying, and the cascade that lists such a block is refused from then on;
#   'empties parked' 40 s: 4 recordings of every culling chain; 35 s in, the rig's watchdog reads them and makes the list of proven places from them
#   (EmptyItemsCount.exe --list), or the start ends there. 'skip' 250 s (the control takes about 4 s, 15 at most, and the two checks 16 s each, 45 at most, at 50 frames a second: 26 to 30 calls x 1 or 4 rounds x 7 frames): the control, the module's check, 4 noise blocks, 8 x (with, without, without, with), 4 s each, the check again; 70 s in, the
#   watchdog asks whether it runs. 'empties after' 35 s: 4 more recordings, held against the list after the landing. ~8 min in the mission, ~13 min with load and exit.
# Nothing is judged while it flies. The module ends itself at the first difference, and draws everything from then on.
#   pwsh -NoProfile -File fly-r12-emptyskip.ps1 -Trial <package> -Commit <sha prefix> -Counter <EmptyItemsCount.exe of the module's commit> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [Parameter(Mandatory)][string]$Counter,
  [string]$Payload = (Join-Path $PSScriptRoot 'payload-emptyskip\DcsQvCullPayload.dll'), [string]$PayloadSha = '@SHA@', [string]$PayloadCommit = '@COMMIT@',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Looks = 2                                                           # parked: makes the list; and behind the first check
$Item = 'emptyskip'; $Arm = 'es'; $Reader = 'readout_emptyskip.py'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })

$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$upOff = [ordered]@{ Effects = @('SkipSameConstantUpload'); Model = @('ParallelUpload', 'DirectUpload'); Suite = @('BenchParallelUpload', 'BenchDirectUpload', 'DirectUploadVerify', 'DirectUploadCount') }   # each may hold a slot the guard needs
foreach ($n in 'TreesByLimit', 'TerrainPrefetch', 'TerrainPrefetchSpanSec', 'BillboardVbSpreadTiming') { $d3d[$n] = '0' }
$rtm = [ordered]@{}; foreach ($p in $cum.engineIniPre.RtMeasure.PSObject.Properties) { $rtm[$p.Name] = [string]$p.Value }
$count = Join-Path $Out 'count'
foreach ($kv in ([ordered]@{ EmptyOracle = '0'; EmptyOracleEvery = '15'; EmptyOracleDump = '0'; EmptyItemsCount = '0'; EmptyItemsCountDir = $count; EmptyItemsSkip = '0'; EmptyItemsSkipList = (Join-Path $count 'proof.eil'); EmptySkip = '0'; EmptySkip2 = '0' }).GetEnumerator()) { $rtm[$kv.Key] = $kv.Value }

$st = @(Lead) + @(Mark 'settle' 110) + @(Step 'mark' @{ label = 'empties parked on' }) + @(KeyStep 'RtMeasure' @{ EmptyOracle = '1'; EmptyItemsCount = '4' }) +
  @(Step 'wait' @{ seconds = 35 }) + @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader"; plan = $count }) + @(Step 'wait' @{ seconds = 5 }) + @(Step 'mark' @{ label = 'empties parked off' }) +
  @(Step 'mark' @{ label = 'skip on' }) + @(KeyStep 'RtMeasure' @{ EmptyItemsCount = '0'; EmptyItemsSkip = '1' }) +
  @(Step 'wait' @{ seconds = 70 }) + @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader"; plan = $count }) + @(Step 'wait' @{ seconds = 180 }) + @(Step 'mark' @{ label = 'skip off' }) +
  @(KeyStep 'RtMeasure' @{ EmptyItemsSkip = '0' }) + @(Step 'wait' @{ seconds = 5 }) + @(Step 'mark' @{ label = 'empties after on' }) + @(KeyStep 'RtMeasure' @{ EmptyItemsCount = '4' }) +
  @(Step 'wait' @{ seconds = 35 }) + @(Step 'mark' @{ label = 'empties after off' }) + @(KeyStep 'RtMeasure' @{ EmptyOracle = '0'; EmptyItemsCount = '0' }) + @(Mark 'end' 5)

$prof = [ordered]@{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false }
$armObj = New-Arm $Arm $Heavy $st @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false } 60
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Effects = [ordered]@{ SkipSameConstantUpload = '0' }; Model = [ordered]@{ ParallelUpload = '0'; DirectUpload = '0' }
  Suite = [ordered]@{ BenchParallelUpload = '0'; BenchDirectUpload = '0'; DirectUploadVerify = '0'; DirectUploadCount = '0'; HoldPose = '1'; PoseRotateDps = '0'; CbShareCount = '0' }; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d; RtMeasure = $rtm
  Diag = [ordered]@{ TerrainItems = '0'; TerrainItemsScope = '0'; ShaderCatalog = '0' }; TerrainHold = [ordered]@{ On = '0' }; OwnCensus = [ordered]@{ On = '0' } }
$s = New-Scenario $Item 'What leaving out the proven empty terrain items saves on the render thread, net (readout_emptyskip.py): 8 x (with, without, without, with) of 4 s, a check of every terrain call before and after; heavy, parked, FG off, DLSS 5 off.' `
  'A product: the list is of this start and this place; what making a proof in flight costs; a moving aircraft; another scene; a gain in frame rate.' @($armObj) $pre @('1 DCS start (~10 min)', 'keys rewritten live in the developer ini', 'FG off, DLSS 5 off', 'culling tables written to the filled folder (some 100 MB)', 'terrain items that draw nothing are left out in blocks; each terrain call is drawn twice in a few frames') 'normal'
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
foreach ($n in 'empty items count: on, measure only', 'empty items skip: on, measure only') { Row "payload holds '$n'" $(if ($bytes.Contains($n, [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) '' }
Test-Tools @{ 'heavy mission' = $Heavy; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json'); 'the offline counter' = $Counter } @($Reader, 'readout_emptyitems.py', 'readout_scope.py', 'readout_towncensus.py', 'readout_block1.py', 'readout_block2.py') @('engineini')
Row 'recording folder' $(if ($count.Length -lt 190) { 'OK' } else { 'FAIL' }) $count
$pl = Write-Filled $Item $s $Out $Payload -PreflightOnly:$PreflightOnly
# The guard sits in three slots of dx11backend that these keys may take: 0 in what the rig writes, and never set on the way.
$f = Get-Content -LiteralPath (Join-Path $Out "$Item.json") -Raw | ConvertFrom-Json
$bad = @(foreach ($sec in $upOff.Keys) { foreach ($n in $upOff[$sec]) {
      if ([string]$f.engineIniPre.$sec.$n -ne '0') { "[$sec] $n = '$($f.engineIniPre.$sec.$n)'" }
      foreach ($x in @($f.arms.schedule | Where-Object { $_.do -eq 'engineini' -and $_.section -eq $sec -and $null -ne $_.set.$n -and [string]$_.set.$n -ne '0' })) { "[$sec] $n = $($x.set.$n) on the way" } } })
Row "the guard's slots stay free" $(if ($bad.Count) { 'FAIL' } else { 'OK' }) $(if ($bad.Count) { $bad -join '; ' } else { 'no other user of the buffer upload slots' })
Write-Preflight $Item $Out $Trial
if (-not $PreflightOnly -and (Test-Path -LiteralPath $Counter)) { New-Item -ItemType Directory -Force $count | Out-Null; [IO.File]::WriteAllText((Join-Path $count 'counter.txt'), (Resolve-Path -LiteralPath $Counter).Path, $Utf8) }
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@', '--count', $count, '--counter', $Counter) "readout-$Item.json" -DryRun:$DryRun
exit $rc
