#Requires -Version 7
# Block 4 (2026-12-08, live-ready): stereo DLSS 5 old/new path + EdgeRepair parking (stereonr), Foveated SR periphery
# 0.75 vs 0.2 (fsr), GitHub #34 module not installed vs every part off (issue34), with the block 1 runner:
# run-block1.ps1 -Block block4 (pre-flight, filled scenarios, go-fgdiag, exports, readout_block4.py). Regenerate the
# scenarios with gen-block4.ps1 (plan4.json, block4\). Plan, criteria, power: artifacts\audit-2026-12-08\live-ready\LIVE_READY.md.
#   pwsh -NoProfile -File run-block4.ps1 -Trial <package folder> [-Repo <checkout>] [-Only item[,item]] [-WithOptional]
#        [-PreflightOnly] [-DryRun] [-Force]
# -WithOptional: also the optional arms fsr_mk and issue34's ao85 x2.
# -WithFsr050: the CONDITIONAL arm fsr_050 (periphery 0.5, ~9 min; pilot 2026-12-09): fly it only when the fsr read-out says
#   "FLY 0.5 ARM" (DLSSPass 0.75 - 0.2 over 0.5 ms and 0.2 looks worse); usually with -Only fsr. -WithOptional never flies it. issue34 (cap first: ni85 ni300 ni300 ni85 at the headset's own 90 Hz, light scene; the optional ao85 x2 with -WithOptional) needs go-fgdiag's
#   per-item clickFly (the pre-flight runs test-clickfly-passthrough.ps1 on go-fgdiag and its .next twin) and a trial
#   WITHOUT #34 fix A 21cee710 (i34_ao flies Developer mode off, as the user has it).
param([Parameter(Mandatory)][string]$Trial, [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ', [string]$Only,
  [switch]$WithOptional, [switch]$WithFsr050, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$plan = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'plan4.json') -Raw | ConvertFrom-Json
if (-not $Only) { $Only = @($plan.blocks.block4.items | ForEach-Object name) -join ',' }
Write-Host "block 4 items: $Only$(if ($WithOptional) { ' (with the optional arms)' })"
$a = @('-NoProfile', '-File', (Join-Path $PSScriptRoot 'run-block1.ps1'), '-Trial', $Trial, '-Block', 'block4', '-Repo', $Repo, '-Only', $Only)
foreach ($s in 'WithOptional', 'WithFsr050', 'PreflightOnly', 'DryRun', 'Force') { if ((Get-Variable $s).Value) { $a += "-$s" } }
& pwsh @a
exit $LASTEXITCODE
