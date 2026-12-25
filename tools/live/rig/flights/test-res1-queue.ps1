#Requires -Version 7
# test-res1-queue.ps1 (2026-12-15): order, single parts, exit code and the stop on driver events and blue screens of
# fly-res1-queue.ps1, with stub runners in a temporary folder. No flight, no DCS.   pwsh -NoProfile -File test-res1-queue.ps1
$ErrorActionPreference = 'Stop'
$script:fails = 0
function Check([bool]$Ok, [string]$What, $Detail = '') { if ($Ok) { "PASS $What" } else { $script:fails++; "FAIL $What $Detail" } }
$live = Join-Path ([IO.Path]::GetTempPath()) "res1-$(New-Guid)"; $pkg = Join-Path $live 'pkg'
New-Item -ItemType Directory -Force (Join-Path $pkg 'files\components\dcsqvcull') | Out-Null
try {
  @{ commit = 'aaaa1111' } | ConvertTo-Json | Set-Content (Join-Path $pkg 'release-manifest.json')
  Set-Content (Join-Path $pkg 'files\components\dcsqvcull\DcsQvCullPayload.dll') 'one'
  Copy-Item (Join-Path $PSScriptRoot 'fly-res1-queue.ps1'), (Join-Path $PSScriptRoot 'fly-r12l-queue.ps1'), (Join-Path $PSScriptRoot 'fly-r12f-queue.ps1'), (Join-Path $PSScriptRoot 'night-lib.ps1'), (Join-Path $PSScriptRoot 'candidate.ps1'), (Join-Path $PSScriptRoot 'read-later.ps1') $live
  $ev = Join-Path $live 'events.txt'; $ran = Join-Path $live 'ran.txt'
  # every stub notes its call, plants an event when asked, writes a receipt unless it is the one that fails
  $stub = @'
param([string]$Trial, [string]$Commit, [string]$Repo, [string]$Mission, [string]$Item, [switch]$GpuQueue, [switch]$ReadLater, [switch]$PreflightOnly)
. (Join-Path $PSScriptRoot 'candidate.ps1')
$i = $(if ($Item) { $Item } else { '@@' }) + $(if ($Mission) { "-$Mission" })
Add-Content (Join-Path $PSScriptRoot 'ran.txt') "$i$(if ($GpuQueue) { '+gpu' })$(if ($PreflightOnly) { '?' })"
if ($PreflightOnly) { exit 0 }
if ($env:RES1_EVENT -eq $i) { Start-Sleep -Milliseconds 50; Add-Content (Join-Path $PSScriptRoot 'events.txt') "$((Get-Date).ToString('o')) driver event, nvlddmkm 153" }
if ($env:RES1_FAIL -eq $i) { exit 3 }
Write-Last (Join-Path $PSScriptRoot "$i\last-$i.json") $i 'r' 'REPORT' $Trial
'@
  foreach ($i in 'fgkeys', 'ccull', 'tcull', 'towncensus', 'fiq', 'tprefetch', 'thold', 'fgoffset', 'fgcpu') { $stub.Replace('@@', $i) | Set-Content (Join-Path $live "fly-r12-$i.ps1") }
  function Invoke-Queue([string[]]$More = @(), [string]$Event_ = '', [string]$Fail = '', [string]$Commit = 'aaaa', [string]$Events = $ev) {
    Set-Content $ran ''; $env:RES1_EVENT = $Event_; $env:RES1_FAIL = $Fail
    & pwsh -NoProfile -NonInteractive -File (Join-Path $live 'fly-res1-queue.ps1') -Trial $pkg -Commit $Commit -TestEvents $Events @More *>&1 | Out-Null
    "$LASTEXITCODE $(@(Get-Content $ran | Where-Object { $_ }) -join ' ')"
  }
  Set-Content $ev "$((Get-Date).AddHours(-1).ToString('o')) blue screen, old"
  . (Join-Path $live 'candidate.ps1')
  $cand = Get-Candidate $pkg; $keys = 'own', 'tcull', 'plean', 'ccull', 'tprefetch', 'thold'
  function Set-Smoke([hashtable]$But = @{}, [string]$Payload = $cand.payload) {   # every key WORKS but these
    Remove-Item -LiteralPath (Get-SmokeFile $live) -ErrorAction SilentlyContinue
    foreach ($k in $keys) { $v = $(if ($But.ContainsKey($k)) { $But[$k] } else { 'WORKS' }); if ($v) { Add-Smoke $live $k $v $Payload 'r' } }
  }
  Set-Smoke
  $all = 'towncensus tcull-ramp plean ccull-low ccull-heavy tprefetch thold fgoffset fgcpu'
  $r = Invoke-Queue; Check ($r -eq "0 $all") 'every part in order, an old blue screen is no new one' $r
  $r = Invoke-Queue @('-From', 'tprefetch'); Check ($r -eq '0 tprefetch thold fgoffset fgcpu') '-From' $r
  $r = Invoke-Queue @('-Only', 'thold,tcull-low,ccull-low,fgoffset-nodlss,fgkeys'); Check ($r -eq '1 thold fgkeys+gpu') 'parts that wait for another one''s answer are refused without it' $r
  Write-Last (Join-Path $live 'tcull-ramp\last-tcull-ramp.json') 'tcull-ramp' 'r' 'PASS' $pkg; Write-Last (Join-Path $live 'ccull-heavy\last-ccull-heavy.json') 'ccull-heavy' 'r' 'PASS' $pkg; Write-Last (Join-Path $live 'fgoffset\last-fgoffset.json') 'fgoffset' 'r' 'NOT RESOLVED (GO with DLSS 5 on, no valid start with it off)' $pkg
  $r = Invoke-Queue @('-Only', 'thold,tcull-low,ccull-low,fgoffset-nodlss,fgkeys'); Check ($r -eq '0 thold tcull-low ccull-low fgoffset fgkeys+gpu') 'and fly after it' $r
  $r = Invoke-Queue @('-Only', 'nonsense'); Check ($r -eq '1 ') 'an unknown part flies nothing' $r
  $r = Invoke-Queue -Commit 'bbbb'; Check ($r -eq '1 ') 'another package''s commit flies nothing' $r
  $r = Invoke-Queue -Fail 'ccull-low'; Check ($r -eq "1 $all") 'a failed part: the others fly, the queue ends 1' $r
  $r = Invoke-Queue -Event_ 'ccull-heavy'; Check ($r -eq '2 towncensus tcull-ramp plean ccull-low ccull-heavy') 'a driver event during a part stops the queue' $r
  $r = Invoke-Queue @('-From', 'tprefetch'); Check ($r -eq '2 ') 'started again, the same event still stops it' $r
  $r = Invoke-Queue @('-From', 'thold', '-Acknowledge'); Check ($r -eq '0 thold fgoffset fgcpu') '-Acknowledge goes on' $r
  $r = Invoke-Queue @('-Only', 'thold'); Check ($r -eq '0 thold') 'and the event is then old' $r
  Add-Content $ev "$((Get-Date).ToString('o')) blue screen, WER 1001"
  $r = Invoke-Queue @('-Only', 'thold'); Check ($r -eq '2 ') 'a blue screen between two queues stops the next one' $r
  $r = Invoke-Queue @('-Only', 'thold', '-Acknowledge') -Events (Join-Path $live 'gone.txt'); Check ($r -eq '2 ') 'an unreadable event log flies nothing' $r
  $r = Invoke-Queue @('-ListOnly'); Check ($r -eq "0 $(($all -split ' ' | ForEach-Object { "$_`?" }) -join ' ')") '-ListOnly: pre-flights only' $r
  # a read-out left for later: the queue ends, the reader goes on behind it and writes the verdict
  $rd = Join-Path $live 'round'; New-Item -ItemType Directory $rd | Out-Null; $keep = Get-Content (Join-Path $live 'fly-r12-fgcpu.ps1') -Raw
  "import sys, time`nopen(sys.argv[1] + '/began', 'w').close()`nfor i in range(int(sys.argv[2])):`n    time.sleep(.1)`n    open(sys.argv[1] + '/tick', 'a').write('x')`nopen(sys.argv[1] + '/v.json', 'w').write('{""verdict"": ""REPORT""}')`nprint('done')" | Set-Content (Join-Path $live 'slow.py')
  $owe = { param([int]$N) [ordered]@{ item = 'fgcpu'; args = @('-3', '-I', (Join-Path $live 'slow.py'), $rd, "$N"); verdictJson = 'v.json'; trial = $pkg; payload = '' } | ConvertTo-Json | Set-Content (Join-Path $rd 'read-later.json'); Remove-Item "$rd\v.json", "$rd\tick", "$rd\read-later.log" -ErrorAction SilentlyContinue }
  & $owe 60
  ($stub.Replace('@@', 'fgcpu') -replace "Write-Last .*", "if (`$ReadLater) { Write-Last (Join-Path `$PSScriptRoot 'fgcpu\last-fgcpu.json') 'fgcpu' '$rd' 'READ LATER' `$Trial }") | Set-Content (Join-Path $live 'fly-r12-fgcpu.ps1')
  $sw = [Diagnostics.Stopwatch]::StartNew(); $r = Invoke-Queue @('-Only', 'fgcpu,thold', '-Acknowledge'); $tail = @(Get-Content (Get-ChildItem $live -Filter 'session-*-res1.log')[-1].FullName | Select-Object -Last 3)
  Check ($r -eq '0 fgcpu thold' -and -not (Test-Path "$rd\v.json") -and $tail[0] -match 'FLIGHTS OVER' -and $tail[1] -match 'runs behind the queue' -and $tail[2] -match 'QUEUE DONE') 'the queue flies on, says FLIGHTS OVER and ends before the read-out' "$r $tail"
  Check ((Get-Receipt $live 'fgcpu' ([datetime]'2026-01-01') $cand).verdict -eq 'READ LATER') 'until then the receipt says READ LATER'
  # the waits are upper bounds, wide enough for a PC busy with other work
  $sw.Restart(); while (-not ((Test-Path "$rd\read-later.log") -and (Select-String "$rd\read-later.log" -Pattern 'VERDICT' -Quiet)) -and $sw.Elapsed.TotalSeconds -lt 240) { Start-Sleep -Milliseconds 200 }
  Check ((Get-Receipt $live 'fgcpu' ([datetime]'2026-01-01') $cand).verdict -eq 'REPORT') 'then its verdict' (Get-Content "$rd\read-later.log" -ErrorAction SilentlyContinue)
  & $owe 40; $sw.Restart(); $lk = Join-Path $live 'quiet.lock'; Remove-Item "$rd\began"
  $j = Start-Process pwsh -ArgumentList '-NoProfile', '-File', "`"$live\read-later.ps1`"", '-Round', "`"$rd`"", '-Lock', "`"$lk`"", '-PollMs', '100' -WindowStyle Hidden -PassThru; [void]$j.Handle
  while (-not (Test-Path "$rd\tick") -and $sw.Elapsed.TotalSeconds -lt 240) { Start-Sleep -Milliseconds 100 }
  Set-Content $lk 'x'; while (-not ((Test-Path "$rd\read-later.log") -and (Select-String "$rd\read-later.log" -Pattern 'stands still' -Quiet)) -and $sw.Elapsed.TotalSeconds -lt 240) { Start-Sleep -Milliseconds 100 }; Start-Sleep -Milliseconds 1500
  $a = (Get-Item "$rd\tick").Length; Start-Sleep 2; $b = (Get-Item "$rd\tick").Length; Remove-Item $lk; $ok = $j.WaitForExit(120000)
  Check ($a -eq $b -and $a -lt 40 -and $ok -and $j.ExitCode -eq 0 -and (Get-Item "$rd\tick").Length -eq 40) 'it stands still while a flight holds the lock, then goes on to its end' "$a $b $ok"
  Set-Content (Join-Path $live 'fly-r12-fgcpu.ps1') $keep -NoNewline
  # the release queue looks at the same events up to the same moment
  Set-Content (Join-Path $live 'check_pinsafe.py') 'print("CHECK ok")'; Write-Last (Join-Path $live 'rcsmoke\last-rcsmoke.json') 'rcsmoke' 'r' 'SMOKE PASS' $pkg
  "param([string]`$Trial, [string]`$Commit, [switch]`$FirstStartOnly)`n. (Join-Path `$PSScriptRoot 'candidate.ps1')`nif (`$env:R12L_EVENT) { Add-Content (Join-Path `$PSScriptRoot 'events.txt') ((Get-Date).ToString('o') + ' driver event, nvlddmkm 153') }`nWrite-Last (Join-Path `$PSScriptRoot 'verifyr12\last-verifyr12.json') 'verifyr12' 'r' 'PASS' `$Trial" | Set-Content (Join-Path $live 'fly-r12-verify.ps1')
  function Invoke-R12l([string[]]$More = @()) { & pwsh -NoProfile -NonInteractive -File (Join-Path $live 'fly-r12l-queue.ps1') -Trial $pkg -Commit aaaa -Only verify -TestEvents $ev @More *>&1 | Out-Null; $LASTEXITCODE }
  $r = Invoke-Queue @('-Only', 'thold', '-Acknowledge'); Add-Content $ev "$((Get-Date).ToString('o')) blue screen, WER 1001"
  $r = Invoke-R12l; Check ($r -eq 2) 'a new blue screen stops the release queue too' $r
  $r = Invoke-Queue @('-Only', 'thold', '-Acknowledge'); $r = Invoke-R12l; Check ($r -eq 0) 'looked at for the research queue: the release queue flies' $r
  $env:R12L_EVENT = '1'; $r = Invoke-R12l; $env:R12L_EVENT = $null; Check ($r -eq 2) 'a driver event in its part stops it' $r
  $r = Invoke-Queue @('-Only', 'thold'); Check ($r -eq '2 ') 'and the research queue, as long as nobody looked' $r
  $r = Invoke-R12l @('-Acknowledge'); $r = Invoke-Queue @('-Only', 'thold'); Check ($r -eq '0 thold') 'looked at for the release queue: the research queue flies' $r
  . (Join-Path $live 'night-lib.ps1'); $was = Get-EventLook $live; Set-EventLook $live $was.AddHours(-2); Check ((Get-EventLook $live) -eq $was) 'the look never goes back'
  # the smoke and the soak in the background: reports. The release asks for both in front (the coordinator, 2026-12-16)
  Set-Content $ev ''; New-Item -ItemType Directory -Force (Join-Path $pkg 'files') | Out-Null; Set-Content (Join-Path $pkg 'files\DcsVr.Cli.exe') 'x'
  foreach ($x in @('rcsmoke', 'SMOKE PASS'), @('soak', 'SOAK PASS')) { "param([string]`$Trial, [string]`$Commit, [int]`$LegWaitSec, [switch]`$MenuStart, [switch]`$Background)`n. (Join-Path `$PSScriptRoot 'candidate.ps1')`nWrite-Last (Join-Path `$PSScriptRoot `"$($x[0])\last-$($x[0])`$(if (`$Background) { '-background' }).json`") '$($x[0])' 'r' `$('$($x[1])' + `$(if (`$Background) { ' (background)' })) `$Trial" | Set-Content (Join-Path $live "fly-r12-$($x[0]).ps1") }
  function Invoke-Rel([string[]]$More) { $script:said = (& pwsh -NoProfile -NonInteractive -File (Join-Path $live 'fly-r12l-queue.ps1') -Trial $pkg -Commit aaaa -TestEvents $ev -Acknowledge @More *>&1) -join "`n"; $LASTEXITCODE }
  $fr = Join-Path $live 'rcsmoke\last-rcsmoke.json'; $fs = Join-Path $live 'soak\last-soak.json'; Remove-Item $fr, $fs -ErrorAction SilentlyContinue; $t1 = (Get-Date).AddMinutes(-1)
  $r = Invoke-Rel @('-Only', 'rcsmoke', '-Background'); Check ($r -eq 4 -and $said -match 'still owed in front for the release: rcsmoke' -and -not (Test-Path $fr)) 'a background smoke: a report, the smoke stays owed' "$r $said"
  $r = Invoke-Rel @('-Only', 'soak'); Check ($r -eq 1 -and $said -match 'no smoke PASS of this package flown in front') 'it opens no soak in front' "$r $said"
  $r = Invoke-Rel @('-Only', 'soak', '-Background'); Check ($r -eq 4 -and $said -match 'still owed in front for the release: soak' -and -not (Test-Path $fs)) 'a background soak: a report, the soak stays owed' "$r $said"
  $r = Invoke-Rel @('-Only', 'rcsmoke'); $r2 = Invoke-Rel @('-Only', 'soak'); Check ($r -eq 0 -and $r2 -eq 0) 'both in front: done' "$r $r2 $said"
  $r = Invoke-Rel @('-Only', 'soak', '-Background'); Check ((Get-Receipt $live 'soak' $t1 $cand).verdict -eq 'SOAK PASS') 'a later background soak leaves the one in front as it is'
  Check (-not (Test-PartDone 'soak' 0 'SOAK PASS (background)') -and -not (Test-PartDone 'rcsmoke' 0 'SMOKE PASS (background)') -and (Test-PartDone 'soak' 0 'SOAK PASS')) 'a release part is never done by a background verdict'
  # the order after 0.7.7, as one command
  'owncockpit', 'rampfg', 'scope' | ForEach-Object { $stub.Replace('@@', $(if ($_ -eq 'rampfg') { 'fgoffset' } else { $_ })) | Set-Content (Join-Path $live "fly-r12-$_.ps1") }
  Add-Smoke $live 'scope' 'DOES NOT READ' $cand.payload 'r'
  $five = @('-Only', 'owncockpit,rampfg,scope,ccull-heavy,fgcpu')
  $r = Invoke-Queue $five; Check ($r -eq '1 owncockpit fgoffset ccull-heavy fgcpu') 'the five of the plan, scope refused by its smoke' $r
  Add-Smoke $live 'scope' 'WORKS' $cand.payload 'r, read again'
  $r = Invoke-Queue $five; Check ($r -eq '0 owncockpit fgoffset scope ccull-heavy fgcpu') 'the five in the order typed, after the round was read again' $r
  # the smoke flight's word
  Set-Content $ev "$((Get-Date).AddHours(-1).ToString('o')) blue screen, old"
  Remove-Item -LiteralPath (Get-SmokeFile $live)
  $r = Invoke-Queue @('-Acknowledge'); Check ($r -eq '1 fgoffset fgcpu') 'no smoke flight: only the parts without a key fly' $r
  $r = Invoke-Queue @('-Only', 'fgkeys'); Check ($r -eq '0 fgkeys+gpu') 'fgkeys has no research key and needs none' $r
  $r = Invoke-Queue @('-ListOnly'); Check ($r -eq "1 $(($all -split ' ' | ForEach-Object { "$_`?" }) -join ' ')") '-ListOnly still looks at every part, and says no' $r
  Set-Smoke -Payload ('0' * 64)
  $r = Invoke-Queue; Check ($r -eq '1 fgoffset fgcpu') 'the smoke flight of another payload does not count' $r
  Set-Smoke @{ own = 'DOES NOT READ'; tcull = 'DOES NOT READ'; thold = ''; plean = 'FAULT' }
  $r = Invoke-Queue; Check ($r -eq '1 ccull-low ccull-heavy tprefetch fgoffset fgcpu') 'only the parts whose key WORKS fly' $r
  $r = Invoke-Queue @('-Only', 'tcull-low'); Check ($r -eq '1 ') '-Only does not get around it' $r
  Add-Smoke $live 'own' 'WORKS' $cand.payload 'r2'; Add-Smoke $live 'ccull' 'FAULT' $cand.payload 'r2'
  $r = Invoke-Queue @('-Only', 'towncensus,ccull-low'); Check ($r -eq '1 towncensus') 'the newest word on a key counts' $r
} finally { $env:RES1_EVENT = $null; $env:RES1_FAIL = $null; Remove-Item -LiteralPath $live -Recurse -Force -ErrorAction SilentlyContinue }
"$script:fails failed"
exit $(if ($script:fails) { 1 } else { 0 })
