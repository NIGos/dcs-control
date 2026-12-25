#Requires -Version 7
# dcs-modules.ps1 (2026-12-16): the DLLs in a process that belong to neither Windows, the process's own folder nor us. Dot-sourced by run-scenario-fgdiag.ps1 for a scenario
# with "listModules" (the smoke); test-dcs-modules.ps1 tests it. A list as Task Manager gets it: names and places, nothing inside a DLL is looked at.
# Why: ASUS GPU Tweak III (its overlay: GTIII-OSD64.dll, GTIII-OSD64-VK.dll, EZ_OSD_DLL.dll) was installed again on 2026-12-16; an overlay draws inside the program it shows itself in.
function Get-DcsModules($Process, [string[]]$Ours = @()) {
  $exe = $Process.MainModule.FileName; $root = Split-Path $exe; if ((Split-Path $root -Leaf) -like 'bin*') { $root = Split-Path $root }
  $skip = @($env:WINDIR, $root) + @($Ours | Where-Object { $_ }) | ForEach-Object { [IO.Path]::GetFullPath($_).TrimEnd('\') + '\' }
  $all = @($Process.Modules | ForEach-Object FileName | Where-Object { $_ } | ForEach-Object { $_ -replace '^\\\\\?\\' })
  $far = @($all | Where-Object { $f = $_; -not @($skip | Where-Object { $f.StartsWith($_, [StringComparison]::OrdinalIgnoreCase) }).Count })
  $name = { param($f) "$(Split-Path $f -Leaf) ($((Split-Path $f).Replace($env:USERPROFILE, '%USERPROFILE%')))" }
  [pscustomobject]@{
    count = $all.Count
    gpuTweak = @($all | Where-Object { $_ -match 'GTIII|GPU ?Tweak|EZ_OSD' } | ForEach-Object { & $name $_ } | Sort-Object -Unique)
    gpuTweakRuns = @(Get-Process -ErrorAction SilentlyContinue | Where-Object ProcessName -match '^(GTIII|GPU ?Tweak)' | ForEach-Object ProcessName | Sort-Object -Unique)
    others = @($far | ForEach-Object { & $name $_ } | Sort-Object -Unique)
  }
}
