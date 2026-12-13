#Requires -Version 7
# fly-r10-fdref.ps1 (2026-12-10): the Far depth mask-off REFERENCE start (RUNNER_PLAN sec 11, "refly --fdref arm") on
# trial-r10. One DCS start (~9 min with the start): refly\fardepth.json (gen-refly.ps1, unchanged) flown again with
# [Perception] FarDepthOverlayMask=0 (the shipped HDR-pair way): same scenario name "fardepth" (rb3.fd_ref_problem wants a start
# of the same plan), same mission (census_germany_low), the same schedule (F2/F1 orbit marks, 3 shots + 3 OpenXR captures at
# the same offsets: the camera-mark lists must match within 2 s), arm "fdref" (folder rig\fardepth_fdref_<MMdd-HHmm>_off).
# Its watchdog is readout_fdref.py --early (the fardepth one aborts without the mask line). After the flight:
# readout_fdref.py --run <this round> --mask-run <the mask start round> = readout_refly.py --item fardepth --fdref <this arm>
# on the mask round, written into THIS round (readout-refly-fardepth-fdpair.md, readout-fdref.json); the mask round is read only.
# Standalone (as run-refly.ps1; run-refly.ps1 and planREFLY.json are not changed): the payload goes to live\engine-fdref\payload\
# (NOT in -PreflightOnly), the developer ini is live\engine-fdref\DcsQvCull.ini.
#   pwsh -NoProfile -File fly-r10-fdref.ps1 [-Trial <package>] [-Repo <checkout>] [-MaskRun <round>] [-PreflightOnly] [-DryRun] [-Force]
# The default -MaskRun is runs\20261209-1708 (the last mask start: r9 trial on DCS 2.9.32.30490); the read-out says when the
# two starts ran different DCS versions. Exit 0 ok, 2 pre-flight FAIL, 3 the rig made no round, other = the rig's code.
param([string]$Trial = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r10',
  [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r10-integ',
  [string]$MaskRun = 'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs\20261209-1708',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$ErrorActionPreference = 'Stop'
$Item = 'fdref'
$Live = $PSScriptRoot
$Main = 'E:\Storage\Code Projects\DCSControl'
$FgDiag = Join-Path $Main 'artifacts\motion-study\fg-diag'
$Lane = Join-Path $Main 'artifacts\.lane'
$Low = Join-Path $Main 'artifacts\gpu-review\live\missions\census_germany_low.miz'
$Utf8 = New-Object Text.UTF8Encoding($false)
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$Out = $null
for ($k = 1; $k -le 50 -and -not $Out; $k++) {
  $cand = Join-Path $Live "filled-$Item-$stamp$(if ($k -gt 1) { "-$k" })$(if ($PreflightOnly) { '-pre' } elseif ($DryRun) { '-dry' })"
  try { New-Item -ItemType Directory -Path $cand -ErrorAction Stop | Out-Null; $Out = $cand } catch { if (-not (Test-Path -LiteralPath $cand)) { throw } }
}
if (-not $Out) { throw "no free folder filled-$Item-$stamp[-2..-50]" }
function Find-Round([datetime]$Since, [string]$PlaylistPath, [string]$Filled) {   # as run-refly.ps1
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

# ---- the scenario: refly\fardepth.json, mask off, arm fdref, the fdref watchdog -------------------------------------------
$src = Join-Path $Live 'refly\fardepth.json'
$s = Get-Content -LiteralPath $src -Raw | ConvertFrom-Json
$s.engineIniPre.Perception.FarDepthOverlayMask = '0'
$a = $s.arms[0]; $a.name = 'fdref'
$a | Add-Member -NotePropertyName reference -NotePropertyValue $true -Force
foreach ($x in @($a.schedule | Where-Object do -eq 'watchdog')) { $x.item = $Item; $x.reader = '@@LIVE@@\readout_fdref.py' }
$s.flyOrder = @('fdref')
$s.measures = 'fdref (fly-r10-fdref.ps1): the refly fardepth start with [Perception] FarDepthOverlayMask=0 (the HDR pair), the same schedule, as the fdpair reference of the mask start (readout_refly --fdref, veto only).'
$s.sideEffects = @($s.sideEffects) + @('mask OFF: the mask-off reference of the fardepth start')
$estS = [int]$a.estSeconds
$minutes = [Math]::Round(($estS + 270) / 60.0, 1)
Write-Host "== pre-flight $Item (1 start, ~$minutes min; trial $Trial; mask start $MaskRun)"

# ---- machine state ------------------------------------------------------------------------------------------------
foreach ($p in 'DCS', 'DcsControl') { if (Get-Process $p -ErrorAction SilentlyContinue) { Row "$p closed" $soft "$p is running" } else { Row "$p closed" 'OK' } }
$busy = Join-Path $Lane 'pilot-busy.flag'; $lock = Join-Path $Lane 'quiet.lock'
if (Test-Path -LiteralPath $busy) { Row 'pilot-busy.flag absent' $soft 'the pilot uses the PC: no flight' } else { Row 'pilot-busy.flag absent' 'OK' }
if (Test-Path -LiteralPath $lock) { Row 'quiet.lock absent' $soft "held: $((Get-Content -LiteralPath $lock -TotalCount 1))" } else { Row 'quiet.lock absent' 'OK' }
$prompts = @(Get-Process PickerHost, consent, CredentialUIBroker -ErrorAction SilentlyContinue | ForEach-Object { "$($_.ProcessName) pid $($_.Id)" })
Row 'no picker / consent window' $(if ($prompts.Count) { 'WARN' } else { 'OK' }) $(if ($prompts.Count) { "open: $($prompts -join '; ') - close it before the flight" } else { 'none open' })
$free = [Math]::Round((Get-PSDrive E).Free / 1GB)
Row 'free disk on E:' $(if ($free -ge 30) { 'OK' } else { 'FAIL' }) "$free GB (30 GB wanted: captures)"

# ---- the trial, the mask round, the tools ------------------------------------------------------------------------------
$Trial = (Resolve-Path -LiteralPath $Trial).Path
$cli = Join-Path $Trial 'files\DcsVr.Cli.exe'; $comp = Join-Path $Trial 'files\components'
if (Test-Path -LiteralPath $cli) { Row 'trial CLI' 'OK' "$cli ($((Get-Item -LiteralPath $cli).VersionInfo.FileVersion))" } else { Row 'trial CLI' 'FAIL' "missing: $cli" }
$man = Join-Path $Trial 'release-manifest.json'
if (Test-Path -LiteralPath $man) { $m = Get-Content -LiteralPath $man -Raw | ConvertFrom-Json; Row 'release manifest' 'INFO' "version $($m.version), commit $($m.commit)" } else { Row 'release manifest' 'WARN' "missing: $man" }
$payloadSrc = Join-Path $comp 'dcsqvcull\DcsQvCullPayload.dll'
$payOk = Test-Path -LiteralPath $payloadSrc -PathType Leaf
Row 'trial payload' $(if ($payOk) { 'OK' } else { 'FAIL' }) $(if ($payOk) { "$payloadSrc (sha $((Sha $payloadSrc).Substring(0, 12)))" } else { "missing: $payloadSrc" })
$hs = $payOk -and (Has-String ([IO.File]::ReadAllBytes($payloadSrc)) 'FarDepthOverlayMask')
Row "string 'FarDepthOverlayMask'" $(if ($hs) { 'OK' } else { 'FAIL' }) 'the key is read (0 = the HDR pair)'
$mArm = @(Get-ChildItem -LiteralPath (Join-Path $MaskRun 'rig') -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^fardepth_fardepth_\d{4}-\d{4}_(on|off)$' } | Sort-Object Name -Descending)[0]
$mOk = $mArm -and (Select-String -LiteralPath (Join-Path $mArm.FullName 'DcsQvCull.log') -SimpleMatch -Quiet 'far depth: overlay mask on (FarDepthOverlayMask=1)')
Row 'mask start (read only)' $(if ($mOk) { 'OK' } else { 'FAIL' }) $(if ($mArm) { "$($mArm.FullName)$(if (-not $mOk) { ': no mask line' })" } else { "no fardepth_fardepth_* in $MaskRun\rig" })
if ($mArm) {
  $mDcs = (Select-String -LiteralPath (Join-Path $mArm.FullName 'dcs.log') -Pattern 'APP \(Main\): DCS/(\S+)' | Select-Object -First 1 | ForEach-Object { $_.Matches[0].Groups[1].Value })
  Row 'mask start DCS' 'INFO' "DCS/$mDcs (the reference flies the DCS installed now; the read-out names both)"
}
$tools = [ordered]@{
  'rig go-fgdiag.ps1' = Join-Path $FgDiag 'go-fgdiag.ps1'
  'rig runner' = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
  'live\readout_fdref.py' = Join-Path $Live 'readout_fdref.py'
  'live\readout_refly.py' = Join-Path $Live 'readout_refly.py'
  'live\readout_block3.py' = Join-Path $Live 'readout_block3.py'
  'live\early.py' = Join-Path $Live 'early.py'
  'live\exitrule.py' = Join-Path $Live 'exitrule.py'
  "mission $(Split-Path $Low -Leaf)" = $Low
}
foreach ($k in $tools.Keys) { Row $k $(if (Test-Path -LiteralPath $tools[$k]) { 'OK' } else { 'FAIL' }) $tools[$k] }
$rs = $tools['rig runner']
if (Test-Path -LiteralPath $rs) { foreach ($n in @("'watchdog'", "'mark'", "'orbit'", "'shot'", "'capture'", 'function Keep-DcsFront')) { $has = Select-String -LiteralPath $rs -SimpleMatch $n -Quiet; Row "rig runner has $n" $(if ($has) { 'OK' } else { 'FAIL' }) $rs } }
$gn = Join-Path $FgDiag 'go-fgdiag.next.ps1'
if ((Test-Path -LiteralPath $gn) -and (Sha $gn) -ne (Sha $tools['rig go-fgdiag.ps1'])) { Row 'go-fgdiag == .next' 'WARN' 'swap-next.ps1 has not run since the last .next edit' } else { Row 'go-fgdiag == .next' 'OK' }
$py = & py -3 -I -c "import sys; sys.path.insert(0, r'$Live'); import readout_fdref, readout_refly, readout_block3, early, exitrule; print('ok')" 2>&1 | Out-String
Row 'readers import' $(if ($py.Trim() -eq 'ok') { 'OK' } else { 'FAIL' }) $py.Trim()

# ---- fill ---------------------------------------------------------------------------------------------------------
$eng = Join-Path $Live 'engine-fdref'
$payDst = Join-Path $eng 'payload\DcsQvCullPayload.dll'; $engIni = Join-Path $eng 'DcsQvCull.ini'
if ($PreflightOnly) { Row 'payload copy' 'INFO' "-PreflightOnly: not copied ($payloadSrc -> $payDst at the flight)" }
elseif ($payOk) { New-Item -ItemType Directory -Force (Join-Path $eng 'payload') | Out-Null; Copy-Item -LiteralPath $payloadSrc -Destination $payDst -Force; Row 'payload copy' 'OK' $payDst }
$j = { param($v) ($v | ConvertTo-Json).Trim('"') }
$map = [ordered]@{ '@@PAYLOAD@@' = (& $j $payDst); '@@ENGINE_INI@@' = (& $j $engIni); '@@REPO@@' = (& $j $Repo); '@@LIVE@@' = (& $j $Live) }
$txt = $s | ConvertTo-Json -Depth 20
foreach ($k in $map.Keys) { $txt = $txt.Replace($k, $map[$k]) }
$fp = Join-Path $Out 'fardepth.json'
[IO.File]::WriteAllText($fp, $txt, $Utf8)
$left = @(Select-String -LiteralPath $fp -Pattern '@@[A-Z_]+@@' -AllMatches | ForEach-Object { $_.Matches.Value } | Sort-Object -Unique)
Row 'placeholders filled' $(if ($left.Count) { 'FAIL' } else { 'OK' }) $(if ($left.Count) { "left: $($left -join ', ')" } else { $fp })
$f = Get-Content -LiteralPath $fp -Raw | ConvertFrom-Json
$o = Get-Content -LiteralPath $src -Raw | ConvertFrom-Json
$fa = $f.arms[0]; $oa = $o.arms[0]
$same = $f.name -eq 'fardepth' -and $fa.mission -eq $Low -and @($fa.schedule).Count -eq @($oa.schedule).Count -and
  -not @(for ($i = 0; $i -lt @($oa.schedule).Count; $i++) { $x = $fa.schedule[$i]; $y = $oa.schedule[$i]; if ($x.do -ne $y.do -or [string]$x.seconds -ne [string]$y.seconds -or ($x.do -eq 'orbit' -and $x.label -ne $y.label)) { $i } }).Count
Row 'schedule = the mask start''s' $(if ($same) { 'OK' } else { 'FAIL' }) "scenario '$($f.name)', $(@($fa.schedule).Count) steps (orbit labels, waits, shots, captures as refly\fardepth.json)"
$wd = @($fa.schedule | Where-Object do -eq 'watchdog')
Row 'watchdog' $(if ($wd.Count -eq 1 -and $wd[0].item -eq $Item -and (Test-Path -LiteralPath $wd[0].reader)) { 'OK' } else { 'FAIL' }) "$($wd.Count) step(s), $(@($wd | ForEach-Object reader) -join ',')"
Row 'mask off' $(if ($f.engineIniPre.Perception.FarDepthOverlayMask -eq '0' -and $fa.reference -eq $true) { 'OK' } else { 'FAIL' }) '[Perception] FarDepthOverlayMask=0 (stated: rb3.flown_mask needs the key), arm reference: true'
$fpo = $f.profileOverrides
Row 'developer payload / ini' $(if ([string]$fpo.engineDevPayloadPath -eq $payDst -and [string]$fpo.engineDevIniPath -eq $engIni -and [string]$f.engineDevIni -eq $engIni) { 'OK' } else { 'FAIL' }) "$($fpo.engineDevPayloadPath); $($f.engineDevIni)"
Row 'test flags' $(if ($fpo.freeVram -eq $false -and $fpo.lowerMonitor -eq $false -and $f.keepDcsFront -eq $true) { 'OK' } else { 'FAIL' }) "freeVram=false, lowerMonitor=false, keepDcsFront=true; FG $($fpo.frameGen) ($($f.fgMode)) as the mask start"
$pl = Join-Path $Out 'playlist.json'
[IO.File]::WriteAllText($pl, ([ordered]@{ items = @([ordered]@{ scenario = $fp; arms = 'fdref'; label = 'fardepth'; minutes = $minutes }); pauseSec = 60; readyMinSec = 15; keepGoing = $true; expectedMinutes = [Math]::Ceiling($minutes) } | ConvertTo-Json -Depth 6), $Utf8)
Row 'estimate' 'INFO' "1 DCS start, about $minutes min (flight ~$estS s + 270 s start)"
Row 'headset' 'INFO' 'awake recipe: headset on its stand facing the light, screen saver Off, Pimax Play running'
$md = @("# Pre-flight $Item $stamp", '', "trial: $Trial", "payload: $payloadSrc -> $payDst$(if ($PreflightOnly) { ' (not copied: -PreflightOnly)' })", "mask start: $MaskRun", '', '| check | state | detail |', '|---|---|---|') + $report + @('', "FAIL $fails, WARN $warns")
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
& py -3 -I (Join-Path $Live 'readout_fdref.py') --run $round.FullName --mask-run $MaskRun --repo $Repo
$rr = $LASTEXITCODE
$vj = Join-Path $round.FullName 'readout-fdref.json'
$verdict = $(if (Test-Path -LiteralPath $vj) { [string](Get-Content -LiteralPath $vj -Raw | ConvertFrom-Json).verdict } else { 'NO READ-OUT' })
New-Item -ItemType Directory -Force (Join-Path $Live 'refly') | Out-Null
[IO.File]::WriteAllText((Join-Path $Live "refly\last-$Item.json"), ([ordered]@{ item = $Item; round = $round.FullName; maskRun = $MaskRun; verdict = $verdict; at = (Get-Date).ToString('s') } | ConvertTo-Json), $Utf8)
Write-Host "VERDICT fardepth with the fdref pair: $verdict"
exit $(if ($rc) { $rc } else { $rr })
