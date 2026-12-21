#Requires -Version 7
# run-reader-tests.ps1 (2026-12-14): every test of the live readers, tools\fgpace and the flight queues; exit 1 when one fails.
#   pwsh -NoProfile -File tools\live\run-reader-tests.ps1 [-Filter smoke]
param([string]$Filter = '')
# These read scenario files, plans or rounds that live only under artifacts (copy the readers next to them to run them), or need arguments.
$elsewhere = 'test_a2v2.py', 'test_gen_cheekyini.py', 'test_readout_block3.py', 'test_readout_block4.py', 'test_readout_block5.py', 'test_readout_factorial.py',
  'test_readout_water.py', 'test_stacks_xb.py', 'test_callreplay_min_frames.py', 'test_callreplay_own_wait.py'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
$py = $(if ($env:DCSC_PYTHON) { $env:DCSC_PYTHON } else { (Get-Command py, python -ErrorAction SilentlyContinue | Select-Object -First 1).Source })
$files = @(Get-ChildItem (Join-Path $PSScriptRoot 'readers'), (Join-Path (Split-Path $PSScriptRoot) 'fgpace') -Filter 'test_*.py') + @(Get-Item (Join-Path $PSScriptRoot 'rig\flights\test-queue.ps1'), (Join-Path $PSScriptRoot 'rig\flights\test-mix.ps1'))
$bad = @()
foreach ($f in $files | Where-Object Name -match $Filter) {
  if ($f.Name -in $elsewhere) { "not run here: $($f.Name)"; continue }
  $t = Get-Date
  $out = $(if ($f.Extension -eq '.py') { & $py -I $f.FullName 2>&1 } else { & pwsh -NoProfile -NonInteractive -File $f.FullName 2>&1 })
  $rc = $LASTEXITCODE
  "{0} {1} ({2:n0} s)" -f $(if ($rc) { 'FAIL' } else { 'ok  ' }), $f.Name, ((Get-Date) - $t).TotalSeconds
  if ($rc) { $bad += $f.Name; $out | Where-Object { $_ -match '^FAIL|Error' } | Select-Object -First 8 | ForEach-Object { "      $_" } }
}
"$($bad.Count) of $($files.Count) test files failed$(if ($bad) { ": $($bad -join ', ')" })"
exit $(if ($bad) { 1 } else { 0 })
