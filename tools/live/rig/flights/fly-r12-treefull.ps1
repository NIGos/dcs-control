#Requires -Version 7
# fly-r12-treefull.ps1 (2026-12-17, written before any flight): queue Q66, the combined flight of the distant trees' compute cull ([D3D] TreeCull) before a release,
# rule in readout_treefull.py. TWO starts, frame generation Auto, DLSS 5 on, simulated head and gaze:
#   both 20 s in the cockpit with every few frames a culled batch compared (TreeCull=3, TreeCullCheck=1), then the watchdog: no shader pair proven, or the
#        lever says that it cannot cull these trees: the start ends there, in its first minute (20261217-1245 flew on for nothing).
#   low  census_germany_low.miz: TreeCull=2, 60 s in the cockpit (the GPU gate opens); 40 s with the head
#        turning, every few frames a culled batch compared bit for bit; then outside, after the mission's jump of the F2 camera at 80.8 s: 'ident f2' 20 s, the
#        watchdog, 64 blocks "off on on off" (the guard, readout_treelow.py), 40 s of TreeCull=2.
#   map  fgday_afgh_f14bu_cold.miz (Afghanistan, August): 40 s of comparisons in the cockpit, 40 s outside.
# 2026-12-21 (dev/tree-cull-078): the engine module is the package's own (a package built from dev/tree-cull-078, whose module holds
# the lever and the Q82 packing), no longer a payload built beside it. Schedule, keys and rule unchanged (TreesByLimit=0 as before).
#   pwsh -NoProfile -File fly-r12-treefull.ps1 -Trial <package of dev/tree-cull-078> -Commit <its sha, 10 to 40 hex> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{10,40}$')][string]$Commit,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Looks = 2   # the first minute, and the comparisons later
$Item = 'treefull'; $Reader = 'readout_treefull.py'
$Low = Join-Path $Missions 'census_germany_low.miz'
$Afg = Join-Path $FgDiag 'missions\dayground\fgday_afgh_f14bu_cold.miz'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })

$plan = @('off', 'on', 'on', 'off') * 16
function Blocks([string]$View, [int]$Base) {
  for ($k = 1; $k -le $plan.Count; $k++) {
    Step 'mark' @{ label = "$View block $k $($plan[$k - 1])" }
    KeyStep 'D3D' @{ TreeCull = $(if ($plan[$k - 1] -eq 'on') { '3' } else { '0' }); BillboardVbSpreadBlock = "$($Base + $k)" }
    Step 'wait' @{ seconds = $(if ($k -gt 1 -and $plan[$k - 1] -eq 'on' -and $plan[$k - 2] -eq 'off') { 10 } else { 8 }) }
  }
}
# A new step each time: the schedule orders the steps by a time written into each, and one step used four times has one time (flight 20261217-0227: no OFF written).
function Off { KeyStep 'D3D' @{ TreeCull = '0'; TreeCullCheck = '0'; BillboardVbSpreadBlock = '0' } }
function Gate { KeyStep 'D3D' @{ TreeCull = '2'; TreeCullCheck = '0' } }
function Ident { KeyStep 'D3D' @{ TreeCull = '3'; TreeCullCheck = '1' } }
function Head([string]$P) { Step 'simhead' @{ program = $P } }
function View([string]$V) { Step 'orbit' @{ cmd = [ordered]@{ view = $(if ($V -eq 'F2') { 'air' } else { 'cockpit' }); mode = 'off' }; label = $V } }
$still = 'mode=fixed;x=0;y=0'
function Prove { @(Ident) + @(Mark 'prove f1' 20) + @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader"; endOn = 'identity: ' }) }
$st = @(Lead) + @(Prove) + @(Gate) + @(Mark 'gate f1' 60) + @(Ident) + @(Head 'mode=targets;targets=-40,0|40,0|0,-15;move_ms=1500;dwell_ms=500') + @(Mark 'turn f1' 40) +
  @(Step 'mark' @{ label = 'turn end' }) + @(Head $still) + @(Off) + @(View 'F2') + @(Step 'wait' @{ seconds = 10 }) +
  @(Ident) + @(Mark 'ident f2' 20) + @(Step 'mark' @{ label = 'ident end' }) + @(Off) +
  @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader"; endOn = 'identity: ' }) +
  @(Blocks 'f2' 200) + @(Step 'mark' @{ label = 'to gate f2' }) + @(Gate) + @(Mark 'gate f2' 40) + @(Step 'mark' @{ label = 'end' }) + @(Off)
$stMap = @(Lead) + @(Prove) + @(Mark 'ident f1' 40) + @(Step 'mark' @{ label = 'to f2' }) +
  @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader"; endOn = 'identity: ' }) + @(View 'F2') + @(Step 'wait' @{ seconds = 10 }) +
  @(Mark 'ident f2' 40) + @(Step 'mark' @{ label = 'end' }) + @(Off)
$prof = @{ frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; neuralRendering = $true }
$arms = @((New-Arm 'low' $Low $st $prof), (New-Arm 'map' $Afg $stMap $prof))
foreach ($x in $arms) {
  foreach ($n in 'simHead', 'simGaze') { $x | Add-Member -NotePropertyName $n -NotePropertyValue $still -Force }
  $x | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
}
$armObj = $arms[0]
$suite = [ordered]@{ HoldPose = '0'; PoseRotateDps = '0'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'
  SrvSpanCount = '0'; BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$d3d = [ordered]@{ TreeCull = '2'; TreeCullCheck = '0'; TreeCullLogSec = '1'; TreesByLimit = '0'; BillboardVbSpread = '256'; BillboardVbSpreadPasses = '5'; BillboardPack = '272'
  BillboardVbSpreadTiming = '35'; BillboardVbSpreadLogSec = '2'; BillboardVbSpreadBlock = '0'; TerrainPrefetch = '0'; TerrainPrefetchSpanSec = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }
  Suite = $suite; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d }
$s = New-Scenario $Item 'Compute cull of the distant trees before a release (readout_treefull.py): each shader proves itself, the GPU gate, a turning head, the guard in the low flight (16 groups in F2), identity on another map and season.' `
  'The gain (the ramp has it); frames a second; a switch in the app.' $arms $pre @('2 DCS starts (~25 min)', 'keys rewritten live in the developer ini', '[Governor] Enabled 0 for these starts', 'simulated head and gaze') 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit, the package's own engine module)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$Payload = $t.Payload
$have = Test-Path -LiteralPath $Payload
$sha = $(if ($have) { Sha $Payload } else { 'missing' })
Row 'engine module of this flight: the package''s' $(if ($have) { 'OK' } else { 'FAIL' }) "$Payload, sha256 $sha"
$s | Add-Member -NotePropertyName payloadBuild -NotePropertyValue ([pscustomobject]@{ sha256 = $sha; commit = $Commit; base = "package $Commit (its own engine module)" }) -Force
$bytes = $(if ($have) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($Payload)) } else { '' })
# A package's module carries no commit stamp (DCSQV_STAMP_COMMIT is for measurement builds): it is bound to the commit by the
# package's manifest, whose commit Test-Trial checks, and whose hash of this file must be the file's.
$man = Join-Path $Trial 'release-manifest.json'
$want = $(if (Test-Path -LiteralPath $man) { [string](@((Get-Content -LiteralPath $man -Raw | ConvertFrom-Json).files | Where-Object { $_.path -eq 'files\components\dcsqvcull\DcsQvCullPayload.dll' })[0].sha256) } else { '' })
$mc = $(if (Test-Path -LiteralPath $man) { [string](Get-Content -LiteralPath $man -Raw | ConvertFrom-Json).commit } else { '' })
Row 'its hash in the package''s manifest, of a clean commit' $(if ($want -and $want -eq $sha -and $mc -notmatch 'dirty') { 'OK' } else { 'FAIL' }) "manifest $want, commit '$mc'"
foreach ($x in 'tree cull status: ', 'the only one left of', 'tree cull lever %s: v=1 ', 'the trees'' cull in it', 'identity check not possible', 'culled from now on', 'the packing has not settled') { Row "payload holds '$x'" $(if ($bytes.Contains($x, [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) '' }
$n = @($armObj.schedule | Where-Object { $_.do -eq 'mark' -and $_.label -match ' block ' }).Count
Row 'the plan' $(if ($n -eq 64) { 'OK' } else { 'FAIL' }) "$n blocks"
$flown = @($armObj.schedule | Sort-Object { [double]$_.at } | Where-Object { $_.do -eq 'engineini' } | ForEach-Object { $_.set.TreeCull }) -join ''
$wantKeys = '323030' + '0330' * 16 + '20'
Row 'the lever''s switching, in flown order' $(if ($flown -eq $wantKeys) { 'OK' } else { 'FAIL' }) $flown
$f2 = 0; foreach ($x in $armObj.schedule[4..($armObj.schedule.Count - 1)]) { if ($x.do -eq 'orbit' -and $x.label -eq 'F2') { break }; if ($x.do -eq 'wait') { $f2 += $x.seconds } }
Row 'F2 after the mission''s jump at 80.8 s' $(if ($f2 -ge 85) { 'OK' } else { 'FAIL' }) "$f2 s behind the lead-in"
$keys2 = @($arms[1].schedule | Where-Object { $_.do -eq 'engineini' } | ForEach-Object { "$($_.set.TreeCull)$($_.set.TreeCullCheck)" }) -join ' '
Row 'the second start: compares, then off' $(if ($keys2 -eq '31 00') { 'OK' } else { 'FAIL' }) $keys2
Row 'simulated head and gaze in both starts' $(if (@($arms | Where-Object { $_.simHead -and $_.simGaze -and $_.simHeadBase -eq 'origin' }).Count -eq 2) { 'OK' } else { 'FAIL' }) ''
Test-Tools @{ 'low flight mission' = $Low; 'Afghanistan mission' = $Afg } @($Reader, 'readout_treelow.py', 'readout_treecull.py', 'readout_block1.py', 'readout_block2.py', 'readout_verify2933.py') @('orbit', 'engineini', 'simhead')
Row 'the watchdog can end a start as planned' $(if (Select-String -LiteralPath (Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1') -SimpleMatch '$A.endOn' -Quiet) { 'OK' } else { 'FAIL' }) 'endOn'
$pl = Write-Filled $Item $s $Out $Payload -PreflightOnly:$PreflightOnly
$min = [double](Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json).items[0].minutes
Row 'no longer than 28 min' $(if ($min -le 28) { 'OK' } else { 'FAIL' }) "$min min"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun
exit $rc
