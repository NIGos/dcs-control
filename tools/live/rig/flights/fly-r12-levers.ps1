#Requires -Version 7
# fly-r12-levers.ps1 (2026-12-21, written before any flight): the levers of a small list file (night-1221-levers.json, its "how" says the form), one scene in ONE start:
# frame generation and DLSS 5 off, uncapped, the view still, HoldPose, the start keys of fly-r12-nightgains.ps1; each lever alone in 20 s blocks off on on off,
# all the others at their off. Read by readout_levers.py with the block readers' own helpers. It measures time only: that the picture is the same is the lever's own proof.
# A lever that cannot fly (its entry, a key the package does not know, a mix of censuses) is named 'LEVER NOT FLOWN' and the others fly.
# 2026-12-22: before each lever its own off keys are written, all others go to their rest (the first entry's off value); so a key may be off for one lever and on in both
# sides of the next (EmptyItemSkip), and one that must be there when DCS starts (ComputeCull=3: the terrain's shaders are recorded) is at 0 before its first block.
# -Cores 6 (2026-12-21, DCS-FRAME-MAP.md lead 5; its list is night-1221-sixcores.json): DCS.exe alone is held to the first six physical cores, 12 threads, from its start. What
# that shows: DCS and our worker placement read the process, so they see 12; the recorders' threads are a fixed number and the app writes 3 shadow helpers above 8 threads, as on
# a real six-core processor. Not as there: the counts read from the whole PC (shader compile threads, perhaps the driver's), this processor's large cache and clock, and two
# free cores for all other programs. So a loss here stands; no loss here proves nothing for real six cores.
#   pwsh -NoProfile -File fly-r12-levers.ps1 -Trial <package> -Commit <sha prefix> -Scene heavy|ramp|low [-List <json>] [-Cores 6] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [Parameter(Mandatory)][ValidateSet('heavy', 'ramp', 'low')][string]$Scene,
  [string]$List = (Join-Path $PSScriptRoot 'night-1221-levers.json'), [ValidateSet(0, 6)][int]$Cores = 0, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
. (Join-Path $PSScriptRoot 'levers-list.ps1')
$R12Commit = $Commit; $Item = "levers-$Scene$(if ($Cores) { "-${Cores}cores" })"; $Mask = $(if ($Cores) { '0x{0:X}' -f ((1L -shl (2 * $Cores)) - 1) } else { '' }); $Reader = 'readout_levers.py'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Mission = @{ heavy = $Heavy; ramp = $Ramp; low = (Join-Path $Missions 'census_germany_low.miz') }[$Scene]
$pay = Join-Path $Trial 'files\components\dcsqvcull\DcsQvCullPayload.dll'
$all = @(Read-Levers $List $pay | Where-Object { $_.scene -eq $Scene -or -not $_.scene })

function Get-Set($Keys) { foreach ($g in @($Keys.PSObject.Properties | Group-Object { ($_.Name -split '/')[0] })) { $h = @{}; foreach ($p in $g.Group) { $h[($p.Name -split '/')[1]] = [string]$p.Value }; KeyStep $g.Name $h } }
function Get-Pre($Levers) {
  $cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
  $d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
  foreach ($n in 'TreesByLimit', 'TerrainPrefetch', 'TerrainPrefetchSpanSec', 'TreeCull', 'ComputeCull', 'EmptyItemSkip', 'EmptyItemSkipFlight') { $d3d[$n] = '0' }
  $d3d['SmallExactLogSec'] = '2'; $d3d['EmptyItemSkipLogSec'] = '5'; $d3d['ShaderFast'] = '3'; $d3d['ChainFast'] = '7'
  $rtm = [ordered]@{}; foreach ($p in $cum.engineIniPre.RtMeasure.PSObject.Properties) { $rtm[$p.Name] = [string]$p.Value }
  foreach ($n in 'EmptyOracle', 'EmptyOracleDump', 'EmptyItemsCount', 'EmptyItemsSkip', 'EmptySkip', 'EmptySkip2') { $rtm[$n] = '0' }
  $pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10'; StatsIntervalSec = '10'; RecorderDetail = '0' }
    Effects = [ordered]@{ SkipSameConstantUpload = '0' }; Model = [ordered]@{ ParallelUpload = '0'; DirectUpload = '0'; PeripheralLodScale = '0' }; Texture = [ordered]@{ StreamDedupe = '1' }
    Suite = [ordered]@{ HoldPose = '1'; PoseRotateDps = '0'; BenchParallelUpload = '0'; BenchDirectUpload = '0'; DirectUploadVerify = '0'; DirectUploadCount = '0'; CbShareCount = '0' }
    Governor = [ordered]@{ Enabled = '0' }; Water = [ordered]@{ SkipHiddenWater = '0' }; D3D = $d3d; RtMeasure = $rtm
    Diag = [ordered]@{ TerrainItems = '0'; TerrainItemsScope = '0'; ShaderCatalog = '0' }; TerrainHold = [ordered]@{ On = '0'; WithSkip = '0' }; OwnCensus = [ordered]@{ On = '0' } }
  $r = Get-Rest $Levers -AtStart; foreach ($n in $r.Keys) { $sec, $key = $n -split '/'; if (-not $pre.Contains($sec)) { $pre[$sec] = [ordered]@{} }; $pre[$sec][$key] = $r[$n] }
  $pre
}
# Every key of the list -> its value outside its lever's turn (the first off that names it, else its start value), and -> its value when DCS starts.
function Get-Rest($Levers, [switch]$AtStart) {
  $r = [ordered]@{}; foreach ($set in @($Levers | ForEach-Object off) + @($Levers | ForEach-Object start)) { foreach ($p in $set.PSObject.Properties) { if (-not $r.Contains($p.Name)) { $r[$p.Name] = [string]$p.Value } } }
  if ($AtStart) { foreach ($set in @($Levers | ForEach-Object start)) { foreach ($p in $set.PSObject.Properties) { $r[$p.Name] = [string]$p.Value } } }
  $r
}
function New-Plan($Levers) {
  $cur = Get-Rest $Levers -AtStart
  $st = @(Lead) + @(Mark 'settle' 25) + @(Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\early_generic.py' })
  foreach ($l in $Levers) {
    $to = Get-Rest $Levers; $own = $false; foreach ($p in $l.off.PSObject.Properties) { $to[$p.Name] = [string]$p.Value }
    $x = [ordered]@{}; foreach ($n in $to.Keys) { if ($cur[$n] -ne $to[$n]) { $x[$n] = $to[$n]; if ($n -in $l.off.PSObject.Properties.Name) { $own = $true } } }; $cur = $to
    $st += Step 'mark' @{ label = "$($l.name) start" }; if ($x.Count) { $st += @(Get-Set ([pscustomobject]$x)) }
    $st += Step 'wait' @{ seconds = $(if ($own) { [Math]::Max(8, $l.warmSec + 10) } else { 8 }) }; $k = 0
    for ($c = 0; $c -lt $l.cycles; $c++) {
      $st += Mark "$($l.name) $((++$k)) off" 20; $st += @(Get-Set $l.on); if ($l.warmSec) { $st += Mark "$($l.name) warm" $l.warmSec }
      $st += Mark "$($l.name) $((++$k)) on" 20; $st += Mark "$($l.name) $((++$k)) on" 20; $st += @(Get-Set $l.off); $st += Mark "$($l.name) $((++$k)) off" 20
    }
  }
  $st + @(Mark 'end' 5)
}
$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false }
function New-Flight($Levers) {
  $arm = New-Arm 'lv' $Mission (New-Plan $Levers) $prof 60
  if ($Mask) { $arm | Add-Member -NotePropertyName dcsAffinity -NotePropertyValue $Mask -Force }
  $arm | Add-Member -NotePropertyName simHead -NotePropertyValue 'mode=fixed;x=0;y=0' -Force; $arm | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
  $s = New-Scenario $Item "Render-thread loop and frame interval, ON minus OFF, of: $($Levers.name -join ', ') (readout_levers.py)." 'The picture; frame generation and DLSS 5; an aircraft that moves; other scenes.' @($arm) (Get-Pre $Levers) @('1 DCS start', 'keys rewritten live in the developer ini', 'FG off, DLSS 5 off') 'normal'
  foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }
  $s
}
Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
# each lever alone through mix.ps1 first, so that one wrong entry does not ground the others
foreach ($l in $all | Where-Object { -not $_.why }) { $m = @(Test-Mix (New-Flight @($l) | ConvertTo-Json -Depth 20 | ConvertFrom-Json) | ForEach-Object { $_ }); if ($m.Count) { $l.why = $m -join '; ' } }
# its start keys belong to the whole start: two levers that want another value there, or a start key that is another lever's off with another value, cannot share it
$put = @{}; foreach ($l in $all | Where-Object { -not $_.why }) {
  foreach ($p in @($l.start.PSObject.Properties | Where-Object { $_ })) {
    if ($put.ContainsKey($p.Name) -and $put[$p.Name].v -ne [string]$p.Value) { $l.why = "$($p.Name)=$($p.Value) at the start, but $($put[$p.Name].n) wants $($put[$p.Name].v)" }
    $o = @($all | Where-Object { -not $_.why -and $_.name -ne $l.name -and $null -ne $_.off.($p.Name) -and [string]$_.off.($p.Name) -ne [string]$p.Value }); if ($o.Count) { $l.why = "$($p.Name)=$($p.Value) at the start, but $($o[0].name) wants $($o[0].off.($p.Name))" }
  }
  if (-not $l.why) { foreach ($p in @($l.start.PSObject.Properties | Where-Object { $_ })) { $put[$p.Name] = @{ v = [string]$p.Value; n = $l.name } } }
}
foreach ($l in $all | Where-Object why) { Write-Host "LEVER NOT FLOWN $($l.name): $($l.why)" }
$fly = @($all | Where-Object { -not $_.why })
Row 'levers of the list for this scene' $(if ($fly.Count) { 'OK' } else { 'FAIL' }) "$($fly.name -join ', ')$(if ($fly.Count -lt $all.Count) { "; not flown: $(@($all | Where-Object why).name -join ', ')" })"
Test-Tools @{ 'mission' = $Mission; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json') } @($Reader, 'early_generic.py') @('engineini')
if ($Mask) {
  $cpu = @(Get-CimInstance Win32_Processor); $two = $cpu.Count -eq 1 -and $cpu[0].NumberOfLogicalProcessors -eq 2 * $cpu[0].NumberOfCores -and $cpu[0].NumberOfCores -gt $Cores
  Row "six of this processor's cores" $(if ($two) { 'OK' } else { 'FAIL' }) "$Mask of $($cpu[0].NumberOfCores) cores, $($cpu[0].NumberOfLogicalProcessors) threads"
  Row 'the runner holds DCS to them' $(if (Select-String -LiteralPath (Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1') -SimpleMatch 'function Set-DcsAffinity' -Quiet) { 'OK' } else { 'FAIL' }) ''
}
if (-not $fly.Count) { Write-Preflight $Item $Out $Trial; exit 2 }
$s = New-Flight $fly
$plan = Join-Path $Out 'levers-plan.json'; [IO.File]::WriteAllText($plan, (ConvertTo-Json @($fly | Select-Object name, off, on, minutes, warmSec, judge, @{ n = 'at'; e = { $l = $_; $r = Get-Rest $fly -AtStart; $h = [ordered]@{}; foreach ($n in $l.off.PSObject.Properties.Name) { $h[$n] = $r[$n] }; $h } }) -Depth 6), $Utf8)
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@', '--plan', $plan) 'readout-levers.json' -DryRun:$DryRun)
