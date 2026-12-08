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
param([Parameter(Mandatory)][string]$Trial, [ValidateSet('block1', 'night', 'block2', 'block3')][string]$Block = 'block1',
  [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ', [string]$HeavyMission, [string]$Only,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force, [string]$Block1Run, [string]$Block2Run)
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$Main = 'E:\Storage\Code Projects\DCSControl'
$FgDiag = Join-Path $Main 'artifacts\motion-study\fg-diag'
$Lane = Join-Path $Main 'artifacts\.lane'
$fallback = Join-Path $Main '.claude\worktrees\f7-live-prep'
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$Out = Join-Path $Live "filled-$Block-$stamp$(if ($DryRun) { '-dry' })"
New-Item -ItemType Directory -Force $Out | Out-Null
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
$planName = @{ block2 = 'plan2.json'; block3 = 'plan3.json' }[$Block]; if (-not $planName) { $planName = 'plan.json' }
$plan = Get-Content -LiteralPath (Join-Path $Live $planName) -Raw | ConvertFrom-Json
$bp = $plan.blocks.$Block; if (-not $bp) { throw "$planName has no block '$Block' (run $(@{ block2 = 'gen-block2.ps1'; block3 = 'gen-block3.ps1' }[$Block] ?? 'gen-block1.ps1'))" }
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
    emptyskip2 = 'EmptySkip2'; vbpin = 'BillboardPinAtCreation'; trim2 = 'TrimAfterFlySec' }
  'cheeky'                                        = @{ a1worker = 'DcsTransportWorker'; a1live = @('DcsTransportWorker', 'DCS Control live reload') }    # the Cheeky variant the item's profile deploys (Get-CheekyFiles)
}
$keyRow = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$names = @($items | ForEach-Object { $_.name })
# rig audit 2026-12-08 M8: the Cheeky DLLs the item's profile actually deploys, as the app picks them (ControlService.cs:
# components\cheeky-focus when UsesQuadFocus = (foveatedDlss or neuralRendering) and quadViews QuadViewsFoveated and
# quadFocusAdapter, else components\cheeky; none when Cheeky is off). Profile = the pilot's draft (the rig flies the
# backup of it) + the item's scenario and arm profileOverrides. -> @{ variant; files; why }
function Get-CheekyFiles([string]$ItemName) {
  $draft = Get-Content -LiteralPath (Join-Path $env:LOCALAPPDATA 'DcsControl\draft.json') -Raw -ErrorAction SilentlyContinue | ConvertFrom-Json
  if (-not $draft) { return @{ variant = $null; files = @(); why = 'no draft.json: the pilot profile is unknown' } }
  $it = $items | Where-Object { $_.name -eq $ItemName } | Select-Object -First 1
  $sp = $(if ($it -and $it.file) { Join-Path $Live $it.file }); $sc = $(if ($sp -and (Test-Path -LiteralPath $sp)) { Get-Content -LiteralPath $sp -Raw | ConvertFrom-Json })
  $vars = @(foreach ($arm in @($(if ($sc -and @($sc.arms).Count) { $sc.arms } else { @($null) }))) {
    $p = $draft.profile | ConvertTo-Json -Depth 8 | ConvertFrom-Json
    foreach ($set in @($(if ($sc) { $sc.profileOverrides }), $(if ($arm) { $arm.profileOverrides }))) { if ($set) { foreach ($q in $set.PSObject.Properties) { $p | Add-Member -NotePropertyName $q.Name -NotePropertyValue $q.Value -Force } } }
    $uses = [bool]$p.foveatedDlss -or [bool]$p.neuralRendering
    if (-not $uses) { 'none' } elseif ([string]$p.quadViews -eq 'QuadViewsFoveated' -and [bool]$p.quadFocusAdapter) { 'cheeky-focus' } else { 'cheeky' }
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
$trialCommit = $(if ($m) { [string]$m.commit })
foreach ($it in @($items | Where-Object { @($_.requires | Where-Object { $_ }).Count })) {
  foreach ($rq in @($it.requires | Where-Object { $_ })) {
    if (-not $trialCommit) { Row "fix $($rq.commit) in the trial ($($it.name))" $fixRow 'the trial manifest has no commit: cannot tell'; continue }
    $o = & git -C $Repo merge-base --is-ancestor $rq.commit $trialCommit 2>&1 | Out-String; $gc = $LASTEXITCODE
    $st = $(if ($gc -eq 0) { 'OK' } else { $fixRow })
    $why = $(switch ($gc) { 0 { "ancestor of the trial's $($trialCommit.Substring(0, 8))" } 1 { "NOT an ancestor of the trial's $($trialCommit.Substring(0, 8)): the trial lacks the fix" } default { "git could not tell ($($o.Trim())) in $Repo" } })
    Row "fix $($rq.commit) in the trial ($($it.name))" $st "$($rq.what): $why"
    if ($rq.string) {
      $fl = $(if ($rq.dll -eq 'cheeky') { @((Get-CheekyFiles $it.name).files) } else { $dp = Join-Path $comp ([string]$rq.dll); if (Test-Path -LiteralPath $dp) { @($dp) } else { @() } })
      $hit = @($fl | Where-Object { Has-String ([IO.File]::ReadAllBytes($_)) ([string]$rq.string) } | ForEach-Object { $_.Substring($comp.Length + 1) })
      Row "fixed-build string ($($it.name))" $(if ($hit.Count) { 'OK' } else { $fixRow }) $(if ($hit.Count) { "'$($rq.string)' in $($hit -join ', ')" } elseif (-not $fl.Count) { "no DLL for '$($rq.dll)' in the trial" } else { "'$($rq.string)' not in $($rq.dll) ($($fl.Count) DLLs): the deployed build lacks the fix" })
    }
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

# ---- fill the placeholders ----------------------------------------------------------------------------------------
$eng = Join-Path $Live 'engine'; New-Item -ItemType Directory -Force (Join-Path $eng 'payload') | Out-Null
$payload = Join-Path $eng 'payload\DcsQvCullPayload.dll'; $engIni = Join-Path $eng 'DcsQvCull.ini'
if (Test-Path -LiteralPath $payloadSrc) { Copy-Item -LiteralPath $payloadSrc -Destination $payload -Force }
$j = { param($s) ($s | ConvertTo-Json).Trim('"') }    # JSON-escaped path (backslashes doubled)
$map = [ordered]@{ '@@PAYLOAD@@' = (& $j $payload); '@@ENGINE_INI@@' = (& $j $engIni); '@@REPO@@' = (& $j $Repo); '@@HEAVY_MISSION@@' = (& $j $HeavyMission) }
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
  $expect['vbpin'] = { param($s) (& $vb2 $s) -and -not @($s.arms | Where-Object { @($_.schedule | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ vbrt ' }).Count -ne 16 }).Count }
  $a2k = { param($s, $fcWant, $order) $a = @($s.arms); $fc = (@($a | ForEach-Object { "$($_.ofxr.free_cadence)$($_.ofxr.free_cadence_slots)" }) -join ',')
    $fc -eq $fcWant -and $s.ofxr.frame_contract -eq '1' -and $s.ofxr.adaptive_cadence -eq '1' -and $s.engineIniPre.Contract.Enable -eq '1' -and
    [int]$s.profileOverrides.frameGenFactor -eq 0 -and $s.profileOverrides.frameGenAdaptiveCadence -eq $true -and (@($s.flyOrder) -join ',') -eq $order -and (& $onM $s $low) }
  $expect['a2slots'] = { param($s) & $a2k $s '10,11,00,00,11,10' 'a2_a1,a2_b1,a2_c1,a2_c2,a2_b2,a2_a2' }   # claims audit: A B C C B A
  $expect['a2c'] = { param($s) & $a2k $s '00' 'a2_c' }
  $expect['a1worker'] = { param($s) $a = @($s.arms); $a.Count -eq 2 -and (@($a | ForEach-Object { $_.cheekyIni.DcsTransportWorker }) -join '') -eq '10' -and
    -not @($a | Where-Object { @($_.schedule | Where-Object { $_.do -eq 'restart' }).Count -ne 1 }).Count }
  $expect['a1live'] = { param($s) $a = @($s.arms); $sch = @($a[0].schedule); $vals = (@($sch | Where-Object { $_.do -eq 'cheekyini' } | ForEach-Object { $_.set.DcsTransportWorker }) -join '')
    $a.Count -eq 1 -and $a[0].cheekyIni.DcsTransportWorker -eq '0' -and $vals -eq '011001100110' -and @($sch | Where-Object { $_.do -eq 'mark' -and $_.label -match '^block \d+ a1live (on|off)$' }).Count -eq 12 }
  $fd1 = $expect['fardepth']
  $expect['fardepth'] = { param($s) (& $fd1 $s) -and @($s.arms[0].schedule | Where-Object { $_.do -eq 'capture' }).Count -eq 3 -and @($s.arms[0].schedule | Where-Object { $_.do -eq 'shot' }).Count -eq 3 -and (& $onM $s $low) }
  $expect['trim2'] = { param($s) $a = @($s.arms); $a.Count -eq 2 -and $a[0].engineIniPre.Dev.TrimAfterFlySec -eq '0' -and [int]$a[1].engineIniPre.Dev.TrimAfterFlySec -ge 150 -and
    [int]$a[1].seconds -ge [int]$a[1].engineIniPre.Dev.TrimAfterFlySec + 20 -and $s.engineIniPre.Log.VramIntervalSec -eq '10' -and (& $onM $s $ramp) }
  $expect['exitcheck'] = { param($s) $a = @($s.arms); $a.Count -eq 3 -and (@($a | ForEach-Object name) -join ',') -eq 'exit_1,exit_2,exit_3' -and -not @($a | Where-Object { @($_.schedule | Where-Object { $_.do -in 'engineini', 'cheekyini', 'copyini', 'restart' }).Count }).Count -and (& $onM $s $ramp) }   # claims audit: 3 starts
  $onHeavy = @('vbpin', 'emptyskip2', 'a1worker', 'a1live')
}
foreach ($it in $items) {
  $fp = Join-Path $Out (Split-Path $it.file -Leaf)
  if (-not (Test-Path -LiteralPath $fp)) { Row "scenario $($it.name)" 'FAIL' 'not generated'; continue }
  $s = Get-Content -LiteralPath $fp -Raw | ConvertFrom-Json
  if ($Block -eq 'block3') {   # the user's rule for test flights, every scenario and every arm override
    $bad = @(@($s.profileOverrides) + @($s.arms | ForEach-Object { $_.profileOverrides } | Where-Object { $_ }) | Where-Object { $_.freeVram -ne $false -or $_.lowerMonitor -ne $false })
    Row "test flags of $($it.name)" $(if ($bad.Count) { 'FAIL' } else { 'OK' }) $(if ($bad.Count) { 'freeVram / lowerMonitor not false' } else { 'freeVram=false, lowerMonitor=false' })
  }
  if ($expect.ContainsKey($it.name)) { $ok = [bool](& $expect[$it.name] $s) -and ($it.name -notin $onHeavy -or [bool](& $expect['heavy'] $s)); Row "keys of $($it.name)" $(if ($ok) { 'OK' } else { 'FAIL' }) $(if (-not $ok) { 'the scenario lacks its LIVE_PLAN key' }) }
  $fg = @($it.arms | ForEach-Object { if ($_.fgMode) { $_.fgMode } else { 'rig default (foveated when FG is on)' } } | Sort-Object -Unique) -join ', '
  Row "item $($it.name)" 'INFO' "$($it.starts) start(s), ~$($it.minutes) min, FG $fg"
  $pi += [ordered]@{ scenario = $fp; arms = (@($s.flyOrder) -join ','); label = $s.name; minutes = [double]$it.minutes }   # rig audit I2: the plan's minutes per item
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
$before = @(Get-ChildItem (Join-Path $FgDiag 'runs') -Directory -ErrorAction SilentlyContinue | ForEach-Object Name)
$ga = @('-NoProfile', '-File', (Join-Path $FgDiag 'go-fgdiag.ps1'), '-Cli', $cli, '-Playlist', $pl)
if ($DryRun) { $ga += '-DryRun' }
Write-Host "pwsh $($ga -join ' ')"
& pwsh @ga
$rc = $LASTEXITCODE
$round = Get-ChildItem (Join-Path $FgDiag 'runs') -Directory | Where-Object { $_.Name -notin $before -and $_.Name -match '^\d{8}-\d{4}' } | Sort-Object Name -Descending | Select-Object -First 1
if (-not $round) { Write-Host "the rig made no round folder (exit $rc)"; exit $(if ($rc) { $rc } else { 3 }) }
Write-Host "round: $($round.FullName) (rig exit $rc)"
Copy-Item -LiteralPath (Join-Path $Out 'preflight.md') -Destination $round.FullName -Force
if ($DryRun) { Write-Host 'dry run: no read-out (nothing flown)'; exit $rc }
$ra = @('-NoProfile', '-File', (Join-Path $Live 'readout-block1.ps1'), '-Run', $round.FullName, '-Block', $Block, '-Repo', $Repo, '-Export')
if (('heavy' -in $names -or $Block -in 'block2', 'block3') -and -not $heavyDefault) { $ra += @('-HeavyMission', $HeavyMission) }
if ($Block1Run) { $ra += @('-Block1Run', $Block1Run) }
if ($Block2Run) { $ra += @('-Block2Run', $Block2Run) }
& pwsh @ra
exit $(if ($rc) { $rc } else { $LASTEXITCODE })
