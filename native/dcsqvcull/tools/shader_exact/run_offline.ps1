#Requires -Version 7
# The offline proof for [ShaderExact]: every captured shader the rewriter accepts is run stock against rewritten on
# WARP and on the PC's GPU, then the negative controls (a rewrite broken on purpose must be seen).
#   run_offline.ps1 -Shaders <folder of .dxbc> -Out <folder> [-Cases 60] [-Seed 1]
param(
    [Parameter(Mandatory)][string]$Shaders,
    [Parameter(Mandatory)][string]$Out,
    [int]$Cases = 60,
    [int]$Seed = 1,
    [int]$Want = 7,
    [string]$Rules = (Join-Path $PSScriptRoot 'rules\buildings.txt')
)
$ErrorActionPreference = 'Stop'
& (Join-Path $PSScriptRoot 'build.ps1') -Out (Join-Path $Out 'build')
$exe = Join-Path $Out 'build\sx_equiv.exe'
$scan = Join-Path $Out 'scan'
if (Test-Path $scan) { Remove-Item $scan -Recurse -Force }
& $exe scan $Shaders $scan $Want | Tee-Object (Join-Path $Out 'scan.log')
$csv = Join-Path $Out 'equiv.csv'
$ctl = Join-Path $Out 'controls.csv'
Remove-Item $csv, $ctl -ErrorAction SilentlyContinue
& $exe run $Shaders $Rules -dev both -cases $Cases -seed $Seed -want $Want -csv $csv | Out-File (Join-Path $Out 'equiv.log')
$equivExit = $LASTEXITCODE
foreach ($m in 1, 2, 3) {
    & $exe run $Shaders $Rules -dev hw -cases 10 -seed $Seed -want $Want -mutate $m -csv $ctl | Out-File (Join-Path $Out "controls-$m.log")
}
$rows = Import-Csv $csv
$bad = @($rows | Where-Object result -ne 'identical')
$c = Import-Csv $ctl
foreach ($d in 'warp', 'hw') {
    $r = @($rows | Where-Object device -eq $d)
    "equivalence {0}: {1} shaders, {2} cases, {3} items, {4} words compared; {5} shaders not identical ({6} items); NaN-for-NaN only: {7} items in {8} shaders" -f $d,
        $r.Count, ($r | Measure-Object cases -Sum).Sum, ($r | Measure-Object items -Sum).Sum, ($r | Measure-Object words -Sum).Sum,
        @($r | Where-Object result -ne 'identical').Count, ($r | Measure-Object diff_items -Sum).Sum,
        ($r | Measure-Object nan_for_nan_items -Sum).Sum, @($r | Where-Object { [int64]$_.nan_for_nan_items -gt 0 }).Count
}
foreach ($m in 1, 2, 3) {
    $r = @($c | Where-Object mutation -eq $m)
    "control {0}: {1} shaders, {2} detected, {3} missed" -f $m, $r.Count, @($r | Where-Object result -eq 'control-detected').Count,
        @($r | Where-Object result -eq 'control-missed').Count
}
if ($equivExit -ne 0 -or $bad.Count) { $bad | ForEach-Object { '{0} {1} {2} {3}: {4}' -f $_.id, $_.stage, $_.device, $_.result, $_.first_difference }; exit 1 }
