#Requires -Version 7
# test-arm.ps1 (2026-12-16): how long a start flies: New-Arm of fly-r12-lib.ps1, and the end of the flight as the runner has it, on a planted clock.
$ErrorActionPreference = 'Stop'; $script:fails = 0
function Check([bool]$Ok, [string]$What, $Detail = '') { if ($Ok) { "PASS $What" } else { $script:fails++; "FAIL $What | $Detail" } }
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$legs = @(Mark 'leg 1' 100) + @(Step 'restart' @{ label = 'r1' }) + @(Mark 'leg 2' 200) + @(Step 'restart' @{ label = 'r2' }) + @(Mark 'leg 3' 50)
$a = New-Arm 'x' 'm' $legs @{} 180; $b = New-Arm 'y' 'm' @(Mark 'one' 100) @{} 0
Check ($a.seconds -eq 15 + 50 + 180 + 15 -and $a.tailSec -eq 15) 'a start with restarts: bounded by its last leg' "$($a.seconds) $($a.tailSec)"
Check ($b.seconds -eq 130 -and $a.estSeconds -eq 5 + 15 + 350 + 110 + 15 + 20) 'one leg as before; the estimate holds every leg and its loads, not time nobody flies' "$($b.seconds) $($a.estSeconds)"
Check ($legs[-1].leg -eq 3 -and $legs[0].PSObject.Properties.Name -notcontains 'leg') 'the steps know their leg' ''
# the runner's own last loop, with time that passes 0.5 s a look
$src = Get-Content -LiteralPath (Join-Path $PSScriptRoot '..\run-scenario-fgdiag.ps1') -Raw; $i = $src.IndexOf('    $tEnd = Get-Date; $tail'); $j = $src.IndexOf('    Note ("$RunName perf lines', $i)
Check ($i -gt 0 -and $j -gt $i) 'the runner''s last loop is there' "$i $j"
$loop = [scriptblock]::Create($src.Substring($i, $j - $i).Replace('Get-Process DCS ', "Get-Process -Id $PID "))
function Assert-NotFrozen($r) { }; function Assert-View($r) { }; function Keep-DcsFront { }; function Get-Date { $script:clock }; function Start-Sleep { $script:clock = $script:clock.AddSeconds(0.5) }
function Fly($ArmDef, $Seconds, $At) { $script:clock = [datetime]'2026-12-17T01:00:00'; $Script:LegFly = $script:clock; $script:clock = $script:clock.AddSeconds($At); $Sc = [pscustomobject]@{ seconds = $Seconds }; $rec = @{}; . $loop; ($script:clock - $Script:LegFly).TotalSeconds }
$t = Fly $a 2000 70; Check ($t -eq 85) 'after the last step 15 s, whatever "seconds" says' $t
$t = Fly $a 75 70; Check ($t -eq 75) '"seconds" still ends it earlier' $t
$t = Fly ([pscustomobject]@{ name = 'old' }) 200 70; Check ($t -eq 200) 'a scenario without tailSec: as before' $t
"$script:fails failed"
exit $(if ($script:fails) { 1 } else { 0 })
