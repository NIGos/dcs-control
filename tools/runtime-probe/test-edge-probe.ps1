#Requires -Version 7
# The edge probe (EDGE.md) without a headset: run-edge-probe.ps1 -StandIn, that is the real probe and the real reader over
# fake_runtime.cpp, once as it should be and once for each thing a runtime can do wrong. Then the verdict on the times, from
# written numbers. By hand after a change to the probe, and after build.bat: about two minutes on the processor (WARP).
#   pwsh -NoProfile -File tools\runtime-probe\test-edge-probe.ps1
$ErrorActionPreference = 'Stop'
$bin = Join-Path $PSScriptRoot 'bin'; $work = Join-Path ([IO.Path]::GetTempPath()) "edge-probe-test-$PID"
if (-not (Test-Path -LiteralPath (Join-Path $bin 'fake\LibPVRClient64.dll'))) { Write-Host 'FAILED: not built: run tools\runtime-probe\build.bat'; exit 1 }
$failed = 0; $before = $env:EDGE_FAKE
function Test-Output([string]$Name, [int]$Code, [int]$WantCode, [string]$Text, [string[]]$Want) {
  $missing = @($Want | Where-Object { $Text -notmatch $_ })
  if ($Code -eq $WantCode -and -not $missing.Count) { Write-Host "ok      $Name"; return }
  $script:failed++; Write-Host "FAILED  $Name`: exit $Code, wanted $WantCode; not said: $($missing -join ' | ')`n$Text"
}
try {
  # What the runtime does wrong, the runner's exit code, and what it has to say.
  $lines = '(?m)^1  '; $black = '(?m)^2  '; $colour = '(?m)^3  '
  $cases = @(
    @('', 2, "${lines}PASS .*: \d\d seen", "${black}PASS", "${colour}PASS", '(?m)^4  NO VERDICT .*no times', 'its border: no coloured line', 'may change: yes; hidden mesh: error -2'),
    @('clip', 1, "${lines}FAIL .*missing: line 1", "${black}FAIL .*up to [2-5]\.\d degrees wide", "${colour}NO VERDICT", 'cuts the picture at its own field of view \(4 of 4'),
    @('short', 1, "${lines}FAIL .*worst 0\.7\d degrees", 'turned 4\.\d\d', "${colour}NO VERDICT"),
    @('line', 1, "${lines}PASS", "${black}PASS", "${colour}FAIL .*-?0\.\d degrees from today's edge", 'its border: a coloured line'),
    @('untracked', 2, 'once more', 'NO VERDICT: the headset is not tracked'),
    @('asleep', 2, 'NO VERDICT: the headset''s display sleeps'),
    @('refuse', 2, 'attempt 3', 'NO VERDICT: the runtime refused every session'),
    @('nomirror', 2, 'NO VERDICT: the compositor''s mirror did not show the picture')
  )
  foreach ($case in $cases) {
    $env:EDGE_FAKE = $case[0]; $name = $case[0] ? $case[0] : 'good'
    $wait = $name -in 'untracked', 'asleep', 'nomirror' ? 4 : 60 # these never show the picture; the others are slow on a busy machine
    $text = & pwsh -NoProfile -File (Join-Path $PSScriptRoot 'run-edge-probe.ps1') -StandIn -Wait $wait -OutRoot (Join-Path $work $name) 2>&1 | Out-String
    Test-Output "runtime: $name" $LASTEXITCODE $case[1] $text $case[2..($case.Count - 1)]
  }
  $env:EDGE_FAKE = $before

  # The times: eight rounds, today's picture at 1.5 ms; how much dearer the rim and the soft layer are, and what disturbs.
  $good = (Get-ChildItem -LiteralPath (Join-Path $work 'good') -Directory | Select-Object -First 1).FullName
  $times = @(
    @{ name = 'cheap'; rim = 0.02; layers = 0.10; noise = 0.005; code = 0; want = '(?m)^4  PASS .*\+0\.020 ms', 'aside .*of interest', 'soft rim: PASS' },
    @{ name = 'dear'; rim = 0.09; layers = 0.30; noise = 0.005; code = 1; want = '(?m)^4  FAIL', 'aside .*too dear', 'soft rim: FAIL' },
    @{ name = 'noisy'; rim = 0.03; layers = 0.10; noise = 0.2; code = 2; want = , '(?m)^4  NO VERDICT' },
    @{ name = 'few rounds'; rim = 0.02; layers = 0.10; noise = 0.005; rounds = 2; code = 2; want = , '(?m)^4  NO VERDICT .*too few rounds' },
    @{ name = 'missed frames'; rim = 0.02; layers = 0.10; noise = 0.005; frames = 80; code = 2; want = , '(?m)^4  NO VERDICT .*did not hold' },
    @{ name = 'clock'; rim = 0.02; layers = 0.10; noise = 0.005; uneven = 8; code = 2; want = , '(?m)^4  NO VERDICT .*clock moved' },
    @{ name = 'clock in two rounds'; rim = 0.02; layers = 0.10; noise = 0.005; uneven = 2; code = 0; want = , '(?m)^4  PASS .*\+0\.020 ms.*6 rounds' },
    @{ name = 'clock of every round'; rim = 0.02; layers = 0.10; noise = 0.005; wander = 100; code = 0; want = , '(?m)^4  PASS .*8 rounds' },
    @{ name = 'blind'; base = 0.001; rim = 0; layers = 0; noise = 0; code = 2; want = , '(?m)^4  NO VERDICT .*does not see' }
  )
  foreach ($t in $times) {
    Get-ChildItem -LiteralPath $good -Filter 'timing_*' | Remove-Item
    $base = $t.base ?? 1.5
    for ($round = 0; $round -lt ($t.rounds ?? 8); $round++) {
      foreach ($way in 'today', 'rim', 'layers') {
        # In an uneven round the clock drops before today's picture is timed, which makes that one dearer by itself.
        $slow = $way -eq 'today' -and $round -lt ($t.uneven ?? 0); $mhz = ($slow ? 1500 : 2700) - $round * ($t.wander ?? 0)
        $sign = ($round % 2) ? -1 : 1; $ms = $base + ($way -eq 'today' ? ($slow ? 0.6 : 0) : $t[$way] + $sign * $t.noise)
        "kind=edge-timing", "picture=$way", "round=$round", ("ms=" + $ms.ToString('F5', [cultureinfo]::InvariantCulture)), "frames=$($t.frames ?? 110)", 'refreshes=110', 'end_failures=0', "core_mhz=$mhz" |
          Set-Content -LiteralPath (Join-Path $good "timing_${way}_$round.txt")
      }
    }
    $text = & (Join-Path $bin 'probe_edge.exe') $good | Out-String
    Test-Output "times: $($t.name)" $LASTEXITCODE $t.code $text $t.want
  }
} finally { $env:EDGE_FAKE = $before; if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force -Confirm:$false } }
Write-Host ($failed ? "FAILED: $failed" : 'edge probe: all passed'); exit ($failed ? 1 : 0)
