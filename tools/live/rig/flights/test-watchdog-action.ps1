#Requires -Version 7
# r9c: offline test of the rig's 'watchdog' action (run-scenario-fgdiag.ps1 and its .next twin), no DCS: the action's own code
# block is cut out of the runner and run on synthetic starts (test_readout_block5.py's fixtures, written by a small python
# helper) with the live logs faked by files. Checks: OK start -> no throw, <run>\early\early.txt "exit 0"; ABORT start (no SWITCH
# line) -> throws "watchdog ABORT (INVALID): ..."; the snapshot holds marks.tsv with "early-now", DcsQvCull.log, dcs.log, the OFXR
# flight log and the Cheeky log.   pwsh -NoProfile -File test-watchdog-action.ps1   (exit 0 = all pass)
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$fails = 0; $passes = 0
function Check([bool]$ok, [string]$what) { if ($ok) { $script:passes++; Write-Host "PASS $what" } else { $script:fails++; Write-Host "FAIL $what" } }
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("wdact_" + [guid]::NewGuid().ToString('N').Substring(0, 8)); New-Item -ItemType Directory $tmp | Out-Null
$py = @'
import os, sys, json, datetime as dt
sys.path.insert(0, sys.argv[1])
sys.argv = [sys.argv[0]] + sys.argv[2:]
out = sys.argv[1]
import io, contextlib
with contextlib.redirect_stdout(io.StringIO()):
    _exit = sys.exit; sys.exit = lambda *a: None   # the module runs its own tests and calls sys.exit at the end
    import test_readout_block5 as t                 # (output dropped): the fixtures are what we need
    sys.exit = _exit
# the fixture moved to today: block 4 of 24 is running now (the rig's snapshot uses the real clock)
now = dt.datetime.now(); t.DAY = dt.datetime(now.year, now.month, now.day)
t.T_AA = now.hour * 3600 + now.minute * 60 + now.second - (90 + 40 * 3 + 25); t.T0 = t.T_AA - 20
ENG = [(t.T_AA + 5, t.ENG[0][1])]
ENGS = ENG + t.switch_lines() + [(t.T_AA + 130, t.PROBE[0][1])]
for name, lines, cheeky in (('ok', ENGS, True), ('abort', ENG, True)):
    rig = os.path.join(out, name); os.makedirs(rig)
    d = t.build(rig, 'submit', n=24, lines=lines)
    if cheeky:
        t.cheeky(d, [(t.T_AA - 60, 'CheekyFoveatedDLSS engaged')])
    print(name + '\t' + d)
'@
$pf = Join-Path $tmp 'mk.py'; [IO.File]::WriteAllText($pf, $py)
$made = @{}
$raw = @(& py -3 $pf $Live $tmp 2>&1)
foreach ($l in $raw) { $p = "$l" -split "`t"; if ($p.Count -eq 2 -and $p[0] -in 'ok', 'abort') { $made[$p[0]] = $p[1] } }
if ($made.Count -ne 2) { Write-Host "FAIL fixture: $(($raw | Select-Object -Last 6) -join ' | ')"; exit 1 }

foreach ($runner in @('run-scenario-fgdiag.ps1', 'run-scenario-fgdiag.next.ps1')) {
  $rp = Join-Path $Live "..\..\motion-study\fg-diag\tools\$runner"
  $src = [IO.File]::ReadAllText($rp)
  $a = $src.IndexOf("    'watchdog' {"); $b = $src.IndexOf("    'devini' {")
  if ($a -lt 0 -or $b -lt $a) { Check $false "$runner has a 'watchdog' action"; continue }
  $body = $src.Substring($a, $b - $a).Trim()
  $body = $body.Substring($body.IndexOf('{') + 1); $body = $body.Substring(0, $body.LastIndexOf('}'))
  $fn = [scriptblock]::Create("param(`$RunDir, `$Rec, `$A)`n$body")
  foreach ($case in 'ok', 'abort') {
    # the "live" files: a copy of the fixture's logs where the rig would find them, the fixture's run folder without them
    $arm = $made[$case]; $run = Join-Path $tmp "$runner-$case-run"; Copy-Item -LiteralPath $arm -Destination $run -Recurse
    $liveDir = Join-Path $tmp "$runner-$case-live"; New-Item -ItemType Directory $liveDir | Out-Null
    $QvLog = Join-Path $liveDir 'DcsQvCull.log'; Move-Item (Join-Path $run 'DcsQvCull.log') $QvLog
    $DcsLog = Join-Path $liveDir 'dcs.log'; Move-Item (Join-Path $run 'dcs.log') $DcsLog
    Add-Content -LiteralPath $DcsLog -Value "$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss').000 INFO    WWT (Main): F-4E-45MC"
    $copy = Join-Path $tmp "$runner-$case-copy"; New-Item -ItemType Directory (Join-Path $copy 'ofxr') -Force | Out-Null
    Set-Content -LiteralPath (Join-Path $copy 'ofxr\ofxr-bridge-flight-20261208-125900-pid1.log') -Value 'seq=1 ms=1.0 tid=1 phase=I op=app_begin_frame result=0 dur_us=0 a=0 b=0 c=0'
    Remove-Item (Join-Path $run 'cheeky') -Recurse -Force -ErrorAction SilentlyContinue   # the Cheeky log comes from TEMP like the real one
    $env:TEMP = Join-Path $tmp "$runner-$case-temp"; New-Item -ItemType Directory $env:TEMP | Out-Null
    Copy-Item (Join-Path $arm 'cheeky\CheekyFoveatedDLSS-Standalone.log') (Join-Path $env:TEMP 'CheekyOpenXR-1-1.log')
    $script:notes = @()
    function Note([string]$s) { $script:notes += $s }
    function Read-Shared([string]$p) { try { [IO.File]::ReadAllText($p) } catch { '' } }
    function Write-Utf8([string]$p, [string]$t) { [IO.File]::WriteAllText($p, $t, (New-Object Text.UTF8Encoding($false))) }
    $rec = [ordered]@{ run = "$case"; arm = 'submit'; started = (Get-Date).AddMinutes(-10).ToString('s') }
    # the snapshot's "now" is the real clock; the fixture's day is 2026-12-08: the readers judge the windows closed by the marks
    $act = [pscustomobject]@{ do = 'watchdog'; reader = (Join-Path $Live 'readout_block5.py'); item = 'submit' }
    $threw = $null
    try { & $fn $run $rec $act } catch { $threw = "$_" }
    $ed = Join-Path $run 'early'
    $et = Get-Content -LiteralPath (Join-Path $ed 'early.txt') -Raw -ErrorAction SilentlyContinue
    Check ((Test-Path (Join-Path $ed 'DcsQvCull.log')) -and (Test-Path (Join-Path $ed 'dcs.log')) -and (Test-Path (Join-Path $ed 'ofxr-bridge-flight-20261208-125900-pid1.log')) -and (Test-Path (Join-Path $ed 'cheeky\CheekyOpenXR-1-1.log')) -and ((Get-Content (Join-Path $ed 'marks.tsv') -Raw) -match "`tearly-now")) "$runner ${case}: snapshot holds the live logs, the OFXR flight log, the Cheeky log and the early-now mark"
    if ($case -eq 'ok') { Check (-not $threw -and $et -match '^exit 0' -and $rec.watchdog.exit -eq 0) "$runner ok: no abort, early.txt exit 0 ($(($et -split "`n")[1]))" }
    else { Check ($threw -like 'watchdog ABORT (INVALID): *SubmitThreadPause did not act*' -and $rec.watchdog.exit -eq 3) "$runner abort: throws '$threw'" }
  }
}
Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
Write-Host "`n$passes passed, $fails failed"
exit $(if ($fails) { 1 } else { 0 })
