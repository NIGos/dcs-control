#Requires -Version 7
# test-emptyitems.ps1 (2026-12-16): fly-r12-emptyitems.ps1 from its start to the verdict, with the recordings its own plan would leave in place of the rig and DCS, and planted
# faults. Uses the live folder's template and start keys (read only).   pwsh -NoProfile -File test-emptyitems.ps1
$ErrorActionPreference = 'Stop'
$script:fails = 0
function Check([bool]$Ok, [string]$What, $Detail = '') { if ($Ok) { "PASS $What" } else { $script:fails++; "FAIL $What | $Detail" } }
$readers = @((Join-Path $PSScriptRoot '..\..\readers'), $PSScriptRoot | Where-Object { Test-Path -LiteralPath (Join-Path $_ 'readout_emptyitems.py') })[0]
$from = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\live'
$tmp = Join-Path ([IO.Path]::GetTempPath()) "emptyitems-$PID"; $live = Join-Path $tmp 'live'; $pkg = Join-Path $tmp 'pkg'
New-Item -ItemType Directory -Force (Join-Path $live 'block5'), (Join-Path $pkg 'files\components\dcsqvcull') | Out-Null
try {
  Copy-Item (Join-Path $readers '*.py') $live
  foreach ($f in 'fly-r12-emptyitems.ps1', 'candidate.ps1', 'mix.ps1') { Copy-Item (Join-Path $PSScriptRoot $f) $live }
  Copy-Item (Join-Path $from 'template.json') $live; Copy-Item (Join-Path $from 'block5\cum_heavy.json') (Join-Path $live 'block5')
  @{ commit = 'aaaa1111' } | ConvertTo-Json | Set-Content (Join-Path $pkg 'release-manifest.json'); Set-Content (Join-Path $pkg 'files\DcsVr.Cli.exe') 'x'
  $pay = Join-Path $pkg 'files\components\dcsqvcull\DcsQvCullPayload.dll'; Set-Content $pay 'empty items count: on, measure only'
  $counter = Join-Path $tmp 'EmptyItemsCount.exe'; Set-Content $counter 'x'
  $own = Join-Path $tmp 'own.dll'; $build = 'abcdef0123456789abcdef0123456789abcdef01'; Set-Content $own 'empty items count: on, measure only build=abcdef0123'
  Copy-Item (Join-Path $PSScriptRoot 'fly-r12-lib.ps1') (Join-Path $live 'lib-real.ps1')
  @'
. (Join-Path $PSScriptRoot 'lib-real.ps1')
function Test-Machine { }
function Invoke-Flight([string]$Item, [string]$Cli, [string]$Pl, [string]$Out, [string[]]$ReaderArgs, [string]$VerdictJson, [switch]$DryRun) {
  $env:DCSC_EXIT_SYSTEM = '0'
  $scn = [string](Get-Content -LiteralPath $Pl -Raw | ConvertFrom-Json).items[0].scenario
  $round = & py -3 -I -c "import sys; sys.path.insert(0, sys.argv[1]); import test_readout_emptyitems as t; print(t.from_plan(sys.argv[2], float(sys.argv[3])))" $Live $scn $env:EMPTY_SHARE
  $a = @($ReaderArgs | ForEach-Object { $_.Replace('@@ROUND@@', $round) })
  Write-Host "ARGS $($a[-4..-1] -join '|')"
  $a[-3] = Join-Path $round 'count'; $a[-1] = ''      # already counted: no recordings to run the counter on
  & py -3 -I @a | Out-Host
  $rr = $LASTEXITCODE
  Write-Host "VERDICT-JSON $((Get-Content -LiteralPath (Join-Path $round $VerdictJson) -Raw | ConvertFrom-Json).verdict)"
  $rr
}
'@ | Set-Content (Join-Path $live 'fly-r12-lib.ps1')
  . (Join-Path $PSScriptRoot 'mix.ps1')
  function Invoke-Empty([string]$Share = '0.75', [string]$Exe = $counter, [string[]]$More = @()) {
    $env:EMPTY_SHARE = $Share; if (-not $script:sha) { $script:sha = (Get-FileHash $own).Hash.ToLower() }
    $script:say = & pwsh -NoProfile -NonInteractive -File (Join-Path $live 'fly-r12-emptyitems.ps1') -Trial $pkg -Commit aaaa -Counter $Exe -Payload $own -PayloadSha $sha -PayloadCommit $build @More *>&1 | Out-String
    "$LASTEXITCODE $($(if ($script:say -match 'VERDICT-JSON (.*)') { $Matches[1].Trim() }))"
  }
  $r = Invoke-Empty; Check ($r -match '^0 GO ON TO STEP 1' -and $say -match '\d\d parked recordings, \d\d while turning over (1[01]\d|[6-9]\d) degrees') 'the plan as written gives every recording and a verdict' "$r $say"
  Check ($say -match 'pre-flight: FAIL 0, WARN 0') 'a clean pre-flight' $say
  Check ($say -match [regex]::Escape("|--counter|$counter") -and $say -match 'ARGS --count\|.*filled-emptyitems-[\d-]+\\count\|') 'the reader gets the recording folder and the counter' $say
  $r = Invoke-Empty '0.5'; Check ($r -match '^0 CLOSED') 'too few proven: closed' "$r $say"

  $dir = Get-ChildItem $live -Directory -Filter 'filled-emptyitems-*' | Sort-Object CreationTime | Select-Object -Last 1
  $sc = Get-Content (Join-Path $dir.FullName 'emptyitems.json') -Raw | ConvertFrom-Json
  $seq = @($sc.arms[0].schedule | Where-Object { $_.do -eq 'mark' -and $_.label -like 'empties *' } | ForEach-Object label) -join ','
  Check ($seq -eq 'empties parked on,empties parked off,empties turn on,empties turn off') 'parked, then turning' $seq
  Check ($sc.keepDcsFront -eq $true -and $sc.arms[0].profileOverrides.frameGen -eq 'Off' -and $sc.arms[0].profileOverrides.neuralRendering -eq $false) 'DCS kept in front, frame generation and DLSS 5 off' ($sc.arms[0].profileOverrides | ConvertTo-Json)
  Check ($sc.engineIniPre.RtMeasure.EmptyItemsCountDir -eq (Join-Path $dir.FullName 'count') -and $sc.engineIniPre.RtMeasure.EmptyOracle -eq '0' -and $sc.engineIniPre.RtMeasure.EmptySkip2 -eq '0' -and $sc.engineIniPre.Diag.TerrainItems -eq '0') 'off at the start, no lever and no other user of the item call' ($sc.engineIniPre | ConvertTo-Json -Depth 5)
  $k = @{}; foreach ($x in $sc.arms[0].schedule) { if ($x.do -eq 'engineini') { foreach ($p in $x.set.PSObject.Properties) { $k[$p.Name] = $p.Value } } }
  Check ($k.EmptyOracle -eq '0' -and $k.EmptyItemsCount -eq '0' -and @($sc.arms[0].schedule | Where-Object do -eq 'simhead')[-1].program -eq 'mode=fixed;x=0;y=0') 'at the end everything is off, the head ahead' ($k | ConvertTo-Json)
  $wd = @($sc.arms[0].schedule | Where-Object do -eq 'watchdog'); $at = 0; foreach ($x in $sc.arms[0].schedule) { if ($x.do -eq 'watchdog') { break }; if ($x.do -eq 'wait') { $at += $x.seconds } }
  Check ($wd.Count -eq 2 -and $wd[1].plan -eq $wd[0].plan -and $wd[0].reader -like '*\readout_emptyitems.py' -and $wd[0].plan -eq (Join-Path $dir.FullName 'count') -and $at -le 90) 'the recordings are read in the first two minutes, before the view turns' "$at s $($wd | ConvertTo-Json)"
  Check (-not (Test-Mix $sc).Count) 'no census beside it' (Test-Mix $sc)

  $r = Invoke-Empty '0.75' (Join-Path $tmp 'nowhere.exe'); Check ($r -eq '2 ' -and $say -match 'FAIL\s+the offline counter') 'without the counter it does not fly' "$r $say"
  $r = Invoke-Empty '0.75' $counter @('-PreflightOnly'); Check ($r -eq '0 ') 'the pre-flight alone' "$r $say"
  Check ($sc.payloadBuild.sha256 -eq $sha -and $sc.payloadBuild.commit -eq $build) 'the engine module hash and commit stand in the scenario' ($sc.payloadBuild | ConvertTo-Json)
  Check ((Get-FileHash (Join-Path $live 'engine-emptyitems\payload\DcsQvCullPayload.dll')).Hash -eq $sha) 'that module flies, not the package''s'
  $keep = $sha; $script:sha = 'ff' * 32; $r = Invoke-Empty; Check ($r -eq '2 ' -and $say -match 'FAIL\s+engine module of this flight') 'another engine module than the one written down: not flying' "$r $say"; $script:sha = $keep
  $build = '1' * 40; $r = Invoke-Empty; Check ($r -eq '2 ' -and $say -match 'FAIL\s+its commit stamp') 'a module of another commit' "$r $say"
  Set-Content $own "x $($build.Substring(0, 10))"; $script:sha = $null; $r = Invoke-Empty; Check ($r -eq '2 ' -and $say -match 'FAIL\s+payload holds the recorder') 'a module from before the recorder' "$r $say"
} finally { $env:EMPTY_SHARE = $null; Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue }
"$script:fails failed"
exit $(if ($script:fails) { 1 } else { 0 })
