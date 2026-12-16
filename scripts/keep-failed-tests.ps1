# After a failed ctest run: copies what the tests wrote (their logs, settings files and reports; no programs or images)
# and ctest's own log to artifacts/test-failures/<component>-<time>, because the next build empties the test folders.
#   . (Join-Path $PSScriptRoot 'keep-failed-tests.ps1')
#   $since = [DateTime]::UtcNow; ...ctest...; if it failed: Save-FailedTestLogs $component $build $folders $since $destination
# Only files written since -Since count. The newest 10 failures of a component are kept. Returns the folder. Never throws:
# the test failure itself must stay the error.
function Save-FailedTestLogs([string]$Component, [string]$Build, [string[]]$Folders, [DateTime]$Since, [string]$Destination) {
    try {
        $target = Join-Path $Destination ('{0}-{1}' -f $Component, (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
        New-Item -ItemType Directory -Path $target -Force | Out-Null
        foreach ($name in 'LastTest.log', 'LastTestsFailed.log') {
            $file = Join-Path $Build "Testing/Temporary/$name"
            if (Test-Path -LiteralPath $file) { Copy-Item -LiteralPath $file -Destination $target }
        }
        foreach ($folder in $Folders) {
            if (-not (Test-Path -LiteralPath $folder)) { continue }
            $full = (Get-Item -LiteralPath $folder).FullName
            foreach ($file in Get-ChildItem -LiteralPath $full -Recurse -File | Where-Object {
                    $_.Extension -in '.log', '.ini', '.tmp', '.json', '.txt' -and $_.LastWriteTimeUtc -ge $Since -and $_.Length -le 16MB }) {
                $copy = Join-Path $target (Join-Path (Split-Path -Leaf $full) $file.FullName.Substring($full.Length + 1))
                New-Item -ItemType Directory -Path (Split-Path -Parent $copy) -Force | Out-Null
                # One file in use must not lose the others.
                Copy-Item -LiteralPath $file.FullName -Destination $copy -ErrorAction SilentlyContinue
            }
        }
        Get-ChildItem -LiteralPath $Destination -Directory | Where-Object { $_.Name -match "^$([regex]::Escape($Component))-\d{8}-\d{6}-\d{3}$" } |
            Sort-Object Name -Descending | Select-Object -Skip 10 | Remove-Item -Recurse -Force -ErrorAction SilentlyContinue
        return $target
    } catch { Write-Warning "The failed tests' logs were not kept: $($_.Exception.Message)" }
}
