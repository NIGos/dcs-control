#Requires -Version 7
# Proves that a change to the engine module's sources is only a move, against a git commit; the working tree is taken
# with its uncommitted files.
#   pwsh scripts/check-same-code.ps1 [-Base <commit, default HEAD>] [-Tests] [-Build] [-Fresh]
# Without -Build (a minute), for DcsQvCull.dll and DcsQvCullPayload.dll:
#   - the text the compiler reads for each of their units after the preprocessor (every include put in, comments out, blank
#     lines outside raw strings left out here) is the same, in the shipped build and in a research build (DCSQV_DEV_RESEARCH);
#   - the commands that compile, link and embed are the same, and so are the files embedded.
#   This is the check for a file split into parts: same text, same program.
# -Tests: every unit of the build, so the test programs too, whatever their number. Nothing is run.
# -Build (minutes): also builds the DLLs of both and compares their SHA-256; where that differs, the object files, function
# by function and variable by variable (compare_objects.py). It is for a change that adds a name or moves a function. Do
# not expect the same SHA-256 from a split: cl orders a compile unit's functions and data by its own count of names and
# files, and one more include file, even an empty one, moves them about in the DLL.
# The units come from compile_commands.json. A changed file that none of them reads is named: this run says nothing of it.
# Not seen: code in an #if branch that both builds leave out (another option, _DEBUG).
# Both sides use the same folder (artifacts/same-code/tree), one after the other: the compiler names main.cpp's anonymous
# namespace after a hash of the file's path, and that name is in the DLL, so two folders give two payloads from the same
# sources. __LINE__ is in the text: a source with it cannot be moved.
# The base's result is kept (artifacts/same-code/base) and used again for the same sources and compiler; -Fresh makes it anew.
# Exit 0: the same. 3 (-Build): the same code and data in another order. 4: the same in all that was read, but changed files
# it did not read (CMakeLists.txt among them), named. 1: different, named. 2: no result.
param([string]$Base = 'HEAD', [switch]$Build, [switch]$Tests, [switch]$Fresh)
$ErrorActionPreference = 'Stop'
trap { Write-Host "NO RESULT: $_"; exit 2 }
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'python.ps1')
. (Join-Path $PSScriptRoot 'build-jobs.ps1')  # Get-BuildJobs: the compile jobs at once, the shared quiet-lock hold
$wrapper = Join-Path $PSScriptRoot 'msvc.cmd'
$python = @(Get-PythonCommand) + @('-I', '-X', 'utf8')
$folders = 'native/dcsqvcull', 'native/binaural'  # all the engine module is compiled from
$dlls = 'DcsQvCull', 'DcsQvCullPayload'
$programs = @(if ($Tests) { 'DcsQvCullTests', 'DcsQvCullAudioE2ETests' })  # what -Build -Tests builds besides
$work = Join-Path $root 'artifacts/same-code'
$tree = Join-Path $work 'tree'; $buildDir = Join-Path $work 'build'

function Clear-Folder([string]$path) {
    if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $path | Out-Null
}
# The programs and object files of a clean build: files put back with an older date would look unchanged to ninja.
function Write-Objects([string]$keep, [string]$log) {
    & $wrapper cmake --build $buildDir --parallel (Get-BuildJobs) --target @dlls @programs *>> $log
    if ($LASTEXITCODE -ne 0) { Select-String -LiteralPath $log -Pattern 'error' | Select-Object -First 20 -ExpandProperty Line; throw "The build failed ($log)." }
    $made = Join-Path $keep 'programs'; Clear-Folder $made
    foreach ($o in @($dlls | ForEach-Object { Join-Path $buildDir "$_.dll" }) + @(if ($Tests) { (Get-ChildItem -LiteralPath (Join-Path $buildDir 'test') -Filter '*.exe').FullName })) { Copy-Item -LiteralPath $o -Destination $made }
    foreach ($o in Get-ChildItem -LiteralPath $buildDir -Recurse -Filter '*.obj' | Where-Object FullName -Match '\.dir\\') {
        $to = Join-Path $keep "objects/$([IO.Path]::GetRelativePath($buildDir, $o.FullName))"
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
        Move-Item -LiteralPath $o.FullName -Destination $to
    }
}
function Read-Tree([string]$keep) {
    Clear-Folder $buildDir; Clear-Folder $keep
    $flags = if ($Tests) { '-DCMAKE_CXX_FLAGS=/DWIN32 /D_WINDOWS /EHsc /Brepro', '-DCMAKE_C_FLAGS=/DWIN32 /D_WINDOWS /Brepro', '-DCMAKE_EXE_LINKER_FLAGS=/machine:x64 /Brepro' } else { @() }
    $log = Join-Path $work 'build.log'
    & $wrapper cmake -S (Join-Path $tree 'native/dcsqvcull') -B $buildDir -G Ninja -DCMAKE_BUILD_TYPE=Release -DDCSQV_DEV_RESEARCH=OFF -DDCSQV_DEV_SRVTRIM=ON -DCMAKE_EXPORT_COMPILE_COMMANDS=ON @flags *> $log
    if ($LASTEXITCODE -ne 0) { Get-Content -LiteralPath $log -Tail 30; throw "Configuration failed ($log)." }
    # The texts (scripts/unit_texts.py): four at once at most, each a compiler of its own.
    $jobs = if ($env:DCSC_BUILD_JOBS) { [Math]::Min(4, [int]$env:DCSC_BUILD_JOBS) } else { 4 }
    & $wrapper @python (Join-Path $PSScriptRoot 'unit_texts.py') read $buildDir $tree $keep $jobs $(if ($Tests) { 'all' } else { 'linked' }) @dlls
    if ($LASTEXITCODE -ne 0) { throw 'The units were not read.' }
    if ($Build) { Write-Objects $keep $log }
}
function Get-Names([string]$folder) { @(Get-ChildItem -LiteralPath $folder -Recurse -File | ForEach-Object { [IO.Path]::GetRelativePath($folder, $_.FullName) } | Sort-Object) }

$commit = (& git -C $root rev-parse --verify "$Base^{commit}"); if ($LASTEXITCODE -ne 0) { throw "No commit '$Base'." }
# The base's result is known by its sources (their git tree ids), the compiler and this script.
$trees = foreach ($f in $folders) { & git -C $root rev-parse "${commit}:$f"; if ($LASTEXITCODE -ne 0) { throw "$f is not in $Base." } }
$compiler = @(& $wrapper where cl)[0]
$key = (@($trees) + $compiler + "tests=$([bool]$Tests) build=$([bool]$Build)" + (Get-FileHash -LiteralPath $PSCommandPath, (Join-Path $PSScriptRoot 'unit_texts.py')).Hash) -join "`n"
$baseDir = Join-Path $work 'base'; $keyFile = Join-Path $work 'base.key'
if ($Fresh -or -not (Test-Path -LiteralPath $keyFile) -or (Get-Content -LiteralPath $keyFile -Raw).Trim() -ne $key) {
    New-Item -ItemType Directory -Force -Path $work | Out-Null
    Remove-Item -LiteralPath $keyFile -Force -ErrorAction SilentlyContinue
    Clear-Folder $tree
    $zip = Join-Path $work 'base.zip'
    & git -C $root archive --format=zip -o $zip $commit @folders; if ($LASTEXITCODE -ne 0) { throw 'git archive failed.' }
    Expand-Archive -LiteralPath $zip -DestinationPath $tree -Force
    Remove-Item -LiteralPath $zip -Force
    Read-Tree $baseDir
    Set-Content -LiteralPath $keyFile -Value $key -Encoding utf8
} else { Write-Host 'The base is read already (same sources, same compiler).' }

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
Read-Tree $hereDir

$name = if ($commit.StartsWith($Base)) { $commit.Substring(0, 8) } else { "$Base ($($commit.Substring(0, 8)))" }
& $python[0] @($python | Select-Object -Skip 1) (Join-Path $PSScriptRoot 'unit_texts.py') compare $baseDir $hereDir
$different = $LASTEXITCODE -ne 0
$linkedSame = -not (Compare-Object @(Get-Content -LiteralPath (Join-Path $baseDir 'build.txt')) @(Get-Content -LiteralPath (Join-Path $hereDir 'build.txt')))
# What changed and was not read. Notes, scripts and data that nothing embeds make no program.
$reads = @(Get-Content -LiteralPath (Join-Path $baseDir 'reads.txt')) + @(Get-Content -LiteralPath (Join-Path $hereDir 'reads.txt'))
$changed = @(& git -C $root -c core.quotepath=off diff --name-only --no-renames $commit -- @folders) + @(& git -C $root -c core.quotepath=off ls-files --others --exclude-standard -- @folders)
$unread = @($changed | Where-Object { $_.ToLowerInvariant() -notin $reads -and ($_ -like '*CMakeLists.txt' -or $_ -notmatch '\.(md|txt|py|ps1|lua|json|ini|csv)$') } | Sort-Object -Unique)

if ($Build) {
    $moved = 0; $otherCode = 0; $otherBytes = 0
    $lists = foreach ($d in $baseDir, $hereDir) { , (Get-Names (Join-Path $d 'programs')) }
    foreach ($d in Compare-Object $lists[0] $lists[1]) { ++$otherCode; Write-Host "OTHER PROGRAMS  $($d.InputObject) $($d.SideIndicator)" }
    foreach ($n in $lists[0] | Where-Object { $_ -in $lists[1] }) {
        $a, $b = foreach ($d in $baseDir, $hereDir) { (Get-FileHash -LiteralPath (Join-Path $d "programs/$n") -Algorithm SHA256).Hash }
        if ($a -eq $b) { Write-Host "same bytes   $n  $b" } else { ++$otherBytes; Write-Host "other bytes  $n  $a -> $b" }
    }
    $lists = foreach ($d in $baseDir, $hereDir) { , (Get-Names (Join-Path $d 'objects')) }
    foreach ($d in Compare-Object $lists[0] $lists[1]) { ++$otherCode; Write-Host "OTHER OBJECTS  $($d.InputObject) $($d.SideIndicator)" }
    foreach ($o in $lists[0] | Where-Object { $_ -in $lists[1] -and $otherBytes }) {
        $said = @(& $python[0] @($python | Select-Object -Skip 1) (Join-Path $PSScriptRoot 'compare_objects.py') (Join-Path $baseDir "objects/$o") (Join-Path $hereDir "objects/$o"))
        if ($LASTEXITCODE -eq 0) { continue }
        if ($LASTEXITCODE -eq 3) { ++$moved } else { ++$otherCode }
        Write-Host "$(Split-Path -Leaf $o): $($said -join "`n")"
    }
    if ($otherCode -or ($otherBytes -and -not $linkedSame)) { Write-Host "Not the same program as $name."; exit 1 }
    if ($otherBytes -and -not $moved) { Write-Host "Other bytes than $name from the same object files: the link differs."; exit 1 }
} elseif ($different) { Write-Host "Not the same as $name; where the text differs, -Build tells whether the code is the same."; exit 1 }
if ($unread) {
    Write-Host "What was read is the same as in $name. Changed, and not read:"
    foreach ($f in $unread) { Write-Host "  $f$(if ($f -like '*CMakeLists.txt') { '  (the commands above are the same with the options used here)' })" }
    if (-not $Tests) { Write-Host '-Tests reads the test programs too.' }
    exit 4
}
if ($Build -and $otherBytes) { Write-Host "The same code and data as $name, in another order."; exit 3 }
Write-Host $(if ($Build) { "The same bytes as $name." } else { "The compiler reads the same text as in $name." })
exit 0
