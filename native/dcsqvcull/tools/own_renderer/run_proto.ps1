# One price session of the own terrain renderer's prototype, under the EXCLUSIVE quiet lock at BelowNormal priority (OWN-RENDERER.md section 12,
# amended 2026-12-15): per scene copies plus events, live read, live read again (the A/A), then the same in reverse order, caches emptied.
#   .\run_proto.ps1 -Out <result.txt> [-Exe <proto_bench.exe>] [-Scenes <a.own>,<b.own>] [-Extra] [-WarmUp]
# -WarmUp: one run of the first scene before the session, thrown away; the text says so.
# Without -Exe and -Scenes: the bench of the three sessions of 2026-12-15 and its four scenes, in artifacts\own-renderer-proto (about 4 min). Inside a run that
# holds the quiet lock itself: start it from there (it inherits DCSC_QUIET_LOCK_TOKEN) with DCSC_LOCK_OWNER = that lock's owner, or it waits 4 h. Sources of the bench: branch dev/own-renderer-proto.
# One session is good to about 50 ns. A verdict needs three or more, 20 minutes apart, with other work on the PC in between.
# -Extra: also without the two parts that save time, caches warm, and the GPU time. Refuses while DCS.exe runs; stops after 12 minutes.
param([string]$Exe, [string[]]$Scenes, [Parameter(Mandatory)][string]$Out, [switch]$Extra, [switch]$WarmUp)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\..\..\scripts\quiet-lock.ps1')
$lock = (Get-QuietLane).Lock
$kept = Join-Path (Split-Path (Split-Path $lock)) 'own-renderer-proto'                                  # <main checkout>\artifacts
if (-not $Exe) { $Exe = Join-Path $kept 'proto_bench.exe' }
if (-not $Scenes) { $Scenes = 's5c_cockpit_ramp', 's3a_f2_ramp', 's2b_low_f2', 's2c_low_f1' | ForEach-Object { Join-Path $kept "$_.own" } }
foreach ($f in @($Exe) + $Scenes) { if (-not (Test-Path -LiteralPath $f)) { throw "not there: $f" } }
$took = Enter-QuietLock -What 'timing, own renderer price session' -Owner 'own-proto-bench' -ExpectedMinutes 6 -TimeoutSec 14400 -LockPath $lock
$how = @{ copied = 'price', '40', '128', 'copied'; live = 'price', '40', '128'; again = 'price', '40', '128'; plain = 'price', '40', '128', 'plain'; warm = 'price', '100', '0'; gpu = 'gpu', '100' }
$log = @("session of $(Get-Date -Format 'yyyy-MM-dd HH:mm')"); $end = (Get-Date).AddMinutes(12)
try {
    if (Get-Process -Name DCS -ErrorAction SilentlyContinue) { throw 'REFUSED: DCS.exe is running.' }
    if ($WarmUp) {   # one run of the first scene, thrown away: the first runs of a session were once 439 and 373 ns on the same scene (2026-12-16)
        $p = [Diagnostics.ProcessStartInfo]::new($Exe); $p.UseShellExecute = $false; $p.RedirectStandardOutput = $true
        foreach ($x in @($Scenes[0]) + $how['copied']) { $p.ArgumentList.Add($x) }
        $r = [Diagnostics.Process]::Start($p); $r.PriorityClass = 'BelowNormal'; [void]$r.StandardOutput.ReadToEnd(); $r.WaitForExit()
        $log += "warm-up: $(Split-Path $Scenes[0] -Leaf) once, exit $($r.ExitCode), thrown away"
        if ($r.ExitCode -eq 2) { throw 'the bench could not run' }
    }
    foreach ($s in $Scenes) {
        foreach ($a in @('copied', 'live', 'again', 'again', 'live', 'copied') + $(if ($Extra) { 'plain', 'warm', 'gpu' })) {
            if ((Get-Date) -gt $end) { throw 'LIMIT: 12 minutes' }
            $p = [Diagnostics.ProcessStartInfo]::new($Exe); $p.UseShellExecute = $false; $p.RedirectStandardOutput = $true
            foreach ($x in @($s) + $how[$a]) { $p.ArgumentList.Add($x) }
            $r = [Diagnostics.Process]::Start($p); $r.PriorityClass = 'BelowNormal'
            $t = $r.StandardOutput.ReadToEnd().TrimEnd() -split "`r?`n"; $r.WaitForExit()
            $log += "== $(Split-Path $s -Leaf) $a exit $($r.ExitCode) =="; $log += $t
            if ($r.ExitCode -eq 2) { throw 'the bench could not run' }
        }
    }
} finally {
    if ($took) { [void](Exit-QuietLock -Owner 'own-proto-bench' -LockPath $lock) }
    $log | Out-File $Out -Encoding utf8
}
"done: $Out"
