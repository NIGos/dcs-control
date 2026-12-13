# cumv2 (2026-12-10, PRE-REGISTERED before the cum2 flight): the block-5 pre-flight key rule for cum_ramp / cum_move,
# dot-sourced by run-block1.ps1 and by test_preflight_cum2.ps1 (one rule, tested on the regenerated scenarios).
# The 10:31 refusal: run-block1.ps1 still held the v1 rule (16 blocks, SubmitThread=1), so the v2 scenarios that
# gen-block5.ps1 writes (24 x 45 s, SubmitThread=0, EmptySkip2=0) read "the scenario lacks its LIVE_PLAN key".
# A v2 scenario passes when:
#   - in-start ABBA: the marks 'aa 1' / 'aa 2' and 24 'block N on|off' marks; two etwcap-sym.ps1 side scripts that exist;
#     DCS kept in front (as every block-5 item: run-block1.ps1's $mk5)
#   - plan keys: abba.keys = bpack, prefilter, worker; 24 blocks of 45 s
#   - at start: [D3D] SubmitThread=0, [RtMeasure] EmptySkip2=0, [D3D] BillboardVbSpreadLogSec=5 (the 5 s evidence lines)
#   - no key step for SubmitThread / SubmitThreadPause / EmptySkip2 (not in the set)
#   - the set switches: [D3D] BillboardPack 0/272 and BillboardPrefilterCache 0/1 (engineini), the Cheeky worker
#     DcsTransportWorker 0/1 (cheekyini); every arm's cheekyIni holds the worker at the plan's off value ($WorkerOff)
#   - FG on with neural rendering (pilot regime); the item's mission ($MissionLike)
function Test-Cum2Keys {
  param($s, [string]$MissionLike, [string[]]$WorkerOff, [switch]$Why)
  $bad = [System.Collections.Generic.List[string]]::new()
  $a = @($s.arms)
  if ($a.Count -lt 1) { $bad.Add('no arm') } else {
    $sch = @($a[0].schedule)
    $m = @($sch | Where-Object { $_.do -eq 'mark' } | ForEach-Object { $_.label })
    if (-not $s.abba) { $bad.Add('not ABBA') }
    if (@($m | Where-Object { $_ -match '^aa [12]$' }).Count -ne 2) { $bad.Add('A/A marks') }
    $nb = @($m | Where-Object { $_ -match '^block \d+ (on|off)$' }).Count
    if ($nb -ne 24) { $bad.Add("$nb block marks (24 wanted)") }
    if (@($sch | Where-Object { $_.do -eq 'sidescript' -and $_.script -like '*etwcap-sym.ps1' -and (Test-Path -LiteralPath $_.script) }).Count -ne 2) { $bad.Add('the two etwcap-sym.ps1 side scripts') }
    if ($s.keepDcsFront -ne $true) { $bad.Add('keepDcsFront') }
    $keys = (@($s.abba.keys) -join ',')
    if ($keys -ne 'bpack,prefilter,worker') { $bad.Add("abba keys $keys") }
    if ([int]$s.abba.blocks -ne 24 -or [int]$s.abba.blockSec -ne 45) { $bad.Add("abba $($s.abba.blocks) x $($s.abba.blockSec) s") }
    $pre = $s.engineIniPre
    if ([string]$pre.D3D.SubmitThread -ne '0') { $bad.Add("SubmitThread=$($pre.D3D.SubmitThread) at start (0 wanted)") }
    if ([string]$pre.RtMeasure.EmptySkip2 -ne '0') { $bad.Add("EmptySkip2=$($pre.RtMeasure.EmptySkip2) at start (0 wanted)") }
    if ([string]$pre.D3D.BillboardVbSpreadLogSec -ne '5') { $bad.Add('BillboardVbSpreadLogSec 5') }
    $set = { param($do, $k) @($sch | Where-Object { $_.do -eq $do -and $_.set -and $_.set.PSObject.Properties.Name -contains $k } | ForEach-Object { [string]$_.set.$k } | Sort-Object -Unique) -join ',' }
    foreach ($k in 'SubmitThread', 'SubmitThreadPause', 'EmptySkip2') { if (& $set 'engineini' $k) { $bad.Add("a key step for $k (not in the set)") } }
    if ((& $set 'engineini' 'BillboardPack') -ne '0,272') { $bad.Add("BillboardPack steps $(& $set 'engineini' 'BillboardPack')") }
    if ((& $set 'engineini' 'BillboardPrefilterCache') -ne '0,1') { $bad.Add("BillboardPrefilterCache steps $(& $set 'engineini' 'BillboardPrefilterCache')") }
    if ((& $set 'cheekyini' 'DcsTransportWorker') -ne '0,1') { $bad.Add("DcsTransportWorker steps $(& $set 'cheekyini' 'DcsTransportWorker')") }
    if (@($WorkerOff).Count -ne 1 -or @($a | Where-Object { $null -eq $_.cheekyIni -or @($_.cheekyIni.PSObject.Properties.Name) -notcontains 'DcsTransportWorker' -or [string]$_.cheekyIni.DcsTransportWorker -ne $WorkerOff[0] }).Count) { $bad.Add('arm cheekyIni worker at the plan off value') }
  }
  if ($s.profileOverrides.frameGen -eq 'Off' -or $s.profileOverrides.neuralRendering -ne $true) { $bad.Add('FG on + neural rendering') }
  if ($s.mission -notlike $MissionLike) { $bad.Add("mission $($s.mission)") }
  if ($Why) { return , $bad.ToArray() }
  return $bad.Count -eq 0
}

# cumheavy (2026-12-10, PRE-REGISTERED before any cum_heavy flight): the block-5 pre-flight key rule for cum_heavy (the decisive
# cum item: the gain verdict in the CPU-bound scene of vbgate vg_cpu). A scenario passes when:
#   - in-start ABBA as every block-5 item (A/A marks, 24 block marks, two etwcap-sym.ps1 side scripts that exist, DCS in front)
#   - plan keys: abba.keys = bpack, prefilter; 24 blocks of 45 s
#   - the A/A runs with the set ON (the shipped state): before 'aa 1' the last BillboardPack / BillboardPrefilterCache steps
#     set 272 / 1; the first block ('block 1 off') is preceded by a switch to 0 / 0
#   - the set switches both ways: BillboardPack 0/272, BillboardPrefilterCache 0/1; no Cheeky step (the worker not in the set)
#   - at start (the shipped state, as vg_cpu): BillboardPack 272, BillboardPrefilterCache 1, SubmitThread=0, EmptySkip2=0, BillboardVbSpread 256, BillboardPinAtCreation 1, BillboardVbSpreadTiming 0,
#     BillboardVbSpreadLogSec 5, TreesByLimit 0 (vg_cpu's keys); [Suite] HoldPose 1
#   - no key step for SubmitThread / SubmitThreadPause / EmptySkip2 / TreesByLimit
#   - FG OFF, DLSS 5 OFF (neuralRendering false, foveatedDlss false: vg_cpu's flown profile)
#   - the lead as vg_cpu: orbit F2 (air view) then F1 (cockpit) before 'settle'
#   - the heavy mission ($HeavyMission, the filled scenario's mission; every arm on it)
function Test-CumHeavyKeys {
  param($s, [string]$HeavyMission, [switch]$Why)
  $bad = [System.Collections.Generic.List[string]]::new()
  $a = @($s.arms)
  if ($a.Count -ne 1) { $bad.Add("$($a.Count) arms (1 wanted)") }
  if ($a.Count -ge 1) {
    $sch = @($a[0].schedule)
    $m = @($sch | Where-Object { $_.do -eq 'mark' } | ForEach-Object { $_.label })
    if (-not $s.abba) { $bad.Add('not ABBA') }
    if (@($m | Where-Object { $_ -match '^aa [12]$' }).Count -ne 2) { $bad.Add('A/A marks') }
    $nb = @($m | Where-Object { $_ -match '^block \d+ (on|off)$' }).Count
    if ($nb -ne 24) { $bad.Add("$nb block marks (24 wanted)") }
    if (@($sch | Where-Object { $_.do -eq 'sidescript' -and $_.script -like '*etwcap-sym.ps1' -and (Test-Path -LiteralPath $_.script) }).Count -ne 2) { $bad.Add('the two etwcap-sym.ps1 side scripts') }
    if ($s.keepDcsFront -ne $true) { $bad.Add('keepDcsFront') }
    if ((@($s.abba.keys) -join ',') -ne 'bpack,prefilter') { $bad.Add("abba keys $(@($s.abba.keys) -join ',') (bpack,prefilter wanted)") }
    if ([int]$s.abba.blocks -ne 24 -or [int]$s.abba.blockSec -ne 45) { $bad.Add("abba $($s.abba.blocks) x $($s.abba.blockSec) s") }
    # the state of a key just before a mark (the last engineini step setting it before that mark)
    $before = { param($label, $k) $v = $null; foreach ($st in $sch) { if ($st.do -eq 'mark' -and $st.label -eq $label) { return $v }; if ($st.do -eq 'engineini' -and $st.set -and $st.set.PSObject.Properties.Name -contains $k) { $v = [string]$st.set.$k } }; $null }
    if ((& $before 'aa 1' 'BillboardPack') -ne '272' -or (& $before 'aa 1' 'BillboardPrefilterCache') -ne '1') { $bad.Add("A/A not in the shipped state (pack $(& $before 'aa 1' 'BillboardPack'), prefilter $(& $before 'aa 1' 'BillboardPrefilterCache') before 'aa 1'; 272 / 1 wanted)") }
    if ((& $before 'block 1 off' 'BillboardPack') -ne '0' -or (& $before 'block 1 off' 'BillboardPrefilterCache') -ne '0') { $bad.Add('block 1 (A) not switched to 0 / 0') }
    $set = { param($k) @($sch | Where-Object { $_.do -eq 'engineini' -and $_.set -and $_.set.PSObject.Properties.Name -contains $k } | ForEach-Object { [string]$_.set.$k } | Sort-Object -Unique) -join ',' }
    if ((& $set 'BillboardPack') -ne '0,272') { $bad.Add("BillboardPack steps $(& $set 'BillboardPack')") }
    if ((& $set 'BillboardPrefilterCache') -ne '0,1') { $bad.Add("BillboardPrefilterCache steps $(& $set 'BillboardPrefilterCache')") }
    foreach ($k in 'SubmitThread', 'SubmitThreadPause', 'EmptySkip2', 'TreesByLimit') { if (& $set $k) { $bad.Add("a key step for $k (not in the set)") } }
    if (@($sch | Where-Object { $_.do -in 'cheekyini', 'copyini' }).Count) { $bad.Add('a Cheeky / OFXR step (the worker is not in this set)') }
    $orb = @($sch | Where-Object { $_.do -eq 'orbit' } | ForEach-Object { "$($_.label):$($_.cmd.view)" }) -join ','
    if ($orb -ne 'F2:air,F1:cockpit') { $bad.Add("lead $orb (F2:air,F1:cockpit wanted, as vg_cpu)") }
  }
  $pre = $s.engineIniPre
  $want = [ordered]@{ 'D3D.SubmitThread' = '0'; 'RtMeasure.EmptySkip2' = '0'; 'D3D.BillboardPack' = '272'; 'D3D.BillboardPrefilterCache' = '1'; 'D3D.BillboardVbSpread' = '256'; 'D3D.BillboardPinAtCreation' = '1'
    'D3D.BillboardVbSpreadTiming' = '0'; 'D3D.BillboardVbSpreadLogSec' = '5'; 'D3D.TreesByLimit' = '0'; 'Suite.HoldPose' = '1' }
  foreach ($kv in $want.GetEnumerator()) { $sec, $k = $kv.Key -split '\.'; $v = $(if ($pre -and $pre.$sec) { [string]$pre.$sec.$k }); if ($v -ne $kv.Value) { $bad.Add("[$sec] $k=$v at start ($($kv.Value) wanted)") } }
  $p = $s.profileOverrides
  if ($p.frameGen -ne 'Off') { $bad.Add("frameGen $($p.frameGen) (Off wanted)") }
  if ($p.neuralRendering -ne $false) { $bad.Add('neuralRendering not false (DLSS 5 off wanted)') }
  if ($p.foveatedDlss -ne $false) { $bad.Add('foveatedDlss not false (vg_cpu flew it off)') }
  $ms = @(@($s.mission) + @($s.arms | ForEach-Object { $_.mission }) | Where-Object { $_ } | Sort-Object -Unique)
  if (-not $HeavyMission -or $ms.Count -ne 1 -or $ms[0] -ne $HeavyMission) { $bad.Add("mission $($ms -join ', ') (the heavy mission $HeavyMission wanted)") }
  if ($Why) { return , $bad.ToArray() }
  return $bad.Count -eq 0
}
