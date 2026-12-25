#Requires -Version 7
# day-1224d.ps1 (2026-12-24): package-e in the background, hidden desktop: Even lights with Engine Optimizations off, with Pimax's own Quad Views, then the mended EmptyItemSkip along the AI's route. Pictures and checks, no milliseconds.
param([string]$From = 'monocle', [string[]]$Skip = @('engineoff'))
$pk = 'E:\Storage\Code Projects\DCSControl\artifacts\research-2026-12-24\FLIGHTS\package-e'; $c = '90d99db4'; $pay = "$pk\files\components\dcsqvcull\DcsQvCullPayload.dll"; $stop = Join-Path $PSScriptRoot 'day-1224d.stop'
$parts = [ordered]@{ monocle = @('fly-r12-monocle.ps1', '-Key', 'cockpit_head_mesh', '-Where', 'ofxr', '-Reader', (Join-Path $PSScriptRoot 'visor79\read_monocle.py')); engineoff = @('fly-r12-viewfix.ps1', '-Payload', $pay, '-EngineOff'); native = @('fly-r12-viewfix.ps1', '-Payload', $pay, '-Native'); eif = , 'fly-r12-eifflight.ps1' }
$on = $false
foreach ($k in $parts.Keys) {
  if ($k -eq $From) { $on = $true }; if (-not $on) { continue }
  if ($k -in $Skip) { continue }
  if (Test-Path -LiteralPath $stop) { "stopped before $k"; break }
  $x = @($parts[$k]); $rest = @($x | Select-Object -Skip 1); "=== $k $(Get-Date -Format HH:mm:ss)"
  & pwsh -NoProfile -File (Join-Path $PSScriptRoot $x[0]) -Trial $pk -Commit $c @rest -Background 2>&1; "=== $k exit $LASTEXITCODE $(Get-Date -Format HH:mm:ss)"
}
"=== ALL DONE $(Get-Date -Format HH:mm:ss)"
