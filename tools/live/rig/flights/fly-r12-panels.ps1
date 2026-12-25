#Requires -Version 7
# fly-r12-panels.ps1 (2026-12-17): OFXR 0241 (GitHub #79), two quad layers of our own test layer beside the Smoothness
# buffer, F-16 on autopilot, DLSS 5 on, Auto with Only when needed. Two starts: 'off' ([ofxr] cadence_accountable=0: the pacing before 0241)
# and 'on' (1, the default), the same OFXR DLL (-OfxrDll: the package's own, which has 0241). No other program's panel. Read by readout_panels.py; the rules are
# in its header. 'on' is flown whatever 'off' shows, and judged for harm in any case. About 21 min with both loads and exits.
# Both start from DCS's menu and stay 30 s in it: 1X comes there 12 to 16 s after the menu stands, and the mission's load leaves 1X (adaptive_switch 11), as in
# the report. Round 20261217-0517 left it on missed slots (9): after that Auto does not go to 3X for them, so nearly every first synthetic was late (the first
# half of the fault) and 3X did not come (the second half). No outside view for the same reason: it is light enough for 1X.
# Round 20261217-0328: DLSS 5 off, 90 fps without generated frames, NO DATA. DLSS 5 on keeps this scene at 2X (soak 20261214-0434: 139 of 144 windows).
#   py -3 -I readout_panels.py --check <a log of the report> <a log of ours>
#   pwsh -NoProfile -File fly-r12-panels.ps1 -Trial <package> -Commit <sha prefix> -OfxrDll <dll> -Panel <XR_APILAYER_RIG_panel.json> [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [Parameter(Mandatory)][string]$OfxrDll, [Parameter(Mandatory)][string]$Panel,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$MenuStart = $true
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'panels'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_panels.py'
$Air = Join-Path $Live 'missions\qvbench_i23_f16_ap_nomap.miz'
$MenuHold = 30
function Panels([int]$V) { Step 'copyini' @{ file = 'ofxr\ofxr_bridge.ini'; section = 'rig'; set = [ordered]@{ panels = "$V" } } }
function New-Schedule {
  # the panels are there from DCS's first frame on (RIGPANEL_DEFAULT), as in the report: a queue filled before them would hide the fault
  $s = @(Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }) + @(Step 'wait' @{ seconds = 25 }) + @(StartCheck 'rampfg') + @(Mark 'with 1' 45)
  $s += Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_panels.py'; plan = 'gate' }
  $s += Panels 0; $s += Mark 'without 1' 45
  $s += Panels 1; $s += Mark 'with 2' 60
  $s += Panels 0; $s += Mark 'without 2' 40
  $s
}
$prof = @{ frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; frameGenPassThrough = 'PreferRefresh'; frameGenDeepPipeline = $true; neuralRendering = $true; diagnosticRecorder = $true; diagnosticFrameRecords = $true }
$arms = foreach ($v in 0, 1) {
  $a = New-Arm $(if ($v) { 'on' } else { 'off' }) $Air (New-Schedule) $prof 60
  $a.options = @($true)                                             # the rig flies -OfxrDll in an option-ON start only
  $a | Add-Member -NotePropertyName ofxr -NotePropertyValue ([pscustomobject]@{ cadence_accountable = "$v"; cadence_preference = '2'; deep_pipeline = '1'; pipelined_deep_hold = '1' })
  $a
}
$suite = [ordered]@{ HoldPose = '1'; PoseRotateDps = '0'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'
  SrvSpanCount = '0'; BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = $suite; Governor = [ordered]@{ Enabled = '0' } }
$sc = New-Scenario $Item 'panels: OFXR 0241 off / on with two quad layers of the rig beside the Smoothness buffer, Auto, F-16 in the air, DLSS 5 on, from the main menu; readout_panels.py (share of frames at 3X, late first synthetics, fps, from the OFXR flight log).' `
  'A 72 Hz headset; OpenKneeboard itself; how it looks.' $arms $pre `
  @('2 DCS starts, F-16 on autopilot', 'two small half-transparent panels low in the view, on and off', 'the flown copy''s OFXR DLL replaced, its ofxr_bridge.ini [rig] panels written live') 'pilot'
$sc.tapEnv | Add-Member -NotePropertyName RIGPANEL_DEFAULT -NotePropertyValue '1' -Force
$sc | Add-Member -NotePropertyName menuHoldSec -NotePropertyValue $MenuHold -Force
$sc | Add-Member -NotePropertyName layerInsert -NotePropertyValue @([pscustomobject]@{ manifest = $Panel; before = 'XR_APILAYER_DCSVR_pupil_shift' }) -Force

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$txt = $(if (Test-Path -LiteralPath $OfxrDll) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($OfxrDll)) } else { '' })
Row 'the OFXR DLL to fly' $(if ($txt.Contains(('cadence_accountable'.ToCharArray() -join "`0"), [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) "$OfxrDll $(if ($txt) { (Sha $OfxrDll).Substring(0, 12) })"
$own = @(Get-ChildItem -LiteralPath (Join-Path $Trial 'files\components') -Recurse -File -Filter 'XR_APILAYER_XRFrameBridge*.dll' | Where-Object { $txt -and (Sha $_.FullName) -eq (Sha $OfxrDll) })
Row 'it is the package''s own, the one that would ship' $(if ($own.Count) { 'OK' } else { 'FAIL' }) ''
$pj = $(if (Test-Path -LiteralPath $Panel) { Get-Content -LiteralPath $Panel -Raw | ConvertFrom-Json })
Row 'the panel layer' $(if ($pj -and $pj.api_layer.name -eq 'XR_APILAYER_RIG_panel' -and (Test-Path -LiteralPath $pj.api_layer.library_path)) { 'OK' } else { 'FAIL' }) $Panel
$kb = @(Get-Process -Name 'OpenKneeboard*' -ErrorAction SilentlyContinue)
Row 'OpenKneeboard closed' $(if ($kb.Count) { $soft } else { 'OK' }) ''
Test-Tools @{ 'air mission' = $Air } @('readout_panels.py', 'start_check.py', 'readout_verify2933.py') @('startcheck', 'watchdog', 'copyini', 'orbit', 'engineini')
Row 'rig runner has menuHoldSec' $(if (Select-String -LiteralPath (Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1') -SimpleMatch '$Sc.menuHoldSec' -Quiet) { 'OK' } else { 'FAIL' }) "$MenuHold s"
Row 'rig runner has layerInsert' $(if (Select-String -LiteralPath (Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1') -SimpleMatch '$Sc.layerInsert' -Quiet) { 'OK' } else { 'FAIL' }) ''
$sha = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::Latin1.GetBytes([Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($Reader)).Replace("`r`n", "`n")))).ToLowerInvariant().Substring(0, 16)
$ck = Join-Path $Live "$Item\check-$sha.json"
$cv = $(if (Test-Path -LiteralPath $ck) { [string](Get-Content -LiteralPath $ck -Raw | ConvertFrom-Json).verdict } else { 'not run' })
Row 'the reader passed its check on the report and on ours' $(if ($cv -eq 'PASS') { 'OK' } else { 'FAIL' }) "$cv ($ck)"
$pl = Write-Filled $Item $sc $Out $t.Payload -PreflightOnly:$PreflightOnly
$p = Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json
$p.items[0] | Add-Member -NotePropertyName ofxrDll -NotePropertyValue $OfxrDll -Force
[IO.File]::WriteAllText($pl, ($p | ConvertTo-Json -Depth 6), $Utf8)
$f = Get-Content -LiteralPath ([string]$p.items[0].scenario) -Raw | ConvertFrom-Json
$plan = @($f.arms | ForEach-Object { "$($_.name):$($_.ofxr.cadence_accountable):$(@($_.schedule | Where-Object do -eq 'copyini' | ForEach-Object { $_.set.panels }) -join '')" }) -join ' '
Row 'the plan' $(if ($plan -eq 'off:0:010 on:1:010' -and $f.menuStart -and $f.menuHoldSec -eq $MenuHold) { 'OK' } else { 'FAIL' }) $plan
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @($Reader, '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
