#Requires -Version 7
# Static check: every ini key the app writes is read by the component it is written for. scripts/written-keys.txt
# lists them (writer, section, key), made by DcsVr.Tests from ConfigurationWriters.cs over profiles that turn on every
# optional block; that test fails when the list is out of date. This script looks for each key in the component's
# sources (and the added lines of its patches):
#   DcsQvCull  DcsQvCull.ini     native/dcsqvcull/src: the L"<section>", L"<key>" pair (else $sectionElsewhere below);
#                                [Audio] from native/binaural/include/binaural_config.h's key table
#   PupilShift PupilShift.ini    native/pupil_shift: L"<key>" (ini_float/ini_int name the section after the key);
#                                [HeadPose] Publish from binaural_config.h (kPosePublishSection, kPosePublishKey)
#   Ofxr       ofxr_bridge.ini   external/ofxr-djules75/src and /include, patched (the build runs this after its patches):
#                                the pair (else $sectionElsewhere below). Patch lines do not count: a key an earlier patch added and a
#                                later one removed is not read by the shipped layer. Without -Require Ofxr, a checkout
#                                not at the current patch set (its marker, scripts/build-stamp.ps1) is skipped.
#   QuadViews  settings.cfg      external/quadviews/openxr-api-layer + patches/quadviews + native/quadviews: "<key>"
#   Cheeky     Cheeky's ini      external/cheeky/src and the sources in patches/cheeky: "<key>"
# A component whose sources are not here (Ofxr, QuadViews, Cheeky: its external checkout missing) is reported and skipped,
# unless it is named in -Require: then a skip is a problem (a component build checks its own writer that way).
# Test sources (test, harness, fake) do not count. Exit 0 = every key is read; 1 = a problem (listed).
param([string]$Root = (Split-Path -Parent $PSScriptRoot), [string[]]$Require = @())
$ErrorActionPreference = 'Stop'
$list = Join-Path $Root 'scripts/written-keys.txt'
if (-not (Test-Path -LiteralPath $list)) { Write-Host "PROBLEM: $list is missing"; exit 1 }
$extensions = @('.h', '.hpp', '.inc', '.cpp', '.c')
# $checkout: the external checkout the component is built from. Without it the component is skipped, whatever else is
# here (its patches and own sources alone are not what it reads). For Quad Views the layer's source itself: a folder with
# only its DLL and shaders (copied for the app's tests) made its eleven upstream keys look unread (2026-12-24).
function Sources([string[]]$folders, [string[]]$patchFolders, [string]$checkout) {
  if ($checkout -and -not (Test-Path -LiteralPath (Join-Path $Root $checkout))) { return $null }
  $text = [Text.StringBuilder]::new(); $found = $false
  foreach ($f in $folders) {
    $dir = Join-Path $Root $f
    if (-not (Test-Path -LiteralPath $dir)) { continue }
    $found = $true
    # Filtered on the path below the folder (the worktree's own path may hold any of these words).
    foreach ($file in Get-ChildItem -LiteralPath $dir -Recurse -File | Where-Object { $extensions -contains $_.Extension -and $_.FullName.Substring($dir.Length) -notmatch '(?i)[\\/](tests?|third_party|external)[\\/]|test|harness|fake' }) {
      [void]$text.AppendLine([IO.File]::ReadAllText($file.FullName))
    }
  }
  foreach ($f in $patchFolders) {
    $dir = Join-Path $Root $f
    if (-not (Test-Path -LiteralPath $dir)) { continue }
    foreach ($file in Get-ChildItem -LiteralPath $dir -File -Filter '*.patch') {
      foreach ($line in [IO.File]::ReadAllLines($file.FullName)) { if ($line.StartsWith('+') -and -not $line.StartsWith('+++')) { [void]$text.AppendLine($line.Substring(1)) } }
    }
  }
  if (-not $found) { return $null }
  return $text.ToString()
}
$readers = [ordered]@{
  # native/binaural/include: binaural_config.h, the [Audio] key table the engine module's audio part and the pupil shift
  # layer read their keys with (docs/BINAURAL_AUDIO.md section 7).
  DcsQvCull  = @{ Text = Sources @('native/dcsqvcull/src', 'native/binaural/include') @(); Pair = $true }
  PupilShift = @{ Text = Sources @('native/pupil_shift', 'native/binaural/include') @(); Pair = $false }
  Ofxr       = @{ Text = Sources @('external/ofxr-djules75/src', 'external/ofxr-djules75/include') @() 'external/ofxr-djules75'; Pair = $true }
  QuadViews  = @{ Text = Sources @('external/quadviews/openxr-api-layer', 'native/quadviews') @('patches/quadviews') 'external/quadviews/openxr-api-layer/layer.cpp'; Pair = $false }
  Cheeky     = @{ Text = Sources @('external/cheeky/src', 'patches/cheeky') @() 'external/cheeky/src'; Pair = $false }
}
# The OFXR checkout counts only when it carries the current patch set (the marker build-ofxr-djules75.ps1 writes after
# its patches, scripts/build-stamp.ps1): a fresh, partly patched or mid-rebuild checkout would make every other
# component's build fail on keys the patches add. With -Require Ofxr (that build itself) the checkout is checked as is.
$staleOfxr = $false
if ($null -ne $readers.Ofxr.Text -and $Require -notcontains 'Ofxr') {
  . (Join-Path $PSScriptRoot 'build-stamp.ps1')
  $recordedSet = try {
    $marker = Get-OfxrPatchMarkerPath (Join-Path $Root 'external/ofxr-djules75')
    if (Test-Path -LiteralPath $marker) { (Get-Content -LiteralPath $marker -Raw).Trim() } else { $null }
  } catch { $null }
  if ($recordedSet -ne (Get-OfxrPatchSetHash)) { $readers.Ofxr.Text = $null; $staleOfxr = $true }
}
# Where the reader gives its helper the section some other way than right before the key: a section's own key table or
# lambda, or one function per key. Only here is the key alone enough; anywhere else a key written into the wrong
# section is not read. '<section>' or '<section>/<key>'.
$sectionElsewhere = @{
  DcsQvCull = @('Audio', 'Hotkeys/AudioToggle',      # native/binaural/include/binaural_config.h
    'ColorFix', 'ColorEnhanced', 'VrFx',             # color_grade.h, vrfx.h
    'Dev/IniPath', 'Dev/PayloadPath')                # ReadDevPath
  Ofxr      = @('ofxr', 'diagnostics/frame_records') # read_ofxr_switch and the like
}
$problems = [Collections.Generic.List[string]]::new(); $counts = [ordered]@{}; $skipped = [Collections.Generic.HashSet[string]]::new()
foreach ($line in [IO.File]::ReadAllLines($list)) {
  if (-not $line -or $line.StartsWith('#')) { continue }
  $writer, $section, $key = $line.Split("`t")
  $reader = $readers[$writer]
  if ($null -eq $reader) { $problems.Add("unknown writer '$writer' in written-keys.txt"); continue }
  if ($null -eq $reader.Text) { [void]$skipped.Add($writer); continue }
  $counts[$writer] = 1 + ($counts[$writer] ?? 0)
  $k = [regex]::Escape($key)
  $alone = $sectionElsewhere[$writer] -contains $section -or $sectionElsewhere[$writer] -contains "$section/$key"
  $read = if ($reader.Pair -and $section) { $reader.Text -match ('L"' + [regex]::Escape($section) + '",\s*L"' + $k + '"') -or ($alone -and $reader.Text -match ('L"' + $k + '"')) } else { $reader.Text -match ('"' + $k + '"') }
  if (-not $read) { $problems.Add("$writer [$section] $key is written by ConfigurationWriters.cs but never read by the component") }
}
# The other direction for the engine module: every key native/dcsqvcull/src/** reads (tests excluded, as above) is
# written by the app (the list above) or declared in scripts/module-only-keys.txt with a reason, one line per key
# (section, key, reason) or per section the app never writes at all (section, *, reason). A stale line (the key is
# written now or no longer read; a declared section written now or no longer read) is a problem too.
# A read is the section and key pair as the first arguments of a call, after an optional ini argument
# (GetPrivateProfileIntW(L"S", L"K", ...), IniD(ini, L"S", L"K", ...), clampInt(L"S", L"K", ...)), or a call of a local
# lambda that takes the key and names its section itself (auto clampKey = [&](const wchar_t* k, ...) { ...
# GetPrivateProfileIntW(L"Diag", k, ...) }; clampKey(L"BlackBox", ...)), up to the next lambda of that name in the
# file. A key the source builds at run time (per_eye_live.h's PerEyeC<n>, color_grade.h's section variable) is not seen.
function Get-EngineReads([string]$srcDir) {
  $reads = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
  $files = Get-ChildItem -LiteralPath $srcDir -Recurse -File | Where-Object { $extensions -contains $_.Extension -and $_.FullName.Substring($srcDir.Length) -notmatch '(?i)[\\/](tests?|third_party|external)[\\/]|test|harness|fake' }
  foreach ($file in $files) {
    $text = [IO.File]::ReadAllText($file.FullName)
    foreach ($m in [regex]::Matches($text, '(?<![\w.])(?!WritePrivateProfile)(\w+)\(\s*(?:\w+(?:\.c_str\(\))?,\s*)?L"(\w+)",\s*L"(\w+)"')) {
      [void]$reads.Add($m.Groups[2].Value + "`t" + $m.Groups[3].Value)
    }
    # Lambdas: auto <name> = [..](const wchar_t* <param>...) { ... L"<section>", <param> ... };
    $defs = [regex]::Matches($text, 'auto\s+(\w+)\s*=\s*\[[^\]]*\]\s*\(\s*const\s+wchar_t\s*\*\s*(\w+)[^)]*\)\s*(?:->\s*[\w:<>]+\s*)?\{(.*?)\};', 'Singleline')
    for ($i = 0; $i -lt $defs.Count; ++$i) {
      $d = $defs[$i]; $name = $d.Groups[1].Value; $param = [regex]::Escape($d.Groups[2].Value)
      $sec = [regex]::Match($d.Groups[3].Value, 'L"(\w+)",\s*' + $param + '\b')
      if (-not $sec.Success) { continue }
      $from = $d.Index + $d.Length; $to = $text.Length
      for ($j = $i + 1; $j -lt $defs.Count; ++$j) { if ($defs[$j].Groups[1].Value -eq $name) { $to = $defs[$j].Index; break } }
      foreach ($c in [regex]::Matches($text.Substring($from, $to - $from), '(?<![\w.])' + [regex]::Escape($name) + '\(\s*L"(\w+)"')) {
        [void]$reads.Add($sec.Groups[1].Value + "`t" + $c.Groups[1].Value)
      }
    }
  }
  return ,$reads
}
$srcQv = Join-Path $Root 'native/dcsqvcull/src'
$onlyPath = Join-Path $Root 'scripts/module-only-keys.txt'
if ((Test-Path -LiteralPath $srcQv) -and (Test-Path -LiteralPath $onlyPath)) {
  $writtenQv = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
  foreach ($line in [IO.File]::ReadAllLines($list)) { if ($line.StartsWith("DcsQvCull`t")) { [void]$writtenQv.Add($line.Substring(10)) } }
  $sections = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
  foreach ($k in $writtenQv) { [void]$sections.Add($k.Split("`t")[0]) }
  $readQv = Get-EngineReads $srcQv
  $readSections = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
  foreach ($k in $readQv) { [void]$readSections.Add($k.Split("`t")[0]) }
  $only = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
  $onlySections = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
  foreach ($line in [IO.File]::ReadAllLines($onlyPath)) {
    if (-not $line.Trim() -or $line.StartsWith('#')) { continue }
    $f = $line.Split("`t")
    if ($f.Count -lt 3 -or -not $f[2].Trim()) { $problems.Add("module-only-keys.txt: '$line' needs section, key (or *) and a reason (tab separated)"); continue }
    if ($f[1] -eq '*') {
      [void]$onlySections.Add($f[0])
      if ($sections.Contains($f[0])) { $problems.Add("module-only-keys.txt: [$($f[0])] is written by the app now; declare its unwritten keys one by one instead of the whole section") }
      elseif (-not $readSections.Contains($f[0])) { $problems.Add("module-only-keys.txt: [$($f[0])] is not read by the engine module any more; remove the line") }
      continue
    }
    $k = $f[0] + "`t" + $f[1]; [void]$only.Add($k)
    if ($writtenQv.Contains($k)) { $problems.Add("module-only-keys.txt: [$($f[0])] $($f[1]) is written by the app now; remove the line") }
    elseif (-not $readQv.Contains($k)) { $problems.Add("module-only-keys.txt: [$($f[0])] $($f[1]) is not read by the engine module any more; remove the line") }
    elseif (-not $sections.Contains($f[0])) { $problems.Add("module-only-keys.txt: [$($f[0])] $($f[1]): the app never writes [$($f[0])]; declare the section (section, *, reason) instead") }
  }
  $moduleOnly = 0; $undeclared = [ordered]@{}
  foreach ($k in $readQv) {
    $s, $n = $k.Split("`t")
    if ($writtenQv.Contains($k)) { continue }
    if ($only.Contains($k) -or $onlySections.Contains($s)) { ++$moduleOnly; continue }
    if ($sections.Contains($s)) { $problems.Add("DcsQvCull [$s] $n is read by the engine module but never written by the app: write it, or list it in scripts/module-only-keys.txt with the reason its module default is what ships") }
    else { if (-not $undeclared.Contains($s)) { $undeclared[$s] = [Collections.Generic.List[string]]::new() }; $undeclared[$s].Add($n) }
  }
  foreach ($s in $undeclared.Keys) { $problems.Add("DcsQvCull [$s] is read by the engine module ($(($undeclared[$s] | Sort-Object) -join ', ')) but the app never writes that section: declare it in scripts/module-only-keys.txt (section, *, reason)") }
  Write-Host "engine module keys read: $($readQv.Count) in native/dcsqvcull/src, $moduleOnly module-only (declared)"
}if ($staleOfxr) {
  [void]$skipped.Remove('Ofxr')
  Write-Host 'OFXR checkout not at the current patch set: skipped (run build-ofxr-djules75.ps1)'
}
foreach ($w in $Require) {
  if ($null -eq $readers[$w]) { $problems.Add("-Require: unknown writer '$w'") }
  elseif ($skipped.Contains($w) -or $null -eq $readers[$w].Text) { $problems.Add("$w is required but its sources are not here (external checkout missing): nothing of it was checked") }
}
Write-Host ("written keys checked: " + (($counts.GetEnumerator() | ForEach-Object { "$($_.Key) $($_.Value)" }) -join ', ') + $(if ($skipped.Count) { "; sources not here (external checkout missing), skipped: $($skipped -join ', ')" } else { '' }))
if ($problems.Count) { $problems | ForEach-Object { Write-Host "PROBLEM: $_" }; exit 1 }
Write-Host 'written keys: every one is read'
exit 0
