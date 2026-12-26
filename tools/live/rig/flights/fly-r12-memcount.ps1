#Requires -Version 7
# fly-r12-memcount.ps1 (2026-12-23, written before any flight): research N, flight A. ONE start that only counts: which 64 KiB tiles of DCS's large resources are never used
# (E1 terrain arrays, E2 instance pool, E7 shadow maps of spot lights) and whether anybody writes DCS's HDR picture after Far depth's second copy (K2). Low flight over Germany, F-16C,
# frame generation and DLSS 5 off. The mods are as installed: with ATMOS-X in place its larger arrays are what is measured; stock is NOT measured then.
# Every scanned frame is a hitch and the recorders are off (their draws would not be seen): nothing here is a time. Read by readout_memcount.py (rules in its header).
# 2026-12-23, seconds cut to what the plans took in round 20261223-0640: 6000 frames 72 s, 3000 frames 36 s, 1500 pictures 18 s. Counts, no scatter: coverage decides (3 scans a window, 1,000 pictures).
# Second version (2026-12-23, after round 20261223-0640): the counter also sees compute, reads every stride, counts writes; the hdr plans run alone, so Far depth keeps copying.
#   pwsh -NoProfile -File fly-r12-memcount.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$MenuStart = $true   # read by fly-r12-lib.ps1 New-Scenario: DCS draws its menu first, so the write watch (E1) is in before the terrain is made; straight into a mission nothing was drawn before it (round 20261223-0640)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'memcount'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Mission = Join-Path $Missions 'census_germany_low.miz'
$Drop = Join-Path $Live 'memcount-drop.ps1'
$DevIni = Join-Path $Live "engine-$Item\DcsQvCull.ini"   # Write-Filled puts it there
function Plan([string]$Name, [string]$Line, [int]$Sec) {
  (Step 'mark' @{ label = $Name }), (Step 'sidescript' @{ script = '@@LIVE@@\memcount-drop.ps1'; name = "mem-$($Name -replace ' ', '-')"; seconds = $Sec; args = [ordered]@{ DevIni = $DevIni; Line = $Line } }), (Step 'wait' @{ seconds = $Sec + 5 })
}
$st = @(Lead) + @(Mark 'settle' 20) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' })
$st += Plan 'zero f1' 'zero 6000 every 600 min 32' 100
$st += Plan 'hdr f1' 'hdr 1500' 30
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }
$st += Step 'wait' @{ seconds = 10 }
$st += Plan 'zero f2' 'zero 3000 every 600 min 32' 60
$st += Plan 'hdr f2' 'hdr 1500' 30
$st += Mark 'end' 3
$prof = @{ frameGen = 'Off'; neuralRendering = $false; farDepth = $true }
$arm = New-Arm 'mem' $Mission $st $prof 60
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10' }; GapDev = [ordered]@{ Enable = '1' }; D3D = [ordered]@{ TerrainTilesWatch = '1' }
  Model = [ordered]@{ GBufferRecorder = '0'; ShadowRecorder = '0' }; Perception = [ordered]@{ FarDepthExport = '1'; FarDepthOverlayMask = '0' }; Governor = [ordered]@{ Enabled = '0' } }
$s = New-Scenario $Item 'Memory counters only (readout_memcount.py): tiles never used in the terrain arrays (E1), the instance pool (E2) and the spot lights'' shadow maps (E7); writes to the HDR picture after the copy (K2).' `
  'Any time; F10 and menus; other maps; stock terrain settings while ATMOS-X is installed.' @($arm) $pre @('1 DCS start', 'gap_plan.txt beside the developer ini, four times', 'recorders off, FG off, DLSS 5 off, Far depth on') 'normal'
foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('never used', 'pictures compared with Far depth', 'tiled resources tier', 'terrain tiles watch: ')
Test-Tools @{ 'mission' = $Mission; 'memcount-drop.ps1' = $Drop } @('readout_memcount.py', 'early_generic.py') @('orbit', 'sidescript')
$sg = Join-Path $env:USERPROFILE 'Saved Games\DCS'
$sec = @(Select-String -LiteralPath (Join-Path $sg 'Config\options.lua') -Pattern '\["secondaryShadows"\]\s*=\s*(\d)' -ErrorAction SilentlyContinue)
$secOn = $sec.Count -and $sec[0].Matches[0].Groups[1].Value -ne '0'
Row 'DCS option Secondary shadows (E7)' $(if ($secOn) { 'OK' } else { 'WARN' }) $(if ($sec.Count) { "$($sec[0].Matches[0].Groups[1].Value) (0: E7 gives NO DATA)" } else { 'not found' })
Row 'ATMOS-X' 'INFO' $(if (Test-Path -LiteralPath (Join-Path $sg 'Mods\tech\ATMOS-X')) { 'its folder is there: its arrays are measured, not the stock ones' } else { 'not there: the stock arrays are measured' })
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live 'readout_memcount.py'), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
