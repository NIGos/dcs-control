#Requires -Version 7
# fly-r12-fso80.ps1 (2026-12-23, written before any flight): GitHub #80 and K1 in ONE start: "Disable fullscreen optimizations" ticked on DCS.exe (fso-tick.ps1), DLSS 5 on, the pilot's profile,
# F-4E ramp; 60 s, one mission restart, 60 s. The tick is set only for this start and put back in the finally here; a crash leaves a record that night-1223.ps1 puts back (-RestoreOnly too).
# Read by readout_fso80.py (rules in its header).
#   pwsh -NoProfile -File fly-r12-fso80.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
. (Join-Path $PSScriptRoot 'fso-tick.ps1')
$R12Commit = $Commit; $Item = 'fso80'; $Reader = Join-Path $Live 'readout_fso80.py'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Record = Join-Path $Live 'fso-night.json'; $Tick = Join-Path $Out 'fso.tsv'
$Exe = $(try { [string](Get-Content -LiteralPath (Join-Path $env:LOCALAPPDATA 'DcsControl\draft.json') -Raw | ConvertFrom-Json).dcs } catch { '' })
$st = @(Lead) + @(Mark 'settle' 25) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' }) + @(Mark 'mission 1' 60)
$st += Step 'restart' @{ label = 'r1'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
$st += @(Mark 'after restart' 60) + @(Mark 'end' 5)
$arm = New-Arm 'fso' $Ramp $st @{ neuralRendering = $true } 90
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' } }
$s = New-Scenario $Item 'GitHub #80: DCS starts with the fullscreen tick and DLSS 5; K1: the DLSS memory of the finished mission is given back at the restart (readout_fso80.py).' 'Any gain in time; the picture.' @($arm) $pre @('1 DCS start, 1 mission restart', "the 'Disable fullscreen optimizations' tick on DCS.exe for this start, then back") 'pilot'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
Row 'DCS.exe' $(if ($Exe -and (Test-Path -LiteralPath $Exe)) { 'OK' } else { 'FAIL' }) $Exe
Row 'no change of the tick is open' $(if (Test-Path -LiteralPath $Record) { 'FAIL' } else { 'OK' }) $Record
$ld = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter '*.dll' | Where-Object { $_.FullName -match 'cheeky' } | Where-Object { $dllText = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)); $dllText.Contains('0.5.4-dcsc.2', [StringComparison]::Ordinal) -or $dllText.Contains((('0.5.4-dcsc.2'.ToCharArray() | ForEach-Object { "$_`0" }) -join '').TrimEnd([char]0), [StringComparison]::Ordinal) })
Row 'Cheeky loader 0.5.4-dcsc.2' $(if ($ld.Count) { 'OK' } else { $soft }) "$($ld.Count) DLL(s) name it"
Test-Tools @{ 'mission' = $Ramp } @('readout_fso80.py', 'early_generic.py') @('restart')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @($Reader, '--run', '@@ROUND@@', '--tick', $Tick)
if ($DryRun) { exit (Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -DryRun) }   # nothing of the pilot's is touched
$rc = 1; $job = $null
try {
  $x = Set-Fso $Exe $Record; Write-Host "FSO: $($x.text)"; if (-not $x.ok) { throw $x.text }
  $job = Start-ThreadJob -ArgumentList (Join-Path $Live 'fso-tick.ps1'), $Exe, $Tick -ScriptBlock { param($Lib, $Exe, $Tick) . $Lib   # was it there while DCS ran?
    $end = (Get-Date).AddMinutes(40); while ((Get-Date) -lt $end) { if (Get-Process DCS -ErrorAction SilentlyContinue) { "$(Get-Date -Format s)`trunning`t$(if ("$(Get-Fso $Exe)".Contains($FsoWord)) { 'ticked' } else { 'NOT TICKED' })" | Add-Content -LiteralPath $Tick; break }; Start-Sleep 1 } }
  $rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json"
} finally { if ($job) { $job | Stop-Job; $job | Remove-Job -Force }; $x = Restore-Fso $Record; Write-Host "FSO $(if ($x.ok) { 'OK' } else { 'NOT BACK' }): $($x.text)" }
exit $(if (-not $x.ok) { 6 } else { $rc })
