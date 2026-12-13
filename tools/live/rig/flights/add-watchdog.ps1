# r9c (2026-12-09, pilot: "no long flights that end with no result; catch problems in the first minutes and stop").
# Puts ONE in-flight watchdog step into every arm of a filled scenario: a { do = 'watchdog' } action (run-scenario-fgdiag.ps1)
# right AFTER the N-th mark that matches the item's rule below (so it runs inside that window's settle, which every reader drops,
# never between a key step and its mark: a delay there would push the "ini reloaded" line out of its confirmation window), i.e.
# after the A/A or the first ABBA pair (~2-4 min into the start); fardepth: right before its 3rd shot (pos 'before'). The rig then runs the item's reader with --early on a snapshot of the logs so far and stops the start as
# INVALID on exit 3 (lever inert, key change not seen, log lines missing, FLY not reached, fps under the floor, cadence wrong,
# capture missing); the playlist goes on with the next item. Nothing else in the schedule changes (no mark is added: the
# snapshot's "early-now" mark lives in <run>\early only).
#   pwsh -File add-watchdog.ps1 -Scenario <filled .json> -Item <name> -Block <block> -Live <live folder> [-Repo <worktree>]
# Prints one line "watchdog <item>: <arm>@<s>s ..." and exits 0; 2 when an arm has no matching step; 3 when the item has no rule.
param([Parameter(Mandatory)][string]$Scenario, [Parameter(Mandatory)][string]$Item, [Parameter(Mandatory)][string]$Block,
  [Parameter(Mandatory)][string]$Live, [string]$Repo = '')
$ErrorActionPreference = 'Stop'
# item -> reader, the step it goes before (do + label regex) and which occurrence (n), extra args. Minutes after FLY in RUNNER_PLAN 1.
$rules = @{
  factorial = @{ reader = 'readout_factorial.py'; do = 'mark'; rx = '^cell \d+ '; n = 4; plan = 'factorial\factorial.json' }   # A/A + 3 cells
  submit    = @{ reader = 'readout_block5.py'; do = 'mark'; rx = '^block \d+ '; n = 3 }       # A/A + blocks 1 (A) and 2 (B)
  k2trees   = @{ reader = 'readout_block5.py'; do = 'mark'; rx = '^block \d+ '; n = 3 }
  cum_ramp  = @{ reader = 'readout_block5.py'; do = 'mark'; rx = '^block \d+ '; n = 3 }
  cum_move  = @{ reader = 'readout_block5.py'; do = 'mark'; rx = '^block \d+ '; n = 3 }
  cum_heavy = @{ reader = 'readout_block5.py'; do = 'mark'; rx = '^block \d+ '; n = 3 }       # cumheavy (2026-12-10): A/A closed, CPU gate + shipped state
  g13b      = @{ reader = 'readout_block5.py'; do = 'mark'; rx = '^block \d+ '; n = 3 }       # after the first 2X and 3X blocks
  srvspan   = @{ reader = 'readout_block5.py'; do = 'mark'; rx = '^block \d+ '; n = 3 }
  mtlock    = @{ reader = 'readout_block5.py'; do = 'mark'; rx = '^block \d+ '; n = 3 }
  lrp       = @{ reader = 'readout_lrp.py'; do = 'mark'; rx = '^block \d+ '; n = 3 }
  water     = @{ reader = 'readout_water.py'; do = 'mark'; rx = '^block \d+ '; n = 3 }
  a2scout   = @{ reader = 'readout_block3.py'; do = 'mark'; rx = '^win \d+ a2 '; n = 3 }      # 2 windows of 60 s
  a2slots   = @{ reader = 'readout_block3.py'; do = 'mark'; rx = '^win \d+ a2 '; n = 4 }      # 3 windows of 50 s, every start
  fardepth  = @{ reader = 'readout_block3.py'; do = 'shot'; rx = ''; n = 3; pos = 'before' }   # shots 1 and 2 taken with their captures
  trim2     = @{ reader = 'readout_block3.py'; do = 'mark'; rx = '^win \d+ trim2$'; n = 12 }  # FLY + ~260 s: the trim (FLY + 180) is in
  stereonr  = @{ reader = 'readout_block4.py'; do = 'mark'; rx = '^win \d+ snr '; n = 3 }     # the 3 captures and 2 windows done
  fsr       = @{ reader = 'readout_block4.py'; do = 'mark'; rx = '^win \d+ fsr '; n = 3 }
  issue34   = @{ reader = 'readout_block4.py'; do = 'mark'; rx = '^end$'; n = 1; exportEtw = $true }   # both ETW captures taken
}
if (-not $rules.ContainsKey($Item)) { Write-Host "watchdog ${Item}: no rule (no watchdog step: not a READY item)"; exit 3 }
$r = $rules[$Item]
$s = Get-Content -LiteralPath $Scenario -Raw | ConvertFrom-Json
$step = [ordered]@{ do = 'watchdog'; reader = (Join-Path $Live $r.reader); item = $Item }
if ($r.plan) { $step.plan = Join-Path $Live $r.plan }
if ($r.exportEtw) {
  $ec = $(if ($Repo) { Join-Path $Repo 'tools\etw\etwcap.ps1' } else { '' })
  if (-not $ec -or -not (Test-Path -LiteralPath $ec)) { Write-Host "watchdog ${Item}: etwcap.ps1 not found under -Repo '$Repo'"; exit 2 }
  $step.exportEtw = $ec
}
$targets = @(@($s.arms | Where-Object { $_.schedule }) | ForEach-Object { $_ })
$top = [bool]$s.schedule
$out = @(); $miss = @()
function Add-To($holder, [string]$name) {
  $sch = @($holder.schedule | Sort-Object { [double]$_.at })
  if (@($sch | Where-Object { $_.do -eq 'watchdog' }).Count) { return "$name@already" }
  $k = 0; $t = 0.0; $idx = -1
  for ($i = 0; $i -lt $sch.Count; $i++) {
    $x = $sch[$i]
    if ($x.do -eq $r.do -and (-not $r.rx -or ([string]$x.label -match $r.rx))) { $k++; if ($k -eq $r.n) { $idx = $i; break } }
    if ($x.do -eq 'wait') { $t += [double]$x.seconds }
  }
  if ($idx -lt 0) { return $null }
  $w = [pscustomobject]$step
  if ($r.pos -eq 'before') { $w | Add-Member -NotePropertyName at -NotePropertyValue ([double]$sch[$idx].at - 0.004) -Force; $cut = $idx }
  else { $w | Add-Member -NotePropertyName at -NotePropertyValue ([double]$sch[$idx].at + 0.004) -Force; $cut = $idx + 1 }
  $holder.schedule = @($(if ($cut -gt 0) { $sch[0..($cut - 1)] })) + @($w) + @($(if ($cut -lt $sch.Count) { $sch[$cut..($sch.Count - 1)] })) | Where-Object { $_ }
  return "$name@$([int]$t)s"
}
foreach ($a in $targets) { $x = Add-To $a $a.name; if ($x) { $out += $x } else { $miss += $a.name } }
if ($top) { $x = Add-To $s 'scenario'; if ($x) { $out += $x } else { $miss += 'scenario' } }
[IO.File]::WriteAllText($Scenario, ($s | ConvertTo-Json -Depth 12), (New-Object Text.UTF8Encoding($false)))
Write-Host "watchdog ${Item}: $($out -join ' ')$(if ($miss.Count) { " | NO STEP in $($miss -join ', ')" })"
if ($miss.Count -or -not $out.Count) { exit 2 }
exit 0
