#Requires -Version 7
# test-l1.ps1: the mover, its watchdog and the restore on scratch programs of our own (copies of ping.exe under a temporary folder), never on Razer or SimHaptic. No DCS, no GPU, no elevation.
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
$T = Join-Path ([IO.Path]::GetTempPath()) "l1test-$PID"; $bad = 0; . (Join-Path $PSScriptRoot 'l1-cpusets.ps1')
function Ok([string]$W, $C) { if ($C) { "ok   $W" } else { $script:bad++; "FAIL $W" } }
function Fresh([string]$n) { $script:d = Join-Path $T $n; [void](New-Item -ItemType Directory "$d\move" -Force); $script:rec = "$d\rec.json"; $script:marks = "$d\marks.tsv"; "utc`tqpc`tlabel" | Set-Content $marks }
function Label([string]$l) { "x`t1`t$l" | Add-Content $marks }
function State($p) { $h = Open-L1 $p.Id; try { $r = Read-L1 $h; if ($r) { "$($r.sets -join ',')|$($r.affinity)" } } finally { [void][L1.Cpu]::CloseHandle($h) } }
function Until([scriptblock]$C, [int]$S = 60) {   # two PowerShell starts on a busy PC take over 15 s
  $e = (Get-Date).AddSeconds($S); while ((Get-Date) -lt $e) { if (& $C) { return $true }; Start-Sleep -Milliseconds 150 }; $false }
function Start-Fake([string]$n) { Start-Process "$T\Scratch\$n.exe" -ArgumentList '-n', '600', '127.0.0.1' -WindowStyle Hidden -PassThru }
function Start-Mover { Start-Process (Get-Process -Id $PID).Path -WindowStyle Hidden -PassThru -ArgumentList '-NoProfile', '-File', "`"$PSScriptRoot\l1-move.ps1`"", '-Out', "`"$d\move`"", '-Seconds', '120', '-Record', "`"$rec`"", '-Process', "l1dcs$PID", '-DcsLog', "`"$T\dcs.log`"", '-Marks', "`"$marks`"", '-TestNames', "l1a$PID,l1b$PID,l1c$PID", '-TestPath', '\Scratch\' }
$all = @()
try {
  [void](New-Item -ItemType Directory "$T\Scratch", "$T\Other" -Force); foreach ($n in 'l1a', 'l1b', 'l1dcs') { Copy-Item "$env:windir\System32\PING.EXE" "$T\Scratch\$n$PID.exe" }; Copy-Item "$env:windir\System32\PING.EXE" "$T\Other\l1c$PID.exe"
  '2026 INFO common cores: {10, 11, 0, 1, 12, 13, 14, 15} render cores: {4, 5, 6, 7, 8, 9, 2, 3} IO cores: {} unavailable cores: {}' | Set-Content "$T\dcs.log"
  $a = Start-Fake "l1a$PID"; $b = Start-Fake "l1b$PID"; $dcs = Start-Fake "l1dcs$PID"; $c = Start-Process "$T\Other\l1c$PID.exe" -ArgumentList '-n', '600', '127.0.0.1' -WindowStyle Hidden -PassThru; $all += $a, $b, $dcs, $c
  $h = Open-L1 $b.Id -Write; $two = [L1.Cpu]::Ids(@(2, 3)); [void][L1.Cpu]::Set($h, $two); [void][L1.Cpu]::CloseHandle($h); $a0 = State $a; $b0 = State $b; $c0 = State $c; $pr = $a.PriorityClass
  $aim = [L1.Cpu]::Ids(@(0, 1, 10, 11, 12, 13, 14, 15)) -join ','; Ok "found: a '$a0', b '$b0' (sets of its own)" ($a0 -like '|*' -and $b0 -like "$($two -join ',')|*")
  Fresh 'normal'; Label 'rc 1 off'; $m = Start-Mover; Ok 'record written while off' (Until { Test-Path $rec }); Ok 'off: nobody moved' ((State $a) -eq $a0 -and (State $b) -eq $b0)
  Label 'rc 2 move'; Ok 'move: a and b on the common cores' (Until { (State $a) -like "$aim|*" -and (State $b) -like "$aim|*" }); Ok 'the one with the same name elsewhere is left alone' ((State $c) -eq $c0)
  Ok 'affinity and priority as before' ((State $a).Split('|')[1] -eq $a0.Split('|')[1] -and (Get-Process -Id $a.Id).PriorityClass -eq $pr)
  $late = Start-Fake "l1a$PID"; $all += $late; Ok 'one started meanwhile follows' (Until { (State $late) -like "$aim|*" })
  Label 'rc 3 off'; Ok 'off: each has its own back' (Until { (State $a) -eq $a0 -and (State $b) -eq $b0 -and (State $late) -eq $a0 })
  Label 'rc 4 move'; [void](Until { (State $a) -like "$aim|*" }); Label 'rc done'; Ok 'rc done: the mover ends' ($m.WaitForExit(15000)); Ok 'RESTORED' ((State $a) -eq $a0 -and (State $b) -eq $b0 -and (Select-String "$d\move\move.log" -Pattern 'RESTORED: 3 as found' -Quiet) -and -not (Test-Path $rec))
  [void](Until { Select-String "$d\move\move.log" -Pattern 'watchdog' -Quiet }); Copy-Item "$d\move\move.csv" "$T\move.csv" -ErrorAction Ignore; Get-Content "$d\move\move.log"
  Fresh 'killed'; Label 'rc 1 move'; $m = Start-Mover; [void](Until { (State $a) -like "$aim|*" -and (State $b) -like "$aim|*" }); Stop-Process -Id $m.Id -Force; Ok 'mover killed: the watchdog puts back' (Until { (State $a) -eq $a0 -and (State $b) -eq $b0 -and -not (Test-Path $rec) })
  Fresh 'both'; Label 'rc 1 move'; $m = Start-Mover; [void](Until { (State $a) -like "$aim|*" -and (State $b) -like "$aim|*" }); $w = @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($m.Id) and Name='pwsh.exe'")[0]; Stop-Process -Id $w.ProcessId, $m.Id -Force
  Start-Sleep 1; Ok 'both killed: still moved, the record is there' ((State $a) -like "$aim|*" -and (Test-Path $rec))
  $j = Read-Record $rec; $j += [pscustomobject]@{ id = $c.Id; start = 1; name = 'reused'; affinity = '1'; sets = @(256) }; Save-L1 $rec $j
  $o = @(& pwsh -NoProfile -File (Join-Path $PSScriptRoot 'night-1223.ps1') -RestoreOnly -Live $T -Lane "$T\lane" -Runs $T -L1Record $rec *>&1 | ForEach-Object { "$_" }); Ok "-RestoreOnly: $($o[-1])" ($LASTEXITCODE -eq 0 -and (State $a) -eq $a0 -and (State $b) -eq $b0 -and $o[-1] -match 'RESTORED'); Ok 'a reused id is not touched' ((State $c) -eq $c0)
  Fresh 'dcs'; Label 'rc 1 move'; $m = Start-Mover; [void](Until { (State $a) -like "$aim|*" -and (State $b) -like "$aim|*" }); Stop-Process -Id $dcs.Id -Force; Ok 'DCS ends: put back, mover gone' ((Until { (State $a) -eq $a0 -and (State $b) -eq $b0 -and -not (Test-Path $rec) }) -and $m.WaitForExit(15000))
  'csv:'; Get-Content "$T\move.csv" | Select-Object -First 6
} finally { foreach ($p in $all) { try { if (-not $p.HasExited) { $p.Kill() } } catch { } }; Start-Sleep 2; Remove-Item $T -Recurse -Force -ErrorAction SilentlyContinue }
"$bad failed"; exit $bad
