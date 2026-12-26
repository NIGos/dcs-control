#Requires -Version 7
# test-night-1221.ps1 (2026-12-21): the restore of autoexec.cfg on copies in a temporary folder, the lever list, the bench's ratio and the queue with made-up flights.
# No DCS, no rig, no file of the pilot's. pwsh -NoProfile -File test-night-1221.ps1
$ErrorActionPreference = 'Stop'; $here = $PSScriptRoot
$readers = if (Test-Path (Join-Path $here 'readout_ah64hud.py')) { $here } else { (Resolve-Path (Join-Path $here '..\..\readers')).Path }  # beside this file in the live folder
. (Join-Path $here 'autoexec-line.ps1'); . (Join-Path $here 'levers-list.ps1')
$T = Join-Path ([IO.Path]::GetTempPath()) ('night1221-' + [guid]::NewGuid().ToString('N')); [void](New-Item -ItemType Directory $T); $script:n = 0; $script:bad = 0
function Ok([string]$What, $Cond) { $script:n++; if (-not $Cond) { $script:bad++; Write-Host "FAIL $What" -ForegroundColor Red } else { Write-Host "ok   $What" } }
$L1 = [Text.Encoding]::Latin1
$body = "HUD_MFD_after_DLSS = true`n-- BEGIN MOD SAFETY`ndo`r`n    local ready = false`r`n    -- HUD_MFD_after_DLSS = true in a comment`r`n    local s = `"$([char]0xE9)`"`nend`r`n-- END MOD SAFETY"
$k = 0
function New-Case([string]$Text = $body) { $script:k++; $d = Join-Path $T "c$script:k"; [void](New-Item -ItemType Directory $d); $f = Join-Path $d 'autoexec.cfg'; [IO.File]::WriteAllBytes($f, $L1.GetBytes($Text)); [IO.File]::SetLastWriteTimeUtc($f, [datetime]'2026-12-17T18:35:44Z'); @{ f = $f; r = (Join-Path $d 'rec.json'); b = (Join-Path $d 'run'); s = (Get-AxSha $f); d = $d } }
try {
  $c = New-Case; $h = Set-AxOff $c.f $c.r $c.b; $now = $L1.GetString([IO.File]::ReadAllBytes($c.f))
  Ok 'off: only the one line is changed' ($now -ceq ($AxMark + $body)); Ok 'off: the hash returned is the file''s' ((Get-AxSha $c.f) -eq $h -and $h -ne $c.s)
  Ok 'off: record and backup are there' ((Test-Path $c.r) -and (Get-AxSha (Join-Path $c.b 'autoexec.cfg.before')) -eq $c.s)
  $threw = $false; try { [void](Set-AxOff $c.f $c.r $c.b) } catch { $threw = $true }; Ok 'off twice is refused, the file stays' ($threw -and (Get-AxSha $c.f) -eq $h)
  $x = Restore-Ax $c.r; Ok 'back: byte for byte, verified, record gone' ($x.ok -and $x.text -match 'verified' -and (Get-AxSha $c.f) -eq $c.s -and -not (Test-Path $c.r))
  Ok 'back: the file keeps its time' ([IO.File]::GetLastWriteTimeUtc($c.f) -eq ([datetime]'2026-12-17T18:35:44Z').ToUniversalTime())
  $x = Restore-Ax $c.r; Ok 'back twice does nothing' ($x.ok -and (Get-AxSha $c.f) -eq $c.s)
  $c = New-Case; [void](Set-AxOff $c.f $c.r $c.b); [IO.File]::WriteAllBytes($c.f, $L1.GetBytes($body)); $x = Restore-Ax $c.r; Ok 'crash between record and change: nothing written, record gone' ($x.ok -and (Get-AxSha $c.f) -eq $c.s -and -not (Test-Path $c.r))
  $c = New-Case; [void](Set-AxOff $c.f $c.r $c.b); [IO.File]::WriteAllText("$($c.f).night-1221.tmp", 'half'); $x = Restore-Ax $c.r; Ok 'a half written file beside it is cleaned up' ($x.ok -and (Get-AxSha $c.f) -eq $c.s -and -not (Test-Path "$($c.f).night-1221.tmp"))
  $c = New-Case; [void](Set-AxOff $c.f $c.r $c.b); [IO.File]::AppendAllText($c.f, "`nmax_fps = 60"); $x = Restore-Ax $c.r
  Ok 'edited meanwhile: his edit stays, our mark goes' ($x.ok -and $x.text -match 'EDITED' -and $L1.GetString([IO.File]::ReadAllBytes($c.f)) -ceq ($body + "`nmax_fps = 60") -and -not (Test-Path $c.r) -and (Test-Path (Join-Path $c.b 'autoexec.cfg.before')))
  $c = New-Case; [void](Set-AxOff $c.f $c.r $c.b); [IO.File]::WriteAllText($c.f, 'something else'); $s = Get-AxSha $c.f; $x = Restore-Ax $c.r; Ok 'another file altogether: not touched, said so, record stays' (-not $x.ok -and (Get-AxSha $c.f) -eq $s -and (Test-Path $c.r))
  $c = New-Case; [void](Set-AxOff $c.f $c.r $c.b); [IO.File]::WriteAllText((Join-Path $c.b 'autoexec.cfg.before'), 'spoilt'); $s = Get-AxSha $c.f; $x = Restore-Ax $c.r; Ok 'a spoilt backup is never written back' (-not $x.ok -and (Get-AxSha $c.f) -eq $s -and (Test-Path $c.r))
  $c = New-Case; [void](Set-AxOff $c.f $c.r $c.b); Remove-Item $c.f; $x = Restore-Ax $c.r; Ok 'the file gone: said so' (-not $x.ok -and -not (Test-Path $c.f))
  $c = New-Case; [IO.File]::WriteAllText($c.r, '{'); $x = Restore-Ax $c.r; Ok 'an unreadable record: said so, file untouched' (-not $x.ok -and (Get-AxSha $c.f) -eq $c.s)
  foreach ($b in @(@('no such line', "a = 1`n"), @('the line twice', "HUD_MFD_after_DLSS = true`nHUD_MFD_after_DLSS = true`n"), @('the line at false', "HUD_MFD_after_DLSS = false`n"), @('only in a comment', "-- HUD_MFD_after_DLSS = true`n"))) {
    $c = New-Case $b[1]; $threw = $false; try { [void](Set-AxOff $c.f $c.r $c.b) } catch { $threw = $true }; Ok "off refused: $($b[0])" ($threw -and (Get-AxSha $c.f) -eq $c.s -and -not (Test-Path $c.r)) }
  $c = New-Case; [void](Set-AxOff $c.f $c.r $c.b); $lk = [IO.File]::Open($c.f, 'Open', 'Read', 'Read'); $j = Start-ThreadJob -ArgumentList $lk { param($x) Start-Sleep 1; $x.Dispose() }; $x = Restore-Ax $c.r; [void]($j | Wait-Job); Ok 'a file held for a second is waited for' ($x.ok -and (Get-AxSha $c.f) -eq $c.s)

  # the watcher around a made-up round: 'DCS' is a pwsh copy that only sleeps
  $exe = Join-Path $T 'Night1221Dcs.exe'; Copy-Item (Join-Path $env:WINDIR 'System32\PING.EXE') $exe
  function Test-Round([string]$How) {
    $c = New-Case; $runs = Join-Path $c.d 'runs'; $rd = Join-Path $runs '20261221-2300'; [void](New-Item -ItemType Directory (Join-Path $rd 'rig\ah64hud_x')); $sl = Join-Path $rd 'steps-agent.log'; $log = Join-Path $c.d 'ax.tsv'; $end = Join-Path $c.d 'end'
    [IO.File]::WriteAllText($sl, "round folder: x (playlist $($c.d)\mine\playlist.json)`n")
    $j = Start-ThreadJob -ArgumentList (Join-Path $here 'autoexec-line.ps1'), $c.f, $c.r, $c.b, $runs, "$($c.d)\mine\", $log, $end { param($Lib, $a, $b, $d, $e, $f, $g, $h) . $Lib; Watch-AxRound $a $b $d $e $f $g $h -Dcs 'Night1221Dcs' -SettleSec 1 }
    Start-Sleep 1; $r = @{ early = (Get-AxSha $c.f) -eq $c.s }; [IO.File]::AppendAllText($sl, "deploy hashes: 694 files written to x`n"); Start-Sleep 1.5; $r.off = (Get-AxSha $c.f) -ne $c.s
    $p = Start-Process $exe '-n 60 127.0.0.1' -PassThru -WindowStyle Hidden; Start-Sleep 1.5; $r.loading = (Get-AxSha $c.f) -ne $c.s
    if ($How -eq 'retry') { $p | Stop-Process -Force; Start-Sleep 1.5; $r.between = (Get-AxSha $c.f) -ne $c.s; $p = Start-Process $exe '-n 60 127.0.0.1' -PassThru -WindowStyle Hidden; Start-Sleep 1.5 }
    if ($How -in 'good', 'retry') { [IO.File]::WriteAllText((Join-Path $rd 'rig\ah64hud_x\marks.tsv'), "time`tqpc`tlabel`nx`t1`torbit`n") } else { $p | Stop-Process -Force; [IO.File]::AppendAllText($sl, "item 1/1 runner exit 1`n") }
    Start-Sleep 3.5; $r.back = (Get-AxSha $c.f) -eq $c.s -and -not (Test-Path $c.r); $p | Stop-Process -Force -ErrorAction SilentlyContinue; [IO.File]::WriteAllText($end, ''); [void]($j | Wait-Job -Timeout 5); $j | Remove-Job -Force
    $env:NIGHT_AX = $log; $r.why = (& py -3 -I -c "import sys,os; sys.path.insert(0, r'$readers'); import readout_ah64hud as h; print(h.autoexec(os.environ['NIGHT_AX']))" | Out-String).Trim(); $r
  }
  $r = Test-Round 'good'; Ok 'watcher: untouched before the rig''s copies, off while DCS loads, back in the cockpit' ($r.early -and $r.off -and $r.loading -and $r.back); Ok 'reader: DCS read the changed file' ($r.why -eq '')
  $r = Test-Round 'crash'; Ok 'watcher: DCS gone while loading, back when the runner ends' ($r.off -and $r.back); Ok 'reader: no cockpit is no evidence' ($r.why -match 'cockpit')
  $r = Test-Round 'retry'; Ok 'watcher: the rig''s own second start still finds the line off' ($r.between -and $r.back -and $r.why -eq '')

  # the reader of the AH-64D's log
  $py = Join-Path $T 'sym.py'; [IO.File]::WriteAllText($py, @'
import datetime as dt, os, sys
sys.path.insert(0, sys.argv[1])
import readout_ah64hud as h
root = sys.argv[2]; T0 = dt.datetime(2026, 12, 21, 23, 0, 0); at = lambda s: T0 + dt.timedelta(seconds=s)
def run(name, share=(1, 1), mult=(3, 2), start='aa', win=60):
    d = os.path.join(root, name); arm = os.path.join(d, 'rig', 'ah64hud_x'); os.makedirs(arm)
    open(os.path.join(arm, 'marks.tsv'), 'w').write('time\tqpc\tlabel\n' + ''.join('%s\t0\t%s\n' % (at(s).isoformat(), l) for s, l in ((0, 'settle'), (40, '3X'), (140, '2X'), (240, 'end'))))
    p = w = 0; out = []
    for s in range(0, 241, 30):
        w += win * 30; p += win * 30 * share[0 if s <= 140 else 1]
        out.append('%s symbology: 1 commits, views present %d (window %d, overflow 0), alpha valid 1 / not 0; not evaluated: pre-DLSS HUD 0; no render point 0\n' % (at(s).strftime('%H:%M:%S.000'), p, w))
    open(os.path.join(arm, 'DcsQvCull.log'), 'w').write(''.join(out))
    h.rb._PE_CACHE[arm] = [(at(s / 10), o) for s in range(0, 2400) for o in ['app_begin_frame'] + ['presenter_submission'] * mult[s >= 1400]]
    ax = os.path.join(d, 'autoexec.tsv'); open(ax, 'w').write('x\toff aa\nx\tdcs-start %s\nx\tcockpit aa\nx\tback (DCS stands in the cockpit) y\n' % start)
    return h.read(arm, ax)['verdict']
for n, kw, want in (('good', {}, 'PASS'), ('zero', dict(share=(0, 0)), 'FAIL'), ('only3', dict(share=(0, 1)), 'FAIL'), ('never2x', dict(mult=(3, 3)), 'NOT RESOLVED'), ('lineon', dict(start='bb'), 'INVALID'), ('empty', dict(win=0), 'NO DATA')):
    v = run(n, **kw); print('ok' if v.startswith(want) else 'BAD', n, v)
'@)
  foreach ($l in @(& py -3 -I $py $readers (Join-Path $T 'sym'))) { Ok "ah64hud reader: $l" ($l -match '^ok') }
  Ok 'ah64hud reader ran' ($LASTEXITCODE -eq 0)

  # the reader of the lever slots, on the made-up start of test_readout_nightgains.py
  $py = Join-Path $T 'lev.py'; [IO.File]::WriteAllText($py, @'
import os, re, sys, tempfile
sys.path.insert(0, sys.argv[1])
import test_readout_nightgains as tn, readout_levers as rl, readout_block1 as rb
def run(save, said):
    with tempfile.TemporaryDirectory() as d:
        arm = tn.write(d, ws=save, noise=0.03); f = os.path.join(arm, 'DcsQvCull.log'); t = open(f).read()
        t = re.sub(r'water skip: \[Water\] SkipHiddenWater=(\d) .*', lambda m: 'config: ini reloaded at 00:00:00.000, keys changed: Water.SkipHiddenWater %s->%s (1 keys, 0 engine)' % ((0, 3) if m[1] == '3' else (3, 0)) if said else 'x', t)
        open(f, 'w').write(t); tl = rb.timed(arm, rb.lines(f)); tm = [(a, l) for a, l in tl if 'perf: ' in l or 'small exact2' in l]
        g = rl.read_lever(arm, tl, tm, rb.marks(arm), dict(name='ws', off={'Water/SkipHiddenWater': '0'}, on={'Water/SkipHiddenWater': '3'})); return g['verdict'], g['rt']['n'], g['rt']['mean']
def cull(gb, cut, noise=0.0):
    with tempfile.TemporaryDirectory() as d:
        arm = tn.write(d, ws=0.0, noise=0.03); f = os.path.join(arm, 'DcsQvCull.log'); out, on, i = [], True, 0
        for l in open(f).read().splitlines():
            m = re.search(r'water skip: \[Water\] SkipHiddenWater=(\d) ', l)
            if m:
                on = m[1] == '3'; out.append(l[:13] + 'config: ini reloaded at 00:00:00.000, keys changed: D3D.ComputeCull %s->%s (1 keys, 0 engine)' % ((0, 3) if on else (3, 0)))
            elif 'water skip' not in l:
                out.append(l)
            if ' perf: ' in l:
                if not out[-1].startswith('x') and i == 0:
                    out.insert(0, l[:13] + 'config: ini reloaded at 00:00:00.000, keys changed: D3D.ComputeCull 3->0 (1 keys, 0 engine)'); on = False
                i += 1; out.append(l[:13] + 'vb spread: 2.0 s block=0 stride=0 passes=0x5 timing=1 | x | gpu frames=90 (dropped 0) gbuffer_ms=%.4f (6.00 passes/f)' % (4 + gb * on + noise * (-1) ** (i // 9)))
                if on:
                    out.append(l[:13] + 'compute cull lever window: v=1 mode=3 sec=2.0 frames=100 seen_tris=1 offered_tris=1 culled_list_tris=1 replaced_draws=%.1f replaced_tris=1' % cut)
        open(f, 'w').write('\n'.join(out) + '\n'); tl = rb.timed(arm, rb.lines(f)); tm = [(a, l) for a, l in tl if 'perf: ' in l or 'small exact2' in l]
        g = rl.read_lever(arm, tl, tm, rb.marks(arm), dict(name='ws', judge='gbuffer', at={'D3D/ComputeCull': '3'}, off={'D3D/ComputeCull': '0'}, on={'D3D/ComputeCull': '3'})); return g['verdict'], g['gb']['n'], g['why']
for n, a, want in (('cull saves GPU', (-0.3, 140), ('GO', 8)), ('cull saves too little', (-0.02, 140), ('NO-GO', 8)), ('cull in the noise', (-0.15, 140, 0.8), ('OPEN', 8)), ('cull never drew', (-0.3, 0), ('OPEN', 0))):
    v = cull(*a); print('ok' if v[:2] == want else 'BAD', n, v)
for n, a, want in (('saves', (-0.4, True), ('GO', 8)), ('nothing', (0.0, True), ('NO-GO', 8)), ('never taken', (-0.4, False), ('OPEN', 0))):
    v = run(*a); print('ok' if v[:2] == want else 'BAD', n, v)
'@)
  $rd = Join-Path $readers 'test_readout_nightgains.py'; if (Test-Path $rd) { foreach ($l in @(& py -3 -I $py $readers)) { Ok "levers reader: $l" ($l -match '^ok') }; Ok 'levers reader ran' ($LASTEXITCODE -eq 0) }

  # the list
  $f = Join-Path $T 'l.json'; $pay = Join-Path $T 'pay.dll'; [IO.File]::WriteAllBytes($pay, [Text.Encoding]::Unicode.GetBytes("xx`0KeyA`0KeyB`0"))
  [IO.File]::WriteAllText($f, '{"levers":[{"name":"a","scene":"heavy","off":{"D3D/KeyA":"0"},"on":{"D3D/KeyA":"1"},"minutes":4},{"name":"b","scene":"moon","off":{"D3D/KeyA":"0"},"on":{"D3D/KeyA":"1"},"minutes":4},{"name":"c","scene":"ramp","off":{"D3D/KeyA":"0"},"on":{"D3D/KeyB":"1"},"minutes":4},{"name":"d","scene":"ramp","off":{"D3D/KeyC":"0"},"on":{"D3D/KeyC":"1"},"minutes":4},{"name":"e","scene":"low","off":{"D3D/KeyB":"0"},"on":{"D3D/KeyB":"0"},"minutes":99},{"name":"a","scene":"heavy","off":{"D3D/KeyA":"0"},"on":{"D3D/KeyA":"1"},"minutes":4}]}')
  $x = @(Read-Levers $f $pay); Ok 'list: every entry comes back' ($x.Count -eq 6); Ok 'list: a good entry flies' (-not $x[0].why -and $x[0].cycles -eq 3)
  Ok 'list: scene, keys, unknown key, no difference, twice are named' ($x[1].why -match 'scene' -and $x[2].why -match 'same keys' -and $x[3].why -match 'does not know' -and $x[4].why -match 'the same.*minutes' -and $x[5].why -match 'twice')
  # a key whose lever left the engine still stands in the payload: a package of this commit, its payload with both names
  $rp = Join-Path $T 'rpkg'; $rd = Join-Path $rp 'files\components\dcsqvcull'; [void](New-Item -ItemType Directory $rd); $rpay = Join-Path $rd 'DcsQvCullPayload.dll'; [IO.File]::WriteAllBytes($rpay, [Text.Encoding]::Unicode.GetBytes("xx`0EmptyItemSkip`0FocusBroadcast`0"))
  [IO.File]::WriteAllText((Join-Path $rp 'release-manifest.json'), "{`"commit`":`"$(& git -C $here rev-parse HEAD)`"}")
  $rl = Join-Path $T 'retired.json'; [IO.File]::WriteAllText($rl, '{"levers":[{"name":"a","scene":"heavy","off":{"D3D/EmptyItemSkip":"0"},"on":{"D3D/EmptyItemSkip":"1"},"minutes":4},{"name":"b","scene":"heavy","off":{"D3D/FocusBroadcast":"0"},"on":{"D3D/FocusBroadcast":"2"},"minutes":4}]}')
  $x = @(Read-Levers $rl $rpay); Ok 'list: a lever that left the engine is refused although the payload holds its name' (-not $x[0].why -and $x[1].why -match 'D3D/FocusBroadcast is retired')
  [IO.File]::WriteAllText((Join-Path $rp 'release-manifest.json'), '{"commit":"0000000"}'); Ok 'list: a package of an unknown commit flies no lever' (@((Read-Levers $rl $rpay).why -match 'is not known').Count -eq 2)
  Ok 'list: missing or broken is an entry with a reason' ((Read-Levers (Join-Path $T 'no.json')).why -match 'not there' -and $(Set-Content $f '{'; (Read-Levers $f).why) -match 'cannot be read')

  # tonight's own list as steps: every block finds its own keys at its value and all others at rest, and the cull is on when DCS starts
  $own = @(Read-Levers (Join-Path $here 'night-1221-levers.json')); Ok 'own list: entries, cycles' ((($own | ForEach-Object { "$($_.scene)/$($_.name)/$($_.cycles)" }) -join ' ') -eq 'heavy/all/3 heavy/itemsview/4 low/ccull/6' -and -not @($own.why -ne '').Count)
  $walk = {
    param($Levers)
    function Step($T, $H) { @{ type = $T } + $H }; function Mark($L, $S) { @{ type = 'mark'; label = $L }; @{ type = 'wait'; seconds = $S } }; function KeyStep($S, $H) { @{ type = 'keys'; sec = $S; set = $H } }; function Lead { }; $Item = 'x'
    $ast = [Management.Automation.Language.Parser]::ParseFile((Join-Path $here 'fly-r12-levers.ps1'), [ref]$null, [ref]$null); foreach ($n0 in 'Get-Set', 'Get-Rest', 'New-Plan') { . ([scriptblock]::Create($ast.Find({ param($n) $n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq $n0 }, $true).Extent.Text)) }
    $now = Get-Rest $Levers -AtStart; $rest = Get-Rest $Levers; $out = @("start $($now.'D3D/ComputeCull')"); $sec = 0
    foreach ($x in New-Plan $Levers) {
      if ($x.type -eq 'keys') { foreach ($k in $x.set.Keys) { $now["$($x.sec)/$k"] = $x.set[$k] } } elseif ($x.type -eq 'wait') { $sec += $x.seconds }
      elseif ($x.type -eq 'mark' -and $x.label -match '^(\w+) \d+ (on|off)$') { $l = $Levers | Where-Object name -eq $Matches[1]; $w = $l.($Matches[2]); foreach ($k in $now.Keys) { $v = $(if ($null -ne $w.$k) { $w.$k } else { $rest[$k] }); if ($now[$k] -ne $v) { $out += "$($x.label): $k is $($now[$k])" } } }
    }
    "$($out -join '; '); $sec s"
  }
  $h = & $walk @($own | Where-Object scene -eq 'heavy'); $lo = & $walk @($own | Where-Object scene -eq 'low'); Ok "own list: every block has its keys (heavy: $h; low: $lo)" ($h -match '^start ; \d+ s$' -and $lo -match '^start 3; \d+ s$')

  # the queue, with flights that only write what a flight writes
  $q = Join-Path $T 'q'; $lane = Join-Path $q 'lane'; $runs = Join-Path $q 'runs'; $trial = Join-Path $q 'pkg'; foreach ($d in $lane, $runs, (Join-Path $trial 'files\components\dcsqvcull')) { [void](New-Item -ItemType Directory $d) }
  [IO.File]::WriteAllText((Join-Path $trial 'release-manifest.json'), '{"commit":"abc123"}'); [IO.File]::WriteAllText((Join-Path $trial 'files\components\dcsqvcull\DcsQvCullPayload.dll'), 'p')
  $fake = @'
param([string]$Trial, [string]$Commit, [string]$Repo, [string]$Census, [string]$Starts, [string]$Mission, [string]$Scene, [string]$List, [string]$Cores, [string]$Part, [string]$First, [switch]$Lever, [switch]$PreflightOnly, [switch]$DryRun)
$item = (Split-Path $PSCommandPath -Leaf) -replace '^fly-r12-|\.ps1$'; if ($Mission -and $item -eq 'ccull') { $item = "ccull-$(if ($Lever) { 'lever-' })$Mission" }; if ($Cores) { $item = "levers-$Scene-${Cores}cores" }
$r = Join-Path $PSScriptRoot '..'; Add-Content (Join-Path $r 'flown.txt') "$item $Census$Part$(if ($First) { 'first' })$(if ($Scene -eq 'low') { @((Get-Content $List -Raw | ConvertFrom-Json).levers.name) -join '+' })"
$how = $(try { (Get-Content (Join-Path $r 'how.json') -Raw | ConvertFrom-Json).$item } catch { '' }); $k = 1; while (Test-Path (Join-Path $r "runs\20261221-23$($k.ToString('00'))")) { $k++ }
if ($how -eq 'refused') { 'FAIL payload holds x'; exit 2 }
if ($item -like 'ccull*' -and (Test-Path (Join-Path $PSScriptRoot 'skip-ccull.flag'))) { 'ccull put off'; exit 1 }
$rd = Join-Path $r "runs\20261221-23$($k.ToString('00'))"; $arm = Join-Path $rd "rig\$($item)_x"; [void](New-Item -ItemType Directory $arm -Force); Set-Content (Join-Path $rd 'as-found.json') '{}'
$tried = @(Get-Content (Join-Path $r 'flown.txt') | Where-Object { $_ -like "$item *" }).Count
if ($how -eq 'nocockpit' -or ($how -eq 'late' -and $tried -eq 1)) { Set-Content (Join-Path $rd 'steps-agent.log') 'FINISH DONE'; Set-Content (Join-Path $arm 'run.json') '{"error":"headset not awake"}'; exit 5 }
Set-Content (Join-Path $arm 'marks.tsv') "time`tqpc`tlabel`nx`t1`torbit"; Set-Content (Join-Path $rd 'steps-agent.log') $(if ($how -eq 'notback') { 'x' } else { 'FINISH DONE' })
if ($item -in 'nightgains', 'gpumap' -and $how -ne 'notrace') { [void](New-Item -ItemType Directory (Join-Path $arm 'etw-cpu')); Set-Content (Join-Path $arm 'etw-cpu\trace.etl') 'x'; Set-Content (Join-Path $arm 'etw-cpu\status.json') '{"ok":true,"seconds":30,"sizeMb":1197.0,"why":""}' }
if ($Cores) {
  Set-Content (Join-Path $rd 'readout-levers.json') '{"levers":[{"name":"recorders","verdict":"OPEN","why":"x","faults":[],"ft":{"mean":0.42,"dn":0.21,"up":0.63,"n":10}}]}'
  Set-Content (Join-Path $arm 'run.json') "{`"dcsAffinity`":{`"asked`":`"0xFFF`",`"set`":`"0xFFF`",`"atMission`":`"0xFFF`",`"atClose`":`"$(if ($how -eq 'lost') { '0xFFFF' } else { '0xFFF' })`"}}"
  Set-Content (Join-Path $arm 'DcsQvCull.log') '20:00:00.000 threads: worker placement (selective, mode 2): our threads on 0x0fcf'
}
if ($item -eq 'fgoffset') {
  $vb = { param($b, $g, $f) "20:00:00.000 vb spread: 5.0 s block=$b stride=256 passes=0x5 timing=35 | frames=$g | gpu frames=$g dropped=0 gbuffer_ms=3.0 billboard_ms=0.9 (36.0 draws/f) | flat time-passes=0x0 flat_ms=0.5 (5.2 passes/f) flat_billboard_ms=$f (56.0 draws/f) packed=100 (50.0/f) pack-stock=0" }
  Set-Content (Join-Path $arm 'DcsQvCull.log') @((& $vb 0 900 '9.0000'), (& $vb 911 300 '0.2000'), (& $vb 911 100 '0.2800'), (& $vb 912 200 '0.1000'))
  if ($how -ne 'fgon') { Set-Content (Join-Path $arm 'ofxr-bridge-flight-1.log') 'seq=1 ms=1.0 tid=1 phase=I op=live_settings result=228 dur_us=0 a=6 b=2 c=1' }
}
if ($how -eq 'bluescreen') { Add-Content (Join-Path $r 'events.txt') "$((Get-Date).ToString('o')) driver event, nvlddmkm 153" }
. (Join-Path $env:NIGHT_HERE 'candidate.ps1'); Write-Last (Join-Path $PSScriptRoot "$item\last-$item.json") $item $rd $(if ($how -eq 'fail') { 'FAIL' } else { 'PASS' }) $Trial ''
exit $(if ($how -eq 'crash') { 5 } else { 0 })
'@
  $env:NIGHT_HERE = $here; $script:qi = 0; $script:levers = '{"levers":[]}'; $script:ring = 1; $script:queue = Join-Path $here 'night-1221.ps1'
  function Run-Queue($How, [string[]]$More = @(), [string]$Ready = '') {
    $script:qi++; Remove-Item (Join-Path $q 'live'), $runs, (Join-Path $q 'flown.txt'), (Join-Path $q 'events.txt') -Recurse -Force -ErrorAction SilentlyContinue; [void](New-Item -ItemType Directory (Join-Path $q 'live'), $runs)
    foreach ($s in 'eifflight', 'nightgains', 'ah64hud', 'fgoffset', 'ccull', 'gpumap', 'levers', 'fgpace', 'fgring') { Set-Content (Join-Path $q "live\fly-r12-$s.ps1") $fake }
    Set-Content (Join-Path $q 'live\skip-ccull.flag') 'x'; Set-Content (Join-Path $q 'events.txt') ''; Set-Content (Join-Path $q 'how.json') ($How | ConvertTo-Json); $rf = Join-Path $q 'ready.txt'; Set-Content $rf $Ready; Set-Content (Join-Path $q 'levers.json') $script:levers; if ($script:ring) { Set-Content (Join-Path $q 'live\readout_fgring.py') "import sys; print('x'); sys.exit($($script:ring - 1))" }
    $o = & pwsh -NoProfile -File $script:queue -Trial $trial -Commit abc123 -Live (Join-Path $q 'live') -Lane $lane -Runs $runs -Repo $q -List (Join-Path $q 'levers.json') -TestReady $rf -TestEvents (Join-Path $q 'events.txt') -DcsName 'Night1221Dcs' -WaitClearSec 1 @More *>&1 | Out-String; $c = $LASTEXITCODE
    @{ out = $o; code = $c; flown = @(Get-Content (Join-Path $q 'flown.txt') -ErrorAction SilentlyContinue); sum = [string](Get-ChildItem (Join-Path $q 'live\night-1221-*.md') | Select-Object -Last 1 | Get-Content -Raw) }
  }
  $r = Run-Queue @{}; Ok 'queue: the order, the census key' (($r.flown -join '|') -eq 'eifflight |ah64hud |nightgains TerrainHold/WithSkip=1|fgpace |gpumap |fgoffset |levers-heavy-6cores |fgring first' -and $r.out -match '(?s)fgpace [^\n]*\n[^\n]*the core ends here: \d+ min[^\n]*\n[^\n]*gpumap .*sps ')
  Ok 'six cores: held, the cost, the placement line' ($r.sum -match 'DCS held to 0xFFF from start to close' -and $r.sum -match 'they COST fps; frame interval on minus off \+0\.42 ms \(\+0\.21 to \+0\.63, 10 pairs\)' -and $r.sum -match 'placement there: .*0x0fcf'); Ok 'glass cockpit: its trace is named' ($r.sum -match 'CPU trace \(gpumap\): kept')
  $r2 = Run-Queue @{ 'levers-heavy-6cores' = 'lost' } @('-Only', 'sixcores'); Ok 'six cores: a lost affinity is said' ($r2.sum -match 'NOT HELD')
  Ok 'queue: no bench file, so ccull is named and not flown' ($r.sum -match 'bench \| no .*NOT RUN' -and $r.sum -match 'ccull-lever \| no .*NOT FLOWN: the image test on this GPU could not run' -and $r.code -eq 1 -and (Test-Path (Join-Path $q 'live\skip-ccull.flag'))); Ok 'queue: an empty lever list is said' ($r.sum -match 'lever slots: the list .* is empty')
  Ok 'riders: the trees per view, frame-weighted, too few frames named' ($r.sum -match 'shadows F1: flat_billboard_ms 0\.220 \(400 timed frames, 56\.0 draws a frame, 50\.0 packed\), the line is 0\.26: under it; frame generation paused' -and $r.sum -match 'shadows F2: NO DATA \(200 timed frames\)')
  Ok 'riders: the trace is named with its path' ($r.sum -match 'CPU trace \(nightgains\): kept, not read, 30 s, 1197.* MB, .*etw-cpu\\trace\.etl')
  $r = Run-Queue @{ nightgains = 'notrace'; fgoffset = 'fgon' } @('-Only', 'nightgains,fgoffset'); Ok 'riders: no trace and frame generation on are said, the queue goes on' ($r.flown.Count -eq 2 -and $r.code -eq 0 -and $r.sum -match 'CPU trace \(nightgains\): NOT CAPTURED' -and $r.sum -match 'NOT confirmed as paused')
  $r = Run-Queue @{ eifflight = 'fail'; nightgains = 'crash' } @('-Only', 'eifflight,nightgains,gpumap'); Ok 'queue: a failed flight and a crash in the mission do not stop it and do not fly again' ($r.flown.Count -eq 3 -and $r.sum -match 'eifflight \| yes .*FAIL')
  $r = Run-Queue @{ eifflight = 'late' } @('-Only', 'eifflight,gpumap'); Ok 'queue: a start without cockpit flies once more' ($r.flown.Count -eq 3 -and $r.sum -match 'eifflight \| yes .*PASS' -and $r.code -eq 0)
  $r = Run-Queue @{ eifflight = 'nocockpit' } @('-Only', 'eifflight,gpumap'); Ok 'queue: twice without cockpit is named, then on' ($r.flown.Count -eq 3 -and $r.sum -match 'did not reach the cockpit twice .*headset not awake')
  $r = Run-Queue @{ eifflight = 'refused' } @('-Only', 'eifflight,gpumap'); Ok 'queue: refused by its pre-flight: named, no second try' ($r.flown.Count -eq 2 -and $r.sum -match 'eifflight \| no .*FAIL payload')
  $r = Run-Queue @{ nightgains = 'notback' }; Ok 'queue: the PC not put back stops it' ($r.flown.Count -eq 3 -and $r.code -eq 2 -and $r.sum -match 'did not put the PC back' -and $r.sum -match 'gpumap .*the night was stopped')
  $r = Run-Queue @{ nightgains = 'bluescreen' }; Ok 'queue: a driver event stops it for good' ($r.flown.Count -eq 3 -and $r.code -eq 2 -and $r.sum -match 'STOPPED: 1 new driver event')
  $r = Run-Queue @{} @() 'UnrealEditor is running: Unreal is open'; Ok 'queue: a program in the way: no start, named' ($r.flown.Count -eq 0 -and $r.code -eq 3 -and $r.sum -match 'UnrealEditor')
  $r = Run-Queue @{} @('-StopAt', (Get-Date).AddMinutes(15).ToString('HH:mm'), '-Only', 'eifflight,ah64hud'); Ok 'queue: -StopAt leaves out what would end later, named' (($r.flown -join '|') -eq 'ah64hud ' -and $r.sum -match 'after -StopAt')
  # the bench's word opens and closes the ccull flights; the flag is back behind them
  $bd = Join-Path $q 'native\dcsqvcull\tools\compute_cull_bench'; [void](New-Item -ItemType Directory $bd); $te = Join-Path $q 'artifacts\native\dcsqvcull\test'; [void](New-Item -ItemType Directory $te); Set-Content (Join-Path $te 'test_main.exe') 'x'
  $exe2 = Join-Path $q 'tm.cmd'; $tm = { param($Hw) Set-Content $exe2 "@echo off`r`nif defined QV_DLSS_VALIDATE_ONLY (echo   dlss rig: hardware device x& echo   d3d11 on a compute UAV bind: the OM target unbound in 3 of 4 x& exit /b 0)`r`nif not defined QV_CCULL_HW exit /b 9`r`necho      200 views: $Hw differ`r`nif not $Hw==0 (echo FAIL images& echo 1 failure^(s^), 0 skipped& exit /b 1)`r`necho 0 failure^(s^), 0 skipped" }
  [IO.File]::WriteAllBytes((Join-Path $trial 'files\components\dcsqvcull\DcsQvCullPayload.dll'), [Text.Encoding]::Unicode.GetBytes("KeyA`0ComputeCull`0"))
  $script:levers = '{"levers":[{"name":"a1","scene":"low","off":{"D3D/KeyA":"0"},"on":{"D3D/KeyA":"1"},"minutes":4},{"name":"cc","scene":"low","off":{"D3D/ComputeCull":"0"},"on":{"D3D/ComputeCull":"3"},"minutes":4,"start":{"D3D/ComputeCull":"3"}}]}'
  foreach ($w in @(@(0.70, 0, 'ccull-lever-low |levers a1+cc', ''), @(0.80, 0, 'ccull-lever-low |levers a1+cc', ''), @(0.70, 2, 'levers a1', 'image test on this GPU failed \(FAIL images'), @(0.70, -1, 'levers a1', 'image test on this GPU has not run'))) {
    Set-Content (Join-Path $bd 'run-observer-perf.ps1') "param(`$Exe, `$Log, `$WaitSec) foreach (`$t in 'cold', 'warm') { foreach (`$n in 1..3) { `"ccull perf: DCS mix, split filter, 9 model draws first, as flown 12-16 `$t run `${n}: own clock 0.0400 ms a frame (worst`"; `"ccull perf: DCS mix, split filter, 9 model draws first, small-draw skip `$t run `${n}: own clock $((0.04 * $w[0]).ToString('0.0000', [Globalization.CultureInfo]::InvariantCulture)) ms a frame (worst`" } }; exit 0"
    & $tm $w[1]; $r = Run-Queue @{} @('-TestExe', $exe2, '-Only', "bench,$(if ($w[1] -ge 0) { 'cullhw,' })w10,ccull-lever,levers-low")
    Ok "queue: bench ratio $($w[0]), $($w[1]) views differ (-1: not run): $($w[2]); the flag is back" (($r.flown -join '|') -eq $w[2] -and $r.sum -match 'w10 \| bench .*unbound in 3 of 4 on the real GPU; no check failed' -and (-not $w[3] -or ($r.sum -match "ccull-lever \| no .*$($w[3])" -and $r.sum -match "LEVER NOT FLOWN cc: .*$($w[3])")) -and (Test-Path (Join-Path $q 'live\skip-ccull.flag')) -and -not (Test-Path (Join-Path $q 'live\skip-ccull.flag.night-1221')))
  }
  $script:levers = '{"levers":[]}'
  $sd = Join-Path $q 'native\dcsqvcull\tools\sps_bench'; $sx = Join-Path $q 'sps-bench'; [void](New-Item -ItemType Directory $sd, $sx); foreach ($x in 'sps_bench.exe', 'low_f2.sps', 'low_f1.sps', 'ramp_f2.sps', 'ramp_f1.sps') { Set-Content (Join-Path $sx $x) 'x' }
  $sps = { param($Save, $Code) Set-Content (Join-Path $sd 'run.ps1') "param(`$Dir, `$Scenes, `$WaitSec) foreach (`$p in 'lr', 'pf') { foreach (`$x in `$Scenes -split ',') { `"== `$x, pair `$p, offset 1`"; 'X      2.0000   2.1000   +$Save [+0.0000, +0.9000]     0.1000'; 'X0     2.0000   2.1000   +0.0100 [+0.0000, +0.9000]     0.1000' } }; exit $Code" }
  & $sps '0.0100' 0; $r = Run-Queue @{} @('-Only', 'sps'); Ok 'queue: sps_bench far from the line: the ramp scenes are left out' ($r.sum -match 'ramp scenes left out' -and $r.code -eq 0)
  & $sps '0.2500' 0; $r = Run-Queue @{} @('-Only', 'sps'); Ok 'queue: near the line the ramp scenes run too' ($r.sum -match 'the ramp scenes too')
  & $sps '0.0100' 7; $r = Run-Queue @{} @('-Only', 'sps'); Ok 'queue: a crashed sps_bench is named' ($r.sum -match 'NOT SOUND: exit 7')
  Set-Content (Join-Path $sd 'run.ps1') "Add-Content '$(Join-Path $q 'events.txt')' `"`$((Get-Date).ToString('o')) driver event, nvlddmkm 153`"; exit 0"; Set-Content (Join-Path $q 'native\dcsqvcull\tools\compute_cull_bench\run-observer-perf.ps1') (Get-Content (Join-Path $sd 'run.ps1')); $r = Run-Queue @{} @('-Only', 'bench,gpumap'); Ok 'queue: a driver event in a bench is named, the queue goes on' (($r.flown -join '|') -eq 'gpumap ' -and $r.sum -match 'ATTENTION: \d new driver event')
  Set-Content (Join-Path $sd 'run.ps1') 'Start-Process ping.exe "-n 61 127.0.0.77" -NoNewWindow -Wait'; $nq = (Get-Content (Join-Path $here 'night-1221.ps1') -Raw) -replace "(sps = @\{[^}]*limit = )15", '${1}0.05'; $np = Join-Path $here 'night-1221-limit-test.ps1'; [IO.File]::WriteAllText($np, $nq)
  try { $script:queue = $np; $r = Run-Queue @{} @('-Only', 'gpumap,sps') } finally { $script:queue = Join-Path $here 'night-1221.ps1'; Remove-Item $np }
  Ok 'queue: a bench that hangs is ended at its limit with what it started, the queue goes on' ($r.sum -match 'ENDED after its limit' -and $r.flown.Count -eq 1 -and -not @(Get-CimInstance Win32_Process -Filter "Name='PING.EXE'" | Where-Object { $_.CommandLine -match '127\.0\.0\.77' }).Count)
  $script:levers = '{"levers":[]}'; $script:ring = 2; $r = Run-Queue @{} @('-Only', 'fgoffset,fgring'); Ok 'queue: an fgoffset start that cannot stand for the 0: fgring flies both, said' (($r.flown -join '|') -eq 'fgoffset |fgring ' -and $r.sum -match 'both are flown'); $script:ring = 1
  $r = Run-Queue @{} @('-StopAt', (Get-Date).AddMinutes(34).ToString('HH:mm'), '-Only', 'eifflight,fgpace,fgring'); Ok 'queue: the plan shows the cut; behind it only what fits' ($r.out -match '(?s)over at.*eifflight.*-StopAt \d\d:\d\d cuts here.*fgpace .*cut' -and ($r.flown -join '|') -eq 'eifflight |fgpace pacing|fgring ' -and $r.sum -match 'pacing alone')
  Set-Content $f '{"levers":[{"name":"st","scene":"low","off":{"D3D/StereoTerrain":"0"},"on":{"D3D/StereoTerrain":"1"},"minutes":4},{"name":"cc","scene":"low","off":{"D3D/ComputeCull":"0"},"on":{"D3D/ComputeCull":"3"},"minutes":4},{"name":"cd","scene":"heavy","off":{"D3D/ComputeCull":"1"},"on":{"D3D/ComputeCull":"3"},"start":{"D3D/ComputeCull":"1"},"minutes":4}]}'
  $x = @(Read-Levers $f); Ok 'list: the compute cull must be on at the start and never shares one with stereo' ($x[0].why -match 'stands aside' -and $x[1].why -match 'when DCS starts' -and -not $x[2].why)
  $ast = [Management.Automation.Language.Parser]::ParseFile((Join-Path $here 'night-1221.ps1'), [ref]$null, [ref]$null); foreach ($n0 in 'Read-FlowScore', 'Get-FlowVerdict') { . ([scriptblock]::Create($ast.Find({ param($n) $n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq $n0 }, $true).Extent.Text)) }
  $fl = { param($K, $I, $E) Read-FlowScore @("1/1   key 0    mean of  5: image  6.500 (better in 0/5)  edge  6.800 (better in 0/3)  uncovered -  detail  1.000 (better in 0/5)", "1/1   key $K   mean of  5: image  $I (better in 5/5)  edge  $E (better in 3/3)  uncovered -  detail  1.000 (better in 0/5)") }
  Ok 'flow input: 0260 by edge, 0261 by the night, neither with a worse day' ((Get-FlowVerdict '64' (& $fl 64 '6.600' '6.100') (& $fl 64 '6.500' '6.700')) -match '^GO: image night \+0.100, day 0.000, edge -0.400' -and (Get-FlowVerdict '64' (& $fl 64 '6.4' '6.1') (& $fl 64 '6.6' '6.1')) -match '^NO-GO' -and (Get-FlowVerdict '128' (& $fl 128 '6.4' '6.9') (& $fl 128 '6.5' '6.9')) -match '^GO' -and (Get-FlowVerdict '128' (& $fl 128 '6.6' '6.1') (& $fl 128 '6.5' '6.1')) -match '^NO-GO' -and (Get-FlowVerdict '128' @{} @{}) -match '^NO DATA')
  $fx = Join-Path $q 'artifacts\native\ofxr-djules75'; [void](New-Item -ItemType Directory $fx, (Join-Path $q 'tools\bench') -Force); Set-Content (Join-Path $fx 'xrfg_flow_input_tests.exe') 'x'
  Set-Content (Join-Path $q 'tools\bench\fg_flow_input.py') 'import sys; print("no card"); sys.exit(1)'
  foreach ($x in '1937\rig\latehelm_oh58best_1220-1938_off\tap\cap01_oh58_still', '1937\rig\latehelm_oh58best_1220-1938_off\tap\cap02_oh58_yaw1', '1937\rig\latehelm_oh58best_1220-1938_off\tap\cap03_oh58_yaw2', '1859\rig\latehelm_stereo_1220-1900_off\tap\cap01_st_yaw1', '1859\rig\latehelm_stereo_1220-1900_off\tap\cap02_st_yaw2', '1546\rig\latehelm_oh58best_1220-1548_off\tap\cap01_oh58_yaw1', '1546\rig\latehelm_a10best_1220-1548_off\tap\cap00_a10_still') { [void](New-Item -ItemType Directory (Join-Path $q "motion-study\fg-diag\runs\20261220-$x")) }
  $r = Run-Queue @{} @('-Only', 'flowin,gpumap'); Ok 'queue: a failed flow input bench names both backends and the queue goes on' ($r.sum -match 'flowin \| bench .*0260 nvidia NO DATA \(night: exit 1: no card\); 0261 fidelityfx-gpu NO DATA' -and $r.flown.Count -eq 1)
  # what a crash left
  $c = New-Case; $lv = Join-Path $q 'live'; [void](Set-AxOff $c.f (Join-Path $lv 'autoexec-night.json') $c.b); Move-Item (Join-Path $lv 'skip-ccull.flag') (Join-Path $lv 'skip-ccull.flag.night-1221')
  & pwsh -NoProfile -File (Join-Path $here 'night-1221.ps1') -RestoreOnly -Live $lv *>&1 | Out-Null; Ok 'the next start puts autoexec.cfg and the flag back first' ($LASTEXITCODE -eq 0 -and (Get-AxSha $c.f) -eq $c.s -and (Test-Path (Join-Path $lv 'skip-ccull.flag')))
} finally { Get-Process Night1221Dcs -ErrorAction SilentlyContinue | Stop-Process -Force; Start-Sleep -Milliseconds 300; Remove-Item -LiteralPath $T -Recurse -Force -ErrorAction SilentlyContinue }
Write-Host "$($script:n) checks, $($script:bad) failed"; exit $(if ($script:bad) { 1 } else { 0 })
