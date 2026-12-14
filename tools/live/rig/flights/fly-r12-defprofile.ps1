#Requires -Version 7
# fly-r12-defprofile.ps1 (2026-12-13 evening, written before any flight; not run): r12f part 'defprofile', INTERACTIONS
# section 4 "the app's own default engine-on profile: never flown as such" (every rig ini is the pilot profile, which adds
# water skip, colour, Depth boost, far depth, the DLSS fixes). ONE start on heavy_germany_f4.miz with the app's LITERAL default
# profile plus Engine Optimizations: the profile overrides are every setting of a new VrProfile, taken at pre-flight from the
# package's own DcsVr.Core.dll (JsonData.ProfileNode(new VrProfile())), with engineOptimizations=true and nothing else
# changed; id / name / schemaVersion stay the pilot's (they change no deployed file). No hand-picked keys: what the defaults
# are is the package's answer. freeVram / lowerMonitor are false in the default (checked). No developer payload or ini, no
# engine pre-keys: the module reads the DcsQvCull.ini the app wrote (Write-Filled -NoDevIni). Lead, 'day 1' 70 s, F2 'ext' 50 s,
# F1 'day 2' 80 s. Read by readout_r12f.py --item defprofile with live\specs\defprofile.json (pre-registered). ~4 min of
# flight + the start (~10 min).
#   pwsh -NoProfile -File fly-r12-defprofile.ps1 -Trial <package> -Commit <sha prefix> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'defprofile'; $Arm = 'def'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_r12f.py'
$Spec = Join-Path $Live 'specs\defprofile.json'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('srv tail trim: setShaderResources and its 2 call sites checked')
# the spec reads the SRV tail trim on (a default part since 4fec9bad): a payload with the stand-in is too old for this part
if (Test-Path -LiteralPath $t.Payload) {
  $real = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)).Contains('srv tail trim: setShaderResources and its 2 call sites checked', [StringComparison]::Ordinal)
  Row 'payload has the real SRV tail trim' $(if ($real) { 'OK' } else { 'FAIL' }) $(if ($real) { 'built in' } else { 'PACKAGE TOO OLD for this part: the stand-in ("srv tail trim: not in this build"); the spec''s trim_on / trim_not_refused rows would FAIL' })
}
# The default profile, from the package that flies (a child pwsh: the DLL is not loaded into this process).
$core = Join-Path $Trial 'files\DcsVr.Core.dll'
$dump = Join-Path $Out 'default-profile.json'; $dini = Join-Path $Out 'default-engine-on-DcsQvCull.ini'
$ps = @"
`$ErrorActionPreference = 'Stop'
Add-Type -Path '$core'
`$n = [DcsVr.Core.JsonData]::ProfileNode([DcsVr.Core.VrProfile]::new())
[IO.File]::WriteAllText('$dump', `$n.ToJsonString())
`$p = [DcsVr.Core.JsonData]::Deserialize[DcsVr.Core.VrProfile]('{"engineOptimizations":true}')
[IO.File]::WriteAllText('$dini', [DcsVr.Core.ConfigurationWriters]::DcsQvCull(`$p, `$null, `$false, `$null))
"@
$o = & pwsh -NoProfile -Command $ps 2>&1 | Out-String
$def = $null; try { $def = Get-Content -LiteralPath $dump -Raw | ConvertFrom-Json } catch { }
Row 'default profile from the package' $(if ($def) { 'OK' } else { 'FAIL' }) $(if ($def) { "$(@($def.PSObject.Properties).Count) settings from $core -> $dump" } else { "could not take it from $core`: $($o.Trim())" })
$prof = [ordered]@{}
if ($def) {
  foreach ($p in $def.PSObject.Properties) { if ($p.Name -notin 'id', 'name', 'schemaVersion') { $prof[$p.Name] = $p.Value } }
  $prof['engineOptimizations'] = $true
  Row 'default: test flags already false' $(if ($def.freeVram -eq $false -and $def.lowerMonitor -eq $false) { 'OK' } else { 'FAIL' }) "freeVram=$($def.freeVram), lowerMonitor=$($def.lowerMonitor) (the rig rule needs both false; the default must give it, nothing is changed)"
  Row 'default: Engine Optimizations off before the switch' $(if ($def.engineOptimizations -eq $false) { 'OK' } else { 'WARN' }) "engineOptimizations=$($def.engineOptimizations) (INTERACTIONS: no preset turns it on)"
  Row 'default: no developer mode' $(if ($def.engineDevMode -eq $false -and $def.developerOptions -eq $false) { 'OK' } else { 'FAIL' }) "engineDevMode=$($def.engineDevMode), developerOptions=$($def.developerOptions)"
  Row 'default regime' 'INFO' "frameGen=$($def.frameGen), quadViews=$($def.quadViews), neuralRendering=$($def.neuralRendering), foveatedDlss=$($def.foveatedDlss), engineWaterSkip=$($def.engineWaterSkip), colorMode=$($def.colorMode), depthBoost=$($def.depthBoost), farDepth=$($def.farDepth), dlssImprovements=$($def.dlssImprovements)"
}
if (Test-Path -LiteralPath $dini) {
  $iniTxt = Get-Content -LiteralPath $dini -Raw
  # the 18 production features of perf_mon.h kFeatName and the status-line parts the spec reads must all be written on
  $want = [ordered]@{ AllocSlabs = '1'; BigModelPages = '1'; FrameHeapSlabs = '1'; PlainTriangleCounter = '1'; TaskQueueClock = '1'; ShaderTimeCache = '1'
    StreamDedupe = '1'; SkipSameConstantBuffer = '1'; CostWeights = '1'; PartitionBoost = '1'; ShadowInstancing = '1'; ShadowBatching = '1'
    ShadowPlanAsync = '1'; ShadowTextureSkip = '1'; ShadowRecorder = '1'; GBufferRecorder = '1'; SplitFilter = '1'; Mode = 'skip'
    BillboardVbSpread = '256'; BillboardPack = '272'; TreesByLimit = '3'; BillboardPinAtCreation = '1'; EarlyShaders = '3'; AsubGpuGrid = '1'; SrvTailTrim = '1'; PerceptionOnly = '0' }
  $miss = @($want.Keys | Where-Object { $iniTxt -notmatch "(?m)^$_=$([regex]::Escape($want[$_]))\s*$" })
  Row 'default engine-on ini = the spec''s expectation' $(if (-not $miss.Count) { 'OK' } else { 'FAIL' }) $(if ($miss.Count) { "the package's default writes otherwise: $($miss -join ', ') (spec defprofile.json was written for 18 features + 6 status parts + trim; rewrite it BEFORE the flight)" } else { "18 features, the 6 status parts' keys and SrvTailTrim=1 ($dini)" })
} else { Row 'default engine-on ini' 'FAIL' "not written: $dini" }
Test-Tools @{ 'heavy mission' = $Heavy; 'readout_r12f.py' = $Reader; 'defprofile spec' = $Spec; 'readout_logcheck.py (r12/integ)' = (Join-Path $R12Repo 'tools\live\readers\readout_logcheck.py') } @('readout_r12f.py', 'early_generic.py', 'readout_verify2933.py', 'readout_block1.py') @('orbit')

$st = @(Lead) + @(Mark 'day 1' 70) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' })
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2 ext' }; $st += Mark 'ext' 50
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1 back' }; $st += Mark 'day 2' 80
$st += Step 'mark' @{ label = 'end' }
$armObj = New-Arm $Arm $Heavy $st $null 30
$s = New-Scenario $Item 'defprofile (r12f; INTERACTIONS section 4): the app''s literal default profile + Engine Optimizations, as the app deploys it (no developer ini); heavy Germany; readout_r12f.py --item defprofile (specs\defprofile.json): 18/18 features on, the six status parts on/partial, SRV trim on, no latch / fault / part off, perf lines, clean exit.' `
  'Performance numbers; any setting the pilot changed from the defaults.' @($armObj) ([ordered]@{}) `
  @('1 DCS start (~10 min), heavy Germany', 'the default profile (FG off, Pimax native Quad Views, no DLSS 5) + Engine Optimizations', 'the pilot profile re-applied after') 'normal'
# the app's own deployment: no developer ini, no engine pre-keys, the default profile as the overrides
$s.PSObject.Properties.Remove('engineDevIni'); $s.PSObject.Properties.Remove('engineIniPre')
$s.profileOverrides = [pscustomobject]$prof
$s.PSObject.Properties.Remove('fgMode')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly -NoDevIni
$f = Get-Content -LiteralPath (Join-Path $Out "$Item.json") -Raw | ConvertFrom-Json
if ($def) {
  $diff = @($def.PSObject.Properties | Where-Object { $_.Name -notin 'id', 'name', 'schemaVersion', 'engineOptimizations' } | Where-Object { ($f.profileOverrides.($_.Name) | ConvertTo-Json -Compress -Depth 6) -ne ($_.Value | ConvertTo-Json -Compress -Depth 6) } | ForEach-Object Name)
  Row 'flown overrides = default + engineOptimizations' $(if (-not $diff.Count -and $f.profileOverrides.engineOptimizations -eq $true) { 'OK' } else { 'FAIL' }) $(if ($diff.Count) { "differ: $($diff -join ', ')" } else { "$(@($f.profileOverrides.PSObject.Properties).Count) settings" })
}
$py = & py -3 -I $Reader --sha 2>&1 | Out-String
Row 'reader / spec sha16' $(if ($py -match 'defprofile\.json' -and $py -notmatch 'BAD SPEC') { 'OK' } else { 'FAIL' }) (($py -split "`n" | Where-Object { $_ -match 'readout_r12f|defprofile' } | ForEach-Object { ($_ -split '\s+')[0] }) -join ' / ')
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--item', $Item, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun
exit $rc
