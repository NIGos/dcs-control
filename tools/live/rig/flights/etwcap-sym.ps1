#Requires -Version 7
# Symbolised render-thread WPR capture for the rig's 'sidescript' step (method audit 2026-12-09, standard read-out): a thin
# wrapper because the sidescript passes only "-Key value" arguments and etwcap.ps1's -Symbols is a switch.
#   <rig sidescript> -> pwsh -File etwcap-sym.ps1 -Out <folder> -Seconds <s> [-Profile mainstacks]
# Runs tools\etw\etwcap.ps1 -Profile <p> -Out -Seconds -Export later -Symbols (sets _NT_SYMBOL_PATH to the cache with the 16 DCS
# PDBs + Windows symbols at export). The export (-ExportOnly -Symbols) runs after DCS has closed (wpr-readout.ps1 / readout-block1 -Export).
param([Parameter(Mandatory)][string]$Out, [Parameter(Mandatory)][int]$Seconds, [string]$Profile = 'mainstacks', [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ')
$etw = Join-Path $Repo 'tools\etw\etwcap.ps1'
if (-not (Test-Path -LiteralPath $etw)) { $etw = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f9-integ\tools\etw\etwcap.ps1' }
& pwsh -NoProfile -File $etw -Profile $Profile -Out $Out -Seconds $Seconds -Export later -Symbols
exit $LASTEXITCODE
