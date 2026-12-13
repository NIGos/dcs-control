# cumv2 (2026-12-10): the regenerated cum v2 scenarios (block5\cum_ramp.json / cum_move.json, gen-block5.ps1) pass the
# block-5 pre-flight key rule (preflight-cum2.ps1 Test-Cum2Keys, as run-block1.ps1 calls it); the rule refuses what it
# guards (v1 scenarios, SubmitThread=1, a submit / EmptySkip2 key step, 16 blocks, a missing lever, the wrong mission).
#   pwsh -NoProfile -File test_preflight_cum2.ps1        (exit 0 = all passed)
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
. (Join-Path $Live 'preflight-cum2.ps1')
$plan = Get-Content -LiteralPath (Join-Path $Live 'plan5.json') -Raw | ConvertFrom-Json
# as run-block1.ps1: the worker's off value from the plan's keys
$wOff = @($plan.keys.PSObject.Properties.Value | Where-Object { $_.kind -eq 'cheeky' -and $_.key -eq 'DcsTransportWorker' } | ForEach-Object { [string]$_.off } | Sort-Object -Unique)
$pass = 0; $fail = 0
function Check([bool]$ok, [string]$what) { if ($ok) { $script:pass++; "PASS $what" } else { $script:fail++; "FAIL $what" } }
# the scenario as run-block1.ps1 fills it (@@LIVE@@ -> this folder; the other placeholders are not read by the rule)
function Load([string]$name) {
  $raw = Get-Content -LiteralPath (Join-Path $Live "block5\$name.json") -Raw
  $raw = $raw.Replace('@@LIVE@@', ($Live -replace '\\', '\\'))
  $raw | ConvertFrom-Json
}
$mission = @{ cum_ramp = '*census_f4_germany_f2.miz'; cum_move = '*census_germany_low.miz' }
Check ($wOff.Count -eq 1 -and $wOff[0] -eq '0') "plan5.json: the worker's off value is one value (0)"
foreach ($n in 'cum_ramp', 'cum_move') {
  $s = Load $n
  $why = Test-Cum2Keys $s $mission[$n] $wOff -Why
  Check ((Test-Cum2Keys $s $mission[$n] $wOff) -and $why.Count -eq 0) "$n (regenerated v2) passes the pre-flight key rule$(if ($why.Count) { ': ' + ($why -join '; ') })"
  # what the rule guards
  $cases = [ordered]@{
    'SubmitThread=1 at start (v1)'           = { param($x) $x.engineIniPre.D3D.SubmitThread = '1' }
    'EmptySkip2=1 at start'                  = { param($x) $x.engineIniPre.RtMeasure.EmptySkip2 = '1' }
    'a SubmitThreadPause key step'           = { param($x) $x.arms[0].schedule += [pscustomobject]@{ do = 'engineini'; section = 'D3D'; set = [pscustomobject]@{ SubmitThreadPause = '1' }; at = 99 } }
    'an EmptySkip2 key step'                 = { param($x) $x.arms[0].schedule += [pscustomobject]@{ do = 'engineini'; section = 'RtMeasure'; set = [pscustomobject]@{ EmptySkip2 = '1' }; at = 99 } }
    '16 blocks (v1)'                         = { param($x) $x.arms[0].schedule = @($x.arms[0].schedule | Where-Object { -not ($_.do -eq 'mark' -and $_.label -match '^block (1[7-9]|2[0-4]) ') }) }
    'v1 keys (bpack, esk, worker, prefilter, submit_pause)' = { param($x) $x.abba.keys = @('bpack', 'esk', 'worker', 'prefilter', 'submit_pause') }
    'BillboardPack never switched on'        = { param($x) foreach ($st in $x.arms[0].schedule) { if ($st.do -eq 'engineini' -and $st.set.PSObject.Properties.Name -contains 'BillboardPack') { $st.set.BillboardPack = '0' } } }
    'the worker never switched on'           = { param($x) foreach ($st in $x.arms[0].schedule) { if ($st.do -eq 'cheekyini') { $st.set.DcsTransportWorker = '0' } } }
    'FG off'                                 = { param($x) $x.profileOverrides.frameGen = 'Off' }
    'the other item''s mission'              = { param($x) $x.mission = $(if ($n -eq 'cum_ramp') { 'C:\m\census_germany_low.miz' } else { 'C:\m\census_f4_germany_f2.miz' }) }
  }
  foreach ($c in $cases.GetEnumerator()) {
    $x = Load $n
    & $c.Value $x
    $w = Test-Cum2Keys $x $mission[$n] $wOff -Why
    Check (-not (Test-Cum2Keys $x $mission[$n] $wOff) -and $w.Count -ge 1) "$n with $($c.Key): refused ($($w -join '; '))"
  }
}
# cumheavy (2026-12-10): the regenerated cum_heavy scenario passes Test-CumHeavyKeys (heavy mission as run-block1 fills it)
$heavyM = 'C:\m\heavy_germany_f4.miz'
function LoadH { $x = Load 'cum_heavy'; $x.mission = $(if ($x.mission -eq '@@HEAVY_MISSION@@') { $heavyM } else { $x.mission }); foreach ($a in $x.arms) { if ($a.mission -eq '@@HEAVY_MISSION@@') { $a.mission = $heavyM } }; $x }
$s = LoadH
$why = Test-CumHeavyKeys $s $heavyM -Why
Check ((Test-CumHeavyKeys $s $heavyM) -and $why.Count -eq 0) "cum_heavy (regenerated) passes the pre-flight key rule$(if ($why.Count) { ': ' + ($why -join '; ') })"
Check (@($plan.blocks.block5.items)[0].name -eq 'cum_heavy') 'plan5.json: cum_heavy is the first block-5 item (the decisive cum item)'
$hcases = [ordered]@{
  'FG on'                                  = { param($x) $x.profileOverrides.frameGen = 'Nvidia' }
  'DLSS 5 on'                              = { param($x) $x.profileOverrides.neuralRendering = $true }
  'foveated DLSS on'                       = { param($x) $x.profileOverrides.foveatedDlss = $true }
  'SubmitThread=1 at start'                = { param($x) $x.engineIniPre.D3D.SubmitThread = '1' }
  'EmptySkip2=1 at start'                  = { param($x) $x.engineIniPre.RtMeasure.EmptySkip2 = '1' }
  'TreesByLimit=1 at start'                = { param($x) $x.engineIniPre.D3D.TreesByLimit = '1' }
  'the worker in the set'                  = { param($x) $x.abba.keys = @('bpack', 'prefilter', 'worker') }
  'a Cheeky step'                          = { param($x) $x.arms[0].schedule += [pscustomobject]@{ do = 'cheekyini'; set = [pscustomobject]@{ DcsTransportWorker = '1' }; at = 99 } }
  'the A/A with the set OFF'               = { param($x) $sch = @($x.arms[0].schedule); $i = [array]::FindIndex($sch, [Predicate[object]] { param($q) $q.do -eq 'mark' -and $q.label -eq 'aa 1' }); for ($k = $i - 1; $k -ge 0; $k--) { if ($sch[$k].do -eq 'engineini' -and $sch[$k].set.PSObject.Properties.Name -contains 'BillboardPack') { $sch[$k].set.BillboardPack = '0'; $sch[$k].set.BillboardPrefilterCache = '0'; break } } }
  '16 blocks'                              = { param($x) $x.arms[0].schedule = @($x.arms[0].schedule | Where-Object { -not ($_.do -eq 'mark' -and $_.label -match '^block (1[7-9]|2[0-4]) ') }) }
  'another mission'                        = { param($x) $x.mission = 'C:\m\census_f4_germany_f2.miz' }
  'the lead without F2'                    = { param($x) $x.arms[0].schedule = @($x.arms[0].schedule | Where-Object { -not ($_.do -eq 'orbit' -and $_.label -eq 'F2') }) }
}
foreach ($c in $hcases.GetEnumerator()) {
  $x = LoadH
  & $c.Value $x
  $w = Test-CumHeavyKeys $x $heavyM -Why
  Check (-not (Test-CumHeavyKeys $x $heavyM) -and $w.Count -ge 1) "cum_heavy with $($c.Key): refused ($($w -join '; '))"
}
$rb0 = Get-Content -LiteralPath (Join-Path $Live 'run-block1.ps1') -Raw
Check ($rb0 -match '\$expect\["cum_heavy"\] = \{ param\(\$s\) Test-CumHeavyKeys \$s \$HeavyMission \}' -and $rb0 -match "\`$heavy5 = @\(\`$names \| Where-Object \{ \`$_ -in 'submit', 'srvspan', 'cum_heavy' \}\)") 'run-block1.ps1: cum_heavy uses Test-CumHeavyKeys and needs -HeavyMission'
# run-block1.ps1 uses this rule for cum_* (not the v1 one that refused at 10:31)
$rb = Get-Content -LiteralPath (Join-Path $Live 'run-block1.ps1') -Raw
Check ($rb -match '\$expect\["cum_ramp"\] = \{ param\(\$s\) Test-Cum2Keys \$s "\*census_f4_germany_f2\.miz" \$wOff \}' -and
       $rb -match '\$expect\["cum_move"\] = \{ param\(\$s\) Test-Cum2Keys \$s "\*census_germany_low\.miz" \$wOff \}' -and
       $rb -notmatch "\`$expect\['cum_ramp'\] = \{ param\(\`$s\) \(& \`$mk5 \`$s 16\)") 'run-block1.ps1: cum_ramp / cum_move use Test-Cum2Keys (the v1 rule gone)'
"$pass passed, $fail failed"
exit $(if ($fail) { 1 } else { 0 })
