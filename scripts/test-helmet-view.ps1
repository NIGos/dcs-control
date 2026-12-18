# CPU and WARP only. Run after applying 0243 to the seeded OFXR checkout.
[CmdletBinding()]
param([string]$Images='artifacts/ihadss-evidence/flight-1218b/img')
$ErrorActionPreference='Stop'
$process=[Diagnostics.Process]::GetCurrentProcess()
$priority=$process.PriorityClass
$oldTemp=$env:TEMP
$oldTmp=$env:TMP
Push-Location (Split-Path -Parent $PSScriptRoot)
try {
    $process.PriorityClass='BelowNormal'
    $out=(New-Item -ItemType Directory -Force artifacts/helmet-view-tests).FullName
    $env:TEMP=$env:TMP=$out
    $fork='external/ofxr-djules75'
    if (!(Test-Path "$fork/include/xrfg/helmet_view.hpp")) { throw 'Apply patch 0243 first.' }
    & scripts/msvc.cmd cl /nologo /std:c++17 /EHsc /permissive- /O2 /W4 /DNOMINMAX /DWIN32_LEAN_AND_MEAN `
        "/I$fork/include" "/I$fork/external/OpenXR-SDK/include" /Foartifacts/helmet-view-tests/helmet.obj `
        /Feartifacts/helmet-view-tests/helmet.exe native/dcsqvcull/test/helmet_view_warp.cpp `
        /link d3d11.lib d3dcompiler.lib windowscodecs.lib ole32.lib
    if ($LASTEXITCODE) { throw 'Helmet fixture build failed' }
    & "$out/helmet.exe" $Images
    if ($LASTEXITCODE) { throw 'Helmet fixture failed' }
} finally {
    $env:TEMP=$oldTemp
    $env:TMP=$oldTmp
    $process.PriorityClass=$priority
    Pop-Location
}
