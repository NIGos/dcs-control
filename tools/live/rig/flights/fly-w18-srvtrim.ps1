#Requires -Version 7
# fly-w18-srvtrim.ps1 (2026-12-11): the W-18 srvtrim_stv start, exactly as pre-registered in readout_srvtrim.py's docstring
# (w18-srv-tail-trim worktree, copied unchanged to live\). ONE start: heavy_germany_f4.miz, FG off, DLSS 5 off, uncapped,
# HoldPose, F2 15 s / F1 10 s lead, the start keys of block5\cum_heavy.json, [Model] SrvTailTrim 0, [Suite]
# SrvTailTrimVerify 1 / SrvTailTrimVerifySec 120 and every other suite item 0. Schedule: settle 20 s; mark "verify suite",
# one suite run (the rig's 'suite' step), wait for its end (<= 180 s); A/A 2 x 45 s at key 0; 24 x 40 s ABBA (off on on off
# on off off on, x3), [Model] SrvTailTrim live; key 0; "end". The research payload (dev build, sha e1905bc3...) is deployed
# for this start only through engineDevPayloadPath (live\engine-srvtrim\payload\); the next start uses its own payload and
# the rig re-applies the pilot profile at the end.
#   pwsh -NoProfile -File fly-w18-srvtrim.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [string]$Payload = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\w18-srv-tail-trim\artifacts\native\dcsqvcull-dev\DcsQvCullPayload.dll',
  [string]$PayloadSha = 'e1905bc3098f1f3688d7960dcba116ab02550ea3b55d75fb238d676cd2e3d9b0',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $R12Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\w18-srv-tail-trim'
$Item = 'srvtrim'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
function Trim([string]$v) { KeyStep 'Model' @{ SrvTailTrim = $v } }
$st = @(Lead) + @(Mark 'settle' 20)
$st += Step 'mark' @{ label = 'verify suite' }
$st += Step 'suite' @{}
$st += Step 'waitsuite' @{ seconds = 180 }
$st += @(Trim '0') + @(Mark 'aa 1' 45) + @(Mark 'aa 2' 45)
$pat = @('off', 'on', 'on', 'off', 'on', 'off', 'off', 'on')
$prev = 'off'; $k = 0
for ($r = 0; $r -lt 3; $r++) {
  foreach ($s in $pat) {
    $k++
    if ($s -ne $prev) { $st += Trim $(if ($s -eq 'on') { '1' } else { '0' }) }
    $st += Step 'mark' @{ label = "block $k $s" }
    if ($k -eq 3) { $st += Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_srvtrim.py' } }
    $st += Step 'wait' @{ seconds = 40 }
    $prev = $s
  }
}
$st += @(Trim '0') + @(Step 'mark' @{ label = 'end' })
$arm = New-Arm 'stv' $Heavy $st @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false } 300
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }
  Suite = [ordered]@{ HoldPose = '1'; SrvTailTrimVerify = '1'; SrvTailTrimVerifySec = '120'; BenchEngine = '0'; GpuPassTiming = '0'; FrameStartGap = '0'; SrvSpanCount = '0'; BenchSrvTailTrim = '0' }
  Model = [ordered]@{ SrvTailTrim = '0' }; D3D = $cum.engineIniPre.D3D; RtMeasure = $cum.engineIniPre.RtMeasure }
$s = New-Scenario $Item 'W-18 srvtrim_stv (readout_srvtrim.py, pre-registered in its docstring): verify phase 120 s, A/A 2 x 45 s, 24 x 40 s ABBA [Model] SrvTailTrim 0/1, heavy, FG off, DLSS 5 off, HoldPose.' `
  'The pilot regime (FG / DLSS 5); other content (cockpit close-up, F10, restarts) for the verify.' @($arm) $pre @('1 DCS start (~27 min)', 'research payload (dev build) for this start only', 'one test-suite run (verify phase, 120 s)') 'normal'
$s.profileOverrides | Add-Member -NotePropertyName frameGen -NotePropertyValue 'Off' -Force
$s.profileOverrides | Add-Member -NotePropertyName neuralRendering -NotePropertyValue $false -Force
$s.profileOverrides | Add-Member -NotePropertyName foveatedDlss -NotePropertyValue $false -Force

Write-Host "== pre-flight $Item (trial $Trial, payload $Payload)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$psha = $(if (Test-Path -LiteralPath $Payload) { Sha $Payload } else { '' })
Row 'research payload sha' $(if ($psha -eq $PayloadSha) { 'OK' } else { 'FAIL' }) "$Payload ($psha)"
$hay = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($Payload)); $hay16 = [Text.Encoding]::Unicode.GetString([IO.File]::ReadAllBytes($Payload))
Row "payload has 'SrvTailTrim'" $(if ($hay.Contains('SrvTailTrim') -or $hay16.Contains('SrvTailTrim')) { 'OK' } else { 'FAIL' }) ''
Test-Tools @{ 'heavy mission' = $Heavy; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json') } @('readout_srvtrim.py', 'readout_refly.py') @('suite', 'waitsuite', 'engineini')
Row 'start keys = cum_heavy D3D + RtMeasure' $(if ($cum.engineIniPre.D3D.BillboardPack -eq '272' -and $cum.engineIniPre.D3D.SubmitThread -eq '0' -and $cum.engineIniPre.D3D.TreesByLimit -eq '0' -and $cum.engineIniPre.RtMeasure.EmptySkip2 -eq '0') { 'OK' } else { 'FAIL' }) ($cum.engineIniPre.D3D | ConvertTo-Json -Compress)
$nb = @($st | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ (on|off)$' }).Count
Row 'ABBA blocks' $(if ($nb -eq 24) { 'OK' } else { 'FAIL' }) "$nb blocks of 40 s"
$pl = Write-Filled $Item $s $Out $Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live 'readout_srvtrim.py'), '--run', '@@ROUND@@', '--engine-dir', $Live, '--heavy-mission', (Split-Path $Heavy -Leaf)) "readout-$Item.json" -DryRun:$DryRun
exit $rc
