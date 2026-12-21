#Requires -Version 7
# Copies the live-test tooling again from its working copies under artifacts\ (git-ignored) into tools\live\ of this
# checkout, the same file set every time. Run-outputs, logs, .bak* files, images and run folders are never copied.
# Personal data is replaced in the COPY only (the originals are not touched), then scripts\check-personal-data.ps1
# -Paths checks every copied file; exit 1 if anything is left. Nothing is staged or committed.
#   pwsh -NoProfile -File tools\live\sync-from-artifacts.ps1 [-Artifacts <dir>]
# -Artifacts: the artifacts folder holding the working copies; default the main checkout's
# (E:\Storage\Code Projects\DCSControl\artifacts; DCSC_ARTIFACTS overrides it). A worktree has no artifacts of its own.
param([string]$Artifacts)
$ErrorActionPreference = 'Stop'
$live = $PSScriptRoot
$repo = (Resolve-Path (Join-Path $live '..\..')).Path
if (-not $Artifacts) { $Artifacts = $(if ($env:DCSC_ARTIFACTS) { $env:DCSC_ARTIFACTS } else { 'E:\Storage\Code Projects\DCSControl\artifacts' }) }
if (-not (Test-Path -LiteralPath $Artifacts)) { throw "artifacts folder not found: $Artifacts" }

$audit = Join-Path $Artifacts 'fable-audit-2026-12-07\live'
$fg = Join-Path $Artifacts 'motion-study\fg-diag'
$val = Join-Path $Artifacts 'validation-08\tools'

# [source folder, name patterns (-like), destination folder under tools\live]. Names with ".bak" or ".next" are always skipped.
$set = @(
    @($audit, @('*.py'), 'readers'),   # every reader, its helpers (early, b4-style modules) and tests (2026-12-13: was the block readers only)
    @((Join-Path $audit 'specs'), @('*.json'), 'readers\specs'),
    @($audit, @('candidate.ps1', 'fly-bg-*.ps1', 'STOP-DCS-BACKGROUND.cmd', 'test-queue.ps1', 'fly-bl-*.ps1', 'fly-r12-*.ps1', 'fly-r12l-*.ps1', 'fly-r12f-*.ps1', 'fly-r12g-*.ps1', 'fly-r12h-*.ps1', 'fly-backlog-*.ps1', 'fly-w18-*.ps1', 'fly-cand-*.ps1', 'fly-a2e-*.ps1', 'add-watchdog.ps1', 'check-i34-nomodule.ps1',
                'etwcap-sym.ps1', 'hangdump.ps1', 'run-session.ps1', 'verify-deployed.ps1', 'wpr-readout.ps1',
                'test-clickfly-passthrough.ps1', 'test-watchdog-action.ps1', 'test-watchdog-endon.ps1'), 'rig\flights'),
    @($audit, @('fly-r9-*.ps1', 'fly-r10-*.ps1', 'fly-r11-*.ps1', 'gen-a2v2.ps1', 'gen-factorial.ps1', 'gen-lrp*.ps1', 'gen-refly.ps1',
                'gen-smoke.ps1', 'gen-vbgate.ps1', 'gen-water.ps1', 'gen-block4.ps1', 'gen-block5.ps1', 'run-lrp*.ps1', 'run-refly.ps1',
                'run-vbgate*.ps1', 'run-block4.ps1', 'run-block5.ps1', 'preflight-cum2.ps1', 'test_preflight_cum2.ps1'), 'rig\flights\archive'),
    @($audit, @('gen-block*.ps1', 'run-block*.ps1', 'readout-block*.ps1', 'pc-free-backlog.ps1', 'a6-repeat.ps1', 'plan*.json', 'template.json'), 'rig\blocks'),
    @((Join-Path $audit 'block1'), @('*.json'), 'rig\blocks\block1'),
    @((Join-Path $audit 'block2'), @('*.json'), 'rig\blocks\block2'),
    @((Join-Path $audit 'block3'), @('*.json'), 'rig\blocks\block3'),
    @((Join-Path $audit 'night'), @('*.json'), 'rig\blocks\night'),
    @($fg, @('go-fgdiag*.ps1'), 'rig'),
    @((Join-Path $fg 'tools'), @('run-scenario-fgdiag*.ps1', 'swap-next.ps1', 'vramguard.ps1', 'make_runner.py', 'background*.ps1'), 'rig'),
    @($val, @('backup.ps1', 'prep.ps1', 'finish.ps1', 'deploy-hashes.ps1'), 'validation')
)

# Personal data in the copies: [regex, replacement]. The user's temp folder becomes $env:TEMP.
$scrub = @(
    , @("'[A-Za-z]:\\Users\\[^\\']+\\AppData\\Local\\Temp\\([^']*)'", '(Join-Path $env:TEMP ''$1'')')
)

$copied = [Collections.Generic.List[string]]::new()
foreach ($entry in $set) {
    $src, $patterns, $dst = $entry
    if (-not (Test-Path -LiteralPath $src)) { Write-Warning "missing source folder: $src"; continue }
    $to = Join-Path $live $dst
    New-Item -ItemType Directory -Force -Path $to | Out-Null
    $files = Get-ChildItem -LiteralPath $src -File | Where-Object {
        $n = $_.Name; ($n -notmatch '\.(bak|next)') -and @($patterns | Where-Object { $n -like $_ }).Count
    }
    foreach ($f in $files) {
        $out = Join-Path $to $f.Name
        $text = [IO.File]::ReadAllText($f.FullName)
        $new = $text
        foreach ($rule in $scrub) { $new = [regex]::Replace($new, $rule[0], $rule[1]) }
        if ($new -ne $text) {
            [IO.File]::WriteAllText($out, $new, [Text.UTF8Encoding]::new($false)); Write-Host "scrubbed: $dst\$($f.Name)"
            (Get-Item -LiteralPath $out).LastWriteTime = $f.LastWriteTime
        } else { Copy-Item -LiteralPath $f.FullName -Destination $out -Force }
        $copied.Add($out)
    }
}
Write-Host "$($copied.Count) file(s) copied into $live"
# In-process: pwsh -File would bind only the first path of the array.
& (Join-Path $repo 'scripts\check-personal-data.ps1') -Paths $copied.ToArray()
if ($LASTEXITCODE -ne 0) { Write-Host 'Personal data left in the copies: add a rule to $scrub, do not commit.'; exit 1 }
exit 0
