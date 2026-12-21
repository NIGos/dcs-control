#Requires -Version 7
# background-run.ps1 (2026-12-16): the first process on the rig's own desktop (background.ps1, Start-OnOwnDesktop). Everything it starts stays on that desktop.
param([Parameter(Mandatory)][string]$Job)
$j = Get-Content -LiteralPath $Job -Raw | ConvertFrom-Json; $code = -1
try { & pwsh @($j.argv) *>&1 | ForEach-Object { [IO.File]::AppendAllText($j.log, "$_`n") }; $code = $LASTEXITCODE } catch { [IO.File]::AppendAllText($j.log, "background: $_`n") }
finally { [IO.File]::WriteAllText($j.exit, "$code") }
exit $code
