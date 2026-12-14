#Requires -Version 7
# fly-r12-q6heavy.ps1 (2026-12-13, written before any flight): queue Q6, OFXR free cadence (0219 + 0222 + 0223) A/B against
# today's adaptive cadence on a scene where adaptive 2X sits BELOW its ceiling. The 12-12 A/B (round 20261212-0519) was NOT
# RESOLVED because C held 45.0 fps = 90/2 on the low scene. Here: the a2slots v2 scenario (block3\a2slots_v2.json) with ONLY
# the mission changed to heavy_germany_f4.miz, where adaptive cadence sits at 3X ~30 fps (offline evidence in readout_block3.py
# amendment a2h). Four starts C B B C (a2_c1 a2_b1 a2_b2 a2_c2), 6 x 50 s windows each, simulated head sweep, 3 captures, the
# in-flight watchdog (readout_block3.py --early, item a2slots) after each start's 4th window mark. Read by readout_block3.py
# a2slots with DCSC_A2D=1 (a2c + a2d + a2h, every threshold unchanged; reader f269a970f7da02fb). ~47 min.
# The engage check is skipped by default (0223 engage GO 12-12, round 20261212-0254); -WithEngage flies it first through
# fly-r12-ofxr.ps1 -EngageOnly (the registered low scene, readout_a2engage.py) and flies the A/B only on its GO.
# Standalone on fly-r12-lib.ps1 (not run-block1.ps1, whose block 3 key rows pin a2slots to the low mission). Nothing is
# hard-wired to one package: -Trial / -Commit name it.
#   pwsh -NoProfile -File fly-r12-q6heavy.ps1 -Trial <package> -Commit <sha prefix> [-WithEngage] [-ScoutRun <round>]
#        [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [switch]$WithEngage, [string]$ScoutRun = '',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit
$Item = 'q6heavy'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $Live 'readout_block3.py'
$ReaderSha = 'f269a970f7da02fb'      # readout_block3.py with amendment a2h (2026-12-13); a2slots' rule was 7f5a31913a59751e
$Src = Join-Path $Live 'block3\a2slots_v2.json'

$s = Get-Content -LiteralPath $Src -Raw | ConvertFrom-Json
$s.mission = $Heavy
foreach ($a in $s.arms) {
  $a.mission = $Heavy
  $sch = @($a.schedule | Sort-Object { [double]$_.at }); $new = @(); $k = 0
  foreach ($x in $sch) {
    $new += $x
    if ($x.do -eq 'mark' -and [string]$x.label -match '^win \d+ a2 ') { $k++; if ($k -eq 4) { $new += Step 'watchdog' @{ item = 'a2slots'; reader = '@@LIVE@@\readout_block3.py' } } }
  }
  $w = Stamp-At $new
  $a.schedule = @($new)
  $a | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int](5 + 15 + $w + 40)) -Force
}
$s.keepDcsFront = $true
$s.measures = 'Q6 heavy (fly-r12-q6heavy.ps1, readout_block3.py a2slots + a2c / a2d / a2h, thresholds unchanged): ' + $s.measures + ' SCENE: heavy_germany_f4.miz (a2h), where C sits at 3X ~30 fps.'
$s.cannotJudge = $s.cannotJudge + ' The 2X-base scene (its 12-12 verdict stands).'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
Test-Tools @{ 'heavy mission' = $Heavy; 'a2slots v2 scene' = $Src; 'plan3.json' = (Join-Path $Live 'plan3.json'); 'judder.py / step0.py' = (Join-Path $R12Repo 'tools\fgpace\step0.py'); 'fly-r12-ofxr.ps1 (-WithEngage)' = (Join-Path $Live 'fly-r12-ofxr.ps1') } @('readout_block3.py', 'readout_block2.py', 'readout_block1.py', 'readout_a2engage.py', 'cheeky_lines.py') @('simhead', 'capture')
$rs = Sha $Reader
Row 'reader readout_block3.py' $(if ($rs.StartsWith($ReaderSha)) { 'OK' } else { 'WARN' }) "sha $($rs.Substring(0, 16)) (registered with amendment a2h: $ReaderSha)"
foreach ($c in @(@('b41177f7', '0219'), @('cdabc2ab', '0222'), @('3052faf4', '0223'))) {
  & git -C $R12Repo merge-base --is-ancestor $c[0] $R12Commit 2>$null
  Row "OFXR $($c[1]) in the build" $(if ($LASTEXITCODE -eq 0) { 'OK' } else { 'FAIL' }) "$($c[0]) ancestor of $R12Commit"
}
# the a2slots keys as run-block1.ps1 checks them, with the heavy mission in place of the low one (a2h)
$fc = (@($s.arms | ForEach-Object { "$($_.ofxr.free_cadence)$($_.ofxr.free_cadence_slots)" }) -join ',')
$okKeys = $fc -eq '00,11,11,00' -and (@($s.flyOrder) -join ',') -eq 'a2_c1,a2_b1,a2_b2,a2_c2' -and $s.ofxr.frame_contract -eq '1' -and $s.ofxr.adaptive_cadence -eq '1' -and
  $s.engineIniPre.Contract.Enable -eq '1' -and [int]$s.profileOverrides.frameGenFactor -eq 0 -and $s.profileOverrides.frameGenAdaptiveCadence -eq $true -and
  [string]$s.profileOverrides.frameGen -ne 'Off' -and $s.profileOverrides.neuralRendering -eq $true
Row 'a2slots keys (C B B C)' $(if ($okKeys) { 'OK' } else { 'FAIL' }) "free_cadence/slots $fc, order $($s.flyOrder -join ','), FG $($s.profileOverrides.frameGen) factor $($s.profileOverrides.frameGenFactor) adaptive $($s.profileOverrides.frameGenAdaptiveCadence), DLSS 5 $($s.profileOverrides.neuralRendering)"
$ms = @(@($s.mission) + @($s.arms | ForEach-Object mission) | Sort-Object -Unique)
Row 'scene = heavy mission (a2h)' $(if ($ms.Count -eq 1 -and $ms[0] -eq $Heavy) { 'OK' } else { 'FAIL' }) ($ms -join '; ')
$nw = @($s.arms | ForEach-Object { @($_.schedule | Where-Object { $_.do -eq 'mark' -and [string]$_.label -match '^win \d+ a2 ' }).Count })
Row 'windows per start' $(if (-not @($nw | Where-Object { $_ -ne 6 }).Count) { 'OK' } else { 'FAIL' }) ($nw -join ', ')
if ($ScoutRun) { Row 'scout round (model check, report only)' $(if (Test-Path -LiteralPath $ScoutRun) { 'OK' } else { 'WARN' }) $ScoutRun }
else { Row 'scout round (model check, report only)' 'INFO' 'none: the model check line reads "no a2scout start found" (a2h)' }
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
$ea = @('-NoProfile', '-File', (Join-Path $Live 'fly-r12-ofxr.ps1'), '-Trial', $Trial, '-Commit', $Commit, '-EngageOnly')
if ($PreflightOnly) {
  if ($WithEngage) { & pwsh @($ea + '-PreflightOnly') | Out-Host }
  exit $(if ($script:fails) { 2 } else { 0 })
}
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
if ($WithEngage -and -not $DryRun) {
  $since = Get-Date
  & pwsh $ea | Out-Host
  $lj = Join-Path $Live 'a2engage\last-a2engage.json'
  $ev = $(if (Test-Path -LiteralPath $lj) { $j = Get-Content -LiteralPath $lj -Raw | ConvertFrom-Json; if ([datetime]$j.at -ge $since) { [string]$j.verdict } })
  Write-Host "engage (0223, low scene): $(if ($ev) { $ev } else { 'no read-out' })"
  if ($ev -notmatch '^GO') { Write-Host 'engage not GO: the heavy A/B is not flown'; exit 2 }
}
$ra = @($Reader, '--run', '@@ROUND@@', '--plan', (Join-Path $Live 'plan3.json'), '--repo', $R12Repo)
if ($ScoutRun) { $ra += @('--scout-run', $ScoutRun) }
$env:DCSC_A2D = '1'
$flyAt = (Get-Date).AddSeconds(-2)
try { $rc = Invoke-Flight $Item $t.Cli $pl $Out $ra 'readout-q6heavy.json' -DryRun:$DryRun }
finally { Remove-Item Env:DCSC_A2D -ErrorAction SilentlyContinue }
# readout_block3.py writes Markdown only: the a2slots row's verdict goes into <round>\readout-q6heavy.json and q6heavy\last-q6heavy.json
$lj = Join-Path $Live "$Item\last-$Item.json"
if (-not $DryRun -and (Test-Path -LiteralPath $lj)) {
  $j = Get-Content -LiteralPath $lj -Raw | ConvertFrom-Json
  if ([datetime]$j.at -lt $flyAt) { Write-Host "VERDICT $Item`: NO READ-OUT (no round in this flight)"; exit $(if ($rc) { $rc } else { 3 }) }   # an older flight's receipt
  $md = Join-Path ([string]$j.round) 'readout-block3.md'
  $row = $(if (Test-Path -LiteralPath $md) { Get-Content -LiteralPath $md | Where-Object { $_ -match '^\| a2slots \|' } | Select-Object -First 1 })
  $verdict = $(if ($row -and $row -match '\*\*(.+?)\*\*') { $Matches[1] } else { 'NO READ-OUT' })
  $rec = [ordered]@{ item = $Item; round = [string]$j.round; verdict = $verdict; at = (Get-Date).ToString('s'); commit = [string]$j.commit; payload = [string]$j.payload }
  [IO.File]::WriteAllText((Join-Path ([string]$j.round) 'readout-q6heavy.json'), ($rec | ConvertTo-Json), $Utf8)
  [IO.File]::WriteAllText($lj, ($rec | ConvertTo-Json), $Utf8)
  Write-Host "VERDICT $Item`: $verdict"
}
exit $rc
