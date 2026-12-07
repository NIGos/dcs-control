#Requires -Version 7
<#
  Offline test of vramhog.exe's command protocol, and of vramsnap.exe seeing it (G5 / G2). No DCS, no timing.
  pwsh -File tools\vram\test_vramhog.ps1 [-Bin <folder>] [-HardwareMb 64]
  1. WARP device (system memory, no VRAM): 0 -> 96 -> 32 -> 0 MB -> quit, each step read back from the status file.
  2. The real GPU, -HardwareMb (default 64, 0 skips): vramsnap.exe --focus vramhog.exe must show the hog's local usage
     at least that much while it holds, then the hog quits and frees it.
  3. The parent-pid exit and a bad command (ignored, the hold stays).
  Exit 0 when every check passes; prints PASS/FAIL per check.
#>
param([string]$Bin, [int]$HardwareMb = 64)
$ErrorActionPreference = 'Stop'
$common = (& git -C $PSScriptRoot rev-parse --path-format=absolute --git-common-dir 2>$null)
$main = if ($common) { Split-Path -Parent $common } else { (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path }
if (-not $Bin) { $Bin = Join-Path $main 'artifacts\bench-bin\vram' }
$hog = Join-Path $Bin 'vramhog.exe'; $snap = Join-Path $Bin 'vramsnap.exe'
if (-not (Test-Path $hog)) { throw "no $hog (run build.ps1)" }
$dir = Join-Path ([IO.Path]::GetTempPath()) ("vramhog-test-" + [guid]::NewGuid().ToString('n').Substring(0, 8)); New-Item -ItemType Directory $dir | Out-Null
$ctl = Join-Path $dir 'ctl.txt'; $st = Join-Path $dir 'status.txt'
$fails = 0
function Check([string]$what, [bool]$ok, [string]$detail = '') { if ($ok) { Write-Host "PASS $what" } else { Write-Host "FAIL $what $detail"; $script:fails++ } }
function Status { try { $t = [IO.File]::ReadAllText($st); $h = @{}; foreach ($kv in ($t.Trim() -split ' ')) { $k, $v = $kv -split '=', 2; $h[$k] = $v }; $h } catch { @{} } }
function Cmd([string]$c) { [IO.File]::WriteAllText($ctl, $c); (Get-Item $ctl).LastWriteTime = Get-Date }
function WaitFor([scriptblock]$cond, [int]$ms = 8000) { $sw = [Diagnostics.Stopwatch]::StartNew(); while ($sw.ElapsedMilliseconds -lt $ms) { if (& $cond) { return $true }; Start-Sleep -Milliseconds 100 }; $false }
function Start-Hog([string[]]$extra) {
  $a = @('--control', "`"$ctl`"", '--status', "`"$st`"", '--chunk-mb', '32', '--poll-ms', '50', '--duration-s', '60') + $extra
  $p = Start-Process $hog -ArgumentList $a -NoNewWindow -PassThru; try { $p.PriorityClass = 'BelowNormal' } catch {}; $p
}
try {
  # 1. WARP
  Cmd '0'; Remove-Item $st -ErrorAction SilentlyContinue
  $p = Start-Hog @('--adapter', 'warp')
  Check 'warp: starts holding 0' (WaitFor { (Status).state -eq 'holding' -and (Status).held_mb -eq '0' })
  Start-Sleep -Milliseconds 120; Cmd '96'
  Check 'warp: 96 MB held' (WaitFor { (Status).held_mb -eq '96' -and (Status).chunks -eq '3' }) "status: $((Status) | ConvertTo-Json -Compress)"
  Start-Sleep -Milliseconds 120; Cmd '32'
  Check 'warp: down to 32 MB' (WaitFor { (Status).held_mb -eq '32' })
  Start-Sleep -Milliseconds 120; Cmd 'banana'
  Start-Sleep -Milliseconds 400
  Check 'warp: a bad command is ignored' ((Status).held_mb -eq '32')
  Start-Sleep -Milliseconds 120; Cmd '0'
  Check 'warp: back to 0' (WaitFor { (Status).held_mb -eq '0' })
  Start-Sleep -Milliseconds 120; Cmd 'quit'
  Check 'warp: quit ends the process' ($p.WaitForExit(5000) -and $p.ExitCode -eq 0)
  Check 'warp: status says quit' ((Status).state -eq 'quit')

  # 3. parent exit: a short-lived parent (a sleeping pwsh)
  $parent = Start-Process pwsh -ArgumentList '-NoProfile', '-Command', 'Start-Sleep -Seconds 2' -NoNewWindow -PassThru
  Cmd '32'; Start-Sleep -Milliseconds 120
  $p = Start-Hog @('--adapter', 'warp', '--parent-pid', "$($parent.Id)")
  Check 'parent: holds while the parent lives' (WaitFor { (Status).held_mb -eq '32' })
  Check 'parent: exits when the parent has gone' ($p.WaitForExit(8000))

  # 2. hardware
  if ($HardwareMb -gt 0) {
    if (Get-Process DCS -ErrorAction SilentlyContinue) { Write-Host 'SKIP hardware: DCS is running' }
    else {
      Cmd '0'; Start-Sleep -Milliseconds 120
      $p = Start-Hog @('--adapter', 'hw')
      Check 'hw: starts' (WaitFor { (Status).state -eq 'holding' })
      Start-Sleep -Milliseconds 120; Cmd "$HardwareMb"
      Check "hw: $HardwareMb MB held" (WaitFor { [int](Status).held_mb -ge $HardwareMb })
      $own = [int](Status).local_usage_mb
      Check 'hw: its own DXGI usage covers the hold' ($own -ge $HardwareMb) "local_usage_mb=$own"
      if (Test-Path $snap) {
        $j = (& $snap --once --focus vramhog.exe) | ConvertFrom-Json
        $row = @($j.adapters | ForEach-Object { $_.procs } | Where-Object { $_.pid -eq $p.Id }) | Select-Object -First 1
        $mb = if ($row) { [math]::Round($row.local.usage / 1MB) } else { -1 }
        Check 'hw: vramsnap sees the hog''s local usage' ($mb -ge $HardwareMb) "vramsnap usage $mb MB"
      }
      Start-Sleep -Milliseconds 120; Cmd 'quit'
      Check 'hw: quit' ($p.WaitForExit(5000))
    }
  }
} finally {
  Get-Process vramhog -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $hog } | Stop-Process -Force -ErrorAction SilentlyContinue
  Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host $(if ($fails) { "$fails check(s) FAILED" } else { 'all checks passed' })
exit $(if ($fails) { 1 } else { 0 })
