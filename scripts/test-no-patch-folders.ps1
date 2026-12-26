#Requires -Version 7
# OFXR, Quad Views and Cheeky are whole files in native\<layer>\source (docs/DEVELOPING.md, "The three patched layers"). Until
# 2026-12-25 they were patches\ofxr*, patches\quadviews and patches\cheeky. Nothing reads those folders any more, but merging an
# older branch brings one back without a conflict when it adds a patch, and that change would be in no build. This fails then.
param([string]$Root = (Split-Path -Parent $PSScriptRoot))
$ErrorActionPreference = 'Stop'
$files = @(& git -C $Root ls-files --cached --others --exclude-standard -- 'patches/ofxr*' 'patches/quadviews' 'patches/cheeky')
if ($LASTEXITCODE -ne 0) { Write-Host "FAIL git ls-files in $Root"; exit 1 }
foreach ($folder in $files | Group-Object { ($_ -split '/')[0..1] -join '/' }) {
    Write-Host "FAIL $($folder.Name) is back ($($folder.Count) files, $($folder.Group[-1])): bring the change into native\<layer>\source (native/ofxr/HISTORY.md says how), then remove the folder"
}
if ($files.Count) { exit 1 }
Write-Host 'ok   no patch folder: the layers'' changes are in native\<layer>\source'
exit 0
