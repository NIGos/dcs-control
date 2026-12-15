#Requires -Version 7
# fly-r12-lib.ps1 (2026-12-11): shared parts of the NEW r12 item runners (fly-r12-rcsmoke / -vbpin / -stock / -ofxr / -hud /
# -night / -soak / -submit). Dot-sourced. The same pre-flight / fill / fly / read-out steps as fly-r10-verify.ps1 (copied, not
# changed there): the scenario is written by the item script from template.json, the payload is trial-r12's own, copied to
# live\engine-<item>\payload\ (not in -PreflightOnly), the developer ini is live\engine-<item>\DcsQvCull.ini, the rig's round is
# fg-diag\runs\<stamp>. The rig (go-fgdiag.ps1) takes and releases the quiet lock itself and waits for builds / tests.
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$Main = 'E:\Storage\Code Projects\DCSControl'
$FgDiag = Join-Path $Main 'artifacts\motion-study\fg-diag'
$Lane = Join-Path $Main 'artifacts\.lane'
$Missions = Join-Path $Main 'artifacts\gpu-review\live\missions'
$Ramp = Join-Path $Missions 'census_f4_germany_f2.miz'
$Heavy = Join-Path $Missions 'heavy_germany_f4.miz'
$R12Trial = Join-Path $Main 'artifacts\fable-audit-2026-12-07\trial-r12'
$R12Repo = Join-Path $Main '.claude\worktrees\r12-integ'
$R12Commit = 'bc02bccf'
$Utf8 = New-Object Text.UTF8Encoding($false)
$script:report = [Collections.Generic.List[string]]::new()
$script:fails = 0; $script:warns = 0
. (Join-Path $PSScriptRoot 'candidate.ps1')   # Write-Last: the receipt carries the package's commit and the flown payload's hash

function New-OutDir([string]$Item, [switch]$Pre, [switch]$Dry) {
  $stamp = Get-Date -Format 'yyyyMMdd-HHmm'
  for ($k = 1; $k -le 50; $k++) {
    $cand = Join-Path $Live "filled-$Item-$stamp$(if ($k -gt 1) { "-$k" })$(if ($Pre) { '-pre' } elseif ($Dry) { '-dry' })"
    try { New-Item -ItemType Directory -Path $cand -ErrorAction Stop | Out-Null; return $cand } catch { if (-not (Test-Path -LiteralPath $cand)) { throw } }
  }
  throw "no free folder filled-$Item-$stamp[-2..-50]"
}
function Row([string]$What, [string]$State, [string]$Detail = '') {
  if ($State -eq 'FAIL') { $script:fails++ } elseif ($State -eq 'WARN') { $script:warns++ }
  $script:report.Add("| $What | $State | $($Detail -replace '\|', '/') |")
  $c = @{ OK = 'Green'; WARN = 'Yellow'; FAIL = 'Red'; INFO = 'Gray' }[$State]
  Write-Host ("{0,-5} {1}{2}" -f $State, $What, $(if ($Detail) { ": $Detail" })) -ForegroundColor $c
}
function Sha([string]$p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant() }
function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in $More.Keys) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function Mark([string]$L, [int]$Sec) { (Step 'mark' @{ label = $L }), (Step 'wait' @{ seconds = $Sec }) }
function Lead { @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
    (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 })) }
function KeyStep([string]$Sec, [hashtable]$Set) { $o = [ordered]@{}; foreach ($k in $Set.Keys) { $o[$k] = [string]$Set[$k] }; Step 'engineini' @{ section = $Sec; set = $o } }
# A 10 s GPU queue trace as a rider on any frame-generation flight, at a moment when the step is fixed (2X for the open
# question; 2026-12-14, not flown). It hooks nothing in DCS; its own load is not priced, so never inside an A/B window. The
# 24 s cover the start and the stop of the sessions. After landing: etwcap.ps1 -ExportOnly <arm folder>\etw-<name>, then
# tools\etw\fgqueue.py <that folder> (--images 3 for a 3X window; its rules are in its header).
function GpuQueueRider([string]$Name = 'gpuqueue2x') {
  (Step 'mark' @{ label = $Name }),
  (Step 'sidescript' @{ script = '@@REPO@@\tools\etw\etwcap.ps1'; name = "etw-$Name"; seconds = 10; args = [ordered]@{ Profile = 'gpuqueue'; Export = 'later' } }),
  (Step 'wait' @{ seconds = 24 })
}
function Stamp-At($st) {   # the rig's sequential schedule: "at" only orders the steps
  # legs (the rig, final audit H 1.4c): every step after a 'restart' belongs to the next leg ("leg": N), "at" restarts per leg
  $i = 0; $w = 0; $leg = 1
  foreach ($s in $st) {
    $i++; $s | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force
    if ($leg -gt 1) { $s | Add-Member -NotePropertyName leg -NotePropertyValue $leg -Force } else { $s.PSObject.Properties.Remove('leg') }
    if ($s.do -eq 'wait') { $w += [int]$s.seconds }
    if ($s.do -eq 'restart') { $leg++; $i = 0 }
  }
  $w
}
function New-Arm([string]$Name, [string]$Mission, $St, [hashtable]$Prof, [int]$Extra = 0) {
  $w = Stamp-At $St
  $a = [pscustomobject][ordered]@{ name = $Name; options = @($false); mission = $Mission; seconds = [int](15 + $w + $Extra + 5); schedule = @($St) }
  if ($Prof) { $po = [ordered]@{ freeVram = $false; lowerMonitor = $false }; foreach ($k in $Prof.Keys) { $po[$k] = $Prof[$k] }; $a | Add-Member -NotePropertyName profileOverrides -NotePropertyValue ([pscustomobject]$po) -Force }
  $a | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int](5 + 15 + $w + $Extra + 20)) -Force
  $a
}
# The scenario from template.json: the pilot's FG / DLSS unless the arms override them; test flags always.
function New-Scenario([string]$Item, [string]$Measures, [string]$CannotJudge, $Arms, $Pre, [string[]]$Side, [string]$FgMode = 'pilot') {
  $s = Get-Content -LiteralPath (Join-Path $Live 'template.json') -Raw | ConvertFrom-Json
  $s.name = $Item; $s.mission = $Arms[0].mission; $s.measures = $Measures; $s.cannotJudge = $CannotJudge
  $po = $s.profileOverrides
  foreach ($n in 'frameGen', 'neuralRendering') { $po.PSObject.Properties.Remove($n) }
  foreach ($kv in ([ordered]@{ freeVram = $false; lowerMonitor = $false }).GetEnumerator()) { $po | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }
  $s.engineIniPre = [pscustomobject]$Pre
  $s.sideEffects = @($Side)
  $s | Add-Member -NotePropertyName fgMode -NotePropertyValue $FgMode -Force
  $s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
  $s | Add-Member -NotePropertyName arms -NotePropertyValue @($Arms) -Force
  $s | Add-Member -NotePropertyName flyOrder -NotePropertyValue @($Arms | ForEach-Object name) -Force
  $s.seconds = ($Arms | Measure-Object seconds -Maximum).Maximum
  $s | Add-Member -NotePropertyName keepDcsFront -NotePropertyValue $true -Force
  $s
}
function Test-Machine([string]$Soft) {
  foreach ($p in 'DCS', 'DcsControl') { if (Get-Process $p -ErrorAction SilentlyContinue) { Row "$p closed" $Soft "$p is running" } else { Row "$p closed" 'OK' } }
  $busy = Join-Path $Lane 'pilot-busy.flag'; $lock = Join-Path $Lane 'quiet.lock'
  if (Test-Path -LiteralPath $busy) { Row 'pilot-busy.flag absent' $Soft 'the pilot uses the PC: no flight' } else { Row 'pilot-busy.flag absent' 'OK' }
  if (Test-Path -LiteralPath $lock) { Row 'quiet.lock absent' $Soft "held: $((Get-Content -LiteralPath $lock -TotalCount 1))" } else { Row 'quiet.lock absent' 'OK' }
  $free = [Math]::Round((Get-PSDrive E).Free / 1GB)
  Row 'free disk on E:' $(if ($free -ge 20) { 'OK' } else { 'FAIL' }) "$free GB (20 GB wanted)"
}
function Test-Trial([string]$Trial, [string[]]$Strings) {
  $cli = Join-Path $Trial 'files\DcsVr.Cli.exe'
  Row 'trial CLI' $(if (Test-Path -LiteralPath $cli) { 'OK' } else { 'FAIL' }) $cli
  $man = Join-Path $Trial 'release-manifest.json'; $mc = ''
  if (Test-Path -LiteralPath $man) { $mc = [string](Get-Content -LiteralPath $man -Raw | ConvertFrom-Json).commit }
  Row 'release manifest' $(if ($mc.StartsWith($R12Commit)) { 'OK' } else { 'FAIL' }) "commit '$mc' (want r12/integ $R12Commit)"
  $pay = Join-Path $Trial 'files\components\dcsqvcull\DcsQvCullPayload.dll'
  Row 'trial payload' $(if (Test-Path -LiteralPath $pay) { 'OK' } else { 'FAIL' }) $(if (Test-Path -LiteralPath $pay) { "$pay (sha $((Sha $pay).Substring(0, 12)))" } else { "missing: $pay" })
  if ((Test-Path -LiteralPath $pay) -and $Strings) {
    $hay = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($pay))
    foreach ($s in $Strings) { Row "payload string '$s'" $(if ($hay.Contains($s, [StringComparison]::Ordinal)) { 'OK' } else { 'WARN' }) 'format strings may be split; the reader decides' }
  }
  @{ Cli = $cli; Payload = $pay }
}
function Test-Tools([hashtable]$Extra, [string[]]$Readers, [string[]]$Steps) {
  $tools = [ordered]@{ 'rig go-fgdiag.ps1' = Join-Path $FgDiag 'go-fgdiag.ps1'; 'rig runner' = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
    'live\early.py' = Join-Path $Live 'early.py'; 'live\exitrule.py' = Join-Path $Live 'exitrule.py' }
  foreach ($r in $Readers) { $tools["live\$r"] = Join-Path $Live $r }
  if ($Extra) { foreach ($k in $Extra.Keys) { $tools[$k] = $Extra[$k] } }
  foreach ($k in $tools.Keys) { Row $k $(if (Test-Path -LiteralPath $tools[$k]) { 'OK' } else { 'FAIL' }) $tools[$k] }
  $rs = $tools['rig runner']
  foreach ($n in @("'watchdog'", "'mark'", "'orbit'", 'function Keep-DcsFront') + @($Steps | ForEach-Object { "'$_'" })) {
    Row "rig runner has $n" $(if (Select-String -LiteralPath $rs -SimpleMatch $n -Quiet) { 'OK' } else { 'FAIL' }) ''
  }
  if (-not (Test-Path -LiteralPath (Join-Path $Lane 'quiet.lock')) -and -not (Get-Process DCS -ErrorAction SilentlyContinue)) {
    $mods = ($Readers | ForEach-Object { [IO.Path]::GetFileNameWithoutExtension($_) }) -join ', '
    $py = & py -3 -I -c "import sys; sys.path.insert(0, r'$Live'); import early, exitrule, $mods; print('ok')" 2>&1 | Out-String
    Row 'reader imports' $(if ($py.Trim() -eq 'ok') { 'OK' } else { 'FAIL' }) $py.Trim()
  } else { Row 'reader imports' 'INFO' 'skipped: lane busy (no python now)' }
}
# Fill the placeholders, check the flags, write the playlist and preflight.md. Returns the playlist path.
# 2026-12-13 (r12f prep): -NoDevIni = the app's own deployment as it is (no developer payload / ini, no engine pre-keys;
# fly-r12-defprofile.ps1): no payload copy, and the check is the opposite one (engineDevMode false, no engineDevIni).
function Write-Filled([string]$Item, $S, [string]$Out, [string]$PaySrc, [switch]$PreflightOnly, [switch]$NoDevIni) {
  $eng = Join-Path $Live "engine-$Item"
  $payDst = Join-Path $eng 'payload\DcsQvCullPayload.dll'; $engIni = Join-Path $eng 'DcsQvCull.ini'
  if ($NoDevIni) { Row 'payload copy' 'INFO' "none: the app deploys the package's own payload ($PaySrc)" }
  elseif ($PreflightOnly) { Row 'payload copy' 'INFO' "-PreflightOnly: not copied ($PaySrc -> $payDst)" }
  else { New-Item -ItemType Directory -Force (Join-Path $eng 'payload') | Out-Null; Copy-Item -LiteralPath $PaySrc -Destination $payDst -Force; Row 'payload copy' 'OK' $payDst }
  $j = { param($v) ($v | ConvertTo-Json).Trim('"') }
  $map = [ordered]@{ '@@PAYLOAD@@' = (& $j $payDst); '@@ENGINE_INI@@' = (& $j $engIni); '@@REPO@@' = (& $j $R12Repo); '@@LIVE@@' = (& $j $Live) }
  $txt = $S | ConvertTo-Json -Depth 20
  foreach ($k in $map.Keys) { $txt = $txt.Replace($k, $map[$k]) }
  $fp = Join-Path $Out "$Item.json"
  [IO.File]::WriteAllText($fp, $txt, $Utf8)
  $left = @(Select-String -LiteralPath $fp -Pattern '@@[A-Z_]+@@' -AllMatches | ForEach-Object { $_.Matches.Value } | Sort-Object -Unique)
  Row 'placeholders filled' $(if ($left.Count) { 'FAIL' } else { 'OK' }) $(if ($left.Count) { "left: $($left -join ', ')" } else { $fp })
  $f = Get-Content -LiteralPath $fp -Raw | ConvertFrom-Json
  $bad = @(@($f.profileOverrides) + @($f.arms | ForEach-Object { $_.profileOverrides } | Where-Object { $_ }) | Where-Object { $_.freeVram -ne $false -or $_.lowerMonitor -ne $false })
  Row 'test flags' $(if ($bad.Count -or $f.keepDcsFront -ne $true) { 'FAIL' } else { 'OK' }) 'freeVram=false, lowerMonitor=false, keepDcsFront=true (every arm)'
  if ($NoDevIni) {
    $devOff = $f.profileOverrides.engineDevMode -eq $false -and -not [string]$f.profileOverrides.engineDevPayloadPath -and -not [string]$f.profileOverrides.engineDevIniPath -and -not [string]$f.engineDevIni -and -not @($f.arms | Where-Object { $_.engineIniPre -or ($_.profileOverrides -and $_.profileOverrides.engineDevMode) }).Count
    Row 'no developer payload / ini' $(if ($devOff) { 'OK' } else { 'FAIL' }) "engineDevMode=$($f.profileOverrides.engineDevMode), engineDevIni '$($f.engineDevIni)' (the app's own DcsQvCull.ini and payload fly)"
  } else {
    Row 'developer payload / ini' $(if ([string]$f.profileOverrides.engineDevPayloadPath -eq $payDst -and [string]$f.engineDevIni -eq $engIni) { 'OK' } else { 'FAIL' }) "$($f.profileOverrides.engineDevPayloadPath); $($f.engineDevIni)"
  }
  foreach ($a in $f.arms) {
    $wd = @($a.schedule | Where-Object { $_.do -eq 'watchdog' })
    Row "watchdog ($($a.name))" $(if ($wd.Count -eq 1 -and (Test-Path -LiteralPath ([string]$wd[0].reader))) { 'OK' } else { 'FAIL' }) "$($wd.Count) step(s)"
  }
  $minutes = [Math]::Round((($f.arms | Measure-Object estSeconds -Sum).Sum + 270 * @($f.arms).Count) / 60.0, 1)
  # 'key' steps run only with the rig's -AllowInput (stock vs all 20261211-0450 INVALID: the kill-switch press was skipped)
  $keys = [bool](@($f.arms | ForEach-Object { $_.schedule } | Where-Object { $_.do -eq 'key' }).Count)
  Row 'input steps' 'INFO' $(if ($keys) { "key steps present: allowInput on" } else { 'none' })
  $pl = Join-Path $Out 'playlist.json'
  [IO.File]::WriteAllText($pl, ([ordered]@{ items = @([ordered]@{ scenario = $fp; arms = (@($f.arms | ForEach-Object name) -join ','); label = $Item; minutes = $minutes; allowInput = $keys }); pauseSec = 60; readyMinSec = 15; keepGoing = $true; expectedMinutes = [Math]::Ceiling($minutes) } | ConvertTo-Json -Depth 6), $Utf8)
  Row 'estimate' 'INFO' "$(@($f.arms).Count) DCS start(s), about $minutes min"
  $pl
}
function Write-Preflight([string]$Item, [string]$Out, [string]$Trial) {
  $md = @("# Pre-flight $Item $(Get-Date -Format 'yyyyMMdd-HHmm')", '', "trial: $Trial", "repo: $R12Repo", '', '| check | state | detail |', '|---|---|---|') + $script:report + @('', "FAIL $($script:fails), WARN $($script:warns)")
  [IO.File]::WriteAllLines((Join-Path $Out 'preflight.md'), $md)
  Write-Host "pre-flight: FAIL $($script:fails), WARN $($script:warns) -> $(Join-Path $Out 'preflight.md')"
}
function Find-Round([datetime]$Since, [string]$PlaylistPath, [string]$Filled) {
  $hits = foreach ($d in @(Get-ChildItem -LiteralPath (Join-Path $FgDiag 'runs') -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{8}-\d{4}' })) {
    $log = Join-Path $d.FullName 'steps-agent.log'
    if (-not (Test-Path -LiteralPath $log)) { continue }
    $lw = (Get-Item -LiteralPath $log).LastWriteTime
    if ($lw -lt $Since) { continue }
    if (Select-String -LiteralPath $log -SimpleMatch -Quiet -Pattern @("(playlist $PlaylistPath)", "$Filled\")) { [pscustomobject]@{ Dir = $d; At = $lw } }
  }
  @($hits | Sort-Object At -Descending | Select-Object -First 1 | ForEach-Object Dir)[0]
}
# Fly the playlist with the rig, then the reader. Returns the exit code.
function Invoke-Flight([string]$Item, [string]$Cli, [string]$Pl, [string]$Out, [string[]]$ReaderArgs, [string]$VerdictJson, [switch]$DryRun) {
  try { (Get-Process -Id $PID).PriorityClass = 'Normal' } catch { }
  $rigStart = (Get-Date).AddSeconds(-2)
  $ga = @('-NoProfile', '-File', (Join-Path $FgDiag 'go-fgdiag.ps1'), '-Cli', $Cli, '-Playlist', $Pl)
  if ($DryRun) { $ga += '-DryRun' }
  Write-Host "pwsh $($ga -join ' ')"
  & pwsh @ga | Out-Host
  $rc = $LASTEXITCODE
  $round = Find-Round $rigStart $Pl $Out
  if (-not $round) { Write-Host "the rig made no round folder for $Pl (exit $rc)"; return $(if ($rc) { $rc } elseif ($DryRun) { 0 } else { 3 }) }
  Write-Host "round: $($round.FullName) (rig exit $rc)"
  Copy-Item -LiteralPath (Join-Path $Out 'preflight.md') -Destination $round.FullName -Force
  if ($DryRun) { return $rc }
  try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch { }
  $ra = @('-3', '-I') + @($ReaderArgs | ForEach-Object { $_.Replace('@@ROUND@@', $round.FullName) })
  & py @ra | Out-Host
  $rr = $LASTEXITCODE
  $vj = Join-Path $round.FullName $VerdictJson
  $verdict = $(if (Test-Path -LiteralPath $vj) { [string](Get-Content -LiteralPath $vj -Raw | ConvertFrom-Json).verdict } else { 'NO READ-OUT' })
  $scn = $(try { Get-Content -LiteralPath ([string](Get-Content -LiteralPath $Pl -Raw | ConvertFrom-Json).items[0].scenario) -Raw | ConvertFrom-Json } catch { })
  Write-Last (Join-Path $Live "$Item\last-$Item.json") $Item $round.FullName $verdict (Split-Path (Split-Path $Cli)) ([string]$scn.profileOverrides.engineDevPayloadPath)
  Write-Host "VERDICT $Item`: $verdict"
  $(if ($rc) { $rc } else { $rr })
}
