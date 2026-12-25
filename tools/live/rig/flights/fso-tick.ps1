#Requires -Version 7
# fso-tick.ps1 (2026-12-23): Windows' "Disable fullscreen optimizations" tick on DCS.exe (GitHub #80), set for one start and put back as it was. Dot-sourced by fly-r12-fso80.ps1 and night-1223.ps1.
# The tick is a word in one value of the current user: HKCU\...\AppCompatFlags\Layers, named by the program's path. $Record holds what was there before the change; it is written first, so a
# crash or a blue screen loses nothing: Restore-Fso (night-1223.ps1 calls it at every start, -RestoreOnly too) puts it back from there. A value somebody changed meanwhile is left alone and named.
$FsoKey = $(if ($env:DCSC_TEST_FSO_KEY) { $env:DCSC_TEST_FSO_KEY } else { 'HKCU:\Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers' })
$FsoWord = 'DISABLEDXMAXIMIZEDWINDOWEDMODE'
function Get-Fso([string]$Exe) { $p = Get-ItemProperty -LiteralPath $FsoKey -ErrorAction SilentlyContinue; if ($p -and $p.PSObject.Properties[$Exe]) { [string]$p.$Exe } else { $null } }
function Set-Fso([string]$Exe, [string]$Record) {
  if (Test-Path -LiteralPath $Record) { throw "a change of the tick is still open: $Record" }
  $had = Test-Path -LiteralPath $FsoKey; $was = Get-Fso $Exe; if ($was -and $was.Contains($FsoWord)) { return @{ ok = $true; text = 'the tick was there already: nothing changed'; was = $was } }
  $new = $(if ($was) { "$was $FsoWord" } else { "~ $FsoWord" })
  [IO.File]::WriteAllText($Record, ([ordered]@{ exe = $Exe; keyWasThere = $had; was = $was; now = $new; at = (Get-Date -Format s) } | ConvertTo-Json), [Text.UTF8Encoding]::new($false))
  if (-not $had) { [void](New-Item -Path $FsoKey -Force) }
  [void](New-ItemProperty -LiteralPath $FsoKey -Name $Exe -Value $new -PropertyType String -Force)
  @{ ok = (Get-Fso $Exe) -eq $new; text = "tick set on $Exe ('$was' -> '$new')"; was = $was }
}
function Restore-Fso([string]$Record) {
  if (-not (Test-Path -LiteralPath $Record)) { return @{ ok = $true; text = 'fullscreen tick: nothing to put back' } }
  try { $r = Get-Content -LiteralPath $Record -Raw | ConvertFrom-Json } catch { return @{ ok = $false; text = "fullscreen tick: $Record cannot be read; look at DCS.exe, Properties, Compatibility" } }
  $n = Get-Fso $r.exe
  if ($n -ne $r.now -and $n -ne $r.was) { return @{ ok = $false; text = "fullscreen tick: the value is '$n', neither ours nor the old '$($r.was)': left alone; $Record stays" } }
  if ($n -eq $r.now) { if ($null -eq $r.was) { Remove-ItemProperty -LiteralPath $FsoKey -Name $r.exe } else { Set-ItemProperty -LiteralPath $FsoKey -Name $r.exe -Value $r.was } }
  $back = Get-Fso $r.exe; if ($back -ne $r.was) { return @{ ok = $false; text = "fullscreen tick: NOT back ('$back', wanted '$($r.was)')" } }
  Remove-Item -LiteralPath $Record; @{ ok = $true; text = "fullscreen tick: back as it was ($(if ($null -eq $r.was) { 'no tick' } else { "'$($r.was)'" }))" }
}
