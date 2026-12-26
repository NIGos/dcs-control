#Requires -Version 7
# fly-r12-soak080.ps1 (2026-12-23, written before any flight of it): the closing soak of 0.8 on its final package. One start, about 22 min, from DCS's main menu, heavy Germany (F-4E parked).
# The profile is the package's own default (DcsVr.Core.dll, new VrProfile), so every lever stands as a new user gets it. Switched on beside it, because the default has them off and this soak is about them:
#   Engine Optimizations, CPU Boost, NVIDIA frame generation (Auto, its default) with foveated frame generation, which needs our Quad Views, and DLSS 5 so that the GPU is the limit.
#   Administrator rights (-Rights): 'pilot' (default) takes CPU Boost's own switch from the pilot's profile (on, 2026-12-23: SimHaptic, which runs as administrator, is moved too), and the rig starts the
#   helper elevated as the app does (no question on this PC). 'new': off, as a new user has it; SimHaptic then stays where it is and boost.log says so. Nothing else comes from the pilot's profile.
# The rig starts the package's own helper with the app's own arguments (DcsVr.Cli boost); boost-watch.ps1 looks from outside. No research key; only log intervals, and TreeCullCheck=1 for 40 s.
#   parked 1 (GPU limited, trees culled) - tree check - low and fast (camera at 250 m/s, about 125 m up, 2.4 km round the aircraft) - F10 - F2 - parked 2 - mission restart - parked 3
# Read by readout_soak080.py (the PASS rule is in its header).
#   pwsh -NoProfile -File fly-r12-soak080.ps1 -Trial <final package> -Commit <sha prefix> [-Fence 1|0: what the package must write for flow_fence_per_eye] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [ValidateSet(0, 1)][int]$Fence = 1, [ValidateSet('pilot', 'new')][string]$Rights = 'pilot', [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$MenuStart = $true
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = 'soak080'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_soak080.py'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @('tree cull status: %s', 'empty items lever: on, move=%.0f m flight=%d ahead=')
Test-MenuStart
# The profile and what the app would write for it, from the package that flies (a child: the DLL is not loaded here).
$core = Join-Path $Trial 'files\DcsVr.Core.dll'; $dump = Join-Path $Out 'profile.json'; $eng = Join-Path $Out 'as-written-DcsQvCull.ini'; $fg = Join-Path $Out 'as-written-ofxr.ini'
$on = [ordered]@{ engineOptimizations = $true; cpuBoost = $true; frameGen = 'Nvidia'; frameGenFoveated = $true; quadViews = 'QuadViewsFoveated'; neuralRendering = $true }
$mine = $(try { $d = Get-Content -LiteralPath (Join-Path $env:LOCALAPPDATA 'DcsControl\draft.json') -Raw | ConvertFrom-Json; if ($d.profile) { $d.profile } else { $d } } catch { $null })
$adm = $Rights -eq 'pilot' -and $mine -and [bool]$mine.boostElevated; $on.boostElevated = $adm
Row 'administrator rights of CPU Boost' $(if ($Rights -eq 'pilot' -and -not $mine) { 'FAIL' } else { 'OK' }) "$adm (-Rights $Rights)"
$ps = @"
`$ErrorActionPreference = 'Stop'; Add-Type -Path '$core'
`$n = [DcsVr.Core.JsonData]::ProfileNode([DcsVr.Core.VrProfile]::new()).ToJsonString() | ConvertFrom-Json
foreach (`$x in ('$($on | ConvertTo-Json -Compress)' | ConvertFrom-Json).PSObject.Properties) { `$n.(`$x.Name) = `$x.Value }
`$j = `$n | ConvertTo-Json -Depth 20; [IO.File]::WriteAllText('$dump', `$j)
`$p = [DcsVr.Core.JsonData]::Deserialize[DcsVr.Core.VrProfile](`$j)
[IO.File]::WriteAllText('$eng', [DcsVr.Core.ConfigurationWriters]::DcsQvCull(`$p, `$null, `$false, `$null))
[IO.File]::WriteAllText('$fg', [DcsVr.Core.ConfigurationWriters]::Ofxr(`$p, `$null))
"@
$said = (& pwsh -NoProfile -Command $ps 2>&1 | Out-String).Trim()
$def = $(try { Get-Content -LiteralPath $dump -Raw | ConvertFrom-Json } catch { $null })
Row 'default profile from the package' $(if ($def) { 'OK' } else { 'FAIL' }) $(if ($def) { "$(@($def.PSObject.Properties).Count) settings, switched on: $(@($on.Keys) -join ', ')" } else { $said })
$prof = @{}; if ($def) { foreach ($p in $def.PSObject.Properties) { if ($p.Name -notin 'id', 'name', 'schemaVersion', 'developerOptions', 'engineDevMode', 'engineDevPayloadPath', 'engineDevIniPath') { $prof[$p.Name] = $p.Value } } }
if ($prof.foveaSource -eq 'PimaxPlay') { foreach ($k in 'quadFocusScale', 'peripheralScale', 'foveaWidth', 'foveaHeight') { $prof.Remove($k) } }   # no effect then (New-Arm refuses them)
$prof.freeVram = $false; $prof.lowerMonitor = $false; $prof.diagnosticRecorder = $true
function Test-Written([string]$What, [string]$File, [string]$Key, [string]$Want) {
  $m = [regex]::Match($(if (Test-Path -LiteralPath $File) { Get-Content -LiteralPath $File -Raw } else { '' }), "(?m)^\s*$Key=(.*?)\s*$"); $v = $(if ($m.Success) { $m.Groups[1].Value } else { 'not written' })
  Row $What $(if ($v -eq $Want -or ($Want -eq '0' -and -not $m.Success)) { 'OK' } else { $soft }) "$Key=$v, want $Want"
}
Test-Written 'TreeCull is on by default' $eng 'TreeCull' '2'
Test-Written 'empty items on by default' $eng 'EmptyItemSkip' '1'
Test-Written 'empty items in flight' $eng 'EmptyItemSkipFlight' '1'
Test-Written 'a fence per eye' $fg 'flow_fence_per_eye' "$Fence"
$word = [Text.Encoding]::Latin1.GetString([Text.Encoding]::Unicode.GetBytes("Moved to DCS's common cores"))
$has = (Test-Path -LiteralPath $core) -and [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($core)).Contains($word, [StringComparison]::Ordinal)
Row 'CPU Boost moves Razer and SimHaptic (6800680d)' $(if ($has) { 'OK' } else { $soft }) $(if ($has) { 'in the package' } else { 'PACKAGE TOO OLD' })
Row 'no earlier CPU-set move left open' $(if (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'l1-cpusets.json')) { 'FAIL' } else { 'OK' }) 'l1-cpusets.json'

function View([string]$V, [string]$L) { Step 'orbit' @{ cmd = [ordered]@{ view = $V; mode = 'off' }; label = $L } }
$dist = 2400; $el = 3; $rate = [Math]::Round(250 / ($dist * [Math]::Cos($el * [Math]::PI / 180)) * 180 / [Math]::PI, 4)
$st = @(Lead) + @(Mark 'settle' 45) + @(Mark 'parked 1' 200) + @(Step 'mark' @{ label = 'gate' }) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_soak080.py' })
$st += @(KeyStep 'D3D' @{ TreeCullCheck = '1' }) + @(Mark 'tree check' 40) + @(Step 'mark' @{ label = 'tree check over' }) + @(KeyStep 'D3D' @{ TreeCullCheck = '0' }) + @(Step 'wait' @{ seconds = 3 })
$st += @(Step 'orbit' @{ cmd = [ordered]@{ view = 'free'; mode = 'setpos'; az0 = 0; rate = $rate; el = $el; dist = $dist }; label = 'low and fast' }) + @(Mark 'low' 110)
# F10 writes no perf line: the longer interval keeps the rig's own watch from taking that for a hang (as eifflight)
$st += @(KeyStep 'Log' @{ PerfIntervalSec = '20' }) + @(Step 'orbit' @{ cmd = [ordered]@{ view = 'none'; mode = 'off'; once = '15' }; label = 'F10' }) + @(Mark 'map' 20)
$st += @(View 'air' 'F2') + @(Mark 'outside' 20) + @(KeyStep 'Log' @{ PerfIntervalSec = '2' }) + @(View 'cockpit' 'F1') + @(Mark 'parked 2' 80)
$st += Step 'restart' @{ label = 'r1'; timeoutSec = 150; view = 'cockpit'; awakeSec = 40 }
$st += @(Mark 'settle 2' 45) + @(Mark 'parked 3' 170) + @(Step 'mark' @{ label = 'end' })
$arm = New-Arm 'soak' $Heavy $st $prof 90
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' } }
$s = New-Scenario $Item 'The closing soak of 0.8: no crash, no lever off that should run, picture checks without a difference, late images, CPU Boost on Razer and SimHaptic (readout_soak080.py).' `
  'Any gain; how it looks; other maps and aircraft.' @($arm) $pre @('1 DCS start from the main menu, 1 mission restart, 1 F10 visit', 'CPU Boost of the package moves Razer and SimHaptic by CPU sets while DCS runs and puts them back', "the package's default profile for this flight, the pilot's profile put back by the rig") 'pilot'
foreach ($k in $prof.Keys) { if ($k -notlike 'engineDev*') { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force } }
$s | Add-Member -NotePropertyName boostAsProfile -NotePropertyValue $true -Force
Row 'the rig can start the helper as the profile says' $(if (Select-String -LiteralPath (Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1') -SimpleMatch '$Sc.boostAsProfile' -Quiet) { 'OK' } else { 'FAIL' }) 'boostAsProfile'
Test-Tools @{ 'heavy mission' = $Heavy; 'boost-watch.ps1' = (Join-Path $Live 'boost-watch.ps1'); 'l1-cpusets.ps1' = (Join-Path $Live 'l1-cpusets.ps1') } @('readout_soak080.py', 'readout_rcsmoke.py', 'readout_verify2933.py') @('restart', 'orbit', 'engineini', 'watchdog')
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
$min = [double](Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json).items[0].minutes
Row 'no longer than 25 min' $(if ($min -le 25) { 'OK' } else { 'FAIL' }) "$min min"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @($Reader, '--run', '@@ROUND@@', '--fence', "$Fence") + $(if ($adm) { '--elevated' })
if ($DryRun) { exit (Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -DryRun) }
$tsv = Join-Path $Out 'boost-watch.tsv'; $stop = Join-Path $Out 'boost-watch.stop'; $log = Join-Path $env:LOCALAPPDATA 'DcsControl\boost\boost.log'
$w = Start-Process pwsh -WindowStyle Hidden -PassThru -ArgumentList '-NoProfile', '-NonInteractive', '-File', "`"$(Join-Path $Live 'boost-watch.ps1')`"", '-Out', "`"$tsv`"", '-Stop', "`"$stop`""
try {
  $rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-$Item.json" -AfterRig {
    param($Round) Start-Sleep -Seconds 25                    # two looks more, with DCS and the helper gone
    Copy-Item -LiteralPath $tsv -Destination $Round; Get-Content -LiteralPath $log -Tail 400 | Set-Content -LiteralPath (Join-Path $Round 'boost.log') -Encoding utf8
  }
} finally { New-Item -ItemType File -Force $stop | Out-Null; [void]$w.WaitForExit(30000) }
exit $rc
