"""Makes run-scenario-fgdiag.ps1 from validation-08's runner (read only) with the fg-diag changes:
  capturex + "fgdiag": {...}   also writes <run>\\tap\\fgdiag.txt (OFXR 0129's trigger) with the capture's own delay_ms
  action 'enginedump' {dump}  [Perception] CockpitMotionDump=<dump> in the scenario's engineDevIni (the module reloads it)
  scenario "engineDevIni"     after the apply: that file = the deployed DcsQvCull.ini, [Dev] paths emptied, dump 0
  Stop-RigFlight              the module's cockpit_motion dumps of this flight moved to <run>\\engine-dump

Writes run-scenario-fgdiag.generated.ps1 (or --to <file>), NEVER run-scenario-fgdiag.ps1 nor its .next copy
(app/rig hygiene 2026-12-07): the runner in use has many hand edits since this generator (abort log, BSOD safety,
restart legs, ...) and regenerating over it would lose them. To use generated output, merge it into
run-scenario-fgdiag.next.ps1 by hand and swap with swap-next.ps1.
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.abspath(os.path.join(HERE, '..', '..', '..', 'validation-08', 'tools', 'run-scenario-v8.ps1'))
DST = os.path.join(HERE, 'run-scenario-fgdiag.generated.ps1')
if '--to' in sys.argv:
    DST = os.path.abspath(sys.argv[sys.argv.index('--to') + 1])
PROTECTED = [os.path.join(HERE, n) for n in ('run-scenario-fgdiag.ps1', 'run-scenario-fgdiag.next.ps1')]
if any(os.path.normcase(os.path.realpath(DST)) == os.path.normcase(os.path.realpath(p)) for p in PROTECTED):
    sys.exit(f'REFUSED: {DST} is the runner in use (or its .next copy), which has hand edits this generator does not '
             'know. Write elsewhere (default run-scenario-fgdiag.generated.ps1) and merge by hand.')
s = open(SRC, 'rb').read().decode('utf-8')
crlf = '\r\n' in s
s = s.replace('\r\n', '\n')


def rep(old, new):
    global s
    n = s.count(old)
    assert n == 1, (n, old[:120])
    s = s.replace(old, new)


rep("""        Note "$($Rec.run) capturex ai=$($A.ai): crossing at $($crossAt.ToString('HH:mm:ss.fff')) from the $how (spawn line $($lineAt.ToString('HH:mm:ss.fff'))), capture '$($A.tag)' from $($startAt.ToString('HH:mm:ss.fff')) (delay $($A.delay_ms) ms)"
      }
      Arm-Capture (Join-Path $RunDir 'tap') $A $null""", """        Note "$($Rec.run) capturex ai=$($A.ai): crossing at $($crossAt.ToString('HH:mm:ss.fff')) from the $how (spawn line $($lineAt.ToString('HH:mm:ss.fff'))), capture '$($A.tag)' from $($startAt.ToString('HH:mm:ss.fff')) (delay $($A.delay_ms) ms)"
      }
      if ($A.fgdiag) {   # fg-diag (2026-11-26): OFXR 0129's diagnosis dump, armed with the capture's own delay
        $fl = @("delay_ms=$($A.delay_ms)", "tag=$($A.tag)"); foreach ($p in $A.fgdiag.PSObject.Properties) { $fl += "$($p.Name)=$($p.Value)" }
        $tapd = Join-Path $RunDir 'tap'; $tmp = Join-Path $tapd 'fgdiag.tmp'
        [IO.File]::WriteAllText($tmp, ($fl -join "`n") + "`n", [Text.Encoding]::ASCII); Move-Item -LiteralPath $tmp -Destination (Join-Path $tapd 'fgdiag.txt') -Force
        Note "$($Rec.run) fgdiag armed: $($fl -join ' ')"
      }
      Arm-Capture (Join-Path $RunDir 'tap') $A $null""")
rep("""    'capturex' {   # validation-08:""", """    'enginedump' {   # fg-diag: [Perception] CockpitMotionDump=<dump> in the developer ini (a new value starts a dump)
      if (-not $Script:EngineDevIni) { Note "$($Rec.run) enginedump skipped: no developer ini"; return }
      # a new request empties the module's dump folder (R91): an earlier request's files go to the run folder first
      foreach ($cm in @(Get-ChildItem -LiteralPath (Split-Path $QvLog -Parent) -Directory -Recurse -Filter 'cockpit_motion' -ErrorAction SilentlyContinue)) {
        $files = @(Get-ChildItem -LiteralPath $cm.FullName -File -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt [datetime]$Rec.started })
        if ($files.Count) { $ed = Join-Path $RunDir 'engine-dump'; New-Item -ItemType Directory -Force $ed | Out-Null; $files | Move-Item -Destination $ed -Force
          Note "$($Rec.run) engine motion dump: $($files.Count) earlier files moved from $($cm.FullName) to $ed" }
      }
      Edit-IniFile $Script:EngineDevIni 'Perception' ([pscustomobject]@{ CockpitMotionDump = [string]$A.dump })
      Note "$($Rec.run) engine motion dump requested: CockpitMotionDump=$($A.dump) in $Script:EngineDevIni"
    }
    'capturex' {   # validation-08:""")
rep("""    $copy = New-RigCopy $run $Sc $(if ($Option) { $OfxrLayerOn } else { $OfxrLayerTwin }) $rec
""", """    $copy = New-RigCopy $run $Sc $(if ($Option) { $OfxrLayerOn } else { $OfxrLayerTwin }) $rec
    $Script:EngineDevIni = $null
    if ($Sc.engineDevIni) {   # fg-diag: the developer ini = the deployed one as this apply wrote it, [Dev] paths emptied, no dump
      $dep = Join-Path $SavedGamesDcs 'Scripts\\DcsQvCull\\DcsQvCull.ini'; $ei = [string]$Sc.engineDevIni
      $depText = [IO.File]::ReadAllText($dep)
      $named = [regex]::Match($depText, '(?m)^IniPath=(.*)$').Groups[1].Value.Trim()
      if ($named -ine $ei) { Note "$RunName WARNING: the deployed ini's [Dev] IniPath is '$named', not $($ei): no engine dump" }
      else {
        $bytes = [IO.File]::ReadAllBytes($dep); $utf16 = ($bytes.Length -ge 2 -and $bytes[0] -eq 0xFF -and $bytes[1] -eq 0xFE)
        $t = [regex]::Replace($depText, '(?m)^(PayloadPath|IniPath)=.*$', '$1=')
        [IO.Directory]::CreateDirectory((Split-Path $ei -Parent)) | Out-Null
        if ($utf16) { [IO.File]::WriteAllText($ei, $t, [Text.Encoding]::Unicode) } else { Write-Utf8 $ei $t }
        Edit-IniFile $ei 'Perception' ([pscustomobject]@{ CockpitMotionDump = '0' })
        $Script:EngineDevIni = $ei
        $fm = [regex]::Match($t, '(?m)^CockpitMotionFocus=(\\d)').Groups[1].Value
        Note "$RunName developer ini $ei from the deployed one ($($t.Length) chars, CockpitMotionFocus=$(if ($fm) { $fm } else { 'absent' }), dump 0)"
      }
    }
""")
rep("""  Get-ChildItem -LiteralPath $md -File | ForEach-Object { Note "$($Rec.run) module file kept: $($_.Name) $($_.Length) bytes" }
""", """  Get-ChildItem -LiteralPath $md -File | ForEach-Object { Note "$($Rec.run) module file kept: $($_.Name) $($_.Length) bytes" }
  # fg-diag: the module's motion dumps of this flight (written by the module for this test) moved into the run folder
  foreach ($cm in @(Get-ChildItem -LiteralPath $modDir -Directory -Recurse -Filter 'cockpit_motion' -ErrorAction SilentlyContinue)) {
    $files = @(Get-ChildItem -LiteralPath $cm.FullName -File -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $t0 })
    if ($files.Count) { $ed = Join-Path $RunDir 'engine-dump'; New-Item -ItemType Directory -Force $ed | Out-Null; $files | Move-Item -Destination $ed -Force
      Note "$($Rec.run) engine motion dump: $($files.Count) files moved from $($cm.FullName) to $ed" }
  }
""")
if crlf:
    s = s.replace('\n', '\r\n')
open(DST, 'wb').write(s.encode('utf-8'))
print('written', DST)
