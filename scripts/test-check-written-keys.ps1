#Requires -Version 7
# Tests for scripts/check-written-keys.ps1's engine-module direction (native audit 2026-12-08 M5), on fixture roots in
# TEMP: keys read outside config_load.inc, keys read through a local lambda that names its section, sections the app
# never writes, and stale declarations. No build.
#   pwsh -NoProfile -File scripts\test-check-written-keys.ps1
$ErrorActionPreference = 'Stop'
$script:fail = 0; $script:pass = 0
function Check([string]$Name, [bool]$Ok) {
  if ($Ok) { $script:pass++ } else { $script:fail++; Write-Host "FAIL $Name" }
}
$checker = Join-Path $PSScriptRoot 'check-written-keys.ps1'
$base = Join-Path ([IO.Path]::GetTempPath()) ("dcsc-writtenkeys-test-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
# A fixture root: scripts/written-keys.txt (DcsQvCull lines), scripts/module-only-keys.txt and native/dcsqvcull/src files.
function New-Fixture([string]$Name, [string[]]$Written, [string[]]$Only, [hashtable]$Src) {
  $root = Join-Path $base $Name
  New-Item -ItemType Directory -Force -Path (Join-Path $root 'scripts'), (Join-Path $root 'native/dcsqvcull/src/main') | Out-Null
  Set-Content -LiteralPath (Join-Path $root 'scripts/written-keys.txt') -Value (@('# fixture') + ($Written | ForEach-Object { "DcsQvCull`t$_" })) -Encoding utf8
  Set-Content -LiteralPath (Join-Path $root 'scripts/module-only-keys.txt') -Value (@('# fixture') + $Only) -Encoding utf8
  foreach ($k in $Src.Keys) { Set-Content -LiteralPath (Join-Path $root "native/dcsqvcull/src/$k") -Value $Src[$k] -Encoding utf8 }
  return $root
}
function Invoke-Checker([string]$Root) {
  $out = & pwsh -NoProfile -File $checker -Root $Root 2>&1 | ForEach-Object { "$_" }
  return @{ Code = $LASTEXITCODE; Text = ($out -join "`n") }
}
$load = @'
void Load(const std::wstring& ini) {
  c.a = GetPrivateProfileIntW(L"Model", L"Written", 0, ini.c_str());
  {
    auto clampKey = [&](const wchar_t* k, int def, int lo, int hi) {
      return std::max(lo, std::min(hi, static_cast<int>(GetPrivateProfileIntW(L"Diag", k, def, ini.c_str()))));
    };
    c.b = clampKey(L"Probe", 0, 0, 1);
  }
  {
    auto clampKey = [&](const wchar_t* k, int def, int lo, int hi) {
      return std::max(lo, std::min(hi, static_cast<int>(GetPrivateProfileIntW(L"Model", k, def, ini.c_str()))));
    };
    c.c = clampKey(L"Tuning", 0, 0, 1);
  }
}
'@
$other = @'
inline int ReadOther(const wchar_t* ini) { return GetPrivateProfileIntW(L"Model", L"Elsewhere", 0, ini); }
const Retired kRetired[] = {{L"Model", L"OldKey"}};  // a table, not a read
inline void Save(const wchar_t* ini) { WritePrivateProfileStringW(L"Model", L"Saved", L"1", ini); }  // a write, not a read
'@
$src = @{ 'main/config_load.inc' = $load; 'other.h' = $other }
try {
  # 1. Everything declared: passes.
  $ok = New-Fixture 'ok' @("Model`tWritten") @("Model`tTuning`ttuning (fixture)", "Model`tElsewhere`tdev (fixture)", "Diag`t*`tmeasure only (fixture)") $src
  $r = Invoke-Checker $ok
  Check 'all declared: exit 0' ($r.Code -eq 0)
  Check 'all declared: tables and writes are not reads' ($r.Text -notmatch 'OldKey|Saved')
  # 1b. A key written into another section than the reader names; a key whose reader gets the section as a variable.
  $r = Invoke-Checker (New-Fixture 'wrongSection' @("Model`tWritten", "Engine`tWritten") @("Model`tTuning`ttuning (fixture)", "Model`tElsewhere`tdev (fixture)", "Diag`t*`tmeasure only (fixture)") $src)
  Check 'wrong section: exit 1' ($r.Code -eq 1)
  Check 'wrong section: named' ($r.Text -match '\[Engine\] Written is written by ConfigurationWriters.cs but never read')
  $color = @{ 'main/config_load.inc' = $load; 'other.h' = $other; 'color_grade.h' = 'float Tint(const wchar_t* sec, const wchar_t* ini) { return Num(ini, sec, L"Tint"); }' }
  $only = @("Model`tTuning`ttuning (fixture)", "Model`tElsewhere`tdev (fixture)", "Diag`t*`tmeasure only (fixture)")
  Check 'section as a variable, listed: passes' ((Invoke-Checker (New-Fixture 'sectionVariable' @("Model`tWritten", "ColorFix`tTint") $only $color)).Code -eq 0)
  Check 'section as a variable, not listed: exit 1' ((Invoke-Checker (New-Fixture 'sectionUnlisted' @("Model`tWritten", "Engine`tTint") $only $color)).Code -eq 1)
  # 2. A key read outside config_load.inc (src/**) and not declared: a problem.
  $r = Invoke-Checker (New-Fixture 'elsewhere' @("Model`tWritten") @("Model`tTuning`ttuning (fixture)", "Diag`t*`tmeasure only (fixture)") $src)
  Check 'key read outside config_load.inc: exit 1' ($r.Code -eq 1)
  Check 'key read outside config_load.inc: named' ($r.Text -match '\[Model\] Elsewhere is read by the engine module')
  # 3. A key read through the second clampKey lambda (section Model, not Diag): resolved to its own section.
  $r = Invoke-Checker (New-Fixture 'lambda' @("Model`tWritten") @("Model`tElsewhere`tdev (fixture)", "Diag`t*`tmeasure only (fixture)") $src)
  Check 'lambda key: exit 1' ($r.Code -eq 1)
  Check 'lambda key: resolved to the lambda''s section' ($r.Text -match '\[Model\] Tuning is read' -and $r.Text -notmatch '\[Diag\] Tuning')
  # 4. A section the app never writes and that is not declared: one problem for the section.
  $r = Invoke-Checker (New-Fixture 'section' @("Model`tWritten") @("Model`tTuning`ttuning (fixture)", "Model`tElsewhere`tdev (fixture)") $src)
  Check 'undeclared section: exit 1' ($r.Code -eq 1)
  Check 'undeclared section: named with its keys' ($r.Text -match '\[Diag\] is read by the engine module \(Probe\) but the app never writes that section')
  # 5. Stale declarations: a declared section no longer read, a key-line in a section the app never writes, a written key.
  $r = Invoke-Checker (New-Fixture 'stale' @("Model`tWritten") @("Model`tTuning`ttuning (fixture)", "Model`tElsewhere`tdev (fixture)", "Diag`t*`tmeasure only (fixture)", "Gone`t*`tremoved (fixture)", "Model`tWritten`tstale (fixture)") $src)
  Check 'stale section: exit 1' ($r.Code -eq 1)
  Check 'stale section: named' ($r.Text -match '\[Gone\] is not read by the engine module any more')
  Check 'written key declared: named' ($r.Text -match '\[Model\] Written is written by the app now')
  $r = Invoke-Checker (New-Fixture 'keyInUnwritten' @("Model`tWritten") @("Model`tTuning`ttuning (fixture)", "Model`tElsewhere`tdev (fixture)", "Diag`tProbe`tmeasure only (fixture)") $src)
  Check 'key line for a section the app never writes: asks for the section' ($r.Code -eq 1 -and $r.Text -match 'the app never writes \[Diag\]; declare the section')
  # 6. A declaration without a reason.
  $r = Invoke-Checker (New-Fixture 'reason' @("Model`tWritten") @("Model`tTuning`ttuning (fixture)", "Model`tElsewhere`tdev (fixture)", "Diag`t*`t") $src)
  Check 'declaration without a reason: exit 1' ($r.Code -eq 1 -and $r.Text -match 'needs section, key \(or \*\) and a reason')
} finally {
  Remove-Item -LiteralPath $base -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host "check-written-keys tests: $script:pass passed, $script:fail failed"
exit ([int]($script:fail -gt 0))
