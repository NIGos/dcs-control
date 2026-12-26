#Requires -Version 7
# candidate.ps1 (2026-12-14, test audit Codex A5 / Claude B3): which package a flight result belongs to. Dot-sourced by the r12
# runners (they write live\<item>\last-<item>.json through Write-Last) and by the queues (they read it through Get-Receipt).
# A receipt without a commit and a payload hash, or with another package's, is no result for this queue.
# Programs that must not run in a test flight (the pilot, 2026-12-16): TobiiGameHub.exe (1.1 cores in two flights), and an open TeamViewer session, which is
# TeamViewer_Desktop.exe. Only named: no script closes them. The Tobii services stay, the headset's eye tracking needs them. DCSC_DISTURBERS: tests only.
function Get-Disturbers {
  $n = @($(if ($env:DCSC_DISTURBERS) { $env:DCSC_DISTURBERS -split ',' } else { 'TobiiGameHub', 'TeamViewer_Desktop' }))
  @(Get-Process $n -ErrorAction SilentlyContinue | ForEach-Object ProcessName | Sort-Object -Unique)
}
# What the stall recorder of these rounds saw (dpc.log of every start; run-scenario-fgdiag.ps1): one sentence for beside the verdict, never a verdict. '' = no record.
function Get-StallNote([string[]]$Round) {
  $logs = @($Round | ForEach-Object { Get-ChildItem -LiteralPath (Join-Path $_ 'rig') -Recurse -Filter 'dpc.log' -File -ErrorAction SilentlyContinue }); if (-not $logs.Count) { return '' }
  $max = 0; $n = 0; $at = @()
  foreach ($l in $logs) { foreach ($x in @(Get-Content -LiteralPath $l.FullName -ErrorAction SilentlyContinue)) {
      if ($x -match 'longest burst (\d+) ms') { $max = [Math]::Max($max, [int]$Matches[1]) }
      elseif ($x -match '^(\S+) dpc_watch: RUNNING for (\d+) ms now on CPU (\d+)') { $max = [Math]::Max($max, [int]$Matches[2]); if ([int]$Matches[2] -ge 100 -and [int]$Matches[2] -lt 240) { $n++; $at += "$($Matches[1].Substring(0, 8)) CPU $($Matches[3])" } } } }
  "driver stalls: $(if ($n) { "$n OF 100 ms OR MORE, longest $max ms ($(@($at | Select-Object -First 3) -join ', '))" } else { "none of 100 ms or more, longest $max ms" }), $($logs.Count) start(s)"
}
# Starts of these rounds with D3D12Core.dll outside 7FF... (run.json d3d12core, d3d12core.ps1): always named beside the verdict. '' = none.
function Get-StartNote([string[]]$Round) {
  $n = @(foreach ($q in $Round) { foreach ($f in @(Get-ChildItem -Path (Join-Path $q 'rig\*\run.json') -File -ErrorAction SilentlyContinue)) {
        try { $j = Get-Content -LiteralPath $f.FullName -Raw | ConvertFrom-Json } catch { continue }
        if ($j.d3d12core.outside) {      # with what the fix itself wrote (af31f8f0)
          $x = @(Select-String -Path (Join-Path $f.DirectoryName 'cheeky\CheekyFoveatedDLSS-Standalone.log') -Pattern 'D3D12Core\.dll is loaded at .*?(\d of 2 address blocks)', '(\d+ kept address block\(s\) given back)' -ErrorAction SilentlyContinue | ForEach-Object { $_.Matches[0].Groups[1].Value })
          "$(Split-Path $f.DirectoryName -Leaf): D3D12Core.dll at $($j.d3d12core.base), $($j.d3d12core.action); the fix's lines: $(if ($x.Count) { $x -join ', ' } else { 'none' })" } } })
  $(if ($n.Count) { "STARTS WITH D3D12Core.dll OUTSIDE 7FF: $($n -join '; ')" } else { '' })
}
# The GPU's state as the rounds wrote it (gpu.json, go-fgdiag.ps1). What differs between two looks, in words; '' = the same.
$GpuFields = [ordered]@{ driver = 'driver'; powerLimitW = 'power limit (W)'; defaultLimitW = 'default limit (W)'; maxGraphicsMhz = 'maximum graphics clock (MHz)'; maxMemoryMhz = 'maximum memory clock (MHz)' }
$GpuWantW = 480   # the pilot's own power limit, wanted (2026-12-16). Looked at, never set
function Get-LimitWord($W) { $(if ([double]$W -eq $GpuWantW) { "as expected" } else { "NOT THE $GpuWantW W EXPECTED" }) }
# The limit as it reads now, said before the first flight. A word, no stop. $Smi: tests.
function Get-LimitNow([string]$Smi = $(if ($env:DCSC_TEST_SMI) { $env:DCSC_TEST_SMI } else { Join-Path $env:WINDIR 'System32\nvidia-smi.exe' })) {
  $v = $(try { ([string](& $Smi --query-gpu=power.limit --format=csv,noheader,nounits 2>$null | Select-Object -First 1)).Trim() } catch { '' })
  if ($v -notmatch '^[\d.]+$') { return "GPU power limit: cannot be read ($GpuWantW W expected)" }; "GPU power limit: $v W, $(Get-LimitWord $v)"
}
function Read-Gpu([string]$Round) { try { @(Get-Content -LiteralPath (Join-Path $Round 'gpu.json') -Raw -ErrorAction Stop | ConvertFrom-Json) } catch { } }
function Compare-Gpu($A, $B) { @(foreach ($f in $GpuFields.Keys) { if ([string]$A.$f -ne [string]$B.$f) { "$($GpuFields[$f]) $($A.$f) -> $($B.$f)" } }) -join ', ' }
# What changed within one round, from each look to the next; '' = nothing, or not known.
function Get-GpuChange([string]$Round) {
  $p = @(Read-Gpu $Round | Where-Object { -not $_.error }); @(for ($i = 1; $i -lt $p.Count; $i++) { $d = Compare-Gpu $p[$i - 1] $p[$i]; if ($d) { "$d ($($p[$i - 1].when) $(([datetime]$p[$i - 1].at).ToString('HH:mm')) to $($p[$i].when) $(([datetime]$p[$i].at).ToString('HH:mm')))" } }) -join '; '
}
# One sentence beside the verdict of these rounds. '' = rounds from before 2026-12-16 19:30, which did not write it down.
function Get-GpuNote([string[]]$Round) {
  @(foreach ($r in $Round) {
      $p = @(Read-Gpu $r); if (-not $p.Count) { continue }; $ok = @($p | Where-Object { -not $_.error }); $c = Get-GpuChange $r; $n = Split-Path $r -Leaf
      if ($c) { "GPU LIMITS CHANGED WITHIN THE ROUND ${n}: $c. ITS GPU FIGURES ARE INVALID" }
      elseif (-not $ok.Count) { "GPU state of ${n}: not known ($($p[0].error))" }
      else { "GPU state of ${n}: power limit $($ok[-1].powerLimitW) W, $(Get-LimitWord $ok[-1].powerLimitW) (default $($ok[-1].defaultLimitW) W), driver $($ok[-1].driver), maximum clocks $($ok[-1].maxGraphicsMhz) / $($ok[-1].maxMemoryMhz) MHz$(if ($p[0].error -or $p[-1].error -or $p[-1].when -ne 'end') { ', not read at both its start and its end' } else { ', the same at its start and its end' })" }
    }) -join '; '
}
# The same from round to round, oldest first: each change named, or one line that there was none.
function Get-GpuBetween([string[]]$Round) {
  $last = $null; $n = 0; $said = $false
  foreach ($r in $Round) {
    $ok = @(Read-Gpu $r | Where-Object { -not $_.error }); if (-not $ok.Count) { "GPU state of $(Split-Path $r -Leaf): not known"; $said = $true; continue }
    if ($last) { $d = Compare-Gpu $last.gpu $ok[0]; if ($d) { $said = $true; "GPU LIMITS CHANGED BETWEEN $(Split-Path $last.round -Leaf) AND $(Split-Path $r -Leaf): $d. Their GPU figures do not compare" } }
    $c = Get-GpuChange $r; if ($c) { $said = $true; "GPU LIMITS CHANGED WITHIN $(Split-Path $r -Leaf): $c" }; $last = @{ round = $r; gpu = $ok[-1] }; $n++
  }
  if ($last -and -not $said) { "GPU state: power limit $($last.gpu.powerLimitW) W, $(Get-LimitWord $last.gpu.powerLimitW) (default $($last.gpu.defaultLimitW) W), driver $($last.gpu.driver), the same in all $n round(s)" }
}
# A verdict that rests on times is none when the GPU's limits changed under it. A smoke, the verify and the soak judge lines, legs and the exit: theirs stands, the note says the rest.
function Get-GpuVerdict([string]$Round, [string]$Item, [string]$Verdict) {
  if ($Item -in 'rcsmoke', 'verifyr12', 'soak', 'defprofile', 'keysmoke' -or $Verdict -cmatch '^(INVALID|NO DATA|NO READ-OUT|READ LATER|$)') { return $Verdict }
  $c = Get-GpuChange $Round; if ($c) { "INVALID (the GPU's limits changed within the round: $c); the reader said: $Verdict" } else { $Verdict }
}
# The DLLs of other programs that the runner saw in DCS (run.json modules, dcs-modules.ps1; a scenario with listModules, the smoke). A report. '' = not looked.
function Get-ModuleNote([string[]]$Round) {
  $all = @(foreach ($q in $Round) { foreach ($f in @(Get-ChildItem -Path (Join-Path $q 'rig\*\run.json') -File -ErrorAction SilentlyContinue)) { try { (Get-Content -LiteralPath $f.FullName -Raw | ConvertFrom-Json).modules | Where-Object { $_ } } catch { } } })
  if (-not $all.Count) { return '' }; $ok = @($all | Where-Object { -not $_.error }); if (-not $ok.Count) { return "modules in DCS: not read ($($all[0].error))" }
  $o = @($ok | ForEach-Object { $_.others } | Where-Object { $_ } | Sort-Object -Unique); $g = @($ok | ForEach-Object { $_.gpuTweak } | Where-Object { $_ } | Sort-Object -Unique)
  "modules in DCS: GPU Tweak III $(if ($g.Count) { "IS IN IT: $($g -join ', ')" } else { 'none' }) ($($ok.Count) look(s)$(if ($ok[-1].gpuTweakRuns) { ", its programs run: $($ok[-1].gpuTweakRuns -join ', ')" } else { ', it does not run' })); of other programs: $(if ($o.Count) { $o -join ', ' } else { 'none' })"
}
function Get-Candidate([string]$Trial) {
  $man = Join-Path $Trial 'release-manifest.json'; $pay = Join-Path $Trial 'files\components\dcsqvcull\DcsQvCullPayload.dll'
  $c = ''; try { $c = [string](Get-Content -LiteralPath $man -Raw -ErrorAction Stop | ConvertFrom-Json).commit } catch { }
  $h = $(if (Test-Path -LiteralPath $pay) { (Get-FileHash -LiteralPath $pay -Algorithm SHA256).Hash.ToLowerInvariant() } else { '' })
  [pscustomobject]@{ commit = $c; payload = $h; trial = $Trial }
}
function Write-Last([string]$File, [string]$Item, [string]$Round, [string]$Verdict, [string]$Trial, [string]$FlownPayload) {
  $c = Get-Candidate $Trial; if ($Round -and (Test-Path -LiteralPath $Round)) { $Verdict = Get-GpuVerdict $Round $Item $Verdict }
  if ($FlownPayload -and (Test-Path -LiteralPath $FlownPayload)) { $c.payload = (Get-FileHash -LiteralPath $FlownPayload -Algorithm SHA256).Hash.ToLowerInvariant() }
  New-Item -ItemType Directory -Force (Split-Path $File) | Out-Null
  $r = [ordered]@{ item = $Item; round = $Round; verdict = $Verdict; at = (Get-Date).ToString('s'); commit = $c.commit; payload = $c.payload }
  [IO.File]::WriteAllText($File, ($r | ConvertTo-Json), [Text.UTF8Encoding]::new($false))
}
# The receipt of $Item written since $Since by this candidate, else $null. A background flight has a file of its own (last-<item>-background.json, -Background):
# it is an early look and never stands for the flight the release needs, nor takes the place of that one's receipt (2026-12-16).
function Get-Receipt([string]$Live, [string]$Item, [datetime]$Since, $Cand, [switch]$Background) {
  $f = Join-Path $Live "$Item\last-$Item$(if ($Background) { '-background' }).json"
  if (-not (Test-Path -LiteralPath $f) -or -not $Cand.commit -or -not $Cand.payload) { return $null }
  try { $j = Get-Content -LiteralPath $f -Raw | ConvertFrom-Json; if ([datetime]$j.at -ge $Since.AddSeconds(-1) -and $j.commit -eq $Cand.commit -and $j.payload -eq $Cand.payload) { return $j } } catch { }
  $null
}
# '' = open; else why this candidate may not fly on (no verify PASS of its own today).
function Get-VerifyStop([string]$Live, $Cand) {
  $j = Get-Receipt $Live 'verifyr12' (Get-Date).Date $Cand
  if ($j -and [string]$j.verdict -match '^PASS') { return '' }
  "verify $(if ($j) { "verdict '$($j.verdict)'" } else { 'not flown today' }) for commit '$($Cand.commit)' payload '$(([string]$Cand.payload).PadRight(12).Substring(0, 12).Trim())'"
}
# Is a part done? A measurement may end in any read verdict (GO, NO-GO, KILL, REPORT, NOT RESOLVED); a release part must pass. UNDECIDED: the same start once more, by hand (-First).
# KILL is the reader's word, also with a runner that ended in an error: an end of DCS that says nothing about the key reads NO DATA (2026-12-16:
# tprefetch's KILL was listed as "not done" and would have flown again).
function Test-PartDone([string]$Part, [int]$Rc, [string]$Verdict) {
  if ($Verdict -cmatch '\(background\)' -and $Part -in 'rcsmoke', 'verify', 'soak', 'defprofile', 'stock') { return $false }   # a report: the one in front is still owed
  if ($Verdict -cmatch '^KILL\b') { return $Part -notin 'rcsmoke', 'verify', 'soak', 'defprofile', 'stock' }
  if ($Rc -or -not $Verdict -or $Verdict -cmatch '^(none|pre-flight|NO DATA|NOT FLOWN|NO READ-OUT|INVALID|UNDECIDED|ABORT)|\bFAIL') { return $false }
  if ($Part -in 'rcsmoke', 'verify', 'soak', 'defprofile') { return $Verdict -cmatch 'PASS' -and $Verdict -cnotmatch 'NOT RESOLVED' }
  $true
}
# A background smoke or soak that passed: nothing is wrong, and nothing is done for the release. $Rc 4: a queue's word for exactly this.
function Test-BackgroundReport([int]$Rc, [string]$Verdict) { $Rc -in 0, 4 -and $Verdict -cmatch '^(SMOKE|SOAK) PASS \(background\)' }
# sgf / sgv / sgs rung ladder: the rungs this candidate already flew INVALID by "not GPU-limited" (Claude B3: 4 starts repeated rung 1).
function Get-DeadRungs([string]$File, [string]$Arm, $Cand) {
  if (-not (Test-Path -LiteralPath $File)) { return @() }
  @(Get-Content -LiteralPath $File | ForEach-Object { try { $_ | ConvertFrom-Json } catch { } } | Where-Object { $_.arm -eq $Arm -and $_.commit -eq $Cand.commit -and $_.payload -eq $Cand.payload } | ForEach-Object { [int]$_.rung } | Sort-Object -Unique)
}
function Add-DeadRung([string]$File, [string]$Arm, [int]$Rung, $Cand, [string]$Round) {
  New-Item -ItemType Directory -Force (Split-Path $File) | Out-Null
  [ordered]@{ arm = $Arm; rung = $Rung; commit = $Cand.commit; payload = $Cand.payload; round = $Round; at = (Get-Date).ToString('s') } | ConvertTo-Json -Compress | Add-Content -LiteralPath $File -Encoding utf8
}
# The smoke flight's word on each research key (fly-r12-smoke.ps1), one line per key and flight, newest last. It holds for the payload that was flown and no other.
function Get-SmokeFile([string]$Live) { Join-Path $Live 'keysmoke\keys.jsonl' }
function Add-Smoke([string]$Live, [string]$Key, [string]$Verdict, [string]$Payload, [string]$Round) {
  $f = Get-SmokeFile $Live; New-Item -ItemType Directory -Force (Split-Path $f) | Out-Null
  [ordered]@{ key = $Key; verdict = $Verdict; payload = $Payload; round = $Round; at = (Get-Date).ToString('s') } | ConvertTo-Json -Compress | Add-Content -LiteralPath $f -Encoding utf8
}
# '' = the key WORKS in this payload; else why a long flight with it may not start.
function Get-SmokeStop([string]$Live, [string]$Key, $Cand) {
  $f = Get-SmokeFile $Live
  $j = @($(if (Test-Path -LiteralPath $f) { Get-Content -LiteralPath $f | ForEach-Object { try { $_ | ConvertFrom-Json } catch { } } }) | Where-Object { $_.key -eq $Key -and $Cand.payload -and $_.payload -eq $Cand.payload })
  if (-not $j.Count) { return "$Key has no smoke flight with this payload (fly-r12-smoke.ps1)" }
  if ($j[-1].verdict -cne 'WORKS') { return "$Key is '$($j[-1].verdict)' in the smoke flight of this payload ($($j[-1].round))" }
  ''
}
