#Requires -Version 7
# fly-r12-treecull.ps1 (2026-12-16, written before any flight): queue Q66, the gain of the distant trees' compute cull ([D3D] TreeCull=3), exactly as pre-registered
# in readout_treecull.py and native\dcsqvcull\notes\tree-cull.md. ONE start, census_f4_germany_f2.miz, frame generation Auto and DLSS 5 on, HoldPose:
#   lead 25 s; 'ident f1' 40 s and 'ident f2' 40 s: every few frames a culled batch compared bit for bit with the packed one; then the rig's watchdog reads them:
#   the lever does not cull, its clock does not write or too few comparisons: the start ends there (INVALID); a differing bit: it ends there, KILL.
#   Then 16 blocks outside (F2) and 16 in the cockpit (F1), "off on on off" x 4, 8 s each, 10 s where the lever is switched on (it needs 3 s). ~12 min with load and exit.
# The engine module is not the package's but this one: cand-res5's source (6566a19f) with the lever merged in; its hash and commit go into the scenario (payloadBuild).
# The package itself is not changed. Not here: the guard in the low flight, another start.
#   pwsh -NoProfile -File fly-r12-treecull.ps1 -Trial <cand-res5> -Commit 6566a19f [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [string]$Payload = (Join-Path $PSScriptRoot 'payload-treecull\DcsQvCullPayload.dll'), [string]$PayloadSha = '6e1651dc57b514f1737a9855cab54b01ca503d490491279a4f8892d3231e91af', [string]$PayloadCommit = '3eda60e643ac179468a8061d79267de64e4bab56',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'treecull'; $Reader = 'readout_treecull.py'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })

$plan = @('off', 'on', 'on', 'off') * 4
function Blocks([string]$View, [int]$Base) {
  for ($k = 1; $k -le $plan.Count; $k++) {
    Step 'mark' @{ label = "$View block $k $($plan[$k - 1])" }
    KeyStep 'D3D' @{ TreeCull = $(if ($plan[$k - 1] -eq 'on') { '3' } else { '0' }); BillboardVbSpreadBlock = "$($Base + $k)" }
    Step 'wait' @{ seconds = $(if ($k -gt 1 -and $plan[$k - 1] -eq 'on' -and $plan[$k - 2] -eq 'off') { 10 } else { 8 }) }
  }
}
# A new step each time: the schedule orders the steps by a time written into each, and one step used four times has one time (flight 20261217-0227: no OFF written).
function Off { KeyStep 'D3D' @{ TreeCull = '0'; TreeCullCheck = '0'; BillboardVbSpreadBlock = '0' } }
$st = @(Lead) + @(KeyStep 'D3D' @{ TreeCull = '3'; TreeCullCheck = '1' }) + @(Mark 'ident f1' 40) + @(Step 'mark' @{ label = 'to f2' }) + @(Off) +
  @(Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }) + @(Step 'wait' @{ seconds = 10 }) +
  @(KeyStep 'D3D' @{ TreeCull = '3'; TreeCullCheck = '1' }) + @(Mark 'ident f2' 40) + @(Step 'mark' @{ label = 'ident end' }) + @(Off) +
  @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader"; endOn = 'identity: ' }) +
  @(Blocks 'f2' 200) + @(Step 'mark' @{ label = 'to f1' }) + @(Off) +
  @(Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }) + @(Step 'wait' @{ seconds = 10 }) +
  @(Blocks 'f1' 100) + @(Step 'mark' @{ label = 'end' }) + @(Off)
$armObj = New-Arm 'tc' $Ramp $st @{ frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; neuralRendering = $true }
$suite = [ordered]@{ HoldPose = '1'; PoseRotateDps = '0'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'
  SrvSpanCount = '0'; BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$d3d = [ordered]@{ TreeCull = '0'; TreeCullCheck = '0'; TreeCullLogSec = '1'; TreesByLimit = '0'; BillboardVbSpread = '256'; BillboardVbSpreadPasses = '5'; BillboardPack = '272'
  BillboardVbSpreadTiming = '35'; BillboardVbSpreadLogSec = '2'; BillboardVbSpreadBlock = '0'; TerrainPrefetch = '0'; TerrainPrefetchSpanSec = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }
  Suite = $suite; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d }
$s = New-Scenario $Item 'Compute cull of the distant trees (readout_treecull.py): identity bit for bit in both views, then 8 ON/OFF pairs in F2 and in F1: the GPU time of the trees'' draws with all the cull adds, and the lever''s price on the render thread.' `
  'Frames a second; the low flight (guard, owed); a turning view; other maps.' @($armObj) $pre @('1 DCS start (~12 min)', 'keys rewritten live in the developer ini', '[Governor] Enabled 0 for this start') 'pilot'
$s | Add-Member -NotePropertyName payloadBuild -NotePropertyValue ([pscustomobject]@{ sha256 = $PayloadSha; commit = $PayloadCommit; base = "package $Commit" }) -Force

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit, engine module $($PayloadCommit.Substring(0, 8)))"
Test-Machine $soft
$t = Test-Trial $Trial @()
$have = Test-Path -LiteralPath $Payload
$sha = $(if ($have) { Sha $Payload } else { 'missing' })
Row 'engine module of this flight' $(if ($sha -eq $PayloadSha) { 'OK' } else { 'FAIL' }) "$Payload, sha256 $sha, want $PayloadSha (commit $PayloadCommit)"
$bytes = $(if ($have) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($Payload)) } else { '' })
$c10 = $PayloadCommit.Substring(0, 10)
Row 'its commit stamp' $(if ($bytes.Contains($c10) -and -not $bytes.Contains("$c10-dirty")) { 'OK' } else { 'FAIL' }) $c10
foreach ($x in 'tree cull lever %s: v=1 ', 'the trees'' cull in it', 'identity check not possible') { Row "payload holds '$x'" $(if ($bytes.Contains($x, [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) '' }
$n = @($armObj.schedule | Where-Object { $_.do -eq 'mark' -and $_.label -match ' block ' }).Count
Row 'the plan' $(if ($n -eq 32) { 'OK' } else { 'FAIL' }) "$n blocks"
$flown = @($armObj.schedule | Sort-Object { [double]$_.at } | Where-Object { $_.do -eq 'engineini' } | ForEach-Object { $_.set.TreeCull }) -join ''
$wantKeys = '3030' + '03300330033003300' * 2
Row 'the lever''s switching, in flown order' $(if ($flown -eq $wantKeys) { 'OK' } else { 'FAIL' }) $flown
Test-Tools @{ 'census mission' = $Ramp } @($Reader, 'readout_block1.py', 'readout_block2.py', 'readout_verify2933.py') @('orbit', 'engineini')
Row 'the watchdog can end a start as planned' $(if (Select-String -LiteralPath (Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1') -SimpleMatch '$A.endOn' -Quiet) { 'OK' } else { 'FAIL' }) 'endOn'
$pl = Write-Filled $Item $s $Out $Payload -PreflightOnly:$PreflightOnly
$min = [double](Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json).items[0].minutes
Row 'no longer than 12.5 min' $(if ($min -le 12.5) { 'OK' } else { 'FAIL' }) "$min min"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun
exit $rc
