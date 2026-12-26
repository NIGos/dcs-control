#Requires -Version 7
# scripts/cheeky-source.ps1 from a fresh checkout of the pinned Cheeky gives, byte for byte, what external/cheeky holds; a
# second run writes nothing; a checkout at another commit or with a file edited by hand stops it. external/cheeky is only read.
# Skipped, and said so, where external/cheeky is not there or not made from the sources of today; the preflight refuses both.
$ErrorActionPreference = 'Stop'
$failed = 0
function Check([string]$Name, [bool]$Ok, [string]$Detail) { if ($Ok) { Write-Host "ok   $Name" } else { Write-Host "FAIL $Name$(if ($Detail) { ": $Detail" })"; $script:failed++ } }
. (Join-Path $PSScriptRoot 'layer-source.ps1')
$layer = Get-CheekyLayer; $built = $layer.Checkout
if (-not (Test-Path -LiteralPath (Join-Path $built '.git'))) { Write-Host 'SKIP Cheeky''s sources: no external/cheeky here (scripts/fetch-integrations.ps1)'; exit 0 }
$drift = @(Get-LayerSourceDrift $layer)
if ($drift.Count) { Write-Host "SKIP Cheeky's sources: external/cheeky is not made from the sources of today, run scripts/cheeky-source.ps1 ($($drift[0]))"; exit 0 }
$scratch = Join-Path ([IO.Path]::GetTempPath()) "cheeky-source-$([guid]::NewGuid().ToString('N'))"
$fresh = Join-Path $scratch 'cheeky'
function Invoke-Script { $said = & pwsh -NoProfile -File (Join-Path $PSScriptRoot 'cheeky-source.ps1') -Checkout $fresh 2>&1 | Out-String; [pscustomobject]@{ Exit = $LASTEXITCODE; Said = $said } }
# Every file git knows or would add (ignored build output left out), with its bytes.
function Get-Tree([string]$Root) {
    $tree = @{}
    foreach ($path in & git -C $Root -c core.quotepath=false ls-files --cached --others --exclude-standard) { $file = Join-Path $Root $path; $tree[$path] = if (Test-Path -LiteralPath $file) { (Get-FileHash -LiteralPath $file).Hash } else { 'missing' } }
    return $tree
}
try {
    # A local clone that shares external/cheeky's objects: nothing is fetched.
    & git clone --quiet --no-checkout --shared $built $fresh; & git -C $fresh -c advice.detachedHead=false checkout --quiet "$(& git -C $built rev-parse HEAD)"
    if ($LASTEXITCODE -ne 0) { throw 'no fresh checkout of the pinned Cheeky' }
    $first = Invoke-Script
    Check 'a fresh checkout: done' ($first.Exit -eq 0) $first.Said
    $ours = Get-Tree $fresh; $theirs = Get-Tree $built
    $differ = @(@($ours.Keys) + @($theirs.Keys) | Sort-Object -Unique | Where-Object { $ours[$_] -ne $theirs[$_] })
    Check "the same $($ours.Count) files as in external/cheeky" ($ours.Count -gt 0 -and -not $differ.Count) ($differ -join ', ')
    $newest = { (Get-ChildItem -LiteralPath $fresh -Recurse -File | Measure-Object LastWriteTimeUtc -Maximum).Maximum }
    $before = & $newest; Start-Sleep -Milliseconds 30
    $second = Invoke-Script
    Check 'a second run writes nothing' ($second.Exit -eq 0 -and (& $newest) -eq $before) $second.Said
    # An edit by hand of a file of ours that upstream does not have, the kind git's diff does not show.
    $edited = Join-Path $fresh 'src/dcs_log_roll.hpp'; Add-Content -LiteralPath $edited -Value '// by hand'
    $byHand = Invoke-Script
    Check 'an edit by hand stops it and stays' ($byHand.Exit -eq 1 -and $byHand.Said.Contains('src/dcs_log_roll.hpp') -and (Get-Content -LiteralPath $edited -Raw).Contains('// by hand')) $byHand.Said
    & git -C $fresh -c user.name=test -c user.email=test@example.invalid -c commit.gpgsign=false -c core.hooksPath= commit --quiet --allow-empty -m 'another commit'
    $other = Invoke-Script
    Check 'another commit stops it' ($other.Exit -eq 1 -and $other.Said.Contains('pinned')) $other.Said
} finally {
    # Git writes its objects read-only.
    if (Test-Path -LiteralPath $scratch) { Get-ChildItem -LiteralPath $scratch -Recurse -File -Force | ForEach-Object { $_.IsReadOnly = $false }; Remove-Item -LiteralPath $scratch -Recurse -Force }
}
if ($failed) { Write-Host "Cheeky's sources: $failed check(s) failed"; exit 1 }
Write-Host 'Cheeky''s sources: all checks passed'
