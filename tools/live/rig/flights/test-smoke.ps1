#Requires -Version 7
# test-smoke.ps1 (2026-12-15): fly-r12-smoke.ps1 from its start to the word it leaves for the queue, with planted logs in place of the rig and DCS.
# Uses the live folder's template and start keys (read only).   pwsh -NoProfile -File test-smoke.ps1
$ErrorActionPreference = 'Stop'
$script:fails = 0
function Check([bool]$Ok, [string]$What, $Detail = '') { if ($Ok) { "PASS $What" } else { $script:fails++; "FAIL $What | $Detail" } }
$readers = @((Join-Path $PSScriptRoot '..\..\readers'), $PSScriptRoot | Where-Object { Test-Path -LiteralPath (Join-Path $_ 'readout_keysmoke.py') })[0]   # the repo, or the live folder where all lie together
$from = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\live'
$tmp = Join-Path ([IO.Path]::GetTempPath()) "smoke-$PID"; $live = Join-Path $tmp 'live'; $pkg = Join-Path $tmp 'pkg'
New-Item -ItemType Directory -Force (Join-Path $live 'block5'), (Join-Path $pkg 'files\components\dcsqvcull') | Out-Null
try {
  Copy-Item (Join-Path $readers '*.py') $live; Copy-Item (Join-Path $readers 'specs') $live -Recurse
  Copy-Item (Join-Path $PSScriptRoot 'fly-r12-smoke.ps1'), (Join-Path $PSScriptRoot 'candidate.ps1'), (Join-Path $PSScriptRoot 'mix.ps1') $live
  Copy-Item (Join-Path $from 'template.json') $live; Copy-Item (Join-Path $from 'block5\cum_heavy.json') (Join-Path $live 'block5')
  @{ commit = 'aaaa1111' } | ConvertTo-Json | Set-Content (Join-Path $pkg 'release-manifest.json'); Set-Content (Join-Path $pkg 'files\DcsVr.Cli.exe') 'x'
  $text = 'compute cull: observer on|terrain prefetch: on=|terrain hold: on, measure only, same frame, six slots|payload lean: PayloadLean=|tree cull: observer on|terrain scope: on, measure only|own census: on, measure only'
  $pay = Join-Path $pkg 'files\components\dcsqvcull\DcsQvCullPayload.dll'; Set-Content $pay $text
  Copy-Item (Join-Path $PSScriptRoot 'fly-r12-lib.ps1') (Join-Path $live 'lib-real.ps1')
  # the library with the machine checks off and a planted round in place of the rig
  @'
. (Join-Path $PSScriptRoot 'lib-real.ps1')
function Test-Machine { }
function Invoke-Flight([string]$Item, [string]$Cli, [string]$Pl, [string]$Out, [string[]]$ReaderArgs, [string]$VerdictJson, [switch]$DryRun) {
  if ($env:SMOKE_PLANT -eq 'none') { return 3 }
  $env:DCSC_EXIT_SYSTEM = '0'
  $round = & py -3 -I -c "import sys; sys.path.insert(0, sys.argv[1]); import test_readout_keysmoke as t; print(t.start(eval(sys.argv[2])))" $Live $env:SMOKE_PLANT
  & py -3 -I @($ReaderArgs | ForEach-Object { $_.Replace('@@ROUND@@', $round) }) | Out-Host
  $rr = $LASTEXITCODE
  $scn = Get-Content -LiteralPath ([string](Get-Content -LiteralPath $Pl -Raw | ConvertFrom-Json).items[0].scenario) -Raw | ConvertFrom-Json
  Write-Last (Join-Path $Live "$Item\last-$Item.json") $Item $round ([string](Get-Content -LiteralPath (Join-Path $round $VerdictJson) -Raw | ConvertFrom-Json).verdict) (Split-Path (Split-Path $Cli)) ([string]$scn.profileOverrides.engineDevPayloadPath)
  $rr
}
'@ | Set-Content (Join-Path $live 'fly-r12-lib.ps1')
  . (Join-Path $PSScriptRoot 'candidate.ps1')
  $cand = Get-Candidate $pkg
  function Invoke-Smoke([string]$Plant, [string[]]$More = @()) {
    $env:SMOKE_PLANT = $Plant; Remove-Item -LiteralPath (Get-SmokeFile $live) -ErrorAction SilentlyContinue
    $script:say = & pwsh -NoProfile -NonInteractive -File (Join-Path $live 'fly-r12-smoke.ps1') -Trial $pkg -Commit aaaa @More *>&1 | Out-String
    $rc = $LASTEXITCODE; $f = Get-SmokeFile $live
    "$rc $(@($(if (Test-Path $f) { Get-Content $f | ConvertFrom-Json }) | ForEach-Object { "$($_.key)=$($_.verdict)$(if ($_.payload -ne $cand.payload) { '?' })" }) -join ' ')"
  }
  $r = Invoke-Smoke '{}'; Check ($r -eq '0 thold=WORKS tcull=WORKS ccull=WORKS scope=WORKS') 'the four default keys, with the flown payload''s hash' "$r $say"
  $sc = Get-ChildItem $live -Directory -Filter 'filled-keysmoke-*' | Select-Object -First 1 | ForEach-Object { Get-Content (Join-Path $_ 'keysmoke.json') -Raw | ConvertFrom-Json }
  $on = @{}; $most = 0; $seq = @()
  foreach ($x in $sc.arms[0].schedule) {
    if ($x.do -ne 'engineini') { continue }
    foreach ($p in $x.set.PSObject.Properties) { if ($p.Name -ne 'Block') { $n = "$($x.section)/$($p.Name)"; if ($p.Value -ne '0') { $on[$n] = 1; $seq += $n } else { $on.Remove($n) } } }
    $most = [Math]::Max($most, @($on.Keys | Where-Object { $_ -notmatch 'SpanSec|ItemsScope' }).Count)
  }
  Check ($most -eq 1 -and $on.Count -eq 0) 'never two at once, all off at the end' "$most $($on.Keys)"
  Check ($say -match 'under ten minutes' -and $say -notmatch 'WARN +under ten') 'five keys in under ten minutes' ($say -split "`n" -match 'ten minutes')
  $r = Invoke-Smoke "{'thold': lambda ls: ls[:-1]}"; Check ($r -eq '1 thold=FAULT tcull=WORKS ccull=WORKS scope=WORKS') 'a hook that stays' "$r $say"
  $r = Invoke-Smoke '{}' @('-Keys', 'all'); Check ($r -eq '0 ccull=WORKS tprefetch=WORKS thold=WORKS plean=WORKS tcull=WORKS scope=WORKS') 'all six of the ramp' "$r $say"
  $r = Invoke-Smoke "{'own': lambda ls: ls[:1]}" @('-Part', 'census'); Check ($r -eq '1 own=DOES NOT READ') 'the census, refused by the payload' "$r $say"
  $r = Invoke-Smoke '{}' @('-Part', 'census'); Check ($r -eq '0 own=WORKS' -and $say -match 'OK +under ten') 'the census in under ten minutes' "$r $say"
  $r = Invoke-Smoke '{}' @('-Keys', 'own'); Check ($r -eq '1 ') 'the census does not fly on the ramp' "$r $say"
  $r = Invoke-Smoke 'none'; Check ($r -eq '3 ') 'no round: no word' "$r $say"
  $r = Invoke-Smoke '{}' @('-Keys', 'nonsense'); Check ($r -eq '1 ') 'an unknown key flies nothing' "$r $say"
  Set-Content $pay ($text -replace 'tree cull', 'x'); $cand = Get-Candidate $pkg
  $r = Invoke-Smoke '{}' @('-Keys', 'tcull'); Check ($r -eq '2 ') 'a package without the key flies nothing' "$r $say"
} finally { $env:SMOKE_PLANT = $null; Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue }
"$script:fails failed"
exit $(if ($script:fails) { 1 } else { 0 })
