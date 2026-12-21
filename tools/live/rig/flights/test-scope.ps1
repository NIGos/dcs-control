#Requires -Version 7
# test-scope.ps1 (2026-12-16): fly-r12-scope.ps1 from its start to the verdict, with the round its own plan would give in place of the rig and DCS, and planted faults.
# Uses the live folder's template and start keys (read only).   pwsh -NoProfile -File test-scope.ps1
$ErrorActionPreference = 'Stop'
$script:fails = 0
function Check([bool]$Ok, [string]$What, $Detail = '') { if ($Ok) { "PASS $What" } else { $script:fails++; "FAIL $What | $Detail" } }
$readers = @((Join-Path $PSScriptRoot '..\..\readers'), $PSScriptRoot | Where-Object { Test-Path -LiteralPath (Join-Path $_ 'readout_scope.py') })[0]   # the repo, or the live folder where all lie together
$from = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\live'
$tmp = Join-Path ([IO.Path]::GetTempPath()) "scope-$PID"; $live = Join-Path $tmp 'live'; $pkg = Join-Path $tmp 'pkg'
New-Item -ItemType Directory -Force (Join-Path $live 'block5'), (Join-Path $pkg 'files\components\dcsqvcull') | Out-Null
try {
  Copy-Item (Join-Path $readers '*.py') $live
  foreach ($f in 'fly-r12-scope.ps1', 'candidate.ps1', 'mix.ps1') { Copy-Item (Join-Path $PSScriptRoot $f) $live }
  Copy-Item (Join-Path $from 'template.json') $live; Copy-Item (Join-Path $from 'block5\cum_heavy.json') (Join-Path $live 'block5')
  @{ commit = 'aaaa1111' } | ConvertTo-Json | Set-Content (Join-Path $pkg 'release-manifest.json'); Set-Content (Join-Path $pkg 'files\DcsVr.Cli.exe') 'x'
  $text = 'terrain scope: on, measure only| blank=%llu breaks=%llu over=%llu|shader catalog: on ('
  $pay = Join-Path $pkg 'files\components\dcsqvcull\DcsQvCullPayload.dll'; Set-Content $pay $text
  Copy-Item (Join-Path $PSScriptRoot 'fly-r12-lib.ps1') (Join-Path $live 'lib-real.ps1')
  @'
. (Join-Path $PSScriptRoot 'lib-real.ps1')
$FgDiag = $env:TEST_FG
function Test-Machine { }
function Invoke-Flight([string]$Item, [string]$Cli, [string]$Pl, [string]$Out, [string[]]$ReaderArgs, [string]$VerdictJson, [switch]$DryRun) {
  $env:DCSC_EXIT_SYSTEM = '0'
  $scn = [string](Get-Content -LiteralPath $Pl -Raw | ConvertFrom-Json).items[0].scenario
  $round = & py -3 -I -c "import sys; sys.path.insert(0, sys.argv[1]); import test_readout_scope as t; print(t.from_plan(sys.argv[2], eval(sys.argv[3], vars(t))))" $Live $scn $env:SCOPE_PLANT
  & py -3 -I @($ReaderArgs | ForEach-Object { $_.Replace('@@ROUND@@', $round) }) | Out-Host
  $rr = $LASTEXITCODE
  Write-Host "VERDICT-JSON $((Get-Content -LiteralPath (Join-Path $round $VerdictJson) -Raw | ConvertFrom-Json).verdict)"
  $rr
}
'@ | Set-Content (Join-Path $live 'fly-r12-lib.ps1')
  # the rig of the same place: the repo's, or the live one
  $rig = @((Join-Path $PSScriptRoot '..'), 'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\tools' | Where-Object { Test-Path (Join-Path $_ 'run-scenario-fgdiag.ps1') })[0]
  $env:TEST_FG = Join-Path $tmp 'fg'; New-Item -ItemType Directory -Force "$env:TEST_FG\tools" | Out-Null; Copy-Item "$rig\run-scenario-fgdiag.ps1" "$env:TEST_FG\tools"; Set-Content "$env:TEST_FG\go-fgdiag.ps1" ''
  . (Join-Path $PSScriptRoot 'candidate.ps1'); . (Join-Path $PSScriptRoot 'mix.ps1')
  function Invoke-Scope([string]$Plant = 'None', [string[]]$More = @()) {
    $env:SCOPE_PLANT = $Plant
    $script:say = & pwsh -NoProfile -NonInteractive -File (Join-Path $live 'fly-r12-scope.ps1') -Trial $pkg -Commit aaaa @More *>&1 | Out-String
    "$LASTEXITCODE $($(if ($script:say -match 'VERDICT-JSON (.*)') { $Matches[1].Trim() }))"
  }
  $r = Invoke-Scope; Check ($r -eq '2 ' -and $say -match 'FAIL\s+smoke flight, scope: scope has no smoke flight') 'no smoke flight: it does not fly' "$r $say"
  Add-Smoke $live 'scope' 'WORKS' 'another payload' 'r0'
  $r = Invoke-Scope; Check ($r -eq '2 ') 'the smoke flight of another payload does not count' "$r $say"
  Add-Smoke $live 'scope' 'DOES NOT READ' (Get-Candidate $pkg).payload 'r1'
  $r = Invoke-Scope; Check ($r -eq '2 ' -and $say -match "'DOES NOT READ'") 'a smoke flight that did not read' "$r $say"
  $r = Invoke-Scope 'None' @('-PreflightOnly'); Check ($r -eq '0 ' -and $say -match 'WARN\s+smoke flight, scope') 'the pre-flight alone only warns' "$r $say"
  Add-Smoke $live 'scope' 'WORKS' (Get-Candidate $pkg).payload 'r2'
  $r = Invoke-Scope
  Check ($r -match '^0 REPORT: empty DESIGN THE SMALL PROOF, trees OWN CLASS, order c0 WORTH' -and $r -match 'shaders NO ANSWER' -and ([regex]::Matches($say, '(?m)^BLOCK .*windows, empty')).Count -eq 4) 'the plan as written gives four valid blocks and every verdict' "$r $say"
  Check ($say -match 'pre-flight: FAIL 0, WARN 0') 'a clean pre-flight' $say

  $dir = Get-ChildItem $live -Directory -Filter 'filled-scope-*' | Where-Object Name -notmatch 'pre$' | Sort-Object CreationTime | Select-Object -Last 1
  $sc = Get-Content (Join-Path $dir.FullName 'scope.json') -Raw | ConvertFrom-Json
  $seq = @($sc.arms[0].schedule | Where-Object { $_.do -eq 'mark' -and $_.label -like 'scope *' } | ForEach-Object label) -join ','
  Check ($seq -eq 'scope in 1 on,scope in 1 off,scope out 1 on,scope out 1 off,scope in 2 on,scope in 2 off,scope out 2 on,scope out 2 off') 'in, out, in, out' $seq
  Check ($sc.keepDcsFront -eq $true -and $sc.profileOverrides.frameGen -eq 'Off' -and $sc.profileOverrides.neuralRendering -eq $false -and $sc.arms[0].profileOverrides.frameGen -eq 'Off') 'DCS kept in front, frame generation and DLSS 5 off' ($sc.profileOverrides | ConvertTo-Json)
  Check ($sc.engineIniPre.D3D.TreesByLimit -eq '0' -and $sc.engineIniPre.Diag.ShaderCatalog -eq '1' -and $sc.engineIniPre.Diag.ShaderCatalogDir -eq (Join-Path $dir.FullName 'shaders')) 'TreesByLimit 0, the catalog on from the start in a folder of its own' ($sc.engineIniPre | ConvertTo-Json -Depth 5)
  $k = @{}; foreach ($x in $sc.arms[0].schedule) { if ($x.do -eq 'engineini') { foreach ($p in $x.set.PSObject.Properties) { $k[$p.Name] = $p.Value } } }
  Check ($k.TerrainItems -eq '0' -and -not $k.ContainsKey('TerrainUpdateCount') -and $k.TerrainItemsScope -eq '0' -and $k.BillboardVbSpread -eq $sc.engineIniPre.D3D.BillboardVbSpread) 'at the end the counters are off and the tree hook is back' ($k | ConvertTo-Json)
  Check (-not (Test-Mix $sc).Count) 'one census at a time' (Test-Mix $sc)

  $r = Invoke-Scope 'lambda ev: sub("hook=out", "hook=in")(ev)'; Check ($r -match '^0 REPORT: empty NO ANSWER, trees NO ANSWER') 'a tree hook that never left' "$r $say"
  $r = Invoke-Scope 'lambda ev: []'; Check ($r -match '^0 NO DATA') 'counters that never spoke' "$r $say"
  $r = Invoke-Scope 'lambda ev: ev + [(100, "terrain items: EXCEPTION 0xc0000005")]'; Check ($r -match '^0 INVALID') 'an exception' "$r $say"
  $r = Invoke-Scope 'None' @('-CensusRun', (Join-Path $tmp 'nowhere')); Check ($r -eq '2 ' -and $say -match 'FAIL\s+the census round') 'a census round that is not there' "$r $say"
  Set-Content $pay ($text -replace ' over=%llu', ''); Add-Smoke $live 'scope' 'WORKS' (Get-Candidate $pkg).payload 'r3'
  $r = Invoke-Scope; Check ($r -eq '2 ' -and $say -match 'FAIL\s+payload holds the fixes') 'a package from before the fixes' "$r $say"
} finally { $env:SCOPE_PLANT = $null; Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue }
"$script:fails failed"
exit $(if ($script:fails) { 1 } else { 0 })
