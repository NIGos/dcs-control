#Requires -Version 7
# test-emptyskip.ps1 (2026-12-16): fly-r12-emptyskip.ps1 from its start to the verdict, with the module's lines its own plan would leave in place of the rig and DCS, and planted
# faults. Uses the live folder's template and start keys (read only).   pwsh -NoProfile -File test-emptyskip.ps1
$ErrorActionPreference = 'Stop'
$script:fails = 0
function Check([bool]$Ok, [string]$What, $Detail = '') { if ($Ok) { "PASS $What" } else { $script:fails++; "FAIL $What | $Detail" } }
$readers = @((Join-Path $PSScriptRoot '..\..\readers'), $PSScriptRoot | Where-Object { Test-Path -LiteralPath (Join-Path $_ 'readout_emptyskip.py') })[0]
$from = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\live'
$tmp = Join-Path ([IO.Path]::GetTempPath()) "emptyskip-$PID"; $live = Join-Path $tmp 'live'; $pkg = Join-Path $tmp 'pkg'
New-Item -ItemType Directory -Force (Join-Path $live 'block5'), (Join-Path $pkg 'files\components\dcsqvcull') | Out-Null
try {
  Copy-Item (Join-Path $readers '*.py') $live
  foreach ($f in 'fly-r12-emptyskip.ps1', 'candidate.ps1', 'mix.ps1') { Copy-Item (Join-Path $PSScriptRoot $f) $live }
  Copy-Item (Join-Path $from 'template.json') $live; Copy-Item (Join-Path $from 'block5\cum_heavy.json') (Join-Path $live 'block5')
  @{ commit = 'aaaa1111' } | ConvertTo-Json | Set-Content (Join-Path $pkg 'release-manifest.json'); Set-Content (Join-Path $pkg 'files\DcsVr.Cli.exe') 'x'
  $pay = Join-Path $pkg 'files\components\dcsqvcull\DcsQvCullPayload.dll'; Set-Content $pay 'empty items count: on, measure only'
  $counter = Join-Path $tmp 'EmptyItemsCount.exe'; Set-Content $counter 'x'
  $own = Join-Path $tmp 'own.dll'; $build = 'abcdef0123456789abcdef0123456789abcdef01'; Set-Content $own 'empty items count: on, measure only empty items skip: on, measure only build=abcdef0123'
  Copy-Item (Join-Path $PSScriptRoot 'fly-r12-lib.ps1') (Join-Path $live 'lib-real.ps1')
  @'
. (Join-Path $PSScriptRoot 'lib-real.ps1')
function Test-Machine { }
function Invoke-Flight([string]$Item, [string]$Cli, [string]$Pl, [string]$Out, [string[]]$ReaderArgs, [string]$VerdictJson, [switch]$DryRun) {
  $env:DCSC_EXIT_SYSTEM = '0'
  $scn = [string](Get-Content -LiteralPath $Pl -Raw | ConvertFrom-Json).items[0].scenario
  $round = & py -3 -I -c "import sys; sys.path.insert(0, sys.argv[1]); import test_readout_emptyskip as t; print(t.from_plan(sys.argv[2], float(sys.argv[3])))" $Live $scn $env:SKIP_SAVE
  if ($env:SKIP_SWAP) { $x = $env:SKIP_SWAP -split '>'; $n = 0; foreach ($f in Get-ChildItem $round -Recurse -Filter DcsQvCull.log) { $was = [IO.File]::ReadAllText($f.FullName); $now = $was.Replace($x[0], $x[1]); $n += $now -ne $was; [IO.File]::WriteAllText($f.FullName, $now) }; Write-Host "SWAPPED $n" }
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
  function Invoke-Skip([string]$Share = '1.2', [string]$Exe = $counter, [string[]]$More = @()) {
    $env:SKIP_SAVE = $Share; if (-not $script:sha) { $script:sha = (Get-FileHash $own).Hash.ToLower() }
    $script:say = & pwsh -NoProfile -NonInteractive -File (Join-Path $live 'fly-r12-emptyskip.ps1') -Trial $pkg -Commit aaaa -Counter $Exe -Payload $own -PayloadSha $sha -PayloadCommit $build @More *>&1 | Out-String
    "$LASTEXITCODE $($(if ($script:say -match 'VERDICT-JSON (.*)') { $Matches[1].Trim() }))"
  }
  $r = Invoke-Skip; Check ($r -match '^0 GO') 'the plan as written gives both checks, every block, both recordings and a verdict' "$r $say"
  Check ($say -match 'pre-flight: FAIL 0, WARN 0') 'a clean pre-flight' $say
  Check ($say -match [regex]::Escape("|--counter|$counter") -and $say -match 'ARGS --count\|.*filled-emptyskip-[\d-]+\\count\|') 'the reader gets the recording folder and the counter' $say
  $r = Invoke-Skip '0.3'; Check ($r -match '^0 CLOSED') 'too little saved: closed' "$r $say"
  foreach ($x in @('end_fixed=0>end_fixed=1', '1 KILL', 'a KILL'), @('pass=c3>pass=other', '1 INVALID', 'an INVALID')) {
    $env:SKIP_SWAP = $x[0]; $r = Invoke-Skip; $env:SKIP_SWAP = $null
    Check ($r.StartsWith($x[1]) -and $say -match 'SWAPPED [1-9]') "$($x[2]) is not exit 0" "$r $say"
  }

  $dir = Get-ChildItem $live -Directory -Filter 'filled-emptyskip-*' | Sort-Object CreationTime | Select-Object -Last 1
  $sc = Get-Content (Join-Path $dir.FullName 'emptyskip.json') -Raw | ConvertFrom-Json
  $seq = @($sc.arms[0].schedule | Where-Object { $_.do -eq 'mark' -and $_.label -match '^(empties|skip) ' } | ForEach-Object label) -join ','
  Check ($seq -eq 'empties parked on,empties parked off,skip on,skip off,empties after on,empties after off') 'recordings, the blocks, recordings' $seq
  Check ($sc.keepDcsFront -eq $true -and $sc.arms[0].profileOverrides.frameGen -eq 'Off' -and $sc.arms[0].profileOverrides.neuralRendering -eq $false -and $sc.engineIniPre.Suite.HoldPose -eq '1') 'DCS kept in front, frame generation and DLSS 5 off, the pose held' ($sc.arms[0].profileOverrides | ConvertTo-Json)
  $rt = $sc.engineIniPre.RtMeasure; $count = Join-Path $dir.FullName 'count'
  Check ($rt.EmptyItemsCountDir -eq $count -and $rt.EmptyItemsSkipList -eq (Join-Path $count 'proof.eil') -and $rt.EmptyItemsSkip -eq '0' -and $rt.EmptyOracle -eq '0' -and $rt.EmptySkip2 -eq '0' -and $sc.engineIniPre.Diag.TerrainItems -eq '0') 'off at the start, no lever and no other user of the item call' ($sc.engineIniPre | ConvertTo-Json -Depth 5)
  Check ((Get-Content (Join-Path $count 'counter.txt')) -eq $counter) 'the look in flight finds the counter'
  $k = @{}; $on = 0; $both = $false; foreach ($x in $sc.arms[0].schedule) { if ($x.do -eq 'engineini') { foreach ($p in $x.set.PSObject.Properties) { $k[$p.Name] = $p.Value }; if ($k.EmptyItemsSkip -eq '1' -and $k.EmptyItemsCount -ne '0') { $both = $true } }; if ($x.do -eq 'wait' -and $k.EmptyItemsSkip -eq '1') { $on += $x.seconds } }
  Check ($k.EmptyOracle -eq '0' -and $k.EmptyItemsCount -eq '0' -and $k.EmptyItemsSkip -eq '0' -and -not $both) 'at the end everything is off; no recording while items are left out' ($k | ConvertTo-Json)
  Check ($on -ge 36 * 4 + 9 * 34 * 11 / 40 + 10) 'room for 36 blocks of 4 s, the control and two checks of 34 calls at 40 frames a second' $on
  Check ($say -match "OK\s+the guard's slots stay free") 'no other user of the slots the guard needs' $say
  $wd = @($sc.arms[0].schedule | Where-Object do -eq 'watchdog'); $at = 0; foreach ($x in $sc.arms[0].schedule) { if ($x.do -eq 'watchdog') { break }; if ($x.do -eq 'wait') { $at += $x.seconds } }
  Check ($wd.Count -eq 2 -and $wd[1].plan -eq $wd[0].plan -and $wd[0].reader -like '*\readout_emptyskip.py' -and $wd[0].plan -eq $count -and $at -ge 160 -and $at -le 200) 'the list is made after the last loads (109 s in round 20261216-2201) and within 200 s, before the first item is left out' "$at s $($wd | ConvertTo-Json)"
  Check (-not (Test-Mix $sc).Count) 'no census beside it' (Test-Mix $sc)
  $sc.engineIniPre.TerrainHold.On = '1'; Check ((Test-Mix $sc) -join ' ' -match 'TerrainHold \+ EmptyItemsSkip') 'another user of the same hook beside it is refused' (Test-Mix $sc); $sc.engineIniPre.TerrainHold.On = '0'

  $fly = Join-Path $live 'fly-r12-emptyskip.ps1'; $was = Get-Content $fly -Raw
  foreach ($x in @(@("SkipSameConstantUpload = '0'", "SkipSameConstantUpload = '1'"), @("Model = [ordered]@{ ParallelUpload = '0'", "Model = [ordered]@{ ParallelUpload = '1'"), @("DirectUpload = '0' }`n", "}`n"), @("@{ EmptyItemsCount = '0'; EmptyItemsSkip = '1' })", "@{ EmptyItemsCount = '0'; EmptyItemsSkip = '1' }) + @(KeyStep 'Effects' @{ SkipSameConstantUpload = '1' })"))) {
    $now = $was.Replace("`r`n", "`n").Replace($x[0], $x[1]); Set-Content $fly $now -NoNewline
    $r = Invoke-Skip; Check ($now -ne $was.Replace("`r`n", "`n") -and $r -eq '2 ' -and $say -match "FAIL\s+the guard's slots stay free") "a key that takes a slot of the guard: not flying ($($x[1].Trim()))" "$r $say"
  }
  Set-Content $fly $was -NoNewline
  $r = Invoke-Skip '1.2' (Join-Path $tmp 'nowhere.exe'); Check ($r -eq '2 ' -and $say -match 'FAIL\s+the offline counter') 'without the counter it does not fly' "$r $say"
  $r = Invoke-Skip '1.2' $counter @('-PreflightOnly'); Check ($r -eq '0 ') 'the pre-flight alone' "$r $say"
  Check ($sc.payloadBuild.sha256 -eq $sha -and $sc.payloadBuild.commit -eq $build) 'the engine module hash and commit stand in the scenario' ($sc.payloadBuild | ConvertTo-Json)
  Check ((Get-FileHash (Join-Path $live 'engine-emptyskip\payload\DcsQvCullPayload.dll')).Hash -eq $sha) 'that module flies, not the package''s'
  $keep = $sha; $script:sha = 'ff' * 32; $r = Invoke-Skip; Check ($r -eq '2 ' -and $say -match 'FAIL\s+engine module of this flight') 'another engine module than the one written down: not flying' "$r $say"; $script:sha = $keep
  $build = '1' * 40; $r = Invoke-Skip; Check ($r -eq '2 ' -and $say -match 'FAIL\s+its commit stamp') 'a module of another commit' "$r $say"
  Set-Content $own "x $($build.Substring(0, 10))"; $script:sha = $null; $r = Invoke-Skip; Check ($r -eq '2 ' -and $say -match 'FAIL\s+payload holds ''empty items skip') 'a module from before this measurement' "$r $say"
} finally { $env:SKIP_SAVE = $env:SKIP_SWAP = $null; Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue }
"$script:fails failed"
exit $(if ($script:fails) { 1 } else { 0 })
