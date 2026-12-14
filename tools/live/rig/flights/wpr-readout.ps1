#Requires -Version 7
# Read-out of the symbolised WPR captures of a round (method audit 2026-12-09, standard read-out). DCS must be closed.
#   pwsh -NoProfile -File wpr-readout.ps1 -Run <runs\<stamp>> [-Repo <checkout>] [-Top 15] [-KeepBarrier]
# For every etw-wpr-* folder (etwcap-sym.ps1: profile mainstacks, 20 s): export with symbols (etwcap -ExportOnly -Symbols), then
#   the render thread tid is chosen by stacks_xb.py --qvlog <the arm's DcsQvCull.log> (audit1 2026-12-09: the old regex here took
#   "85" from the governor line "render thread <= 85% busy" and read 0 samples): the log's "d3d submit: ENGAGED on the render
#   thread (tid N)" / worker placement "(render thread N on 0x..)" line, kept when the capture has its samples, else the thread
#   with the most barrier-spin samples (only the render thread waits there), else NO DATA; NEVER the thread with most samples
#   (in the heavy mission Main runs more than the render thread, G5 was read on the wrong thread). Each report says which;
#   stacks_xb.py --exclude-barrier kernel / main --tid <render tid> --symbols: the render thread's functions with names, WITHOUT
#   the logic / render barrier spin (fable strategy audit 2026-12-09, recovery-claims.md 2.4: Visualizer FUN_1800babc0 and its
#   pump FUN_18018c9e0 -> make_render_thread_tasks(1e10), ~19 % of the thread's samples, waiting for the logic thread, not work).
#   stacks_xb.py drops those samples before tools\etw\stacks.py reads them and scales the running time by the dropped share;
#   its "barrier spin excluded" line gives the share (= how long the render thread waited for logic: the bound reading).
#   -KeepBarrier: the old read-out (spin included), for comparison.
#   NO DATA rules to apply by eye: fewer than 2000 render-thread samples, or under 80 % of the DCS-module samples resolved.
#   Still by hand: ms per frame per function (shares x running ms/s / fps).
# Output: <Run>/readout/wpr-<arm>-<off|on>.txt (the kernel and main reports per capture) and wpr-summary.md.
param([Parameter(Mandatory)][string]$Run, [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ', [int]$Top = 15, [switch]$KeepBarrier)
$ErrorActionPreference = 'Stop'
try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch { }
if (Get-Process DCS -ErrorAction SilentlyContinue) { throw 'DCS is running: read-out after DCS has closed' }
$etwcap = Join-Path $Repo 'tools\etw\etwcap.ps1'; $stacks = Join-Path $Repo 'tools\etw\stacks.py'
foreach ($f in $etwcap, $stacks) { if (-not (Test-Path -LiteralPath $f)) { $alt = $f.Replace('f7-integ', 'f9-integ'); if (Test-Path -LiteralPath $alt) { if ($f -eq $etwcap) { $etwcap = $alt } else { $stacks = $alt } } else { throw "missing: $f" } } }
$xb = Join-Path $PSScriptRoot 'stacks_xb.py'
$xbArgs = @('--stacks', $stacks) + $(if ($KeepBarrier) { @() } else { @('--exclude-barrier') })
$cache = 'E:\Storage\Code Projects\DCSControl\.cache\symbols'
$env:_NT_SYMBOL_PATH = "srv*$cache*https://msdl.microsoft.com/download/symbols"
$ro = Join-Path $Run 'readout'; New-Item -ItemType Directory -Force $ro | Out-Null
$mode = if ($KeepBarrier) { 'barrier spin INCLUDED (-KeepBarrier: the old read-out)' } else { 'barrier spin excluded (stacks_xb.py --exclude-barrier)' }
# Amendment 2026-12-14 (Q27): the symbol line is checked, not a fixed caveat. The map builds come from
# <cache>\dcs\index.json; the installed DCS.exe (tools\symbols dcs_sig.dcs_bin_dir: DCS_BIN, else the registry) is
# matched by sha256 (exact), else by FileVersion; NO DATA only when no map is for the installed DCS. symload names a
# frame from the newest map (the dump carries no TimeDateStamp), so the newest map must be the installed build's.
function Get-SymbolLine([string]$CacheDir, [string]$RepoDir) {
  $idx = Join-Path $CacheDir 'dcs\index.json'
  if (-not (Test-Path -LiteralPath $idx)) { return "symbol cache: $CacheDir`: no map at all (run tools\symbols\symmap.py build): NO DATA" }
  $builds = (Get-Content -LiteralPath $idx -Raw | ConvertFrom-Json).builds.PSObject.Properties | Sort-Object { $_.Value.created }
  $keys = ($builds | ForEach-Object { $_.Name }) -join ', '
  $newest = ($builds | Select-Object -Last 1).Name
  $sym = Join-Path $RepoDir 'native\dcsqvcull\tools'
  $bin = & py -3 -I -c "import sys; sys.path.insert(0, sys.argv[1]); import dcs_sig; print(dcs_sig.dcs_bin_dir(None))" $sym 2>$null | Select-Object -Last 1
  $exe = if ($bin) { Join-Path $bin.Trim() 'DCS.exe' } else { $null }
  if (-not $exe -or -not (Test-Path -LiteralPath $exe)) { return "symbol cache: $CacheDir (maps: $keys; newest $newest); installed DCS not found: check by hand that the capture's build has a map" }
  $ver = (Get-Item -LiteralPath $exe).VersionInfo.FileVersion -replace ', ', '.'
  $sha = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash.ToLower()
  $exact = $builds | Where-Object { $_.Value.modules.'DCS.exe'.sha256 -eq $sha } | Select-Object -Last 1
  $same = $builds | Where-Object { $_.Value.dcs_version -eq $ver } | Select-Object -Last 1
  $m = if ($exact) { $exact.Name } elseif ($same) { $same.Name } else { $null }
  if (-not $m) { return "symbol cache: $CacheDir (maps: $keys); installed DCS $ver has no map: NO DATA (run tools\symbols\symmap.py build)" }
  $how = if ($exact) { 'DCS.exe sha256 matches' } else { 'same FileVersion, DCS.exe differs: rebuild the map' }
  $warn = if ($m -ne $newest) { "; WARNING the newest map is $newest, not the installed build's: names come from $newest" } else { '' }
  return "symbol cache: $CacheDir (maps: $keys); installed DCS $ver -> map $m ($how)$warn. A capture from another DCS build is named from the newest map"
}
$sum = @('# WPR read-out (symbolised, render thread)', '', "run: $Run", "render thread: $mode", (Get-SymbolLine $cache (Split-Path (Split-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) -Parent) -Parent)), '')
foreach ($d in Get-ChildItem -LiteralPath $Run -Recurse -Directory -Filter 'etw-wpr-*') {
  $arm = Split-Path (Split-Path $d.FullName -Parent) -Leaf; $state = $d.Name.Substring(8)
  if (-not (Test-Path -LiteralPath (Join-Path $d.FullName 'dump.txt'))) { & pwsh -NoProfile -File $etwcap -ExportOnly $d.FullName -Symbols }
  $armDir = Split-Path $d.FullName -Parent
  $qv = @('DcsQvCull.log', 'live-logs\DcsQvCull.log') | ForEach-Object { Join-Path $armDir $_ } | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
  if (-not $qv) { $qv = Join-Path $armDir 'DcsQvCull.log' }    # missing: stacks_xb.py says so and falls back to the barrier thread
  $out = Join-Path $ro "wpr-$arm-$state.txt"
  $dump = Join-Path $d.FullName 'dump.txt'
  $r = @(& py -3 -I $xb @xbArgs kernel $dump --qvlog $qv --symbols $cache --top 40 2>&1) + @('', '=== main (functions inclusive) ===') + @(& py -3 -I $xb @xbArgs main $dump --qvlog $qv --symbols $cache --top 40 2>&1)
  $r | Set-Content $out
  $rt = @($r | Select-String '^render thread: ') | Select-Object -First 1
  $ex = @($r | Select-String 'barrier spin excluded') | Select-Object -First 1
  $spin = @($r | Select-String 'babc0|18c9e0|syncLogicRender')
  $sum += "- $arm $state : $(if ($rt) { $rt.Line } else { 'render thread: (no line)' }); $(@($r).Count) lines -> $out; " + $(if ($KeepBarrier) { "barrier-spin rows: $($spin.Count) (NOT work: remove by hand)" } else { "$($ex.Line)" })
}
Set-Content (Join-Path $ro 'wpr-summary.md') $sum
Write-Host ($sum -join "`n")
