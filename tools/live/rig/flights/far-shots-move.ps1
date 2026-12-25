#Requires -Version 7
# far-shots-move.ps1 (2026-12-23): side script of rtcoreb and f1. Waits until the module has finished writing its far_shots folder (F1's captures, [Diag] TerrainItemsFarShots), then moves it to -Out:
# the next capture uses the same file names, and nothing of ours stays beside the pilot's module.
param([Parameter(Mandatory)][string]$Out, [int]$Seconds = 40, [string]$From = (Join-Path $env:USERPROFILE 'Saved Games\DCS\Scripts\DcsQvCull\far_shots'))
$end = (Get-Date).AddSeconds($Seconds); $was = -1; $same = 0
while ((Get-Date) -lt $end) {
  Start-Sleep 2; $n = [long](Get-ChildItem -LiteralPath $From -File -ErrorAction SilentlyContinue | Measure-Object Length -Sum).Sum
  if ($n -gt 0 -and $n -eq $was) { $same++ } else { $same = 0 }; $was = $n
  if ($same -ge 3) { break }
}
if ($was -le 0) { "$(Get-Date -Format s) no captures in $From" | Out-File "$Out.txt"; exit 1 }
[void](New-Item -ItemType Directory -Force $Out); Get-ChildItem -LiteralPath $From -File | Move-Item -Destination $Out -Force; Remove-Item -LiteralPath $From -Recurse -Force -Confirm:$false
"$(Get-Date -Format s) $([int]($was / 1MB)) MB, $(@(Get-ChildItem -LiteralPath $Out -File).Count) files" | Out-File "$Out.txt"
