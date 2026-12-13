#Requires -Version 7
# fly-r12-i34mod.ps1 (2026-12-13): GitHub #34, the engine module LOADED vs NOT INSTALLED (never measured before: every
# "stock vs all" so far was the kill switch, which keeps the module loaded). 8 DCS starts, production module (engineDevMode
# off: the trial's own payload and the app's own ini, as a user has it), FG off, DLSS 5 off, every other feature that
# needs the module off in every arm, so the arms differ only in Engine Optimizations:
#   census F1:  cni1 cal1 cal2 cni2      heavy:  hni1 hal1 hal2 hni2      (ni = module not installed, al = as shipped)
# Per start: F2 lead, settle 12 s, ETW present capture 1 (20 s), [al: kill switch OFF], 5 s, capture 2 (20 s), [al: ON].
# Read-out (pre-registered in its docstring): readout_i34mod.py. ~55 min.
#   pwsh -NoProfile -File fly-r12-i34mod.ps1 -Trial <package> -Commit <sha prefix> [-CensusOnly] [-PreflightOnly] [-DryRun] [-Force]
param([string]$Trial = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\cand-r12d',
  [string]$Commit = 'bc3aec60', [switch]$CensusOnly, [string[]]$Only = @(), [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'i34mod'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = '@@LIVE@@\readout_i34mod.py'
# Off in every arm: everything else that installs the module (VrProfile.EngineModuleRequired) or adds a layer.
$Common = [ordered]@{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false; dlssImprovements = $false; depthBoost = $false
  farDepth = $false; binauralAudio = $false; colorMode = 'Off'; gazeDof = $false; gVision = $false; peripheryDlssPreset = 'Off'; focusDlssPreset = 0
  engineCpuOptInflate = $false; engineCpuOptTerrain = $false; engineCpuOptGroundRoutes = $false; engineCpuOptLowPowerPacer = $false; engineCpuOptSoundCull = $false
  engineDevMode = $false }
function Cap([int]$K) {
  (Step 'mark' @{ label = "etw $K" }),
  (Step 'sidescript' @{ script = '@@REPO@@\tools\etw\etwcap.ps1'; name = "etw-present$K"; seconds = 20; args = [ordered]@{ Profile = 'gpuqueue'; Export = 'later' } }),
  (Step 'wait' @{ seconds = 22 })
}
function I34Arm([string]$Name, [string]$Mission, [bool]$Module) {
  $st = @(Lead) + @(Mark 'settle' 12) + @(Cap 1)
  if ($Module) { $st += Step 'key' @{ vk = 122; mods = @(18, 16) } }   # Alt+Shift+F11: the engine kill switch (OFF)
  $st += Step 'watchdog' @{ item = $Item; reader = $Reader }
  $st += Step 'wait' @{ seconds = 5 }
  $st += @(Cap 2)
  $st += Step 'mark' @{ label = 'end' }
  if ($Module) { $st += Step 'key' @{ vk = 122; mods = @(18, 16) }; $st += Step 'wait' @{ seconds = 2 } }   # back ON
  $p = @{}; foreach ($k in $Common.Keys) { $p[$k] = $Common[$k] }; $p['engineOptimizations'] = $Module
  $a = New-Arm $Name $Mission $st $p
  $a | Add-Member -NotePropertyName fgMode -NotePropertyValue 'normal' -Force
  $a
}
$arms = @((I34Arm 'cni1' $Ramp $false), (I34Arm 'cal1' $Ramp $true), (I34Arm 'cal2' $Ramp $true), (I34Arm 'cni2' $Ramp $false))
if (-not $CensusOnly) { $arms += @((I34Arm 'hni1' $Heavy $false), (I34Arm 'hal1' $Heavy $true), (I34Arm 'hal2' $Heavy $true), (I34Arm 'hni2' $Heavy $false)) }
if ($Only.Count) { $arms = @($arms | Where-Object { $Only -contains $_.name }) }   # a re-fly of single starts (read with readout_i34mod.py --also)
$s = New-Scenario $Item 'GitHub #34: the engine module loaded (kill switch off, then on) vs not installed; census F1 and heavy, FG off, DLSS 5 off; ETW present intervals; readout_i34mod.py.' `
  'Quest 3 / Virtual Desktop (the users'' runtime); other scenes; costs under ~0.2 ms of interval.' $arms ([ordered]@{}) `
  @("$(@($arms).Count) DCS starts (ni al al ni per scene), production module (developer mode off)", 'ETW captures (elevated xperf, silent UAC) 2 x 20 s per start', 'Alt+Shift+F11 pressed twice into DCS in each al start', 'pilot profile copy (freeVram off, lowerMonitor off)') 'normal'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('hotkey: engine optimizations')
Test-Tools @{ 'census mission' = $Ramp; 'heavy mission' = $Heavy; 'etwcap.ps1' = (Join-Path $R12Repo 'tools\etw\etwcap.ps1') } @('readout_i34mod.py', 'readout_block4.py') @('key', 'sidescript')
# The app's own plan: ni deploys no DcsQvCull file, al does (trial CLI "preview": plans only, writes nothing to DCS).
foreach ($case in @(@{ n = 'ni'; m = $false }, @{ n = 'al'; m = $true })) {
  $pj = [ordered]@{}; foreach ($k in $Common.Keys) { $pj[$k] = $Common[$k] }; $pj['engineOptimizations'] = $case.m; $pj['freeVram'] = $false; $pj['lowerMonitor'] = $false
  $pf = Join-Path $Out "profile-$($case.n).json"; [IO.File]::WriteAllText($pf, ($pj | ConvertTo-Json), $Utf8)
  $txt = & $t.Cli preview --profile $pf --state (Join-Path $Out "state-$($case.n)") 2>&1 | Out-String
  $has = $txt -match 'DcsQvCull'
  Row "plan $($case.n): module $(if ($case.m) { 'deployed' } else { 'not deployed' })" $(if ($has -eq $case.m) { 'OK' } else { $soft }) "DcsQvCull in the preview: $has"
}
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
# Production module in every arm: no developer ini or payload (20261213-0911: the runner read the deployed DcsQvCull.ini for
# the developer ini and failed on the ni arm, which has none). The template's developer keys are removed after the fill.
$fj = Join-Path $Out "$Item.json"; $f = Get-Content -LiteralPath $fj -Raw | ConvertFrom-Json
$f.PSObject.Properties.Remove('engineDevIni'); $f.PSObject.Properties.Remove('engineIniPre')
foreach ($n in 'developerOptions', 'engineDevMode', 'engineDevPayloadPath', 'engineDevIniPath') { $f.profileOverrides.PSObject.Properties.Remove($n) }
$f.profileOverrides | Add-Member -NotePropertyName engineDevMode -NotePropertyValue $false -Force
[IO.File]::WriteAllText($fj, ($f | ConvertTo-Json -Depth 20), $Utf8)
# 20261213-0913: without the module there is no engine hook, so no rig autostart: FLY is clicked in every arm (as issue34 12-09).
$pj = Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json
foreach ($it in $pj.items) { $it | Add-Member -NotePropertyName clickFly -NotePropertyValue $true -Force }
[IO.File]::WriteAllText($pl, ($pj | ConvertTo-Json -Depth 10), $Utf8)
Row 'click to fly (every arm)' $(if (@((Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json).items | Where-Object { $_.clickFly -ne $true }).Count -eq 0) { 'OK' } else { 'FAIL' }) $pl
$chk = Get-Content -LiteralPath $fj -Raw | ConvertFrom-Json
Row 'production module (no developer ini / payload)' $(if (-not $chk.engineDevIni -and -not $chk.profileOverrides.engineDevPayloadPath -and $chk.profileOverrides.engineDevMode -eq $false) { 'OK' } else { 'FAIL' }) $fj
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live 'readout_i34mod.py'), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun
exit $rc
