#Requires -Version 7
# live-prep (2026-12-07): every read-out command of LIVE_PLAN on a block's results, one markdown summary with a verdict
# per item (readout_block1.py has the rules). Read only, except -Export (the ETW / Nsight exports of the heavy flight).
#   pwsh -NoProfile -File readout-block1.ps1 -Run <fg-diag runs\<stamp>> [-Block block1|night|block2] [-Repo <checkout>]
#        [-Export] [-Substitute <arm folder>] [-Out <file.md>]
# -Run: the go-fgdiag round folder run-block1.ps1 printed (artifacts\motion-study\fg-diag\runs\<yyyyMMdd-HHmm>).
# -Repo: the checkout with every reader (default the integration worktree f7-integ; f7-live-prep when f7-integ lacks one).
# -Export: first runs etwcap.ps1 -ExportOnly on every etw-* folder and nsys-gpumetrics.ps1 -ExportOnly on nsys\ of the
#   run (DCS must be closed; below normal priority). run-block1.ps1 does it after the flights.
# -Substitute: a dry run of the read-outs, every arm read from that one old arm folder.
# Output: <Run>\readout-<block>.md (or -Out) and <folder of the md>\readout\<item>-<tool>.txt.
# -Block block2 (2026-12-08): readout_block2.py with plan2.json; -Block1Run: block 1's round (G11 launch-to-launch MDE).
# -Block block3 (2026-12-08): readout_block3.py with plan3.json; -Block2Run: block 2's round (A1's pooled starts).
param([Parameter(Mandatory)][string]$Run, [ValidateSet('block1', 'night', 'block2', 'block3')][string]$Block = 'block1',
  [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ', [switch]$Export, [string]$Substitute, [string]$Out,
  [string]$HeavyMission, [string]$Block1Run, [string]$Block2Run)   # -HeavyMission: the heavy item is NO DATA when dcs.log shows another mission flown
$ErrorActionPreference = 'Stop'
try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch { }
$Live = $PSScriptRoot
if (-not (Test-Path -LiteralPath $Run)) { throw "run folder not found: $Run" }
$fallback = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-live-prep'
if (-not (Test-Path -LiteralPath (Join-Path $Repo 'tools\bench\launchvar.py')) -and (Test-Path -LiteralPath (Join-Path $fallback 'tools\bench\launchvar.py'))) {
  Write-Host "readers not found in $Repo; using $fallback"; $Repo = $fallback
}
if ($Export) {
  if (Get-Process DCS -ErrorAction SilentlyContinue) { throw 'DCS is running: exports after DCS has closed' }
  $etwcap = Join-Path $Repo 'tools\etw\etwcap.ps1'; $nsys = Join-Path $Repo 'tools\etw\nsys-gpumetrics.ps1'
  foreach ($d in Get-ChildItem -LiteralPath $Run -Recurse -Directory -Filter 'etw-*') {
    if (Test-Path -LiteralPath (Join-Path $d.FullName 'dump.txt')) { Write-Host "export done already: $($d.FullName)"; continue }
    Write-Host "etwcap -ExportOnly $($d.FullName)"
    & pwsh -NoProfile -File $etwcap -ExportOnly $d.FullName
  }
  foreach ($d in Get-ChildItem -LiteralPath $Run -Recurse -Directory -Filter 'nsys') {
    if (Get-ChildItem -LiteralPath $d.FullName -Filter *.sqlite -ErrorAction SilentlyContinue) { continue }
    Write-Host "nsys-gpumetrics -ExportOnly $($d.FullName)"
    & pwsh -NoProfile -File $nsys -ExportOnly $d.FullName
  }
}
$a = @('-3', '-I', (Join-Path $Live 'readout_block1.py'), '--run', $Run, '--block', $Block, '--repo', $Repo, '--plan', (Join-Path $Live 'plan.json'))
if ($Block -eq 'block2') { $a = @('-3', '-I', (Join-Path $Live 'readout_block2.py'), '--run', $Run, '--repo', $Repo, '--plan', (Join-Path $Live 'plan2.json')); if ($Block1Run) { $a += @('--block1-run', $Block1Run) } }
if ($Block -eq 'block3') { $a = @('-3', '-I', (Join-Path $Live 'readout_block3.py'), '--run', $Run, '--repo', $Repo, '--plan', (Join-Path $Live 'plan3.json'))
  if ($Block1Run) { $a += @('--block1-run', $Block1Run) }; if ($Block2Run) { $a += @('--block2-run', $Block2Run) } }
if ($Substitute) { $a += @('--substitute', $Substitute) }
if ($Out) { $a += @('--out', $Out) }
if ($HeavyMission) { $a += @('--heavy-mission', $HeavyMission) }
& py @a
exit $LASTEXITCODE
