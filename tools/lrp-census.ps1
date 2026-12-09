<#
.SYNOPSIS
  Left + right periphery in one pass (lever "lrp", stream S3): the vertex-shader census of DCS's shader cache with the
  L/R row list, weighted by DRAWS from existing per-hash draw tables.

.DESCRIPTION
  1. Builds tools' census program from native/dcsqvcull/src/lrp_capture.h (LRP_CENSUS_MAIN) into -BuildDir, at
     BelowNormal priority, after the quiet lock (DCSC_QUIET_LOCK or artifacts\.lane\quiet.lock) is free and no
     cl / link / MSBuild / ninja / ctest runs. Never while DCS.exe runs.
  2. Classifies every distinct vertex shader of -Cache (a read-only COPY of Saved Games\DCS\metashaders2; with
     -CopyCache the script makes that copy itself) and of the -Dumps folders (*.dxbc shaders captured live: the model
     shaders DCS loads from its archive are not in metashaders2) with pep::PatchVsDualPosition and pep::kTcViewRowsLr:
     exact, varyings (the pixel shader needs S7's side), refused by reason (per-view branch = the LOD case). Model
     shaders (camera in cPerView b7, no TerrainContext) get a verdict with two b7 row lists (min / max bounds).
  3. Joins the table with per-hash draw counts (-Draws: inst_census_*.csv with vs_hash/draws_pf, or gap/levers
     classes.csv with vs_id/draws_per_frame) and writes, into -OutDir:
       vs_census_lr.csv      one row per vertex shader (hash, class, reason, varyings, source effect)
       draws_by_class.csv    per draw table x pass group (gbuffer / forward) x class: draws per frame and share
       top_shaders.csv       per draw table: the shaders with the most G-buffer + forward draws and their class
       CENSUS.md             the summary table (refusal share of geometry draws, share needing S7's PS side)
  Draws without a hash (shaders created before the creation record): with the model shaders' structured buffer
  signature (t0 4194240 B, stride 96, sbPositions) they count as "early-model", else "unknown".
  Nothing in DCS's folders is written. Read-only on every input.

.EXAMPLE
  pwsh -File tools/lrp-census.ps1 -CopyCache
#>
param(
  [string]$Cache = '',
  [switch]$CopyCache,
  [string[]]$Dumps = @(),
  [string[]]$Draws = @(),
  [string]$OutDir = '',
  [string]$BuildDir = '',
  [switch]$SelfTestOnly
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
# artifacts\ is the main checkout's (worktrees share it by path): the parent of .claude\worktrees\<name> when run there.
$main = $repo
if ($repo -match '^(.*)\\\.claude\\worktrees\\[^\\]+$') { $main = $Matches[1] }
$art = Join-Path $main 'artifacts'
if (-not $OutDir) { $OutDir = Join-Path $art 'audit-2026-12-09\lr-periphery\census' }
if (-not $BuildDir) { $BuildDir = Join-Path ([IO.Path]::GetTempPath()) 'dcsc-lrp-census' }
New-Item -ItemType Directory -Force $OutDir, $BuildDir | Out-Null
try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch {}

if (Get-Process DCS -ErrorAction SilentlyContinue) { throw 'DCS.exe runs: no build or census now.' }

# --- the shader cache copy ---
if (-not $Cache) {
  $Cache = Join-Path $BuildDir 'metashaders2-copy'
  if ($CopyCache -or -not (Test-Path $Cache)) {
    $src = Join-Path $env:USERPROFILE 'Saved Games\DCS\metashaders2'
    if (-not (Test-Path $src)) { throw "no shader cache at $src; pass -Cache <copy>" }
    New-Item -ItemType Directory -Force $Cache | Out-Null
    Copy-Item (Join-Path $src '*.meta2') $Cache -Force  # read from Saved Games, written only here
  }
}
if (-not $Dumps.Count) {
  $Dumps = @('gpu-review\live\shaders', 'gpu-review\gap\shaders', 'gpu-review\fixes\offline\scan_live',
    'gpu-review\fxo-sweep\blobs') | ForEach-Object { Join-Path $art $_ } | Where-Object { Test-Path $_ }
}
if (-not $Draws.Count) {
  # inst_census (2026-12-03 hotspots flights: creation record on from the payload's start, nearly every draw hashed)
  # first; the gap / levers / w1 tables installed the record late, so many of their draws have no hash.
  $Draws = foreach ($p in 'geometry-2026-12-02\hotspots\census\inst_census_*.csv', 'gpu-review\gap\runs\*\precise\classes.csv',
    'gpu-review\levers\runs\*\enum\classes.csv', 'gpu-review\w1\runs\*\enum\classes.csv') {
    Get-ChildItem (Join-Path $art $p) -ErrorAction SilentlyContinue | ForEach-Object FullName
  }
}

# --- build (quiet lock first) ---
$header = Join-Path $repo 'native\dcsqvcull\src\lrp_capture.h'
$pepH = Join-Path $repo 'native\dcsqvcull\src\per_eye_pass.h'
$exe = Join-Path $BuildDir 'lrp_census.exe'
$stale = -not (Test-Path $exe) -or ((Get-Item $exe).LastWriteTimeUtc -lt (Get-Item $header).LastWriteTimeUtc) -or
  ((Get-Item $exe).LastWriteTimeUtc -lt (Get-Item $pepH).LastWriteTimeUtc)
if ($stale) {
  $lock = if ($env:DCSC_QUIET_LOCK) { $env:DCSC_QUIET_LOCK } else { Join-Path $art '.lane\quiet.lock' }
  $deadline = (Get-Date).AddSeconds([int]($env:DCSC_QUIET_WAIT_SEC ?? 3600))
  while ((Test-Path $lock) -or (Get-Process cl, link, MSBuild, ninja, ctest -ErrorAction SilentlyContinue)) {
    if ((Get-Date) -gt $deadline) { throw "quiet lock / another build still busy after the wait: $lock" }
    Write-Host 'waiting: quiet lock held or a build / test runs'
    Start-Sleep -Seconds 30
  }
  $obj = Join-Path $BuildDir 'lrp_census.obj'
  & (Join-Path $repo 'scripts\msvc.cmd') cl /nologo /std:c++17 /EHsc /O2 /W4 /WX /DLRP_CENSUS_MAIN /DUNICODE /TP $header "/Fe$exe" "/Fo$obj"
  if ($LASTEXITCODE) { throw "census build failed ($LASTEXITCODE)" }
}

# --- self-test (shaders compiled here: exact / varyings / LOD refusal / model b7, the capture) ---
& $exe --selftest | ForEach-Object { Write-Host $_ }
if ($LASTEXITCODE) { throw "census self-test: $LASTEXITCODE failure(s)" }
if ($SelfTestOnly) { return }

# --- census ---
$table = Join-Path $OutDir 'vs_census_lr.csv'
$log = & $exe $table $Cache @Dumps
if ($LASTEXITCODE) { throw "census failed ($LASTEXITCODE)" }
$log | ForEach-Object { Write-Host $_ }
$vs = @{}
foreach ($r in Import-Csv $table) { $vs[$r.hash] = $r }

# --- draws ---
$fwd = @('SimplePassData:TransparentPass', 'SimplePassData:TransparentDecalPass', 'SimplePassData:TransparentCockpitPass',
  'PassData:WaterWaveMaskPass', 'RiversPassData', 'SeaPassData', 'SimplePassData:DepthPass', 'SimplePassData:HotAirPass',
  'PassData:SSSPass', 'SimplePassData:LightMapPass')
function Get-Group([string]$pass) {
  if ($pass.StartsWith('GBufferPassData')) { return 'gbuffer' }
  foreach ($f in $fwd) { if ($pass.StartsWith($f)) { return 'forward' } }
  return $null
}
# Class of one draw class row: exact | varyings | refused:<why> | model-exact | model-varyings | model-refused:<why> |
# early-model | unknown | other (neither TerrainContext nor b7)
function Get-DrawClass($h, $srv) {
  $r = $vs[$h]
  if ($r) {
    switch ($r.class) {
      'exact' { return 'exact' }
      'varyings' { return 'varyings' }
      'refused' { return "refused:$($r.why_name)" }
      'no-tc' {
        switch ($r.pv_min_class) {
          'exact' { return 'model-exact' }
          'varyings' { return 'model-varyings' }
          'refused' { return "model-refused:$($r.pv_min_why)" }
          default { return 'other' }
        }
      }
      default { return 'other' }
    }
  }
  if ($srv -and $srv.StartsWith('t0:4194240B/s96')) { return 'early-model' }
  return 'unknown'
}
$out = [System.Collections.Generic.List[object]]::new()
$top = [System.Collections.Generic.List[object]]::new()
$summary = [System.Collections.Generic.List[object]]::new()
foreach ($d in $Draws) {
  $rows = Import-Csv $d
  if (-not $rows) { continue }
  $p0 = $rows[0].PSObject.Properties.Name
  $hk = if ($p0 -contains 'vs_hash') { 'vs_hash' } else { 'vs_id' }
  $dk = if ($p0 -contains 'draws_pf') { 'draws_pf' } else { 'draws_per_frame' }
  $pk = if ($p0 -contains 'pass') { 'pass' } else { 'kind_name' }
  $name = ($d.Substring($art.Length + 1)) -replace '\\', '/'
  $agg = @{}; $per = @{}
  foreach ($r in $rows) {
    $g = Get-Group $r.$pk
    if (-not $g) { continue }
    $c = Get-DrawClass $r.$hk $r.vs_srv
    $n = [double]$r.$dk
    $k = "$g|$c"
    $agg[$k] = ($agg[$k] ?? 0) + $n
    $hk2 = if ($vs[$r.$hk]) { $r.$hk } else { "($c)" }
    $per[$hk2] = ($per[$hk2] ?? 0) + $n
  }
  $tot = @{}
  foreach ($k in $agg.Keys) { $g = $k.Split('|')[0]; $tot[$g] = ($tot[$g] ?? 0) + $agg[$k]; $tot['geometry'] = ($tot['geometry'] ?? 0) + $agg[$k] }
  foreach ($k in $agg.Keys) {
    $g, $c = $k.Split('|', 2)
    $out.Add([pscustomobject]@{ table = $name; group = $g; class = $c; draws_pf = [math]::Round($agg[$k], 2)
        share_pct = [math]::Round(100 * $agg[$k] / $tot[$g], 2) })
  }
  foreach ($kv in ($per.GetEnumerator() | Sort-Object Value -Descending | Select-Object -First 25)) {
    $r = $vs[$kv.Key]
    $top.Add([pscustomobject]@{ table = $name; hash = $kv.Key; draws_pf = [math]::Round($kv.Value, 2)
        class = if ($r) { Get-DrawClass $kv.Key '' } else { $kv.Key.Trim('()') }; source = $r.source; varyings = $r.varying_names })
  }
  foreach ($g in 'gbuffer', 'geometry') {
    if (-not $tot[$g]) { continue }
    $sum = { param($pred) $s = 0.0; foreach ($k in $agg.Keys) { $gg, $c = $k.Split('|', 2); if (($g -eq 'geometry' -or $gg -eq $g) -and (& $pred $c)) { $s += $agg[$k] } }; 100 * $s / $tot[$g] }
    $summary.Add([pscustomobject]@{
        table = $name; group = $g; draws_pf = [math]::Round($tot[$g], 0)
        lod_flow_pct = [math]::Round((& $sum { param($c) $c -match 'refused:per-view branch' }), 1)
        refused_pct = [math]::Round((& $sum { param($c) $c -like '*refused:*' }), 1)
        exact_vs_only_pct = [math]::Round((& $sum { param($c) $c -in 'exact', 'model-exact' }), 1)
        needs_ps_side_pct = [math]::Round((& $sum { param($c) $c -in 'varyings', 'model-varyings' }), 1)
        early_model_pct = [math]::Round((& $sum { param($c) $c -eq 'early-model' }), 1)
        unknown_pct = [math]::Round((& $sum { param($c) $c -in 'unknown', 'other' }), 1)
      })
  }
}
$out | Sort-Object table, group, { - $_.draws_pf } | Export-Csv (Join-Path $OutDir 'draws_by_class.csv')
$top | Export-Csv (Join-Path $OutDir 'top_shaders.csv')
$summary | Export-Csv (Join-Path $OutDir 'summary.csv')

# --- CENSUS.md ---
$md = [System.Text.StringBuilder]::new()
[void]$md.AppendLine('# lrp census: vertex shaders with the L/R periphery rows, weighted by draws')
[void]$md.AppendLine()
[void]$md.AppendLine("Generated by tools/lrp-census.ps1 on $(Get-Date -Format 'yyyy-MM-dd HH:mm'). Shader table: vs_census_lr.csv.")
[void]$md.AppendLine()
[void]$md.AppendLine('Census program output:')
[void]$md.AppendLine()
[void]$md.AppendLine('```')
$log | ForEach-Object { [void]$md.AppendLine(($_ -replace [regex]::Escape($env:USERPROFILE), '%USERPROFILE%')) }
[void]$md.AppendLine('```')
[void]$md.AppendLine()
[void]$md.AppendLine('Shares of draws per frame (all four views). gbuffer = GBufferPassData; geometry = gbuffer + the forward')
[void]$md.AppendLine('per-view passes (transparent, decal, cockpit transparent, water wave mask, rivers, sea, depth, hot air, SSS,')
[void]$md.AppendLine('light map). lod_flow = refused for a per-view branch (kPwFlow, the LOD case); refused = every refusal;')
[void]$md.AppendLine('exact_vs_only = the clone alone is exact; needs_ps_side = cloned but a view-dependent varying goes to the pixel')
[void]$md.AppendLine('shader (S7); early_model = no hash, model shader signature (expected model-varyings); unknown = no hash.')
[void]$md.AppendLine()
[void]$md.AppendLine('| table | group | draws/f | lod_flow % | refused % | exact_vs_only % | needs_ps_side % | early_model % | unknown % |')
[void]$md.AppendLine('|---|---|---|---|---|---|---|---|---|')
foreach ($s in $summary) {
  [void]$md.AppendLine("| $($s.table) | $($s.group) | $($s.draws_pf) | $($s.lod_flow_pct) | $($s.refused_pct) | $($s.exact_vs_only_pct) | $($s.needs_ps_side_pct) | $($s.early_model_pct) | $($s.unknown_pct) |")
}
Set-Content -Path (Join-Path $OutDir 'CENSUS.md') -Value $md.ToString() -Encoding utf8
$summary | Format-Table -AutoSize | Out-String -Width 200 | Write-Host
Write-Host "written: $OutDir"
