#Requires -Version 7
# lrp (2026-12-09): the left+right periphery one-pass CEILING, step 0 of the render-thread / GPU lever "pair the periphery
# views". In-start ABBA on the live engine developer key [Views] LrPeriphery (branch perf/f9-lr-periphery, DCSQV_DEV_RESEARCH
# payload, given to run-lrp.ps1 with -Payload; never the trial package's payload). Writes JSON only; starts nothing; no DCS, no
# GPU. Same shapes as gen-block5.ps1.
#   pwsh -NoProfile -File gen-lrp.ps1
# Output (next to this script): lrp\lrp.json, lrp\playlist.json, planLRP.json. Runner: run-lrp.ps1. Reader: readout_lrp.py.
# The key: 0 off; 1 = the right periphery's WORLD culled to its outer strip (cockpit kept); 2 = world AND cockpit culled to the
#   strip. Nothing fills the rest: the right periphery's picture is wrong on purpose (a timing-only ceiling).
# cap1 (2026-12-09, after the 1159 start): the first design flew the pilot FG regime, where every perf line said "capped 30.0 fps =
#   90/3": the frame interval is the FG cadence there and cannot fall, so its GO-TO-BUILD (frame interval B - A <= -1.25 ms) was
#   unreachable by construction. Now TWO starts (arms) of one scenario:
#   lrp    THE VERDICT, uncapped: FG OFF, DLSS as in the pilot profile (neuralRendering on, presets from the profile), the heavy
#          mission (@@HEAVY_MISSION@@, as submit: FG off ran uncapped ~22-23 ms there). Lead (F2 15 s, F1 10 s), settle 20 s,
#          key 0, A/A "aa 1" / "aa 2" (2 x 45 s), 16 blocks x 45 s off on on off on off off on (x2) with on = LrPeriphery 2 (marks
#          "block k off|on": the VERDICT segment, the pilot's criterion on the frame interval), 8 blocks x 45 s with on =
#          LrPeriphery 1 (marks "wblock k off|on": the world-only share, REPORT), then per state 0 and 2: key, mark "post <s>",
#          wait 8, shot + OpenXR capture (2 frames), wait 4, symbolised WPR 20 s (etwcap-sym.ps1), wait 30; "end".
#          The watchdog ABORTs this arm when its A/A is capped (capcheck.py: > 50 % of the A/A perf lines capped).
#   lrpfg  REPORT in the pilot FG regime (FG Nvidia auto factor, adaptive cadence, DLSS 5 on), the F-4E ramp: settle, A/A
#          (2 x 45 s), 8 blocks x 45 s of LrPeriphery 2 vs 0 (marks "block k off|on"), "end". Read: the headroom that moves
#          under a cap (render-thread cycles and busy %, DCS GPU busy ms per frame, ft p95, 1X / 2X / 3X cadence share, subs per
#          app frame); the frame interval is printed but judges nothing there.
$ErrorActionPreference = 'Stop'
$Live = $PSScriptRoot
$A = Split-Path (Split-Path $Live -Parent) -Parent        # ...\artifacts
$tplPath = Join-Path $Live 'template.json'
$Ramp = Join-Path $A 'gpu-review\live\missions\census_f4_germany_f2.miz'
foreach ($f in $tplPath, $Ramp) { if (-not (Test-Path -LiteralPath $f)) { throw "missing: $f" } }
$Utf8 = New-Object Text.UTF8Encoding($false)
$StartSec = 270           # the rig formula per DCS start (launch, prep, close), as gen-block5
$RunnerMin = 4            # the round's own minutes (backup, prep, finish), as gen-block5
$BlockSec = 45; $Settle = 20; $FgBlocks = 8
$Pat = @('off', 'on', 'on', 'off', 'on', 'off', 'off', 'on')
$Sec = 'Views'; $Key = 'LrPeriphery'
$LrpBranch = 'perf/f9-lr-periphery'; $LrpCommit = '4fe7723b'   # tip when this generator was written (2026-12-09); information only

function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in $More.Keys) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function Lead { @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
    (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 })) }
function KeyStep([string]$V) { Step 'engineini' @{ section = $Sec; set = [ordered]@{ $Key = $V } } }
function Set-Schedule($Arm, [object[]]$Steps, [int]$Extra = 0) {
  $i = 0; $w = 0
  foreach ($s in $Steps) { $i++; $s | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force; if ($s.do -eq 'wait') { $w += [int]$s.seconds } }
  $Arm.schedule = @($Steps)
  $Arm.seconds = [int](15 + $w + 5)
  $Arm | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int](5 + 15 + $w + $Extra)) -Force
}
function Set-TestFlags($s) {   # the user's rule for test flights: no Free VRAM, no monitor mode switch; DCS kept in front
  $s.profileOverrides | Add-Member -NotePropertyName freeVram -NotePropertyValue $false -Force
  $s.profileOverrides | Add-Member -NotePropertyName lowerMonitor -NotePropertyValue $false -Force
  foreach ($a in @($s.arms)) { if ($a.profileOverrides) { $a.profileOverrides | Add-Member -NotePropertyName freeVram -NotePropertyValue $false -Force; $a.profileOverrides | Add-Member -NotePropertyName lowerMonitor -NotePropertyValue $false -Force } }
  $s | Add-Member -NotePropertyName keepDcsFront -NotePropertyValue $true -Force
}
$script:cur = '0'
function Segment([string]$Prefix, [int]$N, [string]$OnValue) {
  $out = @()
  for ($i = 1; $i -le $N; $i++) {
    $w = $Pat[($i - 1) % $Pat.Count]; $v = $(if ($w -eq 'on') { $OnValue } else { '0' })
    if ($v -ne $script:cur) { $out += KeyStep $v; $script:cur = $v }
    $out += Step 'mark' @{ label = "$Prefix $i $w" }; $out += Step 'wait' @{ seconds = $BlockSec }
  }
  $out
}
function Preamble { $o = @(Lead) + @(Step 'mark' @{ label = 'settle' }) + @(Step 'wait' @{ seconds = $Settle }) + @(KeyStep '0')
  foreach ($k in 1, 2) { $o += Step 'mark' @{ label = "aa $k" }; $o += Step 'wait' @{ seconds = $BlockSec } }
  $o }

# ---- arm lrp: the verdict, FG off (uncapped), heavy mission -----------------------------------------------------------------
$script:cur = '0'
$st = @(Preamble)
$st += Segment 'block' 16 '2'      # the verdict: mode 2 (world + cockpit) against 0
$st += Segment 'wblock' 8 '1'      # REPORT: mode 1 (world only) against 0
foreach ($v in '0', '2') {         # outside the verdict windows: the strip culling pictured, and the WPR capture of the state
  if ($v -ne $script:cur) { $st += KeyStep $v; $script:cur = $v }
  $st += Step 'mark' @{ label = "post $v" }; $st += Step 'wait' @{ seconds = 8 }
  $st += Step 'shot' @{ name = "lrp_post_$v" }; $st += Step 'capture' @{ frames = 2; budget_mb = 400; tag = "lrp_post_$v" }; $st += Step 'wait' @{ seconds = 4 }
  $st += Step 'sidescript' @{ script = '@@LIVE@@\etwcap-sym.ps1'; name = "etw-wpr-$v"; seconds = 20; args = [ordered]@{ Profile = 'mainstacks' } }
  $st += Step 'wait' @{ seconds = 30 }
}
$st += KeyStep '0'                 # the key left off for the rest of the start (the close)
$st += Step 'mark' @{ label = 'end' }
# FG off, DLSS as the pilot has it (neuralRendering on: the template has it off); fpsLimit from the pilot profile (not Custom)
$profV = [ordered]@{ frameGen = 'Off'; neuralRendering = $true }
$armV = [pscustomobject][ordered]@{ name = 'lrp'; options = @($false); mission = '@@HEAVY_MISSION@@'; seconds = 0; schedule = @(); fgMode = 'normal'; profileOverrides = [pscustomobject]$profV }
Set-Schedule $armV $st 20

# ---- arm lrpfg: REPORT in the pilot FG regime, the ramp -------------------------------------------------------------------
$script:cur = '0'
$sf = @(Preamble)
$sf += Segment 'block' $FgBlocks '2'
if ($script:cur -ne '0') { $sf += KeyStep '0'; $script:cur = '0' }
$sf += Step 'mark' @{ label = 'end' }
$profF = [ordered]@{ frameGen = 'Nvidia'; frameGenFactor = 0; frameGenAdaptiveCadence = $true; neuralRendering = $true }   # gen-block5 'pilot'
$armF = [pscustomobject][ordered]@{ name = 'lrpfg'; options = @($false); mission = $Ramp; seconds = 0; schedule = @(); fgMode = 'normal'; profileOverrides = [pscustomobject]$profF }
Set-Schedule $armF $sf 20

# ---- the scenario (template.json + the block-5 standard developer ini) ------------------------------------------------------
$s = Get-Content -LiteralPath $tplPath -Raw | ConvertFrom-Json
$measures = ('lrp: the left+right periphery one-pass CEILING ([Views] LrPeriphery live; research payload). cap1 2026-12-09: TWO starts. (1) arm lrp, THE VERDICT, ' +
  'in an UNCAPPED regime: FG off, DLSS as in the pilot profile, the heavy mission; in-start ABBA 16 x 45 s (on = LrPeriphery 2: the right periphery''s world ' +
  'and cockpit culled to its outer strip) after a 90 s A/A, then 8 x 45 s with on = LrPeriphery 1 (world only: REPORT). Endpoint: the frame interval. ' +
  'GO-TO-BUILD: mean B - A <= -1.25 ms AND one-sided 95 % upper bound < -0.75 ms (the pilot''s criterion -1.0 / -0.5 plus 0.25 ms for the pairing''s own ' +
  'render-thread cost), A/A agrees, A/A NOT capped (<= 50 % of its perf lines capped, else INVALID / watchdog ABORT "capped: frame interval cannot move"), ' +
  'engaged in every B block, clean exit. NO-GO: two-sided 95 % interval entirely above -1.0 ms. Else NOT RESOLVED. (2) arm lrpfg, REPORT in the pilot FG regime ' +
  '(auto factor, adaptive cadence, DLSS 5) on the F-4E ramp: A/A + 8 x 45 s of LrPeriphery 2 vs 0; under the FG cap the frame interval cannot move, so the read ' +
  'is the headroom: render-thread cycles and busy %, DCS GPU busy ms per frame, ft p95, the 1X / 2X / 3X cadence share, subs per app frame. ' +
  'The right periphery''s picture is WRONG on purpose (nothing fills the culled part): timing only.')
$s.name = 'lrp'; $s.measures = $measures; $s.mission = '@@HEAVY_MISSION@@'
$s.cannotJudge = 'The look (the picture is wrong on purpose); the pairing''s own costs (render-thread pairing work, GPU ~0.8 ms upper estimate); scenes other than the heavy mission (verdict) and the ramp (FG report); a frame-interval gain under the FG cap (impossible by construction: the FG arm reports headroom).'
$pre = [ordered]@{
  General = [ordered]@{ Beeps = '0' }
  Log     = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }
  Suite   = [ordered]@{ HoldPose = '1' }
  D3D     = [ordered]@{ SmallExactLogSec = '2' }
  Views   = [ordered]@{ LrPeriphery = '0'; ThreeViews = '0' }
}
$s.engineIniPre = [pscustomobject]$pre
$s.sideEffects = @('DCS kept in front from FLY on (keepDcsFront, pilot 2026-12-08), no other input; simulated head and gaze',
  'pilot profile copy (freeVram off, lowerMonitor off); arm lrp: frame generation OFF, DLSS 5 on; arm lrpfg: frame generation on (Nvidia, auto factor, adaptive cadence), DLSS 5 on', 'the pilot profile re-applied after',
  "2 DCS starts: lrp (heavy mission, in-start ABBA 16 + 8 blocks x $BlockSec s) then lrpfg (ramp, $FgBlocks blocks x $BlockSec s), DCS kept in front", "key: [engine] [$Sec] $Key (0 / 2 in block, 0 / 1 in wblock)",
  'research payload (DCSQV_DEV_RESEARCH) from run-lrp.ps1 -Payload, deployed as the engine developer payload',
  'the right periphery is drawn WRONG on purpose while the key is on (timing-only ceiling)',
  'arm lrp: 2 shots + 2 OpenXR captures (states 0 and 2) and 2 x 20 s WPR captures with symbols (etwcap-sym.ps1, elevated, silent UAC)')
$s.profileOverrides.PSObject.Properties.Remove('frameGen'); $s.profileOverrides.PSObject.Properties.Remove('neuralRendering')   # per arm
$s | Add-Member -NotePropertyName fgMode -NotePropertyValue 'normal' -Force
$s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
$s | Add-Member -NotePropertyName arms -NotePropertyValue @($armV, $armF) -Force
$s | Add-Member -NotePropertyName flyOrder -NotePropertyValue @('lrp', 'lrpfg') -Force
$s.seconds = $armV.seconds
Set-TestFlags $s
$s | Add-Member -NotePropertyName abba -NotePropertyValue ([pscustomobject][ordered]@{ keys = @('lrp'); blocks = 16; wblocks = 8; fgBlocks = $FgBlocks; blockSec = $BlockSec; preambleSec = 90
    key = [ordered]@{ section = $Sec; key = $Key; off = '0'; on = '2'; onWorld = '1' } }) -Force

# ---- write -------------------------------------------------------------------------------------------------------------------
$dir = Join-Path $Live 'lrp'
New-Item -ItemType Directory -Force $dir | Out-Null
$f = Join-Path $dir 'lrp.json'; [IO.File]::WriteAllText($f, ($s | ConvertTo-Json -Depth 20), $Utf8)
$minV = ($armV.estSeconds + $StartSec) / 60.0; $minF = ($armF.estSeconds + $StartSec) / 60.0
$min1 = $minV + $minF
$total = $min1 + $RunnerMin + 1      # + the playlist pause between the two starts
$req = @(
  [ordered]@{ branch = $LrpBranch; commit = $LrpCommit; what = "live key [$Sec] $Key (research payload, -Payload)"; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = $Key; payloadArg = $true }
  [ordered]@{ branch = $LrpBranch; commit = $LrpCommit; what = 'the engagement line of the lever'; dll = 'dcsqvcull\DcsQvCullPayload.dll'; string = 'lr periphery: ENGAGED'; payloadArg = $true }
)
$arms = @([pscustomobject]@{ name = 'lrp'; seconds = [int]$armV.seconds; flightSeconds = [int]$armV.estSeconds; fgMode = 'normal'; regime = 'FG off, DLSS 5 on, heavy mission (verdict)' },
  [pscustomobject]@{ name = 'lrpfg'; seconds = [int]$armF.seconds; flightSeconds = [int]$armF.estSeconds; fgMode = 'normal'; regime = 'pilot FG (auto, adaptive), DLSS 5 on, ramp (headroom REPORT)' })
$item = [ordered]@{ name = 'lrp'; file = 'lrp\lrp.json'; arms = $arms
  starts = 2; minutes = [Math]::Round($min1, 1); optional = $false; keys = @('lrp'); blocks = 16; wblocks = 8; fgBlocks = $FgBlocks; blockSec = $BlockSec
  placeholderKeys = @(); requires = $req; measures = $measures }
[IO.File]::WriteAllText((Join-Path $dir 'playlist.json'), ([ordered]@{ items = @([ordered]@{ scenario = $f; arms = 'lrp,lrpfg'; label = 'lrp' }); pauseSec = 60; readyMinSec = 15; keepGoing = $true } | ConvertTo-Json -Depth 6), $Utf8)
$plan = [ordered]@{ generated = (Get-Date).ToString('s'); generator = 'gen-lrp.ps1'; placeholders = @('@@PAYLOAD@@', '@@ENGINE_INI@@', '@@REPO@@', '@@LIVE@@', '@@HEAVY_MISSION@@')
  keys = [ordered]@{ lrp = [ordered]@{ kind = 'engine'; section = $Sec; key = $Key; off = '0'; on = '2'; onWorld = '1'; placeholder = $false; what = '0 off, 1 world culled to the outer strip of the right periphery, 2 world and cockpit (timing-only ceiling)' } }
  blocks = [ordered]@{ lrp = [ordered]@{ items = @($item); starts = 2; minutes = [Math]::Round($total); startsWithOptional = 2; minutesWithOptional = [Math]::Round($total) } } }
[IO.File]::WriteAllText((Join-Path $Live 'planLRP.json'), ($plan | ConvertTo-Json -Depth 8), $Utf8)
Write-Host ("  lrp       ~{0:N1} min (flight {1} s + {2} s start), FG off, heavy: 16 x {3} s (mode 2) + 8 x {3} s (mode 1) after a 90 s A/A" -f $minV, $armV.estSeconds, $StartSec, $BlockSec)
Write-Host ("  lrpfg     ~{0:N1} min (flight {1} s + {2} s start), pilot FG, ramp: {3} x {4} s (mode 2) after a 90 s A/A (headroom REPORT)" -f $minF, $armF.estSeconds, $StartSec, $FgBlocks, $BlockSec)
Write-Host ("lrp: 2 starts, about {0} min with the round's {1} min -> {2}" -f [Math]::Round($total), $RunnerMin, (Join-Path $Live 'planLRP.json'))
