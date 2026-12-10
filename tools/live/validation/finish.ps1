#Requires -Version 7
# validation-08 end of round: puts the machine back as backup.ps1 found it, then compares.
#   - screen-saver key back to its as-found value (as-found.json; 180 when none was read), read back; flmirror /
#     recorder leftovers stopped; the pilot's DcsQvCull.log / warmup.json put back (rig audit 2026-12-08)
#   - PimaxClient closed when it was closed at the start and prep.ps1 started it (prep-started-pimaxclient.txt)
#   - deploy-hashes.ps1 (gaps audit M4): Saved Games Config / Scripts / Hooks, DCS bin (dxgi.dll, CheekyFoveatedDLSS),
#     the app's deployed files and baseline.json against the start; a non-allowlisted difference = WARN in FINISH DONE
#   - the user's profile re-applied with the CLI of the version that had applied it (as-found.json appliedBy): the installed
#     app's CLI when its version matches, else -RestoreCli, else the 0.7.0 test copy for 0.7.0-preview; when none matches,
#     DCS stays stock (the runner's restore) and steps-agent.log says BY HAND: open DCS Control and press Apply
#   - live.json put back from the backup if anything changed it
#   - user state files, LOCALAPPDATA\DcsControl, ATMOSX / options.lua / Export.lua / installed app, Saved Games Config +
#     Scripts compared with the start
#   - Pimax off (service procedure, StartType stays Automatic) only when it was off at the start
param([Parameter(Mandatory)][string]$RunRoot, [string]$RestoreCli)
$ErrorActionPreference = 'Continue'
function N($s) { $l = "{0:HH:mm:ss} {1}" -f (Get-Date), $s; Add-Content (Join-Path $RunRoot 'steps-agent.log') $l; $l }
if (Get-Process DCS -ErrorAction SilentlyContinue) { N 'DCS still running: finish stops here (close DCS, run finish.ps1 again)'; exit 1 }
Get-Process flmirror -ErrorAction SilentlyContinue | Stop-Process -Force -Confirm:$false
$found = Get-Content (Join-Path $RunRoot 'as-found.json') -Raw | ConvertFrom-Json
$c = 'E:\Storage\Code Projects\DCSControl\tools\runtime-probe\bin\pimax_ctl.exe'
# rig audit 2026-12-08 M4: the saver key goes back to the value backup.ps1 read (as-found.json screenSaverKey); 180 only
# when none was read (Pimax was off at the start)
$saverWant = $(if ([string]$found.screenSaverKey -match '^\d+$') { [string]$found.screenSaverKey } else { '180' })
$saverWhy = $(if ([string]$found.screenSaverKey -match '^\d+$') { 'the as-found value' } else { "180: none read at the start ($($found.screenSaverKey))" })
if (Get-Process pi_server -ErrorAction SilentlyContinue) { & $c set runtime_screen_off_timeout_second $saverWant 2>&1 | Out-Null; N "screen-off key now: $((& $c get runtime_screen_off_timeout_second 2>&1 | Select-Object -Last 1 | Out-String).Trim()) (set $saverWant, $saverWhy)" }
else { N "pi_server not running: screen-off key NOT set (BY HAND if Pimax was used: pimax_ctl set runtime_screen_off_timeout_second $saverWant)" }
$t0 = Get-Date; while ((Get-Process DcsVr.Cli -ErrorAction SilentlyContinue) -and ((Get-Date) - $t0).TotalSeconds -lt 90) { Start-Sleep 2 }
$src = Join-Path $env:LOCALAPPDATA 'DcsControl'
$bk = Join-Path $RunRoot 'state-backup\DcsControl'
if ($found.baselineState -eq 'applied') {
  $cands = @()
  if ($RestoreCli) { $cands += $RestoreCli }
  $cands += (Join-Path $env:LOCALAPPDATA 'Programs\DcsControl\files\DcsVr.Cli.exe')
  $cands += 'E:\DCSC-07-live\app\DcsControl-0.7.0-preview-win-x64\files\DcsVr.Cli.exe'
  $cli = $null
  foreach ($x in $cands) { if ((Test-Path -LiteralPath $x) -and ((& $x help 2>&1 | Select-Object -First 1) -match [regex]::Escape($found.appliedBy) + '$')) { $cli = $x; break } }
  if ($cli) {
    $d = Get-Content (Join-Path $bk 'draft.json') -Raw | ConvertFrom-Json; $pf = Join-Path $RunRoot 'user-profile.json'
    [IO.File]::WriteAllText($pf, ($d.profile | ConvertTo-Json -Depth 10), (New-Object Text.UTF8Encoding($false)))
    $ao = & $cli apply --profile $pf --dcs $d.dcs --options $d.options 2>&1 | Out-String
    N "user profile applied with $((& $cli help 2>&1 | Select-Object -First 1)) ($cli, exit $LASTEXITCODE): $(($ao.Trim() -split "`n" | Select-Object -Last 2) -join ' ')"
  } else { N "BY HAND: no CLI of version '$($found.appliedBy)' found ($($cands -join '; ')): DCS is left stock. Open DCS Control $($found.appliedBy) and press Apply." }
} else { N "the app's state was '$($found.baselineState)' at the start: left as the runner's restore made it" }
$b = Get-Content (Join-Path $src 'originals\baseline.json') -Raw | ConvertFrom-Json; N "baseline now $($b.state) $($b.current.profileId) by $($b.current.appVersion) (at the start: $($found.baselineState) $($found.appliedProfile) by $($found.appliedBy))"
# rig audit 2026-12-08: the pilot's DcsQvCull.log / warmup.json as backup.ps1 found them (the flights' copies kept in
# <RunRoot>\pilot-files-after\; a file absent at the start is moved there, not deleted)
if ($found.pilotFiles) {
  $qvDir = [string]$found.pilotFilesDir; $pf = Join-Path $RunRoot 'pilot-files'; $pa = Join-Path $RunRoot 'pilot-files-after'
  foreach ($n in 'DcsQvCull.log', 'warmup.json') {
    $live = Join-Path $qvDir $n; $had = [string]$found.pilotFiles.$n
    try {
      if ((Test-Path -LiteralPath $live) -and (-not $had -or (Get-FileHash -LiteralPath $live -Algorithm SHA256).Hash -ne $had)) { New-Item -ItemType Directory -Force $pa | Out-Null; Copy-Item -LiteralPath $live -Destination (Join-Path $pa $n) -Force }
      if ($had) {
        [IO.Directory]::CreateDirectory($qvDir) | Out-Null
        if (-not (Test-Path -LiteralPath $live) -or (Get-FileHash -LiteralPath $live -Algorithm SHA256).Hash -ne $had) { Copy-Item -LiteralPath (Join-Path $pf $n) -Destination $live -Force; N "pilot file $n put back" } else { N "pilot file ${n}: unchanged" }
      } elseif (Test-Path -LiteralPath $live) { Move-Item -LiteralPath $live -Destination (Join-Path $pa $n) -Force; N "pilot file ${n}: absent at the start, the flights' copy moved to pilot-files-after\" }
      else { N "pilot file ${n}: absent at the start and now" }
    } catch { N "pilot file ${n}: NOT put back ($($_.Exception.Message)); BY HAND: copy $(Join-Path $pf $n) to $live" }
  }
} else { N 'pilot files: not recorded by backup.ps1 (older round)' }
$lj = Join-Path $src 'live.json'; $lb = Join-Path $bk 'live.json'
if ((Test-Path $lb) -and (Get-FileHash $lj).Hash -ne (Get-FileHash $lb).Hash) { Copy-Item $lj (Join-Path $RunRoot 'live.json.after-run') -Force; Copy-Item $lb $lj -Force; N 'live.json put back from the backup' }
foreach ($n in 'draft.json', 'live.json', 'settings.json', 'presets\active.txt', 'presets\Default.json') {
  $a = (Get-FileHash (Join-Path $src $n)).Hash; $k = (Get-FileHash (Join-Path $bk $n)).Hash; N "user file ${n}: $(if ($a -eq $k) { 'identical to the backup' } else { 'DIFFERENT from the backup' })"
}
function Get-TreeHash($root) { Get-ChildItem -LiteralPath $root -Recurse -File -Force | Where-Object { $_.Name -ne 'app.log' -and $_.FullName -notlike '*\webview\*' } | Sort-Object FullName | ForEach-Object { "$($_.FullName.Substring($root.Length + 1))`t$($_.Length)`t$((Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash)" } }
Get-TreeHash $src | Set-Content (Join-Path $RunRoot 'state-backup\localappdata-hashes-after.txt')
$cmp = @(Compare-Object (Get-Content (Join-Path $RunRoot 'state-backup\localappdata-hashes-before.txt')) (Get-Content (Join-Path $RunRoot 'state-backup\localappdata-hashes-after.txt')))
$paths = $cmp | ForEach-Object { ($_.InputObject -split "`t")[0] } | Sort-Object -Unique
N "LOCALAPPDATA\DcsControl vs before: $($paths.Count) paths differ: $(($paths | ForEach-Object { ($_ -split '\\')[0..1] -join '\' } | Sort-Object -Unique) -join ', ')"
$paths | Set-Content (Join-Path $RunRoot 'state-backup\localappdata-diff-paths.txt')
$h = 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\three-views-proto\holefill\hashes.ps1'; & $h -Out (Join-Path $RunRoot 'state-after-hashes.txt') | Out-Null; N (& $h -Compare (Join-Path $RunRoot 'state-before-hashes.txt'), (Join-Path $RunRoot 'state-after-hashes.txt') | Out-String).Trim()
$st = 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\verify07\tools\state.ps1'; & $st -Out (Join-Path $RunRoot 'state-after.txt') | Out-Null; N (& $st -Compare (Join-Path $RunRoot 'state-before.txt'), (Join-Path $RunRoot 'state-after.txt') | Out-String).Trim()
# gaps audit M4 (2026-12-08): Saved Games Config / Scripts / Hooks, DCS bin (dxgi.dll, CheekyFoveatedDLSS incl. its ini),
# the app's deployed files and baseline.json against backup.ps1's hashes, after the restore above; allowlisted
# differences (files DCS / third parties / the app's modules rewrite) are listed, the others are a WARN in the summary
$dhBefore = Join-Path $RunRoot 'state-backup\deploy-hashes-before.tsv'; $dhAfter = Join-Path $RunRoot 'state-backup\deploy-hashes-after.tsv'
$deployWarn = $null
if (Test-Path -LiteralPath $dhBefore) {
  $dh = Join-Path $PSScriptRoot 'deploy-hashes.ps1'
  & pwsh -NoProfile -File $dh -Out $dhAfter -Include $dhBefore | Out-Null
  $dl = @(& pwsh -NoProfile -File $dh -Before $dhBefore -After $dhAfter -Report (Join-Path $RunRoot 'deploy-diff.txt') 2>&1); $dc = $LASTEXITCODE
  foreach ($l in $dl) { N "$l" }
  if ($dc -ne 0) { $deployWarn = "$(@($dl | Where-Object { "$_" -like 'WARN *' }).Count) deployed / Saved Games file(s) differ from the start and are not allowlisted (deploy-diff.txt)$(if ($dc -eq 2) { ': the comparison could not run' })" }
} else { N 'deploy hashes: no before file (older round): not compared' }
N "quiet.lock present: $(Test-Path 'E:\Storage\Code Projects\DCSControl\artifacts\.lane\quiet.lock')"
if ($found.piServiceLauncher -ne 'Running' -and -not $found.pimaxClient) {
  $s = "Stop-Service PiServiceLauncher -Force`nGet-Process PiPlayService,PiPlatformService_64,pi_server,pi_overlay,pi_vst,PimaxClient -ErrorAction SilentlyContinue | Stop-Process -Force"
  $f = Join-Path $env:TEMP 'pimax-off-v8.ps1'; Set-Content $f $s; Start-Process pwsh -Verb RunAs -ArgumentList '-NoProfile', '-WindowStyle', 'Hidden', '-File', $f -Wait -WindowStyle Hidden; Start-Sleep 5
  N "Pimax off: service $((Get-Service PiServiceLauncher).Status) $((Get-Service PiServiceLauncher).StartType); left: '$((Get-Process PiPlayService,PiPlatformService_64,pi_server,pi_overlay,pi_vst,PimaxClient -ErrorAction SilentlyContinue | ForEach-Object Name) -join ' ')'"
} elseif (-not $found.pimaxClient -and (Test-Path -LiteralPath (Join-Path $RunRoot 'prep-started-pimaxclient.txt'))) {
  # rig audit M4: the service was on but the client closed at the start, and prep started it: the client is closed again
  Get-Process PimaxClient -ErrorAction SilentlyContinue | ForEach-Object { try { [void]$_.CloseMainWindow(); if (-not $_.WaitForExit(15000)) { $_ | Stop-Process -Force -Confirm:$false } } catch { } }
  N "PimaxClient closed (closed at the start, prep started it); service $((Get-Service PiServiceLauncher).Status) left as found"
} else { N "Pimax left on: it was on at the start (service $($found.piServiceLauncher), client $($found.pimaxClient))" }
if ($deployWarn) { N "WARN: $deployWarn" }
N "FINISH DONE$(if ($deployWarn) { " - WARN: $deployWarn" })"
