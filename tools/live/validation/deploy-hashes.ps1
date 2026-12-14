#Requires -Version 7
# Gaps audit M4 (2026-12-08): before/after hashes of what a round can change outside the app's 5 state files. READ ONLY:
# nothing is written under Saved Games, DCS or %LOCALAPPDATA%\DcsControl; only -Out / -Report files.
#   pwsh -NoProfile -File deploy-hashes.ps1 -Out <before.tsv>                               (backup.ps1, round start)
#   pwsh -NoProfile -File deploy-hashes.ps1 -Out <after.tsv> -Include <before.tsv>          (finish.ps1, after the restore)
#   pwsh -NoProfile -File deploy-hashes.ps1 -Before <before.tsv> -After <after.tsv> [-Report <diff.txt>]
# What is hashed:
#   - Saved Games\DCS\Config, Scripts (its Hooks too) and Hooks, every file, recursively
#   - DCS's bin: dxgi.dll, the whole CheekyFoveatedDLSS folder (its ini), CheekyFoveatedDLSS-Loader.log
#   - every file of the app's own deployed-file list (originals\baseline.json current.entries[].path): DCS bin, Saved
#     Games, the managed profile folder
#   - %LOCALAPPDATA%\DcsControl\originals\baseline.json raw, and "normalised" (createdAt, lastActionAt, since and the
#     apply id left out: a re-apply of the same profile gives the same normalised hash)
#   -Include: the paths of a before file are hashed too (a file gone since the start shows as removed)
# Allowlist (files DCS, the app's modules or third parties rewrite themselves; reported, not warned):
#   InstantActionGeneratorParams.lua, steam_authdata.bin, loaderSettings.json (DCS); Scripts\export.lua (DCRealistic / SimHaptic rewrite it),
#   rkApps_Export.lua, rkApps_config.json (SimHaptic); baseline.json.prev; logs (*.log, *.log.*, files under a Logs
#   folder); the deployed entries' own runtimeLogs patterns (the module's reports, csv, flags, payload copies, warmup.json);
#   baseline.json when only its timestamps differ.
# Compare output: one summary line "deploy hashes: ..." and, per difference, "WARN <what> <path>" (not allowlisted) or
# "allowed <what> <path> (<why>)". Exit 0; 3 when a non-allowlisted difference exists; 2 on a bad input.
param([string]$Out, [string]$Include, [string]$Before, [string]$After, [string]$Report)
$ErrorActionPreference = 'Continue'
$State = Join-Path $env:LOCALAPPDATA 'DcsControl'
$SG = Join-Path $env:USERPROFILE 'Saved Games\DCS'
$BaselinePath = Join-Path $State 'originals\baseline.json'

function Get-Sha([string]$p) {
  try { $fs = [IO.File]::Open($p, 'Open', 'Read', 'ReadWrite,Delete'); try { ([BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($fs)) -replace '-', '').ToLowerInvariant() } finally { $fs.Dispose() } } catch { 'unreadable' }
}
function Get-NormalisedBaseline([string]$p) {
  try { $j = [IO.File]::ReadAllText($p) | ConvertFrom-Json -AsHashtable } catch { return 'unreadable' }
  $drop = { param($o) if ($o -is [System.Collections.IDictionary]) { foreach ($k in @($o.Keys)) { if ($k -in 'createdAt', 'lastActionAt', 'since') { $o.Remove($k) } else { & $drop $o[$k] } } } elseif ($o -is [System.Collections.IList]) { foreach ($x in $o) { & $drop $x } } }
  & $drop $j; if ($j.current -is [System.Collections.IDictionary]) { $j.current.Remove('id') }
  $b = [Text.Encoding]::UTF8.GetBytes(($j | ConvertTo-Json -Depth 30 -Compress))
  ([BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($b)) -replace '-', '').ToLowerInvariant()
}
function Read-Tsv([string]$p) {
  $rows = @{}; $allow = [Collections.Generic.List[string]]::new()
  foreach ($l in [IO.File]::ReadAllLines($p)) {
    if (-not $l -or $l.StartsWith('#')) { continue }
    $c = $l -split "`t"
    if ($c[0] -eq 'allow') { $allow.Add($c[1]) } else { $rows[$c[1]] = [pscustomobject]@{ kind = $c[0]; path = $c[1]; length = $c[2]; sha = $c[3] } }
  }
  [pscustomobject]@{ rows = $rows; allow = $allow }
}

if ($Out) {
  $files = [Collections.Generic.Dictionary[string, string]]::new([StringComparer]::OrdinalIgnoreCase)   # path -> kind
  foreach ($d in 'Config', 'Scripts', 'Hooks') { $p = Join-Path $SG $d; if (Test-Path -LiteralPath $p) { foreach ($f in Get-ChildItem -LiteralPath $p -Recurse -File -Force -ErrorAction SilentlyContinue) { $files[$f.FullName] = "savedgames-$($d.ToLowerInvariant())" } } }
  $bl = $(try { [IO.File]::ReadAllText($BaselinePath) | ConvertFrom-Json } catch { $null })
  $draft = $(try { [IO.File]::ReadAllText((Join-Path $State 'draft.json')) | ConvertFrom-Json } catch { $null })
  $bin = $(if ($draft -and $draft.dcs) { Split-Path ([string]$draft.dcs) -Parent })
  if ($bin -and (Test-Path -LiteralPath $bin)) {
    foreach ($n in 'dxgi.dll', 'CheekyFoveatedDLSS-Loader.log') { $p = Join-Path $bin $n; if (Test-Path -LiteralPath $p) { $files[$p] = 'dcs-bin' } }
    $ck = Join-Path $bin 'CheekyFoveatedDLSS'; if (Test-Path -LiteralPath $ck) { foreach ($f in Get-ChildItem -LiteralPath $ck -Recurse -File -Force -ErrorAction SilentlyContinue) { $files[$f.FullName] = 'dcs-bin' } }
  }
  $allow = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
  foreach ($e in @($(if ($bl -and $bl.current) { $bl.current.entries }) | Where-Object { $_ })) {
    $p = [string]$e.path; if ($p -and -not $files.ContainsKey($p)) { $files[$p] = 'deployed' }
    foreach ($r in @($e.runtimeLogs | Where-Object { $_ })) { [void]$allow.Add([string]$r) }
  }
  foreach ($e in @($(if ($bl) { $bl.files }) | Where-Object { $_ })) { foreach ($r in @($e.runtimeLogs | Where-Object { $_ })) { [void]$allow.Add([string]$r) } }
  if ($Include -and (Test-Path -LiteralPath $Include)) { foreach ($k in (Read-Tsv $Include).rows.Keys) { if (-not $files.ContainsKey($k) -and $k -notlike '<*') { $files[$k] = 'from-before' } } }
  $sb = [Text.StringBuilder]::new()
  [void]$sb.AppendLine("# deploy-hashes $((Get-Date).ToString('o')) dcs-bin=$bin")
  foreach ($k in ($files.Keys | Sort-Object)) {
    if (Test-Path -LiteralPath $k -PathType Leaf) { $len = (Get-Item -LiteralPath $k -Force).Length; [void]$sb.AppendLine("$($files[$k])`t$k`t$len`t$(Get-Sha $k)") }
    else { [void]$sb.AppendLine("$($files[$k])`t$k`t-`tabsent") }
  }
  if (Test-Path -LiteralPath $BaselinePath) {
    [void]$sb.AppendLine("baseline`t$BaselinePath`t$((Get-Item -LiteralPath $BaselinePath).Length)`t$(Get-Sha $BaselinePath)")
    [void]$sb.AppendLine("baseline-normalised`t<baseline.json normalised>`t-`t$(Get-NormalisedBaseline $BaselinePath)")
  } else { [void]$sb.AppendLine("baseline`t$BaselinePath`t-`tabsent") }
  foreach ($a in ($allow | Sort-Object)) { [void]$sb.AppendLine("allow`t$a") }
  [IO.File]::WriteAllText($Out, $sb.ToString(), (New-Object Text.UTF8Encoding($false)))
  "deploy hashes: $($files.Count + 1) files written to $Out ($($allow.Count) runtime patterns from the app's list)"
  exit 0
}

if (-not ($Before -and $After -and (Test-Path -LiteralPath $Before) -and (Test-Path -LiteralPath $After))) { 'deploy hashes: -Before and -After files needed'; exit 2 }
$b = Read-Tsv $Before; $a = Read-Tsv $After
$patterns = @($b.allow) + @($a.allow) | Sort-Object -Unique
$sgScripts = Join-Path $SG 'Scripts'
function Get-AllowWhy([string]$p) {
  $leaf = Split-Path $p -Leaf
  if ($leaf -in 'InstantActionGeneratorParams.lua', 'steam_authdata.bin', 'loaderSettings.json') { return 'DCS rewrites it' }
  if ($leaf -in 'rkApps_Export.lua', 'rkApps_config.json') { return 'SimHaptic rewrites it' }
  if ($leaf -ieq 'export.lua' -and (Split-Path $p -Parent) -ieq $sgScripts) { return 'DCRealistic / SimHaptic rewrite it' }
  if ($leaf -ieq 'baseline.json.prev') { return 'the app rewrites it' }
  if ($leaf -match '\.log$|\.log\.' -or $p -match '\\[Ll]ogs\\') { return 'a log' }
  foreach ($pt in $patterns) { if ($p -like $pt) { return "runtime file of the app's list ($(Split-Path $pt -Leaf))" } }
  $null
}
$keys = @($b.rows.Keys) + @($a.rows.Keys) | Where-Object { $_ -notlike '<*' } | Sort-Object -Unique
$diffs = [Collections.Generic.List[object]]::new()
foreach ($k in $keys) {
  $x = $b.rows[$k]; $y = $a.rows[$k]
  $hx = $(if ($x) { $x.sha } else { 'absent' }); $hy = $(if ($y) { $y.sha } else { 'absent' })
  if ($hx -eq $hy) { continue }
  $what = $(if ($hx -eq 'absent') { 'added' } elseif ($hy -eq 'absent') { 'removed' } else { 'changed' })
  $why = Get-AllowWhy $k
  if (-not $why -and $k -ieq $BaselinePath) {
    $nx = $b.rows['<baseline.json normalised>']; $ny = $a.rows['<baseline.json normalised>']
    if ($nx -and $ny -and $nx.sha -eq $ny.sha) { $why = 'timestamps / apply id only (normalised hash equal)' }
  }
  $diffs.Add([pscustomobject]@{ what = $what; path = $k; why = $why })
}
$bad = @($diffs | Where-Object { -not $_.why })
$lines = @("deploy hashes: $($keys.Count) files compared; $($diffs.Count) differ: $($diffs.Count - $bad.Count) allowlisted, $($bad.Count) NOT allowlisted")
$lines += @($bad | ForEach-Object { "WARN $($_.what) $($_.path)" })
$lines += @($diffs | Where-Object { $_.why } | ForEach-Object { "allowed $($_.what) $($_.path) ($($_.why))" })
if ($Report) { [IO.File]::WriteAllLines($Report, [string[]]$lines, (New-Object Text.UTF8Encoding($false))) }
$lines
exit $(if ($bad.Count) { 3 } else { 0 })
