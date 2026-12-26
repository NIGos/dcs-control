#Requires -Version 7
# scripts/build-quadviews.ps1 in a made-up checkout, with stand-ins for git, the compiler and the test programs: a test run
# that fails leaves neither the older pass nor its build stamp.   pwsh -NoProfile -File scripts/test-build-quadviews.ps1
$ErrorActionPreference = 'Stop'; $script:failed = 0; $script:count = 0
function Check([string]$What, [bool]$Ok, [string]$Detail = '') { $script:count++; if ($Ok) { "  ok   $What" } else { $script:failed++; "  FAIL $What $Detail" } }
$ws = Join-Path ([IO.Path]::GetTempPath()) "dcsc-quadviews-$([guid]::NewGuid().ToString('N').Substring(0, 8))"
function Write-File([string]$Path, [string]$Text) { $full = Join-Path $ws $Path; [void](New-Item -ItemType Directory -Path (Split-Path -Parent $full) -Force); [IO.File]::WriteAllText($full, $Text) }
function Build([string[]]$Arguments) { $script:output = @(& pwsh -NoProfile -File (Join-Path $ws 'scripts/build-quadviews.ps1') @Arguments 2>&1 | ForEach-Object { "$_" }) -join "`n"; $LASTEXITCODE }
function Stamp { $path = Join-Path $ws 'artifacts/build-stamps/quadviews.txt'; if (Test-Path -LiteralPath $path) { @(Get-Content -LiteralPath $path | Where-Object { $_ -match '^(skipped|local-only) ' }) -join '|' } else { 'no stamp' } }
function Runs { $path = Join-Path $ws 'runs.txt'; if (Test-Path -LiteralPath $path) { @(Get-Content -LiteralPath $path).Count } else { 0 } }
$saved = @{}
foreach ($name in @(Get-ChildItem env: | Where-Object { $_.Name -match '^(DCSC|DCSVR|XRFG|QV|PUPIL|DCSQV|BINAURAL|CHEEKY)_' } | ForEach-Object Name) + 'DCSC_FORCE_TESTS', 'PATH') { $saved[$name] = [Environment]::GetEnvironmentVariable($name) }
foreach ($name in $saved.Keys) { if ($name -ne 'PATH') { [Environment]::SetEnvironmentVariable($name, $null) } }
try {
    foreach ($name in 'build-quadviews.ps1', 'python.ps1', 'test-cache.ps1', 'build-stamp.ps1') { Write-File "scripts/$name" ([IO.File]::ReadAllText((Join-Path $PSScriptRoot $name))) }
    Write-File 'scripts/check-written-keys.ps1' 'exit 0'; Write-File 'scripts/build-jobs.ps1' 'function Get-BuildJobs { 1 }'
    Write-File 'scripts/layer-source.ps1' "function Get-QuadViewsLayer { [pscustomobject]@{ Pin = 'pin'; Checkout = '$ws/external/quadviews' -replace '/', '\' } }`nfunction Sync-LayerSource { }`nfunction Get-LayerSourceHash { 'x' }`nfunction Get-LayerSourceDrift { }"
    # The last test the script starts: it says whether the whole suite ran.
    Write-File 'scripts/build-depthwarp-test.ps1' "param([switch]`$Quick, [switch]`$NoRun, [switch]`$NoBuild)`nif (`$NoRun) { return }`nAdd-Content -LiteralPath '$ws/runs.txt' 'run'`nif (Test-Path -LiteralPath '$ws/fail') { throw 'Far depth test failed.' }`n'SKIP far depth real layer: no DLL'"
    Write-File 'bin/git.cmd' "@echo pin`r`n"
    $env:PATH = "$(Join-Path $ws 'bin');$env:PATH"
    # A program that passes, for every test the script compiles; and what msbuild leaves.
    Write-File 'passes.cs' 'static class P { static int Main() { return 0; } }'
    & (Join-Path $env:windir 'Microsoft.NET/Framework64/v4.0.30319/csc.exe') /nologo "/out:$(Join-Path $ws 'passes.exe')" (Join-Path $ws 'passes.cs')
    if ($LASTEXITCODE -ne 0) { throw 'the stand-in program was not compiled' }
    Write-File 'tool.ps1' @"
if (`$args[0] -eq 'msbuild') { foreach (`$f in 'bin/x64/Release/XR_APILAYER_MBUCCHIA_quad_views_foveated.dll', 'obj/x64/Release/ProjectionPS.h') { [void](New-Item -ItemType Directory -Path (Split-Path -Parent "$ws/external/quadviews/`$f") -Force); Set-Content -LiteralPath "$ws/external/quadviews/`$f" 'made' } }
elseif (`$out = @(`$args -like '/Fe:*')[0]) { Copy-Item -LiteralPath '$ws/passes.exe' -Destination `$out.Substring(4) -Force }
"@
    Write-File 'scripts/msvc.cmd' "@pwsh -NoProfile -File `"$ws\tool.ps1`" %*`r`n"
    New-Item -ItemType Directory -Path (Join-Path $ws 'external/quadviews/packages/Microsoft.Windows.ImplementationLibrary.1.0.220201.1') -Force | Out-Null
    Write-File 'external/quadviews/openxr-api-layer/layer.cpp' '// nothing'
    Write-File 'external/quadviews/openxr-api-layer/framework/dispatch_generator.py' "import os`nfor name in ('dispatch.gen.cpp', 'dispatch.gen.h'): open(os.path.join(os.path.dirname(os.path.abspath(__file__)), name), 'w').write('XR_ERROR_FUNCTION_UNSUPPORTED')"
    Write-File 'native/ofxr/source/src/d3d12/foveated_compose.hlsl' 'fake'; Write-File 'native/quadviews/dcsvr_gaze.h' 'fake'
    $want = 'skipped SKIP far depth real layer: no DLL'

    Check 'a pass: the build stamp' ((Build) -eq 0 -and (Stamp) -eq $want -and (Runs) -eq 1) "$(Stamp), $(Runs) runs`n$output"
    Check 'nothing changed: not built again, and the pass is reused with its skips' ((Build) -eq 0 -and (Stamp) -eq $want -and (Runs) -eq 1 -and $output.Contains('not built again')) "$(Stamp), $(Runs) runs`n$output"
    $env:DCSC_FORCE_TESTS = '1'; Write-File 'fail' ''
    Check 'a forced run that fails takes the older pass and its build stamp away' ((Build) -ne 0 -and (Stamp) -eq 'no stamp' -and (Runs) -eq 2) "$(Stamp), $(Runs) runs`n$output"
    $env:DCSC_FORCE_TESTS = $null; Remove-Item -LiteralPath (Join-Path $ws 'fail')
    Check 'so the next build runs the tests again' ((Build) -eq 0 -and (Stamp) -eq $want -and (Runs) -eq 3) "$(Stamp), $(Runs) runs`n$output"
    $env:DCSC_FORCE_TESTS = '1'; Write-File 'fail' ''
    Check 'the same with -LocalOnly: its stamp is local-only' ((Build '-LocalOnly', 'here') -eq 0 -and (Stamp) -match '^local-only .* here \(failed: Far depth test failed' -and (Runs) -eq 4) "$(Stamp), $(Runs) runs`n$output"
    $env:DCSC_FORCE_TESTS = $null; Remove-Item -LiteralPath (Join-Path $ws 'fail')
    Check 'and the next build runs them again' ((Build) -eq 0 -and (Stamp) -eq $want -and (Runs) -eq 5) "$(Stamp), $(Runs) runs`n$output"
} finally {
    foreach ($name in $saved.Keys) { [Environment]::SetEnvironmentVariable($name, $saved[$name] ?? [NullString]::Value) }
    Remove-Item -LiteralPath $ws -Recurse -Force -ErrorAction SilentlyContinue
}
"$count checks, $failed failed"
exit $(if ($failed) { 1 } else { 0 })
