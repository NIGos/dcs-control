#Requires -Version 7
# SUPERSEDED 2026-12-24 by day-1224.ps1.
# day-1223.ps1 (2026-12-23): the closing flight of 0.8 and the short research flights, one command per part, most useful answer first, so that a stop after any part leaves the best ones.
#   pwsh -NoProfile -File day-1223.ps1 -Final <final package of 0.8> -FinalCommit <sha>                                  close080 alone (about 12 min)
#   pwsh -NoProfile -File day-1223.ps1 -Research <package of integ/next> -ResearchCommit <sha> [-OneStart] [-Reserve]    research, about 87 min; both sets: close080 first
# -OneStart   treemaps in one start (3 min less): only when close080 has flown the mission change
# -Reserve    behind all others, only while the PC stays idle anyway: water10, focus, ringj7 (about 40 min more)
# -From <part>   begin there.  -DryRun / -ListOnly   the rig's dry run / the pre-flights of every part
# Not in here: visor79 (only when close080 leaves the visor open or issue 79 needs it: night-1223.ps1 -Phase 2 -Only visor79) and fgfence2 (on disk).
# It ends before the next part when .lane\pilot-busy.flag appears (set it to stop; the part in the air is flown to its end). Logs: %TEMP%\day-1223-<part>.log
param([string]$Final = '', [string]$FinalCommit = '', [string]$Research = '', [string]$ResearchCommit = '', [string]$From = '', [switch]$OneStart, [switch]$Reserve, [switch]$DryRun, [switch]$ListOnly)
if ([bool]$Final -ne [bool]$FinalCommit -or [bool]$Research -ne [bool]$ResearchCommit) { 'NOT STARTED: a package and its commit belong together'; exit 3 }
if (-not $Final -and -not $Research) { 'NOT STARTED: -Final or -Research'; exit 3 }
$ErrorActionPreference = 'Continue'
Set-Location $PSScriptRoot
$flag = 'E:\Storage\Code Projects\DCSControl\artifacts\.lane\pilot-busy.flag'
$parts = @($(if ($Final) { 'close080' }))
if ($Research) { $parts += 'parts', 'hooksa1', 'ringj3', 'memcount', $(if ($OneStart) { 'treemaps1' } else { 'treemaps' }), 'partslow'; if ($Reserve) { $parts += 'water10', 'focus', 'ringj7' } }
$parts = @($parts | Where-Object { $_ })
if ($From) { if ($From -notin $parts) { "NOT STARTED: no part $From ($($parts -join ', '))"; exit 3 }; $parts = $parts[$parts.IndexOf($From)..($parts.Count - 1)] }
$dry = $DryRun -or $ListOnly; $bad = 0
foreach ($p in $parts) {
  if (-not $dry -and (Test-Path -LiteralPath $flag)) { "$(Get-Date -Format 'HH:mm:ss') QUEUE STOPPED before ${p}: pilot-busy.flag"; exit 2 }
  "$(Get-Date -Format 'HH:mm:ss') PART $p"
  $pack, $sha = $(if ($p -eq 'close080') { $Final, $FinalCommit } else { $Research, $ResearchCommit }); $log = Join-Path $env:TEMP "day-1223-$p.log"
  $a = @('-NoProfile', '-File', 'night-1223.ps1', '-Phase', '2', '-Trial', $pack, '-Commit', $sha, '-Only', $p) + @(if ($DryRun) { '-DryRun' } elseif ($ListOnly) { '-ListOnly' })
  & pwsh @a *> $log; $c = $LASTEXITCODE; if ($c) { $bad++ }
  "$(Get-Date -Format 'HH:mm:ss') PART $p over, exit $c"
  Get-Content -LiteralPath $log | Where-Object { $_ -match 'VERDICT|dry check|not started|NOT FLOWN' } | Select-Object -Last 3 | ForEach-Object { "    $($_.Substring(0, [Math]::Min(300, $_.Length)))" }
}
"QUEUE OVER, $bad part(s) with an exit code other than 0"
