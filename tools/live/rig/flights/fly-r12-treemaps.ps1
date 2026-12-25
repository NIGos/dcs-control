#Requires -Version 7
# fly-r12-treemaps.ps1 (2026-12-23, written before any flight): counting start for the distant trees of Caucasus and Persian Gulf ([D3D] BillboardSmallMeshes=1), artifacts\research-2026-12-23\trees\TONIGHT.md.
# Two starts, one per map: the rig has never gone from map to map inside one DCS (its 'restart' only starts the same mission again), DCS keeps the DLSS memory of every load, and the driver's blue screens came at loads.
#   caucasus  DCS's own "F-16C - Caucasus - Ready on the Ramp" (parked at Gudauta): in the cockpit; F2; low, the camera at 250 m/s on a circle of 2 km, 175 m up; the camera held at a stand of Senaki
#   gulf      treemaps_pg_f4.miz (F-4E cold at Khasab, made by make_treemaps_pg_miz.py from DCS's own mission): in the cockpit; F2; the camera held at Shiraz. No low circle: the mountains of Khasab are in its way
# Behind the first 45 s of 'parked' the watchdog reads the buffer sizes: no match ends that start (a planned end, so the other map still flies). Then short blocks: stock, spread, + packing, + cull, and back. Frame generation off. No gain is judged here.
# 2026-12-23, shortened before any flight: the dropped share stood at 96.21 to 96.23 % from window to window (round 20261217-0334), so 25 s a view are enough (it was 60 to 100); four blocks of 12 s
# (stock, all, all, stock) for the only question they can answer, do the levers save GPU time on these trees at all. The engine module is the package's own (integ/next holds 0dba724d); -Payload takes another.
# -OneStart: the second map by the rig's mission change through DCS's main menu, about 2 min less. ONLY after close080 has proven that step in flight. A failure there costs the second map, not the first.
#   In it the watchdog looks at DCS only: sizes that do not match on one map must not take the other map with them; the reader says it. Read by readout_treemaps.py.
#   pwsh -NoProfile -File fly-r12-treemaps.ps1 -Trial <0.8 package> -Commit <sha prefix> [-Maps caucasus,gulf] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Maps = 'caucasus,gulf', [string]$Payload = '', [switch]$OneStart, [switch]$MenuStart, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$MenuStart = $true
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
if (-not $Payload) { $Payload = Join-Path $Trial 'files\components\dcsqvcull\DcsQvCullPayload.dll' }
$R12Commit = $Commit; $Item = 'treemaps'; $Reader = 'readout_treemaps.py'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Dcs = $env:DCS_ROOT
$Miz = [ordered]@{ caucasus = (Join-Path $Dcs 'Mods\aircraft\F-16C\Missions\QuickStart\F-16C - Caucasus - Ready on the Ramp.miz'); gulf = (Join-Path $Missions 'treemaps_pg_f4.miz') }
$Land = @{ caucasus = 'Caucasus'; gulf = 'PersianGulf' }
$State = [ordered]@{
  stock = @{ BillboardVbSpread = '0'; BillboardPack = '0'; TreeCull = '0'; TreeCullCheck = '0' }; spread = @{ BillboardVbSpread = '256'; BillboardPack = '0'; TreeCull = '0'; TreeCullCheck = '0' }
  pack = @{ BillboardVbSpread = '256'; BillboardPack = '16'; TreeCull = '0'; TreeCullCheck = '0' }; all = @{ BillboardVbSpread = '256'; BillboardPack = '16'; TreeCull = '3'; TreeCullCheck = '0' } }
$script:no = 0
function Set-Trees([string]$Name, [string]$Check = '0') { $h = @{} + $State[$Name]; $h.TreeCullCheck = $Check; $h.BillboardVbSpreadBlock = "$((++$script:no))"; KeyStep 'D3D' $h }
function View([string]$V, [string]$L) { Step 'orbit' @{ cmd = [ordered]@{ view = $V; mode = 'off' }; label = $L } }
# the rig's follow mode without its aircraft: the camera stands at the place, looking along fh (rig_orbit.lua)
function Hold([string]$L, [int]$X, [int]$Y, [int]$Z, [int]$H) { Step 'orbit' @{ cmd = [ordered]@{ view = 'free'; mode = 'follow'; unit = 'NOBODY'; fx = "$X"; fy = "$Y"; fz = "$Z"; fh = "$H" }; label = $L } }
function Plan([string]$Map) {
  @(Lead) + @(Mark 'first look' 40)
  if (-not $OneStart) { @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader"; endOn = 'the sizes do not match' }) } elseif ($Map -eq ($Maps -split ',')[0].Trim()) { @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' }) }
  @(Mark 'parked' 25)
  $k = 0; foreach ($n in 'stock', 'all', 'all', 'stock') { Step 'mark' @{ label = "block $((++$k)) $n" }; Set-Trees $n; Step 'wait' @{ seconds = 12 } }
  @(Step 'mark' @{ label = 'blocks over' }) + @(Set-Trees 'all' '60') + @(View 'air' 'F2') + @(Step 'wait' @{ seconds = 8 }) + @(Mark 'outside' 25)
  if ($Map -eq 'caucasus') {
    @(Step 'orbit' @{ cmd = [ordered]@{ view = 'free'; mode = 'setpos'; az0 = 0; rate = [Math]::Round(250 / (2000 * [Math]::Cos(5 * [Math]::PI / 180)) * 180 / [Math]::PI, 4); el = 5; dist = 2000 }; label = 'low circle' }) + @(Step 'wait' @{ seconds = 10 }) + @(Mark 'low' 25)
    @(Hold 'stand at Senaki' -281562 16 646425 179)
  } else { @(Hold 'stand at Shiraz' 382451 1491 -353635 0) }
  @(Step 'wait' @{ seconds = 20 }) + @(Mark 'far camera' 25) + @(Step 'mark' @{ label = 'end' })
}
$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false; colorMode = 'Off'; engineOptimizations = $true }
$arms = @($Maps -split ',' | ForEach-Object { $m = $_.Trim(); if (-not $Miz.Contains($m)) { throw "no map '$m' (there are $($Miz.Keys -join ', '))" }; New-Arm $m $Miz[$m] @(Plan $m) $prof })
if ($OneStart) {
  $m = @($Maps -split ',' | ForEach-Object Trim); if ($m.Count -ne 2) { throw '-OneStart needs two maps' }
  $arms = @(New-Arm "one-$($m -join '-')" $Miz[$m[0]] (@(Plan $m[0]) + @(Step 'mark' @{ label = 'mission change' }) + @(Step 'restart' @{ label = $m[1]; mission = $Miz[$m[1]]; timeoutSec = 240; view = 'cockpit'; awakeSec = 60 }) + @(Step 'mark' @{ label = "map $($m[1])" }) + @(Plan $m[1])) $prof)
}
$d3d = [ordered]@{ BillboardSmallMeshes = '1'; BillboardVbSpread = '256'; BillboardPack = '16'; BillboardVbSpreadTiming = '35'; BillboardVbSpreadLogSec = '3'; BillboardVbSpreadBlock = '0'; TreeCull = '3'; TreeCullCheck = '60'; TreeCullLogSec = '5'
  TreesByLimit = '0'; ComputeCull = '0'; TerrainPrefetch = '0'; TerrainPrefetchSpanSec = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1'; PoseRotateDps = '0'; GpuPassTiming = '0' }; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d }
$s = New-Scenario $Item 'Distant trees of Caucasus and Persian Gulf (readout_treemaps.py): the buffer sizes, trees a view, the hidden share, compares bit for bit, the GPU ms of their draws; short blocks of spread and packing.' `
  'Any gain in frame time; other maps; how it looks.' $arms $pre @("$($arms.Count) DCS start(s), $($Maps)", 'keys rewritten live in the developer ini', '[Governor] Enabled 0', 'the engine module of the package') 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$sha = $(if (Test-Path -LiteralPath $Payload) { Sha $Payload } else { 'missing' })
Row 'engine module of this flight' $(if ($sha -ne 'missing') { 'OK' } else { 'FAIL' }) "$Payload, sha256 $sha"
$text = $(if ($sha -ne 'missing') { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($Payload)) } else { '' })
Row 'it knows BillboardSmallMeshes' $(if ($text.Contains([Text.Encoding]::Latin1.GetString([Text.Encoding]::Unicode.GetBytes('BillboardSmallMeshes')), [StringComparison]::Ordinal)) { 'OK' } else { $soft }) 'research/r1223-trees 0dba724d or a branch that holds it'
Add-Type -AssemblyName System.IO.Compression.FileSystem
foreach ($a in @($Maps -split ',' | ForEach-Object { [pscustomobject]@{ name = $_.Trim(); mission = $Miz[$_.Trim()] } })) {
  $want = $Land[$a.name]; $got = 'no mission'
  if (Test-Path -LiteralPath $a.mission) { $z = [IO.Compression.ZipFile]::OpenRead($a.mission); try { $r = [IO.StreamReader]::new($z.GetEntry('theatre').Open()); $got = $r.ReadToEnd().Trim(); $r.Dispose() } finally { $z.Dispose() } }
  Row "mission $($a.name)" $(if ($got -eq $want) { 'OK' } else { 'FAIL' }) "$got, $($a.mission)"
  Row "map $want installed" $(if (Test-Path -LiteralPath (Join-Path $Dcs "Mods\terrains\$want\entry.lua")) { 'OK' } else { 'FAIL' }) ''
}
Row 'the camera can stand at a place' $(if (Select-String -LiteralPath (Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua') -SimpleMatch 'not found (holding)' -Quiet) { 'OK' } else { 'FAIL' }) 'rig_orbit.lua, mode follow'
if ($OneStart) { Row 'the rig can change the mission' $(if (Select-String -LiteralPath (Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1') -SimpleMatch 'Send-MenuNext' -Quiet) { 'WARN' } else { 'FAIL' }) 'only after close080 flew it once' }
$b = @($arms[0].schedule | Where-Object { -not $_.leg -or [int]$_.leg -eq 1 } | Sort-Object { [double]$_.at } | Where-Object { $_.do -eq 'engineini' } | ForEach-Object { "$($_.set.BillboardVbSpread)/$($_.set.BillboardPack)/$($_.set.TreeCull)" }) -join ' '
Row 'the blocks in flown order' $(if ($b -eq '0/0/0 256/16/3 256/16/3 0/0/0 256/16/3') { 'OK' } else { 'FAIL' }) $b
Test-Tools @{} @($Reader, 'readout_block1.py', 'readout_rcsmoke.py', 'readout_verify2933.py') @('orbit', 'engineini')
$pl = Write-Filled $Item $s $Out $Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
