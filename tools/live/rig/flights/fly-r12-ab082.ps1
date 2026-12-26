#Requires -Version 7
# fly-r12-ab082.ps1 (2026-12-26, written before any flight of it): did the clean-up cost frame time? The final engine module against beta 3's in ONE start of DCS, about 15 min (22 when four pairs leave it open).
# Rules: readout_ab082.py. Not a blocker of the release: the clean-up is meant to change nothing, and close082 says whether it works; this says whether it is as fast.
# Two starts would scatter by more than the 0.15 ms asked for; inside one start the loader's own hot reload changes the module (swap-payload.ps1), as fly-r12-close082.ps1 proves before it.
# Scene and switches as fly-r12-levers.ps1 -Scene heavy with "shipped" levers: frame generation and DLSS 5 off, the view still, governor off, the pilot's extras off. ComputeCull is 0 for both: it needs shaders that
# are recorded when DCS starts, so a changed module could not have it and the first one could.
# 65 s behind each change (unclaimed places go back 60 s after a start), then 30 s blocks: beta3 | final final | beta3 beta3 | final final | beta3 = 4 pairs, 5 changes. A look then: PASS or FAIL ends the start, OPEN flies 4 pairs more.
#   pwsh -NoProfile -File fly-r12-ab082.ps1 -Trial <final package> -Commit <sha prefix> [-Reference <beta 3 package>] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Reference = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\view-fixes\artifacts\release\DcsControl-0.8.2-beta3-win-x64',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = 'ab082'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun; $Reader = 'readout_ab082.py'
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Looks = 3   # the start, the first change, the answer after four pairs (fly-r12-lib.ps1 allows one otherwise)
Write-Host "== pre-flight $Item (trial $Trial, commit $Commit, against $Reference)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$refPay = Join-Path $Reference 'files\components\dcsqvcull\DcsQvCullPayload.dll'
Row 'beta 3''s module' $(if (Test-Path -LiteralPath $refPay) { 'OK' } else { 'FAIL' }) $refPay
$same = (Test-Path -LiteralPath $refPay) -and (Test-Path -LiteralPath $t.Payload) -and (Sha $refPay) -eq (Sha $t.Payload)
Row 'two different modules' $(if ($same) { $soft } else { 'OK' }) $(if ($same) { 'the same file: nothing to compare (right for a dry run with beta 3 itself)' } else { '' })
# Both modules read one settings file, the final package's: what beta 3's app would write otherwise is named here.
$ini = foreach ($p in $Trial, $Reference) {
  $o = & pwsh -NoProfile -Command "Add-Type -Path '$(Join-Path $p 'files\DcsVr.Core.dll')'; [DcsVr.Core.ConfigurationWriters]::DcsQvCull([DcsVr.Core.VrProfile]::new(), `$null, `$false, `$null)" 2>&1 | Out-String
  $sec = ''; $h = @{}; foreach ($l in $o -split "`r?`n") { if ($l -match '^\[(\w+)\]') { $sec = $Matches[1] } elseif ($l -match '^\s*(\w+)=(.*?)\s*$') { $h["$sec/$($Matches[1])"] = $Matches[2] } }; $h
}
$d = @(@($ini[0].Keys) + @($ini[1].Keys) | Sort-Object -Unique | Where-Object { $ini[0][$_] -ne $ini[1][$_] } | ForEach-Object { "$_ $(if ($ini[1].ContainsKey($_)) { $ini[1][$_] } else { '-' })->$(if ($ini[0].ContainsKey($_)) { $ini[0][$_] } else { '-' })" })
Row 'both apps write the same engine settings' $(if ($ini[0].Count -lt 40) { 'WARN' } elseif ($d.Count) { 'WARN' } else { 'OK' }) $(if ($d.Count) { "beta 3 -> final: $($d -join ', '): the module of beta 3 flies here with the final's" } else { "$($ini[0].Count) keys" })

$mod = Join-Path $Live "engine-$Item\payload\DcsQvCullPayload.dll"; $script:n = 0
function Swap([string]$To) { (Step 'mark' @{ label = "swap to $To" }), (Step 'sidescript' @{ script = '@@LIVE@@\swap-payload.ps1'; name = "swap-$($script:n)-$To.txt"; seconds = 10; args = [pscustomobject]@{ Source = $(if ($To -eq 'final') { $t.Payload } else { $refPay }); Target = $mod } }), (Step 'wait' @{ seconds = 65 }) }
function Blocks([string]$W, [int]$N) { for ($i = 0; $i -lt $N; $i++) { $script:n++; Mark "ab $($script:n) $W" 30 } }
function Look([string]$Plan, [string]$End = '') { $w = @{ item = $Item; reader = "@@LIVE@@\$Reader"; plan = $Plan }; if ($End) { $w['endOn'] = $End }; Step 'watchdog' $w }
$st = @(Lead) + @(Mark 'settle' 25) + @(Look 'start') + @(Swap 'beta3') + @(Look 'swap')
$st += @(Blocks 'beta3' 1) + @(Swap 'final') + @(Blocks 'final' 2) + @(Swap 'beta3') + @(Blocks 'beta3' 2) + @(Swap 'final') + @(Blocks 'final' 2) + @(Swap 'beta3') + @(Blocks 'beta3' 1)
$st += @(Step 'mark' @{ label = 'half' }) + @(Look 'half' 'ab082:'); $half = @($st).Count
$st += @(Swap 'final') + @(Blocks 'final' 1) + @(Swap 'beta3') + @(Blocks 'beta3' 2) + @(Swap 'final') + @(Blocks 'final' 2) + @(Swap 'beta3') + @(Blocks 'beta3' 2) + @(Swap 'final') + @(Blocks 'final' 1) + @(Mark 'end' 3)
$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false; colorMode = 'Off' }
foreach ($k in 'engineCpuOptInflate', 'engineCpuOptTerrain', 'engineCpuOptGroundRoutes', 'engineCpuOptLowPowerPacer', 'cpuBoost', 'gazeDof', 'gVision', 'binauralAudio', 'depthBoost', 'farDepth', 'peripheryStability', 'dlssImprovements') { $prof[$k] = $false }
$arm = New-Arm 'ab' $Heavy $st $prof 60
$arm | Add-Member -NotePropertyName simHead -NotePropertyValue 'mode=fixed;x=0;y=0' -Force; $arm | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10' }; D3D = [ordered]@{ SmallExactLogSec = '2'; ComputeCull = '0' }; Suite = [ordered]@{ HoldPose = '1' }; Governor = [ordered]@{ Enabled = '0' } }
$s = New-Scenario $Item 'Frame interval of the final engine module minus beta 3''s, changed by hot reload in one start (readout_ab082.py).' 'The picture; frame generation and DLSS 5; an aircraft that moves; ComputeCull; other scenes.' @($arm) $pre `
  @('1 DCS start', "the engine module changed 5 to 10 times while DCS runs (this flight's own copy)", 'FG off, DLSS 5 off') 'normal'
foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }
Test-Tools @{ 'mission' = $Heavy; 'swap-payload.ps1' = (Join-Path $Live 'swap-payload.ps1') } @($Reader) @('engineini', 'sidescript', 'watchdog')
Row 'the rig can end at an answer' $(if (Select-String -LiteralPath (Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1') -SimpleMatch '$A.endOn' -Quiet) { 'OK' } else { 'FAIL' }) 'endOn'
$self = & py -3 -I -X utf8 (Join-Path $Live $Reader) --selftest 2>&1 | Out-String; Row 'reader self-test' $(if ($LASTEXITCODE) { 'FAIL' } else { 'OK' }) $self.Trim()
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
$len = { param($x) 104 + 15 + [int](@($x | Where-Object do -eq 'wait') | Measure-Object seconds -Sum).Sum + 1.5 * @($x | Where-Object { $_.do -notin 'mark', 'wait' }).Count + 15 + 80 + 25 }
$a = [Math]::Round((& $len $st[0..($half - 1)]) / 60, 1); $b = [Math]::Round((& $len $st) / 60, 1)
$j = Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json; $j.items[0].minutes = $b; [IO.File]::WriteAllText($pl, ($j | ConvertTo-Json -Depth 6), $Utf8)
Row 'length from start to end' $(if ($b -le 26) { 'OK' } else { 'FAIL' }) "about $a min with an answer after four pairs, $b min without"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = 1
try { $rc = Invoke-Flight $Item $t.Cli $pl $Out @('-X', 'utf8', (Join-Path $Live $Reader), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun -AfterRig { param($Round) Copy-Item -LiteralPath $t.Payload -Destination $mod -Force } }   # the receipt names the final module, whatever was changed last
finally { if (-not $DryRun -and -not (Get-Process DCS -ErrorAction SilentlyContinue)) { Copy-Item -LiteralPath $t.Payload -Destination $mod -Force -ErrorAction SilentlyContinue } }
exit $rc
