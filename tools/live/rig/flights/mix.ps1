# mix.ps1 (2026-12-15): which research keys may be on together. Dot-sourced by fly-r12-lib.ps1; Write-Filled refuses a flight with a wrong mix.
# The table for people is in docs\MEASUREMENTS.md ("Research censuses: one at a time"). Test: test-mix.ps1.
# One census at a time: the terrain ones share one hook with one observer, and each of them prices calls the others would be inside of.
$MixOne = [ordered]@{
  'TerrainPrefetch (or its timer)' = 'D3D/TerrainPrefetch', 'D3D/TerrainPrefetchSpanSec'
  'OwnCensus' = , 'OwnCensus/On'; 'TerrainHold' = , 'TerrainHold/On'; 'TerrainItems' = , 'Diag/TerrainItems'
  'EmptyItemsSkip' = , 'RtMeasure/EmptyItemsSkip'; 'ComputeCull' = , 'D3D/ComputeCull'; 'TreeCull' = , 'D3D/TreeCull'; 'CbShareCount' = , 'Suite/CbShareCount'
}
# Never beside any of them: the same slot of FX Apply, the same context table, or a timer of its own around the same calls.
$MixNever = 'D3D/FxApplySkip', 'Suite/FxApplyCount', 'Suite/BenchFxApplySkip', 'D3D/SubmitThread', 'D3D/Meter', 'Suite/GpuPassTiming', 'Suite/CopyBind', 'Suite/GapAttrib', 'Suite/FrameStartGap',
  'Suite/BenchEngine', 'Suite/SrvSpanCount', 'RtMeasure/TerrainRt', 'RtMeasure/EmptyIndirect'
function Test-Mix($S) {   # the filled scenario; the reasons, none when it may fly. Follows the keys through every arm's schedule.
  $bad = [Collections.Generic.List[string]]::new()
  foreach ($a in @($S.arms)) {
    $k = @{}
    $put = { param($ini) foreach ($sec in @($ini.PSObject.Properties)) { foreach ($p in @($sec.Value.PSObject.Properties)) { $k["$($sec.Name)/$($p.Name)"] = [string]$p.Value } } }
    $on = { param($n) $v = 0.0; $k.ContainsKey($n) -and $k[$n] -ne '' -and -not ([double]::TryParse($k[$n], [ref]$v) -and $v -eq 0) }
    $look = { param($when)
      $now = @($MixOne.Keys | Where-Object { @($MixOne[$_] | Where-Object { & $on $_ }).Count })
      $why = @()
      if ($now.Count -gt 1) { $why += "$($now -join ' + ') at once" }
      if ($now.Count) {
        $x = @($MixNever | Where-Object { & $on $_ }); if ($x.Count) { $why += "$($now -join ' + ') with $($x -join ', ')" }
        # The observer (TreeCull=1) sees only the spread's draws, which TreesByLimit takes away; the lever (2, 3: 2026-12-21) is what
        # the app writes beside TreesByLimit=3 (ConfigurationWriters), and while the packing steps aside it culls nothing.
        if ('TreeCull' -in $now -and $k['D3D/TreeCull'] -eq '1' -and (& $on 'D3D/TreesByLimit')) { $why += "TreeCull with D3D/TreesByLimit=$($k['D3D/TreesByLimit']): it can take the tree draws away" }
      }
      foreach ($w in $why) { $t = "$($a.name), ${when}: $w"; if ($t -notin $bad) { $bad.Add($t) } }
    }
    foreach ($ini in $S.engineIniPre, $a.engineIniPre) { if ($ini) { & $put $ini } }
    & $look 'at the start'
    $mark = 'before the first mark'
    foreach ($st in @($a.schedule)) {
      if ($st.do -eq 'mark') { $mark = "in '$($st.label)'" }
      if ($st.do -eq 'engineini') { & $put ([pscustomobject]@{ ([string]$st.section) = $st.set }); & $look $mark }
    }
  }
  , @($bad)
}

# Does the view turn where a plan says so? 2026-12-16: the turning leg of round 20261216-2201 stood still and the dry check had passed it. [Suite] PoseRotateDps goes through a hook in
# Quad-Views-Foveated that has refused the installed build since 2026-12-03 ("pose sweep: ... does not match; skipped"). What turns the head is a program for the capture layer (step 'simhead').
# The program's yaw at T seconds, as the layer's simgaze.h has it (at most 60 degrees to a side, else it refuses the program); $null: not a program known here.
function Get-HeadYaw([string]$Program, [double]$T) {
  $k = @{ dwell_ms = '600'; loop = '1'; x = '0'; amp_x = '0'; period_ms = '4000'; move_ms = '0' }
  foreach ($i in $Program -split ';') { $n, $v = $i -split '=', 2; if ($v) { $k[$n.Trim()] = $v.Trim() } }
  if ($k.mode -eq 'fixed') { return [double]$k.x }
  if ($k.mode -eq 'sweep') { return [double]$k.x + [double]$k.amp_x * [Math]::Sin(2 * [Math]::PI * $T / ([double]$k.period_ms / 1000)) }
  if ($k.mode -ne 'targets' -or [double]$k.move_ms -le 0) { return $null }
  $y = @($k.targets -split '\|' | ForEach-Object { [double]($_ -split ',')[0] }); if (@($y | Where-Object { [Math]::Abs($_) -gt 60 }).Count) { return $null }
  $dwell = [double]$k.dwell_ms / 1000; $move = [double]$k.move_ms / 1000; $seg = $move + $dwell
  if ($T -lt $dwell -or $y.Count -lt 2) { return $y[0] }
  $at = $T - $dwell; $n = [int][Math]::Floor($at / $seg)
  if ($k.loop -eq '0' -and $n -ge $y.Count - 1) { return $y[-1] }
  $a = $y[$n % $y.Count]; $b = $y[($n + 1) % $y.Count]; $f = [Math]::Min(1.0, ($at - $n * $seg) / $move)
  $a + ($b - $a) * $f * $f * $f * (10 + $f * (-15 + 6 * $f))
}
# The reasons, none when every turning leg turns. A leg: a mark '... turn on' or '... turning on'. Asked: $Degrees in its first $Within seconds, looked at every 3 s (a recording of the same chain).
function Test-Turn($S, [double]$Degrees = 60, [double]$Within = 15) {
  $bad = [Collections.Generic.List[string]]::new()
  foreach ($a in @($S.arms)) {
    $t = 0.0; $prog = [string]$S.simHead; $from = 0.0
    foreach ($st in @($a.schedule)) {
      if ($st.do -eq 'wait') { $t += [double]$st.seconds }
      if ($st.do -eq 'simhead') { $prog = [string]$st.program; $from = $t; if (-not $S.simHead) { $bad.Add("$($a.name): a head program, but the scenario has no simHead: nothing serves it") } }
      if ($st.do -eq 'engineini' -and $st.section -eq 'Suite' -and [string]$st.set.PoseRotateDps -notin '', '0') { $bad.Add("$($a.name): PoseRotateDps=$($st.set.PoseRotateDps) turns nothing with the installed Quad-Views-Foveated: use a 'simhead' step") }
      if ($st.do -eq 'mark' -and $st.label -match ' turn(ing)? on$') {
        $y = @(for ($x = 0.0; $x -le $Within; $x += 3) { Get-HeadYaw $prog ($t - $from + $x) }) | Where-Object { $null -ne $_ } | Measure-Object -Minimum -Maximum
        $d = $(if ($y.Count) { $y.Maximum - $y.Minimum } else { 0 })
        if ($d -lt $Degrees) { $bad.Add("$($a.name), '$($st.label)': the head covers $([Math]::Round($d)) degrees in its first $Within s, $Degrees asked for ($prog)") }
      }
    }
  }
  , @($bad)
}
