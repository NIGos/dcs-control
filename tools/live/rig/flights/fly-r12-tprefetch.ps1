#Requires -Version 7
# fly-r12-tprefetch.ps1 (2026-12-15): queue Q61, the terrain item list read ahead ([D3D] TerrainPrefetch), exactly as pre-registered in
# readout_tprefetch.py. ONE start: heavy_germany_f4.miz, FG off, DLSS 5 off, foveated DLSS off, uncapped, HoldPose, F2 15 s / F1 10 s
# lead, the start keys of block5\cum_heavy.json; settle 20 s; A/A 2 x 45 s at 0; 32 x 40 s (off on on off on off off on, x4) with
# [D3D] TerrainPrefetch 0 / 1 written live: 16 pairs; then 0 and "end". TerrainPrefetchSpanSec 5 and TerrainPrefetchAhead 16 stay for
# the whole start, so the hook and the clock are in on both sides. ~24 min in the mission, ~29 min with load and exit.
# The package must come from dev/terrain-prefetch or an integration that has it.
#   pwsh -NoProfile -File fly-r12-tprefetch.ps1 -Trial <package> -Commit <sha prefix> [-First <earlier round>] [-PreflightOnly] [-DryRun] [-Force]
# -First: the second and last start, after MORE PAIRS; the reader pools both.
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$First = '', [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'tprefetch'; $Arm = 'tp'; $Reader = "readout_$Item.py"
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })

$st = @(Lead) + @(Mark 'settle' 20) + @(Mark 'aa 1' 45) + @(Mark 'aa 2' 45)
$k = 0; $now = 'off'
foreach ($r in 1..4) {
  foreach ($w in 'off', 'on', 'on', 'off', 'on', 'off', 'off', 'on') {
    $k++
    if ($w -ne $now) { $st += KeyStep 'D3D' @{ TerrainPrefetch = $(if ($w -eq 'on') { '1' } else { '0' }) }; $now = $w }
    $st += Step 'mark' @{ label = "block $k $w" }
    if ($k -eq 5) { $st += Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" } }     # four blocks are closed
    $st += Step 'wait' @{ seconds = 40 }
  }
}
$st += KeyStep 'D3D' @{ TerrainPrefetch = '0' }
$st += @(Mark 'end' 3)
$prof = [ordered]@{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false }
$armObj = New-Arm $Arm $Heavy $st @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false } 60
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$d3d['TerrainPrefetch'] = '0'; $d3d['TerrainPrefetchAhead'] = '16'; $d3d['TerrainPrefetchSpanSec'] = '5'
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }
  Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = [ordered]@{ HoldPose = '1'; CbShareCount = '0' }; Diag = [ordered]@{ TerrainItems = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure
  TerrainHold = [ordered]@{ On = '0' } }     # the census shares the hook: never together
$s = New-Scenario $Item 'Q61: A/A 2 x 45 s + 32 x 40 s [D3D] TerrainPrefetch 0 / 1 = 16 pairs; heavy, FG off, DLSS 5 off, HoldPose; frame interval and the render thread''s terrain item loops; pre-registered in readout_tprefetch.py''s docstring.' `
  'Other lookaheads; a real head; the pilot regime; gains with frame generation on.' @($armObj) $pre @('1 DCS start (~29 min)', 'keys rewritten live in the developer ini', 'FG off, DLSS 5 off') 'normal'
foreach ($kv in $prof.GetEnumerator()) { $s.profileOverrides | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$bytes = $(if (Test-Path -LiteralPath $t.Payload) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)) } else { '' })
$has = $bytes.Contains('terrain span: on=', [StringComparison]::Ordinal) -and $bytes.Contains('terrain prefetch: not installed', [StringComparison]::Ordinal)
Row 'payload holds the prefetch' $(if ($has) { 'OK' } else { 'FAIL' }) 'strings "terrain span: on=", "terrain prefetch: not installed"'
Test-Tools @{ 'heavy mission' = $Heavy; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json') } @($Reader, 'readout_pboost.py', 'readout_refly.py', 'capcheck.py') @('engineini')
if ($First) { Row 'the first round' $(if (Test-Path -LiteralPath (Join-Path $First "readout-$Item.json")) { 'OK' } else { 'FAIL' }) $First }
$nb = @($st | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ (on|off)$' }).Count
Row 'blocks' $(if ($nb -eq 32) { 'OK' } else { 'FAIL' }) "$nb blocks of 40 s"
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @((Join-Path $Live $Reader), '--run', '@@ROUND@@', '--engine-dir', $Live) + $(if ($First) { @('--first', $First) } else { @() })
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -DryRun:$DryRun
exit $rc
