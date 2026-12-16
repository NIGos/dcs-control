#Requires -Version 7
# Tests scripts/keep-failed-tests.ps1 in a temporary folder.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'keep-failed-tests.ps1')
$bad = 0
function Check([bool]$Ok, [string]$What) { if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:bad++ } }
$base = Join-Path ([IO.Path]::GetTempPath()) "dcsc-keep-failed-$PID"
try {
    $build = Join-Path $base 'build'; $data = Join-Path $build 'data'; $kept = Join-Path $base 'kept'
    New-Item -ItemType Directory -Path (Join-Path $build 'Testing/Temporary'), (Join-Path $data '1-2'), (Join-Path $data 'old') -Force | Out-Null
    Set-Content (Join-Path $build 'Testing/Temporary/LastTest.log') 'output'
    foreach ($name in '1-2/run.log', '1-2/run.ini', '1-2/run.ini.tmp', '1-2/copy.dll', 'old/run.log') { Set-Content (Join-Path $data $name) $name }
    (Get-Item (Join-Path $data 'old/run.log')).LastWriteTimeUtc = [DateTime]::UtcNow.AddHours(-2)
    $since = [DateTime]::UtcNow.AddMinutes(-5)
    $folder = Save-FailedTestLogs 'cheeky' $build @($data, (Join-Path $base 'missing')) $since $kept
    Check (Test-Path (Join-Path $folder 'LastTest.log')) "ctest's own log is kept"
    Check ((Get-Content (Join-Path $folder 'data/1-2/run.log')) -eq '1-2/run.log') "the test's log is kept in its own folder"
    Check ((Test-Path (Join-Path $folder 'data/1-2/run.ini')) -and (Test-Path (Join-Path $folder 'data/1-2/run.ini.tmp'))) 'settings files are kept'
    Check (-not (Test-Path (Join-Path $folder 'data/1-2/copy.dll'))) 'programs are not copied'
    Check (-not (Test-Path (Join-Path $folder 'data/old'))) 'files of an earlier run are not copied'
    foreach ($n in 10..21) { New-Item -ItemType Directory -Path (Join-Path $kept "cheeky-202601$n-000000-000") | Out-Null }
    New-Item -ItemType Directory -Path (Join-Path $kept 'ofxr-core-20260101-000000-000') | Out-Null
    $folder = Save-FailedTestLogs 'cheeky' $build @($data) $since $kept
    Check (@(Get-ChildItem $kept -Directory -Filter 'cheeky-*').Count -eq 10 -and (Test-Path $folder)) 'the newest ten are kept'
    Check (Test-Path (Join-Path $kept 'ofxr-core-20260101-000000-000')) "another component's are left alone"
    Set-Content (Join-Path $base 'file') 'x'
    Check ($null -eq (Save-FailedTestLogs 'cheeky' $build @($data) $since (Join-Path $base 'file/below') 3>$null)) 'a copy that cannot be made is a warning, not an error'
} finally { Remove-Item -LiteralPath $base -Recurse -Force -ErrorAction SilentlyContinue }
if ($bad) { exit 1 }
exit 0
