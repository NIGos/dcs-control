#Requires -Version 7
# fly-r12f-queue.ps1 (2026-12-13): the 0.7.7 round, one session on ONE package (-Trial / -Commit, passed to every part; nothing
# hard-wired to a package), in the coordinator's order:
#   rcsmoke -> verify -> i34mon (GitHub #34 monitor starts) -> q14 -> q41gain -> govfg (Q35) -> q13 -> q6heavy -> soak (last)
# Gates: a smoke FAIL stops the queue; every part after verify needs a verify PASS written TODAY (verifyr12\last-verifyr12.json);
# soak flies only after a smoke PASS in this session (-LegWaitSec 240). Each part holds the quiet lock itself; between parts DCS
# is closed by the rig. Log: per part start / end / exit, the part's verdict (live\<item>\last-<item>.json written by this part,
# else its "VERDICT" line), and the session's total minutes.
#   pwsh -NoProfile -File fly-r12f-queue.ps1 -Trial <package> -Commit <sha prefix> [-From <part>] [-Only <part,...>]
#        [-ListOnly] [-Log <file>]
# -ListOnly: every part's pre-flight only (-PreflightOnly), no gates, nothing flies.
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit,
  [ValidateSet('rcsmoke', 'verify', 'i34mon', 'q14', 'q41gain', 'govfg', 'q13', 'q6heavy', 'soak')][string]$From = 'rcsmoke',
  [string]$Only, [switch]$ListOnly, [string]$Log)
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
if (-not $Log) { $Log = Join-Path $Live "session-$(Get-Date -Format 'yyyy-MM-dd')-r12f.log" }
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8; Write-Host $m }
$all = @('rcsmoke', 'verify', 'i34mon', 'q14', 'q41gain', 'govfg', 'q13', 'q6heavy', 'soak')
$item = @{ rcsmoke = 'rcsmoke'; verify = 'verifyr12'; i34mon = 'i34mon'; q14 = 'q14'; q41gain = 'q41gain'; govfg = 'govfg'; q13 = 'q13'; q6heavy = 'q6heavy'; soak = 'soak' }
$parts = @($all | Select-Object -Skip ([Math]::Max(0, [Array]::IndexOf($all, $From))))
if ($Only) { $want = $Only -split ','; $bad = @($want | Where-Object { $_ -notin $all }); if ($bad.Count) { Write-Host "unknown part(s): $($bad -join ', ')"; exit 2 }; $parts = @($all | Where-Object { $_ -in $want }) }
if (-not (Test-Path -LiteralPath (Join-Path $Trial 'files\DcsVr.Cli.exe'))) { Write-Host "no package at $Trial (files\DcsVr.Cli.exe)"; exit 2 }
function Get-Last([string]$p, [datetime]$since) {
  $lj = Join-Path $Live "$($item[$p])\last-$($item[$p]).json"
  if (-not (Test-Path -LiteralPath $lj)) { return $null }
  try { $j = Get-Content -LiteralPath $lj -Raw | ConvertFrom-Json; if ([datetime]$j.at -ge $since) { return $j } } catch { }
  $null
}
$began = Get-Date; $smoke = $null; $res = [ordered]@{}
L "=== $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') r12f queue on $Trial (commit $Commit): $($parts -join ', ')$(if ($ListOnly) { ' (LIST ONLY)' })"
foreach ($p in $parts) {
  if (-not $ListOnly -and $p -notin 'rcsmoke', 'verify') {
    $lj = Join-Path $Live 'verifyr12\last-verifyr12.json'
    $v = $null; $at = $null
    if (Test-Path -LiteralPath $lj) { try { $j = Get-Content -LiteralPath $lj -Raw | ConvertFrom-Json; $v = [string]$j.verdict; $at = [datetime]$j.at } catch { } }
    if ($v -notmatch '^PASS' -or -not $at -or $at -lt (Get-Date).Date) { L "=== r12f queue STOPPED before $p`: verify verdict '$v' at '$at' (needs PASS today)"; break }
  }
  if (-not $ListOnly -and $p -eq 'soak' -and $smoke -notmatch '^SMOKE PASS') { L "=== r12f queue: soak NOT flown (no smoke PASS in this session: '$smoke')"; break }
  # placeholder hooks for parts still being built (enable and give them their own part when they exist):
  # if ($p -eq 'q14') { <#68 FG mode hotkey: a key-step check of the FG mode hotkey (Ctrl+Alt+G cycle) on the verify package> }
  # if ($p -eq 'q41gain') { <#73 panel message: the in-headset panel message seen in a capture after apply> }
  # if ($p -eq 'q13') { <#65 own Quad Views route: a start on the app's own Quad Views layer instead of mbucchia's> }
  $a = @('-NoProfile', '-File', (Join-Path $Live "fly-r12-$p.ps1"), '-Trial', $Trial, '-Commit', $Commit)
  if ($p -eq 'soak') { $a += @('-LegWaitSec', '240') }
  if ($ListOnly) { $a += '-PreflightOnly' }
  $t0 = Get-Date
  L "=== $(Get-Date -Format HH:mm:ss) part $p start: pwsh $($a -join ' ')"
  $vline = $null
  & pwsh @a *>&1 | ForEach-Object { $s = [string]$_; if ($s -match '^VERDICT ') { $vline = $s }; if ($s -match '^pre-flight: FAIL') { $vline = $s }; $s | Out-File -LiteralPath $Log -Append -Encoding utf8 }
  $rc = $LASTEXITCODE
  $j = $(if (-not $ListOnly) { Get-Last $p $t0 })
  $verdict = $(if ($j) { [string]$j.verdict } elseif ($vline) { $vline -replace '^VERDICT [^:]+:\s*', '' } else { 'none' })
  $res[$p] = "$verdict (exit $rc, $([int]((Get-Date) - $t0).TotalMinutes) min)"
  L "=== $(Get-Date -Format HH:mm:ss) part $p end: exit $rc, $([math]::Round(((Get-Date) - $t0).TotalMinutes, 1)) min; verdict: $verdict"
  if ($ListOnly) { continue }
  if ($p -eq 'rcsmoke') { $smoke = $verdict; if ($verdict -notmatch '^SMOKE PASS') { L "=== r12f queue STOPPED after rcsmoke: $verdict"; break } }
  if ($p -eq 'verify' -and $verdict -notmatch '^PASS') { L "=== r12f queue STOPPED after verify: $verdict"; break }
}
L "=== $(Get-Date -Format HH:mm:ss) r12f queue summary:"
foreach ($k in $res.Keys) { L "    $k`: $($res[$k])" }
L "=== $(Get-Date -Format HH:mm:ss) R12F QUEUE DONE ($([int]((Get-Date) - $began).TotalMinutes) min total)"
exit 0
