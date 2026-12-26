#Requires -Version 7
# night-1226.ps1 (2026-12-26): the test flights before 0.8.2-preview, one command. Built from night-1223.ps1 (its checks of the PC, one lock for the whole night, one second try, receipts), nothing new flies the rig.
#   close082   BLOCKS THE RELEASE. One start: does the cleaned-up package do what beta 3 does (readout_close082.py)
#   dlss5      only with -Only: the DLSS 5 key off and on again with pictures, one short start (what close082 judged wrongly in round 20261226-0800)
#   fg2x       AH-64D, foveated 2X at the graphics card's limit: images refused as busy (S1), focus views without Far depth in head turns (F3); mended behind beta 3 (readout_ah082.py)
#   native4    AH-64D with Pimax's own Quad Views and 2X: which eye's data the right focus image takes (BFE-1, BFE-2), by the log and by pictures of generated images (readout_ah082.py)
#   fsr        Foveated Super Resolution alone, one mission restart: runs on the package's own Cheeky since 0.8.2, and the finished mission's private DLSS memory is given back (readout_ah082.py)
#   strip      the new option against the black strip, on and off in one start; only when strip082.json names its key (fly-r12-strip082.ps1)
#   ab082      final engine module against beta 3's in one start: did the clean-up cost frame time (readout_ab082.py)
#   cascade    [D3D] EmptyItemSkipCascade: is its GO also one of the frame time; decides whether the app switches it on (night-1226-cascade.json)
# Left out: e1 (terrain arrays as tiled resources). Its count works again (cons/fix-e1-count), but no result of it changes what is done. A clean count gives no GO: DCS uploads every slice whole while it loads and the write
# watch had 805,104 gaps in one start (20261224-0539), so the lever, as written, would give every tile its memory. A tile without a seen write only confirms the NO-GO. At stake: 460-473 MB for owners of ATMOS-X (1 of 24
# support packages), 129-175 MB on stock maps, less on Caucasus; no frame time.
# What ends the night: close082 FAIL (the package has to change; what else would fly would be flown again). A FAIL only in the exit, the module's change or its picture is flown once more without the change (9 min), to know
# whether the package or the change is at fault; is the package sound then, the night goes on without ab082, which needs the change. The other parts end nothing. A part ends its own start as soon as it has its answer.
# It does not start, and says why, while DCS, DCS Control, Unreal, a game, Tobii GameHub or a TeamViewer session runs, the pilot's flag is there or the screen is locked. It closes no program of anyone.
# The lock: Enter-QuietLock writes quiet.lock.pending, then quiet.lock; the other session on this PC stops its work on the graphics card for either. Then it waits until the card and the compilers are idle, at most 5 min,
# else it gives the lock back and stops. The lock goes at the end, also after an error.
#   pwsh -NoProfile -File night-1226.ps1 [-Package <folder>] [-Commit <sha prefix>] [-Reference <beta 3 folder>] [-Only a,b | -From a] [-StopAt HH:mm] [-Acknowledge]
#        | -List (parts, minutes, what is ready; starts nothing) | -DryRun (pre-flights and the rig's dry run) | -RestoreOnly (after a crash of this script)
# Summary night-1226-<time>.md, log beside it. Exit 0 every part done, 1 a part open, 2 stopped, 3 not started, 4 close082 FAIL.
param([Alias('Trial')][string]$Package = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\view-fixes\artifacts\release\DcsControl-0.8.2-preview-win-x64', [string]$Commit = '',
  [string]$Reference = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\view-fixes\artifacts\release\DcsControl-0.8.2-beta3-win-x64', [string]$Only = '', [string]$From = '', [string]$StopAt = '',
  [switch]$Acknowledge, [switch]$List, [switch]$DryRun, [switch]$RestoreOnly, [int]$IdleSec = 300, [string]$TestSmi = '')   # -TestSmi: a file with the card's figures instead (tests of the wait)
$ErrorActionPreference = 'Stop'; Set-Location $PSScriptRoot
. (Join-Path $PSScriptRoot 'candidate.ps1'); . (Join-Path $PSScriptRoot 'night-lib.ps1')
$Live = $PSScriptRoot; $Main = 'E:\Storage\Code Projects\DCSControl'; $Lane = Join-Path $Main 'artifacts\.lane'; $Lock = Join-Path $Lane 'quiet.lock'; $Runs = Join-Path $Main 'artifacts\motion-study\fg-diag\runs'
$Dry = $List -or $DryRun; $begun = Get-Date; $stamp = "$($begun.ToString('yyyyMMdd-HHmmss'))$(if ($List) { '-list' } elseif ($DryRun) { '-dry' })"; $Sum = Join-Path $Live "night-1226-$stamp.md"; $Log = Join-Path $Live "night-1226-$stamp.log"
$Head = Join-Path $Live 'night-headset.json'; $Rec = Join-Path $Live 'night-1226-asfound.json'
$env:DCSC_DISTURBERS = 'TobiiGameHub,TeamViewer_Desktop,UnrealEditor,UnrealEditor-Cmd'
$notes = [Collections.Generic.List[string]]::new(); $rows = [ordered]@{}; $script:over = ''; $script:swapBad = ''
function Say([string]$m) { $x = "$(Get-Date -Format 'HH:mm:ss') $m"; if (-not $List) { $x | Out-File -LiteralPath $Log -Append -Encoding utf8 }; Write-Host $x }
function Save([string]$State) {
  if ($List) { return }
  $o = @("# Flights before 0.8.2: $State", '', "Package $Package, commit $Commit, against $Reference. Begun $($begun.ToString('yyyy-MM-dd HH:mm')), this page $(Get-Date -Format 'HH:mm').", '', '| part | blocks the release | flown | minutes (planned) | result |', '|---|---|---|---|---|')
  foreach ($k in $rows.Keys) { $r = $rows[$k]; $o += "| $k | $($r.blocks) | $($r.flown) | $($r.min) ($($r.plan)) | $(([string]$r.text) -replace '\|', '/' -replace '\r?\n', ' ') |" }
  if ($notes.Count) { $o += @('') + @($notes | ForEach-Object { "- $_" }) }
  [IO.File]::WriteAllLines($Sum, [string[]]$o, [Text.UTF8Encoding]::new($false))
}
# --- the PC as it was: the rig puts back the profile, the module and the headset's round after every round; this is what is left to the night: two files of DCS's own settings, the headset, the lock
$Files = @('options.lua', 'autoexec.cfg' | ForEach-Object { Join-Path $env:USERPROFILE "Saved Games\DCS\Config\$_" })
function Save-Found {
  $dir = Join-Path $Live "night-1226-asfound-$stamp"; New-Item -ItemType Directory -Force $dir | Out-Null
  $f = @(foreach ($p in $Files) { if (Test-Path -LiteralPath $p) { $c = Join-Path $dir (Split-Path $p -Leaf); Copy-Item -LiteralPath $p -Destination $c; [ordered]@{ file = $p; copy = $c; sha = (Get-FileHash -LiteralPath $c -Algorithm SHA256).Hash } } })
  [IO.File]::WriteAllText($Rec, (ConvertTo-Json @($f)), [Text.UTF8Encoding]::new($false))
}
function Restore-Found {   # DCS must be closed: it writes its options at its end
  if (Get-Process DCS -ErrorAction SilentlyContinue) { $notes.Add("ATTENTION: DCS still runs: close it, then -RestoreOnly ($Rec)"); return }
  if (Test-Path -LiteralPath $Rec) {
    $ok = $true
    foreach ($x in @(Get-Content -LiteralPath $Rec -Raw | ConvertFrom-Json)) {
      $n = Split-Path $x.file -Leaf; $now = $(if (Test-Path -LiteralPath $x.file) { (Get-FileHash -LiteralPath $x.file -Algorithm SHA256).Hash } else { '' })
      if ($now -eq $x.sha) { $notes.Add("${n}: as at the start"); continue }
      if ((Get-FileHash -LiteralPath $x.copy -Algorithm SHA256).Hash -ne $x.sha) { $ok = $false; $notes.Add("ATTENTION: ${n} changed and its copy $($x.copy) is not the one that was made: not touched"); continue }
      $d = $(if ($now) { @(Compare-Object (Get-Content -LiteralPath $x.copy) (Get-Content -LiteralPath $x.file) | Where-Object SideIndicator -eq '=>' | Select-Object -First 5 | ForEach-Object { ([string]$_.InputObject).Trim() }) -join ' / ' })
      Copy-Item -LiteralPath $x.copy -Destination $x.file -Force; $notes.Add("${n}: put back$(if ($d) { "; the flights had left: $d" })")
    }
    if ($ok) { Remove-Item -LiteralPath $Rec -Force }
  }
  if (Test-Path -LiteralPath $Head) { $o = @(& pwsh -NoProfile -NonInteractive -File (Join-Path $PSScriptRoot 'headset-back.ps1') -File $Head *>&1 | ForEach-Object { "$_" }); $notes.Add("$(if ($LASTEXITCODE) { 'ATTENTION: ' })$($o[-1])") } else { $notes.Add('the headset: nothing to put back') }
}
if ($RestoreOnly) { Restore-Found; $notes | ForEach-Object { Say $_ }; exit $(if (@($notes -match '^ATTENTION').Count) { 1 } else { 0 }) }

# --- the package
if (-not (Test-Path -LiteralPath (Join-Path $Package 'release-manifest.json'))) { Say "not started: no package at $Package (-Package <folder with release-manifest.json>)"; exit 3 }
if (-not $Commit) { $Commit = ([string](Get-Content -LiteralPath (Join-Path $Package 'release-manifest.json') -Raw | ConvertFrom-Json).commit).Substring(0, 8) }
$Pay = Join-Path $Package 'files\components\dcsqvcull\DcsQvCullPayload.dll'
Say "package $Package, commit $Commit"
$refc = $(try { ([string](Get-Content -LiteralPath (Join-Path $Reference 'release-manifest.json') -Raw | ConvertFrom-Json).commit).Substring(0, 8) } catch { '' }); if (-not $refc) { Say "not started: no reference package at $Reference"; exit 3 }
$StripKey = Join-Path $Live 'strip082.json'
# min: from the pre-flights' own count. ready: '' or what is missing (then it is left out unless named by -Only, where it is refused)
$Parts = [ordered]@{
  close082 = @{ file = 'fly-r12-close082.ps1'; item = 'close082'; min = 14.6; blocks = 'yes'; more = @('-Reference', $Reference); ready = '' }
  dlss5    = @{ file = 'fly-r12-close082.ps1'; item = 'close082'; min = 6.2; blocks = 'yes'; more = @('-NrOnly', '-Reference', $Reference); ready = $(if ($Only -match 'dlss5') { '' } else { 'only when asked: close082 has it too' }) }
  fg2x     = @{ file = 'fly-r12-ah082.ps1'; item = 'fg2x'; min = 5.6; blocks = 'no'; more = @('-Kind', 'fg2x'); ready = '' }
  native4  = @{ file = 'fly-r12-ah082.ps1'; item = 'native4'; min = 5.4; blocks = 'no'; more = @('-Kind', 'native4'); ready = '' }
  fsr      = @{ file = 'fly-r12-ah082.ps1'; item = 'fsr'; min = 7.0; blocks = 'no'; more = @('-Kind', 'fsr'); ready = '' }
  strip    = @{ file = 'fly-r12-strip082.ps1'; item = 'strip082'; min = 7.8; blocks = 'only its option'; more = @(); ready = $(if (Test-Path -LiteralPath $StripKey) { '' } else { "no strip082.json: the option does not exist yet (its form: head of fly-r12-strip082.ps1)" }) }
  ab082    = @{ file = 'fly-r12-ab082.ps1'; item = 'ab082'; min = 14.5; blocks = 'no'; more = @('-Reference', $Reference); ready = '' }
  cascade  = @{ file = 'fly-r12-levers.ps1'; item = 'levers-heavy-cascade'; min = 12.5; blocks = 'no'; more = @('-Scene', 'heavy', '-Tag', 'cascade', '-List', (Join-Path $PSScriptRoot 'night-1226-cascade.json')); ready = '' }
}
$names = @($Parts.Keys)
$pick = { param([string]$L) $o = @($L -split ',' | ForEach-Object Trim | Where-Object { $_ }); $x = @($o | Where-Object { $_ -notin $names }); if ($x.Count) { Say "not started: no part $($x -join ', ') ($($names -join ' '))"; exit 3 }; $o }
if ($Only -and $From) { Say 'not started: -Only or -From, not both'; exit 3 }
$want = $(if ($Only) { $o = @(& $pick $Only); @($names | Where-Object { $_ -in $o }) } elseif ($From) { $f = @(& $pick $From)[0]; $names[[array]::IndexOf($names, $f)..($names.Count - 1)] } else { $names })
foreach ($p in $want) { $rows[$p] = [pscustomobject]@{ blocks = $Parts[$p].blocks; plan = $Parts[$p].min; min = ''; flown = 'no'; done = $false; text = $(if ($Parts[$p].ready) { "NOT READY: $($Parts[$p].ready)" } else { 'NOT FLOWN: not reached' }) } }
$fly = @($want | Where-Object { -not $Parts[$_].ready })
$Stop = Get-StopTime $StopAt
function Show-Plan {
  $t = Get-Date; Say ('  {0,-10} {1,6}  {2,-16} {3}' -f 'part', 'min', 'blocks release', '')
  foreach ($p in $want) { $q = $Parts[$p]; $m = [double]$rows[$p].plan; if ($q.ready) { Say ('  {0,-10} {1,6:0.0}  {2,-16} NOT READY: {3}' -f $p, $m, $q.blocks, $q.ready) } else { $t = $t.AddMinutes($m); Say ('  {0,-10} {1,6:0.0}  {2,-16} over at {3}' -f $p, $m, $q.blocks, $t.ToString('HH:mm')) } }
  Say "  $([Math]::Round((@($fly | ForEach-Object { [double]$rows[$_].plan }) | Measure-Object -Sum).Sum)) min in the air and on the ground; ab082 takes 24 instead of 14.5 when four pairs leave it open; a second try only when DCS did not reach the cockpit"
}
function Get-InTheWay {
  Get-NotReady $Lane $Runs
  foreach ($n in @(Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -match '^(UnrealEditor|UE4Editor|UE5Editor|CrashReportClientEditor)' } | ForEach-Object ProcessName | Sort-Object -Unique)) { "$n is running: Unreal is open" }
  foreach ($g in @(Get-Games)) { "$g is running" }
}
# The graphics card and the compilers idle: '' or what still works. Only looks. $Max: per cent; between the parts the headset stays awake and its runtime draws a little.
$Smi = Join-Path $env:WINDIR 'System32\nvidia-smi.exe'
function Wait-Idle([int]$Sec, [int]$Max) {
  $end = (Get-Date).AddSeconds($Sec); $quiet = 0; $said = $false; $w = ''
  while ($true) {
    $u = [int]("$(if ($TestSmi) { Get-Content -LiteralPath $TestSmi -TotalCount 1 } else { & $Smi --query-gpu=utilization.gpu --format=csv,noheader,nounits 2>$null | Select-Object -First 1 })" -replace '\D')
    $c = @(Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -match '^(cl|link|fxc|dxc|ninja|cmake|ctest|MSBuild|cargo|rustc|test_main|xrfg.*|DcsQvCullTests.*|DcsVr\.Tests)$' } | Where-Object { $was = $_.CPU; Start-Sleep -Milliseconds 400; $_.Refresh(); -not $_.HasExited -and $_.CPU -gt $was } | ForEach-Object ProcessName | Sort-Object -Unique)   # suspended ones (the other session's) do not count
    $w = @($(if ($u -gt $Max) { "the graphics card is at $u %" }) + $(if ($c.Count) { "$($c -join ', ') run(s)" }) | Where-Object { $_ }) -join '; '
    if ($w) { $quiet = 0; if (-not $said) { $said = $true; Say "    waits, at most $([int]($Sec / 60)) min: $w" } } else { $quiet++; if ($quiet -ge 5) { return '' } }
    if ((Get-Date) -ge $end) {
      if (-not $w) { $w = "the graphics card was not idle for 10 s on end" }
      $who = $(if (-not $TestSmi) { @(& $Smi --query-compute-apps=process_name --format=csv,noheader 2>$null | ForEach-Object { Split-Path $_ -Leaf } | Where-Object { $_ -match '\.exe$' } | Sort-Object -Unique | Select-Object -First 8) -join ', ' })
      return "$w after $Sec s$(if ($who) { " (on the card: $who)" })"
    }
    Start-Sleep 2
  }
}
function Get-Rounds([datetime]$Since) { @(Get-ChildItem -LiteralPath $Runs -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{8}-\d{4}(-\d+)?$' -and $_.CreationTime -ge $Since.AddSeconds(-1) } | Sort-Object CreationTime) }
function Test-Cockpit($Rounds) { foreach ($r in $Rounds) { foreach ($f in @(Get-ChildItem -Path (Join-Path $r.FullName 'rig\*\marks.tsv') -File -ErrorAction SilentlyContinue)) { if (@(Get-Content -LiteralPath $f.FullName).Count -gt 1) { return $true } } }; $false }
function Get-Unfinished($Rounds) { foreach ($r in $Rounds) { if ((Test-Path -LiteralPath (Join-Path $r.FullName 'as-found.json')) -and -not (Select-String -LiteralPath (Join-Path $r.FullName 'steps-agent.log') -SimpleMatch 'FINISH DONE' -Quiet -ErrorAction SilentlyContinue)) { return $r.Name } }; '' }
function Get-Why($Rounds, $Lines) {   # the rig's or the pre-flight's own words
  foreach ($r in $Rounds) { foreach ($f in @(Get-ChildItem -Path (Join-Path $r.FullName 'rig\*\run.json') -File -ErrorAction SilentlyContinue)) { try { $j = Get-Content -LiteralPath $f.FullName -Raw | ConvertFrom-Json; if ($j.error) { return [string]$j.error } } catch { } }
    $m = @(Select-String -LiteralPath (Join-Path $r.FullName 'steps-agent.log') -Pattern 'not flying.*|not taken: .*|round FAILED: .*' -ErrorAction SilentlyContinue); if ($m.Count) { return $m[-1].Matches[0].Value } }
  $x = @($Lines | Where-Object { $_ -match '^FAIL |not flying' } | Select-Object -First 4); $(if ($x.Count) { $x -join '; ' } else { [string]($Lines | Where-Object { $_ } | Select-Object -Last 1) })
}
# Says in the log when the start is in the cockpit, from the round's own steps.log (the rig does not print it): 2 to 3 min after the start; after 5 min without it, that it is not.
function Start-FlyWatch([datetime]$Since, [string]$Name) {
  Start-ThreadJob -ArgumentList $Since, $Name, $Runs, $Log -ScriptBlock {
    param($Since, $Name, $Runs, $Log)
    $put = { param($m) $x = "$(Get-Date -Format 'HH:mm:ss')     $m"; for ($i = 0; $i -lt 5; $i++) { try { [IO.File]::AppendAllText($Log, "$x`r`n"); break } catch { Start-Sleep -Milliseconds 200 } }; [Console]::WriteLine($x) }
    $late = $false
    while (((Get-Date) - $Since).TotalMinutes -lt 12) {
      foreach ($d in @(Get-ChildItem -LiteralPath $Runs -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{8}-\d{4}(-\d+)?$' -and $_.CreationTime -ge $Since.AddSeconds(-1) })) {
        $m = @(Select-String -LiteralPath (Join-Path $d.FullName 'rig\steps.log') -CaseSensitive -Pattern ' awake: .* fps \(FLY.*' -ErrorAction SilentlyContinue)
        if ($m.Count) { & $put "${Name} FLIES after $([int]((Get-Date) - $Since).TotalSeconds) s:$($m[0].Matches[0].Value) (round $($d.Name))"; return }
      }
      if (-not $late -and ((Get-Date) - $Since).TotalMinutes -gt 5) { $late = $true; & $put "ATTENTION: ${Name} is not in the cockpit after 5 min" }
      Start-Sleep 3
    }
  }
}
function Invoke-Part([string]$P, [int]$Try = 1, [string[]]$Extra = @(), [string]$Row = $P) {
  $q = $Parts[$P]; $r = $rows[$Row]
  if ($Stop -and (Get-Date).AddMinutes($r.plan) -gt $Stop) { $r.text = "NOT FLOWN: over at $((Get-Date).AddMinutes($r.plan).ToString('HH:mm')), after -StopAt $($Stop.ToString('HH:mm'))"; Say "=== $Row $($r.text)"; return }
  $t0 = Get-Date; Say "=== $Row $(if ($Dry) { 'dry' } else { "START, over at about $($t0.AddMinutes($r.plan).ToString('HH:mm'))" })$(if ($Try -gt 1) { ', second and last try' })"; $lines = [Collections.Generic.List[string]]::new()
  $a = @('-NoProfile', '-NonInteractive', '-File', (Join-Path $Live $q.file), '-Trial', $Package, '-Commit', $Commit) + $q.more + $Extra + $(if ($DryRun) { '-DryRun' })
  $watch = $(if (-not $Dry) { Start-FlyWatch $t0 $Row })
  try { & pwsh @a *>&1 | ForEach-Object { $s = "$_"; $lines.Add($s); $s | Out-File -LiteralPath (Join-Path $Live "night-1226-$stamp-$Row.log") -Append -Encoding utf8
    if ($s -match '^(VERDICT|FAIL|pre-flight|round:|LEVER NOT|driver stalls|STARTS WITH)|watchdog (ABORT|OK)|EARLY (ABORT|OK)|runner dry run|length from') { Say "    $($s.Substring(0, [Math]::Min(300, $s.Length)))" } }
    $c = $LASTEXITCODE
  } finally { if ($watch) { Stop-Job $watch -ErrorAction SilentlyContinue; Remove-Job $watch -Force -ErrorAction SilentlyContinue } }
  $est = @($lines | Where-Object { $_ -match 'length from start to end: about ([\d.,]+) min' }); if ($est.Count -and $est[-1] -match 'about ([\d.,]+) min') { $r.plan = [double]::Parse($Matches[1].Replace(',', '.'), [Globalization.CultureInfo]::InvariantCulture) }
  if ($Dry) { $r.done = -not $c; $r.text = $(if ($c) { "exit ${c}: $(Get-Why @() $lines)" } else { 'dry run clean' }); return }
  $rounds = @(Get-Rounds $t0); $min = [Math]::Round(((Get-Date) - $t0).TotalMinutes, 1); $r.min = $(if ($Try -gt 1) { "$($r.min) + $min" } else { "$min" })
  $j = Get-Receipt $Live $q.item $t0 (Get-Candidate $Package); $v = [string]$j.verdict; $in = Test-Cockpit $rounds
  $r.flown = $(if ($in) { 'yes' } else { 'no' }); $r.done = $in -and -not $c -and $v -and $v -notmatch '^(NO DATA|NO READ-OUT|INVALID|OPEN)'
  $r.text = $(if ($in) { "$(if ($v) { $v } else { 'NO VERDICT' })$(if ($c) { " (exit ${c}: $(Get-Why $rounds $lines))" })" } else { "NOT FLOWN: the start did not reach the cockpit (exit ${c}): $(Get-Why $rounds $lines)" }) + $(if ($rounds.Count) { "; round $($rounds[-1].Name)" })
  Say "    $($r.text)"
  foreach ($d in $rounds) { foreach ($f in @(Get-ChildItem -Path (Join-Path $d.FullName 'readout-*.md') -File -ErrorAction SilentlyContinue)) { $notes.Add("${Row}: $($f.FullName)") } }
  $script:lastRound = $(if ($rounds.Count) { $rounds[-1].FullName } else { '' })
  $u = Get-Unfinished $rounds; if ($u) { $script:over = "round $u did not put the PC back (no FINISH DONE): validation-08\tools\finish.ps1 -RunRoot $(Join-Path $Runs $u) first"; return }
  $end = (Get-Date).AddSeconds(90); while ((Get-Process DCS -ErrorAction SilentlyContinue) -and (Get-Date) -lt $end) { Start-Sleep 1 }
  if (Get-Process DCS -ErrorAction SilentlyContinue) { $script:over = "DCS still runs after $Row"; return }
  $now = Get-Date; $e = @(Get-BadEvents $script:since | Where-Object { $_ }); foreach ($x in $e) { $notes.Add("${Row}: $x"); Say "    $x" }; $script:since = $now
  if (@($e | Where-Object { $_ -notmatch '^\S+ driver event, ' }).Count) { $script:over = "a blue screen or a restart without a shutdown after $Row"; return }
  if (-not $in -and $Try -eq 1 -and $c -ne 2 -and (Get-Why $rounds $lines) -notmatch '^CRASH') { Say "    $Row never reached the cockpit: once more"; Invoke-Part $P 2 $Extra $Row }   # exit 2: refused by its own pre-flight
}
# What close082 says about the rest of the night
function Step-AfterClose {
  if ($rows['close082'].flown -ne 'yes') { $script:over = 'close082 did not fly: nothing else is worth flying before it does'; return }
  $R = $(try { (Get-Content -LiteralPath (Join-Path $script:lastRound 'readout-close082.json') -Raw | ConvertFrom-Json).rows } catch { $null })
  if (-not $R) { $script:over = 'close082 has no read-out'; return }
  $bad = @($R.PSObject.Properties | Where-Object { $_.Value[0] -eq 'FAIL' } | ForEach-Object Name)
  foreach ($x in @($R.PSObject.Properties | Where-Object { $_.Value[0] -ne 'PASS' })) { $notes.Add("close082, $($x.Name): $($x.Value[0]), $($x.Value[1])") }
  if ('told' -in $bad) { $notes.Add('close082, told: beta 3 has this fault too, so it does not end the night: the mend of OLP-1/2 is not in the package or does not hold') }
  $bad = @($bad | Where-Object { $_ -ne 'told' })
  if (-not $bad.Count) { return }
  if (@($bad | Where-Object { $_ -notin 'crash', 'reload', 'picture' }).Count) { $script:failed = $true; $script:over = "close082 FAIL ($($bad -join ', ')): the package has to change first"; return }
  $script:swapBad = "close082: $($bad -join ', ') FAIL behind the module's change"
  if ('crash' -notin $bad) { $notes.Add("$script:swapBad: look at close082-payload.png of the round; the package's own rows are not touched by it"); return }
  Say "    only $($bad -join ', '): once more without changing the module, to know whose fault it is"
  $rows.Insert(1, 'noswap', [pscustomobject]@{ blocks = 'yes'; plan = 10.2; min = ''; flown = 'no'; done = $false; text = 'NOT FLOWN: not reached' })
  Invoke-Part 'close082' 1 @('-NoSwap') 'noswap'; if ($script:over) { return }
  $R = $(try { (Get-Content -LiteralPath (Join-Path $script:lastRound 'readout-close082.json') -Raw | ConvertFrom-Json).rows } catch { $null })
  if (-not $R -or $R.crash[0] -ne 'PASS') { $script:failed = $true; $script:over = 'close082 FAIL, also without changing the module: the package has to change first'; return }
  $notes.Add("the package itself flies and ends cleanly; the change of the module under DCS does not. Users never change it that way")
}

$no = @($(Test-Package $Package $Commit) | Where-Object { $_ }) + @($(Test-Package $Reference $refc) | Where-Object { $_ }) + @(Get-InTheWay)
if (-not $fly.Count) { Show-Plan; Say 'not started: nothing of that is ready'; exit 3 }
if (Test-Path -LiteralPath $Rec) { $no += "an earlier night was cut off: -RestoreOnly first ($Rec)" }
if ($Dry) { foreach ($x in $no) { Say "a start now would be refused: $x"; $notes.Add("a start now would be refused: $x") } }
else {
  if ($no.Count) { foreach ($x in $no) { Say "not started: $x"; $notes.Add($x) }; Save 'NOT STARTED'; exit 3 }
  if (-not (Start-KeepAwake)) { Say 'not started: Windows refused to keep the PC awake'; exit 3 }
  $script:since = $(if ($Acknowledge) { Get-Date } else { Get-EventLook $Live }); $e = @(Get-BadEvents $script:since | Where-Object { $_ -and $_ -notmatch '^\S+ driver event, ' })
  if ($e.Count) { foreach ($x in $e) { Say "    $x" }; Say 'not started: a blue screen or a restart without a shutdown since the last look; look at it, then -Acknowledge'; exit 3 }
}
Say "=== NIGHT $(if ($List) { 'LIST ONLY' } elseif ($DryRun) { 'DRY RUN' } else { 'START' }): $($fly -join ', ')"
Show-Plan
if ($List) { exit 0 }
if ($DryRun) {
  foreach ($p in $fly) { Invoke-Part $p }; Say '=== the plan with the pre-flights'' own minutes'; Show-Plan; Save 'dry run'
  foreach ($p in $fly) { Say ('{0,-10} {1}' -f $p, $rows[$p].text) }; Say "Summary: $Sum"; exit $(if (@($fly | Where-Object { -not $rows[$_].done }).Count) { 1 } else { 0 })
}
$held = $false; $code = 2; $script:failed = $false; $total = [int](@($fly | ForEach-Object { [double]$rows[$_].plan }) | Measure-Object -Sum).Sum; $env:DCSC_HEADSET_FILE = $Head; $env:DCSC_LOCK_OWNER = 'night'
try {
  try { (Get-Process -Id $PID).PriorityClass = 'Normal' } catch { }   # DCS inherits it
  . (Join-Path $Main 'scripts\quiet-lock.ps1'); Save 'waiting for the lane'
  $held = Enter-QuietLock -What 'flights before 0.8.2' -Owner 'night' -ExpectedMinutes ($total + 25) -TimeoutSec 900 -LockPath $Lock
  if (-not $held) { throw 'the lock is already held under the name "night"' }
  $w = Wait-Idle $IdleSec 15; if ($w) { $script:over = "the PC is not idle: $w. Nothing was flown, nothing was closed" }
  if (-not $script:over) { Save-Found }
  foreach ($p in $fly) {
    if ($script:over) { break }
    if ($p -eq 'ab082' -and $script:swapBad) { $rows[$p].text = "NOT FLOWN: it needs the change of the module under DCS ($script:swapBad)"; Say "=== $p $($rows[$p].text)"; continue }
    $end = (Get-Date).AddSeconds(300); $said = $false; while (($w = @(Get-InTheWay)).Count -and (Get-Date) -lt $end) { if (-not $said) { $said = $true; Say "    waits: $($w -join '; ')" }; Start-Sleep 10 }
    if ($w.Count) { $script:over = "the PC is in use: $($w -join '; ')"; break }
    if (-not (Test-Path -LiteralPath $Lock)) { $script:over = 'the quiet lock is gone'; break }
    if ($p -ne $fly[0]) { $w = Wait-Idle 120 25; if ($w) { $script:over = "the PC is not idle before ${p}: $w"; break } }
    Invoke-Part $p; if ($script:over) { break }
    if ($p -eq 'close082') { Step-AfterClose }
    Save "running, after $p"
  }
  $code = $(if ($script:failed) { 4 } elseif ($script:over) { 2 } elseif (@($fly | Where-Object { -not $rows[$_].done }).Count) { 1 } else { 0 })
} catch { $script:over = "an error: $($_.Exception.Message)"; Say "ERROR $_ at $($_.ScriptStackTrace)"; $code = 2 }
finally {
  try { Restore-Found } catch { $notes.Add("ATTENTION: putting back broke off: $($_.Exception.Message); -RestoreOnly") }
  if ($held -and (Test-Path -LiteralPath $Lock)) { if (-not (Exit-QuietLock -Owner 'night' -LockPath $Lock)) { $notes.Add("ATTENTION: $Lock is not ours any more") } }
  $env:DCSC_HEADSET_FILE = $null; $env:DCSC_LOCK_OWNER = $null
  foreach ($n in $notes) { if ($n -match '^ATTENTION') { Say $n } }
  Save "$(if ($script:over) { "STOPPED: $($script:over)" } elseif ($code) { 'ended, not every part has a result' } else { 'ended, every part done' })"
}
if ($script:over) { Say "STOPPED: $($script:over)" }
foreach ($p in $rows.Keys) { Say ('{0,-10} {1}' -f $p, $rows[$p].text) }
Say "=== NIGHT OVER, exit $code. Summary: $Sum"
exit $code
