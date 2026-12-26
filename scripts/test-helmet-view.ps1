# CPU and WARP only. OFXR's helmet_view.hpp is ours (native/ofxr/source); the OpenXR headers it needs are the OFXR checkout's.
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
    if (!(Test-Path "$fork/external/OpenXR-SDK/include")) { throw 'No OFXR checkout: run scripts/build-ofxr-djules75.ps1 first.' }
    & scripts/msvc.cmd cl /nologo /std:c++17 /EHsc /permissive- /O2 /W4 /DNOMINMAX /DWIN32_LEAN_AND_MEAN `
        /Inative/ofxr/source/include "/I$fork/external/OpenXR-SDK/include" /Foartifacts/helmet-view-tests/helmet.obj `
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
