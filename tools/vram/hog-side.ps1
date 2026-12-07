#Requires -Version 7
<#
.SYNOPSIS
  The rig's G5 step (VRAM audit 2026-12-07): vramhog.exe driven by a timed ramp during a flight, as a 'sidescript'.

.DESCRIPTION
  pwsh -File tools\vram\hog-side.ps1 -Out <folder> -Seconds <s> [-Steps "0:2048,30:4096,60:6144"] [-Exe <vramhog.exe>]
                                     [-MaxMb 16384] [-ChunkMb 256]

  The rig's sidescript step ({ script, name, seconds, args }) starts it hidden at below-normal priority with -Out and
  -Seconds. -Steps: "<seconds after the start>:<MB to hold>" pairs, in order; after the last step the hold stays until
  -Seconds, then the hog frees everything and quits. The hog also ends by itself when DCS is gone (it watches the
  parent of this script's flight: --parent-pid is this script, which ends at -Seconds or when DCS has exited for 5 s).
  Output in <Out>: control.txt (the command channel), status.txt (vramhog's last status line), hog-steps.tsv (time,
  step, target MB, status line) every 2 s, hog-side.log.
  vramhog.exe: -Exe, else DCSC_RIG_VRAMHOG, else <main checkout>\artifacts\bench-bin\vram\vramhog.exe.
  Refuses (exit 2, nothing held) while artifacts\.lane\pilot-busy.flag exists (DCSC_PILOT_BUSY).
  Exit 0 ok, 1 vramhog missing or failed, 2 pilot busy, 3 bad -Steps.
#>
param([string]$Out = '', [int]$Seconds = 240, [string]$Steps = '0:2048,30:4096,60:6144,90:8192,120:10240', [string]$Exe = '',
  [int]$MaxMb = 16384, [int]$ChunkMb = 256)
$ErrorActionPreference = 'Stop'
if (-not $Out) { Write-Host 'hog-side: -Out is required'; exit 3 }
New-Item -ItemType Directory -Force -Path $Out | Out-Null
$log = Join-Path $Out 'hog-side.log'
function L([string]$s) { Add-Content -LiteralPath $log -Value ("{0:HH:mm:ss.fff} {1}" -f (Get-Date), $s) }
$here = $PSScriptRoot
$common = @(& git -C $here rev-parse --path-format=absolute --git-common-dir 2>$null)
$main = if ($LASTEXITCODE -eq 0 -and $common.Count) { Split-Path -Parent ($common[-1].Trim()) } else { (Resolve-Path (Join-Path $here '..\..')).Path }
$busy = if ($env:DCSC_PILOT_BUSY) { $env:DCSC_PILOT_BUSY } else { Join-Path $main 'artifacts\.lane\pilot-busy.flag' }
if (Test-Path -LiteralPath $busy) { L "REFUSED: pilot busy ($busy)"; exit 2 }
if (-not $Exe) { $Exe = if ($env:DCSC_RIG_VRAMHOG) { $env:DCSC_RIG_VRAMHOG } else { Join-Path $main 'artifacts\bench-bin\vram\vramhog.exe' } }
if (-not (Test-Path -LiteralPath $Exe)) { L "vramhog not found: $Exe"; exit 1 }
$plan = @()
foreach ($p in ($Steps -split ',' | Where-Object { $_.Trim() })) {
  if ($p.Trim() -notmatch '^(\d+):(\d+)$') { L "bad step '$p' (want <s>:<MB>)"; exit 3 }
  $plan += [pscustomobject]@{ at = [int]$Matches[1]; mb = [int]$Matches[2] }
}
$plan = @($plan | Sort-Object at)
$ctl = Join-Path $Out 'control.txt'; $st = Join-Path $Out 'status.txt'; $tsv = Join-Path $Out 'hog-steps.tsv'
Set-Content -LiteralPath $ctl -Value '0' -Encoding ascii
Set-Content -LiteralPath $tsv -Value "time`tstep`ttargetMb`tstatus" -Encoding utf8
$args2 = @('--control', "`"$ctl`"", '--status', "`"$st`"", '--chunk-mb', "$ChunkMb", '--max-mb', "$MaxMb", '--parent-pid', "$PID", '--duration-s', "$($Seconds + 30)")
$hog = Start-Process -FilePath $Exe -ArgumentList $args2 -WindowStyle Hidden -PassThru
try { $hog.PriorityClass = 'BelowNormal' } catch { }
L "vramhog pid $($hog.Id) started: $Exe $($args2 -join ' '); steps $Steps; $Seconds s"
$t0 = Get-Date; $next = 0; $target = 0; $dcsGoneSince = $null
try {
  while (((Get-Date) - $t0).TotalSeconds -lt $Seconds) {
    $el = ((Get-Date) - $t0).TotalSeconds
    while ($next -lt $plan.Count -and $el -ge $plan[$next].at) {
      $target = $plan[$next].mb
      Set-Content -LiteralPath $ctl -Value "$target" -Encoding ascii
      L "step $($next + 1): hold $target MB"
      $next++
    }
    $line = if (Test-Path -LiteralPath $st) { (Get-Content -LiteralPath $st -TotalCount 1 -ErrorAction SilentlyContinue) } else { '' }
    Add-Content -LiteralPath $tsv -Value ("{0:o}`t{1}`t{2}`t{3}" -f (Get-Date), $next, $target, $line)
    if ($hog.HasExited) { L "vramhog exited early (code $($hog.ExitCode))"; break }
    if (Get-Process DCS -ErrorAction SilentlyContinue) { $dcsGoneSince = $null }
    elseif (-not $dcsGoneSince) { $dcsGoneSince = Get-Date }
    elseif (((Get-Date) - $dcsGoneSince).TotalSeconds -ge 5) { L 'DCS gone for 5 s: freeing'; break }
    Start-Sleep -Seconds 2
  }
} finally {
  Set-Content -LiteralPath $ctl -Value 'quit' -Encoding ascii
  if (-not $hog.WaitForExit(15000)) { try { $hog.Kill() } catch { }; L 'vramhog killed after 15 s (the driver frees its memory)' }
  $last = if (Test-Path -LiteralPath $st) { Get-Content -LiteralPath $st -TotalCount 1 -ErrorAction SilentlyContinue } else { '' }
  L "done: last status '$last'"
}
exit 0
