#Requires -Version 7
# night-1223.ps1 (2026-12-23): tonight's two phases, one command each; from night-1222b.ps1 (its rules for the PC's state, the lock, second tries and clean-up are unchanged).
#   -Phase 1   closes 0.8: levers-low (EmptyItemSkip in flight), ccull (the compute cull as it ships), joint08, fso80 (GitHub #80 and K1). Package: the newest package-<commit> of integ/0.8.
#   -Phase 2   research: four benches with DCS closed, then the flights by value. Package: research-2026-12-22\night\package (package.ps1 there).
# A start that freezes at DCS's first frames (2026-12-22, 20:24): freeze-watch.ps1 dumps it, then the control package 38db8dab flies the same scene once (PC-FREE-080 step 0). The control
# freezes too: the PC's state, the night ends, restart the PC and give the same command. It flies: our package once more; a second freeze ends the night, the fault is between the packages.
# It does not start, and says why, while DCS, DCS Control, Unreal, a game, Tobii GameHub or a TeamViewer session runs, the pilot's flag is there, the screen is locked or a driver event or
# blue screen is new (-Acknowledge: looked at). It never closes a program of the pilot. Between the parts it looks again: something of that kind for 5 minutes ends it.
# Part l1 moves Razer and SimHaptic by CPU sets for its own length and puts them back; -L1Admin lets its mover run elevated, without it SimHaptic stays where it is.
#   pwsh -NoProfile -File night-1223.ps1 -Phase 1|2 [-Commit <sha prefix of package-<commit>>] [-Trial <package>] [-Only a,b] [-StopAt HH:mm] [-Acknowledge]
#        | -ListOnly (pre-flights and minutes) | -DryRun (the rig's dry run) | -RestoreOnly (what a crash may have left)
# Summary: night-1223-<time>.md, log beside it. Exit 0 every part done, 1 a part open, 2 stopped by the PC's state, 3 not started.
param([ValidateSet(0, 1, 2)][int]$Phase = 0, [string]$Trial = '', [string]$Commit = '', [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\integ-080',
  [string]$Only = '', [string]$StopAt = '', [switch]$Acknowledge, [switch]$ListOnly, [switch]$DryRun, [switch]$RestoreOnly, [switch]$L1Admin, [string]$L1Record = '',
  [string]$Live = $PSScriptRoot, [string]$Lane = 'E:\Storage\Code Projects\DCSControl\artifacts\.lane', [string]$Runs = 'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs',
  [string]$TestReady = '', [string]$TestEvents = '', [string]$DcsName = 'DCS', [int]$WaitClearSec = 300, [int]$DcsWaitSec = 90)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'candidate.ps1'); . (Join-Path $PSScriptRoot 'night-lib.ps1'); . (Join-Path $PSScriptRoot 'autoexec-line.ps1'); . (Join-Path $PSScriptRoot 'fso-tick.ps1'); . (Join-Path $PSScriptRoot 'l1-cpusets.ps1')
$Dry = $ListOnly -or $DryRun
$stamp = "$(Get-Date -Format 'yyyyMMdd-HHmmss')$(if ($ListOnly) { '-list' } elseif ($DryRun) { '-dry' })"; $Sum = Join-Path $Live "night-1223-$stamp.md"; $Log = Join-Path $Live "night-1223-$stamp.log"
$AxRecord = Join-Path $Live 'autoexec-night.json'; $Head = Join-Path $Live 'night-headset.json'; $FsoRecord = Join-Path $Live 'fso-night.json'; if (-not $L1Record) { $L1Record = Join-Path $Live 'l1-cpusets.json' }
function Say([string]$m) { $x = "$(Get-Date -Format 'HH:mm:ss') $m"; $x | Out-File -LiteralPath $Log -Append -Encoding utf8; Write-Host $x }
$notes = [Collections.Generic.List[string]]::new(); $rows = [ordered]@{}; $begun = Get-Date
function Save([string]$State) {
  $o = @("# Night of 2026-12-23, phase ${Phase}: $State", '', "Package $Trial, commit $Commit. Begun $($begun.ToString('yyyy-MM-dd HH:mm')), this page $(Get-Date -Format 'HH:mm').", '', '| part | flown | minutes (planned) | result |', '|---|---|---|---|')
  foreach ($k in $rows.Keys) { $r = $rows[$k]; $o += "| $k | $($r.flown) | $($r.min) ($($r.plan)) | $(([string]$r.text) -replace '\|', '/' -replace '\r?\n', ' ') |" }
  if ($notes.Count) { $o += @('') + @($notes | ForEach-Object { "- $_" }) }
  [IO.File]::WriteAllLines($Sum, [string[]]$o, [Text.UTF8Encoding]::new($false))
}
# Without the right to write one of them (SimHaptic, moved by the elevated mover) and with -L1Admin: once more, elevated.
function Restore-L1All {
  $x = Restore-L1 $L1Record; if ($x.ok -or -not $L1Admin -or $x.text -notmatch 'no right to write') { return $x }
  try { $p = Start-Process pwsh -Verb RunAs -WindowStyle Hidden -PassThru -Wait -ArgumentList '-NoProfile', '-NonInteractive', '-Command', "`". '$PSScriptRoot\l1-cpusets.ps1'; exit [int](-not (Restore-L1 '$L1Record').ok)`""; if (-not $p.ExitCode) { return @{ ok = $true; text = 'CPU sets (L1): RESTORED, by the elevated try' } } } catch { }
  Restore-L1 $L1Record
}
# --- what a crash of an earlier start may have left, before anything else
function Repair {
  $script:fso = Restore-Fso $FsoRecord; if (-not $script:fso.ok -or $script:fso.text -notmatch 'nothing to put back') { Say $script:fso.text; $notes.Add($script:fso.text) }
  $script:ax = Restore-Ax $AxRecord; if (-not $script:ax.ok -or $script:ax.text -notmatch 'nothing to put back') { Say $script:ax.text; $notes.Add($script:ax.text) }
  $script:l1 = Restore-L1All; if (-not $script:l1.ok -or $script:l1.text -notmatch 'nothing to put back') { Say $script:l1.text; $notes.Add($script:l1.text) }
}
if ($Dry) { if (Test-Path -LiteralPath $AxRecord) { Say "a change of autoexec.cfg is still open ($AxRecord): -RestoreOnly puts it back" }; if (Test-Path -LiteralPath $FsoRecord) { Say "the fullscreen tick is still changed ($FsoRecord): -RestoreOnly puts it back" }; if (Test-Path -LiteralPath $L1Record) { Say "CPU sets of L1 are still changed ($L1Record): -RestoreOnly puts them back" } } else { Repair }
if ($RestoreOnly) { Say "restore only: $($script:ax.text); $($script:fso.text); $($script:l1.text)"; exit $(if ($script:ax.ok -and $script:fso.ok -and $script:l1.ok) { 0 } else { 1 }) }
if (-not $Phase) { Say 'not started: -Phase 1 or -Phase 2'; exit 3 }
$Art = Split-Path -Parent $Lane; $Main = Split-Path -Parent $Art; $Plan = Join-Path $Art 'levers-plan-2026-12-21'; $Res = Join-Path $Art 'research-2026-12-22'; $Night = Join-Path $Res 'night'
function Get-In([string]$Dir) { @(Get-ChildItem -LiteralPath $Dir -Directory -ErrorAction SilentlyContinue | Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'release-manifest.json') } | ForEach-Object FullName)[0] }
if (-not $Trial) {
  if ($Phase -eq 2) { $Trial = Get-In (Join-Path $Night 'package') }
  elseif ($Commit) { $Trial = Get-In (Join-Path $Plan "package-$Commit") }
  else {   # the newest package that is on integ/0.8 and holds K1 (463de518)
    foreach ($d in @(Get-ChildItem -LiteralPath $Plan -Directory -Filter 'package-*' | Sort-Object LastWriteTime -Descending)) { $c = $d.Name.Substring(8); & git -C $Main merge-base --is-ancestor 463de518 $c 2>$null; if ($LASTEXITCODE) { continue }; & git -C $Main merge-base --is-ancestor $c integ/0.8 2>$null; if (-not $LASTEXITCODE) { $Trial = Get-In $d.FullName; break } }
  }
}
if (-not $Trial) { Say "not started: no package for phase $Phase yet$(if ($Phase -eq 2) { ': night\package.ps1 builds it' } else { ' (package-<commit> of integ/0.8 at 463de518 or later)' })"; exit 3 }
if (-not $Commit) { $Commit = ([string](Get-Content -LiteralPath (Join-Path $Trial 'release-manifest.json') -Raw | ConvertFrom-Json).commit).Substring(0, 8) }
Say "package $Trial, commit $Commit"
$ControlDir = Get-In (Join-Path $Plan 'package-38db8dab'); $FreezeDir = Join-Path $Plan 'stall-1222'
$Stop = Get-StopTime $StopAt; $Pay = Join-Path $Trial 'files\components\dcsqvcull\DcsQvCullPayload.dll'

# --- the parts. min: the pre-flight's own estimate; item: the receipt's name; limit: a bench, its time limit
$L = @{ file = 'fly-r12-levers.ps1' }
$Parts = if ($Phase -eq 1) { [ordered]@{
  'levers-low' = @{ file = $L.file; item = 'levers-low'; min = 13; more = @('-Scene', 'low', '-List', (Join-Path $PSScriptRoot 'night-1222-items3.json')) }
  ccull = @{ file = $L.file; item = 'levers-glass-ccull'; min = 17.8; more = @('-Scene', 'glass', '-Tag', 'ccull', '-List', (Join-Path $PSScriptRoot 'night-1223-ccull.json')) }
  joint08 = @{ file = 'fly-r12-joint08.ps1'; item = 'joint08'; min = 11; more = @() }
  fso80 = @{ file = 'fly-r12-fso80.ps1'; item = 'fso80'; min = 8; more = @() }
  flightpark = @{ file = 'fly-r12-flightpark.ps1'; item = 'flightpark'; min = 27; more = @() }   # EmptyItemSkipFlight 0 against 1, parked and slow, and a stop; needs the 0.8 package with the upload fix (behind bcdc96dc)
} } else { [ordered]@{
  # 2026-12-23: what only counts, and what later parts need, first (to rtcorea); then by expected gain
  guard = @{ file = ''; item = ''; min = 2; limit = 5; more = @() }
  cascade = @{ file = ''; item = ''; min = 9; limit = 12; more = @() }
  counts = @{ file = 'fly-r12-f1.ps1'; item = 'f1'; min = 28; more = @() }
  march = @{ file = ''; item = ''; min = 2; limit = 5; more = @() }
  stereo = @{ file = ''; item = ''; min = 3; limit = 8; more = @() }
  park = @{ file = (Join-Path $Res 'D\flight\fly-r12-park.ps1'); item = 'park'; min = 9.5; pay = (Join-Path $Night 'park-payload\DcsQvCullPayload.dll'); more = @('-Payload', (Join-Path $Night 'park-payload\DcsQvCullPayload.dll')) }   # branch D's counter is not in the night build
  rtcorea = @{ file = 'fly-r12-rtcore.ps1'; item = 'rtcorea'; min = 22; more = @('-Tail', 'a', '-MenuStart', '-RiderOnly') }
  # 2026-12-23, the short research flights (day-1223.ps1 flies them in this order); each script's header has its rule and the scatter behind its seconds. min: with the measured 3.3 min a start
  parts = @{ file = 'fly-r12-parts.ps1'; item = 'partsheavy'; min = 22.5; more = @('-Scene', 'heavy') }   # start A: third class, cascade part, cheaper look; K4 rides along
  hooksa1 = @{ file = $L.file; item = 'levers-heavy-hooks'; min = 15.5; more = @('-Scene', 'heavy', '-Tag', 'hooks', '-MenuStart', '-Riders', '-List', (Join-Path $PSScriptRoot 'night-1223-hooks.json')) }   # start B: HookLean, then A1 and H3
  ringj3 = @{ file = 'fly-r12-ringmem.ps1'; item = 'ringmemj3'; min = 13; more = @('-What', 'j3') }
  memcount = @{ file = 'fly-r12-memcount.ps1'; item = 'memcount'; min = 10; more = @() }
  treemaps = @{ file = 'fly-r12-treemaps.ps1'; item = 'treemaps'; min = 16; more = @() }
  treemaps1 = @{ file = 'fly-r12-treemaps.ps1'; item = 'treemaps'; min = 13; more = @('-OneStart') }   # only after close080 has flown the mission change
  partsvert = @{ file = 'fly-r12-parts.ps1'; item = 'partsvert'; min = 13; more = @('-Scene', 'heavy', '-VertOnly') }   # 2026-12-24: the third class alone, again with 3056f500
  viewnight = @{ file = 'fly-r12-viewfix.ps1'; item = 'viewfix'; min = 8; pay = (Join-Path $Art 'research-2026-12-24\FLIGHTS\package-b\files\components\dcsqvcull\DcsQvCullPayload.dll'); more = @('-NightOnly', '-Payload', (Join-Path $Art 'research-2026-12-24\FLIGHTS\package-b\files\components\dcsqvcull\DcsQvCullPayload.dll')) }   # stars and lamps again with b14ef9be
  partslow = @{ file = 'fly-r12-parts.ps1'; item = 'partslow'; min = 9.5; more = @('-Scene', 'low') }
  water10 = @{ file = 'fly-r12-water.ps1'; item = 'water'; min = 14; more = @('-Pairs', '10', '-NoMap') }   # reserve
  focus = @{ file = $L.file; item = 'levers-glass-focus'; min = 13; more = @('-Scene', 'glass', '-Tag', 'focus', '-List', (Join-Path $PSScriptRoot 'night-1223-focus.json')) }   # reserve
  ringj7 = @{ file = 'fly-r12-ringmem.ps1'; item = 'ringmemj7'; min = 13; more = @('-What', 'j7') }   # reserve
  rtcoreb = @{ file = 'fly-r12-rtcore.ps1'; item = 'rtcoreb'; min = 19; more = @('-Tail', 'b', '-MenuStart', '-Inflate') }
  vertskip = @{ file = 'fly-r12-vertskip.ps1'; item = 'vertskip'; min = 35; more = @('-What', 'vert') }
  f1proof = @{ file = ''; item = ''; min = 9; limit = 20; more = @() }
  water = @{ file = 'fly-r12-water.ps1'; item = 'water'; min = 17; more = @() }   # SkipHiddenWater 0 against 3, GPU limited, no water in view: can it be on by default again?
  l1 = @{ file = 'fly-r12-l1.ps1'; item = 'l1'; min = 15; more = @('-MenuStart') + $(if ($L1Admin) { '-Admin' }) }
  fgfence = @{ file = 'fly-r12-fgfence.ps1'; item = 'fgfence'; min = 30; more = @('-Starts', '4') }
  fgfence2 = @{ file = 'fly-r12-fgfence2.ps1'; item = 'fgfence2'; min = 38; more = @() }   # J1 confirmed: refused pairs and repeated slots, 0 1 1 0; Auto, 2X and 3X in each start
  close080 = @{ file = 'fly-r12-close080.ps1'; item = 'close080'; min = 12; more = @() }   # the one closing flight of 0.8 on its final package; replaces soak080, fgfence2 and visor79 for 0.8
  visor79 = @{ file = 'fly-r12-visor79.ps1'; item = 'visor79'; min = 30; more = @() }   # GitHub #79: the tinted visor with the old and the fixed engine, without Quad Views, and an AH-64D's symbols; both engines in visor79\
  visor = @{ file = 'fly-r12-close080.ps1'; item = 'close080'; min = 6; more = @('-Part', 'visor') }   # 2026-12-24: #79's fix, pictures
  ah64 = @{ file = 'fly-r12-close080.ps1'; item = 'close080'; min = 6; more = @('-Part', 'ah64') }
  arc = @{ file = 'fly-r12-arc.ps1'; item = 'arc'; min = 16.5; more = @() }   # the way ahead in a lasting turn (e408b92a)
  arcfree = @{ file = 'fly-r12-arc.ps1'; item = 'arcfree'; min = 15; more = @('-Free') }   # 2026-12-24: that turn without a cap alone, lever off and on over the same circles, four pairs
  ewflight = @{ file = 'fly-r12-emptyway.ps1'; item = 'ewflight'; min = 22; more = @() }   # 2026-12-24: EmptyItemSkip in flight mode: the same straight line off and on without a cap, then straight, turn, straight
  ewspeed = @{ file = 'fly-r12-emptyspeed.ps1'; item = 'ewspeed'; min = 17; more = @() }   # 2026-12-24: up to which speed the lever pays
  ewpark = @{ file = 'fly-r12-emptypark.ps1'; item = 'ewpark'; min = 12; more = @() }   # 2026-12-24: does it pay parked, does it rest at 60 m/s
  vrsceil = @{ file = 'fly-r12-vrsceil.ps1'; item = 'vrsceil'; min = 10.6; pay = (Join-Path $Art 'research-2026-12-24\FLIGHTS\package-vrs\files\components\dcsqvcull\DcsQvCullPayload.dll'); more = @('-Payload', (Join-Path $Art 'research-2026-12-24\FLIGHTS\package-vrs\files\components\dcsqvcull\DcsQvCullPayload.dll')) }
  viewfix = @{ file = 'fly-r12-viewfix.ps1'; item = 'viewfix'; min = 14; pay = (Join-Path $Art 'research-2026-12-24\FLIGHTS\package-views\files\components\dcsqvcull\DcsQvCullPayload.dll'); more = @('-Payload', (Join-Path $Art 'research-2026-12-24\FLIGHTS\package-views\files\components\dcsqvcull\DcsQvCullPayload.dll')) }   # 2 starts: stars, lamps, far ground, sun glare off and on, pictures
  plainstereo = @{ file = 'fly-r12-plainstereo.ps1'; item = 'plainstereo'; min = 41; more = @() }   # 2 starts, 4 when open; writes pixel_density in options.lua and puts it back
  leanskip = @{ file = 'fly-r12-vertskip.ps1'; item = 'leanskip'; min = 16; more = @('-What', 'lean') }
  s1 = @{ file = $L.file; item = 'levers-heavy-s1'; min = 19.5; more = @('-Scene', 'heavy', '-Tag', 's1', '-MenuStart', '-Inflate', '-List', (Join-Path $PSScriptRoot 'night-1223-heavy.json')) }
  rtcorec = @{ file = 'fly-r12-rtcore.ps1'; item = 'rtcorec'; min = 18; more = @('-Tail', 'c', '-MenuStart') }
  i9 = @{ file = $L.file; item = 'levers-glass-i9'; min = 28.3; more = @('-Scene', 'glass', '-Tag', 'i9', '-List', (Join-Path $PSScriptRoot 'night-1223-glass.json')) }
} }
$want = @($Parts.Keys); if ($Only) { $want = @($Only -split ',' | ForEach-Object Trim | Where-Object { $_ }) }
$bad = @($want | Where-Object { $_ -notin $Parts.Keys }); if ($bad.Count) { Say "not started: no part $($bad -join ', ') (there are $($Parts.Keys -join ', '))"; exit 3 }
foreach ($p in $Parts.Keys) { $rows[$p] = @{ flown = 'no'; min = '-'; plan = $Parts[$p].min; text = $(if ($p -in $want) { 'NOT FLOWN: not reached' } else { 'NOT FLOWN: left out by -Only' }); done = $false } }

# The plan: minutes per part and added up; with -StopAt the line behind which a part would end too late (a shorter one below it still flies when it fits).
function Show-Plan([string]$Head) {
  Say "$Head"; Say ('  {0,-13} {1,6} {2,8}  {3}' -f 'part', 'min', 'in all', 'over at'); $t = Get-Date; $all = 0.0; $cut = $false
  foreach ($p in $want) {
    $m = [double]$rows[$p].plan; $fits = -not $Stop -or $t.AddMinutes($m) -le $Stop; $all += $m
    if (-not $fits -and -not $cut) { $cut = $true; Say "  ------------- -StopAt $($Stop.ToString('HH:mm')) cuts here" }
    if ($fits) { $t = $t.AddMinutes($m) }
    Say ('  {0,-13} {1,6:0.0} {2,8:0}  {3}' -f $p, $m, $all, $(if (-not $fits) { "cut" } elseif ($cut) { "$($t.ToString('HH:mm')), still fits" } else { $t.ToString('HH:mm') }))
  }
  Say "  $([Math]::Round($all)) min in all ($([int][Math]::Floor($all / 60)) h $([int]($all % 60)) min), without second tries$(if (-not $Stop) { '; no -StopAt: nothing is cut' })"
}
function Get-InTheWay {   # one line each; looks only
  Get-NotReady $Lane $Runs $TestReady
  if (-not $TestReady) {
    foreach ($n in @(Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -match '^(UnrealEditor|UE4Editor|UE5Editor|CrashReportClientEditor)' } | ForEach-Object ProcessName | Sort-Object -Unique)) { "$n is running: Unreal is open" }
    foreach ($g in @(Get-Games)) { "$g is running" }
  }
}
function Get-PcStop([string]$When) {   # '' = go on
  $end = (Get-Date).AddSeconds($DcsWaitSec); while ((Get-Process $DcsName -ErrorAction SilentlyContinue) -and (Get-Date) -lt $end) { Start-Sleep -Milliseconds 500 }
  if (Get-Process $DcsName -ErrorAction SilentlyContinue) { return "DCS still runs $When" }
  $now = Get-Date
  try { $e = @(Get-BadEvents $script:since $TestEvents | Where-Object { $_ }); $cut = Get-PowerCut $script:since $TestEvents } catch { return "the event log cannot be read $When ($($_.Exception.Message))" }
  foreach ($x in $e) { $notes.Add($x); Say "    $x" }
  $e = @($e | Where-Object { $_ -notmatch '^\S+ driver event, ' })   # the pilot, 2026-12-24: the graphics card's own events stop no queue any more; they are only noted above
  if ($e.Count) { return "$($e.Count) blue screen(s) or restart(s) without a shutdown $When" }
  if ($cut) { $notes.Add($cut); Say "    $cut" }
  Set-EventLook $Live $now; $script:since = $now; ''
}
function Get-Rounds([datetime]$Since) { @(Get-ChildItem -LiteralPath $Runs -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{8}-\d{4}(-\d+)?$' -and $_.CreationTime -ge $Since.AddSeconds(-1) } | Sort-Object CreationTime) }
# Did any start of these rounds reach the cockpit? The rig writes its first mark only behind DCS's own word that the mission runs.
function Test-Cockpit($Rounds) { foreach ($r in $Rounds) { foreach ($f in @(Get-ChildItem -Path (Join-Path $r.FullName 'rig\*\marks.tsv') -File -ErrorAction SilentlyContinue)) { if (@(Get-Content -LiteralPath $f.FullName).Count -gt 1) { return $true } } }; $false }
function Get-Unfinished($Rounds) { foreach ($r in $Rounds) { if ((Test-Path -LiteralPath (Join-Path $r.FullName 'as-found.json')) -and -not (Select-String -LiteralPath (Join-Path $r.FullName 'steps-agent.log') -SimpleMatch 'FINISH DONE' -Quiet -ErrorAction SilentlyContinue)) { return $r.Name } }; '' }
function Get-Why($Rounds, $Lines) {   # the rig's or the pre-flight's own words
  foreach ($r in $Rounds) { foreach ($f in @(Get-ChildItem -Path (Join-Path $r.FullName 'rig\*\run.json') -File -ErrorAction SilentlyContinue)) { try { $j = Get-Content -LiteralPath $f.FullName -Raw | ConvertFrom-Json; if ($j.error) { return [string]$j.error } } catch { } }
    $m = @(Select-String -LiteralPath (Join-Path $r.FullName 'steps-agent.log') -Pattern 'not flying.*|not taken: .*|round FAILED: .*' -ErrorAction SilentlyContinue); if ($m.Count) { return $m[-1].Matches[0].Value } }
  $x = @($Lines | Where-Object { $_ -match '^FAIL |not flying|put off' } | Select-Object -First 4); $(if ($x.Count) { $x -join '; ' } else { [string]($Lines | Where-Object { $_ } | Select-Object -Last 1) })
}
# What the readers do not say in their verdict.
function Add-Extra([string]$P, $Rounds, $Lines) {
  $logs = @($Rounds | ForEach-Object { Get-ChildItem -Path (Join-Path $_.FullName 'rig\*\DcsQvCull.log') -File -ErrorAction SilentlyContinue })
  function Get-Last([string]$Like) { $x = [string]($logs | ForEach-Object { Get-Content -LiteralPath $_.FullName } | Where-Object { $_ -match $Like } | Select-Object -Last 1); if ($x) { $x.Substring(0, [Math]::Min(420, $x.Length)) } else { 'NO DATA, no such line in the log' } }
  $read = { param([string]$F, [string[]]$A) @(& py -3 -I $F @A 2>&1 | ForEach-Object { "$_" }) }
  if ($P -eq 'levers-low') { foreach ($r in $Rounds) { $o = & $read (Join-Path $Live 'readout_split.py') @('--run', $r.FullName); $notes.Add("1a, EmptyItemSkip in flight: $([string](@($o) -match '^VERDICT' | Select-Object -Last 1)) (the lever loop's own line below is reported, not judged)") } }
  if ($P -eq 'ccull') { $notes.Add("1b, the cull's last window: $(Get-Last 'compute cull lever window')") }
  if ($P -eq 'joint08') { foreach ($r in $Rounds) { foreach ($l in @(Get-Content -LiteralPath (Join-Path $r.FullName 'readout-joint08.md') -ErrorAction SilentlyContinue | Where-Object { $_ -match '^\| \w+ \| (?!result)' })) { $notes.Add("1c $($l -replace '\s*\|\s*', ' | ')") } } }
  if ($P -eq 'rtcorea') {
    $notes.Add("A1, one walk beside the skip: $(Get-Last 'one walk:'). GO: net_ms least above 0; NO-GO: most at or below 0; else OPEN")

  }
  foreach ($r in $Rounds) { $j = Join-Path $r.FullName 'readout-riders.json'; if (Test-Path -LiteralPath $j) { $notes.Add("${P}, riders: $((Get-Content -LiteralPath $j -Raw | ConvertFrom-Json).verdict)") } }
  if ($P -eq 'rtcoreb') {
    foreach ($r in $Rounds) { foreach ($d in @(Get-ChildItem -Path (Join-Path $r.FullName 'rig\*') -Directory -ErrorAction SilentlyContinue)) { $f = Join-Path $d.FullName 'etw-cpu\trace.etl'; $notes.Add("H1, CPU trace: $(if (Test-Path -LiteralPath $f) { "kept, $f; read it with tools\etw\payload_by_pass.py, then H\locks.py" } else { 'NOT CAPTURED' })") } }
  }
  if ($P -eq 'counts') { foreach ($r in $Rounds) { $o = & $read (Join-Path $Live 'readout_vert.py') @('--run', $r.FullName); $notes.Add("B11 / A7, third item class: $([string](@($o) -match '^VERDICT' | Select-Object -Last 1))") } }
  if ($P -eq 'counts') { foreach ($f in $logs) { foreach ($k in 'cascade merge: ', 'cascade merge same', 'cascade merge pools', 'cascade merge receivers') { $x = [string](Get-Content -LiteralPath $f.FullName | Where-Object { $_ -match $k } | Select-Object -Last 1); $notes.Add("C1 / C2, $($f.Directory.Name): $(if ($x) { $x.Substring(0, [Math]::Min(420, $x.Length)) } else { "NO DATA, no '$k' line" })") } } }
  if ($P -in 'rtcoreb', 's1', 'rtcorec') { $x = @('rtcorea', 'rtcoreb', 's1', 'rtcorec' | Where-Object { $flownRound[$_] } | ForEach-Object { $flownRound[$_] }); $o = & $read (Join-Path $Night 'load_times.py') $x; $notes.Add("H4 so far: $([string](@($o) -match '^VERDICT' | Select-Object -Last 1))") }
  foreach ($l in @($Lines | Where-Object { $_ -match '^(AUTOEXEC|LEVER NOT FLOWN|driver stalls: \d|STARTS WITH|GPU LIMITS)' })) { $notes.Add("${P}: $l") }
  if ($Parts[$P].item -like 'levers-*') { foreach ($r in $Rounds) { $j = Join-Path $r.FullName 'readout-levers.json'; if (Test-Path -LiteralPath $j) { foreach ($g in (Get-Content -LiteralPath $j -Raw | ConvertFrom-Json).levers) { $notes.Add("$($g.name): $($g.verdict), $($g.why)") } } } }
}
# Work of ours that reads the disk makes DCS stand still when it loads (round 20261223-0131: 18 s at the first change of the view, a disk search most likely). Named, waited for up to 60 s, never ended.
function Get-DiskReaders {   # compilers by name; searches and python only while they read over 1 MB or make over 2000 file calls in 2 s (a grep behind a pipe does not)
  $n = "Name='rg.exe' or Name='grep.exe' or Name='cl.exe' or Name='link.exe' or Name='python.exe' or Name='py.exe'"; $a = @(Get-CimInstance Win32_Process -Filter $n -ErrorAction SilentlyContinue); if (-not $a.Count) { return }
  Start-Sleep 2; $b = @{}; foreach ($x in @(Get-CimInstance Win32_Process -Filter $n -ErrorAction SilentlyContinue)) { $b[[int]$x.ProcessId] = $x }
  foreach ($x in $a) { $y = $b[[int]$x.ProcessId]; if ($y -and $y.CreationDate -eq $x.CreationDate -and ($x.Name -match '^(cl|link)' -or $y.ReadTransferCount - $x.ReadTransferCount -gt 1MB -or ($y.ReadOperationCount + $y.OtherOperationCount) - ($x.ReadOperationCount + $x.OtherOperationCount) -gt 2000)) { "$($x.Name) ($($x.ProcessId), since $($x.CreationDate.ToString('HH:mm:ss')))" } }
}
function Wait-DiskReaders([string]$P) {
  $end = (Get-Date).AddSeconds(60); $said = $false
  while (($d = @(Get-DiskReaders)).Count) {
    if (-not $said) { $said = $true; Say "    waits up to 60 s, our own work reads the disk: $($d -join ', ')" }
    if ((Get-Date) -ge $end) { $notes.Add("${P}: STARTED WITH OUR OWN WORK ON THE DISK: $($d -join ', '); a standstill may come from it"); Say "    $($notes[-1])"; return }
    Start-Sleep 3
  }
}
$script:over = ''; $flownRound = @{}; $script:stereo = 'the bench stereo has not run'; $script:control = ''
# One program with a time limit; behind it its own processes (this child and what it started) are ended. Returns its lines, exit code, late.
function Invoke-Tool([string]$Name, [string]$Exe, [string[]]$A, [double]$Limit, [hashtable]$Env = @{}) {
  $f = Join-Path $Live "night-1223-$stamp-$Name"; $was = @{}; $late = $false; $c = -1
  foreach ($k in $Env.Keys) { $was[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $Env[$k]) }
  try {
    $p = Start-Process -FilePath $Exe -ArgumentList @($A | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -WorkingDirectory $Live -NoNewWindow -PassThru -RedirectStandardOutput "$f.out" -RedirectStandardError "$f.err"; $null = $p.Handle
    if (-not $p.WaitForExit([int]($Limit * 60000))) { $late = $true; & taskkill /PID $p.Id /T /F *> $null; [void]$p.WaitForExit(10000) } else { $c = $p.ExitCode }
  } finally { foreach ($k in $Env.Keys) { [Environment]::SetEnvironmentVariable($k, $was[$k]) } }
  $o = @(foreach ($x in 'out', 'err') { Get-Content -LiteralPath "$f.$x" -ErrorAction SilentlyContinue }); [IO.File]::AppendAllLines("$f.log", [string[]]$o); Remove-Item -LiteralPath "$f.out", "$f.err" -Force -ErrorAction SilentlyContinue
  @{ lines = $o; code = $c; late = $late; log = "$f.log"; bad = $(if ($late) { "ENDED after its limit of $([Math]::Round($Limit, 1)) min" } elseif ($c) { "exit ${c}: $($o | Where-Object { $_ } | Select-Object -Last 1)" } else { '' }) }
}
$StereoExe = @(@((Join-Path $Repo 'artifacts\native\ofxr-djules75\xrfg_d3d12_history_tests.exe'), (Join-Path $Art 'bench-bin\stereo\xrfg_d3d12_history_tests.exe')) | Where-Object { (Test-Path -LiteralPath $_) -and [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($_)).Contains('fence per eye', [StringComparison]::Ordinal) })[0]
$FarPy = Join-Path $Main '.claude\worktrees\night-1223\native\dcsqvcull\tools\far_share\far_proof.py'
$FarExe = @(Get-ChildItem -Path (Join-Path $Main '.claude\worktrees\night-1223\artifacts\native\dcsqvcull\*'), (Join-Path $Main '.claude\worktrees\night-1223\artifacts\native\dcsqvcull\test\*') -File -Filter '*jitter_harness*.exe' -ErrorAction SilentlyContinue | ForEach-Object FullName)[0]; if (-not $FarExe) { $FarExe = 'dlss_jitter_harness.exe (build.ps1 -Target DcsQvCullDlssJitterHarness)' }
function Invoke-Bench([string]$P, $Row) {
  $limit = $Parts[$P].limit; $pw = (Get-Process -Id $PID).Path; $head = @('-NoProfile', '-NonInteractive', '-File'); $casc = Join-Path $Art 'cascade-bench'
  $need = @(switch ($P) { 'guard' { Join-Path $Res 'B\guard\run-bench.ps1'; Join-Path $Res 'B\guard\guard_bench.exe' } 'cascade' { Join-Path $Main '.claude\worktrees\night-1223\native\dcsqvcull\tools\cascade_bench\run.ps1'; foreach ($x in 'cascade_bench.exe', 'ramp_f1.csc', 'ramp_f2.csc') { Join-Path $casc $x } }
      'f1proof' { $FarPy; $FarExe }
      'march' { Join-Path $Res 'G\march\run.ps1'; Join-Path $Art 'bench-bin\march\march_bench.exe' } 'stereo' { if ($StereoExe) { $StereoExe } else { 'an xrfg_d3d12_history_tests.exe with OFXR 0276' } } })
  $no = @($need | Where-Object { -not (Test-Path -LiteralPath $_) }); if ($no.Count) { $Row.text = "NOT RUN: $($no -join ', ') is not there"; return }
  if ($Dry) { $Row.text = 'files there; runs on the GPU only in the night'; $Row.done = $true; return }
  $Row.flown = 'bench'; $s = $need[0]
  switch ($P) {
    'guard' { $r = Invoke-Tool $P $pw ($head + $s) $limit; $x = [string]($r.lines -match '^BOTH RUNS' | Select-Object -Last 1); $Row.done = -not $r.late -and $r.code -in 0, 1, 2; $Row.text = $(if ($x) { $x } else { "NO DATA ($($r.bad))" }) + '. Its word orders nothing: the flight counts the guard''s own cost and judges it (the user''s rule)' }
    'cascade' { $o = Join-Path $Live "night-1223-$stamp-cascade.txt"; $r = Invoke-Tool $P $pw ($head + @($s, '-Exe', $need[1], '-Scenes', $casc, '-Out', $o)) $limit; $x = @($r.lines | Where-Object { $_ -match '^C[12] |^IMAGE' }); $Row.done = -not $r.bad -and $x.Count; $Row.text = "$(if ($r.bad) { "NOT SOUND: $($r.bad); " })$($x -join '; ') ($o)" }
    'march' {   # G\TONIGHT.md: only the VERDICT march lines count: G1 per blob, G2 and G3 once
      $r = Invoke-Tool $P $pw ($head + $s) $limit; $x = @($r.lines | Where-Object { $_ -match '^VERDICT march' }); $all = @($x -match '^VERDICT march:').Count -eq 2 -and @($x -match '^VERDICT march G[23]:').Count -eq 2
      $Row.done = -not $r.late -and $all -and -not @($x -match 'INVALID|OPEN,').Count; $Row.text = "$(if ($r.bad) { "NOT SOUND: $($r.bad); " })$(if (-not $all) { 'a verdict line is missing; ' })$($x -join '; ')"
    }
    'f1proof' {   # F\TONIGHT.md 2 and 3: DCS's own frames compared (CPU), then through DLSS on the card. Its lines need a look at the crops: no verdict here
      $dir = @('counts' | Where-Object { $flownRound[$_] } | ForEach-Object { Get-ChildItem -Path (Join-Path $flownRound[$_] 'rig\*\far_*') -Directory -ErrorAction SilentlyContinue }); if (-not $dir.Count) { $Row.flown = 'no'; $Row.text = 'NOT RUN: no capture was taken'; return }
      $dcs = $(try { Split-Path ([string](Get-Content -LiteralPath (Join-Path $env:LOCALAPPDATA 'DcsControl\draft.json') -Raw | ConvertFrom-Json).dcs) } catch { '' })
      $ngx = @(Get-CimInstance Win32_VideoController | Where-Object { $_.Name -match 'NVIDIA' } | ForEach-Object { Join-Path (Split-Path (($_.InstalledDisplayDrivers -split ',')[0])) '_nvngx.dll' } | Where-Object { Test-Path -LiteralPath $_ })[0]
      $py = (Get-Command py).Source; $end = (Get-Date).AddMinutes($limit); $say = @(); $bad = 0
      foreach ($d in $dir) {
        $n = $d.Name.Substring(4); $o = Join-Path $Night "f1-proof\$n"; [void](New-Item -ItemType Directory -Force $o)
        $r = Invoke-Tool "f1-$n" $py @('-3', '-I', $FarPy, $d.FullName, $o, '1076', '1060') ([Math]::Max(.1, ($end - (Get-Date)).TotalMinutes)); if ($r.bad) { $bad++; $say += "${n}: $($r.bad)"; continue }
        if (-not $ngx -or -not (Test-Path -LiteralPath (Join-Path $o 'dlss_in'))) { $bad++; $say += "${n}: frames compared; not put through DLSS (no driver file or no dlss_in)"; continue }
        [void](New-Item -ItemType Directory -Force (Join-Path $o 'dlss')); $r = Invoke-Tool "f1-$n-dlss" $FarExe @($ngx, $dcs, (Join-Path $o 'dlss'), 'shots', (Join-Path $o 'dlss_in')) ([Math]::Max(.1, ($end - (Get-Date)).TotalMinutes)); if ($r.bad) { $bad++; $say += "$n, DLSS: $($r.bad)"; continue }
        $r = Invoke-Tool "f1-$n-after" $py @('-3', '-I', $FarPy, 'after', (Join-Path $o 'dlss'), $o, '1076', '1060') ([Math]::Max(.1, ($end - (Get-Date)).TotalMinutes)); if ($r.bad) { $bad++ }; $say += "${n}: $($r.bad)$(@($r.lines | Where-Object { $_ } | Select-Object -Last 4) -join ' / ')"
      }
      $Row.done = -not $bad; $Row.text = "F1 picture proof, to be judged with the crops in $(Join-Path $Night 'f1-proof'): $($say -join '; ')"
    }
    'stereo' {
      $r = Invoke-Tool $P $StereoExe @() $limit @{ XRFG_TEST_STEREO_LAYERS_BENCH = '1' }; $x = @($r.lines | Where-Object { $_ -match '^stereo layers bytes' }); $t = @($r.lines | Where-Object { $_ -match '^stereo layers times' })
      $script:stereo = $(if (-not $r.bad -and $x.Count -eq 2) { '' } else { "the bench did not give equal bytes ($(if ($r.bad) { $r.bad } else { "$($x.Count) of 2 lines" }))" })
      $Row.done = -not $script:stereo; $Row.text = "$(if ($script:stereo) { "NO-GO for J1: $($script:stereo); fgfence does not fly" } else { 'equal bytes at 2X and 3X, a fence per eye or not' }); $($t -join '; ')"
    }
  }
}
# DCS loaded the mission and drew no frame: the rig's own words, as on 2026-12-22.
function Test-Frozen($Rounds) { foreach ($r in $Rounds) { foreach ($f in @(Get-ChildItem -LiteralPath $r.FullName -Filter 'runner-*.txt' -ErrorAction SilentlyContinue)) { if (Select-String -LiteralPath $f.FullName -SimpleMatch 'rig autostart did not start the flight' -Quiet) { return $true } } }; $false }
function Start-FreezeWatch([datetime]$Since, [string]$StopFile) {
  Remove-Item -LiteralPath $StopFile -ErrorAction Ignore
  Start-Process pwsh -WindowStyle Hidden -PassThru -ArgumentList '-NoProfile', '-NonInteractive', '-File', "`"$(Join-Path $PSScriptRoot 'freeze-watch.ps1')`"", '-Out', "`"$FreezeDir\night-1223`"", '-Since', "`"$($Since.ToString('s'))`"", '-Stop', "`"$StopFile`"", '-Runs', "`"$Runs`"", '-Full'
}
# PC-FREE-080 step 0. '' = our package may try once more, else why the night ends.
function Invoke-Control {
  if ($script:control) { return "DCS froze again behind a control start that $($script:control)$(if ($script:control -eq 'flew') { ': the fault lies between package-38db8dab and ours, the dumps are the next step' }): no more starts tonight" }
  if (-not $ControlDir) { return 'DCS froze at its first frames and package-38db8dab is not there: the control start is still to be flown' }
  Say '=== control start: package-38db8dab, scene low, all EmptyItemSkip keys 0'; $t = Get-Date; $o = [Collections.Generic.List[string]]::new(); $w = Start-FreezeWatch $t (Join-Path $Live 'freeze.stop')
  try { & pwsh -NoProfile -NonInteractive -File (Join-Path $Live 'fly-r12-levers.ps1') -Trial $ControlDir -Commit 38db8dab -Scene low -List (Join-Path $PSScriptRoot 'night-1223-control.json') -Tag control *>&1 | ForEach-Object { $o.Add("$_"); "$_" | Out-File -LiteralPath (Join-Path $Live "night-1223-$stamp-control.log") -Append -Encoding utf8 } }
  finally { 'stop' | Set-Content -LiteralPath (Join-Path $Live 'freeze.stop'); [void]$w.WaitForExit(120000) }
  $x = Get-PcStop 'after the control start'; if ($x) { return $x }
  $rs = @(Get-Rounds $t); $u = Get-Unfinished $rs; if ($u) { return "round $u did not put the PC back" }
  if (Test-Cockpit $rs) { $script:control = 'flew'; $notes.Add('CONTROL START: package-38db8dab flies in the scene low. Our package once more, without a restart of the PC'); Say $notes[-1]; return '' }
  if (Test-Frozen $rs) { $script:control = 'froze'; $notes.Add('CONTROL START: package-38db8dab freezes too: the PC, not our build'); return 'RESTART THE PC, then the same command: DCS freezes at its first frames with the old package too' }
  $script:control = 'did not start'; "the control start did not reach the mission: $(Get-Why $rs $o)"
}
function Invoke-Part([string]$P, [int]$Try = 1) {
  $q = $Parts[$P]; $r = $rows[$P]
  if ($P -in 'fgfence', 'fgfence2' -and $script:stereo -and -not $Dry) { $r.text = "NOT FLOWN: $($script:stereo)"; Say "=== $P $($r.text)"; return }   # -Only: name stereo too
  if ($P -eq 'vertskip' -and -not $Dry) {   # only after the counter has shown, in both scenes, against=0 with checks above 0 in every column that has items, and outside 0 (readout_vert.py names what is missing)
    $f = $flownRound['counts']; if (-not $f) { $f = [string](Get-Receipt $Live 'f1' (Get-Date).AddHours(-18) (Get-Candidate $Trial)).round }
    $c = $(if ($f) { [string](@(& py -3 -I (Join-Path $PSScriptRoot 'readout_vert.py') --run $f 2>&1 | ForEach-Object { "$_" }) -match '^VERDICT' | Select-Object -Last 1) } else { 'no count of tonight''s package: fly the part counts first' })
    if ($c -notmatch '^VERDICT vert: SKIP FLIES NEXT') { $r.text = "NOT FLOWN: the counter does not clear it: $c"; $r.done = $c -match 'NO-GO'; Say "=== $P $($r.text)"; return }
  }
  if ($P -eq 'l1' -and -not $Dry) {   # a share of B1: worth nothing extra where the guard works
    $f = @('rtcoreb', 'rtcorea' | Where-Object { $flownRound[$_] } | ForEach-Object { Join-Path $flownRound[$_] 'readout-rtcore.json' } | Where-Object { Test-Path -LiteralPath $_ })[0]
    if (-not $f) { $y = @('rtcoreb', 'rtcorea' | ForEach-Object { Get-Receipt $Live $_ (Get-Date).AddHours(-18) (Get-Candidate $Trial) } | Where-Object { $_ })[0]; $g = [string]([regex]::Match([string]$y.verdict, 'guard ([\w-]+)').Groups[1].Value) } else { $g = [string](Get-Content -LiteralPath $f -Raw | ConvertFrom-Json).arms.guard.verdict }
    if ($g -eq 'GO') { $r.text = 'SKIPPED: B1 is GO with the guard, L1 is a share of it'; $r.done = $true; Say "=== $P $($r.text)"; return }
    $notes.Add("l1 flies: B1's guard is $(if ($g) { $g } else { 'without a verdict' })")
  }
  if ($P -like 'rtcore*') {
    $w = @('rtcorea', 'rtcoreb', 'rtcorec' | Where-Object { $_ -ne $P -and $flownRound[$_] } | ForEach-Object { $flownRound[$_] })   # its rounds are pooled
    $q = @{ file = $q.file; item = $q.item; min = $q.min; more = @($q.more) + $(if ($w.Count) { '-With'; $w -join ';' }) }
  }
  $file = $(if ([IO.Path]::IsPathRooted([string]$q.file)) { $q.file } elseif ($q.file) { Join-Path $Live $q.file } else { '' })
  if ($Stop -and (Get-Date).AddMinutes($q.min) -gt $Stop) { $r.text = "NOT FLOWN: over at $((Get-Date).AddMinutes($q.min).ToString('HH:mm')), after -StopAt $($Stop.ToString('HH:mm'))"; Say "=== $P $($r.text)"; return }
  if ($file -and -not (Test-Path -LiteralPath $file)) { $r.text = "NOT FLOWN: $file is not there"; Say "=== $P $($r.text)"; return }
  $t0 = Get-Date; Say "=== $P $(if ($Dry) { 'dry' } else { "START, over at about $($t0.AddMinutes($q.min).ToString('HH:mm'))" })$(if ($Try -gt 1) { ', second and last try' })"
  if ($q.limit) {
    try { Invoke-Bench $P $r } catch { $r.text = "NOT SOUND: $($_.Exception.Message)" }
    if (-not $Dry) {
      $r.min = [Math]::Round(((Get-Date) - $t0).TotalMinutes, 1); $x = Get-PcStop "after the bench $P"
      if ($x -match 'driver event') {   # named, and the queue goes on: a bench never stops it (a blue screen would have ended this script)
        $notes.Add("${P}: $x"); $r.text += "; ATTENTION: $x"; $r.done = $false; $script:since = Get-Date; Set-EventLook $Live $script:since
      } elseif ($x) { $script:over = $x }
    }
    Say "    $($r.text)"; return
  }
  if (-not $Dry -and -not $TestReady) { Wait-DiskReaders $P }
  $watch = $null; $stopF = Join-Path $Live 'freeze.stop'
  $lines = [Collections.Generic.List[string]]::new()
  try {
    if (-not $Dry -and -not $TestReady) { $watch = Start-FreezeWatch $t0 $stopF }
    $a = @('-NoProfile', '-NonInteractive', '-File', $file, '-Trial', $Trial, '-Commit', $Commit) + $q.more + $(if ($ListOnly) { '-PreflightOnly' } elseif ($DryRun) { '-DryRun' })
    & pwsh @a *>&1 | ForEach-Object { $s = "$_"; $lines.Add($s); $s | Out-File -LiteralPath (Join-Path $Live "night-1223-$stamp-$P.log") -Append -Encoding utf8
      if ($s -match '^(VERDICT|FAIL|pre-flight|round:|AUTOEXEC|LEVER NOT|driver stalls|STARTS WITH)|watchdog (ABORT|OK)|EARLY (ABORT|OK)|runner dry run|estimate') { Say "    $s" } }
    $c = $LASTEXITCODE
  } finally { if ($watch) { 'stop' | Set-Content -LiteralPath $stopF; [void]$watch.WaitForExit(120000) } }   # a full dump may still be written
  $est = @($lines | Where-Object { $_ -match 'estimate: .*about ([\d.,]+) min' }); if ($est.Count -and $est[-1] -match 'about ([\d.,]+) min') { $r.plan = [double]::Parse($Matches[1].Replace(',', '.'), [Globalization.CultureInfo]::InvariantCulture) }
  if ($Dry) { $r.done = -not $c; $r.text = $(if ($c) { "exit ${c}: $(Get-Why @() $lines)" } else { 'dry check clean' }); return }
  $rounds = @(Get-Rounds $t0); if ($rounds.Count) { $flownRound[$P] = $rounds[-1].FullName }; $min = [Math]::Round(((Get-Date) - $t0).TotalMinutes, 1); $r.min = $(if ($Try -gt 1) { "$($r.min) + $min" } else { "$min" })
  $cand = Get-Candidate $Trial; if ($q.pay) { $cand.payload = (Get-FileHash -LiteralPath $q.pay -Algorithm SHA256).Hash.ToLowerInvariant() }; $j = Get-Receipt $Live $q.item $t0 $cand; $v = [string]$j.verdict; $in = Test-Cockpit $rounds
  $r.flown = $(if ($in) { 'yes' } else { 'no' }); $r.done = $in -and -not $c -and $v -and $v -notmatch '^(NO DATA|NO READ-OUT|INVALID)'
  $r.text = $(if ($in) { "$(if ($v) { $v } else { 'NO VERDICT' })$(if ($c) { " (exit ${c}: $(Get-Why $rounds $lines))" })" } else { "NOT FLOWN: the start did not reach the cockpit$(if ($Try -gt 1) { ' twice' }) (exit ${c}): $(Get-Why $rounds $lines)" }) + $(if ($rounds.Count) { "; round $($rounds[-1].Name)" })
  foreach ($d in $rounds) { foreach ($f in @(Get-ChildItem -Path (Join-Path $d.FullName 'rig\*\run.json') -File -ErrorAction SilentlyContinue)) { try { foreach ($h in @((Get-Content -LiteralPath $f.FullName -Raw | ConvertFrom-Json).hitches | Where-Object { $_ })) { $notes.Add("${P}: DCS stood still for $($h.standsSec ?? $h.goesOnAfterSec) s, seen $($h.seen) ($($h.why))") } } catch { } } }
  if ($in) { try { Add-Extra $P $rounds $lines } catch { $notes.Add("${P}: its extra lines could not be read ($($_.Exception.Message))") } }
  elseif ($P -eq 'joint08') { foreach ($l in @($lines -match '^AUTOEXEC')) { $notes.Add("${P}: $l") } }
  Say "    $($r.text)"
  if (Test-Path -LiteralPath $AxRecord) { $x = Restore-Ax $AxRecord; Say "    $($x.text)"; $notes.Add($x.text) }
  if (Test-Path -LiteralPath $FsoRecord) { $x = Restore-Fso $FsoRecord; Say "    $($x.text)"; $notes.Add($x.text); if (-not $x.ok) { $script:over = $x.text; return } }
  if ($P -eq 'l1') { foreach ($d in $rounds) { foreach ($m in @(Get-ChildItem -Path (Join-Path $d.FullName 'rig\*\move\move.log') -File -ErrorAction SilentlyContinue)) { foreach ($z in @(Get-Content -LiteralPath $m.FullName | Where-Object { $_ -match 'left alone|RESTORED|nothing moved|ERROR' })) { $notes.Add("l1: $z") } } } }
  if (Test-Path -LiteralPath $L1Record) { $x = Restore-L1All; Say "    $($x.text)"; $notes.Add($x.text); if (-not $x.ok) { $script:over = $x.text; return } }
  $u = Get-Unfinished $rounds; if ($u) { $script:over = "round $u did not put the PC back (no FINISH DONE): validation-08\tools\finish.ps1 -RunRoot $(Join-Path $Runs $u) first"; return }
  $script:over = Get-PcStop "after $P"; if ($script:over) { return }
  if (-not $in -and (Test-Frozen $rounds)) {   # frozen at the first frames
    $notes.Add("${P}: DCS FROZE at its first frames, round $($rounds[-1].Name); dumps in $FreezeDir\night-1223"); Say $notes[-1]
    $script:over = Invoke-Control; if ($script:over) { return }; if ($Try -eq 1) { Invoke-Part $P 2 }
    if (-not $script:over -and $rows[$P].flown -ne 'yes') { $script:over = 'our package freezes where package-38db8dab flies: the fault is between the two (see the dumps)' }
    return
  }
  # exit 2: refused by its own pre-flight, nothing started and nothing would be different a minute later
  if (-not $in -and $Try -eq 1 -and $c -ne 2 -and (Get-Why $rounds $lines) -notmatch '^CRASH') { Say "    $P never reached the cockpit: once more"; Invoke-Part $P 2 }
}

$no = @($(if (-not $TestReady) { $x = Test-Package $Trial $Commit; if ($x) { $x } })) + @(Get-InTheWay)
if (-not $Dry) {
  if ($no.Count) { foreach ($x in $no) { Say "not started: $x"; $notes.Add($x) }; Save 'NOT STARTED'; exit 3 }
  if (-not (Start-KeepAwake)) { Say 'not started: Windows refused to keep the PC awake'; Save 'NOT STARTED: Windows refused to keep the PC awake'; exit 3 }
  $script:since = $(if ($Acknowledge) { Get-Date } else { Get-EventLook $Live })
  $x = Get-PcStop 'since the last look'; if ($x) { Say "not started: $x. Look at them, then -Acknowledge"; Save "NOT STARTED: $x. Look at them, then -Acknowledge"; exit 3 }
} else { foreach ($x in $no) { Say "a start now would be refused: $x"; $notes.Add("a start now would be refused: $x") } }
$total = [Math]::Round(($want | ForEach-Object { $Parts[$_].min } | Measure-Object -Sum).Sum)
Say "=== NIGHT $(if ($ListOnly) { 'LIST ONLY' } elseif ($DryRun) { 'DRY RUN' } else { 'START' }): $($want -join ', '); about $total min"
Show-Plan 'the plan (minutes estimated):'
if ($Dry) {
  foreach ($p in $want) { Invoke-Part $p; Save 'dry' }
  $total = [Math]::Round(($want | ForEach-Object { [double]$rows[$_].plan } | Measure-Object -Sum).Sum); $badN = @($want | Where-Object { -not $rows[$_].done })
  Save "$(if ($ListOnly) { 'list only' } else { 'dry run' }), planned $total min in all"; foreach ($p in $want) { Say ("{0,-12} {1,5} min  {2}" -f $p, $rows[$p].plan, $rows[$p].text) }
  Show-Plan 'the plan (minutes from the pre-flights):'; Say "planned in all: $total min. Summary: $Sum"; exit $(if ($badN.Count) { 1 } else { 0 })
}
$AxFile = Join-Path $env:USERPROFILE 'Saved Games\DCS\Config\autoexec.cfg'; $axWas = $(if (-not $TestReady -and (Test-Path -LiteralPath $AxFile)) { Get-AxSha $AxFile } else { '' })
$Lock = Join-Path $Lane 'quiet.lock'; $held = $false; $code = 2; $env:DCSC_HEADSET_FILE = $Head; $env:DCSC_LOCK_OWNER = 'night'
try {
  try { (Get-Process -Id $PID).PriorityClass = 'Normal' } catch { }   # DCS inherits it
  if (-not $TestReady) {   # one lock for the whole night: no agent builds between the flights, and each round flies inside it
    . (Join-Path $Repo 'scripts\quiet-lock.ps1'); Save 'waiting for the lane'
    $held = Enter-QuietLock -What 'flights, the whole night' -Owner 'night' -ExpectedMinutes ([int]$total + 20) -TimeoutSec 1800 -LockPath $Lock
    if (-not $held) { throw 'the lock is already held under the name "night"' }
  }
  foreach ($p in $want) {
    $end = (Get-Date).AddSeconds($WaitClearSec); $said = $false
    while (($w = @(Get-InTheWay)).Count -and (Get-Date) -lt $end) { if (-not $said) { $said = $true; Say "    waits: $($w -join '; ')" }; Start-Sleep ([Math]::Min(10, $WaitClearSec)) }
    if ($w.Count) { $script:over = "the PC is in use: $($w -join '; ')"; break }
    if ($held -and -not (Test-Path -LiteralPath $Lock)) { $script:over = 'the quiet lock is gone'; break }
    Invoke-Part $p; if ($script:over) { break }; Save "running, after $p"
  }
  if ($script:over) { foreach ($p in $want) { if ($rows[$p].text -eq 'NOT FLOWN: not reached') { $rows[$p].text = "NOT FLOWN: the night was stopped before it" } }; $code = 2 }
  else { $code = $(if (@($want | Where-Object { -not $rows[$_].done }).Count) { 1 } else { 0 }) }
} catch { $script:over = "an error: $($_.Exception.Message)"; Say "ERROR $_ at $($_.ScriptStackTrace)"; $code = 2 }
finally {
  $x = Restore-Ax $AxRecord; if ($x.text -notmatch 'nothing to put back') { Say $x.text; $notes.Add($x.text) }
  $x = Restore-Fso $FsoRecord; if ($x.text -notmatch 'nothing to put back') { Say $x.text; $notes.Add($x.text) }
  $x = Restore-L1All; if ($x.text -notmatch 'nothing to put back') { Say $x.text; $notes.Add($x.text) }
  if ($axWas) { $now = $(if (Test-Path -LiteralPath $AxFile) { Get-AxSha $AxFile } else { 'gone' }); $notes.Add($(if ($now -eq $axWas) { "autoexec.cfg: as at the start (SHA-256 $now)" } else { "ATTENTION: autoexec.cfg is NOT as at the start (SHA-256 $now, was $axWas)" })) }
  $d = [bool](Get-Process $DcsName -ErrorAction SilentlyContinue); $notes.Add($(if ($d) { 'ATTENTION: DCS is still running' } else { 'DCS is closed' }))
  if (Test-Path -LiteralPath $Head) { $o = @(& pwsh -NoProfile -NonInteractive -File (Join-Path $PSScriptRoot 'headset-back.ps1') -File $Head -Dcs $DcsName *>&1 | ForEach-Object { "$_" }); $notes.Add("$(if ($LASTEXITCODE) { 'ATTENTION: ' })$($o[-1])") } else { $notes.Add('the headset: no round changed it') }
  if ($held -and (Test-Path -LiteralPath $Lock)) { if (-not (Exit-QuietLock -Owner 'night' -LockPath $Lock)) { $notes.Add("ATTENTION: $Lock is not ours any more: $(Get-Content -LiteralPath $Lock -TotalCount 2 -ErrorAction SilentlyContinue)") } }
  $env:DCSC_HEADSET_FILE = $null; $env:DCSC_LOCK_OWNER = $null
  Save "$(if ($script:over) { "STOPPED: $($script:over)" } elseif ($code) { 'ended, not every part has a result' } else { 'ended, every part done' })"
}
Say "=== NIGHT OVER, exit $code. Summary: $Sum"
exit $code
