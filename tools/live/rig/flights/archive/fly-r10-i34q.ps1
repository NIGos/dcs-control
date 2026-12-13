#Requires -Version 7
# fly-r10-i34q.ps1 (2026-12-10, from the fly-r9-*.ps1 queue scripts; those are not changed): OPTIONAL issue34 with Quad Views (gen-block4 -I34Views Quad: ni300 ni85 ni85 ni300, the app's bundled Quad Views), ~26 min, 4 starts.
# Trial: trial-r10 (r10/integ c1ab305e, DCS 2.9.33.31054), Repo = the r10-integ worktree; issue34 flies the round 5 `trial` package (requiresNot 21cee710: fix A is in r10, so r10 cannot fly it).
#   pwsh -NoProfile -File fly-r10-i34q.ps1 [-ListOnly] [-Log <file>]
# Every line goes to the log with Out-File -Append (no tee, nothing held open). -ListOnly: log the command, fly nothing.
# Pre-flight: run-block1.ps1 (via run-block4) -Only issue34: copies the r5 payload into live\engine\payload, requiresNot 21cee710, test-clickfly-passthrough.ps1 on go-fgdiag; the ni arms load no DcsQvCull module.
param([switch]$ListOnly, [string]$Log)
$ErrorActionPreference = 'Continue'
$Live = $PSScriptRoot
$R10 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r10'
$R5 = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial'
$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r10-integ'
$Heavy = 'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\live\missions\heavy_germany_f4.miz'
if (-not $Log) { $Log = Join-Path $Live 'session-2026-12-10-r10.log' }
function L([string]$m) { $m | Out-File -LiteralPath $Log -Append -Encoding utf8 }
function Fly([string]$Part, [string]$File, [string[]]$A) {
  $cmd = @('-NoProfile', '-File', (Join-Path $Live $File)) + $A
  L "=== $(Get-Date -Format HH:mm:ss) part $Part start: pwsh $($cmd -join ' ')"
  if ($ListOnly) { L "=== $(Get-Date -Format HH:mm:ss) part $Part listed only"; return 0 }
  & pwsh @cmd *>&1 | ForEach-Object { L ([string]$_) }
  $rc = $LASTEXITCODE
  L "=== $(Get-Date -Format HH:mm:ss) part $Part exit $rc"
  return $rc
}
# block4\ and plan4.json are the Stereo generation: copied aside (block4.bak-i34q-<stamp>, plan4.json.bak-i34q-<stamp>), Quad
# generated (gen-block4.ps1 -I34Views Quad), flown, then the copies are put back byte for byte (also after a failure).
$st = Get-Date -Format 'yyyyMMdd-HHmm'
$b4 = Join-Path $Live 'block4'; $p4 = Join-Path $Live 'plan4.json'
$bb = Join-Path $Live "block4.bak-i34q-$st"; $pb = Join-Path $Live "plan4.json.bak-i34q-$st"
L "=== $(Get-Date -Format HH:mm:ss) part R10-I34Q: block4 -> $bb, plan4.json -> $pb; gen-block4.ps1 -I34Views Quad"
if ($ListOnly) { $null = Fly 'R10-I34Q issue34 Quad (r5 trial)' 'run-block4.ps1' @('-Trial', $R5, '-Repo', $Repo, '-Only', 'issue34'); L "=== part R10-I34Q: Quad not generated (list only)"; exit 0 }
Copy-Item -LiteralPath $b4 -Destination $bb -Recurse; Copy-Item -LiteralPath $p4 -Destination $pb
$rc = 2
try {
  & pwsh -NoProfile -File (Join-Path $Live 'gen-block4.ps1') -I34Views Quad *>&1 | ForEach-Object { L ([string]$_) }
  if ($LASTEXITCODE -ne 0) { L "=== gen-block4 -I34Views Quad exit $($LASTEXITCODE): not flying" }
  else { $rc = Fly 'R10-I34Q issue34 Quad (r5 trial)' 'run-block4.ps1' @('-Trial', $R5, '-Repo', $Repo, '-Only', 'issue34') }
} finally {
  Get-ChildItem -LiteralPath $b4 -Filter *.json | Remove-Item -Force
  Copy-Item -Path (Join-Path $bb '*') -Destination $b4 -Force; Copy-Item -LiteralPath $pb -Destination $p4 -Force
  L "=== $(Get-Date -Format HH:mm:ss) part R10-I34Q: block4 and plan4.json restored from $bb / $pb (Stereo)"
}
L 'I34Q DONE'
exit $rc
