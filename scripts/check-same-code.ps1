#Requires -Version 7
# Proves that a change to the engine module's sources is only a move: builds DcsQvCull.dll and DcsQvCullPayload.dll from
# a git commit and from this working tree (uncommitted files included) and compares them: first their SHA-256; where that
# differs, the object files, function by function and variable by variable (compare_objects.py).
#   pwsh scripts/check-same-code.ps1 [-Base <commit, default HEAD>] [-Tests] [-Fresh]
# Why the second look: cl orders a compile unit's functions and data by its own count of names and files, so one more
# include file or name can move them about in the DLL, with not one instruction changed.
# Both builds run in the same folder (artifacts/same-code/tree), one after the other: the compiler names main.cpp's
# anonymous namespace after a hash of the file's path, and that name is in the DLL (RTTI, function-local statics), so
# two folders give two payloads from the same sources. __LINE__ gets into the code: a source with it cannot be moved.
# -Tests: test_main.exe and the audio end-to-end test too (minutes longer). Nothing is run.
# The base's result is kept (artifacts/same-code/base) and used again for the same sources and compiler; -Fresh builds it anew.
# Exit 0: the same bytes. 3: the same code and data in another order. 1: different (named). Anything else: no build.
param([string]$Base = 'HEAD', [switch]$Tests, [switch]$Fresh)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'python.ps1')
. (Join-Path $PSScriptRoot 'build-jobs.ps1')  # Get-BuildJobs: the compile jobs at once, the shared quiet-lock hold
$wrapper = Join-Path $PSScriptRoot 'msvc.cmd'
$folders = 'native/dcsqvcull', 'native/binaural'  # all the engine module is compiled from
$work = Join-Path $root 'artifacts/same-code'
$tree = Join-Path $work 'tree'; $build = Join-Path $work 'build'
$outputs = @('DcsQvCull.dll', 'DcsQvCullPayload.dll') + @(if ($Tests) { 'test/test_main.exe', 'test/DcsQvCullAudioE2ETests.exe' })
$targets = @('DcsQvCull', 'DcsQvCullPayload') + @(if ($Tests) { 'DcsQvCullTests', 'DcsQvCullAudioE2ETests' })

function Clear-Folder([string]$path) {
    if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $path | Out-Null
}
# A clean build folder every time: files put back with an older date would look unchanged to ninja.
function Build-Tree([string]$keep) {
    Clear-Folder $build
    $flags = if ($Tests) { '-DCMAKE_CXX_FLAGS=/DWIN32 /D_WINDOWS /EHsc /Brepro', '-DCMAKE_C_FLAGS=/DWIN32 /D_WINDOWS /Brepro', '-DCMAKE_EXE_LINKER_FLAGS=/machine:x64 /Brepro' } else { @() }
    $log = Join-Path $work 'build.log'
    & $wrapper cmake -S (Join-Path $tree 'native/dcsqvcull') -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release -DDCSQV_DEV_RESEARCH=OFF -DDCSQV_DEV_SRVTRIM=ON @flags *> $log
    if ($LASTEXITCODE -ne 0) { Get-Content -LiteralPath $log -Tail 30; throw "Configuration failed ($log)." }
    & $wrapper cmake --build $build --parallel (Get-BuildJobs) --target @targets *>> $log
    if ($LASTEXITCODE -ne 0) { Select-String -LiteralPath $log -Pattern 'error' | Select-Object -First 20 -ExpandProperty Line; throw "The build failed ($log)." }
    Clear-Folder $keep
    foreach ($o in $outputs) { Copy-Item -LiteralPath (Join-Path $build $o) -Destination $keep }
    foreach ($o in Get-ChildItem -LiteralPath $build -Recurse -Filter '*.obj' | Where-Object FullName -NotMatch 'CompilerId|TryCompile') {
        $to = Join-Path $keep "objects/$([IO.Path]::GetRelativePath($build, $o.FullName))"
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
        Move-Item -LiteralPath $o.FullName -Destination $to
    }
}
function Get-Hashes([string]$folder) {
    $h = [ordered]@{}
    foreach ($o in $outputs) { $n = Split-Path -Leaf $o; $h[$n] = (Get-FileHash -LiteralPath (Join-Path $folder $n) -Algorithm SHA256).Hash }
    return $h
}

$commit = (& git -C $root rev-parse --verify "$Base^{commit}"); if ($LASTEXITCODE -ne 0) { throw "No commit '$Base'." }
# The base's build is known by its sources (their git tree ids) and the compiler.
$trees = foreach ($f in $folders) { & git -C $root rev-parse "${commit}:$f"; if ($LASTEXITCODE -ne 0) { throw "$f is not in $Base." } }
$compiler = @(& $wrapper where cl)[0]
$key = (@($trees) + $compiler + "tests=$([bool]$Tests)") -join "`n"
$baseDir = Join-Path $work 'base'; $keyFile = Join-Path $work 'base.key'
if ($Fresh -or -not (Test-Path -LiteralPath $keyFile) -or (Get-Content -LiteralPath $keyFile -Raw).Trim() -ne $key) {
    New-Item -ItemType Directory -Force -Path $work | Out-Null
    Remove-Item -LiteralPath $keyFile -Force -ErrorAction SilentlyContinue
    Clear-Folder $tree
    $zip = Join-Path $work 'base.zip'
    & git -C $root archive --format=zip -o $zip $commit @folders; if ($LASTEXITCODE -ne 0) { throw 'git archive failed.' }
    Expand-Archive -LiteralPath $zip -DestinationPath $tree -Force
    Remove-Item -LiteralPath $zip -Force
    Build-Tree $baseDir
    Set-Content -LiteralPath $keyFile -Value $key -Encoding utf8
} else { Write-Host 'The base is built already (same sources, same compiler).' }

Clear-Folder $tree
$files = @(& git -C $root -c core.quotepath=off ls-files --cached --others --exclude-standard -- @folders | Select-Object -Unique)
foreach ($f in $files) {
    $from = Join-Path $root $f
    if (-not (Test-Path -LiteralPath $from)) { continue }  # deleted here, not staged yet
    $to = Join-Path $tree $f
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
    [IO.File]::Copy($from, $to, $true)
}
$hereDir = Join-Path $work 'here'
Build-Tree $hereDir

$name = "$Base ($($commit.Substring(0, 8)))"
$was = Get-Hashes $baseDir; $is = Get-Hashes $hereDir
foreach ($n in $was.Keys) { Write-Host $(if ($was[$n] -eq $is[$n]) { "same bytes   $n  $($is[$n])" } else { "other bytes  $n  $($was[$n]) -> $($is[$n])" }) }
if (-not @($was.Keys | Where-Object { $was[$_] -ne $is[$_] })) { Write-Host "The same bytes as $name."; exit 0 }

$python = @(Get-PythonCommand); $different = 0; $moved = 0
$lists = foreach ($d in $baseDir, $hereDir) { , @(Get-ChildItem -LiteralPath (Join-Path $d 'objects') -Recurse -File | ForEach-Object { [IO.Path]::GetRelativePath((Join-Path $d 'objects'), $_.FullName) } | Sort-Object) }
if (Compare-Object $lists[0] $lists[1]) { Write-Host 'Other object files:'; Compare-Object $lists[0] $lists[1] | Out-Host; exit 1 }
foreach ($o in $lists[0]) {
    $said = @(& $python[0] @($python | Select-Object -Skip 1) -I -X utf8 (Join-Path $PSScriptRoot 'compare_objects.py') (Join-Path $baseDir "objects/$o") (Join-Path $hereDir "objects/$o"))
    if ($LASTEXITCODE -eq 0) { continue }
    if ($LASTEXITCODE -eq 3) { ++$moved } else { ++$different }
    Write-Host "$(Split-Path -Leaf $o): $($said -join "`n")"
}
if ($different) { Write-Host "Not the same code as ${name}: $different object file(s)."; exit 1 }
if (-not $moved) { Write-Host "Other bytes than $name from the same object files: the link differs."; exit 1 }
Write-Host "The same code and data as $name, in another order."
exit 3
