#Requires -Version 7
# day-1224b.ps1 (2026-12-24, 07:30): what day-1224.ps1 left open, after its rounds 0412 to 0636. Same rules and switches; package-b = integ/next with 3056f500 and feat/view-angles b14ef9be.
# Parts: viewnight (stars, lamps), partsvert (third class), partslow (left out when partsvert says NO-GO or STOPPED), arcfree, plainstereo; -Reserve as there. The visor waits for the pilot's yes (TINTED_VISOR).
# --- the head of day-1224.ps1:
# day-1224.ps1 (2026-12-24): everything that still needs a flight, one command, most useful answer first: a stop after any part leaves the best ones. Follows day-1223.ps1.
#   pwsh -NoProfile -File day-1224.ps1 [-Reserve] [-NoStereo] [-From <part>] [-Only a,b] [-ListOnly | -DryRun]
# Main queue: visor, ah64, parts, hooksa1, vrsceil, arc, partslow, memcount, treemaps1, ringj3, viewfix, plainstereo.   partslow is left out when parts has said NO-GO or STOPPED for the third class.
# -Reserve   also ringj7, water10, focus, then stereo with fgfence2 (a GPU bench of 3 min, then 4 starts)
# plainstereo (22 to 45 min) writes ["VR"]["pixel_density"] in Saved Games\DCS\Config\options.lua for its own starts and puts it back; the pilot said yes to it on 2026-12-24. -NoStereo leaves it out.
# Package: artifacts\research-2026-12-24\FLIGHTS\package (package.ps1 beside it builds it: 0.8.1 with the engine, frame generation layer and Quad Views of integ/next). Table: FLIGHTS\BACKLOG.md
# viewfix flies the engine of FLIGHTS\package-views (feat/view-angles; package.ps1 -EngineTree ... -Name package-views), the rest of the package as here
# Owed before a release, not before these flights: the engine tests of integ/next on the real card and its timing tests (scripts\build-dcsqvcull.ps1, 10 to 15 min, PC free).
# It ends before the next part when .lane\pilot-busy.flag appears. Logs: %TEMP%\day-1224-<part>-<process id>.log
param([string]$From = '', [string]$Only = '', [switch]$Reserve, [switch]$NoStereo, [switch]$ListOnly, [switch]$DryRun, [string]$Trial = 'E:\Storage\Code Projects\DCSControl\artifacts\research-2026-12-24\FLIGHTS\package-b')
$ErrorActionPreference = 'Continue'; Set-Location $PSScriptRoot; . (Join-Path $PSScriptRoot 'night-lib.ps1'); . (Join-Path $PSScriptRoot 'candidate.ps1')
$flag = 'E:\Storage\Code Projects\DCSControl\artifacts\.lane\pilot-busy.flag'; $dry = $ListOnly -or $DryRun; $bad = 0; $t00 = Get-Date
try { $sha = ([string](Get-Content -LiteralPath (Join-Path $Trial 'release-manifest.json') -Raw | ConvertFrom-Json).commit).Substring(0, 8) } catch { "NOT STARTED: no package at $Trial"; exit 3 }
$x = Test-Package $Trial $sha; if ($x) { "NOT STARTED: $x"; exit 3 }
$parts = @('viewnight', 'partsvert', 'partslow', 'arcfree') + $(if (-not $NoStereo) { 'plainstereo' }) + $(if ($Reserve) { 'ringj7', 'water10', 'focus', 'stereo,fgfence2' })
$parts = @($parts | Where-Object { $_ })
if ($Only) { $o = @($Only -split ',' | ForEach-Object Trim); $parts = @($parts | Where-Object { $_ -in $o -or ($_ -eq 'stereo,fgfence2' -and 'fgfence2' -in $o) }); if (-not $parts.Count) { 'NOT STARTED: no such part (reserve parts need -Reserve)'; exit 3 } }
if ($From) { if ($From -notin $parts) { "NOT STARTED: no part $From ($($parts -join ' '))"; exit 3 }; $parts = $parts[$parts.IndexOf($From)..($parts.Count - 1)] }
"package $sha, parts: $($parts -join ' ')"
$run = 'E:\Storage\Code Projects\DCSControl\artifacts\.lane\day-1224.running'; if (-not $dry) { Set-Content -LiteralPath $run -Value $PID; $env:DCSC_DISTURBERS = 'TobiiGameHub,TeamViewer_Desktop,UnrealEditor,UnrealEditor-Cmd' }   # watch-codex.py guard ends with this file
try {
foreach ($p in $parts) {
  if (-not $dry -and (Test-Path -LiteralPath $flag)) { "$(Get-Date -Format 'HH:mm:ss') QUEUE STOPPED before ${p}: pilot-busy.flag"; exit 2 }
  if ($p -eq 'partslow' -and -not $dry) {
    $j = Get-Receipt $PSScriptRoot 'partsvert' $t00.AddHours(-18) (Get-Candidate $Trial); $c = [regex]::Match([string]$j.verdict, 'third class (NO-GO|STOPPED)').Groups[1].Value
    if ($c) { "$(Get-Date -Format 'HH:mm:ss') PART partslow left out: the third class is $c in parts"; continue }
  }
  $n = $p -replace ',', '-'; $log = Join-Path $env:TEMP "day-1224b-$n-$PID.log"; "$(Get-Date -Format 'HH:mm:ss') PART $p"
  $a = @('-NoProfile', '-File', 'night-1223.ps1', '-Phase', '2', '-Trial', $Trial, '-Commit', $sha, '-Only', $p) + @(if ($DryRun) { '-DryRun' } elseif ($ListOnly) { '-ListOnly' })
  try { & pwsh @a *> $log; $c = $LASTEXITCODE } catch { $c = 1; "    $p broke off: $_" }; if ($c) { $bad++ }
  "$(Get-Date -Format 'HH:mm:ss') PART $p over, exit $c"
  Get-Content -LiteralPath $log | Where-Object { $_ -match 'VERDICT|dry check|not started|NOT FLOWN|exit \d+:' } | Select-Object -Last 3 | ForEach-Object { "    $($_.Substring(0, [Math]::Min(300, $_.Length)))" }
  if ($c -eq 3 -and -not $dry) { 'QUEUE STOPPED: the part was refused, see the lines above'; exit 3 }
}
} catch { $bad++; "QUEUE BROKE OFF at ${p}: $_" } finally { if (-not $dry) { Remove-Item -LiteralPath $run -ErrorAction SilentlyContinue } }
"QUEUE OVER, $bad part(s) with an exit code other than 0"
