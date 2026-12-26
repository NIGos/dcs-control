#Requires -Version 7
# live-prep (2026-12-07): LIVE_PLAN's first live block (or the night run) in one go: fills the placeholders of the
# generated scenarios from the trial package, checks the machine and the package, then flies the playlist with the rig
# (artifacts\motion-study\fg-diag\go-fgdiag.ps1, one DCS start per arm), exports and reads out.
#   pwsh -NoProfile -File run-block1.ps1 -Trial <package folder> [-Block block1|night|block2] [-Repo <checkout>]
#        [-HeavyMission <.miz>] [-Only item[,item]] [-PreflightOnly] [-DryRun] [-Force]
# -Trial: the trial package (the release layout: files\DcsVr.Cli.exe, files\components\..., release-manifest.json).
#   The one parameter that changes between runs; everything else has a default.
# -Repo: the checkout whose tools the rig and the read-outs run (tools\etw, tools\vram, tools\bench). Default f7-integ,
#   f7-live-prep when f7-integ lacks a tool.
# -HeavyMission: the heavy pilot-like mission (default: the Germany ramp, with a warning: not heavy enough for G7).
# -Only: fly only these items of the block (names as in plan.json). -PreflightOnly: checks, filled files, no flight.
# -DryRun: checks + the rig's dry run (nothing started; pilot-busy.flag tolerated). -Force: fly despite check FAILs.
# Output: live\filled-<block>-<stamp>\ (the filled scenarios + playlist + preflight.md), the rig's round folder
# fg-diag\runs\<yyyyMMdd-HHmm>, then <round>\readout-<block>.md (readout-block1.ps1).
# Block 2 (2026-12-08): -Block block2 reads plan2.json and block2\ (gen-block2.ps1); its read-out is readout_block2.py
#   (-Block1Run: block 1's round folder, for G11's launch-to-launch MDE). run-block2.ps1 is the short form. A key
#   missing from the package is a FAIL for a real run, a WARN for -DryRun / -PreflightOnly (a dry run on an older trial).
# Block 3 (2026-12-08): -Block block3 reads plan3.json and block3\ (gen-block3.ps1); its read-out is readout_block3.py
#   (-Block2Run: block 2's round, pooled into A1's cross-start comparison). run-block3.ps1 is the short form; it leaves
#   the optional items (emptyskip2, a2c) out unless asked for.
# Rig audit (2026-12-08): plan items' "requires" (commits + a fixed-build string) are checked against the trial's
#   manifest commit in -Repo (FAIL for a real run, WARN for -DryRun); a missing -HeavyMission is a FAIL for a real run
#   when an item flies the heavy mission; the Cheeky keys are looked for in the variant the profile deploys
#   (cheeky or cheeky-focus); an open PickerHost / consent window is a WARN; the playlist carries the plan's minutes.
# Exit 0 ok, 2 pre-flight FAIL, 3 the rig stopped, 4 the rig could not put the machine back (finish.ps1 failed), other = the rig's code.
# Block 4 (2026-12-08, live-ready): -Block block4 reads plan4.json and block4\ (gen-block4.ps1); read-out readout_block4.py.
#   Arms marked "optional" in plan4.json fly only with -WithOptional. Items with "clickFly" need go-fgdiag to pass a
#   playlist item's clickFly to the runner (-ClickFly): checked below (FAIL for a real run until the rig has it).
param([Parameter(Mandatory)][string]$Trial, [ValidateSet('block1', 'night', 'block2', 'block3', 'block4', 'block5', 'factorial', 'smoke')][string]$Block = 'block1',
  [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ', [string]$HeavyMission, [string]$Only,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force, [string]$Block1Run, [string]$Block2Run, [switch]$WithOptional, [switch]$WithFsr050,
  [string]$ScoutRun)    # rev15: block 3's a2scout round (run-block3.ps1 passes it): the read-out's --scout-run for a2slots' model check
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$Main = 'E:\Storage\Code Projects\DCSControl'
$FgDiag = Join-Path $Main 'artifacts\motion-study\fg-diag'
$Lane = Join-Path $Main 'artifacts\.lane'
$fallback = Join-Path $Main '.claude\worktrees\f7-live-prep'
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
# smoke 2026-12-09: two runs in one minute shared filled-<block>-<stamp> (the second overwrote the first's scenarios):
# the folder is claimed atomically, the next free <stamp>-2, -3 ... on a collision.
$Out = $null
for ($k = 1; $k -le 50 -and -not $Out; $k++) {
  $cand = Join-Path $Live "filled-$Block-$stamp$(if ($k -gt 1) { "-$k" })$(if ($DryRun) { '-dry' })"
  try { New-Item -ItemType Directory -Path $cand -ErrorAction Stop | Out-Null; $Out = $cand } catch { if (-not (Test-Path -LiteralPath $cand)) { throw } }
}
if (-not $Out) { throw "no free folder filled-$Block-$stamp[-2..-50]" }
# The rig's round of THIS run (smoke 2026-12-09: "new folder name since the start" failed when a round of the same minute
# already existed): a runs\ folder whose steps-agent.log was written since the rig started and names this run's playlist
# (go-fgdiag's "round folder: ... (playlist <pl>)" line) or one of its filled scenarios (the "item N: <scenario>" lines,
# older rigs); the newest such log wins.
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
function Row([string]$What, [string]$State, [string]$Detail = '') {
  if ($State -eq 'FAIL') { $script:fails++ } elseif ($State -eq 'WARN') { $script:warns++ }
  $script:report.Add("| $What | $State | $($Detail -replace '\|', '/') |")
  $c = @{ OK = 'Green'; WARN = 'Yellow'; FAIL = 'Red'; INFO = 'Gray' }[$State]
  Write-Host ("{0,-5} {1}{2}" -f $State, $What, $(if ($Detail) { ": $Detail" })) -ForegroundColor $c
}
function Sha([string]$p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant() }
function Has-String([byte[]]$Bytes, [string]$s) {
  $enc = @([Text.Encoding]::ASCII, [Text.Encoding]::Unicode)
  foreach ($e in $enc) {
    $needle = $e.GetBytes($s); $hay = [Text.Encoding]::Latin1.GetString($Bytes); $n = [Text.Encoding]::Latin1.GetString($needle)
    if ($hay.Contains($n, [StringComparison]::Ordinal)) { return $true }
  }
  $false
}

# ---- inputs -------------------------------------------------------------------------------------------------------
$planName = @{ block2 = 'plan2.json'; block3 = 'plan3.json'; block4 = 'plan4.json'; block5 = 'plan5.json'; factorial = 'planF.json'; smoke = 'planSMOKE.json' }[$Block]; if (-not $planName) { $planName = 'plan.json' }
$plan = Get-Content -LiteralPath (Join-Path $Live $planName) -Raw | ConvertFrom-Json
$bp = $plan.blocks.$Block; if (-not $bp) { throw "$planName has no block '$Block' (run $(@{ block2 = 'gen-block2.ps1'; block3 = 'gen-block3.ps1'; block4 = 'gen-block4.ps1'; block5 = 'gen-block5.ps1'; factorial = 'gen-factorial.ps1'; smoke = 'gen-smoke.ps1' }[$Block] ?? 'gen-block1.ps1'))" }
$items = @($bp.items)
if ($Only) { $want = @($Only -split ',' | ForEach-Object { $_.Trim() }); $items = @($items | Where-Object { $_.name -in $want }); if (-not $items.Count) { throw "-Only: none of '$Only' in $Block" } }
$Trial = (Resolve-Path -LiteralPath $Trial).Path
$cli = Join-Path $Trial 'files\DcsVr.Cli.exe'
$comp = Join-Path $Trial 'files\components'
$payloadSrc = Join-Path $comp 'dcsqvcull\DcsQvCullPayload.dll'
foreach ($t in 'tools\etw\etwcap.ps1', 'tools\vram\hog-side.ps1', 'tools\bench\launchvar.py', 'tools\vram\vramsnap.py') {
  if (-not (Test-Path -LiteralPath (Join-Path $Repo $t)) -and (Test-Path -LiteralPath (Join-Path $fallback $t))) { Write-Host "$t not in $Repo; using $fallback"; $Repo = $fallback; break }
}
if (-not $HeavyMission) { $HeavyMission = Join-Path $Main 'artifacts\gpu-review\live\missions\census_f4_germany_f2.miz'; $heavyDefault = $true }
elseif (Test-Path -LiteralPath $HeavyMission) { $HeavyMission = (Resolve-Path -LiteralPath $HeavyMission).Path }

Write-Host "== pre-flight ($Block, $($items.Count) item(s), trial $Trial)"
# ---- machine state ------------------------------------------------------------------------------------------------
foreach ($p in 'DCS', 'DcsControl') { if (Get-Process $p -ErrorAction SilentlyContinue) { Row "$p closed" 'FAIL' "$p is running" } else { Row "$p closed" 'OK' } }
$busy = Join-Path $Lane 'pilot-busy.flag'; $lock = Join-Path $Lane 'quiet.lock'
if (Test-Path -LiteralPath $busy) { Row 'pilot-busy.flag absent' $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' }) 'the pilot uses the PC: no flight' } else { Row 'pilot-busy.flag absent' 'OK' }
if (Test-Path -LiteralPath $lock) { Row 'quiet.lock absent' $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' }) "held: $((Get-Content -LiteralPath $lock -TotalCount 1))" } else { Row 'quiet.lock absent' 'OK' }
# pilot 2026-12-08: a Windows Security prompt (PickerHost) sat in front of DCS for all 12 block 1 arms. A picker /
# consent / credential window open now is named (WARN: close it before the flight; the rig keeps DCS in front, it does
# not close other programs' windows).
$prompts = @(Get-Process PickerHost, consent, CredentialUIBroker -ErrorAction SilentlyContinue | ForEach-Object { "$($_.ProcessName) pid $($_.Id)$(if ($_.MainWindowTitle) { " '$($_.MainWindowTitle)'" })" })
Row 'no picker / consent window' $(if ($prompts.Count) { 'WARN' } else { 'OK' }) $(if ($prompts.Count) { "open: $($prompts -join '; ') - close it before the flight (it covered DCS in block 1)" } else { 'none open (PickerHost, consent, CredentialUIBroker)' })
$free = [Math]::Round((Get-PSDrive E).Free / 1GB)
Row 'free disk on E:' $(if ($free -ge 30) { 'OK' } else { 'FAIL' }) "$free GB (30 GB wanted: ETW, Nsight, dumps)"

# ---- the package --------------------------------------------------------------------------------------------------
if (Test-Path -LiteralPath $cli) {
  $ver = (& $cli help 2>&1 | Select-Object -First 1)
  Row 'trial CLI' 'OK' "$ver"
} else { Row 'trial CLI' 'FAIL' "missing: $cli" }
$man = Join-Path $Trial 'release-manifest.json'
if (Test-Path -LiteralPath $man) {
  $m = Get-Content -LiteralPath $man -Raw | ConvertFrom-Json
  Row 'release manifest' 'INFO' "version $($m.version), commit $($m.commit)"
  $bad = @(); $n = 0
  foreach ($f in @($m.files | Where-Object { $_.path -like 'files\components\*' -or $_.path -eq 'files\DcsVr.Cli.exe' })) {
    $p = Join-Path $Trial $f.path; $n++
    if (-not (Test-Path -LiteralPath $p)) { $bad += "missing $($f.path)" } elseif ((Sha $p) -ne $f.sha256) { $bad += "hash $($f.path)" }
  }
  Row 'components match the manifest' $(if ($bad.Count) { 'FAIL' } else { 'OK' }) $(if ($bad.Count) { $bad -join '; ' } else { "$n files" })
} else { Row 'release manifest' 'FAIL' "missing: $man" }
foreach ($d in Get-ChildItem -LiteralPath $comp -Recurse -File -Filter *.dll -ErrorAction SilentlyContinue) {
  $vi = $d.VersionInfo; $rel = $d.FullName.Substring($comp.Length + 1)
  Row "stamp $rel" 'INFO' ("{0} {1} sha {2}" -f $vi.FileVersion, $d.LastWriteTime.ToString('yyyy-MM-dd HH:mm'), (Sha $d.FullName).Substring(0, 12))
}
# the keys each item needs must exist in the DLL that reads them (a build without the feature ignores the key)
$keyDll = [ordered]@{
  'ofxr\XR_APILAYER_XRFrameBridge_diagnostic.dll' = @{ g9copy = 'copy_timers'; vramreg = 'vram_registry'; lazyevict = 'lazy_runtime_evict_ms'
    a2slots = @('free_cadence', 'free_cadence_slots', 'frame_contract'); a2c = @('free_cadence', 'frame_contract') }
  'dcsqvcull\DcsQvCullPayload.dll'                = @{ fardepth = 'FarDepthOverlayMask'; trim = 'TrimAfterFlySec'; instr = 'BlackBox'; vramreg = 'VramCount'; night1 = 'BillboardPrefilterCache'
    emptyskip2 = 'EmptySkip2'; vbpin = 'BillboardPinAtCreation'; trim2 = 'TrimAfterFlySec'
    smoke = @('SubmitThreadPause', 'MtLockBench', 'TreesByLimit', 'BillboardVbSpread', 'EmptySkip2', 'BillboardPrefilterCache') }
  'cheeky'                                        = @{ a1worker = 'DcsTransportWorker'; a1live = @('DcsTransportWorker', 'DCS Control live reload', 'DCS transport worker engaged', 'focus evaluations off the render thread', 'DCS transport worker stopped for this session', 'a deferred done waiter gave up after', 'stopped after a failure on the worker')
    stereonr = 'PeripheralDlaa'; fsr = @('PeripheralDlaaScale', 'PeripheralDlaaPreset')
    factorial = 'DcsTransportWorker'; smoke = 'DcsTransportWorker'
    cum_ramp = @('DcsTransportWorker', 'DCS Control live reload', 'DCS transport worker engaged', 'focus evaluations off the render thread', 'DCS transport worker stopped for this session', 'a deferred done waiter gave up after', 'stopped after a failure on the worker')
    cum_move = @('DcsTransportWorker', 'DCS Control live reload', 'DCS transport worker engaged', 'focus evaluations off the render thread', 'DCS transport worker stopped for this session', 'a deferred done waiter gave up after', 'stopped after a failure on the worker') }    # rev11 (review 10): cum_* switch the worker live, as a1live. The Cheeky variant the item's profile deploys (Get-CheekyFiles); r9c: the factorial's a1live lever is Cheeky's, so its profile must deploy Cheeky
# rev12 (review 11 #4): the readers judge the worker by its own lines ("DCS transport worker engaged: ...", "DCS transport worker:
# N focus evaluations off the render thread in ...", runs\20261209-1528 a1live_a1v): a Cheeky build without them would read
# every B block as "the worker never ran", so they must be strings of the deployed variant (trial-r9 cheeky-focus Runtime.dll has both)
# rev13 (review 12 #5): and the worker's three failure strings (cheeky_lines.py WORKER_FAIL_RX: dcs_worker_latch,
# dcs_worker_log_deferred_done, dcs_worker_route_name latched_off): a build without them could fail silently and read as a pass
# (trial cheeky-focus CheekyFoveatedDLSSRuntime.dll has all three)
}
# block 4 (2026-12-08): the engine key edgepark switches inside stereonr
$keyDll['dcsqvcull\DcsQvCullPayload.dll']['stereonr'] = @('EdgeRepairLowLightLevel', 'EdgeRepairParkAfter')
$keyRow = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
# 2026-12-26: a key whose lever left the engine still stands in the payload, in the module's table of retired keys (Get-RetiredKeys): not there.
. (@($PSScriptRoot, (Join-Path $PSScriptRoot '..\flights') | ForEach-Object { Join-Path $_ 'levers-list.ps1' } | Where-Object { Test-Path -LiteralPath $_ })[0])
$retired = @(); try { $retired = @(Get-RetiredKeys (([string]$m.commit) -replace '-dirty$', '') | ForEach-Object { ($_ -split '/')[1] }) } catch { Row 'retired keys' $keyRow "which keys this package has retired is not known: $($_.Exception.Message)" }
$names = @($items | ForEach-Object { $_.name })
# rig audit 2026-12-08 M8: the Cheeky DLLs the item's profile deploys, as the trial's app picks them (ControlService.cs):
# components\cheeky-focus for every profile with Cheeky. A trial of 0.8.1 or earlier also has components\cheeky, for profiles
# without the bundled Quad Views or without quadFocusAdapter. Profile = the pilot's draft (the rig flies the backup of it) +
# the item's scenario and arm profileOverrides. -> @{ variant; files; why }, without a variant when Cheeky is off
function Get-CheekyFiles([string]$ItemName) {
  $draft = Get-Content -LiteralPath (Join-Path $env:LOCALAPPDATA 'DcsControl\draft.json') -Raw -ErrorAction SilentlyContinue | ConvertFrom-Json
  if (-not $draft) { return @{ variant = $null; files = @(); why = 'no draft.json: the pilot profile is unknown' } }
  $twoBuilds = Test-Path -LiteralPath (Join-Path $comp 'cheeky')  # 0.8.1 or earlier
  $it = $items | Where-Object { $_.name -eq $ItemName } | Select-Object -First 1
  $sp = $(if ($it -and $it.file) { Join-Path $Live $it.file }); $sc = $(if ($sp -and (Test-Path -LiteralPath $sp)) { Get-Content -LiteralPath $sp -Raw | ConvertFrom-Json })
  $vars = @(foreach ($arm in @($(if ($sc -and @($sc.arms).Count) { $sc.arms } else { @($null) }))) {
    $p = $draft.profile | ConvertTo-Json -Depth 8 | ConvertFrom-Json
    foreach ($set in @($(if ($sc) { $sc.profileOverrides }), $(if ($arm) { $arm.profileOverrides }))) { if ($set) { foreach ($q in $set.PSObject.Properties) { $p | Add-Member -NotePropertyName $q.Name -NotePropertyValue $q.Value -Force } } }
    $uses = [bool]$p.foveatedDlss -or [bool]$p.neuralRendering
    $quadFocus = [string]$p.quadViews -eq 'QuadViewsFoveated' -and [bool]$p.quadFocusAdapter
    if (-not $uses) { 'none' } elseif ($twoBuilds -and -not $quadFocus) { 'cheeky' } else { 'cheeky-focus' }
  }) | Sort-Object -Unique
  $v = @($vars | Where-Object { $_ -ne 'none' })
  if (-not $v.Count) { return @{ variant = $null; files = @(); why = 'Cheeky is off in the profile' } }
  if ($v.Count -gt 1) { return @{ variant = ($v -join '+'); files = @($v | ForEach-Object { Get-ChildItem -LiteralPath (Join-Path $comp $_) -Recurse -File -Filter *.dll -ErrorAction SilentlyContinue | ForEach-Object FullName }); why = 'arms deploy different variants' } }
  @{ variant = $v[0]; files = @(Get-ChildItem -LiteralPath (Join-Path $comp $v[0]) -Recurse -File -Filter *.dll -ErrorAction SilentlyContinue | ForEach-Object FullName); why = "components\$($v[0])" }
}
foreach ($dll in $keyDll.Keys) {
  $p = Join-Path $comp $dll; $need = $keyDll[$dll]; $use = @($need.Keys | Where-Object { $_ -in $names })
  if (-not $use.Count) { continue }
  $files = $(if ($dll -eq 'cheeky') { @() } elseif (Test-Path -LiteralPath $p) { @($p) } else { @() })
  if ($dll -ne 'cheeky' -and -not $files.Count) { Row "keys in $dll" 'FAIL' 'DLL missing'; continue }
  foreach ($it in $use) {
    if ($dll -eq 'cheeky') {
      $cv = Get-CheekyFiles $it; $files = @($cv.files)
      if (-not $files.Count) { Row "Cheeky variant ($it)" 'FAIL' "no deployed Cheeky DLL: $($cv.why)"; continue }
      Row "Cheeky variant ($it)" 'INFO' "$($cv.variant) ($($cv.why); $($files.Count) DLLs)"
    }
    foreach ($k in @($need[$it])) {
      $ok = $false; foreach ($fp in $files) { if (Has-String ([IO.File]::ReadAllBytes($fp)) $k) { $ok = $true; break } }
      $loader = Join-Path $comp 'dcsqvcull\DcsQvCull.dll'
      if (-not $ok -and $dll -like 'dcsqvcull*' -and (Test-Path -LiteralPath $loader)) { $ok = Has-String ([IO.File]::ReadAllBytes($loader)) $k }
      if ($dll -like 'dcsqvcull*' -and $k -in $retired) { Row "key $k ($it)" $keyRow 'retired in this package: its lever left the engine'; continue }
      $where = $(if ($dll -eq 'cheeky') { "the deployed Cheeky variant $($cv.variant)" } else { $dll })
      Row "key $k ($it)" $(if ($ok) { 'OK' } else { $keyRow }) $(if ($ok) { $where } else { "not in ${where}: this build does not have the feature" })
    }
  }
}
# ---- I1 (rig audit 2026-12-08): the fixes each verdict needs ------------------------------------------------------
# plan items' "requires": [{ commit, what, dll?, string? }]. Each commit must be an ancestor of the trial's manifest
# commit in -Repo (git merge-base --is-ancestor), and "string" must be in the deployed DLL ("cheeky" = the variant the
# item's profile deploys, else a path under files\components). FAIL for a real run, WARN for -DryRun. Generic: any
# block's plan may list them.
$fixRow = $(if ($DryRun) { 'WARN' } else { 'FAIL' })
$trialCommit = $(if ($m) { [string]$m.commit }) -replace '-dirty$', ''   # 2026-12-12: a dev build's manifest says <sha>-dirty (cand-r12d); git needs the sha
foreach ($it in @($items | Where-Object { @($_.requires | Where-Object { $_ }).Count })) {
  foreach ($rq in @($it.requires | Where-Object { $_ })) {
    if (-not $trialCommit) { Row "fix $($rq.commit) in the trial ($($it.name))" $fixRow 'the trial manifest has no commit: cannot tell'; continue }
    $o = & git -C $Repo merge-base --is-ancestor $rq.commit $trialCommit 2>&1 | Out-String; $gc = $LASTEXITCODE
    $st = $(if ($gc -eq 0) { 'OK' } else { $fixRow })
    $why = $(switch ($gc) { 0 { "ancestor of the trial's $($trialCommit.Substring(0, 8))" } 1 { "NOT an ancestor of the trial's $($trialCommit.Substring(0, 8)): the trial lacks the fix" } default { "git could not tell ($($o.Trim())) in $Repo" } })
    Row "fix $($rq.commit) in the trial ($($it.name))" $st "$($rq.what): $why"
    if ($rq.string) {
      $fl = $(if ($rq.dll -eq 'cheeky') { @((Get-CheekyFiles $it.name).files) } else { $dp = Join-Path $comp ([string]$rq.dll); if (Test-Path -LiteralPath $dp) { @($dp) } else { @() } })
      $hit = @($fl | Where-Object { $rq.string -notin $retired -and (Has-String ([IO.File]::ReadAllBytes($_)) ([string]$rq.string)) } | ForEach-Object { $_.Substring($comp.Length + 1) })
      Row "fixed-build string ($($it.name))" $(if ($hit.Count) { 'OK' } else { $fixRow }) $(if ($hit.Count) { "'$($rq.string)' in $($hit -join ', ')" } elseif (-not $fl.Count) { "no DLL for '$($rq.dll)' in the trial" } else { "'$($rq.string)' not in $($rq.dll) ($($fl.Count) DLLs): the deployed build lacks the fix" })
    }
  }
}
# live-ready review I4: plan items' "requiresNot" (block 4 issue34): commits the trial must NOT contain (fix A would make
# i34_ao, flown as the user has it, deploy nothing). FAIL for a real run, WARN for -DryRun.
foreach ($it in @($items | Where-Object { @($_.requiresNot | Where-Object { $_ }).Count })) {
  foreach ($rq in @($it.requiresNot | Where-Object { $_ })) {
    if (-not $trialCommit) { Row "no $($rq.commit) in the trial ($($it.name))" $fixRow 'the trial manifest has no commit: cannot tell'; continue }
    $o = & git -C $Repo merge-base --is-ancestor $rq.commit $trialCommit 2>&1 | Out-String; $gc = $LASTEXITCODE
    $st = $(if ($gc -eq 1) { 'OK' } else { $fixRow })
    $why = $(switch ($gc) { 1 { "not an ancestor of the trial's $($trialCommit.Substring(0, 8)): ok" } 0 { "IN the trial's $($trialCommit.Substring(0, 8)): $($it.name) cannot fly as planned on this trial" } default { "git could not tell ($($o.Trim())) in $Repo" } })
    Row "no $($rq.commit) in the trial ($($it.name))" $st "$($rq.what): $why"
  }
}

# ---- tools --------------------------------------------------------------------------------------------------------
$tools = [ordered]@{
  'rig go-fgdiag.ps1'      = Join-Path $FgDiag 'go-fgdiag.ps1'
  'rig runner'             = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
  'rig vramguard.ps1'      = Join-Path $FgDiag 'tools\vramguard.ps1'
  'rig tools (main)'       = Join-Path $Main 'tools\rig\verdict.py'
  'tapbin-origin'          = Join-Path $Main 'artifacts\validation-08\tapbin-origin'
  'etwcap.ps1'             = Join-Path $Repo 'tools\etw\etwcap.ps1'
  'nsys-gpumetrics.ps1'    = Join-Path $Repo 'tools\etw\nsys-gpumetrics.ps1'
  'hog-side.ps1'           = Join-Path $Repo 'tools\vram\hog-side.ps1'
  'vramsnap.exe'           = Join-Path $Main 'artifacts\bench-bin\vram\vramsnap.exe'
  'vramhog.exe'            = Join-Path $Main 'artifacts\bench-bin\vram\vramhog.exe'
}
foreach ($k in $tools.Keys) { Row $k $(if (Test-Path -LiteralPath $tools[$k]) { 'OK' } else { 'FAIL' }) $tools[$k] }
foreach ($x in 'xperf.exe', 'nsys.exe') {
  $c = Get-Command $x -ErrorAction SilentlyContinue
  if (-not $c -and $x -eq 'nsys.exe') { $c = Get-ChildItem 'C:\Program Files\NVIDIA Corporation' -Recurse -Filter nsys.exe -ErrorAction SilentlyContinue | Where-Object { $_.FullName -match 'target-windows-x64' } | Sort-Object FullName -Descending | Select-Object -First 1 }   # as nsys-gpumetrics.ps1 (not the armv8 target)
  if (-not $c -and $x -eq 'xperf.exe') { $c = Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\Windows Performance Toolkit\xperf.exe' -ErrorAction SilentlyContinue }
  Row $x $(if ($c) { 'OK' } else { 'WARN' }) $(if ($c) { [string]$(if ($c.Source) { $c.Source } else { $c.FullName }) } else { 'not found: the heavy flight captures need it' })
}
$gn = Join-Path $FgDiag 'go-fgdiag.next.ps1'
if ((Test-Path -LiteralPath $gn) -and (Sha $gn) -ne (Sha $tools['rig go-fgdiag.ps1'])) { Row 'go-fgdiag == .next' 'WARN' 'swap-next.ps1 has not run since the last .next edit' } else { Row 'go-fgdiag == .next' 'OK' }
$hasWd = Select-String -LiteralPath $tools['rig runner'] -SimpleMatch "'watchdog'" -Quiet   # r9c: the in-flight watchdog action
Row "rig runner has 'watchdog'" $(if ($hasWd) { 'OK' } else { 'FAIL' }) $(if ($hasWd) { $tools['rig runner'] } else { 'the runner cannot stop a start early: every READY item needs it' })
foreach ($ms in @(Join-Path $Main 'artifacts\gpu-review\live\missions\census_f4_germany_f2.miz'), (Join-Path $Main 'artifacts\gpu-review\live\missions\census_germany_low.miz'), $HeavyMission) {
  Row "mission $(Split-Path $ms -Leaf)" $(if (Test-Path -LiteralPath $ms) { 'OK' } else { 'FAIL' }) $ms
}
if ($heavyDefault -and 'heavy' -in $names) { Row 'heavy mission' 'WARN' 'default Germany ramp: pass -HeavyMission for a real heavy scene (G7)' }
if ($Block -eq 'block2') {
  if ($heavyDefault) { Row 'heavy mission' 'WARN' 'block 2 flies every item on the heavy Germany mission: pass -HeavyMission (default: the Germany ramp)' }
  # A2's C reference: judder.py's model of C's own log (tools\fgpace, not merged into integ: the a2 worktree as fallback)
  $jd = @((Join-Path $Repo 'tools\fgpace\judder.py'), (Join-Path $Main '.claude\worktrees\f7-a2-best\tools\fgpace\judder.py')) | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
  Row 'judder.py (A2 C reference)' $(if ($jd) { 'OK' } else { 'WARN' }) $(if ($jd) { $jd } else { 'not found: the A2 step-sd criterion reads NO DATA' })
  if ($Block1Run) { Row 'block 1 round (G11 MDE)' $(if (Test-Path -LiteralPath (Join-Path $Block1Run 'readout\live1_aa-launchvar.txt')) { 'OK' } else { 'WARN' }) "$Block1Run (readout\live1_aa-launchvar.txt)" }
  else { Row 'block 1 round (G11 MDE)' 'INFO' 'not given: the read-out takes the newest block 1 round with readout\live1_aa-launchvar.txt' }
}
if ($Block -eq 'block3') {
  # rig audit 2026-12-08 M7: no -HeavyMission is a FAIL for a real run when an item flies the heavy mission (WARN for -DryRun)
  $heavyItems = @($names | Where-Object { $_ -in 'vbpin', 'emptyskip2', 'a1worker', 'a1live' })
  if ($heavyDefault -and $heavyItems.Count) { Row 'heavy mission' $(if ($DryRun) { 'WARN' } else { 'FAIL' }) "$($heavyItems -join ' / ') fly the heavy Germany mission: pass -HeavyMission (without it the Germany ramp would be flown)" }
  if ('a2slots' -in $names -or 'a2c' -in $names) {   # claims audit 2026-12-08: C flies inside a2slots (A B C C B A)
    $jd = @((Join-Path $Repo 'tools\fgpace\judder.py'), (Join-Path $Main '.claude\worktrees\f7-a2-best\tools\fgpace\judder.py')) | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    Row 'judder.py (A2 C reference)' $(if ($jd) { 'OK' } else { 'WARN' }) $(if ($jd) { $jd } else { 'not found: the A2 step-sd criterion reads NO DATA' })
  }
  if ('a2slots' -in $names -and 'a2scout' -notin $names) {   # rev15: the model check reads the scout of -ScoutRun (readout_block3.scout_arm)
    if ($ScoutRun) { $sc = @(Get-ChildItem -LiteralPath (Join-Path $ScoutRun 'rig') -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^a2scout_a2_scout_\d{4}-\d{4}_(on|off)$' }).Count
      Row 'a2scout round (a2slots model check)' $(if ($sc) { 'OK' } else { 'WARN' }) "$ScoutRun ($sc a2scout start folder(s)); the read-out gets --scout-run" }
    else { Row 'a2scout round (a2slots model check)' 'WARN' 'not given (-ScoutRun): the a2slots model check says "no a2scout start found"' }
  }
  if ('a1worker' -in $names) {
    if ($Block2Run) { $ok = @(Get-ChildItem -LiteralPath (Join-Path $Block2Run 'rig') -Directory -Filter 'a1worker_a1_*' -ErrorAction SilentlyContinue).Count
      Row 'block 2 round (A1 pool)' $(if ($ok) { 'OK' } else { 'WARN' }) "$Block2Run ($ok a1worker arm folder(s))" }
    else { Row 'block 2 round (A1 pool)' 'WARN' 'not given: A1 pools block 3''s two starts only' }
  }
  $rs = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
  foreach ($need in @(@('a1live', "'cheekyini'"), @('exitcheck', "exitKilled"), @('*', 'function Keep-DcsFront'), @('*', 'function Test-DcsFrozen'))) {
    if ($need[0] -in $names -or ($need[0] -eq '*' -and $names.Count)) { $has = Select-String -LiteralPath $rs -SimpleMatch $need[1] -Quiet; Row "rig runner has $($need[1])" $(if ($has) { 'OK' } else { 'FAIL' }) $(if ($has) { $rs } else { "the runner lacks it: $($need[0]) cannot be flown as generated" }) }
  }
}
if ($Block -eq 'block4') {
  # live-ready (2026-12-08): the rig features block 4 relies on
  $rs = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
  foreach ($need in @(@('stereonr', "'cheekyini'"), @('stereonr', "'capture'"), @('fsr', "'capture'"), @('*', 'function Keep-DcsFront'), @('*', 'function Test-DcsFrozen'), @('issue34', 'function Click-Fly'))) {
    if ($need[0] -in $names -or ($need[0] -eq '*' -and $names.Count)) { $has = Select-String -LiteralPath $rs -SimpleMatch $need[1] -Quiet; Row "rig runner has $($need[1])" $(if ($has) { 'OK' } else { 'FAIL' }) $(if ($has) { $rs } else { "the runner lacks it: $($need[0]) cannot be flown as generated" }) }
  }
  $click = @($items | Where-Object { $_.clickFly } | ForEach-Object name)
  if ($click.Count) {
    # live-ready review B1: a real test, not a text search. test-clickfly-passthrough.ps1 runs go-fgdiag's own playlist
    # parser and Runner-Args (taken from the script's syntax tree) on a test playlist and checks that an item with
    # clickFly=true, and only that one, gets -ClickFly. Both go-fgdiag.ps1 and its .next twin.
    foreach ($gf in @((Join-Path $FgDiag 'go-fgdiag.ps1'), (Join-Path $FgDiag 'go-fgdiag.next.ps1')) | Where-Object { Test-Path -LiteralPath $_ }) {
      $o = & pwsh -NoProfile -File (Join-Path $Live 'test-clickfly-passthrough.ps1') -GoFgdiag $gf 2>&1 | Out-String; $tc = $LASTEXITCODE
      Row "$(Split-Path $gf -Leaf) passes a playlist item's clickFly ($($click -join ', '))" $(if ($tc -eq 0) { 'OK' } elseif ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' }) ("$($o.Trim() -replace '\s+', ' ')" + $(if ($tc) { ': without it the item never gets past the briefing (no rig autostart without the module)' }))
    }
    Row 'issue34: headset refresh' 'INFO' 'issue34 flies at the headset''s own 90 Hz (2026-12-09: no 72 Hz switch); the reader marks a start faster than 90 fps x 1.05 INVALID and a start whose dcs.log lacks its arm''s [''maxFPS''] line INVALID'
  }
  if ('stereonr' -in $names -or 'fsr' -in $names) { Row 'stereo items' 'INFO' 'stereonr / fsr fly without Quad Views (quadViews None): the reader marks an arm INVALID when its perf lines show 4 views' }
}

if ($Block -eq 'factorial') {
  # method audit 2026-12-09: the factorial start (gen-factorial.ps1, readout_factorial.py). Every enabled engine lever's key must be a string of the payload.
  $lv = Join-Path $Live 'factorial\levers.json'
  if (Test-Path -LiteralPath $lv) {
    $lj = Get-Content -LiteralPath $lv -Raw | ConvertFrom-Json
    foreach ($l in @($lj.levers | Where-Object { $_.enabled -and $_.kind -eq 'engine' })) {
      $hit = (Test-Path -LiteralPath $payloadSrc) -and [string]$l.key -notin $retired -and (Has-String ([IO.File]::ReadAllBytes($payloadSrc)) ([string]$l.key))
      Row "factorial lever key $($l.section).$($l.key)" $(if ($hit) { 'OK' } else { $fixRow }) $(if ($hit) { "$($l.name): in the payload" } else { "$($l.name): not a string of the payload: the lever cannot be switched" })
    }
  }
  if ($heavyDefault) { Row 'heavy mission' $(if ($DryRun) { 'WARN' } else { 'FAIL' }) 'the factorial start flies the heavy Germany mission: pass -HeavyMission' }
  Row 'factorial start' 'INFO' 'one start of about 39 min: do not touch the PC (the user-active rule drops cells); DCS stays in front'
}
if ($Block -eq 'block5') {
  # method audit 2026-12-09: in-start ABBA items on live keys (gen-block5.ps1). A placeholder key name is reported here; the
  # "requires" rows above FAIL while its string is not in the deployed payload, so an item whose key does not exist cannot fly.
  foreach ($it in $items) {
    if (@($it.placeholderKeys).Count) { Row "keys of $($it.name)" 'WARN' "placeholder name(s) $(@($it.placeholderKeys) -join ', '): confirm in block5-keys.json (a name that is not in the payload FAILs the requires row)" }
  }
  $heavy5 = @($names | Where-Object { $_ -in 'submit', 'srvspan', 'cum_heavy' })   # cumheavy (2026-12-10): + cum_heavy
  if ($heavyDefault -and $heavy5.Count) { Row 'heavy mission' $(if ($DryRun) { 'WARN' } else { 'FAIL' }) "$($heavy5 -join ' / ') fly the heavy Germany mission: pass -HeavyMission" }
  foreach ($f in 'etwcap-sym.ps1', 'wpr-readout.ps1') { Row "live\$f" $(if (Test-Path -LiteralPath (Join-Path $Live $f)) { 'OK' } else { 'FAIL' }) 'the symbolised WPR capture / its read-out' }
  $sym = Join-Path $Main '.cache\symbols'
  Row 'symbol cache' $(if (Test-Path -LiteralPath $sym) { 'OK' } else { 'WARN' }) "$sym (the 16 DCS PDBs + Windows symbols: etwcap -Symbols; without it the WPR read-out has addresses, not names)"
  $rs = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
  foreach ($need in @("'sidescript'", "'cheekyini'", "'copyini'", "'engineini'", 'function Keep-DcsFront')) { $has = Select-String -LiteralPath $rs -SimpleMatch $need -Quiet; Row "rig runner has $need" $(if ($has) { 'OK' } else { 'FAIL' }) $rs }
}

# ---- fill the placeholders ----------------------------------------------------------------------------------------
$eng = Join-Path $Live 'engine'; New-Item -ItemType Directory -Force (Join-Path $eng 'payload') | Out-Null
$payload = Join-Path $eng 'payload\DcsQvCullPayload.dll'; $engIni = Join-Path $eng 'DcsQvCull.ini'
if (Test-Path -LiteralPath $payloadSrc) { Copy-Item -LiteralPath $payloadSrc -Destination $payload -Force }
$j = { param($s) ($s | ConvertTo-Json).Trim('"') }    # JSON-escaped path (backslashes doubled)
$map = [ordered]@{ '@@PAYLOAD@@' = (& $j $payload); '@@ENGINE_INI@@' = (& $j $engIni); '@@REPO@@' = (& $j $Repo); '@@HEAVY_MISSION@@' = (& $j $HeavyMission); '@@LIVE@@' = (& $j $Live) }
$srcDir = Join-Path $Live $Block
$pi = @()
foreach ($f in Get-ChildItem -LiteralPath $srcDir -Filter *.json) {
  if ($f.Name -eq 'playlist.json') { continue }
  $txt = [IO.File]::ReadAllText($f.FullName)
  foreach ($k in $map.Keys) { $txt = $txt.Replace($k, $map[$k]) }
  [IO.File]::WriteAllText((Join-Path $Out $f.Name), $txt, (New-Object Text.UTF8Encoding($false)))
}
$left = @(Get-ChildItem -LiteralPath $Out -Filter *.json | Select-String -Pattern '@@[A-Z_]+@@' -List)
Row 'placeholders filled' $(if ($left.Count) { 'FAIL' } else { 'OK' }) $(if ($left.Count) { ($left | ForEach-Object { $_.Filename }) -join ', ' } else { "$(@(Get-ChildItem -LiteralPath $Out -Filter *.json).Count) files" })
# each item's own keys as LIVE_PLAN asks (wrong generator = wrong flight)
$steps = { param($s) @($s.arms | ForEach-Object { @($_.schedule) }) + @($s.schedule) | Where-Object { $_ } }
$expect = @{
  g9copy = { param($s) $s.diagnostics.copy_timers -eq '1' -and (@($s.arms | ForEach-Object fgMode) -join ',') -eq 'normal,foveated' }
  vramreg = { param($s) $s.diagnostics.vram_registry -eq '1' -and (& $steps $s | Where-Object { $_.do -eq 'restart' }) }
  lazyevict = { param($s) $s.ofxr.lazy_runtime_evict_ms -eq '3000' }
  fardepth = { param($s) $s.engineIniPre.Perception.FarDepthOverlayMask -eq '1' }
  trim = { param($s) $s.engineIniPre.Dev.TrimAfterFlySec -eq '70' }
  vramhog = { param($s) & $steps $s | Where-Object { $_.do -eq 'sidescript' -and $_.script -like '*hog-side.ps1' -and (Test-Path -LiteralPath $_.script) } }
  dfr = { param($s) @($s.arms).Count -eq 6 }
  # verdict audit R13 (2026-12-08): the items the audit found unchecked
  live1_aa = { param($s) $s.profileOverrides.frameGen -eq 'Off' -and @($s.arms).Count -eq 2 -and
    -not @($s.arms | Where-Object { @($_.schedule | Where-Object { $_.do -eq 'mark' -and $_.label -match '^win \d+ aa$' }).Count -ne 6 }).Count }
  instr = { param($s) $sch = @($s.arms[0].schedule); $first = [Array]::FindIndex($sch, [Predicate[object]] { param($x) $x.do -eq 'engineini' })
    $aa = @($sch | Select-Object -First ([Math]::Max(0, $first)) | Where-Object { $_.do -eq 'mark' -and $_.label -match '^win \d+ aa$' }).Count
    $bb = (@($sch | Where-Object { $_.do -eq 'engineini' -and $null -ne $_.set.BlackBox -and $null -eq $_.set.TerrainItems } | ForEach-Object { $_.set.BlackBox }) -join '')
    $s.profileOverrides.frameGen -eq 'Off' -and $s.engineIniPre.Diag.BlackBox -eq '0' -and $aa -eq 6 -and $bb -eq '011001' }
  live1_cad = { param($s) $a = @($s.arms); $tf = (@($a[0].schedule | Where-Object { $_.do -eq 'copyini' -and $_.file -eq 'ofxr\ofxr_bridge.ini' -and $_.set.adaptive_frame_gen -eq '0' } | ForEach-Object { $_.set.triple_frame_gen }) -join '')
    $a.Count -eq 1 -and [int]$a[0].profileOverrides.frameGenFactor -eq 2 -and $s.profileOverrides.frameGen -eq 'Nvidia' -and $tf -eq '0110' -and $s.engineIniPre.Suite.GpuPassTiming -eq '1' }
  heavy = { param($s) $m = @(@($s.mission) + @($s.arms | ForEach-Object { $_.mission }) | Where-Object { $_ } | Sort-Object -Unique); $m.Count -eq 1 -and $m[0] -eq $HeavyMission }
  # block 2 (2026-12-08): each item's keys, its live/start-time design and the measurement hooks after the RT blocks
  vbpin = { param($s) $a = @($s.arms); $ok = $a.Count -eq 2 -and $a[0].engineIniPre.D3D.BillboardPinAtCreation -eq '2' -and $a[1].engineIniPre.D3D.BillboardPinAtCreation -eq '1' -and $a[1].engineIniPre.D3D.BillboardPack -eq '0'
    foreach ($x in $a) { $sch = @($x.schedule); $lastRt = [Array]::FindLastIndex($sch, [Predicate[object]] { param($y) $y.do -eq 'mark' -and $y.label -match 'vbrt' }); $firstT = [Array]::FindIndex($sch, [Predicate[object]] { param($y) $y.do -eq 'engineini' -and $y.set.BillboardVbSpreadTiming -eq '1' })
      $packs = (@($sch | Where-Object { $_.do -eq 'engineini' -and $null -ne $_.set.BillboardPack } | ForEach-Object { $_.set.BillboardPack } | Sort-Object -Unique) -join ',')
      $ok = $ok -and $lastRt -ge 0 -and $firstT -gt $lastRt -and $packs -eq '0,272' -and $x.engineIniPre.D3D.BillboardVbSpreadTiming -eq '0' }
    $ok }
  emptyskip2 = { param($s) $sch = @($s.arms[0].schedule); $lastRt = [Array]::FindLastIndex($sch, [Predicate[object]] { param($y) $y.do -eq 'mark' -and $y.label -match 'es2rt' }); $firstT = [Array]::FindIndex($sch, [Predicate[object]] { param($y) $y.do -eq 'engineini' -and $y.set.BillboardVbSpreadTiming -eq '1' })
    $s.engineIniPre.RtMeasure.EmptySkip2 -eq '0' -and $s.engineIniPre.D3D.BillboardVbSpreadTiming -eq '0' -and @($sch | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ es2rt (on|off)$' }).Count -eq 12 -and
    $firstT -gt $lastRt -and @($sch | Where-Object { $_.do -eq 'restart' }).Count -eq 1 }
  a2slots = { param($s) $a = @($s.arms); $fc = (@($a | ForEach-Object { "$($_.ofxr.free_cadence)$($_.ofxr.free_cadence_slots)" }) -join ',')
    $a.Count -eq 3 -and $fc -eq '10,11,00' -and $s.ofxr.frame_contract -eq '1' -and $s.ofxr.adaptive_cadence -eq '1' -and $s.engineIniPre.Contract.Enable -eq '1' -and
    [int]$s.profileOverrides.frameGenFactor -eq 0 -and $s.profileOverrides.frameGenAdaptiveCadence -eq $true -and (@($s.flyOrder) -join ',') -eq 'a2_a,a2_b,a2_c' }
  a1worker = { param($s) $a = @($s.arms); $a.Count -eq 4 -and (@($a | ForEach-Object { $_.cheekyIni.DcsTransportWorker }) -join '') -eq '0110' -and
    -not @($a | Where-Object { @($_.schedule | Where-Object { $_.do -eq 'restart' }).Count -ne 1 }).Count }
}
$onHeavy = @('vbpin', 'emptyskip2', 'a2slots', 'a1worker')   # block 2: every item flies the heavy Germany mission
if ($Block -eq 'block3') {
  # block 3 (2026-12-08): vbpin 16 RT blocks per start; A2 A B B A on the low flight; A1 two starts + the live ABBA start;
  # far depth with 3 captures; trim at +180 s with a control; exitcheck with nothing switched
  $low = Join-Path $Main 'artifacts\gpu-review\live\missions\census_germany_low.miz'; $ramp = Join-Path $Main 'artifacts\gpu-review\live\missions\census_f4_germany_f2.miz'
  $onM = { param($s, $m) $all = @(@($s.mission) + @($s.arms | ForEach-Object { $_.mission }) | Where-Object { $_ } | Sort-Object -Unique); $all.Count -eq 1 -and $all[0] -eq $m }
  $vb2 = $expect['vbpin']
  $expect['vbpin'] = { param($s) (& $vb2 $s) -and -not @($s.arms | Where-Object { @($_.schedule | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ vbrt ' }).Count -ne 16 }).Count -and
    $s.profileOverrides.frameGen -eq 'Off' -and $s.fgMode -eq 'normal' }   # review I6: FG off (lab noise) for the non-inferiority read
  $a2k = { param($s, $fcWant, $order) $a = @($s.arms); $fc = (@($a | ForEach-Object { "$($_.ofxr.free_cadence)$($_.ofxr.free_cadence_slots)" }) -join ',')
    $fc -eq $fcWant -and $s.ofxr.frame_contract -eq '1' -and $s.ofxr.adaptive_cadence -eq '1' -and $s.engineIniPre.Contract.Enable -eq '1' -and
    [int]$s.profileOverrides.frameGenFactor -eq 0 -and $s.profileOverrides.frameGenAdaptiveCadence -eq $true -and (@($s.flyOrder) -join ',') -eq $order -and (& $onM $s $low) }
  $expect['a2slots'] = { param($s) (& $a2k $s '00,11,11,00' 'a2_c1,a2_b1,a2_b2,a2_c2') -or (& $a2k $s '10,11,00,00,11,10' 'a2_a1,a2_b1,a2_c1,a2_c2,a2_b2,a2_a2') }   # method audit 2026-12-09: C B B C (the older A B C C B A still accepted)
  $expect['a2c'] = { param($s) & $a2k $s '00' 'a2_c' }
  $expect['a2scout'] = { param($s) & $a2k $s '00' 'a2_scout' }   # fg.md c1 problem 4: the 3-min C scout before a2slots
  $expect['a1worker'] = { param($s) $a = @($s.arms); $a.Count -eq 2 -and (@($a | ForEach-Object { $_.cheekyIni.DcsTransportWorker }) -join '') -eq '10' -and
    -not @($a | Where-Object { @($_.schedule | Where-Object { $_.do -eq 'restart' }).Count -ne 1 }).Count }
  $expect['a1live'] = { param($s) $a = @($s.arms); $sch = @($a[0].schedule); $vals = (@($sch | Where-Object { $_.do -eq 'cheekyini' } | ForEach-Object { $_.set.DcsTransportWorker }) -join '')
    $a.Count -eq 1 -and $a[0].cheekyIni.DcsTransportWorker -eq '0' -and $vals -eq '0110011001100110' -and @($sch | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ a1live (on|off)$' }).Count -eq 16 -and
    $s.profileOverrides.frameGen -eq 'Off' -and $s.fgMode -eq 'normal' }   # review I6: 8 pairs, FG off
  $fd1 = $expect['fardepth']
  $expect['fardepth'] = { param($s) (& $fd1 $s) -and @($s.arms[0].schedule | Where-Object { $_.do -eq 'capture' }).Count -eq 3 -and @($s.arms[0].schedule | Where-Object { $_.do -eq 'shot' }).Count -eq 3 -and (& $onM $s $low) }
  $expect['trim2'] = { param($s) $a = @($s.arms); $a.Count -eq 2 -and $a[0].engineIniPre.Dev.TrimAfterFlySec -eq '0' -and [int]$a[1].engineIniPre.Dev.TrimAfterFlySec -ge 150 -and
    [int]$a[1].seconds -ge [int]$a[1].engineIniPre.Dev.TrimAfterFlySec + 20 -and $s.engineIniPre.Log.VramIntervalSec -eq '10' -and (& $onM $s $ramp) }
  $expect['exitcheck'] = { param($s) $a = @($s.arms); $a.Count -eq 3 -and (@($a | ForEach-Object name) -join ',') -eq 'exit_1,exit_2,exit_3' -and -not @($a | Where-Object { @($_.schedule | Where-Object { $_.do -in 'engineini', 'cheekyini', 'copyini', 'restart' }).Count }).Count -and (& $onM $s $ramp) }   # claims audit: 3 starts
  $onHeavy = @('vbpin', 'emptyskip2', 'a1worker', 'a1live')
}
if ($Block -eq 'block5') {
  $mk5 = { param($s, $n) $a = $s.arms[0]; $m = @($a.schedule | Where-Object { $_.do -eq 'mark' }).label
    $s.abba -and @($m | Where-Object { $_ -match '^aa [12]$' }).Count -eq 2 -and @($m | Where-Object { $_ -match '^block \d+ (on|off)$' }).Count -eq $n -and
    @($a.schedule | Where-Object { $_.do -eq 'sidescript' -and $_.script -like '*etwcap-sym.ps1' -and (Test-Path -LiteralPath $_.script) }).Count -eq 2 -and $s.keepDcsFront -eq $true }
  # r9c (2026-12-09): submit switches SubmitThreadPause (INVERTED: the first key step pauses, 1) with MtLockBench=1 at start;
  # k2trees switches BillboardVbSpread + BillboardPack (cpu.md L3, FG on, ramp, TreesByLimit 0); pilot regime = DLSS 5 on.
  $keySet = { param($s, $k) @($s.arms[0].schedule | Where-Object { $_.do -eq 'engineini' -and $_.set.PSObject.Properties.Name -contains $k } | ForEach-Object { [string]$_.set.$k }) }
  $expect['submit'] = { param($s) (& $mk5 $s 24) -and $s.engineIniPre.D3D.SubmitThread -eq '1' -and $s.engineIniPre.D3D.MtLockBench -eq '1' -and $s.profileOverrides.frameGen -eq 'Off' -and @($s.arms[0].schedule | Where-Object { $_.do -eq 'capture' }).Count -eq 2 -and
    @(& $keySet $s 'SubmitThreadPause')[0] -eq '1' -and @(& $keySet $s 'SubmitThreadPause' | Sort-Object -Unique).Count -eq 2 }
  $expect['k2trees'] = { param($s) (& $mk5 $s 20) -and $s.profileOverrides.frameGen -ne 'Off' -and $s.profileOverrides.neuralRendering -eq $true -and $s.mission -like '*census_f4_germany_f2.miz' -and
    $s.engineIniPre.D3D.TreesByLimit -eq '0' -and @(& $keySet $s 'BillboardVbSpread' | Sort-Object -Unique) -join ',' -eq '0,256' -and @(& $keySet $s 'BillboardPack' | Sort-Object -Unique) -join ',' -eq '0,272' }
  $expect['srvspan'] = { param($s) (& $mk5 $s 16) -and $s.profileOverrides.frameGen -eq 'Off' }
  # rev11 (review 10): cum_* need the arm's cheekyIni with the worker key (the rig applies 'cheekyini' steps only to the
  # flown Cheeky ini that cheekyIni sets up: without it the worker never switched, cum_* before rev10)
  # rev12 (review 11 #4): EVERY arm's cheekyIni holds the worker key at the plan's off value (plan5.json "keys", kind cheeky,
  # key DcsTransportWorker: one off value, never hard-coded); the readers take the start value from cheeky-ini-flown.ini
  $wOff = @($plan.keys.PSObject.Properties.Value | Where-Object { $_.kind -eq 'cheeky' -and $_.key -eq 'DcsTransportWorker' } | ForEach-Object { [string]$_.off } | Sort-Object -Unique)
  $ckIni = { param($s) $a = @($s.arms); $wOff.Count -eq 1 -and $a.Count -ge 1 -and
    -not @($a | Where-Object { $null -eq $_.cheekyIni -or @($_.cheekyIni.PSObject.Properties.Name) -notcontains 'DcsTransportWorker' -or [string]$_.cheekyIni.DcsTransportWorker -ne $wOff[0] }).Count }
  # cumv2 (2026-12-10, pre-registered): cum_* v2 (bpack, prefilter, worker; 24 x 45 s; SubmitThread=0, EmptySkip2=0 at start):
  # the rule in preflight-cum2.ps1 (Test-Cum2Keys, tested on the regenerated scenarios by test_preflight_cum2.ps1); the v1 rule
  # (16 blocks, SubmitThread=1) refused the v2 scenarios at 10:31 ("the scenario lacks its LIVE_PLAN key")
  . (Join-Path $Live "preflight-cum2.ps1")
  $expect["cum_ramp"] = { param($s) Test-Cum2Keys $s "*census_f4_germany_f2.miz" $wOff }
  $expect["cum_move"] = { param($s) Test-Cum2Keys $s "*census_germany_low.miz" $wOff }
  # cumheavy (2026-12-10, pre-registered): cum_heavy (bpack, prefilter; vbgate vg_cpu's scene, FG off, DLSS 5 off; A/A with the
  # set ON) -> preflight-cum2.ps1 Test-CumHeavyKeys on the heavy mission passed with -HeavyMission
  $expect["cum_heavy"] = { param($s) Test-CumHeavyKeys $s $HeavyMission }
  $expect['g13b'] = { param($s) (& $mk5 $s 4) -and [int]$s.profileOverrides.frameGenFactor -eq 2 -and $s.engineIniPre.Suite.GpuPassTiming -eq '1' }
}
if ($Block -eq 'block4') {
  # block 4 (live-ready 2026-12-08): stereo DLSS 5 old/new path + edgepark switches; Foveated SR scales; #34 module states
  $low = Join-Path $Main 'artifacts\gpu-review\live\missions\census_germany_low.miz'; $ramp = Join-Path $Main 'artifacts\gpu-review\live\missions\census_f4_germany_f2.miz'
  $onM = { param($s, $m) $all = @(@($s.mission) + @($s.arms | ForEach-Object { $_.mission }) | Where-Object { $_ } | Sort-Object -Unique); $all.Count -eq 1 -and $all[0] -eq $m }
  $stereo = { param($s, $fsr) $p = $s.profileOverrides; $p.quadViews -eq 'None' -and $p.frameGen -eq 'Off' -and [bool]$p.foveatedDlss -eq $fsr -and [bool]$p.neuralRendering -eq (-not $fsr) }
  $caps = { param($a) @($a.schedule | Where-Object { $_.do -eq 'capture' }).Count -eq 3 -and @($a.schedule | Where-Object { $_.do -eq 'shot' }).Count -eq 3 }
  # fable strategy audit 2026-12-09: DLSSPass ms for the cost: [Suite] GpuPassTiming=1 in the item and one suite step per window in every arm
  $passT = { param($s, $n) $s.engineIniPre.Suite.GpuPassTiming -eq '1' -and -not @($s.arms | Where-Object { @($_.schedule | Where-Object { $_.do -eq 'suite' }).Count -ne $n }).Count }
  $expect['stereonr'] = { param($s) $a = @($s.arms); $lv = (@($a[0].schedule | Where-Object { $_.do -eq 'engineini' -and $_.section -eq 'DLSS' } | ForEach-Object { $_.set.EdgeRepairLowLightLevel }) -join ',')
    (& $stereo $s $false) -and $s.profileOverrides.neuralBeforeUpscaling -eq $true -and $a.Count -eq 2 -and (@($a | ForEach-Object name) -join ',') -eq 'snr_new,snr_old' -and
    (@($a | ForEach-Object { $_.cheekyIni.PeripheralDlaa }) -join '') -eq '01' -and -not @($a | Where-Object { -not (& $caps $_) }).Count -and
    $lv -eq '100000,1000,100000,1000' -and $s.engineIniPre.DLSS.EdgeRepairParkAfter -eq '600' -and (& $onM $s $ramp) -and (& $passT $s 4) }
  $expect['fsr'] = { param($s) $a = @($s.arms); $sc_ = (@($a | ForEach-Object { "$($_.profileOverrides.foveatedDlssPeripheralScale)/$($_.profileOverrides.foveatedDlssCenterPreset)/$($_.profileOverrides.foveatedDlssPeripheryPreset)" }) -join ',')
    (& $stereo $s $true) -and $sc_ -eq '0.75/0/5,0.2/0/5,0.75/13/11,0.5/0/5' -and -not @($a | Where-Object { -not (& $caps $_) -or -not $_.cheekyIni }).Count -and (& $onM $s $low) -and (& $passT $s 6) }
  $light = Join-Path $Main 'artifacts\dual-camera-review\live\missions\qvbench_pf_hamburg_fl270.miz'
  $expect['issue34'] = { param($s) $a = @($s.arms); $p = $s.profileOverrides
    $mods = (@($a | ForEach-Object { "$([int][bool]$_.profileOverrides.engineOptimizations)$([int][bool]$_.profileOverrides.engineDevMode)/$($_.profileOverrides.renderedFpsCap)" }) -join ',')
    $etw = -not @($a | Where-Object { @($_.schedule | Where-Object { $_.do -eq 'sidescript' -and $_.script -like '*etwcap.ps1' -and $_.args.Profile -eq 'gpuqueue' }).Count -ne 2 }).Count
    $none = -not @($a | Where-Object { @($_.schedule | Where-Object { $_.do -in 'orbit', 'engineini', 'cheekyini', 'restart' }).Count }).Count
    $names4 = (@($a | ForEach-Object name) -join ',')
    -not $s.engineDevIni -and $s.clickFly -eq $true -and $p.frameGen -eq 'Off' -and $p.dlssImprovements -eq $false -and $p.fpsLimit -eq 'Custom' -and $p.headsetRefreshHz -eq 90 -and
    $p.quadViews -eq 'None' -and $names4 -eq 'i34_ni85_1,i34_ni300_1,i34_ni300_2,i34_ni85_2,i34_ao85_1,i34_ao85_2' -and -not @($a | Where-Object { $_.profileOverrides.engineDevPayloadPath }).Count -and
    $mods -eq '00/85,00/300,00/300,00/85,10/85,10/85' -and $etw -and $none -and (& $onM $s $light) }   # 2026-12-09: 2 x 2 module x cap at 90 Hz, ao85 ni85 ni300 ao300 | ao300 ni300 ni85 ao85, Developer mode off, stereo
  $onHeavy = @()
}
foreach ($it in $items) {
  $fp = Join-Path $Out (Split-Path $it.file -Leaf)
  if (-not (Test-Path -LiteralPath $fp)) { Row "scenario $($it.name)" 'FAIL' 'not generated'; continue }
  $s = Get-Content -LiteralPath $fp -Raw | ConvertFrom-Json
  if ($Block -in 'block3', 'block4', 'block5', 'factorial', 'smoke') {   # the user's rule for test flights, every scenario and every arm override
    $bad = @(@($s.profileOverrides) + @($s.arms | ForEach-Object { $_.profileOverrides } | Where-Object { $_ }) | Where-Object { $_.freeVram -ne $false -or $_.lowerMonitor -ne $false })
    Row "test flags of $($it.name)" $(if ($bad.Count) { 'FAIL' } else { 'OK' }) $(if ($bad.Count) { 'freeVram / lowerMonitor not false' } else { 'freeVram=false, lowerMonitor=false' })
  }
  if ($expect.ContainsKey($it.name)) { $ok = [bool](& $expect[$it.name] $s) -and ($it.name -notin $onHeavy -or [bool](& $expect['heavy'] $s)); Row "keys of $($it.name)" $(if ($ok) { 'OK' } else { 'FAIL' }) $(if (-not $ok) { "the scenario lacks its LIVE_PLAN key" + $(if ($it.name -in "cum_ramp", "cum_move") { ": " + ((Test-Cum2Keys $s $(if ($it.name -eq "cum_ramp") { "*census_f4_germany_f2.miz" } else { "*census_germany_low.miz" }) $wOff -Why) -join "; ") } elseif ($it.name -eq "cum_heavy") { ": " + ((Test-CumHeavyKeys $s $HeavyMission -Why) -join "; ") }) }) }
  # r9c (pilot 2026-12-09): the in-flight watchdog step in every arm (after the key rows, which read the generated schedule)
  if ($Block -eq 'smoke') { Row "watchdog of $($it.name)" 'INFO' 'none: the smoke start is itself the check (readout_smoke.py)' }
  else {
    $wdo = (& pwsh -NoProfile -File (Join-Path $Live 'add-watchdog.ps1') -Scenario $fp -Item $it.name -Block $Block -Live $Live -Repo $Repo 2>&1 | Out-String).Trim(); $wdc = $LASTEXITCODE
    Row "watchdog of $($it.name)" $(switch ($wdc) { 0 { 'OK' } 3 { 'WARN' } default { 'FAIL' } }) $wdo
  }
  $fg = @($it.arms | ForEach-Object { if ($_.fgMode) { $_.fgMode } else { 'rig default (foveated when FG is on)' } } | Sort-Object -Unique) -join ', '
  Row "item $($it.name)" 'INFO' "$($it.starts) start(s), ~$($it.minutes) min, FG $fg"
  $fly = @($s.flyOrder); $mins1 = [double]$it.minutes
  if ($Block -eq 'block4') {   # plan4 arms marked optional fly only with -WithOptional; clickFly goes to go-fgdiag's playlist
    # conditional arms (fsr_050, pilot 2026-12-09) fly only with their own switch, never with -WithOptional
    $fly = @($s.flyOrder | Where-Object { $nm = $_; $ar = @($it.arms | Where-Object { $_.name -eq $nm }) | Select-Object -First 1; if ($ar.conditional) { $WithFsr050 -and $nm -eq 'fsr_050' } else { $WithOptional -or -not $ar.optional } })
    if ($WithOptional -and $null -ne $it.minutesWithOptional) { $mins1 = [double]$it.minutesWithOptional }
    $it.minutes = $mins1; $it.starts = $fly.Count   # the estimate counts the arms that fly
    Row "arms of $($it.name)" 'INFO' "$($fly -join ', ')$(if (-not $WithOptional -and @($it.arms | Where-Object { $_.optional }).Count) { " (optional left out: $(@($it.arms | Where-Object { $_.optional } | ForEach-Object name) -join ', '); -WithOptional flies them)" })"
  }
  $pe = [ordered]@{ scenario = $fp; arms = ($fly -join ','); label = $s.name; minutes = $mins1 }   # rig audit I2: the plan's minutes per item
  if ($it.clickFly) { $pe.clickFly = $true }
  $pi += $pe
}
$mins = [Math]::Round(($items | Measure-Object -Property minutes -Sum).Sum + ($items.Count - 1) * 0.5 + 4)
$pl = Join-Path $Out 'playlist.json'
# rig audit I2: the plan's total goes to go-fgdiag, which states it in quiet.lock (refreshed at each item)
[IO.File]::WriteAllText($pl, ([ordered]@{ items = $pi; pauseSec = 60; readyMinSec = 15; keepGoing = $true; expectedMinutes = $mins } | ConvertTo-Json -Depth 6), (New-Object Text.UTF8Encoding($false)))
Row 'estimate' 'INFO' "$(($items | Measure-Object -Property starts -Sum).Sum) DCS starts, about $mins min (rig formula: flight + 270 s per start; ready check between items, 15-60 s)"

# ---- VRAM idle: ALL resident VRAM (verdict audit R14, 2026-12-08) ---------------------------------------------------
# The per-process census misses WSL's VM (vmmem / vmwp: ~21 GB at the 01:12 dry run while "others hold 1131 MB"), so the
# check counts the adapter's whole local residency and nvidia-smi's used memory, the larger of the two. WSL running
# (vmmem*, vmwp) or >= 1.5 GB not charged to a process: a real run shuts WSL down (wsl --shutdown, approved by the pilot
# for flights) and checks again; a dry run / -PreflightOnly only says so. Then over 8 GB resident (the rig's own VRAM gate,
# which now fails the arm instead of starting anyway) -> FAIL, naming who holds it.
$snap = Join-Path $Out 'vram-idle.jsonl'
$smi = Join-Path $env:WINDIR 'System32\nvidia-smi.exe'
function Get-VramIdle {
  $r = [ordered]@{ resident = -1; smi = -1; charged = 0; uncharged = 0; top = ''; vm = @(Get-Process vmmem, vmmemWSL, vmwp -ErrorAction SilentlyContinue | ForEach-Object ProcessName | Sort-Object -Unique) }
  try { $r.smi = [int]((& $smi --query-gpu=memory.used --format=csv,noheader,nounits 2>$null | Select-Object -First 1).Trim()) } catch { }
  if (Test-Path -LiteralPath $tools['vramsnap.exe']) {
    Remove-Item -LiteralPath $snap -ErrorAction SilentlyContinue
    & $tools['vramsnap.exe'] --once --min-mb 16 --out $snap 2>&1 | Out-Null
    try {
      $o = Get-Content -LiteralPath $snap -Raw | ConvertFrom-Json; $ad = $o.adapters | Sort-Object localLimit -Descending | Select-Object -First 1
      $by = @($ad.procs | Group-Object name | ForEach-Object { [pscustomobject]@{ name = $_.Name; mb = [Math]::Round((($_.Group | ForEach-Object { [double]$_.local.usage } | Measure-Object -Sum).Sum) / 1MB) } } | Sort-Object mb -Descending)
      $r.resident = [Math]::Round($ad.localResident / 1MB); $r.charged = [int](($by | Measure-Object mb -Sum).Sum); $r.uncharged = [Math]::Max(0, $r.resident - $r.charged)
      $r.top = ($by | Select-Object -First 5 | ForEach-Object { "$($_.name) $($_.mb)" }) -join ', '
    } catch { }
  }
  $r.total = [Math]::Max($r.resident, $r.smi)
  [pscustomobject]$r
}
$v = Get-VramIdle
if ($v.vm.Count -or $v.uncharged -ge 1536) {
  if ($DryRun -or $PreflightOnly) { Row 'WSL / VM' 'WARN' "$(if ($v.vm.Count) { "VM running ($($v.vm -join ', '))" } else { 'no VM process seen' }), $($v.uncharged) MB not charged to a process (WSL GPU or system): a real run does wsl --shutdown first" }
  else {
    & (Join-Path $env:WINDIR 'System32\wsl.exe') --shutdown 2>&1 | Out-Null
    $t0 = Get-Date; while ((Get-Process vmmem, vmmemWSL -ErrorAction SilentlyContinue) -and ((Get-Date) - $t0).TotalSeconds -lt 60) { Start-Sleep 2 }
    Start-Sleep 3; $before = $v.total; $v = Get-VramIdle
    Row 'WSL / VM' $(if ($v.vm.Count) { 'WARN' } else { 'OK' }) "wsl --shutdown: resident $before -> $($v.total) MB$(if ($v.vm.Count) { "; still running: $($v.vm -join ', ')" })"
  }
}
$hold = "resident $($v.resident) MB, nvidia-smi used $($v.smi) MB; per process $($v.charged) MB (top: $($v.top)); not charged to a process $($v.uncharged) MB$(if ($v.vm.Count) { " (VM: $($v.vm -join ', '))" })"
if ($v.total -lt 0) { Row 'VRAM idle' 'WARN' 'neither vramsnap nor nvidia-smi readable: the rig gate still checks before every start' }
elseif ($v.total -gt 8192) { Row 'VRAM idle' 'FAIL' "${hold}: over 8 GB held before DCS: close them (video, browser, WSL) - the rig would refuse every arm" }
else { Row 'VRAM idle' $(if ($v.charged -ge 1536) { 'WARN' } else { 'OK' }) $hold }
Row 'headset' 'INFO' 'awake recipe: headset on its stand facing the light, screen saver Off, Pimax Play running; the rig restarts the headset when the display sleeps'

$md = @("# Pre-flight $Block $stamp", '', "trial: $Trial", "repo: $Repo", '', '| check | state | detail |', '|---|---|---|') + $report + @('', "FAIL $fails, WARN $warns")
[IO.File]::WriteAllLines((Join-Path $Out 'preflight.md'), $md)
Write-Host "pre-flight: FAIL $fails, WARN $warns -> $(Join-Path $Out 'preflight.md')"
if ($PreflightOnly) { exit $(if ($fails) { 2 } else { 0 }) }
if ($fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL; -Force to fly anyway)'; exit 2 }

# ---- the flights --------------------------------------------------------------------------------------------------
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
$ra = @('-NoProfile', '-File', (Join-Path $Live 'readout-block1.ps1'), '-Run', $round.FullName, '-Block', $Block, '-Repo', $Repo, '-Export')
if (('heavy' -in $names -or $Block -in 'block2', 'block3', 'block5', 'factorial') -and -not $heavyDefault) { $ra += @('-HeavyMission', $HeavyMission) }
if ($Block -eq 'block4' -and $WithOptional) { $ra += '-WithOptional' }
if ($Block1Run) { $ra += @('-Block1Run', $Block1Run) }
if ($Block2Run) { $ra += @('-Block2Run', $Block2Run) }
if ($ScoutRun -and $Block -eq 'block3') { $ra += @('-ScoutRun', $ScoutRun) }    # rev15: a2slots' model check (readout_block3 --scout-run)
& pwsh @ra
$rx = $LASTEXITCODE
if ($Block -eq 'smoke') { exit $(if ($rc) { $rc } else { $rx }) }   # r9c: SMOKE FAIL (2) stops the session (run-session.ps1)
# r9c: a read-out's own exit (e.g. readout_factorial 2 = not VALID, a watchdog INVALID) is a verdict, not a runner failure: the
# session goes on with the next item / part. Only the rig's exit (no round folder 3, machine not restored 4) stops it.
if ($rx) { Write-Host "read-out exit $rx (a verdict, see the read-out; the session goes on)" }
exit $rc
