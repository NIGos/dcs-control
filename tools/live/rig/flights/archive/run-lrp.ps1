#Requires -Version 7
# lrp (2026-12-09): the left+right periphery one-pass ceiling in one go, standalone (does not call run-block1.ps1): fills the
# placeholders of lrp\lrp.json (gen-lrp.ps1) with the RESEARCH payload given here, checks the machine, the payload and the
# scenario, then flies the playlist with the rig (artifacts\motion-study\fg-diag\go-fgdiag.ps1, one DCS start) and reads out
# (readout_lrp.py).
#   pwsh -NoProfile -File run-lrp.ps1 -Trial <package folder> -Payload <research DcsQvCullPayload.dll> [-Repo <checkout>]
#        [-PreflightOnly] [-DryRun] [-Force]
# -Trial: the trial package (files\DcsVr.Cli.exe drives the rig). -Payload: the DCSQV_DEV_RESEARCH build of branch
#   perf/f9-lr-periphery (NOT the trial package's payload); copied to live\engine-lrp\payload\DcsQvCullPayload.dll, the engine
#   developer ini is live\engine-lrp\DcsQvCull.ini (never live\engine\, which the block runs use).
# -PreflightOnly: checks + filled files, no flight. -DryRun: checks + the rig's dry run (go-fgdiag -DryRun: the runner's dry
#   run, nothing applied, nothing started). -Force: fly despite check FAILs.
# Output: live\filled-lrp-<stamp>[-dry]\ (lrp.json, playlist.json, preflight.md), the rig's round fg-diag\runs\<yyyyMMdd-HHmm>,
#   then <round>\readout-lrp.md. The symbolised WPR captures: wpr-readout.ps1 -Run <round> afterwards (DCS closed).
# Exit 0 ok, 2 pre-flight FAIL, 3 the rig made no round, other = the rig's code.
# cap1 (2026-12-09): TWO starts now (gen-lrp.ps1): arm lrp = the verdict, FG off + DLSS 5 on the heavy mission (-HeavyMission,
#   default the submit item's heavy_germany_f4.miz: FG off ran uncapped there), arm lrpfg = headroom REPORT in the pilot FG regime
#   on the ramp. The verdict arm's watchdog ABORTs when its A/A is capped (capcheck.py, "capped: frame interval cannot move").
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Payload,
  [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ',
  [string]$HeavyMission = 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\live\missions\heavy_germany_f4.miz',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$Main = 'E:\Storage\Code Projects\DCSControl'
$FgDiag = Join-Path $Main 'artifacts\motion-study\fg-diag'
$Lane = Join-Path $Main 'artifacts\.lane'
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
# smoke 2026-12-09 (run-block1.ps1's fix): the folder claimed atomically, <stamp>-2, -3 ... on a same-minute collision.
$Out = $null
for ($k = 1; $k -le 50 -and -not $Out; $k++) {
  $cand = Join-Path $Live "filled-lrp-$stamp$(if ($k -gt 1) { "-$k" })$(if ($DryRun) { '-dry' })"
  try { New-Item -ItemType Directory -Path $cand -ErrorAction Stop | Out-Null; $Out = $cand } catch { if (-not (Test-Path -LiteralPath $cand)) { throw } }
}
if (-not $Out) { throw "no free folder filled-lrp-$stamp[-2..-50]" }
# The rig's round of THIS run (as run-block1.ps1 Find-Round): steps-agent.log written since the rig started and naming
# this run's playlist or one of its filled scenarios; the newest wins.
function Find-Round([datetime]$Since, [string]$PlaylistPath, [string]$Filled) {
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
function Has-String([byte[]]$Bytes, [string]$s) {   # ASCII or UTF-16LE, as run-block1.ps1
  $hay = [Text.Encoding]::Latin1.GetString($Bytes)
  foreach ($e in @([Text.Encoding]::ASCII, [Text.Encoding]::Unicode)) { if ($hay.Contains([Text.Encoding]::Latin1.GetString($e.GetBytes($s)), [StringComparison]::Ordinal)) { return $true } }
  $false
}

# ---- inputs -------------------------------------------------------------------------------------------------------
$plan = Get-Content -LiteralPath (Join-Path $Live 'planLRP.json') -Raw | ConvertFrom-Json
$it = @($plan.blocks.lrp.items)[0]
if (-not $it) { throw 'planLRP.json has no lrp item (run gen-lrp.ps1)' }
$Trial = (Resolve-Path -LiteralPath $Trial).Path
$cli = Join-Path $Trial 'files\DcsVr.Cli.exe'
$Mission = Join-Path $Main 'artifacts\gpu-review\live\missions\census_f4_germany_f2.miz'   # the FG report arm (lrpfg)
Write-Host "== pre-flight lrp (2 starts: lrp FG off on $(Split-Path $HeavyMission -Leaf), lrpfg pilot FG on the ramp; trial $Trial, payload $Payload)"

# ---- machine state ------------------------------------------------------------------------------------------------
foreach ($p in 'DCS', 'DcsControl') { if (Get-Process $p -ErrorAction SilentlyContinue) { Row "$p closed" $soft "$p is running" } else { Row "$p closed" 'OK' } }
$busy = Join-Path $Lane 'pilot-busy.flag'; $lock = Join-Path $Lane 'quiet.lock'
if (Test-Path -LiteralPath $busy) { Row 'pilot-busy.flag absent' $soft 'the pilot uses the PC: no flight' } else { Row 'pilot-busy.flag absent' 'OK' }
if (Test-Path -LiteralPath $lock) { Row 'quiet.lock absent' $soft "held: $((Get-Content -LiteralPath $lock -TotalCount 1))" } else { Row 'quiet.lock absent' 'OK' }
$prompts = @(Get-Process PickerHost, consent, CredentialUIBroker -ErrorAction SilentlyContinue | ForEach-Object { "$($_.ProcessName) pid $($_.Id)" })
Row 'no picker / consent window' $(if ($prompts.Count) { 'WARN' } else { 'OK' }) $(if ($prompts.Count) { "open: $($prompts -join '; ') - close it before the flight" } else { 'none open' })
$free = [Math]::Round((Get-PSDrive E).Free / 1GB)
Row 'free disk on E:' $(if ($free -ge 30) { 'OK' } else { 'FAIL' }) "$free GB (30 GB wanted: WPR, captures)"

# ---- the trial and the research payload ----------------------------------------------------------------------------
if (Test-Path -LiteralPath $cli) { Row 'trial CLI' 'OK' "$cli ($((Get-Item -LiteralPath $cli).VersionInfo.FileVersion))" } else { Row 'trial CLI' 'FAIL' "missing: $cli" }
$man = Join-Path $Trial 'release-manifest.json'
if (Test-Path -LiteralPath $man) { $m = Get-Content -LiteralPath $man -Raw | ConvertFrom-Json; Row 'release manifest' 'INFO' "version $($m.version), commit $($m.commit)" } else { Row 'release manifest' 'WARN' "missing: $man" }
$payOk = Test-Path -LiteralPath $Payload -PathType Leaf
if ($payOk) {
  $Payload = (Resolve-Path -LiteralPath $Payload).Path
  $pf = Get-Item -LiteralPath $Payload
  Row 'research payload' 'OK' ("{0} ({1} {2:yyyy-MM-dd HH:mm}, sha {3})" -f $Payload, $pf.VersionInfo.FileVersion, $pf.LastWriteTime, (Sha $Payload).Substring(0, 12))
  $bytes = [IO.File]::ReadAllBytes($Payload)
  foreach ($rq in @($it.requires | Where-Object { $_.string })) {
    $hit = Has-String $bytes ([string]$rq.string)
    Row "payload string '$($rq.string)'" $(if ($hit) { 'OK' } else { 'FAIL' }) $(if ($hit) { "$($rq.what) ($($rq.branch) $($rq.commit))" } else { "not in the payload: not the research build of $($rq.branch) ($($rq.what)); the lever cannot be switched" })
  }
  $trialPay = Join-Path $Trial 'files\components\dcsqvcull\DcsQvCullPayload.dll'
  if ((Test-Path -LiteralPath $trialPay) -and (Sha $trialPay) -eq (Sha $Payload)) { Row 'payload is not the trial''s' 'WARN' 'the -Payload file is the trial package''s own payload: the release build has no research lever' }
} else { Row 'research payload' 'FAIL' "missing: $Payload" }

# ---- tools --------------------------------------------------------------------------------------------------------
$tools = [ordered]@{
  'rig go-fgdiag.ps1' = Join-Path $FgDiag 'go-fgdiag.ps1'
  'rig runner'        = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
  'live\etwcap-sym.ps1' = Join-Path $Live 'etwcap-sym.ps1'
  'live\wpr-readout.ps1' = Join-Path $Live 'wpr-readout.ps1'
  'live\readout_lrp.py' = Join-Path $Live 'readout_lrp.py'
  "mission $(Split-Path $Mission -Leaf)" = $Mission
  "heavy mission $(Split-Path $HeavyMission -Leaf)" = $HeavyMission
  'live\capcheck.py' = Join-Path $Live 'capcheck.py'
}
foreach ($k in $tools.Keys) { Row $k $(if (Test-Path -LiteralPath $tools[$k]) { 'OK' } else { 'FAIL' }) $tools[$k] }
$etw = @((Join-Path $Repo 'tools\etw\etwcap.ps1'), 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-integ\tools\etw\etwcap.ps1') | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
Row 'etwcap.ps1 (etwcap-sym.ps1 runs it)' $(if ($etw) { 'OK' } else { 'FAIL' }) $(if ($etw) { $etw } else { "not in $Repo nor f9-integ" })
$rs = $tools['rig runner']
if (Test-Path -LiteralPath $rs) { foreach ($need in @("'engineini'", "'sidescript'", "'capture'", "'shot'", "'mark'", 'function Keep-DcsFront', "'watchdog'")) { $has = Select-String -LiteralPath $rs -SimpleMatch $need -Quiet; Row "rig runner has $need" $(if ($has) { 'OK' } else { 'FAIL' }) $rs } }
$gn = Join-Path $FgDiag 'go-fgdiag.next.ps1'
if ((Test-Path -LiteralPath $gn) -and (Sha $gn) -ne (Sha $tools['rig go-fgdiag.ps1'])) { Row 'go-fgdiag == .next' 'WARN' 'swap-next.ps1 has not run since the last .next edit' } else { Row 'go-fgdiag == .next' 'OK' }
$sym = Join-Path $Main '.cache\symbols'
Row 'symbol cache' $(if (Test-Path -LiteralPath $sym) { 'OK' } else { 'WARN' }) "$sym (without it the WPR read-out has addresses, not names)"

# ---- fill the placeholders ----------------------------------------------------------------------------------------
$eng = Join-Path $Live 'engine-lrp'; New-Item -ItemType Directory -Force (Join-Path $eng 'payload') | Out-Null
$payDst = Join-Path $eng 'payload\DcsQvCullPayload.dll'; $engIni = Join-Path $eng 'DcsQvCull.ini'
if ($payOk) { Copy-Item -LiteralPath $Payload -Destination $payDst -Force }
$j = { param($s) ($s | ConvertTo-Json).Trim('"') }    # JSON-escaped path (backslashes doubled)
$map = [ordered]@{ '@@PAYLOAD@@' = (& $j $payDst); '@@ENGINE_INI@@' = (& $j $engIni); '@@REPO@@' = (& $j $Repo); '@@LIVE@@' = (& $j $Live); '@@HEAVY_MISSION@@' = (& $j $HeavyMission) }
$src = Join-Path $Live $it.file
$txt = [IO.File]::ReadAllText($src)
foreach ($k in $map.Keys) { $txt = $txt.Replace($k, $map[$k]) }
$fp = Join-Path $Out (Split-Path $it.file -Leaf)
[IO.File]::WriteAllText($fp, $txt, (New-Object Text.UTF8Encoding($false)))
$left = @(Select-String -LiteralPath $fp -Pattern '@@[A-Z_]+@@' -AllMatches | ForEach-Object { $_.Matches.Value } | Sort-Object -Unique)
Row 'placeholders filled' $(if ($left.Count) { 'FAIL' } else { 'OK' }) $(if ($left.Count) { "left: $($left -join ', ')" } else { $fp })

# ---- the scenario as LIVE_PLAN asks -----------------------------------------------------------------------------------
$s = Get-Content -LiteralPath $fp -Raw | ConvertFrom-Json
$armV = @($s.arms | Where-Object { $_.name -eq 'lrp' })[0]; $armF = @($s.arms | Where-Object { $_.name -eq 'lrpfg' })[0]
Row 'arms lrp + lrpfg (cap1)' $(if ($armV -and $armF -and ($s.flyOrder -join ',') -eq 'lrp,lrpfg') { 'OK' } else { 'FAIL' }) "arms $(($s.arms | ForEach-Object name) -join ', '), fly order $($s.flyOrder -join ',') (regenerate with gen-lrp.ps1)"
$sch = @($armV.schedule)
$mk = @($sch | Where-Object { $_.do -eq 'mark' } | ForEach-Object { [string]$_.label })
$nAa = @($mk | Where-Object { $_ -match '^aa [12]$' }).Count; $nB = @($mk | Where-Object { $_ -match '^block \d+ (on|off)$' }).Count; $nW = @($mk | Where-Object { $_ -match '^wblock \d+ (on|off)$' }).Count
Row 'scenario marks (lrp)' $(if ($nAa -eq 2 -and $nB -eq 16 -and $nW -eq 8) { 'OK' } else { 'FAIL' }) "aa $nAa (2), block $nB (16), wblock $nW (8)"
$mkF = @($armF.schedule | Where-Object { $_.do -eq 'mark' } | ForEach-Object { [string]$_.label })
$nFa = @($mkF | Where-Object { $_ -match '^aa [12]$' }).Count; $nFb = @($mkF | Where-Object { $_ -match '^block \d+ (on|off)$' }).Count
Row 'scenario marks (lrpfg)' $(if ($nFa -eq 2 -and $nFb -eq [int]$it.fgBlocks -and $nFb -ge 6) { 'OK' } else { 'FAIL' }) "aa $nFa (2), block $nFb ($($it.fgBlocks))"
$eis = @(@($sch) + @($armF.schedule) | Where-Object { $_.do -eq 'engineini' })
$badEi = @($eis | Where-Object { [string]$_.section -ne 'Views' -or @($_.set.PSObject.Properties).Count -ne 1 -or $null -eq $_.set.LrPeriphery -or [string]$_.set.LrPeriphery -notin '0', '1', '2' })
Row 'engineini steps' $(if ($eis.Count -and -not $badEi.Count) { 'OK' } else { 'FAIL' }) $(if ($badEi.Count) { "$($badEi.Count) step(s) set something other than [Views] LrPeriphery in {0,1,2}: $(($badEi | Select-Object -First 1 | ConvertTo-Json -Compress -Depth 4))" } else { "$($eis.Count) steps, all [Views] LrPeriphery in {0,1,2}" })
# the value in effect at every block mark: block on = 2, wblock on = 1, off / aa = 0
$wrong = @()
foreach ($x in @([pscustomobject]@{ do = 'armstart' }) + $sch + @([pscustomobject]@{ do = 'armstart' }) + @($armF.schedule)) {
  if ($x.do -eq 'armstart') { $curV = [string]$s.engineIniPre.Views.LrPeriphery; continue }   # each arm is its own DCS start
  if ($x.do -eq 'engineini' -and $null -ne $x.set.LrPeriphery) { $curV = [string]$x.set.LrPeriphery }
  if ($x.do -eq 'mark') {
    $l = [string]$x.label
    $want = $(if ($l -match '^block \d+ on$') { '2' } elseif ($l -match '^wblock \d+ on$') { '1' } elseif ($l -match '^(w?block \d+ off|aa [12]|post 0)$') { '0' } elseif ($l -eq 'post 2') { '2' } else { $null })
    if ($null -ne $want -and $curV -ne $want) { $wrong += "$l=$curV (want $want)" }
  }
}
Row 'key value at every mark' $(if ($wrong.Count) { 'FAIL' } else { 'OK' }) $(if ($wrong.Count) { ($wrong | Select-Object -First 4) -join '; ' } else { 'block on 2, wblock on 1, off / aa / post 0 = 0, post 2 = 2' })
$v = $s.engineIniPre.Views
Row 'engineIniPre [Views]' $(if ([string]$v.LrPeriphery -eq '0' -and [string]$v.ThreeViews -eq '0' -and [string]$s.engineIniPre.D3D.SmallExactLogSec -eq '2' -and [string]$s.engineIniPre.Log.PerfIntervalSec -eq '2') { 'OK' } else { 'FAIL' }) "LrPeriphery=$($v.LrPeriphery) ThreeViews=$($v.ThreeViews); perf 2 s, small exact 2 s"
$po = $s.profileOverrides
Row 'developer payload / ini' $(if ([string]$po.engineDevPayloadPath -eq $payDst -and [string]$po.engineDevIniPath -eq $engIni -and [string]$s.engineDevIni -eq $engIni) { 'OK' } else { 'FAIL' }) "$($po.engineDevPayloadPath); $($s.engineDevIni)"
$pv = $armV.profileOverrides; $pf = $armF.profileOverrides
Row 'lrp profile: FG OFF (uncapped verdict, cap1)' $(if ($pv.frameGen -eq 'Off' -and $pv.neuralRendering -eq $true -and -not $po.frameGen) { 'OK' } else { 'FAIL' }) "frameGen $($pv.frameGen), DLSS 5 (neuralRendering) $($pv.neuralRendering); scenario-level frameGen '$($po.frameGen)' (must be empty)"
Row 'lrpfg profile: pilot FG' $(if ($pf.frameGen -eq 'Nvidia' -and [int]$pf.frameGenFactor -eq 0 -and $pf.frameGenAdaptiveCadence -eq $true -and $pf.neuralRendering -eq $true) { 'OK' } else { 'FAIL' }) "frameGen $($pf.frameGen), factor $($pf.frameGenFactor), adaptive cadence $($pf.frameGenAdaptiveCadence), DLSS 5 $($pf.neuralRendering)"
$bad = @(@($s.profileOverrides) + @($s.arms | ForEach-Object { $_.profileOverrides } | Where-Object { $_ }) | Where-Object { $_.freeVram -ne $false -or $_.lowerMonitor -ne $false })
Row 'test flags' $(if ($bad.Count -or $s.keepDcsFront -ne $true) { 'FAIL' } else { 'OK' }) 'freeVram=false, lowerMonitor=false, keepDcsFront=true'
$ss = @($sch | Where-Object { $_.do -eq 'sidescript' -and $_.script -like '*etwcap-sym.ps1' -and (Test-Path -LiteralPath $_.script) })
Row 'WPR side scripts' $(if ($ss.Count -eq 2) { 'OK' } else { 'FAIL' }) "$($ss.Count) of 2 (etwcap-sym.ps1, filled path exists)"
Row 'post pictures' $(if (@($sch | Where-Object { $_.do -eq 'shot' }).Count -eq 2 -and @($sch | Where-Object { $_.do -eq 'capture' }).Count -eq 2) { 'OK' } else { 'FAIL' }) '1 shot + 1 capture per state 0 / 2 (a human look; the picture is wrong on purpose in state 2)'
Row 'missions' $(if ($armV.mission -eq $HeavyMission -and $armF.mission -eq $Mission) { 'OK' } else { 'FAIL' }) "lrp $($armV.mission); lrpfg $($armF.mission)"
# r9c (pilot 2026-12-09): the in-flight watchdog step (after the A/A and blocks 1-2: lever engaged, A/A in limits, FLY, fps)
$wdo = (& pwsh -NoProfile -File (Join-Path $Live 'add-watchdog.ps1') -Scenario $fp -Item 'lrp' -Block 'lrp' -Live $Live -Repo $Repo 2>&1 | Out-String).Trim()
Row 'watchdog' $(if ($LASTEXITCODE -eq 0) { 'OK' } else { 'FAIL' }) $wdo

$mins = [Math]::Round([double]$it.minutes + 4)
$pl = Join-Path $Out 'playlist.json'
[IO.File]::WriteAllText($pl, ([ordered]@{ items = @([ordered]@{ scenario = $fp; arms = 'lrp,lrpfg'; label = $s.name; minutes = [double]$it.minutes }); pauseSec = 60; readyMinSec = 15; keepGoing = $true; expectedMinutes = $mins } | ConvertTo-Json -Depth 6), (New-Object Text.UTF8Encoding($false)))
Row 'estimate' 'INFO' "2 DCS starts, about $mins min (flights $(($it.arms | ForEach-Object flightSeconds) -join ' + ') s + 2 x 270 s start + 4 min round)"
Row 'VRAM idle' 'INFO' 'not read here (no GPU query): the rig''s own VRAM gate checks before the start'
Row 'headset' 'INFO' 'awake recipe: headset on its stand facing the light, screen saver Off, Pimax Play running'

$md = @("# Pre-flight lrp $stamp", '', "trial: $Trial", "payload: $Payload -> $payDst", "repo: $Repo", '', '| check | state | detail |', '|---|---|---|') + $report + @('', "FAIL $fails, WARN $warns")
[IO.File]::WriteAllLines((Join-Path $Out 'preflight.md'), $md)
Write-Host "pre-flight: FAIL $fails, WARN $warns -> $(Join-Path $Out 'preflight.md')"
if ($PreflightOnly) { exit $(if ($fails) { 2 } else { 0 }) }
if ($fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL; -Force to fly anyway)'; exit 2 }

# ---- the flight ---------------------------------------------------------------------------------------------------
try { (Get-Process -Id $PID).PriorityClass = 'Normal' } catch { }    # DCS inherits the rig's priority
$rigStart = (Get-Date).AddSeconds(-2)
$ga = @('-NoProfile', '-File', (Join-Path $FgDiag 'go-fgdiag.ps1'), '-Cli', $cli, '-Playlist', $pl)
if ($DryRun) { $ga += '-DryRun' }
Write-Host "pwsh $($ga -join ' ')"
& pwsh @ga
$rc = $LASTEXITCODE
$round = Find-Round $rigStart $pl $Out
if (-not $round) { Write-Host "the rig made no round folder for $pl (no runs\ steps-agent.log written since $($rigStart.ToString('HH:mm:ss')) names it; exit $rc)"; exit $(if ($rc) { $rc } elseif ($DryRun) { 0 } else { 3 }) }
Write-Host "round: $($round.FullName) (rig exit $rc)"
Copy-Item -LiteralPath (Join-Path $Out 'preflight.md') -Destination $round.FullName -Force
if ($DryRun) { Write-Host 'dry run: no read-out (nothing flown)'; exit $rc }
try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch { }
& py -3 -I (Join-Path $Live 'readout_lrp.py') --run $round.FullName --repo $Repo --plan (Join-Path $Live 'planLRP.json') --heavy-mission (Split-Path $HeavyMission -Leaf)
$rr = $LASTEXITCODE
Write-Host "WPR captures: pwsh -NoProfile -File $(Join-Path $Live 'wpr-readout.ps1') -Run $($round.FullName) (DCS closed)"
exit $(if ($rc) { $rc } else { $rr })
