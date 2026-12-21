#Requires -Version 7
# list-waiting.ps1 (2026-12-15): who is in the lane and which scripts of agents still run or wait, before a night. Reads only; the rule is
# Get-OurWork in night-lib.ps1, the one the night itself uses.
#   pwsh -NoProfile -File list-waiting.ps1      exit 0: nobody, 1: somebody (listed)
param([string]$Lane = 'E:\Storage\Code Projects\DCSControl\artifacts\.lane')
. (Join-Path $PSScriptRoot 'night-lib.ps1')
$w = @(Get-OurWork $Lane)
if ($w.Count) { $w; "$($w.Count) found"; exit 1 }
'nobody in the lane, no script of an agent'; exit 0
