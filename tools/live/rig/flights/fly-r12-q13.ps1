#Requires -Version 7
# fly-r12-q13.ps1 (2026-12-13, written before any flight): queue Q13, the Cheeky transport worker GAIN on DCS 2.9.33 with an
# r12 package, read by readout_refly.py --item a1live (rule pre-registered 12-09 in its docstring, c172cf1908c09f6a; the
# labelled "q13" note of 2026-12-13 changes no rule: reader 25a6e8fb663957ab). The scenario is refly\a1live.json as flown on
# r9 (round 20261209-1528): arm a1v ONLY by default (a1fg, the REPORT arm on the ramp with FG, with -WithA1fg):
#   heavy_germany_f4.miz, FG off, DLSS 5 on (neuralRendering true: the worker exists only with DLSS 5), freeVram /
#   lowerMonitor false, keepDcsFront, Cheeky DcsTransportWorker 0 at the start (the r12 app writes 1 with DLSS 5; the rig's
#   cheekyIni overwrites the deployed ini after the apply), lead, settle 20 s, A/A 2 x 45 s, 24 x 40 s ABBA switched live
#   (cheekyini), post 0 / post 1 shots + headset captures, watchdog at block 3. ~23 min with load and exit (a1fg +~10 min).
# Payload: the package's own (engineDevMode with a copy in live\engine-q13\payload, as every r12 item). Nothing is
# hard-wired to one package: -Trial / -Commit name it.
#   pwsh -NoProfile -File fly-r12-q13.ps1 -Trial <package> -Commit <sha prefix> [-WithA1fg] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$WithA1fg,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'q13'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_refly.py'
$ReaderSha = '25a6e8fb663957ab'      # readout_refly.py with the q13 note (2026-12-13); the rule is c172cf1908c09f6a's
$Src = Join-Path $Live 'refly\a1live.json'

$s = Get-Content -LiteralPath $Src -Raw | ConvertFrom-Json
$keep = @('a1v') + $(if ($WithA1fg) { @('a1fg') })
$s.arms = @($s.arms | Where-Object { $_.name -in $keep })
$s.flyOrder = @($keep)
foreach ($a in $s.arms) {
  if ($a.mission -eq '@@HEAVY_MISSION@@') { $a.mission = $Heavy }
  if (-not $a.estSeconds) { $a | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int]$a.seconds + 60) -Force }
}
$s.mission = $Heavy
$s.seconds = ($s.arms | Measure-Object seconds -Maximum).Maximum
$s.keepDcsFront = $true
$s.measures = 'Q13 (fly-r12-q13.ps1): ' + $s.measures

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit, arms $($keep -join ','))"
Test-Machine $soft
$t = Test-Trial $Trial @()
Test-Tools @{ 'heavy mission' = $Heavy; 'refly\a1live.json' = $Src; 'readout_factorial.py' = (Join-Path $Live 'readout_factorial.py'); 'cheeky_lines.py' = (Join-Path $Live 'cheeky_lines.py') } @('readout_refly.py', 'readout_block3.py', 'readout_factorial.py', 'capcheck.py', 'cheeky_lines.py') @('cheekyini', 'shot', 'capture')
$rs = Sha $Reader
Row 'reader readout_refly.py' $(if ($rs.StartsWith($ReaderSha)) { 'OK' } else { 'WARN' }) "sha $($rs.Substring(0, 16)) (registered with the q13 note: $ReaderSha)"
# the worker's log lines in the package's Cheeky (the read-out's engagement proof)
$ck = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components\cheeky-focus') -Recurse -File -Include *.dll -ErrorAction SilentlyContinue)
foreach ($want in 'focus evaluations off the render thread', 'live reload: applied', 'warm-start gate') {
  $hit = @($ck | Where-Object { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_.FullName)).Contains($want, [StringComparison]::Ordinal) })
  Row "Cheeky string '$want'" $(if ($hit.Count) { 'OK' } elseif ($want -eq 'warm-start gate') { 'WARN' } else { 'FAIL' }) $(if ($hit.Count) { ($hit | ForEach-Object Name) -join ', ' } else { "not in $($ck.Count) Cheeky DLL(s)" })
}
$v = @($s.arms | Where-Object name -eq 'a1v')[0]
$po = $v.profileOverrides
Row 'a1v regime' $(if ($po.neuralRendering -eq $true -and [string]$po.frameGen -eq 'Off' -and $v.mission -eq $Heavy -and [string]$v.cheekyIni.DcsTransportWorker -eq '0') { 'OK' } else { 'FAIL' }) "DLSS 5 $($po.neuralRendering), FG $($po.frameGen), $(Split-Path $v.mission -Leaf), start worker $($v.cheekyIni.DcsTransportWorker)"
# the worker value in effect at every A/A / block / post mark (as run-refly.ps1): off at aa and off blocks, 1 in on blocks
$cur = '0'; $wrong = @(); $nb = 0; $non = 0
foreach ($x in @($v.schedule | Sort-Object { [double]$_.at })) {
  if ($x.do -eq 'cheekyini' -and $null -ne $x.set.DcsTransportWorker) { $cur = [string]$x.set.DcsTransportWorker }
  if ($x.do -eq 'mark') {
    $l = [string]$x.label; $want = $null
    if ($l -match '^block \d+ on$') { $nb++; $non++; $want = '1' } elseif ($l -match '^block \d+ off$') { $nb++; $want = '0' } elseif ($l -match '^aa [12]$') { $want = '0' } elseif ($l -match '^post (\d)$') { $want = $Matches[1] }
    if ($null -ne $want -and $cur -ne $want) { $wrong += "$l=$cur (want $want)" }
  }
}
Row 'a1v ABBA schedule' $(if ($nb -eq 24 -and $non -eq 12 -and -not $wrong.Count) { 'OK' } else { 'FAIL' }) "$nb blocks ($non on)$(if ($wrong.Count) { '; ' + ($wrong -join ', ') })"
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @($Reader, '--run', '@@ROUND@@', '--item', 'a1live', '--heavy-mission', (Split-Path $Heavy -Leaf))
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra 'readout-refly-a1live.json' -DryRun:$DryRun
exit $rc
