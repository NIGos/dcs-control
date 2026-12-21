#Requires -Version 7
# test-mix.ps1 (2026-12-15): the refusal of research keys that exclude each other (mix.ps1). No flight, no DCS.   pwsh -NoProfile -File test-mix.ps1
$ErrorActionPreference = 'Stop'
$script:fails = 0
function Check([bool]$Ok, [string]$What, $Detail = '') { if ($Ok) { "PASS $What" } else { $script:fails++; "FAIL $What $Detail" } }
. (Join-Path $PSScriptRoot 'mix.ps1')
function Ini([string[]]$Keys) { $h = [ordered]@{}; foreach ($x in $Keys) { $s, $r = $x.Split('/'); $n, $v = $r.Split('='); if (-not $h[$s]) { $h[$s] = [ordered]@{} }; $h[$s][$n] = $v }; $h }
function Scn([string[]]$Pre, $Steps = @()) { [pscustomobject]@{ engineIniPre = (Ini $Pre); arms = @(@{ name = 'a'; schedule = @($Steps) }) } | ConvertTo-Json -Depth 9 | ConvertFrom-Json }
function Set-Key([string]$K) { $s, $r = $K.Split('/'); $n, $v = $r.Split('='); @{ do = 'engineini'; section = $s; set = @{ $n = $v } } }
$one = 'D3D/TerrainPrefetch=1', 'D3D/TerrainPrefetchSpanSec=5', 'OwnCensus/On=1', 'TerrainHold/On=1', 'Diag/TerrainItems=1', 'D3D/ComputeCull=1', 'D3D/TreeCull=1', 'Suite/CbShareCount=1'
foreach ($a in $one) {
  Check ((Test-Mix (Scn @($a))).Count -eq 0) "$a alone may fly" "$(Test-Mix (Scn @($a)))"
  foreach ($b in $one) {
    if ($a -ge $b) { continue }
    $same = $a -match 'Prefetch' -and $b -match 'Prefetch'
    Check (((Test-Mix (Scn @($a, $b))).Count -gt 0) -ne $same) "$a with $b $(if ($same) { 'is one lever' } else { 'is refused' })"
  }
  foreach ($n in $MixNever) { Check ((Test-Mix (Scn @($a, "$n=1"))).Count -eq 1) "$a with $n is refused" }
  foreach ($n in $MixNever) { if ((Test-Mix (Scn @($a, "$n=0"))).Count) { Check $false "$a with $n=0 may fly" } }
}
Check ((Test-Mix (Scn @('D3D/TreeCull=1', 'D3D/TreesByLimit=3'))).Count -eq 1) 'TreeCull with TreesByLimit is refused'
Check ((Test-Mix (Scn @('D3D/TreeCull=2', 'D3D/TreesByLimit=3', 'D3D/BillboardPack=272'))).Count -eq 0) 'the tree cull lever beside TreesByLimit=3, as the app writes it, may fly'
Check ((Test-Mix (Scn @('D3D/TreeCull=2', 'D3D/TreesByLimit=3', 'OwnCensus/On=1'))).Count -eq 1) 'the lever is still one census at a time'
Check ((Test-Mix (Scn @('D3D/ComputeCull=1', 'D3D/TreesByLimit=3', 'RtMeasure/EmptySkip2=1', 'D3D/BillboardPack=272'))).Count -eq 0) 'the shipped levers are nobody''s business here'
Check ((Test-Mix (Scn @('Suite/GpuPassTiming=1', 'D3D/FxApplySkip=1'))).Count -eq 0) 'nor is a flight without a census'
Check ((Test-Mix (Scn @('TerrainHold/On=0') @((Set-Key 'TerrainHold/On=1'), (Set-Key 'TerrainHold/On=0'), (Set-Key 'Suite/CbShareCount=1')))).Count -eq 0) 'one after the other may fly (Q67 then Q62)'
$r = Test-Mix (Scn @('TerrainHold/On=0') @(@{ do = 'mark'; label = 'x' }, (Set-Key 'TerrainHold/On=1'), (Set-Key 'Suite/CbShareCount=1'), (Set-Key 'TerrainHold/On=0')))
Check ($r.Count -eq 1 -and $r[0] -match "a, in 'x': TerrainHold \+ CbShareCount at once") 'but not while the first is still on, and it says where' "$r"
$Sweep = 'mode=targets;targets=-60,0|60,0;move_ms=15000;dwell_ms=0'
foreach ($x in @(@(3, -53.050), @(5, -34.815), @(10, 34.815), @(23, -7.478))) { Check ([Math]::Abs((Get-HeadYaw $Sweep $x[0]) - $x[1]) -lt 0.01) "the head at $($x[0]) s is where the capture layer's own simgaze.h puts it" (Get-HeadYaw $Sweep $x[0]) }
function Turn($Steps, $Head = 'mode=fixed;x=0;y=0') { , (Test-Turn ([pscustomobject]@{ simHead = $Head; arms = @([pscustomobject]@{ name = 'a'; schedule = @($Steps | ForEach-Object { [pscustomobject]$_ }) }) })) }
$on = @{ do = 'mark'; label = 'x turn on' }; $w5 = @{ do = 'wait'; seconds = 5 }; $go = @{ do = 'simhead'; program = $Sweep }
Check ((Turn @($go, $w5, $on)).Count -eq 0) 'a head program of 60 degrees a side turns'
$r = Turn @([pscustomobject]@{ do = 'engineini'; section = 'Suite'; set = [pscustomobject]@{ PoseRotateDps = '8' } }, $w5, $on); Check ($r.Count -eq 2 -and "$r" -match 'PoseRotateDps=8 turns nothing' -and "$r" -match 'covers 0 degrees') 'the plan of 20261216-2201 is refused' "$r"
Check ((Turn @($w5, $on)).Count -eq 1) 'a mark alone is no turn'
Check ((Turn @($go, $w5, $on) '').Count -gt 0) 'nor is a program without a simulated head'
Check ((Turn @(@{ do = 'simhead'; program = 'mode=targets;targets=0,0|90,0;move_ms=9000;dwell_ms=0' }, $w5, $on)).Count -eq 1) 'nor one the layer refuses (over 60 degrees)'
Check ((Turn @($go, @{ do = 'simhead'; program = 'mode=fixed;x=0;y=0' }, $w5, $on)).Count -eq 1) 'nor one that was stopped before the leg'
"$(if ($script:fails) { "FAIL: $($script:fails)" } else { 'all passed' })"
exit $(if ($script:fails) { 1 } else { 0 })
