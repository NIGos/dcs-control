#Requires -Version 7
# lrpexit3 (lx3, 2026-12-09): EXIT CHECK v3 of the lrp lever, standalone (as run-lrpexit.ps1): fills the placeholders of
# lrpexit3\lrpexit3.json (gen-lrpexit3.ps1) with the RESEARCH payload given here, checks the machine, the payload and the scenario,
# then flies the playlist with the rig (artifacts\motion-study\fg-diag\go-fgdiag.ps1, three DCS starts n0, x2, n0b) and reads out
# (readout_lrp.py --exit-check3).
#   pwsh -NoProfile -File run-lrpexit3.ps1 -Trial <package folder> -Payload <research DcsQvCullPayload.dll> [-Repo <checkout>]
#        [-HeavyMission <.miz>] [-PreflightOnly] [-DryRun] [-Force]
# -Payload: the DCSQV_DEV_RESEARCH build of perf/f9-lr-periphery (the one flown in 20261209-1307 / -1729:
#   .claude\worktrees\f9-lr-periphery\artifacts\native\dcsqvcull-dev\DcsQvCullPayload.dll), copied to live\engine-lrp\payload\ (the
#   same developer payload / ini folder as run-lrp.ps1 / run-lrpexit.ps1; never live\engine\). Loaded in ALL three starts (n0 / n0b
#   too: the controls differ from x2 only by the key).
# -HeavyMission: default the ramp mission census_f4_germany_f2.miz (the 1729 exit check flew it).
# Output: live\filled-lrpexit3-<stamp>[-dry]\ (lrpexit3.json, playlist.json, preflight.md), the rig's round fg-diag\runs\<stamp>, then
#   <round>\readout-lrpexit3.md. Exit 0 ok, 2 pre-flight FAIL, 3 the rig made no round, other = the rig's code.
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Payload,
  [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ',
  [string]$HeavyMission = 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\live\missions\census_f4_germany_f2.miz',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$Main = 'E:\Storage\Code Projects\DCSControl'
$FgDiag = Join-Path $Main 'artifacts\motion-study\fg-diag'
$Lane = Join-Path $Main 'artifacts\.lane'
$Order = 'n0,x2,n0b'
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$Out = $null
for ($k = 1; $k -le 50 -and -not $Out; $k++) {
  $cand = Join-Path $Live "filled-lrpexit3-$stamp$(if ($k -gt 1) { "-$k" })$(if ($DryRun) { '-dry' })"
  try { New-Item -ItemType Directory -Path $cand -ErrorAction Stop | Out-Null; $Out = $cand } catch { if (-not (Test-Path -LiteralPath $cand)) { throw } }
}
if (-not $Out) { throw "no free folder filled-lrpexit3-$stamp[-2..-50]" }
function Find-Round([datetime]$Since, [string]$PlaylistPath, [string]$Filled) {   # as run-lrp.ps1
  $runsDir = Join-Path $FgDiag 'runs'
  $hits = foreach ($d in @(Get-ChildItem -LiteralPath $runsDir -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{8}-\d{4}' })) {
    $log = Join-Path $d.FullName 'steps-agent.log'
    if (-not (Test-Path -LiteralPath $log)) { continue }
    $lw = (Get-Item -LiteralPath $log).LastWriteTime
    if ($lw -lt $Since) { continue }
    if (Select-String -LiteralPath $log -SimpleMatch -Quiet -Pattern @("(playlist $PlaylistPath)", "$Filled\")) { [pscustomobject]@{ Dir = $d; At = $lw } }
  }
  @($hits | Sort-Object At -Descending | Select-Object -First 1 | ForEach-Object Dir)[0]
}
$report = [Collections.Generic.List[string]]::new()
$fails = 0; $warns = 0
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
function Row([string]$What, [string]$State, [string]$Detail = '') {
  if ($State -eq 'FAIL') { $script:fails++ } elseif ($State -eq 'WARN') { $script:warns++ }
  $script:report.Add("| $What | $State | $($Detail -replace '\|', '/') |")
  $c = @{ OK = 'Green'; WARN = 'Yellow'; FAIL = 'Red'; INFO = 'Gray' }[$State]
  Write-Host ("{0,-5} {1}{2}" -f $State, $What, $(if ($Detail) { ": $Detail" })) -ForegroundColor $c
}
function Sha([string]$p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant() }
function Has-String([byte[]]$Bytes, [string]$s) {
  $hay = [Text.Encoding]::Latin1.GetString($Bytes)
  foreach ($e in @([Text.Encoding]::ASCII, [Text.Encoding]::Unicode)) { if ($hay.Contains([Text.Encoding]::Latin1.GetString($e.GetBytes($s)), [StringComparison]::Ordinal)) { return $true } }
  $false
}

# ---- inputs -------------------------------------------------------------------------------------------------------
$plan = Get-Content -LiteralPath (Join-Path $Live 'planLRPEXIT3.json') -Raw | ConvertFrom-Json
$it = @($plan.blocks.lrpexit3.items)[0]
if (-not $it) { throw 'planLRPEXIT3.json has no lrpexit3 item (run gen-lrpexit3.ps1)' }
$Trial = (Resolve-Path -LiteralPath $Trial).Path
$cli = Join-Path $Trial 'files\DcsVr.Cli.exe'
Write-Host "== pre-flight lrpexit3 (3 starts n0, x2, n0b; FG off on $(Split-Path $HeavyMission -Leaf); trial $Trial, payload $Payload)"

# ---- machine state ------------------------------------------------------------------------------------------------
foreach ($p in 'DCS', 'DcsControl') { if (Get-Process $p -ErrorAction SilentlyContinue) { Row "$p closed" $soft "$p is running" } else { Row "$p closed" 'OK' } }
$busy = Join-Path $Lane 'pilot-busy.flag'; $lock = Join-Path $Lane 'quiet.lock'
if (Test-Path -LiteralPath $busy) { Row 'pilot-busy.flag absent' $soft 'the pilot uses the PC: no flight' } else { Row 'pilot-busy.flag absent' 'OK' }
if (Test-Path -LiteralPath $lock) { Row 'quiet.lock absent' $soft "held: $((Get-Content -LiteralPath $lock -TotalCount 1))" } else { Row 'quiet.lock absent' 'OK' }
$prompts = @(Get-Process PickerHost, consent, CredentialUIBroker -ErrorAction SilentlyContinue | ForEach-Object { "$($_.ProcessName) pid $($_.Id)" })
Row 'no picker / consent window' $(if ($prompts.Count) { 'WARN' } else { 'OK' }) $(if ($prompts.Count) { "open: $($prompts -join '; ') - close it before the flight" } else { 'none open' })
$free = [Math]::Round((Get-PSDrive E).Free / 1GB)
Row 'free disk on E:' $(if ($free -ge 10) { 'OK' } else { 'FAIL' }) "$free GB (10 GB wanted: logs only)"

# ---- the trial and the research payload ----------------------------------------------------------------------------
if (Test-Path -LiteralPath $cli) { Row 'trial CLI' 'OK' "$cli ($((Get-Item -LiteralPath $cli).VersionInfo.FileVersion))" } else { Row 'trial CLI' 'FAIL' "missing: $cli" }
$payOk = Test-Path -LiteralPath $Payload -PathType Leaf
if ($payOk) {
  $Payload = (Resolve-Path -LiteralPath $Payload).Path
  $pf = Get-Item -LiteralPath $Payload
  Row 'research payload' 'OK' ("{0} ({1:yyyy-MM-dd HH:mm}, sha {2})" -f $Payload, $pf.LastWriteTime, (Sha $Payload).Substring(0, 12))
  $bytes = [IO.File]::ReadAllBytes($Payload)
  foreach ($rq in @($it.requires | Where-Object { $_.string })) {
    $hit = Has-String $bytes ([string]$rq.string)
    Row "payload string '$($rq.string)'" $(if ($hit) { 'OK' } else { 'FAIL' }) $(if ($hit) { "$($rq.what) ($($rq.branch) $($rq.commit))" } else { "not in the payload: not the research build of $($rq.branch)" })
  }
  $trialPay = Join-Path $Trial 'files\components\dcsqvcull\DcsQvCullPayload.dll'
  if ((Test-Path -LiteralPath $trialPay) -and (Sha $trialPay) -eq (Sha $Payload)) { Row 'payload is not the trial''s' 'FAIL' 'the -Payload file is the trial package''s own payload: no research lever' }
} else { Row 'research payload' 'FAIL' "missing: $Payload" }

# ---- tools --------------------------------------------------------------------------------------------------------
$tools = [ordered]@{
  'rig go-fgdiag.ps1' = Join-Path $FgDiag 'go-fgdiag.ps1'
  'rig runner'        = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
  'live\readout_lrp.py' = Join-Path $Live 'readout_lrp.py'
  'live\exitrule.py'  = Join-Path $Live 'exitrule.py'
  "mission $(Split-Path $HeavyMission -Leaf)" = $HeavyMission
}
foreach ($k in $tools.Keys) { Row $k $(if (Test-Path -LiteralPath $tools[$k]) { 'OK' } else { 'FAIL' }) $tools[$k] }
$rx = (& py -3 -I -c "import sys; sys.path.insert(0, r'$Live'); import readout_lrp as r; print(hasattr(r, 'read_exit_check3'))" 2>&1 | Out-String).Trim()
Row 'reader has --exit-check3' $(if ($rx -eq 'True') { 'OK' } else { 'FAIL' }) $rx
$rs = $tools['rig runner']
if (Test-Path -LiteralPath $rs) { foreach ($need in @("'engineini'", "'mark'", "'orbit'", 'function Keep-DcsFront', 'DCS closed normally', 'did not close in 90 s: killed', 'live-writes.tsv')) { $has = Select-String -LiteralPath $rs -SimpleMatch $need -Quiet; Row "rig runner has $need" $(if ($has) { 'OK' } else { 'FAIL' }) $rs } }
$gn = Join-Path $FgDiag 'go-fgdiag.next.ps1'
if ((Test-Path -LiteralPath $gn) -and (Sha $gn) -ne (Sha $tools['rig go-fgdiag.ps1'])) { Row 'go-fgdiag == .next' 'WARN' 'swap-next.ps1 has not run since the last .next edit' } else { Row 'go-fgdiag == .next' 'OK' }

# ---- fill the placeholders ----------------------------------------------------------------------------------------
$eng = Join-Path $Live 'engine-lrp'; New-Item -ItemType Directory -Force (Join-Path $eng 'payload') | Out-Null
$payDst = Join-Path $eng 'payload\DcsQvCullPayload.dll'; $engIni = Join-Path $eng 'DcsQvCull.ini'
if ($payOk -and -not $PreflightOnly -and -not $DryRun) { Copy-Item -LiteralPath $Payload -Destination $payDst -Force }
elseif ($payOk) { $same = (Test-Path -LiteralPath $payDst) -and (Sha $payDst) -eq (Sha $Payload); Row 'deployed developer payload' $(if ($same) { 'OK' } else { 'INFO' }) $(if ($same) { "$payDst = -Payload" } else { "$payDst is copied from -Payload at the flight (pre-flight writes nothing there)" }) }
$j = { param($s) ($s | ConvertTo-Json).Trim('"') }
$map = [ordered]@{ '@@PAYLOAD@@' = (& $j $payDst); '@@ENGINE_INI@@' = (& $j $engIni); '@@REPO@@' = (& $j $Repo); '@@LIVE@@' = (& $j $Live); '@@HEAVY_MISSION@@' = (& $j $HeavyMission) }
$src = Join-Path $Live $it.file
$txt = [IO.File]::ReadAllText($src)
foreach ($k in $map.Keys) { $txt = $txt.Replace($k, $map[$k]) }
$fp = Join-Path $Out (Split-Path $it.file -Leaf)
[IO.File]::WriteAllText($fp, $txt, (New-Object Text.UTF8Encoding($false)))
$left = @(Select-String -LiteralPath $fp -Pattern '@@[A-Z_]+@@' -AllMatches | ForEach-Object { $_.Matches.Value } | Sort-Object -Unique)
Row 'placeholders filled' $(if ($left.Count) { 'FAIL' } else { 'OK' }) $(if ($left.Count) { "left: $($left -join ', ')" } else { $fp })

# ---- the scenario as the exit check v3 needs it -------------------------------------------------------------------
$s = Get-Content -LiteralPath $fp -Raw | ConvertFrom-Json
$names = @($s.arms | ForEach-Object name)
Row 'arms n0, x2, n0b in that order' $(if (($names -join ',') -eq $Order -and ($s.flyOrder -join ',') -eq $Order) { 'OK' } else { 'FAIL' }) "arms $($names -join ', '), fly order $($s.flyOrder -join ',') (regenerate with gen-lrpexit3.ps1)"
$bad = @()
foreach ($a in @($s.arms)) {
  $cur = [string]$s.engineIniPre.Views.LrPeriphery; $atMark = @{}; $seen = @($cur)
  foreach ($x in @($a.schedule)) {
    if ($x.do -eq 'engineini') { if ([string]$x.section -ne 'Views' -or @($x.set.PSObject.Properties).Count -ne 1 -or $null -eq $x.set.LrPeriphery) { $bad += "$($a.name): engineini sets something else" } else { $cur = [string]$x.set.LrPeriphery; $seen += $cur } }
    if ($x.do -eq 'mark') { $atMark[[string]$x.label] = $cur }
  }
  if ($atMark['settle'] -ne '0') { $bad += "$($a.name): key $($atMark['settle']) at settle (want 0)" }
  if ($a.name -eq 'x2') {
    if ($atMark['engaged'] -ne '2') { $bad += "x2: key $($atMark['engaged']) at engaged (want 2)" }
    if ($atMark['end'] -ne '2' -or $cur -ne '2') { $bad += "x2: key $cur at the close (want 2)" }
  } else {
    if (-not $atMark.ContainsKey('hold')) { $bad += "$($a.name): no ""hold"" mark" }
    if (@($seen | Where-Object { $_ -ne '0' }).Count) { $bad += "$($a.name): key $((@($seen | Where-Object { $_ -ne '0' }))[0]) written (a control never engages: 0 only)" }
    if ($atMark.ContainsKey('engaged')) { $bad += "$($a.name): an ""engaged"" mark in a control" }
  }
  if ($a.mission -ne $HeavyMission) { $bad += "$($a.name): mission $($a.mission)" }
  if ($a.profileOverrides.frameGen -ne 'Off') { $bad += "$($a.name): frameGen $($a.profileOverrides.frameGen) (want Off)" }
}
Row 'key at every mark and at the close' $(if ($bad.Count) { 'FAIL' } else { 'OK' }) $(if ($bad.Count) { ($bad | Select-Object -First 4) -join '; ' } else { 'settle 0; x2 2 from engaged through the close; n0 / n0b 0 the whole start (never engaged); same mission, FG off' })
$v = $s.engineIniPre.Views
Row 'engineIniPre [Views]' $(if ([string]$v.LrPeriphery -eq '0' -and [string]$v.ThreeViews -eq '0') { 'OK' } else { 'FAIL' }) "LrPeriphery=$($v.LrPeriphery) ThreeViews=$($v.ThreeViews) (each start begins at 0)"
$po = $s.profileOverrides
Row 'developer payload / ini (all arms)' $(if ([string]$po.engineDevPayloadPath -eq $payDst -and [string]$po.engineDevIniPath -eq $engIni -and [string]$s.engineDevIni -eq $engIni) { 'OK' } else { 'FAIL' }) "$($po.engineDevPayloadPath); $($s.engineDevIni)"
$badF = @(@($s.profileOverrides) + @($s.arms | ForEach-Object { $_.profileOverrides } | Where-Object { $_ }) | Where-Object { $_.freeVram -ne $false -or $_.lowerMonitor -ne $false })
Row 'test flags' $(if ($badF.Count -or $s.keepDcsFront -ne $true) { 'FAIL' } else { 'OK' }) 'freeVram=false, lowerMonitor=false, keepDcsFront=true'

$mins = [Math]::Round([double]$it.minutes + 4)
$pl = Join-Path $Out 'playlist.json'
[IO.File]::WriteAllText($pl, ([ordered]@{ items = @([ordered]@{ scenario = $fp; arms = $Order; label = $s.name; minutes = [double]$it.minutes }); pauseSec = 60; readyMinSec = 15; keepGoing = $true; expectedMinutes = $mins } | ConvertTo-Json -Depth 6), (New-Object Text.UTF8Encoding($false)))
Row 'estimate' 'INFO' "3 DCS starts, about $mins min by the rig formula; ~12 min by the overhead measured on 2026-12-09 (flights $(($it.arms | ForEach-Object flightSeconds) -join ' + ') s)"
Row 'headset' 'INFO' 'awake recipe: headset on its stand facing the light, screen saver Off, Pimax Play running'

$md = @("# Pre-flight lrpexit3 $stamp", '', "trial: $Trial", "payload: $Payload -> $payDst", "repo: $Repo", "mission: $HeavyMission", '', '| check | state | detail |', '|---|---|---|') + $report + @('', "FAIL $fails, WARN $warns")
[IO.File]::WriteAllLines((Join-Path $Out 'preflight.md'), $md)
Write-Host "pre-flight: FAIL $fails, WARN $warns -> $(Join-Path $Out 'preflight.md')"
if ($PreflightOnly) { exit $(if ($fails) { 2 } else { 0 }) }
if ($fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL; -Force to fly anyway)'; exit 2 }

# ---- the flight ---------------------------------------------------------------------------------------------------
try { (Get-Process -Id $PID).PriorityClass = 'Normal' } catch { }
$rigStart = (Get-Date).AddSeconds(-2)
$ga = @('-NoProfile', '-File', (Join-Path $FgDiag 'go-fgdiag.ps1'), '-Cli', $cli, '-Playlist', $pl)
if ($DryRun) { $ga += '-DryRun' }
Write-Host "pwsh $($ga -join ' ')"
& pwsh @ga
$rc = $LASTEXITCODE
$round = Find-Round $rigStart $pl $Out
if (-not $round) { Write-Host "the rig made no round folder for $pl (exit $rc)"; exit $(if ($rc) { $rc } elseif ($DryRun) { 0 } else { 3 }) }
Write-Host "round: $($round.FullName) (rig exit $rc)"
Copy-Item -LiteralPath (Join-Path $Out 'preflight.md') -Destination $round.FullName -Force
if ($DryRun) { Write-Host 'dry run: no read-out (nothing flown)'; exit $rc }
try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch { }
& py -3 -I (Join-Path $Live 'readout_lrp.py') --exit-check3 --run $round.FullName --repo $Repo --heavy-mission (Split-Path $HeavyMission -Leaf)
$rr = $LASTEXITCODE
exit $(if ($rc) { $rc } else { $rr })
