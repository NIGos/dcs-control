#Requires -Version 7
# run-vbgate-cpu10.ps1 (2026-12-11): copy of run-vbgate.ps1 for the vg_cpu refly with 10 pairs (gen-vgcpu10.py;
# planVBGATE_cpu10.json, vbgatebgate_cpu10.json; reader and rule unchanged). Only the plan file and the regime check differ.
# Original header: run-vbgate.ps1 (2026-12-10): the vbgate item (gen-vbgate.ps1 / planVBGATE.json: the bottleneck-gated vb pin switch, N4 [D3D]
# TreesByLimit with the pinned cost set) in one go, standalone. A copy of run-refly.ps1 (not changed) pointed at
# planVBGATE.json / vbgate\vbgate.json and readout_vbgate.py: fills the placeholders with the TRIAL's own payload (no rebuild:
# trial-r10 has the pinned cost set; files\components\dcsqvcull\DcsQvCullPayload.dll, copied to live\engine-vbgate\payload\ -
# NOT in -PreflightOnly; engine developer ini live\engine-vbgate\DcsQvCull.ini, never live\engine\ which the block runs use),
# checks the machine, the package and the scenario, flies it with the rig (fg-diag\go-fgdiag.ps1) and reads out
# (readout_vbgate.py, criteria pre-registered in its docstring).
#   pwsh -NoProfile -File run-vbgate.ps1 -Trial <package folder> [-Item vbgate] [-Repo <checkout>] [-HeavyMission <.miz>]
#        [-PreflightOnly] [-DryRun] [-Force]
# Output: live\filled-vbgate-<stamp>[-pre|-dry]\ (vbgate.json, playlist.json, preflight.md), the rig's round
#   fg-diag\runs\<yyyyMMdd-HHmm>, <round>\readout-vbgate.md / .json, and live\vbgate\last-vbgate.json ({ item, round, verdict }).
# Exit 0 ok, 2 pre-flight FAIL, 3 the rig made no round, other = the rig's code.
param([ValidateSet('vbgate')][string]$Item = 'vbgate',
  [Parameter(Mandatory)][string]$Trial,
  [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r10-integ',
  [string]$HeavyMission = 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\live\missions\heavy_germany_f4.miz',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$Main = 'E:\Storage\Code Projects\DCSControl'
$FgDiag = Join-Path $Main 'artifacts\motion-study\fg-diag'
$Lane = Join-Path $Main 'artifacts\.lane'
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$Out = $null
for ($k = 1; $k -le 50 -and -not $Out; $k++) {
  $cand = Join-Path $Live "filled-$Item-$stamp$(if ($k -gt 1) { "-$k" })$(if ($PreflightOnly) { '-pre' } elseif ($DryRun) { '-dry' })"
  try { New-Item -ItemType Directory -Path $cand -ErrorAction Stop | Out-Null; $Out = $cand } catch { if (-not (Test-Path -LiteralPath $cand)) { throw } }
}
if (-not $Out) { throw "no free folder filled-$Item-$stamp[-2..-50]" }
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
function Has-String([byte[]]$Bytes, [string]$s) {   # ASCII or UTF-16LE, as run-block1.ps1
  $hay = [Text.Encoding]::Latin1.GetString($Bytes)
  foreach ($e in @([Text.Encoding]::ASCII, [Text.Encoding]::Unicode)) { if ($hay.Contains([Text.Encoding]::Latin1.GetString($e.GetBytes($s)), [StringComparison]::Ordinal)) { return $true } }
  $false
}

# ---- inputs -------------------------------------------------------------------------------------------------------
$plan = Get-Content -LiteralPath (Join-Path $Live 'planVBGATE_cpu10.json') -Raw | ConvertFrom-Json
$it = @($plan.blocks.vbgate.items | Where-Object { $_.name -eq $Item })[0]
if (-not $it) { throw "planVBGATE.json has no item $Item (run gen-vbgate.ps1)" }
$Trial = (Resolve-Path -LiteralPath $Trial).Path
$cli = Join-Path $Trial 'files\DcsVr.Cli.exe'; $comp = Join-Path $Trial 'files\components'
$Ramp = Join-Path $Main 'artifacts\gpu-review\live\missions\census_f4_germany_f2.miz'
$Low = Join-Path $Main 'artifacts\gpu-review\live\missions\census_germany_low.miz'
Write-Host "== pre-flight $Item ($($it.starts) start(s): $(($it.arms | ForEach-Object { "$($_.name) [$($_.regime)]" }) -join '; '); trial $Trial)"

# ---- machine state ------------------------------------------------------------------------------------------------
foreach ($p in 'DCS', 'DcsControl') { if (Get-Process $p -ErrorAction SilentlyContinue) { Row "$p closed" $soft "$p is running" } else { Row "$p closed" 'OK' } }
$busy = Join-Path $Lane 'pilot-busy.flag'; $lock = Join-Path $Lane 'quiet.lock'
if (Test-Path -LiteralPath $busy) { Row 'pilot-busy.flag absent' $soft 'the pilot uses the PC: no flight' } else { Row 'pilot-busy.flag absent' 'OK' }
if (Test-Path -LiteralPath $lock) { Row 'quiet.lock absent' $soft "held: $((Get-Content -LiteralPath $lock -TotalCount 1))" } else { Row 'quiet.lock absent' 'OK' }
$prompts = @(Get-Process PickerHost, consent, CredentialUIBroker -ErrorAction SilentlyContinue | ForEach-Object { "$($_.ProcessName) pid $($_.Id)" })
Row 'no picker / consent window' $(if ($prompts.Count) { 'WARN' } else { 'OK' }) $(if ($prompts.Count) { "open: $($prompts -join '; ') - close it before the flight" } else { 'none open' })
$free = [Math]::Round((Get-PSDrive E).Free / 1GB)
Row 'free disk on E:' $(if ($free -ge 30) { 'OK' } else { 'FAIL' }) "$free GB (30 GB wanted: captures)"

# ---- the trial package ----------------------------------------------------------------------------------------------
if (Test-Path -LiteralPath $cli) { Row 'trial CLI' 'OK' "$cli ($((Get-Item -LiteralPath $cli).VersionInfo.FileVersion))" } else { Row 'trial CLI' 'FAIL' "missing: $cli" }
$man = Join-Path $Trial 'release-manifest.json'
if (Test-Path -LiteralPath $man) { $m = Get-Content -LiteralPath $man -Raw | ConvertFrom-Json; Row 'release manifest' 'INFO' "version $($m.version), commit $($m.commit)" } else { Row 'release manifest' 'WARN' "missing: $man" }
$payloadSrc = Join-Path $comp 'dcsqvcull\DcsQvCullPayload.dll'
$payOk = Test-Path -LiteralPath $payloadSrc -PathType Leaf
Row 'trial payload' $(if ($payOk) { 'OK' } else { 'FAIL' }) $(if ($payOk) { "$payloadSrc (sha $((Sha $payloadSrc).Substring(0, 12)); no rebuild: the package as it is)" } else { "missing: $payloadSrc" })
foreach ($rq in @($it.requires | Where-Object { $_ })) {
  $fl = $(if ($rq.dll -eq 'cheeky') { @(Get-ChildItem -LiteralPath (Join-Path $comp 'cheeky-focus') -Recurse -File -Include *.dll -ErrorAction SilentlyContinue | ForEach-Object FullName) }
    else { $dp = Join-Path $comp ([string]$rq.dll); if (Test-Path -LiteralPath $dp) { @($dp) } else { @() } })
  $hit = @($fl | Where-Object { Has-String ([IO.File]::ReadAllBytes($_)) ([string]$rq.string) })
  Row "string '$($rq.string)'" $(if ($hit.Count) { 'OK' } else { 'FAIL' }) $(if ($hit.Count) { "$($rq.what): in $(($hit | ForEach-Object { $_.Substring($comp.Length + 1) }) -join ', ')" } elseif (-not $fl.Count) { "no DLL for '$($rq.dll)' in the trial" } else { "$($rq.what): not in $($rq.dll): the trial cannot fly this item" })
}

# ---- tools ----------------------------------------------------------------------------------------------------------
$tools = [ordered]@{
  'rig go-fgdiag.ps1' = Join-Path $FgDiag 'go-fgdiag.ps1'
  'rig runner' = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
  'live\readout_vbgate.py' = Join-Path $Live 'readout_vbgate.py'
  'live\readout_refly.py' = Join-Path $Live 'readout_refly.py'
  'live\readout_block2.py' = Join-Path $Live 'readout_block2.py'
  'live\capcheck.py' = Join-Path $Live 'capcheck.py'
  'live\early.py' = Join-Path $Live 'early.py'
  'live\exitrule.py' = Join-Path $Live 'exitrule.py'
  'live\readout_factorial.py' = Join-Path $Live 'readout_factorial.py'
}
$tools["heavy mission $(Split-Path $HeavyMission -Leaf)"] = $HeavyMission
$tools["mission $(Split-Path $Ramp -Leaf)"] = $Ramp
foreach ($k in $tools.Keys) { Row $k $(if (Test-Path -LiteralPath $tools[$k]) { 'OK' } else { 'FAIL' }) $tools[$k] }
$rs = $tools['rig runner']
$need = @("'watchdog'", "'mark'", "'orbit'", "'engineini'", 'function Keep-DcsFront')
if (Test-Path -LiteralPath $rs) { foreach ($n in $need) { $has = Select-String -LiteralPath $rs -SimpleMatch $n -Quiet; Row "rig runner has $n" $(if ($has) { 'OK' } else { 'FAIL' }) $rs } }
$gn = Join-Path $FgDiag 'go-fgdiag.next.ps1'
if ((Test-Path -LiteralPath $gn) -and (Sha $gn) -ne (Sha $tools['rig go-fgdiag.ps1'])) { Row 'go-fgdiag == .next' 'WARN' 'swap-next.ps1 has not run since the last .next edit' } else { Row 'go-fgdiag == .next' 'OK' }
$rn = Join-Path $FgDiag 'tools\run-scenario-fgdiag.next.ps1'
if ((Test-Path -LiteralPath $rn) -and (Sha $rn) -ne (Sha $rs)) { Row 'rig runner == .next' 'WARN' 'run-scenario-fgdiag.ps1 and its .next twin differ' } else { Row 'rig runner == .next' 'OK' }
$py = & py -3 -I -c "import sys; sys.path.insert(0, r'$Live'); import readout_vbgate, readout_refly, readout_block2, readout_factorial, capcheck, early, exitrule; print('ok')" 2>&1 | Out-String
Row 'readers import' $(if ($py.Trim() -eq 'ok') { 'OK' } else { 'FAIL' }) $py.Trim()

# ---- fill the placeholders --------------------------------------------------------------------------------------------
$eng = Join-Path $Live 'engine-vbgate'
$payDst = Join-Path $eng 'payload\DcsQvCullPayload.dll'; $engIni = Join-Path $eng 'DcsQvCull.ini'
if ($PreflightOnly) { Row 'payload copy' 'INFO' "-PreflightOnly: not copied ($payloadSrc -> $payDst at the flight)" }
elseif ($payOk) { New-Item -ItemType Directory -Force (Join-Path $eng 'payload') | Out-Null; Copy-Item -LiteralPath $payloadSrc -Destination $payDst -Force; Row 'payload copy' 'OK' $payDst }
$j = { param($s) ($s | ConvertTo-Json).Trim('"') }
$map = [ordered]@{ '@@PAYLOAD@@' = (& $j $payDst); '@@ENGINE_INI@@' = (& $j $engIni); '@@REPO@@' = (& $j $Repo); '@@LIVE@@' = (& $j $Live); '@@HEAVY_MISSION@@' = (& $j $HeavyMission) }
$txt = [IO.File]::ReadAllText((Join-Path $Live $it.file))
foreach ($k in $map.Keys) { $txt = $txt.Replace($k, $map[$k]) }
$fp = Join-Path $Out (Split-Path $it.file -Leaf)
[IO.File]::WriteAllText($fp, $txt, (New-Object Text.UTF8Encoding($false)))
$left = @(Select-String -LiteralPath $fp -Pattern '@@[A-Z_]+@@' -AllMatches | ForEach-Object { $_.Matches.Value } | Sort-Object -Unique)
Row 'placeholders filled' $(if ($left.Count) { 'FAIL' } else { 'OK' }) $(if ($left.Count) { "left: $($left -join ', ')" } else { $fp })

# ---- the scenario as designed ---------------------------------------------------------------------------------------------
$s = Get-Content -LiteralPath $fp -Raw | ConvertFrom-Json
$armNames = @($it.arms | ForEach-Object name)
Row 'arms' $(if ((@($s.flyOrder) -join ',') -eq ($armNames -join ',')) { 'OK' } else { 'FAIL' }) "fly order $($s.flyOrder -join ','); plan $($armNames -join ',')"
foreach ($a in $s.arms) {
  $sch = @($a.schedule)
  $wd = @($sch | Where-Object { $_.do -eq 'watchdog' })
  # amendment 2026-12-14 (Q7): a second watchdog step right after "settle" (the vb pin start-hook check) is allowed
  $okWd = $wd.Count -ge 1 -and $wd.Count -le 2 -and @($wd | Where-Object { [string]$_.item -ne $Item -or -not (Test-Path -LiteralPath ([string]$_.reader)) }).Count -eq 0
  Row "watchdog ($($a.name))" $(if ($okWd) { 'OK' } else { 'FAIL' }) "$($wd.Count) step(s), item '$(@($wd | ForEach-Object item) -join ',')', reader $(@($wd | ForEach-Object reader) -join ',')"
  if ($it.key -and @($sch | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ ' }).Count) {
    # the key value in effect at every "aa" / "block k w" mark (on = the plan's on value, off / aa = off)
    $cur = [string]$it.key.off; $wrong = @(); $nb = 0
    foreach ($x in $sch) {
      if ($x.do -in 'engineini', 'cheekyini' -and $null -ne $x.set.($it.key.key)) { $cur = [string]$x.set.($it.key.key) }
      if ($x.do -eq 'mark') {
        $l = [string]$x.label
        $want = $(if ($l -match '^block \d+ on$') { $nb++; [string]$it.key.on } elseif ($l -match '^block \d+ off$' -or $l -match '^aa [12]$') { if ($l -like 'block*') { $nb++ }; [string]$it.key.off } elseif ($l -match '^post (\d)$') { $Matches[1] } else { $null })
        if ($null -ne $want -and $cur -ne $want) { $wrong += "$l=$cur (want $want)" }
      }
    }
    $bad = @($sch | Where-Object { $_.do -in 'engineini', 'cheekyini' } | Where-Object { @($_.set.PSObject.Properties).Count -ne 1 -or $null -eq $_.set.($it.key.key) })
    Row "key at every mark ($($a.name))" $(if ($wrong.Count -or $bad.Count -or $nb -lt 8) { 'FAIL' } else { 'OK' }) $(if ($wrong.Count) { ($wrong | Select-Object -First 4) -join '; ' } elseif ($bad.Count) { "$($bad.Count) key step(s) set another key" } else { "$nb blocks ($([int]($nb / 2)) pairs), $($it.key.key) on=$($it.key.on) off=$($it.key.off)" })
  }
}
$po = $s.profileOverrides
Row 'developer payload / ini' $(if ([string]$po.engineDevPayloadPath -eq $payDst -and [string]$po.engineDevIniPath -eq $engIni -and [string]$s.engineDevIni -eq $engIni) { 'OK' } else { 'FAIL' }) "$($po.engineDevPayloadPath); $($s.engineDevIni)"
$bad = @(@($s.profileOverrides) + @($s.arms | ForEach-Object { $_.profileOverrides } | Where-Object { $_ }) | Where-Object { $_.freeVram -ne $false -or $_.lowerMonitor -ne $false })
Row 'test flags' $(if ($bad.Count -or $s.keepDcsFront -ne $true) { 'FAIL' } else { 'OK' }) 'freeVram=false, lowerMonitor=false, keepDcsFront=true'
$regime = & {
  $c = @($s.arms | Where-Object name -eq 'vg_cpu')[0]; $d = @($s.arms | Where-Object name -eq 'vg_dlss')[0]; $g = @($s.arms | Where-Object name -eq 'vg_fg')[0]
  $e = $s.engineIniPre.D3D
  $c -and $e.BillboardPinAtCreation -eq '1' -and $e.BillboardVbSpread -eq '256' -and $e.BillboardPack -eq '272' -and $e.TreesByLimit -eq '0' -and
  $c.mission -eq $HeavyMission -and $c.profileOverrides.frameGen -eq 'Off' -and $c.profileOverrides.neuralRendering -eq $false -and
  @($s.arms).Count -eq 1
}
Row 'regime / keys as designed' $(if ($regime) { 'OK' } else { 'FAIL' }) "$(($it.arms | ForEach-Object { "$($_.name): $($_.regime)" }) -join '; ')"

$mins = [Math]::Round([double]$it.minutes)
$pl = Join-Path $Out 'playlist.json'
[IO.File]::WriteAllText($pl, ([ordered]@{ items = @([ordered]@{ scenario = $fp; arms = ($armNames -join ','); label = $s.name; minutes = [double]$it.minutes }); pauseSec = 60; readyMinSec = 15; keepGoing = $true; expectedMinutes = $mins } | ConvertTo-Json -Depth 6), (New-Object Text.UTF8Encoding($false)))
Row 'estimate' 'INFO' "$($it.starts) DCS start(s), about $mins min (flights $(($it.arms | ForEach-Object flightSeconds) -join ' + ') s + $($it.starts) x 270 s start + 4 min round; longest start ~$($it.maxStartMinutes) min)"
Row 'headset' 'INFO' 'awake recipe: headset on its stand facing the light, screen saver Off, Pimax Play running'

$md = @("# Pre-flight $Item $stamp", '', "trial: $Trial", "payload: $payloadSrc -> $payDst$(if ($PreflightOnly) { ' (not copied: -PreflightOnly)' })", "repo: $Repo", '', '| check | state | detail |', '|---|---|---|') + $report + @('', "FAIL $fails, WARN $warns")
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
if (-not $round) { Write-Host "the rig made no round folder for $pl (exit $rc)"; exit $(if ($rc) { $rc } elseif ($DryRun) { 0 } else { 3 }) }
Write-Host "round: $($round.FullName) (rig exit $rc)"
Copy-Item -LiteralPath (Join-Path $Out 'preflight.md') -Destination $round.FullName -Force
if ($DryRun) { Write-Host 'dry run: no read-out (nothing flown)'; exit $rc }
try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch { }
$ra = @('-3', '-I', (Join-Path $Live 'readout_vbgate.py'), '--run', $round.FullName, '--repo', $Repo, '--heavy-mission', (Split-Path $HeavyMission -Leaf))
& py @ra
$rr = $LASTEXITCODE
$vj = Join-Path $round.FullName "readout-$Item.json"
$verdict = $(if (Test-Path -LiteralPath $vj) { [string](Get-Content -LiteralPath $vj -Raw | ConvertFrom-Json).verdict } else { 'NO READ-OUT' })
New-Item -ItemType Directory -Force (Join-Path $Live $Item) | Out-Null
[IO.File]::WriteAllText((Join-Path $Live "$Item\last-$Item.json"), ([ordered]@{ item = $Item; round = $round.FullName; verdict = $verdict; at = (Get-Date).ToString('s') } | ConvertTo-Json), (New-Object Text.UTF8Encoding($false)))
Write-Host "VERDICT $Item`: $verdict"
exit $(if ($rc) { $rc } else { $rr })
