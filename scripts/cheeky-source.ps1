#Requires -Version 7
# Makes DCS Control's Cheeky in external/cheeky, the first step of scripts/build-upstream.ps1 -Component cheeky:
#   1. the pinned checkout gets our whole files of native/cheeky/source (scripts/layer-source.ps1: it stops when the checkout is
#      at another commit or a file in it was edited by hand; only files that differ are written);
#   2. src/d3d_shaders.hpp, the bytecode the build embeds (it never compiles HLSL), is compiled again when it is not that of these
#      sources, by Cheeky's own scripts/build-d3d-shaders.py with the Windows SDK's fxc.
# Nothing is ever fetched. A second run changes nothing. Exit 0 when external/cheeky is ready, 1 with the reason otherwise.
#   pwsh -NoProfile -File scripts\cheeky-source.ps1 [-Force]
# -Force: also over files edited by hand in external/cheeky. -Checkout: another checkout (scripts/test-cheeky-source.ps1).
param([switch]$Force, [string]$Checkout)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'layer-source.ps1')
. (Join-Path $PSScriptRoot 'python.ps1')
$layer = Get-CheekyLayer
if ($Checkout) { $layer.Checkout = $Checkout }
Sync-LayerSource $layer -Force:$Force

$kits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10/bin'
$fxc = Get-ChildItem -Path (Join-Path $kits '10.*/x64/fxc.exe') -ErrorAction SilentlyContinue | Sort-Object { [version]$_.Directory.Parent.Name } | Select-Object -Last 1
if (-not $fxc) { throw 'fxc.exe (Windows 10/11 SDK) was not found: it compiles Cheeky''s shaders.' }
$generator = Join-Path $layer.Checkout 'scripts/build-d3d-shaders.py'
$said = Invoke-Python $generator --fxc $fxc.FullName --check 2>&1
if ($LASTEXITCODE -ne 0) {
    $said = Invoke-Python $generator --fxc $fxc.FullName 2>&1
    if ($LASTEXITCODE -ne 0) { throw "Cheeky's shaders did not compile:`n$($said -join "`n")" }
    Write-Host 'Cheeky: src/d3d_shaders.hpp compiled from the shader sources.'
}
$global:LASTEXITCODE = 0
