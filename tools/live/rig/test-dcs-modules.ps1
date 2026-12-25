#Requires -Version 7
# Offline test of dcs-modules.ps1, its use in the runner and the sentence of candidate.ps1. Starts nothing of DCS.   pwsh -NoProfile -File test-dcs-modules.ps1
$bad = 0; function Check($Ok, [string]$What, $Got = '') { if ($Ok) { "PASS  $What" } else { $script:bad++; "FAIL  $What ($Got)" } }
. (Join-Path $PSScriptRoot 'dcs-modules.ps1'); . $(if (Test-Path (Join-Path $PSScriptRoot 'flights\candidate.ps1')) { Join-Path $PSScriptRoot 'flights\candidate.ps1' } else { 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\live\candidate.ps1' })
$t = Join-Path ([IO.Path]::GetTempPath()) "dcsmod-$PID"; New-Item -ItemType Directory "$t\ASUS\GTIII-OSD\x64", "$t\own" -Force | Out-Null
try {
  # a process of ours with two foreign DLLs: copies of a small Windows one, under the overlay's name and under another
  $src = Join-Path $env:WINDIR 'System32\version.dll'; $osd = "$t\ASUS\GTIII-OSD\x64\GTIII-OSD64.dll"; $o2 = "$t\own\other.dll"; Copy-Item $src $osd; Copy-Item $src $o2
  $p = Start-Process (Get-Process -Id $PID).Path -WindowStyle Hidden -PassThru -ArgumentList '-NoProfile', '-Command', "[void][Runtime.InteropServices.NativeLibrary]::Load('$osd'); [void][Runtime.InteropServices.NativeLibrary]::Load('$o2'); Set-Content '$t\up' x; Start-Sleep 60"
  for ($i = 0; $i -lt 150 -and -not (Test-Path "$t\up"); $i++) { Start-Sleep -Milliseconds 200 }
  $sw = [Diagnostics.Stopwatch]::StartNew(); $m = Get-DcsModules (Get-Process -Id $p.Id); $ms = $sw.ElapsedMilliseconds
  Check ($m.count -gt 20 -and $m.gpuTweak.Count -eq 1 -and $m.gpuTweak[0] -like 'GTIII-OSD64.dll (*') 'the overlay''s DLL is found' ($m | ConvertTo-Json)
  Check (($m.others -join ' ') -match 'other\.dll' -and ($m.others -join ' ') -notmatch 'kernel32|System\.Private') 'other programs'' DLLs, none of Windows or of its own folder' ($m.others -join ' ')
  Check (($m.others -join ' ') -notmatch [regex]::Escape($env:USERPROFILE)) 'no name of the user in it' ($m.others -join ' ')
  $x = Get-DcsModules (Get-Process -Id $p.Id) @("$t\own"); Check (($x.others -join ' ') -notmatch 'other\.dll' -and $x.gpuTweak.Count -eq 1) 'a folder of ours is left out' ($x.others -join ' ')
  "      $($m.count) modules in $ms ms"
  # as the runner writes it
  $lines = Get-Content (Join-Path $PSScriptRoot 'run-scenario-fgdiag.ps1') -Raw; $fn = [regex]::Match($lines, '(?ms)^function Add-DcsModules.*?^\}').Value; $notes = [Collections.Generic.List[string]]::new(); function Note($s) { $notes.Add($s) }
  . ([scriptblock]::Create($fn)); $Cli = "$t\own\a\b.exe"; $TapDir = $SavedGamesDcs = $Runs = "$t\own"; function Get-Process { [CmdletBinding()]param([Parameter(Position = 0)]$Name) if ($Name -eq 'DCS') { Microsoft.PowerShell.Management\Get-Process -Id $p.Id } else { Microsoft.PowerShell.Management\Get-Process } }
  $Sc = [pscustomobject]@{ listModules = $true }; $rec = [ordered]@{ run = 'r' }; Add-DcsModules $rec 'mission loaded'; Add-DcsModules $rec 'end of the flight'
  $q = "$t\round\rig\a"; New-Item -ItemType Directory $q -Force | Out-Null; $rec | ConvertTo-Json -Depth 8 | Set-Content "$q\run.json"; $n = Get-ModuleNote "$t\round"
  Check ($n -match 'GPU Tweak III IS IN IT: GTIII-OSD64\.dll' -and $n -match '2 look\(s\)' -and $notes.Count -eq 2) 'run.json and the sentence beside the verdict' "$n | $($notes -join ' / ')"
  $Sc = [pscustomobject]@{}; $rec = [ordered]@{ run = 'r' }; Add-DcsModules $rec 'x'; Check (-not $rec.Contains('modules')) 'a scenario without the key: not looked' ''
  function Get-Process { throw 'gone' }; $Sc = [pscustomobject]@{ listModules = $true }; Add-DcsModules $rec 'x'; Check ($rec.modules[0].error -eq 'gone') 'a DCS that is gone stops nothing' ($rec | ConvertTo-Json)
} finally { Remove-Item Function:\Get-Process -ErrorAction SilentlyContinue; if ($p) { $p | Stop-Process -Force -ErrorAction SilentlyContinue }; Start-Sleep 1; Remove-Item -Recurse -Force $t -ErrorAction SilentlyContinue }
"$bad failed"; exit $(if ($bad) { 1 } else { 0 })
