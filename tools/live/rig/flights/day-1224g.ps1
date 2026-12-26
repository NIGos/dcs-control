#Requires -Version 7
# day-1224g.ps1 (2026-12-24): [D3D] EmptyItemSkip in flight mode, one command, one DCS start (part ewflight): does it gain in straight flight, does it change over in a lasting turn. Rules: the head of readout_emptyway.py.
#   pwsh -NoProfile -File day-1224g.ps1 [-ListOnly | -DryRun]
# Package: FLIGHTS\package-g = branch fix/empty-items-turn. It does not start when .lane\pilot-busy.flag is there. Log: %TEMP%\day-1224g-<part>-<process id>.log
param([string]$From = '', [string]$Only = '', [switch]$ListOnly, [switch]$DryRun, [string]$Trial = 'E:\Storage\Code Projects\DCSControl\artifacts\research-2026-12-24\FLIGHTS\package-g')
$ErrorActionPreference = 'Continue'; Set-Location $PSScriptRoot; . (Join-Path $PSScriptRoot 'night-lib.ps1'); . (Join-Path $PSScriptRoot 'candidate.ps1')
$flag = 'E:\Storage\Code Projects\DCSControl\artifacts\.lane\pilot-busy.flag'; $dry = $ListOnly -or $DryRun; $bad = 0; $t00 = Get-Date
try { $sha = ([string](Get-Content -LiteralPath (Join-Path $Trial 'release-manifest.json') -Raw | ConvertFrom-Json).commit).Substring(0, 8) } catch { "NOT STARTED: no package at $Trial"; exit 3 }
$x = Test-Package $Trial $sha; if ($x) { "NOT STARTED: $x"; exit 3 }
$parts = @('ewflight')
$parts = @($parts | Where-Object { $_ })
if ($Only) { $o = @($Only -split ',' | ForEach-Object Trim); $parts = @($parts | Where-Object { $_ -in $o }); if (-not $parts.Count) { 'NOT STARTED: no such part'; exit 3 } }
if ($From) { if ($From -notin $parts) { "NOT STARTED: no part $From ($($parts -join ' '))"; exit 3 }; $parts = $parts[$parts.IndexOf($From)..($parts.Count - 1)] }
"package $sha, parts: $($parts -join ' ')"
$run = 'E:\Storage\Code Projects\DCSControl\artifacts\.lane\day-1224.running'; if (-not $dry) { Set-Content -LiteralPath $run -Value $PID; $env:DCSC_DISTURBERS = 'TobiiGameHub,TeamViewer_Desktop,UnrealEditor,UnrealEditor-Cmd' }   # watch-codex.py guard ends with this file
try {
foreach ($p in $parts) {
  if (-not $dry -and (Test-Path -LiteralPath $flag)) { "$(Get-Date -Format 'HH:mm:ss') QUEUE STOPPED before ${p}: pilot-busy.flag"; exit 2 }
  $n = $p -replace ',', '-'; $log = Join-Path $env:TEMP "day-1224g-$n-$PID.log"; "$(Get-Date -Format 'HH:mm:ss') PART $p"
  $a = @('-NoProfile', '-File', 'night-1223.ps1', '-Phase', '2', '-Trial', $Trial, '-Commit', $sha, '-Only', $p) + @(if ($DryRun) { '-DryRun' } elseif ($ListOnly) { '-ListOnly' })
  try { & pwsh @a *> $log; $c = $LASTEXITCODE } catch { $c = 1; "    $p broke off: $_" }; if ($c) { $bad++ }
  "$(Get-Date -Format 'HH:mm:ss') PART $p over, exit $c"
  Get-Content -LiteralPath $log | Where-Object { $_ -match 'VERDICT|dry check|not started|NOT FLOWN|exit \d+:' } | Select-Object -Last 3 | ForEach-Object { "    $($_.Substring(0, [Math]::Min(300, $_.Length)))" }
  if ($c -eq 3 -and -not $dry) { 'QUEUE STOPPED: the part was refused, see the lines above'; exit 3 }
}
} catch { $bad++; "QUEUE BROKE OFF at ${p}: $_" } finally { if (-not $dry) { Remove-Item -LiteralPath $run -ErrorAction SilentlyContinue } }
"QUEUE OVER, $bad part(s) with an exit code other than 0"
