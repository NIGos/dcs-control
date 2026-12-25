#Requires -Version 7
# w6-plan-drop.ps1 (2026-12-13, prep/q22; the rig's 'sidescript' step starts it): drops the [GapDev] W2 plan of queue
# Q22 / W-6 next to the engine developer ini (the module's worker picks gap_plan.txt up within 1 s and deletes it), then
# waits for the plan's done marker. Output of gap_run.h goes straight into -Out (= <arm run>\w6-<scene>).
#   pwsh -File w6-plan-drop.ps1 -Out <dir> -Seconds <max wait> -DevIni <engine developer ini> [-Rounds 12]
param([Parameter(Mandatory)][string]$Out, [int]$Seconds = 300, [Parameter(Mandatory)][string]$DevIni, [int]$Rounds = 12)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force -Path $Out | Out-Null
$done = Join-Path $Out 'done.txt'
$plan = @("# Q22 / W-6 (readout_prepq22_w6.py): W2 empty-indirect ablation, ON - OFF per round", "out $Out",
  "frames 300 settle 60 rounds $Rounds", 'w2 4', 'run', "done $done")
$dst = Join-Path (Split-Path -Parent $DevIni) 'gap_plan.txt'
[IO.File]::WriteAllLines($dst, $plan)
$log = Join-Path $Out 'plan-drop.log'
"$((Get-Date).ToString('o')) plan written: $dst" | Out-File -LiteralPath $log -Encoding utf8
$t0 = Get-Date
while (-not (Test-Path -LiteralPath $done) -and ((Get-Date) - $t0).TotalSeconds -lt $Seconds) { Start-Sleep -Seconds 2 }
$picked = -not (Test-Path -LiteralPath $dst)
"$((Get-Date).ToString('o')) done marker $(if (Test-Path -LiteralPath $done) { 'found' } else { 'NOT found (timeout)' }); plan picked up: $picked" |
  Out-File -LiteralPath $log -Append -Encoding utf8
if (-not $picked) { Remove-Item -LiteralPath $dst -Force -ErrorAction SilentlyContinue }   # never left for a later start
