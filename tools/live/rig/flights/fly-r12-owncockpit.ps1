#Requires -Version 7
# fly-r12-owncockpit.ps1 (2026-12-16, written before any flight; not flown): the own renderer's census in the cockpit only, exactly as pre-registered in readout_owncockpit.py.
# ONE start, heavy_germany_f4.miz, FG off, DLSS 5 off, foveated DLSS off, HoldPose, the engine keys as the app ships them (as fly-r12-towncensus.ps1):
#   bench of our own price (run_proto.ps1, ~4 min, DCS closed); lead, F1 asked for after the mission's own F2 and read back; settle 20 s; the check of the first three
#   minutes; block 1 and block 2 of 150 s each; end; the same bench again. ~20 min, 11 of them in DCS. No restart, no outside camera, no stack capture.
# Each bench starts with one run of s5c that is thrown away (-WarmUp, 2026-12-16: 439 and 373 ns once on the same scene).
# The benches stand in the round folder as own-bench-before.txt and own-bench-after.txt. One that fails or does not count only means the old price (the reader's rule).
#   pwsh -NoProfile -File fly-r12-owncockpit.ps1 -Trial <package> -Commit <sha prefix> [-Repo <worktree with the bench>] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Repo = '', [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $R12Repo = $(if ($Repo) { $Repo } else { Join-Path $Main '.claude\worktrees\r12-research-res3' })
$Item = 'owncockpit'; $Arm = 'cock'; $Reader = "readout_$Item.py"
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Bench = Join-Path $R12Repo 'native\dcsqvcull\tools\own_renderer\run_proto.ps1'

$st = @(Lead) + @(Mark 'settle' 20) + @(StartCheck $Item) + @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" })
foreach ($b in 1, 2) { $st += @(KeyStep 'OwnCensus' @{ Block = "$b" }) + @(Mark "block $b" 150) }
$st += @(KeyStep 'OwnCensus' @{ Block = '0' }) + @(Mark 'end' 5)
$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false }
$armObj = New-Arm $Arm $Heavy $st $prof 60
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
foreach ($k in @($d3d.Keys | Where-Object { $_ -like 'TreesByLimit*' })) { $d3d.Remove($k) }
$d3d['TreesByLimit'] = '3'; $d3d['TerrainPrefetch'] = '0'; $d3d['TerrainPrefetchSpanSec'] = '0'
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
  Suite = [ordered]@{ HoldPose = '1'; CbShareCount = '0' }; Diag = [ordered]@{ TerrainItems = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure
  TerrainHold = [ordered]@{ On = '0' }; OwnCensus = [ordered]@{ On = '1'; LogSec = '10'; Block = '0' } }
$s = New-Scenario $Item 'Own renderer, census in the cockpit only: DCS''s price per item against ours, two blocks of 150 s; pre-registered in readout_owncockpit.py.' `
  'Any gain (nothing is drawn by us); a shader reload; freed items; another scene; the pilot regime.' @($armObj) $pre @('1 DCS start (~11 min)', 'a bench of ~4 min before and after it', 'FG off, DLSS 5 off', 'the view stays in the cockpit') 'normal'
foreach ($kv in $prof.GetEnumerator()) { $s.profileOverrides | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$bytes = $(if (Test-Path -LiteralPath $t.Payload) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)) } else { '' })
Row 'payload holds the census' $(if ($bytes.Contains('own census end: block=', [StringComparison]::Ordinal) -and $bytes.Contains('own census: self check passed', [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) 'strings "own census: self check passed", "own census end: block="'
Row 'the bench has its warm-up' $(if ((Test-Path -LiteralPath $Bench) -and (Get-Content -LiteralPath $Bench -Raw).Contains('[switch]$WarmUp')) { 'OK' } else { 'FAIL' }) $Bench
Test-Tools @{ 'heavy mission' = $Heavy; 'the bench' = $Bench; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json') } @($Reader, 'readout_towncensus.py', 'start_check.py') @('engineini', 'orbit', 'startcheck')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
function Invoke-Bench([string]$File) {   # about 4 min; ended after 10
  if ($DryRun) { return }
  $p = Start-Process pwsh -ArgumentList '-NoProfile', '-NonInteractive', '-File', "`"$Bench`"", '-WarmUp', '-Out', "`"$File`"" -NoNewWindow -PassThru; [void]$p.Handle
  if (-not $p.WaitForExit(600000)) { $p.Kill($true); "the bench took more than 10 minutes: ended" } else { "bench exit $($p.ExitCode): $File" }
}
$before = Join-Path $Out 'own-bench-before.txt'; Invoke-Bench $before
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun -AfterRig {
  param($Round)
  if (Test-Path -LiteralPath $before) { Copy-Item -LiteralPath $before -Destination $Round }
  Invoke-Bench (Join-Path $Round 'own-bench-after.txt')
}
exit $rc
