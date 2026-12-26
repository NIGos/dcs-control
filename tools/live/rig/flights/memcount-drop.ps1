#Requires -Version 7
# memcount-drop.ps1 (2026-12-23, research N): the rig's 'sidescript' for fly-r12-memcount.ps1. Puts a plan (gap_plan.txt: one line zero or hdr) beside the engine's developer ini,
# waits for its done marker, and takes the plan back when the module did not pick it up. zero.csv goes to -Out; the summary lines are in DcsQvCull.log ("gap: zero: ", "gap: hdr: ").
#   pwsh -File memcount-drop.ps1 -Out <dir> -Seconds <longest wait> -DevIni <engine developer ini> -Line "zero 6000 every 600 min 32"
param([Parameter(Mandatory)][string]$Out, [int]$Seconds = 200, [Parameter(Mandatory)][string]$DevIni, [Parameter(Mandatory)][ValidatePattern('^(zero|hdr) \d+( every \d+)?( min \d+)?$')][string]$Line)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force -Path $Out | Out-Null
$done = Join-Path $Out 'done.txt'; $dst = Join-Path (Split-Path -Parent $DevIni) 'gap_plan.txt'; $log = Join-Path $Out 'plan-drop.log'
[IO.File]::WriteAllLines($dst, @('# research N, fly-r12-memcount.ps1', "out $Out", $Line, "done $done"))
"$((Get-Date).ToString('o')) plan written: $Line" | Out-File -LiteralPath $log -Encoding utf8
$t0 = Get-Date
while (-not (Test-Path -LiteralPath $done) -and ((Get-Date) - $t0).TotalSeconds -lt $Seconds) { Start-Sleep -Seconds 2 }
$picked = -not (Test-Path -LiteralPath $dst)
"$((Get-Date).ToString('o')) done marker $(if (Test-Path -LiteralPath $done) { 'found' } else { 'NOT found (timeout)' }); plan picked up: $picked" | Out-File -LiteralPath $log -Append -Encoding utf8
if (-not $picked) { Remove-Item -LiteralPath $dst -Force -ErrorAction SilentlyContinue }
