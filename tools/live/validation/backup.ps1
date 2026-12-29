#Requires -Version 7
# validation-08 start-of-round record (read only, except the copies it writes under -RunRoot):
#   <RunRoot>\state-backup\DcsControl\  a copy of %LOCALAPPDATA%\DcsControl (draft, live, settings, presets, originals) without
#     the browser cache (webview), the logs and menu captures of earlier flights, downloaded setups and the DLSS DLL (0.7 GB
#     a round and more: 174 GB in 576 rounds by 2026-12-27).
#     left-out.tsv lists what was left out; the DLL is kept once per version in validation-08\state-store\<sha256>.dll.
#     Full restore by hand: the robocopy line below with source and target swapped and the SAME /XD and /XF (without them
#     /MIR would delete the logs), then the DLL from the store.
#   <RunRoot>\rig-state\                the five user state files the runner flies from (the BACKUP draft is the profile)
#   <RunRoot>\state-backup\localappdata-hashes-before.txt, state-before-hashes.txt (ATMOSX, options.lua, Export.lua,
#   installed app), state-before.txt (app status, managed profiles, Saved Games Config + Scripts tree, Pimax)
#   <RunRoot>\as-found.json              what finish.ps1 puts back: applied profile and app version, screen-saver key,
#                                        Pimax service and client state, the pilot's DcsQvCull.log / warmup.json (hashes)
#   <RunRoot>\pilot-files\               copies of the pilot's DcsQvCull.log and warmup.json (rig audit 2026-12-08)
param([Parameter(Mandatory)][string]$RunRoot)
$ErrorActionPreference = 'Stop'
function N($s) { $l = "{0:HH:mm:ss} {1}" -f (Get-Date), $s; Add-Content (Join-Path $RunRoot 'steps-agent.log') $l; $l }
$src = Join-Path $env:LOCALAPPDATA 'DcsControl'
New-Item -ItemType Directory -Force (Join-Path $RunRoot 'state-backup'), (Join-Path $RunRoot 'rig-state\presets') | Out-Null
# state copy: begin
$store = Join-Path (Split-Path -Parent $PSScriptRoot) 'state-store'; $skip = 'nvngx_dlssnr.dll', 'ofxr-bridge-flight-*.log', 'cursor-capture-*.bmp', 'DcsControl-*-Setup.exe'
robocopy $src (Join-Path $RunRoot 'state-backup\DcsControl') /MIR /COPY:DAT /DCOPY:T /XD (Join-Path $src 'webview') (Join-Path $RunRoot 'state-backup\DcsControl\webview') /XF @skip /R:1 /W:1 /NFL /NDL /NJH /NJS /NP | Out-Null
$rc = $LASTEXITCODE; if ($rc -ge 8) { throw "state backup failed (robocopy exit $rc)" }
$left = foreach ($f in Get-ChildItem -LiteralPath $src -Recurse -File -Force -Include $skip) {
  $rel = $f.FullName.Substring($src.Length + 1); if ($rel -like 'webview\*') { continue }
  $sha = ''
  if ($f.Name -eq 'nvngx_dlssnr.dll') {
    $sha = (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash; $kept = Join-Path $store "$sha.dll"
    if (-not (Test-Path -LiteralPath $kept) -or (Get-FileHash -LiteralPath $kept -Algorithm SHA256).Hash -ne $sha) {
      New-Item -ItemType Directory -Force $store | Out-Null; Copy-Item -LiteralPath $f.FullName -Destination "$kept.new" -Force
      if ((Get-FileHash -LiteralPath "$kept.new" -Algorithm SHA256).Hash -ne $sha) { throw 'the copy of the DLSS DLL in state-store is not equal' }
      Move-Item -LiteralPath "$kept.new" -Destination $kept -Force
    }
  }
  "$rel`t$($f.Length)`t$($f.LastWriteTimeUtc.ToString('o'))`t$sha"
}
Set-Content -LiteralPath (Join-Path $RunRoot 'state-backup\left-out.tsv') -Value @($left)
N "state backup robocopy exit $rc; left out: webview, $(@($left).Count) logs, captures, setups and DLLs (left-out.tsv)"
# state copy: end
function Get-TreeHash($root) { Get-ChildItem -LiteralPath $root -Recurse -File -Force | Where-Object { $_.Name -ne 'app.log' -and $_.FullName -notlike '*\webview\*' } | Sort-Object FullName | ForEach-Object { "$($_.FullName.Substring($root.Length + 1))`t$($_.Length)`t$((Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash)" } }
Get-TreeHash $src | Set-Content (Join-Path $RunRoot 'state-backup\localappdata-hashes-before.txt')
foreach ($f in 'draft.json', 'live.json', 'settings.json') { Copy-Item (Join-Path $src $f) (Join-Path $RunRoot 'rig-state') -Force }
Copy-Item (Join-Path $src 'presets\*') (Join-Path $RunRoot 'rig-state\presets') -Force
$h = 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\three-views-proto\holefill\hashes.ps1'; & $h -Out (Join-Path $RunRoot 'state-before-hashes.txt') | Out-Null
$st = 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\verify07\tools\state.ps1'; & $st -Out (Join-Path $RunRoot 'state-before.txt') | Out-Null
# gaps audit M4 (2026-12-08): Saved Games Config / Scripts / Hooks, DCS bin (dxgi.dll, CheekyFoveatedDLSS incl. its ini),
# the app's deployed-file list and baseline.json, hashed read-only; finish.ps1 hashes them again after its restore
N (& pwsh -NoProfile -File (Join-Path $PSScriptRoot 'deploy-hashes.ps1') -Out (Join-Path $RunRoot 'state-backup\deploy-hashes-before.tsv') 2>&1 | Out-String).Trim()
$c = 'E:\Storage\Code Projects\DCSControl\tools\runtime-probe\bin\pimax_ctl.exe'
$b = Get-Content (Join-Path $src 'originals\baseline.json') -Raw | ConvertFrom-Json
$saver = if (Get-Process pi_server -ErrorAction SilentlyContinue) { ((& $c get runtime_screen_off_timeout_second 2>&1 | Select-Object -Last 1) | Out-String).Trim() } else { '(Pimax service off: not read)' }
# rig audit 2026-12-08: the pilot's own engine-module files the flights overwrite (Saved Games\DCS\Scripts\DcsQvCull:
# DcsQvCull.log, warmup.json) -> <RunRoot>\pilot-files\; finish.ps1 puts them back (or moves the flights' copies out
# when they were not there at the start)
$qvDir = Join-Path $env:USERPROFILE 'Saved Games\DCS\Scripts\DcsQvCull'; $pf = Join-Path $RunRoot 'pilot-files'; New-Item -ItemType Directory -Force $pf | Out-Null
$pilotFiles = [ordered]@{}
foreach ($n in 'DcsQvCull.log', 'warmup.json') {
  $p = Join-Path $qvDir $n
  if (Test-Path -LiteralPath $p) { Copy-Item -LiteralPath $p -Destination (Join-Path $pf $n) -Force; $pilotFiles[$n] = (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash } else { $pilotFiles[$n] = $null }
}
N "pilot files kept in pilot-files\: $(($pilotFiles.Keys | ForEach-Object { "$_ $(if ($pilotFiles[$_]) { 'copied' } else { 'absent' })" }) -join ', ')"
$found = [ordered]@{ time = (Get-Date).ToString('o'); baselineState = [string]$b.state; appliedProfile = [string]$b.current.profileId; appliedBy = [string]$b.current.appVersion
  pilotFiles = $pilotFiles; pilotFilesDir = $qvDir
  screenSaverKey = $saver; piServiceLauncher = [string](Get-Service PiServiceLauncher).Status; pimaxClient = [bool](Get-Process PimaxClient -ErrorAction SilentlyContinue)
  steamRunning = [bool](Get-Process steam -ErrorAction SilentlyContinue)
  installedApp = $(try { (Get-Content (Join-Path $env:LOCALAPPDATA 'Programs\DcsControl\installation.json') -Raw | ConvertFrom-Json).version } catch { '?' }) }
[IO.File]::WriteAllText((Join-Path $RunRoot 'as-found.json'), ($found | ConvertTo-Json), (New-Object Text.UTF8Encoding($false)))
N "as found: baseline $($found.baselineState) $($found.appliedProfile) by $($found.appliedBy); saver key $saver; PiServiceLauncher $($found.piServiceLauncher); PimaxClient $($found.pimaxClient); Steam running $($found.steamRunning); installed app $($found.installedApp)"
