#Requires -Version 7
# Offline test of the rig runner's VRAM parts (no DCS). The runner lives outside git, in the main checkout's
# artifacts\motion-study\fg-diag\tools. Checks: the safety sampler with the new guard on fake logs (vram.tsv columns,
# sources, guard lines), the fgMode resolution text on fake scenarios, the vramsnap census and in-flight helpers
# (unelevated). Writes only in a temp folder.
#   pwsh -File tools\rig\test_runner_vram.ps1 [-Runner <run-scenario-fgdiag(.next).ps1>]
param([string]$Runner)
if (-not $Runner) {
  $common = (& git -C $PSScriptRoot rev-parse --path-format=absolute --git-common-dir 2>$null)
  $main = if ($common) { Split-Path -Parent $common } else { (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path }
  $Runner = Join-Path $main 'artifacts\motion-study\fg-diag\tools\run-scenario-fgdiag.next.ps1'
}
$ErrorActionPreference = 'Stop'
$fails = 0; $n = 0
function Check([string]$what, [bool]$ok, [string]$detail = '') { $script:n++; if ($ok) { Write-Host "PASS $what" } else { Write-Host "FAIL $what $detail"; $script:fails++ } }
$ast = [System.Management.Automation.Language.Parser]::ParseFile($Runner, [ref]$null, [ref]$null)
$src = [IO.File]::ReadAllText($Runner)
# 1. the sampler scriptblock
$assign = $ast.Find({ param($x) $x -is [System.Management.Automation.Language.AssignmentStatementAst] -and $x.Left.Extent.Text -eq '$SafetySampler' }, $true)
$sb = [scriptblock]::Create($assign.Right.Extent.Text.Trim().TrimStart('{').TrimEnd('}'))
$tmp = Join-Path ([IO.Path]::GetTempPath()) ('rigparts-' + [guid]::NewGuid().ToString('n').Substring(0, 6)); New-Item -ItemType Directory $tmp | Out-Null
try {
  $dcsLog = Join-Path $tmp 'dcs.log'; $qvLog = Join-Path $tmp 'DcsQvCull.log'; $stop = Join-Path $tmp 'safety.stop'; $snapF = Join-Path $tmp 'vramsnap.jsonl'
  Set-Content $dcsLog "2026-12-07 08:00:00.000 INFO    Dispatcher (Main): loadMission Done: Control passed to the player`n2026-12-07 08:00:10.000 INFO    WWT (Main): something flying"
  $now = Get-Date
  Set-Content $qvLog (("{0:HH:mm:ss.fff} vram: DCS uses 20000 of 28400 MB local budget (70%), non-local 300 MB`n{1:HH:mm:ss.fff} vram: DCS uses 29500 of 28400 MB local budget (104%), non-local 300 MB" -f $now.AddSeconds(-10), $now))
  $snapLine = '{"format":"vramsnap/1","t":"' + (Get-Date).ToString('o') + '","kind":"focus","adapters":[{"procs":[{"pid":1,"name":"DCS.exe","local":{"budget":' + (28400 * 1MB) + ',"usage":' + (27000 * 1MB) + '}}]}]}'
  Set-Content $snapF $snapLine
  $guardLib = Join-Path (Split-Path $Runner) 'vramguard.ps1'
  $job = Start-ThreadJob -ScriptBlock $sb -ArgumentList $tmp, $dcsLog, $qvLog, $stop, $guardLib, $snapF
  Start-Sleep -Milliseconds 1500   # logs written before the sampler started count as the previous flight's: touch them
  foreach ($f in $dcsLog, $qvLog) { (Get-Item $f).LastWriteTime = Get-Date }
  Start-Sleep -Seconds 3
  # keep the vramsnap line fresh, then let it go stale (the payload line takes over)
  Set-Content $snapF ($snapLine -replace '"t":"[^"]+"', ('"t":"' + (Get-Date).ToString('o') + '"'))
  Start-Sleep -Seconds 8
  Set-Content $stop 'stop'; $job | Wait-Job -Timeout 15 | Out-Null
  $err = $job | Receive-Job -ErrorAction SilentlyContinue 2>&1; $job | Remove-Job -Force
  $tsv = @(Import-Csv (Join-Path $tmp 'live-logs\vram.tsv') -Delimiter "`t")
  Check 'sampler: vram.tsv rows' ($tsv.Count -ge 8) "rows $($tsv.Count) err $err"
  Check 'sampler: new columns present' ($null -ne $tsv[0].PSObject.Properties['guardSource'] -and $null -ne $tsv[0].PSObject.Properties['dcsHeadroomMiB'])
  Check 'sampler: phase flying' ($tsv[-1].phase -eq 'flying')
  Check 'sampler: vramsnap source first (headroom 1400)' (@($tsv | Where-Object { $_.guardSource -eq 'vramsnap' -and $_.dcsHeadroomMiB -eq '1400' }).Count -ge 1) (($tsv | ForEach-Object { "$($_.guardSource):$($_.dcsHeadroomMiB)" }) -join ' ')
  Check 'sampler: payload line once vramsnap is stale (headroom -1100)' (@($tsv | Where-Object { $_.guardSource -eq 'payload log' -and $_.dcsHeadroomMiB -eq '-1100' }).Count -ge 1)
  $g = Get-Content (Join-Path $tmp 'live-logs\vram-guard.txt') -Raw
  Check 'sampler: guard lines written' ($g -match 'source vramsnap' -and $g -match 'source payload log' -and $g -match 'OVER the budget')
  Check 'sampler: no close inside the grace' ($g -notmatch 'DCS closed')
  Check 'sampler: GPU total read (nvidia-smi)' ([int]$tsv[-1].gpuMemTotalMiB -gt 0)
} finally { Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue }

# 2. fgMode resolution: the text between the marker and the profile write, on fake inputs
$m = [regex]::Match($src, '(?s)    \$fgMode = .*?\$rec\.fgMode = \$fgMode; \$rec\.frameGenFoveated = \$fov')
Check 'fgMode block found' $m.Success
$block = [scriptblock]::Create('param($ArmDef, $Sc, $prof, $Option, $OptionAB) $Script:OptionAB = $OptionAB; $rec = @{}; ' + $m.Value + '; @{ mode = $fgMode; fov = $fov }')
$pilot = { [pscustomobject]@{ frameGen = 'Nvidia'; frameGenFoveated = $true } }
$cases = @(
  @{ what = 'default single off flight: pilot value (foveated)'; arm = [pscustomobject]@{ name = 'x' }; sc = [pscustomobject]@{}; opt = $false; ab = $false; mode = 'pilot'; fov = $true }
  @{ what = 'ON/OFF A/B: option rule, twin normal'; arm = [pscustomobject]@{ name = 'x' }; sc = [pscustomobject]@{}; opt = $false; ab = $true; mode = 'option'; fov = $false }
  @{ what = 'ON/OFF A/B: option rule, ON foveated'; arm = [pscustomobject]@{ name = 'x' }; sc = [pscustomobject]@{}; opt = $true; ab = $true; mode = 'option'; fov = $true }
  @{ what = 'scenario fgMode normal'; arm = [pscustomobject]@{ name = 'x' }; sc = [pscustomobject]@{ fgMode = 'normal' }; opt = $true; ab = $false; mode = 'normal'; fov = $false }
  @{ what = 'arm fgMode foveated beats scenario normal'; arm = [pscustomobject]@{ fgMode = 'foveated' }; sc = [pscustomobject]@{ fgMode = 'normal' }; opt = $false; ab = $false; mode = 'foveated'; fov = $true }
  @{ what = 'profileOverrides wins'; arm = [pscustomobject]@{ profileOverrides = [pscustomobject]@{ frameGenFoveated = $false } }; sc = [pscustomobject]@{}; opt = $true; ab = $false; mode = 'profileOverrides'; fov = $false }
)
function Note($s) { }
foreach ($c in $cases) {
  $r = & $block $c.arm $c.sc (& $pilot) $c.opt $c.ab
  Check "fgMode: $($c.what)" ($r.mode -eq $c.mode -and $r.fov -eq $c.fov) "got $($r.mode) $($r.fov)"
}
$bad = $false; try { & $block ([pscustomobject]@{ fgMode = 'weird' }) ([pscustomobject]@{}) (& $pilot) $false $false | Out-Null } catch { $bad = $_.Exception.Message -match 'pilot, foveated, normal or option' }
Check 'fgMode: an unknown mode throws' $bad

# 3. vramsnap helpers (census before DCS, unelevated to keep the test quiet)
$env:DCSC_RIG_VRAMSNAP_ELEVATE = '0'
foreach ($fn in 'VramSnap-Exe', 'Start-SnapProc', 'Snap-Census', 'Start-VramSnap') {
  $f = $ast.Find({ param($x) $x -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $x.Name -eq $fn }, $true)
  . ([scriptblock]::Create($f.Extent.Text.Replace('$PSScriptRoot', "'" + (Split-Path $Runner) + "'")))
}
$script:notes = @(); function Note($s) { $script:notes += $s }
$tmp = Join-Path ([IO.Path]::GetTempPath()) ('rigparts-' + [guid]::NewGuid().ToString('n').Substring(0, 6)); New-Item -ItemType Directory $tmp | Out-Null
try {
  Check 'VramSnap-Exe finds bench-bin' ([bool](VramSnap-Exe))
  Snap-Census $tmp
  Check 'Snap-Census: note with the census' (($script:notes -join ' ') -match 'vramsnap before DCS \(not elevated, \d+ processes unreadable\): local resident') ($script:notes -join ' | ')
  $Script:SafeStop = Join-Path $tmp 'safety.stop'
  $f = Start-VramSnap $tmp
  Start-Sleep -Seconds 3; Set-Content $Script:SafeStop 'stop'; Start-Sleep -Seconds 2
  $lines = @(Get-Content $f)
  Check 'Start-VramSnap: samples written, stops on the stop file' ($lines.Count -ge 2 -and -not (Get-Process vramsnap -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq (VramSnap-Exe) })) "lines $($lines.Count)"
} finally { Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue; Remove-Item Env:DCSC_RIG_VRAMSNAP_ELEVATE }
Write-Host $(if ($fails) { "$fails of $n FAILED" } else { "all $n passed" })
exit $(if ($fails) { 1 } else { 0 })
