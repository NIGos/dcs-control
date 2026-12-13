#Requires -Version 7
# fly-r12-queue.ps1 (2026-12-11): the r12 night queue on DCS 2.9.33.31054, trial-r12 (r12/integ bc02bccf), one flight after the
# other, in the coordinator's order: verify -> rcsmoke -> water -> vbgate -> vbpin -> sfilt -> ofxr (0219) -> stock -> sharphud ->
# night -> soak. Every flight after verify needs today's verify PASS (verifyr12\last-verifyr12.json). vbpin flies only with
# -WithVbpin (the conductor decides after reading the verify vsound arm's pin_legs). soak only with -WithSoak.
#   pwsh -NoProfile -File fly-r12-queue.ps1 [-From <part>] [-Only <part,...>] [-WithVbpin] [-WithSoak] [-ListOnly] [-Log <file>]
# -ListOnly: every part's pre-flight only (-PreflightOnly / -ListOnly), nothing flies. Each runner holds the quiet lock itself
# (go-fgdiag.ps1); between parts DCS is closed by the rig. Every line goes to the log.
param([ValidateSet('verify', 'rcsmoke', 'water', 'vbgate', 'vbpin', 'sfilt', 'ofxr', 'stock', 'sharphud', 'night', 'soak')][string]$From = 'verify',
  [string]$Only, [switch]$WithVbpin, [switch]$WithSoak, [switch]$ListOnly, [string]$Log)
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
if (-not $Log) { $Log = Join-Path $Live 'session-2026-12-11-r12.log' }
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8 }
$all = @('verify', 'rcsmoke', 'water', 'vbgate') + $(if ($WithVbpin) { @('vbpin') }) + @('sfilt', 'ofxr', 'stock', 'sharphud', 'night') + $(if ($WithSoak) { @('soak') })
$parts = @($all | Select-Object -Skip ([Math]::Max(0, [Array]::IndexOf($all, $From))))
if ($Only) { $want = $Only -split ','; $parts = @($all | Where-Object { $_ -in $want }) }
$began = Get-Date
L "=== $(Get-Date -Format HH:mm:ss) r12 queue: $($parts -join ', ')$(if ($ListOnly) { ' (LIST ONLY)' })"
foreach ($p in $parts) {
  if ($p -ne 'verify' -and -not $ListOnly) {
    $lj = Join-Path $Live 'verifyr12\last-verifyr12.json'
    $v = $null; $at = $null
    if (Test-Path -LiteralPath $lj) { try { $j = Get-Content -LiteralPath $lj -Raw | ConvertFrom-Json; $v = [string]$j.verdict; $at = [datetime]$j.at } catch { } }
    if ($v -notmatch '^PASS' -or -not $at -or $at -lt (Get-Date).Date) {
      L "=== r12 queue STOPPED before $p`: verify verdict '$v' (needs PASS today)"; exit 2
    }
  }
  $f = switch ($p) { 'sfilt' { 'fly-r12-reopen.ps1' } default { "fly-r12-$p.ps1" } }
  $a = @('-NoProfile', '-File', (Join-Path $Live $f))
  if ($p -eq 'sfilt') { $a += @('-Item', 'sfilt') }
  if ($p -eq 'vbgate') { $a += @('-Log', $Log); if ($ListOnly) { $a += '-ListOnly' } }
  elseif ($ListOnly) { $a += '-PreflightOnly' }
  L "=== $(Get-Date -Format HH:mm:ss) part $p start: pwsh $($a -join ' ')"
  & pwsh @a *>&1 | ForEach-Object { L ([string]$_) }
  L "=== $(Get-Date -Format HH:mm:ss) part $p exit $LASTEXITCODE"
  if ($p -eq 'verify' -and -not $ListOnly) {
    $lj = Join-Path $Live 'verifyr12\last-verifyr12.json'
    $v = $(if (Test-Path -LiteralPath $lj) { [string](Get-Content -LiteralPath $lj -Raw | ConvertFrom-Json).verdict } else { 'none' })
    if ($v -notmatch '^PASS') { L "=== r12 queue STOPPED after verify: $v"; exit 2 }
  }
}
L "=== $(Get-Date -Format HH:mm:ss) R12 QUEUE DONE ($([int]((Get-Date) - $began).TotalMinutes) min)"
exit 0
