# Builds the TEST-ONLY panel layer (panel-layer\rigpanel.cpp) and writes its manifest. Nothing built here is shipped or
# installed; the rig loads it with a scenario's "layerInsert": [{ manifest, before }].
#   pwsh -File tools\rig\build-panel-layer.ps1 [-Test]
#   -Test  runs the offline harness: a fake runtime and a D3D11 device on WARP, never the graphics card
# -OutDir default <repo>\artifacts\rig\panel-layer\bin (git-ignored). -OpenXrInclude: as build-capture-layer.ps1.
param([switch]$Test, [string]$OutDir, [string]$OpenXrInclude = $env:DCSC_OPENXR_INCLUDE)
$ErrorActionPreference = 'Stop'
$Repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$Bin = if ($OutDir) { [IO.Path]::GetFullPath($OutDir) } else { Join-Path $Repo 'artifacts\rig\panel-layer\bin' }
$Inc = if ($OpenXrInclude) { [IO.Path]::GetFullPath($OpenXrInclude) } else { Join-Path $Repo 'external\ofxr-djules75\external\OpenXR-SDK\include' }
if (-not (Test-Path -LiteralPath (Join-Path $Inc 'openxr\openxr.h'))) { throw "OpenXR headers not found in $Inc" }
New-Item -ItemType Directory -Force $Bin | Out-Null
$cl = 'cl /nologo /std:c++17 /O2 /EHsc /W4 /WX /MT /I"' + $Inc + '" /LD "'
$inner = Join-Path $Bin '_build.cmd'
Set-Content -LiteralPath $inner -Encoding ascii -Value @('@echo off', ('cd /d "' + $Bin + '"'),
  ($cl + (Join-Path $PSScriptRoot 'panel-layer\rigpanel.cpp') + '" /Fe:XR_APILAYER_RIG_panel.dll d3d11.lib || exit /b 1'),
  ($cl.Replace(' /LD "', ' "') + (Join-Path $PSScriptRoot 'panel-layer\rigpanel_harness.cpp') + '" /Fe:rigpanel_harness.exe d3d11.lib || exit /b 1'))
$outer = Join-Path $Bin '_run.cmd'
Set-Content -LiteralPath $outer -Encoding ascii -Value ('@call "' + (Join-Path $Repo 'scripts\msvc.cmd') + '" "' + $inner + '"')
& $env:ComSpec /d /c $outer | Out-Host
if ($LASTEXITCODE) { throw "build failed ($LASTEXITCODE)" }
$dll = Join-Path $Bin 'XR_APILAYER_RIG_panel.dll'
$json = [ordered]@{ file_format_version = '1.0.0'; api_layer = [ordered]@{ name = 'XR_APILAYER_RIG_panel'; library_path = $dll; api_version = '1.0'; implementation_version = '1'; description = 'TEST-ONLY: two quad layers on every frame' } }
[IO.File]::WriteAllText((Join-Path $Bin 'XR_APILAYER_RIG_panel.json'), ($json | ConvertTo-Json -Depth 4))
Write-Host "layer: $dll"
if (-not $Test) { return }
$w = Join-Path $Bin 'test'; New-Item -ItemType Directory -Force $w | Out-Null
& (Join-Path $Bin 'rigpanel_harness.exe') $dll $w
if ($LASTEXITCODE) { throw "harness failed ($LASTEXITCODE)" }
