#Requires -Version 7
# Offline test of the rig's planned end (2026-12-16, starthold), no DCS: the 'watchdog' action cut out of run-scenario-fgdiag.ps1 and run with a made-up
# reader. With "endOn" a reason that begins so sets run.json endedBy and throws nothing; any other reason, and a step without endOn, throws as before;
# an OK does neither. And the schedule loop leaves for the normal close.   pwsh -NoProfile -File test-watchdog-endon.ps1 [-Runner <path>]
param([string]$Runner = '')
$ErrorActionPreference = 'Stop'
if (-not $Runner) { $Runner = @("$PSScriptRoot\..\run-scenario-fgdiag.ps1", "$PSScriptRoot\..\..\motion-study\fg-diag\tools\run-scenario-fgdiag.ps1") | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1 }
$script:fails = 0
function Check([bool]$ok, [string]$what) { if (-not $ok) { $script:fails++ }; Write-Host "$(if ($ok) { 'PASS' } else { 'FAIL' }) $what" }
$src = [IO.File]::ReadAllText($Runner)
$a = $src.IndexOf("    'watchdog' {"); $b = $src.IndexOf("    'devini' {")
$body = $src.Substring($a, $b - $a).Trim(); $body = $body.Substring($body.IndexOf('{') + 1); $body = $body.Substring(0, $body.LastIndexOf('}'))
$fn = [scriptblock]::Create("param(`$RunDir, `$Rec, `$A)`n$body")
$tmp = Join-Path ([IO.Path]::GetTempPath()) ('wdend_' + [guid]::NewGuid().ToString('N').Substring(0, 8)); $run = Join-Path $tmp 'run'; New-Item -ItemType Directory $run | Out-Null
$copy = Join-Path $tmp 'copy'; $QvLog = Join-Path $tmp 'none.log'; $DcsLog = Join-Path $tmp 'dcs.log'; Set-Content -LiteralPath $DcsLog 'x'
function Note([string]$s) { }; function Assert-PcFree { }      # the background check of 2026-12-16
function Read-Shared([string]$p) { try { [IO.File]::ReadAllText($p) } catch { '' } }
function Write-Utf8([string]$p, [string]$t) { [IO.File]::WriteAllText($p, $t) }
$cases = @(
  @('part A: the image is +0.10 ms older', 3, 'part A:', $true), @('gate: nothing', 3, 'part A:', $false), @('start check: x; part A: y', 3, 'part A:', $false),
  @('part A: the image is +0.10 ms older', 3, $null, $false), @('part a: lower case', 3, 'part A:', $false), @('fine', 0, 'part A:', $null), @('part A: a reader error', 4, 'part A:', $null))
try {
  foreach ($c in $cases) {
    $rd = Join-Path $tmp 'reader.py'; Set-Content -LiteralPath $rd "import sys`nprint('EARLY ABORT: $($c[0])' if $($c[1]) == 3 else 'EARLY OK: $($c[0])')`nsys.exit($($c[1]))"
    $rec = [ordered]@{ run = 't'; arm = 't'; started = (Get-Date).AddMinutes(-5).ToString('s') }
    $act = [pscustomobject]@{ do = 'watchdog'; reader = $rd; item = 'x' }; if ($c[2]) { $act | Add-Member endOn $c[2] }
    $threw = $null; try { & $fn $run $rec $act } catch { $threw = "$_" }
    $want = $(if ($null -eq $c[3]) { -not $threw -and -not $rec['endedBy'] } elseif ($c[3]) { -not $threw -and $rec['endedBy'] -ceq $c[0] -and -not $rec['error'] } else { $threw -ceq "watchdog ABORT (INVALID): $($c[0])" -and -not $rec['endedBy'] })
    Check $want "exit $($c[1]) '$($c[0])', endOn '$($c[2])': threw '$threw', endedBy '$($rec['endedBy'])'"
  }
} finally { Remove-Item -LiteralPath $tmp -Recurse -Force -Confirm:$false -ErrorAction SilentlyContinue }
$i = $src.IndexOf('Do-Action $run $rec $act'); $j = $src.IndexOf("if (`$rec['endedBy']) { break }", $i); $k = $src.IndexOf("while (-not `$rec['endedBy'] -and [double]`$Sc.seconds", $j); $l = $src.IndexOf('Stop-RigFlight $run $rec $copy', $k)
Check ($i -gt 0 -and $j -gt $i -and $j - $i -lt 80 -and $k -gt $j -and $l -gt $k) 'after the action: the schedule is left, the last wait skipped, DCS closed the normal way'
exit $(if ($script:fails) { 1 } else { 0 })
