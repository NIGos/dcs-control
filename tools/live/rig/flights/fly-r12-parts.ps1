#Requires -Version 7
# fly-r12-parts.ps1 (2026-12-23, written before any flight): the three open parts of EmptyItemSkip in ONE start, each judged with the other two on, as they would ship. Replaces fly-r12-vertskip.ps1
# (-What vert and lean) and fly-r12-cascskip.ps1, whose rounds 20261223-0653 and -0633 gave no numbers (faults since then fixed in 5c7b4468).
#   -Scene heavy   start A. Parked F-4E: third class 125 s, cascade part 125 s, cheaper look 185 s of the engine's own split (32 frames with, 32 without); whole stretches all on / off / off / on,
#                  45 s each; then the camera at 16 m/s and the cascade part's split again, 150 s. Rider: Quad Views' one sharpened picture (K4) is on in the whole start: does it engage?
#   -Scene low     F-16C in low flight: third class only, 185 s of split, no whole stretches
# Seconds: an average of 30 s of split scatters by sd 0.12 ms (round 20261223-0230, 23 lists). One-sided 95 %: 4 averages prove more than 0.14 ms, 6 more than 0.10, 5 more than 0.11.
# Expected: third class 0.3-0.5, cascade part 0.25-0.33, cheaper look up to 0.32. A list needs about 90 s behind the start, 75 s when made again. Rules: readout_parts.py.
#   pwsh -NoProfile -File fly-r12-parts.ps1 -Trial <package> -Commit <sha prefix> -Scene heavy|low [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [ValidateSet('heavy', 'low')][string]$Scene = 'heavy', [switch]$VertOnly, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$MenuStart = $true   # read by fly-r12-lib.ps1 New-Scenario
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = $(if ($VertOnly) { 'partsvert' } else { "parts$Scene" }); $Reader = 'readout_parts.py'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Ext = Join-Path $Main 'artifacts\validation-08\orbit\rig_orbit.lua'
$Dist = 1600; $El = 6; $Mps = 16; $Rate = $Mps / ($Dist * [Math]::Cos($El * [Math]::PI / 180)) * 180 / [Math]::PI   # degrees a second round the aircraft
function Go([double]$R, [switch]$View) { $c = [ordered]@{}; if ($View) { $c.view = 'free' }; $c.mode = 'setpos'; $c.az0 = 0; $c.rate = [Math]::Round($R, 4); $c.el = $El; $c.dist = $Dist; Step 'orbit' @{ cmd = $c; label = $(if ($R) { "$Mps m/s" } else { '0 m/s' }) } }
function Split([string]$Part) { $h = @{}; foreach ($p in 'Vert', 'Cascade', 'Lean') { $h["EmptyItemSkip${p}Split"] = $(if ($p -eq $Part) { '1' } else { '0' }) }; KeyStep 'RtMeasure' $h }
# -VertOnly (2026-12-24): round 0430 settled the cascade part (GO, on here) and the cheaper look (NO-GO, off here); only the third class is asked again, with the slot count mended (3056f500)
if ($VertOnly -and $Scene -ne 'heavy') { throw '-VertOnly is for the heavy scene' }
function Parts([string]$V) { if ($VertOnly) { return @{ EmptyItemSkipVert = $V } } @{ EmptyItemSkipVert = $V; EmptyItemSkipCascade = $V; EmptyItemSkipLean = $V } }
$Slow = 150
$st = @(Lead) + @(Mark 'lists' 90) + @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" })
if ($VertOnly) {
  $st += @(Mark 'pt parked vert' 185) + @(Split '') + @(Mark 'pt warm' 6) + @(Mark 'pt all with' 45) + @(KeyStep 'D3D' (Parts '0')) + @(Mark 'pt warm' 8) + @(Mark 'pt all without' 45) + @(Mark 'pt all without' 45)
  $st += @(KeyStep 'D3D' @{ EmptyItemSkip = '0' }) + @(Mark 'pt warm' 4) + @(KeyStep 'D3D' ((Parts '1') + @{ EmptyItemSkip = '1' })) + @(Mark 'pt warm' 75) + @(Mark 'pt all with' 45)
} elseif ($Scene -eq 'heavy') {
  $st += @(Mark 'pt parked vert' 125) + @(Split 'Cascade') + @(Mark 'pt warm' 8) + @(Mark 'pt parked casc' 125) + @(Split 'Lean') + @(Mark 'pt warm' 8) + @(Mark 'pt parked lean' 185)
  $st += @(Split '') + @(Mark 'pt warm' 6) + @(Mark 'pt all with' 45) + @(KeyStep 'D3D' (Parts '0')) + @(Mark 'pt warm' 8) + @(Mark 'pt all without' 45) + @(Mark 'pt all without' 45)
  $st += @(KeyStep 'D3D' @{ EmptyItemSkip = '0' }) + @(Mark 'pt warm' 4) + @(KeyStep 'D3D' ((Parts '1') + @{ EmptyItemSkip = '1' })) + @(Mark 'pt warm' 75) + @(Mark 'pt all with' 45)
  $st += @(Step 'mark' @{ label = 'pt warm' }) + @(Go 0 -View) + @(KeyStep 'D3D' @{ EmptyItemSkip = '0' }) + @(Step 'wait' @{ seconds = 6 }) + @(Split 'Cascade') + @(KeyStep 'D3D' @{ EmptyItemSkip = '1' }) + @(Step 'wait' @{ seconds = 65 })
  $st += @(Go $Rate) + @(Mark 'pt warm' 20) + @(Mark 'pt slow casc' $Slow)
} else { $st += @(Mark 'pt low vert' 185) }
$st += @(Mark 'end' 5)
$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false; colorMode = 'Off' }
foreach ($k in 'engineCpuOptInflate', 'engineCpuOptTerrain', 'engineCpuOptGroundRoutes', 'engineCpuOptLowPowerPacer', 'cpuBoost', 'gazeDof', 'gVision', 'binauralAudio', 'depthBoost', 'farDepth', 'peripheryStability', 'dlssImprovements') { $prof[$k] = $false }
$mission = $(if ($Scene -eq 'heavy') { $Heavy } else { Join-Path $Missions 'census_germany_low.miz' })
$arm = New-Arm 'pt' $mission $st $prof 30
$arm | Add-Member -NotePropertyName simHead -NotePropertyValue 'mode=fixed;x=0;y=0' -Force; $arm | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
if ($Scene -eq 'heavy') { $arm | Add-Member -NotePropertyName quadviews -NotePropertyValue ([pscustomobject]@{ dcsvr_shared_sharpening = '1' }) -Force }   # K4: on for the whole start, the same on both sides of every split
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Water = [ordered]@{ SkipHiddenWater = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Texture = [ordered]@{ StreamDedupe = '1' }
  D3D = [ordered]@{ EmptyItemSkip = '1'; EmptyItemSkipView = '1'; EmptyItemSkipFlight = '1'; EmptyItemSkipVert = '1'; EmptyItemSkipCascade = '1'; EmptyItemSkipLean = $(if ($VertOnly) { '0' } else { '1' }); EmptyItemSkipLogSec = '5'; SmallExactLogSec = '2'; ComputeCull = '0' }
  RtMeasure = [ordered]@{ EmptyItemSkipSplit = '0'; EmptyItemSkipVertSplit = '1'; EmptyItemSkipCascadeSplit = '0'; EmptyItemSkipLeanSplit = '0' }
  Suite = [ordered]@{ HoldPose = '1' }; Governor = [ordered]@{ Enabled = '0' }; Diag = [ordered]@{ VertItems = '0'; TerrainItems = '0'; TerrainItemsScope = '0' } }
$s = New-Scenario $Item "The render thread's terrain item loop with and without each open part of EmptyItemSkip, the other parts on, from the engine's own pairs of 32 frames (readout_parts.py)." `
  'The picture beyond the parts'' own bit-for-bit checks; frame generation; an aircraft that flies itself (heavy: the camera moves); a gain where the GPU is the limit.' @($arm) $pre @('1 DCS start from the main menu', 'keys rewritten live in the developer ini', 'FG off, DLSS 5 off') 'normal'
foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('cascade split frames=', '%s split frames=', 'third class: records=', 'lean frames=')
$hay = $(if (Test-Path -LiteralPath $t.Payload) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)) } else { '' })
foreach ($k in 'EmptyItemSkipVertSplit', 'EmptyItemSkipCascadeSplit', 'EmptyItemSkipLeanSplit') { Row "the package knows $k" $(if ($hay.Contains((@($k.ToCharArray()) -join "`0") + "`0", [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) '' }
if ($Scene -eq 'heavy') {
  $qv = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter 'XR_APILAYER_MBUCCHIA_quad_views_foveated.dll' -ErrorAction SilentlyContinue)
  Row 'Quad Views knows dcsvr_shared_sharpening (K4, a rider)' $(if (@($qv | Where-Object { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)).Contains('dcsvr_shared_sharpening', [StringComparison]::Ordinal) }).Count) { 'OK' } else { 'WARN' }) "$($qv.Count) DLL(s)"
  Row 'the rig can move the camera' $(if ((Test-Path -LiteralPath $Ext) -and (Select-String -LiteralPath $Ext -SimpleMatch "st.mode == 'setpos'" -Quiet)) { 'OK' } else { 'FAIL' }) $Ext
  Row 'the slow arc does not close' $(if ($Rate * ($Slow + 45) -lt 350) { 'OK' } else { 'FAIL' }) "$([Math]::Round($Rate * ($Slow + 20))) degrees, $Dist m from the aircraft"
}
# The plan followed step by step: in each mark that counts, exactly its own split is on and every part is on ('all without': every part off and no split).
$k = @{ Vert = '1'; Cascade = '1'; Lean = $(if ($VertOnly) { '0' } else { '1' }); Main = '1'; VertSplit = '1'; CascadeSplit = '0'; LeanSplit = '0' }; $bad = @(); $n = 0
foreach ($x in $st) {
  if ($x.do -eq 'engineini') { foreach ($p in $x.set.Keys) { $q = $p -replace '^EmptyItemSkip', ''; $k[$(if ($q) { $q } else { 'Main' })] = $x.set[$p] } }
  if ($x.do -eq 'mark' -and $x.label -match '^pt (parked|slow|low|all) (\w+)$') {
    $n++; $w = $Matches[2]; $on = $(if ($w -eq 'without') { '0' } else { '1' }); $own = @{ vert = 'Vert'; casc = 'Cascade'; lean = 'Lean' }[$w]
    foreach ($p in 'Vert', 'Cascade', 'Lean') { if ($k[$p] -ne $(if ($VertOnly -and $p -eq 'Cascade') { '1' } elseif ($VertOnly -and $p -eq 'Lean') { '0' } else { $on })) { $bad += "$($x.label): $p $($k[$p])" }; if ($k["${p}Split"] -ne $(if ($p -eq $own) { '1' } else { '0' })) { $bad += "$($x.label): ${p}Split $($k["${p}Split"])" } }
    if ($k.Main -ne '1') { $bad += "$($x.label): EmptyItemSkip $($k.Main)" }
  }
}
Row 'plan: every mark in its key state' $(if ($bad.Count) { 'FAIL' } else { 'OK' }) $(if ($bad.Count) { $bad -join '; ' } else { "$n marks" })
Test-Tools @{ 'mission' = $mission } @($Reader, 'readout_cascskip.py', 'early_generic.py') @('engineini', 'orbit', 'simhead')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
