#Requires -Version 7
# rig-next (2026-12-07): puts the .next copies of the rig files in place of the files in use, with a backup.
#   pwsh -NoProfile -File swap-next.ps1 [-WhatIf] [-Force]      swap (or only say what would happen)
#   pwsh -NoProfile -File swap-next.ps1 -Restore <backup folder>  put a backup back (same refusals)
# Refuses while a round can be using the files: quiet.lock exists, DCS runs, or a pwsh runs go-fgdiag / run-scenario-fgdiag.
# Refuses a file whose in-use copy changed since its .next was made (the base hash below): a hand edit made after the
# copy would be lost. Re-apply that edit to the .next, update its base hash here, or pass -Force.
# The backup: <this folder>\swap-backup-<yyyyMMdd-HHmmss>\ with the replaced files and swap.json (hashes before / after).
# -Root: a copy of the artifacts tree (offline test of this script); the in-use refusals guard only the real tree.
param([switch]$WhatIf, [switch]$Force, [string]$Restore, [string]$Root)
$ErrorActionPreference = 'Stop'
$Real = 'E:\Storage\Code Projects\DCSControl\artifacts'
$A = $(if ($Root) { [IO.Path]::GetFullPath($Root).TrimEnd('\') } else { $Real })
$Lock = Join-Path $A '.lane\quiet.lock'
$Files = @(   # in use <- .next, base = sha256 of the in-use file when the .next was copied from it (2026-12-07 04:2x)
  # base of the runner and of go-fgdiag: the ones in use on 2026-12-16 (before the menu start). The note below is of 2026-12-07:
  # base: the runner in use at 2026-12-07 19:30 (with the 09:48 GPU-total VRAM guard); its .next = that file + vram-tools
  # (fgMode, guard on DCS budget - usage, vramsnap). The .next before (07:09, no guard) is run-scenario-fgdiag.next.ps1.bak-vram.
  @{ use = "$A\motion-study\fg-diag\tools\run-scenario-fgdiag.ps1"; next = "$A\motion-study\fg-diag\tools\run-scenario-fgdiag.next.ps1"; base = 'f5acb067f41e707afe091d74493fed2787fc611b40bc519aa733731fe1d05183' }
  @{ use = "$A\motion-study\fg-diag\go-fgdiag.ps1"; next = "$A\motion-study\fg-diag\go-fgdiag.next.ps1"; base = '5e719174fe100e06a3556e2b93f281ed1eb35495e11d9869caefeddd3dde64d1' }   # 2026-12-16. Before:  # live-prep 2026-12-07: dd1b43 was the copy before the 04:46 swap; eea564 = the in-use copy since (= .next.bak-f7, its base)
  @{ use = "$A\validation-08\orbit\rig_orbit.lua"; next = "$A\validation-08\orbit\rig_orbit.next.lua"; base = 'ad7923e20036e0a444e7b8a25e530855bbc76445bc8bf88461f35cd3bafaa826' }
)
function Sha([string]$p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant() }

# ---- refusals: anything that can be flying with these files
$why = @()
if (Test-Path -LiteralPath $Lock) { $why += "quiet.lock exists ($((Get-Content -LiteralPath $Lock -TotalCount 1)))" }
if (Get-Process DCS -ErrorAction SilentlyContinue) { $why += 'DCS is running' }
$rig = @(Get-CimInstance Win32_Process -Filter "Name = 'pwsh.exe' OR Name = 'powershell.exe'" -ErrorAction SilentlyContinue | Where-Object { $_.ProcessId -ne $PID -and $_.CommandLine -match 'go-fgdiag|run-scenario-fgdiag|live-round-' })
if ($rig.Count) { $why += "a rig script is running (pid $(($rig.ProcessId) -join ', '))" }
if ($A -ne $Real) { Write-Host "test tree $($A): the in-use refusals are not applied ($(if ($why.Count) { $why -join '; ' } else { 'none would apply now' }))"; $why = @() }
if ($why.Count) { Write-Host "REFUSED: $($why -join '; '). Nothing changed."; exit 2 }

if ($Restore) {
  $j = Get-Content -LiteralPath (Join-Path $Restore 'swap.json') -Raw | ConvertFrom-Json
  foreach ($f in $j.files) {
    $bk = Join-Path $Restore (Split-Path $f.use -Leaf)
    if ((Test-Path -LiteralPath $f.use) -and (Sha $f.use) -ne $f.after -and -not $Force) { Write-Host "REFUSED: $($f.use) changed after the swap (sha $(Sha $f.use)); -Force to restore anyway"; exit 3 }
    if ($WhatIf) { Write-Host "would restore $($f.use) from $bk" } else { Copy-Item -LiteralPath $bk -Destination $f.use -Force; Write-Host "restored $($f.use) (sha $(Sha $f.use))" }
  }
  exit 0
}

# ---- checks per file
$bad = @()
foreach ($f in $Files) {
  if (-not (Test-Path -LiteralPath $f.next)) { $bad += "missing $($f.next)"; continue }
  if (-not (Test-Path -LiteralPath $f.use)) { $bad += "missing $($f.use)"; continue }
  $cur = Sha $f.use
  if ($cur -eq (Sha $f.next)) { $f.skip = $true; continue }
  if ($cur -ne $f.base) { $bad += "$($f.use) changed since its .next was made (now $($cur.Substring(0, 12)), base $($f.base.Substring(0, 12))): merge that change into $($f.next) first" }
}
# the PowerShell copies must parse
foreach ($f in $Files | Where-Object { $_.next -like '*.ps1' -and (Test-Path -LiteralPath $_.next) }) {
  $t = $null; $e = $null; [void][Management.Automation.Language.Parser]::ParseFile($f.next, [ref]$t, [ref]$e)
  if ($e.Count) { $bad += "$($f.next) does not parse: line $($e[0].Extent.StartLineNumber) $($e[0].Message)" }
}
if ($bad.Count -and -not $Force) { $bad | ForEach-Object { Write-Host "PROBLEM: $_" }; Write-Host 'REFUSED: nothing changed (-Force to swap anyway).'; exit 3 }
$todo = @($Files | Where-Object { -not $_.skip })
if (-not $todo.Count) { Write-Host 'nothing to do: every in-use file already equals its .next'; exit 0 }
if ($WhatIf) { $todo | ForEach-Object { Write-Host "would replace $($_.use) with $($_.next)" }; exit 0 }

$bkDir = Join-Path (Split-Path $Files[0].use -Parent) ("swap-backup-{0:yyyyMMdd-HHmmss}" -f (Get-Date)); New-Item -ItemType Directory -Force $bkDir | Out-Null
$rec = @()
foreach ($f in $todo) {
  $before = Sha $f.use
  Copy-Item -LiteralPath $f.use -Destination (Join-Path $bkDir (Split-Path $f.use -Leaf)) -Force
  Copy-Item -LiteralPath $f.next -Destination $f.use -Force
  $after = Sha $f.use
  if ($after -ne (Sha $f.next)) { throw "copy of $($f.next) did not land (sha $after): backup in $bkDir" }
  $rec += [ordered]@{ use = $f.use; next = $f.next; before = $before; after = $after }
  Write-Host "swapped $($f.use) ($($before.Substring(0, 12)) -> $($after.Substring(0, 12)))"
}
[IO.File]::WriteAllText((Join-Path $bkDir 'swap.json'), ([ordered]@{ time = (Get-Date).ToString('o'); files = $rec } | ConvertTo-Json -Depth 4), (New-Object Text.UTF8Encoding($false)))
Write-Host "backup: $bkDir (undo: swap-next.ps1 -Restore `"$bkDir`")"
