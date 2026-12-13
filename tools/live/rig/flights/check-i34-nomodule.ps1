#Requires -Version 7
# Round 8 (2026-12-08): block 4's #34 check on a trial WITH fix A (21cee710 / 7ff19b29). The coordinator flies issue34
# itself from the round 5 package (trial, 213f79dc), which still loads the module with every part off; on a newer trial
# this check confirms instead that the same "every part off" profile deploys NO engine module. Offline: the trial's own
# DcsVr.Cli.exe "preview" (plans only, writes nothing to DCS; its state goes to a scratch folder), no DCS start, no GPU.
#   pwsh -NoProfile -File check-i34-nomodule.ps1 -Trial <package folder> [-Out <folder>]
# Profiles: the default profile + block4\issue34.json's profileOverrides + the arm's own (i34_ao*: Engine Optimizations on,
# every part off, Developer mode off). Controls, each must deploy the module (so a preview that never lists the module
# cannot pass the check): the same with one part on (Cost weights), and with only the prefetch fix on. (Developer mode
# needs the rig's developer payload and ini, so the CLI cannot plan it alone.)
# Exit 0 when i34_ao deploys no DcsQvCull file and both controls do; 1 otherwise.
param([Parameter(Mandatory)][string]$Trial, [string]$Out)
$ErrorActionPreference = 'Stop'
$Trial = (Resolve-Path -LiteralPath $Trial).Path
$cli = Join-Path $Trial 'files\DcsVr.Cli.exe'
if (-not (Test-Path -LiteralPath $cli)) { throw "no files\DcsVr.Cli.exe in $Trial" }
$scenario = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'block4\issue34.json') -Raw | ConvertFrom-Json
# r9c: the ao arms are i34_ao85_1/2 since the cap-first plan (i34_ao1 before); any i34_ao* arm has the same profile
$arm = @($scenario.arms | Where-Object { $_.name -match '^i34_ao' }) | Select-Object -First 1
if (-not $arm) { throw 'block4\issue34.json has no i34_ao* arm (run gen-block4.ps1)' }
if (-not $Out) { $Out = Join-Path ([IO.Path]::GetTempPath()) ("i34-nomodule-" + (Get-Date -Format 'yyyyMMdd-HHmmss')) }
New-Item -ItemType Directory -Force $Out | Out-Null
function Profile-Json([hashtable]$Extra) {
  $p = [ordered]@{}
  foreach ($src in @($scenario.profileOverrides, $arm.profileOverrides)) { foreach ($q in $src.PSObject.Properties) { $p[$q.Name] = $q.Value } }
  foreach ($k in $Extra.Keys) { $p[$k] = $Extra[$k] }
  $p | ConvertTo-Json -Depth 8
}
$cases = [ordered]@{
  'i34_ao (every part off, Developer mode off)' = @{ extra = @{}; want = $false }
  'control: one part on (Cost weights)'           = @{ extra = @{ engineCostWeights = $true }; want = $true }
  'control: only the prefetch fix on (Skip)'      = @{ extra = @{ boostPrefetch = 'Skip' }; want = $true }
}
$fails = 0; $i = 0
foreach ($name in $cases.Keys) {
  $i++; $c = $cases[$name]
  $pf = Join-Path $Out "profile$i.json"; [IO.File]::WriteAllText($pf, (Profile-Json $c.extra), [Text.UTF8Encoding]::new($false))
  $state = Join-Path $Out "state$i"
  $text = & $cli preview --profile $pf --state $state 2>&1 | Out-String; $rc = $LASTEXITCODE
  [IO.File]::WriteAllText((Join-Path $Out "preview$i.txt"), $text)
  $module = @($text -split "`r?`n" | Where-Object { $_ -match '^[+~] .*\\DcsQvCull\\' })
  $ok = ($rc -eq 0) -and (($module.Count -gt 0) -eq $c.want)
  if (-not $ok) { $fails++ }
  Write-Host ("{0,-4} {1}: module files {2} (want {3}){4}" -f $(if ($ok) { 'OK' } else { 'FAIL' }), $name, $module.Count, $(if ($c.want) { 'some' } else { 'none' }), $(if ($rc) { ", preview exit $rc" }))
}
$m = Get-Content -LiteralPath (Join-Path $Trial 'release-manifest.json') -Raw | ConvertFrom-Json
Write-Host ("trial {0} (commit {1}): {2}; previews in {3}" -f $Trial, ([string]$m.commit).Substring(0, 8), $(if ($fails) { "FAIL $fails" } else { 'no engine module is deployed with every part off' }), $Out)
exit $(if ($fails) { 1 } else { 0 })
