# Per-eye pass timing prototype: one session on a DCS that flight.ps1 started (DEVELOPMENT ONLY).
#   settle -> (F2) -> pause -> enum + families -> sanity (terrain only, 2 rounds) -> warm-up (all, 1 round)
#   -> the timing run (alternating OFF / ON blocks, -Rounds pairs per step) -> unpause -> DCS closed, logs kept.
# A failed step stops the session (DCS closed). Every step first checks DCS and the workstation lock (LogonUI).
param([Parameter(Mandatory)][string]$Tag, [int]$Settle = 45, [switch]$F2, [switch]$Recenter, [int]$Rounds = 16,
      [string]$Set = 'full')  # full | short (not $Steps: lib.ps1 owns that name)
$g = Split-Path $PSScriptRoot -Parent; . "$PSScriptRoot\lib.ps1"; $ErrorActionPreference = 'Stop'
$T = 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\gap\tools\gap_tool.py'
$run = "$g\runs\$Tag"
$t0 = Get-Date; while (-not (Test-Path "$run\run.json") -and ((Get-Date) - $t0).TotalSeconds -lt 900) { Start-Sleep 5 }
$r = Get-Content "$run\run.json" -Raw | ConvertFrom-Json; if (-not $r.ok) { Note "$Tag flight FAILED: $($r.error)"; return }
$fly = [datetime]$r.fly
function Check { if (-not (Get-Process DCS -ErrorAction SilentlyContinue)) { throw 'DCS is not running' }
  if (Get-Process LogonUI -ErrorAction SilentlyContinue) { throw 'the workstation is locked (LogonUI running)' } }
function Take-Lock { if (Test-Path -LiteralPath $Lock) { $c = Get-Content -LiteralPath $Lock -Raw; if ($c -notmatch '^pepproto agent') { throw "quiet.lock held by someone else: $c" } }
  "pepproto agent: $Tag timing blocks, started $(Get-Date -Format HH:mm), expected 10 min" | Set-Content -LiteralPath $Lock }
function Drop-Lock { if ((Test-Path -LiteralPath $Lock) -and ((Get-Content -LiteralPath $Lock -Raw) -match '^pepproto agent')) { Remove-Item -LiteralPath $Lock -Force } }
function Plan([string]$name, [string[]]$lines, [int]$timeout = 1500) {
  Check
  $p = "$g\runs\plans\${Tag}_$name.txt"; New-Item -ItemType Directory -Force (Split-Path $p) | Out-Null
  [IO.File]::WriteAllLines($p, $lines, [Text.Encoding]::ASCII)
  & "$PSScriptRoot\gap.ps1" -Tag $Tag -Do plan -Name $name -Plan $p -TimeoutSec $timeout | Out-Null
  Note "$Tag ${name}: $((Get-LogLines 'pep proto' 3) -join ' || ')"
  if ((Get-LogLines 'pep proto \(' 1) -match 'BROKEN') { throw 'prototype BROKEN (see log)' }
}
try {
  $w = $Settle - ((Get-Date) - $fly).TotalSeconds; if ($w -gt 0) { Start-Sleep ([int]$w) }
  Check
  if ($Recenter) { & "$PSScriptRoot\gap.ps1" -Tag $Tag -Do recenter | Out-Null; Start-Sleep 5 }
  if ($F2) { & "$PSScriptRoot\gap.ps1" -Tag $Tag -Do key -Name F2 | Out-Null; Start-Sleep 8 }
  Check
  & "$PSScriptRoot\gap.ps1" -Tag $Tag -Do pause | Out-Null; Start-Sleep 8
  & "$PSScriptRoot\gap.ps1" -Tag $Tag -Do shot -Name paused | Out-Null
  Note "$Tag $((Get-LogLines 'perf: fps' 1) -replace 'engine=.*', '')"
  # families
  Plan 'enum' @('shadow 1', 'enum 150') 180
  py $T groups "$run\enum" "$g\runs\plans\${Tag}_groups_unused.txt" --kinds 1,2 | Out-Null
  $gr = Get-Content "$run\enum\groups.json" -Raw | ConvertFrom-Json; $fam = @{}
  foreach ($p in $gr.PSObject.Properties) { $fam[$p.Name] = @($p.Value) }
  function Ids([string[]]$names) { @($names | ForEach-Object { $fam[$_] } | Where-Object { $_ -ne $null }) }
  function Spec([string[]]$names, [string]$mode) { (Ids $names | ForEach-Object { "c:${_}:$mode" }) -join '+' }
  $TER = @('k1_surface5.0', 'k1_splatmap5.1', 'k1_splatmapunique5.1')
  $FOR = @('k1_speedtree5.1')
  $BLD = @('k1_varyhouselod5.1', 'k1_varyhouse5.1.decomposed', 'k1_surfacevaryhouselod5.1')
  $ALL = $TER + $FOR + $BLD
  Note "$Tag families: terrain $((Ids $TER) -join ','), forest $((Ids $FOR) -join ','), buildings $((Ids $BLD) -join ',')"
  if (-not (Ids $TER).Count) { throw 'no terrain classes found' }
  # sanity: terrain only, short
  Take-Lock; Note "$Tag quiet.lock taken"
  Plan 'sanity' @('shadow 1', 'frames 30 settle 4 rounds 2', "step T_all $(Spec $TER 'pep')", 'run') 300
  Check
  Plan 'warm' @('shadow 1', 'frames 30 settle 4 rounds 1', "step A_all $(Spec $ALL 'pep')", "step A_fix $(Spec $ALL 'pep28')", 'run') 300
  Check
  $lines = @('shadow 1', "frames 40 settle 4 rounds $Rounds", "step A_all $(Spec $ALL 'pep')")
  if ((Ids $TER).Count) { $lines += "step T_all $(Spec $TER 'pep')"; $lines += "step T_rel $(Spec $TER 'pep127')" }
  if ((Ids $FOR).Count) { $lines += "step F_all $(Spec $FOR 'pep')" }
  if ((Ids $BLD).Count) { $lines += "step B_all $(Spec $BLD 'pep')" }
  if ($Set -eq 'full') {
    $lines += "step T_sup $(Spec $TER 'pep31')"   # terrain without the focus-list match (every periphery draw merged)
    $lines += "step A_copy $(Spec $ALL 'pep12')"   # copies in / out, focus clears, arrays bound (no merge, no cull)
    $lines += "step A_comp $(Spec $ALL 'pep16')"   # composites only
    $lines += "step A_cull $(Spec $ALL 'pep34')"   # focus cull only (the upper bound of the saving)
    $lines += "step A_merge $(Spec $ALL 'pep45')"  # merged draws + copies + clears (no cull, no composite): A_merge - A_copy = the merge's own cost
  }
  $lines += 'run'
  Plan 'timing' $lines 1800
  Drop-Lock; Note "$Tag quiet.lock released"
  & "$PSScriptRoot\gap.ps1" -Tag $Tag -Do unpause | Out-Null
  Note "$Tag steps done at FLY+$([int]((Get-Date) - $fly).TotalSeconds) s"
} catch { Note "$Tag session FAILED at FLY+$([int]((Get-Date) - $fly).TotalSeconds) s: $_" }
finally {
  try { Set-DevKeys @{ 'Suite.HoldPose' = 0; 'Suite.HoldYawDeg' = -1; 'Suite.HoldPitchDeg' = 0 } } catch {}
  Drop-Lock
  Stop-Dcs "$run\logs"
  Get-ChildItem $DevDir -File | Where-Object { $_.Name -match '\.(csv|txt|log|bin)$' -and $_.Name -ne 'gap_plan.txt' } | Move-Item -Destination $run -Force -ErrorAction SilentlyContinue
  Note "$Tag session done"
}
