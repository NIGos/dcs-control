#Requires -Version 7
# Offline test of d3d12core.ps1 and its use in the runner. -Runs: the folder of the fg-diag rounds (the logs of 20261216-1225 and -1330). Starts nothing of DCS.
param([string]$Runs = 'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs', [string]$Repo = 'E:\Storage\Code Projects\DCSControl')
$bad = 0; function Check($Ok, [string]$What, $Got = '') { if ($Ok) { "PASS  $What" } else { $script:bad++; "FAIL  $What ($Got)" } }
function Read-Shared([string]$p) { try { [IO.File]::ReadAllText($p) } catch { '' } }
. (Join-Path $PSScriptRoot 'd3d12core.ps1'); . (Join-Path $PSScriptRoot 'flights\candidate.ps1')
$n = '433b016658fb01636382c951911d0a11b8f67019'; $r3 = (& git -C $Repo rev-parse 26e7299e).Trim()
$log = { param($r) (Get-ChildItem -Path (Join-Path $Runs "$r\rig\*\cheeky\CheekyFoveatedDLSS-Standalone.log"))[0].FullName }
$a = Get-D3D12Core (Read-Shared (& $log '20261216-1225')); $b = Get-D3D12Core (Read-Shared (& $log '20261216-1330'))
Check ($a.base -eq '00007FFE88E20000' -and $a.outside -eq $false) '1225: the usual place' ($a | Out-String)
Check ($b.base -eq '0000029AE6730000' -and $b.outside -eq $true) '1330: outside' ($b | Out-String)
$v = Get-D3D12Verdict $a { throw 'not asked' }; Check ($v.end -eq '' -and $v.record.base) '1225 flies on' $v.end
foreach ($c in $n, $r3) { $v = Get-D3D12Verdict $b { Get-D3D12Fix $c $Repo }; Check ($v.end -like 'INVALID START (environment)*0000029AE6730000*' -and $v.record.fix -eq 'without') "1330 ends with $($c.Substring(0, 8))" ($v.record | Out-String) }
# the fix, known by its commit: here any commit stands for it
$base = (& git -C $Repo rev-parse "$n~1").Trim()
$v = Get-D3D12Verdict $b { Get-D3D12Fix $n $Repo $base }; Check ($v.end -eq '' -and $v.record.fix -eq 'with' -and $v.record.action -like '*flies on*') 'a package with the fix flies on' ($v.record | Out-String)
$x = Get-D3D12Fix $base $Repo $n; Check ($x.fix -eq 'without') 'a package that does not contain the fix' $x.why
$o = (& git -C $Repo rev-parse r12/cand-r12o).Trim()
foreach ($c in $o, $D3D12FixCommit) { $v = Get-D3D12Verdict $b { Get-D3D12Fix $c $Repo }; Check ($v.end -eq '' -and $v.record.fix -eq 'with') "cand-r12o's branch and the fix itself ($($c.Substring(0, 8))): with the fix" ($v.record | Out-String) }
$x = Get-D3D12Fix $n $Repo ''; Check ($x.fix -eq 'without') 'no fix commit known: the old rule' $x.why
foreach ($c in '', 'HEAD', '0123456789abcdef0123456789abcdef01234567') { $v = Get-D3D12Verdict $b { Get-D3D12Fix $c $Repo }; Check ($v.end -eq '' -and $v.record.fix -eq 'unknown') "unknown package '$c' flies on" ($v.record | Out-String) }
$v = Get-D3D12Verdict $null { throw 'not asked' }; Check ($v.end -eq '' -and $null -eq $v.record.base) 'no line: flies on, said' $v.end
# waiting
$t = Join-Path ([IO.Path]::GetTempPath()) "d3d12core-$PID"; New-Item -ItemType Directory $t | Out-Null
try {
  $f = Join-Path $t 'c.log'; $sw = [Diagnostics.Stopwatch]::StartNew()
  Check ($null -eq (Wait-D3D12Core $f (Get-Date) { $false }) -and $sw.Elapsed.TotalSeconds -lt 1) 'no Cheeky log: no wait'
  Copy-Item (& $log '20261216-1330') $f; (Get-Item $f).LastWriteTime = (Get-Date).AddHours(-1)
  Check ($null -eq (Wait-D3D12Core $f (Get-Date).AddMinutes(-1) { $false })) 'the log of an older start is not read'
  (Get-Item $f).LastWriteTime = Get-Date; Check ((Wait-D3D12Core $f (Get-Date).AddMinutes(-1) { $false }).outside) 'the log of this start is'
  Set-Content $f 'x'; $sw.Restart(); Check ($null -eq (Wait-D3D12Core $f (Get-Date).AddMinutes(-1) { $false } 1) -and $sw.Elapsed.TotalSeconds -lt 3) 'no line: the wait ends'
  # one new start
  $e = 'INVALID START (environment): x'; $l = [Collections.Generic.List[string]]::new(); $l.Add("a_b: $e")
  Check (Test-D3D12Again $e $false 0 $l $true) 'one new start'
  Check (-not (Test-D3D12Again $e $true 0 $l $true)) 'not a second one'
  Check (-not (Test-D3D12Again $e $false 0 $l $false)) 'not after a kill'
  Check (-not (Test-D3D12Again '' $false 0 $l $true)) 'not for another failure'
  $l.Add('a_b: menu plugin'); Check (-not (Test-D3D12Again $e $false 0 $l $true)) 'not when something else failed too'
  # named beside the verdict
  foreach ($k in @('i_a_1216-1331_off', $true), @('i_a_1216-1334_off', $false)) { New-Item -ItemType Directory (Join-Path $t "r\rig\$($k[0])") | Out-Null; @{ d3d12core = @{ base = 'B'; outside = $k[1]; action = 'ends' } } | ConvertTo-Json | Set-Content (Join-Path $t "r\rig\$($k[0])\run.json") }
  New-Item -ItemType Directory (Join-Path $t 'r\rig\i_a_1216-1331_off\cheeky') | Out-Null
  Set-Content (Join-Path $t 'r\rig\i_a_1216-1331_off\cheeky\CheekyFoveatedDLSS-Standalone.log') 'x D3D12Core.dll is loaded at 0000029AE6730000, outside the usual DLL range: 2 of 2 address blocks of 64 KB kept near it', 'x D3D12 observer: 1 kept address block(s) given back for the hook at 0000'
  $s = Get-StartNote (Join-Path $t 'r'); Check ($s -like '*i_a_1216-1331_off*ends*2 of 2 address blocks, 1 kept address block(s) given back*' -and $s -notlike '*1334*') 'the ended start is named' $s
} finally { Remove-Item -LiteralPath $t -Recurse -Force }
# the runner's own loop, with a stand-in for the flight
$src = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'run-scenario-fgdiag.ps1')); $i = $src.IndexOf('    foreach ($opt in $opts) {'); $j = $src.IndexOf('} catch { Note "run FAILED', $i)
$loop = $src.Substring($i, $j - $i).TrimEnd(); $loop = $loop.Substring(0, $loop.Length - 1)
function Run([bool[]]$Outside, [bool]$Clean = $true) {
  $script:flown = [Collections.Generic.List[object]]::new(); $Script:Failed = [Collections.Generic.List[string]]::new(); $Script:D3D12End = ''; $Script:D3D12Used = $false; $Script:StartBefore = $null
  $script:plan = $Outside; $script:cl = $Clean; $script:notes = @()
  function Note($m) { $script:notes += $m }
  function Get-Process { }
  function Flight($name) { $k = $script:flown.Count; $script:flown.Add([pscustomobject]@{ name = $name; before = $Script:StartBefore }); $Script:CleanEnd = $script:cl; $Script:D3D12End = $(if ($script:plan[$k]) { 'INVALID START (environment): x' } else { '' }); if ($Script:D3D12End) { $Script:Failed.Add("${name}: $($Script:D3D12End)") } }
  $sc = @{ name = 's' }; $ad = @{ name = 'a' }; $stamp = '0101-0000'; $opts = @($false); $BusyFlag = 'Z:\none'
  . ([scriptblock]::Create($loop)) | Out-Null
}
Run @($false, $false); Check ($flown.Count -eq 1 -and -not $Script:Failed.Count) 'loop: a good start, no more'
Run @($true, $false); Check ($flown.Count -eq 2 -and -not $Script:Failed.Count -and $flown[1].before.run -eq $flown[0].name -and $flown[1].name -gt $flown[0].name -and "$notes" -match 'START REPEATED') 'loop: a bad one, then one more' ($flown | Out-String)
Run @($true, $true, $false); Check ($flown.Count -eq 2 -and $Script:Failed.Count -eq 1) 'loop: twice bad fails'
Run @($true, $false) $false; Check ($flown.Count -eq 1 -and $Script:Failed.Count -eq 1) 'loop: DCS had to be killed, no new start'
"$bad failed"; exit $(if ($bad) { 1 } else { 0 })
