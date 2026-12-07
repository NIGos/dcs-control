#Requires -Version 7
# The gate msvc.cmd runs before every `ctest` it starts (scripts/quiet-lock.ps1 has the rules):
#   - waits while someone else holds the quiet lock (DCSC_LOCK_OWNER says who the caller is);
#   - refuses a timing or pacing run while the pilot uses the PC (pilot-busy.flag): ctest with a label bench, alone or
#     pacing (-L), or with a *_PERF=1 / *_BENCH=1 switch in the environment (QV_BBOX_PERF=1, QV_GAP_W2_PERF=1, ...).
# Exit 0 = go, 3 = refused (pilot busy), 4 = the lock was not released in time.
#   pwsh -NoProfile -File scripts\quiet-lock-gate.ps1 <ctest arguments...>
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'quiet-lock.ps1')

# $true when these ctest arguments and this environment ask for a timing run.
function Test-TimingCtest([string[]]$Arguments) {
    for ($i = 0; $i -lt $Arguments.Count; $i++) {
        $a = $Arguments[$i]
        $label = $null
        if ($a -in '-L', '--label-regex') { if ($i + 1 -lt $Arguments.Count) { $label = $Arguments[$i + 1] } }
        elseif ($a -like '--label-regex=*') { $label = $a.Substring(14) }
        if ($label -and $label.Trim('"') -match '(?i)bench|alone|pacing') { return $true }
    }
    foreach ($e in Get-ChildItem env:) {
        if ($e.Name -match '(?i)_(PERF|BENCH)$' -and $e.Value -and $e.Value -ne '0') { return $true }
    }
    return $false
}

# The gate's verdict for one ctest run: 0 = go, 3 = refused (pilot busy), 4 = the lock was not released in time.
# Scripts that start ctest themselves (build-upstream.ps1, which cannot go through msvc.cmd) dot-source this file and
# call it right before each ctest, so every run waits, not only the build start.
function Get-CtestGateCode([string[]]$CtestArguments) {
    $what = 'ctest ' + (($CtestArguments | Select-Object -First 6) -join ' ')
    if (Test-TimingCtest @($CtestArguments)) {
        try { if (-not (Test-TimingAllowed $what)) { return 3 } } catch { Write-Host $_.Exception.Message; return 4 }
    } else {
        try { [void](Wait-QuietLock -What $what) } catch { Write-Host $_.Exception.Message; return 4 }
    }
    return 0
}

if ($MyInvocation.InvocationName -eq '.') { return }   # dot-sourced: functions only
exit (Get-CtestGateCode @($args))
